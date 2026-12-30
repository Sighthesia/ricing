#include "wallpaper_catalog.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <numeric>
#include <random>
#include <sys/eventfd.h>
#include <unistd.h>
#include <unordered_set>

namespace fs = std::filesystem;
using namespace std;

namespace {

constexpr size_t kMaxWallpaperEntries = 2000;
constexpr int kMaxScanDepth = 4;

string homeDir() {
    const char *home = g_getenv("HOME");
    if (!home || !*home)
        home = g_get_home_dir();
    return home ? string(home) : string{};
}

string asciiLower(string_view s) {
    string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(char(g_ascii_tolower(c)));
    return out;
}

string foldUtf8(const string &text) {
    g_autofree gchar *down = g_utf8_strdown(text.c_str(), -1);
    return down ? string(down) : asciiLower(text);
}

string naturalSortKey(const string &text) {
    g_autofree gchar *down = g_utf8_strdown(text.c_str(), -1);
    const char *src = down ? down : text.c_str();
    g_autofree gchar *key = g_utf8_collate_key_for_filename(src, -1);
    return key ? string(key) : string(src);
}

uint16_t readBE16(const uint8_t *p) { return uint16_t((uint16_t(p[0]) << 8) | uint16_t(p[1])); }
uint32_t readBE32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
uint16_t readLE16(const uint8_t *p) { return uint16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8)); }
uint32_t readLE32(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
uint32_t readLE24(const uint8_t *p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16); }

bool probePng(const uint8_t *buf, size_t n, int &w, int &h) {
    if (n < 24)
        return false;
    static constexpr uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (memcmp(buf, sig, 8) != 0)
        return false;
    if (memcmp(buf + 12, "IHDR", 4) != 0)
        return false;
    const uint32_t width = readBE32(buf + 16);
    const uint32_t height = readBE32(buf + 20);
    if (width == 0 || height == 0 || width > 65535 || height > 65535)
        return false;
    w = int(width);
    h = int(height);
    return true;
}

bool probeGif(const uint8_t *buf, size_t n, int &w, int &h) {
    if (n < 10)
        return false;
    if (memcmp(buf, "GIF87a", 6) != 0 && memcmp(buf, "GIF89a", 6) != 0)
        return false;
    const int width = int(readLE16(buf + 6));
    const int height = int(readLE16(buf + 8));
    if (width <= 0 || height <= 0)
        return false;
    w = width;
    h = height;
    return true;
}

bool probeBmp(const uint8_t *buf, size_t n, int &w, int &h) {
    if (n < 26 || buf[0] != 'B' || buf[1] != 'M')
        return false;
    const uint32_t dibSize = readLE32(buf + 14);
    int width = 0, height = 0;
    if (dibSize == 12 && n >= 22) {
        width = int(readLE16(buf + 18));
        height = int(readLE16(buf + 20));
    } else if (dibSize >= 40) {
        width = int(int32_t(readLE32(buf + 18)));
        height = int(int32_t(readLE32(buf + 22)));
        if (height < 0)
            height = -height;
    }
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535)
        return false;
    w = width;
    h = height;
    return true;
}

bool probeWebp(const uint8_t *buf, size_t n, int &w, int &h) {
    if (n < 30 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WEBP", 4) != 0)
        return false;
    if (memcmp(buf + 12, "VP8X", 4) == 0 && n >= 30) {
        w = int(readLE24(buf + 24) + 1);
        h = int(readLE24(buf + 27) + 1);
        return w > 0 && h > 0;
    }
    if (memcmp(buf + 12, "VP8L", 4) == 0 && n >= 25 && buf[20] == 0x2F) {
        const uint32_t bits = readLE32(buf + 21);
        w = int((bits & 0x3FFFU) + 1);
        h = int(((bits >> 14) & 0x3FFFU) + 1);
        return w > 0 && h > 0;
    }
    if (memcmp(buf + 12, "VP8 ", 4) == 0 && n >= 30 && buf[23] == 0x9D && buf[24] == 0x01 && buf[25] == 0x2A) {
        w = int(readLE16(buf + 26) & 0x3FFFU);
        h = int(readLE16(buf + 28) & 0x3FFFU);
        return w > 0 && h > 0;
    }
    return false;
}

bool probeJpeg(ifstream &stream, const uint8_t *head, size_t headN, int &w, int &h) {
    if (headN < 4 || head[0] != 0xFF || head[1] != 0xD8)
        return false;
    // Scan markers across up to 256 KB (covers large EXIF/ICC/XMP headers).
    vector<uint8_t> buf(head, head + headN);
    if (stream.good()) {
        constexpr size_t kMaxScan = 256 * 1024;
        if (buf.size() < kMaxScan) {
            const size_t oldSize = buf.size();
            buf.resize(kMaxScan);
            stream.read(reinterpret_cast<char *>(buf.data() + oldSize), streamsize(kMaxScan - oldSize));
            buf.resize(oldSize + size_t(max<streamsize>(0, stream.gcount())));
        }
    }
    size_t i = 2;
    const size_t n = buf.size();
    while (i + 4 < n) {
        if (buf[i] != 0xFF) {
            ++i;
            continue;
        }
        while (i < n && buf[i] == 0xFF)
            ++i;
        if (i >= n)
            break;
        const uint8_t marker = buf[i++];
        if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
            continue;
        if (marker == 0xD9 || marker == 0xDA)
            break;
        if (i + 2 > n)
            break;
        const uint16_t segLen = readBE16(buf.data() + i);
        if (segLen < 2 || i + segLen > n)
            break;
        const bool isSof = (marker >= 0xC0 && marker <= 0xC3) || (marker >= 0xC5 && marker <= 0xC7) ||
                           (marker >= 0xC9 && marker <= 0xCB) || (marker >= 0xCD && marker <= 0xCF);
        if (isSof && segLen >= 7) {
            const int height = int(readBE16(buf.data() + i + 3));
            const int width = int(readBE16(buf.data() + i + 5));
            if (width > 0 && height > 0) {
                w = width;
                h = height;
                return true;
            }
            return false;
        }
        i += segLen;
    }
    return false;
}

string formatAspect(int w, int h) {
    if (w <= 0 || h <= 0)
        return {};
    const float r = float(w) / float(h);
    struct Preset {
        float ratio;
        const char *label;
    };
    static constexpr Preset presets[] = {
        {32.f / 9.f, "32:9"},   {3440.f / 1440.f, "21:9"}, {21.f / 9.f, "21:9"}, {16.f / 9.f, "16:9"},
        {16.f / 10.f, "16:10"}, {3.f / 2.f, "3:2"},        {4.f / 3.f, "4:3"},   {5.f / 4.f, "5:4"},
        {1.f, "1:1"},           {4.f / 5.f, "4:5"},        {3.f / 4.f, "3:4"},   {2.f / 3.f, "2:3"},
        {10.f / 16.f, "10:16"}, {9.f / 16.f, "9:16"},      {9.f / 21.f, "9:21"},
    };
    for (const auto &p : presets)
        if (fabsf(r - p.ratio) / p.ratio <= 0.015f)
            return p.label;
    const int g = std::gcd(w, h);
    const int rw = w / g, rh = h / g;
    if (rw <= 32 && rh <= 32)
        return to_string(rw) + ":" + to_string(rh);
    char buf[24];
    if (r >= 1.f)
        snprintf(buf, sizeof(buf), "%.2f:1", r);
    else
        snprintf(buf, sizeof(buf), "1:%.2f", 1.f / r);
    return buf;
}

void writeWake(int fd) {
    if (fd >= 0) {
        const uint64_t one = 1;
        [[maybe_unused]] const auto r = write(fd, &one, sizeof(one));
    }
}

void drainWake(int fd) {
    if (fd >= 0) {
        uint64_t v = 0;
        while (read(fd, &v, sizeof(v)) > 0) {
        }
    }
}

} // namespace

namespace wallpaper_util {

string normalizeUserPath(string_view raw) {
    size_t start = 0;
    size_t end = raw.size();
    while (start < end && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\r' || raw[start] == '\n'))
        ++start;
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t' || raw[end - 1] == '\r' || raw[end - 1] == '\n'))
        --end;
    string text(raw.substr(start, end - start));
    if (text.size() >= 2 &&
        ((text.front() == '"' && text.back() == '"') || (text.front() == '\'' && text.back() == '\''))) {
        text = text.substr(1, text.size() - 2);
    }
    if (text.starts_with("file://")) {
        g_autofree gchar *decoded = g_filename_from_uri(text.c_str(), nullptr, nullptr);
        if (decoded && *decoded)
            text = decoded;
    }
    if (!text.empty() && text[0] == '~') {
        const string home = homeDir();
        if (!home.empty()) {
            if (text == "~")
                text = home;
            else if (text.size() > 1 && text[1] == '/')
                text = home + text.substr(1);
        }
    }
    while (text.size() > 1 && text.back() == '/')
        text.pop_back();
    return text;
}

string shortenHomePath(string_view path) {
    if (path.empty())
        return {};
    const string home = homeDir();
    if (!home.empty()) {
        if (path == home)
            return "~";
        if (path.size() > home.size() && path.starts_with(home) && path[home.size()] == '/')
            return "~" + string(path.substr(home.size()));
    }
    return string(path);
}

bool isSupportedWallpaperExtension(string_view path) {
    const size_t dot = path.rfind('.');
    if (dot == string_view::npos || dot + 1 >= path.size())
        return false;
    const size_t slash = path.rfind('/');
    if (slash != string_view::npos && dot < slash)
        return false;
    const string ext = asciiLower(path.substr(dot));
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".gif" ||
           ext == ".jxl" || ext == ".avif" || ext == ".heic" || ext == ".heif";
}

string resolveWallpaperDirectory(string_view configuredDir, string_view currentWallpaperPath) {
    error_code ec;
    const string explicitDir = normalizeUserPath(configuredDir);
    if (!explicitDir.empty() && fs::is_directory(explicitDir, ec))
        return explicitDir;

    const string curWp = normalizeUserPath(currentWallpaperPath);
    if (!curWp.empty()) {
        const fs::path parent = fs::path(curWp).parent_path();
        if (!parent.empty() && fs::is_directory(parent, ec))
            return parent.string();
    }

    const string home = homeDir();
    if (!home.empty()) {
        const fs::path h(home);
        for (const char *rel : {"Pictures/wallpapers", "Pictures/Wallpapers", "Wallpapers", "wallpapers", "Pictures"}) {
            const fs::path cand = h / rel;
            if (fs::is_directory(cand, ec))
                return cand.string();
        }
    }
    return explicitDir;
}

bool probeImageDimensions(const string &path, int &width, int &height) {
    width = height = 0;
    ifstream stream(path, ios::binary);
    if (!stream)
        return false;
    uint8_t head[64]{};
    stream.read(reinterpret_cast<char *>(head), sizeof(head));
    const size_t n = size_t(max<streamsize>(0, stream.gcount()));
    if (n < 10)
        return false;
    if (probePng(head, n, width, height))
        return true;
    if (probeWebp(head, n, width, height))
        return true;
    if (probeGif(head, n, width, height))
        return true;
    if (probeBmp(head, n, width, height))
        return true;
    if (probeJpeg(stream, head, n, width, height))
        return true;
    return false;
}

string formatWallpaperDims(int width, int height) {
    if (width <= 0 || height <= 0)
        return {};
    const string ratio = formatAspect(width, height);
    return to_string(width) + "×" + to_string(height) + (ratio.empty() ? "" : " · " + ratio);
}

string formatFileSize(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL)
        snprintf(buf, sizeof(buf), "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024ULL)
        snprintf(buf, sizeof(buf), "%.0f KB", double(bytes) / 1024.0);
    else
        snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

string normalizeSortMode(string_view mode) {
    const string low = asciiLower(mode);
    if (low == "mtime" || low == "size")
        return low;
    return "name";
}

string stepWallpaperPath(const vector<Entry> &entries, string_view currentPath, int delta) {
    if (entries.empty())
        return {};
    if (entries.size() == 1)
        return entries[0].path;
    int idx = -1;
    for (int i = 0; i < int(entries.size()); ++i) {
        if (entries[size_t(i)].path == currentPath) {
            idx = i;
            break;
        }
    }
    const int n = int(entries.size());
    if (idx < 0)
        return delta < 0 ? entries.back().path : entries.front().path;
    const int next = ((idx + delta) % n + n) % n;
    return entries[size_t(next)].path;
}

string pickRandomWallpaperPath(const vector<Entry> &entries, string_view currentPath, uint64_t seed) {
    if (entries.empty())
        return {};
    if (entries.size() == 1)
        return entries[0].path;
    vector<size_t> candidates;
    candidates.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].path != currentPath)
            candidates.push_back(i);
    if (candidates.empty())
        return entries[0].path;
    mt19937_64 rng(seed);
    uniform_int_distribution<size_t> dist(0, candidates.size() - 1);
    return entries[candidates[dist(rng)]].path;
}

} // namespace wallpaper_util

WallpaperCatalog::WallpaperCatalog() {
    wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker_ = thread([this] { workerLoop(); });
}

WallpaperCatalog::~WallpaperCatalog() {
    {
        lock_guard lock(jobMutex_);
        stopping_ = true;
        pendingJob_.reset();
    }
    jobCv_.notify_all();
    if (worker_.joinable())
        worker_.join();
    if (wakeFd_ >= 0)
        close(wakeFd_);
}

void WallpaperCatalog::configure(const string &configuredDir, const string &currentWallpaperPath, bool recursive,
                                 const string &sortMode) {
    const string normSort = wallpaper_util::normalizeSortMode(sortMode);
    const string nextResolved = wallpaper_util::resolveWallpaperDirectory(configuredDir, currentWallpaperPath);
    const bool same = configuredOnce_ && reqConfiguredDir_ == configuredDir &&
                      reqCurrentWallpaper_ == currentWallpaperPath && reqRecursive_ == recursive &&
                      reqSortMode_ == normSort && resolvedDir_ == nextResolved;
    reqConfiguredDir_ = configuredDir;
    reqCurrentWallpaper_ = currentWallpaperPath;
    reqRecursive_ = recursive;
    reqSortMode_ = normSort;
    if (same)
        return;
    configuredOnce_ = true;
    enqueue(false);
}

void WallpaperCatalog::refresh() {
    configuredOnce_ = true;
    enqueue(true);
}

void WallpaperCatalog::enqueue(bool /*force*/) {
    const uint64_t gen = ++requestGeneration_;
    scanning_ = true;
    {
        lock_guard lock(jobMutex_);
        if (stopping_)
            return;
        pendingJob_ = Job{reqConfiguredDir_, reqCurrentWallpaper_, reqRecursive_, reqSortMode_, gen};
    }
    jobCv_.notify_all();
}

void WallpaperCatalog::workerLoop() {
    for (;;) {
        Job job;
        {
            unique_lock lock(jobMutex_);
            jobCv_.wait(lock, [&] { return stopping_ || pendingJob_.has_value(); });
            if (stopping_)
                return;
            job = std::move(*pendingJob_);
            pendingJob_.reset();
        }

        Publish result;
        result.generation = job.generation;
        result.sortMode = job.sortMode;
        result.recursive = job.recursive;
        result.resolvedDir = wallpaper_util::resolveWallpaperDirectory(job.configuredDir, job.currentWallpaper);

        error_code ec;
        if (result.resolvedDir.empty()) {
            result.error = "未找到壁纸目录";
        } else if (!fs::is_directory(result.resolvedDir, ec)) {
            result.error = "壁纸目录不存在：" + wallpaper_util::shortenHomePath(result.resolvedDir);
        } else {
            const fs::path rootPath(result.resolvedDir);
            unordered_set<string> visitedDirs;
            if (const auto canonRoot = fs::weakly_canonical(rootPath, ec); !ec)
                visitedDirs.insert(canonRoot.string());

            auto scanDir = [&](auto &&self, const fs::path &dir, const string &relPrefix, int depth) -> void {
                if (result.entries.size() >= kMaxWallpaperEntries)
                    return;
                error_code itEc;
                for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, itEc), end;
                     !itEc && it != end; it.increment(itEc)) {
                    if (result.entries.size() >= kMaxWallpaperEntries ||
                        requestGeneration_.load() != job.generation)
                        return;
                    const fs::path p = it->path();
                    const string fname = p.filename().string();
                    if (fname.empty() || fname[0] == '.')
                        continue;

                    error_code stEc;
                    const bool isDir = fs::is_directory(p, stEc);
                    if (!stEc && isDir) {
                        if (job.recursive && depth < kMaxScanDepth) {
                            error_code cEc;
                            const auto canon = fs::weakly_canonical(p, cEc);
                            const string key = cEc ? p.string() : canon.string();
                            if (visitedDirs.insert(key).second) {
                                const string nextRel = relPrefix.empty() ? fname : (relPrefix + "/" + fname);
                                self(self, p, nextRel, depth + 1);
                            }
                        }
                        continue;
                    }

                    stEc.clear();
                    if (!fs::is_regular_file(p, stEc) || stEc)
                        continue;
                    if (!wallpaper_util::isSupportedWallpaperExtension(fname))
                        continue;

                    error_code szEc;
                    const uint64_t sz = fs::file_size(p, szEc);
                    if (szEc || sz == 0)
                        continue;

                    error_code tmEc;
                    int64_t mtime = 0;
                    const auto ftime = fs::last_write_time(p, tmEc);
                    if (!tmEc) {
                        const auto sysTime = chrono::clock_cast<chrono::system_clock>(ftime);
                        mtime = chrono::duration_cast<chrono::seconds>(sysTime.time_since_epoch()).count();
                    }

                    Entry entry;
                    entry.path = p.string();
                    entry.filename = fname;
                    entry.stem = p.stem().string();
                    entry.parentLabel = relPrefix;
                    entry.foldedSearch = foldUtf8(relPrefix.empty() ? fname : (relPrefix + " " + fname));
                    entry.sortKey = naturalSortKey(relPrefix.empty() ? fname : (relPrefix + "/" + fname));
                    entry.sizeBytes = sz;
                    entry.mtimeSec = mtime;
                    wallpaper_util::probeImageDimensions(entry.path, entry.width, entry.height);
                    result.entries.push_back(std::move(entry));
                }
            };

            scanDir(scanDir, rootPath, "", 0);

            if (requestGeneration_.load() == job.generation) {
                if (job.sortMode == "mtime") {
                    sort(result.entries.begin(), result.entries.end(), [](const Entry &a, const Entry &b) {
                        return a.mtimeSec != b.mtimeSec ? a.mtimeSec > b.mtimeSec : a.sortKey < b.sortKey;
                    });
                } else if (job.sortMode == "size") {
                    sort(result.entries.begin(), result.entries.end(), [](const Entry &a, const Entry &b) {
                        return a.sizeBytes != b.sizeBytes ? a.sizeBytes > b.sizeBytes : a.sortKey < b.sortKey;
                    });
                } else {
                    sort(result.entries.begin(), result.entries.end(), [](const Entry &a, const Entry &b) {
                        return a.sortKey < b.sortKey;
                    });
                }
            }
        }

        if (requestGeneration_.load() != job.generation)
            continue;

        {
            lock_guard lock(publishMutex_);
            publish_ = std::move(result);
            ++publishSeq_;
        }
        writeWake(wakeFd_);
    }
}

bool WallpaperCatalog::drain() {
    drainWake(wakeFd_);
    Publish result;
    bool have = false;
    {
        lock_guard lock(publishMutex_);
        if (publish_ && publishSeq_ != appliedSeq_) {
            result = std::move(*publish_);
            publish_.reset();
            appliedSeq_ = publishSeq_;
            have = true;
        }
    }
    if (!have)
        return false;
    if (result.generation != requestGeneration_.load())
        return false;
    scanning_ = false;
    loaded_ = true;
    resolvedDir_ = std::move(result.resolvedDir);
    sortMode_ = std::move(result.sortMode);
    recursive_ = result.recursive;
    error_ = std::move(result.error);
    entries_ = std::move(result.entries);
    ++revision_;
    return true;
}

const WallpaperCatalog::Entry *WallpaperCatalog::findByPath(string_view path) const {
    for (const auto &e : entries_)
        if (e.path == path)
            return &e;
    return nullptr;
}

int WallpaperCatalog::indexOfPath(string_view path) const {
    for (int i = 0; i < int(entries_.size()); ++i)
        if (entries_[size_t(i)].path == path)
            return i;
    return -1;
}

string WallpaperCatalog::nextPath(string_view currentPath) const {
    return wallpaper_util::stepWallpaperPath(entries_, currentPath, 1);
}

string WallpaperCatalog::prevPath(string_view currentPath) const {
    return wallpaper_util::stepWallpaperPath(entries_, currentPath, -1);
}

string WallpaperCatalog::randomPath(string_view currentPath) const {
    random_device rd;
    const uint64_t seed =
        (uint64_t(rd()) << 32) ^ uint64_t(chrono::steady_clock::now().time_since_epoch().count());
    return wallpaper_util::pickRandomWallpaperPath(entries_, currentPath, seed);
}
