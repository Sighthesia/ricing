#include "settings_page.h"
#include "config_store.h"
#include "editor_feedback.h"
#include "power_policy.h"
#include "theme_schedule.h"
#include "ui_controls.h"
#include "wallpaper_catalog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <numbers>
#include <numeric>
#include <xkbcommon/xkbcommon-keysyms.h>

using namespace std;
using namespace lazer;

namespace sidebar {
namespace {
using Json = nlohmann::json;

constexpr float choiceHeaderHeight = 52.f, menuPitch = 30.f, menuPadding = 9.f, menuGap = 5.f, menuBottomGap = 9.f,
                menuMaxHeight = 200.f, wallpaperPreviewHeight = 228.f;
constexpr int menuLimit = 6;

enum class Part { None, Header, HeaderGrip, Card, CardItem, ActionBtn, Reset, Slider, Option, Dismiss };
struct Hit {
    Part part = Part::None;
    int id = -1;
    int sub = -1;
    bool operator==(const Hit &) const = default;
};

bool isPathActionRow(const AppIndex::Preference &f) {
    return f.kind == "text" && (f.key == "wallpaperPath" || f.key == "wallpaperDir" || f.key == "screenshotDir");
}

string trimText(const string &text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == string::npos)
        return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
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

string formatAspectRatio(int w, int h) {
    if (w <= 0 || h <= 0)
        return {};
    const float r = float(w) / float(h);
    struct Preset {
        float ratio;
        const char *label;
    };
    static constexpr Preset presets[] = {
        {32.f / 9.f, "32:9"},   {3440.f / 1440.f, "21:9"}, {21.f / 9.f, "21:9"}, {16.f / 9.f, "16:9"},
        {16.f / 10.f, "16:10"}, {3.f / 2.f, "3:2"},        {4.f / 3.f, "4:3"},   {5.f / 4.f, "5:4"},
        {1.f, "1:1"},           {4.f / 5.f, "4:5"},        {3.f / 4.f, "3:4"},   {2.f / 3.f, "2:3"},
        {10.f / 16.f, "10:16"}, {9.f / 16.f, "9:16"},      {9.f / 21.f, "9:21"},
    };
    for (const auto &p : presets)
        if (fabsf(r - p.ratio) / p.ratio <= 0.015f)
            return p.label;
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

struct CardNode {
    Node *root = nullptr;
    Box *surface = nullptr, *strip = nullptr, *busyBox = nullptr;
    array<Box *, 5> swatches{};
    Label *name = nullptr;
    Pulse flash;
    Tween hover, border, busyDim;
};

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

struct PathActionButton {
    Box *bg = nullptr;
    Image *icon = nullptr;
    Node *spinner = nullptr;
    Label *lbl = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{};
};

struct PathActionsNodes {
    Label *meta = nullptr;
    array<PathActionButton, 2> buttons{};
};

struct Row {
    Node *root = nullptr;
    Box *card = nullptr, *reset = nullptr, *control = nullptr, *knob = nullptr, *marker = nullptr;
    Node *cardsGrid = nullptr;
    Label *cardsTitle = nullptr, *cardsSubtitle = nullptr;
    vector<CardNode> cards;
    Tween cardsDim;
    unique_ptr<WallpaperPreviewNodes> preview;
    unique_ptr<PathActionsNodes> pathActions;
    Input *field = nullptr;
    unique_ptr<EditorFeedback> caret;
    Label *title = nullptr, *value = nullptr, *note = nullptr, *warning = nullptr;
    Image *undo = nullptr, *arrow = nullptr, *arrowUp = nullptr;
    Pulse flash, resetFlash;
    SliderTick tick;
    Tween hover, revert, pressed, emphasis, resetPressed, position, reveal, knobScale, markerH, cardBorder;
    float localY = 0.f; // Y relative to owning section body
    float absY = 0.f;   // Y relative to retainedHost top
    float baseHeight = 0.f, height = 0.f;
    bool shown = false;
};

struct SectionSlot {
    Node *root = nullptr;
    SidebarShell::RetainedHeaderHandles header{};
    Node *drawer = nullptr;
    Node *body = nullptr;
    string key;
    float y = 0.f;
    float bodyContentH = 0.f;
    float totalH = 0.f;
    int changedCount = 0;
    Tween headerHover{};
    bool visible = true;
};

struct Option {
    Box *face = nullptr;
    Label *text = nullptr;
    Pulse flash;
    Tween hover;
};

float cardsTitleBand(const AppIndex::Preference &f) {
    const float titleH = 15.f;
    const float subtitleH = f.cardsBlockedNote.empty() ? 0.f : 14.f;
    return 10.f + titleH + 2.f + subtitleH + 6.f;
}

float cardsHeight(const AppIndex::Preference &f) {
    const int n = int(f.cards.size());
    const int rowCount = (n + 3) / 4;
    return cardsTitleBand(f) + rowCount * 64.f + max(0, rowCount - 1) * 6.f + 12.f;
}

bool rowMatchesQuery(const AppIndex::Preference &f, string_view q) {
    if (q.empty())
        return true;
    string hay = f.title + " " + f.key + " " + f.keywords;
    for (const auto &lbl : f.labels) {
        hay += ' ';
        hay += lbl;
    }
    for (const auto &c : f.cards) {
        hay += ' ';
        hay += c.label;
    }
    return fold(hay).contains(q);
}

} // namespace

struct SettingsPage::Impl {
    SidebarShell &shell;
    Controls &controls;
    const AppIndex::Preferences &model;
    int pageIdx = 0;

    Node *hostNode = nullptr;
    Node *pageRoot = nullptr;
    Box *menu = nullptr;
    array<Option, menuLimit> choices;
    Label *emptyLbl = nullptr;
    Label *emptyHintLbl = nullptr;

    vector<SectionSlot> sections;
    vector<Row> rows;
    bool mounted = false;
    bool snap = true;

    Look look{};
    Color sectionColor{}, inactive{}, warning{}, off{}, track{}, thumbColor{}, fieldColor{}, resetColor{}, resetHover{};
    Color panelBg{}, rowHover{}, menuBg{}, menuHover{};

    Tween menuReveal{};
    float activeMenuTargetHeight = 0.f;
    bool ensureMenuVisible = false;
    int selected = -1, targetRow = -1, dragging = -1, draft = 0;
    int writing = -1, editRevision = 0;
    int dropdown = -1, activeMenuRow = -1, firstOption = 0, highlighted = 0, menuCount = 0, gestureRevision = 0;
    int lastSliderClickRow = -1;
    long long lastSliderClickAt = 0;
    float lastSliderClickX = 0.f;
    long long typedAt = 0;
    string prefix;
    string lastQuery;
    Hit down{};
    float lastViewH = 600.f;
    float lastScrollY = 0.f;
    float lastContentX = 0.f;
    float lastTopChromeH = kTitleBandH;
    float mouseX = -1.f, mouseY = -1.f;
    bool editingFieldPointer = false;

    Impl(SidebarShell &s, Controls &c, const AppIndex &apps, int pIdx)
        : shell(s), controls(c), model(apps.preferences), pageIdx(pIdx) {}

    string sectionKeyFor(int group) const {
        if (group >= 0 && group < int(model.sectionKeys.size()) && !model.sectionKeys[size_t(group)].empty())
            return model.sectionKeys[size_t(group)];
        return "section-" + to_string(group);
    }

    int groupIndexFor(string_view secKey) const {
        for (int g = 0; g < int(model.sections.size()); ++g)
            if (sectionKeyFor(g) == secKey)
                return g;
        return -1;
    }

    void syncColorsFromModel() {
        auto role = [&](int i) {
            const auto &c = model.colors[size_t(i)];
            return rgba(c[0], c[1], c[2], c[3]);
        };
        look = shell.colors().look;
        sectionColor = role(0);
        inactive = role(1);
        warning = role(2);
        off = role(3);
        track = role(4);
        thumbColor = role(5);
        fieldColor = role(6);
        resetColor = role(7);
        resetHover = role(8);
        panelBg = panelSurface(look);
        rowHover = actionHoverVeil(look);
        menuBg = withAlpha(look.surface, 0xF5 / 255.f);
        menuHover = actionHoverVeil(look);

        if (!mounted)
            return;
        menu->setFill(menuBg);
        menu->setBorder(look.accent, 2.f);
        for (auto &c : choices)
            c.flash.recolor(look, 5.f);
        emptyLbl->setColor(look.ink);
        emptyHintLbl->setColor(look.muted);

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
                    card.flash.recolor(look, 4.f);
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
            const float radius = f.kind == "choice" ? choiceRadius : cardRadius;
            row.value->setColor(look.ink);
            row.note->setColor(look.muted);
            row.warning->setColor(warning);
            row.resetFlash.recolor(look, Radii(0.f, radius, radius, 0.f));
            if (row.field) {
                row.control->setFill(fieldColor);
                if (row.caret)
                    row.caret->recolor(*row.field, look);
                if (row.pathActions) {
                    row.pathActions->meta->setColor(look.muted);
                    for (auto &b : row.pathActions->buttons) {
                        b.flash.recolor(look, choiceRadius);
                        b.lbl->setColor(look.ink);
                        if (b.icon)
                            b.icon->setForegroundTint(fixedColorSpec(look.ink));
                    }
                }
            } else if (row.tick.track) {
                row.control->setFill(track);
                row.tick.fill->setFill(look.accent);
                row.knob->setFill(thumbColor);
                auto tint = look;
                tint.wash = look.tick;
                tint.halo = look.tickHalo;
                row.flash.recolor(tint, 2.f);
            } else if (row.control) {
                row.flash.recolor(look, ui_controls::kSwitchTrackH * 0.5f);
            } else {
                row.flash.recolor(look, radius);
                if (row.arrow)
                    row.arrow->setForegroundTint(fixedColorSpec(inactive));
                if (row.arrowUp)
                    row.arrowUp->setForegroundTint(fixedColorSpec(inactive));
            }
        }
    }

    void teardownTree() {
        if (hostNode && pageRoot)
            hostNode->removeChild(pageRoot);
        pageRoot = nullptr;
        sections.clear();
        rows.clear();
        menu = nullptr;
        emptyLbl = emptyHintLbl = nullptr;
        mounted = false;
    }

    void ensureMounted(Node &host, Renderer &r) {
        if (mounted && hostNode == &host && pageRoot && sections.size() == model.sections.size() &&
            rows.size() == model.rows.size())
            return;
        teardownTree();
        hostNode = &host;
        pageRoot = child<Node>(host);
        syncColorsFromModel();

        const int secCount = int(model.sections.size());
        sections.resize(size_t(secCount));
        const char *fallbackIcons[] = {"settings.svg", "podium.svg", "bell.svg", "control-center.svg", "power.svg",
                                       "widget-add.svg", "screenshot.svg"};
        for (int g = 0; g < secCount; ++g) {
            auto &sec = sections[size_t(g)];
            sec.key = sectionKeyFor(g);
            sec.root = child<Node>(*pageRoot);
            const string iconName = g < int(model.icons.size()) && !model.icons[size_t(g)].empty()
                                        ? model.icons[size_t(g)]
                                        : (g < 7 ? string(fallbackIcons[g]) : string("settings.svg"));
            shell.mountRetainedSectionHeader(*sec.root, r, iconName, true, sec.header);
            sec.drawer = child<Node>(*sec.root);
            place(*sec.drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, 0.f);
            sec.drawer->setClipChildren(true);
            sec.body = child<Node>(*sec.drawer);
            place(*sec.body, 8.f, 8.f, kContentW - 16.f, 0.f);
        }

        rows.resize(model.rows.size());

        menu = box(*pageRoot, menuBg, 5.f);
        menu->setClipChildren(true);
        menu->setZIndex(30);
        menu->setBorder(look.accent, 2.f);
        menu->setVisible(false);
        for (auto &c : choices) {
            c.face = box(*menu, transparent, 5.f);
            c.text = label(*c.face, "", 14.f, look.ink);
            c.flash.mount(*c.face, look, 5.f);
        }

        emptyLbl = label(*pageRoot, model.empty.empty() ? "无匹配项" : model.empty, 15.f, look.ink);
        emptyLbl->setVisible(false);
        emptyHintLbl = label(*pageRoot, "尝试其他关键词", 12.f, look.muted);
        emptyHintLbl->setVisible(false);

        mounted = true;
        snap = true;
    }

    void mountCards(Renderer &r, Row &row, Node &bodyParent, const AppIndex::Preference &f) {
        row.root = child<Node>(bodyParent);
        row.card = box(*row.root, look.face, 6.f);
        row.card->setZIndex(1);
        row.cardsTitle = label(*row.card, f.title, 11.f, look.muted);
        row.cardsTitle->setZIndex(2);
        row.cardsSubtitle = label(*row.card, f.cardsBlockedNote, 10.f, withAlpha(look.muted, .85f));
        row.cardsSubtitle->setZIndex(2);
        row.cardsSubtitle->setVisible(!f.cardsBlockedNote.empty());
        row.cardsGrid = child<Node>(*row.card);
        row.cardsGrid->setZIndex(1);
        row.cardsDim.jump(f.cardsActive ? 1.f : .55f);
        for (size_t k = 0; k < f.cards.size(); ++k) {
            const auto &card = f.cards[k];
            CardNode node;
            node.root = child<Node>(*row.cardsGrid);
            node.surface = box(*node.root, look.face, 4.f);
            node.surface->setZIndex(0);
            node.strip = box(*node.root, sectionColor, 3.f);
            node.strip->setZIndex(1);
            node.strip->setClipChildren(true);
            for (int j = 0; j < 5; ++j) {
                node.swatches[j] = box(*node.strip, off, 0.f);
                node.swatches[j]->setZIndex(1);
            }
            node.busyBox = box(*node.strip, look.accent, 0.f);
            node.busyBox->setZIndex(4);
            node.busyBox->setVisible(false);
            node.name = label(*node.root, card.label, 10.f, look.ink);
            node.name->setZIndex(2);
            node.flash.mount(*node.root, look, 4.f);
            if (node.flash.bleed)
                node.flash.bleed->setZIndex(3);
            if (node.flash.wash)
                node.flash.wash->setZIndex(3);
            node.hover.jump(0.f);
            node.border.jump(int(k) == f.value ? 1.5f : 0.f);
            node.busyDim.jump(card.busy ? .55f : 1.f);
            row.cards.push_back(std::move(node));
        }
    }

    void mountWallpaperPreview(Row &row, Node &bodyParent, const AppIndex::Preference &f) {
        row.root = child<Node>(bodyParent);
        row.card = box(*row.root, look.face, cardRadius);
        row.card->setZIndex(1);
        row.title = label(*row.card, f.title, 11.f, inactive);
        row.title->setZIndex(2);
        auto p = make_unique<WallpaperPreviewNodes>();
        p->badge = label(*row.card, "", 11.f, look.muted);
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
        p->image->setAsyncReadyCallback([this] { shell.requestUpdate(); });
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
        p->emptyLabel = label(*p->canvas, "", 12.f, look.muted);
        p->emptyLabel->setZIndex(6);
        p->emptyLabel->setVisible(false);
        const Color infoPrimary = lerpColor(look.muted, look.ink, 0.55f);
        p->infoSrc = label(*row.card, "", 11.f, infoPrimary);
        p->infoSrc->setZIndex(2);
        p->infoScreen = label(*row.card, "", 11.f, look.muted);
        p->infoScreen->setZIndex(2);
        p->infoView = label(*row.card, "", 11.f, infoPrimary);
        p->infoView->setZIndex(2);
        p->infoRegion = label(*row.card, "", 11.f, look.muted);
        p->infoRegion->setZIndex(2);
        row.preview = std::move(p);
    }

    void mountRow(Renderer &r, Row &row, Node &bodyParent, const AppIndex::Preference &f) {
        if (f.kind == "cards") {
            mountCards(r, row, bodyParent, f);
            return;
        }
        if (f.kind == "wallpaperPreview") {
            mountWallpaperPreview(row, bodyParent, f);
            return;
        }
        const float rRadius = f.kind == "choice" ? choiceRadius : cardRadius;
        const Radii resetRadii(0.f, rRadius, rRadius, 0.f);
        row.root = child<Node>(bodyParent);
        row.reset = box(*row.root, resetColor, 0.f);
        row.reset->setRadii(resetRadii);
        row.resetFlash.mount(*row.reset, look, resetRadii);
        row.undo = svg(*row.reset, r, "undo.svg", 14.f, look.muted);
        row.undo->setZIndex(2);
        row.card = box(*row.root, f.kind == "choice" ? fieldColor : look.face, rRadius);
        row.card->setZIndex(1);
        row.title = label(*row.card, f.title, f.kind == "toggle" ? 14.f : 11.f, inactive);
        row.note = label(*row.root, "", 11.f, look.muted);
        row.note->setZIndex(3);
        row.warning = label(*row.root, "!", 12.f, warning, FontWeight::Bold);
        row.warning->setZIndex(3);
        row.value = label(*row.card, "", 14.f, look.ink, FontWeight::SemiBold);
        if (f.kind == "text") {
            row.control = box(*row.card, fieldColor, 4.f);
            row.field = child<Input>(*row.control);
            row.field->setControlHeight(38);
            row.field->setFontSize(14);
            row.field->setFrameVisible(false);
            row.field->setClearButtonEnabled(false);
            row.caret = make_unique<EditorFeedback>();
            row.caret->mount(*row.field, *row.control, look);
            if (isPathActionRow(f)) {
                auto pa = make_unique<PathActionsNodes>();
                pa->meta = label(*row.card, "", 10.5f, look.muted);
                pa->meta->setZIndex(2);
                const bool isFile = f.key == "wallpaperPath";
                const bool isShotDir = f.key == "screenshotDir";
                const array<pair<const char *, const char *>, 2> specs = {
                    {{"folder.svg", isFile ? "选择文件" : "选择目录"},
                     {isShotDir ? "screenshot.svg" : "wallpaper.svg",
                      isShotDir ? "立即区域截图" : (isFile ? "壁纸切换器" : "打开壁纸库")}}};
                for (int b = 0; b < 2; ++b) {
                    auto &btn = pa->buttons[size_t(b)];
                    btn.bg = box(*row.card, actionSurface(look), choiceRadius);
                    btn.bg->setZIndex(2);
                    btn.icon = svg(*btn.bg, r, specs[size_t(b)].first, 14.f, look.ink);
                    btn.icon->setZIndex(2);
                    btn.spinner = ui_controls::addSpinner(*btn.bg, 0.f, 0.f, 14.f, look);
                    btn.spinner->setZIndex(2);
                    btn.spinner->setVisible(false);
                    btn.lbl = label(*btn.bg, specs[size_t(b)].second, 12.f, look.ink, FontWeight::SemiBold);
                    btn.lbl->setZIndex(2);
                    btn.flash.mount(*btn.bg, look, choiceRadius);
                }
                row.pathActions = std::move(pa);
            }
        } else if (f.kind == "toggle") {
            row.control = box(*row.card, off, ui_controls::kSwitchTrackH * 0.5f);
            row.knob = box(*row.control, look.muted, ui_controls::kSwitchKnobSz * 0.5f);
            row.flash.mount(*row.card, look, ui_controls::kSwitchTrackH * 0.5f);
        } else if (f.kind == "slider") {
            row.control = box(*row.card, track, 4.f);
            row.tick.track = row.control;
            row.tick.fill = box(*row.control, look.accent, 4.f);
            row.tick.fill->setZIndex(1);
            row.knob = box(*row.control, thumbColor, 5.f);
            row.knob->setZIndex(3);
            row.marker = box(*row.control, withAlpha(readableTextColorForBackground(look.accent), .88f), 2.f);
            row.marker->setZIndex(4);
            row.markerH.jump(f.value == f.reset ? 20.f : 6.f);
            row.knobScale.jump(1.f);
        } else {
            row.arrow = svg(*row.card, r, f.kind == "choice" ? "chevron-down.svg" : "chevron-right.svg", 16.f, inactive);
            if (f.kind == "choice") {
                row.arrowUp = svg(*row.card, r, "chevron-up.svg", 16.f, inactive);
                row.arrowUp->setVisible(false);
            }
            row.flash.mount(*row.card, look, rRadius);
        }
        row.revert.jump(f.changed && f.reset >= 0);
        row.position.jump(float(f.value));
        row.cardBorder.jump(0.f);
    }

    void dismissMenu() {
        dropdown = -1;
        menuReveal.target(0.f);
        shell.requestUpdate();
    }

    void openMenu(int i) {
        if (dropdown == i) {
            if (rows[size_t(i)].root)
                rows[size_t(i)].flash.restart(look.reduce);
            dismissMenu();
            return;
        }
        if (rows[size_t(i)].root && model.rows[size_t(i)].kind != "cards")
            rows[size_t(i)].flash.restart(look.reduce);
        prefix.clear();
        dropdown = activeMenuRow = i;
        gestureRevision = model.revision;
        const auto &f = model.rows[size_t(i)];
        highlighted = f.value;
        menuCount = min(menuLimit, int(f.labels.size()));
        activeMenuTargetHeight = min(menuMaxHeight, float(f.labels.size()) * menuPitch + menuPadding * 2.f);
        firstOption = clamp(highlighted - menuCount / 2, 0, max(0, int(f.labels.size()) - menuCount));
        menuReveal.jump(0.f);
        menuReveal.target(1.f);
        if (menu)
            menu->setVisible(true);
        ensureMenuVisible = true;
        shell.requestUpdate();
        trace("preferences_menu", "row=%d options=%zu", i, f.labels.size());
    }

    void commit(int i, int value) {
        const auto &f = model.rows[size_t(i)];
        if (f.kind == "text") {
            if (value != -1 || !f.enabled || !f.changed || f.reset < 0)
                return;
            const string key = f.key;
            const string next = f.defaultText;
            if (!f.path.empty()) {
                const auto written = ConfigStore::set("settings", f.path, Json(next).dump());
                if (!written.ok) {
                    trace("config_write_failed", "domain=settings error=%s row=%d via=left_sidebar",
                          written.error.c_str(), i);
                    return;
                }
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=left_sidebar",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
            }
            if (rows[size_t(i)].root && !look.reduce)
                rows[size_t(i)].resetFlash.restart(false);
            if (key == "wallpaperPath")
                controls.wallpaperPathError.clear();
            else if (key == "wallpaperDir")
                controls.wallpaperDirError.clear();
            if (controls.onStandaloneConfigChanged)
                controls.onStandaloneConfigChanged();
            if (key == "autoCity" && controls.onGeocodeCity)
                controls.onGeocodeCity("");
            return;
        }
        const int targetVal = value == -1 ? f.reset : value;
        if (!f.enabled || (targetVal >= 0 && targetVal == f.value))
            return;
        auto feedback = [&] {
            auto &row = rows[size_t(i)];
            if (row.root && !look.reduce) {
                if (value == -1)
                    row.resetFlash.restart(false);
                if (row.tick.track)
                    row.tick.start = micros();
                else if (value != -1)
                    row.flash.restart(false);
            }
        };
        if (!f.path.empty() && targetVal >= 0 && targetVal < int(f.json.size())) {
            ConfigStore::Result written;
            const string_view energyPrefix = "power.";
            const string_view subKey = f.path.starts_with(energyPrefix)
                                           ? string_view(f.path).substr(energyPrefix.size())
                                           : string_view{};
            if (power_policy::isEnergyOptionKey(subKey)) {
                bool parsedVal = true;
                try {
                    auto j = Json::parse(f.json[size_t(targetVal)]);
                    if (j.is_boolean())
                        parsedVal = j.get<bool>();
                } catch (...) {
                }
                written = ConfigStore::update("settings", [&](nlohmann::ordered_json &doc) {
                    power_policy::applyEnergyOptionValue(doc, subKey, parsedVal);
                });
            } else {
                written = ConfigStore::set("settings", f.path, f.json[size_t(targetVal)]);
            }
            if (written.ok) {
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=left_sidebar",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
                feedback();
                if (controls.onStandaloneConfigChanged)
                    controls.onStandaloneConfigChanged();
            } else {
                trace("config_write_failed", "domain=settings error=%s row=%d via=left_sidebar",
                      written.error.c_str(), i);
            }
        }
    }

    void endEdit(bool commitText) {
        const int i = exchange(writing, -1);
        if (i < 0 || i >= int(rows.size()) || i >= int(model.rows.size()))
            return;
        auto &row = rows[size_t(i)];
        const auto &f = model.rows[size_t(i)];
        if (!commitText) {
            trace("preferences_text", "row=%d commit=0", i);
            if (row.caret)
                row.caret->reset();
            if (row.field)
                row.field->setValue(f.text);
            shell.releaseEditor();
            return;
        }
        const string key = f.key;
        const string draftVal = row.field ? trimText(row.field->value()) : string{};
        const string old = f.text;
        string next = old;
        bool valid = true, write = false;
        if (key == "wallpaperPath") {
            if (draftVal.empty()) {
                controls.wallpaperPathError.clear();
                next.clear();
                write = next != old;
            } else {
                const string candidate = wallpaper_util::normalizeUserPath(draftVal);
                error_code ec;
                if (filesystem::is_directory(candidate, ec)) {
                    controls.wallpaperPathError = "这是目录，请在「壁纸目录」中设置";
                    valid = false;
                } else if (filesystem::is_regular_file(candidate, ec)) {
                    controls.wallpaperPathError.clear();
                    next = candidate;
                    write = next != old;
                } else {
                    controls.wallpaperPathError = "文件不存在或无法读取";
                    valid = false;
                }
            }
        } else if (key == "wallpaperDir") {
            if (draftVal.empty()) {
                controls.wallpaperDirError.clear();
                next.clear();
                write = next != old;
            } else {
                const string candidate = wallpaper_util::normalizeUserPath(draftVal);
                error_code ec;
                if (filesystem::is_directory(candidate, ec)) {
                    controls.wallpaperDirError.clear();
                    next = candidate;
                    write = next != old;
                } else if (filesystem::is_regular_file(candidate, ec)) {
                    const auto parent = filesystem::path(candidate).parent_path();
                    if (!parent.empty() && filesystem::is_directory(parent, ec)) {
                        controls.wallpaperDirError.clear();
                        next = parent.string();
                        write = next != old;
                    } else {
                        controls.wallpaperDirError = "目录不存在";
                        valid = false;
                    }
                } else {
                    controls.wallpaperDirError = "目录不存在";
                    valid = false;
                }
            }
        } else if (key == "autoSunrise" || key == "autoSunset" || key == "chargeScheduleStart" ||
                   key == "chargeScheduleEnd") {
            int minutes = 0;
            if (parseClockMinutes(draftVal, minutes)) {
                char buffer[8];
                g_snprintf(buffer, sizeof(buffer), "%02d:%02d", minutes / 60, minutes % 60);
                next = buffer;
                write = next != old;
            } else {
                valid = false;
            }
        } else if (key == "autoCity") {
            next = draftVal;
            write = next != old;
        } else if (key == "autoLatitude") {
            if (draftVal.empty()) {
                next.clear();
                write = next != old;
            } else {
                double parsed = 0;
                if (parseLatitude(draftVal, parsed)) {
                    next = draftVal;
                    write = next != old;
                } else {
                    valid = false;
                }
            }
        } else if (key == "autoLongitude") {
            if (draftVal.empty()) {
                next.clear();
                write = next != old;
            } else {
                double parsed = 0;
                if (parseLongitude(draftVal, parsed)) {
                    next = draftVal;
                    write = next != old;
                } else {
                    valid = false;
                }
            }
        } else {
            valid = false;
        }
        if (valid && write && !f.path.empty()) {
            const auto written = ConfigStore::set("settings", f.path, Json(next).dump());
            if (written.ok) {
                trace("config_write", "domain=settings ok=1 created=%d backup=%d row=%d via=left_sidebar",
                      written.created ? 1 : 0, written.backup.empty() ? 0 : 1, i);
                if (controls.onStandaloneConfigChanged)
                    controls.onStandaloneConfigChanged();
            } else {
                valid = false;
                next = old;
            }
        }
        if (row.caret)
            row.caret->reset();
        if (row.field)
            row.field->setValue(next);
        if (!valid && (key == "wallpaperPath" || key == "wallpaperDir") && controls.onStandaloneConfigChanged)
            controls.onStandaloneConfigChanged();
        if (key == "autoCity" && controls.onGeocodeCity)
            controls.onGeocodeCity(next);
        shell.releaseEditor();
    }

    void activate(int i) {
        const auto &f = model.rows[size_t(i)];
        if (!f.enabled)
            return;
        if (f.kind == "choice")
            openMenu(i);
        else if (f.kind == "toggle")
            commit(i, 1 - f.value);
        else if (f.kind == "text" && rows[size_t(i)].field) {
            selected = writing = i;
            editRevision = model.revision;
            shell.focusDispatcherField(rows[size_t(i)].field);
        }
    }

    void selectRow(int n, bool instant = false, bool flashRow = false) {
        if (n < 0 || n >= int(rows.size()) || !rows[size_t(n)].shown)
            return;
        const int g = model.rows[size_t(n)].group;
        if (g >= 0 && g < int(sections.size()))
            shell.ensureSectionExpanded(pageIdx, sections[size_t(g)].key, false);
        selected = n;
        const auto &row = rows[size_t(n)];
        float y = shell.scrollTargetY();
        if (row.absY < y + 8.f)
            y = row.absY - 8.f;
        if (row.absY + row.height > y + lastViewH)
            y = row.absY + row.height - lastViewH + 8.f;
        if (instant)
            shell.setScrollTarget(max(0.f, row.absY - max(0.f, (lastViewH - row.height) * 0.5f)), true);
        else
            shell.setScrollTarget(max(0.f, y), false);
        if (flashRow && row.root && !look.reduce)
            rows[size_t(n)].flash.restart(false);
    }

    float trackWidth() const { return min(176.f, max(36.f, kContentW * 0.44f)); }
    float trackXContent() const { return kContentW - 60.f - trackWidth(); }
    int sliderAt(int i, float contentLocalX) const {
        return int(lround(unit((contentLocalX - trackXContent() - 8.f) / (trackWidth() - 16.f)) *
                          float(model.rows[size_t(i)].labels.size() - 1)));
    }

    bool pointOverMenu(float contentLocalX, float sy) const {
        if (dropdown < 0 || dropdown >= int(rows.size()))
            return false;
        const auto &row = rows[size_t(dropdown)];
        const float mx = 8.f;
        const float my = row.absY + choiceHeaderHeight + menuGap + lastTopChromeH - lastScrollY;
        const float mw = kContentW - 44.f;
        const float mh = menuReveal.current * activeMenuTargetHeight;
        return sy >= lastTopChromeH && sy <= lastTopChromeH + lastViewH && contentLocalX >= mx &&
               contentLocalX < mx + mw && sy >= my && sy < my + mh;
    }

    Hit hitContent(float contentLocalX, float sy) const {
        if (dropdown >= 0) {
            if (pointOverMenu(contentLocalX, sy)) {
                const float mx = 8.f;
                const float my = rows[size_t(dropdown)].absY + choiceHeaderHeight + menuGap + lastTopChromeH - lastScrollY;
                const float mw = kContentW - 44.f;
                if (contentLocalX >= mx + menuPadding && contentLocalX < mx + mw - menuPadding) {
                    const int n = int(floor((sy - (my + menuPadding)) / menuPitch));
                    if (n >= 0 && n < menuCount)
                        return {Part::Option, n + firstOption};
                }
            }
            return {Part::Dismiss};
        }
        if (contentLocalX < 0.f || contentLocalX >= kContentW || sy < lastTopChromeH ||
            sy >= lastTopChromeH + lastViewH)
            return {};
        const float py = sy - lastTopChromeH + lastScrollY;

        for (int g = 0; g < int(sections.size()); ++g) {
            const auto &sec = sections[size_t(g)];
            if (!sec.visible)
                continue;
            if (py >= sec.y && py < sec.y + kSectionHeaderH) {
                if (contentLocalX >= kSectionSurfaceW - 26.f)
                    return {Part::HeaderGrip, g};
                return {Part::Header, g};
            }
        }

        for (int i = 0; i < int(rows.size()); ++i) {
            const auto &row = rows[size_t(i)];
            const auto &f = model.rows[size_t(i)];
            if (!row.shown || !f.enabled)
                continue;
            const int g = f.group;
            if (g < 0 || g >= int(sections.size()) || !sections[size_t(g)].visible ||
                !shell.isSectionExpanded(pageIdx, sections[size_t(g)].key) ||
                shell.sectionOpenFrac(pageIdx, sections[size_t(g)].key) < 0.5f)
                continue;
            const float activeH = f.kind == "choice" ? row.baseHeight : row.height;
            if (py < row.absY || py >= row.absY + activeH || contentLocalX < 8.f || contentLocalX > kContentW - 8.f)
                continue;
            if (f.kind == "cards") {
                const float localX = contentLocalX - 8.f, localY = py - row.absY;
                const float gridW = (kContentW - 44.f) - 24.f;
                const float cardW = (gridW - 18.f) / 4.f;
                const float gridY = cardsTitleBand(f);
                for (int idx = 0; idx < int(f.cards.size()); ++idx) {
                    const int col = idx % 4, ln = idx / 4;
                    const float cx = 12.f + float(col) * (cardW + 6.f);
                    const float cy = gridY + float(ln) * (64.f + 6.f);
                    if (localX >= cx && localX < cx + cardW && localY >= cy && localY < cy + 64.f)
                        return {Part::CardItem, i, idx};
                }
                return {};
            }
            if (contentLocalX > kContentW - 36.f)
                return f.changed && f.reset >= 0 ? Hit{Part::Reset, i} : Hit{};
            if (isPathActionRow(f)) {
                const float localX = contentLocalX - 8.f;
                const float localY = py - row.absY;
                const float cardW = kContentW - 44.f;
                const float innerW = cardW - 24.f;
                const float btnW = (innerW - 6.f) * 0.5f;
                if (localY >= 72.f && localY < 102.f) {
                    if (localX >= 12.f && localX < 12.f + btnW)
                        return {Part::ActionBtn, i, 0};
                    if (localX >= 12.f + btnW + 6.f && localX < 12.f + innerW)
                        return {Part::ActionBtn, i, 1};
                }
            }
            if (f.kind == "slider" && py < row.absY + row.baseHeight && contentLocalX >= trackXContent() - 6.f &&
                contentLocalX <= trackXContent() + trackWidth() + 6.f)
                return {Part::Slider, i};
            return {Part::Card, i};
        }
        return {};
    }

    bool drawRow(Renderer &r, int i, Node &bodyParent, Hit hover) {
        auto &row = rows[size_t(i)];
        const auto &f = model.rows[size_t(i)];
        const float top = row.absY - lastScrollY;
        const bool inView = row.shown && top + row.height + 24.f >= 0.f && top < lastViewH;
        if (!inView) {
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
            mountRow(r, row, bodyParent, f);
        row.root->setVisible(true);

        const float width = kContentW - 44.f; // 356px card + 28px right crescent slot = 384px bodyW

        if (f.kind == "wallpaperPreview" && row.preview) {
            row.reveal.target(1.f);
            bool moving = row.reveal.advance(slow, look.reduce);
            const float alpha = row.reveal.current;
            row.root->setOpacity(alpha);
            place(*row.root, -(1.f - alpha) * 8.f, row.localY, kContentW - 16.f, row.height);
            place(*row.card, 0.f, 0.f, width, row.height);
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

            const Color floorC = rgba(wp.floorColor[0], wp.floorColor[1], wp.floorColor[2], 1.f);
            const float pad = 6.f;
            struct Rect {
                float x, y, w, h;
            };
            auto fitRect = [](float aspect, Rect boxR) -> Rect {
                const float boxAspect = boxR.w / max(1.f, boxR.h);
                float rw = boxR.w, rh = boxR.h;
                if (aspect > boxAspect)
                    rh = rw / max(0.05f, aspect);
                else
                    rw = rh * aspect;
                return {boxR.x + (boxR.w - rw) * 0.5f, boxR.y + (boxR.h - rh) * 0.5f, rw, rh};
            };
            const Rect inner{pad, pad, max(20.f, canvasW - pad * 2.f), max(20.f, canvasH - pad * 2.f)};
            const int scrW = max(1, int(lround(wp.screenWidth)));
            const int scrH = max(1, int(lround(wp.screenHeight)));
            const float rectAspect = max(0.1f, wp.screenWidth / max(1.f, wp.screenHeight));
            const string screenRatio = formatAspectRatio(scrW, scrH);

            auto hideMasks = [&] {
                for (auto *m : p.cropMasks)
                    m->setVisible(false);
                for (auto *m : p.deadMasks)
                    m->setVisible(false);
                p.travelFrame->setVisible(false);
            };

            string badgeText, infoSrcText, infoScreenText = "屏幕 " + screenRatio, infoViewText, infoRegionText;
            if (wp.imagePath.empty() || !p.image->hasImage()) {
                p.image->setVisible(false);
                hideMasks();
                const Rect screen = fitRect(rectAspect, inner);
                p.floorPlate->setVisible(true);
                p.floorPlate->setFill(floorC);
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
                    p.floorPlate->setFill(floorC);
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
                        } else if (natOverflowX) {
                            activeX = true;
                        } else {
                            activeX = minZoomX > 1.001f;
                            zoom = activeX ? minZoomX : 1.f;
                        }
                    } else if (pMode == 2) {
                        activeX = forceX && (natOverflowX || minZoomX > 1.001f);
                        activeY = forceY && (natOverflowY || minZoomY > 1.001f);
                        const float zoomX = (forceX && minZoomX > 1.001f) ? max(1.f, baseScaleX * minZoomX) : 1.f;
                        const float zoomY = (forceY && minZoomY > 1.001f) ? max(1.f, baseScaleY * minZoomY) : 1.f;
                        zoom = max(zoomX, zoomY);
                    }
                    const float scaleX = baseScaleX / zoom, scaleY = baseScaleY / zoom;
                    const float slackX = max(0.f, 1.f - scaleX), slackY = max(0.f, 1.f - scaleY);
                    const float u0 = (activeX ? progX : 0.5f) * slackX, v0 = (activeY ? progY : 0.5f) * slackY;
                    const Rect targetView{imgRect.x + u0 * imgRect.w, imgRect.y + v0 * imgRect.h, scaleX * imgRect.w,
                                          scaleY * imgRect.h};
                    const Rect travel{activeX ? imgRect.x : targetView.x, activeY ? imgRect.y : targetView.y,
                                      activeX ? imgRect.w : targetView.w, activeY ? imgRect.h : targetView.h};
                    const bool hasTravelX = activeX && slackX > 0.008f;
                    const bool hasTravelY = activeY && slackY > 0.008f;
                    applyViewport(imgRect, targetView, true, hasTravelX || hasTravelY, travel,
                                  !activeY && slackY > 0.008f, !activeX && slackX > 0.008f);
                    const int visW = max(1, int(lround(srcW * scaleX)));
                    const int visH = max(1, int(lround(srcH * scaleY)));
                    const int areaPct = clamp(int(lround(scaleX * scaleY * 100.f)), 1, 100);
                    infoViewText = "显示  " + to_string(visW) + "×" + to_string(visH) + " · " + to_string(areaPct) + "%";
                    const bool cropX = slackX > 0.008f, cropY = slackY > 0.008f;
                    if (!cropX && !cropY) infoRegionText = "完整显示";
                    else if (cropX && !cropY)
                        infoRegionText = "横向 " + to_string(clamp(int(lround(u0 * 100.f)), 0, 100)) + "%–" +
                                         to_string(clamp(int(lround((u0 + scaleX) * 100.f)), 0, 100)) + "%";
                    else if (cropY && !cropX)
                        infoRegionText = "纵向 " + to_string(clamp(int(lround(v0 * 100.f)), 0, 100)) + "%–" +
                                         to_string(clamp(int(lround((v0 + scaleY) * 100.f)), 0, 100)) + "%";
                    else if (zoom > 1.005f)
                        infoRegionText = "留边 +" + to_string(max(1, int(lround((zoom - 1.f) * 100.f)))) + "%";
                    else infoRegionText = "双向裁剪";
                    if (hasTravelX && hasTravelY) badgeText = "横纵视差";
                    else if (hasTravelX)
                        badgeText = "横向视差 " + to_string(wp.colIndex) + "/" +
                                    to_string(max(1, wp.parallaxMode == "adaptive" ? wp.colCount : wp.parallaxSpan));
                    else if (hasTravelY)
                        badgeText = "纵向视差 " + to_string(wp.wsIndex) + "/" +
                                    to_string(max(1, wp.parallaxMode == "adaptive" ? wp.wsCount : wp.parallaxSpan));
                    else badgeText = (cropX || cropY) ? "裁剪 · 居中" : "无裁剪";
                } else if (wp.mode == "stretch") {
                    const Rect imgRect = fitRect(rectAspect, inner);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floorC);
                    place(*p.floorPlate, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    const bool activeX = (pMode == 1 || forceX) && minZoomX > 1.001f;
                    const bool activeY = forceY && minZoomY > 1.001f;
                    const float scaleX = activeX ? 1.f / minZoomX : 1.f, scaleY = activeY ? 1.f / minZoomY : 1.f;
                    const Rect targetView{imgRect.x + (activeX ? progX : 0.5f) * (1.f - scaleX) * imgRect.w,
                                          imgRect.y + (activeY ? progY : 0.5f) * (1.f - scaleY) * imgRect.h,
                                          scaleX * imgRect.w, scaleY * imgRect.h};
                    const Rect travel{activeX ? imgRect.x : targetView.x, activeY ? imgRect.y : targetView.y,
                                      activeX ? imgRect.w : targetView.w, activeY ? imgRect.h : targetView.h};
                    applyViewport(imgRect, targetView, activeX || activeY, activeX || activeY, travel, false, false);
                    infoViewText = "显示  " + to_string(max(1, int(lround(srcW * scaleX)))) + "×" +
                                   to_string(max(1, int(lround(srcH * scaleY)))) + " · " +
                                   to_string(clamp(int(lround(scaleX * scaleY * 100.f)), 1, 100)) + "%";
                    const float extra = max(activeX ? minZoomX : 1.f, activeY ? minZoomY : 1.f);
                    infoRegionText = extra > 1.005f ? "留边 +" + to_string(max(1, int(lround((extra - 1.f) * 100.f)))) + "%"
                                                    : "拉伸全屏";
                    badgeText = (activeX || activeY) ? "拉伸 · 视差" : "拉伸 · 无裁剪";
                } else if (wp.mode == "fit") {
                    const Rect screen = fitRect(rectAspect, inner);
                    const Rect imgRect = fitRect(texAspect, screen);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floorC);
                    place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    applyViewport(screen, screen, false, false, screen, false, false);
                    infoViewText = "显示  " + to_string(srcWi) + "×" + to_string(srcHi) + " · 100%";
                    infoRegionText = texAspect > rectAspect + 0.01f ? "上下留底色"
                                     : texAspect < rectAspect - 0.01f ? "左右留底色"
                                                                      : "贴合屏幕";
                    badgeText = "完整显示 · 无裁剪";
                } else if (wp.mode == "center") {
                    const float unionW = max(srcW, wp.screenWidth), unionH = max(srcH, wp.screenHeight);
                    const Rect unionRect = fitRect(unionW / max(1.f, unionH), inner);
                    const float k = unionRect.w / max(1.f, unionW);
                    const bool natOverflowX = srcW > wp.screenWidth + 1.f, natOverflowY = srcH > wp.screenHeight + 1.f;
                    const bool activeX = (pMode == 1 ? natOverflowX : (pMode == 2 && forceX && natOverflowX));
                    const bool activeY = (pMode == 1 ? natOverflowY : (pMode == 2 && forceY && natOverflowY));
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
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floorC);
                    place(*p.floorPlate, screen.x, screen.y, screen.w, screen.h);
                    p.image->setFit(ImageFit::Stretch);
                    place(*p.image, imgRect.x, imgRect.y, imgRect.w, imgRect.h);
                    applyViewport(imgRect, screen, natOverflowX || natOverflowY,
                                  (activeX && natOverflowX) || (activeY && natOverflowY), travel,
                                  !activeY && natOverflowY, !activeX && natOverflowX);
                    const int visW = min(srcWi, scrW), visH = min(srcHi, scrH);
                    infoViewText = "显示  " + to_string(visW) + "×" + to_string(visH) + " · " +
                                   to_string(clamp(int(lround(float(visW * visH) / max(1.f, srcW * srcH) * 100.f)), 1, 100)) + "%";
                    infoRegionText = (natOverflowX || natOverflowY) ? "居中裁剪" : "居中留边";
                    badgeText = (natOverflowX || natOverflowY) ? "居中 · 有裁剪" : "居中 · 无裁剪";
                } else {
                    const Rect screen = fitRect(rectAspect, inner);
                    p.floorPlate->setVisible(true);
                    p.floorPlate->setFill(floorC);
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
            const float infoY1 = canvasY + canvasH + 15.f, infoY2 = infoY1 + 19.f;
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
            row.reveal.target(1.f);
            bool moving = row.reveal.advance(slow, look.reduce);
            const float alpha = row.reveal.current;
            row.root->setOpacity(alpha);
            place(*row.root, -(1.f - alpha) * 8.f, row.localY, kContentW - 16.f, row.height);
            place(*row.card, 0.f, 0.f, width, row.height);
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
            place(*row.cardsGrid, 0.f, 0.f, width, row.height);
            const float gridW = width - 24.f;
            const float cardW = max(1.f, (gridW - 18.f) / 4.f);
            const float gridY = cardsTitleBand(f);
            const float spinAngle =
                look.reduce ? 0.f : fmod(float(micros() % 960000) / 960000.f, 1.f) * 2.f * numbers::pi_v<float>;
            for (size_t k = 0; k < row.cards.size() && k < f.cards.size(); ++k) {
                auto &node = row.cards[k];
                const auto &card = f.cards[k];
                const int c = int(k % 4), ln = int(k / 4);
                const float cx = 12.f + float(c) * (cardW + 6.f), cy = gridY + float(ln) * (64.f + 6.f);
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
                place(*node.surface, 0.f, 0.f, cardW, 64.f);
                const Color stripBase =
                    card.hasPalette ? rgba(card.surface[0], card.surface[1], card.surface[2], card.surface[3]) : sectionColor;
                node.strip->setFill(stripBase);
                place(*node.strip, 5.f, 5.f, max(1.f, cardW - 10.f), 30.f);
                const int count = card.swatches.empty() ? (f.key == "themeScheme" ? 4 : 5) : int(card.swatches.size());
                const float swatchW = max(1.f, (cardW - 10.f) / float(max(1, count)));
                for (int j = 0; j < 5; ++j) {
                    auto *swatch = node.swatches[j];
                    const bool show = j < count;
                    swatch->setVisible(show);
                    if (!show)
                        continue;
                    Color fill = off;
                    if (card.hasPalette && j < int(card.swatches.size())) {
                        const auto &entry = card.swatches[size_t(j)];
                        fill = rgba(entry[0], entry[1], entry[2], entry[3]);
                    }
                    swatch->setFill(fill);
                    place(*swatch, float(j) * swatchW, 0.f, swatchW, 30.f);
                }
                node.busyBox->setVisible(card.busy);
                if (card.busy) {
                    node.busyBox->setFill(look.accent);
                    node.busyBox->setRadius(0.f);
                    place(*node.busyBox, (cardW - 10.f) * 0.5f - 6.f, 9.f, 12.f, 12.f);
                    node.busyBox->setTransformOrigin(6.f, 6.f);
                    node.busyBox->setRotation(spinAngle);
                    if (!look.reduce)
                        moving = true;
                }
                node.name->setText(card.label);
                node.name->setColor(int(f.value) == int(k) ? look.accent : look.ink);
                node.name->setMaxWidth(max(1.f, cardW - 6.f));
                alignText(r, *node.name, cardW * 0.5f, 64.f - 10.f, true);
                moving |= node.flash.draw(0.f, 0.f, cardW, 64.f);
            }
            return moving;
        }

        const bool isChoice = f.kind == "choice";
        const float rRadius = isChoice ? choiceRadius : cardRadius;
        const float cardH = isChoice ? row.baseHeight : row.height;
        const float resetH = isChoice ? row.baseHeight : row.height;
        const bool hovering = hover.id == i && (hover.part == Part::Slider || hover.part == Part::Card);
        row.hover.target((hovering || dropdown == i) ? 1.f : 0.f);
        row.pressed.target((down.id == i && (down.part == Part::Card || down.part == Part::Slider)) ? 1.f : 0.f);
        row.revert.target((f.enabled && f.changed && f.reset >= 0) ? 1.f : 0.f);
        row.emphasis.target(hover == Hit{Part::Reset, i} ? 1.f : 0.f);
        row.resetPressed.target(down == Hit{Part::Reset, i} ? 1.f : 0.f);
        row.reveal.target(1.f);
        row.cardBorder.target((isChoice && dropdown == i) ? 2.f : (selected == i ? 1.5f : 0.f));
        const int val = dragging == i ? draft : f.value;
        row.position.target(float(val));

        bool moving = row.hover.advance(fast, look.reduce);
        moving |= row.revert.advance(fast, look.reduce);
        moving |= row.emphasis.advance(fast, look.reduce);
        moving |= row.resetPressed.advance(fast, look.reduce);
        moving |= row.pressed.advance(fast, look.reduce);
        moving |= row.reveal.advance(slow, look.reduce);
        moving |= row.cardBorder.advance(fast, look.reduce);
        moving |= row.position.advance(fast, look.reduce || dragging == i);

        const float alpha = row.reveal.current;
        row.root->setOpacity(alpha);
        row.card->setOpacity(f.enabled ? 1.f : .3f);
        place(*row.root, -(1.f - alpha) * 8.f, row.localY, kContentW - 16.f, row.height);
        place(*row.card, 0.f, 0.f, width, cardH);
        const Color baseFill = isChoice ? fieldColor : look.face;
        row.card->setFill(lerpColor(baseFill, look.hoverFill, row.hover.current));
        row.card->setBorder(look.accent, row.cardBorder.current);

        // Crescent restore-default button tucked behind card right edge.
        const float resetW = 28.f + rRadius;
        const bool resetVisible = row.revert.current > 0.001f;
        row.reset->setVisible(resetVisible);
        if (resetVisible) {
            row.reset->setFill(lerpColor(resetColor, resetHover, row.emphasis.current));
            place(*row.reset, width - resetW + row.revert.current * 28.f, 0.f, resetW, resetH);
            row.reset->setTransformOrigin(rRadius + 14.f, resetH * 0.5f);
            row.reset->setScale(1.f - 0.015f * row.resetPressed.current);
            row.undo->setPosition(rRadius + 7.f, round((resetH - 14.f) * 0.5f));
            row.undo->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.accent, row.emphasis.current)));
            moving |= row.resetFlash.draw(0.f, 0.f, resetW, resetH);
        }

        const bool hasNote = !f.note.empty();
        const bool isPathErr =
            (f.key == "wallpaperPath" && !controls.wallpaperPathError.empty()) ||
            (f.key == "wallpaperDir" && !controls.wallpaperDirError.empty());
        const bool showWarn = (!f.enabled && hasNote) || isPathErr;
        row.note->setVisible(hasNote);
        row.warning->setVisible(showWarn);
        if (hasNote) {
            const float footerCenterY = row.height - 18.f;
            row.note->setText(f.note);
            row.note->setColor(isPathErr ? look.error : look.muted);
            row.warning->setColor(isPathErr ? look.error : warning);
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
        row.title->setMaxWidth(max(1.f, width - (row.tick.track ? trackWidth() + 46.f : row.control ? 86.f : 44.f)));
        row.title->setColor(f.kind == "toggle" ? look.ink : inactive);
        alignText(r, *row.title, 12.f, f.kind == "toggle" ? 22.f : 14.f);
        row.value->setVisible(f.kind != "toggle" && !row.field);
        if (row.value->visible() && val >= 0 && val < int(f.labels.size())) {
            row.value->setText(f.labels[size_t(val)]);
            row.value->setMaxWidth(max(1.f, width - (row.tick.track ? trackWidth() + 46.f : 44.f)));
            alignText(r, *row.value, 12.f, 35.f);
        }
        if (row.field) {
            const bool hasActions = bool(row.pathActions);
            const float fieldW = hasActions ? (width - 24.f) : (width - 36.f);
            place(*row.control, 12.f, hasActions ? 28.f : 30.f, fieldW, 38.f);
            row.control->setBorder(writing == i ? look.accent : look.hoverWash, writing == i ? 2.f : 1.f);
            place(*row.field, 0.f, 0.f, fieldW, 38.f);
            if (!f.labels.empty())
                row.field->setPlaceholder(f.labels[0]);
            if (writing != i && row.field->value() != f.text)
                row.field->setValue(f.text);
            row.field->layout(r);
            moving |= row.caret->draw(r, *row.field, look.ink);
            if (row.pathActions) {
                auto &pa = *row.pathActions;
                string metaTxt;
                if (f.key == "wallpaperPath" && !f.text.empty()) {
                    metaTxt = filesystem::path(f.text).filename().string();
                } else if (f.key == "wallpaperDir" && controls.wallpaperCatalog) {
                    if (controls.wallpaperCatalog->scanning())
                        metaTxt = "扫描中…";
                    else if (controls.wallpaperCatalog->loaded())
                        metaTxt = to_string(controls.wallpaperCatalog->entries().size()) + " 张";
                }
                pa.meta->setVisible(!metaTxt.empty());
                if (!metaTxt.empty()) {
                    pa.meta->setText(metaTxt);
                    pa.meta->setColor(look.muted);
                    pa.meta->setMaxWidth(max(40.f, width - 110.f));
                    pa.meta->measure(r);
                    pa.meta->setPosition(round(width - 12.f - pa.meta->width()),
                                         round(14.f - pa.meta->height() * 0.5f));
                }

                const float btnW = (fieldW - 6.f) * 0.5f;
                const float btnH = 30.f;
                const Color baseBtn = actionSurface(look);
                const Color hoverOverlay = actionHoverVeil(look);
                const Color hoveredBtn = blendColor(baseBtn, withAlpha(hoverOverlay, 1.f), hoverOverlay.a);
                const bool busyPick = f.key == "wallpaperPath" ? controls.wallpaperFilePickerBusy
                                    : f.key == "screenshotDir" ? controls.screenshotDirPickerBusy
                                                               : controls.wallpaperDirPickerBusy;
                const float spinAngle =
                    look.reduce ? 0.f : fmod(float(micros() % 960000) / 960000.f, 1.f) * 2.f * numbers::pi_v<float>;
                for (int b = 0; b < 2; ++b) {
                    auto &btn = pa.buttons[size_t(b)];
                    const bool isBusy = (b == 0 && busyPick);
                    const bool isHover = !isBusy && hover == Hit{Part::ActionBtn, i, b};
                    const bool isPress = !isBusy && down == Hit{Part::ActionBtn, i, b};
                    btn.hover.target(isHover ? 1.f : 0.f);
                    btn.pressed.target(isPress ? 1.f : 0.f);
                    moving |= btn.hover.advance(fast, look.reduce);
                    moving |= btn.pressed.advance(fast, look.reduce);
                    const float bx = 12.f + float(b) * (btnW + 6.f);
                    place(*btn.bg, bx, 72.f, btnW, btnH);
                    btn.bg->setFill(lerpColor(baseBtn, hoveredBtn, btn.hover.current));
                    btn.bg->setTransformOrigin(btnW * 0.5f, btnH * 0.5f);
                    btn.bg->setScale(1.f - 0.015f * btn.pressed.current);
                    btn.bg->setOpacity(isBusy ? 0.72f : 1.f);
                    btn.lbl->setColor(look.ink);
                    btn.lbl->setMaxWidth(max(1.f, btnW - 30.f));
                    btn.lbl->measure(r);
                    const float groupW = 14.f + 6.f + btn.lbl->width();
                    const float gx = round((btnW - groupW) * 0.5f);
                    btn.icon->setVisible(!isBusy);
                    btn.spinner->setVisible(isBusy);
                    if (isBusy) {
                        place(*btn.spinner, gx, round((btnH - 14.f) * 0.5f), 14.f, 14.f);
                        btn.spinner->setRotation(spinAngle);
                        if (!look.reduce)
                            moving = true;
                    } else {
                        btn.icon->setPosition(gx, round((btnH - 14.f) * 0.5f));
                        btn.icon->setForegroundTint(fixedColorSpec(look.ink));
                    }
                    btn.lbl->setPosition(gx + 20.f, round((btnH - btn.lbl->height()) * 0.5f));
                    moving |= btn.flash.draw(0.f, 0.f, btnW, btnH);
                }
            }
        } else if (row.tick.track) {
            const float length = trackWidth();
            const float frac = unit(row.position.current / float(max(1, int(f.labels.size()) - 1)));
            place(*row.control, width - 24.f - length, 11.f, length, 30.f);
            row.control->setTransformOrigin(length * 0.5f, 15.f);
            const float center = 8.f + (length - 16.f) * frac;
            place(*row.tick.fill, 0.f, 0.f, center, 30.f);
            row.knobScale.target(dragging == i ? .985f : 1.f);
            moving |= row.knobScale.advance(fast, look.reduce);
            place(*row.knob, round(center) - 5.f, 0.f, 10.f, 30.f);
            row.knob->setTransformOrigin(5.f, 15.f);
            row.knob->setScale(row.knobScale.current);
            const float markerX = 8.f + (length - 16.f) * float(f.reset) / float(max(1, int(f.labels.size()) - 1));
            const bool same = val == f.reset;
            row.markerH.target(same ? 20.f : 6.f);
            moving |= row.markerH.advance(fast, look.reduce);
            const float mh = row.markerH.current;
            row.marker->setVisible(f.reset >= 0);
            row.marker->setFill((!same && look.light)
                                    ? withAlpha(look.ink, .42f)
                                    : withAlpha(readableTextColorForBackground(look.accent), .88f));
            row.marker->setRadius(min(2.f, mh * 0.5f));
            place(*row.marker, markerX - 2.f, (30.f - mh) * 0.5f, 4.f, mh);
            moving |= row.tick.draw(row.flash, look, look.reduce);
        } else if (row.control) {
            place(*row.control, width - 68.f, 12.f, ui_controls::kSwitchTrackW, ui_controls::kSwitchTrackH);
            row.control->setTransformOrigin(ui_controls::kSwitchTrackW * 0.5f, ui_controls::kSwitchTrackH * 0.5f);
            row.control->setScale(1.f - 0.015f * row.pressed.current);
            row.control->setFill(lerpColor(off, look.accent, row.position.current));
            row.control->setBorder(withAlpha(look.accent, max(row.hover.current, row.position.current)), 1.5f);
            if (row.knob) {
                row.knob->setFill(lerpColor(look.muted, look.onPrimary, row.position.current));
                place(*row.knob, ui_controls::switchKnobX(0.f, row.position.current), 3.f,
                      ui_controls::kSwitchKnobSz, ui_controls::kSwitchKnobSz);
            }
            moving |= row.flash.draw(width - 68.f, 12.f, ui_controls::kSwitchTrackW, ui_controls::kSwitchTrackH);
        } else {
            const bool openHere = isChoice && dropdown == i;
            if (row.arrow) {
                row.arrow->setVisible(!openHere);
                row.arrow->setPosition(width - 28.f, 18.f);
            }
            if (row.arrowUp) {
                row.arrowUp->setVisible(openHere);
                row.arrowUp->setPosition(width - 28.f, 18.f);
            }
            moving |= row.flash.draw(0.f, 0.f, width, cardH);
        }
        return moving;
    }

    bool drawMenu(Renderer &r) {
        if (!menu || !menu->visible() || activeMenuRow < 0 || activeMenuRow >= int(rows.size()))
            return false;
        bool moving = false;
        const auto &row = rows[size_t(activeMenuRow)];
        const auto &f = model.rows[size_t(activeMenuRow)];
        const float mw = kContentW - 44.f;
        const float mh = menuReveal.current * activeMenuTargetHeight;
        const Color hoverTransparent = withAlpha(menuHover, 0.f);
        const Color activeVeil = primaryHoverVeil(look);
        const Color activeHoverFill = blendColor(look.accent, withAlpha(activeVeil, 1.f), activeVeil.a);
        for (int n = 0; n < menuLimit; ++n) {
            auto &choice = choices[size_t(n)];
            choice.face->setVisible(n < menuCount);
            if (n >= menuCount)
                continue;
            const int k = firstOption + n;
            const bool isCurrent = k == f.value;
            choice.hover.target((dropdown >= 0 && k == highlighted) ? 1.f : 0.f);
            moving |= choice.hover.advance(fast, look.reduce);
            choice.face->setFill(isCurrent ? blendColor(look.accent, activeHoverFill, choice.hover.current)
                                           : lerpColor(hoverTransparent, menuHover, choice.hover.current));
            place(*choice.face, menuPadding, menuPadding + float(n) * menuPitch, max(0.f, mw - menuPadding * 2.f),
                  menuPitch);
            choice.text->setText(f.labels[size_t(k)]);
            choice.text->setFontWeight(isCurrent ? FontWeight::SemiBold : FontWeight::Normal);
            choice.text->setColor(isCurrent ? readableTextColorForBackground(look.accent) : look.ink);
            choice.text->setMaxWidth(max(1.f, mw - menuPadding * 2.f - 30.f));
            alignText(r, *choice.text, 15.f, menuPitch * 0.5f);
            moving |= choice.flash.draw(0.f, 0.f, max(0.f, mw - menuPadding * 2.f), menuPitch);
        }
        place(*menu, 8.f, row.absY + choiceHeaderHeight + menuGap, mw, mh);
        menu->setBorder(look.accent, menuReveal.current > 0.05f ? 2.f : 0.f);
        menu->setOpacity(menuReveal.current);
        return moving;
    }

    float layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, string_view foldedQuery, bool &moving) {
        ensureMounted(host, r);
        if (pageRoot)
            pageRoot->setVisible(true);
        lastViewH = viewH;
        lastScrollY = scrollY;
        lastTopChromeH = shell.topChromeHeight();
        lastContentX = shell.contentNode() ? shell.contentNode()->x() : 0.f;

        if (activeMenuRow >= 0) {
            const bool menuAnim = menuReveal.advance(medium, look.reduce);
            moving |= menuAnim;
            if (dropdown < 0 && !menuAnim && menuReveal.current <= 0.001f) {
                activeMenuRow = -1;
                activeMenuTargetHeight = 0.f;
                if (menu)
                    menu->setVisible(false);
            }
        }

        const bool queryChanged = foldedQuery != lastQuery;
        if (queryChanged) {
            lastQuery = string(foldedQuery);
            dropdown = activeMenuRow = selected = dragging = -1;
            activeMenuTargetHeight = 0.f;
            menuReveal.jump(0.f);
            if (menu)
                menu->setVisible(false);
        }

        const bool filtering = !foldedQuery.empty();
        const auto &order = shell.sectionOrder(pageIdx);
        vector<int> orderedGroups;
        orderedGroups.reserve(sections.size());
        for (const auto &k : order)
            if (const int g = groupIndexFor(k); g >= 0)
                orderedGroups.push_back(g);
        for (int g = 0; g < int(sections.size()); ++g)
            if (ranges::find(orderedGroups, g) == orderedGroups.end())
                orderedGroups.push_back(g);

        float y = 0.f;
        vector<SectionMetric> metrics;
        const float localX = mouseX >= 0.f ? (mouseX - lastContentX) : -1.f;
        const Hit hover = hitContent(localX, mouseY);

        for (int g : orderedGroups) {
            auto &sec = sections[size_t(g)];
            const bool entireSec = !filtering || fold(model.sections[size_t(g)]).contains(foldedQuery);
            int matchedRows = 0;
            int changedCnt = 0;
            float localY = 0.f;

            for (int i = 0; i < int(rows.size()); ++i) {
                const auto &f = model.rows[size_t(i)];
                if (f.group != g)
                    continue;
                if (f.changed && f.reset >= 0)
                    ++changedCnt;
                auto &row = rows[size_t(i)];
                const bool matches = entireSec || rowMatchesQuery(f, foldedQuery);
                if (matches && !row.shown && !snap)
                    row.reveal.jump(0.f);
                row.shown = matches;
                if (!matches) {
                    if (row.root)
                        row.root->setVisible(false);
                    continue;
                }
                ++matchedRows;
                row.localY = localY;
                if (f.kind == "cards") {
                    row.baseHeight = row.height = cardsHeight(f);
                } else if (f.kind == "wallpaperPreview") {
                    row.baseHeight = row.height = wallpaperPreviewHeight;
                } else {
                    row.baseHeight = f.kind == "toggle" ? 44.f
                                     : isPathActionRow(f) ? 112.f
                                     : f.kind == "text" ? 78.f
                                                        : choiceHeaderHeight;
                    const float menuExtra = (i == activeMenuRow && menuReveal.current > 0.f)
                                                ? (menuGap + activeMenuTargetHeight + menuBottomGap) * menuReveal.current
                                                : 0.f;
                    const float footerExtra = f.note.empty() ? 0.f : 30.f;
                    row.height = row.baseHeight + menuExtra + footerExtra;
                }
                localY += row.height + 8.f;
            }
            if (localY > 0.f)
                localY -= 8.f;

            sec.changedCount = changedCnt;
            sec.visible = matchedRows > 0;
            if (filtering)
                shell.setSectionSearchMatched(pageIdx, sec.key, sec.visible);

            if (!sec.visible) {
                sec.root->setVisible(false);
                continue;
            }
            sec.root->setVisible(true);
            sec.y = y;
            sec.bodyContentH = localY;

            const bool expanded = shell.isSectionExpanded(pageIdx, sec.key);
            const float openFrac = shell.sectionOpenFrac(pageIdx, sec.key);
            const float chevFrac = shell.sectionChevronFrac(pageIdx, sec.key);
            const bool isDragging = shell.isDraggingSection(pageIdx, sec.key);
            const float fullDrawerH = localY > 0.f ? (localY + 18.f) : 0.f;
            const float drawerH = round(fullDrawerH * clamp(openFrac, 0.f, 1.f));
            sec.totalH = kSectionHeaderH + drawerH;

            place(*sec.root, 0.f, sec.y, kSectionSurfaceW, sec.totalH);
            sec.root->setZIndex(isDragging ? 20 : 1);
            sec.root->setOpacity(isDragging ? 0.94f : 1.f);

            const bool hdrHover = (hover.part == Part::Header || hover.part == Part::HeaderGrip) && hover.id == g;
            sec.headerHover.target(hdrHover ? 1.f : 0.f);
            moving |= sec.headerHover.advance(fast, look.reduce);
            long long flashStart = shell.sectionFlashStart(pageIdx, sec.key);
            shell.syncRetainedSectionHeader(r, sec.header, model.sections[size_t(g)], {}, nullopt, openFrac,
                                            isDragging, sec.headerHover.current, chevFrac, flashStart, sec.totalH,
                                            moving);
            if (!flashStart)
                shell.clearSectionFlash(pageIdx, sec.key);

            const float clampedOpen = clamp(openFrac, 0.f, 1.f);
            place(*sec.drawer, 0.f, kSectionHeaderH, kSectionSurfaceW, drawerH);
            sec.drawer->setVisible(drawerH > 0.5f);
            sec.drawer->setOpacity(look.reduce ? 1.f : min(1.f, clampedOpen / 0.40f));
            place(*sec.body, 8.f, round(8.f - (1.f - clampedOpen) * 10.f), kContentW - 16.f, localY);

            const float bodyAbsTop = sec.y + kSectionHeaderH + 8.f;
            for (int i = 0; i < int(rows.size()); ++i) {
                if (model.rows[size_t(i)].group != g)
                    continue;
                rows[size_t(i)].absY = bodyAbsTop + rows[size_t(i)].localY;
                if (drawerH > 0.5f)
                    moving |= drawRow(r, i, *sec.body, hover);
                else if (rows[size_t(i)].root)
                    rows[size_t(i)].root->setVisible(false);
            }

            metrics.push_back({sec.key, expanded, sec.y, sec.y + sec.totalH, sec.y + kSectionHeaderH * 0.5f});
            y += sec.totalH + kSectionGap;
        }

        shell.setSectionMetrics(std::move(metrics));

        if (snap) {
            for (auto &row : rows)
                row.reveal.jump(1.f);
            snap = false;
        }

        if (targetRow >= 0) {
            const int rIdx = exchange(targetRow, -1);
            selectRow(rIdx, true, true);
        }

        if (ensureMenuVisible && dropdown >= 0 && dropdown < int(rows.size())) {
            ensureMenuVisible = false;
            const auto &f = model.rows[size_t(dropdown)];
            const float fullExtra = menuGap + activeMenuTargetHeight + menuBottomGap;
            const float neededBottom =
                rows[size_t(dropdown)].absY + choiceHeaderHeight + fullExtra + (f.note.empty() ? 0.f : 30.f) + 8.f;
            if (neededBottom > shell.scrollTargetY() + viewH)
                shell.setScrollTarget(max(0.f, neededBottom - viewH), false);
        }

        moving |= drawMenu(r);

        const bool isEmpty = (y <= 0.5f);
        emptyLbl->setVisible(isEmpty);
        emptyHintLbl->setVisible(isEmpty);
        if (isEmpty) {
            const float cy = viewH * 0.5f;
            emptyLbl->setText(model.empty.empty() ? "无匹配项" : model.empty);
            alignText(r, *emptyLbl, kContentW * 0.5f, cy - 10.f, true);
            alignText(r, *emptyHintLbl, kContentW * 0.5f, cy + 10.f, true);
            return viewH;
        }
        return y;
    }

    bool handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) {
        using P = PointerEvent::Type;
        mouseX = e.sx;
        mouseY = e.sy;
        lastContentX = contentX;
        lastTopChromeH = topChromeH;
        lastViewH = viewH;

        const float localX = e.sx - contentX;
        const Hit at = hitContent(localX, e.sy);

        if (e.type == P::Motion) {
            if (dragging >= 0)
                draft = sliderAt(dragging, localX);
            if (at.part == Part::Option)
                highlighted = at.id;
            return dragging >= 0 || dropdown >= 0;
        }
        if (e.type != P::Button || e.button != BTN_LEFT)
            return false;

        if (e.pressed) {
            down = at;
            const bool isField = at.part == Part::Card && at.id >= 0 && at.id < int(rows.size()) &&
                                 rows[size_t(at.id)].field &&
                                 rows[size_t(at.id)].field->containsScenePoint(e.sx, e.sy);
            if (writing >= 0 && (!isField || at.id != writing))
                endEdit(true);
            if (isField) {
                activate(at.id);
                editingFieldPointer = true;
                shell.dispatcher().pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
                return true;
            }
            if (dropdown < 0)
                gestureRevision = model.revision;
            if (at.part == Part::HeaderGrip && at.id >= 0 && at.id < int(sections.size())) {
                shell.beginHeaderReorder(pageIdx, sections[size_t(at.id)].key, e.sy);
                return true;
            }
            if (at.part == Part::Slider) {
                const auto &f = model.rows[size_t(at.id)];
                const float frac = f.labels.size() > 1 ? float(f.value) / float(f.labels.size() - 1) : 0.f;
                const float knobX = trackXContent() + 8.f + (trackWidth() - 16.f) * frac;
                if (f.reset >= 0 && at.id == lastSliderClickRow && elapsed(lastSliderClickAt) <= 350.f &&
                    fabsf(localX - knobX) <= 14.f && fabsf(localX - lastSliderClickX) <= 14.f) {
                    if (gestureRevision == model.revision)
                        commit(at.id, -1);
                    lastSliderClickRow = -1;
                    dragging = -1;
                    down = {};
                    return true;
                }
                if (fabsf(localX - knobX) <= 14.f) {
                    lastSliderClickRow = at.id;
                    lastSliderClickAt = micros();
                    lastSliderClickX = localX;
                } else {
                    lastSliderClickRow = -1;
                }
                dragging = at.id;
                draft = sliderAt(dragging, localX);
                return true;
            }
            lastSliderClickRow = -1;
            return at.part != Part::None;
        }

        if (editingFieldPointer) {
            shell.dispatcher().pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
            editingFieldPointer = false;
            down = {};
            return true;
        }

        const Hit start = exchange(down, Hit{});
        if (dragging >= 0) {
            const int i = exchange(dragging, -1);
            if (gestureRevision == model.revision)
                commit(i, sliderAt(i, localX));
            return true;
        }
        if (at != start)
            return false;
        switch (at.part) {
        case Part::Header:
        case Part::HeaderGrip:
            if (at.id >= 0 && at.id < int(sections.size())) {
                const auto &sk = sections[size_t(at.id)].key;
                shell.setSectionExpanded(pageIdx, sk, !shell.isSectionExpanded(pageIdx, sk), true);
            }
            return true;
        case Part::Dismiss:
            if (dropdown >= 0 && dropdown < int(rows.size())) {
                const float hy = rows[size_t(dropdown)].absY + lastTopChromeH - lastScrollY;
                if (localX >= 8.f && localX < kContentW - 36.f && e.sy >= hy && e.sy < hy + choiceHeaderHeight &&
                    rows[size_t(dropdown)].root)
                    rows[size_t(dropdown)].flash.restart(look.reduce);
            }
            dismissMenu();
            return true;
        case Part::Option: {
            const int slot = at.id - firstOption;
            if (slot >= 0 && slot < menuCount)
                choices[size_t(slot)].flash.restart(look.reduce);
            if (gestureRevision == model.revision)
                commit(dropdown, at.id);
            dismissMenu();
            return true;
        }
        case Part::Reset:
            if (gestureRevision == model.revision)
                commit(at.id, -1);
            return true;
        case Part::Card:
            selected = -1;
            if (gestureRevision == model.revision)
                activate(at.id);
            return true;
        case Part::ActionBtn: {
            if (at.id < 0 || at.id >= int(model.rows.size()) || at.sub < 0 || at.sub > 1)
                return true;
            const auto &f = model.rows[size_t(at.id)];
            if (at.id < int(rows.size()) && rows[size_t(at.id)].pathActions)
                rows[size_t(at.id)].pathActions->buttons[size_t(at.sub)].flash.restart(look.reduce);
            if (at.sub == 0) {
                if (f.key == "wallpaperPath" && controls.onPickWallpaperFile)
                    controls.onPickWallpaperFile();
                else if (f.key == "wallpaperDir" && controls.onPickWallpaperDir)
                    controls.onPickWallpaperDir();
                else if (f.key == "screenshotDir" && controls.onPickScreenshotDir)
                    controls.onPickScreenshotDir();
            } else if (at.sub == 1) {
                if (f.key == "screenshotDir") {
                    controls.closeLeftSidebar(true);
                    if (controls.onScreenshotAction)
                        controls.onScreenshotAction("region", controls.leftSidebarTargetOutput());
                } else {
                    shell.selectPage("wallpaper");
                }
            }
            return true;
        }
        case Part::CardItem: {
            if (at.id < 0 || at.id >= int(model.rows.size()) || at.sub < 0)
                return true;
            const auto &f = model.rows[size_t(at.id)];
            if (at.sub >= int(f.cards.size()) || at.sub == f.value || gestureRevision != model.revision)
                return true;
            if (at.id < int(rows.size()) && at.sub < int(rows[size_t(at.id)].cards.size()))
                rows[size_t(at.id)].cards[size_t(at.sub)].flash.restart(look.reduce);
            commit(at.id, at.sub);
            return true;
        }
        default: return false;
        }
    }

    bool handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) {
        lastContentX = contentX;
        lastTopChromeH = topChromeH;
        if (dropdown >= 0) {
            const auto &f = model.rows[size_t(dropdown)];
            if (pointOverMenu(sx - contentX, sy) && int(f.labels.size()) > menuLimit) {
                firstOption = clamp(firstOption + (delta < 0.f ? -1 : 1), 0, max(0, int(f.labels.size()) - menuCount));
                return true;
            }
            dismissMenu();
        }
        return false;
    }

    bool handleKey(const KeyboardEvent &e) {
        const auto sym = e.sym;
        const bool enterKey = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
        if (writing >= 0) {
            if (e.pressed && rows[size_t(writing)].field && !rows[size_t(writing)].field->composing() && enterKey) {
                endEdit(true);
                return true;
            }
            return false;
        }
        if (dropdown >= 0) {
            if (!e.pressed)
                return true;
            const auto &f = model.rows[size_t(dropdown)];
            if (sym == XKB_KEY_Tab) {
                dismissMenu();
                return true;
            }
            if (enterKey || sym == XKB_KEY_space) {
                if (!e.repeat && gestureRevision == model.revision)
                    commit(dropdown, highlighted);
                dismissMenu();
                return true;
            }
            int n = highlighted;
            if (sym == XKB_KEY_Home) n = 0;
            else if (sym == XKB_KEY_End) n = int(f.labels.size()) - 1;
            else if (sym == XKB_KEY_Down) ++n;
            else if (sym == XKB_KEY_Up) --n;
            else if (sym == XKB_KEY_Page_Down) n += menuCount;
            else if (sym == XKB_KEY_Page_Up) n -= menuCount;
            else if (e.utf32 > 32 && e.utf32 < 127 && !(e.modifiers & KeyMod::Ctrl)) {
                if (elapsed(typedAt) > 900.f)
                    prefix.clear();
                typedAt = micros();
                prefix += g_ascii_tolower(char(e.utf32));
                auto match = ranges::find_if(f.labels, [&](const string &s) { return fold(s).starts_with(prefix); });
                if (match != f.labels.end())
                    n = int(match - f.labels.begin());
                else
                    prefix.clear();
            }
            highlighted = clamp(n, 0, max(0, int(f.labels.size()) - 1));
            firstOption = clamp(firstOption, max(0, highlighted - menuCount + 1),
                                min(highlighted, max(0, int(f.labels.size()) - menuCount)));
            return true;
        }
        if (!e.pressed)
            return false;
        if (sym == XKB_KEY_Down || sym == XKB_KEY_Up || sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab ||
            (enterKey && selected < 0 && shell.editorOwner() != SidebarShell::EditorOwner::TopSearch)) {
            const int step = (sym == XKB_KEY_Up || sym == XKB_KEY_ISO_Left_Tab ||
                              (sym == XKB_KEY_Tab && (e.modifiers & KeyMod::Shift)))
                                 ? -1
                                 : 1;
            const int count = int(rows.size());
            int n = selected < 0 ? (step == 1 ? -1 : count) : selected;
            for (int k = 0; k < count; ++k) {
                n = (n + count + step) % count;
                if (rows[size_t(n)].shown && model.rows[size_t(n)].enabled) {
                    selectRow(n);
                    return true;
                }
            }
        }
        if (selected >= 0 && selected < int(model.rows.size())) {
            const auto &f = model.rows[size_t(selected)];
            if (enterKey || (sym == XKB_KEY_space && shell.editorOwner() != SidebarShell::EditorOwner::TopSearch)) {
                if (!e.repeat)
                    activate(selected);
                return true;
            }
            if (sym == XKB_KEY_Delete && f.reset >= 0 && f.changed) {
                commit(selected, -1);
                return true;
            }
            if (f.kind == "slider" && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
                commit(selected, clamp(f.value + (sym == XKB_KEY_Right ? 1 : -1), 0, int(f.labels.size()) - 1));
                return true;
            }
        }
        return false;
    }
};

// --- SettingsPage Public API ---

SettingsPage::SettingsPage(SidebarShell &shell, Controls &controls, const AppIndex &apps, int pageIndex)
    : d(make_unique<Impl>(shell, controls, apps, pageIndex)) {}
SettingsPage::~SettingsPage() = default;

vector<SubSectionDef> SettingsPage::defaultSubSections() const {
    vector<SubSectionDef> out;
    const char *fallbackIcons[] = {"settings.svg", "podium.svg", "bell.svg", "control-center.svg", "power.svg",
                                   "widget-add.svg", "screenshot.svg"};
    const int n = int(d->model.sections.size());
    out.reserve(size_t(n));
    for (int g = 0; g < n; ++g) {
        const string icon = g < int(d->model.icons.size()) && !d->model.icons[size_t(g)].empty()
                                ? ("icons/" + d->model.icons[size_t(g)])
                                : (g < 7 ? (string("icons/") + fallbackIcons[g]) : string("icons/settings.svg"));
        out.push_back({d->sectionKeyFor(g), d->model.sections[size_t(g)], icon});
    }
    return out;
}

float SettingsPage::layoutAndDraw(Node &host, Renderer &r, float viewH, float scrollY, string_view foldedQuery,
                                  bool &moving) {
    return d->layoutAndDraw(host, r, viewH, scrollY, foldedQuery, moving);
}

void SettingsPage::hide() {
    if (d->writing >= 0)
        d->endEdit(false);
    if (d->dropdown >= 0)
        d->dismissMenu();
    if (d->pageRoot)
        d->pageRoot->setVisible(false);
}

void SettingsPage::refresh() {
    d->syncColorsFromModel();
    if (d->writing >= 0 && d->writing < int(d->model.rows.size())) {
        const auto &field = d->model.rows[size_t(d->writing)];
        if (field.enabled && field.changedAt <= d->editRevision)
            d->editRevision = d->model.revision;
        else
            d->endEdit(false);
    }
    const int active = d->dropdown >= 0 ? d->dropdown : d->dragging;
    if (active >= 0 && active < int(d->model.rows.size()) && d->model.rows[size_t(active)].changedAt <= d->gestureRevision) {
        d->gestureRevision = d->model.revision;
        return;
    }
    d->dragging = -1;
    d->down = {};
    if (d->dropdown >= 0)
        d->dismissMenu();
}

void SettingsPage::onLookChanged(const SidebarColors &) { d->syncColorsFromModel(); }

void SettingsPage::onOpen(int targetRow) {
    d->syncColorsFromModel();
    d->targetRow = targetRow;
    d->selected = d->dragging = d->dropdown = d->activeMenuRow = d->writing = d->lastSliderClickRow = -1;
    d->activeMenuTargetHeight = 0.f;
    d->ensureMenuVisible = false;
    d->menuReveal.jump(0.f);
    if (d->menu)
        d->menu->setVisible(false);
    d->snap = true;
    if (targetRow >= 0 && targetRow < int(d->model.rows.size())) {
        const int g = d->model.rows[size_t(targetRow)].group;
        if (g >= 0 && g < int(d->model.sections.size()))
            d->shell.ensureSectionExpanded(d->pageIdx, d->sectionKeyFor(g), false);
    }
    if (d->controls.onPreferencesOpened)
        d->controls.onPreferencesOpened();
}

void SettingsPage::onClose() {
    if (d->writing >= 0)
        d->endEdit(false);
    d->dragging = -1;
    d->down = {};
    if (d->dropdown >= 0)
        d->dismissMenu();
}

void SettingsPage::onSectionCollapsed(string_view secKey) {
    const int g = d->groupIndexFor(secKey);
    if (g < 0)
        return;
    if (d->dropdown >= 0 && d->dropdown < int(d->model.rows.size()) && d->model.rows[size_t(d->dropdown)].group == g)
        d->dismissMenu();
    if (d->writing >= 0 && d->writing < int(d->model.rows.size()) && d->model.rows[size_t(d->writing)].group == g)
        d->endEdit(true);
}

void SettingsPage::focusRow(int rowIndex) {
    if (rowIndex < 0 || rowIndex >= int(d->model.rows.size()))
        return;
    d->targetRow = rowIndex;
    const int g = d->model.rows[size_t(rowIndex)].group;
    if (g >= 0 && g < int(d->model.sections.size()))
        d->shell.ensureSectionExpanded(d->pageIdx, d->sectionKeyFor(g), false);
    d->shell.markDirty();
}

vector<SearchHit> SettingsPage::searchHits(string_view foldedQuery) const {
    vector<SearchHit> out;
    if (foldedQuery.empty())
        return out;
    for (int i = 0; i < int(d->model.rows.size()); ++i) {
        const auto &f = d->model.rows[size_t(i)];
        if (f.group < 0 || f.group >= int(d->model.sections.size()))
            continue;
        const bool secMatch = fold(d->model.sections[size_t(f.group)]).contains(foldedQuery);
        if (!secMatch && !rowMatchesQuery(f, foldedQuery))
            continue;
        string state;
        if (f.kind == "toggle")
            state = f.value ? "已开启" : "已关闭";
        else if (f.kind == "text")
            state = f.text;
        else if (f.value >= 0 && f.value < int(f.labels.size()))
            state = f.labels[size_t(f.value)];
        const string icon = f.group < int(d->model.icons.size()) && !d->model.icons[size_t(f.group)].empty()
                                ? ("icons/" + d->model.icons[size_t(f.group)])
                                : "icons/settings.svg";
        out.push_back({.pageIdx = d->pageIdx,
                       .sectionKey = d->sectionKeyFor(f.group),
                       .itemKey = f.key,
                       .rowIndex = i,
                       .title = f.title,
                       .subtitle = d->model.sections[size_t(f.group)],
                       .stateText = std::move(state),
                       .iconRel = icon,
                       .accentState = f.changed});
    }
    return out;
}

bool SettingsPage::handlePointer(const PointerEvent &e, float contentX, float topChromeH, float viewH) {
    return d->handlePointer(e, contentX, topChromeH, viewH);
}

bool SettingsPage::handleWheel(float delta, float sx, float sy, float contentX, float topChromeH) {
    return d->handleWheel(delta, sx, sy, contentX, topChromeH);
}

bool SettingsPage::handleKey(const KeyboardEvent &e) { return d->handleKey(e); }

void SettingsPage::onPointerLeave() {
    d->mouseX = d->mouseY = -1.f;
    d->down = {};
    d->dragging = -1;
    d->editingFieldPointer = false;
}

bool SettingsPage::hasInlineEditor() const { return d->writing >= 0; }
bool SettingsPage::hasDropdownOpen() const { return d->dropdown >= 0; }
void SettingsPage::exitInlineEditor() { d->endEdit(false); }
void SettingsPage::dismissDropdown() { d->dismissMenu(); }

} // namespace sidebar
