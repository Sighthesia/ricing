#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Main-thread snapshot. Only drain() applies new service state.
class Media {
  public:
    struct Player {
        std::string key, identity, title, artist, album, art;
        bool playing = false, paused = false, canPrev = false, canNext = false, canPlay = false, canPause = false;
        bool canSeek = false;
        int64_t length = 0, position = 0; // Microseconds; art is an absolute local path or empty.
        bool operator==(const Player &) const = default;
    };

    Media();
    ~Media();
    Media(const Media &) = delete;
    Media &operator=(const Media &) = delete;

    std::vector<Player> players;
    std::string selected, pinned;
    int fd;
    uint64_t revision = 0;

    void drain();
    void select(std::string key); // Soft switch; clears explicit pin. Empty key restores automatic selection.
    void pin(std::string key);    // Explicit pin (holds while playing or paused). Empty key unpins.
    void playPause();
    void next();
    void previous();
    void seek(int64_t microseconds);

  private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
