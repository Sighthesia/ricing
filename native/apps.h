#pragma once
#include <gio/gdesktopappinfo.h>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <unordered_map>
#include <mutex>

struct App {
    std::shared_ptr<GAppInfo> info;
    std::string id, title, comment, search, sortKey, icon, wmClass;
    int category = 0;
    int launches = 0;
    long lastUsed = 0;
    int64_t clipTimeMs = 0;
    bool clipCurrent = false;
    bool isTerminal = false;
};

std::string fold(const std::string &text);
std::string normalizedText(const std::string &text);
std::string categoryIcon(int index);

// The index worker publishes a whole snapshot. The eventfd wakes poll
// even if no surfaces or frame callbacks exist.
class AppIndex {
  public:
    AppIndex();
    ~AppIndex();
    void refresh(bool includeTrayIcons = false);
    void collect();
    int fd;
    uint64_t revision = 0;
    bool loaded = false, failed = false, managed = false, railExpanded = true, configLease = false;
    void recordLaunch(App &app);
    bool setRanks(const std::string &snapshot);
    bool setCommands(const std::string &snapshot);
    bool setStandaloneCommands();
    struct Card {
        std::string id, label;
        std::array<float, 4> surface{};
        std::vector<std::array<float, 4>> swatches; // 4 or 5 RGBA colors
        bool hasPalette = false;
        bool busy = false;
    };
    struct WallpaperPreview {
        std::string imagePath;
        std::string mode = "crop";
        std::string parallax = "adaptive";
        bool parallaxHorizontal = true;
        bool parallaxVertical = false;
        std::string parallaxMode = "adaptive";
        std::string parallaxSingleAlign = "center";
        int parallaxSpan = 4;
        float parallaxZoom = 0.15f;
        float minZoomX = 1.f;
        float minZoomY = 1.f;
        bool reducedMotion = false;
        float screenWidth = 1600.f;
        float screenHeight = 1000.f;
        float progressX = 0.5f;
        float progressY = 0.5f;
        int colIndex = 1, colCount = 1;
        int wsIndex = 1, wsCount = 1;
        std::array<float, 4> floorColor{0.11f, 0.106f, 0.122f, 1.f};
        bool operator==(const WallpaperPreview &) const = default;
    };
    struct Preference {
        int group, value, reset;
        int changedAt = 0;
        std::string key, title, kind, note, text;
        std::vector<std::string> labels;
        // Optional direct-write descriptor granted by a new host (config lease v2).
        std::string path;
        std::vector<std::string> json;
        bool enabled, changed;
        std::vector<Card> cards;
        bool cardsActive = true;
        std::string cardsBlockedNote;
        WallpaperPreview wallpaperPreview;
        std::string defaultText; // standalone text row reset value
        std::string keywords;    // extra folded search terms (card names, aliases)
    };
    struct Preferences {
        int revision = 0;
        std::vector<std::string> sections, sectionKeys, icons;
        std::string title, empty, placeholder;
        std::array<std::array<float, 4>, 9> colors;
        std::vector<Preference> rows;
        std::vector<App> entries;
    } preferences;
    bool setPreferences(const std::string &snapshot, bool local = false);
    struct CoverStyle {
        std::array<std::string, 9> labels;
        std::array<std::array<float, 4>, 4> colors{};
        bool enabled = false;
    } cover;
    bool setCover(const std::string &snapshot);
    std::vector<App> commands;
    std::vector<App> apps;
    std::string iconPath(const std::string &name) const;

  private:
    void applyRanks();
    std::unordered_map<std::string, std::pair<int, long>> ranks;
    std::string initialRanks;
    std::vector<std::pair<std::string, long>> writes;
    GMainContext *workerContext = nullptr; // guarded by publication
    std::jthread worker;
    std::mutex publication;
    std::vector<App> pending;
    std::unordered_map<std::string, std::string> iconPaths, pendingIcons;
    bool pendingFailure = false;
};
