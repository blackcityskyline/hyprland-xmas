R"GLSL(#version 300 es
precision highp float;

in vec2 vUv;

uniform sampler2D uDep;   // accumulated snow deposit
uniform sampler2D uNoise; // smooth tileable grain
uniform vec2  uDepGrid;
uniform vec2  uSize;      // monitor logical size
uniform vec2  uRes;
uniform float uScale;
uniform vec4  uSnow;
uniform vec3  uShade;
uniform vec3  uAmb;
uniform float uAmbient;

out vec4 color;

void main() {
    vec2  px = vUv * uSize;
    vec2  texel = 1.0 / uDepGrid;
    // blurred density, then a firm threshold: neighbouring cells merge into one body
    float body = 0.0, above = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float w = float((2 - abs(x)) * (2 - abs(y))) / 16.0;
            vec2  o = vUv + vec2(float(x), float(y)) * texel;
            body += w * texture(uDep, o).r;
            above += w * texture(uDep, o - vec2(0.0, 2.5 * texel.y)).r;
        }
    float a = smoothstep(0.14, 0.34, body) * uSnow.a;
    if (a <= 0.0)
        discard;

    // lit along the crest, shaded inside
    float crest = clamp((body - above) * 1.8, 0.0, 1.0);
    float grain = texture(uNoise, px * 0.05).r;
    vec3  rgb   = mix(uShade, uSnow.rgb, clamp(0.45 + crest * 0.55 + (grain - 0.5) * 0.08, 0.0, 1.0));

    float lum = dot(uAmb, vec3(0.299, 0.587, 0.114));
    vec3  hue = clamp(uAmb / max(lum, 0.12), 0.8, 1.22);
    float light = mix(0.68, 1.04, smoothstep(0.0, 0.7, lum));
    rgb = clamp(rgb * mix(vec3(1.0), hue * light, uAmbient), 0.0, 1.0);

    color = vec4(rgb * a, a);
}
)GLSL"
