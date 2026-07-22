// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#version 440

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float originalGamma;
    float gammaChange;
    mat4 rgbMatrix;
};

layout(binding = 1) uniform sampler2D source;

void main() {
    fragColor = texture(source, texCoord);
    // Unmultiply alpha. 0.00390625 == 1/256.
    // We need a vec4 with alpha=1.0 to multiply with a mat4.
    vec4 adjustedColor = vec4(fragColor.rgb / max(fragColor.a, 0.00390625f), 1.0f);
    // Remove original gamma.
    adjustedColor.rgb = pow(adjustedColor.rgb, vec3(originalGamma));
    // Apply matrix.
    adjustedColor = rgbMatrix * adjustedColor;
    // Clamp to ensure values stay within valid color bounds.
    adjustedColor.rgb = clamp(adjustedColor.rgb, 0.0f, 1.0f);
    // Apply new gamma.
    adjustedColor.rgb = pow(adjustedColor.rgb, vec3(gammaChange));
    // Remultiply alpha.
    fragColor = vec4(adjustedColor.rgb * fragColor.a, fragColor.a) * qt_Opacity;
}
