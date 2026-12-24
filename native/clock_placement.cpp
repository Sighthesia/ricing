#include "clock_placement.h"
#include "panel.h"
#include "resources.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <sys/eventfd.h>
#include <unistd.h>

using namespace std;

namespace {
bool runProbePython() {
    const char *argv[] = {"python3", "-B", "-c", "import cv2, numpy", nullptr};
    gchar *out = nullptr;
    gchar *err = nullptr;
    gint status = 0;
    GError *error = nullptr;
    const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv), nullptr,
                                          GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out, &err, &status,
                                          &error);
    g_free(out);
    g_free(err);
    if (error)
        g_error_free(error);
    return spawned && status == 0;
}

bool runBlankRegionScan(const string &script, const string &imagePath, int width, int height, ClockPlacement &out) {
    if (script.empty() || imagePath.empty() || width <= 0 || height <= 0)
        return false;
    error_code ec;
    if (!filesystem::is_regular_file(script, ec) || !filesystem::is_regular_file(imagePath, ec))
        return false;
    const string wArg = to_string(width);
    const string hArg = to_string(height);
    const char *argv[] = {
        "nice",          "-n",   "19",          "python3",     "-B",        script.c_str(), "--image",
        imagePath.c_str(), "--screen-width", wArg.c_str(), "--screen-height", hArg.c_str(), "--clock",
        "0.22x0.16",     "--margin", "0.06",    nullptr};
    gchar *stdoutBuf = nullptr;
    gchar *stderrBuf = nullptr;
    gint status = 0;
    GError *error = nullptr;
    gchar **env = g_get_environ();
    env = g_environ_setenv(env, "PYTHONDONTWRITEBYTECODE", "1", TRUE);
    const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv), env,
                                          GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &stdoutBuf, &stderrBuf,
                                          &status, &error);
    g_strfreev(env);
    string payload = stdoutBuf ? string(stdoutBuf) : string();
    g_free(stdoutBuf);
    g_free(stderrBuf);
    if (error)
        g_error_free(error);
    if (!spawned || status != 0 || payload.empty())
        return false;
    auto parsed = nlohmann::json::parse(payload, nullptr, false);
    if (!parsed.is_object() || !parsed.value("ok", false))
        return false;
    if (!parsed.contains("center_x") || !parsed["center_x"].is_number() ||
        !parsed.contains("center_y") || !parsed["center_y"].is_number())
        return false;
    const double cx = parsed["center_x"].get<double>();
    const double cy = parsed["center_y"].get<double>();
    if (!std::isfinite(cx) || !std::isfinite(cy))
        return false;
    out.wallpaperPath = imagePath;
    out.centerX = clamp(float(cx), 0.06f, 0.94f);
    out.centerY = clamp(float(cy), 0.10f, 0.90f);
    if (parsed.contains("luminance") && parsed["luminance"].is_number() &&
        std::isfinite(parsed["luminance"].get<double>()))
        out.luminance = clamp(float(parsed["luminance"].get<double>()), 0.f, 1.f);
    else
        out.luminance = -1.f;
    return true;
}
} // namespace

ClockPlacementService::ClockPlacementService() {
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeFd < 0)
        return;
    worker = jthread([this](stop_token stop) { workerLoop(stop); });
}

ClockPlacementService::~ClockPlacementService() {
    if (worker.joinable()) {
        {
            lock_guard lock(mutex);
            stopping = true;
            queue.clear();
        }
        cv.notify_all();
        worker.request_stop();
        worker.join();
    }
    if (wakeFd >= 0)
        close(wakeFd);
}

string ClockPlacementService::sizeKey(int width, int height) {
    return to_string(width) + "x" + to_string(height);
}

string ClockPlacementService::hint() const {
    if (!probed_)
        return "正在检测运行时…";
    if (!available_)
        return "需要 python3 与 OpenCV (cv2)、numpy";
    return {};
}

void ClockPlacementService::signalWake() {
    if (wakeFd >= 0) {
        const uint64_t one = 1;
        (void)write(wakeFd, &one, sizeof(one));
    }
}

void ClockPlacementService::enqueue(const string &wallpaperPath, int width, int height, bool front) {
    if (!enabled_ || !ready() || wallpaperPath.empty() || width <= 0 || height <= 0)
        return;
    const string key = sizeKey(width, height);
    if (auto it = cache_.find(key); it != cache_.end() && it->second.wallpaperPath == wallpaperPath)
        return;
    if (auto it = inflight_.find(key); it != inflight_.end() && it->second == wallpaperPath)
        return;
    inflight_[key] = wallpaperPath;
    {
        lock_guard lock(mutex);
        if (stopping)
            return;
        for (auto it = queue.begin(); it != queue.end();) {
            if (it->width == width && it->height == height)
                it = queue.erase(it);
            else
                ++it;
        }
        Job job{wallpaperPath, width, height};
        if (front)
            queue.push_front(std::move(job));
        else
            queue.push_back(std::move(job));
    }
    cv.notify_one();
}

void ClockPlacementService::configure(bool enabled, const string &wallpaperPath,
                                      const vector<pair<int, int>> &screenSizes) {
    const bool pathChanged = wallpaperPath != activeWallpaper_;
    enabled_ = enabled;
    activeWallpaper_ = wallpaperPath;
    activeSizes_ = screenSizes;
    if (pathChanged) {
        cache_.clear();
        inflight_.clear();
        lock_guard lock(mutex);
        queue.clear();
    }
    if (!enabled_ || !ready() || activeWallpaper_.empty())
        return;
    for (const auto &[w, h] : activeSizes_)
        enqueue(activeWallpaper_, w, h, false);
}

void ClockPlacementService::requestNow(const string &wallpaperPath, int width, int height) {
    if (!enabled_ || !ready() || wallpaperPath.empty() || width <= 0 || height <= 0)
        return;
    enqueue(wallpaperPath, width, height, true);
}

optional<ClockPlacement> ClockPlacementService::lookup(const string &wallpaperPath, int width, int height) const {
    if (!enabled_ || !ready() || wallpaperPath.empty() || width <= 0 || height <= 0)
        return nullopt;
    auto it = cache_.find(sizeKey(width, height));
    if (it == cache_.end() || it->second.wallpaperPath != wallpaperPath)
        return nullopt;
    return it->second;
}

bool ClockPlacementService::drain() {
    if (wakeFd >= 0) {
        uint64_t val = 0;
        while (read(wakeFd, &val, sizeof(val)) > 0) {
        }
    }
    deque<Result> batch;
    {
        lock_guard lock(mutex);
        batch.swap(readyResults);
    }
    bool changed = false;
    for (auto &res : batch) {
        if (res.isProbe) {
            probed_ = true;
            available_ = res.probeOk;
            changed = true;
            trace("clock_placement_probe", "available=%d", available_ ? 1 : 0);
            if (enabled_ && available_ && !activeWallpaper_.empty()) {
                for (const auto &[w, h] : activeSizes_)
                    enqueue(activeWallpaper_, w, h, false);
            }
            continue;
        }
        auto inf = inflight_.find(res.key);
        if (inf != inflight_.end() && inf->second == res.placement.wallpaperPath)
            inflight_.erase(inf);
        if (res.ok && res.placement.wallpaperPath == activeWallpaper_) {
            cache_[res.key] = res.placement;
            changed = true;
            trace("clock_placement_ready", "size=%s x=%.3f y=%.3f lum=%.3f", res.key.c_str(), res.placement.centerX,
                  res.placement.centerY, res.placement.luminance);
        }
    }
    return changed;
}

void ClockPlacementService::workerLoop(stop_token stop) {
    const string script = (resources::root() / "scripts/semantic_blank_region.py").string();
    for (;;) {
        bool doProbe = false;
        Job current;
        {
            unique_lock lock(mutex);
            cv.wait(lock, [&] { return stopping || stop.stop_requested() || needProbe || !queue.empty(); });
            if (stopping || stop.stop_requested())
                return;
            if (needProbe) {
                needProbe = false;
                doProbe = true;
            } else {
                current = std::move(queue.front());
                queue.pop_front();
            }
        }
        if (doProbe) {
            const bool ok = runProbePython();
            {
                lock_guard lock(mutex);
                readyResults.push_back(Result{.isProbe = true, .probeOk = ok});
            }
            signalWake();
            continue;
        }
        ClockPlacement placement;
        placement.wallpaperPath = current.wallpaperPath;
        const bool ok = runBlankRegionScan(script, current.wallpaperPath, current.width, current.height, placement);
        {
            lock_guard lock(mutex);
            readyResults.push_back(
                Result{.isProbe = false, .key = sizeKey(current.width, current.height), .placement = placement, .ok = ok});
        }
        signalWake();
    }
}
