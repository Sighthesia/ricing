#pragma once
#include "feedback.h"

namespace launcher {
using lazer::medium;
using lazer::sine;
using lazer::slow;

// TrailIndicator: retarget the two ends independently even on a reversal.
// A layout change with the same key translates the entire wake, no flash.
struct Trail {
    int key = -1;
    bool placed = false;
    float head = 0, tail = 0, fromHead = 0, fromTail = 0, to = 0;
    long long start = 0;
    lazer::Pulse pulse;
    void target(int nextKey, float at, bool reduced) {
        if (!placed || reduced) {
            head = tail = fromHead = fromTail = to = at;
            start = 0;
            placed = true;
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
