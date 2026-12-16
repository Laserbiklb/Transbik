#version 440
// Наложение одного слоя на то, что под ним. Та же математика, что в эталоне (src/engine/Blend.h, Compositor.cpp):
// менять только вместе с ним — показ на видеокарте сверяется с эталоном автотестом.
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    vec4 srcRect;      // место картинки слоя на странице: x, y, ширина, высота
    vec4 maskRect;     // место маски
    float opacity;
    float maskOutside; // чем считается маска вне своей картинки (0…1)
    int mode;          // режим наложения, номер как в Blend::Mode
    int op;            // 0 — наложить; 1 — наложить с обтравкой; 2 — сквозная группа (доля между «до» и «после»); 3 — просто картинка слоя
    int hasMask;
    int seed;          // узор растворения
} ub;

layout(binding = 1) uniform sampler2D backdrop;
layout(binding = 2) uniform sampler2D srcTex;
layout(binding = 3) uniform sampler2D maskTex;

float lum(vec3 c) { return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b; }
float sat(vec3 c) { return max(max(c.r, c.g), c.b) - min(min(c.r, c.g), c.b); }
vec3 clipColor(vec3 c) {
    float l = lum(c);
    float n = min(min(c.r, c.g), c.b);
    float x = max(max(c.r, c.g), c.b);
    if (n < 0.0) c = l + (c - l) * (l / (l - n));
    if (x > 1.0) c = l + (c - l) * ((1.0 - l) / (x - l));
    return c;
}
vec3 setLum(vec3 c, float l) { return clipColor(c + (l - lum(c))); }
vec3 setSat(vec3 c, float s) {
    float mx = max(max(c.r, c.g), c.b);
    float mn = min(min(c.r, c.g), c.b);
    if (mx > mn) return (c - mn) * s / (mx - mn);
    return vec3(0.0);
}
float dodge(float b, float s) { return b <= 0.0 ? 0.0 : (s >= 1.0 ? 1.0 : min(1.0, b / (1.0 - s))); }
float burn(float b, float s) { return b >= 1.0 ? 1.0 : (s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / s)); }
float hard(float b, float s) { return s <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s); }
float soft(float b, float s) {
    if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
    float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(b);
    return b + (2.0 * s - 1.0) * (d - b);
}
float chan(int m, float b, float s) {
    if (m == 2) return min(b, s);
    if (m == 3) return b * s;
    if (m == 4) return burn(b, s);
    if (m == 5) return max(0.0, b + s - 1.0);
    if (m == 7) return max(b, s);
    if (m == 8) return b + s - b * s;
    if (m == 9) return dodge(b, s);
    if (m == 10) return min(1.0, b + s);
    if (m == 12) return hard(s, b);
    if (m == 13) return soft(b, s);
    if (m == 14) return hard(b, s);
    if (m == 15) return s <= 0.5 ? burn(b, 2.0 * s) : dodge(b, 2.0 * s - 1.0);
    if (m == 16) return clamp(b + 2.0 * s - 1.0, 0.0, 1.0);
    if (m == 17) return s <= 0.5 ? min(b, 2.0 * s) : max(b, 2.0 * s - 1.0);
    if (m == 18) return b + s >= 1.0 ? 1.0 : 0.0;
    if (m == 19) return abs(b - s);
    if (m == 20) return b + s - 2.0 * b * s;
    if (m == 21) return max(0.0, b - s);
    if (m == 22) return s <= 0.0 ? 1.0 : min(1.0, b / s);
    return s;
}
vec3 blendColor(int m, vec3 b, vec3 s) {
    if (m == 23) return setLum(setSat(s, sat(b)), lum(b));
    if (m == 24) return setLum(setSat(b, sat(s)), lum(b));
    if (m == 25) return setLum(s, lum(b));
    if (m == 26) return setLum(b, lum(s));
    if (m == 6) return lum(s) < lum(b) ? s : b;
    if (m == 11) return lum(s) > lum(b) ? s : b;
    return vec3(chan(m, b.r, s.r), chan(m, b.g, s.g), chan(m, b.b, s.b));
}
float noise(ivec2 p, int seed) {
    uint h = uint(p.x) * 0x9E3779B1u ^ uint(p.y) * 0x85EBCA77u ^ uint(seed) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return float(h >> 8) * (1.0 / 16777216.0);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 d = ub.op == 3 ? vec4(0.0) : texelFetch(backdrop, p, 0);
    ivec2 sp = p - ivec2(ub.srcRect.xy);
    vec4 s = vec4(0.0);
    if (sp.x >= 0 && sp.y >= 0 && sp.x < int(ub.srcRect.z) && sp.y < int(ub.srcRect.w))
        s = texelFetch(srcTex, sp, 0);
    float k = ub.opacity;
    if (ub.hasMask != 0) {
        ivec2 mp = p - ivec2(ub.maskRect.xy);
        if (mp.x >= 0 && mp.y >= 0 && mp.x < int(ub.maskRect.z) && mp.y < int(ub.maskRect.w))
            k *= texelFetch(maskTex, mp, 0).r;
        else
            k *= ub.maskOutside;
    }
    if (ub.op == 3) { fragColor = s; return; }
    if (ub.op == 2) {
        // сквозная группа: s — то, что получилось со слоями группы, d — что было до неё
        if (k <= 0.0) { fragColor = d; return; }
        float ao = d.a + (s.a - d.a) * k;
        if (ao <= 0.0) { fragColor = vec4(0.0); return; }
        float wd = d.a * (1.0 - k), ws = s.a * k;
        fragColor = vec4((d.rgb * wd + s.rgb * ws) / ao, ao);
        return;
    }
    s.a *= k;
    if (ub.op == 1) {
        if (s.a <= 0.0 || d.a <= 0.0) { fragColor = d; return; }
        if (ub.mode == 1) { fragColor = noise(p, ub.seed) < s.a ? vec4(s.rgb, d.a) : d; return; }
        vec3 m = ub.mode == 0 ? s.rgb : blendColor(ub.mode, d.rgb, s.rgb);
        fragColor = vec4(d.rgb + (m - d.rgb) * s.a, d.a);
        return;
    }
    if (s.a <= 0.0) { fragColor = d; return; }
    if (ub.mode == 1) { fragColor = noise(p, ub.seed) < s.a ? vec4(s.rgb, 1.0) : d; return; }
    if (d.a <= 0.0) { fragColor = s; return; }
    float ao = s.a + d.a * (1.0 - s.a);
    vec3 m = ub.mode == 0 ? s.rgb : blendColor(ub.mode, d.rgb, s.rgb);
    fragColor = vec4((s.a * (1.0 - d.a) * s.rgb + s.a * d.a * m + (1.0 - s.a) * d.a * d.rgb) / ao, ao);
}
