#pragma once

#include "feedback.h"
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <nlohmann/json.hpp>

// Wallpaper-derived Material palette shared with Quick's ColorService. The
// 18 tokens mirror Color.qml / colors.json; NativePalette::look() derives the
// LazerTheme roles with the same formulas shell.qml uses for the managed host.
struct NativePalette {
    Color primary, onPrimary, secondary, onSecondary, tertiary, onTertiary, error, onError, surface, onSurface,
        surfaceVariant, onSurfaceVariant, primaryContainer, surfaceContainerLow, surfaceContainerHigh,
        surfaceContainerHighest, outline, shadow;
    bool valid = false, light = false, adapt = true;
    static NativePalette defaults();
    // `palette:<light><adapt><18x8 hex RGBA>` (the prefix is optional here).
    static bool parseHost(std::string_view, NativePalette &);
    lazer::Look look(bool reduce) const;
};

// Parses one half of a colors.json / preset document. Missing or transparent
// fields fall back to the Color.qml defaults.
bool parsePaletteJson(const nlohmann::json &doc, bool light, NativePalette &out);
bool parsePaletteDoc(const nlohmann::json &doc, NativePalette &dark, NativePalette &light, bool &hasDark,
                     bool &hasLight);
bool parsePaletteFile(const std::string &path, bool light, NativePalette &out);

// Standalone extraction runs template-processor.py on a worker thread with a
// private cache; the managed host delivers palettes over the bridge instead.
class PaletteService {
  public:
    PaletteService();
    ~PaletteService();
    PaletteService(const PaletteService &) = delete;
    PaletteService &operator=(const PaletteService &) = delete;

    void startStandalone(const std::string &path, const std::string &scheme, bool light, bool adapt,
                         const std::string &presetName);
    // Managed old-host fallback: read Quick's colors.json once, read-only.
    void applyStartupCache(const std::string &path);
    bool applyHost(std::string_view payload);
    bool drain();
    bool selectLight(bool light);
    const NativePalette &current() const { return current_; }
    const NativePalette &dark() const { return dark_; }
    const NativePalette &light() const { return light_; }
    bool hasDark() const { return hasDark_; }
    bool hasLight() const { return hasLight_; }
    bool valid() const { return current_.valid; }
    int fd() const { return wakeFd; }
    // Increments whenever the active palette is resolved, so consumers can
    // re-render app themes after a same-mode palette change.
    uint64_t revision() const { return revision_; }
    // Palette cache file consumed by apply_app_themes.py in standalone mode.
    static std::string cachePath();

  private:
    struct Job {
        std::string path, scheme;
        uint64_t generation = 0;
    };
    struct Snapshot {
        NativePalette dark, light;
        bool hasDark = false, hasLight = false;
        std::string path, scheme, source;
        uint64_t generation = 0, seq = 0;
    };
    void enqueue(const std::string &path, const std::string &scheme, int delayMs);
    void workerLoop(std::stop_token stop);
    void resolve();
    static std::string presetPath(const std::string &name);

    std::mutex mutex;
    std::condition_variable cv;
    std::optional<Job> job;
    bool stopping = false;
    std::jthread worker;
    int wakeFd = -1;
    uint64_t generation = 0;
    Snapshot ready;
    uint64_t readySeq = 0, appliedSeq = 0;
    uint64_t timerId = 0;

    // Main-thread state (never touched by the worker).
    bool standaloneMode = false;
    NativePalette current_, dark_, light_;
    bool hasDark_ = false, hasLight_ = false;
    bool isLight_ = false, adapt_ = true;
    uint64_t revision_ = 0;
    std::string path_, scheme_;
};
