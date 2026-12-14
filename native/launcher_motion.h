#pragma once
#include "style.h"
#include "render/scene/rect_node.h"
#include <array>
#include <numbers>

namespace launcher {
// The standalone defaults are LazerTheme's fixed dark scheme. A managed
// opening snapshots the host's actual computed roles, not its config file.
struct Look {
    Color surface = hex("#1B1922"), headerFill = hex("#0B0A0F"), railInk = lazer::railInk, face = lazer::card,
          hoverFill = hex("#272332"), ink = lazer::ink, muted = lazer::muted, inactive = lazer::inactive,
          accent = lazer::accent, selectedFill = lazer::selectedFill, wash = lazer::ink, halo = lazer::ink,
          tick = lazer::ink, tickHalo = hex("#DCDCDD"), logoTint = hex("#FF66AA"), hoverWash = hex("#FFFFFF14");
    Color curtains[4]{hex("#F492B8"), hex("#E56E97"), hex("#AC3F63"), hex("#75293F")};
    bool light = false, reduce = lazer::reducedMotion();

    Look(std::string_view encoded = {}) {
        if (encoded.empty())
            return;
        Color *slots[] = {&surface,  &headerFill, &railInk,      &face,        &hoverFill,   &ink,        &muted,
                          &inactive, &accent,     &selectedFill, &wash,        &halo,        &tick,       &tickHalo,
                          &logoTint, &hoverWash,  &curtains[0],  &curtains[1], &curtains[2], &curtains[3]};
        if (encoded.size() != 2 + std::size(slots) * 8 || encoded.find_first_not_of("0123456789abcdef") != encoded.npos)
            return;
        light = encoded[0] == '1';
        reduce |= encoded[1] == '1';
        encoded.remove_prefix(2);
        for (auto target : slots) {
            *target = rgba(colorByte(hexByte(encoded[0], encoded[1])), colorByte(hexByte(encoded[2], encoded[3])),
                           colorByte(hexByte(encoded[4], encoded[5])), colorByte(hexByte(encoded[6], encoded[7])));
            encoded.remove_prefix(8);
        }
    }
};

constexpr float slow = 240, medium = 160;
inline float sine(float x) { return std::sin(lazer::unit(x) * std::numbers::pi_v<float> / 2); }

// ClickFlash + GlowBleed: one envelope drives both surfaces. Noctalia's
// rounded SDF shadow provides the exterior cutout without a blur pass or a
// texture upload. It falls from half coverage at the edge to zero outside.
struct Pulse {
    RectNode *bleed = nullptr;
    Box *wash = nullptr;
    long long start = 0;
    void mount(Node &parent, const Look &look, float radius, bool mark = false) {
        bleed = lazer::child<RectNode>(parent);
        Color glow = mark ? look.tickHalo : look.halo;
        bleed->setStyle({.fill = withAlpha(glow, glow.a * (look.light ? 1.f : .7f)),
                         .radius = radius,
                         .softness = (mark ? 6.f : 8.f) * 1.25f,
                         .outerShadow = true});
        wash = lazer::box(parent, mark ? look.tick : look.wash, radius);
        bleed->setVisible(false);
        wash->setVisible(false);
    }
    void restart(bool reduced) { start = reduced ? 0 : micros(); }
    void cancel() {
        start = 0;
        if (bleed) {
            bleed->setVisible(false);
            wash->setVisible(false);
        }
    }
    bool draw(float x, float y, float width, float height, bool mark = false, bool light = false) {
        if (!start)
            return false;
        float t = lazer::unit(lazer::elapsed(start) / (mark ? 2 * slow : 800));
        float level = mark ? 1 - sine(t) : 1 - lazer::ease(t);
        if (level <= 0) {
            start = 0;
            bleed->setVisible(false);
            wash->setVisible(false);
            return false;
        }
        for (Node *node : std::array<Node *, 2>{bleed, wash}) {
            node->setVisible(true);
            lazer::place(*node, x, y, width, height);
        }
        bleed->setOpacity(std::min(1.f, 2 * .55f * level));
        wash->setOpacity((mark && light ? .55f : .3f) * level);
        return true;
    }
};

// TrailIndicator: retarget the two ends independently even on a reversal.
// A layout change with the same key translates the entire wake, no flash.
struct Trail {
    int key = -1;
    float head = 0, tail = 0, fromHead = 0, fromTail = 0, to = 0;
    long long start = 0;
    Pulse pulse;
    void target(int nextKey, float at, bool reduced) {
        if (key < 0 || reduced) {
            head = tail = fromHead = fromTail = to = at;
            start = 0;
        } else if (key != nextKey) {
            fromHead = head;
            fromTail = tail;
            start = micros();
            to = at;
            pulse.restart(false);
        } else {
            float dx = at - to;
            head += dx;
            tail += dx;
            fromHead += dx;
            fromTail += dx;
            to = at;
        }
        key = nextKey;
    }
    bool paint(Box &line, float cross, float length, float thickness, bool vertical, bool light) {
        if (start) {
            float age = lazer::elapsed(start);
            float t = lazer::unit(age / medium);
            head = std::lerp(fromHead, to, t * (2 - t));
            tail = std::lerp(fromTail, to, sine(age / (2 * slow)));
            if (age >= 2 * slow) {
                head = tail = to;
                start = 0;
            }
        }
        float base = std::min(head, tail), span = length + std::abs(head - tail);
        float x = vertical ? cross : base, y = vertical ? base : cross;
        float w = vertical ? thickness : span, h = vertical ? span : thickness;
        lazer::place(line, x, y, w, h);
        return pulse.draw(x, y, w, h, true, light) || start;
    }
};

// Stable identity, never the recycled slot number, owns a reveal.
struct Arrival {
    std::string id;
    long long begin = 0;
    float offset = 0;
    float fromAlpha = 0;
    float progress() const { return begin ? lazer::ease(lazer::elapsed(begin) / slow) : 1; }
    float shift(float t) const { return offset * (1 - t); }
};
} // namespace launcher
