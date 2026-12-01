import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    required property var theme
    required property var profile
    required property int outputWidth
    required property int outputHeight
    required property int currentMaxFps

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay
    width: Math.min(540, parent ? parent.width - 32 : 520)
    height: Math.min(parent ? parent.height - 48 : 660, contentCol.implicitHeight + 48)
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

    Flickable {
        anchors.fill: parent
        anchors.margins: 22
        contentHeight: contentCol.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: contentCol
            width: parent.width
            spacing: 14

            // 1. Header
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Rectangle {
                    width: 44
                    height: 44
                    radius: 22
                    color: theme.primaryContainer

                    PurrMoIcon {
                        anchors.centerIn: parent
                        name: "Pets"
                        color: theme.primary
                        size: 22
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: "Your PC's Purr Engine"
                        font.family: theme.fontDisplay
                        font.weight: Font.DemiBold
                        font.pixelSize: 22
                        color: theme.inkOnSurface
                    }
                    Text {
                        Layout.fillWidth: true
                        text: root.profile ? (root.profile.deviceChipLabel || "") : ""
                        font.family: theme.fontBody
                        font.weight: Font.Medium
                        font.pixelSize: 12
                        color: theme.inkOnSurfaceVariant
                        elide: Text.ElideRight
                    }
                }
            }

            // 2. Cute Plain-Language Hero Summary Card
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: summaryRow.implicitHeight + 28
                radius: 22
                readonly property bool isSw: root.profile && root.profile.encoderIsHardware === false
                color: isSw ? theme.withAlpha(theme.tertiaryContainer, 0.7)
                            : theme.withAlpha(theme.primaryContainer, 0.7)
                border.width: 1
                border.color: isSw ? theme.withAlpha(theme.tertiary, 0.35)
                                   : theme.withAlpha(theme.primary, 0.35)

                RowLayout {
                    id: summaryRow
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 10

                    PurrMoIcon {
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: 2
                        name: root.currentMaxFps >= 240 ? "Bolt" : "AutoAwesome"
                        color: parent.parent.isSw ? theme.tertiary : theme.primary
                        size: 20
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.profile ? (root.profile.cuteSummary || "") : ""
                        wrapMode: Text.WordWrap
                        font.family: theme.fontBody
                        font.weight: Font.Medium
                        font.pixelSize: 14
                        lineHeight: 1.3
                        color: parent.parent.isSw ? theme.inkOnTertiaryContainer : theme.inkOnPrimaryContainer
                    }
                }
            }

            // 3. Hardware vs Software Acceleration Cards (2-Column)
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                // Card 1: H.264 Video Encoder
                Rectangle {
                    id: encCard
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    implicitHeight: encCol.implicitHeight + 24
                    radius: 20
                    color: theme.surfaceContainerHigh
                    border.width: 1
                    border.color: theme.outlineVariant
                    readonly property bool isHw: root.profile && root.profile.encoderIsHardware === true

                    ColumnLayout {
                        id: encCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: "H.264 Video Encoder"
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 12
                            color: theme.inkOnSurfaceVariant
                            elide: Text.ElideRight
                        }

                        Rectangle {
                            radius: height / 2
                            color: encCard.isHw ? theme.primaryContainer : theme.tertiaryContainer
                            implicitWidth: encBadgeRow.implicitWidth + 16
                            implicitHeight: encBadgeRow.implicitHeight + 6

                            Row {
                                id: encBadgeRow
                                anchors.centerIn: parent
                                spacing: 4
                                PurrMoIcon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: encCard.isHw ? "Bolt" : "Memory"
                                    color: encCard.isHw ? theme.primary : theme.tertiary
                                    size: 12
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: encCard.isHw ? "Hardware" : "Software"
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 11
                                    color: encCard.isHw ? theme.inkOnPrimaryContainer : theme.inkOnTertiaryContainer
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile ? (root.profile.encoderVendorLabel || "") : ""
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 14
                            color: theme.inkOnSurface
                            wrapMode: Text.WordWrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile ? (root.profile.encoderName || "") : ""
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 11
                            color: theme.inkOnSurfaceVariant
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile
                                      ? ("Max " + root.profile.maxSupportedWidth + "\u00D7" + root.profile.maxSupportedHeight)
                                      : ""
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 11
                            color: theme.primary
                        }
                    }
                }

                // Card 2: GPU Warp & Flow
                Rectangle {
                    id: gpuCard
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    implicitHeight: gpuCol.implicitHeight + 24
                    radius: 20
                    color: theme.surfaceContainerHigh
                    border.width: 1
                    border.color: theme.outlineVariant
                    readonly property bool isHw: root.profile && root.profile.gpuIsHardware === true

                    ColumnLayout {
                        id: gpuCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: "GPU Warp & Flow"
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 12
                            color: theme.inkOnSurfaceVariant
                            elide: Text.ElideRight
                        }

                        Rectangle {
                            radius: height / 2
                            color: gpuCard.isHw ? theme.primaryContainer : theme.tertiaryContainer
                            implicitWidth: gpuBadgeRow.implicitWidth + 16
                            implicitHeight: gpuBadgeRow.implicitHeight + 6

                            Row {
                                id: gpuBadgeRow
                                anchors.centerIn: parent
                                spacing: 4
                                PurrMoIcon {
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: gpuCard.isHw ? "Bolt" : "Memory"
                                    color: gpuCard.isHw ? theme.primary : theme.tertiary
                                    size: 12
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: gpuCard.isHw ? "Hardware GPU" : "Software GPU"
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 11
                                    color: gpuCard.isHw ? theme.inkOnPrimaryContainer : theme.inkOnTertiaryContainer
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile ? (root.profile.gpuRenderer || "") : ""
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 14
                            color: theme.inkOnSurface
                            wrapMode: Text.WordWrap
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile ? (root.profile.warpHostSummary || (root.profile.cpuCoreCount + "-Core Host")) : ""
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 11
                            color: theme.inkOnSurfaceVariant
                            elide: Text.ElideRight
                        }

                        Text {
                            Layout.fillWidth: true
                            text: root.profile ? (root.profile.cudaVersionLabel || "GPU Compute") : "GPU Compute"
                            font.family: theme.fontBody
                            font.weight: Font.Bold
                            font.pixelSize: 11
                            color: theme.primary
                        }
                    }
                }
            }

            // 4. Max Supported FPS by Resolution Table
            Text {
                text: "Max Supported FPS by Resolution"
                font.family: theme.fontDisplay
                font.weight: Font.Medium
                font.pixelSize: 16
                color: theme.inkOnSurface
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: tierCol.implicitHeight
                radius: 22
                color: theme.surfaceContainerHigh
                border.width: 1
                border.color: theme.outlineVariant

                ColumnLayout {
                    id: tierCol
                    anchors.fill: parent
                    spacing: 0

                    Repeater {
                        model: root.profile ? (root.profile.tiers || []) : []
                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.margins: 14
                                spacing: 8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    RowLayout {
                                        spacing: 6
                                        Text {
                                            text: modelData.label
                                            font.family: theme.fontBody
                                            font.weight: Font.Bold
                                            font.pixelSize: 14
                                            color: theme.inkOnSurface
                                        }
                                        Rectangle {
                                            visible: modelData.isCurrentTier
                                            radius: height / 2
                                            color: theme.primaryContainer
                                            implicitWidth: curBadgeText.implicitWidth + 14
                                            implicitHeight: curBadgeText.implicitHeight + 4
                                            Text {
                                                id: curBadgeText
                                                anchors.centerIn: parent
                                                text: "Current"
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 11
                                                color: theme.primary
                                            }
                                        }
                                    }
                                    Text {
                                        text: modelData.width + "\u00D7" + modelData.height
                                        font.family: theme.fontBody
                                        font.weight: Font.Medium
                                        font.pixelSize: 12
                                        color: theme.inkOnSurfaceVariant
                                    }
                                }

                                Rectangle {
                                    radius: height / 2
                                    color: !modelData.isSupported
                                               ? theme.surfaceContainer
                                               : (modelData.maxFps >= 240 ? theme.primaryContainer
                                                  : (modelData.maxFps >= 120 ? theme.secondaryContainer
                                                     : theme.surfaceContainerLow))
                                    border.width: (modelData.isCurrentTier && modelData.isSupported) ? 1 : 0
                                    border.color: theme.withAlpha(theme.primary, 0.45)
                                    implicitWidth: tierPillRow.implicitWidth + 20
                                    implicitHeight: tierPillRow.implicitHeight + 10

                                    Row {
                                        id: tierPillRow
                                        anchors.centerIn: parent
                                        spacing: 4
                                        readonly property color pillTextCol: !modelData.isSupported
                                                                               ? theme.inkOnSurfaceVariant
                                                                               : (modelData.maxFps >= 240 ? theme.primary
                                                                                  : (modelData.maxFps >= 120 ? theme.inkOnSecondaryContainer
                                                                                     : theme.inkOnSurface))
                                        PurrMoIcon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            visible: modelData.isSupported && modelData.maxFps >= 120
                                            name: modelData.maxFps >= 240 ? "Bolt" : "AutoAwesome"
                                            color: parent.pillTextCol
                                            size: 13
                                        }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: modelData.isSupported ? ("Up to " + modelData.maxFps + " fps") : "Not supported"
                                            font.family: theme.fontBody
                                            font.weight: Font.Bold
                                            font.pixelSize: 12
                                            color: parent.pillTextCol
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.leftMargin: 14
                                Layout.rightMargin: 14
                                height: 1
                                color: theme.withAlpha(theme.outlineVariant, 0.6)
                                visible: index < (root.profile && root.profile.tiers ? root.profile.tiers.length - 1 : 0)
                            }
                        }
                    }
                }
            }

            // 5. Reassurance Footer
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: reassRow.implicitHeight + 20
                radius: 16
                color: theme.surfaceContainer

                RowLayout {
                    id: reassRow
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8
                    PurrMoIcon {
                        name: "Speed"
                        color: theme.primary
                        size: 18
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "PurrMo always prioritizes crisp resolution, crash-free encoding, and frame-locked audio sync \u2014 even when you pick a preset higher than your GPU's limit."
                        wrapMode: Text.WordWrap
                        font.family: theme.fontBody
                        font.weight: Font.Medium
                        font.pixelSize: 12
                        color: theme.inkOnSurfaceVariant
                    }
                }
            }

            // 6. Got It button
            Rectangle {
                Layout.fillWidth: true
                height: 48
                radius: 24
                color: theme.secondaryContainer

                Text {
                    anchors.centerIn: parent
                    text: "Purr-fect, Got It!"
                    font.family: theme.fontDisplay
                    font.weight: Font.Medium
                    font.pixelSize: 14
                    color: theme.inkOnSecondaryContainer
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.close()
                }
            }
        }
    }
}
