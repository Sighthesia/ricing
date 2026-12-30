#include "osd.h"
#include "controls.h"
#include "core/ui_phase.h"
#include "ui/controls/glyph.h"
#include <algorithm>
#include <cmath>

using namespace std;
using namespace lazer;

namespace {
const char *kindName(OsdKind kind) {
    switch (kind) {
    case OsdKind::Volume: return "volume";
    case OsdKind::Microphone: return "microphone";
    case OsdKind::Brightness: return "brightness";
    case OsdKind::PowerProfile: return "power_profile";
    case OsdKind::Dnd: return "dnd";
    case OsdKind::Bluetooth: return "bluetooth";
    case OsdKind::Wifi: return "wifi";
    case OsdKind::Media: return "media";
    case OsdKind::LockKeys: return "lock_keys";
    case OsdKind::KeyboardLayout: return "keyboard_layout";
    case OsdKind::KeyboardBacklight: return "keyboard_backlight";
    case OsdKind::Custom: return "custom";
    }
    return "unknown";
}
} // namespace

OsdContent OsdContent::custom(string icon, string value, optional<float> progress, bool inactive) {
    OsdContent c;
    c.kind = OsdKind::Custom;
    c.icon = icon.empty() ? "info-circle" : std::move(icon);
    c.value = std::move(value);
    c.showProgress = progress.has_value();
    c.progress = progress ? std::clamp(*progress, 0.f, 1.f) : 0.f;
    c.overLimit = progress.has_value() && *progress > 1.f;
    c.inactive = inactive;
    return c;
}

OsdOverlay::OsdOverlay(Controls &c, WaylandConnection &w, RenderContext &context, wl_output *target)
    : Surface(w), host(c), output(target) {
    setRenderContext(&context);
    setSceneRoot(&root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) {
        trace("osd_configure", "width=%u height=%u scale=%.3f", w, h, effectiveBufferScale());
        refresh();
    });
    setScaleChangedCallback([this](float) { refresh(); });
}

OsdOverlay::~OsdOverlay() {
    setSceneRoot(nullptr);
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}

int OsdOverlay::computeBottomMargin() const {
    const int base = host.config.bottom ? (host.config.height + host.config.margin + 18) : 44;
    const int toastAvoid = (host.toasts && host.config.noticePosition == "bottom-center") ? 116 : 0;
    return std::max(0, base + toastAvoid - int(kPadY));
}

void OsdOverlay::applyBottomMargin() {
    if (!role || !m_surface)
        return;
    const int next = computeBottomMargin();
    if (next == appliedBottomMargin)
        return;
    appliedBottomMargin = next;
    zwlr_layer_surface_v1_set_margin(role, 0, 0, next, 0);
    wl_surface_commit(m_surface);
}

bool OsdOverlay::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "afloat-native-osd");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *s, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(s, serial);
            static_cast<OsdOverlay *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<OsdOverlay *>(p)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_size(role, uint32_t(kSurfW), uint32_t(kSurfH));
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_exclusive_zone(role, 0);
    appliedBottomMargin = computeBottomMargin();
    zwlr_layer_surface_v1_set_margin(role, 0, 0, appliedBottomMargin, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(role, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void OsdOverlay::show(const OsdContent &next) {
    if (!role)
        return;
    const bool sameKind = hasShown && content.kind == next.kind && content.showProgress == next.showProgress;
    content = next;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    const float clampedProgress = unit(content.progress);
    if (!hasShown || !sameKind || reduce) {
        progressTween.jump(clampedProgress);
    } else {
        progressTween.target(clampedProgress);
    }

    if (!hasShown) {
        reveal.jump(reduce ? 1.f : 0.f);
        reveal.target(1.f);
    } else if (closing) {
        closing = false;
        if (reduce)
            reveal.jump(1.f);
        else
            reveal.target(1.f);
    } else if (reduce) {
        reveal.jump(1.f);
    }

    hasShown = true;
    closing = false;
    finished = false;
    hideAtUs = micros() + kHoldUs;
    applyBottomMargin();
    dirty = true;
    trace("osd_show", "kind=%s icon=%s value=%s progress=%.2f bar=%d over=%d inactive=%d", kindName(content.kind),
          content.icon.c_str(), content.value.c_str(), content.progress, content.showProgress ? 1 : 0,
          content.overLimit ? 1 : 0, content.inactive ? 1 : 0);
    requestUpdate();
}

void OsdOverlay::hide(bool immediate) {
    if (finished)
        return;
    hideAtUs = 0;
    reduce = host.hostLook ? host.hostLook->reduce : reducedMotion();
    if (immediate || reduce) {
        closing = true;
        finished = true;
        reveal.jump(0.f);
        trace("osd_hide", "immediate=1");
        return;
    }
    if (!closing) {
        closing = true;
        reveal.target(0.f);
        trace("osd_hide", "immediate=0");
        requestUpdate();
    }
}

void OsdOverlay::refresh() {
    dirty = true;
    requestUpdate();
}

void OsdOverlay::tick() {
    if (finished)
        return;
    applyBottomMargin();
    if (!closing && hideAtUs && micros() >= hideAtUs)
        hide(false);
}

void OsdOverlay::rebuild(Renderer &r) {
    dirty = false;
    if (card)
        root.removeChild(card);
    card = nullptr;
    shadow = nullptr;
    bg = nullptr;
    accentBar = nullptr;
    track = nullptr;
    fill = nullptr;

    root.setSize(kSurfW, kSurfH);
    look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
    reduce = look.reduce || reducedMotion();

    const Color accentTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.accent);
    const Color iconTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.ink);
    const Color textTone = content.inactive ? look.muted : (content.overLimit ? look.warning : look.ink);
    const Color borderTone = withAlpha(look.ink, look.light ? 0.11f : 0.12f);
    const Color shadowTone = rgba(0.f, 0.f, 0.f, look.light ? 0.16f : 0.42f);

    float cardW = kValueCardW;
    float cardH = content.showProgress ? kValueCardH : kStatusCardH;

    string statusText;
    if (!content.showProgress) {
        if (!content.label.empty() && !content.value.empty())
            statusText = content.label + " · " + content.value;
        else
            statusText = !content.value.empty() ? content.value : content.label;
    }

    card = child<Node>(root);
    card->setHitTestVisible(false);

    if (content.showProgress) {
        const float cx = round((kSurfW - cardW) * 0.5f);
        const float cy = round((kSurfH - cardH) * 0.5f);
        place(*card, cx, cy, cardW, cardH);

        shadow = child<RectNode>(*card);
        shadow->setStyle({.fill = shadowTone, .radius = cardRadius, .softness = 12.f, .outerShadow = true});
        place(*shadow, 0.f, 2.f, cardW, cardH);

        bg = box(*card, withAlpha(look.surface, 0.94f), cardRadius);
        bg->setBorder(borderTone, 1.f);
        place(*bg, 0.f, 0.f, cardW, cardH);

        accentBar = box(*card, accentTone, 1.5f);
        place(*accentBar, 6.f, round((cardH - 22.f) * 0.5f), 3.f, 22.f);

        auto *icon = child<Glyph>(*card);
        icon->setGlyph(content.icon.empty() ? "volume" : content.icon);
        icon->setGlyphSize(20.f);
        icon->setColor(iconTone);
        icon->measure(r);
        icon->setPosition(round(29.f - icon->width() * 0.5f), round(cardH * 0.5f - icon->height() * 0.5f));

        const float barY = round((cardH - kBarH) * 0.5f);
        track = box(*card, look.track, kBarH * 0.5f);
        place(*track, kBarX, barY, kBarW, kBarH);

        fill = box(*card, accentTone, kBarH * 0.5f);
        const float fillW = kBarW * unit(progressTween.current);
        place(*fill, kBarX, barY, fillW, kBarH);
        fill->setVisible(fillW > 0.5f);

        auto *val = label(*card, content.value, 13.f, textTone, FontWeight::SemiBold);
        val->setMaxWidth(kValueColW);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);
        const float rightEdge = cardW - kRightPad;
        val->setPosition(round(rightEdge - val->width()), round(cardH * 0.5f - val->height() * 0.5f));
    } else {
        auto *val = label(*card, statusText, 13.5f, textTone, FontWeight::Medium);
        val->setMaxWidth(kStatusMaxW - 64.f);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);

        cardW = clamp(round(46.f + val->width() + 20.f), kStatusMinW, kStatusMaxW);
        const float cx = round((kSurfW - cardW) * 0.5f);
        const float cy = round((kSurfH - cardH) * 0.5f);
        place(*card, cx, cy, cardW, cardH);

        shadow = child<RectNode>(*card);
        shadow->setStyle({.fill = shadowTone, .radius = cardRadius, .softness = 12.f, .outerShadow = true});
        shadow->setZIndex(-2);
        place(*shadow, 0.f, 2.f, cardW, cardH);

        bg = box(*card, withAlpha(look.surface, 0.94f), cardRadius);
        bg->setBorder(borderTone, 1.f);
        bg->setZIndex(-1);
        place(*bg, 0.f, 0.f, cardW, cardH);

        accentBar = box(*card, accentTone, 1.5f);
        place(*accentBar, 6.f, round((cardH - 20.f) * 0.5f), 3.f, 20.f);

        auto *icon = child<Glyph>(*card);
        icon->setGlyph(content.icon.empty() ? "info-circle" : content.icon);
        icon->setGlyphSize(19.f);
        icon->setColor(iconTone);
        icon->measure(r);
        icon->setPosition(round(28.f - icon->width() * 0.5f), round(cardH * 0.5f - icon->height() * 0.5f));

        val->setPosition(46.f, round(cardH * 0.5f - val->height() * 0.5f));
    }
}

void OsdOverlay::prepare() {
    UiPhaseScope scope(UiPhase::Layout);
    if (dirty)
        rebuild(renderTarget().renderer());

    moving = false;
    if (closing) {
        moving |= reveal.advance(kLeaveMs, reduce, Ease::InQuad);
    } else {
        moving |= reveal.advance(kEnterMs, reduce, Ease::OutQuint);
    }
    if (content.showProgress) {
        moving |= progressTween.advance(kProgressMs, reduce, Ease::OutCubic);
        if (fill) {
            const float fillW = kBarW * unit(progressTween.current);
            fill->setSize(fillW, kBarH);
            fill->setVisible(fillW > 0.5f);
        }
    }

    if (card) {
        const float p = unit(reveal.current);
        const float baseY = round((kSurfH - card->height()) * 0.5f);
        const float dy = reduce ? 0.f : (closing ? (1.f - p) * 6.f : (1.f - p) * 10.f);
        card->setPosition(card->x(), round(baseY + dy));
        card->setOpacity(p);
    }

    if (closing && reveal.current <= 0.001f && !moving)
        finished = true;

    setInputRegion({});
    requestRedraw();
}

void OsdOverlay::onFrameCallbackDone() {
    if (moving)
        requestUpdate();
}
