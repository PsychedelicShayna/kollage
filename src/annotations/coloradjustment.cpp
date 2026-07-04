// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include "coloradjustment.h"
#include <QColorSpace>
#include <QColorTransform>
#include <QDebug>
#include <QImage>
#include <QRgb>
#include <QRgba64>
#include <QRgbaFloat>
#include <QVector3D>
#include <array>
#include <stdfloat>

namespace ColorAdjustment
{
template<typename T, typename... Ts>
concept IsAnyOf = std::disjunction_v<std::is_same<T, Ts>...>;

template<typename T>
concept ChannelType = IsAnyOf<T, uint8_t, uint16_t, qfloat16, float>;

template<bool Cond, typename If, typename Else>
using IfElse = std::conditional_t<Cond, If, Else>;
static constexpr size_t float32Bits = sizeof(float) << 3;
static constexpr size_t uint8Bits = sizeof(uint8_t) << 3;
static constexpr size_t uint16Bits = sizeof(uint16_t) << 3;
static constexpr uint16_t float16Range01_0 = std::bit_cast<uint16_t>(0.0f16);
static constexpr uint16_t float16Range01_1 = std::bit_cast<uint16_t>(1.0f16);
static constexpr uint16_t float16Range01Diff = float16Range01_1 - float16Range01_0;

enum ApplyFlag : uint8_t {
    Apply_None = 0,
    Apply_Matrix = 1,
    Apply_Gamma = 1 << 1,
    Apply_ColorSpace = 1 << 2,
    Apply_Matrix_Gamma = Apply_Matrix | Apply_Gamma,
    Apply_Matrix_ColorSpace = Apply_Matrix | Apply_ColorSpace,
    Apply_Gamma_ColorSpace = Apply_Gamma | Apply_ColorSpace,
    Apply_All = Apply_Matrix | Apply_Gamma | Apply_Gamma,
};
using ApplyFlags = std::underlying_type_t<ApplyFlag>;

template<typename T>
concept LUTChannelType = ChannelType<T> && sizeof(T) <= sizeof(uint16_t);

template<ApplyFlags flags, LUTChannelType C_t>
inline decltype(auto) makeLookupTable(const QMatrix4x4 &matrix, float gamma) noexcept
{
    constexpr bool isFloat16 = std::same_as<C_t, qfloat16>;
    using ValueItr = IfElse<isFloat16, uint16_t, C_t>;
    constexpr ValueItr max = isFloat16 ? float16Range01Diff : std::numeric_limits<ValueItr>::max();
    constexpr float invMax = 1.0f / max;
    constexpr ValueItr start = isFloat16 ? float16Range01_0 : 0;
    constexpr ValueItr end = (isFloat16 ? float16Range01_1 : max) + 1;
    constexpr size_t tableSize = (isFloat16 ? float16Range01Diff : max) + 1;
    std::array<C_t, tableSize> lut{};
    for (ValueItr value = start; value < end; ++value) {
        float v = value * invMax;
        if constexpr (flags & Apply_Matrix) {
            v = std::clamp(matrix.map(QVector3D(v, v, v))[0], 0.0f, 1.0f);
        }
        if constexpr (flags & Apply_Gamma) {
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

void exec(QImage &image, const QMatrix4x4 &matrix, float gamma, std::span<QRgb> colorTable = {}) {
    using TransferFunction = QColorSpace::TransferFunction;
    const auto format = !colorTable.empty() ? QImage::Format_RGB32 : image.format();
    const auto pixelFormat = QImage::toPixelFormat(format);
    const size_t channelCount = pixelFormat.channelCount();
    const size_t bitsPerChannel = pixelFormat.bitsPerPixel() / channelCount;
    const size_t totalChannels = !colorTable.empty() //
        ? colorTable.size() * channelCount
        : image.width() * image.height() * channelCount;
    const auto fromColorSpace = image.colorSpace();
    auto toColorSpace = fromColorSpace.withTransferFunction(TransferFunction::Linear);
    toColorSpace = toColorSpace.withTransferFunction(TransferFunction::Gamma, gamma);
    // cache of all previously generated color space transformations.
    using ColorTransformCache = QHash<QColorSpace, // original
                                      QColorTransform>; // to linear
    static ColorTransformCache colorTransformCache;
    const QColorTransform &colorTransform = [&] {
        auto it = colorTransformCache.constFind(colorSpace);
        if (it != colorTransformCache.cend()) {
            return it.value();
        }
        return colorTransformCache[colorSpace] = colorSpace.transformationToColorSpace(linearColorSpace);
    }();
    auto execAdjustment = [&]<ApplyFlags flags, ChannelType C_t>(C_t *data)
    {
        if constexpr (flags == Apply_None) {
            return;
        }
        if (channelCount == 1) {
            if constexpr (LUTChannelType<C_t>) {
                const auto lut = makeLookupTable<flags, C_t>(matrix, gamma);
                for (size_t i = 0; i < totalChannels; ++i) {
                    data[i] = lut[data[i]];
                }
            } else {
                static constexpr auto max = std::numeric_limits<C_t>::max();
                static constexpr float invMax = 1.0f / max;
                for (size_t i = 0; i < totalChannels; ++i) {
                    float color = data[i];
                    if constexpr (std::integral<C_t>) {
                        color *= invMax;
                    }
                    if constexpr (flags & Apply_Matrix) {
                        color = std::clamp(matrix.map(QVector3D(color, color, color))[0], 0.0f, 1.0f);
                    }
                    if constexpr (flags & Apply_Gamma) {
                        color = std::pow(data[i], gamma);
                    }
                    if constexpr (std::integral<C_t>) {
                        color = std::round(color * max);
                    }
                    data[i] = color;
                }
            }
        } else if (channelCount == 4) {
            const size_t alphaOffset = pixelFormat.alphaPosition() == QPixelFormat::AtBeginning ? 1 : 0;
            if constexpr (LUTChannelType<C_t>) {
                const auto lut = makeLookupTable<flags, C_t>(matrix, gamma);
                for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
                    data[i] = lut[data[i]];
                    data[i + 1] = lut[data[i + 1]];
                    data[i + 2] = lut[data[i + 2]];
                }
            } else {
                static constexpr C_t max = std::numeric_limits<C_t>::max();
                static constexpr float invMax = 1.0f / max;
                for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
                    auto rgb = QVector3D(data[i], data[i + 1], data[i + 2]);
                    if constexpr (std::integral<C_t>) {
                        rgb *= invMax;
                    }
                    if constexpr (flags & Apply_Matrix) {
                        rgb = matrix.map(rgb);
                        rgb[0] = std::clamp(rgb[0], 0.0f, 1.0f);
                        rgb[1] = std::clamp(rgb[1], 0.0f, 1.0f);
                        rgb[2] = std::clamp(rgb[2], 0.0f, 1.0f);
                    }
                    if constexpr (flags & Apply_Gamma) {
                        rgb[0] = std::pow(rgb[0], gamma);
                        rgb[1] = std::pow(rgb[1], gamma);
                        rgb[2] = std::pow(rgb[2], gamma);
                    }
                    if constexpr (std::integral<C_t>) {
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
    };
    auto execApply = [&]<ChannelType C_t>(C_t *data) {
        const bool applyMatrix = !matrix.isIdentity();
        const bool applyGamma = !qFuzzyCompare(gamma, 1.0f);
        const bool applyColorSpace = !colorTransform.isIdentity();
        if (applyMatrix && applyGamma && applyColorSpace) {
            return execAdjustment.template operator()<Apply_All>(data);
        } else if (applyMatrix && applyGamma) {
            return execAdjustment.template operator()<Apply_Matrix_Gamma>(data);
        } else if (applyMatrix && applyColorSpace) {
            return execAdjustment.template operator()<Apply_Matrix_ColorSpace>(data);
        } else if (applyGamma && applyColorSpace) {
            return execAdjustment.template operator()<Apply_Gamma_ColorSpace>(data);
        } else if (applyMatrix) {
            return execAdjustment.template operator()<Apply_Matrix>(data);
        } else if (applyGamma) {
            return execAdjustment.template operator()<Apply_Gamma>(data);
        }
    };
    if (!colorTable.empty()) {
        execApply(reinterpret_cast<uint8_t *>(colorTable.data()));
    } else if (bitsPerChannel == uint8Bits) {
        execApply(reinterpret_cast<uint8_t *>(image.bits()));
    } else if (bitsPerChannel == uint16Bits) {
        execApply(reinterpret_cast<uint16_t *>(image.bits()));
    } else if (bitsPerChannel == float32Bits) {
        execApply(reinterpret_cast<float *>(image.bits()));
    }
};

void adjust(QImage &image, const QMatrix4x4 &matrix, float gamma)
{
    if (image.format() == QImage::Format_Invalid || (matrix.isIdentity() && qFuzzyCompare(gamma, 1.0f))) {
        return;
    }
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
        exec(image, matrix, gamma, colors);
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
    exec(image, matrix, gamma);
    // back to the original format
    if (formatChanged) {
        image.convertTo(format);
    }
}

} // Namespace
