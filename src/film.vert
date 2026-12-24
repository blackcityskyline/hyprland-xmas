R"GLSL(#version 300 es
precision highp float;

uniform vec2  uRes;    // monitor px
uniform vec2  uSize;   // monitor logical size
uniform float uScale;

out vec2 vUv;

void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    vUv         = corner;
    vec2 pos    = corner * uSize * uScale;
    gl_Position = vec4(pos / uRes * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL"
