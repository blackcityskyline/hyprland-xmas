R"GLSL(#version 300 es
precision highp float;

in float vUp; // px above the contour
in float vIn;  // inward overlap of this piece, px
in float vH;   // snow thickness here, px
in vec2  vN;
in vec2  vPos; // snow surface position, logical px
in vec3  vAmb; // colour of what lies under the snow

uniform vec4  uSnow; // lit colour, opacity
uniform vec3  uShade;
uniform float uAmbient;

out vec4 color;

void main() {
    // soft on both sides: a feathered top, and a base that melts into the picture
    float inner = smoothstep(-vIn, 1.2, vUp);
    float a     = inner * (1.0 - smoothstep(vH - 1.6, vH + 0.9, vUp)) * smoothstep(0.3, 3.5, vH) * uSnow.a;

    // small islands settle around the edge, then grow and merge as more snow lands
    float grain = 0.5 + 0.5 * sin(vPos.x * 0.29 + sin(vPos.y * 0.23) * 1.4) * sin(vPos.y * 0.41 - vPos.x * 0.19);
    float islands = mix(0.80, 0.12, smoothstep(0.0, 0.85, clamp(vH / 28.0, 0.0, 1.0)));
    islands += 0.12 * (grain - 0.5);
    float blobs = smoothstep(islands, islands + 0.16, 0.5 + 0.5 * sin(vPos.x * 0.19 + sin(vPos.y * 0.17) * 1.7) * sin(vPos.y * 0.27 - vPos.x * 0.13));
    float contact = 1.0 - smoothstep(0.0, 3.5, max(vUp, 0.0));
    a *= blobs * (0.94 + 0.06 * grain);

    vec2  n    = normalize(vN + vec2(0.0, -0.0001));
    float lit  = 0.75 * clamp(vUp / max(vH, 1.0), 0.0, 1.0) + 0.25 * clamp(dot(n, normalize(vec2(-0.35, -0.95))), 0.0, 1.0);
    vec3  rgb  = mix(uShade, uSnow.rgb, smoothstep(0.0, 1.0, lit));

    // take the hue and the brightness of the scene, so it doesn't glow on a dim photo
    float lum   = dot(vAmb, vec3(0.299, 0.587, 0.114));
    vec3  hue   = clamp(vAmb / max(lum, 0.12), 0.8, 1.22);
    float light = mix(0.68, 1.04, smoothstep(0.0, 0.7, lum));
    rgb         = clamp(rgb * mix(vec3(1.0), hue * light, uAmbient), 0.0, 1.0);
    rgb        *= 1.0 - 0.045 * contact * (1.0 - grain);

    color = vec4(rgb * a, a); // premultiplied
}
)GLSL"
