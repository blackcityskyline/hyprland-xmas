R"GLSL(#version 300 es
precision highp float;

in vec2       vPos;
flat in vec3  vLedge;
in float      vX;
uniform vec4  uSnow; // lit colour, opacity
uniform vec3  uShade;
out vec4      color;

float hash(vec2 p) {
    return fract(sin(dot(p, vec2(41.3, 289.1))) * 43758.5453);
}

// smooth noise along the surface
float fuzz(float x) {
    float i = floor(x), f = fract(x);
    return mix(hash(vec2(i, 7.0)), hash(vec2(i + 1.0, 7.0)), f * f * (3.0 - 2.0 * f));
}

void main() {
    float h     = mix(vLedge.y, vLedge.z, vPos.x);
    float up    = vLedge.x - vPos.y;                        // px above the ledge
    float top   = h + (fuzz(vX * 0.16) - 0.5) * 0.6;        // barely uneven
    float depth = top - up;                                 // px below it
    float a     = smoothstep(-1.0, 1.1, depth) * smoothstep(0.0, 2.0, h) * uSnow.a;
    vec3  rgb   = mix(uSnow.rgb, uShade, smoothstep(0.0, 11.0, depth));

    vec2  cell  = floor(vec2(vX, up) / 1.6);
    float grain = hash(cell);
    rgb += (grain - 0.5) * 0.03;
    rgb = mix(rgb, vec3(1.0), step(0.993, hash(cell + 17.0)) * 0.6); // crystals catching light
    color = vec4(rgb * a, a); // premultiplied
}
)GLSL"
