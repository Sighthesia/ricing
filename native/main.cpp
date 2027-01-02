#include "bar.h"
#include "cards.h"
#include "app_theme.h"
#include "appearance_sources.h"
#include "bridge.h"
#include "clock_placement.h"
#include "config_lease.h"
#include "config_snapshot.h"
#include "config_store.h"
#include "file_picker.h"
#include "layout_edit.h"
#include "lock_client.h"
#include "palette.h"
#include "power_policy.h"
#include "screen_corners.h"
#include "screenshot_service.h"
#include "session_actions.h"
#include "standalone_prefs.h"
#include "theme_schedule.h"
#include "ipc_protocol.h"
#include "style.h"
#include "wallpaper.h"
#include "wallpaper_catalog.h"
#include "system_control.h"
#include "window_hint_service.h"
#include "window_switcher.h"
#include "feedback.h"
#include "launcher_prime.h"
#include "core/application_identity.h"
#include "core/deferred_call.h"
#include "core/files/resource_paths.h"
#include "render/codecs/codecs.h"
#include "render/core/async_texture_cache.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "ui/palette.h"
#include <GLES2/gl2.h>
#include <cerrno>
#include <cmath>
#include <clocale>
#include <csignal>
#include <future>
#include <sched.h>
#include <stdexcept>
#include <sys/un.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/signalfd.h>
#include <sys/file.h>
#include <fcntl.h>
#include <array>
#include <unordered_map>
#include <unistd.h>
using namespace std;

namespace {
constexpr array launcherCommands = {"open", "close", "toggle", "openClipboard", "openShortcuts"};
constexpr array serviceCommands = {"notifications", "dnd",    "media",          "previous",         "next",
                                   "playPause",     "volume", "toggleSinkMute", "toggleSourceMute", "stepVolumeUp",
                                   "stepVolumeDown"};
bool accepts(auto &list, string_view command) { return ranges::find(list, command) != list.end(); }
class Endpoint {
    sockaddr_un address = ipc::endpoint();
    bool owned = false;
    int lockFd = -1;

  public:
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    explicit Endpoint(bool listen) {
        if (fd < 0)
            throw runtime_error("Cannot open Unix socket");
        if (listen) {
            const string path(address.sun_path);
            lockFd = ::open((path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (lockFd < 0 || flock(lockFd, LOCK_EX | LOCK_NB) < 0)
                throw runtime_error("IPC endpoint already active or unavailable");
            if (::bind(fd, (sockaddr *)&address, sizeof(address)) < 0) {
                // Only recover an orphan socket, never a live older build or a file.
                struct stat st{};
                if (errno != EADDRINUSE || lstat(path.c_str(), &st) != 0 || !S_ISSOCK(st.st_mode) ||
                    st.st_uid != getuid() || connect(fd, (sockaddr *)&address, sizeof(address)) == 0 ||
                    errno != ECONNREFUSED || unlink(path.c_str()) < 0 ||
                    ::bind(fd, (sockaddr *)&address, sizeof(address)) < 0)
                    throw runtime_error("IPC bind: " + string(strerror(errno)));
            }
            owned = true;
            chmod(address.sun_path, 0600);
        }
    }
    ~Endpoint() {
        if (owned)
            unlink(address.sun_path);
        close(fd);
        if (lockFd >= 0)
            close(lockFd);
    }
    // An addressed v1/v2 datagram gets a receipt from invoke(). A legacy
    // one-way datagram returns its bare command to the existing dispatcher,
    // never to both.
    template <class Invoke>
    string receive(bool managed, bool bar, Invoke &&invoke) {
        char msg[ipc::maxPacket];
        sockaddr_un peer{};
        socklen_t size = sizeof(peer);
        const auto n = recvfrom(fd, msg, sizeof(msg), MSG_TRUNC, reinterpret_cast<sockaddr *>(&peer), &size);
        if (n <= 0 || n > ssize_t(sizeof(msg)))
            return {};
        string_view packet(msg, n);
        if (!packet.contains(' '))
            return string(packet);
        if (size <= sizeof(sa_family_t) || size > sizeof(peer))
            return {};
        const auto reply = ipc::reply(packet, managed, bar, invoke);
        if (!reply.empty())
            sendto(fd, reply.data(), reply.size(), 0, reinterpret_cast<sockaddr *>(&peer), size);
        return {};
    }
    int send(string_view command) {
        if (!accepts(launcherCommands, command) && !accepts(serviceCommands, command) && command != "quit")
            throw runtime_error("Unsupported native IPC command");
        trace("request", "command=%s", command.data());
        if (sendto(fd, command.data(), command.size(), 0, (sockaddr *)&address, sizeof(address)) < 0)
            throw runtime_error("IPC send: " + string(strerror(errno)));
        return 0;
    }
};

// Prepare the same private Pango context that will paint the launcher.
// No display, texture manager, or mutable scene state enters this task.
RenderContext::PreparedText prepareFonts(string family, float scale) {
    // With one runnable CPU the worker competes with EGL and the first
    // curtain. Keep the interruptible, one-run-per-idle path instead.
    cpu_set_t cpus{};
    if (sched_getaffinity(0, sizeof(cpus), &cpus) == 0 && CPU_COUNT(&cpus) < 2) {
        trace("prime_serial", "reason=single_cpu");
        return {};
    }
    try {
        return async(launch::async, [family = std::move(family), scale] {
            auto fonts = make_unique<CairoTextRenderer>();
            fonts->initialize(nullptr, nullptr);
            fonts->setFontFamily(family);
            for (const auto &run : launcher::TextPrimer::runs)
                fonts->measure(scale, run.text, run.size, {.weight = run.weight, .family = run.family}, 0, 1);
            return fonts;
        });
    } catch (const system_error &error) {
        trace("prime_fallback", "reason=%s", error.what());
        return {};
    }
}

int serve(Endpoint *ipc, bool shell = false, bool managed = false) {
    setlocale(LC_ALL, "");
    sigset_t stop{};
    sigemptyset(&stop);
    sigaddset(&stop, SIGTERM);
    sigaddset(&stop, SIGINT);
    pthread_sigmask(SIG_BLOCK, &stop, nullptr);
    int signals = signalfd(-1, &stop, SFD_CLOEXEC | SFD_NONBLOCK);
    if (signals < 0)
        throw runtime_error("signalfd");
    setApplicationIdentity({"afloat-native", "AFLOAT_NATIVE"});
    resources::requireBundle();
    paths::setAssetRoots({iconRoot(), resources::assets()});
    codecs::installImageDecoder();
    auto colors = palette;
    colors.primary = lazer::accent;
    colors.primaryContainer = lazer::Look{}.logoTint;
    colors.onSurface = lazer::ink;
    colors.onSurfaceVariant = lazer::muted;
    colors.surface = lazer::railInk;
    setPalette(colors);
    AppIndex index;
    index.managed = managed;
    if (!managed && ipc)
        index.railExpanded = ConfigSnapshot::readRail();
    if (managed) {
        // Do not pass the shell's control channel on to launched programs.
        if (fcntl(STDIN_FILENO, F_SETFD, FD_CLOEXEC) < 0 || fcntl(STDOUT_FILENO, F_SETFD, FD_CLOEXEC) < 0)
            throw runtime_error("cannot isolate host channel");
    }
    if (ipc && !getenv("AFLOAT_INDEX_DELAY_MS"))
        index.refresh(shell);
    // The connection borrows ime. On exceptions its destructor cleans
    // up the still-attached service before disconnecting the display.
    TextInputService ime;
    WaylandConnection wayland;
    if (!wayland.connect() || !wayland.extension<LayerShell>().shell)
        throw runtime_error("Wayland layer shell unavailable");
    wayland.setTextInputService(&ime);
    struct ImeGuard {
        WaylandConnection &w;
        TextInputService &t;
        ~ImeGuard() {
            t.cleanup();
            w.setTextInputService(nullptr);
        }
    } imeGuard{wayland, ime};
    const auto *warmSetting = getenv("AFLOAT_PREWARM");
    bool prewarm = !warmSetting || g_strcmp0(warmSetting, "1") == 0;
    const string family = getenv("AFLOAT_FONT") ? getenv("AFLOAT_FONT") : "sans-serif";
    RenderContext::PreparedText fonts;
    if (ipc && prewarm) {
        const auto &outputs = wayland.outputs();
        fonts = prepareFonts(family, outputs.size() == 1 ? outputs.front().configuredScale() : 1.f);
    }
    auto display = wayland.display();
    GlSharedContext gl;
    gl.initialize(display);
    RenderContext renderer;
    renderer.initialize(gl, std::move(fonts));
    renderer.setTextFontFamily(family);
    if (!ipc) {
        warmRenderer(wayland, renderer);
        close(signals);
        return 0;
    }
    AsyncTextureCache textures;
    textures.initialize(&gl);
    renderer.setAsyncTextureCache(&textures);
    gl.makeCurrentSurfaceless();
    trace("ready", "renderer=\"%s\" ime=%d", glGetString(GL_RENDERER), ime.isAvailable());

    Niri niri;
    Sources sources;
    unique_ptr<BarHost> barHost;
    unique_ptr<PaletteService> palettes;
    unique_ptr<AppThemeService> appThemes;
    FontCatalog fontCatalog;
    PresetCatalog presetCatalog;
    LocationGeocoder geocoder;
    WallpaperCatalog wallpaperCatalog;
    SystemControlService systemControl;
    FilePicker filePicker;
    long long lastWallpaperCycleUs = micros();
    SystemColorScheme systemScheme;
    std::function<void()> syncAppThemes;
    vector<unique_ptr<Bar>> bars;
    unique_ptr<ScreenCorners> screenCorners;
    vector<unique_ptr<WallpaperSurface>> wallpapers;
    WallpaperConfig wallpaperConfig;
    wallpaperConfig.reducedMotion = lazer::reducedMotion();
    vector<unique_ptr<OverviewBackdropSurface>> overviewBackdrops;
    OverviewBackdropConfig overviewBackdropConfig;
    overviewBackdropConfig.reducedMotion = lazer::reducedMotion();
    unordered_map<uint64_t, int> lastTiledColByWorkspace;
    bool niriReadyForParallax = false;
    unique_ptr<Panel> panel;
    unique_ptr<LockClient> lockClient;
    unique_ptr<ClockPlacementService> clockPlacement;
    unique_ptr<WindowHintService> windowHint;
    unique_ptr<WindowSwitcher> windowSwitcher;
    unique_ptr<capture::ScreenshotService> screenshot;
    auto toSwitcherConfig = [](const SwitcherConfig &c) {
        WindowSwitcher::Config s;
        WindowSwitcher::parseStyle(c.style, s.style);
        s.showThumbnails = c.showThumbnails;
        WindowSwitcher::parseScope(c.defaultScope, s.defaultScope);
        s.backdropOpacity = c.backdropOpacity;
        s.cardScale = c.cardScale;
        s.showHints = c.showHints;
        return s;
    };
    auto toScreenshotSettings = [](const ScreenshotConfig &c) {
        capture::ScreenshotSettings s;
        s.freezeScreen = c.freezeScreen;
        s.smartDetect = c.smartDetect;
        s.confirmRegion = c.confirmRegion;
        s.rememberLastRegion = c.rememberLastRegion;
        s.showMagnifier = c.showMagnifier;
        s.showDimensions = c.showDimensions;
        s.hintTop = c.hintTop;
        s.showCursor = c.showCursor;
        s.dimOpacity = c.dimOpacity;
        s.saveToFile = c.saveToFile;
        s.copyToClipboard = c.copyToClipboard;
        s.directory = c.directory;
        s.filenamePattern = c.filenamePattern;
        s.appendModeSuffix = c.appendModeSuffix;
        s.format = c.format;
        s.quality = c.quality;
        s.pipeToCommand = c.pipeToCommand;
        s.pipeCommand = c.pipeCommand;
        s.ocrEnabled = c.ocrEnabled;
        s.ocrBackend = c.ocrBackend;
        s.ocrLanguage = c.ocrLanguage;
        s.ocrPsm = c.ocrPsm;
        s.ocrAutoCopy = c.ocrAutoCopy;
        s.ocrShowResult = c.ocrShowResult;
        s.ocrCommand = c.ocrCommand;
        return s;
    };
    // Destroyed BEFORE panel/bars/wallpapers/barHost/lockClient/clockPlacement
    // even during exception unwind, so WaylandConnection::cleanup never calls
    // a dangling output callback (e.g. Devices::notifyOutputsChanged).
    struct WaylandCallbackGuard {
        WaylandConnection &w;
        ~WaylandCallbackGuard() {
            w.setOutputLifecycleCallbacks({}, {});
            w.setOutputChangeCallback({});
            w.setPointerEventCallback({});
            w.setKeyboardEventCallback({});
            w.setKeyboardFocusCallback({});
            w.setKeyboardModifiersCallback({});
        }
    } waylandCallbackGuard{wayland};
    bool remoteLockStandby = false;
    bool standbyClearPending = false;
    bool lockReflowActive = false;
    long long lockReflowUntil = 0;
    Panel::ReturnState interrupted;
    struct OutputFullscreen {
        bool fullscreen = false;
        bool pinned = false;
    };
    bool fullscreenAutoHide = true;
    unordered_map<string, OutputFullscreen> outputFullscreen;
    auto applyFullscreenToBar = [&](Bar &target) {
        const auto &name = target.outputName();
        OutputFullscreen state{};
        if (!name.empty()) {
            if (auto it = outputFullscreen.find(name); it != outputFullscreen.end())
                state = it->second;
        }
        target.setFullscreenState(fullscreenAutoHide, state.fullscreen, state.pinned);
    };
    auto applyBarFullscreen = [&] {
        for (auto &b : bars)
            applyFullscreenToBar(*b);
    };
    auto hasOutput = [&](wl_output *out) {
        if (!out)
            return false;
        return ranges::any_of(wayland.outputs(), [out](const WaylandOutput &o) { return o.output == out; });
    };
    auto resolveTargetOutput = [&](wl_output *preferred = nullptr) -> wl_output * {
        if (preferred && hasOutput(preferred))
            return preferred;
        if (auto focused = ranges::find(niri.workspaces, true, &Niri::Workspace::focused);
            focused != niri.workspaces.end() && !focused->output.empty()) {
            for (const auto &o : wayland.outputs())
                if (o.output && o.connectorName == focused->output)
                    return o.output;
        }
        if (auto *last = wayland.lastPointerOutput(); last && hasOutput(last))
            return last;
        for (const auto &o : wayland.outputs())
            if (o.output)
                return o.output;
        return nullptr;
    };
    auto syncPanelPin = [&] {
        const bool panelActive = panel && !panel->finished;
        const bool cover = panelActive && panel->coverActive();
        const bool lockStandby = (lockClient && lockClient->holdsDesktop()) || remoteLockStandby;
        const bool hintHeld = windowHint && windowHint->held();
        const bool screenshotBusy = screenshot && screenshot->busy();
        wl_output *panelOut = panelActive ? panel->targetOutput() : nullptr;
        for (auto &b : bars) {
            const bool onThis = panelActive && (!panelOut || !b->targetOutput() || panelOut == b->targetOutput());
            const bool hintOnThis =
                hintHeld && (windowHint->targetOutputName().empty() || b->outputName() == windowHint->targetOutputName());
            b->setLocalOverlayState((onThis || hintOnThis) && !lockStandby, (onThis && cover) || lockStandby);
            const bool shoulderOverlay = onThis || screenshotBusy;
            b->setShoulderOverlayOcclusion(shoulderOverlay, shoulderOverlay);
        }
    };
    auto syncClockPlacement = [&] {
        if (!clockPlacement || !barHost)
            return;
        vector<pair<int, int>> sizes;
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output)
                continue;
            const int w = int(lround(wo.logicalWidth > 0 ? wo.logicalWidth : wo.effectiveLogicalWidth()));
            const int h = int(lround(wo.logicalHeight > 0 ? wo.logicalHeight : wo.effectiveLogicalHeight()));
            if (w > 0 && h > 0)
                sizes.emplace_back(w, h);
        }
        clockPlacement->configure(barHost->settings.lockClockAutoPlacement, wallpaperConfig.path, sizes);
    };
    bool barsStarted = false;
    bool wallpapersAllowed = !managed;
    bool outputsDirty = true;
    bool fullscreenDirty = true;
    bool wallpaperSourceDirty = false;
    uint64_t lastNiriRevision = ~0ULL;
    auto resolveParallaxForOutput = [&](const string &outName, int &colOut, int &colCountOut, int &wsIdxOut,
                                        int &wsCountOut) {
        colOut = 1;
        colCountOut = 1;
        wsIdxOut = 1;
        wsCountOut = 1;
        const Niri::Workspace *activeWs = nullptr;
        for (const auto &ws : niri.workspaces) {
            if (!outName.empty() && ws.output == outName && ws.active) {
                activeWs = &ws;
                break;
            }
        }
        if (!activeWs) {
            for (const auto &ws : niri.workspaces) {
                if (ws.focused) {
                    activeWs = &ws;
                    break;
                }
            }
        }
        if (!activeWs) {
            for (const auto &ws : niri.workspaces) {
                if (outName.empty() || ws.output == outName) {
                    activeWs = &ws;
                    break;
                }
            }
        }
        if (!activeWs)
            return;
        wsIdxOut = max(1, activeWs->index);
        const string &targetOutput = !outName.empty() ? outName : activeWs->output;
        int maxEffectiveWs = wsIdxOut;
        for (const auto &ws : niri.workspaces) {
            if (!targetOutput.empty() && ws.output != targetOutput)
                continue;
            bool hasWindow = ws.activeWindow != 0;
            if (!hasWindow) {
                for (const auto &w : niri.windows)
                    if (w.workspace == ws.id) {
                        hasWindow = true;
                        break;
                    }
            }
            if (ws.active || hasWindow)
                maxEffectiveWs = max(maxEffectiveWs, max(1, ws.index));
        }
        wsCountOut = max(1, maxEffectiveWs);
        int maxTiledCol = 0;
        for (const auto &w : niri.windows)
            if (w.workspace == activeWs->id && w.position.first != ~0u && w.position.first >= 1)
                maxTiledCol = max(maxTiledCol, int(w.position.first));
        colCountOut = max(1, maxTiledCol);
        if (auto it = lastTiledColByWorkspace.find(activeWs->id); it != lastTiledColByWorkspace.end())
            colOut = clamp(it->second, 1, colCountOut);
    };
    auto syncWallpaperParallax = [&](bool immediate = false) {
        if (niri.workspaces.empty())
            return;
        if (!niriReadyForParallax) {
            bool waitingForWindows = false;
            if (niri.windows.empty()) {
                for (const auto &ws : niri.workspaces)
                    if (ws.active && ws.activeWindow != 0) {
                        waitingForWindows = true;
                        break;
                    }
            }
            if (waitingForWindows)
                return;
            immediate = true;
            niriReadyForParallax = true;
        }
        for (auto it = lastTiledColByWorkspace.begin(); it != lastTiledColByWorkspace.end();) {
            if (ranges::find(niri.workspaces, it->first, &Niri::Workspace::id) == niri.workspaces.end())
                it = lastTiledColByWorkspace.erase(it);
            else
                ++it;
        }
        for (const auto &ws : niri.workspaces) {
            const Niri::Window *activeWin = nullptr;
            if (ws.activeWindow != 0) {
                auto wit = ranges::find(niri.windows, ws.activeWindow, &Niri::Window::id);
                if (wit != niri.windows.end() && wit->workspace == ws.id)
                    activeWin = &*wit;
            }
            if (!activeWin) {
                for (const auto &w : niri.windows)
                    if (w.workspace == ws.id && w.focused) {
                        activeWin = &w;
                        break;
                    }
            }
            int maxTiledCol = 0;
            for (const auto &w : niri.windows)
                if (w.workspace == ws.id && w.position.first != ~0u && w.position.first >= 1)
                    maxTiledCol = max(maxTiledCol, int(w.position.first));
            if (activeWin && activeWin->position.first != ~0u && activeWin->position.first >= 1) {
                lastTiledColByWorkspace[ws.id] = int(activeWin->position.first);
            } else if (maxTiledCol == 0) {
                lastTiledColByWorkspace[ws.id] = 1;
            } else if (auto it = lastTiledColByWorkspace.find(ws.id); it != lastTiledColByWorkspace.end()) {
                it->second = clamp(it->second, 1, maxTiledCol);
            } else {
                lastTiledColByWorkspace[ws.id] = 1;
            }
        }
        for (auto &wp : wallpapers) {
            int col = 1, colCount = 1, wsIdx = 1, wsCount = 1;
            resolveParallaxForOutput(wp->outputName(), col, colCount, wsIdx, wsCount);
            wp->setParallaxTarget(col, colCount, wsIdx, wsCount, immediate);
        }
    };
    auto syncOverviewBackdrops = [&] {
        if (!shell || managed || !barsStarted || !overviewBackdropConfig.enabled) {
            if (!overviewBackdrops.empty()) {
                trace("overview_backdrop_cleared", "count=%zu", overviewBackdrops.size());
                overviewBackdrops.clear();
            }
            return;
        }
        for (auto it = overviewBackdrops.begin(); it != overviewBackdrops.end();) {
            if ((*it)->finished) {
                trace("overview_backdrop_removed", "output=%s reason=closed remaining=%zu",
                      (*it)->outputName().c_str(), overviewBackdrops.size() - 1);
                it = overviewBackdrops.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output)
                continue;
            auto it = ranges::find(overviewBackdrops, wo.output,
                                   [](const unique_ptr<OverviewBackdropSurface> &o) { return o->targetOutput(); });
            if (it != overviewBackdrops.end()) {
                (*it)->setOutputName(wo.connectorName);
                continue;
            }
            auto created = make_unique<OverviewBackdropSurface>(wayland, renderer, wo.output, wo.connectorName,
                                                                overviewBackdropConfig);
            if (!created->initialize()) {
                trace("overview_backdrop_failed", "output=%s", wo.connectorName.c_str());
                continue;
            }
            trace("overview_backdrop_added", "output=%s total=%zu", created->outputName().c_str(),
                  overviewBackdrops.size() + 1);
            overviewBackdrops.push_back(std::move(created));
        }
    };
    auto pushOverviewBackdropConfig = [&] {
        syncOverviewBackdrops();
        for (auto &o : overviewBackdrops)
            o->setConfig(overviewBackdropConfig);
    };
    auto syncWallpapers = [&] {
        if (!shell || !wallpapersAllowed || !barsStarted)
            return;
        for (auto it = wallpapers.begin(); it != wallpapers.end();) {
            if ((*it)->finished) {
                trace("wallpaper_output_removed", "output=%s reason=closed remaining=%zu",
                      (*it)->outputName().c_str(), wallpapers.size() - 1);
                it = wallpapers.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output)
                continue;
            auto it = ranges::find(wallpapers, wo.output,
                                   [](const unique_ptr<WallpaperSurface> &w) { return w->targetOutput(); });
            if (it != wallpapers.end()) {
                (*it)->setOutputName(wo.connectorName);
                continue;
            }
            auto created =
                make_unique<WallpaperSurface>(wayland, renderer, wo.output, wo.connectorName, wallpaperConfig, managed);
            created->onSourceReady = [&] { wallpaperSourceDirty = true; };
            wl_output *wpOut = wo.output;
            created->onBackdropUpdated = [wpOut, &bars] {
                for (auto &b : bars) {
                    if (!b->targetOutput() || b->targetOutput() == wpOut)
                        b->requestUpdate();
                }
            };
            if (!created->initialize()) {
                trace("wallpaper_output_failed", "output=%s", wo.connectorName.c_str());
                continue;
            }
            if (niriReadyForParallax) {
                int col = 1, colCount = 1, wsIdx = 1, wsCount = 1;
                resolveParallaxForOutput(wo.connectorName, col, colCount, wsIdx, wsCount);
                created->setParallaxTarget(col, colCount, wsIdx, wsCount, true);
            }
            trace("wallpaper_output_added", "output=%s total=%zu", created->outputName().c_str(), wallpapers.size() + 1);
            wallpapers.push_back(std::move(created));
        }
    };
    auto syncOutputs = [&] {
        outputsDirty = false;
        if (!barHost || !barsStarted)
            return;
        for (auto it = bars.begin(); it != bars.end();) {
            if ((*it)->finished) {
                trace("bar_output_removed", "output=%s reason=closed remaining=%zu", (*it)->outputName().c_str(),
                      bars.size() - 1);
                it = bars.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output)
                continue;
            auto it = ranges::find(bars, wo.output, [](const unique_ptr<Bar> &b) { return b->targetOutput(); });
            if (it != bars.end()) {
                (*it)->setOutputName(wo.connectorName);
                continue;
            }
            auto created = make_unique<Bar>(wayland, renderer, niri, index, *barHost, wo.output, wo.connectorName);
            Bar *raw = created.get();
            created->setOutputChangedHandler([raw, &applyFullscreenToBar] { applyFullscreenToBar(*raw); });
            wl_output *barOut = wo.output;
            created->setWallpaperBackdropProvider([barOut, &wallpapers]() -> WallpaperBackdropSnapshot {
                for (const auto &wp : wallpapers) {
                    if (wp && !wp->finished && (!barOut || wp->targetOutput() == barOut))
                        return wp->backdropSnapshot();
                }
                return {};
            });
            if (!created->initialize()) {
                trace("bar_output_failed", "output=%s", wo.connectorName.c_str());
                continue;
            }
            created->setOutputName(wo.connectorName);
            applyFullscreenToBar(*created);
            trace("bar_output_added", "output=%s total=%zu", created->outputName().c_str(), bars.size() + 1);
            bars.push_back(std::move(created));
        }
        syncWallpapers();
        syncOverviewBackdrops();
        if (shell && !managed && barHost) {
            if (!screenCorners)
                screenCorners = make_unique<ScreenCorners>(wayland, renderer);
            screenCorners->setConfig({barHost->settings.cornerRadius, barHost->settings.bottom,
                                      barHost->settings.floating, barsStarted && !bars.empty()});
            screenCorners->syncOutputs();
        }
        syncPanelPin();
        syncClockPlacement();
    };
    auto recomputeStandaloneFullscreen = [&] {
        if (managed || !barHost)
            return;
        unordered_map<string, OutputFullscreen> next;
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output || wo.connectorName.empty())
                continue;
            const string name = wo.connectorName;
            bool full = false;
            const double ow = wo.logicalWidth > 0 ? wo.logicalWidth : wo.effectiveLogicalWidth();
            const double oh = wo.logicalHeight > 0 ? wo.logicalHeight : wo.effectiveLogicalHeight();
            const double slack = 3.0 / max(0.5f, wo.configuredScale()) + 0.5;
            if (ow > 0 && oh > 0) {
                for (const auto &ws : niri.workspaces) {
                    if (!ws.active || ws.output != name)
                        continue;
                    const Niri::Window *target = nullptr, *sole = nullptr;
                    int count = 0;
                    for (const auto &w : niri.windows) {
                        if (w.workspace != ws.id)
                            continue;
                        ++count;
                        sole = &w;
                        if (ws.activeWindow && w.id == ws.activeWindow)
                            target = &w;
                    }
                    if (!target) {
                        for (const auto &w : niri.windows)
                            if (w.workspace == ws.id && w.focused) {
                                target = &w;
                                break;
                            }
                    }
                    if (!target && count == 1)
                        target = sole;
                    if (target && target->tileWidth > 0 && target->tileHeight > 0 &&
                        fabs(target->tileWidth - ow) <= slack && fabs(target->tileHeight - oh) <= slack) {
                        full = true;
                        break;
                    }
                }
            }
            next[name] = {full, false};
        }
        bool changed = next.size() != outputFullscreen.size();
        if (!changed) {
            for (const auto &[name, state] : next) {
                auto it = outputFullscreen.find(name);
                if (it == outputFullscreen.end() || it->second.fullscreen != state.fullscreen)
                    changed = true;
            }
        }
        outputFullscreen = std::move(next);
        if (changed) {
            for (const auto &[name, state] : outputFullscreen)
                trace("fullscreen_state", "output=%s fullscreen=%d enabled=%d", name.c_str(),
                      state.fullscreen ? 1 : 0, fullscreenAutoHide ? 1 : 0);
            applyBarFullscreen();
        }
    };
    std::function<void()> togglePreferences;
    std::function<void()> reloadStandalone;
    std::function<void()> refreshPrefs;
    std::function<void()> syncPowerSavingState;
    std::function<bool(const std::string &, wl_output *, bool, float, float)> applyWallpaperPath;
    std::function<std::string(int)> stepWallpaper;
    bool lastEffectiveReducedMotion = lazer::reducedMotion();
    bool lastEffectiveEffectsSuppressed = false;
    if (shell) {
        barHost = make_unique<BarHost>(wayland, renderer, index, managed);
        barHost->controls.wallpaperCatalog = &wallpaperCatalog;
        barHost->controls.systemControl = &systemControl;
        barHost->controls.ripple.setEnabled(barHost->settings.ripplePulse);
        barHost->controls.ripple.setStartupMuted(true);
        barHost->controls.ripple.onChanged = [&] {
            for (auto &b : bars)
                b->wakeRipple();
            if (barHost && barHost->controls.toasts)
                barHost->controls.toasts->wakeRipple();
        };
        barHost->controls.onFocusWindow = [&](uint64_t id) { niri.focusWindow(id); };
        barHost->controls.resolveOutput = [&]() -> wl_output * { return resolveTargetOutput(); };
        barHost->controls.onOpenPreferences = [&] {
            if (togglePreferences)
                togglePreferences();
        };
        barHost->controls.onPreferencesOpened = [&] {
            if (managed || !barHost)
                return;
            fontCatalog.ensureLoaded();
            presetCatalog.ensureLoaded();
            wallpaperCatalog.configure(barHost->settings.wallpaperDir, barHost->settings.wallpaperPath,
                                       barHost->settings.wallpaperRecursive, barHost->settings.wallpaperSort);
            if (palettes)
                palettes->requestPreviews(wallpaperConfig.path);
            if (refreshPrefs)
                refreshPrefs();
        };
        barHost->controls.onWallpaperPageOpened = [&] {
            if (managed || !barHost)
                return;
            wallpaperCatalog.configure(barHost->settings.wallpaperDir, barHost->settings.wallpaperPath,
                                       barHost->settings.wallpaperRecursive, barHost->settings.wallpaperSort);
        };
        barHost->controls.onSetWallpaper = [&](const std::string &path, wl_output *out, bool hasOrigin, float ox,
                                               float oy) {
            if (applyWallpaperPath)
                applyWallpaperPath(path, out, hasOrigin, ox, oy);
        };
        barHost->controls.onStepWallpaper = [&](int dir) {
            if (stepWallpaper)
                stepWallpaper(dir);
        };
        barHost->controls.onPickWallpaperFile = [&] {
            if (managed || !barHost)
                return;
            barHost->controls.wallpaperPathError.clear();
            string startDir = wallpaperCatalog.resolvedDir();
            if (!barHost->settings.wallpaperPath.empty()) {
                const auto parent = std::filesystem::path(barHost->settings.wallpaperPath).parent_path();
                if (!parent.empty())
                    startDir = parent.string();
            }
            if (filePicker.request(FilePicker::Kind::WallpaperFile, startDir)) {
                barHost->controls.wallpaperFilePickerBusy = true;
                if (refreshPrefs)
                    refreshPrefs();
                barHost->controls.wallpaperCatalogChanged();
            }
        };
        barHost->controls.onPickWallpaperDir = [&] {
            if (managed || !barHost)
                return;
            barHost->controls.wallpaperDirError.clear();
            const string startDir = !barHost->settings.wallpaperDir.empty() ? barHost->settings.wallpaperDir
                                                                            : wallpaperCatalog.resolvedDir();
            if (filePicker.request(FilePicker::Kind::WallpaperDirectory, startDir)) {
                barHost->controls.wallpaperDirPickerBusy = true;
                if (refreshPrefs)
                    refreshPrefs();
                barHost->controls.wallpaperCatalogChanged();
            }
        };
        barHost->controls.onPickScreenshotDir = [&] {
            if (managed || !barHost)
                return;
            barHost->controls.screenshotDirError.clear();
            string startDir = barHost->settings.screenshot.directory;
            if (startDir.empty()) {
                if (const char *pics = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES); pics && *pics)
                    startDir = string(pics);
            }
            if (filePicker.request(FilePicker::Kind::ScreenshotDirectory, startDir)) {
                barHost->controls.screenshotDirPickerBusy = true;
                if (refreshPrefs)
                    refreshPrefs();
            }
        };
        barHost->controls.onScreenshotAction = [&](string_view act, wl_output *out) {
            if (managed || !screenshot)
                return;
            if (act == "region")
                screenshot->startRegion(out, true);
            else if (act == "fullscreen")
                screenshot->startFullscreen(out, true);
            else if (act == "all")
                screenshot->startAllOutputs(true);
            else if (act == "window")
                screenshot->startWindow(out, true);
            else if (act == "ocr")
                screenshot->startOcrRegion(out, true);
            else if (act == "ocrFullscreen")
                screenshot->startOcrFullscreen(out, true);
            else if (act == "color")
                screenshot->startColorPick(out, true);
        };
        barHost->controls.onRefreshWallpaperCatalog = [&] {
            if (managed || !barHost)
                return;
            wallpaperCatalog.configure(barHost->settings.wallpaperDir, barHost->settings.wallpaperPath,
                                       barHost->settings.wallpaperRecursive, barHost->settings.wallpaperSort);
            wallpaperCatalog.refresh();
            barHost->controls.wallpaperCatalogChanged();
        };
        barHost->controls.onGeocodeCity = [&](const std::string &city) {
            if (managed || !barHost)
                return;
            geocoder.request(city);
            if (refreshPrefs)
                refreshPrefs();
        };
        barHost->controls.onStandaloneConfigChanged = [&] {
            if (reloadStandalone)
                reloadStandalone();
        };
        barHost->controls.isLayoutMode = [&] { return barHost && barHost->layoutMode; };
        barHost->controls.onSetLayoutMode = [&](bool enabled) {
            if (barHost)
                barHost->setLayoutMode(enabled);
        };
        barHost->onLayoutModeChanged = [&] {
            for (auto &b : bars) {
                applyFullscreenToBar(*b);
                b->invalidate();
            }
        };
        barHost->onMoveWidget = [&](const string &instanceKey, int dstSection, int dstIndex) {
            if (managed || instanceKey.empty())
                return;
            const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
                lazer::applyMoveWidget(doc, instanceKey, dstSection, dstIndex);
            });
            if (written.ok) {
                trace("config_write", "domain=layout ok=1 action=drag-move key=%s dst=%d:%d via=standalone",
                      instanceKey.c_str(), dstSection, dstIndex);
                if (reloadStandalone)
                    reloadStandalone();
            } else {
                trace("config_write_failed", "domain=layout error=%s action=drag-move key=%s", written.error.c_str(),
                      instanceKey.c_str());
            }
        };
        barHost->controls.onVisualUpdate = [&] {
            for (auto &b : bars)
                b->requestUpdate();
        };
        barHost->controls.onClockRollover = [&](clock_easter::Tier tier) {
            for (auto &b : bars)
                b->triggerClockRollover(tier);
        };
    }
    clock_easter::Tier startupRolloverTier =
        (!managed && barHost) ? clock_easter::checkAndRecordStartupRollover() : clock_easter::Tier::None;
    long long startupRolloverDueUs = 0;
    if (shell && barHost) {
        palettes = make_unique<PaletteService>();
        if (!managed) {
            barHost->systemScheme = systemScheme.mode();
            const auto &settings = barHost->settings;
            wallpaperConfig.path = settings.wallpaperPath;
            wallpaperConfig.mode = settings.wallpaperMode;
            wallpaperConfig.parallax = settings.wallpaperParallax;
            wallpaperConfig.parallaxHorizontal = settings.wallpaperParallaxHorizontal;
            wallpaperConfig.parallaxVertical = settings.wallpaperParallaxVertical;
            wallpaperConfig.parallaxMode = settings.wallpaperParallaxMode;
            wallpaperConfig.parallaxSingleAlign = settings.wallpaperParallaxSingleAlign;
            wallpaperConfig.parallaxCurve = settings.wallpaperParallaxCurve;
            wallpaperConfig.parallaxSpan = settings.wallpaperParallaxSpan;
            wallpaperConfig.parallaxZoom = settings.wallpaperParallaxZoom;
            GDateTime *dt = g_date_time_new_now_local();
            wallpaperConfig.light = effectiveLight(settings, dt, barHost->systemScheme);
            g_date_time_unref(dt);
            overviewBackdropConfig.enabled = settings.overviewBackground;
            overviewBackdropConfig.solid = settings.overviewBackgroundSolid;
            overviewBackdropConfig.blur = settings.overviewBackgroundBlur;
            overviewBackdropConfig.tint = settings.overviewBackgroundTint;
            overviewBackdropConfig.path = settings.wallpaperPath;
            overviewBackdropConfig.mode = settings.wallpaperMode;
            overviewBackdropConfig.light = wallpaperConfig.light;
            overviewBackdropConfig.reducedMotion = wallpaperConfig.reducedMotion;
            const bool presetActive = !settings.themeAdaptation && !settings.presetScheme.empty();
            palettes->startStandalone(wallpaperConfig.path, settings.themeScheme, wallpaperConfig.light,
                                      settings.themeAdaptation || !settings.presetScheme.empty(),
                                      presetActive ? settings.presetScheme : std::string{});
            wallpaperCatalog.configure(settings.wallpaperDir, settings.wallpaperPath, settings.wallpaperRecursive,
                                       settings.wallpaperSort);
        }
    }
    if (!managed && barHost) {
        appThemes = make_unique<AppThemeService>();
        syncAppThemes = [&] {
            if (!appThemes || !barHost)
                return;
            AppThemeService::State state;
            const auto &settings = barHost->settings;
            state.syncAppThemes = settings.syncAppThemes;
            state.syncSystemTheme = settings.syncSystemTheme;
            state.terminalClearText = settings.terminalClearText;
            state.niriAnimationPreset = settings.niriAnimationPreset;
            state.presetActive = !settings.themeAdaptation && !settings.presetScheme.empty();
            state.presetScheme = settings.presetScheme;
            state.palettePath = PaletteService::cachePath();
            state.paletteReady = palettes && palettes->valid() &&
                (state.presetActive || g_file_test(state.palettePath.c_str(), G_FILE_TEST_IS_REGULAR));
            state.mode = wallpaperConfig.light ? "light" : "dark";
            state.paletteRevision = palettes ? palettes->revision() : 0;
            appThemes->update(state);
        };
    }
    wayland.setOutputChangeCallback([&] {
        outputsDirty = true;
        fullscreenDirty = true;
        if (barHost && barHost->controls.standalone)
            barHost->controls.standalone->notifyOutputsChanged();
    });
    wayland.setOutputLifecycleCallbacks(
        [&](wl_output *) {
            outputsDirty = true;
            fullscreenDirty = true;
            if (barHost && barHost->controls.standalone)
                barHost->controls.standalone->notifyOutputsChanged();
        },
        [&](wl_output *out) {
            if (barHost && barHost->controls.standalone)
                barHost->controls.standalone->notifyOutputsChanged();
            if (!out)
                return;
            fullscreenDirty = true;
            if (barHost)
                barHost->controls.outputRemoved(out);
            if (screenshot)
                screenshot->onOutputRemoved(out);
            if (windowSwitcher)
                windowSwitcher->onOutputRemoved(out);
            if (panel && panel->targetOutput() == out) {
                panel.reset();
                if (sources.mode != Sources::Apps)
                    sources.load(Sources::Apps);
                if (barHost)
                    barHost->controls.suppressed = false;
                trace("unmapped", "reason=output_removed");
            }
            for (auto it = bars.begin(); it != bars.end();) {
                if ((*it)->targetOutput() == out) {
                    trace("bar_output_removed", "output=%s reason=hotplug remaining=%zu", (*it)->outputName().c_str(),
                          bars.size() - 1);
                    it = bars.erase(it);
                } else {
                    ++it;
                }
            }
            if (screenCorners)
                screenCorners->removeOutput(out);
            for (auto it = wallpapers.begin(); it != wallpapers.end();) {
                if ((*it)->targetOutput() == out) {
                    trace("wallpaper_output_removed", "output=%s reason=hotplug remaining=%zu",
                          (*it)->outputName().c_str(), wallpapers.size() - 1);
                    it = wallpapers.erase(it);
                } else {
                    ++it;
                }
            }
            for (auto it = overviewBackdrops.begin(); it != overviewBackdrops.end();) {
                if ((*it)->targetOutput() == out) {
                    trace("overview_backdrop_removed", "output=%s reason=hotplug remaining=%zu",
                          (*it)->outputName().c_str(), overviewBackdrops.size() - 1);
                    it = overviewBackdrops.erase(it);
                } else {
                    ++it;
                }
            }
            outputsDirty = true;
        });
    // Quickshell owns the compatibility session. Wait for its bar to yield
    // and exit on EOF even if the parent is terminated without a shutdown.
    if (managed) {
        // Older Quick hosts ignore the optional announcement.
        // A bar that depends on host Bluetooth must not displace an older host.
        puts(barHost && barHost->hasBluetooth() ? "hello:1:ordered-receipts:bluetooth:multi-output"
                                                : "hello:1:ordered-receipts:multi-output");
        puts("ready");
        fflush(stdout);
        pollfd ack{STDIN_FILENO, POLLIN, 0};
        char token = 0;
        if (poll(&ack, 1, 5000) <= 0 || read(STDIN_FILENO, &token, 1) != 1 || token != '+')
            throw runtime_error("missing shell handoff");
    }
    HostBridge bridge;
    lazer::ConfigLease configLease;
    if (barHost)
        barHost->controls.configLease = &configLease;
    int hostReservation = 48;
    lazer::Look look;
    SessionActions sessionActions;
    sessionActions.onFinished = [&](const std::string &action, bool ok) {
        if (panel)
            panel->coverSessionFinished(action, ok);
    };
    if (shell && !managed) {
        clockPlacement = make_unique<ClockPlacementService>();
        lockClient = make_unique<LockClient>();
        windowHint = make_unique<WindowHintService>();
        windowSwitcher = make_unique<WindowSwitcher>(wayland, renderer, niri, index);
        screenshot = make_unique<capture::ScreenshotService>(wayland, renderer, niri);
        if (barHost) {
            windowSwitcher->setConfig(toSwitcherConfig(barHost->settings.switcher));
            windowSwitcher->setTopInset(barHost->topInset());
            screenshot->setSettings(toScreenshotSettings(barHost->settings.screenshot));
            screenshot->setNotices(barHost->controls.notices.get());
            if (barHost->controls.notices) {
                barHost->controls.notices->onLocalAction = [&](const string &key, const string &act) {
                    if (screenshot)
                        screenshot->handleNotificationAction(key, act);
                };
            }
            screenshot->setInsetsProvider([&] {
                vector<capture::OutputInsets> out;
                for (const auto &b : bars) {
                    if (!b)
                        continue;
                    const bool shown = b->revealed();
                    out.push_back({b->outputName(), shown ? barHost->topInset() : 0, shown ? barHost->bottomInset() : 0});
                }
                return out;
            });
            screenshot->setBeforeCaptureHook([&] {
                if (barHost) {
                    barHost->controls.dismiss(true);
                    barHost->controls.closeLeftSidebar(true);
                    barHost->controls.closeSidebar(true);
                    if (barHost->controls.notices) {
                        for (const auto &entry : barHost->controls.notices->history)
                            if (entry.popup)
                                barHost->controls.notices->dismiss(entry.id);
                    }
                    barHost->controls.resetToasts();
                }
                if (panel && panel->open)
                    panel->setOpen(false);
                if (windowSwitcher)
                    windowSwitcher->close();
            });
            screenshot->setOnOcrCapabilitiesChanged([&] {
                if (!managed && barHost && refreshPrefs &&
                    ((panel && panel->open && panel->editingPreferences()) ||
                     barHost->controls.isLeftSidebarOpen())) {
                    refreshPrefs();
                    if (panel)
                        panel->preferencesChanged();
                }
            });
        }
        screenshot->probeOcrAsync();
    }
    auto hintSuppressed = [&]() -> bool {
        return (panel && !panel->finished) || (lockClient && lockClient->active()) || remoteLockStandby ||
               (screenshot && screenshot->busy()) || (windowSwitcher && windowSwitcher->isOpen());
    };
    auto publishWindowHint = [&] {
        if (!windowHint || !barHost)
            return;
        wl_output *out = nullptr;
        if (const auto &name = windowHint->targetOutputName(); !name.empty()) {
            for (const auto &o : wayland.outputs())
                if (o.output && o.connectorName == name) {
                    out = o.output;
                    break;
                }
        }
        if (!out)
            out = resolveTargetOutput();
        float centerX = 640.f;
        for (const auto &b : bars) {
            if (b->targetOutput() == out && b->width() > 0) {
                centerX = b->width() / 2.f;
                break;
            }
        }
        barHost->controls.updateWindowHint(windowHint->snapshot(), out, centerX);
    };
    auto syncStandaloneCover = [&] {
        if (managed || !shell)
            return;
        auto &cover = index.cover;
        cover.enabled = true;
        cover.labels = {"确认", "取消", "会话操作失败", "注销", "已请求 注销", "重启", "已请求 重启", "关机", "已请求 关机"};
        const Color border = look.light ? rgba(0, 0, 0, 0.14f) : rgba(1, 1, 1, 0.16f);
        const Color error = look.error;
        const array<Color, 4> colors{look.surface, border, look.hoverFill, error};
        for (size_t i = 0; i < colors.size(); ++i)
            cover.colors[i] = {colors[i].r, colors[i].g, colors[i].b, colors[i].a};
    };
    if (!managed && shell) {
        index.setStandaloneCommands();
        syncStandaloneCover();
    }
    auto syncLockBackdrop = [&] {
        if (!lockClient)
            return;
        LockScreen::Backdrop backdrop;
        backdrop.light = wallpaperConfig.light;
        backdrop.adapt = barHost ? (barHost->settings.themeAdaptation || !barHost->settings.presetScheme.empty()) : true;
        backdrop.flashGlow = barHost ? (barHost->settings.flashGlow && !barHost->controls.suppressEffects) : true;
        backdrop.lockClockAutoPlacement = barHost ? barHost->settings.lockClockAutoPlacement : true;
        if (palettes && palettes->valid())
            backdrop.palette = palettes->current();
        backdrop.wallpaper = wallpaperConfig.path;
        if (barHost) {
            backdrop.monoFontFamily = barHost->settings.monoFontFamily;
            backdrop.uiFontFamily = barHost->settings.uiFontFamily;
        }
        lockClient->setBackdrop(backdrop);
        syncClockPlacement();
    };
    bool reported = false;
    bool managedPaletteReceived = false;
    string startupCachePath;
    // Coalesce the first Niri, device and application snapshots. An opening
    // already in flight takes priority over the bar's cold font/shader work.
    const auto barDeadline = micros() + 100000;
    auto allBarsPresented = [&] {
        return !bars.empty() && ranges::all_of(bars, [](const unique_ptr<Bar> &b) { return b->presented; });
    };
    auto barTimeout = [&]() -> int {
        if (!barsStarted) {
            if (panel && !panel->settled())
                return -1;
            return max(0LL, (barDeadline - micros() + 999) / 1000);
        }
        int t = barHost->timeoutMs();
        if (windowHint) {
            int limit = windowHint->timeoutMs();
            if (limit >= 0 && (t < 0 || limit < t))
                t = limit;
        }
        for (const auto &b : bars) {
            int limit = b->timeoutMs();
            if (limit >= 0 && (t < 0 || limit < t))
                t = limit;
        }
        return t;
    };
    launcher::TextPrimer primer;
    const bool profile = getenv("AFLOAT_PERF_TRACE") != nullptr;
    int tracePolls = 0;
    long long nextSchemeCheck = 0;
    auto launch = [&](string_view cmd, wl_output *preferredOutput = nullptr) {
        // A new open or an explicit hide supersedes any pending return.
        interrupted = {};
        bool show = cmd != "close" && (cmd != "toggle" || !(panel && panel->open));
        tracePolls = profile && show ? 24 : 0;
        if (show) {
            if (managed) {
                puts("opening");
                fflush(stdout);
            }
            prewarm = false;
            if (windowSwitcher)
                windowSwitcher->close();
            if (barHost) {
                barHost->controls.dismissForOverlay();
                barHost->controls.suppressed = true;
            }
        }
        if (show && !index.loaded)
            index.refresh(shell);
        if (show && !panel) {
            panel = make_unique<Panel>(wayland, renderer, ime, index, sources, look,
                                       resolveTargetOutput(preferredOutput));
            panel->configLease = &configLease;
            panel->sessionActions = &sessionActions;
            panel->onConfigChanged = [&] {
                if (reloadStandalone)
                    reloadStandalone();
            };
            panel->onGeocodeCity = [&](const std::string &city) {
                if (managed || !barHost)
                    return;
                geocoder.request(city);
                refreshPrefs();
                if (panel)
                    panel->preferencesChanged();
            };
            panel->onPreferencesOpened = [&] {
                if (managed || !barHost)
                    return;
                fontCatalog.ensureLoaded();
                presetCatalog.ensureLoaded();
                if (palettes)
                    palettes->requestPreviews(wallpaperConfig.path);
                refreshPrefs();
                if (panel)
                    panel->preferencesChanged();
            };
            panel->onOpenSettingsRow = [&](int targetRow) {
                if (managed || !barHost)
                    return;
                wl_output *out = resolveTargetOutput(panel ? panel->targetOutput() : nullptr);
                if (panel)
                    panel->setOpen(false);
                syncPanelPin();
                barHost->controls.suppressed = false;
                if (!index.preferences.revision)
                    refreshPrefs();
                barHost->controls.openLeftSidebar("settings", targetRow, out);
            };
            if (barHost) {
                panel->setInsets(barHost->topInset(), barHost->bottomInset());
                panel->setScreenCornerRadius(barHost->settings.cornerRadius);
            } else if (managed) {
                panel->setInsets(max(0, hostReservation), max(0, -hostReservation));
            }
            if (!panel->initialize())
                throw runtime_error("layer surface creation");
        }
        if (show && panel)
            panel->selectMode(cmd == "openClipboard"   ? Sources::Clipboard
                              : cmd == "openShortcuts" ? Sources::Shortcuts
                                                       : Sources::Apps);
        if (panel)
            panel->setOpen(show);
        syncPanelPin();
    };
    refreshPrefs = [&] {
        if (managed || !barHost)
            return;
        presetCatalog.ensureLoaded();
        StandalonePrefsContext ctx;
        ctx.palette = palettes && palettes->valid() ? &palettes->current() : nullptr;
        ctx.palettes = palettes.get();
        ctx.presets = &presetCatalog;
        ctx.fonts = &fontCatalog;
        ctx.clockPlacement = clockPlacement.get();
        ctx.wallpaperCatalog = &wallpaperCatalog;
        ctx.locationError = &geocoder.error();
        ctx.wallpaperPathError = &barHost->controls.wallpaperPathError;
        ctx.wallpaperDirError = &barHost->controls.wallpaperDirError;
        ctx.screenshotDirError = &barHost->controls.screenshotDirError;
        if (screenshot) {
            const auto caps = screenshot->ocrCapabilities();
            ctx.ocrAvailableLangs = caps.tesseractLangs;
            if (!caps.probed) {
                ctx.ocrStatusNote = "正在检测 OCR 引擎…";
            } else if (caps.hasTesseract) {
                string langs;
                for (size_t i = 0; i < caps.tesseractLangs.size(); ++i) {
                    if (i > 0)
                        langs += ", ";
                    langs += caps.tesseractLangs[i];
                }
                const bool hasChi = ranges::find(caps.tesseractLangs, "chi_sim") != caps.tesseractLangs.end();
                ctx.ocrStatusNote = "Tesseract 就绪（已装语言: " + (langs.empty() ? string("无") : langs) +
                                    (hasChi ? "）" : "；安装 tesseract-data-chi_sim 可支持中文）");
            } else {
                ctx.ocrStatusNote = "未检测到 tesseract（可安装 tesseract，或切换为自定义 OCR 命令）";
            }
        }
        ctx.reducedMotion = wallpaperConfig.reducedMotion;
        ctx.floorColor = wallpaperConfig.light ? wallpaperConfig.floorLight : wallpaperConfig.floorDark;
        wl_output *previewOut =
            resolveTargetOutput(barHost->controls.leftSidebarTargetOutput()
                                    ? barHost->controls.leftSidebarTargetOutput()
                                    : (panel ? panel->targetOutput() : nullptr));
        string previewOutName;
        for (const auto &wo : wayland.outputs()) {
            if (!wo.output)
                continue;
            if (previewOut && wo.output != previewOut)
                continue;
            const double ow = wo.logicalWidth > 0 ? wo.logicalWidth : wo.effectiveLogicalWidth();
            const double oh = wo.logicalHeight > 0 ? wo.logicalHeight : wo.effectiveLogicalHeight();
            if (ow > 0 && oh > 0) {
                ctx.outputWidth = float(ow);
                ctx.outputHeight = float(oh);
            }
            previewOutName = wo.connectorName;
            break;
        }
        for (const auto &wp : wallpapers) {
            if (!wp)
                continue;
            if (previewOut && wp->targetOutput() != previewOut)
                continue;
            const auto [sw, sh] = wp->sourceSize();
            ctx.wallpaperSourceWidth = sw;
            ctx.wallpaperSourceHeight = sh;
            break;
        }
        resolveParallaxForOutput(previewOutName, ctx.parallaxCol, ctx.parallaxColCount, ctx.parallaxWs,
                                 ctx.parallaxWsCount);
        refreshStandalonePreferences(index, barHost->controls.hostLook.value_or(look), ctx);
        barHost->controls.preferencesChanged();
    };
    auto applyPalette = [&] {
        if (!palettes || !palettes->valid())
            return;
        const bool live = !managed || managedPaletteReceived;
        const auto &p = palettes->current();
        bool floorsChanged = false;
        if (managed && live) {
            if (p.light) {
                if (!(wallpaperConfig.floorLight == p.surface)) {
                    wallpaperConfig.floorLight = p.surface;
                    floorsChanged = true;
                }
            } else if (!(wallpaperConfig.floorDark == p.surface)) {
                wallpaperConfig.floorDark = p.surface;
                floorsChanged = true;
            }
        } else {
            if (palettes->hasDark() && !(wallpaperConfig.floorDark == palettes->dark().surface)) {
                wallpaperConfig.floorDark = palettes->dark().surface;
                floorsChanged = true;
            }
            if (palettes->hasLight() && !(wallpaperConfig.floorLight == palettes->light().surface)) {
                wallpaperConfig.floorLight = palettes->light().surface;
                floorsChanged = true;
            }
        }
        if (floorsChanged) {
            overviewBackdropConfig.floorDark = wallpaperConfig.floorDark;
            overviewBackdropConfig.floorLight = wallpaperConfig.floorLight;
            for (auto &w : wallpapers)
                w->setConfig(wallpaperConfig);
            for (auto &o : overviewBackdrops)
                o->setConfig(overviewBackdropConfig);
        }
        if (!live)
            return;
        if (!managed) {
            auto derived = p.look(lazer::reducedMotion());
            if (barHost && (!barHost->settings.flashGlow || barHost->controls.suppressEffects))
                derived.halo = derived.tickHalo = lazer::transparent;
            look = derived;
            if (barHost) {
                barHost->controls.hostLook = look;
                barHost->controls.refresh();
            }
            if (windowSwitcher)
                windowSwitcher->setLook(look);
        }
        if (barHost) {
            barHost->controls.themeSurface = p.surface;
            barHost->controls.themeAdapt = p.adapt;
            barHost->controls.themeRevision++;
        }
        for (auto &b : bars)
            b->invalidate();
        auto next = palette;
        next.primary = p.primary;
        next.onPrimary = p.onPrimary;
        next.primaryContainer = p.primaryContainer;
        next.secondary = p.secondary;
        next.onSecondary = p.onSecondary;
        next.tertiary = p.tertiary;
        next.onTertiary = p.onTertiary;
        next.error = p.error;
        next.onError = p.onError;
        next.surface = p.surface;
        next.onSurface = p.onSurface;
        next.onSurfaceVariant = p.onSurfaceVariant;
        next.surfaceContainerLow = p.surfaceContainerLow;
        next.surfaceContainerHigh = p.surfaceContainerHigh;
        next.surfaceContainerHighest = p.surfaceContainerHighest;
        next.outlineVariant = p.outline;
        next.shadow = p.shadow;
        setPalette(next);
        if (!managed && barHost) {
            refreshPrefs();
            if (panel)
                panel->setLook(look);
            if (screenshot)
                screenshot->setLook(look);
        }
        syncStandaloneCover();
        syncLockBackdrop();
        if (syncAppThemes)
            syncAppThemes();
    };
    auto syncFallbackPalette = [&] {
        auto next = palette;
        next.primary = look.accent;
        next.primaryContainer = look.logoTint;
        next.onSurface = look.ink;
        next.onSurfaceVariant = look.muted;
        next.surface = look.railInk;
        setPalette(next);
    };
    syncPowerSavingState = [&] {
        if (managed || !barHost)
            return;
        const auto &b = barHost->controls.devices.battery;
        const bool onBattery = b.known && b.available && !b.onAcPower;
        const auto &rm = barHost->settings.reducedMotionMode;
        const auto eval = power_policy::evaluatePowerSaving(barHost->settings, onBattery,
                                                            g_strcmp0(g_getenv("AFLOAT_REDUCED_MOTION"), "1") == 0);
        const bool nextReduce = eval.reduceMotion;
        const bool nextSuppress = eval.suppressEffects;
        const bool spectrum = eval.suppressSpectrum;
        if (nextReduce == lastEffectiveReducedMotion && nextSuppress == lastEffectiveEffectsSuppressed &&
            spectrum == barHost->controls.suppressSpectrum)
            return;
        lastEffectiveReducedMotion = nextReduce;
        lastEffectiveEffectsSuppressed = nextSuppress;
        lazer::setReducedMotion(nextReduce);
        barHost->controls.suppressSpectrum = spectrum;
        barHost->controls.suppressEffects = nextSuppress;
        barHost->controls.ripple.setSuppressEffects(nextSuppress);
        if (nextReduce)
            barHost->controls.ripple.clear();
        if (wallpaperConfig.reducedMotion != nextReduce) {
            wallpaperConfig.reducedMotion = nextReduce;
            for (auto &w : wallpapers)
                w->setConfig(wallpaperConfig);
        }
        if (overviewBackdropConfig.reducedMotion != nextReduce) {
            overviewBackdropConfig.reducedMotion = nextReduce;
            for (auto &o : overviewBackdrops)
                o->setConfig(overviewBackdropConfig);
        }
        if (palettes && palettes->valid()) {
            applyPalette();
        } else {
            look = lazer::fallbackLook(wallpaperConfig.light, barHost->settings.flashGlow && !nextSuppress);
            look.reduce = nextReduce;
            barHost->controls.hostLook = look;
            syncFallbackPalette();
            barHost->controls.refresh();
            if (panel)
                panel->setLook(look);
            if (screenshot)
                screenshot->setLook(look);
            if (windowSwitcher)
                windowSwitcher->setLook(look);
        }
        for (auto &bar : bars)
            bar->invalidate();
        syncLockBackdrop();
        trace("power_saving", "reduced_motion=%d suppress_effects=%d on_battery=%d mode=%s",
              nextReduce ? 1 : 0, nextSuppress ? 1 : 0, onBattery ? 1 : 0, rm.c_str());
    };
    syncPowerSavingState();
    if (palettes && palettes->valid()) {
        applyPalette();
    } else if (!managed && barHost) {
        look = lazer::fallbackLook(wallpaperConfig.light,
                                   barHost->settings.flashGlow && !barHost->controls.suppressEffects);
        look.reduce = lastEffectiveReducedMotion;
        barHost->controls.hostLook = look;
        if (screenshot)
            screenshot->setLook(look);
        if (windowSwitcher)
            windowSwitcher->setLook(look);
        syncFallbackPalette();
    }
    if (syncAppThemes)
        syncAppThemes();
    if (!managed && barHost && !index.preferences.revision)
        refreshPrefs();
    if (lockClient) {
        lockClient->onStandby = [&](bool active, bool photograph) {
            remoteLockStandby = active;
            if (active) {
                if (barHost) {
                    barHost->controls.dismiss(true);
                    barHost->controls.suppressed = true;
                }
                if (panel && panel->open)
                    launch("close");
                syncPanelPin();
                if (photograph) {
                    for (auto &b : bars)
                        b->setExclusiveReleased(true);
                    if (!niri.windows.empty()) {
                        lockReflowActive = true;
                        lockReflowUntil = micros() + 400'000;
                    } else {
                        lockReflowActive = false;
                        lockReflowUntil = 0;
                    }
                }
                standbyClearPending = true;
            } else {
                standbyClearPending = false;
                lockReflowActive = false;
                lockReflowUntil = 0;
                for (auto &b : bars)
                    b->setExclusiveReleased(false);
                if (barHost && !(panel && panel->open))
                    barHost->controls.suppressed = false;
                syncPanelPin();
            }
        };
        lockClient->onState = [&](bool, bool, bool) { syncPanelPin(); };
        syncLockBackdrop();
        lockClient->start();
    }
    applyWallpaperPath = [&](const std::string &rawPath, wl_output *preferredOut, bool hasOrigin, float ox,
                             float oy) -> bool {
        if (managed || !barHost)
            return false;
        const string normalized = wallpaper_util::normalizeUserPath(rawPath);
        if (!normalized.empty()) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(normalized, ec))
                return false;
        }
        barHost->controls.wallpaperPathError.clear();
        if (normalized == barHost->settings.wallpaperPath)
            return true;
        if (hasOrigin) {
            wl_output *targetOut = preferredOut ? preferredOut : resolveTargetOutput();
            for (auto &w : wallpapers) {
                if (w && (!targetOut || w->targetOutput() == targetOut))
                    w->setNextRevealOrigin(ox, oy);
                else if (w)
                    w->clearNextRevealOrigin();
            }
        } else {
            for (auto &w : wallpapers)
                if (w)
                    w->clearNextRevealOrigin();
        }
        const auto written = ConfigStore::set("settings", "appearance.wallpaperPath", nlohmann::json(normalized).dump());
        if (!written.ok) {
            trace("config_write_failed", "domain=settings error=%s action=set_wallpaper", written.error.c_str());
            return false;
        }
        lastWallpaperCycleUs = micros();
        trace("wallpaper_switch", "path_set=%d origin=%d", !normalized.empty() ? 1 : 0, hasOrigin ? 1 : 0);
        if (reloadStandalone)
            reloadStandalone();
        return true;
    };
    stepWallpaper = [&](int dir) -> std::string {
        if (managed || !barHost)
            return {};
        const string &cur = barHost->settings.wallpaperPath;
        string next;
        if (!wallpaperCatalog.entries().empty()) {
            if (dir > 0)
                next = wallpaperCatalog.nextPath(cur);
            else if (dir < 0)
                next = wallpaperCatalog.prevPath(cur);
            else
                next = wallpaperCatalog.randomPath(cur);
        } else if (!barHost->settings.wallpaperFavorites.empty()) {
            vector<WallpaperCatalog::Entry> favEntries;
            std::error_code ec;
            for (const auto &p : barHost->settings.wallpaperFavorites)
                if (std::filesystem::is_regular_file(p, ec))
                    favEntries.push_back({.path = p});
            if (!favEntries.empty()) {
                if (dir > 0)
                    next = wallpaper_util::stepWallpaperPath(favEntries, cur, 1);
                else if (dir < 0)
                    next = wallpaper_util::stepWallpaperPath(favEntries, cur, -1);
                else
                    next = wallpaper_util::pickRandomWallpaperPath(favEntries, cur, uint64_t(micros()));
            }
        }
        if (next.empty() || !applyWallpaperPath(next, nullptr, false, 0.f, 0.f))
            return {};
        return next;
    };
    togglePreferences = [&] {
        if (!barHost || !shell || managed)
            return;
        if (!index.preferences.revision)
            refreshPrefs();
        barHost->controls.openLeftSidebar("settings", -1, resolveTargetOutput());
    };
    reloadStandalone = [&] {
        if (!barHost || managed)
            return;
        const BarSettings old = barHost->settings;
        const auto snapshot = ConfigSnapshot::read();
        BarSettings next = BarSettings::project(snapshot);
        barHost->systemScheme = systemScheme.mode();
        GDateTime *dt = g_date_time_new_now_local();
        const bool newLight = effectiveLight(next, dt, barHost->systemScheme);
        g_date_time_unref(dt);
        const bool oldLight = wallpaperConfig.light;
        bool moved = false, sectionsChanged = false, visualChanged = false;
        barHost->applyStandalone(next, moved, sectionsChanged, visualChanged);
        const bool wallpaperChanged =
            old.wallpaperPath != next.wallpaperPath || old.wallpaperMode != next.wallpaperMode || oldLight != newLight;
        if (old.wallpaperPath != next.wallpaperPath || old.wallpaperCycleInterval != next.wallpaperCycleInterval)
            lastWallpaperCycleUs = micros();
        wallpaperCatalog.configure(next.wallpaperDir, next.wallpaperPath, next.wallpaperRecursive, next.wallpaperSort);
        const bool parallaxChanged =
            old.wallpaperParallax != next.wallpaperParallax ||
            old.wallpaperParallaxHorizontal != next.wallpaperParallaxHorizontal ||
            old.wallpaperParallaxVertical != next.wallpaperParallaxVertical ||
            old.wallpaperParallaxMode != next.wallpaperParallaxMode ||
            old.wallpaperParallaxSingleAlign != next.wallpaperParallaxSingleAlign ||
            old.wallpaperParallaxCurve != next.wallpaperParallaxCurve ||
            old.wallpaperParallaxSpan != next.wallpaperParallaxSpan ||
            old.wallpaperParallaxZoom != next.wallpaperParallaxZoom;
        const bool overviewChanged =
            old.overviewBackground != next.overviewBackground ||
            old.overviewBackgroundSolid != next.overviewBackgroundSolid ||
            old.overviewBackgroundBlur != next.overviewBackgroundBlur ||
            old.overviewBackgroundTint != next.overviewBackgroundTint || wallpaperChanged;
        const bool themeChanged = old.themeScheme != next.themeScheme || old.presetScheme != next.presetScheme ||
                                  old.themeAdaptation != next.themeAdaptation ||
                                  oldLight != newLight || wallpaperChanged;
        const bool glowChanged = old.flashGlow != next.flashGlow;
        wallpaperConfig.light = newLight;
        if (wallpaperChanged || parallaxChanged) {
            wallpaperConfig.path = next.wallpaperPath;
            wallpaperConfig.mode = next.wallpaperMode;
            wallpaperConfig.parallax = next.wallpaperParallax;
            wallpaperConfig.parallaxHorizontal = next.wallpaperParallaxHorizontal;
            wallpaperConfig.parallaxVertical = next.wallpaperParallaxVertical;
            wallpaperConfig.parallaxMode = next.wallpaperParallaxMode;
            wallpaperConfig.parallaxSingleAlign = next.wallpaperParallaxSingleAlign;
            wallpaperConfig.parallaxCurve = next.wallpaperParallaxCurve;
            wallpaperConfig.parallaxSpan = next.wallpaperParallaxSpan;
            wallpaperConfig.parallaxZoom = next.wallpaperParallaxZoom;
            for (auto &w : wallpapers)
                w->setConfig(wallpaperConfig);
            if (wallpaperChanged && palettes &&
                ((panel && panel->open) || barHost->controls.isLeftSidebarOpen()))
                palettes->requestPreviews(wallpaperConfig.path);
        }
        if (overviewChanged) {
            overviewBackdropConfig.enabled = next.overviewBackground;
            overviewBackdropConfig.solid = next.overviewBackgroundSolid;
            overviewBackdropConfig.blur = next.overviewBackgroundBlur;
            overviewBackdropConfig.tint = next.overviewBackgroundTint;
            overviewBackdropConfig.path = next.wallpaperPath;
            overviewBackdropConfig.mode = next.wallpaperMode;
            overviewBackdropConfig.light = newLight;
            overviewBackdropConfig.reducedMotion = wallpaperConfig.reducedMotion;
            pushOverviewBackdropConfig();
        }
        fullscreenAutoHide = next.autoHideFullscreen;
        if (palettes && themeChanged) {
            const bool presetActive = !next.themeAdaptation && !next.presetScheme.empty();
            palettes->startStandalone(wallpaperConfig.path, next.themeScheme, newLight,
                                      next.themeAdaptation || !next.presetScheme.empty(),
                                      presetActive ? next.presetScheme : std::string{});
        } else if (palettes && oldLight != newLight) {
            palettes->selectLight(newLight);
        }
        if (barHost->controls.standalone)
            barHost->controls.standalone->syncPowerSettings();
        if (syncPowerSavingState)
            syncPowerSavingState();
        barHost->controls.ripple.setEnabled(next.ripplePulse);
        if (palettes && palettes->valid())
            applyPalette();
        else if (glowChanged || oldLight != newLight) {
            look = lazer::fallbackLook(newLight, next.flashGlow && !barHost->controls.suppressEffects);
            look.reduce = lastEffectiveReducedMotion;
            barHost->controls.hostLook = look;
            syncFallbackPalette();
        }
        for (auto &b : bars) {
            if (moved || sectionsChanged)
                b->onLayoutChanged(moved);
            else if (visualChanged)
                b->invalidate();
            applyFullscreenToBar(*b);
        }
        if (screenCorners && barHost)
            screenCorners->setConfig({barHost->settings.cornerRadius, barHost->settings.bottom,
                                      barHost->settings.floating, barsStarted && !bars.empty()});
        if (panel) {
            panel->setInsets(barHost->topInset(), barHost->bottomInset());
            panel->setScreenCornerRadius(barHost->settings.cornerRadius);
        }
        barHost->controls.setSidebarInsets(barHost->topInset(), barHost->bottomInset());
        barHost->controls.refresh();
        if (screenshot) {
            screenshot->setSettings(toScreenshotSettings(barHost->settings.screenshot));
            screenshot->setLook(look);
        }
        if (windowSwitcher) {
            windowSwitcher->setConfig(toSwitcherConfig(barHost->settings.switcher));
            windowSwitcher->setTopInset(barHost->topInset());
            windowSwitcher->setLook(look);
        }
        refreshPrefs();
        barHost->controls.wallpaperCatalogChanged();
        if (panel) {
            panel->setLook(look);
            panel->preferencesChanged();
        }
        syncLockBackdrop();
        if (syncAppThemes)
            syncAppThemes();
        trace("standalone_reload", "moved=%d sections=%d visual=%d theme=%d prefs_rev=%d", moved, sectionsChanged ? 1 : 0,
              visualChanged ? 1 : 0, themeChanged ? 1 : 0, index.preferences.revision);
    };
    auto parseIpcReal = [](string_view text, double &out) {
        string buffer(text);
        char *end = nullptr;
        errno = 0;
        const double value = g_ascii_strtod(buffer.c_str(), &end);
        if (!end || end != buffer.c_str() + buffer.size() || errno == ERANGE || !std::isfinite(value))
            return false;
        out = value;
        return true;
    };
    auto handleIpc = [&](const ipc::Request &request) -> string {
        if (lockClient && lockClient->active() && request.target != "lock") {
            trace("ipc_refused", "reason=locked command=%.*s.%.*s", int(request.target.size()), request.target.data(),
                  int(request.method.size()), request.method.data());
            return "error locked";
        }
        if (request.route && request.route->launch) {
            trace("ipc", "command=%.*s transport=%.*s", int(request.method.size()), request.method.data(),
                  int(request.version.size()), request.version.data());
            launch(request.method);
            return "ok";
        }
        trace("ipc", "command=%.*s.%.*s transport=%.*s", int(request.target.size()), request.target.data(),
              int(request.method.size()), request.method.data(), int(request.version.size()), request.version.data());
        if (request.target == "lock") {
            if (!lockClient)
                return "error unavailable";
            if (request.method == "lock") {
                const auto res = lockClient->request("lock");
                if (!res.starts_with("ok"))
                    return res;
                if (panel)
                    launch("close");
                if (windowSwitcher)
                    windowSwitcher->close();
                if (barHost)
                    barHost->controls.dismiss(true);
                return "ok";
            }
            if (request.method == "unlock" || request.method == "isLocked")
                return lockClient->request(request.method);
            return "error unsupported";
        }
        if (!barHost)
            return "error unavailable";
        auto &controls = barHost->controls;
        if (request.target == "MediaService") {
            if (request.method == "playPause" || request.method == "previous" || request.method == "next") {
                controls.command(request.method);
                return "ok";
            }
            if (request.method == "debugState") {
                nlohmann::json players = nlohmann::json::array();
                if (controls.media)
                    for (const auto &p : controls.media->players) {
                        auto clip = [](const string &value) {
                            constexpr size_t limit = 128;
                            return value.size() <= limit ? value : value.substr(0, limit);
                        };
                        players.push_back(
                            {{"key", clip(p.key)}, {"title", clip(p.title)}, {"playing", p.playing}});
                    }
                nlohmann::json result = {{"backend", "native"},
                                         {"active", controls.media ? controls.media->selected : string{}},
                                         {"pinned", ""},
                                         {"players", std::move(players)}};
                return "ok " + result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            }
            return "error unsupported";
        }
        if (request.target == "VolumeService") {
            if (!controls.audio)
                controls.audio = make_unique<Audio>();
            if (request.method == "toggleSourceMute") {
                bool found = false;
                for (auto &d : controls.audio->devices)
                    if (d.active && d.kind == Audio::Input) {
                        controls.audio->setMuted(d.kind, d.id, !d.muted);
                        found = true;
                    }
                if (!found)
                    return "error unavailable";
                trace("volume_request", "source=ipc action=toggleSourceMute");
                return "ok";
            }
            const auto *sink = controls.sink();
            if (!sink)
                return "error unavailable";
            if (request.method == "toggleSinkMute") {
                controls.audio->setMuted(sink->kind, sink->id, !sink->muted);
                trace("volume_request", "percent=%d muted=%d source=ipc action=toggleSinkMute", sink->volume,
                      !sink->muted);
                return "ok";
            }
            auto applyFraction = [&](double fraction) {
                const double next = clamp(fraction, 0.0, 1.0);
                const int pct = int(lround(next * 100.0));
                if (sink->muted)
                    controls.audio->setMuted(sink->kind, sink->id, false);
                controls.audio->setVolume(sink->kind, sink->id, pct);
                trace("volume_request", "percent=%d muted=0 source=ipc action=set", pct);
            };
            if (request.method == "setSinkVolume") {
                double delta = 0;
                if (!parseIpcReal(request.argument, delta))
                    return "error invalid-argument";
                applyFraction(sink->volume / 100.0 + delta);
                return "ok";
            }
            if (request.method == "stepVolumeUp" || request.method == "stepVolumeDown") {
                const double step = controls.config.volumeStep / 100.0;
                applyFraction(sink->volume / 100.0 + (request.method == "stepVolumeUp" ? step : -step));
                return "ok";
            }
            return "error unsupported";
        }
        if (request.target == "BrightnessService") {
            auto currentPercent = [&]() {
                if (controls.devices.brightness.known && controls.devices.brightness.percent >= 0)
                    return controls.devices.brightness.percent;
                if (controls.status.brightness >= 0)
                    return controls.status.brightness;
                return 100;
            };
            auto applyFraction = [&](double fraction) {
                const double next = clamp(fraction, 0.01, 1.0);
                controls.setBrightnessPercent(int(lround(next * 100.0)));
            };
            if (request.method == "setBrightness") {
                double delta = 0;
                if (!parseIpcReal(request.argument, delta))
                    return "error invalid-argument";
                applyFraction(currentPercent() / 100.0 + delta);
                return "ok";
            }
            if (request.method == "stepBrightnessUp" || request.method == "stepBrightnessDown") {
                const double step = controls.config.brightnessStep / 100.0;
                applyFraction(currentPercent() / 100.0 + (request.method == "stepBrightnessUp" ? step : -step));
                return "ok";
            }
            return "error unsupported";
        }
        if (request.target == "debugFullscreenBar" && request.method == "state") {
            nlohmann::json outputs = nlohmann::json::object();
            for (const auto &[name, state] : outputFullscreen)
                outputs[name] = {{"fullscreen", state.fullscreen}, {"pinned", state.pinned}};
            nlohmann::json result = {{"enabled", fullscreenAutoHide}, {"outputs", std::move(outputs)}};
            return "ok " + result.dump();
        }
        if ((request.target == "settings" && request.method == "toggle") ||
            (request.target == "native" && request.method == "preferences")) {
            if (managed || !barHost)
                return "error unavailable";
            if (togglePreferences)
                togglePreferences();
            return "ok";
        }
        if (request.target == "settings" && request.method == "reducedMotion") {
            if (managed || !barHost)
                return "error unavailable";
            return "ok " + barHost->settings.reducedMotionMode + ":" + (lazer::reducedMotion() ? "1" : "0");
        }
        if (request.target == "settings" && request.method == "setReducedMotion") {
            if (managed || !barHost)
                return "error unavailable";
            string mode(request.argument);
            if (mode != "off" && mode != "auto" && mode != "on")
                return "error invalid-argument";
            auto res = ConfigStore::set("settings", "appearance.reducedMotionMode", nlohmann::json(mode).dump());
            if (!res.ok)
                return "error unavailable";
            if (reloadStandalone)
                reloadStandalone();
            return "ok";
        }
        if (request.target == "wallpaper") {
            if (managed || !barHost)
                return "error unavailable";
            if (request.method == "toggle") {
                if (!index.preferences.revision)
                    refreshPrefs();
                barHost->controls.openLeftSidebar("wallpaper", -1, resolveTargetOutput());
                return "ok";
            }
            if (request.method == "open") {
                if (!index.preferences.revision)
                    refreshPrefs();
                if (!barHost->controls.isLeftSidebarOpenPage("wallpaper"))
                    barHost->controls.openLeftSidebar("wallpaper", -1, resolveTargetOutput());
                return "ok";
            }
            if (request.method == "next" || request.method == "prev" || request.method == "random") {
                const int dir = request.method == "next" ? 1 : (request.method == "prev" ? -1 : 0);
                const string chosen = stepWallpaper ? stepWallpaper(dir) : string{};
                return chosen.empty() ? "error unavailable" : ("ok " + chosen);
            }
            if (request.method == "current")
                return wallpaperConfig.path.empty() ? "ok" : ("ok " + wallpaperConfig.path);
            return "error unsupported";
        }
        if (request.target == "system") {
            if (managed || !barHost)
                return "error unavailable";
            if (request.method == "toggle") {
                if (!index.preferences.revision)
                    refreshPrefs();
                barHost->controls.openLeftSidebar("system", -1, resolveTargetOutput());
                return "ok";
            }
            if (request.method == "open") {
                if (!index.preferences.revision)
                    refreshPrefs();
                if (!barHost->controls.isLeftSidebarOpenPage("system"))
                    barHost->controls.openLeftSidebar("system", -1, resolveTargetOutput());
                return "ok";
            }
            return "error unsupported";
        }
        if (request.target == "screenshot") {
            if (managed || !screenshot)
                return "error unavailable";
            if (request.method == "status")
                return "ok " + screenshot->statusString();
            if (request.method == "cancel") {
                screenshot->cancel();
                return "ok";
            }
            if (!screenshot->available())
                return "error unavailable";
            const bool needHideDelay =
                (panel && panel->open) || (barHost && (barHost->controls.isOpen() || barHost->controls.isLeftSidebarOpen()));
            wl_output *out = resolveTargetOutput();
            bool started = false;
            if (request.method == "region")
                started = screenshot->startRegion(out, needHideDelay);
            else if (request.method == "fullscreen")
                started = screenshot->startFullscreen(out, needHideDelay);
            else if (request.method == "all")
                started = screenshot->startAllOutputs(needHideDelay);
            else if (request.method == "window")
                started = screenshot->startWindow(out, needHideDelay);
            else if (request.method == "ocr") {
                if (!barHost->settings.screenshot.ocrEnabled)
                    return "error disabled";
                started = screenshot->startOcrRegion(out, needHideDelay);
            } else if (request.method == "ocrFullscreen") {
                if (!barHost->settings.screenshot.ocrEnabled)
                    return "error disabled";
                started = screenshot->startOcrFullscreen(out, needHideDelay);
            } else if (request.method == "color")
                started = screenshot->startColorPick(out, needHideDelay);
            else
                return "error unsupported";
            return started ? "ok" : "error busy";
        }
        if (request.target == "osd") {
            if (managed || !barHost)
                return "error unavailable";
            if (request.method == "hide") {
                barHost->controls.hideOsd(false);
                return "ok";
            }
            if (request.method == "show") {
                // Format: [icon:]value[:progress[:inactive]] (underscores in value become spaces)
                vector<string_view> parts;
                string_view rest = request.argument;
                while (true) {
                    const auto sep = rest.find(':');
                    if (sep == string_view::npos) {
                        parts.push_back(rest);
                        break;
                    }
                    parts.push_back(rest.substr(0, sep));
                    rest.remove_prefix(sep + 1);
                }
                string icon = "info-circle";
                string value;
                optional<float> progress;
                bool inactive = false;
                if (parts.size() == 1) {
                    value = string(parts[0]);
                } else {
                    if (!parts[0].empty())
                        icon = string(parts[0]);
                    value = string(parts[1]);
                    if (parts.size() >= 3 && !parts[2].empty() && parts[2] != "-") {
                        double p = 0.0;
                        if (!parseIpcReal(parts[2], p))
                            return "error invalid-argument";
                        progress = float(max(0.0, p));
                    }
                    if (parts.size() >= 4)
                        inactive = parts[3] == "1" || parts[3] == "true";
                }
                ranges::replace(value, '_', ' ');
                barHost->controls.showOsd(OsdContent::custom(std::move(icon), std::move(value), progress, inactive),
                                          resolveTargetOutput());
                return "ok";
            }
            return "error unsupported";
        }
        if (request.target == "clock") {
            if (managed || !barHost)
                return "error unavailable";
            if (request.method == "rollover") {
                clock_easter::Tier tier = clock_easter::Tier::None;
                if (!clock_easter::parseTier(request.argument, tier))
                    return "error invalid-argument";
                barHost->controls.triggerClockRollover(tier);
                return "ok";
            }
            return "error unsupported";
        }
        if (request.target == "switcher") {
            if (managed || !windowSwitcher)
                return "error unavailable";
            if (screenshot && screenshot->busy())
                return "error busy";
            optional<WindowSwitcher::Scope> scopeOpt;
            if (!request.argument.empty()) {
                WindowSwitcher::Scope parsed = WindowSwitcher::Scope::All;
                if (!WindowSwitcher::parseScope(request.argument, parsed))
                    return "error invalid-argument";
                scopeOpt = parsed;
            }
            if (!windowSwitcher->isOpen()) {
                if (panel && panel->open) {
                    panel->setOpen(false);
                    panel.reset();
                    if (sources.mode != Sources::Apps)
                        sources.load(Sources::Apps);
                }
                if (barHost) {
                    barHost->controls.dismiss(true);
                    barHost->controls.closeLeftSidebar(true);
                    barHost->controls.closeSidebar(true);
                    barHost->controls.suppressed = false;
                }
                syncPanelPin();
            }
            wl_output *out = resolveTargetOutput();
            if (request.method == "next") {
                windowSwitcher->next(scopeOpt, out);
                return "ok";
            }
            if (request.method == "prev") {
                windowSwitcher->prev(scopeOpt, out);
                return "ok";
            }
            if (request.method == "toggle") {
                windowSwitcher->toggle(scopeOpt, out);
                return "ok";
            }
            return "error unsupported";
        }
        return "error unsupported";
    };
    wayland.setKeyboardEventCallback([&](auto &event) {
        if (screenshot && screenshot->onKeyboardEvent(event))
            return;
        if (windowSwitcher && windowSwitcher->onKeyboardEvent(event))
            return;
        if (panel && panel->open)
            panel->keyboard(event);
        else if (barHost)
            barHost->controls.keyboard(event);
    });
    wayland.setKeyboardFocusCallback([&](wl_surface *s, bool entered) {
        if (screenshot)
            screenshot->onKeyboardFocus(s, entered);
        if (windowSwitcher)
            windowSwitcher->onKeyboardFocus(s, entered);
        if (panel && panel->wlSurface() == s)
            panel->focus(entered);
        if (barHost)
            barHost->controls.setKeyboardFocus(s, entered);
    });
    wayland.setKeyboardModifiersCallback([&](uint32_t mods) {
        if (windowSwitcher)
            windowSwitcher->onKeyboardModifiers(mods);
    });
    wayland.setPointerEventCallback([&](auto &e) {
        if (screenshot && screenshot->onPointerEvent(e))
            return;
        if (windowSwitcher && windowSwitcher->onPointerEvent(e))
            return;
        if (e.surface) {
            for (auto &b : bars) {
                if (e.surface == b->wlSurface()) {
                    b->pointer(e);
                    return;
                }
            }
        }
        if (panel && panel->open && e.surface == panel->wlSurface())
            panel->pointer(e);
        else if (barHost)
            barHost->controls.pointer(e);
    });
    auto &timers = TimerManager::instance();
    bool done = false;
    // Opening the overlay destroys the sidebar. Do it after input dispatch unwinds.
    bool shortcutsRequested = false;
    if (barHost)
        barHost->controls.onOpenShortcuts = [&] { shortcutsRequested = true; };
    while (!done) {
        if (wl_display_dispatch_pending(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        for (auto &fn : DeferredCall::takePending())
            fn();
        timers.tick();
        wayland.repeatTick();
        sessionActions.tick();
        if (screenshot)
            screenshot->tick();
        if (lockClient) {
            lockClient->tick();
            if (standbyClearPending) {
                bool clear = (!panel || panel->finished) && (!lockReflowActive || micros() >= lockReflowUntil);
                if (clear)
                    for (const auto &b : bars)
                        if (!b->standdownCleared())
                            clear = false;
                if (clear) {
                    standbyClearPending = false;
                    lockClient->sendStandbyClear();
                }
            }
        }
        if (barHost) {
            if (exchange(shortcutsRequested, false))
                launch("openShortcuts", barHost->controls.leftSidebarTargetOutput());
            wl_output *toggleOutput = nullptr;
            bool toggled = false;
            for (auto &b : bars) {
                if (exchange(b->toggle, false)) {
                    toggled = true;
                    toggleOutput = b->targetOutput();
                }
            }
            if (toggled)
                launch("toggle", toggleOutput);
            niri.tick();
            if (!barsStarted && barTimeout() == 0) {
                pollfd pending{ipc->fd, POLLIN, 0};
                if (poll(&pending, 1, 0) == 0) {
                    barsStarted = true;
                    outputsDirty = true;
                    barHost->controls.ripple.setStartupMuted(false);
                }
            }
            if (outputsDirty || ranges::any_of(bars, [](const unique_ptr<Bar> &b) { return b->finished; }) ||
                (screenCorners && screenCorners->hasFinished()) ||
                ranges::any_of(wallpapers, [](const unique_ptr<WallpaperSurface> &w) { return w->finished; }) ||
                ranges::any_of(overviewBackdrops,
                               [](const unique_ptr<OverviewBackdropSurface> &o) { return o->finished; }))
                syncOutputs();
            if (barsStarted) {
                if (!managed && micros() >= nextSchemeCheck) {
                    nextSchemeCheck = micros() + 1000000;
                    if (barHost)
                        barHost->systemScheme = systemScheme.mode();
                    GDateTime *dt = g_date_time_new_now_local();
                    const bool light = effectiveLight(barHost->settings, dt, barHost->systemScheme);
                    g_date_time_unref(dt);
                    if (light != wallpaperConfig.light) {
                        wallpaperConfig.light = light;
                        overviewBackdropConfig.light = light;
                        for (auto &w : wallpapers)
                            w->setConfig(wallpaperConfig);
                        for (auto &o : overviewBackdrops)
                            o->setConfig(overviewBackdropConfig);
                        trace("color_scheme_flip", "light=%d", light ? 1 : 0);
                        if (palettes && palettes->selectLight(light)) {
                            applyPalette();
                            trace("palette_light", "light=%d", light ? 1 : 0);
                        }
                        syncLockBackdrop();
                    }
                    if (syncAppThemes)
                        syncAppThemes();
                    if (barHost && barHost->settings.wallpaperCycleInterval > 0 &&
                        !(lockClient && lockClient->active())) {
                        const int64_t intervalUs =
                            int64_t(barHost->settings.wallpaperCycleInterval) * 60LL * 1'000'000LL;
                        if (micros() - lastWallpaperCycleUs >= intervalUs) {
                            lastWallpaperCycleUs = micros();
                            const int dir = barHost->settings.wallpaperCycleOrder == "random" ? 0 : 1;
                            if (stepWallpaper)
                                stepWallpaper(dir);
                        }
                    }
                }
                if (windowHint && windowHint->tick(niri, index, hintSuppressed()))
                    publishWindowHint();
                if (barHost->tick()) {
                    for (auto &b : bars)
                        b->invalidate();
                }
                syncPanelPin();
                for (auto &b : bars)
                    b->tick();
                if (startupRolloverTier != clock_easter::Tier::None && allBarsPresented() &&
                    !(lockClient && lockClient->active())) {
                    const long long nowUs = micros();
                    if (startupRolloverDueUs == 0) {
                        startupRolloverDueUs = nowUs + 900000LL;
                    } else if (nowUs >= startupRolloverDueUs) {
                        const auto tier = startupRolloverTier;
                        startupRolloverTier = clock_easter::Tier::None;
                        startupRolloverDueUs = 0;
                        barHost->controls.triggerClockRollover(tier);
                        trace("clock_rollover_startup", "tier=%s", clock_easter::tierName(tier));
                    }
                }
            }
        }
        Surface::drainPendingFrameWork();
        Surface::drainPendingRenders();
        if (managed && !reported && (!barHost || allBarsPresented())) {
            reported = true;
            puts("mounted");
            puts("config-lease:1");
            puts("config-lease:2");
            puts("cover:1");
            puts("catalog:1");
            puts("prefs:2");
            if (barHost) {
                puts("bar-layout:1");
                puts("bar-fullscreen:1");
                puts("bar-devices:1");
                puts("bar-hint:1");
                puts("bar-notices:1");
                puts("bar-calendar:1");
                puts("bar-media:1");
                puts("wallpaper:1");
                puts("palette:1");
            }
            if (barHost && barHost->hasBluetooth())
                puts("bluetooth:1");
            fflush(stdout);
        }
        if (panel && panel->finished) {
            auto request = std::move(panel->hostRequest);
            interrupted = std::move(panel->returnState);
            panel.reset();
            if (sources.mode != Sources::Apps)
                sources.load(Sources::Apps);
            if (barHost)
                barHost->controls.suppressed = false;
            syncPanelPin();
            textures.trimUnused(48);
            trace("unmapped");
            if (managed && !request.empty()) {
                puts(request.c_str());
                fflush(stdout);
            }
            if (!managed && request == "builtin:cmd-lock" && lockClient) {
                const auto res = lockClient->request("lock");
                if (res.starts_with("ok")) {
                    if (barHost)
                        barHost->controls.dismiss(true);
                    trace("lock_request_source", "source=launcher");
                }
            } else if (!managed && request == "builtin:cmd-wallpaper" && barHost) {
                if (!index.preferences.revision)
                    refreshPrefs();
                barHost->controls.openLeftSidebar("wallpaper", -1, resolveTargetOutput());
            } else if (!managed && request == "builtin:cmd-wallpaper-next" && stepWallpaper) {
                stepWallpaper(1);
            } else if (!managed && request == "builtin:cmd-wallpaper-random" && stepWallpaper) {
                stepWallpaper(0);
            } else if (!managed && screenshot && request == "builtin:cmd-screenshot-region") {
                screenshot->startRegion(resolveTargetOutput(), true);
            } else if (!managed && screenshot && request == "builtin:cmd-screenshot-fullscreen") {
                screenshot->startFullscreen(resolveTargetOutput(), true);
            } else if (!managed && screenshot && request == "builtin:cmd-screenshot-window") {
                screenshot->startWindow(resolveTargetOutput(), true);
            } else if (!managed && screenshot && request == "builtin:cmd-screenshot-ocr") {
                screenshot->startOcrRegion(resolveTargetOutput(), true);
            }
        }
        if (wl_display_prepare_read(display) != 0)
            continue;
        short events = POLLIN;
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN) {
                wl_display_cancel_read(display);
                throw runtime_error(wayland.describeDisplayError());
            }
            events |= POLLOUT;
        }
        vector<pollfd> fds{{wl_display_get_fd(display), events, 0}, {ipc->fd, POLLIN, 0}, {index.fd, POLLIN, 0},
                           {DeferredCall::wakeFd(), POLLIN, 0},     {signals, POLLIN, 0}, {sources.fd, POLLIN, 0}};
        if (managed)
            fds.push_back({STDIN_FILENO, POLLIN, 0});
        if (barHost) {
            niri.addPoll(fds);
            barHost->controls.addPoll(fds);
        }
        if (palettes && palettes->fd() >= 0)
            fds.push_back({palettes->fd(), POLLIN, 0});
        if (fontCatalog.fd() >= 0)
            fds.push_back({fontCatalog.fd(), POLLIN, 0});
        if (geocoder.fd() >= 0)
            fds.push_back({geocoder.fd(), POLLIN, 0});
        if (wallpaperCatalog.fd() >= 0)
            fds.push_back({wallpaperCatalog.fd(), POLLIN, 0});
        if (systemControl.fd() >= 0)
            fds.push_back({systemControl.fd(), POLLIN, 0});
        if (filePicker.fd() >= 0)
            fds.push_back({filePicker.fd(), POLLIN, 0});
        if (clockPlacement && clockPlacement->fd() >= 0)
            fds.push_back({clockPlacement->fd(), POLLIN, 0});
        if (windowHint)
            windowHint->addPoll(fds);
        if (lockClient)
            lockClient->addPoll(fds);
        if (screenshot)
            screenshot->addPoll(fds);
        auto texIdx = textures.addPollFds(fds);
        int timeout = timers.pollTimeoutMs();
        if (screenshot) {
            const int limit = screenshot->timeoutMs();
            if (limit >= 0 && (timeout < 0 || limit < timeout))
                timeout = limit;
        }
        if (barHost)
            for (int limit : {barTimeout(), niri.timeoutMs()})
                if (limit >= 0 && (timeout < 0 || limit < timeout))
                    timeout = limit;
        if (lockClient) {
            const int limit = lockClient->timeoutMs();
            if (limit >= 0 && (timeout < 0 || limit < timeout))
                timeout = limit;
        }
        if (const long long sysDue = systemControl.due(); sysDue > 0) {
            const long long nowMs = micros() / 1000;
            const int limit = static_cast<int>(std::max<long long>(0, sysDue - nowMs));
            if (timeout < 0 || limit < timeout)
                timeout = limit;
        }
        if (standbyClearPending && (timeout < 0 || timeout > 16))
            timeout = 16;
        if (startupRolloverTier != clock_easter::Tier::None) {
            const int limit =
                startupRolloverDueUs > 0 ? static_cast<int>(std::max<long long>(0, (startupRolloverDueUs - micros() + 999) / 1000)) : 200;
            if (timeout < 0 || limit < timeout)
                timeout = limit;
        }
        int repeat = wayland.repeatPollTimeoutMs();
        if (repeat >= 0 && (timeout < 0 || repeat < timeout))
            timeout = repeat;
        // Never wait on the font future in an idle slice. This timeout
        // disappears as soon as a request arrives or the handoff is ready.
        const bool pending = prewarm && renderer.textPending();
        if (pending && (timeout < 0 || timeout > 16))
            timeout = 16;
        const bool idlePrime = prewarm && !pending && (!barHost || allBarsPresented());
        if (idlePrime || Surface::hasPendingFrameWork() || Surface::hasPendingRenders())
            timeout = 0;
        // Separate time asleep in poll from rendering, dispatch and the
        // compositor's callback delay. Never add a wakeup to a measured run.
        const auto waitStart = tracePolls ? micros() : 0;
        int result = poll(fds.data(), fds.size(), timeout);
        if (tracePolls && result >= 0) {
            --tracePolls;
            trace("poll", "wait_us=%lld timeout_ms=%d wayland=%d ready=%d",
                  micros() - waitStart, timeout, fds[0].revents, result);
        }
        if (result < 0 || !(fds[0].revents & POLLIN))
            wl_display_cancel_read(display);
        else if (wl_display_read_events(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        if (result >= 0 && (fds[0].revents & POLLIN) && wl_display_dispatch_pending(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        if (result < 0 && errno == EINTR)
            continue;
        if (result < 0 || fds[0].revents & (POLLHUP | POLLERR))
            throw runtime_error("Wayland disconnected");
        if (fds[4].revents)
            break;
        if (lockClient)
            lockClient->dispatch(fds);
        if (screenshot)
            screenshot->dispatch(fds);
        if (fds[3].revents)
            DeferredCall::drainWakeFd();
        if (managed && fds[6].revents) {
            char bytes[8192];
            auto n = read(STDIN_FILENO, bytes, sizeof(bytes));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                break;
            bridge.feed(string_view(bytes, n), [&](const string &cmd) {
                if (cmd == "quit")
                    done = true;
                else if (cmd == "ping") {
                    puts("pong");
                    fflush(stdout);
                } else if (cmd == "rail:1" || cmd == "rail:0") {
                    index.railExpanded = cmd.back() == '1';
                } else if (cmd == "config-lease:1") {
                    index.configLease = true;
                    trace("config_lease", "granted=1");
                } else if (cmd == "config-lease:2:ready") {
                    configLease.enableV2();
                } else if (cmd == "config-lease:2:granted:settings") {
                    configLease.handleGranted(lazer::ConfigLease::Domain::Settings);
                } else if (cmd == "config-lease:2:granted:layout") {
                    configLease.handleGranted(lazer::ConfigLease::Domain::Layout);
                } else if (cmd == "config-lease:2:denied:settings") {
                    configLease.handleDenied(lazer::ConfigLease::Domain::Settings);
                } else if (cmd == "config-lease:2:denied:layout") {
                    configLease.handleDenied(lazer::ConfigLease::Domain::Layout);
                } else if (cmd.starts_with("inset:")) {
                    hostReservation = clamp<gint64>(g_ascii_strtoll(cmd.c_str() + 6, nullptr, 10), -88, 88);
                    if (panel && !barHost)
                        panel->setInsets(max(0, hostReservation), max(0, -hostReservation));
                } else if (cmd.starts_with("look:")) {
                    look = lazer::Look(string_view(cmd).substr(5));
                    if (barHost) {
                        barHost->controls.hostLook = look;
                        if (look.reduce)
                            barHost->controls.ripple.clear();
                        barHost->controls.refresh();
                        for (auto &b : bars)
                            b->invalidate();
                    }
                    auto next = palette;
                    next.primary = look.accent;
                    next.primaryContainer = look.logoTint;
                    next.onSurface = look.ink;
                    next.onSurfaceVariant = look.muted;
                    next.surface = look.railInk;
                    setPalette(next);
                    if (wallpaperConfig.light != look.light || wallpaperConfig.reducedMotion != look.reduce) {
                        wallpaperConfig.light = look.light;
                        wallpaperConfig.reducedMotion = look.reduce;
                        for (auto &w : wallpapers)
                            w->setConfig(wallpaperConfig);
                    }
                    if (panel)
                        panel->setLook(look);
                    trace("look", "light=%d reduce=%d glow=%d", look.light, look.reduce, look.halo.a > 0);
                } else if (cmd.starts_with("ranks:")) {
                    if (!index.setRanks(cmd.substr(6)))
                        return false;
                    if (panel && panel->open)
                        panel->indexChanged();
                } else if (cmd.starts_with("cover:")) {
                    return index.setCover(cmd.substr(6));
                } else if (cmd.starts_with("armed:") || cmd.starts_with("completed:") || cmd.starts_with("refused:")) {
                    if (panel)
                        panel->coverReply(cmd);
                } else if (cmd.starts_with("prefs:")) {
                    if (!index.setPreferences(cmd.substr(6)))
                        return false;
                    if (panel)
                        panel->preferencesChanged();
                } else if (cmd == "preferences" && index.preferences.revision) {
                    if (panel && panel->open && panel->editingPreferences()) {
                        launch("close");
                    } else {
                        launch("open");
                        panel->openPreferences();
                    }
                } else if (cmd.starts_with("commands:")) {
                    if (!index.setCommands(cmd.substr(9)))
                        return false;
                    if (panel)
                        panel->indexChanged();
                } else if (cmd == "resume-confirmation") {
                    if (!panel && !interrupted.id.empty()) {
                        auto state = std::move(interrupted);
                        launch("open");
                        panel->restore(state);
                    }
                } else if (cmd == "hide") {
                    if (barHost)
                        barHost->controls.dismiss(true);
                    launch("close");
                } else if (accepts(launcherCommands, cmd)) {
                    trace("bridge", "command=%s", cmd.c_str());
                    launch(cmd);
                } else if (barHost && cmd.starts_with("bar-layout:")) {
                    bool moved = false, sectionsChanged = false, visualChanged = false;
                    if (!barHost->reconfigure(string_view(cmd).substr(11), moved, sectionsChanged, visualChanged)) {
                        trace("bar_fallback", "reason=unsupported_layout");
                        done = true;
                        return false;
                    }
                    if (moved || sectionsChanged) {
                        for (auto &b : bars)
                            b->onLayoutChanged(moved);
                    } else if (visualChanged) {
                        for (auto &b : bars)
                            b->invalidate();
                    }
                    if (panel) {
                        panel->setInsets(barHost->topInset(), barHost->bottomInset());
                        panel->setScreenCornerRadius(barHost->settings.cornerRadius);
                    }
                } else if (barHost && cmd.starts_with("bar-fullscreen:")) {
                    auto data = nlohmann::json::parse(string_view(cmd).substr(15), nullptr, false);
                    if (!data.is_object() || !data["enabled"].is_boolean() || !data["outputs"].is_object())
                        return false;
                    unordered_map<string, OutputFullscreen> next;
                    for (const auto &[name, entry] : data["outputs"].items()) {
                        if (name.empty() || !entry.is_object() || !entry["fullscreen"].is_boolean() ||
                            !entry["pinned"].is_boolean())
                            return false;
                        next.emplace(name, OutputFullscreen{entry["fullscreen"].get<bool>(), entry["pinned"].get<bool>()});
                    }
                    fullscreenAutoHide = data["enabled"].get<bool>();
                    outputFullscreen = std::move(next);
                    applyBarFullscreen();
                } else if (barHost && cmd.starts_with("bar-devices:")) {
                    if (!barHost->controls.updateDevices(string_view(cmd).substr(12)))
                        return false;
                    for (auto &b : bars)
                        b->invalidate();
                } else if (barHost && cmd.starts_with("bar-hint:")) {
                    wl_output *out = resolveTargetOutput();
                    float centerX = 640.f;
                    for (const auto &b : bars) {
                        if (b->targetOutput() == out && b->width() > 0) {
                            centerX = b->width() / 2.f;
                            break;
                        }
                    }
                    if (!barHost->controls.updateWindowHint(string_view(cmd).substr(9), out, centerX))
                        return false;
                } else if (barHost && cmd.starts_with("bar-notices:")) {
                    string nextPos;
                    if (!barHost->controls.updateNotices(string_view(cmd).substr(12), nextPos))
                        return false;
                    if (!nextPos.empty() && nextPos != barHost->settings.noticePosition) {
                        barHost->settings.noticePosition = std::move(nextPos);
                        barHost->controls.resetToasts();
                    }
                    for (auto &b : bars)
                        b->invalidate();
                } else if (barHost && cmd.starts_with("bar-calendar:")) {
                    if (!barHost->controls.updateCalendar(string_view(cmd).substr(13)))
                        return false;
                } else if (barHost && cmd.starts_with("bar-media:")) {
                    if (!barHost->controls.updateMedia(string_view(cmd).substr(10)))
                        return false;
                    for (auto &b : bars)
                        b->invalidate();
                } else if (shell && cmd.starts_with("wallpaper:")) {
                    auto data = nlohmann::json::parse(string_view(cmd).substr(10), nullptr, false);
                    if (!data.is_object() || !data.contains("path") || !data["path"].is_string() ||
                        !data.contains("mode") || !data["mode"].is_string())
                        return false;
                    auto path = data["path"].get<string>();
                    auto mode = data["mode"].get<string>();
                    if (path.size() > 4096 || path.find('\0') != string::npos ||
                        (mode != "crop" && mode != "fit" && mode != "stretch" && mode != "tile" &&
                         mode != "center"))
                        return false;
                    const bool first = !wallpapersAllowed;
                    wallpapersAllowed = true;
                    wallpaperConfig.path = std::move(path);
                    wallpaperConfig.mode = std::move(mode);
                    for (auto &w : wallpapers)
                        w->setConfig(wallpaperConfig);
                    if (first)
                        syncWallpapers();
                    if (managed && palettes && !managedPaletteReceived &&
                        startupCachePath != wallpaperConfig.path) {
                        startupCachePath = wallpaperConfig.path;
                        palettes->applyStartupCache(wallpaperConfig.path);
                        if (palettes->valid())
                            applyPalette();
                    }
                    trace("wallpaper_config", "mode=%s configured=%d", wallpaperConfig.mode.c_str(),
                          !wallpaperConfig.path.empty());
                    syncLockBackdrop();
                } else if (barHost && cmd.starts_with("palette:")) {
                    if (!palettes || !palettes->applyHost(cmd))
                        return false;
                    managedPaletteReceived = true;
                    applyPalette();
                    trace("palette_host", "light=%d adapt=%d", palettes->current().light ? 1 : 0,
                          palettes->current().adapt ? 1 : 0);
                } else if (barHost && cmd.starts_with("bt:")) {
                    if (!barHost->updateBluetooth(cmd.substr(3)))
                        return false;
                    for (auto &b : bars)
                        b->invalidate();
                } else if (barHost && cmd.starts_with("bell:")) {
                    barHost->controls.remoteDnd = cmd.contains("dnd");
                    barHost->controls.remoteUnread = cmd.contains("unread");
                    for (auto &b : bars)
                        b->invalidate();
                } else {
                    return false;
                }
                return true;
            });
        }
        if (fds[1].revents) {
            const auto cmd = ipc->receive(managed, bool(barHost), handleIpc);
            if (!cmd.empty()) {
                const bool known = accepts(launcherCommands, cmd) || accepts(serviceCommands, cmd) || cmd == "quit";
                if (managed) {
                    // Legacy bare datagrams could bypass the parent's single-owner
                    // arbitration; only the stdin bridge may drive a managed child.
                    trace("ipc", "transport=legacy managed=1 ignored");
                } else if (known && lockClient && lockClient->active()) {
                    trace("ipc_refused", "reason=locked command=%s transport=legacy", cmd.c_str());
                } else if (known) {
                    trace("ipc", "command=%s transport=legacy", cmd.c_str());
                    if (cmd == "quit")
                        done = true;
                    else if (accepts(launcherCommands, cmd))
                        launch(cmd);
                    else if (barHost) {
                        if (cmd == "notifications" || cmd == "volume" || cmd == "media") {
                            if (panel) {
                                panel->setOpen(false);
                                panel.reset();
                                if (sources.mode != Sources::Apps)
                                    sources.load(Sources::Apps);
                            }
                            barHost->controls.suppressed = false;
                            syncPanelPin();
                        }
                        barHost->controls.command(cmd, resolveTargetOutput());
                    }
                }
            }
        }
        if (fds[5].revents) {
            sources.drain();
            if (panel)
                panel->sourcesChanged();
        }
        if (fds[2].revents) {
            index.collect();
            if (windowHint)
                windowHint->onAppsChanged();
            if (windowSwitcher)
                windowSwitcher->onAppsChanged();
            trace("index", "count=%zu failed=%d", index.apps.size(), index.failed);
            if (panel)
                panel->indexChanged();
        }
        if (barHost) {
            niri.dispatch(fds);
            barHost->controls.dispatch(fds);
            if (windowHint && windowHint->dispatch(fds, niri, index, hintSuppressed()))
                publishWindowHint();
            if (syncPowerSavingState)
                syncPowerSavingState();
            if (!managed && (fullscreenDirty || niri.revision != lastNiriRevision)) {
                const bool niriChanged = niri.revision != lastNiriRevision;
                fullscreenDirty = false;
                lastNiriRevision = niri.revision;
                recomputeStandaloneFullscreen();
                if (niriChanged) {
                    syncWallpaperParallax();
                    if ((panel && panel->open && panel->editingPreferences()) ||
                        (barHost && barHost->controls.isLeftSidebarOpen())) {
                        refreshPrefs();
                        if (panel)
                            panel->preferencesChanged();
                    }
                }
                if (niriChanged && windowHint && windowHint->onNiriChanged(niri, index, hintSuppressed()))
                    publishWindowHint();
                if (niriChanged && windowSwitcher)
                    windowSwitcher->onNiriChanged();
            }
        }
        auto polled = [&](int fd) {
            if (fd < 0)
                return false;
            for (auto &entry : fds)
                if (entry.fd == fd && (entry.revents & POLLIN))
                    return true;
            return false;
        };
        if (palettes && polled(palettes->fd())) {
            bool paletteChanged = false, previewsChanged = false;
            if (palettes->drain(&paletteChanged, &previewsChanged)) {
                if (paletteChanged)
                    applyPalette();
                if (previewsChanged && !managed && barHost) {
                    refreshPrefs();
                    if (panel)
                        panel->preferencesChanged();
                }
            }
        }
        if (polled(fontCatalog.fd()) && fontCatalog.drain()) {
            if (!managed && barHost) {
                refreshPrefs();
                if (panel)
                    panel->preferencesChanged();
            }
        }
        if (clockPlacement && polled(clockPlacement->fd()) && clockPlacement->drain()) {
            if (!managed && barHost) {
                refreshPrefs();
                if (panel)
                    panel->preferencesChanged();
            }
        }
        if (polled(geocoder.fd()) && geocoder.drain()) {
            if (!managed && barHost) {
                if (geocoder.lastOk()) {
                    const auto lat = ConfigStore::set("settings", "appearance.autoLatitude",
                                                      nlohmann::json(geocoder.latitude()).dump());
                    const auto lon = ConfigStore::set("settings", "appearance.autoLongitude",
                                                      nlohmann::json(geocoder.longitude()).dump());
                    trace("location_geocoded", "ok=1 lat_ok=%d lon_ok=%d", lat.ok ? 1 : 0, lon.ok ? 1 : 0);
                    if (lat.ok || lon.ok) {
                        if (reloadStandalone)
                            reloadStandalone();
                    } else {
                        refreshPrefs();
                        if (panel)
                            panel->preferencesChanged();
                    }
                } else {
                    trace("location_failed", "error=%s", geocoder.error().c_str());
                    refreshPrefs();
                    if (panel)
                        panel->preferencesChanged();
                }
            }
        }
        if (polled(wallpaperCatalog.fd()) && wallpaperCatalog.drain()) {
            if (!managed && barHost) {
                trace("wallpaper_catalog", "count=%zu dir_ok=%d", wallpaperCatalog.entries().size(),
                      wallpaperCatalog.error().empty() ? 1 : 0);
                refreshPrefs();
                barHost->controls.wallpaperCatalogChanged();
                if (panel)
                    panel->preferencesChanged();
            }
        }
        if (polled(systemControl.fd()) && systemControl.drain()) {
            if (!managed && barHost)
                barHost->controls.systemControlChanged();
        }
        if (systemControl.tick()) {
            if (!managed && barHost)
                barHost->controls.systemControlChanged();
        }
        if (polled(filePicker.fd())) {
            if (auto picked = filePicker.drain(); picked && !managed && barHost) {
                barHost->controls.wallpaperFilePickerBusy = false;
                barHost->controls.wallpaperDirPickerBusy = false;
                barHost->controls.screenshotDirPickerBusy = false;
                if (picked->ok) {
                    if (picked->kind == FilePicker::Kind::WallpaperFile) {
                        std::error_code ec;
                        if (std::filesystem::is_regular_file(picked->path, ec)) {
                            barHost->controls.wallpaperPathError.clear();
                            if (applyWallpaperPath)
                                applyWallpaperPath(picked->path, nullptr, false, 0.f, 0.f);
                        } else {
                            barHost->controls.wallpaperPathError = "所选文件不存在或无法读取";
                            refreshPrefs();
                            barHost->controls.wallpaperCatalogChanged();
                        }
                    } else if (picked->kind == FilePicker::Kind::ScreenshotDirectory) {
                        std::error_code ec;
                        if (std::filesystem::is_directory(picked->path, ec)) {
                            barHost->controls.screenshotDirError.clear();
                            const auto written = ConfigStore::set("settings", "screenshot.directory",
                                                                  nlohmann::json(picked->path).dump());
                            if (written.ok) {
                                trace("config_write", "domain=settings ok=1 action=pick_screenshot_dir");
                                if (reloadStandalone)
                                    reloadStandalone();
                            } else {
                                barHost->controls.screenshotDirError = "保存截图目录失败";
                                refreshPrefs();
                            }
                        } else {
                            barHost->controls.screenshotDirError = "所选路径不是有效目录";
                            refreshPrefs();
                        }
                    } else {
                        std::error_code ec;
                        if (std::filesystem::is_directory(picked->path, ec)) {
                            barHost->controls.wallpaperDirError.clear();
                            const auto written = ConfigStore::set("settings", "appearance.wallpaperDir",
                                                                  nlohmann::json(picked->path).dump());
                            if (written.ok) {
                                trace("config_write", "domain=settings ok=1 action=pick_wallpaper_dir");
                                if (reloadStandalone)
                                    reloadStandalone();
                            } else {
                                barHost->controls.wallpaperDirError = "保存壁纸目录失败";
                                refreshPrefs();
                                barHost->controls.wallpaperCatalogChanged();
                            }
                        } else {
                            barHost->controls.wallpaperDirError = "所选路径不是有效目录";
                            refreshPrefs();
                            barHost->controls.wallpaperCatalogChanged();
                        }
                    }
                } else {
                    if (!picked->cancelled && !picked->error.empty()) {
                        if (picked->kind == FilePicker::Kind::WallpaperFile)
                            barHost->controls.wallpaperPathError = picked->error;
                        else if (picked->kind == FilePicker::Kind::ScreenshotDirectory)
                            barHost->controls.screenshotDirError = picked->error;
                        else
                            barHost->controls.wallpaperDirError = picked->error;
                    }
                    refreshPrefs();
                    barHost->controls.wallpaperCatalogChanged();
                }
                if (panel)
                    panel->preferencesChanged();
            }
        }
        textures.dispatch(fds, texIdx);
        if (wallpaperSourceDirty) {
            wallpaperSourceDirty = false;
            if (!managed && barHost && refreshPrefs) {
                refreshPrefs();
                if (panel)
                    panel->preferencesChanged();
            }
        }
        // An opening may arrive on either the launcher socket or the
        // managed host pipe. Service both before each bounded warm slice.
        if (idlePrime && !result && !done && !Surface::hasPendingFrameWork() && !Surface::hasPendingRenders()) {
            const auto &outputs = wayland.outputs();
            const float scale = !bars.empty() ? bars.front()->effectiveBufferScale() :
                                outputs.size() == 1 ? outputs.front().configuredScale() : 1.f;
            try {
                if (!primer.complete()) {
                    ScaledRenderer view(renderer, scale);
                    primer.step(view);
                } else {
                    prewarm = false;
                    warmRenderer(wayland, renderer, scale, [&] {
                        pollfd commands[]{{ipc->fd, POLLIN, 0}, {managed ? STDIN_FILENO : -1, POLLIN, 0}};
                        return poll(commands, size(commands), 0) > 0;
                    });
                }
            } catch (const exception &e) {
                prewarm = false;
                trace("warm_failed", "reason=%s", e.what());
            }
        }
    }
    wayland.setOutputLifecycleCallbacks({}, {});
    wayland.setOutputChangeCallback({});
    if (barHost)
        barHost->controls.ripple.onChanged = {};
    screenshot.reset();
    panel.reset();
    bars.clear();
    screenCorners.reset();
    overviewBackdrops.clear();
    wallpapers.clear();
    barHost.reset();
    renderer.setAsyncTextureCache(nullptr);
    wl_display_flush(display);
    close(signals);
    trace("exit");
    return 0;
}
} // namespace

int main(int argc, char **argv) try {
    if (argc >= 2 && string_view(argv[1]) == "--config-set") {
        if (argc != 5) {
            fputs("usage: afloat-native --config-set <settings|layout|launcher> <path> <json>\n", stderr);
            return 2;
        }
        return ConfigStore::cli(argv[2], argv[3], argv[4]);
    }
    if (argc == 3 && string_view(argv[1]) == "--stage-config")
        return ConfigSnapshot::stage(argv[2]);
    if (argc == 2 && string_view(argv[1]) == "--inspect-config")
        return ConfigSnapshot::read().inspect();
    if (argc == 2 && string_view(argv[1]) == "warm")
        return serve(nullptr);
    string_view mode = argc == 2 ? argv[1] : "";
    bool managed = mode == "--managed-launcher" || mode == "--managed-shell";
    bool shell = mode == "--shell" || mode == "--managed-shell";
    Endpoint ipc(argc == 1 || shell || managed);
    if (shell || managed)
        return serve(&ipc, shell, managed);
    if (argc == 3) {
        string_view target = argv[1], cmd = argv[2];
        if ((target == "launcher" || target == "island") && accepts(launcherCommands, cmd))
            return ipc.send(cmd);
        if ((target == "MediaService" || target == "VolumeService") && accepts(serviceCommands, cmd))
            return ipc.send(cmd);
    }
    if (argc == 2)
        return ipc.send(argv[1]);
    if (argc != 1)
        throw runtime_error("afloat-native [--shell|open|close|toggle|quit|warm|--inspect-config|--config-set]");
    return serve(&ipc);
} catch (const exception &error) {
    fprintf(stderr, "afloat-native: %s\n", error.what());
    return 1;
}
