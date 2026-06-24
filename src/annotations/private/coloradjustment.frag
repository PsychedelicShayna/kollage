// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    mat4 colorMatrix;
    float gamma;
};

layout(binding = 1) uniform sampler2D source;

void main() {
    vec4 texColor = texture(source, qt_TexCoord0);

    // Apply brightness and contrast via the 4x4 matrix.
    // We multiply the vec4 color by the matrix.
    // Matrix math handles the RGB channels; we keep original alpha.
    vec4 adjustedColor = colorMatrix * vec4(texColor.rgb, 1.0);

    // Clamp to ensure values stay within valid color bounds
    adjustedColor.rgb = clamp(adjustedColor.rgb, 0.0, 1.0);

    // Apply gamma
    adjustedColor.rgb = pow(adjustedColor.rgb, vec3(gamma));

    fragColor = vec4(adjustedColor.rgb, texColor.a) * qt_Opacity;
}
