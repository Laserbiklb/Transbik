#version 440
// Точное уменьшение страницы под размер на экране (масштаб меньше 100%): фильтр Ланцоша по ближайшей
// уменьшенной копии, которая не мельче нужного размера. Резко и без ряби.
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    vec2 levelSize;    // размер уменьшенной копии в точках
    vec2 ratio;        // сколько точек копии приходится на одну точку экрана (от 1 до 2)
    float startRow;    // с какой строки экрана начинается эта полоса страницы
    int level;         // номер уменьшенной копии
} ub;
layout(binding = 1) uniform sampler2D page;

float lanczos(float x) {
    x = abs(x);
    if (x < 1e-4) return 1.0;
    if (x >= 2.0) return 0.0;
    float px = 3.14159265358979 * x;
    return sin(px) * sin(px * 0.5) / (px * px * 0.5);
}

void main() {
    // середина точки экрана — в точках копии
    vec2 s = vec2(gl_FragCoord.x, gl_FragCoord.y + ub.startRow) * ub.ratio;
    ivec2 base = ivec2(floor(s));
    ivec2 last = ivec2(ub.levelSize) - 1;
    vec4 sum = vec4(0.0);
    float wsum = 0.0;
    for (int j = -4; j <= 4; ++j) {
        float wy = lanczos((float(base.y + j) + 0.5 - s.y) / ub.ratio.y);
        if (wy == 0.0) continue;
        for (int i = -4; i <= 4; ++i) {
            float w = wy * lanczos((float(base.x + i) + 0.5 - s.x) / ub.ratio.x);
            if (w == 0.0) continue;
            vec4 c = texelFetch(page, clamp(base + ivec2(i, j), ivec2(0), last), ub.level);
            sum += vec4(c.rgb * c.a, c.a) * w;   // цвет взвешивается по прозрачности
            wsum += w;
        }
    }
    sum /= wsum;
    float a = clamp(sum.a, 0.0, 1.0);
    fragColor = a > 0.0 ? vec4(clamp(sum.rgb / sum.a, 0.0, 1.0), a) : vec4(0.0);
}
