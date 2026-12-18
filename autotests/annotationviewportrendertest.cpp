/* SPDX-License-Identifier: LGPL-2.0-or-later */

#include "annotationdocument.h"
#include "annotationviewport.h"

#include <QPainter>
#include <QQuickWindow>
#include <QTest>

#include <algorithm>
#include <cmath>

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
        // Centred and rounded to whole pixels, as the viewport places its texture.
        painter.drawImage(QPointF(std::round((windowSize.width() - layer.width()) / 2.0), std::round((windowSize.height() - layer.height()) / 2.0)),
                          layer);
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

// Renders at full and at half opacity, comparing each against the two-texture reference. The
// grab is compared again for the failure message, so a mismatch reports the latest frame.
void expectRendered(View &view, const QImage &background, const QImage &annotations)
{
    const auto windowSize = view.window.size();
    for (const qreal opacity : {1.0, 0.5}) {
        view.fade.setOpacity(opacity);
        const auto expected = reference(windowSize, background, annotations, opacity);
        // Rounding of blended, premultiplied channels differs by a unit or two between backends.
        QTRY_VERIFY2(difference(view.grab(), expected, 2).isEmpty(), qPrintable(difference(view.grab(), expected, 2)));
    }
    view.fade.setOpacity(1);
}

void compareWithReference(AnnotationDocument &document, QSize windowSize, const QImage &background, const QImage &annotations)
{
    View view(document, windowSize);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    expectRendered(view, background, annotations);
}

// What the viewport shows of a DPR-2 canvas through a view `width` logical pixels wide in a
// DPR-1 window: the source pixels under the view, past the canvas edge left transparent.
QImage shownAtHalf(const QImage &source, int width, int height)
{
    return source.copy(0, 0, width * 2, height * 2).scaled(width, height, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}
}

class AnnotationViewportRenderTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void backgroundShowsThroughTransparentPixels();
    void opaqueCaptureCoversTheBackground();
    void transparentCanvasShowsTheWindow();
    void semiTransparentCanvas();
    void extendedRgbCanvasIsClampedLikeTheExport();
    void scaledViewPastTheCanvasKeepsItsSoftEdge();
    void liveViewSwitchesBetweenRectangleAndTexture();
    void fractionalZoomShowsNoCanvasFringe();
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

void AnnotationViewportRenderTest::semiTransparentCanvas()
{
    AnnotationDocument document;
    const QColor canvas(0, 0, 255, 128);
    document.setCanvasBackground(canvas);
    auto base = solid({60, 40}, Qt::red);
    {
        QPainter painter(&base);
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.fillRect(10, 10, 20, 10, Qt::transparent);
    }
    QVERIFY(document.setBaseImage(base));
    compareWithReference(document, {60, 40}, solid({60, 40}, canvas), document.annotationsImage());
}

// The canvas fill clamps extended RGB to 8 bits; the viewport must show that same colour.
void AnnotationViewportRenderTest::extendedRgbCanvasIsClampedLikeTheExport()
{
    AnnotationDocument document;
    document.setCanvasBackground(QColor::fromRgbF(1.25f, 0, 0, 1));
    QVERIFY(document.setBaseImage(solid({60, 40}, Qt::transparent)));
    QCOMPARE(document.renderToImage().pixelColor(5, 5), QColor(Qt::red));
    compareWithReference(document, {60, 40}, solid({60, 40}, Qt::red), document.annotationsImage());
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
        const auto background = shownAtHalf(solid({width, 8}, Qt::blue), 4, 4);
        if (width == 7) {
            QVERIFY(qAlpha(background.pixel(3, 0)) < 255); // The case this test is about.
        }
        compareWithReference(document, {4, 4}, background, shownAtHalf(document.annotationsImage(), 4, 4));
    }
}

// One live view going from a rectangle background to the texture fallback and back: the
// fallback node joins a tree the renderer has already drawn, and is later removed from it.
void AnnotationViewportRenderTest::liveViewSwitchesBetweenRectangleAndTexture()
{
    AnnotationDocument document;
    document.setCanvasBackground(Qt::blue);
    const auto canvas = solid({7, 8}, Qt::blue, 2);
    QVERIFY(document.setBaseImage(solid({7, 8}, Qt::transparent, 2)));
    View view(document, {4, 4});
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    for (const int width : {3, 4, 3}) {
        view.viewport.setViewportRect(QRectF(0, 0, width, 4));
        expectRendered(view, shownAtHalf(canvas, width, 4), shownAtHalf(document.annotationsImage(), width, 4));
    }
}

// At a fractional zoom the canvas edge falls inside a device pixel. Under fully opaque content
// the canvas colour must not show anywhere, including as an antialiased fringe at that edge.
void AnnotationViewportRenderTest::fractionalZoomShowsNoCanvasFringe()
{
    AnnotationDocument document;
    document.setCanvasBackground(Qt::blue);
    QVERIFY(document.setBaseImage(solid({9, 4}, Qt::red)));
    View view(document, {16, 8});
    view.viewport.setSize({9, 4});
    view.viewport.setViewportRect({0, 0, 9, 4});
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QTRY_COMPARE(view.grab().pixelColor(4, 2), QColor(Qt::red));
    view.viewport.setTransformOrigin(QQuickItem::TopLeft);
    view.viewport.setScale(1.25);
    QTRY_COMPARE(view.grab().pixelColor(10, 4), QColor(Qt::red));
    const auto image = view.grab();
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            QVERIFY2(qBlue(image.pixel(x, y)) < 8 || image.pixel(x, y) == qRgb(255, 255, 255),
                     qPrintable(QStringLiteral("(%1, %2) is %3").arg(x).arg(y).arg(image.pixelColor(x, y).name())));
        }
    }
}

QTEST_MAIN(AnnotationViewportRenderTest)
#include "annotationviewportrendertest.moc"
