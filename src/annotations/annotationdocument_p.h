/* SPDX-FileCopyrightText: 2025 Noah Davis <noahadvs@gmail.com>
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include "annotationdocument.h"
#include "history.h"
#include <QHash>

class SelectedItemWrapperPrivate
{
    friend class SelectedItemWrapper;
    friend class AnnotationDocument;
    friend class AnnotationDocumentPrivate;
    friend class AnnotationViewport;

public:
    SelectedItemWrapper *const q;
    AnnotationDocument *const document;
    AnnotationTool::Options options;
    HistoryItem::const_weak_ptr selectedItem;
    QMatrix4x4 transform;
    // reset() clears the wrapper without notifying, leaving the notification to whoever puts
    // the next selection in place. That caller is setSelectedItem(), which must not skip it
    // just because the item pointer is unchanged: deselecting reaches it with both the old
    // and the new item null, and the wrapper's properties still went from set to empty.
    bool pendingNotification = false;

    SelectedItemWrapperPrivate(SelectedItemWrapper *q, AnnotationDocument *document)
        : q(q)
        , document(document)
    {
    }

    void setSelectedItem(const HistoryItem::const_shared_ptr &item);
    // Resets the selected item, temp item and options.
    bool reset();
};

class AnnotationDocumentPrivate
{
    friend class AnnotationDocument;
    friend class SelectedItemWrapper;
    friend class SelectedItemWrapperPrivate;
    friend class AnnotationViewport;
    friend class LayerModel;

public:
    AnnotationDocument *const q = nullptr;
    AnnotationTool *const tool = nullptr;
    SelectedItemWrapper *const selectedItemWrapper = nullptr;
    LayerModel *const layerModel = nullptr;

    // The rectangle that contains the document area.
    QRectF canvasRect;
    // The device pixel ratio for the document's coordinate system.
    qreal imageDpr = 1;
    QColor canvasBackground = Qt::transparent;
    // An image size based on the canvas size and device pixel ratio.
    QSize imageSize{0, 0};
    // base image transform
    QMatrix4x4 transform;
    QMatrix4x4 invertedTransform;
    // transform for rendering annotations
    QMatrix4x4 renderTransform;
    // transform for processing annotation input
    QMatrix4x4 inputTransform;
    // A canvas-sized image filled with the canvas background colour.
    QImage backgroundImage;
    // An image containing just the annotations.
    // It is separate so that we don't need to keep repainting the image underneath.
    QImage annotationsImage;
    // The last types of things to repaint. Used to determine when to emit repaintNeeded.
    AnnotationDocument::RepaintTypes lastRepaintTypes = AnnotationDocument::RepaintType::NoTypes;
    // Where a repaint is needed. Used to determine when to repaint or emit repaintNeeded.
    // Set using untransformed document coordinates
    QRegion repaintRegion;

    // A temporary version of the item we want to edit so we can modify at will. This will be used
    // instead of the original item when rendering, but the original item will remain in history
    // until the changes are committed.
    HistoryItem::shared_ptr tempItem;
    QList<LayerId> selectedIds;
    LayerId primaryId = 0;
    QHash<LayerId, HistoryItem::shared_ptr> groupTempItems;
    bool transformActive = false;
    bool autoJoinEnabled = false;
    bool creationInProgress = false;
    int reportedLayerCount = 0;
    LayerId autoJoinTargetId = 0;
    void insertBaseLayer(const QImage &image, const QRectF &rect);
    History history;

    AnnotationDocumentPrivate(AnnotationDocument *q)
        : q(q)
        , tool(new AnnotationTool(q))
        , selectedItemWrapper(new SelectedItemWrapper(q))
        , layerModel(new LayerModel(q))
    {
    }

    // Set the canvas rect, device pixel ratio and image size, then reset the images.
    void setCanvas(const QRectF &rect, qreal dpr, const std::optional<QMatrix4x4> &newTransform = std::nullopt);
    CanvasState canvasState() const;
    std::optional<CanvasState> grownCanvasForItem(const HistoryItem &item) const;
    bool canAllocateCanvas(const CanvasState &state) const;

    // Set the transform that should apply to the base and annotation images.
    // The canvasRect's position should not be included in the transform as a translation even
    // though it will often be applied to this transform as a translation when processing input
    // and rendering. The reason why is that crops are a separate kind of operation. We may also
    // want to support expanding the canvas to be larger than the base image in the future. This
    // would require using the a translation to move the base image around in the canvas area.
    void setTransform(const QMatrix4x4 &newTransform);

    HistoryItem::shared_ptr popCurrentItem();
    // Settle a layer left pending by an unfinished gesture, which History requires before it
    // will accept any other transaction. An item the user never gave content (an empty text
    // box, a zero-size rectangle) is scaffolding and is discarded; a valid one is a real
    // gesture, so it is left alone and the caller's action is refused rather than committing
    // the gesture early or throwing it away. Returns whether the pending slot is free.
    bool discardPendingScaffolding();
    // Record the pending layer as its own transaction. Only for closing out a gesture that
    // was abandoned without a release, such as when the next gesture starts on top of it.
    bool finishPendingLayer();
    // Every lock change goes through here so the observers that depend on locks, including
    // merge availability, are told in one place.
    void notifyLayerLocksChanged();

    // The first item with a mouse path intersecting the specified rectangle.
    // The rectangle is meant to be used as a way to make selecting an item more forgiving
    // by adding margins around the center of where the actual target point is.
    HistoryItem::const_shared_ptr itemAt(const QRectF &rect) const;
    HistoryItem::const_shared_ptr renderedLayer(const HistoryItem::const_shared_ptr &layer) const;
    SelectionState selectionState() const;
    void setSelection(const SelectionState &selection, bool updateHistory = true, bool force = false);
    void restoreHistorySelection();

    // Paint the section of the image intersecting the viewport.
    void paintImageView(QPainter *painter, const QImage &image, const QRectF &viewport = {}) const;

    // Paint the annotations intersecting the region.
    // The region is expected to be in image coordinates.
    // If the span is not set, all annotations intersecting the region will be painted.
    void paintAnnotations(QPainter *painter, const QRegion &imageRegion, qsizetype endLayer = -1, qsizetype startLayer = 0) const;

    // Composite the base image and layers below the given exclusive index.
    QImage rangeImage(qsizetype endLayer) const;

    bool addItem(const HistoryItem::shared_ptr &item, const std::optional<CanvasState> &canvas = std::nullopt);
    bool reorderLayer(LayerId id, qsizetype index);

    // Repaint if rect size is more than 0x0 and intersects with the canvas.
    // Takes a rectangle with document coordinates.
    // Defaults to Annotations because those are the most common.
    void setRepaintRegion(const QRectF &rect, AnnotationDocument::RepaintTypes types = AnnotationDocument::RepaintType::Annotations);
    // Unconditionally repaint. Defaults to All because that is most common for this function.
    void setRepaintRegion(AnnotationDocument::RepaintTypes types = AnnotationDocument::RepaintType::All);
};
