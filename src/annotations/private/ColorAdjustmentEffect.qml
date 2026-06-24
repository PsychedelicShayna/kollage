// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

import QtQuick
import org.kde.kquickimageeditor

ShaderEffect {
    required property var source
    // ShaderEffectSource {
    //     sourceItem: wallpaperBlur
    //     live: true
    //     hideSource: true
    //     textureMirroring: ShaderEffectSource.NoMirroring
    // }
    // required property size sourceSize
    required property real gamma
    required property matrix4x4 colorMatrix
    function getColorMatrix(contrastM1P1: real, brightnessM1P1: real): matrix4x4 {
        let factor = contrastM1P1 + 1.0;
        let offset = 0.5 * (1.0 - factor) + brightnessM1P1;
        return Qt.matrix4x4(
            factor, 0.0,    0.0,    0.0,
            0.0,    factor, 0.0,    0.0,
            0.0,    0.0,    factor, 0.0,
            offset, offset, offset, 1.0
        );
    }
    function getGamma(gammaM1P1: real): real {
        if (gammaM1P1 >= 0) {
            return 1.0 + (gammaM1P1 * 9.0); // 1.0 to 10.0
        } else {
            return 1.0 / (1.0 - (gammaM1P1 * 0.9)); // 0.1 to 1.0
        }
    }
    vertexShader: "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustment.vert.qsb"
    fragmentShader: "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustment.frag.qsb"
}
