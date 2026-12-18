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
    // Appended so that the numbers QML already uses keep their meaning.
    Diamond,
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
    Diamond = static_cast<int>(LayerKind::Diamond),
};
Q_ENUM_NS(Value)
}

// Locks and visibility describe the layer itself rather than its content. Every change to them is
// its own history transaction (SetLayerState), so content snapshots never need to override them.
struct KOLLAGE_EXPORT LayerState {
    // Layer lock: content and property lock, plus not deletable and not pickable on the canvas.
    bool layerLocked = false;
    // Content lock: nothing can be painted, erased, embedded, joined or merged into this layer.
    bool contentLocked = false;
    // Property lock: geometry and style are read-only; the layer stays selectable.
    bool propertyLocked = false;
    // A hidden layer is not painted, not pickable and not exported.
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
    // See LayerState.
    bool layerLocked = false;
    bool contentLocked = false;
    bool propertyLocked = false;
    bool hidden = false;
    // A user-facing name such as "Paint 2"; empty means the kind's name.
    QString label;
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
    bool setState(LayerId id, const LayerState &state);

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
    // Painting into a raster layer changes a small part of it. When set, before carries no
    // pixels, and after carries them only until the change is first recorded: each raster is
    // rebuilt from the live layer and the changed pixels, so a stroke costs its own area in
    // history instead of a copy of the whole layer.
    struct Patch {
        // Device pixels of the two rasters, and where the before raster sits in the after one.
        QSize beforeSize;
        QSize afterSize;
        QPoint offset;
        // The changed pixels, in after-raster coordinates, as they were and as they became.
        // Outside the before raster the old values are transparent.
        QRect rect;
        QImage beforePixels;
        QImage afterPixels;
    };
    std::optional<Patch> patch;
};

struct SetLayerState {
    LayerId id = 0;
    LayerState before;
    LayerState after;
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
    // Whether the user chose this selection (Layers panel, Select tool) rather than it being
    // the by-product of finishing a creation gesture. Only an explicit selection is a paint target.
    bool explicitTarget = false;

    bool operator==(const SelectionState &other) const = default;
};

using HistoryDelta = std::variant<InsertLayer, RemoveLayer, UpdateLayer, ReorderLayer, AutoJoinLayer, ResizeCanvas, SetLayerState>;

struct HistoryTransaction {
    QList<HistoryDelta> deltas;
    LayerRecord::shared_ptr item;
    std::optional<SelectionState> selectionBefore;
    std::optional<SelectionState> selectionAfter;
};
