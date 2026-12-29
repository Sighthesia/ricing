#include "right_sidebar_impl.h"

using namespace std;
using namespace lazer;
using namespace sidebar;

namespace {
void renderHistoryNoticeCard(Node &parent, Renderer &r, AppIndex &index, const Notices::Entry &n, float w,
                             const Look &look, const function<void(SAction, SRect, float)> &addHit) {
    vector<CardHit> hits;
    renderCard(parent, r, index, n, w, look, [&](CardHit h) { hits.push_back(std::move(h)); });
    // Register Body first so Button and Close sit on top in hit order.
    for (auto kind : {CardHit::Body, CardHit::Button, CardHit::Close}) {
        for (const auto &h : hits) {
            if (h.kind != kind)
                continue;
            const SAction act = kind == CardHit::Close    ? SAction{SAction::NoticeDismiss, 0, Audio::Output, n.id}
                                : kind == CardHit::Button ? SAction{SAction::NoticeAction, 0, Audio::Output, n.id, h.key}
                                                          : SAction{SAction::NoticeRead, 0, Audio::Output, n.id};
            addHit(act, {h.x, h.y, h.w, h.h}, kind == CardHit::Button ? 4.f : lazer::cardRadius);
        }
    }
}

} // namespace

RightSidebar::Impl::Impl(RightSidebar &s, Controls &h, wl_output *out) : self(s), host(h), output(out) {
    loadSettings();
    railW.jump(railExpanded ? kRailExpandedW : kRailCollapsedW);
    waveT.jump(1.f);
    titleSwapT.jump(1.f);
    drawerT.jump(0.f);
    for (int i = 0; i < 6; ++i)
        railSubT[i].jump(i == pageIdx ? 1.f : 0.f);
    dndSlotT.jump(pageIdx == 0 ? 1.f : 0.f);
    clearSlotT.jump(pageIdx == 0 ? 1.f : 0.f);
    netScanSlotT.jump(pageIdx == 2 ? 1.f : 0.f);
    btScanSlotT.jump(pageIdx == 3 ? 1.f : 0.f);
    ensureCalendarNow();
}

void RightSidebar::Impl::loadSettings() {
    for (int i = 0; i < 6; ++i) {
        sectionOrders[i].clear();
        for (const auto &d : defaultSubSections(i))
            sectionOrders[i].push_back(d.key);
    }
    const auto snap = ConfigSnapshot::read();
    if (!snap.settings.data.contains("ui") || !snap.settings.data["ui"].is_object())
        return;
    const auto &ui = snap.settings.data["ui"];
    if (ui.contains("notificationCenterSidebarExpanded") && ui["notificationCenterSidebarExpanded"].is_boolean())
        railExpanded = ui["notificationCenterSidebarExpanded"].get<bool>();
    if (ui.contains("sidebarSectionLayoutJson") && ui["sidebarSectionLayoutJson"].is_string()) {
        auto parsed = nlohmann::json::parse(ui["sidebarSectionLayoutJson"].get<string>(), nullptr, false);
        if (parsed.is_object()) {
            for (int i = 0; i < 6; ++i) {
                const string pk = kPages[i].key;
                if (!parsed.contains(pk) || !parsed[pk].is_array())
                    continue;
                vector<string> defaults = sectionOrders[i];
                vector<string> merged;
                for (const auto &item : parsed[pk]) {
                    if (!item.is_string())
                        continue;
                    string k = item.get<string>();
                    if (ranges::find(defaults, k) != defaults.end() && ranges::find(merged, k) == merged.end())
                        merged.push_back(std::move(k));
                }
                for (const auto &k : defaults)
                    if (ranges::find(merged, k) == merged.end())
                        merged.push_back(k);
                sectionOrders[i] = std::move(merged);
            }
        }
    }
}

void RightSidebar::Impl::saveRailExpanded() {
    if (host.config.managed)
        return;
    bool exp = railExpanded;
    ConfigStore::update("settings", [exp](nlohmann::ordered_json &doc) {
        if (!doc.contains("ui") || !doc["ui"].is_object())
            doc["ui"] = nlohmann::ordered_json::object();
        doc["ui"]["notificationCenterSidebarExpanded"] = exp;
    });
}

void RightSidebar::Impl::saveSectionLayout() {
    if (host.config.managed)
        return;
    nlohmann::json obj = nlohmann::json::object();
    for (int i = 1; i < 6; ++i)
        obj[kPages[i].key] = sectionOrders[i];
    string serialized = obj.dump();
    ConfigStore::update("settings", [serialized](nlohmann::ordered_json &doc) {
        if (!doc.contains("ui") || !doc["ui"].is_object())
            doc["ui"] = nlohmann::ordered_json::object();
        doc["ui"]["sidebarSectionLayoutJson"] = serialized;
    });
}

void RightSidebar::Impl::ensureCalendarNow() {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (!now)
        return;
    if (viewYear <= 0 || viewMonth <= 0) {
        viewYear = g_date_time_get_year(now);
        viewMonth = g_date_time_get_month(now);
    }
    if (selectedDate.empty())
        selectedDate = lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                         g_date_time_get_day_of_month(now));
}

void RightSidebar::Impl::syncKeyboardMode() {
    syncEditor();
    if (!role || !self.wlSurface())
        return;
    const bool wantExclusive = !closing && activeField != TextField::None;
    const uint32_t mode = closing           ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE
                          : wantExclusive   ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                            : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
    if (keyboardExclusive != wantExclusive || closing) {
        keyboardExclusive = wantExclusive;
        zwlr_layer_surface_v1_set_keyboard_interactivity(role, mode);
        wl_surface_commit(self.wlSurface());
    }
}

void RightSidebar::Impl::syncInputRegion() {
    if (!self.wlSurface())
        return;
    const int W = int(self.width()), H = int(self.height());
    vector<InputRect> next;
    if (!closing && W > 0 && H > 0) {
        const float panelW = kContentW + railW.current;
        const int leftX = max(0, int(floor(float(W) - panelW)));
        next.push_back({leftX, 0, max(1, W - leftX), H});
    }
    if (next != lastInputRegion) {
        lastInputRegion = next;
        self.setInputRegion(next);
    }
}

const Audio::Device *RightSidebar::Impl::findAudio(Audio::Kind kind, uint32_t id) const {
    if (!host.audio)
        return nullptr;
    for (const auto &d : host.audio->devices)
        if (d.kind == kind && d.id == id)
            return &d;
    return nullptr;
}

const Audio::Card *RightSidebar::Impl::findBtCard(string_view btAddr) const {
    if (!host.audio || btAddr.empty())
        return nullptr;
    string upper;
    upper.reserve(btAddr.size());
    for (char c : btAddr)
        upper.push_back(char(toupper(static_cast<unsigned char>(c))));
    for (const auto &c : host.audio->cards) {
        if (c.isBluetooth && !c.btAddress.empty() && c.btAddress == upper)
            return &c;
    }
    return nullptr;
}

int RightSidebar::Impl::todayPendingEventCount() const {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (!now)
        return 0;
    const string tk = lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                        g_date_time_get_day_of_month(now));
    if (host.calendarStore)
        return host.calendarStore->pendingCountForDate(tk);
    int n = 0;
    for (const auto &e : host.calendar.events)
        if (e.date == tk && !e.done)
            ++n;
    return n;
}

vector<CalendarState::Event> RightSidebar::Impl::eventsForDate(string_view dk) const {
    if (host.calendarStore)
        return host.calendarStore->eventsForDate(dk);
    vector<CalendarState::Event> out;
    for (const auto &e : host.calendar.events)
        if (e.date == dk)
            out.push_back(e);
    return out;
}

bool RightSidebar::Impl::hasEventsOnDate(string_view dk) const {
    if (host.calendarStore)
        return host.calendarStore->hasEventsOnDate(dk);
    return ranges::any_of(host.calendar.events, [&](const auto &e) { return e.date == dk; });
}

vector<string> RightSidebar::Impl::worldClockZones() const {
    if (host.calendarStore)
        return host.calendarStore->worldClockZones;
    return host.calendar.zones;
}

Label *RightSidebar::Impl::line(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth,
                                float size, FontWeight weight, bool dim, optional<Color> customColor) {
    auto *l = label(parent, text, size, customColor.value_or(dim ? secondary : inkColor), weight);
    l->setMaxWidth(max(1.f, maxWidth));
    alignText(r, *l, x, cy);
    return l;
}

Label *RightSidebar::Impl::monoLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth,
                                    float size, FontWeight weight, bool dim, optional<Color> customColor,
                                    bool rightAlign) {
    auto *l = label(parent, text, size, customColor.value_or(dim ? secondary : inkColor), weight);
    l->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
    l->setMaxWidth(max(1.f, maxWidth));
    l->measure(r);
    const float lx = rightAlign ? round(x - l->width()) : round(x);
    l->setPosition(lx, round(cy - l->height() / 2.f));
    return l;
}

void RightSidebar::Impl::glyph(Node &parent, Renderer &r, string_view name, float cx, float cy, float size,
                               Color color) {
    auto *mark = child<Glyph>(parent);
    mark->setGlyph(name);
    mark->setGlyphSize(size);
    mark->setColor(color);
    mark->measure(r);
    mark->setPosition(round(cx - mark->width() / 2.f), round(cy - mark->height() / 2.f));
}

void RightSidebar::Impl::addAction(Node &n, SRect rect, SAction a, float radius, SRegion::Layer layer) {
    auto *hover = box(n, actionHover, radius);
    place(*hover, rect.x, rect.y, rect.w, rect.h);
    hover->setOpacity(0.f);
    rect.x += originX;
    rect.y += originY;
    SRegion reg{rect, std::move(a), hover, &n, radius, layer};
    reg.pressT.jump(1.f);
    regions.push_back(std::move(reg));
}

void RightSidebar::Impl::addSpinner(Node &parent, float x, float y, float size) {
    auto *sp = child<Node>(parent);
    place(*sp, x, y, size, size);
    sp->setTransformOrigin(size / 2.f, size / 2.f);
    auto *ringBg = box(*sp, transparent, size / 2.f);
    ringBg->setBorder(withAlpha(accent, .28f), 1.8f);
    place(*ringBg, 0.f, 0.f, size, size);
    const float dot = max(3.f, round(size * 0.28f));
    place(*box(*sp, accent, dot / 2.f), round((size - dot) / 2.f), 0.f, dot, dot);
    spinNodes.push_back(sp);
    if (!spinStart)
        spinStart = micros();
}

void RightSidebar::Impl::registerWave(Node *node, float x, float y) {
    waveSlots.push_back({node, x, y, waveSlotCounter++});
}

RightSidebar::Impl::SectionBuild RightSidebar::Impl::beginSection(Node &parent, Renderer &r, float y, string_view key,
                                                                  string_view title, string_view iconRel,
                                                                  string_view summary, optional<Color> summaryCol,
                                                                  bool summaryMono, bool draggable) {
    auto &st = sectionStates[pageIdx][string(key)];
    const bool expanded = st.expanded;
    const bool isDragging = reorder.dragging && !reorder.fromRail && reorder.page == pageIdx && reorder.key == key;

    auto *sec = child<Node>(parent);
    place(*sec, kSectionSurfaceX, y, kSectionSurfaceW, kSectionHeaderH);
    if (isDragging) {
        sec->setZIndex(20);
        sec->setOpacity(0.94f);
    }

    // Unified square-edged full-bleed category surface matching LazerSettingsSection.
    auto *surf = box(*sec, sectionBg, 0.f);
    if (isDragging)
        surf->setBorder(accent, 1.f);
    place(*surf, 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);

    // Full-width category header directly on the section surface, matching
    // the left settings panel's section header (typo/geometry shared tokens).
    const float savedOx = originX, savedOy = originY;
    originX = kSectionSurfaceX;
    originY = savedOy + y;

    if (isDragging)
        place(*box(*sec, selectedFill, 0.f), 0.f, 0.f, kSectionSurfaceW, kSectionHeaderH);
    addAction(*sec, {0.f, 0.f, kSectionSurfaceW, kSectionHeaderH},
              {SAction::SectionHeader, draggable ? 1 : 0, Audio::Output, 0, string(key)}, 0.f, SRegion::Content);

    // Category icon centered vertically, followed by the 16px DemiBold title.
    if (!iconRel.empty()) {
        sidebarSvg(*sec, r, iconRel, sectionHeaderIconSize, (expanded || isDragging) ? accent : secondary)
            ->setPosition(sectionHeaderInset, round((kSectionHeaderH - sectionHeaderIconSize) / 2.f));
    }

    // Right-side 2x3 grip dots
    float rightEdge = kSectionSurfaceW - 2.f;
    if (draggable) {
        const float gx0 = kSectionSurfaceW - 2.f - 15.f;
        const float gy0 = round((kSectionHeaderH - 10.f) / 2.f);
        const Color dotCol = withAlpha(isDragging ? accent : secondary, isDragging ? 1.f : 0.42f);
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 2; ++col)
                place(*box(*sec, dotCol, 1.f), gx0 + float(col) * 4.f, gy0 + float(row) * 4.f, 2.f, 2.f);
        rightEdge -= 24.f;
    } else {
        rightEdge -= 6.f;
    }

    // Rotating 14x14 chevron-down
    constexpr float chevSize = 14.f;
    const float chevX = rightEdge - chevSize - 2.f;
    auto *chevWrap = child<Node>(*sec);
    place(*chevWrap, chevX, round((kSectionHeaderH - chevSize) / 2.f), chevSize, chevSize);
    chevWrap->setTransformOrigin(7.f, 7.f);
    chevWrap->setRotation(st.chevronT.current * -1.5707963f);
    svg(*chevWrap, r, "chevron-down.svg", chevSize, secondary)->setPosition(0.f, 0.f);
    rightEdge = chevX - 8.f;

    // Optional right-aligned summary readout
    if (!summary.empty()) {
        auto *sl = label(*sec, summary, 11.f, summaryCol.value_or(secondary), FontWeight::Normal);
        if (summaryMono)
            sl->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
        sl->setMaxWidth(136.f);
        sl->measure(r);
        sl->setPosition(round(rightEdge - sl->width()), round(kSectionHeaderH / 2.f - sl->height() / 2.f));
        rightEdge -= sl->width() + 8.f;
    }

    // Title (16px DemiBold)
    const float titleX = iconRel.empty() ? sectionHeaderInset : sectionHeaderTitleX;
    line(*sec, r, title, titleX, kSectionHeaderH / 2.f, max(1.f, rightEdge - titleX), sectionHeaderTitleSize,
         FontWeight::SemiBold, !(expanded || isDragging));

    // Whole-block rail-jump flash deferred to finishSection so shared Pulse sizes to totalH.

    // Body drawer
    auto *drawer = child<Node>(*sec);
    place(*drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, 0.f);
    drawer->setClipChildren(true);
    auto *body = child<Node>(*drawer);
    place(*body, kSectionX + 10.f, 8.f, kSectionW - 20.f, 0.f);

    originX = kSectionX + 10.f;
    originY = savedOy + y + kSectionHeaderH + 8.f;

    SectionBuild sb{sec, drawer, body, string(key), y, st.openT.current, savedOx, savedOy};
    return sb;
}

float RightSidebar::Impl::finishSection(SectionBuild &sb, float bodyContentH, float /*viewH*/) {
    auto &st = sectionStates[pageIdx][sb.key];
    const float fullDrawerH = bodyContentH > 0.f ? (bodyContentH + 18.f) : 0.f;
    const float drawerH = round(fullDrawerH * clamp(sb.openFrac, 0.f, 1.f));
    const float totalH = kSectionHeaderH + drawerH;

    // Resize outer section node, background rect, and optional jump-flash overlay
    sb.sec->setSize(kSectionSurfaceW, totalH);
    if (!sb.sec->children().empty())
        sb.sec->children().front()->setSize(kSectionSurfaceW, totalH);
    for (const auto &ch : sb.sec->children()) {
        if (ch->zIndex() == 10)
            ch->setSize(kSectionSurfaceW, totalH);
    }
    if (!reduce && st.flashStart && elapsed(st.flashStart) < clickFlashDuration) {
        Pulse p;
        p.mount(*sb.sec, look, 0.f);
        p.bleed->setZIndex(10);
        p.wash->setZIndex(10);
        p.start = st.flashStart;
        if (!p.draw(0.f, 0.f, kSectionSurfaceW, totalH))
            st.flashStart = 0;
    } else {
        st.flashStart = 0;
    }
    sb.drawer->setSize(kSectionSurfaceW, drawerH);
    sb.drawer->setVisible(drawerH > 0.5f);
    sb.body->setSize(kSectionW - 20.f, bodyContentH);

    // If collapsed, drop hit regions that were registered inside the hidden drawer body
    if (!st.expanded || drawerH < 4.f) {
        const float cutY = sb.savedOy + sb.topY + kSectionHeaderH;
        erase_if(regions, [&](const SRegion &reg) {
            return reg.layer == SRegion::Content && reg.rect.y >= cutY && reg.action.type != SAction::SectionHeader &&
                   reg.action.type != SAction::SectionGrip;
        });
    }

    sectionMetrics.push_back({sb.key, st.expanded, sb.topY, sb.topY + totalH, sb.topY + kSectionHeaderH / 2.f});
    registerWave(sb.sec, kSectionSurfaceX, sb.topY);

    originX = sb.savedOx;
    originY = sb.savedOy;
    return sb.topY + totalH + kSectionGap;
}

void RightSidebar::Impl::splitSliderRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                        string_view valueTxt, float frac, SAction act, int sliderVal, bool muted,
                                        bool enabled, SRegion::Layer layer) {
    auto *card = box(parent, cardBg, 6.f);
    place(*card, x, y, w, 52.f);
    if (!enabled)
        card->setOpacity(0.55f);
    const float contentW = max(1.f, w - 24.f);
    const float trackW = min(210.f, floor(contentW * 0.54f));
    const float labelMaxW = max(1.f, contentW - trackW - 8.f);
    auto *lbl = label(parent, labelTxt, 11.f, look.inactive, FontWeight::Normal);
    lbl->setMaxWidth(labelMaxW);
    alignText(r, *lbl, x + 12.f, y + 17.f);
    auto *val = label(parent, valueTxt, 14.f, (muted || !enabled) ? secondary : inkColor, FontWeight::SemiBold);
    val->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
    val->setMaxWidth(labelMaxW);
    alignText(r, *val, x + 12.f, y + 35.f);
    const float tx = x + w - 12.f - trackW;
    const float ty = y + 11.f;
    if (enabled)
        addAction(parent, {tx, ty, trackW, 30.f}, std::move(act), 4.f, layer);
    auto *track = child<Node>(parent);
    place(*track, tx, ty, trackW, 30.f);
    track->setTransformOrigin(trackW / 2.f, 15.f);
    if (!enabled)
        track->setOpacity(0.5f);
    place(*box(*track, look.track, 4.f), 0.f, 0.f, trackW, 30.f);
    constexpr float rangePad = 8.f;
    const float fillW = rangePad + clamp(frac, 0.f, 1.f) * max(0.f, trackW - 2.f * rangePad);
    auto *fill = box(*track, (muted || !enabled) ? secondary : accent, 4.f);
    place(*fill, 0.f, 0.f, fillW, 30.f);
    const float thumbX = clamp(fillW - 5.f, 0.f, max(0.f, trackW - 10.f));
    place(*box(*track, (muted || !enabled) ? secondary : look.sliderThumb, 5.f), thumbX, 0.f, 10.f, 30.f);
    if (enabled)
        regions.back().slider = {track, fill, sliderVal};
}

Box *RightSidebar::Impl::switchTrack(Node &row, float w, float y, bool checked) {
    auto *track = box(row, checked ? accent : look.toggleOff, 10.f);
    place(*track, w - 56.f, y, 44.f, 20.f);
    place(*box(row, checked ? look.onPrimary : secondary, 7.f), w - (checked ? 29.f : 53.f), y + 3.f, 14.f, 14.f);
    return track;
}

void RightSidebar::Impl::toggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                   bool checked, SAction act, bool enabled, SRegion::Layer layer) {
    auto *row = child<Node>(parent);
    place(*row, x, y, w, 44.f);
    row->setTransformOrigin(w / 2.f, 22.f);
    if (!enabled)
        row->setOpacity(0.55f);
    place(*box(*row, cardBg, 6.f), 0.f, 0.f, w, 44.f);
    auto *capsule = switchTrack(*row, w, 12.f, checked);
    if (enabled) {
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*row, {0.f, 0.f, w, 44.f}, std::move(act), 6.f, layer);
        originX = sx;
        originY = sy;
        regions.back().pressNode = row;
        regions.back().toggleCapsule = capsule;
        regions.back().toggleChecked = checked;
    }
    line(*row, r, labelTxt, 12.f, 22.f, w - 76.f, 13.f, FontWeight::Normal, !enabled);
}

void RightSidebar::Impl::twoLineToggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view titleTxt,
                                          string_view subTxt, bool checked, SAction act, bool enabled,
                                          SRegion::Layer layer) {
    auto *row = child<Node>(parent);
    place(*row, x, y, w, 48.f);
    row->setTransformOrigin(w / 2.f, 24.f);
    if (!enabled)
        row->setOpacity(0.55f);
    place(*box(*row, cardBg, 6.f), 0.f, 0.f, w, 48.f);
    auto *capsule = switchTrack(*row, w, 14.f, checked);
    if (enabled) {
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*row, {0.f, 0.f, w, 48.f}, std::move(act), 6.f, layer);
        originX = sx;
        originY = sy;
        regions.back().pressNode = row;
        regions.back().toggleCapsule = capsule;
        regions.back().toggleChecked = checked;
    }
    line(*row, r, titleTxt, 12.f, 17.f, w - 76.f, 12.f, FontWeight::Normal, !enabled);
    line(*row, r, subTxt, 12.f, 33.f, w - 76.f, 10.f, FontWeight::Normal, true);
}

void RightSidebar::Impl::actionButton(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                      string_view iconSvg, SAction act, bool active, bool enabled, bool busy,
                                      bool danger, SRegion::Layer layer) {
    auto *row = child<Node>(parent);
    place(*row, x, y, w, 38.f);
    row->setTransformOrigin(w / 2.f, 19.f);
    if (!enabled)
        row->setOpacity(0.5f);
    const bool selected = active && act.type == SAction::ProfileMethodSet;
    const bool primary = active && enabled && !danger && !selected;
    const Color fill = danger ? blendColor(look.controlSurface, errorCol, .10f)
                              : selected ? selectedFill : primary ? accent : actionBg;
    auto *bg = box(*row, fill, 5.f);
    place(*bg, 0.f, 0.f, w, 38.f);
    if (enabled) {
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*row, {0.f, 0.f, w, 38.f}, std::move(act), 5.f, layer);
        originX = sx;
        originY = sy;
        regions.back().pressNode = row;
        if (primary)
            regions.back().hover->setFill(primaryHover);
    }
    const Color fg = danger ? errorCol : primary ? look.onPrimary : enabled ? inkColor : secondary;
    auto *lbl = label(*row, labelTxt, 12.f, fg, FontWeight::Bold);
    lbl->setMaxWidth(max(1.f, w - (iconSvg.empty() && !busy ? 12.f : 34.f)));
    lbl->measure(r);
    const bool hasLead = busy || !iconSvg.empty();
    const float groupW = lbl->width() + (hasLead ? 20.f : 0.f);
    const float gx = round((w - groupW) / 2.f);
    if (busy) {
        addSpinner(*row, gx, 12.f, 14.f);
    } else if (!iconSvg.empty()) {
        sidebarSvg(*row, r, iconSvg, 14.f, fg)->setPosition(gx, 12.f);
    }
    lbl->setPosition(gx + (hasLead ? 20.f : 0.f), round(19.f - lbl->height() / 2.f));
}

void RightSidebar::Impl::selectableRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                       string_view stateTxt, bool selected, SAction act, optional<Color> stateColor,
                                       SRegion::Layer layer) {
    auto *row = child<Node>(parent);
    place(*row, x, y, w, 36.f);
    row->setTransformOrigin(w / 2.f, 18.f);
    place(*box(*row, selected ? selectedFill : cardBg, 6.f), 0.f, 0.f, w, 36.f);
    const float sx = originX, sy = originY;
    originX += x;
    originY += y;
    addAction(*row, {0.f, 0.f, w, 36.f}, std::move(act), 6.f, layer);
    originX = sx;
    originY = sy;
    regions.back().pressNode = row;
    float rightEdge = w - 12.f;
    if (selected) {
        svg(*row, r, "check.svg", 14.f, accent)->setPosition(round(rightEdge - 14.f), 11.f);
        rightEdge -= 20.f;
    }
    if (!stateTxt.empty()) {
        auto *st = label(*row, stateTxt, 11.f, stateColor.value_or(selected ? accent : secondary), FontWeight::Normal);
        st->measure(r);
        st->setPosition(round(rightEdge - st->width()), round(18.f - st->height() / 2.f));
        rightEdge -= st->width() + 8.f;
    }
    line(*row, r, labelTxt, 12.f, 18.f, max(1.f, rightEdge - 12.f), 12.f,
         selected ? FontWeight::Bold : FontWeight::Normal);
}

static bool validEventTime(string_view time) {
    if (time.empty())
        return true;
    if (time.size() != 5 && time.size() != 8)
        return false;
    auto pair = [&](size_t i, int limit) {
        return g_ascii_isdigit(time[i]) && g_ascii_isdigit(time[i + 1]) &&
               (time[i] - '0') * 10 + time[i + 1] - '0' < limit;
    };
    return pair(0, 24) && time[2] == ':' && pair(3, 60) &&
           (time.size() == 5 || (time[5] == ':' && pair(6, 60)));
}

bool RightSidebar::Impl::profileChanged() const {
    for (const auto &sp : host.devices.network.savedProfiles)
        if (sp.uuid == editProfileUuid)
            return editProfileAuto != sp.autoconnect || editProfileMethod != (sp.ip4Method.empty() ? "auto" : sp.ip4Method) ||
                   editProfileAddrs != sp.addresses || editProfileGateway != sp.gateway || editProfileDns != sp.dns;
    return false;
}

bool RightSidebar::Impl::canAddEvent() const {
    return newEventTitle.find_first_not_of(" \t\r\n") != string::npos && validEventTime(newEventTime);
}

bool RightSidebar::Impl::validSubscription() const {
    if (!ticktickNewUrl.starts_with("https://") && !ticktickNewUrl.starts_with("http://"))
        return false;
    g_autoptr(GUri) uri = g_uri_parse(ticktickNewUrl.c_str(), G_URI_FLAGS_NONE, nullptr);
    return uri && g_uri_get_host(uri) && *g_uri_get_host(uri);
}

void RightSidebar::Impl::textFieldRow(Node &parent, Renderer &r, float x, float y, float w, TextField field,
                                      string_view value, string_view placeholder, bool secret, SRegion::Layer layer) {
    const bool focused = activeField == field;
    const bool invalid = (field == TextField::EventTime && (!focused || value.size() >= 5) && !validEventTime(value)) ||
                         (field == TextField::TickTickUrl && !focused && !value.empty() && !validSubscription());
    const Color mark = invalid ? errorCol : accent;
    const Color well = look.light ? blendColor(look.controlSurface, accent, .095f)
                                  : blendColor(look.controlSurface, hex("#000000"), .32f);
    auto *bg = box(parent, focused ? blendColor(well, mark, .13f) : well, 5.f);
    place(*bg, x, y, w, 34.f);
    if (focused || invalid)
        place(*box(parent, mark, 1.f), x + 5.f, y + 32.f, w - 10.f, 2.f);
    addAction(parent, {x, y, w, 34.f}, {SAction::FocusField, int(field)}, 5.f, layer);
    if (focused)
        syncEditor();
    const bool composing = focused && !composition.empty() && !secret;
    string shown;
    if (composing) {
        shown = string(value);
        shown.insert(cursor, composition);
    } else if (value.empty()) {
        shown = string(placeholder);
    } else if (secret) {
        for (unsigned char c : value)
            if ((c & 0xc0) != 0x80)
                shown += "•";
    } else {
        shown = string(value);
    }
    const bool isPlaceholder = value.empty() && !composing;
    const bool unit = field == TextField::ChargeStart || field == TextField::ChargeEnd;
    auto *clip = child<Node>(parent);
    const float width = max(1.f, w - 20.f);
    place(*clip, x + 10.f, y, width, 34.f);
    clip->setClipChildren(true);
    auto *lbl = label(*clip, shown, unit ? 14.f : 12.f, isPlaceholder ? secondary : inkColor,
                      unit ? FontWeight::Bold : FontWeight::Normal);
    if (!focused || isPlaceholder)
        lbl->setMaxWidth(width);
    lbl->measure(r);
    auto advance = [&](size_t pos) {
        if (!focused || isPlaceholder)
            return 0.f;
        size_t bytes = secret ? size_t(g_utf8_strlen(value.data(), pos)) * 3 : pos;
        if (composing && pos >= cursor)
            bytes += composition.size();
        if (bytes >= shown.size())
            return lbl->width();
        auto *probe = label(*clip, shown.substr(0, bytes), unit ? 14.f : 12.f, transparent,
                            unit ? FontWeight::Bold : FontWeight::Normal);
        probe->measure(r);
        return probe->width();
    };
    const float offset = advance(cursor);
    const float left = unit ? round((width - lbl->width()) / 2.f) : min(0.f, width - offset);
    lbl->setPosition(left, round(17.f - lbl->height() / 2.f));
    if (focused) {
        const float caretX = x + 10.f + left + offset;
        if (cursor != anchor) {
            const float other = advance(anchor);
            place(*box(*clip, withAlpha(accent, .32f), 2.f), left + min(other, offset), 6.f, fabsf(other - offset), 22.f);
        }
        imeX = int(contentNode->x() + originX + caretX);
        imeY = int(originY + y + 7.f);
        if (auto *ime = self.m_connection.textInputService())
            ime->notifyClientStateChanged(this, TextInputChangeCause::Other);
        const bool blinkOn = ((micros() - caretStartUs) / 500000LL) % 2 == 0;
        if (blinkOn)
            place(*box(parent, accent, 0.5f), round(caretX), y + 8.f, 1.5f, 18.f);
    }
}

void RightSidebar::Impl::kvRow(Node &parent, Renderer &r, float x, float y, float w, string_view k, string_view v,
                               bool mono, optional<Color> valColor) {
    line(parent, r, k, x, y + 8.f, w * 0.48f, 11.f, FontWeight::Normal, true);
    if (mono)
        monoLine(parent, r, v, x + w, y + 8.f, w * 0.58f, 11.f, FontWeight::Normal, false, valColor, true);
    else {
        auto *vl = label(parent, v, 11.f, valColor.value_or(inkColor), FontWeight::Normal);
        vl->setMaxWidth(w * 0.58f);
        vl->measure(r);
        vl->setPosition(round(x + w - vl->width()), round(y + 8.f - vl->height() / 2.f));
    }
}

void RightSidebar::Impl::syncClockDigits(bool snap) {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (!now)
        return;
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

// Pure 360px history card list (NotificationCenterContent.qml):
// NO inline filter/DND/Clear cards — filter lives in rail sub-menu, DND & Clear All in rail bottom.
float RightSidebar::Impl::buildNotifications(Node &body, Renderer &r, float viewH) {
    notifCardY.clear();
    vector<const Notices::Entry *> rows;
    for (const auto &n : host.notices->history) {
        if (flingingIds.contains(n.id) || pendingRemoveIds.contains(n.id))
            continue;
        if (stickyOnly && !n.sticky)
            continue;
        rows.push_back(&n);
    }
    ranges::stable_sort(rows, [](const auto *a, const auto *b) { return a->timestamp > b->timestamp; });

    if (rows.empty()) {
        if (clearQueue.empty() && flingingCards.empty()) {
            auto *emptyLbl = label(body, stickyOnly ? "暂无置顶通知" : (host.notices->connected ? "暂无通知" : "通知服务不可用"),
                                   15.f, secondary, FontWeight::Normal);
            emptyLbl->setMaxWidth(kContentW - 48.f);
            alignText(r, *emptyLbl, kContentW / 2.f, max(80.f, viewH / 2.f), true);
            registerWave(emptyLbl, emptyLbl->x(), emptyLbl->y());
        }
        return viewH;
    }

    float cy = 6.f;
    const float cardW = 360.f;
    const float cardX = 20.f;
    for (const auto *n : rows) {
        const float ch = cardHeight(*n);
        notifCardY[n->id] = cy;
        auto *cardNode = child<Node>(body);
        place(*cardNode, cardX, cy, cardW, ch);
        const float sx = originX, sy = originY;
        originX = cardX;
        originY = sy + cy;
        renderHistoryNoticeCard(*cardNode, r, host.index, *n, cardW, look,
                                [&](SAction act, SRect hitR, float rad) {
                                    addAction(*cardNode, hitR, std::move(act), rad, SRegion::Content);
                                });
        originX = sx;
        originY = sy;
        registerWave(cardNode, cardX, cy);
        cy += ch + 6.f;
    }
    return cy + 8.f;
}

void RightSidebar::Impl::recomputeViewportSections(float viewH) {
    activeSubKeys.clear();
    expandedSubKeys.clear();
    if (pageIdx == 0) {
        const string f = stickyOnly ? "sticky" : "all";
        activeSubKeys.insert(f);
        expandedSubKeys.insert(f);
        return;
    }
    const float top = scrollT.current;
    const float bottom = top + viewH;
    for (const auto &m : sectionMetrics) {
        if (m.expanded) {
            expandedSubKeys.insert(m.key);
            if (m.bottomY > top && m.topY < bottom)
                activeSubKeys.insert(m.key);
        }
    }
    if (!jumpedSectionKey.empty()) {
        const bool inView = activeSubKeys.contains(jumpedSectionKey);
        const bool isExp = expandedSubKeys.contains(jumpedSectionKey);
        if (!isExp) {
            jumpedSectionKey.clear();
            jumpedSeen = false;
        } else if (inView) {
            jumpedSeen = true;
        } else if (jumpedSeen || elapsed(jumpedStartUs) > 1200.f) {
            jumpedSectionKey.clear();
            jumpedSeen = false;
        }
    }
}

void RightSidebar::Impl::rebuild(Renderer &r) {
    dirty = false;
    auto previous = std::move(regions);
    regions.clear();
    waveSlots.clear();
    sectionMetrics.clear();
    spinNodes.clear();
    waveSlotCounter = 0;

    if (contentNode)
        root.removeChild(contentNode);
    if (railNode)
        root.removeChild(railNode);
    contentNode = railNode = titleBand = scrollClip = scrollBody = flingLayer = nullptr;
    drawerClip = drawerNode = drawerScrollClip = drawerScrollBody = nullptr;
    outTitleLbl = inTitleLbl = nullptr;
    scrollThumb = railMark = nullptr;
    for (auto &cd : clockDigits)
        cd.strip = nullptr;
    for (auto &fc : flingingCards)
        fc.node = nullptr;

    const float W = float(self.width()), H = float(self.height());
    if (W <= 0.f || H <= 0.f)
        return;
    root.setSize(W, H);

    look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
    if (!host.config.flashGlow || host.suppressEffects)
        look.halo = look.tickHalo = transparent;
    accent = look.accent;
    selectedFill = look.selectedFill;
    inkColor = look.ink;
    secondary = look.muted;
    reduce = look.reduce;
    sectionBg = look.section;
    cardBg = look.face;
    actionBg = look.light ? blendColor(hex("#FFFFFF"), accent, .105f)
                          : blendColor(cardBg, inkColor, .09f);
    actionHover = look.light ? withAlpha(blendColor(accent, inkColor, .32f), .24f)
                             : withAlpha(blendColor(inkColor, accent, .25f), .18f);
    // Shift solid accent fills away from the label, not towards it.
    primaryHover = withAlpha(readableTextColorForBackground(look.onPrimary), .22f);
    // Keep panelBg halfway between railInk and tinted section (railInk < panelBg < section < face)
    // so section gaps and the Notifications bed stay clearly stepped without double-darkening.
    panelBg = look.light ? blendColor(look.railInk, sectionBg, .50f) : look.surface;
    dividerCol = withAlpha(look.ink, look.light ? 0.14f : 0.12f);
    notifRailBg = lazer::notifRailColor(look);
    greenCol = look.success;
    amberCol = look.warning;
    errorCol = look.error;

    // 1. Content column (z = 1, behind opaque right rail z = 2; clipChildren = false so flung cards escape left!)
    const float rw = round(railW.current);
    contentNode = child<Node>(root);
    contentNode->setZIndex(1);
    place(*contentNode, W - rw - kContentW, 0.f, kContentW, H);
    contentNode->setClipChildren(false);

    // Pinned outer surfaces (panel backdrop shows through the section gaps)
    place(*box(*contentNode, panelBg), 0.f, 0.f, kContentW, H);

    // Scrollable body (z = 1)
    const float viewH = max(1.f, H - kTitleBandH);
    scrollClip = child<Node>(*contentNode);
    scrollClip->setZIndex(1);
    place(*scrollClip, 0.f, kTitleBandH, kContentW, viewH);
    // Notifications leave clip off so cards can fling freely left; system pages clip cleanly
    scrollClip->setClipChildren(pageIdx != 0);
    scrollBody = child<Node>(*scrollClip);
    originX = 0.f;
    originY = kTitleBandH - scrollT.current;

    followBottom = 0.f;
    float totalLen = 0.f;
    switch (pageIdx) {
    case 0:
        totalLen = buildNotifications(*scrollBody, r, viewH);
        break;
    case 1:
        totalLen = buildAudio(*scrollBody, r, viewH);
        break;
    case 2:
        totalLen = buildNetwork(*scrollBody, r, viewH);
        break;
    case 3:
        totalLen = buildBluetooth(*scrollBody, r, viewH);
        break;
    case 4:
        totalLen = buildBattery(*scrollBody, r, viewH);
        break;
    case 5:
        totalLen = buildCalendar(*scrollBody, r, viewH);
        break;
    default:
        break;
    }
    maxScroll = max(0.f, totalLen - viewH);
    if (scrollT.to > maxScroll || scrollT.current > maxScroll)
        scrollT.jump(maxScroll);
    // Follow the growing edge, not a second tween chasing a moving target.
    if (followingFold != FoldCount) {
        const float next = clamp(followBottom + 12.f - viewH, 0.f, maxScroll);
        if (next > scrollT.current)
            scrollT.jump(next);
        if (folds[followingFold].current == 1.f)
            followingFold = FoldCount;
    }
    // Sections were built against the previous scroll offset.
    for (auto &reg : regions)
        if (reg.layer == SRegion::Content)
            reg.rect.y += kTitleBandH - scrollT.current - originY;
    place(*scrollBody, 0.f, -scrollT.current, kContentW, max(viewH, totalLen));
    scrollThumb = mountScrollbar(*scrollClip, kContentW, viewH, totalLen, scrollT.current, maxScroll, look,
                                 fabsf(scrollT.to - scrollT.current) > 0.5f);

    // Waiting staggered-clear cards stay behind titleBand (z = 3); active toss-up
    // flinging cards render above titleBand (z = 5) unclipped across left 360px reserve!
    // Positions are viewport-local inside flingLayer so scroll resets and card removals never shift waiting cards.
    if (!clearQueue.empty()) {
        auto *waitLayer = child<Node>(*contentNode);
        waitLayer->setZIndex(3);
        place(*waitLayer, 0.f, kTitleBandH, kContentW, viewH);
        waitLayer->setClipChildren(false);
        for (const auto &[entry, screenY] : clearQueue) {
            const float ch = cardHeight(entry);
            auto *waitNode = child<Node>(*waitLayer);
            place(*waitNode, 20.f, round(screenY), 360.f, ch);
            renderHistoryNoticeCard(*waitNode, r, host.index, entry, 360.f, look, [](SAction, SRect, float) {});
        }
    }
    if (!flingingCards.empty()) {
        flingLayer = child<Node>(*contentNode);
        flingLayer->setZIndex(5);
        place(*flingLayer, 0.f, kTitleBandH, kContentW, viewH);
        flingLayer->setClipChildren(false);
        for (auto &fc : flingingCards) {
            const float ch = cardHeight(fc.entry);
            fc.node = child<Node>(*flingLayer);
            place(*fc.node, round(fc.startX + fc.dragX), round(fc.startY + fc.dragY), 360.f, ch);
            fc.node->setTransformOrigin(180.f, ch / 2.f);
            renderHistoryNoticeCard(*fc.node, r, host.index, fc.entry, 360.f, look, [](SAction, SRect, float) {});
        }
    }

    // Horizontal slide-in sub-drawer (z = 3, inside content area below titleBand)
    if (drawerKind != SubDrawerKind::None || drawerT.current > 0.005f)
        buildSubDrawer(r, viewH);

    // Pinned 52px Title Band (z = 4, above scrolled list so top scrolled cards tuck neatly behind it)
    titleBand = child<Node>(*contentNode);
    titleBand->setZIndex(4);
    place(*titleBand, 0.f, 0.f, kContentW, kTitleBandH);
    titleBand->setClipChildren(true);
    place(*box(*titleBand, look.railInk), 0.f, 0.f, kContentW, kTitleBandH);
    if (!outgoingTitle.empty() && titleSwapT.current < 1.f) {
        outTitleLbl = label(*titleBand, outgoingTitle, 16.f, inkColor, FontWeight::SemiBold);
        outTitleLbl->setMaxWidth(kContentW - 32.f);
        alignText(r, *outTitleLbl, 16.f, kTitleBandH / 2.f);
    }
    inTitleLbl = label(*titleBand, kPages[pageIdx].title, 16.f, inkColor, FontWeight::SemiBold);
    inTitleLbl->setMaxWidth(kContentW - 32.f);
    alignText(r, *inTitleLbl, 16.f, kTitleBandH / 2.f);

    // Derive live viewport-based activeSubKeys & expandedSubKeys BEFORE painting the right rail!
    recomputeViewportSections(viewH);

    // 2. Right Navigation Rail (z = 2, anchored to right screen edge, LazerRailSidebar + NotificationCenterSidebar)
    const float expProg = unit((railW.current - kRailCollapsedW) / (kRailExpandedW - kRailCollapsedW));
    const float colW = max(0.f, rw - 20.f);
    const float badgeProg = clamp(min(expProg, (colW - 96.f) / 40.f), 0.f, 1.f);

    railNode = child<Node>(root);
    railNode->setZIndex(2);
    place(*railNode, W - rw, 0.f, rw, H);
    railNode->setClipChildren(true);
    place(*box(*railNode, look.railInk), 0.f, 0.f, rw, H);

    originX = 0.f;
    originY = 0.f;

    // Top Close button (y: 10, h: 40, inset 12px, radius 12)
    addAction(*railNode, {12.f, 10.f, max(1.f, rw - 24.f), 40.f}, {SAction::Close}, 12.f, SRegion::Rail);
    svg(*railNode, r, "close.svg", 20.f, secondary)->setPosition(round((rw - 20.f) / 2.f), 20.f);

    // Live rail badges
    const int unreadCount = int(ranges::count_if(host.notices->history, &Notices::Entry::unread));
    int audioStreams = 0;
    if (host.audio) {
        for (const auto &d : host.audio->devices)
            if (d.kind == Audio::Stream || d.kind == Audio::CaptureStream)
                ++audioStreams;
    }
    int btConnected = 0;
    for (const auto &dev : host.devices.bluetooth.devices)
        if (dev.connected)
            ++btConnected;
    const int batPct = (host.devices.battery.known && host.devices.battery.available && host.devices.battery.ready)
                           ? host.devices.battery.percent
                           : host.status.battery;
    const int todayEvents = todayPendingEventCount();

    auto badgeFor = [&](int idx) -> string {
        if (idx == 0 && unreadCount > 0)
            return to_string(unreadCount);
        if (idx == 1 && audioStreams > 0)
            return to_string(audioStreams);
        if (idx == 3 && btConnected > 0)
            return to_string(btConnected);
        if (idx == 4 && batPct >= 0)
            return to_string(batPct) + "%";
        if (idx == 5 && todayEvents > 0)
            return to_string(todayEvents);
        return {};
    };

    // Page items + expandable sub-items drawer directly beneath the active page
    float curY = kRailContentTop;
    for (int i = 0; i < int(kPages.size()); ++i) {
        const bool sel = (i == pageIdx);
        const auto &subKeys = sectionOrders[i];
        const float fullDrawerH = subKeys.empty() ? 0.f : (float(subKeys.size()) * kRailSubRowH + 6.f);
        const float subH = round(fullDrawerH * clamp(railSubT[i].current, 0.f, 1.f));
        const float openP = fullDrawerH > 0.f ? min(1.f, subH / fullDrawerH) : 0.f;

        // Unified lighter half-alpha backing silhouette covering active nav row + whole sub-menu
        if (subH > 0.5f) {
            const float gsH = (kRailNavH - 4.f) + max(0.f, subH - 2.f) + 8.f * openP;
            auto *gs = box(*railNode, withAlpha(selectedFill, selectedFill.a * 0.5f), 10.f);
            gs->setOpacity(min(1.f, subH / 40.f));
            place(*gs, 12.f, curY + 2.f, max(0.f, colW - 4.f), gsH);
        }

        // Main nav item surface (x=12, y=curY+2, w=colW-4, h=42, radius 10)
        if (sel)
            place(*box(*railNode, selectedFill, 10.f), 12.f, curY + 2.f, max(0.f, colW - 4.f), kRailNavH - 4.f);
        addAction(*railNode, {12.f, curY + 2.f, max(0.f, colW - 4.f), kRailNavH - 4.f}, {SAction::NavPage, i}, 10.f,
                  SRegion::Rail);

        const float iconX = round(10.f + 15.f + 10.f * expProg);
        sidebarSvg(*railNode, r, kPages[i].iconPath, 20.f, sel ? accent : look.inactive)
            ->setPosition(iconX, round(curY + (kRailNavH - 20.f) / 2.f));

        const string badge = badgeFor(i);
        float badgeW = 0.f;
        if (!badge.empty() && badgeProg > 0.02f) {
            auto *bl = label(*railNode, badge, 11.f, sel ? inkColor : secondary, FontWeight::SemiBold);
            bl->setOpacity(badgeProg);
            bl->measure(r);
            badgeW = bl->width() + 6.f;
            bl->setPosition(round(10.f + colW - 12.f - bl->width()), round(curY + kRailNavH / 2.f - bl->height() / 2.f));
        }

        if (expProg > 0.02f) {
            const float lblX = 10.f + 60.f;
            const float lblMaxW = max(1.f, 10.f + colW - lblX - 12.f - badgeW * badgeProg);
            auto *nl = line(*railNode, r, kPages[i].title, lblX, curY + kRailNavH / 2.f, lblMaxW, 14.f,
                            FontWeight::Normal, false, sel ? inkColor : look.inactive);
            nl->setOpacity(expProg);
        }

        // Expandable sub-items drawer directly under active nav item
        if (subH > 0.5f && !subKeys.empty()) {
            auto *drawer = child<Node>(*railNode);
            const float drawerTopY = curY + kRailNavH;
            place(*drawer, 4.f, drawerTopY, colW + 6.f, subH);
            drawer->setClipChildren(true);
            const float drawerAlpha = min(1.f, subH / min(fullDrawerH, 44.f));

            // Thin vertical guide line at rail x=5.5 (x=1.5 inside x=4 drawer)
            if (subKeys.size() > 1) {
                auto *guide = box(*drawer, dividerCol, 0.f);
                guide->setOpacity((0.45f + 0.30f * expProg) * drawerAlpha);
                place(*guide, 1.5f, 3.f + kRailSubRowH / 2.f, 1.f, float(subKeys.size() - 1) * kRailSubRowH);
            }

            if (sel)
                reorder.subColTopY = drawerTopY + 3.f;

            const float savedOy = originY;
            originX = 4.f;
            originY = drawerTopY;

            for (size_t si = 0; si < subKeys.size(); ++si) {
                const string &sk = subKeys[si];
                const auto def = findSubDef(i, sk);
                const float sy = 3.f + float(si) * kRailSubRowH;
                const bool isAct = sel && activeSubKeys.contains(sk);
                const bool isExp = sel && expandedSubKeys.contains(sk);
                const bool isSubDrag = reorder.dragging && reorder.fromRail && reorder.page == i && reorder.key == sk;

                // Sub-row hover/drag surface centered in group surface
                const float bgW = max(0.f, (kRailSubRowH - 2.f) + expProg * ((colW - 16.f) - (kRailSubRowH - 2.f)));
                const float bgX = round(6.f + (colW - bgW) / 2.f);
                if (isSubDrag)
                    place(*box(*drawer, selectedFill, 4.f), bgX, sy + 1.f, bgW, kRailSubRowH - 2.f);
                addAction(*drawer, {bgX, sy + 1.f, bgW, kRailSubRowH - 2.f},
                          {SAction::RailSubItem, i, Audio::Output, uint32_t(si), sk}, 4.f, SRegion::Rail);

                // Left 4px sub-mark on main TrailIndicator cross-axis (rail x=4 -> drawer x=0)
                const float markH = isExp ? 10.f : 4.f;
                auto *sm = box(*drawer, (isAct || isSubDrag) ? accent : secondary, 2.f);
                sm->setOpacity(((isAct || isSubDrag) ? 1.f : (isExp ? 0.70f : 0.45f)) * drawerAlpha);
                place(*sm, 0.f, round(sy + (kRailSubRowH - markH) / 2.f), 4.f, markH);

                // 20x20 sub icon mirroring main nav icon x
                if (def.iconPath && *def.iconPath) {
                    auto *ic = sidebarSvg(*drawer, r, def.iconPath, 20.f, (isAct || isSubDrag) ? accent : look.inactive);
                    ic->setOpacity(drawerAlpha);
                    ic->setPosition(round(6.f + 15.f + 10.f * expProg), round(sy + (kRailSubRowH - 20.f) / 2.f));
                }

                // 11px sub label (fading in when expProg > 0.35)
                if (expProg > 0.35f) {
                    const float textAlpha = clamp((expProg - 0.35f) / 0.65f, 0.f, 1.f) * drawerAlpha;
                    auto *sl = line(*drawer, r, def.label, 6.f + 60.f, sy + kRailSubRowH / 2.f,
                                    max(1.f, colW - 66.f), 11.f, isAct ? FontWeight::Bold : FontWeight::Normal, false,
                                    (isAct || isSubDrag) ? inkColor : look.inactive);
                    sl->setOpacity(textAlpha);
                }
            }
            originX = 0.f;
            originY = savedOy;
        }

        curY += kRailNavH + subH + 4.f;
    }

    // Left-edge 4px TrailIndicator at x = 4 on the stable 46+4 pitch (LazerRailSidebar.qml)
    railTrail.pulse.mount(*railNode, look, 2.f, true);
    const float markTargetY = kRailContentTop + float(pageIdx) * kRailNavPitch + 11.f;
    railTrail.target(pageIdx, markTargetY, reduce);
    railMark = box(*railNode, accent, 2.f);
    railTrail.paint(*railMark, 4.f, 24.f, 4.f, true, look.light);

    // Bottom action stack (bottomMargin: 12): contextual page actions above Collapse toggle
    auto bottomActionBtn = [&](float y, float slotFrac, string_view iconSvg, string_view labelTxt, SAction act,
                               bool active = false, bool busy = false) {
        const float slotH = round(44.f * clamp(slotFrac, 0.f, 1.f));
        if (slotH < 2.f)
            return;
        auto *slot = child<Node>(*railNode);
        place(*slot, 0.f, y, rw, slotH);
        slot->setClipChildren(slotH < 43.f);
        slot->setOpacity(clamp(slotFrac, 0.f, 1.f));
        const float savedOy = originY;
        originY = y;
        if (active)
            place(*box(*slot, selectedFill, 12.f), 12.f, 0.f, max(1.f, rw - 24.f), 40.f);
        act.origin = SAction::Shortcut;
        if (!busy)
            addAction(*slot, {12.f, 0.f, max(1.f, rw - 24.f), 40.f}, std::move(act), 12.f, SRegion::Rail);
        const float ix = round(10.f + 15.f + 10.f * expProg);
        if (busy)
            addSpinner(*slot, ix + 1.f, 11.f, 18.f);
        else
            sidebarSvg(*slot, r, iconSvg, 20.f, active ? accent : secondary)->setPosition(ix, 10.f);
        if (expProg > 0.02f && !labelTxt.empty()) {
            auto *bl = line(*slot, r, labelTxt, 10.f + 60.f, 20.f, max(1.f, rw - 82.f), 12.f, FontWeight::Normal,
                            false, active ? inkColor : secondary);
            bl->setOpacity(expProg);
        }
        originY = savedOy;
    };

    float botY = H - 12.f - 40.f;
    // Always-present Collapse button at very bottom
    addAction(*railNode, {12.f, botY, max(1.f, rw - 24.f), 40.f}, {SAction::ToggleRail}, 12.f, SRegion::Rail);
    svg(*railNode, r, railExpanded ? "chevron-right.svg" : "chevron-left.svg", 20.f, secondary)
        ->setPosition(round((rw - 20.f) / 2.f), round(botY + 10.f));

    // Contextual animated bottom slots stacked upward above Collapse
    if (btScanSlotT.current > 0.01f) {
        const float hSlot = round(44.f * btScanSlotT.current);
        botY -= hSlot;
        const bool scanning = host.devices.bluetooth.scanning;
        bottomActionBtn(botY, btScanSlotT.current, "icons/search.svg", scanning ? "正在扫描…" : "扫描设备",
                        {SAction::BtScan}, scanning, scanning);
    }
    if (netScanSlotT.current > 0.01f) {
        const float hSlot = round(44.f * netScanSlotT.current);
        botY -= hSlot;
        const bool scanning = host.devices.network.scanning;
        bottomActionBtn(botY, netScanSlotT.current, "icons/search.svg", scanning ? "正在扫描…" : "扫描网络",
                        {SAction::WifiScan}, scanning, scanning);
    }
    if (clearSlotT.current > 0.01f) {
        const float hSlot = round(44.f * clearSlotT.current);
        botY -= hSlot;
        bottomActionBtn(botY, clearSlotT.current, "icons/check.svg", "清空通知", {SAction::ClearAll});
    }
    if (dndSlotT.current > 0.01f) {
        const float hSlot = round(44.f * dndSlotT.current);
        botY -= hSlot;
        const bool dnd = host.notices->dnd;
        bottomActionBtn(botY, dndSlotT.current, dnd ? "icons/bell-off.svg" : "icons/bell.svg", "勿扰模式",
                        {SAction::Dnd}, dnd);
    }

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

const RightSidebar::Impl::SRegion *RightSidebar::Impl::hit() const {
    if (!contentNode || !railNode)
        return nullptr;
    const float cx = contentNode->x(), rx = railNode->x();
    const float rw = railNode->width();
    const bool onRail = px >= rx && px < rx + rw && py >= 0.f && py < float(self.height());
    const bool onContent = !onRail && px >= cx && px < cx + kContentW && py >= 0.f && py < float(self.height());
    const bool drawerOpen = drawerKind != SubDrawerKind::None && drawerT.current > 0.5f;

    // Reverse scan so later-registered overlays (close buttons, action chips, sub-drawer controls) win over card bodies
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        const auto &reg = *it;
        if (reg.layer == SRegion::Rail) {
            if (!onRail)
                continue;
            if (reg.rect.contains(px - rx, py))
                return &reg;
            continue;
        }
        if (!onContent)
            continue;
        const float localX = px - cx;
        if (reg.layer == SRegion::Header) {
            if (py < kTitleBandH && reg.rect.contains(localX, py))
                return &reg;
            continue;
        }
        if (py < kTitleBandH)
            continue;
        if (drawerOpen) {
            if (reg.layer != SRegion::Drawer)
                continue;
            if (reg.rect.contains(localX, py))
                return &reg;
        } else {
            if (reg.layer != SRegion::Content)
                continue;
            if (reg.rect.contains(localX, py))
                return &reg;
        }
    }
    return nullptr;
}

void RightSidebar::Impl::prepare() {
    UiPhaseScope scope(UiPhase::Layout);
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    const float revDur = max(1.f, settingsSlide * fabsf(reveal.to - reveal.from));
    moving = closing ? reveal.advance(revDur, reduce, Ease::InQuad)
                     : reveal.advance(revDur, reduce, Ease::OutQuint);

    for (auto &slide : folds) {
        if (slide.current != slide.to) {
            moving |= slide.advance(slowMs, reduce, Ease::OutCubic);
            dirty = true;
        }
    }
    for (auto *slide : {&profileSlide, &energySlide}) {
        if (slide->current != slide->to) {
            moving |= slide->advance(barFillSettle, reduce);
            dirty = true;
        }
    }
    if (railW.to != railW.current) {
        moving |= railW.advance(scrollMs, reduce, Ease::OutQuint);
        dirty = true;
    }
    if (scrollT.to != scrollT.current) {
        moving |= scrollT.advance(scrollMs, reduce, Ease::OutQuint);
        dirty = true;
    }
    if (drawerScrollT.to != drawerScrollT.current) {
        moving |= drawerScrollT.advance(scrollMs, reduce, Ease::OutQuint);
        dirty = true;
    }
    if (drawerT.to != drawerT.current) {
        moving |= drawerT.advance(slowMs, reduce, Ease::OutQuint);
        if (drawerT.current <= 0.005f && drawerT.to <= 0.f) {
            drawerKind = SubDrawerKind::None;
            closingDrawerKind = SubDrawerKind::None;
            dirty = true;
        }
    }

    // Rail sub-drawer & contextual bottom slot animations (240ms OutQuint)
    for (int i = 0; i < 6; ++i) {
        if (railSubT[i].to != railSubT[i].current) {
            moving |= railSubT[i].advance(slowMs, reduce, Ease::OutQuint);
            dirty = true;
        }
    }
    for (Tween *slot : {&dndSlotT, &clearSlotT, &netScanSlotT, &btScanSlotT}) {
        if (slot->to != slot->current) {
            moving |= slot->advance(slowMs, reduce, Ease::OutQuint);
            dirty = true;
        }
    }

    // Collapsible sections drawer & chevron & rail-jump flash animations
    for (auto &[key, st] : sectionStates[pageIdx]) {
        if (st.openT.to != st.openT.current) {
            moving |= st.openT.advance(slowMs, reduce, Ease::OutQuint);
            dirty = true;
        }
        if (st.chevronT.to != st.chevronT.current) {
            moving |= st.chevronT.advance(medium, reduce, Ease::OutQuint);
            dirty = true;
        }
        if (st.flashStart) {
            if (elapsed(st.flashStart) < clickFlashDuration) {
                moving = true;
                dirty = true;
            } else {
                st.flashStart = 0;
                dirty = true;
            }
        }
    }

    // Staggered Clear-All fling dispatch (40ms step). Notices were already cleared on click;
    // waiting cards stay frozen at their original viewport-local Y until their turn to drop.
    const long long nowUs = micros();
    if (clearingAll) {
        if (!clearQueue.empty() && nowUs >= clearNextUs) {
            auto [entry, screenY] = std::move(clearQueue.front());
            clearQueue.erase(clearQueue.begin());
            startNotificationFling(entry, screenY, true);
            clearNextUs = nowUs + 40000LL; // 40ms settingsSidebarStagger
        }
        if (clearQueue.empty() && flingingCards.empty()) {
            clearingAll = false;
            clearTailUs = 0;
            dirty = true;
        } else {
            moving = true;
        }
    }

    if (paste.valid() && paste.wait_for(chrono::seconds(0)) == future_status::ready) {
        auto value = paste.get();
        if (activeField == pasteField && caretStartUs == pasteStart && !value.empty()) {
            if (activeField == TextField::TickTickUrl)
                g_strstrip(value.data());
            insertText(value.c_str());
        }
    }
    // Active blinking text caret keeps ticking smoothly when a text field is focused
    if (activeField != TextField::None) {
        moving = true;
        static long long lastBlinkHalfSec = 0;
        const long long halfSec = (nowUs - caretStartUs) / 500000LL;
        if (halfSec != lastBlinkHalfSec) {
            lastBlinkHalfSec = halfSec;
            dirty = true;
        }
    }

    if (!pendingRemoveIds.empty()) {
        const size_t before = pendingRemoveIds.size();
        erase_if(pendingRemoveIds, [&](uint32_t id) {
            return ranges::none_of(host.notices->history, [&](const Notices::Entry &n) { return n.id == id; });
        });
        if (pendingRemoveIds.size() != before)
            dirty = true;
    }

    if (dirty)
        rebuild(self.renderTarget().renderer());
    if (!contentNode || !railNode)
        return;

    syncInputRegion();

    const float W = float(self.width());
    const float p = reduce ? (closing ? 0.f : 1.f) : reveal.current;
    const float rw = round(railW.current);
    const float panelW = kContentW + rw;

    // Exact QuickShell TwoLayerPopup horizontal formula (zero content delay, full opacity):
    // rail leads from right edge; content starts railW further right and overtakes underneath rail.
    const float railX = W - rw * p;
    const float contentX = (W - panelW) + (2.f * panelW - kContentW) * (1.f - p);
    railNode->setPosition(round(railX), 0.f);
    contentNode->setPosition(round(contentX), 0.f);

    // Pinned 52px title vertical swap (320ms OutCubic, ±18px)
    if (titleSwapT.current < 1.f) {
        moving |= titleSwapT.advance(page, reduce, Ease::OutCubic);
        const float tp = titleSwapT.current;
        if (outTitleLbl) {
            const float outAlpha = max(0.f, 1.f - tp * 1.6f);
            outTitleLbl->setOpacity(outAlpha);
            outTitleLbl->setPosition(16.f, round(kTitleBandH / 2.f - outTitleLbl->height() / 2.f -
                                                 float(pageSlideSign) * 18.f * tp));
        }
        if (inTitleLbl) {
            inTitleLbl->setOpacity(tp);
            inTitleLbl->setPosition(16.f, round(kTitleBandH / 2.f - inTitleLbl->height() / 2.f +
                                                float(pageSlideSign) * 18.f * (1.f - tp)));
        }
        if (titleSwapT.current >= 1.f)
            outgoingTitle.clear();
    }

    // 600ms Linear master 2D stagger wave (x: +20px, y: slideSign * 28px, opacity: 0->1)
    if (waveT.current < 1.f) {
        const float age = elapsed(waveT.start);
        const float nextP = reduce ? 1.f : unit(age / settingsSlide);
        waveT.current = nextP;
        if (nextP < 1.f)
            moving = true;
        for (const auto &ws : waveSlots) {
            const float e = staggerEase(nextP, ws.slot);
            const float dx = reduce ? 0.f : 20.f * (1.f - e);
            const float dy = reduce ? 0.f : float(pageSlideSign) * 28.f * (1.f - e);
            ws.node->setOpacity(e);
            ws.node->setPosition(round(ws.baseX + dx), round(ws.baseY + dy));
        }
    }

    // Horizontal slide-in sub-drawer position
    if (drawerNode) {
        const float dp = reduce ? drawerT.to : drawerT.current;
        drawerNode->setPosition(round(kContentW * (1.f - dp)), 0.f);
    }

    // Toss-up then parabolic gravity drop for dismissed notification cards (600ms InQuad, ~125ms apex)
    if (!flingingCards.empty()) {
        bool anyFinished = false;
        for (auto &fc : flingingCards) {
            fc.lastUs = nowUs;
            const float age = max(0.f, float(nowUs - fc.startUs) * 0.001f);
            if (!reduce) {
                fc.dragX = fc.vx * age;
                fc.dragY = flingDropY(age, fc.vy);
            }
            const float fadeT = reduce ? 1.f : unit(age / notificationFlingFade);
            const float alpha = 1.f - easeInQuad(fadeT);
            if (fc.node) {
                fc.node->setPosition(round(fc.startX + fc.dragX), round(fc.startY + fc.dragY));
                fc.node->setRotation(reduce ? 0.f : min(0.f, fc.dragX * 0.1f * 0.01745329f));
                fc.node->setOpacity(alpha);
            }
            if (fadeT >= 1.f)
                anyFinished = true;
        }
        if (anyFinished) {
            erase_if(flingingCards, [&](const FlingCard &fc) {
                const float age = float(nowUs - fc.startUs) * 0.001f;
                if (reduce || age >= notificationFlingFade) {
                    // Keep the id in pendingRemoveIds until the async Notices worker drops it.
                    flingingIds.erase(fc.entry.id);
                    return true;
                }
                return false;
            });
            dirty = true;
        }
        moving = true;
    }

    // Left-edge 4px TrailIndicator at x = 4
    if (railMark)
        moving |= railTrail.paint(*railMark, 4.f, 24.f, 4.f, true, look.light);

    // Spinning scan indicators
    if (!spinNodes.empty() && !reduce) {
        const float angle = fmodf(elapsed(spinStart) * 0.001f, 1.f) * 6.2831853f;
        for (auto *sp : spinNodes)
            sp->setRotation(angle);
        moving = true;
    }

    // Rolling clock digits on Calendar page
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

    // Hover, press scale, off-toggle hover border, slider ticks & click flashes
    const auto *hovered = hit();
    for (auto &reg : regions) {
        reg.level.target(hovered == &reg ? 1.f : 0.f);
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

void RightSidebar::Impl::adjustSlider(const SAction &a, const SRect &r) {
    if (!contentNode)
        return;
    const float localX = px - contentNode->x();
    constexpr float rangePad = 8.f;
    const float frac = unit((localX - (r.x + rangePad)) / max(1.f, r.w - 2.f * rangePad));
    if (a.type == SAction::Volume) {
        if (auto *d = findAudio(a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, lround(frac * 150.f));
    } else if (a.type == SAction::ChargeLimitSlider) {
        const int raw = 60 + int(lround(frac * 8.f)) * 5; // 60..100 step 5
        if (host.standalone)
            host.standalone->setChargeLimitPercent(clamp(raw, 60, 100));
    }
}

void RightSidebar::Impl::openDrawer(SubDrawerKind kind) {
    drawerKind = kind;
    closingDrawerKind = kind;
    drawerScrollT.jump(0.f);
    drawerT.jump(reduce ? 1.f : 0.f);
    drawerT.target(1.f);
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::closeDrawer() {
    if (drawerKind == SubDrawerKind::None)
        return;
    activeField = TextField::None;
    syncKeyboardMode();
    if (reduce) {
        drawerKind = SubDrawerKind::None;
        closingDrawerKind = SubDrawerKind::None;
        drawerT.jump(0.f);
    } else {
        drawerT.target(0.f);
    }
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::startNotificationFling(const Notices::Entry &entry, float startY, bool fromClearAll) {
    if (flingingIds.contains(entry.id) || (!fromClearAll && pendingRemoveIds.contains(entry.id)))
        return;
    flingingIds.insert(entry.id);
    pendingRemoveIds.insert(entry.id);
    FlingCard fc;
    fc.entry = entry;
    fc.startX = 20.f;
    fc.startY = startY;
    const float hFrac = float((entry.id * 2654435761u) & 0xFFu) / 255.f;
    fc.vx = -0.35f - hFrac * 0.45f; // -0.35..-0.80 px/ms matching osu fling
    fc.vy = flingInitialVy;
    fc.startUs = fc.lastUs = micros();
    fc.fromClearAll = fromClearAll;
    flingingCards.push_back(std::move(fc));
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::startClearAllAnimated() {
    if (clearingAll)
        return;
    vector<pair<Notices::Entry, float>> vis;
    const float viewH = max(1.f, float(self.height()) - kTitleBandH);
    for (const auto &n : host.notices->history) {
        if (flingingIds.contains(n.id) || pendingRemoveIds.contains(n.id))
            continue;
        pendingRemoveIds.insert(n.id);
        if (stickyOnly && !n.sticky)
            continue;
        if (auto it = notifCardY.find(n.id); it != notifCardY.end()) {
            const float y = it->second;
            const float ch = cardHeight(n);
            if (y + ch > scrollT.current && y < scrollT.current + viewH)
                vis.push_back({n, y - scrollT.current});
        }
    }
    ranges::sort(vis, [](const auto &a, const auto &b) { return a.second < b.second; });
    // Clear immediately so offscreen cards vanish at once, while visible cards drop in place.
    host.notices->clear();
    if (vis.empty() || reduce) {
        dirty = true;
        self.requestUpdate();
        return;
    }
    clearingAll = true;
    clearQueue = std::move(vis);
    clearNextUs = micros();
    clearTailUs = 0;
    dirty = true;
    self.requestUpdate();
}

string *RightSidebar::Impl::fieldBuffer(TextField f) {
    switch (f) {
    case TextField::WifiPassword: return &wifiPassword;
    case TextField::HiddenSsid: return &hiddenSsid;
    case TextField::HiddenPassword: return &hiddenPassword;
    case TextField::ProfileAddresses: return &editProfileAddrs;
    case TextField::ProfileGateway: return &editProfileGateway;
    case TextField::ProfileDns: return &editProfileDns;
    case TextField::BtAlias: return &btAliasInput;
    case TextField::EventTitle: return &newEventTitle;
    case TextField::EventTime: return &newEventTime;
    case TextField::TickTickUrl: return &ticktickNewUrl;
    case TextField::ChargeStart: return &chargeStartInput;
    case TextField::ChargeEnd: return &chargeEndInput;
    default: return nullptr;
    }
}

void RightSidebar::Impl::submitActiveField() {
    switch (activeField) {
    case TextField::WifiPassword:
        invoke({SAction::WifiPwSubmit});
        break;
    case TextField::HiddenSsid:
        activeField = TextField::HiddenPassword;
        caretStartUs = micros();
        dirty = true;
        break;
    case TextField::HiddenPassword:
        invoke({SAction::HiddenSubmit});
        break;
    case TextField::ProfileAddresses:
    case TextField::ProfileGateway:
    case TextField::ProfileDns:
        invoke({SAction::ProfileSave});
        break;
    case TextField::BtAlias:
        invoke({SAction::BtAliasSave});
        break;
    case TextField::EventTitle:
        if (!newEventTitle.empty())
            invoke({SAction::CalAddEventSave});
        break;
    case TextField::EventTime:
        invoke({SAction::CalAddEventSave});
        break;
    case TextField::TickTickUrl:
        invoke({SAction::TickTickAddUrl});
        break;
    case TextField::ChargeStart:
    case TextField::ChargeEnd:
        invoke({SAction::ChargeScheduleSave});
        break;
    default:
        break;
    }
}

void RightSidebar::Impl::resetWifiForms() {
    wifiPromptSsid.clear();
    wifiPassword.clear();
    hiddenSsid.clear();
    hiddenPassword.clear();
    folds[HiddenNetwork].jump(0.f);
    if (followingFold == HiddenNetwork)
        followingFold = FoldCount;
}

void RightSidebar::Impl::setFold(Fold id, bool open) {
    folds[id].target(open ? 1.f : 0.f);
    followingFold = open ? id : FoldCount;
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::invoke(const SAction &a) {
    if (a.type != SAction::ProfileDelete)
        confirmDelete = false;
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
        saveRailExpanded();
        self.requestUpdate();
        break;
    case SAction::NavPage:
        if (a.id >= 0 && a.id < int(kPages.size())) {
            if (a.id == pageIdx) {
                // QuickShell: re-clicking active page toggles rail expansion!
                invoke({SAction::ToggleRail});
                return;
            }
            pageSlideSign = a.id >= pageIdx ? 1 : -1;
            outgoingTitle = kPages[pageIdx].title;
            pageIdx = a.id;
            followingFold = FoldCount;
            closeDrawer();
            activeField = TextField::None;
            syncKeyboardMode();
            scrollT.jump(0.f);
            jumpedSectionKey.clear();
            jumpedSeen = false;
            resetWifiForms();
            clockInit = false;
            titleSwapT.jump(reduce ? 1.f : 0.f);
            titleSwapT.target(1.f);
            waveT.jump(reduce ? 1.f : 0.f);
            waveT.start = micros();
            waveT.target(1.f);
            for (int i = 0; i < 6; ++i)
                railSubT[i].target(i == pageIdx ? 1.f : 0.f);
            dndSlotT.target(pageIdx == 0 ? 1.f : 0.f);
            clearSlotT.target(pageIdx == 0 ? 1.f : 0.f);
            netScanSlotT.target(pageIdx == 2 ? 1.f : 0.f);
            btScanSlotT.target(pageIdx == 3 ? 1.f : 0.f);
            if ((pageIdx == 1 || pageIdx == 3) && !host.audio)
                host.audio = make_unique<Audio>();
            if (pageIdx == 4 && host.standalone)
                host.standalone->refreshBatteryDetails();
            dirty = true;
            self.requestUpdate();
        }
        break;
    case SAction::RailSubItem: {
        const string &sk = a.key;
        if (pageIdx == 0) {
            const bool wantSticky = (sk == "sticky");
            if (stickyOnly == wantSticky) {
                invoke({SAction::ToggleRail});
            } else {
                stickyOnly = wantSticky;
                scrollT.jump(0.f);
                dirty = true;
            }
            break;
        }
        auto &st = sectionStates[pageIdx][sk];
        if (st.expanded && jumpedSectionKey == sk) {
            st.expanded = false;
            st.openT.target(0.f);
            st.chevronT.target(1.f);
            jumpedSectionKey.clear();
            jumpedSeen = false;
            dirty = true;
        } else {
            if (!st.expanded) {
                st.expanded = true;
                st.openT.target(1.f);
                st.chevronT.target(0.f);
            }
            st.flashStart = micros();
            jumpedSectionKey = sk;
            jumpedSeen = false;
            jumpedStartUs = micros();
            for (const auto &m : sectionMetrics) {
                if (m.key == sk) {
                    scrollT.target(clamp(m.topY - 8.f, 0.f, maxScroll));
                    break;
                }
            }
            dirty = true;
        }
        break;
    }
    case SAction::SectionHeader: {
        auto &st = sectionStates[pageIdx][a.key];
        st.expanded = !st.expanded;
        st.openT.target(st.expanded ? 1.f : 0.f);
        st.chevronT.target(st.expanded ? 0.f : 1.f);
        dirty = true;
        break;
    }
    case SAction::SectionGrip:
        break;
    case SAction::Dnd:
        host.notices->setDnd(!host.notices->dnd);
        break;
    case SAction::ClearAll:
        startClearAllAnimated();
        break;
    case SAction::NoticeRead:
        host.notices->markRead(a.device);
        break;
    case SAction::NoticeDismiss: {
        auto it = ranges::find(host.notices->history, a.device, &Notices::Entry::id);
        if (it != host.notices->history.end()) {
            const float sy = notifCardY.contains(a.device) ? notifCardY[a.device] : 6.f;
            if (!reduce)
                startNotificationFling(*it, sy - scrollT.current, false);
            host.notices->remove(a.device);
        }
        break;
    }
    case SAction::NoticeAction:
        host.notices->invoke(a.device, a.key);
        break;
    case SAction::Device:
        if (host.audio)
            host.audio->setDefault(a.kind, a.device);
        break;
    case SAction::PortSelect:
        if (host.audio && !a.key.empty())
            host.audio->setPort(a.kind, a.device, a.key);
        break;
    case SAction::Mute:
        if (auto *d = findAudio(a.kind, a.device))
            host.audio->setMuted(a.kind, a.device, !d->muted);
        break;
    case SAction::Volume:
    case SAction::ChargeLimitSlider:
        break;
    case SAction::OpenRouteDrawer:
        routeStreamKind = a.kind;
        routeStreamId = a.device;
        routeStreamTitle = a.key;
        openDrawer(SubDrawerKind::AudioRoute);
        break;
    case SAction::RouteSelect:
        if (host.audio) {
            if (routeStreamKind == Audio::Stream)
                host.audio->moveStream(routeStreamId, a.device);
            else if (routeStreamKind == Audio::CaptureStream)
                host.audio->moveCaptureStream(routeStreamId, a.device);
        }
        closeDrawer();
        break;
    case SAction::CardProfileSelect:
        if (host.audio && !a.key.empty())
            host.audio->setCardProfile(a.device, a.key);
        break;
    case SAction::WifiToggle:
        resetWifiForms();
        activeField = TextField::None;
        syncKeyboardMode();
        dirty = true;
        if (host.standalone)
            host.standalone->toggleWifi();
        break;
    case SAction::WifiScan:
        if (host.standalone)
            host.standalone->scanWifi();
        break;
    case SAction::WifiConnect:
        if (a.id == 1 && !a.key.empty()) {
            resetWifiForms();
            wifiPromptSsid = a.key;
            activeField = TextField::WifiPassword;
            caretStartUs = micros();
            syncKeyboardMode();
            dirty = true;
            break;
        }
        if (host.standalone && !a.key.empty())
            host.standalone->connectWifi(a.key);
        break;
    case SAction::WifiDisconnect:
        if (host.standalone && !a.key.empty())
            host.standalone->disconnectWifi(a.key);
        break;
    case SAction::WifiForget:
        if (host.standalone && !a.key.empty())
            host.standalone->forgetWifi(a.key);
        break;
    case SAction::WifiErrorDismiss:
        if (host.standalone)
            host.standalone->clearWifiError();
        break;
    case SAction::WifiErrorForgetRetry:
        if (host.standalone && !a.key.empty()) {
            const string ssid = a.key;
            host.standalone->forgetWifi(ssid);
            resetWifiForms();
            wifiPromptSsid = ssid;
            activeField = TextField::WifiPassword;
            caretStartUs = micros();
            syncKeyboardMode();
            dirty = true;
        }
        break;
    case SAction::WifiPwSubmit:
        if (!wifiPromptSsid.empty() && !wifiPassword.empty()) {
            if (host.standalone)
                host.standalone->connectWifi(wifiPromptSsid, wifiPassword, false);
            wifiPromptSsid.clear();
            wifiPassword.clear();
            activeField = TextField::None;
            syncKeyboardMode();
            dirty = true;
        }
        break;
    case SAction::WifiPwCancel:
        wifiPromptSsid.clear();
        wifiPassword.clear();
        activeField = TextField::None;
        syncKeyboardMode();
        dirty = true;
        break;
    case SAction::HiddenToggle:
        if (folds[HiddenNetwork].to == 0.f) {
            wifiPromptSsid.clear();
            wifiPassword.clear();
            activeField = TextField::HiddenSsid;
            caretStartUs = micros();
            syncKeyboardMode();
            setFold(HiddenNetwork, true);
            break;
        }
        [[fallthrough]];
    case SAction::HiddenCancel:
    case SAction::HiddenSubmit:
        if (a.type == SAction::HiddenSubmit) {
            if (hiddenSsid.empty())
                break;
            if (host.standalone)
                host.standalone->connectWifi(hiddenSsid, hiddenPassword, true);
        }
        hiddenSsid.clear();
        hiddenPassword.clear();
        activeField = TextField::None;
        syncKeyboardMode();
        setFold(HiddenNetwork, false);
        break;
    case SAction::WiredProfileToggle:
    case SAction::VpnToggle:
        if (host.standalone && !a.key.empty())
            host.standalone->toggleConnection(a.key, a.id != 0);
        break;
    case SAction::OpenProfileDrawer:
        for (const auto &sp : host.devices.network.savedProfiles) {
            if (sp.uuid == a.key) {
                editProfileUuid = sp.uuid;
                editProfileName = sp.name;
                editProfileKind = sp.kind;
                editProfileAuto = sp.autoconnect;
                editProfileMethod = sp.ip4Method.empty() ? "auto" : sp.ip4Method;
                editProfileAddrs = sp.addresses;
                editProfileGateway = sp.gateway;
                editProfileDns = sp.dns;
                openDrawer(SubDrawerKind::NetworkProfile);
                break;
            }
        }
        break;
    case SAction::ProfileAutoToggle:
        editProfileAuto = !editProfileAuto;
        dirty = true;
        break;
    case SAction::ProfileMethodSet:
        editProfileMethod = a.key;
        dirty = true;
        break;
    case SAction::ProfileSave:
        if (!profileChanged())
            break;
        if (host.standalone && !editProfileUuid.empty())
            host.standalone->updateProfile(editProfileUuid, editProfileAuto, editProfileMethod, editProfileAddrs,
                                           editProfileGateway, editProfileDns);
        closeDrawer();
        break;
    case SAction::ProfileDelete:
        if (drawerKind != SubDrawerKind::NetworkProfile || editProfileUuid != a.key)
            break;
        if (!confirmDelete) {
            activeField = TextField::None;
            syncKeyboardMode();
            confirmDelete = true;
            dirty = true;
            break;
        }
        confirmDelete = false;
        if (host.standalone && !a.key.empty())
            host.standalone->deleteProfile(a.key);
        if (drawerKind == SubDrawerKind::NetworkProfile && editProfileUuid == a.key)
            closeDrawer();
        break;
    case SAction::BtToggle:
        if (host.standalone)
            host.standalone->toggleBluetooth();
        break;
    case SAction::BtDiscoverableToggle:
        if (host.standalone)
            host.standalone->setBluetoothDiscoverable(!host.devices.bluetooth.discoverable);
        break;
    case SAction::BtScan:
        if (host.standalone)
            host.standalone->scanBluetooth();
        break;
    case SAction::BtDeviceConnect:
        if (host.standalone && !a.key.empty())
            host.standalone->toggleBluetoothDevice(a.key);
        break;
    case SAction::BtDevicePair:
        if (host.standalone && !a.key.empty())
            host.standalone->pairBluetoothDevice(a.key);
        break;
    case SAction::OpenBtDrawer:
        for (const auto &dev : host.devices.bluetooth.devices) {
            if (dev.address == a.key) {
                btDetailAddr = dev.address;
                btAliasInput = dev.alias.empty() ? dev.name : dev.alias;
                if (!host.audio)
                    host.audio = make_unique<Audio>();
                openDrawer(SubDrawerKind::BluetoothDetail);
                break;
            }
        }
        break;
    case SAction::BtTrustedToggle:
        if (host.standalone && !a.key.empty())
            host.standalone->setBluetoothTrusted(a.key, a.id != 0);
        break;
    case SAction::BtBlockedToggle:
        if (host.standalone && !a.key.empty())
            host.standalone->setBluetoothBlocked(a.key, a.id != 0);
        break;
    case SAction::BtAliasSave:
        if (host.standalone && !btDetailAddr.empty() && !btAliasInput.empty()) {
            host.standalone->setBluetoothAlias(btDetailAddr, btAliasInput);
            activeField = TextField::None;
            syncKeyboardMode();
            dirty = true;
        }
        break;
    case SAction::BtForget:
        if (host.standalone && !a.key.empty())
            host.standalone->forgetBluetoothDevice(a.key);
        closeDrawer();
        break;
    case SAction::BatterySpan:
        if (host.standalone && a.id > 0)
            host.standalone->setBatteryHistorySpan(a.id);
        break;
    case SAction::BatteryRefresh:
        if (host.standalone)
            host.standalone->refreshBatteryDetails();
        break;
    case SAction::LidToggle:
        if (host.standalone)
            host.standalone->toggleLid();
        break;
    case SAction::ReducedMotionSet:
    case SAction::ReduceEffectsToggle:
    case SAction::ChargeScheduleToggle:
    case SAction::ChargeDay:
    case SAction::ChargeScheduleStep:
    case SAction::ChargeScheduleSave: {
        if (host.config.managed)
            break;
        const auto &bat = host.devices.battery;
        powerError.clear();
        auto result = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
            auto &pw = doc["power"];
            if (!pw.is_object())
                pw = nlohmann::ordered_json::object();
            if (a.type == SAction::ReducedMotionSet || a.type == SAction::ReduceEffectsToggle) {
                if (a.type == SAction::ReducedMotionSet)
                    pw["energyMode"] = a.key;
                else {
                    if (!pw.contains("energyMode"))
                        pw["energyMode"] = "auto";
                    pw[a.key] = !pw.value(a.key, true);
                }
                return;
            }
            int mask = pw.value("chargeAllowDays", 79);
            string start = pw.value("chargeScheduleStart", bat.chargeScheduleStart);
            string end = pw.value("chargeScheduleEnd", bat.chargeScheduleEnd);
            bool enabled = pw.value("chargeScheduleEnabled", false);
            if (a.type == SAction::ChargeScheduleToggle) {
                enabled = bat.chargeDays < 0 || !enabled;
                if (bat.chargeDays < 0) {
                    start = "22:00";
                    end = "05:30";
                }
            } else if (a.type == SAction::ChargeDay) {
                mask ^= 1 << a.id;
                if (!mask) {
                    powerError = "请至少选择一天";
                    return;
                }
            } else if (a.type == SAction::ChargeScheduleStep) {
                auto &v = a.key == "start" ? start : end;
                int h = 0, m = 0;
                sscanf(v.c_str(), "%2d:%2d", &h, &m);
                const int t = (h * 60 + m + a.id * 15 + 1440) % 1440;
                char buf[12];
                snprintf(buf, sizeof(buf), "%02d:%02d", t / 60, t % 60);
                v = buf;
            } else {
                start = chargeStartInput;
                end = chargeEndInput;
            }
            if (start.size() != 5 || end.size() != 5 || !validEventTime(start) || !validEventTime(end) || start == end) {
                powerError = "请输入不同的起止时间，如 22:00";
                return;
            }
            pw["chargeScheduleEnabled"] = enabled;
            pw["chargeAllowDays"] = mask;
            pw["chargeScheduleStart"] = start;
            pw["chargeScheduleEnd"] = end;
            if (enabled)
                pw["chargeLimitPercent"] = 0;
        });
        if (!result.ok)
            powerError = "未能保存设置";
        if (powerError.empty()) {
            if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) {
                activeField = TextField::None;
                syncKeyboardMode();
            }
            if (host.onStandaloneConfigChanged)
                host.onStandaloneConfigChanged();
        }
        dirty = true;
        break;
    }
    case SAction::ChargeOnce:
        if (host.standalone)
            host.standalone->toggleFullOnce();
        break;
    case SAction::PowerProfileSet:
        if (host.standalone && !a.key.empty())
            host.standalone->setPowerProfile(a.key);
        break;
    case SAction::PowerKeepOnRebootToggle:
        if (host.standalone)
            host.standalone->setPowerKeepOnReboot(!host.devices.battery.powerKeepOnReboot);
        break;
    case SAction::ChargeThresholdToggle:
        if (host.standalone)
            host.standalone->setChargeThresholdEnabled(!host.devices.battery.chargeThresholdEnabled);
        break;
    case SAction::ChargeLimitOff:
        if (host.standalone)
            host.standalone->setChargeLimitPercent(0);
        break;
    case SAction::CalPrev:
    case SAction::CalNext: {
        ensureCalendarNow();
        int m = viewMonth + (a.type == SAction::CalPrev ? -1 : 1);
        int y = viewYear;
        if (m < 1) {
            m = 12;
            --y;
        } else if (m > 12) {
            m = 1;
            ++y;
        }
        viewYear = clamp(y, 1900, 2100);
        viewMonth = m;
        dirty = true;
        break;
    }
    case SAction::CalToday: {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        if (now) {
            viewYear = g_date_time_get_year(now);
            viewMonth = g_date_time_get_month(now);
            selectedDate = lunar::dateKeyFor(viewYear, viewMonth, g_date_time_get_day_of_month(now));
        }
        dirty = true;
        break;
    }
    case SAction::CalSelectDay:
        if (!a.key.empty()) {
            selectedDate = a.key;
            if (a.id > 0) {
                viewYear = a.id / 100;
                viewMonth = a.id % 100;
            }
            if (addEventOpen)
                editDateKey = selectedDate;
            dirty = true;
        }
        break;
    case SAction::CalToggleAddEvent:
        addEventOpen = !addEventOpen;
        setFold(Agenda, addEventOpen);
        if (addEventOpen) {
            newEventTitle.clear();
            newEventTime.clear();
            remoteEvent = false;
            editingEventId.clear();
            editDateKey = selectedDate;
            activeField = TextField::EventTitle;
            caretStartUs = micros();
        } else {
            activeField = TextField::None;
        }
        syncKeyboardMode();
        dirty = true;
        break;
    case SAction::CalAddEventSave:
        if (host.calendarStore && canAddEvent()) {
            if (editingEventId.empty())
                host.calendarStore->addEvent(editDateKey, newEventTitle, newEventTime);
            else if (!host.calendarStore->setEventSchedule(editingEventId, editDateKey, newEventTime, newEventTitle))
                break;
            selectedDate = editDateKey;
            viewYear = atoi(selectedDate.c_str());
            viewMonth = atoi(selectedDate.c_str() + 5);
            editingEventId.clear();
            setFold(Agenda, false);
            addEventOpen = false;
            newEventTitle.clear();
            newEventTime.clear();
            activeField = TextField::None;
            syncKeyboardMode();
            dirty = true;
        }
        break;
    case SAction::CalAddEventCancel:
        editingEventId.clear();
        setFold(Agenda, false);
        addEventOpen = false;
        newEventTitle.clear();
        newEventTime.clear();
        activeField = TextField::None;
        syncKeyboardMode();
        dirty = true;
        break;
    case SAction::CalToggleEventDone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->toggleEventDone(a.key);
            dirty = true;
        }
        break;
    case SAction::CalDeleteEvent:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->deleteEvent(a.key);
            if (editingEventId == a.key)
                editingEventId.clear();
            dirty = true;
        }
        break;
    case SAction::CalOpenTimeEdit:
        if (addEventOpen)
            break;
        for (const auto &ev : eventsForDate(selectedDate)) {
            if (ev.id != a.key)
                continue;
            addEventOpen = true;
            setFold(Agenda, true);
            remoteEvent = ev.readOnly;
            editingEventId = ev.id;
            editDateKey = ev.date;
            newEventTitle = ev.title;
            newEventTime = ev.time;
            activeField = remoteEvent ? TextField::EventTime : TextField::EventTitle;
            caretStartUs = micros();
            syncKeyboardMode();
            dirty = true;
            break;
        }
        break;
    case SAction::CalStepEditDate: {
        int y = 0, mo = 0, dy = 0;
        if (sscanf(editDateKey.c_str(), "%d-%d-%d", &y, &mo, &dy) == 3) {
            g_autoptr(GDateTime) dt = g_date_time_new_local(y, mo, dy, 12, 0, 0);
            if (dt) {
                g_autoptr(GDateTime) nxt = g_date_time_add_days(dt, a.id);
                if (nxt)
                    editDateKey = lunar::dateKeyFor(g_date_time_get_year(nxt), g_date_time_get_month(nxt),
                                                    g_date_time_get_day_of_month(nxt));
            }
        }
        dirty = true;
        break;
    }
    case SAction::TickTickToggle:
        addUrlOpen = !addUrlOpen;
        setFold(Subscription, addUrlOpen);
        activeField = addUrlOpen ? TextField::TickTickUrl : TextField::None;
        if (!addUrlOpen)
            ticktickNewUrl.clear();
        caretStartUs = micros();
        syncKeyboardMode();
        dirty = true;
        break;
    case SAction::ToggleFold: {
        const auto id = Fold(a.id);
        if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) {
            invoke({SAction::ChargeScheduleSave});
            if (!powerError.empty())
                break;
        }
        activeField = TextField::None;
        syncKeyboardMode();
        setFold(id, folds[id].to == 0.f);
        break;
    }
    case SAction::CalAddZone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->addWorldClock(a.key);
            setFold(Cities, false);
            dirty = true;
        }
        break;
    case SAction::CalRemoveZone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->removeWorldClock(a.key);
            dirty = true;
        }
        break;
    case SAction::TickTickAddUrl:
        if (host.calendarStore && validSubscription()) {
            if (host.calendarStore->addTickTickUrl(ticktickNewUrl)) {
                setFold(Subscription, false);
                addUrlOpen = false;
                ticktickNewUrl.clear();
                activeField = TextField::None;
                syncKeyboardMode();
                dirty = true;
            }
        }
        break;
    case SAction::TickTickRemoveUrl:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->removeTickTickUrl(a.key);
            dirty = true;
        }
        break;
    case SAction::TickTickRefresh:
        if (host.calendarStore)
            host.calendarStore->refreshTickTick();
        dirty = true;
        break;
    case SAction::FocusField:
        if ((activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) &&
            TextField(a.id) != activeField)
            invoke({SAction::ChargeScheduleSave});
        activeField = TextField(a.id);
        caretStartUs = micros();
        syncKeyboardMode();
        dirty = true;
        break;
    case SAction::DrawerBack:
        closeDrawer();
        break;
    }
}

// Bound both the clipboard owner's response time and the amount we retain.
// The worker owns no UI state; a focus change or keystroke discards its result.
static string readFieldClipboard() {
    FILE *pipe = popen("timeout 2s wl-paste -n -t text 2>/dev/null", "r");
    if (!pipe)
        return {};
    char data[4097];
    const size_t n = fread(data, 1, sizeof(data), pipe);
    if (pclose(pipe) != 0 || n == sizeof(data) || !g_utf8_validate(data, n, nullptr))
        return {};
    data[n] = 0;
    string value = data;
    return value.find_first_of("\r\n") == string::npos ? value : string{};
}

void RightSidebar::Impl::syncEditor() {
    auto *buf = fieldBuffer(activeField);
    if (editingField == activeField) {
        if (buf && (cursor > buf->size() || anchor > buf->size()))
            cursor = anchor = buf->size();
        return;
    }
    auto *ime = self.m_connection.textInputService();
    if (ime)
        ime->clearFocusedClient(this);
    composition.clear();
    editingField = activeField;
    cursor = anchor = buf ? buf->size() : 0;
    if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd)
        anchor = 0;
    if (ime && (activeField == TextField::EventTitle || activeField == TextField::HiddenSsid ||
                activeField == TextField::BtAlias))
        ime->setFocusedClient(self.wlSurface(), this, true);
}

TextInputState RightSidebar::Impl::textInputState() const {
    TextInputState state;
    state.sendSurroundingText = false;
    state.cursorRectX = imeX;
    state.cursorRectY = imeY;
    state.cursorRectHeight = 20;
    return state;
}

void RightSidebar::Impl::insertText(string_view value) {
    auto *buf = fieldBuffer(activeField);
    if (!buf || value.find_first_of("\r\n") != string::npos)
        return;
    const size_t first = min(cursor, anchor), last = max(cursor, anchor);
    const size_t limit = activeField == TextField::TickTickUrl ? 4096 : 512;
    if (last > buf->size() || buf->size() - (last - first) + value.size() > limit)
        return;
    buf->replace(first, last - first, value);
    cursor = anchor = first + value.size();
    caretStartUs = micros();
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::textInputApplyEdit(const TextInputEdit &edit) {
    if (editingField != activeField || closing)
        return;
    if (edit.hasCommitText)
        insertText(edit.commitText);
    composition = edit.hasPreedit ? edit.preeditText : "";
    if (edit.submit)
        submitActiveField();
    dirty = true;
    self.requestUpdate();
}

void RightSidebar::Impl::textInputResetPreedit() {
    composition.clear();
    dirty = true;
}

void RightSidebar::Impl::handleKey(const KeyboardEvent &e) {
    if (!e.pressed || closing || finished)
        return;
    if (activeField != TextField::None) {
        syncEditor();
        if (e.sym == XKB_KEY_Escape) {
            powerError.clear();
            if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) {
                chargeStartInput = host.devices.battery.chargeScheduleStart;
                chargeEndInput = host.devices.battery.chargeScheduleEnd;
            }
            activeField = TextField::None;
            syncKeyboardMode();
            dirty = true;
            self.requestUpdate();
            return;
        }
        if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
            if (!composition.empty())
                return;
            submitActiveField();
            self.requestUpdate();
            return;
        }
        if (e.sym == XKB_KEY_Tab) {
            if (activeField == TextField::HiddenSsid)
                activeField = TextField::HiddenPassword;
            else if (activeField == TextField::ProfileAddresses)
                activeField = TextField::ProfileGateway;
            else if (activeField == TextField::ProfileGateway)
                activeField = TextField::ProfileDns;
            else if (activeField == TextField::EventTitle)
                activeField = TextField::EventTime;
            else if (activeField == TextField::ChargeStart)
                activeField = TextField::ChargeEnd;
            else if (activeField == TextField::ChargeEnd)
                activeField = TextField::ChargeStart;
            syncEditor();
            caretStartUs = micros();
            dirty = true;
            self.requestUpdate();
            return;
        }
        if (auto *buf = fieldBuffer(activeField)) {
            bool shift = e.modifiers & KeyMod::Shift;
            size_t prev = cursor ? g_utf8_prev_char(buf->data() + cursor) - buf->data() : 0;
            size_t next = cursor < buf->size() ? g_utf8_next_char(buf->data() + cursor) - buf->data() : cursor;
            if (e.modifiers & KeyMod::Ctrl) {
                if (e.sym == XKB_KEY_a || e.sym == XKB_KEY_A) {
                    anchor = 0;
                    cursor = buf->size();
                } else if (!e.repeat && (e.sym == XKB_KEY_v || e.sym == XKB_KEY_V) && !paste.valid()) {
                    pasteField = activeField;
                    pasteStart = caretStartUs;
                    packaged_task<string()> read(readFieldClipboard);
                    paste = read.get_future();
                    thread(std::move(read)).detach();
                    return;
                } else if (!e.repeat && (e.sym == XKB_KEY_c || e.sym == XKB_KEY_C) && cursor != anchor &&
                           activeField != TextField::WifiPassword && activeField != TextField::HiddenPassword) {
                    thread([text = buf->substr(min(cursor, anchor), max(cursor, anchor) - min(cursor, anchor))] {
                        if (FILE *out = popen("wl-copy --type text/plain;charset=utf-8", "w")) {
                            fwrite(text.data(), 1, text.size(), out);
                            pclose(out);
                        }
                    }).detach();
                }
            } else if (e.sym == XKB_KEY_BackSpace || e.sym == XKB_KEY_Delete) {
                if (anchor == cursor)
                    anchor = e.sym == XKB_KEY_BackSpace ? prev : next;
                insertText("");
            } else if (e.sym == XKB_KEY_Left || e.sym == XKB_KEY_Right ||
                       e.sym == XKB_KEY_Home || e.sym == XKB_KEY_End) {
                cursor = e.sym == XKB_KEY_Home ? 0 : e.sym == XKB_KEY_End ? buf->size() :
                         e.sym == XKB_KEY_Left ? prev : next;
                if (!shift)
                    anchor = cursor;
            } else {
                char utf8[16]{};
                int n = xkb_keysym_to_utf8(e.sym, utf8, sizeof(utf8));
                if (n > 1 && static_cast<unsigned char>(utf8[0]) >= 0x20 && utf8[0] != 0x7f)
                    insertText(utf8);
            }
            caretStartUs = micros();
            dirty = true;
            self.requestUpdate();
        }
        return;
    }

    if (e.sym == XKB_KEY_Escape) {
        if (confirmDelete) {
            confirmDelete = false;
            dirty = true;
            self.requestUpdate();
            return;
        }
        if (drawerKind != SubDrawerKind::None) {
            closeDrawer();
            return;
        }
        self.hide();
        return;
    }
    if (e.sym == XKB_KEY_Up || e.sym == XKB_KEY_Down) {
        const int dir = e.sym == XKB_KEY_Up ? -1 : 1;
        const int next = (pageIdx + int(kPages.size()) + dir) % int(kPages.size());
        invoke({SAction::NavPage, next});
    }
}

// --- RightSidebar Public Surface API ---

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
    if (auto *ime = m_connection.textInputService())
        ime->clearFocusedClient(d.get());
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
                                                    ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-notification-center");
    if (!d->role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<RightSidebar *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<RightSidebar *>(p)->d->finished = true; }};
    zwlr_layer_surface_v1_add_listener(d->role, &listener, this);
    // Exact QuickShell TopBar.qml: right-anchored 930px surface (360 fling reserve + 400 content + 170 rail),
    // transparent background, dynamic input region restricted to visible panel only.
    zwlr_layer_surface_v1_set_size(d->role, uint32_t(kSurfaceW), 0);
    zwlr_layer_surface_v1_set_anchor(d->role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                  ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(d->role, -1);
    const int edge = d->host.config.height + d->host.config.margin;
    const bool bot = d->host.config.bottom;
    zwlr_layer_surface_v1_set_margin(d->role, bot ? 0 : edge, 0, bot ? edge : 0, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(d->role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
    setRunning(true);
    wl_surface_commit(m_surface);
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
    if ((d->pageIdx == 1 || d->pageIdx == 3) && !d->host.audio)
        d->host.audio = make_unique<Audio>();
    if (d->pageIdx == 4 && d->host.standalone)
        d->host.standalone->refreshBatteryDetails();
    d->closing = d->finished = false;
    d->scrollT.jump(0.f);
    d->drawerKind = SubDrawerKind::None;
    d->closingDrawerKind = SubDrawerKind::None;
    d->drawerT.jump(0.f);
    d->activeField = TextField::None;
    d->resetWifiForms();
    d->outgoingTitle.clear();
    d->titleSwapT.jump(1.f);
    d->waveT.jump(1.f);
    d->clockInit = false;
    d->ensureCalendarNow();
    for (int i = 0; i < 6; ++i)
        d->railSubT[i].jump(i == d->pageIdx ? 1.f : 0.f);
    d->dndSlotT.jump(d->pageIdx == 0 ? 1.f : 0.f);
    d->clearSlotT.jump(d->pageIdx == 0 ? 1.f : 0.f);
    d->netScanSlotT.jump(d->pageIdx == 2 ? 1.f : 0.f);
    d->btScanSlotT.jump(d->pageIdx == 3 ? 1.f : 0.f);
    d->reveal.jump(0.f);
    d->reveal.target(1.f);
    d->lastInputRegion.clear();
    d->syncKeyboardMode();
    d->syncInputRegion();
    if (d->role && m_surface)
        wl_surface_commit(m_surface);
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
    if (d->clearingAll) {
        d->clearingAll = false;
        d->clearQueue.clear();
        d->clearTailUs = 0;
    }
    d->closing = true;
    d->dragAction.reset();
    d->pressed.reset();
    d->reorder = {};
    d->activeField = TextField::None;
    d->resetWifiForms();
    d->syncKeyboardMode();
    d->syncInputRegion();
    d->reveal.target(0.f);
    trace("sidebar_closing");
    requestUpdate();
}

void RightSidebar::refresh() {
    d->dirty = true;
    requestUpdate();
}

long long RightSidebar::due() const {
    long long next = 0;
    if (!d->closing && d->pageIdx == 5 && d->clockDue)
        next = d->clockDue;
    if (!d->closing && d->clearingAll && d->clearNextUs)
        next = next ? min(next, d->clearNextUs) : d->clearNextUs;
    return next;
}

void RightSidebar::tick() {
    if (!d->closing && d->pageIdx == 5 && d->clockDue && micros() >= d->clockDue) {
        gint64 sec = g_get_real_time() / G_USEC_PER_SEC;
        d->clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        if (sec != d->lastClockSec) {
            d->lastClockSec = sec;
            g_autoptr(GDateTime) now = g_date_time_new_now_local();
            if (now) {
                const string today = lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                                       g_date_time_get_day_of_month(now));
                if (d->clockDateKey != today) {
                    refresh();
                } else {
                    d->syncClockDigits(false);
                    requestUpdate();
                }
            }
        }
    }
    if (!d->closing && d->clearingAll)
        requestUpdate();
}

void RightSidebar::pointer(const PointerEvent &e) {
    using P = PointerEvent::Type;
    if (d->closing || d->finished)
        return;
    d->px = e.sx;
    d->py = e.sy;
    if (e.type == P::Leave) {
        d->px = d->py = -1.f;
        d->pressed.reset();
        d->dragAction.reset();
        d->reorder = {};
        requestUpdate();
        return;
    }
    const auto *h = d->hit();
    if (e.type == P::Button && e.button == BTN_LEFT) {
        if (e.pressed) {
            if (h) {
                d->pressed = h->action;
                if (h->action.type == SAction::Volume || h->action.type == SAction::ChargeLimitSlider) {
                    d->dragAction = h->action;
                    d->dragRect = h->rect;
                    d->adjustSlider(h->action, h->rect);
                } else if (h->action.type == SAction::SectionHeader && h->action.id != 0 && d->pageIdx > 0 &&
                           d->contentNode && (d->px - d->contentNode->x()) >= (kSectionSurfaceW - 26.f)) {
                    d->reorder = {true, false, false, d->pageIdx, h->action.key, d->py, 0.f};
                } else if (h->action.type == SAction::RailSubItem && d->pageIdx > 0) {
                    d->reorder = {true, true, false, d->pageIdx, h->action.key, d->py, d->reorder.subColTopY};
                }
            } else if (d->activeField != TextField::None) {
                d->activeField = TextField::None;
                d->syncKeyboardMode();
                d->dirty = true;
            }
        } else {
            if (d->dragAction) {
                d->adjustSlider(*d->dragAction, d->dragRect);
            } else if (d->reorder.active && d->reorder.dragging) {
                d->saveSectionLayout();
                d->dirty = true;
            } else if (h && d->pressed == h->action) {
                d->invoke(h->action);
            }
            d->dragAction.reset();
            d->pressed.reset();
            d->reorder = {};
        }
    } else if (e.type == P::Motion) {
        if (d->dragAction) {
            d->adjustSlider(*d->dragAction, d->dragRect);
        } else if (d->reorder.active) {
            if (!d->reorder.dragging && fabsf(d->py - d->reorder.startY) >= 6.f) {
                d->reorder.dragging = true;
                d->dirty = true;
            }
            if (d->reorder.dragging) {
                auto &order = d->sectionOrders[d->reorder.page];
                auto it = ranges::find(order, d->reorder.key);
                if (it != order.end() && order.size() > 1) {
                    const int curIdx = int(it - order.begin());
                    int targetIdx = curIdx;
                    if (d->reorder.fromRail) {
                        targetIdx = clamp(int(floor((d->py - d->reorder.subColTopY) / kRailSubRowH)), 0,
                                          int(order.size()) - 1);
                    } else {
                        const float contentY = (d->py - kTitleBandH) + d->scrollT.current;
                        for (int mi = 0; mi < int(d->sectionMetrics.size()); ++mi) {
                            const auto &m = d->sectionMetrics[mi];
                            if (contentY >= m.topY && contentY <= m.bottomY) {
                                auto mit = ranges::find(order, m.key);
                                if (mit != order.end())
                                    targetIdx = int(mit - order.begin());
                                break;
                            }
                        }
                    }
                    if (targetIdx != curIdx) {
                        string moved = order[curIdx];
                        order.erase(order.begin() + curIdx);
                        order.insert(order.begin() + targetIdx, std::move(moved));
                        d->saveSectionLayout();
                        d->dirty = true;
                    }
                }
            }
        }
    } else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        auto delta = e.axisValue120 ? e.axisValue120 : e.axisValue;
        if (!delta || (e.time && e.time == d->lastWheel))
            return;
        d->lastWheel = e.time;
        d->followingFold = Impl::FoldCount;
        if (h && h->action.type == SAction::FocusField &&
            (TextField(h->action.id) == TextField::ChargeStart || TextField(h->action.id) == TextField::ChargeEnd)) {
            d->invoke({SAction::ChargeScheduleStep, delta > 0 ? -1 : 1, Audio::Output, 0,
                       TextField(h->action.id) == TextField::ChargeStart ? "start" : "end"});
        } else if (h && h->action.type == SAction::Volume) {
            if (auto *dev = d->findAudio(h->action.kind, h->action.device); dev && dev->volumeWritable)
                d->host.audio->setVolume(h->action.kind, h->action.device,
                                         clamp(dev->volume + (delta > 0 ? -1 : 1) * d->host.config.volumeStep, 0, 150));
        } else if (d->drawerKind != SubDrawerKind::None && d->drawerT.current > 0.5f) {
            d->drawerScrollT.target(clamp(d->drawerScrollT.to + (delta > 0 ? 1.f : -1.f) * 80.f, 0.f, d->drawerMaxScroll));
        } else {
            d->scrollT.target(clamp(d->scrollT.to + (delta > 0 ? 1.f : -1.f) * 80.f, 0.f, d->maxScroll));
        }
    }
    requestUpdate();
}

void RightSidebar::keyboard(const KeyboardEvent &e) { d->handleKey(e); }
