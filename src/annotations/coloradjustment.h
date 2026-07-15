// SPDX-FileCopyrightText: 2026 Noah Davis <noahadvs@gmail.com>
// SPDX-License-Identifier: LGPL-2.0-or-later

#pragma once

#include <QColorSpace>
#include <QObject>
#include <QImage>
#include <QMatrix4x4>
#include <qqmlregistration.h>


namespace ColorAdjustment
{
// Apply a linear RGB matrix and a gamma to the image's colors
void adjust(QImage &image, const QMatrix4x4 &matrix, const QColorSpace colorSpace = {});
}
