#version 440
// Показ собранной страницы в окне: прямоугольник страницы в точках окна
layout(location = 0) in vec2 position;   // угол единичного квадрата
layout(location = 0) out vec2 v_uv;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 rect;   // x, y, ширина, высота в точках окна
    float bias;
} ub;
void main() {
    v_uv = position;
    gl_Position = ub.mvp * vec4(ub.rect.xy + position * ub.rect.zw, 0.0, 1.0);
}
