#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Main-thread snapshot. Only drain() moves new service state into these fields.
class Notices {
  public:
    struct Config {
        bool claimBus = true;
        bool dnd = false;
        int maxVisible = 3;
        int timeoutLow = 3000, timeout = 5000, timeoutCritical = 0;
    };
    struct Image {
        int width = 0, height = 0;
        std::vector<std::uint8_t> rgba;
    };
    struct Entry {
        std::uint32_t id = 0;
        std::string app, summary, body, icon;
        int urgency = 1;
        bool unread = true, sticky = false, popup = false;
        std::vector<std::pair<std::string, std::string>> actions;
        std::int64_t timestamp = 0; // Unix milliseconds, not a popup deadline.
        std::shared_ptr<const Image> image;
    };

    explicit Notices(Config);
    ~Notices();
    Notices(const Notices &) = delete;
    Notices &operator=(const Notices &) = delete;

    std::vector<Entry> history;
    bool connected = false, dnd = false;
    int fd;
    std::uint64_t revision = 0;

    void drain();
    void setDnd(bool enabled);
    void suppress(bool enabled);
    void dismiss(std::uint32_t id); // Retire the popup; keep the history row.
    void remove(std::uint32_t id);
    void invoke(std::uint32_t id, std::string action);
    void toggleSticky(std::uint32_t id);
    void markRead();
    void clear();
    void hover(std::uint32_t id); // Zero resumes the paused popup.

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
