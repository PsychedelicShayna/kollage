/* SPDX-FileCopyrightText: 2024 Noah Davis <noahadvs@gmail.com>
 * SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include "layerstore.h"

using HistoryItem = LayerRecord;

// Copy src's pixels from `from` into dst at `to`, clipped to both images. Both must be 32-bit
// images of one format; rows are copied as they are, so the copy is exact.
void copyRasterPixels(QImage &dst, QPoint to, const QImage &src, const QRect &from);

class KOLLAGE_EXPORT History
{
public:
    struct ListsChangedResult {
        bool undoListChanged = false;
        bool redoListChanged = false;
    };

    qsizetype undoDepth() const;
    qsizetype redoDepth() const;
    HistoryItem::shared_ptr currentItem() const;
    HistoryItem::shared_ptr nextItem() const;
    HistoryItem::shared_ptr lastCropItem() const;
    // The latest transform among the first `end` transactions; by default, those up to the cursor.
    HistoryItem::shared_ptr lastTransformItem(qsizetype end = -1) const;
    // The canvas history will hold after one undo (backward) or redo, worked out without stepping.
    CanvasState canvasAfterStep(bool backward) const;

    const LayerStore &layerStore() const;
    LayerStore &layerStore();
    const CanvasState &canvasState() const;
    void setCanvasState(const CanvasState &state);
    const SelectionState &selectionState() const;
    void setSelectionState(const SelectionState &state);
    LayerId allocateLayerId();

    HistoryItem::shared_ptr beginLayer(const HistoryItem::shared_ptr &item);
    // Record the pending layer as one transaction, optionally growing the canvas in the same step.
    ListsChangedResult finishPendingLayer(const std::optional<CanvasState> &canvas = std::nullopt,
                                          const std::optional<SelectionState> &selectionAfter = std::nullopt);
    const HistoryTransaction *undoTransaction() const;
    const HistoryTransaction *redoTransaction() const;
    HistoryItem::shared_ptr pendingItem() const;

    ListsChangedResult push(const HistoryItem::shared_ptr &item);
    ListsChangedResult push(const HistoryItem::shared_ptr &item, const std::optional<CanvasState> &canvas);
    ListsChangedResult removeLayer(LayerId id);
    ListsChangedResult reorderLayer(LayerId id, qsizetype index);
    ListsChangedResult commit(HistoryTransaction transaction);
    // Remove the pending layer, if any. Never touches recorded history.
    HistoryItem::shared_ptr discardPending();
    bool undo();
    bool redo();
    ListsChangedResult clearLists();

    bool setModified(bool modified);
    bool isModified() const;

private:
    // Apply the whole delta list, rolling back on the first failure so a transaction is never
    // left half applied.
    bool applyAll(QList<HistoryDelta> &deltas, bool forward);
    bool apply(HistoryDelta &delta, bool forward);
    void dropRedo();

    LayerStore m_layers;
    QList<HistoryTransaction> m_transactions;
    qsizetype m_cursor = 0;
    HistoryItem::shared_ptr m_pendingItem;
    std::optional<qsizetype> m_cleanCursor = 0;
    LayerId m_nextId = 1;
    CanvasState m_canvas;
    SelectionState m_selection;
};
