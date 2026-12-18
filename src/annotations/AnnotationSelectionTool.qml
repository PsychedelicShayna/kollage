/*
 *  SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 *
 *  SPDX-License-Identifier: LGPL-2.0-or-later
 */

import QtQuick
import org.kde.kirigami as Kirigami
import org.kollage
import 'private' as P

AnimatedLoader {
    id: root
    required property AnnotationViewport viewport
    readonly property AnnotationDocument document: viewport.document
    readonly property bool showTransform: enabled && (document?.transformActive ?? false)
        && document.selectedItem.hasSelection
    readonly property bool shouldShow: enabled && !!document
        && (showTransform || document.tool.type === AnnotationTool.SelectTool
            && (viewport.rubberBandActive || document.selectedItem.hasSelection))
    property bool dragging: shouldShow && (item?.dragging ?? false)
    property bool hovered: shouldShow && (item?.hovered ?? false)

    function focusViewportForTransform(): void {
        if (showTransform && viewport.visible) {
            viewport.forceActiveFocus()
        }
    }
    onShowTransformChanged: focusViewportForTransform()

    state: shouldShow ? "active" : "inactive"

    sourceComponent: Item {
        readonly property bool dragging: tlHandle.dragging || tHandle.dragging || trHandle.dragging
            || lHandle.dragging || rHandle.dragging || blHandle.dragging || bHandle.dragging
            || brHandle.dragging || rotateHandle.dragging
        readonly property bool hovered: tlHandle.hovered || tHandle.hovered || trHandle.hovered
            || lHandle.hovered || rHandle.hovered || blHandle.hovered || bHandle.hovered
            || brHandle.hovered || rotateHandle.hovered

        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true

        enabled: root.shouldShow

        Rectangle {
            x: root.viewport.rubberBand.x
            y: root.viewport.rubberBand.y
            width: root.viewport.rubberBand.width
            height: root.viewport.rubberBand.height
            visible: root.viewport.rubberBandActive
            color: Qt.rgba(Kirigami.Theme.highlightColor.r, Kirigami.Theme.highlightColor.g,
                           Kirigami.Theme.highlightColor.b, 0.12)
            border.color: Kirigami.Theme.highlightColor
            border.width: 1 / Screen.devicePixelRatio
        }

        P.DashedOutline {
            id: outline
            svgPath: root.shouldShow ? root.document.selectionPath.svgPath : ""
            // Invisible when empty because of scaling/flickering issues when the path becomes empty
            visible: root.shouldShow && !root.document.selectionPath.empty
            strokeWidth: root.shouldShow ? Utils.clamp(Utils.dprRound(1, Screen.devicePixelRatio),
                1 / Screen.devicePixelRatio) / Utils.combinedScale(root.document.transform) / root.viewport.scale : 1
            transformOrigin: Item.TopLeft
            transform: Matrix4x4 {
                matrix: root.document?.renderTransform ?? Qt.matrix4x4()
            }
            containsMode: Outline.FillContains
            HoverHandler {
                enabled: root.showTransform
                cursorShape: Qt.SizeAllCursor
            }
        }

        component TransformHandle: P.Handle {
            id: handle
            readonly property bool rotating: edges === 0
            readonly property alias dragging: pointer.pressed
            readonly property alias hovered: pointer.containsMouse

            strokeWidth: 1 / Screen.devicePixelRatio / root.viewport.scale
            visualWidth: dprRoundEven(rotating ? Kirigami.Units.iconSizes.smallMedium
                : Kirigami.Units.iconSizes.small) / root.viewport.scale
            visualHeight: visualWidth
            x: rotating ? (parent.width - width) / 2
                : relativeXForEdges(parent, edges) + xOffsetForEdges(strokeWidth, edges)
            y: rotating ? -height - transformHandles.rotateGap
                : relativeYForEdges(parent, edges) + yOffsetForEdges(strokeWidth, edges)

            MouseArea {
                id: pointer
                property point lastDocumentPos
                property int effectiveEdges
                property point pivot

                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                hoverEnabled: true
                // Consume the press here, before the viewport can start a move or creation.
                preventStealing: true
                cursorShape: handle.rotating ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor)
                    : handle.cursorShapeForEdges(handle.edges)

                function documentPoint(mouse: MouseEvent): point {
                    const local = Utils.dprRound(mapToItem(root.viewport, mouse.x, mouse.y), Screen.devicePixelRatio)
                    const viewportRect = root.viewport.viewportRect
                    // Match viewport hit testing: apply the viewport offset before the inverse transform.
                    return root.document.inputTransform.map(Qt.point(local.x + viewportRect.x, local.y + viewportRect.y))
                }

                onPressed: (mouse) => {
                    if (!root.showTransform) {
                        mouse.accepted = false
                        return
                    }
                    root.viewport.forceActiveFocus(Qt.MouseFocusReason)
                    lastDocumentPos = documentPoint(mouse)
                    effectiveEdges = handle.edges
                    const bounds = root.document.selectionGeometryBounds
                    pivot = Qt.point(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2)
                }
                // D34: a released handle grows the canvas shown to contain the result.
                onReleased: root.document.growCanvasToSelection()
                onPositionChanged: (mouse) => {
                    if (!pressed || !root.showTransform) {
                        return
                    }
                    // Local coordinates move with the handle. Measure both positions in the document.
                    // A point read from a property is a live reference to it, so copy the numbers
                    // before the property is updated or the previous position becomes the current one.
                    const previous = Qt.point(lastDocumentPos.x, lastDocumentPos.y)
                    const current = documentPoint(mouse)
                    if (current.x === previous.x && current.y === previous.y) {
                        return
                    }
                    lastDocumentPos = current
                    if (!handle.rotating) {
                        const resize = Utils.handleResizeProperties(current.x - previous.x,
                            current.y - previous.y, effectiveEdges, root.document,
                            root.document.multipleSelection || root.document.selectedItem.image,
                            (mouse.modifiers & Qt.ControlModifier) !== 0)
                        if (resize.matrix !== undefined) {
                            effectiveEdges = resize.edges
                            root.document.applySelectionTransform(resize.matrix)
                        }
                        return
                    }

                    // Rotate about the centre the selection had when the handle was pressed. The
                    // document turns each step about the current centre, which moves as an uneven
                    // selection turns, so the step is conjugated back onto the fixed pivot.
                    const ax = previous.x - pivot.x
                    const ay = previous.y - pivot.y
                    const bx = current.x - pivot.x
                    const by = current.y - pivot.y
                    if ((ax === 0 && ay === 0) || (bx === 0 && by === 0)) {
                        return
                    }
                    // atan2(cross, dot) gives the signed incremental angle across the ±180° seam.
                    const angle = Math.atan2(ax * by - ay * bx, ax * bx + ay * by) * 180 / Math.PI
                    if (angle !== 0 && Number.isFinite(angle)) {
                        const bounds = root.document.selectionGeometryBounds
                        const cx = bounds.x + bounds.width / 2
                        const cy = bounds.y + bounds.height / 2
                        let matrix = Qt.matrix4x4()
                        matrix.translate(Qt.vector3d(pivot.x - cx, pivot.y - cy, 0))
                        matrix.rotate(angle, Qt.vector3d(0, 0, 1))
                        matrix.translate(Qt.vector3d(cx - pivot.x, cy - pivot.y, 0))
                        root.document.applySelectionTransform(matrix)
                    }
                }
            }
        }

        Item {
            id: transformHandles
            readonly property rect rect: root.showTransform
                ? root.document.renderTransform.mapRect(root.document.selectionBounds) : Qt.rect(0, 0, 0, 0)
            readonly property real rotateGap: Kirigami.Units.mediumSpacing / root.viewport.scale
            // Keep all eight resize targets separate even for tiny objects at low zoom.
            readonly property real minimumSpan: 2 * (tHandle.width + rotateGap)
            x: rect.x + (rect.width - width) / 2
            y: rect.y + (rect.height - height) / 2
            width: Math.max(rect.width, minimumSpan)
            height: Math.max(rect.height, minimumSpan)
            visible: root.showTransform
            enabled: visible

            P.Outline {
                anchors.fill: parent
                strokeColor: Kirigami.Theme.highlightColor
                strokeWidth: tHandle.strokeWidth
            }

            Rectangle {
                x: (parent.width - width) / 2
                y: rotateHandle.y + rotateHandle.height
                width: tHandle.strokeWidth
                height: parent.rotateGap
                color: Kirigami.Theme.highlightColor
            }

            TransformHandle {
                id: rotateHandle
                Accessible.name: qsTr("Rotate")

                Kirigami.Icon {
                    anchors.centerIn: parent
                    width: Kirigami.Units.iconSizes.small / root.viewport.scale
                    height: width
                    source: "transform-rotate"
                    isMask: true
                    color: rotateHandle.strokeColor
                }
            }
            TransformHandle {
                id: tlHandle
                edges: Qt.TopEdge | Qt.LeftEdge
            }
            TransformHandle {
                id: tHandle
                edges: Qt.TopEdge
            }
            TransformHandle {
                id: trHandle
                edges: Qt.TopEdge | Qt.RightEdge
            }
            TransformHandle {
                id: lHandle
                edges: Qt.LeftEdge
            }
            TransformHandle {
                id: rHandle
                edges: Qt.RightEdge
            }
            TransformHandle {
                id: blHandle
                edges: Qt.BottomEdge | Qt.LeftEdge
            }
            TransformHandle {
                id: bHandle
                edges: Qt.BottomEdge
            }
            TransformHandle {
                id: brHandle
                edges: Qt.BottomEdge | Qt.RightEdge
            }
        }
    }

    Component.onCompleted: focusViewportForTransform()
}


