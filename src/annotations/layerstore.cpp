/* SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "layerstore.h"

const Traits::OptTuple &LayerRecord::traits() const
{
    return m_traits;
}

Traits::OptTuple &LayerRecord::traits()
{
    return m_traits;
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

bool LayerStore::update(const LayerRecord &layer)
{
    const auto current = find(layer.id);
    if (!current) {
        return false;
    }
    *current = layer;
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
