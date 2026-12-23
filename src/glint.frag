R"GLSL(#version 300 es
precision highp float;

in vec2  vPos;
in float vShine;
in float vTint;
out vec4 color;

void main() {
    vec2  p    = abs(vPos);
    float core = exp(-dot(p, p) * 16.0);
    // four thin rays that grow as the point flares
    float reach = 0.35 + 0.65 * vShine;
    float rays  = exp(-p.y * 12.0) * max(1.0 - p.x / reach, 0.0) + exp(-p.x * 12.0) * max(1.0 - p.y / reach, 0.0);
    float g     = clamp((core + rays * 0.8) * vShine, 0.0, 1.0);

    // white at heart, the halo shimmering between ice, lilac and gold
    vec3 tint = 0.82 + 0.18 * cos(6.2831 * (vTint + vec3(0.0, 0.33, 0.67)));
    vec3 rgb  = mix(tint, vec3(1.0), core);
    color     = vec4(rgb * g, g * 0.55); // half added light, half paint
}
)GLSL"
