import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    required property var theme
    required property var vm
    required property var snapshot

    signal openCompletedClip(var clipId)

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay
    width: Math.min(540, parent ? parent.width - 32 : 520)
    height: Math.min(parent ? parent.height - 48 : 660, contentCol.implicitHeight + 52)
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

    Flickable {
        anchors.fill: parent
        anchors.margins: 20
        contentHeight: contentCol.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: contentCol
            width: parent.width
            spacing: 16

            // Header
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Rectangle {
                    width: 38
                    height: 38
                    radius: 19
                    color: theme.primaryContainer
                    PurrMoIcon {
                        anchors.centerIn: parent
                        name: "Pets"
                        color: theme.primary
                        size: 20
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Text {
                        text: "PurrMo Render Queue"
                        font.family: theme.fontDisplay
                        font.weight: Font.DemiBold
                        font.pixelSize: 20
                        color: theme.inkOnSurface
                    }
                    Text {
                        readonly property int rem: root.snapshot ? (root.snapshot.totalRemainingCount || 0) : 0
                        text: rem > 0
                                  ? (rem + " clip" + (rem === 1 ? "" : "s") + " in progress \u00B7 Auto-saves one by one")
                                  : "All caught up!"
                        font.family: theme.fontBody
                        font.weight: Font.Medium
                        font.pixelSize: 12
                        color: theme.inkOnSurfaceVariant
                    }
                }

                Rectangle {
                    visible: root.snapshot && (root.snapshot.totalRemainingCount || 0) > 0
                    radius: 18
                    color: "transparent"
                    implicitWidth: cancelAllText.implicitWidth + 16
                    implicitHeight: 36

                    Text {
                        id: cancelAllText
                        anchors.centerIn: parent
                        text: "Cancel All"
                        font.family: theme.fontDisplay
                        font.weight: Font.Medium
                        font.pixelSize: 14
                        color: theme.error
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: vm.cancelAllRenders()
                    }
                }
            }

            // 1. Active Job Card
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: root.snapshot && root.snapshot.hasActiveJob === true

                Text {
                    text: "Now Weaving"
                    font.family: theme.fontDisplay
                    font.weight: Font.Medium
                    font.pixelSize: 16
                    color: theme.inkOnSurface
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: activeCardCol.implicitHeight + 28
                    radius: 22
                    color: theme.withAlpha(theme.primaryContainer, 0.55)
                    border.width: 1
                    border.color: theme.withAlpha(theme.primary, 0.35)

                    ColumnLayout {
                        id: activeCardCol
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 10

                        readonly property var job: root.snapshot ? (root.snapshot.activeJob || {}) : {}
                        readonly property var prog: root.snapshot ? (root.snapshot.activeProgress || {}) : {}

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 12

                            Rectangle {
                                width: 48
                                height: 48
                                radius: 12
                                color: theme.surfaceContainerHigh
                                clip: true
                                Image {
                                    anchors.fill: parent
                                    source: activeCardCol.job.thumbUrl || ""
                                    fillMode: Image.PreserveAspectCrop
                                    visible: (activeCardCol.job.thumbUrl || "").length > 0
                                }
                                PurrMoIcon {
                                    anchors.centerIn: parent
                                    name: "MovieCreation"
                                    color: theme.primary
                                    size: 22
                                    visible: (activeCardCol.job.thumbUrl || "").length === 0
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: activeCardCol.job.displayName || ""
                                    font.family: theme.fontDisplay
                                    font.weight: Font.Medium
                                    font.pixelSize: 16
                                    color: theme.inkOnSurface
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: (activeCardCol.job.speedLabel || "") + " \u00B7 " +
                                          (activeCardCol.job.fpsLabel || "") + " \u00B7 " +
                                          (activeCardCol.job.qualityLabel || "") + " \u00B7 " +
                                          vm.formatDuration(activeCardCol.job.trimmedDurationMs || 0) + " \u2192 " +
                                          vm.formatDuration(activeCardCol.job.projectedOutputDurationMs || 0)
                                    font.family: theme.fontBody
                                    font.weight: Font.Medium
                                    font.pixelSize: 12
                                    color: theme.inkOnSurfaceVariant
                                    elide: Text.ElideRight
                                }
                            }

                            Rectangle {
                                radius: height / 2
                                color: theme.primary
                                implicitWidth: pctLbl.implicitWidth + 20
                                implicitHeight: pctLbl.implicitHeight + 8
                                Text {
                                    id: pctLbl
                                    anchors.centerIn: parent
                                    text: (activeCardCol.prog.pct !== undefined ? activeCardCol.prog.pct : 0) + "%"
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 12
                                    color: theme.inkOnPrimary
                                }
                            }
                        }

                        // Progress bar
                        Rectangle {
                            Layout.fillWidth: true
                            height: 8
                            radius: 4
                            color: theme.surfaceContainerHigh
                            Rectangle {
                                width: parent.width * Math.max(0.0, Math.min(1.0, activeCardCol.prog.fraction || 0.0))
                                height: parent.height
                                radius: 4
                                color: theme.primary
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                font.family: theme.fontBody
                                font.weight: Font.Bold
                                font.pixelSize: 11
                                color: theme.inkOnPrimaryContainer
                                text: {
                                    var p = activeCardCol.prog
                                    var eta = (p.etaShort && p.etaShort.length > 0) ? (p.etaShort + " \u00B7 ") : ""
                                    var fps = (p.currentFps || 0) >= 0.5 ? (" \u00B7 " + p.currentFps.toFixed(1) + " fps") : ""
                                    return eta + (p.stageLabel || "Weaving silky frames\u2026") + fps
                                }
                            }

                            Rectangle {
                                radius: 20
                                color: "transparent"
                                border.width: 1
                                border.color: theme.outline
                                implicitWidth: ccText.implicitWidth + 24
                                implicitHeight: 40

                                Text {
                                    id: ccText
                                    anchors.centerIn: parent
                                    text: "Cancel Current"
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 12
                                    color: theme.primary
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: vm.cancelRender()
                                }
                            }
                        }
                    }
                }
            }

            // 2. Up Next
            Text {
                text: "Up Next (Priority Order)"
                font.family: theme.fontDisplay
                font.weight: Font.Medium
                font.pixelSize: 16
                color: theme.inkOnSurface
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !root.snapshot || !root.snapshot.queuedJobs || root.snapshot.queuedJobs.length === 0
                implicitHeight: emptyNextText.implicitHeight + 28
                radius: 18
                color: theme.surfaceContainer
                Text {
                    id: emptyNextText
                    anchors.fill: parent
                    anchors.margins: 14
                    text: "No other videos waiting \u2014 pick or drop more clips anytime!"
                    wrapMode: Text.WordWrap
                    font.family: theme.fontBody
                    font.weight: Font.Medium
                    font.pixelSize: 14
                    color: theme.inkOnSurfaceVariant
                }
            }

            Repeater {
                model: root.snapshot ? (root.snapshot.queuedJobs || []) : []
                delegate: Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: qCol.implicitHeight + 24
                    radius: 20
                    color: theme.surfaceContainer
                    border.width: 1
                    border.color: theme.outlineVariant

                    readonly property bool isFirst: index === 0
                    readonly property bool isLast: index === ((root.snapshot && root.snapshot.queuedJobs) ? root.snapshot.queuedJobs.length - 1 : 0)

                    ColumnLayout {
                        id: qCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Rectangle {
                                width: 28
                                height: 28
                                radius: 14
                                color: theme.secondaryContainer
                                Text {
                                    anchors.centerIn: parent
                                    text: "#" + (index + 1)
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 12
                                    color: theme.inkOnSecondaryContainer
                                }
                            }

                            Rectangle {
                                width: 48
                                height: 48
                                radius: 12
                                color: theme.surfaceContainerHigh
                                clip: true
                                Image {
                                    anchors.fill: parent
                                    source: modelData.thumbUrl || ""
                                    fillMode: Image.PreserveAspectCrop
                                    visible: (modelData.thumbUrl || "").length > 0
                                }
                                PurrMoIcon {
                                    anchors.centerIn: parent
                                    name: "MovieCreation"
                                    color: theme.primary
                                    size: 22
                                    visible: (modelData.thumbUrl || "").length === 0
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.displayName
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 14
                                    color: theme.inkOnSurface
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.speedLabel + " \u00B7 " + modelData.fpsLabel + " \u00B7 " +
                                          modelData.qualityLabel + " \u00B7 " +
                                          vm.formatDuration(modelData.trimmedDurationMs) + " \u2192 " +
                                          vm.formatDuration(modelData.projectedOutputDurationMs)
                                    font.family: theme.fontBody
                                    font.weight: Font.Medium
                                    font.pixelSize: 12
                                    color: theme.inkOnSurfaceVariant
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }

                            Rectangle {
                                visible: !isFirst
                                width: 40; height: 40; radius: 20
                                color: "transparent"
                                PurrMoIcon { anchors.centerIn: parent; name: "VerticalAlignTop"; color: theme.primary; size: 20 }
                                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: vm.moveQueuedJobToNext(modelData.jobId) }
                            }
                            Rectangle {
                                width: 40; height: 40; radius: 20
                                color: "transparent"
                                opacity: !isFirst ? 1.0 : 0.35
                                PurrMoIcon { anchors.centerIn: parent; name: "KeyboardArrowUp"; color: theme.inkOnSurface; size: 22 }
                                MouseArea { anchors.fill: parent; enabled: !isFirst; cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor; onClicked: vm.moveQueuedJobUp(modelData.jobId) }
                            }
                            Rectangle {
                                width: 40; height: 40; radius: 20
                                color: "transparent"
                                opacity: !isLast ? 1.0 : 0.35
                                PurrMoIcon { anchors.centerIn: parent; name: "KeyboardArrowDown"; color: theme.inkOnSurface; size: 22 }
                                MouseArea { anchors.fill: parent; enabled: !isLast; cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor; onClicked: vm.moveQueuedJobDown(modelData.jobId) }
                            }
                            Rectangle {
                                width: 40; height: 40; radius: 20
                                color: "transparent"
                                PurrMoIcon { anchors.centerIn: parent; name: "Close"; color: theme.error; size: 20 }
                                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: vm.removeQueuedJob(modelData.jobId) }
                            }
                        }
                    }
                }
            }

            // 3. Recently Completed in This Batch
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: root.snapshot && root.snapshot.completedInBatch && root.snapshot.completedInBatch.length > 0

                Text {
                    text: "Just Finished"
                    font.family: theme.fontDisplay
                    font.weight: Font.Medium
                    font.pixelSize: 16
                    color: theme.inkOnSurface
                }

                Repeater {
                    model: root.snapshot ? (root.snapshot.completedInBatch || []) : []
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        height: 64
                        radius: 18
                        color: theme.surfaceContainer

                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 10

                            Rectangle {
                                width: 44
                                height: 44
                                radius: 12
                                color: theme.surfaceContainerHigh
                                clip: true
                                Image {
                                    anchors.fill: parent
                                    source: modelData.thumbnailUrl || ""
                                    fillMode: Image.PreserveAspectCrop
                                    visible: (modelData.thumbnailUrl || "").length > 0
                                }
                                PurrMoIcon {
                                    anchors.centerIn: parent
                                    name: "MovieCreation"
                                    color: theme.primary
                                    size: 20
                                    visible: (modelData.thumbnailUrl || "").length === 0
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    font.family: theme.fontBody
                                    font.weight: Font.Bold
                                    font.pixelSize: 14
                                    color: theme.inkOnSurface
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.width + "\u00D7" + modelData.height + " \u00B7 " +
                                          vm.formatDuration(modelData.outputDurationMs) + " \u00B7 Click to watch"
                                    font.family: theme.fontBody
                                    font.weight: Font.Medium
                                    font.pixelSize: 12
                                    color: theme.inkOnSurfaceVariant
                                    elide: Text.ElideRight
                                }
                            }

                            PurrMoIcon {
                                name: "CheckCircle"
                                color: theme.primary
                                size: 22
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                root.close()
                                root.openCompletedClip(modelData.id)
                            }
                        }
                    }
                }
            }
        }
    }
}
