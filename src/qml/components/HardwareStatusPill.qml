import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    required property var theme
    required property var profile
    signal clicked()

    readonly property bool isReady: profile && profile.ready === true
    readonly property bool isSoftware: isReady && profile.encoderIsHardware === false

    implicitHeight: Math.max(48, rowContent.implicitHeight + 20)
    radius: 18
    color: !isReady
               ? theme.surfaceContainerHigh
               : (isSoftware ? theme.withAlpha(theme.tertiaryContainer, 0.65)
                             : theme.withAlpha(theme.primaryContainer, 0.55))
    border.width: 1
    border.color: !isReady
                      ? theme.outlineVariant
                      : (isSoftware ? theme.withAlpha(theme.tertiary, 0.45)
                                    : theme.withAlpha(theme.primary, 0.35))

    readonly property color accentTint: !isReady
                                          ? theme.inkOnSurfaceVariant
                                          : (isSoftware ? theme.tertiary : theme.primary)

    RowLayout {
        id: rowContent
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 10

        Rectangle {
            width: 32
            height: 32
            radius: 16
            color: theme.withAlpha(theme.surface, 0.8)

            PurrMoIcon {
                anchors.centerIn: parent
                name: "Memory"
                color: root.accentTint
                size: 18
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1

            Text {
                Layout.fillWidth: true
                text: root.profile ? (root.profile.titleText || "Checking Purr Engine\u2026") : "Checking Purr Engine\u2026"
                font.family: theme.fontDisplay
                font.weight: Font.Medium
                font.pixelSize: 14
                color: !root.isReady
                           ? theme.inkOnSurface
                           : (root.isSoftware ? theme.inkOnTertiaryContainer : theme.inkOnPrimaryContainer)
                elide: Text.ElideRight
            }

            Text {
                Layout.fillWidth: true
                text: root.profile ? (root.profile.subtitleText || "Probing GPU compute & video encoders") : ""
                font.family: theme.fontBody
                font.weight: Font.Medium
                font.pixelSize: 12
                color: theme.inkOnSurfaceVariant
                elide: Text.ElideRight
            }
        }

        PurrMoIcon {
            name: "Info"
            color: root.accentTint
            size: 18
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.isReady
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: root.clicked()
    }
}
