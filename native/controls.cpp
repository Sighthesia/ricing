#include "controls.h"
#include "cards.h"
#include "style.h"
#include "core/ui_phase.h"
#include "ui/controls/glyph.h"
#include <functional>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <optional>

using namespace std;
using namespace lazer;

namespace {
struct Rect {
    float x, y, w, h;
    bool contains(float a, float b) const { return a >= x && b >= y && a < x + w && b < y + h; }
    InputRect input() const { return {int(floor(x)), int(floor(y)), int(ceil(w)), int(ceil(h))}; }
};
struct Action {
    enum Type {
        Dismiss,
        Menu,
        Submenu,
        Device,
        Mute,
        Volume,
        TrayIcon,
        Prev,
        Today,
        Next,
        Notice,
        Clear,
        Dnd,
        Mark,
        Track,
        Transport,
        Seek
    } type;
    int id = 0;
    Audio::Kind kind = Audio::Output;
    uint32_t device = 0;
    string key{};
    bool operator==(const Action &) const = default;
};
struct Region {
    Rect rect;
    Action action;
    int column;
    Box *hover;
    Node *overlay;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
};
string percent(int n) { return n < 0 ? "—" : to_string(n) + "%"; }
string soundGlyph(bool muted, int volume) {
    if (muted || !volume)
        return "volume-3";
    return volume < 50 ? "volume-2" : "volume";
}
const Audio::Device *device(const Audio &audio, Audio::Kind kind, uint32_t id) {
    for (auto &d : audio.devices)
        if (d.kind == kind && d.id == id)
            return &d;
    return nullptr;
}
} // namespace

class Flyout final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *face = nullptr, *sub = nullptr;
    Color paper, inkColor, secondary;
    Look look;
    vector<Region> regions;
    vector<int> path;
    optional<Action> pressed, highlight, flash;
    long long flashStart = 0;
    optional<Region> drag;
    Rect mainRect{}, subRect{};
    Tween reveal, slide, scroll[2];
    float maxScroll[2]{};
    float px = -1, py = -1, anchor;
    int monthOffset = 0;
    bool dirty = true, moving = false, reduce = reducedMotion();
    bool keyboardMode = false, submenuLeft = false, collapsing = false;
    int hoveredParent = -1;
    long long submenuDue = 0;
    uint32_t lastWheel = 0;
    vector<InputRect> input;
    float originX = 0, originY = 0;
    int column = 0;
    bool bottom() const { return host.config.bottom; }

    Label *line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = titleSize,
                FontWeight weight = FontWeight::Normal, bool dim = false) {
        auto l = label(parent, text, size, dim ? secondary : inkColor, weight);
        l->setMaxWidth(max(1.f, maxWidth));
        alignText(r, *l, x, cy);
        return l;
    }
    void glyph(Node &node, Renderer &r, string_view name, float cx, float cy, float size, Color color) {
        auto mark = child<Glyph>(node);
        mark->setGlyph(name);
        mark->setGlyphSize(size);
        mark->setColor(color);
        mark->measure(r);
        mark->setPosition(round(cx - mark->width() / 2), round(cy - mark->height() / 2));
    }
    void action(Node &n, Rect rect, Action a) {
        auto hover = box(n, inkColor);
        place(*hover, rect.x, rect.y, rect.w, rect.h);
        hover->setOpacity(0);
        rect.x += originX;
        rect.y += originY;
        regions.push_back({rect, std::move(a), column, hover, &n});
    }
    void header(Node &n, Renderer &r, string title, string icon, float w) {
        place(*box(n, accent), 0, 0, 4, 48);
        glyph(n, r, icon, 26, 24, 21, accent);
        line(n, r, title, 48, 24, w - 96, 17, FontWeight::Bold);
        action(n, {w - 44, 6, 36, 36}, {Action::Dismiss});
        glyph(n, r, "x", w - 26, 24, 16, secondary);
        place(*box(n, withAlpha(secondary, .18f)), 12, 47, w - 24, 1);
    }
    Node &pane(Node &layer, float w, float h, float top, float length, int which) {
        auto clip = child<Node>(layer);
        place(*clip, 0, top, w, h - top);
        clip->setClipChildren(true);
        auto contents = child<Node>(*clip);
        maxScroll[which] = max(0.f, length - (h - top));
        auto &s = scroll[which];
        if (s.to > maxScroll[which] || s.current > maxScroll[which])
            s.jump(maxScroll[which]);
        place(*contents, 0, -s.current, w, length);
        originY += top - s.current;
        if (maxScroll[which] > 0) {
            float thumb = max(12.f, (h - top) * (h - top) / length);
            place(*box(*clip, accent), w - 3, (h - top - thumb) * s.current / maxScroll[which], 3, thumb);
        }
        return *contents;
    }
    void rootPanel(float w, float h) {
        w = min(w, float(width()));
        h = min(h, float(height()));
        float x = round(clamp(anchor - w / 2, 0.f, float(width()) - w));
        mainRect = {x, bottom() ? height() - h : 0, w, h};
        column = 0;
        originX = x;
        originY = mainRect.y;
        face = box(root, paper);
        place(*face, x, originY, w, h);
        face->setClipChildren(true);
    }
    void audioPanel(Renderer &r) {
        auto &audio = *host.audio;
        float length = 8;
        for (auto kind : {Audio::Output, Audio::Input, Audio::Stream}) {
            auto count = ranges::count(audio.devices, kind, &Audio::Device::kind);
            if (count)
                length += 30 + count * 66;
        }
        if (audio.devices.empty())
            length = 72;
        rootPanel(380, min(48 + length, 620.f));
        float w = mainRect.w;
        header(*face, r, "音频", "adjustments-horizontal", w);
        auto &body = pane(*face, w, mainRect.h, 48, length, 0);
        if (audio.devices.empty())
            line(body, r, audio.connected ? "暂无音频设备" : "音频服务未连接", 20, 34, w - 40, 14, FontWeight::Normal,
                 true);
        float y = 0;
        for (auto kind : {Audio::Output, Audio::Input, Audio::Stream}) {
            bool section = false;
            for (auto &d : audio.devices) {
                if (d.kind != kind)
                    continue;
                bool stream = kind == Audio::Stream;
                if (!section) {
                    line(body, r,
                         stream                 ? "应用音量"
                         : kind == Audio::Input ? "输入设备"
                                                : "输出设备",
                         16, y + 16, w - 32, 12, FontWeight::SemiBold, true);
                    y += 30;
                    section = true;
                }
                if (d.active && !stream) {
                    place(*box(body, withAlpha(accent, .11f)), 8, y, w - 16, 62);
                    place(*box(body, accent), 8, y, 3, 62);
                }
                if (!stream)
                    action(body, {54, y, w - 66, 32}, {Action::Device, 0, kind, d.id});
                line(body, r, d.title.empty() ? d.name : d.title, 58, y + 18, w - 134, 14, FontWeight::SemiBold);
                line(body, r, percent(d.volume), w - 64, y + 18, 58, 13, FontWeight::SemiBold, d.muted);
                action(body, {14, y + 10, 36, 40}, {Action::Mute, 0, kind, d.id});
                glyph(body, r,
                      kind == Audio::Input ? (d.muted ? "microphone-off" : "microphone")
                                           : soundGlyph(d.muted, d.volume),
                      32, y + 30, 21, d.muted ? secondary : inkColor);
                float length = max(1.f, w - 84), level = length * clamp(d.volume / 150.f, 0.f, 1.f);
                if (d.volumeWritable)
                    action(body, {58, y + 32, length, 26}, {Action::Volume, 0, kind, d.id});
                auto track = child<Node>(body);
                place(*track, 58, y + 32, length, 26);
                track->setTransformOrigin(length / 2, 13);
                place(*box(*track, withAlpha(secondary, .22f), 2), 0, 11, length, 4);
                auto fill = box(*track, d.muted ? secondary : accent, 2);
                place(*fill, 0, 11, level, 4);
                place(*box(*track, secondary), length * 2 / 3, 9, 1, 8);
                place(*box(*track, d.muted ? secondary : inkColor, 5), level - 5, 8, 10, 10);
                if (d.volumeWritable)
                    regions.back().slider = {track, fill, d.volume};
                y += 66;
            }
        }
    }

    using Entries = vector<Tray::Entry>;
    float menuHeight(const Entries &entries) const {
        float h = 12;
        for (auto &e : entries)
            h += e.separator ? 9 : 34;
        return entries.empty() ? 54 : h;
    }
    void menuRows(Node &n, Renderer &r, const Entries &entries, float w) {
        if (entries.empty())
            line(n, r, "暂无菜单项", 20, 26, w - 32, 13, FontWeight::Normal, true);
        float y = 6;
        for (auto &e : entries) {
            if (e.separator) {
                place(*box(n, withAlpha(secondary, .23f)), 18, y + 4, w - 36, 1);
                y += 9;
                continue;
            }
            if (e.enabled)
                action(n, {6, y, w - 12, 34}, {e.submenu ? Action::Submenu : Action::Menu, e.id});
            if (e.checked)
                glyph(n, r, "check", 22, y + 17, 16, accent);
            else if (!e.iconName.empty()) {
                auto icon = host.index.iconPath(e.iconName);
                if (!icon.empty()) {
                    auto image = child<Image>(n);
                    place(*image, 14, y + 9, 16, 16);
                    image->setSourceFile(r, icon);
                }
            }
            line(n, r, e.label, 38, y + 17, w - 74, titleSize, FontWeight::Normal, !e.enabled);
            if (e.submenu)
                glyph(n, r, submenuLeft ? "chevron-left" : "chevron-right", w - 22, y + 17, 16, secondary);
            y += 34;
        }
    }
    void trayPanel(Renderer &r) {
        auto item = host.item(owner.key);
        if (!item)
            return;
        auto &tray = *host.tray;
        static const Entries empty;
        auto entries = tray.menuKey == owner.key ? &tray.menu : &empty;
        auto parent = entries;
        float parentY = 0;
        string title = item->title;
        for (size_t i = 0; i < path.size(); ++i) {
            auto it = ranges::find(*entries, path[i], &Tray::Entry::id);
            if (it == entries->end() || !it->enabled || !it->submenu) {
                path.resize(i);
                break;
            }
            parentY = 6;
            for (auto row = entries->begin(); row != it; ++row)
                parentY += row->separator ? 9 : 34;
            parent = entries;
            entries = &it->children;
            if (i + 1 < path.size())
                title = it->label;
        }
        float w = min(272.f, float(width()) / 2);
        // Create the secondary face first so that it slides out from behind
        // the opaque primary face, not across its text or its input region.
        if (!path.empty())
            sub = box(root, paper);
        else
            parent = entries;
        rootPanel(w, 48 + menuHeight(*parent));
        submenuLeft = mainRect.x >= w;
        if (!path.empty() && !submenuLeft && mainRect.x + 2 * w > width()) {
            mainRect.x = width() - 2 * w;
            originX = mainRect.x;
            face->setPosition(originX, originY);
        }
        header(*face, r, title, "apps", w);
        auto &body = pane(*face, w, mainRect.h, 48, menuHeight(*parent), 0);
        menuRows(body, r, *parent, w);
        if (!sub)
            return;
        float h = min(menuHeight(*entries), float(height()));
        subRect = {mainRect.x + (submenuLeft ? -w : w), clamp(originY + parentY - 6, 0.f, height() - h), w, h};
        column = 1;
        originX = subRect.x;
        originY = subRect.y;
        place(*sub, originX, originY, w, h);
        sub->setClipChildren(true);
        auto &nested = pane(*sub, w, h, 0, menuHeight(*entries), 1);
        menuRows(nested, r, *entries, w);
    }
    void drawer(Renderer &r) {
        float h = host.tray->items.size() * 40 + 12;
        rootPanel(290, h + 48);
        header(*face, r, "系统托盘", "apps", mainRect.w);
        auto &n = pane(*face, mainRect.w, mainRect.h, 48, h, 0);
        float y = 6;
        for (auto &item : host.tray->items) {
            action(n, {6, y, mainRect.w - 12, 40}, {Action::TrayIcon, 0, Audio::Output, 0, item.key});
            glyph(n, r, "app-window", 26, y + 20, 18, secondary);
            line(n, r, item.title.empty() ? item.key : item.title, 46, y + 20, mainRect.w - 84);
            if (item.hasMenu)
                glyph(n, r, "chevron-right", mainRect.w - 24, y + 20, 16, secondary);
            y += 40;
        }
    }
    void systemPanel(Renderer &r) {
        const auto &s = host.status;
        vector<pair<string, string>> rows;
        if (s.cpu >= 0)
            rows.emplace_back("处理器", percent(s.cpu));
        if (s.memory >= 0)
            rows.emplace_back("内存", percent(s.memory));
        if (s.battery >= 0)
            rows.emplace_back(s.charging ? "电池 · 充电中" : "电池", percent(s.battery));
        if (s.brightness >= 0)
            rows.emplace_back("屏幕亮度", percent(s.brightness));
        if (!s.network.empty())
            rows.emplace_back("网络链路", s.network == "wifi"       ? "Wi-Fi"
                                          : s.network == "ethernet" ? "以太网"
                                                                    : "未连接");
        rootPanel(304, 62 + max<size_t>(1, rows.size()) * 38);
        header(*face, r, "系统状态", "device-desktop", mainRect.w);
        float y = 74;
        if (rows.empty())
            line(*face, r, "正在读取系统状态", 18, y, 260);
        for (auto &[key, value] : rows) {
            line(*face, r, key, 18, y, 170);
            line(*face, r, value, mainRect.w - 84, y, 80, 14, FontWeight::SemiBold);
            y += 38;
        }
    }
    void notificationCenter(Renderer &r) {
        auto &server = *host.notices;
        float total = 12;
        for (auto &n : server.history)
            total += cardHeight(n) + gapBetweenCards;
        rootPanel(424, min(680.f, max(236.f, 94 + total)));
        float w = mainRect.w;
        header(*face, r, "通知中心", "bell", w);
        auto chip = [&](float x, float length, Action::Type cmd, string_view name, bool active = false) {
            place(*box(*face, active ? selectedFill : withAlpha(inkColor, .05f), 4), x, 54, length, 32);
            action(*face, {x, 54, length, 32}, {cmd});
            alignText(r, *label(*face, name, 13, active ? accent : inkColor), x + length / 2, 70, true);
        };
        float step = (w - 24) / 3;
        chip(12, step - 4, Action::Dnd, server.dnd ? "勿扰已开启" : "勿扰模式", server.dnd);
        chip(12 + step, step - 4, Action::Mark, "全部已读");
        chip(12 + step * 2, step - 4, Action::Clear, "清空通知");
        auto &area = pane(*face, w, mainRect.h, 94, total, 0);
        if (server.history.empty()) {
            glyph(area, r, "bell", w / 2, 40, 28, secondary);
            alignText(r, *label(area, server.connected ? "暂无通知" : "通知服务不可用", 14, secondary), w / 2, 80,
                      true);
        }
        float y = 4;
        for (bool pinned : {true, false})
            for (auto &n : server.history) {
                if (n.sticky != pinned)
                    continue;
                float h = cardHeight(n);
                // Only construct visible cards. Scrolling a 120-entry history
                // must not upload every notification image on every frame.
                if (y + h >= scroll[0].current && y < scroll[0].current + mainRect.h - 94) {
                    auto cardNode = child<Node>(area);
                    place(*cardNode, 10, y, w - 20, h);
                    renderCard(*cardNode, r, host.index, n, w - 20, host.light, [&](CardHit a) {
                        action(area, {10 + a.x, y + a.y, a.w, a.h},
                               {Action::Notice, int(a.kind), Audio::Output, n.id, a.key});
                    });
                    if (n.unread)
                        place(*box(area, accent, 4), 42, y + 6, 8, 8);
                }
                y += h + gapBetweenCards;
            }
    }
    static constexpr float gapBetweenCards = 6;
    void music(Renderer &r) {
        auto p = host.player();
        float length = p ? 208 + host.media->players.size() * 40 : 100;
        rootPanel(380, min(558.f, 48 + length));
        float w = mainRect.w;
        header(*face, r, "正在播放", "music", w);
        auto &area = pane(*face, w, mainRect.h, 48, length, 0);
        if (!p) {
            alignText(r, *label(area, "暂无播放器", 14, secondary), w / 2, 46, true);
            return;
        }
        place(*box(area, withAlpha(inkColor, .06f), 6), 16, 14, 78, 78);
        glyph(area, r, "music", 55, 53, 32, secondary);
        if (!p->art.empty()) {
            auto image = child<Image>(area);
            place(*image, 16, 14, 78, 78);
            image->setSourceFile(r, p->art);
        }
        line(area, r, p->title.empty() ? p->identity : p->title, 108, 30, w - 126, 16, FontWeight::Bold);
        line(area, r, p->artist, 108, 56, w - 126, 14, FontWeight::Normal, true);
        line(area, r, p->album, 108, 79, w - 126, 12, FontWeight::Normal, true);
        float progress = p->length > 0 ? unit(float(p->position) / p->length) : 0;
        place(*box(area, withAlpha(secondary, .2f), 2), 18, 115, w - 36, 4);
        place(*box(area, accent, 2), 18, 115, (w - 36) * progress, 4);
        if (p->canSeek && p->length > 0)
            action(area, {18, 104, w - 36, 26}, {Action::Seek, 0, Audio::Output, 0, p->key});
        for (int k = -1; k <= 1; ++k) {
            float x = w / 2 + k * 70;
            bool enabled = k < 0 ? p->canPrev : k > 0 ? p->canNext : p->playing ? p->canPause : p->canPlay;
            if (!k)
                place(*box(area, accent, 23), x - 23, 142, 46, 46);
            if (enabled)
                action(area, {x - 24, 141, 48, 48}, {Action::Transport, k});
            svg(area, r,
                k < 0        ? "previous.svg"
                : k > 0      ? "next.svg"
                : p->playing ? "pause.svg"
                             : "play.svg",
                22,
                !enabled ? secondary
                : k      ? inkColor
                         : ink)
                ->setPosition(x - 11, 154);
        }
        float y = 200;
        for (auto &item : host.media->players) {
            if (item.key == p->key)
                place(*box(area, selectedFill), 10, y, w - 20, 36);
            action(area, {10, y, w - 20, 36}, {Action::Track, 0, Audio::Output, 0, item.key});
            line(area, r, item.identity, 24, y + 18, w - 80);
            if (item.key == p->key)
                glyph(area, r, "check", w - 30, y + 18, 17, accent);
            y += 40;
        }
    }
    void calendar(Renderer &r) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        g_autoptr(GDateTime) month = g_date_time_add_months(now, monthOffset);
        int year = g_date_time_get_year(month), m = g_date_time_get_month(month);
        g_autoptr(GDateTime) start = g_date_time_new_local(year, m, 1, 12, 0, 0);
        int week = g_date_time_get_day_of_week(start) - 1;
        rootPanel(320, 338);
        float w = mainRect.w, step = (w - 26) / 7;
        header(*face, r, to_string(year) + " 年 " + to_string(m) + " 月", "calendar", w);
        action(*face, {10, 54, 38, 32}, {Action::Prev});
        action(*face, {w - 48, 54, 38, 32}, {Action::Next});
        action(*face, {w / 2 - 36, 54, 72, 32}, {Action::Today});
        glyph(*face, r, "chevron-left", 29, 70, 18, secondary);
        glyph(*face, r, "chevron-right", w - 29, 70, 18, secondary);
        alignText(r, *label(*face, "今天", 13, inkColor), w / 2, 70, true);
        float cx = 13 + step / 2;
        for (auto day : {"一", "二", "三", "四", "五", "六", "日"}) {
            alignText(r, *label(*face, day, 12, secondary), cx, 105, true);
            cx += step;
        }
        for (int d = 1; d <= g_date_get_days_in_month(GDateMonth(m), year); ++d) {
            int a = week + d - 1;
            float x = 13 + step * (a % 7 + .5f), y = 138 + 35 * (a / 7);
            bool today = !monthOffset && d == g_date_time_get_day_of_month(now);
            if (today)
                place(*box(*face, accent, 4), x - 15, y - 15, 30, 30);
            alignText(r, *label(*face, to_string(d), 14, today ? ink : inkColor), x, y, true);
        }
    }

    const Region *hit() const {
        for (auto &r : regions) {
            if (r.column && collapsing)
                continue;
            if (r.action.type == Action::Notice && py < mainRect.y + 94)
                continue;
            if (r.column == 0 && r.action.type != Action::Dismiss && py < mainRect.y + 48)
                continue;
            if ((r.column ? subRect : mainRect).contains(px, py) && r.rect.contains(px, py))
                return &r;
        }
        return nullptr;
    }
    void updateHover() {
        auto h = hit();
        highlight = h ? optional(h->action) : nullopt;
        // Retain the parent while traversing its submenu. Only a deliberate
        // dwell on another primary row changes the open branch.
        if (owner.type == Control::Item && h && !h->column) {
            int next = h->action.type == Action::Submenu ? h->action.id : -1;
            if (next != hoveredParent || (collapsing && next >= 0)) {
                hoveredParent = next;
                submenuDue = micros() + 160000;
            }
        } else {
            hoveredParent = -2;
            submenuDue = 0;
        }
    }
    void branch(int id, int level) {
        if (id < 0 && !path.empty()) {
            collapsing = true;
            slide.target(0);
            submenuDue = 0;
            requestUpdate();
            return;
        }
        collapsing = false;
        if (level == 0 && !path.empty())
            path.pop_back();
        if (id >= 0) {
            path.push_back(id);
            host.tray->openMenu(owner.key, id);
            slide.jump(0);
            slide.target(1);
        }
        scroll[1].jump(0);
        submenuDue = 0;
        trace("menu_branch", "id=%d depth=%zu", id, path.size());
        refresh();
    }
    void rebuild(Renderer &r) {
        dirty = false;
        auto previous = std::move(regions);
        regions.clear();
        if (face)
            root.removeChild(face);
        if (sub)
            root.removeChild(sub);
        face = sub = nullptr;
        mainRect = subRect = {};
        root.setSize(width(), height());
        look = host.hostLook.value_or(Look{});
        if (!host.hostLook) {
            look.light = host.light;
            if (look.light) {
                look.wash = accent;
                look.halo = rgba(std::lerp(accent.r, 1.f, .95f), std::lerp(accent.g, 1.f, .95f),
                                 std::lerp(accent.b, 1.f, .95f), 1.f);
            }
            if (!host.config.flashGlow)
                look.halo = look.tickHalo = transparent;
        }
        reduce = look.reduce;
        paper = host.light ? barLight : card;
        inkColor = host.light ? railInk : ink;
        secondary = host.light ? hex("#625D70") : muted;
        switch (owner.type) {
        case Control::Center:
            notificationCenter(r);
            break;
        case Control::Music:
            music(r);
            break;
        case Control::Item:
            trayPanel(r);
            break;
        case Control::Volume:
            audioPanel(r);
            break;
        case Control::Drawer:
            drawer(r);
            break;
        case Control::Calendar:
            calendar(r);
            break;
        case Control::System:
            systemPanel(r);
            break;
        default:
            break;
        }
        if (!face) {
            finished = true;
            return;
        }
        for (auto &old : previous) {
            if (!old.level.current && !old.level.to && !old.slider.track)
                continue;
            auto it = ranges::find(regions, old.action, &Region::action);
            if (it != regions.end()) {
                it->level = old.level;
                if (it->slider.track)
                    it->slider.follow(old.slider, reduce);
            }
        }
        if (!keyboardMode) {
            auto h = hit();
            highlight = h ? optional(h->action) : nullopt;
        }
        if (!pinned && !closing) {
            vector<InputRect> next{mainRect.input()};
            if (sub)
                next.push_back(subRect.input());
            if (next != input) {
                input = next;
                setInputRegion(input);
            }
        }
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
        moving = reveal.advance(travel, reduce);
        for (auto &s : scroll) {
            if (s.to != s.current)
                dirty = true;
            moving |= s.advance(scrollMs, reduce);
        }
        moving |= slide.advance(travel, reduce);
        if (collapsing && slide.current == 0) {
            collapsing = false;
            if (!path.empty())
                path.pop_back();
            scroll[1].jump(0);
            dirty = true;
        }
        if (dirty)
            rebuild(renderTarget().renderer());
        if (!face)
            return;
        for (auto &h : regions) {
            bool parent = !h.column && h.action.type == Action::Submenu && !path.empty() && path.back() == h.action.id;
            h.level.target(highlight == h.action || parent ? 1 : 0);
            moving |= h.level.advance(fast, reduce);
            h.hover->setOpacity(.12f * h.level.current);
            if (h.slider.track) {
                moving |= h.slider.draw(h.pulse, look, reduce || closing);
                continue;
            }
            // Device snapshots can rebuild the scene during the fade. Keep
            // identity and the click clock, not pointers into the old scene.
            if (!reduce && !closing && flash == h.action && elapsed(flashStart) < clickFlashDuration) {
                if (!h.pulse.wash)
                    h.pulse.mount(*h.overlay, look, 0);
                h.pulse.start = flashStart;
                moving |= h.pulse.draw(h.hover->x(), h.hover->y(), h.rect.w, h.rect.h);
            } else if (h.pulse.start) {
                h.pulse.cancel();
            }
        }
        // Clip the reveal at the physical bar edge. This layer never paints
        // on the bar, even when attached to a floating bottom edge.
        float extent = sub ? (bottom() ? height() - subRect.y : subRect.y + subRect.h) : 0;
        float dy = (1 - reveal.current) * (bottom() ? 1 : -1) * max(mainRect.h, extent);
        face->setPosition(mainRect.x, mainRect.y + dy);
        if (sub) {
            float scale = .7f + .3f * slide.current;
            sub->setScale(scale);
            sub->setTransformOrigin(submenuLeft ? subRect.w : 0, 0);
            sub->setPosition(subRect.x + (submenuLeft ? 1 : -1) * (1 - slide.current) * subRect.w, subRect.y + dy);
        }
        if (closing && !moving)
            finished = true;
        requestRedraw();
    }
    void onFrameCallbackDone() override {
        if (moving)
            requestUpdate();
    }
    void setPin(bool value) {
        pinned = value;
        input.clear();
        zwlr_layer_surface_v1_set_keyboard_interactivity(role,
                                                         value ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                               : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        if (value)
            wl_surface_set_input_region(m_surface, nullptr);
        else
            setInputRegion({});
        wl_surface_commit(m_surface);
    }
    void adjust(const Region &h) {
        auto &a = h.action;
        if (a.type == Action::Seek) {
            if (auto p = host.player(); p && p->key == a.key && p->length > 0)
                host.media->seek(llround(unit((px - h.rect.x) / h.rect.w) * p->length));
            return;
        }
        if (auto d = device(*host.audio, a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, lround(unit((px - h.rect.x) / h.rect.w) * 150));
    }
    void invoke(Action a, int level) {
        flash = a;
        flashStart = micros();
        requestUpdate();
        switch (a.type) {
        case Action::Notice:
            clickNotice(*host.notices, a.device, CardHit::Kind(a.id), a.key, true);
            break;
        case Action::Clear:
            host.notices->clear();
            break;
        case Action::Dnd:
            host.notices->setDnd(!host.notices->dnd);
            break;
        case Action::Mark:
            host.notices->markRead();
            break;
        case Action::Track:
            host.media->select(a.key);
            break;
        case Action::Transport:
            if (a.id < 0)
                host.media->previous();
            else if (a.id > 0)
                host.media->next();
            else
                host.media->playPause();
            break;
        case Action::Seek:
            break;
        case Action::Dismiss:
            host.dismiss();
            break;
        case Action::Submenu:
            branch(a.id, level);
            break;
        case Action::Menu:
            host.tray->click(owner.key, a.id);
            host.dismiss();
            break;
        case Action::TrayIcon:
            host.click({Control::Item, a.key}, anchor, BTN_LEFT);
            break;
        case Action::Device:
            host.audio->setDefault(a.kind, a.device);
            break;
        case Action::Mute:
            if (auto d = device(*host.audio, a.kind, a.device))
                host.audio->setMuted(a.kind, a.device, !d->muted);
            break;
        case Action::Prev:
        case Action::Next:
        case Action::Today:
            monthOffset =
                a.type == Action::Today ? 0 : clamp(monthOffset + (a.type == Action::Prev ? -1 : 1), -1200, 1200);
            refresh();
            break;
        case Action::Volume:
            break;
        }
    }
    void step(Action a, int direction) {
        if (auto d = device(*host.audio, a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, clamp(d->volume + direction * host.config.volumeStep, 0, 150));
    }

  public:
    Control owner;
    bool pinned = false, closing = false, finished = false;
    wl_output *targetOutput() const { return output; }
    Flyout(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target = nullptr)
        : Surface(w), host(c), output(target) {
        setRenderContext(&context);
        setSceneRoot(&root);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { prepare(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            trace("popup_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
            refresh();
        });
        setScaleChangedCallback([this](float) { refresh(); });
    }
    ~Flyout() override {
        setSceneRoot(nullptr);
        m_connection.unregisterSurface(m_surface);
        if (role)
            zwlr_layer_surface_v1_destroy(role);
    }
    bool initialize() override {
        if (!createWlSurface())
            return false;
        role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-controls");
        if (!role)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(s, serial);
                static_cast<Flyout *>(p)->onConfigure(w, h);
            },
            [](void *p, zwlr_layer_surface_v1 *) { static_cast<Flyout *>(p)->finished = true; }};
        zwlr_layer_surface_v1_add_listener(role, &listener, this);
        zwlr_layer_surface_v1_set_size(role, 0, 0);
        zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                   ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
        int edge = host.config.height + host.config.margin;
        zwlr_layer_surface_v1_set_margin(role, bottom() ? 0 : edge, 0, bottom() ? edge : 0, 0);
        setRunning(true);
        return true;
    }
    void show(Control c, float x, bool pin) {
        if (owner != c || closing) {
            path.clear();
            regions.clear();
            flash.reset();
            collapsing = false;
            slide.jump(0);
            for (auto &s : scroll)
                s.jump(0);
            pressed.reset();
            drag.reset();
            highlight.reset();
            keyboardMode = false;
            monthOffset = 0;
            hoveredParent = -1;
            submenuDue = 0;
            if (host.tray && (owner.type == Control::Item || c.type == Control::Item))
                host.tray->openMenu(c.type == Control::Item ? c.key : "");
            owner = std::move(c);
            reveal.jump(0);
            reveal.target(1);
        }
        anchor = x + host.config.margin;
        closing = finished = false;
        setPin(pin);
        trace("popup_open", "type=%d pinned=%d anchor=%.0f", int(owner.type), pin, anchor);
        refresh();
    }
    void hide() {
        if (closing)
            return;
        closing = true;
        submenuDue = 0;
        drag.reset();
        pressed.reset();
        if (owner.type == Control::Item)
            host.tray->openMenu("");
        setPin(false);
        reveal.target(0);
        trace("popup_closing");
        requestUpdate();
    }
    void refresh() {
        dirty = true;
        requestUpdate();
    }
    long long due() const { return submenuDue; }
    void tick() {
        if (submenuDue && micros() >= submenuDue) {
            submenuDue = 0;
            if (collapsing || hoveredParent != (path.empty() ? -1 : path.back()))
                branch(hoveredParent, 0);
        }
    }
    void keyboard(const KeyboardEvent &e) {
        if (!e.pressed || !pinned || closing)
            return;
        if (e.sym == XKB_KEY_Escape || e.sym == XKB_KEY_Left) {
            if (!path.empty() && !collapsing) {
                hoveredParent = -1;
                branch(-1, 0);
            } else
                host.dismiss();
            return;
        }
        if (regions.empty())
            return;
        int i = 0;
        for (; i < int(regions.size()); ++i)
            if (regions[i].action == highlight)
                break;
        if (e.sym == XKB_KEY_Down || e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Tab) {
            int direction = e.sym == XKB_KEY_Up ? -1 : 1;
            int count = regions.size();
            i = i == count ? (direction == 1 ? 0 : count - 1) : (i + count + direction) % count;
            auto &h = regions[i];
            highlight = h.action;
            keyboardMode = true;
            submenuDue = 0;
            auto bounds = h.column ? subRect : mainRect;
            auto &s = scroll[h.column];
            if (h.action.type != Action::Dismiss) {
                float dy = h.rect.y - bounds.y;
                float correction = min(0.f, dy - (h.column ? 0 : 48)) + max(0.f, dy + h.rect.h - bounds.h);
                s.target(clamp(s.current + correction, 0.f, maxScroll[h.column]));
            }
            requestUpdate();
        } else if (i < int(regions.size())) {
            auto &h = regions[i];
            if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space ||
                (e.sym == XKB_KEY_Right && h.action.type == Action::Submenu))
                invoke(h.action, h.column);
            else if (h.action.type == Action::Volume && (e.sym == XKB_KEY_plus || e.sym == XKB_KEY_minus))
                step(h.action, e.sym == XKB_KEY_plus ? 1 : -1);
        }
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (closing)
            return;
        px = e.sx;
        py = e.sy;
        keyboardMode = false;
        if (e.type == P::Leave) {
            px = py = -1;
            host.inside(false);
            hoveredParent = -2;
            pressed.reset();
            drag.reset();
            submenuDue = 0;
            highlight.reset();
            requestUpdate();
            return;
        }
        if (e.type == P::Enter)
            host.inside(true);
        auto h = hit();
        if (e.type == P::Button) {
            if (e.pressed && !mainRect.contains(px, py) && !subRect.contains(px, py)) {
                host.dismiss();
                return;
            }
            if (e.button != BTN_LEFT)
                return;
            if (e.pressed) {
                if (!pinned)
                    setPin(true);
                if (h) {
                    pressed = h->action;
                    if (h->action.type == Action::Volume || h->action.type == Action::Seek) {
                        drag = *h;
                        adjust(*h);
                    }
                }
            } else {
                if (drag)
                    adjust(*drag);
                else if (h && pressed == h->action)
                    invoke(h->action, h->column);
                drag.reset();
                pressed.reset();
            }
        } else if (drag && e.type == P::Motion)
            adjust(*drag);
        else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
            auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
            if (!delta || (e.time && e.time == lastWheel))
                return;
            lastWheel = e.time;
            if (h && h->action.type == Action::Volume)
                step(h->action, delta > 0 ? -1 : 1);
            else if (owner.type == Control::Calendar)
                invoke({delta > 0 ? Action::Next : Action::Prev}, 0);
            else {
                int k = subRect.contains(px, py) ? 1 : 0;
                auto &s = scroll[k];
                s.target(clamp(s.to + (delta > 0 ? 1 : -1) * 72.f, 0.f, maxScroll[k]));
            }
        }
        if (!drag)
            updateHover();
        requestUpdate();
    }
};

Controls::Controls(WaylandConnection &w, RenderContext &r, const BarSettings &settings, AppIndex &apps)
    : wayland(w), context(r), config(settings), index(apps) {
    notices = make_unique<Notices>(config.notifications);
    media = make_unique<Media>();
    syncSources();
}
void Controls::syncSources() {
    if (!config.contains("volume"))
        audio.reset();
    else if (!audio)
        audio = make_unique<Audio>();
    if (!config.contains("tray"))
        tray.reset();
    else if (!tray)
        tray = make_unique<Tray>();
}
Controls::~Controls() {
    flyout.reset();
    toasts.reset();
}
const Media::Player *Controls::player() const {
    auto it = ranges::find(media->players, media->selected, &Media::Player::key);
    return it == media->players.end() ? nullptr : &*it;
}
void Controls::command(string_view cmd, wl_output *output) {
    if (cmd == "notifications")
        click({Control::Center}, 100000, BTN_LEFT, output);
    else if (cmd == "dnd")
        notices->setDnd(!notices->dnd);
    else if (cmd == "media")
        click({Control::Music}, 0, BTN_LEFT, output);
    else if (cmd == "playPause")
        media->playPause();
    else if (cmd == "previous")
        media->previous();
    else if (cmd == "next")
        media->next();
    else if (cmd == "volume")
        click({Control::Volume}, 100000, BTN_LEFT, output);
    else if (audio) {
        if (cmd == "toggleSourceMute") {
            for (auto &d : audio->devices)
                if (d.active && d.kind == Audio::Input)
                    audio->setMuted(d.kind, d.id, !d.muted);
        } else if (auto d = sink()) {
            if (cmd == "toggleSinkMute")
                audio->setMuted(d->kind, d->id, !d->muted);
            if (cmd == "stepVolumeUp" || cmd == "stepVolumeDown")
                audio->setVolume(d->kind, d->id,
                                 clamp(d->volume + (cmd == "stepVolumeUp" ? 1 : -1) * config.volumeStep, 0, 150));
        }
    }
}
const Audio::Device *Controls::sink() const {
    if (audio)
        for (auto &d : audio->devices)
            if (d.kind == Audio::Output && d.active)
                return &d;
    return nullptr;
}
const Tray::Item *Controls::item(const string &key) const {
    if (tray)
        for (auto &i : tray->items)
            if (i.key == key)
                return &i;
    return nullptr;
}
void Controls::show(Control c, float x, bool pin, wl_output *output) {
    deadline = 0;
    if (c.type == Control::Volume && !audio)
        audio = make_unique<Audio>();
    if (c.type == Control::None || (c.type == Control::Item && !item(c.key)))
        return;
    if (flyout && (flyout->finished || (output && flyout->targetOutput() != output)))
        flyout.reset();
    if (!flyout) {
        flyout = make_unique<Flyout>(*this, wayland, context, output);
        if (!flyout->initialize()) {
            trace("popup_unavailable");
            flyout.reset();
            return;
        }
    }
    flyout->show(std::move(c), x, pin);
}
void Controls::hover(Control c, float x, wl_output *output) {
    if (suppressed)
        return;
    if (c.type == Control::Bluetooth || c.type == Control::Settings || (config.managed && c.type == Control::Center))
        c = {};
    if (c.type == Control::Item) {
        auto p = item(c.key);
        if (!p || !p->hasMenu)
            c = {};
    }
    if (hovered == c && hoverOutput == output) {
        anchor = x;
        return;
    }
    hovered = c;
    hoverOutput = output;
    anchor = x;
    if (flyout && flyout->pinned)
        return;
    if (c.type == Control::None)
        inside(false);
    else if (flyout && flyout->owner == c && flyout->targetOutput() == output && !flyout->closing)
        deadline = 0;
    else
        deadline = micros() + (flyout ? 100000 : 240000);
}
void Controls::inside(bool entered) {
    deadline = 0;
    if (!entered && flyout && !flyout->pinned && !flyout->closing && hovered.type == Control::None)
        deadline = micros() + 160000;
}
void Controls::click(Control c, float x, uint32_t button, wl_output *output) {
    deadline = 0;
    if (c.type == Control::Bluetooth) {
        if (!config.managed || (button != BTN_LEFT && !(button == BTN_MIDDLE && bluetoothState)))
            return;
        dismiss();
        puts(button == BTN_LEFT ? "bluetooth" : "bt-toggle");
        fflush(stdout);
        trace("bluetooth_request", "toggle=%d", button == BTN_MIDDLE);
        return;
    }
    if (config.managed && (c.type == Control::Settings || c.type == Control::Center)) {
        dismiss();
        puts(c.type == Control::Settings ? "settings" : button == BTN_LEFT ? "notifications" : "dnd");
        fflush(stdout);
        return;
    }
    if (c.type == Control::Center && (button == BTN_MIDDLE || button == BTN_RIGHT)) {
        notices->setDnd(!notices->dnd);
        return;
    }
    if (c.type == Control::Music && button == BTN_MIDDLE) {
        media->playPause();
        return;
    }
    if (c.type == Control::None) {
        dismiss();
        return;
    }
    if (button == BTN_MIDDLE && c.type == Control::Volume) {
        if (auto d = sink())
            audio->setMuted(d->kind, d->id, !d->muted);
        return;
    }
    if (c.type == Control::Item) {
        auto p = item(c.key);
        if (!p)
            return;
        if (button == BTN_MIDDLE || (button == BTN_LEFT && !p->menuOnly) || !p->hasMenu) {
            tray->activate(c.key, button == BTN_MIDDLE);
            dismiss();
            return;
        }
    }
    if (flyout && flyout->owner == c && flyout->pinned && (!output || flyout->targetOutput() == output)) {
        dismiss();
        return;
    }
    show(c, x, true, output);
}
void Controls::wheel(Control c, const PointerEvent &e) {
    auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
    if (!delta || (e.time && e.time == lastAxis))
        return;
    lastAxis = e.time;
    int direction = delta > 0 ? -1 : 1;
    if (c.type == Control::Volume) {
        if (auto d = sink(); d && d->volumeWritable)
            audio->setVolume(d->kind, d->id, clamp(d->volume + direction * config.volumeStep, 0, 150));
    } else if (c.type == Control::Item)
        tray->scroll(c.key, e.axisValue120 ? -e.axisValue120 : direction * 120);
}
void Controls::dismiss(bool immediate) {
    deadline = 0;
    if (immediate) {
        hovered = {};
        hoverOutput = nullptr;
    }
    if (flyout) {
        flyout->hide();
        if (immediate)
            flyout.reset();
    }
}
void Controls::outputRemoved(wl_output *output) {
    if (!output)
        return;
    if (hoverOutput == output) {
        hoverOutput = nullptr;
        hovered = {};
        deadline = 0;
    }
    if (flyout && flyout->targetOutput() == output) {
        flyout.reset();
        trace("popup_unmapped", "reason=output_removed");
    }
    if (toasts && toasts->targetOutput() == output)
        toasts.reset();
}
bool Controls::isOpenOn(wl_output *output) const {
    return flyout && (!output || !flyout->targetOutput() || flyout->targetOutput() == output);
}
void Controls::pointer(const PointerEvent &e) {
    if (toasts && e.surface == toasts->wlSurface())
        toasts->pointer(e);
    if (flyout && e.surface == flyout->wlSurface())
        flyout->pointer(e);
}
void Controls::keyboard(const KeyboardEvent &e) {
    if (flyout)
        flyout->keyboard(e);
}
void Controls::refresh(Control::Type type) {
    if (flyout && !flyout->closing && (type == Control::None || type == flyout->owner.type))
        flyout->refresh();
}
void Controls::addPoll(vector<pollfd> &fds) {
    fds.push_back({notices->fd, POLLIN, 0});
    fds.push_back({media->fd, POLLIN, 0});
    if (audio)
        fds.push_back({audio->fd, POLLIN, 0});
    if (tray)
        fds.push_back({tray->fd, POLLIN, 0});
}
void Controls::dispatch(const vector<pollfd> &fds) {
    for (auto &p : fds) {
        if (!(p.revents & POLLIN))
            continue;
        if (p.fd == notices->fd)
            notices->drain();
        if (p.fd == media->fd)
            media->drain();
        if (audio && p.fd == audio->fd)
            audio->drain();
        if (tray && p.fd == tray->fd)
            tray->drain();
    }
}
bool Controls::tick() {
    bool changed = false;
    if (media->revision != mediaRevision) {
        mediaRevision = media->revision;
        auto p = player();
        string state = p ? p->key + (p->playing ? "1" : "0") + p->title + p->identity : "";
        if (state != displayedTrack) {
            displayedTrack = std::move(state);
            trace("media_state", "players=%zu playing=%d", media->players.size(), p && p->playing);
            changed = true;
        }
        refresh(Control::Music);
    }
    bool center = flyout && !flyout->closing && flyout->owner.type == Control::Center;
    if (holding != center) {
        holding = center;
        notices->suppress(center);
    }
    bool updated = noticeRevision != notices->revision;
    if (updated) {
        noticeRevision = notices->revision;
        trace("notices", "connected=%d count=%zu popups=%zu dnd=%d", notices->connected, notices->history.size(),
              size_t(ranges::count(notices->history, true, &Notices::Entry::popup)), notices->dnd);
        refresh(Control::Center);
        changed = true;
    }
    if (suppressed || (flyout && !flyout->finished) || notices->dnd || (toasts && toasts->finished))
        toasts.reset();
    if (!suppressed && !flyout && !notices->dnd && !toasts &&
        ranges::any_of(notices->history, &Notices::Entry::popup)) {
        wl_output *primary = wayland.outputs().empty() ? nullptr : wayland.outputs().front().output;
        toasts = make_unique<ToastStack>(*this, wayland, context, primary);
        if (!toasts->initialize())
            toasts.reset();
    } else if (toasts && updated)
        toasts->refresh();
    if (audio && audio->revision != audioRevision) {
        audioRevision = audio->revision;
        trace("audio_state", "connected=%d devices=%zu", audio->connected, audio->devices.size());
        auto d = sink();
        int level = !d ? -2 : d->muted ? -1 : d->volume;
        changed |= level != displayedLevel;
        displayedLevel = level;
        refresh(Control::Volume);
    }
    if (tray && tray->revision != trayRevision) {
        trayRevision = tray->revision;
        trace("tray_state", "items=%zu rows=%zu", tray->items.size(), tray->menu.size());
        if (flyout && ((flyout->owner.type == Control::Item && !item(flyout->owner.key)) ||
                       (flyout->owner.type == Control::Drawer && tray->items.empty())))
            dismiss();
        if (itemsRevision != tray->itemsRevision) {
            itemsRevision = tray->itemsRevision;
            changed = true;
            refresh(Control::Drawer);
        }
        refresh(Control::Item);
    }
    if (flyout && flyout->finished) {
        flyout.reset();
        trace("popup_unmapped");
    }
    if (deadline && micros() >= deadline) {
        deadline = 0;
        if (hovered.type == Control::None || suppressed)
            dismiss();
        else
            show(hovered, anchor, false, hoverOutput);
    }
    if (flyout)
        flyout->tick();
    return changed;
}
int Controls::timeoutMs() const {
    auto next = deadline;
    if (flyout && flyout->due() && (!next || flyout->due() < next))
        next = flyout->due();
    return next ? max(0LL, (next - micros() + 999) / 1000) : -1;
}
