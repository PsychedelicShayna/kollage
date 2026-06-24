/*
 * SPDX-FileCopyrightText: 2004 Aurélien Gâteau <agateau@kde.org>
 * SPDX-FileCopyrightText: 2022 Ilya Pominov <ipominov@astralinux.ru>
 * SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "coloradjustment.h"
#include <QDebug>
#include <QRgbaFloat16> // component type for Format_RGBA16F
#include <QImage>
#include <QVector3D>
#include <array>

namespace ColorAdjustment
{
template<typename T>
concept ChannelReqs = std::is_same_v<T, uint8_t> || std::is_same_v<T, uint16_t> || std::is_same_v<T, float>;

template<typename Channel_t>
    requires ChannelReqs<Channel_t>
constexpr Channel_t changeBrightness(Channel_t channelValue, float brightness) noexcept
{
    static constexpr float min = std::numeric_limits<Channel_t>::lowest();
    static constexpr float max = std::numeric_limits<Channel_t>::max();
    auto ret = channelValue + brightness * max;
    if constexpr (std::is_integral_v<Channel_t>) {
        ret = std::round(ret);
    }
    return static_cast<Channel_t>(qBound(min, ret, max));
}
template<typename Channel_t>
    requires ChannelReqs<Channel_t>
constexpr Channel_t changeContrast(Channel_t channelValue, float contrast) noexcept
{
    static constexpr float min = std::numeric_limits<Channel_t>::lowest();
    static constexpr float max = std::numeric_limits<Channel_t>::max();
    static constexpr float half = max * 0.5;
    auto ret = ((channelValue - half) * (1.0 + contrast)) + half;
    if constexpr (std::is_integral_v<Channel_t>) {
        ret = std::round(ret);
    }
    return static_cast<Channel_t>(qBound(min, ret, max));
}
template<typename Channel_t>
    requires ChannelReqs<Channel_t>
constexpr Channel_t changeGamma(Channel_t channelValue, float gamma) noexcept
{
    static constexpr float min = std::numeric_limits<Channel_t>::lowest();
    static constexpr float max = std::numeric_limits<Channel_t>::max();
    auto ret = std::pow(channelValue / max, 1.0 / std::pow(5.0, gamma)) * max;
    if constexpr (std::is_integral_v<Channel_t>) {
        ret = std::round(ret);
    }
    return static_cast<Channel_t>(qBound(min, ret, max));
}

static constexpr size_t floatBits = sizeof(float) << 3;
static constexpr size_t uint8Bits = sizeof(uint8_t) << 3;
static constexpr size_t uint16Bits = sizeof(uint16_t) << 3;
static constexpr uint8_t uint8Max = std::numeric_limits<uint8_t>::max();

static Vector s_bcg{};

template<typename Channel_t>
    requires ChannelReqs<Channel_t>
constexpr Channel_t genericChange(Channel_t channelValue) noexcept
{
    if (s_bcg.brightness() != 0) {
        channelValue = changeBrightness(channelValue, s_bcg.brightness());
    }
    if (s_bcg.contrast() != 0) {
        channelValue = changeContrast(channelValue, s_bcg.contrast());
    }
    if (s_bcg.gamma() != 0) {
        channelValue = changeGamma(channelValue, s_bcg.gamma());
    }
    return channelValue;
};

struct UInt8ChangeTable {
    Vector bcg{0, 0, 0}; // the last set of brightness/contrast/gamma values
    std::array<uint8_t, uint8Max + 1> array{};

    constexpr void init() noexcept
    {
        if (bcg == s_bcg) {
            return;
        }
        bcg = s_bcg;
        for (uint8_t channelValue = 0; channelValue <= uint8Max; ++channelValue) {
            array[channelValue] = genericChange(channelValue);
        }
    }
};
static UInt8ChangeTable s_uint8ChangeTable{};

constexpr uint8_t uint8Change(uint8_t channelValue) noexcept
{
    return s_uint8ChangeTable.array[channelValue];
}

template<typename Channel_t, typename Invokable>
    requires ChannelReqs<Channel_t>
constexpr void exec(QImage &image, const Invokable &invokable) noexcept
{
    const auto pf = image.pixelFormat();
    const size_t channelCount = pf.channelCount();
    const size_t totalChannels = image.width() * image.height() * channelCount;
    Channel_t *data = reinterpret_cast<Channel_t *>(image.bits());
    if (channelCount == 4 && pf.alphaSize() > 0) {
        // Skip alpha
        const size_t alphaOffset = pf.alphaPosition() == QPixelFormat::AtBeginning ? 1 : 0;
        for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
            data[i] = invokable(data[i]);
            data[i + 1] = invokable(data[i + 1]);
            data[i + 2] = invokable(data[i + 2]);
        }
        return;
    }
    for (size_t i = 0; i < totalChannels; ++i) {
        data[i] = invokable(data[i]);
    }
}

/* Applies either brightness, contrast or gamma conversion on the image.
 * If the image uses a color table, the color table is changed. If it doesn't
 * use a color table, every pixel has to be changed. In order to make it as fast
 * as possible, alpha value is converted only if necessary. Since 8-bit channel
 * formats can have only 256 values and images usually have many pixels, a
 * conversion table is used for 8-bit channels.
 */
void adjust(QImage &image, const Vector &bcg)
{
    s_bcg = bcg;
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
        // We don't use the table because these don't use thousands of colors.
        for (QRgb &color : colors) {
            uint8_t *data = reinterpret_cast<uint8_t *>(&color);
            // QRgb's API is for ARGB32, so skip the first channel
            data[1] = genericChange(data[1]);
            data[2] = genericChange(data[2]);
            data[3] = genericChange(data[3]);
        }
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
        || maxChannelBits > floatBits //
        || maxChannelBits < uint8Bits) {
        if (hasFloats || maxChannelBits > uint16Bits) {
            // We don't use 16-bit floats because they aren't a normal built-in
            // type and you can't use them as a drop in replacement for other
            // types in template functions.
            image.convertTo(QImage::Format_RGBX32FPx4);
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
    [&image] constexpr noexcept {
        const auto pf = image.pixelFormat();
        const size_t channelCount = pf.channelCount();
        const size_t bitsPerChannel = pf.bitsPerPixel() / channelCount;
        if (bitsPerChannel == uint8Bits) {
            // Don't bother with the table if we have a small image.
            if (image.width() * image.height() * channelCount <= 1024) {
                exec<uint8_t>(image, genericChange<uint8_t>);
            } else {
                s_uint8ChangeTable.init();
                exec<uint8_t>(image, uint8Change);
            }
        } else if (bitsPerChannel == uint16Bits) {
            exec<uint16_t>(image, genericChange<uint16_t>);
        } else if (bitsPerChannel == floatBits) {
            exec<float>(image, genericChange<float>);
        }
    }();
    // back to the original format
    if (formatChanged) {
        image.convertTo(format);
    }
}

} // Namespace
