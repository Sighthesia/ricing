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
    };

    Sources();
    ~Sources();
    void load(Mode next);
    void drain();
    void activate(std::string id);
    void remove(std::string id);
    void requestPreview(std::string id);
    void copyText(std::string text);

    int fd;
    uint64_t revision = 0;
    Mode mode = Apps;
    bool loading = false;
    std::string error;
    std::vector<Row> rows;
    struct Preview {
        std::string id, text, error;
        std::vector<std::uint8_t> rgba;
        int width = 0, height = 0;
        bool loading = false;
    } preview;

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
