R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aFlake; // center px (xy), radius px, depth 0..1
layout(location = 1) in vec2 aSpin;  // angle, how far melted 0..1

uniform vec2 uRes;

out vec2       vPos; // px from the flake center
flat out float vRadius;
flat out float vDepth;
flat out float vAngle;
flat out float vMelt;

void main() {
    vec2  corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    float half_  = aFlake.z * 2.1 + 1.0;
    vPos         = corner * half_;
    vRadius      = aFlake.z;
    vDepth       = aFlake.w;
    vAngle       = aSpin.x;
    vMelt        = aSpin.y;
    gl_Position  = vec4((aFlake.xy + vPos) / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
