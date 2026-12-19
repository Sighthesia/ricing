#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Main-thread snapshot. Only drain() moves new service state into these fields.
class Tray {
  public:
    struct Item {
        std::string key, id, title, iconName;
        bool menuOnly = false;
        int width = 0, height = 0;
        std::vector<uint8_t> rgba;
        bool hasMenu = false;
        bool operator==(const Item &) const = default;
    };
    struct Entry {
        int id = 0;
        std::string label, iconName;
        bool enabled = true, separator = false, checked = false, submenu = false;
        std::vector<Entry> children;
        bool operator==(const Entry &) const = default;
    };

    Tray();
    ~Tray();
    Tray(const Tray &) = delete;
    Tray &operator=(const Tray &) = delete;

    int fd;
    uint64_t revision = 0, itemsRevision = 0;
    std::vector<Item> items;
    std::string menuKey;
    std::vector<Entry> menu;

    void drain();
    void openMenu(std::string key, int parent = 0);
    void click(std::string key, int id);
    void activate(std::string key, bool secondary = false);
    void scroll(std::string key, int delta);

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
