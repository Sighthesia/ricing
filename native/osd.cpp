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

// Mount crisp Lazer SVG icons for all built-in OSD states, falling back to Glyph
// only for arbitrary custom IPC icon names without a matching SVG asset.
Node *mountOsdIcon(Node &parent, Renderer &r, string_view name, float size, Color tint, float &outW, float &outH) {
    auto useBarSvg = [&](const char *file) -> Node * {
        auto *img = barSvg(parent, r, file, size, tint);
        outW = size;
        outH = size;
        return img;
    };
    auto useLazerSvg = [&](const char *file) -> Node * {
        auto *img = svg(parent, r, file, size, tint);
        outW = size;
        outH = size;
        return img;
    };

    if (name == "volume-off" || name == "volume-x" || name == "volume-muted")
        return useBarSvg("volume-muted.svg");
    if (name == "volume" || name == "volume-2" || name == "volume-3")
        return useBarSvg("volume.svg");
    if (name == "sun" || name == "sun-high" || name == "sun-low" || name == "brightness" || name == "brightness-up" ||
        name == "brightness-down")
        return useBarSvg("brightness.svg");
    if (name == "bolt" || name == "flame")
        return useBarSvg("power-bolt.svg");
    if (name == "leaf" || name == "gauge")
        return useLazerSvg("power.svg");
    if (name == "bell")
        return useLazerSvg("bell.svg");
    if (name == "bell-off")
        return useLazerSvg("bell-off.svg");
    if (name == "bluetooth" || name == "bluetooth-off")
        return useBarSvg("bluetooth.svg");
    if (name == "wifi" || name == "wifi-off")
        return useBarSvg("wifi.svg");
    if (name == "music")
        return useLazerSvg("music.svg");
    if (name == "player-play")
        return useLazerSvg("play.svg");
    if (name == "player-pause")
        return useLazerSvg("pause.svg");
    if (name == "keyboard")
        return useLazerSvg("keyboard.svg");
    if (name == "lock")
        return useLazerSvg("lock.svg");
    if (name == "screenshot")
        return useLazerSvg("screenshot.svg");

    auto *g = child<Glyph>(parent);
    g->setGlyph(name.empty() ? "info-circle" : name);
    g->setGlyphSize(size);
    g->setColor(tint);
    g->measure(r);
    outW = g->width();
    outH = g->height();
    return g;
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

bool OsdOverlay::isTop() const { return host.config.osdPosition != "bottom"; }

int OsdOverlay::computeEdgeMargin(bool top) const {
    if (top) {
        const int barClear = !host.config.bottom ? (host.config.height + host.config.margin) : 0;
        const int toastAvoid = (host.toasts && host.config.noticePosition == "top-center") ? 116 : 0;
        return std::max(0, barClear + toastAvoid);
    }
    const int barClear = host.config.bottom ? (host.config.height + host.config.margin) : 0;
    const int toastAvoid = (host.toasts && host.config.noticePosition == "bottom-center") ? 116 : 0;
    return std::max(0, barClear + toastAvoid);
}

void OsdOverlay::applyAnchorAndMargin() {
    if (!role || !m_surface)
        return;
    const bool top = isTop();
    const int next = computeEdgeMargin(top);
    if (next == appliedEdgeMargin && top == appliedTopAnchor)
        return;
    appliedTopAnchor = top;
    appliedEdgeMargin = next;
    zwlr_layer_surface_v1_set_anchor(role, top ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                                               : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_margin(role, top ? next : 0, 0, top ? 0 : next, 0);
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
    appliedTopAnchor = isTop();
    appliedEdgeMargin = computeEdgeMargin(appliedTopAnchor);
    zwlr_layer_surface_v1_set_anchor(role, appliedTopAnchor ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
                                                            : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_exclusive_zone(role, 0);
    zwlr_layer_surface_v1_set_margin(role, appliedTopAnchor ? appliedEdgeMargin : 0, 0,
                                     appliedTopAnchor ? 0 : appliedEdgeMargin, 0);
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
    const bool progressChanged = sameKind && next.showProgress && fabs(next.progress - content.progress) > 0.001f;
    const string nextIcon = next.icon.empty() ? (next.showProgress ? "volume" : "info-circle") : next.icon;
    const bool iconChanged = hasShown && !finished && !currentIconName.empty() && currentIconName != nextIcon;
    reduce = (host.hostLook && host.hostLook->reduce) || reducedMotion();

    if (iconChanged && !reduce) {
        Look curLook = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
        if (!host.config.flashGlow || host.suppressEffects)
            curLook.halo = curLook.tickHalo = transparent;
        prevIconName = currentIconName;
        prevIconColor = content.inactive ? curLook.inactive : (content.overLimit ? curLook.warning : curLook.ink);
        prevIconSize = 18.f;
        prevIconActive = true;
        iconFadeTween.jump(0.f);
        iconFadeTween.target(1.f);
    } else if (!iconChanged && !prevIconActive) {
        iconFadeTween.jump(1.f);
    } else if (reduce) {
        prevIconActive = false;
        iconFadeTween.jump(1.f);
    }

    content = next;
    currentIconName = nextIcon;

    const float clampedProgress = unit(content.progress);
    if (!hasShown || !sameKind || reduce)
        progressTween.jump(clampedProgress);
    else
        progressTween.target(clampedProgress);

    if (progressChanged && !reduce)
        fillPulse.restart(false);

    const bool reopenPulse = !hasShown || finished || closing || !sameKind;
    hasShown = true;
    closing = false;
    finished = false;
    hideAtUs = micros() + kHoldUs;
    applyAnchorAndMargin();
    dirty = true;
    if (pill.host && reopenPulse)
        pill.pulse(reduce);
    trace("osd_show", "kind=%s icon=%s value=%s progress=%.2f bar=%d over=%d inactive=%d", kindName(content.kind),
          content.icon.c_str(), content.value.c_str(), content.progress, content.showProgress ? 1 : 0,
          content.overLimit ? 1 : 0, content.inactive ? 1 : 0);
    requestUpdate();
}

void OsdOverlay::hide(bool immediate) {
    if (finished)
        return;
    hideAtUs = 0;
    reduce = (host.hostLook && host.hostLook->reduce) || reducedMotion();
    if (immediate || reduce) {
        closing = true;
        finished = true;
        fillPulse.cancel();
        pill.hide(true);
        trace("osd_hide", "immediate=1");
        return;
    }
    if (!closing) {
        closing = true;
        pill.hide(false);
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
    applyAnchorAndMargin();
    if (!closing && hideAtUs && micros() >= hideAtUs)
        hide(false);
}

void OsdOverlay::rebuild(Renderer &r) {
    dirty = false;
    root.setSize(kSurfW, kSurfH);
    look = host.hostLook.value_or(fallbackLook(host.light, host.config.flashGlow && !host.suppressEffects));
    if (!host.config.flashGlow || host.suppressEffects)
        look.halo = look.tickHalo = transparent;
    reduce = look.reduce || reducedMotion();

    const Color accentTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.accent);
    const Color iconTone = content.inactive ? look.inactive : (content.overLimit ? look.warning : look.ink);
    const Color textTone = content.inactive ? look.muted : (content.overLimit ? look.warning : look.ink);

    if (!pill.host)
        pill.mount(root, look, accentTone);
    else
        pill.restyle(look, accentTone);

    while (!pill.content->children().empty())
        pill.content->removeChild(pill.content->children().back().get());
    iconNode = nullptr;
    prevIconNode = nullptr;
    track = nullptr;
    fill = nullptr;
    fillPulse = {};

    cardH = content.showProgress ? kValueCardH : kStatusCardH;

    string statusText;
    if (!content.showProgress) {
        if (!content.label.empty() && !content.value.empty())
            statusText = content.label + " · " + content.value;
        else
            statusText = !content.value.empty() ? content.value : content.label;
    }

    const string iconName = currentIconName.empty() ? (content.showProgress ? "volume" : "info-circle") : currentIconName;
    iconNode = mountOsdIcon(*pill.content, r, iconName, 18.f, iconTone, iconW, iconH);
    iconNode->setZIndex(2);

    if (prevIconActive && !prevIconName.empty()) {
        prevIconNode = mountOsdIcon(*pill.content, r, prevIconName, prevIconSize, prevIconColor, prevIconW, prevIconH);
        prevIconNode->setZIndex(2);
    }

    if (content.showProgress) {
        targetW = kValueCardW;
        iconCenterX = 27.f;

        const float barY = round((cardH - kBarH) * 0.5f);
        track = box(*pill.content, look.track, kBarH * 0.5f);
        place(*track, kBarX, barY, kBarW, kBarH);

        fill = box(*pill.content, accentTone, kBarH * 0.5f);
        const float fillW = kBarW * unit(progressTween.current);
        place(*fill, kBarX, barY, fillW, kBarH);
        fill->setVisible(fillW > 0.5f);

        auto tickLook = look;
        tickLook.wash = look.tick;
        tickLook.halo = look.tickHalo;
        fillPulse.mount(*pill.content, tickLook, kBarH * 0.5f, true);
        if (fillPulse.bleed)
            fillPulse.bleed->setZIndex(3);
        if (fillPulse.wash)
            fillPulse.wash->setZIndex(3);

        auto *val = label(*pill.content, content.value, 13.f, textTone, FontWeight::SemiBold);
        val->setFontFamily(host.config.monoFontFamily.empty() ? "monospace" : host.config.monoFontFamily);
        val->setMaxWidth(kValueColW);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);
        const float rightEdge = targetW - kRightPad;
        val->setPosition(round(rightEdge - val->width()), round(cardH * 0.5f - val->height() * 0.5f));
    } else {
        auto *val = label(*pill.content, statusText, 13.f, textTone, FontWeight::SemiBold);
        val->setMaxWidth(kStatusMaxW - 64.f);
        val->setEllipsize(TextEllipsize::End);
        val->measure(r);

        targetW = clamp(round(46.f + val->width() + 18.f), kStatusMinW, kStatusMaxW);
        iconCenterX = 27.f;
        val->setPosition(46.f, round(cardH * 0.5f - val->height() * 0.5f));
    }

    if (!closing)
        pill.show(targetW, cardH, reduce, !pill.hasShown);
}

void OsdOverlay::applyGeometry() {
    if (!pill.host)
        return;

    const float iconAlpha = prevIconActive ? unit(iconFadeTween.current) : 1.f;
    if (iconNode) {
        iconNode->setPosition(round(iconCenterX - iconW * 0.5f), round((cardH - iconH) * 0.5f));
        iconNode->setOpacity(iconAlpha);
    }
    if (prevIconNode) {
        prevIconNode->setPosition(round(iconCenterX - prevIconW * 0.5f), round((cardH - prevIconH) * 0.5f));
        prevIconNode->setOpacity(1.f - iconAlpha);
        prevIconNode->setVisible(prevIconActive && (1.f - iconAlpha) > 0.01f);
    }

    const bool top = isTop();
    const float restY = top ? round(kEdgeGap) : round(kSurfH - kEdgeGap - cardH);
    const float edgeY = top ? 0.f : kSurfH;
    moving |= pill.advanceAndLayout(kSurfW * 0.5f, restY, reduce, edgeY, top);
    if (closing && !pill.open)
        finished = true;
}

void OsdOverlay::prepare() {
    UiPhaseScope scope(UiPhase::Layout);
    if (dirty)
        rebuild(renderTarget().renderer());

    moving = false;
    if (prevIconActive) {
        const bool iconMoving = iconFadeTween.advance(kIconCrossfadeMs, reduce, Ease::OutQuint);
        moving |= iconMoving;
        if (!iconMoving && iconFadeTween.current >= 0.999f)
            prevIconActive = false;
    }

    if (content.showProgress) {
        moving |= progressTween.advance(kProgressMs, reduce, Ease::OutQuint);
        if (fill) {
            const float fillW = kBarW * unit(progressTween.current);
            fill->setSize(fillW, kBarH);
            fill->setVisible(fillW > 0.5f);
            if (!closing && !reduce && fillW > 0.5f)
                moving |= fillPulse.draw(fill->x(), fill->y(), fillW, kBarH, true, look.light);
            else
                fillPulse.cancel();
        }
    }

    applyGeometry();
    setInputRegion({});
    requestRedraw();
}

void OsdOverlay::onFrameCallbackDone() {
    if (moving)
        requestUpdate();
}
