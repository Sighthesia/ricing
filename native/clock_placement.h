#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// Background semantic blank-region placement for the lock-screen clock.
// Mirrors services/ClockPlacementService.qml + WallpaperClockLayout.qml:
// probes python3 cv2/numpy once, runs scripts/semantic_blank_region.py off the
// Wayland thread at nice 19, and caches normalized (centerX, centerY, luminance)
// per output dimensions for the current wallpaper path.
struct ClockPlacement {
    std::string wallpaperPath;
    float centerX = 0.5f;
    float centerY = 0.5f;
    float luminance = -1.f;
};

class ClockPlacementService {
  public:
    ClockPlacementService();
    ~ClockPlacementService();
    ClockPlacementService(const ClockPlacementService &) = delete;
    ClockPlacementService &operator=(const ClockPlacementService &) = delete;

    // Wakeup fd polled by the main event loop; call drain() when readable.
    int fd() const { return wakeFd; }
    bool drain();

    bool probed() const { return probed_; }
    bool available() const { return available_; }
    bool ready() const { return probed_ && available_; }
    std::string hint() const;

    // Schedules analysis for the current wallpaper and output resolutions.
    void configure(bool enabled, const std::string &wallpaperPath,
                   const std::vector<std::pair<int, int>> &screenSizes);

    // Requests immediate analysis for a specific lock surface size if uncached.
    void requestNow(const std::string &wallpaperPath, int width, int height);

    // Returns cached placement if enabled, ready, and matching wallpaperPath.
    std::optional<ClockPlacement> lookup(const std::string &wallpaperPath, int width, int height) const;

  private:
    struct Job {
        std::string wallpaperPath;
        int width = 0;
        int height = 0;
    };
    struct Result {
        bool isProbe = false;
        bool probeOk = false;
        std::string key;
        ClockPlacement placement;
        bool ok = false;
    };

    static std::string sizeKey(int width, int height);
    void enqueue(const std::string &wallpaperPath, int width, int height, bool front);
    void workerLoop(std::stop_token stop);
    void signalWake();

    int wakeFd = -1;
    std::mutex mutex;
    std::condition_variable cv;
    bool stopping = false;
    bool needProbe = true;
    std::deque<Job> queue;
    std::deque<Result> readyResults;
    std::jthread worker;

    // Main-thread state.
    bool probed_ = false;
    bool available_ = false;
    bool enabled_ = true;
    std::string activeWallpaper_;
    std::vector<std::pair<int, int>> activeSizes_;
    std::unordered_map<std::string, ClockPlacement> cache_;
    std::unordered_map<std::string, std::string> inflight_;
};
