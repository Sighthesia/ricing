#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Public state belongs to the Wayland thread; poll fd and call drain() there.
class Sources {
  public:
    enum Mode { Apps, Clipboard, Shortcuts };
    struct Row {
        std::string id, title, subtitle, search, icon;
        std::string sequence{};
        std::string category{};
        std::vector<std::string> arguments{};
        int64_t timestampMs = 0;
        bool isCurrent = false;
    };

    Sources();
    ~Sources();
    void load(Mode next);
    void drain();
    void activate(std::string id, bool copyOnly = false, bool paste = false);
    void remove(std::string id);
    void requestPreview(std::string id);
    void copyText(std::string text);

    int fd;
    uint64_t revision = 0;
    Mode mode = Apps;
    bool loading = false;
    std::string error;
    enum class ShortcutStatus { Idle, Running, Done, Failed } shortcutStatus = ShortcutStatus::Idle;
    std::vector<Row> rows;
    struct Preview {
        std::string id, text, error;
        std::vector<std::uint8_t> rgba, thumbnail;
        int rasterWidth = 0, rasterHeight = 0, thumbWidth = 0, thumbHeight = 0;
        int width = 0, height = 0;
        bool loading = false;
    } preview;

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
