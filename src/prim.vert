R"GLSL(#version 300 es
precision highp float;

layout(location = 0) in vec4 aEnds;  // segment a, b in px
layout(location = 1) in vec2 aShape; // radius px, kind
layout(location = 2) in vec4 aColor;

uniform vec2 uRes;
uniform vec2 uOrigin; // window corner on this monitor, px
uniform float uScale;

out vec2       vPos;
flat out vec4  vEnds;
flat out float vRadius;
flat out int   vKind;
flat out vec4  vColor;

void main() {
    vec4  e      = aEnds * uScale + uOrigin.xyxy;
    float radius = aShape.x * uScale;
    vec2  lo     = min(e.xy, e.zw) - radius - 1.0;
    vec2  hi     = max(e.xy, e.zw) + radius + 1.0;
    vPos         = mix(lo, hi, vec2(gl_VertexID & 1, gl_VertexID >> 1));
    vEnds        = e;
    vRadius      = radius;
    vKind        = int(aShape.y + 0.5);
    vColor       = aColor;
    gl_Position  = vec4(vPos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
