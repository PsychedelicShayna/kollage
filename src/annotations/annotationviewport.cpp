/*
 *  SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 *  SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "annotationviewport.h"
#include "annotationdocument_p.h"
#include "utils.h"

#include <QCursor>
#include <QPainter>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QScreen>

static QList<AnnotationViewport *> s_viewportInstances{};
static bool s_synchronizingAnyPressed = false;
static bool s_isAnyPressed = false;

class AnnotationViewportPrivate
{
public:
    AnnotationViewport *const q = nullptr;
    QPointer<AnnotationDocument> document;
    QRectF viewportRect;
    QPointF localHoverPosition;
    QPointF localPressPosition;
    QPointF lastDocumentPressPos;
    QPointF lastDocumentMovePos;
    bool isHovered = false;
    bool isPressed = false;
    bool allowDraggingSelection = false;
    bool transientSelecting = false;
    bool acceptKeyReleaseEvents = false;
    QPainterPath hoveredMousePath;
    bool repaintBaseImage = true;
    bool repaintAnnotations = true;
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
    void cancelPointerGesture();
    void setAnyPressed();
    void setHoveredMousePath(const QPainterPath &path);
    void setCursorForToolType();
    void resetOverlapCycle();
    void setOverlapCycleFeedback(int current, int total);
};

QPointF AnnotationViewportPrivate::inputOffset() const
{
    return viewportRect.topLeft();
}

class AnnotationViewportNode : public QSGNode
{
    QSGImageNode *m_baseImageNode;
    QSGImageNode *m_annotationsNode;

public:
    AnnotationViewportNode(QSGImageNode *baseImageNode, QSGImageNode *annotationsNode)
        : QSGNode()
        , m_baseImageNode(baseImageNode)
        , m_annotationsNode(annotationsNode)
    {
        baseImageNode->setOwnsTexture(true);
        appendChildNode(baseImageNode);
        annotationsNode->setOwnsTexture(true);
        appendChildNode(annotationsNode);
    }
    QSGImageNode *baseImageNode() const
    {
        return m_baseImageNode;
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
    d->setPressed(false);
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

    d->cancelPointerGesture();
    if (d->document) {
        disconnect(d->document, nullptr, this, nullptr);
    }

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
        connect(doc->tool(), &AnnotationTool::typeChanged, this, [this] {
            d->setCursorForToolType();
            if (d->document->tool()->isNoTool()) {
                d->cancelPointerGesture();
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

void setHovered(bool hovered);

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

void AnnotationViewportPrivate::cancelPointerGesture()
{
    setPressed(false);
    transientSelecting = false;
    allowDraggingSelection = false;
    if (rubberBandActive) {
        rubberBand = {};
        rubberBandActive = false;
        Q_EMIT q->rubberBandChanged();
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

void AnnotationViewportPrivate::setHoveredMousePath(const QPainterPath &path)
{
    if (path == hoveredMousePath) {
        return;
    }
    hoveredMousePath = path;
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

void AnnotationViewport::hoverEnterEvent(QHoverEvent *event)
{
    if (d->shouldIgnoreInput()) {
        QQuickItem::hoverEnterEvent(event);
        return;
    }
    auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    d->setHoverPosition(position);
    d->setHovered(true);
}

void AnnotationViewport::hoverMoveEvent(QHoverEvent *event)
{
    if (d->shouldIgnoreInput()) {
        QQuickItem::hoverMoveEvent(event);
        return;
    }
    auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    d->setHoverPosition(position);

    if (d->document->tool()->type() == AnnotationTool::SelectTool) {
        auto margin = 4;
        QRectF forgivingRect{position, QSizeF{0, 0}};
        forgivingRect.adjust(-margin, -margin, margin, margin);
        auto transform = d->document->d->inputTransform;
        auto [dx, dy] = d->inputOffset();
        transform.translate(dx, dy);
        if (auto item = d->document->d->itemAt(transform.mapRect(forgivingRect))) {
            auto &interactive = std::get<Traits::Interactive::Opt>(item->traits());
            d->setHoveredMousePath(interactive->path);
        } else {
            d->setHoveredMousePath({});
        }
    } else {
        d->setHoveredMousePath({});
    }
}

void AnnotationViewport::hoverLeaveEvent(QHoverEvent *event)
{
    if (d->shouldIgnoreInput()) {
        QQuickItem::hoverLeaveEvent(event);
        return;
    }
    d->setHovered(false);
}

void AnnotationViewport::mousePressEvent(QMouseEvent *event)
{
    if (d->shouldIgnoreInput() || event->buttons() & ~acceptedMouseButtons() || event->buttons() == Qt::NoButton) {
        QQuickItem::mousePressEvent(event);
        return;
    }

    auto toolType = d->document->tool()->type();
    auto wrapper = d->document->selectedItemWrapper();
    auto pressPos = Utils::dprRound(event->position(), window()->devicePixelRatio());
    auto transform = d->document->d->inputTransform;
    auto [dx, dy] = d->inputOffset();
    transform.translate(dx, dy);
    d->lastDocumentPressPos = transform.map(pressPos);
    d->lastDocumentMovePos = d->lastDocumentPressPos;

    const bool transientPress = event->button() == Qt::RightButton && event->modifiers().testFlag(Qt::ShiftModifier);
    if (event->button() == Qt::RightButton && !transientPress) {
        QQuickItem::mousePressEvent(event);
        return;
    }
    bool hitSelection = false;
    if (transientPress || toolType == AnnotationTool::SelectTool) {
        if (transientPress) {
            if (d->document->d->history.pendingItem()) {
                d->document->d->popCurrentItem();
            } else {
                wrapper->commitChanges();
            }
            d->document->deselectItem();
            d->transientSelecting = true;
            if (d->rubberBandActive) {
                d->rubberBand = {};
                d->rubberBandActive = false;
                Q_EMIT rubberBandChanged();
            }
        }
        auto margin = 4;
        QRectF forgivingRect{pressPos, QSizeF{0, 0}};
        forgivingRect.adjust(-margin, -margin, margin, margin);
        const auto hits = d->document->itemsAt(transform.mapRect(forgivingRect));
        const auto hit = hits.value(0);
        hitSelection = hit != 0;
        if (!transientPress && event->modifiers().testFlag(Qt::ShiftModifier)) {
            d->document->toggleItemSelection(transform.mapRect(forgivingRect));
        } else if (hit && d->document->d->selectedIds.contains(hit)) {
            auto selection = d->document->d->selectionState();
            selection.primary = hit;
            d->document->d->setSelection(selection);
        } else if (hit) {
            d->document->selectLayer(hit);
        } else if (!transientPress) {
            d->rubberBand = QRectF(pressPos, pressPos);
            d->rubberBandActive = true;
            Q_EMIT rubberBandChanged();
        } else {
            d->document->deselectItem();
        }
    } else {
        wrapper->commitChanges();
        d->document->beginItem(d->lastDocumentPressPos);
    }

    d->allowDraggingSelection = (d->transientSelecting || d->document->transformActive()) && wrapper->hasSelection()
        && (hitSelection || (d->transientSelecting && d->document->d->selectedIds.contains(d->document->selectedLayerId())));

    d->setHoveredMousePath({});
    d->setPressPosition(pressPos);
    d->setPressed(true);
    event->accept();
}

void AnnotationViewport::mouseMoveEvent(QMouseEvent *event)
{
    if (d->shouldIgnoreInput() || event->buttons() & ~acceptedMouseButtons() || event->buttons() == Qt::NoButton) {
        QQuickItem::mouseMoveEvent(event);
        return;
    }

    auto tool = d->document->tool();
    auto mousePos = Utils::dprRound(event->position(), window()->devicePixelRatio());
    auto transform = d->document->d->inputTransform;
    auto [dx, dy] = d->inputOffset();
    transform.translate(dx, dy);
    auto wrapper = d->document->selectedItemWrapper();
    if (d->rubberBandActive) {
        d->rubberBand = QRectF(d->localPressPosition, mousePos).normalized();
        Q_EMIT rubberBandChanged();
    } else if ((d->transientSelecting || d->document->transformActive()) && wrapper->hasSelection() && d->allowDraggingSelection) {
        const auto documentMousePos = transform.map(mousePos);
        const auto delta = documentMousePos - d->lastDocumentMovePos;
        QMatrix4x4 matrix;
        matrix.translate(delta.x(), delta.y());
        d->document->applySelectionTransform(matrix);
        d->lastDocumentMovePos = documentMousePos;
    } else if (tool->isCreationTool()) {
        using ContinueOptions = AnnotationDocument::ContinueOptions;
        using ContinueOption = AnnotationDocument::ContinueOption;
        ContinueOptions options;
        if (event->modifiers() & Qt::ShiftModifier) {
            options |= ContinueOption::Snap;
        }
        if (event->modifiers() & Qt::ControlModifier) {
            options |= ContinueOption::CenterResize;
        }
        d->document->continueItem(transform.map(mousePos), options);
    }

    d->setHoveredMousePath({});
    event->accept();
}

void AnnotationViewport::mouseReleaseEvent(QMouseEvent *event)
{
    if (d->shouldIgnoreInput() || event->button() & ~acceptedMouseButtons()) {
        d->cancelPointerGesture();
        QQuickItem::mouseReleaseEvent(event);
        return;
    }

    if (event->button() == Qt::RightButton && d->transientSelecting) {
        if (d->document->selectedItemWrapper()->hasSelection()) {
            d->document->commitSelectionTransform();
        }
        d->transientSelecting = false;
        d->allowDraggingSelection = false;
        d->setPressed(false);
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton && d->rubberBandActive) {
        auto transform = d->document->d->inputTransform;
        auto [dx, dy] = d->inputOffset();
        transform.translate(dx, dy);
        const auto band = d->rubberBand;
        d->rubberBand = {};
        d->rubberBandActive = false;
        Q_EMIT rubberBandChanged();
        d->document->selectItems(transform.mapRect(band));
        d->allowDraggingSelection = false;
        d->setPressed(false);
        event->accept();
        return;
    }

    d->document->finishItem();

    auto toolType = d->document->tool()->type();
    auto wrapper = d->document->selectedItemWrapper();
    auto selectedOptions = wrapper->options();
    if (!selectedOptions.testFlag(AnnotationTool::TextOption) //
        && !d->document->isCurrentItemValid()) {
        d->document->d->popCurrentItem();
    } else if (toolType == AnnotationTool::SelectTool && wrapper->hasSelection()) {
        // Selection and transform remain active until clicking another layer or pressing Enter/Escape.
    } else if (!selectedOptions.testFlag(AnnotationTool::TextOption)) {
        d->document->deselectItem();
    }

    d->setPressed(false);
    event->accept();
}

void AnnotationViewport::wheelEvent(QWheelEvent *event)
{
    if (d->shouldIgnoreInput() || !event->modifiers().testFlag(Qt::AltModifier) || event->angleDelta().y() == 0) {
        QQuickItem::wheelEvent(event);
        return;
    }

    const auto position = Utils::dprRound(event->position(), window()->devicePixelRatio());
    auto transform = d->document->d->inputTransform;
    auto [dx, dy] = d->inputOffset();
    transform.translate(dx, dy);
    QRectF forgivingRect{position, QSizeF{0, 0}};
    forgivingRect.adjust(-4, -4, 4, 4);
    const auto hits = d->document->itemsAt(transform.mapRect(forgivingRect));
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

    const int step = event->angleDelta().y() < 0 ? 1 : -1;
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
    const auto selectedOptions = wrapper->options();
    const auto toolType = d->document->tool()->type();
    if (wrapper->hasSelection()) {
        if (event->matches(QKeySequence::Cancel)) {
            if (d->document->transformActive()) {
                d->document->cancelSelectionTransform();
            } else {
                d->document->deselectItem();
                if (!d->document->isCurrentItemValid()) {
                    d->document->d->popCurrentItem();
                }
            }
            event->accept();
        } else if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && d->document->transformActive()) {
            d->document->commitSelectionTransform();
            event->accept();
        } else if (event->matches(QKeySequence::Delete) //
                   && toolType == AnnotationTool::SelectTool //
                   && (!selectedOptions.testFlag(AnnotationTool::TextOption) || wrapper->text().isEmpty())) {
            // Only use delete shortcut when not using the text tool.
            // We don't want users trying to delete text to accidentally delete the item.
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
        node = new AnnotationViewportNode(window->createImageNode(), //
                                          window->createImageNode());
        node->baseImageNode()->setFiltering(QSGTexture::Linear);
        node->annotationsNode()->setFiltering(QSGTexture::Linear);
        // Setting the mipmap filter type also enables mipmaps.
        // Super useful for scaling down smoothly.
        node->baseImageNode()->setMipmapFiltering(QSGTexture::Linear);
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

    auto baseImageNode = node->baseImageNode();
    if (!baseImageNode->texture() || d->repaintBaseImage) {
        baseImageNode->setTexture(window->createTextureFromImage(getImage(d->document->canvasBackgroundImage())));
        d->repaintBaseImage = false;
    }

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

    setupImageNode(baseImageNode);
    setupImageNode(annotationsNode);

    return node;
}

void AnnotationViewport::itemChange(ItemChange change, const ItemChangeData &value)
{
    if (change == ItemEnabledHasChanged && !value.boolValue) {
        d->cancelPointerGesture();
    }
    if (change == ItemDevicePixelRatioHasChanged) {
        d->repaintBaseImage = true;
        d->repaintAnnotations = true;
        update();
    }
    QQuickItem::itemChange(change, value);
}

bool AnnotationViewportPrivate::shouldIgnoreInput() const
{
    return !q->isEnabled() || !document || document->tool()->isNoTool();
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
