#include "controls.h"
#include "cards.h"
#include "config_lease.h"
#include "config_store.h"
#include "layout_edit.h"
#include "style.h"
#include "spectrum_view.h"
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
        TrayMenu,
        Prev,
        Today,
        Next,
        Notice,
        Clear,
        Dnd,
        Mark,
        Track,
        Transport,
        Seek,
        BrightnessSet,
        LidToggle,
        WifiToggle,
        WifiScan,
        WifiConnect,
        WifiDisconnect,
        BtToggle,
        BtScan,
        BtDevice,
        OpenSidebar,
        ContextAction,
        FocusWindow,
        SelectDay,
        ToggleEvent,
        WeatherRefresh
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
    float radius = 0.f;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
};
string percent(int n) { return n < 0 ? "—" : to_string(n) + "%"; }
string encodeToken(string_view text) {
    static constexpr char hexDigits[] = "0123456789ABCDEF";
    string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(char(c));
        } else {
            out.push_back('%');
            out.push_back(hexDigits[c >> 4]);
            out.push_back(hexDigits[c & 0xF]);
        }
    }
    return out;
}
string formatDuration(int seconds) {
    if (seconds <= 0)
        return "—";
    int mins = (seconds + 30) / 60;
    int h = mins / 60, m = mins % 60;
    if (h > 0)
        return to_string(h) + "h " + to_string(m) + "m";
    return to_string(max(1, m)) + "m";
}
string formatWatts(double w) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f W", w);
    return buf;
}
void sendHost(string_view line) {
    fwrite(line.data(), 1, line.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);
}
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
Lyrics::Playback lyricsPlayback(const Media::Player *p) {
    Lyrics::Playback playback;
    if (p) {
        playback.hasPlayer = true;
        playback.playing = p->playing;
        playback.title = p->title;
        playback.artist = p->artist;
        playback.positionMs = p->position > 0 ? p->position / 1000 : 0;
    }
    return playback;
}
} // namespace

class Flyout final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *face = nullptr, *sub = nullptr;
    Node *headerLayer = nullptr, *bodyContents = nullptr;
    Color paper, inkColor, secondary;
    Color accent, selectedFill;
    Look look;
    vector<Region> regions;
    vector<int> path;
    optional<Action> pressed, highlight, flash;
    long long flashStart = 0;
    optional<Region> drag;
    Rect mainRect{}, subRect{};
    Tween reveal, slide, handoffT, scroll[2];
    bool handoff = false;
    float fromX = 0, fromW = 0, fromH = 0, handoffDir = 1.f;
    float maxScroll[2]{};
    float px = -1, py = -1, anchor;
    int monthOffset = 0;
    string selectedDate;
    long long clockDue = 0;
    gint64 lastClockSec = 0;
    bool dirty = true, moving = false, reduce = reducedMotion();
    bool keyboardMode = false, submenuLeft = false, collapsing = false;
    int hoveredParent = -1;
    long long submenuDue = 0;
    uint32_t lastWheel = 0;
    vector<InputRect> input;
    float originX = 0, originY = 0;
    int column = 0;
    SpectrumView mediaSpectrum;
    uint32_t mediaSpectrumBeat = 0;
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
    void action(Node &n, Rect rect, Action a, float radius = 0.f) {
        auto hover = box(n, inkColor, radius);
        place(*hover, rect.x, rect.y, rect.w, rect.h);
        hover->setOpacity(0);
        rect.x += originX;
        rect.y += originY;
        regions.push_back({rect, std::move(a), column, hover, &n, radius});
    }
    void header(Node &n, Renderer &r, string title, string icon, float w) {
        // Quick BarPopupIdentity.qml: dedicated header rail layer above body.
        auto *hl = child<Node>(n);
        place(*hl, 0, 0, w, 48);
        headerLayer = hl;
        place(*box(*hl, look.headerFill), 0, 0, w, 48);
        glyph(*hl, r, icon, 20, 24, 16, accent);
        line(*hl, r, title, 36, 24, w - 80, 13, FontWeight::Bold);
        action(*hl, {w - 40, 8, 32, 32}, {Action::Dismiss}, 4.f);
        glyph(*hl, r, "x", w - 24, 24, 14, secondary);
    }
    Node &pane(Node &layer, float w, float h, float top, float length, int which) {
        auto clip = child<Node>(layer);
        place(*clip, 0, top, w, h - top);
        clip->setClipChildren(true);
        auto contents = child<Node>(*clip);
        if (which == 0)
            bodyContents = contents;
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
                length += 28 + count * 72;
        }
        if (audio.devices.empty())
            length = 72;
        rootPanel(300, min(48 + length, 620.f));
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
                place(*box(body, d.active && !stream ? selectedFill : look.face, 6.f), 8, y, w - 16, 66);
                if (!stream)
                    action(body, {48, y, w - 58, 30}, {Action::Device, 0, kind, d.id}, 6.f);
                line(body, r, d.title.empty() ? d.name : d.title, 50, y + 16, w - 118, 12, FontWeight::Bold);
                line(body, r, percent(d.volume), w - 60, y + 16, 52, 12, FontWeight::SemiBold, d.muted);
                action(body, {10, y + 12, 34, 42}, {Action::Mute, 0, kind, d.id}, 4.f);
                glyph(body, r,
                      kind == Audio::Input ? (d.muted ? "microphone-off" : "microphone")
                                           : soundGlyph(d.muted, d.volume),
                      27, y + 33, 18, d.muted ? secondary : inkColor);
                float length = max(1.f, w - 66), level = length * clamp(d.volume / 150.f, 0.f, 1.f);
                if (d.volumeWritable)
                    action(body, {50, y + 32, length, 30}, {Action::Volume, 0, kind, d.id});
                auto track = child<Node>(body);
                place(*track, 50, y + 32, length, 30);
                track->setTransformOrigin(length / 2, 15);
                place(*box(*track, withAlpha(secondary, .22f), 4), 0, 0, length, 30);
                auto fill = box(*track, d.muted ? secondary : accent, 4);
                place(*fill, 0, 0, level, 30);
                place(*box(*track, withAlpha(inkColor, .35f)), length * 2 / 3, 6, 1, 18);
                place(*box(*track, d.muted ? secondary : inkColor, 5), clamp(level - 5.f, 0.f, max(0.f, length - 10.f)), 0, 10, 30);
                if (d.volumeWritable)
                    regions.back().slider = {track, fill, d.volume};
                y += 72;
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
            // ContextMenuRow.qml: 6px-rounded card surface behind each row.
            place(*box(n, look.face, 6.f), 6, y + 1, w - 12, 32);
            if (e.enabled)
                action(n, {6, y + 1, w - 12, 32}, {e.submenu ? Action::Submenu : Action::Menu, e.id}, 6.f);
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
        const float rowW = mainRect.w - 12;
        for (auto &item : host.tray->items) {
            const bool menu = item.hasMenu;
            const float mainW = menu ? rowW - 34 : rowW;
            place(*box(n, look.face, 6.f), 6, y + 2, rowW, 36);
            action(n, {6, y + 2, mainW, 36}, {Action::TrayIcon, 0, Audio::Output, 0, item.key}, 6.f);
            glyph(n, r, "app-window", 26, y + 20, 18, secondary);
            line(n, r, item.title.empty() ? item.key : item.title, 46, y + 20, mainW - 52);
            if (menu) {
                // Dedicated menu affordance (Quick's drawer chevron button):
                // a row without ItemIsMenu activates the app on left click, so
                // this button is the only pointer path into its DBusMenu.
                action(n, {6 + rowW - 34, y + 2, 34, 36}, {Action::TrayMenu, 0, Audio::Output, 0, item.key}, 6.f);
                glyph(n, r, "chevron-right", 6 + rowW - 20, y + 20, 16, secondary);
            }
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
    void brightnessPanel(Renderer &r) {
        const auto &b = host.devices.brightness;
        const int pct = b.known && b.percent >= 0 ? b.percent : host.status.brightness;
        const bool avail = b.known ? b.available : pct >= 0;
        const float w = 260;
        const bool showReason = avail && !b.reason.empty();
        const float cardH = avail ? (showReason ? 98.f : 80.f) : 56.f;
        rootPanel(w, 48 + 10 + cardH + 10);
        header(*face, r, "屏幕亮度", "sun", w);
        const Color cardBg = look.face;
        place(*box(*face, cardBg, 6), 8, 58, w - 16, cardH);
        if (!avail) {
            line(*face, r, b.reason.empty() ? "未检测到背光设备" : b.reason, 20, 86, w - 40, 12, FontWeight::Normal,
                 true);
            return;
        }
        const int shown = clamp(pct, 1, 100);
        line(*face, r, b.device.empty() ? "亮度" : b.device, 18, 76, w - 88, 12, FontWeight::Bold);
        line(*face, r, percent(shown), w - 60, 76, 44, 12, FontWeight::SemiBold);
        float length = w - 36, level = length * clamp(shown / 100.f, 0.f, 1.f);
        action(*face, {18, 94, length, 30}, {Action::BrightnessSet});
        auto track = child<Node>(*face);
        place(*track, 18, 94, length, 30);
        track->setTransformOrigin(length / 2, 15);
        place(*box(*track, withAlpha(secondary, .24f), 4), 0, 0, length, 30);
        auto fill = box(*track, accent, 4);
        place(*fill, 0, 0, level, 30);
        place(*box(*track, inkColor, 5), clamp(level - 5.f, 0.f, max(0.f, length - 10.f)), 0, 10, 30);
        regions.back().slider = {track, fill, shown};
        if (showReason)
            line(*face, r, b.reason, 18, 136, w - 36, 11, FontWeight::Normal, true);
    }
    void batteryPanel(Renderer &r) {
        const auto &b = host.devices.battery;
        const bool useHost = b.known && b.available;
        const bool avail = useHost || host.status.battery >= 0;
        const bool ready = useHost ? b.ready : host.status.battery >= 0;
        const int pct = useHost ? b.percent : host.status.battery;
        const bool charging = useHost ? b.charging : host.status.charging;
        const bool full = useHost && b.full;
        const bool plugged = useHost && b.pluggedIn;
        const bool warn = useHost ? (b.low || b.critical) : (pct >= 0 && pct <= 20 && !charging);
        const Color amber = hex("#FFB04F"), pink = hex("#FF6680");
        const Color stateColor = (charging || plugged) ? amber : warn ? pink : accent;
        const string stateText = !avail      ? "无电池"
                                 : !ready    ? "读取中"
                                 : charging  ? "充电中"
                                 : full      ? "已充满"
                                 : plugged   ? "已接电源"
                                 : b.critical ? "电量极低"
                                 : b.low     ? "电量低"
                                             : "使用电池";
        const bool showRate = avail && ready && !(full && b.rateW <= 0.05) && b.rateW > 0.05;
        const bool showTime = avail && ready && !full && b.timeSec > 0;
        float cardH = 68.f + (showRate ? 20.f : 0.f) + (showTime ? 20.f : 0.f) + ((showRate || showTime) ? 12.f : 0.f);
        float lidH = 40.f;
        float footerH = host.config.managed ? 34.f : 0.f;
        float totalH = 48 + 12 + cardH + 8 + lidH + (footerH > 0 ? 8 + footerH : 0) + 12;
        const float w = 260;
        rootPanel(w, totalH);
        header(*face, r, "电池", charging ? "battery-charging" : "battery-3", w);
        const Color cardBg = look.face;
        float y = 60;
        place(*box(*face, cardBg, 6), 12, y, w - 24, cardH);
        if (!avail) {
            line(*face, r, b.reason.empty() ? "无电池" : b.reason, 24, y + 24, w - 48, 12, FontWeight::Normal, true);
        } else {
            auto pctLabel = label(*face, ready && pct >= 0 ? to_string(pct) + "%" : "—", 22,
                                  (charging || plugged) ? amber : warn ? pink : inkColor, FontWeight::Bold);
            pctLabel->setFontFamily("monospace");
            alignText(r, *pctLabel, 24, y + 24);
            line(*face, r, stateText, w - 96, y + 24, 72, 12, FontWeight::SemiBold, !(charging || plugged || warn));
            place(*box(*face, withAlpha(secondary, .24f), 3), 24, y + 48, w - 48, 6);
            float fillW = ready && pct >= 0 ? (w - 48) * clamp(pct / 100.f, 0.f, 1.f) : 0.f;
            if (fillW > 0)
                place(*box(*face, stateColor, 3), 24, y + 48, fillW, 6);
            float ty = y + 66;
            if (showRate || showTime) {
                place(*box(*face, withAlpha(secondary, .2f)), 24, ty - 4, w - 48, 1);
                if (showRate) {
                    line(*face, r, charging ? "充电功率" : "放电功率", 24, ty + 10, 120, 11, FontWeight::Normal, true);
                    line(*face, r, formatWatts(b.rateW), w - 88, ty + 10, 64, 11, FontWeight::SemiBold);
                    ty += 20;
                }
                if (showTime) {
                    line(*face, r, charging ? "预计充满" : "预计剩余", 24, ty + 10, 120, 11, FontWeight::Normal, true);
                    line(*face, r, formatDuration(b.timeSec), w - 88, ty + 10, 64, 11, FontWeight::SemiBold);
                }
            }
        }
        y += cardH + 8;
        place(*box(*face, cardBg, 6), 12, y, w - 24, lidH);
        if (b.lidAvailable) {
            action(*face, {12, y, w - 24, lidH}, {Action::LidToggle}, 6.f);
            line(*face, r, b.lidReason.empty() ? "合盖关屏不休眠" : b.lidReason, 24, y + 20, w - 96, 13, FontWeight::Normal);
            place(*box(*face, b.lidEnabled ? accent : withAlpha(secondary, .32f), 9), w - 54, y + 11, 32, 18);
            place(*box(*face, inkColor, 7), b.lidEnabled ? w - 38 : w - 52, y + 13, 14, 14);
        } else {
            line(*face, r, "合盖策略不可用", 24, y + 20, w - 48, 12, FontWeight::Normal, true);
        }
        if (host.config.managed) {
            y += lidH + 8;
            place(*box(*face, withAlpha(inkColor, .05f), 4), 12, y, w - 24, footerH);
            action(*face, {12, y, w - 24, footerH}, {Action::OpenSidebar, 0, Audio::Output, 0, "battery"});
            alignText(r, *label(*face, "打开电源面板", 12, inkColor, FontWeight::SemiBold), w / 2, y + footerH / 2, true);
        }
    }
    void networkPanel(Renderer &r) {
        const auto &n = host.devices.network;
        const bool wired = n.known ? n.ethernetConnected : host.status.network == "ethernet";
        const bool wifiOn = n.known ? n.wifiEnabled : host.status.network == "wifi";
        const bool wifiUp = n.known ? n.wifiConnected : host.status.network == "wifi";
        const float w = 260;
        const size_t listCount = wifiOn ? n.networks.size() : 0;
        const float linkH = 54.f;
        const float ctrlH = 38.f;
        const float listH = listCount ? float(listCount) * 40.f + 4.f : 34.f;
        const float footerH = host.config.managed ? 34.f : 0.f;
        const float totalBody = 12 + linkH + 8 + ctrlH + 8 + listH + (footerH > 0 ? 8 + footerH : 0) + 12;
        rootPanel(w, min(48 + totalBody, 460.f));
        header(*face, r, "网络", wired ? "ethernet" : (wifiOn ? "wifi" : "wifi-off"), w);
        auto &body = pane(*face, w, mainRect.h, 48, totalBody, 0);
        const Color cardBg = look.face;
        float y = 12;
        place(*box(body, cardBg, 6), 12, y, w - 24, linkH);
        string linkTitle = wired          ? (n.ethernetName.empty() ? "有线已连接" : n.ethernetName)
                           : n.connecting ? ("正在连接 " + n.connectingTo)
                           : wifiUp       ? (n.activeSsid.empty() ? "Wi-Fi 已连接" : n.activeSsid)
                           : wifiOn       ? "未连接网络"
                                          : "Wi-Fi 已关闭";
        string linkSub = !n.ip.empty() ? n.ip
                         : wired       ? "以太网链路就绪"
                         : wifiUp      ? ("信号 " + to_string(n.signal) + "%")
                                       : (n.wifiAvailable ? "点击下方网络以连接" : "未检测到无线网卡");
        if (!n.reason.empty() && !n.connecting)
            linkSub = n.reason;
        line(body, r, linkTitle, 24, y + 18, w - 48, 14, FontWeight::SemiBold);
        line(body, r, linkSub, 24, y + 38, w - 48, 11, FontWeight::Normal, true);
        y += linkH + 8;

        place(*box(body, cardBg, 6), 12, y, w - 84, ctrlH);
        if (n.wifiAvailable || !n.known)
            action(body, {12, y, w - 84, ctrlH}, {Action::WifiToggle}, 6.f);
        line(body, r, "Wi-Fi", 24, y + 19, 100, 13, FontWeight::SemiBold, !(n.wifiAvailable || !n.known));
        auto wifiPill = box(body, wifiOn ? accent : withAlpha(secondary, .22f), 10);
        wifiPill->setBorder(wifiOn ? accent : withAlpha(secondary, .45f), 1.5f);
        place(*wifiPill, w - 122, y + 9, 44, 20);
        place(*box(body, inkColor, 7), wifiOn ? w - 96 : w - 119, y + 12, 14, 14);

        place(*box(body, cardBg, 6), w - 66, y, 54, ctrlH);
        if (wifiOn)
            action(body, {w - 66, y, 54, ctrlH}, {Action::WifiScan}, 6.f);
        alignText(r, *label(body, n.scanning ? "…" : "扫描", 12, wifiOn ? inkColor : secondary, FontWeight::SemiBold),
                  w - 39, y + 19, true);
        y += ctrlH + 8;

        if (!wifiOn) {
            line(body, r, "开启 Wi-Fi 以查看附近网络", 24, y + 16, w - 48, 12, FontWeight::Normal, true);
            y += 34;
        } else if (n.networks.empty()) {
            line(body, r, n.scanning ? "正在扫描网络…" : "暂无可用无线网络", 24, y + 16, w - 48, 12, FontWeight::Normal,
                 true);
            y += 34;
        } else {
            for (const auto &net : n.networks) {
                place(*box(body, net.connected ? selectedFill : look.face, 6), 8, y, w - 16, 36);
                action(body, {8, y, w - 16, 36},
                       {net.connected ? Action::WifiDisconnect : Action::WifiConnect, 0, Audio::Output, 0, net.ssid},
                       6.f);
                line(body, r, net.ssid, 18, y + 18, w - 104, 11, FontWeight::Bold);
                line(body, r, to_string(net.signal) + "%", w - 74, y + 18, 38, 10, FontWeight::Normal, true);
                if (net.connected)
                    glyph(body, r, "check", w - 22, y + 18, 15, accent);
                y += 40;
            }
            y += 4;
        }
        if (host.config.managed) {
            y += 8;
            place(*box(body, withAlpha(inkColor, .05f), 4), 12, y, w - 24, footerH);
            action(body, {12, y, w - 24, footerH}, {Action::OpenSidebar, 0, Audio::Output, 0, "network"}, 4.f);
            alignText(r, *label(body, "打开网络面板", 12, inkColor, FontWeight::SemiBold), w / 2, y + footerH / 2, true);
        }
    }
    void bluetoothPanel(Renderer &r) {
        const auto &bt = host.devices.bluetooth;
        const bool avail = bt.known ? bt.available : host.bluetoothState > 0;
        const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
        const float w = 260;
        const size_t count = on ? bt.devices.size() : 0;
        const float ctrlH = 40.f;
        const bool showReason = avail && on && !bt.reason.empty();
        const float reasonH = showReason ? 24.f : 0.f;
        const float listH = count ? float(count) * 40.f + 4.f : 36.f;
        const float footerH = host.config.managed ? 34.f : 0.f;
        const float totalBody = 12 + ctrlH + 8 + reasonH + listH + (footerH > 0 ? 8 + footerH : 0) + 12;
        rootPanel(w, min(48 + totalBody, 440.f));
        header(*face, r, "蓝牙", "bluetooth", w);
        auto &body = pane(*face, w, mainRect.h, 48, totalBody, 0);
        const Color cardBg = look.face;
        float y = 12;

        place(*box(body, cardBg, 6), 12, y, w - 84, ctrlH);
        if (avail)
            action(body, {12, y, w - 84, ctrlH}, {Action::BtToggle}, 6.f);
        line(body, r, avail ? (on ? "蓝牙已开启" : "蓝牙已关闭") : (bt.reason.empty() ? "无蓝牙适配器" : bt.reason),
             24, y + 20, w - 138, 13, FontWeight::SemiBold, !avail);
        if (avail) {
            auto btPill = box(body, on ? accent : withAlpha(secondary, .22f), 10);
            btPill->setBorder(on ? accent : withAlpha(secondary, .45f), 1.5f);
            place(*btPill, w - 122, y + 10, 44, 20);
            place(*box(body, inkColor, 7), on ? w - 96 : w - 119, y + 13, 14, 14);
        }
        place(*box(body, cardBg, 6), w - 66, y, 54, ctrlH);
        if (avail && on)
            action(body, {w - 66, y, 54, ctrlH}, {Action::BtScan}, 6.f);
        alignText(r, *label(body, bt.scanning ? "…" : "扫描", 12, avail && on ? inkColor : secondary, FontWeight::SemiBold),
                  w - 39, y + 20, true);
        y += ctrlH + 8;
        if (showReason) {
            line(body, r, bt.reason, 24, y + 10, w - 48, 11, FontWeight::Normal, true);
            y += reasonH;
        }

        if (!avail) {
            line(body, r, bt.reason.empty() ? "未检测到蓝牙硬件或服务" : bt.reason, 24, y + 18, w - 48, 12,
                 FontWeight::Normal, true);
            y += 36;
        } else if (!on) {
            line(body, r, "开启蓝牙以连接设备", 24, y + 18, w - 48, 12, FontWeight::Normal, true);
            y += 36;
        } else if (bt.devices.empty()) {
            line(body, r, bt.scanning ? "正在搜索蓝牙设备…" : "暂无已配对或附近设备", 24, y + 18, w - 48, 12,
                 FontWeight::Normal, true);
            y += 36;
        } else {
            for (const auto &dev : bt.devices) {
                place(*box(body, dev.connected ? selectedFill : look.face, 6), 12, y, w - 24, 36);
                action(body, {12, y, w - 24, 36}, {Action::BtDevice, 0, Audio::Output, 0, dev.address}, 6.f);
                line(body, r, dev.name.empty() ? dev.address : dev.name, 24, y + 18, w - 116, 13,
                     dev.connected ? FontWeight::SemiBold : FontWeight::Normal);
                string meta = dev.busy ? "处理中" : dev.battery >= 0 ? percent(dev.battery) : dev.paired ? "已配对" : "";
                if (!meta.empty())
                    line(body, r, meta, w - 84, y + 18, 44, 11, FontWeight::Normal, true);
                if (dev.connected)
                    glyph(body, r, "check", w - 26, y + 18, 15, accent);
                y += 40;
            }
            y += 4;
        }
        if (host.config.managed) {
            y += 8;
            place(*box(body, withAlpha(inkColor, .05f), 4), 12, y, w - 24, footerH);
            action(body, {12, y, w - 24, footerH}, {Action::OpenSidebar, 0, Audio::Output, 0, "bluetooth"}, 4.f);
            alignText(r, *label(body, "打开蓝牙面板", 12, inkColor, FontWeight::SemiBold), w / 2, y + footerH / 2, true);
        }
    }
    void contextPanel(Renderer &r) {
        const bool hasWidget = !owner.key.empty() && owner.section >= 0 && owner.index >= 0;
        struct ItemRow {
            string id, text, icon;
            int block;
        };
        vector<ItemRow> rows;
        if (host.config.managed)
            rows.push_back({"layout-mode", "布局编辑模式", "layout-grid", 0});
        if (hasWidget) {
            rows.push_back({"move-left", "向左移动", "chevron-left", 0});
            rows.push_back({"move-right", "向右移动", "chevron-right", 0});
            rows.push_back({"move-section", "移至下一分区", "arrows-exchange", 0});
            if (host.config.managed)
                rows.push_back({"remove", "移除组件", "trash", 1});
        }
        rows.push_back({"shell-settings", "壳层设置", "settings", host.config.managed ? 2 : 1});
        float h = 12;
        int prevBlock = -1;
        for (const auto &row : rows) {
            if (prevBlock >= 0 && row.block != prevBlock)
                h += 9;
            h += 34;
            prevBlock = row.block;
        }
        const float w = 236;
        rootPanel(w, 48 + h);
        auto widgetTitle = [](string_view id) -> string {
            if (id == "brightness") return "屏幕亮度";
            if (id == "volume") return "音量";
            if (id == "battery") return "电池";
            if (id == "network") return "网络";
            if (id == "bluetooth") return "蓝牙";
            if (id == "clock") return "时钟";
            if (id == "notifications") return "通知";
            if (id == "settings") return "设置";
            if (id == "launcher") return "启动器";
            if (id == "workspaces") return "工作区";
            if (id == "active-window") return "当前窗口";
            if (id == "media") return "媒体";
            if (id == "tray") return "托盘";
            if (id == "system-monitor") return "系统监控";
            if (id == "divider") return "分隔线";
            return string(id);
        };
        header(*face, r, hasWidget ? widgetTitle(owner.key) : "顶栏", "settings", w);
        auto &body = pane(*face, w, mainRect.h, 48, h, 0);
        float y = 6;
        prevBlock = -1;
        for (const auto &row : rows) {
            if (prevBlock >= 0 && row.block != prevBlock) {
                place(*box(body, withAlpha(secondary, .23f)), 16, y + 4, w - 32, 1);
                y += 9;
            }
            // ContextMenuRow.qml: 6px-rounded card surface, 32px tall, 10px glyph inset.
            place(*box(body, look.face, 6.f), 6, y + 1, w - 12, 32);
            action(body, {6, y + 1, w - 12, 32}, {Action::ContextAction, owner.section, Audio::Output, uint32_t(max(0, owner.index)), row.id}, 6.f);
            glyph(body, r, row.icon, 24, y + 17, 16, row.id == "remove" ? hex("#FF6680") : secondary);
            line(body, r, row.text, 44, y + 17, w - 58, 13, FontWeight::Normal);
            y += 34;
            prevBlock = row.block;
        }
    }
    void hintPanel(Renderer &r) {
        const auto &h = host.hint;
        const size_t count = h.windows.size();
        const float cardW = 164.f, cardH = 62.f, gap = 8.f;
        const size_t cols = count ? min<size_t>(count, 4) : 1;
        const size_t rows = count ? (count + cols - 1) / cols : 1;
        const float w = min(float(width()) - 24.f, max(320.f, float(cols) * cardW + float(cols - 1) * gap + 24.f));
        const float headerH = h.summary.empty() ? 48.f : 56.f;
        const float bodyH = count ? (float(rows) * cardH + float(rows - 1) * gap + 24.f) : 58.f;
        rootPanel(w, min(headerH + bodyH, 360.f));

        // Shared osu!lazer header rail: 4px accent bar, keyboard glyph, title + key sequence.
        place(*box(*face, accent), 0, 0, 4, headerH);
        svg(*face, r, "keyboard.svg", 20, accent)->setPosition(16, round(headerH / 2 - 10));
        const float badgeReserve = (h.prevCount > 0 || h.nextCount > 0) ? 92.f : 16.f;
        const string titleText = h.title.empty() ? "概览" : h.title;
        if (h.summary.empty()) {
            line(*face, r, titleText, 46, headerH / 2, w - 46 - badgeReserve, 15, FontWeight::Bold);
        } else {
            line(*face, r, titleText, 46, 20, w - 46 - badgeReserve, 15, FontWeight::Bold);
            auto seq = label(*face, h.summary, 11, secondary, FontWeight::SemiBold);
            seq->setFontFamily("monospace");
            seq->setMaxWidth(max(1.f, w - 46 - badgeReserve));
            alignText(r, *seq, 46, 40);
        }
        if (h.prevCount > 0 || h.nextCount > 0) {
            string adj;
            if (h.prevCount > 0)
                adj += "←" + to_string(h.prevCount);
            if (h.nextCount > 0) {
                if (!adj.empty())
                    adj += "  ";
                adj += to_string(h.nextCount) + "→";
            }
            auto badge = label(*face, adj, 11, secondary, FontWeight::SemiBold);
            badge->setFontFamily("monospace");
            alignText(r, *badge, w - 46, headerH / 2, true);
        }
        place(*box(*face, withAlpha(secondary, .18f)), 12, headerH - 1, w - 24, 1);

        auto &body = pane(*face, w, mainRect.h, headerH, bodyH, 0);
        const Color cardBg = look.face;
        if (!count) {
            alignText(r, *label(body, "当前工作区无窗口", 13, secondary), w / 2, 29, true);
            return;
        }
        const float actualCardW = (w - 24.f - float(cols - 1) * gap) / float(cols);
        for (size_t i = 0; i < count; ++i) {
            const auto &win = h.windows[i];
            const size_t col = i % cols, row = i / cols;
            const float cx = 12.f + float(col) * (actualCardW + gap);
            const float cy = 12.f + float(row) * (cardH + gap);
            place(*box(body, win.focused ? selectedFill : cardBg, 6), cx, cy, actualCardW, cardH);
            if (win.focused)
                place(*box(body, accent), cx, cy + cardH - 3, actualCardW, 3);
            if (win.id)
                action(body, {cx, cy, actualCardW, cardH}, {Action::FocusWindow, 0, Audio::Output, uint32_t(win.id), to_string(win.id)});
            string iconPath = host.index.iconPath(win.appId);
            if (iconPath.empty() && !win.icon.empty())
                iconPath = win.icon;
            if (!iconPath.empty()) {
                auto img = child<Image>(body);
                place(*img, cx + 10, cy + 17, 26, 26);
                img->setSourceFile(r, iconPath);
            } else {
                svg(body, r, "window.svg", 22, secondary)->setPosition(cx + 12, cy + 19);
            }
            const string mainTitle = win.title.empty() ? (win.appId.empty() ? "窗口" : win.appId) : win.title;
            line(body, r, mainTitle, cx + 44, cy + 22, actualCardW - 54, 13, FontWeight::SemiBold);
            if (!win.appId.empty())
                line(body, r, win.appId, cx + 44, cy + 42, actualCardW - 54, 11, FontWeight::Normal, true);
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
            place(*box(*face, active ? selectedFill : look.face, 4), x, 54, length, 32);
            action(*face, {x, 54, length, 32}, {cmd}, 4.f);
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
        const auto view = host.mediaView();
        const bool has = view.has;
        const bool playing = view.playing;
        const string &title = view.title;
        const string &artist = view.artist;
        const string &album = view.album;
        const string &art = view.art;
        const string &identity = view.identity;
        const bool hasLyric = view.hasLyric;
        const float lyricH = hasLyric
                                 ? 12.f + (view.lyric.empty() ? 0.f : 20.f) + (view.nextLyric.empty() ? 0.f : 18.f) +
                                       6.f
                                 : 0.f;
        const size_t rows = p ? host.media->players.size() : (has ? 1 : 0);
        const bool spectrumBand = has && host.spectrum && host.config.showAudioSpectrum && !reduce;
        const float bandOffset = spectrumBand ? 44.f : 0.f;
        float length = has ? (208.f + rows * 40.f) + lyricH + bandOffset : 100.f;
        rootPanel(380, min(558.f, 48 + length));
        float w = mainRect.w;
        header(*face, r, "正在播放", "music", w);
        auto &area = pane(*face, w, mainRect.h, 48, length, 0);
        if (!has) {
            alignText(r, *label(area, "暂无播放器", 14, secondary), w / 2, 46, true);
            return;
        }
        place(*box(area, withAlpha(inkColor, .06f), 6), 16, 14, 78, 78);
        glyph(area, r, "music", 55, 53, 32, secondary);
        if (!art.empty()) {
            auto image = child<Image>(area);
            place(*image, 16, 14, 78, 78);
            image->setSourceFile(r, art);
        }
        line(area, r, title.empty() ? identity : title, 108, 30, w - 126, 16, FontWeight::Bold);
        line(area, r, artist, 108, 56, w - 126, 14, FontWeight::Normal, true);
        line(area, r, album, 108, 79, w - 126, 12, FontWeight::Normal, true);
        if (spectrumBand) {
            mediaSpectrum.mount(area);
            if (auto *band = mediaSpectrum.rootNode())
                place(*band, 16, 102, max(1.f, w - 32), 40);
        }
        float progress = p && p->length > 0 ? unit(float(p->position) / p->length) : 0;
        place(*box(area, withAlpha(secondary, .2f), 2), 18, 115 + bandOffset, w - 36, 4);
        place(*box(area, accent, 2), 18, 115 + bandOffset, (w - 36) * progress, 4);
        if (p && p->canSeek && p->length > 0)
            action(area, {18, 104 + bandOffset, w - 36, 26}, {Action::Seek, 0, Audio::Output, 0, p->key});
        for (int k = -1; k <= 1; ++k) {
            float x = w / 2 + k * 70;
            bool enabled = p && (k < 0 ? p->canPrev : k > 0 ? p->canNext : playing ? p->canPause : p->canPlay);
            if (!k)
                place(*box(area, accent, 23), x - 23, 142 + bandOffset, 46, 46);
            if (enabled)
                action(area, {x - 24, 141 + bandOffset, 48, 48}, {Action::Transport, k});
            svg(area, r,
                k < 0        ? "previous.svg"
                : k > 0      ? "next.svg"
                : playing ? "pause.svg"
                              : "play.svg",
                22,
                !enabled ? secondary
                : k      ? inkColor
                         : inkColor)
                ->setPosition(x - 11, 154 + bandOffset);
        }
        float y = 200 + bandOffset;
        if (p) {
            for (auto &item : host.media->players) {
                place(*box(area, item.key == p->key ? selectedFill : look.face, 6.f), 10, y, w - 20, 36);
                action(area, {10, y, w - 20, 36}, {Action::Track, 0, Audio::Output, 0, item.key}, 6.f);
                line(area, r, item.identity, 24, y + 18, w - 80);
                if (item.key == p->key)
                    glyph(area, r, "check", w - 30, y + 18, 17, accent);
                y += 40;
            }
        } else {
            place(*box(area, selectedFill), 10, y, w - 20, 36);
            line(area, r, identity.empty() ? "播放器" : identity, 24, y + 18, w - 80);
            glyph(area, r, "check", w - 30, y + 18, 17, accent);
            y += 40;
        }
        if (hasLyric) {
            // Collapses to zero height without lyrics so the panel keeps its
            // previous layout instead of reserving an empty slot.
            float top = length - lyricH;
            place(*box(area, withAlpha(inkColor, .05f), 6), 12, top, w - 24, lyricH - 8);
            place(*box(area, accent, 2), 16, top + 8, 3, lyricH - 24);
            float ty = top + 10;
            if (!view.lyric.empty()) {
                line(area, r, view.lyric, 28, ty + 8, w - 52, 14, FontWeight::SemiBold);
                ty += 20;
            }
            if (!view.nextLyric.empty())
                line(area, r, view.nextLyric, 28, ty + 8, w - 52, 12, FontWeight::Normal, true);
        }
    }
    void calendar(Renderer &r) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        lastClockSec = g_date_time_to_unix(now);
        clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        auto dateKeyOf = [](int y, int mo, int d) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, mo, d);
            return string(buf);
        };
        const string todayKey = dateKeyOf(g_date_time_get_year(now), g_date_time_get_month(now),
                                          g_date_time_get_day_of_month(now));
        if (selectedDate.empty())
            selectedDate = todayKey;

        g_autoptr(GDateTime) month = g_date_time_add_months(now, monthOffset);
        int year = g_date_time_get_year(month), m = g_date_time_get_month(month);
        g_autoptr(GDateTime) start = g_date_time_new_local(year, m, 1, 12, 0, 0);
        int week = g_date_time_get_day_of_week(start) - 1;
        int daysInMonth = g_date_get_days_in_month(GDateMonth(m), year);
        int gridRows = (week + daysInMonth + 6) / 7;

        const auto &cal = host.calendar;
        vector<const CalendarState::Event *> dayEvents;
        for (const auto &ev : cal.events)
            if (ev.date == selectedDate)
                dayEvents.push_back(&ev);

        const float w = 348.f;
        const float clockCardH = cal.weather.available ? 104.f : 68.f;
        const float gridCardH = 66.f + float(gridRows) * 34.f + 10.f;
        const float eventsCardH = dayEvents.empty() ? 58.f : (34.f + float(min<size_t>(dayEvents.size(), 5)) * 34.f + 8.f);
        const size_t zoneCount = min<size_t>(cal.zones.size(), 3);
        const float worldCardH = zoneCount ? (30.f + float(zoneCount) * 28.f + 8.f) : 0.f;
        const float footerH = host.config.managed ? 44.f : 10.f;
        const float bodyLen = 10.f + clockCardH + 8.f + gridCardH + 8.f + eventsCardH +
                              (worldCardH > 0 ? 8.f + worldCardH : 0.f) + footerH;
        rootPanel(w, min(620.f, 48.f + bodyLen));
        header(*face, r, "时钟与日历", "calendar", w);
        auto &body = pane(*face, w, mainRect.h, 48, bodyLen, 0);
        const Color cardBg = look.face;
        float y = 10.f;

        // Card 1: Live local clock + UTC offset + optional weather strip
        place(*box(body, cardBg, 6), 12, y, w - 24, clockCardH);
        g_autofree char *hms = g_date_time_format(now, "%H:%M:%S");
        auto timeLbl = label(body, hms ? hms : "", 22, inkColor, FontWeight::Bold);
        timeLbl->setFontFamily("monospace");
        alignText(r, *timeLbl, 24, y + 22);
        const gint64 offMin = g_date_time_get_utc_offset(now) / (60LL * G_USEC_PER_SEC);
        char utcBuf[24];
        if (offMin % 60 == 0)
            snprintf(utcBuf, sizeof(utcBuf), "UTC%+lld", (long long)(offMin / 60));
        else
            snprintf(utcBuf, sizeof(utcBuf), "UTC%+.1f", double(offMin) / 60.0);
        auto utcLbl = label(body, utcBuf, 11, accent, FontWeight::Bold);
        utcLbl->setFontFamily("monospace");
        utcLbl->measure(r);
        utcLbl->setPosition(round(w - 24 - utcLbl->width()), round(y + 22 - utcLbl->height() / 2));
        static constexpr const char *wkNames[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日"};
        int dow = clamp(g_date_time_get_day_of_week(now) - 1, 0, 6);
        line(body, r, todayKey + "  " + wkNames[dow], 24, y + 48, w - 48, 12, FontWeight::Normal, true);
        if (cal.weather.available) {
            place(*box(body, withAlpha(secondary, .18f)), 22, y + 66, w - 44, 1);
            char tempBuf[32];
            snprintf(tempBuf, sizeof(tempBuf), "%.0f°C", cal.weather.temperature);
            string wx = string(tempBuf);
            if (!cal.weather.condition.empty()) {
                string cond = cal.weather.condition;
                if (cond == "clear") cond = "晴";
                else if (cond == "partly-cloudy") cond = "多云";
                else if (cond == "cloudy") cond = "阴";
                else if (cond == "rain") cond = "雨";
                else if (cond == "snow") cond = "雪";
                else if (cond == "thunderstorm") cond = "雷暴";
                wx += " · " + cond;
            }
            if (!cal.weather.location.empty())
                wx += " · " + cal.weather.location;
            glyph(body, r, "sun", 32, y + 85, 16, accent);
            line(body, r, wx, 46, y + 85, w - 96, 12, FontWeight::SemiBold);
            if (host.config.managed) {
                action(body, {w - 46, y + 71, 28, 28}, {Action::WeatherRefresh});
                glyph(body, r, "refresh", w - 32, y + 85, 15, secondary);
            }
        }
        y += clockCardH + 8.f;

        // Card 2: Interactive month grid with event dots
        place(*box(body, cardBg, 6), 12, y, w - 24, gridCardH);
        const float gx0 = 20.f, step = (w - 40.f) / 7.f;
        action(body, {16, y + 6, 32, 28}, {Action::Prev});
        action(body, {w - 48, y + 6, 32, 28}, {Action::Next});
        action(body, {w - 96, y + 6, 44, 28}, {Action::Today});
        glyph(body, r, "chevron-left", 32, y + 20, 16, secondary);
        glyph(body, r, "chevron-right", w - 32, y + 20, 16, secondary);
        alignText(r, *label(body, "今天", 12, accent, FontWeight::SemiBold), w - 74, y + 20, true);
        line(body, r, to_string(year) + " 年 " + to_string(m) + " 月", 54, y + 20, w - 156, 14, FontWeight::Bold);
        float cx = gx0 + step / 2;
        for (auto day : {"一", "二", "三", "四", "五", "六", "日"}) {
            alignText(r, *label(body, day, 11, secondary), cx, y + 48, true);
            cx += step;
        }
        for (int d = 1; d <= daysInMonth; ++d) {
            int a = week + d - 1;
            float x = gx0 + step * (a % 7 + .5f), cy = y + 74.f + 34.f * (a / 7);
            const string dk = dateKeyOf(year, m, d);
            const bool isToday = dk == todayKey;
            const bool isSel = dk == selectedDate;
            const bool hasEv = ranges::any_of(cal.events, [&](const auto &e) { return e.date == dk; });
            if (isToday)
                place(*box(body, accent, 4), x - 16, cy - 15, 32, 30);
            else if (isSel) {
                place(*box(body, selectedFill, 4), x - 16, cy - 15, 32, 30);
                place(*box(body, accent), x - 16, cy + 13, 32, 2);
            }
            action(body, {x - 16, cy - 15, 32, 30}, {Action::SelectDay, 0, Audio::Output, 0, dk});
            alignText(r,
                      *label(body, to_string(d), 13, inkColor,
                             isToday || isSel ? FontWeight::Bold : FontWeight::Normal),
                      x, cy - (hasEv ? 2.f : 0.f), true);
            if (hasEv)
                place(*box(body, isToday ? inkColor : accent, 2), x - 2, cy + 9, 4, 4);
        }
        y += gridCardH + 8.f;

        // Card 3: Selected day events
        place(*box(body, cardBg, 6), 12, y, w - 24, eventsCardH);
        line(body, r, selectedDate + "  日程", 22, y + 17, w - 44, 12, FontWeight::SemiBold, true);
        if (dayEvents.empty()) {
            line(body, r, "当日无日程", 22, y + 40, w - 44, 12, FontWeight::Normal, true);
        } else {
            float ey = y + 32.f;
            for (size_t i = 0; i < min<size_t>(dayEvents.size(), 5); ++i) {
                const auto *ev = dayEvents[i];
                if (!ev->id.empty() && host.config.managed)
                    action(body, {16, ey, w - 32, 32}, {Action::ToggleEvent, 0, Audio::Output, 0, ev->id});
                place(*box(body, ev->done ? accent : withAlpha(secondary, .25f), 3), 24, ey + 9, 14, 14);
                if (ev->done)
                    glyph(body, r, "check", 31, ey + 16, 11, inkColor);
                string timeTxt = ev->time.empty() ? "全天" : ev->time;
                auto tm = label(body, timeTxt, 11, secondary, FontWeight::SemiBold);
                tm->setFontFamily("monospace");
                alignText(r, *tm, 46, ey + 16);
                line(body, r, ev->title, 92, ey + 16, w - 114, 13, FontWeight::Normal, ev->done);
                ey += 34.f;
            }
        }
        y += eventsCardH + 8.f;

        // Card 4: Live World Clocks (computed via GLib GTimeZone)
        if (zoneCount > 0) {
            place(*box(body, cardBg, 6), 12, y, w - 24, worldCardH);
            line(body, r, "世界时钟", 22, y + 15, w - 44, 12, FontWeight::SemiBold, true);
            float wy = y + 28.f;
            for (size_t i = 0; i < zoneCount; ++i) {
                const string &tzName = cal.zones[i];
                string city = tzName;
                if (auto slash = city.rfind('/'); slash != string::npos)
                    city = city.substr(slash + 1);
                ranges::replace(city, '_', ' ');
                string formatted = "--:--";
                if (GTimeZone *tz = g_time_zone_new_identifier(tzName.c_str())) {
                    if (GDateTime *zt = g_date_time_new_now(tz)) {
                        g_autofree char *s = g_date_time_format(zt, "%H:%M");
                        if (s)
                            formatted = s;
                        g_date_time_unref(zt);
                    }
                    g_time_zone_unref(tz);
                }
                line(body, r, city, 24, wy + 13, w - 116, 13, FontWeight::Normal);
                auto ztLbl = label(body, formatted, 13, inkColor, FontWeight::SemiBold);
                ztLbl->setFontFamily("monospace");
                ztLbl->measure(r);
                ztLbl->setPosition(round(w - 24 - ztLbl->width()), round(wy + 13 - ztLbl->height() / 2));
                wy += 28.f;
            }
            y += worldCardH + 8.f;
        }

        if (host.config.managed) {
            action(body, {12, y, w - 24, 34}, {Action::OpenSidebar, 0, Audio::Output, 0, "calendar"});
            line(body, r, "打开日历侧栏", 22, y + 17, w - 64, 13, FontWeight::SemiBold);
            glyph(body, r, "chevron-right", w - 28, y + 17, 16, secondary);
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
        headerLayer = bodyContents = nullptr;
        mainRect = subRect = {};
        root.setSize(width(), height());
        look = host.hostLook.value_or(Look{});
        if (!host.hostLook) {
            look.light = host.light;
            if (look.light) {
                look.wash = lazer::accent;
                look.halo = rgba(std::lerp(lazer::accent.r, 1.f, .95f), std::lerp(lazer::accent.g, 1.f, .95f),
                                 std::lerp(lazer::accent.b, 1.f, .95f), 1.f);
            }
            if (!host.config.flashGlow)
                look.halo = look.tickHalo = transparent;
            accent = lazer::accent;
            selectedFill = lazer::selectedFill;
            paper = host.light ? barLight : card;
            inkColor = host.light ? railInk : ink;
            secondary = host.light ? hex("#625D70") : muted;
        } else {
            accent = look.accent;
            selectedFill = look.selectedFill;
            paper = look.surface;
            inkColor = look.ink;
            secondary = look.muted;
        }
        reduce = look.reduce;
        mediaSpectrum.reset();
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
        case Control::Brightness:
            brightnessPanel(r);
            break;
        case Control::Battery:
            batteryPanel(r);
            break;
        case Control::Network:
            networkPanel(r);
            break;
        case Control::Bluetooth:
            bluetoothPanel(r);
            break;
        case Control::Context:
            contextPanel(r);
            break;
        case Control::Hint:
            hintPanel(r);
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
            if (sub) {
                next.push_back(subRect.input());
                // 4px corridor bridge between primary menu and submenu so pointer traversal
                // never drops off the wl_surface and triggers a spurious Leave (submenu-motion.md).
                float bx = submenuLeft ? (subRect.x + subRect.w) : (mainRect.x + mainRect.w);
                float bw = submenuLeft ? max(0.f, mainRect.x - bx) : max(0.f, subRect.x - bx);
                float by = min(mainRect.y, subRect.y);
                float bh = max(mainRect.y + mainRect.h, subRect.y + subRect.h) - by;
                if (bw > 0.f && bh > 0.f)
                    next.push_back(Rect{bx, by, bw, bh}.input());
            }
            if (next != input) {
                input = next;
                setInputRegion(input);
            }
        }
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
        const float revDur = max(1.f, settingsSlide * fabsf(reveal.to - reveal.from));
        moving = closing ? reveal.advance(revDur, reduce, Ease::InQuad)
                         : reveal.advance(revDur, reduce, Ease::OutQuint);
        for (auto &s : scroll) {
            if (s.to != s.current)
                dirty = true;
            moving |= s.advance(scrollMs, reduce);
        }
        moving |= collapsing ? slide.advanceInOut(slowMs, reduce) : slide.advance(travel, reduce);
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
        if (owner.type == Control::Music && host.spectrum) {
            auto &sp = *host.spectrum;
            const bool has = host.mediaView().has;
            const bool enabled = !reduce && host.config.showAudioSpectrum && has;
            if (sp.beatSerial() != mediaSpectrumBeat) {
                mediaSpectrumBeat = sp.beatSerial();
                if (enabled)
                    mediaSpectrum.triggerWave(micros(), clamp(float(sp.waveDurationMs()), 240.f, 1200.f));
            }
            if (mediaSpectrum.mounted()) {
                const bool glowEnabled = host.hostLook ? host.hostLook->halo.a > 0.f : host.config.flashGlow;
                SpectrumParams params;
                params.visible = enabled;
                params.barColor = look.light ? withAlpha(look.accent, .58f) : look.accent;
                params.waveColor = look.tick;
                params.waveStrength = look.light ? 1.f : .55f;
                params.glowColor = spectrumGlowFor(look.accent, transparent, look.light, glowEnabled);
                params.edgeAlpha = look.light ? 1.f : .7f;
                const bool needs = mediaSpectrum.update(sp, params);
                moving |= needs || (enabled && (!sp.idle() || sp.pulse() > .001f));
            }
        }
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
                    h.pulse.mount(*h.overlay, look, h.radius);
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
        if (handoff) {
            moving |= handoffT.advance(page, reduce, Ease::OutCubic);
            const float p = handoffT.current;
            const float cx = lerp(fromX, mainRect.x, p);
            const float cw = lerp(fromW, mainRect.w, p);
            const float ch = lerp(fromH, mainRect.h, p);
            const float cy = bottom() ? height() - ch : mainRect.y;
            place(*face, round(cx), round(cy + dy), round(cw), round(ch));
            if (p >= 1.f)
                handoff = false;
        } else {
            place(*face, mainRect.x, mainRect.y + dy, mainRect.w, mainRect.h);
        }
        if (sub) {
            float scale = .7f + .3f * slide.current;
            sub->setScale(scale);
            sub->setTransformOrigin(submenuLeft ? subRect.w : 0, 0);
            sub->setPosition(subRect.x + (submenuLeft ? 1 : -1) * (1 - slide.current) * subRect.w, subRect.y + dy);
        }
        // Two-layer staggered reveal (TwoLayerPopup.qml + BarPopupIdentity.qml):
        // Header rail leads immediately; body content emerges from behind the
        // rail with a delayed slide + opacity fade on open, and retracts cleanly
        // together on close (no double delay on exit).
        const float revP = reveal.current;
        if (headerLayer) {
            const float hp = (reduce || closing) ? revP : unit(revP / 0.45f);
            headerLayer->setOpacity(hp);
        }
        if (bodyContents) {
            constexpr float delayFrac = 0.22f;
            const float cp = (reduce || closing) ? revP : unit((revP - delayFrac) / (1.f - delayFrac));
            const float slideOffset = reduce ? 0.f : (1.f - cp) * 18.f * (bottom() ? 1.f : -1.f);
            bodyContents->setOpacity(cp);
            bodyContents->setPosition(0.f, round(-scroll[0].current + slideOffset));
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
        if (a.type == Action::BrightnessSet) {
            int pct = clamp<int>(lround(unit((px - h.rect.x) / h.rect.w) * 100), 1, 100);
            host.setBrightnessPercent(pct);
            return;
        }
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
        case Action::TrayMenu:
            trace("tray_menu", "key=%s", a.key.c_str());
            host.click({Control::Item, a.key}, anchor, BTN_RIGHT);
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
            if (a.type == Action::Today)
                selectedDate.clear();
            refresh();
            break;
        case Action::SelectDay:
            if (!a.key.empty()) {
                selectedDate = a.key;
                refresh();
            }
            break;
        case Action::ToggleEvent:
            if (host.config.managed && !a.key.empty())
                sendHost("calendar-toggle:" + encodeToken(a.key));
            break;
        case Action::WeatherRefresh:
            if (host.config.managed)
                sendHost("weather-refresh");
            break;
        case Action::Volume:
        case Action::BrightnessSet:
            break;
        case Action::LidToggle:
            if (host.config.managed)
                sendHost("lid-toggle");
            else if (host.standalone)
                host.standalone->toggleLid();
            break;
        case Action::WifiToggle:
            if (host.config.managed)
                sendHost("wifi-toggle");
            else if (host.standalone)
                host.standalone->toggleWifi();
            break;
        case Action::WifiScan:
            if (host.config.managed)
                sendHost("wifi-scan");
            else if (host.standalone)
                host.standalone->scanWifi();
            break;
        case Action::WifiConnect:
            if (host.config.managed && !a.key.empty())
                sendHost("wifi-connect:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->connectWifi(a.key);
            break;
        case Action::WifiDisconnect:
            if (host.config.managed && !a.key.empty())
                sendHost("wifi-disconnect:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->disconnectWifi(a.key);
            break;
        case Action::BtToggle:
            if (host.config.managed)
                sendHost("bt-toggle");
            else if (host.standalone)
                host.standalone->toggleBluetooth();
            break;
        case Action::BtScan:
            if (host.config.managed)
                sendHost("bt-scan");
            else if (host.standalone)
                host.standalone->scanBluetooth();
            break;
        case Action::BtDevice:
            if (host.config.managed && !a.key.empty())
                sendHost("bt-device:" + encodeToken(a.key));
            else if (host.standalone && !a.key.empty())
                host.standalone->toggleBluetoothDevice(a.key);
            break;
        case Action::OpenSidebar:
            if (host.config.managed && !a.key.empty()) {
                host.dismiss();
                sendHost("sidebar:" + a.key);
            }
            break;
        case Action::ContextAction:
            if (host.config.managed && !a.key.empty()) {
                host.dismiss();
                const string line = "bar-context:" + a.key + ":" + to_string(a.id) + ":" + to_string(a.device);
                const bool move = a.key == "move-left" || a.key == "move-right" || a.key == "move-section";
                if (move && host.configLease && host.configLease->ready() &&
                    layoutActionPossible(a.id, int(a.device), a.key)) {
                    const int section = a.id, index = int(a.device);
                    const string action = a.key;
                    if (host.configLease->request(
                            ConfigLease::Domain::Layout,
                            [section, index, action] {
                                const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
                                    applyLayoutAction(doc, section, index, action);
                                });
                                if (written.ok)
                                    trace("config_write", "domain=layout ok=1 created=%d backup=%d action=%s",
                                          written.created ? 1 : 0, written.backup.empty() ? 0 : 1, action.c_str());
                                else
                                    trace("config_write_failed", "domain=layout error=%s", written.error.c_str());
                                return written.ok;
                            },
                            [line] { sendHost(line); }))
                        break;
                }
                sendHost(line);
            } else if (!host.config.managed && !a.key.empty()) {
                host.dismiss();
                if (a.key == "shell-settings") {
                    if (host.onOpenPreferences)
                        host.onOpenPreferences();
                    break;
                }
                const bool move = a.key == "move-left" || a.key == "move-right" || a.key == "move-section";
                if (move && layoutActionPossible(a.id, int(a.device), a.key)) {
                    const int section = a.id, index = int(a.device);
                    const string action = a.key;
                    const auto written = ConfigStore::update("layout", [&](nlohmann::ordered_json &doc) {
                        applyLayoutAction(doc, section, index, action);
                    });
                    if (written.ok) {
                        trace("config_write", "domain=layout ok=1 created=%d backup=%d action=%s via=standalone",
                              written.created ? 1 : 0, written.backup.empty() ? 0 : 1, action.c_str());
                        if (host.onStandaloneConfigChanged)
                            host.onStandaloneConfigChanged();
                    } else {
                        trace("config_write_failed", "domain=layout error=%s action=%s via=standalone",
                              written.error.c_str(), action.c_str());
                    }
                }
            }
            break;
        case Action::FocusWindow:
            if (host.onFocusWindow && !a.key.empty()) {
                try {
                    host.onFocusWindow(stoull(a.key));
                } catch (...) {
                }
            }
            break;
        }
    }
    void step(Action a, int direction) {
        if (a.type == Action::BrightnessSet) {
            const auto &b = host.devices.brightness;
            int cur = b.known && b.percent >= 0 ? b.percent : host.status.brightness;
            if (cur >= 0)
                host.setBrightnessPercent(clamp(cur + direction * b.step, 1, 100));
            return;
        }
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
            selectedDate.clear();
            clockDue = 0;
            hoveredParent = -1;
            submenuDue = 0;
            mediaSpectrum.clearWave();
            mediaSpectrumBeat = 0;
            if (host.tray && (owner.type == Control::Item || c.type == Control::Item))
                host.tray->openMenu(c.type == Control::Item ? c.key : "");
            const bool seamSwitch = face && !closing && owner.type != Control::None && owner != c && !reduce;
            if (seamSwitch) {
                fromX = handoff ? face->x() : mainRect.x;
                fromW = handoff ? face->width() : mainRect.w;
                fromH = handoff ? face->height() : mainRect.h;
                handoffDir = (x + host.config.margin >= anchor) ? 1.f : -1.f;
                handoff = true;
                handoffT.jump(0);
                handoffT.target(1);
            } else {
                handoff = false;
                reveal.jump(0);
                reveal.target(1);
            }
            owner = std::move(c);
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
    long long due() const {
        long long next = submenuDue;
        if (!closing && owner.type == Control::Calendar && clockDue && (!next || clockDue < next))
            next = clockDue;
        return next;
    }
    void tick() {
        if (submenuDue && micros() >= submenuDue) {
            submenuDue = 0;
            if (collapsing || hoveredParent != (path.empty() ? -1 : path.back()))
                branch(hoveredParent, 0);
        }
        if (!closing && owner.type == Control::Calendar && clockDue && micros() >= clockDue) {
            gint64 sec = g_get_real_time() / G_USEC_PER_SEC;
            clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
            if (sec != lastClockSec)
                refresh();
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
            else if ((h.action.type == Action::Volume || h.action.type == Action::BrightnessSet) &&
                     (e.sym == XKB_KEY_plus || e.sym == XKB_KEY_minus))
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
            if (e.button == BTN_RIGHT) {
                if (e.pressed && h && (h->action.type == Action::TrayIcon || h->action.type == Action::TrayMenu))
                    invoke({Action::TrayMenu, 0, Audio::Output, 0, h->action.key}, h->column);
                return;
            }
            if (e.button != BTN_LEFT)
                return;
            if (e.pressed) {
                if (!pinned && owner.type != Control::Hint)
                    setPin(true);
                if (h) {
                    pressed = h->action;
                    if (h->action.type == Action::Volume || h->action.type == Action::Seek ||
                        h->action.type == Action::BrightnessSet) {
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
            if (h && (h->action.type == Action::Volume || h->action.type == Action::BrightnessSet))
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

// OsuMusicOverlay.qml: a fixed 340x130 floating now-playing card. The bar's
// media capsule toggles it; the playlist control opens the full music panel.
class MusicOverlay final : public Surface {
    Controls &host;
    zwlr_layer_surface_v1 *role = nullptr;
    wl_output *output = nullptr;
    Node root;
    Node *card = nullptr;
    Box *progressFill = nullptr;
    struct Button {
        int kind = 0; // 0 shuffle, 1 previous, 2 play/pause, 3 next, 4 playlist
        Rect rect{};
        Node *node = nullptr;
        Box *bg = nullptr;
        Box *flash = nullptr;
        Image *icon = nullptr;
        bool enabled = true, active = false;
        bool seenFill = false, seenBorder = false, seenTint = false;
        Color seenFillColor{}, seenBorderColor{}, seenTintColor{};
        float seenBorderW = -1.f;
    };
    vector<Button> buttons;
    Look look;
    bool interactive = false, closing = false, finished = false;
    bool reduce = reducedMotion(), dirty = true, moving = false, keyboardMode = false;
    Tween reveal;
    int focusIndex = 0, hovered = -1, pressed = -1, flashIndex = -1;
    long long flashStart = 0;
    float px = -1, py = -1, anchorX = 0;

    Color gold() const { return look.light ? hex("#8A7000") : hex("#FFD000"); }
    bool bottom() const { return host.config.bottom; }
    float progress() const {
        auto p = host.player();
        return p && p->length > 0 ? clamp(float(p->position) / float(p->length), 0.f, 1.f) : 0.f;
    }
    struct State {
        bool has = false, playing = false, canPrev = false, canPlay = false, canNext = false;
        string title, artist;
    };
    State state() const {
        const auto view = host.mediaView();
        State s;
        s.has = view.has;
        s.playing = view.playing;
        s.title = view.title;
        s.artist = view.artist;
        s.canPrev = view.canPrev;
        s.canPlay = view.canToggle;
        s.canNext = view.canNext;
        return s;
    }
    void setKeyboard(bool active) {
        if (!role || !m_surface)
            return;
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            role, active ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                         : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        wl_surface_commit(m_surface);
    }
    void setCardInput(bool active) {
        if (!m_surface)
            return;
        if (active)
            setInputRegion({{0, 0, 340, 130}});
        else
            setInputRegion({});
    }
    int hit(float x, float y) const {
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].rect.contains(x, y))
                return i;
        return -1;
    }
    int firstEnabled() const {
        for (int i = 0; i < int(buttons.size()); ++i)
            if (buttons[i].enabled)
                return i;
        return 0;
    }
    void activate(int i) {
        if (i < 0 || i >= int(buttons.size()) || !buttons[i].enabled || closing || !interactive)
            return;
        flashIndex = i;
        flashStart = micros();
        switch (buttons[i].kind) {
        case 0:
            host.musicShuffle = !host.musicShuffle;
            trace("music_overlay_action", "action=shuffle active=%d", host.musicShuffle ? 1 : 0);
            refresh();
            break;
        case 1:
            host.media->previous();
            trace("music_overlay_action", "action=previous");
            break;
        case 2:
            host.media->playPause();
            trace("music_overlay_action", "action=playpause");
            break;
        case 3:
            host.media->next();
            trace("music_overlay_action", "action=next");
            break;
        case 4:
            trace("music_overlay_action", "action=playlist");
            host.closeMusicOverlay();
            host.openMusicPanel(output, anchorX);
            return;
        }
        requestUpdate();
    }
    void rebuild(Renderer &r) {
        dirty = false;
        if (card)
            root.removeChild(card);
        card = nullptr;
        progressFill = nullptr;
        buttons.clear();
        root.setSize(340, 130);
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
        auto s = state();
        card = child<Node>(root);
        place(*card, 0, 0, 340, 130);
        place(*box(*card, hex("#191A20F0"), 4), 0, 0, 340, 130);
        place(*box(*card, look.accent, 0), 0, 0, 92, 126);
        alignText(r, *label(*card, "osu!", 22, hex("#FFFFFF"), FontWeight::Bold), 46, 63, true);
        const string titleText = s.has && !s.title.empty() ? s.title : "暂无播放内容";
        auto title = label(*card, titleText, 16, hex("#FFFFFF"), FontWeight::Bold);
        title->setMaxWidth(220);
        title->setEllipsize(TextEllipsize::End);
        title->measure(r);
        title->setPosition(106, 13);
        auto artist = label(*card, s.has ? s.artist : "", 12, withAlpha(look.muted, .72f));
        artist->setMaxWidth(220);
        artist->setEllipsize(TextEllipsize::End);
        artist->measure(r);
        artist->setPosition(106, 13 + title->height() + 2);
        place(*box(*card, hex("#00000055"), 0), 0, 126, 340, 4);
        progressFill = box(*card, gold(), 0);
        place(*progressFill, 0, 126, 340 * progress(), 4);
        constexpr float centers[] = {127.f, 169.f, 216.f, 263.f, 305.f};
        constexpr float sizes[] = {30.f, 30.f, 40.f, 30.f, 30.f};
        const bool enabled[] = {true, s.canPrev, s.canPlay, s.canNext, true};
        const char *icons[] = {"shuffle.svg", "previous.svg", s.playing ? "pause.svg" : "play.svg", "next.svg",
                               "playlist.svg"};
        for (int i = 0; i < 5; ++i) {
            Button b;
            b.kind = i;
            b.enabled = enabled[i];
            b.active = i == 0 && host.musicShuffle;
            const float w = sizes[i], h = sizes[i];
            b.rect = {centers[i] - w / 2, 73, w, h};
            b.node = child<Node>(*card);
            place(*b.node, b.rect.x, b.rect.y, w, h);
            b.bg = box(*b.node, transparent, w / 2);
            place(*b.bg, 0, 0, w, h);
            const float iconSize = i == 2 ? 20.f : 18.f;
            b.icon = svg(*b.node, r, icons[i], iconSize, b.active ? gold() : hex("#FFFFFF"));
            b.icon->setPosition(round((w - iconSize) / 2), round((h - iconSize) / 2));
            b.flash = box(*b.node, hex("#FFFFFF"), w / 2);
            place(*b.flash, 0, 0, w, h);
            b.flash->setVisible(false);
            b.node->setOpacity(b.enabled ? 1.f : .45f);
            buttons.push_back(std::move(b));
        }
    }
    void syncVisuals() {
        for (size_t i = 0; i < buttons.size(); ++i) {
            auto &b = buttons[i];
            const bool focused = keyboardMode && int(i) == focusIndex && !closing;
            const bool hoverNow = interactive && !closing && int(i) == hovered && b.enabled;
            const Color fill = hoverNow ? hex("#FFFFFF16") : transparent;
            const float bw = b.kind == 2 ? 2.f : (focused ? 1.f : 0.f);
            const Color bc = b.active ? gold() : hex("#FFFFFF");
            if (!b.seenFill || !(b.seenFillColor == fill)) {
                b.seenFill = true;
                b.seenFillColor = fill;
                b.bg->setFill(fill);
            }
            if (!b.seenBorder || b.seenBorderW != bw || !(b.seenBorderColor == bc)) {
                b.seenBorder = true;
                b.seenBorderW = bw;
                b.seenBorderColor = bc;
                if (bw <= 0.f)
                    b.bg->clearBorder();
                else
                    b.bg->setBorder(bc, bw);
            }
            const Color tint = b.active ? gold() : hex("#FFFFFF");
            if (!b.seenTint || !(b.seenTintColor == tint)) {
                b.seenTint = true;
                b.seenTintColor = tint;
                b.icon->setForegroundTint(fixedColorSpec(tint));
            }
        }
    }
    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        if (dirty)
            rebuild(renderTarget().renderer());
        moving = reveal.advance(closing ? fast : medium, reduce);
        if (!card)
            return;
        card->setOpacity(reveal.current);
        card->setPosition(0, reduce ? 0.f : -4.f * (1.f - reveal.current));
        if (progressFill) {
            const float value = progress();
            place(*progressFill, 0, 126, 340 * value, 4);
            progressFill->setVisible(value > 0.f);
        }
        syncVisuals();
        for (auto &b : buttons)
            if (b.flash && b.flash->visible())
                b.flash->setVisible(false);
        if (flashIndex >= 0 && flashStart && flashIndex < int(buttons.size())) {
            const float t = unit(elapsed(flashStart) / (reduce ? 100.f : 160.f));
            if (t >= 1.f) {
                flashStart = 0;
                flashIndex = -1;
            } else {
                auto &b = buttons[flashIndex];
                place(*b.flash, 0, 0, b.rect.w, b.rect.h);
                b.flash->setVisible(true);
                b.flash->setOpacity(.6f * (1.f - t));
                moving = true;
            }
        } else if (flashStart) {
            const float t = unit(elapsed(flashStart) / (reduce ? 100.f : 160.f));
            if (t >= 1.f) {
                flashStart = 0;
                flashIndex = -1;
            } else {
                moving = true;
            }
        }
        if (closing && reveal.current <= 0.f && !moving)
            finished = true;
        requestRedraw();
    }
    void onFrameCallbackDone() override {
        if (moving)
            requestUpdate();
    }

  public:
    wl_output *targetOutput() const { return output; }
    bool isClosing() const { return closing; }
    bool isFinished() const { return finished; }
    MusicOverlay(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target = nullptr)
        : Surface(w), host(c), output(target) {
        setRenderContext(&context);
        setSceneRoot(&root);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { prepare(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            trace("music_overlay_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
            refresh();
        });
        setScaleChangedCallback([this](float) { refresh(); });
    }
    ~MusicOverlay() override {
        setSceneRoot(nullptr);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (role)
            zwlr_layer_surface_v1_destroy(role);
    }
    bool initialize() override {
        if (!createWlSurface())
            return false;
        role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                     ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-music-overlay");
        if (!role)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(s, serial);
                static_cast<MusicOverlay *>(p)->onConfigure(w, h);
            },
            [](void *p, zwlr_layer_surface_v1 *) { static_cast<MusicOverlay *>(p)->finished = true; }};
        zwlr_layer_surface_v1_add_listener(role, &listener, this);
        zwlr_layer_surface_v1_set_size(role, 340, 130);
        zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                                                   (bottom() ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                                             : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP));
        zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
        const int edge = host.config.margin + host.config.height + 4;
        const int right = host.config.margin + 12;
        zwlr_layer_surface_v1_set_margin(role, bottom() ? 0 : edge, right, bottom() ? edge : 0, 0);
        zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        setInputRegion({});
        setRunning(true);
        wl_surface_commit(m_surface);
        return true;
    }
    void show(float anchor) {
        if (!role)
            return;
        anchorX = anchor;
        interactive = true;
        closing = finished = false;
        reveal.jump(0);
        reveal.target(1);
        keyboardMode = false;
        hovered = pressed = -1;
        flashIndex = -1;
        flashStart = 0;
        dirty = true;
        setKeyboard(true);
        setCardInput(true);
        wl_surface_commit(m_surface);
        focusIndex = firstEnabled();
        const auto s = state();
        trace("music_overlay_open", "bottom=%d can_prev=%d can_play=%d can_next=%d", bottom() ? 1 : 0,
              s.canPrev ? 1 : 0, s.canPlay ? 1 : 0, s.canNext ? 1 : 0);
        requestUpdate();
    }
    void hide() {
        if (closing)
            return;
        closing = true;
        interactive = false;
        setKeyboard(false);
        setCardInput(false);
        wl_surface_commit(m_surface);
        hovered = pressed = -1;
        reveal.target(0);
        trace("music_overlay_close");
        requestUpdate();
    }
    void refresh() {
        dirty = true;
        requestUpdate();
    }
    void tick() {}
    void keyboard(const KeyboardEvent &e) {
        if (!interactive || closing || finished || !e.pressed || e.repeat || buttons.empty())
            return;
        if (e.sym == XKB_KEY_Escape) {
            host.closeMusicOverlay();
            return;
        }
        keyboardMode = true;
        if (e.sym == XKB_KEY_Tab || e.sym == XKB_KEY_Right || e.sym == XKB_KEY_Left) {
            const int dir = e.sym == XKB_KEY_Left ? -1 : 1;
            int i = focusIndex + dir;
            while (i >= 0 && i < int(buttons.size()) && !buttons[i].enabled)
                i += dir;
            if (i >= 0 && i < int(buttons.size())) {
                focusIndex = i;
                trace("music_overlay_focus", "index=%d", focusIndex);
            }
            requestUpdate();
            return;
        }
        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter || e.sym == XKB_KEY_space)
            activate(focusIndex);
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        if (closing || finished)
            return;
        px = float(e.sx);
        py = float(e.sy);
        keyboardMode = false;
        if (e.type == P::Leave) {
            px = py = -1;
            hovered = pressed = -1;
            requestUpdate();
            return;
        }
        const int h = hit(px, py);
        hovered = h >= 0 && buttons[h].enabled ? h : -1;
        if (e.type == P::Button && e.button == BTN_LEFT) {
            if (e.pressed) {
                pressed = interactive ? hovered : -1;
            } else {
                if (interactive && pressed >= 0 && pressed == h && buttons[pressed].enabled)
                    activate(pressed);
                pressed = -1;
            }
        }
        requestUpdate();
    }
};

Controls::Controls(WaylandConnection &w, RenderContext &r, const BarSettings &settings, AppIndex &apps)
    : wayland(w), context(r), config(settings), index(apps) {
    notices = make_unique<Notices>(config.notifications);
    if (config.managed) {
        notices->onHostIntent = [](string line) { sendHost(line); };
    }
    media = make_unique<Media>();
    syncSources();
    syncSpectrum();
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
    if (config.managed)
        standalone.reset();
    else if (!standalone)
        standalone = make_unique<Devices>(config.brightnessStep);
    syncLyrics();
}
void Controls::syncLyrics() {
    const bool want = !config.managed && config.contains("media");
    if (!want) {
        if (lyrics)
            lyrics.reset();
        return;
    }
    if (!lyrics) {
        lyrics = make_unique<Lyrics>();
        lyrics->start(micros() / 1000);
    }
}
Controls::~Controls() {
    lyrics.reset();
    overlay.reset();
    flyout.reset();
    toasts.reset();
}
const Media::Player *Controls::player() const {
    auto it = ranges::find(media->players, media->selected, &Media::Player::key);
    return it == media->players.end() ? nullptr : &*it;
}
Controls::MediaView Controls::mediaView() const {
    MediaView view;
    const Media::Player *p = player();
    const auto &rm = remoteMedia;
    const bool remote = rm.known && rm.present;
    auto localCaps = [&] {
        if (!p)
            return;
        view.canPrev = p->canPrev;
        view.canNext = p->canNext;
        view.canToggle = p->playing ? p->canPause : p->canPlay;
        view.canSeek = p->canSeek;
    };
    if (remote) {
        // Managed Quick snapshot: it already owns metadata, cover fallback and
        // the merged lyric window; local MPRIS still drives transport/progress.
        view.has = true;
        view.hasPlayer = p != nullptr;
        view.playing = rm.playing;
        view.title = rm.title;
        view.artist = rm.artist;
        view.album = rm.album;
        view.art = rm.art;
        view.identity = rm.identity.empty() && p ? p->identity : rm.identity;
        view.lyric = rm.lyric;
        view.nextLyric = rm.nextLyric;
        view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
        if (p)
            localCaps();
        else if (rm.capsKnown) {
            view.canPrev = rm.canPrev;
            view.canToggle = rm.canToggle;
            view.canNext = rm.canNext;
        }
        return view;
    }
    const bool lyricActive = lyrics && lyrics->active();
    if (p) {
        view.has = true;
        view.hasPlayer = true;
        view.playing = p->playing;
        view.title = p->title;
        view.artist = p->artist;
        view.album = p->album;
        view.art = p->art;
        view.identity = p->identity;
        localCaps();
        if (lyricActive && lyrics->bound(lyricsPlayback(p))) {
            view.lyric = lyrics->displayLyric();
            view.nextLyric = lyrics->displayNextLyric();
            view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
            if (view.title.empty())
                view.title = lyrics->title();
            if (view.artist.empty())
                view.artist = lyrics->artist();
        }
        return view;
    }
    if (lyricActive) {
        // Web-only lyric session (browser NetEase / YesPlayMusic without an
        // active MPRIS player): read-only metadata and lyrics.
        view.has = true;
        view.playing = lyrics->playing();
        view.title = lyrics->title();
        view.artist = lyrics->artist();
        view.identity = "netease-web";
        view.lyric = lyrics->displayLyric();
        view.nextLyric = lyrics->displayNextLyric();
        view.hasLyric = !view.lyric.empty() || !view.nextLyric.empty();
    }
    return view;
}
void Controls::command(string_view cmd, wl_output *output) {
    if (cmd == "notifications")
        click({Control::Center}, 100000, BTN_LEFT, output);
    else if (cmd == "dnd")
        notices->setDnd(!notices->dnd);
    else if (cmd == "media")
        openMusicPanel(output);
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
    if (overlay)
        closeMusicOverlay(false);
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
void Controls::showMusicOverlay(wl_output *output, float anchorX) {
    musicAnchor = anchorX;
    if (overlay && !overlay->isClosing() && overlay->targetOutput() == output)
        return;
    overlay.reset();
    overlay = make_unique<MusicOverlay>(*this, wayland, context, output);
    if (!overlay->initialize()) {
        trace("popup_unavailable");
        overlay.reset();
        return;
    }
    overlay->show(anchorX);
}
void Controls::closeMusicOverlay(bool immediate) {
    if (!overlay)
        return;
    if (immediate) {
        overlay.reset();
        trace("music_overlay_unmapped", "");
        return;
    }
    overlay->hide();
}
void Controls::openMusicPanel(wl_output *output, float anchorX) {
    deadline = 0;
    if (overlay)
        closeMusicOverlay(false);
    show({Control::Music}, anchorX, true, output);
}
bool Controls::updateDevices(string_view body) {
    if (standalone)
        return false;
    if (!devices.parse(body))
        return false;
    if (flyout && !flyout->closing) {
        auto t = flyout->owner.type;
        if (t == Control::Brightness || t == Control::Battery || t == Control::Network || t == Control::Bluetooth)
            flyout->refresh();
    }
    return true;
}
bool Controls::updateWindowHint(string_view body, wl_output *output, float centerX) {
    WindowHintState next;
    if (!next.parse(body))
        return false;
    hint = std::move(next);
    if (!hint.held) {
        if (flyout && flyout->owner.type == Control::Hint)
            dismiss(false);
        trace("window_hint", "held=0");
        return true;
    }
    if (suppressed)
        return true;
    deadline = 0;
    if (flyout && !flyout->closing && flyout->owner.type == Control::Hint &&
        (!output || flyout->targetOutput() == output)) {
        flyout->refresh();
    } else {
        show({Control::Hint}, centerX, false, output);
    }
    trace("window_hint", "held=1 ws=%d windows=%zu", hint.workspaceIndex, hint.windows.size());
    return true;
}
bool Controls::updateNotices(string_view body, string &outPosition) {
    if (!notices->applyRemoteSnapshot(body, outPosition))
        return false;
    remoteNotices = true;
    remoteDnd = notices->dnd;
    remoteUnread = ranges::any_of(notices->history, &Notices::Entry::unread);
    return true;
}
bool Controls::updateCalendar(string_view body) {
    if (!calendar.parse(body))
        return false;
    refresh(Control::Calendar);
    return true;
}
bool Controls::updateMedia(string_view body) {
    auto data = nlohmann::json::parse(body, nullptr, false);
    if (!data.is_object())
        return false;
    auto present = data.find("present");
    if (present == data.end() || !present->is_boolean())
        return false;
    auto textOf = [&](const char *key, size_t limit = 4096) {
        auto it = data.find(key);
        if (it == data.end() || !it->is_string())
            return std::string{};
        auto value = it->get<std::string>();
        if (value.size() > limit)
            value.resize(limit);
        return value;
    };
    RemoteMedia next;
    next.known = true;
    next.present = present->get<bool>();
    if (next.present) {
        auto playing = data.find("playing");
        next.playing = playing != data.end() && playing->is_boolean() && playing->get<bool>();
        auto flag = [&](const char *key, bool &out) {
            auto it = data.find(key);
            if (it == data.end() || !it->is_boolean())
                return false;
            out = it->get<bool>();
            return true;
        };
        const bool anyPrev = flag("canGoPrevious", next.canPrev);
        const bool anyToggle = flag("canTogglePlayback", next.canToggle);
        const bool anyNext = flag("canGoNext", next.canNext);
        next.capsKnown = anyPrev || anyToggle || anyNext;
        next.title = textOf("title");
        next.artist = textOf("artist");
        next.album = textOf("album");
        auto art = textOf("artPath");
        if (!art.empty() && art.front() == '/' &&
            ranges::none_of(art, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
            next.art = std::move(art);
        next.lyric = textOf("lyricLine");
        next.nextLyric = textOf("nextLyricLine");
        next.identity = textOf("sourceIdentity", 512);
    }
    remoteMedia = std::move(next);
    trace("media_remote", "present=%d playing=%d lyric=%d next=%d art=%d", remoteMedia.present,
          remoteMedia.playing, !remoteMedia.lyric.empty(), !remoteMedia.nextLyric.empty(), !remoteMedia.art.empty());
    refresh(Control::Music);
    return true;
}
void Controls::resetToasts() { toasts.reset(); }
void Controls::setBrightnessPercent(int pct) {
    pct = clamp(pct, 1, 100);
    if (devices.brightness.known)
        devices.brightness.percent = pct;
    else
        status.brightness = pct;
    if (config.managed) {
        sendHost("brightness-set:" + to_string(pct));
        trace("brightness_request", "percent=%d", pct);
    } else if (standalone) {
        standalone->setBrightness(pct);
        trace("brightness_request", "percent=%d backend=standalone", pct);
    }
    refresh(Control::Brightness);
}
void Controls::hover(Control c, float x, wl_output *output) {
    if (suppressed)
        return;
    if (flyout && !flyout->closing && flyout->owner.type == Control::Hint && hint.held)
        return;
    if (overlay) {
        musicAnchor = x;
        if (c.type == Control::Music)
            c = {};
    }
    if (c.type == Control::Settings || c.type == Control::Context || c.type == Control::Hint ||
        (config.managed && c.type == Control::Center))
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
        deadline = micros() + (flyout ? 15000 : 240000);
}
void Controls::inside(bool entered) {
    deadline = 0;
    if (!entered && flyout && !flyout->pinned && !flyout->closing && hovered.type == Control::None &&
        !(flyout->owner.type == Control::Hint && hint.held))
        deadline = micros() + 100000;
}
void Controls::click(Control c, float x, uint32_t button, wl_output *output) {
    deadline = 0;
    if (c.type == Control::Context) {
        show(c, x, true, output);
        return;
    }
    if (c.type == Control::Bluetooth) {
        if (config.managed) {
            if (button != BTN_LEFT && !(button == BTN_MIDDLE && (bluetoothState || devices.bluetooth.available)))
                return;
            dismiss();
            puts(button == BTN_LEFT ? "bluetooth" : "bt-toggle");
            fflush(stdout);
            trace("bluetooth_request", "toggle=%d", button == BTN_MIDDLE);
            return;
        }
        if (button == BTN_MIDDLE) {
            if (!devices.bluetooth.known || devices.bluetooth.available)
                if (standalone)
                    standalone->toggleBluetooth();
            return;
        }
    }
    if (c.type == Control::Battery && config.managed && button == BTN_LEFT) {
        dismiss();
        sendHost("sidebar:battery");
        return;
    }
    if (c.type == Control::Network && config.managed) {
        if (button == BTN_LEFT) {
            dismiss();
            sendHost("sidebar:network");
            return;
        }
        if (button == BTN_MIDDLE) {
            sendHost("wifi-toggle");
            return;
        }
    }
    if (config.managed && (c.type == Control::Settings || (c.type == Control::Center && !remoteNotices))) {
        dismiss();
        puts(c.type == Control::Settings ? "settings" : button == BTN_LEFT ? "notifications" : "dnd");
        fflush(stdout);
        return;
    }
    if (c.type == Control::Settings) {
        dismiss();
        if (onOpenPreferences)
            onOpenPreferences();
        return;
    }
    if (c.type == Control::Center && (button == BTN_MIDDLE || button == BTN_RIGHT)) {
        notices->setDnd(!notices->dnd);
        return;
    }
    if (c.type == Control::Music) {
        if (button == BTN_MIDDLE) {
            media->playPause();
            return;
        }
        if (button != BTN_LEFT)
            return;
        if (overlay && !overlay->isClosing() && (!output || overlay->targetOutput() == output)) {
            closeMusicOverlay();
            return;
        }
        dismiss(true);
        showMusicOverlay(output, x);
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
    } else if (c.type == Control::Brightness) {
        const auto &b = devices.brightness;
        int cur = b.known && b.percent >= 0 ? b.percent : status.brightness;
        if (cur >= 0)
            setBrightnessPercent(clamp(cur + direction * b.step, 1, 100));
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
        if (immediate && !flyoutDispatching)
            flyout.reset();
    }
    if (overlay)
        closeMusicOverlay(immediate);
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
    if (overlay && overlay->targetOutput() == output) {
        overlay.reset();
        trace("music_overlay_unmapped", "reason=output_removed");
    }
    if (toasts && toasts->targetOutput() == output)
        toasts.reset();
}
bool Controls::isOpenOn(wl_output *output) const {
    const bool barOpen = flyout && (!output || !flyout->targetOutput() || flyout->targetOutput() == output);
    const bool overlayOpen =
        overlay && (!output || !overlay->targetOutput() || overlay->targetOutput() == output);
    return barOpen || overlayOpen;
}
void Controls::pointer(const PointerEvent &e) {
    if (overlay && e.surface == overlay->wlSurface()) {
        overlay->pointer(e);
        return;
    }
    if (toasts && e.surface == toasts->wlSurface())
        toasts->pointer(e);
    if (flyout && e.surface == flyout->wlSurface()) {
        flyoutDispatching = true;
        flyout->pointer(e);
        flyoutDispatching = false;
    }
}
void Controls::keyboard(const KeyboardEvent &e) {
    if (overlay && !overlay->isClosing()) {
        overlay->keyboard(e);
        return;
    }
    if (flyout) {
        flyoutDispatching = true;
        flyout->keyboard(e);
        flyoutDispatching = false;
    }
}
void Controls::syncSpectrum() {
    const bool reduceNow = hostLook ? hostLook->reduce : reducedMotion();
    const bool want = config.contains("media") && config.showAudioSpectrum && !reduceNow;
    if (want && !spectrum)
        spectrum = make_unique<Spectrum>();
    if (spectrum)
        spectrum->setEnabled(want);
}
void Controls::refresh(Control::Type type) {
    syncSpectrum();
    if (flyout && !flyout->closing && (type == Control::None || type == flyout->owner.type))
        flyout->refresh();
    if (overlay && (type == Control::None || type == Control::Music))
        overlay->refresh();
}
void Controls::addPoll(vector<pollfd> &fds) {
    fds.push_back({notices->fd, POLLIN, 0});
    fds.push_back({media->fd, POLLIN, 0});
    if (lyrics && lyrics->fd() >= 0)
        fds.push_back({lyrics->fd(), POLLIN, 0});
    if (audio)
        fds.push_back({audio->fd, POLLIN, 0});
    if (tray)
        fds.push_back({tray->fd, POLLIN, 0});
    if (standalone)
        fds.push_back({standalone->fd, POLLIN, 0});
    if (spectrum)
        fds.push_back({spectrum->fd, POLLIN, 0});
}
void Controls::dispatch(const vector<pollfd> &fds) {
    for (auto &p : fds) {
        if (!(p.revents & POLLIN))
            continue;
        if (p.fd == notices->fd)
            notices->drain();
        if (p.fd == media->fd)
            media->drain();
        if (lyrics && lyrics->fd() >= 0 && p.fd == lyrics->fd())
            lyrics->drain(micros() / 1000);
        if (audio && p.fd == audio->fd)
            audio->drain();
        if (tray && p.fd == tray->fd)
            tray->drain();
        if (standalone && p.fd == standalone->fd) {
            standalone->drain();
            if (standalone->revision != deviceRevision) {
                deviceRevision = standalone->revision;
                devices = standalone->state;
                deviceChanged = true;
                trace("devices_state", "brightness=%d battery=%d network=%d bluetooth=%d",
                      devices.brightness.available, devices.battery.available, devices.network.wifiAvailable,
                      devices.bluetooth.available);
                refresh(Control::Brightness);
                refresh(Control::Battery);
                refresh(Control::Network);
                refresh(Control::Bluetooth);
            }
        }
        if (spectrum && p.fd == spectrum->fd && spectrum->drain()) {
            if (onVisualUpdate)
                onVisualUpdate();
            if (flyout && flyout->owner.type == Control::Music)
                flyout->requestUpdateOnly();
        }
    }
}
bool Controls::tick() {
    bool changed = false;
    syncSpectrum();
    if (lyrics)
        lyrics->update(lyricsPlayback(player()), micros() / 1000, config.preferTranslatedLyrics);
    if (deviceChanged) {
        deviceChanged = false;
        changed = true;
    }
    if (media->revision != mediaRevision) {
        mediaRevision = media->revision;
        auto p = player();
        string state = p ? p->key + (p->playing ? "1" : "0") + p->title + p->identity : "";
        if (state != displayedTrack) {
            displayedTrack = std::move(state);
            trace("media_state", "players=%zu playing=%d", media->players.size(), p && p->playing);
            changed = true;
        }
        if (onVisualUpdate)
            onVisualUpdate();
        refresh(Control::Music);
    }
    {
        const auto view = mediaView();
        const string signature = (view.has ? "1" : "0") + string(view.playing ? "1" : "0") + "|" + view.title +
                                 "|" + view.artist + "|" + view.album + "|" + view.art + "|" + view.identity + "|" +
                                 view.lyric + "|" + view.nextLyric + "|" +
                                 (view.hasLyric ? "1" : "0") + (view.hasPlayer ? "1" : "0") +
                                 (view.canPrev ? "1" : "0") + (view.canToggle ? "1" : "0") +
                                 (view.canNext ? "1" : "0") + (view.canSeek ? "1" : "0");
        if (signature != displayedMedia) {
            const bool wasPresent = !displayedMedia.empty();
            displayedMedia = signature;
            if (wasPresent || view.has) {
                changed = true;
                if (onVisualUpdate)
                    onVisualUpdate();
                refresh(Control::Music);
            }
        }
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
    if (overlay && overlay->isFinished()) {
        overlay.reset();
        trace("music_overlay_unmapped", "");
    }
    if (overlay)
        overlay->tick();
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
