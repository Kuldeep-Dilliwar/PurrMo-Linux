import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "./components"

Item {
    id: root
    required property var theme
    required property var vm
    property int queuedWaitingCount: 0

    signal pickVideoRequested()
    signal openGalleryRequested()
    signal shareClipRequested(string title, string filePath)

    function toggleActivePlayer() {
        if (vm.hasSourceVideo && editorStageLoader.item) {
            editorStageLoader.item.togglePlayPause()
        }
    }

    HardwareInfoSheet {
        id: hwSheet
        theme: root.theme
        profile: vm.hardwareProfile
        outputWidth: vm.projectedOutWidth
        outputHeight: vm.projectedOutHeight
        currentMaxFps: vm.currentMaxHardwareFps
    }

    RenderProgressDialog {
        id: progressDialog
        theme: root.theme
        progress: vm.renderProgress
        queuedWaitingCount: root.queuedWaitingCount
        visible: vm.isRendering && !vm.isRenderDialogMinimized
        onMinimizeRequested: vm.minimizeRenderDialog()
        onCancelRequested: vm.cancelRender()
    }

    // Zero State Hero vs Editor Stage
    Flickable {
        id: mainFlick
        anchors.fill: parent
        contentWidth: width
        contentHeight: vm.hasSourceVideo ? editorWrap.implicitHeight + 24 : heroWrap.implicitHeight + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        // =====================================================================
        // 1. ZERO STATE HERO
        // =====================================================================
        Item {
            id: heroWrap
            visible: !vm.hasSourceVideo
            width: mainFlick.width
            implicitHeight: heroCol.implicitHeight + 24

            ColumnLayout {
                id: heroCol
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: 12
                width: Math.min(640, parent.width - 40)
                spacing: 18

                // Editorial Strawberry-Milk Hero Card
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: heroCardCol.implicitHeight
                    radius: 30
                    color: theme.surfaceContainerLow
                    border.width: 1
                    border.color: theme.outlineVariant
                    clip: true

                    ColumnLayout {
                        id: heroCardCol
                        anchors.fill: parent
                        spacing: 0

                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 215

                            RoundedImage {
                                anchors.fill: parent
                                anchors.margins: 1
                                anchors.bottomMargin: 0
                                radius: 0
                                topLeftRadius: 29
                                topRightRadius: 29
                                bottomLeftRadius: 0
                                bottomRightRadius: 0
                                source: "qrc:/images/img_purrmo_hero_cat.webp"
                                fillMode: Image.PreserveAspectCrop
                            }

                            // Soft bottom fade into card surface
                            Rectangle {
                                anchors.fill: parent
                                anchors.leftMargin: 1
                                anchors.rightMargin: 1
                                gradient: Gradient {
                                    GradientStop { position: 0.0; color: "transparent" }
                                    GradientStop { position: 0.65; color: "transparent" }
                                    GradientStop { position: 1.0; color: theme.surfaceContainerLow }
                                }
                            }

                            // Top-left engine badge
                            Rectangle {
                                anchors.top: parent.top
                                anchors.left: parent.left
                                anchors.margins: 14
                                radius: height / 2
                                color: theme.withAlpha(theme.surface, 0.88)
                                implicitWidth: heroBadgeRow.implicitWidth + 24
                                implicitHeight: heroBadgeRow.implicitHeight + 12

                                Row {
                                    id: heroBadgeRow
                                    anchors.centerIn: parent
                                    spacing: 6
                                    PurrMoIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: "AutoAwesome"
                                        color: theme.primary
                                        size: 16
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: (vm.hardwareProfile && vm.hardwareProfile.ready && vm.hardwareProfile.warpShortTag)
                                                  ? (vm.hardwareProfile.warpShortTag + " Optical Flow")
                                                  : "GPU Optical Flow"
                                        font.family: theme.fontBody
                                        font.weight: Font.Bold
                                        font.pixelSize: 12
                                        color: theme.primary
                                    }
                                }
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.margins: 22
                            spacing: 0

                            Text {
                                Layout.fillWidth: true
                                text: "Make Every Moment Purr in Slow Motion"
                                font.family: theme.fontDisplay
                                font.weight: Font.DemiBold
                                font.pixelSize: 26
                                lineHeight: 1.2
                                color: theme.inkOnSurface
                                wrapMode: Text.WordWrap
                            }

                            Item { Layout.preferredHeight: 8 }

                            Text {
                                Layout.fillWidth: true
                                text: "Bidirectional GPU pixel warping synthesizes dreamy intermediate frames between every beat."
                                font.family: theme.fontBody
                                font.weight: Font.Medium
                                font.pixelSize: 14
                                lineHeight: 1.3
                                color: theme.inkOnSurfaceVariant
                                wrapMode: Text.WordWrap
                            }

                            Item { Layout.preferredHeight: 20 }

                            // Pick a Video Button
                            Rectangle {
                                Layout.fillWidth: true
                                height: 54
                                radius: 27
                                color: (!vm.isLoadingVideo && !vm.isGeneratingSample)
                                           ? theme.primary
                                           : theme.withAlpha(theme.primary, 0.6)

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 10
                                    BusyIndicator {
                                        visible: vm.isLoadingVideo
                                        running: visible
                                        width: 20; height: 20
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    PurrMoIcon {
                                        visible: !vm.isLoadingVideo
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: "VideoLibrary"
                                        color: theme.inkOnPrimary
                                        size: 20
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "Pick a Video"
                                        font.family: theme.fontDisplay
                                        font.weight: Font.Medium
                                        font.pixelSize: 14
                                        color: theme.inkOnPrimary
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !vm.isLoadingVideo && !vm.isGeneratingSample
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: root.pickVideoRequested()
                                }
                            }

                            Item { Layout.preferredHeight: 10 }

                            // Try Sample Cat Clip Button
                            Rectangle {
                                Layout.fillWidth: true
                                height: 50
                                radius: 25
                                color: (!vm.isLoadingVideo && !vm.isGeneratingSample)
                                           ? theme.secondaryContainer
                                           : theme.withAlpha(theme.secondaryContainer, 0.6)

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 8
                                    BusyIndicator {
                                        visible: vm.isGeneratingSample
                                        running: visible
                                        width: 18; height: 18
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                    PurrMoIcon {
                                        visible: !vm.isGeneratingSample
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: "Pets"
                                        color: theme.inkOnSecondaryContainer
                                        size: 19
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: vm.isGeneratingSample ? "Brewing sample cat clip\u2026" : "Try Sample Cat Clip"
                                        font.family: theme.fontDisplay
                                        font.weight: Font.Medium
                                        font.pixelSize: 14
                                        color: theme.inkOnSecondaryContainer
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !vm.isLoadingVideo && !vm.isGeneratingSample
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: vm.loadSampleCatClip()
                                }
                            }
                        }
                    }
                }

                // Studio Tech Highlights Row
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: techCol1.implicitHeight + 28
                        radius: 22
                        color: theme.surfaceContainer
                        border.width: 1
                        border.color: theme.withAlpha(theme.outlineVariant, 0.7)

                        ColumnLayout {
                            id: techCol1
                            anchors.fill: parent
                            anchors.margins: 14
                            spacing: 2
                            Rectangle {
                                width: 36; height: 36; radius: 18
                                color: theme.primaryContainer
                                PurrMoIcon { anchors.centerIn: parent; name: "SlowMotionVideo"; color: theme.primary; size: 20 }
                            }
                            Item { Layout.preferredHeight: 8 }
                            Text {
                                text: "Up to 8\u00D7 Slower"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnSurface
                            }
                            Text {
                                text: "7 GPU-warped frames per beat"
                                font.family: theme.fontBody
                                font.weight: Font.Medium
                                font.pixelSize: 12
                                color: theme.inkOnSurfaceVariant
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: techCol2.implicitHeight + 28
                        radius: 22
                        color: theme.surfaceContainer
                        border.width: 1
                        border.color: theme.withAlpha(theme.outlineVariant, 0.7)

                        ColumnLayout {
                            id: techCol2
                            anchors.fill: parent
                            anchors.margins: 14
                            spacing: 2
                            Rectangle {
                                width: 36; height: 36; radius: 18
                                color: theme.primaryContainer
                                PurrMoIcon { anchors.centerIn: parent; name: "Tune"; color: theme.primary; size: 20 }
                            }
                            Item { Layout.preferredHeight: 8 }
                            Text {
                                text: "Optical Flow"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnSurface
                            }
                            Text {
                                text: "Bidirectional GPU warp kernel"
                                font.family: theme.fontBody
                                font.weight: Font.Medium
                                font.pixelSize: 12
                                color: theme.inkOnSurfaceVariant
                            }
                        }
                    }
                }

                // Recent PurrMos preview rail
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    visible: vm.savedClipsCount > 0

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "Recent PurrMos"
                            font.family: theme.fontDisplay
                            font.weight: Font.DemiBold
                            font.pixelSize: 20
                            color: theme.inkOnSurface
                        }
                        Item { Layout.fillWidth: true }
                        Rectangle {
                            radius: 16; color: "transparent"
                            implicitWidth: viewAllText.implicitWidth + 16
                            implicitHeight: 32
                            Text {
                                id: viewAllText
                                anchors.centerIn: parent
                                text: "View All"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 14
                                color: theme.primary
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: root.openGalleryRequested()
                            }
                        }
                    }

                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 158
                        orientation: ListView.Horizontal
                        spacing: 12
                        clip: true
                        model: vm.savedClips.slice(0, 6)

                        delegate: Rectangle {
                            width: 142
                            height: 154
                            radius: 20
                            color: theme.surfaceContainerLow
                            border.width: 1
                            border.color: theme.outlineVariant
                            clip: true

                            ColumnLayout {
                                anchors.fill: parent
                                spacing: 0

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 98
                                    color: theme.surfaceContainerHigh
                                    clip: true

                                    Image {
                                        anchors.fill: parent
                                        source: modelData.thumbnailUrl || ""
                                        fillMode: Image.PreserveAspectCrop
                                        visible: (modelData.thumbnailUrl || "").length > 0
                                        asynchronous: true
                                    }
                                    PurrMoIcon {
                                        anchors.centerIn: parent
                                        name: "MovieCreation"
                                        color: theme.primary
                                        size: 32
                                        visible: (modelData.thumbnailUrl || "").length === 0
                                    }

                                    Rectangle {
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: 6
                                        radius: height / 2
                                        color: theme.withAlpha(theme.primary, 0.90)
                                        implicitWidth: rBadge.implicitWidth + 14
                                        implicitHeight: rBadge.implicitHeight + 6
                                        Text {
                                            id: rBadge
                                            anchors.centerIn: parent
                                            text: modelData.badgeLabel
                                            font.family: theme.fontBody
                                            font.weight: Font.Bold
                                            font.pixelSize: 11
                                            color: theme.inkOnPrimary
                                        }
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    spacing: 2
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.title
                                        font.family: theme.fontBody
                                        font.weight: Font.Bold
                                        font.pixelSize: 13
                                        color: theme.inkOnSurface
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: vm.formatDuration(modelData.outputDurationMs)
                                        font.family: theme.fontBody
                                        font.weight: Font.Medium
                                        font.pixelSize: 12
                                        color: theme.inkOnSurfaceVariant
                                    }
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: vm.openClipDetailInGallery(modelData.id)
                            }
                        }
                    }
                }

                Item { Layout.preferredHeight: 12 }
            }
        }

        // =====================================================================
        // 2. STUDIO EDITOR CONTENT
        // =====================================================================
        Item {
            id: editorWrap
            visible: vm.hasSourceVideo
            width: mainFlick.width
            implicitHeight: editorCol.implicitHeight + 24

            ColumnLayout {
                id: editorCol
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: 10
                width: Math.min(660, parent.width - 36)
                spacing: 16

                // Editor Header Row
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Rectangle {
                        width: 40; height: 40; radius: 20
                        color: "transparent"
                        PurrMoIcon { anchors.centerIn: parent; name: "ArrowBack"; color: theme.inkOnSurface; size: 22 }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: vm.clearSourceVideo() }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            text: vm.sourceDisplayName
                            font.family: theme.fontDisplay
                            font.weight: Font.DemiBold
                            font.pixelSize: 20
                            color: theme.inkOnSurface
                            elide: Text.ElideRight
                        }
                        Text {
                            text: {
                                var base = vm.sourceDisplayWidth + "\u00D7" + vm.sourceDisplayHeight + " \u00B7 " + vm.sourceFps + " fps"
                                if (vm.sourceAudioTrackCount > 1) {
                                    base += " \u00B7 " + vm.sourceAudioTrackCount + " audio"
                                }
                                if (vm.sourceSubtitleTrackCount > 0) {
                                    base += " \u00B7 " + vm.sourceSubtitleTrackCount + (vm.sourceSubtitleTrackCount === 1 ? " sub" : " subs")
                                }
                                return base
                            }
                            font.family: theme.fontBody
                            font.weight: Font.Medium
                            font.pixelSize: 12
                            color: theme.inkOnSurfaceVariant
                        }
                    }

                    Rectangle {
                        radius: 20
                        color: theme.secondaryContainer
                        implicitWidth: chgRow.implicitWidth + 28
                        implicitHeight: 38

                        Row {
                            id: chgRow
                            anchors.centerIn: parent
                            spacing: 6
                            PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "SwapHoriz"; color: theme.inkOnSecondaryContainer; size: 18 }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: "Change"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 14
                                color: theme.inkOnSecondaryContainer
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: root.pickVideoRequested()
                        }
                    }
                }

                // Inline importing banner
                Rectangle {
                    Layout.fillWidth: true
                    visible: vm.isLoadingVideo
                    implicitHeight: 42
                    radius: 18
                    color: theme.withAlpha(theme.secondaryContainer, 0.75)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 10
                        BusyIndicator { running: parent.parent.visible; width: 18; height: 18 }
                        Text {
                            text: "Importing video into Studio\u2026"
                            font.family: theme.fontDisplay
                            font.weight: Font.Medium
                            font.pixelSize: 14
                            color: theme.inkOnSecondaryContainer
                        }
                    }
                }

                // Before / After Segmented Switcher
                Rectangle {
                    Layout.fillWidth: true
                    visible: vm.isRenderCompleted
                    height: 44
                    radius: 22
                    color: theme.surfaceContainer
                    border.width: 1
                    border.color: theme.outlineVariant

                    RowLayout {
                        anchors.fill: parent
                        spacing: 0

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            topLeftRadius: 22
                            bottomLeftRadius: 22
                            color: vm.previewMode === 0 ? theme.secondaryContainer : "transparent"

                            Row {
                                anchors.centerIn: parent
                                spacing: 6
                                PurrMoIcon {
                                    visible: vm.previewMode === 0
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: "Check"
                                    color: theme.inkOnSecondaryContainer
                                    size: 16
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "Original"
                                    font.family: theme.fontDisplay
                                    font.weight: Font.Medium
                                    font.pixelSize: 14
                                    color: vm.previewMode === 0 ? theme.inkOnSecondaryContainer : theme.inkOnSurface
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: vm.setPreviewMode(0)
                            }
                        }

                        Rectangle { width: 1; Layout.fillHeight: true; color: theme.outlineVariant }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            topRightRadius: 22
                            bottomRightRadius: 22
                            color: vm.previewMode === 1 ? theme.secondaryContainer : "transparent"

                            Row {
                                anchors.centerIn: parent
                                spacing: 6
                                PurrMoIcon {
                                    visible: vm.previewMode === 1
                                    anchors.verticalCenter: parent.verticalCenter
                                    name: "Check"
                                    color: theme.inkOnSecondaryContainer
                                    size: 16
                                }
                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: "PurrMo Result"
                                    font.family: theme.fontDisplay
                                    font.weight: Font.Medium
                                    font.pixelSize: 14
                                    color: vm.previewMode === 1 ? theme.inkOnSecondaryContainer : theme.inkOnSurface
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                onClicked: vm.setPreviewMode(1)
                            }
                        }
                    }
                }

                // Video Player Stage
                Loader {
                    id: editorStageLoader
                    Layout.fillWidth: true
                    Layout.preferredHeight: item ? item.height : 280
                    active: vm.hasSourceVideo
                    sourceComponent: Component {
                        VideoPlayerStage {
                            theme: root.theme
                            vm: root.vm
                            readonly property bool showingResult: vm.isRenderCompleted && vm.previewMode === 1
                            readonly property var doneClip: vm.completedClip || {}
                            videoSource: showingResult ? (doneClip.fileUrl || "") : vm.sourceVideoUrl
                            badgeLabel: {
                                if (showingResult) {
                                    var tag = (vm.hardwareProfile && vm.hardwareProfile.warpShortTag)
                                                  ? vm.hardwareProfile.warpShortTag
                                                  : "GPU"
                                    if (doneClip.isBoostResult) {
                                        return "PurrMo " + doneClip.fps + "fps Boost \u00B7 " + tag
                                    }
                                    return "PurrMo " + doneClip.speedLabel + " \u00B7 " + doneClip.fps + "fps \u00B7 " + tag
                                }
                                if (vm.isSpeedFpsBoostOnly) {
                                    return "Preview 1x \u2192 " + vm.resolvedTargetFps + "fps"
                                }
                                return "Preview " + vm.speedPresetLabel
                            }
                            resolutionLabel: showingResult
                                                 ? (doneClip.width + "\u00D7" + doneClip.height + " \u00B7 " + doneClip.fps + "fps")
                                                 : (vm.sourceDisplayWidth + "\u00D7" + vm.sourceDisplayHeight + " \u00B7 " + vm.sourceFps + "fps")
                            trimStartMs: showingResult ? 0 : vm.trimStartMs
                            trimEndMs: showingResult ? -1 : vm.trimEndMs
                            playbackSpeed: showingResult ? 1.0 : [1.0, 0.5, 0.25, 0.125][vm.speedPresetIndex]
                            muteAudio: showingResult ? false : vm.muteAudio
                            suspendHardwareDecoder: vm.suspendPreviewDecoder
                            posterSource: vm.firstFilmstripThumb
                            suspendedBadgeText: vm.suspendedPreviewBadge
                            canResumeFromSuspended: vm.canResumeSuspendedPreview
                            onRequestResumeFromSuspended: vm.resumeSuspendedPreview()
                        }
                    }
                }

                // Celebratory Result Action Card
                Rectangle {
                    Layout.fillWidth: true
                    visible: vm.isRenderCompleted
                    implicitHeight: resCardCol.implicitHeight + 32
                    radius: 24
                    color: theme.withAlpha(theme.primaryContainer, 0.65)
                    border.width: 1
                    border.color: theme.withAlpha(theme.primary, 0.35)

                    ColumnLayout {
                        id: resCardCol
                        anchors.fill: parent
                        anchors.margins: 16
                        spacing: 12

                        readonly property var c: vm.completedClip || {}

                        RowLayout {
                            spacing: 8
                            PurrMoIcon { name: "AutoAwesome"; color: theme.primary; size: 22 }
                            Text {
                                Layout.fillWidth: true
                                text: resCardCol.c.isBoostResult
                                          ? ("Purr-fect " + (resCardCol.c.fps || 60) + " fps Boost Ready!")
                                          : "Purr-fect Slow Motion Ready!"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnPrimaryContainer
                            }
                        }

                        Text {
                            text: vm.formatDuration(resCardCol.c.originalDurationMs || 0) + " \u2192 " +
                                  vm.formatDuration(resCardCol.c.outputDurationMs || 0) + " \u00B7 Saved in My Clips"
                            font.family: theme.fontBody
                            font.weight: Font.Medium
                            font.pixelSize: 12
                            color: theme.withAlpha(theme.inkOnPrimaryContainer, 0.85)
                        }

                        RowLayout {
                            spacing: 8
                            Rectangle {
                                radius: height / 2
                                color: theme.withAlpha(theme.surface, 0.85)
                                border.width: 1
                                border.color: theme.withAlpha(theme.primary, 0.25)
                                implicitWidth: rResRow.implicitWidth + 20
                                implicitHeight: rResRow.implicitHeight + 10
                                Row {
                                    id: rResRow; anchors.centerIn: parent; spacing: 5
                                    PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "HighQuality"; color: theme.primary; size: 15 }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: (resCardCol.c.width || 0) + "\u00D7" + (resCardCol.c.height || 0) + " \u00B7 " + (resCardCol.c.fps || 30) + "fps"
                                        font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 12; color: theme.inkOnSurface
                                    }
                                }
                            }
                            Rectangle {
                                visible: (resCardCol.c.averageRenderFps || 0) >= 0.1
                                radius: height / 2
                                color: theme.withAlpha(theme.surface, 0.85)
                                border.width: 1
                                border.color: theme.withAlpha(theme.primary, 0.25)
                                implicitWidth: rSpdRow.implicitWidth + 20
                                implicitHeight: rSpdRow.implicitHeight + 10
                                Row {
                                    id: rSpdRow; anchors.centerIn: parent; spacing: 5
                                    PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "Speed"; color: theme.primary; size: 15 }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: (resCardCol.c.averageRenderFps || 0).toFixed(1) + " fps \u00B7 " +
                                              Math.max(0.1, (resCardCol.c.renderElapsedMs || 100) / 1000.0).toFixed(1) + "s"
                                        font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 12; color: theme.inkOnSurface
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            visible: resCardCol.c.wasFpsHardwareCapped === true
                            implicitHeight: capRow.implicitHeight + 16
                            radius: 14
                            color: theme.withAlpha(theme.secondaryContainer, 0.85)
                            border.width: 1; border.color: theme.withAlpha(theme.primary, 0.25)
                            RowLayout {
                                id: capRow; anchors.fill: parent; anchors.margins: 10; spacing: 8
                                PurrMoIcon { name: "HighQuality"; color: theme.primary; size: 16 }
                                Text {
                                    Layout.fillWidth: true; wrapMode: Text.WordWrap
                                    text: "Hardware capped " + (resCardCol.c.requestedFps || 0) + " fps \u2192 " +
                                          (resCardCol.c.fps || 0) + " fps at " + (resCardCol.c.width || 0) + "\u00D7" + (resCardCol.c.height || 0) +
                                          " to keep video razor sharp."
                                    font.family: theme.fontBody; font.weight: Font.Medium; font.pixelSize: 12; color: theme.inkOnSecondaryContainer
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Rectangle {
                                Layout.fillWidth: true
                                height: 48
                                radius: 24
                                color: resCardCol.c.savedToGallery ? theme.surfaceContainerHigh : theme.primary
                                opacity: resCardCol.c.savedToGallery ? 0.75 : 1.0

                                Row {
                                    anchors.centerIn: parent
                                    spacing: 6
                                    PurrMoIcon {
                                        anchors.verticalCenter: parent.verticalCenter
                                        name: resCardCol.c.savedToGallery ? "CheckCircle" : "SaveAlt"
                                        color: resCardCol.c.savedToGallery ? theme.inkOnSurfaceVariant : theme.inkOnPrimary
                                        size: 18
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: resCardCol.c.savedToGallery ? "Saved in Gallery" : "Save to Gallery"
                                        font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                                        color: resCardCol.c.savedToGallery ? theme.inkOnSurfaceVariant : theme.inkOnPrimary
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !resCardCol.c.savedToGallery
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: vm.saveClipToGallery(resCardCol.c.id)
                                }
                            }

                            Rectangle {
                                height: 48
                                radius: 24
                                color: "transparent"
                                border.width: 1
                                border.color: theme.outline
                                implicitWidth: shareBtnRow.implicitWidth + 32

                                Row {
                                    id: shareBtnRow
                                    anchors.centerIn: parent
                                    spacing: 6
                                    PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "Share"; color: theme.primary; size: 18 }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: "Share"
                                        font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                                        color: theme.primary
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: root.shareClipRequested(resCardCol.c.title || "PurrMo Clip", resCardCol.c.filePath || "")
                                }
                            }
                        }
                    }
                }

                // Error Banner
                Rectangle {
                    Layout.fillWidth: true
                    visible: vm.isRenderError
                    implicitHeight: errRow.implicitHeight + 28
                    radius: 20
                    color: theme.errorContainer

                    RowLayout {
                        id: errRow
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 8
                        Text {
                            Layout.fillWidth: true
                            text: vm.renderErrorMessage
                            wrapMode: Text.WordWrap
                            font.family: theme.fontBody
                            font.weight: Font.Medium
                            font.pixelSize: 14
                            color: theme.inkOnErrorContainer
                        }
                        Rectangle {
                            radius: 16; color: "transparent"
                            implicitWidth: errCloseText.implicitWidth + 16; implicitHeight: 34
                            Text {
                                id: errCloseText; anchors.centerIn: parent; text: "Close"
                                font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                                color: theme.inkOnErrorContainer
                            }
                            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: vm.dismissRenderError() }
                        }
                    }
                }

                // =============================================================
                // FULL STUDIO CONTROL DECK CARD
                // =============================================================
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: deckCol.implicitHeight + 36
                    radius: 28
                    color: theme.surfaceContainerLow
                    border.width: 1
                    border.color: theme.outlineVariant

                    ColumnLayout {
                        id: deckCol
                        anchors.fill: parent
                        anchors.margins: 18
                        spacing: 20

                        // 1. Visual Trim Timeline
                        TrimFilmstripBar {
                            Layout.fillWidth: true
                            theme: root.theme
                            vm: root.vm
                            thumbnails: vm.filmstripThumbs
                            totalDurationMs: vm.sourceDurationMs
                            trimStartMs: vm.trimStartMs
                            trimEndMs: vm.trimEndMs
                            projectedOutputDurationMs: vm.projectedOutputDurationMs
                            onTrimChanged: (s, e) => vm.updateTrimRange(s, e)
                            onStartInputSubmitted: (text) => vm.setTrimStartInput(text)
                            onEndInputSubmitted: (text) => vm.setTrimEndInput(text)
                        }

                        // 2. Speed & Mode Presets
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Text {
                                text: "Speed & Mode"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnSurface
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Repeater {
                                    model: [
                                        { label: "1x", sub: "FPS Boost" },
                                        { label: "0.5x", sub: "2\u00D7 slower" },
                                        { label: "0.25x", sub: "4\u00D7 slower" },
                                        { label: "0.125x", sub: "8\u00D7 slower" }
                                    ]
                                    delegate: Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: spCol.implicitHeight + 24
                                        radius: 20
                                        readonly property bool selected: vm.speedPresetIndex === index
                                        color: selected ? theme.primary : theme.surfaceContainer
                                        border.width: selected ? 0 : 1
                                        border.color: theme.outlineVariant

                                        Column {
                                            id: spCol
                                            anchors.centerIn: parent
                                            spacing: 2
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: modelData.label
                                                font.family: theme.fontDisplay
                                                font.weight: Font.Medium
                                                font.pixelSize: 16
                                                color: selected ? theme.inkOnPrimary : theme.inkOnSurface
                                            }
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: modelData.sub
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 11
                                                color: selected ? theme.withAlpha(theme.inkOnPrimary, 0.88) : theme.inkOnSurfaceVariant
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: vm.selectSpeedPreset(index)
                                        }
                                    }
                                }
                            }
                        }

                        // 2.5 Output Frame Rate + Hardware Pill
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "Output Frame Rate"
                                    font.family: theme.fontDisplay
                                    font.weight: Font.Medium
                                    font.pixelSize: 16
                                    color: theme.inkOnSurface
                                }
                                Item { Layout.fillWidth: true }
                                Rectangle {
                                    readonly property bool boosted: vm.resolvedTargetFps > vm.sourceFps
                                    radius: height / 2
                                    color: boosted ? theme.primaryContainer : theme.secondaryContainer
                                    implicitWidth: fpsPillRow.implicitWidth + 20
                                    implicitHeight: fpsPillRow.implicitHeight + 8

                                    Row {
                                        id: fpsPillRow
                                        anchors.centerIn: parent
                                        spacing: 4
                                        PurrMoIcon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            name: "Pets"
                                            color: theme.primary
                                            size: 14
                                        }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: (vm.resolvedTargetFps !== vm.sourceFps)
                                                      ? (vm.sourceFps + " \u2192 " + vm.resolvedTargetFps + " fps")
                                                      : (vm.resolvedTargetFps + " fps")
                                            font.family: theme.fontBody
                                            font.weight: Font.Bold
                                            font.pixelSize: 12
                                            color: parent.parent.boosted ? theme.inkOnPrimaryContainer : theme.inkOnSecondaryContainer
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Repeater {
                                    model: vm.fpsPresetInfos
                                    delegate: Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: fpsCardCol.implicitHeight + 20
                                        radius: 18
                                        readonly property bool selected: vm.targetFpsPresetIndex === modelData.index
                                        readonly property bool isCapped: modelData.isHardwareCapped === true
                                        color: (selected && isCapped) ? theme.withAlpha(theme.tertiaryContainer, 0.85)
                                               : (selected ? theme.primaryContainer
                                                  : (isCapped ? theme.surfaceContainerLow : theme.surfaceContainer))
                                        border.width: selected ? 1.5 : 1
                                        border.color: (selected && isCapped) ? theme.tertiary
                                                      : (selected ? theme.primary
                                                         : (isCapped ? theme.withAlpha(theme.outlineVariant, 0.7) : theme.outlineVariant))

                                        Column {
                                            id: fpsCardCol
                                            anchors.centerIn: parent
                                            spacing: 2
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: modelData.displayName
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 13
                                                color: (selected && isCapped) ? theme.inkOnTertiaryContainer
                                                       : (selected ? theme.inkOnPrimaryContainer
                                                          : (isCapped ? theme.withAlpha(theme.inkOnSurface, 0.78) : theme.inkOnSurface))
                                            }
                                            Row {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                spacing: 3
                                                readonly property color subCol: (selected && isCapped) ? theme.tertiary
                                                                                : (selected ? theme.primary
                                                                                   : (isCapped ? theme.withAlpha(theme.tertiary, 0.85) : theme.inkOnSurfaceVariant))
                                                PurrMoIcon {
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    visible: (modelData.iconName || "").length > 0
                                                    name: modelData.iconName || "Pets"
                                                    color: parent.subCol
                                                    size: 12
                                                }
                                                Text {
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: modelData.subtitleText
                                                    font.family: theme.fontBody
                                                    font.weight: Font.Bold
                                                    font.pixelSize: 11
                                                    color: parent.subCol
                                                }
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: vm.selectTargetFps(modelData.index)
                                        }
                                    }
                                }
                            }

                            // Custom Exact FPS panel (visible when "Custom" is selected)
                            Rectangle {
                                id: customFpsBox
                                Layout.fillWidth: true
                                visible: vm.targetFpsPresetIndex === 4
                                implicitHeight: customFpsCol.implicitHeight + 22
                                radius: 18
                                color: theme.surfaceContainer
                                border.width: 1
                                border.color: theme.withAlpha(theme.primary, 0.45)

                                readonly property int liveCustomFps: vm.customFps
                                onLiveCustomFpsChanged: {
                                    if (!customFpsField.activeFocus) {
                                        customFpsField.text = liveCustomFps.toString()
                                        customFpsField.dirty = false
                                    }
                                }

                                ColumnLayout {
                                    id: customFpsCol
                                    anchors.fill: parent
                                    anchors.margins: 12
                                    spacing: 10

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 1
                                            Text {
                                                text: "Exact Output FPS"
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 13
                                                color: theme.inkOnSurface
                                            }
                                            Text {
                                                text: "Match your display refresh (15\u2013360 fps)"
                                                font.family: theme.fontBody
                                                font.weight: Font.Medium
                                                font.pixelSize: 11
                                                color: theme.inkOnSurfaceVariant
                                            }
                                        }

                                        Rectangle {
                                            width: 30
                                            height: 30
                                            radius: 10
                                            color: decFpsMouse.containsMouse ? theme.primaryContainer : theme.surfaceContainerHigh
                                            border.width: 1
                                            border.color: theme.outlineVariant
                                            Text {
                                                anchors.centerIn: parent
                                                text: "\u2212"
                                                font.family: theme.fontDisplay
                                                font.weight: Font.Bold
                                                font.pixelSize: 16
                                                color: decFpsMouse.containsMouse ? theme.primary : theme.inkOnSurface
                                            }
                                            MouseArea {
                                                id: decFpsMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    customFpsBox.forceActiveFocus()
                                                    vm.setCustomFps(vm.customFps - 1)
                                                }
                                            }
                                        }

                                        Rectangle {
                                            width: 92
                                            height: 32
                                            radius: 11
                                            color: theme.surface
                                            border.width: customFpsField.activeFocus ? 1.5 : 1
                                            border.color: customFpsField.activeFocus ? theme.primary : theme.outlineVariant

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: 8
                                                anchors.rightMargin: 8
                                                spacing: 4

                                                TextInput {
                                                    id: customFpsField
                                                    Layout.fillWidth: true
                                                    verticalAlignment: TextInput.AlignVCenter
                                                    horizontalAlignment: TextInput.AlignRight
                                                    font.family: theme.fontBody
                                                    font.weight: Font.Bold
                                                    font.pixelSize: 14
                                                    color: theme.inkOnSurface
                                                    selectionColor: theme.primaryContainer
                                                    selectedTextColor: theme.inkOnPrimaryContainer
                                                    selectByMouse: true
                                                    maximumLength: 8

                                                    property bool dirty: false

                                                    function commitFps() {
                                                        if (dirty) {
                                                            dirty = false
                                                            vm.setCustomFpsInput(text)
                                                        }
                                                        text = vm.customFps.toString()
                                                    }

                                                    Component.onCompleted: text = vm.customFps.toString()
                                                    onTextEdited: dirty = true
                                                    onAccepted: {
                                                        commitFps()
                                                        customFpsBox.forceActiveFocus()
                                                    }
                                                    onEditingFinished: commitFps()
                                                    onActiveFocusChanged: {
                                                        if (activeFocus) {
                                                            dirty = false
                                                            selectAll()
                                                        } else {
                                                            commitFps()
                                                        }
                                                    }
                                                    Keys.onEscapePressed: {
                                                        dirty = false
                                                        text = vm.customFps.toString()
                                                        customFpsBox.forceActiveFocus()
                                                    }
                                                }

                                                Text {
                                                    text: "fps"
                                                    font.family: theme.fontBody
                                                    font.weight: Font.Bold
                                                    font.pixelSize: 11
                                                    color: theme.inkOnSurfaceVariant
                                                }
                                            }
                                        }

                                        Rectangle {
                                            width: 30
                                            height: 30
                                            radius: 10
                                            color: incFpsMouse.containsMouse ? theme.primaryContainer : theme.surfaceContainerHigh
                                            border.width: 1
                                            border.color: theme.outlineVariant
                                            Text {
                                                anchors.centerIn: parent
                                                text: "+"
                                                font.family: theme.fontDisplay
                                                font.weight: Font.Bold
                                                font.pixelSize: 16
                                                color: incFpsMouse.containsMouse ? theme.primary : theme.inkOnSurface
                                            }
                                            MouseArea {
                                                id: incFpsMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    customFpsBox.forceActiveFocus()
                                                    vm.setCustomFps(vm.customFps + 1)
                                                }
                                            }
                                        }
                                    }

                                    Flow {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        Repeater {
                                            model: [48, 50, 75, 90, 144, 165, 180, 200, 300, 360]
                                            delegate: Rectangle {
                                                readonly property bool isChosen: vm.customFps === modelData
                                                radius: height / 2
                                                color: isChosen ? theme.primary : theme.surfaceContainerHigh
                                                border.width: isChosen ? 0 : 1
                                                border.color: theme.outlineVariant
                                                implicitWidth: chipText.implicitWidth + 16
                                                implicitHeight: chipText.implicitHeight + 8

                                                Text {
                                                    id: chipText
                                                    anchors.centerIn: parent
                                                    text: modelData + " fps"
                                                    font.family: theme.fontBody
                                                    font.weight: Font.Bold
                                                    font.pixelSize: 11
                                                    color: isChosen ? theme.inkOnPrimary : theme.inkOnSurface
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: {
                                                        customFpsBox.forceActiveFocus()
                                                        vm.setCustomFps(modelData)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            HardwareStatusPill {
                                Layout.fillWidth: true
                                theme: root.theme
                                profile: vm.hardwareProfile
                                onClicked: hwSheet.open()
                            }

                            Text {
                                Layout.fillWidth: true
                                visible: vm.isSpeedFpsBoostOnly && vm.sourceFps >= vm.resolvedTargetFps
                                text: "Source is already " + vm.sourceFps + " fps \u2014 try a higher FPS or Slow-Mo for extra silkiness!"
                                font.family: theme.fontBody
                                font.weight: Font.Medium
                                font.pixelSize: 12
                                color: theme.primary
                                wrapMode: Text.WordWrap
                            }
                        }

                        // 3. Optical-Flow Smoothness Preset
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "Optical-Flow Smoothness"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnSurface
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Repeater {
                                    model: ["Fast", "Balanced", "Silky"]
                                    delegate: Rectangle {
                                        Layout.fillWidth: true
                                        height: 48
                                        radius: 24
                                        readonly property bool selected: vm.smoothnessPresetIndex === index
                                        color: selected ? theme.primaryContainer : "transparent"
                                        border.width: selected ? 0 : 1
                                        border.color: theme.outline

                                        Row {
                                            anchors.centerIn: parent
                                            spacing: 6
                                            PurrMoIcon {
                                                visible: selected
                                                anchors.verticalCenter: parent.verticalCenter
                                                name: "Check"
                                                color: theme.inkOnPrimaryContainer
                                                size: 16
                                            }
                                            Text {
                                                anchors.verticalCenter: parent.verticalCenter
                                                text: modelData
                                                font.family: theme.fontDisplay
                                                font.weight: Font.Medium
                                                font.pixelSize: 14
                                                color: selected ? theme.inkOnPrimaryContainer : theme.inkOnSurfaceVariant
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: vm.selectSmoothnessPreset(index)
                                        }
                                    }
                                }
                            }
                        }

                        // 3.5 Output Quality & Resolution Tier
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: "Output Quality"
                                    font.family: theme.fontDisplay
                                    font.weight: Font.Medium
                                    font.pixelSize: 16
                                    color: theme.inkOnSurface
                                }
                                Item { Layout.fillWidth: true }
                                Rectangle {
                                    radius: height / 2
                                    color: theme.secondaryContainer
                                    implicitWidth: projResRow.implicitWidth + 20
                                    implicitHeight: projResRow.implicitHeight + 8

                                    Row {
                                        id: projResRow
                                        anchors.centerIn: parent
                                        spacing: 4
                                        PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "HighQuality"; color: theme.primary; size: 15 }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: vm.projectedOutWidth + "\u00D7" + vm.projectedOutHeight
                                            font.family: theme.fontBody
                                            font.weight: Font.Bold
                                            font.pixelSize: 12
                                            color: theme.inkOnSecondaryContainer
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                Repeater {
                                    model: [
                                        { title: "Compact", hint: "720p \u00B7 Light" },
                                        { title: "Full HD", hint: "Up to 1080p" },
                                        { title: "Original", hint: "Native Res" }
                                    ]
                                    delegate: Rectangle {
                                        Layout.fillWidth: true
                                        implicitHeight: qualCol.implicitHeight + 20
                                        radius: 18
                                        readonly property bool selected: vm.outputQualityIndex === index
                                        color: selected ? theme.primaryContainer : theme.surfaceContainer
                                        border.width: selected ? 1.5 : 1
                                        border.color: selected ? theme.primary : theme.outlineVariant

                                        Column {
                                            id: qualCol
                                            anchors.centerIn: parent
                                            spacing: 2
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: modelData.title
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 14
                                                color: selected ? theme.inkOnPrimaryContainer : theme.inkOnSurface
                                            }
                                            Text {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                text: modelData.hint
                                                font.family: theme.fontBody
                                                font.weight: Font.Bold
                                                font.pixelSize: 11
                                                color: selected ? theme.primary : theme.inkOnSurfaceVariant
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: vm.selectOutputQuality(index)
                                        }
                                    }
                                }
                            }
                        }

                        // 4. Soundtrack Toggle
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Text {
                                text: "Soundtrack"
                                font.family: theme.fontDisplay
                                font.weight: Font.Medium
                                font.pixelSize: 16
                                color: theme.inkOnSurface
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                Rectangle {
                                    Layout.fillWidth: true
                                    height: 48
                                    radius: 24
                                    readonly property bool selected: vm.muteAudio
                                    color: selected ? theme.secondaryContainer : "transparent"
                                    border.width: selected ? 0 : 1
                                    border.color: theme.outline

                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 6
                                        PurrMoIcon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            name: "VolumeOff"
                                            color: parent.parent.selected ? theme.inkOnSecondaryContainer : theme.inkOnSurfaceVariant
                                            size: 18
                                        }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "Mute (Dreamy)"
                                            font.family: theme.fontDisplay
                                            font.weight: Font.Medium
                                            font.pixelSize: 14
                                            color: parent.parent.selected ? theme.inkOnSecondaryContainer : theme.inkOnSurfaceVariant
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: vm.setMuteAudio(true)
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    height: 48
                                    radius: 24
                                    readonly property bool selected: !vm.muteAudio && vm.sourceHasAudio
                                    opacity: vm.sourceHasAudio ? 1.0 : 0.45
                                    color: selected ? theme.secondaryContainer : "transparent"
                                    border.width: selected ? 0 : 1
                                    border.color: theme.outline

                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 6
                                        PurrMoIcon {
                                            anchors.verticalCenter: parent.verticalCenter
                                            name: "VolumeUp"
                                            color: parent.parent.selected ? theme.inkOnSecondaryContainer : theme.inkOnSurfaceVariant
                                            size: 18
                                        }
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: {
                                                if (!vm.sourceHasAudio) return "No Audio"
                                                var base = vm.isSpeedFpsBoostOnly ? "Original Audio" : "Slow-Mo Audio"
                                                if (vm.sourceAudioTrackCount > 1) return base + " (" + vm.sourceAudioTrackCount + ")"
                                                return base
                                            }
                                            font.family: theme.fontDisplay
                                            font.weight: Font.Medium
                                            font.pixelSize: 14
                                            color: parent.parent.selected ? theme.inkOnSecondaryContainer : theme.inkOnSurfaceVariant
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: vm.sourceHasAudio
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: vm.setMuteAudio(false)
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                visible: vm.sourceSubtitleTrackCount > 0 || (vm.sourceAudioTrackCount > 1 && !vm.muteAudio)
                                spacing: 6

                                PurrMoIcon {
                                    name: "Subtitles"
                                    color: theme.primary
                                    size: 16
                                }
                                Text {
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    font.family: theme.fontBody
                                    font.weight: Font.Medium
                                    font.pixelSize: 12
                                    color: theme.primary
                                    text: {
                                        var parts = []
                                        if (vm.sourceAudioTrackCount > 1 && !vm.muteAudio) {
                                            parts.push("All " + vm.sourceAudioTrackCount + " audio tracks")
                                        }
                                        if (vm.sourceSubtitleTrackCount > 0) {
                                            parts.push(vm.sourceSubtitleTrackCount + (vm.sourceSubtitleTrackCount === 1 ? " subtitle track" : " subtitle tracks"))
                                        }
                                        return "Preserving " + parts.join(" & ") + " synced in output MP4."
                                    }
                                }
                            }
                        }
                    }
                }

                // Primary Create PurrMo / Boost FPS / Add to Queue CTA Button
                Rectangle {
                    Layout.fillWidth: true
                    height: 56
                    radius: 28
                    color: vm.isLoadingVideo ? theme.withAlpha(theme.primary, 0.5) : theme.primary

                    Row {
                        anchors.centerIn: parent
                        spacing: 10
                        PurrMoIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: vm.isRendering ? "PlaylistAdd" : "AutoAwesome"
                            color: theme.inkOnPrimary
                            size: 22
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: vm.primaryCtaLabel
                            font.family: theme.fontDisplay
                            font.weight: Font.Medium
                            font.pixelSize: 16
                            color: theme.inkOnPrimary
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: !vm.isLoadingVideo
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: vm.startRender()
                    }
                }

                Item { Layout.preferredHeight: 16 }
            }
        }
    }
}
