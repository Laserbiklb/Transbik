#version 440
// Один треугольник на всю цель: точки страницы шейдер берёт из gl_FragCoord
layout(location = 0) in vec2 position;
void main() { gl_Position = vec4(position, 0.0, 1.0); }
