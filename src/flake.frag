R"GLSL(#version 300 es
precision mediump float;

in vec2        vPos;
flat in float  vRadius;
flat in float  vDepth;
flat in float  vAngle;
out vec4       color;

void main() {
    float l = length(vPos);
    float r = vRadius;
    float a = 1.0 - smoothstep(r * 0.35, r * 1.25, l);
    if (vDepth > 0.8) { // near flakes get six soft arms
        float arms = 0.82 + 0.18 * abs(cos((atan(vPos.y, vPos.x) + vAngle) * 3.0));
        a          = 1.0 - smoothstep(r * 0.15, r * 2.1 * arms, l);
    }
    a *= mix(0.45, 0.92, vDepth);
    color = vec4(vec3(0.92, 0.96, 1.0) * a, a); // premultiplied
}
)GLSL"
