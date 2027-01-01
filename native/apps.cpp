#include "apps.h"
#include "launch_history.h"
#include <climits>
#include "resources.h"
#include "system/icon_resolver.h"
#include <algorithm>
#include <filesystem>
#include <sys/eventfd.h>
#include <unistd.h>
#include <stdexcept>
#include <unordered_map>
#include <nlohmann/json.hpp>
using namespace std;
namespace fs = std::filesystem;

string fold(const string &text) {
    g_autofree auto *s = g_utf8_strdown(text.c_str(), -1);
    return s;
}

// LauncherLogic.normalizeText collapses whitespace on both sides of the
// match. Keep original strings intact for editing, execution and copying.
string normalizedText(const string &text) {
    string out;
    out.reserve(text.size());
    bool space = false;
    for (auto p = text.c_str(); *p; p = g_utf8_next_char(p)) {
        const auto ch = g_utf8_get_char(p);
        if (g_unichar_isspace(ch) || ch == 0xfeff) {
            space = !out.empty();
            continue;
        }
        if (space)
            out += ' ';
        space = false;
        out.append(p, g_utf8_next_char(p) - p);
    }
    return out;
}

namespace {
struct Category {
    string id, icon;
    vector<string> exact, families;
};

const Category categories[] = {
    {"all", "layout.svg", {}, {}},
#include "categories.inc"
};
static_assert(size(categories) == 10);

int classify(const char *value) {
    g_auto(GStrv) tokens = g_strsplit(value ? value : "", ";", -1);
    for (bool family : {false, true}) {
        for (int i = 1; i < int(size(categories)); ++i) {
            const auto &bucket = categories[i];
            for (int j = 0; tokens[j]; ++j) {
                const auto word = fold(tokens[j]);
                for (auto &test : (family ? bucket.families : bucket.exact)) {
                    if (family ? (word.starts_with(test) || word.ends_with(test)) : word == test)
                        return i;
                }
            }
        }
    }
    return size(categories) - 1;
}

// Use the pinned Noctalia theme resolver on the index worker. Only the bar
// needs the additional name map for asynchronous StatusNotifierItem updates.
class Icons {
    IconResolver theme{true};
    unordered_map<string, string> paths;
    void add(const fs::path &root) {
        error_code ec;
        for (fs::directory_iterator it(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const auto &p = it->path();
            if (p.extension() == ".png" || p.extension() == ".svg" || p.extension() == ".ico")
                paths.try_emplace(p.stem().string(), p.string());
        }
    }

  public:
    auto releaseIcons() {
        vector<fs::path> dirs{g_get_user_data_dir()};
        for (auto d = g_get_system_data_dirs(); *d; ++d)
            dirs.emplace_back(*d);
        for (auto &d : dirs) {
            for (auto sz :
                 {"scalable", "48x48", "64x64", "32x32", "128x128", "256x256", "96x96", "24x24", "22x22", "512x512", "16x16"})
                add(d / "icons/hicolor" / sz / "apps");
            for (auto sz : {"scalable", "symbolic", "48x48", "32x32", "24x24", "22x22", "16x16"})
                for (auto group : {"status", "mimetypes", "devices", "actions"})
                    add(d / "icons/hicolor" / sz / group);
            add(d / "pixmaps");
        }
        for (auto d = g_get_system_data_dirs(); *d; ++d)
            for (auto themeName : {"Adwaita"})
                for (auto sz : {"scalable", "symbolic", "32x32", "48x48", "24x24", "22x22", "16x16"})
                    for (auto group : {"status", "mimetypes", "devices", "actions"})
                        add(fs::path(*d) / "icons" / themeName / sz / group);
        return std::move(paths);
    }
    string resolve(GIcon *icon) {
        if (G_IS_FILE_ICON(icon)) {
            g_autofree auto *file = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)));
            if (file)
                return file;
        } else if (G_IS_THEMED_ICON(icon)) {
            for (auto name = g_themed_icon_get_names(G_THEMED_ICON(icon)); *name; ++name) {
                if (const auto &path = theme.resolve(*name, 32); !path.empty())
                    return path;
            }
            for (auto name = g_themed_icon_get_names(G_THEMED_ICON(icon)); *name; ++name)
                if (auto path = theme.resolveSymbolicPreferred(*name, 32).path; !path.empty())
                    return path;
        }
        return theme.resolve("application-x-executable", 32);
    }
};
} // namespace

string categoryIcon(int index) { return categories[index].icon; }

AppIndex::AppIndex() : fd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    if (fd < 0)
        throw runtime_error("index eventfd");
}
AppIndex::~AppIndex() {
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    close(fd);
}

void AppIndex::refresh(bool includeTrayIcons) {
    if (worker.joinable()) {
        if (!failed)
            return;
        worker.join();
    }
    loaded = failed = false;
    worker = jthread([this, includeTrayIcons](stop_token stop) {
        if (auto s = getenv("AFLOAT_INDEX_DELAY_MS"))
            for (int ms = clamp(atoi(s), 0, 60000); ms > 0 && !stop.stop_requested(); ms -= 10)
                this_thread::sleep_for(chrono::milliseconds(min(ms, 10)));
        if (stop.stop_requested())
            return;
        g_autoptr(GMainContext) context = g_main_context_new();
        g_main_context_push_thread_default(context);
        stop_callback wake(stop, [context] { g_main_context_wakeup(context); });
        bool changed = true;
        // GIO delivers changes to this thread's context and re-arms the
        // monitor on enumeration. Never rescan icons on the Wayland thread.
        auto *monitor = g_app_info_monitor_get();
        bool first = true;
        g_signal_connect(monitor, "changed", G_CALLBACK(+[](GAppInfoMonitor *, gpointer flag) {
            *static_cast<bool *>(flag) = true;
        }), &changed);
        auto snapshot = managed ? string{} : LaunchHistory::snapshot();
        {
            lock_guard lock(publication);
            workerContext = context;
            initialRanks = move(snapshot);
        }
        for (;;) {
            // Drain even when shutdown immediately follows a successful launch.
            const bool stopping = stop.stop_requested();
            decltype(writes) batch;
            {
                lock_guard lock(publication);
                writes.swap(batch);
            }
            for (const auto &[id, ms] : batch)
                LaunchHistory::record(id, ms);
            if (stopping)
                break;
            if (!changed) {
                g_main_context_iteration(context, true);
                continue;
            }
            changed = false;
            if (g_strcmp0(getenv("AFLOAT_INDEX_FAIL"), "1") == 0) {
                lock_guard lock(publication);
                pendingFailure = true;
                eventfd_write(fd, 1);
                break;
            }
            if (!first)
                IconResolver::invalidateThemeContent();
            first = false;
            vector<App> next;
            Icons icons;
            GList *all = g_app_info_get_all();
            for (auto *item = all; item; item = item->next) {
                auto *info = G_APP_INFO(item->data);
                // Match DesktopEntries + LauncherAdapters, not the current
                // desktop's menu. OnlyShowIn is a menu filter; hidden and
                // NoDisplay entries remain excluded from the launcher.
                if (!G_IS_DESKTOP_APP_INFO(info) || !g_app_info_get_id(info) || !g_app_info_get_name(info) ||
                    g_desktop_app_info_get_is_hidden(G_DESKTOP_APP_INFO(info)) ||
                    g_desktop_app_info_get_nodisplay(G_DESKTOP_APP_INFO(info)))
                    continue;
                App app;
                app.info = {G_APP_INFO(g_object_ref(info)), g_object_unref};
                app.id = g_app_info_get_id(info);
                app.title = normalizedText(g_app_info_get_name(info));
                if (auto desc = g_app_info_get_description(info))
                    app.comment = desc;
                if (auto wm = g_desktop_app_info_get_startup_wm_class(G_DESKTOP_APP_INFO(info)))
                    app.wmClass = wm;
                const char *desktopCategories = g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(info));
                app.category = classify(desktopCategories);
                if (desktopCategories) {
                    string_view rest(desktopCategories);
                    while (!rest.empty()) {
                        const auto sep = rest.find(';');
                        const string_view tok = sep == string_view::npos ? rest : rest.substr(0, sep);
                        if (fold(string(tok)) == "terminalemulator") {
                            app.isTerminal = true;
                            break;
                        }
                        if (sep == string_view::npos)
                            break;
                        rest.remove_prefix(sep + 1);
                    }
                }
                const auto id = app.id.ends_with(".desktop") ? app.id.substr(0, app.id.size() - 8) : app.id;
                if (app.title.empty())
                    app.title = id;
                app.search = fold(normalizedText(app.title + " " + app.comment + " " + id + " " + categories[app.category].id));
                g_autofree auto *key = g_utf8_collate_key(app.title.c_str(), -1);
                app.sortKey = key;
                app.icon = icons.resolve(g_app_info_get_icon(info));
                next.push_back(move(app));
            }
            g_list_free_full(all, g_object_unref);
            auto paths = includeTrayIcons ? icons.releaseIcons() : decltype(pendingIcons){};
            lock_guard lock(publication);
            pending.swap(next);
            pendingIcons.swap(paths);
            pendingFailure = false;
            eventfd_write(fd, 1);
        }
        {
            lock_guard lock(publication);
            workerContext = nullptr;
        }
        g_object_unref(monitor);
        g_main_context_pop_thread_default(context);
    });
}

void AppIndex::collect() {
    eventfd_t count;
    string snapshot;
    {
        lock_guard lock(publication);
        if (eventfd_read(fd, &count) < 0)
            return;
        snapshot.swap(initialRanks);
        apps.swap(pending);
        iconPaths.swap(pendingIcons);
        failed = pendingFailure;
    }
    ++revision;
    loaded = true;
    if (!snapshot.empty())
        setRanks(snapshot);
    else
        applyRanks();
}

// The host is the only writer of launch-counts.json. An early snapshot
// can arrive before the desktop-entry worker hands back its first list.
bool AppIndex::setRanks(const string &snapshot) {
    auto data = nlohmann::json::parse(snapshot, nullptr, false);
    if (!data.is_object())
        return false;
    ranks.clear();
    for (const auto &[id, rank] : data.items()) {
        if (rank.is_array() && rank.size() == 2 && rank[0].is_number_integer() && rank[1].is_number_integer())
            ranks.emplace(id, make_pair(rank[0].get<int>(), rank[1].get<long>()));
    }
    applyRanks();
    return true;
}

static string rankId(const App &app) {
    return app.id.ends_with(".desktop") ? app.id.substr(0, app.id.size() - 8) : app.id;
}

void AppIndex::applyRanks() {
    for (auto &app : apps) {
        auto it = ranks.find(rankId(app));
        app.launches = it == ranks.end() ? 0 : it->second.first;
        app.lastUsed = it == ranks.end() ? 0 : it->second.second;
    }
}

void AppIndex::recordLaunch(App &app) {
    const auto now = g_get_real_time() / 1000;
    auto id = rankId(app);
    if (app.launches < INT_MAX)
        ++app.launches;
    app.lastUsed = max(app.lastUsed, static_cast<long>(now));
    ranks[id] = {app.launches, app.lastUsed};
    if (managed) {
        g_autofree auto escaped = g_uri_escape_string(id.c_str(), nullptr, false);
        printf("launched:%s\n", escaped);
        fflush(stdout);
        return;
    }
    lock_guard lock(publication);
    writes.emplace_back(move(id), now);
    if (workerContext)
        g_main_context_wakeup(workerContext);
}

// Display-only snapshot from the host. Never accept a program, an action
// payload or an arbitrary asset path from the catalog.
bool AppIndex::setCover(const string &snapshot) {
    auto data = nlohmann::json::parse(snapshot, nullptr, false);
    CoverStyle next;
    if (!managed || !data.is_array() || data.size() != next.labels.size() + next.colors.size())
        return false;
    size_t i = 0;
    for (auto &label : next.labels) {
        if (!data[i].is_string())
            return false;
        label = data[i++].get<string>();
    }
    for (auto &color : next.colors) {
        auto &channels = data[i++];
        if (!channels.is_array() || channels.size() != color.size() ||
            !ranges::all_of(channels, [](const auto &c) { return c.is_number() && c >= 0 && c <= 1; }))
            return false;
        color = channels.get<array<float, 4>>();
    }
    next.enabled = true;
    cover = move(next);
    return true;
}

bool AppIndex::setCommands(const string &snapshot) {
    auto rows = nlohmann::json::parse(snapshot, nullptr, false);
    if (!managed || !rows.is_array() || rows.size() > 32)
        return false;
    vector<App> next;
    for (const auto &row : rows) {
        if (!row.is_array() || row.size() != 7 || !ranges::all_of(row, [](const auto &v) { return v.is_string(); }))
            return false;
        const string id = row[0], glyph = row[1], label = row[2], category = row[3];
        auto bucket = ranges::find(categories, category, &Category::id);
        if (!id.starts_with("cmd-") || glyph.empty() || bucket == end(categories) || bucket == begin(categories) ||
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != string::npos ||
            glyph.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != string::npos)
            return false;
        auto &app = next.emplace_back();
        app.id = id;
        app.icon = resources::icons() + "/" + glyph + ".svg";
        app.category = int(bucket - begin(categories));
        app.title = row[4].get<string>();
        app.comment = row[5].get<string>();
        g_autofree auto *key = g_utf8_collate_key(label.c_str(), -1);
        app.sortKey = key;
        app.search = row[6].get<string>();
    }
    commands = move(next);
    return true;
}

bool AppIndex::setStandaloneCommands() {
    struct Row {
        const char *id, *glyph, *title, *comment, *keywords;
    };
    static constexpr array<Row, 12> rows{{
        {"cmd-lock", "lock", "锁屏", "锁定当前会话", "lock lockscreen 锁屏 锁定 锁定屏幕"},
        {"cmd-suspend", "suspend", "睡眠", "挂起系统", "suspend sleep 睡眠 挂起 休眠"},
        {"cmd-reboot", "reboot", "重启", "重新启动计算机", "reboot restart 重启 重新启动"},
        {"cmd-shutdown", "power", "关机", "关闭计算机", "shutdown poweroff power-off 关机 关闭电源"},
        {"cmd-logout", "logout", "注销", "结束当前会话", "logout log-out 注销 退出登录 登出"},
        {"cmd-wallpaper", "wallpaper", "壁纸切换器", "打开壁纸选择与切换侧栏",
         "wallpaper gallery switcher picker 壁纸 切换 选择 壁纸库 桌面背景"},
        {"cmd-wallpaper-next", "chevron-right", "下一张壁纸", "切换到壁纸库中的下一张壁纸",
         "wallpaper next switch 下一张 壁纸 切换"},
        {"cmd-wallpaper-random", "shuffle", "随机壁纸", "从壁纸库中随机切换一张壁纸",
         "wallpaper random shuffle 随机 壁纸 切换"},
        {"cmd-screenshot-region", "screenshot", "区域截图", "冻结画面并智能识别窗口与选区进行截图",
         "screenshot region capture snip 截图 截屏 选区 识别 标注"},
        {"cmd-screenshot-fullscreen", "screenshot", "全屏截图", "立即截取当前屏幕画面",
         "screenshot fullscreen screen 全屏 截图 截屏"},
        {"cmd-screenshot-window", "window", "窗口截图", "截取当前活动窗口",
         "screenshot window active 窗口 截图 截屏"},
        {"cmd-screenshot-ocr", "screenshot", "屏幕文字识别 (OCR)", "框选屏幕区域提取文字到剪贴板",
         "ocr scan text recognition screenshot 识别 文字 提取 截图 截屏"},
    }};
    auto bucket = ranges::find(categories, string("system"), &Category::id);
    if (bucket == end(categories) || bucket == begin(categories))
        return false;
    vector<App> next;
    for (const auto &row : rows) {
        auto &app = next.emplace_back();
        app.id = row.id;
        app.icon = resources::icons() + "/" + row.glyph + ".svg";
        app.category = int(bucket - begin(categories));
        app.title = row.title;
        app.comment = row.comment;
        g_autofree auto *key = g_utf8_collate_key(app.title.c_str(), -1);
        app.sortKey = key;
        app.search = fold(normalizedText(app.title + " " + app.comment + " " + row.keywords));
    }
    commands = move(next);
    return true;
}

string AppIndex::iconPath(const string &name) const {
    if (name.empty())
        return {};
    string raw = name;
    if (raw.starts_with("file://")) {
        g_autofree gchar *decoded = g_filename_from_uri(raw.c_str(), nullptr, nullptr);
        return decoded ? string(decoded) : string{};
    }
    if (auto q = raw.find("?path="); q != string::npos) {
        string file = raw.substr(0, q);
        string dir = raw.substr(q + 6);
        if (auto slash = file.rfind('/'); slash != string::npos)
            file = file.substr(slash + 1);
        return dir + "/" + file;
    }
    if (raw.starts_with('/'))
        return raw;
    if (raw.starts_with("image://icon/"))
        raw.erase(0, 13);
    if (auto q = raw.find('?'); q != string::npos)
        raw.erase(q);
    if (raw.empty())
        return {};

    auto lookup = [&](const string &key) -> string {
        auto it = iconPaths.find(key);
        if (it != iconPaths.end())
            return it->second;
        it = iconPaths.find(key + "-symbolic");
        if (it != iconPaths.end())
            return it->second;
        return {};
    };
    auto tryAlias = [&](const string &candidate) -> string {
        if (candidate.empty())
            return {};
        if (auto hit = lookup(candidate); !hit.empty())
            return hit;
        string low = fold(candidate);
        if (low != candidate)
            if (auto hit = lookup(low); !hit.empty())
                return hit;
        return {};
    };

    if (auto hit = tryAlias(raw); !hit.empty())
        return hit;
    if (raw == "fcitx_rime_latin") {
        for (auto alt : {"rime-latin", "fcitx-rime-latin", "fcitx_rime", "fcitx-rime"})
            if (auto hit = tryAlias(alt); !hit.empty())
                return hit;
    } else if (raw == "fcitx_rime_latin_upper") {
        for (auto alt : {"rime-latin-symbolic", "fcitx_rime_latin", "rime-latin"})
            if (auto hit = tryAlias(alt); !hit.empty())
                return hit;
    } else if (raw.starts_with("fcitx_rime")) {
        string dashed = raw;
        ranges::replace(dashed, '_', '-');
        if (auto hit = tryAlias(dashed); !hit.empty())
            return hit;
        if (auto hit = tryAlias(raw.substr(6)); !hit.empty())
            return hit;
    } else if (raw.starts_with("fcitx-")) {
        string underscored = raw;
        ranges::replace(underscored, '-', '_');
        if (auto hit = tryAlias(underscored); !hit.empty())
            return hit;
    }
    if (auto hit = tryAlias("org.fcitx.Fcitx5." + raw); !hit.empty())
        return hit;
    string alt = raw;
    ranges::replace(alt, '_', '-');
    if (alt != raw)
        if (auto hit = tryAlias(alt); !hit.empty())
            return hit;
    return {};
}

// Decode atomically. Search entries borrow no JSON storage and are only
// offered for a nonempty application query, never in recents or launch stats.
bool AppIndex::setPreferences(const string &snapshot, bool local) {
    const auto sep = snapshot.find(':');
    if ((!managed && !local) || (managed && local) || sep == string::npos)
        return false;
    const auto serial = snapshot.substr(0, sep);
    if (serial.empty() || serial.size() > 9 || serial.find_first_not_of("0123456789") != string::npos)
        return false;
    Preferences next;
    next.revision = stoi(serial);
    if (next.revision <= preferences.revision)
        return false;
    using Json = nlohmann::json;
    try {
        const auto data = Json::parse(snapshot.substr(sep + 1));
        next.title = data.at("title").get<string>();
        next.empty = data.at("empty").get<string>();
        next.placeholder = data.at("placeholder").get<string>();
        data.at("colors").get_to(next.colors);
        for (const auto &color : next.colors)
            for (float channel : color)
                if (!(channel >= 0 && channel <= 1))
                    return false;
        const auto &sections = data.at("sections");
        if (!sections.is_array() || sections.empty() || sections.size() > 16)
            return false;
        for (const auto &section : sections)
            if (!section.is_string() || section.get_ref<const string &>().empty() ||
                section.get_ref<const string &>().size() > 64)
                return false;
        next.sections = sections.get<vector<string>>();
        if (data.contains("sectionKeys")) {
            const auto &keys = data.at("sectionKeys");
            if (!keys.is_array() || keys.size() != next.sections.size())
                return false;
            for (const auto &key : keys) {
                if (!key.is_string())
                    return false;
                const auto &s = key.get_ref<const string &>();
                if (s.empty() || s.size() > 64)
                    return false;
                for (unsigned char c : s)
                    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
                        return false;
            }
            next.sectionKeys = keys.get<vector<string>>();
        } else {
            next.sectionKeys.reserve(next.sections.size());
            for (size_t k = 0; k < next.sections.size(); ++k)
                next.sectionKeys.push_back("section-" + to_string(k));
        }
        if (data.contains("icons")) {
            const auto &icons = data.at("icons");
            if (!icons.is_array() || icons.size() != next.sections.size())
                return false;
            for (const auto &icon : icons) {
                if (!icon.is_string())
                    return false;
                const auto &name = icon.get_ref<const string &>();
                if (name.size() < 5 || name.size() > 64 || !name.ends_with(".svg"))
                    return false;
                for (size_t k = 0; k + 4 < name.size(); ++k) {
                    const unsigned char c = name[k];
                    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
                        return false;
                }
            }
            next.icons = icons.get<vector<string>>();
        }
        const auto &rows = data.at("rows");
        if (!rows.is_array() || rows.empty() || rows.size() > 128)
            return false;
        auto entry = [&](int n, const string &title, const string &detail, const string &terms) {
            App &app = next.entries.emplace_back();
            app.id = "pref:" + to_string(n);
            app.title = title;
            app.comment = detail;
            app.icon = resources::icons() + "/settings.svg";
            app.search = fold(title + " " + terms);
            app.sortKey = title;
        };
        string sectionDetail;
        for (const auto &section : next.sections)
            sectionDetail += (sectionDetail.empty() ? "" : " · ") + section;
        entry(-1, next.title, sectionDetail, "settings 设置 preferences");
        for (const auto &item : rows) {
            int i = int(next.rows.size());
            auto &f = next.rows.emplace_back();
            item.at("group").get_to(f.group);
            item.at("key").get_to(f.key);
            item.at("title").get_to(f.title);
            item.at("kind").get_to(f.kind);
            const bool isText = f.kind == "text";
            const bool isCards = f.kind == "cards";
            const bool isPreview = f.kind == "wallpaperPreview";
            if (isText)
                item.at("text").get_to(f.text);
            item.at("note").get_to(f.note);
            item.at("labels").get_to(f.labels);
            item.at("value").get_to(f.value);
            item.at("reset").get_to(f.reset);
            item.at("enabled").get_to(f.enabled);
            item.at("changed").get_to(f.changed);
            if (item.contains("keywords")) {
                if (!item.at("keywords").is_string())
                    return false;
                f.keywords = item.at("keywords").get<string>();
                if (f.keywords.size() > 4096)
                    return false;
            }
            if (item.contains("defaultText")) {
                if (!item.at("defaultText").is_string())
                    return false;
                f.defaultText = item.at("defaultText").get<string>();
                if (f.defaultText.size() > 4096)
                    return false;
            }
            if (isCards) {
                if (item.contains("cardsActive")) {
                    if (!item.at("cardsActive").is_boolean())
                        return false;
                    f.cardsActive = item.at("cardsActive").get<bool>();
                }
                if (item.contains("cardsBlockedNote")) {
                    if (!item.at("cardsBlockedNote").is_string())
                        return false;
                    f.cardsBlockedNote = item.at("cardsBlockedNote").get<string>();
                    if (f.cardsBlockedNote.size() > 256)
                        return false;
                }
                auto readColor = [](const Json &color, std::array<float, 4> &out) {
                    if (!color.is_array() || color.size() != 4)
                        return false;
                    for (size_t k = 0; k < 4; ++k) {
                        if (!color[k].is_number())
                            return false;
                        const double value = color[k].get<double>();
                        if (!(value >= 0.0 && value <= 1.0))
                            return false;
                        out[k] = float(value);
                    }
                    return true;
                };
                if (item.contains("cards")) {
                    const auto &cards = item.at("cards");
                    if (!cards.is_array() || cards.size() > 64)
                        return false;
                    for (const auto &entry : cards) {
                        if (!entry.is_object())
                            return false;
                        Card card;
                        entry.at("id").get_to(card.id);
                        entry.at("label").get_to(card.label);
                        if (card.id.empty() || card.id.size() > 64 || card.label.size() > 64)
                            return false;
                        if (entry.contains("surface") && !readColor(entry.at("surface"), card.surface))
                            return false;
                        if (entry.contains("swatches")) {
                            const auto &swatches = entry.at("swatches");
                            if (!swatches.is_array() || swatches.size() < 4 || swatches.size() > 5)
                                return false;
                            for (const auto &swatch : swatches) {
                                std::array<float, 4> color{};
                                if (!readColor(swatch, color))
                                    return false;
                                card.swatches.push_back(color);
                            }
                        }
                        if (entry.contains("hasPalette")) {
                            if (!entry.at("hasPalette").is_boolean())
                                return false;
                            card.hasPalette = entry.at("hasPalette").get<bool>();
                        }
                        if (entry.contains("busy")) {
                            if (!entry.at("busy").is_boolean())
                                return false;
                            card.busy = entry.at("busy").get<bool>();
                        }
                        f.cards.push_back(std::move(card));
                    }
                }
            }
            if (isPreview) {
                if (!item.contains("preview") || !item.at("preview").is_object())
                    return false;
                const auto &p = item.at("preview");
                auto &wp = f.wallpaperPreview;
                if (p.contains("imagePath") && p.at("imagePath").is_string()) {
                    wp.imagePath = p.at("imagePath").get<string>();
                    if (wp.imagePath.size() > 4096)
                        return false;
                }
                if (p.contains("mode") && p.at("mode").is_string())
                    wp.mode = p.at("mode").get<string>();
                if (p.contains("parallax")) {
                    if (p.at("parallax").is_string())
                        wp.parallax = p.at("parallax").get<string>();
                    else if (p.at("parallax").is_boolean())
                        wp.parallax = p.at("parallax").get<bool>() ? "adaptive" : "off";
                }
                if (p.contains("parallaxHorizontal") && p.at("parallaxHorizontal").is_boolean())
                    wp.parallaxHorizontal = p.at("parallaxHorizontal").get<bool>();
                if (p.contains("parallaxVertical")) {
                    if (p.at("parallaxVertical").is_boolean())
                        wp.parallaxVertical = p.at("parallaxVertical").get<bool>();
                    else if (p.at("parallaxVertical").is_string())
                        wp.parallaxVertical = p.at("parallaxVertical").get<string>() == "on";
                }
                if (p.contains("parallaxMode") && p.at("parallaxMode").is_string())
                    wp.parallaxMode = p.at("parallaxMode").get<string>();
                if (p.contains("parallaxSingleAlign") && p.at("parallaxSingleAlign").is_string())
                    wp.parallaxSingleAlign = p.at("parallaxSingleAlign").get<string>();
                if (p.contains("parallaxSpan") && p.at("parallaxSpan").is_number_integer())
                    wp.parallaxSpan = std::clamp(p.at("parallaxSpan").get<int>(), 2, 8);
                if (p.contains("parallaxZoom") && p.at("parallaxZoom").is_number())
                    wp.parallaxZoom = std::clamp(float(p.at("parallaxZoom").get<double>()), 0.f, 0.30f);
                if (p.contains("minZoomX") && p.at("minZoomX").is_number())
                    wp.minZoomX = std::clamp(float(p.at("minZoomX").get<double>()), 1.f, 1.35f);
                if (p.contains("minZoomY") && p.at("minZoomY").is_number())
                    wp.minZoomY = std::clamp(float(p.at("minZoomY").get<double>()), 1.f, 1.35f);
                if (p.contains("reducedMotion") && p.at("reducedMotion").is_boolean())
                    wp.reducedMotion = p.at("reducedMotion").get<bool>();
                if (p.contains("screenWidth") && p.at("screenWidth").is_number())
                    wp.screenWidth = std::max(1.f, float(p.at("screenWidth").get<double>()));
                if (p.contains("screenHeight") && p.at("screenHeight").is_number())
                    wp.screenHeight = std::max(1.f, float(p.at("screenHeight").get<double>()));
                if (p.contains("progressX") && p.at("progressX").is_number())
                    wp.progressX = std::clamp(float(p.at("progressX").get<double>()), 0.f, 1.f);
                if (p.contains("progressY") && p.at("progressY").is_number())
                    wp.progressY = std::clamp(float(p.at("progressY").get<double>()), 0.f, 1.f);
                if (p.contains("colIndex") && p.at("colIndex").is_number_integer())
                    wp.colIndex = std::max(1, p.at("colIndex").get<int>());
                if (p.contains("colCount") && p.at("colCount").is_number_integer())
                    wp.colCount = std::max(1, p.at("colCount").get<int>());
                if (p.contains("wsIndex") && p.at("wsIndex").is_number_integer())
                    wp.wsIndex = std::max(1, p.at("wsIndex").get<int>());
                if (p.contains("wsCount") && p.at("wsCount").is_number_integer())
                    wp.wsCount = std::max(1, p.at("wsCount").get<int>());
                if (p.contains("floorColor") && p.at("floorColor").is_array() && p.at("floorColor").size() == 4) {
                    for (size_t k = 0; k < 4; ++k)
                        if (p.at("floorColor")[k].is_number())
                            wp.floorColor[k] = std::clamp(float(p.at("floorColor")[k].get<double>()), 0.f, 1.f);
                }
            }
            if (item.contains("path")) {
                if (!item.at("path").is_string())
                    return false;
                const auto &path = item.at("path").get_ref<const string &>();
                if (!path.empty()) {
                    if (path.size() > 160 || path.front() == '.' || path.back() == '.' ||
                        path.find("..") != string::npos)
                        return false;
                    for (char c : path) {
                        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                                          c == '_' || c == '.' || c == ':' || c == '-';
                        if (!safe)
                            return false;
                    }
                    if (!isText) {
                        if (!item.contains("json") || !item.at("json").is_array())
                            return false;
                        const auto &values = item.at("json");
                        const size_t expected = isCards ? f.cards.size() : f.labels.size();
                        if (values.size() != expected)
                            return false;
                        for (const auto &value : values) {
                            if (!value.is_string() || value.get_ref<const string &>().size() > 256)
                                return false;
                            f.json.push_back(value.get<string>());
                        }
                    }
                    f.path = path;
                }
            }
            if (f.group < 0 || f.group >= int(next.sections.size()))
                return false;
            if (isPreview) {
                // Non-interactive visual preview row; value/reset stay 0/-1.
            } else if (isCards) {
                if (f.value < -1 || f.value >= int(f.cards.size()) || f.reset < -1 ||
                    f.reset >= int(f.cards.size()))
                    return false;
            } else if (f.labels.empty() || f.labels.size() > 8193 || f.value < 0 ||
                       f.value >= int(f.labels.size()) || f.reset < -1 || f.reset >= int(f.labels.size()) ||
                       (f.kind == "toggle" ? f.labels.size() != 2 :
                        f.kind != "slider" && f.kind != "choice" && f.kind != "text"))
                return false;
            if (preferences.revision &&
                (i >= int(preferences.rows.size()) || preferences.rows[i].key != f.key ||
                 preferences.rows[i].kind != f.kind || preferences.rows[i].group != f.group))
                return false;
            f.changedAt = next.revision;
            if (preferences.revision) {
                const auto &old = preferences.rows[i];
                bool cardsSame = old.cards.size() == f.cards.size();
                for (size_t k = 0; cardsSame && k < f.cards.size(); ++k) {
                    const auto &a = old.cards[k];
                    const auto &b = f.cards[k];
                    cardsSame = a.id == b.id && a.label == b.label && a.surface == b.surface &&
                                a.swatches == b.swatches && a.hasPalette == b.hasPalette && a.busy == b.busy;
                }
                if (old.value == f.value && old.labels == f.labels && old.text == f.text &&
                    old.note == f.note && old.enabled == f.enabled && old.reset == f.reset &&
                    old.changed == f.changed && old.cardsActive == f.cardsActive &&
                    old.cardsBlockedNote == f.cardsBlockedNote && old.wallpaperPreview == f.wallpaperPreview &&
                    cardsSame)
                    f.changedAt = old.changedAt;
            }
            if (!isPreview)
                entry(i, f.title, next.title + " · " + next.sections[f.group], f.key);
        }
    } catch (const Json::exception &) {
        return false;
    }
    if (preferences.revision && preferences.rows.size() != next.rows.size())
        return false;
    preferences = std::move(next);
    return true;
}
