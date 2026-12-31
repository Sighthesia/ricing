#include "lock.h"
#include "clock_easter.h"
#include "clock_placement.h"
#include "confirmation.h"
#include "lock_theme.h"
#include "pam_helper.h"
#include "session_actions.h"
#include "style.h"
#include "core/input/key_modifiers.h"
#include "render/core/async_texture_cache.h"
#include "render/render_context.h"
#include "render/scene/rect_node.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ext-session-lock-client-protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <numbers>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <xkbcommon/xkbcommon-keysyms.h>

extern char **environ;

namespace fs = std::filesystem;
using namespace std;

void SessionLockExtension::onGlobal(wl_registry *registry, uint32_t name, string_view interface, uint32_t version) {
    if (interface == ext_session_lock_manager_v1_interface.name && !manager)
        manager = static_cast<ext_session_lock_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_session_lock_manager_v1_interface, min(1u, version)));
}
void SessionLockExtension::releaseGlobals() {
    if (manager)
        ext_session_lock_manager_v1_destroy(manager);
    manager = nullptr;
}

namespace {

constexpr const char *kMarkerName = "startup-lock-session";
constexpr size_t kMaxInputChars = 128;
constexpr size_t kMaskCells = 32;
constexpr long long kAuthTimeoutUs = 30'000'000;
constexpr long long kScreenshotTimeoutUs = 2'000'000;
constexpr long long kStanddownBudgetUs = 650'000;
constexpr long long kPrepareScreenshotFailsafeUs = 2'400'000;
constexpr long long kPrepareWallpaperFailsafeUs = 400'000;
constexpr long long kExitFailsafeUs = 2'890'000;
constexpr long long kWorkspaceCommitAtUs = 620'000;
constexpr long long kOverlayConfigureTimeoutUs = 450'000;
constexpr long long kOverlayExitHoldTimeoutUs = 250'000;
constexpr long long kWorkspaceRestoreDelayUs = 320'000;
constexpr long long kBarReturnAfterRestoreUs = 280'000;
constexpr long long kOverlayExitFailsafeUs = 1'100'000;
constexpr long long kMaxDecodePixels = 8LL * 1024 * 1024;

// MotionTokens durations (ms) matching modules/lock/* + MotionTokens.qml.
constexpr float kInstantMs = lazer::instant;
constexpr float kFastMs = lazer::fast;
constexpr float kMediumMs = lazer::medium;
constexpr float kWaveBackdropEnterMs = lazer::backdropEnter;
constexpr float kWaveEnterMs = lazer::enter;
constexpr float kWaveExitMs = lazer::leave;
constexpr float kContentSpanMs = 720.f;
constexpr float kDotGrowMs = 500.f;
constexpr float kDotFallMs = 200.f;
constexpr float kCaretGlideMs = 60.f;
constexpr float kCaretFadeMs = 200.f;
constexpr float kCaretBlinkMs = 300.f;
constexpr float kClickFlashMs = lazer::kClickFlashMs;
constexpr float kEntryFlashMs = lazer::kEntryFlashMs;
constexpr float kClockHourRollMs = 2400.f;
constexpr float kClockMinuteRollMs = 1200.f;
constexpr float kClockSecondRollMs = 300.f;
constexpr float kRevealGraceScreenshotMs = 250.f;
constexpr float kExitReleaseSettleMs = 32.f;

// Geometry matching LockSurface.qml + LockActionBar.qml + OsuPasswordDot.qml.
constexpr float kControlBottomMargin = 56.f;
constexpr float kControlHeight = 48.f;
constexpr float kControlCollapsedW = 68.f;
constexpr float kControlMaxW = 360.f;
constexpr float kControlRadius = lazer::cardRadius;
constexpr float kIconSize = 22.f;
constexpr float kPasswordLeftInset = 56.f;
constexpr float kPasswordRightInset = 20.f;
constexpr float kDotCellW = 9.f;
constexpr float kDotCellH = 18.f;
constexpr float kDotCapsuleW = 7.2f;
constexpr float kDotCapsuleH = 14.4f;
constexpr float kDotCapsuleRadius = 3.6f;
constexpr float kCaretW = 3.f;
constexpr float kCaretH = 16.2f;
constexpr float kCaretRadius = 1.f;
constexpr float kClockDigitSize = 72.f;
constexpr float kClockDateSize = 36.f;
constexpr float kClockOverscan = 1.35f;

constexpr array<const char *, 3> kActionIds{"suspend", "shutdown", "logout"};
constexpr array<const char *, 3> kActionGlyphs{"suspend.svg", "power.svg", "logout.svg"};
constexpr float kActionWidth = 68.f, kActionHeight = 48.f, kActionGap = 10.f, kActionRight = 28.f;
constexpr float kActionRowW = 3.f * kActionWidth + 2.f * kActionGap;
constexpr float kActionBarPillW = 20.f, kActionBarPillH = 3.f, kActionBarPillBottom = 4.f;
constexpr float kDisabledOpacity = 0.45f;

string trimmed(string value) {
    while (!value.empty() && g_ascii_isspace(value.front()))
        value.erase(value.begin());
    while (!value.empty() && g_ascii_isspace(value.back()))
        value.pop_back();
    return value;
}

fs::path markerPath() {
    auto file = fs::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    return fs::path(g_get_user_cache_dir()) / "quickshell/by-shell" / id / kMarkerName;
}

string readMarker() {
    error_code error;
    const auto path = markerPath();
    if (!fs::is_regular_file(path, error))
        return {};
    ifstream stream(path);
    if (!stream)
        return {};
    string line;
    getline(stream, line);
    return trimmed(line);
}

void writeMarker(const string &key) {
    error_code error;
    const auto path = markerPath();
    fs::create_directories(path.parent_path(), error);
    const auto temp = path.string() + ".tmp." + to_string(getpid());
    {
        ofstream stream(temp, ios::trunc);
        if (!stream)
            return;
        stream << key << "\n";
        stream.flush();
        if (!stream)
            return;
    }
    fs::rename(temp, path, error);
    if (error)
        fs::remove(temp, error);
}

string sessionKey() {
    if (const char *socket = g_getenv("NIRI_SOCKET"); socket && *socket)
        return trimmed(socket);
    if (const char *session = g_getenv("XDG_SESSION_ID"); session && *session)
        return trimmed(session);
    return {};
}

string configuredBackgroundMode(bool workspaceAvailable) {
    const char *env = g_getenv("AFLOAT_LOCK_BACKGROUND");
    if (env && *env) {
        if (g_ascii_strcasecmp(env, "wallpaper") == 0)
            return "wallpaper";
        if (g_ascii_strcasecmp(env, "screenshot") == 0)
            return "screenshot";
        if (g_ascii_strcasecmp(env, "workspace") == 0)
            return workspaceAvailable ? "workspace" : "screenshot";
    }
    return workspaceAvailable ? "workspace" : "screenshot";
}

bool selfTestEnabled() {
    const char *env = g_getenv("AFLOAT_LOCK_SELFTEST");
    return env && strcmp(env, "1") == 0;
}

long long selfTestDelayUs() {
    const char *env = g_getenv("AFLOAT_LOCK_SELFTEST_MS");
    if (env && *env) {
        char *end = nullptr;
        const long ms = strtol(env, &end, 10);
        if (end != env && ms >= 200 && ms <= 60000)
            return static_cast<long long>(ms) * 1000LL;
    }
    return 5'000'000LL;
}

string formatUtf8(const u32string &input) {
    string out;
    for (char32_t c : input) {
        gchar buffer[8]{};
        const int n = g_unichar_to_utf8(static_cast<gunichar>(c), buffer);
        if (n > 0)
            out.append(buffer, size_t(n));
    }
    return out;
}

string helperPath() {
    if (const char *overridePath = g_getenv("AFLOAT_PAM_HELPER"); overridePath && *overridePath) {
        if (*overridePath == '/' && access(overridePath, X_OK) == 0)
            return overridePath;
        return {};
    }
    array<char, 4096> exe{};
    const ssize_t n = readlink("/proc/self/exe", exe.data(), exe.size() - 1);
    if (n <= 0)
        return {};
    exe[size_t(n)] = '\0';
    const auto path = fs::path(exe.data()).parent_path() / "afloat-native-pam";
    if (access(path.c_str(), X_OK) == 0)
        return path.string();
    return {};
}

string snapshotDir() {
    const char *rt = g_getenv("XDG_RUNTIME_DIR");
    return string(rt && *rt ? rt : "/tmp") + "/afloat-lock";
}

int computeDecodeTarget(uint32_t sw, uint32_t sh, float scale) {
    if (sw == 0 || sh == 0)
        return 0;
    const float ratio = max(1.f, scale);
    long long w = max(1LL, static_cast<long long>(floor(static_cast<double>(sw) * ratio)));
    long long h = max(1LL, static_cast<long long>(floor(static_cast<double>(sh) * ratio)));
    if (w * h > kMaxDecodePixels) {
        const double factor = sqrt(static_cast<double>(kMaxDecodePixels) / static_cast<double>(w * h));
        w = max(1LL, static_cast<long long>(floor(static_cast<double>(w) * factor)));
        h = max(1LL, static_cast<long long>(floor(static_cast<double>(h) * factor)));
        while (w * h > kMaxDecodePixels) {
            if (w >= h && w > 1)
                --w;
            else if (h > 1)
                --h;
            else
                break;
        }
    }
    return static_cast<int>(max(w, h));
}

struct ColorTween {
    Color current{}, from{}, to{};
    long long start = 0;
    bool initialized = false;
    bool animating = false;

    void jump(Color c) {
        current = from = to = c;
        initialized = true;
        animating = false;
    }
    void target(Color c, bool reduce) {
        if (!initialized || reduce) {
            jump(c);
            return;
        }
        if (to == c)
            return;
        from = current;
        to = c;
        start = micros();
        animating = true;
    }
    bool advance(float durationMs, bool reduce) {
        if (!animating)
            return false;
        if (reduce || durationMs <= 0.f) {
            current = to;
            animating = false;
            return false;
        }
        const float t = lazer::unit(lazer::elapsed(start) / durationMs);
        current = lazer::blendColor(from, to, t);
        if (t >= 1.f) {
            current = to;
            animating = false;
            return false;
        }
        return true;
    }
};

// ClickFlash + GlowBleed host supporting both Click tier (800ms OutQuint,
// washPeak 0.3, haloPeak 0.55) and Entry tier (2000ms OutQuart, washPeak 1.0,
// haloPeak 1.0).
struct LockPulse {
    RectNode *bleed = nullptr;
    Box *wash = nullptr;
    float durationMs = kClickFlashMs;
    float washPeak = 0.3f;
    float haloPeak = 0.55f;
    float spread = 8.f;
    float radius = kControlRadius;
    lazer::Ease easing = lazer::Ease::OutQuint;
    long long start = 0;
    bool active = false;

    void mount(Node &parent, int zBase, float rad, float haloSpread, float durMs, float wPeak, float hPeak,
               lazer::Ease easeKind) {
        radius = rad;
        spread = haloSpread;
        durationMs = durMs;
        washPeak = wPeak;
        haloPeak = hPeak;
        easing = easeKind;
        wash = lazer::box(parent, lazer::transparent, radius);
        wash->setZIndex(zBase);
        wash->setHitTestVisible(false);
        wash->setVisible(false);
        bleed = lazer::child<RectNode>(parent);
        bleed->setZIndex(zBase + 1);
        bleed->setHitTestVisible(false);
        bleed->setVisible(false);
    }

    void recolor(Color baseColor, Color glowColor, float edgeAlpha) {
        if (!wash || !bleed)
            return;
        wash->setFill(baseColor);
        wash->setRadius(radius);
        bleed->setStyle({.fill = withAlpha(glowColor, glowColor.a * edgeAlpha),
                         .radius = Radii(radius),
                         .softness = spread,
                         .outerShadow = true,
                         .linearGlow = true});
    }

    void restart(bool reduce) {
        if (reduce) {
            cancel();
            return;
        }
        start = micros();
        active = true;
    }

    void cancel() {
        active = false;
        start = 0;
        if (wash)
            wash->setVisible(false);
        if (bleed)
            bleed->setVisible(false);
    }

    bool draw(float x, float y, float w, float h, bool reduce) {
        if (!active || !wash || !bleed)
            return false;
        if (reduce) {
            cancel();
            return false;
        }
        const float t = lazer::unit(lazer::elapsed(start) / durationMs);
        const float level = 1.f - lazer::applyEase(easing, t);
        if (t >= 1.f || level <= 0.0005f) {
            cancel();
            return false;
        }
        wash->setVisible(true);
        lazer::place(*wash, x, y, w, h);
        wash->setOpacity(washPeak * level);
        bleed->setVisible(true);
        lazer::place(*bleed, x, y, w, h);
        bleed->setOpacity(min(1.f, 2.f * haloPeak * level));
        return true;
    }
};

struct LockView {
    lock_theme::Snapshot theme;
    string wallpaper;
    string monoFont = "monospace";
    string uiFont;
    bool lockClockAutoPlacement = true;
    bool screenshotMode = false;
    bool workspaceMode = false;
    bool reducedMotion = false;
    ClockPlacementService *clockPlacement = nullptr;

    int hour = 0, minute = 0, second = 0;
    string date = "----.--.--";

    bool inputMode = false;
    bool unlockedIcon = false;
    size_t inputCount = 0;
    bool authRunning = false;
    uint64_t failureSerial = 0;

    array<bool, 3> actionAvailable{false, false, false};
    bool actionRunning = false;
    int focusedAction = -1;
    int hoverAction = -1;
    int pendingAction = -1;
    array<uint64_t, 3> actionFlashSerial{0, 0, 0};
    string actionStatus;
    bool actionError = false;
};

class LockSurface final : public Surface {
  public:
    enum class Role { SessionLock, OverlayEntry, OverlayExit };

  private:
    enum class Phase {
        WaitingCommit,
        WaitingGrace,
        Entering,
        Settled,
        UnlockFeedback,
        UnlockCollapse,
        ContentFall,
        WaitOverlayExit,
        OverlayExitHold,
        ExitWave,
        ExitSettle,
        ReleaseReady,
    };

    struct RollingDigit {
        Node *clip = nullptr;
        array<Label *, 10> strips{};
        array<float, 10> stripW{};
        float cellW = 0.f, cellH = 0.f, labelH = 0.f;
        int target = 0;
        float from = 0.f, to = 0.f, display = 0.f;
        long long start = 0;
        float durationMs = 300.f;
        float baseDurationMs = 300.f;
        bool animating = false;
        bool easter = false;
        bool initialized = false;
    };
    clock_easter::Tier lockEasterTier = clock_easter::Tier::None;
    long long lockEasterStart = 0;
    long long lockEasterUntil = 0;
    string lockLastRolloverDate;

    struct DotSlot {
        RectNode *glow = nullptr;
        Box *capsule = nullptr;
        bool filled = false;
        bool growing = false;
        bool falling = false;
        long long animStart = 0;
        float fallStartY = 0.f;
        float fallStartH = kDotCapsuleH;
        float fallStartOpacity = 1.f;
        long long glowStart = 0;
        bool glowActive = false;
    };

    struct ActionBtn {
        Box *box = nullptr;
        Image *glyph = nullptr;
        Box *indicator = nullptr;
        LockPulse flash;
        ColorTween fill, border, glyphTint, pillColor;
        lazer::Tween pillOpacity;
        uint64_t seenFlashSerial = 0;
    };

    Role surfaceRole = Role::SessionLock;
    ext_session_lock_surface_v1 *lockRole = nullptr;
    zwlr_layer_surface_v1 *layerRole = nullptr;
    wl_output *output = nullptr;
    string outputName;
    RenderContext &renderer;
    AsyncTextureCache *cache = nullptr;
    LockView &view;

    // Scene tree matching LockBackdrop.qml + LockSurface.qml.
    Node root;
    Box *baseRect = nullptr;
    Node *coveredBaseClip = nullptr;
    Image *screenshotImg = nullptr;
    Image *exitDesktopImg = nullptr;
    Node *waveLayer = nullptr;
    array<Box *, 4> waveBands{};
    Node *openedRegion = nullptr;
    Node *openedContent = nullptr;
    Box *openedFloor = nullptr;
    Node *wallpaperHost = nullptr;
    Image *wallpaperImg = nullptr;
    Node *foregroundBody = nullptr;

    // Clock & date.
    Node *clockHost = nullptr;
    Node *timeRow = nullptr;
    array<RollingDigit, 6> clockDigits{};
    Label *colon1 = nullptr;
    Node *secondsClip = nullptr;
    Label *colon2 = nullptr;
    Label *dateLabel = nullptr;
    bool clockBuilt = false;
    float digitW = 0.f, digitH = 0.f, colonW = 0.f, digitInkBottom = 0.f;
    float secondsFullW = 0.f;
    lazer::Tween secondsReveal;
    bool lastShowSeconds = false;
    string lastDateText;
    lazer::Tween clockCenterX, clockCenterY;
    ColorTween clockColorTween;
    float appliedLuminance = -2.f;
    string appliedPlacementWp;
    bool placementInitialized = false;

    // Auth control, dots, caret, entry flashes.
    Box *authControl = nullptr;
    Image *lockIcon = nullptr;
    Node *passwordClip = nullptr;
    array<DotSlot, kMaskCells> dots{};
    Box *caret = nullptr;
    LockPulse failureFlash;
    LockPulse successFlash;
    lazer::Tween controlW, iconX, caretX, caretOpacity;
    bool controlInitialized = false;
    bool caretVisibleTarget = false;
    long long caretBlinkStart = 0;
    bool lockIconUnlocked = false;
    bool lockIconLoaded = false;
    uint64_t seenFailureSerial = 0;
    long long shakeStart = 0;
    bool shaking = false;

    // Action bar.
    Node *actionBar = nullptr;
    array<ActionBtn, 3> actionBtns{};
    Label *actionStatus = nullptr;
    lazer::Tween actionStatusOpacity;
    ColorTween actionStatusColor;
    string lastActionStatus;
    bool actionIconsLoaded = false;
    float actionBarX = 0.f, actionBarY = 0.f;
    float controlX = 0.f, controlY = 0.f, controlCurW = kControlCollapsedW;

    // Texture cache tracking for screenshot + wallpaper.
    string screenshotPath;
    optional<ImageDecodeRequest> screenshotReq;
    AsyncTextureCache::ReadySubscription screenshotSub;
    TextureHandle screenshotTex;
    bool screenshotFailed = false;

    string wallpaperPath;
    int wallpaperTarget = 0;
    optional<ImageDecodeRequest> wallpaperReq;
    AsyncTextureCache::ReadySubscription wallpaperSub;
    TextureHandle wallpaperTex;
    bool wallpaperFailed = false;

    // Animation phase & timeline state.
    Phase phase = Phase::WaitingCommit;
    long long phaseStart = 0;
    long long entryStart = 0;
    int graceRetries = 0;
    float waveProgress = 0.f;
    float waveExitFrom = 1.f;
    float entryBodyProgress = 0.f;
    float entryContentProgress = 0.f;
    float contentFallProgress = 0.f;
    float exitBodyProgress = 1.f;
    bool exitWaveActive = false;
    bool exiting = false;
    bool configured = false;
    bool frameCommitted = false;
    bool animating = false;
    bool dirty = true;
    bool localInputMode = false;
    bool localUnlockedIcon = false;
    bool placementRequested = false;

    function<void()> onExitWaveStarted;

    static void handleConfigure(void *data, ext_session_lock_surface_v1 *surface, uint32_t serial, uint32_t width,
                                uint32_t height) {
        auto *self = static_cast<LockSurface *>(data);
        ext_session_lock_surface_v1_ack_configure(surface, serial);
        self->onConfigure(width, height);
        self->configured = true;
        self->dirty = true;
        self->syncPlacement(false);
        self->requestUpdate();
        self->requestRedraw();
    }

    static void handleLayerConfigure(void *data, zwlr_layer_surface_v1 *surface, uint32_t serial, uint32_t width,
                                     uint32_t height) {
        auto *self = static_cast<LockSurface *>(data);
        zwlr_layer_surface_v1_ack_configure(surface, serial);
        self->onConfigure(width, height);
        self->configured = true;
        self->dirty = true;
        self->syncPlacement(false);
        self->requestUpdate();
        self->requestRedraw();
    }

    static void handleLayerClosed(void *data, zwlr_layer_surface_v1 *) {
        auto *self = static_cast<LockSurface *>(data);
        self->phase = Phase::ReleaseReady;
    }

    void releaseTextureReq(optional<ImageDecodeRequest> &req, AsyncTextureCache::ReadySubscription &sub,
                           TextureHandle &tex) {
        sub.disconnect();
        if (req && cache)
            cache->release(*req);
        req.reset();
        tex = {};
    }

    void bindWallpaperTexture(Renderer &r) {
        if (!configured || !cache)
            return;
        const int target = computeDecodeTarget(width(), height(), effectiveBufferScale());
        if (wallpaperPath == view.wallpaper && wallpaperTarget == target &&
            (wallpaperTex.valid() || wallpaperFailed || wallpaperReq.has_value()))
            return;
        releaseTextureReq(wallpaperReq, wallpaperSub, wallpaperTex);
        wallpaperPath = view.wallpaper;
        wallpaperTarget = target;
        wallpaperFailed = false;
        if (wallpaperPath.empty() || target <= 0) {
            wallpaperImg->clear(r);
            return;
        }
        ImageDecodeRequest req;
        req.path = wallpaperPath;
        req.targetSize = target;
        req.generation = cache->generation(wallpaperPath);
        wallpaperReq = req;
        const TextureHandle h = cache->acquire(req);
        if (h.valid()) {
            wallpaperTex = h;
            wallpaperImg->setExternalTexture(r, wallpaperTex);
        } else if (cache->failed(req)) {
            wallpaperFailed = true;
        } else {
            wallpaperSub = cache->subscribeReady(req, [this, req](TextureHandle ready) {
                if (!wallpaperReq || !(*wallpaperReq == req))
                    return;
                wallpaperSub.disconnect();
                if (ready.valid())
                    wallpaperTex = ready;
                else
                    wallpaperFailed = true;
                dirty = true;
                requestUpdate();
            });
        }
    }

    void bindScreenshotTexture(Renderer &r) {
        if (!configured || !cache)
            return;
        if (screenshotPath.empty())
            return;
        if (screenshotTex.valid() || screenshotFailed || screenshotReq.has_value())
            return;
        ImageDecodeRequest req;
        req.path = screenshotPath;
        req.targetSize = computeDecodeTarget(width(), height(), effectiveBufferScale());
        req.generation = cache->generation(screenshotPath);
        screenshotReq = req;
        const TextureHandle h = cache->acquire(req);
        if (h.valid()) {
            screenshotTex = h;
            screenshotImg->setExternalTexture(r, screenshotTex);
        } else if (cache->failed(req)) {
            screenshotFailed = true;
        } else {
            screenshotSub = cache->subscribeReady(req, [this, req](TextureHandle ready) {
                if (!screenshotReq || !(*screenshotReq == req))
                    return;
                screenshotSub.disconnect();
                if (ready.valid())
                    screenshotTex = ready;
                else
                    screenshotFailed = true;
                dirty = true;
                requestUpdate();
            });
        }
    }

    bool imagesReadyForEntry() const {
        const bool wpReady = view.wallpaper.empty() || wallpaperTex.valid() || wallpaperFailed;
        const bool snapReady = !view.screenshotMode || screenshotPath.empty() || screenshotTex.valid() || screenshotFailed;
        return wpReady && snapReady;
    }

    bool exitDesktopReady() const {
        if (!screenshotPath.empty() && screenshotTex.valid())
            return true;
        if (!view.wallpaper.empty() && wallpaperTex.valid())
            return true;
        return false;
    }

    void buildClock(Renderer &r) {
        if (clockBuilt)
            return;
        clockBuilt = true;
        const string &mono = view.monoFont.empty() ? string("monospace") : view.monoFont;
        digitH = roundf(kClockDigitSize * kClockOverscan);
        auto measureChar = [&](const char *s, float &outH, float &outBaseline) {
            Label probe;
            probe.setFontSize(kClockDigitSize);
            probe.setFontWeight(FontWeight::Heavy);
            probe.setFontFamily(mono);
            probe.setText(s);
            probe.measure(r);
            outH = probe.height();
            outBaseline = probe.baselineOffset();
            return probe.width();
        };
        float probeH = 0.f, probeBaseline = 0.f;
        digitW = ceilf(measureChar("8", probeH, probeBaseline));
        float colonH = 0.f, colonBase = 0.f;
        colonW = ceilf(measureChar(":", colonH, colonBase));
        digitInkBottom = (digitH - probeH) * 0.5f + probeBaseline;
        secondsFullW = colonW + 2.f * digitW;

        const float durs[6] = {kClockHourRollMs,   kClockHourRollMs,   kClockMinuteRollMs,
                               kClockMinuteRollMs, kClockSecondRollMs, kClockSecondRollMs};
        const int initDigits[6] = {view.hour / 10,   view.hour % 10,   view.minute / 10,
                                   view.minute % 10, view.second / 10, view.second % 10};

        colon1 = lazer::label(*timeRow, ":", kClockDigitSize, clockColorTween.current, FontWeight::Heavy);
        colon1->setFontFamily(mono);
        colon1->measure(r);
        colon2 = lazer::label(*secondsClip, ":", kClockDigitSize, clockColorTween.current, FontWeight::Heavy);
        colon2->setFontFamily(mono);
        colon2->measure(r);

        for (int i = 0; i < 6; ++i) {
            RollingDigit &d = clockDigits[size_t(i)];
            d.cellW = digitW;
            d.cellH = digitH;
            d.durationMs = durs[i];
            d.baseDurationMs = durs[i];
            d.target = initDigits[i];
            d.from = d.to = d.display = float(d.target);
            d.initialized = true;
            Node &parent = i < 4 ? *timeRow : *secondsClip;
            d.clip = lazer::child<Node>(parent);
            d.clip->setClipChildren(true);
            d.clip->setHitTestVisible(false);
            for (int k = 0; k < 10; ++k) {
                auto *lbl =
                    lazer::label(*d.clip, to_string(k), kClockDigitSize, clockColorTween.current, FontWeight::Heavy);
                lbl->setFontFamily(mono);
                lbl->measure(r);
                d.strips[size_t(k)] = lbl;
                d.stripW[size_t(k)] = lbl->width();
            }
            d.labelH = d.strips[0]->height();
        }

        dateLabel = lazer::label(*clockHost, view.date, kClockDateSize, clockColorTween.current, FontWeight::Heavy);
        dateLabel->setFontFamily(mono);
        dateLabel->measure(r);
        lastDateText = view.date;
        lockLastRolloverDate = view.date;

        const bool showSec = (view.minute == 0 || view.minute == 59);
        lastShowSeconds = showSec;
        secondsReveal.jump(showSec ? secondsFullW : 0.f);
    }

    void updateClockDigits(bool reduce) {
        if (!clockBuilt)
            return;
        const int vals[6] = {view.hour / 10,   view.hour % 10,   view.minute / 10,
                             view.minute % 10, view.second / 10, view.second % 10};
        if (!lockLastRolloverDate.empty() && lockLastRolloverDate != view.date) {
            int py = 0, pm = 0, pd = 0, cy = 0, cm = 0, cd = 0;
            if (sscanf(lockLastRolloverDate.c_str(), "%d.%d.%d", &py, &pm, &pd) == 3 &&
                sscanf(view.date.c_str(), "%d.%d.%d", &cy, &cm, &cd) == 3) {
                const auto tier = clock_easter::detectRollover(py, pm, pd, cy, cm, cd);
                if (tier != clock_easter::Tier::None) {
                    const long long nowUs = micros();
                    const auto spec = clock_easter::specFor(tier);
                    lockEasterTier = tier;
                    lockEasterStart = nowUs;
                    lockEasterUntil = nowUs + static_cast<long long>(spec.celebrationMs) * 1000LL;
                    for (int i = 0; i < 6; ++i) {
                        RollingDigit &d = clockDigits[size_t(i)];
                        d.target = vals[i];
                        if (reduce) {
                            d.from = d.to = d.display = float(d.target);
                            d.animating = false;
                            d.easter = false;
                        } else {
                            d.from = clock_easter::mod10(d.display);
                            d.display = d.from;
                            d.to = clock_easter::forwardTarget(d.from, d.target, spec.clockLaps[i]);
                            d.start = nowUs + static_cast<long long>(i * spec.clockStaggerMs) * 1000LL;
                            d.durationMs = float(spec.clockDurMs[i]);
                            d.animating = true;
                            d.easter = true;
                        }
                    }
                }
            }
            lockLastRolloverDate = view.date;
        }
        for (int i = 0; i < 6; ++i) {
            RollingDigit &d = clockDigits[size_t(i)];
            if (d.target != vals[i]) {
                if (d.animating && d.easter) {
                    int delta = vals[i] - d.target;
                    if (delta < 0)
                        delta += 10;
                    d.target = vals[i];
                    d.to += float(delta);
                } else {
                    d.target = vals[i];
                    if (reduce || !d.initialized) {
                        d.from = d.to = d.display = float(d.target);
                        d.animating = false;
                        d.easter = false;
                    } else {
                        d.from = clock_easter::mod10(d.display);
                        d.display = d.from;
                        d.to = float(d.target);
                        d.start = micros();
                        d.durationMs = d.baseDurationMs;
                        d.animating = true;
                        d.easter = false;
                    }
                }
            }
        }
        const bool showSec = (view.minute == 0 || view.minute == 59) ||
                             (lockEasterTier != clock_easter::Tier::None && micros() < lockEasterUntil);
        if (showSec != lastShowSeconds) {
            lastShowSeconds = showSec;
            if (reduce)
                secondsReveal.jump(showSec ? secondsFullW : 0.f);
            else
                secondsReveal.target(showSec ? secondsFullW : 0.f);
        }
    }

    bool advanceClock(Renderer &r, float w, float h, bool reduce, float travelY) {
        buildClock(r);
        updateClockDigits(reduce);
        bool moving = false;

        // Color tween for clock/date (160ms when auto-placement luminance arrives).
        moving |= clockColorTween.advance(kMediumMs, reduce);
        const Color col = clockColorTween.current;

        // Seconds width wipe (160ms OutQuad).
        moving |= secondsReveal.advance(kMediumMs, reduce, lazer::Ease::OutQuad);
        const float secW = max(0.f, secondsReveal.current);

        // Placement position tween (160ms OutQuint).
        moving |= clockCenterX.advance(kMediumMs, reduce, lazer::Ease::OutQuint);
        moving |= clockCenterY.advance(kMediumMs, reduce, lazer::Ease::OutQuint);

        // Rolling digits (OutCubic normally; multi-lap OutQuint cascade on rollover).
        const long long nowUs = micros();
        const bool celebrating = lockEasterTier != clock_easter::Tier::None && nowUs < lockEasterUntil;
        if (!celebrating && lockEasterTier != clock_easter::Tier::None)
            lockEasterTier = clock_easter::Tier::None;
        const float celebMs = celebrating ? float(nowUs - lockEasterStart) / 1000.f : 0.f;
        const Color celebCol =
            celebrating ? clock_easter::celebrationColor(lockEasterTier, col, false, celebMs) : col;
        if (celebrating)
            moving = true;
        for (int i = 0; i < 6; ++i) {
            RollingDigit &d = clockDigits[size_t(i)];
            if (d.animating) {
                if (nowUs < d.start) {
                    moving = true;
                } else {
                    const float t = reduce ? 1.f : lazer::unit(float(nowUs - d.start) / (max(1.f, d.durationMs) * 1000.f));
                    const float eased = d.easter ? clock_easter::easeOutQuint(t) : lazer::easeOutCubic(t);
                    d.display = lerp(d.from, d.to, eased);
                    if (t >= 1.f) {
                        d.display = float(d.target);
                        d.from = d.to = d.display;
                        d.durationMs = d.baseDurationMs;
                        d.animating = false;
                        d.easter = false;
                    } else {
                        moving = true;
                    }
                }
            }
            const Color dCol = (celebrating && (d.easter || lockEasterTier == clock_easter::Tier::Year)) ? celebCol : col;
            const float phase = clock_easter::mod10(d.display);
            for (int k = 0; k < 10; ++k) {
                Label *lbl = d.strips[size_t(k)];
                lbl->setColor(fixedColorSpec(dCol));
                const float diff = clock_easter::wrapDiff(k, phase);
                lbl->setPosition(roundf((d.cellW - d.stripW[size_t(k)]) * 0.5f),
                                 (d.cellH - d.labelH) * 0.5f + diff * d.cellH);
            }
        }
        colon1->setColor(fixedColorSpec(celebrating ? celebCol : col));
        colon2->setColor(fixedColorSpec(celebrating ? celebCol : col));

        // Layout timeRow + secondsClip.
        const float hmW = 4.f * digitW + colonW;
        const float timeTotalW = hmW + secW;
        lazer::place(*clockDigits[0].clip, 0.f, 0.f, digitW, digitH);
        lazer::place(*clockDigits[1].clip, digitW, 0.f, digitW, digitH);
        colon1->setPosition(roundf(2.f * digitW + (colonW - colon1->width()) * 0.5f),
                            roundf((digitH - colon1->height()) * 0.5f));
        lazer::place(*clockDigits[2].clip, 2.f * digitW + colonW, 0.f, digitW, digitH);
        lazer::place(*clockDigits[3].clip, 3.f * digitW + colonW, 0.f, digitW, digitH);

        secondsClip->setVisible(secW > 0.5f);
        lazer::place(*secondsClip, hmW, 0.f, secW, digitH);
        colon2->setPosition(roundf((colonW - colon2->width()) * 0.5f), roundf((digitH - colon2->height()) * 0.5f));
        lazer::place(*clockDigits[4].clip, colonW, 0.f, digitW, digitH);
        lazer::place(*clockDigits[5].clip, colonW + digitW, 0.f, digitW, digitH);

        // Date label with exact 24px ink-to-ink air gap below 72px digits.
        if (lastDateText != view.date) {
            lastDateText = view.date;
            dateLabel->setText(view.date);
            dateLabel->measure(r);
        }
        dateLabel->setColor(fixedColorSpec(col));
        const float lineGap = roundf(kClockDigitSize * 0.33f); // 24px
        const float dateInkTop = max(0.f, dateLabel->baselineOffset() - 0.72f * kClockDateSize);
        const float dateY = roundf(digitInkBottom + lineGap - dateInkTop);

        const float hostW = max(timeTotalW, dateLabel->width());
        const float hostH = dateY + dateLabel->height();
        const float cx = clockCenterX.current * w;
        const float cy = clockCenterY.current * h;
        lazer::place(*clockHost, roundf(cx - hostW * 0.5f), roundf(cy - hostH * 0.5f), hostW, hostH);
        clockHost->setTranslate(0.f, travelY);
        lazer::place(*timeRow, roundf((hostW - timeTotalW) * 0.5f), 0.f, timeTotalW, digitH);
        dateLabel->setPosition(roundf((hostW - dateLabel->width()) * 0.5f), dateY);
        return moving;
    }

    bool advanceAuthControl(Renderer &r, float w, float h, bool reduce, float travelY) {
        bool moving = false;
        const bool effectiveInput = exiting ? localInputMode : view.inputMode;
        const bool effectiveUnlocked = exiting ? localUnlockedIcon : view.unlockedIcon;

        const float expandedW = max(0.f, min(kControlMaxW, w - 48.f));
        const float targetW = effectiveInput ? expandedW : kControlCollapsedW;
        const float targetIconX = effectiveInput ? 16.f : (kControlCollapsedW - kIconSize) * 0.5f;

        if (!controlInitialized || reduce) {
            controlW.jump(targetW);
            iconX.jump(targetIconX);
            controlInitialized = true;
        } else {
            controlW.target(targetW);
            iconX.target(targetIconX);
        }
        moving |= controlW.advance(kMediumMs, reduce, lazer::Ease::OutQuint);
        moving |= iconX.advance(kMediumMs, reduce, lazer::Ease::OutQuint);

        controlCurW = controlW.current;
        controlX = roundf((w - controlCurW) * 0.5f);
        controlY = roundf(h - kControlBottomMargin - kControlHeight);

        // Failure flash + horizontal shake trigger.
        if (view.failureSerial != seenFailureSerial) {
            seenFailureSerial = view.failureSerial;
            failureFlash.recolor(view.theme.errorFlash,
                                 view.theme.glow(view.theme.errorFlash, view.theme.control),
                                 view.theme.flashGlowEdge());
            failureFlash.restart(reduce);
            if (!reduce) {
                shakeStart = micros();
                shaking = true;
            } else {
                shaking = false;
            }
        }
        float shakeX = 0.f;
        if (shaking) {
            const float age = lazer::elapsed(shakeStart);
            if (age >= 370.f || reduce) {
                shaking = false;
                shakeX = 0.f;
            } else {
                shakeX = lock_theme::failureShakeOffset(age);
                moving = true;
            }
        }

        lazer::place(*authControl, controlX, controlY, controlCurW, kControlHeight);
        authControl->setFill(view.theme.control);
        authControl->setBorder(view.theme.divider, 1.f);
        authControl->setRadius(kControlRadius);
        authControl->setTranslate(shakeX, travelY);

        // Lock / Unlock icon.
        if (!lockIconLoaded || lockIconUnlocked != effectiveUnlocked) {
            lockIconLoaded = true;
            lockIconUnlocked = effectiveUnlocked;
            lockIcon->setSourceFile(r, iconRoot() + (lockIconUnlocked ? "/unlock.svg" : "/lock.svg"),
                                    {.targetSize = int(kIconSize)});
        }
        lockIcon->setForegroundTint(fixedColorSpec(view.theme.icon));
        const float iconPosX = effectiveInput ? iconX.current : (controlCurW - kIconSize) * 0.5f;
        lazer::place(*lockIcon, roundf(iconPosX), roundf((kControlHeight - kIconSize) * 0.5f), kIconSize, kIconSize);

        // Password dots + caret inside clipped passwordRow.
        const float rowW = max(0.f, controlCurW - kPasswordLeftInset - kPasswordRightInset);
        const bool showRow = effectiveInput && rowW > 1.f;
        passwordClip->setVisible(showRow);
        lazer::place(*passwordClip, kPasswordLeftInset, 0.f, rowW, kControlHeight);

        const size_t activeCount = exiting ? 0 : min(view.inputCount, kMaskCells);
        const float rowTop = (kControlHeight - kDotCellH) * 0.5f;
        const Color dotGlowColor = view.theme.glow(view.theme.text, view.theme.control);
        const float edgeAlpha = view.theme.flashGlowEdge();

        for (size_t i = 0; i < kMaskCells; ++i) {
            DotSlot &slot = dots[i];
            const bool wantFilled = showRow && (i < activeCount);
            if (wantFilled && !slot.filled) {
                slot.filled = true;
                slot.falling = false;
                if (reduce) {
                    slot.growing = false;
                    slot.glowActive = false;
                } else {
                    slot.growing = true;
                    slot.animStart = micros();
                    slot.glowActive = view.theme.flashGlow;
                    slot.glowStart = slot.animStart;
                }
            } else if (!wantFilled && slot.filled) {
                slot.filled = false;
                slot.glowActive = false;
                if (reduce || !showRow) {
                    slot.growing = false;
                    slot.falling = false;
                } else {
                    float curH = kDotCapsuleH;
                    float curOp = 1.f;
                    if (slot.growing) {
                        const float gt = lazer::unit(lazer::elapsed(slot.animStart) / kDotGrowMs);
                        const float k = lazer::ease(gt);
                        curH = kDotCapsuleH * k;
                        curOp = k;
                    }
                    slot.growing = false;
                    slot.falling = true;
                    slot.animStart = micros();
                    slot.fallStartY = 0.f;
                    slot.fallStartH = max(0.5f, curH);
                    slot.fallStartOpacity = curOp;
                }
            }

            if (!showRow || (!slot.filled && !slot.falling)) {
                slot.capsule->setVisible(false);
                slot.glow->setVisible(false);
                continue;
            }

            float capH = kDotCapsuleH;
            float capOp = 1.f;
            float fallY = 0.f;
            if (slot.growing) {
                const float t = lazer::unit(lazer::elapsed(slot.animStart) / kDotGrowMs);
                const float k = lazer::ease(t);
                capH = kDotCapsuleH * k;
                capOp = k;
                if (t >= 1.f)
                    slot.growing = false;
                else
                    moving = true;
            } else if (slot.falling) {
                const float t = lazer::unit(lazer::elapsed(slot.animStart) / kDotFallMs);
                capH = slot.fallStartH;
                fallY = kDotCellH * lazer::easeInQuad(t);
                capOp = slot.fallStartOpacity * (1.f - t);
                if (t >= 1.f) {
                    slot.falling = false;
                    slot.capsule->setVisible(false);
                    slot.glow->setVisible(false);
                    continue;
                }
                moving = true;
            }

            const float cellX = float(i) * kDotCellW;
            const float capX = cellX + (kDotCellW - kDotCapsuleW) * 0.5f;
            const float capY = rowTop + fallY + (kDotCellH - capH) * 0.5f;
            slot.capsule->setVisible(capOp > 0.005f && capH > 0.2f);
            lazer::place(*slot.capsule, capX, capY, kDotCapsuleW, capH);
            slot.capsule->setRadius(kDotCapsuleRadius);
            slot.capsule->setFill(view.theme.text);
            slot.capsule->setOpacity(capOp);

            if (slot.glowActive && !reduce) {
                const float gt = lazer::unit(lazer::elapsed(slot.glowStart) / kClickFlashMs);
                const float gLevel = 1.f - lazer::ease(gt);
                if (gt >= 1.f || gLevel <= 0.001f) {
                    slot.glowActive = false;
                    slot.glow->setVisible(false);
                } else {
                    slot.glow->setVisible(true);
                    slot.glow->setStyle({.fill = withAlpha(dotGlowColor, dotGlowColor.a * edgeAlpha),
                                         .radius = Radii(4.f),
                                         .softness = lazer::kIndicatorGlowSpread,
                                         .outerShadow = true,
                                         .linearGlow = true});
                    lazer::place(*slot.glow, capX, capY, kDotCapsuleW, max(1.f, capH));
                    slot.glow->setOpacity(min(1.f, 2.f * 0.55f * gLevel));
                    moving = true;
                }
            } else {
                slot.glow->setVisible(false);
            }
        }

        // OsuTextCaret: 3x16.2px, radius 1, 60ms OutQuad glide, 200ms fade, 300ms InOutSine blink 0.7 -> 0.4.
        const bool wantCaret = showRow && !exiting && view.focusedAction < 0;
        const float targetCaretX = min(float(activeCount) * kDotCellW, max(0.f, rowW - kCaretW));
        if (wantCaret != caretVisibleTarget) {
            caretVisibleTarget = wantCaret;
            if (wantCaret) {
                caretBlinkStart = micros();
                if (reduce) {
                    caretOpacity.jump(1.f);
                    caretX.jump(targetCaretX);
                } else {
                    caretOpacity.target(1.f);
                    if (caretOpacity.current <= 0.01f)
                        caretX.jump(targetCaretX);
                }
            } else {
                if (reduce)
                    caretOpacity.jump(0.f);
                else
                    caretOpacity.target(0.f);
            }
        }
        if (reduce)
            caretX.jump(targetCaretX);
        else
            caretX.target(targetCaretX);

        moving |= caretX.advance(kCaretGlideMs, reduce, lazer::Ease::OutQuad);
        moving |= caretOpacity.advance(kCaretFadeMs, reduce,
                                       caretVisibleTarget ? lazer::Ease::OutQuad : lazer::Ease::OutSine);
        if (caretOpacity.current > 0.005f && showRow) {
            float pulse = 1.f;
            if (wantCaret && !reduce) {
                const float cycle = fmodf(lazer::elapsed(caretBlinkStart), kCaretBlinkMs) / kCaretBlinkMs;
                const float easeSin = 0.5f - 0.5f * cosf(cycle * std::numbers::pi_v<float>);
                pulse = lerp(0.7f, 0.4f, easeSin);
                moving = true;
            }
            caret->setVisible(true);
            lazer::place(*caret, caretX.current, (kControlHeight - kCaretH) * 0.5f, kCaretW, kCaretH);
            caret->setRadius(kCaretRadius);
            caret->setFill(view.theme.text);
            caret->setOpacity(caretOpacity.current * pulse);
        } else {
            caret->setVisible(false);
        }

        // Entry-tier flashes on authControl (z=4,5 so they paint over border/icon and bleed outside).
        moving |= failureFlash.draw(0.f, 0.f, controlCurW, kControlHeight, reduce);
        moving |= successFlash.draw(0.f, 0.f, controlCurW, kControlHeight, reduce);
        return moving;
    }

    bool advanceActionBar(Renderer &r, float w, float h, bool reduce, float travelY) {
        bool moving = false;
        actionBarX = roundf(w - kActionRight - kActionRowW);
        actionBarY = roundf(h - kControlBottomMargin - kActionHeight);
        lazer::place(*actionBar, actionBarX, actionBarY, kActionRowW, kActionHeight);
        actionBar->setTranslate(0.f, travelY);

        const auto &t = view.theme;
        const Color labelGlow = t.glow(t.label, t.control);
        const float edgeAlpha = t.flashGlowEdge();

        for (int i = 0; i < 3; ++i) {
            ActionBtn &btn = actionBtns[size_t(i)];
            const bool avail = view.actionAvailable[size_t(i)];
            const bool interactive = avail && !view.actionRunning && !exiting;
            const bool armed = view.pendingAction == i;
            const bool focused = view.focusedAction == i;
            const bool hovered = view.hoverAction == i && interactive;

            const Color fillTarget = armed ? t.active : (hovered ? t.hover : t.control);
            const Color borderTarget = armed ? t.pink : (focused ? t.focus : t.divider);
            const Color glyphTarget = armed ? t.pink : ((hovered || focused) ? t.label : t.icon);
            const Color pillTarget = armed ? t.pink : t.accent;
            const float pillOpTarget = (armed || hovered || focused) ? 1.f : 0.f;

            btn.fill.target(fillTarget, reduce);
            btn.border.target(borderTarget, reduce);
            btn.glyphTint.target(glyphTarget, reduce);
            btn.pillColor.target(pillTarget, reduce);
            if (reduce)
                btn.pillOpacity.jump(pillOpTarget);
            else
                btn.pillOpacity.target(pillOpTarget);

            moving |= btn.fill.advance(kFastMs, reduce);
            moving |= btn.border.advance(kFastMs, reduce);
            moving |= btn.glyphTint.advance(kFastMs, reduce);
            moving |= btn.pillColor.advance(kFastMs, reduce);
            moving |= btn.pillOpacity.advance(kFastMs, reduce, lazer::Ease::OutQuint);

            const float bx = float(i) * (kActionWidth + kActionGap);
            lazer::place(*btn.box, bx, 0.f, kActionWidth, kActionHeight);
            btn.box->setFill(btn.fill.current);
            btn.box->setBorder(btn.border.current, 1.f);
            btn.box->setRadius(kControlRadius);
            btn.box->setOpacity(avail ? 1.f : kDisabledOpacity);

            if (!actionIconsLoaded)
                btn.glyph->setSourceFile(r, iconRoot() + "/" + kActionGlyphs[size_t(i)], {.targetSize = int(kIconSize)});
            lazer::place(*btn.glyph, roundf((kActionWidth - kIconSize) * 0.5f),
                         roundf((kActionHeight - kIconSize) * 0.5f), kIconSize, kIconSize);
            btn.glyph->setForegroundTint(fixedColorSpec(btn.glyphTint.current));

            lazer::place(*btn.indicator, roundf((kActionWidth - kActionBarPillW) * 0.5f),
                         kActionHeight - kActionBarPillBottom - kActionBarPillH, kActionBarPillW, kActionBarPillH);
            btn.indicator->setRadius(kActionBarPillH * 0.5f);
            btn.indicator->setFill(btn.pillColor.current);
            btn.indicator->setOpacity(btn.pillOpacity.current);
            btn.indicator->setVisible(btn.pillOpacity.current > 0.005f);

            if (view.actionFlashSerial[size_t(i)] != btn.seenFlashSerial) {
                btn.seenFlashSerial = view.actionFlashSerial[size_t(i)];
                btn.flash.recolor(t.label, labelGlow, edgeAlpha);
                btn.flash.restart(reduce);
            }
            moving |= btn.flash.draw(0.f, 0.f, kActionWidth, kActionHeight, reduce);
        }
        actionIconsLoaded = true;

        // Floating status line 8px above actionBar, right-aligned, 11px.
        const bool hasText = !view.actionStatus.empty();
        if (hasText && lastActionStatus != view.actionStatus) {
            lastActionStatus = view.actionStatus;
            actionStatus->setText(view.actionStatus);
            actionStatus->measure(r);
        }
        const Color stColor = view.actionError ? t.pink : t.sessionText;
        actionStatusColor.target(stColor, reduce);
        if (reduce)
            actionStatusOpacity.jump(hasText ? 1.f : 0.f);
        else
            actionStatusOpacity.target(hasText ? 1.f : 0.f);
        moving |= actionStatusColor.advance(kFastMs, reduce);
        moving |= actionStatusOpacity.advance(kFastMs, reduce, lazer::Ease::OutQuint);
        const bool stVis = actionStatusOpacity.current > 0.005f && !lastActionStatus.empty();
        actionStatus->setVisible(stVis);
        if (stVis) {
            actionStatus->setColor(fixedColorSpec(actionStatusColor.current));
            actionStatus->setOpacity(actionStatusOpacity.current);
            const float stW = min(kActionRowW, actionStatus->width());
            lazer::place(*actionStatus, roundf(kActionRowW - stW), roundf(-8.f - actionStatus->height()), stW,
                         actionStatus->height());
        }
        return moving;
    }

    bool advanceTimeline(bool reduce) {
        const long long now = micros();
        bool moving = false;

        switch (phase) {
        case Phase::WaitingCommit:
            return false;

        case Phase::WaitingGrace: {
            if (reduce) {
                waveProgress = 1.f;
                entryBodyProgress = 1.f;
                entryContentProgress = 1.f;
                phase = Phase::Settled;
                return false;
            }
            const float graceMs = view.screenshotMode ? kRevealGraceScreenshotMs : 0.f;
            const float waited = float(now - phaseStart) * 0.001f;
            if (waited < graceMs)
                return true;
            if (!imagesReadyForEntry() && graceRetries < 12) {
                ++graceRetries;
                phaseStart = now;
                return true;
            }
            phase = Phase::Entering;
            entryStart = now;
            trace("lock_wave_start", "output=%s screenshot=%d", outputName.c_str(), view.screenshotMode ? 1 : 0);
            [[fallthrough]];
        }

        case Phase::Entering: {
            const float age = float(now - entryStart) * 0.001f;
            const float wt = lazer::unit(age / kWaveBackdropEnterMs);
            const float bt = lazer::unit(age / kWaveEnterMs);
            const float ct = lazer::unit(age / kContentSpanMs);
            waveProgress = lazer::easeOutQuad(wt);
            entryBodyProgress = lazer::ease(bt);
            entryContentProgress = ct;
            if (wt >= 1.f && bt >= 1.f && ct >= 1.f) {
                waveProgress = 1.f;
                entryBodyProgress = 1.f;
                entryContentProgress = 1.f;
                phase = Phase::Settled;
                trace("lock_entry_done", "output=%s", outputName.c_str());
            } else {
                moving = true;
            }
            return moving;
        }

        case Phase::Settled:
            return false;

        case Phase::UnlockFeedback: {
            const float age = float(now - phaseStart) * 0.001f;
            if (age >= kMediumMs) {
                // t = 160ms: collapse control to 68px and fire entry-tier successFlash.
                localInputMode = false;
                successFlash.recolor(view.theme.notificationFlash,
                                     view.theme.glow(view.theme.notificationFlash, view.theme.control),
                                     view.theme.flashGlowEdge());
                successFlash.restart(reduce);
                phase = Phase::UnlockCollapse;
                phaseStart = now;
            }
            return true;
        }

        case Phase::UnlockCollapse: {
            const float age = float(now - phaseStart) * 0.001f;
            if (age >= kInstantMs) {
                if (reduce) {
                    contentFallProgress = 1.f;
                    exitWaveActive = true;
                    exitBodyProgress = 0.f;
                    waveProgress = 0.f;
                    phase = Phase::ReleaseReady;
                    return false;
                }
                phase = Phase::ContentFall;
                phaseStart = now;
                contentFallProgress = 0.f;
            }
            return true;
        }

        case Phase::ContentFall: {
            const float age = float(now - phaseStart) * 0.001f;
            const float t = lazer::unit(age / kContentSpanMs);
            contentFallProgress = t;
            if (t >= 1.f) {
                contentFallProgress = 1.f;
                if (surfaceRole == Role::SessionLock && view.workspaceMode) {
                    // Hold pure opaque wallpaper on SessionLock until the transparent
                    // LAYER_OVERLAY exit curtain has committed frame 0 underneath.
                    phase = Phase::WaitOverlayExit;
                    phaseStart = now;
                    return false;
                }
                exitWaveActive = true;
                waveExitFrom = waveProgress;
                exitBodyProgress = 1.f;
                phase = Phase::ExitWave;
                phaseStart = now;
                trace("lock_exit_wave_start", "output=%s", outputName.c_str());
                if (onExitWaveStarted)
                    onExitWaveStarted();
            }
            return true;
        }

        case Phase::WaitOverlayExit:
        case Phase::OverlayExitHold:
            return false;

        case Phase::ExitWave: {
            const float age = float(now - phaseStart) * 0.001f;
            const float t = lazer::unit(age / kWaveExitMs);
            exitBodyProgress = 1.f - lazer::easeInQuad(t);
            waveProgress = waveExitFrom * (1.f - lazer::easeInSine(t));
            if (t >= 1.f) {
                exitBodyProgress = 0.f;
                waveProgress = 0.f;
                if (surfaceRole == Role::OverlayExit) {
                    phase = Phase::ReleaseReady;
                    return false;
                }
                phase = Phase::ExitSettle;
                phaseStart = now;
            }
            return true;
        }

        case Phase::ExitSettle: {
            const float age = float(now - phaseStart) * 0.001f;
            if (age >= kExitReleaseSettleMs) {
                phase = Phase::ReleaseReady;
                return false;
            }
            return true;
        }

        case Phase::ReleaseReady:
            return false;
        }
        return false;
    }

    void prepare(Renderer &r) {
        const float w = float(width()), h = float(height());
        if (w <= 0.f || h <= 0.f)
            return;

        const bool reduce = view.reducedMotion;
        bindWallpaperTexture(r);
        bindScreenshotTexture(r);

        bool moving = advanceTimeline(reduce);

        // Root & opaque floor (hidden on transparent OverlayEntry/OverlayExit so
        // live Niri workspaces are visible above the wave curtain).
        const bool isOverlay = surfaceRole != Role::SessionLock;
        lazer::place(root, 0.f, 0.f, w, h);
        lazer::place(*baseRect, 0.f, 0.f, w, h);
        baseRect->setFill(view.theme.surface);
        const bool hideFloor = isOverlay || (exiting && exitWaveActive && exitDesktopReady());
        baseRect->setVisible(!hideFloor);

        // Covered pre-lock screenshot (shrinking from bottom as wave passes 0.3..1.0).
        const float maskProgress = lazer::unit((waveProgress - 0.3f) / 0.7f);
        const float coveredH = h * (1.f - maskProgress);
        const bool showCovered = !isOverlay && !exitWaveActive && coveredH > 0.5f && screenshotTex.valid();
        coveredBaseClip->setVisible(showCovered);
        if (showCovered) {
            lazer::place(*coveredBaseClip, 0.f, 0.f, w, coveredH);
            lazer::place(*screenshotImg, 0.f, 0.f, w, h);
            if (screenshotImg->textureId() != screenshotTex.id)
                screenshotImg->setExternalTexture(r, screenshotTex);
        }

        // Exit desktop image (snapshot if captured, else wallpaper; omitted on OverlayExit).
        const bool showExitDesktop = !isOverlay && exitWaveActive && exitDesktopReady();
        exitDesktopImg->setVisible(showExitDesktop);
        if (showExitDesktop) {
            const TextureHandle &exitTex = screenshotTex.valid() ? screenshotTex : wallpaperTex;
            lazer::place(*exitDesktopImg, 0.f, 0.f, w, h);
            if (exitDesktopImg->textureId() != exitTex.id)
                exitDesktopImg->setExternalTexture(r, exitTex);
        }

        // Four-band osu!lazer fullscreen wave curtain.
        const bool showWave =
            waveProgress > 0.0005f && phase != Phase::OverlayExitHold && (phase != Phase::Settled || exitWaveActive);
        waveLayer->setVisible(showWave);
        if (showWave) {
            lazer::place(*waveLayer, 0.f, 0.f, w, h);
            for (int k = 0; k < 4; ++k) {
                waveBands[size_t(k)]->setFill(view.theme.curtains[size_t(k)]);
                lazer::placeBand(*waveBands[size_t(k)], k, w, h, waveProgress, reduce);
            }
        }

        // Opened two-viewport body containing pinned wallpaper + moving foreground UI.
        const float bodyProgress =
            (surfaceRole == Role::OverlayExit || exitWaveActive) ? exitBodyProgress : entryBodyProgress;
        const bool showOpened = bodyProgress > 0.0005f;
        openedRegion->setVisible(showOpened);
        if (showOpened) {
            lazer::place(*openedRegion, 0.f, 0.f, w, h);
            const float bodyY = reduce ? 0.f : h * 2.f * (1.f - bodyProgress);
            lazer::place(*openedContent, 0.f, bodyY, w, h);
            openedContent->setOpacity(reduce ? bodyProgress : 1.f);

            // Solid theme floor inside openedContent guarantees zero bleed if no wallpaper is set.
            lazer::place(*openedFloor, 0.f, 0.f, w, h);
            openedFloor->setFill(view.theme.surface);
            openedFloor->setVisible(!wallpaperTex.valid());

            // Wallpaper pinned to viewport coordinates while clipped by openedContent.
            lazer::place(*wallpaperHost, 0.f, -bodyY, w, h);
            const bool hasWp = wallpaperTex.valid();
            wallpaperImg->setVisible(hasWp);
            if (hasWp) {
                lazer::place(*wallpaperImg, 0.f, 0.f, w, h);
                if (wallpaperImg->textureId() != wallpaperTex.id)
                    wallpaperImg->setExternalTexture(r, wallpaperTex);
            }

            const bool showForeground = surfaceRole != Role::OverlayExit;
            foregroundBody->setVisible(showForeground);
            if (showForeground) {
                lazer::place(*foregroundBody, 0.f, 0.f, w, h);

                // Staggered rise/fall vertical offsets (bottom-to-top: actions -> control -> clock).
                const float controlDist = lock_theme::travelBelow(h, h - kControlBottomMargin, kControlHeight);
                const float actionDist = controlDist;
                const float estClockH = clockHost->height() > 1.f ? clockHost->height() : 160.f;
                const float clockBottom = clockCenterY.current * h + estClockH * 0.5f;
                const float clockDist = lock_theme::travelBelow(h, clockBottom, estClockH);

                auto blockOffset = [&](int idx, float dist) {
                    if (reduce)
                        return 0.f;
                    const float riseOff = entryContentProgress < 1.f
                                              ? (1.f - lock_theme::contentSlot(entryContentProgress, idx, true)) * dist
                                              : 0.f;
                    const float fallOff =
                        contentFallProgress > 0.f ? lock_theme::contentSlot(contentFallProgress, idx, false) * dist
                                                  : 0.f;
                    return riseOff + fallOff;
                };

                moving |= advanceClock(r, w, h, reduce, blockOffset(0, clockDist));
                moving |= advanceAuthControl(r, w, h, reduce, blockOffset(1, controlDist));
                moving |= advanceActionBar(r, w, h, reduce, blockOffset(2, actionDist));
            }
        }

        animating = moving;
        dirty = false;
        requestRedraw();
    }

    void onFrameCallbackDone() override {
        if (animating || dirty)
            requestUpdate();
    }

  public:
    LockSurface(WaylandConnection &connection, RenderContext &renderContext, LockView &sharedView,
                string initialScreenshot, function<void()> exitWaveCb, Role roleKind = Role::SessionLock)
        : Surface(connection), surfaceRole(roleKind), renderer(renderContext), cache(renderContext.asyncTextureCache()),
          view(sharedView), screenshotPath(std::move(initialScreenshot)), onExitWaveStarted(std::move(exitWaveCb)) {
        setDebugName(roleKind == Role::SessionLock   ? "afloat-native-lock"
                     : roleKind == Role::OverlayEntry ? "afloat-native-lock-entry"
                                                      : "afloat-native-lock-exit");
        setRenderContext(&renderer);
        setHoldFirstFrameForPendingContent(false);
        setOpaque(roleKind == Role::SessionLock);

        clockCenterX.jump(0.5f);
        clockCenterY.jump(0.5f);
        clockColorTween.jump(view.theme.clock);

        // z=0: opaque theme floor.
        baseRect = lazer::box(root, view.theme.surface);
        baseRect->setZIndex(0);

        // z=1: pre-lock screenshot (entry) + exit desktop image.
        coveredBaseClip = lazer::child<Node>(root);
        coveredBaseClip->setZIndex(1);
        coveredBaseClip->setClipChildren(true);
        coveredBaseClip->setVisible(false);
        screenshotImg = lazer::child<Image>(*coveredBaseClip);
        screenshotImg->setFit(ImageFit::Cover);

        exitDesktopImg = lazer::child<Image>(root);
        exitDesktopImg->setZIndex(1);
        exitDesktopImg->setFit(ImageFit::Cover);
        exitDesktopImg->setVisible(false);

        // z=2: four-band osu!lazer wave curtain.
        waveLayer = lazer::child<Node>(root);
        waveLayer->setZIndex(2);
        waveLayer->setClipChildren(true);
        waveLayer->setVisible(false);
        for (int k = 0; k < 4; ++k) {
            waveBands[size_t(k)] = lazer::box(*waveLayer, view.theme.curtains[size_t(k)]);
            waveBands[size_t(k)]->setRotation(lazer::angles[k] * std::numbers::pi_v<float> / 180.f);
        }

        // z=3: openedRegion -> openedContent -> wallpaperHost + foregroundBody.
        openedRegion = lazer::child<Node>(root);
        openedRegion->setZIndex(3);
        openedRegion->setClipChildren(true);
        openedRegion->setVisible(false);
        openedContent = lazer::child<Node>(*openedRegion);
        openedContent->setClipChildren(true);
        openedFloor = lazer::box(*openedContent, view.theme.surface);
        openedFloor->setVisible(false);
        wallpaperHost = lazer::child<Node>(*openedContent);
        wallpaperImg = lazer::child<Image>(*wallpaperHost);
        wallpaperImg->setFit(ImageFit::Cover);
        wallpaperImg->setVisible(false);
        foregroundBody = lazer::child<Node>(*openedContent);

        // Clock & date inside foregroundBody.
        clockHost = lazer::child<Node>(*foregroundBody);
        clockHost->setZIndex(1);
        timeRow = lazer::child<Node>(*clockHost);
        secondsClip = lazer::child<Node>(*timeRow);
        secondsClip->setClipChildren(true);

        // Auth control inside foregroundBody.
        authControl = lazer::box(*foregroundBody, view.theme.control, kControlRadius);
        authControl->setZIndex(2);
        lockIcon = lazer::child<Image>(*authControl);
        lockIcon->setSize(kIconSize, kIconSize);
        passwordClip = lazer::child<Node>(*authControl);
        passwordClip->setClipChildren(true);
        passwordClip->setVisible(false);
        for (auto &slot : dots) {
            slot.glow = lazer::child<RectNode>(*passwordClip);
            slot.glow->setHitTestVisible(false);
            slot.glow->setVisible(false);
            slot.capsule = lazer::box(*passwordClip, view.theme.text, kDotCapsuleRadius);
            slot.capsule->setHitTestVisible(false);
            slot.capsule->setVisible(false);
        }
        caret = lazer::box(*passwordClip, view.theme.text, kCaretRadius);
        caret->setZIndex(2);
        caret->setHitTestVisible(false);
        caret->setVisible(false);
        failureFlash.mount(*authControl, 4, kControlRadius, lazer::kWideGlowSpread, kEntryFlashMs, 1.f, 1.f,
                           lazer::Ease::OutQuart);
        successFlash.mount(*authControl, 6, kControlRadius, lazer::kWideGlowSpread, kEntryFlashMs, 1.f, 1.f,
                           lazer::Ease::OutQuart);

        // Action bar inside foregroundBody.
        actionBar = lazer::child<Node>(*foregroundBody);
        actionBar->setZIndex(3);
        for (int i = 0; i < 3; ++i) {
            ActionBtn &btn = actionBtns[size_t(i)];
            btn.box = lazer::box(*actionBar, view.theme.control, kControlRadius);
            btn.glyph = lazer::child<Image>(*btn.box);
            btn.glyph->setSize(kIconSize, kIconSize);
            btn.indicator = lazer::box(*btn.box, view.theme.accent, kActionBarPillH * 0.5f);
            btn.indicator->setVisible(false);
            btn.flash.mount(*btn.box, 10, kControlRadius, 8.f, kClickFlashMs, 0.3f, 0.55f, lazer::Ease::OutQuint);
        }
        actionStatus = lazer::label(*actionBar, "", 11.f, view.theme.sessionText);
        if (!view.uiFont.empty())
            actionStatus->setFontFamily(view.uiFont);
        actionStatus->setTextAlign(TextAlign::End);
        actionStatus->setEllipsize(TextEllipsize::End);
        actionStatus->setMaxWidth(kActionRowW);
        actionStatus->setVisible(false);

        setSceneRoot(&root);
        setPrepareFrameCallback([this](bool, bool) { prepare(renderTarget().renderer()); });
        setScaleChangedCallback([this](float) {
            dirty = true;
            requestUpdate();
        });
    }

    ~LockSurface() override {
        setSceneRoot(nullptr);
        releaseTextureReq(screenshotReq, screenshotSub, screenshotTex);
        releaseTextureReq(wallpaperReq, wallpaperSub, wallpaperTex);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (lockRole)
            ext_session_lock_surface_v1_destroy(lockRole);
        lockRole = nullptr;
        if (layerRole)
            zwlr_layer_surface_v1_destroy(layerRole);
        layerRole = nullptr;
    }

    bool initialize() override { return false; }

    bool initializeLock(ext_session_lock_v1 *lock, wl_output *target, string name) {
        output = target;
        outputName = std::move(name);
        if (!createWlSurface())
            return false;
        lockRole = ext_session_lock_v1_get_lock_surface(lock, m_surface, output);
        if (!lockRole)
            return false;
        static const ext_session_lock_surface_v1_listener listener{
            .configure = &LockSurface::handleConfigure,
        };
        ext_session_lock_surface_v1_add_listener(lockRole, &listener, this);
        setRunning(true);
        return true;
    }

    bool initializeOverlay(wl_output *target, string name) {
        output = target;
        outputName = std::move(name);
        auto *shell = m_connection.extension<LayerShell>().shell;
        if (!shell || !createWlSurface())
            return false;
        const char *ns = surfaceRole == Role::OverlayEntry ? "afloat-lock-entry" : "afloat-lock-exit";
        layerRole = zwlr_layer_shell_v1_get_layer_surface(shell, m_surface, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, ns);
        if (!layerRole)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            .configure = &LockSurface::handleLayerConfigure,
            .closed = &LockSurface::handleLayerClosed,
        };
        zwlr_layer_surface_v1_add_listener(layerRole, &listener, this);
        zwlr_layer_surface_v1_set_anchor(layerRole, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(layerRole, 0, 0);
        zwlr_layer_surface_v1_set_exclusive_zone(layerRole, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            layerRole, surfaceRole == Role::OverlayEntry ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                         : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        if (surfaceRole == Role::OverlayExit) {
            setInputRegion({});
            waveProgress = 1.f;
            exitBodyProgress = 1.f;
            contentFallProgress = 1.f;
            exiting = true;
            phase = Phase::OverlayExitHold;
            phaseStart = micros();
        }
        setRunning(true);
        wl_surface_commit(m_surface);
        return true;
    }

    void startSeamlessEntry(long long startUs) {
        entryStart = startUs;
        if (view.reducedMotion) {
            waveProgress = 1.f;
            entryBodyProgress = 1.f;
            entryContentProgress = 1.f;
            phase = Phase::Settled;
        } else {
            phase = Phase::Entering;
        }
        dirty = true;
        requestUpdate();
    }

    void adoptSeamlessEntry(long long startUs) {
        entryStart = startUs;
        const float age = max(0.f, float(micros() - startUs) * 0.001f);
        if (view.reducedMotion || age >= kWaveEnterMs) {
            waveProgress = 1.f;
            entryBodyProgress = 1.f;
            entryContentProgress = 1.f;
            phase = Phase::Settled;
        } else {
            waveProgress = 1.f;
            entryBodyProgress = 1.f;
            entryContentProgress = lazer::unit(age / kContentSpanMs);
            phase = Phase::Entering;
        }
        dirty = true;
        requestUpdate();
    }

    void startOverlayExitWave() {
        if (surfaceRole != Role::OverlayExit)
            return;
        exiting = true;
        exitWaveActive = true;
        waveExitFrom = 1.f;
        waveProgress = 1.f;
        exitBodyProgress = 1.f;
        phase = Phase::ExitWave;
        phaseStart = micros();
        trace("lock_overlay_exit_wave", "output=%s", outputName.c_str());
        dirty = true;
        requestUpdate();
    }

    void startEntryReveal() {
        if (phase != Phase::WaitingCommit)
            return;
        if (view.reducedMotion) {
            waveProgress = 1.f;
            entryBodyProgress = 1.f;
            entryContentProgress = 1.f;
            phase = Phase::Settled;
        } else {
            phase = Phase::WaitingGrace;
            phaseStart = micros();
            graceRetries = 0;
        }
        dirty = true;
        requestUpdate();
    }

    void startUnlockSequence() {
        if (exiting)
            return;
        exiting = true;
        localInputMode = true;
        localUnlockedIcon = true;
        phase = Phase::UnlockFeedback;
        phaseStart = micros();
        dirty = true;
        requestUpdate();
    }

    void syncPlacement(bool animate) {
        if (!configured)
            return;
        float cx = 0.5f, cy = 0.5f, lum = -1.f;
        if (view.lockClockAutoPlacement && view.clockPlacement && !view.wallpaper.empty()) {
            const int w = int(width()), h = int(height());
            if (auto found = view.clockPlacement->lookup(view.wallpaper, w, h)) {
                cx = found->centerX;
                cy = found->centerY;
                lum = found->luminance;
            } else if (!placementRequested) {
                placementRequested = true;
                view.clockPlacement->requestNow(view.wallpaper, w, h);
            }
        }
        if (!placementInitialized || !animate || view.reducedMotion) {
            clockCenterX.jump(cx);
            clockCenterY.jump(cy);
            placementInitialized = true;
        } else {
            clockCenterX.target(cx);
            clockCenterY.target(cy);
        }
        if (lum != appliedLuminance || appliedPlacementWp != view.wallpaper) {
            appliedLuminance = lum;
            appliedPlacementWp = view.wallpaper;
            const Color nextClock = lock_theme::clockThemeColor(view.theme.accent, lum, view.theme.light);
            clockColorTween.target(nextClock, !animate || view.reducedMotion);
        }
        dirty = true;
        requestUpdate();
    }

    void applyView() {
        dirty = true;
        requestUpdate();
        requestRedraw();
    }

    void render() override {
        frameCommitted = true;
        Surface::render();
    }

    const string &name() const { return outputName; }
    wl_output *targetOutput() const { return output; }
    bool isConfigured() const { return configured; }
    bool committedFrame() const { return frameCommitted; }
    bool waitingOverlayExit() const { return phase == Phase::WaitOverlayExit; }
    bool releaseReady() const { return phase == Phase::ReleaseReady; }
    bool isAnimating() const {
        return animating ||
               (phase != Phase::Settled && phase != Phase::WaitingCommit && phase != Phase::WaitOverlayExit &&
                phase != Phase::OverlayExitHold && phase != Phase::ReleaseReady);
    }
    bool interactive() const { return !exiting && (entryBodyProgress > 0.01f || view.reducedMotion); }

    int nextTimerMs() const {
        const long long now = micros();
        auto leftMs = [&](long long targetUs) {
            return int(clamp<long long>((targetUs - now + 999) / 1000, 0, 1000));
        };
        switch (phase) {
        case Phase::WaitingGrace: {
            const float graceMs = view.screenshotMode ? kRevealGraceScreenshotMs : 0.f;
            return leftMs(phaseStart + static_cast<long long>(graceMs * 1000.f));
        }
        case Phase::UnlockFeedback:
            return leftMs(phaseStart + static_cast<long long>(kMediumMs * 1000.f));
        case Phase::UnlockCollapse:
            return leftMs(phaseStart + static_cast<long long>(kInstantMs * 1000.f));
        case Phase::ExitSettle:
            return leftMs(phaseStart + static_cast<long long>(kExitReleaseSettleMs * 1000.f));
        case Phase::Entering:
        case Phase::ContentFall:
        case Phase::ExitWave:
            return 16;
        default:
            return animating ? 16 : -1;
        }
    }

    bool hitControl(float x, float y) const {
        if (!interactive())
            return false;
        return x >= controlX && x < controlX + controlCurW && y >= controlY && y < controlY + kControlHeight;
    }

    int actionAt(float x, float y) const {
        if (!interactive())
            return -1;
        if (y < actionBarY || y >= actionBarY + kActionHeight)
            return -1;
        for (int i = 0; i < 3; ++i) {
            const float bx = actionBarX + float(i) * (kActionWidth + kActionGap);
            if (x >= bx && x < bx + kActionWidth)
                return i;
        }
        return -1;
    }
};

} // namespace

struct LockScreen::Impl {
    enum class State { Idle, Preparing, Locked, Exiting, OverlayExiting };
    enum class PrepPhase {
        None,
        Standdown,
        Capturing,
        Decoding,
        WorkspaceOverlayConfigure,
        WorkspaceOverlaySweep,
    };

    struct CaptureJob {
        wl_output *output = nullptr;
        string outputName;
        string path;
        pid_t pid = -1;
        bool done = false;
        bool ok = false;
    };

    struct PreDecodeSlot {
        optional<ImageDecodeRequest> req;
        AsyncTextureCache::ReadySubscription sub;
        bool done = false;
    };

    WaylandConnection &connection;
    RenderContext &renderer;
    AsyncTextureCache *cache = nullptr;
    bool enabled;
    State state = State::Idle;
    PrepPhase prepPhase = PrepPhase::None;
    bool screenshotMode = false;
    bool workspaceMode = false;
    bool workspacePushed = false;
    bool lockedEvent = false;
    bool startupFlag = false;
    bool selfTestArmed = false;
    bool selfTestActive = false;
    long long selfTestDeadline = 0;
    string startupSessionKey;
    u32string input;
    Backdrop backdrop;
    LockView view;
    vector<unique_ptr<LockSurface>> surfaces;
    vector<unique_ptr<LockSurface>> overlaySurfaces;
    vector<pid_t> zombies;
    ext_session_lock_v1 *lockObj = nullptr;

    // Preparation: stand-down, grim capture, texture pre-decode, workspace overlay.
    function<void(bool active, bool photograph)> onStandby;
    function<bool()> isDesktopClear;
    function<bool()> workspaceAvailable;
    function<void()> workspacePush;
    function<void()> workspaceRestore;
    long long seamlessEntryStart = 0;
    long long overlayConfigureDeadline = 0;
    long long overlayExitHoldDeadline = 0;
    long long overlayRestoreAt = 0;
    long long overlayBarReturnAt = 0;
    long long overlayExitFailsafeAt = 0;
    bool overlayStandbyHeld = false;
    uint64_t captureGeneration = 0;
    long long standdownDeadline = 0;
    long long prepareDeadline = 0;
    long long captureDeadline = 0;
    vector<CaptureJob> captures;
    unordered_map<wl_output *, string> capturedPaths;
    vector<string> tempSnapshotFiles;
    vector<unique_ptr<PreDecodeSlot>> preDecodes;

    // Clock & auth.
    long long nextClock = 0;
    int authFd = -1;
    pid_t authPid = -1;
    string authOut;
    long long authDeadline = 0;
    bool authRunning = false;
    long long exitFailsafeAt = 0;

    // Session actions.
    SessionActions *actions = nullptr;
    int pendingAction = -1, focusedAction = -1, hoverAction = -1, pressedAction = -1;
    bool pressedControl = false;
    string actionError, actionResult;
    uint64_t seenActionSerial = 0;

    Impl(WaylandConnection &c, RenderContext &r, bool on, SessionActions *a)
        : connection(c), renderer(r), cache(r.asyncTextureCache()), enabled(on), actions(a) {
        seenActionSerial = actions ? actions->serial() : 0;
        selfTestArmed = selfTestEnabled();
    }

    ~Impl() {
        cancelAuth();
        abortCaptures();
        clearPreDecodes();
        cleanupSnapshotFiles();
        overlaySurfaces.clear();
        surfaces.clear();
        // Never send unlock_and_destroy from teardown: a graceful exit while
        // locked must leave the compositor session locked.
        lockObj = nullptr;
        reapZombies();
    }

    const char *stateName() const {
        switch (state) {
        case State::Idle:
            return "idle";
        case State::Preparing:
            return "preparing";
        case State::Locked:
            return "locked";
        case State::Exiting:
            return "exiting";
        case State::OverlayExiting:
            return "overlay_exiting";
        }
        return "idle";
    }

    void pushWorkspacesOnce() {
        if (!workspaceMode || workspacePushed)
            return;
        workspacePushed = true;
        if (workspacePush)
            workspacePush();
    }

    void restoreWorkspacesOnce() {
        if (!workspacePushed)
            return;
        workspacePushed = false;
        if (workspaceRestore)
            workspaceRestore();
    }

    void reapZombies() {
        int status = 0;
        for (auto it = zombies.begin(); it != zombies.end();) {
            const pid_t done = waitpid(*it, &status, WNOHANG);
            if (done == *it || (done < 0 && errno == ECHILD))
                it = zombies.erase(it);
            else
                ++it;
        }
    }

    void abortCaptures() {
        for (auto &job : captures) {
            if (job.pid > 0 && !job.done) {
                kill(job.pid, SIGKILL);
                int status = 0;
                if (waitpid(job.pid, &status, WNOHANG) == 0)
                    zombies.push_back(job.pid);
                job.pid = -1;
                job.done = true;
            }
        }
        captures.clear();
    }

    void clearPreDecodes() {
        for (auto &slot : preDecodes) {
            if (!slot)
                continue;
            slot->sub.disconnect();
            if (slot->req && cache)
                cache->release(*slot->req);
        }
        preDecodes.clear();
    }

    void cleanupSnapshotFiles() {
        error_code ec;
        for (const auto &path : tempSnapshotFiles)
            fs::remove(path, ec);
        tempSnapshotFiles.clear();
        capturedPaths.clear();
    }

    void clearActionState() {
        pendingAction = focusedAction = hoverAction = pressedAction = -1;
        pressedControl = false;
        actionError.clear();
        actionResult.clear();
    }

    string effectiveWallpaper() const {
        if (selfTestEnabled()) {
            if (const char *overrideWp = g_getenv("AFLOAT_LOCK_WALLPAPER"); overrideWp && *overrideWp)
                return overrideWp;
        }
        return backdrop.wallpaper;
    }

    void freezeThemeSnapshot() {
        view.theme = lock_theme::buildSnapshot(backdrop.light, backdrop.adapt, backdrop.flashGlow, backdrop.palette);
        view.wallpaper = effectiveWallpaper();
        view.monoFont = backdrop.monoFontFamily.empty() ? "monospace" : backdrop.monoFontFamily;
        view.uiFont = backdrop.uiFontFamily;
        view.lockClockAutoPlacement = backdrop.lockClockAutoPlacement;
        view.clockPlacement = backdrop.clockPlacement;
        view.screenshotMode = screenshotMode;
        view.workspaceMode = workspaceMode;
        view.reducedMotion = lazer::reducedMotion();
    }

    void syncView() {
        view.inputCount = min(input.size(), kMaskCells);
        view.authRunning = authRunning;
        view.actionAvailable = {actions && actions->available(kActionIds[0]),
                                actions && actions->available(kActionIds[1]),
                                actions && actions->available(kActionIds[2])};
        view.actionRunning = actions && actions->running();
        view.focusedAction = focusedAction;
        view.hoverAction = hoverAction;
        view.pendingAction = pendingAction;
        if (!actionError.empty()) {
            view.actionStatus = actionError;
            view.actionError = true;
        } else if (pendingAction >= 0) {
            view.actionStatus = "确认" + SessionActions::label(kActionIds[size_t(pendingAction)]) + "？";
            view.actionError = false;
        } else {
            view.actionStatus = actionResult;
            view.actionError = false;
        }
        for (auto &surface : surfaces)
            surface->applyView();
        for (auto &surface : overlaySurfaces)
            surface->applyView();
    }

    void refreshClock(bool force) {
        const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(now);
        const int h = g_date_time_get_hour(dt);
        const int m = g_date_time_get_minute(dt);
        const int s = g_date_time_get_second(dt);
        g_autofree auto day = g_date_time_format(dt, "%Y.%m.%d");
        const string dateStr = day ? string(day) : string("----.--.--");
        if (!force && view.hour == h && view.minute == m && view.second == s && view.date == dateStr)
            return;
        view.hour = h;
        view.minute = m;
        view.second = s;
        view.date = dateStr;
        syncView();
    }

    bool createSurfaceFor(const WaylandOutput &wo) {
        if (!wo.output || !lockObj)
            return false;
        for (auto &existing : surfaces)
            if (existing->targetOutput() == wo.output)
                return true;
        string snapPath;
        if (auto it = capturedPaths.find(wo.output); it != capturedPaths.end())
            snapPath = it->second;
        auto created = make_unique<LockSurface>(connection, renderer, view, snapPath, [this] {
            if (state == State::Exiting)
                exitFailsafeAt = micros() + kExitFailsafeUs;
        });
        if (!created->initializeLock(lockObj, wo.output, wo.connectorName)) {
            trace("lock_output_failed", "output=%s", wo.connectorName.c_str());
            return false;
        }
        if (workspaceMode && seamlessEntryStart > 0)
            created->adoptSeamlessEntry(seamlessEntryStart);
        else if (state == State::Locked)
            created->startEntryReveal();
        else if (state == State::Exiting)
            created->startUnlockSequence();
        trace("lock_output_added", "output=%s total=%zu", created->name().c_str(), surfaces.size() + 1);
        surfaces.push_back(std::move(created));
        return true;
    }

    void startWorkspaceEntryOverlay() {
        overlaySurfaces.clear();
        refreshClock(true);
        for (const auto &wo : connection.outputs()) {
            if (!wo.output)
                continue;
            auto created =
                make_unique<LockSurface>(connection, renderer, view, string{}, nullptr, LockSurface::Role::OverlayEntry);
            if (created->initializeOverlay(wo.output, wo.connectorName))
                overlaySurfaces.push_back(std::move(created));
        }
        if (overlaySurfaces.empty()) {
            pushWorkspacesOnce();
            commitLock();
            return;
        }
        prepPhase = PrepPhase::WorkspaceOverlayConfigure;
        overlayConfigureDeadline = micros() + kOverlayConfigureTimeoutUs;
        syncView();
        wl_display_flush(connection.display());
    }

    void mountWorkspaceExitOverlay() {
        overlaySurfaces.clear();
        for (const auto &wo : connection.outputs()) {
            if (!wo.output)
                continue;
            auto created =
                make_unique<LockSurface>(connection, renderer, view, string{}, nullptr, LockSurface::Role::OverlayExit);
            if (created->initializeOverlay(wo.output, wo.connectorName))
                overlaySurfaces.push_back(std::move(created));
        }
        overlayExitHoldDeadline = micros() + kOverlayExitHoldTimeoutUs;
        trace("lock_overlay_exit_mount", "outputs=%zu", overlaySurfaces.size());
        wl_display_flush(connection.display());
    }

    void finishDecodingStage() {
        if (workspaceMode && !view.reducedMotion)
            startWorkspaceEntryOverlay();
        else {
            if (workspaceMode)
                pushWorkspacesOnce();
            commitLock();
        }
    }

    void syncOutputs() {
        if (state == State::Idle || !lockObj)
            return;
        vector<wl_output *> live;
        for (const auto &wo : connection.outputs())
            if (wo.output)
                live.push_back(wo.output);
        for (auto it = surfaces.begin(); it != surfaces.end();) {
            if (ranges::find(live, (*it)->targetOutput()) == live.end()) {
                trace("lock_output_removed", "output=%s remaining=%zu", (*it)->name().c_str(), surfaces.size() - 1);
                it = surfaces.erase(it);
            } else {
                ++it;
            }
        }
        for (const auto &wo : connection.outputs())
            if (wo.output)
                createSurfaceFor(wo);
    }

    void startGrimCaptures() {
        abortCaptures();
        cleanupSnapshotFiles();
        ++captureGeneration;
        const string dir = snapshotDir();
        error_code ec;
        fs::create_directories(dir, ec);
        size_t idx = 0;
        for (const auto &wo : connection.outputs()) {
            if (!wo.output)
                continue;
            const string outPath = dir + "/afloat-lock-" + to_string(captureGeneration) + "-" + to_string(idx++) + ".jpg";
            CaptureJob job;
            job.output = wo.output;
            job.outputName = wo.connectorName;
            job.path = outPath;

            vector<string> args = {"grim", "-t", "jpeg", "-q", "85"};
            if (!wo.connectorName.empty()) {
                args.push_back("-o");
                args.push_back(wo.connectorName);
            }
            args.push_back(outPath);
            vector<char *> argv;
            argv.reserve(args.size() + 1);
            for (auto &a : args)
                argv.push_back(const_cast<char *>(a.c_str()));
            argv.push_back(nullptr);

            posix_spawn_file_actions_t fa;
            posix_spawn_file_actions_init(&fa);
            posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
            posix_spawn_file_actions_addopen(&fa, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
            pid_t pid = -1;
            const int rc = posix_spawnp(&pid, "grim", &fa, nullptr, argv.data(), environ);
            posix_spawn_file_actions_destroy(&fa);
            if (rc == 0 && pid > 0) {
                job.pid = pid;
                tempSnapshotFiles.push_back(outPath);
                captures.push_back(std::move(job));
            } else {
                trace("lock_grim_spawn_failed", "output=%s rc=%d", wo.connectorName.c_str(), rc);
            }
        }
        captureDeadline = micros() + kScreenshotTimeoutUs;
        prepareDeadline = micros() + kPrepareScreenshotFailsafeUs;
        prepPhase = PrepPhase::Capturing;
        if (captures.empty())
            beginPreDecode();
    }

    void beginPreDecode() {
        clearPreDecodes();
        prepPhase = PrepPhase::Decoding;
        if (!cache) {
            finishDecodingStage();
            return;
        }
        auto enqueue = [&](const string &path, int target) {
            if (path.empty() || target <= 0)
                return;
            ImageDecodeRequest req;
            req.path = path;
            req.targetSize = target;
            req.generation = cache->generation(path);
            auto slot = make_unique<PreDecodeSlot>();
            slot->req = req;
            const TextureHandle h = cache->acquire(req);
            if (h.valid() || cache->failed(req)) {
                slot->done = true;
            } else {
                PreDecodeSlot *raw = slot.get();
                slot->sub = cache->subscribeReady(req, [raw](TextureHandle) { raw->done = true; });
            }
            preDecodes.push_back(std::move(slot));
        };
        const string wp = effectiveWallpaper();
        for (const auto &wo : connection.outputs()) {
            if (!wo.output)
                continue;
            const uint32_t w =
                uint32_t(max<int>(1, int(wo.logicalWidth > 0 ? wo.logicalWidth : wo.effectiveLogicalWidth())));
            const uint32_t h =
                uint32_t(max<int>(1, int(wo.logicalHeight > 0 ? wo.logicalHeight : wo.effectiveLogicalHeight())));
            const int target = computeDecodeTarget(w, h, wo.configuredScale());
            if (!wp.empty())
                enqueue(wp, target);
            if (auto it = capturedPaths.find(wo.output); it != capturedPaths.end())
                enqueue(it->second, target);
        }
        const bool allReady = ranges::all_of(preDecodes, [](const auto &s) { return !s || s->done; });
        if (allReady)
            finishDecodingStage();
    }

    void commitLock() {
        if (state != State::Preparing || lockObj)
            return;
        abortCaptures();
        prepPhase = PrepPhase::None;
        auto *manager = connection.extension<SessionLockExtension>().manager;
        if (!manager) {
            trace("lock_unavailable");
            finishToIdle();
            return;
        }
        lockObj = ext_session_lock_manager_v1_lock(manager);
        if (!lockObj) {
            finishToIdle();
            return;
        }
        static const ext_session_lock_v1_listener listener{
            .locked = [](void *data, ext_session_lock_v1 *) { static_cast<Impl *>(data)->onLocked(); },
            .finished = [](void *data, ext_session_lock_v1 *) { static_cast<Impl *>(data)->onFinished(); },
        };
        ext_session_lock_v1_add_listener(lockObj, &listener, this);
        refreshClock(true);
        for (const auto &wo : connection.outputs())
            if (wo.output)
                createSurfaceFor(wo);
        // Release pre-decode holds once surfaces hold their own references (or keep until locked).
        trace("lock_commit", "startup=%d screenshot=%d outputs=%zu snapshots=%zu", startupFlag ? 1 : 0,
              screenshotMode ? 1 : 0, surfaces.size(), capturedPaths.size());
        syncView();
        wl_display_flush(connection.display());
    }

    void onLocked() {
        if (state != State::Preparing)
            return;
        state = State::Locked;
        lockedEvent = true;
        trace("lock_locked", "startup=%d outputs=%zu", startupFlag ? 1 : 0, surfaces.size());
        if (startupFlag && !startupSessionKey.empty())
            writeMarker(startupSessionKey);
        startupFlag = false;
        if (selfTestActive)
            selfTestDeadline = micros() + selfTestDelayUs();
        nextClock = 0;
        refreshClock(true);
        if (workspaceMode && seamlessEntryStart > 0) {
            for (auto &surface : surfaces)
                surface->adoptSeamlessEntry(seamlessEntryStart);
            overlaySurfaces.clear();
        } else {
            for (auto &surface : surfaces)
                surface->startEntryReveal();
        }
        clearPreDecodes();
    }

    void finishToIdle() {
        const bool wasHolding =
            (state == State::Preparing || state == State::Locked || state == State::Exiting || overlayStandbyHeld);
        abortCaptures();
        clearPreDecodes();
        overlaySurfaces.clear();
        surfaces.clear();
        cleanupSnapshotFiles();
        restoreWorkspacesOnce();
        state = State::Idle;
        prepPhase = PrepPhase::None;
        screenshotMode = false;
        workspaceMode = false;
        seamlessEntryStart = 0;
        overlayConfigureDeadline = 0;
        overlayExitHoldDeadline = 0;
        overlayRestoreAt = 0;
        overlayBarReturnAt = 0;
        overlayExitFailsafeAt = 0;
        overlayStandbyHeld = false;
        lockedEvent = false;
        startupFlag = false;
        selfTestActive = false;
        selfTestDeadline = 0;
        exitFailsafeAt = 0;
        cancelAuth();
        input.clear();
        view.inputMode = false;
        view.unlockedIcon = false;
        authRunning = false;
        clearActionState();
        if (wasHolding && onStandby)
            onStandby(false, false);
    }

    void onFinished() {
        const bool hadLocked = lockedEvent;
        trace("lock_finished", "state=%s locked_event=%d", stateName(), hadLocked ? 1 : 0);
        if (lockObj) {
            if (hadLocked)
                ext_session_lock_v1_unlock_and_destroy(lockObj);
            else
                ext_session_lock_v1_destroy(lockObj);
            lockObj = nullptr;
        }
        finishToIdle();
    }

    bool request(bool startup) {
        if (!enabled)
            return false;
        if (state == State::OverlayExiting) {
            overlaySurfaces.clear();
            finishToIdle();
        }
        if (state != State::Idle || lockObj)
            return false;
        auto *manager = connection.extension<SessionLockExtension>().manager;
        if (!manager) {
            trace("lock_unavailable");
            return false;
        }
        const bool canWs = !startup && !selfTestActive && workspaceAvailable && workspaceAvailable();
        const string mode = startup ? "wallpaper" : configuredBackgroundMode(canWs);
        screenshotMode = (mode == "screenshot");
        workspaceMode = (mode == "workspace") && canWs;
        workspacePushed = false;
        seamlessEntryStart = 0;
        state = State::Preparing;
        prepPhase = workspaceMode ? PrepPhase::Decoding : PrepPhase::Standdown;
        lockedEvent = false;
        startupFlag = startup;
        authRunning = false;
        input.clear();
        view.inputMode = false;
        view.unlockedIcon = false;
        clearActionState();
        freezeThemeSnapshot();

        const long long now = micros();
        standdownDeadline = now + kStanddownBudgetUs;
        prepareDeadline = now + (screenshotMode ? kPrepareScreenshotFailsafeUs : kPrepareWallpaperFailsafeUs);
        trace("lock_request", "startup=%d mode=%s", startup ? 1 : 0, mode.c_str());

        if (onStandby)
            onStandby(true, screenshotMode);

        if (workspaceMode) {
            beginPreDecode();
            return true;
        }

        // If desktop is already clear (e.g. startup before bars, or no bars), proceed immediately.
        if (!isDesktopClear || isDesktopClear()) {
            if (screenshotMode)
                startGrimCaptures();
            else
                beginPreDecode();
        }
        return true;
    }

    void beginUnlockExit() {
        if (state != State::Locked || !lockObj)
            return;
        state = State::Exiting;
        exitFailsafeAt = micros() + kExitFailsafeUs;
        view.unlockedIcon = true;
        view.inputMode = true;
        clearActionState();
        trace("lock_exit_begin", "outputs=%zu", surfaces.size());
        if (surfaces.empty()) {
            unlockNow();
            return;
        }
        for (auto &surface : surfaces)
            surface->startUnlockSequence();
    }

    void unlockNow() {
        if ((state != State::Locked && state != State::Exiting) || !lockObj)
            return;
        trace("lock_unlocked", "outputs=%zu", surfaces.size());
        ext_session_lock_v1_unlock_and_destroy(lockObj);
        lockObj = nullptr;
        finishToIdle();
        wl_display_flush(connection.display());
    }

    void cancelAuth() {
        if (authFd >= 0) {
            close(authFd);
            authFd = -1;
        }
        if (authPid > 0) {
            int status = 0;
            kill(authPid, SIGKILL);
            waitpid(authPid, &status, 0);
            authPid = -1;
        }
        authOut.clear();
        authRunning = false;
    }

    void authFailed(const char *event, int status, int pamRc) {
        if (event)
            trace(event, "status=%d pam_rc=%d", status, pamRc);
        authRunning = false;
        // QuickShell LockSurface.qml: refusal is visual (red entry flash + shake) and immediately re-enters inputMode.
        ++view.failureSerial;
        view.inputMode = true;
        focusedAction = -1;
        syncView();
    }

    void startAuth(const string &password) {
        if (authRunning || state != State::Locked)
            return;
        const string helper = helperPath();
        if (helper.empty()) {
            trace("lock_auth_failed", "reason=helper_missing");
            authFailed(nullptr, -1, 0);
            return;
        }
        int inPipe[2] = {-1, -1}, outPipe[2] = {-1, -1};
        if (pipe2(inPipe, O_CLOEXEC) != 0) {
            trace("lock_auth_failed", "reason=pipe");
            authFailed(nullptr, -1, 0);
            return;
        }
        if (pipe2(outPipe, O_CLOEXEC) != 0) {
            close(inPipe[0]);
            close(inPipe[1]);
            trace("lock_auth_failed", "reason=pipe");
            authFailed(nullptr, -1, 0);
            return;
        }
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, inPipe[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&fa, outPipe[1], STDOUT_FILENO);
        char *argv[] = {const_cast<char *>(helper.c_str()), nullptr};
        pid_t pid = -1;
        const int spawnRc = posix_spawn(&pid, helper.c_str(), &fa, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        close(inPipe[0]);
        close(outPipe[1]);
        if (spawnRc != 0) {
            close(inPipe[1]);
            close(outPipe[0]);
            trace("lock_auth_failed", "reason=spawn");
            authFailed(nullptr, -1, 0);
            return;
        }
        sigset_t pipeMask{}, previousMask{};
        sigemptyset(&pipeMask);
        sigaddset(&pipeMask, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &pipeMask, &previousMask);
        const uint8_t version = pam_helper::kProtocolVersion;
        const uint32_t len = static_cast<uint32_t>(password.size());
        const bool wrote = pam_helper::writeAll(inPipe[1], &version, sizeof(version)) &&
                           pam_helper::writeAll(inPipe[1], &len, sizeof(len)) &&
                           (len == 0 || pam_helper::writeAll(inPipe[1], password.data(), len));
        pthread_sigmask(SIG_SETMASK, &previousMask, nullptr);
        close(inPipe[1]);

        const int flags = fcntl(outPipe[0], F_GETFL, 0);
        if (flags >= 0)
            fcntl(outPipe[0], F_SETFL, flags | O_NONBLOCK);
        authFd = outPipe[0];
        authPid = pid;
        authOut.clear();
        authDeadline = micros() + kAuthTimeoutUs;
        authRunning = true;
        trace("lock_auth_start", "wrote=%d", wrote ? 1 : 0);
        syncView();
    }

    void finishAuth() {
        uint8_t version = 0;
        uint8_t status = 0;
        int32_t pamRc = 0;
        memcpy(&version, authOut.data(), 1);
        memcpy(&status, authOut.data() + 1, 1);
        memcpy(&pamRc, authOut.data() + 2, 4);
        if (authFd >= 0) {
            close(authFd);
            authFd = -1;
        }
        if (authPid > 0) {
            int exitStatus = 0;
            if (waitpid(authPid, &exitStatus, WNOHANG) == 0)
                zombies.push_back(authPid);
            authPid = -1;
        }
        authOut.clear();
        if (version != pam_helper::kProtocolVersion) {
            authFailed("lock_auth_failed", -2, 0);
            return;
        }
        if (status == static_cast<uint8_t>(pam_helper::Status::Success)) {
            authRunning = false;
            beginUnlockExit();
            return;
        }
        authFailed("lock_auth_failed", int(status), pamRc);
    }

    void drainAuth() {
        if (authFd < 0)
            return;
        char buffer[64];
        bool eof = false;
        while (true) {
            const ssize_t n = read(authFd, buffer, sizeof(buffer));
            if (n > 0) {
                authOut.append(buffer, size_t(n));
                if (authOut.size() >= 6)
                    break;
                continue;
            }
            if (n == 0) {
                eof = true;
                break;
            }
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            eof = true;
            break;
        }
        if (authOut.size() >= 6) {
            finishAuth();
        } else if (eof) {
            if (authFd >= 0) {
                close(authFd);
                authFd = -1;
            }
            if (authPid > 0) {
                int exitStatus = 0;
                waitpid(authPid, &exitStatus, 0);
                authPid = -1;
            }
            trace("lock_auth_failed", "reason=protocol");
            authFailed(nullptr, -1, 0);
        }
    }

    void tick() {
        reapZombies();
        const long long now = micros();

        // Optional AFLOAT_LOCK_SELFTEST=1 startup trigger.
        if (selfTestArmed && state == State::Idle && !connection.outputs().empty() &&
            enabled && connection.extension<SessionLockExtension>().manager != nullptr) {
            selfTestArmed = false;
            selfTestActive = true;
            if (!request(false))
                selfTestActive = false;
        }
        if (selfTestActive && selfTestDeadline > 0 && now >= selfTestDeadline) {
            trace("lock_selftest_release");
            selfTestActive = false;
            selfTestDeadline = 0;
            if (state == State::Locked || state == State::Exiting)
                unlockNow();
            else if (state == State::Preparing)
                unlockIpc();
            return;
        }

        // Preparation pipeline: Standdown -> Capturing -> Decoding -> commitLock().
        if (state == State::Preparing && !lockObj) {
            if (prepPhase == PrepPhase::Standdown) {
                if (!isDesktopClear || isDesktopClear() || now >= standdownDeadline || now >= prepareDeadline) {
                    if (screenshotMode)
                        startGrimCaptures();
                    else
                        beginPreDecode();
                }
            } else if (prepPhase == PrepPhase::Capturing) {
                bool allDone = true;
                for (auto &job : captures) {
                    if (job.done)
                        continue;
                    int st = 0;
                    const pid_t r = waitpid(job.pid, &st, WNOHANG);
                    if (r == job.pid) {
                        job.done = true;
                        job.pid = -1;
                        job.ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && fs::is_regular_file(job.path);
                        if (job.ok)
                            capturedPaths[job.output] = job.path;
                        else
                            trace("lock_grim_failed", "output=%s", job.outputName.c_str());
                    } else if (r < 0) {
                        job.done = true;
                        job.pid = -1;
                    } else {
                        allDone = false;
                    }
                }
                if (allDone || now >= captureDeadline || now >= prepareDeadline) {
                    if (!allDone)
                        trace("lock_grim_timeout");
                    abortCaptures();
                    beginPreDecode();
                }
            } else if (prepPhase == PrepPhase::Decoding) {
                const bool allReady = ranges::all_of(preDecodes, [](const auto &s) { return !s || s->done; });
                if (allReady || now >= prepareDeadline)
                    finishDecodingStage();
            } else if (prepPhase == PrepPhase::WorkspaceOverlayConfigure) {
                const bool allConf =
                    !overlaySurfaces.empty() &&
                    ranges::all_of(overlaySurfaces, [](const auto &s) { return s->isConfigured(); });
                if (allConf || now >= overlayConfigureDeadline) {
                    pushWorkspacesOnce();
                    seamlessEntryStart = now;
                    for (auto &o : overlaySurfaces)
                        o->startSeamlessEntry(seamlessEntryStart);
                    prepPhase = PrepPhase::WorkspaceOverlaySweep;
                    trace("lock_workspace_sweep_start", "outputs=%zu", overlaySurfaces.size());
                }
            } else if (prepPhase == PrepPhase::WorkspaceOverlaySweep) {
                for (auto &o : overlaySurfaces)
                    if (o->isAnimating())
                        o->requestUpdate();
                if (now - seamlessEntryStart >= kWorkspaceCommitAtUs)
                    commitLock();
            }
        }

        if (actions && actions->serial() != seenActionSerial) {
            seenActionSerial = actions->serial();
            actionError = actions->errorText();
            actionResult = actions->resultText();
            if (pendingAction >= 0 && !actions->running())
                pendingAction = -1;
            syncView();
        }

        if (authRunning && authFd >= 0 && now >= authDeadline) {
            kill(authPid > 0 ? authPid : -1, SIGKILL);
            if (authFd >= 0) {
                close(authFd);
                authFd = -1;
            }
            if (authPid > 0) {
                int status = 0;
                waitpid(authPid, &status, 0);
                authPid = -1;
            }
            authOut.clear();
            authRunning = false;
            trace("lock_auth_timeout");
            authFailed(nullptr, -1, 0);
        }

        // Exit completion barrier: in workspaceMode, hand off to transparent
        // LAYER_OVERLAY exit curtain once content has fallen off, then release
        // the session lock + restore Niri workspaces + sweep wave off-screen.
        if (state == State::Exiting) {
            if (workspaceMode && !view.reducedMotion && !surfaces.empty() &&
                ranges::all_of(surfaces, [](const auto &s) { return s->waitingOverlayExit(); })) {
                if (overlaySurfaces.empty()) {
                    mountWorkspaceExitOverlay();
                    if (overlaySurfaces.empty()) {
                        unlockNow();
                        return;
                    }
                }
                const bool allCommitted =
                    ranges::all_of(overlaySurfaces, [](const auto &o) { return o->committedFrame(); });
                if (allCommitted || now >= overlayExitHoldDeadline) {
                    trace("lock_unlocked", "mode=workspace outputs=%zu", overlaySurfaces.size());
                    ext_session_lock_v1_unlock_and_destroy(lockObj);
                    lockObj = nullptr;
                    surfaces.clear();
                    lockedEvent = false;
                    exitFailsafeAt = 0;
                    for (auto &o : overlaySurfaces)
                        o->startOverlayExitWave();
                    state = State::OverlayExiting;
                    // Delay workspace restore until the descending 4-band wave clears the
                    // top edge (~320ms), and hold bar return until the workspace switch has
                    // settled (~280ms after restore) so the bar unfolds after windows arrive.
                    overlayRestoreAt = now + kWorkspaceRestoreDelayUs;
                    overlayBarReturnAt = overlayRestoreAt + kBarReturnAfterRestoreUs;
                    overlayStandbyHeld = true;
                    overlayExitFailsafeAt = now + kOverlayExitFailsafeUs;
                    wl_display_flush(connection.display());
                    return;
                }
            } else {
                const bool allReady =
                    !surfaces.empty() && ranges::all_of(surfaces, [](const auto &s) { return s->releaseReady(); });
                if (allReady || (exitFailsafeAt > 0 && now >= exitFailsafeAt)) {
                    if (!allReady)
                        trace("lock_exit_failsafe");
                    unlockNow();
                    return;
                }
            }
        }

        if (state == State::OverlayExiting) {
            if (overlayRestoreAt > 0 && now >= overlayRestoreAt) {
                overlayRestoreAt = 0;
                restoreWorkspacesOnce();
            }
            if (overlayBarReturnAt > 0 && now >= overlayBarReturnAt) {
                overlayBarReturnAt = 0;
                if (overlayStandbyHeld) {
                    overlayStandbyHeld = false;
                    if (onStandby)
                        onStandby(false, false);
                }
            }
            for (auto &o : overlaySurfaces)
                if (o->isAnimating())
                    o->requestUpdate();
            const bool waveDone =
                overlaySurfaces.empty() ||
                ranges::all_of(overlaySurfaces, [](const auto &o) { return o->releaseReady(); });
            if (waveDone && !overlaySurfaces.empty())
                overlaySurfaces.clear();
            const bool barReturned = !overlayStandbyHeld;
            if ((waveDone && barReturned) || (overlayExitFailsafeAt > 0 && now >= overlayExitFailsafeAt)) {
                trace("lock_overlay_exit_done");
                finishToIdle();
                return;
            }
        }

        if (state == State::Preparing || state == State::Locked || state == State::Exiting) {
            if (nextClock == 0 || now >= nextClock) {
                nextClock = now + 1'000'000;
                if (lockObj || !overlaySurfaces.empty())
                    refreshClock(false);
            }
            for (auto &surface : surfaces) {
                if (surface->isAnimating())
                    surface->requestUpdate();
            }
            for (auto &o : overlaySurfaces) {
                if (o->isAnimating())
                    o->requestUpdate();
            }
        }
    }

    void activateAction(int index) {
        if (state != State::Locked || index < 0 || index >= int(kActionIds.size()) || !actions)
            return;
        const string id = kActionIds[size_t(index)];
        if (actions->running() || !actions->available(id)) {
            trace("lock_action_refused", "action=%s reason=%s", id.c_str(),
                  actions->running() ? "running" : "unavailable");
            return;
        }
        // QuickShell LockActionButton.qml: ClickFlash plays on every interactive activation.
        ++view.actionFlashSerial[size_t(index)];
        if (pendingAction == index) {
            pendingAction = -1;
            actionError.clear();
            actionResult.clear();
            const bool started = actions->execute(id);
            trace("lock_action_run", "action=%s ok=%d", id.c_str(), started ? 1 : 0);
            if (!started) {
                actionError = "会话操作失败";
                actionResult.clear();
            }
            syncView();
            return;
        }
        if (pendingAction >= 0) {
            trace("lock_action_refused", "action=%s reason=pending", id.c_str());
            syncView();
            return;
        }
        pendingAction = index;
        actionError.clear();
        actionResult.clear();
        trace("lock_action_arm", "action=%s", id.c_str());
        syncView();
    }

    void cancelAction() {
        if (pendingAction < 0)
            return;
        pendingAction = -1;
        actionError.clear();
        actionResult.clear();
        trace("lock_action_cancel");
        syncView();
    }

    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (state != State::Locked) {
            if (hoverAction != -1 || pressedAction != -1 || pressedControl) {
                hoverAction = pressedAction = -1;
                pressedControl = false;
                syncView();
            }
            return;
        }
        LockSurface *target = nullptr;
        for (auto &surface : surfaces)
            if (surface->wlSurface() == e.surface) {
                target = surface.get();
                break;
            }
        if (!target)
            return;
        if (e.type == P::Leave) {
            if (hoverAction != -1 || pressedAction != -1 || pressedControl) {
                hoverAction = pressedAction = -1;
                pressedControl = false;
                syncView();
            }
            return;
        }
        const int hit = target->actionAt(float(e.sx), float(e.sy));
        const bool onControl = target->hitControl(float(e.sx), float(e.sy));
        if (e.type == P::Enter || e.type == P::Motion) {
            if (e.type == P::Enter) {
                pressedAction = -1;
                pressedControl = false;
            }
            if (hit != hoverAction) {
                hoverAction = hit;
                syncView();
            }
        } else if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                pressedAction = hit;
                pressedControl = (!view.inputMode && onControl);
                if (hit != hoverAction)
                    hoverAction = hit;
                syncView();
            } else {
                const bool activateBtn = hit >= 0 && hit == pressedAction;
                const bool activateCtrl = pressedControl && !view.inputMode && onControl;
                pressedAction = -1;
                pressedControl = false;
                if (hit != hoverAction)
                    hoverAction = hit;
                if (activateBtn) {
                    activateAction(hit);
                } else if (activateCtrl) {
                    view.inputMode = true;
                    focusedAction = -1;
                    syncView();
                } else {
                    syncView();
                }
            }
        }
    }

    void keyboard(const KeyboardEvent &e) {
        if (state != State::Locked || !e.pressed || e.preedit)
            return;
        const bool ctrlAltSuper = (e.modifiers & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) != 0;

        if ((e.sym == XKB_KEY_Tab || e.sym == XKB_KEY_ISO_Left_Tab) && !ctrlAltSuper) {
            const bool back = e.sym == XKB_KEY_ISO_Left_Tab || (e.modifiers & KeyMod::Shift) != 0;
            array<int, 4> order{};
            size_t count = 0;
            order[count++] = -1;
            if (actions) {
                for (int i = 0; i < int(kActionIds.size()); ++i)
                    if (actions->available(kActionIds[size_t(i)]) && !actions->running())
                        order[count++] = i;
            }
            size_t pos = 0;
            for (size_t i = 0; i < count; ++i)
                if (order[i] == focusedAction) {
                    pos = i;
                    break;
                }
            pos = back ? (pos + count - 1) % count : (pos + 1) % count;
            if (order[pos] != focusedAction) {
                focusedAction = order[pos];
                syncView();
            }
            return;
        }

        if (focusedAction >= 0) {
            if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter ||
                ((e.sym == XKB_KEY_space || e.utf32 == 0x20) && !ctrlAltSuper)) {
                activateAction(focusedAction);
                return;
            }
            if (e.sym == XKB_KEY_Escape) {
                if (pendingAction >= 0)
                    cancelAction();
                else {
                    focusedAction = -1;
                    syncView();
                }
                return;
            }
            // Forward any other key directly to auth prompt and return keyboard focus.
            focusedAction = -1;
        }

        if (e.sym == XKB_KEY_Escape) {
            if (pendingAction >= 0) {
                cancelAction();
                return;
            }
            if (authRunning) {
                cancelAuth();
                input.clear();
                view.inputMode = false;
                trace("lock_input_clear", "reason=cancel");
                syncView();
                return;
            }
            if (view.inputMode || !input.empty()) {
                input.clear();
                view.inputMode = false;
                trace("lock_input_clear", "reason=escape");
                syncView();
            }
            return;
        }

        if (e.sym == XKB_KEY_BackSpace) {
            view.inputMode = true;
            if (!authRunning && !input.empty())
                input.pop_back();
            syncView();
            return;
        }

        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
            view.inputMode = true;
            if (authRunning) {
                syncView();
                return;
            }
            if (input.empty()) {
                syncView();
                return;
            }
            const string password = formatUtf8(input);
            input.clear();
            startAuth(password);
            return;
        }

        if (ctrlAltSuper)
            return;
        if (e.utf32 >= 0x20 && e.utf32 != 0x7f && e.utf32 <= 0x10ffff) {
            view.inputMode = true;
            if (!authRunning && input.size() < kMaxInputChars)
                input.push_back(char32_t(e.utf32));
            syncView();
        }
    }

    bool unlockIpc() {
        if (state == State::Locked) {
            if (authRunning) {
                trace("lock_unlock_refused", "reason=auth_in_progress");
                return false;
            }
            input.clear();
            view.inputMode = false;
            focusedAction = -1;
            trace("lock_input_clear", "reason=unlock_ipc");
            syncView();
            return true;
        }
        if (state == State::Exiting) {
            trace("lock_unlock_refused", "reason=exiting");
            return false;
        }
        if (state == State::Preparing) {
            const bool committed =
                lockObj && ranges::any_of(surfaces, [](const unique_ptr<LockSurface> &s) { return s->committedFrame(); });
            if (committed) {
                input.clear();
                view.inputMode = false;
                trace("lock_unlock_refused", "reason=committed");
                syncView();
                return false;
            }
            trace("lock_finished", "state=preparing locked_event=0");
            if (lockObj) {
                ext_session_lock_v1_destroy(lockObj);
                lockObj = nullptr;
            }
            finishToIdle();
            return true;
        }
        return false;
    }
};

LockScreen::LockScreen(WaylandConnection &connection, RenderContext &renderer, bool enabled, SessionActions *actions)
    : impl(make_unique<Impl>(connection, renderer, enabled, actions)) {}
LockScreen::~LockScreen() = default;

void LockScreen::setStandbyHooks(function<void(bool, bool)> onStandby, function<bool()> isDesktopClear) {
    impl->onStandby = std::move(onStandby);
    impl->isDesktopClear = std::move(isDesktopClear);
}

void LockScreen::setWorkspaceHooks(function<bool()> available, function<void()> pushToEmpty,
                                   function<void()> restoreSaved) {
    impl->workspaceAvailable = std::move(available);
    impl->workspacePush = std::move(pushToEmpty);
    impl->workspaceRestore = std::move(restoreSaved);
}

bool LockScreen::available() const {
    return impl->enabled && impl->connection.extension<SessionLockExtension>().manager != nullptr;
}
bool LockScreen::active() const {
    return impl->state == Impl::State::Preparing || impl->state == Impl::State::Locked ||
           impl->state == Impl::State::Exiting;
}
bool LockScreen::holdsDesktop() const { return active() || impl->overlayStandbyHeld; }
bool LockScreen::photographsDesktop() const { return active() && impl->screenshotMode; }
bool LockScreen::locked() const {
    return impl->state == Impl::State::Locked || impl->state == Impl::State::Exiting;
}

void LockScreen::setBackdrop(const Backdrop &backdrop) {
    impl->backdrop = backdrop;
    // Note: an active lock keeps its frozen theme snapshot for the cycle,
    // matching LockSurface.qml's detached lockThemeSnapshot.
    if (impl->state == Impl::State::Idle)
        impl->freezeThemeSnapshot();
}

void LockScreen::notifyPlacementChanged() {
    if (impl->state == Impl::State::Idle)
        return;
    for (auto &surface : impl->surfaces)
        surface->syncPlacement(true);
    for (auto &surface : impl->overlaySurfaces)
        surface->syncPlacement(true);
}

void LockScreen::startup() {
    if (!impl->enabled)
        return;
    if (impl->selfTestArmed)
        return;
    const string key = sessionKey();
    if (key.empty()) {
        trace("lock_startup_skipped", "reason=no_key");
        return;
    }
    if (readMarker() == key) {
        trace("lock_startup_skipped", "reason=marker");
        return;
    }
    impl->startupSessionKey = key;
    if (!impl->request(true))
        trace("lock_startup_failed");
}

bool LockScreen::request(bool startup) { return impl->request(startup); }
bool LockScreen::unlockIpc() { return impl->unlockIpc(); }
void LockScreen::keyboard(const KeyboardEvent &event) { impl->keyboard(event); }
void LockScreen::pointer(const PointerEvent &event) { impl->pointer(event); }
void LockScreen::tick() { impl->tick(); }

int LockScreen::timeoutMs() const {
    if (impl->selfTestArmed && impl->state == Impl::State::Idle)
        return 100;
    if (impl->state == Impl::State::Idle)
        return -1;
    int best = -1;
    auto consider = [&](int ms) {
        if (ms >= 0 && (best < 0 || ms < best))
            best = ms;
    };
    const long long now = micros();
    if (impl->state == Impl::State::Preparing && !impl->lockObj) {
        consider(16);
    }
    if (impl->state == Impl::State::OverlayExiting) {
        consider(16);
    }
    if (impl->selfTestActive && impl->selfTestDeadline > 0) {
        consider(int(clamp<long long>((impl->selfTestDeadline - now + 999) / 1000, 0, 1000)));
    }
    if (impl->state == Impl::State::Exiting && impl->exitFailsafeAt > 0) {
        consider(int(clamp<long long>((impl->exitFailsafeAt - now + 999) / 1000, 0, 1000)));
    }
    if (impl->nextClock == 0) {
        consider(0);
    } else {
        consider(int(clamp<long long>((impl->nextClock - now + 999) / 1000, 0, 1000)));
    }
    for (const auto &surface : impl->surfaces)
        consider(surface->nextTimerMs());
    for (const auto &surface : impl->overlaySurfaces)
        consider(surface->nextTimerMs());
    return best;
}

int LockScreen::authFd() const { return impl->authFd; }
void LockScreen::drainAuth() { impl->drainAuth(); }
void LockScreen::syncOutputs() { impl->syncOutputs(); }
