// SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
// SPDX-License-Identifier: LGPL-2.1-or-later

#include "../src/annotations/annotationdocument.h"
#include "../src/annotations/annotationdocument_p.h"
#include "../src/annotations/annotationviewport.h"
#include "../src/annotations/history.h"
#include "../src/annotations/utils.h"

#include <QFile>
#include <QGuiApplication>
#include <QLineF>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QtMath>

#include <memory>
#include <vector>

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
    void altWheelCyclesOverlapStacks();
    void voidToneUsesCanvasBorder();
    void imageLayersRenderAndTransform();
    void embeddedImageIsAtomicAndHonoursContentLock();
    void canvasGrowthIsAtomicAndPixelAligned();
    void multiSelectionIsAtomicAndRestored();
    void contiguousMergeIsPixelExactAndUndoable();
    void joinPreservesAntialiasedEdges_data();
    void joinPreservesAntialiasedEdges();
    void joinPreservesPixelateSample();
    void joinPreservesOverlappingFills();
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
    void selectionChangeCommitsWrapperEdits();
    void autoJoinDefaultsOff();
    void flattenedHighlightersKeepTheBackdropBelowThem();
    void paintAccumulatesAcrossGestures();
    void paintPreviewAndUndoFollowTheTarget();
    void shortStrokesOnLargeLayer_data();
    void shortStrokesOnLargeLayer();
    void enlargedRotatedRasterIsPickable();
    void lostReleaseUsesTheSamePaintPolicy();
    void canvasChangesAreAtomic();
    void selectionAndLockHistory();
    void placementIsOneCancelableEdit();
    void smartAutoJoinAndEditableStrokes();
    void textAutoJoinBeforeRelease();
    void wrapperNotifiesOnReplacement();
    void groupTransformHandlesEmptyLayers();
    void numberEditsDoNotRewindCounter();
    void centredDrawingKeepsItsAnchor();
    void documentStateEditsNotifyAndDirty();
    void selectionNotifiesOnEveryRoute();
    void propertyEditsMoveTheSelectionOutline();
    void stateEditsSettleOpenSessions();
    void canvasGrowthKeepsStrokesAndShadows();
    void clearingKeepsOrDropsTheBase();
    void embeddingSkipsHiddenLayers();
    void pendingLayersAreCountedAtOnce();
    void toolSwitchMidStrokeKeepsThePaintPolicy();
    void failedBakesDoNotStrandPaint();
    void highlighterBakeIsNotAStaleCopy();
    void effectsFollowDocumentTransforms();
    void reselectedObjectsStayEditable();
    void everyEditAnnouncesARepaint();
    void lockedTextIsNeverJoined();
    void canvasGrowsInRenderedSpace();
    void resizeUnderMirrorKeepsOrientation();
    void reorderSettlesOpenEdits();
    void hiddenLayersCannotTransform();
    void undoAfterClearKeepsOrientation();
    void locksAreIndependent();
    void diamondIsAnEditableShape();
    void eraserClearsOnlyItsRasterTarget();
    void verticalTextUsesUprightColumns();
    void fittingAndScalingArePlacementPreviews();
    void previewGrowthIsRecordedOnlyAsShownAtEnter();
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
    // Tool settings persist between runs, so a leftover stroke colour must not bleed into the edge.
    document.tool()->setStrokeColor(color);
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
    // One-pixel red and blue stripes: any real blur or pixelation mixes neighbouring columns,
    // while a no-op leaves every pixel pure red or pure blue.
    QImage stripes(32, 32, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < stripes.height(); ++y) {
        for (int x = 0; x < stripes.width(); ++x) {
            stripes.setPixelColor(x, y, x % 2 ? Qt::blue : Qt::red);
        }
    }
    const auto mixed = [](const QColor &color) {
        return color.alpha() == 255 && color.red() > 60 && color.blue() > 60;
    };
    for (const auto tool : {AnnotationTool::BlurTool, AnnotationTool::PixelateTool}) {
        AnnotationDocument document;
        document.setBaseImage(stripes);
        document.tool()->setType(tool);
        document.tool()->setStrength(1);
        document.beginItem({4, 4});
        document.continueItem({28, 28});
        document.finishItem();
        const auto rendered = document.renderToImage();
        QVERIFY(!rendered.isNull());
        // Outside the effect the stripes are untouched.
        QCOMPARE(rendered.pixelColor(1, 1), QColor(Qt::blue));
        QCOMPARE(rendered.pixelColor(2, 1), QColor(Qt::red));
        // Inside, what lies below has been sampled and changed.
        QVERIFY2(mixed(rendered.pixelColor(16, 20)), qPrintable(rendered.pixelColor(16, 20).name()));
        if (tool == AnnotationTool::PixelateTool) {
            // A red and a blue column inside one 16 px block become the same block colour.
            QCOMPARE(rendered.pixelColor(17, 20), rendered.pixelColor(16, 20));
        } else {
            QVERIFY2(mixed(rendered.pixelColor(17, 20)), qPrintable(rendered.pixelColor(17, 20).name()));
        }
    }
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
    // Inserting starts a placement; it becomes an edit once placed.
    QVERIFY(document.placementActive());
    QCOMPARE(document.undoStackDepth(), 0);
    QVERIFY(document.commitSelectionTransform());
    QVERIFY(!document.placementActive());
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
    const auto shape = drawRectangle(document, {2, 2, 16, 16}, Qt::red);
    // D39: embedding goes where paint goes. A new layer from the panel is the explicit target.
    const auto target = document.createRasterLayer();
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

    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);
    QSignalSpy rasterize(&document, &AnnotationDocument::rasterizeRequired);
    document.setContentLocked(target, true);
    document.selectLayer(target);
    const auto lockedDepth = document.undoStackDepth();
    QCOMPARE(document.embedImage(embedded, {10, 10, 4, 4}), LayerId{});
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerContentLocked);
    QCOMPARE(document.layerModel()->rowCount(), layerCount);
    QCOMPARE(document.undoStackDepth(), lockedDepth);

    // An explicitly selected smart object must be rasterized first.
    document.selectLayer(shape);
    QCOMPARE(document.embedImage(embedded, {10, 10, 4, 4}), LayerId{});
    QCOMPARE(rasterize.count(), 1);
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
    // The band starts once the press becomes a drag; a click on empty canvas only deselects.
    sendMouse(viewport, QEvent::MouseMove, {34, 0}, Qt::NoButton, Qt::LeftButton);
    QVERIFY(viewport.rubberBandActive());
    sendMouse(viewport, QEvent::MouseButtonRelease, {34, 0}, Qt::LeftButton, Qt::NoButton);
    QVERIFY(!viewport.rubberBandActive());
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    QCOMPARE(document.primaryLayerId(), middle);

    // D30: a plain Select drag starting on a selected object moves the whole selection, as one
    // undo step, without opening a transform session.
    const auto beforeMove = document.selectionGeometryBounds();
    const auto depthBeforeMove = document.undoStackDepth();
    sendMouse(viewport, QEvent::MouseButtonPress, {24, 6}, Qt::LeftButton, Qt::LeftButton);
    sendMouse(viewport, QEvent::MouseMove, {30, 14}, Qt::NoButton, Qt::LeftButton);
    QVERIFY(!document.transformActive());
    QCOMPARE(document.selectionGeometryBounds(), beforeMove.translated(6, 8));
    sendMouse(viewport, QEvent::MouseButtonRelease, {30, 14}, Qt::LeftButton, Qt::NoButton);
    QCOMPARE(document.undoStackDepth(), depthBeforeMove + 1);
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    document.undo();
    QCOMPARE(document.selectionGeometryBounds(), beforeMove);
    QCOMPARE(selectedIds(document), QList<LayerId>({middle, left}));
    document.redo();
    QCOMPARE(document.selectionGeometryBounds(), beforeMove.translated(6, 8));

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

void AnnotationModelTest::joinPreservesAntialiasedEdges_data()
{
    QTest::addColumn<QColor>("baseColor");
    QTest::addColumn<QLineF>("highlight");
    QTest::addColumn<int>("dpr");
    const QLineF outside(100, 420, 700, 420);
    QTest::newRow("white") << QColor(Qt::white) << outside << 1;
    QTest::newRow("red") << QColor(Qt::red) << outside << 1;
    QTest::newRow("light-gray") << QColor(240, 240, 240) << outside << 1;
    QTest::newRow("dark-gray") << QColor(43, 43, 43) << outside << 1;
    QTest::newRow("blue-gray") << QColor(24, 57, 91) << outside << 1;
    QTest::newRow("transparent") << QColor(Qt::transparent) << outside << 1;
    QTest::newRow("gap") << QColor(Qt::white) << QLineF(310, 200, 360, 200) << 1;
    // Yellow preserves the red channel at the diamond's affected edge pixels (444,204) and (445,203).
    QTest::newRow("across-diamond") << QColor(Qt::white) << QLineF(430, 204, 465, 204) << 1;
    QTest::newRow("high-dpi") << QColor(Qt::white) << outside << 2;
}

void AnnotationModelTest::joinPreservesAntialiasedEdges()
{
    QFETCH(QColor, baseColor);
    QFETCH(QLineF, highlight);
    QFETCH(int, dpr);
    AnnotationDocument document;
    QImage base(800 * dpr, 500 * dpr, QImage::Format_ARGB32_Premultiplied);
    base.setDevicePixelRatio(dpr);
    base.fill(baseColor);
    QVERIFY(document.setBaseImage(base));
    const auto baseId = document.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong();
    auto *tool = document.tool();
    const auto draw = [&](AnnotationTool::Tool type, QPointF from, QPointF to) {
        tool->setType(type);
        tool->setFillColor(Qt::red);
        tool->setStrokeColor(Qt::black);
        tool->setStrokeWidth(2);
        tool->setShadow(true);
        document.beginItem(from);
        document.continueItem(to);
        document.finishItem();
        return document.selectedLayerId();
    };
    const auto rectangle = draw(AnnotationTool::RectangleTool, {88, 92}, {251, 227});
    const auto diamond = draw(AnnotationTool::DiamondTool, {422, 149}, {592, 299});
    // The editable highlighter stays above the join, including when it crosses the gap or a shape.
    document.setStrokesAsLayers(true);
    tool->setType(AnnotationTool::HighlighterTool);
    tool->setStrokeWidth(4);
    tool->setStrokeColor(Qt::yellow);
    document.beginItem(highlight.p1());
    document.continueItem(highlight.p2());
    document.finishItem();
    const auto highlightId = document.selectedLayerId();
    QVERIFY(highlightId);
    document.deselectItem();
    document.setLayerHidden(baseId, true);
    const auto coverage = document.annotationsImage().convertToFormat(QImage::Format_Alpha8);
    document.setLayerHidden(baseId, false);
    document.selectLayer(rectangle);
    document.toggleLayerSelection(diamond);
    const auto rgba = [&] {
        return document.renderToImage().convertToFormat(QImage::Format_RGBA8888);
    };
    const auto before = rgba();
    const QPoint centre(507 * dpr, 224 * dpr);
    const QPoint gap(350 * dpr, 200 * dpr);
    QCOMPARE(before.pixelColor(centre), QColor(Qt::red));
    const auto merged = document.mergeSelectedItems();
    QVERIFY(merged);
    QCOMPARE(document.layerCount(), 3);
    QCOMPARE(document.layerModel()->data(document.layerModel()->index(1), LayerModel::LayerIdRole).toULongLong(), merged);
    QCOMPARE(document.layerModel()->index(1).data(LayerModel::KindRole).toInt(), int(LayerKind::Raster));
    QCOMPARE(rgba(), before);
    document.undo();
    QCOMPARE(document.layerCount(), 4);
    QCOMPARE(rgba(), before);
    document.redo();
    QCOMPARE(rgba(), before);

    // Neither the space between the shapes nor the partially covered edges may absorb the base.
    document.setLayerHidden(baseId, true);
    QCOMPARE(document.annotationsImage().convertToFormat(QImage::Format_Alpha8), coverage);
    document.setLayerHidden(highlightId, true);
    QCOMPARE(rgba().pixelColor(gap).alpha(), 0);
    document.selectLayer(merged);
    tool->setType(AnnotationTool::EraserTool);
    tool->setStrokeWidth(10);
    document.beginItem({490, 224});
    document.continueItem({520, 224});
    document.finishItem();
    QCOMPARE(rgba().pixelColor(centre).alpha(), 0);
    document.undo();
    QCOMPARE(rgba().pixelColor(centre), QColor(Qt::red));
    // A new canvas colour shows through the gaps: no copy of the old base sits in the raster.
    document.setCanvasBackground(Qt::green);
    QCOMPARE(rgba().pixelColor(gap), QColor(Qt::green));
    QCOMPARE(rgba().pixelColor(300 * dpr, 260 * dpr), QColor(Qt::green));
}

// Keep the whole overlap uniform: even a cosmetic outline would add another translucent pass.
static LayerId drawJoinFill(AnnotationDocument &document, const QColor &color)
{
    auto *tool = document.tool();
    tool->setType(AnnotationTool::RectangleTool);
    const bool hadShadow = tool->hasShadow();
    tool->setShadow(false);
    tool->setStrokeColor(Qt::transparent);
    tool->setFillColor(color);
    document.beginItem({16, 16});
    document.continueItem({80, 80});
    document.finishItem();
    tool->setShadow(hadShadow);
    return document.selectedLayerId();
}

void AnnotationModelTest::joinPreservesPixelateSample()
{
    AnnotationDocument document;
    QImage base(96, 96, QImage::Format_ARGB32_Premultiplied);
    base.fill(QColor(128, 128, 128, 4)); // Premultiplied gray 2, alpha 4.
    QVERIFY(document.setBaseImage(base));
    document.setCanvasBackground(Qt::white);
    const auto lower = drawJoinFill(document, QColor(2, 2, 2, 128));
    const auto upper = drawJoinFill(document, QColor(2, 2, 2, 128));
    const auto paint = document.createRasterLayer();
    QVERIFY(paint);

    // Pixelate samples the stack over white, then bakes the result on release. Repeat the
    // gesture above the joined layers rather than comparing an already frozen effect tile.
    const auto pixelate = [&] {
        document.selectLayer(paint);
        document.tool()->setType(AnnotationTool::PixelateTool);
        document.tool()->setStrength(1);
        document.beginItem({8, 8});
        document.continueItem({88, 88});
        QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), int(LayerKind::Pixelate));
    };
    pixelate();
    const auto before = document.renderToImage();
    QCOMPARE(before.pixelColor(48, 48), QColor(64, 64, 64));
    document.finishItem();
    QCOMPARE(document.renderToImage(), before);
    document.undo();
    document.selectLayer(lower);
    document.toggleLayerSelection(upper);
    QVERIFY(document.mergeSelectedItems());
    pixelate();
    QCOMPARE(document.renderToImage(), before);
    document.finishItem();
    QCOMPARE(document.renderToImage(), before);
}

void AnnotationModelTest::joinPreservesOverlappingFills()
{
    AnnotationDocument document;
    QImage base(96, 96, QImage::Format_ARGB32_Premultiplied);
    base.fill(QColor(208, 208, 208));
    QVERIFY(document.setBaseImage(base));
    QVERIFY(document.resizeCanvas({-7, -5, 103, 101}));
    const auto lower = drawJoinFill(document, QColor(26, 26, 26, 155));
    const auto upper = drawJoinFill(document, QColor(0, 0, 0, 9));
    document.selectLayer(lower);
    document.toggleLayerSelection(upper);
    // Separate passes round to 95; the transparent bake (gray 15, alpha 159) lands at 93.
    const auto before = document.renderToImage();
    QCOMPARE(before.pixelColor(55, 53), QColor(95, 95, 95));
    QVERIFY(document.mergeSelectedItems());
    QCOMPARE(document.renderToImage(), before);
    document.undo();
    QCOMPARE(document.renderToImage(), before);
    document.redo();
    QCOMPARE(document.renderToImage(), before);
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
    // Visibility is document state: one undo step.
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QVERIFY(document.isLayerHidden(id));
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::transparent));
    QVERIFY(!document.itemsAt({8, 8, 0, 0}).contains(id));
    document.selectItems({0, 0, 32, 32});
    QVERIFY(!selectedIds(document).contains(id));
    // Still selectable from the Layers panel, but not painted into.
    document.selectLayer(id);
    QCOMPARE(document.primaryLayerId(), id);
    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.beginItem({4, 4});
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerHidden);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QVERIFY(!document.isLayerHidden(id));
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
    const auto layers = document.layerCount();
    QSignalSpy required(&document, &AnnotationDocument::rasterizeRequired);
    // D26(b): an explicitly selected smart object asks to be rasterized and draws nothing.
    document.selectLayer(id);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, 4});
    document.continueItem({20, 20});
    document.finishItem();
    QCOMPARE(required.count(), 1);
    QCOMPARE(required.first().first().toULongLong(), id);
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.layerCount(), layers);

    // D27 "Yes": rasterize, and the layer stays the target of the next stroke.
    document.rasterizeLayer(id);
    QCOMPARE(document.primaryLayerId(), id);
    const auto row = document.layerModel()->index(0);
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

    // Property-locked layers stay selectable; their geometry and style are read-only.
    document.selectLayer(first);
    QCOMPARE(selectedIds(document), QList<LayerId>({first}));
    QVERIFY(!document.beginSelectionTransform());
    QMatrix4x4 translation;
    translation.translate(5, 5);
    document.applySelectionTransform(translation);
    QVERIFY(!document.commitSelectionTransform());
    document.selectedItemWrapper()->setFillColor(Qt::green);
    document.selectedItemWrapper()->applyTransform(translation);
    QVERIFY(!document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.undoStackDepth(), depth);

    document.toggleLayerSelection(second);
    QCOMPARE(selectedIds(document).size(), 2);
    QVERIFY(!document.beginSelectionTransform());
    document.applySelectionTransform(translation);
    QVERIFY(!document.commitSelectionTransform());
    document.deselectItem();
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
    const auto depth = document.undoStackDepth();
    document.undo();
    QVERIFY(!document.transformActive());
    QCOMPARE(document.selectionGeometryBounds(), original.translated(6, 0));
    QCOMPARE(document.undoStackDepth(), depth);
    document.undo();
    QCOMPARE(document.selectionGeometryBounds(), original);
}

void AnnotationModelTest::selectionChangeCommitsWrapperEdits()
{
    AnnotationDocument document;
    QImage base(32, 16, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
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

    // D32 layer lock: clicks fall through, so marquee selection starts on it.
    QVERIFY(document.itemsAt({16, 16, 0, 0}).isEmpty());
    document.selectItems({0, 0, 32, 32});
    QVERIFY(selectedIds(document).isEmpty());

    // It stays selectable from the Layers panel, and is not deletable.
    document.selectLayer(screenshot);
    QCOMPARE(document.primaryLayerId(), screenshot);
    document.deleteSelectedItem();
    QCOMPARE(model->rowCount(), 1);

    // Painting into it is refused with the reason, and nothing is drawn.
    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::blue);
    document.tool()->setStrokeWidth(4);
    document.beginItem({6, 6});
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(0).toULongLong(), screenshot);
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerContentLocked);
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);

    // The locks are independent, undoable switches; the base may be unlocked like any layer.
    document.setLayerLocked(screenshot, false);
    QVERIFY(!document.isLayerLocked(screenshot));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.beginItem({6, 6});
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(rejected.count(), 2);
    document.setContentLocked(screenshot, false);
    document.selectLayer(screenshot);
    document.beginItem({6, 6});
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(rejected.count(), 2);
    QCOMPARE(model->rowCount(), 1);
    QVERIFY(document.renderToImage() != before);
    document.undo();
    QCOMPARE(document.renderToImage(), before);
    document.undo();
    document.undo();
    QVERIFY(document.isLayerLocked(screenshot));
    QVERIFY(document.isContentLocked(screenshot));

    // No lock blocks z-order.
    document.deselectItem();
    drawRectangle(document, {4, 4, 10, 10}, Qt::blue);
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::blue));
    QVERIFY(document.moveLayer(screenshot, 1));
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::blue));

    // Merging into the screenshot needs both its layer and content locks lifted.
    AnnotationDocument manual;
    manual.setBaseImage(base);
    auto *manualModel = manual.layerModel();
    const auto manualScreenshot = manualModel->data(manualModel->index(0), LayerModel::LayerIdRole).toULongLong();
    const auto stroke = drawRectangle(manual, {4, 4, 10, 10}, Qt::green);
    manual.selectLayer(stroke);
    manual.toggleLayerSelection(manualScreenshot);
    QCOMPARE(selectedIds(manual), QList<LayerId>({stroke, manualScreenshot}));
    QVERIFY(!manual.canMergeSelection());
    QCOMPARE(manual.mergeSelectionError(), QStringLiteral("Unlock the content of every selected layer before merging."));
    manual.setContentLocked(manualScreenshot, false);
    QVERIFY(!manual.canMergeSelection());
    manual.setLayerLocked(manualScreenshot, false);
    QVERIFY(manual.canMergeSelection());
    QCOMPARE(manual.mergeSelectedItems(), manualScreenshot);
    QCOMPARE(manualModel->rowCount(), 1);
    // The surviving layer is still the screenshot.
    QCOMPARE(manualModel->data(manualModel->index(0), LayerModel::LayerIdRole).toULongLong(), manualScreenshot);
    QCOMPARE(manual.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    manual.undo();
    QCOMPARE(manualModel->rowCount(), 2);
    manual.redo();
    QCOMPARE(manualModel->rowCount(), 1);
    QCOMPARE(manual.renderToImage().pixelColor(8, 8), QColor(Qt::green));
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
    // A host reacting to the edit can reselect the same layer before finishItem restores
    // the history selection. Check the properties there: waiting for finishItem to return
    // would let the later refresh conceal a broken same-id selection.
    LayerId reselected = 0;
    const auto connection = connect(&document, &AnnotationDocument::repaintNeeded, &document, [&] {
        auto *wrapper = document.selectedItemWrapper();
        if (document.undoStackDepth() != 1 || !document.primaryLayerId() || wrapper->hasSelection()) {
            return;
        }
        reselected = document.primaryLayerId();
        document.selectLayer(reselected);
        QVERIFY(wrapper->hasSelection());
        QVERIFY(wrapper->options() & AnnotationTool::StrokeOption);
        QVERIFY(wrapper->options() & AnnotationTool::FillOption);
    });
    const auto rectangle = drawRectangle(document, {4, 4, 16, 16}, Qt::red);
    disconnect(connection);
    QVERIFY(reselected);
    QCOMPARE(reselected, rectangle);

    document.deselectItem();
    QVERIFY(!document.selectedItemWrapper()->hasSelection());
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
    // Once a canvas exists its background is document state, recorded like any other edit.
    blank.setCanvasBackground(Qt::green);
    QCOMPARE(blank.undoStackDepth(), 1);

    QVERIFY(blank.resizeCanvas({-0.2, -0.2, 4.4, 3.4}));
    QCOMPARE(blank.canvasRect(), QRectF(-0.5, -0.5, 5, 4));
    QCOMPARE(blank.undoStackDepth(), 2);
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
    QVERIFY(document.commitSelectionTransform());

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

static void paintStroke(AnnotationDocument &document, int y)
{
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, qreal(y)});
    document.continueItem({28, qreal(y)});
    document.finishItem();
}

// A rotated raster stays pickable everywhere it is visibly painted, also where a probe misses
// every source pixel's centre: a 2×2 raster enlarged 16× and turned 45°, probed at its centre,
// where four enlarged pixels meet.
void AnnotationModelTest::enlargedRotatedRasterIsPickable()
{
    AnnotationDocument document;
    QImage base(240, 240, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setShadow(false);
    const auto square = drawRectangle(document, {119, 119, 2, 2}, Qt::red);
    document.rasterizeLayer(square);
    document.selectLayer(square);
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 grow;
    grow.scale(16, 16);
    document.applySelectionTransform(grow);
    QMatrix4x4 turn;
    turn.rotate(45, 0, 0, 1);
    document.applySelectionTransform(turn);
    document.commitSelectionTransform();
    QCOMPARE(document.renderToImage().pixelColor(120, 120), QColor(Qt::red));
    // The rasterized square includes its stroke, so its turned size is read, not assumed.
    const auto bounds = document.selectionBounds();
    QVERIFY(bounds.width() > 40);
    document.deselectItem();
    QVERIFY(document.itemsAt({116, 116, 8, 8}).contains(square));
    document.selectItems({118, 118, 4, 4});
    QCOMPARE(document.selectedLayerIds(), QVariantList{QVariant::fromValue(square)});
    // A corner of the bounding box lies clear of the turned square; the probe finds nothing there.
    QVERIFY(!document.itemsAt({bounds.right() - 5, bounds.top() + 1, 4, 4}).contains(square));
}

void AnnotationModelTest::paintPreviewAndUndoFollowTheTarget()
{
    AnnotationDocument document;
    QImage base(64, 64, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto paint = document.createRasterLayer();
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setShadow(false);
    paintStroke(document, 6);
    const auto start = document.renderToImage();
    paintStroke(document, 42);
    const auto both = document.renderToImage();
    document.undo();
    QCOMPARE(document.renderToImage(), start);
    document.redo();
    QCOMPARE(document.renderToImage(), both);

    const auto shape = drawRectangle(document, {8, 16, 12, 12}, Qt::blue);
    document.selectItems({6, 14, 16, 16});
    QCOMPARE(document.selectedLayerIds(), QVariantList{QVariant::fromValue(shape)});
    document.selectItems({6, 4, 16, 26});
    QVERIFY(document.selectedLayerIds().contains(QVariant::fromValue(paint)));
    document.selectLayer(paint);
    const auto before = document.renderToImage();
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.beginItem({3, 22});
    // Freehand smooths towards each point, so the second event carries the stroke past x = 40.
    document.continueItem({55, 22});
    document.continueItem({55, 22});
    const auto preview = document.annotationsImage();
    QCOMPARE(preview.pixelColor(12, 22), QColor(Qt::blue));
    QCOMPARE(preview.pixelColor(40, 22), QColor(Qt::red)); // Clear of the rectangle's shadow.
    document.finishItem();
    // On release the stroke is burned in exactly where it was previewed: under the shape.
    QCOMPARE(document.annotationsImage().pixelColor(12, 22), QColor(Qt::blue));
    QCOMPARE(document.annotationsImage().pixelColor(40, 22), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage(), before);
    document.redo();
    QCOMPARE(document.annotationsImage().pixelColor(12, 22), QColor(Qt::blue));
    QCOMPARE(document.annotationsImage().pixelColor(40, 22), QColor(Qt::red));
    document.setLayerHidden(shape, true);
    QCOMPARE(document.renderToImage().pixelColor(12, 22), QColor(Qt::red));
}

void AnnotationModelTest::shortStrokesOnLargeLayer_data()
{
    QTest::addColumn<qreal>("dpr");
    QTest::newRow("1x") << 1.0;
    QTest::newRow("2x") << 2.0;
    QTest::newRow("1.5x") << 1.5;
}

void AnnotationModelTest::shortStrokesOnLargeLayer()
{
    QFETCH(qreal, dpr);
    AnnotationDocument document;
    QImage base(QSize(1024, 480) * dpr, QImage::Format_ARGB32_Premultiplied);
    base.setDevicePixelRatio(dpr);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto id = document.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong();
    document.setLayerLocked(id, false);
    document.setContentLocked(id, false);
    document.selectLayer(id);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setShadow(false);
    const auto initial = document.renderToImage();
    const auto depth = document.undoStackDepth();
    constexpr int count = 64;
    const auto at = [dpr](int y) {
        return (QPointF(10, y) * dpr).toPoint();
    };
    // The first stroke turns the screenshot into a paint layer, a whole new raster.
    paintStroke(document, 6);
    const auto afterFirst = document.renderToImage();
    for (int i = 1; i < count; ++i) {
        paintStroke(document, 6 + i * 7);
    }
    QCOMPARE(document.layerCount(), 1);
    QCOMPARE(document.undoStackDepth(), depth + count);
    const auto result = document.renderToImage();
    for (int i = count - 1; i >= 0; --i) {
        QCOMPARE(result.pixelColor(at(6 + i * 7)), QColor(Qt::red));
        if (i == 0) {
            // Every patch has been undone; what is left is exactly the first stroke.
            QCOMPARE(document.renderToImage(), afterFirst);
        } else {
            // Each later stroke keeps only its own pixels, before and after, in history: no
            // copy of the layer (almost 2 MiB at 1x).
            const auto *transaction = document.d->history.undoTransaction();
            QVERIFY(transaction);
            const AutoJoinLayer *join = nullptr;
            for (const auto &delta : transaction->deltas) {
                if (const auto *candidate = std::get_if<AutoJoinLayer>(&delta)) {
                    join = candidate;
                }
            }
            QVERIFY(join && join->patch);
            QVERIFY(std::get<Traits::Image::Opt>(join->before.traits())->pixels.isNull());
            QVERIFY(std::get<Traits::Image::Opt>(join->after.traits())->pixels.isNull());
            const auto bytes = join->patch->beforePixels.sizeInBytes() + join->patch->afterPixels.sizeInBytes();
            QVERIFY2(bytes < 16 * 1024 * dpr * dpr, qPrintable(QStringLiteral("a stroke keeps %1 bytes").arg(bytes)));
        }
        document.undo();
    }
    QCOMPARE(document.renderToImage(), initial);
    for (int i = 0; i < count; ++i) {
        document.redo();
    }
    QCOMPARE(document.renderToImage(), result);
}

void AnnotationModelTest::paintAccumulatesAcrossGestures()
{
    AnnotationDocument document;
    QImage base(48, 48, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    auto *model = document.layerModel();
    for (int y : {6, 12, 18}) {
        paintStroke(document, y);
        QCOMPARE(document.layerCount(), 2);
        QCOMPARE(model->index(0).data(LayerModel::LabelRole).toString(), QStringLiteral("Paint 1"));
        QCOMPARE(document.renderToImage().pixelColor(10, y), QColor(Qt::red));
    }
    QCOMPARE(document.undoStackDepth(), 3);
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 18), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::red));
    document.undo();
    document.undo();
    QCOMPARE(document.layerCount(), 1);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::white));
    document.redo();
    const auto first = model->index(0).data(LayerModel::LayerIdRole).toULongLong();
    const auto shape = drawRectangle(document, {30, 30, 10, 10}, Qt::blue);
    paintStroke(document, 12);
    paintStroke(document, 18);
    QCOMPARE(document.layerCount(), 4);
    QCOMPARE(model->index(0).data(LayerModel::LabelRole).toString(), QStringLiteral("Paint 2"));
    document.selectLayer(first);
    paintStroke(document, 24);
    paintStroke(document, 30);
    QCOMPARE(document.primaryLayerId(), first);
    QCOMPARE(document.layerCount(), 4);
    document.setLayerHidden(first, true);
    QCOMPARE(document.renderToImage().pixelColor(10, 30), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::red));
    document.selectLayer(shape);
    const int depth = document.undoStackDepth();
    QSignalSpy prompt(&document, &AnnotationDocument::rasterizeRequired);
    paintStroke(document, 24);
    QCOMPARE(prompt.size(), 1);
    QCOMPARE(document.layerCount(), 4);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.primaryLayerId(), shape);
    document.rasterizeLayer(shape);
    paintStroke(document, 24);
    QCOMPARE(document.primaryLayerId(), shape);
    QCOMPARE(document.layerCount(), 4);
    QCOMPARE(document.renderToImage().pixelColor(10, 24), QColor(Qt::red));
}

void AnnotationModelTest::lostReleaseUsesTheSamePaintPolicy()
{
    AnnotationDocument document;
    QImage base(48, 48, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    paintStroke(document, 6);
    document.beginItem({4, 12});
    document.continueItem({28, 12});
    paintStroke(document, 18);
    QCOMPARE(document.layerCount(), 2);
    QCOMPARE(document.undoStackDepth(), 3);
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(10, 18), QColor(Qt::white));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::white));
}

void AnnotationModelTest::canvasChangesAreAtomic()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    QVERIFY(document.setBaseImage(base));
    drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    const auto layers = document.layerCount();

    // A replacement that cannot be loaded leaves the document as it was.
    QVERIFY(!document.setBaseImage(QImage()));
    QVERIFY(!document.setBaseImage(QStringLiteral("/nonexistent/kollage-test.png")));
    QVERIFY(!document.setBaseImage(QUrl(QStringLiteral("https://example.invalid/a.png"))));
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.layerCount(), layers);

    // A placement whose canvas growth cannot be allocated is refused as a whole.
    QImage far(4, 4, QImage::Format_ARGB32_Premultiplied);
    far.fill(Qt::blue);
    QVERIFY(document.insertImage(far, QPointF(2e7, 2e7)));
    QVERIFY(!document.commitSelectionTransform());
    QVERIFY(!document.placementActive());
    QVERIFY(!document.transformActive());
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 32, 32));
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.renderToImage(), before);
}

void AnnotationModelTest::selectionAndLockHistory()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto lower = document.createRasterLayer();
    document.createRasterLayer();

    // The explicit choice of a paint target survives drawing an object and undoing it.
    document.selectLayer(lower);
    drawRectangle(document, {20, 20, 8, 8}, Qt::blue);
    document.undo();
    QCOMPARE(document.primaryLayerId(), lower);
    const auto layers = document.layerCount();
    paintStroke(document, 6);
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.primaryLayerId(), lower);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));
    // Clicking a paint layer means clicking its paint, not the empty box around it. The second
    // stroke has no shadow so the gap between the two strokes is truly empty.
    const bool hadShadow = document.tool()->hasShadow();
    document.tool()->setShadow(false);
    paintStroke(document, 26);
    document.tool()->setShadow(hadShadow);
    QVERIFY(document.itemsAt({10, 6, 0, 0}).contains(lower));
    QVERIFY(document.itemsAt({10, 26, 0, 0}).contains(lower));
    QVERIFY(!document.itemsAt({10, 18, 0, 0}).contains(lower));
    // The stroke is in the lower layer, not in the empty layer above it.
    document.setLayerHidden(lower, true);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::white));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));

    // Each lock is one undo step.
    const auto depth = document.undoStackDepth();
    document.setPropertyLocked(lower, true);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QVERIFY(!document.isPropertyLocked(lower));
    document.redo();
    QVERIFY(document.isPropertyLocked(lower));

    // A hidden layer cannot be merged: its pixels would be lost.
    const auto a = drawRectangle(document, {2, 20, 6, 6}, Qt::green);
    const auto b = drawRectangle(document, {10, 20, 6, 6}, Qt::blue);
    document.setLayerHidden(a, true);
    document.selectLayer(a);
    document.toggleLayerSelection(b);
    QVERIFY(!document.canMergeSelection());
    QCOMPARE(document.mergeSelectionError(), QStringLiteral("Show every selected layer before merging."));
    document.setLayerHidden(a, false);
    document.selectLayer(b);
    document.toggleLayerSelection(a);
    QVERIFY(document.canMergeSelection());
}

void AnnotationModelTest::placementIsOneCancelableEdit()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    drawRectangle(document, {20, 20, 8, 8}, Qt::red);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    const auto layers = document.layerCount();
    QImage image(8, 8, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);

    // Esc removes the image being placed.
    QVERIFY(document.insertImage(image, QPointF(2, 2)));
    QVERIFY(document.placementActive());
    QVERIFY(document.transformActive());
    QCOMPARE(document.renderToImage(), before);
    document.cancelSelectionTransform();
    QVERIFY(!document.placementActive());
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.undoStackDepth(), depth);

    // Undo while placing takes back the placement only, not the edit before it.
    QVERIFY(document.insertImage(image, QPointF(2, 2)));
    document.undo();
    QVERIFY(!document.placementActive());
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.renderToImage(), before);

    // Enter places it as one edit.
    const auto id = document.insertImage(image, QPointF(2, 2));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.primaryLayerId(), id);
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.renderToImage(), before);
    // Redo cannot take a pending placement away, even when an earlier edit is redoable.
    QVERIFY(document.insertImage(image, QPointF(2, 2)));
    document.redo();
    QVERIFY(document.placementActive());
    QCOMPARE(document.redoStackDepth(), 1);
    document.cancelSelectionTransform();

    // With auto-join on, a placement beyond the edge still grows the canvas, in the same edit.
    document.setAutoJoinEnabled(true);
    document.deselectItem();
    QVERIFY(document.insertImage(image, QPointF(28, 2)));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 36, 32));
    QCOMPARE(document.renderToImage().pixelColor(34, 4), QColor(Qt::blue));
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 32, 32));
    QCOMPARE(document.renderToImage(), before);

    // Delete cancels the paste instead of placing it, then deleting the restored paint target.
    const auto paint = document.createRasterLayer();
    paintStroke(document, 14);
    const auto painted = document.renderToImage();
    const auto paintedDepth = document.undoStackDepth();
    QVERIFY(document.insertImage(image, QPointF(2, 2)));
    document.deleteSelectedItem();
    QVERIFY(!document.placementActive());
    QCOMPARE(document.primaryLayerId(), paint);
    QCOMPARE(document.undoStackDepth(), paintedDepth);
    QCOMPARE(document.renderToImage(), painted);

    // A command that accepts the placement uses the grown canvas, not the old extent.
    QVERIFY(document.insertImage(image, QPointF(28, 2)));
    QMatrix4x4 mirror;
    mirror.scale(-1, 1);
    document.applyTransform(mirror);
    QVERIFY(!document.placementActive());
    QCOMPARE(document.renderToImage().width(), 36);
    QCOMPARE(document.renderToImage().pixelColor(1, 4), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(34, 4), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.renderToImage(), painted);
}

void AnnotationModelTest::smartAutoJoinAndEditableStrokes()
{
    AnnotationDocument document;
    QImage base(48, 48, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto baseLayers = document.layerCount();
    QVERIFY(!document.autoJoinEnabled());
    QVERIFY(!document.strokesAsLayers());

    // D29: finished smart objects are burned into the paint target.
    document.setAutoJoinEnabled(true);
    drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    QCOMPARE(document.layerCount(), baseLayers + 1);
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::LabelRole).toString(), QStringLiteral("Paint 1"));
    drawRectangle(document, {20, 2, 8, 8}, Qt::blue);
    QCOMPARE(document.layerCount(), baseLayers + 1);
    const auto joined = document.renderToImage();
    QCOMPARE(joined.pixelColor(4, 4), QColor(Qt::red));
    QCOMPARE(joined.pixelColor(24, 4), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(24, 4), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::red));

    // D28: strokes as layers stay editable objects, auto-join or not.
    document.setStrokesAsLayers(true);
    const auto layers = document.layerCount();
    paintStroke(document, 30);
    paintStroke(document, 40);
    QCOMPARE(document.layerCount(), layers + 2);
    QVERIFY(document.selectedItemWrapper()->hasSelection());
    QVERIFY(document.selectedItemWrapper()->options().testFlag(AnnotationTool::StrokeOption));
    document.selectedItemWrapper()->setStrokeColor(Qt::green);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.renderToImage().pixelColor(10, 40), QColor(Qt::green));
    QCOMPARE(document.renderToImage().pixelColor(10, 30), QColor(Qt::red));
}

void AnnotationModelTest::wrapperNotifiesOnReplacement()
{
    AnnotationDocument document;
    QImage base(32, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto red = drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    const auto blue = drawRectangle(document, {12, 2, 8, 8}, Qt::blue);
    auto *wrapper = document.selectedItemWrapper();

    // The wrapper object stays; its properties announce the item they now describe.
    document.selectLayer(red);
    QSignalSpy fillChanged(wrapper, &SelectedItemWrapper::fillColorChanged);
    document.selectLayer(blue);
    QVERIFY(fillChanged.count() >= 1);
    QCOMPARE(wrapper->fillColor(), QColor(Qt::blue));

    // Replacing the document drops a selected base image from the wrapper.
    const auto baseId = document.layerModel()->index(document.layerModel()->rowCount() - 1).data(LayerModel::LayerIdRole).toULongLong();
    document.selectLayer(baseId);
    QVERIFY(wrapper->isImage());
    QSignalSpy itemChanged(wrapper, &SelectedItemWrapper::selectedItemChanged);
    QImage replacement(16, 16, QImage::Format_ARGB32_Premultiplied);
    replacement.fill(Qt::black);
    QVERIFY(document.setBaseImage(replacement));
    QVERIFY(!wrapper->hasSelection());
    QVERIFY(!wrapper->isImage());
    QVERIFY(itemChanged.count() >= 1);
}

void AnnotationModelTest::groupTransformHandlesEmptyLayers()
{
    AnnotationDocument document;
    QImage base(48, 32, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    const auto rect = drawRectangle(document, {2, 2, 8, 8}, Qt::red);
    const auto empty = document.createRasterLayer();
    QCOMPARE(document.primaryLayerId(), empty);
    document.toggleLayerSelection(rect);
    const auto bounds = document.selectionGeometryBounds();
    QCOMPARE(bounds, QRectF(2, 2, 8, 8));
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 translation;
    translation.translate(10, 0);
    document.applySelectionTransform(translation);
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.selectionGeometryBounds(), bounds.translated(10, 0));
    QCOMPARE(document.renderToImage().pixelColor(14, 4), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::red));

    // A corner resize is a scale about the group centre, the path that used to dereference the
    // empty layer's missing geometry.
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 scale;
    scale.scale(2, 2);
    document.applySelectionTransform(scale);
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.selectionGeometryBounds(), QRectF(-2, -2, 16, 16));
    QCOMPARE(document.renderToImage().pixelColor(12, 12), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.selectionGeometryBounds(), bounds);
}

void AnnotationModelTest::numberEditsDoNotRewindCounter()
{
    AnnotationDocument document;
    QImage base(48, 48, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    document.tool()->setType(AnnotationTool::NumberTool);
    const auto first = document.tool()->number();
    for (const QPointF point : {QPointF(8, 8), QPointF(24, 8)}) {
        document.beginItem(point);
        document.finishItem();
    }
    QCOMPARE(document.tool()->number(), first + 2);
    const auto stamp = document.itemsAt({8, 8, 0, 0}).value(0);
    QVERIFY(stamp);
    document.selectLayer(stamp);
    document.selectedItemWrapper()->setNumber(first + 7);
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    // Undoing an edit of an existing stamp does not touch the next number.
    document.undo();
    QCOMPARE(document.tool()->number(), first + 2);
    document.redo();
    QCOMPARE(document.tool()->number(), first + 2);
    // Undoing a placed stamp does.
    document.undo();
    document.undo();
    QCOMPARE(document.tool()->number(), first + 1);
}

void AnnotationModelTest::centredDrawingKeepsItsAnchor()
{
    AnnotationDocument document;
    QImage base(48, 48, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    document.setBaseImage(base);
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setStrokeWidth(0);
    document.beginItem({20, 20});
    document.continueItem({30, 25}, AnnotationDocument::ContinueOption::CenterResize);
    document.continueItem({26, 28}, AnnotationDocument::ContinueOption::CenterResize);
    document.continueItem({24, 23}, AnnotationDocument::ContinueOption::CenterResize);
    document.finishItem();
    const auto bounds = document.selectedItemWrapper()->geometryPath().boundingRect();
    QCOMPARE(bounds.center(), QPointF(20, 20));
    QCOMPARE(bounds.size(), QSizeF(8, 6));
}

static QImage filledImage(const QSize &size, const QColor &color)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    return image;
}

void AnnotationModelTest::documentStateEditsNotifyAndDirty()
{
    AnnotationDocument document;
    const auto base = filledImage({32, 32}, Qt::white);
    QVERIFY(document.setBaseImage(base));
    drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    QVERIFY(document.isModified());

    // Replacing the base image starts a fresh, clean document, and says so.
    QSignalSpy modified(&document, &AnnotationDocument::modifiedChanged);
    QVERIFY(document.setBaseImage(base));
    QVERIFY(!document.isModified());
    QCOMPARE(modified.count(), 1);
    QVERIFY(document.setBaseImage(base));
    QCOMPARE(modified.count(), 1);

    // Visibility and each lock are edits: they dirty a saved document and undo back to clean.
    const auto rect = drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    document.setModified(false);
    modified.clear();
    using Setter = void (AnnotationDocument::*)(LayerId, bool);
    for (const Setter setter : {&AnnotationDocument::setLayerHidden,
                                &AnnotationDocument::setLayerLocked,
                                &AnnotationDocument::setContentLocked,
                                &AnnotationDocument::setPropertyLocked}) {
        (document.*setter)(rect, true);
        QVERIFY(document.isModified());
        QCOMPARE(modified.count(), 1);
        document.undo();
        QVERIFY(!document.isModified());
        QCOMPARE(modified.count(), 2);
        modified.clear();
    }

    // So is the canvas colour, and undo and redo announce the colour they restore.
    QSignalSpy background(&document, &AnnotationDocument::canvasBackgroundChanged);
    const auto originalBackground = document.canvasBackground();
    document.setCanvasBackground(Qt::green);
    QCOMPARE(background.count(), 1);
    QVERIFY(document.isModified());
    document.undo();
    QCOMPARE(document.canvasBackground(), originalBackground);
    QCOMPARE(background.count(), 2);
    QVERIFY(!document.isModified());
    document.redo();
    QCOMPARE(document.canvasBackground(), QColor(Qt::green));
    QCOMPARE(background.count(), 3);

    // A lock decides whether Join Selected is possible, so changing one re-announces it.
    const auto other = drawRectangle(document, {14, 4, 8, 8}, Qt::blue);
    document.selectLayer(rect);
    document.toggleLayerSelection(other);
    QVERIFY(document.canMergeSelection());
    QSignalSpy selection(&document, &AnnotationDocument::selectionChanged);
    document.setContentLocked(rect, true);
    QVERIFY(selection.count() >= 1);
    QVERIFY(!document.canMergeSelection());
}

void AnnotationModelTest::selectionNotifiesOnEveryRoute()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({48, 48}, Qt::white));
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setStrokeWidth(6);
    document.tool()->setStrokeColor(Qt::blue);
    document.tool()->setFillColor(Qt::red);
    document.beginItem({4, 4});
    document.continueItem({16, 16});
    document.finishItem();
    const auto thick = document.selectedLayerId();
    const auto thin = drawRectangle(document, {24, 24, 10, 10}, Qt::green);
    auto *wrapper = document.selectedItemWrapper();

    // The wrapper object is never replaced, so each of its properties has to announce the item
    // it describes now, on every route by which the selection changes.
    using Notifier = void (SelectedItemWrapper::*)();
    const QList<Notifier> notifiers{&SelectedItemWrapper::strokeWidthChanged,
                                    &SelectedItemWrapper::strokeColorChanged,
                                    &SelectedItemWrapper::fillColorChanged,
                                    &SelectedItemWrapper::strengthChanged,
                                    &SelectedItemWrapper::fontChanged,
                                    &SelectedItemWrapper::fontColorChanged,
                                    &SelectedItemWrapper::numberChanged,
                                    &SelectedItemWrapper::textChanged,
                                    &SelectedItemWrapper::shadowChanged,
                                    &SelectedItemWrapper::geometryPathChanged,
                                    &SelectedItemWrapper::mousePathChanged,
                                    &SelectedItemWrapper::transformChanged};
    std::vector<std::unique_ptr<QSignalSpy>> spies;
    for (const auto notifier : notifiers) {
        spies.push_back(std::make_unique<QSignalSpy>(wrapper, notifier));
    }
    QSignalSpy wrapperChanged(&document, &AnnotationDocument::selectedItemWrapperChanged);
    const auto clearSpies = [&] {
        wrapperChanged.clear();
        for (auto &spy : spies) {
            spy->clear();
        }
    };
    const auto everythingAnnounced = [&] {
        bool all = wrapperChanged.count() >= 1;
        for (auto &spy : spies) {
            all = all && spy->count() >= 1;
        }
        clearSpies();
        return all;
    };

    document.selectLayer(thick);
    QCOMPARE(wrapper->strokeWidth(), 6);
    clearSpies();
    document.selectLayer(thin);
    QVERIFY(everythingAnnounced());
    QCOMPARE(wrapper->strokeWidth(), 0);
    QCOMPARE(wrapper->fillColor(), QColor(Qt::green));

    QMatrix4x4 nudge;
    nudge.translate(2, 0);
    wrapper->applyTransform(nudge);
    QVERIFY(!wrapper->transform().isIdentity());
    clearSpies();
    document.deselectItem();
    QVERIFY(everythingAnnounced());
    QVERIFY(!wrapper->hasSelection());
    QCOMPARE(wrapper->options(), AnnotationTool::Options(AnnotationTool::NoOptions));
    QVERIFY(wrapper->transform().isIdentity());

    document.selectLayer(thick);
    clearSpies();
    document.deleteSelectedItem();
    QVERIFY(everythingAnnounced());
    QVERIFY(!wrapper->hasSelection());

    // Undoing the creation of the selected object returns to having nothing selected.
    document.deselectItem();
    drawRectangle(document, {4, 30, 8, 8}, Qt::blue);
    QVERIFY(wrapper->hasSelection());
    clearSpies();
    document.undo();
    QVERIFY(everythingAnnounced());
    QVERIFY(!wrapper->hasSelection());
}

void AnnotationModelTest::propertyEditsMoveTheSelectionOutline()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({96, 64}, Qt::white));
    auto *wrapper = document.selectedItemWrapper();
    QSignalSpy geometry(&document, &AnnotationDocument::selectionGeometryChanged);

    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setStrokeWidth(2);
    document.tool()->setShadow(false);
    document.beginItem({10, 10});
    document.continueItem({30, 30});
    document.finishItem();
    auto bounds = document.selectionBounds();
    geometry.clear();
    wrapper->setStrokeWidth(12);
    QVERIFY(geometry.count() >= 1);
    QVERIFY(document.selectionBounds().width() > bounds.width());

    document.deselectItem();
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({10, 40});
    wrapper->setText(QStringLiteral("Hi"));
    document.finishItem();
    QVERIFY(wrapper->hasSelection());
    bounds = document.selectionBounds();
    geometry.clear();
    auto font = wrapper->font();
    font.setPointSize(36);
    wrapper->setFont(font);
    QVERIFY(geometry.count() >= 1);
    QVERIFY(document.selectionBounds().width() > bounds.width());
    bounds = document.selectionBounds();
    geometry.clear();
    wrapper->setText(QStringLiteral("Hi there"));
    QVERIFY(geometry.count() >= 1);
    QVERIFY(document.selectionBounds().width() > bounds.width());

    document.deselectItem();
    document.tool()->setType(AnnotationTool::NumberTool);
    document.beginItem({70, 20});
    document.finishItem();
    document.selectLayer(document.itemsAt({70, 20, 0, 0}).value(0));
    QVERIFY(wrapper->options().testFlag(AnnotationTool::NumberOption));
    geometry.clear();
    wrapper->setNumber(1000);
    QVERIFY(geometry.count() >= 1);
}

void AnnotationModelTest::stateEditsSettleOpenSessions()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({64, 64}, Qt::white));
    const auto a = drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    const auto b = drawRectangle(document, {20, 4, 8, 8}, Qt::blue);

    // Hiding a member of an open transform records the transform, then drops the hidden layer
    // from the selection, instead of leaving a session with nothing behind it.
    document.selectLayer(a);
    document.toggleLayerSelection(b);
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 down;
    down.translate(0, 20);
    document.applySelectionTransform(down);
    QSignalSpy transformChanges(&document, &AnnotationDocument::transformActiveChanged);
    document.setLayerHidden(b, true);
    QVERIFY(!document.transformActive());
    QVERIFY(transformChanges.count() >= 1);
    QCOMPARE(selectedIds(document), QList<LayerId>({a}));
    QCOMPARE(document.renderToImage().pixelColor(8, 28), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::white));
    document.undo();
    QVERIFY(!document.isLayerHidden(b));
    QCOMPARE(document.renderToImage().pixelColor(24, 28), QColor(Qt::blue));

    // A lock set during a transform is set after the transform is recorded, so it stays set.
    document.selectLayer(a);
    document.toggleLayerSelection(b);
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 further;
    further.translate(0, 10);
    document.applySelectionTransform(further);
    document.setContentLocked(a, true);
    QVERIFY(!document.transformActive());
    QVERIFY(document.isContentLocked(a));
    QCOMPARE(document.renderToImage().pixelColor(8, 38), QColor(Qt::red));
    document.undo();
    QVERIFY(!document.isContentLocked(a));
    QCOMPARE(document.renderToImage().pixelColor(8, 38), QColor(Qt::red));

    // Rasterizing during a transform bakes what the canvas shows, where it shows it.
    document.selectLayer(b);
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 right;
    right.translate(20, 0);
    document.applySelectionTransform(right);
    document.rasterizeLayer(b);
    QVERIFY(!document.transformActive());
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    QCOMPARE(document.renderToImage().pixelColor(44, 38), QColor(Qt::blue));
    QCOMPARE(document.renderToImage().pixelColor(24, 38), QColor(Qt::white));

    // New Layer records a property edit still waiting in the selection first.
    document.selectLayer(a);
    document.selectedItemWrapper()->setFillColor(Qt::green);
    const auto depth = document.undoStackDepth();
    QVERIFY(document.createRasterLayer());
    QCOMPARE(document.undoStackDepth(), depth + 2);
    QCOMPARE(document.renderToImage().pixelColor(8, 38), QColor(Qt::green));
}

void AnnotationModelTest::canvasGrowthKeepsStrokesAndShadows()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({40, 40}, Qt::white));
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setStrokeWidth(10);
    document.tool()->setStrokeColor(Qt::blue);
    document.tool()->setFillColor(Qt::red);
    document.tool()->setShadow(false);
    document.beginItem({10, 10});
    document.continueItem({20, 20});
    document.finishItem();

    // The outline is pushed 5 px past the right edge of the geometry, to x = 50.
    QMatrix4x4 right;
    right.translate(25, 0);
    document.applySelectionTransform(right);
    QVERIFY(document.commitSelectionTransform());
    QVERIFY(document.canvasRect().right() >= 50);
    const auto rendered = document.renderToImage();
    QCOMPARE(rendered.width(), qRound(document.canvasRect().width()));
    QCOMPARE(rendered.pixelColor(48 - qRound(document.canvasRect().left()), 15), QColor(Qt::blue));

    // A shadow hanging over the edge counts too.
    document.deselectItem();
    document.tool()->setStrokeWidth(0);
    document.tool()->setShadow(true);
    document.beginItem({10, 25});
    document.continueItem({18, 33});
    document.finishItem();
    const auto edge = document.canvasRect().right();
    QMatrix4x4 toEdge;
    toEdge.translate(edge - 18, 0);
    document.applySelectionTransform(toEdge);
    QVERIFY(document.commitSelectionTransform());
    QVERIFY(document.canvasRect().right() > edge);
}

void AnnotationModelTest::clearingKeepsOrDropsTheBase()
{
    AnnotationDocument document;
    auto base = filledImage({16, 16}, Qt::red);
    base.setDevicePixelRatio(2);
    document.setBaseImage(base);
    auto *model = document.layerModel();
    const auto baseId = model->index(0).data(LayerModel::LayerIdRole).toULongLong();
    drawRectangle(document, {1, 1, 3, 3}, Qt::blue);

    // Clear Annotations removes what was drawn and keeps the screenshot, locks and all.
    QSignalSpy layerCount(&document, &AnnotationDocument::layerCountChanged);
    document.clearAnnotations();
    QCOMPARE(document.layerCount(), 1);
    QCOMPARE(model->index(0).data(LayerModel::LayerIdRole).toULongLong(), baseId);
    QVERIFY(document.isLayerLocked(baseId));
    QVERIFY(document.isContentLocked(baseId));
    QVERIFY(document.isPropertyLocked(baseId));
    QCOMPARE(document.undoStackDepth(), 0);
    QVERIFY(layerCount.count() >= 1);
    QCOMPARE(document.renderToImage().pixelColor(4, 4), QColor(Qt::red));

    // Clearing an unlocked base must not commit its still-cancelable preview.
    document.setLayerLocked(baseId, false);
    document.setPropertyLocked(baseId, false);
    document.selectLayer(baseId);
    const auto before = document.renderToImage();
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 move;
    move.translate(3, 0);
    document.applySelectionTransform(move);
    QVERIFY(document.annotationsImage() != before);
    QSignalSpy repaint(&document, &AnnotationDocument::repaintNeeded);
    document.clearAnnotations();
    QCOMPARE(repaint.size(), 1);
    QVERIFY(!document.transformActive());
    QCOMPARE(document.undoStackDepth(), 0);
    QCOMPARE(document.renderToImage(), before);

    // Clearing the document leaves nothing: no canvas, no image, no pixel ratio of its own.
    QSignalSpy dpr(&document, &AnnotationDocument::imageDprChanged);
    document.clear();
    QCOMPARE(document.layerCount(), 0);
    QVERIFY(document.canvasRect().isNull());
    QVERIFY(document.imageSize().isEmpty());
    QCOMPARE(document.imageDpr(), 1.0);
    QCOMPARE(dpr.count(), 1);
    QVERIFY(document.renderToImage().isNull());
}

void AnnotationModelTest::embeddingSkipsHiddenLayers()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    const auto paint = document.createRasterLayer();
    paintStroke(document, 6);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));
    document.setLayerHidden(paint, true);
    const auto image = filledImage({8, 8}, Qt::blue);

    // Chosen explicitly, a hidden layer refuses the image and says why.
    document.selectLayer(paint);
    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);
    const auto depth = document.undoStackDepth();
    const auto layers = document.layerCount();
    QCOMPARE(document.embedImage(image, {2, 16, 8, 8}), LayerId{});
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerHidden);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.layerCount(), layers);

    // Without a choice it is passed over: the image lands on a visible layer of its own.
    document.deselectItem();
    const auto embedded = document.embedImage(image, {2, 16, 8, 8});
    QVERIFY(embedded);
    QVERIFY(embedded != paint);
    QCOMPARE(document.renderToImage().pixelColor(6, 20), QColor(Qt::blue));
    document.setLayerHidden(paint, false);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));
}

void AnnotationModelTest::pendingLayersAreCountedAtOnce()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    const auto baseCount = document.layerCount();
    QSignalSpy layerCount(&document, &AnnotationDocument::layerCountChanged);
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.beginItem({2, 2});
    QCOMPARE(document.layerCount(), baseCount + 1);
    QCOMPARE(layerCount.count(), 1);
    document.continueItem({10, 10});
    document.finishItem();
    QCOMPARE(document.layerCount(), baseCount + 1);
    QCOMPARE(layerCount.count(), 1);
    // A click makes nothing, and the count goes back down with it.
    document.beginItem({20, 20});
    document.finishItem();
    QCOMPARE(document.layerCount(), baseCount + 1);
    QCOMPARE(layerCount.count(), 3);
}

void AnnotationModelTest::toolSwitchMidStrokeKeepsThePaintPolicy()
{
    // Switching from Pencil to Rectangle (by shortcut) before the release arrives finishes the
    // stroke as paint, the way it began, not as an editable pencil object.
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    const auto layers = document.layerCount();
    const auto depth = document.undoStackDepth();
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(4);
    document.beginItem({4, 10});
    for (int i = 0; i < 12; ++i) {
        document.continueItem({28, 10});
    }
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.finishItem();
    QCOMPARE(document.layerCount(), layers + 1);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    QCOMPARE(document.renderToImage().pixelColor(14, 10), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.renderToImage().pixelColor(14, 10), QColor(Qt::white));
}

void AnnotationModelTest::failedBakesDoNotStrandPaint()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    // A stroke whose pixels cannot be allocated (millions of pixels on a side).
    const auto hugeStroke = [&document] {
        document.tool()->setType(AnnotationTool::FreehandTool);
        document.tool()->setStrokeColor(Qt::red);
        document.tool()->setStrokeWidth(4);
        document.beginItem({4, 4});
        for (const qreal p : {1e5, 1e6, 2e6, 4e6}) {
            document.continueItem({p, p});
        }
        document.finishItem();
    };
    const auto layers = document.layerCount();
    const auto depth = document.undoStackDepth();
    hugeStroke();
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.undoStackDepth(), depth);
    // Nothing is left pending: the next stroke, undo and redo all work.
    paintStroke(document, 6);
    QCOMPARE(document.layerCount(), layers + 1);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::white));
    document.redo();
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));

    // The same into a chosen paint layer, which stays chosen.
    const auto target = document.createRasterLayer();
    const auto targetLayers = document.layerCount();
    const auto targetDepth = document.undoStackDepth();
    hugeStroke();
    QCOMPARE(document.primaryLayerId(), target);
    QCOMPARE(document.layerCount(), targetLayers);
    QCOMPARE(document.undoStackDepth(), targetDepth);
    paintStroke(document, 12);
    QCOMPARE(document.primaryLayerId(), target);
    QCOMPARE(document.layerCount(), targetLayers);
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::red));
}

void AnnotationModelTest::highlighterBakeIsNotAStaleCopy()
{
    // Flattening a highlighter bakes what lies under the stroke, and nothing else: an object in
    // the corner of the stroke's bounding box must not survive in the paint layer once hidden.
    for (const bool rasterizeExplicitly : {false, true}) {
        AnnotationDocument document;
        document.setBaseImage(filledImage({32, 32}, Qt::white));
        const auto lower = drawRectangle(document, {20, 4, 6, 6}, Qt::blue);
        // A contrasting object under the stroke itself: the bake has to multiply against it,
        // not against the screenshot alone.
        drawRectangle(document, {13, 13, 6, 6}, Qt::green);
        document.deselectItem();
        document.setStrokesAsLayers(rasterizeExplicitly);
        document.tool()->setType(AnnotationTool::HighlighterTool);
        document.tool()->setStrokeColor(QColor(255, 255, 0));
        document.tool()->setStrokeWidth(4);
        document.beginItem({6, 6});
        // A freehand curve ends half way to the pointer, so the pointer rests at the end point.
        for (int i = 0; i < 12; ++i) {
            document.continueItem({26, 26});
        }
        document.finishItem();
        const auto stroke = document.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong();
        if (rasterizeExplicitly) {
            document.rasterizeLayer(stroke);
        }
        QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
        // The probe lies inside the baked rectangle, but away from the stroke.
        document.selectLayer(stroke);
        QVERIFY(document.selectionGeometryBounds().contains(QPointF(23.5, 7.5)));
        document.deselectItem();
        QCOMPARE(document.renderToImage().pixelColor(16, 16), QColor(Qt::green));
        QCOMPARE(document.renderToImage().pixelColor(23, 7), QColor(Qt::blue));
        document.setLayerHidden(lower, true);
        QCOMPARE(document.renderToImage().pixelColor(23, 7), QColor(Qt::white));
    }
}

static bool dominates(const QColor &color, int channel)
{
    const int values[] = {color.red(), color.green(), color.blue()};
    return values[channel] > 150 && values[(channel + 1) % 3] < 100 && values[(channel + 2) % 3] < 100;
}

void AnnotationModelTest::effectsFollowDocumentTransforms()
{
    // Under a mirrored document, an effect has to sample the backdrop it actually covers, on the
    // canvas while it is drawn and in the pixels it is baked into.
    for (const auto tool : {AnnotationTool::BlurTool, AnnotationTool::PixelateTool}) {
        AnnotationDocument document;
        document.setBaseImage(filledImage({40, 20}, Qt::white));
        drawRectangle(document, {0, 0, 20, 20}, Qt::red);
        drawRectangle(document, {20, 0, 20, 20}, Qt::blue);
        document.deselectItem();
        QMatrix4x4 mirror;
        mirror.scale(-1, 1);
        document.applyTransform(mirror);
        const auto reference = document.renderToImage();
        QVERIFY(dominates(reference.pixelColor(8, 10), 2));
        QVERIFY(dominates(reference.pixelColor(32, 10), 0));

        document.tool()->setType(tool);
        document.tool()->setStrength(0);
        document.beginItem({4, 4});
        document.continueItem({36, 16});
        const auto preview = document.annotationsImage();
        QVERIFY2(dominates(preview.pixelColor(8, 10), 2), qPrintable(preview.pixelColor(8, 10).name()));
        QVERIFY2(dominates(preview.pixelColor(32, 10), 0), qPrintable(preview.pixelColor(32, 10).name()));
        document.finishItem();
        const auto baked = document.renderToImage();
        QVERIFY2(dominates(baked.pixelColor(8, 10), 2), qPrintable(baked.pixelColor(8, 10).name()));
        QVERIFY2(dominates(baked.pixelColor(32, 10), 0), qPrintable(baked.pixelColor(32, 10).name()));
    }
}

void AnnotationModelTest::reselectedObjectsStayEditable()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({96, 48}, Qt::white));
    auto *wrapper = document.selectedItemWrapper();

    document.tool()->setType(AnnotationTool::ArrowTool);
    document.tool()->setStrokeColor(Qt::red);
    document.tool()->setStrokeWidth(3);
    document.beginItem({5, 20});
    document.continueItem({35, 20});
    document.finishItem();
    const auto arrow = document.selectedLayerId();

    document.deselectItem();
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({45, 5});
    wrapper->setText(QStringLiteral("Hi"));
    document.finishItem();
    const auto text = document.selectedLayerId();

    document.deselectItem();
    document.tool()->setType(AnnotationTool::NumberTool);
    document.beginItem({80, 30});
    document.finishItem();
    const auto stamp = document.itemsAt({80, 30, 0, 0}).value(0);
    QVERIFY(arrow && text && stamp);
    document.tool()->setType(AnnotationTool::SelectTool);

    const auto reselect = [&](LayerId id) {
        document.deselectItem();
        document.selectLayer(id);
        return wrapper->hasSelection();
    };
    auto bigger = wrapper->font();
    bigger.setPointSize(30);

    QVERIFY(reselect(arrow));
    auto before = document.renderToImage();
    wrapper->setStrokeColor(Qt::blue);
    wrapper->setStrokeWidth(8);
    QVERIFY(wrapper->commitChanges());
    QVERIFY(document.renderToImage() != before);
    QVERIFY(reselect(arrow));
    QCOMPARE(wrapper->strokeColor(), QColor(Qt::blue));
    QCOMPARE(wrapper->strokeWidth(), 8);

    QVERIFY(reselect(text));
    before = document.renderToImage();
    wrapper->setFontColor(Qt::blue);
    wrapper->setFont(bigger);
    QVERIFY(wrapper->commitChanges());
    QVERIFY(document.renderToImage() != before);
    QVERIFY(reselect(text));
    QCOMPARE(wrapper->fontColor(), QColor(Qt::blue));
    QCOMPARE(wrapper->font().pointSize(), 30);

    QVERIFY(reselect(stamp));
    before = document.renderToImage();
    wrapper->setFontColor(Qt::blue);
    wrapper->setFont(bigger);
    wrapper->setNumber(42);
    QVERIFY(wrapper->commitChanges());
    QVERIFY(document.renderToImage() != before);
    QVERIFY(reselect(stamp));
    QCOMPARE(wrapper->fontColor(), QColor(Qt::blue));
    QCOMPARE(wrapper->font().pointSize(), 30);
    QCOMPARE(wrapper->number(), 42);
}

void AnnotationModelTest::locksAreIndependent()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({64, 64}, Qt::white));
    auto *wrapper = document.selectedItemWrapper();
    const auto image = filledImage({8, 8}, Qt::green);
    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);

    // Property lock: geometry and style are frozen; painting, text and deleting are not.
    const auto raster = document.createRasterLayer();
    document.setPropertyLocked(raster, true);
    document.selectLayer(raster);
    const auto layers = document.layerCount();
    paintStroke(document, 6);
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.renderToImage().pixelColor(10, 6), QColor(Qt::red));
    const auto frozen = drawRectangle(document, {30, 4, 10, 10}, Qt::red);
    document.setPropertyLocked(frozen, true);
    document.selectLayer(frozen);
    QVERIFY(!document.beginSelectionTransform());
    wrapper->setFillColor(Qt::blue);
    QVERIFY(!wrapper->commitChanges());
    QCOMPARE(document.renderToImage().pixelColor(35, 9), QColor(Qt::red));
    document.deleteSelectedItem();
    QVERIFY(!document.itemsAt({35, 9, 0, 0}).contains(frozen));
    document.undo();
    QVERIFY(document.itemsAt({35, 9, 0, 0}).contains(frozen));

    // Content lock: no paint, no embedding, no text edits; geometry and style stay editable.
    document.setPropertyLocked(raster, false);
    document.setContentLocked(raster, true);
    document.selectLayer(raster);
    rejected.clear();
    paintStroke(document, 12);
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerContentLocked);
    QCOMPARE(document.renderToImage().pixelColor(10, 12), QColor(Qt::white));
    QCOMPARE(document.embedImage(image, {2, 40, 8, 8}), LayerId{});
    QCOMPARE(rejected.count(), 2);
    const auto content = drawRectangle(document, {44, 30, 10, 10}, Qt::blue);
    document.setContentLocked(content, true);
    document.selectLayer(content);
    wrapper->setFillColor(Qt::green);
    QVERIFY(wrapper->commitChanges());
    QCOMPARE(document.renderToImage().pixelColor(49, 35), QColor(Qt::green));
    QVERIFY(document.beginSelectionTransform());
    document.cancelSelectionTransform();
    document.deselectItem();
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({4, 50});
    wrapper->setText(QStringLiteral("Hi"));
    document.finishItem();
    const auto text = document.selectedLayerId();
    document.setContentLocked(text, true);
    document.selectLayer(text);
    wrapper->setText(QStringLiteral("Bye"));
    QVERIFY(!wrapper->commitChanges());
    QCOMPARE(wrapper->text(), QStringLiteral("Hi"));

    // Layer lock: all of the above, and the layer can neither be deleted nor picked on the
    // canvas, though the Layers panel still selects it.
    document.setLayerLocked(content, true);
    QVERIFY(!document.itemsAt({49, 35, 0, 0}).contains(content));
    document.selectLayer(content);
    QCOMPARE(document.primaryLayerId(), content);
    wrapper->setFillColor(Qt::red);
    QVERIFY(!wrapper->commitChanges());
    const auto lockedLayers = document.layerCount();
    document.deleteSelectedItem();
    QCOMPARE(document.layerCount(), lockedLayers);

    // No lock blocks the stacking order.
    QVERIFY(document.moveLayer(content, 1));
    document.undo();
    QVERIFY(document.moveLayer(frozen, 1));
}

int main(int argc, char **argv)
{
    QGuiApplication application(argc, argv);
    AnnotationModelTest test;
    return QTest::qExec(&test, argc, argv);
}

void AnnotationModelTest::everyEditAnnouncesARepaint()
{
    // Hosts count document revisions by repaintNeeded. Nothing here paints, so every repaint
    // stays pending; each edit must still be announced, and a replaced base image must be
    // visible to whoever handles the announcement.
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::black));
    QQuickWindow window;
    TestViewport viewport;
    viewport.setParentItem(window.contentItem());
    viewport.setSize({32, 32});
    viewport.setViewportRect({0, 0, 32, 32});
    viewport.setDocument(&document);
    const auto blackTone = viewport.voidTone();
    QSignalSpy repaint(&document, &AnnotationDocument::repaintNeeded);

    drawRectangle(document, {2, 2, 4, 4}, Qt::red);
    QVERIFY(repaint.count() >= 1);
    repaint.clear();
    const auto rect = drawRectangle(document, {10, 2, 4, 4}, Qt::blue);
    QVERIFY(repaint.count() >= 1);
    repaint.clear();
    document.setLayerHidden(rect, true);
    QVERIFY(repaint.count() >= 1);
    repaint.clear();
    document.undo();
    QVERIFY(repaint.count() >= 1);
    repaint.clear();
    document.redo();
    QVERIFY(repaint.count() >= 1);
    repaint.clear();
    QVERIFY(document.moveLayer(rect, 1));
    QVERIFY(repaint.count() >= 1);
    repaint.clear();

    // Edits that change the canvas are announced exactly once, whether or not a repaint was
    // already pending when they started.
    QVERIFY(document.resizeCanvas({0, 0, 40, 32}));
    QCOMPARE(repaint.count(), 1);
    repaint.clear();
    document.setCanvasBackground(Qt::green);
    QCOMPARE(repaint.count(), 1);
    repaint.clear();
    QVERIFY(document.setBaseImage(filledImage({32, 32}, Qt::white)));
    QCOMPARE(repaint.count(), 1);
    const auto whiteTone = viewport.voidTone();
    QVERIFY(whiteTone != blackTone);
    repaint.clear();
    // A same-size replacement straight after, with the previous repaint still pending.
    QVERIFY(document.setBaseImage(filledImage({32, 32}, Qt::black)));
    QCOMPARE(repaint.count(), 1);
    QCOMPARE(viewport.voidTone(), blackTone);
    repaint.clear();
    document.clearAnnotations();
    QCOMPARE(repaint.count(), 1);

    drawRectangle(document, {2, 2, 4, 4}, Qt::red);
    QVERIFY(!document.annotationsImage().isNull()); // Consume the pending repaint.
    repaint.clear();
    QVERIFY(document.setBaseImage(filledImage({32, 32}, Qt::white)));
    QCOMPARE(repaint.size(), 1);
    QCOMPARE(repaint.first().first().value<AnnotationDocument::RepaintTypes>(), AnnotationDocument::RepaintType::All);
    QCOMPARE(viewport.voidTone(), whiteTone);
}

void AnnotationModelTest::textAutoJoinBeforeRelease()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({96, 64}, Qt::white));
    const auto paint = document.createRasterLayer();
    document.setAutoJoinEnabled(true);
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({12, 24});
    document.selectedItemWrapper()->setText(QStringLiteral("A"));
    QVERIFY(document.selectedItemWrapper()->commitChanges()); // TextTool commits the first character immediately.
    document.finishItem();
    document.tool()->setType(AnnotationTool::SelectTool);
    // The text is burned into the paint layer: one layer fewer, and its glyph still shows.
    QCOMPARE(document.layerCount(), 2);
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong(), paint);
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    QVERIFY(document.renderToImage() != filledImage({96, 64}, Qt::white).convertToFormat(document.renderToImage().format()));
}

void AnnotationModelTest::lockedTextIsNeverJoined()
{
    // Auto-join burns text in when its editing ends. A lock set while it was being edited
    // wins: the text stays a text layer, whether a paint layer was waiting for it or not, and
    // stays on top even when the paint layer waiting for it lies under another object.
    using Setter = void (AnnotationDocument::*)(LayerId, bool);
    enum Target { NoPaintLayer, PaintLayer, CoveredPaintLayer };
    for (const Setter lock : {&AnnotationDocument::setContentLocked, &AnnotationDocument::setLayerLocked}) {
        for (const Target target : {NoPaintLayer, PaintLayer, CoveredPaintLayer}) {
            AnnotationDocument document;
            document.setBaseImage(filledImage({48, 48}, Qt::white));
            if (target != NoPaintLayer) {
                const auto paint = document.createRasterLayer();
                if (target == CoveredPaintLayer) {
                    drawRectangle(document, {30, 30, 10, 10}, Qt::blue);
                    document.selectLayer(paint);
                }
            }
            document.setAutoJoinEnabled(true);
            document.tool()->setType(AnnotationTool::TextTool);
            document.beginItem({8, 8});
            document.selectedItemWrapper()->setText(QStringLiteral("Hi"));
            document.finishItem();
            const auto text = document.selectedLayerId();
            QVERIFY(text);
            (document.*lock)(text, true);
            const auto layers = document.layerCount();
            document.tool()->setType(AnnotationTool::RectangleTool);
            QCOMPARE(document.layerCount(), layers);
            const auto row = document.layerModel()->index(0);
            QCOMPARE(row.data(LayerModel::LayerIdRole).toULongLong(), text);
            QVERIFY(row.data(LayerModel::KindRole).toInt() != static_cast<int>(LayerKind::Raster));
        }
    }
}

void AnnotationModelTest::canvasGrowsInRenderedSpace()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({40, 20}, Qt::white));
    QMatrix4x4 mirror;
    mirror.scale(-1, 1);
    document.applyTransform(mirror);
    const auto canvas = document.canvasRect();
    const auto image = filledImage({8, 8}, Qt::blue);

    // A placement inside the mirrored canvas leaves it as it is.
    QVERIFY(document.insertImage(image, QPointF(4, 4)));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.canvasRect(), canvas);
    QCOMPARE(document.renderToImage().size(), QSize(40, 20));

    // One hanging 4 px past the document's right edge grows the canvas by 4 px, and all of
    // the image is rendered.
    QVERIFY(document.insertImage(image, QPointF(36, 4)));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.canvasRect().width(), 44.0);
    const auto grown = document.renderToImage();
    int blue = 0;
    for (int x = 0; x < grown.width(); ++x) {
        blue += grown.pixelColor(x, 8) == QColor(Qt::blue);
    }
    QCOMPARE(blue, 16);
    document.undo();
    QCOMPARE(document.canvasRect(), canvas);
}

// The centre of the pixels of one colour.
static QPointF centroidOf(const QImage &image, const QColor &color)
{
    QPointF sum;
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixelColor(x, y) == color) {
                sum += QPointF(x, y);
                ++count;
            }
        }
    }
    return count ? sum / count : QPointF();
}

void AnnotationModelTest::resizeUnderMirrorKeepsOrientation()
{
    // Drag the on-screen right handle 5 px right, in five pointer events, on a mirrored and on
    // a quarter-turned document: the image grows 5 px wide on screen and never flips.
    QMatrix4x4 mirror;
    mirror.scale(-1, 1);
    QMatrix4x4 quarterTurn;
    quarterTurn.rotate(90, 0, 0, 1);
    for (const auto &documentTransform : {mirror, quarterTurn}) {
        AnnotationDocument document;
        document.setBaseImage(filledImage({40, 40}, Qt::white));
        document.applyTransform(documentTransform);
        QImage halves(20, 10, QImage::Format_ARGB32_Premultiplied);
        halves.fill(Qt::red);
        for (int y = 0; y < 10; ++y) {
            for (int x = 10; x < 20; ++x) {
                halves.setPixelColor(x, y, Qt::blue);
            }
        }
        QVERIFY(document.insertImage(halves, QPointF(10, 15)));
        QVERIFY(document.commitSelectionTransform());
        auto rendered = document.renderToImage();
        const auto before = centroidOf(rendered, Qt::blue) - centroidOf(rendered, Qt::red);
        const auto screenBounds = [&document] {
            return document.renderTransform().mapRect(document.selectionGeometryBounds());
        };
        const auto boundsBefore = screenBounds();

        // One screen pixel to the right, expressed in document coordinates.
        QMatrix4x4 linear = document.transform();
        linear.setColumn(3, {0, 0, 0, 1});
        const auto step = linear.inverted().map(QPointF(1, 0));
        QVERIFY(document.beginSelectionTransform());
        int edges = Qt::RightEdge;
        for (int i = 0; i < 5; ++i) {
            const auto resize = Utils::handleResizeProperties(step.x(), step.y(), edges, &document);
            edges = resize.value(QStringLiteral("edges")).toInt();
            document.applySelectionTransform(resize.value(QStringLiteral("matrix")).value<QMatrix4x4>());
        }
        QVERIFY(document.commitSelectionTransform());
        const auto boundsAfter = screenBounds();
        QVERIFY(std::abs(boundsAfter.width() - boundsBefore.width() - 5) < 1e-4);
        QVERIFY(std::abs(boundsAfter.left() - boundsBefore.left()) < 1e-4);
        QVERIFY(std::abs(boundsAfter.height() - boundsBefore.height()) < 1e-4);
        rendered = document.renderToImage();
        const auto after = centroidOf(rendered, Qt::blue) - centroidOf(rendered, Qt::red);
        // Same direction on screen from red to blue: no reflection.
        QVERIFY2(QPointF::dotProduct(before, after) > 0,
                 qPrintable(QStringLiteral("%1,%2 -> %3,%4").arg(before.x()).arg(before.y()).arg(after.x()).arg(after.y())));
    }
}

void AnnotationModelTest::reorderSettlesOpenEdits()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    const auto rect = drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    drawRectangle(document, {20, 20, 4, 4}, Qt::blue);
    document.selectLayer(rect);
    document.selectedItemWrapper()->setFillColor(Qt::green);
    const auto depth = document.undoStackDepth();
    // Reordering records the waiting colour edit first, then itself.
    QVERIFY(document.moveLayer(rect, 2));
    QCOMPARE(document.undoStackDepth(), depth + 2);
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::green));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(8, 8), QColor(Qt::red));
}

void AnnotationModelTest::hiddenLayersCannotTransform()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({32, 32}, Qt::white));
    const auto rect = drawRectangle(document, {4, 4, 8, 8}, Qt::red);
    document.setLayerHidden(rect, true);
    document.selectLayer(rect);
    QCOMPARE(document.primaryLayerId(), rect);
    QVERIFY(!document.beginSelectionTransform());
    QVERIFY(!document.transformActive());
    const auto bounds = document.selectionGeometryBounds();
    QMatrix4x4 move;
    move.translate(10, 0);
    document.selectedItemWrapper()->applyTransform(move);
    QVERIFY(!document.selectedItemWrapper()->commitChanges());
    document.setLayerHidden(rect, false);
    QCOMPARE(document.selectionGeometryBounds(), bounds);
}

void AnnotationModelTest::undoAfterClearKeepsOrientation()
{
    AnnotationDocument document;
    QImage base(40, 20, QImage::Format_ARGB32_Premultiplied);
    base.fill(Qt::white);
    for (int y = 0; y < 20; ++y) {
        for (int x = 0; x < 10; ++x) {
            base.setPixelColor(x, y, Qt::red);
        }
    }
    document.setBaseImage(base);
    QMatrix4x4 mirror;
    mirror.scale(-1, 1);
    document.applyTransform(mirror);
    drawRectangle(document, {20, 5, 4, 4}, Qt::blue);
    document.clearAnnotations();
    const auto cleared = document.renderToImage();
    QCOMPARE(cleared.pixelColor(35, 10), QColor(Qt::red));
    document.applyTransform(mirror);
    QCOMPARE(document.renderToImage().pixelColor(5, 10), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage(), cleared);
}

// D19/C1: a Diamond is a smart object with Rectangle's options, its own layer kind and a true
// diamond outline, so neither its pixels nor its hit area are a rectangle's.
void AnnotationModelTest::diamondIsAnEditableShape()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({120, 100}, Qt::transparent));
    auto *tool = document.tool();
    tool->setType(AnnotationTool::RectangleTool);
    const auto rectangleOptions = tool->options();
    tool->setType(AnnotationTool::DiamondTool);
    QCOMPARE(tool->options(), rectangleOptions);
    QVERIFY(tool->isCreationTool());
    QVERIFY(!tool->isRasterTool());
    tool->setStrokeWidth(4);
    tool->setStrokeColor(Qt::blue);
    tool->setFillColor(Qt::red);
    tool->setShadow(false);
    // Dragged up and left: the outline still spans the normalised box.
    document.beginItem({100, 90});
    document.continueItem({20, 10});
    document.finishItem();
    const auto id = document.selectedLayerId();
    QVERIFY(id);
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), int(LayerKind::Diamond));
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::LabelRole).toString(), QStringLiteral("Diamond"));
    const auto image = document.renderToImage();
    QCOMPARE(image.pixelColor(60, 50), QColor(Qt::red));
    // (40, 30) lies on the edge from the top vertex to the left one.
    QCOMPARE(image.pixelColor(40, 30), QColor(Qt::blue));
    // A rectangle would cover its corners; a diamond leaves them empty and unpickable.
    QCOMPARE(image.pixelColor(23, 13).alpha(), 0);
    QVERIFY(document.itemsAt({23, 13, 1, 1}).isEmpty());
    QCOMPARE(document.itemsAt({60, 50, 1, 1}), QList<LayerId>{id});

    // Re-selected, every property stays editable and the edit is one undo step.
    document.deselectItem();
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(id);
    auto *selected = document.selectedItemWrapper();
    QVERIFY(selected->options() & AnnotationTool::FillOption);
    QVERIFY(selected->options() & AnnotationTool::ShadowOption);
    const auto depth = document.undoStackDepth();
    selected->setFillColor(Qt::green);
    QVERIFY(selected->commitChanges());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(60, 50), QColor(Qt::green));
    document.undo();
    QCOMPARE(document.renderToImage(), image);

    // Shift makes it square, Ctrl draws it from its centre, as for a rectangle.
    document.deselectItem();
    document.tool()->setType(AnnotationTool::DiamondTool);
    document.beginItem({60, 50});
    document.continueItem({80, 60}, AnnotationDocument::ContinueOption::Snap | AnnotationDocument::ContinueOption::CenterResize);
    document.finishItem();
    QCOMPARE(document.selectionGeometryBounds(), QRectF(40, 30, 40, 40));
}

// A white image whose palette also holds transparency: QPainter cannot paint into Indexed8.
static QImage palettedWhite(const QSize &size)
{
    QImage image(size, QImage::Format_Indexed8);
    image.setColorTable({qRgb(255, 255, 255), qRgba(0, 0, 0, 0)});
    image.fill(0);
    return image;
}

// D26: the eraser clears pixels of exactly one raster target, as one undo step, and never
// becomes a layer itself.
void AnnotationModelTest::eraserClearsOnlyItsRasterTarget()
{
    AnnotationDocument document;
    // An opaque screenshot without an alpha channel, so a cleared pixel cannot hide as black.
    QImage screenshot(60, 40, QImage::Format_RGB32);
    screenshot.fill(Qt::white);
    document.setBaseImage(screenshot);
    auto *tool = document.tool();
    tool->setType(AnnotationTool::EraserTool);
    QVERIFY(tool->isRasterTool());
    QCOMPARE(tool->options(), AnnotationTool::Options(AnnotationTool::StrokeOption));
    tool->setStrokeWidth(6);
    // Strokes are smoothed towards the midpoint of their last segment, as Pencil is, so the
    // gestures are sampled every pixel, as a pointer is: the stroke then ends half a pixel short.
    const auto stroke = [&document](QPointF from, QPointF to) {
        document.beginItem(from);
        const int steps = qCeil(QLineF(from, to).length());
        for (int step = 1; step <= steps; ++step) {
            document.continueItem(from + (to - from) * step / steps);
        }
    };
    const auto erase = [&document, &stroke](QPointF from, QPointF to) {
        stroke(from, to);
        document.finishItem();
    };

    // Nothing to erase: refused with its reason, and nothing at all happens.
    QSignalSpy rejected(&document, &AnnotationDocument::paintRejected);
    const auto pristine = document.renderToImage();
    erase({5, 20}, {55, 20});
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.at(0).at(0).toULongLong(), LayerId{});
    QCOMPARE(rejected.at(0).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::NoRasterLayer);
    QCOMPARE(document.renderToImage(), pristine);
    QCOMPARE(document.undoStackDepth(), 0);

    // Paint, then a smart object above it: implicitly the eraser still finds the paint layer.
    tool->setType(AnnotationTool::FreehandTool);
    tool->setStrokeColor(Qt::red);
    tool->setStrokeWidth(10);
    tool->setShadow(false);
    erase({5, 20}, {55, 20});
    const auto paint = document.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong();
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), int(LayerKind::Raster));
    document.deselectItem();
    const auto cover = drawRectangle(document, {40, 10, 15, 20}, Qt::blue);
    document.deselectItem();
    document.setLayerHidden(cover, true);
    QCOMPARE(document.renderToImage().pixelColor(48, 20), QColor(Qt::red));
    document.setLayerHidden(cover, false);
    const auto layers = document.layerCount();
    const auto depth = document.undoStackDepth();
    const auto before = document.renderToImage();
    QCOMPARE(before.pixelColor(20, 20), QColor(Qt::red));

    tool->setType(AnnotationTool::EraserTool);
    tool->setStrokeWidth(6);
    stroke({20, 20}, {50, 20});
    // The preview shows the hole in the paint only: the screenshot below shows through it and
    // the rectangle above is untouched. The stroke itself never becomes a layer.
    QCOMPARE(document.layerCount(), layers);
    const auto preview = document.annotationsImage();
    QCOMPARE(preview.pixelColor(25, 20), QColor(Qt::white));
    QCOMPARE(preview.pixelColor(10, 20), QColor(Qt::red));
    QCOMPARE(preview.pixelColor(45, 20), QColor(Qt::blue));
    document.finishItem();
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    const auto erased = document.renderToImage();
    QCOMPARE(erased.pixelColor(25, 20), QColor(Qt::white));
    QCOMPARE(erased.pixelColor(10, 20), QColor(Qt::red));
    QCOMPARE(erased.pixelColor(45, 20), QColor(Qt::blue));
    QVERIFY(document.itemsAt({45, 20, 1, 1}).contains(cover));
    document.undo();
    QCOMPARE(document.renderToImage(), before);
    document.redo();
    QCOMPARE(document.renderToImage(), erased);
    // The stroke really crossed under the rectangle: the paint there is gone too.
    document.setLayerHidden(cover, true);
    QCOMPARE(document.renderToImage().pixelColor(48, 20), QColor(Qt::white));
    document.setLayerHidden(cover, false);
    QCOMPARE(document.renderToImage(), erased);

    // An explicitly selected smart object asks to be rasterized; nothing is erased.
    QSignalSpy rasterize(&document, &AnnotationDocument::rasterizeRequired);
    document.selectLayer(cover);
    erase({42, 15}, {52, 15});
    QCOMPARE(rasterize.count(), 1);
    QCOMPARE(rasterize.at(0).at(0).toULongLong(), cover);
    QCOMPARE(document.renderToImage(), erased);

    // The locked screenshot refuses explicitly; unlocked, it loses opaque pixels for real.
    const auto base = document.layerModel()->index(document.layerCount() - 1).data(LayerModel::LayerIdRole).toULongLong();
    document.selectLayer(base);
    erase({5, 35}, {55, 35});
    QCOMPARE(rejected.count(), 2);
    QCOMPARE(rejected.at(1).at(1).value<AnnotationDocument::PaintRejection>(), AnnotationDocument::LayerContentLocked);
    document.setLayerLocked(base, false);
    document.setContentLocked(base, false);
    document.selectLayer(base);
    erase({5, 35}, {55, 35});
    QCOMPARE(document.renderToImage().pixelColor(25, 35).alpha(), 0);
    QCOMPARE(document.renderToImage().pixelColor(25, 5), QColor(Qt::white));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(25, 35), QColor(Qt::white));

    // A transformed target is erased where the stroke is drawn, not where its pixels started.
    document.selectLayer(paint);
    document.setPropertyLocked(paint, false);
    QVERIFY(document.beginSelectionTransform());
    QMatrix4x4 down;
    down.translate(0, 10);
    document.applySelectionTransform(down);
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.renderToImage().pixelColor(10, 30), QColor(Qt::red));
    document.selectLayer(paint);
    erase({5, 30}, {10, 30});
    QCOMPARE(document.renderToImage().pixelColor(7, 30), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(15, 30), QColor(Qt::red));

    // A paletted screenshot cannot be painted into as it is; it is erased all the same.
    AnnotationDocument paletted;
    paletted.setBaseImage(palettedWhite({20, 20}));
    const auto palettedBase = paletted.layerModel()->index(0).data(LayerModel::LayerIdRole).toULongLong();
    paletted.setLayerLocked(palettedBase, false);
    paletted.setContentLocked(palettedBase, false);
    paletted.selectLayer(palettedBase);
    paletted.tool()->setType(AnnotationTool::EraserTool);
    paletted.tool()->setStrokeWidth(6);
    paletted.beginItem({2, 10});
    paletted.continueItem({18, 10});
    paletted.finishItem();
    QCOMPARE(paletted.undoStackDepth(), 3);
    QCOMPARE(paletted.renderToImage().pixelColor(6, 10).alpha(), 0);
    QCOMPARE(paletted.renderToImage().pixelColor(6, 2), QColor(Qt::white));
}

// D35: vertical text stacks upright glyphs in one column per line; orientation is per object
// and the tool only seeds new text.
void AnnotationModelTest::verticalTextUsesUprightColumns()
{
    QFont font;
    font.setPixelSize(20);
    const QString text = QStringLiteral("ABC\nD");
    AnnotationDocument document;
    document.setBaseImage(filledImage({200, 200}, Qt::white));
    auto *tool = document.tool();
    tool->setType(AnnotationTool::TextTool);
    tool->setFont(font);
    tool->setFontColor(Qt::black);
    tool->setShadow(false);
    tool->setTextOrientation(AnnotationTool::VerticalText);
    // A second document's tool keeps its own value, whatever the shared setting says now.
    AnnotationDocument other;
    other.tool()->setTextOrientation(AnnotationTool::HorizontalText);
    QCOMPARE(tool->textOrientation(), AnnotationTool::VerticalText);

    document.beginItem({20, 20});
    auto *selected = document.selectedItemWrapper();
    selected->setText(text);
    document.finishItem();
    const auto id = document.selectedLayerId();
    QCOMPARE(selected->textOrientation(), AnnotationTool::VerticalText);
    const auto vertical = selected->textLayoutRect();
    QVERIFY(vertical.height() > vertical.width());
    const auto rendered = document.renderToImage();
    // Ink in the third row of the first column: C is under A and B. Horizontal text has no
    // third row at all.
    const auto inkIn = [&rendered](const QRectF &rect) {
        for (int y = rect.top(); y < rect.bottom(); ++y) {
            for (int x = rect.left(); x < rect.right(); ++x) {
                if (qGray(rendered.pixel(x, y)) < 128) {
                    return true;
                }
            }
        }
        return false;
    };
    // The editor overlay asks the document for the same cells: the caret before C is C's cell.
    const auto cellC = selected->textCursorRectangle(2).translated(vertical.topLeft());
    QVERIFY(cellC.top() >= vertical.top() + 2 * cellC.height() - 0.5);
    QVERIFY(inkIn(cellC));

    // Changing the tool afterwards leaves the object alone; changing the object is one undo step.
    tool->setTextOrientation(AnnotationTool::HorizontalText);
    document.deselectItem();
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(id);
    QCOMPARE(selected->textOrientation(), AnnotationTool::VerticalText);
    const auto depth = document.undoStackDepth();
    selected->setTextOrientation(AnnotationTool::HorizontalText);
    QVERIFY(selected->commitChanges());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QVERIFY(selected->textLayoutRect().height() < vertical.height());
    QVERIFY(document.renderToImage() != rendered);
    document.undo();
    QCOMPARE(document.renderToImage(), rendered);

    // A property lock makes the orientation read-only, like any other style.
    document.setPropertyLocked(id, true);
    document.selectLayer(id);
    selected->setTextOrientation(AnnotationTool::HorizontalText);
    QCOMPARE(selected->textOrientation(), AnnotationTool::VerticalText);
}

// D34: both answers to "Fit canvas to image?" are part of the placement, recorded with it on
// Enter and taken back with it on Esc; the export never shows a placement in progress.
void AnnotationModelTest::fittingAndScalingArePlacementPreviews()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({40, 30}, Qt::white));
    const auto depth = document.undoStackDepth();
    const auto committed = document.renderToImage();

    // No: scaled down uniformly by a non-binary factor and moved inside; nothing grows on Enter.
    const auto wide = document.insertImage(filledImage({60, 20}, Qt::blue), QPointF(10, 5));
    QVERIFY(wide);
    QVERIFY(!document.scaleLayerToCanvas(wide + 1));
    QVERIFY(!document.fitCanvasToLayer(wide + 1));
    QVERIFY(document.scaleLayerToCanvas(wide));
    QCOMPARE(document.selectionGeometryBounds(), QRectF(0, 5, 40, 20.0 * 40 / 60));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 40, 30));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(2, 10), QColor(Qt::blue));
    QCOMPARE(document.renderToImage().pixelColor(2, 2), QColor(Qt::white));
    document.undo();
    QCOMPARE(document.renderToImage(), committed);

    // Yes: the canvas shown grows at once; the export stays the committed document until Enter.
    const auto marker = drawRectangle(document, {2, 2, 6, 6}, Qt::green);
    document.deselectItem();
    const auto marked = document.renderToImage();
    const auto markedDepth = document.undoStackDepth();
    QSignalSpy canvasChanges(&document, &AnnotationDocument::canvasRectChanged);
    const auto tall = document.insertImage(filledImage({20, 50}, Qt::red), QPointF(30, -5));
    QVERIFY(document.fitCanvasToLayer(tall));
    QCOMPARE(document.canvasRect(), QRectF(0, -5, 50, 50));
    QCOMPARE(canvasChanges.count(), 1);
    QCOMPARE(document.renderToImage(), marked);
    // Esc takes the growth back with the image.
    document.cancelSelectionTransform();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 40, 30));
    QCOMPARE(document.undoStackDepth(), markedDepth);
    QCOMPARE(document.renderToImage(), marked);
    // The first edit after the cancelled growth still repaints what it changes: the canvas
    // change of the cancel must not be mistaken for that edit's announcement.
    QCOMPARE(document.annotationsImage().pixelColor(4, 4), QColor(Qt::green));
    document.setLayerHidden(marker, true);
    QCOMPARE(document.annotationsImage().pixelColor(4, 4), QColor(Qt::white));
    document.undo();
    document.undo();
    QCOMPARE(document.renderToImage(), committed);

    // Enter records image and growth as one step, and one undo takes both back.
    const auto placed = document.insertImage(filledImage({20, 50}, Qt::red), QPointF(30, -5));
    QVERIFY(document.fitCanvasToLayer(placed));
    QVERIFY(document.commitSelectionTransform());
    QCOMPARE(document.canvasRect(), QRectF(0, -5, 50, 50));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    const auto grown = document.renderToImage();
    QCOMPARE(grown.size(), QSize(50, 50));
    QCOMPARE(grown.pixelColor(45, 0), QColor(Qt::red));
    // The screenshot did not move: it still starts 5 px below the grown top edge.
    QCOMPARE(grown.pixelColor(5, 5), QColor(Qt::white));
    QCOMPARE(grown.pixelColor(5, 2).alpha(), 0);
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 40, 30));
    QCOMPARE(document.renderToImage(), committed);
    QVERIFY(!document.fitCanvasToLayer(placed));
}

// D34: growth shown during a placement is only ever the committed canvas plus where the image is
// now. Dragging it back in shrinks it again, clearing never keeps it, and Scale fits a rotated
// document's canvas as shown, so none of them can leave a canvas the user did not accept.
void AnnotationModelTest::previewGrowthIsRecordedOnlyAsShownAtEnter()
{
    AnnotationDocument document;
    document.setBaseImage(filledImage({40, 30}, Qt::white));
    const QRectF original(0, 0, 40, 30);
    QMatrix4x4 out;
    out.translate(30, 0);
    QMatrix4x4 back;
    back.translate(-29, 0);

    // Out past the edge and released: the canvas shown grows. Back in before Enter: it shrinks
    // on the next release, and Enter, released or not, records no growth.
    for (const bool releasedBack : {true, false}) {
        const auto id = document.insertImage(filledImage({10, 10}, Qt::blue), QPointF(20, 10));
        QVERIFY(id);
        document.applySelectionTransform(out);
        QVERIFY(document.growCanvasToSelection());
        QCOMPARE(document.canvasRect(), QRectF(0, 0, 60, 30));
        document.applySelectionTransform(back);
        if (releasedBack) {
            QVERIFY(document.growCanvasToSelection());
            QCOMPARE(document.canvasRect(), original);
        }
        QVERIFY(document.commitSelectionTransform());
        QCOMPARE(document.canvasRect(), original);
        document.undo();
        QCOMPARE(document.canvasRect(), original);
    }

    // Clearing during a grown placement keeps the committed canvas, not the preview.
    const auto tall = document.insertImage(filledImage({20, 50}, Qt::red), QPointF(30, -5));
    QVERIFY(document.fitCanvasToLayer(tall));
    QCOMPARE(document.canvasRect(), QRectF(0, -5, 50, 50));
    document.clearAnnotations();
    QCOMPARE(document.canvasRect(), original);
    const auto cleared = document.renderToImage();
    QCOMPARE(cleared.size(), QSize(40, 30));
    QCOMPARE(cleared.pixelColor(35, 5), QColor(Qt::white));
    QCOMPARE(document.layerCount(), 1);
    QCOMPARE(document.undoStackDepth(), 0);
    QCOMPARE(document.redoStackDepth(), 0);
    QVERIFY(!document.placementActive());

    // Scale after Fit takes the fit back, and on a document rotated by 45° the scaled image fits
    // the canvas as shown: Enter does not grow it.
    AnnotationDocument rotated;
    rotated.setBaseImage(filledImage({100, 100}, Qt::white));
    QMatrix4x4 turn;
    turn.rotate(45, 0, 0, 1);
    rotated.applyTransform(turn);
    const auto turned = rotated.canvasRect();
    const auto big = rotated.insertImage(filledImage({150, 150}, Qt::blue), QPointF(-25, -25));
    QVERIFY(rotated.fitCanvasToLayer(big));
    QVERIFY(rotated.canvasRect() != turned);
    QVERIFY(rotated.scaleLayerToCanvas(big));
    QCOMPARE(rotated.canvasRect(), turned);
    QVERIFY(rotated.commitSelectionTransform());
    QCOMPARE(rotated.canvasRect(), turned);
}

#include "annotationmodeltest.moc"
