#include "style.h"
#include "config_store.h"
#include "confirmation.h"
#include "launcher_motion.h"
#include "launcher_prime.h"
#include "preferences.h"
#include "screen_corners.h"
#include "session_actions.h"
#include "editor_feedback.h"
#include "clip_preview.h"
#include "clip_taxonomy.h"
#include "render/core/image_decoder.h"
#include "core/ui_phase.h"
#include "render/render_context.h"
#include "render/core/texture_manager.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/ring.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_list_view.h"
#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <sys/resource.h>
#include <time.h>

using namespace std;
using namespace lazer;

void LayerShell::onGlobal(wl_registry *registry, uint32_t name, string_view interface, uint32_t version) {
    if (interface == zwlr_layer_shell_v1_interface.name && !shell)
        shell = static_cast<zwlr_layer_shell_v1 *>(
            wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, min(4u, version)));
}
void LayerShell::releaseGlobals() {
    if (shell)
        zwlr_layer_shell_v1_destroy(shell);
    shell = nullptr;
}

namespace {
// WaveSurfaceLogic.js, MotionTokens.qml and the fixed LazerTheme palette.
constexpr float pi = numbers::pi_v<float>;
constexpr float pitch = 72, rowHeight = 64, resultsY = 134, headerHeight = 56;
constexpr float pasteColW = 28.f;
constexpr float activeBadgeW = 36, activeBadgeH = 20, activeBadgeY = (rowHeight - activeBadgeH) / 2;
constexpr const char *chips[] = {"全部", "游戏", "开发", "图形", "媒体", "网络", "办公", "系统", "工具", "其他"};
constexpr const char *navIcons[] = {"apps.svg", "clipboard.svg", "keyboard.svg"};
constexpr const char *navTitles[] = {"应用", "剪贴板", "快捷键"};
constexpr const char *prefixes[] = {"", ">clip ", ">key "};

// LauncherLogic.parseQuery: the prefix is editable, not a decoration.
pair<Sources::Mode, string> parseQuery(const string &value) {
    auto body = value.c_str();
    while (*body && (g_unichar_isspace(g_utf8_get_char(body)) || g_utf8_get_char(body) == 0xfeff))
        body = g_utf8_next_char(body);
    for (auto mode : {Sources::Clipboard, Sources::Shortcuts}) {
        const auto bytes = strlen(prefixes[mode]);
        if (g_ascii_strncasecmp(body, prefixes[mode], bytes) == 0)
            return {mode, normalizedText(body + bytes)};
    }
    return {Sources::Apps, normalizedText(body)};
}

struct Row : Node {
    Box *cardFace = box(*this, card, cardRadius), *highlight = box(*this, selectedFill, cardRadius);
    Box *hover = box(*this, actionHoverVeil({}), cardRadius), *strip = box(*this, railInk, cardRadius);
    Box *activeMark = box(*this, accent, 1.5f);
    Box *activeBadge = box(*this, withAlpha(accent, 0.16f), 4);
    Label *activeLabel = label(*activeBadge, "当前", 10, accent, FontWeight::SemiBold);
    Box *pasteBtn = box(*this, transparent, 0);
    Image *pasteIcon = nullptr;
    Label *name = label(*this, "", titleSize, ink, FontWeight::SemiBold),
          *description = label(*this, "", subtitleSize, muted);
    Image *icon = child<Image>(*this);
    Tween hoverLevel, pressLevel, pasteHover;
    lazer::Pulse pasteFlash;
    float displayedY = 0, alpha = 0;
    string boundId;
    string source;
    size_t index = 0;
    bool pending = false;
    bool isClip = false, isCurrent = false;
    lazer::Look cachedLook{};
    explicit Row(const lazer::Look &look = {}) {
        pasteBtn->setRadii({0.f, cardRadius, cardRadius, 0.f});
        pasteBtn->setOpacity(0.f);
        recolor(look);
        pasteFlash.mount(*this, look, cardRadius);
        icon->setTransformOrigin(14, 14);
        place(*strip, 0, 0, 40, rowHeight);
        place(*activeMark, 0, 10, 3, rowHeight - 20);
        place(*icon, 6, 18, 28, 28);
        activeMark->setVisible(false);
        activeBadge->setVisible(false);
        pasteBtn->setVisible(false);
    }
    void recolor(const lazer::Look &look) {
        cachedLook = look;
        cardFace->setFill(look.face);
        hover->setFill(actionHoverVeil(look));
        highlight->setFill(look.selectedFill);
        strip->setFill(look.railInk);
        activeMark->setFill(look.accent);
        activeBadge->setFill(withAlpha(look.accent, 0.16f));
        activeBadge->setBorder(withAlpha(look.accent, 0.45f), 1.f);
        activeLabel->setColor(look.accent);
        pasteBtn->setFill(look.hoverWash);
        if (pasteIcon)
            pasteIcon->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.ink, pasteHover.current)));
        pasteFlash.recolor(look, cardRadius);
        name->setColor(look.ink);
        description->setColor(look.muted);
    }
    void assign(Renderer &r, const App &app, float w, bool clipMode = false) {
        const bool rebound = boundId != app.id;
        if (rebound) {
            boundId = app.id;
            hoverLevel.jump(0);
            pressLevel.jump(0);
            pasteHover.jump(0);
        }
        isClip = clipMode;
        isCurrent = clipMode && app.clipCurrent;
        for (auto b : {cardFace, hover, highlight})
            place(*b, 0, 0, w, rowHeight);

        const float rightReserve = clipMode ? (isCurrent ? pasteColW + activeBadgeW + 18.f : pasteColW + 10.f) : 12.f;
        name->setText(app.title);
        description->setText(app.comment);
        for (auto l : {name, description}) {
            l->setMaxWidth(max(1.f, w - 52.f - rightReserve));
            l->measure(r);
        }
        activeMark->setVisible(isCurrent);
        activeBadge->setVisible(isCurrent);
        pasteBtn->setVisible(clipMode);
        if (clipMode) {
            if (!pasteIcon)
                pasteIcon = svg(*this, r, "clipboard.svg", 14.f, cachedLook.muted);
            place(*pasteBtn, w - pasteColW, 0.f, pasteColW, rowHeight);
            pasteIcon->setVisible(true);
            pasteIcon->setPosition(round(w - 21.f), round(rowHeight * 0.5f - 7.f));
            pasteIcon->setForegroundTint(
                fixedColorSpec(lerpColor(cachedLook.muted, cachedLook.ink, pasteHover.current)));
        } else if (pasteIcon) {
            pasteIcon->setVisible(false);
        }
        if (isCurrent) {
            place(*activeBadge, w - pasteColW - 8.f - activeBadgeW, activeBadgeY,
                  activeBadgeW, activeBadgeH);
            alignText(r, *activeLabel, activeBadgeW / 2, activeBadgeH / 2, true);
        }
        // Pango's row box carries more leading than Quick's Text. Keep
        // the ink baselines aligned, including recycled single-line rows.
        const float titleY = app.comment.empty() ? round((rowHeight - name->height()) / 2) : 12;
        name->setPosition(52, titleY - 1);
        description->setPosition(52, titleY + name->height());
        description->setVisible(!app.comment.empty());
        if (app.icon.empty() && !app.info) {
            // A text clip has an empty rail, not the application fallback.
            if (rebound || !source.empty())
                icon->clear(r);
            source.clear();
            pending = false;
            icon->setVisible(icon->hasImage());
            return;
        }
        icon->setVisible(true);
        place(*icon, 6, 18, 28, 28);
        if (source != app.icon || icon->sourcePath().empty()) {
            source = app.icon;
            icon->clear(r);
            pending = true;
        }
    }
    void setThumbnail(Renderer &r, const Sources::Preview &data) {
        if (data.id != boundId || data.thumbnail.empty() || icon->hasImage())
            return;
        place(*icon, 2, 6, 36, 52);
        icon->setFit(ImageFit::Contain);
        icon->setVisible(icon->setSourceRaw(r, data.thumbnail.data(), data.thumbnail.size(),
                                             data.thumbWidth, data.thumbHeight, data.thumbWidth * 4, PixmapFormat::RGBA));
    }
    void load(Renderer &r) {
        static const auto fallback = iconRoot() + "/apps.svg";
        if (pending) {
            pending = false;
            icon->setSourceFile(r, source.empty() ? fallback : source, {.targetSize = 28});
        }
        if (icon->loadState() == ImageLoadState::Failed && icon->sourcePath() != fallback)
            icon->setSourceFile(r, fallback, {.targetSize = 28});
    }
};
// The adapter owns the slot; its visual can finish folding elsewhere.
struct Slot : Node {
    Row *face = nullptr;
    Row *painted() const { return parent()->visible() ? face : nullptr; }
};
struct Chip {
    Image *icon = nullptr;
    Label *title = nullptr, *count = nullptr;
    Box *highlight = nullptr;
    float x = 0, w = 0;
    Tween hover;
    lazer::Pulse flash;
    Node *content = nullptr;
    Tween press, emphasis, dim, number, center;
    int shown = -1;

    // SegmentedTabBar hands over the painted count and label centre
    // on a recount. Don't measure text again on an unchanged frame.
    void layout(Renderer &r, int total, bool active, const lazer::Look &look) {
        title->setFontWeight(active ? FontWeight::SemiBold : FontWeight::Normal);
        count->setFontWeight(active ? FontWeight::Bold : FontWeight::Normal);
        count->setColor(active ? look.accent : look.muted);
        count->setVisible(total > 0);
        if (shown < 0 || look.reduce) {
            number.jump(total);
            emphasis.jump(active);
            dim.jump(active || total ? 1 : .3f);
        }
        number.target(total);
        dim.target(active || total ? 1 : .3f);
        place(*highlight, x, 42, w, 24);
        place(*content, x, 42, w, 24);
        alignText(r, *title, icon->visible() ? 18 : 0, 11);
        icon->setPosition(0, 5);
        updateCount(r, true, look.reduce);
    }
    void updateCount(Renderer &r, bool layoutChanged, bool reduced) {
        int value = lround(number.current);
        if (!layoutChanged && value == shown)
            return;
        count->setText(to_string(value));
        const float labelWidth = (icon->visible() ? 18 : 0) + title->width();
        alignText(r, *count, labelWidth + 4, 11);
        float width = labelWidth + (count->visible() ? count->width() + 4 : 0);
        float at = round((w - width) / 2);
        if (shown < 0 || reduced)
            center.jump(at);
        center.target(at);
        shown = value;
    }
    bool paint(Renderer &r, const lazer::Look &look, bool active, bool over, bool down) {
        hover.target(over && !active);
        press.target(down);
        emphasis.target(over || active);
        bool moving = false;
        for (auto tween : {&hover, &press, &dim, &emphasis})
            moving |= tween->advance(fast, look.reduce);
        if (number.current != number.to) {
            float left = 1 - unit(elapsed(number.start) / lazer::slow);
            number.current = lerp(number.to, number.from, left * left * left);
            moving |= left > 0;
            updateCount(r, false, look.reduce);
        }
        moving |= center.advance(lazer::slow, look.reduce);
        highlight->setOpacity(hover.current);
        content->setOpacity(dim.current);
        content->setScale(1 - .015f * press.current);
        content->setTranslate(center.current, 0);
        content->setTransformOrigin(w / 2 - center.current, 12);
        icon->setForegroundTint(fixedColorSpec(lerpColor(look.muted, look.accent, emphasis.current)));
        title->setColor(lerpColor(look.inactive, look.ink, emphasis.current));
        return flash.draw(x, 42, w, 24) || moving;
    }
};
} // namespace

// Only application metadata is shared between openings. Every seat, animation,
// query and virtual row belongs to one layer-surface lifetime.
class Scene final : public VirtualListAdapter, public lazer::Look {
  public:
    Panel &panel;
    TextInputService &ime;
    AppIndex &index;
    Sources &sources;
    vector<App> otherRows;
    vector<string> shortcutBuckets;
    int chipCount() const { return apps() ? 10 : sources.mode == Sources::Clipboard ? 7 : int(shortcutBuckets.size()) + 1; }
    bool apps() const { return sources.mode == Sources::Apps; }
    bool loaded() const { return apps() ? index.loaded : !sources.loading; }
    bool failed() const { return apps() ? index.failed : !sources.error.empty(); }
    Node root;
    launcher::TextPrimer primer;
    Confirmation cover;
    string coverAction, coverToken;
    float insetHeight = 0, topOffset = 0;
    InputDispatcher dispatch;
    unique_ptr<PreferencesPage> preferences;
    bool inPreferences = false;
    string previousResult;
    Node *viewport = child<Node>(root);
    CornerWedgeNode *screenCorners[4]{};
    Box *bands[4]{};
    Box *body = nullptr, *header = nullptr, *rail = nullptr, *query = nullptr, *tabMark = nullptr, *railMark = nullptr,
        *activeNav = nullptr;
    Label *title = nullptr, *subtitle = nullptr, *closeText = nullptr, *status = nullptr, *retryText = nullptr;
    int navCount() const { return 3; }
    Image *logo = nullptr, *navIcon[3]{}, *chevron = nullptr;
    Label *navLabel[3]{};
    Box *navWash[3]{};
    Tween navHover[3], navY;
    Chip tabs[10]{};
    Box *retry = nullptr, *closeWash = nullptr;
    Input *editor = nullptr;
    EditorFeedback editingFx;
    launcher::ClipPreview preview;
    uint64_t listRevision = 0;
    bool selectingText = false;
    Node *spinner = nullptr;
    Box *plate = nullptr;
    Ring *arc = nullptr;
    Node *resultClip = nullptr;
    Node *focusClip = nullptr;
    VirtualListView *list = nullptr;
    Box *focusFrame = nullptr;
    vector<Slot *> pool;
    vector<App *> matches;
    int counts[10]{}, selected = 0, category = 0;
    float baseBody = 0, baseWave = 0, progress = 0, wave = 0, w = 0, h = 0, railW = 170;
    Tween sidebar, scroll, closeHover, frameFade;
    Spring selection{.spec = springCrisp};
    launcher::Trail tabTrail, railTrail;
    lazer::Pulse navFlash[3], closeFlash, collapseFlash, retryFlash;
    vector<launcher::Arrival> arrivals;
    // Only visible cards that lose their slot are retained for the fold.
    // They own no input, adapter indices, or references into the app index.
    struct Fold {
        Row *face;
        float target;
    };
    vector<Fold> folds;
    vector<unique_ptr<Node>> spares;
    long long foldStart = 0;
    Node *foldLayer = nullptr;
    bool firstFill = true, modeSwap = false;
    int arrivalMode = -1;
    Box *tabDivider = nullptr;
    float markLength = 0;
    bool moving = false, feedback = false, first = false, screen = false, settled = false, showRing = false,
         paintList = false;
    bool chromeDirty = true, activated = false, iconsLogged = false;
    long long started = 0, spinEnd = 0, edgeSince = 0;
    struct Fling {
        App item;
        long long start = 0;
        float x = 0, y = 0, width = 0, velocity = 0;
        int index = -1;
        bool selected = false;
        Row *ghost = nullptr;
        lazer::Pulse flash;
    } fling;
    bool rebounding = false;
    float scrollDuration = scrollMs;
    size_t bound = 0, iconsReady = 0;

    // Only the opening samples are timed. A paint-only invalidation can
    // bypass prepare(), so discard its measurements after every swap.
    struct ThreadSample {
        long long cpu;
        long minor, major, voluntary, involuntary;
        static ThreadSample read() {
            rusage usage{};
            getrusage(RUSAGE_THREAD, &usage);
            timespec t{};
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
            return {t.tv_sec * 1000000LL + t.tv_nsec / 1000, usage.ru_minflt, usage.ru_majflt,
                    usage.ru_nvcsw, usage.ru_nivcsw};
        }
        void add(ThreadSample delta) {
            cpu += delta.cpu;
            minor += delta.minor;
            major += delta.major;
            voluntary += delta.voluntary;
            involuntary += delta.involuntary;
        }
        ThreadSample operator-(ThreadSample from) const {
            return {cpu - from.cpu, minor - from.minor, major - from.major,
                    voluntary - from.voluntary, involuntary - from.involuntary};
        }
    };
    struct FrameCost {
        long long chrome = 0, editor = 0, list = 0, icons = 0, prepare = 0;
        ThreadSample layout{}, beforeSwap{};
    } cost;
    unsigned swaps = 0;
    const bool detailedTrace = g_getenv("AFLOAT_PERF_TRACE") != nullptr;
    const unsigned profileFrames = detailedTrace ? 32 : 8;
    bool profiling() const { return panel.open && swaps < profileFrames; }

    Scene(Panel &p, TextInputService &i, AppIndex &a, Sources &s, const lazer::Look &look)
        : Look(look), panel(p), ime(i), index(a), sources(s) {
        viewport->setClipChildren(true);
        for (int k = 0; k < 4; ++k) {
            bands[k] = box(*viewport, curtains[k]);
            bands[k]->setRotation(angles[k] * pi / 180);
        }
        body = box(*viewport, surface);
        header = box(*body, headerFill);
        title = label(*header, "启动器", 20, ink, FontWeight::Bold);
        subtitle = label(*header, "搜索应用", 12, inactive);
        closeWash = box(*header, actionHoverVeil(*this));
        closeText = label(*header, "x", 14, muted);
        rail = box(*body, railInk);
        for (int k = 0; k < navCount(); ++k)
            navWash[k] = box(*rail, actionHoverVeil(*this), 10);
        activeNav = box(*rail, selectedFill, 10);
        for (int k = 0; k < navCount(); ++k)
            navLabel[k] = label(*rail, navTitles[k], 14, k == 0 ? ink : inactive);
        query = box(*body, railInk);
        query->setClipChildren(true);
        editor = child<Input>(*query);
        editor->setFontSize(14);
        editor->setControlHeight(40);
        editingFx.mount(*editor, *query, *this);
        editor->setFrameVisible(false);
        editor->setClearButtonEnabled(false);
        editor->setOnChange([this](const string &value) {
            trace("input", "bytes=%zu loading=%d", value.size(), !loaded());
            auto mode = parseQuery(value).first;
            if (mode != sources.mode)
                switchMode(mode, true);
            else
                filter(true);
        });
        editor->setOnCompositionChange([](bool active) { trace("preedit", "active=%d", active); });
        for (int k = 0; k < 10; ++k) {
            auto &c = tabs[k];
            c.highlight = box(*query, actionHoverVeil(*this));
            c.content = child<Node>(*query);
            c.title = label(*c.content, chips[k], 12, muted);
            c.count = label(*c.content, "", 10, muted);
            c.count->setFontFamily("monospace");
        }
        preview.mount(*body, *this);
        resultClip = child<Node>(*body);
        resultClip->setClipChildren(true);
        list = child<VirtualListView>(*resultClip);
        foldLayer = child<Node>(*resultClip);
        focusClip = child<Node>(*body);
        focusClip->setClipChildren(true);
        focusClip->setHitTestVisible(false);
        focusFrame = box(*focusClip, transparent, 6);
        list->setAdapter(this);
        list->setItemGap(pitch - rowHeight);
        list->setOverscanItems(2);
        list->scrollView().setScrollbarVisible(false);
        list->setClipChildren(true);
        status = label(*body, "", 14, muted);
        retry = box(*body, face, 6);
        retryText = label(*retry, "重试", 13, ink);
        retryFlash.mount(*retry, *this, 6);
        for (int k = 0; k < 4; ++k) {
            screenCorners[k] = child<CornerWedgeNode>(root);
            screenCorners[k]->setZIndex(100);
            screenCorners[k]->setHitTestVisible(false);
            screenCorners[k]->setVisible(false);
        }
        spinner = child<Node>(*body);
        plate = box(*spinner, withAlpha(ink, 0.7f), 8);
        place(*plate, 0, 0, 44, 44);
        arc = child<Ring>(*spinner);
        place(*arc, 10.45, 10.45, 23.1, 23.1);
        arc->setFill(surface);
        arc->setTrack(transparent);
        arc->setProgress(.75);
        arc->setThickness(3.3);
        sidebar.jump(index.railExpanded ? 170 : 70);
        dispatch.setSceneRoot(&root);
    }

    void recolorMounted() {
        for (int k = 0; k < 4; ++k)
            if (bands[k])
                bands[k]->setFill(curtains[k]);
        if (body)
            body->setFill(surface);
        if (header)
            header->setFill(headerFill);
        if (title)
            title->setColor(ink);
        if (subtitle)
            subtitle->setColor(inactive);
        if (closeWash)
            closeWash->setFill(actionHoverVeil(*this));
        if (closeText)
            closeText->setColor(muted);
        if (rail)
            rail->setFill(railInk);
        for (int k = 0; k < navCount(); ++k) {
            if (navWash[k])
                navWash[k]->setFill(actionHoverVeil(*this));
            if (navLabel[k])
                navLabel[k]->setColor(k == sources.mode ? ink : inactive);
            if (navIcon[k])
                navIcon[k]->setForegroundTint(fixedColorSpec(k == sources.mode ? accent : inactive));
            navFlash[k].recolor(*this, 10);
        }
        if (activeNav)
            activeNav->setFill(selectedFill);
        if (query)
            query->setFill(railInk);
        if (editor)
            editingFx.recolor(*editor, *this);
        for (int k = 0; k < 10; ++k) {
            if (tabs[k].highlight)
                tabs[k].highlight->setFill(actionHoverVeil(*this));
            if (tabs[k].title)
                tabs[k].title->setColor(muted);
            if (tabs[k].count)
                tabs[k].count->setColor(muted);
            tabs[k].flash.recolor(*this, 0);
        }
        preview.recolor(*this);
        if (status)
            status->setColor(muted);
        if (retry)
            retry->setFill(face);
        if (retryText)
            retryText->setColor(ink);
        retryFlash.recolor(*this, cardRadius);
        if (plate)
            plate->setFill(withAlpha(ink, 0.7f));
        if (arc)
            arc->setFill(surface);
        if (logo)
            logo->setForegroundTint(fixedColorSpec(logoTint));
        if (chevron)
            chevron->setForegroundTint(fixedColorSpec(muted));
        closeFlash.recolor(*this, 0);
        collapseFlash.recolor(*this, cardRadius);
        if (railMark)
            railMark->setFill(accent);
        railTrail.pulse.recolor(*this, 2, true);
        if (tabMark)
            tabMark->setFill(accent);
        if (tabDivider)
            tabDivider->setFill(withAlpha(muted, .196f));
        tabTrail.pulse.recolor(*this, 1.5f, true);
        if (fling.ghost) {
            fling.ghost->recolor(*this);
            fling.flash.recolor(*this, cardRadius);
        }
        for (auto slot : pool)
            if (slot && slot->face)
                slot->face->recolor(*this);
    }

    ~Scene() override {
        dispatch.setFocus(nullptr);
        dispatch.setSceneRoot(nullptr);
    }

    void showPreferences(int target, bool fromLauncher) {
        if (!index.preferences.revision || !panel.open || cover.active)
            return;
        dispatch.pointerLeave();
        dispatch.setFocus(nullptr);
        pressed = -1;
        if (!preferences)
            preferences = make_unique<PreferencesPage>(root, panel, dispatch, index, *this);
        previousResult = fromLauncher && size_t(selected) < matches.size() ? matches[selected]->id : "";
        viewport->setVisible(fromLauncher);
        inPreferences = true;
        preferences->show(target, fromLauncher);
        panel.requestUpdate();
    }

    void resumeLauncher() {
        if (!inPreferences)
            return;
        preferences->hide();
        inPreferences = false;
        viewport->setVisible(true);
        if (!previousResult.empty()) {
            auto row = ranges::find(matches, previousResult, &App::id);
            if (row != matches.end() && row - matches.begin() != selected)
                navigate(int(row - matches.begin()));
            previousResult.clear();
        }
        dispatch.setFocus(editor->inputArea());
        chromeDirty = true;
        panel.requestUpdate();
    }

    void change(bool show) {
        started = micros();
        baseBody = progress;
        baseWave = wave;
        if (show) {
            if (fling.ghost)
                fling.ghost->setVisible(false);
            fling.start = 0;
            fling.index = -1;
            firstFill = true;
            modeSwap = false;
            arrivals.clear();
            releaseFolds();
            paintList = false;
            frameFade.jump(0);
            feedback = first = screen = settled = showRing = activated = iconsLogged = false;
            swaps = 0;
            cost = {};
            spinEnd = 0;
            category = 0;
            editingFx.reset();
            editor->setValue(prefixes[sources.mode]);
            filter();
            dispatch.setFocus(editor->inputArea());
        } else {
            dispatch.pointerLeave();
            dispatch.setFocus(nullptr);
        }
        panel.requestUpdate();
        panel.requestRedraw();
    }

    void switchMode(Sources::Mode mode, bool keepQuery = false) {
        if (mode == sources.mode && mode == Sources::Apps)
            return;
        sources.load(mode);
        category = 0;
        navY.target(50 * mode);
        editingFx.reset();
        if (!keepQuery)
            editor->setValue(prefixes[mode]);
        showRing = false;
        spinEnd = 0;
        trace("mode", "source=%d", int(mode));
        updateSource();
    }
    void updateSource() {
        listRevision = sources.revision;
        matches.clear();
        otherRows.clear();
        otherRows.reserve(sources.rows.size());
        // Unknown-to-the-taxonomy buckets come from the whole pool and
        // stay in alphabetical order even when a search zeroes their counts.
        shortcutBuckets.clear();
        if (sources.mode == Sources::Shortcuts) {
            for (auto &row : sources.rows)
                if (!row.category.empty() && !ranges::contains(shortcutBuckets, row.category) &&
                    shortcutBuckets.size() + 1 < size(tabs))
                    shortcutBuckets.push_back(row.category);
            ranges::sort(shortcutBuckets);
            if (category >= chipCount())
                category = 0;
        }
        for (auto &row : sources.rows) {
            auto &a = otherRows.emplace_back();
            a.title = row.title;
            a.comment = row.subtitle;
            a.id = row.id;
            a.search = normalizedText(row.search);
            if (sources.mode == Sources::Clipboard) {
                a.category = launcher::clipCategory(row.title);
                launcher::describeClip(a);
                a.clipTimeMs = row.timestampMs;
                a.clipCurrent = row.isCurrent;
                if (const auto ts = launcher::formatClipTime(row.timestampMs); !ts.empty())
                    a.comment += "  ·  " + ts;
            } else {
                auto it = ranges::find(shortcutBuckets, row.category);
                if (it != shortcutBuckets.end())
                    a.category = int(it - shortcutBuckets.begin()) + 1;
            }
        }
        filter();
    }
    void filter(bool editing = false) {
        if (editing && sources.shortcutStatus == Sources::ShortcutStatus::Failed) {
            sources.shortcutStatus = Sources::ShortcutStatus::Idle;
            chromeDirty = true;
        }
        if (preview.focused())
            dispatch.setFocus(editor->inputArea());
        if (pressed >= 0)
            pressed = -1;
        auto q = fold(parseQuery(editor->value()).second);
        const auto previous = matches.size();
        // Only user edits retain pointers into the same, unchanged pool.
        auto anchor = editing && !q.empty() && size_t(selected) < previous ? matches[selected] : nullptr;
        matches.clear();
        fill(begin(counts), end(counts), 0);
        if (loaded() && !failed()) {
            auto consider = [&](App &app) {
                if (!app.search.contains(q))
                    return;
                ++counts[0];
                if (app.category)
                    ++counts[app.category];
                if (!category || category == app.category)
                    matches.push_back(&app);
            };
            for (auto &app : apps() ? index.apps : otherRows)
                consider(app);
            if (apps()) {
                for (auto &command : index.commands)
                    consider(command);
                if (!q.empty() && !category)
                    for (auto &entry : index.preferences.entries)
                        consider(entry);
                ranges::sort(matches, [](auto a, auto b) {
                    const auto left = tie(a->launches, a->lastUsed), right = tie(b->launches, b->lastUsed);
                    return left != right ? left > right : tie(a->sortKey, a->id) < tie(b->sortKey, b->id);
                });
            }
        }
        selected = 0;
        if (anchor && matches.size() <= previous) {
            auto it = ranges::find(matches, anchor);
            if (it != matches.end())
                selected = int(it - matches.begin());
        }
        selection.jump(0);
        edgeSince = 0;
        rebounding = false;
        syncArrivals();
        scroll.jump(0);
        list->scrollView().setScrollOffset(0);
        list->notifyDataChanged();
        if (selected)
            navigate(selected);
        chromeDirty = true;
        if (loaded() && showRing && !spinEnd)
            spinEnd = micros();
        trace("results", "count=%zu category=%d bytes=%zu", matches.size(), category, editor->value().size());
        panel.requestUpdate();
    }

    // LauncherPage.playEntranceWave / playRefillCascade. Only the viewport
    // participates: scrolling a recycled card into view must never hold it.
    void syncArrivals() {
        const int mode = int(sources.mode);
        releaseFolds();
        if (mode != arrivalMode) {
            modeSwap = paintList && arrivalMode >= 0;
            frameFade.jump(0);
            arrivals.clear();
            firstFill = true;
            arrivalMode = mode;
        }
        if (!loaded() || !panel.height()) {
            arrivals.clear();
            return;
        }
        const auto now = micros();
        const bool initial = firstFill && !modeSwap;
        const bool instant = reduce || (initial && (!parseQuery(editor->value()).second.empty() || matches.size() > 24));
        const auto limit = min(matches.size(), size_t(max(1.f, ceil((panel.height() - resultsY) / pitch) + 2)));
        // Snapshot the last *painted* pose before notifyDataChanged recycles
        // the slots. A second keystroke can arrive halfway through a glide.
        vector<Row *> visible;
        if (!reduce && paintList && !firstFill) {
            for (auto slot : pool)
                if (auto row = slot->painted(); row && row->alpha > .01f && row->displayedY + rowHeight > 0 &&
                                                row->displayedY < resultClip->height())
                    visible.push_back(row);
            ranges::sort(visible, {}, &Row::displayedY);
        }
        float landing = 0;
        for (auto row : visible) {
            auto it =
                find_if(matches.begin(), matches.begin() + limit, [&](auto app) { return app->id == row->boundId; });
            if (it != matches.begin() + limit) {
                landing = float(it - matches.begin() + 1) * pitch;
                continue;
            }
            // Reparent the already textured face, not another copy of its
            // content. No icon decode or font layout on the first fold frame.
            auto slot = static_cast<Slot *>(row->parent());
            slot->face = nullptr;
            foldLayer->addChild(slot->removeChild(row));
            row->setTranslate(0, 0);
            row->setClipChildren(true);
            row->highlight->setVisible(false);
            folds.push_back({row, landing});
        }
        foldStart = now;
        vector<launcher::Arrival> next;
        next.reserve(limit);
        float space = folds.size() * pitch;
        for (size_t i = 0; i < limit; ++i) {
            const auto &id = matches[i]->id;
            auto prev = ranges::find(arrivals, id, &launcher::Arrival::id);
            auto old = ranges::find(visible, id, &Row::boundId);
            if (prev != arrivals.end() && size_t(prev - arrivals.begin()) == i && !scroll.current) {
                next.push_back(*prev);
            } else if (old != visible.end()) {
                space = (*old)->displayedY - float(i) * pitch;
                next.push_back({id, now, space, (*old)->alpha});
            } else {
                const int delay = initial ? 120 + int(i) * 18 : min(150, int(i) * 12);
                next.push_back({id, instant ? 0 : now + 1000LL * delay, max(0.f, space)});
            }
        }
        arrivals.swap(next);
        if (!matches.empty())
            firstFill = false;
    }

    void releaseFolds() {
        for (auto &fold : folds)
            spares.push_back(foldLayer->removeChild(fold.face));
        folds.clear();
    }

    bool drawFolds() {
        if (folds.empty())
            return false;
        float remaining = 1 - ease(elapsed(foldStart) / lazer::slow);
        if (remaining < .001f) {
            releaseFolds();
            return false;
        }
        for (auto &f : folds) {
            auto &row = *f.face;
            place(row, -8 * (1 - remaining), lerp(f.target, row.displayedY, remaining) - scroll.current,
                  resultClip->width(), rowHeight * remaining);
            row.setOpacity(row.alpha * remaining);
        }
        return true;
    }

    // Freeze geometry and content only after the launch succeeds. The
    // continuation is not a live delegate, nor does it own any input.
    void launchCard(int n, const App &app) {
        if (reduce)
            return;
        for (auto slot : pool) {
            auto row = slot->painted();
            if (!row || int(row->index) != n || row->boundId != app.id || row->alpha <= .01f)
                continue;
            fling.item = app;
            fling.start = micros();
            fling.index = n;
            fling.x = viewport->x() + resultClip->x() - (1 - row->alpha) * 8;
            fling.y = body->y() + resultsY + row->displayedY;
            fling.width = row->width();
            fling.velocity = -.3f - .5f * g_random_double();
            fling.selected = n == selected;
            fling.flash.restart(reduce);
            break;
        }
    }
    bool drawFling(Renderer &r) {
        if (!fling.start)
            return false;
        float ms = elapsed(fling.start), t = unit(ms / 600);
        if (!fling.ghost) {
            fling.ghost = static_cast<Row *>(root.addChild(make_unique<Row>(*this)));
            fling.flash.mount(*fling.ghost, *this, 6);
        }
        Row &ghost = *fling.ghost;
        if (t >= 1) {
            ghost.setVisible(false);
            fling.start = 0;
            return false;
        }
        if (!ghost.visible() || ghost.boundId != fling.item.id || ghost.width() != fling.width) {
            ghost.assign(r, fling.item, fling.width);
            ghost.hover->setVisible(false);
            ghost.highlight->setVisible(false);
            ghost.cardFace->setFill(fling.selected ? selectedFill : face);
            ghost.cardFace->setBorder(accent, fling.selected ? 1.5f : 0.f);
            ghost.setTransformOrigin(fling.width / 2, rowHeight / 2);
            ghost.setVisible(true);
        }
        ghost.load(r);
        // Shared toss-up then parabolic gravity drop (px/ms², ~125ms apex),
        // integrated in wall time rather than stretching when a callback is late.
        float dx = fling.velocity * ms;
        place(ghost, fling.x + dx, fling.y + flingDropY(ms), fling.width, rowHeight);
        ghost.setRotation(dx * .1f * pi / 180);
        ghost.setOpacity(1 - t * t);
        fling.flash.draw(0, 0, fling.width, rowHeight);
        return true;
    }

    void activate(int n, bool copyOnly = false, bool paste = false) {
        if (!apps() && failed()) {
            switchMode(sources.mode);
            return;
        }
        if (apps() && index.failed) {
            index.refresh();
            filter();
            return;
        }
        if (!panel.open || n < 0 || n >= int(matches.size()) || activated)
            return;
        App &app = *matches[n];
        if (sources.mode == Sources::Shortcuts) {
            sources.activate(app.id, copyOnly, false);
            chromeDirty = true;
            panel.requestUpdate();
            return;
        }
        if (!apps()) {
            launchCard(n, app);
            sources.activate(app.id, false, paste);
            activated = true;
            panel.setOpen(false);
            return;
        }
        if (!app.info) {
            if (app.id.starts_with("pref:")) {
                const int target = stoi(app.id.substr(5));
                if (!index.managed && panel.onOpenSettingsRow) {
                    panel.onOpenSettingsRow(target);
                    return;
                }
                showPreferences(target, true);
                return;
            }
            // A command only carries a catalog id. The host owns activation,
            // confirmation and the surface that takes focus after unmap.
            if (app.id.starts_with("cmd-")) {
                if (index.managed) {
                    if (cover.open(root, *this, index.cover, app)) {
                        pressed = -1;
                        dispatch.setFocus(nullptr);
                        dispatch.pointerLeave();
                        panel.fullBleed(true);
                        return;
                    }
                    launchCard(n, app);
                    activated = true;
                    panel.hostRequest = "builtin:" + app.id;
                    panel.returnState = {editor->value(), app.id, category};
                    panel.setOpen(false);
                    return;
                }
                if (!index.cover.enabled || !panel.sessionActions)
                    return;
                if (app.id == "cmd-lock" || app.id == "cmd-suspend" || app.id == "cmd-wallpaper" ||
                    app.id == "cmd-wallpaper-next" || app.id == "cmd-wallpaper-random" ||
                    app.id == "cmd-screenshot-region" || app.id == "cmd-screenshot-fullscreen" ||
                    app.id == "cmd-screenshot-window" || app.id == "cmd-screenshot-ocr") {
                    if (app.id == "cmd-suspend") {
                        if (!panel.sessionActions->execute("suspend"))
                            return;
                        trace("builtin", "id=%s action=suspend", app.id.c_str());
                    } else {
                        panel.hostRequest = "builtin:" + app.id;
                        trace("builtin", "id=%s", app.id.c_str());
                    }
                    pressed = -1;
                    dispatch.setFocus(nullptr);
                    dispatch.pointerLeave();
                    activated = true;
                    panel.setOpen(false);
                    return;
                }
                if (cover.open(root, *this, index.cover, app, true, [this](const std::string &commandId) {
                        const std::string actionId = commandId == "cmd-logout"    ? "logout"
                                                     : commandId == "cmd-reboot"  ? "reboot"
                                                     : commandId == "cmd-shutdown" ? "shutdown"
                                                                                   : "";
                        coverAction = actionId;
                        coverToken = cover.currentToken();
                        if (actionId.empty() || !panel.sessionActions ||
                            !panel.sessionActions->execute(actionId)) {
                            const std::string token = coverToken;
                            coverToken.clear();
                            coverAction.clear();
                            cover.reply("refused:" + token);
                        }
                    })) {
                    pressed = -1;
                    dispatch.setFocus(nullptr);
                    dispatch.pointerLeave();
                    panel.fullBleed(true);
                    return;
                }
            }
            return;
        }
        g_autoptr(GError) error = nullptr;
        if (!g_app_info_launch(app.info.get(), nullptr, nullptr, &error)) {
            trace("activation_error", "message=%s", error->message);
            return;
        }
        launchCard(n, app);
        index.recordLaunch(app);
        trace("activate", "index=%d id=%s", n, app.id.c_str());
        activated = true;
        panel.setOpen(false);
    }

    size_t itemCount() const override { return paintList ? matches.size() : 0; }
    float measureItem(Renderer &, size_t, float) override { return rowHeight; }
    unique_ptr<Node> createItem() override {
        auto slot = make_unique<Slot>();
        pool.push_back(slot.get());
        return slot;
    }
    void bindItem(Renderer &r, Node &item, size_t i, float width, bool) override {
        auto &slot = static_cast<Slot &>(item);
        if (!slot.face) {
            if (spares.empty())
                spares.push_back(make_unique<Row>(*this));
            slot.face = static_cast<Row *>(slot.addChild(std::move(spares.back())));
            spares.pop_back();
            slot.face->setClipChildren(false);
        }
        auto &row = *slot.face;
        place(row, 0, 0, width, rowHeight);
        row.index = i;
        row.assign(r, *matches[i], width, sources.mode == Sources::Clipboard);
    }

    void navigate(int n) {
        if (matches.empty())
            return;
        selected = clamp(n, 0, int(matches.size() - 1));
        selection.target(selected * pitch, springCrisp);
        // Center the destination row; a wheel gesture can take over immediately.
        edgeSince = 0;
        rebounding = false;
        scrollDuration = scrollMs;
        float center = selected * pitch - max(0.f, (list->height() - pitch) / 2);
        float maximum = max(0.f, matches.size() * pitch - 8 - list->height());
        scroll.target(clamp(center, 0.f, maximum));
        trace("select", "index=%d", selected);
        panel.requestUpdate();
    }

    void keyboard(const KeyboardEvent &e) {
        if (inPreferences) {
            if (panel.open)
                preferences->key(e);
            return;
        }
        if (cover.active) {
            if (e.pressed && !e.repeat) {
                if (e.sym == XKB_KEY_Escape)
                    cover.close();
                else if (e.sym == XKB_KEY_Return || e.sym == XKB_KEY_KP_Enter)
                    cover.confirm(reduce);
                panel.requestUpdate();
            }
            return;
        }
        if (sources.shortcutStatus == Sources::ShortcutStatus::Running) {
            if (e.pressed && !e.repeat && e.sym == XKB_KEY_Escape)
                panel.setOpen(false);
            return;
        }
        if (e.pressed && preview.focused()) {
            // Do not return focus on the modifier half of a copy chord.
            if (e.sym == XKB_KEY_Control_L || e.sym == XKB_KEY_Control_R || e.sym == XKB_KEY_Shift_L ||
                e.sym == XKB_KEY_Shift_R || e.sym == XKB_KEY_Alt_L || e.sym == XKB_KEY_Alt_R)
                return;
            if (e.modifiers == KeyMod::Ctrl && (e.sym == XKB_KEY_c || e.sym == XKB_KEY_C)) {
                if (!e.repeat)
                    preview.copy(sources);
                return;
            }
            if (e.modifiers == KeyMod::Ctrl && (e.sym == XKB_KEY_a || e.sym == XKB_KEY_A)) {
                dispatch.keyEvent(e.sym, e.utf32, e.modifiers, e.pressed, e.preedit);
                return;
            }
            dispatch.setFocus(editor->inputArea());
        }
        if (e.pressed && !editor->composing()) {
            if (e.modifiers == KeyMod::Ctrl && e.sym == XKB_KEY_comma && index.preferences.revision) {
                if (!e.repeat) {
                    if (!index.managed && panel.onOpenSettingsRow)
                        panel.onOpenSettingsRow(-1);
                    else
                        showPreferences(-1, true);
                }
                return;
            }
            if (index.managed && (e.modifiers & KeyMod::Ctrl) && e.sym == XKB_KEY_4) {
                if (!e.repeat && panel.open) {
                    panel.hostRequest = "classic";
                    panel.setOpen(false);
                }
                return;
            }
            if ((e.modifiers & KeyMod::Ctrl) && e.sym >= XKB_KEY_1 && e.sym <= XKB_KEY_3) {
                if (!e.repeat)
                    switchMode(Sources::Mode(e.sym - XKB_KEY_1));
                return;
            }
            if (sources.mode == Sources::Clipboard && e.sym == XKB_KEY_Delete && (e.modifiers & KeyMod::Shift)) {
                if (!e.repeat && selected < int(matches.size()))
                    sources.remove(matches[selected]->id);
                return;
            }
            auto page = max(1, int(list->height() / pitch));
            switch (e.sym) {
            case XKB_KEY_F5:
                if (!e.repeat && sources.mode == Sources::Clipboard)
                    preview.retry(sources);
                return;
            case XKB_KEY_Escape:
                if (e.repeat)
                    return;
                if (!parseQuery(editor->value()).second.empty()) {
                    editingFx.reset();
                    if (sources.shortcutStatus == Sources::ShortcutStatus::Failed) {
                        sources.shortcutStatus = Sources::ShortcutStatus::Idle;
                        chromeDirty = true;
                    }
                    editor->setValue(prefixes[sources.mode]);
                    filter();
                } else
                    panel.setOpen(false);
                return;
            case XKB_KEY_Down:
                return navigate(selected + 1);
            case XKB_KEY_Up:
                return navigate(selected - 1);
            case XKB_KEY_Page_Down:
                return navigate(selected + page);
            case XKB_KEY_Page_Up:
                return navigate(selected - page);
            case XKB_KEY_Tab:
            case XKB_KEY_ISO_Left_Tab: {
                int step = e.sym == XKB_KEY_Tab ? 1 : 9;
                for (int k = 0; k < chipCount(); ++k) {
                    category = (category + (step == 1 ? 1 : chipCount() - 1)) % chipCount();
                    if (counts[category] || category == 0)
                        break;
                }
                filter();
                return;
            }
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
                if (!e.repeat) {
                    const bool ctrl = (e.modifiers & KeyMod::Ctrl) != 0;
                    if (sources.mode == Sources::Clipboard)
                        activate(selected, false, ctrl);
                    else
                        activate(selected, ctrl, false);
                }
                return;
            }
        }
        dispatch.keyEvent(e.sym, e.utf32, e.modifiers, e.pressed, e.preedit);
        panel.requestUpdate();
    }

    float pointerX = -1, pointerY = -1;
    int pressed = -1;
    bool editing = false;
    uint32_t wheelTime = 0;
    int wheelDetent = 0;

    int hit(float x, float y) const {
        if (x < 0 || x >= w)
            return -2;
        if (y < 0 || y >= h)
            return -1;
        if (y >= 12 && y < 44 && x >= w - 48 && x < w - 16)
            return -2;
        if (x < railW && y > h - 64)
            return -3;
        if (x >= 12 && x < railW - 12 && y >= 70 && y < 70 + 50 * navCount() && fmodf(y - 70, 50) < 42)
            return -5 - int((y - 70) / 50);
        if (chipCount() && y >= 98 && y < 122) {
            for (int k = 0; k < chipCount(); ++k)
                if (x >= railW + tabs[k].x && x < railW + tabs[k].x + tabs[k].w)
                    return -10 - k;
        }
        if (failed() && retry->containsScenePoint(pointerX, pointerY))
            return -4;
        if (x >= w - 8 || !paintList || !resultClip->containsScenePoint(pointerX, pointerY))
            return -1;
        // A survivor can be between slots while a search folds the list.
        for (auto slot : pool)
            if (auto row = slot->painted(); row && row->alpha > .01f && row->index < matches.size() &&
                                            y >= resultsY + row->displayedY &&
                                            y < resultsY + row->displayedY + rowHeight)
                return int(row->index);
        return -1;
    }
    bool inPasteButton(float x, float y, int rowIndex) const {
        if (sources.mode != Sources::Clipboard || rowIndex < 0)
            return false;
        for (auto slot : pool) {
            auto row = slot->painted();
            if (!row || int(row->index) != rowIndex || !row->pasteBtn->visible())
                continue;
            const float bx = railW + 8 + row->width() - pasteColW;
            const float by = resultsY + row->displayedY;
            return x >= bx && x < bx + pasteColW && y >= by && y < by + rowHeight;
        }
        return false;
    }
    void pointer(const PointerEvent &e) {
        if (inPreferences) {
            if (panel.open)
                preferences->pointer(e);
            return;
        }
        if (cover.active) {
            cover.pointer(e, reduce);
            panel.requestUpdate();
            return;
        }
        using P = PointerEvent::Type;
        pointerX = e.sx;
        pointerY = e.sy;
        if (e.type == P::Leave) {
            pointerX = pointerY = -1;
            dispatch.pointerLeave();
            pressed = -1;
        } else if (e.type == P::Enter)
            dispatch.pointerEnter(e.sx, e.sy, e.serial);
        else if (e.type == P::Motion)
            dispatch.pointerMotion(e.sx, e.sy, e.serial);
        else if (e.type == P::Axis && e.axis == WL_POINTER_AXIS_VERTICAL_SCROLL &&
                 (resultClip->containsScenePoint(e.sx, e.sy) || preview.contains(e.sx, e.sy))) {
            // The nested Winit backend can deliver both halves of an
            // X11 wheel click as indistinguishable full detents at the
            // same timestamp. Preserve touchpads and fractional wheels.
            if (e.axisSource == WL_POINTER_AXIS_SOURCE_WHEEL && e.time && abs(e.axisValue120) == 120) {
                if (e.time == wheelTime && e.axisValue120 == wheelDetent) {
                    trace("scroll_duplicate", "time=%u v120=%d", e.time, e.axisValue120);
                    return;
                }
                wheelTime = e.time;
                wheelDetent = e.axisValue120;
            }
            InputArea::PointerData data{.axisSource = e.axisSource,
                                        .axisValue = e.axisValue,
                                        .axisDiscrete = e.axisDiscrete,
                                        .axisValue120 = e.axisValue120,
                                        .axisLines = e.axisLines};
            // LauncherPage.qml wheel contract: 40 px per detent, 80 px
            // takeover zone, 88 px maximum stretch, no stretch in reduced motion.
            float delta = data.scrollDelta(40);
            if (preview.contains(e.sx, e.sy)) {
                preview.wheel(delta);
                panel.requestUpdate();
                return;
            }
            const float maximum = list->scrollView().maxScrollOffset();
            if (!delta || !itemCount())
                return;
            bool near = delta > 0 ? maximum - scroll.current <= 80 : scroll.current <= 80;
            float base = rebounding ? scroll.current : scroll.to;
            rebounding = false;
            edgeSince = 0;
            float target;
            if (!reduce && near) {
                edgeSince = micros();
                float stretch = abs(base - clamp(base, 0.f, maximum));
                target = clamp(base + delta * (1 - unit(stretch / 88)), -88.f, maximum + 88);
                scrollDuration = 80;
            } else {
                target = clamp(base + delta, 0.f, maximum);
                scrollDuration = scrollMs;
            }
            if (e.axisSource == WL_POINTER_AXIS_SOURCE_FINGER)
                scroll.jump(target);
            else
                scroll.target(target);
            trace("scroll", "target=%.1f time=%u source=%u lines=%.2f value=%.2f v120=%d", target, e.time, e.axisSource,
                  e.axisLines, e.axisValue, e.axisValue120);
        } else if (e.type == P::Button && e.button == BTN_LEFT) {
            float x = e.sx - viewport->x(), y = e.sy - body->y();
            int id = hit(x, y);
            if (e.pressed) {
                pressed = id;
                selectingText = preview.selectable(e.sx, e.sy);
                if (!selectingText && preview.focused())
                    dispatch.setFocus(editor->inputArea());
                editing = editor->containsScenePoint(e.sx, e.sy) || selectingText;
            }
            if (editing)
                dispatch.pointerButton(e.sx, e.sy, e.button, e.pressed, e.serial, e.time, e.touch);
            else if (!e.pressed && pressed == id) {
                if (id <= -5 && id >= -8)
                    navFlash[-5 - id].restart(reduce);
                else if (id == -2 && x >= 0 && x < w)
                    closeFlash.restart(reduce);
                else if (id == -3)
                    collapseFlash.restart(reduce);
                else if (id == -4)
                    retryFlash.restart(reduce);
                else if (id <= -10 && (id == -10 || counts[-10 - id]))
                    tabs[-10 - id].flash.restart(reduce);
                if (id == -2)
                    panel.setOpen(false);
                else if (id == -3) {
                    index.railExpanded = !index.railExpanded;
                    sidebar.target(index.railExpanded ? 170 : 70);
                    if (!index.managed || index.configLease) {
                        const bool expanded = index.railExpanded;
                        const auto written = ConfigStore::update("launcher", [expanded](nlohmann::ordered_json &doc) {
                            doc["railExpanded"] = expanded;
                        });
                        trace("rail_write", "ok=%d created=%d backup=%d", written.ok ? 1 : 0,
                              written.created ? 1 : 0, written.backup.empty() ? 0 : 1);
                        if (!written.ok)
                            trace("rail_write_failed", "error=%s", written.error.c_str());
                    }
                    if (index.managed) {
                        puts(index.railExpanded ? "rail:1" : "rail:0");
                        fflush(stdout);
                    }
                } else if (id == -4)
                    activate(-1);
                else if (id <= -5 && id >= -7)
                    switchMode(Sources::Mode(-5 - id));
                else if (id <= -10 && (id == -10 || counts[-10 - id])) {
                    category = -10 - id;
                    filter();
                } else if (id >= 0) {
                    if (sources.mode == Sources::Clipboard) {
                        const bool pasteClicked = inPasteButton(x, y, id);
                        if (pasteClicked) {
                            for (auto slot : pool)
                                if (auto row = slot->painted(); row && int(row->index) == id)
                                    row->pasteFlash.restart(reduce);
                        }
                        activate(id, false, pasteClicked || panel.ctrlHeld());
                    } else {
                        activate(id);
                    }
                }
            }
            if (!e.pressed) {
                pressed = -1;
                selectingText = false;
            }
        }
        panel.requestUpdate();
    }

    void chrome(Renderer &r) {
        if (!logo) {
            logo = svg(*header, r, "launcher.svg", 22, logoTint);
            logo->setPosition(25, 17);
            for (int k = 0; k < navCount(); ++k)
                navIcon[k] = svg(*rail, r, navIcons[k], 20, k ? inactive : accent);
            for (int k = 0; k < 10; ++k)
                tabs[k].icon = svg(*tabs[k].content, r, categoryIcon(k), 14, muted);
            chevron = svg(*rail, r, "chevron-left.svg", 18, muted);
            closeFlash.mount(*header, *this, 0);
            for (int k = 0; k < navCount(); ++k)
                navFlash[k].mount(*rail, *this, 10);
            collapseFlash.mount(*rail, *this, 6);
            railMark = box(*rail, accent, 2);
            railTrail.pulse.mount(*rail, *this, 2, true);
            for (auto &tab : tabs)
                tab.flash.mount(*query, *this, 0);
            // Bleed below the search strip, but remain inside the wave viewport.
            tabMark = box(*body, accent, 1.5f);
            // SegmentedTabBar draws this over the bottom pixel of the mark.
            tabDivider = box(*body, withAlpha(muted, .196f));
            tabTrail.pulse.mount(*body, *this, 1.5f, true);
        }
        // Quick snaps the 1.5 logical pixel outline to the physical grid.
        const float scale = panel.effectiveBufferScale();
        focusFrame->setBorder(accent, round(1.5f * scale) / scale);
        place(*header, 0, 0, w, headerHeight);
        subtitle->setText(apps() ? "搜索应用" : sources.mode == Sources::Clipboard ?
                          "搜索剪贴板历史    ·    Enter 复制    Ctrl+点击 / Ctrl+Enter 直接粘贴" :
                          sources.shortcutStatus == Sources::ShortcutStatus::Failed ? "操作失败    ·    Ctrl+Enter 复制组合键" :
                          sources.shortcutStatus == Sources::ShortcutStatus::Running ? "正在处理快捷键…" :
                          "搜索快捷键    ·    Enter 执行    Ctrl+Enter 复制组合键");
        alignText(r, *title, 64, 28);
        alignText(r, *subtitle, 76 + title->width(), 30);
        place(*closeWash, w - 48, 12, 32, 32);
        alignText(r, *closeText, w - 32, 27, true);
        place(*rail, 0, 56, railW, h - 56);
        place(*activeNav, 12, 14, railW - 24, 42);
        place(*railMark, 4, 23, 4, 24);
        for (int k = 0; k < navCount(); ++k) {
            place(*navWash[k], 12, 14 + 50 * k, railW - 24, 42);
            navIcon[k]->setForegroundTint(fixedColorSpec(k == sources.mode ? accent : inactive));
            navLabel[k]->setColor(k == sources.mode ? ink : inactive);
            navIcon[k]->setPosition(min(35.f, railW / 2) - 10 + 10 * (railW - 70) / 100, 25 + 50 * k);
            alignText(r, *navLabel[k], 70, 35 + k * 50);
            navLabel[k]->setOpacity(unit((railW - 100) / 70));
        }
        chevron->setPosition(railW / 2 - 9, h - 97);
        chevron->setRotation(pi * (170 - railW) / 100);
        float column = w - railW;
        place(*query, railW, 56, column, 66);
        place(*editor, 0, 0, column, 40);
        const int n = chipCount();
        float step = max(68.f, column / max(1, n));
        tabMark->setVisible(n);
        tabDivider->setVisible(n);
        place(*tabDivider, railW, 121, column, 1);
        for (int k = 0; k < 10; ++k) {
            tabs[k].content->setVisible(k < n);
            tabs[k].highlight->setVisible(k < n);
        }
        float offset = clamp((category + .5f) * step - column / 2, 0.f, max(0.f, step * n - column));
        for (int k = 0; k < 10; ++k) {
            auto &c = tabs[k];
            bool active = category == k;
            c.x = k * step - offset;
            c.w = step;
            if (k < n) {
                string file;
                if (apps() || !k) {
                    c.title->setText(chips[k]);
                    file = categoryIcon(k);
                } else if (sources.mode == Sources::Clipboard) {
                    c.title->setText(launcher::clipChips[k]);
                    file = launcher::clipIcons[k];
                } else {
                    auto label = shortcutBuckets[k - 1];
                    label[0] = g_ascii_toupper(label[0]);
                    c.title->setText(label);
                }
                c.icon->setVisible(!file.empty());
                if (!file.empty() && c.icon->sourcePath() != iconRoot() + "/" + file)
                    c.icon->setSourceFile(r, iconRoot() + "/" + file, {.targetSize = 14});
                c.layout(r, counts[k], active, *this);
            }
        }
        auto &current = tabs[category];
        float markX = current.x + 10;
        markLength = current.w - 20;
        tabTrail.target(category, railW + markX, reduce || !n);
        railTrail.target(int(sources.mode), 23.f + 50 * sources.mode, reduce);
        // VirtualListView subtracts a scrollbar gutter on overflow even
        // when its ScrollView hides the bar. Compensate only in that case.
        const float gutter =
            matches.size() * pitch - 8 > h - resultsY + .5f ? list->scrollView().scrollbarGutter() : 0.f;
        const bool split = sources.mode == Sources::Clipboard && !matches.empty();
        const float paneWidth = split ? column * .5f : 0;
        const float listWidth = column - 16 - (split ? paneWidth + 12 : 0);
        place(*resultClip, railW + 8, resultsY, listWidth, h - resultsY);
        place(*focusClip, railW + 8, resultsY - 8.f, listWidth, h - resultsY + 8.f);
        place(*list, 0, 0, listWidth + gutter, h - resultsY);
        if (split)
            preview.layout(w - 8 - paneWidth, resultsY, paneWidth, h - resultsY);
        status->setText(failed()   ? (apps() ? string("无法加载应用") : sources.error)
                        : category ? "该分类下没有结果"
                                   : "没有结果");
        status->setVisible(loaded() && matches.empty());
        float cx = railW + column / 2, cy = (h + resultsY) / 2;
        if (status->visible())
            alignText(r, *status, cx, cy - (failed() ? 20 : 0), true);
        retry->setVisible(failed());
        place(*retry, cx - 48, cy, 96, 32);
        if (failed())
            alignText(r, *retryText, 48, 16, true);
        place(*spinner, cx - 22, cy - 22, 44, 44);
        chromeDirty = false;
    }

    void syncScreenCorners() {
        const float pw = float(panel.width()), ph = float(panel.height());
        const float effR = panel.screenCornerRadius() > 0 && pw > 0.f && ph > 0.f
                               ? min(float(panel.screenCornerRadius()), min(pw, ph) * 0.5f)
                               : 0.f;
        const bool showTop = effR > 0.f && (cover.active || panel.topInset() == 0);
        const bool showBot = effR > 0.f && (cover.active || panel.bottomInset() == 0);
        const float boxSize = ceilf(effR);
        const struct {
            bool show, left, top;
            float x, y;
        } specs[4] = {
            {showTop, true, true, 0.f, 0.f},
            {showTop, false, true, max(0.f, pw - boxSize), 0.f},
            {showBot, false, false, max(0.f, pw - boxSize), max(0.f, ph - boxSize)},
            {showBot, true, false, 0.f, max(0.f, ph - boxSize)},
        };
        for (int k = 0; k < 4; ++k) {
            if (!screenCorners[k])
                continue;
            if (specs[k].show) {
                place(*screenCorners[k], specs[k].x, specs[k].y, boxSize, boxSize);
                screenCorners[k]->setParams(effR, specs[k].left, specs[k].top, hex("#000000"));
            } else {
                screenCorners[k]->setParams(0.f, specs[k].left, specs[k].top, hex("#000000"));
            }
        }
    }

    void prepare() {
        const bool profile = profiling();
        const auto start = profile || !paintList ? micros() : 0;
        UiPhaseScope scope(UiPhase::Layout);
        auto &r = panel.renderTarget().renderer();
        if (inPreferences) {
            root.setSize(panel.width(), panel.height());
            moving = false;
            auto state = preferences->draw(r, moving);
            if (state == PreferencesPage::Back)
                resumeLauncher();
            else {
                syncScreenCorners();
                settled = !moving;
                panel.finished = state == PreferencesPage::Closed;
                panel.requestRedraw();
                if (profile)
                    cost.prepare += micros() - start;
                return;
            }
        }
        float age = elapsed(started);
        float width = panel.width() * .85f;
        const bool expanded = insetHeight && panel.height() > insetHeight;
        const float viewportHeight = expanded ? insetHeight : panel.height();
        if (!cover.active && !expanded)
            insetHeight = 0;
        if (width != w || h != viewportHeight)
            chromeDirty = true;
        w = width;
        h = viewportHeight;
        root.setSize(panel.width(), panel.height());
        place(*viewport, (panel.width() - w) / 2, expanded ? topOffset : 0, w, h);
        bool opening = panel.open;
        float t = unit(age / (reduce ? fast : opening ? enter : leave));
        float s = unit(age / (reduce ? fast : opening ? backdropEnter : leave));
        progress = opening ? lerp(baseBody, 1.f, ease(t)) : baseBody * (1 - t * t);
        wave = opening ? lerp(baseWave, 1.f, easeOutSine(s)) : baseWave * cosf(s * pi / 2);
        moving = t < 1;
        for (int k = 0; k < 4; ++k)
            placeBand(*bands[k], k, w, h, wave, reduce);
        place(*body, 0, reduce ? 0 : 2 * h * (1 - progress), w, h);
        body->setOpacity(reduce ? progress : 1);
        // Keep the editor live; no body pixels can reach the viewport yet.
        body->setVisible(body->y() < h);
        // Present the curtain before paging in fonts or asking the icon
        // loader for chrome. The editor already has focus and accepts keys.
        // A late configure, a reversal or a fade must paint visible content.
        if (opening && !body->visible() && (!feedback || !primer.complete())) {
            // Use otherwise empty curtain frames, never delay feedback or
            // hold back a visible body to finish priming. Hits are cheap.
            if (feedback && !panel.renderContext()->textPending()) {
                const auto until = micros() + 3500;
                do {
                    primer.step(r);
                } while (!primer.complete() && micros() < until);
            }
            if (!feedback || !primer.complete() || micros() - start >= 3500) {
                panel.requestRedraw();
                if (profile)
                    cost.prepare += micros() - start;
                return;
            }
        }
        moving |= sidebar.advance(scrollMs, reduce);
        if (railW != sidebar.current) {
            railW = sidebar.current;
            chromeDirty = true;
        }
        const auto chromeStart = profile ? micros() : 0;
        if (chromeDirty)
            chrome(r);
        const auto editorStart = profile ? micros() : 0;
        editor->layout(r);
        moving |= editingFx.draw(r, *editor, ink);
        if (editor->composing())
            ime.notifyClientStateChanged(editor, TextInputChangeCause::Other);
        if (profile) {
            cost.chrome += editorStart - chromeStart;
            cost.editor += micros() - editorStart;
        }
        int hovered = pointerX < 0 ? -1 : hit(pointerX - viewport->x(), pointerY - body->y());
        closeHover.target(hovered == -2 && pointerX > viewport->x() && pointerX < viewport->x() + w);
        const App *subject = nullptr;
        if (opening && sources.mode == Sources::Clipboard && !matches.empty()) {
            int at = hovered >= 0 && !selectingText ? hovered : selected;
            if (at >= 0 && size_t(at) < matches.size())
                subject = matches[at];
        }
        moving |= preview.draw(r, sources, subject, reduce);
        moving |= closeHover.advance(fast, reduce);
        closeWash->setOpacity(closeHover.current);
        moving |= closeFlash.draw(w - 48, 12, 32, 32);
        moving |= collapseFlash.draw(12, h - 106, railW - 24, 40);
        moving |= retryFlash.draw(0, 0, 96, 32);
        moving |= navY.advance(scrollMs, reduce);
        activeNav->setPosition(12, 14 + navY.current);
        moving |= railTrail.paint(*railMark, 4, 24, 4, true, light);
        for (int k = 0; k < navCount(); ++k) {
            navHover[k].target(hovered == -5 - k);
            moving |= navHover[k].advance(fast, reduce);
            navWash[k]->setOpacity(navHover[k].current);
            moving |= navFlash[k].draw(12, 14 + 50 * k, railW - 24, 42);
        }
        if (chipCount())
            moving |= tabTrail.paint(*tabMark, 119, markLength, 3, false, light);
        else
            tabTrail.pulse.cancel();
        for (int k = 0; k < 10; ++k) {
            if (k < chipCount()) {
                bool enabled = counts[k] || k == category;
                moving |= tabs[k].paint(r, *this, k == category, enabled && hovered == -10 - k,
                                        enabled && pressed == -10 - k);
            } else
                tabs[k].flash.cancel();
        }
        // If the header exhausted this frame, the list can still wait
        // while its entire clip is offscreen. Never defer visible results.
        const bool deferList = !paintList && opening && !reduce && body->y() + resultsY >= h &&
                               micros() - start >= 6000;
        if (!paintList && !deferList && (feedback || reduce)) {
            paintList = true;
            if (arrivals.empty())
                syncArrivals();
            list->notifyDataChanged();
        }
        if (edgeSince && elapsed(edgeSince) >= 140) {
            edgeSince = 0;
            rebounding = true;
            scroll.target(clamp(scroll.current, 0.f, list->scrollView().maxScrollOffset()));
        }
        if (rebounding) {
            float k = unit(elapsed(scroll.start) / 260);
            float cubic = k < .5f ? 4 * k * k * k : 1 - powf(2 - 2 * k, 3) / 2;
            scroll.current = lerp(scroll.from, scroll.to, cubic);
            rebounding = k < 1 && scroll.current != scroll.to;
            moving |= rebounding;
        } else {
            moving |= scroll.advance(scrollDuration, reduce);
            moving |= edgeSince != 0;
        }
        moving |= selection.advance(reduce);
        const auto listStart = profile ? micros() : 0;
        list->scrollView().setScrollOffset(scroll.current);
        list->layout(r);
        // Keep virtual scroll in bounds and translate only its visible face.
        list->setTranslate(0, list->scrollView().scrollOffset() - scroll.current);
        moving |= drawFolds();
        float anchorX = 0, anchorY = 0;
        if (size_t(selected) < arrivals.size()) {
            const auto &a = arrivals[selected];
            anchorY = a.shift(a.progress());
        }
        bool anchorShown = false;
        const auto iconsStart = profile ? micros() : 0;
        bound = iconsReady = 0;
        int budget = 3;
        for (auto slot : pool) {
            auto row = slot->painted();
            if (!row)
                continue;
            if (row->index >= itemCount())
                continue;
            float reveal = 1, offset = 0;
            if (row->index < arrivals.size()) {
                auto &anim = arrivals[row->index];
                float t = anim.progress();
                moving |= t < 1;
                reveal = lerp(anim.fromAlpha, 1.f, t);
                offset = anim.shift(t);
            }
            if (int(row->index) == fling.index)
                reveal = 0;
            float slide = -8 * (1 - reveal);
            row->displayedY = row->index * pitch - scroll.current + offset;
            row->alpha = reveal;
            row->setTranslate(slide, offset);
            row->setOpacity(reveal);
            if (int(row->index) == selected) {
                anchorShown = reveal > 0;
                anchorX = slide;
            }
            row->hoverLevel.target(hovered == int(row->index));
            row->pressLevel.target(pressed == int(row->index));
            moving |= row->pressLevel.advance(fast, reduce);
            row->icon->setScale(1 - .015f * row->pressLevel.current);
            moving |= row->hoverLevel.advance(fast, reduce);
            row->hover->setOpacity(row->hoverLevel.current);
            if (row->isClip && row->pasteBtn->visible()) {
                const bool overPaste =
                    pointerX >= 0 && inPasteButton(pointerX - viewport->x(), pointerY - body->y(), int(row->index));
                row->pasteHover.target(overPaste);
                moving |= row->pasteHover.advance(fast, reduce);
                row->pasteBtn->setOpacity(row->pasteHover.current);
                if (row->pasteIcon)
                    row->pasteIcon->setForegroundTint(fixedColorSpec(lerpColor(muted, ink, row->pasteHover.current)));
                moving |= row->pasteFlash.draw(row->width() - pasteColW, 0.f, pasteColW, rowHeight);
            }
            // One moving outline across recycled cards. Only the part of
            // each card under the outline receives the selection tint.
            float from = selection.current + anchorY - row->index * pitch - offset;
            place(*row->highlight, 0, max(0.f, from), row->width(), max(0.f, rowHeight - abs(from)));
            row->highlight->setVisible(abs(from) < rowHeight);
            if (sources.mode == Sources::Clipboard)
                row->setThumbnail(r, sources.preview);
            if (!row->pending || budget-- > 0)
                row->load(r);
            else
                moving = true;
            float y = row->displayedY;
            if (reveal > 0 && y + rowHeight > 0 && y < list->height()) {
                ++bound;
                if (row->icon->hasImage())
                    ++iconsReady;
            }
        }
        if (!anchorShown)
            frameFade.jump(0);
        frameFade.target(anchorShown);
        moving |= frameFade.advance(fast, reduce);
        const float focusOverhang = max(0.f, 8.f - max(0.f, scroll.current));
        place(*focusClip, resultClip->x(), resultsY - focusOverhang, resultClip->width(), h - resultsY + focusOverhang);
        place(*focusFrame, anchorX, focusOverhang + selection.current + anchorY - scroll.current,
              resultClip->width(), rowHeight);
        focusFrame->setVisible(itemCount() && frameFade.current > 0 && fling.index < 0);
        focusFrame->setOpacity(frameFade.current);
        if (profile) {
            cost.list += iconsStart - listStart;
            cost.icons += micros() - iconsStart;
        }
        if (!loaded() && opening) {
            if (age >= 200 && !showRing) {
                showRing = true;
                trace("loading");
            }
            moving |= !reduce || !showRing;
        }
        float opacity = spinEnd ? 1 - ease(elapsed(spinEnd) / 250) : 1;
        if (spinEnd && (opacity == 0 || reduce))
            showRing = false;
        spinner->setVisible(showRing);
        if (showRing) {
            moving |= !reduce;
            float since = max(0.f, age - 200);
            float quarter = since / 900;
            float u = quarter - floor(quarter);
            float turn = u < .5f ? 8 * powf(u, 4) : 1 - 8 * powf(1 - u, 4);
            plate->setRotation(reduce ? 0 : (floor(quarter) + turn) * pi / 2);
            arc->setRotation(pi / 4 + (reduce ? 0 : 2 * pi * since / 3150));
            spinner->setOpacity(opacity);
            spinner->setScale(reduce ? 1 : .6f + .4f * ease(since / 500) * opacity);
        }
        bool flying = drawFling(r);
        moving |= flying;
        if (cover.active) {
            moving |= cover.draw(r, *this, panel.width(), panel.height());
            if (!cover.active)
                panel.fullBleed(false);
        }
        syncScreenCorners();
        if (!opening && t >= 1 && !flying)
            panel.finished = true;
        panel.requestRedraw();
        if (profile)
            cost.prepare += micros() - start;
    }

    // Same intersection as native-lab/Launcher.qml. Keep the stricter
    // historic row-centre timings as separate events for older captures.
    int visibleTitles() const {
        if (!paintList || !body->visible() || body->opacity() <= 0)
            return 0;
        float l, t, r, b;
        Node::transformedBounds(resultClip, l, t, r, b);
        int shown = 0;
        for (auto slot : pool) {
            const auto *row = slot->painted();
            if (!row || row->index >= 16 || row->index >= matches.size() || row->alpha <= 0 ||
                !row->visible() || !row->name->visible())
                continue;
            float left, top, right, bottom;
            Node::transformedBounds(row->name, left, top, right, bottom);
            if (bottom > max(t, 0.f) && top < min(b, root.height()) &&
                right > max(l, 0.f) && left < min(r, root.width()))
                ++shown;
        }
        return shown;
    }

    void afterSwap() {
        if (inPreferences)
            return;
        float y = body->y();
        trace("swap", "open=%d y=%.2f wave=%.4f rows=%zu icons=%zu scroll=%.1f titles=%d", panel.open, y, wave,
              bound, iconsReady, scroll.current, detailedTrace && panel.open ? visibleTitles() : -1);
        if (!panel.open)
            return;
        if (!feedback && wave > 0 && (reduce || bands[0]->y() < h - 1)) {
            feedback = true;
            trace("feedback");
        }
        if (!first && bound && y + resultsY + 32 < h) {
            first = true;
            trace("first_app", "rows=%zu", bound);
        }
        // A clipped last card can intersect the viewport without its centre
        // ever entering it (e.g. 1024x640 at 1.25x). Count reachable centres.
        int expected = min(int(matches.size()), max(0, int(ceil((list->height() - rowHeight / 2) / pitch))));
        if (!screen && first && expected > 0 && bound >= size_t(expected) &&
            y + resultsY + (expected - 1) * pitch + 32 < h) {
            screen = true;
            trace("viewport", "rows=%d bound=%zu icons=%zu", expected, bound, iconsReady);
        }
        if (screen && !iconsLogged && bound > 0 && iconsReady == bound) {
            iconsLogged = true;
            trace("viewport_icons", "rows=%zu", bound);
        }
        if (!settled && progress >= 1) {
            settled = true;
            trace("settled");
        }
    }
};

Panel::Panel(WaylandConnection &w, RenderContext &context, TextInputService &ime, AppIndex &apps, Sources &sources,
             const lazer::Look &look, wl_output *targetOutput)
    : Surface(w), output(targetOutput), scene(make_unique<Scene>(*this, ime, apps, sources, look)) {
    setRenderContext(&context);
    // These replace Surface's crop hooks: preserve both its viewport crop
    // and failure cleanup, including on fractionally scaled outputs.
    renderTarget().setBeforePresent([this](uint32_t width, uint32_t height) {
        applyViewportSource(width, height);
        if (scene->detailedTrace && scene->profiling())
            scene->cost.beforeSwap = Scene::ThreadSample::read();
        beforePresent = micros();
    });
    renderTarget().setPresentFailed([this] {
        clearViewportSource();
        beforePresent = 0;
    });
    setSceneRoot(&scene->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) {
        if (!scene->detailedTrace || !scene->profiling())
            return scene->prepare();
        const auto start = Scene::ThreadSample::read();
        scene->prepare();
        scene->cost.layout.add(Scene::ThreadSample::read() - start);
    });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
        requestUpdate();
    });
    setScaleChangedCallback([this](float) {
        scene->chromeDirty = true;
        requestUpdate();
    });
}
bool Panel::initialize() {
    const auto surfaceStart = micros();
    if (!createWlSurface())
        return false;
    const auto roleStart = micros();
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *data, zwlr_layer_surface_v1 *role, uint32_t serial, uint32_t w, uint32_t h) {
            const auto start = micros();
            zwlr_layer_surface_v1_ack_configure(role, serial);
            static_cast<Panel *>(data)->onConfigure(w, h);
            trace("panel_configure", "resize_us=%lld", micros() - start);
        },
        [](void *data, zwlr_layer_surface_v1 *) { static_cast<Panel *>(data)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_size(role, 0, 0);
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
    zwlr_layer_surface_v1_set_margin(role, insetTop, 0, insetBottom, 0);
    scene->dispatch.setTextInputContext(m_surface, &scene->ime, true);
    scene->dispatch.setCursorShapeCallback(
        [this](uint32_t serial, uint32_t shape) { m_connection.setCursorShape(serial, shape); });
    setRunning(true);
    trace("panel_setup", "scene_us=%lld surface_us=%lld role_us=%lld", surfaceStart - sceneStart,
          roleStart - surfaceStart, micros() - roleStart);
    return true;
}
Panel::~Panel() {
    setSceneRoot(nullptr);
    scene.reset();
    m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}
void Panel::coverReply(const string &line) {
    scene->cover.reply(line);
    requestUpdate();
}
void Panel::coverSessionFinished(const string &action, bool ok) {
    if (!scene)
        return;
    if (!scene->cover.active || scene->coverAction != action || scene->coverToken.empty())
        return;
    const string token = scene->coverToken;
    scene->coverToken.clear();
    scene->coverAction.clear();
    scene->cover.reply((ok ? "completed:" : "refused:") + token);
    requestUpdate();
}
bool Panel::coverActive() const {
    return scene && scene->cover.active;
}
void Panel::setInsets(int top, int bottom) {
    if (insetTop == top && insetBottom == bottom)
        return;
    insetTop = top;
    insetBottom = bottom;
    if (role && !scene->cover.active) {
        zwlr_layer_surface_v1_set_margin(role, insetTop, 0, insetBottom, 0);
        wl_surface_commit(m_surface);
        requestUpdate();
    }
}
void Panel::setScreenCornerRadius(int radius) {
    const int clamped = max(0, radius);
    if (screenCornerRadius_ == clamped)
        return;
    screenCornerRadius_ = clamped;
    requestUpdate();
}
void Panel::fullBleed(bool enabled) {
    m_connection.stopKeyRepeat();
    if (enabled) {
        scene->insetHeight = height();
        scene->topOffset = insetTop;
    } else if (focused && open) {
        scene->dispatch.setFocus(scene->editor->inputArea());
    }
    zwlr_layer_surface_v1_set_margin(role, enabled ? 0 : insetTop, 0, enabled ? 0 : insetBottom, 0);
    wl_surface_commit(m_surface);
    requestUpdate();
}
void Panel::setOpen(bool show) {
    if (scene->cover.active) {
        scene->cover.close(true);
        fullBleed(false);
    }
    if (open == show)
        return;
    open = show;
    if (show) {
        hostRequest.clear();
        returnState = {};
    }
    if (!show)
        m_connection.stopKeyRepeat();
    zwlr_layer_surface_v1_set_keyboard_interactivity(role, show ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                                : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    if (show)
        wl_surface_set_input_region(m_surface, nullptr);
    else
        setInputRegion({});
    wl_surface_commit(m_surface);
    scene->change(show);
    trace(show ? "opening" : "closing", "input=%d", show);
}
void Panel::restore(const ReturnState &state) {
    scene->editor->setValue(state.query);
    scene->category = state.category;
    scene->filter();
    auto &rows = scene->matches;
    auto match = ranges::find(rows, state.id, &App::id);
    if (match != rows.end())
        scene->navigate(int(match - rows.begin()));
}
void Panel::indexChanged() {
    if (scene->apps())
        scene->filter();
}
void Panel::sourcesChanged() {
    if (scene->sources.mode == Sources::Shortcuts) {
        scene->chromeDirty = true;
        if (scene->sources.shortcutStatus == Sources::ShortcutStatus::Done) {
            scene->sources.shortcutStatus = Sources::ShortcutStatus::Idle;
            setOpen(false);
            return;
        }
    }
    if (!scene->apps() && scene->listRevision != scene->sources.revision)
        scene->updateSource();
    else if (!scene->apps())
        requestUpdate();
}
void Panel::openPreferences() { scene->showPreferences(-1, false); }
bool Panel::editingPreferences() const { return scene->inPreferences; }
void Panel::preferencesChanged() {
    if (scene->preferences)
        scene->preferences->refresh();
    if (scene->apps() && !scene->editor->value().empty())
        scene->filter();
    requestUpdate();
}
void Panel::setLook(const lazer::Look &next) {
    static_cast<lazer::Look &>(*scene) = next;
    scene->recolorMounted();
    scene->chromeDirty = true;
    if (scene->preferences)
        scene->preferences->refresh();
    requestUpdate();
}
void Panel::selectMode(Sources::Mode mode) {
    scene->resumeLauncher();
    scene->switchMode(mode);
}
bool Panel::settled() const { return open && scene->settled; }
void Panel::render() {
    const auto start = scene->profiling() ? micros() : 0;
    const bool sample = start && scene->detailedTrace;
    const auto begin = sample ? Scene::ThreadSample::read() : Scene::ThreadSample{};
    beforePresent = 0;
    Surface::render();
    if (!beforePresent) {
        // beginFrame or eglQuerySurface may have aborted before the swap.
        trace("panel_present_skipped");
        return;
    }
    const auto end = start ? micros() : 0;
    const auto finish = sample ? Scene::ThreadSample::read() : Scene::ThreadSample{};
    scene->afterSwap();
    if (start) {
        // Host-side time, not a GPU fence. draw includes makeCurrent, text
        // and shader work; present includes swap and Surface bookkeeping.
        const auto &c = scene->cost;
        trace("frame_cost",
              "frame=%u chrome_us=%lld editor_us=%lld list_us=%lld icons_us=%lld "
              "prepare_us=%lld draw_us=%lld present_us=%lld",
              ++scene->swaps, c.chrome, c.editor, c.list, c.icons, c.prepare, beforePresent - start,
              end - beforePresent);
        if (sample) {
            const auto render = finish - begin;
            trace("frame_thread",
                  "frame=%u prepare_cpu_us=%lld draw_cpu_us=%lld present_cpu_us=%lld "
                  "minflt=%ld majflt=%ld voluntary=%ld involuntary=%ld",
                  scene->swaps, c.layout.cpu, (c.beforeSwap - begin).cpu, (finish - c.beforeSwap).cpu,
                  c.layout.minor + render.minor, c.layout.major + render.major,
                  c.layout.voluntary + render.voluntary, c.layout.involuntary + render.involuntary);
        }
        scene->cost = {};
    }
}
void Panel::onFrameCallbackDone() {
    trace("frame_callback");
    if (scene->moving)
        requestUpdate();
}
void Panel::focus(bool entered) {
    focused = entered;
    bool editable = entered && open && !scene->cover.active;
    if (editable && scene->inPreferences)
        scene->preferences->focus();
    else
        scene->dispatch.setFocus(editable ? scene->editor->inputArea() : nullptr);
    trace("focus", "entered=%d editable=%d", entered, editable);
}
bool Panel::ctrlHeld() const { return (m_connection.keyboardModifiers() & KeyMod::Ctrl) != 0; }
void Panel::pointer(const PointerEvent &e) { scene->pointer(e); }
void Panel::keyboard(const KeyboardEvent &e) { scene->keyboard(e); }

void warmRenderer(WaylandConnection &connection, RenderContext &context, float scale,
                  const function<bool()> &requestWaiting) {
    // Use the running renderer, not just Mesa's on-disk cache. This wl_surface
    // never gets a role, frame callback, input context or seat. One swap exercises
    // the normal EGL window path without mapping anything or waiting for a frame.
    trace("warm_begin", "scale=%.3f", scale);
    const auto start = micros();
    unique_ptr<wl_surface, decltype(&wl_surface_destroy)> surface(wl_compositor_create_surface(connection.compositor()),
                                                                  wl_surface_destroy);
    if (!surface)
        throw runtime_error("warm surface");
    auto region = wl_compositor_create_region(connection.compositor());
    if (!region)
        throw runtime_error("warm input region");
    wl_surface_set_input_region(surface.get(), region);
    wl_region_destroy(region);

    constexpr int width = 320, height = 176;
    long long present = 0;
    RenderTarget target;
    target.setBeforePresent([&](uint32_t, uint32_t) { present = micros(); });
    target.setPresentFailed([&] { present = 0; });
    target.create(surface.get(), context);
    target.setLogicalSize(width, height);
    target.setContentScale(scale);
    target.resize(lround(width * scale), lround(height * scale));
    if (!target.isReady())
        throw runtime_error("warm target");
    const auto layoutStart = micros();

    // Exercise the real rounded row, editor, CJK and Latin font weights,
    // clipped transformed geometry, and boxed loader on a small buffer.
    // Do not construct a Panel, request IME focus, or touch the user's index.
    Node root;
    // Match the non-full scissor used by the 85% launcher viewport.
    place(root, 8, 0, width - 16, height);
    root.setClipChildren(true);
    auto &renderer = target.renderer();
    auto curtain = box(root, lazer::Look{}.curtains[0]);
    place(*curtain, 0, 0, width * 1.5f, height);
    curtain->setRotation(angles[0] * pi / 180);
    auto header = box(root, railInk);
    place(*header, 0, 0, width, headerHeight);
    alignText(renderer, *label(*header, "启动器", 20, ink, FontWeight::Bold), 12, 28);
    alignText(renderer, *label(*header, "搜索应用", 12, inactive), 86, 31);
    // Font fallback and glyph atlases are specific to size and weight.
    // Warm the combinations actually measured by chrome(), not just the title.
    alignText(renderer, *label(*header, navTitles[0], 14, ink), 166, 18);
    alignText(renderer, *label(*header, chips[0], 12, ink, FontWeight::SemiBold), 166, 38);
    auto count = label(*header, "120", 10, accent, FontWeight::Bold);
    count->setFontFamily("monospace");
    alignText(renderer, *count, 198, 38);
    // Compact labels use different mask geometries than long heading strings.
    for (int k = 1; k < 10; ++k)
        alignText(renderer, *label(*header, chips[k], 12, muted), 4 + 30 * (k - 1), 50);
    for (int k = 1; k < 3; ++k)
        alignText(renderer, *label(*header, navTitles[k], 14, inactive), 50 * k, 10);
    alignText(renderer, *label(*header, "x", 14, muted), 202, 14);
    auto inactiveCount = label(*header, "0", 10, muted);
    inactiveCount->setFontFamily("monospace");
    alignText(renderer, *inactiveCount, 220, 14);
    auto editor = child<Input>(root);
    editor->setFrameVisible(false);
    editor->setFontSize(14);
    editor->setControlHeight(40);
    editor->setValue("Afloat");
    place(*editor, 0, headerHeight, width, 40);
    editor->layout(renderer);
    auto row = child<Row>(root);
    place(*row, 0, height - rowHeight, width, rowHeight);
    App sample;
    sample.title = "Afloat";
    sample.comment = "应用";
    row->assign(renderer, sample, width);
    auto outline = box(*row, transparent, 6);
    outline->setBorder(accent, 1.5f);
    outline->setSize(width, rowHeight);
    auto plate = box(root, withAlpha(ink, .7f), 8);
    place(*plate, width - 48, 6, 44, 44);
    auto ring = child<Ring>(*plate);
    place(*ring, 10.45f, 10.45f, 23.1f, 23.1f);
    ring->setThickness(3.3f);
    ring->setProgress(.75f);
    ring->setTrack(transparent);

    // Bundled, bounded SVGs prime both decode and upload. Submitting
    // an async Image and destroying it here would cancel the pending request.
    if (requestWaiting && requestWaiting()) {
        trace("warm_yield", "after=layout");
        return;
    }
    const auto iconStart = micros();
    auto icon = loadImageFile(iconRoot() + "/apps.svg", 28);
    const auto uploadStart = micros();
    bool uploaded = icon && row->icon->setSourceRaw(renderer, icon->rgba.data(), icon->rgba.size(), icon->width,
                                                    icon->height, icon->width * 4, PixmapFormat::RGBA);
    // Prime both symbolic (tinted) and full-colour image draws. Real app
    // textures include both power-of-two sizes and non-power-of-two SVGs.
    for (int size : {16, 22, 32}) {
        auto pixels = loadImageFile(iconRoot() + "/launcher.svg", size);
        if (!pixels)
            continue;
        auto image = child<Image>(root);
        place(*image, size * 5, 76, size, size);
        if (size != 32)
            image->setForegroundTint(fixedColorSpec(accent));
        image->setSourceRaw(renderer, pixels->rgba.data(), pixels->rgba.size(), pixels->width, pixels->height,
                            pixels->width * 4, PixmapFormat::RGBA);
    }
    if (requestWaiting && requestWaiting()) {
        trace("warm_yield", "after=upload");
        return;
    }
    const auto drawStart = micros();
    context.renderScene(target, &root);
    const auto end = micros();
    if (!present)
        throw runtime_error("warm swap skipped");
    trace("warm_end",
          "setup_us=%lld layout_us=%lld decode_us=%lld upload_and_variants_us=%lld icon=%d "
          "draw_us=%lld present_us=%lld total_us=%lld",
          layoutStart - start, iconStart - layoutStart, uploadStart - iconStart, drawStart - uploadStart, uploaded,
          present - drawStart, end - present, end - start);
}
