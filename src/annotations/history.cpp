/* SPDX-FileCopyrightText: 2024 Noah Davis <noahadvs@gmail.com>
 * SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "history.h"

#include <QDebug>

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

HistoryItem::shared_ptr History::lastTransformItem() const
{
    for (qsizetype index = m_cursor; index > 0; --index) {
        const auto &item = m_transactions[index - 1].item;
        if (item && std::get<Traits::Meta::Transform::Opt>(item->traits()).has_value()) {
            return item;
        }
    }
    return nullptr;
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

History::ListsChangedResult History::finishPendingLayer()
{
    if (!m_pendingItem || !m_pendingItem->isValid()) {
        return {};
    }
    const bool redoChanged = m_cursor < m_transactions.size();
    dropRedo();
    HistoryTransaction transaction;
    transaction.item = m_pendingItem;
    transaction.deltas.append(InsertLayer{*m_pendingItem, m_layers.indexOf(m_pendingItem->id)});
    m_transactions.append(std::move(transaction));
    ++m_cursor;
    m_pendingItem.reset();
    return {true, redoChanged};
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
    const bool redoChanged = m_cursor < m_transactions.size();
    qsizetype appliedCount = 0;
    for (const auto &delta : transaction.deltas) {
        if (!apply(delta, true)) {
            while (appliedCount > 0) {
                --appliedCount;
                apply(transaction.deltas[appliedCount], false);
            }
            return {};
        }
        ++appliedCount;
    }
    if (transaction.selectionAfter) {
        m_selection = *transaction.selectionAfter;
    }
    dropRedo();
    if (transaction.item && transaction.item->id != 0) {
        if (const auto current = m_layers.find(transaction.item->id)) {
            transaction.item = current;
        }
    }
    m_transactions.append(std::move(transaction));
    ++m_cursor;
    return {true, redoChanged};
}

History::ItemReplacedResult History::pop()
{
    if (m_pendingItem) {
        auto item = m_layers.remove(m_pendingItem->id);
        m_pendingItem.reset();
        return {item, false};
    }
    if (m_cursor == 0) {
        return {};
    }
    const bool redoChanged = m_cursor < m_transactions.size();
    auto transaction = m_transactions.takeAt(m_cursor - 1);
    for (auto it = transaction.deltas.crbegin(); it != transaction.deltas.crend(); ++it) {
        apply(*it, false);
    }
    --m_cursor;
    dropRedo();
    if (m_cleanCursor && *m_cleanCursor > m_cursor) {
        m_cleanCursor.reset();
    }
    return {transaction.item, redoChanged};
}

bool History::undo()
{
    if (m_pendingItem) {
        return false;
    }
    if (m_cursor == 0) {
        return false;
    }
    const auto &transaction = m_transactions[m_cursor - 1];
    for (auto it = transaction.deltas.crbegin(); it != transaction.deltas.crend(); ++it) {
        if (!apply(*it, false)) {
            return false;
        }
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
    const auto &transaction = m_transactions[m_cursor];
    for (const auto &delta : transaction.deltas) {
        if (!apply(delta, true)) {
            return false;
        }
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

bool History::apply(const HistoryDelta &delta, bool forward)
{
    return std::visit(
        [this, forward](const auto &change) -> bool {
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
                if (!forward) {
                    return m_layers.update(change.before);
                }
                if (!m_layers.update(change.after)) {
                    return false;
                }
                if (m_layers.find(change.strokeId) && !m_layers.remove(change.strokeId)) {
                    m_layers.update(change.before);
                    return false;
                }
                if (m_pendingItem && m_pendingItem->id == change.strokeId) {
                    m_pendingItem.reset();
                }
                return true;
            } else if constexpr (std::is_same_v<T, ResizeCanvas>) {
                m_canvas = forward ? change.after : change.before;
                return true;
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
