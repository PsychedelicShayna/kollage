// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#version 440

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float gammaChange;
};

layout(binding = 1) uniform sampler2D source;

void main() {
    fragColor = texture(source, texCoord);
    // Unmultiply alpha. 0.00390625 == 1/256.
    vec3 adjustedColor = fragColor.rgb / max(0.00390625f, fragColor.a);
    // Apply new gamma.
    adjustedColor = pow(adjustedColor.rgb, vec3(gammaChange));
    // Remultiply alpha.
    fragColor = vec4(adjustedColor * fragColor.a, fragColor.a) * qt_Opacity;
}
