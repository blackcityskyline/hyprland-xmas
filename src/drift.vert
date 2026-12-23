R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec3 aSpan;   // x0, x1, ledge y, window-local
layout(location = 1) in vec2 aHeight; // snow height at x0 and x1

uniform vec2  uRes;
uniform vec2  uOrigin; // window corner on this monitor, px
uniform float uScale;

out vec2       vPos; // x: 0..1 along the stretch, y: px
flat out vec3  vLedge; // ledge y, heights, px
out float      vX;     // window-local, logical: the grain stays put

void main() {
    vec2  corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    float base   = aSpan.z * uScale + uOrigin.y;
    vX           = mix(aSpan.x, aSpan.y, corner.x);
    float x      = vX * uScale + uOrigin.x;
    float top    = base - max(aHeight.x, aHeight.y) * uScale - 2.0;
    float y      = mix(top, base, corner.y);
    vPos         = vec2(corner.x, y);
    vLedge       = vec3(base, aHeight * uScale);
    gl_Position  = vec4(vec2(x, y) / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
