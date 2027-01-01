#pragma once
#include <chrono>
#include <cstdint>
#include <deque>
#include <poll.h>
#include <string>
#include <unordered_map>
#include <vector>

class Niri {
  public:
    struct Workspace {
        uint64_t id;
        int index;
        std::string name, output;
        bool active, focused;
        uint64_t activeWindow;
        bool operator==(const Workspace &) const = default;
    };
    struct Window {
        uint64_t id, workspace;
        std::string title, appId;
        bool focused = false;
        bool floating = false;
        std::pair<unsigned, unsigned> position;
        double tileWidth = 0, tileHeight = 0;
        double windowWidth = 0, windowHeight = 0;
        bool hasViewPos = false;
        double viewX = 0, viewY = 0;
        double offsetInTileX = 0, offsetInTileY = 0;
        bool operator==(const Window &) const = default;
    };
    std::vector<Workspace> workspaces;
    std::vector<Window> windows;
    bool connected = false;
    bool overviewOpen = false;
    uint64_t revision = 0;

    Niri();
    Niri(const Niri &) = delete;
    Niri &operator=(const Niri &) = delete;

    void tick();
    int timeoutMs() const;
    void addPoll(std::vector<pollfd> &fds);
    void dispatch(const std::vector<pollfd> &fds);
    void focusWorkspace(uint64_t id);
    void focusWindow(uint64_t id);
    void closeWindow(uint64_t id);
    void closeOverview();
    uint64_t windowRecency(uint64_t id) const;
    uint64_t workspaceRecency(uint64_t id) const;

  private:
    using Clock = std::chrono::steady_clock;
    struct Channel {
        int fd = -1;
        std::string out, in;
        Clock::time_point deadline = Clock::time_point::max();
        ~Channel();
        void reset();
        bool start(const std::string &path, std::string request);
        bool pump(const std::vector<pollfd> &fds);
    };

    std::string path;
    std::deque<std::string> actionQueue;
    Channel stream, request;
    Clock::time_point retry{};
    bool refresh = false, fetching = false;
    uint64_t windowEpoch = 0, requestedEpoch = 0, focusSeq = 0;
    std::unordered_map<uint64_t, uint64_t> windowFocusSeq, workspaceFocusSeq;
    void disconnect();
    bool receive(Channel &channel);
};
