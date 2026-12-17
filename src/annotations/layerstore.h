/* SPDX-FileCopyrightText: 2026 Alexandra Shayna Kömmerling
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include "kollage_export.h"
#include "traits.h"

#include <QAbstractListModel>
#include <QList>
#include <QtTypes>
#include <memory>
#include <optional>
#include <qqmlintegration.h>
#include <variant>
class AnnotationDocument;

using LayerId = quint64;

enum class LayerKind {
    Freehand,
    Highlighter,
    Line,
    Arrow,
    Rectangle,
    Ellipse,
    Blur,
    Pixelate,
    Text,
    Number,
    Image,
    Raster,
};

namespace LayerKindQml
{
Q_NAMESPACE
QML_NAMED_ELEMENT(LayerKind)
enum Value {
    Freehand = static_cast<int>(LayerKind::Freehand),
    Highlighter = static_cast<int>(LayerKind::Highlighter),
    Line = static_cast<int>(LayerKind::Line),
    Arrow = static_cast<int>(LayerKind::Arrow),
    Rectangle = static_cast<int>(LayerKind::Rectangle),
    Ellipse = static_cast<int>(LayerKind::Ellipse),
    Blur = static_cast<int>(LayerKind::Blur),
    Pixelate = static_cast<int>(LayerKind::Pixelate),
    Text = static_cast<int>(LayerKind::Text),
    Number = static_cast<int>(LayerKind::Number),
    Image = static_cast<int>(LayerKind::Image),
    Raster = static_cast<int>(LayerKind::Raster),
};
Q_ENUM_NS(Value)
}

// Locks and visibility describe the layer itself, not the content it currently holds. They
// are carried separately so that a history snapshot, which always predates every later lock
// or visibility change, cannot revert them when it is applied.
struct KOLLAGE_EXPORT LayerState {
    // Layer lock: the layer cannot be deleted. The bottom layer is always locked.
    bool layerLocked = false;
    // Content lock: nothing can be burned into this layer.
    bool contentLocked = false;
    // Property lock: the layer's properties, including its position, cannot be changed.
    bool propertyLocked = false;
    // Visibility is view state and is intentionally not tracked in document history.
    bool hidden = false;

    bool operator==(const LayerState &other) const = default;
};

struct KOLLAGE_EXPORT LayerRecord {
    using shared_ptr = std::shared_ptr<LayerRecord>;
    using const_shared_ptr = std::shared_ptr<const LayerRecord>;
    using weak_ptr = std::weak_ptr<LayerRecord>;
    using const_weak_ptr = std::weak_ptr<const LayerRecord>;

    LayerId id = 0;
    LayerKind kind = LayerKind::Rectangle;
    // See LayerState: these four are the layer's own state and survive history snapshots.
    bool layerLocked = false;
    bool contentLocked = false;
    bool propertyLocked = false;
    bool hidden = false;
    Traits::OptTuple m_traits;

    bool operator==(const LayerRecord &other) const = default;
    const Traits::OptTuple &traits() const;
    Traits::OptTuple &traits();
    LayerState state() const;
    void setState(const LayerState &state);
    bool isValid() const;
    bool visibleTraits() const;
    QRectF renderRect() const;
};

class KOLLAGE_EXPORT LayerStore
{
public:
    using List = QList<LayerRecord::shared_ptr>;

    const List &layers() const;
    qsizetype size() const;
    bool empty() const;
    qsizetype indexOf(LayerId id) const;
    LayerRecord::shared_ptr find(LayerId id) const;
    // Copy the live layer's state into a record that is about to leave the store, so that a
    // later re-insertion of that record brings the layer back exactly as the user left it.
    void captureState(LayerRecord &record) const;

    bool insert(qsizetype index, const LayerRecord::shared_ptr &layer);
    LayerRecord::shared_ptr remove(LayerId id, qsizetype *index = nullptr);
    bool update(const LayerRecord &layer);
    bool reorder(LayerId id, qsizetype index);
    void clear();

private:
    List m_layers;
};

class KOLLAGE_EXPORT LayerModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        LayerIdRole = Qt::UserRole + 1,
        KindRole,
        LabelRole,
        ZIndexRole,
        SelectedRole,
        PrimaryRole,
        LayerLockedRole,
        ContentLockedRole,
        PropertyLockedRole,
        HiddenRole,
    };
    Q_ENUM(Role)

    explicit LayerModel(AnnotationDocument *document);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

private:
    AnnotationDocument *const m_document;
};

struct InsertLayer {
    LayerRecord after;
    qsizetype index = -1;
};

struct RemoveLayer {
    LayerRecord before;
    qsizetype index = -1;
};

struct UpdateLayer {
    LayerRecord before;
    LayerRecord after;
    qsizetype index = -1;
};

struct ReorderLayer {
    LayerId id = 0;
    qsizetype beforeIndex = -1;
    qsizetype afterIndex = -1;
};

struct AutoJoinLayer {
    LayerRecord before;
    LayerRecord after;
    LayerId strokeId = 0;
};

struct CanvasState {
    QRectF rect;
    QColor background = Qt::transparent;
    qreal dpr = 1;

    bool operator==(const CanvasState &other) const = default;
};

struct ResizeCanvas {
    CanvasState before;
    CanvasState after;
};

struct SelectionState {
    QList<LayerId> ids;
    LayerId primary = 0;

    bool operator==(const SelectionState &other) const = default;
};

using HistoryDelta = std::variant<InsertLayer, RemoveLayer, UpdateLayer, ReorderLayer, AutoJoinLayer, ResizeCanvas>;

struct HistoryTransaction {
    QList<HistoryDelta> deltas;
    LayerRecord::shared_ptr item;
    std::optional<SelectionState> selectionBefore;
    std::optional<SelectionState> selectionAfter;
};
