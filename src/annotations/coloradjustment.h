/*
 * SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include <QImage>

namespace ColorAdjustment
{
    // Brightness and contrast range from -1.0 to +1.0.
    // Gamma technically doesn't have a set range, but -1.0 to +1.0 is good.
    void adjust(QImage &image, float brightness = 0, float contrast = 0, float gamma = 0);
}
