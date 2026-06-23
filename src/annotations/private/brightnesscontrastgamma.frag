// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#version 440

layout(location = 0) in vec2 texCoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;

    float brightness;
    float contrast;
    float gamma;
};

layout(binding = 1) uniform sampler2D src;

void main() {
    vec4 color = texture(src, texCoord);
    // keep these algorithms in sync with coloradjustment.cpp
    color.rgb += brightness * color.a;
    color.rgb = (color.rgb - 0.5 * color.a) * (1.0 + contrast) + 0.5 * color.a;
    if (abs(gamma) >= 1e-5) { // slightly more than 0
        float exponent = 1.0 / pow(5.0, gamma);
        color.rgb = pow(max(color.rgb, vec3(1e-5)), vec3(exponent)) * color.a;
    }
    fragColor = color * qt_Opacity;
}
