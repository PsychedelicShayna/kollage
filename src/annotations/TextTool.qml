/* SPDX-FileCopyrightText: 2022 Marco Martin <mart@kde.org>
 * SPDX-FileCopyrightText: 2022 Noah Davis <noahadvs@gmail.com>
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */

import QtQuick
import QtQuick.Shapes
import QtQuick.Templates as T
import org.kde.kirigami as Kirigami
import org.kollage
import 'private' as P

AnimatedLoader {
    id: root
    required property AnnotationViewport viewport
    readonly property AnnotationDocument document: viewport.document
    readonly property bool shouldShow: enabled && !!document
        && !document.transformActive && !document.multipleSelection
        && (document.tool.options & AnnotationTool.TextOption) !== 0
        && (document.selectedItem.options & AnnotationTool.TextOption) !== 0
        && editableLayer

    function isEditableLayer(doc: AnnotationDocument, id: var): bool {
        return !!doc && id !== 0 && !doc.isLayerHidden(id)
            && !doc.isContentLocked(id) && !doc.isLayerLocked(id)
    }
    property bool editableLayer: false
    function updateEditableLayer(): void {
        editableLayer = !!document && isEditableLayer(document, document.primaryLayerId)
    }
    onDocumentChanged: updateEditableLayer()
    Connections {
        target: root.document
        function onSelectionChanged(): void { root.updateEditableLayer() }
        function onLayerLocksChanged(): void { root.updateEditableLayer() }
        function onLayerVisibilityChanged(): void { root.updateEditableLayer() }
    }
    onShouldShowChanged: {
        if (shouldShow) {
            item?.forceActiveFocus()
        }
    }

    state: shouldShow ? "active" : "inactive"

    sourceComponent: T.TextArea {
        id: textField
        property rect layoutRect
        property matrix4x4 authoredToViewport

        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true

        implicitWidth: layoutRect.width
        implicitHeight: layoutRect.height
        Binding on layoutRect {
            value: root.document.selectedItem.textLayoutRect
            restoreMode: Binding.RestoreNone
            when: root.shouldShow
        }
        Binding on authoredToViewport {
            value: {
                const document = root.document
                let matrix = document.renderTransform.times(document.selectedItem.textTransform)
                matrix.translate(Qt.vector3d(layoutRect.x, layoutRect.y, 0))
                return matrix
            }
            restoreMode: Binding.RestoreNone
            when: root.shouldShow
        }
        property color textColor
        Binding on textColor {
            value: root.document.selectedItem.fontColor
            restoreMode: Binding.RestoreNone
            when: root.shouldShow
        }
        color: Qt.rgba(textColor.r, textColor.g, textColor.b, 0)
        Binding on font {
            value: root.document.selectedItem.font
            restoreMode: Binding.RestoreNone
            when: root.shouldShow
        }
        // D35: vertical text is laid out by the document, not by this TextArea, which still
        // receives the input. Caret, selection and pointer use the document's own layout.
        readonly property bool vertical: root.shouldShow
            && root.document.selectedItem.textOrientation === AnnotationTool.VerticalText
        // Re-evaluated whenever the wrapped text, its font or orientation change.
        function verticalLayoutRevision(): var {
            return root.shouldShow ? [root.document.selectedItem.text, root.document.selectedItem.font, vertical] : []
        }
        readonly property rect verticalCursor: {
            verticalLayoutRevision()
            return vertical ? root.document.selectedItem.textCursorRectangle(cursorPosition) : Qt.rect(0, 0, 0, 0)
        }
        function moveVertically(position: int, select: bool): void {
            if (select) {
                moveCursorSelection(position, TextEdit.SelectCharacters)
            } else {
                cursorPosition = position
            }
        }
        // The loader can remain visible while fading out; stop accepting input immediately.
        enabled: root.shouldShow
        focus: true
        selectByMouse: !vertical
        selectionColor: vertical ? "transparent" : palette.highlight
        selectedTextColor: vertical ? "transparent" : palette.highlightedText
        cursorPosition: {
            const mapped = mapFromItem(root.viewport, root.viewport.pressPosition)
            return vertical ? root.document.selectedItem.textPositionAt(mapped) : positionAt(mapped.x, mapped.y)
        }
        Keys.onPressed: (event) => {
            if (!vertical) {
                return
            }
            const select = (event.modifiers & Qt.ShiftModifier) !== 0
            const cell = verticalCursor
            // Probe the middle of the target column: its left edge, computed as c * columnWidth,
            // can round to just below the boundary and land in the column before it.
            const middle = cell.x + cell.width / 2
            let target
            switch (event.key) {
            case Qt.Key_Up: target = Qt.point(middle, cell.y - cell.height); break
            case Qt.Key_Down: target = Qt.point(middle, cell.y + cell.height); break
            case Qt.Key_Left: target = Qt.point(middle - cell.width, cell.y); break
            case Qt.Key_Right: target = Qt.point(middle + cell.width, cell.y); break
            default: return
            }
            moveVertically(root.document.selectedItem.textPositionAt(target), select)
            event.accepted = true
        }
        Repeater {
            model: {
                textField.verticalLayoutRevision()
                return textField.vertical && textField.selectionStart !== textField.selectionEnd
                    ? root.document.selectedItem.textSelectionRectangles(textField.selectionStart, textField.selectionEnd) : []
            }
            delegate: Rectangle {
                required property rect modelData
                x: modelData.x
                y: modelData.y
                width: modelData.width
                height: modelData.height
                color: textField.palette.highlight
                opacity: 0.4
            }
        }
        MouseArea {
            // Left presses and drags only; the context menu still reaches the TextArea.
            anchors.fill: parent
            enabled: textField.vertical
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.IBeamCursor
            onPressed: (mouse) => {
                textField.forceActiveFocus(Qt.MouseFocusReason)
                textField.cursorPosition = root.document.selectedItem.textPositionAt(Qt.point(mouse.x, mouse.y))
            }
            onPositionChanged: (mouse) => {
                if (pressed) {
                    textField.moveVertically(root.document.selectedItem.textPositionAt(Qt.point(mouse.x, mouse.y)), true)
                }
            }
        }
        cursorDelegate: Item {
            id: cursor
            visible: textField.cursorVisible
            readonly property real thickness: Utils.clamp(Utils.dprRound(Math.max(1, fontMetrics.xHeight / 12), Screen.devicePixelRatio),
                                                          1 / Screen.devicePixelRatio) / root.viewport.scale
            Rectangle {
                visible: !textField.vertical
                // prevent the cursor from overlapping with the background
                x: {
                    const atStart = textField.cursorPosition === 0;
                    const atEnd = textField.cursorPosition === textField.length;
                    const atNewLine = !atEnd && textField.text.charAt(textField.cursorPosition) === '\n';
                    const afterNewLine = !atStart && textField.text.charAt(textField.cursorPosition - 1) === '\n';
                    if (!atStart && (atEnd || atNewLine) && !afterNewLine) {
                        return -width;
                    }
                    return 0;
                }
                // Ensure cursor is at least 1 physical pixel thick
                width: cursor.thickness
                height: parent.height
                color: Qt.rgba(textField.textColor.r, textField.textColor.g, textField.textColor.b, 1)
            }
            Rectangle {
                // The caret of vertical text runs across its column, at the top of its cell.
                visible: textField.vertical
                x: textField.verticalCursor.x - cursor.x
                y: textField.verticalCursor.y - cursor.y
                width: textField.verticalCursor.width
                height: cursor.thickness
                color: Qt.rgba(textField.textColor.r, textField.textColor.g, textField.textColor.b, 1)
            }
            Connections {
                target: textField
                function onCursorPositionChanged(): void {
                    if (textField.cursorVisible) {
                        Qt.callLater(blinkAnimation.restart)
                    }
                }
            }
            SequentialAnimation {
                id: blinkAnimation
                running: textField.cursorVisible
                loops: Animation.Infinite
                PropertyAction {
                    target: cursor
                    property: "visible"
                    value: true
                }
                PauseAnimation {
                    duration: Qt.styleHints.cursorFlashTime / 2
                }
                PropertyAction {
                    target: cursor
                    property: "visible"
                    value: false
                }
                PauseAnimation {
                    duration: Qt.styleHints.cursorFlashTime / 2
                }
            }
        }

        // Keep this in sync with the value used in Traits::createTextPath
        tabStopDistance: Math.round(fontMetrics.advanceWidth("x") * 8)
        // QPainter::drawText doesn't support rich text.
        // We could consider using QStaticText to add rich text support.
        // We probably shouldn't use QTextDocument because that's unnecessarily heavy.
        textFormat: TextEdit.PlainText
        // Keep in sync with Traits::Text::textFlags
        horizontalAlignment: TextEdit.AlignLeft
        verticalAlignment: TextEdit.AlignTop
        wrapMode: TextEdit.NoWrap

        // QPainter uses native antialiasing
        renderType: TextEdit.NativeRendering

        Binding on text {
            value: root.document.selectedItem.text
            restoreMode: Binding.RestoreNone
            when: root.shouldShow
        }
        onTextChanged: {
            if (!root.shouldShow || root.document.selectedItem.text === text) {
                return
            }
            const wasEmpty = root.document.selectedItem.text.length === 0
            root.document.selectedItem.text = text
            if (wasEmpty) {
                root.document.selectedItem.commitChanges()
            } else {
                commitChangesTimer.scheduledDocument = root.document
                commitChangesTimer.scheduledLayerId = root.document.primaryLayerId
                commitChangesTimer.restart()
            }
        }

        Keys.onDeletePressed: (event) => {
            event.accepted = root.shouldShow && text.length === 0
            if (event.accepted) {
                root.document.deleteSelectedItem()
            }
        }

        Timer {
            id: commitChangesTimer
            property AnnotationDocument scheduledDocument
            property var scheduledLayerId: 0
            interval: 250
            onTriggered: flush()

            function clear(): void {
                stop()
                scheduledDocument = null
                scheduledLayerId = 0
            }
            function flush(): void {
                const document = scheduledDocument
                const id = scheduledLayerId
                clear()
                if (root.isEditableLayer(document, id) && id === document.primaryLayerId
                    && !document.transformActive) {
                    document.selectedItem.commitChanges()
                }
            }
        }

        Connections {
            target: root.document
            function onSelectedItemWrapperChanged(): void {
                commitChangesTimer.clear()
            }
        }

        Connections {
            target: root
            function onDocumentChanged(): void {
                commitChangesTimer.flush()
                textField.select(0, 0)
            }
        }

        leftInset: -background.strokeWidth
        rightInset: -background.strokeWidth
        topInset: -background.strokeWidth
        bottomInset: -background.strokeWidth
        background: P.DashedOutline {
            pathHints: ShapePath.PathLinear
            strokeWidth: Utils.clamp(Utils.dprRound(1, Screen.devicePixelRatio),
                1 / Screen.devicePixelRatio) / Utils.combinedScale(textField.authoredToViewport) / root.viewport.scale
        }

        FontMetrics {
            id: fontMetrics
            font: textField.font
        }

        P.TextContextMenu {
            id: contextMenu
            target: textField
        }
        transform: Matrix4x4 { matrix: textField.authoredToViewport }
        onPressed: (event) => {
            if (event.button === Qt.RightButton) {
                contextMenu.popup(event.x, event.y)
            }
        }
        onPressAndHold: (event) => {
            if (event.flags !== Qt.MouseEventNotSynthesized) {
                contextMenu.popup(event.x, event.y)
            }
        }
        Component.onCompleted: if (root.shouldShow) forceActiveFocus()
    }
}

