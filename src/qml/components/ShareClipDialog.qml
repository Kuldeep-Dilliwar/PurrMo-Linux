import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    required property var theme
    required property var vm
    property string clipTitle: ""
    property string clipPath: ""

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay
    width: Math.min(400, parent ? parent.width - 36 : 380)
    height: contentCol.implicitHeight + 44
    padding: 0

    background: Rectangle {
        radius: 28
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
        anchors.margins: 22
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            PurrMoIcon { name: "Share"; color: theme.primary; size: 22 }
            Text {
                Layout.fillWidth: true
                text: "Share your PurrMo clip"
                font.family: theme.fontDisplay
                font.weight: Font.DemiBold
                font.pixelSize: 19
                color: theme.inkOnSurface
            }
            Rectangle {
                width: 34; height: 34; radius: 17; color: "transparent"
                PurrMoIcon { anchors.centerIn: parent; name: "Close"; color: theme.inkOnSurfaceVariant; size: 18 }
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.close() }
            }
        }

        Text {
            Layout.fillWidth: true
            text: root.clipTitle
            font.family: theme.fontBody
            font.weight: Font.Bold
            font.pixelSize: 13
            color: theme.inkOnSurfaceVariant
            elide: Text.ElideRight
        }

        Rectangle {
            Layout.fillWidth: true; height: 48; radius: 24
            color: theme.primary
            Text {
                anchors.centerIn: parent
                text: "Copy Video File to Clipboard"
                font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                color: theme.inkOnPrimary
            }
            MouseArea {
                anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                onClicked: { vm.copyClipToClipboard(root.clipPath); root.close() }
            }
        }

        Rectangle {
            Layout.fillWidth: true; height: 48; radius: 24
            color: theme.secondaryContainer
            Text {
                anchors.centerIn: parent
                text: "Show in File Manager"
                font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                color: theme.inkOnSecondaryContainer
            }
            MouseArea {
                anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                onClicked: { vm.revealInFileManager(root.clipPath); root.close() }
            }
        }

        Rectangle {
            Layout.fillWidth: true; height: 48; radius: 24
            color: "transparent"
            border.width: 1; border.color: theme.outline
            Text {
                anchors.centerIn: parent
                text: "Open in Default Player"
                font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                color: theme.primary
            }
            MouseArea {
                anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                onClicked: { vm.openInDefaultPlayer(root.clipPath); root.close() }
            }
        }
    }
}
