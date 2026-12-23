R"GLSL(#version 300 es
precision highp float;

in float vH;
in vec2  vN;
out vec4 color;

void main() {
    float a = smoothstep(0.0, 1.8, vH) * 0.92;
    vec2  n = normalize(vN + vec2(0.0, -0.0001));
    float lit = 0.70 + 0.30 * clamp(dot(n, normalize(vec2(-0.35, -0.95))), 0.0, 1.0);
    vec3  rgb = mix(vec3(0.70, 0.80, 0.94), vec3(0.97, 0.99, 1.0), lit);
    color = vec4(rgb * a, a);
}
)GLSL"
