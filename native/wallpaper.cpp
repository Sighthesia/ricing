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
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string_view>

using namespace std;
using namespace lazer;

namespace {

constexpr long long kMaxDecodePixels = 8LL * 1024 * 1024;
constexpr float kBootRevealMs = 3000.f;
constexpr float kSwapMs = 480.f;
constexpr float kFloorMs = 100.f;

Color floorFor(const WallpaperConfig &config) { return config.light ? config.floorLight : config.floorDark; }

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
varying vec2 v_pixel;

void main() {
    vec2 local = v_pixel;
    vec2 uv = vec2(0.0);
    if (u_mode == 2) {
        uv = local / max(u_surface_size, vec2(1.0));
    } else if (u_mode == 3) {
        vec2 tile = max(u_texture_size, vec2(1.0));
        vec2 start = (u_surface_size - tile) * 0.5;
        uv = fract((local - start) / tile);
    } else if (u_mode == 4) {
        vec2 tile = max(u_texture_size, vec2(1.0));
        vec2 start = (u_surface_size - tile) * 0.5;
        vec2 q = local - start;
        if (q.x < 0.0 || q.y < 0.0 || q.x > tile.x || q.y > tile.y) {
            discard;
        }
        uv = q / tile;
    } else {
        vec2 rectSize = max(u_surface_size, vec2(1.0));
        float rectAspect = rectSize.x / rectSize.y;
        float texAspect = u_texture_size.x / max(u_texture_size.y, 1.0);
        vec2 scale = vec2(1.0);
        if (u_mode == 0) {
            if (texAspect > rectAspect) {
                scale.x = rectAspect / texAspect;
            } else {
                scale.y = texAspect / rectAspect;
            }
        } else {
            if (texAspect > rectAspect) {
                scale.y = texAspect / rectAspect;
            } else {
                scale.x = rectAspect / texAspect;
            }
        }
        vec2 offset = (vec2(1.0) - scale) * 0.5;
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

// One pre-multiplied-alpha GL program shared by both wallpaper slots and the
// reveal disc. Fit math follows Noctalia's ImageProgram so crop/fit/stretch
// match an Image control pixel for pixel; tile/center use the source image's
// logical size (sourceWidth/sourceHeight) like Qt's Tile/Pad, independent of
// the decoded buffer size or fractional scale.
class WallpaperProgram final : public RenderExtension {
  public:
    void ensureInitialized();
    void destroy() override;
    void abandon() noexcept override;
    void draw(const CustomDrawContext &context, TextureId texture, float textureWidth, float textureHeight, int mode,
              float opacity, bool reveal, float radius, float originX, float originY) const;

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
        if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_texture < 0 ||
            m_textureSize < 0 || m_mode < 0 || m_opacity < 0 || m_reveal < 0 || m_radius < 0 ||
            m_origin < 0)
            throw runtime_error("missing wallpaper shader location");
    } catch (const exception &error) {
        fprintf(stderr, "mono_us=%lld event=wallpaper_shader_failed reason=%s\n", micros(), error.what());
        m_program.destroy();
        m_failed = true;
        m_position = m_surfaceSize = m_quadSize = m_transform = m_texture = m_textureSize = -1;
        m_mode = m_opacity = m_reveal = m_radius = m_origin = -1;
    }
}

void WallpaperProgram::destroy() {
    m_program.destroy();
    m_position = m_surfaceSize = m_quadSize = m_transform = m_texture = m_textureSize = -1;
    m_mode = m_opacity = m_reveal = m_radius = m_origin = -1;
}

void WallpaperProgram::abandon() noexcept { m_program.abandon(); }

void WallpaperProgram::draw(const CustomDrawContext &context, TextureId texture, float textureWidth,
                            float textureHeight, int mode, float opacity, bool reveal, float radius, float originX,
                            float originY) const {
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
                  float ox, float oy) {
        texture = handle;
        mode = layerMode;
        nodeOpacity = layerOpacity;
        reveal = layerReveal;
        radius = layerRadius;
        originX = ox;
        originY = oy;
    }
    void draw(RenderBackend &backend, const CustomDrawContext &context) const override {
        if (!texture.valid() || nodeOpacity <= 0.f)
            return;
        auto &program = backend.extension<WallpaperProgram>();
        program.ensureInitialized();
        const float logicalWidth = float(texture.sourceWidth > 0 ? texture.sourceWidth : texture.width);
        const float logicalHeight = float(texture.sourceHeight > 0 ? texture.sourceHeight : texture.height);
        program.draw(context, texture.id, logicalWidth, logicalHeight, mode, nodeOpacity, reveal, radius, originX,
                     originY);
    }

  private:
    TextureHandle texture;
    int mode = 0;
    float nodeOpacity = 1.f;
    bool reveal = false;
    float radius = 0.f, originX = 0.f, originY = 0.f;
};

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
    long long revealStart = 0;

    bool hiding = false;
    float settledOpacity = 1.f, hideFrom = 1.f;
    long long hideStart = 0;

    Color floorCurrent, floorFrom, floorTo;
    long long floorStart = 0;
    bool floorAnimating = false;
    bool moving = false;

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
        const uint32_t sw = surface.width(), sh = surface.height();
        if (sw == 0 || sh == 0)
            return;
        const float ratio = max(1.f, surface.effectiveBufferScale());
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
        const int target = static_cast<int>(max(w, h));
        if (target == decodeTarget)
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

    void setConfig(const WallpaperConfig &next) {
        if (next == config)
            return;
        const bool pathChanged = next.path != config.path;
        const bool lightChanged = next.light != config.light;
        const Color previousFloor = floorFor(config);
        config = next;
        if (lightChanged || !(floorFor(config) == previousFloor))
            animateFloor();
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
        originX = static_cast<float>(surface.width()) * 0.5f;
        originY = static_cast<float>(surface.height()) * 0.5f;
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
        const float w = float(surface.width()), h = float(surface.height());
        Slot &settled = slots[settledSlot];
        if (settled.texture.valid() && settledOpacity > 0.f) {
            place(*settledLayer, 0, 0, w, h);
            settledLayer->setLayer(settled.texture, modeIndex(config.mode), settledOpacity, false, 0.f, 0.f, 0.f);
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
                                      originY);
                revealLayer->setVisible(true);
            } else {
                revealLayer->setVisible(false);
            }
        } else {
            revealLayer->setVisible(false);
        }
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

void WallpaperSurface::onFrameCallbackDone() {
    if (impl->takeoverOnStart)
        impl->takeoverOnStart = false;
    if (impl->moving)
        requestUpdate();
}
