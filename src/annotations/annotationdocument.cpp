/*
 *  SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 *
 *  SPDX-License-Identifier: LGPL-2.0-or-later
 */

#include "annotationdocument_p.h"
#include "utils.h"

#include <QGuiApplication>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <algorithm>
#include <cmath>
#include <memory>
#include <source_location>

using namespace Qt::StringLiterals;

QImage defaultImage(const QSize &size, qreal dpr)
{
    // RGBA is better for use with stackblur
    QImage image(size, QImage::Format_RGBA8888_Premultiplied);
    if (!image.isNull()) {
        image.setDevicePixelRatio(dpr);
        image.fill(Qt::transparent);
    }
    return image;
}

inline QRectF deviceIndependentRect(const QImage &image)
{
    return {{0, 0}, image.deviceIndependentSize()};
}

QRectF snapOutward(const QRectF &rect, qreal dpr)
{
    const qreal left = std::floor(rect.left() * dpr) / dpr;
    const qreal top = std::floor(rect.top() * dpr) / dpr;
    const qreal right = std::ceil(rect.right() * dpr) / dpr;
    const qreal bottom = std::ceil(rect.bottom() * dpr) / dpr;
    return QRectF(QPointF(left, top), QPointF(right, bottom));
}

AnnotationDocument::AnnotationDocument(QObject *parent)
    : QObject(parent)
    , d(std::make_unique<AnnotationDocumentPrivate>(this))
{
    const auto updateLayerCount = [this] {
        const int count = layerCount();
        if (d->reportedLayerCount != count) {
            d->reportedLayerCount = count;
            Q_EMIT layerCountChanged();
        }
    };
    connect(this, &AnnotationDocument::undoStackDepthChanged, this, updateLayerCount);
    connect(this, &AnnotationDocument::layersReset, this, updateLayerCount);
    connect(d->tool, &AnnotationTool::typeChanged, this, [this] {
        if (d->transformActive && d->tool->type() != AnnotationTool::SelectTool) {
            commitSelectionTransform();
        }
    });
}

AnnotationDocument::~AnnotationDocument() = default;

AnnotationTool *AnnotationDocument::tool() const
{
    return d->tool;
}

SelectedItemWrapper *AnnotationDocument::selectedItemWrapper() const
{
    return d->selectedItemWrapper;
}

LayerModel *AnnotationDocument::layerModel() const
{
    return d->layerModel;
}
int AnnotationDocument::layerCount() const
{
    return d->history.layerStore().size();
}

bool AnnotationDocument::autoJoinEnabled() const
{
    return d->autoJoinEnabled;
}

void AnnotationDocument::setAutoJoinEnabled(bool enabled)
{
    if (d->autoJoinEnabled == enabled) {
        return;
    }
    d->autoJoinEnabled = enabled;
    Q_EMIT autoJoinEnabledChanged();
}

int AnnotationDocument::undoStackDepth() const
{
    return d->history.undoDepth();
}

int AnnotationDocument::redoStackDepth() const
{
    return d->history.redoDepth();
}

bool AnnotationDocument::isModified() const
{
    return d->history.isModified();
}

void AnnotationDocument::setModified(bool modified)
{
    if (modified == d->history.isModified()) {
        return;
    }
    if (d->history.setModified(modified)) {
        Q_EMIT modifiedChanged();
    }
}

QRectF AnnotationDocument::canvasRect() const
{
    return d->canvasRect;
}

void AnnotationDocumentPrivate::setCanvas(const QRectF &rect, qreal dpr, const std::optional<QMatrix4x4> &newTransform)
{
    // Don't allow an invalid canvas rect or device pixel ratio.
    if (rect.isEmpty()) {
        qWarning() << '`' << std::source_location::current().function_name() << "`:\n\t`rect` is empty. This should not happen.";
        return;
    } else if (dpr <= 0) {
        qWarning() << '`' << std::source_location::current().function_name() << "`:\n\t`dpr` <= 0. This should not happen.";
        return;
    }
    const bool posChanged = canvasRect.topLeft() != rect.topLeft();
    const bool sizeChanged = canvasRect.size() != rect.size();
    const bool dprChanged = imageDpr != dpr;
    const bool transformChanged = newTransform && *newTransform != transform;
    if (posChanged || sizeChanged) {
        canvasRect = rect;
        Q_EMIT q->canvasRectChanged();
    }
    if (dprChanged) {
        imageDpr = dpr;
        Q_EMIT q->imageDprChanged();
    }
    if (sizeChanged || dprChanged) {
        imageSize = (rect.size() * dpr).toSize();
        Q_EMIT q->imageSizeChanged();
    }
    if (transformChanged) {
        transform = *newTransform;
        invertedTransform = transform.inverted();
    }
    if (transformChanged || posChanged) {
        auto [dx, dy] = -invertedTransform.map(canvasRect.topLeft());
        renderTransform = transform;
        renderTransform.translate(dx, dy);
        inputTransform = invertedTransform;
        inputTransform.translate(canvasRect.x(), canvasRect.y());
        Q_EMIT q->transformChanged();
    }
    // Reset image cache
    backgroundImage = [this]() -> QImage {
        auto image = defaultImage(imageSize, imageDpr);
        if (image.isNull()) {
            return {};
        }
        image.fill(canvasBackground);
        return image;
    }();
    annotationsImage = defaultImage(imageSize, imageDpr);
    annotationsImage = q->annotationsImage();
    // Unconditionally repaint the whole canvas area
    setRepaintRegion();
}

CanvasState AnnotationDocumentPrivate::canvasState() const
{
    return {canvasRect, canvasBackground, imageDpr};
}

std::optional<CanvasState> AnnotationDocumentPrivate::grownCanvasForItem(const HistoryItem &item) const
{
    // Pushing anything past an edge grows the canvas, the way ksnip does it.
    const auto &geometry = std::get<Traits::Geometry::Opt>(item.traits());
    if (!geometry || !Traits::canBeVisible(item.traits())) {
        return std::nullopt;
    }
    const auto grownRect = snapOutward(canvasRect.united(geometry->path.boundingRect()), imageDpr);
    if (grownRect == canvasRect) {
        return std::nullopt;
    }
    return CanvasState{grownRect, canvasBackground, imageDpr};
}

bool AnnotationDocumentPrivate::canAllocateCanvas(const CanvasState &state) const
{
    const QSize size = (state.rect.size() * state.dpr).toSize();
    return !size.isEmpty() && !defaultImage(size, state.dpr).isNull();
}

void AnnotationDocumentPrivate::insertBaseLayer(const QImage &image, const QRectF &rect)
{
    auto layer = std::make_shared<HistoryItem>();
    layer->id = history.allocateLayerId();
    layer->kind = LayerKind::Image;
    // The screenshot arrives guarded: it cannot be deleted, drawn into or moved until unlocked.
    layer->layerLocked = true;
    layer->contentLocked = true;
    layer->propertyLocked = true;
    QPainterPath path;
    path.addRect(rect);
    std::get<Traits::Geometry::Opt>(layer->traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(layer->traits()).emplace();
    std::get<Traits::Visual::Opt>(layer->traits()).emplace();
    std::get<Traits::Image::Opt>(layer->traits()).emplace(image);
    Traits::initOptTuple(layer->traits());
    history.layerStore().insert(0, layer);
    setRepaintRegion(AnnotationDocument::RepaintType::All);
}

QSizeF AnnotationDocument::imageSize() const
{
    return d->imageSize;
}

qreal AnnotationDocument::imageDpr() const
{
    return d->imageDpr;
}

QImage AnnotationDocument::canvasBackgroundImage() const
{
    return d->backgroundImage;
}

QImage AnnotationDocument::canvasBaseSample() const
{
    const auto &layers = d->history.layerStore().layers();
    if (!layers.isEmpty() && layers.constFirst()) {
        if (const auto &image = std::get<Traits::Image::Opt>(layers.constFirst()->traits())) {
            return image->pixels;
        }
    }
    return d->backgroundImage;
}

void AnnotationDocument::setBaseImage(const QImage &image)
{
    // The base image is an ordinary layer sitting on the canvas, so replacing it
    // means replacing the document: canvas geometry plus a fresh layer stack.
    const auto depthsBefore = std::pair{d->history.undoDepth(), d->history.redoDepth()};
    Q_EMIT layersAboutToReset();
    d->history.clearLists();
    d->setSelection({});
    d->setTransform({});
    if (image.isNull()) {
        d->setCanvas({}, 1, QTransform{});
    } else {
        const auto rect = deviceIndependentRect(image);
        d->setCanvas(rect, image.devicePixelRatio(), QTransform{});
    }
    d->history.setCanvasState(d->canvasState());
    if (!image.isNull()) {
        d->insertBaseLayer(image, deviceIndependentRect(image));
    }
    Q_EMIT layersReset();
    if (depthsBefore.first != d->history.undoDepth()) {
        Q_EMIT undoStackDepthChanged();
    }
    if (depthsBefore.second != d->history.redoDepth()) {
        Q_EMIT redoStackDepthChanged();
    }
}

QColor AnnotationDocument::canvasBackground() const
{
    return d->canvasBackground;
}

void AnnotationDocument::setCanvasBackground(const QColor &background)
{
    if (!background.isValid() || d->canvasBackground == background) {
        return;
    }
    d->canvasBackground = background;
    d->history.setCanvasState(d->canvasState());
    d->setCanvas(d->canvasRect, d->imageDpr);
    Q_EMIT canvasBackgroundChanged();
}

void AnnotationDocument::setBaseImage(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    setBaseImage(reader.read());
}

void AnnotationDocument::setBaseImage(const QUrl &localFile)
{
    setBaseImage(localFile.toLocalFile());
}

void AnnotationDocument::cropCanvas(const QRectF &cropRect)
{
    if (cropRect.isEmpty()) {
        return;
    }
    resizeCanvas(cropRect.translated(d->canvasRect.topLeft()).intersected(d->canvasRect));
}

bool AnnotationDocument::resizeCanvas(const QRectF &rect)
{
    if (rect.isEmpty()) {
        return false;
    }
    const CanvasState state{snapOutward(rect, d->imageDpr), d->canvasBackground, d->imageDpr};
    if (state.rect == d->canvasRect || !d->canAllocateCanvas(state)) {
        return false;
    }

    auto item = std::make_shared<HistoryItem>();
    QPainterPath path;
    path.addRect(state.rect);
    std::get<Traits::Geometry::Opt>(item->traits()).emplace(path);
    std::get<Traits::Meta::Crop::Opt>(item->traits()).emplace();
    d->addItem(item, state);
    return d->canvasRect == state.rect;
}

QMatrix4x4 AnnotationDocument::transform() const
{
    return d->transform;
}

QMatrix4x4 AnnotationDocument::renderTransform() const
{
    return d->renderTransform;
}

QMatrix4x4 AnnotationDocument::inputTransform() const
{
    return d->inputTransform;
}

void AnnotationDocumentPrivate::setTransform(const QMatrix4x4 &newTransform)
{
    if (transform == newTransform) {
        return;
    }
    // NOTE: the order of arguments for operator* is important.
    // With a different order, the wrong scale/shear would be applied to translations.
    auto diffTransform = invertedTransform * newTransform;
    setCanvas(diffTransform.mapRect(canvasRect), imageDpr, newTransform);
}

void AnnotationDocument::applyTransform(const QMatrix4x4 &matrix)
{
    if (matrix.isIdentity()) {
        return;
    }
    auto newItem = std::make_shared<HistoryItem>();
    // NOTE: the order of arguments for operator* is important.
    // With a different order, the wrong scale/shear would be applied to translations.
    auto &transform = std::get<Traits::Meta::Transform::Opt>(newItem->traits()).emplace(d->transform * matrix);
    const auto diffTransform = d->invertedTransform * transform;
    const CanvasState state{diffTransform.mapRect(d->canvasRect), d->canvasBackground, d->imageDpr};
    if (!d->addItem(newItem, state)) {
        return;
    }
    d->setCanvas(state.rect, state.dpr, transform.matrix);
}

void AnnotationDocument::clearAnnotations()
{
    auto wasModified = d->history.isModified();
    d->setTransform({});
    auto result = d->history.clearLists();
    d->history.setCanvasState(d->canvasState());
    d->tool->resetType();
    d->tool->resetNumber();
    d->setSelection({});
    if (result.undoListChanged) {
        Q_EMIT undoStackDepthChanged();
    }
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    d->setRepaintRegion(RepaintType::Annotations);
}

void AnnotationDocument::clear()
{
    clearAnnotations();
    setBaseImage(QImage{});
}

void AnnotationDocumentPrivate::paintImageView(QPainter *painter, const QImage &image, const QRectF &viewport) const
{
    if (!painter || image.isNull()) {
        return;
    }
    // Enable smooth transform for fractional scales.
    painter->setRenderHint(QPainter::SmoothPixmapTransform, fmod(imageDpr, 1) != 0);
    if (viewport.isNull()) {
        painter->drawImage(QPointF{0, 0}, image);
    } else {
        painter->drawImage({0, 0}, image, Utils::rectScaled(viewport, imageDpr));
    }
}

void AnnotationDocumentPrivate::paintAnnotations(QPainter *painter, const QRegion &region, qsizetype endLayer, qsizetype startLayer) const
{
    if (!painter || region.isEmpty()) {
        return;
    }

    const auto &layers = history.layerStore().layers();
    if (endLayer < 0 || endLayer > layers.size()) {
        endLayer = layers.size();
    }
    startLayer = qBound<qsizetype>(0, startLayer, endLayer);
    if (startLayer == endLayer) {
        return;
    }

    const auto renderedLayer = [this](const HistoryItem::const_shared_ptr &layer) {
        return this->renderedLayer(layer);
    };

    const bool hasHighlighter = std::any_of(layers.cbegin() + startLayer, layers.cbegin() + endLayer, [&](const auto &layer) {
        const auto rendered = renderedLayer(layer);
        if (!rendered || layer->hidden || !rendered->visibleTraits()) {
            return false;
        }
        const auto &visual = std::get<Traits::Visual::Opt>(rendered->traits());
        return visual && std::get<Traits::Highlight::Opt>(rendered->traits()).has_value() && region.intersects(visual->rect.toAlignedRect());
    });
    if (hasHighlighter) {
        // A highlight composition mode multiplies against whatever is already in the buffer,
        // so the backdrop has to be there before the span is painted. Painting the whole
        // document puts the layers below into the same buffer itself and only needs the
        // canvas colour underneath them; painting a span does not, so the backdrop is the
        // real composite beneath the span. Either image covers the canvas area, so it is
        // drawn through the inverse of the render transform: that maps canvas pixels back to
        // the document coordinates the caller's transform expects, whether the caller is
        // rendering the canvas itself or a small buffer translated to a layer's bounds.
        const QImage backdrop = startLayer > 0 ? rangeImage(startLayer) : q->canvasBackgroundImage();
        if (!backdrop.isNull()) {
            painter->save();
            painter->setClipRegion(region);
            painter->setTransform(renderTransform.inverted().toTransform(), true);
            painter->setRenderHint(QPainter::SmoothPixmapTransform, fmod(imageDpr, 1) != 0);
            painter->drawImage(QPointF{0, 0}, backdrop);
            painter->restore();
        }
    }

    for (qsizetype index = startLayer; index < endLayer; ++index) {
        const auto rendered = renderedLayer(layers[index]);
        if (!rendered || layers[index]->hidden || !rendered->visibleTraits()) {
            continue;
        }
        const auto &visual = std::get<Traits::Visual::Opt>(rendered->traits());
        if (!visual || !region.intersects(visual->rect.toAlignedRect())) {
            continue;
        }

        painter->setRenderHints({QPainter::Antialiasing, QPainter::TextAntialiasing});
        painter->setPen(Qt::NoPen);
        painter->setBrush(Qt::NoBrush);
        const auto &highlight = std::get<Traits::Highlight::Opt>(rendered->traits());
        painter->setCompositionMode(highlight ? highlight->compositionMode : QPainter::CompositionMode_SourceOver);

        const auto &shadow = std::get<Traits::Shadow::Opt>(rendered->traits());
        if (shadow && shadow->enabled) {
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter->drawImage(visual->rect, Utils::shapeShadow(rendered->traits()));
        }

        const auto &geometry = std::get<Traits::Geometry::Opt>(rendered->traits());
        if (const auto &image = std::get<Traits::Image::Opt>(rendered->traits())) {
            auto target = geometry->path.toFillPolygon();
            if (target.size() == 5 && target.front() == target.back()) {
                target.removeLast();
            }
            const QRectF sourceRect{{}, image->pixels.deviceIndependentSize()};
            const QPolygonF source{{sourceRect.topLeft(), sourceRect.topRight(), sourceRect.bottomRight(), sourceRect.bottomLeft()}};
            QTransform mapping;
            if (target.size() == 4 && QTransform::quadToQuad(source, target, mapping)) {
                painter->save();
                painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter->setTransform(mapping, true);
                painter->drawImage(sourceRect, image->pixels, image->pixels.rect());
                painter->restore();
            }
        }
        if (auto &fillOpt = std::get<Traits::Fill::Opt>(rendered->traits())) {
            auto &fill = fillOpt.value();
            switch (fill.index()) {
            case Traits::Fill::Brush:
                painter->setBrush(std::get<Traits::Fill::Brush>(fill));
                painter->drawPath(geometry->path);
                break;
            case Traits::Fill::Blur: {
                auto &blur = std::get<Traits::Fill::Blur>(fill);
                const auto &rect = geometry->path.boundingRect();
                const auto image = blur.image(
                    [this, index] {
                        return rangeImage(index);
                    },
                    renderTransform.mapRect(rect),
                    imageDpr);
                painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter->drawImage(rect, image);
                break;
            }
            case Traits::Fill::Pixelate: {
                auto &pixelate = std::get<Traits::Fill::Pixelate>(fill);
                const auto &rect = geometry->path.boundingRect();
                const auto image = pixelate.image(
                    [this, index] {
                        return rangeImage(index);
                    },
                    renderTransform.mapRect(rect),
                    imageDpr);
                painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
                painter->drawImage(rect, image);
                break;
            }
            default:
                break;
            }
        }
        if (const auto &stroke = std::get<Traits::Stroke::Opt>(rendered->traits())) {
            painter->setBrush(stroke->pen.brush());
            painter->drawPath(stroke->path);
        }
        if (const auto &text = std::get<Traits::Text::Opt>(rendered->traits())) {
            painter->setBrush(Qt::NoBrush);
            painter->setPen(text->brush.color());
            painter->setFont(text->font);
            painter->drawText(geometry->path.boundingRect(), text->textFlags(), text->text());
        }
    }
}

QImage AnnotationDocument::annotationsImage() const
{
    if (d->annotationsImage.isNull()) {
        return {};
    }
    if (!d->repaintRegion.isEmpty()) {
        QPainter painter(&d->annotationsImage);
        painter.setTransform(d->renderTransform.toTransform());
        // Set clip region to prevent over-painting shadows or semi-transparent annotations near the region.
        painter.setClipRegion(d->repaintRegion);
        // Clear mode is needed to actually clear the region.
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        // The painter is clipped to the region, so we can just use eraseRect.
        painter.eraseRect(d->repaintRegion.boundingRect());
        // Restore default composition mode.
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        d->paintAnnotations(&painter, d->repaintRegion);
        painter.end();
        d->repaintRegion = {};
    }
    return d->annotationsImage;
}

QImage AnnotationDocument::renderToImage() const
{
    auto image = canvasBackgroundImage();
    QPainter painter(&image);
    d->paintImageView(&painter, annotationsImage());
    painter.end();
    return image;
}

bool AnnotationDocument::saveImage(const QString &path) const
{
    return renderToImage().save(path);
}

LayerId AnnotationDocument::insertImage(const QImage &image, const QRectF &targetRect)
{
    if (image.isNull() || targetRect.isEmpty()) {
        return {};
    }

    d->selectedItemWrapper->commitChanges();
    auto item = std::make_shared<HistoryItem>();
    item->kind = LayerKind::Image;
    QPainterPath path;
    path.addRect(targetRect);
    std::get<Traits::Geometry::Opt>(item->traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(item->traits()).emplace();
    std::get<Traits::Visual::Opt>(item->traits()).emplace();
    std::get<Traits::Image::Opt>(item->traits()).emplace(image);
    Traits::initOptTuple(item->traits());
    if (!d->addItem(item)) {
        return {};
    }
    d->setRepaintRegion(item->renderRect());
    d->setSelection({{item->id}, item->id});
    d->tool->setType(AnnotationTool::SelectTool);
    return item->id;
}

LayerId AnnotationDocument::embedImage(const QImage &image, const QRectF &targetRect)
{
    if (image.isNull() || targetRect.isEmpty()) {
        return {};
    }

    commitSelectionTransform();
    d->selectedItemWrapper->commitChanges();
    if (!d->discardPendingScaffolding()) {
        return {};
    }

    HistoryItem::shared_ptr target;
    if (d->selectedIds.size() == 1) {
        target = d->history.layerStore().find(d->selectedIds.front());
        if (target && target->contentLocked) {
            Q_EMIT autoJoinRejected(QStringLiteral("This layer's content is locked. Unlock it to embed into it."));
            return {};
        }
    } else if (d->selectedIds.isEmpty()) {
        const auto &layers = d->history.layerStore().layers();
        for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
            if (*it && !(*it)->contentLocked && (*it)->kind != LayerKind::Blur && (*it)->kind != LayerKind::Pixelate && (*it)->kind != LayerKind::Highlighter) {
                target = *it;
                break;
            }
        }
    } else {
        Q_EMIT autoJoinRejected(QStringLiteral("Select a single layer to embed into, or deselect to embed into the top layer."));
        return {};
    }

    if (!target || target->kind == LayerKind::Blur || target->kind == LayerKind::Pixelate || target->kind == LayerKind::Highlighter) {
        Q_EMIT autoJoinRejected(QStringLiteral("There is no unlocked layer that accepts embedded content."));
        return {};
    }

    auto embedded = std::make_shared<HistoryItem>();
    embedded->id = d->history.allocateLayerId();
    embedded->kind = LayerKind::Image;
    QPainterPath embeddedPath;
    embeddedPath.addRect(targetRect);
    std::get<Traits::Geometry::Opt>(embedded->traits()).emplace(embeddedPath);
    std::get<Traits::Interactive::Opt>(embedded->traits()).emplace();
    std::get<Traits::Visual::Opt>(embedded->traits()).emplace();
    std::get<Traits::Image::Opt>(embedded->traits()).emplace(image);
    Traits::initOptTuple(embedded->traits());

    const auto targetIndex = d->history.layerStore().indexOf(target->id);
    if (targetIndex < 0 || !d->history.layerStore().insert(targetIndex + 1, embedded)) {
        return {};
    }

    QRectF bounds = targetRect;
    if (Traits::canBeVisible(target->traits())) {
        bounds = bounds.united(target->renderRect());
    }
    bounds = snapOutward(bounds, d->imageDpr);
    const QSize pixelSize(qRound(bounds.width() * d->imageDpr), qRound(bounds.height() * d->imageDpr));
    auto pixels = defaultImage(pixelSize, d->imageDpr);
    if (pixels.isNull()) {
        d->history.layerStore().remove(embedded->id);
        return {};
    }

    QPainter painter(&pixels);
    painter.translate(-bounds.topLeft());
    d->paintAnnotations(&painter, bounds.toAlignedRect(), targetIndex + 2, targetIndex);
    painter.end();

    HistoryItem joined = *target;
    joined.kind = LayerKind::Raster;
    joined.traits() = {};
    QPainterPath joinedPath;
    joinedPath.addRect(bounds);
    std::get<Traits::Geometry::Opt>(joined.traits()).emplace(joinedPath);
    std::get<Traits::Interactive::Opt>(joined.traits()).emplace();
    std::get<Traits::Visual::Opt>(joined.traits()).emplace();
    std::get<Traits::Image::Opt>(joined.traits()).emplace(pixels);
    Traits::initOptTuple(joined.traits());

    const bool wasModified = d->history.isModified();
    HistoryTransaction transaction;
    transaction.item = std::make_shared<HistoryItem>(joined);
    transaction.selectionBefore = d->selectionState();
    transaction.selectionAfter = SelectionState{{target->id}, target->id};
    transaction.deltas.append(AutoJoinLayer{*target, joined, embedded->id});
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        d->history.layerStore().remove(embedded->id);
        return {};
    }

    d->setRepaintRegion(bounds.united(target->renderRect()));
    d->restoreHistorySelection();
    d->tool->setType(AnnotationTool::SelectTool);
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    return target->id;
}

QImage AnnotationDocumentPrivate::rangeImage(qsizetype endLayer) const
{
    auto image = q->canvasBackgroundImage();
    QPainter painter(&image);
    painter.setTransform(renderTransform.toTransform());
    // The region is in untransformed document coordinates; the painter applies the transform.
    paintAnnotations(&painter, invertedTransform.mapRect(canvasRect).toAlignedRect(), endLayer);
    painter.end();
    return image;
}

bool AnnotationDocument::isCurrentItemValid() const
{
    return d->history.currentItem() && d->history.currentItem()->isValid();
}

HistoryItem::shared_ptr AnnotationDocumentPrivate::popCurrentItem()
{
    auto wasModified = history.isModified();
    auto result = history.pop();
    if (result.item) {
        if (result.item == selectedItemWrapper->d->selectedItem.lock()) {
            setSelection({});
        }
        Q_EMIT q->undoStackDepthChanged();
        setRepaintRegion(result.item->renderRect());
    }
    if (result.redoListChanged) {
        Q_EMIT q->redoStackDepthChanged();
    }
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
    return result.item;
}

bool AnnotationDocumentPrivate::discardPendingScaffolding()
{
    const auto pending = history.pendingItem();
    if (!pending) {
        return true;
    }
    if (pending->isValid()) {
        return false;
    }
    popCurrentItem();
    return !history.pendingItem();
}

bool AnnotationDocumentPrivate::finishPendingLayer()
{
    const bool wasModified = history.isModified();
    const auto result = history.finishPendingLayer();
    if (!result.undoListChanged) {
        return false;
    }
    Q_EMIT q->undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT q->redoStackDepthChanged();
    }
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
    return true;
}

HistoryItem::const_shared_ptr AnnotationDocumentPrivate::itemAt(const QRectF &rect) const
{
    const auto hits = q->itemsAt(rect);
    return hits.empty() ? nullptr : history.layerStore().find(hits.front());
}

HistoryItem::const_shared_ptr AnnotationDocumentPrivate::renderedLayer(const HistoryItem::const_shared_ptr &layer) const
{
    if (!layer) {
        return {};
    }
    if (const auto it = groupTempItems.constFind(layer->id); it != groupTempItems.cend()) {
        return *it;
    }
    if (layer->id == primaryId && tempItem) {
        return tempItem;
    }
    return layer;
}

SelectionState AnnotationDocumentPrivate::selectionState() const
{
    return {selectedIds, primaryId};
}

void AnnotationDocumentPrivate::setSelection(const SelectionState &requested, bool updateHistory, bool force)
{
    SelectionState selection;
    const auto &layers = history.layerStore().layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto &layer = *it;
        if (layer && !layer->hidden && !layer->propertyLocked && requested.ids.contains(layer->id)
            && (Traits::canBeVisible(layer->traits()) || layer->kind == LayerKind::Raster)) {
            selection.ids.append(layer->id);
        }
    }
    selection.primary = selection.ids.contains(requested.primary) ? requested.primary : selection.ids.value(0);
    if (!force && selection == selectionState() && groupTempItems.isEmpty()) {
        // Finishing an item resets the wrapper while the selection ids stay put, so an
        // unchanged selection can still be out of step: re-arm it before bailing out,
        // otherwise the selected object reports no editable properties.
        const auto primary = history.layerStore().find(selection.primary);
        if (primary && !selectedItemWrapper->d->selectedItem.lock()) {
            selectedItemWrapper->d->setSelectedItem(primary);
        }
        if (updateHistory) {
            history.setSelectionState(selection);
        }
        return;
    }

    for (const auto &item : std::as_const(groupTempItems)) {
        setRepaintRegion(item->renderRect());
    }
    groupTempItems.clear();
    // Flush a pending wrapper edit only for a genuine, user-driven selection change.
    // History restores (undo/redo) reach here with updateHistory == false; committing
    // then would re-apply the very edit the undo just reverted.
    if (updateHistory) {
        selectedItemWrapper->commitChanges();
    }
    selectedItemWrapper->d->reset();
    selectedIds = selection.ids;
    primaryId = selection.primary;
    if (const auto primary = history.layerStore().find(primaryId)) {
        selectedItemWrapper->d->setSelectedItem(primary);
    } else {
        selectedItemWrapper->d->setSelectedItem(nullptr);
    }
    if (updateHistory) {
        history.setSelectionState(selection);
    }
    Q_EMIT q->selectionChanged();
    Q_EMIT q->selectionGeometryChanged();
}

void AnnotationDocumentPrivate::restoreHistorySelection()
{
    setSelection(history.selectionState(), false, true);
}

void AnnotationDocument::undo()
{
    const auto currentItem = d->history.currentItem();
    if (!currentItem) {
        return;
    }
    const bool wasModified = d->history.isModified();
    d->setRepaintRegion(RepaintType::Annotations);
    if (!d->history.undo()) {
        return;
    }

    const auto &canvas = d->history.canvasState();
    const bool canvasChanged = canvas != d->canvasState();
    d->canvasBackground = canvas.background;
    if (std::get<Traits::Meta::Transform::Opt>(currentItem->traits()).has_value()) {
        const auto previous = d->history.lastTransformItem();
        const auto transform = previous ? std::get<Traits::Meta::Transform::Opt>(previous->traits()).value_or(Traits::Meta::Transform{}) : QMatrix4x4{};
        d->setCanvas(canvas.rect, canvas.dpr, transform);
    } else if (canvasChanged) {
        d->setCanvas(canvas.rect, canvas.dpr);
    }
    cancelSelectionTransform();
    d->restoreHistorySelection();
    if (const auto text = std::get<Traits::Text::Opt>(currentItem->traits()); text && text->index() == Traits::Text::Number) {
        d->tool->setNumber(std::get<Traits::Text::Number>(text.value()));
    }
    Q_EMIT undoStackDepthChanged();
    Q_EMIT redoStackDepthChanged();
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
}

void AnnotationDocument::redo()
{
    const auto nextItem = d->history.nextItem();
    if (!nextItem) {
        return;
    }
    const bool wasModified = d->history.isModified();
    d->setRepaintRegion(RepaintType::Annotations);
    if (!d->history.redo()) {
        return;
    }

    const auto &canvas = d->history.canvasState();
    const bool canvasChanged = canvas != d->canvasState();
    d->canvasBackground = canvas.background;
    if (const auto &transform = std::get<Traits::Meta::Transform::Opt>(nextItem->traits())) {
        d->setCanvas(canvas.rect, canvas.dpr, transform->matrix);
    } else if (canvasChanged) {
        d->setCanvas(canvas.rect, canvas.dpr);
    }
    cancelSelectionTransform();
    d->restoreHistorySelection();
    if (const auto text = std::get<Traits::Text::Opt>(nextItem->traits()); text && text->index() == Traits::Text::Number) {
        d->tool->setNumber(std::get<Traits::Text::Number>(text.value()) + 1);
    }
    Q_EMIT undoStackDepthChanged();
    Q_EMIT redoStackDepthChanged();
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
}

bool isAnyOfToolType(AnnotationTool::Tool type, auto... args)
{
    return ((type == args) || ...);
}

void AnnotationDocument::beginItem(const QPointF &point)
{
    if (!d->tool->isCreationTool()) {
        return;
    }
    d->creationInProgress = false;

    // Free the pending slot before anything else. History refuses to begin a second layer
    // while one is pending and refuses every transaction the decisions below might need, so
    // an unsettled gesture would leave this one unregistered and hand continueItem() and
    // finishItem() the previous layer to draw into. A leftover with no content is scaffolding
    // and is discarded; a valid one is a gesture whose release never arrived, and a new
    // gesture starting on top of it is as clear an end as a release would have been.
    if (!d->discardPendingScaffolding()) {
        d->finishPendingLayer();
    }

    d->autoJoinTargetId = 0;
    const auto toolType = d->tool->type();
    const bool rasterActing =
        isAnyOfToolType(toolType, AnnotationTool::FreehandTool, AnnotationTool::HighlighterTool, AnnotationTool::BlurTool, AnnotationTool::PixelateTool);
    if (rasterActing) {
        const auto &store = d->history.layerStore();
        const auto selectedId = d->selectedIds.size() == 1 ? d->selectedIds.front() : 0;
        const auto selected = selectedId ? store.find(selectedId) : nullptr;
        const bool selectedIsBase = selectedId && store.indexOf(selectedId) == 0;
        // Painting onto an editable smart object (shape/text/image above the base) must
        // rasterize it first. The base image and existing raster layers take paint
        // directly. This guard is independent of auto-join, which only decides whether a
        // stroke merges into a target or becomes its own layer.
        if (selected && selected->kind != LayerKind::Raster && !selectedIsBase && !selected->contentLocked) {
            Q_EMIT rasterizeRequired(selected->id);
            return;
        }
        const auto paintable = [](const LayerRecord::shared_ptr &layer, qsizetype index) {
            return layer && !layer->hidden && !layer->contentLocked //
                && (layer->kind == LayerKind::Raster || index == 0);
        };
        if (d->autoJoinEnabled) {
            LayerRecord::shared_ptr target;
            if (selected && paintable(selected, store.indexOf(selectedId))) {
                target = selected;
            } else if (!selected) {
                const auto &layers = store.layers();
                for (qsizetype i = layers.size() - 1; i >= 0; --i) {
                    if (paintable(layers[i], i)) {
                        target = layers[i];
                        break;
                    }
                }
            }
            // No paintable layer (only the locked base, or a locked smart selection):
            // give the stroke a fresh raster layer to accumulate into.
            if (!target) {
                target = store.find(createRasterLayer());
            }
            if (!target) {
                return;
            }
            d->autoJoinTargetId = target->id;
        }
        // With auto-join off, autoJoinTargetId stays 0 and finishItem turns the stroke
        // into its own raster layer.
    }

    // The current item can also be an invalid transaction rather than a pending layer: a
    // rectangle with 0 size that was already recorded. Discard that too.
    if (!isCurrentItemValid()) {
        auto result = d->history.pop();
        if (result.item) {
            d->setRepaintRegion(result.item->renderRect());
        }
    }
    using enum AnnotationTool::Tool;
    using enum AnnotationTool::Option;
    HistoryItem temp;
    auto &geometry = std::get<Traits::Geometry::Opt>(temp.traits());
    geometry.emplace(QPainterPath{point});
    auto &interactive = std::get<Traits::Interactive::Opt>(temp.traits());
    interactive.emplace(QPainterPath{point});
    auto &visual = std::get<Traits::Visual::Opt>(temp.traits());
    visual.emplace(QRectF{point, point});

    auto toolOptions = d->tool->options();
    switch (toolType) {
    case FreehandTool:
        temp.kind = LayerKind::Freehand;
        break;
    case HighlighterTool:
        temp.kind = LayerKind::Highlighter;
        break;
    case LineTool:
        temp.kind = LayerKind::Line;
        break;
    case ArrowTool:
        temp.kind = LayerKind::Arrow;
        break;
    case RectangleTool:
        temp.kind = LayerKind::Rectangle;
        break;
    case EllipseTool:
        temp.kind = LayerKind::Ellipse;
        break;
    case BlurTool:
        temp.kind = LayerKind::Blur;
        break;
    case PixelateTool:
        temp.kind = LayerKind::Pixelate;
        break;
    case TextTool:
        temp.kind = LayerKind::Text;
        break;
    case NumberTool:
        temp.kind = LayerKind::Number;
        break;
    default:
        break;
    }
    if (toolType == BlurTool) {
        auto &fill = std::get<Traits::Fill::Opt>(temp.traits());
        fill.emplace(Traits::ImageEffects::Blur{d->tool->strength()});
    } else if (toolType == PixelateTool) {
        auto &fill = std::get<Traits::Fill::Opt>(temp.traits());
        fill.emplace(Traits::ImageEffects::Pixelate{d->tool->strength()});
    } else if (toolOptions.testFlag(FillOption)) {
        auto &fill = std::get<Traits::Fill::Opt>(temp.traits());
        fill.emplace(d->tool->fillColor());
    }

    if (toolOptions.testFlag(StrokeOption)) {
        auto &stroke = std::get<Traits::Stroke::Opt>(temp.traits());
        auto pen = Traits::Stroke::defaultPen();
        pen.setBrush(d->tool->strokeColor());
        pen.setWidthF(d->tool->strokeWidth());
        stroke.emplace(pen);
    }

    if (toolOptions.testFlag(ShadowOption)) {
        auto &shadow = std::get<Traits::Shadow::Opt>(temp.traits());
        shadow.emplace(d->tool->hasShadow());
    }

    if (isAnyOfToolType(toolType, FreehandTool, HighlighterTool)) {
        geometry->path = Traits::minPath(geometry->path);
    }
    if (toolType == HighlighterTool) {
        std::get<Traits::Highlight::Opt>(temp.traits()).emplace();
    } else if (toolType == ArrowTool) {
        std::get<Traits::Arrow::Opt>(temp.traits()).emplace();
    } else if (toolType == NumberTool) {
        std::get<Traits::Text::Opt>(temp.traits()).emplace(d->tool->number(), d->tool->fontColor(), d->tool->font());
        d->tool->setNumber(d->tool->number() + 1);
    } else if (toolType == TextTool) {
        std::get<Traits::Text::Opt>(temp.traits()).emplace(QString{}, d->tool->fontColor(), d->tool->font());
    }

    Traits::initOptTuple(temp.traits());

    auto newItem = std::make_shared<HistoryItem>(std::move(temp));
    // The layer model counts pending layers, so the row appears here rather than at commit.
    Q_EMIT layersAboutToReset();
    const auto begun = d->history.beginLayer(newItem);
    Q_EMIT layersReset();
    if (!begun) {
        // Nothing was registered. Arming the gesture anyway would point continueItem() and
        // finishItem() at whatever layer is pending, and select an item that does not exist.
        return;
    }
    d->setRepaintRegion(newItem->renderRect());
    d->creationInProgress = true;
    d->setSelection({{newItem->id}, newItem->id});
}

void AnnotationDocument::continueItem(const QPointF &point, ContinueOptions options)
{
    const auto &currentItem = d->history.currentItem();
    bool isSelected = d->selectedItemWrapper->d->selectedItem.lock() == currentItem;
    const auto &item = isSelected ? d->tempItem : currentItem;
    if (!d->creationInProgress || !d->tool->isCreationTool() || !item || !Traits::canBeVisible(item->traits())) {
        return;
    }

    d->setRepaintRegion(item->renderRect());
    auto &geometry = std::get<Traits::Geometry::Opt>(item->traits());
    auto &path = geometry->path;
    const auto toolType = d->tool->type();
    switch (toolType) {
    case AnnotationTool::FreehandTool:
    case AnnotationTool::HighlighterTool: {
        const auto lastIndex = path.elementCount() - 1;
        const auto lastElement = path.elementAt(lastIndex);
        if (options & ContinueOption::Snap) {
            if (!lastElement.isLineTo()) {
                // Make a line if we don't have one
                path.lineTo(point);
            }
            path.setElementPositionAt(lastIndex, point.x(), point.y());
        } else {
            // smooth path as we go.
            path.quadTo(lastElement, (lastElement + point) / 2);
        }
        if (auto &stroke = std::get<Traits::Stroke::Opt>(item->traits()); //
            stroke && toolType == AnnotationTool::HighlighterTool) {
            bool flatCap = options & ContinueOption::Snap && path.elementCount() == 2;
            stroke->pen.setCapStyle(flatCap ? Qt::FlatCap : Qt::RoundCap);
        }
    } break;
    case AnnotationTool::LineTool:
    case AnnotationTool::ArrowTool: {
        auto count = path.elementCount();
        auto lastElement = path.elementAt(count - 1);
        QPointF endPoint = point;
        if (options & ContinueOption::Snap) {
            const auto &prevElement = count > 1 ? path.elementAt(count - 2) : lastElement;
            QPointF posDiff = point - prevElement;
            if (qAbs(posDiff.x()) / 1.5 > qAbs(posDiff.y())) {
                // horizontal
                endPoint.setY(prevElement.y);
            } else if (qAbs(posDiff.x()) < qAbs(posDiff.y()) / 1.5) {
                // vertical
                endPoint.setX(prevElement.x);
            } else {
                // diagonal when 1/3 in between horizontal and vertical
                auto xSign = std::copysign(1.0, posDiff.x());
                auto ySign = std::copysign(1.0, posDiff.y());
                qreal max = qMax(qAbs(posDiff.x()), qAbs(posDiff.y()));
                endPoint = prevElement + QPointF(max * xSign, max * ySign);
            }
        }
        if (count > 1 && !lastElement.isMoveTo()) {
            path.setElementPositionAt(count - 1, endPoint.x(), endPoint.y());
        } else {
            path.lineTo(endPoint);
        }
    } break;
    case AnnotationTool::RectangleTool:
    case AnnotationTool::EllipseTool:
    case AnnotationTool::BlurTool:
    case AnnotationTool::PixelateTool: {
        const auto count = path.elementCount();
        // We always make the real start point the last point so we can easily keep it without
        // needing to keep a separate point or rectangle. Qt automatically moves the first MoveTo
        // element if one exists, so we can't just keep it at the start.
        auto start = path.currentPosition();
        // Can have a negative size with bottom right being visually top left.
        QRectF rect(start, point);
        if (options & ContinueOption::Snap) {
            auto wSign = std::copysign(1.0, rect.width());
            auto hSign = std::copysign(1.0, rect.height());
            qreal max = qMax(qAbs(rect.width()), qAbs(rect.height()));
            rect.setSize({max * wSign, max * hSign});
        }

        if (options & ContinueOption::CenterResize) {
            if (count > 1) {
                auto oldBounds = path.boundingRect();
                rect.moveCenter(oldBounds.center());
            } else {
                rect.moveCenter(start);
            }
        }
        path.clear();
        if (d->tool->type() == AnnotationTool::EllipseTool) {
            path.addEllipse(rect);
        } else {
            path.addRect(rect);
        }
        // the top left is now the real start point
        path.moveTo(rect.topLeft());
    } break;
    case AnnotationTool::TextTool: {
        const auto count = path.elementCount();
        auto rect = path.boundingRect();
        if (count == 1) {
            // BUG: boundingRect won't have the correct position if the only element is a MoveTo.
            // Fixed in https://codereview.qt-project.org/c/qt/qtbase/+/534966.
            rect.moveTo(path.elementAt(0));
        }
        path.translate(point - QPointF{rect.x(), rect.center().y()});
    } break;
    case AnnotationTool::NumberTool: {
        const auto count = path.elementCount();
        auto rect = path.boundingRect();
        if (count == 1) {
            // BUG: boundingRect won't have the correct position if the only element is a MoveTo.
            // Fixed in https://codereview.qt-project.org/c/qt/qtbase/+/534966.
            rect.moveTo(path.elementAt(0));
        }
        path.translate(point - rect.center());
    } break;
    default:
        return;
    }

    Traits::clearForInit(item->traits());
    Traits::fastInitOptTuple(item->traits());

    if (isSelected) {
        *currentItem = *item;
        d->selectedItemWrapper->d->reset();
        d->selectedItemWrapper->d->setSelectedItem(currentItem);
    }
    d->setRepaintRegion(item->renderRect());
}

void AnnotationDocument::finishItem()
{
    const auto currentItem = d->history.pendingItem();
    const bool isSelected = d->selectedItemWrapper->d->selectedItem.lock() == currentItem;
    const auto &item = isSelected ? d->tempItem : currentItem;
    if (!d->creationInProgress || !d->tool->isCreationTool() || !item || !Traits::canBeVisible(item->traits())) {
        return;
    }
    const auto toolType = d->tool->type();
    const bool rasterActing =
        isAnyOfToolType(toolType, AnnotationTool::FreehandTool, AnnotationTool::HighlighterTool, AnnotationTool::BlurTool, AnnotationTool::PixelateTool);
    d->creationInProgress = false;

    Traits::initOptTuple(item->traits());
    if (isSelected) {
        *currentItem = *item;
    }

    if (d->autoJoinTargetId != 0) {
        const auto target = d->history.layerStore().find(d->autoJoinTargetId);
        const auto targetIndex = d->history.layerStore().indexOf(d->autoJoinTargetId);
        const auto pendingIndex = d->history.layerStore().indexOf(currentItem->id);
        if (target && targetIndex >= 0 && pendingIndex >= 0) {
            d->history.layerStore().reorder(currentItem->id, targetIndex + 1);
            QRectF bounds = currentItem->renderRect();
            if (Traits::canBeVisible(target->traits())) {
                bounds = bounds.united(target->renderRect());
            }
            bounds = snapOutward(bounds, d->imageDpr);
            const QSize pixelSize(qRound(bounds.width() * d->imageDpr), qRound(bounds.height() * d->imageDpr));
            auto pixels = defaultImage(pixelSize, d->imageDpr);
            if (!pixels.isNull()) {
                QPainter painter(&pixels);
                painter.translate(-bounds.topLeft());
                d->paintAnnotations(&painter, bounds.toAlignedRect(), targetIndex + 2, targetIndex);
                painter.end();

                HistoryItem joined = *target;
                joined.kind = LayerKind::Raster;
                joined.traits() = {};
                QPainterPath path;
                path.addRect(bounds);
                std::get<Traits::Geometry::Opt>(joined.traits()).emplace(path);
                std::get<Traits::Interactive::Opt>(joined.traits()).emplace();
                std::get<Traits::Visual::Opt>(joined.traits()).emplace();
                std::get<Traits::Image::Opt>(joined.traits()).emplace(pixels);
                Traits::initOptTuple(joined.traits());

                const bool wasModified = d->history.isModified();
                HistoryTransaction transaction;
                transaction.item = std::make_shared<HistoryItem>(joined);
                transaction.selectionBefore = SelectionState{{target->id}, target->id};
                transaction.selectionAfter = transaction.selectionBefore;
                transaction.deltas.append(AutoJoinLayer{*target, joined, currentItem->id});
                const auto result = d->history.commit(std::move(transaction));
                if (result.undoListChanged) {
                    d->autoJoinTargetId = 0;
                    d->setRepaintRegion(bounds.united(target->renderRect()));
                    d->restoreHistorySelection();
                    Q_EMIT undoStackDepthChanged();
                    if (result.redoListChanged) {
                        Q_EMIT redoStackDepthChanged();
                    }
                    if (wasModified != d->history.isModified()) {
                        Q_EMIT modifiedChanged();
                    }
                    return;
                }
            }
            d->history.layerStore().reorder(currentItem->id, pendingIndex);
        }
    }
    d->autoJoinTargetId = 0;
    if (rasterActing && !d->autoJoinEnabled) {
        const QRectF bounds = snapOutward(currentItem->renderRect(), d->imageDpr);
        const QSize pixelSize(qRound(bounds.width() * d->imageDpr), qRound(bounds.height() * d->imageDpr));
        auto pixels = defaultImage(pixelSize, d->imageDpr);
        const auto pendingIndex = d->history.layerStore().indexOf(currentItem->id);
        // A degenerate stroke (a perfectly flat drag rounds to a zero-area image) or a failed
        // allocation must not skip finishPendingLayer() below: that call is the only thing that
        // clears History::m_pendingItem, and leaving it set permanently blocks every future
        // annotation, undo and redo. Keep the stroke as an ordinary layer instead.
        if (!pixels.isNull() && pendingIndex >= 0) {
            QPainter painter(&pixels);
            painter.translate(-bounds.topLeft());
            d->paintAnnotations(&painter, bounds.toAlignedRect(), pendingIndex + 1, pendingIndex);
            painter.end();

            currentItem->kind = LayerKind::Raster;
            currentItem->traits() = {};
            QPainterPath path;
            path.addRect(bounds);
            std::get<Traits::Geometry::Opt>(currentItem->traits()).emplace(path);
            std::get<Traits::Interactive::Opt>(currentItem->traits()).emplace();
            std::get<Traits::Visual::Opt>(currentItem->traits()).emplace();
            std::get<Traits::Image::Opt>(currentItem->traits()).emplace(pixels);
            Traits::initOptTuple(currentItem->traits());
        }
    }

    const bool wasModified = d->history.isModified();
    const auto result = d->history.finishPendingLayer();
    if (!result.undoListChanged) {
        return;
    }
    d->selectedItemWrapper->d->reset();
    d->selectedItemWrapper->d->setSelectedItem(currentItem);
    Q_EMIT selectedItemWrapperChanged();
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
}

void AnnotationDocument::selectItem(const QRectF &rect)
{
    const auto item = d->itemAt(rect);
    selectLayer(item ? item->id : LayerId{});
}

void AnnotationDocument::toggleItemSelection(const QRectF &rect)
{
    commitSelectionTransform();
    const auto item = d->itemAt(rect);
    if (!item) {
        return;
    }
    auto selection = d->selectionState();
    if (selection.ids.removeOne(item->id)) {
        if (selection.primary == item->id) {
            selection.primary = selection.ids.value(0);
        }
    } else {
        selection.ids.prepend(item->id);
        selection.primary = item->id;
    }
    d->setSelection(selection);
}

void AnnotationDocument::toggleLayerSelection(LayerId id)
{
    commitSelectionTransform();
    auto selection = d->selectionState();
    if (selection.ids.removeOne(id)) {
        if (selection.primary == id) {
            selection.primary = selection.ids.value(0);
        }
    } else if (d->history.layerStore().find(id)) {
        selection.ids.prepend(id);
        selection.primary = id;
    }
    d->setSelection(selection);
}

void AnnotationDocument::selectItems(const QRectF &rect)
{
    commitSelectionTransform();
    SelectionState selection;
    QPainterPath target;
    target.addRect(rect.normalized());
    const auto &layers = d->history.layerStore().layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto item = d->renderedLayer(*it);
        if (item && !(*it)->hidden && item->visibleTraits() && !(*it)->propertyLocked && Traits::interactivePath(item->traits()).intersects(target)) {
            selection.ids.append(item->id);
        }
    }
    selection.primary = selection.ids.value(0);
    d->setSelection(selection);
}

void AnnotationDocument::deselectItem()
{
    commitSelectionTransform();
    d->setSelection({});
}

void AnnotationDocument::deleteSelectedItem()
{
    commitSelectionTransform();
    if (!d->discardPendingScaffolding()) {
        return;
    }
    if (d->selectedIds.isEmpty()) {
        return;
    }
    const bool wasModified = d->history.isModified();
    const auto before = d->selectionState();
    HistoryTransaction transaction;
    transaction.selectionBefore = before;
    transaction.selectionAfter = SelectionState{};
    transaction.item = d->history.layerStore().find(before.primary);
    const auto &layers = d->history.layerStore().layers();
    for (qsizetype index = layers.size() - 1; index >= 0; --index) {
        const auto &layer = layers[index];
        if (layer && before.ids.contains(layer->id) && !isLayerLocked(layer->id)) {
            d->setRepaintRegion(layer->renderRect());
            transaction.deltas.append(RemoveLayer{*layer, index});
        }
    }
    if (transaction.deltas.isEmpty()) {
        return;
    }
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        return;
    }
    d->restoreHistorySelection();
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
}

QList<LayerId> AnnotationDocument::itemsAt(const QRectF &rect) const
{
    QList<LayerId> precise;
    QList<LayerId> forgiving;
    QPainterPath target(rect.topLeft());
    if (!rect.isNull()) {
        target.addEllipse(rect);
    }

    const auto &layers = d->history.layerStore().layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto rendered = d->renderedLayer(*it);
        if (!rendered || (*it)->hidden || !rendered->visibleTraits() || (*it)->propertyLocked) {
            // Property-locked layers cannot be moved, so the pointer passes through them.
            continue;
        }
        const auto &interactive = std::get<Traits::Interactive::Opt>(rendered->traits());
        if (!interactive) {
            continue;
        }
        if (interactive->path.contains(rect.center())) {
            precise.append(rendered->id);
        } else if (!rect.isNull() && interactive->path.intersects(target)) {
            forgiving.append(rendered->id);
        }
    }
    return precise.empty() ? forgiving : precise;
}

QVariantList AnnotationDocument::selectedLayerIds() const
{
    QVariantList result;
    result.reserve(d->selectedIds.size());
    for (const auto id : d->selectedIds) {
        result.append(QVariant::fromValue(id));
    }
    return result;
}

LayerId AnnotationDocument::selectedLayerId() const
{
    return d->primaryId;
}

LayerId AnnotationDocument::primaryLayerId() const
{
    return d->primaryId;
}

bool AnnotationDocument::hasMultipleSelection() const
{
    return d->selectedIds.size() > 1;
}

QRectF AnnotationDocument::selectionBounds() const
{
    QRectF bounds;
    bool hasBounds = false;
    for (const auto id : d->selectedIds) {
        const auto item = d->renderedLayer(d->history.layerStore().find(id));
        if (!item) {
            continue;
        }
        const auto rect = Traits::interactivePath(item->traits()).boundingRect();
        bounds = hasBounds ? bounds.united(rect) : rect;
        hasBounds = true;
    }
    return bounds;
}

QRectF AnnotationDocument::selectionGeometryBounds() const
{
    QRectF bounds;
    bool hasBounds = false;
    for (const auto id : d->selectedIds) {
        const auto item = d->renderedLayer(d->history.layerStore().find(id));
        if (!item) {
            continue;
        }
        const auto rect = Traits::geometryPath(item->traits()).boundingRect();
        bounds = hasBounds ? bounds.united(rect) : rect;
        hasBounds = true;
    }
    return bounds;
}

QString AnnotationDocument::mergeSelectionError() const
{
    if (d->selectedIds.size() < 2) {
        return QStringLiteral("Select at least two layers to merge.");
    }
    QList<qsizetype> indices;
    indices.reserve(d->selectedIds.size());
    for (const auto id : d->selectedIds) {
        const auto layer = d->history.layerStore().find(id);
        const auto index = d->history.layerStore().indexOf(id);
        if (!layer || index < 0 || layer->kind == LayerKind::Blur || layer->kind == LayerKind::Pixelate || layer->kind == LayerKind::Highlighter) {
            return QStringLiteral("Merge requires contiguous layers without backdrop-dependent effects.");
        }
        if (layer->contentLocked) {
            return QStringLiteral("Unlock the content of every selected layer before merging.");
        }
        indices.append(index);
    }
    std::sort(indices.begin(), indices.end());
    if (indices.back() - indices.front() + 1 != indices.size()) {
        return QStringLiteral("Merge requires contiguous layers without backdrop-dependent effects.");
    }
    return {};
}

bool AnnotationDocument::canMergeSelection() const
{
    return mergeSelectionError().isEmpty();
}

LayerId AnnotationDocument::mergeSelectedItems()
{
    commitSelectionTransform();
    d->selectedItemWrapper->commitChanges();
    if (!d->discardPendingScaffolding()) {
        return {};
    }
    if (!canMergeSelection()) {
        return {};
    }

    QList<qsizetype> indices;
    QRectF bounds;
    bool hasBounds = false;
    for (const auto id : d->selectedIds) {
        const auto index = d->history.layerStore().indexOf(id);
        const auto layer = d->history.layerStore().find(id);
        indices.append(index);
        bounds = hasBounds ? bounds.united(layer->renderRect()) : layer->renderRect();
        hasBounds = true;
    }
    std::sort(indices.begin(), indices.end());
    const auto firstIndex = indices.front();
    const auto lastIndex = indices.back();
    bounds = snapOutward(bounds, d->imageDpr);

    const QSize pixelSize(qRound(bounds.width() * d->imageDpr), qRound(bounds.height() * d->imageDpr));
    auto pixels = defaultImage(pixelSize, d->imageDpr);
    if (pixels.isNull()) {
        return {};
    }
    QPainter painter(&pixels);
    painter.translate(-bounds.topLeft());
    d->paintAnnotations(&painter, bounds.toAlignedRect(), lastIndex + 1, firstIndex);
    painter.end();

    // Merging burns the upper layers into the lowest selected one, so that layer keeps its
    // identity and its locks instead of being replaced by an anonymous new layer.
    const auto &layers = d->history.layerStore().layers();
    auto merged = std::make_shared<HistoryItem>(*layers[firstIndex]);
    merged->kind = LayerKind::Raster;
    merged->traits() = {};
    QPainterPath path;
    path.addRect(bounds);
    std::get<Traits::Geometry::Opt>(merged->traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(merged->traits()).emplace();
    std::get<Traits::Visual::Opt>(merged->traits()).emplace();
    std::get<Traits::Image::Opt>(merged->traits()).emplace(pixels);
    Traits::initOptTuple(merged->traits());

    const bool wasModified = d->history.isModified();
    HistoryTransaction transaction;
    transaction.item = merged;
    transaction.selectionBefore = d->selectionState();
    transaction.selectionAfter = SelectionState{{merged->id}, merged->id};
    for (auto index = lastIndex; index > firstIndex; --index) {
        transaction.deltas.append(RemoveLayer{*layers[index], index});
    }
    transaction.deltas.append(UpdateLayer{*layers[firstIndex], *merged, firstIndex});
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        return {};
    }

    d->setRepaintRegion(bounds);
    d->restoreHistorySelection();
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    return merged->id;
}
QPainterPath AnnotationDocument::selectionPath() const
{
    if (hasMultipleSelection()) {
        QPainterPath path;
        path.addRect(selectionBounds());
        return path;
    }
    return d->selectedItemWrapper->mousePath();
}

void AnnotationDocument::selectLayer(LayerId id)
{
    commitSelectionTransform();
    d->setSelection(id ? SelectionState{{id}, id} : SelectionState{});
}

bool AnnotationDocument::beginSelectionTransform()
{
    if (d->selectedIds.isEmpty()) {
        return false;
    }
    if (d->transformActive) {
        return true;
    }
    d->selectedItemWrapper->commitChanges();
    d->transformActive = true;
    Q_EMIT transformActiveChanged();
    return true;
}

bool AnnotationDocument::transformActive() const
{
    return d->transformActive;
}

void AnnotationDocument::applySelectionTransform(const QMatrix4x4 &matrix)
{
    if (matrix.isIdentity() || d->selectedIds.isEmpty()) {
        return;
    }
    if (!d->transformActive && !beginSelectionTransform()) {
        return;
    }
    if (!hasMultipleSelection()) {
        d->selectedItemWrapper->applyTransform(matrix);
        Q_EMIT selectionGeometryChanged();
        return;
    }
    if (d->groupTempItems.isEmpty()) {
        for (const auto id : d->selectedIds) {
            if (const auto layer = d->history.layerStore().find(id)) {
                d->groupTempItems.insert(id, std::make_shared<HistoryItem>(*layer));
            }
        }
    }

    auto appliedTransform = matrix.toTransform();
    if (appliedTransform.type() != QTransform::TxTranslate) {
        const auto [ox, oy] = selectionGeometryBounds().center();
        appliedTransform *= QTransform::fromTranslate(ox, oy);
        appliedTransform.translate(-ox, -oy);
    }
    for (auto &item : d->groupTempItems) {
        d->setRepaintRegion(item->renderRect());
        if (appliedTransform.type() == QTransform::TxTranslate) {
            Traits::transformTraits(appliedTransform, item->traits());
        } else {
            auto &path = std::get<Traits::Geometry::Opt>(item->traits())->path;
            path = appliedTransform.map(path);
            Traits::reInitTraits(item->traits());
        }
        d->setRepaintRegion(item->renderRect());
    }
    Q_EMIT selectionGeometryChanged();
}

bool AnnotationDocument::commitSelectionTransform()
{
    const bool wasActive = d->transformActive;
    d->transformActive = false;
    if (wasActive) {
        Q_EMIT transformActiveChanged();
    }
    if (!hasMultipleSelection()) {
        const auto committed = d->selectedItemWrapper->commitChanges();
        if (committed) {
            Q_EMIT selectionGeometryChanged();
        }
        return committed;
    }
    if (!d->discardPendingScaffolding()) {
        return false;
    }
    if (d->groupTempItems.isEmpty()) {
        return false;
    }

    const bool wasModified = d->history.isModified();
    const auto selection = d->selectionState();
    HistoryTransaction transaction;
    transaction.selectionBefore = selection;
    transaction.selectionAfter = selection;
    transaction.item = d->groupTempItems.value(selection.primary);
    QRectF grownRect = d->canvasRect;
    for (const auto id : d->selectedIds) {
        const auto before = d->history.layerStore().find(id);
        const auto after = d->groupTempItems.value(id);
        if (before && after && !before->propertyLocked && before->traits() != after->traits()) {
            transaction.deltas.append(UpdateLayer{*before, *after});
            grownRect = grownRect.united(Traits::geometryPath(after->traits()).boundingRect());
        }
    }
    const CanvasState grownCanvas{snapOutward(grownRect, d->imageDpr), d->canvasBackground, d->imageDpr};
    const bool growsCanvas = grownCanvas.rect != d->canvasRect && d->canAllocateCanvas(grownCanvas);
    if (growsCanvas) {
        transaction.deltas.append(ResizeCanvas{d->canvasState(), grownCanvas});
    }
    if (transaction.deltas.isEmpty()) {
        d->groupTempItems.clear();
        return false;
    }
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        d->groupTempItems.clear();
        return false;
    }
    d->setSelection(selection, false, true);
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (growsCanvas) {
        d->setCanvas(grownCanvas.rect, grownCanvas.dpr);
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    return true;
}

void AnnotationDocument::cancelSelectionTransform()
{
    if (!d->transformActive) {
        return;
    }
    for (const auto &item : std::as_const(d->groupTempItems)) {
        d->setRepaintRegion(item->renderRect());
    }
    d->groupTempItems.clear();
    d->selectedItemWrapper->d->reset();
    d->selectedItemWrapper->d->setSelectedItem(d->history.layerStore().find(d->primaryId));
    d->transformActive = false;
    Q_EMIT transformActiveChanged();
    Q_EMIT selectionGeometryChanged();
}

void AnnotationDocument::bringForward(LayerId id)
{
    const auto index = d->history.layerStore().indexOf(id);
    d->reorderLayer(id, index + 1);
}

void AnnotationDocument::sendBackward(LayerId id)
{
    const auto index = d->history.layerStore().indexOf(id);
    d->reorderLayer(id, index - 1);
}

void AnnotationDocument::bringToFront(LayerId id)
{
    d->reorderLayer(id, d->history.layerStore().size() - 1);
}

void AnnotationDocument::sendToBack(LayerId id)
{
    d->reorderLayer(id, 0);
}

bool AnnotationDocument::moveLayer(LayerId id, qsizetype destinationIndex)
{
    return d->reorderLayer(id, destinationIndex);
}

bool AnnotationDocument::isLayerLocked(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);
    if (!layer) {
        return false;
    }
    // The bottom layer is what everything else sits on, so it is always protected.
    return layer->layerLocked || d->history.layerStore().indexOf(id) == 0;
}

bool AnnotationDocument::isContentLocked(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);

    return layer && layer->contentLocked;
}
void AnnotationDocument::rasterizeLayer(LayerId id)
{
    // Rasterizing renders the layer as it currently looks, and what it currently looks like
    // includes an open transform session and any uncommitted wrapper edit. Settle both first,
    // the way merging and embedding do, or the bake is taken at stale bounds while the store
    // copy the session still points at is replaced underneath it.
    commitSelectionTransform();
    d->selectedItemWrapper->commitChanges();
    if (!d->discardPendingScaffolding()) {
        return;
    }
    const auto source = d->history.layerStore().find(id);
    const auto index = d->history.layerStore().indexOf(id);
    if (!source || index < 0 || source->kind == LayerKind::Raster || source->contentLocked || !source->visibleTraits()) {
        return;
    }

    const QRectF bounds = snapOutward(source->renderRect(), d->imageDpr);
    const QSize pixelSize(qRound(bounds.width() * d->imageDpr), qRound(bounds.height() * d->imageDpr));
    auto pixels = defaultImage(pixelSize, d->imageDpr);
    if (pixels.isNull()) {
        return;
    }
    const bool hidden = source->hidden;
    source->hidden = false;
    QPainter painter(&pixels);
    painter.translate(-bounds.topLeft());
    d->paintAnnotations(&painter, bounds.toAlignedRect(), index + 1, index);
    painter.end();
    source->hidden = hidden;

    HistoryItem rasterized = *source;
    rasterized.kind = LayerKind::Raster;
    rasterized.traits() = {};
    QPainterPath path;
    path.addRect(bounds);
    std::get<Traits::Geometry::Opt>(rasterized.traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(rasterized.traits()).emplace();
    std::get<Traits::Visual::Opt>(rasterized.traits()).emplace();
    std::get<Traits::Image::Opt>(rasterized.traits()).emplace(pixels);
    Traits::initOptTuple(rasterized.traits());

    const bool wasModified = d->history.isModified();
    HistoryTransaction transaction;
    transaction.item = std::make_shared<HistoryItem>(rasterized);
    transaction.selectionBefore = d->selectionState();
    // Rasterizing is normally the answer to "this tool needs a raster layer", so the result
    // has to end up selected: the gesture that asked for it retries against the selection, and
    // by the time the confirmation is accepted the original press has long been released.
    transaction.selectionAfter = SelectionState{{id}, id};
    transaction.deltas.append(UpdateLayer{*source, rasterized, index});
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        return;
    }
    d->setRepaintRegion(bounds);
    d->restoreHistorySelection();
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
}

bool AnnotationDocument::isPropertyLocked(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);
    return layer && layer->propertyLocked;
}

void AnnotationDocument::setLayerHidden(LayerId id, bool hidden)
{
    const auto layer = d->history.layerStore().find(id);
    if (!layer || layer->hidden == hidden) {
        return;
    }
    layer->hidden = hidden;
    d->setRepaintRegion(layer->renderRect());
    if (hidden && d->selectedIds.contains(id)) {
        auto selection = d->selectionState();
        selection.ids.removeOne(id);
        if (selection.primary == id) {
            selection.primary = selection.ids.value(0);
        }
        d->setSelection(selection);
    }
    // Visibility stays out of history deliberately, but it does decide what the document
    // renders and therefore what an export contains, so it still makes the document dirty.
    setModified();
    Q_EMIT layerVisibilityChanged(id);
}

void AnnotationDocument::setLayerLocked(LayerId id, bool locked)
{
    const auto layer = d->history.layerStore().find(id);
    if (!layer || layer->layerLocked == locked) {
        return;
    }
    if (!locked && d->history.layerStore().indexOf(id) == 0) {
        // Unlocking the bottom layer only becomes possible once something else is below it.
        return;
    }
    layer->layerLocked = locked;
    d->notifyLayerLocksChanged();
}

void AnnotationDocument::setContentLocked(LayerId id, bool locked)
{
    const auto layer = d->history.layerStore().find(id);
    if (!layer || layer->contentLocked == locked) {
        return;
    }
    layer->contentLocked = locked;
    d->notifyLayerLocksChanged();
}

void AnnotationDocument::setPropertyLocked(LayerId id, bool locked)
{
    const auto layer = d->history.layerStore().find(id);
    if (!layer || layer->propertyLocked == locked) {
        return;
    }
    layer->propertyLocked = locked;
    if (locked && d->selectedIds.contains(id)) {
        // A layer whose properties are frozen should not stay in a transform selection.
        auto selection = d->selectionState();
        selection.ids.removeOne(id);
        if (selection.primary == id) {
            selection.primary = selection.ids.isEmpty() ? 0 : selection.ids.constLast();
        }
        d->setSelection(selection);
    }
    d->notifyLayerLocksChanged();
}

void AnnotationDocumentPrivate::notifyLayerLocksChanged()
{
    Q_EMIT q->layerLocksChanged();
    // The locks also decide whether the selected layers can be merged, and both merge
    // properties are notified by selectionChanged, so the Join Selected button sitting next to
    // the lock button has to be re-evaluated here too. Without this it keeps the availability
    // and the tooltip it had before the toggle until the selection itself changes: enabled but
    // dead after locking, disabled with a stale reason after unlocking.
    Q_EMIT q->selectionChanged();
}

LayerId AnnotationDocument::createRasterLayer()
{
    if (!d->discardPendingScaffolding()) {
        return {};
    }
    auto layer = std::make_shared<HistoryItem>();
    layer->id = d->history.allocateLayerId();
    layer->kind = LayerKind::Raster;

    const bool wasModified = d->history.isModified();
    HistoryTransaction transaction;
    transaction.item = layer;
    transaction.selectionBefore = d->selectionState();
    transaction.selectionAfter = SelectionState{{layer->id}, layer->id};
    transaction.deltas.append(InsertLayer{*layer, d->history.layerStore().size()});
    const auto result = d->history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        return {};
    }
    d->restoreHistorySelection();
    Q_EMIT undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    return layer->id;
}

bool AnnotationDocumentPrivate::addItem(const HistoryItem::shared_ptr &item, const std::optional<CanvasState> &canvas)
{
    if (!discardPendingScaffolding()) {
        return false;
    }
    const auto nextCanvas = canvas ? canvas : grownCanvasForItem(*item);
    if (nextCanvas && !canAllocateCanvas(*nextCanvas)) {
        return false;
    }

    const auto wasModified = history.isModified();
    const auto result = history.push(item, nextCanvas);
    if (!result.undoListChanged) {
        return false;
    }
    if (nextCanvas) {
        canvasBackground = nextCanvas->background;
        setCanvas(nextCanvas->rect, nextCanvas->dpr);
    }
    Q_EMIT q->undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT q->redoStackDepthChanged();
    }
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
    return true;
}
bool AnnotationDocumentPrivate::reorderLayer(LayerId id, qsizetype index)
{
    if (!discardPendingScaffolding()) {
        return false;
    }
    const bool wasModified = history.isModified();
    const auto result = history.reorderLayer(id, index);
    if (!result.undoListChanged) {
        return false;
    }
    setRepaintRegion(AnnotationDocument::RepaintType::Annotations);
    Q_EMIT q->undoStackDepthChanged();
    Q_EMIT q->selectionChanged();
    if (result.redoListChanged) {
        Q_EMIT q->redoStackDepthChanged();
    }
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
    return true;
}

void AnnotationDocumentPrivate::setRepaintRegion(const QRectF &rect, AnnotationDocument::RepaintTypes types)
{
    if (rect.isNull() || !canvasRect.intersects(transform.mapRect(rect))) {
        // No point in trying to transform or add to the region if not in the canvas rect.
        return;
    }
    // HACK: workaround not always repainting everywhere it should with fractional scaling.
    auto biggerRect = rect.normalized().adjusted(-1, -1, 0, 0).toAlignedRect();
    /* QRegion has a QRect overload for operator+=, but not for operator|=.
     *
     * `region += rect` is not the same as `region = region.united(rect)`. It will try to add the
     * rect directly instead of making a copy of itself with the rect added.
     *
     * QRegion only works with ints, so we need to convert the rect to image coordinates or ensure
     * The region contains a bit more than the rect with toAlignedRect.
     * We normalize the rect because operator+= will no-op if `rect.isEmpty()`.
     * `QRectF::isEmpty()` is true when the size is 0 or negative.
     */
    if (!canvasRect.intersects(transform.mapRect(biggerRect))) {
        // No point in trying to transform or add to the region if true.
        return;
    }
    const bool emitRepaintNeeded = repaintRegion.isEmpty() || lastRepaintTypes != types;
    repaintRegion += biggerRect;
    lastRepaintTypes = types;
    if (emitRepaintNeeded) {
        Q_EMIT q->repaintNeeded(lastRepaintTypes);
    }
}

void AnnotationDocumentPrivate::setRepaintRegion(AnnotationDocument::RepaintTypes types)
{
    const bool emitRepaintNeeded = repaintRegion.isEmpty() || lastRepaintTypes != types;
    repaintRegion = invertedTransform.mapRect(canvasRect).toAlignedRect();
    lastRepaintTypes = types;
    if (emitRepaintNeeded) {
        Q_EMIT q->repaintNeeded(lastRepaintTypes);
    }
}

//////////////////////////

SelectedItemWrapper::SelectedItemWrapper(AnnotationDocument *document)
    : QObject(document)
    , d(std::make_unique<SelectedItemWrapperPrivate>(this, document))
{
}

SelectedItemWrapper::~SelectedItemWrapper() = default;

void SelectedItemWrapperPrivate::setSelectedItem(const HistoryItem::const_shared_ptr &historyItem)
{
    if ((selectedItem.lock() == historyItem && !pendingNotification) //
        || (historyItem && !Traits::canBeVisible(historyItem->traits()))) {
        return;
    }

    selectedItem = historyItem;
    if (historyItem) {
        auto &temp = document->d->tempItem;
        temp = std::make_shared<HistoryItem>(*historyItem);
        options.setFlag(AnnotationTool::StrokeOption, //
                        std::get<Traits::Stroke::Opt>(temp->traits()).has_value());

        auto &fill = std::get<Traits::Fill::Opt>(temp->traits());
        options.setFlag(AnnotationTool::FillOption, //
                        fill.has_value() && fill->index() == Traits::Fill::Brush);
        options.setFlag(AnnotationTool::StrengthOption, //
                        fill.has_value()
                            && (fill->index() == Traits::Fill::Blur //
                                || fill->index() == Traits::Fill::Pixelate));

        auto &text = std::get<Traits::Text::Opt>(temp->traits());
        options.setFlag(AnnotationTool::FontOption, text.has_value());
        options.setFlag(AnnotationTool::TextOption, //
                        text && text->index() == Traits::Text::String);
        options.setFlag(AnnotationTool::NumberOption, //
                        text && text->index() == Traits::Text::Number);

        options.setFlag(AnnotationTool::ShadowOption, //
                        std::get<Traits::Shadow::Opt>(temp->traits()).has_value());
        transform = {};
    } else {
        reset();
    }
    // All bindings using the selectedItem property, and every wrapper property describing the
    // item it holds, should be re-evaluated when these are emitted. This is also the delivery
    // of whatever reset() cleared without notifying.
    pendingNotification = false;
    Q_EMIT q->selectedItemChanged();
    Q_EMIT document->selectedItemWrapperChanged();
}

void SelectedItemWrapper::applyTransform(const QMatrix4x4 &matrix)
{
    auto selectedItem = d->selectedItem.lock();
    auto &temp = d->document->d->tempItem;
    if (!selectedItem || !temp || matrix.isIdentity()) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    auto appliedTransform = matrix.toTransform();
    if (appliedTransform.type() == QTransform::TxTranslate) {
        // This is less expensive since we don't regenerate stroke or mousePath when translating.
        Traits::transformTraits(appliedTransform, temp->traits());
    } else {
        auto &path = std::get<Traits::Geometry::Opt>(temp->traits())->path;
        const auto [ox, oy] = path.boundingRect().center();
        appliedTransform *= QTransform::fromTranslate(ox, oy);
        appliedTransform.translate(-ox, -oy);
        path = appliedTransform.map(path);
        Traits::reInitTraits(temp->traits());
    }
    // NOTE: the order of arguments for operator* is important.
    // With a different order, the wrong scale/shear would be applied to translations.
    d->transform = d->transform * matrix;
    d->transform.optimize();
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT transformChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    Q_EMIT d->document->selectionGeometryChanged();
}

bool SelectedItemWrapper::commitChanges()
{
    auto selectedItem = d->selectedItem.lock();
    auto &temp = d->document->d->tempItem;
    if (!selectedItem || !temp || !temp->isValid() //
        || temp->traits() == selectedItem->traits()) {
        return false;
    }

    const auto pendingItem = d->document->d->history.pendingItem();
    if (selectedItem == pendingItem) {
        const bool wasModified = d->document->isModified();
        d->document->d->setRepaintRegion(selectedItem->renderRect());
        *pendingItem = *temp;
        d->document->d->setRepaintRegion(pendingItem->renderRect());
        const auto result = d->document->d->history.finishPendingLayer();
        if (!result.undoListChanged) {
            return false;
        }
        d->reset();
        d->setSelectedItem(pendingItem);
        Q_EMIT d->document->undoStackDepthChanged();
        if (result.redoListChanged) {
            Q_EMIT d->document->redoStackDepthChanged();
        }
        if (wasModified != d->document->isModified()) {
            Q_EMIT d->document->modifiedChanged();
        }
        return true;
    }

    if (!selectedItem->isValid() && selectedItem == d->document->d->history.currentItem()) {
        auto wasModified = d->document->isModified();
        auto result = d->document->d->history.pop();
        if (result.redoListChanged) {
            Q_EMIT d->document->redoStackDepthChanged();
        }
        if (!wasModified) {
            Q_EMIT d->document->modifiedChanged();
        }
    }
    if (!d->document->d->addItem(temp)) {
        d->reset();
        d->setSelectedItem(selectedItem);
        return false;
    }
    d->setSelectedItem(d->document->d->history.layerStore().find(temp->id));
    return true;
}

bool SelectedItemWrapperPrivate::reset()
{
    auto &temp = document->d->tempItem;
    if (!q->hasSelection() && options == AnnotationTool::NoOptions) {
        return {};
    }
    bool selectionChanged = false;
    auto selectedItem = this->selectedItem.lock();
    if (selectedItem) {
        selectionChanged = true;
        document->d->setRepaintRegion(selectedItem->renderRect());
    }
    if (temp) {
        document->d->setRepaintRegion(temp->renderRect());
    }
    temp.reset();
    this->selectedItem.reset();
    options = AnnotationTool::NoOptions;
    transform = {};
    // Not emitting selectedItemWrapperChanged: the caller puts the next selection in place
    // first. The flag makes sure setSelectedItem() still notifies when that next selection is
    // nothing at all, which is what a deselect looks like from here.
    pendingNotification = true;
    return selectionChanged;
}

bool SelectedItemWrapper::hasSelection() const
{
    return !d->selectedItem.expired() && d->document->d->tempItem;
}

bool SelectedItemWrapper::isImage() const
{
    // Both imported images and burned-in raster layers are pixel content.
    return d->document->d->tempItem && std::get<Traits::Image::Opt>(d->document->d->tempItem->traits()).has_value();
}

AnnotationTool::Options SelectedItemWrapper::options() const
{
    return d->options;
}

int SelectedItemWrapper::strokeWidth() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp) {
        return 0;
    }
    auto &stroke = std::get<Traits::Stroke::Opt>(temp->traits());
    return stroke->pen.widthF();
}

void SelectedItemWrapper::setStrokeWidth(int width)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp) {
        return;
    }
    auto &stroke = std::get<Traits::Stroke::Opt>(temp->traits());
    if (stroke->pen.widthF() == width) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    stroke->pen.setWidthF(width);
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT strokeWidthChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    // The dashed outline and the transform handles are driven by the document's selection
    // geometry, which just moved with the item's extent.
    Q_EMIT d->document->selectionGeometryChanged();
}

QColor SelectedItemWrapper::strokeColor() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp) {
        return {};
    }
    auto &stroke = std::get<Traits::Stroke::Opt>(temp->traits());
    return stroke->pen.color();
}

void SelectedItemWrapper::setStrokeColor(const QColor &color)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp) {
        return;
    }
    auto &stroke = std::get<Traits::Stroke::Opt>(temp->traits());
    if (stroke->pen.color() == color) {
        return;
    }
    stroke->pen.setColor(color);
    Q_EMIT strokeColorChanged();
    d->document->d->setRepaintRegion(temp->renderRect());
}

QColor SelectedItemWrapper::fillColor() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FillOption) || !temp) {
        return {};
    }
    auto &fill = std::get<Traits::Fill::Opt>(temp->traits()).value();
    auto &brush = std::get<Traits::Fill::Brush>(fill);
    return brush.color();
}

void SelectedItemWrapper::setFillColor(const QColor &color)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FillOption) || !temp) {
        return;
    }
    auto &fill = std::get<Traits::Fill::Opt>(temp->traits()).value();
    auto &brush = std::get<Traits::Fill::Brush>(fill);
    if (brush.color() == color) {
        return;
    }
    brush = color;
    Q_EMIT fillColorChanged();
    d->document->d->setRepaintRegion(temp->renderRect());
}

qreal SelectedItemWrapper::strength() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrengthOption) || !temp) {
        return {};
    }
    auto &fill = std::get<Traits::Fill::Opt>(temp->traits()).value();
    if (auto blur = std::get_if<Traits::Fill::Blur>(&fill)) {
        return blur->strength();
    } else if (auto pixelate = std::get_if<Traits::Fill::Pixelate>(&fill)) {
        return pixelate->strength();
    }
    return 0;
}

void SelectedItemWrapper::setStrength(qreal strength)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::StrengthOption) || !temp) {
        return;
    }
    auto &fill = std::get<Traits::Fill::Opt>(temp->traits()).value();
    if (auto blur = std::get_if<Traits::Fill::Blur>(&fill); blur && blur->strength() != strength) {
        blur->setStrength(strength);
        Q_EMIT strengthChanged();
        d->document->d->setRepaintRegion(temp->renderRect());
    } else if (auto pixelate = std::get_if<Traits::Fill::Pixelate>(&fill); pixelate && pixelate->strength() != strength) {
        pixelate->setStrength(strength);
        Q_EMIT strengthChanged();
        d->document->d->setRepaintRegion(temp->renderRect());
    }
}

QFont SelectedItemWrapper::font() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp) {
        return {};
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    return text->font;
}

void SelectedItemWrapper::setFont(const QFont &font)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp) {
        return;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    if (text->font == font) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    text->font = font;
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT fontChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    Q_EMIT d->document->selectionGeometryChanged();
}

QColor SelectedItemWrapper::fontColor() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp) {
        return {};
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    return text->brush.color();
}

void SelectedItemWrapper::setFontColor(const QColor &color)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp) {
        return;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    if (text->brush.color() == color) {
        return;
    }
    text->brush = color;
    Q_EMIT fontColorChanged();
    d->document->d->setRepaintRegion(temp->renderRect());
}

int SelectedItemWrapper::number() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::NumberOption) || !temp) {
        return 0;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    const auto *number = std::get_if<Traits::Text::Number>(&text.value());
    return number ? *number : 0;
}

void SelectedItemWrapper::setNumber(int number)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::NumberOption) || !temp) {
        return;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    const auto *oldNumber = std::get_if<Traits::Text::Number>(&text.value());
    if (!oldNumber || *oldNumber == number) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    text.value().emplace<Traits::Text::Number>(number);
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT numberChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    Q_EMIT d->document->selectionGeometryChanged();
}

QString SelectedItemWrapper::text() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::TextOption) || !temp) {
        return {};
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    const auto *string = std::get_if<Traits::Text::String>(&text.value());
    return string ? *string : QString{};
}

void SelectedItemWrapper::setText(const QString &string)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::TextOption) || !temp) {
        return;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    const auto *oldString = std::get_if<Traits::Text::String>(&text.value());
    if (!oldString || *oldString == string) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    text.value().emplace<Traits::Text::String>(string);
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT textChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    Q_EMIT d->document->selectionGeometryChanged();
}

bool SelectedItemWrapper::hasShadow() const
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::ShadowOption) || !temp) {
        return false;
    }
    auto &shadow = std::get<Traits::Shadow::Opt>(temp->traits());
    return shadow ? shadow->enabled : false;
}

void SelectedItemWrapper::setShadow(bool enabled)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::ShadowOption) || !temp) {
        return;
    }
    auto &shadow = std::get<Traits::Shadow::Opt>(temp->traits());
    if (shadow->enabled == enabled) {
        return;
    }
    d->document->d->setRepaintRegion(temp->renderRect());
    shadow->enabled = enabled;
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT shadowChanged();
}

QPainterPath SelectedItemWrapper::geometryPath() const
{
    auto &temp = d->document->d->tempItem;
    if (!hasSelection()) {
        return {};
    }
    return Traits::geometryPath(temp->traits());
}

QPainterPath SelectedItemWrapper::mousePath() const
{
    auto &temp = d->document->d->tempItem;
    if (!hasSelection()) {
        return {};
    }
    return Traits::interactivePath(temp->traits());
}

QMatrix4x4 SelectedItemWrapper::transform() const
{
    return d->transform;
}

QDebug operator<<(QDebug debug, const SelectedItemWrapper *wrapper)
{
    QDebugStateSaver stateSaver(debug);
    debug.nospace();
    debug << "SelectedItemWrapper(";
    if (!wrapper) {
        return debug << "0x0)";
    }
    debug << (const void *)wrapper;
    // debug << ",\n  selectedItem=" << wrapper->d->selectedItem().lock().get();
    debug << ')';
    return debug;
}

#include <moc_annotationdocument.cpp>
