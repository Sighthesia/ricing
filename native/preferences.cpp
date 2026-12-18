#include "preferences.h"
#include "config_lease.h"
#include "config_store.h"
#include "editor_feedback.h"
#include "launcher_motion.h"
#include "core/ui_phase.h"
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <cmath>

using namespace std;

namespace lazer {
namespace {
constexpr float searchHeight = 52, menuPitch = 38, scrollTime = 300, slide = 600, contentDelay = 200;
constexpr int menuLimit = 8;
enum class Part { None, Outside, Close, Collapse, Nav, Search, Card, Reset, Slider, Option, Dismiss };
struct Hit {
    Part part = Part::None;
    int id = -1;
    bool operator==(const Hit &) const = default;
};

struct Row {
    Node *root = nullptr;
    Box *card = nullptr, *reset = nullptr, *control = nullptr, *knob = nullptr, *marker = nullptr;
    Input *field = nullptr;
    unique_ptr<EditorFeedback> caret;
    Label *title = nullptr, *value = nullptr, *note = nullptr, *warning = nullptr;
    Image *undo = nullptr, *arrow = nullptr;
    Pulse flash;
    SliderTick tick;
    Tween hover, revert, pressed, emphasis, position, reveal;
    float y = 0, height = 0;
    bool shown = false;
};

struct Section {
    Box *surface = nullptr, *nav = nullptr, *dim = nullptr;
    Tween shade;
    Label *title = nullptr, *caption = nullptr;
    Image *icon = nullptr;
    float y = 0, height = 0;
    Tween hover;
    Pulse flash;
};

struct Option {
    Box *face = nullptr;
    Label *text = nullptr;
    Tween hover;
};
} // namespace

struct PreferencesPage::Impl {
    Panel &panel;
    InputDispatcher &dispatch;
    const AppIndex::Preferences &model;
    const Look &look;
    Node *layer, *content, *clip, *stack;
    Box *scrim, *rail, *header, *mark, *active, *menu, *thumb;
    Input *search;
    Label *empty;
    EditorFeedback caret;
    Image *closeIcon = nullptr, *collapseIcon = nullptr, *expandIcon = nullptr, *magnifier = nullptr;
    vector<Section> sections;
    vector<Row> rows;
    array<Option, menuLimit> choices;
    launcher::Trail trail;
    Tween scroll, railSize, navY, menuReveal;
    long long closingAt = 0;
    float reveal = 0, closingFrom = 0;
    long long opened = 0, rebound = 0, typedAt = 0;
    float duration = scrollTime, maximum = 0, railW = 0, w = 0, h = 0;
    float menuX = 0, menuY = 0, menuW = 0, mouseX = -1, mouseY = -1;
    int current = 0, selected = -1, target = -1, dragging = -1, draft = 0;
    int writing = -1, editRevision = 0;
    int dropdown = -1, firstOption = 0, highlighted = 0, menuCount = 0, gestureRevision = 0;
    int wheelDetent = 0;
    uint32_t wheelTime = 0;
    Hit down;
    bool managed = false;
    bool expanded = true, returning = false, back = false, editing = false;
    bool dirty = true, snap = true, mounted = false, pinned = false;
    string query, prefix;
    Color sectionColor, inactive, warning, off, track, thumbColor, fieldColor, resetColor, resetHover;

    Impl(Node &root, Panel &p, InputDispatcher &d, const AppIndex &apps, const Look &l)
        : panel(p), dispatch(d), model(apps.preferences), look(l), rows(model.rows.size()), managed(apps.managed) {
        // Freeze one consistent theme per surface, as the launcher does.
        auto role = [&](int i) {
            const auto &c = model.colors[i];
            return rgba(c[0], c[1], c[2], c[3]);
        };
        sectionColor = role(0);
        inactive = role(1);
        warning = role(2);
        off = role(3);
        track = role(4);
        thumbColor = role(5);
        fieldColor = role(6);
        resetColor = role(7);
        resetHover = role(8);
        sections.resize(model.sections.size());
        layer = child<Node>(root);
        scrim = box(*layer, hex("#000000"));
        content = child<Node>(*layer);
        content->setClipChildren(true);
        header = box(*content, l.railInk);
        search = child<Input>(*header);
        search->setControlHeight(40);
        search->setFontSize(14);
        search->setPlaceholder(model.placeholder);
        search->setFrameVisible(false);
        search->setClearButtonEnabled(false);
        caret.mount(*search, *header, l);
        search->setOnChange([this](const string &text) {
            query = fold(normalizedText(text));
            dropdown = selected = target = dragging = -1;
            pinned = false;
            dirty = true;
            scroll.jump(0);
            panel.requestUpdate();
        });
        clip = box(*content, l.surface);
        clip->setClipChildren(true);
        stack = child<Node>(*clip);
        for (auto &s : sections) {
            s.surface = box(*stack, sectionColor);
            s.dim = box(*stack, hex("#000000"));
            s.dim->setHitTestVisible(false);
            s.dim->setZIndex(4);
            s.title = label(*s.surface, "", 16, l.ink, FontWeight::SemiBold);
        }
        empty = label(*clip, "", 14, l.muted);
        thumb = box(*clip, withAlpha(l.ink, .25f), 1);
        rail = box(*layer, l.railInk);
        active = box(*rail, l.selectedFill, 10);
        for (auto &s : sections) {
            s.nav = box(*rail, l.hoverWash, 10);
            s.caption = label(*rail, "", 14, l.inactive);
            s.flash.mount(*rail, l, 10);
        }
        mark = box(*rail, l.accent, 2);
        trail.pulse.mount(*rail, l, 2, true);
        menu = box(*layer, sectionColor, 6);
        menu->setClipChildren(true);
        for (auto &c : choices) {
            c.face = box(*menu, l.face, 4);
            c.text = label(*c.face, "", 14, l.ink);
        }
        menu->setVisible(false);
        railSize.jump(170);
        navY.jump(0);
    }

    void icons(Renderer &r) {
        if (mounted)
            return;
        closeIcon = svg(*rail, r, "close.svg", 16, look.muted);
        collapseIcon = svg(*rail, r, "chevron-left.svg", 16, look.muted);
        expandIcon = svg(*rail, r, "chevron-right.svg", 16, look.muted);
        magnifier = svg(*header, r, "search.svg", 16, look.muted);
        const char *legacy[] = {"settings.svg", "podium.svg", "bell.svg"};
        for (int i = 0; i < int(sections.size()); ++i) {
            const string &name = i < int(model.icons.size()) && !model.icons[i].empty()
                                     ? model.icons[i]
                                     : i < 3 ? string(legacy[i]) : string("settings.svg");
            sections[i].icon = svg(*rail, r, name, 20, look.inactive);
        }
        mounted = true;
    }

    // Allocate only rows reached by the viewport. Its controls survive
    // scrolling, so changing the selected row cannot reset another flash.
    void mountRow(Renderer &r, Row &row, const AppIndex::Preference &f) {
        row.root = child<Node>(*stack);
        row.reset = box(*row.root, resetColor, 6);
        row.undo = svg(*row.reset, r, "undo.svg", 14, look.muted);
        row.card = box(*row.root, look.face, 6);
        row.title = label(*row.card, f.title, f.kind == "toggle" ? 14 : 11, inactive);
        row.note = label(*row.root, "", 11, look.muted);
        row.warning = label(*row.root, "!", 12, warning, FontWeight::Bold);
        row.value = label(*row.card, "", 14, look.ink, FontWeight::Bold);
        if (f.kind == "text") {
            row.control = box(*row.card, fieldColor, 4);
            row.field = child<Input>(*row.control);
            row.field->setControlHeight(38);
            row.field->setFontSize(14);
            row.field->setFrameVisible(false);
            row.field->setClearButtonEnabled(false);
            row.caret = make_unique<EditorFeedback>();
            row.caret->mount(*row.field, *row.control, look);
        } else if (f.kind == "toggle") {
            row.control = box(*row.card, off, 10);
            row.flash.mount(*row.card, look, 10);
        } else if (f.kind == "slider") {
            row.control = box(*row.card, track, 4);
            row.tick.track = row.control;
            row.tick.fill = box(*row.control, look.accent, 4);
            row.knob = box(*row.control, thumbColor, 5);
            row.marker = box(*row.control, withAlpha(look.accent, .2f), 2);
        } else {
            row.arrow =
                svg(*row.card, r, f.kind == "choice" ? "chevron-down.svg" : "chevron-right.svg", 14, look.inactive);
            row.flash.mount(*row.card, look, 6);
        }
        row.revert.jump(f.changed && f.reset >= 0);
        row.position.jump(f.value);
    }

    void select(int n, bool instant = false) {
        if (n < 0 || n >= int(rows.size()) || !rows[n].shown)
            return;
        auto &row = rows[n];
        selected = n;
        pinned = true;
        current = model.rows[n].group;
        float y = scroll.to;
        if (row.y < y + 8)
            y = row.y - 8;
        if (row.y + row.height > y + h - searchHeight)
            y = row.y + row.height - (h - searchHeight) + 8;
        y = clamp(y, 0.f, maximum);
        rebound = 0;
        duration = scrollTime;
        if (instant)
            scroll.jump(clamp(row.y - (h - searchHeight - row.height) / 2, 0.f, maximum));
        else
            scroll.target(y);
    }

    void arrange() {
        dirty = false;
        float y = 0;
        for (int group = 0; group < int(sections.size()); ++group) {
            auto &s = sections[group];
            s.y = y;
            const bool entire = query.empty() || fold(model.sections[group]).contains(query);
            for (int i = 0; i < int(rows.size()); ++i) {
                const auto &f = model.rows[i];
                if (f.group != group)
                    continue;
                auto &row = rows[i];
                const bool matches = entire || fold(f.title + " " + f.key).contains(query);
                if (matches && !row.shown && !snap)
                    row.reveal.jump(0);
                row.shown = matches;
                if (!matches)
                    continue;
                if (y == s.y)
                    y += 48;
                row.y = y;
                row.height = f.kind == "toggle" ? 44 : f.kind == "text" ? 78 : 52;
                y += row.height + 8 + (f.note.empty() ? 0 : 30);
            }
            if (y > s.y)
                y += 4;
            s.height = y - s.y;
            if (s.height)
                y += 4;
        }
        empty->setVisible(!y);
        maximum = max(0.f, y - (h - searchHeight));
        if (target >= 0) {
            select(target, true);
            target = -1;
        }
        if (!rebound && scroll.to > maximum)
            scroll.target(maximum);
        if (snap) {
            for (auto &row : rows)
                row.reveal.jump(1);
        }
        snap = false;
    }

    void dismissMenu() {
        dropdown = -1;
        menuReveal.target(0);
    }

    void openMenu(int i) {
        prefix.clear();
        dropdown = i;
        gestureRevision = model.revision;
        const auto &f = model.rows[i];
        highlighted = f.value;
        menuCount = min(menuLimit, min(int(f.labels.size()), max(1, int((h - 16) / menuPitch))));
        firstOption = clamp(highlighted - menuCount / 2, 0, int(f.labels.size()) - menuCount);
        menuReveal.jump(0);
        menuReveal.target(1);
        menu->setVisible(true);
        trace("preferences_menu", "row=%d options=%zu", i, f.labels.size());
    }

    void commit(int i, int value) {
        auto &f = model.rows[i];
        if (!f.enabled || (value >= 0 && value == f.value))
            return;
        auto feedback = [&] {
            auto &row = rows[i];
            if (row.root && !look.reduce) {
                if (row.tick.track)
                    row.tick.start = micros();
                else
                    row.flash.restart(false);
            }
        };
        const int target = value == -1 ? f.reset : value;
        if (!managed && !f.path.empty() && target >= 0 && target < int(f.json.size())) {
            const auto written = ConfigStore::set("settings", f.path, f.json[target]);
            if (written.ok) {
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=standalone",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
                trace("preferences_adjust", "revision=%d row=%d index=%d via=standalone", model.revision, i, value);
                feedback();
                if (panel.onConfigChanged)
                    panel.onConfigChanged();
            } else {
                trace("config_write_failed", "domain=settings error=%s row=%d via=standalone",
                      written.error.c_str(), i);
            }
            return;
        }
        if (managed && panel.configLease && panel.configLease->ready() && !f.path.empty() && target >= 0 &&
            target < int(f.json.size())) {
            const auto path = f.path;
            const auto next = f.json[target];
            const int revision = model.revision;
            const int adjusted = value;
            if (panel.configLease->request(
                    lazer::ConfigLease::Domain::Settings,
                    [path, next, i] {
                        const auto written = ConfigStore::set("settings", path, next);
                        if (written.ok)
                            trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d",
                                  written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
                        else
                            trace("config_write_failed", "domain=settings error=%s row=%d", written.error.c_str(), i);
                        return written.ok;
                    },
                    [revision, i, adjusted] {
                        printf("adjust:%d:%d:%d\n", revision, i, adjusted);
                        fflush(stdout);
                        trace("preferences_adjust", "revision=%d row=%d index=%d fallback=1", revision, i, adjusted);
                    })) {
                trace("preferences_adjust", "revision=%d row=%d index=%d via=lease", model.revision, i, value);
                feedback();
                return;
            }
        }
        if (!managed)
            return;
        printf("adjust:%d:%d:%d\n", model.revision, i, value);
        fflush(stdout);
        trace("preferences_adjust", "revision=%d row=%d index=%d", model.revision, i, value);
        feedback();
    }

    void endEdit(bool commitText) {
        int i = exchange(writing, -1);
        if (i < 0)
            return;
        auto &row = rows[i];
        if (commitText && editRevision == model.revision && row.field->value().size() <= 4096) {
            g_autofree auto *escaped = g_uri_escape_string(row.field->value().c_str(), nullptr, false);
            printf("edit:%d:%d:%s\n", editRevision, i, escaped);
            fflush(stdout);
        }
        trace("preferences_text", "row=%d commit=%d", i, commitText);
        row.caret->reset();
        row.field->setValue(model.rows[i].text);
        dispatch.setFocus(search->inputArea());
    }

    void activate(int i) {
        const auto &f = model.rows[i];
        if (!f.enabled)
            return;
        if (f.kind == "choice")
            openMenu(i);
        else if (f.kind == "toggle")
            commit(i, 1 - f.value);
        else if (f.kind == "text" && rows[i].field) {
            selected = writing = i;
            editRevision = model.revision;
            dispatch.setFocus(rows[i].field->inputArea());
        }
    }

    void close(bool outside) {
        if (returning && !outside) {
            back = true;
            dispatch.setFocus(nullptr);
        } else {
            panel.setOpen(false);
        }
    }

    void navigate(int group) {
        if (group < 0 || group >= int(sections.size()) || !sections[group].height)
            return;
        current = group;
        pinned = true;
        selected = -1;
        rebound = 0;
        duration = scrollTime;
        scroll.target(clamp(sections[group].y, 0.f, maximum));
        sections[group].flash.restart(look.reduce);
    }

    void wheel(float delta) {
        if (dropdown >= 0) {
            auto &f = model.rows[dropdown];
            firstOption = clamp(firstOption + (delta < 0 ? -1 : 1), 0, int(f.labels.size()) - menuCount);
            return;
        }
        selected = -1;
        pinned = false;
        float base = rebound ? scroll.current : scroll.to;
        bool edge = delta > 0 ? maximum - scroll.current <= 80 : scroll.current <= 80;
        rebound = 0;
        duration = scrollTime;
        if (edge && !look.reduce) {
            float stretch = abs(base - clamp(base, 0.f, maximum));
            scroll.target(clamp(base + delta * (1 - unit(stretch / 88)), -88.f, maximum + 88));
            duration = 80;
            rebound = micros();
        } else {
            scroll.target(clamp(base + delta, 0.f, maximum));
        }
    }

    float trackWidth() const { return min(176.f, max(36.f, w * .44f)); }
    float trackX() const { return railW + w - 60 - trackWidth(); }
    int sliderAt(int i, float x) const {
        return lround(unit((x - trackX() - 8) / (trackWidth() - 16)) * (model.rows[i].labels.size() - 1));
    }

    Hit hit(float x, float y) const {
        if (dropdown >= 0) {
            int n = int(floor((y - menuY - 4) / menuPitch));
            if (x >= menuX && x < menuX + menuW && n >= 0 && n < menuCount)
                return {Part::Option, n + firstOption};
            return {Part::Dismiss};
        }
        if (x < 0 || x > w + railW || y < 0 || y > h)
            return {Part::Outside};
        if (x < railW) {
            if (y < 60)
                return {Part::Close};
            if (y > h - 60)
                return {Part::Collapse};
            int i = int(floor((y - 64) / 50));
            if (i >= 0 && i < int(sections.size()) && y < 106 + i * 50)
                return {Part::Nav, i};
            return {};
        }
        if (y < searchHeight)
            return {Part::Search};
        const float py = y + scroll.current - searchHeight;
        for (int i = 0; i < int(sections.size()); ++i)
            if (i != current && py >= sections[i].y && py < sections[i].y + sections[i].height)
                return {Part::Nav, i};
        for (int i = 0; i < int(rows.size()); ++i) {
            auto &row = rows[i];
            auto &f = model.rows[i];
            if (!row.shown || !f.enabled || py < row.y || py >= row.y + row.height || x < railW + 8 ||
                x > railW + w - 8)
                continue;
            if (x > railW + w - 36)
                return f.changed && f.reset >= 0 ? Hit{Part::Reset, i} : Hit{};
            if (f.kind == "slider" && x >= trackX() - 6 && x <= trackX() + trackWidth() + 6)
                return {Part::Slider, i};
            return {Part::Card, i};
        }
        return {};
    }

    void pointer(const PointerEvent &e) {
        using P = PointerEvent::Type;
        mouseX = e.sx;
        mouseY = e.sy;
        if (back)
            return;
        if (e.type == P::Leave) {
            mouseX = mouseY = -1;
            down = {};
            dragging = -1;
            dispatch.pointerLeave();
            return;
        }
        auto at = hit(e.sx, e.sy);
        if (e.type == P::Enter)
            dispatch.pointerEnter(e.sx, e.sy, e.serial);
        if (e.type == P::Motion) {
            if (dropdown < 0)
                dispatch.pointerMotion(e.sx, e.sy, e.serial);
            if (dragging >= 0)
                draft = sliderAt(dragging, e.sx);
            if (at.part == Part::Option)
                highlighted = at.id;
        }
        if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && at.part != Part::Outside) {
            if (e.axisSource == WL_POINTER_AXIS_SOURCE_WHEEL && e.time && abs(e.axisValue120) == 120) {
                if (e.time == wheelTime && e.axisValue120 == wheelDetent)
                    return;
                wheelTime = e.time;
                wheelDetent = e.axisValue120;
            }
            InputArea::PointerData data{.axisSource = e.axisSource,
                                        .axisValue = e.axisValue,
                                        .axisDiscrete = e.axisDiscrete,
                                        .axisValue120 = e.axisValue120,
                                        .axisLines = e.axisLines};
            if (float delta = data.scrollDelta(40); delta && dragging < 0)
                wheel(delta);
        }
        if (e.type != P::Button || e.button != BTN_LEFT)
            return;
        if (e.pressed) {
            down = at;
            trace("preferences_hit", "x=%.1f y=%.1f part=%d id=%d scroll=%.1f", e.sx, e.sy, int(at.part), at.id,
                  scroll.current);
            bool field =
                at.part == Part::Card && rows[at.id].field && rows[at.id].field->containsScenePoint(e.sx, e.sy);
            if (writing >= 0 && (!field || at.id != writing))
                endEdit(false);
            if (field)
                activate(at.id);
            editing = at.part == Part::Search || field;
            if (dropdown < 0)
                gestureRevision = model.revision;
            if (at.part == Part::Slider) {
                dragging = at.id;
                draft = sliderAt(dragging, e.sx);
            }
        }
        if (editing) {
            selected = writing;
            dispatch.pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
            if (!e.pressed) {
                editing = false;
                down = {};
            }
            return;
        }
        if (e.pressed)
            return;
        const auto start = exchange(down, Hit{});
        if (dragging >= 0) {
            const int i = exchange(dragging, -1);
            if (gestureRevision == model.revision)
                commit(i, sliderAt(i, e.sx));
            return;
        }
        if (at != start)
            return;
        switch (at.part) {
        case Part::Dismiss:
            dismissMenu();
            break;
        case Part::Option:
            if (gestureRevision == model.revision)
                commit(dropdown, at.id);
            dismissMenu();
            break;
        case Part::Outside:
            close(true);
            break;
        case Part::Close:
            close(false);
            break;
        case Part::Collapse:
            expanded = !expanded;
            railSize.target(expanded ? 170 : 70);
            break;
        case Part::Nav:
            navigate(at.id);
            break;
        case Part::Reset:
            if (gestureRevision == model.revision)
                commit(at.id, -1);
            break;
        case Part::Card:
            selected = -1;
            if (gestureRevision == model.revision)
                activate(at.id);
            break;
        default:
            break;
        }
    }

    void key(const KeyboardEvent &e) {
        if (back)
            return;
        auto sym = e.sym;
        const bool enterKey = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
        if (writing >= 0) {
            if (e.pressed && !rows[writing].field->composing() && (sym == XKB_KEY_Escape || enterKey))
                endEdit(enterKey);
            else
                dispatch.keyEvent(sym, e.utf32, e.modifiers, e.pressed, e.preedit);
            return;
        }
        if (dropdown >= 0) {
            if (!e.pressed)
                return;
            auto &f = model.rows[dropdown];
            if (sym == XKB_KEY_Escape || sym == XKB_KEY_Tab)
                dismissMenu();
            else if (enterKey || sym == XKB_KEY_space) {
                if (!e.repeat && gestureRevision == model.revision)
                    commit(dropdown, highlighted);
                dismissMenu();
            } else {
                int n = highlighted;
                if (sym == XKB_KEY_Home)
                    n = 0;
                if (sym == XKB_KEY_End)
                    n = int(f.labels.size()) - 1;
                if (sym == XKB_KEY_Down)
                    ++n;
                if (sym == XKB_KEY_Up)
                    --n;
                if (sym == XKB_KEY_Page_Down)
                    n += menuCount;
                if (sym == XKB_KEY_Page_Up)
                    n -= menuCount;
                // Jump to a family without stepping through thousands of fonts.
                if (e.utf32 > 32 && e.utf32 < 127 && !(e.modifiers & KeyMod::Ctrl)) {
                    if (elapsed(typedAt) > 900)
                        prefix.clear();
                    typedAt = micros();
                    prefix += g_ascii_tolower(char(e.utf32));
                    auto match =
                        ranges::find_if(f.labels, [&](const string &s) { return fold(s).starts_with(prefix); });
                    if (match != f.labels.end())
                        n = int(match - f.labels.begin());
                    else
                        prefix.clear();
                }
                highlighted = clamp(n, 0, int(f.labels.size()) - 1);
                firstOption = clamp(firstOption, highlighted - menuCount + 1, highlighted);
            }
            return;
        }
        if (e.pressed && !search->composing()) {
            if (sym == XKB_KEY_Escape) {
                if (dragging >= 0) {
                    dragging = -1;
                    down = {};
                } else if (!search->value().empty()) {
                    search->setValue("");
                    query.clear();
                    pinned = false;
                    selected = -1;
                    dirty = true;
                    scroll.jump(0);
                } else if (!e.repeat)
                    close(false);
                return;
            }
            if ((e.modifiers & KeyMod::Ctrl) && sym == XKB_KEY_4) {
                panel.hostRequest = "settings";
                panel.setOpen(false);
                return;
            }
            if (dirty)
                arrange();
            if ((e.modifiers & KeyMod::Ctrl) && sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
                navigate(sym - XKB_KEY_1);
                return;
            }
            if (sym == XKB_KEY_Down || sym == XKB_KEY_Up || sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab ||
                (enterKey && selected < 0)) {
                int step = sym == XKB_KEY_Up || sym == XKB_KEY_ISO_Left_Tab ||
                                   (sym == XKB_KEY_Tab && (e.modifiers & KeyMod::Shift))
                               ? -1
                               : 1;
                const int count = int(rows.size());
                int n = selected < 0 ? (step == 1 ? -1 : count) : selected;
                if (selected < 0 && sections[current].height) {
                    while (n + step >= 0 && n + step < count && model.rows[n + step].group != current)
                        n += step;
                }
                for (int i = 0; i < count; ++i) {
                    n = (n + count + step) % count;
                    if (rows[n].shown && model.rows[n].enabled) {
                        select(n);
                        break;
                    }
                }
                if (!enterKey)
                    return;
            }
            if (selected >= 0) {
                auto &f = model.rows[selected];
                if (enterKey || sym == XKB_KEY_space) {
                    if (!e.repeat)
                        activate(selected);
                    return;
                }
                if (sym == XKB_KEY_Delete && f.reset >= 0 && f.changed) {
                    commit(selected, -1);
                    return;
                }
                if (f.kind == "slider" && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
                    commit(selected, clamp(f.value + (sym == XKB_KEY_Right ? 1 : -1), 0, int(f.labels.size()) - 1));
                    return;
                }
            }
        }
        dispatch.keyEvent(sym, e.utf32, e.modifiers, e.pressed, e.preedit);
    }

    bool drawRow(Renderer &r, int i, Hit hover, float progress) {
        auto &row = rows[i];
        const auto &f = model.rows[i];
        const float top = row.y - scroll.current;
        if (!row.shown || top + row.height + 24 < 0 || top >= h - searchHeight) {
            if (row.root)
                row.root->setVisible(false);
            return false;
        }
        if (!row.root)
            mountRow(r, row, f);
        row.root->setVisible(true);
        float width = w - 44, height = row.height;
        bool hovering = hover.id == i && (hover.part == Part::Slider || hover.part == Part::Card);
        row.hover.target(hovering || dropdown == i);
        row.pressed.target(down.id == i && (down.part == Part::Card || down.part == Part::Slider));
        row.revert.target(f.enabled && f.changed && f.reset >= 0);
        row.emphasis.target(hover == Hit{Part::Reset, i});
        row.reveal.target(1);
        int value = dragging == i ? draft : f.value;
        row.position.target(value);
        bool moving = row.hover.advance(fast, look.reduce);
        moving |= row.revert.advance(fast, look.reduce);
        moving |= row.emphasis.advance(fast, look.reduce);
        moving |= row.pressed.advance(fast, look.reduce);
        moving |= row.reveal.advance(slow, look.reduce);
        moving |= row.position.advance(fast, look.reduce || dragging == i);
        float alpha = row.reveal.current * progress;
        row.root->setOpacity(alpha);
        row.card->setOpacity(f.enabled ? 1 : .3f);
        place(*row.root, 8, row.y + (1 - alpha) * 12, w - 16, height);
        place(*row.card, 0, 0, width, height);
        row.card->setFill(lerpColor(look.face, look.hoverFill, row.hover.current));
        row.card->setBorder(look.accent, selected == i ? 1.5f : 0);
        row.reset->setVisible(row.revert.current > 0);
        row.reset->setFill(lerpColor(resetColor, resetHover, row.emphasis.current));
        place(*row.reset, width - 34 + row.revert.current * 28, 0, 34, height);
        row.undo->setPosition(13, (height - 14) / 2);
        row.undo->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.accent, row.emphasis.current)));
        row.note->setVisible(!f.note.empty());
        row.warning->setVisible(!f.enabled && !f.note.empty());
        if (!f.note.empty()) {
            row.note->setText(f.note);
            row.note->setMaxWidth(width - 12);
            alignText(r, *row.note, 12, height + 15);
            alignText(r, *row.warning, 0, height + 15);
        }
        row.title->setText(f.title);
        row.title->setMaxWidth(max(1.f, width - (row.tick.track ? trackWidth() + 46 : row.control ? 86 : 44)));
        row.title->setColor(f.kind == "toggle" ? look.ink : inactive);
        alignText(r, *row.title, 12, f.kind == "toggle" ? 22 : 14);
        row.value->setVisible(f.kind != "toggle" && !row.field);
        if (row.value->visible()) {
            row.value->setText(f.labels[value]);
            row.value->setMaxWidth(max(1.f, width - (row.tick.track ? trackWidth() + 46 : 44)));
            alignText(r, *row.value, 12, 35);
        }
        if (row.field) {
            place(*row.control, 12, 30, width - 36, 38);
            row.control->setBorder(writing == i ? look.accent : look.hoverWash, 1);
            place(*row.field, 0, 0, width - 36, 38);
            row.field->setPlaceholder(f.labels[0]);
            if (writing != i && row.field->value() != f.text)
                row.field->setValue(f.text);
            row.field->layout(r);
            moving |= row.caret->draw(r, *row.field, look.ink);
        } else if (row.tick.track) {
            float length = trackWidth();
            float frac = unit(row.position.current / max(1, int(f.labels.size()) - 1));
            place(*row.control, width - 24 - length, 11, length, 30);
            row.control->setTransformOrigin(length / 2, 15);
            float center = 8 + (length - 16) * frac;
            place(*row.tick.fill, 0, 0, center, 30);
            place(*row.knob, round(center) - 5, 0, 10, 30);
            float marker = 8 + (length - 16) * f.reset / max(1, int(f.labels.size()) - 1);
            bool same = value == f.reset;
            row.marker->setVisible(f.reset >= 0);
            row.marker->setFill(same ? withAlpha(look.accent, .2f) : look.muted);
            place(*row.marker, marker - 2, same ? 5 : 12, 4, same ? 20 : 6);
            moving |= row.tick.draw(row.flash, look, look.reduce);
        } else if (row.control) {
            place(*row.control, width - 68, 12, 44, 20);
            row.control->setTransformOrigin(22, 10);
            row.control->setScale(1 - .015f * row.pressed.current);
            row.control->setFill(lerpColor(off, look.accent, row.position.current));
            row.control->setBorder(withAlpha(look.accent, max(row.hover.current, row.position.current)), 1.5f);
            moving |= row.flash.draw(width - 68, 12, 44, 20);
        } else {
            row.arrow->setPosition(width - 27, 19);
            moving |= row.flash.draw(0, 0, width, height);
        }
        return moving;
    }

    bool drawMenu(Renderer &r) {
        if (!menu->visible())
            return false;
        bool moving = menuReveal.advance(medium, look.reduce);
        if (dropdown < 0 && !moving) {
            menu->setVisible(false);
            return false;
        }
        if (dropdown >= 0) {
            auto &row = rows[dropdown];
            auto &f = model.rows[dropdown];
            menuW = w - 44;
            menuX = railW + 8;
            float height = 8 + menuCount * menuPitch;
            float y = row.y + searchHeight - scroll.current;
            menuY = clamp(y + row.height + 4 + height <= h ? y + row.height + 4 : y - height - 4, 0.f,
                          max(0.f, h - height));
            for (int n = 0; n < menuLimit; ++n) {
                auto &choice = choices[n];
                choice.face->setVisible(n < menuCount);
                if (n >= menuCount)
                    continue;
                int k = firstOption + n;
                choice.hover.target(k == highlighted);
                moving |= choice.hover.advance(fast, look.reduce);
                choice.face->setFill(lerpColor(look.face, look.selectedFill, choice.hover.current));
                place(*choice.face, 4, 4 + n * menuPitch, menuW - 8, menuPitch - 2);
                choice.text->setText(f.labels[k]);
                choice.text->setColor(k == f.value ? look.accent : look.ink);
                choice.text->setMaxWidth(max(1.f, menuW - 30));
                alignText(r, *choice.text, 10, (menuPitch - 2) / 2);
            }
        }
        place(*menu, menuX, menuY, menuW, menuReveal.current * (8 + menuCount * menuPitch));
        menu->setOpacity(menuReveal.current);
        return moving;
    }

    Result draw(Renderer &r, bool &moving) {
        icons(r);
        bool closing = !panel.open || back;
        // LazerSettingsOverlay drives both layers from one OutQuint slide.
        // Its contentReady delay gates controls, not the content translation.
        float age = elapsed(opened);
        if (closing) {
            if (!closingAt) {
                closingAt = micros();
                closingFrom = reveal;
            }
            const float t = look.reduce ? 1 : unit(elapsed(closingAt) / slide);
            reveal = closingFrom * (1 - t * t);
            if (reveal <= 0)
                return panel.open ? Back : Closed;
            moving = true;
        } else {
            reveal = look.reduce ? 1 : ease(age / slide);
            moving |= reveal < 1;
        }
        float screen = panel.width();
        if (h != panel.height()) {
            h = panel.height();
            dirty = true;
        }
        moving |= railSize.advance(scrollTime, look.reduce);
        railW = min(railSize.current, max(0.f, screen - 300));
        w = min(400.f, screen - railW);
        layer->setSize(screen, h);
        place(*scrim, 0, 0, screen, h);
        scrim->setOpacity(.48f * reveal);
        place(*rail, -170 * (1 - reveal), 0, railW, h);
        place(*content, lerp(-min(570.f, screen), railW, reveal), 0, w, h);
        place(*header, 0, 0, w, searchHeight);
        place(*search, 0, 6, w - 42, 40);
        search->layout(r);
        moving |= caret.draw(r, *search, look.ink);
        magnifier->setPosition(w - 30, 18);
        place(*clip, 0, searchHeight, w, h - searchHeight);
        if (dirty)
            arrange();
        if (rebound) {
            if (elapsed(rebound) >= 80) {
                scroll.target(clamp(scroll.to, 0.f, maximum));
                rebound = 0;
                duration = 260;
            } else {
                moving = true;
            }
        }
        moving |= scroll.advance(duration, look.reduce);
        place(*stack, 0, -round(scroll.current), w, maximum + h);
        if (empty->visible()) {
            empty->setText(model.empty);
            alignText(r, *empty, w / 2, (h - searchHeight) / 2, true);
        }
        auto hover = hit(mouseX, mouseY);
        float center = scroll.current + (h - searchHeight) / 2;
        int nearest = current;
        for (int i = 0; i < int(sections.size()); ++i) {
            auto &s = sections[i];
            s.surface->setVisible(s.height > 0);
            s.dim->setVisible(s.height > 0);
            if (!s.height)
                continue;
            if (s.y <= center || !sections[nearest].height)
                nearest = i;
            place(*s.surface, 0, s.y, w, s.height);
            s.title->setText(model.sections[i]);
            alignText(r, *s.title, 16, 24);
        }
        if (selected >= 0)
            current = model.rows[selected].group;
        else if (!pinned || !sections[current].height)
            current = nearest;
        for (int i = 0; i < int(sections.size()); ++i) {
            auto &s = sections[i];
            s.shade.target(i == current ? 0 : hover == Hit{Part::Nav, i} ? .3f : .5f);
            moving |= s.shade.advance(scrollTime, look.reduce);
            place(*s.dim, 0, s.y, w, s.height);
            s.dim->setOpacity(s.shade.current);
        }
        int ordinal = 0;
        for (int i = 0; i < int(rows.size()); ++i) {
            const auto &row = rows[i];
            float progress = 1;
            if (!look.reduce && row.shown && row.y + row.height >= scroll.current && row.y < scroll.current + h) {
                progress = ease((age - contentDelay - 16 * ordinal++) / slow);
                moving |= progress < 1;
            }
            moving |= drawRow(r, i, hover, progress);
        }
        thumb->setVisible(maximum > 0 && (scroll.current != scroll.to || rebound || hover.part == Part::Slider));
        if (maximum > 0) {
            float view = h - searchHeight;
            float length = max(18.f, view * view / (maximum + view));
            place(*thumb, w - 3, (view - length) * unit(scroll.current / maximum), 2, length);
        }
        closeIcon->setPosition(railW / 2 - 8, 22);
        collapseIcon->setPosition(railW / 2 - 8, h - 40);
        expandIcon->setPosition(railW / 2 - 8, h - 40);
        collapseIcon->setVisible(expanded);
        expandIcon->setVisible(!expanded);
        navY.target(current * 50);
        moving |= navY.advance(medium, look.reduce);
        place(*active, 12, 64 + navY.current, railW - 24, 42);
        trail.target(current, 73 + current * 50, look.reduce);
        moving |= trail.paint(*mark, 4, 24, 4, true, look.light);
        const float spread = unit((railW - 70) / 100);
        for (int i = 0; i < int(sections.size()); ++i) {
            auto &s = sections[i];
            float y = 64 + i * 50;
            float alpha = look.reduce ? 1 : ease((age - 40 * i) / 500);
            if (!s.height)
                alpha *= .42f;
            s.hover.target(hover == Hit{Part::Nav, i});
            moving |= s.hover.advance(fast, look.reduce);
            place(*s.nav, 12, y, railW - 24, 42);
            s.nav->setOpacity(s.hover.current * alpha);
            s.icon->setPosition(25 + 10 * spread, y + 11);
            s.icon->setForegroundTint(fixedColorSpec(i == current ? look.accent : inactive));
            s.icon->setOpacity(alpha);
            s.caption->setText(model.sections[i]);
            s.caption->setColor(i == current ? look.ink : inactive);
            s.caption->setOpacity(alpha * spread);
            alignText(r, *s.caption, 70, y + 21);
            moving |= s.flash.draw(12, y, railW - 24, 42);
        }
        moving |= drawMenu(r);
        return Active;
    }
};

PreferencesPage::PreferencesPage(Node &root, Panel &panel, InputDispatcher &dispatch, const AppIndex &apps,
                                 const Look &look)
    : d(make_unique<Impl>(root, panel, dispatch, apps, look)) {}
PreferencesPage::~PreferencesPage() = default;

void PreferencesPage::show(int target, bool fromLauncher) {
    d->opened = micros();
    d->back = false;
    d->returning = fromLauncher;
    d->down = {};
    d->editing = false;
    d->closingAt = 0;
    d->reveal = 0;
    d->query.clear();
    d->search->setValue("");
    d->caret.reset();
    d->layer->setVisible(true);
    d->target = target;
    d->selected = d->dragging = d->dropdown = d->writing = -1;
    d->menu->setVisible(false);
    d->scroll.jump(0);
    d->rebound = 0;
    d->current = 0;
    d->pinned = false;
    d->dirty = d->snap = true;
    focus();
    puts("prefs:fonts");
    fflush(stdout);
    trace("preferences_open", "target=%d return=%d", target, fromLauncher);
}
void PreferencesPage::hide() {
    d->dispatch.pointerLeave();
    d->dispatch.setFocus(nullptr);
    d->layer->setVisible(false);
    trace("preferences_return");
}
void PreferencesPage::refresh() {
    d->dirty = true;
    d->search->setPlaceholder(d->model.placeholder);
    if (d->writing >= 0) {
        // Late font discovery must not discard an unrelated text draft.
        const auto &field = d->model.rows[d->writing];
        if (field.enabled && field.changedAt <= d->editRevision)
            d->editRevision = d->model.revision;
        else
            d->endEdit(false);
    }
    // A snapshot can arrive mid-gesture. Rebase only an unchanged option
    // list or slider, never a choice whose index now means something else.
    const int active = d->dropdown >= 0 ? d->dropdown : d->dragging;
    if (active >= 0 && d->model.rows[active].changedAt <= d->gestureRevision) {
        d->gestureRevision = d->model.revision;
        return;
    }
    d->dragging = -1;
    d->down = {};
    if (d->dropdown >= 0)
        d->dismissMenu();
}
void PreferencesPage::focus() {
    d->dispatch.setFocus(d->writing < 0 ? d->search->inputArea() : d->rows[d->writing].field->inputArea());
}
void PreferencesPage::pointer(const PointerEvent &event) {
    d->pointer(event);
    d->panel.requestUpdate();
}
void PreferencesPage::key(const KeyboardEvent &event) {
    d->key(event);
    d->panel.requestUpdate();
}
PreferencesPage::Result PreferencesPage::draw(Renderer &renderer, bool &moving) { return d->draw(renderer, moving); }
} // namespace lazer
