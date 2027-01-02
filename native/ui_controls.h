#pragma once
#include "feedback.h"
#include "power_policy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Host-agnostic shared UI primitives returning mounted nodes and local hit rects.
// Hosts own positioning offsets, clipping, scrolling, keyboard routing, animations, and actions.
namespace ui_controls {

using namespace lazer;

struct SwitchHandles {
    Box *track = nullptr;
    Box *knob = nullptr;
};

constexpr float kSwitchTrackW = 44.f;
constexpr float kSwitchTrackH = 20.f;
constexpr float kSwitchKnobSz = 14.f;

// Canonical dropdown / choice geometry (shared by SettingsPage, WallpaperPage, SystemPage, Flyout, OCR).
constexpr float kChoiceHeaderH = 52.f;
constexpr float kDropdownPitch = 30.f;
constexpr float kDropdownPad = 9.f;
constexpr float kDropdownGap = 5.f;
constexpr int kDropdownMaxVisible = 6;
constexpr float kDropdownMaxH = 200.f;

inline float segmentedModeHeight(bool compact) { return compact ? 38.f : 42.f; }
inline float actionRowHeight(bool compact) { return compact ? 38.f : 42.f; }
inline float energyChecklistHeight(bool compact) { return (compact ? 36.f : 40.f) * 3.f; }

inline float spinnerAngle(bool reduce) {
    if (reduce)
        return 0.f;
    return std::fmod(float(micros() % 960000) / 960000.f, 1.f) * 2.f * std::numbers::pi_v<float>;
}

inline std::string resolvedMonoFont(std::string_view monoFamily) {
    return monoFamily.empty() ? std::string("monospace") : std::string(monoFamily);
}

inline float switchKnobX(float trackX, float progress) {
    return trackX + 3.f + unit(progress) * (kSwitchTrackW - kSwitchKnobSz - 6.f);
}

inline float measureToggleCardHeight(Renderer &r, float w, std::string_view subtitle) {
    if (subtitle.empty())
        return 44.f;
    const float padX = 12.f;
    const float textW = std::max(1.f, w - padX - 64.f);
    Label probe;
    probe.setFontSize(10.f);
    probe.setText(subtitle);
    probe.setMaxWidth(textW);
    probe.setMaxLines(2);
    probe.setHitTestVisible(false);
    probe.measure(r);
    return probe.height() > 16.f ? std::max(48.f, std::ceil(28.f + probe.height() + 8.f)) : 48.f;
}

inline SwitchHandles mountSwitch(Node &parent, float x, float y, bool checked, const Look &look) {
    SwitchHandles out;
    out.track = box(parent, checked ? look.accent : look.toggleOff, kSwitchTrackH * 0.5f);
    place(*out.track, x, y, kSwitchTrackW, kSwitchTrackH);
    out.track->setTransformOrigin(kSwitchTrackW * 0.5f, kSwitchTrackH * 0.5f);
    if (checked)
        out.track->setBorder(look.accent, 1.5f);
    out.knob = box(*out.track, checked ? look.onPrimary : look.muted, kSwitchKnobSz * 0.5f);
    place(*out.knob, switchKnobX(0.f, checked ? 1.f : 0.f), 3.f, kSwitchKnobSz, kSwitchKnobSz);
    return out;
}

inline void syncSwitch(const SwitchHandles &sw, float x, float y, float progress, const Look &look,
                       float hoverLevel = 0.f, float pressLevel = 0.f) {
    const float p = unit(progress);
    if (sw.track) {
        place(*sw.track, x, y, kSwitchTrackW, kSwitchTrackH);
        sw.track->setTransformOrigin(kSwitchTrackW * 0.5f, kSwitchTrackH * 0.5f);
        sw.track->setScale(1.f - 0.015f * unit(pressLevel));
        sw.track->setFill(lerpColor(look.toggleOff, look.accent, p));
        const float borderA = std::max(unit(hoverLevel), p);
        if (borderA > 0.01f)
            sw.track->setBorder(withAlpha(look.accent, borderA), 1.5f);
        else
            sw.track->clearBorder();
    }
    if (sw.knob) {
        sw.knob->setFill(lerpColor(look.muted, look.onPrimary, p));
        place(*sw.knob, switchKnobX(0.f, p), 3.f, kSwitchKnobSz, kSwitchKnobSz);
    }
}

inline void syncSwitch(const SwitchHandles &sw, float x, float y, bool checked, const Look &look,
                       float hoverLevel = 0.f) {
    syncSwitch(sw, x, y, checked ? 1.f : 0.f, look, hoverLevel, 0.f);
}

inline Node *addSpinner(Node &parent, float x, float y, float size, const Look &look) {
    auto *sp = child<Node>(parent);
    place(*sp, x, y, size, size);
    sp->setTransformOrigin(size * 0.5f, size * 0.5f);
    auto *ringBg = box(*sp, transparent, size * 0.5f);
    ringBg->setBorder(withAlpha(look.accent, .28f), 1.8f);
    place(*ringBg, 0.f, 0.f, size, size);
    const float dot = std::max(3.f, std::round(size * 0.28f));
    place(*box(*sp, look.accent, dot * 0.5f), std::round((size - dot) * 0.5f), 0.f, dot, dot);
    return sp;
}

inline void recolorSpinner(Node *sp, const Look &look) {
    if (!sp || sp->children().size() < 2)
        return;
    if (auto *ringBg = dynamic_cast<Box *>(sp->children()[0].get()))
        ringBg->setBorder(withAlpha(look.accent, .28f), 1.8f);
    if (auto *dot = dynamic_cast<Box *>(sp->children()[1].get()))
        dot->setFill(look.accent);
}

struct ToggleCardResult {
    Node *row = nullptr;
    SwitchHandles sw;
    float height = 44.f;
    float radius = cardRadius;
};

inline ToggleCardResult buildToggleCard(Node &parent, Renderer &r, float x, float y, float w, std::string_view title,
                                        std::string_view subtitle, bool checked, const Look &look, bool enabled = true,
                                        bool compact = false) {
    ToggleCardResult res;
    const bool twoLine = !subtitle.empty();
    const float padX = 12.f;
    const float textW = std::max(1.f, w - padX - 64.f);
    const float titleSize = twoLine ? 12.f : (compact ? 12.f : 13.f);
    const float subSize = 10.f;
    const float h = measureToggleCardHeight(r, w, subtitle);

    auto *row = child<Node>(parent);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    if (!enabled)
        row->setOpacity(kDisabledOpacity);
    place(*box(*row, look.face, cardRadius), 0.f, 0.f, w, h);
    res.sw = mountSwitch(*row, w - padX - kSwitchTrackW, std::round((h - kSwitchTrackH) * 0.5f), checked, look);

    auto *tl = label(*row, title, titleSize, enabled ? look.ink : look.muted, FontWeight::Normal);
    tl->setMaxWidth(textW);
    alignText(r, *tl, padX, twoLine ? 17.f : h * 0.5f);

    if (twoLine) {
        auto *sl = child<Label>(*row);
        sl->setFontSize(subSize);
        sl->setText(subtitle);
        sl->setColor(look.muted);
        sl->setMaxWidth(textW);
        sl->setMaxLines(2);
        sl->setHitTestVisible(false);
        sl->measure(r);
        sl->setPosition(std::round(padX), std::round(28.f));
    }

    res.row = row;
    res.height = h;
    res.radius = cardRadius;
    return res;
}

// ============================================================================
// Generalized N-way Segmented Controls (Immediate + Retained)
// ============================================================================

struct SegmentHit {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    float radius = choiceRadius;
    bool selected = false;
    Color hoverColor{};
};

struct SegmentedBarResult {
    float height = 42.f;
    std::vector<SegmentHit> items;
};

struct SegmentedModeResult {
    float height = 42.f;
    std::array<SegmentHit, 3> items{};
};

inline SegmentedBarResult buildSegmentedBar(Node &parent, Renderer &r, float x, float y, float w,
                                            std::span<const std::pair<const char *, const char *>> opts,
                                            float slidePos, const Look &look, bool enabled = true,
                                            bool compact = false, bool nestedInCard = false, bool mono = false,
                                            std::string_view monoFamily = "monospace", float heightOverride = 0.f) {
    SegmentedBarResult res;
    const int n = int(opts.size());
    if (n <= 0) {
        res.height = 0.f;
        return res;
    }
    const float outerH = heightOverride > 0.f ? heightOverride : (compact ? 38.f : 42.f);
    const float pad = outerH <= 30.f ? 2.f : 4.f;
    const float innerH = std::max(1.f, outerH - 2.f * pad);
    const float cell = std::max(1.f, (w - 2.f * pad) / float(n));
    const float pillR = outerH <= 30.f ? 4.f : choiceRadius;
    const float wellR = nestedInCard ? choiceRadius : (outerH <= 30.f ? choiceRadius : 7.f);
    const float fontSize = compact || outerH <= 32.f ? 11.f : 12.f;

    auto *wrap = child<Node>(parent);
    place(*wrap, x, y, w, outerH);
    if (!enabled)
        wrap->setOpacity(kDisabledOpacity);
    place(*box(*wrap, nestedInCard ? look.track : look.face, wellR), 0.f, 0.f, w, outerH);
    const float clampedSlide = std::clamp(slidePos, 0.f, float(std::max(0, n - 1)));
    place(*box(*wrap, look.accent, pillR), pad + clampedSlide * cell, pad, cell, innerH);
    const Color primaryHover = primaryHoverVeil(look);
    const Color normalHover = actionHoverVeil(look);
    const std::string monoFont = mono ? resolvedMonoFont(monoFamily) : std::string{};
    res.items.reserve(size_t(n));
    for (int i = 0; i < n; ++i) {
        const float cx = pad + float(i) * cell;
        const bool sel = std::fabs(clampedSlide - float(i)) < 0.5f;
        const Color fg = sel ? look.onPrimary : (enabled ? look.ink : look.muted);
        auto *lbl = label(*wrap, opts[size_t(i)].second, fontSize, fg, FontWeight::SemiBold);
        if (mono)
            lbl->setFontFamily(monoFont);
        lbl->setMaxWidth(std::max(1.f, cell - 6.f));
        alignText(r, *lbl, cx + cell * 0.5f, outerH * 0.5f, true);
        res.items.push_back({x + cx, y + pad, cell, innerH, pillR, sel, sel ? primaryHover : normalHover});
    }
    res.height = outerH;
    return res;
}

inline SegmentedModeResult buildSegmentedMode(Node &parent, Renderer &r, float x, float y, float w,
                                              const std::array<std::pair<const char *, const char *>, 3> &opts,
                                              float slidePos, const Look &look, bool enabled = true,
                                              bool compact = false) {
    auto bar = buildSegmentedBar(parent, r, x, y, w, std::span<const std::pair<const char *, const char *>>(opts),
                                 slidePos, look, enabled, compact);
    SegmentedModeResult res;
    res.height = bar.height;
    for (size_t i = 0; i < 3 && i < bar.items.size(); ++i)
        res.items[i] = bar.items[i];
    return res;
}

struct RetainedSegmentedStrip {
    struct Pill {
        Box *bg = nullptr;
        Label *lbl = nullptr;
        Pulse flash{};
        Tween hover{}, pressed{};
    };

    Box *well = nullptr;
    Box *activePill = nullptr;
    Tween slide{};
    bool slideInit = false;
    bool nestedInCard = true;
    float pillRadius = 4.f;
    std::vector<Pill> pills;

    void mount(Node &parent, std::span<const std::string_view> labels, const Look &look, bool nested = true,
               float radius = 4.f) {
        nestedInCard = nested;
        pillRadius = radius;
        well = box(parent, nested ? look.track : look.face, nested ? choiceRadius : 7.f);
        activePill = box(*well, look.accent, pillRadius);
        activePill->setZIndex(1);
        pills.clear();
        pills.resize(labels.size());
        for (size_t i = 0; i < labels.size(); ++i) {
            auto &p = pills[i];
            p.bg = box(*well, transparent, pillRadius);
            p.bg->setZIndex(2);
            p.lbl = label(*p.bg, labels[i], 11.f, look.ink, FontWeight::SemiBold);
            p.lbl->setZIndex(2);
            p.flash.mount(*p.bg, look, pillRadius);
        }
        slideInit = false;
    }

    void resetNodes() {
        well = activePill = nullptr;
        pills.clear();
        slideInit = false;
    }

    void resetSlide() { slideInit = false; }

    void setVisible(bool vis) {
        if (well)
            well->setVisible(vis);
    }

    void recolor(const Look &look) {
        if (!well)
            return;
        well->setFill(nestedInCard ? look.track : look.face);
        if (activePill)
            activePill->setFill(look.accent);
        for (auto &p : pills)
            p.flash.recolor(look, pillRadius);
    }

    void flash(int idx, bool reduce) {
        if (idx >= 0 && idx < int(pills.size()))
            pills[size_t(idx)].flash.restart(reduce);
    }

    int hitIndex(float lx, float ly, float x, float y, float w, float h) const {
        if (pills.empty() || lx < x || lx >= x + w || ly < y || ly >= y + h)
            return -1;
        const float cell = w / float(pills.size());
        return std::clamp(int((lx - x) / std::max(1.f, cell)), 0, int(pills.size()) - 1);
    }

    void layout(Renderer &r, float x, float y, float w, float h, int activeIdx, int hoveredIdx, int pressedIdx,
                const Look &look, bool &moving) {
        if (!well || pills.empty())
            return;
        const int n = int(pills.size());
        const int clampedActive = std::clamp(activeIdx, 0, n - 1);
        const float pad = h <= 30.f ? 2.f : 4.f;
        const float innerH = std::max(1.f, h - 2.f * pad);
        const float cell = (w - 2.f * pad) / float(n);

        place(*well, x, y, w, h);
        well->setFill(nestedInCard ? look.track : look.face);
        if (!slideInit) {
            slide.jump(float(clampedActive));
            slideInit = true;
        } else {
            slide.target(float(clampedActive));
        }
        moving |= slide.advance(barFillSettle, look.reduce);
        place(*activePill, pad + slide.current * cell, pad, std::max(1.f, cell), innerH);
        activePill->setFill(look.accent);

        const Color aHover = actionHoverVeil(look);
        const Color aHover0 = withAlpha(aHover, 0.f);
        for (int i = 0; i < n; ++i) {
            auto &p = pills[size_t(i)];
            const bool isSel = (i == clampedActive);
            p.hover.target(hoveredIdx == i && !isSel ? 1.f : 0.f);
            p.pressed.target(pressedIdx == i ? 1.f : 0.f);
            moving |= p.hover.advance(fast, look.reduce);
            moving |= p.pressed.advance(fast, look.reduce);
            const float pw = std::max(1.f, cell);
            place(*p.bg, pad + float(i) * cell, pad, pw, innerH);
            p.bg->setFill(lerpColor(aHover0, aHover, p.hover.current));
            p.bg->setTransformOrigin(pw * 0.5f, innerH * 0.5f);
            p.bg->setScale(1.f - 0.015f * p.pressed.current);
            p.lbl->setColor(isSel ? look.onPrimary : lerpColor(look.muted, look.ink, p.hover.current));
            p.lbl->setMaxWidth(std::max(1.f, pw - 6.f));
            alignText(r, *p.lbl, pw * 0.5f, innerH * 0.5f, true);
            moving |= p.flash.draw(0.f, 0.f, pw, innerH);
        }
    }
};

// ============================================================================
// Canonical Action Row & Action Button (Immediate + Retained)
// ============================================================================

struct ActionRowResult {
    Node *row = nullptr;
    Node *spinner = nullptr;
    float height = 42.f;
    float radius = cardRadius;
};

inline ActionRowResult buildActionRow(Node &parent, Renderer &r, float x, float y, float w, std::string_view title,
                                      std::string_view icon, const Look &look, bool busy = false,
                                      bool enabled = true, std::optional<float> expansion = std::nullopt,
                                      bool compact = false) {
    ActionRowResult res;
    const float h = compact ? 38.f : 42.f;
    const float iconSize = 16.f;
    const float iconX = compact ? 12.f : 14.f;
    const float titleX = iconX + iconSize + 10.f;
    const float rightReserve = expansion ? 38.f : 14.f;
    const Color tint = blendColor(look.accent, look.ink, look.light ? .36f : .32f);

    auto *row = child<Node>(parent);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    if (!enabled)
        row->setOpacity(kDisabledOpacity);
    place(*box(*row, actionSurface(look), cardRadius), 0.f, 0.f, w, h);
    if (busy) {
        res.spinner = addSpinner(*row, iconX, std::round((h - iconSize) * 0.5f), iconSize, look);
    } else if (!icon.empty()) {
        sidebarSvg(*row, r, icon, iconSize, enabled ? tint : look.muted)
            ->setPosition(iconX, std::round((h - iconSize) * 0.5f));
    }
    auto *tl = label(*row, title, compact ? 12.f : 13.f, enabled ? look.ink : look.muted, FontWeight::SemiBold);
    tl->setMaxWidth(std::max(1.f, w - titleX - rightReserve));
    alignText(r, *tl, titleX, h * 0.5f);
    if (expansion) {
        auto *arrow = child<Node>(*row);
        place(*arrow, w - 30.f, std::round((h - 14.f) * 0.5f), 14.f, 14.f);
        arrow->setTransformOrigin(7.f, 7.f);
        arrow->setRotation(-1.5707963f * (1.f - *expansion));
        svg(*arrow, r, "chevron-down.svg", 14.f, tint)->setPosition(0.f, 0.f);
    }
    res.row = row;
    res.height = h;
    res.radius = cardRadius;
    return res;
}

struct ActionButtonResult {
    Node *row = nullptr;
    Node *spinner = nullptr;
    float height = 38.f;
    float radius = choiceRadius;
    Color hoverColor{};
};

inline ActionButtonResult buildActionButton(Node &parent, Renderer &r, float x, float y, float w,
                                            std::string_view labelTxt, std::string_view iconSvg, const Look &look,
                                            bool active = false, bool enabled = true, bool busy = false,
                                            bool danger = false, bool selected = false, bool compact = false,
                                            bool inlineNested = false, float heightOverride = 0.f) {
    ActionButtonResult res;
    const float h = heightOverride > 0.f ? heightOverride : (compact ? 36.f : 38.f);
    const bool primary = active && enabled && !danger && !selected;
    const Color fill = danger ? dangerSurface(look)
                       : selected ? look.selectedFill
                       : primary ? look.accent
                                 : (inlineNested ? inlineActionSurface(look) : actionSurface(look));
    const Color fg = danger ? look.error : primary ? look.onPrimary : enabled ? look.ink : look.muted;

    auto *row = child<Node>(parent);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    if (!enabled)
        row->setOpacity(kDisabledButtonOpacity);
    place(*box(*row, fill, choiceRadius), 0.f, 0.f, w, h);

    auto *lbl = label(*row, labelTxt, (compact || h <= 30.f) ? 11.f : 12.f, fg, FontWeight::Bold);
    const bool hasLead = busy || !iconSvg.empty();
    lbl->setMaxWidth(std::max(1.f, w - (hasLead ? 34.f : 12.f)));
    lbl->measure(r);
    const float groupW = lbl->width() + (hasLead ? 20.f : 0.f);
    const float gx = std::round((w - groupW) * 0.5f);
    if (busy) {
        res.spinner = addSpinner(*row, gx, std::round((h - 14.f) * 0.5f), 14.f, look);
    } else if (!iconSvg.empty()) {
        sidebarSvg(*row, r, iconSvg, 14.f, fg)->setPosition(gx, std::round((h - 14.f) * 0.5f));
    }
    lbl->setPosition(gx + (hasLead ? 20.f : 0.f), std::round((h - lbl->height()) * 0.5f));

    res.row = row;
    res.height = h;
    res.radius = choiceRadius;
    res.hoverColor = primary ? primaryHoverVeil(look) : actionHoverVeil(look);
    return res;
}

struct RetainedActionButton {
    Box *bg = nullptr;
    Image *icon = nullptr;
    Node *spinner = nullptr;
    Label *lbl = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{};
    float radius = choiceRadius;

    void mount(Node &parent, Renderer &r, std::string_view iconFile, std::string_view text, const Look &look,
               float cornerRadius = choiceRadius, float fontSize = 12.f, FontWeight weight = FontWeight::Bold) {
        radius = cornerRadius;
        bg = box(parent, actionSurface(look), radius);
        bg->setZIndex(2);
        if (!iconFile.empty()) {
            icon = svg(*bg, r, std::string(iconFile), 14.f, look.ink);
            icon->setZIndex(2);
        }
        spinner = addSpinner(*bg, 0.f, 0.f, 14.f, look);
        spinner->setZIndex(2);
        spinner->setVisible(false);
        if (!text.empty()) {
            lbl = label(*bg, text, fontSize, look.ink, weight);
            lbl->setZIndex(2);
        }
        flash.mount(*bg, look, radius);
    }

    void resetNodes() {
        bg = nullptr;
        icon = nullptr;
        spinner = nullptr;
        lbl = nullptr;
        flash = {};
    }

    void setVisible(bool v) {
        if (bg)
            bg->setVisible(v);
    }

    void recolor(const Look &look) {
        if (!bg)
            return;
        recolorSpinner(spinner, look);
        flash.recolor(look, radius);
    }

    void triggerFlash(bool reduce) { flash.restart(reduce); }

    void draw(Renderer &r, float x, float y, float w, float h, bool hovered, bool isPressed, bool enabled, bool busy,
              bool primary, bool inlineNested, bool selected, float spinAngle, const Look &look, bool &moving,
              std::optional<std::string_view> textOverride = std::nullopt, bool showIcon = true) {
        if (!bg)
            return;
        hover.target(enabled && !busy && hovered ? 1.f : 0.f);
        pressed.target(enabled && !busy && isPressed ? 1.f : 0.f);
        moving |= hover.advance(fast, look.reduce);
        moving |= pressed.advance(fast, look.reduce);

        const bool isPrimary = primary && enabled && !selected;
        const Color base = selected ? look.selectedFill
                           : isPrimary ? look.accent
                                       : (inlineNested ? inlineActionSurface(look) : actionSurface(look));
        const Color veil = isPrimary ? primaryHoverVeil(look) : actionHoverVeil(look);
        const Color hoverFill = compositeVeil(base, veil);
        const Color fg = isPrimary ? look.onPrimary : (enabled ? look.ink : look.muted);

        place(*bg, x, y, w, h);
        bg->setFill(lerpColor(base, hoverFill, hover.current));
        bg->setOpacity(enabled ? (busy ? kBusyButtonOpacity : 1.f) : kDisabledButtonOpacity);
        bg->setTransformOrigin(w * 0.5f, h * 0.5f);
        bg->setScale(1.f - 0.015f * pressed.current);

        const bool hasText = lbl != nullptr;
        const bool hasIcon = icon != nullptr && showIcon;
        if (lbl && textOverride)
            lbl->setText(*textOverride);

        if (!hasText) {
            // Icon-only button
            if (icon)
                icon->setVisible(!busy && showIcon);
            if (spinner)
                spinner->setVisible(busy);
            if (busy && spinner) {
                place(*spinner, std::round((w - 14.f) * 0.5f), std::round((h - 14.f) * 0.5f), 14.f, 14.f);
                spinner->setRotation(spinAngle);
                if (!look.reduce)
                    moving = true;
            } else if (icon && showIcon) {
                icon->setPosition(std::round((w - 14.f) * 0.5f), std::round((h - 14.f) * 0.5f));
                icon->setForegroundTint(fixedColorSpec(fg));
            }
        } else {
            const bool showLead = busy || hasIcon;
            lbl->setColor(fg);
            lbl->setMaxWidth(std::max(1.f, w - (showLead ? 30.f : 12.f)));
            lbl->measure(r);
            const float groupW = lbl->width() + (showLead ? 20.f : 0.f);
            const float gx = std::round((w - groupW) * 0.5f);
            if (icon)
                icon->setVisible(!busy && hasIcon);
            if (spinner)
                spinner->setVisible(busy);
            if (busy && spinner) {
                place(*spinner, gx, std::round((h - 14.f) * 0.5f), 14.f, 14.f);
                spinner->setRotation(spinAngle);
                if (!look.reduce)
                    moving = true;
            } else if (icon && hasIcon) {
                icon->setPosition(gx, std::round((h - 14.f) * 0.5f));
                icon->setForegroundTint(fixedColorSpec(fg));
            }
            lbl->setPosition(gx + (showLead ? 20.f : 0.f), std::round((h - lbl->height()) * 0.5f));
        }
        moving |= flash.draw(0.f, 0.f, w, h);
    }
};

// ============================================================================
// Canonical Inline Choice / Dropdown Controls (Immediate + Retained)
// ============================================================================

inline Color dropdownMenuBg(const Look &look) { return withAlpha(look.surface, 0xF5 / 255.f); }

inline float dropdownFullHeight(int count) {
    return std::min(kDropdownMaxH, float(std::max(0, count)) * kDropdownPitch + kDropdownPad * 2.f);
}

struct DropdownOption {
    std::string label;
    std::string tag;
};

struct ChoiceCardResult {
    Node *row = nullptr;
    Box *card = nullptr;
    float height = kChoiceHeaderH;
    float radius = choiceRadius;
};

// Compact form row: the setting name, not the selected value, anchors the scan column.
inline float layoutChoiceLabels(Renderer &r, Label *name, Label *current, float w, bool selectable) {
    const float right = w - (selectable ? 36.f : 12.f);
    name->setMaxWidth(right - 12.f);
    current->setMaxWidth(right - 12.f);
    current->setMaxLines(0);
    name->measure(r);
    current->measure(r);
    const bool stacked = name->width() + current->width() + 28.f > right;
    const float h = stacked ? std::max(kChoiceHeaderH, 36.f + current->height()) : 40.f;
    alignText(r, *name, 12.f, stacked ? 15.f : h * 0.5f);
    alignText(r, *current, stacked ? 12.f : right - current->width(), stacked ? 26.f + current->height() * 0.5f : h * 0.5f);
    return h;
}

inline ChoiceCardResult buildChoiceRow(Node &parent, Renderer &r, float x, float y, float w, std::string_view title,
                                       std::string_view value, bool open, const Look &look, bool selectable) {
    auto *row = child<Node>(parent);
    auto *name = label(*row, title, 13.f, look.ink, FontWeight::Normal);
    auto *current = label(*row, value, 13.f, selectable ? look.ink : look.muted, FontWeight::Normal);
    const float h = layoutChoiceLabels(r, name, current, w, selectable);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    auto *card = box(*row, look.face, cardRadius);
    card->setZIndex(-1);
    place(*card, 0.f, 0.f, w, h);
    if (open)
        card->setBorder(look.accent, 2.f);
    if (selectable)
        svg(*row, r, open ? "chevron-up.svg" : "chevron-down.svg", 16.f, open ? look.accent : look.inactive)
            ->setPosition(w - 28.f, h * 0.5f - 8.f);
    return {row, card, h, cardRadius};
}

inline ChoiceCardResult buildChoiceCard(Node &parent, Renderer &r, float x, float y, float w, std::string_view title,
                                        std::string_view value, bool open, const Look &look, bool enabled = true,
                                        bool valueMono = false, std::string_view monoFamily = "monospace") {
    ChoiceCardResult res;
    auto *row = child<Node>(parent);
    place(*row, x, y, w, kChoiceHeaderH);
    row->setTransformOrigin(w * 0.5f, kChoiceHeaderH * 0.5f);
    if (!enabled)
        row->setOpacity(kDisabledOpacity);

    auto *card = box(*row, look.controlSurface, choiceRadius);
    place(*card, 0.f, 0.f, w, kChoiceHeaderH);
    if (open)
        card->setBorder(look.accent, 2.f);

    auto *tl = label(*row, title, 11.f, look.inactive, FontWeight::Normal);
    tl->setMaxWidth(std::max(1.f, w - 44.f));
    alignText(r, *tl, 12.f, 14.f);

    auto *vl = label(*row, value, 14.f, enabled ? look.ink : look.muted, FontWeight::SemiBold);
    if (valueMono)
        vl->setFontFamily(resolvedMonoFont(monoFamily));
    vl->setMaxWidth(std::max(1.f, w - 44.f));
    alignText(r, *vl, 12.f, 35.f);

    svg(*row, r, open ? "chevron-up.svg" : "chevron-down.svg", 16.f, open ? look.accent : look.inactive)
        ->setPosition(w - 28.f, 18.f);

    res.row = row;
    res.card = card;
    res.height = kChoiceHeaderH;
    res.radius = choiceRadius;
    return res;
}

struct DropdownItemHit {
    int index = 0;
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    bool selected = false;
    Color hoverColor{};
};

struct DropdownMenuResult {
    Box *menu = nullptr;
    float fullHeight = 0.f;
    float visibleHeight = 0.f;
    int visibleCount = 0;
    std::vector<DropdownItemHit> items;
};

inline DropdownMenuResult buildDropdownMenu(Node &parent, Renderer &r, float x, float y, float w,
                                            std::span<const DropdownOption> opts, int selectedIndex, int firstVisible,
                                            float revealFrac, const Look &look, bool valueMono = false,
                                            std::string_view monoFamily = "monospace", int zIndex = 30,
                                            std::string_view note = {}, int focusedIndex = -1) {
    DropdownMenuResult res;
    const int total = int(opts.size());
    if (total <= 0)
        return res;
    const int visCount = std::min(kDropdownMaxVisible, total);
    const int first = std::clamp(firstVisible, 0, std::max(0, total - visCount));
    const float noteH = note.empty() ? 0.f : 26.f;
    res.fullHeight = dropdownFullHeight(total) + noteH;
    res.visibleHeight = res.fullHeight * unit(revealFrac);
    res.visibleCount = visCount;

    auto *menu = box(parent, dropdownMenuBg(look), choiceRadius);
    menu->setClipChildren(true);
    menu->setZIndex(zIndex);
    place(*menu, x, y, w, res.visibleHeight);
    if (revealFrac > 0.05f)
        menu->setBorder(look.accent, 2.f);

    if (!note.empty()) {
        auto *line = label(*menu, note, 12.f, look.muted, FontWeight::Normal);
        line->setMaxWidth(w - 24.f);
        alignText(r, *line, 12.f, noteH * 0.5f + 3.f);
    }
    const float itemW = std::max(1.f, w - kDropdownPad * 2.f);
    const Color selFg = readableTextColorForBackground(look.accent);
    const Color priHover = primaryHoverVeil(look);
    const Color normHover = actionHoverVeil(look);
    const std::string monoFont = valueMono ? resolvedMonoFont(monoFamily) : std::string{};

    res.items.reserve(size_t(visCount));
    for (int n = 0; n < visCount; ++n) {
        const int idx = first + n;
        const auto &opt = opts[size_t(idx)];
        const float iy = noteH + kDropdownPad + float(n) * kDropdownPitch;
        const bool sel = (idx == selectedIndex);
        if (sel)
            place(*box(*menu, look.accent, choiceRadius), kDropdownPad, iy, itemW, kDropdownPitch);

        if (idx == focusedIndex) {
            auto *ring = box(*menu, transparent, choiceRadius);
            ring->setBorder(sel ? selFg : look.accent, 1.5f);
            place(*ring, kDropdownPad, iy, itemW, kDropdownPitch);
        }
        float rightEdge = kDropdownPad + itemW - 12.f;
        if (!opt.tag.empty()) {
            auto *tagL = label(*menu, opt.tag, 10.f, sel ? withAlpha(selFg, 0.85f) : look.muted, FontWeight::Normal);
            tagL->measure(r);
            tagL->setPosition(std::round(rightEdge - tagL->width()),
                              std::round(iy + (kDropdownPitch - tagL->height()) * 0.5f));
            rightEdge -= tagL->width() + 8.f;
        }

        auto *tl = label(*menu, opt.label, 13.f, sel ? selFg : look.ink,
                         sel ? FontWeight::SemiBold : FontWeight::Normal);
        if (valueMono)
            tl->setFontFamily(monoFont);
        tl->setMaxWidth(std::max(1.f, rightEdge - (kDropdownPad + 15.f)));
        alignText(r, *tl, kDropdownPad + 15.f, iy + kDropdownPitch * 0.5f);

        res.items.push_back({idx, kDropdownPad, iy, itemW, kDropdownPitch, sel, sel ? priHover : normHover});
    }

    if (total > kDropdownMaxVisible && res.visibleHeight > 24.f) {
        const float contentLen = float(total) * kDropdownPitch + kDropdownPad * 2.f + noteH;
        const float maxScroll = std::max(0.f, float(total - visCount) * kDropdownPitch);
        mountScrollbar(*menu, w, res.fullHeight, contentLen, float(first) * kDropdownPitch, maxScroll, look, false);
    }

    res.menu = menu;
    return res;
}

struct InlineDropdownState {
    std::string openId;
    std::string activeId;
    int firstOption = 0;
    Tween reveal{};

    bool isOpen() const { return !openId.empty(); }
    bool isOpenFor(std::string_view id) const { return openId == id; }
    bool isVisibleFor(std::string_view id) const {
        return !activeId.empty() && activeId == id && (openId == id || reveal.current > 0.005f);
    }

    void open(std::string_view id, int selectedIdx, int totalCount, bool reduce) {
        openId = std::string(id);
        activeId = openId;
        const int vis = std::min(kDropdownMaxVisible, std::max(0, totalCount));
        firstOption = std::clamp(selectedIdx - vis / 2, 0, std::max(0, totalCount - vis));
        if (reduce) {
            reveal.jump(1.f);
        } else {
            reveal.jump(0.f);
            reveal.target(1.f);
        }
    }

    void toggle(std::string_view id, int selectedIdx, int totalCount, bool reduce) {
        if (openId == id)
            close(reduce);
        else
            open(id, selectedIdx, totalCount, reduce);
    }

    void close(bool reduce) {
        openId.clear();
        if (reduce) {
            activeId.clear();
            reveal.jump(0.f);
        } else {
            reveal.target(0.f);
        }
    }

    void jumpClosed() {
        openId.clear();
        activeId.clear();
        firstOption = 0;
        reveal.jump(0.f);
    }

    bool advance(bool reduce) {
        if (activeId.empty())
            return false;
        const bool anim = reveal.advance(medium, reduce);
        if (openId.empty() && !anim && reveal.current <= 0.005f) {
            activeId.clear();
            reveal.jump(0.f);
        }
        return anim;
    }

    bool scrollWheel(float delta, int totalCount) {
        if (totalCount <= kDropdownMaxVisible)
            return false;
        const int maxFirst = std::max(0, totalCount - kDropdownMaxVisible);
        const int next = std::clamp(firstOption + (delta < 0.f ? -1 : 1), 0, maxFirst);
        if (next == firstOption)
            return true;
        firstOption = next;
        return true;
    }
};

struct RetainedDropdownMenu {
    struct Slot {
        Box *face = nullptr;
        Label *text = nullptr;
        Pulse flash{};
        Tween hover{};
    };

    Box *menu = nullptr;
    std::array<Slot, kDropdownMaxVisible> slots{};
    Box *scrollThumb = nullptr;
    Tween reveal{};
    float targetHeight = 0.f;
    int firstOption = 0;
    int visibleCount = 0;
    bool isOpen = false;

    void mount(Node &parent, const Look &look, int zIndex = 30) {
        menu = box(parent, dropdownMenuBg(look), choiceRadius);
        menu->setClipChildren(true);
        menu->setZIndex(zIndex);
        menu->setBorder(look.accent, 2.f);
        menu->setVisible(false);
        for (auto &s : slots) {
            s.face = box(*menu, transparent, choiceRadius);
            s.text = label(*s.face, "", 14.f, look.ink);
            s.flash.mount(*s.face, look, choiceRadius);
        }
        scrollThumb = box(*menu, scrollbarThumbColor(look, false), scrollbarWidth * 0.5f);
        scrollThumb->setHitTestVisible(false);
        scrollThumb->setZIndex(5);
        scrollThumb->setVisible(false);
    }

    void resetNodes() {
        menu = nullptr;
        scrollThumb = nullptr;
        for (auto &s : slots)
            s = {};
        isOpen = false;
        targetHeight = 0.f;
        visibleCount = 0;
        firstOption = 0;
        reveal.jump(0.f);
    }

    void recolor(const Look &look) {
        if (!menu)
            return;
        menu->setFill(dropdownMenuBg(look));
        menu->setBorder(look.accent, 2.f);
        for (auto &s : slots)
            s.flash.recolor(look, choiceRadius);
        if (scrollThumb)
            scrollThumb->setFill(scrollbarThumbColor(look, false));
    }

    void open(int selectedIdx, int totalCount, bool reduce) {
        isOpen = true;
        visibleCount = std::min(kDropdownMaxVisible, std::max(0, totalCount));
        targetHeight = dropdownFullHeight(totalCount);
        firstOption = std::clamp(selectedIdx - visibleCount / 2, 0, std::max(0, totalCount - visibleCount));
        if (reduce) {
            reveal.jump(1.f);
        } else {
            reveal.jump(0.f);
            reveal.target(1.f);
        }
        if (menu)
            menu->setVisible(true);
    }

    void close(bool reduce) {
        isOpen = false;
        if (reduce) {
            targetHeight = 0.f;
            reveal.jump(0.f);
            if (menu)
                menu->setVisible(false);
        } else {
            reveal.target(0.f);
        }
    }

    void jumpClosed() {
        isOpen = false;
        targetHeight = 0.f;
        visibleCount = 0;
        firstOption = 0;
        reveal.jump(0.f);
        if (menu)
            menu->setVisible(false);
    }

    bool advance(bool reduce) {
        if (!menu || !menu->visible())
            return false;
        const bool anim = reveal.advance(medium, reduce);
        if (!isOpen && !anim && reveal.current <= 0.001f) {
            targetHeight = 0.f;
            menu->setVisible(false);
        }
        return anim;
    }

    bool visible() const { return menu && menu->visible(); }

    float pushHeight() const {
        return visible() && targetHeight > 0.f ? (kDropdownGap + targetHeight + 9.f) * reveal.current : 0.f;
    }

    bool contains(float lx, float ly, float mx, float my, float mw) const {
        if (!isOpen || !visible())
            return false;
        return lx >= mx && lx < mx + mw && ly >= my && ly < my + targetHeight;
    }

    // Returns -1 outside menu, -2 inside menu padding, >= 0 option index.
    int hitOption(float lx, float ly, float mx, float my, float mw) const {
        if (!contains(lx, ly, mx, my, mw))
            return -1;
        const int idx = int(std::floor((ly - (my + kDropdownPad)) / kDropdownPitch));
        if (idx >= 0 && idx < visibleCount)
            return firstOption + idx;
        return -2;
    }

    bool scrollWheel(float delta, int totalCount) {
        if (totalCount <= kDropdownMaxVisible)
            return false;
        firstOption = std::clamp(firstOption + (delta < 0.f ? -1 : 1), 0, std::max(0, totalCount - visibleCount));
        return true;
    }

    void flashOption(int optionIdx, bool reduce) {
        const int slot = optionIdx - firstOption;
        if (slot >= 0 && slot < kDropdownMaxVisible)
            slots[size_t(slot)].flash.restart(reduce);
    }

    template <typename LabelFn>
    bool layoutAndDraw(Renderer &r, float x, float y, float w, int totalCount, LabelFn &&labelAt, int selectedIdx,
                       int highlightedIdx, const Look &look, float fontSize = 13.f) {
        if (!menu || !menu->visible() || totalCount <= 0)
            return false;
        bool moving = false;
        const float mh = reveal.current * targetHeight;
        const Color menuHover = actionHoverVeil(look);
        const Color hover0 = withAlpha(menuHover, 0.f);
        const Color activeHoverFill = compositeVeil(look.accent, primaryHoverVeil(look));
        const Color selFg = readableTextColorForBackground(look.accent);
        const float itemW = std::max(0.f, w - kDropdownPad * 2.f);

        for (int n = 0; n < kDropdownMaxVisible; ++n) {
            auto &slot = slots[size_t(n)];
            slot.face->setVisible(n < visibleCount);
            if (n >= visibleCount)
                continue;
            const int k = firstOption + n;
            const bool isCurrent = (k == selectedIdx);
            slot.hover.target((isOpen && k == highlightedIdx) ? 1.f : 0.f);
            moving |= slot.hover.advance(fast, look.reduce);
            slot.face->setFill(isCurrent ? blendColor(look.accent, activeHoverFill, slot.hover.current)
                                         : lerpColor(hover0, menuHover, slot.hover.current));
            place(*slot.face, kDropdownPad, kDropdownPad + float(n) * kDropdownPitch, itemW, kDropdownPitch);
            slot.text->setFontSize(fontSize);
            slot.text->setText(labelAt(k));
            slot.text->setFontWeight(isCurrent ? FontWeight::SemiBold : FontWeight::Normal);
            slot.text->setColor(isCurrent ? selFg : look.ink);
            slot.text->setMaxWidth(std::max(1.f, itemW - 30.f));
            alignText(r, *slot.text, 15.f, kDropdownPitch * 0.5f);
            moving |= slot.flash.draw(0.f, 0.f, itemW, kDropdownPitch);
        }

        if (scrollThumb) {
            const bool showScroll = totalCount > kDropdownMaxVisible && mh > 24.f;
            scrollThumb->setVisible(showScroll);
            if (showScroll) {
                const float contentLen = float(totalCount) * kDropdownPitch + kDropdownPad * 2.f;
                const float maxScroll = std::max(0.f, float(totalCount - visibleCount) * kDropdownPitch);
                layoutScrollbarThumb(*scrollThumb, w, targetHeight, contentLen, float(firstOption) * kDropdownPitch,
                                     maxScroll, look, false);
            }
        }

        // Pure geometry clip-reveal without container opacity fade.
        place(*menu, x, y, w, mh);
        menu->setBorder(look.accent, reveal.current > 0.05f ? 2.f : 0.f);
        menu->setOpacity(1.f);
        return moving;
    }
};

struct RetainedChoiceCard {
    Box *card = nullptr;
    Label *title = nullptr;
    Label *value = nullptr;
    Image *arrowDown = nullptr;
    Image *arrowUp = nullptr;
    Pulse flash{};
    Tween hover{}, pressed{}, borderT{};

    void mount(Node &parent, Renderer &r, std::string_view titleTxt, const Look &look) {
        card = box(parent, look.controlSurface, choiceRadius);
        card->setZIndex(1);
        title = label(*card, titleTxt, 11.f, look.inactive, FontWeight::Normal);
        value = label(*card, "", 14.f, look.ink, FontWeight::SemiBold);
        arrowDown = svg(*card, r, "chevron-down.svg", 16.f, look.inactive);
        arrowUp = svg(*card, r, "chevron-up.svg", 16.f, look.accent);
        arrowUp->setVisible(false);
        flash.mount(*card, look, choiceRadius);
    }

    void resetNodes() {
        card = nullptr;
        title = value = nullptr;
        arrowDown = arrowUp = nullptr;
        flash = {};
    }

    void recolor(const Look &look) {
        if (!card)
            return;
        title->setColor(look.inactive);
        value->setColor(look.ink);
        arrowDown->setForegroundTint(fixedColorSpec(look.inactive));
        arrowUp->setForegroundTint(fixedColorSpec(look.accent));
        flash.recolor(look, choiceRadius);
    }

    void triggerFlash(bool reduce) { flash.restart(reduce); }

    void draw(Renderer &r, float x, float y, float w, std::string_view valueTxt, bool open, bool hovered,
              bool isPressed, bool enabled, const Look &look, bool &moving) {
        if (!card)
            return;
        hover.target((enabled && (hovered || open)) ? 1.f : 0.f);
        pressed.target(enabled && isPressed ? 1.f : 0.f);
        borderT.target(open ? 2.f : 0.f);
        moving |= hover.advance(fast, look.reduce);
        moving |= pressed.advance(fast, look.reduce);
        moving |= borderT.advance(fast, look.reduce);

        place(*card, x, y, w, kChoiceHeaderH);
        card->setFill(lerpColor(look.controlSurface, look.hoverFill, hover.current));
        card->setOpacity(enabled ? 1.f : kDisabledOpacity);
        card->setTransformOrigin(w * 0.5f, kChoiceHeaderH * 0.5f);
        card->setScale(1.f - 0.015f * pressed.current);
        if (borderT.current > 0.05f)
            card->setBorder(look.accent, borderT.current);
        else
            card->clearBorder();

        title->setMaxWidth(std::max(1.f, w - 44.f));
        alignText(r, *title, 12.f, 14.f);
        value->setText(valueTxt);
        value->setColor(enabled ? look.ink : look.muted);
        value->setMaxWidth(std::max(1.f, w - 44.f));
        alignText(r, *value, 12.f, 35.f);

        arrowDown->setVisible(!open);
        arrowDown->setPosition(w - 28.f, 18.f);
        arrowUp->setVisible(open);
        arrowUp->setPosition(w - 28.f, 18.f);

        moving |= flash.draw(0.f, 0.f, w, kChoiceHeaderH);
    }
};

// ============================================================================
// Selectable Row, Split Slider, Slider Track, Stepper Row, Status Banner
// ============================================================================

struct SelectableRowResult {
    Node *row = nullptr;
    float height = 36.f;
    float radius = cardRadius;
};

inline SelectableRowResult buildSelectableRow(Node &parent, Renderer &r, float x, float y, float w,
                                              std::string_view labelTxt, std::string_view stateTxt, bool selected,
                                              const Look &look, std::optional<Color> stateColor = std::nullopt,
                                              bool compact = false) {
    SelectableRowResult res;
    const float h = 36.f;
    const float padX = compact ? 10.f : 12.f;
    const float fontSize = compact ? 11.f : 12.f;
    const float stateSize = compact ? 10.f : 11.f;

    auto *row = child<Node>(parent);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    place(*box(*row, selected ? look.selectedFill : look.face, cardRadius), 0.f, 0.f, w, h);

    float rightEdge = w - padX;
    if (selected) {
        svg(*row, r, "check.svg", 14.f, look.accent)->setPosition(std::round(rightEdge - 14.f), 11.f);
        rightEdge -= 20.f;
    }
    if (!stateTxt.empty()) {
        auto *st = label(*row, stateTxt, stateSize, stateColor.value_or(selected ? look.accent : look.muted),
                         FontWeight::Normal);
        st->measure(r);
        st->setPosition(std::round(rightEdge - st->width()), std::round(h * 0.5f - st->height() * 0.5f));
        rightEdge -= st->width() + 8.f;
    }
    auto *tl = label(*row, labelTxt, fontSize, look.ink, selected ? FontWeight::Bold : FontWeight::Normal);
    tl->setMaxWidth(std::max(1.f, rightEdge - padX));
    alignText(r, *tl, padX, h * 0.5f);

    res.row = row;
    res.height = h;
    res.radius = cardRadius;
    return res;
}

struct SliderTrackResult {
    Node *track = nullptr;
    Box *fill = nullptr;
    Box *thumb = nullptr;
    float fillW = 0.f;
    float thumbX = 0.f;
};

inline SliderTrackResult buildSliderTrack(Node &parent, float x, float y, float w, float h, float frac,
                                          const Look &look, bool muted = false, bool enabled = true) {
    SliderTrackResult res;
    constexpr float rangePad = 8.f;
    res.fillW = rangePad + std::clamp(frac, 0.f, 1.f) * std::max(0.f, w - 2.f * rangePad);
    res.thumbX = std::clamp(res.fillW - 5.f, 0.f, std::max(0.f, w - 10.f));

    auto *track = child<Node>(parent);
    place(*track, x, y, w, h);
    track->setTransformOrigin(w * 0.5f, h * 0.5f);
    if (!enabled)
        track->setOpacity(0.5f);
    place(*box(*track, look.track, 4.f), 0.f, 0.f, w, h);
    auto *fill = box(*track, (muted || !enabled) ? look.muted : look.accent, 4.f);
    place(*fill, 0.f, 0.f, res.fillW, h);
    auto *thumb = box(*track, (muted || !enabled) ? look.muted : look.sliderThumb, 5.f);
    place(*thumb, res.thumbX, 0.f, 10.f, h);

    res.track = track;
    res.fill = fill;
    res.thumb = thumb;
    return res;
}

struct SliderLayout {
    float cardH = 52.f;
    float trackX = 0.f, trackY = 0.f, trackW = 0.f, trackH = 30.f;
    float fillW = 0.f, thumbX = 0.f;
    float labelMaxW = 1.f;
};

inline SliderLayout computeSliderLayout(float x, float y, float w, float frac) {
    SliderLayout lo;
    const float contentW = std::max(1.f, w - 24.f);
    lo.trackW = std::min(210.f, std::floor(contentW * 0.54f));
    lo.labelMaxW = std::max(1.f, contentW - lo.trackW - 8.f);
    lo.trackX = x + w - 12.f - lo.trackW;
    lo.trackY = y + 11.f;
    constexpr float rangePad = 8.f;
    lo.fillW = rangePad + std::clamp(frac, 0.f, 1.f) * std::max(0.f, lo.trackW - 2.f * rangePad);
    lo.thumbX = std::clamp(lo.fillW - 5.f, 0.f, std::max(0.f, lo.trackW - 10.f));
    return lo;
}

struct SplitSliderResult {
    Box *card = nullptr;
    Node *track = nullptr;
    Box *fill = nullptr;
    Box *thumb = nullptr;
    Label *valueLabel = nullptr;
    SliderLayout layout;
    float radius = 4.f;
};

inline SplitSliderResult buildSplitSliderRow(Node &parent, Renderer &r, float x, float y, float w,
                                             std::string_view labelTxt, std::string_view valueTxt, float frac,
                                             const Look &look, std::string_view monoFamily = "monospace",
                                             bool muted = false, bool enabled = true, bool mountCardBg = true) {
    SplitSliderResult res;
    res.layout = computeSliderLayout(x, y, w, frac);
    if (mountCardBg) {
        auto *card = box(parent, look.face, cardRadius);
        place(*card, x, y, w, res.layout.cardH);
        if (!enabled)
            card->setOpacity(kDisabledOpacity);
        res.card = card;
    }
    auto *lbl = label(parent, labelTxt, 11.f, look.inactive, FontWeight::Normal);
    lbl->setMaxWidth(res.layout.labelMaxW);
    alignText(r, *lbl, x + 12.f, y + 17.f);
    auto *val = label(parent, valueTxt, 14.f, (muted || !enabled) ? look.muted : look.ink, FontWeight::SemiBold);
    val->setFontFamily(resolvedMonoFont(monoFamily));
    val->setMaxWidth(res.layout.labelMaxW);
    alignText(r, *val, x + 12.f, y + 35.f);

    auto tr = buildSliderTrack(parent, res.layout.trackX, res.layout.trackY, res.layout.trackW, res.layout.trackH, frac,
                               look, muted, enabled);
    res.track = tr.track;
    res.fill = tr.fill;
    res.thumb = tr.thumb;
    res.valueLabel = val;
    return res;
}

inline void syncSplitSlider(Box *fill, Box *thumb, Label *valueLabel, Renderer &r, float trackW, float frac,
                            std::string_view valueTxt, float valueBaseX, float valueCenterY, float trackH = 30.f) {
    constexpr float rangePad = 8.f;
    const float fillW = rangePad + std::clamp(frac, 0.f, 1.f) * std::max(0.f, trackW - 2.f * rangePad);
    if (fill)
        place(*fill, 0.f, 0.f, fillW, trackH);
    if (thumb)
        place(*thumb, std::clamp(fillW - 5.f, 0.f, std::max(0.f, trackW - 10.f)), 0.f, 10.f, trackH);
    if (valueLabel) {
        valueLabel->setText(valueTxt);
        alignText(r, *valueLabel, valueBaseX, valueCenterY);
    }
}

struct StepperRowResult {
    float height = 44.f;
    Node *minusNode = nullptr;
    Node *plusNode = nullptr;
    float minusX = 0.f, plusX = 0.f, btnY = 0.f, btnW = 28.f, btnH = 28.f;
};

inline StepperRowResult buildStepperRow(Node &parent, Renderer &r, float x, float y, float w, std::string_view title,
                                        std::string_view valueTxt, const Look &look,
                                        std::string_view monoFamily = "monospace", bool minusEnabled = true,
                                        bool plusEnabled = true) {
    StepperRowResult res;
    constexpr float h = 44.f;
    res.height = h;
    res.btnW = 28.f;
    res.btnH = 28.f;
    res.btnY = y + std::round((h - res.btnH) * 0.5f);
    res.plusX = x + w - res.btnW - 10.f;
    res.minusX = res.plusX - res.btnW - 64.f;

    place(*box(parent, look.face, cardRadius), x, y, w, h);
    auto *tl = label(parent, title, 13.f, look.ink, FontWeight::Normal);
    tl->setMaxWidth(std::max(24.f, w - 156.f));
    alignText(r, *tl, x + 12.f, y + h * 0.5f);

    auto buildBtn = [&](float bx, std::string_view txt, bool en) -> Node * {
        auto *n = child<Node>(parent);
        place(*n, bx, res.btnY, res.btnW, res.btnH);
        n->setTransformOrigin(res.btnW * 0.5f, res.btnH * 0.5f);
        if (!en)
            n->setOpacity(kDisabledButtonOpacity);
        place(*box(*n, inlineActionSurface(look), choiceRadius), 0.f, 0.f, res.btnW, res.btnH);
        auto *l = label(*n, txt, 12.f, en ? look.ink : look.muted, FontWeight::Bold);
        alignText(r, *l, res.btnW * 0.5f, res.btnH * 0.5f, true);
        return n;
    };

    res.minusNode = buildBtn(res.minusX, "−", minusEnabled);
    auto *vl = label(parent, valueTxt, 12.f, look.ink, FontWeight::SemiBold);
    vl->setFontFamily(resolvedMonoFont(monoFamily));
    vl->setMaxWidth(58.f);
    alignText(r, *vl, res.minusX + res.btnW + 32.f, y + h * 0.5f, true);
    res.plusNode = buildBtn(res.plusX, "+", plusEnabled);
    return res;
}

enum class BannerTone { Info, Success, Warning, Error };

struct StatusBannerResult {
    Node *root = nullptr;
    float height = 34.f;
    float contentBottomY = 0.f;
    float closeX = 0.f, closeY = 0.f, closeW = 26.f, closeH = 26.f;
    bool hasClose = false;
};

inline StatusBannerResult buildStatusBanner(Node &parent, Renderer &r, float x, float y, float w, BannerTone tone,
                                            std::string_view title, std::string_view detail, const Look &look,
                                            std::string_view monoFamily = "monospace", bool dismissible = false,
                                            float bottomSlotH = 0.f, int detailMaxLines = 3) {
    StatusBannerResult res;
    const Color accentC = tone == BannerTone::Error     ? look.error
                          : tone == BannerTone::Warning ? look.warning
                          : tone == BannerTone::Success ? look.success
                                                        : look.accent;
    const Color bgC = tone == BannerTone::Error     ? dangerSurface(look)
                      : tone == BannerTone::Warning ? blendColor(look.face, look.warning, 0.14f)
                      : tone == BannerTone::Info    ? blendColor(look.face, look.accent, 0.14f)
                                                    : look.face;

    const float rightReserve = dismissible ? 38.f : 12.f;
    const float textW = std::max(24.f, w - 12.f - rightReserve);

    auto *wrap = child<Node>(parent);
    res.root = wrap;

    const bool hasDetail = !detail.empty();
    float bodyH = hasDetail ? 30.f : 34.f;
    Label *detailLbl = nullptr;
    if (hasDetail) {
        detailLbl = child<Label>(*wrap);
        detailLbl->setFontSize(10.f);
        detailLbl->setFontFamily(resolvedMonoFont(monoFamily));
        detailLbl->setColor(look.muted);
        detailLbl->setMaxWidth(std::max(24.f, w - 24.f));
        detailLbl->setMaxLines(detailMaxLines);
        detailLbl->setText(detail);
        detailLbl->setHitTestVisible(false);
        detailLbl->measure(r);
        bodyH = 28.f + std::max(14.f, std::ceil(detailLbl->height())) + 8.f;
    }

    const float totalH = bodyH + (bottomSlotH > 0.f ? (bottomSlotH + 8.f) : 0.f);
    place(*wrap, x, y, w, totalH);
    auto *card = box(*wrap, bgC, cardRadius);
    place(*card, 0.f, 0.f, w, totalH);
    card->setZIndex(0);

    const float barInset = totalH >= 44.f ? 8.f : 6.f;
    auto *stripe = box(*wrap, accentC, 1.f);
    place(*stripe, 0.f, barInset, 3.f, std::max(1.f, totalH - 2.f * barInset));
    stripe->setZIndex(1);

    auto *tl = label(*wrap, title, hasDetail ? 12.f : 12.f, accentC,
                     hasDetail ? FontWeight::SemiBold : FontWeight::Medium);
    tl->setMaxWidth(textW);
    tl->setZIndex(1);
    alignText(r, *tl, 12.f, hasDetail ? 16.f : bodyH * 0.5f);

    if (detailLbl) {
        detailLbl->setPosition(12.f, 28.f);
        detailLbl->setZIndex(1);
    }

    if (dismissible) {
        res.hasClose = true;
        res.closeW = 26.f;
        res.closeH = 26.f;
        res.closeX = x + w - 30.f;
        res.closeY = y + (hasDetail ? 4.f : std::round((bodyH - 26.f) * 0.5f));
        auto *ic = svg(*wrap, r, "close.svg", 12.f, accentC);
        ic->setPosition(w - 23.f, (hasDetail ? 11.f : std::round((bodyH - 12.f) * 0.5f)));
        ic->setZIndex(2);
    }

    res.height = totalH;
    res.contentBottomY = bodyH;
    return res;
}

inline std::string maskUtf8Password(std::string_view value) {
    std::string masked;
    for (unsigned char c : value) {
        if ((c & 0xC0) != 0x80)
            masked += "•";
    }
    return masked;
}

struct PasswordWellResult {
    Node *clip = nullptr;
    Label *labelNode = nullptr;
    float radius = choiceRadius;
};

inline PasswordWellResult buildPasswordWell(Node &parent, Renderer &r, float x, float y, float w, float h,
                                            std::string_view value, std::string_view placeholder, bool focused,
                                            bool invalid, const Look &look) {
    PasswordWellResult res;
    const Color mark = invalid ? look.error : look.accent;
    const Color well = inputWellSurface(look);
    place(*box(parent, focused ? blendColor(well, mark, .13f) : well, choiceRadius), x, y, w, h);
    if (focused || invalid)
        place(*box(parent, mark, 1.f), x + 5.f, y + h - 2.f, std::max(0.f, w - 10.f), 2.f);
    auto *clip = child<Node>(parent);
    const float innerW = std::max(1.f, w - 20.f);
    place(*clip, x + 10.f, y, innerW, h);
    clip->setClipChildren(true);
    const bool isPlaceholder = value.empty();
    const std::string shown = isPlaceholder ? std::string(placeholder) : maskUtf8Password(value);
    auto *lbl = label(*clip, shown, 12.f, isPlaceholder ? look.muted : look.ink, FontWeight::Normal);
    lbl->setMaxWidth(innerW);
    lbl->measure(r);
    const float left = isPlaceholder ? 0.f : std::min(0.f, innerW - lbl->width());
    lbl->setPosition(std::round(left), std::round(h * 0.5f - lbl->height() * 0.5f));
    res.clip = clip;
    res.labelNode = lbl;
    return res;
}

struct ChecklistResult {
    float height = 120.f;
    std::array<std::pair<float, float>, 3> rowSpans{}; // {y, h} in parent coords
    float radius = choiceRadius;
};

inline ChecklistResult buildEnergyChecklistCard(Node &parent, Renderer &r, float x, float y, float w,
                                                const std::array<bool, 3> &values, const Look &look,
                                                bool enabled = true, bool compact = false) {
    ChecklistResult res;
    const float rowH = compact ? 36.f : 40.f;
    const float totalH = rowH * 3.f;
    const Color divider = withAlpha(look.ink, look.light ? 0.14f : 0.12f);
    auto *card = box(parent, look.face, cardRadius);
    place(*card, x, y, w, totalH);
    if (!enabled)
        card->setOpacity(kDisabledOpacity);
    float ry = y;
    for (int i = 0; i < 3; ++i) {
        const bool on = values[size_t(i)];
        auto *tl = label(parent, power_policy::kEnergySubOptions[size_t(i)].second, 12.f,
                         enabled ? look.ink : look.muted, FontWeight::SemiBold);
        tl->setMaxWidth(std::max(1.f, w - 54.f));
        alignText(r, *tl, x + (compact ? 12.f : 16.f), ry + rowH * 0.5f);
        auto *check = box(parent, on ? look.accent : transparent, 4.f);
        if (!on)
            check->setBorder(withAlpha(look.muted, .65f), 1.5f);
        const float cx = x + w - (compact ? 30.f : 32.f);
        const float cy = ry + std::round((rowH - 18.f) * 0.5f);
        place(*check, cx, cy, 18.f, 18.f);
        if (on)
            svg(parent, r, "check.svg", 14.f, look.onPrimary)->setPosition(cx + 2.f, cy + 2.f);
        res.rowSpans[size_t(i)] = {ry, rowH};
        ry += rowH;
        if (i < 2)
            place(*box(parent, divider), x + (compact ? 12.f : 16.f), ry, std::max(0.f, w - (compact ? 24.f : 32.f)),
                  1.f);
    }
    res.height = totalH;
    return res;
}

} // namespace ui_controls
