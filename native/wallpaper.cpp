#include "wallpaper.h"
#include "style.h"
#include "core/ui_phase.h"
#include "render/backend/render_backend.h"
#include "render/backend/render_extension.h"
#include "render/core/async_texture_cache.h"
#include "render/core/shader_program.h"
#include "render/scene/custom_draw_node.h"

#include <GLES2/gl2.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace std;
using namespace lazer;

namespace {

constexpr long long kMaxDecodePixels = 8LL * 1024 * 1024;
constexpr float kBootRevealMs = 3000.f;
constexpr float kSwapMs = 480.f;
constexpr float kFloorMs = 100.f;
constexpr float kOverviewBlurCrossfade = 0.06f;
constexpr float kOverviewBlurMaxFboRadius = 32.f;

// Wallpaper parallax supports three user-selectable motion curves:
// - "smooth" (default): `lazer::backdropEnter` (600ms) + `Ease::OutCubic`, snappy
//   front-loaded launch with a silky far-plane trailing settle (~120ms after Niri lock).
// - "heavy": heavy far-plane harmonic springs (0.94/135 X, 0.94/150 Y, 0.96/115 zoom),
//   physical curved takeoff with ~110-140ms velvety trailing settle and C1 continuity.
// - "sync": near-critically damped harmonic springs matching Niri's foreground tempo.
constexpr SpringSpec kParallaxHeavySpringX{0.94f, 135.f, 0.0004f};
constexpr SpringSpec kParallaxHeavySpringY{0.94f, 150.f, 0.0004f};
constexpr SpringSpec kParallaxHeavySpringZoom{0.96f, 115.f, 0.0004f};
constexpr SpringSpec kParallaxSyncSpringX{0.90f, 220.f, 0.0004f};
constexpr SpringSpec kParallaxSyncSpringY{0.88f, 250.f, 0.0004f};

struct ParallaxAnimator {
    Tween tween;
    Spring spring;
    int curveMode = 0; // 0=smooth, 1=heavy, 2=sync
    float current = 0.5f;
    float targetValue = 0.5f;

    void jump(float v) {
        current = targetValue = v;
        tween.jump(v);
        spring.jump(v);
    }

    void target(float v, int nextCurve, SpringSpec spec) {
        const bool wasSpring = curveMode != 0;
        const bool nextSpring = nextCurve != 0;
        if (wasSpring != nextSpring) {
            tween.jump(current);
            spring.jump(current);
        }
        curveMode = nextCurve;
        targetValue = v;
        if (nextSpring)
            spring.target(v, spec);
        else
            tween.target(v);
    }

    bool advance(bool reduce, float duration, Ease ease) {
        if (curveMode != 0) {
            const bool active = spring.advance(reduce);
            current = spring.current;
            return active;
        }
        const bool active = tween.advance(duration, reduce, ease);
        current = tween.current;
        return active;
    }
};

int parallaxCurveMode(string_view curve) {
    if (curve == "heavy")
        return 1;
    if (curve == "sync")
        return 2;
    return 0; // "smooth"
}

Color floorFor(const WallpaperConfig &config) { return config.light ? config.floorLight : config.floorDark; }
Color floorFor(const OverviewBackdropConfig &config) { return config.light ? config.floorLight : config.floorDark; }

int modeIndex(string_view mode) {
    if (mode == "fit")
        return 1;
    if (mode == "stretch")
        return 2;
    if (mode == "tile")
        return 3;
    if (mode == "center")
        return 4;
    return 0;
}

int parallaxPolicyMode(string_view mode) {
    if (mode == "off")
        return 0;
    if (mode == "force")
        return 2;
    return 1; // "adaptive"
}

int computeWallpaperDecodeTarget(uint32_t sw, uint32_t sh, float effectiveScale) {
    if (sw == 0 || sh == 0)
        return 0;
    const float ratio = max(1.f, effectiveScale);
    long long w = max(1LL, static_cast<long long>(floor(static_cast<double>(sw) * ratio)));
    long long h = max(1LL, static_cast<long long>(floor(static_cast<double>(sh) * ratio)));
    if (w * h > kMaxDecodePixels) {
        const double factor = sqrt(static_cast<double>(kMaxDecodePixels) / static_cast<double>(w * h));
        w = max(1LL, static_cast<long long>(floor(static_cast<double>(w) * factor)));
        h = max(1LL, static_cast<long long>(floor(static_cast<double>(h) * factor)));
        while (w * h > kMaxDecodePixels) {
            if (w >= h && w > 1)
                --w;
            else if (h > 1)
                --h;
            else
                break;
        }
    }
    return static_cast<int>(max(w, h));
}

struct ParallaxDrawParams {
    int mode = 0;      // 0=off, 1=adaptive, 2=force
    int forceMask = 0; // bit 0 = horizontal (1), bit 1 = vertical (2)
    float minZoomX = 1.f;
    float minZoomY = 1.f;
    float progressX = 0.5f;
    float progressY = 0.5f;
};

// Distance from the reveal origin to the farthest corner of the surface.
float coverRadius(float originX, float originY, float width, float height) {
    if (width <= 0.f || height <= 0.f)
        return 0.f;
    const float x = clamp(originX, 0.f, width), y = clamp(originY, 0.f, height);
    const float farX = max(x, width - x), farY = max(y, height - y);
    return sqrtf(farX * farX + farY * farY);
}

constexpr char kVertexShader[] = R"(
precision highp float;
attribute vec2 a_position;
uniform vec2 u_surface_size;
uniform vec2 u_quad_size;
uniform mat3 u_transform;
varying vec2 v_pixel;

void main() {
    vec2 local = a_position * u_quad_size;
    vec3 pixel = u_transform * vec3(local, 1.0);
    v_pixel = pixel.xy;
    vec2 normalized = pixel.xy / u_surface_size;
    gl_Position = vec4(normalized.x * 2.0 - 1.0, 1.0 - normalized.y * 2.0, 0.0, 1.0);
}
)";

constexpr char kFragmentShader[] = R"(
precision highp float;
uniform sampler2D u_texture;
uniform vec2 u_surface_size;
uniform vec2 u_texture_size;
uniform int u_mode;
uniform float u_opacity;
uniform int u_reveal;
uniform float u_radius;
uniform vec2 u_origin;
uniform vec4 u_parallax_params;
uniform vec2 u_parallax_progress;
varying vec2 v_pixel;

void main() {
    vec2 local = v_pixel;
    vec2 rectSize = max(u_surface_size, vec2(1.0));
    int pMode = int(u_parallax_params.x + 0.5);
    int pForceMask = int(u_parallax_params.y + 0.5);
    bool forceX = (pMode == 2) && (pForceMask == 1 || pForceMask == 3);
    bool forceY = (pMode == 2) && (pForceMask == 2 || pForceMask == 3);
    float minZoomX = max(1.0, u_parallax_params.z);
    float minZoomY = max(1.0, u_parallax_params.w);
    vec2 prog = clamp(u_parallax_progress, vec2(0.0), vec2(1.0));
    vec2 uv = vec2(0.0);
    if (u_mode == 5) {
        // Offscreen FBO blit (bottom-origin GL texture -> top-origin surface)
        uv = vec2(local.x / rectSize.x, 1.0 - local.y / rectSize.y);
    } else if (u_mode == 2) {
        // stretch
        bool activeX = (pMode == 1 || forceX) && minZoomX > 1.001;
        bool activeY = forceY && minZoomY > 1.001;
        vec2 scale = vec2(activeX ? 1.0 / minZoomX : 1.0, activeY ? 1.0 / minZoomY : 1.0);
        vec2 slack = max(vec2(0.0), vec2(1.0) - scale);
        vec2 p = vec2(activeX ? prog.x : 0.5, activeY ? prog.y : 0.5);
        uv = p * slack + (local / rectSize) * scale;
    } else if (u_mode == 3) {
        // tile: seamless wrap without zoom
        vec2 tile = max(u_texture_size, vec2(1.0));
        vec2 start = (rectSize - tile) * 0.5;
        float panX = max(minZoomX - 1.0, 0.15);
        float panY = max(minZoomY - 1.0, 0.15);
        vec2 shift = vec2((pMode == 1 || forceX) ? prog.x * panX * rectSize.x : 0.0,
                          forceY ? prog.y * panY * rectSize.y : 0.0);
        uv = fract((local + shift - start) / tile);
    } else if (u_mode == 4) {
        // center: pan across natural pixel overflow on any exceeding axis (X, Y, or both);
        // fall back to subtle framed shift when enabled without natural overflow.
        vec2 tile = max(u_texture_size, vec2(1.0));
        bool natOverflowX = tile.x > rectSize.x + 1.0;
        bool natOverflowY = tile.y > rectSize.y + 1.0;
        bool activeX = false;
        bool activeY = false;
        if (pMode == 1) {
            if (natOverflowX || natOverflowY) {
                activeX = natOverflowX;
                activeY = natOverflowY;
            } else {
                activeX = minZoomX > 1.001;
            }
        } else if (pMode == 2) {
            activeX = forceX && (natOverflowX || minZoomX > 1.001);
            activeY = forceY && (natOverflowY || minZoomY > 1.001);
        }
        vec2 q = vec2(0.0);
        if (natOverflowX) {
            q.x = local.x + (activeX ? prog.x : 0.5) * (tile.x - rectSize.x);
        } else {
            float startX = (rectSize.x - tile.x) * 0.5;
            float shiftX = activeX ? (prog.x - 0.5) * max(0.0, minZoomX - 1.0) * 0.5 * rectSize.x : 0.0;
            q.x = local.x + shiftX - startX;
        }
        if (natOverflowY) {
            q.y = local.y + (activeY ? prog.y : 0.5) * (tile.y - rectSize.y);
        } else {
            float startY = (rectSize.y - tile.y) * 0.5;
            float shiftY = activeY ? (prog.y - 0.5) * max(0.0, minZoomY - 1.0) * 0.5 * rectSize.y : 0.0;
            q.y = local.y + shiftY - startY;
        }
        if (q.x < 0.0 || q.y < 0.0 || q.x > tile.x || q.y > tile.y) {
            discard;
        }
        uv = q / tile;
    } else if (u_mode == 1) {
        // fit: aspect-preserved image over floor, gentle shift when parallax enabled
        float rectAspect = rectSize.x / rectSize.y;
        float texAspect = u_texture_size.x / max(u_texture_size.y, 1.0);
        vec2 scale = vec2(1.0);
        if (texAspect > rectAspect) {
            scale.y = texAspect / rectAspect;
        } else {
            scale.x = rectAspect / texAspect;
        }
        bool activeX = (pMode == 1 || forceX) && minZoomX > 1.001;
        bool activeY = forceY && minZoomY > 1.001;
        float panX = max(0.0, minZoomX - 1.0) * 0.5;
        float panY = max(0.0, minZoomY - 1.0) * 0.5;
        vec2 shift = vec2(activeX ? (prog.x - 0.5) * panX : 0.0, activeY ? (prog.y - 0.5) * panY : 0.0);
        vec2 offset = (vec2(1.0) - scale) * 0.5;
        uv = offset + (local / rectSize + shift) * scale;
        if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
            discard;
        }
    } else {
        // crop:
        // - auto (1):
        //   * significantly tall (baseScale.y < 0.84: 4:3, 1:1, portrait) -> vertical
        //     parallax using pure natural overflow (0% extra zoom for any workspace count).
        //   * naturally wide (baseScale.x < 0.992: 16:9, 21:9, etc.) -> horizontal
        //     parallax using pure natural overflow (0% extra zoom for any column count).
        //   * matched or slightly taller landscape (16:10, 3:2) -> horizontal parallax
        //     with dynamic overscan zoom (`minZoomX`) to create travel space.
        // - custom (2): honor independent X/Y toggles and zoom uniformly only as needed
        //   to meet minZoom on enabled axes.
        float rectAspect = rectSize.x / rectSize.y;
        float texAspect = u_texture_size.x / max(u_texture_size.y, 1.0);
        vec2 baseScale = vec2(1.0);
        if (texAspect > rectAspect) {
            baseScale.x = rectAspect / texAspect;
        } else {
            baseScale.y = texAspect / rectAspect;
        }
        bool natOverflowX = baseScale.x < 0.992;
        bool natOverflowY = baseScale.y < 0.992;
        bool strongOverflowY = baseScale.y < 0.84;
        bool activeX = false;
        bool activeY = false;
        float zoom = 1.0;
        if (pMode == 1) {
            if (strongOverflowY) {
                activeY = true;
                zoom = 1.0;
            } else if (natOverflowX) {
                activeX = true;
                zoom = 1.0;
            } else {
                activeX = minZoomX > 1.001;
                zoom = activeX ? minZoomX : 1.0;
            }
        } else if (pMode == 2) {
            activeX = forceX && (natOverflowX || minZoomX > 1.001);
            activeY = forceY && (natOverflowY || minZoomY > 1.001);
            float zoomX = (forceX && minZoomX > 1.001) ? max(1.0, baseScale.x * minZoomX) : 1.0;
            float zoomY = (forceY && minZoomY > 1.001) ? max(1.0, baseScale.y * minZoomY) : 1.0;
            zoom = max(zoomX, zoomY);
        }
        vec2 scale = baseScale / zoom;
        vec2 slack = max(vec2(0.0), vec2(1.0) - scale);
        vec2 p = vec2(activeX ? prog.x : 0.5, activeY ? prog.y : 0.5);
        vec2 offset = p * slack;
        uv = offset + (local / rectSize) * scale;
        if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
            discard;
        }
    }
    vec4 texel = texture2D(u_texture, uv);
    float coverage = 1.0;
    if (u_reveal != 0) {
        float dist = distance(local, u_origin);
        coverage = clamp(u_radius - dist + 0.5, 0.0, 1.0);
        if (coverage <= 0.0) {
            discard;
        }
    }
    float a = texel.a * u_opacity * coverage;
    if (a <= 0.0) {
        discard;
    }
    gl_FragColor = vec4(texel.rgb * a, a);
}
)";

// One pre-multiplied-alpha GL program shared by both wallpaper slots, the
// reveal disc, and the overview backdrop. Fit math follows Noctalia's
// ImageProgram so crop/fit/stretch match an Image control pixel for pixel;
// tile/center use the source image's logical size (sourceWidth/sourceHeight)
// like Qt's Tile/Pad, independent of the decoded buffer size or fractional scale.
class WallpaperProgram final : public RenderExtension {
  public:
    void ensureInitialized();
    void destroy() override;
    void abandon() noexcept override;
    void draw(const CustomDrawContext &context, TextureId texture, float textureWidth, float textureHeight, int mode,
              float opacity, bool reveal, float radius, float originX, float originY,
              const ParallaxDrawParams &parallax = {}) const;

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_texture = -1;
    GLint m_textureSize = -1;
    GLint m_mode = -1;
    GLint m_opacity = -1;
    GLint m_reveal = -1;
    GLint m_radius = -1;
    GLint m_origin = -1;
    GLint m_parallaxParams = -1;
    GLint m_parallaxProgress = -1;
};

void WallpaperProgram::ensureInitialized() {
    if (m_program.isValid() || m_failed)
        return;
    try {
        m_program.create(kVertexShader, kFragmentShader);
        m_position = glGetAttribLocation(m_program.id(), "a_position");
        m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
        m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
        m_transform = glGetUniformLocation(m_program.id(), "u_transform");
        m_texture = glGetUniformLocation(m_program.id(), "u_texture");
        m_textureSize = glGetUniformLocation(m_program.id(), "u_texture_size");
        m_mode = glGetUniformLocation(m_program.id(), "u_mode");
        m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
        m_reveal = glGetUniformLocation(m_program.id(), "u_reveal");
        m_radius = glGetUniformLocation(m_program.id(), "u_radius");
        m_origin = glGetUniformLocation(m_program.id(), "u_origin");
        m_parallaxParams = glGetUniformLocation(m_program.id(), "u_parallax_params");
        m_parallaxProgress = glGetUniformLocation(m_program.id(), "u_parallax_progress");
        if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_texture < 0 ||
            m_textureSize < 0 || m_mode < 0 || m_opacity < 0 || m_reveal < 0 || m_radius < 0 ||
            m_origin < 0 || m_parallaxParams < 0 || m_parallaxProgress < 0)
            throw runtime_error("missing wallpaper shader location");
    } catch (const exception &error) {
        fprintf(stderr, "mono_us=%lld event=wallpaper_shader_failed reason=%s\n", micros(), error.what());
        m_program.destroy();
        m_failed = true;
        m_position = m_surfaceSize = m_quadSize = m_transform = m_texture = m_textureSize = -1;
        m_mode = m_opacity = m_reveal = m_radius = m_origin = m_parallaxParams = m_parallaxProgress = -1;
    }
}

void WallpaperProgram::destroy() {
    m_program.destroy();
    m_position = m_surfaceSize = m_quadSize = m_transform = m_texture = m_textureSize = -1;
    m_mode = m_opacity = m_reveal = m_radius = m_origin = m_parallaxParams = m_parallaxProgress = -1;
}

void WallpaperProgram::abandon() noexcept { m_program.abandon(); }

void WallpaperProgram::draw(const CustomDrawContext &context, TextureId texture, float textureWidth,
                            float textureHeight, int mode, float opacity, bool reveal, float radius, float originX,
                            float originY, const ParallaxDrawParams &parallax) const {
    if (!m_program.isValid() || !texture || context.width <= 0.f || context.height <= 0.f || context.surfaceWidth <= 0.f ||
        context.surfaceHeight <= 0.f || opacity <= 0.f)
        return;
    static constexpr array<GLfloat, 12> vertices = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                                    0.f, 1.f, 1.f, 0.f, 1.f, 1.f};
    glUseProgram(m_program.id());
    glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
    glUniform2f(m_quadSize, context.width, context.height);
    glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
    glUniform2f(m_textureSize, max(textureWidth, 1.f), max(textureHeight, 1.f));
    glUniform1i(m_mode, mode);
    glUniform1f(m_opacity, opacity * context.opacity);
    glUniform1i(m_reveal, reveal ? 1 : 0);
    glUniform1f(m_radius, radius);
    glUniform2f(m_origin, originX, originY);
    glUniform4f(m_parallaxParams, float(parallax.mode), float(parallax.forceMask), max(1.f, parallax.minZoomX),
                max(1.f, parallax.minZoomY));
    glUniform2f(m_parallaxProgress, clamp(parallax.progressX, 0.f, 1.f), clamp(parallax.progressY, 0.f, 1.f));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture.value()));
    glUniform1i(m_texture, 0);
    const auto attr = static_cast<GLuint>(m_position);
    glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, vertices.data());
    glEnableVertexAttribArray(attr);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisableVertexAttribArray(attr);
}

class WallpaperLayerNode final : public CustomDrawNode {
  public:
    void setLayer(const TextureHandle &handle, int layerMode, float layerOpacity, bool layerReveal, float layerRadius,
                  float ox, float oy, const ParallaxDrawParams &layerParallax = {}) {
        texture = handle;
        mode = layerMode;
        nodeOpacity = layerOpacity;
        reveal = layerReveal;
        radius = layerRadius;
        originX = ox;
        originY = oy;
        parallax = layerParallax;
    }
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override {
        if (!texture.valid() || nodeOpacity <= 0.f)
            return;
        auto &program = backend.extension<WallpaperProgram>();
        program.ensureInitialized();
        const float logicalWidth = float(texture.sourceWidth > 0 ? texture.sourceWidth : texture.width);
        const float logicalHeight = float(texture.sourceHeight > 0 ? texture.sourceHeight : texture.height);
        program.draw(context, texture.id, logicalWidth, logicalHeight, mode, nodeOpacity, reveal, radius, originX,
                     originY, parallax);
    }

  private:
    TextureHandle texture;
    int mode = 0;
    float nodeOpacity = 1.f;
    bool reveal = false;
    float radius = 0.f, originX = 0.f, originY = 0.f;
    ParallaxDrawParams parallax;
};

// Offscreen ping-pong FBO cache for OverviewBackdropSurface Gaussian blur.
// Lives in RenderBackend::extension<> so GPU teardown and graphics-reset
// abandonment run with the right EGL lifecycle.
class OverviewBlurCache final : public RenderExtension {
  public:
    struct Signature {
        uint64_t textureId = 0;
        int mode = 0;
        uint32_t fboW = 0, fboH = 0;
        int blurKey = 0;
        int surfW = 0, surfH = 0;
        uint32_t floorRgba = 0;
        bool operator==(const Signature &) const = default;
    };

    struct Entry {
        unique_ptr<RenderFramebuffer> fboA;
        unique_ptr<RenderFramebuffer> fboB;
        Signature sig;
        bool baked = false;
    };

    void destroy() override {
        entries.clear();
        pendingEvict.clear();
    }

    void abandon() noexcept override {
        for (auto &[_, entry] : entries) {
            if (entry.fboA)
                entry.fboA->abandon();
            if (entry.fboB)
                entry.fboB->abandon();
        }
        entries.clear();
        pendingEvict.clear();
    }

    void sweepPending() {
        for (uint64_t key : pendingEvict)
            entries.erase(key);
        pendingEvict.clear();
    }

    void evictNow(uint64_t key) { entries.erase(key); }

    void deferEvict(uint64_t key) { pendingEvict.push_back(key); }

    TextureId bake(RenderBackend &backend, uint64_t key, const TextureHandle &texture, int mode, float blur,
                   const Color &floor, const CustomDrawContext &context) {
        sweepPending();
        if (!texture.valid() || context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f)
            return {};
        const int maxTex = max(64, backend.maxTextureSize());
        const uint32_t maxW = min<uint32_t>(1280u, static_cast<uint32_t>(maxTex));
        const uint32_t fboW =
            clamp(static_cast<uint32_t>(lround(context.surfaceWidth * 0.5f)), 1u, maxW);
        const uint32_t fboH =
            clamp(static_cast<uint32_t>(lround(double(fboW) * double(context.surfaceHeight) /
                                               max(1.0, double(context.surfaceWidth)))),
                  1u, static_cast<uint32_t>(maxTex));
        const auto packByte = [](float c) -> uint32_t {
            return static_cast<uint32_t>(clamp(int(lround(c * 255.f)), 0, 255));
        };
        const Signature sig{
            texture.id.value(),
            mode,
            fboW,
            fboH,
            int(lround(clamp(blur, 0.f, 1.f) * 200.f)),
            int(lround(context.surfaceWidth)),
            int(lround(context.surfaceHeight)),
            (packByte(floor.r) << 16) | (packByte(floor.g) << 8) | packByte(floor.b),
        };

        auto &entry = entries[key];
        const bool sizeOk = entry.fboA && entry.fboB && entry.fboA->valid() && entry.fboB->valid() &&
                            entry.fboA->width() == fboW && entry.fboA->height() == fboH &&
                            entry.fboB->width() == fboW && entry.fboB->height() == fboH;
        if (sizeOk && entry.baked && entry.sig == sig)
            return entry.fboA->colorTexture();

        if (!sizeOk) {
            entry.fboA = backend.createFramebuffer(fboW, fboH);
            entry.fboB = backend.createFramebuffer(fboW, fboH);
            entry.baked = false;
            if (!entry.fboA || !entry.fboB || !entry.fboA->valid() || !entry.fboB->valid()) {
                entry.fboA.reset();
                entry.fboB.reset();
                return {};
            }
        }

        auto &program = backend.extension<WallpaperProgram>();
        program.ensureInitialized();
        const float logicalWidth = float(texture.sourceWidth > 0 ? texture.sourceWidth : texture.width);
        const float logicalHeight = float(texture.sourceHeight > 0 ? texture.sourceHeight : texture.height);

        const uint32_t restoreW = max(1u, static_cast<uint32_t>(lround(context.surfaceWidth * context.pixelScaleX)));
        const uint32_t restoreH = max(1u, static_cast<uint32_t>(lround(context.surfaceHeight * context.pixelScaleY)));

        // Pass 0: render framed wallpaper over opaque theme floor into fboA.
        // Using logical surface dimensions keeps crop/fit/stretch/tile/center
        // proportions identical to full-screen rendering while viewport scales to fboW x fboH.
        CustomDrawContext fboCtx;
        fboCtx.surfaceWidth = context.surfaceWidth;
        fboCtx.surfaceHeight = context.surfaceHeight;
        fboCtx.width = context.surfaceWidth;
        fboCtx.height = context.surfaceHeight;
        fboCtx.pixelScaleX = 1.f;
        fboCtx.pixelScaleY = 1.f;
        fboCtx.transform = Mat3::identity();
        fboCtx.opacity = 1.f;

        backend.bindFramebuffer(*entry.fboA);
        backend.setViewport(fboW, fboH);
        backend.disableScissor();
        backend.clear(rgba(floor.r, floor.g, floor.b, 1.f));
        backend.setBlendMode(RenderBlendMode::PremultipliedAlpha);
        program.draw(fboCtx, texture.id, logicalWidth, logicalHeight, mode, 1.f, false, 0.f, 0.f, 0.f, {});

        // Pass 1 + 2: separable Gaussian blur (H: fboA -> fboB, V: fboB -> fboA).
        // Two vertical flips in BlurProgram return fboA to standard bottom-origin GL layout.
        const float radius = clamp(blur * kOverviewBlurMaxFboRadius, 0.5f, 38.f);
        backend.bindFramebuffer(*entry.fboB);
        backend.setViewport(fboW, fboH);
        backend.setBlendMode(RenderBlendMode::Disabled);
        backend.drawFramebufferBlur(entry.fboA->colorTexture(), fboW, fboH, 1.f, 0.f, radius);

        backend.bindFramebuffer(*entry.fboA);
        backend.setViewport(fboW, fboH);
        backend.setBlendMode(RenderBlendMode::Disabled);
        backend.drawFramebufferBlur(entry.fboB->colorTexture(), fboW, fboH, 0.f, 1.f, radius);

        // Restore surface framebuffer and state for subsequent Noctalia nodes.
        backend.bindDefaultFramebuffer();
        backend.setViewport(restoreW, restoreH);
        backend.setBlendMode(RenderBlendMode::PremultipliedAlpha);

        entry.sig = sig;
        entry.baked = true;
        return entry.fboA->colorTexture();
    }

  private:
    unordered_map<uint64_t, Entry> entries;
    vector<uint64_t> pendingEvict;
};

class OverviewBlurNode final : public CustomDrawNode {
  public:
    explicit OverviewBlurNode(uint64_t key) : cacheKey(key) {}
    void setContent(const TextureHandle &handle, int layerMode, float blurValue, Color floorColor) {
        texture = handle;
        mode = layerMode;
        blur = clamp(blurValue, 0.f, 1.f);
        floor = floorColor;
    }
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override {
        if (!texture.valid())
            return;
        auto &program = backend.extension<WallpaperProgram>();
        program.ensureInitialized();
        const float logicalWidth = float(texture.sourceWidth > 0 ? texture.sourceWidth : texture.width);
        const float logicalHeight = float(texture.sourceHeight > 0 ? texture.sourceHeight : texture.height);
        if (blur <= 0.001f) {
            program.draw(context, texture.id, logicalWidth, logicalHeight, mode, 1.f, false, 0.f, 0.f, 0.f, {});
            return;
        }
        auto &blurCache = backend.extension<OverviewBlurCache>();
        const TextureId blurred = blurCache.bake(backend, cacheKey, texture, mode, blur, floor, context);
        if (!blurred) {
            program.draw(context, texture.id, logicalWidth, logicalHeight, mode, 1.f, false, 0.f, 0.f, 0.f, {});
            return;
        }
        if (blur < kOverviewBlurCrossfade) {
            program.draw(context, texture.id, logicalWidth, logicalHeight, mode, 1.f, false, 0.f, 0.f, 0.f, {});
            program.draw(context, blurred, context.surfaceWidth, context.surfaceHeight, 5,
                         blur / kOverviewBlurCrossfade, false, 0.f, 0.f, 0.f, {});
        } else {
            program.draw(context, blurred, context.surfaceWidth, context.surfaceHeight, 5, 1.f, false, 0.f, 0.f, 0.f,
                         {});
        }
    }

  private:
    uint64_t cacheKey = 0;
    TextureHandle texture;
    int mode = 0;
    float blur = 0.f;
    Color floor{};
};

atomic<uint64_t> g_overviewBlurKey{1};

} // namespace

struct WallpaperSurface::Impl {
    WallpaperSurface &surface;
    AsyncTextureCache *cache = nullptr;
    WallpaperConfig config;
    Node root;
    Box *floorBox = nullptr;
    WallpaperLayerNode *settledLayer = nullptr;
    WallpaperLayerNode *revealLayer = nullptr;

    struct Slot {
        string path;
        ImageDecodeRequest request{};
        bool hasRequest = false;
        AsyncTextureCache::ReadySubscription sub;
        optional<ImageDecodeRequest> retiring;
        TextureHandle texture;
        bool loading = false;
        bool failed = false;
    };
    Slot slots[2];
    int settledSlot = 0, incomingSlot = 1;

    string pendingPath;
    bool takeoverOnStart = false, takeoverFailed = false;
    bool configured = false, introStarted = false, settledOnce = false;
    bool bootRevealActive = false, bootRevealWaitingForImage = false;
    bool revealWaitingForImage = false, directSettle = false;
    bool revealing = false, revealBoot = false;
    float revealRadius = 0.f, revealDuration = 0.f, revealFrom = 0.f, revealTo = 0.f;
    float originX = 0.f, originY = 0.f;
    bool hasNextOrigin = false;
    float nextOriginX = 0.f, nextOriginY = 0.f;
    long long revealStart = 0;

    bool hiding = false;
    float settledOpacity = 1.f, hideFrom = 1.f;
    long long hideStart = 0;

    Color floorCurrent, floorFrom, floorTo;
    long long floorStart = 0;
    bool floorAnimating = false;
    bool moving = false;

    ParallaxAnimator parallaxX, parallaxY, parallaxZoomX, parallaxZoomY;
    int parallaxCol = 1, parallaxColCount = 1;
    int parallaxWs = 1, parallaxWsCount = 1;
    bool parallaxInitialized = false;
    WallpaperBackdropSnapshot lastPublishedBackdrop{};

    Impl(WallpaperSurface &s, RenderContext &renderer, const WallpaperConfig &initial, bool takeover)
        : surface(s), cache(renderer.asyncTextureCache()), config(initial), takeoverOnStart(takeover) {
        floorCurrent = floorFrom = floorTo = floorFor(config);
        floorBox = box(root, floorCurrent, 0);
        settledLayer = child<WallpaperLayerNode>(root);
        revealLayer = child<WallpaperLayerNode>(root);
        settledLayer->setVisible(false);
        revealLayer->setVisible(false);
        settledLayer->setHitTestVisible(false);
        revealLayer->setHitTestVisible(false);
        parallaxX.jump(computeWallpaperParallaxProgress(config, 1, 1));
        parallaxY.jump(computeWallpaperParallaxProgress(config, 1, 1));
        parallaxZoomX.jump(computeWallpaperParallaxMinZoom(config, 1));
        parallaxZoomY.jump(computeWallpaperParallaxMinZoom(config, 1));
    }
    ~Impl() {
        clearSlot(0);
        clearSlot(1);
    }

    int decodeTarget = 0;
    ImageDecodeRequest makeRequest(const string &path) const {
        ImageDecodeRequest request;
        request.path = path;
        request.targetSize = decodeTarget;
        request.generation = cache ? cache->generation(path) : 0;
        return request;
    }

    void clearSlot(int idx) {
        Slot &s = slots[idx];
        s.sub.disconnect();
        if (s.hasRequest) {
            if (cache)
                cache->release(s.request);
            s.hasRequest = false;
        }
        if (s.retiring) {
            if (cache)
                cache->release(*s.retiring);
            s.retiring.reset();
        }
        s.path.clear();
        s.texture = {};
        s.loading = false;
        s.failed = false;
    }

    void setSlotSource(int idx, const string &path) {
        Slot &s = slots[idx];
        if (path.empty()) {
            clearSlot(idx);
            return;
        }
        if (s.path == path) {
            if (!cache) {
                s.failed = true;
                return;
            }
            const auto request = makeRequest(path);
            if (s.hasRequest && s.request == request)
                return;
            s.sub.disconnect();
            if (s.hasRequest) {
                if (s.texture.valid() && !s.retiring.has_value()) {
                    s.retiring = s.request;
                } else if (cache) {
                    cache->release(s.request);
                }
                s.hasRequest = false;
            }
            if (s.retiring && !s.texture.valid()) {
                if (cache)
                    cache->release(*s.retiring);
                s.retiring.reset();
            }
            s.request = request;
            s.hasRequest = true;
            s.failed = false;
            s.loading = false;
            const TextureHandle handle = cache->acquire(request);
            if (handle.id != 0) {
                s.texture = handle;
                if (s.retiring) {
                    cache->release(*s.retiring);
                    s.retiring.reset();
                }
            } else if (cache->failed(request)) {
                s.texture = {};
                s.failed = true;
                if (s.retiring) {
                    cache->release(*s.retiring);
                    s.retiring.reset();
                }
            } else {
                s.loading = true;
                s.sub = cache->subscribeReady(request,
                                              [this, idx, request](TextureHandle ready) {
                                                  onSlotReady(idx, request, ready);
                                              });
            }
            return;
        }
        clearSlot(idx);
        s.path = path;
        if (!cache) {
            s.failed = true;
            return;
        }
        const auto request = makeRequest(path);
        s.request = request;
        s.hasRequest = true;
        const TextureHandle handle = cache->acquire(request);
        if (handle.id != 0) {
            s.texture = handle;
            return;
        }
        if (cache->failed(request)) {
            s.failed = true;
            return;
        }
        s.loading = true;
        s.sub = cache->subscribeReady(
            request, [this, idx, request](TextureHandle ready) { onSlotReady(idx, request, ready); });
    }

    void onSlotReady(int idx, const ImageDecodeRequest &request, TextureHandle handle) {
        Slot &s = slots[idx];
        if (!s.hasRequest || !(s.request == request))
            return;
        s.sub.disconnect();
        if (handle.id != 0) {
            s.texture = handle;
            s.failed = false;
        } else {
            s.texture = {};
            s.failed = true;
            if (cache && !s.path.empty()) {
                // Let a later request for the same path decode again rather
                // than reusing a stale failed entry.
                cache->invalidatePath(s.path);
            }
        }
        s.loading = false;
        if (s.retiring) {
            if (cache)
                cache->release(*s.retiring);
            s.retiring.reset();
        }
        if (idx == incomingSlot) {
            if (!pendingPath.empty() && slots[incomingSlot].path == pendingPath)
                handleIncomingResolved();
        }
        surface.requestUpdate();
    }

    void updateDecodeSize() {
        if (!configured)
            return;
        const int target = computeWallpaperDecodeTarget(surface.width(), surface.height(), surface.effectiveBufferScale());
        if (target <= 0 || target == decodeTarget)
            return;
        decodeTarget = target;
        for (int i = 0; i < 2; ++i) {
            if (!slots[i].path.empty()) {
                const string path = slots[i].path;
                setSlotSource(i, path);
            }
        }
        if (!pendingPath.empty() && slots[incomingSlot].path == pendingPath && !slots[incomingSlot].loading)
            handleIncomingResolved();
    }

    bool canMapStart() const {
        if (config.path.empty())
            return true;
        return slots[settledSlot].texture.valid() || takeoverFailed;
    }

    void configure(uint32_t w, uint32_t h) {
        if (w == 0 || h == 0)
            return;
        root.setSize(float(w), float(h));
        place(*floorBox, 0, 0, float(w), float(h));
        place(*settledLayer, 0, 0, float(w), float(h));
        configured = true;
        updateDecodeSize();
        if (!introStarted) {
            introStarted = true;
            settledOnce = true;
            if (takeoverOnStart) {
                // The host already completed the session boot reveal, so show
                // the settled wallpaper directly on the first mapped frame.
                settleTakeover();
            } else {
                beginWallpaper(config.path, true);
            }
        }
        surface.requestUpdate();
    }

    void scaleChanged() {
        updateDecodeSize();
        surface.requestUpdate();
    }

    float parallaxTargetFor(int index, int count) const {
        return computeWallpaperParallaxProgress(config, index, count);
    }

    void setParallaxTarget(int colIndex, int colCount, int workspaceIndex, int workspaceCount, bool immediate) {
        const int nextCol = max(1, colIndex);
        const int nextColCount = max(1, colCount);
        const int nextWs = max(1, workspaceIndex);
        const int nextWsCount = max(1, workspaceCount);
        const float tx = parallaxTargetFor(nextCol, nextColCount);
        const float ty = parallaxTargetFor(nextWs, nextWsCount);
        const float zx = computeWallpaperParallaxMinZoom(config, nextColCount);
        const float zy = computeWallpaperParallaxMinZoom(config, nextWsCount);
        const bool snap = immediate || !parallaxInitialized || !wallpaperParallaxEnabled(config);
        const int curve = parallaxCurveMode(config.parallaxCurve);
        const SpringSpec specX = curve == 1 ? kParallaxHeavySpringX : kParallaxSyncSpringX;
        const SpringSpec specY = curve == 1 ? kParallaxHeavySpringY : kParallaxSyncSpringY;
        const SpringSpec specZoom = curve == 1 ? kParallaxHeavySpringZoom : kParallaxSyncSpringX;
        const bool changed = !parallaxInitialized || nextCol != parallaxCol || nextColCount != parallaxColCount ||
                             nextWs != parallaxWs || nextWsCount != parallaxWsCount || parallaxX.targetValue != tx ||
                             parallaxY.targetValue != ty || parallaxZoomX.targetValue != zx ||
                             parallaxZoomY.targetValue != zy || parallaxX.curveMode != curve;
        parallaxInitialized = true;
        parallaxCol = nextCol;
        parallaxColCount = nextColCount;
        parallaxWs = nextWs;
        parallaxWsCount = nextWsCount;
        if (snap) {
            parallaxX.jump(tx);
            parallaxY.jump(ty);
            parallaxZoomX.jump(zx);
            parallaxZoomY.jump(zy);
        } else {
            parallaxX.target(tx, curve, specX);
            parallaxY.target(ty, curve, specY);
            parallaxZoomX.target(zx, curve, specZoom);
            parallaxZoomY.target(zy, curve, specZoom);
        }
        if (changed && configured)
            surface.requestUpdate();
    }

    void setConfig(const WallpaperConfig &next) {
        if (next == config)
            return;
        const bool pathChanged = next.path != config.path;
        const bool lightChanged = next.light != config.light;
        const bool parallaxChanged = next.parallax != config.parallax ||
                                     next.parallaxHorizontal != config.parallaxHorizontal ||
                                     next.parallaxVertical != config.parallaxVertical ||
                                     next.parallaxMode != config.parallaxMode ||
                                     next.parallaxSingleAlign != config.parallaxSingleAlign ||
                                     next.parallaxCurve != config.parallaxCurve ||
                                     next.parallaxSpan != config.parallaxSpan ||
                                     next.parallaxZoom != config.parallaxZoom ||
                                     next.reducedMotion != config.reducedMotion;
        const Color previousFloor = floorFor(config);
        config = next;
        if (lightChanged || !(floorFor(config) == previousFloor))
            animateFloor();
        if (parallaxChanged) {
            const float tx = parallaxTargetFor(parallaxCol, parallaxColCount);
            const float ty = parallaxTargetFor(parallaxWs, parallaxWsCount);
            const float zx = computeWallpaperParallaxMinZoom(config, parallaxColCount);
            const float zy = computeWallpaperParallaxMinZoom(config, parallaxWsCount);
            const int curve = parallaxCurveMode(config.parallaxCurve);
            const SpringSpec specX = curve == 1 ? kParallaxHeavySpringX : kParallaxSyncSpringX;
            const SpringSpec specY = curve == 1 ? kParallaxHeavySpringY : kParallaxSyncSpringY;
            const SpringSpec specZoom = curve == 1 ? kParallaxHeavySpringZoom : kParallaxSyncSpringX;
            if (!parallaxInitialized || !wallpaperParallaxEnabled(config)) {
                parallaxX.jump(tx);
                parallaxY.jump(ty);
                parallaxZoomX.jump(zx);
                parallaxZoomY.jump(zy);
            } else {
                parallaxX.target(tx, curve, specX);
                parallaxY.target(ty, curve, specY);
                parallaxZoomX.target(zx, curve, specZoom);
                parallaxZoomY.target(zy, curve, specZoom);
            }
        }
        if (!configured)
            return;
        if (pathChanged) {
            // Before takeover has a settled frame there is nothing on screen
            // to reveal over; switching again simply settles the latest path
            // so the first committed frame cannot deadlock behind the gate.
            if (takeoverOnStart && !slots[settledSlot].texture.valid())
                settleTakeover();
            else
                beginWallpaper(config.path, !settledOnce);
        } else {
            surface.requestUpdate();
        }
    }

    void settleTakeover() {
        stopReveal();
        stopHide();
        pendingPath.clear();
        revealRadius = 0.f;
        directSettle = false;
        settledOpacity = 1.f;
        trace("wallpaper_start", "boot=0 mode=%s configured=%d", config.mode.c_str(), !config.path.empty());
        if (config.path.empty()) {
            discardIncoming();
            surface.requestUpdate();
            return;
        }
        settleDirectly(config.path);
    }

    void animateFloor() {
        const Color target = floorFor(config);
        if (target == floorTo && !floorAnimating)
            return;
        floorFrom = floorCurrent;
        floorTo = target;
        floorStart = micros();
        floorAnimating = true;
    }

    string bootOutcome(const string &path) const {
        if (path.empty())
            return "empty";
        const Slot &in = slots[incomingSlot];
        if (in.failed && in.path == path)
            return "error";
        if (config.reducedMotion)
            return "reduced-motion";
        if (path == slots[settledSlot].path)
            return "unchanged";
        return "reveal";
    }

    void stopReveal() {
        revealing = false;
        revealRadius = 0.f;
        revealWaitingForImage = false;
        bootRevealWaitingForImage = false;
    }
    void stopHide() { hiding = false; }
    void startHide() {
        if (!slots[settledSlot].texture.valid()) {
            settledOpacity = 0.f;
            hiding = false;
            return;
        }
        hideFrom = settledOpacity;
        hideStart = micros();
        hiding = true;
    }

    void startRevealAnimation() {
        revealWaitingForImage = false;
        bootRevealWaitingForImage = false;
        revealing = true;
        revealBoot = bootRevealActive;
        revealStart = micros();
        revealFrom = 0.f;
        revealTo = coverRadius(originX, originY, float(surface.width()), float(surface.height()));
        revealDuration = revealBoot ? kBootRevealMs : kSwapMs;
        trace("wallpaper_reveal_start", "boot=%d duration_ms=%.0f radius=%.0f", revealBoot ? 1 : 0, revealDuration,
              revealTo);
        surface.requestUpdate();
    }

    void beginWallpaper(const string &path, bool isBootReveal) {
        stopReveal();
        stopHide();
        bootRevealActive = isBootReveal;
        if (bootRevealActive) {
            const string outcome = bootOutcome(path);
            if (outcome != "reveal") {
                settleWithoutReveal(outcome, path);
                return;
            }
        }
        if (path.empty()) {
            pendingPath.clear();
            revealRadius = 0.f;
            directSettle = false;
            startHide();
            trace("wallpaper_clear", "");
            surface.requestUpdate();
            return;
        }
        settledOpacity = 1.f;
        if (path == slots[settledSlot].path) {
            if (!pendingPath.empty())
                discardIncoming();
            settledOpacity = 1.f;
            revealRadius = 0.f;
            surface.requestUpdate();
            return;
        }
        if (config.reducedMotion) {
            settledOpacity = 1.f;
            settleDirectly(path);
            return;
        }
        if (!pendingPath.empty())
            promoteIncoming();
        if (hasNextOrigin && !bootRevealActive) {
            originX = clamp(nextOriginX, 0.f, max(0.f, float(surface.width())));
            originY = clamp(nextOriginY, 0.f, max(0.f, float(surface.height())));
            hasNextOrigin = false;
        } else {
            originX = static_cast<float>(surface.width()) * 0.5f;
            originY = static_cast<float>(surface.height()) * 0.5f;
            hasNextOrigin = false;
        }
        pendingPath = path;
        revealRadius = 0.f;
        revealWaitingForImage = true;
        directSettle = false;
        trace("wallpaper_start", "boot=%d mode=%s", bootRevealActive ? 1 : 0, config.mode.c_str());
        setSlotSource(incomingSlot, path);
        if (slots[incomingSlot].texture.valid() || slots[incomingSlot].failed)
            handleIncomingResolved();
        else
            surface.requestUpdate();
    }

    void settleDirectly(const string &path) {
        if (path.empty()) {
            discardIncoming();
            return;
        }
        stopReveal();
        directSettle = true;
        pendingPath = path;
        revealRadius = 0.f;
        settledOpacity = 1.f;
        stopHide();
        setSlotSource(incomingSlot, path);
        if (slots[incomingSlot].texture.valid() || slots[incomingSlot].failed)
            handleIncomingResolved();
        else
            surface.requestUpdate();
    }

    void settleWithoutReveal(const string &outcome, const string &path) {
        if (outcome == "empty") {
            pendingPath.clear();
            revealRadius = 0.f;
            revealing = false;
            revealWaitingForImage = false;
            directSettle = false;
            startHide();
        } else if (outcome == "error") {
            discardIncoming();
        } else if (outcome == "reduced-motion") {
            settledOpacity = 1.f;
            stopHide();
            settleDirectly(path);
        } else {
            settledOpacity = 1.f;
            stopHide();
        }
        surface.requestUpdate();
    }

    void handleIncomingResolved() {
        if (pendingPath.empty())
            return;
        Slot &s = slots[incomingSlot];
        if (s.path != pendingPath)
            return;
        if (s.failed) {
            handleIncomingFailed();
            return;
        }
        if (!s.texture.valid())
            return;
        if (surface.onSourceReady)
            surface.onSourceReady();
        if (directSettle) {
            directSettle = false;
            promoteIncoming();
            trace("wallpaper_settled", "mode=%s", config.mode.c_str());
            surface.requestUpdate();
            return;
        }
        if (revealWaitingForImage || bootRevealWaitingForImage)
            startRevealAnimation();
    }

    void handleIncomingFailed() {
        trace("wallpaper_failed", "boot=%d", bootRevealActive ? 1 : 0);
        if (bootRevealActive) {
            settleWithoutReveal("error", {});
        } else {
            takeoverFailed = true;
            discardIncoming();
            surface.requestUpdate();
        }
    }

    void promoteIncoming() {
        stopReveal();
        stopHide();
        if (!slots[incomingSlot].texture.valid()) {
            discardIncoming();
            return;
        }
        const int released = settledSlot;
        const int incoming = incomingSlot;
        pendingPath.clear();
        bootRevealWaitingForImage = false;
        revealWaitingForImage = false;
        directSettle = false;
        settledOpacity = 1.f;
        settledSlot = incoming;
        incomingSlot = released;
        revealRadius = 0.f;
        clearSlot(released);
    }

    void discardIncoming() {
        stopReveal();
        stopHide();
        pendingPath.clear();
        revealRadius = 0.f;
        directSettle = false;
        clearSlot(incomingSlot);
    }

    void advanceReveal() {
        const float t = revealDuration > 0.f ? unit(elapsed(revealStart) / revealDuration) : 1.f;
        const float curved = revealBoot ? t * t : 1.f - powf(1.f - t, 3.f);
        revealRadius = revealFrom + (revealTo - revealFrom) * curved;
        if (t >= 1.f) {
            revealRadius = revealTo;
            const bool wasBoot = revealBoot;
            promoteIncoming();
            trace("wallpaper_reveal_done", "boot=%d", wasBoot ? 1 : 0);
            bootRevealActive = false;
        }
    }

    void advanceHide() {
        const float t = unit(elapsed(hideStart) / kSwapMs);
        const float curved = 1.f - powf(1.f - t, 3.f);
        settledOpacity = hideFrom + (0.f - hideFrom) * curved;
        if (t >= 1.f) {
            settledOpacity = 0.f;
            hiding = false;
        }
    }

    void prepare() {
        moving = false;
        if (surface.width() == 0 || surface.height() == 0)
            return;
        UiPhaseScope scope(UiPhase::Layout);
        if (floorAnimating) {
            const float t = unit(elapsed(floorStart) / kFloorMs);
            floorCurrent = lerpColor(floorFrom, floorTo, t);
            if (t >= 1.f) {
                floorCurrent = floorTo;
                floorAnimating = false;
            }
            moving |= floorAnimating;
        }
        floorBox->setFill(floorCurrent);
        if (hiding) {
            advanceHide();
            moving |= hiding;
        }
        if (revealing) {
            advanceReveal();
            moving |= revealing;
        }
        moving |= parallaxX.advance(config.reducedMotion, backdropEnter, Ease::OutCubic);
        moving |= parallaxY.advance(config.reducedMotion, backdropEnter, Ease::OutCubic);
        moving |= parallaxZoomX.advance(config.reducedMotion, backdropEnter, Ease::OutCubic);
        moving |= parallaxZoomY.advance(config.reducedMotion, backdropEnter, Ease::OutCubic);
        ParallaxDrawParams parallaxParams;
        const bool pEnabled = wallpaperParallaxEnabled(config);
        parallaxParams.mode = pEnabled ? parallaxPolicyMode(config.parallax) : 0;
        parallaxParams.forceMask =
            parallaxParams.mode == 2 ? ((config.parallaxHorizontal ? 1 : 0) | (config.parallaxVertical ? 2 : 0)) : 0;
        parallaxParams.minZoomX = pEnabled ? max(1.f, parallaxZoomX.current) : 1.f;
        parallaxParams.minZoomY = pEnabled ? max(1.f, parallaxZoomY.current) : 1.f;
        parallaxParams.progressX = clamp(parallaxX.current, 0.f, 1.f);
        parallaxParams.progressY = clamp(parallaxY.current, 0.f, 1.f);
        const float w = float(surface.width()), h = float(surface.height());
        Slot &settled = slots[settledSlot];
        if (settled.texture.valid() && settledOpacity > 0.f) {
            place(*settledLayer, 0, 0, w, h);
            settledLayer->setLayer(settled.texture, modeIndex(config.mode), settledOpacity, false, 0.f, 0.f, 0.f,
                                   parallaxParams);
            settledLayer->setVisible(true);
        } else {
            settledLayer->setVisible(false);
        }
        Slot &incoming = slots[incomingSlot];
        if (revealing && incoming.texture.valid() && revealRadius > 0.f) {
            const float x0 = max(0.f, floor(originX - revealRadius - 1.f));
            const float y0 = max(0.f, floor(originY - revealRadius - 1.f));
            const float x1 = min(w, ceil(originX + revealRadius + 1.f));
            const float y1 = min(h, ceil(originY + revealRadius + 1.f));
            if (x1 > x0 && y1 > y0) {
                place(*revealLayer, x0, y0, x1 - x0, y1 - y0);
                revealLayer->setLayer(incoming.texture, modeIndex(config.mode), 1.f, true, revealRadius, originX,
                                      originY, parallaxParams);
                revealLayer->setVisible(true);
            } else {
                revealLayer->setVisible(false);
            }
        } else {
            revealLayer->setVisible(false);
        }
        WallpaperBackdropSnapshot snap{};
        snap.valid = true;
        snap.screenW = w;
        snap.screenH = h;
        snap.floorColor = floorCurrent;
        snap.mode = modeIndex(config.mode);
        if (settled.texture.valid() && settledOpacity > 0.f) {
            snap.settledTex = settled.texture.id;
            snap.settledTexW = float(settled.texture.sourceWidth > 0 ? settled.texture.sourceWidth : settled.texture.width);
            snap.settledTexH = float(settled.texture.sourceHeight > 0 ? settled.texture.sourceHeight : settled.texture.height);
            snap.settledOpacity = settledOpacity;
        }
        if (revealing && incoming.texture.valid() && revealRadius > 0.f) {
            snap.revealing = true;
            snap.incomingTex = incoming.texture.id;
            snap.incomingTexW = float(incoming.texture.sourceWidth > 0 ? incoming.texture.sourceWidth : incoming.texture.width);
            snap.incomingTexH = float(incoming.texture.sourceHeight > 0 ? incoming.texture.sourceHeight : incoming.texture.height);
            snap.revealRadius = revealRadius;
            snap.revealOriginX = originX;
            snap.revealOriginY = originY;
        }
        snap.parallaxMode = parallaxParams.mode;
        snap.parallaxForceMask = parallaxParams.forceMask;
        snap.parallaxMinZoomX = parallaxParams.minZoomX;
        snap.parallaxMinZoomY = parallaxParams.minZoomY;
        snap.parallaxProgressX = parallaxParams.progressX;
        snap.parallaxProgressY = parallaxParams.progressY;
        const bool snapChanged = !(snap == lastPublishedBackdrop);
        lastPublishedBackdrop = snap;
        if (snapChanged && surface.onBackdropUpdated)
            surface.onBackdropUpdated();
        surface.requestRedraw();
    }
};

WallpaperSurface::WallpaperSurface(WaylandConnection &connection, RenderContext &renderer, wl_output *targetOutput,
                                   string outputName, const WallpaperConfig &initial, bool takeover)
    : Surface(connection), output(targetOutput), name(std::move(outputName)) {
    impl = make_unique<Impl>(*this, renderer, initial, takeover);
    setRenderContext(&renderer);
    setSceneRoot(&impl->root);
    setHoldFirstFrameForPendingContent(false);
    if (takeover)
        holdFirstFrameUntil([this] { return impl->canMapStart(); });
    setPrepareFrameCallback([this](bool, bool) { impl->prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) { impl->configure(w, h); });
    setScaleChangedCallback([this](float) { impl->scaleChanged(); });
}

WallpaperSurface::~WallpaperSurface() {
    setSceneRoot(nullptr);
    impl.reset();
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}

bool WallpaperSurface::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "afloat-native-wallpaper");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *surface, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(surface, serial);
            static_cast<WallpaperSurface *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<WallpaperSurface *>(p)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                               ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(role, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void WallpaperSurface::setConfig(const WallpaperConfig &next) { impl->setConfig(next); }

void WallpaperSurface::setNextRevealOrigin(float x, float y) {
    impl->hasNextOrigin = true;
    impl->nextOriginX = x;
    impl->nextOriginY = y;
}

void WallpaperSurface::clearNextRevealOrigin() { impl->hasNextOrigin = false; }

void WallpaperSurface::setParallaxTarget(int colIndex, int colCount, int workspaceIndex, int workspaceCount,
                                         bool immediate) {
    impl->setParallaxTarget(colIndex, colCount, workspaceIndex, workspaceCount, immediate);
}

pair<int, int> WallpaperSurface::sourceSize() const {
    const auto &in = impl->slots[impl->incomingSlot];
    if (!impl->config.path.empty() && in.path == impl->config.path && in.texture.valid()) {
        return {in.texture.sourceWidth > 0 ? in.texture.sourceWidth : int(in.texture.width),
                in.texture.sourceHeight > 0 ? in.texture.sourceHeight : int(in.texture.height)};
    }
    const auto &cur = impl->slots[impl->settledSlot];
    if (!impl->config.path.empty() && cur.path == impl->config.path && cur.texture.valid()) {
        return {cur.texture.sourceWidth > 0 ? cur.texture.sourceWidth : int(cur.texture.width),
                cur.texture.sourceHeight > 0 ? cur.texture.sourceHeight : int(cur.texture.height)};
    }
    return {0, 0};
}

WallpaperBackdropSnapshot WallpaperSurface::backdropSnapshot() const {
    if (!impl || !impl->lastPublishedBackdrop.valid)
        return {};
    // Guard against any released texture handles between frames.
    WallpaperBackdropSnapshot snap = impl->lastPublishedBackdrop;
    const auto &settled = impl->slots[impl->settledSlot];
    if (!settled.texture.valid() || settled.texture.id != snap.settledTex) {
        snap.settledTex = {};
        snap.settledOpacity = 0.f;
    }
    const auto &incoming = impl->slots[impl->incomingSlot];
    if (!impl->revealing || !incoming.texture.valid() || incoming.texture.id != snap.incomingTex) {
        snap.revealing = false;
        snap.incomingTex = {};
        snap.revealRadius = 0.f;
    }
    return snap;
}

void WallpaperSurface::onFrameCallbackDone() {
    if (impl->takeoverOnStart)
        impl->takeoverOnStart = false;
    if (impl->moving)
        requestUpdate();
}

struct OverviewBackdropSurface::Impl {
    OverviewBackdropSurface &surface;
    RenderContext &renderer;
    AsyncTextureCache *cache = nullptr;
    OverviewBackdropConfig config;
    uint64_t blurCacheKey = 0;

    Node root;
    Box *floorBox = nullptr;
    OverviewBlurNode *wallpaperLayer = nullptr;
    Box *tintBox = nullptr;

    string sourcePath;
    ImageDecodeRequest request{};
    bool hasRequest = false;
    AsyncTextureCache::ReadySubscription sub;
    optional<ImageDecodeRequest> retiring;
    TextureHandle texture;
    int decodeTarget = 0;
    bool configured = false;

    Color floorCurrent, floorFrom, floorTo;
    long long floorStart = 0;
    bool floorAnimating = false;
    Tween blurTween, tintTween;
    bool moving = false;

    Impl(OverviewBackdropSurface &s, RenderContext &r, const OverviewBackdropConfig &initial)
        : surface(s), renderer(r), cache(r.asyncTextureCache()), config(initial),
          blurCacheKey(g_overviewBlurKey.fetch_add(1, memory_order_relaxed)) {
        floorCurrent = floorFrom = floorTo = floorFor(config);
        blurTween.jump(clamp(config.blur, 0.f, 1.f));
        tintTween.jump(clamp(config.tint, 0.f, 1.f));
        floorBox = box(root, floorCurrent, 0);
        wallpaperLayer = static_cast<OverviewBlurNode *>(root.addChild(make_unique<OverviewBlurNode>(blurCacheKey)));
        tintBox = box(root, rgba(floorCurrent.r, floorCurrent.g, floorCurrent.b, tintTween.current), 0);
        wallpaperLayer->setVisible(false);
        wallpaperLayer->setHitTestVisible(false);
        floorBox->setHitTestVisible(false);
        tintBox->setHitTestVisible(false);
    }

    ~Impl() {
        clearTexture();
        evictBlurCache();
    }

    void evictBlurCache() {
        auto &backend = renderer.backend();
        auto &blurCache = backend.extension<OverviewBlurCache>();
        if (backend.makeCurrentNoSurface())
            blurCache.evictNow(blurCacheKey);
        else
            blurCache.deferEvict(blurCacheKey);
    }

    ImageDecodeRequest makeRequest(const string &path) const {
        ImageDecodeRequest req;
        req.path = path;
        req.targetSize = decodeTarget;
        req.generation = cache ? cache->generation(path) : 0;
        return req;
    }

    void clearTexture() {
        sub.disconnect();
        if (hasRequest) {
            if (cache)
                cache->release(request);
            hasRequest = false;
        }
        if (retiring) {
            if (cache)
                cache->release(*retiring);
            retiring.reset();
        }
        sourcePath.clear();
        texture = {};
    }

    void syncSource() {
        if (!configured)
            return;
        if (config.solid || config.path.empty()) {
            clearTexture();
            if (config.solid)
                evictBlurCache();
            return;
        }
        if (!cache) {
            clearTexture();
            return;
        }
        const auto nextReq = makeRequest(config.path);
        if (hasRequest && request == nextReq && sourcePath == config.path)
            return;
        sub.disconnect();
        if (hasRequest) {
            if (texture.valid() && !retiring.has_value()) {
                retiring = request;
            } else {
                cache->release(request);
            }
            hasRequest = false;
        }
        if (retiring && !texture.valid()) {
            cache->release(*retiring);
            retiring.reset();
        }
        sourcePath = config.path;
        request = nextReq;
        hasRequest = true;
        const TextureHandle handle = cache->acquire(nextReq);
        if (handle.id != 0) {
            texture = handle;
            if (retiring) {
                cache->release(*retiring);
                retiring.reset();
            }
        } else if (cache->failed(nextReq)) {
            texture = {};
            if (retiring) {
                cache->release(*retiring);
                retiring.reset();
            }
        } else {
            sub = cache->subscribeReady(nextReq, [this, nextReq](TextureHandle ready) {
                if (!hasRequest || !(request == nextReq))
                    return;
                sub.disconnect();
                if (ready.id != 0) {
                    texture = ready;
                } else {
                    texture = {};
                    if (cache && !sourcePath.empty())
                        cache->invalidatePath(sourcePath);
                }
                if (retiring) {
                    if (cache)
                        cache->release(*retiring);
                    retiring.reset();
                }
                surface.requestUpdate();
            });
        }
    }

    void updateDecodeSize() {
        if (!configured)
            return;
        const int target = computeWallpaperDecodeTarget(surface.width(), surface.height(), surface.effectiveBufferScale());
        if (target <= 0 || target == decodeTarget)
            return;
        decodeTarget = target;
        syncSource();
    }

    void configure(uint32_t w, uint32_t h) {
        if (w == 0 || h == 0)
            return;
        root.setSize(float(w), float(h));
        place(*floorBox, 0, 0, float(w), float(h));
        place(*wallpaperLayer, 0, 0, float(w), float(h));
        place(*tintBox, 0, 0, float(w), float(h));
        configured = true;
        updateDecodeSize();
        syncSource();
        surface.requestUpdate();
    }

    void scaleChanged() {
        updateDecodeSize();
        surface.requestUpdate();
    }

    void animateFloor() {
        const Color target = floorFor(config);
        if (target == floorTo && !floorAnimating)
            return;
        floorFrom = floorCurrent;
        floorTo = target;
        floorStart = micros();
        floorAnimating = true;
    }

    void setConfig(const OverviewBackdropConfig &next) {
        if (next == config)
            return;
        const bool lightChanged = next.light != config.light;
        const bool sourceChanged = next.path != config.path || next.solid != config.solid;
        const Color previousFloor = floorFor(config);
        config = next;
        if (lightChanged || !(floorFor(config) == previousFloor))
            animateFloor();
        if (config.reducedMotion) {
            blurTween.jump(clamp(config.blur, 0.f, 1.f));
            tintTween.jump(clamp(config.tint, 0.f, 1.f));
        } else {
            blurTween.target(clamp(config.blur, 0.f, 1.f));
            tintTween.target(clamp(config.tint, 0.f, 1.f));
        }
        if (sourceChanged)
            syncSource();
        if (configured)
            surface.requestUpdate();
    }

    void prepare() {
        moving = false;
        if (surface.width() == 0 || surface.height() == 0)
            return;
        UiPhaseScope scope(UiPhase::Layout);
        if (floorAnimating) {
            const float t = config.reducedMotion ? 1.f : unit(elapsed(floorStart) / kFloorMs);
            floorCurrent = lerpColor(floorFrom, floorTo, t);
            if (t >= 1.f) {
                floorCurrent = floorTo;
                floorAnimating = false;
            }
            moving |= floorAnimating;
        }
        moving |= blurTween.advance(lazer::fast, config.reducedMotion, Ease::OutCubic);
        moving |= tintTween.advance(lazer::fast, config.reducedMotion, Ease::OutCubic);

        const float w = float(surface.width()), h = float(surface.height());
        place(*floorBox, 0, 0, w, h);
        floorBox->setFill(floorCurrent);

        if (!config.solid && texture.valid()) {
            place(*wallpaperLayer, 0, 0, w, h);
            wallpaperLayer->setContent(texture, modeIndex(config.mode), blurTween.current, floorCurrent);
            wallpaperLayer->setVisible(true);
        } else {
            wallpaperLayer->setVisible(false);
        }

        const float tint = clamp(tintTween.current, 0.f, 1.f);
        if (tint > 0.001f) {
            place(*tintBox, 0, 0, w, h);
            tintBox->setFill(rgba(floorCurrent.r, floorCurrent.g, floorCurrent.b, tint));
            tintBox->setVisible(true);
        } else {
            tintBox->setVisible(false);
        }
        surface.requestRedraw();
    }
};

OverviewBackdropSurface::OverviewBackdropSurface(WaylandConnection &connection, RenderContext &renderer,
                                                 wl_output *targetOutput, string outputName,
                                                 const OverviewBackdropConfig &initial)
    : Surface(connection), output(targetOutput), name(std::move(outputName)) {
    impl = make_unique<Impl>(*this, renderer, initial);
    setRenderContext(&renderer);
    setSceneRoot(&impl->root);
    setHoldFirstFrameForPendingContent(false);
    setPrepareFrameCallback([this](bool, bool) { impl->prepare(); });
    setConfigureCallback([this](uint32_t w, uint32_t h) { impl->configure(w, h); });
    setScaleChangedCallback([this](float) { impl->scaleChanged(); });
}

OverviewBackdropSurface::~OverviewBackdropSurface() {
    setSceneRoot(nullptr);
    impl.reset();
    if (m_surface)
        m_connection.unregisterSurface(m_surface);
    if (role)
        zwlr_layer_surface_v1_destroy(role);
}

bool OverviewBackdropSurface::initialize() {
    if (!createWlSurface())
        return false;
    role = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output,
                                                 ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "afloat-overview-backdrop");
    if (!role)
        return false;
    static const zwlr_layer_surface_v1_listener listener{
        [](void *p, zwlr_layer_surface_v1 *surface, uint32_t serial, uint32_t w, uint32_t h) {
            zwlr_layer_surface_v1_ack_configure(surface, serial);
            static_cast<OverviewBackdropSurface *>(p)->onConfigure(w, h);
        },
        [](void *p, zwlr_layer_surface_v1 *) { static_cast<OverviewBackdropSurface *>(p)->finished = true; }};
    zwlr_layer_surface_v1_add_listener(role, &listener, this);
    zwlr_layer_surface_v1_set_anchor(role, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                               ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                               ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(role, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(role, -1);
    setInputRegion({});
    setRunning(true);
    wl_surface_commit(m_surface);
    return true;
}

void OverviewBackdropSurface::setConfig(const OverviewBackdropConfig &next) { impl->setConfig(next); }

void OverviewBackdropSurface::onFrameCallbackDone() {
    if (impl->moving)
        requestUpdate();
}
