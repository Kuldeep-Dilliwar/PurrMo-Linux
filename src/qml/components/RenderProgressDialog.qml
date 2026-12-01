import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    required property var theme
    required property var progress
    property int queuedWaitingCount: 0

    signal minimizeRequested()
    signal cancelRequested()

    modal: true
    focus: true
    closePolicy: Popup.NoAutoClose
    anchors.centerIn: Overlay.overlay

    Shortcut {
        sequence: "Escape"
        enabled: root.visible
        onActivated: root.minimizeRequested()
    }
    width: Math.min(440, parent ? parent.width - 36 : 420)
    height: contentCol.implicitHeight + 48
    padding: 0

    background: Rectangle {
        radius: 30
        color: theme.surfaceContainerLow
        border.width: 1
        border.color: theme.outlineVariant
    }

    Overlay.modal: Rectangle {
        color: "#881B1116"
    }

    ColumnLayout {
        id: contentCol
        anchors.fill: parent
        anchors.margins: 24
        spacing: 0

        // Floating sleepy kitten illustration
        Item {
            Layout.alignment: Qt.AlignHCenter
            width: 136
            height: 146

            RoundedImage {
                id: catImg
                width: 136
                height: 136
                radius: 28
                anchors.horizontalCenter: parent.horizontalCenter
                y: 5
                source: "qrc:/images/img_purrmo_rendering_cat.webp"
                fillMode: Image.PreserveAspectCrop

                SequentialAnimation on y {
                    loops: Animation.Infinite
                    running: root.visible
                    NumberAnimation { from: 0; to: 10; duration: 1500; easing.type: Easing.InOutSine }
                    NumberAnimation { from: 10; to: 0; duration: 1500; easing.type: Easing.InOutSine }
                }
            }
        }

        Item { Layout.preferredHeight: 10 }

        Text {
            Layout.fillWidth: true
            text: "Weaving Silky Frames\u2026"
            font.family: theme.fontDisplay
            font.weight: Font.DemiBold
            font.pixelSize: 22
            color: theme.inkOnSurface
            horizontalAlignment: Text.AlignHCenter
        }

        Item { Layout.preferredHeight: 4 }

        Text {
            Layout.fillWidth: true
            text: root.progress ? (root.progress.stageLabel || "Computing optical flow & GPU frame warp") : ""
            font.family: theme.fontBody
            font.weight: Font.Medium
            font.pixelSize: 14
            color: theme.inkOnSurfaceVariant
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
        }

        Item { Layout.preferredHeight: 16 }

        PawProgressMeter {
            Layout.fillWidth: true
            theme: root.theme
            progress: root.progress ? (root.progress.fraction || 0.0) : 0.0
        }

        Item { Layout.preferredHeight: 8 }

        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            font.family: theme.fontDisplay
            font.weight: Font.Medium
            font.pixelSize: 14
            color: theme.primary
            text: {
                var p = root.progress || {}
                var pct = p.pct !== undefined ? p.pct : 0
                var eta = (p.etaShort && p.etaShort.length > 0) ? (" \u00B7 " + p.etaShort) : ""
                var frames = p.generatedOutputFrames || 0
                var fpsVal = p.currentFps || 0
                var fpsStr = fpsVal >= 0.5 ? (" \u00B7 " + fpsVal.toFixed(1) + " fps") : ""
                var qStr = root.queuedWaitingCount > 0 ? (" \u00B7 +" + root.queuedWaitingCount + " queued") : ""
                return pct + "%" + eta + " \u00B7 " + frames + " frames" + fpsStr + qStr
            }
        }

        Item { Layout.preferredHeight: 12 }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: hintRow.implicitHeight + 20
            radius: 16
            color: theme.withAlpha(theme.primaryContainer, 0.55)

            RowLayout {
                id: hintRow
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8
                PurrMoIcon {
                    name: "NotificationsActive"
                    color: theme.primary
                    size: 18
                }
                Text {
                    Layout.fillWidth: true
                    text: "Safe to minimize or switch apps \u2014 PurrMo will meow when it's ready!"
                    wrapMode: Text.WordWrap
                    font.family: theme.fontBody
                    font.weight: Font.Medium
                    font.pixelSize: 12
                    color: theme.inkOnPrimaryContainer
                }
            }
        }

        Item { Layout.preferredHeight: 14 }

        // Hide & Run in Background
        Rectangle {
            Layout.fillWidth: true
            height: 48
            radius: 24
            color: theme.secondaryContainer

            Text {
                anchors.centerIn: parent
                text: "Hide & Run in Background"
                font.family: theme.fontDisplay
                font.weight: Font.Medium
                font.pixelSize: 14
                color: theme.inkOnSecondaryContainer
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.minimizeRequested()
            }
        }

        Item { Layout.preferredHeight: 8 }

        // Cancel Render
        Rectangle {
            Layout.fillWidth: true
            height: 48
            radius: 24
            color: "transparent"
            border.width: 1
            border.color: theme.outline

            Text {
                anchors.centerIn: parent
                text: "Cancel Render"
                font.family: theme.fontDisplay
                font.weight: Font.Medium
                font.pixelSize: 14
                color: theme.primary
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: root.cancelRequested()
            }
        }
    }
}
