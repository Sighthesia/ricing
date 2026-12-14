#pragma once
#include <gio/gio.h>
#include <algorithm>
#include <memory>
#include <sstream>
#include <string_view>

namespace launcher {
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
