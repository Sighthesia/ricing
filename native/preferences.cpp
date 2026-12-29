#include "preferences.h"
#include "config_lease.h"
#include "config_store.h"
#include "editor_feedback.h"
#include "launcher_motion.h"
#include "power_policy.h"
#include "theme_schedule.h"
#include "ui_controls.h"
#include "core/ui_phase.h"
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <glib.h>
#include <numbers>
#include <numeric>

using namespace std;

namespace lazer {
namespace {
using Json = nlohmann::json;
constexpr float searchHeight = 52, choiceHeaderHeight = 52, menuPitch = 30, menuPadding = 9, menuGap = 5,
                menuBottomGap = 9, menuMaxHeight = 200, scrollTime = 300, slide = 600, contentDelay = 200;
constexpr int menuLimit = 6;
enum class Part {
    None,
    Outside,
    Close,
    Collapse,
    Nav,
    Search,
    ClearSearch,
    Card,
    CardItem,
    Reset,
    Slider,
    Option,
    Dismiss
};
struct Hit {
    Part part = Part::None;
    int id = -1;
    int sub = -1;
    bool operator==(const Hit &) const = default;
};

string trimText(const string &text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == string::npos)
        return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

string expandTilde(const string &path) {
    if (path.empty() || path[0] != '~')
        return path;
    const char *home = g_getenv("HOME");
    if (!home || !*home)
        home = g_get_home_dir();
    if (!home || !*home)
        return path;
    if (path == "~")
        return home;
    if (path.size() > 1 && path[1] == '/')
        return string(home) + path.substr(1);
    return path;
}

bool parseClockMinutes(const string &text, int &minutes) {
    const size_t colon = text.find(':');
    if (colon == string::npos || colon == 0 || colon + 1 >= text.size())
        return false;
    const string hs = text.substr(0, colon), ms = text.substr(colon + 1);
    if (hs.size() > 2 || ms.size() > 2)
        return false;
    for (char c : hs)
        if (c < '0' || c > '9')
            return false;
    for (char c : ms)
        if (c < '0' || c > '9')
            return false;
    const int h = atoi(hs.c_str()), m = atoi(ms.c_str());
    if (h < 0 || h > 23 || m < 0 || m > 59)
        return false;
    minutes = h * 60 + m;
    return true;
}

struct RailBtn {
    Box *surface = nullptr;
    Pulse flash;
    Tween hover, pressed;
};

struct CardNode {
    Node *root = nullptr;
    Box *surface = nullptr, *strip = nullptr, *busyBox = nullptr;
    array<Box *, 5> swatches{};
    Label *name = nullptr;
    Pulse flash;
    Tween hover, border, busyDim;
};

string formatAspectRatio(int w, int h) {
    if (w <= 0 || h <= 0)
        return {};
    const float r = float(w) / float(h);
    struct Preset {
        float ratio;
        const char *label;
    };
    static constexpr Preset presets[] = {
        {32.f / 9.f, "32:9"},      {3440.f / 1440.f, "21:9"}, {21.f / 9.f, "21:9"}, {16.f / 9.f, "16:9"},
        {16.f / 10.f, "16:10"},    {3.f / 2.f, "3:2"},        {4.f / 3.f, "4:3"},   {5.f / 4.f, "5:4"},
        {1.f, "1:1"},              {4.f / 5.f, "4:5"},        {3.f / 4.f, "3:4"},   {2.f / 3.f, "2:3"},
        {10.f / 16.f, "10:16"},    {9.f / 16.f, "9:16"},      {9.f / 21.f, "9:21"},
    };
    for (const auto &p : presets) {
        if (fabsf(r - p.ratio) / p.ratio <= 0.015f)
            return p.label;
    }
    const int g = std::gcd(w, h);
    const int rw = w / g, rh = h / g;
    if (rw <= 32 && rh <= 32)
        return to_string(rw) + ":" + to_string(rh);
    char buf[24];
    if (r >= 1.f)
        snprintf(buf, sizeof(buf), "%.2f:1", r);
    else
        snprintf(buf, sizeof(buf), "1:%.2f", 1.f / r);
    return buf;
}

struct WallpaperPreviewNodes {
    Box *canvas = nullptr;
    Box *floorPlate = nullptr;
    Image *image = nullptr;
    array<Box *, 4> cropMasks{};
    array<Box *, 2> deadMasks{};
    Box *travelFrame = nullptr;
    Box *viewFrame = nullptr;
    Label *badge = nullptr;
    Label *emptyLabel = nullptr;
    Label *infoSrc = nullptr;
    Label *infoScreen = nullptr;
    Label *infoView = nullptr;
    Label *infoRegion = nullptr;
    string loadedPath;
    string lastMode;
    Tween viewX, viewY, viewW, viewH;
    bool geomInit = false;
};

struct Row {
    Node *root = nullptr;
    Box *card = nullptr, *reset = nullptr, *control = nullptr, *knob = nullptr, *marker = nullptr;
    Node *cardsGrid = nullptr;
    Label *cardsTitle = nullptr, *cardsSubtitle = nullptr;
    vector<CardNode> cards;
    Tween cardsDim;
    unique_ptr<WallpaperPreviewNodes> preview;
    Input *field = nullptr;
    unique_ptr<EditorFeedback> caret;
    Label *title = nullptr, *value = nullptr, *note = nullptr, *warning = nullptr;
    Image *undo = nullptr, *arrow = nullptr, *arrowUp = nullptr;
    Pulse flash, resetFlash;
    SliderTick tick;
    Tween hover, revert, pressed, emphasis, resetPressed, position, reveal, knobScale, markerH, cardBorder;
    float y = 0, baseHeight = 0, height = 0;
    bool shown = false;
};

struct Section {
    Box *surface = nullptr, *nav = nullptr, *dim = nullptr;
    Tween shade;
    Label *title = nullptr, *caption = nullptr;
    Image *icon = nullptr, *headerIcon = nullptr;
    float y = 0, height = 0;
    Tween hover, pressed;
    Pulse flash;
};

struct Option {
    Box *face = nullptr;
    Label *text = nullptr;
    Pulse flash;
    Tween hover;
};
} // namespace

struct PreferencesPage::Impl {
    Panel &panel;
    InputDispatcher &dispatch;
    const AppIndex::Preferences &model;
    const Look &look;
    Node *layer, *content, *stack;
    Box *scrim, *rail, *header, *clip, *mark, *active, *menu, *clearBg, *scrollShadow, *scrollThumb = nullptr;
    Input *search;
    Label *empty, *emptyHint;
    EditorFeedback caret;
    Image *closeIcon = nullptr, *collapseIcon = nullptr, *expandIcon = nullptr, *magnifier = nullptr,
          *clearIcon = nullptr;
    RailBtn closeBtn, collapseBtn;
    vector<Section> sections;
    vector<Row> rows;
    array<Option, menuLimit> choices;
    launcher::Trail trail;
    Tween scroll, railSize, navY, menuReveal, clearHover, clearPressed, shadowFade;
    long long closingAt = 0;
    float reveal = 0, closingFrom = 0;
    long long opened = 0, rebound = 0, typedAt = 0;
    float duration = scrollTime, maximum = 0, railW = 0, w = 0, h = 0;
    float mouseX = -1, mouseY = -1;
    int current = 0, selected = -1, target = -1, dragging = -1, draft = 0;
    int writing = -1, editRevision = 0;
    int dropdown = -1, activeMenuRow = -1, firstOption = 0, highlighted = 0, menuCount = 0, gestureRevision = 0;
    float activeMenuTargetHeight = 0;
    bool ensureMenuVisible = false;
    int lastSliderClickRow = -1;
    long long lastSliderClickAt = 0;
    float lastSliderClickX = 0;
    int wheelDetent = 0;
    uint32_t wheelTime = 0;
    Hit down;
    bool managed = false;
    bool expanded = true, returning = false, back = false, editing = false;
    bool dirty = true, snap = true, mounted = false, pinned = false;
    string query, prefix;
    Color sectionColor, inactive, warning, off, track, thumbColor, fieldColor, resetColor, resetHover;
    Color panelBg, rowHover, menuBg, menuHover;

    Impl(Node &root, Panel &p, InputDispatcher &d, const AppIndex &apps, const Look &l)
        : panel(p), dispatch(d), model(apps.preferences), look(l), rows(model.rows.size()), managed(apps.managed) {
        sections.resize(model.sections.size());
        layer = child<Node>(root);
        scrim = box(*layer, hex("#000000"));
        content = child<Node>(*layer);
        content->setClipChildren(true);
        header = box(*content, l.railInk);
        search = child<Input>(*header);
        search->setControlHeight(40);
        search->setFontSize(13);
        search->setPlaceholder(model.placeholder);
        search->setFrameVisible(false);
        search->setClearButtonEnabled(false);
        caret.mount(*search, *header, l);
        clearBg = box(*header, l.hoverWash, 12);
        clearBg->setVisible(false);
        search->setOnChange([this](const string &text) {
            query = fold(normalizedText(text));
            dropdown = activeMenuRow = selected = target = dragging = -1;
            activeMenuTargetHeight = 0;
            menuReveal.jump(0);
            menu->setVisible(false);
            pinned = false;
            dirty = true;
            scroll.jump(0);
            panel.requestUpdate();
        });
        clip = box(*content, l.surface);
        clip->setClipChildren(true);
        stack = child<Node>(*clip);
        for (auto &s : sections) {
            s.surface = box(*stack, l.face);
            s.dim = box(*stack, hex("#000000"));
            s.dim->setHitTestVisible(false);
            s.dim->setZIndex(4);
            s.title = label(*s.surface, "", sectionHeaderTitleSize, l.ink, FontWeight::SemiBold);
        }
        menu = box(*stack, l.surface, 5);
        menu->setClipChildren(true);
        menu->setZIndex(3);
        for (auto &c : choices) {
            c.face = box(*menu, transparent, 5);
            c.text = label(*c.face, "", 14, l.ink);
            c.flash.mount(*c.face, l, 5);
        }
        menu->setVisible(false);
        scrollShadow = child<Box>(*clip);
        scrollShadow->setHitTestVisible(false);
        scrollShadow->setZIndex(5);
        scrollShadow->setStyle(RoundedRectStyle{
            .fill = rgba(0, 0, 0, 0),
            .border = clearColor(),
            .fillMode = FillMode::LinearGradient,
            .gradientDirection = GradientDirection::Vertical,
            .gradientStops = {GradientStop{0.f, rgba(0, 0, 0, 0)}, GradientStop{0.f, rgba(0, 0, 0, 0)},
                              GradientStop{1.f, rgba(0, 0, 0, 0x55 / 255.f)},
                              GradientStop{1.f, rgba(0, 0, 0, 0x55 / 255.f)}},
            .radius = 0.f,
            .softness = 0.f,
            .borderWidth = 0.f,
        });
        scrollShadow->setOpacity(0);
        scrollShadow->setVisible(false);
        scrollThumb = box(*clip, scrollbarThumbColor(l, false), scrollbarWidth * 0.5f);
        scrollThumb->setHitTestVisible(false);
        scrollThumb->setZIndex(6);
        scrollThumb->setVisible(false);
        empty = label(*clip, "", 15, l.ink);
        emptyHint = label(*clip, "尝试其他关键词", 12, l.muted);
        empty->setVisible(false);
        emptyHint->setVisible(false);
        rail = box(*layer, l.railInk);
        closeBtn.surface = box(*rail, l.hoverWash, 12);
        closeBtn.flash.mount(*rail, l, 12);
        collapseBtn.surface = box(*rail, l.hoverWash, 12);
        collapseBtn.flash.mount(*rail, l, 12);
        active = box(*rail, l.selectedFill, 10);
        for (auto &s : sections) {
            s.nav = box(*rail, l.hoverWash, 10);
            s.caption = label(*rail, "", 14, l.inactive);
            s.flash.mount(*rail, l, 10);
        }
        mark = box(*rail, l.accent, 2);
        trail.pulse.mount(*rail, l, 2, true);
        railSize.jump(170);
        navY.jump(0);
        syncColors();
    }

    void syncColors() {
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
        // Match RightSidebar light ladder (railInk < panelBg < section < face)
        // so gaps stay evenly stepped between rail and tinted section blocks.
        panelBg = panelSurface(look);
        rowHover = actionHoverVeil(look);
        menuBg = withAlpha(look.surface, 0xF5 / 255.f);
        menuHover = actionHoverVeil(look);
        if (scrollShadow) {
            const float shA = look.light ? 0x22 / 255.f : 0x55 / 255.f;
            scrollShadow->setStyle(RoundedRectStyle{
                .fill = rgba(0, 0, 0, 0),
                .border = clearColor(),
                .fillMode = FillMode::LinearGradient,
                .gradientDirection = GradientDirection::Vertical,
                .gradientStops = {GradientStop{0.f, rgba(0, 0, 0, 0)}, GradientStop{0.f, rgba(0, 0, 0, 0)},
                                  GradientStop{1.f, rgba(0, 0, 0, shA)}, GradientStop{1.f, rgba(0, 0, 0, shA)}},
                .radius = 0.f,
                .softness = 0.f,
                .borderWidth = 0.f,
            });
        }
        caret.recolor(*search, look);

        header->setFill(look.railInk);
        clearBg->setFill(rowHover);
        clip->setFill(panelBg);
        rail->setFill(look.railInk);
        closeBtn.surface->setFill(rowHover);
        closeBtn.flash.recolor(look, 12);
        collapseBtn.surface->setFill(rowHover);
        collapseBtn.flash.recolor(look, 12);
        active->setFill(look.selectedFill);
        mark->setFill(look.accent);
        trail.pulse.recolor(look, 2, true);
        menu->setFill(menuBg);
        menu->setBorder(look.accent, 2.f);
        for (auto &c : choices)
            c.flash.recolor(look, 5);
        empty->setColor(look.ink);
        emptyHint->setColor(look.muted);
        for (auto &s : sections) {
            s.surface->setFill(sectionColor);
            s.title->setColor(look.ink);
            s.nav->setFill(rowHover);
            s.flash.recolor(look, 10);
        }
        if (magnifier)
            magnifier->setForegroundTint(fixedColorSpec(look.muted));
        for (size_t i = 0; i < rows.size() && i < model.rows.size(); ++i) {
            auto &row = rows[i];
            if (!row.root)
                continue;
            const auto &f = model.rows[i];
            if (f.kind == "cards") {
                row.card->setFill(look.face);
                row.cardsTitle->setColor(look.muted);
                row.cardsSubtitle->setColor(withAlpha(look.muted, .85f));
                for (auto &card : row.cards)
                    card.flash.recolor(look, 4);
                continue;
            }
            if (f.kind == "wallpaperPreview" && row.preview) {
                row.card->setFill(look.face);
                row.title->setColor(inactive);
                row.preview->canvas->setFill(sectionColor);
                row.preview->badge->setColor(look.muted);
                row.preview->emptyLabel->setColor(look.muted);
                const Color infoPrimary = lerpColor(look.muted, look.ink, 0.55f);
                row.preview->infoSrc->setColor(infoPrimary);
                row.preview->infoScreen->setColor(look.muted);
                row.preview->infoView->setColor(infoPrimary);
                row.preview->infoRegion->setColor(look.muted);
                row.preview->viewFrame->setBorder(look.accent, 2.f);
                continue;
            }
            const float radius = f.kind == "choice" ? lazer::choiceRadius : lazer::cardRadius;
            row.value->setColor(look.ink);
            row.note->setColor(look.muted);
            row.warning->setColor(warning);
            row.resetFlash.recolor(look, Radii(0.f, radius, radius, 0.f));
            if (row.field) {
                row.control->setFill(fieldColor);
                if (row.caret)
                    row.caret->recolor(*row.field, look);
            } else if (row.tick.track) {
                row.control->setFill(track);
                row.tick.fill->setFill(look.accent);
                row.knob->setFill(thumbColor);
                auto tint = look;
                tint.wash = look.tick;
                tint.halo = look.tickHalo;
                row.flash.recolor(tint, 2);
            } else if (row.control) {
                row.flash.recolor(look, 10);
            } else {
                row.flash.recolor(look, radius);
                if (row.arrow)
                    row.arrow->setForegroundTint(fixedColorSpec(inactive));
                if (row.arrowUp)
                    row.arrowUp->setForegroundTint(fixedColorSpec(inactive));
            }
        }
    }

    void icons(Renderer &r) {
        if (mounted)
            return;
        closeIcon = svg(*rail, r, "close.svg", 20, look.muted);
        collapseIcon = svg(*rail, r, "chevron-left.svg", 20, look.muted);
        expandIcon = svg(*rail, r, "chevron-right.svg", 20, look.muted);
        magnifier = svg(*header, r, "search.svg", 15, look.muted);
        clearIcon = svg(*header, r, "close.svg", 12, look.muted);
        clearIcon->setVisible(false);
        const char *legacy[] = {"settings.svg", "podium.svg", "bell.svg"};
        for (int i = 0; i < int(sections.size()); ++i) {
            const string &name = i < int(model.icons.size()) && !model.icons[i].empty()
                                     ? model.icons[i]
                                     : i < 3 ? string(legacy[i]) : string("settings.svg");
            sections[i].icon = svg(*rail, r, name, 20, inactive);
            sections[i].headerIcon = svg(*sections[i].surface, r, name, sectionHeaderIconSize, inactive);
            sections[i].headerIcon->setPosition(sectionHeaderInset,
                                                round((sectionHeaderH - sectionHeaderIconSize) / 2.f));
        }
        mounted = true;
    }

    static float cardsTitleBand(const AppIndex::Preference &f) {
        const float titleH = 15.f;
        const float subtitleH = f.cardsBlockedNote.empty() ? 0.f : 14.f;
        return 10.f + titleH + 2.f + subtitleH + 6.f;
    }

    static float cardsHeight(const AppIndex::Preference &f) {
        const int n = int(f.cards.size());
        const int rowCount = (n + 3) / 4;
        return cardsTitleBand(f) + rowCount * 64.f + max(0, rowCount - 1) * 6.f + 12.f;
    }

    void mountCards(Renderer &r, Row &row, const AppIndex::Preference &f) {
        row.root = child<Node>(*stack);
        row.card = box(*row.root, look.face, 6);
        row.card->setZIndex(1);
        row.cardsTitle = label(*row.card, f.title, 11, look.muted);
        row.cardsTitle->setZIndex(2);
        row.cardsSubtitle = label(*row.card, f.cardsBlockedNote, 10, withAlpha(look.muted, .85f));
        row.cardsSubtitle->setZIndex(2);
        row.cardsSubtitle->setVisible(!f.cardsBlockedNote.empty());
        row.cardsGrid = child<Node>(*row.card);
        row.cardsGrid->setZIndex(1);
        row.cardsDim.jump(f.cardsActive ? 1.f : .55f);
        for (size_t k = 0; k < f.cards.size(); ++k) {
            const auto &card = f.cards[k];
            CardNode node;
            node.root = child<Node>(*row.cardsGrid);
            node.surface = box(*node.root, look.face, 4);
            node.surface->setZIndex(0);
            node.strip = box(*node.root, sectionColor, 3);
            node.strip->setZIndex(1);
            node.strip->setClipChildren(true);
            for (int j = 0; j < 5; ++j) {
                node.swatches[j] = box(*node.strip, off, 0);
                node.swatches[j]->setZIndex(1);
            }
            node.busyBox = box(*node.strip, look.accent, 0);
            node.busyBox->setZIndex(4);
            node.busyBox->setVisible(false);
            node.name = label(*node.root, card.label, 10, look.ink);
            node.name->setZIndex(2);
            node.flash.mount(*node.root, look, 4);
            if (node.flash.bleed)
                node.flash.bleed->setZIndex(3);
            if (node.flash.wash)
                node.flash.wash->setZIndex(3);
            node.hover.jump(0);
            node.border.jump(int(k) == f.value ? 1.5f : 0.f);
            node.busyDim.jump(card.busy ? .55f : 1.f);
            row.cards.push_back(std::move(node));
        }
    }

    static constexpr float wallpaperPreviewHeight = 228.f;

    void mountWallpaperPreview(Row &row, const AppIndex::Preference &f) {
        row.root = child<Node>(*stack);
        row.card = box(*row.root, look.face, lazer::cardRadius);
        row.card->setZIndex(1);
        row.title = label(*row.card, f.title, 11, inactive);
        row.title->setZIndex(2);
        auto p = make_unique<WallpaperPreviewNodes>();
        p->badge = label(*row.card, "", 11, look.muted);
        p->badge->setZIndex(2);
        p->canvas = box(*row.card, sectionColor, 4.f);
        p->canvas->setClipChildren(true);
        p->canvas->setZIndex(2);
        p->floorPlate = box(*p->canvas, hex("#1c1b1f"), 2.f);
        p->floorPlate->setZIndex(0);
        p->floorPlate->setHitTestVisible(false);
        p->image = child<Image>(*p->canvas);
        p->image->setFit(ImageFit::Stretch);
        p->image->setZIndex(1);
        p->image->setHitTestVisible(false);
        p->image->setAsyncReadyCallback([this] { panel.requestUpdate(); });
        for (int k = 0; k < 4; ++k) {
            p->cropMasks[k] = box(*p->canvas, rgba(0, 0, 0, 0.44f), 0.f);
            p->cropMasks[k]->setZIndex(2);
            p->cropMasks[k]->setHitTestVisible(false);
            p->cropMasks[k]->setVisible(false);
        }
        for (int k = 0; k < 2; ++k) {
            p->deadMasks[k] = box(*p->canvas, rgba(0, 0, 0, 0.34f), 0.f);
            p->deadMasks[k]->setZIndex(3);
            p->deadMasks[k]->setHitTestVisible(false);
            p->deadMasks[k]->setVisible(false);
        }
        p->travelFrame = box(*p->canvas, transparent, 1.f);
        p->travelFrame->setBorder(rgba(1.f, 1.f, 1.f, 0.42f), 1.f);
        p->travelFrame->setZIndex(4);
        p->travelFrame->setHitTestVisible(false);
        p->travelFrame->setVisible(false);
        p->viewFrame = box(*p->canvas, transparent, 2.f);
        p->viewFrame->setBorder(look.accent, 2.f);
        p->viewFrame->setZIndex(5);
        p->viewFrame->setHitTestVisible(false);
        p->viewFrame->setVisible(false);
        p->emptyLabel = label(*p->canvas, "", 12, look.muted);
        p->emptyLabel->setZIndex(6);
        p->emptyLabel->setVisible(false);
        const Color infoPrimary = lerpColor(look.muted, look.ink, 0.55f);
        p->infoSrc = label(*row.card, "", 11, infoPrimary);
        p->infoSrc->setZIndex(2);
        p->infoScreen = label(*row.card, "", 11, look.muted);
        p->infoScreen->setZIndex(2);
        p->infoView = label(*row.card, "", 11, infoPrimary);
        p->infoView->setZIndex(2);
        p->infoRegion = label(*row.card, "", 11, look.muted);
        p->infoRegion->setZIndex(2);
        row.preview = std::move(p);
    }

    // Allocate only rows reached by the viewport. Its controls survive
    // scrolling, so changing the selected row cannot reset another flash.
    void mountRow(Renderer &r, Row &row, const AppIndex::Preference &f) {
        if (f.kind == "cards") {
            mountCards(r, row, f);
            return;
        }
        if (f.kind == "wallpaperPreview") {
            mountWallpaperPreview(row, f);
            return;
        }
        const float cardRadius = f.kind == "choice" ? lazer::choiceRadius : lazer::cardRadius;
        const Radii resetRadii(0.f, cardRadius, cardRadius, 0.f);
        row.root = child<Node>(*stack);
        row.reset = box(*row.root, resetColor, 0);
        row.reset->setRadii(resetRadii);
        row.resetFlash.mount(*row.reset, look, resetRadii);
        row.undo = svg(*row.reset, r, "undo.svg", 14, look.muted);
        row.undo->setZIndex(2);
        row.card = box(*row.root, f.kind == "choice" ? fieldColor : look.face, cardRadius);
        row.card->setZIndex(1);
        row.title = label(*row.card, f.title, f.kind == "toggle" ? 14 : 11, inactive);
        row.note = label(*row.root, "", 11, look.muted);
        row.note->setZIndex(3);
        row.warning = label(*row.root, "!", 12, warning, FontWeight::Bold);
        row.warning->setZIndex(3);
        row.value = label(*row.card, "", 14, look.ink, FontWeight::SemiBold);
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
            row.control = box(*row.card, off, ui_controls::kSwitchTrackH * 0.5f);
            row.knob = box(*row.control, look.muted, ui_controls::kSwitchKnobSz * 0.5f);
            row.flash.mount(*row.card, look, ui_controls::kSwitchTrackH * 0.5f);
        } else if (f.kind == "slider") {
            row.control = box(*row.card, track, 4);
            row.tick.track = row.control;
            row.tick.fill = box(*row.control, look.accent, 4);
            row.tick.fill->setZIndex(1);
            row.knob = box(*row.control, thumbColor, 5);
            row.knob->setZIndex(3);
            row.marker = box(*row.control, withAlpha(readableTextColorForBackground(look.accent), .88f), 2);
            row.marker->setZIndex(4);
            row.markerH.jump(f.value == f.reset ? 20.f : 6.f);
            row.knobScale.jump(1.f);
        } else {
            row.arrow =
                svg(*row.card, r, f.kind == "choice" ? "chevron-down.svg" : "chevron-right.svg", 16, inactive);
            if (f.kind == "choice") {
                row.arrowUp = svg(*row.card, r, "chevron-up.svg", 16, inactive);
                row.arrowUp->setVisible(false);
            }
            row.flash.mount(*row.card, look, cardRadius);
        }
        row.revert.jump(f.changed && f.reset >= 0);
        row.position.jump(f.value);
        row.cardBorder.jump(0);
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
                const bool matches = entire || fold(f.title + " " + f.key + " " + f.keywords).contains(query);
                if (matches && !row.shown && !snap)
                    row.reveal.jump(0);
                row.shown = matches;
                if (!matches)
                    continue;
                if (y == s.y)
                    y += sectionHeaderH;
                row.y = y;
                if (f.kind == "cards") {
                    row.baseHeight = row.height = cardsHeight(f);
                } else if (f.kind == "wallpaperPreview") {
                    row.baseHeight = row.height = wallpaperPreviewHeight;
                } else {
                    row.baseHeight = f.kind == "toggle" ? 44.f : f.kind == "text" ? 78.f : choiceHeaderHeight;
                    const float menuExtra =
                        (i == activeMenuRow && menuReveal.current > 0.f)
                            ? (menuGap + activeMenuTargetHeight + menuBottomGap) * menuReveal.current
                            : 0.f;
                    const float footerExtra = f.note.empty() ? 0.f : 30.f;
                    row.height = row.baseHeight + menuExtra + footerExtra;
                }
                y += row.height + 8;
            }
            if (y > s.y)
                y += sectionGap;
            s.height = y - s.y;
            if (s.height)
                y += sectionGap;
        }
        empty->setVisible(!y);
        emptyHint->setVisible(!y);
        maximum = max(0.f, y - (h - searchHeight));
        if (target >= 0) {
            select(target, true);
            target = -1;
        }
        if (ensureMenuVisible && dropdown >= 0 && dropdown < int(rows.size())) {
            ensureMenuVisible = false;
            const auto &f = model.rows[dropdown];
            const float fullExtra = menuGap + activeMenuTargetHeight + menuBottomGap;
            const float remaining = fullExtra * (1.f - menuReveal.current);
            const float projectedMax = max(0.f, maximum + remaining);
            const float neededBottom =
                rows[dropdown].y + choiceHeaderHeight + fullExtra + (f.note.empty() ? 0.f : 30.f) + 8.f;
            const float view = max(0.f, h - searchHeight);
            if (neededBottom > scroll.to + view) {
                rebound = 0;
                duration = scrollTime;
                scroll.target(clamp(neededBottom - view, 0.f, projectedMax));
            }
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
        if (dropdown == i) {
            if (rows[i].root)
                rows[i].flash.restart(look.reduce);
            dismissMenu();
            return;
        }
        if (rows[i].root && model.rows[i].kind != "cards")
            rows[i].flash.restart(look.reduce);
        prefix.clear();
        dropdown = activeMenuRow = i;
        gestureRevision = model.revision;
        const auto &f = model.rows[i];
        highlighted = f.value;
        menuCount = min(menuLimit, int(f.labels.size()));
        activeMenuTargetHeight = min(menuMaxHeight, float(f.labels.size()) * menuPitch + menuPadding * 2.f);
        firstOption = clamp(highlighted - menuCount / 2, 0, max(0, int(f.labels.size()) - menuCount));
        menuReveal.jump(0);
        menuReveal.target(1);
        menu->setVisible(true);
        ensureMenuVisible = true;
        dirty = true;
        trace("preferences_menu", "row=%d options=%zu", i, f.labels.size());
    }

    void commit(int i, int value) {
        auto &f = model.rows[i];
        if (!managed && f.kind == "text") {
            if (value != -1 || !f.enabled || !f.changed || f.reset < 0)
                return;
            const string key = f.key;
            const string next = f.defaultText;
            if (!f.path.empty()) {
                const auto written = ConfigStore::set("settings", f.path, Json(next).dump());
                if (!written.ok) {
                    trace("config_write_failed", "domain=settings error=%s row=%d via=standalone",
                          written.error.c_str(), i);
                    return;
                }
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=standalone",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
            }
            if (rows[i].root && !look.reduce)
                rows[i].resetFlash.restart(false);
            trace("preferences_adjust", "revision=%d row=%d index=-1 via=standalone", model.revision, i);
            if (panel.onConfigChanged)
                panel.onConfigChanged();
            if (key == "autoCity" && panel.onGeocodeCity)
                panel.onGeocodeCity("");
            return;
        }
        const int targetVal = value == -1 ? f.reset : value;
        if (!f.enabled || (targetVal >= 0 && targetVal == f.value))
            return;
        auto feedback = [&] {
            auto &row = rows[i];
            if (row.root && !look.reduce) {
                if (value == -1)
                    row.resetFlash.restart(false);
                if (row.tick.track)
                    row.tick.start = micros();
                else if (value != -1)
                    row.flash.restart(false);
            }
        };
        if (!managed && !f.path.empty() && targetVal >= 0 && targetVal < int(f.json.size())) {
            ConfigStore::Result written;
            const std::string_view energyPrefix = "power.";
            const std::string_view subKey = f.path.starts_with(energyPrefix)
                                                ? std::string_view(f.path).substr(energyPrefix.size())
                                                : std::string_view{};
            if (power_policy::isEnergyOptionKey(subKey)) {
                bool parsedVal = true;
                try {
                    auto j = Json::parse(f.json[targetVal]);
                    if (j.is_boolean())
                        parsedVal = j.get<bool>();
                } catch (...) {
                }
                written = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
                    power_policy::applyEnergyOptionValue(doc, subKey, parsedVal);
                });
            } else {
                written = ConfigStore::set("settings", f.path, f.json[targetVal]);
            }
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
        if (managed && panel.configLease && panel.configLease->ready() && !f.path.empty() && targetVal >= 0 &&
            targetVal < int(f.json.size())) {
            const auto path = f.path;
            const auto next = f.json[targetVal];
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
        const auto &f = model.rows[i];
        if (managed) {
            if (commitText && editRevision == model.revision && row.field->value().size() <= 4096) {
                g_autofree auto *escaped = g_uri_escape_string(row.field->value().c_str(), nullptr, false);
                printf("edit:%d:%d:%s\n", editRevision, i, escaped);
                fflush(stdout);
            }
            trace("preferences_text", "row=%d commit=%d", i, commitText);
            row.caret->reset();
            row.field->setValue(model.rows[i].text);
            dispatch.setFocus(search->inputArea());
            return;
        }
        if (!commitText) {
            trace("preferences_text", "row=%d commit=0", i);
            row.caret->reset();
            row.field->setValue(f.text);
            dispatch.setFocus(search->inputArea());
            return;
        }
        const string key = f.key;
        const string draft = trimText(row.field->value());
        const string old = f.text;
        string next = old;
        bool valid = true, write = false;
        if (key == "wallpaperPath") {
            if (draft.empty()) {
                next.clear();
                write = next != old;
            } else {
                const string candidate = expandTilde(draft);
                error_code ec;
                if (filesystem::is_regular_file(candidate, ec)) {
                    next = candidate;
                    write = next != old;
                } else {
                    valid = false;
                    next = old;
                }
            }
        } else if (key == "autoSunrise" || key == "autoSunset" ||
                   key == "chargeScheduleStart" || key == "chargeScheduleEnd") {
            int minutes = 0;
            if (parseClockMinutes(draft, minutes)) {
                char buffer[8];
                g_snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
                next = buffer;
                write = next != old;
            } else {
                valid = false;
                next = old;
            }
        } else if (key == "autoCity") {
            next = draft;
            write = next != old;
        } else if (key == "autoLatitude") {
            if (draft.empty()) {
                next.clear();
                write = next != old;
            } else {
                double parsed = 0;
                if (parseLatitude(draft, parsed)) {
                    next = draft;
                    write = next != old;
                } else {
                    valid = false;
                    next = old;
                }
            }
        } else if (key == "autoLongitude") {
            if (draft.empty()) {
                next.clear();
                write = next != old;
            } else {
                double parsed = 0;
                if (parseLongitude(draft, parsed)) {
                    next = draft;
                    write = next != old;
                } else {
                    valid = false;
                    next = old;
                }
            }
        } else {
            valid = false;
            next = old;
        }
        if (valid && write && !f.path.empty()) {
            const auto written = ConfigStore::set("settings", f.path, Json(next).dump());
            if (written.ok) {
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=standalone",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
                trace("preferences_text", "row=%d commit=1", i);
                if (panel.onConfigChanged)
                    panel.onConfigChanged();
            } else {
                trace("config_write_failed", "domain=settings error=%s row=%d via=standalone",
                      written.error.c_str(), i);
                valid = false;
                next = old;
            }
        } else {
            trace("preferences_text", "row=%d commit=1 valid=%d", i, valid ? 1 : 0);
        }
        row.caret->reset();
        row.field->setValue(next);
        if (key == "autoCity" && panel.onGeocodeCity)
            panel.onGeocodeCity(next);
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

    void clearSearch() {
        search->setValue("");
        query.clear();
        dropdown = activeMenuRow = selected = target = dragging = -1;
        activeMenuTargetHeight = 0;
        menuReveal.jump(0);
        menu->setVisible(false);
        pinned = false;
        dirty = true;
        scroll.jump(0);
        dispatch.setFocus(search->inputArea());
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
        if (dropdown >= 0)
            dismissMenu();
        current = group;
        pinned = true;
        selected = -1;
        rebound = 0;
        duration = scrollTime;
        scroll.target(clamp(sections[group].y, 0.f, maximum));
        sections[group].flash.restart(look.reduce);
    }

    void wheel(float delta, bool overMenu) {
        if (dropdown >= 0) {
            auto &f = model.rows[dropdown];
            if (overMenu && int(f.labels.size()) > menuLimit) {
                firstOption = clamp(firstOption + (delta < 0 ? -1 : 1), 0, max(0, int(f.labels.size()) - menuCount));
                return;
            }
            dismissMenu();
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

    bool pointOverMenu(float x, float y) const {
        if (dropdown < 0 || dropdown >= int(rows.size()))
            return false;
        const float mx = railW + 8;
        const float my = rows[dropdown].y + choiceHeaderHeight + menuGap + searchHeight - scroll.current;
        const float mw = w - 44;
        const float mh = menuReveal.current * activeMenuTargetHeight;
        return y >= searchHeight && y <= h && x >= mx && x < mx + mw && y >= my && y < my + mh;
    }

    Hit hit(float x, float y) const {
        if (dropdown >= 0) {
            if (pointOverMenu(x, y)) {
                const float mx = railW + 8;
                const float my = rows[dropdown].y + choiceHeaderHeight + menuGap + searchHeight - scroll.current;
                const float mw = w - 44;
                if (x >= mx + menuPadding && x < mx + mw - menuPadding) {
                    const int n = int(floor((y - (my + menuPadding)) / menuPitch));
                    if (n >= 0 && n < menuCount)
                        return {Part::Option, n + firstOption};
                }
            }
            return {Part::Dismiss};
        }
        if (x < 0 || x > w + railW || y < 0 || y > h)
            return {Part::Outside};
        if (x < railW) {
            if (y < 56)
                return {Part::Close};
            if (y > h - 56)
                return {Part::Collapse};
            int i = int(floor((y - 64) / 50));
            if (i >= 0 && i < int(sections.size()) && y < 106 + i * 50)
                return {Part::Nav, i};
            return {};
        }
        if (y < searchHeight) {
            if (!search->value().empty() && x >= railW + w - 36 && x <= railW + w - 4 && y >= 10 && y <= 42)
                return {Part::ClearSearch};
            return {Part::Search};
        }
        const float py = y + scroll.current - searchHeight;
        for (int i = 0; i < int(sections.size()); ++i)
            if (i != current && py >= sections[i].y && py < sections[i].y + sections[i].height)
                return {Part::Nav, i};
        for (int i = 0; i < int(rows.size()); ++i) {
            auto &row = rows[i];
            auto &f = model.rows[i];
            const float activeH = f.kind == "choice" ? row.baseHeight : row.height;
            if (!row.shown || !f.enabled || py < row.y || py >= row.y + activeH || x < railW + 8 || x > railW + w - 8)
                continue;
            if (f.kind == "cards") {
                const float localX = x - (railW + 8), localY = py - row.y;
                const float gridW = (w - 44.f) - 24.f;
                const float cardW = (gridW - 18.f) / 4.f;
                const float gridY = cardsTitleBand(f);
                for (int idx = 0; idx < int(f.cards.size()); ++idx) {
                    const int col = idx % 4, line = idx / 4;
                    const float cx = 12.f + col * (cardW + 6.f);
                    const float cy = gridY + line * (64.f + 6.f);
                    if (localX >= cx && localX < cx + cardW && localY >= cy && localY < cy + 64.f)
                        return {Part::CardItem, i, idx};
                }
                return {};
            }
            if (x > railW + w - 36)
                return f.changed && f.reset >= 0 ? Hit{Part::Reset, i} : Hit{};
            if (f.kind == "slider" && py < row.y + row.baseHeight && x >= trackX() - 6 &&
                x <= trackX() + trackWidth() + 6)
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
                wheel(delta, pointOverMenu(e.sx, e.sy));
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
                endEdit(true);
            if (field)
                activate(at.id);
            editing = at.part == Part::Search || field;
            if (dropdown < 0)
                gestureRevision = model.revision;
            if (at.part == Part::Slider) {
                const auto &f = model.rows[at.id];
                const float frac = f.labels.size() > 1 ? float(f.value) / float(f.labels.size() - 1) : 0.f;
                const float knobX = trackX() + 8.f + (trackWidth() - 16.f) * frac;
                if (f.reset >= 0 && at.id == lastSliderClickRow && elapsed(lastSliderClickAt) <= 350.f &&
                    fabsf(e.sx - knobX) <= 14.f && fabsf(e.sx - lastSliderClickX) <= 14.f) {
                    if (gestureRevision == model.revision)
                        commit(at.id, -1);
                    lastSliderClickRow = -1;
                    dragging = -1;
                    down = {};
                    return;
                }
                if (fabsf(e.sx - knobX) <= 14.f) {
                    lastSliderClickRow = at.id;
                    lastSliderClickAt = micros();
                    lastSliderClickX = e.sx;
                } else {
                    lastSliderClickRow = -1;
                }
                dragging = at.id;
                draft = sliderAt(dragging, e.sx);
            } else {
                lastSliderClickRow = -1;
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
        case Part::Dismiss: {
            if (dropdown >= 0 && dropdown < int(rows.size())) {
                const float hy = rows[dropdown].y + searchHeight - scroll.current;
                if (e.sx >= railW + 8 && e.sx < railW + w - 36 && e.sy >= hy && e.sy < hy + choiceHeaderHeight &&
                    rows[dropdown].root)
                    rows[dropdown].flash.restart(look.reduce);
            }
            dismissMenu();
            break;
        }
        case Part::Option: {
            const int slot = at.id - firstOption;
            if (slot >= 0 && slot < menuCount)
                choices[slot].flash.restart(look.reduce);
            if (gestureRevision == model.revision)
                commit(dropdown, at.id);
            dismissMenu();
            break;
        }
        case Part::ClearSearch:
            clearSearch();
            break;
        case Part::Outside:
            close(true);
            break;
        case Part::Close:
            closeBtn.flash.restart(look.reduce);
            close(false);
            break;
        case Part::Collapse:
            collapseBtn.flash.restart(look.reduce);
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
        case Part::CardItem: {
            if (at.id < 0 || at.id >= int(model.rows.size()) || at.sub < 0)
                break;
            const auto &f = model.rows[at.id];
            if (at.sub >= int(f.cards.size()) || at.sub == f.value)
                break;
            if (gestureRevision != model.revision)
                break;
            if (at.id < int(rows.size()) && at.sub < int(rows[at.id].cards.size()))
                rows[at.id].cards[at.sub].flash.restart(look.reduce);
            commit(at.id, at.sub);
            break;
        }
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
                firstOption = clamp(firstOption, max(0, highlighted - menuCount + 1),
                                    min(highlighted, max(0, int(f.labels.size()) - menuCount)));
            }
            return;
        }
        if (e.pressed && !search->composing()) {
            if (sym == XKB_KEY_Escape) {
                if (dragging >= 0) {
                    dragging = -1;
                    down = {};
                } else if (!search->value().empty()) {
                    clearSearch();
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
        if (row.root && f.kind == "cards" && row.cards.size() != f.cards.size()) {
            if (row.root->parent())
                row.root->parent()->removeChild(row.root);
            row.root = nullptr;
            row.card = nullptr;
            row.cardsGrid = nullptr;
            row.cardsTitle = nullptr;
            row.cardsSubtitle = nullptr;
            row.cards.clear();
        }
        if (!row.root)
            mountRow(r, row, f);
        row.root->setVisible(true);
        if (f.kind == "wallpaperPreview" && row.preview) {
            row.reveal.target(1);
            bool moving = row.reveal.advance(slow, look.reduce);
            const float alpha = row.reveal.current * progress;
            row.root->setOpacity(alpha);
            const float width = w - 44.f;
            place(*row.root, 8.f - (1.f - alpha) * 8.f, row.y, w - 16.f, row.height);
            place(*row.card, 0, 0, width, row.height);
            row.card->setFill(look.face);
            row.card->setOpacity(1.f);

            auto &p = *row.preview;
            const auto &wp = f.wallpaperPreview;
            row.title->setText(f.title);
            row.title->setColor(inactive);
            alignText(r, *row.title, 12.f, 15.f);

            const float canvasX = 12.f, canvasY = 30.f;
            const float canvasW = max(40.f, width - 24.f), canvasH = max(40.f, row.height - 80.f);
            p.canvas->setFill(sectionColor);
            place(*p.canvas, canvasX, canvasY, canvasW, canvasH);

            if (p.loadedPath != wp.imagePath) {
                p.loadedPath = wp.imagePath;
                p.geomInit = false;
                if (wp.imagePath.empty())
                    p.image->clear(r);
                else
                    p.image->setSourceFile(r, wp.imagePath, {.targetSize = 512});
            }
            if (p.lastMode != wp.mode) {
                p.lastMode = wp.mode;
                p.geomInit = false;
            }

            const Color floor = rgba(wp.floorColor[0], wp.floorColor[1], wp.floorColor[2], 1.f);
            const float pad = 6.f;
            const float innerX = pad, innerY = pad;
            const float innerW = max(20.f, canvasW - pad * 2.f), innerH = max(20.f, canvasH - pad * 2.f);
            const int scrW = max(1, int(lround(wp.screenWidth)));
            const int scrH = max(1, int(lround(wp.screenHeight)));
            const float rectAspect = max(0.1f, wp.screenWidth / max(1.f, wp.screenHeight));
            const string screenRatio = formatAspectRatio(scrW, scrH);

            struct Rect {
                float x, y, w, h;
            };
            auto fitRect = [](float aspect, Rect box) -> Rect {
                const float boxAspect = box.w / max(1.f, box.h);
                float rw = box.w, rh = box.h;
                if (aspect > boxAspect)
                    rh = rw / max(0.05f, aspect);
                else
                    rw = rh * aspect;
                return {box.x + (box.w - rw) * 0.5f, box.y + (box.h - rh) * 0.5f, rw, rh};
            };
            const Rect inner{innerX, innerY, innerW, innerH};

            auto hideMasks = [&] {
                for (auto *m : p.cropMasks)
                    m->setVisible(false);
                for (auto *m : p.deadMasks)
                    m->setVisible(false);
                p.travelFrame->setVisible(false);
            };

            string badgeText;
            string infoSrcText, infoScreenText = "屏幕 " + screenRatio;
            string infoViewText, infoRegionText;
            if (wp.imagePath.empty() || !p.image->hasImage()) {
                p.image->setVisible(false);
                hideMasks();
                const Rect screen = fitRect(rectAspect, inner);
                p.floorPlate->setVisible(true);
                p.floorPlate->setFill(floor);
                place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                p.viewFrame->setVisible(true);
                p.viewFrame->setBorder(withAlpha(look.muted, 0.45f), 1.5f);
                place(*p.viewFrame, screen.x, screen.y, screen.w, screen.h);
                p.emptyLabel->setVisible(true);
                if (wp.imagePath.empty()) {
                    p.emptyLabel->setText("未设置壁纸");
                    infoSrcText = "原图  未选择";
                    infoViewText = "显示  主题纯色底";
                } else if (p.image->loadState() == ImageLoadState::Loading) {
                    p.emptyLabel->setText("加载预览…");
                    infoSrcText = "原图  读取中…";
                    infoViewText = "显示  计算中…";
                } else {
                    p.emptyLabel->setText("壁纸不可用");
                    infoSrcText = "原图  无法读取";
                    infoViewText = "显示  主题纯色底";
                }
                p.emptyLabel->setColor(look.muted);
                alignText(r, *p.emptyLabel, canvasW * 0.5f, canvasH * 0.5f, true);
                p.geomInit = false;
            } else {
                p.emptyLabel->setVisible(false);
                p.image->setVisible(true);
                const int srcWi = p.image->sourceWidth() > 0 ? p.image->sourceWidth() : 16;
                const int srcHi = p.image->sourceHeight() > 0 ? p.image->sourceHeight() : 10;
                const float srcW = float(srcWi), srcH = float(srcHi);
                const float texAspect = max(0.05f, srcW / max(1.f, srcH));
                infoSrcText = "原图  " + to_string(srcWi) + "×" + to_string(srcHi) + " (" +
                              formatAspectRatio(srcWi, srcHi) + ")";
                const int pMode = wp.reducedMotion ? 0 : (wp.parallax == "off" ? 0 : (wp.parallax == "force" ? 2 : 1));
                const bool forceX = pMode == 2 && wp.parallaxHorizontal;
                const bool forceY = pMode == 2 && wp.parallaxVertical;
                const bool pEnabled = pMode == 1 || forceX || forceY;
                const float minZoomX = pEnabled ? max(1.f, wp.minZoomX) : 1.f;
                const float minZoomY = pEnabled ? max(1.f, wp.minZoomY) : 1.f;
                const float progX = clamp(wp.progressX, 0.f, 1.f);
                const float progY = clamp(wp.progressY, 0.f, 1.f);

                auto applyViewport = [&](Rect imgRect, Rect targetView, bool showMasks, bool showTravel, Rect travel,
                                         bool deadVert, bool deadHoriz) {
                    if (!p.geomInit) {
                        p.viewX.jump(targetView.x);
                        p.viewY.jump(targetView.y);
                        p.viewW.jump(targetView.w);
                        p.viewH.jump(targetView.h);
                        p.geomInit = true;
                    } else {
                        p.viewX.target(targetView.x);
                        p.viewY.target(targetView.y);
                        p.viewW.target(targetView.w);
                        p.viewH.target(targetView.h);
                    }
                    moving |= p.viewX.advance(fast, look.reduce);
                    moving |= p.viewY.advance(fast, look.reduce);
                    moving |= p.viewW.advance(fast, look.reduce);
                    moving |= p.viewH.advance(fast, look.reduce);

                    const float vx = p.viewX.current, vy = p.viewY.current;
                    const float vw = max(2.f, p.viewW.current), vh = max(2.f, p.viewH.current);
                    p.viewFrame->setVisible(true);
                    p.viewFrame->setBorder(look.accent, 2.f);
                    place(*p.viewFrame, vx, vy, vw, vh);

                    if (showMasks) {
                        const float ix0 = imgRect.x, iy0 = imgRect.y;
                        const float ix1 = imgRect.x + imgRect.w, iy1 = imgRect.y + imgRect.h;
                        const float topH = max(0.f, min(iy1, vy) - iy0);
                        const float botY = max(iy0, vy + vh);
                        const float botH = max(0.f, iy1 - botY);
                        const float midY0 = max(iy0, vy);
                        const float midY1 = min(iy1, vy + vh);
                        const float midH = max(0.f, midY1 - midY0);
                        const float leftW = max(0.f, min(ix1, vx) - ix0);
                        const float rightX = max(ix0, vx + vw);
                        const float rightW = max(0.f, ix1 - rightX);
                        p.cropMasks[0]->setVisible(topH > 0.5f);
                        place(*p.cropMasks[0], ix0, iy0, imgRect.w, topH);
                        p.cropMasks[1]->setVisible(botH > 0.5f);
                        place(*p.cropMasks[1], ix0, botY, imgRect.w, botH);
                        p.cropMasks[2]->setVisible(leftW > 0.5f && midH > 0.5f);
                        place(*p.cropMasks[2], ix0, midY0, leftW, midH);
                        p.cropMasks[3]->setVisible(rightW > 0.5f && midH > 0.5f);
                        place(*p.cropMasks[3], rightX, midY0, rightW, midH);
                    } else {
                        for (auto *m : p.cropMasks)
                            m->setVisible(false);
                    }

                    if (showMasks && deadVert && !deadHoriz) {
                        const float dTop = max(0.f, min(imgRect.y + imgRect.h, travel.y) - imgRect.y);
                        const float dBotY = max(imgRect.y, travel.y + travel.h);
                        const float dBot = max(0.f, (imgRect.y + imgRect.h) - dBotY);
                        p.deadMasks[0]->setVisible(dTop > 0.5f);
                        place(*p.deadMasks[0], imgRect.x, imgRect.y, imgRect.w, dTop);
                        p.deadMasks[1]->setVisible(dBot > 0.5f);
                        place(*p.deadMasks[1], imgRect.x, dBotY, imgRect.w, dBot);
                    } else if (showMasks && deadHoriz && !deadVert) {
                        const float dLeft = max(0.f, min(imgRect.x + imgRect.w, travel.x) - imgRect.x);
                        const float dRightX = max(imgRect.x, travel.x + travel.w);
                        const float dRight = max(0.f, (imgRect.x + imgRect.w) - dRightX);
                        p.deadMasks[0]->setVisible(dLeft > 0.5f);
                        place(*p.deadMasks[0], imgRect.x, imgRect.y, dLeft, imgRect.h);
                        p.deadMasks[1]->setVisible(dRight > 0.5f);
                        place(*p.deadMasks[1], dRightX, imgRect.y, dRight, imgRect.h);
                    } else {
                        p.deadMasks[0]->setVisible(false);
                        p.deadMasks[1]->setVisible(false);
                    }

                    p.travelFrame->setVisible(showTravel);
                    if (showTravel)
                        place(*p.travelFrame, travel.x, travel.y, travel.w, travel.h);
                };

                if (wp.mode == "crop") {
                    const Rect imgRect = fitRect(texAspect, inner);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floor);
                    place(*p.floorPlate, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);

                    const float baseScaleX = texAspect > rectAspect ? rectAspect / texAspect : 1.f;
                    const float baseScaleY = texAspect > rectAspect ? 1.f : texAspect / rectAspect;
                    const bool natOverflowX = baseScaleX < 0.992f;
                    const bool natOverflowY = baseScaleY < 0.992f;
                    const bool strongOverflowY = baseScaleY < 0.84f;
                    bool activeX = false, activeY = false;
                    float zoom = 1.f;
                    if (pMode == 1) {
                        if (strongOverflowY) {
                            activeY = true;
                            zoom = 1.f;
                        } else if (natOverflowX) {
                            activeX = true;
                            zoom = 1.f;
                        } else {
                            activeX = minZoomX > 1.001f;
                            zoom = activeX ? minZoomX : 1.f;
                        }
                    } else if (pMode == 2) {
                        activeX = forceX && (natOverflowX || minZoomX > 1.001f);
                        activeY = forceY && (natOverflowY || minZoomY > 1.001f);
                        const float zoomX =
                            (forceX && minZoomX > 1.001f) ? max(1.f, baseScaleX * minZoomX) : 1.f;
                        const float zoomY =
                            (forceY && minZoomY > 1.001f) ? max(1.f, baseScaleY * minZoomY) : 1.f;
                        zoom = max(zoomX, zoomY);
                    }
                    const float scaleX = baseScaleX / zoom;
                    const float scaleY = baseScaleY / zoom;
                    const float slackX = max(0.f, 1.f - scaleX);
                    const float slackY = max(0.f, 1.f - scaleY);
                    const float px = activeX ? progX : 0.5f;
                    const float py = activeY ? progY : 0.5f;
                    const float u0 = px * slackX, v0 = py * slackY;
                    const Rect targetView{imgRect.x + u0 * imgRect.w, imgRect.y + v0 * imgRect.h,
                                          scaleX * imgRect.w, scaleY * imgRect.h};
                    const Rect travel{activeX ? imgRect.x : targetView.x, activeY ? imgRect.y : targetView.y,
                                      activeX ? imgRect.w : targetView.w, activeY ? imgRect.h : targetView.h};
                    const bool hasTravelX = activeX && slackX > 0.008f;
                    const bool hasTravelY = activeY && slackY > 0.008f;
                    const bool showTravel = hasTravelX || hasTravelY;
                    const bool deadVert = !activeY && slackY > 0.008f;
                    const bool deadHoriz = !activeX && slackX > 0.008f;
                    applyViewport(imgRect, targetView, true, showTravel, travel, deadVert, deadHoriz);

                    const int visW = max(1, int(lround(srcW * scaleX)));
                    const int visH = max(1, int(lround(srcH * scaleY)));
                    const int areaPct = clamp(int(lround(scaleX * scaleY * 100.f)), 1, 100);
                    infoViewText = "显示  " + to_string(visW) + "×" + to_string(visH) + " · " + to_string(areaPct) + "%";
                    const bool cropX = slackX > 0.008f, cropY = slackY > 0.008f;
                    if (!cropX && !cropY) {
                        infoRegionText = "完整显示";
                    } else if (cropX && !cropY) {
                        const int p0 = clamp(int(lround(u0 * 100.f)), 0, 100);
                        const int p1 = clamp(int(lround((u0 + scaleX) * 100.f)), 0, 100);
                        infoRegionText = "横向 " + to_string(p0) + "%–" + to_string(p1) + "%";
                    } else if (cropY && !cropX) {
                        const int p0 = clamp(int(lround(v0 * 100.f)), 0, 100);
                        const int p1 = clamp(int(lround((v0 + scaleY) * 100.f)), 0, 100);
                        infoRegionText = "纵向 " + to_string(p0) + "%–" + to_string(p1) + "%";
                    } else if (zoom > 1.005f) {
                        infoRegionText = "留边 +" + to_string(max(1, int(lround((zoom - 1.f) * 100.f)))) + "%";
                    } else {
                        infoRegionText = "双向裁剪";
                    }

                    if (hasTravelX && hasTravelY)
                        badgeText = "横纵视差";
                    else if (hasTravelX) {
                        const int denom = wp.parallaxMode == "adaptive" ? wp.colCount : wp.parallaxSpan;
                        badgeText = "横向视差 " + to_string(wp.colIndex) + "/" + to_string(max(1, denom));
                    } else if (hasTravelY) {
                        const int denom = wp.parallaxMode == "adaptive" ? wp.wsCount : wp.parallaxSpan;
                        badgeText = "纵向视差 " + to_string(wp.wsIndex) + "/" + to_string(max(1, denom));
                    } else if (cropX || cropY) {
                        badgeText = "裁剪 · 居中";
                    } else {
                        badgeText = "无裁剪";
                    }
                } else if (wp.mode == "stretch") {
                    const Rect imgRect = fitRect(rectAspect, inner);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floor);
                    place(*p.floorPlate, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);

                    const bool activeX = (pMode == 1 || forceX) && minZoomX > 1.001f;
                    const bool activeY = forceY && minZoomY > 1.001f;
                    const float scaleX = activeX ? 1.f / minZoomX : 1.f;
                    const float scaleY = activeY ? 1.f / minZoomY : 1.f;
                    const float slackX = max(0.f, 1.f - scaleX);
                    const float slackY = max(0.f, 1.f - scaleY);
                    const Rect targetView{imgRect.x + (activeX ? progX : 0.5f) * slackX * imgRect.w,
                                          imgRect.y + (activeY ? progY : 0.5f) * slackY * imgRect.h,
                                          scaleX * imgRect.w, scaleY * imgRect.h};
                    const Rect travel{activeX ? imgRect.x : targetView.x, activeY ? imgRect.y : targetView.y,
                                      activeX ? imgRect.w : targetView.w, activeY ? imgRect.h : targetView.h};
                    applyViewport(imgRect, targetView, activeX || activeY, activeX || activeY, travel, false, false);
                    const int visW = max(1, int(lround(srcW * scaleX)));
                    const int visH = max(1, int(lround(srcH * scaleY)));
                    const int areaPct = clamp(int(lround(scaleX * scaleY * 100.f)), 1, 100);
                    infoViewText = "显示  " + to_string(visW) + "×" + to_string(visH) + " · " + to_string(areaPct) + "%";
                    const float extra = max(activeX ? minZoomX : 1.f, activeY ? minZoomY : 1.f);
                    infoRegionText = extra > 1.005f ? "留边 +" + to_string(max(1, int(lround((extra - 1.f) * 100.f)))) + "%"
                                                    : "拉伸全屏";
                    badgeText = (activeX || activeY) ? "拉伸 · 视差" : "拉伸 · 无裁剪";
                } else if (wp.mode == "fit") {
                    const Rect screen = fitRect(rectAspect, inner);
                    const Rect imgRect = fitRect(texAspect, screen);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floor);
                    place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    applyViewport(screen, screen, false, false, screen, false, false);
                    infoViewText = "显示  " + to_string(srcWi) + "×" + to_string(srcHi) + " · 100%";
                    infoRegionText = texAspect > rectAspect + 0.01f   ? "上下留底色"
                                     : texAspect < rectAspect - 0.01f ? "左右留底色"
                                                                      : "贴合屏幕";
                    badgeText = "完整显示 · 无裁剪";
                } else if (wp.mode == "center") {
                    const float unionW = max(srcW, wp.screenWidth);
                    const float unionH = max(srcH, wp.screenHeight);
                    const Rect unionRect = fitRect(unionW / max(1.f, unionH), inner);
                    const float k = unionRect.w / max(1.f, unionW);
                    const bool natOverflowX = srcW > wp.screenWidth + 1.f;
                    const bool natOverflowY = srcH > wp.screenHeight + 1.f;
                    bool activeX = false, activeY = false;
                    if (pMode == 1) {
                        if (natOverflowX || natOverflowY) {
                            activeX = natOverflowX;
                            activeY = natOverflowY;
                        }
                    } else if (pMode == 2) {
                        activeX = forceX && natOverflowX;
                        activeY = forceY && natOverflowY;
                    }
                    const Rect imgRect{unionRect.x + (unionW - srcW) * 0.5f * k,
                                       unionRect.y + (unionH - srcH) * 0.5f * k, srcW * k, srcH * k};
                    const float offX = natOverflowX ? (activeX ? progX : 0.5f) * (srcW - wp.screenWidth)
                                                    : (srcW - wp.screenWidth) * 0.5f;
                    const float offY = natOverflowY ? (activeY ? progY : 0.5f) * (srcH - wp.screenHeight)
                                                    : (srcH - wp.screenHeight) * 0.5f;
                    const Rect screen{imgRect.x + offX * k, imgRect.y + offY * k, wp.screenWidth * k,
                                      wp.screenHeight * k};
                    const Rect travel{activeX ? imgRect.x : screen.x, activeY ? imgRect.y : screen.y,
                                      activeX ? imgRect.w : screen.w, activeY ? imgRect.h : screen.h};
                    const bool hasTravelX = activeX && natOverflowX;
                    const bool hasTravelY = activeY && natOverflowY;
                    const bool cropped = natOverflowX || natOverflowY;
                    const bool deadVert = !activeY && natOverflowY;
                    const bool deadHoriz = !activeX && natOverflowX;
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floor);
                    place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    applyViewport(imgRect, screen, cropped, hasTravelX || hasTravelY, travel, deadVert, deadHoriz);
                    const int visW = min(srcWi, scrW), visH = min(srcHi, scrH);
                    const int areaPct =
                        clamp(int(lround(float(visW) * float(visH) / max(1.f, srcW * srcH) * 100.f)), 1, 100);
                    infoViewText = "显示  " + to_string(visW) + "×" + to_string(visH) + " · " + to_string(areaPct) + "%";
                    if (hasTravelX && hasTravelY) {
                        infoRegionText = "双向自然视差";
                        badgeText = "横纵视差";
                    } else if (hasTravelX) {
                        const int p0 = clamp(int(lround(offX / srcW * 100.f)), 0, 100);
                        const int p1 = clamp(int(lround((offX + wp.screenWidth) / srcW * 100.f)), 0, 100);
                        const int denom = wp.parallaxMode == "adaptive" ? wp.colCount : wp.parallaxSpan;
                        infoRegionText = "横向 " + to_string(p0) + "%–" + to_string(p1) + "%";
                        badgeText = "横向视差 " + to_string(wp.colIndex) + "/" + to_string(max(1, denom));
                    } else if (hasTravelY) {
                        const int p0 = clamp(int(lround(offY / srcH * 100.f)), 0, 100);
                        const int p1 = clamp(int(lround((offY + wp.screenHeight) / srcH * 100.f)), 0, 100);
                        const int denom = wp.parallaxMode == "adaptive" ? wp.wsCount : wp.parallaxSpan;
                        infoRegionText = "纵向 " + to_string(p0) + "%–" + to_string(p1) + "%";
                        badgeText = "纵向视差 " + to_string(wp.wsIndex) + "/" + to_string(max(1, denom));
                    } else {
                        infoRegionText = cropped ? "居中裁剪" : "居中留边";
                        badgeText = cropped ? "居中 · 有裁剪" : "居中 · 无裁剪";
                    }
                } else {
                    const Rect screen = fitRect(rectAspect, inner);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floor);
                    place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                    p.image->setFit(ImageFit::Cover);
                    place(*p.image, screen.x, screen.y, screen.w, screen.h);
                    applyViewport(screen, screen, false, false, screen, false, false);
                    infoViewText = "显示  " + to_string(scrW) + "×" + to_string(scrH) + " · 平铺";
                    infoRegionText = "无缝平铺";
                    badgeText = "平铺 · 无裁剪";
                }
            }

            p.badge->setText(badgeText);
            p.badge->setColor(look.muted);
            p.badge->measure(r);
            p.badge->setPosition(round(width - 12.f - p.badge->width()), round(15.f - p.badge->height() * 0.5f));

            const Color infoPrimary = lerpColor(look.muted, look.ink, 0.55f);
            const float infoY1 = canvasY + canvasH + 15.f;
            const float infoY2 = infoY1 + 19.f;
            p.infoSrc->setText(infoSrcText);
            p.infoSrc->setColor(infoPrimary);
            alignText(r, *p.infoSrc, 12.f, infoY1);
            p.infoScreen->setText(infoScreenText);
            p.infoScreen->setColor(look.muted);
            p.infoScreen->measure(r);
            p.infoScreen->setPosition(round(width - 12.f - p.infoScreen->width()),
                                      round(infoY1 - p.infoScreen->height() * 0.5f));

            p.infoView->setText(infoViewText);
            p.infoView->setColor(infoPrimary);
            alignText(r, *p.infoView, 12.f, infoY2);
            p.infoRegion->setText(infoRegionText);
            p.infoRegion->setColor(look.muted);
            p.infoRegion->measure(r);
            p.infoRegion->setPosition(round(width - 12.f - p.infoRegion->width()),
                                      round(infoY2 - p.infoRegion->height() * 0.5f));
            return moving;
        }
        if (f.kind == "cards") {
            row.reveal.target(1);
            bool moving = row.reveal.advance(slow, look.reduce);
            const float alpha = row.reveal.current * progress;
            row.root->setOpacity(alpha);
            const float width = w - 44.f;
            place(*row.root, 8.f - (1.f - alpha) * 8.f, row.y, w - 16.f, row.height);
            place(*row.card, 0, 0, width, row.height);
            row.card->setFill(look.face);
            row.card->setOpacity(1.f);
            row.cardsTitle->setText(f.title);
            row.cardsTitle->setColor(look.muted);
            row.cardsTitle->measure(r);
            row.cardsTitle->setPosition(12.f, 10.f);
            const bool hasSubtitle = !f.cardsBlockedNote.empty();
            row.cardsSubtitle->setVisible(hasSubtitle);
            if (hasSubtitle) {
                row.cardsSubtitle->setText(f.cardsBlockedNote);
                row.cardsSubtitle->setColor(withAlpha(look.muted, .85f));
                row.cardsSubtitle->measure(r);
                row.cardsSubtitle->setPosition(12.f, 10.f + row.cardsTitle->height() + 2.f);
            }
            row.cardsDim.target(f.cardsActive ? 1.f : .55f);
            moving |= row.cardsDim.advance(fast, look.reduce);
            row.cardsGrid->setOpacity(row.cardsDim.current);
            place(*row.cardsGrid, 0, 0, width, row.height);
            const float gridW = width - 24.f;
            const float cardW = max(1.f, (gridW - 18.f) / 4.f);
            const float gridY = cardsTitleBand(f);
            const float spinAngle = look.reduce ? 0.f
                                                : fmod(float(micros() % 960000) / 960000.f, 1.f) * 2.f *
                                                      std::numbers::pi_v<float>;
            for (size_t k = 0; k < row.cards.size() && k < f.cards.size(); ++k) {
                auto &node = row.cards[k];
                const auto &card = f.cards[k];
                const int col = int(k % 4), line = int(k / 4);
                const float cx = 12.f + col * (cardW + 6.f);
                const float cy = gridY + line * (64.f + 6.f);
                place(*node.root, cx, cy, cardW, 64.f);
                const bool hovered = hover.id == i && hover.part == Part::CardItem && hover.sub == int(k);
                node.hover.target(hovered ? 1.f : 0.f);
                node.border.target(int(f.value) == int(k) ? 1.5f : 0.f);
                node.busyDim.target(card.busy ? .55f : 1.f);
                moving |= node.hover.advance(fast, look.reduce);
                moving |= node.border.advance(fast, look.reduce);
                moving |= node.busyDim.advance(fast, look.reduce);
                node.root->setOpacity(node.busyDim.current);
                node.surface->setFill(lerpColor(look.face, look.hoverFill, node.hover.current));
                node.surface->setBorder(look.accent, node.border.current);
                place(*node.surface, 0, 0, cardW, 64.f);
                const Color stripBase = card.hasPalette
                                            ? rgba(card.surface[0], card.surface[1], card.surface[2],
                                                   card.surface[3])
                                            : sectionColor;
                node.strip->setFill(stripBase);
                place(*node.strip, 5.f, 5.f, max(1.f, cardW - 10.f), 30.f);
                const int count = card.swatches.empty() ? (f.key == "themeScheme" ? 4 : 5)
                                                        : int(card.swatches.size());
                const float swatchW = max(1.f, (cardW - 10.f) / max(1, count));
                for (int j = 0; j < 5; ++j) {
                    auto *swatch = node.swatches[j];
                    const bool show = j < count;
                    swatch->setVisible(show);
                    if (!show)
                        continue;
                    Color fill = off;
                    if (card.hasPalette && j < int(card.swatches.size())) {
                        const auto &entry = card.swatches[j];
                        fill = rgba(entry[0], entry[1], entry[2], entry[3]);
                    }
                    swatch->setFill(fill);
                    place(*swatch, j * swatchW, 0, swatchW, 30.f);
                }
                node.busyBox->setVisible(card.busy);
                if (card.busy) {
                    node.busyBox->setFill(look.accent);
                    node.busyBox->setRadius(0);
                    place(*node.busyBox, (cardW - 10.f) / 2.f - 6.f, 9.f, 12.f, 12.f);
                    node.busyBox->setTransformOrigin(6.f, 6.f);
                    node.busyBox->setRotation(spinAngle);
                    if (!look.reduce)
                        moving = true;
                }
                node.name->setText(card.label);
                node.name->setColor(int(f.value) == int(k) ? look.accent : look.ink);
                node.name->setMaxWidth(max(1.f, cardW - 6.f));
                alignText(r, *node.name, cardW / 2.f, 64.f - 10.f, true);
                moving |= node.flash.draw(0, 0, cardW, 64.f);
            }
            return moving;
        }
        const bool isChoice = f.kind == "choice";
        const float cardRadius = isChoice ? 5.f : 6.f;
        const float width = w - 44;
        const float cardH = isChoice ? row.baseHeight : row.height;
        const float resetH = isChoice ? row.baseHeight : row.height;
        const bool hovering = hover.id == i && (hover.part == Part::Slider || hover.part == Part::Card);
        row.hover.target(hovering || dropdown == i);
        row.pressed.target(down.id == i && (down.part == Part::Card || down.part == Part::Slider));
        row.revert.target(f.enabled && f.changed && f.reset >= 0);
        row.emphasis.target(hover == Hit{Part::Reset, i});
        row.resetPressed.target(down == Hit{Part::Reset, i});
        row.reveal.target(1);
        const float targetBorder = (isChoice && dropdown == i) ? 2.f : (selected == i ? 1.5f : 0.f);
        row.cardBorder.target(targetBorder);
        const int value = dragging == i ? draft : f.value;
        row.position.target(value);

        bool moving = row.hover.advance(fast, look.reduce);
        moving |= row.revert.advance(fast, look.reduce);
        moving |= row.emphasis.advance(fast, look.reduce);
        moving |= row.resetPressed.advance(fast, look.reduce);
        moving |= row.pressed.advance(fast, look.reduce);
        moving |= row.reveal.advance(slow, look.reduce);
        moving |= row.cardBorder.advance(fast, look.reduce);
        moving |= row.position.advance(fast, look.reduce || dragging == i);

        const float alpha = row.reveal.current * progress;
        row.root->setOpacity(alpha);
        row.card->setOpacity(f.enabled ? 1.f : .3f);
        place(*row.root, 8.f - (1.f - alpha) * 8.f, row.y, w - 16, row.height);
        place(*row.card, 0, 0, width, cardH);
        const Color baseFill = isChoice ? fieldColor : look.face;
        row.card->setFill(lerpColor(baseFill, look.hoverFill, row.hover.current));
        row.card->setBorder(look.accent, row.cardBorder.current);

        // Pseudo-crescent restore-default strip: straight left edge tucked
        // behind the rounded card right edge, rounded right edge.
        const float resetW = 28.f + cardRadius;
        const bool resetVisible = row.revert.current > 0.001f;
        row.reset->setVisible(resetVisible);
        if (resetVisible) {
            row.reset->setFill(lerpColor(resetColor, resetHover, row.emphasis.current));
            place(*row.reset, width - resetW + row.revert.current * 28.f, 0, resetW, resetH);
            row.reset->setTransformOrigin(cardRadius + 14.f, resetH * .5f);
            row.reset->setScale(1.f - .015f * row.resetPressed.current);
            row.undo->setPosition(cardRadius + 7.f, round((resetH - 14.f) * .5f));
            row.undo->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.accent, row.emphasis.current)));
            moving |= row.resetFlash.draw(0, 0, resetW, resetH);
        }

        // Inline footer hint inside the card bottom (kept at full opacity on
        // row.root so disabled reasons stay readable).
        const bool hasNote = !f.note.empty();
        const bool showWarn = !f.enabled && hasNote;
        row.note->setVisible(hasNote);
        row.warning->setVisible(showWarn);
        if (hasNote) {
            const float footerCenterY = row.height - 18.f;
            row.note->setText(f.note);
            if (showWarn) {
                row.note->setMaxWidth(max(1.f, width - 36.f));
                alignText(r, *row.warning, 12.f, footerCenterY);
                alignText(r, *row.note, 24.f, footerCenterY);
            } else {
                row.note->setMaxWidth(max(1.f, width - 24.f));
                alignText(r, *row.note, 12.f, footerCenterY);
            }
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
            row.control->setBorder(writing == i ? look.accent : look.hoverWash, writing == i ? 2.f : 1.f);
            place(*row.field, 0, 0, width - 36, 38);
            row.field->setPlaceholder(f.labels[0]);
            if (writing != i && row.field->value() != f.text)
                row.field->setValue(f.text);
            row.field->layout(r);
            moving |= row.caret->draw(r, *row.field, look.ink);
        } else if (row.tick.track) {
            const float length = trackWidth();
            const float frac = unit(row.position.current / max(1, int(f.labels.size()) - 1));
            place(*row.control, width - 24 - length, 11, length, 30);
            row.control->setTransformOrigin(length / 2, 15);
            const float center = 8 + (length - 16) * frac;
            place(*row.tick.fill, 0, 0, center, 30);
            row.knobScale.target(dragging == i ? .985f : 1.f);
            moving |= row.knobScale.advance(fast, look.reduce);
            place(*row.knob, round(center) - 5, 0, 10, 30);
            row.knob->setTransformOrigin(5, 15);
            row.knob->setScale(row.knobScale.current);
            const float markerX = 8 + (length - 16) * f.reset / max(1, int(f.labels.size()) - 1);
            const bool same = value == f.reset;
            row.markerH.target(same ? 20.f : 6.f);
            moving |= row.markerH.advance(fast, look.reduce);
            const float mh = row.markerH.current;
            row.marker->setVisible(f.reset >= 0);
            row.marker->setFill((!same && look.light)
                                    ? withAlpha(look.ink, .42f)
                                    : withAlpha(readableTextColorForBackground(look.accent), .88f));
            row.marker->setRadius(min(2.f, mh * .5f));
            place(*row.marker, markerX - 2, (30.f - mh) * .5f, 4, mh);
            moving |= row.tick.draw(row.flash, look, look.reduce);
        } else if (row.control) {
            place(*row.control, width - 68, 12, ui_controls::kSwitchTrackW, ui_controls::kSwitchTrackH);
            row.control->setTransformOrigin(ui_controls::kSwitchTrackW * 0.5f, ui_controls::kSwitchTrackH * 0.5f);
            row.control->setScale(1 - .015f * row.pressed.current);
            row.control->setFill(lerpColor(off, look.accent, row.position.current));
            row.control->setBorder(withAlpha(look.accent, max(row.hover.current, row.position.current)), 1.5f);
            if (row.knob) {
                row.knob->setFill(lerpColor(look.muted, look.onPrimary, row.position.current));
                place(*row.knob, ui_controls::switchKnobX(0.f, row.position.current), 3.f,
                      ui_controls::kSwitchKnobSz, ui_controls::kSwitchKnobSz);
            }
            moving |= row.flash.draw(width - 68, 12, ui_controls::kSwitchTrackW, ui_controls::kSwitchTrackH);
        } else {
            const bool openHere = isChoice && dropdown == i;
            if (row.arrow) {
                row.arrow->setVisible(!openHere);
                row.arrow->setPosition(width - 28, 18);
            }
            if (row.arrowUp) {
                row.arrowUp->setVisible(openHere);
                row.arrowUp->setPosition(width - 28, 18);
            }
            moving |= row.flash.draw(0, 0, width, cardH);
        }
        return moving;
    }

    bool drawMenu(Renderer &r) {
        if (!menu->visible() || activeMenuRow < 0 || activeMenuRow >= int(rows.size()))
            return false;
        bool moving = false;
        const auto &row = rows[activeMenuRow];
        const auto &f = model.rows[activeMenuRow];
        const float mw = w - 44;
        const float mh = menuReveal.current * activeMenuTargetHeight;
        const Color hoverTransparent = withAlpha(menuHover, 0.f);
        const Color activeVeil = primaryHoverVeil(look);
        const Color activeHoverFill = blendColor(look.accent, withAlpha(activeVeil, 1.f), activeVeil.a);
        for (int n = 0; n < menuLimit; ++n) {
            auto &choice = choices[n];
            choice.face->setVisible(n < menuCount);
            if (n >= menuCount)
                continue;
            const int k = firstOption + n;
            const bool isCurrent = k == f.value;
            choice.hover.target(dropdown >= 0 && k == highlighted);
            moving |= choice.hover.advance(fast, look.reduce);
            choice.face->setFill(isCurrent ? blendColor(look.accent, activeHoverFill, choice.hover.current)
                                           : lerpColor(hoverTransparent, menuHover, choice.hover.current));
            place(*choice.face, menuPadding, menuPadding + n * menuPitch, max(0.f, mw - menuPadding * 2.f), menuPitch);
            choice.text->setText(f.labels[k]);
            choice.text->setFontWeight(isCurrent ? FontWeight::SemiBold : FontWeight::Normal);
            choice.text->setColor(isCurrent ? readableTextColorForBackground(look.accent) : look.ink);
            choice.text->setMaxWidth(max(1.f, mw - menuPadding * 2.f - 30.f));
            alignText(r, *choice.text, 15, menuPitch * .5f);
            moving |= choice.flash.draw(0, 0, max(0.f, mw - menuPadding * 2.f), menuPitch);
        }
        place(*menu, 8, row.y + choiceHeaderHeight + menuGap, mw, mh);
        menu->setBorder(look.accent, menuReveal.current > 0.05f ? 2.f : 0.f);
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
        // Standalone settings panel sits on the left with no full-screen dim;
        // keep the scrim only when launched as a sheet over the launcher.
        scrim->setVisible(returning && reveal > 0.f);
        if (returning) {
            place(*scrim, 0, 0, screen, h);
            scrim->setOpacity(.48f * reveal);
        }
        place(*rail, -170 * (1 - reveal), 0, railW, h);
        place(*content, lerp(-min(570.f, screen), railW, reveal), 0, w, h);
        place(*header, 0, 0, w, searchHeight);
        place(*search, 0, 6, w - 42, 40);
        search->layout(r);
        moving |= caret.draw(r, *search, look.ink);

        const bool hasQuery = !search->value().empty();
        magnifier->setVisible(!hasQuery);
        magnifier->setPosition(w - 29, 18.5f);
        clearBg->setVisible(hasQuery);
        clearIcon->setVisible(hasQuery);

        place(*clip, 0, searchHeight, w, h - searchHeight);

        if (activeMenuRow >= 0) {
            const bool menuAnim = menuReveal.advance(medium, look.reduce);
            moving |= menuAnim;
            if (menuAnim)
                dirty = true;
            if (dropdown < 0 && !menuAnim && menuReveal.current <= 0.001f) {
                activeMenuRow = -1;
                activeMenuTargetHeight = 0;
                menu->setVisible(false);
                dirty = true;
            }
        }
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
            const float cy = (h - searchHeight) * .5f;
            empty->setText(model.empty);
            alignText(r, *empty, w / 2, cy - 10, true);
            alignText(r, *emptyHint, w / 2, cy + 10, true);
        }
        auto hover = hit(mouseX, mouseY);
        if (hasQuery) {
            clearHover.target(hover.part == Part::ClearSearch);
            clearPressed.target(down.part == Part::ClearSearch);
            moving |= clearHover.advance(fast, look.reduce);
            moving |= clearPressed.advance(fast, look.reduce);
            const float clearScale = 1.f - .015f * clearPressed.current;
            place(*clearBg, w - 32, 14, 24, 24);
            clearBg->setTransformOrigin(12, 12);
            clearBg->setScale(clearScale);
            clearBg->setOpacity(clearHover.current);
            clearIcon->setPosition(w - 26, 20);
            clearIcon->setTransformOrigin(6, 6);
            clearIcon->setScale(clearScale);
            clearIcon->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.ink, clearHover.current)));
        } else {
            clearHover.jump(0);
            clearPressed.jump(0);
        }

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
            alignText(r, *s.title, sectionHeaderTitleX, sectionHeaderH / 2.f);
        }
        if (selected >= 0)
            current = model.rows[selected].group;
        else if (!pinned || !sections[current].height)
            current = nearest;
        for (int i = 0; i < int(sections.size()); ++i) {
            auto &s = sections[i];
            s.shade.target(i == current ? 0 : hover == Hit{Part::Nav, i} ? .3f : .5f);
            s.headerIcon->setForegroundTint(fixedColorSpec(i == current ? look.accent : inactive));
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
        moving |= drawMenu(r);

        // 22px bottom scroll shadow (matching LazerSettingsContent.qml).
        const bool canScrollDown = maximum - scroll.current > 8.f;
        shadowFade.target(canScrollDown ? 1.f : 0.f);
        moving |= shadowFade.advance(fast, look.reduce);
        scrollShadow->setVisible(shadowFade.current > 0.005f);
        if (scrollShadow->visible()) {
            place(*scrollShadow, 0, max(0.f, h - searchHeight - 22.f), w, 22.f);
            scrollShadow->setOpacity(shadowFade.current);
        }
        if (scrollThumb) {
            const bool showThumb = maximum > 0.5f;
            scrollThumb->setVisible(showThumb);
            if (showThumb) {
                const float viewH = max(1.f, h - searchHeight);
                const bool scrolling = fabsf(scroll.to - scroll.current) > 0.5f;
                layoutScrollbarThumb(*scrollThumb, w, viewH, viewH + maximum, scroll.current, maximum, look, scrolling);
            }
        }

        // Top close and bottom collapse rail action buttons (RailActionButton.qml).
        const float btnW = max(0.f, railW - 24.f);
        closeBtn.hover.target(hover.part == Part::Close);
        closeBtn.pressed.target(down.part == Part::Close);
        moving |= closeBtn.hover.advance(fast, look.reduce);
        moving |= closeBtn.pressed.advance(fast, look.reduce);
        const float closeScale = 1.f - .015f * closeBtn.pressed.current;
        place(*closeBtn.surface, 12, 10, btnW, 40);
        closeBtn.surface->setTransformOrigin(btnW * .5f, 20);
        closeBtn.surface->setScale(closeScale);
        closeBtn.surface->setOpacity(closeBtn.hover.current);
        closeIcon->setPosition(round(railW * .5f - 10.f), 20);
        closeIcon->setTransformOrigin(10, 10);
        closeIcon->setScale(closeScale);
        closeIcon->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.ink, closeBtn.hover.current)));
        moving |= closeBtn.flash.draw(12, 10, btnW, 40);

        collapseBtn.hover.target(hover.part == Part::Collapse);
        collapseBtn.pressed.target(down.part == Part::Collapse);
        moving |= collapseBtn.hover.advance(fast, look.reduce);
        moving |= collapseBtn.pressed.advance(fast, look.reduce);
        const float collapseScale = 1.f - .015f * collapseBtn.pressed.current;
        const float collapseY = h - 52.f;
        place(*collapseBtn.surface, 12, collapseY, btnW, 40);
        collapseBtn.surface->setTransformOrigin(btnW * .5f, 20);
        collapseBtn.surface->setScale(collapseScale);
        collapseBtn.surface->setOpacity(collapseBtn.hover.current);
        const Color collapseTint = lerpColor(look.muted, look.ink, collapseBtn.hover.current);
        collapseIcon->setPosition(round(railW * .5f - 10.f), collapseY + 10.f);
        collapseIcon->setTransformOrigin(10, 10);
        collapseIcon->setScale(collapseScale);
        collapseIcon->setForegroundTint(fixedColorSpec(collapseTint));
        collapseIcon->setVisible(expanded);
        expandIcon->setPosition(round(railW * .5f - 10.f), collapseY + 10.f);
        expandIcon->setTransformOrigin(10, 10);
        expandIcon->setScale(collapseScale);
        expandIcon->setForegroundTint(fixedColorSpec(collapseTint));
        expandIcon->setVisible(!expanded);
        moving |= collapseBtn.flash.draw(12, collapseY, btnW, 40);

        const bool hasCurrent = current >= 0 && current < int(sections.size()) && sections[current].height > 0;
        active->setVisible(hasCurrent);
        mark->setVisible(hasCurrent);
        if (hasCurrent) {
            navY.target(current * 50);
            moving |= navY.advance(medium, look.reduce);
            place(*active, 12, 64 + navY.current, btnW, 42);
            trail.target(current, 73 + current * 50, look.reduce);
            moving |= trail.paint(*mark, 4, 24, 4, true, look.light);
        }
        const float spread = unit((railW - 70) / 100);
        for (int i = 0; i < int(sections.size()); ++i) {
            auto &s = sections[i];
            const bool isSelected = hasCurrent && i == current;
            float y = 64 + i * 50;
            float alpha = look.reduce ? 1 : ease((age - 40 * i) / 500);
            if (!s.height)
                alpha *= .42f;
            s.hover.target(s.height > 0 && hover == Hit{Part::Nav, i});
            s.pressed.target(s.height > 0 && down == Hit{Part::Nav, i});
            moving |= s.hover.advance(fast, look.reduce);
            moving |= s.pressed.advance(fast, look.reduce);
            place(*s.nav, 12, y, btnW, 42);
            s.nav->setOpacity(s.hover.current * alpha);
            s.icon->setPosition(25 + 10 * spread, y + 11);
            s.icon->setTransformOrigin(10, 10);
            s.icon->setScale(1.f - .015f * s.pressed.current);
            s.icon->setForegroundTint(
                fixedColorSpec(isSelected ? look.accent : lerpColor(inactive, look.ink, s.hover.current)));
            s.icon->setOpacity(alpha);
            s.caption->setText(model.sections[i]);
            s.caption->setColor(isSelected ? look.ink : lerpColor(inactive, look.ink, s.hover.current));
            s.caption->setOpacity(alpha * spread);
            alignText(r, *s.caption, 70, y + 21);
            moving |= s.flash.draw(12, y, btnW, 42);
        }
        return Active;
    }
};

PreferencesPage::PreferencesPage(Node &root, Panel &panel, InputDispatcher &dispatch, const AppIndex &apps,
                                 const Look &look)
    : d(make_unique<Impl>(root, panel, dispatch, apps, look)) {}
PreferencesPage::~PreferencesPage() = default;

void PreferencesPage::show(int target, bool fromLauncher) {
    d->syncColors();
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
    d->selected = d->dragging = d->dropdown = d->activeMenuRow = d->writing = d->lastSliderClickRow = -1;
    d->activeMenuTargetHeight = 0;
    d->ensureMenuVisible = false;
    d->menuReveal.jump(0);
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
    if (!d->managed && d->panel.onPreferencesOpened)
        d->panel.onPreferencesOpened();
}
void PreferencesPage::hide() {
    d->dispatch.pointerLeave();
    d->dispatch.setFocus(nullptr);
    d->layer->setVisible(false);
    trace("preferences_return");
}
void PreferencesPage::refresh() {
    d->syncColors();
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
