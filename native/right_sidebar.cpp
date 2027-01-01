#include "right_sidebar_impl.h"

using namespace std;
using namespace lazer;
using namespace sidebar;

namespace {
void renderHistoryNoticeCard(Node &parent, Renderer &r, AppIndex &index, const Notices::Entry &n, float w,
                             const Look &look, const function<void(SAction, SRect, float)> &addHit) {
    vector<CardHit> hits;
    renderCard(parent, r, index, n, w, look, [&](CardHit h) { hits.push_back(std::move(h)); });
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

bool validEventTime(string_view time) {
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

string readFieldClipboard() {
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

string formatNoticeTime(int64_t tsMs) {
    if (tsMs <= 0)
        return {};
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(tsMs / 1000);
    if (!dt)
        return {};
    g_autofree char *s = g_date_time_format(dt, "%H:%M");
    return s ? string(s) : string{};
}
} // namespace

RightSidebar::Impl::Impl(Controls &h, WaylandConnection &w, RenderContext &ctx, wl_output *out)
    : host(h), wayland(w) {
    drawerT.jump(0.f);
    ensureCalendarNow();
    ShellConfig cfg{
        .edge = Edge::Right,
        .layerNamespace = "afloat-notification-center",
        .innerReserveW = kFlingReserveW,
        .railExpandedKey = "notificationCenterSidebarExpanded",
        .sectionLayoutKey = "sidebarSectionLayoutJson",
        .collapsedSectionsKey = "rightSidebarCollapsedSections",
        .allowFlingOverflow = true,
    };
    shell = make_unique<SidebarShell>(host, wayland, ctx, std::move(cfg), *this, out);
}

RightSidebar::Impl::~Impl() {
    if (auto *ime = wayland.textInputService())
        ime->clearFocusedClient(this);
    shell.reset();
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
    for (const auto &c : host.audio->cards)
        if (c.isBluetooth && !c.btAddress.empty() && c.btAddress == upper)
            return &c;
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
    return shell->drawLine(parent, r, text, x, cy, maxWidth, size, weight, dim, customColor);
}

Label *RightSidebar::Impl::monoLine(Node &parent, Renderer &r, string_view text, float x, float cy, float maxWidth,
                                    float size, FontWeight weight, bool dim, optional<Color> customColor,
                                    bool rightAlign) {
    return shell->drawMonoLine(parent, r, text, x, cy, maxWidth, size, weight, dim, customColor, rightAlign);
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
    shell->addSpinner(parent, x, y, size);
}

void RightSidebar::Impl::registerWave(Node *node, float x, float y) { shell->registerWave(node, x, y); }

SectionBuild RightSidebar::Impl::beginSection(Node &parent, Renderer &r, float y, string_view key, string_view title,
                                              string_view iconRel, string_view summary, optional<Color> summaryCol,
                                              bool summaryMono, bool draggable) {
    return shell->beginSection(parent, r, y, key, title, iconRel, summary, summaryCol, summaryMono, draggable, originX,
                               originY);
}

float RightSidebar::Impl::finishSection(SectionBuild &sb, float bodyContentH, float viewH) {
    return shell->finishSection(
        sb, bodyContentH, viewH,
        [&](float cutY) {
            erase_if(regions, [&](const SRegion &reg) { return reg.layer == SRegion::Content && reg.rect.y >= cutY; });
        },
        originX, originY);
}

void RightSidebar::Impl::splitSliderRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                        string_view valueTxt, float frac, SAction act, int sliderVal, bool muted,
                                        bool enabled, SRegion::Layer layer) {
    auto built = ui_controls::buildSplitSliderRow(parent, r, x, y, w, labelTxt, valueTxt, frac, look,
                                                  host.config.monoFontFamily, muted, enabled);
    if (enabled) {
        addAction(parent, {built.layout.trackX, built.layout.trackY, built.layout.trackW, built.layout.trackH},
                  std::move(act), built.radius, layer);
        regions.back().slider = {built.track, built.fill, sliderVal};
    }
}

void RightSidebar::Impl::toggleRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                   bool checked, SAction act, bool enabled, SRegion::Layer layer,
                                   string_view subTxt) {
    auto built = ui_controls::buildToggleCard(parent, r, x, y, w, labelTxt, subTxt, checked, look, enabled, false);
    if (enabled) {
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius, layer);
        originX = sx;
        originY = sy;
        regions.back().pressNode = built.row;
        regions.back().toggleSw = built.sw;
        regions.back().toggleX = w - 12.f - ui_controls::kSwitchTrackW;
        regions.back().toggleY = round((built.height - ui_controls::kSwitchTrackH) * 0.5f);
        regions.back().toggleChecked = checked;
    }
}

void RightSidebar::Impl::actionButton(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                      string_view iconSvg, SAction act, bool active, bool enabled, bool busy,
                                      bool danger, SRegion::Layer layer) {
    auto built = ui_controls::buildActionButton(parent, r, x, y, w, labelTxt, iconSvg, look, active, enabled, busy,
                                                danger, false, false);
    if (built.spinner)
        shell->registerSpinner(built.spinner);
    if (enabled) {
        const float sx = originX, sy = originY;
        originX += x;
        originY += y;
        addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius, layer);
        originX = sx;
        originY = sy;
        regions.back().pressNode = built.row;
        regions.back().hover->setFill(built.hoverColor);
    }
}

void RightSidebar::Impl::selectableRow(Node &parent, Renderer &r, float x, float y, float w, string_view labelTxt,
                                       string_view stateTxt, bool selected, SAction act, optional<Color> stateColor,
                                       SRegion::Layer layer) {
    auto built =
        ui_controls::buildSelectableRow(parent, r, x, y, w, labelTxt, stateTxt, selected, look, stateColor, false);
    const float sx = originX, sy = originY;
    originX += x;
    originY += y;
    addAction(*built.row, {0.f, 0.f, w, built.height}, std::move(act), built.radius, layer);
    originX = sx;
    originY = sy;
    regions.back().pressNode = built.row;
}

bool RightSidebar::Impl::profileChanged() const {
    for (const auto &sp : host.devices.network.savedProfiles)
        if (sp.uuid == editProfileUuid)
            return editProfileAuto != sp.autoconnect ||
                   editProfileMethod != (sp.ip4Method.empty() ? "auto" : sp.ip4Method) ||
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
    const Color well = inputWellSurface(look);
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
        shown = ui_controls::maskUtf8Password(value);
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
            place(*box(*clip, withAlpha(accent, .32f), 2.f), left + min(other, offset), 6.f, fabsf(other - offset),
                  22.f);
        }
        if (auto *cn = shell->contentNode())
            imeX = int(cn->x() + originX + caretX);
        imeY = int(originY + y + 7.f);
        if (auto *ime = wayland.textInputService())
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

bool RightSidebar::Impl::calEasterActive(long long nowUs) const {
    if (calEasterTier == clock_easter::Tier::None || calEasterUntil <= 0)
        return false;
    if (nowUs < 0)
        nowUs = micros();
    return nowUs < calEasterUntil;
}

void RightSidebar::Impl::triggerClockRollover(clock_easter::Tier tier) {
    if (tier == clock_easter::Tier::None)
        return;
    const long long nowUs = micros();
    const auto spec = clock_easter::specFor(tier);
    calEasterTier = tier;
    calEasterStart = nowUs;
    calEasterUntil = nowUs + static_cast<long long>(spec.celebrationMs) * 1000LL;
    calEasterSeenSeq = host.clockRollover.seq;

    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    if (now) {
        const int h = g_date_time_get_hour(now);
        const int mi = g_date_time_get_minute(now);
        const int s = g_date_time_get_second(now);
        const int vals[6] = {h / 10, h % 10, mi / 10, mi % 10, s / 10, s % 10};
        for (int i = 0; i < 6; ++i) {
            clockDigits[i].startSpin(vals[i], spec.clockLaps[i],
                                     nowUs + static_cast<long long>(i * spec.clockStaggerMs) * 1000LL,
                                     spec.clockDurMs[i], reduce);
        }
        clockInit = true;
    }
    ensureCalendarNow();
    const int hvals[6] = {(viewYear / 1000) % 10, (viewYear / 100) % 10, (viewYear / 10) % 10,
                          viewYear % 10,          viewMonth / 10,        viewMonth % 10};
    for (int i = 0; i < 6; ++i) {
        if (spec.calHeaderLaps[i] > 0) {
            calHeaderDigits[i].startSpin(hvals[i], spec.calHeaderLaps[i],
                                         nowUs + static_cast<long long>(i * spec.calHeaderStaggerMs) * 1000LL,
                                         spec.calHeaderDurMs[i], reduce);
        } else {
            calHeaderDigits[i].snapTo(hvals[i]);
        }
    }
    if (shell->activePageIndex() == 5) {
        shell->refresh();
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
            cd.snapTo(vals[i]);
        } else if (cd.active && cd.easter) {
            if (cd.target != vals[i]) {
                int delta = vals[i] - cd.target;
                if (delta < 0)
                    delta += 10;
                cd.target = vals[i];
                cd.to += float(delta);
            }
        } else if (cd.target != vals[i]) {
            cd.startNormal(vals[i], tnow, 180, reduce);
        }
        cd.applyPositions();
    }
    clockInit = true;
}

float RightSidebar::Impl::buildNotifications(Node &body, Renderer &r, float viewH, string_view filterQuery) {
    notifCardY.clear();
    const bool filtering = !filterQuery.empty();
    vector<const Notices::Entry *> rows;
    for (const auto &n : host.notices->history) {
        if (flingingIds.contains(n.id) || pendingRemoveIds.contains(n.id))
            continue;
        if (!filtering && stickyOnly && !n.sticky)
            continue;
        if (filtering) {
            const string hay = fold(n.app + " " + n.summary + " " + n.body + (n.sticky ? " 置顶 sticky" : ""));
            if (!hay.contains(filterQuery))
                continue;
        }
        rows.push_back(&n);
    }
    ranges::stable_sort(rows, [](const auto *a, const auto *b) { return a->timestamp > b->timestamp; });

    if (rows.empty()) {
        if (clearQueue.empty() && flingingCards.empty()) {
            const string msg = filtering ? "无匹配通知"
                                         : (stickyOnly ? "暂无置顶通知"
                                                       : (host.notices->connected ? "暂无通知" : "通知服务不可用"));
            auto *emptyLbl = label(body, msg, 15.f, secondary, FontWeight::Normal);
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
        renderHistoryNoticeCard(*cardNode, r, host.index, *n, cardW, look, [&](SAction act, SRect hitR, float rad) {
            addAction(*cardNode, hitR, std::move(act), rad, SRegion::Content);
        });
        originX = sx;
        originY = sy;
        registerWave(cardNode, cardX, cy);
        cy += ch + 6.f;
    }
    if (pendingNoticeJumpId) {
        if (auto it = notifCardY.find(pendingNoticeJumpId); it != notifCardY.end()) {
            shell->setScrollTarget(max(0.f, it->second - 12.f), false);
            flash = SAction{SAction::NoticeRead, 0, Audio::Output, pendingNoticeJumpId};
            flashStart = micros();
        }
        pendingNoticeJumpId = 0;
    }
    return cy + 8.f;
}

vector<SearchHit> RightSidebar::Impl::searchNotifications(string_view q) const {
    vector<SearchHit> out;
    vector<const Notices::Entry *> rows;
    for (const auto &n : host.notices->history)
        if (!flingingIds.contains(n.id) && !pendingRemoveIds.contains(n.id))
            rows.push_back(&n);
    ranges::stable_sort(rows, [](const auto *a, const auto *b) { return a->timestamp > b->timestamp; });
    for (const auto *n : rows) {
        const string hay = fold(n->app + " " + n->summary + " " + n->body + (n->sticky ? " 置顶 sticky" : ""));
        if (!hay.contains(q))
            continue;
        string sub = n->app;
        if (!n->body.empty())
            sub += (sub.empty() ? "" : " · ") + n->body;
        string st = n->sticky ? "置顶" : formatNoticeTime(n->timestamp);
        out.push_back({.pageIdx = 0,
                       .sectionKey = n->sticky ? "sticky" : "all",
                       .itemKey = to_string(n->id),
                       .rowIndex = int(n->id),
                       .title = n->summary.empty() ? (n->app.empty() ? "通知" : n->app) : n->summary,
                       .subtitle = std::move(sub),
                       .stateText = std::move(st),
                       .iconRel = n->sticky ? "icons/pin.svg" : "icons/bell.svg",
                       .accentState = n->sticky || n->unread});
    }
    return out;
}

// --- SidebarDelegate implementation ---

PageMeta RightSidebar::Impl::pageMeta(int idx) const {
    const auto &p = kRightPages[size_t(clamp(idx, 0, int(kRightPages.size()) - 1))];
    return {
        .key = p.key,
        .title = p.title,
        .iconPath = p.iconPath,
        .allowUnclippedContent = (idx == 0),
        .retainedBody = false,
        .bodyInsetX = kDefaultBodyInsetX,
        .bodyW = kDefaultBodyW,
    };
}

string RightSidebar::Impl::pageBadge(int idx) const {
    if (idx == 0) {
        const int unread = int(ranges::count_if(host.notices->history, &Notices::Entry::unread));
        return unread > 0 ? to_string(unread) : string{};
    }
    if (idx == 1 && host.audio) {
        int streams = 0;
        for (const auto &d : host.audio->devices)
            if (d.kind == Audio::Stream || d.kind == Audio::CaptureStream)
                ++streams;
        return streams > 0 ? to_string(streams) : string{};
    }
    if (idx == 3) {
        int conn = 0;
        for (const auto &dev : host.devices.bluetooth.devices)
            if (dev.connected)
                ++conn;
        return conn > 0 ? to_string(conn) : string{};
    }
    if (idx == 4) {
        const int batPct = (host.devices.battery.known && host.devices.battery.available && host.devices.battery.ready)
                               ? host.devices.battery.percent
                               : host.status.battery;
        return batPct >= 0 ? (to_string(batPct) + "%") : string{};
    }
    if (idx == 5) {
        const int evs = todayPendingEventCount();
        return evs > 0 ? to_string(evs) : string{};
    }
    return {};
}

set<string> RightSidebar::Impl::filterActiveSubKeys(int idx) const {
    if (idx == 0)
        return {stickyOnly ? "sticky" : "all"};
    return {};
}

bool RightSidebar::Impl::onFilterSubClick(int idx, string_view subKey) {
    if (idx != 0)
        return false;
    const bool wantSticky = (subKey == "sticky");
    if (stickyOnly == wantSticky) {
        shell->toggleRail();
        return false;
    }
    stickyOnly = wantSticky;
    return true;
}

vector<BottomAction> RightSidebar::Impl::bottomActions(int idx) const {
    auto *self = const_cast<Impl *>(this);
    if (idx == 0) {
        const bool dnd = host.notices->dnd;
        return {
            {"dnd", dnd ? "icons/bell-off.svg" : "icons/bell.svg", "勿扰模式", dnd, false,
             [self] { self->invoke({SAction::Dnd, 0, Audio::Output, 0, "", "", SAction::Shortcut}); }},
            {"clear", "icons/check.svg", "清空通知", false, false,
             [self] { self->invoke({SAction::ClearAll, 0, Audio::Output, 0, "", "", SAction::Shortcut}); }},
        };
    }
    if (idx == 2) {
        const bool scanning = host.devices.network.scanning;
        return {
            {"netScan", "icons/search.svg", scanning ? "正在扫描…" : "扫描网络", scanning, scanning,
             [self] { self->invoke({SAction::WifiScan, 0, Audio::Output, 0, "", "", SAction::Shortcut}); }},
        };
    }
    if (idx == 3) {
        const bool scanning = host.devices.bluetooth.scanning;
        return {
            {"btScan", "icons/search.svg", scanning ? "正在扫描…" : "扫描设备", scanning, scanning,
             [self] { self->invoke({SAction::BtScan, 0, Audio::Output, 0, "", "", SAction::Shortcut}); }},
        };
    }
    return {};
}

float RightSidebar::Impl::buildImmediatePage(int idx, Node &body, Renderer &r, float viewH, string_view foldedQuery) {
    originX = 0.f;
    buildOriginY = shell->topChromeHeight() - shell->scrollY();
    originY = buildOriginY;
    followBottom = 0.f;
    audioMenuRect = {};
    audioMenuCount = 0;

    float totalLen = 0.f;
    switch (idx) {
    case 0: totalLen = buildNotifications(body, r, viewH, foldedQuery); break;
    case 1: totalLen = buildAudio(body, r, viewH, foldedQuery); break;
    case 2: totalLen = buildNetwork(body, r, viewH, foldedQuery); break;
    case 3: totalLen = buildBluetooth(body, r, viewH, foldedQuery); break;
    case 4: totalLen = buildBattery(body, r, viewH, foldedQuery); break;
    case 5: totalLen = buildCalendar(body, r, viewH, foldedQuery); break;
    default: break;
    }

    if (followingFold != FoldCount) {
        shell->setScrollFollowBottom(followBottom, viewH);
        if (folds[followingFold].current == 1.f)
            followingFold = FoldCount;
    }
    return totalLen;
}

void RightSidebar::Impl::clearOverlayNodes() {
    previousRegions = std::move(regions);
    regions.clear();
    for (auto &cd : clockDigits)
        cd.clearNodes();
    for (auto &hd : calHeaderDigits)
        hd.clearNodes();
    calCellAnims.clear();
    calDateLbl = nullptr;
    calYearBadge = nullptr;
    calYearBadgeLbl = nullptr;
    if (auto *cn = shell->contentNode()) {
        if (waitLayer) cn->removeChild(waitLayer);
        if (flingLayer) cn->removeChild(flingLayer);
        if (drawerClip) cn->removeChild(drawerClip);
    }
    waitLayer = flingLayer = drawerClip = drawerNode = drawerScrollClip = drawerScrollBody = nullptr;
    for (auto &fc : flingingCards)
        fc.node = nullptr;
}

void RightSidebar::Impl::buildOverlays(Node &contentNode, Renderer &r, float topChromeH, float viewH) {
    if (!clearQueue.empty()) {
        waitLayer = child<Node>(contentNode);
        waitLayer->setZIndex(3);
        place(*waitLayer, 0.f, topChromeH, kContentW, viewH);
        waitLayer->setClipChildren(false);
        for (const auto &[entry, screenY] : clearQueue) {
            const float ch = cardHeight(entry);
            auto *waitNode = child<Node>(*waitLayer);
            place(*waitNode, 20.f, round(screenY), 360.f, ch);
            renderHistoryNoticeCard(*waitNode, r, host.index, entry, 360.f, look, [](SAction, SRect, float) {});
        }
    }
    if (!flingingCards.empty()) {
        flingLayer = child<Node>(contentNode);
        flingLayer->setZIndex(5);
        place(*flingLayer, 0.f, topChromeH, kContentW, viewH);
        flingLayer->setClipChildren(false);
        for (auto &fc : flingingCards) {
            const float ch = cardHeight(fc.entry);
            fc.node = child<Node>(*flingLayer);
            place(*fc.node, round(fc.startX + fc.dragX), round(fc.startY + fc.dragY), 360.f, ch);
            fc.node->setTransformOrigin(180.f, ch / 2.f);
            renderHistoryNoticeCard(*fc.node, r, host.index, fc.entry, 360.f, look, [](SAction, SRect, float) {});
        }
    }
    if (drawerKind != SubDrawerKind::None || drawerT.current > 0.005f)
        buildSubDrawer(contentNode, r, topChromeH, viewH);
}

void RightSidebar::Impl::onAfterRebuild() {
    const float nextOy = shell->topChromeHeight() - shell->scrollY();
    const float deltaY = nextOy - buildOriginY;
    if (fabsf(deltaY) > 0.01f) {
        for (auto &reg : regions)
            if (reg.layer == SRegion::Content)
                reg.rect.y += deltaY;
        if (audioMenuRect.w > 0.f)
            audioMenuRect.y += deltaY;
    }
    for (auto &old : previousRegions) {
        if (!old.level.current && !old.level.to && !old.slider.track)
            continue;
        auto it = ranges::find(regions, old.action, &SRegion::action);
        if (it != regions.end()) {
            it->level = old.level;
            if (it->slider.track)
                it->slider.follow(old.slider, reduce);
        }
    }
    previousRegions.clear();
}

void RightSidebar::Impl::onLookChanged(const SidebarColors &c) {
    look = c.look;
    panelBg = c.panelBg;
    sectionBg = c.sectionBg;
    cardBg = c.cardBg;
    actionBg = c.actionBg;
    actionHover = c.actionHover;
    primaryHover = c.primaryHover;
    dividerCol = c.dividerCol;
    inkColor = c.inkColor;
    secondary = c.secondary;
    accent = c.accent;
    selectedFill = c.selectedFill;
    notifRailBg = c.notifRailBg;
    greenCol = c.greenCol;
    amberCol = c.amberCol;
    errorCol = c.errorCol;
    reduce = c.reduce;
}

void RightSidebar::Impl::onBeforeCrossPageSearch() {
    if (!host.audio)
        host.audio = make_unique<Audio>();
}

vector<SearchHit> RightSidebar::Impl::searchPage(int idx, string_view foldedQuery) {
    switch (idx) {
    case 0: return searchNotifications(foldedQuery);
    case 1: return searchAudio(foldedQuery);
    case 2: return searchNetwork(foldedQuery);
    case 3: return searchBluetooth(foldedQuery);
    case 4: return searchBattery(foldedQuery);
    case 5: return searchCalendar(foldedQuery);
    default: return {};
    }
}

void RightSidebar::Impl::onSearchQueryChanged(string_view foldedQuery) {
    if (!foldedQuery.empty() && drawerKind != SubDrawerKind::None)
        closeDrawer();
}

void RightSidebar::Impl::onJumpToHit(const SearchHit &hit) {
    if (hit.pageIdx == 0) {
        if (hit.sectionKey == "sticky")
            stickyOnly = false; // show full list so jumped card is guaranteed visible
        if (hit.rowIndex > 0)
            pendingNoticeJumpId = uint32_t(hit.rowIndex);
    } else if (hit.pageIdx == 5 && !hit.targetDate.empty()) {
        int y = 0, m = 0, day = 0;
        if (sscanf(hit.targetDate.c_str(), "%d-%d-%d", &y, &m, &day) == 3 && y > 0 && m >= 1 && m <= 12) {
            viewYear = y;
            viewMonth = m;
            selectedDate = hit.targetDate;
        }
    }
}

void RightSidebar::Impl::onPageSwitched(int /*oldPage*/, int newPage) {
    followingFold = FoldCount;
    closeDrawer();
    audioDropdown.jumpClosed();
    setActiveField(TextField::None);
    resetWifiForms();
    clockInit = false;
    if ((newPage == 1 || newPage == 3) && !host.audio)
        host.audio = make_unique<Audio>();
    if (newPage == 4 && host.standalone)
        host.standalone->refreshBatteryDetails();
}

void RightSidebar::Impl::onSectionCollapsed(int pageIdx, string_view secKey) {
    if (pageIdx == 1 && audioDropdown.isOpen()) {
        if ((secKey == "apps" && audioDropdown.openId.starts_with("stream:")) ||
            (secKey == "config" && audioDropdown.openId.starts_with("card:"))) {
            audioDropdown.close(reduce);
            shell->markDirty();
        }
    }
}

void RightSidebar::Impl::onOpen(int idx) {
    if ((idx == 1 || idx == 3) && !host.audio)
        host.audio = make_unique<Audio>();
    if (idx == 4 && host.standalone)
        host.standalone->refreshBatteryDetails();
    drawerKind = SubDrawerKind::None;
    closingDrawerKind = SubDrawerKind::None;
    drawerT.jump(0.f);
    audioDropdown.jumpClosed();
    historySpanInit = false;
    netMethodInit = false;
    activeField = TextField::None;
    resetWifiForms();
    clockInit = false;
    ensureCalendarNow();
}

void RightSidebar::Impl::onClose() {
    if (clearingAll) {
        clearingAll = false;
        clearQueue.clear();
    }
    dragAction.reset();
    pressed.reset();
    audioDropdown.jumpClosed();
    activeField = TextField::None;
    resetWifiForms();
    releaseLegacyEditor();
}

void RightSidebar::Impl::onPrepareBegin(bool &movingOut, bool &needRebuild) {
    moving = false;
    if (audioDropdown.advance(reduce)) {
        movingOut = true;
        needRebuild = true;
    }
    for (auto &slide : folds) {
        if (slide.current != slide.to) {
            movingOut |= slide.advance(slowMs, reduce, Ease::OutCubic);
            needRebuild = true;
        }
    }
    for (auto *slide : {&profileSlide, &energySlide, &historySpanSlide, &netMethodSlide}) {
        if (slide->current != slide->to) {
            movingOut |= slide->advance(barFillSettle, reduce);
            needRebuild = true;
        }
    }
    if (drawerScrollT.advance(drawerMaxScroll, reduce)) {
        movingOut = true;
        needRebuild = true;
    }
    if (drawerT.to != drawerT.current) {
        movingOut |= drawerT.advance(slowMs, reduce, Ease::OutQuint);
        if (drawerT.current <= 0.005f && drawerT.to <= 0.f) {
            drawerKind = SubDrawerKind::None;
            closingDrawerKind = SubDrawerKind::None;
            needRebuild = true;
        }
    }

    const long long nowUs = micros();
    if (clearingAll) {
        if (!clearQueue.empty() && nowUs >= clearNextUs) {
            auto [entry, screenY] = std::move(clearQueue.front());
            clearQueue.erase(clearQueue.begin());
            startNotificationFling(entry, screenY, true);
            clearNextUs = nowUs + 40000LL;
        }
        if (clearQueue.empty() && flingingCards.empty()) {
            clearingAll = false;
            needRebuild = true;
        } else {
            movingOut = true;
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
    if (activeField != TextField::None) {
        movingOut = true;
        static long long lastBlinkHalfSec = 0;
        const long long halfSec = (nowUs - caretStartUs) / 500000LL;
        if (halfSec != lastBlinkHalfSec) {
            lastBlinkHalfSec = halfSec;
            needRebuild = true;
        }
    }

    if (!pendingRemoveIds.empty()) {
        const size_t before = pendingRemoveIds.size();
        erase_if(pendingRemoveIds, [&](uint32_t id) {
            return ranges::none_of(host.notices->history, [&](const Notices::Entry &n) { return n.id == id; });
        });
        if (pendingRemoveIds.size() != before)
            needRebuild = true;
    }
}

void RightSidebar::Impl::updateOverlays(float topChromeH, float /*viewH*/, bool &movingOut) {
    movingOut |= moving;
    if (drawerNode) {
        const float dp = reduce ? drawerT.to : drawerT.current;
        drawerNode->setPosition(round(kContentW * (1.f - dp)), 0.f);
    }

    const long long nowUs = micros();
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
                    flingingIds.erase(fc.entry.id);
                    return true;
                }
                return false;
            });
            shell->markDirty();
        }
        movingOut = true;
    }

    if (shell->activePageIndex() == 5) {
        const long long nowUs = micros();
        const bool celebrating = calEasterActive(nowUs);
        const float celebMs = celebrating ? float(nowUs - calEasterStart) / 1000.f : 0.f;
        const auto spec = celebrating ? clock_easter::specFor(calEasterTier) : clock_easter::Spec{};
        const Color celebCol =
            celebrating ? clock_easter::celebrationColor(calEasterTier, accent, host.light, celebMs) : accent;
        for (auto &cd : clockDigits) {
            movingOut |= cd.advance(nowUs, reduce);
            if (celebrating) {
                const bool spinning = cd.active && cd.easter;
                cd.setColor(spinning ? celebCol : blendColor(inkColor, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.55f : 0.25f),
                            secondary, spinning);
            } else {
                cd.setColor(inkColor, inkColor, true);
            }
        }
        for (auto &hd : calHeaderDigits) {
            movingOut |= hd.advance(nowUs, reduce);
            if (celebrating) {
                const bool spinning = hd.active && hd.easter;
                hd.setColor(spinning ? celebCol : blendColor(inkColor, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.6f : 0.25f),
                            secondary, spinning);
            } else {
                hd.setColor(inkColor, inkColor, true);
            }
        }
        if (celebrating) {
            movingOut = true;
            if (calDateLbl)
                calDateLbl->setColor(blendColor(secondary, celebCol, calEasterTier == clock_easter::Tier::Year ? 0.9f : 0.65f));
            if (calYearBadge && calYearBadgeLbl) {
                calYearBadge->setBorder(celebCol, 1.f);
                calYearBadge->setFill(withAlpha(celebCol, host.light ? 0.16f : 0.22f));
                calYearBadgeLbl->setColor(celebCol);
            }
            if (!reduce) {
                for (const auto &c : calCellAnims) {
                    if (!c.wrap)
                        continue;
                    float delayMs = 0.f;
                    if (calEasterTier == clock_easter::Tier::Year)
                        delayMs = float(c.row + c.col) * float(spec.calCellStaggerMs);
                    else if (calEasterTier == clock_easter::Tier::Month)
                        delayMs = float(c.row) * 70.f + float(c.col) * 14.f;
                    else
                        delayMs = c.isToday ? 0.f : float(c.row * 7 + c.col) * 8.f;
                    const float localMs = celebMs - delayMs;
                    float lift = 0.f;
                    float glow = 0.f;
                    if (localMs > 0.f && localMs < 520.f) {
                        const float p = unit(localMs / 520.f);
                        const float pulse = sinf(p * 3.14159265f);
                        const float amp = (calEasterTier == clock_easter::Tier::Day && !c.isToday)
                                              ? 0.f
                                              : spec.calCellLiftPx * (c.isToday ? 1.35f : 1.f);
                        lift = -amp * pulse;
                        glow = pulse * (c.isToday ? 1.f : (calEasterTier == clock_easter::Tier::Year ? 0.55f : 0.3f));
                    }
                    c.wrap->setPosition(c.baseX, round(c.baseY + lift));
                    if (c.bg && !c.isToday && calEasterTier != clock_easter::Tier::Day) {
                        c.bg->setFill(withAlpha(celebCol, glow * (host.light ? 0.28f : 0.24f)));
                    } else if (c.bg && c.isToday) {
                        const float tail = 1.f - unit(celebMs / float(max(1, spec.celebrationMs)));
                        c.bg->setBorder(blendColor(accent, celebCol, tail), 1.f + tail * 0.8f);
                    }
                    if (c.dayLbl && (glow > 0.02f || c.isToday)) {
                        const float alpha = c.inMonth ? 1.f : 0.38f;
                        c.dayLbl->setColor(withAlpha(blendColor(c.isToday ? accent : inkColor, celebCol, glow), alpha));
                    }
                }
            }
        } else if (calEasterTier != clock_easter::Tier::None) {
            calEasterTier = clock_easter::Tier::None;
            shell->markDirty();
        }
    }

    const float cx = shell->contentNode() ? shell->contentNode()->x() : 0.f;
    const auto *hovered = shell->inCrossPageSearch() ? nullptr : hit(cx, topChromeH);
    const bool closing = shell->isClosing();
    for (auto &reg : regions) {
        reg.level.target(hovered == &reg ? 1.f : 0.f);
        movingOut |= reg.level.advance(fast, reduce);
        reg.hover->setOpacity(reg.level.current);
        if (reg.pressNode) {
            reg.pressT.target(!reduce && pressed == reg.action ? .985f : 1.f);
            movingOut |= reg.pressT.advance(fast, reduce);
            reg.pressNode->setScale(reg.pressT.current);
        }
        if (reg.toggleSw.track && !reg.toggleChecked)
            ui_controls::syncSwitch(reg.toggleSw, reg.toggleX, reg.toggleY, false, look, reg.level.current);
        if (reg.slider.track) {
            movingOut |= reg.slider.draw(reg.pulse, look, reduce || closing);
            continue;
        }
        if (!reduce && !closing && flash == reg.action && elapsed(flashStart) < clickFlashDuration) {
            if (!reg.pulse.wash)
                reg.pulse.mount(*reg.overlay, look, reg.radius);
            reg.pulse.start = flashStart;
            movingOut |= reg.pulse.draw(reg.hover->x(), reg.hover->y(), reg.rect.w, reg.rect.h);
        } else if (reg.pulse.start) {
            reg.pulse.cancel();
        }
    }
}

bool RightSidebar::Impl::hitTestOverlay(float contentLocalX, float sy, float topChromeH) const {
    return drawerKind != SubDrawerKind::None && drawerT.current > 0.5f && contentLocalX >= 0.f &&
           contentLocalX < kContentW && sy >= topChromeH;
}

const RightSidebar::Impl::SRegion *RightSidebar::Impl::hit(float contentX, float topChromeH) const {
    if (px < contentX || px >= contentX + kContentW || py < topChromeH || py >= float(shell->height()))
        return nullptr;
    const float localX = px - contentX;
    const bool drawerOpen = drawerKind != SubDrawerKind::None && drawerT.current > 0.5f;
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        const auto &reg = *it;
        if (drawerOpen ? (reg.layer != SRegion::Drawer) : (reg.layer != SRegion::Content))
            continue;
        if (reg.rect.contains(localX, py))
            return &reg;
    }
    return nullptr;
}

void RightSidebar::Impl::adjustSlider(const SAction &a, const SRect &r) {
    auto *cn = shell->contentNode();
    if (!cn)
        return;
    const float localX = px - cn->x();
    constexpr float rangePad = 8.f;
    const float frac = unit((localX - (r.x + rangePad)) / max(1.f, r.w - 2.f * rangePad));
    if (a.type == SAction::Volume) {
        if (auto *d = findAudio(a.kind, a.device); d && d->volumeWritable)
            host.audio->setVolume(a.kind, a.device, lround(frac * 150.f));
    } else if (a.type == SAction::ChargeLimitSlider) {
        const int raw = 60 + int(lround(frac * 8.f)) * 5;
        if (host.standalone)
            host.standalone->setChargeLimitPercent(clamp(raw, 60, 100));
    }
}

bool RightSidebar::Impl::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float /*viewH*/) {
    using P = PointerEvent::Type;
    px = e.sx;
    py = e.sy;
    const auto *h = hit(contentX, topChromeH);
    if (e.type == P::Button && e.button == BTN_LEFT) {
        if (e.pressed) {
            if (audioDropdown.isOpen()) {
                const bool onDrop = h && (h->action.type == SAction::AudioDropdownToggle ||
                                          h->action.type == SAction::RouteSelect ||
                                          h->action.type == SAction::CardProfileSelect);
                const bool inMenu = audioMenuRect.contains(e.sx - contentX, e.sy);
                if (!onDrop && !inMenu) {
                    audioDropdown.close(reduce);
                    pressed.reset();
                    shell->markDirty();
                    return true;
                }
            }
            if (h) {
                pressed = h->action;
                if (h->action.type == SAction::Volume || h->action.type == SAction::ChargeLimitSlider) {
                    dragAction = h->action;
                    dragRect = h->rect;
                    adjustSlider(h->action, h->rect);
                }
                return true;
            }
            if (activeField != TextField::None) {
                setActiveField(TextField::None);
                return true;
            }
        } else {
            if (dragAction) {
                adjustSlider(*dragAction, dragRect);
                dragAction.reset();
                pressed.reset();
                return true;
            }
            if (h && pressed == h->action) {
                const auto act = h->action;
                pressed.reset();
                invoke(act);
                return true;
            }
            pressed.reset();
        }
    } else if (e.type == P::Motion && dragAction) {
        adjustSlider(*dragAction, dragRect);
        return true;
    }
    return false;
}

bool RightSidebar::Impl::handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) {
    px = sx;
    py = sy;
    followingFold = FoldCount;
    if (audioDropdown.isOpen()) {
        if (audioMenuRect.contains(sx - contentX, sy) && audioMenuCount > ui_controls::kDropdownMaxVisible) {
            if (audioDropdown.scrollWheel(delta, audioMenuCount))
                shell->markDirty();
            return true;
        }
        audioDropdown.close(reduce);
        shell->markDirty();
    }
    const auto *h = hit(contentX, topChromeH);
    if (h && h->action.type == SAction::FocusField &&
        (TextField(h->action.id) == TextField::ChargeStart || TextField(h->action.id) == TextField::ChargeEnd)) {
        invoke({SAction::ChargeScheduleStep, delta > 0.f ? -1 : 1, Audio::Output, 0,
                TextField(h->action.id) == TextField::ChargeStart ? "start" : "end"});
        return true;
    }
    if (h && h->action.type == SAction::Volume) {
        if (auto *dev = findAudio(h->action.kind, h->action.device); dev && dev->volumeWritable) {
            host.audio->setVolume(h->action.kind, h->action.device,
                                  clamp(dev->volume + (delta > 0.f ? -1 : 1) * host.config.volumeStep, 0, 150));
            return true;
        }
    }
    if (drawerKind != SubDrawerKind::None && drawerT.current > 0.5f) {
        drawerScrollT.scrollTo(drawerScrollT.to + (delta > 0.f ? 1.f : -1.f) * 80.f, reduce,
                               LazerScroll::kDecayScroll, drawerMaxScroll, true);
        return true;
    }
    return false;
}

bool RightSidebar::Impl::handleKey(const KeyboardEvent &e) { return handleLegacyKey(e); }

void RightSidebar::Impl::onPointerLeave() {
    px = py = -1.f;
    pressed.reset();
    dragAction.reset();
}

void RightSidebar::Impl::openDrawer(SubDrawerKind kind) {
    drawerKind = kind;
    closingDrawerKind = kind;
    drawerScrollT.jump(0.f);
    drawerT.jump(reduce ? 1.f : 0.f);
    drawerT.target(1.f);
    shell->markDirty();
}

void RightSidebar::Impl::closeDrawer() {
    if (drawerKind == SubDrawerKind::None)
        return;
    setActiveField(TextField::None);
    if (reduce) {
        drawerKind = SubDrawerKind::None;
        closingDrawerKind = SubDrawerKind::None;
        drawerT.jump(0.f);
    } else {
        drawerT.target(0.f);
    }
    shell->markDirty();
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
    fc.vx = -0.35f - hFrac * 0.45f;
    fc.vy = flingInitialVy;
    fc.startUs = fc.lastUs = micros();
    fc.fromClearAll = fromClearAll;
    flingingCards.push_back(std::move(fc));
    shell->markDirty();
}

void RightSidebar::Impl::startClearAllAnimated() {
    if (clearingAll)
        return;
    vector<pair<Notices::Entry, float>> vis;
    const float viewH = max(1.f, float(shell->height()) - shell->topChromeHeight());
    const float curScroll = shell->scrollY();
    for (const auto &n : host.notices->history) {
        if (flingingIds.contains(n.id) || pendingRemoveIds.contains(n.id))
            continue;
        pendingRemoveIds.insert(n.id);
        if (stickyOnly && !n.sticky)
            continue;
        if (auto it = notifCardY.find(n.id); it != notifCardY.end()) {
            const float y = it->second;
            const float ch = cardHeight(n);
            if (y + ch > curScroll && y < curScroll + viewH)
                vis.push_back({n, y - curScroll});
        }
    }
    ranges::sort(vis, [](const auto &a, const auto &b) { return a.second < b.second; });
    host.notices->clear();
    if (vis.empty() || reduce) {
        shell->markDirty();
        return;
    }
    clearingAll = true;
    clearQueue = std::move(vis);
    clearNextUs = micros();
    shell->markDirty();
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
    case TextField::WifiPassword: invoke({SAction::WifiPwSubmit}); break;
    case TextField::HiddenSsid:
        setActiveField(TextField::HiddenPassword);
        break;
    case TextField::HiddenPassword: invoke({SAction::HiddenSubmit}); break;
    case TextField::ProfileAddresses:
    case TextField::ProfileGateway:
    case TextField::ProfileDns: invoke({SAction::ProfileSave}); break;
    case TextField::BtAlias: invoke({SAction::BtAliasSave}); break;
    case TextField::EventTitle:
        if (!newEventTitle.empty())
            invoke({SAction::CalAddEventSave});
        break;
    case TextField::EventTime: invoke({SAction::CalAddEventSave}); break;
    case TextField::TickTickUrl: invoke({SAction::TickTickAddUrl}); break;
    case TextField::ChargeStart:
    case TextField::ChargeEnd: invoke({SAction::ChargeScheduleSave}); break;
    default: break;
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
    shell->markDirty();
}

void RightSidebar::Impl::setActiveField(TextField f) {
    activeField = f;
    caretStartUs = micros();
    if (f != TextField::None) {
        shell->claimLegacyEditor();
        syncEditor();
    } else {
        releaseLegacyEditor();
        if (shell->editorOwner() == SidebarShell::EditorOwner::LegacyPageClient)
            shell->releaseEditor();
    }
    shell->markDirty();
}

void RightSidebar::Impl::exitInlineEditor() {
    powerError.clear();
    if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) {
        chargeStartInput = host.devices.battery.chargeScheduleStart;
        chargeEndInput = host.devices.battery.chargeScheduleEnd;
    }
    setActiveField(TextField::None);
}

void RightSidebar::Impl::dismissDropdown() {
    if (!audioDropdown.isOpen())
        return;
    audioDropdown.close(reduce);
    shell->markDirty();
}

void RightSidebar::Impl::closeSubDrawerOrConfirm() {
    if (confirmDelete) {
        confirmDelete = false;
        shell->markDirty();
        return;
    }
    if (drawerKind != SubDrawerKind::None)
        closeDrawer();
}

void RightSidebar::Impl::releaseLegacyEditor() {
    activeField = TextField::None;
    editingField = TextField::None;
    composition.clear();
    if (auto *ime = wayland.textInputService())
        ime->clearFocusedClient(this);
}

void RightSidebar::Impl::invoke(const SAction &a) {
    if (a.type != SAction::ProfileDelete)
        confirmDelete = false;
    flash = a;
    flashStart = micros();
    shell->requestUpdate();

    switch (a.type) {
    case SAction::Dnd: host.notices->setDnd(!host.notices->dnd); break;
    case SAction::ClearAll: startClearAllAnimated(); break;
    case SAction::NoticeRead: host.notices->markRead(a.device); break;
    case SAction::NoticeDismiss: {
        auto it = ranges::find(host.notices->history, a.device, &Notices::Entry::id);
        if (it != host.notices->history.end()) {
            const float sy = notifCardY.contains(a.device) ? notifCardY[a.device] : 6.f;
            if (!reduce)
                startNotificationFling(*it, sy - shell->scrollY(), false);
            host.notices->remove(a.device);
        }
        break;
    }
    case SAction::NoticeAction: host.notices->invoke(a.device, a.key); break;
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
    case SAction::ChargeLimitSlider: break;
    case SAction::AudioDropdownToggle: {
        const int totalCount = atoi(a.extra.c_str());
        audioDropdown.toggle(a.key, a.id, totalCount, reduce);
        shell->markDirty();
        break;
    }
    case SAction::RouteSelect:
        audioDropdown.close(reduce);
        if (host.audio && a.id > 0) {
            if (a.kind == Audio::Stream)
                host.audio->moveStream(a.device, uint32_t(a.id));
            else if (a.kind == Audio::CaptureStream)
                host.audio->moveCaptureStream(a.device, uint32_t(a.id));
        }
        shell->markDirty();
        break;
    case SAction::CardProfileSelect:
        if (audioDropdown.isOpen())
            audioDropdown.close(reduce);
        if (host.audio && !a.key.empty())
            host.audio->setCardProfile(a.device, a.key);
        shell->markDirty();
        break;
    case SAction::WifiToggle:
        resetWifiForms();
        setActiveField(TextField::None);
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
            setActiveField(TextField::WifiPassword);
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
            setActiveField(TextField::WifiPassword);
        }
        break;
    case SAction::WifiPwSubmit:
        if (!wifiPromptSsid.empty() && !wifiPassword.empty()) {
            if (host.standalone)
                host.standalone->connectWifi(wifiPromptSsid, wifiPassword, false);
            wifiPromptSsid.clear();
            wifiPassword.clear();
            setActiveField(TextField::None);
        }
        break;
    case SAction::WifiPwCancel:
        wifiPromptSsid.clear();
        wifiPassword.clear();
        setActiveField(TextField::None);
        break;
    case SAction::HiddenToggle:
        if (folds[HiddenNetwork].to == 0.f) {
            wifiPromptSsid.clear();
            wifiPassword.clear();
            setActiveField(TextField::HiddenSsid);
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
        setActiveField(TextField::None);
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
        shell->markDirty();
        break;
    case SAction::ProfileMethodSet:
        editProfileMethod = a.key;
        shell->markDirty();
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
            setActiveField(TextField::None);
            confirmDelete = true;
            shell->markDirty();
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
            setActiveField(TextField::None);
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
    case SAction::EnergyModeSet:
    case SAction::EnergyOptionToggle: {
        if (host.config.managed)
            break;
        powerError.clear();
        bool changed = false;
        auto result = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
            changed = a.type == SAction::EnergyModeSet ? power_policy::applyEnergyModeUpdate(doc, a.key)
                                                       : power_policy::applyEnergyOptionToggle(doc, a.key);
        });
        if (!result.ok || !changed)
            powerError = "未能保存节能设置";
        else if (host.onStandaloneConfigChanged)
            host.onStandaloneConfigChanged();
        shell->markDirty();
        break;
    }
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
            if (start.size() != 5 || end.size() != 5 || !validEventTime(start) || !validEventTime(end) ||
                start == end) {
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
            if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd)
                setActiveField(TextField::None);
            if (host.onStandaloneConfigChanged)
                host.onStandaloneConfigChanged();
        }
        shell->markDirty();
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
        shell->markDirty();
        break;
    }
    case SAction::CalToday: {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        if (now) {
            viewYear = g_date_time_get_year(now);
            viewMonth = g_date_time_get_month(now);
            selectedDate = lunar::dateKeyFor(viewYear, viewMonth, g_date_time_get_day_of_month(now));
        }
        shell->markDirty();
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
            shell->markDirty();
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
            setActiveField(TextField::EventTitle);
        } else {
            setActiveField(TextField::None);
        }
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
            setActiveField(TextField::None);
        }
        break;
    case SAction::CalAddEventCancel:
        editingEventId.clear();
        setFold(Agenda, false);
        addEventOpen = false;
        newEventTitle.clear();
        newEventTime.clear();
        setActiveField(TextField::None);
        break;
    case SAction::CalToggleEventDone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->toggleEventDone(a.key);
            shell->markDirty();
        }
        break;
    case SAction::CalDeleteEvent:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->deleteEvent(a.key);
            if (editingEventId == a.key)
                editingEventId.clear();
            shell->markDirty();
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
            setActiveField(remoteEvent ? TextField::EventTime : TextField::EventTitle);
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
        shell->markDirty();
        break;
    }
    case SAction::TickTickToggle:
        addUrlOpen = !addUrlOpen;
        setFold(Subscription, addUrlOpen);
        if (!addUrlOpen)
            ticktickNewUrl.clear();
        setActiveField(addUrlOpen ? TextField::TickTickUrl : TextField::None);
        break;
    case SAction::ToggleFold: {
        const auto id = Fold(a.id);
        if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) {
            invoke({SAction::ChargeScheduleSave});
            if (!powerError.empty())
                break;
        }
        setActiveField(TextField::None);
        setFold(id, folds[id].to == 0.f);
        break;
    }
    case SAction::CalAddZone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->addWorldClock(a.key);
            setFold(Cities, false);
            shell->markDirty();
        }
        break;
    case SAction::CalRemoveZone:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->removeWorldClock(a.key);
            shell->markDirty();
        }
        break;
    case SAction::TickTickAddUrl:
        if (host.calendarStore && validSubscription()) {
            if (host.calendarStore->addTickTickUrl(ticktickNewUrl)) {
                setFold(Subscription, false);
                addUrlOpen = false;
                ticktickNewUrl.clear();
                setActiveField(TextField::None);
            }
        }
        break;
    case SAction::TickTickRemoveUrl:
        if (host.calendarStore && !a.key.empty()) {
            host.calendarStore->removeTickTickUrl(a.key);
            shell->markDirty();
        }
        break;
    case SAction::TickTickRefresh:
        if (host.calendarStore)
            host.calendarStore->refreshTickTick();
        shell->markDirty();
        break;
    case SAction::FocusField:
        if ((activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd) &&
            TextField(a.id) != activeField)
            invoke({SAction::ChargeScheduleSave});
        setActiveField(TextField(a.id));
        break;
    case SAction::DrawerBack: closeDrawer(); break;
    }
}

void RightSidebar::Impl::syncEditor() {
    auto *buf = fieldBuffer(activeField);
    if (editingField == activeField) {
        if (buf && (cursor > buf->size() || anchor > buf->size()))
            cursor = anchor = buf->size();
        return;
    }
    auto *ime = wayland.textInputService();
    if (ime)
        ime->clearFocusedClient(this);
    composition.clear();
    editingField = activeField;
    cursor = anchor = buf ? buf->size() : 0;
    if (activeField == TextField::ChargeStart || activeField == TextField::ChargeEnd)
        anchor = 0;
    if (ime && (activeField == TextField::EventTitle || activeField == TextField::HiddenSsid ||
                activeField == TextField::BtAlias))
        ime->setFocusedClient(shell->wlSurface(), this, true);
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
    shell->markDirty();
}

void RightSidebar::Impl::textInputApplyEdit(const TextInputEdit &edit) {
    if (editingField != activeField || shell->isClosing())
        return;
    if (edit.hasCommitText)
        insertText(edit.commitText);
    composition = edit.hasPreedit ? edit.preeditText : "";
    if (edit.submit)
        submitActiveField();
    shell->markDirty();
}

void RightSidebar::Impl::textInputResetPreedit() {
    composition.clear();
    shell->markDirty();
}

bool RightSidebar::Impl::handleLegacyKey(const KeyboardEvent &e) {
    if (!e.pressed || activeField == TextField::None)
        return false;
    syncEditor();
    if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter) {
        if (!composition.empty())
            return true;
        submitActiveField();
        return true;
    }
    if (e.sym == XKB_KEY_Tab) {
        if (activeField == TextField::HiddenSsid) setActiveField(TextField::HiddenPassword);
        else if (activeField == TextField::ProfileAddresses) setActiveField(TextField::ProfileGateway);
        else if (activeField == TextField::ProfileGateway) setActiveField(TextField::ProfileDns);
        else if (activeField == TextField::EventTitle) setActiveField(TextField::EventTime);
        else if (activeField == TextField::ChargeStart) setActiveField(TextField::ChargeEnd);
        else if (activeField == TextField::ChargeEnd) setActiveField(TextField::ChargeStart);
        return true;
    }
    if (auto *buf = fieldBuffer(activeField)) {
        const bool shift = (e.modifiers & KeyMod::Shift) != 0;
        const size_t prev = cursor ? size_t(g_utf8_prev_char(buf->data() + cursor) - buf->data()) : 0;
        const size_t next = cursor < buf->size() ? size_t(g_utf8_next_char(buf->data() + cursor) - buf->data()) : cursor;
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
                return true;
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
        } else if (e.sym == XKB_KEY_Left || e.sym == XKB_KEY_Right || e.sym == XKB_KEY_Home || e.sym == XKB_KEY_End) {
            cursor = e.sym == XKB_KEY_Home ? 0 : e.sym == XKB_KEY_End ? buf->size() : e.sym == XKB_KEY_Left ? prev : next;
            if (!shift)
                anchor = cursor;
        } else {
            char utf8[16]{};
            const int n = xkb_keysym_to_utf8(e.sym, utf8, sizeof(utf8));
            if (n > 1 && static_cast<unsigned char>(utf8[0]) >= 0x20 && utf8[0] != 0x7f)
                insertText(utf8);
        }
        caretStartUs = micros();
        shell->markDirty();
    }
    return true;
}

long long RightSidebar::Impl::extraDue() const {
    long long next = 0;
    if (shell->activePageIndex() == 5 && clockDue)
        next = clockDue;
    if (clearingAll && clearNextUs)
        next = next ? min(next, clearNextUs) : clearNextUs;
    return next;
}

void RightSidebar::Impl::extraTick() {
    if (shell->activePageIndex() == 5 && clockDue && micros() >= clockDue) {
        gint64 sec = g_get_real_time() / G_USEC_PER_SEC;
        clockDue = micros() + 1000000 - (g_get_real_time() % 1000000);
        if (sec != lastClockSec) {
            lastClockSec = sec;
            g_autoptr(GDateTime) now = g_date_time_new_now_local();
            if (now) {
                const string today = lunar::dateKeyFor(g_date_time_get_year(now), g_date_time_get_month(now),
                                                       g_date_time_get_day_of_month(now));
                if (clockDateKey != today) {
                    const auto tier = clock_easter::detectRolloverKey(clockDateKey, today);
                    if (tier != clock_easter::Tier::None && micros() - host.clockRollover.startedUs > 2000000LL)
                        host.triggerClockRollover(tier);
                    else
                        shell->refresh();
                } else {
                    syncClockDigits(false);
                    shell->requestUpdate();
                }
            }
        }
    }
    if (clearingAll)
        shell->requestUpdate();
}

// --- RightSidebar Public API ---

RightSidebar::RightSidebar(Controls &host, WaylandConnection &wayland, RenderContext &context, wl_output *target)
    : d(make_unique<Impl>(host, wayland, context, target)) {}
RightSidebar::~RightSidebar() = default;

bool RightSidebar::initialize() { return d->shell->initialize(); }
wl_surface *RightSidebar::wlSurface() const { return d->shell->wlSurface(); }
wl_output *RightSidebar::targetOutput() const { return d->shell->targetOutput(); }
bool RightSidebar::isClosing() const { return d->shell->isClosing(); }
bool RightSidebar::isFinished() const { return d->shell->isFinished(); }
bool RightSidebar::isOpenPage(string_view page) const { return d->shell->isOpenPage(page); }
string_view RightSidebar::activePage() const { return d->shell->activePageKey(); }
void RightSidebar::open(string_view page) { d->shell->open(page); }
void RightSidebar::selectPage(string_view page) { d->shell->selectPage(page); }
void RightSidebar::hide() { d->shell->hide(); }
void RightSidebar::refresh() { d->shell->refresh(); }
void RightSidebar::triggerClockRollover(clock_easter::Tier tier) { d->triggerClockRollover(tier); }
void RightSidebar::setInsets(int top, int bottom) { d->shell->setInsets(top, bottom); }
void RightSidebar::setKeyboardFocused(bool focused) { d->shell->setKeyboardFocused(focused); }
void RightSidebar::yieldEditor() { d->shell->releaseEditor(); }
long long RightSidebar::due() const { return d->shell->due(); }
void RightSidebar::tick() { d->shell->tick(); }
void RightSidebar::pointer(const PointerEvent &e) { d->shell->pointer(e); }
void RightSidebar::keyboard(const KeyboardEvent &e) { d->shell->keyboard(e); }
