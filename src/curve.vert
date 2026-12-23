R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aP0; // x, y, nx, ny
layout(location = 1) in vec4 aP1;
layout(location = 2) in vec2 aH;   // snow height at both ends
layout(location = 3) in vec3 aAmb; // scene colour under this shelf

uniform vec2  uRes;
uniform vec2  uOrigin; // monitor corner, global logical
uniform float uScale;

out float vUp;
out float vIn;
out float vH;
out vec2  vN;
out vec2  vPos;
out vec3  vAmb;

void main() {
    vec2  corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vec2  p      = mix(aP0.xy, aP1.xy, corner.x);
    vec2  n      = mix(aP0.zw, aP1.zw, corner.x);
    float h      = mix(aH.x, aH.y, corner.x);
    // a slightly uneven little overlap behind the edge, so the snow does not sit on a ruler line
    float inward = 1.8 + 0.75 * sin(p.x * 0.23 + p.y * 0.17) + 0.45 * sin(p.x * 0.61 - p.y * 0.37);
    inward       = max(inward, 0.7);
    float up     = mix(-inward, h + 1.2, corner.y);
    vec2  pos    = (p + n * up - uOrigin) * uScale;
    vUp          = up * uScale;
    vIn          = inward * uScale;
    vH           = h * uScale;
    vN           = n;
    vPos         = p + n * up;
    vAmb         = aAmb;
    gl_Position  = vec4(pos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
