#pragma once
#include "apps.h"
#include "device_state.h"
#include "niri.h"
#include <cstdint>
#include <memory>
#include <poll.h>
#include <string>
#include <vector>

// Standalone native Window Hint service:
//  - Non-blocking evdev keyboard monitor (or AFLOAT_WINDOW_HINT_TRIGGER_CMD override)
//    reporting mod-key hold/release and live evdev key frames with modifier mask.
//  - Non-blocking Niri KDL keybind loader (niri_config_dump.py + KdlBindsParser +
//    inotify watcher) and libxkbcommon level-0 keysym + Niri bind matcher.
//  - 140ms hold delay, 40ms Niri refresh coalescing, and full 3-column workspace
//    snapshot builder matching Quickshell's WindowHintService + NiriKeybindService.
class WindowHintService {
  public:
    WindowHintService();
    ~WindowHintService();
    WindowHintService(const WindowHintService &) = delete;
    WindowHintService &operator=(const WindowHintService &) = delete;

    int fd() const;
    int timeoutMs() const;
    void addPoll(std::vector<pollfd> &fds) const;

    // Drain worker events, advance hold/coalesce timers, and return true when
    // presentation state or the active snapshot changed.
    bool dispatch(const std::vector<pollfd> &fds, const Niri &niri, const AppIndex &index, bool suppressed);
    bool tick(const Niri &niri, const AppIndex &index, bool suppressed);
    bool onNiriChanged(const Niri &niri, const AppIndex &index, bool suppressed);
    void onAppsChanged();

    // True immediately on mod-down (used to pin auto-hidden fullscreen bar).
    bool held() const;
    // True once the 140ms hold delay elapses and popup should be visible.
    bool presented() const;
    // Active output connector name of the focused workspace (empty if unknown).
    const std::string &targetOutputName() const;
    // Current snapshot (retains last visible rows across release for exit slide).
    const WindowHintState &snapshot() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
