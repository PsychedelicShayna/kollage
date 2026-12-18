/* SPDX-License-Identifier: LGPL-2.0-or-later */

#include "annotationdocument.h"
#include "annotationviewport.h"

#include <QPainter>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>

namespace
{
struct View {
    QQuickWindow window;
    // Stands in for the host's fading loader: its opacity applies to each layer separately.
    QQuickItem fade{window.contentItem()};
    AnnotationViewport viewport{&fade};

    View(AnnotationDocument &document, QSize size)
    {
        window.setColor(Qt::white);
        // A tiling window manager would otherwise choose the size the grab is compared at.
        window.setFlag(Qt::BypassWindowManagerHint);
        window.resize(size);
        fade.setSize(QSizeF(size));
        viewport.setSize(QSizeF(size));
        viewport.setViewportRect(QRectF(QPointF{}, QSizeF(size)));
        viewport.setDocument(&document);
        window.show();
    }

    QImage grab()
    {
        return window.grabWindow().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
};

QImage solid(QSize size, const QColor &color, qreal dpr = 1)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    image.setDevicePixelRatio(dpr);
    return image;
}

// What the viewport drew before the background became a rectangle: the canvas colour as an
// image, then the annotations, each at the layer opacity, centred in a white window.
QImage reference(QSize windowSize, const QImage &background, const QImage &annotations, qreal opacity)
{
    QImage image(windowSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setOpacity(opacity);
    for (auto layer : {background, annotations}) {
        layer.setDevicePixelRatio(1);
        painter.drawImage(QPoint((windowSize.width() - layer.width()) / 2, (windowSize.height() - layer.height()) / 2), layer);
    }
    return image;
}

// Largest per-channel difference, reported with the first pixel where it occurs.
QString difference(const QImage &actual, const QImage &expected, int tolerance)
{
    if (actual.size() != expected.size()) {
        return QStringLiteral("size %1x%2, expected %3x%4").arg(actual.width()).arg(actual.height()).arg(expected.width()).arg(expected.height());
    }
    for (int y = 0; y < actual.height(); ++y) {
        for (int x = 0; x < actual.width(); ++x) {
            const QRgb a = actual.pixel(x, y);
            const QRgb e = expected.pixel(x, y);
            const int delta = std::max({qAbs(qRed(a) - qRed(e)), qAbs(qGreen(a) - qGreen(e)), qAbs(qBlue(a) - qBlue(e))});
            if (delta > tolerance) {
                return QStringLiteral("(%1, %2) is %3, expected %4").arg(x).arg(y).arg(QColor(a).name(), QColor(e).name());
            }
        }
    }
    return {};
}

// Renders at full and at half opacity, comparing each against the two-texture reference.
void compareWithReference(AnnotationDocument &document, QSize windowSize, const QImage &background, const QImage &annotations)
{
    View view(document, windowSize);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    for (const qreal opacity : {1.0, 0.5}) {
        view.fade.setOpacity(opacity);
        const auto expected = reference(windowSize, background, annotations, opacity);
        // Rounding of blended, premultiplied channels differs by a unit or two between backends.
        QTRY_VERIFY2(difference(view.grab(), expected, 2).isEmpty(), qPrintable(difference(view.grab(), expected, 2)));
    }
}
}

class AnnotationViewportRenderTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void backgroundShowsThroughTransparentPixels();
    void opaqueCaptureCoversTheBackground();
    void transparentCanvasShowsTheWindow();
    void scaledViewPastTheCanvasKeepsItsSoftEdge();
};

void AnnotationViewportRenderTest::backgroundShowsThroughTransparentPixels()
{
    AnnotationDocument document;
    document.setCanvasBackground(Qt::blue);
    auto base = solid({60, 40}, Qt::red);
    {
        QPainter painter(&base);
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.fillRect(10, 10, 20, 10, Qt::transparent);
    }
    QVERIFY(document.setBaseImage(base));
    compareWithReference(document, {80, 50}, solid({60, 40}, Qt::blue), document.annotationsImage());
}

// A capture covers the whole canvas. A fading parent still shows the canvas colour blended in.
void AnnotationViewportRenderTest::opaqueCaptureCoversTheBackground()
{
    AnnotationDocument document;
    document.setCanvasBackground(Qt::black);
    QVERIFY(document.setBaseImage(solid({60, 40}, Qt::red)));
    compareWithReference(document, {60, 40}, solid({60, 40}, Qt::black), document.annotationsImage());
}

void AnnotationViewportRenderTest::transparentCanvasShowsTheWindow()
{
    AnnotationDocument document;
    document.setCanvasBackground(QColor(0, 0, 255, 0));
    QVERIFY(document.setBaseImage(solid({60, 40}, QColor(255, 0, 0, 128))));
    compareWithReference(document, {60, 40}, solid({60, 40}, Qt::transparent), document.annotationsImage());
}

// A 7×8 image at DPR 2 shown at DPR 1: the rounded view takes 8×8 source pixels, one column past
// the canvas, and smoothing turns that column into a partly transparent edge of the background.
// An 8×8 image has no such column.
void AnnotationViewportRenderTest::scaledViewPastTheCanvasKeepsItsSoftEdge()
{
    for (const int width : {7, 8}) {
        AnnotationDocument document;
        document.setCanvasBackground(Qt::blue);
        QVERIFY(document.setBaseImage(solid({width, 8}, Qt::transparent, 2)));
        const auto shown = [](const QImage &source) {
            return source.copy(0, 0, 8, 8).scaled(4, 4, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        };
        const auto background = shown(solid({width, 8}, Qt::blue));
        if (width == 7) {
            QVERIFY(qAlpha(background.pixel(3, 0)) < 255); // The case this test is about.
        }
        compareWithReference(document, {4, 4}, background, shown(document.annotationsImage()));
    }
}

QTEST_MAIN(AnnotationViewportRenderTest)
#include "annotationviewportrendertest.moc"
