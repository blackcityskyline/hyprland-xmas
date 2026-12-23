R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aP0; // x, y, nx, ny
layout(location = 1) in vec4 aP1;
layout(location = 2) in vec2 aH;  // snow height at both ends

uniform vec2  uRes;
uniform vec2  uOrigin; // monitor corner, global logical
uniform float uScale;

out float vH;
out vec2  vN;

void main() {
    vec2  corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vec2  p      = mix(aP0.xy, aP1.xy, corner.x);
    vec2  n      = mix(aP0.zw, aP1.zw, corner.x);
    float h      = mix(aH.x, aH.y, corner.x);
    vec2  pos    = (p + n * h * corner.y - uOrigin) * uScale;
    vH           = h * uScale;
    vN           = n;
    gl_Position  = vec4(pos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
