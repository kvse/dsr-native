#version 450
// The full-size plane writes only where water is visible. At half resolution,
// alpha is zero on the copied shore/character and one on shaded water.
layout(set=1, binding=32) uniform sampler2D surface;
layout(set=1, binding=33) uniform sampler2D beforePlane;
layout(set=1, binding=34) uniform sampler2D afterPlane;
layout(location=0) out vec4 color;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (texelFetch(afterPlane, pixel, 0).r >= texelFetch(beforePlane, pixel, 0).r) discard;
    ivec2 size = textureSize(surface, 0);
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(afterPlane, 0));
    vec2 p = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(p));
    vec2 f = fract(p);
    vec4 sum = vec4(0.0);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            vec4 s = texelFetch(surface, clamp(base + ivec2(x,y), ivec2(0), size-1), 0);
            float w = (x == 0 ? 1.0-f.x : f.x) * (y == 0 ? 1.0-f.y : f.y);
            sum += vec4(s.rgb, 1.0) * (w * s.a);
        }
    }
    // A narrow strip can miss all four samples. Only search locally.
    if (sum.a == 0.0) {
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec4 s = texelFetch(surface, clamp(ivec2(p+0.5)+ivec2(x,y), ivec2(0), size-1), 0);
                sum += vec4(s.rgb, 1.0) * s.a;
            }
        if (sum.a == 0.0) discard;
    }
    color = vec4(sum.rgb / sum.a, 1.0);
}
