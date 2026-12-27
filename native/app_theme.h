#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Mirrors services/AppThemeService.qml for the standalone shell: renders the
// app theme templates through scripts/theming/apply_app_themes.py when the
// effective light/dark mode or palette changes, pushes the system color
// preference independently, and syncs the kitty clear-text block on toggle.
// All commands run on one worker thread so template writes never race and the
// Wayland loop is never blocked by rendering or hooks.
class AppThemeService {
  public:
    struct State {
        bool syncAppThemes = false;
        bool syncSystemTheme = true;
        bool terminalClearText = true;
        std::string niriAnimationPreset = "squash";
        bool presetActive = false;
        bool paletteReady = false;
        std::string presetScheme;
        std::string palettePath;
        std::string mode; // "dark" or "light"
        uint64_t paletteRevision = 0;
    };

    AppThemeService();
    ~AppThemeService();
    AppThemeService(const AppThemeService &) = delete;
    AppThemeService &operator=(const AppThemeService &) = delete;

    // Main-thread entry point; cheap when the desired state is unchanged.
    void update(const State &state);

  private:
    struct Command {
        std::string kind;
        std::string mode;
        std::vector<std::string> argv;
    };

    void enqueue(Command command);
    void enqueueFull(const State &state);
    void enqueueSystem(const State &state);
    void enqueueKittyText(const State &state);
    void enqueueNiriAnimation(const State &state);
    void run(const Command &command);
    void workerLoop();

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Command> pending_;
    bool stopping_ = false;
    std::thread worker_;

    // Main-thread dedup keys.
    std::string lastFull_;
    std::string lastSystem_;
    std::string lastKitty_;
    std::string lastNiriAnim_;
    bool kittySeen_ = false;
    bool niriAnimSeen_ = false;
};
