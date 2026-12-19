#include "lock.h"
#include "pam_helper.h"
#include "session_actions.h"
#include "core/input/key_modifiers.h"
#include "render/render_context.h"
#include "style.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ext-session-lock-client-protocol.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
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
constexpr array<const char *, 3> kActionIds{"suspend", "shutdown", "logout"};
constexpr array<const char *, 3> kActionGlyphs{"suspend.svg", "power.svg", "logout.svg"};
constexpr float kActionWidth = 68.f, kActionHeight = 48.f, kActionGap = 10.f, kActionRight = 28.f;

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

struct LockView {
    bool light = false;
    Color floor = rgbHex(0x131217);
    Color accent = rgbHex(0xb9a8ff);
    string wallpaper;
    string time = "--:--";
    string date = "----.--.--";
    bool inputMode = false;
    size_t inputCount = 0;
    bool authRunning = false;
    string status;
    bool statusError = false;
    array<bool, 3> actionAvailable{false, false, false};
    bool actionRunning = false;
    int focusedAction = -1;
    int hoverAction = -1;
    int pressedAction = -1;
    int pendingAction = -1;
    string actionStatus;
    bool actionError = false;
};

class LockSurface final : public Surface {
    ext_session_lock_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    string outputName;
    RenderContext &renderer;
    LockView &view;
    Node root;
    Box *floor = nullptr;
    Image *wallpaper = nullptr;
    Box *scrim = nullptr;
    Label *clockTime = nullptr;
    Label *clockDate = nullptr;
    Box *control = nullptr;
    Image *icon = nullptr;
    array<Box *, kMaskCells> cells{};
    Box *caret = nullptr;
    Label *status = nullptr;
    array<Box *, 3> actionBoxes{};
    array<Image *, 3> actionIcons{};
    Label *actionStatus = nullptr;
    float actionX = 0, actionY = 0;
    bool actionIconsLoaded = false;
    string actionStatusText;
    bool layoutDirty = true;
    bool frameCommitted = false;
    string imagePath;
    int imageSize = 0;
    string iconTheme;
    string statusText;
    string timeText;
    string dateText;

    static void handleConfigure(void *data, ext_session_lock_surface_v1 *surface, uint32_t serial, uint32_t width,
                                uint32_t height) {
        auto *self = static_cast<LockSurface *>(data);
        ext_session_lock_surface_v1_ack_configure(surface, serial);
        self->onConfigure(width, height);
        self->layoutDirty = true;
        self->requestUpdate();
        self->requestRedraw();
    }

    void layout(Renderer &r) {
        const float w = float(width()), h = float(height());
        if (w <= 0 || h <= 0)
            return;
        lazer::place(root, 0, 0, w, h);
        lazer::place(*floor, 0, 0, w, h);
        floor->setFill(view.floor);
        lazer::place(*scrim, 0, 0, w, h);
        scrim->setFill(view.light ? rgba(0, 0, 0, 0.10f) : rgba(0, 0, 0, 0.34f));

        const bool hasWallpaper = !view.wallpaper.empty();
        wallpaper->setVisible(hasWallpaper);
        if (hasWallpaper) {
            lazer::place(*wallpaper, 0, 0, w, h);
            const int target = int(max(w, h));
            if (imagePath != view.wallpaper || imageSize != target) {
                imagePath = view.wallpaper;
                imageSize = target;
                wallpaper->setSourceFile(r, imagePath, {.targetSize = target});
            }
        } else {
            imagePath.clear();
            imageSize = 0;
        }

        const Color clockColor = view.light ? rgbHex(0x1b1a1f) : rgbHex(0xffffff);
        if (timeText != view.time) {
            timeText = view.time;
            clockTime->setText(view.time);
        }
        if (dateText != view.date) {
            dateText = view.date;
            clockDate->setText(view.date);
        }
        clockTime->setColor(fixedColorSpec(clockColor));
        clockDate->setColor(fixedColorSpec(clockColor));
        clockTime->measure(r);
        clockDate->measure(r);
        const float gap = roundf(72.f * 0.33f);
        const float total = clockTime->height() + gap + clockDate->height();
        const float top = roundf(h * 0.5f - total * 0.5f);
        lazer::place(*clockTime, roundf((w - clockTime->width()) * 0.5f), top, clockTime->width(), clockTime->height());
        lazer::place(*clockDate, roundf((w - clockDate->width()) * 0.5f), top + clockTime->height() + gap,
              clockDate->width(), clockDate->height());

        const Color textColor = view.light ? rgbHex(0x1b1a1f) : rgbHex(0xffffff);
        const Color controlFill = view.light ? hex("#FFFFFFF0") : hex("#221F2BE0");
        const Color controlBorder = view.light ? hex("#00000026") : hex("#FFFFFF2E");
        const Color iconColor = view.light ? rgbHex(0x5B4BD6) : rgbHex(0xD6CCFF);
        const float cw = view.inputMode ? min(360.f, max(120.f, w - 48.f)) : 68.f;
        const float ch = 48.f;
        const float cx = roundf((w - cw) * 0.5f);
        const float cy = h - 56.f - ch;
        lazer::place(*control, cx, cy, cw, ch);
        control->setFill(controlFill);
        control->setBorder(controlBorder, 1.f);
        control->setRadius(16.f);

        const float iconSize = 22.f;
        lazer::place(*icon, roundf(cx + (view.inputMode ? 16.f : (cw - iconSize) * 0.5f)), roundf(cy + (ch - iconSize) * 0.5f),
              iconSize, iconSize);
        if (iconTheme != (view.light ? "light" : "dark")) {
            iconTheme = view.light ? "light" : "dark";
            icon->setForegroundTint(fixedColorSpec(iconColor));
            icon->setSourceFile(r, iconRoot() + "/lock.svg", {.targetSize = 22});
        }

        const float cellW = 9.f, cellH = 18.f, cellGap = 0.f;
        const float cellsLeft = cx + 56.f;
        const float cellsY = roundf(cy + (ch - cellH) * 0.5f);
        for (size_t i = 0; i < kMaskCells; ++i) {
            Box *cell = cells[i];
            const bool fits = view.inputMode && cellsLeft + float(i) * cellW + cellW <= cx + cw - 8.f;
            cell->setVisible(fits);
            if (!fits)
                continue;
            lazer::place(*cell, cellsLeft + float(i) * cellW + cellGap, cellsY, cellW, cellH);
            cell->setRadius(4.5f);
            Color filled = textColor;
            filled.a = i < view.inputCount ? 1.f : 0.20f;
            cell->setFill(filled);
        }
        const bool caretVisible = view.inputMode && !view.authRunning && view.inputCount < kMaskCells &&
                                  cellsLeft + float(view.inputCount) * cellW + 2.f <= cx + cw - 8.f;
        caret->setVisible(caretVisible);
        if (caretVisible)
            lazer::place(*caret, cellsLeft + float(view.inputCount) * cellW, cellsY, 2.f, cellH);
        caret->setFill(textColor);

        const bool hasStatus = !view.status.empty();
        status->setVisible(hasStatus);
        if (hasStatus) {
            if (statusText != view.status) {
                statusText = view.status;
                status->setText(view.status);
            }
            status->setColor(fixedColorSpec(view.statusError ? (view.light ? rgbHex(0xC62828) : rgbHex(0xFF8A8A))
                                                             : (view.light ? rgbHex(0x5F5A66) : rgbHex(0xD6D2DC))));
            status->measure(r);
            lazer::place(*status, roundf((w - status->width()) * 0.5f), roundf(cy - 28.f), status->width(), status->height());
        }

        const float rowW = 3.f * kActionWidth + 2.f * kActionGap;
        actionX = w - kActionRight - rowW;
        actionY = cy;
        const Color pink = rgbHex(0xFF66AA);
        for (int i = 0; i < 3; ++i) {
            const float bx = actionX + float(i) * (kActionWidth + kActionGap);
            const bool interactive = view.actionAvailable[size_t(i)] && !view.actionRunning;
            const bool armed = view.pendingAction == i;
            const bool focused = view.focusedAction == i;
            const bool hovered = view.hoverAction == i;
            Box *button = actionBoxes[size_t(i)];
            lazer::place(*button, bx, actionY, kActionWidth, kActionHeight);
            button->setFill(armed ? (view.light ? hex("#FF66AA33") : hex("#FF66AA2E"))
                                  : (hovered || focused) ? (view.light ? hex("#E9E5F5") : hex("#2E2A3C"))
                                                         : controlFill);
            button->setBorder(armed ? pink : focused ? textColor : controlBorder, focused ? 2.f : 1.f);
            button->setRadius(16.f);
            button->setOpacity(interactive ? 1.f : 0.45f);

            Image *glyph = actionIcons[size_t(i)];
            if (!actionIconsLoaded)
                glyph->setSourceFile(r, iconRoot() + "/" + kActionGlyphs[size_t(i)], {.targetSize = 22});
            lazer::place(*glyph, roundf(bx + (kActionWidth - 22.f) * 0.5f),
                         roundf(actionY + (kActionHeight - 22.f) * 0.5f), 22.f, 22.f);
            glyph->setForegroundTint(fixedColorSpec(armed ? pink : (hovered || focused) ? textColor : iconColor));
            glyph->setOpacity(interactive ? 1.f : 0.45f);
        }
        actionIconsLoaded = true;
        const bool hasActionStatus = !view.actionStatus.empty();
        actionStatus->setVisible(hasActionStatus);
        if (hasActionStatus) {
            if (actionStatusText != view.actionStatus) {
                actionStatusText = view.actionStatus;
                actionStatus->setText(view.actionStatus);
            }
            actionStatus->setColor(fixedColorSpec(view.actionError ? (view.light ? rgbHex(0xC62828) : rgbHex(0xFF8A8A))
                                                                  : (view.light ? rgbHex(0x5F5A66) : rgbHex(0xD6D2DC))));
            actionStatus->measure(r);
            lazer::place(*actionStatus, roundf(actionX + rowW - actionStatus->width()),
                         roundf(actionY - 8.f - actionStatus->height()), actionStatus->width(), actionStatus->height());
        }
        static bool traced = false;
        if (!traced) {
            traced = true;
            trace("lock_layout", "w=%.0f h=%.0f time=%.0fx%.0f cw=%.0f cy=%.0f wp=%d",
                  w, h, clockTime->width(), clockTime->height(), cw, cy, hasWallpaper ? 1 : 0);
        }
    }

  public:
    LockSurface(WaylandConnection &connection, RenderContext &renderContext, LockView &sharedView)
        : Surface(connection), renderer(renderContext), view(sharedView) {
        setDebugName("afloat-native-lock");
        setRenderContext(&renderer);
        setHoldFirstFrameForPendingContent(false);
        setOpaque(true);
        floor = lazer::box(root, view.floor);
        wallpaper = lazer::child<Image>(root);
        wallpaper->setFit(ImageFit::Cover);
        wallpaper->setVisible(false);
        scrim = lazer::box(root, rgba(0, 0, 0, 0.34f));
        clockTime = lazer::label(root, view.time, 72.f, rgbHex(0xffffff), FontWeight::Heavy);
        clockTime->setFontFamily("monospace");
        clockTime->setShadow(rgba(0, 0, 0, 0.45f), 0.f, 2.f);
        clockDate = lazer::label(root, view.date, 36.f, rgbHex(0xffffff), FontWeight::Heavy);
        clockDate->setFontFamily("monospace");
        clockDate->setShadow(rgba(0, 0, 0, 0.45f), 0.f, 2.f);
        control = lazer::box(root, rgba(0, 0, 0, 0.5f), 16.f);
        icon = lazer::child<Image>(root);
        icon->setSize(22.f, 22.f);
        for (auto &cell : cells) {
            cell = lazer::box(root, rgba(1, 1, 1, 0.2f), 4.5f);
            cell->setVisible(false);
        }
        caret = lazer::box(root, rgbHex(0xffffff));
        status = lazer::label(root, "", 14.f, rgbHex(0xFF8A8A));
        status->setVisible(false);
        for (size_t i = 0; i < actionBoxes.size(); ++i) {
            actionBoxes[i] = lazer::box(root, rgba(0, 0, 0, 0.5f), 16.f);
            actionIcons[i] = lazer::child<Image>(root);
            actionIcons[i]->setSize(22.f, 22.f);
        }
        actionStatus = lazer::label(root, "", 11.f, rgbHex(0xD6D2DC));
        actionStatus->setVisible(false);
        setSceneRoot(&root);
        setPrepareFrameCallback([this](bool, bool) {
            if (layoutDirty) {
                layout(renderTarget().renderer());
                layoutDirty = false;
            }
        });
        setScaleChangedCallback([this](float) { applyView(); });
    }

    ~LockSurface() override {
        setSceneRoot(nullptr);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (role)
            ext_session_lock_surface_v1_destroy(role);
        role = nullptr;
    }

    bool initialize() override { return false; }
    bool initializeLock(ext_session_lock_v1 *lock, wl_output *target, string name) {
        output = target;
        outputName = std::move(name);
        if (!createWlSurface())
            return false;
        role = ext_session_lock_v1_get_lock_surface(lock, m_surface, output);
        if (!role)
            return false;
        static const ext_session_lock_surface_v1_listener listener{
            .configure = &LockSurface::handleConfigure,
        };
        ext_session_lock_surface_v1_add_listener(role, &listener, this);
        setRunning(true);
        return true;
    }

    void applyView() {
        layoutDirty = true;
        requestUpdate();
        requestRedraw();
    }

    void render() override {
        // Once a buffer reached the compositor the request may already be
        // locked there; it can no longer be cancelled with destroy().
        frameCommitted = true;
        Surface::render();
    }

    const string &name() const { return outputName; }
    wl_output *targetOutput() const { return output; }
    bool committedFrame() const { return frameCommitted; }
    int actionAt(float x, float y) const {
        if (y < actionY || y >= actionY + kActionHeight)
            return -1;
        for (int i = 0; i < 3; ++i) {
            const float bx = actionX + float(i) * (kActionWidth + kActionGap);
            if (x >= bx && x < bx + kActionWidth)
                return i;
        }
        return -1;
    }
};

} // namespace

struct LockScreen::Impl {
    enum class State { Idle, Preparing, Locked, Exiting };

    WaylandConnection &connection;
    RenderContext &renderer;
    bool enabled;
    State state = State::Idle;
    bool lockedEvent = false;
    bool startupFlag = false;
    string startupSessionKey;
    string errorText;
    string statusText;
    u32string input;
    Backdrop backdrop;
    LockView view;
    vector<unique_ptr<LockSurface>> surfaces;
    vector<pid_t> zombies;
    ext_session_lock_v1 *lockObj = nullptr;
    long long nextClock = 0;
    string clockText, dateText;
    int authFd = -1;
    pid_t authPid = -1;
    string authOut;
    long long authDeadline = 0;
    bool authRunning = false;
    SessionActions *actions = nullptr;
    int pendingAction = -1, focusedAction = -1, hoverAction = -1, pressedAction = -1;
    string actionError, actionResult;
    uint64_t seenActionSerial = 0;

    Impl(WaylandConnection &c, RenderContext &r, bool on, SessionActions *a)
        : connection(c), renderer(r), enabled(on), actions(a) {
        seenActionSerial = actions ? actions->serial() : 0;
    }

    ~Impl() {
        cancelAuth();
        surfaces.clear();
        // Never send unlock_and_destroy from teardown: a graceful exit while
        // locked must leave the compositor session locked. Dropping the proxy
        // lets the display disconnect; the compositor keeps the lock.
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
        }
        return "idle";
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

    void clearActionState() {
        pendingAction = focusedAction = hoverAction = pressedAction = -1;
        actionError.clear();
        actionResult.clear();
    }

    void syncView() {
        view.light = backdrop.light;
        view.floor = backdrop.floor;
        view.accent = backdrop.accent;
        view.wallpaper = backdrop.wallpaper;
        view.time = clockText.empty() ? view.time : clockText;
        view.date = dateText.empty() ? view.date : dateText;
        view.inputMode = !input.empty() || authRunning || !errorText.empty();
        view.inputCount = min(input.size(), kMaskCells);
        view.authRunning = authRunning;
        view.status = statusText;
        view.statusError = !errorText.empty();
        view.actionAvailable = {actions && actions->available(kActionIds[0]), actions && actions->available(kActionIds[1]),
                                actions && actions->available(kActionIds[2])};
        view.actionRunning = actions && actions->running();
        view.focusedAction = focusedAction;
        view.hoverAction = hoverAction;
        view.pressedAction = pressedAction;
        view.pendingAction = pendingAction;
        if (!actionError.empty()) {
            view.actionStatus = actionError;
            view.actionError = true;
        } else if (pendingAction >= 0) {
            view.actionStatus = "确认" + SessionActions::label(kActionIds[pendingAction]) + "？";
            view.actionError = false;
        } else {
            view.actionStatus = actionResult;
            view.actionError = false;
        }
        for (auto &surface : surfaces)
            surface->applyView();
    }

    void refreshClock(bool force) {
        const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
        g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(now);
        g_autofree auto time = g_date_time_format(dt, "%H:%M");
        g_autofree auto day = g_date_time_format(dt, "%Y.%m.%d");
        if (!force && clockText == (time ? time : "") && dateText == (day ? day : ""))
            return;
        clockText = time ? time : "";
        dateText = day ? day : "";
        syncView();
    }

    bool createSurfaceFor(const WaylandOutput &wo) {
        if (!wo.output || !lockObj)
            return false;
        for (auto &existing : surfaces)
            if (existing->targetOutput() == wo.output)
                return true;
        auto created = make_unique<LockSurface>(connection, renderer, view);
        if (!created->initializeLock(lockObj, wo.output, wo.connectorName)) {
            trace("lock_output_failed", "output=%s", wo.connectorName.c_str());
            return false;
        }
        trace("lock_output_added", "output=%s total=%zu", created->name().c_str(), surfaces.size() + 1);
        surfaces.push_back(std::move(created));
        return true;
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

    void onLocked() {
        if (state != State::Preparing)
            return;
        state = State::Locked;
        lockedEvent = true;
        trace("lock_locked", "startup=%d outputs=%zu", startupFlag ? 1 : 0, surfaces.size());
        if (startupFlag && !startupSessionKey.empty())
            writeMarker(startupSessionKey);
        startupFlag = false;
        nextClock = 0;
        tick();
    }

    void onFinished() {
        const bool hadLocked = lockedEvent;
        trace("lock_finished", "state=%s locked_event=%d", stateName(), hadLocked ? 1 : 0);
        surfaces.clear();
        if (lockObj) {
            if (hadLocked)
                ext_session_lock_v1_unlock_and_destroy(lockObj);
            else
                ext_session_lock_v1_destroy(lockObj);
            lockObj = nullptr;
        }
        state = State::Idle;
        lockedEvent = false;
        startupFlag = false;
        cancelAuth();
        input.clear();
        errorText.clear();
        statusText.clear();
        authRunning = false;
        clearActionState();
        syncView();
    }

    bool request(bool startup) {
        if (!enabled)
            return false;
        if (state != State::Idle || lockObj)
            return false;
        auto *manager = connection.extension<SessionLockExtension>().manager;
        if (!manager) {
            trace("lock_unavailable");
            return false;
        }
        lockObj = ext_session_lock_manager_v1_lock(manager);
        if (!lockObj)
            return false;
        static const ext_session_lock_v1_listener listener{
            .locked = [](void *data, ext_session_lock_v1 *) { static_cast<Impl *>(data)->onLocked(); },
            .finished = [](void *data, ext_session_lock_v1 *) { static_cast<Impl *>(data)->onFinished(); },
        };
        ext_session_lock_v1_add_listener(lockObj, &listener, this);
        state = State::Preparing;
        lockedEvent = false;
        startupFlag = startup;
        authRunning = false;
        input.clear();
        errorText.clear();
        statusText.clear();
        clearActionState();
        for (const auto &wo : connection.outputs())
            if (wo.output)
                createSurfaceFor(wo);
        trace("lock_request", "startup=%d outputs=%zu", startup ? 1 : 0, surfaces.size());
        syncView();
        return true;
    }

    void unlockNow() {
        if (state != State::Locked || !lockObj)
            return;
        trace("lock_unlocked", "outputs=%zu", surfaces.size());
        ext_session_lock_v1_unlock_and_destroy(lockObj);
        lockObj = nullptr;
        surfaces.clear();
        state = State::Idle;
        lockedEvent = false;
        startupFlag = false;
        authRunning = false;
        cancelAuth();
        input.clear();
        errorText.clear();
        statusText.clear();
        clearActionState();
        syncView();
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

    void authFailed(const string &message, const char *event, int status, int pamRc) {
        if (event)
            trace(event, "status=%d pam_rc=%d", status, pamRc);
        authRunning = false;
        errorText = message;
        statusText = message;
        syncView();
    }

    void startAuth(const string &password) {
        if (authRunning || state != State::Locked)
            return;
        errorText.clear();
        statusText.clear();
        const string helper = helperPath();
        if (helper.empty()) {
            trace("lock_auth_failed", "reason=helper_missing");
            authFailed("认证服务不可用", nullptr, -1, 0);
            return;
        }
        int inPipe[2] = {-1, -1}, outPipe[2] = {-1, -1};
        if (pipe2(inPipe, O_CLOEXEC) != 0) {
            trace("lock_auth_failed", "reason=pipe");
            authFailed("认证服务不可用", nullptr, -1, 0);
            return;
        }
        if (pipe2(outPipe, O_CLOEXEC) != 0) {
            close(inPipe[0]);
            close(inPipe[1]);
            trace("lock_auth_failed", "reason=pipe");
            authFailed("认证服务不可用", nullptr, -1, 0);
            return;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, inPipe[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);
        char *argv[] = {const_cast<char *>(helper.c_str()), nullptr};
        pid_t pid = -1;
        const int spawnRc = posix_spawn(&pid, helper.c_str(), &actions, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
        close(inPipe[0]);
        close(outPipe[1]);
        if (spawnRc != 0) {
            close(inPipe[1]);
            close(outPipe[0]);
            trace("lock_auth_failed", "reason=spawn");
            authFailed("认证服务不可用", nullptr, -1, 0);
            return;
        }
        // Write the protocol frame with SIGPIPE blocked: a helper that exits
        // early (version mismatch) must not kill the shell.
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
        statusText = "验证中…";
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
            authFailed("认证服务不可用", "lock_auth_failed", -2, 0);
            return;
        }
        if (status == static_cast<uint8_t>(pam_helper::Status::Success)) {
            authRunning = false;
            unlockNow();
            return;
        }
        trace("lock_auth_failed", "status=%d pam_rc=%d", int(status), pamRc);
        authRunning = false;
        errorText = "认证失败，请重试";
        statusText = errorText;
        syncView();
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
            authFailed("认证服务不可用", nullptr, -1, 0);
        }
    }

    void tick() {
        reapZombies();
        if (actions && actions->serial() != seenActionSerial) {
            seenActionSerial = actions->serial();
            actionError = actions->errorText();
            actionResult = actions->resultText();
            if (pendingAction >= 0 && !actions->running())
                pendingAction = -1;
            syncView();
        }
        if (authRunning && authFd >= 0 && micros() >= authDeadline) {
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
            errorText = "认证超时，请重试";
            statusText = errorText;
            syncView();
        }
        if (state == State::Preparing || state == State::Locked) {
            const long long now = micros();
            if (nextClock == 0 || now >= nextClock) {
                nextClock = now + 1'000'000;
                const bool force = clockText.empty();
                if (state == State::Locked || force)
                    refreshClock(force);
            }
        }
    }

    void activateAction(int index) {
        if (state != State::Locked || index < 0 || index >= int(kActionIds.size()) || !actions)
            return;
        const string id = kActionIds[size_t(index)];
        if (actions->running() || !actions->available(id)) {
            trace("lock_action_refused", "action=%s reason=%s", id.c_str(), actions->running() ? "running" : "unavailable");
            return;
        }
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
            if (hoverAction != -1 || pressedAction != -1) {
                hoverAction = pressedAction = -1;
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
            if (hoverAction != -1 || pressedAction != -1) {
                hoverAction = pressedAction = -1;
                syncView();
            }
            return;
        }
        const int hit = target->actionAt(float(e.sx), float(e.sy));
        if (e.type == P::Enter || e.type == P::Motion) {
            if (e.type == P::Enter)
                pressedAction = -1;
            if (hit != hoverAction) {
                hoverAction = hit;
                syncView();
            }
        } else if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                pressedAction = hit;
                if (hit != hoverAction) {
                    hoverAction = hit;
                }
                syncView();
            } else {
                const bool activate = hit >= 0 && hit == pressedAction;
                pressedAction = -1;
                if (hit != hoverAction)
                    hoverAction = hit;
                if (activate)
                    activateAction(hit);
                else
                    syncView();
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
        }
        if (e.sym == XKB_KEY_BackSpace) {
            if (authRunning)
                return;
            if (!input.empty()) {
                input.pop_back();
                errorText.clear();
                statusText.clear();
                syncView();
            }
            return;
        }
        if (e.sym == XKB_KEY_Escape) {
            if (authRunning) {
                cancelAuth();
                errorText.clear();
                statusText.clear();
                trace("lock_input_clear", "reason=cancel");
                syncView();
                return;
            }
            if (pendingAction >= 0) {
                cancelAction();
                return;
            }
            if (!input.empty() || !errorText.empty() || !statusText.empty()) {
                input.clear();
                errorText.clear();
                statusText.clear();
                trace("lock_input_clear", "reason=escape");
                syncView();
            }
            return;
        }
        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
            if (authRunning || input.empty())
                return;
            const string password = formatUtf8(input);
            input.clear();
            startAuth(password);
            return;
        }
        if (ctrlAltSuper)
            return;
        if (e.utf32 >= 0x20 && e.utf32 != 0x7f && e.utf32 <= 0x10ffff) {
            if (authRunning || input.size() >= kMaxInputChars)
                return;
            input.push_back(char32_t(e.utf32));
            if (!errorText.empty()) {
                errorText.clear();
                statusText.clear();
            }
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
            errorText.clear();
            statusText.clear();
            trace("lock_input_clear", "reason=unlock_ipc");
            syncView();
            return true;
        }
        if (state == State::Preparing) {
            const bool committed =
                ranges::any_of(surfaces, [](const unique_ptr<LockSurface> &s) { return s->committedFrame(); });
            if (committed) {
                // A lock surface buffer is already on the wire; the compositor
                // may have sent locked, and destroying the lock object now is a
                // protocol error that would drop the connection. Stay locked and
                // only clear the local prompt.
                input.clear();
                errorText.clear();
                statusText.clear();
                trace("lock_unlock_refused", "reason=committed");
                syncView();
                return false;
            }
            trace("lock_finished", "state=preparing locked_event=0");
            surfaces.clear();
            if (lockObj) {
                ext_session_lock_v1_destroy(lockObj);
                lockObj = nullptr;
            }
            state = State::Idle;
            lockedEvent = false;
            startupFlag = false;
            cancelAuth();
            input.clear();
            errorText.clear();
            statusText.clear();
            authRunning = false;
            clearActionState();
            syncView();
            return true;
        }
        return false;
    }
};

LockScreen::LockScreen(WaylandConnection &connection, RenderContext &renderer, bool enabled, SessionActions *actions)
    : impl(make_unique<Impl>(connection, renderer, enabled, actions)) {}
LockScreen::~LockScreen() = default;

bool LockScreen::available() const {
    return impl->enabled && impl->connection.extension<SessionLockExtension>().manager != nullptr;
}
bool LockScreen::active() const { return impl->state != Impl::State::Idle; }
bool LockScreen::locked() const { return impl->state == Impl::State::Locked; }
void LockScreen::setBackdrop(const Backdrop &backdrop) {
    impl->backdrop = backdrop;
    impl->syncView();
}
void LockScreen::startup() {
    if (!impl->enabled)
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
    if (impl->state != Impl::State::Preparing && impl->state != Impl::State::Locked)
        return -1;
    if (impl->nextClock == 0)
        return 0;
    const long long left = (impl->nextClock - micros()) / 1000;
    return int(clamp<long long>(left, 0, 1000));
}
int LockScreen::authFd() const { return impl->authFd; }
void LockScreen::drainAuth() { impl->drainAuth(); }
void LockScreen::syncOutputs() { impl->syncOutputs(); }
