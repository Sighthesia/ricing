#include "screen_corners.h"
#include "style.h"
#include "render/backend/render_backend.h"
#include "render/backend/render_extension.h"
#include "render/core/shader_program.h"
#include "render/scene/node.h"

#include <GLES2/gl2.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <stdexcept>

using namespace std;
using namespace lazer;

namespace {

constexpr char kQuadVertexShader[] = R"(
precision highp float;
attribute vec2 a_position;
uniform vec2 u_surface_size;
uniform vec2 u_quad_size;
uniform mat3 u_transform;
varying vec2 v_local;

void main() {
    vec2 local = a_position * u_quad_size;
    vec3 pixel = u_transform * vec3(local, 1.0);
    v_local = local;
    vec2 normalized = pixel.xy / u_surface_size;
    gl_Position = vec4(normalized.x * 2.0 - 1.0, 1.0 - normalized.y * 2.0, 0.0, 1.0);
}
)";

constexpr char kCornerWedgeFragmentShader[] = R"(
precision highp float;
uniform vec2 u_quad_size;
uniform float u_radius;
uniform vec2 u_corner; // x: 0=left 1=right, y: 0=top 1=bottom
uniform vec4 u_color;
uniform float u_pixel_width;
uniform float u_opacity;
varying vec2 v_local;

void main() {
    float r = u_radius;
    if (r <= 0.0) {
        discard;
    }
    float cx = u_corner.x < 0.5 ? v_local.x : (u_quad_size.x - v_local.x);
    float cy = u_corner.y < 0.5 ? v_local.y : (u_quad_size.y - v_local.y);
    if (cx >= r || cy >= r) {
        discard;
    }
    float dist = length(vec2(cx - r, cy - r));
    float sdf = r - dist;
    float cov = clamp(0.5 - sdf / max(u_pixel_width, 0.001), 0.0, 1.0);
    if (cov <= 0.001) {
        discard;
    }
    float a = u_color.a * cov * u_opacity;
    gl_FragColor = vec4(u_color.rgb * a, a);
}
)";

// Unified bar body + left/right concave shoulder SDF with optional desktop
// wallpaper passthrough for the shoulder zones.
// Normalized coordinates place the bar body in [0, W] x [0, H] with concave
// quarter-circle shoulders hanging into y > H at both ends.
constexpr char kBarFillFragmentShader[] = R"(
precision highp float;
uniform vec2 u_quad_size;
uniform float u_bar_height;
uniform vec3 u_shoulders; // x=rLeft, y=rRight, z=bottom (0=top bar, 1=bottom bar)
uniform vec4 u_color;
uniform float u_pixel_width;
uniform float u_opacity;
uniform int u_passthrough;
uniform vec2 u_screen_origin;
uniform vec2 u_backdrop_size;
uniform vec4 u_backdrop_floor;
uniform int u_wp_mode;
uniform vec4 u_parallax_params;
uniform vec2 u_parallax_progress;
uniform int u_has_settled;
uniform sampler2D u_settled_tex;
uniform vec2 u_settled_size;
uniform float u_settled_opacity;
uniform int u_has_incoming;
uniform sampler2D u_incoming_tex;
uniform vec2 u_incoming_size;
uniform vec3 u_reveal; // xy=origin, z=radius
varying vec2 v_local;

float barFreeEdgeSdf(vec2 p, float W, float H, float rL, float rR) {
    float maxR = max(rL, rR);
    if (maxR <= 0.001) {
        return p.y - H;
    }
    if (rL > 0.001 && p.x <= rL && p.y <= H + rL) {
        return rL - length(p - vec2(rL, H + rL));
    }
    if (rR > 0.001 && p.x >= W - rR && p.y <= H + rR) {
        return rR - length(p - vec2(W - rR, H + rR));
    }
    if (p.y <= H) {
        return p.y - H;
    }
    float d = length(p - vec2(clamp(p.x, rL, W - rR), H));
    if (rL > 0.001) {
        d = min(d, length(p - vec2(0.0, H + rL)));
    }
    if (rR > 0.001) {
        d = min(d, length(p - vec2(W, H + rR)));
    }
    return d;
}

// Mirrors WallpaperProgram UV calculation in native/wallpaper.cpp pixel-for-pixel.
bool sampleWallpaperUv(vec2 local, vec2 rectSize, vec2 texSize, int mode,
                       vec4 pParams, vec2 pProg, out vec2 uv) {
    int pMode = int(pParams.x + 0.5);
    int pForceMask = int(pParams.y + 0.5);
    bool forceX = (pMode == 2) && (pForceMask == 1 || pForceMask == 3);
    bool forceY = (pMode == 2) && (pForceMask == 2 || pForceMask == 3);
    float minZoomX = max(1.0, pParams.z);
    float minZoomY = max(1.0, pParams.w);
    vec2 prog = clamp(pProg, vec2(0.0), vec2(1.0));
    uv = vec2(0.0);
    if (mode == 2) {
        // stretch
        bool activeX = (pMode == 1 || forceX) && minZoomX > 1.001;
        bool activeY = forceY && minZoomY > 1.001;
        vec2 scale = vec2(activeX ? 1.0 / minZoomX : 1.0, activeY ? 1.0 / minZoomY : 1.0);
        vec2 slack = max(vec2(0.0), vec2(1.0) - scale);
        vec2 p = vec2(activeX ? prog.x : 0.5, activeY ? prog.y : 0.5);
        uv = p * slack + (local / rectSize) * scale;
        return true;
    } else if (mode == 3) {
        // tile
        vec2 tile = max(texSize, vec2(1.0));
        vec2 start = (rectSize - tile) * 0.5;
        float panX = max(minZoomX - 1.0, 0.15);
        float panY = max(minZoomY - 1.0, 0.15);
        vec2 shift = vec2((pMode == 1 || forceX) ? prog.x * panX * rectSize.x : 0.0,
                          forceY ? prog.y * panY * rectSize.y : 0.0);
        uv = fract((local + shift - start) / tile);
        return true;
    } else if (mode == 4) {
        // center
        vec2 tile = max(texSize, vec2(1.0));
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
            return false;
        }
        uv = q / tile;
        return true;
    } else if (mode == 1) {
        // fit
        float rectAspect = rectSize.x / rectSize.y;
        float texAspect = texSize.x / max(texSize.y, 1.0);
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
        return uv.x >= 0.0 && uv.y >= 0.0 && uv.x <= 1.0 && uv.y <= 1.0;
    } else {
        // crop
        float rectAspect = rectSize.x / rectSize.y;
        float texAspect = texSize.x / max(texSize.y, 1.0);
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
        uv = p * slack + (local / rectSize) * scale;
        return uv.x >= 0.0 && uv.y >= 0.0 && uv.x <= 1.0 && uv.y <= 1.0;
    }
}

void main() {
    float W = u_quad_size.x;
    float H = u_bar_height;
    float pw = max(u_pixel_width, 0.001);
    float rL = clamp(u_shoulders.x, 0.0, min(H, W * 0.5));
    float rR = clamp(u_shoulders.y, 0.0, min(H, W * 0.5));
    vec2 p = u_shoulders.z < 0.5 ? v_local : vec2(v_local.x, u_quad_size.y - v_local.y);
    if (p.y < 0.0 || p.y > H + max(rL, rR) + pw) {
        discard;
    }
    float d = barFreeEdgeSdf(p, W, H, rL, rR);
    float cov = clamp(0.5 - d / pw, 0.0, 1.0);
    if (cov <= 0.001) {
        discard;
    }
    if (u_passthrough == 1 && p.y > H && u_color.a < 0.999) {
        vec2 screenPos = u_screen_origin + v_local;
        vec2 rectSize = max(u_backdrop_size, vec2(1.0));
        vec3 desktopRgb = u_backdrop_floor.rgb;
        if (u_has_settled == 1) {
            vec2 uv;
            if (sampleWallpaperUv(screenPos, rectSize, u_settled_size, u_wp_mode,
                                  u_parallax_params, u_parallax_progress, uv)) {
                vec4 tex = texture2D(u_settled_tex, uv);
                float sa = clamp(tex.a * u_settled_opacity, 0.0, 1.0);
                desktopRgb = tex.rgb * sa + desktopRgb * (1.0 - sa);
            }
        }
        if (u_has_incoming == 1) {
            float dist = distance(screenPos, u_reveal.xy);
            float rCov = clamp(u_reveal.z - dist + 0.5, 0.0, 1.0);
            if (rCov > 0.0) {
                vec2 uv;
                if (sampleWallpaperUv(screenPos, rectSize, u_incoming_size, u_wp_mode,
                                      u_parallax_params, u_parallax_progress, uv)) {
                    vec4 tex = texture2D(u_incoming_tex, uv);
                    float ia = clamp(tex.a * rCov, 0.0, 1.0);
                    desktopRgb = tex.rgb * ia + desktopRgb * (1.0 - ia);
                }
            }
        }
        vec3 blended = u_color.rgb * u_color.a + desktopRgb * (1.0 - u_color.a);
        float outA = cov * u_opacity;
        gl_FragColor = vec4(blended * outA, outA);
        return;
    }
    float a = u_color.a * cov * u_opacity;
    gl_FragColor = vec4(u_color.rgb * a, a);
}
)";

constexpr array<GLfloat, 12> kUnitQuadVertices = {0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
                                                  0.f, 1.f, 1.f, 0.f, 1.f, 1.f};

class CornerWedgeProgram final : public RenderExtension {
  public:
    void ensureInitialized() {
        if (m_program.isValid() || m_failed)
            return;
        try {
            m_program.create(kQuadVertexShader, kCornerWedgeFragmentShader);
            m_position = glGetAttribLocation(m_program.id(), "a_position");
            m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
            m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
            m_transform = glGetUniformLocation(m_program.id(), "u_transform");
            m_radius = glGetUniformLocation(m_program.id(), "u_radius");
            m_corner = glGetUniformLocation(m_program.id(), "u_corner");
            m_color = glGetUniformLocation(m_program.id(), "u_color");
            m_pixelWidth = glGetUniformLocation(m_program.id(), "u_pixel_width");
            m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
            if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_radius < 0 ||
                m_corner < 0 || m_color < 0 || m_pixelWidth < 0 || m_opacity < 0)
                throw runtime_error("missing corner wedge shader location");
        } catch (const exception &error) {
            fprintf(stderr, "mono_us=%lld event=corner_wedge_shader_failed reason=%s\n", micros(), error.what());
            m_program.destroy();
            m_failed = true;
            destroy();
        }
    }

    void destroy() override {
        m_program.destroy();
        m_position = m_surfaceSize = m_quadSize = m_transform = -1;
        m_radius = m_corner = m_color = m_pixelWidth = m_opacity = -1;
    }

    void abandon() noexcept override { m_program.abandon(); }

    void draw(const CustomDrawContext &context, float radius, bool left, bool top, Color color) const {
        if (!m_program.isValid() || radius <= 0.f || context.width <= 0.f || context.height <= 0.f ||
            context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f || color.a <= 0.f)
            return;
        const float pixelWidth = 1.f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);
        glUseProgram(m_program.id());
        glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
        glUniform2f(m_quadSize, context.width, context.height);
        glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
        glUniform1f(m_radius, radius);
        glUniform2f(m_corner, left ? 0.f : 1.f, top ? 0.f : 1.f);
        glUniform4f(m_color, color.r, color.g, color.b, color.a);
        glUniform1f(m_pixelWidth, pixelWidth);
        glUniform1f(m_opacity, context.opacity);

        const auto attr = static_cast<GLuint>(m_position);
        glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, kUnitQuadVertices.data());
        glEnableVertexAttribArray(attr);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(attr);
    }

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_radius = -1;
    GLint m_corner = -1;
    GLint m_color = -1;
    GLint m_pixelWidth = -1;
    GLint m_opacity = -1;
};

class BarFillProgram final : public RenderExtension {
  public:
    void ensureInitialized() {
        if (m_program.isValid() || m_failed)
            return;
        try {
            m_program.create(kQuadVertexShader, kBarFillFragmentShader);
            m_position = glGetAttribLocation(m_program.id(), "a_position");
            m_surfaceSize = glGetUniformLocation(m_program.id(), "u_surface_size");
            m_quadSize = glGetUniformLocation(m_program.id(), "u_quad_size");
            m_transform = glGetUniformLocation(m_program.id(), "u_transform");
            m_barHeight = glGetUniformLocation(m_program.id(), "u_bar_height");
            m_shoulders = glGetUniformLocation(m_program.id(), "u_shoulders");
            m_color = glGetUniformLocation(m_program.id(), "u_color");
            m_pixelWidth = glGetUniformLocation(m_program.id(), "u_pixel_width");
            m_opacity = glGetUniformLocation(m_program.id(), "u_opacity");
            m_passthrough = glGetUniformLocation(m_program.id(), "u_passthrough");
            m_screenOrigin = glGetUniformLocation(m_program.id(), "u_screen_origin");
            m_backdropSize = glGetUniformLocation(m_program.id(), "u_backdrop_size");
            m_backdropFloor = glGetUniformLocation(m_program.id(), "u_backdrop_floor");
            m_wpMode = glGetUniformLocation(m_program.id(), "u_wp_mode");
            m_parallaxParams = glGetUniformLocation(m_program.id(), "u_parallax_params");
            m_parallaxProgress = glGetUniformLocation(m_program.id(), "u_parallax_progress");
            m_hasSettled = glGetUniformLocation(m_program.id(), "u_has_settled");
            m_settledTex = glGetUniformLocation(m_program.id(), "u_settled_tex");
            m_settledSize = glGetUniformLocation(m_program.id(), "u_settled_size");
            m_settledOpacity = glGetUniformLocation(m_program.id(), "u_settled_opacity");
            m_hasIncoming = glGetUniformLocation(m_program.id(), "u_has_incoming");
            m_incomingTex = glGetUniformLocation(m_program.id(), "u_incoming_tex");
            m_incomingSize = glGetUniformLocation(m_program.id(), "u_incoming_size");
            m_reveal = glGetUniformLocation(m_program.id(), "u_reveal");
            if (m_position < 0 || m_surfaceSize < 0 || m_quadSize < 0 || m_transform < 0 || m_barHeight < 0 ||
                m_shoulders < 0 || m_color < 0 || m_pixelWidth < 0 || m_opacity < 0 || m_passthrough < 0 ||
                m_screenOrigin < 0 || m_backdropSize < 0 || m_backdropFloor < 0 || m_wpMode < 0 ||
                m_parallaxParams < 0 || m_parallaxProgress < 0 || m_hasSettled < 0 || m_settledTex < 0 ||
                m_settledSize < 0 || m_settledOpacity < 0 || m_hasIncoming < 0 || m_incomingTex < 0 ||
                m_incomingSize < 0 || m_reveal < 0)
                throw runtime_error("missing bar fill shader location");
        } catch (const exception &error) {
            fprintf(stderr, "mono_us=%lld event=bar_fill_shader_failed reason=%s\n", micros(), error.what());
            m_program.destroy();
            m_failed = true;
            destroy();
        }
    }

    void destroy() override {
        m_program.destroy();
        m_position = m_surfaceSize = m_quadSize = m_transform = -1;
        m_barHeight = m_shoulders = m_color = m_pixelWidth = m_opacity = -1;
        m_passthrough = m_screenOrigin = m_backdropSize = m_backdropFloor = m_wpMode = -1;
        m_parallaxParams = m_parallaxProgress = -1;
        m_hasSettled = m_settledTex = m_settledSize = m_settledOpacity = -1;
        m_hasIncoming = m_incomingTex = m_incomingSize = m_reveal = -1;
    }

    void abandon() noexcept override { m_program.abandon(); }

    void draw(const CustomDrawContext &context, float barHeight, float leftR, float rightR, bool bottom, Color color,
              bool passthrough, float screenOriginX, float screenOriginY,
              const WallpaperBackdropSnapshot &backdrop) const {
        if (!m_program.isValid() || barHeight <= 0.f || context.width <= 0.f || context.height <= 0.f ||
            context.surfaceWidth <= 0.f || context.surfaceHeight <= 0.f || context.opacity <= 0.f || color.a <= 0.f)
            return;
        const float pixelWidth = 1.f / max(min(context.pixelScaleX, context.pixelScaleY), 0.01f);
        const bool usePassthrough = passthrough && backdrop.valid && (leftR > 0.001f || rightR > 0.001f) &&
                                    color.a < 0.999f;
        const bool hasSettled = usePassthrough && backdrop.settledTex.valid() && backdrop.settledOpacity > 0.f;
        const bool hasIncoming =
            usePassthrough && backdrop.revealing && backdrop.incomingTex.valid() && backdrop.revealRadius > 0.f;

        glUseProgram(m_program.id());
        glUniform2f(m_surfaceSize, context.surfaceWidth, context.surfaceHeight);
        glUniform2f(m_quadSize, context.width, context.height);
        glUniformMatrix3fv(m_transform, 1, GL_FALSE, context.transform.m.data());
        glUniform1f(m_barHeight, barHeight);
        glUniform3f(m_shoulders, max(0.f, leftR), max(0.f, rightR), bottom ? 1.f : 0.f);
        glUniform4f(m_color, color.r, color.g, color.b, color.a);
        glUniform1f(m_pixelWidth, pixelWidth);
        glUniform1f(m_opacity, context.opacity);
        glUniform1i(m_passthrough, usePassthrough ? 1 : 0);
        glUniform2f(m_screenOrigin, screenOriginX, screenOriginY);
        glUniform2f(m_backdropSize, max(backdrop.screenW, 1.f), max(backdrop.screenH, 1.f));
        glUniform4f(m_backdropFloor, backdrop.floorColor.r, backdrop.floorColor.g, backdrop.floorColor.b,
                    backdrop.floorColor.a);
        glUniform1i(m_wpMode, backdrop.mode);
        glUniform4f(m_parallaxParams, float(backdrop.parallaxMode), float(backdrop.parallaxForceMask),
                    max(1.f, backdrop.parallaxMinZoomX), max(1.f, backdrop.parallaxMinZoomY));
        glUniform2f(m_parallaxProgress, clamp(backdrop.parallaxProgressX, 0.f, 1.f),
                    clamp(backdrop.parallaxProgressY, 0.f, 1.f));
        glUniform1i(m_hasSettled, hasSettled ? 1 : 0);
        glUniform1i(m_settledTex, 0);
        glUniform2f(m_settledSize, max(backdrop.settledTexW, 1.f), max(backdrop.settledTexH, 1.f));
        glUniform1f(m_settledOpacity, clamp(backdrop.settledOpacity, 0.f, 1.f));
        glUniform1i(m_hasIncoming, hasIncoming ? 1 : 0);
        glUniform1i(m_incomingTex, 1);
        glUniform2f(m_incomingSize, max(backdrop.incomingTexW, 1.f), max(backdrop.incomingTexH, 1.f));
        glUniform3f(m_reveal, backdrop.revealOriginX, backdrop.revealOriginY, max(0.f, backdrop.revealRadius));

        if (hasSettled) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(backdrop.settledTex.value()));
        }
        if (hasIncoming) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(backdrop.incomingTex.value()));
        }

        const auto attr = static_cast<GLuint>(m_position);
        glVertexAttribPointer(attr, 2, GL_FLOAT, GL_FALSE, 0, kUnitQuadVertices.data());
        glEnableVertexAttribArray(attr);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDisableVertexAttribArray(attr);
        if (hasIncoming)
            glActiveTexture(GL_TEXTURE0);
    }

  private:
    ShaderProgram m_program;
    bool m_failed = false;
    GLint m_position = -1;
    GLint m_surfaceSize = -1;
    GLint m_quadSize = -1;
    GLint m_transform = -1;
    GLint m_barHeight = -1;
    GLint m_shoulders = -1;
    GLint m_color = -1;
    GLint m_pixelWidth = -1;
    GLint m_opacity = -1;
    GLint m_passthrough = -1;
    GLint m_screenOrigin = -1;
    GLint m_backdropSize = -1;
    GLint m_backdropFloor = -1;
    GLint m_wpMode = -1;
    GLint m_parallaxParams = -1;
    GLint m_parallaxProgress = -1;
    GLint m_hasSettled = -1;
    GLint m_settledTex = -1;
    GLint m_settledSize = -1;
    GLint m_settledOpacity = -1;
    GLint m_hasIncoming = -1;
    GLint m_incomingTex = -1;
    GLint m_incomingSize = -1;
    GLint m_reveal = -1;
};

constexpr int kCornerBoxMax = 64;

const char *cornerTag(uint8_t bit) {
    switch (bit) {
    case ScreenCorners::kTopLeft:
        return "tl";
    case ScreenCorners::kTopRight:
        return "tr";
    case ScreenCorners::kBottomRight:
        return "br";
    case ScreenCorners::kBottomLeft:
        return "bl";
    default:
        return "unknown";
    }
}

uint32_t anchorForCorner(uint8_t bit) {
    switch (bit) {
    case ScreenCorners::kTopLeft:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
    case ScreenCorners::kTopRight:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    case ScreenCorners::kBottomRight:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
    case ScreenCorners::kBottomLeft:
    default:
        return ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
    }
}

bool cornerIsLeft(uint8_t bit) {
    return bit == ScreenCorners::kTopLeft || bit == ScreenCorners::kBottomLeft;
}

bool cornerIsTop(uint8_t bit) {
    return bit == ScreenCorners::kTopLeft || bit == ScreenCorners::kTopRight;
}

} // namespace

void CornerWedgeNode::setParams(float radius, bool left, bool top, Color color) {
    const float nextR = max(0.f, radius);
    if (radius_ == nextR && left_ == left && top_ == top && color_ == color)
        return;
    radius_ = nextR;
    left_ = left;
    top_ = top;
    color_ = color;
    setVisible(radius_ > 0.f && color_.a > 0.f);
    markPaintDirty();
}

void CornerWedgeNode::draw(RenderBackend &backend, const CustomDrawContext &context) const {
    if (radius_ <= 0.f || color_.a <= 0.f)
        return;
    auto &program = backend.extension<CornerWedgeProgram>();
    program.ensureInitialized();
    program.draw(context, radius_, left_, top_, color_);
}

void BarFillNode::setParams(float barHeight, float leftRadius, float rightRadius, bool bottom, Color color) {
    const float nextH = max(0.f, barHeight);
    const float nextL = max(0.f, leftRadius);
    const float nextR = max(0.f, rightRadius);
    if (barHeight_ == nextH && fabsf(leftRadius_ - nextL) < 0.001f && fabsf(rightRadius_ - nextR) < 0.001f &&
        bottom_ == bottom && color_ == color)
        return;
    barHeight_ = nextH;
    leftRadius_ = nextL;
    rightRadius_ = nextR;
    bottom_ = bottom;
    color_ = color;
    markPaintDirty();
}

void BarFillNode::setBackdropProvider(function<WallpaperBackdropSnapshot()> provider) {
    backdropProvider_ = std::move(provider);
}

void BarFillNode::setPassthrough(bool enabled, float screenOriginX, float screenOriginY,
                                 const WallpaperBackdropSnapshot &snapshot) {
    const bool nextEnabled = enabled && snapshot.valid;
    const bool changed = nextEnabled != passthrough_ ||
                         (nextEnabled && (fabsf(screenOriginX_ - screenOriginX) > 0.01f ||
                                          fabsf(screenOriginY_ - screenOriginY) > 0.01f || !(backdrop_ == snapshot)));
    if (!changed)
        return;
    passthrough_ = nextEnabled;
    screenOriginX_ = screenOriginX;
    screenOriginY_ = screenOriginY;
    backdrop_ = snapshot;
    markPaintDirty();
}

void BarFillNode::draw(RenderBackend &backend, const CustomDrawContext &context) const {
    if (barHeight_ <= 0.f || color_.a <= 0.f)
        return;
    auto &program = backend.extension<BarFillProgram>();
    program.ensureInitialized();
    WallpaperBackdropSnapshot live{};
    bool usePassthrough = false;
    if (passthrough_) {
        live = backdropProvider_ ? backdropProvider_() : backdrop_;
        usePassthrough = live.valid;
    }
    program.draw(context, barHeight_, leftRadius_, rightRadius_, bottom_, color_, usePassthrough, screenOriginX_,
                 screenOriginY_, live);
}

class ScreenCorners::CornerSurface final : public Surface {
  public:
    CornerSurface(WaylandConnection &wayland, RenderContext &renderer, wl_output *output, string outputName,
                  uint8_t cornerBit, int radius)
        : Surface(wayland), output_(output), outputName_(std::move(outputName)), cornerBit_(cornerBit),
          radius_(max(0, radius)) {
        setRenderContext(&renderer);
        root_.setClipChildren(false);
        root_.setHitTestVisible(false);
        auto w = make_unique<CornerWedgeNode>();
        w->setHitTestVisible(false);
        wedge_ = w.get();
        root_.addChild(std::move(w));
        setSceneRoot(&root_);
        setHoldFirstFrameForPendingContent(false);
        setPrepareFrameCallback([this](bool, bool) { syncScene(); });
        setConfigureCallback([this](uint32_t w, uint32_t h) {
            root_.setSize(float(w), float(h));
            if (wedge_)
                place(*wedge_, 0.f, 0.f, float(w), float(h));
            setInputRegion({});
            syncScene();
            requestUpdate();
        });
        setScaleChangedCallback([this](float) {
            syncScene();
            requestUpdate();
        });
    }

    ~CornerSurface() override {
        setSceneRoot(nullptr);
        if (m_surface)
            m_connection.unregisterSurface(m_surface);
        if (role_)
            zwlr_layer_surface_v1_destroy(role_);
    }

    bool initialize() override {
        if (!createWlSurface())
            return false;
        role_ = zwlr_layer_shell_v1_get_layer_surface(m_connection.extension<LayerShell>().shell, m_surface, output_,
                                                      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
                                                      "afloat-native-screen-corners");
        if (!role_)
            return false;
        static const zwlr_layer_surface_v1_listener listener{
            [](void *data, zwlr_layer_surface_v1 *role, uint32_t serial, uint32_t w, uint32_t h) {
                zwlr_layer_surface_v1_ack_configure(role, serial);
                static_cast<CornerSurface *>(data)->onConfigure(w, h);
            },
            [](void *data, zwlr_layer_surface_v1 *) { static_cast<CornerSurface *>(data)->finished_ = true; }};
        zwlr_layer_surface_v1_add_listener(role_, &listener, this);
        const int box = boxExtent();
        zwlr_layer_surface_v1_set_size(role_, uint32_t(box), uint32_t(box));
        zwlr_layer_surface_v1_set_anchor(role_, anchorForCorner(cornerBit_));
        zwlr_layer_surface_v1_set_exclusive_zone(role_, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(role_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
        zwlr_layer_surface_v1_set_margin(role_, 0, 0, 0, 0);
        setInputRegion({});
        setRunning(true);
        wl_surface_commit(m_surface);
        return true;
    }

    void setRadius(int nextRadius) {
        const int clamped = max(0, nextRadius);
        if (radius_ == clamped)
            return;
        radius_ = clamped;
        const int desiredBox = boxExtent();
        if (role_ && m_surface && (int(width()) < desiredBox || int(height()) < desiredBox)) {
            zwlr_layer_surface_v1_set_size(role_, uint32_t(desiredBox), uint32_t(desiredBox));
            wl_surface_commit(m_surface);
        }
        syncScene();
        requestUpdate();
    }

    void setOutputName(string next) {
        if (!next.empty())
            outputName_ = std::move(next);
    }

    wl_output *targetOutput() const { return output_; }
    const string &outputName() const { return outputName_; }
    uint8_t cornerBit() const { return cornerBit_; }
    bool finished() const { return finished_; }

  private:
    pair<int, int> outputExtent() const {
        if (output_) {
            if (const auto *out = m_connection.findOutputByWl(output_)) {
                const int w = out->logicalWidth > 0 ? out->logicalWidth : int(round(out->effectiveLogicalWidth()));
                const int h = out->logicalHeight > 0 ? out->logicalHeight : int(round(out->effectiveLogicalHeight()));
                if (w > 0 && h > 0)
                    return {w, h};
            }
        }
        return {1920, 1080};
    }

    int boxExtent() const {
        const auto [sw, sh] = outputExtent();
        const int halfMin = max(1, min(sw, sh) / 2);
        return clamp(max(kCornerBoxMax, radius_), 1, halfMin);
    }

    void syncScene() {
        if (!wedge_)
            return;
        const auto [sw, sh] = outputExtent();
        float limit = float(min(sw, sh)) * 0.5f;
        if (width() > 0 && height() > 0)
            limit = min(limit, float(min(width(), height())));
        const float effR = clamp(float(radius_), 0.f, limit);
        wedge_->setParams(effR, cornerIsLeft(cornerBit_), cornerIsTop(cornerBit_), hex("#000000"));
        requestRedraw();
    }

    zwlr_layer_surface_v1 *role_ = nullptr;
    wl_output *output_ = nullptr;
    string outputName_;
    uint8_t cornerBit_ = 0;
    int radius_ = 16;
    bool finished_ = false;
    Node root_;
    CornerWedgeNode *wedge_ = nullptr;
};

uint8_t ScreenCorners::ownCornerMask(const ScreenCornersConfig &cfg) {
    if (cfg.radius <= 0)
        return 0;
    if (!cfg.barActive || cfg.barFloating)
        return kAllCorners;
    return cfg.barBottom ? (kTopLeft | kTopRight) : (kBottomLeft | kBottomRight);
}

ScreenCorners::ScreenCorners(WaylandConnection &wayland, RenderContext &renderer)
    : wayland_(wayland), renderer_(renderer) {}

ScreenCorners::~ScreenCorners() { clear(); }

void ScreenCorners::setConfig(const ScreenCornersConfig &next) {
    if (config_ == next)
        return;
    config_ = next;
    syncOutputs();
}

void ScreenCorners::syncOutputs() {
    const uint8_t desiredMask = ownCornerMask(config_);
    // Drop finished surfaces, removed outputs, or corners no longer owned here.
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
        const auto *s = it->get();
        const bool outputAlive =
            ranges::any_of(wayland_.outputs(), [&](const WaylandOutput &o) { return o.output == s->targetOutput(); });
        if (s->finished() || !outputAlive || (desiredMask & s->cornerBit()) == 0) {
            trace("screen_corner_removed", "output=%s corner=%s", s->outputName().c_str(), cornerTag(s->cornerBit()));
            it = surfaces_.erase(it);
        } else {
            ++it;
        }
    }
    if (desiredMask == 0)
        return;

    static constexpr uint8_t kCorners[4] = {kTopLeft, kTopRight, kBottomRight, kBottomLeft};
    for (const auto &wo : wayland_.outputs()) {
        if (!wo.output)
            continue;
        for (uint8_t bit : kCorners) {
            if ((desiredMask & bit) == 0)
                continue;
            auto it = ranges::find_if(surfaces_, [&](const unique_ptr<CornerSurface> &s) {
                return s->targetOutput() == wo.output && s->cornerBit() == bit;
            });
            if (it != surfaces_.end()) {
                (*it)->setOutputName(wo.connectorName);
                (*it)->setRadius(config_.radius);
                continue;
            }
            auto created = make_unique<CornerSurface>(wayland_, renderer_, wo.output, wo.connectorName, bit,
                                                      config_.radius);
            if (!created->initialize()) {
                trace("screen_corner_failed", "output=%s corner=%s", wo.connectorName.c_str(), cornerTag(bit));
                continue;
            }
            trace("screen_corner_added", "output=%s corner=%s radius=%d", wo.connectorName.c_str(), cornerTag(bit),
                  config_.radius);
            surfaces_.push_back(std::move(created));
        }
    }
}

void ScreenCorners::removeOutput(wl_output *output) {
    if (!output)
        return;
    for (auto it = surfaces_.begin(); it != surfaces_.end();) {
        if ((*it)->targetOutput() == output) {
            trace("screen_corner_removed", "output=%s corner=%s reason=output_removed", (*it)->outputName().c_str(),
                  cornerTag((*it)->cornerBit()));
            it = surfaces_.erase(it);
        } else {
            ++it;
        }
    }
}

bool ScreenCorners::hasFinished() const {
    return ranges::any_of(surfaces_, [](const unique_ptr<CornerSurface> &s) { return s->finished(); });
}

void ScreenCorners::clear() { surfaces_.clear(); }
