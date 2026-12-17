#pragma once
#include "panel.h"
#include "spectrum.h"
#include "style.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "ui/controls/box.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// Shared native port of DockzoneSpectrum.qml + the LazerTheme colour formulas it
// depends on. A bar scene (or the media flyout) owns one view; mount() builds
// the 48 mirrored columns and their beat-front halos once per layout, and
// update() only moves/recolours the existing nodes.

inline Color spectrumMixStraight(Color a, Color b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
                a.a + (b.a - a.a) * t);
}

// Qt.lighter(color, factor) for the dark-scheme flash wash fallback: scale HSV
// value, keeping hue/saturation/alpha.
inline Color spectrumLighter(Color color, float factor) {
    const float maxChannel = std::max({color.r, color.g, color.b});
    if (maxChannel <= 0.f)
        return rgba(0.f, 0.f, 0.f, color.a);
    const float newMax = std::min(1.f, maxChannel * factor);
    const float scale = newMax / maxChannel;
    return rgba(std::min(1.f, color.r * scale), std::min(1.f, color.g * scale),
                std::min(1.f, color.b * scale), color.a);
}

inline Color spectrumGlowFor(Color base, Color surface, bool light, bool enabled) {
    if (!enabled)
        return rgba(0.f, 0.f, 0.f, 0.f);
    const Color white = hex("#FFFFFF");
    const Color lit = light ? spectrumMixStraight(base, white, .95f) : spectrumMixStraight(base, white, .65f);
    if (surface.a <= .001f)
        return lit;
    return spectrumMixStraight(surface, lit, light ? .92f : .85f);
}

inline float spectrumBeatGlow(float pulse) {
    const float p = std::clamp(pulse, 0.f, 1.f);
    return std::min(1.f, p * 2.f);
}

struct SpectrumParams {
    Color barColor = rgba(.462f, .356f, 1.f, .34f);
    Color waveColor = rgba(0.f, 0.f, 0.f, 0.f);
    Color glowColor = rgba(1.f, 1.f, 1.f, 1.f);
    float waveStrength = 1.f;
    float edgeAlpha = .7f;
    bool visible = true;
};

class SpectrumView {
  public:
    static constexpr int kBars = Spectrum::kBars;
    static constexpr int kTotalBars = kBars * 2;

    Node *rootNode() { return m_root; }
    bool mounted() const { return m_root != nullptr; }

    // Builds the node tree under parent. Idempotent while mounted; call reset()
    // before tearing down the parent scene.
    void mount(Node &parent) {
        if (m_root)
            return;
        m_root = lazer::child<Node>(parent);
        m_root->setClipChildren(true);
        m_root->setHitTestVisible(false);
        m_root->setPosition(0, 0);
        m_glows.fill(nullptr);
        m_bars.fill(nullptr);
        m_fillSet.fill(false);
        m_glowStyleSet = false;
        for (int i = 0; i < kTotalBars; ++i) {
            auto glow = lazer::child<RectNode>(*m_root);
            glow->setHitTestVisible(false);
            glow->setVisible(false);
            m_glows[i] = glow;
        }
        for (int i = 0; i < kTotalBars; ++i) {
            auto bar = lazer::child<Box>(*m_root);
            bar->setFlatStyle();
            bar->setRadius(0);
            bar->setHitTestVisible(false);
            bar->setVisible(false);
            m_bars[i] = bar;
        }
    }

    // Drops node pointers after the parent subtree has been destroyed. The beat
    // sweep and fade state survive so a rebuild (e.g. the media flyout
    // refreshing its progress) does not restart the current wave.
    void reset() {
        m_root = nullptr;
        m_bars.fill(nullptr);
        m_glows.fill(nullptr);
        m_fillSet.fill(false);
        m_glowStyleSet = false;
    }

    void clearWave() {
        m_waveStart = 0;
        m_waveDuration = 400.f;
        m_waveRunning = false;
    }

    // Starts one left-to-right highlight sweep unless the previous sweep is
    // still in its first 85% of travel (a new beat mid-sweep must not truncate
    // the front). Mirrors DockzoneSpectrum.triggerWave().
    void triggerWave(long long now, float durationMs) {
        if (!m_root || m_root->width() <= 0.f || !m_root->visible())
            return;
        if (durationMs <= 0.f)
            durationMs = 400.f;
        if (m_waveStart > 0 && m_waveDuration > 0) {
            const float t = float(now - m_waveStart) / 1000.f / m_waveDuration;
            if (t >= 0.f && t < .85f)
                return;
        }
        m_waveStart = now;
        m_waveDuration = durationMs;
    }

    bool animating() const { return m_waveStart > 0 || m_fadeStart > 0 || m_waveRunning; }

    // Updates geometry/colours from the latest spectrum snapshot and returns
    // whether another frame is needed for the sweep/fade itself.
    bool update(const Spectrum &spectrum, const SpectrumParams &params) {
        if (!m_root || !m_root->width() || !m_root->height() || !params.visible) {
            if (m_root)
                m_root->setVisible(false);
            m_waveRunning = false;
            return false;
        }
        const long long now = micros();
        const float target = spectrum.idle() ? 0.f : 1.f;
        if (m_fadeTarget != target) {
            m_fadeFrom = m_fade;
            m_fadeTarget = target;
            m_fadeStart = now;
        }
        if (m_fadeStart) {
            const float t = lazer::unit(float(now - m_fadeStart) / (lazer::fast * 1000.f));
            m_fade = m_fadeFrom + (m_fadeTarget - m_fadeFrom) * t;
            if (t >= 1.f) {
                m_fade = m_fadeTarget;
                m_fadeStart = 0;
            }
        }

        const float width = m_root->width(), height = m_root->height();
        const float slotWidth = width / float(kTotalBars);
        const float floorInset = 3.f;
        const float usableHeight = std::max(0.f, height - floorInset);
        const float barWidth = std::max(1.f, slotWidth * .42f);
        const float waveWidth = std::max(20.f, width * .16f);

        float waveX = -waveWidth;
        bool waveActive = false;
        if (m_waveStart > 0 && m_waveDuration > 0) {
            const float t = float(now - m_waveStart) / 1000.f / m_waveDuration;
            if (t >= 1.f) {
                m_waveStart = 0;
            } else {
                waveActive = true;
                const float eased = 1.f - (1.f - std::max(0.f, t)) * (1.f - std::max(0.f, t));
                waveX = -waveWidth + (width + waveWidth * 2.f) * eased;
            }
        }
        m_waveRunning = waveActive;

        const bool visible = width > 0.f && height > 0.f && (m_fade > .01f || !spectrum.idle());
        m_root->setVisible(visible);
        m_root->setOpacity(m_fade);
        if (!visible) {
            for (int i = 0; i < kTotalBars; ++i)
                if (m_bars[i] && m_bars[i]->visible())
                    m_bars[i]->setVisible(false);
            for (int i = 0; i < kTotalBars; ++i)
                if (m_glows[i] && m_glows[i]->visible())
                    m_glows[i]->setVisible(false);
            return animating();
        }

        const Color glowFill = withAlpha(params.glowColor, params.glowColor.a * params.edgeAlpha);
        if (!m_glowStyleSet || glowFill != m_glowFill) {
            m_glowFill = glowFill;
            m_glowStyleSet = true;
            for (auto *glow : m_glows) {
                if (!glow)
                    continue;
                RoundedRectStyle style{};
                style.fill = glowFill;
                style.radius = 0.f;
                style.softness = 6.25f;
                style.outerShadow = true;
                glow->setStyle(style);
            }
        }

        const float center = float(kTotalBars - 1) * .5f;
        const auto &values = spectrum.values();
        for (int i = 0; i < kTotalBars; ++i) {
            auto *bar = m_bars[i];
            auto *glow = m_glows[i];
            if (!bar || !glow)
                continue;
            const int mirroredIndex = i < kBars ? kBars - 1 - i : i - kBars;
            const float amplitude = values[mirroredIndex];
            const float barHeight = usableHeight * amplitude;
            const float x = float(i) * slotWidth + (slotWidth - barWidth) * .5f;
            const float y = height - barHeight - floorInset;
            const float emphasis = kTotalBars > 1
                                       ? .8f + (1.f - std::abs(float(i) - center) / std::max(1.f, center)) * .45f
                                       : 1.f;
            float waveBoost = 0.f;
            if (waveActive) {
                const float barCenter = x + barWidth * .5f;
                const float offset = (barCenter - waveX) / (waveWidth * .5f);
                waveBoost = std::exp(-offset * offset);
            }
            const float alpha = std::min(1.f, params.barColor.a * emphasis + waveBoost * .85f);
            const float boost = std::clamp(waveBoost * params.waveStrength, 0.f, 1.f);
            Color fill;
            if (params.waveColor.a <= 0.f || boost <= 0.f) {
                fill = rgba(params.barColor.r, params.barColor.g, params.barColor.b, alpha);
                fill.a = alpha;
            } else {
                const Color blended = spectrumMixStraight(params.barColor, params.waveColor, boost);
                fill = rgba(blended.r, blended.g, blended.b, alpha);
            }
            const bool barVisible = barHeight > .5f;
            lazer::place(*bar, x, y, barWidth, barHeight);
            if (!m_fillSet[i] || m_fill[i] != fill) {
                m_fill[i] = fill;
                m_fillSet[i] = true;
                bar->setFill(fill);
            }
            if (bar->visible() != barVisible)
                bar->setVisible(barVisible);

            const bool glowVisible = barVisible && waveActive && waveBoost > .02f;
            const float glowOpacity = waveBoost;
            lazer::place(*glow, x, y, barWidth, barHeight);
            if (glow->opacity() != glowOpacity)
                glow->setOpacity(glowOpacity);
            if (glow->visible() != glowVisible)
                glow->setVisible(glowVisible);
        }
        return animating();
    }

  private:
    Node *m_root = nullptr;
    std::array<Box *, kTotalBars> m_bars{};
    std::array<RectNode *, kTotalBars> m_glows{};
    std::array<bool, kTotalBars> m_fillSet{};
    std::array<Color, kTotalBars> m_fill{};
    Color m_glowFill{};
    bool m_glowStyleSet = false;
    long long m_waveStart = 0;
    float m_waveDuration = 400.f;
    bool m_waveRunning = false;
    float m_fade = 0.f, m_fadeFrom = 0.f, m_fadeTarget = 0.f;
    long long m_fadeStart = 0;
};
