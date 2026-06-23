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
#include <QImage>
#include <array>

namespace ColorAdjustment
{

template<typename T>
    requires(std::numeric_limits<T>::max() <= std::numeric_limits<float>::max())
constexpr T changeBrightness(T value, float brightness) noexcept
{
    static constexpr float max = std::numeric_limits<T>::max();
    auto ret = qBound(0.0, value + brightness * max, max);
    if constexpr (std::is_integral_v<T>) {
        ret = std::round(ret);
    }
    return static_cast<T>(ret);
}
template<typename T>
    requires(std::numeric_limits<T>::max() <= std::numeric_limits<float>::max())
constexpr T changeContrast(T value, float contrast) noexcept
{
    static constexpr float max = std::numeric_limits<T>::max();
    static constexpr float half = max * 0.5;
    auto ret = qBound(0.0, ((value - half) * (1.0 + contrast)) + half, max);
    if constexpr (std::is_integral_v<T>) {
        ret = std::round(ret);
    }
    return static_cast<T>(ret);
}
template<typename T>
    requires(std::numeric_limits<T>::max() <= std::numeric_limits<float>::max())
constexpr T changeGamma(T value, float gamma) noexcept
{
    static constexpr float max = std::numeric_limits<T>::max();
    auto ret = qBound(0.0, std::pow(value / max, 1.0 / std::pow(5.0, gamma)) * max, max);
    if constexpr (std::is_integral_v<T>) {
        ret = std::round(ret);
    }
    return static_cast<T>(ret);
}

/* Applies either brightness, contrast or gamma conversion on the image.
 * If the image uses a color table, the color table is changed. If it doesn't
 * use a color table, every pixel has to be changed. In order to make it as fast
 * as possible, alpha value is converted only if necessary. Since 8-bit channel
 * formats can have only 256 values and images usually have many pixels, a
 * conversion table is used for 8-bit channels.
 */
void adjust(QImage &image, float brightness, float contrast, float gamma)
{
    auto change = [&](auto src) constexpr {
        if (brightness != 0) {
            src = changeBrightness(src, brightness);
        }
        if (contrast != 0) {
            src = changeContrast(src, contrast);
        }
        if (gamma != 0) {
            src = changeGamma(src, gamma);
        }
        return src;
    };
    const auto pf = image.pixelFormat();
    const auto colorModel = pf.colorModel();
    const bool hasAlpha = image.hasAlphaChannel();
    // Support for formats that use color tables.
    if (colorModel == QPixelFormat::ColorModel::Indexed) {
        auto colors = image.colorTable();
        if (hasAlpha) {
            for (QRgb &color : colors) {
                uint8_t *data = reinterpret_cast<uint8_t *>(&color);
                data[0] = change(data[0]);
                data[1] = change(data[1]);
                data[2] = change(data[2]);
                data[3] = change(data[3]);
            }
        } else {
            for (QRgb &color : colors) {
                uint8_t *data = reinterpret_cast<uint8_t *>(&color);
                // QRgb's API is for ARGB32, so skip the first channel
                data[1] = change(data[1]);
                data[2] = change(data[2]);
                data[3] = change(data[3]);
            }
        }
        image.setColorTable(colors);
        return;
    }
    const size_t channelCount = pf.channelCount();
    const size_t bitsPerPixel = pf.bitsPerPixel();
    const size_t bitsPerChannel = bitsPerPixel / channelCount;
    // redSize/greenSize/blueSize are reused fields for non-RGB ColorModels.
    const size_t maxChannelBits = std::max({pf.redSize(), pf.greenSize(), pf.blueSize(), pf.blackSize(), pf.alphaSize()});
    // We don't want to deal with formats that have uneven channel sizes,
    // or that don't have an RGB, Alpha or Grayscale color model,
    // or that don't have space for 1 or 4 channels,
    // or that don't have a power of 2 pixel size,
    // or that have more than 16 bits per channel,
    // or that have less than 8 bits per channel,
    // or that don't have premultiplied alpha,
    // or that are floating point
    if (maxChannelBits != bitsPerChannel //
        || (colorModel != QPixelFormat::RGB //
            && colorModel != QPixelFormat::Alpha //
            && colorModel != QPixelFormat::Grayscale) //
        || (channelCount != 1 && channelCount != 4) //
        || !std::has_single_bit(bitsPerPixel) //
        || bitsPerChannel > 16 || bitsPerChannel < 8 //
        || (pf.premultiplied() == QPixelFormat::NotPremultiplied && hasAlpha)
        || pf.typeInterpretation() == QPixelFormat::FloatingPoint) {
        image.convertTo(maxChannelBits > 8 ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    }

    auto exec = [&]<typename Channel_t>(auto func) {
        const size_t totalChannels = image.width() * image.height() * channelCount;
        Channel_t *data = reinterpret_cast<Channel_t *>(image.bits());
        if (hasAlpha || channelCount == 1) {
            for (size_t i = 0; i < totalChannels; ++i) {
                data[i] = func(data[i]);
            }
        } else {
            const size_t alphaOffset = pf.alphaPosition() == QPixelFormat::AtBeginning ? 1 : 0;
            for (size_t i = alphaOffset; i < totalChannels; i += channelCount) {
                data[i] = func(data[i]);
                data[i + 1] = func(data[i + 1]);
                data[i + 2] = func(data[i + 2]);
            }
        }
    };
    const auto bytesPerChannel = bitsPerChannel >> 3;
    if (bytesPerChannel == sizeof(uint8_t)) {
        std::array<uint8_t, 256> table;
        for (size_t i = 0; i < table.size(); ++i) {
            table[i] = change(i);
        }
        auto changeUsingTable = [&](uint8_t src) constexpr {
            return table[src];
        };
        exec.operator()<uint8_t>(changeUsingTable);
    } else if (bytesPerChannel == sizeof(uint16_t)) {
        exec.operator()<uint16_t>(change);
    }
}

} // Namespace
