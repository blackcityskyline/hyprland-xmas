R"GLSL(#version 300 es
precision mediump float;

in vec2        vPos;
flat in float  vRadius;
flat in float  vDepth;
flat in float  vAngle;
flat in float  vMelt;
out vec4       color;

void main() {
    float squash = max(-vMelt, 0.0); // lying on a drift: flattens and fades into it
    float l      = length(vPos * vec2(1.0 - 0.2 * squash, 1.0 + 1.6 * squash));
    float r      = vRadius;
    float a = 1.0 - smoothstep(r * 0.35, r * 1.25, l);
    if (vDepth > 0.8) { // near flakes get six soft arms
        float arms = 0.82 + 0.18 * abs(cos((atan(vPos.y, vPos.x + 0.0001) + vAngle) * 3.0));
        a          = 1.0 - smoothstep(r * 0.15, r * 2.1 * arms, l);
    }
    a *= mix(0.45, 0.92, vDepth);
    if (vMelt > 0.0)
        a *= 1.0 - smoothstep(0.55, 1.0, squash);
    vec3 rgb = vec3(0.92, 0.96, 1.0);
    if (vMelt > 0.0) { // turns into a water drop: clearer middle, bright rim and a glint
        float wet  = smoothstep(0.0, 0.45, vMelt);
        float body = 1.0 - smoothstep(r * 0.95 - 0.5, r * 0.95 + 0.7, l);
        float rim  = body * smoothstep(r * 0.3, r * 0.95, l);
        float glint = 1.0 - smoothstep(r * 0.15, r * 0.45, length(vPos - vec2(-0.3, -0.3) * r));
        float drop = max(body * 0.35 + rim * 0.5, glint);
        a          = mix(a, drop, wet) * (1.0 - smoothstep(0.75, 1.0, vMelt));
        rgb        = mix(rgb, mix(vec3(0.55, 0.78, 1.0), vec3(1.0), glint), wet);
    }
    color = vec4(rgb * a, a); // premultiplied
}
)GLSL"
