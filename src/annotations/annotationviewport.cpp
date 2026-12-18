/*
 *  SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 *  SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "annotationviewport.h"
#include "annotationdocument_p.h"
#include "utils.h"

#include <QCursor>
#include <QGuiApplication>
#include <QPainter>
#include <QPointer>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGRectangleNode>
#include <QScreen>
#include <QStyleHints>

#include <utility>

static QList<AnnotationViewport *> s_viewportInstances{};
static bool s_synchronizingAnyPressed = false;
static bool s_isAnyPressed = false;

class AnnotationViewportPrivate
{
public:
    enum class Gesture {
        None,
        Select,
        Move,
        Transform,
        Band,
        Create,
        TextEdit,
        TransientMove,
    };

    AnnotationViewport *const q = nullptr;
    QPointer<AnnotationDocument> document;
    QMetaObject::Connection toolConnection;
    Gesture gesture = Gesture::None;
    QPointF scenePressPosition;
    LayerId pressHit = 0;
    bool pressInsideSelection = false;
    // Whether this drag's move preview has begun, so that one ended from outside is noticed.
    bool moveStarted = false;
    bool shiftClick = false;
    QRectF viewportRect;
    QPointF localHoverPosition;
    QPointF localPressPosition;
    QPointF lastPointerPos;
    QPointF lastDocumentMovePos;
    bool isHovered = false;
    bool isPressed = false;
    bool acceptKeyReleaseEvents = false;
    QPainterPath hoveredMousePath;
    LayerId hoveredLayerId = 0;
    bool repaintBaseImage = true;
    bool repaintAnnotations = true;
    // Where the annotations texture was last drawn, and whether that lies on whole device pixels.
    QRectF annotationsRect;
    bool backgroundAligned = true;
    QList<LayerId> overlapCycleStack;
    LayerId overlapCycleSelection = 0;
    int overlapCycleIndex = -1;
    int overlapCycleCurrent = 0;
    int overlapCycleTotal = 0;
    quint64 contentGeneration = 0;
    quint64 overlapCycleGeneration = 0;
    QRectF rubberBand;
    bool rubberBandActive = false;
    QColor voidTone = Qt::darkGray;

    AnnotationViewportPrivate(AnnotationViewport *q)
        : q(q)
    {
    }

    QPointF inputOffset() const;
    bool shouldIgnoreInput() const;
    void setHoverPosition(const QPointF &point);
    void setHovered(bool hovered);
    void setPressPosition(const QPointF &point);
    void setPressed(bool pressed);
    void clearPointerGesture();
    bool handleGestureButton(Qt::MouseButtons buttons) const;
    void clearHover();
    void setAnyPressed();
    void setHoveredMousePath(const QPainterPath &path, LayerId id = 0);
    void setCursorForToolType();
    void resetOverlapCycle();
    void setOverlapCycleFeedback(int current, int total);
    bool coversWholePixels(const QRectF &rect) const;
    void checkBackgroundAlignment();
};

QPointF AnnotationViewportPrivate::inputOffset() const
{
    return viewportRect.topLeft();
}

static QRectF forgivingHitRect(const QPointF &position)
{
    return {position - QPointF(4, 4), QSizeF(8, 8)};
}

class AnnotationViewportNode : public QSGNode
{
    QSGRectangleNode *m_backgroundNode;
    QSGImageNode *m_backgroundImageNode = nullptr;
    QSGImageNode *m_annotationsNode;

public:
    AnnotationViewportNode(QSGRectangleNode *backgroundNode, QSGImageNode *annotationsNode)
        : QSGNode()
        , m_backgroundNode(backgroundNode)
        , m_annotationsNode(annotationsNode)
    {
        appendChildNode(backgroundNode);
        annotationsNode->setOwnsTexture(true);
        appendChildNode(annotationsNode);
    }
    QSGRectangleNode *backgroundNode() const
    {
        return m_backgroundNode;
    }
    QSGImageNode *backgroundImageNode() const
    {
        return m_backgroundImageNode;
    }
    // Only a view whose background a rectangle cannot reproduce gets it as a texture. The node
    // is attached complete: a renderer may read its texture as soon as it joins the tree.
    void attachBackgroundImage(QSGImageNode *node)
    {
        m_backgroundImageNode = node;
        insertChildNodeBefore(node, m_annotationsNode);
    }
    void dropBackgroundImage()
    {
        if (m_backgroundImageNode) {
            removeChildNode(m_backgroundImageNode);
            delete m_backgroundImageNode;
            m_backgroundImageNode = nullptr;
        }
    }
    QSGImageNode *annotationsNode() const
    {
        return m_annotationsNode;
    }
};

AnnotationViewport::AnnotationViewport(QQuickItem *parent)
    : QQuickItem(parent)
    , d(std::make_unique<AnnotationViewportPrivate>(this))
{
    s_viewportInstances.append(this);
    setFlags({ItemIsFocusScope, ItemHasContents, ItemIsViewport, ItemObservesViewport});
    setAcceptHoverEvents(true);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
}

AnnotationViewport::~AnnotationViewport() noexcept
{
    QObject::disconnect(d->toolConnection);
    if (d->document) {
        disconnect(d->document, nullptr, this, nullptr);
    }
    finishPointerGesture();
    s_viewportInstances.removeOne(this);
}

QRectF AnnotationViewport::viewportRect() const
{
    return d->viewportRect;
}

void AnnotationViewport::setViewportRect(const QRectF &rect)
{
    if (rect == d->viewportRect) {
        return;
    }
    d->viewportRect = rect;
    Q_EMIT viewportRectChanged();
    d->repaintBaseImage = true;
    d->repaintAnnotations = true;
    update();
}

AnnotationDocument *AnnotationViewport::document() const
{
    return d->document;
}

void AnnotationViewport::setDocument(AnnotationDocument *doc)
{
    if (d->document == doc) {
        return;
    }

    const auto previous = d->document;
    QObject::disconnect(d->toolConnection);
    if (previous) {
        disconnect(previous, nullptr, this, nullptr);
    }
    finishPointerGesture();
    if (previous && previous->transformActive()) {
        previous->commitSelectionTransform();
    }
    d->clearHover();

    d->document = doc;
    d->resetOverlapCycle();
    d->repaintBaseImage = true;
    d->repaintAnnotations = true;
    ++d->contentGeneration;
    // Deriving the tone samples the canvas, so it runs once per base image, never per repaint,
    // and never at all in the capture overlay where the canvas covers the whole viewport.
    auto updateVoidTone = [this] {
        if (!d->document || d->document->canvasRect().isEmpty()) {
            return;
        }
        const auto tone = deriveVoidTone(d->document->canvasBaseSample());
        if (tone != d->voidTone) {
            d->voidTone = tone;
            Q_EMIT voidToneChanged();
        }
    };
    updateVoidTone();
    auto repaint = [this, updateVoidTone](AnnotationDocument::RepaintTypes types) {
        using RepaintType = AnnotationDocument::RepaintType;
        if (types.testFlag(RepaintType::BaseImage)) {
            d->repaintBaseImage = true;
            updateVoidTone();
        }
        if (types.testFlag(RepaintType::Annotations)) {
            d->repaintAnnotations = true;
            ++d->contentGeneration;
        }
        update();
    };
    if (doc) {
        connect(doc, &AnnotationDocument::repaintNeeded, this, repaint);
        connect(doc, &QObject::destroyed, this, [this] {
            // The document's private state is already gone. Only reset viewport state.
            d->document.clear();
            QObject::disconnect(d->toolConnection);
            d->clearPointerGesture();
            d->clearHover();
            d->resetOverlapCycle();
            d->setCursorForToolType();
            Q_EMIT documentChanged();
            update();
        });
        d->toolConnection = connect(doc->tool(), &AnnotationTool::typeChanged, this, [this] {
            // The document settles its own creation before this connection runs.
            if (d->gesture == AnnotationViewportPrivate::Gesture::Create) {
                d->clearPointerGesture();
            } else {
                finishPointerGesture();
            }
            d->setCursorForToolType();
            d->setHoveredMousePath({});
            if (d->shouldIgnoreInput()) {
                d->clearHover();
            }
        });
    }
    d->setCursorForToolType();
    Q_EMIT documentChanged();
    update();
}

QPointF AnnotationViewport::hoverPosition() const
{
    return d->localHoverPosition;
}

void AnnotationViewportPrivate::setHoverPosition(const QPointF &point)
{
    if (localHoverPosition == point) {
        return;
    }
    localHoverPosition = point;
    Q_EMIT q->hoverPositionChanged();
}

bool AnnotationViewport::isHovered() const
{
    return d->isHovered;
}

void AnnotationViewportPrivate::setHovered(bool hovered)
{
    if (isHovered == hovered) {
        return;
    }

    isHovered = hovered;
    Q_EMIT q->hoveredChanged();
}

QPointF AnnotationViewport::pressPosition() const
{
    return d->localPressPosition;
}

void AnnotationViewportPrivate::setPressPosition(const QPointF &point)
{
    if (localPressPosition == point) {
        return;
    }
    localPressPosition = point;
    Q_EMIT q->pressPositionChanged();
}

bool AnnotationViewport::isPressed() const
{
    return d->isPressed;
}

void AnnotationViewportPrivate::setPressed(bool pressed)
{
    if (isPressed == pressed) {
        return;
    }

    isPressed = pressed;
    Q_EMIT q->pressedChanged();
    setAnyPressed();
}

void AnnotationViewportPrivate::clearPointerGesture()
{
    gesture = Gesture::None;
    pressHit = 0;
    moveStarted = false;
    acceptKeyReleaseEvents = false;
    if (rubberBandActive) {
        rubberBand = {};
        rubberBandActive = false;
        Q_EMIT q->rubberBandChanged();
    }
    setPressed(false);
}

bool AnnotationViewportPrivate::handleGestureButton(Qt::MouseButtons buttons) const
{
    return gesture != Gesture::None && buttons.testFlag(gesture == Gesture::TransientMove ? Qt::RightButton : Qt::LeftButton);
}

void AnnotationViewportPrivate::clearHover()
{
    setHovered(false);
    setHoveredMousePath({});
}

void AnnotationViewport::finishPointerGesture()
{
    using Gesture = AnnotationViewportPrivate::Gesture;
    const auto gesture = d->gesture;
    const auto doc = d->document;
    d->clearPointerGesture();
    if (!doc) {
        return;
    }
    if (gesture == Gesture::Create && doc->d->creationInProgress) {
        doc->finishItem();
    } else if (gesture == Gesture::Move || gesture == Gesture::TransientMove) {
        doc->d->commitMove();
    } else if (gesture == Gesture::Transform) {
        // D34: a released drag grows the canvas shown; the session itself stays open.
        doc->d->growCanvasToPreview();
    }
}

bool AnnotationViewport::isAnyPressed() const
{
    return s_isAnyPressed;
}

void AnnotationViewportPrivate::setAnyPressed()
{
    if (s_synchronizingAnyPressed || s_isAnyPressed == isPressed) {
        return;
    }
    s_synchronizingAnyPressed = true;
    // If pressed is true, anyPressed is guaranteed to be true.
    // If pressed is false, anyPressed may still be true if another viewport is pressed.
    const bool oldAnyPressed = s_isAnyPressed;
    if (isPressed) {
        s_isAnyPressed = isPressed;
    } else {
        for (const auto viewport : std::as_const(s_viewportInstances)) {
            s_isAnyPressed = viewport->isPressed();
            if (s_isAnyPressed) {
                break;
            }
        }
    }
    // Don't emit if s_isAnyPressed still hasn't changed
    if (oldAnyPressed != s_isAnyPressed) {
        for (const auto viewport : std::as_const(s_viewportInstances)) {
            Q_EMIT viewport->anyPressedChanged();
        }
    }
    s_synchronizingAnyPressed = false;
}

QPainterPath AnnotationViewport::hoveredMousePath() const
{
    return d->hoveredMousePath;
}

qulonglong AnnotationViewport::hoveredLayerId() const
{
    return d->hoveredLayerId;
}

void AnnotationViewportPrivate::setHoveredMousePath(const QPainterPath &path, LayerId id)
{
    // Distinct layers can share an outline exactly, so the identity changes on its own too.
    if (path == hoveredMousePath && id == hoveredLayerId) {
        return;
    }
    hoveredMousePath = path;
    hoveredLayerId = id;
    Q_EMIT q->hoveredMousePathChanged();
}

int AnnotationViewport::overlapCycleCurrent() const
{
    return d->overlapCycleCurrent;
}

int AnnotationViewport::overlapCycleTotal() const
{
    return d->overlapCycleTotal;
}

QRectF AnnotationViewport::rubberBand() const
{
    return d->rubberBand;
}

bool AnnotationViewport::rubberBandActive() const
{
    return d->rubberBandActive;
}

void AnnotationViewportPrivate::setOverlapCycleFeedback(int current, int total)
{
    if (overlapCycleCurrent == current && overlapCycleTotal == total) {
        return;
    }
    overlapCycleCurrent = current;
    overlapCycleTotal = total;
    Q_EMIT q->overlapCycleFeedbackChanged();
}

void AnnotationViewportPrivate::resetOverlapCycle()
{
    overlapCycleStack.clear();
    overlapCycleSelection = 0;
    overlapCycleIndex = -1;
    overlapCycleGeneration = contentGeneration;
    setOverlapCycleFeedback(0, 0);
}

QMatrix4x4 AnnotationViewport::documentInputTransform() const
{
    auto transform = d->document->d->inputTransform;
    const auto [dx, dy] = d->inputOffset();
    transform.translate(dx, dy);
    return transform;
}

void AnnotationViewport::hoverEnterEvent(QHoverEvent *event)
{
    if (d->shouldIgnoreInput()) {
        QQuickItem::hoverEnterEvent(event);
        return;
    }
    hoverMoveEvent(event);
}

void AnnotationViewport::hoverMoveEvent(QHoverEvent *event)
{
    if (d->shouldIgnoreInput()) {
        QQuickItem::hoverMoveEvent(event);
        return;
    }
    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    d->setHoverPosition(position);
    d->setHovered(true);

    if (d->document->tool()->type() == AnnotationTool::SelectTool && !d->isPressed) {
        const auto rect = documentInputTransform().mapRect(forgivingHitRect(position));
        const auto doc = d->document->d.get();
        if (const auto layer = doc->itemAt(rect); const auto item = doc->renderedLayer(layer)) {
            d->setHoveredMousePath(Traits::interactivePath(item->traits()), layer->id);
            return;
        }
    }
    d->setHoveredMousePath({});
}

void AnnotationViewport::hoverLeaveEvent(QHoverEvent *event)
{
    d->clearHover();
    QQuickItem::hoverLeaveEvent(event);
}

void AnnotationViewport::mousePressEvent(QMouseEvent *event)
{
    using Gesture = AnnotationViewportPrivate::Gesture;
    const bool transient = event->button() == Qt::RightButton && event->modifiers().testFlag(Qt::ShiftModifier);
    if (!window() || !isEnabled() || !d->document || d->gesture != Gesture::None || event->buttons() != event->button() || d->shouldIgnoreInput()
        || (!transient && event->button() != Qt::LeftButton)) {
        QQuickItem::mousePressEvent(event);
        return;
    }

    const auto doc = d->document;
    const auto toolType = doc->tool()->type();
    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    const auto transform = documentInputTransform();
    const auto documentPosition = transform.map(position);
    if (transient || toolType == AnnotationTool::SelectTool) {
        d->pressHit = doc->itemsAt(transform.mapRect(forgivingHitRect(position))).value(0);
        if (transient && !d->pressHit) {
            QQuickItem::mousePressEvent(event);
            return;
        }
        d->gesture = transient ? Gesture::TransientMove : Gesture::Select;
        // The selection's bounds take a drag only when the selection can actually move; a
        // locked or hidden selection lets the press reach what lies under it (D30/D32).
        d->pressInsideSelection = !transient && doc->d->canMove(doc->d->selectedIds) && doc->selectionBounds().contains(documentPosition);
        d->shiftClick = !transient && event->modifiers().testFlag(Qt::ShiftModifier);
    } else if (doc->tool()->isCreationTool() && !doc->transformActive()) {
        const auto hit = toolType == AnnotationTool::TextTool ? doc->d->itemAt(transform.mapRect(forgivingHitRect(position))) : nullptr;
        if (hit && hit->kind == LayerKind::Text && !hit->contentLocked && !hit->layerLocked) {
            // The text editor takes focus via pressedChanged. This press owns no creation.
            d->gesture = Gesture::TextEdit;
            doc->selectLayer(hit->id);
        } else {
            doc->selectedItemWrapper()->commitChanges();
            if (!doc || doc != d->document || !isEnabled() || doc->tool()->type() != toolType) {
                event->ignore();
                return;
            }
            // The document can notify observers once it has accepted creation. A synchronous
            // detach or disable at that point must be able to finish the owned gesture.
            d->gesture = Gesture::Create;
            doc->beginItem(documentPosition);
            if (!doc || doc != d->document || d->gesture != Gesture::Create) {
                event->ignore();
                return;
            }
            if (!doc->d->creationInProgress) {
                d->clearPointerGesture();
                event->ignore();
                return;
            }
        }
    } else {
        QQuickItem::mousePressEvent(event);
        return;
    }

    d->scenePressPosition = event->scenePosition();
    d->lastDocumentMovePos = documentPosition;
    d->lastPointerPos = position;
    d->setHoveredMousePath({});
    d->setPressPosition(position);
    if (d->gesture != Gesture::None) {
        d->setPressed(true);
        event->accept();
    } else {
        event->ignore();
    }
}

void AnnotationViewport::advancePointerGesture(const QPointF &position, const QPointF &scenePosition, Qt::KeyboardModifiers modifiers)
{
    using Gesture = AnnotationViewportPrivate::Gesture;
    const auto doc = d->document;
    if (d->gesture == Gesture::Select) {
        if ((scenePosition - d->scenePressPosition).manhattanLength() < QGuiApplication::styleHints()->startDragDistance()) {
            return;
        }
        // Wait for a drag before using selection bounds: a click on an overlapping
        // object still picks the topmost hit, while a drag moves the existing group.
        const auto hit = d->pressHit;
        // The selection takes the drag only when it can move; a group frozen by a lock lets a
        // drag on one of its free members move that member alone (D30/D32).
        const bool startsOnSelection = d->pressInsideSelection || (doc->d->selectedIds.contains(hit) && doc->d->canMove(doc->d->selectedIds));
        if (!startsOnSelection && !hit) {
            d->gesture = Gesture::Band;
        } else {
            if (!startsOnSelection) {
                doc->selectLayer(hit);
            } else if (!doc->transformActive() && !doc->hasMultipleSelection()) {
                doc->selectLayer(doc->selectedLayerId());
            }
            if (!doc || doc != d->document) {
                return;
            }
        }
        if (d->gesture == Gesture::Select) {
            d->gesture = doc->transformActive() ? Gesture::Transform : Gesture::Move;
        }
    }

    switch (d->gesture) {
    case Gesture::Band: {
        const auto band = QRectF(d->localPressPosition, position).normalized();
        if (!d->rubberBandActive || d->rubberBand != band) {
            d->rubberBand = band;
            d->rubberBandActive = true;
            Q_EMIT rubberBandChanged();
        }
        break;
    }
    case Gesture::TransientMove:
    case Gesture::Move:
    case Gesture::Transform: {
        const auto documentPosition = documentInputTransform().map(position);
        const auto delta = documentPosition - d->lastDocumentMovePos;
        if (delta.isNull()) {
            break;
        }
        d->lastDocumentMovePos = documentPosition;
        if (d->gesture == Gesture::Transform) {
            if (doc->transformActive()) {
                QMatrix4x4 matrix;
                matrix.translate(delta.x(), delta.y());
                doc->applySelectionTransform(matrix);
            }
        } else {
            if (d->moveStarted && !doc->d->moveActive) {
                // Undo, or a command that settled it, ended this drag's move from outside; the
                // rest of the drag must not start another one.
                d->clearPointerGesture();
                break;
            }
            if (d->gesture == Gesture::TransientMove) {
                const auto target = d->pressHit;
                const bool wasTransforming = doc->transformActive();
                if (wasTransforming) {
                    doc->commitSelectionTransform();
                }
                if (doc && doc == d->document && d->gesture == Gesture::TransientMove) {
                    if (wasTransforming) {
                        d->lastDocumentMovePos = documentInputTransform().map(position);
                    }
                    doc->d->previewMove(delta, target);
                }
            } else {
                doc->d->previewMove(delta);
            }
            if (doc && doc == d->document && doc->d->moveActive) {
                d->moveStarted = true;
            }
        }
        break;
    }
    case Gesture::Create: {
        if (!doc->d->creationInProgress || position == d->lastPointerPos) {
            break;
        }
        d->lastPointerPos = position;
        using ContinueOption = AnnotationDocument::ContinueOption;
        AnnotationDocument::ContinueOptions options;
        if (modifiers.testFlag(Qt::ShiftModifier)) {
            options |= ContinueOption::Snap;
        }
        if (modifiers.testFlag(Qt::ControlModifier)) {
            options |= ContinueOption::CenterResize;
        }
        doc->continueItem(documentInputTransform().map(position), options);
        break;
    }
    case Gesture::None:
    case Gesture::Select:
    case Gesture::TextEdit:
        break;
    }
}

void AnnotationViewport::mouseMoveEvent(QMouseEvent *event)
{
    if (!d->handleGestureButton(event->buttons())) {
        QQuickItem::mouseMoveEvent(event);
        return;
    }

    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    advancePointerGesture(position, event->scenePosition(), event->modifiers());
    event->accept();
}

void AnnotationViewport::mouseReleaseEvent(QMouseEvent *event)
{
    using Gesture = AnnotationViewportPrivate::Gesture;
    if (!d->handleGestureButton(event->button())) {
        QQuickItem::mouseReleaseEvent(event);
        return;
    }

    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    advancePointerGesture(position, event->scenePosition(), event->modifiers());
    if (d->gesture == Gesture::Band) {
        d->document->selectItems(documentInputTransform().mapRect(d->rubberBand));
    } else if (d->gesture == Gesture::Select) {
        const auto doc = d->document;
        if (d->shiftClick) {
            if (d->pressHit) {
                doc->toggleLayerSelection(d->pressHit);
            }
        } else if (!doc->transformActive() || (d->pressHit ? !doc->d->selectedIds.contains(d->pressHit) : !d->pressInsideSelection)) {
            if (d->pressHit) {
                doc->selectLayer(d->pressHit);
            } else {
                doc->deselectItem();
            }
        }
    }
    finishPointerGesture();
    event->accept();
}

void AnnotationViewport::mouseUngrabEvent()
{
    finishPointerGesture();
    QQuickItem::mouseUngrabEvent();
}

void AnnotationViewport::wheelEvent(QWheelEvent *event)
{
    // Qt's xcb backend transposes Alt+wheel into a horizontal delta, so accept either axis, vertical first.
    const QPoint angleDelta = event->angleDelta();
    const int delta = angleDelta.y() != 0 ? angleDelta.y() : angleDelta.x();
    if (d->shouldIgnoreInput() || d->isPressed || !event->modifiers().testFlag(Qt::AltModifier) || delta == 0) {
        QQuickItem::wheelEvent(event);
        return;
    }

    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    const auto hits = d->document->itemsAt(documentInputTransform().mapRect(forgivingHitRect(position)));
    if (hits.size() < 2) {
        d->resetOverlapCycle();
        QQuickItem::wheelEvent(event);
        return;
    }

    const auto selected = d->document->selectedLayerId();
    const bool continuing = hits == d->overlapCycleStack && selected == d->overlapCycleSelection && d->overlapCycleGeneration == d->contentGeneration;
    if (!continuing) {
        d->overlapCycleStack = hits;
        d->overlapCycleIndex = hits.indexOf(selected);
    }

    const int step = delta < 0 ? 1 : -1;
    if (d->overlapCycleIndex < 0) {
        d->overlapCycleIndex = step > 0 ? 0 : hits.size() - 1;
    } else {
        d->overlapCycleIndex = (d->overlapCycleIndex + step + hits.size()) % hits.size();
    }

    d->document->selectLayer(hits[d->overlapCycleIndex]);
    d->overlapCycleSelection = hits[d->overlapCycleIndex];
    d->overlapCycleGeneration = d->contentGeneration;
    d->setOverlapCycleFeedback(d->overlapCycleIndex + 1, hits.size());
    event->accept();
}

void AnnotationViewport::keyPressEvent(QKeyEvent *event)
{
    // For some reason, events are already accepted when they arrive.
    QQuickItem::keyPressEvent(event);
    if (d->shouldIgnoreInput()) {
        d->acceptKeyReleaseEvents = false;
        return;
    }

    const auto wrapper = d->document->selectedItemWrapper();
    const auto toolType = d->document->tool()->type();
    if (event->matches(QKeySequence::Cancel)
        && (d->gesture == AnnotationViewportPrivate::Gesture::Move || d->gesture == AnnotationViewportPrivate::Gesture::TransientMove)) {
        // Esc during an ordinary drag puts the objects back, as it does during a transform.
        d->document->d->cancelMove();
        d->clearPointerGesture();
        event->accept();
    } else if (wrapper->hasSelection()) {
        if (event->matches(QKeySequence::Cancel)) {
            if (d->document->transformActive()) {
                finishPointerGesture();
                d->document->cancelSelectionTransform();
            } else {
                d->document->deselectItem();
                if (!d->document->isCurrentItemValid()) {
                    d->document->d->popCurrentItem();
                }
            }
            event->accept();
        } else if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && d->document->transformActive()) {
            finishPointerGesture();
            d->document->commitSelectionTransform();
            event->accept();
        } else if (event->matches(QKeySequence::Delete) && toolType == AnnotationTool::SelectTool) {
            // Text is only edited with the Text tool, so under Select, Delete removes the
            // selected objects, text included (spectacular#18).
            d->document->deleteSelectedItem();
            event->accept();
        }
    }
    d->acceptKeyReleaseEvents = event->isAccepted();
}

void AnnotationViewport::keyReleaseEvent(QKeyEvent *event)
{
    // For some reason, events are already accepted when they arrive.
    if (d->shouldIgnoreInput()) {
        QQuickItem::keyReleaseEvent(event);
    } else {
        event->setAccepted(d->acceptKeyReleaseEvents);
    }
    d->acceptKeyReleaseEvents = false;
}

QColor AnnotationViewport::voidTone() const
{
    return d->voidTone;
}

QColor AnnotationViewport::deriveVoidTone(const QImage &image)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return QColor(48, 48, 48);
    }

    quint64 luminanceSum = 0;
    qsizetype sampleCount = 0;
    auto sample = [&](int x, int y) {
        const auto color = image.pixelColor(x, y);
        luminanceSum += qGray(color.rgb());
        ++sampleCount;
    };
    for (int x = 0; x < image.width(); ++x) {
        sample(x, 0);
        if (image.height() > 1) {
            sample(x, image.height() - 1);
        }
    }
    for (int y = 1; y + 1 < image.height(); ++y) {
        sample(0, y);
        if (image.width() > 1) {
            sample(image.width() - 1, y);
        }
    }

    constexpr int toneOffset = 24;
    const int luminance = qRound(static_cast<qreal>(luminanceSum) / sampleCount);
    const int tone = luminance >= toneOffset ? luminance - toneOffset : qMin(255, luminance + toneOffset);
    return QColor(tone, tone, tone);
}

QSGNode *AnnotationViewport::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    if (!d->document || width() <= 0 || height() <= 0) {
        delete oldNode;
        return nullptr;
    }

    const auto window = this->window();
    auto node = static_cast<AnnotationViewportNode *>(oldNode);
    if (!node) {
        node = new AnnotationViewportNode(window->createRectangleNode(), //
                                          window->createImageNode());
        node->annotationsNode()->setFiltering(QSGTexture::Linear);
        // Setting the mipmap filter type also enables mipmaps.
        // Super useful for scaling down smoothly.
        node->annotationsNode()->setMipmapFiltering(QSGTexture::Linear);
    }

    const auto imageDpr = d->document->imageDpr();
    const auto windowDpr = window->effectiveDevicePixelRatio();
    const auto imageScale = windowDpr / imageDpr;
    const auto canvasRect = d->document->canvasRect();
    const auto canvasView = canvasRect.intersected(d->viewportRect.translated(canvasRect.topLeft()));
    const auto logicalImageView = canvasView.translated(-canvasRect.topLeft());
    auto windowImageSize = (logicalImageView.size() * windowDpr).toSize();
    const auto imageView = QRectF(logicalImageView.topLeft() * imageDpr, windowImageSize.toSizeF() / imageScale).toRect();
    windowImageSize = {imageView.size() * imageScale};

    auto getImage = [&](const QImage &source) -> QImage {
        const auto sourceBounds = source.rect();
        auto image = imageView == sourceBounds ? source : source.copy(imageView);
        if (image.isNull() || qFuzzyCompare(imageScale, 1)) {
            return image;
        }
        return image.scaled(windowImageSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    };

    auto annotationsNode = node->annotationsNode();
    if (!annotationsNode->texture() || d->repaintAnnotations) {
        annotationsNode->setTexture(window->createTextureFromImage(getImage(d->document->annotationsImage())));
        d->repaintAnnotations = false;
    }

    auto setupImageNode = [&](QSGImageNode *node) {
        auto size = node->texture()->textureSize().toSizeF() / windowDpr;
        if (!size.isEmpty()) {
            QPointF pos(std::round((width() - size.width()) / 2 * windowDpr) / windowDpr, //
                        std::round((height() - size.height()) / 2 * windowDpr) / windowDpr);
            node->setRect({pos, size});
        } else {
            node->setRect({});
        }
    };

    setupImageNode(annotationsNode);

    // The canvas background is one colour (AnnotationDocumentPrivate::prepareCanvas fills it).
    // Drawn as a texture it was blended under the annotations every frame, and uploaded and
    // mipmapped on every change; a rectangle where the annotations texture lies costs neither.
    // A rectangle matches that texture only where both cover whole device pixels: the copy leaves
    // any part of the view past the canvas transparent, and at a fractional zoom or offset an
    // antialiased rectangle edge (the software renderer) differs from the image's. Those views
    // keep the texture.
    const auto background = d->document->canvasBackgroundImage();
    d->annotationsRect = annotationsNode->rect();
    d->backgroundAligned = d->coversWholePixels(d->annotationsRect);
    QRectF backgroundRect;
    if (!background.isNull() && !imageView.isEmpty() && (!background.rect().contains(imageView) || !d->backgroundAligned)) {
        auto backgroundImageNode = node->backgroundImageNode();
        if (!backgroundImageNode) {
            backgroundImageNode = window->createImageNode();
            backgroundImageNode->setOwnsTexture(true);
            backgroundImageNode->setFiltering(QSGTexture::Linear);
            backgroundImageNode->setMipmapFiltering(QSGTexture::Linear);
            backgroundImageNode->setTexture(window->createTextureFromImage(getImage(background)));
            setupImageNode(backgroundImageNode);
            node->attachBackgroundImage(backgroundImageNode);
        } else {
            if (d->repaintBaseImage) {
                backgroundImageNode->setTexture(window->createTextureFromImage(getImage(background)));
            }
            setupImageNode(backgroundImageNode);
        }
    } else {
        node->dropBackgroundImage();
        if (!background.isNull()) {
            backgroundRect = d->annotationsRect;
        }
    }
    d->repaintBaseImage = false;
    auto backgroundNode = node->backgroundNode();
    if (backgroundNode->rect() != backgroundRect) {
        backgroundNode->setRect(backgroundRect);
    }
    // The canvas was filled through QColor::rgba(), which clamps extended RGB to 8 bits.
    if (const auto color = QColor::fromRgba(d->document->canvasBackground().rgba()); backgroundNode->color() != color) {
        backgroundNode->setColor(color);
    }

    return node;
}

void AnnotationViewport::itemChange(ItemChange change, const ItemChangeData &value)
{
    if ((change == ItemEnabledHasChanged && !value.boolValue) || (change == ItemSceneChange && !value.window)) {
        finishPointerGesture();
        d->clearHover();
    }
    if (change == ItemEnabledHasChanged || change == ItemSceneChange) {
        d->setCursorForToolType();
    }
    if (change == ItemDevicePixelRatioHasChanged) {
        d->repaintBaseImage = true;
        d->repaintAnnotations = true;
        update();
    }
    if (change == ItemScaleHasChanged || change == ItemTransformHasChanged || change == ItemRotationHasChanged) {
        d->checkBackgroundAlignment();
    }
    QQuickItem::itemChange(change, value);
}

void AnnotationViewport::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    d->checkBackgroundAlignment();
}

bool AnnotationViewportPrivate::shouldIgnoreInput() const
{
    return !q->window() || !q->isEnabled() || !document || document->tool()->isNoTool();
}

bool AnnotationViewportPrivate::coversWholePixels(const QRectF &rect) const
{
    if (!q->window()) {
        return true;
    }
    bool ok = false;
    const auto toScene = q->itemTransform(nullptr, &ok);
    if (!ok || toScene.type() > QTransform::TxScale) {
        return false;
    }
    const auto dpr = q->window()->effectiveDevicePixelRatio();
    const auto device = toScene.mapRect(rect);
    const auto whole = [dpr](qreal value) {
        return qAbs(value * dpr - std::round(value * dpr)) < 1e-3;
    };
    return whole(device.left()) && whole(device.top()) && whole(device.right()) && whole(device.bottom());
}

void AnnotationViewportPrivate::checkBackgroundAlignment()
{
    if (!annotationsRect.isEmpty() && coversWholePixels(annotationsRect) != backgroundAligned) {
        q->update();
    }
}

void AnnotationViewportPrivate::setCursorForToolType()
{
    if (document && !shouldIgnoreInput()) {
        if (document->tool()->type() == AnnotationTool::SelectTool) {
            q->setCursor(Qt::ArrowCursor);
        } else {
            q->setCursor(Qt::CrossCursor);
        }
    } else {
        q->unsetCursor();
    }
}

#include <moc_annotationviewport.cpp>
