#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// Standalone lyric session fed by the bundled NetEase / YesPlayMusic bridge.
// Mirrors Quick's NeteaseWebLyricsService timeline, multi-tab arbitration and
// stale-session rules. Main thread only: poll fd(), drain(), then update().
class Lyrics {
  public:
    struct Playback {
        bool hasPlayer = false, playing = false;
        std::string title, artist;
        int64_t positionMs = 0;
    };
    struct Line {
        int64_t timeMs = 0;
        std::string text;
    };

    Lyrics();
    ~Lyrics();
    Lyrics(const Lyrics &) = delete;
    Lyrics &operator=(const Lyrics &) = delete;

    int fd() const { return fd_; }
    bool active() const;
    bool hasDisplayLyrics() const { return !displayLyric_.empty() || !displayNextLyric_.empty(); }
    bool playing() const { return playbackState_ == "playing"; }
    bool bound(const Playback &) const;
    const std::string &title() const { return title_; }
    const std::string &artist() const { return artist_; }
    const std::string &playbackState() const { return playbackState_; }
    const std::string &displayLyric() const { return displayLyric_; }
    const std::string &displayNextLyric() const { return displayNextLyric_; }

    // Spawns the helper when absent; retries with backoff after a fast exit.
    void start(int64_t nowMs);
    // Reads available NDJSON from the helper's stdout.
    void drain(int64_t nowMs);
    // Reaps the helper, expires stale sessions and advances the lyric window.
    // preferTranslated picks the translated line first, falling back to original.
    void update(const Playback &, int64_t nowMs, bool preferTranslated);

  private:
    bool spawn(int64_t nowMs);
    void stop();
    void handleLine(std::string_view line, int64_t nowMs);
    void applyPayload(const nlohmann::json &, int64_t nowMs);
    void resetState();
    void parseLyrics();
    void clearIfStale(const Playback &, int64_t nowMs);
    void syncWindow(const Playback &, int64_t nowMs);
    int64_t effectivePositionMs(const Playback &, int64_t nowMs) const;
    bool shouldUseMediaTimeline(const Playback &) const;

    bool disabled_ = false, missing_ = false;
    int pid_ = 0;
    int fd_ = -1;
    std::string buffer_;
    int64_t lastStartMs_ = 0, nextStartMs_ = 0;
    int fastFailures_ = 0;
    bool warnedLine_ = false;

    std::string songId_, title_, artist_, artUrl_, playbackState_ = "stopped";
    double progress_ = 0;
    int64_t durationMs_ = 0, positionMs_ = 0;
    std::string rawLyric_, translatedLyric_;
    std::vector<Line> lines_, translatedLines_;
    std::string currentLyric_, nextLyric_, currentTranslatedLyric_, nextTranslatedLyric_;
    int currentIndex_ = -1, nextIndex_ = -1, currentTranslatedIndex_ = -1, nextTranslatedIndex_ = -1;
    bool hasLyrics_ = false;
    int64_t lastUpdateMs_ = 0, positionAnchorMs_ = 0;
    std::string lastPayloadSignature_;
    std::string displayLyric_, displayNextLyric_;
    bool dirty_ = true, bound_ = true;
    int64_t lastSyncMs_ = 0, lastCursorMs_ = 0;
};
