import QtQuick
import QtQuick.Layouts

ColumnLayout {
    id: root
    required property var theme
    required property var vm

    property var thumbnails: []
    property double totalDurationMs: 2000
    property double trimStartMs: 0
    property double trimEndMs: 2000
    property double projectedOutputDurationMs: 8000

    signal trimChanged(double startMs, double endMs)
    signal startInputSubmitted(string text)
    signal endInputSubmitted(string text)

    readonly property double safeTotalMs: Math.max(500, totalDurationMs)
    readonly property double minSpanMs: Math.min(500, safeTotalMs)
    readonly property real startFrac: Math.max(0.0, Math.min(1.0, trimStartMs / safeTotalMs))
    readonly property real endFrac: Math.max(startFrac, Math.min(1.0, trimEndMs / safeTotalMs))
    readonly property double trimmedMs: Math.max(0, trimEndMs - trimStartMs)
    readonly property bool isTrimmed: trimStartMs > 20 || trimEndMs < safeTotalMs - 20
    readonly property double nudgeStepMs: safeTotalMs >= 120000 ? 1000 : 500
    readonly property string nudgeStepLabel: nudgeStepMs >= 1000 ? "1s" : "0.5s"

    property bool draggingStart: false
    property bool draggingEnd: false

    component TrimTimestampBox: Rectangle {
        id: box
        required property var boxTheme
        required property string titleLabel
        required property string formattedValue
        required property bool highlighted
        required property string nudgeLabel
        signal submitted(string text)
        signal nudged(int direction)

        Layout.fillWidth: true
        implicitHeight: boxCol.implicitHeight + 14
        radius: 16
        color: boxTheme.surfaceContainerHigh
        border.width: (inputField.activeFocus || box.highlighted) ? 1.5 : 1
        border.color: (inputField.activeFocus || box.highlighted) ? boxTheme.primary : boxTheme.outlineVariant

        onFormattedValueChanged: {
            if (!inputField.activeFocus) {
                inputField.text = box.formattedValue
                inputField.dirty = false
            }
        }

        ColumnLayout {
            id: boxCol
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            anchors.topMargin: 7
            anchors.bottomMargin: 7
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                Text {
                    text: box.titleLabel
                    font.family: boxTheme.fontBody
                    font.weight: Font.Bold
                    font.pixelSize: 11
                    color: (inputField.activeFocus || box.highlighted) ? boxTheme.primary : boxTheme.inkOnSurfaceVariant
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "\u00B1" + box.nudgeLabel
                    font.family: boxTheme.fontBody
                    font.weight: Font.Medium
                    font.pixelSize: 10
                    color: boxTheme.withAlpha(boxTheme.inkOnSurfaceVariant, 0.72)
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Rectangle {
                    width: 28
                    height: 28
                    radius: 10
                    color: decMouse.containsMouse ? boxTheme.primaryContainer : boxTheme.surfaceContainerLow
                    border.width: 1
                    border.color: boxTheme.outlineVariant

                    Text {
                        anchors.centerIn: parent
                        text: "\u2212"
                        font.family: boxTheme.fontDisplay
                        font.weight: Font.Bold
                        font.pixelSize: 15
                        color: decMouse.containsMouse ? boxTheme.primary : boxTheme.inkOnSurface
                    }

                    MouseArea {
                        id: decMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            box.forceActiveFocus()
                            box.nudged(-1)
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: 28
                    radius: 10
                    color: boxTheme.surface
                    border.width: inputField.activeFocus ? 1.5 : 1
                    border.color: inputField.activeFocus ? boxTheme.primary : boxTheme.withAlpha(boxTheme.outlineVariant, 0.7)

                    TextInput {
                        id: inputField
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        verticalAlignment: TextInput.AlignVCenter
                        horizontalAlignment: TextInput.AlignHCenter
                        font.family: boxTheme.fontBody
                        font.weight: Font.Bold
                        font.pixelSize: 13
                        color: boxTheme.inkOnSurface
                        selectionColor: boxTheme.primaryContainer
                        selectedTextColor: boxTheme.inkOnPrimaryContainer
                        selectByMouse: true
                        maximumLength: 18

                        property bool dirty: false

                        function commitEdit() {
                            if (dirty) {
                                dirty = false
                                box.submitted(text)
                            }
                            text = box.formattedValue
                        }

                        Component.onCompleted: text = box.formattedValue
                        onTextEdited: dirty = true
                        onAccepted: {
                            commitEdit()
                            box.forceActiveFocus()
                        }
                        onEditingFinished: commitEdit()
                        onActiveFocusChanged: {
                            if (activeFocus) {
                                dirty = false
                                selectAll()
                            } else {
                                commitEdit()
                            }
                        }
                        Keys.onEscapePressed: {
                            dirty = false
                            text = box.formattedValue
                            box.forceActiveFocus()
                        }
                    }
                }

                Rectangle {
                    width: 28
                    height: 28
                    radius: 10
                    color: incMouse.containsMouse ? boxTheme.primaryContainer : boxTheme.surfaceContainerLow
                    border.width: 1
                    border.color: boxTheme.outlineVariant

                    Text {
                        anchors.centerIn: parent
                        text: "+"
                        font.family: boxTheme.fontDisplay
                        font.weight: Font.Bold
                        font.pixelSize: 15
                        color: incMouse.containsMouse ? boxTheme.primary : boxTheme.inkOnSurface
                    }

                    MouseArea {
                        id: incMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            box.forceActiveFocus()
                            box.nudged(1)
                        }
                    }
                }
            }
        }
    }

    spacing: 10

    RowLayout {
        Layout.fillWidth: true

        Text {
            text: "Trim Highlight"
            font.family: theme.fontDisplay
            font.weight: Font.Medium
            font.pixelSize: 16
            color: theme.inkOnSurface
        }

        Item { Layout.fillWidth: true }

        Rectangle {
            visible: root.isTrimmed
            radius: height / 2
            color: theme.secondaryContainer
            implicitWidth: resetRow.implicitWidth + 18
            implicitHeight: resetRow.implicitHeight + 8

            Row {
                id: resetRow
                anchors.centerIn: parent
                spacing: 4
                PurrMoIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "RestartAlt"
                    color: theme.inkOnSecondaryContainer
                    size: 14
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Full Clip"
                    font.family: theme.fontBody
                    font.weight: Font.Bold
                    font.pixelSize: 11
                    color: theme.inkOnSecondaryContainer
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    root.forceActiveFocus()
                    root.trimChanged(0, root.safeTotalMs)
                }
            }
        }

        Rectangle {
            radius: height / 2
            color: theme.tertiaryContainer
            implicitWidth: durSummaryText.implicitWidth + 20
            implicitHeight: durSummaryText.implicitHeight + 8

            Text {
                id: durSummaryText
                anchors.centerIn: parent
                text: vm.formatDuration(root.trimmedMs) + " \u2192 " + vm.formatDuration(root.projectedOutputDurationMs)
                font.family: theme.fontBody
                font.weight: Font.Bold
                font.pixelSize: 12
                color: theme.inkOnTertiaryContainer
            }
        }
    }

    Item {
        id: trackContainer
        Layout.fillWidth: true
        Layout.preferredHeight: 74

        readonly property real handleVisualW: 20
        readonly property real handleHitW: 40
        readonly property real trackH: 64
        readonly property real insetPx: handleVisualW
        readonly property real usablePx: Math.max(1.0, width - insetPx * 2.0)
        readonly property real startEdgePx: insetPx + root.startFrac * usablePx
        readonly property real endEdgePx: insetPx + root.endFrac * usablePx

        function xToMs(px) {
            var frac = Math.max(0.0, Math.min(1.0, (px - insetPx) / usablePx))
            return Math.round(frac * root.safeTotalMs)
        }

        // Filmstrip visual track
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: trackContainer.handleVisualW / 2
            anchors.rightMargin: trackContainer.handleVisualW / 2
            height: trackContainer.trackH
            radius: 16
            color: theme.surfaceContainerHigh
            border.width: 1.5
            border.color: theme.outlineVariant
            clip: true

            Row {
                anchors.fill: parent
                Repeater {
                    model: root.thumbnails
                    delegate: Image {
                        width: parent.width / Math.max(1, root.thumbnails.length)
                        height: parent.height
                        source: modelData
                        fillMode: Image.PreserveAspectCrop
                        asynchronous: true
                    }
                }
            }

            // Left excluded wing
            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                width: Math.max(0, parent.width * root.startFrac)
                color: "#AD210D17"
                visible: root.startFrac > 0.002
            }

            // Right excluded wing
            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.right: parent.right
                width: Math.max(0, parent.width * (1.0 - root.endFrac))
                color: "#AD210D17"
                visible: (1.0 - root.endFrac) > 0.002
            }

            // Active border frame
            Rectangle {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: parent.width * root.startFrac
                width: Math.max(4, parent.width * (root.endFrac - root.startFrac))
                color: "transparent"
                radius: 6
                border.width: 3
                border.color: theme.primary
            }
        }

        // Click-anywhere or drag on timeline to snap the nearest handle cleanly
        MouseArea {
            z: 1
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            preventStealing: true
            property string activeSide: ""

            function updateSideAtX(trackX) {
                var targetMs = trackContainer.xToMs(trackX)
                if (activeSide === "start") {
                    var maxAllowed = Math.max(0, root.trimEndMs - root.minSpanMs)
                    root.trimChanged(Math.max(0, Math.min(maxAllowed, targetMs)), root.trimEndMs)
                } else if (activeSide === "end") {
                    var minAllowed = Math.min(root.safeTotalMs, root.trimStartMs + root.minSpanMs)
                    root.trimChanged(root.trimStartMs, Math.max(minAllowed, Math.min(root.safeTotalMs, targetMs)))
                }
            }

            onPressed: (mouse) => {
                trackContainer.forceActiveFocus()
                var dStart = Math.abs(mouse.x - trackContainer.startEdgePx)
                var dEnd = Math.abs(mouse.x - trackContainer.endEdgePx)
                activeSide = (dStart <= dEnd) ? "start" : "end"
                root.draggingStart = (activeSide === "start")
                root.draggingEnd = (activeSide === "end")
                updateSideAtX(mouse.x)
            }
            onPositionChanged: (mouse) => {
                if (!pressed) return
                updateSideAtX(mouse.x)
            }
            onReleased: {
                activeSide = ""
                root.draggingStart = false
                root.draggingEnd = false
            }
            onCanceled: {
                activeSide = ""
                root.draggingStart = false
                root.draggingEnd = false
            }
        }

        // Left ("In") Handle
        Item {
            z: (root.draggingStart || startMouse.containsMouse) ? 4 : 2
            width: trackContainer.handleHitW
            height: parent.height
            x: trackContainer.startEdgePx - width / 2

            Rectangle {
                anchors.centerIn: parent
                width: (root.draggingStart || startMouse.containsMouse) ? 22 : trackContainer.handleVisualW
                height: (root.draggingStart || startMouse.containsMouse) ? 72 : 68
                topLeftRadius: 12
                bottomLeftRadius: 12
                topRightRadius: 6
                bottomRightRadius: 6
                color: root.draggingStart
                           ? theme.tertiary
                           : (startMouse.containsMouse ? theme.withAlpha(theme.primary, 0.92) : theme.primary)
                border.width: (root.draggingStart || startMouse.containsMouse) ? 1.5 : 0
                border.color: theme.inkOnPrimary

                Column {
                    anchors.centerIn: parent
                    spacing: 4
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 4
                            height: 4
                            radius: 2
                            color: theme.withAlpha(theme.inkOnPrimary, 0.95)
                        }
                    }
                }
            }

            MouseArea {
                id: startMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.SizeHorCursor
                preventStealing: true
                property real grabOffsetPx: 0
                onPressed: (mouse) => {
                    trackContainer.forceActiveFocus()
                    root.draggingStart = true
                    var pt = mapToItem(trackContainer, mouse.x, mouse.y)
                    grabOffsetPx = pt.x - trackContainer.startEdgePx
                }
                onPositionChanged: (mouse) => {
                    if (!pressed) return
                    var pt = mapToItem(trackContainer, mouse.x, mouse.y)
                    var targetMs = trackContainer.xToMs(pt.x - grabOffsetPx)
                    var maxAllowed = Math.max(0, root.trimEndMs - root.minSpanMs)
                    var nextStart = Math.max(0, Math.min(maxAllowed, targetMs))
                    root.trimChanged(nextStart, root.trimEndMs)
                }
                onReleased: root.draggingStart = false
                onCanceled: root.draggingStart = false
            }
        }

        // Right ("Out") Handle
        Item {
            z: (root.draggingEnd || endMouse.containsMouse) ? 4 : 3
            width: trackContainer.handleHitW
            height: parent.height
            x: trackContainer.endEdgePx - width / 2

            Rectangle {
                anchors.centerIn: parent
                width: (root.draggingEnd || endMouse.containsMouse) ? 22 : trackContainer.handleVisualW
                height: (root.draggingEnd || endMouse.containsMouse) ? 72 : 68
                topLeftRadius: 6
                bottomLeftRadius: 6
                topRightRadius: 12
                bottomRightRadius: 12
                color: root.draggingEnd
                           ? theme.tertiary
                           : (endMouse.containsMouse ? theme.withAlpha(theme.primary, 0.92) : theme.primary)
                border.width: (root.draggingEnd || endMouse.containsMouse) ? 1.5 : 0
                border.color: theme.inkOnPrimary

                Column {
                    anchors.centerIn: parent
                    spacing: 4
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 4
                            height: 4
                            radius: 2
                            color: theme.withAlpha(theme.inkOnPrimary, 0.95)
                        }
                    }
                }
            }

            MouseArea {
                id: endMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.SizeHorCursor
                preventStealing: true
                property real grabOffsetPx: 0
                onPressed: (mouse) => {
                    trackContainer.forceActiveFocus()
                    root.draggingEnd = true
                    var pt = mapToItem(trackContainer, mouse.x, mouse.y)
                    grabOffsetPx = pt.x - trackContainer.endEdgePx
                }
                onPositionChanged: (mouse) => {
                    if (!pressed) return
                    var pt = mapToItem(trackContainer, mouse.x, mouse.y)
                    var targetMs = trackContainer.xToMs(pt.x - grabOffsetPx)
                    var minAllowed = Math.min(root.safeTotalMs, root.trimStartMs + root.minSpanMs)
                    var nextEnd = Math.max(minAllowed, Math.min(root.safeTotalMs, targetMs))
                    root.trimChanged(root.trimStartMs, nextEnd)
                }
                onReleased: root.draggingEnd = false
                onCanceled: root.draggingEnd = false
            }
        }
    }

    // Two direct Start / End timestamp input boxes with fine nudge controls
    RowLayout {
        Layout.fillWidth: true
        spacing: 10

        TrimTimestampBox {
            boxTheme: root.theme
            titleLabel: "Trim Start (In)"
            formattedValue: vm.formatTrimTimestamp(root.trimStartMs)
            highlighted: root.draggingStart
            nudgeLabel: root.nudgeStepLabel
            onSubmitted: (text) => root.startInputSubmitted(text)
            onNudged: (dir) => {
                var maxAllowed = Math.max(0, root.trimEndMs - root.minSpanMs)
                var nextStart = Math.max(0, Math.min(maxAllowed, root.trimStartMs + dir * root.nudgeStepMs))
                root.trimChanged(nextStart, root.trimEndMs)
            }
        }

        TrimTimestampBox {
            boxTheme: root.theme
            titleLabel: "Trim End (Out)"
            formattedValue: vm.formatTrimTimestamp(root.trimEndMs)
            highlighted: root.draggingEnd
            nudgeLabel: root.nudgeStepLabel
            onSubmitted: (text) => root.endInputSubmitted(text)
            onNudged: (dir) => {
                var minAllowed = Math.min(root.safeTotalMs, root.trimStartMs + root.minSpanMs)
                var nextEnd = Math.max(minAllowed, Math.min(root.safeTotalMs, root.trimEndMs + dir * root.nudgeStepMs))
                root.trimChanged(root.trimStartMs, nextEnd)
            }
        }
    }

    Text {
        Layout.fillWidth: true
        horizontalAlignment: Text.AlignHCenter
        text: "Drag handles, click the bar, or type Start / End time (e.g. 12.5 or 1:30)"
        font.family: theme.fontBody
        font.weight: Font.Medium
        font.pixelSize: 11
        color: theme.withAlpha(theme.inkOnSurfaceVariant, 0.8)
        elide: Text.ElideRight
    }
}
