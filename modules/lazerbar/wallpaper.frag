#version 440
// Rebuild with: qsb --qt6 --qsbversion 64 -o wallpaper.frag.qsb wallpaper.frag
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float radius;
    vec2 origin;
    vec2 extent;
    vec2 offset;
    vec2 viewport;
};
layout(binding = 1) uniform sampler2D source;

void main() {
    vec2 p = offset + qt_TexCoord0 * extent;
    float coverage = clamp(radius - distance(p, origin) + 0.5, 0.0, 1.0);
    fragColor = texture(source, p / viewport) * (qt_Opacity * coverage);
}
