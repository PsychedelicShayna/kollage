// SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "../src/imagedocument.h"

#include <QTemporaryDir>
#include <QTest>

class ImageDocumentTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void startsUnedited();
    void rotationUndoRestoresExactPixels_data();
    void rotationUndoRestoresExactPixels();
    void loadingDropsPreviousEdits();

private:
    QUrl writeImage(const QString &name, const QColor &corner);
    QTemporaryDir m_dir;
};

void ImageDocumentTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
}

// An asymmetric image, so that any rotation left behind shows in the pixels.
QUrl ImageDocumentTest::writeImage(const QString &name, const QColor &corner)
{
    QImage image(40, 20, QImage::Format_ARGB32);
    image.fill(Qt::white);
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 8; ++x) {
            image.setPixelColor(x, y, corner);
        }
    }
    const auto path = m_dir.filePath(name);
    if (!image.save(path)) {
        return {};
    }
    return QUrl::fromLocalFile(path);
}

void ImageDocumentTest::startsUnedited()
{
    ImageDocument document;
    QVERIFY(!document.edited());
}

void ImageDocumentTest::rotationUndoRestoresExactPixels_data()
{
    QTest::addColumn<int>("angle");
    QTest::newRow("quarter") << 90;
    QTest::newRow("half") << 180;
    QTest::newRow("oblique") << 45;
}

void ImageDocumentTest::rotationUndoRestoresExactPixels()
{
    QFETCH(int, angle);
    ImageDocument document;
    document.setPath(writeImage(QStringLiteral("rotate.png"), Qt::red));
    const auto original = document.image();
    QVERIFY(!original.isNull());
    document.rotate(angle);
    QVERIFY(document.edited());
    QVERIFY(document.image() != original);
    document.undo();
    QCOMPARE(document.image(), original);
    QVERIFY(!document.edited());
}

void ImageDocumentTest::loadingDropsPreviousEdits()
{
    ImageDocument document;
    document.setPath(writeImage(QStringLiteral("a.png"), Qt::red));
    document.rotate(90);
    document.setPath(writeImage(QStringLiteral("b.png"), Qt::blue));
    const auto loaded = document.image();
    QCOMPARE(loaded.pixelColor(0, 0), QColor(Qt::blue));
    QVERIFY(!document.edited());
    // Neither an undo nor a cancel can bring back the other image's pixels under this path.
    document.cancel();
    QCOMPARE(document.image(), loaded);
    document.undo();
    QCOMPARE(document.image(), loaded);
    QVERIFY(!document.edited());
}

QTEST_GUILESS_MAIN(ImageDocumentTest)
#include "imagedocumenttest.moc"
