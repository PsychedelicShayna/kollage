// SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "../src/annotations/traits.h"
#include "../src/annotations/utils.h"

#include <QGuiApplication>
#include <QTest>

class AnnotationTraitsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void strokePathRequiresGeometryAndStroke();
    void transformAllowsAbsentVisual();
    void cropAspectKeepsPressCorner_data();
    void cropAspectKeepsPressCorner();
    void squareCropHandleKeepsOppositeCorner();
    void shadowUsesDevicePixels();
    void effectRefreshesOnBackdropChange_data();
    void effectRefreshesOnBackdropChange();
    void textRemainsEditableAfterTransform_data();
    void textRemainsEditableAfterTransform();
};

void AnnotationTraitsTest::strokePathRequiresGeometryAndStroke()
{
    Traits::OptTuple traits;
    auto &geometry = std::get<Traits::Geometry::Opt>(traits);
    auto &stroke = std::get<Traits::Stroke::Opt>(traits);
    const QPen pen(Qt::black, 2);
    QPainterPath path(QPointF(5, 7));
    path.lineTo(13, 7);

    QVERIFY(Traits::createStrokePath(traits).isEmpty());
    geometry.emplace(path);
    QVERIFY(Traits::createStrokePath(traits).isEmpty());
    stroke.emplace(pen);
    QVERIFY(Traits::createStrokePath(traits).contains(QPointF(9, 7)));
    geometry.reset();
    QVERIFY(Traits::createStrokePath(traits, &pen).isEmpty());
}

void AnnotationTraitsTest::transformAllowsAbsentVisual()
{
    Traits::OptTuple traits;
    QPainterPath path;
    path.addRect(QRectF(3, 5, 7, 11));
    auto &geometry = std::get<Traits::Geometry::Opt>(traits);
    auto &visual = std::get<Traits::Visual::Opt>(traits);
    geometry.emplace(path);
    const auto scale = QTransform::fromScale(2, 3);
    Traits::transformTraits(scale, traits);
    QCOMPARE(geometry->path.boundingRect(), QRectF(6, 15, 14, 33));
    QVERIFY(!visual);

    geometry.reset();
    visual.emplace(QRectF(3, 5, 7, 11));
    Traits::transformTraits(scale, traits);
    QCOMPARE(visual->rect, QRectF(6, 15, 14, 33));
}

void AnnotationTraitsTest::cropAspectKeepsPressCorner_data()
{
    QTest::addColumn<QSizeF>("drag");
    QTest::addColumn<QPointF>("dragCorner");
    QTest::newRow("down-right") << QSizeF(8, 8) << QPointF(36, 24);
    QTest::newRow("up-left") << QSizeF(-8, -8) << QPointF(4, 16);
    QTest::newRow("down-left") << QSizeF(-8, 8) << QPointF(4, 24);
    QTest::newRow("up-right") << QSizeF(8, -8) << QPointF(36, 16);
}

void AnnotationTraitsTest::cropAspectKeepsPressCorner()
{
    QFETCH(QSizeF, drag);
    QFETCH(QPointF, dragCorner);
    const QPointF press(20, 20);
    const auto crop = Utils::rectAspectRatioed(QRectF(press, drag), 4);
    QCOMPARE(crop.topLeft(), press);
    QCOMPARE(crop.bottomRight(), dragCorner);
    QCOMPARE(crop.normalized().size(), QSizeF(16, 4));
}

void AnnotationTraitsTest::squareCropHandleKeepsOppositeCorner()
{
    const auto crop = Utils::rectAspectRatioedForHandle(QRectF(20, 20, -16, 4), 1, Qt::BottomEdge | Qt::LeftEdge);
    QCOMPARE(crop, QRectF(12, 20, -8, 8));
}

void AnnotationTraitsTest::shadowUsesDevicePixels()
{
    Traits::OptTuple traits;
    QPainterPath path;
    path.addRect(QRectF(5, 7, 12.25, 10.25));
    std::get<Traits::Geometry::Opt>(traits).emplace(path);
    std::get<Traits::Fill::Opt>(traits).emplace(QBrush(Qt::red));
    std::get<Traits::Shadow::Opt>(traits).emplace();
    std::get<Traits::Visual::Opt>(traits).emplace(Traits::createVisualRect(traits));

    const QImage shadow = Utils::shapeShadow(traits, 2);
    QCOMPARE(shadow.size(), QSize(33, 29));
    QCOMPARE(shadow.devicePixelRatio(), 2);
    QCOMPARE(shadow.format(), QImage::Format_Alpha8);
    QVERIFY(shadow.pixelColor(12, 12).alpha() > 100);
    QVERIFY(shadow.pixelColor(0, 0).alpha() < 12);
}

void AnnotationTraitsTest::effectRefreshesOnBackdropChange_data()
{
    QTest::addColumn<bool>("blur");
    QTest::newRow("blur") << true;
    QTest::newRow("pixelate") << false;
}

void AnnotationTraitsTest::effectRefreshesOnBackdropChange()
{
    QFETCH(bool, blur);
    Traits::ImageEffects::Blur blurEffect(0);
    Traits::ImageEffects::Pixelate pixelateEffect(0);
    QImage backdrop(16, 16, QImage::Format_ARGB32_Premultiplied);
    backdrop.fill(Qt::red);
    int renders = 0;
    const auto source = [&] {
        ++renders;
        return backdrop;
    };
    const auto effectImage = [&](const QRectF &rect, qreal dpr, quint64 revision) {
        return blur ? blurEffect.image(source, rect, dpr, revision) : pixelateEffect.image(source, rect, dpr, revision);
    };

    QVERIFY(effectImage(QRectF(0, 0, 8, 8), 1, 1).pixelColor(1, 1).red() > 240);
    // Moving, or resizing the effect rectangle, must not rerender the backdrop.
    QVERIFY(effectImage(QRectF(8, 8, 8, 8), 1, 1).pixelColor(1, 1).red() > 240);
    QCOMPARE(renders, 1);

    // Matching size alone is not enough to return the uncropped backing.
    const auto shifted = effectImage(QRectF(8, 0, 16, 16), 1, 1);
    QCOMPARE(shifted.pixelColor(12, 1).alpha(), 0);
    QCOMPARE(renders, 1);

    backdrop = QImage(32, 32, QImage::Format_ARGB32_Premultiplied);
    backdrop.fill(Qt::blue);
    const auto grown = effectImage(QRectF(16, 16, 8, 8), 1, 2);
    QVERIFY(grown.pixelColor(1, 1).blue() > 240);
    QCOMPARE(grown.pixelColor(1, 1).alpha(), 255);
    QCOMPARE(renders, 2);

    backdrop.fill(Qt::green);
    QVERIFY(effectImage(QRectF(0, 0, 8, 8), 1, 3).pixelColor(1, 1).green() > 240);
    QCOMPARE(renders, 3);

    const auto hidpi = effectImage(QRectF(0, 0, 8, 8), 2, 3);
    QCOMPARE(hidpi.size(), QSize(16, 16));
    QCOMPARE(hidpi.devicePixelRatio(), 2);
    QCOMPARE(renders, 4);

    if (blur) {
        blurEffect.setStrength(0.25);
    } else {
        pixelateEffect.setStrength(0.25);
    }
    QVERIFY(!effectImage(QRectF(0, 0, 8, 8), 2, 3).isNull());
    QCOMPARE(renders, 5);

    backdrop = {};
    QVERIFY(effectImage(QRectF(0, 0, 8, 8), 2, 4).isNull());
    QCOMPARE(renders, 6);
}

void AnnotationTraitsTest::textRemainsEditableAfterTransform_data()
{
    QTest::addColumn<bool>("number");
    QTest::newRow("string") << false;
    QTest::newRow("number") << true;
}

void AnnotationTraitsTest::textRemainsEditableAfterTransform()
{
    QFETCH(bool, number);
    Traits::OptTuple traits;
    auto &geometry = std::get<Traits::Geometry::Opt>(traits).emplace(QPainterPath(QPointF(10, 15)));
    std::get<Traits::Interactive::Opt>(traits).emplace();
    auto &visual = std::get<Traits::Visual::Opt>(traits).emplace();
    auto &text = std::get<Traits::Text::Opt>(traits).emplace();
    text.brush = Qt::black;
    text.font.setPixelSize(20);
    if (number) {
        text.emplace<Traits::Text::Number>(7);
    } else {
        text.emplace<Traits::Text::String>(QStringLiteral("Text"));
    }
    Traits::initOptTuple(traits);
    const auto authored = text.layoutRect;
    QVERIFY(!authored.isEmpty());
    QCOMPARE(geometry.path.boundingRect(), authored);

    const auto rotate = QTransform().rotate(90);
    Traits::transformTraits(rotate, traits);
    Traits::transformTraits(QTransform::fromScale(2, 3), traits);
    Traits::transformTraits(QTransform::fromTranslate(90, 30), traits);

    QCOMPARE(text.layoutRect, authored);
    const auto mapPoint = [](QPointF point) { return QPointF(90 - 2 * point.y(), 30 + 3 * point.x()); };
    QVERIFY(QLineF(text.transform.map(authored.topLeft()), mapPoint(authored.topLeft())).length() < 0.001);
    const QRectF transformed(mapPoint(authored.bottomLeft()), mapPoint(authored.topRight()));
    QCOMPARE(geometry.path.boundingRect(), transformed);
    QCOMPARE(visual.rect, transformed);

    if (number) {
        text.emplace<Traits::Text::Number>(123);
    } else {
        text.emplace<Traits::Text::String>(QStringLiteral("Longer edited text"));
    }
    text.font.setPixelSize(40);
    Traits::reInitTraits(traits);

    QVERIFY(text.layoutRect.width() > authored.width());
    const auto originalAnchor = number ? authored.center() : authored.topLeft();
    const auto editedAnchor = number ? text.layoutRect.center() : text.layoutRect.topLeft();
    QVERIFY(QLineF(text.transform.map(editedAnchor), mapPoint(originalAnchor)).length() < 0.001);
    const QRectF edited(mapPoint(text.layoutRect.bottomLeft()), mapPoint(text.layoutRect.topRight()));
    QVERIFY(QLineF(geometry.path.boundingRect().topLeft(), edited.topLeft()).length() < 0.001);
    QVERIFY(QLineF(geometry.path.boundingRect().bottomRight(), edited.bottomRight()).length() < 0.001);
    QVERIFY(Traits::interactivePath(traits).contains(edited.center()));
}

QTEST_MAIN(AnnotationTraitsTest)
#include "annotationtraitstest.moc"
