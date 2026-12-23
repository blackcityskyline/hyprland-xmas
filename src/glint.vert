R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aPoint; // x, y (monitor px), half size, shine
layout(location = 1) in float aTint;

uniform vec2 uRes;

out vec2  vPos; // -1..1 across the point
out float vShine;
out float vTint;

void main() {
    vPos        = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    vShine      = aPoint.w;
    vTint       = aTint;
    vec2 pos    = aPoint.xy + vPos * aPoint.z;
    gl_Position = vec4(pos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
