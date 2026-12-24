R"GLSL(#version 300 es
precision highp float;

in vec2        vPos;
flat in vec4   vEnds;
flat in float  vRadius;
flat in int    vKind;
flat in vec4   vColor;
out vec4       color;

void main() {
    vec2  ab = vEnds.zw - vEnds.xy;
    float h  = clamp(dot(vPos - vEnds.xy, ab) / max(dot(ab, ab), 0.0001), 0.0, 1.0);
    float d  = length(vPos - vEnds.xy - ab * h);

    if (vKind == 1) { // halo: zero alpha with premultiplied blending adds light
        float f = max(0.0, 1.0 - d / vRadius);
        color   = vec4(vColor.rgb * vColor.a * (f * f * f * 0.75), 0.0);
        return;
    }

    if (vKind >= 3) { // shaped bodies: a is the top, b the bottom
        float len = max(length(ab), 0.001);
        vec2  u   = ab / len;
        vec2  q   = vec2(dot(vPos - vEnds.xy, vec2(-u.y, u.x)), dot(vPos - vEnds.xy, u)); // across, along
        float t   = q.y / len;
        float R   = vRadius;
        float c   = clamp(t, 0.0, 1.0);
        float ends = max(-q.y, q.y - len);
        vec3  rgb = vColor.rgb;

        if (vKind == 6) { // lantern: ring, roof, glass, foot
            float w, frame = 1.0;
            if (t < 0.12)
                w = R * 0.22;
            else if (t < 0.3)
                w = R * mix(0.3, 1.15, (t - 0.12) / 0.18);
            else if (t < 0.85) {
                w     = R * mix(0.95, 0.66, (t - 0.3) / 0.55);
                frame = max(clamp(abs(q.x) - (w - 1.3), 0.0, 1.0), clamp(0.9 - abs(q.x), 0.0, 1.0) * 0.55);
            } else
                w = R * 0.78;
            float a     = clamp(0.5 - max(abs(q.x) - w, ends), 0.0, 1.0);
            float flame = clamp(1.0 - length((q - vec2(0.0, len * 0.6)) / vec2(R * 0.75, len * 0.22)), 0.0, 1.0);
            vec3  glass = mix(rgb, vec3(1.0, 0.96, 0.84), flame * 0.8);
            rgb         = mix(glass, vec3(0.36, 0.28, 0.2), frame);
            color       = vec4(rgb * a, a);
            return;
        }

        if (vKind == 5) { // glass ball: round shading, a painted band, one reflection
            vec2  p    = q - vec2(0.0, len * 0.5);
            float a    = clamp(0.5 - (length(p) - R), 0.0, 1.0);
            float side = clamp(dot(p, vec2(0.55, 0.84)) / (R * 1.6) + 0.45, 0.0, 1.0);
            rgb        = mix(rgb * 1.15, rgb * 0.4, side);
            float band = clamp(0.5 - (abs(p.y - R * 0.12 - p.x * 0.16) - R * 0.1), 0.0, 1.0) * step(7.0, R);
            rgb        = mix(rgb, vec3(0.95, 0.88, 0.7), band * 0.55);
            vec2  s    = p + vec2(R * 0.38, R * 0.38);
            rgb        = mix(rgb, vec3(1.0), exp(-dot(s, s) / (R * R * 0.06)) * 0.8);
            color      = vec4(rgb * a, a);
            return;
        }

        float sd;
        if (vKind == 3) // mini: a slim pointed oval
            sd = max(abs(q.x) - R * pow(max(sin(3.14159 * pow(c, 0.8)), 0.0), 0.7), ends);
        else // icicle: a tapering spike with two swellings
            sd = max(abs(q.x) - R * pow(1.0 - c, 0.8) * (1.0 + 0.18 * sin(c * 13.0)), ends);
        float a    = clamp(0.5 - sd, 0.0, 1.0) * (vKind == 4 ? mix(0.95, 0.6, c) : 1.0);
        float core = length((q - vec2(0.0, len * 0.35)) / vec2(R * 0.75, len * 0.32));
        rgb        = mix(rgb, vec3(1.0, 0.98, 0.93), clamp(1.0 - core, 0.0, 1.0) * 0.55);
        rgb        = mix(rgb, vec3(1.0), clamp(0.9 - abs(q.x + R * 0.35), 0.0, 1.0) * step(t, 0.6) * 0.45);
        color      = vec4(rgb * a, a);
        return;
    }

    float a   = clamp(vRadius - d + 0.5, 0.0, 1.0) * vColor.a;
    vec3  rgb = vColor.rgb;
    if (vKind == 2) // hot core inside the glass, faint so the colour reads
        rgb = mix(rgb, vec3(1.0, 0.98, 0.94), clamp(1.0 - d / (vRadius * 0.6), 0.0, 1.0) * 0.3);
    color = vec4(rgb * a, a);
}
)GLSL"
