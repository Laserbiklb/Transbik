#version 440
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 rect;
    float bias;   // сдвиг выбора уменьшенной копии: в движении — чуть в сторону более крупной, чтобы не мылило
} ub;
layout(binding = 1) uniform sampler2D page;
void main() {
    vec4 c = texture(page, v_uv, ub.bias);
    fragColor = vec4(c.rgb * c.a, c.a);   // окну нужен цвет, уже умноженный на прозрачность
}
