#include "right_sidebar.h"
#include "cards.h"
#include "launcher_motion.h"
#include "style.h"
#include "core/ui_phase.h"
#include "ui/controls/glyph.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <optional>
#include <vector>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace std;
using namespace lazer;

namespace {
constexpr float kContentW = 400.f;
constexpr float kRailExpandedW = 170.f;
constexpr float kRailCollapsedW = 70.f;
constexpr float kHeaderH = 56.f;

struct SRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct PageDef {
    const char *key;
    const char *title;
    const char *icon;
};

constexpr array<PageDef, 6> kPages = {{
    {"notifications", "通知", "bell"},
    {"audio", "音频", "volume"},
    {"network", "网络", "wifi"},
    {"bluetooth", "蓝牙", "bluetooth"},
    {"battery", "电池", "battery-3"},
    {"calendar", "日历", "calendar"},
}};

int pageIndexOf(string_view key) {
    for (int i = 0; i < int(kPages.size()); ++i)
        if (kPages[i].key == key)
            return i;
    return 0;
}

string pctText(int n) { return n < 0 ? "—" : to_string(n) + "%"; }

string fmtDuration(int seconds) {
    if (seconds <= 0)
        return "—";
    int mins = (seconds + 30) / 60;
    int h = mins / 60, m = mins % 60;
    if (h > 0)
        return to_string(h) + "h " + to_string(m) + "m";
    return to_string(max(1, m)) + "m";
}

string fmtWatts(double w) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f W", w);
    return buf;
}

string volGlyph(bool muted, int volume) {
    if (muted || !volume)
        return "volume-3";
    return volume < 50 ? "volume-2" : "volume";
}

// NotificationCenterLogic.js staggerEase: 42ms lead-in, 42ms step per slot, 300ms OutCubic.
float staggerEase(float progress, int slot) {
    if (progress >= 1.f)
        return 1.f;
    if (progress <= 0.f)
        return 0.f;
    const int s = clamp(slot, 0, 6);
    const float start = 0.07f + float(s) * 0.07f;
    const float local = (progress - start) / 0.50f;
    if (local <= 0.f)
        return 0.f;
    if (local >= 1.f)
        return 1.f;
    const float inv = 1.f - local;
    return 1.f - inv * inv * inv;
}

struct SAction {
    enum Type {
        Close,
        ToggleRail,
        NavPage,
        NotifFilter,
        Dnd,
        MarkRead,
        ClearAll,
        NoticeCard,
        Device,
        Mute,
        Volume,
        StreamRoute,
        WifiToggle,
        WifiScan,
        WifiConnect,
        WifiDisconnect,
        WifiPwSubmit,
        WifiPwCancel,
        BtToggle,
        BtScan,
        BtDevice,
        LidToggle,
        CalPrev,
        CalToday,
        CalNext,
        CalSelectDay,
    } type = Close;
    int id = 0;
    Audio::Kind kind = Audio::Output;
    uint32_t device = 0;
    string key{};
    bool operator==(const SAction &) const = default;
};

struct SRegion {
    SRect rect{};
    SAction action{};
    Box *hover = nullptr;
    Node *overlay = nullptr;
    float radius = 0.f;
    bool inContent = true;
    Tween level{};
    Pulse pulse{};
    SliderTick slider{};
    Node *pressNode = nullptr;
    Tween pressT{};
    Box *toggleCapsule = nullptr;
    bool toggleChecked = false;
};

struct WaveSlot {
    Node *node = nullptr;
    float baseY = 0.f;
    int slot = 0;
};

struct RollDigit {
    Node *strip = nullptr;
    float digitH = 30.f;
    int target = 0;
    float current = 0.f, from = 0.f;
    long long start = 0;
    bool active = false;
};
} // namespace

struct RightSidebar::Impl {
    RightSidebar &self;
    Controls &host;
    wl_output *output = nullptr;
    zwlr_layer_surface_v1 *role = nullptr;
    Node root;
    Box *scrim = nullptr;
    Node *contentNode = nullptr;
    Node *railNode = nullptr;
    Node *scrollClip = nullptr;
    Node *scrollBody = nullptr;
    Box *scrollThumb = nullptr;
    Box *railMark = nullptr;
    Node *spinNode = nullptr;
    long long spinStart = 0;

    Look look{};
    Color panelBg{}, sectionBg{}, inkColor{}, secondary{}, accent{}, selectedFill{};
    vector<SRegion> regions;
    vector<WaveSlot> waveSlots;
    optional<SAction> highlight, pressed, flash, dragAction;
    SRect dragRect{};
    long long flashStart = 0;

    int pageIdx = 0;
    bool railExpanded = true;
    bool stickyOnly = false;
    int monthOffset = 0;
    string selectedDate;
    string wifiPromptSsid, wifiPassword;

    Tween reveal{}, railW{}, scrollT{}, waveT{};
    launcher::Trail railTrail{};
    float maxScroll = 0.f;
    float originX = 0.f, originY = 0.f;
    float px = -1.f, py = -1.f;
    uint32_t lastWheel = 0;
    long long clockDue = 0;
    gint64 lastClockSec = 0;
    RollDigit clockDigits[6]{};
    string clockDateKey;
    bool clockInit = false;

    bool closing = false, finished = false, dirty = true, moving = false, reduce = false;
    int waveSlotCounter = 0;

    Impl(RightSidebar &s, Controls &h, wl_output *out) : self(s), host(h), output(out) {
        railW.jump(kRailExpandedW);
        waveT.jump(1.f);
    }

    const Audio::Device *findAudio(Audio::Kind kind, uint32_t id) const {
        if (!host.audio)
            return nullptr;
        for (const auto &d : host.audio->devices)
            if (d.kind == kind && d.id == id)
                return &d;
        return nullptr;
    }

    Label *line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth, float size = 13.f,
                FontWeight weight = FontWeight::Normal, bool dim = false) {
        auto *l = label(parent, text, size, dim ? secondary : inkColor, weight);
        l->setMaxWidth(max(1.f, maxWidth));
        alignText(r, *l, x, cy);
        return l;
    }

    void glyph(Node &parent, Renderer &r, string_view name, float cx, float cy, float size, Color color) {
        auto *mark = child<Glyph>(parent);
        mark->setGlyph(name);
        mark->setGlyphSize(size);
        mark->setColor(color);
        mark->measure(r);
        mark->setPosition(round(cx - mark->width() / 2.f), round(cy - mark->height() / 2.f));
    }

    void addAction(Node &n, SRect rect, SAction a, float radius = 0.f, bool inContent = true) {
        auto *hover = box(n, look.hoverWash, radius);
        place(*hover, rect.x, rect.y, rect.w, rect.h);
        hover->setOpacity(0.f);
        rect.x += originX;
        rect.y += originY;
        SRegion reg{rect, std::move(a), hover, &n, radius, inContent};
        reg.pressT.jump(1.f);
        regions.push_back(std::move(reg));
    }

    Node *sectionBlock(Node &parent, Renderer &r, float y, float h, string_view title) {
        auto *sec = child<Node>(parent);
        place(*sec, 0.f, y, kContentW, h);
        place(*box(*sec, sectionBg, 0.f), 0.f, 0.f, kContentW, h);
        if (!title.empty()) {
            place(*box(*sec, accent, 0.f), 0.f, 10.f, 4.f, 16.f);
            line(*sec, r, title, 14.f, 18.f, kContentW - 28.f, 12.f, FontWeight::Bold, true);
        }
        waveSlots.push_back({sec, y, waveSlotCounter++});
        return sec;
    }

    void splitSliderRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                        string_view valueTxt, float frac, SAction act, int sliderVal, bool muted = false,
                        bool enabled = true) {
        place(*box(parent, look.face, 6.f), x, y, w, 52.f);
        const float contentW = max(1.f, w - 24.f);
        const float trackW = min(240.f, floor(contentW * 0.55f));
        const float labelMaxW = max(1.f, contentW - trackW - 8.f);
        auto *lbl = label(parent, labelTxt, 11.f, look.inactive, FontWeight::Normal);
        lbl->setMaxWidth(labelMaxW);
        alignText(r, *lbl, x + 12.f, y + 17.f);
        auto *val = label(parent, valueTxt, 14.f, muted ? secondary : inkColor, FontWeight::SemiBold);
        val->setMaxWidth(labelMaxW);
        alignText(r, *val, x + 12.f, y + 35.f);
        const float tx = x + w - 12.f - trackW;
        const float ty = y + 11.f;
        if (enabled)
            addAction(parent, {tx, ty, trackW, 30.f}, std::move(act), 4.f);
        auto *track = child<Node>(parent);
        place(*track, tx, ty, trackW, 30.f);
        track->setTransformOrigin(trackW / 2.f, 15.f);
        place(*box(*track, look.track, 4.f), 0.f, 0.f, trackW, 30.f);
        constexpr float rangePad = 8.f;
        const float fillW = rangePad + clamp(frac, 0.f, 1.f) * max(0.f, trackW - 2.f * rangePad);
        auto *fill = box(*track, muted ? secondary : accent, 4.f);
        place(*fill, 0.f, 0.f, fillW, 30.f);
        const float thumbX = clamp(fillW - 5.f, 0.f, max(0.f, trackW - 10.f));
        place(*box(*track, muted ? secondary : look.sliderThumb, 5.f), thumbX, 0.f, 10.f, 30.f);
        if (enabled)
            regions.back().slider = {track, fill, sliderVal};
    }

    void toggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt, bool checked,
                   SAction act, bool enabled = true) {
        auto *row = child<Node>(parent);
        place(*row, x, y, w, 44.f);
        row->setTransformOrigin(w / 2.f, 22.f);
        place(*box(*row, look.face, 6.f), 0.f, 0.f, w, 44.f);
        auto *capsule = box(*row, checked ? accent : look.track, 10.f);
        if (checked)
            capsule->setBorder(accent, 1.5f);
        place(*capsule, w - 12.f - 44.f, 12.f, 44.f, 20.f);
        if (enabled) {
            const float sx = originX, sy = originY;
            originX += x;
            originY += y;
            addAction(*row, {0.f, 0.f, w, 44.f}, std::move(act), 6.f);
            originX = sx;
            originY = sy;
            regions.back().pressNode = row;
            regions.back().toggleCapsule = capsule;
            regions.back().toggleChecked = checked;
        }
        line(*row, r, labelTxt, 12.f, 22.f, w - 76.f, 14.f, FontWeight::Normal, !enabled);
    }

    void actionButton(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                      string_view iconSvg, SAction act, bool active = false, bool enabled = true, bool busy = false) {
        auto *row = child<Node>(parent);
        place(*row, x, y, w, 40.f);
        row->setTransformOrigin(w / 2.f, 20.f);
        place(*box(*row, active ? selectedFill : look.face, 6.f), 0.f, 0.f, w, 40.f);
        if (enabled) {
            const float sx = originX, sy = originY;
            originX += x;
            originY += y;
            addAction(*row, {0.f, 0.f, w, 40.f}, std::move(act), 6.f);
            originX = sx;
            originY = sy;
            regions.back().pressNode = row;
        }
        auto *lbl = label(*row, labelTxt, 11.f, enabled ? inkColor : secondary, FontWeight::Bold);
        lbl->measure(r);
        const bool hasLead = busy || !iconSvg.empty();
        const float groupW = lbl->width() + (hasLead ? 20.f : 0.f);
        const float gx = round((w - groupW) / 2.f);
        if (busy) {
            auto *sp = child<Node>(*row);
            place(*sp, gx, 13.f, 14.f, 14.f);
            sp->setTransformOrigin(7.f, 7.f);
            auto *ringBg = box(*sp, transparent, 7.f);
            ringBg->setBorder(withAlpha(accent, .28f), 1.8f);
            place(*ringBg, 0.f, 0.f, 14.f, 14.f);
            place(*box(*sp, accent, 2.f), 5.f, 0.f, 4.f, 4.f);
            spinNode = sp;
            if (!spinStart)
                spinStart = micros();
        } else if (!iconSvg.empty()) {
            svg(*row, r, string(iconSvg), 14.f, enabled ? inkColor : secondary)->setPosition(gx, 13.f);
        }
        lbl->setPosition(gx + (hasLead ? 20.f : 0.f), round(20.f - lbl->height() / 2.f));
    }

    void selectableRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                       string_view stateTxt, bool selected, SAction act, optional<Color> stateColor = nullopt) {
        auto *row = child<Node>(parent);
        place(*row, x, y, w, 38.f);
        row->setTransformOrigin(w / 2.f, 19.f);
        place(*box(*row, selected ? selectedFill : look.face, 6.f), 0.f, 0.f, w, 38.f);
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*row, {0.f, 0.f, w, 38.f}, std::move(act), 6.f);
        originX = sx;
        originY = sy;
        regions.back().pressNode = row;
        float rightEdge = w - 12.f;
        if (selected) {
            svg(*row, r, "check.svg", 14.f, accent)->setPosition(round(rightEdge - 14.f), 12.f);
            rightEdge -= 20.f;
        }
        if (!stateTxt.empty()) {
            auto *st = label(*row, stateTxt, 11.f, stateColor.value_or(selected ? accent : secondary),
                             FontWeight::Normal);
            st->measure(r);
            st->setPosition(round(rightEdge - st->width()), round(19.f - st->height() / 2.f));
            rightEdge -= st->width() + 8.f;
        }
        line(*row, r, labelTxt, 12.f, 19.f, max(1.f, rightEdge - 12.f), 12.f, FontWeight::Bold);
    }

    void syncClockDigits(bool snap = false) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        const int h = g_date_time_get_hour(now);
        const int mi = g_date_time_get_minute(now);
        const int s = g_date_time_get_second(now);
        const int vals[6] = {h / 10, h % 10, mi / 10, mi % 10, s / 10, s % 10};
        const long long tnow = micros();
        for (int i = 0; i < 6; ++i) {
            auto &cd = clockDigits[i];
            if (snap || !clockInit || reduce) {
                cd.target = vals[i];
                cd.from = cd.current = float(vals[i]);
                cd.active = false;
            } else if (cd.target != vals[i]) {
                cd.from = cd.current;
                cd.target = vals[i];
                cd.start = tnow;
                cd.active = true;
            }
            if (cd.strip)
                cd.strip->setPosition(0.f, round(-cd.current * cd.digitH));
        }
        clockInit = true;
    }

    float buildNotifications(Node &body, Renderer &r) {
        auto &server = *host.notices;
        float y = 8.f;
        const float innerW = kContentW - 24.f;
        // Controls section: filter pills + DND + Mark Read / Clear
        {
            const float secH = 148.f;
            auto *sec = sectionBlock(body, r, y, secH, "控制");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            const float halfW = (innerW - 8.f) / 2.f;
            actionButton(*sec, r, 12.f, 34.f, halfW, "全部通知", "", {SAction::NotifFilter, 0}, !stickyOnly);
            actionButton(*sec, r, 12.f + halfW + 8.f, 34.f, halfW, "仅置顶", "", {SAction::NotifFilter, 1},
                         stickyOnly);
            toggleRow(*sec, r, 12.f, 82.f, innerW, "勿扰模式", server.dnd, {SAction::Dnd});
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }
        {
            const float secH = 56.f;
            auto *sec = sectionBlock(body, r, y, secH, "");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            const float halfW = (innerW - 8.f) / 2.f;
            actionButton(*sec, r, 12.f, 8.f, halfW, "全部已读", "check.svg", {SAction::MarkRead});
            actionButton(*sec, r, 12.f + halfW + 8.f, 8.f, halfW, "清空通知", "", {SAction::ClearAll});
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }
        // History cards
        vector<const Notices::Entry *> rows;
        for (bool pinned : {true, false}) {
            if (stickyOnly && !pinned)
                continue;
            for (const auto &n : server.history)
                if (n.sticky == pinned)
                    rows.push_back(&n);
        }
        if (rows.empty()) {
            auto *sec = sectionBlock(body, r, y, 100.f, "通知历史");
            glyph(*sec, r, "bell", kContentW / 2.f, 48.f, 24.f, secondary);
            alignText(r, *label(*sec, server.connected ? "暂无通知" : "通知服务不可用", 12.f, secondary),
                      kContentW / 2.f, 78.f, true);
            y += 108.f;
            return y;
        }
        float listH = 40.f;
        for (const auto *n : rows)
            listH += cardHeight(*n) + 6.f;
        auto *sec = sectionBlock(body, r, y, listH + 6.f, "通知历史");
        const float sx = originX, sy = originY;
        originX = 0.f;
        originY += y;
        float cy = 36.f;
        for (const auto *n : rows) {
            const float ch = cardHeight(*n);
            auto *cardNode = child<Node>(*sec);
            place(*cardNode, 12.f, cy, innerW, ch);
            renderCard(*cardNode, r, host.index, *n, innerW, look.light, [&](CardHit a) {
                addAction(*sec, {12.f + a.x, cy + a.y, a.w, a.h},
                          {SAction::NoticeCard, int(a.kind), Audio::Output, n->id, a.key}, 4.f);
            });
            if (n->unread)
                place(*box(*sec, accent, 4.f), 44.f, cy + 6.f, 8.f, 8.f);
            cy += ch + 6.f;
        }
        originX = sx;
        originY = sy;
        y += listH + 14.f;
        return y;
    }

    float buildAudio(Node &body, Renderer &r) {
        if (!host.audio) {
            auto *sec = sectionBlock(body, r, 8.f, 80.f, "音频");
            alignText(r, *label(*sec, "音频服务未启用", 12.f, secondary), kContentW / 2.f, 52.f, true);
            return 96.f;
        }
        auto &audio = *host.audio;
        const auto *activeSink = host.sink();
        const int masterVol = activeSink ? activeSink->volume : 0;
        const bool masterMuted = activeSink ? activeSink->muted : false;
        const float innerW = kContentW - 24.f;
        float y = 8.f;

        // Master volume + mute section
        {
            const float secH = 148.f;
            auto *sec = sectionBlock(body, r, y, secH, "主音量");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            splitSliderRow(*sec, r, 12.f, 36.f, innerW, "音量", pctText(masterVol),
                           clamp(masterVol / 150.f, 0.f, 1.f),
                           activeSink ? SAction{SAction::Volume, 0, activeSink->kind, activeSink->id}
                                      : SAction{SAction::Volume},
                           masterVol, masterMuted, activeSink && activeSink->volumeWritable);
            toggleRow(*sec, r, 12.f, 96.f, innerW, "静音", masterMuted,
                      activeSink ? SAction{SAction::Mute, 0, activeSink->kind, activeSink->id}
                                 : SAction{SAction::Mute},
                      activeSink != nullptr);
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }

        vector<const Audio::Device *> sinks, sources, streams;
        for (const auto &d : audio.devices) {
            if (d.kind == Audio::Output)
                sinks.push_back(&d);
            else if (d.kind == Audio::Input)
                sources.push_back(&d);
            else if (d.kind == Audio::Stream)
                streams.push_back(&d);
        }

        auto buildDeviceSection = [&](string_view title, const vector<const Audio::Device *> &list,
                                      string_view emptyMsg) {
            const float secH = list.empty() ? 72.f : (44.f + float(list.size()) * 44.f);
            auto *sec = sectionBlock(body, r, y, secH, title);
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            if (list.empty()) {
                alignText(r, *label(*sec, emptyMsg, 11.f, secondary), kContentW / 2.f, 52.f, true);
            } else {
                float cy = 36.f;
                for (const auto *d : list) {
                    selectableRow(*sec, r, 12.f, cy, innerW, d->title.empty() ? d->name : d->title,
                                  pctText(d->volume), d->active, {SAction::Device, 0, d->kind, d->id});
                    cy += 44.f;
                }
            }
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        };

        buildDeviceSection("输出设备", sinks, audio.connected ? "暂无输出设备" : "音频服务未连接");
        buildDeviceSection("输入设备", sources, "暂无输入设备");

        // Application streams mixer with per-app output route chip
        {
            const float secH = streams.empty() ? 72.f : (44.f + float(streams.size()) * 72.f);
            auto *sec = sectionBlock(body, r, y, secH, "应用音量");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            if (streams.empty()) {
                alignText(r, *label(*sec, "暂无应用音频流", 11.f, secondary), kContentW / 2.f, 52.f, true);
            } else {
                float cy = 36.f;
                for (const auto *d : streams) {
                    place(*box(*sec, look.face, 6.f), 12.f, cy, innerW, 66.f);
                    const bool canRoute = sinks.size() > 1;
                    string sinkLabel;
                    uint32_t nextSinkId = 0;
                    for (size_t si = 0; si < sinks.size(); ++si) {
                        if (sinks[si]->id == d->sinkId) {
                            sinkLabel = sinks[si]->title.empty() ? sinks[si]->name : sinks[si]->title;
                            if (canRoute)
                                nextSinkId = sinks[(si + 1) % sinks.size()]->id;
                            break;
                        }
                    }
                    if (canRoute && !nextSinkId && !sinks.empty())
                        nextSinkId = sinks.front()->id;
                    const float routeReserve = canRoute ? 104.f : 0.f;
                    line(*sec, r, d->title.empty() ? d->name : d->title, 54.f, cy + 16.f,
                         max(40.f, innerW - 116.f - routeReserve), 12.f, FontWeight::Bold);
                    if (canRoute) {
                        const float chipW = 96.f;
                        const float chipX = kContentW - 68.f - chipW;
                        place(*box(*sec, look.track, 4.f), chipX, cy + 6.f, chipW, 20.f);
                        addAction(*sec, {chipX, cy + 6.f, chipW, 20.f},
                                  {SAction::StreamRoute, int(nextSinkId), Audio::Stream, d->id}, 4.f);
                        line(*sec, r, sinkLabel.empty() ? "切换输出" : sinkLabel, chipX + 6.f, cy + 16.f,
                             chipW - 12.f, 10.f, FontWeight::SemiBold, true);
                    }
                    line(*sec, r, pctText(d->volume), kContentW - 62.f, cy + 16.f, 44.f, 11.f, FontWeight::SemiBold,
                         d->muted);
                    addAction(*sec, {16.f, cy + 12.f, 32.f, 42.f}, {SAction::Mute, 0, d->kind, d->id}, 4.f);
                    glyph(*sec, r, volGlyph(d->muted, d->volume), 32.f, cy + 33.f, 16.f,
                          d->muted ? secondary : inkColor);
                    const float slW = max(1.f, innerW - 56.f);
                    const float fillW = 8.f + clamp(d->volume / 150.f, 0.f, 1.f) * max(0.f, slW - 16.f);
                    if (d->volumeWritable)
                        addAction(*sec, {54.f, cy + 32.f, slW, 26.f}, {SAction::Volume, 0, d->kind, d->id}, 4.f);
                    auto *track = child<Node>(*sec);
                    place(*track, 54.f, cy + 32.f, slW, 26.f);
                    track->setTransformOrigin(slW / 2.f, 13.f);
                    place(*box(*track, look.track, 4.f), 0.f, 0.f, slW, 26.f);
                    auto *fill = box(*track, d->muted ? secondary : accent, 4.f);
                    place(*fill, 0.f, 0.f, fillW, 26.f);
                    place(*box(*track, d->muted ? secondary : look.sliderThumb, 5.f),
                          clamp(fillW - 5.f, 0.f, max(0.f, slW - 10.f)), 0.f, 10.f, 26.f);
                    if (d->volumeWritable)
                        regions.back().slider = {track, fill, d->volume};
                    cy += 72.f;
                }
            }
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }
        return y;
    }

    float buildNetwork(Node &body, Renderer &r) {
        const auto &n = host.devices.network;
        const bool wired = n.known ? n.ethernetConnected : host.status.network == "ethernet";
        const bool wifiOn = n.known ? n.wifiEnabled : host.status.network == "wifi";
        const bool wifiUp = n.known ? n.wifiConnected : host.status.network == "wifi";
        const float innerW = kContentW - 24.f;
        float y = 8.f;

        // Active link card
        if (wired || wifiUp || !n.ip.empty()) {
            const float secH = 98.f;
            auto *sec = sectionBlock(body, r, y, secH, "当前连接");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, 52.f);
            string title = wired          ? (n.ethernetName.empty() ? "有线已连接" : n.ethernetName)
                           : n.connecting ? ("正在连接 " + n.connectingTo)
                                          : (n.activeSsid.empty() ? "Wi-Fi 已连接" : n.activeSsid);
            string sub = !n.ip.empty() ? n.ip : (wired ? "以太网链路就绪" : ("信号 " + to_string(n.signal) + "%"));
            if (!n.reason.empty() && !n.connecting)
                sub = n.reason;
            line(*sec, r, title, 24.f, 52.f, innerW - 24.f, 13.f, FontWeight::Bold);
            auto *sl = label(*sec, sub, 11.f, secondary, FontWeight::Normal);
            sl->setFontFamily("monospace");
            sl->setMaxWidth(innerW - 24.f);
            alignText(r, *sl, 24.f, 72.f);
            y += secH + 8.f;
        }

        // Wi-Fi section
        {
            const float promptH = !wifiPromptSsid.empty() ? 56.f : 0.f;
            const float listH = wifiOn ? (n.networks.empty() ? 32.f : float(n.networks.size()) * 44.f) : 0.f;
            const float scanH = wifiOn ? 48.f : 0.f;
            const float secH = 44.f + 44.f + promptH + listH + scanH + 8.f;
            auto *sec = sectionBlock(body, r, y, secH, "Wi-Fi");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            float cy = 36.f;
            toggleRow(*sec, r, 12.f, cy, innerW, "Wi-Fi", wifiOn, {SAction::WifiToggle}, n.wifiAvailable || !n.known);
            cy += 52.f;
            if (!wifiPromptSsid.empty()) {
                auto *pwCard = box(*sec, look.face, 5.f);
                pwCard->setBorder(accent, 1.5f);
                place(*pwCard, 12.f, cy, innerW, 48.f);
                glyph(*sec, r, "lock", 28.f, cy + 24.f, 15.f, accent);
                string masked;
                for (size_t i = 0; i < wifiPassword.size(); ++i)
                    masked += "•";
                const bool emptyPw = masked.empty();
                line(*sec, r, emptyPw ? ("输入 " + wifiPromptSsid + " 密码…") : masked, 44.f, cy + 24.f, innerW - 116.f,
                     12.f, FontWeight::Normal, emptyPw);
                addAction(*sec, {kContentW - 80.f, cy + 8.f, 30.f, 32.f}, {SAction::WifiPwSubmit}, 4.f);
                svg(*sec, r, "check.svg", 14.f, emptyPw ? secondary : accent)->setPosition(kContentW - 72.f, cy + 17.f);
                addAction(*sec, {kContentW - 46.f, cy + 8.f, 30.f, 32.f}, {SAction::WifiPwCancel}, 4.f);
                glyph(*sec, r, "x", kContentW - 31.f, cy + 24.f, 14.f, secondary);
                cy += 56.f;
            }
            if (wifiOn) {
                if (n.networks.empty()) {
                    alignText(r, *label(*sec, n.scanning ? "正在扫描…" : "暂无可用无线网络", 11.f, secondary),
                              kContentW / 2.f, cy + 12.f, true);
                    cy += 32.f;
                } else {
                    for (const auto &net : n.networks) {
                        const string meta = (n.connecting && n.connectingTo == net.ssid)
                                                ? "连接中…"
                                                : (to_string(net.signal) + "%" +
                                                   (net.secured && !net.saved ? " · 加密" : ""));
                        selectableRow(*sec, r, 12.f, cy, innerW, net.ssid, meta, net.connected,
                                      {net.connected ? SAction::WifiDisconnect : SAction::WifiConnect,
                                       (net.secured && !net.saved) ? 1 : 0, Audio::Output, 0, net.ssid});
                        cy += 44.f;
                    }
                }
                actionButton(*sec, r, 12.f, cy + 2.f, innerW, n.scanning ? "正在扫描…" : "扫描设备", "search.svg",
                             {SAction::WifiScan}, n.scanning, true, n.scanning);
            }
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }

        // Wired section
        if (n.ethernetAvailable || wired) {
            const float secH = 98.f;
            auto *sec = sectionBlock(body, r, y, secH, "有线网络");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, 52.f);
            line(*sec, r, n.ethernetName.empty() ? "以太网" : n.ethernetName, 24.f, 52.f, innerW - 56.f, 12.f,
                 FontWeight::Bold);
            line(*sec, r, wired ? (n.ip.empty() ? "已连接" : n.ip) : "未插入网线", 24.f, 72.f, innerW - 24.f, 11.f,
                 FontWeight::Normal, true);
            glyph(*sec, r, "ethernet", kContentW - 28.f, 52.f, 16.f, wired ? accent : secondary);
            y += secH + 8.f;
        }
        return y;
    }

    float buildBluetooth(Node &body, Renderer &r) {
        const auto &bt = host.devices.bluetooth;
        const bool avail = bt.known ? bt.available : host.bluetoothState > 0;
        const bool on = bt.known ? bt.enabled : host.bluetoothState == 2;
        const float innerW = kContentW - 24.f;
        float y = 8.f;

        {
            const float secH = 92.f;
            auto *sec = sectionBlock(body, r, y, secH, "蓝牙开关");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            toggleRow(*sec, r, 12.f, 36.f, innerW, avail ? "蓝牙" : (bt.reason.empty() ? "无蓝牙适配器" : bt.reason),
                      avail && on, {SAction::BtToggle}, avail);
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }
        if (!avail || !on)
            return y;

        vector<const DeviceState::BtDevice *> pairedDevs, nearbyDevs;
        for (const auto &dev : bt.devices) {
            if (dev.connected || dev.paired)
                pairedDevs.push_back(&dev);
            else
                nearbyDevs.push_back(&dev);
        }

        auto buildBtList = [&](string_view title, const vector<const DeviceState::BtDevice *> &list,
                               string_view emptyMsg, bool withScanBtn) {
            const float listH = list.empty() ? 32.f : float(list.size()) * 44.f;
            const float secH = 40.f + listH + (withScanBtn ? 48.f : 4.f);
            auto *sec = sectionBlock(body, r, y, secH, title);
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            float cy = 36.f;
            if (list.empty()) {
                alignText(r, *label(*sec, emptyMsg, 11.f, secondary), kContentW / 2.f, cy + 12.f, true);
                cy += 32.f;
            } else {
                for (const auto *dev : list) {
                    string meta = dev->busy          ? "处理中"
                                  : dev->battery >= 0 ? pctText(dev->battery)
                                  : dev->paired       ? "已配对"
                                                      : "";
                    selectableRow(*sec, r, 12.f, cy, innerW, dev->name.empty() ? dev->address : dev->name, meta,
                                  dev->connected, {SAction::BtDevice, 0, Audio::Output, 0, dev->address});
                    cy += 44.f;
                }
            }
            if (withScanBtn)
                actionButton(*sec, r, 12.f, cy + 2.f, innerW, bt.scanning ? "正在扫描…" : "扫描设备", "search.svg",
                             {SAction::BtScan}, bt.scanning, true, bt.scanning);
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        };

        buildBtList("已配对设备", pairedDevs, "暂无已配对设备", false);
        buildBtList("附近设备", nearbyDevs, bt.scanning ? "正在扫描…" : "暂无附近设备", true);
        return y;
    }

    float buildBattery(Node &body, Renderer &r) {
        const auto &b = host.devices.battery;
        const bool useHost = b.known && b.available;
        const bool avail = useHost || host.status.battery >= 0;
        const bool ready = useHost ? b.ready : host.status.battery >= 0;
        const int pct = useHost ? b.percent : host.status.battery;
        const bool charging = useHost ? b.charging : host.status.charging;
        const bool full = useHost && b.full;
        const bool plugged = useHost && b.pluggedIn;
        const bool warn = useHost ? (b.low || b.critical) : (pct >= 0 && pct <= 20 && !charging);
        const Color amber = look.light ? hex("#966D12") : hex("#F0C078");
        const Color pink = hex("#FF6680");
        const Color stateColor = (charging || plugged) ? amber : warn ? pink : accent;
        const string stateText = !avail       ? "无电池"
                                 : !ready     ? "读取中"
                                 : charging   ? "充电中"
                                 : full       ? "已充满"
                                 : plugged    ? "已接电源"
                                 : b.critical ? "电量极低"
                                 : b.low      ? "电量低"
                                              : "使用电池";
        const bool showRate = avail && ready && !(full && b.rateW <= 0.05) && b.rateW > 0.05;
        const bool showTime = avail && ready && !full && b.timeSec > 0;
        const float innerW = kContentW - 24.f;
        float y = 8.f;

        {
            const float cardH =
                80.f + (showRate ? 22.f : 0.f) + (showTime ? 22.f : 0.f) + ((showRate || showTime) ? 14.f : 0.f);
            const float secH = 44.f + cardH;
            auto *sec = sectionBlock(body, r, y, secH, "电池状态");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, cardH);
            if (!avail) {
                line(*sec, r, b.reason.empty() ? "未检测到电池" : b.reason, 24.f, 68.f, innerW - 24.f, 13.f,
                     FontWeight::Normal, true);
            } else {
                auto *pctLbl = label(*sec, ready && pct >= 0 ? to_string(pct) + "%" : "—", 28.f,
                                     (charging || plugged) ? amber : warn ? pink : inkColor, FontWeight::Bold);
                pctLbl->setFontFamily("monospace");
                alignText(r, *pctLbl, 24.f, 62.f);
                auto *stLbl = label(*sec, stateText, 12.f, (charging || plugged) ? amber : warn ? pink : secondary,
                                    FontWeight::SemiBold);
                stLbl->measure(r);
                stLbl->setPosition(round(kContentW - 24.f - stLbl->width()), round(62.f - stLbl->height() / 2.f));
                place(*box(*sec, look.track, 4.f), 24.f, 88.f, innerW - 24.f, 8.f);
                float fillW = ready && pct >= 0 ? (innerW - 24.f) * clamp(pct / 100.f, 0.f, 1.f) : 0.f;
                if (fillW > 0.f)
                    place(*box(*sec, stateColor, 4.f), 24.f, 88.f, fillW, 8.f);
                float ty = 110.f;
                if (showRate || showTime) {
                    place(*box(*sec, withAlpha(secondary, .2f)), 24.f, ty - 4.f, innerW - 24.f, 1.f);
                    if (showRate) {
                        line(*sec, r, charging ? "充电功率" : "放电功率", 24.f, ty + 10.f, 140.f, 11.f,
                             FontWeight::Normal, true);
                        auto *v = label(*sec, fmtWatts(b.rateW), 11.f, inkColor, FontWeight::SemiBold);
                        v->setFontFamily("monospace");
                        v->measure(r);
                        v->setPosition(round(kContentW - 24.f - v->width()), round(ty + 10.f - v->height() / 2.f));
                        ty += 22.f;
                    }
                    if (showTime) {
                        line(*sec, r, charging ? "预计充满" : "预计剩余", 24.f, ty + 10.f, 140.f, 11.f,
                             FontWeight::Normal, true);
                        auto *v = label(*sec, fmtDuration(b.timeSec), 11.f, inkColor, FontWeight::SemiBold);
                        v->setFontFamily("monospace");
                        v->measure(r);
                        v->setPosition(round(kContentW - 24.f - v->width()), round(ty + 10.f - v->height() / 2.f));
                    }
                }
            }
            y += secH + 8.f;
        }
        {
            const float secH = 92.f;
            auto *sec = sectionBlock(body, r, y, secH, "电源策略");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            toggleRow(*sec, r, 12.f, 36.f, innerW,
                      b.lidAvailable ? (b.lidReason.empty() ? "合盖关屏不休眠" : b.lidReason) : "合盖策略不可用",
                      b.lidAvailable && b.lidEnabled, {SAction::LidToggle}, b.lidAvailable);
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }
        return y;
    }

    float buildCalendar(Node &body, Renderer &r) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        lastClockSec = g_date_time_to_unix(now);
        clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        auto dateKeyOf = [](int yr, int mo, int dy) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02d", yr, mo, dy);
            return string(buf);
        };
        const string todayKey = dateKeyOf(g_date_time_get_year(now), g_date_time_get_month(now),
                                          g_date_time_get_day_of_month(now));
        clockDateKey = todayKey;
        if (selectedDate.empty())
            selectedDate = todayKey;

        g_autoptr(GDateTime) month = g_date_time_add_months(now, monthOffset);
        int year = g_date_time_get_year(month), m = g_date_time_get_month(month);
        g_autoptr(GDateTime) start = g_date_time_new_local(year, m, 1, 12, 0, 0);
        int week = g_date_time_get_day_of_week(start) - 1;
        int daysInMonth = g_date_get_days_in_month(GDateMonth(m), year);
        int gridRows = (week + daysInMonth + 6) / 7;

        const auto &cal = host.calendar;
        const float innerW = kContentW - 24.f;
        float y = 8.f;

        // Section 1: Rolling clock hero
        {
            const float secH = 114.f;
            auto *sec = sectionBlock(body, r, y, secH, "本地时钟");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, 68.f);
            const float dSize = 24.f, dH = 30.f;
            auto *probe = label(*sec, "8", dSize, inkColor, FontWeight::Bold);
            probe->setFontFamily("monospace");
            probe->measure(r);
            const float dW = max(12.f, ceil(probe->width()));
            sec->removeChild(probe);
            float dx = 24.f;
            for (int i = 0; i < 6; ++i) {
                if (i == 2 || i == 4) {
                    auto *col = label(*sec, ":", dSize, inkColor, FontWeight::Bold);
                    col->setFontFamily("monospace");
                    alignText(r, *col, dx + 4.f, 58.f, true);
                    dx += 10.f;
                }
                auto *win = child<Node>(*sec);
                place(*win, dx, 43.f, dW, dH);
                win->setClipChildren(true);
                auto *strip = child<Node>(*win);
                place(*strip, 0.f, 0.f, dW, dH * 10.f);
                for (int n = 0; n < 10; ++n) {
                    auto *dl = label(*strip, to_string(n), dSize, inkColor, FontWeight::Bold);
                    dl->setFontFamily("monospace");
                    alignText(r, *dl, dW / 2.f, float(n) * dH + dH / 2.f, true);
                }
                clockDigits[i].strip = strip;
                clockDigits[i].digitH = dH;
                dx += dW;
            }
            syncClockDigits(!clockInit);
            const gint64 offMin = g_date_time_get_utc_offset(now) / (60LL * G_USEC_PER_SEC);
            char utcBuf[24];
            if (offMin % 60 == 0)
                snprintf(utcBuf, sizeof(utcBuf), "UTC%+lld", (long long)(offMin / 60));
            else
                snprintf(utcBuf, sizeof(utcBuf), "UTC%+.1f", double(offMin) / 60.0);
            auto *utcLbl = label(*sec, utcBuf, 11.f, accent, FontWeight::Bold);
            utcLbl->setFontFamily("monospace");
            utcLbl->measure(r);
            utcLbl->setPosition(round(kContentW - 24.f - utcLbl->width()), round(58.f - utcLbl->height() / 2.f));
            static constexpr const char *wkNames[] = {"星期一", "星期二", "星期三", "星期四", "星期五", "星期六",
                                                      "星期日"};
            int dow = clamp(g_date_time_get_day_of_week(now) - 1, 0, 6);
            line(*sec, r, todayKey + "  " + wkNames[dow], 24.f, 86.f, innerW - 24.f, 12.f, FontWeight::Normal, true);
            y += secH + 8.f;
        }

        // Section 2: Interactive month calendar
        {
            const float cellH = 34.f;
            const float cardH = 66.f + float(gridRows) * cellH + 10.f;
            const float secH = 44.f + cardH;
            auto *sec = sectionBlock(body, r, y, secH, "月历");
            const float sx = originX, sy = originY;
            originX = 0.f;
            originY += y;
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, cardH);
            const float gx0 = 20.f, step = (kContentW - 40.f) / 7.f;
            addAction(*sec, {18.f, 44.f, 30.f, 28.f}, {SAction::CalPrev}, 6.f);
            addAction(*sec, {kContentW - 48.f, 44.f, 30.f, 28.f}, {SAction::CalNext}, 6.f);
            addAction(*sec, {kContentW - 96.f, 44.f, 44.f, 28.f}, {SAction::CalToday}, 6.f);
            glyph(*sec, r, "chevron-left", 33.f, 58.f, 15.f, secondary);
            glyph(*sec, r, "chevron-right", kContentW - 33.f, 58.f, 15.f, secondary);
            alignText(r, *label(*sec, "今天", 12.f, accent, FontWeight::Bold), kContentW - 74.f, 58.f, true);
            auto *monLbl = label(*sec, to_string(year) + " 年 " + to_string(m) + " 月", 14.f, inkColor,
                                 FontWeight::Bold);
            monLbl->setFontFamily("monospace");
            alignText(r, *monLbl, 140.f, 58.f, true);
            float cx = gx0 + step / 2.f;
            int wki = 0;
            for (auto day : {"一", "二", "三", "四", "五", "六", "日"}) {
                alignText(r, *label(*sec, day, 11.f, wki >= 5 ? accent : secondary, FontWeight::SemiBold), cx, 86.f,
                          true);
                cx += step;
                ++wki;
            }
            for (int day = 1; day <= daysInMonth; ++day) {
                int a = week + day - 1;
                float x = gx0 + step * (a % 7 + .5f), cy = 112.f + cellH * (a / 7);
                const string dk = dateKeyOf(year, m, day);
                const bool isToday = dk == todayKey;
                const bool isSel = dk == selectedDate;
                const bool hasEv = ranges::any_of(cal.events, [&](const auto &e) { return e.date == dk; });
                if (isToday) {
                    place(*box(*sec, selectedFill, 4.f), x - 16.f, cy - 15.f, 32.f, 30.f);
                    place(*box(*sec, accent), x - 16.f, cy + 13.f, 32.f, 2.f);
                } else if (isSel) {
                    place(*box(*sec, withAlpha(accent, .18f), 4.f), x - 16.f, cy - 15.f, 32.f, 30.f);
                }
                addAction(*sec, {x - 16.f, cy - 15.f, 32.f, 30.f},
                          {SAction::CalSelectDay, 0, Audio::Output, 0, dk}, 4.f);
                alignText(r,
                          *label(*sec, to_string(day), 13.f, isToday ? inkColor : (a % 7 >= 5 ? accent : inkColor),
                                 isToday || isSel ? FontWeight::Bold : FontWeight::Normal),
                          x, cy - (hasEv ? 2.f : 0.f), true);
                if (hasEv)
                    place(*box(*sec, accent, 2.f), x - 2.f, cy + 9.f, 4.f, 4.f);
            }
            originX = sx;
            originY = sy;
            y += secH + 8.f;
        }

        // Section 3: Selected day agenda
        {
            vector<const CalendarState::Event *> dayEvents;
            for (const auto &ev : cal.events)
                if (ev.date == selectedDate)
                    dayEvents.push_back(&ev);
            const float cardH = dayEvents.empty() ? 48.f : (16.f + float(min<size_t>(dayEvents.size(), 6)) * 32.f);
            const float secH = 44.f + cardH;
            auto *sec = sectionBlock(body, r, y, secH, selectedDate + " 日程");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, cardH);
            if (dayEvents.empty()) {
                line(*sec, r, "当日无日程", 24.f, 60.f, innerW - 24.f, 12.f, FontWeight::Normal, true);
            } else {
                float ey = 44.f;
                for (size_t i = 0; i < min<size_t>(dayEvents.size(), 6); ++i) {
                    const auto *ev = dayEvents[i];
                    auto *tm = label(*sec, ev->time.empty() ? "全天" : ev->time, 11.f, secondary,
                                     FontWeight::SemiBold);
                    tm->setFontFamily("monospace");
                    alignText(r, *tm, 24.f, ey + 14.f);
                    line(*sec, r, ev->title, 76.f, ey + 14.f, innerW - 88.f, 12.f, FontWeight::Normal, ev->done);
                    ey += 32.f;
                }
            }
            y += secH + 8.f;
        }

        // Section 4: World clocks
        if (!cal.zones.empty()) {
            const size_t cnt = min<size_t>(cal.zones.size(), 4);
            const float cardH = 12.f + float(cnt) * 28.f;
            const float secH = 44.f + cardH;
            auto *sec = sectionBlock(body, r, y, secH, "世界时钟");
            place(*box(*sec, look.face, 6.f), 12.f, 36.f, innerW, cardH);
            float wy = 42.f;
            for (size_t i = 0; i < cnt; ++i) {
                string city = cal.zones[i];
                if (auto slash = city.rfind('/'); slash != string::npos)
                    city = city.substr(slash + 1);
                ranges::replace(city, '_', ' ');
                string formatted = "--:--";
                if (GTimeZone *tz = g_time_zone_new_identifier(cal.zones[i].c_str())) {
                    if (GDateTime *zt = g_date_time_new_now(tz)) {
                        g_autofree char *s = g_date_time_format(zt, "%H:%M");
                        if (s)
                            formatted = s;
                        g_date_time_unref(zt);
                    }
                    g_time_zone_unref(tz);
                }
                line(*sec, r, city, 24.f, wy + 13.f, innerW - 100.f, 12.f, FontWeight::Normal);
                auto *ztLbl = label(*sec, formatted, 13.f, inkColor, FontWeight::SemiBold);
                ztLbl->setFontFamily("monospace");
                ztLbl->measure(r);
                ztLbl->setPosition(round(kContentW - 24.f - ztLbl->width()), round(wy + 13.f - ztLbl->height() / 2.f));
                wy += 28.f;
            }
            y += secH + 8.f;
        }
        return y;
    }

    void rebuild(Renderer &r) {
        dirty = false;
        auto previous = std::move(regions);
        regions.clear();
        waveSlots.clear();
        waveSlotCounter = 0;
        if (scrim)
            root.removeChild(scrim);
        if (contentNode)
            root.removeChild(contentNode);
        if (railNode)
            root.removeChild(railNode);
        scrim = nullptr;
        contentNode = railNode = scrollClip = scrollBody = nullptr;
        scrollThumb = railMark = nullptr;
        spinNode = nullptr;
        for (auto &cd : clockDigits)
            cd.strip = nullptr;

        const float W = float(self.width()), H = float(self.height());
        if (W <= 0.f || H <= 0.f)
            return;
        root.setSize(W, H);

        look = host.hostLook.value_or(Look{});
        if (!host.hostLook) {
            look.light = host.light;
            if (look.light) {
                look.wash = lazer::accent;
                look.halo = rgba(std::lerp(lazer::accent.r, 1.f, .95f), std::lerp(lazer::accent.g, 1.f, .95f),
                                 std::lerp(lazer::accent.b, 1.f, .95f), 1.f);
                look.railInk = hex("#DDD8E6");
                look.section = hex("#F5F3F9");
                look.face = hex("#ECE8F2");
                look.track = hex("#DDD8E6");
                look.sliderThumb = hex("#654CD9");
                look.hoverWash = rgba(railInk.r, railInk.g, railInk.b, 0x14 / 255.f);
            }
            if (!host.config.flashGlow)
                look.halo = look.tickHalo = transparent;
            accent = lazer::accent;
            selectedFill = lazer::selectedFill;
            inkColor = host.light ? railInk : ink;
            secondary = host.light ? hex("#625D70") : muted;
        } else {
            accent = look.accent;
            selectedFill = look.selectedFill;
            inkColor = look.ink;
            secondary = look.muted;
        }
        reduce = look.reduce;
        sectionBg = look.section;
        panelBg = look.light ? blendColor(look.railInk, sectionBg, .60f) : look.surface;

        // 1. Scrim (z = 0)
        scrim = box(root, rgba(0.f, 0.f, 0.f, .32f));
        scrim->setZIndex(0);
        place(*scrim, 0.f, 0.f, W, H);

        // 2. Content column (z = 1, slides out from behind right rail)
        contentNode = child<Node>(root);
        contentNode->setZIndex(1);
        place(*contentNode, W - railW.current - kContentW, 0.f, kContentW, H);
        contentNode->setClipChildren(true);
        place(*box(*contentNode, panelBg), 0.f, 0.f, kContentW, H);

        // Content pinned header (56px, settingsRail)
        place(*box(*contentNode, look.railInk), 0.f, 0.f, kContentW, kHeaderH);
        glyph(*contentNode, r, kPages[pageIdx].icon, 24.f, kHeaderH / 2.f, 18.f, inkColor);
        line(*contentNode, r, kPages[pageIdx].title, 44.f, kHeaderH / 2.f, kContentW - 96.f, 16.f, FontWeight::Bold);
        originX = 0.f;
        originY = 0.f;
        addAction(*contentNode, {kContentW - 44.f, 12.f, 32.f, 32.f}, {SAction::Close}, 0.f, true);
        glyph(*contentNode, r, "x", kContentW - 28.f, kHeaderH / 2.f, 15.f, secondary);

        // Scrollable content body
        scrollClip = child<Node>(*contentNode);
        const float viewH = max(1.f, H - kHeaderH);
        place(*scrollClip, 0.f, kHeaderH, kContentW, viewH);
        scrollClip->setClipChildren(true);
        scrollBody = child<Node>(*scrollClip);
        originX = 0.f;
        originY = kHeaderH - scrollT.current;

        float totalLen = 0.f;
        switch (pageIdx) {
        case 0:
            totalLen = buildNotifications(*scrollBody, r);
            break;
        case 1:
            totalLen = buildAudio(*scrollBody, r);
            break;
        case 2:
            totalLen = buildNetwork(*scrollBody, r);
            break;
        case 3:
            totalLen = buildBluetooth(*scrollBody, r);
            break;
        case 4:
            totalLen = buildBattery(*scrollBody, r);
            break;
        case 5:
            totalLen = buildCalendar(*scrollBody, r);
            break;
        default:
            break;
        }
        maxScroll = max(0.f, totalLen - viewH);
        if (scrollT.to > maxScroll || scrollT.current > maxScroll)
            scrollT.jump(maxScroll);
        place(*scrollBody, 0.f, -scrollT.current, kContentW, max(viewH, totalLen));
        if (maxScroll > 0.f) {
            const float thumbH = max(24.f, viewH * viewH / max(1.f, totalLen));
            scrollThumb = box(*scrollClip, accent, 1.5f);
            place(*scrollThumb, kContentW - 3.f, (viewH - thumbH) * scrollT.current / maxScroll, 3.f, thumbH);
        }

        // 3. Right navigation rail (z = 2, anchored to right screen edge)
        const float rw = round(railW.current);
        railNode = child<Node>(root);
        railNode->setZIndex(2);
        place(*railNode, W - rw, 0.f, rw, H);
        railNode->setClipChildren(true);
        place(*box(*railNode, look.railInk), 0.f, 0.f, rw, H);

        originX = 0.f;
        originY = 0.f;
        addAction(*railNode, {0.f, 0.f, rw, kHeaderH}, {SAction::ToggleRail}, 0.f, false);
        glyph(*railNode, r, railExpanded ? "chevron-right" : "chevron-left", 35.f, kHeaderH / 2.f, 18.f, secondary);
        if (railExpanded)
            line(*railNode, r, "收起导航", 60.f, kHeaderH / 2.f, rw - 72.f, 13.f, FontWeight::Normal, true);

        const int unreadCount = int(ranges::count_if(host.notices->history, &Notices::Entry::unread));
        for (int i = 0; i < int(kPages.size()); ++i) {
            const float ny = kHeaderH + 8.f + float(i) * 48.f;
            const bool sel = i == pageIdx;
            if (sel)
                place(*box(*railNode, selectedFill, 0.f), 0.f, ny, rw, 44.f);
            addAction(*railNode, {0.f, ny, rw, 44.f}, {SAction::NavPage, i}, 0.f, false);
            glyph(*railNode, r, kPages[i].icon, 35.f, ny + 22.f, 18.f, sel ? accent : inkColor);
            if (i == 0 && unreadCount > 0) {
                place(*box(*railNode, accent, 4.f), 43.f, ny + 10.f, 8.f, 8.f);
            }
            if (railExpanded)
                line(*railNode, r, kPages[i].title, 60.f, ny + 22.f, rw - 76.f, 14.f,
                     sel ? FontWeight::Bold : FontWeight::Normal, !sel);
        }

        // Right-edge 4px TrailIndicator on the rail
        railTrail.pulse.mount(*railNode, look, 2.f, true);
        const float markTargetY = kHeaderH + 8.f + float(pageIdx) * 48.f + 8.f;
        railTrail.target(pageIdx, markTargetY, reduce);
        railMark = box(*railNode, accent, 2.f);
        railTrail.paint(*railMark, rw - 4.f, 28.f, 4.f, true, look.light);

        // Carry over hover / slider animations across live refreshes
        for (auto &old : previous) {
            if (!old.level.current && !old.level.to && !old.slider.track)
                continue;
            auto it = ranges::find(regions, old.action, &SRegion::action);
            if (it != regions.end()) {
                it->level = old.level;
                if (it->slider.track)
                    it->slider.follow(old.slider, reduce);
            }
        }
    }

    const SRegion *hit() const {
        if (!contentNode || !railNode)
            return nullptr;
        const float cx = contentNode->x(), rx = railNode->x();
        const float rw = railNode->width();
        const bool onRail = px >= rx && px < rx + rw && py >= 0.f && py < float(self.height());
        const bool onContent = !onRail && px >= cx && px < cx + kContentW && py >= 0.f && py < float(self.height());
        for (const auto &reg : regions) {
            if (reg.inContent && !onContent)
                continue;
            if (!reg.inContent && !onRail)
                continue;
            const float localX = reg.inContent ? (px - cx) : (px - rx);
            if (reg.inContent && reg.action.type != SAction::Close && py < kHeaderH)
                continue;
            if (reg.rect.contains(localX, py))
                return &reg;
        }
        return nullptr;
    }

    void prepare() {
        UiPhaseScope scope(UiPhase::Layout);
        reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
        const float revDur = max(1.f, settingsSlide * fabsf(reveal.to - reveal.from));
        moving = closing ? reveal.advance(revDur, reduce, Ease::InQuad)
                         : reveal.advance(revDur, reduce, Ease::OutQuint);
        if (railW.to != railW.current) {
            moving |= railW.advance(slowMs, reduce, Ease::OutQuint);
            dirty = true;
        }
        if (scrollT.to != scrollT.current) {
            moving |= scrollT.advance(scrollMs, reduce);
            dirty = true;
        }
        if (dirty)
            rebuild(self.renderTarget().renderer());
        if (!contentNode || !railNode)
            return;

        const float W = float(self.width());
        const float p = reveal.current;
        const float rw = round(railW.current);

        // Two-layer mirrored slide from right edge (NotificationCenterOverlay.qml):
        // Rail leads; content follows after a short head-start on open and retracts together on close.
        constexpr float delayFrac = 0.20f;
        const float cp = (reduce || closing) ? p : unit((p - delayFrac) / (1.f - delayFrac));
        const float railX = W - rw + (reduce ? 0.f : rw * (1.f - p));
        const float contentX = W - rw - kContentW + (reduce ? 0.f : (rw + kContentW) * (1.f - cp));

        if (scrim)
            scrim->setOpacity(p);
        railNode->setPosition(round(railX), 0.f);
        contentNode->setPosition(round(contentX), 0.f);

        // 600ms stagger wave on page switches (NotificationCenterLogic.js)
        if (waveT.current < 1.f) {
            moving |= waveT.advance(settingsSlide, reduce, Ease::OutCubic);
            for (const auto &ws : waveSlots) {
                const float e = staggerEase(waveT.current, ws.slot);
                const float dy = reduce ? 0.f : 24.f * (1.f - e);
                ws.node->setOpacity(e);
                ws.node->setPosition(0.f, round(ws.baseY + dy));
            }
        }

        if (railMark)
            moving |= railTrail.paint(*railMark, rw - 4.f, 28.f, 4.f, true, look.light);

        if (spinNode && !reduce) {
            const float angle = fmodf(elapsed(spinStart) * 0.001f, 1.f) * 6.2831853f;
            spinNode->setRotation(angle);
            moving = true;
        }

        if (pageIdx == 5) {
            for (auto &cd : clockDigits) {
                if (!cd.active)
                    continue;
                const float t = reduce ? 1.f : unit(elapsed(cd.start) / 180.f);
                cd.current = lerp(cd.from, float(cd.target), easeInOutQuad(t));
                if (cd.strip)
                    cd.strip->setPosition(0.f, round(-cd.current * cd.digitH));
                if (t >= 1.f) {
                    cd.current = float(cd.target);
                    cd.active = false;
                } else {
                    moving = true;
                }
            }
        }

        for (auto &reg : regions) {
            reg.level.target(highlight == reg.action ? 1.f : 0.f);
            moving |= reg.level.advance(fast, reduce);
            reg.hover->setOpacity(reg.level.current);
            if (reg.pressNode) {
                reg.pressT.target(!reduce && pressed == reg.action ? .985f : 1.f);
                moving |= reg.pressT.advance(fast, reduce);
                reg.pressNode->setScale(reg.pressT.current);
            }
            if (reg.toggleCapsule && !reg.toggleChecked) {
                if (reg.level.current > .01f)
                    reg.toggleCapsule->setBorder(withAlpha(accent, reg.level.current), 1.5f);
                else
                    reg.toggleCapsule->clearBorder();
            }
            if (reg.slider.track) {
                moving |= reg.slider.draw(reg.pulse, look, reduce || closing);
                continue;
            }
            if (!reduce && !closing && flash == reg.action && elapsed(flashStart) < clickFlashDuration) {
                if (!reg.pulse.wash)
                    reg.pulse.mount(*reg.overlay, look, reg.radius);
                reg.pulse.start = flashStart;
                moving |= reg.pulse.draw(reg.hover->x(), reg.hover->y(), reg.rect.w, reg.rect.h);
            } else if (reg.pulse.start) {
                reg.pulse.cancel();
            }
        }

        if (closing && !moving && reveal.current <= 0.001f)
            finished = true;
        self.requestRedraw();
    }

    void adjustSlider(const SAction &a, const SRect &r) {
        if (!contentNode)
            return;
        const float localX = px - contentNode->x();
        constexpr float rangePad = 8.f;
        const float frac = unit((localX - (r.x + rangePad)) / max(1.f, r.w - 2.f * rangePad));
        if (auto *d = findAudio(a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, lround(frac * 150.f));
    }

    void invoke(const SAction &a) {
        flash = a;
        flashStart = micros();
        self.requestUpdate();
        switch (a.type) {
        case SAction::Close:
            self.hide();
            break;
        case SAction::ToggleRail:
            railExpanded = !railExpanded;
            railW.target(railExpanded ? kRailExpandedW : kRailCollapsedW);
            self.requestUpdate();
            break;
        case SAction::NavPage:
            if (a.id >= 0 && a.id < int(kPages.size()) && a.id != pageIdx) {
                pageIdx = a.id;
                scrollT.jump(0.f);
                wifiPromptSsid.clear();
                wifiPassword.clear();
                clockInit = false;
                waveT.jump(reduce ? 1.f : 0.f);
                waveT.target(1.f);
                if (pageIdx == 1 && !host.audio)
                    host.audio = make_unique<Audio>();
                dirty = true;
                self.requestUpdate();
            }
            break;
        case SAction::NotifFilter:
            stickyOnly = a.id != 0;
            scrollT.jump(0.f);
            dirty = true;
            self.requestUpdate();
            break;
        case SAction::Dnd:
            host.notices->setDnd(!host.notices->dnd);
            break;
        case SAction::MarkRead:
            host.notices->markRead();
            break;
        case SAction::ClearAll:
            host.notices->clear();
            break;
        case SAction::NoticeCard:
            clickNotice(*host.notices, a.device, CardHit::Kind(a.id), a.key, true);
            break;
        case SAction::Device:
            if (host.audio)
                host.audio->setDefault(a.kind, a.device);
            break;
        case SAction::Mute:
            if (auto *d = findAudio(a.kind, a.device))
                host.audio->setMuted(a.kind, a.device, !d->muted);
            break;
        case SAction::Volume:
            break;
        case SAction::StreamRoute:
            if (host.audio && a.device && a.id > 0)
                host.audio->moveStream(a.device, uint32_t(a.id));
            break;
        case SAction::WifiToggle:
            if (host.standalone)
                host.standalone->toggleWifi();
            break;
        case SAction::WifiScan:
            if (host.standalone)
                host.standalone->scanWifi();
            break;
        case SAction::WifiConnect:
            if (a.id == 1 && !a.key.empty()) {
                wifiPromptSsid = a.key;
                wifiPassword.clear();
                dirty = true;
                self.requestUpdate();
                break;
            }
            if (host.standalone && !a.key.empty())
                host.standalone->connectWifi(a.key);
            break;
        case SAction::WifiDisconnect:
            if (host.standalone && !a.key.empty())
                host.standalone->disconnectWifi(a.key);
            break;
        case SAction::WifiPwSubmit:
            if (!wifiPromptSsid.empty() && !wifiPassword.empty()) {
                if (host.standalone)
                    host.standalone->connectWifi(wifiPromptSsid, wifiPassword);
                wifiPromptSsid.clear();
                wifiPassword.clear();
                dirty = true;
                self.requestUpdate();
            }
            break;
        case SAction::WifiPwCancel:
            wifiPromptSsid.clear();
            wifiPassword.clear();
            dirty = true;
            self.requestUpdate();
            break;
        case SAction::BtToggle:
            if (host.standalone)
                host.standalone->toggleBluetooth();
            break;
        case SAction::BtScan:
            if (host.standalone)
                host.standalone->scanBluetooth();
            break;
        case SAction::BtDevice:
            if (host.standalone && !a.key.empty())
                host.standalone->toggleBluetoothDevice(a.key);
            break;
        case SAction::LidToggle:
            if (host.standalone)
                host.standalone->toggleLid();
            break;
        case SAction::CalPrev:
        case SAction::CalNext:
        case SAction::CalToday:
            monthOffset =
                a.type == SAction::CalToday ? 0 : clamp(monthOffset + (a.type == SAction::CalPrev ? -1 : 1), -1200, 1200);
            if (a.type == SAction::CalToday)
                selectedDate.clear();
            dirty = true;
            self.requestUpdate();
            break;
        case SAction::CalSelectDay:
            if (!a.key.empty()) {
                selectedDate = a.key;
                dirty = true;
                self.requestUpdate();
            }
            break;
        }
    }
};

RightSidebar::RightSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target)
    : Surface(wayland), d(make_unique<Impl>(*this, host, target)) {
    setRenderContext(&context);
    setSceneRoot(&d->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { d->prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("sidebar_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
        refresh();
    });
    setScaleChangedCallback([this](float) { refresh(); });
}

RightSidebar::~RightSidebar() {
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (d->role)
        zwlr_layer_surface_v1_destroy(d->role);
}

bool RightSidebar::initialize() {
    if (!createWlSurface())
        return false;
    d->role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, d->output,
                                                    ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-sidebar");
    if (!d->role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<RightSidebar *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<RightSidebar *>(p)->d->finished = true; }};
    zwlr_layer_surface_v1_add_listener(d->role, &listener, this);
    zwlr_layer_surface_v1_set_size(d->role, 0, 0);
    zwlr_layer_surface_v1_set_anchor(d->role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                  ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                                  ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(d->role, -1);
    const int edge = d->host.config.height + d->host.config.margin;
    const bool bot = d->host.config.bottom;
    zwlr_layer_surface_v1_set_margin(d->role, bot ? 0 : edge, 0, bot ? edge : 0, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(d->role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    setRunning(true);
    return true;
}

wl_output *RightSidebar::targetOutput() const { return d->output; }
void RightSidebar::onFrameCallbackDone() {
    if (d->moving)
        requestUpdate();
}
bool RightSidebar::isClosing() const { return d->closing; }
bool RightSidebar::isFinished() const { return d->finished; }
string_view RightSidebar::activePage() const { return kPages[d->pageIdx].key; }
bool RightSidebar::isOpenPage(string_view page) const { return !d->closing && !d->finished && activePage() == page; }

void RightSidebar::open(string_view page) {
    d->pageIdx = pageIndexOf(page);
    if (d->pageIdx == 1 && !d->host.audio)
        d->host.audio = make_unique<Audio>();
    d->closing = d->finished = false;
    d->scrollT.jump(0.f);
    d->wifiPromptSsid.clear();
    d->wifiPassword.clear();
    d->clockInit = false;
    d->waveT.jump(1.f);
    d->reveal.jump(0.f);
    d->reveal.target(1.f);
    if (d->role && m_surface) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(d->role,
                                                         ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        wl_surface_set_input_region(m_surface, nullptr);
        wl_surface_commit(m_surface);
    }
    trace("sidebar_open", "page=%s", kPages[d->pageIdx].key);
    refresh();
}

void RightSidebar::selectPage(string_view page) {
    const int next = pageIndexOf(page);
    if (d->closing) {
        open(page);
        return;
    }
    if (next != d->pageIdx)
        d->invoke({SAction::NavPage, next});
}

void RightSidebar::hide() {
    if (d->closing)
        return;
    d->closing = true;
    d->dragAction.reset();
    d->pressed.reset();
    d->wifiPromptSsid.clear();
    d->wifiPassword.clear();
    if (d->role && m_surface) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(d->role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        setInputRegion({});
        wl_surface_commit(m_surface);
    }
    d->reveal.target(0.f);
    trace("sidebar_closing");
    requestUpdate();
}

void RightSidebar::refresh() {
    d->dirty = true;
    requestUpdate();
}

long long RightSidebar::due() const {
    if (!d->closing && d->pageIdx == 5 && d->clockDue)
        return d->clockDue;
    return 0;
}

void RightSidebar::tick() {
    if (!d->closing && d->pageIdx == 5 && d->clockDue && micros() >= d->clockDue) {
        gint64 sec = g_get_real_time() / G_USEC_PER_SEC;
        d->clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        if (sec != d->lastClockSec) {
            d->lastClockSec = sec;
            g_autoptr(GDateTime) now = g_date_time_new_now_local();
            char buf[16];
            snprintf(buf, sizeof(buf), "%04d-%02d-%02d", g_date_time_get_year(now), g_date_time_get_month(now),
                     g_date_time_get_day_of_month(now));
            if (d->clockDateKey != buf) {
                refresh();
            } else {
                d->syncClockDigits(false);
                requestUpdate();
            }
        }
    }
}

void RightSidebar::pointer(const PointerEvent &e) {
    using P = PointerEvent::Type;
    if (d->closing || d->finished)
        return;
    d->px = e.sx;
    d->py = e.sy;
    if (e.type == P::Leave) {
        d->px = d->py = -1.f;
        d->highlight.reset();
        d->pressed.reset();
        d->dragAction.reset();
        requestUpdate();
        return;
    }
    const auto *h = d->hit();
    if (e.type == P::Button && e.button == BTN_LEFT) {
        if (e.pressed) {
            const float leftEdge = d->contentNode ? d->contentNode->x() : float(width());
            if (d->px < leftEdge) {
                hide();
                return;
            }
            if (h) {
                d->pressed = h->action;
                if (h->action.type == SAction::Volume) {
                    d->dragAction = h->action;
                    d->dragRect = h->rect;
                    d->adjustSlider(h->action, h->rect);
                }
            }
        } else {
            if (d->dragAction)
                d->adjustSlider(*d->dragAction, d->dragRect);
            else if (h && d->pressed == h->action)
                d->invoke(h->action);
            d->dragAction.reset();
            d->pressed.reset();
        }
    } else if (d->dragAction && e.type == P::Motion) {
        d->adjustSlider(*d->dragAction, d->dragRect);
    } else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
        if (!delta || (e.time && e.time == d->lastWheel))
            return;
        d->lastWheel = e.time;
        if (h && h->action.type == SAction::Volume) {
            if (auto *dev = d->findAudio(h->action.kind, h->action.device); dev && dev->volumeWritable)
                d->host.audio->setVolume(h->action.kind, h->action.device,
                                         clamp(dev->volume + (delta > 0 ? -1 : 1) * d->host.config.volumeStep, 0, 150));
        } else {
            d->scrollT.target(clamp(d->scrollT.to + (delta > 0 ? 1.f : -1.f) * 80.f, 0.f, d->maxScroll));
        }
    }
    if (!d->dragAction) {
        const auto *nh = d->hit();
        d->highlight = nh ? optional(nh->action) : nullopt;
    }
    requestUpdate();
}

void RightSidebar::keyboard(const KeyboardEvent &e) {
    if (!e.pressed || d->closing || d->finished)
        return;
    if (!d->wifiPromptSsid.empty() && d->pageIdx == 2) {
        if (e.sym == XKB_KEY_Escape) {
            d->wifiPromptSsid.clear();
            d->wifiPassword.clear();
            refresh();
            return;
        }
        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
            d->invoke({SAction::WifiPwSubmit});
            return;
        }
        if (e.sym == XKB_KEY_BackSpace) {
            if (!d->wifiPassword.empty()) {
                while (!d->wifiPassword.empty() && (static_cast<unsigned char>(d->wifiPassword.back()) & 0xC0) == 0x80)
                    d->wifiPassword.pop_back();
                if (!d->wifiPassword.empty())
                    d->wifiPassword.pop_back();
                refresh();
            }
            return;
        }
        char utf8[16]{};
        int n = xkb_keysym_to_utf8(e.sym, utf8, sizeof(utf8));
        if (n > 1 && static_cast<unsigned char>(utf8[0]) >= 0x20 && utf8[0] != 0x7f && d->wifiPassword.size() < 128) {
            d->wifiPassword.append(utf8, size_t(n - 1));
            refresh();
        }
        return;
    }
    if (e.sym == XKB_KEY_Escape) {
        hide();
        return;
    }
    if (e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Down) {
        const int dir = e.sym == XKB_KEY_Up ? -1 : 1;
        const int next = (d->pageIdx + int(kPages.size()) + dir) % int(kPages.size());
        d->invoke({SAction::NavPage, next});
    }
}
