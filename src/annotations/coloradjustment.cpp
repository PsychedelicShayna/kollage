// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include "coloradjustment.h"
#include <QColorSpace>
#include <QColorTransform>
#include <QDebug>
#include <QImage>
#include <QRgb>
#include <QVector3D>
#include <array>

namespace ColorAdjustment
{
template<typename T, typename... Ts>
concept IsAnyOf = std::disjunction_v<std::is_same<T, Ts>...>;

template<typename T>
concept ChannelType = IsAnyOf<T, uint8_t, uint16_t, qfloat16, float>;

// It's not worth it to make lookup tables (LUTs) for any channel type larger
// than these. Also not worth it for floating point types because values outside
// of 0.0-1.0 for floating point HDR formats will complicate things immensely.
template<typename T>
concept LUTChannelType = IsAnyOf<T, uint8_t, uint16_t>;

// A struct for sharing channel layout info, designed to facilitate compile time
// code branching.
// In QImage source code, some formats in the QPixelFormat table will have
// QPixelFormat::ByteOrder::CurrentSystemEndian, but that's not a problem.
// The byte order will be resolved to big or little when we need it.
template<ChannelType C_t,
         uint8_t ChannelCount,
         // defaults for 1 channel, must set these with 4 channels
         QPixelFormat::ByteOrder ByteOrder = QPixelFormat::CurrentSystemEndian,
         QPixelFormat::AlphaPosition AlphaPosition = QPixelFormat::AtBeginning>
    requires(ChannelCount == 1 || (ChannelCount == 4 && ByteOrder != QPixelFormat::CurrentSystemEndian))
struct ChannelInfo {
    using Channel_t = C_t;
    static constexpr auto channelCount = ChannelCount;
    static constexpr auto byteOrder = ByteOrder;
    static constexpr auto alphaPosition = AlphaPosition;
    using enum QPixelFormat::AlphaPosition;
    using enum QPixelFormat::ByteOrder;
    // little endian ARGB: BGRA
    // big endian ARGB: ARGB
    // little endian RGBA: ABGR
    // big endian RGBA: RGBA

    static constexpr uint8_t redIndex = byteOrder == LittleEndian
        // A0 ? [ B,G(R)A ] : [ A,B,G(R)]
        ? (alphaPosition == AtBeginning ? 2 : 3)
        // A0 ? [ A(R)G,B ] : [(R)G,B,A ]
        : (alphaPosition == AtBeginning ? 1 : 0);
    static constexpr uint8_t greenIndex = byteOrder == LittleEndian
        // A0 ? [ B(G)R,A ] : [ A,B(G)R ]
        ? (alphaPosition == AtBeginning ? 1 : 2)
        // A0 ? [ A,R(G)B ] : [ R(G)B,A ]
        : (alphaPosition == AtBeginning ? 2 : 1);
    static constexpr uint8_t blueIndex = byteOrder == LittleEndian
        // A0 ? [(B)G,R,A ] : [ A(B)G,R ]
        ? (alphaPosition == AtBeginning ? 0 : 1)
        // A0 ? [ A,R,G(B)] : [ R,G(B)A ]
        : (alphaPosition == AtBeginning ? 3 : 2);
    static constexpr uint8_t alphaIndex = byteOrder == LittleEndian
        // A0 ? [ B,G,R(A)] : [(A)B,G,R ]
        ? (alphaPosition == AtBeginning ? 3 : 0)
        // A0 ? [(A)R,G,B ] : [ R,G,B(A)]
        : (alphaPosition == AtBeginning ? 0 : 3);
    // The logic for green and alpha could be simplified, but leave it as-is
    // because it's more readable this way and it's constexpr anyway.

    struct RGBIndices {
        size_t i = 0;
        size_t r = i + redIndex;
        size_t g = i + greenIndex;
        size_t b = i + blueIndex;
        constexpr RGBIndices &operator+=(size_t add)
        {
            i += add;
            r += add;
            g += add;
            b += add;
            return *this;
        }
    };
    static constexpr RGBIndices rgbIndices{};
};
template<typename T>
concept ChannelInfoType = std::same_as<T, ChannelInfo<typename T::Channel_t, T::channelCount, T::byteOrder, T::alphaPosition>>;

static constexpr size_t uint8Bits = sizeof(uint8_t) << 3;
static constexpr size_t uint16Bits = sizeof(uint16_t) << 3;
static constexpr size_t float32Bits = sizeof(float) << 3;

const QColorTransform &colorSpaceTransform(const std::pair<QColorSpace, QColorSpace> &pair)
{
    // QColorTransforms aren't necessarily cheap to make, so we should cache them.
    static QList<std::tuple<QColorSpace, QColorSpace, QColorTransform>> cache;
    auto it = std::find_if(cache.cbegin(), cache.cend(), [&pair](const auto &tuple) {
        return std::get<0>(tuple) == pair.first && std::get<1>(tuple) == pair.second;
    });
    if (it != cache.cend()) {
        return std::get<QColorTransform>(*it);
    }
    const auto &ref = cache.emplaceBack(pair.first, //
                                        pair.second, //
                                        pair.first.transformationToColorSpace(pair.second));
    return std::get<QColorTransform>(ref);
}

template<LUTChannelType C_t, size_t Size = std::numeric_limits<C_t>::max() + 1>
using LookupTable = std::array<C_t, Size>;

// Make a 1D LUT that should be applied to all channels. Unless you reduce the
// precision, it's not worth it to make a LUT for each channel.
template<LUTChannelType C_t, bool IsAffine, typename LUT = LookupTable<C_t>>
const LUT &makeLookupTable(float redScale, float redTranslation, float redAttenuation, float globalDivisor)
{
    using ValueItr = C_t;
    constexpr ValueItr max = std::numeric_limits<C_t>::max();
    constexpr float invMax = 1.0f / max;
    constexpr ValueItr start = 0;
    constexpr ValueItr end = max + 1;
    auto key = std::make_tuple(redScale, redTranslation, redAttenuation, globalDivisor);
    using Key = decltype(key);
    // Cache the LUTs so we don't do the same calculations twice.
    static QList<std::tuple<Key, LUT>> cache;
    auto it = std::find_if(cache.cbegin(), cache.cend(), [&key](const auto &tuple) {
        return key == std::get<Key>(tuple);
    });
    if (it != cache.cend()) {
        return std::get<LUT>(*it);
    }
    LUT lut{};
    for (ValueItr value = start; value < end; ++value) {
        if constexpr (IsAffine) {
            lut[value] = std::round(std::clamp(value * invMax * redScale + redTranslation, 0.0f, 1.0f) * max);
        } else {
            float v = value * invMax;
            lut[value] = std::round(std::clamp((v * redScale + redTranslation) / (v * redAttenuation + globalDivisor), 0.0f, 1.0f) * max);
        }
    }
    const auto &ref = cache.emplaceBack(std::move(key), std::move(lut));
    return std::get<LUT>(ref);
}

void exec(QImage &image, const QMatrix4x4 &matrix, const QColorSpace &colorSpace)
{
    const auto originalColorSpace = [&image]() -> QColorSpace {
        auto cs = image.colorSpace();
        if (!cs.isValid()) {
            return QColorSpace::SRgb;
        }
        return cs;
    }();
    QList<QRgb> colorTable = image.colorTable();
    const bool isIndexed = !colorTable.empty();
    // Format_Indexed8 has QPixelFormat::IgnoresAlpha even though
    // QImage::hasAlphaChannel can be true for Format_Indexed8.
    // It depends on whether one of the colors has an alpha other than 255.
    // Format_Indexed8 does not use premultiplied alpha.
    const auto format = isIndexed //
        ? (image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32)
        : image.format();
    const auto pixelFormat = QImage::toPixelFormat(format);
    const size_t channelCount = pixelFormat.channelCount();
    const size_t bitsPerChannel = pixelFormat.bitsPerPixel() / channelCount;
    const size_t totalChannels = !colorTable.empty() //
        ? colorTable.size() * channelCount
        : image.width() * image.height() * channelCount;

    auto execLUT = [&]<bool IsAffine, ChannelInfoType Info, LUTChannelType C_t>(std::bool_constant<IsAffine> isAffine, Info info, C_t *data) {
        auto redScale = matrix(0, 0);
        auto redTranslation = matrix(0, 3);
        auto redAttenuation = matrix(3, 0);
        auto globalDivisor = matrix(3, 3);
        const bool useLUT = [&] {
            const auto matrixFlags = matrix.flags();
            // rotation/shear requires using data from other channels.
            if (matrixFlags.testAnyFlags(QMatrix4x4::Rotation2D | QMatrix4x4::Rotation)) {
                return false;
            }
            if constexpr (info.channelCount == 4) {
                // red scale == green scale == blue scale
                bool affineOk = (!matrixFlags.testFlag(QMatrix4x4::Scale) || redScale == matrix(1, 1) == matrix(2, 2))
                    // red translation == green translation == blue translation
                    && (!matrixFlags.testFlag(QMatrix4x4::Translation) || redTranslation == matrix(1, 3) == matrix(2, 3));
                if constexpr (isAffine) {
                    return affineOk;
                } else {
                    // red perspective == green perspective == blue perspective
                    return affineOk && redAttenuation == matrix(3, 1) == matrix(3, 2);
                }
            }
            return true;
        }();
        if (!useLUT) {
            return false;
        }
        const auto &lut = makeLookupTable<C_t, IsAffine>(redScale, redTranslation, redAttenuation, globalDivisor);
        if constexpr (info.channelCount == 4) {
            for (size_t i = 0; i < totalChannels; i += info.channelCount) {
                data[i + info.r] = lut[data[i + info.r]];
                data[i + info.g] = lut[data[i + info.g]];
                data[i + info.b] = lut[data[i + info.b]];
            }
        } else {
            for (size_t i = 0; i < totalChannels; ++i) {
                data[i] = lut[data[i]];
            }
        }
        return true;
    };
    auto execMatrix = [&]<bool IsAffine, ChannelInfoType Info, ChannelType C_t>(std::bool_constant<IsAffine> isAffine, Info info, C_t *data) {
        if constexpr (LUTChannelType<C_t>) {
            if (execLUT(isAffine, info, data)) {
                return;
            }
        }
        static constexpr auto max = [] constexpr {
            if constexpr (std::integral<C_t>) {
                return std::numeric_limits<C_t>::max();
            } else {
                return 1.0f;
            }
        }();
        static constexpr float invMax = [] constexpr {
            if constexpr (std::integral<C_t>) {
                return 1.0f / max;
            } else {
                return 1.0f;
            }
        }();
        if constexpr (info.channelCount == 1) {
            const auto redScale = matrix(0, 0);
            const auto redTranslation = matrix(0, 3);
            const auto redAttenuation = matrix(3, 0);
            const auto globalDivisor = matrix(3, 3);
            for (size_t i = 0; i < totalChannels; ++i) {
                float color = data[i];
                if constexpr (std::integral<C_t>) {
                    color *= invMax;
                }
                if constexpr (isAffine) {
                    color = std::clamp(color * redScale + redTranslation, 0.0f, 1.0f);
                } else {
                    color = std::clamp((color * redScale + redTranslation) / (color * redAttenuation + globalDivisor), 0.0f, 1.0f);
                }
                if constexpr (std::integral<C_t>) {
                    color = std::round(color * max);
                }
                data[i] = color;
            }
        } else if constexpr (info.channelCount == 4) {
            for (size_t i = 0; i < totalChannels; i += info.channelCount) {
                QVector3D channels(data[i + info.r], data[i + info.g], data[i + info.b]);
                if constexpr (std::integral<C_t>) {
                    channels *= invMax;
                }
                channels = matrix.map(channels);
                channels[0] = std::clamp(channels[0], 0.0f, 1.0f);
                channels[1] = std::clamp(channels[1], 0.0f, 1.0f);
                channels[2] = std::clamp(channels[2], 0.0f, 1.0f);
                if constexpr (std::integral<C_t>) {
                    channels *= max;
                    channels[0] = std::round(channels[0]);
                    channels[1] = std::round(channels[1]);
                    channels[2] = std::round(channels[2]);
                }
                data[i + info.r] = channels[0];
                data[i + info.g] = channels[1];
                data[i + info.b] = channels[2];
            }
        }
    };
    auto execChannelInfo = [&]<bool IsAffine, ChannelType C_t>(std::bool_constant<IsAffine> isAffine, C_t *data) {
        const bool alphaAtBeginning = pixelFormat.alphaPosition() == QPixelFormat::AtBeginning;
        if (channelCount == 1) {
            execMatrix(isAffine, ChannelInfo<C_t, 1>{}, data);
        } else if (channelCount == 4) {
            auto execAlphaPos = [&]<QPixelFormat::ByteOrder BO> {
                if (alphaAtBeginning) {
                    execMatrix(isAffine, ChannelInfo<C_t, 4, BO, QPixelFormat::AtBeginning>{}, data);
                } else {
                    execMatrix(isAffine, ChannelInfo<C_t, 4, BO, QPixelFormat::AtEnd>{}, data);
                }
            };
            if (pixelFormat.byteOrder() == QPixelFormat::LittleEndian) {
                execAlphaPos.template operator()<QPixelFormat::LittleEndian>();
            } else {
                execAlphaPos.template operator()<QPixelFormat::BigEndian>();
            }
        }
    };
    auto execChannelType = [&]<bool IsAffine>(std::bool_constant<IsAffine> isAffine) {
        if (!colorTable.empty()) {
            execChannelInfo(isAffine, reinterpret_cast<uint8_t *>(colorTable.data()));
            image.setColorTable(colorTable);
        } else if (bitsPerChannel == uint8Bits) {
            execChannelInfo(isAffine, reinterpret_cast<uint8_t *>(image.bits()));
        } else if (bitsPerChannel == uint16Bits) {
            execChannelInfo(isAffine, reinterpret_cast<uint16_t *>(image.bits()));
        } else if (bitsPerChannel == float32Bits) {
            execChannelInfo(isAffine, reinterpret_cast<float *>(image.bits()));
        }
    };
    QColorSpace linearColorSpace;
    if (!matrix.isIdentity()) {
        linearColorSpace = originalColorSpace.withTransferFunction(QColorSpace::TransferFunction::Linear);
        // applyColorTransform handles image data and color tables
        image.applyColorTransform(colorSpaceTransform({originalColorSpace, linearColorSpace}));
        image.setColorSpace(linearColorSpace);
        if (matrix.isAffine()) {
            execChannelType(std::bool_constant<true>{});
        } else {
            execChannelType(std::bool_constant<false>{});
        }
    }
    if (colorSpace.isValid() && originalColorSpace != colorSpace) {
        const auto &currentColorSpace = linearColorSpace.isValid() ? linearColorSpace : originalColorSpace;
        image.applyColorTransform(colorSpaceTransform({currentColorSpace, colorSpace}));
        image.setColorSpace(colorSpace);
    } else if (linearColorSpace.isValid() && originalColorSpace != linearColorSpace) {
        image.applyColorTransform(colorSpaceTransform({linearColorSpace, originalColorSpace}));
        image.setColorSpace(originalColorSpace);
    }
};

void adjust(QImage &image, const QMatrix4x4 &matrix, const QColorSpace colorSpace)
{
    const bool applyMatrix = !matrix.isIdentity();
    const bool applyColorSpace = !image.isNull() && colorSpace.isValid() && image.colorSpace() != colorSpace;
    if (!applyMatrix && !applyColorSpace) {
        return;
    }
    const auto originalFormat = image.format();
    const auto pf = image.pixelFormat();
    const auto colorModel = pf.colorModel();
    // Support for formats that use color tables.
    if (colorModel == QPixelFormat::Indexed) {
        exec(image, matrix, colorSpace);
        return;
    }
    // Has an image data format that is easy to use.
    const bool hasEasyFormat = [&] {
        // If we're not using the matrix, we don't need to worry.
        if (!applyMatrix) {
            return true;
        }
        // Efficient formats for use with QImage::applyColorTransform
        switch (originalFormat) {
        case QImage::Format_Grayscale8:
        case QImage::Format_Grayscale16:
        case QImage::Format_RGB32:
        case QImage::Format_ARGB32:
        case QImage::Format_RGBX64:
        case QImage::Format_RGBA64:
        case QImage::Format_RGBX32FPx4:
        case QImage::Format_RGBA32FPx4:
            return true;
        // QImage::applyColorTransform can't use these directly.
        // It automatically converts to another format, then converts back.
        // We do the conversion ourself first so that we don't go back and forth
        // when applying linear colorspace followed by the final colorspace.
        case QImage::Format_RGBX8888:
        case QImage::Format_RGBA8888:
        case QImage::Format_Alpha8:
            return !applyColorSpace;
        // I'm not sure how CMYK should be handled and you can't save that
        // format anyway, so don't use it.
        // Premultiplied alpha complicates the matrix math, so don't use it.
        default:
            return false;
            break;
        }
    }();
    if (!hasEasyFormat) {
        const size_t channelCount = pf.channelCount();
        // redSize/greenSize/blueSize are reused fields for non-RGB ColorModels.
        const size_t maxChannelBits = std::max({pf.redSize(), pf.greenSize(), pf.blueSize(), pf.blackSize(), pf.alphaSize()});
        const bool hasAlpha = image.hasAlphaChannel();
        const bool hasFloats = pf.typeInterpretation() == QPixelFormat::FloatingPoint;
        if (hasFloats || maxChannelBits > uint16Bits) {
            image.convertTo(hasAlpha ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBX32FPx4);
        } else if (maxChannelBits > uint8Bits) {
            if (channelCount == 1) {
                image.convertTo(QImage::Format_Grayscale16);
            } else {
                image.convertTo(hasAlpha ? QImage::Format_RGBA64 : QImage::Format_RGBX64);
            }
        } else {
            if (channelCount == 1) {
                image.convertTo(QImage::Format_Grayscale8);
            } else {
                image.convertTo(hasAlpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
            }
        }
    }
    exec(image, matrix, colorSpace);
    // back to the original format
    if (image.format() != originalFormat) {
        image.convertTo(originalFormat);
    }
}

} // Namespace
