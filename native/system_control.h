#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct PortalBackend {
    std::string id;       // e.g. "gnome", "kde", "gtk", "kwallet", "plasmanotify"
    std::string dbusName; // e.g. "org.freedesktop.impl.portal.desktop.gnome"
    std::vector<std::string> interfaces;
};

struct PortalRoute {
    std::string interfaceKey; // "default" or "org.freedesktop.impl.portal.*"
    std::string label;        // Localized display name
    std::string currentChain; // e.g. "gnome", "kde;gnome"
    std::vector<std::string> candidates;
};

struct SystemServiceUnit {
    std::string unit;          // e.g. "xdg-desktop-portal.service"
    std::string label;         // e.g. "Portal 主服务"
    std::string activeState;   // "active", "inactive", "failed", ...
    std::string subState;      // "running", "dead", ...
    std::string unitFileState; // "enabled", "static", "masked", "disabled", ...
    bool masked = false;
    bool present = false;
};

struct NiriOutputMode {
    int width = 0;
    int height = 0;
    int refreshMHz = 0; // millihertz as reported by niri msg --json outputs
    bool preferred = false;

    std::string label() const;
    std::string kdlSpec() const;
};

struct NiriOutputInfo {
    std::string name;
    std::string make;
    std::string model;
    std::vector<NiriOutputMode> modes;
    int currentMode = -1;
    int logicalX = 0;
    int logicalY = 0;
    int logicalW = 0;
    int logicalH = 0;
    double scale = 1.0;
    std::string transform = "normal"; // normal, 90, 180, 270, flipped, flipped-90, flipped-180, flipped-270
    bool vrrSupported = false;
    bool vrrEnabled = false;
    bool enabled = true;
};

struct NiriInputState {
    int repeatDelay = 250;
    int repeatRate = 35;
    bool numlock = true;
    bool focusFollowsMouse = true;
    bool touchpadTap = true;
    bool touchpadNaturalScroll = true;
    bool touchpadDwt = false;
    bool touchpadDisabledOnExternalMouse = false;
    double touchpadAccelSpeed = 0.0;
    std::string touchpadAccelProfile = "adaptive";
    bool mouseNaturalScroll = false;
    double mouseAccelSpeed = 0.0;
    std::string mouseAccelProfile = "flat";
    std::string cursorTheme = "Bibata-Modern-Ice";
    int cursorSize = 24;
    std::vector<std::string> availableCursorThemes;
};

struct NiriLayoutState {
    int gaps = 16;
    std::string centerFocusedColumn = "never"; // never, always, on-overflow
    bool focusRingEnabled = true;
    int focusRingWidth = 4;
    bool borderEnabled = true;
    int borderWidth = 4;
};

struct NiriShortcutRow {
    std::string sequence;
    std::string title;
    std::string detail;
    std::string category;
    std::string source;
    bool conflict = false;
};

struct SystemSnapshot {
    uint64_t revision = 0;
    bool loaded = false;
    bool busy = false;
    std::string lastStatus;
    bool lastError = false;

    // Portal routing & user services
    std::string portalConfigPath;
    bool portalBackupExists = false;
    std::vector<PortalBackend> portalBackends;
    std::vector<PortalRoute> portalRoutes;
    std::vector<SystemServiceUnit> services;

    // Niri outputs + 10s rollback guard
    std::vector<NiriOutputInfo> outputs;
    bool pendingDisplayConfirm = false;
    std::string pendingOutputName;
    std::string pendingSummary;
    int pendingSecondsLeft = 0;

    // Niri input, cursor, layout
    NiriInputState input;
    NiriLayoutState layout;
    bool managedKdlIncluded = false;

    // Niri shortcuts & validation
    std::vector<NiriShortcutRow> shortcuts;
    int shortcutConflictCount = 0;
    bool niriConfigValid = true;
    std::string niriValidateOutput;
};

// Async worker service for managing system xdg-desktop-portal routing, systemd user
// services, Niri outputs (with 10-second anti-blackscreen rollback), Niri input/layout/
// cursor settings (written to ~/.config/niri/afloat-system.kdl with pre-commit
// `niri validate`), and Niri keybinding inspection/conflict detection.
class SystemControlService {
  public:
    SystemControlService();
    ~SystemControlService();

    SystemControlService(const SystemControlService &) = delete;
    SystemControlService &operator=(const SystemControlService &) = delete;

    // Eventfd for main-loop poll() integration.
    int fd() const { return eventFd_; }
    bool drain();

    // Timer hooks for the 10-second display confirmation countdown.
    // Returns monotonic ms deadline (0 when idle).
    long long due() const;
    bool tick();

    const SystemSnapshot &snapshot() const { return published_; }

    // Async refresh & actions
    void refresh();
    void setPortalRoute(std::string interfaceKey, std::string chain, bool restartPortal = true);
    void restartService(std::string unit);
    void unmaskService(std::string unit);
    void restorePortalBackup();

    // Display actions (live apply via `niri msg output` + 10s confirm/rollback)
    void applyOutputMode(std::string outputName, int modeIndex);
    void applyOutputScale(std::string outputName, double scale);
    void applyOutputTransform(std::string outputName, std::string transform);
    void applyOutputPosition(std::string outputName, int x, int y);
    void applyOutputVrr(std::string outputName, bool enabled);
    void applyOutputPower(std::string outputName, bool enabled);
    void confirmDisplayChange();
    void revertDisplayChange();

    // Niri input / cursor / layout actions (writes afloat-system.kdl after `niri validate`)
    void updateInput(const NiriInputState &next);
    void updateLayout(const NiriLayoutState &next);

    // Niri diagnostics
    void reloadNiriConfig();

  private:
    struct PendingRollback {
        bool active = false;
        std::string outputName;
        std::string summary;
        NiriOutputInfo previous;
        NiriOutputInfo target;
        std::chrono::steady_clock::time_point deadline{};
    };

    void enqueue(std::function<void()> task);
    void workerLoop();
    void publish(SystemSnapshot next);
    void notifyMain();

    // Worker-thread helpers
    SystemSnapshot collectAll(const std::string &status = {}, bool isError = false);
    void loadPortals(SystemSnapshot &snap);
    void loadServices(SystemSnapshot &snap);
    void loadOutputs(SystemSnapshot &snap);
    void loadNiriSettings(SystemSnapshot &snap);
    void loadShortcutsAndValidate(SystemSnapshot &snap);
    bool writeManagedNiriKdl(const NiriInputState &in, const NiriLayoutState &lay,
                             const std::vector<NiriOutputInfo> &persistedOutputs, std::string &errorOut);
    bool applyOutputLive(const NiriOutputInfo &out, std::string &errorOut);
    void beginDisplayChange(const std::string &outputName, const std::string &summary,
                            std::function<void(NiriOutputInfo &)> mutate);

    int eventFd_ = -1;
    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    bool hasPendingSnapshot_ = false;
    SystemSnapshot pendingSnapshot_;
    SystemSnapshot published_;
    uint64_t nextRevision_ = 1;

    // Protected by mutex_
    PendingRollback rollback_;
    std::vector<NiriOutputInfo> persistedOutputs_;
    NiriInputState lastKnownInput_;
    NiriLayoutState lastKnownLayout_;
};
