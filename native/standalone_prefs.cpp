#include "standalone_prefs.h"
#include "apps.h"
#include "clock_placement.h"
#include "config_snapshot.h"
#include "palette.h"
#include "power_policy.h"
#include "theme_schedule.h"
#include "wallpaper.h"
#include "wallpaper_catalog.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

using namespace std;
using Json = nlohmann::ordered_json;

namespace {
const Json *findPath(const Json &root, const string &path) {
    const Json *current = &root;
    size_t start = 0;
    while (start <= path.size()) {
        const auto dot = path.find('.', start);
        const auto key = path.substr(start, dot == string::npos ? path.size() - start : dot - start);
        if (!current->is_object())
            return nullptr;
        auto it = current->find(key);
        if (it == current->end())
            return nullptr;
        current = &*it;
        if (dot == string::npos)
            return current;
        start = dot + 1;
    }
    return nullptr;
}

bool sameValue(const Json &a, const Json &b) {
    if (a.is_number() && b.is_number())
        return fabs(a.get<double>() - b.get<double>()) < 1e-9;
    return a == b;
}

array<float, 4> colorRole(const Color &c) { return {c.r, c.g, c.b, c.a}; }

string lowerText(string text) {
    for (char &c : text)
        c = char(g_ascii_tolower(static_cast<unsigned char>(c)));
    return text;
}

string minutesText(int minutes) {
    minutes = ((minutes % 1440) + 1440) % 1440;
    char buffer[8];
    g_snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
    return buffer;
}
} // namespace

bool refreshStandalonePreferences(AppIndex &index, const lazer::Look &look,
                                  const StandalonePrefsContext &context) {
    const auto snapshot = ConfigSnapshot::read();
    const Json &settings = snapshot.settings.data;
    auto value = [&](const string &path, Json fallback) -> Json {
        const auto *found = findPath(settings, path);
        if (!found || found->is_null())
            return fallback;
        if (found->is_number() && fallback.is_number())
            return *found;
        if (found->type() != fallback.type())
            return fallback;
        return *found;
    };
    auto boolean = [&](const string &path, bool fallback) {
        const auto *found = findPath(settings, path);
        return found && found->is_boolean() ? found->get<bool>() : fallback;
    };
    auto stringValue = [&](const string &path, const string &fallback) -> string {
        const auto *found = findPath(settings, path);
        if (!found || found->is_null())
            return fallback;
        if (found->is_string())
            return found->get<string>();
        if (found->is_number())
            return found->dump();
        return fallback;
    };

    Json rows = Json::array();
    auto addRow = [&](int group, const string &key, const string &title, const string &kind,
                      const vector<Json> &values, const vector<string> &labels, const Json &original,
                      const Json &current, const string &path, bool enabled = true, const string &note = "",
                      const string &keywords = "") {
        int selected = -1, reset = -1;
        for (size_t i = 0; i < values.size(); ++i) {
            if (sameValue(values[i], current))
                selected = int(i);
            if (sameValue(values[i], original))
                reset = int(i);
        }
        if (selected < 0 && kind == "slider" && current.is_number()) {
            double best = 1e300;
            const double target = current.get<double>();
            for (size_t i = 0; i < values.size(); ++i) {
                const double distance = fabs(values[i].get<double>() - target);
                if (distance < best) {
                    best = distance;
                    selected = int(i);
                }
            }
        }
        if (selected < 0)
            selected = 0;
        if (reset < 0)
            reset = 0;
        Json jsonValues = Json::array();
        for (const auto &v : values)
            jsonValues.push_back(v.dump());
        rows.push_back({{"group", group},
                        {"key", key},
                        {"title", title},
                        {"kind", kind},
                        {"note", note},
                        {"keywords", keywords},
                        {"labels", labels},
                        {"value", selected},
                        {"reset", reset},
                        {"enabled", enabled},
                        {"changed", !sameValue(original, current)},
                        {"path", path},
                        {"json", std::move(jsonValues)}});
    };
    auto toggle = [&](int group, const string &key, const string &title, const string &path, bool original,
                      bool enabled = true, const string &note = "", const string &keywords = "") {
        addRow(group, key, title, "toggle", {false, true}, {"", ""}, original, boolean(path, original), path,
               enabled, note, keywords);
    };
    auto slider = [&](int group, const string &key, const string &title, const string &path, int low, int high,
                      int step, double factor, const string &suffix, Json original, bool enabled = true,
                      const string &note = "", const string &keywords = "") {
        vector<Json> values;
        vector<string> labels;
        for (int n = low; n <= high; n += step) {
            if (factor == 1.0)
                values.push_back(Json(n));
            else if (factor == 0.001)
                values.push_back(Json(int(lround(double(n) / factor))));
            else
                values.push_back(Json(double(n) / factor));
            labels.push_back(to_string(n) + suffix);
        }
        const Json current = value(path, original);
        addRow(group, key, title, "slider", values, labels, original, current, path, enabled, note, keywords);
    };
    auto choice = [&](int group, const string &key, const string &title, const string &path,
                      const vector<string> &values, const vector<string> &labels, const string &original,
                      bool enabled = true, const string &note = "", const string &keywords = "") {
        vector<Json> raw;
        for (const auto &v : values)
            raw.push_back(Json(v));
        addRow(group, key, title, "choice", raw, labels, Json(original), value(path, Json(original)), path, enabled,
               note, keywords);
    };
    auto textRow = [&](int group, const string &key, const string &title, const string &path,
                       const string &placeholder, const string &defaultText, const string &current, bool enabled,
                       const string &note, const string &keywords = "") {
        rows.push_back({{"group", group},
                        {"key", key},
                        {"title", title},
                        {"kind", "text"},
                        {"note", note},
                        {"keywords", keywords},
                        {"labels", vector<string>{placeholder}},
                        {"value", 0},
                        {"reset", 0},
                        {"enabled", enabled},
                        {"changed", current != defaultText},
                        {"path", path},
                        {"defaultText", defaultText},
                        {"text", current}});
    };
    auto cardsRow = [&](int group, const string &key, const string &title, const string &path,
                        const string &keywords, bool active, const string &blockedNote,
                        const vector<AppIndex::Card> &cards, int selected, int reset) {
        Json cardList = Json::array();
        Json jsonValues = Json::array();
        for (const auto &card : cards) {
            Json entry = {{"id", card.id},
                          {"label", card.label},
                          {"surface", {card.surface[0], card.surface[1], card.surface[2], card.surface[3]}},
                          {"hasPalette", card.hasPalette},
                          {"busy", card.busy}};
            Json swatches = Json::array();
            for (const auto &swatch : card.swatches)
                swatches.push_back(Json::array({swatch[0], swatch[1], swatch[2], swatch[3]}));
            entry["swatches"] = std::move(swatches);
            cardList.push_back(std::move(entry));
            jsonValues.push_back(Json(card.id).dump());
        }
        rows.push_back({{"group", group},
                        {"key", key},
                        {"title", title},
                        {"kind", "cards"},
                        {"note", ""},
                        {"keywords", keywords},
                        {"labels", vector<string>{}},
                        {"value", selected},
                        {"reset", reset},
                        {"enabled", true},
                        {"changed", false},
                        {"path", path},
                        {"json", std::move(jsonValues)},
                        {"cards", std::move(cardList)},
                        {"cardsActive", active},
                        {"cardsBlockedNote", blockedNote}});
    };

    // 0 · 外观
    const bool fontsLoaded = context.fonts && context.fonts->loaded();
    auto fontOptions = [&](const string &path, const vector<string> *families) {
        vector<Json> values;
        vector<string> labels;
        values.push_back(Json(""));
        labels.push_back("跟随系统");
        const string stored = stringValue(path, "");
        bool storedSeen = stored.empty();
        if (families)
            for (const auto &family : *families) {
                values.push_back(Json(family));
                labels.push_back(family);
                if (family == stored)
                    storedSeen = true;
            }
        if (!storedSeen) {
            values.push_back(Json(stored));
            labels.push_back(stored);
        }
        addRow(0, path == "appearance.fontDefault" ? "fontDefault" : "fontFixed",
               path == "appearance.fontDefault" ? "普通字体" : "等宽字体", "choice", values, labels, Json(""),
               Json(stored), path, true, "", "字体 font 字体列表");
    };
    fontOptions("appearance.fontDefault", fontsLoaded ? &context.fonts->allFonts() : nullptr);
    fontOptions("appearance.fontFixed", fontsLoaded ? &context.fonts->monoFonts() : nullptr);

    const int barHeight = clamp(int(value("bar.height", Json(48)).get<double>()), 40, 64);
    const float widgetH = float(barHeight - 6);
    const int scaleMax = max(100, int(lround(min(1.6f, max(0.8f, widgetH / 34.8f)) * 100.f)));
    auto scaleSlider = [&](const string &key, const string &title, const string &path) {
        vector<Json> values;
        vector<string> labels;
        for (int n = 80; n <= scaleMax; n += 5) {
            values.push_back(Json(double(n) / 100.0));
            labels.push_back(to_string(n) + "%");
        }
        if (scaleMax > 80 && (scaleMax - 80) % 5 != 0) {
            values.push_back(Json(double(scaleMax) / 100.0));
            labels.push_back(to_string(scaleMax) + "%");
        }
        addRow(0, key, title, "slider", values, labels, Json(1.0), value(path, Json(1.0)), path, true, "",
               "字体 字号 font scale");
    };
    scaleSlider("fontDefaultScale", "普通字号", "appearance.fontDefaultScale");
    scaleSlider("fontFixedScale", "等宽字号", "appearance.fontFixedScale");

    constexpr int wallpaperGroup = 7;
    const string wallpaperPath = stringValue("appearance.wallpaperPath", "");
    const string wallpaperDir = stringValue("appearance.wallpaperDir", "");
    const string wallpaperModeRaw = lowerText(stringValue("appearance.wallpaperMode", "crop"));
    const string wallpaperMode =
        (wallpaperModeRaw == "fit" || wallpaperModeRaw == "stretch" || wallpaperModeRaw == "tile" ||
         wallpaperModeRaw == "center")
            ? wallpaperModeRaw
            : "crop";
    bool parallaxVert = false;
    bool legacyVertOn = false;
    if (const Json v = value("appearance.wallpaperParallaxVertical", Json(false)); v.is_boolean()) {
        parallaxVert = v.get<bool>();
    } else if (v.is_string()) {
        const string s = lowerText(v.get<string>());
        legacyVertOn = (s == "on");
        parallaxVert = legacyVertOn;
    }
    const bool parallaxHoriz = boolean("appearance.wallpaperParallaxHorizontal", true);
    string parallaxPolicy = "adaptive";
    if (const Json p = value("appearance.wallpaperParallax", Json("adaptive")); p.is_string()) {
        const string s = lowerText(p.get<string>());
        if (s == "off" || s == "force" || s == "adaptive")
            parallaxPolicy = s;
    } else if (p.is_boolean()) {
        parallaxPolicy = p.get<bool>() ? (legacyVertOn ? "force" : "adaptive") : "off";
    }
    const bool parallaxForce = parallaxPolicy == "force";
    const bool parallaxAnyActive =
        parallaxPolicy == "adaptive" || (parallaxForce && (parallaxHoriz || parallaxVert));
    const string parallaxModeRaw = lowerText(stringValue("appearance.wallpaperParallaxMode", "adaptive"));
    const string parallaxMode = parallaxModeRaw == "fixed" ? "fixed" : "adaptive";
    const bool parallaxAdaptive = parallaxMode == "adaptive";
    const string parallaxSingleRaw = lowerText(stringValue("appearance.wallpaperParallaxSingleAlign", "center"));
    const string parallaxSingle = parallaxSingleRaw == "start" ? "start" : "center";
    const int parallaxSpan = clamp(int(lround(value("appearance.wallpaperParallaxSpan", Json(4)).get<double>())), 2, 8);
    const float parallaxZoom =
        clamp(float(value("appearance.wallpaperParallaxZoom", Json(0.15)).get<double>()), 0.f, 0.30f);

    {
        WallpaperConfig previewCfg;
        previewCfg.parallax = parallaxPolicy;
        previewCfg.parallaxHorizontal = parallaxHoriz;
        previewCfg.parallaxVertical = parallaxVert;
        previewCfg.parallaxMode = parallaxMode;
        previewCfg.parallaxSingleAlign = parallaxSingle;
        previewCfg.parallaxSpan = parallaxSpan;
        previewCfg.parallaxZoom = parallaxZoom;
        previewCfg.reducedMotion = context.reducedMotion;
        const float progX =
            computeWallpaperParallaxProgress(previewCfg, context.parallaxCol, context.parallaxColCount);
        const float progY =
            computeWallpaperParallaxProgress(previewCfg, context.parallaxWs, context.parallaxWsCount);
        const float minZoomX = computeWallpaperParallaxMinZoom(previewCfg, context.parallaxColCount);
        const float minZoomY = computeWallpaperParallaxMinZoom(previewCfg, context.parallaxWsCount);
        const Color floor = context.palette ? context.palette->surface : context.floorColor;
        rows.push_back(
            {{"group", wallpaperGroup},
             {"key", "wallpaperPreview"},
             {"title", "壁纸预览"},
             {"kind", "wallpaperPreview"},
             {"note", ""},
             {"keywords", "壁纸 浏览 壁纸库 收藏 预览 裁剪 分辨率 比例 视差 wallpaper preview crop resolution aspect"},
             {"labels", Json::array()},
             {"value", 0},
             {"reset", -1},
             {"enabled", false},
             {"changed", false},
             {"preview",
              {{"imagePath", wallpaperPath},
               {"mode", wallpaperMode},
               {"parallax", parallaxPolicy},
               {"parallaxHorizontal", parallaxHoriz},
               {"parallaxVertical", parallaxVert},
               {"parallaxMode", parallaxMode},
               {"parallaxSingleAlign", parallaxSingle},
               {"parallaxSpan", parallaxSpan},
               {"parallaxZoom", parallaxZoom},
               {"minZoomX", minZoomX},
               {"minZoomY", minZoomY},
               {"reducedMotion", context.reducedMotion},
               {"screenWidth", context.outputWidth > 0.f ? context.outputWidth : 1600.f},
               {"screenHeight", context.outputHeight > 0.f ? context.outputHeight : 1000.f},
               {"progressX", progX},
               {"progressY", progY},
               {"colIndex", max(1, context.parallaxCol)},
               {"colCount", max(1, context.parallaxColCount)},
               {"wsIndex", max(1, context.parallaxWs)},
               {"wsCount", max(1, context.parallaxWsCount)},
               {"floorColor", {floor.r, floor.g, floor.b, 1.f}}}}});
    }

    string wallpaperPathNote;
    if (context.wallpaperPathError && !context.wallpaperPathError->empty()) {
        wallpaperPathNote = *context.wallpaperPathError;
    } else if (!wallpaperPath.empty()) {
        error_code ec;
        if (!filesystem::is_regular_file(wallpaperPath, ec))
            wallpaperPathNote = "文件不存在或无法读取";
    }
    textRow(wallpaperGroup, "wallpaperPath", "壁纸路径", "appearance.wallpaperPath", "输入路径或点击下方选择文件", "",
            wallpaperPath, true, wallpaperPathNote, "壁纸 路径 文件 选择 图片 wallpaper path file browse");

    string wallpaperDirPlaceholder = "留空则自动跟随当前壁纸所在目录";
    if (context.wallpaperCatalog && !context.wallpaperCatalog->resolvedDir().empty()) {
        wallpaperDirPlaceholder =
            "自动：" + wallpaper_util::shortenHomePath(context.wallpaperCatalog->resolvedDir());
    }
    string wallpaperDirNote;
    if (context.wallpaperDirError && !context.wallpaperDirError->empty()) {
        wallpaperDirNote = *context.wallpaperDirError;
    } else if (!wallpaperDir.empty()) {
        error_code ec;
        if (!filesystem::is_directory(wallpaperDir, ec))
            wallpaperDirNote = "目录不存在";
    }
    if (wallpaperDirNote.empty() && context.wallpaperCatalog) {
        if (context.wallpaperCatalog->scanning())
            wallpaperDirNote = "正在扫描壁纸目录…";
        else if (context.wallpaperCatalog->loaded() && (!wallpaperDir.empty() || !wallpaperPath.empty()) &&
                 !context.wallpaperCatalog->error().empty())
            wallpaperDirNote = context.wallpaperCatalog->error();
    }
    textRow(wallpaperGroup, "wallpaperDir", "壁纸目录", "appearance.wallpaperDir", wallpaperDirPlaceholder, "",
            wallpaperDir, true, wallpaperDirNote, "壁纸 目录 文件夹 壁纸库 扫描 切换 wallpaper dir folder library");
    choice(wallpaperGroup, "wallpaperMode", "显示模式", "appearance.wallpaperMode",
           {"crop", "fit", "stretch", "tile", "center"}, {"裁剪填充", "完整显示", "拉伸", "平铺", "居中"}, "crop",
           true, "", "壁纸 wallpaper mode");
    toggle(wallpaperGroup, "wallpaperRecursive", "包含子目录", "appearance.wallpaperRecursive", false, true, "",
           "壁纸 目录 递归 扫描 recursive subfolders");
    addRow(wallpaperGroup, "wallpaperCycleInterval", "自动切换间隔", "choice", {0, 5, 15, 30, 60, 180, 1440},
           {"关闭", "5 分钟", "15 分钟", "30 分钟", "1 小时", "3 小时", "每天"},
           0, value("appearance.wallpaperCycleInterval", 0), "appearance.wallpaperCycleInterval",
           true, "", "壁纸 定时 自动切换 轮换 interval slideshow");
    choice(wallpaperGroup, "wallpaperCycleOrder", "切换顺序", "appearance.wallpaperCycleOrder",
           {"sequential", "random"}, {"按顺序", "随机"}, "sequential", true, "",
           "壁纸 定时 自动切换 轮换 顺序 随机 shuffle cycle order");

    const string parallaxOffNote =
        parallaxForce ? "开启「横向视差」或「纵向视差」后可用" : "开启「壁纸视差」后可用";
    const string forceOnlyNote = "「壁纸视差」选「自定义」后可用";
    addRow(wallpaperGroup, "wallpaperParallax", "壁纸视差", "choice", {Json("adaptive"), Json("force"), Json("off")},
           {"自动", "自定义", "关闭"}, Json("adaptive"), Json(parallaxPolicy), "appearance.wallpaperParallax",
           true, "", "壁纸 视差 自动 自定义 自适应 强制 关闭 parallax wallpaper");
    toggle(wallpaperGroup, "wallpaperParallaxHorizontal", "横向视差", "appearance.wallpaperParallaxHorizontal", true,
           parallaxForce, parallaxForce ? "" : forceOnlyNote, "壁纸 视差 横向 窗口 parallax horizontal");
    addRow(wallpaperGroup, "wallpaperParallaxVertical", "纵向视差", "toggle", {false, true}, {"", ""}, Json(false),
           Json(parallaxVert), "appearance.wallpaperParallaxVertical", parallaxForce,
           parallaxForce ? "" : forceOnlyNote, "壁纸 视差 纵向 工作区 parallax vertical workspace");
    choice(wallpaperGroup, "wallpaperParallaxMode", "视差分配", "appearance.wallpaperParallaxMode",
           {"adaptive", "fixed"}, {"按窗口数均分", "按固定列数"}, "adaptive", parallaxAnyActive,
           parallaxAnyActive ? "" : parallaxOffNote, "壁纸 视差 均分 固定 列数 百分比 parallax mode adaptive");
    slider(wallpaperGroup, "wallpaperParallaxSpan", "视差跨度", "appearance.wallpaperParallaxSpan", 2, 8, 1, 1.0, " 列", 4,
           parallaxAnyActive && !parallaxAdaptive,
           !parallaxAnyActive ? parallaxOffNote : (parallaxAdaptive ? "视差分配选「按固定列数」后可用" : ""),
           "壁纸 视差 列数 范围 parallax span columns");
    choice(wallpaperGroup, "wallpaperParallaxSingleAlign", "单窗/单区对齐", "appearance.wallpaperParallaxSingleAlign",
           {"center", "start"}, {"居中", "最左 / 最顶"}, "center", parallaxAnyActive,
           parallaxAnyActive ? "" : parallaxOffNote, "壁纸 视差 单个 工作区 居中 左侧 parallax single align center");
    bool autoPureNatural = false;
    if (parallaxPolicy == "adaptive" && context.wallpaperSourceWidth > 0 && context.wallpaperSourceHeight > 0 &&
        context.outputWidth > 0.f && context.outputHeight > 0.f) {
        if (wallpaperMode == "crop") {
            const float rectAspect = context.outputWidth / context.outputHeight;
            const float texAspect = float(context.wallpaperSourceWidth) / float(context.wallpaperSourceHeight);
            const float baseScaleX = texAspect > rectAspect ? rectAspect / texAspect : 1.f;
            const float baseScaleY = texAspect > rectAspect ? 1.f : texAspect / rectAspect;
            autoPureNatural = (baseScaleX < 0.992f) || (baseScaleY < 0.84f);
        } else if (wallpaperMode == "center") {
            autoPureNatural = float(context.wallpaperSourceWidth) > context.outputWidth + 1.f ||
                              float(context.wallpaperSourceHeight) > context.outputHeight + 1.f;
        }
    }
    const bool zoomEnabled = parallaxAnyActive && !autoPureNatural;
    const string zoomNote = !parallaxAnyActive ? parallaxOffNote
                                               : (autoPureNatural ? "当前壁纸已自然超出，无需额外放大" : "");
    slider(wallpaperGroup, "wallpaperParallaxZoom", parallaxAdaptive ? "放大留边上限" : "最小放大留边",
           "appearance.wallpaperParallaxZoom", 0, 30, 5, 100.0, "%", 0.15, zoomEnabled,
           zoomNote, "壁纸 视差 放大 留边 parallax zoom overscan");
    choice(wallpaperGroup, "wallpaperParallaxCurve", "视差动效", "appearance.wallpaperParallaxCurve",
           {"smooth", "heavy", "sync"}, {"远景丝滑", "远景弹簧", "紧跟窗口"}, "smooth", parallaxAnyActive,
           parallaxAnyActive ? "" : parallaxOffNote,
           "壁纸 视差 动效 动画 曲线 丝滑 厚重 同步 弹簧 parallax curve animation");

    const bool overviewBg = boolean("appearance.overviewBackground", false);
    const bool overviewSolid = boolean("appearance.overviewBackgroundSolid", false);
    toggle(0, "overviewBackground", "概览背景", "appearance.overviewBackground", false, true, "",
           "概览 背景 模糊 overview backdrop wallpaper");
    toggle(0, "overviewBackgroundSolid", "概览纯色背景", "appearance.overviewBackgroundSolid", false, overviewBg,
           overviewBg ? "" : "开启「概览背景」后可用", "概览 纯色 overview solid");
    slider(0, "overviewBackgroundBlur", "概览模糊", "appearance.overviewBackgroundBlur", 0, 100, 5, 100.0, "%", 0.4,
           overviewBg && !overviewSolid,
           overviewBg ? (overviewSolid ? "关闭「概览纯色背景」后可用" : "") : "开启「概览背景」后可用",
           "概览 模糊 overview blur");
    slider(0, "overviewBackgroundTint", "概览着色", "appearance.overviewBackgroundTint", 0, 100, 5, 100.0, "%", 0.5,
           overviewBg, overviewBg ? "" : "开启「概览背景」后可用", "概览 着色 透明度 overview tint");
    const bool lockClockAvail = !context.clockPlacement || context.clockPlacement->ready();
    const string lockClockHint = context.clockPlacement ? context.clockPlacement->hint() : string();
    toggle(0, "lockClockAutoPlacement", "锁屏时钟自动定位", "appearance.lockClockAutoPlacement", true,
           lockClockAvail, lockClockAvail ? "" : lockClockHint,
           "锁屏 时钟 自动定位 避让 lock clock auto placement");
    const string colorSchemeRaw = lowerText(stringValue("appearance.colorScheme", "auto"));
    const string colorScheme = colorSchemeRaw == "dark" || colorSchemeRaw == "light" ? colorSchemeRaw : "auto";
    choice(0, "colorScheme", "配色方案", "appearance.colorScheme", {"auto", "dark", "light"},
           {"自动", "深色", "浅色"}, "auto");
    const bool automatic = colorScheme == "auto";
    const string autoModeRaw = lowerText(stringValue("appearance.colorSchemeAutoMode", "time"));
    const string autoMode =
        autoModeRaw == "location" || autoModeRaw == "system" ? autoModeRaw : "time";
    choice(0, "colorSchemeAutoMode", "自动模式", "appearance.colorSchemeAutoMode",
           {"time", "location", "system"}, {"跟随时间", "跟随位置", "跟随系统"}, "time", automatic,
           automatic ? "" : "配色方案选「自动」后可用");

    const bool autoTime = automatic && autoMode == "time";
    const bool autoLocation = automatic && autoMode == "location";
    const string latitudeText = stringValue("appearance.autoLatitude", "");
    const string longitudeText = stringValue("appearance.autoLongitude", "");
    double latitude = 0, longitude = 0;
    const bool coordsValid =
        parseLatitude(latitudeText, latitude) && parseLongitude(longitudeText, longitude);
    string effectiveSunrise, effectiveSunset;
    if (coordsValid) {
        GDateTime *now = g_date_time_new_now_local();
        if (now) {
            const auto solar = solarTimesForDate(now, latitude, longitude);
            g_date_time_unref(now);
            effectiveSunrise = minutesText(solar.sunrise);
            effectiveSunset = minutesText(solar.sunset);
        }
    }
    string timeNote;
    if (!autoTime) {
        if (autoLocation)
            timeNote = coordsValid ? "按位置算出 " + effectiveSunrise + "～" + effectiveSunset
                                   : "填写经纬度或解析城市后自动计算";
        else
            timeNote = "自动模式选「跟随时间」后可用";
    }
    textRow(0, "autoSunrise", "日出时间", "appearance.autoSunrise", "06:30", "06:30",
            stringValue("appearance.autoSunrise", "06:30"), autoTime, timeNote, "日出 sunrise time");
    textRow(0, "autoSunset", "日落时间", "appearance.autoSunset", "18:30", "18:30",
            stringValue("appearance.autoSunset", "18:30"), autoTime, timeNote, "日落 sunset time");
    const string locationError = context.locationError ? *context.locationError : string();
    string cityNote;
    if (!locationError.empty())
        cityNote = locationError;
    else if (!autoLocation)
        cityNote = "自动模式选「跟随位置」后可用";
    textRow(0, "autoCity", "城市", "appearance.autoCity", "上海", "",
            stringValue("appearance.autoCity", ""), autoLocation, cityNote, "城市 city location");
    const string locationBlocked = "自动模式选「跟随位置」后可用";
    textRow(0, "autoLatitude", "纬度", "appearance.autoLatitude", "31.23", "", latitudeText, autoLocation,
            autoLocation ? "" : locationBlocked, "纬度 latitude 坐标");
    textRow(0, "autoLongitude", "经度", "appearance.autoLongitude", "121.47", "", longitudeText, autoLocation,
            autoLocation ? "" : locationBlocked, "经度 longitude 坐标");

    const bool adaptation = boolean("appearance.themeAdaptation", true);
    const bool useLight = context.palette ? context.palette->light : look.light;
    auto appendPaletteSwatches = [](AppIndex::Card &card, const NativePalette &p, bool five) {
        card.hasPalette = true;
        card.surface = colorRole(p.surface);
        card.swatches.push_back(colorRole(p.primary));
        card.swatches.push_back(colorRole(p.tertiary));
        if (five) {
            card.swatches.push_back(colorRole(p.primaryContainer));
            card.swatches.push_back(colorRole(p.surfaceContainerHigh));
        } else {
            card.swatches.push_back(colorRole(p.surfaceContainerHigh));
            card.swatches.push_back(colorRole(p.outline));
        }
        if (five)
            card.swatches.push_back(colorRole(p.outline));
    };
    static const array<pair<string, string>, 8> themeCards = {{
        {"tonal-spot", "色调"}, {"content", "原色"},        {"fruit-salad", "果盘"},
        {"rainbow", "彩虹"},    {"monochrome", "单色"},     {"vibrant", "鲜活"},
        {"faithful", "忠实"},   {"muted", "柔和"},
    }};
    vector<AppIndex::Card> dynamicCards;
    string dynamicKeywords = "theme scheme 主题 模板 配色 ";
    const string currentScheme =
        value("appearance.themeScheme", Json("tonal-spot")).is_string()
            ? value("appearance.themeScheme", Json("tonal-spot")).get<string>()
            : "tonal-spot";
    int dynamicSelected = 0;
    for (size_t i = 0; i < themeCards.size(); ++i) {
        const auto &[id, label] = themeCards[i];
        AppIndex::Card card;
        card.id = id;
        card.label = label;
        const PreviewPair *pair = nullptr;
        if (context.palettes)
            if (auto it = context.palettes->previews().find(id); it != context.palettes->previews().end())
                pair = &it->second;
        const NativePalette *chosen = nullptr;
        if (pair) {
            if (useLight)
                chosen = pair->hasLight ? &pair->light : (pair->hasDark ? &pair->dark : nullptr);
            else
                chosen = pair->hasDark ? &pair->dark : (pair->hasLight ? &pair->light : nullptr);
        }
        if (chosen) {
            appendPaletteSwatches(card, *chosen, false);
        } else {
            card.hasPalette = false;
            for (int k = 0; k < 4; ++k)
                card.swatches.push_back({0, 0, 0, 0});
        }
        card.busy = context.palettes &&
                    (context.palettes->busyScheme() == id || context.palettes->previewPending(id));
        if (id == currentScheme)
            dynamicSelected = int(i);
        dynamicKeywords += id + " " + label + " ";
        dynamicCards.push_back(std::move(card));
    }
    cardsRow(0, "themeScheme", "主题模板", "appearance.themeScheme", dynamicKeywords, adaptation,
             adaptation ? "" : "开启「壁纸主题色」后生效", dynamicCards, dynamicSelected, 0);

    slider(0, "panelOpacity", "面板不透明度", "appearance.panelOpacity", 35, 100, 5, 100.0, "%", 0.9);
    const bool screenRounded = boolean("appearance.screenRoundedCorners", true);
    toggle(0, "screenRoundedCorners", "屏幕伪圆角", "appearance.screenRoundedCorners", true);
    slider(0, "screenCornerRadius", "屏幕圆角半径", "appearance.screenCornerRadius", 0, 32, 1, 1.0, "", 16,
           screenRounded, screenRounded ? "" : "开启「屏幕伪圆角」后可用");
    toggle(0, "themeAdaptation", "壁纸主题色", "appearance.themeAdaptation", true);

    vector<AppIndex::Card> presetCards;
    string presetKeywords = "配色 preset scheme 配色方案 presetscheme ";
    const string currentPreset = stringValue("appearance.presetScheme", "");
    int presetSelected = -1;
    if (context.presets)
        for (const auto &entry : context.presets->entries()) {
            AppIndex::Card card;
            card.id = entry.name;
            card.label = entry.display;
            const NativePalette *chosen = nullptr;
            if (useLight)
                chosen = entry.hasLight ? &entry.light : (entry.hasDark ? &entry.dark : nullptr);
            else
                chosen = entry.hasDark ? &entry.dark : (entry.hasLight ? &entry.light : nullptr);
            if (chosen) {
                appendPaletteSwatches(card, *chosen, true);
            } else {
                card.hasPalette = false;
                for (int k = 0; k < 5; ++k)
                    card.swatches.push_back({0, 0, 0, 0});
            }
            if (entry.name == currentPreset)
                presetSelected = int(presetCards.size());
            presetKeywords += entry.name + " " + entry.display + " ";
            presetCards.push_back(std::move(card));
        }
    cardsRow(0, "presetScheme", "配色方案", "appearance.presetScheme", presetKeywords, !adaptation,
             adaptation ? "关闭「壁纸主题色」后生效" : "", presetCards, presetSelected, -1);

    toggle(0, "syncSystemTheme", "同步系统亮暗", "appearance.syncSystemTheme", true);
    toggle(0, "syncAppThemes", "同步应用主题", "appearance.syncAppThemes", false);
    toggle(0, "terminalClearText", "透明终端清晰字", "appearance.terminalClearText", true);
    toggle(0, "ripplePulseEnabled", "辉光脉冲", "appearance.ripplePulseEnabled", true);
    toggle(0, "flashGlowEnabled", "闪烁光晕", "appearance.flashGlowEnabled", true);
    choice(0, "niriAnimationPreset", "窗口动画预设", "appearance.niriAnimationPreset",
           {"squash", "toss", "tilt3d", "sweep", "wave", "custom"},
           {"弹性错相 (B)", "轻抛回正 (A)", "透视起身 (C)", "斜向扫光", "波浪幕布", "跟随 Niri 配置"},
           "squash", true, "",
           "niri 窗口 动画 预设 弹性 错相 轻抛 透视 扫光 波浪 animation preset");
    choice(0, "reducedMotionMode", "减弱动效", "appearance.reducedMotionMode", {"off", "auto", "on"},
           {"关闭", "电池自动", "始终开启"}, "off", true, "", "省电 动效 reduced motion power save");

    // 1 · 顶部栏
    slider(1, "height", "顶部栏高度", "bar.height", 40, 64, 1, 1.0, " px", 48, true, "范围 40 到 64 像素");
    choice(1, "position", "栏位置", "bar.position", {"top", "bottom"}, {"顶部", "底部"}, "top");
    const bool floating = boolean("bar.floating", false);
    toggle(1, "floating", "浮动模式", "bar.floating", false);
    slider(1, "floatingMargin", "浮动边距", "bar.floatingMargin", 0, 24, 1, 1.0, " px", 4, floating,
           floating ? "" : "开启「浮动模式」后可用");
    slider(1, "cornerRadius", "圆角半径", "bar.cornerRadius", 0, 24, 1, 1.0, " px", 12, true, "范围 0 到 24 像素");
    toggle(1, "autoHideFullscreen", "全屏时自动隐藏", "bar.autoHideFullscreen", true);

    // 2 · 通知
    toggle(2, "dnd", "勿扰模式", "notifications.dnd", false);
    slider(2, "maxVisible", "最多显示数量", "notifications.maxVisible", 1, 8, 1, 1.0, "", 3);
    choice(2, "noticePosition", "通知位置", "notifications.position",
           {"top-left", "top-right", "bottom-left", "bottom-right"}, {"左上", "右上", "左下", "右下"}, "top-right");
    slider(2, "timeoutLow", "低优先级超时", "notifications.timeoutLow", 2, 15, 1, 0.001, "s", 3000);
    slider(2, "timeout", "普通超时", "notifications.timeout", 2, 15, 1, 0.001, "s", 5000);
    slider(2, "timeoutCritical", "紧急超时", "notifications.timeoutCritical", 0, 15, 1, 0.001, "s", 0, true,
           "0 秒表示不自动消失");

    // 3 · 操控
    choice(3, "osdPosition", "OSD 与截图提示位置", "controls.osdPosition", {"top", "bottom"}, {"顶部", "底部"}, "top",
           true, "控制音量/亮度 OSD 与截屏按键提示条的弹出位置",
           "osd position top bottom 提示 位置 顶部 底部 截图 指示");
    slider(3, "volumeStep", "音量步长", "controls.volumeStep", 1, 20, 1, 100.0, "%", 0.05);
    slider(3, "brightnessStep", "亮度步长", "controls.brightnessStep", 1, 20, 1, 100.0, "%", 0.05);

    const string swStyle = stringValue("switcher.style", "grid");
    choice(3, "switcher.style", "Alt+Tab 切换器样式", "switcher.style", {"grid", "carousel", "compact", "icons"},
           {"卡片网格", "轮播预览", "紧凑列表", "纯图标条"}, "grid", true, "",
           "alt tab switcher style grid carousel compact icons 窗口 切换 样式 布局");
    toggle(3, "switcher.showThumbnails", "显示窗口实时缩略图", "switcher.showThumbnails", true, swStyle != "icons",
           swStyle == "icons" ? "纯图标条模式下不显示缩略图"
                              : "通过 Wayland 异步抓取窗口画面，保持瞬开手感",
           "alt tab switcher thumbnail preview 缩略图 实时 预览");
    choice(3, "switcher.defaultScope", "默认切换范围", "switcher.defaultScope", {"all", "workspace", "output", "app"},
           {"全部窗口", "当前工作区", "当前显示器", "同应用窗口"}, "all", true,
           "快捷键未显式指定作用域时生效", "alt tab switcher scope workspace output app 范围 作用域");
    slider(3, "switcher.cardScale", "切换器卡片缩放", "switcher.cardScale", 80, 130, 10, 1.0, "%", 100, true, "",
           "alt tab switcher scale size 卡片 大小 缩放");
    slider(3, "switcher.backdropOpacity", "切换器背景遮罩", "switcher.backdropOpacity", 0, 70, 5, 100.0, "%", 0.28,
           true, "", "alt tab switcher backdrop dim opacity 遮罩 暗化 透明度");
    toggle(3, "switcher.showHints", "显示快捷键提示", "switcher.showHints", true, true, "",
           "alt tab switcher hints 提示 快捷键");

    // 4 · 电源
    toggle(4, "lidScreenOff", "合盖保持运行", "power.lidScreenOff", true, true, "合盖仅关闭屏幕，不进入休眠",
           "合盖 熄屏 不休眠 lid");
    const string effectiveEnergy = power_policy::resolveEnergyMode(stringValue("power.energyMode", ""),
                                                                   boolean("power.reduceEffectsOnBattery", true));
    addRow(4, "energyMode", "界面节能", "choice", {Json("off"), Json("auto"), Json("on")},
           {"关闭", "使用电池时", "始终"}, Json("auto"), Json(effectiveEnergy), "power.energyMode", true, "",
           "省电 节能");
    toggle(4, "energyMotion", "节能时减弱动效", "power.energyMotion", true);
    toggle(4, "energyGlow", "节能时关闭光晕", "power.energyGlow", true);
    toggle(4, "energySpectrum", "节能时关闭频谱", "power.energySpectrum", true);

    const bool weekly = findPath(settings, "power.chargeAllowDays") != nullptr;
    const bool scheduled = boolean("power.chargeScheduleEnabled", false);
    if (weekly || scheduled || findPath(settings, "power.chargeScheduleStart")) {
        toggle(4, "chargeScheduleEnabled", weekly ? "定时允许充满" : "旧版定时限充", "power.chargeScheduleEnabled",
               false, true, "在电池侧栏选择每周开始日", "定时 充电 时段 schedule");
        const string end = weekly ? "05:30" : "07:00";
        textRow(4, "chargeScheduleStart", weekly ? "开始允许充满" : "限充开始时间", "power.chargeScheduleStart",
                "22:00", "22:00", stringValue("power.chargeScheduleStart", "22:00"), scheduled, "");
        textRow(4, "chargeScheduleEnd", weekly ? "恢复限充" : "限充结束时间", "power.chargeScheduleEnd",
                end, end, stringValue("power.chargeScheduleEnd", end), scheduled, "");
    }

    // 5 · 组件
    toggle(5, "clock.showDate", "时钟显示日期", "widgetSettings.clock.showDate", true);
    const bool showDate = boolean("widgetSettings.clock.showDate", true);
    toggle(5, "clock.showDateWhenSimplified", "简化时仍显示日期", "widgetSettings.clock.showDateWhenSimplified", false,
           showDate, showDate ? "" : "开启「时钟显示日期」后可用");
    toggle(5, "activeWindow.showIcon", "当前窗口显示图标", "widgetSettings.activeWindow.showIcon", true);
    slider(5, "activeWindow.maxWidth", "当前窗口最大宽度", "widgetSettings.activeWindow.maxWidth", 120, 480, 20, 1.0,
           " px", 240);
    choice(5, "brightness.levelReadout", "亮度读数", "widgetInstanceSettings.brightness:0.levelReadout",
           {"transient", "always", "off"}, {"短暂显示", "始终显示", "关闭"}, "transient");
    choice(5, "volume.deviceReadout", "音量设备读数", "widgetInstanceSettings.volume:0.deviceReadout",
           {"transient", "always", "off"}, {"短暂显示", "始终显示", "关闭"}, "transient");
    toggle(5, "battery.showStateLabel", "电池显示状态文字", "widgetInstanceSettings.battery:0.showStateLabel", true);
    vector<Json> mediaWidths;
    vector<string> mediaLabels;
    for (int n = 120; n <= 360; n += 20) {
        mediaWidths.push_back(n);
        mediaLabels.push_back(to_string(n) + " px");
    }
    addRow(5, "media.minWidth", "媒体组件最小宽度", "slider", mediaWidths, mediaLabels, 180,
           value("widgetInstanceSettings.media:0.minWidth", 180), "widgetInstanceSettings.media:0.minWidth");

    // 6 · 截图与 OCR
    toggle(6, "screenshot.freezeScreen", "截图时冻结画面", "screenshot.freezeScreen", true, true,
           "开启后先冻结所有屏幕画面再框选，便于捕捉动态内容与像素取色", "screenshot freeze 截图 冻结");
    toggle(6, "screenshot.smartDetect", "智能选区识别", "screenshot.smartDetect", true, true,
           "悬停自动识别窗口与界面区域，滚轮或 Tab 切换层级，Alt 临时关闭吸附",
           "screenshot smart detect window region 智能 选区 识别 窗口 吸附");
    toggle(6, "screenshot.confirmRegion", "选区后显示操作栏", "screenshot.confirmRegion", true, true,
           "开启后可在选区上微调尺寸、标注或执行 OCR；关闭则松手立即保存/复制",
           "screenshot confirm toolbar annotate 选区 确认 操作栏 标注");
    toggle(6, "screenshot.rememberLastRegion", "记住上次选区", "screenshot.rememberLastRegion", false, true,
           "再次截图时预选上一次的区域", "screenshot remember region 记住 选区");
    toggle(6, "screenshot.showMagnifier", "像素放大镜与取色", "screenshot.showMagnifier", true, true,
           "冻结选区时显示像素网格放大镜与 #RRGGBB 色值", "screenshot magnifier loupe color 放大镜 取色");
    toggle(6, "screenshot.showDimensions", "显示选区尺寸与提示", "screenshot.showDimensions", true, true, "",
           "screenshot dimensions badge hint 尺寸 提示");
    toggle(6, "screenshot.showCursor", "包含鼠标指针", "screenshot.showCursor", false, true, "",
           "screenshot cursor pointer 鼠标 指针");
    slider(6, "screenshot.dimOpacity", "遮罩暗度", "screenshot.dimOpacity", 0, 90, 5, 100.0, "%", 0.58, true, "",
           "screenshot dim opacity scrim 遮罩 暗度");
    toggle(6, "screenshot.saveToFile", "保存到文件", "screenshot.saveToFile", true, true, "",
           "screenshot save file 保存 文件");
    toggle(6, "screenshot.copyToClipboard", "复制到剪贴板", "screenshot.copyToClipboard", true, true, "",
           "screenshot copy clipboard 复制 剪贴板");
    const string shotDirErr = context.screenshotDirError ? *context.screenshotDirError : "";
    textRow(6, "screenshotDir", "截图保存目录", "screenshot.directory", "默认 ~/Pictures/Screenshots", "",
            stringValue("screenshot.directory", ""), true, shotDirErr,
            "screenshot directory folder path 保存 目录 路径");
    textRow(6, "screenshot.filenamePattern", "文件名模板", "screenshot.filenamePattern", "screenshot_%Y%m%d_%H%M%S",
            "screenshot_%Y%m%d_%H%M%S", stringValue("screenshot.filenamePattern", "screenshot_%Y%m%d_%H%M%S"), true,
            "支持 strftime 时间占位符", "screenshot filename pattern 文件名 模板");
    toggle(6, "screenshot.appendModeSuffix", "文件名追加模式后缀", "screenshot.appendModeSuffix", true, true,
           "例如 -region / -fullscreen / -window / -annotated", "screenshot suffix 后缀");
    const string shotFmt = stringValue("screenshot.format", "png");
    choice(6, "screenshot.format", "保存格式", "screenshot.format", {"png", "webp", "jpeg", "jxl"},
           {"PNG（无损）", "WebP", "JPEG", "JPEG XL"}, "png", true, "", "screenshot format png webp jpeg jxl 格式");
    slider(6, "screenshot.quality", "压缩质量", "screenshot.quality", 50, 100, 5, 1.0, "%", 90, shotFmt != "png",
           shotFmt == "png" ? "PNG 为无损格式，无需设置质量" : "", "screenshot quality 质量");
    const bool pipeOn = boolean("screenshot.pipeToCommand", false);
    toggle(6, "screenshot.pipeToCommand", "管道输出到外部命令", "screenshot.pipeToCommand", false, true,
           "将 PNG 字节流通过 stdin 发送给自定义脚本或外部标注工具", "screenshot pipe command 管道 命令");
    textRow(6, "screenshot.pipeCommand", "外部管道命令", "screenshot.pipeCommand", "例如 satty -f -", "",
            stringValue("screenshot.pipeCommand", ""), pipeOn,
            pipeOn ? "可通过 $AFLOAT_SCREENSHOT_PATH 获取目标路径" : "开启「管道输出到外部命令」后可用",
            "screenshot pipe command 管道 命令");

    // Optional OCR controls inside the Screenshot section.
    const bool ocrOn = boolean("screenshot.ocrEnabled", true);
    toggle(6, "screenshot.ocrEnabled", "启用 OCR 文字识别（可选）", "screenshot.ocrEnabled", true, true,
           context.ocrStatusNote, "ocr text recognition tesseract 可选 文字 识别 扫描");
    const string ocrBe = stringValue("screenshot.ocrBackend", "auto");
    choice(6, "screenshot.ocrBackend", "OCR 引擎", "screenshot.ocrBackend", {"auto", "tesseract", "command"},
           {"自动检测", "Tesseract", "自定义命令"}, "auto", ocrOn, ocrOn ? "" : "开启「启用 OCR 文字识别」后可用",
           "ocr backend engine tesseract command 引擎");
    vector<string> langVals = {"auto", "chi_sim+eng", "eng", "chi_tra+eng", "jpn+eng"};
    vector<string> langLabels = {"自动匹配", "简体中文 + 英文 (chi_sim+eng)", "英文 (eng)", "繁体中文 + 英文 (chi_tra+eng)",
                                 "日文 + 英文 (jpn+eng)"};
    for (const auto &installed : context.ocrAvailableLangs) {
        if (ranges::find(langVals, installed) == langVals.end()) {
            langVals.push_back(installed);
            langLabels.push_back(installed);
        }
    }
    choice(6, "screenshot.ocrLanguage", "OCR 识别语言", "screenshot.ocrLanguage", langVals, langLabels, "auto",
           ocrOn && ocrBe != "command", ocrOn ? "" : "开启「启用 OCR 文字识别」后可用",
           "ocr language chi_sim eng 语言 中文 英文");
    choice(6, "screenshot.ocrPsm", "OCR 版面模式", "screenshot.ocrPsm", {"auto", "3", "6", "7", "11"},
           {"自动推断", "自动版面 (PSM 3)", "统一文本块 (PSM 6)", "单行文本 (PSM 7)", "稀疏文字 (PSM 11)"}, "auto",
           ocrOn && ocrBe != "command", "", "ocr psm layout 版面 模式");
    toggle(6, "screenshot.ocrAutoCopy", "OCR 后自动复制文字", "screenshot.ocrAutoCopy", true, ocrOn, "",
           "ocr auto copy clipboard 自动 复制");
    toggle(6, "screenshot.ocrShowResult", "显示 OCR 结果面板", "screenshot.ocrShowResult", true, ocrOn,
           "关闭则静默复制到剪贴板并弹出通知预览", "ocr result panel popup 结果 面板");
    textRow(6, "screenshot.ocrCommand", "自定义 OCR 命令", "screenshot.ocrCommand",
            "例如 rapidocr $AFLOAT_OCR_IMAGE", "", stringValue("screenshot.ocrCommand", ""),
            ocrOn && ocrBe == "command",
            ocrBe == "command" ? "通过 stdin 或 $AFLOAT_OCR_IMAGE 接收 PNG，stdout 输出识别文字"
                               : "将 OCR 引擎切换为「自定义命令」后可用",
            "ocr custom command rapidocr paddleocr 自定义 命令");

    Json colors = Json::array();
    // Mirror LazerTheme.qml's 5-level surface ladder and slider/reset roles:
    //   rail < control/search < card < panel < section
    const Color sectionC = look.section;
    const Color navC = look.inactive;
    const Color warningC = look.warning;
    const Color toggleOffC = look.toggleOff;
    const Color trackC = look.track;
    const Color thumbC = look.sliderThumb;
    const Color controlC = look.controlSurface;
    const Color resetC = look.resetSurface;
    const Color resetHoverC = look.resetHover;
    for (const Color &c : {sectionC, navC, warningC, toggleOffC, trackC, thumbC, controlC, resetC, resetHoverC}) {
        const auto entry = colorRole(c);
        colors.push_back(Json::array({entry[0], entry[1], entry[2], entry[3]}));
    }

    Json view = {{"sections", {"外观", "顶部栏", "通知", "操控", "电源", "组件", "截图", "壁纸"}},
                 {"sectionKeys", {"appearance", "bar", "notifications", "controls", "power", "widgets", "screenshot", "wallpaper"}},
                 {"icons", {"settings.svg", "podium.svg", "bell.svg", "control-center.svg", "power.svg",
                            "widget-add.svg", "screenshot.svg", "wallpaper.svg"}},
                 {"title", "壳层设置"},
                 {"empty", "无匹配项"},
                 {"placeholder", "搜索设置"},
                 {"colors", colors},
                 {"rows", std::move(rows)}};
    const string snapshotText = to_string(index.preferences.revision + 1) + ":" + view.dump();
    return index.setPreferences(snapshotText, true);
}
