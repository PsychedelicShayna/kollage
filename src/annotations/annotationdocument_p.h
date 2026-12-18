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
    // Resets the selected item, temp item and options. A caller about to repaint the whole
    // canvas passes repaint = false so the reset is not announced as an edit of its own.
    bool reset(bool repaint = true);
    // Whether the wrapped layer's geometry and style may change (D32 property and layer lock).
    bool canEditProperties() const;
    // Whether the wrapped layer's text may change (D32 content and layer lock).
    bool canEditContent() const;
    void notifyAllProperties();
    // Apply an already origin-resolved transform to the preview; matrix is what it adds to the
    // wrapper's accumulated transform.
    void applyPreview(const QTransform &applied, const QMatrix4x4 &matrix);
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
    // The transform history falls back to when no recorded transform remains (after a clear).
    QMatrix4x4 historyBaseTransform;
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
    // Set when applyCanvas() emitted repaintNeeded for the edit in progress, so that the edit is
    // not announced a second time by repaintAfterEdit().
    bool canvasAnnounced = false;

    // A temporary version of the item we want to edit so we can modify at will. This will be used
    // instead of the original item when rendering, but the original item will remain in history
    // until the changes are committed.
    HistoryItem::shared_ptr tempItem;
    QList<LayerId> selectedIds;
    LayerId primaryId = 0;
    bool explicitSelection = false;
    // Previews of an explicit transform session on several layers, or of an ordinary move.
    QHash<LayerId, HistoryItem::shared_ptr> groupTempItems;
    bool transformActive = false;
    bool moveActive = false;
    // A placement is a transform session on a pending inserted image (D31).
    bool placementActive = false;
    SelectionState placementSelectionBefore;
    bool autoJoinEnabled = false;
    bool strokesAsLayers = false;
    int reportedLayerCount = 0;
    // The layer the screenshot or opened image arrived in, whatever its stack position.
    LayerId baseId = 0;
    // Changes whenever anything an effect could sample underneath it changes. Geometry-only edits
    // of the gesture in progress keep it, so a blur being dragged out reuses its blurred backdrop.
    quint64 backdropRevision = 1;
    bool holdBackdropRevision = false;

    // Where a press-time decision sends the finished item (D26/D29).
    struct PaintPlan {
        enum Kind {
            Layer, // the item stays its own layer
            Into, // burned into targetId
            NewPaintLayer, // becomes a new "Paint N" raster layer
        } kind = Layer;
        LayerId targetId = 0;
    };
    // The gesture in progress: begun by beginItem() and owned until finishItem() or abort.
    bool creationInProgress = false;
    AnnotationTool::Tool creationTool = AnnotationTool::NoTool;
    QPointF creationStart;
    PaintPlan creationPlan;
    // A text object waiting to be joined once its editing ends (D29).
    LayerId deferredJoinId = 0;
    PaintPlan deferredJoinPlan;
    // The eraser stroke being drawn (D26). It never enters the layer stack: it previews as a hole
    // in creationPlan's target only, and on release its pixels are cleared from that target.
    HistoryItem::shared_ptr eraserStroke;
    History history;

    void insertBaseLayer(const QImage &image, const QRectF &rect);

    AnnotationDocumentPrivate(AnnotationDocument *q)
        : q(q)
        , tool(new AnnotationTool(q))
        , selectedItemWrapper(new SelectedItemWrapper(q))
        , layerModel(new LayerModel(q))
    {
    }

    // Both canvas images for a state, allocated before anything is changed so that applying them
    // cannot fail half way.
    struct PreparedCanvas {
        CanvasState state;
        QImage background;
        QImage annotations;
    };
    std::optional<PreparedCanvas> prepareCanvas(const CanvasState &state) const;
    void applyCanvas(PreparedCanvas prepared, const std::optional<QMatrix4x4> &newTransform = std::nullopt);
    // An empty document: no canvas, no images.
    void resetCanvas();
    // Drop the selection, sessions and preview copies without recording any of them, for
    // replacing the layer stack wholesale (setBaseImage, clearAnnotations). Returns whether a
    // transform session or placement ended, which the caller announces.
    bool dropUncommittedState();
    CanvasState canvasState() const;
    std::optional<CanvasState> grownCanvasForItem(const HistoryItem &item) const;
    // Undo (backward) or redo one transaction, allocating any canvas it needs first so that a
    // failure leaves history and the canvas untouched. Returns whether it stepped.
    bool stepHistory(bool backward);
    // Begin a pending layer, placed directly above its paint target when it will be burned in.
    HistoryItem::shared_ptr beginPendingLayer(const HistoryItem::shared_ptr &item, const PaintPlan &plan);

    HistoryItem::shared_ptr popCurrentItem();
    // Settle whatever stands between the document and a new transaction: a placement is placed,
    // a gesture left without its release is finished through its own plan, and an item the user
    // never gave content (an empty text box) is discarded. Returns whether the pending slot is free.
    bool discardPendingScaffolding();
    // Record every open edit before a command acts on the document: a transform session or
    // placement, an ordinary move, an uncommitted property edit, then pending scaffolding.
    bool settleOpenEdits();
    // Whether every layer in ids may be moved on the canvas (D30/D32): present, visible and not
    // property-locked.
    bool canMove(const QList<LayerId> &ids) const;
    // Every lock change goes through here so the observers that depend on locks, including
    // merge availability, are told in one place.
    void notifyLayerLocksChanged();

    // D32 effective locks.
    bool contentLocked(const LayerRecord &layer) const;
    bool propertyLocked(const LayerRecord &layer) const;
    bool isBase(LayerId id) const;
    // D26: where paint from a raster tool goes (forRaster), or D29: where a finished smart object
    // is burned. For a raster tool a refused target emits rasterizeRequired or paintRejected and
    // returns nullopt; for a smart object it silently means "stays its own layer".
    std::optional<PaintPlan> resolvePaintTarget(bool forRaster);
    QString nextPaintLabel() const;
    // Burn the pending item according to plan and record it as one transaction.
    bool finishPendingWithPlan(const PaintPlan &plan, const std::optional<CanvasState> &canvas, const std::optional<SelectionState> &selectionAfter);
    // Burn an already recorded layer according to plan (deferred text auto-join).
    bool joinRecordedLayer(LayerId id, const PaintPlan &plan);
    void runDeferredJoin();
    // D26 for the eraser: an explicit target as for paint, otherwise the topmost paintable Raster
    // layer anywhere in the stack. Refusals emit and return nullopt.
    std::optional<PaintPlan> resolveEraseTarget();
    void beginErase(const QPointF &point);
    // Clear the stroke's pixels from the target as one undo step. False when nothing changed.
    bool finishErase(LayerId targetId);
    // D34: while a transform or placement session is open, the canvas shown may already be grown
    // past the committed one (history.canvasState()). These grow it to contain the preview, or put
    // it back when the session ends without being recorded.
    bool growCanvasToPreview();
    void restoreCommittedCanvas();
    // Show the canvas history has committed; false when it cannot be allocated.
    bool showCommittedCanvas();
    // Render the layers [first, end) within bounds into a new image; null on allocation failure.
    QImage bakeRange(qsizetype first, qsizetype end, const QRectF &bounds) const;
    // Give a flattened span [first, end) the pixels the separate layers composited onto what lies
    // under them now, where 8-bit rounding differs and the raster can hold the difference. Limits:
    // a pixel is corrected only by at most one level per colour channel, at unchanged alpha and
    // within valid premultiplied values; nothing is corrected when the document is rotated, scaled
    // or off the pixel grid, or when a visible highlighter above the span overlaps it. Exactness
    // holds for what lies under the span at merge time, not for a later change beneath it.
    void matchDirectComposition(QImage &pixels, qsizetype first, qsizetype end, const QRectF &bounds) const;
    static void makeRaster(LayerRecord &layer, const QRectF &bounds, const QImage &pixels);
    // The rectangle of a raster layer whose pixels lie exactly on the document's pixel grid.
    std::optional<QRectF> alignedRasterRect(const LayerRecord &layer) const;
    // The change burning the item at targetIndex + 1 (covering itemRect) into target makes;
    // nullopt on allocation failure. Uses a patch when target is an aligned raster.
    std::optional<AutoJoinLayer> joinInto(const LayerRecord &target, qsizetype targetIndex, const QRectF &itemRect, LayerId strokeId) const;
    // Commit a transaction and tell every observer. Returns whether it was recorded.
    bool commitTransaction(HistoryTransaction transaction, bool restoreSelection = true);
    void emitHistorySignals(const History::ListsChangedResult &result, bool wasModified);
    bool setLayerState(LayerId id, const LayerState &state);
    bool acceptPlacement();
    void cancelPlacement();
    // D30 ordinary move: preview without a transform session, commit once.
    void previewMove(const QPointF &delta, LayerId transientId = 0);
    void commitMove();
    void cancelMove();

    // The first item with a mouse path intersecting the specified rectangle.
    // The rectangle is meant to be used as a way to make selecting an item more forgiving
    // by adding margins around the center of where the actual target point is.
    HistoryItem::const_shared_ptr itemAt(const QRectF &rect) const;
    // committed: ignore previews and the pending gesture, for exporting settled state.
    HistoryItem::const_shared_ptr renderedLayer(const HistoryItem::const_shared_ptr &layer, bool committed = false) const;
    SelectionState selectionState() const;
    void setSelection(const SelectionState &selection, bool updateHistory = true, bool force = false);
    void restoreHistorySelection();

    // Paint the section of the image intersecting the viewport.
    void paintImageView(QPainter *painter, const QImage &image, const QRectF &viewport = {}) const;

    // Paint the annotations intersecting the region.
    // The region is expected to be in image coordinates.
    // If the span is not set, all annotations intersecting the region will be painted.
    void paintAnnotations(QPainter *painter, const QRegion &imageRegion, qsizetype endLayer = -1, qsizetype startLayer = 0, bool committed = false) const;

    // Composite the base image and layers below the given exclusive index.
    QImage rangeImage(qsizetype endLayer, bool committed = false) const;

    bool addItem(const HistoryItem::shared_ptr &item,
                 const std::optional<CanvasState> &canvas = std::nullopt,
                 const std::optional<QMatrix4x4> &newTransform = std::nullopt);
    bool reorderLayer(LayerId id, qsizetype index);

    // Repaint if rect size is more than 0x0 and intersects with the canvas.
    // Takes a rectangle with document coordinates.
    // Defaults to Annotations because those are the most common.
    void setRepaintRegion(const QRectF &rect, AnnotationDocument::RepaintTypes types = AnnotationDocument::RepaintType::Annotations);
    // Unconditionally repaint. Defaults to All because that is most common for this function.
    void setRepaintRegion(AnnotationDocument::RepaintTypes types = AnnotationDocument::RepaintType::All);
    // setRepaintRegion() for an edit: always emits repaintNeeded, even when coalesced.
    void repaintAfterEdit(AnnotationDocument::RepaintTypes types);
};
