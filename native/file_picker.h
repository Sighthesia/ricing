#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// Non-blocking native file / folder picker using xdg-desktop-portal
// (org.freedesktop.portal.FileChooser.OpenFile) with kdialog/zenity fallback.
// Delivers results to the Wayland poll loop via eventfd without blocking UI.
class FilePicker {
  public:
    enum class Kind { WallpaperFile, WallpaperDirectory, ScreenshotDirectory };

    struct Result {
        Kind kind = Kind::WallpaperFile;
        bool ok = false;
        bool cancelled = false;
        std::string path;
        std::string error;
    };

    FilePicker();
    ~FilePicker();
    FilePicker(const FilePicker &) = delete;
    FilePicker &operator=(const FilePicker &) = delete;

    // Starts a picker request if none is currently in flight. Returns false if busy.
    bool request(Kind kind, const std::string &startDir);

    int fd() const { return wakeFd_; }
    bool busy() const { return busy_.load(); }
    Kind activeKind() const { return activeKind_.load(); }

    // Drains the eventfd and returns a completed picker result when available.
    std::optional<Result> drain();

  private:
    struct Job {
        Kind kind = Kind::WallpaperFile;
        std::string startDir;
    };

    void workerLoop();
    Result runPortalOrFallback(const Job &job);

    std::atomic<bool> busy_{false};
    std::atomic<Kind> activeKind_{Kind::WallpaperFile};
    std::atomic<bool> stopping_{false};
    std::mutex jobMutex_;
    std::condition_variable jobCv_;
    std::optional<Job> job_;
    std::thread worker_;
    int wakeFd_ = -1;

    std::mutex publishMutex_;
    std::optional<Result> pendingResult_;

    // Handle for interrupting an active portal GMainLoop on destructor shutdown.
    std::mutex cancelMutex_;
    void *activeLoop_ = nullptr; // GMainLoop*
};
