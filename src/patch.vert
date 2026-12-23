R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aPatch; // x, y, radius, seed (logical px)
layout(location = 1) in vec3 aAmb;

uniform vec2  uRes;
uniform vec2  uOrigin;
uniform float uScale;

out vec2  vLocal;
out float vSeed;
out vec3  vAmb;

void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    float r = aPatch.z * uScale;
    vec2 pos = (aPatch.xy - uOrigin) * uScale + corner * r * 1.22;
    vLocal = corner * 1.22;
    vSeed = aPatch.w;
    vAmb = aAmb;
    gl_Position = vec4(pos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
