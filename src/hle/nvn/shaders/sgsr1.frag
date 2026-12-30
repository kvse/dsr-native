// Snapdragon Game Super Resolution 1 (SGSR), adapted from Qualcomm's sgsr/v1/include/glsl/sgsr1_shader_mobile.frag
// (github.com/SnapdragonStudios/snapdragon-gsr, d926f07), RGBA mode with its default threshold and sharpness.
//   Copyright (c) 2025, Qualcomm Innovation Center, Inc. All rights reserved.
//   SPDX-License-Identifier: BSD-3-Clause
// See third_party/sgsr1/LICENSE.txt. Changed: Vulkan inputs, the position from gl_FragCoord, unused modes left out.
//
// Upscaling and sharpening in one pass. The picture is enlarged bilinearly, and where the green of the nearest texels
// differs enough, a 12-tap Lanczos-like filter on green corrects the colour.
#version 450
// Half precision like FSR 1's shaders (mediump = RelaxedPrecision), positions stay highp.
// Built a second time with -DFSR_FULL_PRECISION (settings.txt fsr_half = 0).
#ifndef FSR_FULL_PRECISION
precision mediump float;
#define SGSR_SAMPLER mediump sampler2D
#else
#define SGSR_SAMPLER sampler2D
#endif

const float kEdgeThreshold = 8.0 / 255.0;
const float kEdgeSharpness = 2.0;

layout(set = 0, binding = 0) uniform SGSR_SAMPLER uTex;
layout(push_constant) uniform PC {
    highp vec4 src;  // 1 / width, 1 / height, width, height of the source
    highp vec4 dst;  // 1 / width, 1 / height of the output
} pc;
layout(location = 0) out vec4 outColor;

float fastLanczos2(float x) {
    float wA = x - 4.0;
    float wB = x * wA - wA;
    wA *= wA;
    return wB * wA;
}

vec2 weightY(float dx, float dy, float c, float std) {
    float x = (dx * dx + dy * dy) * 0.55 + clamp(abs(c) * std, 0.0, 1.0);
    float w = fastLanczos2(x);
    return vec2(w, w * c);
}

void main() {
    highp vec2 uv = gl_FragCoord.xy * pc.dst.xy;
    vec3 color = textureLod(uTex, uv, 0.0).rgb;

    highp vec2 imgCoord = uv * pc.src.zw + vec2(-0.5, 0.5);
    highp vec2 imgCoordPixel = floor(imgCoord);
    highp vec2 coord = imgCoordPixel * pc.src.xy;
    vec2 pl = imgCoord - imgCoordPixel;
    vec4 left = textureGather(uTex, coord, 1);

    float edgeVote = abs(left.z - left.y) + abs(color.g - left.y) + abs(color.g - left.z);
    if (edgeVote > kEdgeThreshold) {
        coord.x += pc.src.x;
        vec4 right = textureGather(uTex, coord + vec2(pc.src.x, 0.0), 1);
        vec4 upDown;
        upDown.xy = textureGather(uTex, coord + vec2(0.0, -pc.src.y), 1).wz;
        upDown.zw = textureGather(uTex, coord + vec2(0.0, pc.src.y), 1).yx;

        float mean = (left.y + left.z + right.x + right.w) * 0.25;
        left -= vec4(mean);
        right -= vec4(mean);
        upDown -= vec4(mean);
        float centre = color.g - mean;

        float sum = dot(abs(left), vec4(1.0)) + dot(abs(right), vec4(1.0)) + dot(abs(upDown), vec4(1.0));
        float std = 2.181818 / sum;

        vec2 aWY = weightY(pl.x, pl.y + 1.0, upDown.x, std);
        aWY += weightY(pl.x - 1.0, pl.y + 1.0, upDown.y, std);
        aWY += weightY(pl.x - 1.0, pl.y - 2.0, upDown.z, std);
        aWY += weightY(pl.x, pl.y - 2.0, upDown.w, std);
        aWY += weightY(pl.x + 1.0, pl.y - 1.0, left.x, std);
        aWY += weightY(pl.x, pl.y - 1.0, left.y, std);
        aWY += weightY(pl.x, pl.y, left.z, std);
        aWY += weightY(pl.x + 1.0, pl.y, left.w, std);
        aWY += weightY(pl.x - 1.0, pl.y - 1.0, right.x, std);
        aWY += weightY(pl.x - 2.0, pl.y - 1.0, right.y, std);
        aWY += weightY(pl.x - 2.0, pl.y, right.z, std);
        aWY += weightY(pl.x - 1.0, pl.y, right.w, std);

        float finalY = aWY.y / aWY.x;
        float maxY = max(max(left.y, left.z), max(right.x, right.w));
        float minY = min(min(left.y, left.z), min(right.x, right.w));
        finalY = clamp(kEdgeSharpness * finalY, minY, maxY);

        // Smooth high-contrast input.
        float deltaY = clamp(finalY - centre, -23.0 / 255.0, 23.0 / 255.0);
        color = clamp(color + deltaY, 0.0, 1.0);
    }
    outColor = vec4(color, 1.0);
}
