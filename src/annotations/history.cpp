/* SPDX-FileCopyrightText: 2024 Noah Davis <noahadvs@gmail.com>
 * SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "history.h"

#include <QDebug>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
// Auto-join is the one transaction that is allowed to run while a layer is pending: it exists
// precisely to consume that pending stroke, and it removes it as part of applying itself.
bool finalizesPendingLayer(const HistoryTransaction &transaction, LayerId pendingId)
{
    return std::any_of(transaction.deltas.cbegin(), transaction.deltas.cend(), [pendingId](const HistoryDelta &delta) {
        const auto *autoJoin = std::get_if<AutoJoinLayer>(&delta);
        return autoJoin && autoJoin->strokeId == pendingId;
    });
}

// The target layer as a patched AutoJoinLayer leaves it. On the first application the change
// still carries the raster it was made with; on later steps the raster is rebuilt from the live
// layer's pixels and the patch.
std::optional<LayerRecord> patchedLayer(const AutoJoinLayer &change, const LayerRecord &current, bool forward)
{
    const auto &patch = *change.patch;
    const auto &image = std::get<Traits::Image::Opt>(current.traits());
    if (!image || image->pixels.size() != (forward ? patch.beforeSize : patch.afterSize)) {
        return std::nullopt;
    }
    if (forward) {
        if (const auto &made = std::get<Traits::Image::Opt>(change.after.traits()); made && !made->pixels.isNull()) {
            return change.after;
        }
    }
    const auto &source = image->pixels;
    QImage pixels;
    if (forward) {
        pixels = QImage(patch.afterSize, source.format());
        if (pixels.isNull()) {
            return std::nullopt;
        }
        pixels.fill(Qt::transparent);
        copyRasterPixels(pixels, patch.offset, source, source.rect());
        copyRasterPixels(pixels, patch.rect.topLeft(), patch.afterPixels, patch.afterPixels.rect());
    } else {
        pixels = source.copy(QRect(patch.offset, patch.beforeSize));
        if (pixels.isNull()) {
            return std::nullopt;
        }
        copyRasterPixels(pixels, patch.rect.topLeft() - patch.offset, patch.beforePixels, patch.beforePixels.rect());
    }
    pixels.setDevicePixelRatio(source.devicePixelRatio());
    LayerRecord result = forward ? change.after : change.before;
    std::get<Traits::Image::Opt>(result.traits())->pixels = pixels;
    return result;
}
}

void copyRasterPixels(QImage &dst, QPoint to, const QImage &src, const QRect &requested)
{
    const QRect from = requested.intersected(src.rect());
    const QRect target(to + (from.topLeft() - requested.topLeft()), from.size());
    const QRect clipped = target.intersected(dst.rect());
    if (clipped.isEmpty()) {
        return;
    }
    const QPoint source = from.topLeft() + (clipped.topLeft() - target.topLeft());
    const qsizetype bytes = qsizetype(clipped.width()) * 4;
    for (int row = 0; row < clipped.height(); ++row) {
        std::memcpy(dst.scanLine(clipped.top() + row) + qsizetype(clipped.left()) * 4, src.constScanLine(source.y() + row) + qsizetype(source.x()) * 4, bytes);
    }
}

qsizetype History::undoDepth() const
{
    return m_cursor;
}

qsizetype History::redoDepth() const
{
    return m_transactions.size() - m_cursor;
}

HistoryItem::shared_ptr History::currentItem() const
{
    return m_pendingItem ? m_pendingItem : (m_cursor > 0 ? m_transactions[m_cursor - 1].item : nullptr);
}

HistoryItem::shared_ptr History::nextItem() const
{
    return m_cursor < m_transactions.size() ? m_transactions[m_cursor].item : nullptr;
}
HistoryItem::shared_ptr History::lastCropItem() const
{
    for (qsizetype index = m_cursor; index > 0; --index) {
        const auto &item = m_transactions[index - 1].item;
        if (item && std::get<Traits::Meta::Crop::Opt>(item->traits()).has_value()) {
            return item;
        }
    }
    return nullptr;
}

HistoryItem::shared_ptr History::lastTransformItem(qsizetype end) const
{
    for (qsizetype index = end < 0 ? m_cursor : std::min(end, m_transactions.size()); index > 0; --index) {
        const auto &item = m_transactions[index - 1].item;
        if (item && std::get<Traits::Meta::Transform::Opt>(item->traits()).has_value()) {
            return item;
        }
    }
    return nullptr;
}

CanvasState History::canvasAfterStep(bool backward) const
{
    CanvasState canvas = m_canvas;
    const auto *transaction = backward ? undoTransaction() : redoTransaction();
    if (!transaction) {
        return canvas;
    }
    const auto &deltas = transaction->deltas;
    for (qsizetype step = 0; step < deltas.size(); ++step) {
        const auto &delta = deltas[backward ? deltas.size() - 1 - step : step];
        if (const auto *resize = std::get_if<ResizeCanvas>(&delta)) {
            canvas = backward ? resize->before : resize->after;
        }
    }
    return canvas;
}

const LayerStore &History::layerStore() const
{
    return m_layers;
}

LayerStore &History::layerStore()
{
    return m_layers;
}

const CanvasState &History::canvasState() const
{
    return m_canvas;
}

void History::setCanvasState(const CanvasState &state)
{
    m_canvas = state;
}

const SelectionState &History::selectionState() const
{
    return m_selection;
}

void History::setSelectionState(const SelectionState &state)
{
    m_selection = state;
}

LayerId History::allocateLayerId()
{
    return m_nextId++;
}

HistoryItem::shared_ptr History::beginLayer(const HistoryItem::shared_ptr &item)
{
    if (!item || m_pendingItem) {
        return nullptr;
    }
    item->id = m_nextId++;
    if (!m_layers.insert(m_layers.size(), item)) {
        return nullptr;
    }
    m_pendingItem = item;
    return item;
}

History::ListsChangedResult History::finishPendingLayer(const std::optional<CanvasState> &canvas, const std::optional<SelectionState> &selectionAfter)
{
    if (!m_pendingItem || !m_pendingItem->isValid()) {
        return {};
    }
    const bool redoChanged = m_cursor < m_transactions.size();
    dropRedo();
    HistoryTransaction transaction;
    transaction.item = m_pendingItem;
    transaction.selectionBefore = m_selection;
    transaction.deltas.append(InsertLayer{*m_pendingItem, m_layers.indexOf(m_pendingItem->id)});
    if (canvas && *canvas != m_canvas) {
        transaction.deltas.append(ResizeCanvas{m_canvas, *canvas});
        m_canvas = *canvas;
    }
    if (selectionAfter) {
        transaction.selectionAfter = selectionAfter;
        m_selection = *selectionAfter;
    }
    m_transactions.append(std::move(transaction));
    ++m_cursor;
    m_pendingItem.reset();
    return {true, redoChanged};
}

const HistoryTransaction *History::undoTransaction() const
{
    return m_cursor > 0 ? &m_transactions[m_cursor - 1] : nullptr;
}

const HistoryTransaction *History::redoTransaction() const
{
    return m_cursor < m_transactions.size() ? &m_transactions[m_cursor] : nullptr;
}

HistoryItem::shared_ptr History::pendingItem() const
{
    return m_pendingItem;
}

History::ListsChangedResult History::push(const HistoryItem::shared_ptr &item)
{
    return push(item, std::nullopt);
}

History::ListsChangedResult History::push(const HistoryItem::shared_ptr &item, const std::optional<CanvasState> &canvas)
{
    if (!item) {
        return {};
    }

    HistoryTransaction transaction;
    if (item->id == 0) {
        const bool isMeta = std::get<Traits::Meta::Crop::Opt>(item->traits()).has_value() || std::get<Traits::Meta::Transform::Opt>(item->traits()).has_value();
        if (!isMeta) {
            item->id = m_nextId++;
            transaction.deltas.append(InsertLayer{*item, m_layers.size()});
        }
    } else if (const auto current = m_layers.find(item->id)) {
        const auto index = m_layers.indexOf(item->id);
        transaction.deltas.append(UpdateLayer{*current, *item, index});
    } else {
        transaction.deltas.append(InsertLayer{*item, m_layers.size()});
    }
    if (canvas && *canvas != m_canvas) {
        transaction.deltas.append(ResizeCanvas{m_canvas, *canvas});
    }
    transaction.item = item;
    return commit(std::move(transaction));
}

History::ListsChangedResult History::removeLayer(LayerId id)
{
    const auto current = m_layers.find(id);
    if (!current) {
        return {};
    }
    HistoryTransaction transaction;
    transaction.item = current;
    transaction.deltas.append(RemoveLayer{*current, m_layers.indexOf(id)});
    return commit(std::move(transaction));
}

History::ListsChangedResult History::reorderLayer(LayerId id, qsizetype index)
{
    const auto before = m_layers.indexOf(id);
    if (before < 0 || m_layers.size() < 2) {
        return {};
    }
    index = qBound<qsizetype>(0, index, m_layers.size() - 1);
    if (before == index) {
        return {};
    }
    HistoryTransaction transaction;
    transaction.item = m_layers.find(id);
    transaction.deltas.append(ReorderLayer{id, before, index});
    return commit(std::move(transaction));
}

History::ListsChangedResult History::commit(HistoryTransaction transaction)
{
    if (transaction.deltas.empty() && !transaction.item) {
        return {};
    }
    // A pending layer is a gesture that has not been recorded yet, and both undo() and redo()
    // refuse to run while one exists. Recording anything on top of it would therefore produce
    // a transaction the user can never undo past, so every generic transaction is refused
    // until the caller settles the gesture: only auto-join, which consumes that exact pending
    // stroke, is allowed through.
    if (m_pendingItem && !finalizesPendingLayer(transaction, m_pendingItem->id)) {
        return {};
    }
    const bool redoChanged = m_cursor < m_transactions.size();
    if (!applyAll(transaction.deltas, true)) {
        return {};
    }
    if (transaction.selectionAfter) {
        m_selection = *transaction.selectionAfter;
    }
    dropRedo();
    // A patched raster change carried its finished raster only for this first application; the
    // live layer holds it now, and later steps rebuild it from the patch.
    for (auto &delta : transaction.deltas) {
        if (auto *join = std::get_if<AutoJoinLayer>(&delta); join && join->patch) {
            if (auto &image = std::get<Traits::Image::Opt>(join->after.traits())) {
                image->pixels = QImage();
            }
        }
    }
    if (transaction.item && transaction.item->id != 0) {
        if (const auto current = m_layers.find(transaction.item->id)) {
            transaction.item = current;
        }
    }
    m_transactions.append(std::move(transaction));
    ++m_cursor;
    return {true, redoChanged};
}

HistoryItem::shared_ptr History::discardPending()
{
    // Only a gesture that was never recorded can be discarded. Committed transactions are
    // left to undo, so nothing the user can redo is ever silently dropped.
    if (!m_pendingItem) {
        return {};
    }
    auto item = m_layers.remove(m_pendingItem->id);
    m_pendingItem.reset();
    return item;
}

bool History::undo()
{
    if (m_pendingItem) {
        return false;
    }
    if (m_cursor == 0) {
        return false;
    }
    auto &transaction = m_transactions[m_cursor - 1];
    if (!applyAll(transaction.deltas, false)) {
        return false;
    }
    if (transaction.selectionBefore) {
        m_selection = *transaction.selectionBefore;
    }
    --m_cursor;
    return true;
}

bool History::redo()
{
    if (m_pendingItem) {
        return false;
    }
    if (m_cursor >= m_transactions.size()) {
        return false;
    }
    auto &transaction = m_transactions[m_cursor];
    if (!applyAll(transaction.deltas, true)) {
        return false;
    }
    if (transaction.selectionAfter) {
        m_selection = *transaction.selectionAfter;
    }
    ++m_cursor;
    return true;
}

History::ListsChangedResult History::clearLists()
{
    const bool undoChanged = m_cursor != 0;
    const bool redoChanged = m_cursor != m_transactions.size();
    m_layers.clear();
    m_pendingItem.reset();
    m_transactions.clear();
    m_cursor = 0;
    m_cleanCursor = 0;
    m_selection = {};
    return {undoChanged, redoChanged};
}

bool History::setModified(bool modified)
{
    const auto before = m_cleanCursor;
    if (modified) {
        m_cleanCursor.reset();
    } else {
        m_cleanCursor = m_cursor;
    }
    return before != m_cleanCursor;
}

bool History::isModified() const
{
    return !m_cleanCursor || *m_cleanCursor != m_cursor;
}

bool History::applyAll(QList<HistoryDelta> &deltas, bool forward)
{
    // A transaction is one user action, so it either lands whole or not at all: a delta that
    // fails part way through rolls its predecessors back rather than leaving the store holding
    // half of it while the cursor claims the whole thing was applied.
    const auto count = deltas.size();
    const auto at = [&deltas, count, forward](qsizetype step) -> HistoryDelta & {
        return deltas[forward ? step : count - 1 - step];
    };
    for (qsizetype step = 0; step < count; ++step) {
        if (apply(at(step), forward)) {
            continue;
        }
        for (qsizetype undone = step; undone > 0; --undone) {
            apply(at(undone - 1), !forward);
        }
        return false;
    }
    return true;
}

bool History::apply(HistoryDelta &delta, bool forward)
{
    return std::visit(
        [this, forward](auto &change) -> bool {
            using T = std::decay_t<decltype(change)>;
            if constexpr (std::is_same_v<T, InsertLayer>) {
                if (forward) {
                    return m_layers.insert(change.index, std::make_shared<LayerRecord>(change.after));
                }
                return bool(m_layers.remove(change.after.id));
            } else if constexpr (std::is_same_v<T, RemoveLayer>) {
                if (forward) {
                    return bool(m_layers.remove(change.before.id));
                }
                return m_layers.insert(change.index, std::make_shared<LayerRecord>(change.before));
            } else if constexpr (std::is_same_v<T, UpdateLayer>) {
                return m_layers.update(forward ? change.after : change.before);
            } else if constexpr (std::is_same_v<T, ReorderLayer>) {
                return m_layers.reorder(change.id, forward ? change.afterIndex : change.beforeIndex);
            } else if constexpr (std::is_same_v<T, AutoJoinLayer>) {
                const auto current = m_layers.find(change.before.id);
                if (!current) {
                    return false;
                }
                const LayerRecord previous = *current; // Shares its pixels; restores a failed step.
                std::optional<LayerRecord> target = forward ? change.after : change.before;
                if (change.patch) {
                    target = patchedLayer(change, previous, forward);
                    if (!target) {
                        return false;
                    }
                }
                if (!m_layers.update(*target)) {
                    return false;
                }
                if (!forward) {
                    return true;
                }
                if (change.strokeId && m_layers.find(change.strokeId) && !m_layers.remove(change.strokeId)) {
                    m_layers.update(previous);
                    return false;
                }
                if (change.strokeId && m_pendingItem && m_pendingItem->id == change.strokeId) {
                    m_pendingItem.reset();
                }
                return true;
            } else if constexpr (std::is_same_v<T, ResizeCanvas>) {
                m_canvas = forward ? change.after : change.before;
                return true;
            } else if constexpr (std::is_same_v<T, SetLayerState>) {
                return m_layers.setState(change.id, forward ? change.after : change.before);
            } else {
                static_assert(!sizeof(T), "Unhandled history delta");
            }
        },
        delta);
}

void History::dropRedo()
{
    if (m_cursor == m_transactions.size()) {
        return;
    }
    if (m_cleanCursor && *m_cleanCursor > m_cursor) {
        m_cleanCursor.reset();
    }
    m_transactions.erase(m_transactions.begin() + m_cursor, m_transactions.end());
}

#include "moc_history.cpp"
