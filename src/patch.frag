R"GLSL(#version 300 es
precision highp float;

in vec2  vLocal;
in float vSeed;
in vec3  vAmb;

uniform vec4  uSnow;
uniform vec3  uShade;
uniform float uAmbient;

out vec4 color;

void main() {
    float ang = atan(vLocal.y, vLocal.x);
    float wob = 1.0 + 0.13 * sin(ang * 3.0 + vSeed * 6.283) + 0.07 * sin(ang * 5.0 - vSeed * 11.0);
    float r = length(vLocal) / wob;
    float a = (1.0 - smoothstep(0.42, 1.0, r)) * 0.72;
    a *= 0.84 + 0.16 * sin(vLocal.x * 9.0 + vSeed * 17.0) * sin(vLocal.y * 8.0 - vSeed * 13.0);
    a *= uSnow.a;

    float lit = 0.72 * clamp(0.55 - vLocal.y * 0.48, 0.0, 1.0) + 0.28 * clamp(0.5 - length(vLocal) * 0.2, 0.0, 1.0);
    vec3  rgb = mix(uShade, uSnow.rgb, smoothstep(0.0, 1.0, lit));
    float lum = dot(vAmb, vec3(0.299, 0.587, 0.114));
    vec3  hue = clamp(vAmb / max(lum, 0.12), 0.8, 1.22);
    float light = mix(0.68, 1.04, smoothstep(0.0, 0.7, lum));
    rgb = clamp(rgb * mix(vec3(1.0), hue * light, uAmbient), 0.0, 1.0);

    color = vec4(rgb * a, a);
}
)GLSL"
