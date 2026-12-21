#include "lyrics.h"
#include "resources.h"
#include "style.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fcntl.h>
#include <glib.h>
#include <limits>
#include <signal.h>
#include <string_view>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace std;

namespace {
constexpr int64_t kStaleTimeoutMs = 15000;
constexpr size_t kMaxBufferBytes = 4 * 1024 * 1024;
constexpr int64_t kFastFailureWindowMs = 5000;
constexpr int64_t kMaxRestartDelayMs = 10000;

string trimText(string_view value) {
    const char *begin = value.data();
    const char *end = begin + value.size();
    while (begin < end) {
        gunichar c = g_utf8_get_char(begin);
        if (!g_unichar_isspace(c))
            break;
        begin = g_utf8_next_char(begin);
    }
    while (begin < end) {
        const char *previous = g_utf8_prev_char(end);
        gunichar c = g_utf8_get_char(previous);
        if (!g_unichar_isspace(c))
            break;
        end = previous;
    }
    return string(begin, end);
}

string normalizedText(string_view value) {
    string lowered = trimText(value);
    if (lowered.empty())
        return {};
    g_autofree gchar *down = g_utf8_strdown(lowered.c_str(), -1);
    string result = down ? down : lowered;
    // JS `.replace(/\s+/g, " ")`: collapse every whitespace run to one space.
    string collapsed;
    bool pendingSpace = false;
    for (const char *p = result.c_str(); *p;) {
        const char *next = g_utf8_next_char(p);
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isspace(c)) {
            pendingSpace = !collapsed.empty();
        } else {
            if (pendingSpace)
                collapsed.push_back(' ');
            pendingSpace = false;
            collapsed.append(p, next - p);
        }
        p = next;
    }
    return collapsed;
}

vector<string> artistTokens(string_view value) {
    string normalized = normalizedText(value);
    if (normalized.empty())
        return {};
    string split;
    split.reserve(normalized.size());
    for (size_t i = 0; i < normalized.size();) {
        unsigned char c = normalized[i];
        if (c == ',' || c == ';' || c == '/' || c == '&') {
            split.push_back('\x1f');
            ++i;
            continue;
        }
        // UTF-8 full-width separators: ，(EF BC 8C) 、(E3 80 81) ；(EF BC 9B)
        if (normalized.compare(i, 3, "\xEF\xBC\x8C") == 0 || normalized.compare(i, 3, "\xE3\x80\x81") == 0 ||
            normalized.compare(i, 3, "\xEF\xBC\x9B") == 0) {
            split.push_back('\x1f');
            i += 3;
            continue;
        }
        auto keyword = [&](string_view word) { return normalized.compare(i, word.size(), word) == 0; };
        if (keyword(" featuring ")) {
            split.push_back('\x1f');
            i += 11;
            continue;
        }
        if (keyword(" feat. ")) {
            split.push_back('\x1f');
            i += 7;
            continue;
        }
        if (keyword(" feat ")) {
            split.push_back('\x1f');
            i += 6;
            continue;
        }
        split.push_back(normalized[i]);
        ++i;
    }
    vector<string> tokens;
    size_t start = 0;
    while (start <= split.size()) {
        size_t end = split.find('\x1f', start);
        if (end == string::npos)
            end = split.size();
        string token = trimText(string_view(split).substr(start, end - start));
        if (!token.empty() && find(tokens.begin(), tokens.end(), token) == tokens.end())
            tokens.push_back(std::move(token));
        if (end == split.size())
            break;
        start = end + 1;
    }
    return tokens;
}

bool trackMetadataMatches(string_view firstTitle, string_view firstArtist, string_view secondTitle,
                          string_view secondArtist) {
    string first = normalizedText(firstTitle);
    string second = normalizedText(secondTitle);
    if (first.empty() || second.empty() || first != second)
        return false;
    auto firstArtists = artistTokens(firstArtist);
    auto secondArtists = artistTokens(secondArtist);
    if (firstArtists.empty() || secondArtists.empty())
        return true;
    for (const auto &a : firstArtists)
        for (const auto &b : secondArtists)
            if (a == b || a.find(b) != string::npos || b.find(a) != string::npos)
                return true;
    return false;
}

string textField(const nlohmann::json &obj, const char *key) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null())
        return {};
    if (it->is_string())
        return trimText(it->get_ref<const string &>());
    if (it->is_number_integer())
        return to_string(it->get<int64_t>());
    if (it->is_number_unsigned())
        return to_string(it->get<uint64_t>());
    if (it->is_boolean())
        return it->get<bool>() ? "true" : "false";
    return {};
}

double numberField(const nlohmann::json &obj, const char *key, double fallback) {
    auto it = obj.find(key);
    if (it == obj.end() || it->is_null())
        return fallback;
    if (it->is_number())
        return it->get<double>();
    if (it->is_boolean())
        return it->get<bool>() ? 1.0 : 0.0;
    if (it->is_string()) {
        const string raw = it->get<string>();
        if (raw.empty())
            return fallback;
        char *end = nullptr;
        double value = g_ascii_strtod(raw.c_str(), &end);
        if (end && end != raw.c_str())
            return value;
    }
    return fallback;
}

string normalizePlaybackState(const string &value) {
    string normalized = normalizedText(value);
    if (normalized == "playing" || normalized == "play" || normalized == "1" || normalized == "true")
        return "playing";
    if (normalized == "paused" || normalized == "pause" || normalized == "0" || normalized == "false")
        return "paused";
    return "stopped";
}

string normalizeArtworkUrl(string value) {
    if (value.empty() || value.find("imageView") == string::npos)
        return value;
    size_t query = value.find('?');
    return query != string::npos && query > 0 ? value.substr(0, query) : value;
}

bool isInstrumental(const string &text) {
    return text == "纯音乐，请欣赏" || text == "纯音乐，请欣赏。";
}

string displayLine(const string &original, const string &translated, bool preferTranslated) {
    auto usable = [](const string &line) { return !line.empty() && !isInstrumental(line); };
    if (preferTranslated) {
        if (usable(translated))
            return translated;
        return usable(original) ? original : string{};
    }
    if (usable(original))
        return original;
    return usable(translated) ? translated : string{};
}

vector<Lyrics::Line> parseLines(const string &source) {
    vector<Lyrics::Line> lines;
    if (source.empty())
        return lines;
    size_t lineStart = 0;
    while (lineStart <= source.size()) {
        size_t lineEnd = source.find('\n', lineStart);
        if (lineEnd == string::npos)
            lineEnd = source.size();
        string_view raw(source.data() + lineStart, lineEnd - lineStart);
        if (!raw.empty() && raw.back() == '\r')
            raw.remove_suffix(1);
        vector<int64_t> stamps;
        string text;
        size_t cursor = 0;
        while (cursor < raw.size()) {
            size_t open = raw.find('[', cursor);
            if (open == string_view::npos) {
                text.append(raw.substr(cursor));
                break;
            }
            size_t index = open + 1;
            size_t minutes = 0;
            bool digits = false;
            while (index < raw.size() && raw[index] >= '0' && raw[index] <= '9') {
                minutes = minutes * 10 + size_t(raw[index] - '0');
                digits = true;
                ++index;
            }
            if (!digits || index >= raw.size() || raw[index] != ':') {
                text.append(raw.substr(cursor, open - cursor + 1));
                cursor = open + 1;
                continue;
            }
            ++index;
            size_t seconds = 0;
            bool secondsDigits = false;
            while (index < raw.size() && raw[index] >= '0' && raw[index] <= '9') {
                seconds = seconds * 10 + size_t(raw[index] - '0');
                secondsDigits = true;
                ++index;
            }
            if (!secondsDigits) {
                text.append(raw.substr(cursor, open - cursor + 1));
                cursor = open + 1;
                continue;
            }
            size_t fraction = 0;
            if (index < raw.size() && raw[index] == '.') {
                size_t dot = index++;
                int count = 0;
                while (index < raw.size() && count < 3 && raw[index] >= '0' && raw[index] <= '9') {
                    fraction = fraction * 10 + size_t(raw[index] - '0');
                    ++count;
                    ++index;
                }
                if (count == 0) {
                    index = dot;
                } else {
                    for (int pad = count; pad < 3; ++pad)
                        fraction *= 10;
                }
            }
            if (index >= raw.size() || raw[index] != ']') {
                text.append(raw.substr(cursor, open - cursor + 1));
                cursor = open + 1;
                continue;
            }
            ++index;
            stamps.push_back(int64_t(minutes) * 60000 + int64_t(seconds) * 1000 + int64_t(fraction));
            text.append(raw.substr(cursor, open - cursor));
            cursor = index;
        }
        string clean = trimText(text);
        if (!stamps.empty() && !clean.empty())
            for (int64_t stamp : stamps)
                lines.push_back({stamp, clean});
        if (lineEnd == source.size())
            break;
        lineStart = lineEnd + 1;
    }
    stable_sort(lines.begin(), lines.end(), [](const auto &a, const auto &b) { return a.timeMs < b.timeMs; });
    return lines;
}

int64_t clampInt64(double value) {
    if (!isfinite(value))
        return 0;
    if (value <= 0)
        return 0;
    if (value >= double(numeric_limits<int64_t>::max()))
        return numeric_limits<int64_t>::max();
    return static_cast<int64_t>(llround(value));
}

} // namespace

Lyrics::Lyrics() {
    string disable = trimText(g_getenv("AFLOAT_NETEASE_WEB_LYRICS_DISABLE") ? g_getenv("AFLOAT_NETEASE_WEB_LYRICS_DISABLE") : "");
    disabled_ = disable == "1";
    if (disabled_) {
        trace("lyrics_bridge", "state=disabled");
        return;
    }
    if (!g_file_test(resources::lyricsBridge().c_str(), G_FILE_TEST_IS_REGULAR)) {
        missing_ = true;
        trace("lyrics_bridge_unavailable", "reason=script");
        return;
    }
    if (!g_find_program_in_path("python3")) {
        missing_ = true;
        trace("lyrics_bridge_unavailable", "reason=python3");
    }
}

Lyrics::~Lyrics() { stop(); }

bool Lyrics::active() const {
    return !songId_.empty() || !title_.empty() || !artist_.empty() || !rawLyric_.empty() ||
           !translatedLyric_.empty() || !currentLyric_.empty() || !nextLyric_.empty() ||
           !currentTranslatedLyric_.empty() || !nextTranslatedLyric_.empty();
}

bool Lyrics::shouldUseMediaTimeline(const Playback &pb) const {
    return pb.hasPlayer && trackMetadataMatches(title_, artist_, pb.title, pb.artist);
}

bool Lyrics::bound(const Playback &pb) const {
    if (!pb.hasPlayer || pb.title.empty())
        return true;
    return trackMetadataMatches(title_, artist_, pb.title, pb.artist);
}

void Lyrics::start(int64_t nowMs) {
    if (disabled_ || missing_ || pid_ != 0 || fd_ >= 0)
        return;
    if (nextStartMs_ != 0 && nowMs < nextStartMs_)
        return;
    spawn(nowMs);
}

bool Lyrics::spawn(int64_t nowMs) {
    const string &script = resources::lyricsBridge();
    const char *argv[] = {"python3", "-B", script.c_str(), nullptr};
    GError *error = nullptr;
    GPid child = 0;
    gint outFd = -1;
    const gboolean ok = g_spawn_async_with_pipes(
        nullptr, const_cast<gchar **>(argv), nullptr,
        GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDIN_FROM_DEV_NULL |
                    G_SPAWN_STDERR_TO_DEV_NULL),
        [](gpointer) { prctl(PR_SET_PDEATHSIG, SIGTERM); }, nullptr, &child, nullptr, &outFd, nullptr, &error);
    if (!ok) {
        trace("lyrics_bridge_failed", "reason=spawn code=%d", error ? int(error->code) : 0);
        if (error)
            g_error_free(error);
        fastFailures_ = min(fastFailures_ + 1, 4);
        nextStartMs_ = nowMs + min<int64_t>(1000LL << fastFailures_, kMaxRestartDelayMs);
        return false;
    }
    if (outFd >= 0) {
        int flags = fcntl(outFd, F_GETFL, 0);
        if (flags >= 0)
            fcntl(outFd, F_SETFL, flags | O_NONBLOCK);
        fcntl(outFd, F_SETFD, FD_CLOEXEC);
    }
    pid_ = int(child);
    fd_ = outFd;
    buffer_.clear();
    lastStartMs_ = nowMs;
    nextStartMs_ = 0;
    const char *port = g_getenv("AFLOAT_NETEASE_WEB_LYRICS_PORT");
    trace("lyrics_bridge_start", "pid=%d port=%s", pid_, port && *port ? port : "18765");
    return true;
}

void Lyrics::stop() {
    if (fd_ >= 0) {
        close(fd_);
        fd_ = -1;
    }
    if (pid_ > 0) {
        kill(pid_, SIGTERM);
        int status = 0;
        bool reaped = false;
        for (int attempt = 0; attempt < 50; ++attempt) {
            pid_t result = waitpid(pid_, &status, WNOHANG);
            if (result == pid_ || (result < 0 && errno == ECHILD)) {
                reaped = true;
                break;
            }
            g_usleep(10000);
        }
        if (!reaped) {
            kill(pid_, SIGKILL);
            waitpid(pid_, &status, 0);
        }
        pid_ = 0;
    }
    buffer_.clear();
}

void Lyrics::drain(int64_t nowMs) {
    if (fd_ < 0)
        return;
    char chunk[8192];
    while (true) {
        ssize_t count = ::read(fd_, chunk, sizeof chunk);
        if (count > 0) {
            buffer_.append(chunk, size_t(count));
            if (buffer_.size() > kMaxBufferBytes) {
                size_t newline = buffer_.rfind('\n');
                buffer_ = newline == string::npos ? string{} : buffer_.substr(newline + 1);
            }
            size_t position;
            while ((position = buffer_.find('\n')) != string::npos) {
                string line = buffer_.substr(0, position);
                buffer_.erase(0, position + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (!line.empty())
                    handleLine(line, nowMs);
            }
            continue;
        }
        if (count == 0) {
            close(fd_);
            fd_ = -1;
            break;
        }
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            break;
        close(fd_);
        fd_ = -1;
        break;
    }
}

void Lyrics::handleLine(string_view line, int64_t nowMs) {
    auto data = nlohmann::json::parse(line, nullptr, false);
    if (data.is_discarded() || !data.is_object()) {
        if (!warnedLine_) {
            warnedLine_ = true;
            trace("lyrics_bridge_ignored", "reason=parse");
        }
        return;
    }
    // Helper status lines (ready / ipcReady / takeover) carry no session state.
    const bool hasState = data.contains("playbackState") || data.contains("rawLyric") || data.contains("translatedLyric") ||
                          data.contains("songId") || data.contains("title") || data.contains("artist");
    if (!hasState)
        return;
    applyPayload(data, nowMs);
}

void Lyrics::resetState() {
    songId_.clear();
    title_.clear();
    artist_.clear();
    artUrl_.clear();
    playbackState_ = "stopped";
    progress_ = 0;
    durationMs_ = positionMs_ = 0;
    rawLyric_.clear();
    translatedLyric_.clear();
    currentLyric_.clear();
    nextLyric_.clear();
    currentTranslatedLyric_.clear();
    nextTranslatedLyric_.clear();
    currentIndex_ = nextIndex_ = currentTranslatedIndex_ = nextTranslatedIndex_ = -1;
    hasLyrics_ = false;
    lines_.clear();
    translatedLines_.clear();
    lastPayloadSignature_.clear();
    lastUpdateMs_ = 0;
    positionAnchorMs_ = 0;
    displayLyric_.clear();
    displayNextLyric_.clear();
    dirty_ = true;
    bound_ = true;
}

void Lyrics::parseLyrics() {
    lines_ = parseLines(rawLyric_);
    translatedLines_ = parseLines(translatedLyric_);
}

void Lyrics::applyPayload(const nlohmann::json &payload, int64_t nowMs) {
    string nextSongId = textField(payload, "songId");
    if (nextSongId.empty())
        nextSongId = textField(payload, "id");
    const string nextTitle = textField(payload, "title");
    const string nextArtist = textField(payload, "artist");
    string nextArtUrl = textField(payload, "artUrl");
    if (nextArtUrl.empty())
        nextArtUrl = textField(payload, "coverUrl");
    if (nextArtUrl.empty())
        nextArtUrl = textField(payload, "trackArtUrl");
    nextArtUrl = normalizeArtworkUrl(nextArtUrl);
    const string nextPlaybackState = normalizePlaybackState(textField(payload, "playbackState"));
    const double nextProgress = clamp(numberField(payload, "progress", 0.0), 0.0, 1.0);
    double durationValue = numberField(payload, "durationMs", numeric_limits<double>::quiet_NaN());
    if (!isfinite(durationValue))
        durationValue = numberField(payload, "duration", 0.0);
    const int64_t nextDurationMs = clampInt64(max(0.0, durationValue));
    const double positionRaw = numberField(payload, "positionMs", numeric_limits<double>::quiet_NaN());
    const int64_t nextPositionMs =
        isfinite(positionRaw) ? clampInt64(max(0.0, positionRaw))
                              : (nextDurationMs > 0 ? clampInt64(nextProgress * double(nextDurationMs)) : 0);
    string nextRawLyric = textField(payload, "rawLyric");
    if (nextRawLyric.empty())
        nextRawLyric = textField(payload, "lyric");
    string nextTranslatedLyric = textField(payload, "translatedLyric");
    if (nextTranslatedLyric.empty())
        nextTranslatedLyric = textField(payload, "tlyric");

    // Multi-tab arbitration: while a track is actively playing here, a
    // paused/stopped payload for a different track must not evict the session.
    const bool incomingTrackDiffers =
        nextSongId != "" && songId_ != ""
            ? nextSongId != songId_
            : ((nextTitle != "" || nextArtist != "") &&
               !trackMetadataMatches(nextTitle, nextArtist, title_, artist_));
    if (incomingTrackDiffers && playbackState_ == "playing" && nextPlaybackState != "playing") {
        trace("lyrics_ignored", "reason=background-track");
        return;
    }

    const bool hasSessionContent = hasLyrics_ || !rawLyric_.empty() || !translatedLyric_.empty();
    const bool emptyMetadataPayload = nextSongId.empty() && nextTitle.empty() && nextArtist.empty();
    const bool pauseSessionGap = hasSessionContent && emptyMetadataPayload && nextRawLyric.empty() &&
                                 nextTranslatedLyric.empty() && nextPlaybackState == "paused";
    const bool currentSession = !songId_.empty() || !rawLyric_.empty() || !translatedLyric_.empty() ||
                                !currentLyric_.empty() || !nextLyric_.empty() || !currentTranslatedLyric_.empty() ||
                                !nextTranslatedLyric_.empty();
    const bool weakPayload = currentSession && nextSongId.empty() && nextRawLyric.empty() &&
                             nextTranslatedLyric.empty() && (!nextTitle.empty() || !nextArtist.empty());
    const bool metadataLooksSame =
        nextSongId.empty() && trackMetadataMatches(nextTitle, nextArtist, title_, artist_);
    const bool metadataLooksDifferent = nextSongId.empty() && (!nextTitle.empty() || !nextArtist.empty()) &&
                                        !trackMetadataMatches(nextTitle, nextArtist, title_, artist_);
    const bool sessionSeemsSame = (!nextSongId.empty() && nextSongId == songId_) ||
                                  (metadataLooksSame && hasSessionContent) || pauseSessionGap;
    const string resolvedSongId = !nextSongId.empty() ? nextSongId : (sessionSeemsSame ? songId_ : "");
    const string resolvedTitle = !nextTitle.empty() ? nextTitle : (sessionSeemsSame ? title_ : "");
    const string resolvedArtist = !nextArtist.empty() ? nextArtist : (sessionSeemsSame ? artist_ : "");
    const string resolvedArtUrl = !nextArtUrl.empty() ? nextArtUrl : (sessionSeemsSame ? artUrl_ : "");
    const bool preserveLyricsPayload =
        sessionSeemsSame && !metadataLooksDifferent && nextRawLyric.empty() && nextTranslatedLyric.empty();
    const string resolvedRawLyric =
        !nextRawLyric.empty() ? nextRawLyric : (preserveLyricsPayload ? rawLyric_ : "");
    const string resolvedTranslatedLyric =
        !nextTranslatedLyric.empty() ? nextTranslatedLyric : (preserveLyricsPayload ? translatedLyric_ : "");
    const bool hasTimeline = durationMs_ > 0 || positionMs_ > 0;
    const bool invalidTimeline = nextDurationMs == 0 && nextPositionMs == 0;
    const bool preserveTimeline = sessionSeemsSame && hasTimeline && invalidTimeline;
    const bool pauseTimelineRegression = sessionSeemsSame && positionMs_ > 0 && nextPlaybackState == "paused" &&
                                         nextPositionMs == 0 && nextPositionMs < positionMs_;
    const bool preservePlaybackState =
        sessionSeemsSame && playbackState_ != "stopped" && nextPlaybackState == "stopped";
    const bool shouldPreserveCurrent =
        currentSession && nextSongId.empty() && nextRawLyric.empty() && nextTranslatedLyric.empty() &&
        (playbackState_ != "stopped" || nextPlaybackState != "stopped");
    const bool preserveCurrentSession =
        shouldPreserveCurrent && (weakPayload || metadataLooksDifferent || pauseSessionGap);
    const string resolvedPlaybackState =
        (preserveCurrentSession || preserveTimeline || preservePlaybackState) ? playbackState_ : nextPlaybackState;
    const bool preserveTimelinePosition = preserveCurrentSession || preserveTimeline || pauseTimelineRegression;
    const double resolvedProgress = preserveTimelinePosition ? progress_ : nextProgress;
    const int64_t resolvedDurationMs = preserveTimelinePosition ? durationMs_ : nextDurationMs;
    const int64_t resolvedPositionMs = preserveTimelinePosition ? positionMs_ : nextPositionMs;
    const string signature = resolvedSongId + "|" + resolvedTitle + "|" + resolvedArtist + "|" + resolvedArtUrl + "|" +
                             resolvedPlaybackState + "|" + to_string(resolvedPositionMs) + "|" +
                             to_string(resolvedDurationMs) + "|" + resolvedRawLyric + "|" + resolvedTranslatedLyric;

    songId_ = preserveCurrentSession ? songId_ : resolvedSongId;
    title_ = preserveCurrentSession ? title_ : resolvedTitle;
    artist_ = preserveCurrentSession ? artist_ : resolvedArtist;
    artUrl_ = preserveCurrentSession ? artUrl_ : resolvedArtUrl;
    playbackState_ = resolvedPlaybackState;
    progress_ = resolvedProgress;
    durationMs_ = resolvedDurationMs;
    positionMs_ = resolvedPositionMs;
    rawLyric_ = preserveCurrentSession ? rawLyric_ : resolvedRawLyric;
    translatedLyric_ = preserveCurrentSession ? translatedLyric_ : resolvedTranslatedLyric;
    lastUpdateMs_ = nowMs;
    if (!(preserveTimeline || pauseTimelineRegression))
        positionAnchorMs_ = lastUpdateMs_;
    else if (playbackState_ == "playing" && positionAnchorMs_ <= 0)
        positionAnchorMs_ = lastUpdateMs_;

    if (signature == lastPayloadSignature_)
        return;
    lastPayloadSignature_ = signature;
    parseLyrics();
    dirty_ = true;
    trace("lyrics_payload", "title=%s playing=%d lyric=%d trans=%d duration=%lld", title_.c_str(),
          playbackState_ == "playing" ? 1 : 0, !rawLyric_.empty() ? 1 : 0, !translatedLyric_.empty() ? 1 : 0,
          (long long)durationMs_);
}

void Lyrics::clearIfStale(const Playback &pb, int64_t nowMs) {
    if (lastUpdateMs_ == 0 || nowMs - lastUpdateMs_ <= kStaleTimeoutMs)
        return;
    // A paused session stops emitting payloads; silence alone must not wipe it.
    if (playbackState_ == "paused")
        return;
    // Suspended by another playing player: keep the session for when it returns.
    if (!bound(pb) && pb.hasPlayer && pb.playing)
        return;
    // The active MPRIS player corroborates the same track still playing.
    if (shouldUseMediaTimeline(pb) && pb.playing)
        return;
    resetState();
    trace("lyrics_stale", "cleared=1");
}

int64_t Lyrics::effectivePositionMs(const Playback &pb, int64_t nowMs) const {
    if (shouldUseMediaTimeline(pb)) {
        const int64_t mediaPosition = max<int64_t>(0, pb.positionMs);
        const int64_t resolved = max<int64_t>(0, max(positionMs_, mediaPosition));
        if (durationMs_ <= 0)
            return resolved;
        return min(durationMs_, resolved);
    }
    if (playbackState_ != "playing")
        return max<int64_t>(0, positionMs_);
    const int64_t anchor = positionAnchorMs_ > 0 ? positionAnchorMs_ : lastUpdateMs_;
    const int64_t elapsed = anchor > 0 ? max<int64_t>(0, nowMs - anchor) : 0;
    const int64_t next = max<int64_t>(0, positionMs_ + elapsed);
    if (durationMs_ <= 0)
        return next;
    return min(durationMs_, next);
}

void Lyrics::syncWindow(const Playback &pb, int64_t nowMs) {
    const bool nowBound = bound(pb);
    // Suspended session: while another player is actively playing, keep the
    // fetched lyrics but show nothing.
    if (!nowBound && pb.hasPlayer && pb.playing) {
        currentLyric_.clear();
        nextLyric_.clear();
        currentIndex_ = nextIndex_ = -1;
        currentTranslatedLyric_.clear();
        nextTranslatedLyric_.clear();
        currentTranslatedIndex_ = nextTranslatedIndex_ = -1;
        bound_ = nowBound;
        lastCursorMs_ = 0;
        lastSyncMs_ = nowMs;
        return;
    }
    const int64_t cursor = effectivePositionMs(pb, nowMs);
    auto locate = [cursor](const vector<Line> &lines, string &current, string &next, int &currentIndex,
                           int &nextIndex) {
        current.clear();
        next.clear();
        currentIndex = nextIndex = -1;
        for (int index = 0; index < int(lines.size()); ++index) {
            const auto &line = lines[index];
            if (line.timeMs <= cursor) {
                current = line.text;
                currentIndex = index;
                continue;
            }
            next = line.text;
            nextIndex = index;
            break;
        }
    };
    locate(lines_, currentLyric_, nextLyric_, currentIndex_, nextIndex_);
    locate(translatedLines_, currentTranslatedLyric_, nextTranslatedLyric_, currentTranslatedIndex_,
           nextTranslatedIndex_);
    hasLyrics_ = !currentLyric_.empty() || !nextLyric_.empty() || !currentTranslatedLyric_.empty() ||
                 !nextTranslatedLyric_.empty() || !rawLyric_.empty() || !translatedLyric_.empty();
    progress_ = durationMs_ > 0 ? clamp(double(cursor) / double(durationMs_), 0.0, 1.0) : 0.0;
    bound_ = nowBound;
    lastCursorMs_ = cursor;
    lastSyncMs_ = nowMs;
}

void Lyrics::update(const Playback &pb, int64_t nowMs, bool preferTranslated) {
    if (!disabled_ && !missing_ && pid_ == 0 && (nextStartMs_ == 0 || nowMs >= nextStartMs_))
        start(nowMs);
    if (pid_ > 0) {
        int status = 0;
        pid_t result = waitpid(pid_, &status, WNOHANG);
        if (result == pid_ || (result < 0 && errno == ECHILD)) {
            const bool ranLong = lastStartMs_ > 0 && nowMs - lastStartMs_ >= kFastFailureWindowMs;
            fastFailures_ = ranLong ? 0 : min(fastFailures_ + 1, 4);
            const int64_t delay = min<int64_t>(1000LL << fastFailures_, kMaxRestartDelayMs);
            nextStartMs_ = nowMs + delay;
            trace("lyrics_bridge_exit", "status=%d retry_ms=%d", status, (int)delay);
            if (fd_ >= 0) {
                close(fd_);
                fd_ = -1;
            }
            pid_ = 0;
            buffer_.clear();
        }
    }
    if (lastUpdateMs_ != 0)
        clearIfStale(pb, nowMs);
    const int64_t cursor = effectivePositionMs(pb, nowMs);
    const bool nowBound = bound(pb);
    bool due = dirty_ || nowBound != bound_;
    if (!due && playbackState_ == "playing") {
        if (nowMs - lastSyncMs_ >= 200)
            due = true;
    } else if (!due && cursor != lastCursorMs_) {
        due = true;
    }
    if (due) {
        dirty_ = false;
        syncWindow(pb, nowMs);
    }
    const string nextDisplay = displayLine(currentLyric_, currentTranslatedLyric_, preferTranslated);
    const string nextDisplayNext = displayLine(nextLyric_, nextTranslatedLyric_, preferTranslated);
    displayLyric_ = nextDisplay;
    displayNextLyric_ = nextDisplayNext;
}
