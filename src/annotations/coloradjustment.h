// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include <QObject>
#include <QImage>
#include <QMatrix4x4>
#include <qqmlregistration.h>


namespace ColorAdjustment
{

class ColorProfile : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(qreal brightness READ brightness WRITE setBrightness NOTIFY profileChanged)
    Q_PROPERTY(qreal contrast READ contrast WRITE setContrast NOTIFY profileChanged)
    Q_PROPERTY(qreal gamma READ gamma WRITE setGamma NOTIFY profileChanged)

    // These are the processed outputs your shader will read
    Q_PROPERTY(QMatrix4x4 colorMatrix READ colorMatrix NOTIFY profileChanged)
    Q_PROPERTY(float shaderGamma READ shaderGamma NOTIFY profileChanged)

public:
    explicit ColorProfile(QObject *parent = nullptr) : QObject(parent) {}

    // Getters for Sliders
    qreal brightness() const { return m_brightness; }
    qreal contrast() const { return m_contrast; }
    qreal gamma() const { return m_gamma; }

    // Processed Outputs for Shader
    QMatrix4x4 colorMatrix() const {
        float factor = m_contrast + 1.0f;
        float offset = 0.5f * (1.0f - factor) + m_brightness;

        // QMatrix4x4 constructor takes arguments in row-major order:
        // QMatrix4x4(m11, m12, m13, m14, ...)
        return QMatrix4x4(
            factor, 0.0f,   0.0f,   0.0f,
            0.0f,   factor, 0.0f,   0.0f,
            0.0f,   0.0f,   factor, 0.0f,
            offset, offset, offset, 1.0f
        );
    }

    float shaderGamma() const {
        if (m_gamma >= 0.0f) {
            return 1.0f + (m_gamma * 9.0f); // Maps 0 to 1 -> 1 to 10
        } else {
            return 1.0f / (1.0f - (m_gamma * 0.9f)); // Maps -1 to 0 -> 0.1 to 1
        }
    }

public Q_SLOTS:
    void setBrightness(qreal b) {
        if (qFuzzyCompare(m_brightness, b)) return;
        m_brightness = b;
        Q_EMIT profileChanged();
    }
    void setContrast(qreal c) {
        if (qFuzzyCompare(m_contrast, c)) return;
        m_contrast = c;
        Q_EMIT profileChanged();
    }
    void setGamma(qreal g) {
        if (qFuzzyCompare(m_gamma, g)) return;
        m_gamma = g;
        Q_EMIT profileChanged();
    }

Q_SIGNALS:
    void profileChanged();

private:
    qreal m_brightness = 0.0; // Range: -1 to 1
    qreal m_contrast = 0.0;   // Range: -1 to 1
    qreal m_gamma = 0.0;      // Range: -1 to 1
};


class ColorMatrix : public QMatrix4x4
{
public:
    // Inherit all constructors from QVector3D
    using QMatrix4x4::QMatrix4x4;
    // Implicit conversion from a standard QVector3D
    constexpr ColorMatrix(const QMatrix4x4 &other) noexcept
        : QMatrix4x4(other)
    {
    }

    [[nodiscard]] constexpr float brightness() const noexcept
    {
        return 0;//x();
    }
    constexpr void setBrightness(float b) noexcept
    {
        //setX(b);
    }

    [[nodiscard]] constexpr float contrast() const noexcept
    {
        return 0;//y();
    }
    constexpr void setContrast(float c) noexcept
    {
        //setY(c);
    }

    [[nodiscard]] constexpr float gamma() const noexcept
    {
        return 0;//z();
    }
    constexpr void setGamma(float g) noexcept
    {
        //setZ(g);
    }
};


// Brightness and contrast range from -1.0 to +1.0.
// Gamma technically doesn't have a set range, but -1.0 to +1.0 is good.
void adjust(QImage &image, const QMatrix4x4 &bcg, float gamma = 1.0f);
}
