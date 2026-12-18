/* SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "layerstore.h"
#include "annotationdocument_p.h"

#include <utility>

namespace
{
QString layerLabel(LayerKind kind)
{
    switch (kind) {
    case LayerKind::Freehand:
        return QStringLiteral("Freehand");
    case LayerKind::Highlighter:
        return QStringLiteral("Highlighter");
    case LayerKind::Line:
        return QStringLiteral("Line");
    case LayerKind::Arrow:
        return QStringLiteral("Arrow");
    case LayerKind::Rectangle:
        return QStringLiteral("Rectangle");
    case LayerKind::Ellipse:
        return QStringLiteral("Ellipse");
    case LayerKind::Blur:
        return QStringLiteral("Blur");
    case LayerKind::Pixelate:
        return QStringLiteral("Pixelate");
    case LayerKind::Text:
        return QStringLiteral("Text");
    case LayerKind::Number:
        return QStringLiteral("Number");
    case LayerKind::Image:
        return QStringLiteral("Image");
    case LayerKind::Raster:
        return QStringLiteral("Raster");
    case LayerKind::Diamond:
        return QStringLiteral("Diamond");
    }
    return {};
}
}

const Traits::OptTuple &LayerRecord::traits() const
{
    return m_traits;
}

Traits::OptTuple &LayerRecord::traits()
{
    return m_traits;
}

LayerState LayerRecord::state() const
{
    return {layerLocked, contentLocked, propertyLocked, hidden};
}

void LayerRecord::setState(const LayerState &state)
{
    layerLocked = state.layerLocked;
    contentLocked = state.contentLocked;
    propertyLocked = state.propertyLocked;
    hidden = state.hidden;
}

bool LayerRecord::isValid() const
{
    const bool isMeta = std::get<Traits::Meta::Crop::Opt>(m_traits).has_value() || std::get<Traits::Meta::Transform::Opt>(m_traits).has_value();
    return (id != 0 || isMeta) && Traits::isValid(m_traits);
}

bool LayerRecord::visibleTraits() const
{
    return Traits::isVisible(m_traits);
}

QRectF LayerRecord::renderRect() const
{
    return Traits::visualRect(m_traits);
}

const LayerStore::List &LayerStore::layers() const
{
    return m_layers;
}

qsizetype LayerStore::size() const
{
    return m_layers.size();
}

bool LayerStore::empty() const
{
    return m_layers.empty();
}

qsizetype LayerStore::indexOf(LayerId id) const
{
    for (qsizetype index = 0; index < m_layers.size(); ++index) {
        if (m_layers[index] && m_layers[index]->id == id) {
            return index;
        }
    }
    return -1;
}

LayerRecord::shared_ptr LayerStore::find(LayerId id) const
{
    const auto index = indexOf(id);
    return index < 0 ? nullptr : m_layers[index];
}

bool LayerStore::insert(qsizetype index, const LayerRecord::shared_ptr &layer)
{
    if (!layer || layer->id == 0 || find(layer->id)) {
        return false;
    }
    index = qBound<qsizetype>(0, index, m_layers.size());
    m_layers.insert(index, layer);
    return true;
}

LayerRecord::shared_ptr LayerStore::remove(LayerId id, qsizetype *index)
{
    const auto found = indexOf(id);
    if (found < 0) {
        return nullptr;
    }
    if (index) {
        *index = found;
    }
    return m_layers.takeAt(found);
}

bool LayerStore::setState(LayerId id, const LayerState &state)
{
    const auto current = find(id);
    if (!current) {
        return false;
    }
    current->setState(state);
    return true;
}

bool LayerStore::update(const LayerRecord &layer)
{
    const auto current = find(layer.id);
    if (!current) {
        return false;
    }
    // An update replaces content. Locks and visibility only change through SetLayerState, so a
    // content snapshot taken before an unrelated state change must not revert that change.
    const auto state = current->state();
    *current = layer;
    current->setState(state);
    return true;
}

bool LayerStore::reorder(LayerId id, qsizetype index)
{
    const auto from = indexOf(id);
    if (from < 0 || m_layers.size() < 2) {
        return false;
    }
    index = qBound<qsizetype>(0, index, m_layers.size() - 1);
    if (from == index) {
        return false;
    }
    m_layers.move(from, index);
    return true;
}

void LayerStore::clear()
{
    m_layers.clear();
}

LayerModel::LayerModel(AnnotationDocument *document)
    : QAbstractListModel(document)
    , m_document(document)
{
    connect(document, &AnnotationDocument::undoStackDepthChanged, this, [this] {
        beginResetModel();
        endResetModel();
    });
    connect(document, &AnnotationDocument::selectionChanged, this, [this] {
        if (rowCount() > 0) {
            Q_EMIT dataChanged(index(0), index(rowCount() - 1), {SelectedRole, PrimaryRole});
        }
    });
    connect(document, &AnnotationDocument::layersAboutToReset, this, [this] {
        beginResetModel();
    });
    connect(document, &AnnotationDocument::layersReset, this, [this] {
        endResetModel();
    });
    connect(document, &AnnotationDocument::layerLocksChanged, this, [this] {
        if (rowCount() > 0) {
            Q_EMIT dataChanged(index(0), index(rowCount() - 1), {LayerLockedRole, ContentLockedRole, PropertyLockedRole, HiddenRole});
        }
    });
    connect(document, &AnnotationDocument::layerVisibilityChanged, this, [this] {
        if (rowCount() > 0) {
            Q_EMIT dataChanged(index(0), index(rowCount() - 1), {HiddenRole, SelectedRole, PrimaryRole});
        }
    });
}

int LayerModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_document->d->history.layerStore().size();
}

QVariant LayerModel::data(const QModelIndex &index, int role) const
{
    const auto &store = m_document->d->history.layerStore();
    if (!index.isValid() || index.row() < 0 || index.row() >= store.size()) {
        return {};
    }
    const auto zIndex = store.size() - index.row() - 1;
    const auto layer = store.layers().at(zIndex);
    if (!layer) {
        return {};
    }
    switch (role) {
    case LayerIdRole:
        return QVariant::fromValue<qulonglong>(layer->id);
    case KindRole:
        return static_cast<int>(layer->kind);
    case LabelRole:
        return layer->label.isEmpty() ? layerLabel(layer->kind) : layer->label;
    case ZIndexRole:
        return zIndex;
    case SelectedRole:
        return m_document->d->selectedIds.contains(layer->id);
    case PrimaryRole:
        return m_document->d->primaryId == layer->id;
    case LayerLockedRole:
        return layer->layerLocked;
    case ContentLockedRole:
        return layer->contentLocked;
    case PropertyLockedRole:
        return layer->propertyLocked;
    case HiddenRole:
        return layer->hidden;
    default:
        return {};
    }
}

QHash<int, QByteArray> LayerModel::roleNames() const
{
    return {
        {LayerIdRole, "layerId"},
        {KindRole, "kind"},
        {LabelRole, "label"},
        {ZIndexRole, "zIndex"},
        {SelectedRole, "selected"},
        {PrimaryRole, "primary"},
        {LayerLockedRole, "layerLocked"},
        {ContentLockedRole, "contentLocked"},
        {PropertyLockedRole, "propertyLocked"},
        {HiddenRole, "hidden"},
    };
}
