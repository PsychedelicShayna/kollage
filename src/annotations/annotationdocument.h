/*
 *  SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 *
 *  SPDX-License-Identifier: LGPL-2.0-or-later
 */

#pragma once

#include "annotationtool.h"
#include "layerstore.h"

#include "kollage_export.h"
#include <QColor>
#include <QFont>
#include <QImage>
#include <QMatrix4x4>
#include <QObject>
#include <QVariant>
#include <qqmlregistration.h>

class AnnotationDocumentPrivate;
class SelectedItemWrapperPrivate;
class AnnotationTool;
class SelectedItemWrapper;
class AnnotationViewport;
class QPainter;

/*!
 * \inqmlmodule org.kollage
 * \qmltype AnnotationDocument
 * \brief This class is used to render an image with annotations.
 *
 * The annotations are vector graphics
 * and image effects created from a stack of history items that can be undone or redone.
 *
 * paint() and renderToImage() will be used by clients (e.g., AnnotationViewport) to render
 * their own content.
 *
 * There can be any amount of clients sharing the same AnnotationDocument.
 */
class KOLLAGE_EXPORT AnnotationDocument : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    /*!
     * \qmlproperty AnnotationTool AnnotationDocument::tool
     */
    Q_PROPERTY(AnnotationTool *tool READ tool CONSTANT)
    /*!
     * \qmlproperty SelectedItemWrapper AnnotationDocument::selectedItem
     */
    Q_PROPERTY(SelectedItemWrapper *selectedItem READ selectedItemWrapper NOTIFY selectedItemWrapperChanged)
    Q_PROPERTY(QVariantList selectedLayerIds READ selectedLayerIds NOTIFY selectionChanged)
    Q_PROPERTY(qulonglong primaryLayerId READ primaryLayerId NOTIFY selectionChanged)
    Q_PROPERTY(bool multipleSelection READ hasMultipleSelection NOTIFY selectionChanged)
    Q_PROPERTY(QRectF selectionBounds READ selectionBounds NOTIFY selectionGeometryChanged)
    Q_PROPERTY(QRectF selectionGeometryBounds READ selectionGeometryBounds NOTIFY selectionGeometryChanged)
    Q_PROPERTY(QPainterPath selectionPath READ selectionPath NOTIFY selectionGeometryChanged)
    Q_PROPERTY(bool mergeSelectionEnabled READ canMergeSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString mergeSelectionError READ mergeSelectionError NOTIFY selectionChanged)
    Q_PROPERTY(LayerModel *layerModel READ layerModel CONSTANT)
    Q_PROPERTY(bool autoJoinEnabled READ autoJoinEnabled WRITE setAutoJoinEnabled NOTIFY autoJoinEnabledChanged)
    Q_PROPERTY(bool strokesAsLayers READ strokesAsLayers WRITE setStrokesAsLayers NOTIFY strokesAsLayersChanged)
    Q_PROPERTY(bool transformActive READ transformActive NOTIFY transformActiveChanged)
    Q_PROPERTY(bool placementActive READ placementActive NOTIFY transformActiveChanged)
    Q_PROPERTY(int layerCount READ layerCount NOTIFY layerCountChanged)

    /*!
     * \qmlproperty int AnnotationDocument::redoStackDepth
     */
    Q_PROPERTY(int redoStackDepth READ redoStackDepth NOTIFY redoStackDepthChanged)
    /*!
     * \qmlproperty int AnnotationDocument::undoStackDepth
     */
    Q_PROPERTY(int undoStackDepth READ undoStackDepth NOTIFY undoStackDepthChanged)
    /*!
     * \qmlproperty rect AnnotationDocument::canvasRect
     */
    Q_PROPERTY(QRectF canvasRect READ canvasRect NOTIFY canvasRectChanged)
    /*!
     * \qmlproperty color AnnotationDocument::canvasBackground
     * The colour painted behind every layer.
     */
    Q_PROPERTY(QColor canvasBackground READ canvasBackground WRITE setCanvasBackground NOTIFY canvasBackgroundChanged)
    /*!
     * \qmlproperty size AnnotationDocument::imageSize
     */
    Q_PROPERTY(QSizeF imageSize READ imageSize NOTIFY imageSizeChanged)
    /*!
     * \qmlproperty real AnnotationDocument::imageDpr
     */
    Q_PROPERTY(qreal imageDpr READ imageDpr NOTIFY imageDprChanged)
    /*!
     * \qmlproperty matrix4x4 AnnotationDocument::transform
     */
    Q_PROPERTY(QMatrix4x4 transform READ transform NOTIFY transformChanged)
    /*!
     * \qmlproperty matrix4x4 AnnotationDocument::renderTransform
     */
    Q_PROPERTY(QMatrix4x4 renderTransform READ renderTransform NOTIFY transformChanged)
    /*!
     * \qmlproperty matrix4x4 AnnotationDocument::inputTransform
     */
    Q_PROPERTY(QMatrix4x4 inputTransform READ inputTransform NOTIFY transformChanged)

    /*!
     * \qmlproperty bool AnnotationDocument::modified
     *
     * This property holds whether the document has been modified by the user.
     *
     * By default, this property is false.
     */
    Q_PROPERTY(bool modified READ isModified WRITE setModified NOTIFY modifiedChanged)

public:
    /*!
     * \qmlproperty enumeration AnnotationDocument::ContinueOption
     * \value NoOptions
     * \value Snap
     * \value CenterResize
     */
    enum class ContinueOption {
        NoOptions = 0,
        Snap = 1,
        CenterResize = 1 << 1,
    };
    Q_DECLARE_FLAGS(ContinueOptions, ContinueOption)
    Q_FLAG(ContinueOption)

    /*!
     * \qmlproperty enumeration AnnotationDocument::RepaintType
     * \value NoTypes
     * \value BaseImage
     * \value Annotations
     * \value All
     */
    enum class RepaintType {
        NoTypes = 0,
        BaseImage = 1,
        Annotations = 1 << 1,
        All = BaseImage | Annotations,
    };
    Q_DECLARE_FLAGS(RepaintTypes, RepaintType)
    Q_FLAG(RepaintType)

    // Why a raster tool refused to paint into its target.
    enum PaintRejection {
        LayerHidden,
        LayerContentLocked,
        NoRasterLayer,
    };
    Q_ENUM(PaintRejection)

    explicit AnnotationDocument(QObject *parent = nullptr);
    ~AnnotationDocument();

    AnnotationTool *tool() const;
    SelectedItemWrapper *selectedItemWrapper() const;

    int undoStackDepth() const;
    int redoStackDepth() const;

    bool isModified() const;
    void setModified(bool modified = true);

    QRectF canvasRect() const;

    /// Image size in raw pixels
    QSizeF imageSize() const;

    // A cheap stand-in for the canvas contents: the bottom layer's pixels, or the background.
    // Callers only sample its border, so this deliberately avoids compositing the document.
    QImage canvasBaseSample() const;
    /// Image device pixel ratio
    qreal imageDpr() const;

    // The canvas area filled with the canvas background colour, without any layers.
    QImage canvasBackgroundImage() const;
    /// Replace the document contents with the given image: the canvas is resized to fit it and
    /// the image becomes the only layer. Cannot be undone. A null image or a canvas that cannot
    /// be allocated is rejected and leaves the document unchanged.
    bool setBaseImage(const QImage &image);
    QColor canvasBackground() const;
    void setCanvasBackground(const QColor &background);

    /*!
     * \qmlmethod bool AnnotationDocument::setBaseImage(string path)
     * Set the base image from the given file path. Unreadable files are rejected.
     */
    Q_INVOKABLE bool setBaseImage(const QString &path);

    /*!
     * \qmlmethod void AnnotationDocument::setBaseImage(url localFile)
     * Set the base image from the given local file URL.
     *
     * We only support local files because QImage can only load directly from local files.
     * This overload exists so that we don't have to convert URLs into path strings.
     */
    Q_INVOKABLE bool setBaseImage(const QUrl &localFile);

    /*!
     * \qmlmethod void AnnotationDocument::cropCanvas(rect cropRect)
     * Hide annotations that do not intersect with the rectangle and crop the image.
     */
    Q_INVOKABLE void cropCanvas(const QRectF &cropRect);
    Q_INVOKABLE bool resizeCanvas(const QRectF &rect);

    /*!
     * Get the whole image transform
     */
    QMatrix4x4 transform() const;

    // A transform that is good for rendering annotations
    QMatrix4x4 renderTransform() const;
    // A transform that is good for processing input for annotations
    QMatrix4x4 inputTransform() const;

    /*!
     * \qmlmethod void AnnotationDocument::applyTransform(matrix4x4 matrix)
     * Apply a transform and combine it with the existing transform.
     * This is not part of the `transform` property. It adds an item to
     * history and we don't want this to be rapidly called through bindings.
     */
    Q_INVOKABLE void applyTransform(const QMatrix4x4 &matrix);

    /*!
     * \qmlmethod void AnnotationDocument::clearAnnotations()
     * Remove every layer except the base image. Cannot be undone.
     */
    Q_INVOKABLE void clearAnnotations();

    /*!
     * \qmlmethod void AnnotationDocument::clear()
     * Remove every layer and reset the canvas to empty. Cannot be undone.
     */
    Q_INVOKABLE void clear();

    // Get an image containing just the annotations.
    // This is lazily computed based on an internal paint region of areas needing to be repainted.
    QImage annotationsImage() const;

    // The committed document. A cancelable transform or placement preview is not part of it.
    QImage renderToImage() const;

    /*!
     * \qmlmethod bool AnnotationDocument::saveImage(string path)
     * Render to an image and save it to the given path.
     */
    Q_INVOKABLE bool saveImage(const QString &path) const;

    // Insert an image as a new layer and start a placement session on it: Enter (or any
    // command that needs settled state) places it as one undo step, Esc removes it.
    LayerId insertImage(const QImage &image, const QRectF &targetRect);
    Q_INVOKABLE LayerId insertImage(const QImage &image, const QPointF &topLeft);
    Q_INVOKABLE LayerId embedImage(const QImage &image, const QRectF &targetRect);
    // D34, the two answers to "Fit canvas to image?" for the image being placed. Both only
    // change the placement preview: Enter records them with it, Esc takes them back. An id that
    // is not the placement in progress is ignored and returns false.
    // Yes: grow the canvas to contain the image at 1:1.
    Q_INVOKABLE bool fitCanvasToLayer(LayerId layerId);
    // No: scale the image down uniformly and move it so that it lies inside the canvas.
    Q_INVOKABLE bool scaleLayerToCanvas(LayerId layerId);
    // D34: while a transform or placement session is open, grow the canvas shown to contain the
    // selection. Called when a drag of the selection is released; the committed canvas grows
    // only when the session is recorded. Returns whether the canvas shown now contains it.
    Q_INVOKABLE bool growCanvasToSelection();

    // True when there is an item at the end of the undo stack and it is invalid.
    bool isCurrentItemValid() const;

    /*!
     * \qmlmethod void AnnotationDocument::undo()
     * During a placement, transform session or ordinary move, undo cancels that and nothing more.
     */
    Q_INVOKABLE void undo();
    /*!
     * void AnnotationDocument::redo()
     * Does nothing while a placement, transform session, move or gesture is still open.
     */
    Q_INVOKABLE void redo();

    // For starting a new item
    void beginItem(const QPointF &point);
    void continueItem(const QPointF &point, AnnotationDocument::ContinueOptions options = ContinueOption::NoOptions);
    void finishItem();
    LayerModel *layerModel() const;
    int layerCount() const;
    bool autoJoinEnabled() const;
    void setAutoJoinEnabled(bool enabled);
    bool strokesAsLayers() const;
    void setStrokesAsLayers(bool enabled);

    // For managing an existing item
    /*!
     * \qmlmethod void AnnotationDocument::selectItem(rect rect)
     */
    Q_INVOKABLE void selectItem(const QRectF &rect);
    /*!
     * \qmlmethod void AnnotationDocument::deselectItem()
     */
    Q_INVOKABLE void deselectItem();
    /*!
     * \qmlmethod void AnnotationDocument::deleteSelectedItem()
     * Delete every selected, unlocked layer as one undo step. During a placement it removes the
     * image being placed instead, as Esc would.
     */
    Q_INVOKABLE void deleteSelectedItem();
    Q_INVOKABLE void toggleItemSelection(const QRectF &rect);
    Q_INVOKABLE void selectItems(const QRectF &rect);
    Q_INVOKABLE void toggleLayerSelection(LayerId id);
    Q_INVOKABLE void applySelectionTransform(const QMatrix4x4 &matrix);
    Q_INVOKABLE bool commitSelectionTransform();
    Q_INVOKABLE bool beginSelectionTransform();
    Q_INVOKABLE void cancelSelectionTransform();
    bool transformActive() const;
    bool placementActive() const;
    QVariantList selectedLayerIds() const;
    LayerId primaryLayerId() const;
    bool hasMultipleSelection() const;
    QRectF selectionBounds() const;
    QRectF selectionGeometryBounds() const;
    bool canMergeSelection() const;
    QString mergeSelectionError() const;
    Q_INVOKABLE LayerId mergeSelectedItems();
    QPainterPath selectionPath() const;
    QList<LayerId> itemsAt(const QRectF &rect) const;
    LayerId selectedLayerId() const;
    Q_INVOKABLE void selectLayer(LayerId id);
    Q_INVOKABLE void bringForward(LayerId id);
    Q_INVOKABLE void sendBackward(LayerId id);
    Q_INVOKABLE void bringToFront(LayerId id);
    Q_INVOKABLE void sendToBack(LayerId id);
    Q_INVOKABLE bool moveLayer(LayerId id, qsizetype destinationIndex);
    Q_INVOKABLE LayerId createRasterLayer();
    Q_INVOKABLE void rasterizeLayer(LayerId id);

    Q_INVOKABLE bool isLayerLocked(LayerId id) const;
    Q_INVOKABLE bool isContentLocked(LayerId id) const;
    Q_INVOKABLE bool isPropertyLocked(LayerId id) const;
    Q_INVOKABLE bool isLayerHidden(LayerId id) const;
    Q_INVOKABLE void setLayerHidden(LayerId id, bool hidden);
    Q_INVOKABLE void setLayerLocked(LayerId id, bool locked);
    Q_INVOKABLE void setContentLocked(LayerId id, bool locked);
    Q_INVOKABLE void setPropertyLocked(LayerId id, bool locked);
Q_SIGNALS:
    void selectedItemWrapperChanged();
    void selectionChanged();
    void selectionGeometryChanged();
    void transformActiveChanged();
    void autoJoinEnabledChanged();
    void strokesAsLayersChanged();
    void undoStackDepthChanged();
    void layerLocksChanged();
    void layerCountChanged();
    void layerVisibilityChanged(LayerId id);
    void rasterizeRequired(LayerId id);
    void paintRejected(LayerId id, AnnotationDocument::PaintRejection reason);
    void canvasBackgroundChanged();
    void layersAboutToReset();
    void layersReset();
    void redoStackDepthChanged();
    void canvasRectChanged();
    void imageSizeChanged();
    void imageDprChanged();
    void transformChanged();
    void modifiedChanged();
    void repaintNeeded(AnnotationDocument::RepaintTypes types);

private:
    friend class AnnotationDocumentPrivate;
    friend class SelectedItemWrapper;
    friend class SelectedItemWrapperPrivate;
    friend class AnnotationViewport;
    friend class LayerModel;
    friend class AnnotationModelTest; // Inspects what history keeps for a stroke.

    std::unique_ptr<AnnotationDocumentPrivate> d;
};

/*!
 * When the user selects an existing shape with the mouse, this wraps all the parameters of the associated item, so that they can be modified from QML
 */
class KOLLAGE_EXPORT SelectedItemWrapper : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by AnnotationDocument")

    // These three describe whatever item is currently wrapped, so they change with it. They
    // are not CONSTANT: the wrapper object itself is never replaced, so a binding against a
    // constant property would keep reporting the first selection the document ever had.
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectedItemChanged)
    Q_PROPERTY(bool image READ isImage NOTIFY selectedItemChanged)
    Q_PROPERTY(AnnotationTool::Options options READ options NOTIFY selectedItemChanged)
    Q_PROPERTY(int strokeWidth READ strokeWidth WRITE setStrokeWidth NOTIFY strokeWidthChanged)
    Q_PROPERTY(QColor strokeColor READ strokeColor WRITE setStrokeColor NOTIFY strokeColorChanged)
    Q_PROPERTY(QColor fillColor READ fillColor WRITE setFillColor NOTIFY fillColorChanged)
    Q_PROPERTY(qreal strength READ strength WRITE setStrength NOTIFY strengthChanged)
    Q_PROPERTY(QFont font READ font WRITE setFont NOTIFY fontChanged)
    Q_PROPERTY(QColor fontColor READ fontColor WRITE setFontColor NOTIFY fontColorChanged)
    Q_PROPERTY(int number READ number WRITE setNumber NOTIFY numberChanged)
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    Q_PROPERTY(bool shadow READ hasShadow WRITE setShadow NOTIFY shadowChanged)
    Q_PROPERTY(QPainterPath geometryPath READ geometryPath NOTIFY geometryPathChanged)
    Q_PROPERTY(QPainterPath mousePath READ mousePath NOTIFY mousePathChanged)
    Q_PROPERTY(QMatrix4x4 transform READ transform NOTIFY transformChanged)
    // Authored text bounds and the authored-to-document transform, so an editor can overlay
    // rotated or scaled text exactly.
    Q_PROPERTY(QRectF textLayoutRect READ textLayoutRect NOTIFY geometryPathChanged)
    Q_PROPERTY(QMatrix4x4 textTransform READ textTransform NOTIFY geometryPathChanged)
    // D35. Text objects only; the tool's orientation only decides how new text starts.
    Q_PROPERTY(AnnotationTool::TextOrientation textOrientation READ textOrientation WRITE setTextOrientation NOTIFY textOrientationChanged)

public:
    SelectedItemWrapper(AnnotationDocument *document);
    ~SelectedItemWrapper();

    // Transform the item with the given matrix.
    // The argument will be combined with the existing transform.
    // The origin will be the center of the geometry path bounding rect.
    Q_INVOKABLE void applyTransform(const QMatrix4x4 &matrix);

    // Pushes the temporary item to history and sets the selected item as the temporary item parent.
    // Returns whether the commit actually happened.
    Q_INVOKABLE bool commitChanges();

    bool hasSelection() const;
    bool isImage() const;

    AnnotationTool::Options options() const;

    int strokeWidth() const;
    void setStrokeWidth(int width);

    QColor strokeColor() const;
    void setStrokeColor(const QColor &color);

    QColor fillColor() const;
    void setFillColor(const QColor &color);

    qreal strength() const;
    void setStrength(qreal strength);

    QFont font() const;
    void setFont(const QFont &font);

    QColor fontColor() const;
    void setFontColor(const QColor &color);

    int number() const;
    void setNumber(int number);

    QString text() const;
    void setText(const QString &text);

    bool hasShadow() const;
    void setShadow(bool shadow);

    QPainterPath geometryPath() const;
    QPainterPath mousePath() const;

    // The combination of all transforms applied directly to this item.
    // This is needed to know how much this item has changed.
    QMatrix4x4 transform() const;
    QRectF textLayoutRect() const;
    QMatrix4x4 textTransform() const;

    AnnotationTool::TextOrientation textOrientation() const;
    void setTextOrientation(AnnotationTool::TextOrientation orientation);
    // The vertical text layout the document draws, for an editor overlay. Coordinates are relative
    // to textLayoutRect's top-left, positions are UTF-16 offsets. Only meaningful for vertical text.
    Q_INVOKABLE int textPositionAt(const QPointF &point) const;
    // The cell box whose top edge is the caret at this position.
    Q_INVOKABLE QRectF textCursorRectangle(int position) const;
    // One rectangle per column that [start, end) touches.
    Q_INVOKABLE QVariantList textSelectionRectangles(int start, int end) const;

Q_SIGNALS:
    void strokeWidthChanged();
    void strokeColorChanged();
    void fillColorChanged();
    void strengthChanged();
    void fontChanged();
    void fontColorChanged();
    void numberChanged();
    void textChanged();
    void shadowChanged();
    void geometryPathChanged();
    void mousePathChanged();
    void transformChanged();
    // The wrapped item changed, including to or from no item at all. Declared last so that
    // adding it leaves the existing signal indices, and therefore the library's ABI, alone.
    void selectedItemChanged();
    void textOrientationChanged();

private:
    friend class AnnotationDocument;
    friend class AnnotationDocumentPrivate;
    friend class SelectedItemWrapperPrivate;
    friend class AnnotationViewport;
    std::unique_ptr<SelectedItemWrapperPrivate> d;
};

QDebug operator<<(QDebug debug, const SelectedItemWrapper *);

Q_DECLARE_OPERATORS_FOR_FLAGS(AnnotationDocument::ContinueOptions)
Q_DECLARE_OPERATORS_FOR_FLAGS(AnnotationDocument::RepaintTypes)
