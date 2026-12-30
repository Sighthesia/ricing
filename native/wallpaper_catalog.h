#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace wallpaper_util {

// Trim whitespace, strip matching surrounding quotes, decode file:// URIs,
// expand leading ~, and strip trailing slash (except root "/").
std::string normalizeUserPath(std::string_view raw);

// Replace leading $HOME prefix with "~" for concise display.
std::string shortenHomePath(std::string_view path);

// Supported raster wallpaper extensions matching Noctalia's installed codecs.
bool isSupportedWallpaperExtension(std::string_view path);

// Resolve the effective wallpaper directory from explicit setting, current
// wallpaper parent directory, or standard ~/Pictures/wallpapers fallbacks.
std::string resolveWallpaperDirectory(std::string_view configuredDir, std::string_view currentWallpaperPath);

// Fast header-only dimension probe (PNG, JPEG, WebP, BMP, GIF). Never decodes
// full pixel buffers; returns true when valid positive dimensions are parsed.
bool probeImageDimensions(const std::string &path, int &width, int &height);

// Compact human-readable resolution/aspect tag (e.g., "3840×2160 · 16:9").
std::string formatWallpaperDims(int width, int height);

// Format byte size concisely (e.g., "3.4 MB").
std::string formatFileSize(uint64_t bytes);

struct Entry {
    std::string path;
    std::string filename;
    std::string stem;
    std::string parentLabel;  // relative subdirectory when scanned recursively
    std::string foldedSearch; // lowercase searchable filename + subdir
    std::string sortKey;      // natural filename collation key
    uint64_t sizeBytes = 0;
    int64_t mtimeSec = 0;
    int width = 0;
    int height = 0;
};

// Sort mode normalization: "name" | "mtime" | "size".
std::string normalizeSortMode(std::string_view mode);

// Deterministic navigation helpers over an entry list.
std::string stepWallpaperPath(const std::vector<Entry> &entries, std::string_view currentPath, int delta);
std::string pickRandomWallpaperPath(const std::vector<Entry> &entries, std::string_view currentPath, uint64_t seed);

} // namespace wallpaper_util

// Background wallpaper directory scanner with eventfd wakeup so the Wayland
// poll loop never performs blocking directory traversal or file header reads.
class WallpaperCatalog {
  public:
    using Entry = wallpaper_util::Entry;

    WallpaperCatalog();
    ~WallpaperCatalog();
    WallpaperCatalog(const WallpaperCatalog &) = delete;
    WallpaperCatalog &operator=(const WallpaperCatalog &) = delete;

    void configure(const std::string &configuredDir, const std::string &currentWallpaperPath, bool recursive,
                   const std::string &sortMode);
    void refresh();

    int fd() const { return wakeFd_; }
    bool drain();

    bool scanning() const { return scanning_; }
    bool loaded() const { return loaded_; }
    uint64_t revision() const { return revision_; }
    const std::string &resolvedDir() const { return resolvedDir_; }
    const std::string &sortMode() const { return sortMode_; }
    bool recursive() const { return recursive_; }
    const std::string &error() const { return error_; }
    const std::vector<Entry> &entries() const { return entries_; }

    const Entry *findByPath(std::string_view path) const;
    int indexOfPath(std::string_view path) const;
    std::string nextPath(std::string_view currentPath) const;
    std::string prevPath(std::string_view currentPath) const;
    std::string randomPath(std::string_view currentPath) const;

  private:
    struct Job {
        std::string configuredDir;
        std::string currentWallpaper;
        bool recursive = false;
        std::string sortMode = "name";
        uint64_t generation = 0;
    };
    struct Publish {
        uint64_t generation = 0;
        std::string resolvedDir;
        std::string sortMode;
        bool recursive = false;
        std::string error;
        std::vector<Entry> entries;
    };

    void enqueue(bool force);
    void workerLoop();

    std::atomic<uint64_t> requestGeneration_{0};
    std::mutex jobMutex_;
    std::condition_variable jobCv_;
    std::optional<Job> pendingJob_;
    bool stopping_ = false;
    std::thread worker_;
    int wakeFd_ = -1;

    std::mutex publishMutex_;
    std::optional<Publish> publish_;
    uint64_t publishSeq_ = 0;
    uint64_t appliedSeq_ = 0;

    std::string reqConfiguredDir_;
    std::string reqCurrentWallpaper_;
    bool reqRecursive_ = false;
    std::string reqSortMode_ = "name";
    bool configuredOnce_ = false;

    bool scanning_ = false;
    bool loaded_ = false;
    uint64_t revision_ = 0;
    std::string resolvedDir_;
    std::string sortMode_ = "name";
    bool recursive_ = false;
    std::string error_;
    std::vector<Entry> entries_;
};
