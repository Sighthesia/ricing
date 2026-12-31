#pragma once
#include "feedback.h"
#include "power_policy.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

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
inline float segmentedModeHeight(bool compact) { return compact ? 38.f : 42.f; }
inline float actionRowHeight(bool compact) { return compact ? 38.f : 42.f; }
inline float energyChecklistHeight(bool compact) { return (compact ? 36.f : 40.f) * 3.f; }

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
    if (checked)
        out.track->setBorder(look.accent, 1.5f);
    out.knob = box(parent, checked ? look.onPrimary : look.muted, kSwitchKnobSz * 0.5f);
    place(*out.knob, switchKnobX(x, checked ? 1.f : 0.f), y + 3.f, kSwitchKnobSz, kSwitchKnobSz);
    return out;
}

inline void syncSwitch(const SwitchHandles &sw, float x, float y, bool checked, const Look &look,
                       float hoverLevel = 0.f) {
    if (sw.track) {
        sw.track->setFill(checked ? look.accent : look.toggleOff);
        const float borderA = checked ? 1.f : unit(hoverLevel);
        if (borderA > 0.01f)
            sw.track->setBorder(withAlpha(look.accent, borderA), 1.5f);
        else
            sw.track->clearBorder();
    }
    if (sw.knob) {
        sw.knob->setFill(checked ? look.onPrimary : look.muted);
        sw.knob->setPosition(switchKnobX(x, checked ? 1.f : 0.f), y + 3.f);
    }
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

struct SegmentHit {
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    float radius = choiceRadius;
    bool selected = false;
    Color hoverColor{};
};

struct SegmentedModeResult {
    float height = 42.f;
    std::array<SegmentHit, 3> items{};
};

inline SegmentedModeResult buildSegmentedMode(Node &parent, Renderer &r, float x, float y, float w,
                                              const std::array<std::pair<const char *, const char *>, 3> &opts,
                                              float slidePos, const Look &look, bool enabled = true,
                                              bool compact = false) {
    SegmentedModeResult res;
    const float outerH = compact ? 38.f : 42.f;
    const float pad = 4.f;
    const float innerH = outerH - 2.f * pad;
    const float cell = std::max(1.f, (w - 2.f * pad) / 3.f);
    const float fontSize = compact ? 11.f : 12.f;

    auto *wrap = child<Node>(parent);
    place(*wrap, x, y, w, outerH);
    if (!enabled)
        wrap->setOpacity(kDisabledOpacity);
    place(*box(*wrap, look.face, 7.f), 0.f, 0.f, w, outerH);
    place(*box(*wrap, look.accent, choiceRadius), pad + std::clamp(slidePos, 0.f, 2.f) * cell, pad, cell, innerH);
    const Color primaryHover = primaryHoverVeil(look);
    const Color normalHover = actionHoverVeil(look);
    for (int i = 0; i < 3; ++i) {
        const float cx = pad + float(i) * cell;
        const bool sel = std::fabs(slidePos - float(i)) < 0.5f;
        const Color fg = sel ? look.onPrimary : (enabled ? look.ink : look.muted);
        auto *lbl = label(*wrap, opts[size_t(i)].second, fontSize, fg, FontWeight::SemiBold);
        lbl->setMaxWidth(std::max(1.f, cell - 6.f));
        alignText(r, *lbl, cx + cell * 0.5f, outerH * 0.5f, true);
        res.items[size_t(i)] = {x + cx, y + pad, cell, innerH, choiceRadius, sel, sel ? primaryHover : normalHover};
    }
    res.height = outerH;
    return res;
}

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
                                            bool danger = false, bool selected = false, bool compact = false) {
    ActionButtonResult res;
    const float h = compact ? 36.f : 38.f;
    const bool primary = active && enabled && !danger && !selected;
    const Color fill = danger ? dangerSurface(look)
                       : selected ? look.selectedFill
                       : primary ? look.accent
                                 : actionSurface(look);
    const Color fg = danger ? look.error : primary ? look.onPrimary : enabled ? look.ink : look.muted;

    auto *row = child<Node>(parent);
    place(*row, x, y, w, h);
    row->setTransformOrigin(w * 0.5f, h * 0.5f);
    if (!enabled)
        row->setOpacity(kDisabledButtonOpacity);
    place(*box(*row, fill, choiceRadius), 0.f, 0.f, w, h);

    auto *lbl = label(*row, labelTxt, compact ? 11.f : 12.f, fg, FontWeight::Bold);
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
    Node *track = nullptr;
    Box *fill = nullptr;
    SliderLayout layout;
    float radius = 4.f;
};

inline SplitSliderResult buildSplitSliderRow(Node &parent, Renderer &r, float x, float y, float w,
                                             std::string_view labelTxt, std::string_view valueTxt, float frac,
                                             const Look &look, std::string_view monoFamily = "monospace",
                                             bool muted = false, bool enabled = true) {
    SplitSliderResult res;
    res.layout = computeSliderLayout(x, y, w, frac);
    auto *card = box(parent, look.face, cardRadius);
    place(*card, x, y, w, res.layout.cardH);
    if (!enabled)
        card->setOpacity(kDisabledOpacity);
    auto *lbl = label(parent, labelTxt, 11.f, look.inactive, FontWeight::Normal);
    lbl->setMaxWidth(res.layout.labelMaxW);
    alignText(r, *lbl, x + 12.f, y + 17.f);
    auto *val = label(parent, valueTxt, 14.f, (muted || !enabled) ? look.muted : look.ink, FontWeight::SemiBold);
    val->setFontFamily(monoFamily.empty() ? std::string("monospace") : std::string(monoFamily));
    val->setMaxWidth(res.layout.labelMaxW);
    alignText(r, *val, x + 12.f, y + 35.f);

    auto *track = child<Node>(parent);
    place(*track, res.layout.trackX, res.layout.trackY, res.layout.trackW, res.layout.trackH);
    track->setTransformOrigin(res.layout.trackW * 0.5f, res.layout.trackH * 0.5f);
    if (!enabled)
        track->setOpacity(0.5f);
    place(*box(*track, look.track, 4.f), 0.f, 0.f, res.layout.trackW, res.layout.trackH);
    auto *fill = box(*track, (muted || !enabled) ? look.muted : look.accent, 4.f);
    place(*fill, 0.f, 0.f, res.layout.fillW, res.layout.trackH);
    place(*box(*track, (muted || !enabled) ? look.muted : look.sliderThumb, 5.f), res.layout.thumbX, 0.f, 10.f,
          res.layout.trackH);
    res.track = track;
    res.fill = fill;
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
        auto *tl = label(parent, power_policy::kEnergySubOptions[size_t(i)].second, compact ? 12.f : 12.f,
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
