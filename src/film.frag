R"GLSL(#version 300 es
precision highp float;

in vec2 vUv;

uniform sampler2D uDep;   // accumulated snow deposit
uniform sampler2D uField; // prepared coverage weight
uniform sampler2D uNoise; // smooth tileable grain
uniform vec2  uDepGrid;
uniform vec2  uSize;      // monitor logical size
uniform vec2  uFieldOffset;
uniform vec2  uFieldSpan;
uniform vec2  uRes;
uniform float uScale;
uniform vec4  uSnow;
uniform vec3  uShade;
uniform vec3  uAmb;
uniform float uAmbient;
uniform float uHasField;

out vec4 color;

void main() {
    vec2  px = vUv * uSize;
    float fw = 0.0;
    if (uHasField > 0.5) {
        vec2 fuv = (px - uFieldOffset) / uFieldSpan;
        if (fuv.x >= 0.0 && fuv.x <= 1.0 && fuv.y >= 0.0 && fuv.y <= 1.0)
            fw = texture(uField, fuv).r;
    }

    vec2  texel = 1.0 / uDepGrid;
    // irregular crystal edge: warp where the deposit is read
    vec2  warp = vec2(texture(uNoise, px * 0.006).r, texture(uNoise, px * 0.006 + 0.5).r) - 0.5;
    float dep  = texture(uDep, vUv + warp * texel * 3.0).r;
    // lift: snow lying below pushes the surface up, so film grows into a drift
    float lift = 0.0;
    if (dep > 0.03) {
        for (int k = 1; k < 7; ++k) {
            float d = texture(uDep, vUv + warp * texel * 2.0 + vec2(0.0, float(k) * texel.y)).r * (1.0 - float(k) * 0.11);
            if (d > dep) {
                dep  = d;
                lift = float(k);
            }
        }
    }

    float n1 = texture(uNoise, px * 0.011).r;
    float n2 = texture(uNoise, px * 0.047 + 0.37).r;
    float n3 = texture(uNoise, px * 0.11 + 0.71).r;
    float coarse = n1 * 0.65 + n2 * 0.35;
    float micro  = n2 * 0.6 + n3 * 0.4;
    float spark  = pow(n3, 9.0);

    // thin film on every exposed surface: needles whiten, never flat.
    // it grows with the snow that has actually landed, so a fresh wallpaper
    // is not veiled before a single flake touched it
    float film = smoothstep(0.03, 0.45, fw) * (0.06 + 0.10 * coarse + 0.03 * micro);
    film *= smoothstep(0.0, 0.30, dep);

    // deposit thickness, broken by grain so it reads as snow, not paint
    float thick = 1.0 - exp(-dep * 4.0);
    thick *= 0.62 + 0.38 * smoothstep(0.15, 0.75, coarse * 0.7 + micro * 0.5);
    thick *= 1.0 + lift * 0.04; // the crest of a drift reads solid


    // shading normal from the deposit slope
    float dx = texture(uDep, vUv + vec2(texel.x, 0.0)).r - texture(uDep, vUv - vec2(texel.x, 0.0)).r;
    float dy = texture(uDep, vUv + vec2(0.0, texel.y)).r - texture(uDep, vUv - vec2(0.0, texel.y)).r;
    vec3  n = normalize(vec3(-dx * 7.0, -dy * 7.0, 1.0));
    float lit = clamp(dot(n, normalize(vec3(-0.42, -0.55, 0.72))), 0.0, 1.0);

    float a = clamp(film + thick, 0.0, 0.96) * uSnow.a;
    float tone = clamp(max(lit, thick * 0.7), 0.0, 1.0);
    vec3  rgb = mix(uShade, uSnow.rgb, smoothstep(0.05, 0.85, tone));
    rgb += spark * thick * 0.35; // tiny facets catching the light

    float lum = dot(uAmb, vec3(0.299, 0.587, 0.114));
    vec3  hue = clamp(uAmb / max(lum, 0.12), 0.8, 1.22);
    float light = mix(0.68, 1.04, smoothstep(0.0, 0.7, lum));
    rgb = clamp(rgb * mix(vec3(1.0), hue * light, uAmbient), 0.0, 1.0);

    color = vec4(rgb * a, a);
}
)GLSL"
