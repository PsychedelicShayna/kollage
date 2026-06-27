// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include "coloradjustment.h"
#include <QDebug>
#include <QImage>
#include <QRgbaFloat16> // component type for Format_RGBA16F
#include <QVector3D>
#include <array>
#include <stdfloat>

namespace ColorAdjustment
{
template<bool Cond, typename If, typename Else>
using IfElse = std::conditional_t<Cond, If, Else>;
static constexpr size_t float32Bits = sizeof(float) << 3;
static constexpr size_t uint8Bits = sizeof(uint8_t) << 3;
static constexpr size_t uint16Bits = sizeof(uint16_t) << 3;
static constexpr uint16_t float16Range01_0 = std::bit_cast<uint16_t>(0.0f16);
static constexpr uint16_t float16Range01_1 = std::bit_cast<uint16_t>(1.0f16);
static constexpr uint16_t float16Range01Diff = float16Range01_1 - float16Range01_0;

enum ExecFlags : uint8_t {
    ApplyNone = 0b00,
    ApplyMatrix = 0b01,
    ApplyGamma = 0b10,
};

template<typename T>
concept LUTChannel = sizeof(T) <= sizeof(uint16_t) && (std::is_arithmetic_v<T> || std::is_same_v<T, qfloat16>);

template<std::underlying_type_t<ExecFlags> flags, LUTChannel Channel_t>
constexpr decltype(auto) makeLookupTable(const QMatrix4x4 &matrix, float gamma) noexcept
{
    constexpr bool isFloat16 = std::is_same_v<Channel_t, qfloat16>;
    using ValueItr = IfElse<isFloat16, uint16_t, Channel_t>;
    constexpr ValueItr max = isFloat16 ? float16Range01Diff : std::numeric_limits<ValueItr>::max();
    constexpr float invMax = 1.0f / max;
    constexpr ValueItr start = isFloat16 ? float16Range01_0 : 0;
    constexpr ValueItr end = (isFloat16 ? float16Range01_1 : max) + 1;
    constexpr size_t tableSize = (isFloat16 ? float16Range01Diff : max) + 1;
    std::array<Channel_t, tableSize> lut{};
    for (ValueItr value = start; value < end; ++value) {
        float v = value * invMax;
        if constexpr (flags & ApplyMatrix) {
            v = std::clamp(matrix.map(QVector3D(v, v, v))[0], 0.0f, 1.0f);
        }
        if constexpr (flags & ApplyGamma) {
            v = std::pow(v, gamma);
        }
        v = std::round(v * max);
        if constexpr (isFloat16) {
            lut[value] = std::bit_cast<qfloat16>(static_cast<ValueItr>(v));
        } else {
            lut[value] = v;
        }
    }
    return lut;
}

template<std::underlying_type_t<ExecFlags> flags, typename Channel_t>
constexpr void exec(Channel_t *data, QSize size, QPixelFormat pf, const QMatrix4x4 &matrix, float gamma) noexcept
{
    if constexpr ((flags & (ApplyMatrix | ApplyGamma)) == 0) {
        return;
    }
    auto [width, height] = size;
    const size_t channelCount = pf.channelCount();
    const size_t totalChannels = width * height * channelCount;
    if (channelCount == 1) {
        if constexpr (LUTChannel<Channel_t>) {
            const auto lut = makeLookupTable<flags, Channel_t>(matrix, gamma);
            for (size_t i = 0; i < totalChannels; ++i) {
                data[i] = lut[data[i]];
            }
        } else {
            static constexpr auto max = std::numeric_limits<Channel_t>::max();
            static constexpr float invMax = 1.0f / max;
            for (size_t i = 0; i < totalChannels; ++i) {
                float color = data[i];
                if constexpr (std::integral<Channel_t>) {
                    color *= invMax;
                }
                if constexpr (flags & ApplyMatrix) {
                    color = std::clamp(matrix.map(QVector3D(color, color, color))[0], 0.0f, 1.0f);
                }
                if constexpr (flags & ApplyGamma) {
                    color = std::pow(data[i], gamma);
                }
                if constexpr (std::integral<Channel_t>) {
                    color = std::round(color * max);
                }
                data[i] = color;
            }
        }
    } else if (channelCount == 4) {
        const size_t alphaOffset = pf.alphaPosition() == QPixelFormat::AtBeginning ? 1 : 0;
        if constexpr (LUTChannel<Channel_t>) {
            const auto lut = makeLookupTable<flags, Channel_t>(matrix, gamma);
            for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
                data[i] = lut[data[i]];
                data[i + 1] = lut[data[i + 1]];
                data[i + 2] = lut[data[i + 2]];
            }
        } else {
            static constexpr Channel_t max = std::numeric_limits<Channel_t>::max();
            static constexpr float invMax = 1.0f / max;
            for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
                auto rgb = QVector3D(data[i], data[i + 1], data[i + 2]);
                if constexpr (std::integral<Channel_t>) {
                    rgb *= invMax;
                }
                if constexpr (flags & ApplyMatrix) {
                    rgb = matrix.map(rgb);
                    rgb[0] = std::clamp(rgb[0], 0.0f, 1.0f);
                    rgb[1] = std::clamp(rgb[1], 0.0f, 1.0f);
                    rgb[2] = std::clamp(rgb[2], 0.0f, 1.0f);
                }
                if constexpr (flags & ApplyGamma) {
                    rgb[0] = std::pow(rgb[0], gamma);
                    rgb[1] = std::pow(rgb[1], gamma);
                    rgb[2] = std::pow(rgb[2], gamma);
                }
                if constexpr (std::integral<Channel_t>) {
                    rgb *= max;
                    rgb[0] = std::round(rgb[0]);
                    rgb[1] = std::round(rgb[1]);
                    rgb[2] = std::round(rgb[2]);
                }
                data[i] = rgb[0];
                data[i + 1] = rgb[1];
                data[i + 2] = rgb[2];
            }
        }
    }
}

template<typename Channel_t>
constexpr void execApply(Channel_t *data, QSize size, QPixelFormat pf, const QMatrix4x4 &matrix, float gamma) noexcept
{
    if (matrix.isIdentity()) {
        if (qFuzzyCompare(gamma, 1.0f)) {
            return exec<ApplyNone>(data, size, pf, matrix, gamma);
        }
        return exec<ApplyGamma>(data, size, pf, matrix, gamma);
    }
    if (qFuzzyCompare(gamma, 1.0f)) {
        return exec<ApplyMatrix>(data, size, pf, matrix, gamma);
    }
    return exec<ApplyMatrix | ApplyGamma>(data, size, pf, matrix, gamma);
}

void adjust(QImage &image, const QMatrix4x4 &matrix, float gamma)
{
    const auto format = image.format();
    const auto pf = image.pixelFormat();
    const auto colorModel = pf.colorModel();
    const bool hasAlpha = image.hasAlphaChannel();
    const bool premultiplied = pf.premultiplied() == QPixelFormat::Premultiplied;
    const size_t channelCount = pf.channelCount();
    // Support for formats that use color tables.
    // These do not have premultiplied alpha.
    if (colorModel == QPixelFormat::Indexed) {
        QList<QRgb> colors = image.colorTable();
        execApply(reinterpret_cast<uint8_t *>(colors.data()), image.size(), QImage::toPixelFormat(QImage::Format_RGB32), matrix, gamma);
        image.setColorTable(colors);
        return;
    }
    const bool alphaAtBeginning = pf.alphaPosition() == QPixelFormat::AtBeginning;
    const bool hasFloats = pf.typeInterpretation() == QPixelFormat::FloatingPoint;
    const size_t bitsPerPixel = pf.bitsPerPixel();
    const size_t bitsPerChannel = bitsPerPixel / channelCount;
    // redSize/greenSize/blueSize are reused fields for non-RGB ColorModels.
    const size_t maxChannelBits = std::max({pf.redSize(), pf.greenSize(), pf.blueSize(), pf.blackSize(), pf.alphaSize()});
    // We don't want to deal with formats that have uneven channel sizes,
    // or that don't have an RGB, Alpha or Grayscale color model,
    // or that have more than 1 channel with premultiplied alpha,
    // or that don't have space for 1 or 4 channels,
    // or that don't have a power of 2 pixel size,
    // or that have more than 32 bits per channel,
    // or that have less than 8 bits per channel
    bool formatChanged = false;
    if (maxChannelBits != bitsPerChannel //
        || (colorModel != QPixelFormat::RGB //
            && colorModel != QPixelFormat::Alpha //
            && colorModel != QPixelFormat::Grayscale) //
        || (channelCount > 1 && premultiplied && hasAlpha) //
        || (channelCount != 1 && channelCount != 4) //
        || !std::has_single_bit(bitsPerPixel) //
        || maxChannelBits > float32Bits //
        || maxChannelBits < uint8Bits) {
        if (hasFloats || maxChannelBits > uint16Bits) {
            if (maxChannelBits == sizeof(qfloat16)) {
                image.convertTo(QImage::Format_RGBA16FPx4);
            } else {
                image.convertTo(QImage::Format_RGBA32FPx4);
            }
        } else if (maxChannelBits > uint8Bits) {
            if (channelCount == 1) {
                image.convertTo(QImage::Format_Grayscale16);
            } else {
                image.convertTo(QImage::Format_RGBA64);
            }
        } else {
            if (channelCount == 1) {
                image.convertTo(QImage::Format_Grayscale8);
            } else {
                image.convertTo(alphaAtBeginning ? QImage::Format_ARGB32 : QImage::Format_RGBA8888);
            }
        }
        formatChanged = true;
    }
    // Lambda scope to block out old variables.
    // Things may have changed because of format conversion.
    [&image, &matrix, gamma] constexpr noexcept {
        const auto size = image.size();
        const auto pf = image.pixelFormat();
        const size_t channelCount = pf.channelCount();
        const size_t bitsPerChannel = pf.bitsPerPixel() / channelCount;
        if (bitsPerChannel == uint8Bits) {
            execApply(reinterpret_cast<uint8_t *>(image.bits()), size, pf, matrix, gamma);
        } else if (bitsPerChannel == uint16Bits) {
            execApply(reinterpret_cast<uint16_t *>(image.bits()), size, pf, matrix, gamma);
        } else if (bitsPerChannel == float32Bits) {
            execApply(reinterpret_cast<float *>(image.bits()), size, pf, matrix, gamma);
        }
    }();
    // back to the original format
    if (formatChanged) {
        image.convertTo(format);
    }
}

} // Namespace
