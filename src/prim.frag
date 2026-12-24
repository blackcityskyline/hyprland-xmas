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

    if (vKind >= 3) { // shaped lamps: a is the neck end, b the tip
        float len = max(length(ab), 0.001);
        vec2  u   = ab / len;
        vec2  q   = vec2(dot(vPos - vEnds.xy, vec2(-u.y, u.x)), dot(vPos - vEnds.xy, u)); // across, along
        float t   = q.y / len;
        float R   = vRadius;
        float c   = clamp(t, 0.0, 1.0);
        float ends = max(-q.y, q.y - len);
        vec3  rgb = vColor.rgb;

        if (vKind == 7) { // lantern: ring, roof, glass, foot, drop
            float w, frame = 1.0;
            if (t < 0.12)
                w = R * 0.22;
            else if (t < 0.3)
                w = R * mix(0.3, 1.15, (t - 0.12) / 0.18);
            else if (t < 0.82) {
                w     = R * mix(0.95, 0.6, (t - 0.3) / 0.52);
                frame = max(clamp(abs(q.x) - (w - 1.3), 0.0, 1.0), clamp(0.9 - abs(q.x), 0.0, 1.0) * 0.55);
            } else if (t < 0.91)
                w = R * 0.75;
            else
                w = R * 0.22;
            float a     = clamp(0.5 - max(abs(q.x) - w, ends), 0.0, 1.0);
            vec3  glass = mix(vColor.rgb, vec3(1.0, 0.97, 0.88), clamp(1.0 - length((q - vec2(0.0, len * 0.55)) / vec2(R * 0.8, len * 0.24)), 0.0, 1.0) * 0.7);
            glass *= 0.3 + 0.7 * vColor.a;
            rgb   = mix(glass, vec3(0.52, 0.42, 0.24), frame);
            color = vec4(rgb * a, a);
            return;
        }

        float sd;
        if (vKind == 3) // drop: full near the neck, drawn out to a point
            sd = max(abs(q.x) - R * 2.6 * sqrt(c) * (1.0 - c), ends);
        else if (vKind == 4) // pearl
            sd = length(q - vec2(0.0, len * 0.5)) - R;
        else if (vKind == 5) // crystal
            sd = max((abs(q.x) - R * (c < 0.35 ? c / 0.35 : (1.0 - c) / 0.65)) * 0.85, ends);
        else // mini: a slim pointed oval
            sd = max(abs(q.x) - R * pow(max(sin(3.14159 * pow(c, 0.8)), 0.0), 0.7), ends);

        float a    = clamp(0.5 - sd, 0.0, 1.0) * vColor.a;
        float unit = len / (vKind == 4 ? 6.0 : 11.0);
        if (vKind == 5)
            rgb = mix(rgb * 0.72, mix(rgb, vec3(1.0), 0.35), smoothstep(-0.6, 0.6, -q.x));
        // warmth inside, and one small reflection on the glass
        float core = length((q - vec2(0.0, len * (vKind == 4 ? 0.5 : 0.36))) / vec2(R * 0.75, len * 0.3));
        rgb        = mix(rgb, vec3(1.0, 0.97, 0.9), clamp(1.0 - core, 0.0, 1.0) * 0.55);
        vec2 spec  = q - vec2(-R * 0.38, len * (vKind == 4 ? 0.3 : 0.24));
        rgb        = mix(rgb, vec3(1.0), exp(-dot(spec, spec) / (0.55 * unit * unit)) * 0.85);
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
