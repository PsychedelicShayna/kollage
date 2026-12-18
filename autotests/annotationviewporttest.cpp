/* SPDX-License-Identifier: LGPL-2.0-or-later */

#include "annotationviewport.h"
#include "annotationdocument.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>
#include <memory>

namespace
{
constexpr QSize canvasSize{240, 180};

void setUpCanvas(AnnotationDocument &document)
{
    QImage image(canvasSize, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    document.setBaseImage(image);
}

LayerId rectangle(AnnotationDocument &document, const QRectF &bounds, const QColor &color)
{
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setFillColor(color);
    document.tool()->setStrokeColor(color);
    document.tool()->setStrokeWidth(0);
    document.tool()->setShadow(false);
    document.beginItem(bounds.topLeft());
    document.continueItem(bounds.bottomRight());
    document.finishItem();
    return document.selectedLayerId();
}

class PanSurface : public QQuickItem
{
public:
    explicit PanSurface(QQuickItem *parent)
        : QQuickItem(parent)
    {
        setAcceptedMouseButtons(Qt::MiddleButton);
        setSize(QSizeF(canvasSize));
    }

    int presses = 0;
    int releases = 0;

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        ++presses;
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        ++releases;
        event->accept();
    }
};

struct CanvasView {
    QQuickWindow window;
    PanSurface pan{window.contentItem()};
    AnnotationViewport viewport{&pan};

    explicit CanvasView(AnnotationDocument &document)
    {
        window.resize(canvasSize);
        viewport.setSize(QSizeF(canvasSize));
        viewport.setViewportRect(QRectF(QPointF{}, QSizeF(canvasSize)));
        viewport.setDocument(&document);
        window.show();
        viewport.forceActiveFocus();
    }

    void click(QPoint pos, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        QTest::mouseClick(&window, Qt::LeftButton, modifiers, pos);
    }

    void drag(QPoint from, QPoint to, Qt::MouseButton button = Qt::LeftButton, Qt::KeyboardModifiers mods = Qt::NoModifier)
    {
        QTest::mousePress(&window, button, mods, from);
        QTest::mouseMove(&window, to);
        QTest::mouseRelease(&window, button, mods, to);
    }
};

// One of the module's own QML tools, attached to the viewport as the host application does.
std::unique_ptr<QObject> loadTool(QQmlEngine &engine, const QString &name, AnnotationViewport &viewport)
{
    engine.addImportPath(QCoreApplication::applicationDirPath());
    QQmlComponent component(&engine);
    component.loadFromModule(QStringLiteral("org.kollage"), name);
    if (!component.isReady()) {
        qWarning() << component.errorString();
        return {};
    }
    std::unique_ptr<QObject> instance(component.createWithInitialProperties({{QStringLiteral("viewport"), QVariant::fromValue(&viewport)}}));
    if (auto *item = qobject_cast<QQuickItem *>(instance.get())) {
        item->setParentItem(&viewport);
        item->setPosition(-viewport.viewportRect().topLeft());
    }
    return instance;
}

// The real selection tool from the QML module, over the whole canvas.
std::unique_ptr<QObject> loadSelectionTool(QQmlEngine &engine, CanvasView &view)
{
    return loadTool(engine, QStringLiteral("AnnotationSelectionTool"), view.viewport);
}

LayerId baseLayer(AnnotationDocument &document)
{
    auto *model = document.layerModel();
    return model->index(model->rowCount() - 1).data(LayerModel::LayerIdRole).toULongLong();
}
}

class AnnotationViewportTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void selectedBoundsDragTakesPriorityButClickPicksTopmost();
    void rubberBandAndShiftClick();
    void groupTransformSurvivesSuccessiveDragsAndCancels();
    void transformHandlesTrackThePointer();
    void shiftRightMovesOnlyHitWithoutSelecting();
    void altWheelCyclesOverlapsOnEitherAxis();
    void mismatchedReleaseDoesNotFinishCreation();
    void rejectedPressDoesNotClearSelectionAndCanRetry();
    void textToolReusesPropertyLockedText();
    void switchToolAndDocumentDuringInput();
    void disableAndUngrabFinishOwnedGestures();
    void destroyDocumentDuringPress();
    void placementGrowsTheCanvasOnRelease();
    void hoverOutlineFollowsLayerIdentity();
    void textEditorGivesWayToGroupsAndHandles();
    void verticalTextEditorFollowsTheDocumentLayout();
    void moveFollowsAndCancels();
    void frozenSelectionLetsDragsThrough();
    void emptyTextDoesNotStrandMoves();
    void deleteRemovesSelectedText();
    void ctrlResizeFollowsThePointer();
    void rotateHandleKeepsItsPivot();
};

void AnnotationViewportTest::selectedBoundsDragTakesPriorityButClickPicksTopmost()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 65, 50}, Qt::red);
    const auto blue = rectangle(document, {55, 25, 40, 30}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    view.click({35, 40});
    QCOMPARE(document.selectedLayerId(), red);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    QSignalSpy transformChanges(&document, &AnnotationDocument::transformActiveChanged);
    view.drag({65, 40}, {115, 90}); // Press on blue, but within the selected red bounds.
    QCOMPARE(document.selectedLayerId(), red);
    QCOMPARE(document.renderToImage().pixelColor(115, 90), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(65, 40), QColor(Qt::blue));
    QVERIFY(!document.transformActive());
    QVERIFY(transformChanges.isEmpty());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QCOMPARE(document.renderToImage(), before);

    view.click({65, 40});
    QCOMPARE(document.selectedLayerId(), blue);
    document.setLayerLocked(blue, true);
    view.click({65, 40});
    QCOMPARE(document.selectedLayerId(), red);
    view.click({190, 120});
    QCOMPARE(document.selectedLayerId(), LayerId{});
}

void AnnotationViewportTest::rubberBandAndShiftClick()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto left = rectangle(document, {25, 30, 30, 25}, Qt::red);
    const auto right = rectangle(document, {100, 30, 30, 25}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    QTest::mousePress(&view.window, Qt::LeftButton, {}, {10, 15});
    QTest::mouseMove(&view.window, {155, 75});
    QVERIFY(view.viewport.rubberBandActive());
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {155, 75});
    QVERIFY(!view.viewport.rubberBandActive());
    QVERIFY(document.hasMultipleSelection());
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    view.drag({75, 40}, {75, 75}); // Neither actual object is under the press.
    QCOMPARE(document.renderToImage().pixelColor(40, 75), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(115, 75), QColor(Qt::blue));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QCOMPARE(document.renderToImage(), before);

    view.click({115, 42}, Qt::ShiftModifier);
    QCOMPARE(document.selectedLayerId(), left);
    view.click({115, 42}, Qt::ShiftModifier);
    QVERIFY(document.hasMultipleSelection());
    QVERIFY(document.selectedLayerIds().contains(QVariant::fromValue(right)));
}

void AnnotationViewportTest::groupTransformSurvivesSuccessiveDragsAndCancels()
{
    AnnotationDocument document;
    setUpCanvas(document);
    rectangle(document, {25, 25, 25, 25}, Qt::red);
    rectangle(document, {100, 25, 25, 25}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    view.drag({10, 10}, {145, 60});
    const auto selected = document.selectedLayerIds();
    QCOMPARE(selected.size(), 2);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    QVERIFY(document.beginSelectionTransform());

    view.drag({75, 35}, {75, 65}); // Group gap.
    QTest::mouseMove(&view.window, {39, 68});
    QTRY_VERIFY(view.viewport.hoveredMousePath().contains(QPointF(39, 68)));
    view.click({39, 68}); // A click on an already-selected hit must not commit the session.
    QVERIFY(document.transformActive());
    QCOMPARE(document.selectedLayerIds(), selected);
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {39, 68});
    QCOMPARE(document.selectedLayerIds(), selected);
    QCOMPARE(document.annotationsImage().pixelColor(39, 68), QColor(Qt::red));
    QTest::mouseMove(&view.window, {64, 68});
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {64, 68});
    QVERIFY(document.transformActive());
    // The canvas previews the session; exports keep showing the committed document until Enter.
    QCOMPARE(document.annotationsImage().pixelColor(64, 68), QColor(Qt::red));
    QCOMPARE(document.annotationsImage().pixelColor(139, 68), QColor(Qt::blue));
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);
    QTest::keyClick(&view.window, Qt::Key_Escape);
    QVERIFY(!document.transformActive());
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);

    QVERIFY(document.beginSelectionTransform());
    view.drag({75, 35}, {75, 65});
    QTest::keyClick(&view.window, Qt::Key_Return);
    QVERIFY(!document.transformActive());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QCOMPARE(document.renderToImage(), before);
}

void AnnotationViewportTest::transformHandlesTrackThePointer()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto id = rectangle(document, {40, 40, 60, 40}, Qt::red);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(id);
    CanvasView view(document);
    view.viewport.setTransformOrigin(QQuickItem::TopLeft);
    view.viewport.setScale(1.5);
    view.viewport.setViewportRect({10, 10, 160, 120});
    QQmlEngine engine;
    engine.addImportPath(QCoreApplication::applicationDirPath());
    QQmlComponent component(&engine);
    component.loadFromModule(QStringLiteral("org.kollage"), QStringLiteral("AnnotationSelectionTool"));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QObject> instance(component.createWithInitialProperties({{QStringLiteral("viewport"), QVariant::fromValue(&view.viewport)}}));
    QVERIFY2(instance, qPrintable(component.errorString()));
    auto *selection = qobject_cast<QQuickItem *>(instance.get());
    QVERIFY(selection);
    selection->setParentItem(&view.viewport);
    selection->setPosition(-view.viewport.viewportRect().topLeft());
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    const auto bounds = document.selectionGeometryBounds();
    const auto corner = selection->mapToScene(document.selectionBounds().topRight()).toPoint() + QPoint(1, -1);
    for (const auto key : {Qt::Key_Escape, Qt::Key_Return}) {
        QVERIFY(document.beginSelectionTransform());
        QTRY_VERIFY(selection->property("showTransform").toBool());
        QTest::mousePress(&view.window, Qt::LeftButton, {}, corner);
        QVERIFY(selection->property("dragging").toBool());
        for (int i = 1; i <= 4; ++i) {
            QTest::mouseMove(&view.window, corner + QPoint(6, -3) * i);
        }
        QTest::mouseRelease(&view.window, Qt::LeftButton, {}, corner + QPoint(24, -12));
        QVERIFY(document.transformActive());
        const auto preview = document.selectionGeometryBounds();
        QVERIFY(QLineF(preview.topRight(), bounds.topRight() + QPointF(16, -8)).length() < 1);
        QVERIFY(QLineF(preview.bottomLeft(), bounds.bottomLeft()).length() < 1);
        QCOMPARE(document.annotationsImage().pixelColor(110, 36), QColor(Qt::red));
        QCOMPARE(document.renderToImage(), before);
        QCOMPARE(document.undoStackDepth(), depth);
        QTest::keyClick(&view.window, key);
        QVERIFY(!document.transformActive());
        if (key == Qt::Key_Return) {
            QCOMPARE(document.renderToImage().pixelColor(110, 36), QColor(Qt::red));
            QCOMPARE(document.undoStackDepth(), depth + 1);
            document.undo();
        }
        QCOMPARE(document.undoStackDepth(), depth);
        QCOMPARE(document.renderToImage(), before);
        QCOMPARE(document.selectionGeometryBounds(), bounds);
    }
}

void AnnotationViewportTest::shiftRightMovesOnlyHitWithoutSelecting()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 45, 45}, Qt::red);
    const auto blue = rectangle(document, {45, 45, 40, 35}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(red);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    QSignalSpy selectionChanges(&document, &AnnotationDocument::selectionChanged);
    view.drag({72, 62}, {122, 92}, Qt::MiddleButton);
    QCOMPARE(document.renderToImage(), before);
    view.drag({72, 62}, {122, 92}, Qt::RightButton, Qt::ShiftModifier);
    QCOMPARE(document.selectedLayerId(), red);
    QVERIFY(selectionChanges.isEmpty());
    QVERIFY(!document.transformActive());
    QCOMPARE(view.pan.presses, 1);
    QCOMPARE(view.pan.releases, 1);
    QCOMPARE(document.renderToImage().pixelColor(122, 92), QColor(Qt::blue));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    document.undo();
    QCOMPARE(document.selectedLayerId(), red);
    QCOMPARE(document.renderToImage(), before);

    QVERIFY(document.beginSelectionTransform());
    view.drag({35, 35}, {35, 85});
    QTest::mousePress(&view.window, Qt::RightButton, Qt::ShiftModifier, {72, 62});
    QVERIFY(document.transformActive());
    QCOMPARE(document.selectedLayerId(), red);
    QTest::mouseMove(&view.window, {122, 92});
    QVERIFY(!document.transformActive());
    QCOMPARE(document.selectedLayerId(), red);
    QCOMPARE(document.undoStackDepth(), depth + 1); // The previous transform, not the current move.
    QTest::mouseRelease(&view.window, Qt::RightButton, Qt::ShiftModifier, {122, 92});
    QCOMPARE(document.undoStackDepth(), depth + 2);
    QCOMPARE(document.renderToImage().pixelColor(35, 85), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(122, 92), QColor(Qt::blue));
    document.undo();
    QCOMPARE(document.selectedLayerId(), red);
    document.undo();
    QCOMPARE(document.renderToImage(), before);

    const QPointF overlap(54, 54);
    QWheelEvent wheel(overlap, view.window.mapToGlobal(overlap.toPoint()), {}, {0, 120}, Qt::NoButton, Qt::AltModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&view.window, &wheel);
    QCOMPARE(document.selectedLayerId(), blue);
    QCOMPARE(view.viewport.overlapCycleTotal(), 2);
}

void AnnotationViewportTest::altWheelCyclesOverlapsOnEitherAxis()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto bottom = rectangle(document, {20, 20, 60, 60}, Qt::red);
    const auto middle = rectangle(document, {30, 30, 60, 60}, Qt::green);
    const auto top = rectangle(document, {40, 40, 60, 60}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.deselectItem();
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    const QPoint overlap(55, 55);
    const auto wheel = [&](QPoint delta, Qt::KeyboardModifiers modifiers = Qt::AltModifier) {
        QWheelEvent event(overlap, view.window.mapToGlobal(overlap), {}, delta, Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&view.window, &event);
        return event.isAccepted();
    };

    QVERIFY(wheel({-120, 0}));
    QCOMPARE(document.selectedLayerId(), top);
    QCOMPARE(view.viewport.overlapCycleCurrent(), 1);
    QCOMPARE(view.viewport.overlapCycleTotal(), 3);
    QVERIFY(wheel({-120, 0}));
    QCOMPARE(document.selectedLayerId(), middle);
    QVERIFY(wheel({120, 0}));
    QCOMPARE(document.selectedLayerId(), top);
    QVERIFY(wheel({0, 120}));
    QCOMPARE(document.selectedLayerId(), bottom);
    QVERIFY(wheel({120, -120})); // A vertical delta takes priority when both are present.
    QCOMPARE(document.selectedLayerId(), top);
    QCOMPARE(view.viewport.overlapCycleCurrent(), 1);

    QVERIFY(!wheel({-120, 0}, Qt::NoModifier));
    QCOMPARE(document.selectedLayerId(), top);
    QVERIFY(!wheel({0, -120}, Qt::ControlModifier));
    QCOMPARE(document.selectedLayerId(), top);
    QVERIFY(!wheel({}));
    QCOMPARE(document.selectedLayerId(), top);
}

void AnnotationViewportTest::mismatchedReleaseDoesNotFinishCreation()
{
    AnnotationDocument document;
    setUpCanvas(document);
    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setFillColor(Qt::red);
    document.tool()->setShadow(false);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto depth = document.undoStackDepth();
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {20, 20});
    QTest::mouseMove(&view.window, {45, 45});
    QTest::mouseClick(&view.window, Qt::RightButton, {}, {45, 45});
    QVERIFY(view.viewport.isPressed());
    QCOMPARE(document.undoStackDepth(), depth);
    QTest::mouseMove(&view.window, {100, 100});
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {100, 100});
    QVERIFY(!view.viewport.isPressed());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(80, 80), QColor(Qt::red));
}

void AnnotationViewportTest::rejectedPressDoesNotClearSelectionAndCanRetry()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 70, 60}, Qt::red);
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    view.click({35, 40}); // The existing, automatically selected shape becomes explicit.
    QCOMPARE(document.selectedLayerId(), red);
    document.tool()->setType(AnnotationTool::FreehandTool);
    document.tool()->setStrokeColor(Qt::blue);
    document.tool()->setStrokeWidth(8);
    QSignalSpy required(&document, &AnnotationDocument::rasterizeRequired);
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    view.drag({35, 40}, {65, 55});
    QCOMPARE(required.size(), 1);
    QCOMPARE(document.selectedLayerId(), red);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.renderToImage(), before);
    QVERIFY(!view.viewport.isPressed());

    document.rasterizeLayer(red);
    const auto rasterDepth = document.undoStackDepth();
    view.drag({35, 40}, {65, 55});
    QCOMPARE(required.size(), 1);
    QCOMPARE(document.undoStackDepth(), rasterDepth + 1);
    QCOMPARE(document.renderToImage().pixelColor(43, 44), QColor(Qt::blue));
}

void AnnotationViewportTest::textToolReusesPropertyLockedText()
{
    AnnotationDocument document;
    setUpCanvas(document);
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({35, 40});
    const auto text = document.selectedLayerId();
    QVERIFY(text);
    document.selectedItemWrapper()->setText(QStringLiteral("Hello"));
    document.finishItem();
    const auto hit = document.selectionBounds().center().toPoint();
    document.setPropertyLocked(text, true);
    document.deselectItem();
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto layers = document.layerCount();
    const auto depth = document.undoStackDepth();

    view.click(hit);
    QCOMPARE(document.selectedLayerId(), text);
    QCOMPARE(document.selectedItemWrapper()->text(), QStringLiteral("Hello"));
    QCOMPARE(document.layerCount(), layers);
    QCOMPARE(document.undoStackDepth(), depth);
    QVERIFY(document.isPropertyLocked(text));
    document.selectedItemWrapper()->setText(QStringLiteral("Updated"));
    QVERIFY(document.selectedItemWrapper()->commitChanges());
    QCOMPARE(document.selectedItemWrapper()->text(), QStringLiteral("Updated"));
    QCOMPARE(document.layerCount(), layers);
}

void AnnotationViewportTest::switchToolAndDocumentDuringInput()
{
    AnnotationDocument oldDocument;
    AnnotationDocument newDocument;
    setUpCanvas(oldDocument);
    setUpCanvas(newDocument);
    oldDocument.tool()->setType(AnnotationTool::RectangleTool);
    oldDocument.tool()->setFillColor(Qt::red);
    CanvasView view(oldDocument);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    auto depth = oldDocument.undoStackDepth();
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {20, 20});
    QTest::mouseMove(&view.window, {55, 55});
    oldDocument.tool()->setType(AnnotationTool::SelectTool);
    QVERIFY(!view.viewport.isPressed());
    QCOMPARE(oldDocument.undoStackDepth(), depth + 1);
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {55, 55});
    view.click({35, 35});
    QCOMPARE(oldDocument.renderToImage().pixelColor(35, 35), QColor(Qt::red));
    QVERIFY(oldDocument.beginSelectionTransform());
    depth = oldDocument.undoStackDepth();
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {35, 35});
    QTest::mouseMove(&view.window, {80, 80});
    QVERIFY(view.viewport.isPressed());
    view.viewport.setDocument(&newDocument);
    QVERIFY(!view.viewport.isPressed());
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {80, 80});
    QVERIFY(!oldDocument.transformActive());
    QCOMPARE(oldDocument.undoStackDepth(), depth + 1);
    QCOMPARE(oldDocument.renderToImage().pixelColor(80, 80), QColor(Qt::red));

    // Tool settings are shared configuration, so the new document's colour is chosen only now.
    newDocument.tool()->setType(AnnotationTool::RectangleTool);
    newDocument.tool()->setFillColor(Qt::blue);
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {20, 20});
    QTest::mouseMove(&view.window, {55, 55});
    oldDocument.tool()->setType(AnnotationTool::NoTool);
    QVERIFY(view.viewport.isPressed());
    const auto newDepth = newDocument.undoStackDepth();
    view.viewport.setDocument(nullptr);
    QVERIFY(!view.viewport.isPressed());
    QCOMPARE(newDocument.undoStackDepth(), newDepth + 1);
    QCOMPARE(newDocument.renderToImage().pixelColor(35, 35), QColor(Qt::blue));
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {55, 55});
}

void AnnotationViewportTest::disableAndUngrabFinishOwnedGestures()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 35, 35}, Qt::red);
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QTest::mouseMove(&view.window, {35, 35});
    QTRY_VERIFY(view.viewport.isHovered());
    QTRY_VERIFY(!view.viewport.hoveredMousePath().isEmpty());
    view.viewport.setEnabled(false);
    QVERIFY(!view.viewport.isHovered());
    QVERIFY(view.viewport.hoveredMousePath().isEmpty());
    view.viewport.setEnabled(true);
    QTest::mouseMove(&view.window, {36, 35});
    QTRY_VERIFY(view.viewport.isHovered());
    view.viewport.setDocument(nullptr);
    QVERIFY(!view.viewport.isHovered());
    QVERIFY(view.viewport.hoveredMousePath().isEmpty());
    view.viewport.setDocument(&document);
    QTest::mouseMove(&view.window, {37, 35});
    QTRY_VERIFY(view.viewport.isHovered());
    QTRY_VERIFY(!view.viewport.hoveredMousePath().isEmpty());

    view.click({36, 35});
    QCOMPARE(document.selectedLayerId(), red);
    auto depth = document.undoStackDepth();
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {36, 35});
    QTest::mouseMove(&view.window, {85, 85});
    view.viewport.ungrabMouse();
    QVERIFY(!view.viewport.isPressed());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(85, 85), QColor(Qt::red));
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {85, 85});

    document.tool()->setType(AnnotationTool::RectangleTool);
    document.tool()->setFillColor(Qt::blue);
    depth = document.undoStackDepth();
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {130, 35});
    QTest::mouseMove(&view.window, {175, 80});
    view.viewport.setEnabled(false);
    QVERIFY(!view.viewport.isPressed());
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(150, 50), QColor(Qt::blue));
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {175, 80});
}

void AnnotationViewportTest::destroyDocumentDuringPress()
{
    auto document = std::make_unique<AnnotationDocument>();
    setUpCanvas(*document);
    document->tool()->setType(AnnotationTool::RectangleTool);
    CanvasView view(*document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {20, 20});
    QTest::mouseMove(&view.window, {75, 75});
    QVERIFY(view.viewport.isPressed());
    QVERIFY(view.viewport.isAnyPressed());
    QSignalSpy documentChanges(&view.viewport, &AnnotationViewport::documentChanged);
    document.reset();
    QVERIFY(!view.viewport.document());
    QVERIFY(!view.viewport.isPressed());
    QVERIFY(!view.viewport.isAnyPressed());
    QVERIFY(!view.viewport.isHovered());
    QCOMPARE(documentChanges.size(), 1);
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {75, 75});
}

// D34/J4: dragging a placed image past the edge grows the canvas shown on release, while the
// placement stays open; Esc takes it all back, Enter records it as one edit.
void AnnotationViewportTest::placementGrowsTheCanvasOnRelease()
{
    AnnotationDocument document;
    setUpCanvas(document);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();
    QImage image(40, 30, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::blue);
    for (const auto key : {Qt::Key_Escape, Qt::Key_Return}) {
        QVERIFY(document.insertImage(image, QPointF(150, 60)));
        view.drag({170, 75}, {238, 75});
        QVERIFY(document.placementActive());
        QCOMPARE(document.canvasRect(), QRectF(0, 0, 258, 180));
        // The committed document is what an export gets until the placement is accepted.
        QCOMPARE(document.renderToImage(), before);
        QTest::keyClick(&view.window, key);
        QVERIFY(!document.placementActive());
        if (key == Qt::Key_Escape) {
            QCOMPARE(document.canvasRect(), QRectF(0, 0, 240, 180));
            QCOMPARE(document.undoStackDepth(), depth);
            QCOMPARE(document.renderToImage(), before);
        }
    }
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 258, 180));
    QCOMPARE(document.undoStackDepth(), depth + 1);
    const auto placed = document.renderToImage();
    QCOMPARE(placed.size(), QSize(258, 180));
    QCOMPARE(placed.pixelColor(250, 75), QColor(Qt::blue));
    // What was there did not move.
    QCOMPARE(placed.pixelColor(100, 100), QColor(Qt::white));
    document.undo();
    QCOMPARE(document.canvasRect(), QRectF(0, 0, 240, 180));
    QCOMPARE(document.renderToImage(), before);
}

// B8: two layers with the same outline are still two layers; hovering the one that is not
// selected shows its outline.
void AnnotationViewportTest::hoverOutlineFollowsLayerIdentity()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto bottom = rectangle(document, {40, 40, 60, 40}, Qt::red);
    const auto top = rectangle(document, {40, 40, 60, 40}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(bottom);
    CanvasView view(document);
    QQmlEngine engine;
    const auto hover = loadTool(engine, QStringLiteral("HoverOutline"), view.viewport);
    QVERIFY(hover);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QTest::mouseMove(&view.window, {70, 60});
    QTRY_COMPARE(view.viewport.hoveredLayerId(), top);
    QTRY_VERIFY(hover->property("item").value<QQuickItem *>());
    auto *outline = hover->property("item").value<QQuickItem *>();
    QTRY_VERIFY(outline->isVisible());
    document.selectLayer(top);
    QTRY_VERIFY(!outline->isVisible());
}

// B8: the text editor edits one text object; a group selection and a transform session both
// belong to the selection tool, whose handles appear for a single text object too.
void AnnotationViewportTest::textEditorGivesWayToGroupsAndHandles()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto other = rectangle(document, {150, 100, 40, 30}, Qt::red);
    document.deselectItem();
    document.tool()->setType(AnnotationTool::TextTool);
    // Large enough that the handles sit on the real corners rather than on a minimum span.
    QFont font;
    font.setPixelSize(24);
    document.tool()->setFont(font);
    document.tool()->setTextOrientation(AnnotationTool::HorizontalText);
    document.beginItem({35, 40});
    const auto text = document.selectedLayerId();
    document.selectedItemWrapper()->setText(QStringLiteral("Hello world\nsecond line"));
    document.finishItem();
    CanvasView view(document);
    QQmlEngine engine;
    const auto editor = loadTool(engine, QStringLiteral("TextTool"), view.viewport);
    const auto selection = loadTool(engine, QStringLiteral("AnnotationSelectionTool"), view.viewport);
    QVERIFY(editor && selection);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    document.selectLayer(text);
    QTRY_VERIFY(editor->property("shouldShow").toBool());

    document.toggleLayerSelection(other);
    QVERIFY(document.hasMultipleSelection());
    QTRY_VERIFY(!editor->property("shouldShow").toBool());

    document.selectLayer(text);
    QTRY_VERIFY(editor->property("shouldShow").toBool());
    QVERIFY(document.beginSelectionTransform());
    QTRY_VERIFY(selection->property("showTransform").toBool());
    QVERIFY(!editor->property("shouldShow").toBool());
    // The handles are really there: a corner drags the text object's bounds, Esc restores them.
    auto *handles = qobject_cast<QQuickItem *>(selection.get());
    QVERIFY(handles);
    // The loader animates in; the handles exist only once its item is there and shown.
    QTRY_VERIFY(handles->property("item").value<QQuickItem *>() && handles->property("item").value<QQuickItem *>()->isVisible());
    const auto bounds = document.selectionGeometryBounds();
    const auto corner = handles->mapToScene(document.selectionBounds().bottomRight()).toPoint() + QPoint(1, 1);
    QTest::mousePress(&view.window, Qt::LeftButton, {}, corner);
    QVERIFY(selection->property("dragging").toBool());
    for (int i = 1; i <= 4; ++i) {
        QTest::mouseMove(&view.window, corner + QPoint(6, 4) * i);
    }
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, corner + QPoint(24, 16));
    QVERIFY(document.transformActive());
    QVERIFY(document.selectionGeometryBounds().bottomRight().x() > bounds.bottomRight().x() + 10);
    QTest::keyClick(&view.window, Qt::Key_Escape);
    QCOMPARE(document.selectionGeometryBounds(), bounds);
    QTRY_VERIFY(editor->property("shouldShow").toBool());
}

// D35: vertical text is edited in the layout the document draws: Down is the next glyph of the
// column, Right the same row of the next column. A horizontal TextArea would jump elsewhere.
void AnnotationViewportTest::verticalTextEditorFollowsTheDocumentLayout()
{
    AnnotationDocument document;
    setUpCanvas(document);
    document.tool()->setType(AnnotationTool::TextTool);
    document.tool()->setTextOrientation(AnnotationTool::VerticalText);
    document.beginItem({35, 40});
    document.selectedItemWrapper()->setText(QStringLiteral("ABC\nDE"));
    document.finishItem();
    document.tool()->setTextOrientation(AnnotationTool::HorizontalText);
    CanvasView view(document);
    QQmlEngine engine;
    const auto editor = loadTool(engine, QStringLiteral("TextTool"), view.viewport);
    QVERIFY(editor);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QTRY_VERIFY(editor->property("shouldShow").toBool());
    QTRY_VERIFY(editor->property("item").value<QQuickItem *>());
    auto *field = editor->property("item").value<QQuickItem *>();
    QVERIFY(field->property("vertical").toBool());
    field->forceActiveFocus();
    field->setProperty("cursorPosition", 0);
    QTest::keyClick(&view.window, Qt::Key_Down);
    QCOMPARE(field->property("cursorPosition").toInt(), 1);
    QTest::keyClick(&view.window, Qt::Key_Right);
    QCOMPARE(field->property("cursorPosition").toInt(), 5);
    QTest::keyClick(&view.window, Qt::Key_Down, Qt::ShiftModifier);
    QCOMPARE(field->property("selectionStart").toInt(), 5);
    QCOMPARE(field->property("selectionEnd").toInt(), 6);
    // Typing still goes through the TextArea into the object.
    QTest::keyClick(&view.window, Qt::Key_X);
    QCOMPARE(document.selectedItemWrapper()->text(), QStringLiteral("ABC\nDx"));
}

void AnnotationViewportTest::moveFollowsAndCancels()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 65, 50}, Qt::red);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(red);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto before = document.renderToImage();
    const auto depth = document.undoStackDepth();

    // The dashed outline follows a single object while it is dragged, not only after release.
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {35, 40});
    QTest::mouseMove(&view.window, {85, 90});
    QVERIFY(document.selectionPath().contains(QPointF(120, 110)));
    QVERIFY(!document.selectionPath().contains(QPointF(25, 25)));
    // Esc puts it back and records nothing, as it does in a transform session.
    QTest::keyClick(&view.window, Qt::Key_Escape);
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {85, 90});
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);
    QCOMPARE(document.selectedLayerId(), red);

    // With no tool, the viewport takes no input: Shift+right does not move anything either.
    document.tool()->setType(AnnotationTool::NoTool);
    view.drag({35, 40}, {85, 90}, Qt::RightButton, Qt::ShiftModifier);
    QCOMPARE(document.renderToImage(), before);
    QCOMPARE(document.undoStackDepth(), depth);

    // A command issued mid-drag records the move first, then acts on the moved layer.
    document.tool()->setType(AnnotationTool::SelectTool);
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {35, 40});
    QTest::mouseMove(&view.window, {85, 90});
    document.rasterizeLayer(red);
    // That command ended the drag's move; the rest of the drag does not start another one.
    QTest::mouseMove(&view.window, {95, 100});
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {95, 100});
    QCOMPARE(document.undoStackDepth(), depth + 2);
    QCOMPARE(document.renderToImage().pixelColor(120, 110), QColor(Qt::red));
    QCOMPARE(document.renderToImage().pixelColor(140, 115), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(25, 25), QColor(Qt::white));
    QCOMPARE(document.layerModel()->index(0).data(LayerModel::KindRole).toInt(), static_cast<int>(LayerKind::Raster));
    document.undo();
    document.undo();
    QCOMPARE(document.renderToImage(), before);

    // Undo mid-drag takes the move back for good: moving on and releasing elsewhere records
    // nothing, for a Select drag and for Shift+right alike.
    document.selectLayer(red);
    for (const auto button : {Qt::LeftButton, Qt::RightButton}) {
        const auto mods = button == Qt::RightButton ? Qt::ShiftModifier : Qt::NoModifier;
        QTest::mousePress(&view.window, button, mods, {35, 40});
        QTest::mouseMove(&view.window, {85, 90});
        QVERIFY(document.selectionPath().contains(QPointF(120, 110)));
        document.undo();
        QVERIFY(!document.selectionPath().contains(QPointF(120, 110)));
        QTest::mouseMove(&view.window, {95, 100});
        QTest::mouseRelease(&view.window, button, mods, {100, 105});
        QCOMPARE(document.renderToImage(), before);
        QCOMPARE(document.undoStackDepth(), depth);
    }
}

void AnnotationViewportTest::frozenSelectionLetsDragsThrough()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto blue = rectangle(document, {55, 25, 40, 30}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    // The locked screenshot, chosen in the Layers panel, covers the whole canvas.
    document.selectLayer(baseLayer(document));
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto depth = document.undoStackDepth();
    view.drag({65, 40}, {115, 90});
    QCOMPARE(document.selectedLayerId(), blue);
    QCOMPARE(document.renderToImage().pixelColor(115, 90), QColor(Qt::blue));
    QCOMPARE(document.undoStackDepth(), depth + 1);

    // A drag from empty canvas starts a rubber band rather than a refused move.
    document.selectLayer(baseLayer(document));
    QTest::mousePress(&view.window, Qt::LeftButton, {}, {10, 10});
    QTest::mouseMove(&view.window, {200, 160});
    QVERIFY(view.viewport.rubberBandActive());
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, {200, 160});
    QCOMPARE(document.selectedLayerId(), blue);

    // In a group frozen by one property-locked member, a drag on the free member moves that
    // member alone instead of being refused as a move of the whole group.
    const auto green = rectangle(document, {150, 110, 40, 30}, Qt::green);
    const auto locked = rectangle(document, {150, 20, 40, 30}, Qt::magenta);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.setPropertyLocked(locked, true);
    document.selectLayer(locked);
    document.toggleLayerSelection(green);
    QVERIFY(document.hasMultipleSelection());
    const auto groupDepth = document.undoStackDepth();
    view.drag({160, 120}, {140, 120});
    QCOMPARE(document.selectedLayerId(), green);
    QVERIFY(!document.hasMultipleSelection());
    QCOMPARE(document.undoStackDepth(), groupDepth + 1);
    QCOMPARE(document.renderToImage().pixelColor(135, 125), QColor(Qt::green));
    QCOMPARE(document.renderToImage().pixelColor(185, 125), QColor(Qt::white));
    QCOMPARE(document.renderToImage().pixelColor(170, 35), QColor(Qt::magenta));
}

void AnnotationViewportTest::emptyTextDoesNotStrandMoves()
{
    AnnotationDocument document;
    setUpCanvas(document);
    rectangle(document, {20, 20, 40, 30}, Qt::red);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    // A Text click that is never typed into, then Shift+right on the rectangle.
    document.tool()->setType(AnnotationTool::TextTool);
    view.click({150, 120});
    const auto depth = document.undoStackDepth();
    view.drag({30, 30}, {80, 80}, Qt::RightButton, Qt::ShiftModifier);
    QCOMPARE(document.undoStackDepth(), depth + 1);
    QCOMPARE(document.renderToImage().pixelColor(80, 80), QColor(Qt::red));

    // The same, leaving the text box by switching to Select.
    view.click({150, 120});
    document.tool()->setType(AnnotationTool::SelectTool);
    view.drag({80, 80}, {130, 130});
    QCOMPARE(document.undoStackDepth(), depth + 2);
    QCOMPARE(document.renderToImage().pixelColor(130, 130), QColor(Qt::red));
    document.undo();
    QCOMPARE(document.renderToImage().pixelColor(80, 80), QColor(Qt::red));
}

void AnnotationViewportTest::deleteRemovesSelectedText()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto red = rectangle(document, {20, 20, 30, 30}, Qt::red);
    document.tool()->setType(AnnotationTool::TextTool);
    document.beginItem({120, 60});
    const auto text = document.selectedLayerId();
    document.selectedItemWrapper()->setText(QStringLiteral("Hello"));
    document.finishItem();
    document.tool()->setType(AnnotationTool::SelectTool);
    CanvasView view(document);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    const auto before = document.renderToImage();
    const auto layers = document.layerCount();

    // The text alone, then a group whose primary member is the text.
    for (const bool group : {false, true}) {
        document.selectLayer(text);
        if (group) {
            document.toggleLayerSelection(red);
            document.toggleLayerSelection(text);
            document.toggleLayerSelection(text);
        }
        QCOMPARE(document.primaryLayerId(), text);
        QTest::keyClick(&view.window, Qt::Key_Delete);
        QCOMPARE(document.layerCount(), layers - (group ? 2 : 1));
        document.undo();
        QCOMPARE(document.layerCount(), layers);
        QCOMPARE(document.renderToImage(), before);
    }
}

void AnnotationViewportTest::ctrlResizeFollowsThePointer()
{
    AnnotationDocument document;
    setUpCanvas(document);
    const auto id = rectangle(document, {40, 40, 60, 40}, Qt::red);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(id);
    CanvasView view(document);
    QQmlEngine engine;
    const auto selection = loadSelectionTool(engine, view);
    QVERIFY(selection);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));

    const auto bounds = document.selectionGeometryBounds();
    QVERIFY(document.beginSelectionTransform());
    QTRY_VERIFY(selection->property("showTransform").toBool());
    const QPoint edge(qRound(document.selectionBounds().right()) + 1, qRound(bounds.center().y()));
    QTest::mousePress(&view.window, Qt::LeftButton, Qt::ControlModifier, edge);
    QVERIFY(selection->property("dragging").toBool());
    for (int i = 1; i <= 4; ++i) {
        QTest::mouseEvent(QTest::MouseMove, &view.window, Qt::NoButton, Qt::ControlModifier, edge + QPoint(3 * i, 0));
    }
    QTest::mouseRelease(&view.window, Qt::LeftButton, Qt::ControlModifier, edge + QPoint(12, 0));
    // Ctrl resizes about the centre: the grabbed edge follows the pointer 12 px, the other
    // edge moves 12 px the other way.
    const auto resized = document.selectionGeometryBounds();
    QVERIFY2(std::abs(resized.right() - (bounds.right() + 12)) < 1, qPrintable(QString::number(resized.right())));
    QVERIFY2(std::abs(resized.left() - (bounds.left() - 12)) < 1, qPrintable(QString::number(resized.left())));
    QCOMPARE(resized.height(), bounds.height());
    QTest::keyClick(&view.window, Qt::Key_Escape);
    QCOMPARE(document.selectionGeometryBounds(), bounds);
}

void AnnotationViewportTest::rotateHandleKeepsItsPivot()
{
    AnnotationDocument document;
    setUpCanvas(document);
    // An L-shaped group: its bounding box centre moves as it turns.
    const auto large = rectangle(document, {50, 40, 100, 8}, Qt::red);
    const auto small = rectangle(document, {50, 48, 8, 60}, Qt::blue);
    document.tool()->setType(AnnotationTool::SelectTool);
    document.selectLayer(large);
    document.toggleLayerSelection(small);
    CanvasView view(document);
    QQmlEngine engine;
    const auto selection = loadSelectionTool(engine, view);
    QVERIFY(selection);
    QVERIFY(QTest::qWaitForWindowExposed(&view.window));
    QVERIFY(document.beginSelectionTransform());
    QTRY_VERIFY(selection->property("showTransform").toBool());

    QQuickItem *rotate = nullptr;
    for (auto *item : selection->findChildren<QQuickItem *>()) {
        if (item->property("rotating").toBool() && item->isVisible()) {
            rotate = item;
        }
    }
    QVERIFY(rotate);
    const auto initial = document.selectionGeometryBounds();
    const auto pivot = initial.center();
    const auto press = rotate->mapToScene(QPointF(rotate->width() / 2, rotate->height() / 2));
    const auto arm = press - pivot;
    QTest::mousePress(&view.window, Qt::LeftButton, {}, press.toPoint());
    QVERIFY(selection->property("dragging").toBool());
    for (int step = 1; step <= 18; ++step) {
        const qreal angle = qDegreesToRadians(5.0 * step);
        const QPointF turned(arm.x() * std::cos(angle) - arm.y() * std::sin(angle), arm.x() * std::sin(angle) + arm.y() * std::cos(angle));
        QTest::mouseMove(&view.window, (pivot + turned).toPoint());
    }
    // A quarter turn about the pivot swaps the uneven box's sides and leaves it centred there.
    const auto turnedBounds = document.selectionGeometryBounds();
    const auto centre = turnedBounds.center();
    QVERIFY2(QLineF(centre, pivot).length() < 2, qPrintable(QStringLiteral("%1,%2 vs %3,%4").arg(centre.x()).arg(centre.y()).arg(pivot.x()).arg(pivot.y())));
    QVERIFY(std::abs(turnedBounds.width() - initial.height()) < 2);
    QVERIFY(std::abs(turnedBounds.height() - initial.width()) < 2);
    QTest::mouseRelease(&view.window, Qt::LeftButton, {}, (pivot + QPointF(-arm.y(), arm.x())).toPoint());
    QTest::keyClick(&view.window, Qt::Key_Escape);
    QCOMPARE(document.selectionGeometryBounds(), initial);
}

QTEST_MAIN(AnnotationViewportTest)
#include "annotationviewporttest.moc"
