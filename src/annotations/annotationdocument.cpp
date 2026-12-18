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
#include <QRegularExpression>
#include <QScreen>
#include <QVarLengthArray>
#include <algorithm>
#include <cmath>
#include <limits>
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
    // Floating-point noise far below a device pixel is not content: an edge computed as
    // 40.000000000001 must not grow the canvas by a whole pixel.
    constexpr qreal noise = 1e-6;
    const qreal left = std::floor(rect.left() * dpr + noise) / dpr;
    const qreal top = std::floor(rect.top() * dpr + noise) / dpr;
    const qreal right = std::ceil(rect.right() * dpr - noise) / dpr;
    const qreal bottom = std::ceil(rect.bottom() * dpr - noise) / dpr;
    return QRectF(QPointF(left, top), QPointF(right, bottom));
}

// The canvas grown to contain bounds. A canvas that already contains them is kept exactly,
// fractional edges and all (a rotated document has them), so content that fits never resizes it.
QRectF growCanvas(const QRectF &canvas, const QRectF &bounds, qreal dpr)
{
    constexpr qreal noise = 1e-6;
    if (canvas.adjusted(-noise, -noise, noise, noise).contains(bounds)) {
        return canvas;
    }
    return snapOutward(canvas.united(bounds), dpr);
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
        // Switching tool ends whatever the previous tool was doing: a gesture whose release has
        // not arrived yet finishes under the plan it began with, a transform session commits, and
        // an empty text box, which only the text tool could fill, is dropped.
        if (d->creationInProgress) {
            finishItem();
        }
        if (d->transformActive) {
            commitSelectionTransform();
        }
        d->runDeferredJoin();
        d->discardPendingScaffolding();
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

bool AnnotationDocument::strokesAsLayers() const
{
    return d->strokesAsLayers;
}

void AnnotationDocument::setStrokesAsLayers(bool enabled)
{
    if (d->strokesAsLayers == enabled) {
        return;
    }
    d->strokesAsLayers = enabled;
    Q_EMIT strokesAsLayersChanged();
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

std::optional<AnnotationDocumentPrivate::PreparedCanvas> AnnotationDocumentPrivate::prepareCanvas(const CanvasState &state) const
{
    if (state.rect.isEmpty() || state.dpr <= 0) {
        return std::nullopt;
    }
    const QSize size = (state.rect.size() * state.dpr).toSize();
    PreparedCanvas prepared{state, defaultImage(size, state.dpr), defaultImage(size, state.dpr)};
    if (prepared.background.isNull() || prepared.annotations.isNull()) {
        return std::nullopt;
    }
    prepared.background.fill(state.background);
    return prepared;
}

void AnnotationDocumentPrivate::applyCanvas(PreparedCanvas prepared, const std::optional<QMatrix4x4> &newTransform)
{
    const auto &rect = prepared.state.rect;
    const auto dpr = prepared.state.dpr;
    const bool posChanged = canvasRect.topLeft() != rect.topLeft();
    const bool sizeChanged = canvasRect.size() != rect.size();
    const bool dprChanged = imageDpr != dpr;
    const bool transformChanged = newTransform && *newTransform != transform;
    const bool backgroundChanged = canvasBackground != prepared.state.background;
    canvasRect = rect;
    imageDpr = dpr;
    imageSize = prepared.background.size();
    canvasBackground = prepared.state.background;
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
    }
    backgroundImage = std::move(prepared.background);
    annotationsImage = std::move(prepared.annotations);
    ++backdropRevision;
    if (posChanged || sizeChanged) {
        Q_EMIT q->canvasRectChanged();
    }
    if (dprChanged) {
        Q_EMIT q->imageDprChanged();
    }
    if (sizeChanged || dprChanged) {
        Q_EMIT q->imageSizeChanged();
    }
    if (transformChanged || posChanged) {
        Q_EMIT q->transformChanged();
    }
    if (backgroundChanged) {
        Q_EMIT q->canvasBackgroundChanged();
    }
    // Unconditionally repaint the whole canvas area; annotationsImage() paints it lazily. When
    // this emits, it is the announcement of the edit that changed the canvas.
    canvasAnnounced = repaintRegion.isEmpty() || lastRepaintTypes != AnnotationDocument::RepaintType::All;
    setRepaintRegion();
}

bool AnnotationDocumentPrivate::dropUncommittedState()
{
    const bool sessionChanged = transformActive || placementActive;
    creationInProgress = false;
    creationPlan = {};
    // An eraser stroke in progress is never a layer: it simply ends (D26).
    eraserStroke.reset();
    deferredJoinId = 0;
    groupTempItems.clear();
    transformActive = false;
    placementActive = false;
    moveActive = false;
    // Nothing open is recorded: the wrapper's preview goes with it, and the whole canvas is
    // repainted by the caller, so the reset is not announced separately.
    selectedItemWrapper->d->reset(false);
    return sessionChanged;
}

void AnnotationDocumentPrivate::resetCanvas()
{
    const bool rectChanged = !canvasRect.isNull();
    const bool sizeChanged = !imageSize.isEmpty();
    const bool transformChanged = !transform.isIdentity() || !renderTransform.isIdentity();
    canvasRect = {};
    imageSize = {0, 0};
    transform = {};
    invertedTransform = {};
    renderTransform = {};
    inputTransform = {};
    backgroundImage = {};
    annotationsImage = {};
    repaintRegion = {};
    ++backdropRevision;
    if (rectChanged) {
        Q_EMIT q->canvasRectChanged();
    }
    if (sizeChanged) {
        Q_EMIT q->imageSizeChanged();
    }
    if (transformChanged) {
        Q_EMIT q->transformChanged();
    }
    Q_EMIT q->repaintNeeded(AnnotationDocument::RepaintType::All);
}

CanvasState AnnotationDocumentPrivate::canvasState() const
{
    return {canvasRect, canvasBackground, imageDpr};
}

std::optional<CanvasState> AnnotationDocumentPrivate::grownCanvasForItem(const HistoryItem &item) const
{
    // Pushing anything past an edge grows the canvas, the way ksnip does it. The rendered bounds
    // count, so a stroke or shadow hanging over the edge is not clipped off.
    // A document without a canvas yet has no edge to push past.
    if (canvasRect.isEmpty() || !Traits::canBeVisible(item.traits()) || item.renderRect().isEmpty()) {
        return std::nullopt;
    }
    // The canvas rect lives in transformed (rendered) coordinates; layers do not. The canvas
    // shown may already be grown by the session this item comes from (D34), so the result is
    // judged against the committed canvas, which is what the recorded edit has to grow.
    const auto &committed = history.canvasState();
    const auto grownRect = growCanvas(committed.rect, transform.mapRect(item.renderRect()), imageDpr);
    if (grownRect == committed.rect) {
        return std::nullopt;
    }
    return CanvasState{grownRect, committed.background, committed.dpr};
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
    baseId = layer->id;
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

bool AnnotationDocument::setBaseImage(const QImage &image)
{
    // The base image is an ordinary layer sitting on the canvas, so replacing it means replacing
    // the document: canvas geometry plus a fresh layer stack. Everything that can fail is checked
    // before the old document is touched.
    if (image.isNull()) {
        return false;
    }
    const auto rect = deviceIndependentRect(image);
    auto prepared = d->prepareCanvas({rect, d->canvasBackground, image.devicePixelRatio()});
    if (!prepared) {
        return false;
    }
    const auto depthsBefore = std::pair{d->history.undoDepth(), d->history.redoDepth()};
    const bool wasModified = d->history.isModified();
    Q_EMIT layersAboutToReset();
    const bool sessionChanged = d->dropUncommittedState();
    d->history.clearLists();
    d->historyBaseTransform = {};
    d->setSelection({}, true, true);
    // The new base goes in before the canvas is applied, so the one announcement of the
    // replacement (from the canvas change, or below when that was coalesced) already shows it
    // to observers that sample it, such as the viewport's void tone.
    d->insertBaseLayer(image, rect);
    d->applyCanvas(std::move(*prepared), QMatrix4x4{});
    d->history.setCanvasState(d->canvasState());
    d->repaintAfterEdit(RepaintType::All);
    Q_EMIT layersReset();
    if (sessionChanged) {
        Q_EMIT transformActiveChanged();
    }
    if (depthsBefore.first != d->history.undoDepth()) {
        Q_EMIT undoStackDepthChanged();
    }
    if (depthsBefore.second != d->history.redoDepth()) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    return true;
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
    // Before there is a canvas, the colour is a setting for the document about to be created.
    if (d->canvasRect.isEmpty()) {
        d->canvasBackground = background;
        d->history.setCanvasState(d->canvasState());
        Q_EMIT canvasBackgroundChanged();
        return;
    }
    // On a real canvas it changes exported pixels, so it is an undoable edit. Anything still open
    // is recorded first, under the background it was made on.
    if (!d->settleOpenEdits()) {
        return;
    }
    auto after = d->canvasState();
    after.background = background;
    HistoryTransaction transaction;
    transaction.selectionBefore = d->selectionState();
    transaction.selectionAfter = transaction.selectionBefore;
    transaction.deltas.append(ResizeCanvas{d->canvasState(), after});
    d->commitTransaction(std::move(transaction));
}

bool AnnotationDocument::setBaseImage(const QString &path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const auto image = reader.read();
    if (image.isNull()) {
        qWarning() << "AnnotationDocument: cannot load" << path << reader.errorString();
        return false;
    }
    return setBaseImage(image);
}

bool AnnotationDocument::setBaseImage(const QUrl &localFile)
{
    // QImage can only read local files; anything else is refused rather than clearing the document.
    if (!localFile.isLocalFile()) {
        qWarning() << "AnnotationDocument: not a local file" << localFile;
        return false;
    }
    return setBaseImage(localFile.toLocalFile());
}

void AnnotationDocument::cropCanvas(const QRectF &cropRect)
{
    if (cropRect.isEmpty() || !d->settleOpenEdits()) {
        return;
    }
    resizeCanvas(cropRect.translated(d->canvasRect.topLeft()).intersected(d->canvasRect));
}

bool AnnotationDocument::resizeCanvas(const QRectF &rect)
{
    // An open placement may still grow the canvas; settle it before comparing against it.
    if (rect.isEmpty() || !d->settleOpenEdits()) {
        return false;
    }
    const CanvasState state{snapOutward(rect, d->imageDpr), d->canvasBackground, d->imageDpr};
    if (state.rect == d->canvasRect) {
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

void AnnotationDocument::applyTransform(const QMatrix4x4 &matrix)
{
    // The new canvas is derived from the current one, so anything that can still grow it (an
    // open placement) is settled first.
    if (matrix.isIdentity() || !d->settleOpenEdits()) {
        return;
    }
    auto newItem = std::make_shared<HistoryItem>();
    // NOTE: the order of arguments for operator* is important.
    // With a different order, the wrong scale/shear would be applied to translations.
    auto &transform = std::get<Traits::Meta::Transform::Opt>(newItem->traits()).emplace(d->transform * matrix);
    const auto diffTransform = d->invertedTransform * transform;
    const CanvasState state{diffTransform.mapRect(d->canvasRect), d->canvasBackground, d->imageDpr};
    d->addItem(newItem, state, transform.matrix);
}

void AnnotationDocument::clearAnnotations()
{
    // Everything above the base image goes; the base itself, with its id and locks, stays.
    const auto base = d->history.layerStore().find(d->baseId);
    const auto keptBase = base ? std::make_shared<HistoryItem>(*base) : nullptr;
    const bool wasModified = d->history.isModified();
    const auto depthsBefore = std::pair{d->history.undoDepth(), d->history.redoDepth()};
    // Growth a placement or transform showed was never recorded (D34): the cleared history
    // starts from the committed canvas, not from the preview.
    const auto committedCanvas = d->history.canvasState();
    Q_EMIT layersAboutToReset();
    const bool sessionChanged = d->dropUncommittedState();
    d->history.clearLists();
    // The canvas keeps its orientation; undoing a later rotation has to come back to it.
    d->historyBaseTransform = d->transform;
    d->history.setCanvasState(committedCanvas);
    if (keptBase) {
        d->history.layerStore().insert(0, keptBase);
    }
    // Put the shown canvas back only once the stack is rebuilt, so a canvas change announces
    // the cleared document once and the repaint below is not a second announcement.
    d->showCommittedCanvas();
    d->tool->resetNumber();
    d->setSelection({}, true, true);
    Q_EMIT layersReset();
    if (sessionChanged) {
        Q_EMIT transformActiveChanged();
    }
    if (depthsBefore.first != d->history.undoDepth()) {
        Q_EMIT undoStackDepthChanged();
    }
    if (depthsBefore.second != d->history.redoDepth()) {
        Q_EMIT redoStackDepthChanged();
    }
    if (wasModified != d->history.isModified()) {
        Q_EMIT modifiedChanged();
    }
    d->repaintAfterEdit(RepaintType::Annotations);
}

void AnnotationDocument::clear()
{
    clearAnnotations();
    Q_EMIT layersAboutToReset();
    d->history.clearLists();
    d->historyBaseTransform = {};
    d->baseId = 0;
    d->resetCanvas();
    // An empty document has no image whose pixel ratio it could inherit.
    if (std::exchange(d->imageDpr, 1) != 1) {
        Q_EMIT imageDprChanged();
    }
    d->history.setCanvasState(d->canvasState());
    Q_EMIT layersReset();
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

void AnnotationDocumentPrivate::paintAnnotations(QPainter *painter, const QRegion &region, qsizetype endLayer, qsizetype startLayer, bool committed) const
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

    const auto renderedLayer = [this, committed](const HistoryItem::const_shared_ptr &layer) {
        return this->renderedLayer(layer, committed);
    };

    // A highlight composition mode multiplies against whatever is already in the buffer, so the
    // backdrop has to be there before the span is painted. Painting the whole document puts the
    // layers below into the same buffer itself and only needs the canvas colour; painting a span
    // needs the real composite beneath it. The backdrop is clipped to the highlighter strokes
    // themselves: anywhere else, a baked span must stay transparent so that it never covers what
    // lies under it with a stale copy.
    QPainterPath footprint;
    for (qsizetype index = startLayer; index < endLayer; ++index) {
        const auto rendered = renderedLayer(layers[index]);
        if (!rendered || layers[index]->hidden || !rendered->visibleTraits() || !std::get<Traits::Highlight::Opt>(rendered->traits())) {
            continue;
        }
        if (const auto &stroke = std::get<Traits::Stroke::Opt>(rendered->traits()); stroke && region.intersects(rendered->renderRect().toAlignedRect())) {
            footprint |= stroke->path;
        }
    }
    if (!footprint.isEmpty()) {
        const QImage backdrop = startLayer > 0 ? rangeImage(startLayer, committed) : q->canvasBackgroundImage();
        if (!backdrop.isNull()) {
            painter->save();
            painter->setClipRegion(region);
            painter->setClipPath(footprint, Qt::IntersectClip);
            // The backdrop covers the canvas area, so it is drawn through the inverse of the
            // render transform, back into the document coordinates the caller's transform expects.
            painter->setTransform(renderTransform.inverted().toTransform(), true);
            painter->setRenderHint(QPainter::SmoothPixmapTransform, fmod(imageDpr, 1) != 0);
            painter->drawImage(QPointF{0, 0}, backdrop);
            painter->restore();
        }
    }

    // An effect tile is cut from the rendered backdrop, in rendered orientation. Drawing it back
    // through the inverse of the render transform puts every backdrop pixel where it came from,
    // whether the caller paints rendered (the canvas) or untransformed (a bake) coordinates.
    const auto drawEffectTile = [this, painter](const QImage &image, const QRectF &rect, bool smooth) {
        painter->save();
        painter->setClipRect(rect, Qt::IntersectClip);
        painter->setTransform(renderTransform.inverted().toTransform(), true);
        painter->setRenderHint(QPainter::SmoothPixmapTransform, smooth);
        painter->drawImage(renderTransform.mapRect(rect), image);
        painter->restore();
    };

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

        const auto &geometry = std::get<Traits::Geometry::Opt>(rendered->traits());
        auto &fillOpt = std::get<Traits::Fill::Opt>(rendered->traits());
        const auto &shadow = std::get<Traits::Shadow::Opt>(rendered->traits());
        const auto &stroke = std::get<Traits::Stroke::Opt>(rendered->traits());
        const auto &text = std::get<Traits::Text::Opt>(rendered->traits());
        const auto drawForeground = [&](QPainter *target) {
            if (stroke) {
                target->setBrush(stroke->pen.brush());
                target->drawPath(stroke->path);
            }
            if (text) {
                target->save();
                target->setBrush(Qt::NoBrush);
                target->setPen(text->brush.color());
                target->setFont(text->font);
                target->setTransform(text->transform, true);
                Traits::drawText(target, *text);
                target->restore();
            }
        };
        // Composite an ordinary multi-pass shape once, both live and when baking a
        // join. Rounding shadow, fill and stroke separately against a screenshot
        // can produce a colour no 8-bit raster can reproduce at the same alpha.
        // Effects and highlighters must still see their actual backdrop.
        const bool brush = fillOpt && fillOpt->index() == Traits::Fill::Brush;
        const bool hasShadow = shadow && shadow->enabled;
        if (!highlight && !std::get<Traits::Image::Opt>(rendered->traits()) && (!fillOpt || brush)
            && (hasShadow || (brush && (stroke || text)) || (stroke && text))
            && renderTransform.toTransform().type() <= QTransform::TxTranslate) {
            const auto bounds = snapOutward(visual->rect.intersected(region.boundingRect()), imageDpr);
            auto layer = defaultImage((bounds.size() * imageDpr).toSize(), imageDpr);
            if (!layer.isNull()) {
                QPainter shape(&layer);
                shape.translate(-bounds.topLeft());
                shape.setRenderHints({QPainter::Antialiasing, QPainter::TextAntialiasing, QPainter::SmoothPixmapTransform});
                shape.setPen(Qt::NoPen);
                if (hasShadow) {
                    shape.drawImage(visual->rect.topLeft(), Utils::shapeShadow(rendered->traits(), imageDpr));
                }
                if (brush) {
                    shape.setBrush(std::get<Traits::Fill::Brush>(*fillOpt));
                    shape.drawPath(geometry->path);
                }
                drawForeground(&shape);
                shape.end();
                painter->drawImage(bounds.topLeft(), layer);
                continue;
            }
        }
        if (hasShadow) {
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            const auto shadowImage = Utils::shapeShadow(rendered->traits(), imageDpr);
            if (!shadowImage.isNull()) {
                painter->drawImage(visual->rect.topLeft(), shadowImage);
            }
        }

        // The effect cache is valid for one backdrop: the document revision, the layer's place in
        // the stack and whether previews take part all decide what lies underneath it.
        const quint64 effectKey = (backdropRevision << 20) ^ (quint64(index) << 1) ^ quint64(committed);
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
                if (!committed && eraserStroke && creationInProgress && creationPlan.targetId == layers[index]->id) {
                    // The eraser being drawn shows as a hole in its own target and nowhere else.
                    QPainterPath kept;
                    kept.addRect(geometry->path.boundingRect());
                    painter->setClipPath(kept.subtracted(std::get<Traits::Stroke::Opt>(eraserStroke->traits())->path), Qt::IntersectClip);
                }
                painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
                painter->setTransform(mapping, true);
                painter->drawImage(sourceRect, image->pixels, image->pixels.rect());
                painter->restore();
            }
        }
        if (fillOpt) {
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
                    [this, index, committed] {
                        return rangeImage(index, committed);
                    },
                    renderTransform.mapRect(rect),
                    imageDpr,
                    effectKey);
                drawEffectTile(image, rect, true);
                break;
            }
            case Traits::Fill::Pixelate: {
                auto &pixelate = std::get<Traits::Fill::Pixelate>(fill);
                const auto &rect = geometry->path.boundingRect();
                const auto image = pixelate.image(
                    [this, index, committed] {
                        return rangeImage(index, committed);
                    },
                    renderTransform.mapRect(rect),
                    imageDpr,
                    effectKey);
                drawEffectTile(image, rect, false);
                break;
            }
            default:
                break;
            }
        }
        drawForeground(painter);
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
    if (d->transformActive || d->placementActive || !d->groupTempItems.isEmpty()) {
        // A cancelable preview is not part of the document yet, so an export taken in the middle
        // of one must not contain it, nor the canvas growth it has shown so far (D34).
        const auto &committed = d->history.canvasState();
        auto image = defaultImage((committed.rect.size() * committed.dpr).toSize(), committed.dpr);
        if (image.isNull()) {
            return image;
        }
        image.fill(committed.background);
        QMatrix4x4 committedTransform = d->transform;
        const auto [dx, dy] = -d->invertedTransform.map(committed.rect.topLeft());
        committedTransform.translate(dx, dy);
        QPainter painter(&image);
        painter.setTransform(committedTransform.toTransform());
        d->paintAnnotations(&painter, d->invertedTransform.mapRect(committed.rect).toAlignedRect(), -1, 0, true);
        painter.end();
        return image;
    }
    auto image = canvasBackgroundImage();
    if (image.isNull()) {
        return image;
    }
    QPainter painter(&image);
    d->paintImageView(&painter, annotationsImage());
    painter.end();
    return image;
}

bool AnnotationDocument::saveImage(const QString &path) const
{
    return renderToImage().save(path);
}

static HistoryItem::shared_ptr makeImageLayer(const QImage &image, const QRectF &targetRect)
{
    auto item = std::make_shared<HistoryItem>();
    item->kind = LayerKind::Image;
    QPainterPath path;
    path.addRect(targetRect);
    std::get<Traits::Geometry::Opt>(item->traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(item->traits()).emplace();
    std::get<Traits::Visual::Opt>(item->traits()).emplace();
    std::get<Traits::Image::Opt>(item->traits()).emplace(image);
    Traits::initOptTuple(item->traits());
    return item;
}

LayerId AnnotationDocument::insertImage(const QImage &image, const QPointF &topLeft)
{
    return insertImage(image, QRectF(topLeft, image.deviceIndependentSize()));
}

LayerId AnnotationDocument::insertImage(const QImage &image, const QRectF &targetRect)
{
    if (image.isNull() || targetRect.isEmpty()) {
        return {};
    }
    if (!d->settleOpenEdits()) {
        return {};
    }
    // Switch tool first: a tool change settles sessions, and this one is about to start.
    d->tool->setType(AnnotationTool::SelectTool);
    const auto selectionBefore = d->selectionState();
    // D29 decides where an inserted image ends up before the image itself becomes the selection.
    const auto plan =
        d->autoJoinEnabled ? d->resolvePaintTarget(false).value_or(AnnotationDocumentPrivate::PaintPlan{}) : AnnotationDocumentPrivate::PaintPlan{};

    auto item = makeImageLayer(image, targetRect);
    const auto begun = d->beginPendingLayer(item, plan);
    if (!begun) {
        return {};
    }
    d->placementSelectionBefore = selectionBefore;
    d->creationPlan = plan;
    d->setRepaintRegion(item->renderRect());
    d->setSelection({{item->id}, item->id, true}, true, true);
    d->placementActive = true;
    d->transformActive = true;
    Q_EMIT transformActiveChanged();
    return item->id;
}

bool AnnotationDocumentPrivate::acceptPlacement()
{
    if (!placementActive) {
        return true;
    }
    placementActive = false;
    transformActive = false;
    const auto pending = history.pendingItem();
    if (pending && tempItem && selectedItemWrapper->d->selectedItem.lock() == pending) {
        *pending = *tempItem;
    }
    bool placed = true;
    if (pending) {
        const auto plan = creationPlan;
        creationPlan = {};
        const auto canvas = grownCanvasForItem(*pending);
        const SelectionState after = plan.kind == PaintPlan::Layer ? SelectionState{{pending->id}, pending->id, true} : placementSelectionBefore;
        history.setSelectionState(placementSelectionBefore);
        selectedItemWrapper->d->reset();
        if (!finishPendingWithPlan(plan, canvas, after)) {
            // The placement could not be recorded (no room to grow the canvas); it is taken back.
            setSelection(placementSelectionBefore, true, true);
            placed = false;
        }
    }
    restoreCommittedCanvas();
    Q_EMIT q->transformActiveChanged();
    Q_EMIT q->selectionGeometryChanged();
    return placed;
}

void AnnotationDocumentPrivate::cancelPlacement()
{
    if (!placementActive) {
        return;
    }
    placementActive = false;
    transformActive = false;
    creationPlan = {};
    selectedItemWrapper->d->reset();
    popCurrentItem();
    restoreCommittedCanvas();
    setSelection(placementSelectionBefore, true, true);
    Q_EMIT q->transformActiveChanged();
    Q_EMIT q->selectionGeometryChanged();
}

bool AnnotationDocumentPrivate::growCanvasToPreview()
{
    if (!transformActive || canvasRect.isEmpty()) {
        return false;
    }
    QRectF bounds;
    if (!groupTempItems.isEmpty()) {
        for (const auto &item : std::as_const(groupTempItems)) {
            bounds |= transform.mapRect(item->renderRect());
        }
    } else if (tempItem) {
        bounds = transform.mapRect(tempItem->renderRect());
    }
    if (bounds.isEmpty()) {
        return false;
    }
    // Only what is shown grows, and always from the committed canvas: a preview dragged back
    // inside shrinks again, so the canvas shown is what Enter would record.
    const auto grown = growCanvas(history.canvasState().rect, bounds, imageDpr);
    if (grown == canvasRect) {
        return true;
    }
    auto prepared = prepareCanvas({grown, canvasBackground, imageDpr});
    if (!prepared) {
        return false;
    }
    applyCanvas(std::move(*prepared));
    // A preview is not an edit: the next edit still has to announce itself.
    canvasAnnounced = false;
    return true;
}

bool AnnotationDocumentPrivate::showCommittedCanvas()
{
    const auto &canvas = history.canvasState();
    if (canvas == canvasState()) {
        return true;
    }
    if (canvas.rect.isEmpty()) {
        // Back to before the first content: there is no canvas to allocate.
        canvasBackground = canvas.background;
        imageDpr = canvas.dpr;
        resetCanvas();
        return true;
    }
    auto prepared = prepareCanvas(canvas);
    if (!prepared) {
        return false;
    }
    applyCanvas(std::move(*prepared));
    return true;
}

void AnnotationDocumentPrivate::restoreCommittedCanvas()
{
    if (canvasState() != history.canvasState()) {
        showCommittedCanvas();
        canvasAnnounced = false;
    }
}

bool AnnotationDocument::growCanvasToSelection()
{
    return d->growCanvasToPreview();
}

bool AnnotationDocument::fitCanvasToLayer(LayerId id)
{
    const auto pending = d->history.pendingItem();
    if (!d->placementActive || !pending || pending->id != id) {
        return false;
    }
    return d->growCanvasToPreview();
}

bool AnnotationDocument::scaleLayerToCanvas(LayerId id)
{
    const auto pending = d->history.pendingItem();
    if (!d->placementActive || !pending || pending->id != id || !d->tempItem) {
        return false;
    }
    // Fitted to the committed canvas, so a fit shown earlier is taken back, and in rendered
    // coordinates, so a rotated document is fitted to the canvas as shown rather than to its
    // bounds in layer coordinates.
    d->restoreCommittedCanvas();
    const auto canvas = d->history.canvasState().rect;
    const auto bounds = d->transform.mapRect(Traits::geometryPathBounds(d->tempItem->traits()));
    if (bounds.isEmpty() || canvas.isEmpty()) {
        return false;
    }
    // Uniformly, and only ever down: an image that already fits keeps its pixels 1:1. One exact
    // transform from the current bounds to the fitted ones, so no rounding can leave an edge a
    // hair outside the canvas and grow it by a pixel when the placement is accepted.
    const qreal factor = std::min({1.0, canvas.width() / bounds.width(), canvas.height() / bounds.height()});
    const QSizeF size = bounds.size() * factor;
    const QPointF topLeft{std::clamp(bounds.left(), canvas.left(), std::max(canvas.left(), canvas.right() - size.width())),
                          std::clamp(bounds.top(), canvas.top(), std::max(canvas.top(), canvas.bottom() - size.height()))};
    const auto rendered =
        QTransform::fromTranslate(-bounds.left(), -bounds.top()) * QTransform::fromScale(factor, factor) * QTransform::fromTranslate(topLeft.x(), topLeft.y());
    // The same fit expressed in layer coordinates: into the rendered space, fit, and back.
    const auto toRendered = d->transform.toTransform();
    const auto fitted = toRendered * rendered * toRendered.inverted();
    if (!fitted.isIdentity()) {
        d->selectedItemWrapper->d->applyPreview(fitted, QMatrix4x4(fitted));
    }
    return true;
}

bool AnnotationDocument::placementActive() const
{
    return d->placementActive;
}

LayerId AnnotationDocument::embedImage(const QImage &image, const QRectF &targetRect)
{
    if (image.isNull() || targetRect.isEmpty()) {
        return {};
    }

    if (!d->settleOpenEdits()) {
        return {};
    }
    // Embedding is painting an image: it goes wherever a raster tool would paint (D39 → D26).
    const auto plan = d->resolvePaintTarget(true);
    if (!plan) {
        return {};
    }
    auto embedded = makeImageLayer(image, targetRect);
    Q_EMIT layersAboutToReset();
    const auto begun = d->history.beginLayer(embedded);
    Q_EMIT layersReset();
    if (!begun) {
        return {};
    }
    const auto selection = d->selectionState();
    if (!d->finishPendingWithPlan(*plan, std::nullopt, selection)) {
        return {};
    }
    return plan->kind == AnnotationDocumentPrivate::PaintPlan::Into ? plan->targetId : d->history.undoTransaction()->item->id;
}

QImage AnnotationDocumentPrivate::rangeImage(qsizetype endLayer, bool committed) const
{
    auto image = q->canvasBackgroundImage();
    if (image.isNull()) {
        return image;
    }
    QPainter painter(&image);
    painter.setTransform(renderTransform.toTransform());
    // The region is in untransformed document coordinates; the painter applies the transform.
    paintAnnotations(&painter, invertedTransform.mapRect(canvasRect).toAlignedRect(), endLayer, 0, committed);
    painter.end();
    return image;
}

bool AnnotationDocument::isCurrentItemValid() const
{
    return d->history.currentItem() && d->history.currentItem()->isValid();
}

HistoryItem::shared_ptr AnnotationDocumentPrivate::popCurrentItem()
{
    // Only an unrecorded gesture is ever dropped this way; recorded history is left to undo.
    if (!history.pendingItem()) {
        return {};
    }
    creationInProgress = false;
    const bool selected = selectedItemWrapper->d->selectedItem.lock() == history.pendingItem();
    Q_EMIT q->layersAboutToReset();
    auto item = history.discardPending();
    Q_EMIT q->layersReset();
    if (item) {
        setRepaintRegion(item->renderRect());
        if (selected || selectedIds.contains(item->id)) {
            setSelection({}, true, true);
        }
    }
    return item;
}

HistoryItem::shared_ptr AnnotationDocumentPrivate::beginPendingLayer(const HistoryItem::shared_ptr &item, const PaintPlan &plan)
{
    // The layer model counts pending layers, so the row appears here rather than at commit.
    Q_EMIT q->layersAboutToReset();
    const auto begun = history.beginLayer(item);
    if (begun && plan.kind == PaintPlan::Into) {
        // Preview the item where it will be burned in, directly above its target, so what lies
        // over it, and what an effect samples under it, match the result.
        if (const auto targetIndex = history.layerStore().indexOf(plan.targetId); targetIndex >= 0) {
            history.layerStore().reorder(begun->id, targetIndex + 1);
        }
    }
    Q_EMIT q->layersReset();
    return begun;
}

bool AnnotationDocumentPrivate::discardPendingScaffolding()
{
    acceptPlacement();
    // A gesture whose release never arrived is over once something else starts; it finishes
    // through the same plan a release would have used.
    if (creationInProgress) {
        q->finishItem();
    }
    const auto pending = history.pendingItem();
    if (!pending) {
        return true;
    }
    if (tempItem && selectedItemWrapper->d->selectedItem.lock() == pending) {
        *pending = *tempItem;
    }
    if (pending->isValid() && Traits::canBeVisible(pending->traits())) {
        // Text given content before its gesture ended is a real object: record it as it is.
        selectedItemWrapper->d->reset();
        const bool recorded = finishPendingWithPlan({PaintPlan::Layer, 0}, grownCanvasForItem(*pending), selectionState());
        if (recorded) {
            selectedItemWrapper->d->setSelectedItem(history.layerStore().find(pending->id));
        }
        return recorded;
    }
    popCurrentItem();
    return !history.pendingItem();
}

bool AnnotationDocumentPrivate::settleOpenEdits()
{
    q->commitSelectionTransform();
    commitMove();
    selectedItemWrapper->commitChanges();
    return discardPendingScaffolding();
}

bool AnnotationDocumentPrivate::contentLocked(const LayerRecord &layer) const
{
    return layer.contentLocked || layer.layerLocked;
}

bool AnnotationDocumentPrivate::propertyLocked(const LayerRecord &layer) const
{
    return layer.propertyLocked || layer.layerLocked;
}

bool AnnotationDocumentPrivate::isBase(LayerId id) const
{
    return id != 0 && id == baseId;
}

std::optional<AnnotationDocumentPrivate::PaintPlan> AnnotationDocumentPrivate::resolvePaintTarget(bool forRaster)
{
    const auto &store = history.layerStore();
    if (explicitSelection && primaryId) {
        if (const auto layer = store.find(primaryId)) {
            if (layer->hidden) {
                if (forRaster) {
                    Q_EMIT q->paintRejected(layer->id, AnnotationDocument::LayerHidden);
                }
                return forRaster ? std::nullopt : std::optional{PaintPlan{}};
            }
            if (contentLocked(*layer)) {
                if (forRaster) {
                    Q_EMIT q->paintRejected(layer->id, AnnotationDocument::LayerContentLocked);
                }
                return forRaster ? std::nullopt : std::optional{PaintPlan{}};
            }
            if (layer->kind == LayerKind::Raster || isBase(layer->id)) {
                return PaintPlan{PaintPlan::Into, layer->id};
            }
            if (forRaster) {
                Q_EMIT q->rasterizeRequired(layer->id);
                return std::nullopt;
            }
            return PaintPlan{};
        }
    }
    // Without an explicit choice, paint accumulates on the topmost layer while that is a paint
    // layer; anything else on top starts a new one.
    const auto &layers = store.layers();
    if (!layers.isEmpty()) {
        const auto &top = layers.constLast();
        if (top && top->kind == LayerKind::Raster && !top->hidden && !contentLocked(*top) && top != history.pendingItem()) {
            return PaintPlan{PaintPlan::Into, top->id};
        }
    }
    return PaintPlan{PaintPlan::NewPaintLayer, 0};
}

std::optional<AnnotationDocumentPrivate::PaintPlan> AnnotationDocumentPrivate::resolveEraseTarget()
{
    const auto &store = history.layerStore();
    if (explicitSelection && primaryId && store.find(primaryId)) {
        // An explicit choice is judged exactly as it is for paint.
        return resolvePaintTarget(true);
    }
    const auto &layers = store.layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto &layer = *it;
        if (layer && layer->kind == LayerKind::Raster && !layer->hidden && !contentLocked(*layer)) {
            return PaintPlan{PaintPlan::Into, layer->id};
        }
    }
    Q_EMIT q->paintRejected(0, AnnotationDocument::NoRasterLayer);
    return std::nullopt;
}

void AnnotationDocumentPrivate::beginErase(const QPointF &point)
{
    const auto plan = resolveEraseTarget();
    if (!plan) {
        return;
    }
    auto stroke = std::make_shared<HistoryItem>();
    std::get<Traits::Geometry::Opt>(stroke->traits()).emplace(Traits::minPath(QPainterPath{point}));
    std::get<Traits::Interactive::Opt>(stroke->traits()).emplace(QPainterPath{point});
    std::get<Traits::Visual::Opt>(stroke->traits()).emplace(QRectF{point, point});
    auto pen = Traits::Stroke::defaultPen();
    pen.setBrush(Qt::black);
    pen.setWidthF(tool->strokeWidth());
    std::get<Traits::Stroke::Opt>(stroke->traits()).emplace(pen);
    Traits::initOptTuple(stroke->traits());
    eraserStroke = stroke;
    creationTool = AnnotationTool::EraserTool;
    creationStart = point;
    creationPlan = *plan;
    creationInProgress = true;
    setRepaintRegion(stroke->renderRect());
}

bool AnnotationDocumentPrivate::finishErase(LayerId targetId)
{
    const auto stroke = std::exchange(eraserStroke, {});
    if (!stroke) {
        return false;
    }
    setRepaintRegion(stroke->renderRect());
    const auto &store = history.layerStore();
    const auto target = store.find(targetId);
    // The target could have been hidden or locked while the stroke was drawn.
    if (!target || target->hidden || contentLocked(*target) || !stroke->renderRect().intersects(target->renderRect())) {
        return false;
    }
    const auto &image = std::get<Traits::Image::Opt>(target->traits());
    const auto &geometry = std::get<Traits::Geometry::Opt>(target->traits());
    const auto &strokeTrait = std::get<Traits::Stroke::Opt>(stroke->traits());
    if (!image || !geometry || image->pixels.isNull() || !strokeTrait) {
        // An empty paint layer has no pixels to take away.
        return false;
    }
    // The same quad mapping that draws the layer, inverted, takes the stroke into its pixels,
    // whatever transform the layer carries; its geometry stays exactly where it is.
    auto quad = geometry->path.toFillPolygon();
    if (quad.size() == 5 && quad.front() == quad.back()) {
        quad.removeLast();
    }
    const QRectF sourceRect{{}, image->pixels.deviceIndependentSize()};
    const QPolygonF source{{sourceRect.topLeft(), sourceRect.topRight(), sourceRect.bottomRight(), sourceRect.bottomLeft()}};
    QTransform mapping;
    if (quad.size() != 4 || !QTransform::quadToQuad(source, quad, mapping) || !mapping.isInvertible()) {
        return false;
    }
    // Clearing needs an alpha channel QPainter can write: an opaque screenshot would turn black
    // instead, and QPainter cannot paint into paletted or 1-bit images at all.
    QImage pixels = image->pixels;
    switch (pixels.format()) {
    case QImage::Format_ARGB32:
    case QImage::Format_ARGB32_Premultiplied:
    case QImage::Format_RGBA8888:
    case QImage::Format_RGBA8888_Premultiplied:
    case QImage::Format_RGBA64:
    case QImage::Format_RGBA64_Premultiplied:
        break;
    default:
        pixels = pixels.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        break;
    }
    if (pixels.isNull()) {
        return false;
    }
    QPainter painter(&pixels);
    if (!painter.isActive()) {
        return false;
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.setTransform(mapping.inverted());
    painter.fillPath(strokeTrait->path, Qt::black);
    painter.end();

    HistoryItem after = *target;
    std::get<Traits::Image::Opt>(after.traits())->pixels = pixels;
    HistoryTransaction transaction;
    transaction.item = target;
    transaction.selectionBefore = selectionState();
    transaction.selectionAfter = transaction.selectionBefore;
    transaction.deltas.append(UpdateLayer{*target, after, store.indexOf(targetId)});
    return commitTransaction(std::move(transaction));
}

QString AnnotationDocumentPrivate::nextPaintLabel() const
{
    static const QRegularExpression pattern(QStringLiteral("^Paint (\\d+)$"));
    int highest = 0;
    for (const auto &layer : history.layerStore().layers()) {
        if (const auto match = pattern.match(layer->label); match.hasMatch()) {
            highest = std::max(highest, match.captured(1).toInt());
        }
    }
    return QStringLiteral("Paint %1").arg(highest + 1);
}

QImage AnnotationDocumentPrivate::bakeRange(qsizetype first, qsizetype end, const QRectF &bounds) const
{
    const QSize pixelSize(qRound(bounds.width() * imageDpr), qRound(bounds.height() * imageDpr));
    if (pixelSize.isEmpty()) {
        return {};
    }
    auto pixels = defaultImage(pixelSize, imageDpr);
    if (pixels.isNull()) {
        return {};
    }
    QPainter painter(&pixels);
    painter.translate(-bounds.topLeft());
    paintAnnotations(&painter, bounds.toAlignedRect(), end, first);
    painter.end();
    return pixels;
}

void AnnotationDocumentPrivate::matchDirectComposition(QImage &pixels, qsizetype first, qsizetype end, const QRectF &bounds) const
{
    // A shape is composited in several passes (shadow, fill, stroke), each rounded to 8 bits. The
    // flattened layer composites once, so at antialiased edges it can land a level away from what
    // the separate layers showed. Comparing both over the pixels currently below the span recovers
    // those levels. The raster's alpha is never changed, so it stays transparent wherever it was
    // and covers exactly as much as before. Only corrections representable at that alpha are safe.
    const auto placement = renderTransform.toTransform();
    const auto onPixelGrid = [this](qreal value) {
        return std::abs(value * imageDpr - std::round(value * imageDpr)) < 1e-6;
    };
    // A bottom span has no lower annotation pixels to match. Don't tune it to a canvas colour.
    if (first <= 0 || placement.type() > QTransform::TxTranslate || !onPixelGrid(placement.dx()) || !onPixelGrid(placement.dy())) {
        return;
    }
    const auto lower = bakeRange(0, first, bounds);
    if (lower.isNull() || lower.size() != pixels.size()) {
        return;
    }
    auto direct = lower.copy();
    if (direct.isNull()) {
        return;
    }
    QPainter painter(&direct);
    painter.translate(-bounds.topLeft());
    paintAnnotations(&painter, bounds.toAlignedRect(), end, first);
    painter.end();

    // All three come from defaultImage(): premultiplied RGBA, one byte per channel in that order.
    for (int y = 0; y < pixels.height(); ++y) {
        const uchar *directRow = direct.constScanLine(y);
        const uchar *below = lower.constScanLine(y);
        uchar *row = pixels.scanLine(y);
        for (int x = 0; x < pixels.width() * 4; x += 4) {
            // Highlighter strokes seed the canvas before painting, and Pixelate and Blur
            // sample a canvas-backed image. Only opaque lower pixels have the same colour
            // in those paths and the transparent annotation buffer, now and on later edits.
            const int alpha = row[x + 3];
            if (!alpha || below[x + 3] != 255 || directRow[x + 3] != 255) {
                continue;
            }
            // Invert Qt's premultiplied SourceOver at fixed coverage:
            // source = desired result - backdrop * (1 - source alpha).
            const auto remainder = qPremultiply(qRgba(below[x], below[x + 1], below[x + 2], 255 - alpha));
            const int red = directRow[x] - qRed(remainder);
            const int green = directRow[x + 1] - qGreen(remainder);
            const int blue = directRow[x + 2] - qBlue(remainder);
            if (red >= 0 && red <= alpha && green >= 0 && green <= alpha && blue >= 0 && blue <= alpha) {
                row[x] = uchar(red);
                row[x + 1] = uchar(green);
                row[x + 2] = uchar(blue);
            }
        }
    }
}

void AnnotationDocumentPrivate::makeRaster(LayerRecord &layer, const QRectF &bounds, const QImage &pixels)
{
    layer.kind = LayerKind::Raster;
    layer.traits() = {};
    QPainterPath path;
    path.addRect(bounds);
    std::get<Traits::Geometry::Opt>(layer.traits()).emplace(path);
    std::get<Traits::Interactive::Opt>(layer.traits()).emplace();
    std::get<Traits::Visual::Opt>(layer.traits()).emplace();
    std::get<Traits::Image::Opt>(layer.traits()).emplace(pixels);
    Traits::initOptTuple(layer.traits());
}

std::optional<QRectF> AnnotationDocumentPrivate::alignedRasterRect(const LayerRecord &layer) const
{
    const auto &image = std::get<Traits::Image::Opt>(layer.traits());
    const auto &geometry = std::get<Traits::Geometry::Opt>(layer.traits());
    if (layer.kind != LayerKind::Raster || !image || !geometry || image->pixels.isNull() //
        || image->pixels.format() != QImage::Format_RGBA8888_Premultiplied || image->pixels.devicePixelRatio() != imageDpr) {
        return std::nullopt;
    }
    const auto rect = geometry->path.boundingRect();
    QPainterPath plain;
    plain.addRect(rect);
    const auto onGrid = [this](qreal value) {
        return std::abs(value * imageDpr - std::round(value * imageDpr)) < 1e-6;
    };
    if (geometry->path != plain || !onGrid(rect.left()) || !onGrid(rect.top()) || !onGrid(rect.right()) || !onGrid(rect.bottom())
        || QSize(qRound(rect.width() * imageDpr), qRound(rect.height() * imageDpr)) != image->pixels.size()) {
        return std::nullopt;
    }
    return rect;
}

std::optional<AutoJoinLayer> AnnotationDocumentPrivate::joinInto(const LayerRecord &target, qsizetype targetIndex, const QRectF &itemRect, LayerId strokeId) const
{
    QRectF bounds = itemRect;
    if (Traits::canBeVisible(target.traits())) {
        bounds = bounds.united(target.renderRect());
    }
    bounds = snapOutward(bounds, imageDpr);
    AutoJoinLayer change{target, target, strokeId};

    // A raster on the document's pixel grid keeps every pixel outside the item exactly: it is
    // copied, only the item's own area is baked, and history keeps just that area before and
    // after. A patch larger than half the result would cost more than whole snapshots, which
    // share their pixels with the live layer, so those take the general path.
    const auto region = snapOutward(itemRect, imageDpr).intersected(bounds);
    const QSize regionSize(qRound(region.width() * imageDpr), qRound(region.height() * imageDpr));
    const QSize afterSize(qRound(bounds.width() * imageDpr), qRound(bounds.height() * imageDpr));
    const auto rasterRect = alignedRasterRect(target);
    if (rasterRect && !regionSize.isEmpty() && 2 * qint64(regionSize.width()) * regionSize.height() <= qint64(afterSize.width()) * afterSize.height()) {
        const auto toPixels = [&](const QPointF &point) {
            return ((point - bounds.topLeft()) * imageDpr).toPoint();
        };
        const QImage &old = std::get<Traits::Image::Opt>(target.traits())->pixels;
        const QImage regionPixels = bakeRange(targetIndex, targetIndex + 2, region);
        QImage afterPixels = defaultImage(afterSize, imageDpr);
        if (regionPixels.isNull() || afterPixels.isNull()) {
            return std::nullopt;
        }
        const QPoint offset = toPixels(rasterRect->topLeft());
        copyRasterPixels(afterPixels, offset, old, old.rect());
        const QRect changed(toPixels(region.topLeft()), regionPixels.size());
        AutoJoinLayer::Patch patch{old.size(), afterSize, offset, changed, afterPixels.copy(changed), regionPixels};
        if (patch.beforePixels.isNull()) {
            return std::nullopt;
        }
        copyRasterPixels(afterPixels, changed.topLeft(), regionPixels, regionPixels.rect());
        makeRaster(change.after, bounds, afterPixels);
        std::get<Traits::Image::Opt>(change.before.traits())->pixels = QImage();
        change.patch = std::move(patch);
        return change;
    }

    const auto pixels = bakeRange(targetIndex, targetIndex + 2, bounds);
    if (pixels.isNull()) {
        return std::nullopt;
    }
    makeRaster(change.after, bounds, pixels);
    return change;
}

void AnnotationDocumentPrivate::emitHistorySignals(const History::ListsChangedResult &result, bool wasModified)
{
    Q_EMIT q->undoStackDepthChanged();
    if (result.redoListChanged) {
        Q_EMIT q->redoStackDepthChanged();
    }
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
}

bool AnnotationDocumentPrivate::commitTransaction(HistoryTransaction transaction, bool restoreSelection)
{
    // A transaction that grows the canvas allocates the grown images first, so that the
    // recorded history and the canvas can never disagree.
    std::optional<PreparedCanvas> prepared;
    for (const auto &delta : std::as_const(transaction.deltas)) {
        // The session may already show exactly this canvas (D34); it is not allocated twice.
        if (const auto *resize = std::get_if<ResizeCanvas>(&delta); resize && resize->after != canvasState()) {
            prepared = prepareCanvas(resize->after);
            if (!prepared) {
                return false;
            }
        }
    }
    const bool wasModified = history.isModified();
    const auto result = history.commit(std::move(transaction));
    if (!result.undoListChanged) {
        return false;
    }
    if (prepared) {
        applyCanvas(std::move(*prepared));
    }
    ++backdropRevision;
    repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
    if (restoreSelection) {
        restoreHistorySelection();
    }
    emitHistorySignals(result, wasModified);
    return true;
}

bool AnnotationDocumentPrivate::finishPendingWithPlan(const PaintPlan &requestedPlan,
                                                      const std::optional<CanvasState> &canvas,
                                                      const std::optional<SelectionState> &selectionAfter)
{
    const auto pending = history.pendingItem();
    if (!pending) {
        return false;
    }
    auto &store = history.layerStore();
    auto plan = requestedPlan;
    const auto target = plan.kind == PaintPlan::Into ? store.find(plan.targetId) : nullptr;
    if (plan.kind == PaintPlan::Into && (!target || target == pending)) {
        // The target disappeared during the gesture; paint still lands on a layer of its own,
        // on top, where a new paint layer goes.
        plan = {PaintPlan::NewPaintLayer, 0};
        store.reorder(pending->id, store.size() - 1);
    }
    const bool wasModified = history.isModified();
    History::ListsChangedResult result;
    const auto fail = [this] {
        popCurrentItem();
        return false;
    };

    // Whatever the plan, growing the canvas is part of the same edit, allocated up front.
    std::optional<PreparedCanvas> prepared;
    if (canvas && *canvas != canvasState()) {
        prepared = prepareCanvas(*canvas);
        if (!prepared) {
            return fail();
        }
    }

    switch (plan.kind) {
    case PaintPlan::Layer: {
        result = history.finishPendingLayer(canvas, selectionAfter);
        if (!result.undoListChanged) {
            // Nothing recordable (an invalid item): drop it instead of stranding the pending slot.
            return fail();
        }
        break;
    }
    case PaintPlan::NewPaintLayer: {
        const auto index = store.indexOf(pending->id);
        const auto bounds = snapOutward(pending->renderRect(), imageDpr);
        const auto pixels = bakeRange(index, index + 1, bounds);
        if (pixels.isNull()) {
            return fail();
        }
        makeRaster(*pending, bounds, pixels);
        pending->label = nextPaintLabel();
        result = history.finishPendingLayer(canvas, selectionAfter);
        if (!result.undoListChanged) {
            return fail();
        }
        break;
    }
    case PaintPlan::Into: {
        const auto pendingIndex = store.indexOf(pending->id);
        const auto targetIndex = store.indexOf(target->id);
        // Bake the stroke directly above its target, as if nothing lay between them.
        store.reorder(pending->id, targetIndex + 1);
        // Only the pixels the gesture changed are kept for undo, not a copy of the whole layer.
        auto change = joinInto(*target, targetIndex, pending->renderRect(), pending->id);
        if (!change) {
            store.reorder(pending->id, pendingIndex);
            return fail();
        }
        HistoryTransaction transaction;
        transaction.item = target;
        transaction.selectionBefore = history.selectionState();
        transaction.selectionAfter = selectionAfter ? selectionAfter : transaction.selectionBefore;
        transaction.deltas.append(std::move(*change));
        if (canvas) {
            transaction.deltas.append(ResizeCanvas{history.canvasState(), *canvas});
        }
        result = history.commit(std::move(transaction));
        if (!result.undoListChanged) {
            store.reorder(pending->id, pendingIndex);
            return fail();
        }
        break;
    }
    }
    if (prepared) {
        applyCanvas(std::move(*prepared));
    }

    ++backdropRevision;
    repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
    restoreHistorySelection();
    emitHistorySignals(result, wasModified);
    return true;
}

bool AnnotationDocumentPrivate::joinRecordedLayer(LayerId id, const PaintPlan &requestedPlan)
{
    auto &store = history.layerStore();
    const auto source = store.find(id);
    // Joining rasterizes the source and, into a target, removes it: a content lock (or a layer
    // lock, which includes it) set while the text was being edited forbids both.
    if (!source || !source->visibleTraits() || source->hidden || contentLocked(*source)) {
        return false;
    }
    auto plan = requestedPlan;
    auto target = plan.kind == PaintPlan::Into ? store.find(plan.targetId) : nullptr;
    if (plan.kind == PaintPlan::Into && (!target || target == source || contentLocked(*target) || target->hidden)) {
        plan = {PaintPlan::NewPaintLayer, 0};
        target = nullptr;
    }
    const auto sourceIndex = store.indexOf(id);
    HistoryTransaction transaction;
    transaction.item = source;
    transaction.selectionBefore = selectionState();
    transaction.selectionAfter = SelectionState{};
    if (plan.kind == PaintPlan::Into) {
        const auto targetIndex = store.indexOf(target->id);
        if (targetIndex > sourceIndex) {
            // The object now sits below its target; burning it in would change what is on top.
            return false;
        }
        store.reorder(id, targetIndex + 1);
        auto change = joinInto(*target, targetIndex, source->renderRect(), 0);
        store.reorder(id, sourceIndex);
        if (!change) {
            return false;
        }
        transaction.deltas.append(RemoveLayer{*source, sourceIndex});
        transaction.deltas.append(std::move(*change));
    } else if (plan.kind == PaintPlan::NewPaintLayer) {
        const auto bounds = snapOutward(source->renderRect(), imageDpr);
        const auto pixels = bakeRange(sourceIndex, sourceIndex + 1, bounds);
        if (pixels.isNull()) {
            return false;
        }
        HistoryItem after = *source;
        makeRaster(after, bounds, pixels);
        after.label = nextPaintLabel();
        transaction.deltas.append(UpdateLayer{*source, after, sourceIndex});
    } else {
        return false;
    }
    return commitTransaction(std::move(transaction));
}

void AnnotationDocumentPrivate::runDeferredJoin()
{
    if (!deferredJoinId) {
        return;
    }
    const auto id = deferredJoinId;
    const auto plan = deferredJoinPlan;
    deferredJoinId = 0;
    deferredJoinPlan = {};
    if (history.pendingItem() && history.pendingItem()->id == id) {
        // Never given any text: it is scaffolding, not an object to join.
        return;
    }
    // Text typed since the last commit (the editor commits on a short delay) is part of what
    // gets burned in.
    if (const auto selected = selectedItemWrapper->d->selectedItem.lock(); selected && selected->id == id) {
        selectedItemWrapper->commitChanges();
    }
    if (const auto layer = history.layerStore().find(id); layer && !layer->hidden) {
        const auto &text = std::get<Traits::Text::Opt>(layer->traits());
        if (text && !text->text().isEmpty()) {
            joinRecordedLayer(id, plan);
        }
    }
}

HistoryItem::const_shared_ptr AnnotationDocumentPrivate::itemAt(const QRectF &rect) const
{
    const auto hits = q->itemsAt(rect);
    return hits.empty() ? nullptr : history.layerStore().find(hits.front());
}

HistoryItem::const_shared_ptr AnnotationDocumentPrivate::renderedLayer(const HistoryItem::const_shared_ptr &layer, bool committed) const
{
    if (!layer) {
        return {};
    }
    if (committed) {
        const auto pending = history.pendingItem();
        return pending && pending->id == layer->id ? nullptr : layer;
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
    return {selectedIds, primaryId, explicitSelection};
}

void AnnotationDocumentPrivate::setSelection(const SelectionState &requested, bool updateHistory, bool force)
{
    if (updateHistory && deferredJoinId && !requested.ids.contains(deferredJoinId)) {
        // Leaving a text object ends its editing, which is when D29 burns it in.
        selectedItemWrapper->commitChanges();
        runDeferredJoin();
    }
    if (updateHistory && moveActive) {
        commitMove();
    }
    SelectionState selection;
    selection.explicitTarget = requested.explicitTarget;
    const auto &layers = history.layerStore().layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto &layer = *it;
        // Anything that exists can be selected, including hidden and locked layers: the Layers
        // panel is how those are reached. The canvas filters what can be picked (itemsAt).
        if (layer && requested.ids.contains(layer->id) && (Traits::canBeVisible(layer->traits()) || layer->kind == LayerKind::Raster)) {
            selection.ids.append(layer->id);
        }
    }
    selection.primary = selection.ids.contains(requested.primary) ? requested.primary : selection.ids.value(0);
    if (selection.ids.size() > 1) {
        // The primary layer drives the selection wrapper and its handles, so a group led by an
        // empty paint layer is led by a member that has geometry instead.
        const auto primary = history.layerStore().find(selection.primary);
        if (primary && !Traits::canBeVisible(primary->traits())) {
            for (const auto id : std::as_const(selection.ids)) {
                const auto member = history.layerStore().find(id);
                if (member && Traits::canBeVisible(member->traits())) {
                    selection.primary = id;
                    break;
                }
            }
        }
    }
    if (selection.ids.isEmpty()) {
        selection.explicitTarget = false;
    }
    if (!force && selection.ids == selectedIds && selection.primary == primaryId && groupTempItems.isEmpty()) {
        // Finishing an item resets the wrapper while the selection ids stay put, so an
        // unchanged selection can still be out of step: re-arm it before bailing out,
        // otherwise the selected object reports no editable properties.
        explicitSelection = selection.explicitTarget;
        const auto primary = history.layerStore().find(selection.primary);
        if (primary && !selectedItemWrapper->d->selectedItem.lock()) {
            selectedItemWrapper->d->setSelectedItem(primary);
        }
        if (updateHistory) {
            history.setSelectionState(selection);
        }
        return;
    }

    for (auto it = groupTempItems.cbegin(); it != groupTempItems.cend(); ++it) {
        // Repaint where the preview was and where the layer itself is.
        setRepaintRegion((*it)->renderRect());
        if (const auto layer = history.layerStore().find(it.key())) {
            setRepaintRegion(layer->renderRect());
        }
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
    explicitSelection = selection.explicitTarget;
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

// The number a Number stamp tool should continue from when this transaction is undone or redone,
// or nullopt when the transaction did not create a stamp.
static std::optional<int> insertedNumber(const HistoryTransaction &transaction)
{
    for (const auto &delta : transaction.deltas) {
        if (const auto *insert = std::get_if<InsertLayer>(&delta)) {
            const auto &text = std::get<Traits::Text::Opt>(insert->after.traits());
            if (text && text->index() == Traits::Text::Number) {
                return std::get<Traits::Text::Number>(text.value());
            }
        }
    }
    return std::nullopt;
}

bool AnnotationDocumentPrivate::stepHistory(bool backward)
{
    const auto *transaction = backward ? history.undoTransaction() : history.redoTransaction();
    if (!transaction) {
        return false;
    }
    const auto item = transaction->item;
    const auto number = insertedNumber(*transaction);
    const bool wasModified = history.isModified();

    // The canvas the step leads to is allocated before history moves, so a failure leaves both
    // as they were; once history has moved there is nothing left that can fail.
    const auto canvas = history.canvasAfterStep(backward);
    std::optional<QMatrix4x4> newTransform;
    if (item && std::get<Traits::Meta::Transform::Opt>(item->traits())) {
        const auto latest = history.lastTransformItem(history.undoDepth() + (backward ? -1 : 1));
        newTransform = latest ? std::get<Traits::Meta::Transform::Opt>(latest->traits())->matrix : historyBaseTransform;
    }
    const bool canvasChanges = canvas != canvasState() || (newTransform && *newTransform != transform);
    std::optional<PreparedCanvas> prepared;
    if (canvasChanges && !canvas.rect.isEmpty()) {
        prepared = prepareCanvas(canvas);
        if (!prepared) {
            return false;
        }
    }
    if (!(backward ? history.undo() : history.redo())) {
        return false;
    }
    if (prepared) {
        applyCanvas(std::move(*prepared), newTransform);
    } else if (canvasChanges) {
        // Back to before the first content: there is no canvas to allocate.
        canvasBackground = canvas.background;
        imageDpr = canvas.dpr;
        resetCanvas();
    }
    ++backdropRevision;
    repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
    restoreHistorySelection();
    if (number) {
        tool->setNumber(backward ? *number : *number + 1);
    }
    Q_EMIT q->undoStackDepthChanged();
    Q_EMIT q->redoStackDepthChanged();
    Q_EMIT q->layerLocksChanged();
    if (wasModified != history.isModified()) {
        Q_EMIT q->modifiedChanged();
    }
    return true;
}

void AnnotationDocument::undo()
{
    if (d->placementActive) {
        // Undo during a placement takes the placement back, nothing more.
        d->cancelPlacement();
        return;
    }
    if (d->transformActive) {
        // Likewise an open transform session: undo cancels it, and the edit before it stays.
        cancelSelectionTransform();
        return;
    }
    if (d->moveActive) {
        d->cancelMove();
        return;
    }
    if (d->creationInProgress) {
        return;
    }
    d->deferredJoinId = 0;
    if (!d->discardPendingScaffolding()) {
        return;
    }
    d->stepHistory(true);
}

void AnnotationDocument::redo()
{
    if (d->placementActive || d->transformActive || d->moveActive || d->creationInProgress) {
        // Redo would record over a session or gesture that is still open; it waits until that
        // has been placed, committed or cancelled.
        return;
    }
    d->deferredJoinId = 0;
    if (!d->discardPendingScaffolding()) {
        return;
    }
    d->stepHistory(false);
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
    // Settle whatever is in the way first: a placement is placed, a gesture whose release never
    // arrived finishes under the plan it began with, and empty scaffolding is dropped. Starting
    // something new also ends the editing of a text object waiting to be joined.
    d->selectedItemWrapper->commitChanges();
    if (!d->discardPendingScaffolding()) {
        return;
    }
    d->runDeferredJoin();
    if (d->moveActive) {
        d->commitMove();
    }

    const auto toolType = d->tool->type();
    if (toolType == AnnotationTool::EraserTool) {
        // An eraser stroke is never a layer: it only takes pixels out of its target.
        d->beginErase(point);
        return;
    }
    const bool strokeTool = isAnyOfToolType(toolType, AnnotationTool::FreehandTool, AnnotationTool::HighlighterTool);
    // D26/D28: raster tools paint, except that editable strokes were asked for explicitly.
    const bool paints = d->tool->isRasterTool() && !(strokeTool && d->strokesAsLayers);
    AnnotationDocumentPrivate::PaintPlan plan;
    if (paints) {
        // The target is decided now, at the press, and nothing that happens during the gesture
        // changes it. A refused target draws nothing at all.
        const auto resolved = d->resolvePaintTarget(true);
        if (!resolved) {
            return;
        }
        plan = *resolved;
    } else if (d->autoJoinEnabled && !strokeTool) {
        // D29: smart objects only; editable strokes (D28) always stay their own layers.
        plan = d->resolvePaintTarget(false).value_or(AnnotationDocumentPrivate::PaintPlan{});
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
    case DiamondTool:
        temp.kind = LayerKind::Diamond;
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
        auto &text = std::get<Traits::Text::Opt>(temp.traits()).emplace(QString{}, d->tool->fontColor(), d->tool->font());
        text.orientation = d->tool->textOrientation() == AnnotationTool::VerticalText ? Traits::Text::Vertical : Traits::Text::Horizontal;
    }

    Traits::initOptTuple(temp.traits());

    auto newItem = std::make_shared<HistoryItem>(std::move(temp));
    // Text is joined only once its editing ends, and only if it still can be; until then it is
    // an ordinary object on top, so a refused join leaves it where any new object would be.
    const auto begun = d->beginPendingLayer(newItem, toolType == TextTool ? AnnotationDocumentPrivate::PaintPlan{} : plan);
    if (!begun) {
        // Nothing was registered. Arming the gesture anyway would point continueItem() and
        // finishItem() at whatever layer is pending, and select an item that does not exist.
        return;
    }
    d->creationTool = toolType;
    d->creationStart = point;
    d->creationPlan = plan;
    d->creationInProgress = true;
    d->setRepaintRegion(newItem->renderRect());
    if (!paints) {
        // A smart object being drawn is the selection, so its properties show while it is made.
        // Paint is not an object: it leaves the selection, and therefore an explicit target, alone.
        // The preview selection stays out of history, so undoing the creation restores the
        // user's own selection (and the paint target it implies), not a layer that no longer exists.
        d->setSelection({{newItem->id}, newItem->id, false}, false);
    }
}

void AnnotationDocument::continueItem(const QPointF &point, ContinueOptions options)
{
    // The eraser's stroke is not a layer, so it is neither pending nor selected.
    const bool erasing = d->creationTool == AnnotationTool::EraserTool;
    const auto currentItem = erasing ? d->eraserStroke : d->history.pendingItem();
    const bool isSelected = !erasing && currentItem && d->selectedItemWrapper->d->selectedItem.lock() == currentItem;
    const auto &item = isSelected ? d->tempItem : currentItem;
    if (!d->creationInProgress || !item || !Traits::canBeVisible(item->traits())) {
        return;
    }

    // Moving the gesture's own geometry changes nothing underneath it, so effects keep their
    // sampled backdrop while it is dragged out. Erasing does change what lies under them.
    d->holdBackdropRevision = !erasing;
    d->setRepaintRegion(item->renderRect());
    auto &geometry = std::get<Traits::Geometry::Opt>(item->traits());
    auto &path = geometry->path;
    const auto toolType = d->creationTool;
    switch (toolType) {
    case AnnotationTool::FreehandTool:
    case AnnotationTool::HighlighterTool:
    case AnnotationTool::EraserTool: {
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
    case AnnotationTool::DiamondTool:
    case AnnotationTool::EllipseTool:
    case AnnotationTool::BlurTool:
    case AnnotationTool::PixelateTool: {
        // The press point is the anchor. Keeping it outside the path means a centred drag that
        // is released from Ctrl half way continues from where it started, not from a moved corner.
        const auto start = d->creationStart;
        QPointF delta = point - start;
        if (options & ContinueOption::Snap) {
            const qreal max = qMax(qAbs(delta.x()), qAbs(delta.y()));
            delta = {std::copysign(max, delta.x()), std::copysign(max, delta.y())};
        }
        const QRectF rect = options & ContinueOption::CenterResize ? QRectF(start - delta, start + delta) : QRectF(start, start + delta);
        path.clear();
        if (toolType == AnnotationTool::EllipseTool) {
            path.addEllipse(rect);
        } else if (toolType == AnnotationTool::DiamondTool) {
            const auto bounds = rect.normalized();
            const QPointF centre = bounds.center();
            path.moveTo(centre.x(), bounds.top());
            path.lineTo(bounds.right(), centre.y());
            path.lineTo(centre.x(), bounds.bottom());
            path.lineTo(bounds.left(), centre.y());
            path.closeSubpath();
        } else {
            path.addRect(rect);
        }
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
    d->holdBackdropRevision = false;
}

void AnnotationDocument::finishItem()
{
    if (!d->creationInProgress) {
        return;
    }
    d->creationInProgress = false;
    const auto toolType = d->creationTool;
    const auto plan = d->creationPlan;
    d->creationPlan = {};
    if (toolType == AnnotationTool::EraserTool) {
        d->finishErase(plan.targetId);
        return;
    }
    const auto pending = d->history.pendingItem();
    if (!pending) {
        return;
    }
    const bool isSelected = d->selectedItemWrapper->d->selectedItem.lock() == pending;
    if (isSelected && d->tempItem) {
        *pending = *d->tempItem;
    }
    Traits::initOptTuple(pending->traits());

    if (toolType == AnnotationTool::TextTool) {
        // Text is recorded by its first character, through the selection wrapper. Its editing
        // ends later, which is when D29 joins it.
        if (plan.kind != AnnotationDocumentPrivate::PaintPlan::Layer) {
            d->deferredJoinId = pending->id;
            d->deferredJoinPlan = plan;
        }
        if (pending->isValid() && Traits::canBeVisible(pending->traits())) {
            // The first character arrived before the release did.
            d->discardPendingScaffolding();
        }
        return;
    }
    if (!pending->isValid() || !Traits::canBeVisible(pending->traits())) {
        // A click without a drag made nothing.
        d->popCurrentItem();
        return;
    }
    if (isSelected) {
        d->selectedItemWrapper->d->reset();
    }
    const auto selectionAfter = plan.kind == AnnotationDocumentPrivate::PaintPlan::Layer //
        ? std::optional{SelectionState{{pending->id}, pending->id, false}}
        : std::nullopt;
    if (!d->finishPendingWithPlan(plan, std::nullopt, selectionAfter) && isSelected) {
        // The wrapper was cleared for the gesture; tell its observers what is selected now.
        d->setSelection(d->selectionState(), false, true);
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
    toggleLayerSelection(item->id);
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
    selection.explicitTarget = true;
    d->setSelection(selection);
}

// Whether a raster layer has any visible pixel under the hit rectangle, found through the same
// quad mapping that draws it. Undecidable cases count as a hit, as the outline did before.
static bool rasterPixelsAt(const HistoryItem &item, const QRectF &rect)
{
    const auto &image = std::get<Traits::Image::Opt>(item.traits());
    const auto &geometry = std::get<Traits::Geometry::Opt>(item.traits());
    if (!image || !geometry || image->pixels.isNull()) {
        return true;
    }
    auto target = geometry->path.toFillPolygon();
    if (target.size() == 5 && target.front() == target.back()) {
        target.removeLast();
    }
    const auto &pixels = image->pixels;
    const QRectF sourceRect{{}, QSizeF(pixels.size())};
    const QPolygonF source{{sourceRect.topLeft(), sourceRect.topRight(), sourceRect.bottomRight(), sourceRect.bottomLeft()}};
    QTransform toCanvas;
    if (target.size() != 4 || !QTransform::quadToQuad(source, target, toCanvas) || !toCanvas.isInvertible()) {
        return true;
    }
    const QRectF probe = rect.isNull() ? QRectF(rect.topLeft(), QSizeF(0.5, 0.5)) : rect;
    const auto toPixels = toCanvas.inverted();
    const QRect area = toPixels.mapRect(probe).toAlignedRect().intersected(pixels.rect());
    // Under a rotation or shear the bounding box of the mapped probe takes in pixels the probe
    // never touches, so a pixel then counts only when its square overlaps the probe's footprint,
    // a convex quad. Separating axes: the box already overlaps on x and y, which leaves the
    // quad's own edge normals.
    const bool skewed = toPixels.type() > QTransform::TxScale && !rect.isNull();
    struct Axis {
        QPointF normal;
        qreal min;
        qreal max;
    };
    QVarLengthArray<Axis, 4> axes;
    if (skewed) {
        const QPolygonF footprint = toPixels.map(QPolygonF(probe));
        const auto corners = footprint.size() == 5 ? 4 : footprint.size();
        for (qsizetype edge = 0; edge < corners; ++edge) {
            const QPointF along = footprint[(edge + 1) % corners] - footprint[edge];
            Axis axis{QPointF(-along.y(), along.x()), std::numeric_limits<qreal>::max(), std::numeric_limits<qreal>::lowest()};
            for (qsizetype corner = 0; corner < corners; ++corner) {
                const qreal projected = QPointF::dotProduct(axis.normal, footprint[corner]);
                axis.min = std::min(axis.min, projected);
                axis.max = std::max(axis.max, projected);
            }
            axes.append(axis);
        }
    }
    const auto overlapsFootprint = [&axes](int x, int y) {
        for (const auto &axis : axes) {
            const qreal origin = QPointF::dotProduct(axis.normal, QPointF(x, y));
            const qreal min = origin + std::min<qreal>(0, axis.normal.x()) + std::min<qreal>(0, axis.normal.y());
            const qreal max = origin + std::max<qreal>(0, axis.normal.x()) + std::max<qreal>(0, axis.normal.y());
            if (max <= axis.min || min >= axis.max) {
                return false;
            }
        }
        return true;
    };
    for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
            if (qAlpha(pixels.pixel(x, y)) > 0 && overlapsFootprint(x, y)) {
                return true;
            }
        }
    }
    return false;
}

void AnnotationDocument::selectItems(const QRectF &rect)
{
    commitSelectionTransform();
    SelectionState selection;
    selection.explicitTarget = true;
    QPainterPath target;
    target.addRect(rect.normalized());
    const auto &layers = d->history.layerStore().layers();
    for (auto it = layers.crbegin(); it != layers.crend(); ++it) {
        const auto item = d->renderedLayer(*it);
        // The rubber band picks what a click could pick: nothing hidden, nothing layer-locked,
        // and of a paint layer only its paint, not the empty box around it.
        if (item && !(*it)->hidden && !(*it)->layerLocked && item->visibleTraits() && Traits::interactivePath(item->traits()).intersects(target)
            && (item->kind != LayerKind::Raster || rasterPixelsAt(*item, rect.normalized()))) {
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
    if (d->placementActive) {
        // Deleting the image being placed takes the paste back; accepting it first would place
        // it, or delete the selection the placement restores.
        d->cancelPlacement();
        return;
    }
    if (!d->settleOpenEdits()) {
        return;
    }
    if (d->selectedIds.isEmpty()) {
        return;
    }
    const auto before = d->selectionState();
    HistoryTransaction transaction;
    transaction.selectionBefore = before;
    transaction.selectionAfter = SelectionState{};
    transaction.item = d->history.layerStore().find(before.primary);
    const auto &layers = d->history.layerStore().layers();
    for (qsizetype index = layers.size() - 1; index >= 0; --index) {
        const auto &layer = layers[index];
        if (layer && before.ids.contains(layer->id) && !layer->layerLocked) {
            transaction.deltas.append(RemoveLayer{*layer, index});
        }
    }
    if (transaction.deltas.isEmpty()) {
        return;
    }
    d->commitTransaction(std::move(transaction));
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
        // Hidden and layer-locked layers let clicks fall through (D32). A property lock only
        // freezes geometry and style, so such a layer can still be clicked and selected.
        if (!rendered || (*it)->hidden || (*it)->layerLocked || !rendered->visibleTraits()) {
            continue;
        }
        const auto &interactive = std::get<Traits::Interactive::Opt>(rendered->traits());
        if (!interactive) {
            continue;
        }
        if (rendered->kind == LayerKind::Raster && !rasterPixelsAt(*rendered, rect)) {
            // A paint layer is the strokes on it, not the box around them.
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

template<typename BoundsOf>
static QRectF unitedSelectionBounds(const AnnotationDocumentPrivate *d, BoundsOf boundsOf)
{
    QRectF bounds;
    for (const auto id : d->selectedIds) {
        const auto item = d->renderedLayer(d->history.layerStore().find(id));
        if (!item) {
            continue;
        }
        // An empty paint layer has no extent and must not stretch the bounds to the origin.
        const auto rect = boundsOf(item->traits());
        if (!rect.isNull()) {
            bounds = bounds.isNull() ? rect : bounds.united(rect);
        }
    }
    return bounds;
}

QRectF AnnotationDocument::selectionBounds() const
{
    return unitedSelectionBounds(d.get(), [](const Traits::OptTuple &traits) {
        return Traits::interactivePath(traits).boundingRect();
    });
}

QRectF AnnotationDocument::selectionGeometryBounds() const
{
    return unitedSelectionBounds(d.get(), [](const Traits::OptTuple &traits) {
        return Traits::geometryPath(traits).boundingRect();
    });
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
        if (d->contentLocked(*layer)) {
            return QStringLiteral("Unlock the content of every selected layer before merging.");
        }
        if (layer->hidden) {
            // A hidden layer would be dropped from the merged pixels, losing its content.
            return QStringLiteral("Show every selected layer before merging.");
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
    if (!d->settleOpenEdits()) {
        return {};
    }
    if (!canMergeSelection()) {
        return {};
    }

    QList<qsizetype> indices;
    QRectF bounds;
    for (const auto id : d->selectedIds) {
        indices.append(d->history.layerStore().indexOf(id));
        const auto rect = d->history.layerStore().find(id)->renderRect();
        if (!rect.isNull()) {
            bounds = bounds.isNull() ? rect : bounds.united(rect);
        }
    }
    std::sort(indices.begin(), indices.end());
    const auto firstIndex = indices.front();
    const auto lastIndex = indices.back();
    bounds = snapOutward(bounds, d->imageDpr);
    auto pixels = d->bakeRange(firstIndex, lastIndex + 1, bounds);
    if (pixels.isNull()) {
        return {};
    }
    d->matchDirectComposition(pixels, firstIndex, lastIndex + 1, bounds);

    // Merging burns the upper layers into the lowest selected one, so that layer keeps its
    // identity and its locks instead of being replaced by an anonymous new layer.
    const auto &layers = d->history.layerStore().layers();
    auto merged = std::make_shared<HistoryItem>(*layers[firstIndex]);
    AnnotationDocumentPrivate::makeRaster(*merged, bounds, pixels);

    HistoryTransaction transaction;
    transaction.item = merged;
    transaction.selectionBefore = d->selectionState();
    transaction.selectionAfter = SelectionState{{merged->id}, merged->id, true};
    for (auto index = lastIndex; index > firstIndex; --index) {
        transaction.deltas.append(RemoveLayer{*layers[index], index});
    }
    transaction.deltas.append(UpdateLayer{*layers[firstIndex], *merged, firstIndex});
    if (!d->commitTransaction(std::move(transaction))) {
        return {};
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
    // The rendered layer, so the outline follows an ordinary move preview as well as a
    // transform session or property edit held by the wrapper.
    const auto item = d->renderedLayer(d->history.layerStore().find(d->primaryId));
    return item ? Traits::interactivePath(item->traits()) : QPainterPath{};
}

void AnnotationDocument::selectLayer(LayerId id)
{
    commitSelectionTransform();
    d->setSelection(id ? SelectionState{{id}, id, true} : SelectionState{});
}

bool AnnotationDocument::beginSelectionTransform()
{
    if (d->transformActive) {
        return true;
    }
    if (d->selectedIds.isEmpty()) {
        return false;
    }
    // A transform moves every selected layer or none of them, and needs something to transform.
    bool hasGeometry = false;
    for (const auto id : std::as_const(d->selectedIds)) {
        const auto layer = d->history.layerStore().find(id);
        // A hidden layer is inert (D32): no handles, no move, wherever it was selected from.
        if (!layer || d->propertyLocked(*layer) || layer->hidden) {
            return false;
        }
        hasGeometry |= Traits::canBeVisible(layer->traits());
    }
    if (!hasGeometry) {
        return false;
    }
    d->commitMove();
    d->selectedItemWrapper->commitChanges();
    d->transformActive = true;
    Q_EMIT transformActiveChanged();
    return true;
}

bool AnnotationDocument::transformActive() const
{
    return d->transformActive;
}

// Transform the traits of a layer preview. Text keeps its glyphs and records the transform;
// other shapes have their geometry mapped and their stroke rebuilt at the same pen width.
static void transformPreview(const QTransform &transform, Traits::OptTuple &traits)
{
    if (transform.type() == QTransform::TxTranslate || std::get<Traits::Text::Opt>(traits)) {
        Traits::transformTraits(transform, traits);
        return;
    }
    if (auto &geometry = std::get<Traits::Geometry::Opt>(traits)) {
        geometry->path = transform.map(geometry->path);
        Traits::reInitTraits(traits);
    }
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
            const auto layer = d->history.layerStore().find(id);
            // A layer without geometry (an empty paint layer) has nothing to transform.
            if (layer && std::get<Traits::Geometry::Opt>(layer->traits())) {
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
        transformPreview(appliedTransform, item->traits());
        d->setRepaintRegion(item->renderRect());
    }
    Q_EMIT selectionGeometryChanged();
}

// Record every preview in groupTempItems as one edit, growing the canvas to contain the result.
static bool commitTemporaryItems(AnnotationDocumentPrivate *d)
{
    if (d->groupTempItems.isEmpty()) {
        return false;
    }
    const auto temps = std::exchange(d->groupTempItems, {});
    const auto &store = d->history.layerStore();
    const auto selection = d->selectionState();
    HistoryTransaction transaction;
    transaction.selectionBefore = selection;
    transaction.selectionAfter = selection;
    QRectF grown = d->history.canvasState().rect;
    for (auto it = temps.cbegin(); it != temps.cend(); ++it) {
        d->setRepaintRegion((*it)->renderRect());
        const auto before = store.find(it.key());
        if (!before) {
            continue;
        }
        d->setRepaintRegion(before->renderRect());
        if (d->propertyLocked(*before) || before->traits() == (*it)->traits()) {
            continue;
        }
        // Start from the live layer and carry over only what the preview changed, its traits.
        HistoryItem after = *before;
        after.traits() = (*it)->traits();
        transaction.deltas.append(UpdateLayer{*before, after, store.indexOf(before->id)});
        if (!transaction.item || before->id == selection.primary) {
            transaction.item = before;
        }
        grown = grown.united(d->transform.mapRect(after.renderRect()));
    }
    if (transaction.deltas.isEmpty()) {
        return false;
    }
    const auto grownRect = growCanvas(d->history.canvasState().rect, grown, d->imageDpr);
    const auto &committed = d->history.canvasState();
    if (grownRect != committed.rect) {
        transaction.deltas.append(ResizeCanvas{committed, {grownRect, committed.background, committed.dpr}});
    }
    // Moving a layer outside the selection (Shift+right drag) leaves the selection untouched;
    // moving selected layers re-arms the selection wrapper on their new geometry.
    const bool movedSelection = std::any_of(temps.keyBegin(), temps.keyEnd(), [d](LayerId id) {
        return d->selectedIds.contains(id);
    });
    return d->commitTransaction(std::move(transaction), movedSelection);
}

bool AnnotationDocumentPrivate::canMove(const QList<LayerId> &ids) const
{
    if (ids.isEmpty()) {
        return false;
    }
    return std::all_of(ids.cbegin(), ids.cend(), [this](LayerId id) {
        const auto layer = history.layerStore().find(id);
        return layer && !propertyLocked(*layer) && !layer->hidden;
    });
}

void AnnotationDocumentPrivate::previewMove(const QPointF &delta, LayerId transientId)
{
    if (delta.isNull() || transformActive) {
        return;
    }
    if (!moveActive) {
        const auto ids = transientId ? QList<LayerId>{transientId} : selectedIds;
        // Everything moves together or nothing moves (D32): one frozen member stops the drag.
        if (!canMove(ids)) {
            return;
        }
        // The move is recorded as an ordinary transaction, which history refuses while a layer
        // is pending, so an empty text box left behind is dropped now rather than on release.
        selectedItemWrapper->commitChanges();
        if (!discardPendingScaffolding()) {
            return;
        }
        for (const auto id : ids) {
            const auto layer = history.layerStore().find(id);
            if (layer && std::get<Traits::Geometry::Opt>(layer->traits())) {
                groupTempItems.insert(id, std::make_shared<HistoryItem>(*layer));
            }
        }
        if (groupTempItems.isEmpty()) {
            return;
        }
        moveActive = true;
    }
    const auto translation = QTransform::fromTranslate(delta.x(), delta.y());
    for (auto &item : groupTempItems) {
        setRepaintRegion(item->renderRect());
        Traits::transformTraits(translation, item->traits());
        setRepaintRegion(item->renderRect());
    }
    Q_EMIT q->selectionGeometryChanged();
}

void AnnotationDocumentPrivate::commitMove()
{
    if (!moveActive) {
        return;
    }
    moveActive = false;
    commitTemporaryItems(this);
    Q_EMIT q->selectionGeometryChanged();
}

void AnnotationDocumentPrivate::cancelMove()
{
    if (!moveActive) {
        return;
    }
    moveActive = false;
    for (auto it = groupTempItems.cbegin(); it != groupTempItems.cend(); ++it) {
        setRepaintRegion((*it)->renderRect());
        if (const auto layer = history.layerStore().find(it.key())) {
            setRepaintRegion(layer->renderRect());
        }
    }
    groupTempItems.clear();
    Q_EMIT q->selectionGeometryChanged();
}

bool AnnotationDocument::commitSelectionTransform()
{
    if (d->placementActive) {
        return d->acceptPlacement();
    }
    const bool wasActive = d->transformActive;
    d->transformActive = false;
    if (wasActive) {
        Q_EMIT transformActiveChanged();
    }
    if (d->moveActive || d->groupTempItems.isEmpty()) {
        // A single layer's session lives in the selection wrapper; an ordinary move in progress
        // is the viewport's to finish.
        const auto committed = d->selectedItemWrapper->commitChanges();
        // Growth shown during the session is kept only if the edit recorded it.
        d->restoreCommittedCanvas();
        if (committed) {
            Q_EMIT selectionGeometryChanged();
        }
        return committed;
    }
    if (!d->discardPendingScaffolding()) {
        d->restoreCommittedCanvas();
        return false;
    }
    const bool committed = commitTemporaryItems(d.get());
    d->restoreCommittedCanvas();
    Q_EMIT selectionGeometryChanged();
    return committed;
}

void AnnotationDocument::cancelSelectionTransform()
{
    if (d->placementActive) {
        d->cancelPlacement();
        return;
    }
    if (!d->transformActive) {
        return;
    }
    // Repaint both where the preview was and where every layer goes back to.
    for (auto it = d->groupTempItems.cbegin(); it != d->groupTempItems.cend(); ++it) {
        d->setRepaintRegion((*it)->renderRect());
        if (const auto layer = d->history.layerStore().find(it.key())) {
            d->setRepaintRegion(layer->renderRect());
        }
    }
    d->groupTempItems.clear();
    d->selectedItemWrapper->d->reset();
    d->selectedItemWrapper->d->setSelectedItem(d->history.layerStore().find(d->primaryId));
    d->transformActive = false;
    d->restoreCommittedCanvas();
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
    return layer && layer->layerLocked;
}

bool AnnotationDocument::isContentLocked(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);
    return layer && layer->contentLocked;
}

bool AnnotationDocument::isLayerHidden(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);
    return layer && layer->hidden;
}

void AnnotationDocument::rasterizeLayer(LayerId id)
{
    // Rasterizing renders the layer as it currently looks, and what it currently looks like
    // includes an open transform session and any uncommitted wrapper edit. Settle both first,
    // or the bake is taken at stale bounds.
    if (!d->settleOpenEdits()) {
        return;
    }
    const auto source = d->history.layerStore().find(id);
    const auto index = d->history.layerStore().indexOf(id);
    if (!source || index < 0 || source->kind == LayerKind::Raster || d->contentLocked(*source) || !source->visibleTraits()) {
        return;
    }

    const QRectF bounds = snapOutward(source->renderRect(), d->imageDpr);
    const bool hidden = std::exchange(source->hidden, false);
    const auto pixels = d->bakeRange(index, index + 1, bounds);
    source->hidden = hidden;
    if (pixels.isNull()) {
        return;
    }
    HistoryItem rasterized = *source;
    AnnotationDocumentPrivate::makeRaster(rasterized, bounds, pixels);

    HistoryTransaction transaction;
    transaction.item = source;
    transaction.selectionBefore = d->selectionState();
    // Rasterizing is normally the answer to "this tool needs a raster layer", so the result ends
    // up explicitly selected: the next stroke paints into it (D27).
    transaction.selectionAfter = SelectionState{{id}, id, true};
    transaction.deltas.append(UpdateLayer{*source, rasterized, index});
    d->commitTransaction(std::move(transaction));
}

bool AnnotationDocument::isPropertyLocked(LayerId id) const
{
    const auto layer = d->history.layerStore().find(id);
    return layer && layer->propertyLocked;
}

bool AnnotationDocumentPrivate::setLayerState(LayerId id, const LayerState &state)
{
    const auto layer = history.layerStore().find(id);
    if (!layer || layer->state() == state) {
        return false;
    }
    // Locks and visibility are edits in their own right. Settle anything still open first, so
    // that it is recorded under the state it was made in.
    if (!settleOpenEdits()) {
        return false;
    }
    HistoryTransaction transaction;
    transaction.item = layer;
    transaction.selectionBefore = selectionState();
    auto after = selectionState();
    if (state.hidden && !layer->hidden && after.ids.removeOne(id)) {
        // A layer that disappears from the canvas also leaves the canvas selection.
        if (after.primary == id) {
            after.primary = after.ids.value(0);
        }
    }
    transaction.selectionAfter = after;
    transaction.deltas.append(SetLayerState{id, layer->state(), state});
    const bool visibilityChanged = layer->hidden != state.hidden;
    if (!commitTransaction(std::move(transaction))) {
        return false;
    }
    notifyLayerLocksChanged();
    if (visibilityChanged) {
        Q_EMIT q->layerVisibilityChanged(id);
    }
    return true;
}

void AnnotationDocument::setLayerHidden(LayerId id, bool hidden)
{
    if (const auto layer = d->history.layerStore().find(id)) {
        auto state = layer->state();
        state.hidden = hidden;
        d->setLayerState(id, state);
    }
}

void AnnotationDocument::setLayerLocked(LayerId id, bool locked)
{
    if (const auto layer = d->history.layerStore().find(id)) {
        auto state = layer->state();
        state.layerLocked = locked;
        d->setLayerState(id, state);
    }
}

void AnnotationDocument::setContentLocked(LayerId id, bool locked)
{
    if (const auto layer = d->history.layerStore().find(id)) {
        auto state = layer->state();
        state.contentLocked = locked;
        d->setLayerState(id, state);
    }
}

void AnnotationDocument::setPropertyLocked(LayerId id, bool locked)
{
    if (const auto layer = d->history.layerStore().find(id)) {
        auto state = layer->state();
        state.propertyLocked = locked;
        d->setLayerState(id, state);
    }
}

void AnnotationDocumentPrivate::notifyLayerLocksChanged()
{
    Q_EMIT q->layerLocksChanged();
    // The locks also decide whether the selected layers can be merged, and both merge
    // properties are notified by selectionChanged, so the Join Selected button sitting next to
    // the lock button has to be re-evaluated here too.
    Q_EMIT q->selectionChanged();
}

LayerId AnnotationDocument::createRasterLayer()
{
    if (!d->settleOpenEdits()) {
        return {};
    }
    auto layer = std::make_shared<HistoryItem>();
    layer->id = d->history.allocateLayerId();
    layer->kind = LayerKind::Raster;

    HistoryTransaction transaction;
    transaction.item = layer;
    transaction.selectionBefore = d->selectionState();
    // D33: the new layer is chosen in the panel, so it is the explicit paint target.
    transaction.selectionAfter = SelectionState{{layer->id}, layer->id, true};
    transaction.deltas.append(InsertLayer{*layer, d->history.layerStore().size()});
    if (!d->commitTransaction(std::move(transaction))) {
        return {};
    }
    return layer->id;
}

bool AnnotationDocumentPrivate::addItem(const HistoryItem::shared_ptr &item,
                                        const std::optional<CanvasState> &canvas,
                                        const std::optional<QMatrix4x4> &newTransform)
{
    if (!discardPendingScaffolding()) {
        return false;
    }
    const auto nextCanvas = canvas ? canvas : grownCanvasForItem(*item);
    std::optional<PreparedCanvas> prepared;
    if (nextCanvas && (*nextCanvas != canvasState() || newTransform)) {
        prepared = prepareCanvas(*nextCanvas);
        if (!prepared) {
            return false;
        }
    }

    const auto wasModified = history.isModified();
    const auto result = history.push(item, nextCanvas);
    if (!result.undoListChanged) {
        return false;
    }
    if (prepared) {
        applyCanvas(std::move(*prepared), newTransform);
    }
    ++backdropRevision;
    repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
    emitHistorySignals(result, wasModified);
    return true;
}

bool AnnotationDocumentPrivate::reorderLayer(LayerId id, qsizetype index)
{
    // Like every other edit, reordering first records anything still open.
    if (!settleOpenEdits()) {
        return false;
    }
    const bool wasModified = history.isModified();
    const auto result = history.reorderLayer(id, index);
    if (!result.undoListChanged) {
        return false;
    }
    ++backdropRevision;
    repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
    Q_EMIT q->selectionChanged();
    emitHistorySignals(result, wasModified);
    return true;
}

void AnnotationDocumentPrivate::setRepaintRegion(const QRectF &rect, AnnotationDocument::RepaintTypes types)
{
    if (rect.isNull() || !canvasRect.intersects(transform.mapRect(rect))) {
        // No point in trying to transform or add to the region if not in the canvas rect.
        return;
    }
    // Anything repainted may sit under an effect, except the gesture being drawn on top.
    if (!holdBackdropRevision) {
        ++backdropRevision;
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
    if (!holdBackdropRevision) {
        ++backdropRevision;
    }
    const bool emitRepaintNeeded = repaintRegion.isEmpty() || lastRepaintTypes != types;
    repaintRegion = invertedTransform.mapRect(canvasRect).toAlignedRect();
    lastRepaintTypes = types;
    if (emitRepaintNeeded) {
        Q_EMIT q->repaintNeeded(lastRepaintTypes);
    }
}

void AnnotationDocumentPrivate::repaintAfterEdit(AnnotationDocument::RepaintTypes types)
{
    // Repaints are coalesced while one is pending, but every edit has to be announced: hosts
    // count document revisions by repaintNeeded, so a coalesced edit would look like no edit.
    if (std::exchange(canvasAnnounced, false)) {
        // The canvas change already announced this edit and scheduled a full repaint.
        return;
    }
    const bool coalesced = !repaintRegion.isEmpty() && lastRepaintTypes == types;
    setRepaintRegion(types);
    if (coalesced) {
        Q_EMIT q->repaintNeeded(types);
    }
}

//////////////////////////

SelectedItemWrapper::SelectedItemWrapper(AnnotationDocument *document)
    : QObject(document)
    , d(std::make_unique<SelectedItemWrapperPrivate>(this, document))
{
}

SelectedItemWrapper::~SelectedItemWrapper() = default;

void SelectedItemWrapperPrivate::setSelectedItem(const HistoryItem::const_shared_ptr &requestedItem)
{
    // A layer with nothing to show (an empty paint layer) has no editable properties.
    const auto historyItem = requestedItem && Traits::canBeVisible(requestedItem->traits()) ? requestedItem : nullptr;
    if (selectedItem.lock() == historyItem && !pendingNotification) {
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
    notifyAllProperties();
    Q_EMIT document->selectedItemWrapperChanged();
}

void SelectedItemWrapperPrivate::notifyAllProperties()
{
    // The wrapper object is never replaced, so anything bound to one of its properties learns
    // about a different item only through these.
    Q_EMIT q->strokeWidthChanged();
    Q_EMIT q->strokeColorChanged();
    Q_EMIT q->fillColorChanged();
    Q_EMIT q->strengthChanged();
    Q_EMIT q->fontChanged();
    Q_EMIT q->fontColorChanged();
    Q_EMIT q->numberChanged();
    Q_EMIT q->textChanged();
    Q_EMIT q->shadowChanged();
    Q_EMIT q->geometryPathChanged();
    Q_EMIT q->mousePathChanged();
    Q_EMIT q->transformChanged();
    Q_EMIT q->textOrientationChanged();
}

bool SelectedItemWrapperPrivate::canEditProperties() const
{
    const auto item = selectedItem.lock();
    return item && !document->d->propertyLocked(*item);
}

bool SelectedItemWrapperPrivate::canEditContent() const
{
    const auto item = selectedItem.lock();
    return item && !document->d->contentLocked(*item);
}

void SelectedItemWrapper::applyTransform(const QMatrix4x4 &matrix)
{
    auto selectedItem = d->selectedItem.lock();
    auto &temp = d->document->d->tempItem;
    // A hidden layer is inert (D32), whichever route asks to move it.
    if (!selectedItem || !temp || matrix.isIdentity() || !d->canEditProperties() || selectedItem->hidden) {
        return;
    }
    auto appliedTransform = matrix.toTransform();
    if (appliedTransform.type() != QTransform::TxTranslate) {
        const auto [ox, oy] = Traits::geometryPathBounds(temp->traits()).center();
        appliedTransform *= QTransform::fromTranslate(ox, oy);
        appliedTransform.translate(-ox, -oy);
    }
    d->applyPreview(appliedTransform, matrix);
}

void SelectedItemWrapperPrivate::applyPreview(const QTransform &applied, const QMatrix4x4 &matrix)
{
    auto &temp = document->d->tempItem;
    if (selectedItem.expired() || !temp || !canEditProperties()) {
        return;
    }
    document->d->setRepaintRegion(temp->renderRect());
    transformPreview(applied, temp->traits());
    // NOTE: the order of arguments for operator* is important.
    // With a different order, the wrong scale/shear would be applied to translations.
    transform = transform * matrix;
    transform.optimize();
    document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT q->transformChanged();
    Q_EMIT q->geometryPathChanged();
    Q_EMIT q->mousePathChanged();
    Q_EMIT document->selectionGeometryChanged();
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
        if (d->document->d->placementActive) {
            // A placement is recorded when it is accepted, not by an intermediate edit.
            return false;
        }
        // An item still being created (text receiving its first character) is recorded now,
        // as the selection it already is.
        const bool wasModified = d->document->isModified();
        d->document->d->setRepaintRegion(selectedItem->renderRect());
        *pendingItem = *temp;
        d->document->d->setRepaintRegion(pendingItem->renderRect());
        const auto result = d->document->d->history.finishPendingLayer(std::nullopt, d->document->d->selectionState());
        if (!result.undoListChanged) {
            return false;
        }
        d->document->d->repaintAfterEdit(AnnotationDocument::RepaintType::Annotations);
        if (d->document->d->creationInProgress) {
            // The first character arrived before the release, so finishItem() will not see this
            // gesture: its auto-join plan waits for the end of editing from here (D29).
            auto &doc = *d->document->d;
            doc.creationInProgress = false;
            if (doc.creationPlan.kind != AnnotationDocumentPrivate::PaintPlan::Layer) {
                doc.deferredJoinId = pendingItem->id;
                doc.deferredJoinPlan = doc.creationPlan;
            }
            doc.creationPlan = {};
        }
        d->reset();
        d->setSelectedItem(pendingItem);
        d->document->d->emitHistorySignals(result, wasModified);
        return true;
    }

    if (!d->document->d->addItem(temp)) {
        d->reset();
        d->setSelectedItem(selectedItem);
        return false;
    }
    d->setSelectedItem(d->document->d->history.layerStore().find(temp->id));
    return true;
}

bool SelectedItemWrapperPrivate::reset(bool repaint)
{
    auto &temp = document->d->tempItem;
    // The selected item can expire under the wrapper (the document was replaced) while its
    // preview copy lives on, so the preview is what decides whether there is anything to clear.
    if (!temp && selectedItem.expired() && options == AnnotationTool::NoOptions) {
        return {};
    }
    bool selectionChanged = false;
    auto selectedItem = this->selectedItem.lock();
    if (selectedItem) {
        selectionChanged = true;
        if (repaint) {
            document->d->setRepaintRegion(selectedItem->renderRect());
        }
    }
    if (temp && repaint) {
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
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::StrokeOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::FillOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::StrengthOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::FontOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::NumberOption) || !temp || !d->canEditProperties()) {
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
    if (!d->options.testFlag(AnnotationTool::TextOption) || !temp || !d->canEditContent()) {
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
    if (!d->options.testFlag(AnnotationTool::ShadowOption) || !temp || !d->canEditProperties()) {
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

QRectF SelectedItemWrapper::textLayoutRect() const
{
    const auto &temp = d->document->d->tempItem;
    if (!temp) {
        return {};
    }
    const auto &text = std::get<Traits::Text::Opt>(temp->traits());
    return text ? text->layoutRect : QRectF{};
}

QMatrix4x4 SelectedItemWrapper::textTransform() const
{
    const auto &temp = d->document->d->tempItem;
    if (!temp) {
        return {};
    }
    const auto &text = std::get<Traits::Text::Opt>(temp->traits());
    return text ? QMatrix4x4(text->transform) : QMatrix4x4{};
}

// The string text of the wrapped preview, or null when it is not a string.
static const Traits::Text *wrappedString(const HistoryItem::shared_ptr &temp)
{
    if (!temp) {
        return nullptr;
    }
    const auto &text = std::get<Traits::Text::Opt>(temp->traits());
    return text && text->index() == Traits::Text::String ? &*text : nullptr;
}

AnnotationTool::TextOrientation SelectedItemWrapper::textOrientation() const
{
    const auto *text = d->options.testFlag(AnnotationTool::TextOption) ? wrappedString(d->document->d->tempItem) : nullptr;
    return text && text->orientation == Traits::Text::Vertical ? AnnotationTool::VerticalText : AnnotationTool::HorizontalText;
}

void SelectedItemWrapper::setTextOrientation(AnnotationTool::TextOrientation orientation)
{
    auto &temp = d->document->d->tempItem;
    if (!d->options.testFlag(AnnotationTool::TextOption) || !temp || !d->canEditProperties() || textOrientation() == orientation) {
        return;
    }
    auto &text = std::get<Traits::Text::Opt>(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    text->orientation = orientation == AnnotationTool::VerticalText ? Traits::Text::Vertical : Traits::Text::Horizontal;
    Traits::reInitTraits(temp->traits());
    d->document->d->setRepaintRegion(temp->renderRect());
    Q_EMIT textOrientationChanged();
    Q_EMIT geometryPathChanged();
    Q_EMIT mousePathChanged();
    Q_EMIT d->document->selectionGeometryChanged();
}

int SelectedItemWrapper::textPositionAt(const QPointF &point) const
{
    const auto *text = wrappedString(d->document->d->tempItem);
    return text ? Traits::verticalTextLayout(text->font, text->text()).positionAt(point) : 0;
}

QRectF SelectedItemWrapper::textCursorRectangle(int position) const
{
    const auto *text = wrappedString(d->document->d->tempItem);
    return text ? Traits::verticalTextLayout(text->font, text->text()).cursorRect(position) : QRectF{};
}

QVariantList SelectedItemWrapper::textSelectionRectangles(int start, int end) const
{
    QVariantList result;
    if (const auto *text = wrappedString(d->document->d->tempItem)) {
        for (const auto &rect : Traits::verticalTextLayout(text->font, text->text()).selectionRects(start, end)) {
            result.append(rect);
        }
    }
    return result;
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
