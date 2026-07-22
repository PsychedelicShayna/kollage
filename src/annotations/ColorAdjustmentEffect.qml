// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

import QtQuick
import org.kde.kquickimageeditor

Item {
    id: root
    /*!
    \brief Graphical source for the effect
    */
    required property var source
    /*!
    \brief QQuickColorSpaceValueType or object with the same properties
    */
    required property var sourceColorSpace
    /*!
    \brief QQuickColorSpaceValueType or object with the same properties
    */
    property var targetColorSpace: undefined
    /*!
    \brief Matrix for color transformations.
    The 3x3 area from \c{m11} to \c{m33} is for RGB scale and rotation/shear.
    \c{m41}, \c{m42} and \c{m43} are for RGB translation.
    \c{m14}, \c{m24} and \c{m34} are for RGB attenuation.
    \c{m44} is a global divisor.
    */
    property matrix4x4 colorMatrix: Qt.matrix4x4()

    /*!
    \qmlmethod var ColorAdjustmentEffect::newColorSpace(...overrides)

    \brief Get a new JavaScript object with all the properties of a QQuickColorSpaceValueType.

    May be necessary when using read-only properties to get a QColorSpace that
    will be modified.

    QQuickColorSpaceValueType is an anonymous type for QColorSpace in QML. Even
    though it was added as public QML API in 2020, there isn't any documentation
    for it. You can read \c{qtdeclarative/src/quick/util/qquickvaluetypes_p.h}
    and \c{qtdeclarative/src/quick/util/qquickvaluetypes.cpp} to learn about it.
    There isn't a lot to learn because all it does is hold basic colorspace info.

    \a{overrides} An optional parameter that can be used to override values from
    \c{sourceColorSpace} by passing in objects with properties. For example,
    the snippet below overrides the \c{transferFunction} and \c{gamma} properties:
    \qml
    targetColorSpace: {
        // The gamma property will be ignored if you don't set transferFunction to Gamma.
        let overrides = {"transferFunction": ColorSpace.TransferFunction.Gamma, "gamma": 1.8};
        let cs = newColorSpace(overrides);
        // The other properties will be ignored if namedColorSpace is set.
        delete cs.namedColorSpace;
        return cs;
    }
    \endqml
    */
    function newColorSpace(...overrides) {
        let cs = Object.assign({}, sourceColorSpace, ...overrides);
        // Fix up the QColorSpace::gamma float so 2.31 isn't stored as 2.3099...
        cs.gamma = Math.fround((cs.gamma + Number.EPSILON) * 100000000) / 100000000;
        // Delete namedColorSpace if it's unknown. Otherwise, the QColorSpace
        // constructor used by QQuickColorSpaceValueType::create will give an
        // invalid QColorSpace.
        if (cs.namedColorSpace === ColorSpace.NamedColorSpace.Unknown) {
            delete cs.namedColorSpace;
        }
        return cs;
    }

    /*!
    \qmlmethod matrix4x4 ColorAdjustmentEffect::brightnessMatrix(real brightness)

    \brief Get a matrix4x4 with a brightness transformation.

    If you have an existing matrix you want to modify, multiply it with this
    matrix. The order in which you multiply matters.

    In QML, \c{brightnessMatrix.times(otherMatrix)} will apply an absolute
    brightness change to the other matrix, except it will still be multiplied
    by the other matrix's global divisor (QML: \c {matrix.m44}, C++: \c{matrix(3,3)}).
    \c{otherMatrix.times(brightnessMatrix)} will apply a brightness change that
    is affected by the other matrix's existing scale, rotation and perspective
    operations, but not the other matrix's global divisor. Read the C++ code
    of \c{QMatrix4x4 operator*(const QMatrix4x4& m1, const QMatrix4x4& m2)}
    to understand all the details. In QML, \c{m1.times(m2)} uses matrices in
    the same order as \c{QMatrix4x4 operator*(m1, m2)}.

    \a brightness An absolute brightness offset. You typically wouldn't use
    values outside of [0,1] so that you don't stray outside the range of
    valid color values, but there is nothing stopping you from doing so. The
    range is not clamped because the brightness change may be combined with
    scale/rotation/perspective operations. Either way, you will need to clamp
    color channel values unless you are using a floating point image format
    where values outside of [0,1] are valid.
    */
    function brightnessMatrix(brightness: real): matrix4x4 {
        if (!Number.isFinite(brightness) || Utils.fuzzyIsNullFloat32(brightness)) {
            return Qt.matrix4x4();
        }
        let m = Qt.matrix4x4();
        // Will be affected by existing scale/rotation/perspective operations
        m.translate(Qt.vector3d(brightness, brightness, brightness));
        return m;
    }

    /*!
    \qmlmethod matrix4x4 ColorAdjustmentEffect::contrastMatrix(real contrast)

    \brief Get a matrix4x4 with a contrast transformation.

    If you have an existing matrix you want to modify, multiply it with this
    matrix. The order in which you multiply matters in much the same way as
    \l{ColorAdjustmentEffect::brightnessMatrix}{brightnessMatrix} for translations
    caused by the contrast change. Either way, the scales of this matrix and
    another matrix will be multiplied with each other. If there are rotation
    and perspective operations in the other matrix, those will affect the scales
    from this matrix. Read the C++ code of \c{QMatrix4x4 operator*(m1, m2)}
    to understand all the details.

    \a{contrast} A multiplier and offset that changes contrast.
    A typical value range might be [0,2] or [0,4], but there is nothing stopping
    you from using values outside that range. A value of 1 will do nothing.
    Values greater than 1 increase contrast. Values less than 1 decrease contrast.
    Values greater than 1 may technically be able to change contrast up to the
    maximum value of a floating point number, but you probably won't notice any
    difference with values greater than 55.5. Values less than 0 will give the
    same result as 0.
    */
    function contrastMatrix(contrast: real): matrix4x4 {
        if (!Number.isFinite(contrast) || Utils.fuzzyCompareFloat32(contrast, 1)) {
            return Qt.matrix4x4();
        }
        let factor = contrast;
        let offset = 1.0 - factor;
        // Will be affected by existing scale/rotation/perspective operations,
        // so translate before scaling.
        let m = Qt.matrix4x4();
        m.translate(Qt.vector3d(offset, offset, offset));
        m.scale(factor);
        return m;
    }

    /*!
    \qmlmethod matrix4x4 ColorAdjustmentEffect::saturationMatrix(real saturation)

    \brief Get a matrix4x4 with a saturation transformation.

    If you have an existing matrix you want to modify, multiply it with this
    matrix. The order in which you multiply matters in much the same way as
    \l{ColorAdjustmentEffect::contrastMatrix}{contrastMatrix}. Read the C++ code
    of \c{QMatrix4x4 operator*(m1, m2)} to understand all the details.

    \a{saturation} A multiplier that changes saturation.
    A typical value range might be [0,2] or [0,4], but there is nothing stopping
    you from using values outside that range. A value of 1 will do nothing.
    Values greater than 1 increase saturation. Values less than 1 decrease saturation.
    Values greater than 1 may technically be able to change saturation up to the
    maximum value of a floating point number, but you probably won't notice any
    difference with values greater than 50. Values less than 0 will invert the
    colors and apply saturation to the inverted colors.
    */
    function saturationMatrix(saturation: real): matrix4x4 {
        if (!Number.isFinite(saturation) || Utils.fuzzyCompareFloat32(saturation, 1)) {
            return Qt.matrix4x4();
        }
        let eye = Qt.vector3d(0, 0, 0);
        let center = Qt.vector3d(1, 1, 1);
        // At least one of `up` needs to be 1.
        // At least one other of `up` needs to be 0.
        let up = Qt.vector3d(0, 0, 1);
        let lookAtMat = Qt.matrix4x4();
        // Look along the grayscale axis.
        lookAtMat.lookAt(eye, center, up);
        // If you don't transpose or invert, the colors will be wrong.
        let m = lookAtMat.transposed();
        // Scale grayness.
        m.scale(saturation, saturation, 1);
        // Go back to RGB.
        m = m.times(lookAtMat);
        return m;
    }

    ShaderEffect {
        id: effect
        readonly property alias source: root.source
        readonly property alias colorMatrix: root.colorMatrix
        readonly property real sourceGamma: {
            const g = root.sourceColorSpace?.gamma ?? 2.31;
            if (Number.isFinite(g) && !Utils.fuzzyIsNullFloat32(g)) {
                return g;
            }
            // Fallback to sRGB gamma to avoid using 0 or a non-finite value
            return 2.31;
        }
        readonly property real targetGamma: {
            const g = root.targetColorSpace?.gamma ?? sourceGamma;
            if (Number.isFinite(g) && !Utils.fuzzyIsNullFloat32(g)) {
                return g;
            }
            // Fallback to sRGB gamma to avoid using 0 or a non-finite value
            return 2.31;
        }
        readonly property matrix4x4 identityMatrix: Qt.matrix4x4()
        readonly property bool useMatrix: !colorMatrix.fuzzyEquals(identityMatrix)
        readonly property real gammaChange: useMatrix ? 1.0 / targetGamma : 1.0 / (targetGamma / sourceGamma)
        readonly property bool useGamma: !Utils.fuzzyCompareFloat32(gammaChange, 1.0)

        vertexShader: {
            if (useMatrix) { // also transforms gamma
                return "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustmentmatrix.vert.qsb";
            }
            if (useGamma) {
                return "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustmentgamma.vert.qsb";
            }
            return "";
        }
        fragmentShader: {
            if (useMatrix) { // also transforms gamma
                return "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustmentmatrix.frag.qsb";
            }
            if (useGamma) {
                return "qrc:/qt/qml/org/kde/kquickimageeditor/private/coloradjustmentgamma.frag.qsb";
            }
            return "";
        }
    }
}
