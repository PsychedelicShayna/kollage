// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include <QObject>
#include <QImage>
#include <QMatrix4x4>
#include <qqmlregistration.h>


namespace ColorAdjustment
{
// Brightness and contrast range from -1.0 to +1.0.
// Gamma technically doesn't have a set range, but -1.0 to +1.0 is good.
void adjust(QImage &image, const QMatrix4x4 &matrix, float gamma = 1.0f);
}
