#include "appearance_sources.h"
#include "resources.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_set>

namespace fs = std::filesystem;
using namespace std;

namespace {
string trim(string text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == string::npos)
        return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

string lower(string text) {
    for (char &c : text)
        c = char(g_ascii_tolower(static_cast<unsigned char>(c)));
    return text;
}

bool runFcList(const char *pattern, string &output) {
    vector<const gchar *> argv;
    if (pattern)
        argv = {"fc-list", pattern, "--format", "%{family}\\n", nullptr};
    else
        argv = {"fc-list", "--format", "%{family}\\n", nullptr};
    gchar *out = nullptr;
    gchar *err = nullptr;
    gint status = 0;
    GError *error = nullptr;
    const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr,
                                          GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out, &err, &status,
                                          &error);
    g_free(err);
    if (error)
        g_error_free(error);
    if (!spawned || status != 0) {
        g_free(out);
        return false;
    }
    output = out ? out : "";
    g_free(out);
    return true;
}

void splitFamilies(const string &text, vector<string> &out) {
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == string::npos)
            end = text.size();
        const string line = text.substr(start, end - start);
        if (!line.empty()) {
            size_t item = 0;
            while (item <= line.size()) {
                size_t comma = line.find(',', item);
                if (comma == string::npos)
                    comma = line.size();
                const string family = trim(line.substr(item, comma - item));
                if (!family.empty())
                    out.push_back(family);
                item = comma + 1;
            }
        }
        start = end + 1;
    }
}

string displayName(const string &name) {
    if (name == "Tokyo-Night")
        return "Tokyo Night";
    if (name == "Rosepine")
        return "Rose Pine";
    return name;
}

bool readJsonFile(const string &path, nlohmann::json &out) {
    ifstream stream(path);
    if (!stream)
        return false;
    auto parsed = nlohmann::json::parse(stream, nullptr, false);
    if (!parsed.is_object())
        return false;
    out = std::move(parsed);
    return true;
}

void writeWake(int fd) {
    if (fd >= 0) {
        const uint64_t one = 1;
        write(fd, &one, sizeof(one));
    }
}

void drainWake(int fd) {
    if (fd >= 0) {
        uint64_t value = 0;
        while (read(fd, &value, sizeof(value)) > 0) {
        }
    }
}
} // namespace

FontCatalog::FontCatalog() {
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker = thread([this] { workerLoop(); });
}

FontCatalog::~FontCatalog() {
    {
        lock_guard lock(mutex);
        stopping = true;
    }
    cv.notify_all();
    if (worker.joinable())
        worker.join();
    if (wakeFd >= 0)
        close(wakeFd);
}

void FontCatalog::ensureLoaded() {
    {
        lock_guard lock(mutex);
        if (requested || loaded_ || stopping)
            return;
        requested = true;
    }
    cv.notify_all();
}

void FontCatalog::workerLoop() {
    {
        unique_lock lock(mutex);
        cv.wait(lock, [&] { return requested || stopping; });
        if (stopping)
            return;
    }
    string allText, monoText;
    runFcList(nullptr, allText);
    runFcList(":mono", monoText);
    vector<string> allFamilies, monoFamilies;
    splitFamilies(allText, allFamilies);
    splitFamilies(monoText, monoFamilies);
    unordered_set<string> monoSet(monoFamilies.begin(), monoFamilies.end());
    unordered_set<string> seen;
    vector<string> sorted;
    for (const auto &name : allFamilies)
        if (seen.insert(name).second)
            sorted.push_back(name);
    sort(sorted.begin(), sorted.end(), [](const string &a, const string &b) {
        const string la = lower(a), lb = lower(b);
        return la == lb ? a < b : la < lb;
    });
    vector<string> mono;
    for (const auto &name : sorted) {
        if (monoSet.contains(name) || lower(name).find("mono") != string::npos)
            mono.push_back(name);
    }
    {
        lock_guard lock(publishMutex);
        pendingAll = std::move(sorted);
        pendingMono = std::move(mono);
        pending = true;
    }
    writeWake(wakeFd);
}

bool FontCatalog::drain() {
    drainWake(wakeFd);
    lock_guard lock(publishMutex);
    if (!pending)
        return false;
    all_ = std::move(pendingAll);
    mono_ = std::move(pendingMono);
    pending = false;
    loaded_ = true;
    return true;
}

void PresetCatalog::ensureLoaded() {
    if (loaded_)
        return;
    loaded_ = true;
    unordered_set<string> seen;
    auto scan = [&](const fs::path &dir) {
        error_code ec;
        if (!fs::is_directory(dir, ec))
            return;
        vector<fs::path> subdirs;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            error_code kindEc;
            if (it->is_directory(kindEc))
                subdirs.push_back(it->path());
        }
        sort(subdirs.begin(), subdirs.end());
        for (const auto &subdir : subdirs) {
            const string name = subdir.filename().string();
            if (name.empty() || name == "." || name == ".." || seen.contains(name))
                continue;
            error_code fec;
            const fs::path file = subdir / (name + ".json");
            if (!fs::is_regular_file(file, fec))
                continue;
            seen.insert(name);
            PresetEntry entry;
            entry.name = name;
            entry.display = displayName(name);
            entry.path = file.string();
            nlohmann::json doc;
            if (readJsonFile(entry.path, doc))
                parsePaletteDoc(doc, entry.dark, entry.light, entry.hasDark, entry.hasLight);
            entries_.push_back(std::move(entry));
        }
    };
    scan(resources::root() / "Assets/ColorScheme");
    if (const char *home = g_getenv("HOME"); home && *home)
        scan(fs::path(home) / ".config/afloat/colorschemes");
    else if (const char *homeDir = g_get_home_dir(); homeDir && *homeDir)
        scan(fs::path(homeDir) / ".config/afloat/colorschemes");
    sort(entries_.begin(), entries_.end(), [](const PresetEntry &a, const PresetEntry &b) {
        const string la = lower(a.display), lb = lower(b.display);
        return la == lb ? a.name < b.name : la < lb;
    });
}

LocationGeocoder::LocationGeocoder() {
    wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    worker = thread([this] { workerLoop(); });
}

LocationGeocoder::~LocationGeocoder() {
    {
        lock_guard lock(jobMutex);
        stopping = true;
        job.reset();
    }
    jobCv.notify_all();
    if (worker.joinable())
        worker.join();
    if (wakeFd_ >= 0)
        close(wakeFd_);
}

void LocationGeocoder::clearError() { error_.clear(); }

void LocationGeocoder::request(const string &rawCity) {
    const string city = trim(rawCity);
    const uint64_t generation = ++requestGeneration;
    error_.clear();
    lastOk_ = false;
    if (city.empty())
        return;
    {
        lock_guard lock(jobMutex);
        if (stopping)
            return;
        job = Job{city, generation};
    }
    jobCv.notify_all();
}

void LocationGeocoder::workerLoop() {
    for (;;) {
        Job current;
        {
            unique_lock lock(jobMutex);
            jobCv.wait(lock, [&] { return stopping || job.has_value(); });
            if (stopping)
                return;
            current = std::move(*job);
            job.reset();
        }
        Publish result;
        result.generation = current.generation;
        g_autofree gchar *escaped = g_uri_escape_string(current.city.c_str(), nullptr, TRUE);
        const string url = string("https://geocoding-api.open-meteo.com/v1/search?name=") +
                           (escaped ? escaped : "") + "&count=1&language=zh&format=json";
        const vector<const gchar *> argv = {"curl", "-fsSL", "--max-time", "12", url.c_str(), nullptr};
        gchar *out = nullptr;
        gchar *err = nullptr;
        gint status = 0;
        GError *error = nullptr;
        const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr,
                                              GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out, &err, &status,
                                              &error);
        g_free(err);
        if (error)
            g_error_free(error);
        if (!spawned) {
            result.error = "地理编码请求失败";
        } else if (status != 0) {
            const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            result.error = code == 28 ? "城市解析超时，检查网络后重试" : "地理编码请求失败";
        } else {
            const string body = out ? out : "";
            auto parsed = nlohmann::json::parse(body, nullptr, false);
            if (!parsed.is_object()) {
                result.error = "地理编码结果解析失败";
            } else {
                auto results = parsed.find("results");
                if (results == parsed.end() || !results->is_array() || results->empty()) {
                    result.error = "未找到城市：" + current.city;
                } else {
                    const auto &first = results->at(0);
                    if (!first.is_object() || !first.contains("latitude") || !first.contains("longitude") ||
                        !first.at("latitude").is_number() || !first.at("longitude").is_number()) {
                        result.error = "未找到城市：" + current.city;
                    } else {
                        const double lat = first.at("latitude").get<double>();
                        const double lon = first.at("longitude").get<double>();
                        if (!std::isfinite(lat) || !std::isfinite(lon) || lat < -90 || lat > 90 || lon < -180 ||
                            lon > 180) {
                            result.error = "未找到城市：" + current.city;
                        } else {
                            char latBuf[32], lonBuf[32];
                            g_ascii_formatd(latBuf, sizeof(latBuf), "%.4f", lat);
                            g_ascii_formatd(lonBuf, sizeof(lonBuf), "%.4f", lon);
                            result.ok = true;
                            result.latitude = latBuf;
                            result.longitude = lonBuf;
                        }
                    }
                }
            }
        }
        g_free(out);
        {
            lock_guard lock(publishMutex);
            publish_ = std::move(result);
            ++publishSeq;
        }
        writeWake(wakeFd_);
    }
}

bool LocationGeocoder::drain() {
    drainWake(wakeFd_);
    Publish result;
    bool have = false;
    {
        lock_guard lock(publishMutex);
        if (publish_ && publishSeq != appliedSeq) {
            result = std::move(*publish_);
            publish_.reset();
            appliedSeq = publishSeq;
            have = true;
        }
    }
    if (!have || result.generation != requestGeneration.load())
        return false;
    lastOk_ = result.ok;
    latitude_ = result.latitude;
    longitude_ = result.longitude;
    error_ = result.error;
    return true;
}
