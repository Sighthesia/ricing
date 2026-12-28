#include "palette.h"
#include "resources.h"
#include "core/timer_manager.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace std;

namespace {
constexpr const char *kSchemeTypes[] = {"tonal-spot", "content",  "fruit-salad", "rainbow",
                                        "monochrome", "vibrant", "faithful",   "muted"};

Color shade(Color c, float alpha) { return rgba(c.r, c.g, c.b, alpha); }
Color darker(Color c, float k) { return lazer::qtDarker(c, k); }
Color lighter(Color c, float k) { return lazer::qtLighter(c, k); }
Color mixColor(Color a, Color b, float t) { return lazer::blendColor(a, b, t); }

struct Tokens {
    const char *key;
    Color NativePalette::*member;
};
constexpr Tokens kTokens[] = {
    {"primary", &NativePalette::primary},
    {"on_primary", &NativePalette::onPrimary},
    {"secondary", &NativePalette::secondary},
    {"on_secondary", &NativePalette::onSecondary},
    {"tertiary", &NativePalette::tertiary},
    {"on_tertiary", &NativePalette::onTertiary},
    {"error", &NativePalette::error},
    {"on_error", &NativePalette::onError},
    {"surface", &NativePalette::surface},
    {"on_surface", &NativePalette::onSurface},
    {"surface_variant", &NativePalette::surfaceVariant},
    {"on_surface_variant", &NativePalette::onSurfaceVariant},
    {"primary_container", &NativePalette::primaryContainer},
    {"surface_container_low", &NativePalette::surfaceContainerLow},
    {"surface_container_high", &NativePalette::surfaceContainerHigh},
    {"surface_container_highest", &NativePalette::surfaceContainerHighest},
    {"outline", &NativePalette::outline},
    {"shadow", &NativePalette::shadow},
};

bool validScheme(const string &scheme) {
    for (const char *known : kSchemeTypes)
        if (scheme == known)
            return true;
    return false;
}

string withSlash(string dir) {
    while (dir.size() > 1 && dir.back() == '/')
        dir.pop_back();
    return dir;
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

string colorHex(Color c) {
    auto channel = [](float value) {
        const int n = clamp(int(lround(value * 255.f)), 0, 255);
        char buffer[3];
        snprintf(buffer, sizeof(buffer), "%02x", n);
        return string(buffer);
    };
    return "#" + channel(c.r) + channel(c.g) + channel(c.b);
}

nlohmann::json paletteJson(const NativePalette &p) {
    nlohmann::json doc = nlohmann::json::object();
    for (const auto &token : kTokens)
        doc[token.key] = colorHex(p.*(token.member));
    return doc;
}

bool writeJsonAtomic(const string &path, const nlohmann::json &doc) {
    const string dir = filesystem::path(path).parent_path().string();
    if (!dir.empty())
        g_mkdir_with_parents(dir.c_str(), 0700);
    const string tmp = path + ".tmp." + to_string(getpid());
    {
        ofstream out(tmp);
        if (!out)
            return false;
        out << doc.dump(2);
        out.flush();
        if (!out) {
            out.close();
            ::unlink(tmp.c_str());
            return false;
        }
    }
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        ::unlink(tmp.c_str());
        return false;
    }
    return true;
}

// Cache hit only when the file belongs to this exact wallpaper revision.
bool loadPreviewsCache(const string &file, const string &path,
                       unordered_map<string, PreviewPair> &out) {
    nlohmann::json doc;
    if (!readJsonFile(file, doc))
        return false;
    auto source = doc.find("source");
    if (source == doc.end() || !source->is_object())
        return false;
    auto srcPath = source->find("path");
    if (srcPath == source->end() || !srcPath->is_string() || srcPath->get<string>() != path)
        return false;
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0)
        return false;
    auto mtime = source->find("mtime");
    auto size = source->find("size");
    if (mtime == source->end() || !mtime->is_number() || size == source->end() || !size->is_number())
        return false;
    if (llround(mtime->get<double>()) != (long long)st.st_mtime ||
        llround(size->get<double>()) != (long long)st.st_size)
        return false;
    unordered_map<string, PreviewPair> parsed;
    for (const char *scheme : kSchemeTypes) {
        auto it = doc.find(scheme);
        if (it == doc.end() || !it->is_object())
            return false;
        PreviewPair pair;
        if (!parsePaletteDoc(*it, pair.dark, pair.light, pair.hasDark, pair.hasLight) || !pair.hasDark ||
            !pair.hasLight)
            return false;
        parsed.emplace(scheme, std::move(pair));
    }
    out = std::move(parsed);
    return true;
}

bool extractScheme(const string &script, const string &path, const string &scheme, const string &outfile) {
    const vector<const gchar *> argv = {"nice",          "-n", "19",           "python3",
                                        "-B",            script.c_str(), path.c_str(), "--both",
                                        "--scheme-type", scheme.c_str(), "-o", outfile.c_str(), nullptr};
    gchar *out = nullptr;
    gchar *err = nullptr;
    gint status = 0;
    GError *error = nullptr;
    gchar **env = g_get_environ();
    env = g_environ_setenv(env, "PYTHONDONTWRITEBYTECODE", "1", TRUE);
    const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), env,
                                          GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out, &err, &status,
                                          &error);
    g_strfreev(env);
    g_free(out);
    g_free(err);
    if (error)
        g_error_free(error);
    return spawned && status == 0;
}
} // namespace

NativePalette NativePalette::defaults() {
    NativePalette p;
    p.primary = hex("#c8bfff");
    p.onPrimary = hex("#2f1f7a");
    p.secondary = hex("#c8c3dc");
    p.onSecondary = hex("#312c47");
    p.tertiary = hex("#ecb8c8");
    p.onTertiary = hex("#4a2532");
    p.error = hex("#ffb4ab");
    p.onError = hex("#690005");
    p.surface = hex("#1c1b1f");
    p.onSurface = hex("#e6e1e5");
    p.surfaceVariant = hex("#49454f");
    p.onSurfaceVariant = hex("#cac4d0");
    p.primaryContainer = hex("#4a4277");
    p.surfaceContainerLow = hex("#242228");
    p.surfaceContainerHigh = hex("#2f2c33");
    p.surfaceContainerHighest = hex("#3a373f");
    p.outline = hex("#938f99");
    p.shadow = hex("#000000");
    return p;
}

bool parsePaletteJson(const nlohmann::json &doc, bool light, NativePalette &out) {
    if (!doc.is_object())
        return false;
    auto half = doc.find(light ? "light" : "dark");
    if (half == doc.end() || !half->is_object())
        return false;
    NativePalette p = NativePalette::defaults();
    for (const auto &token : kTokens) {
        auto it = half->find(token.key);
        if (it == half->end() || !it->is_string())
            continue;
        Color parsed{};
        if (!tryParseHexColor(it->get<string>(), parsed) || parsed.a <= 0.001f)
            continue;
        p.*(token.member) = parsed;
    }
    p.valid = true;
    p.light = light;
    p.adapt = true;
    out = std::move(p);
    return true;
}

bool parsePaletteDoc(const nlohmann::json &doc, NativePalette &dark, NativePalette &light, bool &hasDark,
                     bool &hasLight) {
    hasDark = hasLight = false;
    if (!doc.is_object())
        return false;
    hasDark = parsePaletteJson(doc, false, dark);
    hasLight = parsePaletteJson(doc, true, light);
    return hasDark || hasLight;
}

bool parsePaletteFile(const string &path, bool light, NativePalette &out) {
    nlohmann::json doc;
    if (!readJsonFile(path, doc))
        return false;
    return parsePaletteJson(doc, light, out);
}

bool NativePalette::parseHost(std::string_view encoded, NativePalette &out) {
    if (encoded.starts_with("palette:"))
        encoded.remove_prefix(8);
    if (encoded.size() != 2 + 18 * 8)
        return false;
    for (char c : encoded) {
        const bool hexDigit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hexDigit)
            return false;
    }
    NativePalette p;
    p.valid = true;
    p.light = encoded[0] == '1';
    p.adapt = encoded[1] == '1';
    encoded.remove_prefix(2);
    auto decode = [](std::string_view s) {
        return rgba(colorByte(hexByte(s[0], s[1])), colorByte(hexByte(s[2], s[3])), colorByte(hexByte(s[4], s[5])),
                    colorByte(hexByte(s[6], s[7])));
    };
    p.primary = decode(encoded.substr(0, 8));
    p.onPrimary = decode(encoded.substr(8, 8));
    p.secondary = decode(encoded.substr(16, 8));
    p.onSecondary = decode(encoded.substr(24, 8));
    p.tertiary = decode(encoded.substr(32, 8));
    p.onTertiary = decode(encoded.substr(40, 8));
    p.error = decode(encoded.substr(48, 8));
    p.onError = decode(encoded.substr(56, 8));
    p.surface = decode(encoded.substr(64, 8));
    p.onSurface = decode(encoded.substr(72, 8));
    p.surfaceVariant = decode(encoded.substr(80, 8));
    p.onSurfaceVariant = decode(encoded.substr(88, 8));
    p.primaryContainer = decode(encoded.substr(96, 8));
    p.surfaceContainerLow = decode(encoded.substr(104, 8));
    p.surfaceContainerHigh = decode(encoded.substr(112, 8));
    p.surfaceContainerHighest = decode(encoded.substr(120, 8));
    p.outline = decode(encoded.substr(128, 8));
    p.shadow = decode(encoded.substr(136, 8));
    out = std::move(p);
    return true;
}

lazer::Look NativePalette::look(bool reduce) const {
    lazer::Look l;
    l.light = light;
    l.reduce = reduce;
    const bool adapted = adapt && valid;
    const Color white = hex("#FFFFFF");
    const Color black = rgba(0, 0, 0, 1);
    const Color textPrimary = adapted ? onSurface : (light ? hex("#1D1B20") : hex("#FFFFFF"));
    const Color textMuted = adapted ? onSurfaceVariant : (light ? hex("#625D70") : hex("#B8B4BC"));
    const Color accentColor = adapted ? primary : hex("#765BFF");
    const Color barIcon = light ? (adapted ? onSurface : hex("#1D1B20")) : hex("#FFFFFF");
    const Color hoverFill = light ? shade(barIcon, 0x14 / 255.f) : hex("#FFFFFF18");
    const Color clickFlash = light ? accentColor : textPrimary;
    const Color flashWash = light ? white : (adapted ? lighter(primary, 2.0f) : textPrimary);
    const Color settingsRail = !adapted ? (light ? hex("#DDD8E6") : hex("#131217"))
                                        : (light ? mixColor(surfaceContainerHighest, surfaceContainerHigh, .55f)
                                                 : darker(surface, 1.15f));
    const Color osuPink = adapted ? primary : hex("#FF66AA");
    l.surface = adapted ? (light ? surfaceContainerLow : darker(surface, 1.02f))
                        : (light ? hex("#F2F0F5") : hex("#1B1922"));
    l.headerFill = adapted ? (light ? mixColor(surfaceContainerHigh, surfaceContainerLow, .30f)
                                    : darker(surface, 1.34f))
                           : (light ? hex("#E4E0EC") : hex("#0B0A0F"));
    l.railInk = settingsRail;
    l.face = adapted ? (light ? mixColor(surfaceContainerLow, white, .25f) : surfaceContainerLow)
                     : (light ? hex("#F7F5FA") : hex("#221F2B"));
    l.hoverFill = adapted ? (light ? settingsRail : surfaceContainerHigh)
                          : (light ? hex("#DDD8E6") : hex("#272332"));
    l.ink = textPrimary;
    l.muted = textMuted;
    l.inactive = adapted ? shade(onSurfaceVariant, .72f)
                         : (light ? shade(textMuted, .72f) : lazer::inactive);
    l.accent = accentColor;
    l.selectedFill = adapted ? shade(primary, 0x40 / 255.f) : shade(accentColor, 0x40 / 255.f);
    l.section = adapted ? (light ? mixColor(surfaceContainerHigh, surfaceContainerLow, .60f) : surfaceContainerHigh)
                        : (light ? hex("#ECE8F2") : hex("#282532"));
    l.wash = clickFlash;
    l.halo = lazer::glowColor(light ? accentColor : clickFlash, light ? l.section : l.surface, light);
    l.tick = flashWash;
    l.tickHalo = lazer::glowColor(accentColor, settingsRail, light);
    l.logoTint = osuPink;
    l.hoverWash = hoverFill;
    l.track = adapted ? (light ? settingsRail : surfaceContainerHighest)
                      : (light ? settingsRail : hex("#2E2A3A"));
    l.sliderThumb = adapted ? (light ? darker(primary, 1.15f) : lighter(primary, 1.35f))
                            : (light ? darker(accentColor, 1.15f) : hex("#EBE5FF"));
    l.rowHover = light ? hoverFill : (adapted ? surfaceContainerHighest : hex("#363842"));
    l.controlSurface = adapted ? (light ? mixColor(surfaceContainerLow, white, .06f) : surfaceContainerLow)
                               : (light ? hex("#F4F2F8") : hex("#25222E"));
    l.toggleOff = adapted ? (light ? settingsRail : surfaceContainerHighest)
                          : (light ? settingsRail : hex("#322E3F"));
    l.resetSurface = adapted ? primaryContainer
                             : (light ? mixColor(accentColor, white, .72f) : hex("#302A42"));
    l.resetHover = adapted ? lighter(primaryContainer, 1.25f)
                           : (light ? mixColor(accentColor, white, .64f) : hex("#403653"));
    l.error = adapted ? error : (light ? hex("#CC3355") : hex("#FFB4AB"));
    l.warning = light ? hex("#966D12") : hex("#F0C078");
    l.success = light ? hex("#5A8500") : hex("#88B300");
    l.gold = light ? darker(hex("#FFD000"), 1.85f) : hex("#FFD000");
    l.onPrimary = readableTextColorForBackground(accentColor);
    l.curtains[0] = adapted ? mixColor(osuPink, white, .30f) : hex("#F492B8");
    l.curtains[1] = adapted ? mixColor(osuPink, white, .12f) : hex("#E56E97");
    l.curtains[2] = adapted ? mixColor(osuPink, black, .25f) : hex("#AC3F63");
    l.curtains[3] = adapted ? mixColor(osuPink, black, .45f) : hex("#75293F");
    return l;
}

PaletteService::PaletteService() {
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeFd < 0)
        return;
    worker = jthread([this](stop_token stop) { workerLoop(stop); });
    previewWorker = jthread([this](stop_token stop) { previewWorkerLoop(stop); });
}

PaletteService::~PaletteService() {
    if (timerId) {
        TimerManager::instance().cancel(timerId);
        timerId = 0;
    }
    if (worker.joinable()) {
        {
            lock_guard lock(mutex);
            stopping = true;
            job.reset();
        }
        cv.notify_all();
        worker.request_stop();
        worker.join();
    }
    if (previewWorker.joinable()) {
        {
            lock_guard lock(previewJobMutex);
            previewStopping = true;
            previewJob.reset();
        }
        previewJobCv.notify_all();
        previewWorker.request_stop();
        previewWorker.join();
    }
    if (wakeFd >= 0)
        close(wakeFd);
}

string PaletteService::cachePath() {
    return withSlash(g_get_user_cache_dir()) + "/afloat-native/colors.json";
}

string PaletteService::previewsPath() {
    return withSlash(g_get_user_cache_dir()) + "/afloat-native/theme-previews.json";
}

bool PaletteService::previewPending(const string &scheme) const {
    return previewActive_ && previews_.find(scheme) == previews_.end();
}

string PaletteService::presetPath(const string &name) {
    if (name.empty() || name == "." || name == "..")
        return {};
    for (char c : name)
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
              c == '.'))
            return {};
    const string file = name + "/" + name + ".json";
    const string bundled = (resources::root() / "Assets/ColorScheme" / file).string();
    error_code ec;
    if (filesystem::is_regular_file(bundled, ec))
        return bundled;
    const char *home = g_getenv("HOME");
    if (!home || !*home)
        home = g_get_home_dir();
    if (!home || !*home)
        return {};
    const string user = string(home) + "/.config/afloat/colorschemes/" + file;
    if (filesystem::is_regular_file(user, ec))
        return user;
    return {};
}

void PaletteService::resolve() {
    bool present = false;
    if (isLight_ && hasLight_) {
        current_ = light_;
        present = true;
    } else if (hasDark_) {
        current_ = dark_;
        present = true;
    }
    if (!present) {
        current_ = NativePalette::defaults();
    }
    current_.valid = present;
    current_.light = isLight_;
    current_.adapt = adapt_;
    ++revision_;
}

void PaletteService::startStandalone(const std::string &path, const std::string &scheme, bool light, bool adapt,
                                     const std::string &presetName) {
    standaloneMode = true;
    path_ = path;
    scheme_ = validScheme(scheme) ? scheme : "tonal-spot";
    isLight_ = light;
    adapt_ = adapt;
    busyScheme_.clear();
    if (!presetName.empty()) {
        const string file = presetPath(presetName);
        if (!file.empty()) {
            nlohmann::json doc;
            if (readJsonFile(file, doc) &&
                parsePaletteDoc(doc, dark_, light_, hasDark_, hasLight_)) {
                resolve();
                trace("palette_applied", "source=preset light=%d adapt=%d", isLight_ ? 1 : 0, adapt_ ? 1 : 0);
                return;
            }
        }
        trace("palette_preset_missing");
        dark_ = light_ = NativePalette::defaults();
        hasDark_ = hasLight_ = true;
        resolve();
        return;
    }
    if (path_.empty())
        return;
    if (previewLoadedPath_ == path_) {
        if (auto it = previews_.find(scheme_); it != previews_.end() && (it->second.hasDark || it->second.hasLight)) {
            dark_ = it->second.dark;
            light_ = it->second.light;
            hasDark_ = it->second.hasDark;
            hasLight_ = it->second.hasLight;
            resolve();
            nlohmann::json doc = {{"source", {{"path", path_}, {"scheme", scheme_}}}};
            if (hasDark_)
                doc["dark"] = paletteJson(dark_);
            if (hasLight_)
                doc["light"] = paletteJson(light_);
            writeJsonAtomic(cachePath(), doc);
            trace("palette_applied", "source=previews light=%d adapt=%d", isLight_ ? 1 : 0, adapt_ ? 1 : 0);
            return;
        }
    }
    busyScheme_ = scheme_;
    int delay = 0;
    if (const char *env = g_getenv("AFLOAT_PALETTE_DELAY_MS")) {
        char *end = nullptr;
        const long value = strtol(env, &end, 10);
        if (end != env && value >= 0)
            delay = int(min<long>(value, 10000));
    }
    enqueue(path_, scheme_, delay);
}

void PaletteService::applyStartupCache(const std::string &path) {
    if (path.empty())
        return;
    auto file = filesystem::path(g_get_user_config_dir()) / "quickshell/afloat/shell.qml";
    g_autofree auto id = g_compute_checksum_for_string(G_CHECKSUM_MD5, file.c_str(), -1);
    const string cache =
        withSlash(g_get_user_cache_dir()) + "/quickshell/by-shell/" + id + "/colors.json";
    nlohmann::json doc;
    if (!readJsonFile(cache, doc))
        return;
    auto source = doc.find("source");
    if (source != doc.end() && source->is_object()) {
        auto srcPath = source->find("path");
        if (srcPath == source->end() || !srcPath->is_string() || srcPath->get<string>() != path)
            return;
    }
    NativePalette dark, light;
    bool hasDark = false, hasLight = false;
    if (!parsePaletteDoc(doc, dark, light, hasDark, hasLight))
        return;
    dark_ = std::move(dark);
    light_ = std::move(light);
    hasDark_ = hasDark;
    hasLight_ = hasLight;
    adapt_ = true;
    resolve();
    trace("palette_applied", "source=cache light=%d adapt=%d", isLight_ ? 1 : 0, adapt_ ? 1 : 0);
}

bool PaletteService::applyHost(std::string_view payload) {
    NativePalette parsed;
    if (!NativePalette::parseHost(payload, parsed))
        return false;
    standaloneMode = false;
    current_ = dark_ = light_ = parsed;
    hasDark_ = hasLight_ = true;
    isLight_ = parsed.light;
    adapt_ = parsed.adapt;
    trace("palette_applied", "source=host light=%d adapt=%d", isLight_ ? 1 : 0, adapt_ ? 1 : 0);
    return true;
}

bool PaletteService::selectLight(bool light) {
    if (isLight_ == light)
        return false;
    isLight_ = light;
    if (!hasDark_ && !hasLight_)
        return false;
    resolve();
    return true;
}

void PaletteService::enqueue(const std::string &path, const std::string &scheme, int delayMs) {
    uint64_t gen;
    {
        lock_guard lock(mutex);
        gen = ++generation;
    }
    if (timerId) {
        TimerManager::instance().cancel(timerId);
        timerId = 0;
    }
    timerId = TimerManager::instance().start(
        0, chrono::milliseconds(max(0, delayMs)),
        [this, path, scheme, gen] {
            timerId = 0;
            {
                lock_guard lock(mutex);
                if (gen != generation)
                    return;
                job = Job{path, scheme, gen};
            }
            cv.notify_one();
        },
        false);
}

void PaletteService::workerLoop(stop_token stop) {
    const string cache = cachePath();
    for (;;) {
        Job current;
        {
            unique_lock lock(mutex);
            cv.wait(lock, [&] { return stopping || job.has_value(); });
            if (stopping)
                return;
            current = *job;
            job.reset();
        }
        auto deliver = [&](Snapshot snap) {
            lock_guard lock(mutex);
            if (snap.generation != generation)
                return;
            snap.seq = ++readySeq;
            ready = std::move(snap);
            const uint64_t one = 1;
            if (wakeFd >= 0)
                write(wakeFd, &one, sizeof(one));
        };

        nlohmann::json doc;
        bool cached = false;
        if (readJsonFile(cache, doc)) {
            auto source = doc.find("source");
            if (source != doc.end() && source->is_object()) {
                auto p = source->find("path");
                auto s = source->find("scheme");
                cached = p != source->end() && p->is_string() && p->get<string>() == current.path &&
                         s != source->end() && s->is_string() && s->get<string>() == current.scheme;
            }
        }
        Snapshot snap;
        snap.path = current.path;
        snap.scheme = current.scheme;
        snap.generation = current.generation;
        if (cached && parsePaletteDoc(doc, snap.dark, snap.light, snap.hasDark, snap.hasLight)) {
            trace("palette_extract_start", "scheme=%s cached=1", current.scheme.c_str());
            snap.source = "cache";
            deliver(std::move(snap));
            continue;
        }
        trace("palette_extract_start", "scheme=%s cached=0", current.scheme.c_str());
        const string script = (resources::root() / "scripts/theming/template-processor.py").string();
        const string dir = filesystem::path(cache).parent_path().string();
        g_mkdir_with_parents(dir.c_str(), 0700);
        // -B: the release bundle is an immutable manifest; never let Python
        // write __pycache__ beside scripts/theming/lib inside it.
        const vector<const gchar *> argv = {"nice",
                                            "-n",
                                            "19",
                                            "python3",
                                            "-B",
                                            script.c_str(),
                                            current.path.c_str(),
                                            "--both",
                                            "--scheme-type",
                                            current.scheme.c_str(),
                                            "-o",
                                            cache.c_str(),
                                            nullptr};
        gchar *out = nullptr;
        gchar *err = nullptr;
        gint status = 0;
        GError *error = nullptr;
        const gboolean spawned = g_spawn_sync(nullptr, const_cast<gchar **>(argv.data()), nullptr,
                                              GSpawnFlags(G_SPAWN_SEARCH_PATH), nullptr, nullptr, &out,
                                              &err, &status, &error);
        g_free(out);
        g_free(err);
        if (!spawned) {
            trace("palette_failed", "reason=spawn");
            if (error)
                g_error_free(error);
            snap.failed = true;
            deliver(std::move(snap));
            continue;
        }
        if (error)
            g_error_free(error);
        if (status != 0) {
            trace("palette_failed", "reason=status");
            snap.failed = true;
            deliver(std::move(snap));
            continue;
        }
        nlohmann::json fresh;
        if (readJsonFile(cache, fresh)) {
            auto source = fresh.find("source");
            bool matches = source == fresh.end();
            if (!matches && source->is_object()) {
                auto p = source->find("path");
                auto s = source->find("scheme");
                matches = p != source->end() && p->is_string() && p->get<string>() == current.path &&
                          s != source->end() && s->is_string() && s->get<string>() == current.scheme;
            }
            if (matches && parsePaletteDoc(fresh, snap.dark, snap.light, snap.hasDark, snap.hasLight)) {
                snap.source = "python";
                deliver(std::move(snap));
                continue;
            }
        }
        trace("palette_failed", "reason=parse");
        snap.failed = true;
        deliver(std::move(snap));
    }
}

void PaletteService::requestPreviews(const std::string &wallpaperPath) {
    if (wallpaperPath.empty()) {
        ++previewGeneration_;
        previewRequestPath_.clear();
        previewLoadedPath_.clear();
        previewActive_ = false;
        previews_.clear();
        return;
    }
    if (wallpaperPath == previewRequestPath_ && (previewActive_ || previewLoadedPath_ == wallpaperPath))
        return;
    ++previewGeneration_;
    previewRequestPath_ = wallpaperPath;
    previewLoadedPath_.clear();
    previewActive_ = true;
    previews_.clear();
    {
        lock_guard lock(previewJobMutex);
        if (previewStopping)
            return;
        previewJob = PreviewJob{wallpaperPath, previewGeneration_};
    }
    previewJobCv.notify_one();
}

void PaletteService::previewWorkerLoop(std::stop_token stop) {
    for (;;) {
        PreviewJob current;
        {
            unique_lock lock(previewJobMutex);
            previewJobCv.wait(lock, [&] { return previewStopping || previewJob.has_value(); });
            if (previewStopping || stop.stop_requested())
                return;
            current = *previewJob;
            previewJob.reset();
        }
        auto publish = [&](unordered_map<string, PreviewPair> result) {
            lock_guard lock(previewPublishMutex);
            previewPublish = PreviewPublish{current.generation, current.path, std::move(result)};
            ++previewPublishSeq;
            const uint64_t one = 1;
            if (wakeFd >= 0)
                write(wakeFd, &one, sizeof(one));
        };
        unordered_map<string, PreviewPair> loaded;
        if (loadPreviewsCache(previewsPath(), current.path, loaded)) {
            trace("palette_previews", "source=cache schemes=%zu", loaded.size());
            publish(std::move(loaded));
            continue;
        }
        const string script = (resources::root() / "scripts/theming/template-processor.py").string();
        const string dir = withSlash(g_get_user_cache_dir()) + "/afloat-native/theme-previews-tmp/" +
                           to_string(current.generation) + "-" + to_string(getpid());
        if (g_mkdir_with_parents(dir.c_str(), 0700) != 0) {
            publish({});
            continue;
        }
        const array<string, 8> schemes = {"tonal-spot", "content", "fruit-salad", "rainbow",
                                          "monochrome", "vibrant", "faithful",   "muted"};
        array<nlohmann::json, 8> outputs;
        array<bool, 8> ok{};
        atomic<size_t> next{0};
        vector<jthread> pool;
        const size_t concurrency = 4;
        for (size_t t = 0; t < concurrency; ++t) {
            pool.emplace_back([&] {
                for (;;) {
                    const size_t index = next.fetch_add(1);
                    if (index >= schemes.size() || stop.stop_requested())
                        break;
                    const string outfile = dir + "/" + schemes[index] + ".json";
                    if (!extractScheme(script, current.path, schemes[index], outfile)) {
                        ::unlink(outfile.c_str());
                        continue;
                    }
                    nlohmann::json parsed;
                    if (readJsonFile(outfile, parsed)) {
                        outputs[index] = std::move(parsed);
                        ok[index] = true;
                    }
                    ::unlink(outfile.c_str());
                }
            });
        }
        pool.clear();
        ::rmdir(dir.c_str());

        nlohmann::json merged = nlohmann::json::object();
        struct stat st {};
        if (::stat(current.path.c_str(), &st) == 0)
            merged["source"] = {{"path", current.path}, {"mtime", (long long)st.st_mtime}, {"size", (long long)st.st_size}};
        bool allOk = bool(merged.contains("source"));
        for (size_t i = 0; i < schemes.size(); ++i) {
            if (!ok[i])
                allOk = false;
            PreviewPair pair;
            if (!ok[i] || !parsePaletteDoc(outputs[i], pair.dark, pair.light, pair.hasDark, pair.hasLight))
                continue;
            if (!pair.hasDark || !pair.hasLight) {
                allOk = false;
                continue;
            }
            merged[schemes[i]] = {{"dark", outputs[i].value("dark", nlohmann::json::object())},
                                  {"light", outputs[i].value("light", nlohmann::json::object())}};
            loaded.emplace(schemes[i], std::move(pair));
        }
        if (allOk && loaded.size() == schemes.size())
            writeJsonAtomic(previewsPath(), merged);
        trace("palette_previews", "source=python schemes=%zu path=%s", loaded.size(), current.path.c_str());
        publish(std::move(loaded));
    }
}

bool PaletteService::drain(bool *paletteChanged, bool *previewsChanged) {
    if (paletteChanged)
        *paletteChanged = false;
    if (previewsChanged)
        *previewsChanged = false;
    if (wakeFd >= 0) {
        uint64_t value = 0;
        while (read(wakeFd, &value, sizeof(value)) > 0) {
        }
    }
    bool any = false;
    Snapshot snap;
    bool haveSnap = false;
    {
        lock_guard lock(mutex);
        if (readySeq != appliedSeq && ready.seq == readySeq && ready.generation == generation) {
            snap = ready;
            appliedSeq = readySeq;
            haveSnap = true;
        }
    }
    if (haveSnap) {
        any = true;
        if (snap.failed) {
            busyScheme_.clear();
            if (previewsChanged)
                *previewsChanged = true;
        } else {
            if (snap.hasDark)
                dark_ = snap.dark;
            if (snap.hasLight)
                light_ = snap.light;
            hasDark_ = hasDark_ || snap.hasDark;
            hasLight_ = hasLight_ || snap.hasLight;
            busyScheme_.clear();
            resolve();
            if (paletteChanged)
                *paletteChanged = true;
            trace("palette_applied", "source=%s light=%d adapt=%d", snap.source.c_str(), isLight_ ? 1 : 0,
                  adapt_ ? 1 : 0);
        }
    }
    PreviewPublish published;
    bool havePreview = false;
    {
        lock_guard lock(previewPublishMutex);
        if (previewPublish && previewPublishSeq != previewPublishAppliedSeq) {
            published = std::move(*previewPublish);
            previewPublish.reset();
            previewPublishAppliedSeq = previewPublishSeq;
            havePreview = true;
        }
    }
    if (havePreview && published.generation == previewGeneration_ && published.path == previewRequestPath_) {
        previews_ = std::move(published.previews);
        previewLoadedPath_ = published.path;
        previewActive_ = false;
        trace("palette_previews_applied", "schemes=%zu", previews_.size());
        if (previewsChanged)
            *previewsChanged = true;
        any = true;
    }
    return any;
}
