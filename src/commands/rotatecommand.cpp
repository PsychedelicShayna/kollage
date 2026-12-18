/*
 * SPDX-FileCopyrightText: (C) 2020 Carl Schwan <carl@carlschwan.eu>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "rotatecommand.h"

RotateCommand::RotateCommand(const QTransform &tranform)
    : m_tranform(tranform)
{
}

QImage RotateCommand::undo(QImage image)
{
    Q_UNUSED(image)
    // Rotating back by the inverse resamples the pixels again and, for anything but quarter
    // turns, grows the canvas a second time. The image from before the rotation is exact.
    return m_original;
}

QImage RotateCommand::redo(QImage image)
{
    // Implicitly shared: keeping it costs nothing until the rotated image replaces it.
    m_original = image;
    return image.transformed(m_tranform);
}
