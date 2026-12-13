/*
 Copyright (c) 2026 Detank2002

 This file is part of ZeroSpades, a fork of OpenSpades.

 OpenSpades is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 OpenSpades is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with OpenSpades.  If not, see <http://www.gnu.org/licenses/>.

 */

// The colour correction inside the scene's own pass, for eyes drawn straight
// into the headset's images (foveated), where no filter can run after the
// scene. The scene pass's second subpass: it reads the multisampled colour the
// first one drew (an input attachment: on a tiled GPU it stays on chip),
// averages its samples, grades that as ColorCorrection.vk.fs does, and writes it
// back to every sample, which the subpass then resolves into the eye.
//
// The same steps and the same push constants as ColorCorrection.vk.fs, but
// for the sharpening, which needs the neighbours (the headset never ran it):
// tint, saturation, (HDR only) ACES, the enhancement smoothstep, all in the
// encoded space. The scene's colour here is linear (the attachment is sRGB, or
// holds linear values), so non-HDR goes through sqrt / square as there.

#version 450

layout(input_attachment_index = 0, set = 0, binding = 0) uniform subpassInputMS sceneColor;

layout(push_constant) uniform Params {
    vec4 tintAndEnhancement;  // xyz = tint, w = enhancement
    vec4 satAndHdr;           // x = saturation, y = useHdr (0 or 1)
    vec4 samples;             // x = the scene's sample count
} pc;

layout(location = 0) in  vec2 texCoord;
layout(location = 0) out vec4 outColor;

vec3 acesToneMapping(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

vec3 srgbToLinear(vec3 c) {
    bvec3 lo = lessThanEqual(c, vec3(0.04045));
    return mix(pow((c + 0.055) / 1.055, vec3(2.4)), c / 12.92, vec3(lo));
}

vec3 linearToSrgb(vec3 c) {
    bvec3 lo = lessThanEqual(c, vec3(0.0031308));
    return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, c * 12.92, vec3(lo));
}

void main() {
    int count = max(int(pc.samples.x + 0.5), 1);
    vec4 sum = vec4(0.0);
    for (int i = 0; i < count; i++)
        sum += subpassLoad(sceneColor, i);
    vec4 scene = sum / float(count);
    vec3 color = max(scene.rgb, 0.0);

    bool useHdr = pc.satAndHdr.y > 0.5;
    color = useHdr ? linearToSrgb(color) : sqrt(color);

    color *= pc.tintAndEnhancement.xyz;

    vec3 gray = vec3(dot(color, vec3(1.0 / 3.0)));
    color = mix(gray, color, pc.satAndHdr.x);

    if (useHdr) {
        vec3 lin = color * color;
        lin = acesToneMapping(lin * 0.8);
        color = sqrt(lin);
    }

    float enhancement = pc.tintAndEnhancement.w;
    color = mix(color, smoothstep(0.0, 1.0, color), enhancement);

    vec3 outRgb = useHdr ? srgbToLinear(color) : color * color;
    if (any(isnan(outRgb)) || any(isinf(outRgb)))
        outRgb = vec3(0.0);
    outColor = vec4(outRgb, scene.a);
}
