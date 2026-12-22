R"GLSL(#version 300 es
precision highp float;

uniform vec2  uRes;       // pixels
uniform vec2  uCursor;    // pixels, top-left origin
uniform float uTime;      // seconds
uniform float uDrift;     // accumulated wind offset, pixels
uniform float uDensity;   // 0..1
uniform float uSize;      // multiplier
uniform float uSpeed;     // multiplier
uniform float uPush;      // cursor push radius, pixels (0 = off)
uniform float uScale;     // monitor scale

out vec4 color;

float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

// depth: 0 = far, 1 = near
float layer(vec2 px, float depth, float seed) {
    float cell = mix(46.0, 150.0, depth) * uScale;
    vec2  p    = px;
    p.y -= uTime * mix(22.0, 70.0, depth) * uSpeed * uScale;
    p.x -= uDrift * mix(0.35, 1.0, depth);

    vec2 base = floor(p / cell);
    float a   = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2  id = base + vec2(x, y);
            float h  = hash(id + seed);
            if (h > uDensity)
                continue;
            vec2  o      = vec2(hash(id + seed + 7.1), hash(id + seed + 13.7));
            float phase  = h * 40.0;
            vec2  center = (id + 0.15 + 0.7 * o) * cell;
            center.x += sin(uTime * (0.4 + o.y) + phase) * cell * 0.14;

            float r = mix(1.1, 4.2, depth) * (0.7 + 0.6 * o.x) * uSize * uScale;
            vec2  d = p - center;
            float l = length(d);

            float flake = 1.0 - smoothstep(r * 0.35, r * 1.25, l);
            if (depth > 0.8) { // near flakes get six soft arms
                float ang  = atan(d.y, d.x) + uTime * (o.x - 0.5) * 0.8 + phase;
                float arms = 0.82 + 0.18 * pow(abs(cos(ang * 3.0)), 2.0);
                flake      = 1.0 - smoothstep(r * 0.15, r * 2.1 * arms, l);
            }
            a = max(a, flake);
        }
    }
    return a;
}

void main() {
    vec2 px = gl_FragCoord.xy;

    if (uPush > 0.0) { // flakes bend around the cursor
        vec2  d = px - uCursor;
        float f = 1.0 - smoothstep(0.0, uPush, length(d));
        px -= normalize(d + 0.0001) * f * f * uPush * 0.45;
    }

    float a = 0.0;
    a = max(a, layer(px, 0.0, 1.0) * 0.45);
    a = max(a, layer(px, 0.5, 31.0) * 0.68);
    a = max(a, layer(px, 1.0, 67.0) * 0.92);

    vec3 tint = vec3(0.92, 0.96, 1.0);
    color     = vec4(tint * a, a); // premultiplied
}
)GLSL"
