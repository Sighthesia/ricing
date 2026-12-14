#pragma once
#include "style.h"

namespace launcher {
// Noctalia keeps Pango layouts in the RenderContext, not the window.
// The startup worker hands off its font map once. Replay one run per idle
// slice to cover synchronous fallback or a different final output scale.
// Mono category counts have a separate font map key.
struct FontRun {
    const char *text;
    float size;
    FontWeight weight = FontWeight::Normal;
    const char *family = "";
};

struct TextPrimer {
    static constexpr FontRun runs[] = {
        {"启动器", 20, FontWeight::Bold},
        {"搜索应用", 12},
        {"应用", 14},
        {"全部", 12, FontWeight::SemiBold},
        {"120", 10, FontWeight::Bold, "monospace"},
        {"0", 10, FontWeight::Normal, "monospace"},
        {"Afloat", lazer::titleSize, FontWeight::SemiBold},
        {"Application", lazer::subtitleSize},
        {"x", 14},
        {"应用", lazer::titleSize, FontWeight::SemiBold},
        {"应用", lazer::subtitleSize},
    };

    unsigned next = 0;
    bool complete() const { return next == std::size(runs); }
    void step(Renderer &renderer) {
        const auto &run = runs[next++];
        const auto start = micros();
        renderer.measureText(run.text, run.size, {.weight = run.weight, .family = run.family}, 0, 1);
        if (g_getenv("AFLOAT_PERF_TRACE"))
            trace("prime_text", "run=%u us=%lld", next, micros() - start);
    }
};
} // namespace launcher
