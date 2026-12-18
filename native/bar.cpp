#include "bar.h"
#include "style.h"
#include "spectrum_view.h"
#include "core/ui_phase.h"
#include "render/core/texture_manager.h"
#include "ui/controls/glyph.h"
#include <linux/input-event-codes.h>
#include <unordered_map>
#include <functional>
#include <charconv>

using namespace std;
using namespace lazer;

namespace {
struct Target {
    enum Kind { None, Launcher, Workspace, Window, Popup } kind = None;
    uint64_t id = 0;
    Control control{};
    unsigned instance = 0;
    bool operator==(const Target &) const = default;
};
struct Hit {
    Target target;
    float x, width;
    Box *hover, *wash;
    Tween level;
};
struct Slot {
    string key;
    float width;
    unsigned instance;
    int section = -1;
    int index = -1;
};
struct SlotBounds {
    string key;
    int section, index;
    float x, width;
};
using Group = vector<Slot>;
float spanWidth(const Group &group) {
    float w = 0;
    for (auto &slot : group)
        w += slot.width + 6;
    return max(0.f, w - 6);
}
bool fit(Group &group, float budget, bool framed = false) {
    // Shrink elastic titles before dropping telemetry, preserve input controls last.
    for (auto name : {"active-window", "workspaces"}) {
        for (auto &slot : group)
            if (slot.key == name)
                slot.width = max(40.f, slot.width - max(0.f, spanWidth(group) - budget));
    }
    for (auto &slot : group)
        if (slot.key == "tray" && spanWidth(group) > budget)
            slot.width = 32;
    bool overflowed = false;
    auto dropTo = [&](float limit) {
        for (auto name : {"system-monitor", "brightness", "network", "battery", "bluetooth", "divider", "active-window",
                          "clock", "tray", "volume", "launcher", "workspaces"}) {
            while (spanWidth(group) > limit) {
                auto it = ranges::find(group, name, &Slot::key);
                if (it == group.end())
                    break;
                if (it->key != "divider")
                    overflowed = true;
                group.erase(it);
            }
        }
    };
    dropTo(budget);
    if (overflowed && budget > 30.f && spanWidth(group) > budget - 30.f)
        dropTo(max(0.f, budget - 30.f));
    if (!framed || group.size() <= 2) {
        while (!group.empty() && group.front().key == "divider")
            group.erase(group.begin());
        while (!group.empty() && group.back().key == "divider")
            group.pop_back();
    }
    return overflowed;
}
string percent(int value) { return value < 0 ? "—" : to_string(value) + "%"; }

// 4x4 supersampled opaque-black quarter-circle wedge matching ScreenCornerMask.js.
vector<uint8_t> rasterCornerWedge(float radius, float bleed, float scale, bool left, bool top, int &pxSize) {
    const float boxSize = radius + bleed;
    pxSize = max(1, int(ceil(boxSize * scale)));
    vector<uint8_t> rgba(size_t(pxSize) * size_t(pxSize) * 4, 0);
    const float cx = left ? boxSize : 0.f;
    const float cy = top ? boxSize : 0.f;
    const float r2 = radius * radius;
    const float invScale = 1.f / max(0.25f, scale);
    for (int py = 0; py < pxSize; ++py) {
        for (int px = 0; px < pxSize; ++px) {
            int hits = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const float ly = (float(py) + (float(sy) + 0.5f) * 0.25f) * invScale;
                const bool outY = top ? (ly < bleed) : (ly > radius);
                const float dy = ly - cy;
                const float dy2 = dy * dy;
                for (int sx = 0; sx < 4; ++sx) {
                    const float lx = (float(px) + (float(sx) + 0.5f) * 0.25f) * invScale;
                    const bool outX = left ? (lx < bleed) : (lx > radius);
                    if (outX || outY) {
                        ++hits;
                    } else {
                        const float dx = lx - cx;
                        if (dx * dx + dy2 > r2)
                            ++hits;
                    }
                }
            }
            const size_t idx = (size_t(py) * size_t(pxSize) + size_t(px)) * 4;
            rgba[idx + 3] = uint8_t((hits * 255 + 8) / 16);
        }
    }
    return rgba;
}
} // namespace

class BarScene {
    Bar &bar;
    BarHost &host;
    const BarSettings &config;
    AppIndex &index;
    Color text, sub, accentColor = accent, inactiveColor = inactive;
    Node *content = nullptr;
    Box *edgeHint = nullptr;
    Node *bezel = nullptr;
    struct WedgeCache {
        float radius = -1, scale = -1;
        bool bottom = false;
        int pxSize = 0;
        vector<uint8_t> leftRgba, rightRgba;
    } wedgeCache;
    float mid = 0;
    bool reduce = reducedMotion();
    Target pressed, flash;
    unsigned instance = 0;
    long long flashStart = 0, wheel = 0;
    float pointerX = -1;
    vector<Hit> hits;
    vector<SlotBounds> slotBounds;
    vector<const Niri::Workspace *> spaces;
    unordered_map<string, const App *> apps;
    vector<function<void(Renderer &)>> updates;
    Tween marker, activeX, activeWidth;
    Box *activeFill = nullptr;
    bool light = false, hadActive = false, lastSeconds = false;
    uint32_t lastThemeRevision = 0;
    int lastBrightness = -1;
    long long brightnessReadoutUntil = 0;
    Box *underline = nullptr;
    bool hadFocus = false;
    string clockTime, date;
    Status status;
    long long lastTime = -1;
    uint64_t revision = 0, activeWindow = 0;
    uint64_t indexed = 0;
    SpectrumView spectrumView;
    uint32_t spectrumBeat = 0;
    Box *progressTrack = nullptr, *progressBeatWash = nullptr, *progressFill = nullptr, *progressTick = nullptr;
    RectNode *progressGlow = nullptr;
    bool progressColorsSet = false, progressGlowSet = false;
    Color progressAccent{}, progressTrackColor{}, progressBeatColor{}, progressTickColor{}, progressGlowFill{};

    Target hit() const {
        for (auto &h : hits)
            if (pointerX >= h.x && pointerX < h.x + h.width)
                return h.target;
        return {};
    }
    void button(Target t, float x, float width) {
        // Two clocks have the same action but distinct anchors. Assign
        // occurrences before fitting so telemetry appearing cannot renumber them.
        t.instance = instance;
        if (t.kind == Target::Popup)
            t.control.instance = instance;
        auto hover = box(*content, text);
        auto wash = box(*content, text);
        for (auto b : {hover, wash})
            place(*b, x, mid - 18, width, 36);
        hits.push_back({t, x, width, hover, wash, {}});
    }

    const App *app(const Niri::Window &w) {
        auto it = apps.find(fold(w.appId));
        return it == apps.end() ? nullptr : it->second;
    }
    void icon(Renderer &r, const Niri::Window *win, float x, float size) {
        auto a = win ? app(*win) : nullptr;
        if (!a || a->icon.empty()) {
            svg(*content, r, win ? "window.svg" : "niri.svg", size, sub)->setPosition(x, mid - size / 2);
            return;
        }
        auto img = child<Image>(*content);
        place(*img, x, mid - size / 2, size, size);
        img->setSourceFile(r, a->icon);
        updates.emplace_back([img](Renderer &r) {
            if (img->loadState() == ImageLoadState::Failed && img->sourcePath() != iconRoot() + "/window.svg") {
                img->setForegroundTint(fixedColorSpec(muted));
                img->setSourceFile(r, iconRoot() + "/window.svg");
            }
        });
    }

    void glyph(Renderer &r, string name, float cx) {
        auto g = child<Glyph>(*content);
        g->setGlyph(name);
        g->setGlyphSize(21);
        g->setColor(text);
        g->measure(r);
        g->setPosition(round(cx - g->width() / 2), round(mid - g->height() / 2));
    }

    vector<const Niri::Window *> windows(uint64_t id) const {
        vector<const Niri::Window *> result;
        for (auto &win : niri.windows)
            if (win.workspace == id)
                result.push_back(&win);
        ranges::sort(result, [](auto a, auto b) { return tie(a->position, a->id) < tie(b->position, b->id); });
        return result;
    }
    float workspaceWidth() const {
        float w = 0;
        for (auto ws : spaces)
            w += 40 + windows(ws->id).size() * 25;
        return w + 8 * max(0, int(spaces.size()) - 1);
    }
    void drawSpaces(Renderer &r, float x, float width) {
        // Preserve the active workspace and its focused icon when a section is crowded.
        int count = min(int(spaces.size()), int((width + 8) / 48));
        if (!count)
            return;
        int current = 0;
        for (int i = 0; i < int(spaces.size()); ++i)
            if (spaces[i]->active)
                current = i;
        int first = clamp(current - count / 2, 0, int(spaces.size()) - count);
        int available = int((width + 8 - count * 48) / 25);
        int reserved = min(available, int(windows(spaces[current]->id).size()));
        available -= reserved;
        for (int i = first; i < first + count; ++i) {
            auto &ws = *spaces[i];
            auto wins = windows(ws.id);
            int icons = i == current ? reserved : min(available, int(wins.size()));
            if (i != current)
                available -= icons;
            float w = 40 + icons * 25;
            if (ws.active) {
                activeFill = box(*content, withAlpha(accentColor, light ? .14f : .11f));
                if (hadActive) {
                    activeX.target(x);
                    activeWidth.target(w);
                } else {
                    activeX.jump(x);
                    activeWidth.jump(w);
                }
            }
            button({Target::Workspace, ws.id}, x, icons ? 34.f : w);
            if (ws.active)
                place(*box(*content, accentColor), x + 9, mid - 12, 22, 24);
            Color digit = ws.active ? (light ? ink : hex("#1A1210")) : withAlpha(text, .64f);
            auto badge = label(*content, to_string(ws.index), 12, digit, FontWeight::Bold);
            alignText(r, *badge, x + 20, mid, true);
            auto focused = ranges::find_if(wins, [this](auto win) { return win->id == activeWindow; });
            int start = focused == wins.end() ? 0 : max(0, int(focused - wins.begin()) + 1 - icons);
            for (int k = 0; k < icons; ++k) {
                auto win = wins[start + k];
                float ix = x + 36 + 25 * k;
                button({Target::Window, win->id}, ix - 2, k + 1 == icons ? 31 : 25);
                icon(r, win, ix, 20);
                if (win->id == activeWindow) {
                    underline = box(*content, accentColor);
                    if (hadFocus)
                        marker.target(ix);
                    else
                        marker.jump(ix);
                }
            }
            x += w + 8;
        }
    }

    static string batteryGlyph(const Status &s) {
        if (s.charging)
            return "battery-charging";
        return "battery-" + to_string(clamp((s.battery + 12) / 25, 0, 4));
    }
    int brightnessPercent() const {
        const auto &b = host.controls.devices.brightness;
        return b.known && b.percent >= 0 ? b.percent : status.brightness;
    }
    int batteryPercent() const {
        const auto &b = host.controls.devices.battery;
        return b.known && b.ready ? b.percent : status.battery;
    }
    bool batteryCharging() const {
        const auto &b = host.controls.devices.battery;
        return b.known ? b.charging : status.charging;
    }
    string networkGlyph() const {
        const auto &n = host.controls.devices.network;
        if (n.known)
            return n.ethernetConnected ? "ethernet" : n.wifiConnected ? "wifi" : "wifi-off";
        return status.network;
    }
    bool showBrightnessText() const {
        if (config.brightnessReadout == "off")
            return false;
        if (config.brightnessReadout == "transient") {
            if (brightnessReadoutUntil > 0 && micros() < brightnessReadoutUntil)
                return true;
            auto h = hit();
            return h.kind == Target::Popup && h.control.type == Control::Brightness;
        }
        return true;
    }
    float ideal(const string &id) const {
        if (id == "settings")
            return 36;
        if (id == "bluetooth" && (config.managed || host.controls.devices.bluetooth.known)) {
            const auto &bt = host.controls.devices.bluetooth;
            int charge = host.controls.bluetoothCharge;
            if (bt.known) {
                charge = -1;
                for (const auto &device : bt.devices)
                    if (device.connected && device.battery >= 0) {
                        charge = device.battery;
                        break;
                    }
            }
            return round(config.height * .5f) + 18 + (charge >= 0 ? 56 : 0);
        }
        if (id == "notifications")
            return 38;
        if (id == "media" && (host.controls.player() ||
                             (host.controls.remoteMedia.known && host.controls.remoteMedia.present))) {
            const float base = host.controls.remoteMedia.known && host.controls.remoteMedia.present &&
                                       !host.controls.remoteMedia.lyric.empty()
                                   ? 190.f
                                   : 144.f;
            return max(base, float(config.mediaMinWidth));
        }
        if (id == "volume")
            return 42;
        if (id == "tray" && host.controls.tray)
            return min<size_t>(host.controls.tray->items.size(), 5) * 32;
        if (id == "workspaces")
            return workspaceWidth();
        if (id == "active-window")
            return float(clamp(config.activeMaxWidth, 120, 480));
        if (id == "launcher")
            return 36;
        if (id == "divider")
            return 18;
        if (id == "clock")
            return config.seconds ? 92 : 80;
        if (id == "system-monitor")
            return 91;
        if (id == "brightness" && (brightnessPercent() >= 0 || host.controls.devices.brightness.known))
            return showBrightnessText() ? 66 : 36;
        if (id == "battery" && (batteryPercent() >= 0 || host.controls.devices.battery.known))
            return 66;
        if (id == "network" && !networkGlyph().empty())
            return 32;
        return 0;
    }

    void draw(Renderer &r, const Slot &slot, float x) {
        auto &id = slot.key;
        float w = slot.width;
        if (id == "clock")
            button({Target::Popup, 0, {Control::Calendar, id}}, x, w);
        else if (id == "brightness")
            button({Target::Popup, 0, {Control::Brightness, id}}, x, w);
        else if (id == "battery")
            button({Target::Popup, 0, {Control::Battery, id}}, x, w);
        else if (id == "network")
            button({Target::Popup, 0, {Control::Network, id}}, x, w);
        else if (id == "system-monitor")
            button({Target::Popup, 0, {Control::System, id}}, x, w);
        if (id == "settings") {
            button({Target::Popup, 0, {Control::Settings}}, x, w);
            svg(*content, r, "settings.svg", 21, text)->setPosition(x + 7, mid - 11);
        } else if (id == "bluetooth") {
            // Bluetooth.qml: adapter glyph, signal, optional device charge.
            const auto &c = host.controls;
            const auto &bt = c.devices.bluetooth;
            const bool btAvailable = bt.known ? bt.available : c.bluetoothState > 0;
            const bool btOn = bt.known ? (bt.available && bt.enabled) : c.bluetoothState == 2;
            int btSignal = c.bluetoothSignal;
            int btCharge = c.bluetoothCharge;
            if (bt.known) {
                btSignal = 0;
                btCharge = -1;
                for (const auto &device : bt.devices)
                    if (device.connected && device.battery >= 0) {
                        btCharge = device.battery;
                        break;
                    }
            }
            button({Target::Popup, 0, {Control::Bluetooth}}, x, w);
            float size = round(config.height * .5f);
            auto icon = svg(*content, r, "../../bar/icons/bluetooth.svg", size, text);
            icon->setPosition(x + 5, mid - size / 2);
            icon->setOpacity(btOn ? .92f : btAvailable ? .42f : .3f);
            auto meter = [&](float left, int level, Color color) {
                place(*box(*content, withAlpha(text, .16f), 1.25f), left, mid - 10, 2.5f, 20);
                float h = level * .2f;
                if (h > 0)
                    place(*box(*content, color, 1.25f), left, mid + 10 - h, 2.5f, h);
            };
            auto tint = c.hostLook ? c.hostLook->accent : accent;
            meter(x + size + 10, btSignal, tint);
            if (btCharge >= 0) {
                auto charge = btCharge <= 20 ? hex("#FF6680") : tint;
                meter(x + size + 18, btCharge, charge);
                auto value = label(*content, percent(btCharge), 12, text, FontWeight::SemiBold);
                alignText(r, *value, x + size + 25, mid);
            }
        } else if (id == "notifications") {
            auto &n = *host.controls.notices;
            button({Target::Popup, 0, {Control::Center}}, x, w);
            bool quiet = (config.managed && !host.controls.remoteNotices) ? host.controls.remoteDnd : n.dnd;
            svg(*content, r, quiet ? "bell-off.svg" : "bell.svg", 21, config.managed || n.connected ? text : sub)
                ->setPosition(x + 7, mid - 11);
            if ((config.managed && !host.controls.remoteNotices) ? host.controls.remoteUnread
                                                                 : ranges::any_of(n.history, &Notices::Entry::unread))
                place(*box(*content, accentColor, 4), x + 25, mid - 12, 8, 8);
        } else if (id == "media") {
            auto p = host.controls.player();
            const auto &rm = host.controls.remoteMedia;
            const bool remote = rm.known && rm.present;
            if (!p && !remote)
                return;
            const bool playing = remote ? rm.playing : p->playing;
            const string art = remote ? rm.art : p->art;
            const string title = remote ? rm.title : p->title;
            const string identity = remote ? (rm.identity.empty() && p ? p->identity : rm.identity)
                                           : p->identity;
            const bool lyric = remote && !rm.lyric.empty();
            button({Target::Popup, 0, {Control::Music}}, x, w);
            if (host.controls.spectrum && config.showAudioSpectrum && !reduce) {
                spectrumView.mount(*content);
                if (auto *band = spectrumView.rootNode())
                    place(*band, x + 29, 3, max(1.f, w - 35), max(0.f, float(bar.height()) - 6));
            }
            svg(*content, r, playing ? "music.svg" : "pause.svg", 18, text)->setPosition(x + 5, mid - 9);
            if (!art.empty()) {
                auto cover = child<Image>(*content);
                place(*cover, x + 3, mid - 11, 22, 22);
                cover->setSourceFile(r, art);
            }
            if (lyric) {
                auto primary = label(*content, rm.lyric, 12, text, FontWeight::SemiBold);
                primary->setMaxWidth(max(1.f, w - 32));
                alignText(r, *primary, x + 29, mid - 7);
                string subtitleText = !rm.artist.empty() && !title.empty() ? rm.artist + " - " + title
                                                                          : (!rm.artist.empty() ? rm.artist : title);
                auto secondaryLine = label(*content, subtitleText, 10, sub, FontWeight::Normal);
                secondaryLine->setMaxWidth(max(1.f, w - 32));
                alignText(r, *secondaryLine, x + 29, mid + 8);
            } else {
                auto track = label(*content, title.empty() ? identity : title, 13, text, FontWeight::SemiBold);
                track->setMaxWidth(max(1.f, w - 32));
                alignText(r, *track, x + 29, mid);
            }
            const float trackH = max(8.f, bar.height() - 14.f);
            const float trackX = x + 25.f, trackTop = mid - trackH * .5f;
            progressTrack = box(*content, withAlpha(text, .14f), 1.5f);
            place(*progressTrack, trackX, trackTop, 3, trackH);
            progressTrack->setHitTestVisible(false);
            progressBeatWash = box(*content, text, 1.5f);
            progressBeatWash->setHitTestVisible(false);
            place(*progressBeatWash, trackX, trackTop, 3, trackH);
            progressBeatWash->setVisible(false);
            progressGlow = child<RectNode>(*content);
            progressGlow->setHitTestVisible(false);
            progressGlow->setVisible(false);
            progressFill = box(*content, accentColor, 1.5f);
            progressFill->setHitTestVisible(false);
            place(*progressFill, trackX, trackTop + trackH, 3, 0);
            progressFill->setVisible(false);
            progressTick = box(*content, text, 1.5f);
            progressTick->setHitTestVisible(false);
            place(*progressTick, trackX, trackTop + trackH, 3, 0);
            progressTick->setVisible(false);
        } else if (id == "volume") {
            auto d = host.controls.sink();
            button({Target::Popup, 0, {Control::Volume}}, x, w);
            svg(*content, r, d && !d->muted ? "../../bar/icons/volume.svg" : "../../bar/icons/volume-muted.svg", 23,
                d ? text : sub)
                ->setPosition(x + 6, mid - 12);
            place(*box(*content, withAlpha(sub, .35f)), x + 32, mid - 10, 3, 20);
            float level = d && !d->muted ? 20 * unit(d->volume / 100.f) : 0;
            place(*box(*content, accentColor), x + 32, mid + 10 - level, 3, level);
        } else if (id == "tray") {
            auto &items = host.controls.tray->items;
            size_t slots = w / 32;
            if (items.size() > slots) {
                button({Target::Popup, 0, {Control::Drawer}}, x, 32);
                glyph(r, "chevron-down", x + 16);
                x += 32;
                --slots;
            }
            for (size_t i = 0; i < min(slots, items.size()); ++i, x += 32) {
                auto &item = items[i];
                button({Target::Popup, 0, {Control::Item, item.key}}, x, 32);
                auto path = index.iconPath(item.iconName);
                auto image = child<Image>(*content);
                place(*image, x + 5, mid - 11, 22, 22);
                if (!item.rgba.empty())
                    image->setSourceRaw(r, item.rgba.data(), item.rgba.size(), item.width, item.height, item.width * 4,
                                        PixmapFormat::RGBA);
                else {
                    if (path.empty() || path.contains("-symbolic."))
                        image->setForegroundTint(fixedColorSpec(text));
                    image->setSourceFile(r, path.empty() ? iconRoot() + "/apps.svg" : path);
                }
            }
        } else if (id == "workspaces") {
            drawSpaces(r, x, w);
        } else if (id == "launcher") {
            button({Target::Launcher}, x, w);
            svg(*content, r, "search.svg", 24, text)->setPosition(x + 6, mid - 12);
        } else if (id == "divider") {
            auto color = sub;
            color.a = .32f;
            place(*box(*content, color), x + 9, mid - 11, 1, 22);
        } else if (id == "active-window") {
            auto it = ranges::find(niri.windows, activeWindow, &Niri::Window::id);
            auto win = it == niri.windows.end() ? nullptr : &*it;
            if (config.showActiveIcon)
                icon(r, win, x + 4, 24);
            const float textX = config.showActiveIcon ? x + 36 : x + 8;
            const float textW = max(1.f, w - (config.showActiveIcon ? 38.f : 12.f));
            if (config.showActiveIcon && w < 60)
                return;
            auto a = win ? app(*win) : nullptr;
            auto title = win ? win->title : niri.connected ? "桌面" : "Afloat";
            auto caption = win ? (a ? a->title : win->appId) : niri.connected ? "Niri" : "Native";
            auto l = label(*content, title.empty() ? caption : title, titleSize, text, FontWeight::SemiBold);
            auto c = label(*content, caption, subtitleSize, sub);
            for (auto item : {l, c})
                item->setMaxWidth(textW);
            alignText(r, *l, textX, mid - 7);
            alignText(r, *c, textX, mid + 9);
        } else if (id == "clock" || id == "system-monitor") {
            bool clock = id == "clock";
            bool twoLine = !clock || config.showDate;
            auto top = label(*content, "", clock ? 16 : 12, text, FontWeight::SemiBold);
            top->setFontFamily("monospace");
            top->setMaxWidth(w);
            Label *bottom = nullptr;
            if (twoLine) {
                bottom = label(*content, "", 11, sub);
                bottom->setFontFamily("monospace");
                bottom->setMaxWidth(w);
            }
            updates.emplace_back([=, this](Renderer &r) {
                top->setText(clock ? clockTime : "CPU " + percent(status.cpu));
                if (bottom) {
                    bottom->setText(clock ? date : "RAM " + percent(status.memory));
                    alignText(r, *top, x + w / 2, mid - 7, true);
                    alignText(r, *bottom, x + w / 2, mid + 9, true);
                } else {
                    alignText(r, *top, x + w / 2, mid, true);
                }
            });
        } else if (id == "network") {
            auto net = networkGlyph();
            if (net == "ethernet")
                svg(*content, r, "ethernet.svg", 20, text)->setPosition(x + 6, mid - 10);
            else if (!net.empty())
                glyph(r, net, x + 16);
        } else if (id == "brightness" || id == "battery") {
            bool sun = id == "brightness";
            Status effective = status;
            effective.battery = batteryPercent();
            effective.charging = batteryCharging();
            if (sun && !showBrightnessText()) {
                glyph(r, "sun", x + w / 2);
            } else {
                glyph(r, sun ? "sun" : batteryGlyph(effective), x + 13);
                auto l = label(*content, "", 13,
                               (!sun && config.showBatteryState && effective.charging) ? hex("#5ED98A") : text,
                               FontWeight::SemiBold);
                updates.emplace_back([=, this](Renderer &r) {
                    l->setText(percent(sun ? brightnessPercent() : batteryPercent()));
                    alignText(r, *l, x + 27, mid);
                });
            }
        }
    }

    void layout(Renderer &r) {
        dirty = false;
        spectrumView.reset();
        progressTrack = progressBeatWash = progressFill = progressTick = nullptr;
        progressGlow = nullptr;
        progressColorsSet = progressGlowSet = false;
        auto previous = std::move(hits);
        hits.clear();
        slotBounds.clear();
        updates.clear();
        spaces.clear();
        activeFill = underline = nullptr;
        if (content)
            root.removeChild(content);
        if (edgeHint)
            root.removeChild(edgeHint);
        if (bezel)
            root.removeChild(bezel);
        bezel = nullptr;
        root.setClipChildren(true);
        content = child<Node>(root);
        float w = bar.width(), h = bar.height();
        mid = round(h / 2);
        root.setSize(w, h);
        content->setSize(w, h);
        if (host.controls.themeAdapt && host.controls.hostLook) {
            text = host.controls.hostLook->ink;
            sub = host.controls.hostLook->muted;
            accentColor = host.controls.hostLook->accent;
            inactiveColor = host.controls.hostLook->inactive;
        }
        const Color surface = host.controls.themeAdapt && host.controls.themeSurface
                                  ? *host.controls.themeSurface
                                  : (light ? barLight : barDark);
        auto bg = surface;
        bg.a = config.opacity;
        place(*box(*content, bg), 0, 0, w, h);
        edgeHint = box(root, surface, 0);
        place(*edgeHint, 0, config.bottom ? max(0.f, h - float(FullscreenReveal::stripHeight)) : 0.f, w,
              min(float(FullscreenReveal::stripHeight), h));
        edgeHint->setOpacity(bar.reveal.hintOpacity);
        auto focused = ranges::find(niri.workspaces, true, &Niri::Workspace::focused);
        const auto &outName = bar.outputName();
        const bool matchOutput = !outName.empty() && ranges::any_of(niri.workspaces, [&](const auto &ws) {
            return ws.output == outName;
        });
        auto activeWs = niri.workspaces.end();
        for (auto it = niri.workspaces.begin(); it != niri.workspaces.end(); ++it) {
            if (matchOutput ? (it->output == outName)
                            : (focused == niri.workspaces.end() || focused->output == it->output)) {
                spaces.push_back(&*it);
                if (it->active)
                    activeWs = it;
            }
        }
        // An exclusive layer takes keyboard focus, not the desktop window's place.
        auto win = ranges::find(niri.windows, true, &Niri::Window::focused);
        const bool winOnThisOutput =
            win != niri.windows.end() && activeWs != niri.workspaces.end() && win->workspace == activeWs->id;
        activeWindow = winOnThisOutput                ? win->id
                       : activeWs != niri.workspaces.end() ? activeWs->activeWindow
                       : win != niri.windows.end() && !matchOutput ? win->id
                                                                   : 0;
        Group groups[3];
        unordered_map<string, unsigned> occurrences;
        for (int i = 0; i < 3; ++i) {
            auto &g = groups[i];
            int idx = 0;
            for (auto &key : config.sections[i]) {
                int currentIdx = idx++;
                auto occurrence = occurrences[key]++;
                float width = ideal(key);
                if (!width || (key == "divider" && !g.empty() && g.back().key == key))
                    continue;
                g.push_back({key, width, occurrence, i, currentIdx});
            }
        }
        bool overflowed[3]{};
        overflowed[1] = fit(groups[1], max(40.f, w * .48f), true);
        float center = spanWidth(groups[1]) + (overflowed[1] ? 30.f : 0.f);
        float side = max(0.f, (w - center) / 2 - (center ? 34 : 18));
        overflowed[0] = fit(groups[0], side);
        overflowed[2] = fit(groups[2], side);
        float rightSpan = spanWidth(groups[2]) + (overflowed[2] ? 30.f : 0.f);
        float start[]{15, round((w - center) / 2), w - 18 - rightSpan};
        auto drawOverflow = [&](float ox) {
            auto mark = label(*content, "…", 18, text, FontWeight::SemiBold);
            alignText(r, *mark, ox + 12.f, mid, true);
        };
        for (int i = 0; i < 3; ++i) {
            float x = start[i];
            if (i == 2 && overflowed[2]) {
                drawOverflow(x);
                x += 30.f;
            }
            for (auto &slot : groups[i]) {
                instance = slot.instance;
                slotBounds.push_back({slot.key, slot.section, slot.index, x, slot.width});
                draw(r, slot, x);
                x += slot.width + 6;
            }
            if ((i == 0 || i == 1) && overflowed[i])
                drawOverflow(x);
        }
        // The two outer edge rules belong to BarContent, not to the widgets.
        for (int i : {0, 2})
            if (!groups[i].empty())
                place(*box(*content, accentColor, 1.75f), i ? w - 10.5f : 7.f, 7, 3.5f, h - 14);
        // Shared screen corner bezel (ScreenCornerMask.js barCornerMask): painted on root
        // after content so wedges stay locked at the display corners during fullscreen hide
        // and sit above the translucent bar fill.
        if (!config.floating && config.cornerRadius > 0) {
            auto [sw, sh] = bar.outputExtent();
            float limit = min(float(sw > 0 ? sw : int(w)), float(sh > 0 ? sh : 720)) * 0.5f;
            float effR = min(float(config.cornerRadius), limit);
            if (effR > 0.f) {
                constexpr float bleed = 2.f;
                const float scale = bar.effectiveBufferScale();
                const bool top = !config.bottom;
                if (wedgeCache.radius != effR || wedgeCache.scale != scale || wedgeCache.bottom != config.bottom) {
                    int px = 0;
                    wedgeCache.leftRgba = rasterCornerWedge(effR, bleed, scale, true, top, px);
                    wedgeCache.rightRgba = rasterCornerWedge(effR, bleed, scale, false, top, px);
                    wedgeCache.pxSize = px;
                    wedgeCache.radius = effR;
                    wedgeCache.scale = scale;
                    wedgeCache.bottom = config.bottom;
                }
                bezel = child<Node>(root);
                bezel->setSize(w, h);
                bezel->setHitTestVisible(false);
                const float boxSize = effR + bleed;
                const float wy = top ? -bleed : (h - effR);
                auto mountWedge = [&](float wx, const vector<uint8_t> &buf) {
                    auto img = child<Image>(*bezel);
                    img->setHitTestVisible(false);
                    place(*img, wx, wy, boxSize, boxSize);
                    img->setSourceRaw(r, buf.data(), buf.size(), wedgeCache.pxSize, wedgeCache.pxSize,
                                      wedgeCache.pxSize * 4, PixmapFormat::RGBA);
                };
                mountWedge(-bleed, wedgeCache.leftRgba);
                mountWedge(w - effR, wedgeCache.rightRgba);
            }
        }
        for (auto &old : previous) {
            if (!old.level.current && !old.level.to)
                continue;
            auto it = ranges::find(hits, old.target, &Hit::target);
            if (it != hits.end())
                it->level = old.level;
        }
        hadActive = activeFill;
        hadFocus = underline;
    }

  public:
    Node root;
    Niri &niri;
    bool dirty = true, moving = false;
    BarScene(Bar &owner, BarHost &shared, Niri &n, AppIndex &idx)
        : bar(owner), host(shared), config(shared.settings), index(idx),
          text(shared.settings.light ? railInk : ink), sub(shared.settings.light ? hex("#625D70") : muted), niri(n) {}

    void forgetTargets() {
        hits.clear();
        pressed = flash = {};
        hadActive = hadFocus = false;
    }

    void clearPointer() {
        pointerX = -1;
        pressed = {};
    }

    void sample(Status next) {
        auto now = g_get_real_time() / G_USEC_PER_SEC;
        auto stamp = config.seconds ? now : now / 60;
        const int curBright = brightnessPercent();
        if (lastBrightness >= 0 && curBright >= 0 && curBright != lastBrightness &&
            config.brightnessReadout == "transient") {
            brightnessReadoutUntil = micros() + 1800000;
            dirty = true;
        }
        lastBrightness = curBright;
        if (brightnessReadoutUntil > 0 && micros() >= brightnessReadoutUntil) {
            brightnessReadoutUntil = 0;
            if (config.brightnessReadout == "transient")
                dirty = true;
        }
        const uint32_t themeRev = host.controls.themeRevision;
        if (lastTime == stamp && lastSeconds == config.seconds && status == next && !dirty &&
            themeRev == lastThemeRevision)
            return;
        lastTime = stamp;
        lastSeconds = config.seconds;
        lastThemeRevision = themeRev;
        g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(now);
        g_autofree auto time = g_date_time_format(dt, config.seconds ? "%H:%M:%S" : "%H:%M");
        g_autofree auto day = g_date_time_format(dt, "%Y.%m.%d");
        bool nextLight = config.isLight(g_date_time_get_hour(dt) * 60 + g_date_time_get_minute(dt));
        bool themeOrDay = nextLight != light || date != day;
        dirty |= light != nextLight;
        light = nextLight;
        if (host.controls.themeAdapt && host.controls.hostLook) {
            text = host.controls.hostLook->ink;
            sub = host.controls.hostLook->muted;
            accentColor = host.controls.hostLook->accent;
            inactiveColor = host.controls.hostLook->inactive;
        } else {
            text = light ? hex("#1D1B20") : ink;
            sub = light ? hex("#625D70") : muted;
            accentColor = accent;
            inactiveColor = inactive;
        }
        clockTime = time;
        date = day;
        dirty |= (status.battery < 0) != (next.battery < 0) || batteryGlyph(status) != batteryGlyph(next) ||
                 (status.brightness < 0) != (next.brightness < 0) || status.network != next.network;
        status = std::move(next);
        host.controls.status = status;
        host.controls.light = light;
        host.controls.refresh(themeOrDay ? Control::None : Control::System);
        bar.requestUpdate();
    }

    void sync() {
        if (revision == niri.revision && indexed == index.revision)
            return;
        revision = niri.revision;
        if (indexed != index.revision) {
            apps.clear();
            host.controls.refresh(Control::Item);
        }
        indexed = index.revision;
        if (indexed && apps.empty())
            for (auto &a : index.apps) {
                auto id = fold(a.id);
                if (id.ends_with(".desktop"))
                    id.resize(id.size() - 8);
                apps.try_emplace(id, &a);
                apps.try_emplace(fold(a.title), &a);
                if (auto dot = id.rfind('.'); dot != string::npos)
                    apps.try_emplace(id.substr(dot + 1), &a);
            }
        auto focus = ranges::find(niri.windows, true, &Niri::Window::focused);
        trace("bar_state", "connected=%d workspaces=%zu windows=%zu focus=%llu", niri.connected, niri.workspaces.size(),
              niri.windows.size(), focus == niri.windows.end() ? 0ull : (unsigned long long)focus->id);
        dirty = true;
        bar.requestUpdate();
    }
    void prepare(Renderer &r) {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = bar.reduceMotion();
        if (dirty)
            layout(r);
        for (auto &fn : updates)
            fn(r);
        moving = bar.reveal.advance(config.opacity, reduce);
        if (content)
            content->setPosition(0, round((1.f - bar.reveal.progress) * (config.bottom ? bar.height() : -float(bar.height()))));
        if (edgeHint)
            edgeHint->setOpacity(bar.reveal.hintOpacity);
        auto selected = bar.revealed() ? hit() : Target{};
        for (auto &h : hits) {
            h.level.target(h.target == selected ? 1 : 0);
            moving |= h.level.advance(fast, reduce);
            h.hover->setOpacity(.12f * h.level.current);
            float t = !reduce && h.target == flash ? unit(elapsed(flashStart) / 800) : 1;
            h.wash->setOpacity(.3f * (1 - ease(t)));
            moving |= t < 1;
        }
        if (activeFill) {
            moving |= activeX.advance(travel, reduce);
            moving |= activeWidth.advance(travel, reduce);
            place(*activeFill, activeX.current, 5, activeWidth.current, bar.height() - 10);
        }
        if (underline) {
            moving |= marker.advance(travel, reduce);
            place(*underline, marker.current - 3, bar.height() - 9, 26, 3);
        }
        auto &controls = host.controls;
        if (controls.spectrum) {
            auto &sp = *controls.spectrum;
            const auto &look = controls.hostLook;
            const Color accentColor = look ? look->accent : lazer::accent;
            const Color flashWash = look ? look->tick : lazer::ink;
            const bool glowEnabled = look ? look->halo.a > 0.f : config.flashGlow;
            const Color surface = controls.themeAdapt && controls.themeSurface
                                      ? *controls.themeSurface
                                      : (light ? barLight : barDark);
            const Color flashGlow =
                look ? look->halo : spectrumGlowFor(light ? accentColor : ink, transparent, light, glowEnabled);
            const Color beatTrackWash =
                light ? spectrumMixStraight(accentColor, hex("#FFFFFF"), .72f) : flashGlow;
            const Color tickWash = light ? hex("#FFFFFF") : flashWash;
            const bool hasMedia =
                controls.player() || (controls.remoteMedia.known && controls.remoteMedia.present);
            const bool spectrumEnabled = config.showAudioSpectrum && !reduce && hasMedia;
            if (spectrumView.mounted()) {
                if (sp.beatSerial() != spectrumBeat) {
                    spectrumBeat = sp.beatSerial();
                    if (spectrumEnabled)
                        spectrumView.triggerWave(micros(), clamp(float(sp.waveDurationMs()), 240.f, 1200.f));
                }
                SpectrumParams params;
                params.visible = spectrumEnabled;
                params.barColor = light ? withAlpha(accentColor, .54f) : withAlpha(accentColor, .72f);
                params.waveColor = flashWash;
                params.waveStrength = light ? 1.f : .55f;
                params.glowColor = spectrumGlowFor(accentColor, surface, light, glowEnabled);
                params.edgeAlpha = light ? 1.f : .7f;
                const bool needs = spectrumView.update(sp, params);
                moving |= needs || (spectrumEnabled && (!sp.idle() || sp.pulse() > .001f));
            } else {
                spectrumBeat = sp.beatSerial();
            }
            if (progressTrack && progressBeatWash && progressFill && progressTick && progressGlow) {
                const Color fillGlow = spectrumGlowFor(accentColor, surface, light, glowEnabled);
                const Color glowFill = withAlpha(fillGlow, fillGlow.a * (light ? 1.f : .7f));
                if (!progressColorsSet || progressAccent != accentColor || progressTrackColor != withAlpha(text, .14f) ||
                    progressBeatColor != beatTrackWash || progressTickColor != tickWash) {
                    progressColorsSet = true;
                    progressAccent = accentColor;
                    progressTrackColor = withAlpha(text, .14f);
                    progressBeatColor = beatTrackWash;
                    progressTickColor = tickWash;
                    progressTrack->setFill(progressTrackColor);
                    progressBeatWash->setFill(beatTrackWash);
                    progressFill->setFill(accentColor);
                    progressTick->setFill(tickWash);
                }
                if (!progressGlowSet || progressGlowFill != glowFill) {
                    progressGlowSet = true;
                    progressGlowFill = glowFill;
                    RoundedRectStyle style{};
                    style.fill = glowFill;
                    style.radius = 1.5f;
                    style.softness = 6.25f;
                    style.outerShadow = true;
                    progressGlow->setStyle(style);
                }
                auto p = controls.player();
                const float progress =
                    p && p->length > 0 ? clamp(float(p->position) / float(p->length), 0.f, 1.f) : 0.f;
                const float trackX = progressTrack->x(), trackTop = progressTrack->y();
                const float trackH = progressTrack->height();
                const float fillH = trackH * progress;
                const float fillY = trackTop + trackH - fillH;
                place(*progressFill, trackX, fillY, 3.f, fillH);
                progressFill->setVisible(fillH > .01f);
                place(*progressGlow, trackX, fillY, 3.f, fillH);
                place(*progressTick, trackX, fillY, 3.f, fillH);
                const float pulse = sp.pulse();
                const float glowOp = reduce ? 0.f : spectrumBeatGlow(pulse);
                const float beatOp = reduce ? 0.f : min(1.f, pulse * .3f * 1.6f);
                const float tickOp = reduce ? 0.f : min(1.f, pulse * .3f * 1.8f * (light ? 1.75f : 1.f));
                progressGlow->setOpacity(glowOp);
                progressGlow->setVisible(glowOp > .01f && fillH > .01f);
                progressBeatWash->setOpacity(beatOp);
                progressBeatWash->setVisible(beatOp > .01f);
                progressTick->setOpacity(tickOp);
                progressTick->setVisible(tickOp > .01f && fillH > .01f);
            }
        }
        bar.requestRedraw();
    }
    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        const float distance = config.bottom ? float(bar.height()) - e.sy : e.sy;
        if (e.type == P::Enter)
            bar.onPointerEnter(distance);
        else if (e.type == P::Motion)
            bar.onPointerMove(distance);
        else if (e.type == P::Leave)
            bar.onPointerLeave();
        if (!bar.revealed()) {
            pointerX = -1;
            pressed = {};
            if (e.type == P::Enter || e.type == P::Motion || e.type == P::Leave)
                host.controls.hover({}, 0, bar.targetOutput());
            bar.requestUpdate();
            return;
        }
        pointerX = e.type == P::Leave ? -1 : e.sx;
        Target t = hit();
        if (e.type == P::Leave)
            pressed = {};
        float anchor = pointerX;
        for (auto &h : hits)
            if (h.target == t)
                anchor = h.x + h.width / 2;
        if (e.type == P::Enter || e.type == P::Motion || e.type == P::Leave)
            host.controls.hover(t.control, anchor, bar.targetOutput());
        if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && t.kind == Target::Popup)
            host.controls.wheel(t.control, e);
        if (e.type == P::Button && e.button == BTN_RIGHT &&
            !(t.kind == Target::Popup && t.control.type == Control::Item)) {
            if (!e.pressed && !host.controls.suppressed) {
                Control ctx{Control::Context};
                for (const auto &sb : slotBounds) {
                    if (pointerX >= sb.x && pointerX < sb.x + sb.width) {
                        ctx.key = sb.key;
                        ctx.section = sb.section;
                        ctx.index = sb.index;
                        break;
                    }
                }
                host.controls.click(ctx, pointerX, BTN_RIGHT, bar.targetOutput());
            }
            pressed = {};
        } else if (e.type == P::Button && (e.button == BTN_LEFT || t.kind == Target::Popup)) {
            if (e.pressed)
                pressed = t;
            else {
                if (pressed == t && !host.controls.suppressed)
                    host.controls.click(t.control, anchor, e.button, bar.targetOutput());
                if (pressed == t && t.kind != Target::None) {
                    flash = t;
                    flashStart = micros();
                    if (t.kind == Target::Launcher)
                        bar.toggle = true;
                    if (t.kind == Target::Workspace)
                        niri.focusWorkspace(t.id);
                    if (t.kind == Target::Window)
                        niri.focusWindow(t.id);
                }
                pressed = {};
            }
        }
        if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL &&
            (t.kind == Target::Workspace || t.kind == Target::Window) && elapsed(wheel) >= 120) {
            auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
            auto it = ranges::find(niri.workspaces, true, &Niri::Workspace::focused);
            if (it != niri.workspaces.end() && delta) {
                for (auto &ws : niri.workspaces)
                    if (ws.output == it->output && ws.index == it->index + (delta > 0 ? 1 : -1)) {
                        wheel = micros();
                        niri.focusWorkspace(ws.id);
                        break;
                    }
            }
        }
        bar.requestUpdate();
    }
};

BarHost::BarHost(WaylandConnection &w, RenderContext &r, AppIndex &apps, bool managed)
    : settings(BarSettings::load(managed)), controls(w, r, settings, apps) {}

bool BarHost::hasBluetooth() const {
    return settings.managed && ranges::any_of(settings.sections, [](const auto &items) {
        return ranges::find(items, "bluetooth") != items.end();
    });
}

bool BarHost::updateBluetooth(string_view data) {
    int state, signal, charge;
    auto number = [&](int &value, bool last = false) {
        auto end = data.data() + data.size();
        auto [ptr, ec] = from_chars(data.data(), end, value);
        if (ec != errc{} || (last ? ptr != end : ptr == end || *ptr != ':'))
            return false;
        if (!last)
            data.remove_prefix(ptr - data.data() + 1);
        return true;
    };
    if (!hasBluetooth() || !number(state) || !number(signal) || !number(charge, true) ||
        state < 0 || state > 2 || signal < 0 || signal > 100 || charge < -1 || charge > 100)
        return false;
    controls.bluetoothState = state;
    controls.bluetoothSignal = state == 2 ? signal : 0;
    controls.bluetoothCharge = state == 2 ? charge : -1;
    trace("bluetooth_state", "state=%d signal=%d charge=%d", state, signal, charge);
    return true;
}

bool BarHost::reconfigure(string_view body, bool &moved, bool &sectionsChanged, bool &visualChanged) {
    const bool bluetooth = hasBluetooth();
    const auto oldHeight = settings.height, oldMargin = settings.margin;
    const bool oldBottom = settings.bottom, oldFloating = settings.floating;
    const auto oldCornerRadius = settings.cornerRadius;
    const auto oldOpacity = settings.opacity;
    const bool oldSeconds = settings.seconds, oldShowDate = settings.showDate;
    const bool oldShowActiveIcon = settings.showActiveIcon, oldShowBatteryState = settings.showBatteryState;
    const int oldActiveMaxWidth = settings.activeMaxWidth;
    const auto oldBrightnessReadout = settings.brightnessReadout;
    const bool oldShowSpectrum = settings.showAudioSpectrum;
    const int oldMediaMinWidth = settings.mediaMinWidth;
    const auto oldSections = settings.sections;
    if (!settings.applyLayout(body))
        return false;
    moved = oldHeight != settings.height || oldBottom != settings.bottom || oldMargin != settings.margin;
    sectionsChanged = oldSections != settings.sections;
    visualChanged = oldFloating != settings.floating || oldCornerRadius != settings.cornerRadius ||
                    fabs(oldOpacity - settings.opacity) > 0.001f || oldSeconds != settings.seconds ||
                    oldShowDate != settings.showDate || oldShowActiveIcon != settings.showActiveIcon ||
                    oldActiveMaxWidth != settings.activeMaxWidth || oldShowBatteryState != settings.showBatteryState ||
                    oldBrightnessReadout != settings.brightnessReadout ||
                    oldShowSpectrum != settings.showAudioSpectrum || oldMediaMinWidth != settings.mediaMinWidth;
    if (!moved && !sectionsChanged && !visualChanged)
        return true;
    if (moved || sectionsChanged)
        controls.dismiss(true);
    if (sectionsChanged) {
        controls.syncSources();
        source.configure(settings);
        if (bluetooth != hasBluetooth()) {
            controls.bluetoothState = controls.bluetoothSignal = 0;
            controls.bluetoothCharge = -1;
            puts(hasBluetooth() ? "bluetooth:1" : "bluetooth:0");
            fflush(stdout);
        }
    }
    controls.syncSpectrum();
    trace("bar_layout", "height=%d bottom=%d margin=%d floating=%d corner=%d opacity=%.2f groups=%zu/%zu/%zu",
          settings.height, settings.bottom, settings.margin, settings.floating, settings.cornerRadius, settings.opacity,
          settings.sections[0].size(), settings.sections[1].size(), settings.sections[2].size());
    return true;
}

bool BarHost::applyStandalone(const BarSettings &nextInput, bool &moved, bool &sectionsChanged, bool &visualChanged) {
    BarSettings next = nextInput;
    next.managed = false;
    next.notifications.claimBus = true;
    const auto oldHeight = settings.height, oldMargin = settings.margin;
    const bool oldBottom = settings.bottom, oldFloating = settings.floating;
    const auto oldCornerRadius = settings.cornerRadius;
    const auto oldOpacity = settings.opacity;
    const bool oldSeconds = settings.seconds, oldShowDate = settings.showDate;
    const bool oldShowActiveIcon = settings.showActiveIcon, oldShowBatteryState = settings.showBatteryState;
    const int oldActiveMaxWidth = settings.activeMaxWidth;
    const auto oldBrightnessReadout = settings.brightnessReadout;
    const bool oldShowSpectrum = settings.showAudioSpectrum;
    const int oldMediaMinWidth = settings.mediaMinWidth;
    const auto oldSections = settings.sections;
    const auto oldNotifications = settings.notifications;
    settings = std::move(next);
    moved = oldHeight != settings.height || oldBottom != settings.bottom || oldMargin != settings.margin;
    sectionsChanged = oldSections != settings.sections;
    visualChanged = oldFloating != settings.floating || oldCornerRadius != settings.cornerRadius ||
                    fabs(oldOpacity - settings.opacity) > 0.001f || oldSeconds != settings.seconds ||
                    oldShowDate != settings.showDate || oldShowActiveIcon != settings.showActiveIcon ||
                    oldActiveMaxWidth != settings.activeMaxWidth || oldShowBatteryState != settings.showBatteryState ||
                    oldBrightnessReadout != settings.brightnessReadout ||
                    oldShowSpectrum != settings.showAudioSpectrum || oldMediaMinWidth != settings.mediaMinWidth;
    const auto &n = settings.notifications;
    if (oldNotifications.dnd != n.dnd || oldNotifications.maxVisible != n.maxVisible ||
        oldNotifications.timeoutLow != n.timeoutLow || oldNotifications.timeout != n.timeout ||
        oldNotifications.timeoutCritical != n.timeoutCritical) {
        controls.notices->configure(n);
        visualChanged = true;
    }
    if (moved || sectionsChanged)
        controls.dismiss(false);
    if (sectionsChanged) {
        controls.syncSources();
        source.configure(settings);
    }
    controls.syncSpectrum();
    if (moved || sectionsChanged || visualChanged) {
        controls.refresh();
        trace("bar_layout", "height=%d bottom=%d margin=%d floating=%d corner=%d opacity=%.2f groups=%zu/%zu/%zu",
              settings.height, settings.bottom, settings.margin, settings.floating, settings.cornerRadius,
              settings.opacity, settings.sections[0].size(), settings.sections[1].size(),
              settings.sections[2].size());
    }
    return true;
}

bool BarHost::tick() {
    if (micros() >= nextSample) {
        latestStatus = source.read();
        nextSample = micros() + 1000000 - g_get_real_time() % 1000000;
    }
    return controls.tick();
}

int BarHost::timeoutMs() const {
    int t = max(0LL, (nextSample - micros() + 999) / 1000), p = controls.timeoutMs();
    return p < 0 ? t : min(t, p);
}

pair<int, int> Bar::outputExtent() const {
    if (targetOutput_) {
        if (const auto *out = m_connection.findOutputByWl(targetOutput_);
            out && out->logicalWidth > 0 && out->logicalHeight > 0)
            return {out->logicalWidth, out->logicalHeight};
    }
    if (!m_connection.outputs().empty()) {
        const auto &o = m_connection.outputs().front();
        if (o.logicalWidth > 0 && o.logicalHeight > 0)
            return {o.logicalWidth, o.logicalHeight};
    }
    return {int(width()), 720};
}

bool Bar::reduceMotion() const {
    return host.controls.hostLook ? host.controls.hostLook->reduce : reducedMotion();
}

void Bar::setOutputName(string name) {
    if (name.empty() || output_ == name)
        return;
    output_ = std::move(name);
    trace("bar_output", "name=%s", output_.c_str());
    scene->dirty = true;
    if (onOutput)
        onOutput();
    requestUpdate();
}

void Bar::logReveal(const char *reason) const {
    trace("bar_reveal",
          "output=%s reason=%s enabled=%d fullscreen=%d owned=%d pinned=%d revealed=%d armed=%d hovered=%d progress=%.3f",
          output_.c_str(), reason, reveal.enabled, reveal.fullscreen, reveal.owned, reveal.pinned, reveal.revealed,
          reveal.armed, reveal.hovered, reveal.progress);
}

void Bar::syncInputRegion(bool force) {
    if (!m_surface || width() == 0 || height() == 0)
        return;
    const RegionKey next{width(), height(), host.settings.bottom, reveal.claimsFullRegion(), reveal.owned, true};
    if (!force && inputRegion == next)
        return;
    inputRegion = next;
    vector<InputRect> rects;
    if (!next.owned) {
        int w = int(next.width), h = int(next.height);
        if (next.full) {
            rects.push_back({0, 0, w, h});
        } else {
            int strip = min(FullscreenReveal::stripHeight, h);
            rects.push_back({0, next.bottom ? max(0, h - strip) : 0, w, strip});
        }
    }
    setInputRegion(rects);
    trace("bar_input_region", "output=%s full=%d owned=%d bottom=%d w=%u h=%u rects=%zu", output_.c_str(), next.full,
          next.owned, next.bottom, next.width, next.height, rects.size());
}

void Bar::handleCollapse(bool collapsed, const char *reason) {
    if (collapsed) {
        if (host.controls.isOpenOn(targetOutput_))
            host.controls.dismiss(true);
        scene->clearPointer();
    }
    syncInputRegion();
    logReveal(reason);
    requestUpdate();
}

void Bar::syncPinned() {
    const bool next = hostPinned || panelPinned || host.controls.isOpenOn(targetOutput_);
    if (next == reveal.pinned)
        return;
    const bool collapsed = reveal.setPinned(next, reduceMotion());
    handleCollapse(collapsed, next ? "pin" : "unpin");
}

void Bar::setFullscreenState(bool enabled, bool fullscreen, bool pinnedByHost) {
    const bool reduce = reduceMotion();
    bool changed = false;
    bool collapsed = false;
    if (reveal.enabled != enabled) {
        collapsed |= reveal.setEnabled(enabled, reduce);
        changed = true;
    }
    if (reveal.fullscreen != fullscreen) {
        collapsed |= reveal.setFullscreen(fullscreen, reduce);
        changed = true;
    }
    if (hostPinned != pinnedByHost) {
        hostPinned = pinnedByHost;
        const bool nextPin = hostPinned || panelPinned || host.controls.isOpenOn(targetOutput_);
        if (nextPin != reveal.pinned) {
            collapsed |= reveal.setPinned(nextPin, reduce);
            changed = true;
        }
    }
    if (changed)
        handleCollapse(collapsed, "host");
}

void Bar::setLocalOverlayState(bool panelOpen, bool coverActive) {
    const bool reduce = reduceMotion();
    bool changed = false;
    bool collapsed = false;
    if (reveal.owned != coverActive) {
        collapsed |= reveal.setStanddown(coverActive, reduce);
        changed = true;
    }
    const bool nextPanelPin = panelOpen && !coverActive;
    if (panelPinned != nextPanelPin) {
        panelPinned = nextPanelPin;
        const bool nextPin = hostPinned || panelPinned || host.controls.isOpenOn(targetOutput_);
        if (nextPin != reveal.pinned) {
            collapsed |= reveal.setPinned(nextPin, reduce);
            changed = true;
        }
    }
    if (changed)
        handleCollapse(collapsed, coverActive ? "cover" : nextPanelPin ? "panel_open" : "panel_close");
}

void Bar::onPointerEnter(float distance) {
    syncPinned();
    const bool wasRevealed = reveal.revealed;
    const bool wasArmed = reveal.armed;
    reveal.pointerEnter(distance, reduceMotion());
    syncInputRegion();
    if (wasRevealed != reveal.revealed || wasArmed != reveal.armed)
        logReveal("enter");
}

void Bar::onPointerMove(float distance) {
    const bool wasArmed = reveal.armed;
    reveal.pointerMove(distance, reduceMotion());
    if (wasArmed != reveal.armed)
        logReveal("move");
}

void Bar::onPointerLeave() {
    syncPinned();
    const bool wasRevealed = reveal.revealed;
    const bool collapsed = reveal.pointerLeave(reduceMotion());
    if (collapsed) {
        if (host.controls.isOpenOn(targetOutput_))
            host.controls.dismiss(true);
        scene->clearPointer();
    }
    syncInputRegion();
    if (wasRevealed != reveal.revealed || collapsed)
        logReveal("leave");
}

void Bar::onLayoutChanged(bool moved) {
    scene->forgetTargets();
    if (moved) {
        reveal.forgetPointer();
        applyGeometry();
        syncInputRegion(true);
        if (m_surface)
            wl_surface_commit(m_surface);
    }
    syncPinned();
    invalidate();
}

void Bar::invalidate() {
    scene->dirty = true;
    requestUpdate();
}
Bar::Bar(WaylandConnection &w, RenderContext &r, Niri &state, AppIndex &apps, BarHost &shared, wl_output *targetOutput,
         string outputName)
    : Surface(w), host(shared), targetOutput_(targetOutput), output_(std::move(outputName)),
      scene(make_unique<BarScene>(*this, shared, state, apps)) {
    reveal.enabled = host.settings.autoHideFullscreen;
    if (output_.empty() && targetOutput_) {
        if (const auto *out = w.findOutputByWl(targetOutput_); out && !out->connectorName.empty())
            output_ = out->connectorName;
    }
    if (output_.empty() && w.outputs().size() == 1 && !w.outputs().front().connectorName.empty())
        output_ = w.outputs().front().connectorName;
    setRenderContext(&r);
    setSceneRoot(&scene->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { scene->prepare(renderTarget().renderer()); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("bar_configure", "output=%s width=%u height=%u scale=%.3f bottom=%d margin=%d", output_.c_str(), w, h,
              effectiveBufferScale(), host.settings.bottom, host.settings.margin);
        scene->dirty = true;
        syncInputRegion(true);
        requestUpdate();
    });
    setScaleChangedCallback([this](float scale) {
        trace("bar_scale", "output=%s scale=%.3f", output_.c_str(), scale);
        scene->dirty = true;
        requestUpdate();
    });
    setOutputChangedCallback([this](wl_output *out) {
        if (targetOutput_ && out != targetOutput_)
            return;
        for (const auto &entry : m_connection.outputs()) {
            if (entry.output == out && !entry.connectorName.empty()) {
                setOutputName(entry.connectorName);
                break;
            }
        }
    });
}
bool Bar::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, targetOutput_,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-bar");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *data, zwlr_layer_surface_v1 *role, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(role, serial);
            static_cast<Bar *>(data)->onConfigure(w, h);
        },
        [](void *data, zwlr_layer_surface_v1 *) { static_cast<Bar *>(data)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    applyGeometry();
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}
void Bar::applyGeometry() {
    if (!role)
        return;
    const auto &settings = host.settings;
    zwlr_layer_surface_v1_set_size(role, 0, settings.height);
    zwlr_layer_surface_v1_set_anchor(
        role, ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                  (settings.bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP));
    zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_exclusive_zone(role, settings.height);
    int m = settings.margin;
    zwlr_layer_surface_v1_set_margin(role, settings.bottom ? 0 : m, m, settings.bottom ? m : 0, m);
}
Bar::~Bar() {
    setSceneRoot(nullptr);
    scene.reset();
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}
void Bar::onFrameCallbackDone() {
    if (!presented) {
        presented = true;
        trace("bar_frame_callback", "output=%s", output_.c_str());
    }
    if (scene->moving)
        requestUpdate();
}
void Bar::pointer(const PointerEvent &e) { scene->pointer(e); }
void Bar::tick() {
    scene->sample(host.latestStatus);
    syncPinned();
    if (reveal.tickIdle(micros(), reduceMotion()))
        handleCollapse(true, "idle");
    scene->sync();
}
int Bar::timeoutMs() const {
    return reveal.timeoutMs(micros());
}
