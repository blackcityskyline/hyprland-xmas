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

    float a   = clamp(vRadius - d + 0.5, 0.0, 1.0) * vColor.a;
    vec3  rgb = vColor.rgb;
    if (vKind >= 2) // hot core inside the glass, faint on tinted lamps so the colour reads
        rgb = mix(rgb, vec3(1.0, 0.98, 0.94), clamp(1.0 - d / (vRadius * 0.6), 0.0, 1.0) * (vKind == 3 ? 0.3 : 1.0));
    color = vec4(rgb * a, a);
}
)GLSL"
