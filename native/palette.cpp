#include "palette.h"
#include "resources.h"
#include "core/timer_manager.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <sys/eventfd.h>
#include <unistd.h>

using namespace std;

namespace {
constexpr const char *kSchemeTypes[] = {"tonal-spot", "content",  "fruit-salad", "rainbow",
                                        "monochrome", "vibrant", "faithful",   "muted"};

Color mixColor(Color a, Color b, float t) {
    t = clamp(t, 0.f, 1.f);
    return rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}
Color shade(Color c, float alpha) { return rgba(c.r, c.g, c.b, alpha); }
Color scaleColor(Color c, float k) {
    auto clampChannel = [](float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); };
    return rgba(clampChannel(c.r * k), clampChannel(c.g * k), clampChannel(c.b * k), c.a);
}
Color darker(Color c, float k) { return scaleColor(c, 1.f / k); }
Color lighter(Color c, float k) { return scaleColor(c, k); }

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
    const Color textPrimary = adapted ? onSurface : hex("#FFFFFF");
    const Color textMuted = adapted ? onSurfaceVariant : hex("#B8B4BC");
    const Color accentColor = adapted ? primary : hex("#765BFF");
    const Color barIcon = light ? (adapted ? onSurface : hex("#1D1B20")) : hex("#FFFFFF");
    const Color hoverFill = light ? shade(barIcon, 0x14 / 255.f) : hex("#18FFFFFF");
    const Color clickFlash = light ? accentColor : textPrimary;
    const Color flashWash = !adapted ? textPrimary : (light ? white : lighter(primary, 2.0f));
    const Color settingsRail = !adapted ? hex("#131217")
                                        : (light ? mixColor(surfaceContainerHighest, surface, .45f)
                                                 : darker(surface, 1.15f));
    auto glowFor = [&](Color base, const Color *surfaceColor) {
        const Color lit = light ? mixColor(base, white, .95f) : mixColor(base, white, .65f);
        if (!surfaceColor || surfaceColor->a <= .001f)
            return lit;
        return mixColor(*surfaceColor, lit, light ? .92f : .85f);
    };
    const Color osuPink = adapted ? primary : hex("#FF66AA");
    l.surface = adapted ? (light ? mixColor(surface, white, .82f) : darker(surface, 1.02f)) : hex("#1B1922");
    l.headerFill = adapted ? (light ? mixColor(surface, white, .26f) : darker(surface, 1.34f)) : hex("#0B0A0F");
    l.railInk = settingsRail;
    l.face = adapted ? (light ? mixColor(surfaceContainerLow, white, .20f) : surfaceContainerLow) : hex("#221F2B");
    l.hoverFill = adapted ? (light ? settingsRail : surfaceContainerHigh) : hex("#272332");
    l.ink = textPrimary;
    l.muted = textMuted;
    l.inactive = adapted ? shade(onSurfaceVariant, .72f) : hex("#A0A0A0");
    l.accent = accentColor;
    l.selectedFill = adapted ? shade(primary, 0x40 / 255.f) : hex("#40765BFF");
    l.wash = clickFlash;
    l.halo = glowFor(clickFlash, nullptr);
    l.tick = flashWash;
    l.tickHalo = glowFor(flashWash, &settingsRail);
    l.logoTint = osuPink;
    l.hoverWash = hoverFill;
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
    if (wakeFd >= 0)
        close(wakeFd);
}

string PaletteService::cachePath() {
    return withSlash(g_get_user_cache_dir()) + "/afloat-native/colors.json";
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
            continue;
        }
        if (error)
            g_error_free(error);
        if (status != 0) {
            trace("palette_failed", "reason=status");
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
    }
}

bool PaletteService::drain() {
    if (wakeFd >= 0) {
        uint64_t value = 0;
        while (read(wakeFd, &value, sizeof(value)) > 0) {
        }
    }
    Snapshot snap;
    {
        lock_guard lock(mutex);
        if (readySeq == appliedSeq || ready.seq != readySeq)
            return false;
        if (ready.generation != generation)
            return false;
        snap = ready;
        appliedSeq = readySeq;
    }
    if (snap.hasDark)
        dark_ = snap.dark;
    if (snap.hasLight)
        light_ = snap.light;
    hasDark_ = hasDark_ || snap.hasDark;
    hasLight_ = hasLight_ || snap.hasLight;
    resolve();
    trace("palette_applied", "source=%s light=%d adapt=%d", snap.source.c_str(), isLight_ ? 1 : 0, adapt_ ? 1 : 0);
    return true;
}
