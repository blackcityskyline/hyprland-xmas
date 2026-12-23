R"GLSL(#version 300 es
precision highp float;

in vec2       vPos;
flat in vec3  vLedge;
out vec4      color;

void main() {
    float h     = mix(vLedge.y, vLedge.z, vPos.x);
    float depth = vPos.y - (vLedge.x - h); // px below the surface
    float a     = clamp(depth + 0.5, 0.0, 1.0) * clamp(h, 0.0, 1.0) * 0.9;
    vec3  rgb   = mix(vec3(0.96, 0.98, 1.0), vec3(0.66, 0.75, 0.88), smoothstep(0.0, 11.0, depth));
    color       = vec4(rgb * a, a); // premultiplied
}
)GLSL"
