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

    readonly property double safeTotalMs: Math.max(500, totalDurationMs)
    readonly property double minSpanMs: Math.min(500, safeTotalMs)
    readonly property real startFrac: Math.max(0.0, Math.min(1.0, trimStartMs / safeTotalMs))
    readonly property real endFrac: Math.max(startFrac, Math.min(1.0, trimEndMs / safeTotalMs))
    readonly property double trimmedMs: Math.max(0, trimEndMs - trimStartMs)
    readonly property bool isTrimmed: trimStartMs > 20 || trimEndMs < safeTotalMs - 20

    property bool draggingStart: false
    property bool draggingEnd: false

    spacing: 8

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

        readonly property real handleVisualW: 18
        readonly property real handleHitW: 44
        readonly property real trackH: 64
        readonly property real insetPx: handleVisualW
        readonly property real usablePx: Math.max(1.0, width - insetPx * 2.0)
        readonly property real startEdgePx: insetPx + root.startFrac * usablePx
        readonly property real endEdgePx: insetPx + root.endFrac * usablePx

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

        // Left ("In") Handle
        Item {
            width: trackContainer.handleHitW
            height: parent.height
            x: trackContainer.startEdgePx - width / 2

            Rectangle {
                anchors.centerIn: parent
                width: root.draggingStart ? 20 : 18
                height: 68
                topLeftRadius: 12
                bottomLeftRadius: 12
                topRightRadius: 6
                bottomRightRadius: 6
                color: root.draggingStart ? theme.tertiary : theme.primary

                Column {
                    anchors.centerIn: parent
                    spacing: 4
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 4
                            height: 4
                            radius: 2
                            color: theme.withAlpha(theme.inkOnPrimary, 0.9)
                        }
                    }
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeHorCursor
                preventStealing: true
                property real pressGlobalX: 0
                property double initialStartMs: 0
                onPressed: (mouse) => {
                    root.draggingStart = true
                    pressGlobalX = mapToGlobal(mouse.x, mouse.y).x
                    initialStartMs = root.trimStartMs
                }
                onPositionChanged: (mouse) => {
                    if (!pressed) return
                    var dx = mapToGlobal(mouse.x, mouse.y).x - pressGlobalX
                    var deltaMs = Math.round((dx / trackContainer.usablePx) * root.safeTotalMs)
                    var maxAllowed = Math.max(0, root.trimEndMs - root.minSpanMs)
                    var nextStart = Math.max(0, Math.min(maxAllowed, initialStartMs + deltaMs))
                    root.trimChanged(nextStart, root.trimEndMs)
                }
                onReleased: root.draggingStart = false
                onCanceled: root.draggingStart = false
            }
        }

        // Right ("Out") Handle
        Item {
            width: trackContainer.handleHitW
            height: parent.height
            x: trackContainer.endEdgePx - width / 2

            Rectangle {
                anchors.centerIn: parent
                width: root.draggingEnd ? 20 : 18
                height: 68
                topLeftRadius: 6
                bottomLeftRadius: 6
                topRightRadius: 12
                bottomRightRadius: 12
                color: root.draggingEnd ? theme.tertiary : theme.primary

                Column {
                    anchors.centerIn: parent
                    spacing: 4
                    Repeater {
                        model: 3
                        Rectangle {
                            width: 4
                            height: 4
                            radius: 2
                            color: theme.withAlpha(theme.inkOnPrimary, 0.9)
                        }
                    }
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeHorCursor
                preventStealing: true
                property real pressGlobalX: 0
                property double initialEndMs: 0
                onPressed: (mouse) => {
                    root.draggingEnd = true
                    pressGlobalX = mapToGlobal(mouse.x, mouse.y).x
                    initialEndMs = root.trimEndMs
                }
                onPositionChanged: (mouse) => {
                    if (!pressed) return
                    var dx = mapToGlobal(mouse.x, mouse.y).x - pressGlobalX
                    var deltaMs = Math.round((dx / trackContainer.usablePx) * root.safeTotalMs)
                    var minAllowed = Math.min(root.safeTotalMs, root.trimStartMs + root.minSpanMs)
                    var nextEnd = Math.max(minAllowed, Math.min(root.safeTotalMs, initialEndMs + deltaMs))
                    root.trimChanged(root.trimStartMs, nextEnd)
                }
                onReleased: root.draggingEnd = false
                onCanceled: root.draggingEnd = false
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true

        Text {
            text: "In " + vm.formatDuration(root.trimStartMs)
            font.family: theme.fontBody
            font.weight: Font.Bold
            font.pixelSize: 11
            color: root.draggingStart ? theme.primary : theme.inkOnSurfaceVariant
        }

        Item { Layout.fillWidth: true }

        Rectangle {
            visible: root.isTrimmed
            radius: height / 2
            color: theme.secondaryContainer
            implicitWidth: resetRow.implicitWidth + 20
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
                onClicked: root.trimChanged(0, root.safeTotalMs)
            }
        }

        Text {
            visible: !root.isTrimmed
            text: "Drag pink handles to trim"
            font.family: theme.fontBody
            font.weight: Font.Bold
            font.pixelSize: 11
            color: theme.withAlpha(theme.inkOnSurfaceVariant, 0.8)
        }

        Item { Layout.fillWidth: true }

        Text {
            text: "Out " + vm.formatDuration(root.trimEndMs)
            font.family: theme.fontBody
            font.weight: Font.Bold
            font.pixelSize: 11
            color: root.draggingEnd ? theme.primary : theme.inkOnSurfaceVariant
        }
    }
}
