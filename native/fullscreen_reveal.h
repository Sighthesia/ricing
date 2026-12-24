#pragma once

#include "style.h"
#include <algorithm>
#include <cmath>

// Per-output reveal state machine and slide/hint motion for fullscreen auto-hide.
// Mirrors modules/bar/FullscreenBarLogic.js and TopBar.qml's reveal animation.
struct FullscreenReveal {
    static constexpr int stripHeight = 3;
    static constexpr float armSlack = 2.f;
    static constexpr long long idleHideDelayUs = 200000;
    static constexpr float fastMs = 100.f;
    static constexpr float standdownMs = 150.f;
    static constexpr float mediumMs = 160.f;
    static constexpr float slowMs = 240.f;

    bool enabled = true;
    bool fullscreen = false;
    bool owned = false;
    bool pinned = false;
    bool revealed = true;
    bool armed = true;
    bool hovered = false;

    float pointerDistance = -1.f;
    long long idleDeadlineUs = 0;

    // Reveal slide progress: 0 = collapsed off-screen, 1 = shown at rest.
    float progress = 1.f;
    float animFrom = 1.f;
    float animTo = 1.f;
    float animDurationMs = 0.f;
    long long animStartUs = 0;
    bool animEntering = true;

    // Edge hint opacity (fades smoothly over mediumMs = 160ms).
    float hintOpacity = 0.f;
    float hintFrom = 0.f;
    float hintTo = 0.f;
    long long hintStartUs = 0;

    bool forcedVisible() const { return !enabled || (!fullscreen && !owned) || pinned; }

    bool claimsFullRegion() const { return revealed && !owned; }

    bool animating() const { return std::abs(progress - animTo) > 0.0005f || std::abs(hintOpacity - hintTo) > 0.0005f; }

    static float easeOutCubic(float t) {
        float u = 1.f - lazer::unit(t);
        return 1.f - u * u * u;
    }

    static float easeInOutQuad(float t) {
        float x = lazer::unit(t);
        return x < 0.5f ? 2.f * x * x : 1.f - 2.f * (1.f - x) * (1.f - x);
    }

    void settle() {
        if (forcedVisible()) {
            revealed = true;
            armed = true;
        }
    }

    void rearmAfterCollapse() {
        if (!std::isfinite(pointerDistance) || pointerDistance < 0.f) {
            hovered = false;
            if (!forcedVisible())
                revealed = false;
            armed = true;
            settle();
            return;
        }
        if (pointerDistance > float(stripHeight) + armSlack)
            armed = true;
        settle();
    }

    void startSlide(bool show, bool reduce) {
        float target = show ? 1.f : 0.f;
        float distance = std::abs(target - progress);
        animFrom = progress;
        animTo = target;
        animEntering = show;
        animStartUs = micros();
        if (reduce || distance < 0.001f) {
            progress = target;
            animDurationMs = 0.f;
            return;
        }
        const float baseMs = (!show && owned) ? standdownMs : slowMs;
        animDurationMs = std::max(fastMs, std::round(baseMs * distance));
    }

    // Apply post-transition edge effects matching TopBar.qml::_sendReveal.
    // Returns true when the bar just transitioned from revealed to collapsed.
    bool finishTransition(bool wasRevealed, bool fromLeave, bool reduce) {
        bool collapsedNow = false;
        if (wasRevealed && !revealed) {
            collapsedNow = true;
            idleDeadlineUs = 0;
            if (!fromLeave)
                rearmAfterCollapse();
        } else if (revealed && !wasRevealed) {
            if (!hovered && !forcedVisible())
                idleDeadlineUs = micros() + idleHideDelayUs;
            else
                idleDeadlineUs = 0;
        }
        if (revealed != (animTo > 0.5f))
            startSlide(revealed, reduce);
        return collapsedNow;
    }

    bool setFullscreen(bool value, bool reduce) {
        bool was = revealed;
        fullscreen = value;
        if (fullscreen) {
            revealed = false;
            armed = false;
        }
        settle();
        return finishTransition(was, false, reduce);
    }

    bool setEnabled(bool value, bool reduce) {
        if (enabled == value)
            return false;
        bool was = revealed;
        enabled = value;
        if (enabled && fullscreen) {
            revealed = false;
            armed = false;
        }
        settle();
        return finishTransition(was, false, reduce);
    }

    bool setStanddown(bool value, bool reduce) {
        bool was = revealed;
        owned = value;
        if (owned) {
            revealed = false;
            armed = false;
        }
        settle();
        return finishTransition(was, false, reduce);
    }

    bool setPinned(bool value, bool reduce) {
        if (pinned == value)
            return false;
        bool was = revealed;
        pinned = value;
        if (pinned) {
            revealed = true;
            armed = true;
            idleDeadlineUs = 0;
        }
        settle();
        bool collapsed = finishTransition(was, false, reduce);
        if (!pinned && revealed && (fullscreen || owned) && !hovered && !forcedVisible())
            idleDeadlineUs = micros() + idleHideDelayUs;
        return collapsed;
    }

    void pointerEnter(float distance, bool reduce) {
        bool was = revealed;
        hovered = true;
        idleDeadlineUs = 0;
        if (armed && !owned) {
            revealed = true;
            armed = false;
        }
        settle();
        if (std::isfinite(distance)) {
            pointerDistance = distance;
            if (pointerDistance > float(stripHeight) + armSlack)
                armed = true;
            settle();
        }
        finishTransition(was, false, reduce);
    }

    void pointerMove(float distance, bool reduce) {
        if (!std::isfinite(distance))
            return;
        bool was = revealed;
        pointerDistance = distance;
        if (pointerDistance > float(stripHeight) + armSlack)
            armed = true;
        settle();
        if (!hovered && revealed && !forcedVisible())
            idleDeadlineUs = micros() + idleHideDelayUs;
        finishTransition(was, false, reduce);
    }

    bool pointerLeave(bool reduce) {
        bool was = revealed;
        hovered = false;
        pointerDistance = -1.f;
        idleDeadlineUs = 0;
        if (!forcedVisible())
            revealed = false;
        armed = true;
        settle();
        return finishTransition(was, true, reduce);
    }

    void forgetPointer() {
        pointerDistance = -1.f;
        hovered = false;
        armed = true;
        if (revealed && !forcedVisible())
            idleDeadlineUs = micros() + idleHideDelayUs;
    }

    bool tickIdle(long long nowUs, bool reduce) {
        if (!idleDeadlineUs || nowUs < idleDeadlineUs)
            return false;
        idleDeadlineUs = 0;
        if (hovered || forcedVisible() || !revealed)
            return false;
        bool was = revealed;
        revealed = false;
        armed = false;
        settle();
        return finishTransition(was, false, reduce);
    }

    int timeoutMs(long long nowUs) const {
        if (!idleDeadlineUs)
            return -1;
        return int(std::max(0LL, (idleDeadlineUs - nowUs + 999) / 1000));
    }

    // Advance slide and edge-hint opacity; returns true while more frames are needed.
    bool advance(float surfaceOpacity, bool reduce) {
        bool moving = false;
        if (std::abs(progress - animTo) > 0.0005f) {
            if (reduce || animDurationMs <= 0.f) {
                progress = animTo;
            } else {
                float t = lazer::unit(lazer::elapsed(animStartUs) / animDurationMs);
                float k = (animEntering || owned) ? easeOutCubic(t) : easeInOutQuad(t);
                progress = std::lerp(animFrom, animTo, k);
                if (t >= 1.f)
                    progress = animTo;
                else
                    moving = true;
            }
        }
        float desiredHint = (1.f - progress) * (owned ? 0.f : 1.f) * std::clamp(surfaceOpacity, 0.35f, 1.f) * 0.7f;
        if (std::abs(desiredHint - hintTo) > 0.0005f) {
            hintFrom = hintOpacity;
            hintTo = desiredHint;
            hintStartUs = micros();
        }
        if (std::abs(hintOpacity - hintTo) > 0.0005f) {
            if (reduce) {
                hintOpacity = hintTo;
            } else {
                float t = lazer::unit(lazer::elapsed(hintStartUs) / mediumMs);
                hintOpacity = std::lerp(hintFrom, hintTo, easeOutCubic(t));
                if (t >= 1.f)
                    hintOpacity = hintTo;
                else
                    moving = true;
            }
        }
        return moving;
    }
};
