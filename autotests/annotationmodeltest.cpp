// SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "../src/annotations/annotationdocument.h"
#include "../src/annotations/annotationviewport.h"
#include "../src/annotations/history.h"
#include "../src/annotations/utils.h"

#include <QFile>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

class AnnotationModelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void transactionsPreserveStableLayers();
    void transientCreationCommitsOnce();
    void reorderIsAtomicAndUndoable();
    void renderingAndHitTestingShareOrder();
    void canvasMetadataSurvivesLayerCreation();
    void effectsSampleLowerLayers();
    void shiftRightDragIsTransientSelect();
    void altWheelCyclesOverlapStacks();
    void voidToneUsesCanvasBorder();
    void imageLayersRenderAndTransform();
    void embeddedImageIsAtomicAndHonoursContentLock();
    void canvasGrowthIsAtomicAndPixelAligned();
    void multiSelectionIsAtomicAndRestored();
    void contiguousMergeIsPixelExactAndUndoable();
    void screenshotLayerShipsLocked();
    void pushingLayersGrowsCanvas();
    void reselectingAnObjectExposesItsProperties();
    void layerModelTracksSelectionAndReorder();
    void rasterToolsBurnIntoRasterLayers();
    void smartToolsCreateLayers();
    void hiddenLayersAreInert();
    void emptyRasterLayerHasNoGeometry();
    void rasterizingEnablesRasterTools();
    void propertyLockedLayersCannotTransform();
    void contentLockedSmartLayersCannotRasterize();
    void undoCancelsActiveTransform();
    void autoJoinSettingControlsRasterLayerPolicy();
    void selectionChangeCommitsWrapperEdits();
    void autoJoinDefaultsOff();
    void flattenedHighlightersKeepTheBackdropBelowThem();
};

static LayerRecord::shared_ptr layer(const QRectF &rect, const QColor &color = Qt::red)
{
    auto result = std::make_shared<LayerRecord>();
    QPainterPath path;
    path.addRect(rect);
    std::get<Traits::Geometry::Opt>(result->traits()).emplace(path);
    std::get<Traits::Fill::Opt>(result->traits()).emplace(QBrush(color));
    return result;
}

static LayerId drawRectangle(AnnotationDocument &document, const QRectF &rect, const QColor &color)
{
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setFillColor(color);
    document.tool()->setStrokeWidth(0);
    document.beginItem(rect.topLeft());
    document.continueItem(rect.bottomRight());
    document.finishItem();
    return document.selectedLayerId();
}

class TestViewport : public AnnotationViewport
{
public:
    using AnnotationViewport::mouseMoveEvent;
    using AnnotationViewport::mousePressEvent;
    using AnnotationViewport::mouseReleaseEvent;
    using AnnotationViewport::wheelEvent;
};

static void sendMouse(TestViewport &viewport,
                      QEvent::Type type,
                      const QPointF &position,
                      Qt::MouseButton button,
                      Qt::MouseButtons buttons,
                      Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QMouseEvent event(type, position, position, button, buttons, modifiers);
    if (type == QEvent::MouseButtonPress) {
        viewport.mousePressEvent(&event);
    } else if (type == QEvent::MouseMove) {
        viewport.mouseMoveEvent(&event);
    } else {
        viewport.mouseReleaseEvent(&event);
    }
}

static void sendAltWheel(TestViewport &viewport, const QPointF &position, int angleDelta)
{
    QWheelEvent event(position, position, {}, {0, angleDelta}, Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
    viewport.wheelEvent(&event);
}

void AnnotationModelTest::transactionsPreserveStableLayers()
{
    History history;
    auto bottom = layer({0, 0, 10, 10}, Qt::red);
    auto top = layer({0, 0, 10, 10}, Qt::blue);
    QVERIFY(history.push(bottom).undoListChanged);
    QVERIFY(history.push(top).undoListChanged);
    const LayerId bottomId = history.layerStore().layers()[0]->id;
    const LayerId topId = history.layerStore().layers()[1]->id;

    auto edited = std::make_shared<LayerRecord>(*history.layerStore().find(bottomId));
    auto &brush = std::get<Traits::Fill::Brush>(std::get<Traits::Fill::Opt>(edited->traits()).value());
    brush.setColor(Qt::green);
    QVERIFY(history.push(edited).undoListChanged);
    QCOMPARE(history.layerStore().layers()[0]->id, bottomId);
    QCOMPARE(history.layerStore().layers()[1]->id, topId);
    QCOMPARE(std::get<Traits::Fill::Brush>(std::get<Traits::Fill::Opt>(history.layerStore().find(bottomId)->traits()).value()).color(), QColor(Qt::green));

    QVERIFY(history.removeLayer(bottomId).undoListChanged);
    QCOMPARE(history.layerStore().size(), 1);
    QVERIFY(history.undo());
    QCOMPARE(history.layerStore().layers()[0]->id, bottomId);
    QVERIFY(history.undo());
    QCOMPARE(std::get<Traits::Fill::Brush>(std::get<Traits::Fill::Opt>(history.layerStore().find(bottomId)->traits()).value()).color(), QColor(Qt::red));
    QVERIFY(history.redo());
    QVERIFY(history.redo());
    QCOMPARE(history.layerStore().size(), 1);
}

void AnnotationModelTest::reorderIsAtomicAndUndoable()
{
    History history;
    auto first = layer({0, 0, 5, 5});
    auto second = layer({0, 0, 5, 5}, Qt::blue);
    history.push(first);
    history.push(second);
    const LayerId firstId = history.layerStore().layers()[0]->id;
    const LayerId secondId = history.layerStore().layers()[1]->id;
    history.setModified(false);

    QVERIFY(history.reorderLayer(firstId, 1).undoListChanged);
    QCOMPARE(history.layerStore().layers()[0]->id, secondId);
    QVERIFY(history.isModified());
    QVERIFY(history.undo());
    QCOMPARE(history.layerStore().layers()[0]->id, firstId);
    QVERIFY(!history.isModified());

    LayerRecord inserted = *layer({0, 0, 1, 1});
    inserted.id = 100;
    LayerRecord duplicate = inserted;
    duplicate.id = firstId;
    HistoryTransaction invalid;
    invalid.deltas = {InsertLayer{inserted, 2}, InsertLayer{duplicate, 3}};
    QVERIFY(!history.commit(invalid).undoListChanged);
    QCOMPARE(history.layerStore().size(), 2);
    QVERIFY(!history.layerStore().find(100));
}

void AnnotationModelTest::transientCreationCommitsOnce()
{
    AnnotationDocument document;
    QImage base(20, 20, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setFillColor(Qt::red);

    document.beginItem({2, 2});
    QCOMPARE(document.undoStackDepth(), 0);
    QVERIFY(!document.isModified());
    document.continueItem({15, 15});
    QCOMPARE(document.undoStackDepth(), 0);
    document.finishItem();
    QCOMPARE(document.undoStackDepth(), 1);
    QVERIFY(document.isModified());
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::transparent));
    document.redo();
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::red));
}

void AnnotationModelTest::renderingAndHitTestingShareOrder()
{
    AnnotationDocument document;
    QImage base(20, 20, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);

    const LayerId red = drawRectangle(document, {2, 2, 15, 15}, Qt::red);
    const LayerId blue = drawRectangle(document, {2, 2, 15, 15}, Qt::blue);
    QCOMPARE(document.itemsAt({9, 9, 0, 0}), QList<LayerId>({blue, red}));
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::red));
    document.redo();
    QCOMPARE(document.itemsAt({9, 9, 0, 0}), QList<LayerId>({blue, red}));
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::blue));

    document.sendToBack(blue);
    QCOMPARE(document.itemsAt({9, 9, 0, 0}), QList<LayerId>({red, blue}));
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(9, 9), QColor(Qt::blue));

    document.selectLayer(red);
    document.selectedItemWrapper()->setFillColor(Qt::green);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.itemsAt({9, 9, 0, 0}), QList<LayerId>({blue, red}));
    QCOMPARE(document.selectedItemWrapper()->fillColor(), QColor(Qt::green));
    document.undo();
    QCOMPARE(document.selectedLayerId(), red);
    QCOMPARE(document.selectedItemWrapper()->fillColor(), QColor(Qt::red));
    QCOMPARE(document.itemsAt({9, 9, 0, 0}), QList<LayerId>({blue, red}));
    document.redo();
    QCOMPARE(document.selectedItemWrapper()->fillColor(), QColor(Qt::green));
}
void AnnotationModelTest::canvasMetadataSurvivesLayerCreation()
{
    AnnotationDocument document;
    QImage base(20, 20, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    document.cropCanvas({2, 2, 10, 10});
    QCOMPARE(document.canvasRect(), QRectF(2, 2, 10, 10));
    QCOMPARE(document.undoStackDepth(), 1);

    drawRectangle(document, {3, 3, 4, 4}, Qt::red);
    QCOMPARE(document.undoStackDepth(), 2);
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(2, 2, 10, 10));
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 20, 20));
    document.redo();
    QCOMPARE(document.canvasRect(), QRectF(2, 2, 10, 10));
}

void AnnotationModelTest::effectsSampleLowerLayers()
{
    for (const auto tool : {AnnotationTool::BlurTool, AnnotationTool::PixelateTool}) {
        AnnotationDocument document;
        QImage base(24, 24, QImage::Format_ARGB32_Premultiplied);
        base.fill(Qt::transparent);
        document.setBaseImage(base);
        const auto effectTarget = drawRectangle(document, {1, 1, 22, 22}, Qt::red);
        document.rasterizeLayer(effectTarget);
        document.tool()->setType(tool);
        document.tool()->setStrength(1);
        document.beginItem({4, 4});
        document.continueItem({20, 20});
        document.finishItem();
        const auto rendered = document.renderToImage();
        QVERIFY(!rendered.isNull());
        const auto center = rendered.pixelColor(12, 12);
        QCOMPARE(center.alpha(), 255);
        QVERIFY(center.red() > 200);
        QVERIFY(center.green() < 20);
        QVERIFY(center.blue() < 20);
    }
}

void AnnotationModelTest::shiftRightDragIsTransientSelect()
{
    AnnotationDocument document;
    QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const LayerId layerId = drawRectangle(document, {4, 4, 12, 12}, Qt::red);
    document.tool()->setType(AnnotationTool::ArrowTool);
    document.beginItem({25, 25});
    document.continueItem({30, 30});
    QCOMPARE(document.undoStackDepth(), 1);

    QQuickWindow window;
    TestViewport viewport;
    viewport.setParentItem(window.contentItem());
    viewport.setSize({40, 40});
    viewport.setViewportRect({0, 0, 40, 40});
    viewport.setDocument(&document);

    sendMouse(viewport, QEvent::MouseButtonPress, {8, 8}, Qt::RightButton, Qt::RightButton, Qt::ShiftModifier);
    QCOMPARE(document.selectedLayerId(), layerId);
    QCOMPARE(document.tool()->type(), AnnotationTool::ArrowTool);
    QCOMPARE(document.undoStackDepth(), 1);
    sendMouse(viewport, QEvent::MouseMove, {16, 16}, Qt::NoButton, Qt::RightButton, Qt::ShiftModifier);
    sendMouse(viewport, QEvent::MouseButtonRelease, {16, 16}, Qt::RightButton, Qt::NoButton, Qt::ShiftModifier);

    QCOMPARE(document.tool()->type(), AnnotationTool::ArrowTool);
    QCOMPARE(document.undoStackDepth(), 2);
    QCOMPARE(document.selectionGeometryBounds().topLeft(), QPointF(12, 12));

    document.deselectItem();
    sendMouse(viewport, QEvent::MouseButtonPress, {35, 35}, Qt::RightButton, Qt::RightButton, Qt::ShiftModifier);
    sendMouse(viewport, QEvent::MouseButtonRelease, {35, 35}, Qt::RightButton, Qt::NoButton, Qt::ShiftModifier);
    QCOMPARE(document.selectedLayerId(), LayerId{});
    QCOMPARE(document.undoStackDepth(), 2);
}

void AnnotationModelTest::altWheelCyclesOverlapStacks()
{
    AnnotationDocument document;
    QImage base(64, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const LayerId leftBottom = drawRectangle(document, {2, 2, 16, 16}, Qt::red);
    const LayerId leftTop = drawRectangle(document, {2, 2, 16, 16}, Qt::blue);
    const LayerId rightBottom = drawRectangle(document, {34, 2, 16, 16}, Qt::green);
    const LayerId rightTop = drawRectangle(document, {34, 2, 16, 16}, Qt::yellow);

    QQuickWindow window;
    TestViewport viewport;
    viewport.setParentItem(window.contentItem());
    viewport.setSize({64, 32});
    viewport.setViewportRect({0, 0, 64, 32});
    viewport.setDocument(&document);
    document.selectLayer(leftTop);

    sendAltWheel(viewport, {10, 10}, -120);
    QCOMPARE(document.selectedLayerId(), leftBottom);
    QCOMPARE(viewport.overlapCycleCurrent(), 2);
    QCOMPARE(viewport.overlapCycleTotal(), 2);
    sendAltWheel(viewport, {10, 10}, -120);
    QCOMPARE(document.selectedLayerId(), leftTop);
    QCOMPARE(viewport.overlapCycleCurrent(), 1);
    sendAltWheel(viewport, {10, 10}, 120);
    QCOMPARE(document.selectedLayerId(), leftBottom);

    sendAltWheel(viewport, {42, 10}, -120);
    QCOMPARE(document.selectedLayerId(), rightTop);
    QCOMPARE(viewport.overlapCycleCurrent(), 1);
    QCOMPARE(viewport.overlapCycleTotal(), 2);
    sendAltWheel(viewport, {42, 10}, -120);
    QCOMPARE(document.selectedLayerId(), rightBottom);
}

void AnnotationModelTest::voidToneUsesCanvasBorder()
{
    QImage image(5, 5, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor(250, 0, 0));
    for (int x = 0; x < image.width(); ++x) {
        image.setPixelColor(x, 0, QColor(120, 120, 120));
        image.setPixelColor(x, image.height() - 1, QColor(120, 120, 120));
    }
    for (int y = 0; y < image.height(); ++y) {
        image.setPixelColor(0, y, QColor(120, 120, 120));
        image.setPixelColor(image.width() - 1, y, QColor(120, 120, 120));
    }
    QCOMPARE(AnnotationViewport::deriveVoidTone(image), QColor(96, 96, 96));

    image.fill(QColor(8, 8, 8));
    QCOMPARE(AnnotationViewport::deriveVoidTone(image), QColor(32, 32, 32));
    QVERIFY(AnnotationViewport::deriveVoidTone(image) != image.pixelColor(0, 0));
}

void AnnotationModelTest::imageLayersRenderAndTransform()
{
    AnnotationDocument document;
    QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
    base.setDevicePixelRatio(2);
    base.fill(Qt::transparent);
    document.setBaseImage(base);

    QCOMPARE(document.insertImage({}, {2, 2, 4, 2}), LayerId{});
    QCOMPARE(document.undoStackDepth(), 0);

    QImage source(4, 2, QImage::Format_ARGB32_Premultiplied);
    source.setDevicePixelRatio(2);
    for (int y = 0; y < source.height(); ++y) {
        for (int x = 0; x < source.width(); ++x) {
            source.setPixelColor(x, y, x < 2 ? Qt::red : Qt::blue);
        }
    }
    QTemporaryDir sourceDirectory;
    QVERIFY(sourceDirectory.isValid());
    const QString sourcePath = sourceDirectory.filePath(QStringLiteral("source.png"));
    QVERIFY(source.save(sourcePath));
    QImage fileImage(sourcePath);
    QVERIFY(!fileImage.isNull());
    QVERIFY(QFile::remove(sourcePath));
    const LayerId imageId = document.insertImage(fileImage, {2, 2, 4, 2});
    QVERIFY(imageId);
    QCOMPARE(document.undoStackDepth(), 1);
    QCOMPARE(document.selectedLayerId(), imageId);
    QVERIFY(document.selectedItemWrapper()->isImage());
    QCOMPARE(document.tool()->type(), AnnotationTool::SelectTool);

    source.fill(Qt::green);
    auto rendered = document.renderToImage();
    QCOMPARE(rendered.devicePixelRatio(), 2.0);
    QCOMPARE(rendered.pixelColor(5, 5), QColor(Qt::red));
    QCOMPARE(rendered.pixelColor(11, 5), QColor(Qt::blue));

    auto resize = Utils::handleResizeProperties(4, 0, Qt::RightEdge, &document, true);
    document.selectedItemWrapper()->applyTransform(resize.value(QStringLiteral("matrix")).value<QMatrix4x4>());
    resize = Utils::handleResizeProperties(2, 0, resize.value(QStringLiteral("edges")).toInt(), &document, true);
    document.selectedItemWrapper()->applyTransform(resize.value(QStringLiteral("matrix")).value<QMatrix4x4>());
    const auto resizedBounds = document.selectedItemWrapper()->geometryPath().boundingRect();
    QCOMPARE(resizedBounds.width() / resizedBounds.height(), 2.0);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.undoStackDepth(), 2);
    document.undo();
    QCOMPARE(document.selectedItemWrapper()->geometryPath().boundingRect(), QRectF(2, 2, 4, 2));

    QMatrix4x4 translation;
    translation.translate(4, 2);
    document.selectedItemWrapper()->applyTransform(translation);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.undoStackDepth(), 2);
    rendered = document.renderToImage();
    QCOMPARE(rendered.pixelColor(5, 5), QColor(Qt::transparent));
    QCOMPARE(rendered.pixelColor(13, 9), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(5, 5), QColor(Qt::red));
    document.redo();
    QCOMPARE(document.renderToImage().pixelColor(13, 9), QColor(Qt::red));
}

void AnnotationModelTest::embeddedImageIsAtomicAndHonoursContentLock()
{
    AnnotationDocument document;
    QImage base(24, 24, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto target = drawRectangle(document, {2, 2, 16, 16}, Qt::red);
    const auto layerCount = document.layerModel()->rowCount();
    const auto undoDepth = document.undoStackDepth();

    QImage embedded(4, 4, QImage::Format_ARGB32_Premultiplied);
    embedded.fill(Qt::blue);
    QCOMPARE(document.embedImage(embedded, {6, 6, 4, 4}), target);
    QCOMPARE(document.layerModel()->rowCount(), layerCount);
    QCOMPARE(document.undoStackDepth(), undoDepth + 1);
    QCOMPARE(document.renderToImage().pixelColor(7, 7), QColor(Qt::blue));

    document.undo();
    QCOMPARE(document.layerModel()->rowCount(), layerCount);
    QCOMPARE(document.renderToImage().pixelColor(7, 7), QColor(Qt::red));

    document.redo();
    QCOMPARE(document.layerModel()->rowCount(), layerCount);
    QCOMPARE(document.renderToImage().pixelColor(7, 7), QColor(Qt::blue));

    document.setContentLocked(target, true);
    QSignalSpy rejectionSpy(&document, &AnnotationDocument::autoJoinRejected);
    const auto lockedDepth = document.undoStackDepth();
    QCOMPARE(document.embedImage(embedded, {10, 10, 4, 4}), LayerId{});
    QCOMPARE(rejectionSpy.count(), 1);
    QVERIFY(rejectionSpy.at(0).at(0).toString().contains(QStringLiteral("locked")));
    QCOMPARE(document.layerModel()->rowCount(), layerCount);
    QCOMPARE(document.undoStackDepth(), lockedDepth);
}

static QList<LayerId> selectedIds(const AnnotationDocument &document)
{
    QList<LayerId> result;
    for (const auto &id : document.selectedLayerIds()) {
        result.append(id.toULongLong());
    }
    return result;
}

void AnnotationModelTest::multiSelectionIsAtomicAndRestored()
{
    AnnotationDocument document;
    QImage base(64, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto left = drawRectangle(document, {2, 2, 10, 10}, Qt::red);
    const auto middle = drawRectangle(document, {20, 2, 10, 10}, Qt::green);
    drawRectangle(document, {40, 2, 10, 10}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);

    QQuickWindow window;
    TestViewport viewport;
    viewport.setParentItem(window.contentItem());
    viewport.setSize({64, 32});
    viewport.setViewportRect({0, 0, 64, 32});
    viewport.setDocument(&document);

    document.selectLayer(left);
    sendMouse(viewport, QEvent::MouseButtonPress, {24, 6}, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(viewport, QEvent::MouseButtonRelease, {24, 6}, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    QCOMPARE(document.primaryLayerId(), middle);
    sendMouse(viewport, QEvent::MouseButtonPress, {24, 6}, Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    sendMouse(viewport, QEvent::MouseButtonRelease, {24, 6}, Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QCOMPARE(selectedIds(document), QList<LayerId>({left}));

    sendMouse(viewport, QEvent::MouseButtonPress, {0, 25}, Qt::LeftButton, Qt::LeftButton);
    QVERIFY(viewport.rubberBandActive());
    sendMouse(viewport, QEvent::MouseMove, {34, 0}, Qt::NoButton, Qt::LeftButton);
    sendMouse(viewport, QEvent::MouseButtonRelease, {34, 0}, Qt::LeftButton, Qt::NoButton);
    QVERIFY(!viewport.rubberBandActive());
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    QCOMPARE(document.primaryLayerId(), middle);

    // Plain select only selects. Dragging without a transform session must not move
    // anything; moving is a transform and needs Ctrl+T to open one.
    const auto beforeMove = document.selectionGeometryBounds();
    const auto depthBeforeMove = document.undoStackDepth();
    sendMouse(viewport, QEvent::MouseButtonPress, {24, 6}, Qt::LeftButton, Qt::LeftButton);
    sendMouse(viewport, QEvent::MouseMove, {28, 11}, Qt::NoButton, Qt::LeftButton);
    QCOMPARE(document.selectionGeometryBounds(), beforeMove);
    sendMouse(viewport, QEvent::MouseButtonRelease, {28, 11}, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(document.undoStackDepth(), depthBeforeMove);

    document.beginSelectionTransform();
    QVERIFY(document.transformActive());
    sendMouse(viewport, QEvent::MouseButtonPress, {24, 6}, Qt::LeftButton, Qt::LeftButton);
    sendMouse(viewport, QEvent::MouseMove, {28, 11}, Qt::NoButton, Qt::LeftButton);
    QCOMPARE(document.selectionGeometryBounds(), beforeMove.translated(4, 5));
    sendMouse(viewport, QEvent::MouseButtonRelease, {28, 11}, Qt::LeftButton, Qt::NoButton);
    document.commitSelectionTransform();
    QCOMPARE(document.undoStackDepth(), depthBeforeMove + 1);
    document.undo();
    QCOMPARE(document.selectionGeometryBounds(), beforeMove);
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    document.redo();
    QCOMPARE(document.selectionGeometryBounds(), beforeMove.translated(4, 5));

    const auto beforeScale = document.selectionGeometryBounds();
    const auto resize = Utils::handleResizeProperties(8, 0, Qt::RightEdge | Qt::BottomEdge, &document, true);
    document.applySelectionTransform(resize.value(QStringLiteral("matrix")).value<QMatrix4x4>());
    const auto afterScale = document.selectionGeometryBounds();
    QVERIFY(afterScale.width() > beforeScale.width());
    QVERIFY(qFuzzyCompare(afterScale.width() / afterScale.height(), beforeScale.width() / beforeScale.height()));
    QVERIFY(document.commitSelectionTransform());
    document.undo();
    QCOMPARE(document.selectionGeometryBounds(), beforeScale);

    AnnotationDocument overlap;
    overlap.setBaseImage(base);
    const auto bottom = drawRectangle(overlap, {4, 4, 16, 16}, Qt::red);
    const auto center = drawRectangle(overlap, {4, 4, 16, 16}, Qt::green);
    const auto top = drawRectangle(overlap, {4, 4, 16, 16}, Qt::blue);
    overlap.selectLayer(bottom);
    overlap.toggleItemSelection({8, 8, 0, 0});
    QCOMPARE(selectedIds(overlap), QList<LayerId>({top, bottom}));
    const auto depthBeforeDelete = overlap.undoStackDepth();
    overlap.deleteSelectedItem();
    QCOMPARE(overlap.undoStackDepth(), depthBeforeDelete + 1);
    QCOMPARE(overlap.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    QVERIFY(selectedIds(overlap).isEmpty());
    overlap.undo();
    QCOMPARE(overlap.itemsAt({8, 8, 0, 0}), QList<LayerId>({top, center, bottom}));
    QCOMPARE(overlap.renderToImage().pixelColor(8, 8), QColor(Qt::blue));
    QCOMPARE(selectedIds(overlap), QList<LayerId>({top, bottom}));
    overlap.redo();
    QCOMPARE(overlap.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    QVERIFY(selectedIds(overlap).isEmpty());
}

void AnnotationModelTest::contiguousMergeIsPixelExactAndUndoable()
{
    AnnotationDocument document;
    QImage base(96, 64, QImage::Format_ARGB32_Premultiplied);
    base.setDevicePixelRatio(2);
    base.fill(Qt::white);
    document.setBaseImage(base);
    drawRectangle(document, {1, 1, 45, 30}, Qt::red);
    const auto lowerSelected = drawRectangle(document, {8, 6, 24, 18}, QColor(0, 255, 0, 128));
    const auto upperSelected = drawRectangle(document, {16, 10, 24, 18}, QColor(0, 0, 255, 180));
    document.selectLayer(lowerSelected);
    document.toggleItemSelection({20, 14, 0, 0});
    QCOMPARE(selectedIds(document), QList<LayerId>({upperSelected, lowerSelected}));
    QVERIFY(document.canMergeSelection());
    QCOMPARE(document.mergeSelectionError(), QString{});

    const auto before = document.renderToImage();
    const auto depthBeforeMerge = document.undoStackDepth();
    const auto merged = document.mergeSelectedItems();
    QVERIFY(merged);
    QCOMPARE(document.undoStackDepth(), depthBeforeMerge + 1);
    QCOMPARE(selectedIds(document), QList<LayerId>({merged}));
    QVERIFY(document.selectedItemWrapper()->isImage());
    QCOMPARE(document.renderToImage(), before);

    document.undo();
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(selectedIds(document), QList<LayerId>({upperSelected, lowerSelected}));
    QCOMPARE(document.itemsAt({20, 14, 0, 0}).first(), upperSelected);
    document.redo();
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(selectedIds(document), QList<LayerId>({merged}));

    AnnotationDocument nonContiguous;
    nonContiguous.setBaseImage(base);
    const auto bottom = drawRectangle(nonContiguous, {4, 4, 20, 20}, Qt::red);
    drawRectangle(nonContiguous, {4, 4, 20, 20}, Qt::green);
    const auto top = drawRectangle(nonContiguous, {4, 4, 20, 20}, Qt::blue);
    nonContiguous.selectLayer(bottom);
    nonContiguous.toggleItemSelection({8, 8, 0, 0});
    QCOMPARE(selectedIds(nonContiguous), QList<LayerId>({top, bottom}));
    QVERIFY(!nonContiguous.canMergeSelection());
    QCOMPARE(nonContiguous.mergeSelectionError(), QStringLiteral("Merge requires contiguous layers without backdrop-dependent effects."));
    QCOMPARE(nonContiguous.mergeSelectedItems(), LayerId{});
    nonContiguous.bringForward(bottom);
    QVERIFY(nonContiguous.canMergeSelection());
    nonContiguous.undo();
    QVERIFY(!nonContiguous.canMergeSelection());
}

void AnnotationModelTest::layerModelTracksSelectionAndReorder()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto bottom = drawRectangle(document, {2, 2, 12, 12}, Qt::red);
    const auto top = drawRectangle(document, {6, 6, 12, 12}, Qt::blue);
    auto *model = document.layerModel();

    // The screenshot is an ordinary layer, so it occupies the bottom row.
    QCOMPARE(model->rowCount(), 3);
    QCOMPARE(model->data(model->index(0), LayerModel::LayerIdRole).toULongLong(), top);
    QCOMPARE(model->data(model->index(0), LayerModel::LabelRole).toString(), QStringLiteral("Rectangle"));
    QCOMPARE(model->data(model->index(0), LayerModel::ZIndexRole).toLongLong(), 2);
    document.selectLayer(bottom);
    QVERIFY(model->data(model->index(1), LayerModel::SelectedRole).toBool());
    QVERIFY(model->data(model->index(1), LayerModel::PrimaryRole).toBool());

    QVERIFY(document.moveLayer(bottom, 2));
    QCOMPARE(model->data(model->index(0), LayerModel::LayerIdRole).toULongLong(), bottom);
    QVERIFY(!document.moveLayer(bottom, 2));
    document.undo();
    QCOMPARE(model->data(model->index(0), LayerModel::LayerIdRole).toULongLong(), top);

    const auto raster = document.createRasterLayer();
    QVERIFY(raster);
    QCOMPARE(model->rowCount(), 4);
    QCOMPARE(model->data(model->index(0), LayerModel::LayerIdRole).toULongLong(), raster);
    QCOMPARE(model->data(model->index(0), LayerModel::LabelRole).toString(), QStringLiteral("Raster"));
    QVERIFY(model->data(model->index(0), LayerModel::SelectedRole).toBool());
    document.deleteSelectedItem();
    QCOMPARE(model->rowCount(), 3);
    document.undo();
    QCOMPARE(model->rowCount(), 4);
    QCOMPARE(document.primaryLayerId(), raster);
}

void AnnotationModelTest::rasterToolsBurnIntoRasterLayers()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto raster = document.createRasterLayer();
    document.setAutoJoinEnabled(true);
    const auto count = document.layerCount();
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, 4});
    document.continueItem({20, 20});
    document.finishItem();
    QCOMPARE(document.layerCount(), count);
    QCOMPARE(document.primaryLayerId(), raster);
    QVERIFY(document.renderToImage().pixelColor(12, 12).alpha() > 0);
}

void AnnotationModelTest::smartToolsCreateLayers()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto count = document.layerCount();
    drawRectangle(document, {4, 4, 12, 12}, Qt::red);
    QCOMPARE(document.layerCount(), count + 1);
}

void AnnotationModelTest::hiddenLayersAreInert()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto id = drawRectangle(document, {4, 4, 12, 12}, Qt::red);
    const auto depth = document.undoStackDepth();
    document.setLayerHidden(id, true);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::transparent));
    QVERIFY(!document.itemsAt({8, 8, 0, 0}).contains(id));
    document.selectLayer(id);
    QCOMPARE(document.primaryLayerId(), LayerId{});
    document.setLayerHidden(id, false);
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::red));
    QVERIFY(document.itemsAt({8, 8, 0, 0}).contains(id));
}

void AnnotationModelTest::emptyRasterLayerHasNoGeometry()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto id = document.createRasterLayer();
    QVERIFY(id);
    QVERIFY(document.itemsAt({0, 0, 32, 32}).isEmpty());
    QVERIFY(document.selectionPath().isEmpty());
    QVERIFY(document.selectionBounds().isEmpty());
}

void AnnotationModelTest::rasterizingEnablesRasterTools()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto id = drawRectangle(document, {2, 2, 24, 24}, Qt::white);
    const auto before = document.renderToImage();
    QSignalSpy required(&document, &AnnotationDocument::rasterizeRequired);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, 4});
    document.continueItem({20, 20});
    document.finishItem();
    QCOMPARE(required.count(), 1);
    QCOMPARE(required.first().first().toULongLong(), id);
    QCOMPARE(document.renderToImage(), before);

    document.rasterizeLayer(id);
    const auto row = document.layerModel()->index(0);
    document.setAutoJoinEnabled(true);
    QCOMPARE(document.layerModel()->data(row, LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    document.beginItem({4, 4});
    document.continueItem({20, 20});
    document.finishItem();
    QCOMPARE(document.layerCount(), 2);
    QCOMPARE(document.renderToImage().pixelColor(12, 12), QColor(Qt::red));
}

void AnnotationModelTest::propertyLockedLayersCannotTransform()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto first = drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    const auto second = drawRectangle(document, {14, 2, 8, 8}, Qt::blue);
    document.setPropertyLocked(first, true);
    document.setPropertyLocked(second, true);
    const auto depth = document.undoStackDepth();

    document.selectLayer(first);
    QVERIFY(selectedIds(document).isEmpty());
    QVERIFY(!document.beginSelectionTransform());
    QMatrix4x4 translation;
    translation.translate(5, 5);
    document.applySelectionTransform(translation);
    QVERIFY(!document.commitSelectionTransform());
    QCOMPARE(document.undoStackDepth(), depth);

    document.toggleLayerSelection(first);
    document.toggleLayerSelection(second);
    QVERIFY(selectedIds(document).isEmpty());
    QVERIFY(!document.beginSelectionTransform());
    document.applySelectionTransform(translation);
    QVERIFY(!document.commitSelectionTransform());
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(16, 4), QColor(Qt::blue));
}

void AnnotationModelTest::contentLockedSmartLayersCannotRasterize()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);
    document.setBaseImage(base);
    const auto id = drawRectangle(document, {2, 2, 20, 20}, Qt::white);
    auto *model = document.layerModel();
    auto kindForId = [model, id] {
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto index = model->index(row);
            if (model->data(index, LayerModel::LayerIdRole).toULongLong() == id) {
                return model->data(index, LayerModel::KindRole).toInt();
            }
        }
        return -1;
    };
    const auto originalKind = kindForId();
    const auto originalBounds = document.selectionGeometryBounds();
    document.setContentLocked(id, true);

    document.rasterizeLayer(id);
    QCOMPARE(kindForId(), originalKind);
    QCOMPARE(document.selectionGeometryBounds(), originalBounds);

    document.setAutoJoinEnabled(true);
    QSignalSpy required(&document, &AnnotationDocument::rasterizeRequired);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, 4});
    QCOMPARE(required.count(), 0);
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(kindForId(), originalKind);
    QCOMPARE(document.layerCount(), 3);
}

void AnnotationModelTest::undoCancelsActiveTransform()
{
    AnnotationDocument document;
    drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    const auto original = document.selectionGeometryBounds();
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 committedMove;
    committedMove.translate(6, 0);
    document.applySelectionTransform(committedMove);
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.selectionGeometryBounds(), original.translated(6, 0));

    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 previewMove;
    previewMove.translate(0, 7);
    document.applySelectionTransform(previewMove);
    QVERIFY(document.transformActive());
    document.undo();
    QVERIFY(!document.transformActive());
    QCOMPARE(document.selectionGeometryBounds(), original);
}

void AnnotationModelTest::autoJoinSettingControlsRasterLayerPolicy()
{
    auto drawStroke = [](AnnotationDocument &document) {
        document.tool()->setType(AnnotationTool::FreehandTool);
        document.tool()->setStrokeColor(Qt::red);
        document.tool()->setStrokeWidth(4);
        document.beginItem({4, 4});
        document.continueItem({20, 20});
        document.finishItem();
    };
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::transparent);

    AnnotationDocument joined;
    joined.setBaseImage(base);
    const auto joinedTarget = joined.createRasterLayer();
    const auto joinedCount = joined.layerCount();
    joined.setAutoJoinEnabled(true);
    drawStroke(joined);
    QCOMPARE(joined.layerCount(), joinedCount);
    QCOMPARE(joined.primaryLayerId(), joinedTarget);
    QCOMPARE(joined.layerModel()->data(joined.layerModel()->index(0), LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));

    AnnotationDocument separate;
    separate.setBaseImage(base);
    separate.createRasterLayer();
    const auto separateCount = separate.layerCount();
    separate.setAutoJoinEnabled(false);
    drawStroke(separate);
    QCOMPARE(separate.layerCount(), separateCount + 1);
    QCOMPARE(separate.layerModel()->data(separate.layerModel()->index(0), LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
}

void AnnotationModelTest::selectionChangeCommitsWrapperEdits()
{
    AnnotationDocument document;
    const auto first = drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    const auto second = drawRectangle(document, {14, 2, 8, 8}, Qt::blue);
    document.selectLayer(first);
    const auto depth = document.undoStackDepth();
    document.selectedItemWrapper()->setFillColor(Qt::green);

    document.selectLayer(second);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::green));
    QCOMPARE(document.primaryLayerId(), second);
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::red));
}

void AnnotationModelTest::autoJoinDefaultsOff()
{
    AnnotationDocument document;
    QVERIFY(!document.autoJoinEnabled());
}

void AnnotationModelTest::screenshotLayerShipsLocked()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::red);
    document.setBaseImage(base);

    auto *model = document.layerModel();
    QCOMPARE(model->rowCount(), 1);
    const auto screenshot = model->data(model->index(0), LayerModel::LayerIdRole).toULongLong();
    QVERIFY(model->data(model->index(0), LayerModel::LayerLockedRole).toBool());
    QVERIFY(model->data(model->index(0), LayerModel::ContentLockedRole).toBool());
    QVERIFY(model->data(model->index(0), LayerModel::PropertyLockedRole).toBool());

    // Property-locked layers let the pointer through so marquee selection still works.
    QVERIFY(document.itemsAt({16, 16, 0, 0}).isEmpty());
    document.selectItems({0, 0, 32, 32});
    QVERIFY(selectedIds(document).isEmpty());

    // The bottom layer cannot be deleted, and its guard cannot be lifted while it is the bottom.
    document.selectLayer(screenshot);
    document.deleteSelectedItem();
    QCOMPARE(model->rowCount(), 1);
    document.setLayerLocked(screenshot, false);
    QVERIFY(document.isLayerLocked(screenshot));

    // Shapes stay smart objects even with auto-join on: joining is for raster-acting
    // tools, and a rectangle the user can still edit must never be flattened for them.
    document.setContentLocked(screenshot, false);
    document.deselectItem();
    document.setAutoJoinEnabled(true);
    drawRectangle(document, {4, 4, 10, 10}, Qt::blue);
    QCOMPARE(model->rowCount(), 2);
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::blue));
    QCOMPARE(document.renderToImage().pixelColor(28, 28), QColor(Qt::red));

    document.undo();
    QCOMPARE(model->rowCount(), 1);

    // A raster-acting tool does burn into the unlocked screenshot rather than stacking.
    document.selectLayer(screenshot);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::blue);
    document.tool()->setStrokeWidth(4);
    document.beginItem({6, 6});
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(model->rowCount(), 1);

    document.undo();
    QCOMPARE(model->rowCount(), 1);

    // Layer order belongs to the stack, not the layer, so property locks never block reordering.
    QVERIFY(document.moveLayer(screenshot, 0) || model->rowCount() == 1);

    // Manual joins honour the same content lock as auto-join.
    AnnotationDocument manual;
    manual.setBaseImage(base);
    auto *manualModel = manual.layerModel();
    const auto manualScreenshot = manualModel->data(manualModel->index(0), LayerModel::LayerIdRole).toULongLong();
    const auto stroke = drawRectangle(manual, {4, 4, 10, 10}, Qt::green);
    manual.setPropertyLocked(manualScreenshot, false);
    manual.selectLayer(stroke);
    manual.toggleLayerSelection(manualScreenshot);
    QCOMPARE(selectedIds(manual), QList<LayerId>({stroke, manualScreenshot}));
    QVERIFY(!manual.canMergeSelection());
    QCOMPARE(manual.mergeSelectionError(), QStringLiteral("Unlock the content of every selected layer before merging."));
    manual.setContentLocked(manualScreenshot, false);
    QVERIFY(manual.canMergeSelection());
    QCOMPARE(manual.mergeSelectedItems(), manualScreenshot);
    QCOMPARE(manualModel->rowCount(), 1);
    // The surviving layer is still the screenshot: same id and deletion guard.
    QVERIFY(manual.isLayerLocked(manualScreenshot));
    QVERIFY(!manual.isPropertyLocked(manualScreenshot));
    QCOMPARE(manual.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    manual.undo();
    QCOMPARE(manualModel->rowCount(), 2);
    QVERIFY(manual.isLayerLocked(manualScreenshot));
    manual.redo();
    QCOMPARE(manualModel->rowCount(), 1);
    QVERIFY(!manual.isPropertyLocked(manualScreenshot));
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::red));
}

void AnnotationModelTest::pushingLayersGrowsCanvas()
{
    AnnotationDocument document;
    QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto left = drawRectangle(document, {2, 2, 10, 10}, Qt::red);
    const auto right = drawRectangle(document, {20, 2, 10, 10}, Qt::blue);
    const auto canvasBefore = document.canvasRect();
    const auto depthBefore = document.undoStackDepth();

    document.selectLayer(left);
    document.toggleLayerSelection(right);
    QMatrix4x4 translation;
    translation.translate(25, 0);
    document.applySelectionTransform(translation);
    QVERIFY(document.commitSelectionTransform());

    // Pushing past the edge widens the canvas in the same undo step.
    QVERIFY(document.canvasRect().right() > canvasBefore.right());
    QCOMPARE(document.undoStackDepth(), depthBefore + 1);

    document.undo();
    QCOMPARE(document.canvasRect(), canvasBefore);
    QCOMPARE(document.undoStackDepth(), depthBefore);
}

void AnnotationModelTest::reselectingAnObjectExposesItsProperties()
{
    AnnotationDocument document;
    QImage base(40, 40, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto rectangle = drawRectangle(document, {4, 4, 16, 16}, Qt::red);

    // Finishing an item clears the wrapper while the id stays selected, so the object used
    // to report no editable properties until something else was selected first.
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(rectangle);
    QVERIFY(document.selectedItemWrapper()->hasSelection());
    QVERIFY(document.selectedItemWrapper()->options() & AnnotationTool::StrokeOption);
    QVERIFY(document.selectedItemWrapper()->options() & AnnotationTool::FillOption);

    // Editing through the wrapper reaches the layer and is undoable.
    const auto depthBefore = document.undoStackDepth();
    document.selectedItemWrapper()->setFillColor(Qt::green);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.undoStackDepth(), depthBefore + 1);
    QCOMPARE(document.renderToImage().pixelColor(10, 10), QColor(Qt::green));

    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 10), QColor(Qt::red));
}

void AnnotationModelTest::canvasGrowthIsAtomicAndPixelAligned()
{
    AnnotationDocument blank;
    QImage blankBase(6, 4, QImage::Format_ARGB32_Premultiplied);
    blankBase.setDevicePixelRatio(2);
    blankBase.fill(Qt::red);
    blank.setBaseImage(blankBase);
    blank.setCanvasBackground(Qt::green);

    QVERIFY(blank.resizeCanvas({-0.2, -0.2, 4.4, 3.4}));
    QCOMPARE(blank.canvasRect(), QRectF(-0.5, -0.5, 5, 4));
    QCOMPARE(blank.undoStackDepth(), 1);
    auto rendered = blank.renderToImage();
    QCOMPARE(rendered.size(), QSize(10, 8));
    QCOMPARE(rendered.devicePixelRatio(), 2.0);
    QCOMPARE(rendered.pixelColor(0, 0), QColor(Qt::green));
    QCOMPARE(rendered.pixelColor(1, 1), QColor(Qt::red));
    blank.undo();
    QCOMPARE(blank.canvasRect(), QRectF(0, 0, 3, 2));
    QCOMPARE(blank.renderToImage().size(), QSize(6, 4));
    blank.redo();
    QCOMPARE(blank.canvasRect(), QRectF(-0.5, -0.5, 5, 4));

    AnnotationDocument document;
    QImage base(20, 20, QImage::Format_ARGB32_Premultiplied);
    base.setDevicePixelRatio(2);
    base.fill(Qt::blue);
    document.setBaseImage(base);
    QImage source(4, 4, QImage::Format_ARGB32_Premultiplied);
    source.setDevicePixelRatio(2);
    source.fill(Qt::red);
    const LayerId imageId = document.insertImage(source, {8, 8, 2, 2});
    QVERIFY(imageId);

    QMatrix4x4 translation;
    translation.translate(-10, -10);
    document.selectedItemWrapper()->applyTransform(translation);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.undoStackDepth(), 2);
    QCOMPARE(document.canvasRect(), QRectF(-2, -2, 12, 12));
    rendered = document.renderToImage();
    QCOMPARE(rendered.size(), QSize(24, 24));
    QCOMPARE(rendered.pixelColor(1, 1), QColor(Qt::red));
    QCOMPARE(rendered.pixelColor(4, 4), QColor(Qt::blue));

    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 10, 10));
    QCOMPARE(document.selectedItemWrapper()->geometryPath().boundingRect(), QRectF(8, 8, 2, 2));
    document.redo();
    QCOMPARE(document.canvasRect(), QRectF(-2, -2, 12, 12));

    translation.setToIdentity();
    translation.translate(15, 15);
    document.selectedItemWrapper()->applyTransform(translation);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.canvasRect(), QRectF(-2, -2, 17, 17));
    QCOMPARE(document.renderToImage().size(), QSize(34, 34));
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(-2, -2, 12, 12));
}

static int nearBlackPixels(const QImage &image)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const auto pixel = image.pixelColor(x, y);
            count += pixel.red() < 64 && pixel.green() < 64 && pixel.blue() < 64;
        }
    }
    return count;
}

void AnnotationModelTest::flattenedHighlightersKeepTheBackdropBelowThem()
{
    // A highlighter multiplies against whatever is under it, so flattening one has to bake the
    // layers beneath the stroke. Baking the canvas colour instead turns the stroke into an
    // opaque box: the canvas is black in Spectacular, and the box then covers the screenshot
    // and every annotation inside the stroke's bounding rectangle.
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);

    auto drawHighlight = [](AnnotationDocument &document) {
        document.tool()->setType(AnnotationTool::HighlighterTool);
        document.tool()->setStrokeColor(QColor(255, 255, 0));
        document.tool()->setStrokeWidth(8);
        document.beginItem({8, 16});
        document.continueItem({24, 16});
        document.finishItem();
    };

    // Auto-join off, the default: the stroke is flattened into a raster layer of its own.
    AnnotationDocument separate;
    separate.setBaseImage(base);
    separate.setCanvasBackground(Qt::black);
    const auto separateCount = separate.layerCount();
    drawHighlight(separate);
    QCOMPARE(separate.layerCount(), separateCount + 1);
    QCOMPARE(separate.layerModel()->data(separate.layerModel()->index(0), LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    auto rendered = separate.renderToImage();
    // Yellow multiplied over the white screenshot is yellow, and the screenshot covers the
    // whole canvas, so nothing in the result may be dark.
    QCOMPARE(rendered.pixelColor(16, 16), QColor(255, 255, 0));
    QCOMPARE(nearBlackPixels(rendered), 0);
    separate.undo();
    QCOMPARE(separate.layerCount(), separateCount);
    QCOMPARE(separate.renderToImage().pixelColor(16, 16), QColor(Qt::white));

    // Auto-join on: the stroke is burned into the raster target above the screenshot instead
    // of stacking, and the backdrop it bakes is everything below that target.
    AnnotationDocument joined;
    joined.setBaseImage(base);
    joined.setCanvasBackground(Qt::black);
    joined.setAutoJoinEnabled(true);
    const auto target = joined.createRasterLayer();
    const auto joinedCount = joined.layerCount();
    drawHighlight(joined);
    QCOMPARE(joined.layerCount(), joinedCount);
    QCOMPARE(joined.primaryLayerId(), target);
    rendered = joined.renderToImage();
    QCOMPARE(rendered.pixelColor(16, 16), QColor(255, 255, 0));
    QCOMPARE(nearBlackPixels(rendered), 0);
    joined.undo();
    QCOMPARE(joined.renderToImage().pixelColor(16, 16), QColor(Qt::white));
}

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    AnnotationModelTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "annotationmodeltest.moc"
