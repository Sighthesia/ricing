#pragma once
#include "palette.h"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Background fc-list enumeration for the appearance font pickers. One scan on
// first settings open, delivered through an eventfd so the Wayland loop never
// waits on fontconfig.
class FontCatalog {
  public:
    FontCatalog();
    ~FontCatalog();
    FontCatalog(const FontCatalog &) = delete;
    FontCatalog &operator=(const FontCatalog &) = delete;

    void ensureLoaded();
    int fd() const { return wakeFd; }
    bool drain();
    bool loaded() const { return loaded_; }
    const std::vector<std::string> &allFonts() const { return all_; }
    const std::vector<std::string> &monoFonts() const { return mono_; }

  private:
    void workerLoop();
    std::mutex mutex;
    std::condition_variable cv;
    bool requested = false, stopping = false;
    std::thread worker;
    int wakeFd = -1;
    std::mutex publishMutex;
    bool pending = false;
    std::vector<std::string> pendingAll, pendingMono;
    bool loaded_ = false;
    std::vector<std::string> all_, mono_;
};

struct PresetEntry {
    std::string name, display, path;
    NativePalette dark, light;
    bool hasDark = false, hasLight = false;
};

// Bundled + user color scheme presets scanned once on first settings open.
class PresetCatalog {
  public:
    void ensureLoaded();
    bool loaded() const { return loaded_; }
    const std::vector<PresetEntry> &entries() const { return entries_; }

  private:
    bool loaded_ = false;
    std::vector<PresetEntry> entries_;
};

// Open-Meteo city geocoding on a background thread using curl argv (no shell).
class LocationGeocoder {
  public:
    LocationGeocoder();
    ~LocationGeocoder();
    LocationGeocoder(const LocationGeocoder &) = delete;
    LocationGeocoder &operator=(const LocationGeocoder &) = delete;

    void request(const std::string &city);
    void clearError();
    int fd() const { return wakeFd_; }
    bool drain();
    bool lastOk() const { return lastOk_; }
    const std::string &latitude() const { return latitude_; }
    const std::string &longitude() const { return longitude_; }
    const std::string &error() const { return error_; }

  private:
    struct Job {
        std::string city;
        uint64_t generation = 0;
    };
    struct Publish {
        uint64_t generation = 0;
        bool ok = false;
        std::string latitude, longitude, error;
    };
    void workerLoop();
    std::atomic<uint64_t> requestGeneration{0};
    std::mutex jobMutex;
    std::condition_variable jobCv;
    std::optional<Job> job;
    bool stopping = false;
    std::thread worker;
    int wakeFd_ = -1;
    std::mutex publishMutex;
    std::optional<Publish> publish_;
    uint64_t publishSeq = 0, appliedSeq = 0;
    std::string latitude_, longitude_, error_;
    bool lastOk_ = false;
};
