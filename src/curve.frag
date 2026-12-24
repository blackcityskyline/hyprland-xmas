R"GLSL(#version 300 es
precision highp float;

in float vUp; // px above the contour
in float vIn;  // inward overlap of this piece, px
in float vH;   // snow thickness here, px
in vec2  vN;
in vec3  vAmb; // colour of what lies under the snow

uniform vec4  uSnow; // lit colour, opacity
uniform vec3  uShade;
uniform float uAmbient;

out vec4 color;

void main() {
    // one solid body: crisp crest, base melting into the picture
    float inner = smoothstep(-vIn, 1.2, vUp);
    float a     = inner * (1.0 - smoothstep(vH - 1.0, vH + 0.8, vUp)) * smoothstep(0.3, 2.0, vH) * uSnow.a;

    vec2  n    = normalize(vN + vec2(0.0, -0.0001));
    float lit  = 0.75 * clamp(vUp / max(vH, 1.0), 0.0, 1.0) + 0.25 * clamp(dot(n, normalize(vec2(-0.35, -0.95))), 0.0, 1.0);
    vec3  rgb  = mix(uShade, uSnow.rgb, smoothstep(0.0, 1.0, lit));

    // take the hue and the brightness of the scene, so it doesn't glow on a dim photo
    float lum   = dot(vAmb, vec3(0.299, 0.587, 0.114));
    vec3  hue   = clamp(vAmb / max(lum, 0.12), 0.8, 1.22);
    float light = mix(0.68, 1.04, smoothstep(0.0, 0.7, lum));
    rgb         = clamp(rgb * mix(vec3(1.0), hue * light, uAmbient), 0.0, 1.0);

    color = vec4(rgb * a, a); // premultiplied
}
)GLSL"
