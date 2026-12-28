// Minimal isolated session-lock daemon owning ext-session-lock-v1.
// Runs detached from afloat-native --shell so shell crashes, restarts, or
// upgrades can never kill the lock holder and trap Niri in its dead-lock state.
#include "bar_state.h"
#include "clock_placement.h"
#include "config_snapshot.h"
#include "lock.h"
#include "lock_protocol.h"
#include "niri.h"
#include "palette.h"
#include "panel.h"
#include "resources.h"
#include "session_actions.h"
#include "style.h"
#include "theme_schedule.h"
#include "core/application_identity.h"
#include "core/deferred_call.h"
#include "core/files/resource_paths.h"
#include "core/timer_manager.h"
#include "render/codecs/codecs.h"
#include "render/core/async_texture_cache.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "ui/palette.h"
#include "wayland/wayland_connection.h"

#include <GLES2/gl2.h>
#include <algorithm>
#include <cerrno>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

using namespace std;

void LayerShell::onGlobal(wl_registry *registry, uint32_t name, string_view interface, uint32_t version) {
    if (interface == zwlr_layer_shell_v1_interface.name && !shell)
        shell = static_cast<zwlr_layer_shell_v1 *>(
            wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, min(4u, version)));
}
void LayerShell::releaseGlobals() {
    if (shell)
        zwlr_layer_shell_v1_destroy(shell);
    shell = nullptr;
}

namespace {

struct ScopeGuard {
    function<void()> fn;
    ~ScopeGuard() {
        if (fn)
            fn();
    }
};

struct Client {
    int fd = -1;
    string inBuf;
    string outBuf;
    bool isShell = false;
    bool standbyClear = false;
    void queue(const string &line) {
        if (outBuf.size() + line.size() <= 65536)
            outBuf.append(line);
    }
    void flush() {
        while (fd >= 0 && !outBuf.empty()) {
            const ssize_t n = send(fd, outBuf.data(), outBuf.size(), MSG_NOSIGNAL);
            if (n > 0) {
                outBuf.erase(0, size_t(n));
                continue;
            }
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return;
            trace("lock_client_write_err", "fd=%d errno=%d", fd, errno);
            close(fd);
            fd = -1;
            return;
        }
    }
};

class LockServer {
    sockaddr_un addr_ = lockproto::endpoint();
    int lockFd_ = -1;
    bool owned_ = false;

  public:
    int fd = -1;
    LockServer() {
        const string path(addr_.sun_path);
        lockFd_ = ::open((path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lockFd_ < 0 || flock(lockFd_, LOCK_EX | LOCK_NB) < 0)
            throw runtime_error("lock daemon already active or unavailable");
        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd < 0)
            throw runtime_error("cannot create lock daemon socket");
        if (::bind(fd, reinterpret_cast<sockaddr *>(&addr_), sizeof(addr_)) < 0) {
            const int bindErr = errno;
            struct stat st{};
            int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            const bool stale = probe >= 0 && connect(probe, reinterpret_cast<sockaddr *>(&addr_), sizeof(addr_)) < 0 &&
                               errno == ECONNREFUSED;
            if (probe >= 0)
                close(probe);
            if (bindErr != EADDRINUSE || !stale || lstat(path.c_str(), &st) != 0 || !S_ISSOCK(st.st_mode) ||
                st.st_uid != getuid() || unlink(path.c_str()) < 0 ||
                ::bind(fd, reinterpret_cast<sockaddr *>(&addr_), sizeof(addr_)) < 0)
                throw runtime_error("lock daemon bind: " + string(strerror(bindErr)));
        }
        chmod(addr_.sun_path, 0600);
        if (listen(fd, 8) < 0)
            throw runtime_error("lock daemon listen: " + string(strerror(errno)));
        owned_ = true;
    }
    ~LockServer() {
        if (owned_)
            unlink(addr_.sun_path);
        if (fd >= 0)
            close(fd);
        if (lockFd_ >= 0)
            close(lockFd_);
    }
};

int runCli(string_view cmd) {
    try {
        const auto addr = lockproto::endpoint();
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0 || connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
            if (cmd == "isLocked") {
                puts("unlocked");
                return 0;
            }
            fprintf(stderr, "afloat-native-lock: unavailable\n");
            return 69;
        }
        const string line = "req 1 " + string(cmd) + "\n";
        (void)send(fd, line.data(), line.size(), MSG_NOSIGNAL);
        string buf;
        char tmp[1024];
        pollfd p{fd, POLLIN, 0};
        const long long deadline = micros() + 2000000;
        while (micros() < deadline) {
            const int rc = poll(&p, 1, 200);
            if (rc <= 0)
                continue;
            const ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
            if (n <= 0)
                break;
            buf.append(tmp, size_t(n));
            size_t pos = 0;
            while (true) {
                const size_t nl = buf.find('\n', pos);
                if (nl == string::npos)
                    break;
                string_view l(buf.data() + pos, nl - pos);
                pos = nl + 1;
                if (l.starts_with("ack 1 ")) {
                    const auto body = l.substr(6);
                    close(fd);
                    if (body == "ok")
                        return 0;
                    if (body.starts_with("ok ")) {
                        puts(string(body.substr(3)).c_str());
                        return 0;
                    }
                    fprintf(stderr, "afloat-native-lock: %.*s\n", int(body.size()), body.data());
                    return 76;
                }
            }
            if (pos > 0)
                buf.erase(0, pos);
        }
        close(fd);
        fprintf(stderr, "afloat-native-lock: timeout\n");
        return 75;
    } catch (const exception &e) {
        fprintf(stderr, "afloat-native-lock: %s\n", e.what());
        return 76;
    }
}

int serveDaemon() {
    setlocale(LC_ALL, "");
    signal(SIGPIPE, SIG_IGN);
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGTERM);
    sigaddset(&stop, SIGINT);
    sigprocmask(SIG_BLOCK, &stop, nullptr);
    int signals = signalfd(-1, &stop, SFD_NONBLOCK | SFD_CLOEXEC);
    if (signals < 0)
        throw runtime_error("signalfd unavailable");
    ScopeGuard closeSignals{[&] { close(signals); }};

    LockServer server;
    if (auto *home = getenv("HOME"); home && *home)
        g_setenv("HOME", home, true);

    setApplicationIdentity({"afloat-native-lock", "AFLOAT_NATIVE_LOCK"});
    paths::setAssetRoots({iconRoot(), resources::assets()});
    codecs::installImageDecoder();
    {
        auto colors = palette;
        colors.primary = lazer::accent;
        colors.primaryContainer = lazer::Look{}.logoTint;
        colors.onSurface = lazer::ink;
        colors.onSurfaceVariant = lazer::muted;
        colors.surface = lazer::railInk;
        setPalette(colors);
    }

    WaylandConnection wayland;
    if (!wayland.connect() || !wayland.extension<LayerShell>().shell)
        throw runtime_error("Wayland layer shell unavailable");

    auto display = wayland.display();
    GlSharedContext gl;
    gl.initialize(display);
    RenderContext renderer;
    renderer.initialize(gl, {});
    const string family = getenv("AFLOAT_FONT") ? getenv("AFLOAT_FONT") : "sans-serif";
    renderer.setTextFontFamily(family);
    AsyncTextureCache textures;
    textures.initialize(&gl);
    renderer.setAsyncTextureCache(&textures);
    ScopeGuard detachTextures{[&] { renderer.setAsyncTextureCache(nullptr); }};
    gl.makeCurrentSurfaceless();
    trace("lock_daemon_ready", "pid=%d lock_ext=%d renderer=\"%s\"", int(getpid()),
          wayland.extension<SessionLockExtension>().manager != nullptr ? 1 : 0, glGetString(GL_RENDERER));

    Niri niri;
    SessionActions sessionActions;
    ClockPlacementService clockPlacement;
    LockScreen lock(wayland, renderer, true, &sessionActions);
    ScopeGuard clearWaylandCallbacks{[&] {
        wayland.setOutputLifecycleCallbacks({}, {});
        wayland.setOutputChangeCallback({});
        wayland.setKeyboardEventCallback({});
        wayland.setPointerEventCallback({});
        wayland.setKeyboardFocusCallback({});
    }};

    // Seed initial appearance from disk so a cold daemon (before shell connects)
    // still renders the exact user theme, wallpaper, and fonts.
    LockScreen::Backdrop backdrop;
    backdrop.clockPlacement = &clockPlacement;
    auto settings = BarSettings::load(false);
    g_autoptr(GDateTime) initDt = g_date_time_new_now_local();
    backdrop.light = effectiveLight(settings, initDt, {});
    backdrop.adapt = settings.themeAdaptation || !settings.presetScheme.empty();
    backdrop.flashGlow = settings.flashGlow;
    backdrop.lockClockAutoPlacement = settings.lockClockAutoPlacement;
    backdrop.wallpaper = settings.wallpaperPath;
    backdrop.monoFontFamily = settings.monoFontFamily;
    backdrop.uiFontFamily = settings.uiFontFamily;
    // Daemon has no battery sysfs yet; honor explicit mode and env override before shell IPC pushes state.
    lazer::setReducedMotion(settings.reducedMotionMode == "on" ||
                            g_strcmp0(g_getenv("AFLOAT_REDUCED_MOTION"), "1") == 0);
    {
        NativePalette initial;
        if (parsePaletteFile(PaletteService::cachePath(), backdrop.light, initial)) {
            initial.light = backdrop.light;
            initial.adapt = backdrop.adapt;
            backdrop.palette = initial;
        }
    }

    auto syncClockPlacement = [&] {
        vector<pair<int, int>> sizes;
        sizes.reserve(wayland.outputs().size());
        for (const auto &out : wayland.outputs()) {
            const int w = out.logicalWidth > 0 ? out.logicalWidth : out.width;
            const int h = out.logicalHeight > 0 ? out.logicalHeight : out.height;
            if (w > 0 && h > 0)
                sizes.push_back({w, h});
        }
        clockPlacement.configure(backdrop.lockClockAutoPlacement, backdrop.wallpaper, sizes);
    };
    lock.setBackdrop(backdrop);
    syncClockPlacement();

    wayland.setOutputChangeCallback([&] { syncClockPlacement(); });
    wayland.setOutputLifecycleCallbacks([&](wl_output *) { syncClockPlacement(); }, [&](wl_output *) {
        syncClockPlacement();
    });
    wayland.setKeyboardEventCallback([&](auto &event) {
        if (lock.active())
            lock.keyboard(event);
    });
    wayland.setPointerEventCallback([&](auto &event) {
        if (lock.active())
            lock.pointer(event);
    });

    vector<Client> clients;
    bool standbyActive = false;
    bool standbyPhoto = false;
    bool lastActive = false, lastLocked = false, lastHolds = false;

    auto stateLine = [&] {
        return "state " + to_string(lock.active() ? 1 : 0) + " " + to_string(lock.locked() ? 1 : 0) + " " +
               to_string(lock.holdsDesktop() ? 1 : 0) + "\n";
    };
    auto broadcast = [&](const string &line) {
        for (auto &c : clients) {
            if (!c.isShell || c.fd < 0)
                continue;
            c.queue(line);
            c.flush();
        }
    };
    auto broadcastStateIfChanged = [&] {
        const bool a = lock.active(), l = lock.locked(), h = lock.holdsDesktop();
        if (a != lastActive || l != lastLocked || h != lastHolds) {
            lastActive = a;
            lastLocked = l;
            lastHolds = h;
            broadcast(stateLine());
        }
    };
    auto anyShellConnected = [&] {
        return ranges::any_of(clients, [](const Client &c) { return c.isShell && c.fd >= 0; });
    };

    struct SavedLockWorkspace {
        string output;
        uint64_t wsId = 0;
        bool focused = false;
    };
    vector<SavedLockWorkspace> savedLockWorkspaces;

    lock.setStandbyHooks(
        [&](bool active, bool photograph) {
            standbyActive = active;
            standbyPhoto = photograph;
            for (auto &c : clients)
                c.standbyClear = !active;
            broadcast("standby " + to_string(active ? 1 : 0) + " " + to_string(photograph ? 1 : 0) + "\n");
            broadcastStateIfChanged();
        },
        [&]() -> bool {
            if (!anyShellConnected())
                return true;
            return ranges::all_of(clients, [](const Client &c) { return !c.isShell || c.fd < 0 || c.standbyClear; });
        });
    lock.setWorkspaceHooks(
        [&]() -> bool { return niri.connected && !niri.workspaces.empty(); },
        [&]() {
            if (!niri.connected)
                return;
            savedLockWorkspaces.clear();
            niri.closeOverview();
            unordered_map<string, const Niri::Workspace *> activeByOut;
            unordered_map<string, const Niri::Workspace *> emptyByOut;
            auto hasWindows = [&](uint64_t wsId) {
                return ranges::any_of(niri.windows, [wsId](const Niri::Window &w) { return w.workspace == wsId; });
            };
            for (const auto &ws : niri.workspaces) {
                if (ws.active)
                    activeByOut[ws.output] = &ws;
                if (ws.activeWindow == 0 && !hasWindows(ws.id)) {
                    auto it = emptyByOut.find(ws.output);
                    if (it == emptyByOut.end() || ws.index > it->second->index)
                        emptyByOut[ws.output] = &ws;
                }
            }
            for (const auto &[out, activeWs] : activeByOut) {
                auto it = emptyByOut.find(out);
                if (it == emptyByOut.end() || !it->second || it->second->id == activeWs->id)
                    continue;
                savedLockWorkspaces.push_back({out, activeWs->id, activeWs->focused});
                niri.focusWorkspace(it->second->id);
            }
            niri.tick();
            trace("lock_workspace_push", "saved=%zu", savedLockWorkspaces.size());
        },
        [&]() {
            if (!niri.connected || savedLockWorkspaces.empty()) {
                savedLockWorkspaces.clear();
                return;
            }
            const size_t count = savedLockWorkspaces.size();
            for (const auto &entry : savedLockWorkspaces)
                if (!entry.focused)
                    niri.focusWorkspace(entry.wsId);
            for (const auto &entry : savedLockWorkspaces)
                if (entry.focused)
                    niri.focusWorkspace(entry.wsId);
            savedLockWorkspaces.clear();
            niri.tick();
            trace("lock_workspace_restore", "count=%zu", count);
        });

    lock.startup();

    bool done = false;
    auto handleLine = [&](Client &c, string_view line) {
        if (line == "hello") {
            c.isShell = true;
            c.standbyClear = !standbyActive;
            trace("lock_client_hello", "fd=%d active=%d locked=%d standby=%d", c.fd, lock.active() ? 1 : 0,
                  lock.locked() ? 1 : 0, standbyActive ? 1 : 0);
            c.queue(stateLine());
            if (standbyActive)
                c.queue("standby 1 " + to_string(standbyPhoto ? 1 : 0) + "\n");
            c.flush();
            return;
        }
        if (line == "standby_clear") {
            c.standbyClear = true;
            return;
        }
        if (line.starts_with("backdrop ")) {
            auto doc = nlohmann::json::parse(line.substr(9), nullptr, false);
            if (!doc.is_object())
                return;
            if (doc.contains("light") && doc["light"].is_boolean())
                backdrop.light = doc["light"].get<bool>();
            if (doc.contains("adapt") && doc["adapt"].is_boolean())
                backdrop.adapt = doc["adapt"].get<bool>();
            if (doc.contains("flashGlow") && doc["flashGlow"].is_boolean())
                backdrop.flashGlow = doc["flashGlow"].get<bool>();
            if (doc.contains("lockClockAutoPlacement") && doc["lockClockAutoPlacement"].is_boolean())
                backdrop.lockClockAutoPlacement = doc["lockClockAutoPlacement"].get<bool>();
            if (doc.contains("wallpaper") && doc["wallpaper"].is_string())
                backdrop.wallpaper = doc["wallpaper"].get<string>();
            if (doc.contains("monoFontFamily") && doc["monoFontFamily"].is_string())
                backdrop.monoFontFamily = doc["monoFontFamily"].get<string>();
            if (doc.contains("uiFontFamily") && doc["uiFontFamily"].is_string())
                backdrop.uiFontFamily = doc["uiFontFamily"].get<string>();
            if (doc.contains("reducedMotion") && doc["reducedMotion"].is_boolean())
                lazer::setReducedMotion(doc["reducedMotion"].get<bool>());
            if (doc.contains("palette") && doc["palette"].is_string()) {
                const auto enc = doc["palette"].get<string>();
                NativePalette parsed;
                if (!enc.empty() && NativePalette::parseHost(enc, parsed))
                    backdrop.palette = parsed;
            }
            lock.setBackdrop(backdrop);
            syncClockPlacement();
            return;
        }
        if (line.starts_with("req ")) {
            line.remove_prefix(4);
            const size_t sp = line.find(' ');
            if (sp == string_view::npos)
                return;
            const string idStr(line.substr(0, sp));
            const string_view cmd = line.substr(sp + 1);
            auto ack = [&](string_view body) {
                c.queue("ack " + idStr + " " + string(body) + "\n");
                c.flush();
            };
            if (cmd == "lock") {
                if (!lock.available())
                    ack("error unavailable");
                else if (lock.request(false)) {
                    broadcastStateIfChanged();
                    ack("ok");
                } else
                    ack("error unavailable");
            } else if (cmd == "unlock") {
                if (lock.unlockIpc()) {
                    broadcastStateIfChanged();
                    ack("ok");
                } else
                    ack("error unavailable");
            } else if (cmd == "isLocked") {
                ack(lock.locked() ? "ok locked" : "ok unlocked");
            } else if (cmd == "quit") {
                if (lock.active() || lock.holdsDesktop()) {
                    trace("lock_quit_refused", "reason=locked");
                    ack("error locked");
                } else {
                    ack("ok");
                    done = true;
                }
            } else {
                ack("error unsupported");
            }
        }
    };

    auto &timers = TimerManager::instance();
    while (!done) {
        if (wl_display_dispatch_pending(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        for (auto &fn : DeferredCall::takePending())
            fn();
        timers.tick();
        wayland.repeatTick();
        sessionActions.tick();
        niri.tick();
        lock.tick();
        broadcastStateIfChanged();
        Surface::drainPendingFrameWork();
        Surface::drainPendingRenders();
        lock.syncOutputs();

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
        vector<pollfd> fds{
            {wl_display_get_fd(display), events, 0},
            {signals, POLLIN, 0},
            {server.fd, POLLIN, 0},
            {DeferredCall::wakeFd(), POLLIN, 0},
        };
        niri.addPoll(fds);
        if (clockPlacement.fd() >= 0)
            fds.push_back({clockPlacement.fd(), POLLIN, 0});
        const bool lockPolling = lock.authFd() >= 0;
        const size_t lockPollIndex = fds.size();
        if (lockPolling)
            fds.push_back({lock.authFd(), POLLIN, 0});
        const size_t clientBase = fds.size();
        for (const auto &c : clients) {
            short ev = POLLIN;
            if (!c.outBuf.empty())
                ev |= POLLOUT;
            fds.push_back({c.fd, ev, 0});
        }
        auto texIdx = textures.addPollFds(fds);

        int timeout = timers.pollTimeoutMs();
        for (int limit : {lock.timeoutMs(), niri.timeoutMs(), wayland.repeatPollTimeoutMs()})
            if (limit >= 0 && (timeout < 0 || limit < timeout))
                timeout = limit;
        if (Surface::hasPendingFrameWork() || Surface::hasPendingRenders())
            timeout = 0;

        int result = poll(fds.data(), fds.size(), timeout);
        if (result < 0 || !(fds[0].revents & POLLIN))
            wl_display_cancel_read(display);
        else if (wl_display_read_events(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        if (result >= 0 && (fds[0].revents & POLLIN) && wl_display_dispatch_pending(display) < 0)
            throw runtime_error(wayland.describeDisplayError());
        if (result < 0 && errno == EINTR)
            continue;
        if (result < 0 || (fds[0].revents & (POLLHUP | POLLERR)))
            throw runtime_error("Wayland disconnected");

        if (fds[1].revents & POLLIN) {
            signalfd_siginfo info{};
            while (read(signals, &info, sizeof(info)) == sizeof(info)) {
                if (lock.active() || lock.holdsDesktop()) {
                    trace("lock_sigterm_refused", "signal=%u reason=locked", info.ssi_signo);
                } else {
                    done = true;
                }
            }
        }
        if (fds[3].revents)
            DeferredCall::drainWakeFd();
        if (lockPolling && lockPollIndex < fds.size() && fds[lockPollIndex].revents)
            lock.drainAuth();
        const size_t existingClients = clients.size();
        for (size_t i = 0; i < existingClients; ++i) {
            auto &c = clients[i];
            const auto &p = fds[clientBase + i];
            if (p.revents & POLLOUT)
                c.flush();
            if (c.fd >= 0 && (p.revents & (POLLIN | POLLHUP | POLLERR))) {
                char tmp[8192];
                while (c.fd >= 0) {
                    const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
                    if (n > 0) {
                        c.inBuf.append(tmp, size_t(n));
                        size_t pos = 0;
                        while (c.fd >= 0) {
                            const size_t nl = c.inBuf.find('\n', pos);
                            if (nl == string::npos)
                                break;
                            handleLine(c, string_view(c.inBuf).substr(pos, nl - pos));
                            pos = nl + 1;
                        }
                        if (pos > 0)
                            c.inBuf.erase(0, pos);
                        if (c.inBuf.size() > 65536)
                            c.inBuf.clear();
                        continue;
                    }
                    if (n < 0 && errno == EINTR)
                        continue;
                    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                        break;
                    if (c.isShell || n < 0)
                        trace("lock_client_close", "fd=%d shell=%d n=%zd errno=%d", c.fd, c.isShell ? 1 : 0, n,
                              n < 0 ? errno : 0);
                    close(c.fd);
                    c.fd = -1;
                }
            }
        }
        erase_if(clients, [](const Client &c) { return c.fd < 0; });
        if (fds[2].revents & POLLIN) {
            while (true) {
                int cfd = accept4(server.fd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (cfd < 0)
                    break;
                clients.push_back({cfd});
            }
        }

        niri.dispatch(fds);
        if (clockPlacement.fd() >= 0) {
            for (const auto &p : fds)
                if (p.fd == clockPlacement.fd() && (p.revents & POLLIN) && clockPlacement.drain())
                    lock.notifyPlacementChanged();
        }
        textures.dispatch(fds, texIdx);
    }

    for (auto &c : clients)
        if (c.fd >= 0)
            close(c.fd);
    wl_display_flush(display);
    trace("lock_daemon_exit");
    return 0;
}

} // namespace

int main(int argc, char **argv) try {
    if (argc == 2) {
        const string_view arg = argv[1];
        if (arg == "--is-locked")
            return runCli("isLocked");
        if (arg == "--lock")
            return runCli("lock");
        if (arg == "--unlock")
            return runCli("unlock");
        if (arg == "--quit-if-unlocked")
            return runCli("quit");
        fprintf(stderr, "usage: afloat-native-lock [--is-locked|--lock|--unlock|--quit-if-unlocked]\n");
        return 2;
    }
    if (argc != 1)
        return 2;
    return serveDaemon();
} catch (const exception &e) {
    fprintf(stderr, "afloat-native-lock: %s\n", e.what());
    return 1;
}
