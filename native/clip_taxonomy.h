#pragma once
#include <gio/gio.h>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <memory>
#include <sstream>
#include <string_view>

namespace launcher {
inline std::string formatClipTime(int64_t ms) {
    if (ms <= 0)
        return {};
    const time_t nowSec = std::time(nullptr);
    const time_t sec = static_cast<time_t>(ms / 1000);
    if (nowSec >= sec && nowSec - sec < 60)
        return "刚刚";
    struct tm local{}, nowLocal{};
    if (!localtime_r(&sec, &local) || !localtime_r(&nowSec, &nowLocal))
        return {};
    char buf[32];
    if (local.tm_year == nowLocal.tm_year && local.tm_yday == nowLocal.tm_yday) {
        std::snprintf(buf, sizeof(buf), "%02d:%02d", local.tm_hour, local.tm_min);
    } else if (local.tm_year == nowLocal.tm_year && local.tm_yday + 1 == nowLocal.tm_yday) {
        std::snprintf(buf, sizeof(buf), "昨天 %02d:%02d", local.tm_hour, local.tm_min);
    } else if (local.tm_year == nowLocal.tm_year) {
        std::snprintf(buf, sizeof(buf), "%02d-%02d %02d:%02d", local.tm_mon + 1, local.tm_mday,
                      local.tm_hour, local.tm_min);
    } else {
        std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d", local.tm_year + 1900,
                      local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
    }
    return buf;
}
// LauncherCategories.js supplies the regex literals and command lists at build
// time. Classify only the short list summary, never decode every history item.
inline int clipCategory(const std::string &summary) {
    struct Rule {
        int category;
        std::unique_ptr<GRegex, decltype(&g_regex_unref)> regex;
        Rule(int id, const char *expression)
            : category(id), regex(g_regex_new(expression, G_REGEX_OPTIMIZE, G_REGEX_MATCH_DEFAULT, nullptr),
                                  g_regex_unref) {}
    };
    static const Rule rules[]{
#include "clipboard.inc"
    };
    if (summary.starts_with("[[ binary data") || summary.starts_with("[[binary data"))
        return 4;
    g_autofree char *trimmed = g_strdup(summary.c_str());
    g_strstrip(trimmed);
    for (const auto &rule : rules)
        if (rule.regex && g_regex_match(rule.regex.get(), trimmed, G_REGEX_MATCH_DEFAULT, nullptr))
            return rule.category;
    return 1;
}

// cliphist emits a summary, not the actual file. Only display metadata
// present in the row; never count a truncated text summary as the full clip.
inline void describeClip(App &app) {
    if (app.category == 4) {
        std::istringstream in(app.title.substr(app.title.find("data ") + 5));
        std::string amount, unit, format, dimensions;
        if (in >> amount >> unit >> format >> dimensions && dimensions.contains('x')) {
            app.title = "[图片] " + dimensions;
            app.comment = "image/" + format + "  ·  " + amount + " " + unit;
        } else {
            app.title = "二进制数据";
        }
    } else if (std::ranges::any_of(app.title, [](unsigned char c) { return c < 32 && c != '\t'; })) {
        app.title = "二进制数据";
        app.comment = "application/octet-stream";
    } else {
        app.comment = "text/plain";
    }
}

constexpr const char *clipChips[] = {"全部", "文本", "链接", "代码", "图片", "颜色", "数字"};
constexpr const char *clipIcons[] = {"layout.svg", "news.svg", "globe.svg", "code.svg", "desktop.svg", "", "playlist.svg"};
} // namespace launcher
