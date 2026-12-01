import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "./components"

Item {
    id: root
    required property var theme
    required property var vm
    property var selectedClipId: 0
    property var pendingRenameClip: null
    property var pendingDeleteClip: null

    signal goToStudioRequested()
    signal shareClipRequested(string title, string filePath)

    function findClipById(cid) {
        if (!cid || cid <= 0) return null
        var list = vm.savedClips || []
        for (var i = 0; i < list.length; ++i) {
            if (list[i].id === cid) return list[i]
        }
        return null
    }

    readonly property var activeDetailClip: findClipById(selectedClipId)

    Connections {
        target: root.vm
        function onNavigationChanged() {
            if (vm.pendingDetailClipId > 0) {
                root.selectedClipId = vm.pendingDetailClipId
            }
        }
    }

    Component.onCompleted: {
        if (vm.pendingDetailClipId > 0) {
            selectedClipId = vm.pendingDetailClipId
        }
    }

    // Clip Detail Player Modal
    Popup {
        id: detailPopup
        visible: root.activeDetailClip !== null
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: {
            root.selectedClipId = 0
            vm.clearPendingDetailClip()
        }
        anchors.centerIn: Overlay.overlay
        width: Math.min(560, parent ? parent.width * 0.94 : 520)
        height: detailCol.implicitHeight + 36
        padding: 0

        background: Rectangle {
            radius: 30
            color: theme.surfaceContainerLow
            border.width: 1
            border.color: theme.outlineVariant
        }
        Overlay.modal: Rectangle { color: "#881B1116" }

        ColumnLayout {
            id: detailCol
            anchors.fill: parent
            anchors.margins: 18
            spacing: 14
            readonly property var clip: root.activeDetailClip || {}

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        text: detailCol.clip.title || ""
                        font.family: theme.fontDisplay
                        font.weight: Font.DemiBold
                        font.pixelSize: 20
                        color: theme.inkOnSurface
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: vm.formatDuration(detailCol.clip.originalDurationMs || 0) + " \u2192 " +
                              vm.formatDuration(detailCol.clip.outputDurationMs || 0) + " \u00B7 " +
                              (detailCol.clip.qualityPreset || "") + " Flow"
                        font.family: theme.fontBody
                        font.weight: Font.Medium
                        font.pixelSize: 12
                        color: theme.inkOnSurfaceVariant
                        elide: Text.ElideRight
                    }
                }
                Rectangle {
                    width: 38; height: 38; radius: 19; color: "transparent"
                    PurrMoIcon { anchors.centerIn: parent; name: "Close"; color: theme.inkOnSurface; size: 22 }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.selectedClipId = 0
                            vm.clearPendingDetailClip()
                        }
                    }
                }
            }

            Loader {
                Layout.fillWidth: true
                Layout.preferredHeight: item ? item.height : 280
                active: root.activeDetailClip !== null
                sourceComponent: Component {
                    VideoPlayerStage {
                        theme: root.theme
                        vm: root.vm
                        videoSource: detailCol.clip.fileUrl || ""
                        badgeLabel: "PurrMo " + (detailCol.clip.badgeLabel || "")
                        resolutionLabel: (detailCol.clip.width || 0) + "\u00D7" + (detailCol.clip.height || 0) + " \u00B7 " + (detailCol.clip.fps || 30) + "fps"
                        playbackSpeed: 1.0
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
                    color: detailCol.clip.savedToGallery ? theme.surfaceContainerHigh : theme.primary
                    opacity: detailCol.clip.savedToGallery ? 0.75 : 1.0

                    Row {
                        anchors.centerIn: parent
                        spacing: 6
                        PurrMoIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: detailCol.clip.savedToGallery ? "CheckCircle" : "SaveAlt"
                            color: detailCol.clip.savedToGallery ? theme.inkOnSurfaceVariant : theme.inkOnPrimary
                            size: 18
                        }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: detailCol.clip.savedToGallery ? "Saved in Gallery" : "Save to Gallery"
                            font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                            color: detailCol.clip.savedToGallery ? theme.inkOnSurfaceVariant : theme.inkOnPrimary
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: !detailCol.clip.savedToGallery
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: vm.saveClipToGallery(detailCol.clip.id)
                    }
                }

                Rectangle {
                    height: 48; radius: 24; color: "transparent"
                    border.width: 1; border.color: theme.outline
                    implicitWidth: dShareRow.implicitWidth + 32
                    Row {
                        id: dShareRow; anchors.centerIn: parent; spacing: 6
                        PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "Share"; color: theme.primary; size: 18 }
                        Text {
                            anchors.verticalCenter: parent.verticalCenter; text: "Share"
                            font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.primary
                        }
                    }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: root.shareClipRequested(detailCol.clip.title || "", detailCol.clip.filePath || "")
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Rectangle {
                    radius: 18; color: "transparent"
                    implicitWidth: renBtnRow.implicitWidth + 20; implicitHeight: 38
                    Row {
                        id: renBtnRow; anchors.centerIn: parent; spacing: 4
                        PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "Edit"; color: theme.primary; size: 16 }
                        Text { anchors.verticalCenter: parent.verticalCenter; text: "Rename"; font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.primary }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.pendingRenameClip = detailCol.clip }
                }
                Rectangle {
                    radius: 18; color: "transparent"
                    implicitWidth: delBtnRow.implicitWidth + 20; implicitHeight: 38
                    Row {
                        id: delBtnRow; anchors.centerIn: parent; spacing: 4
                        PurrMoIcon { anchors.verticalCenter: parent.verticalCenter; name: "DeleteOutline"; color: theme.error; size: 16 }
                        Text { anchors.verticalCenter: parent.verticalCenter; text: "Delete"; font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.error }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.pendingDeleteClip = detailCol.clip }
                }
            }
        }
    }

    // Rename Dialog
    Popup {
        id: renamePopup
        visible: root.pendingRenameClip !== null
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: root.pendingRenameClip = null
        onOpened: {
            renameField.text = root.pendingRenameClip ? (root.pendingRenameClip.title || "") : ""
            renameField.forceActiveFocus()
        }
        anchors.centerIn: Overlay.overlay
        width: Math.min(380, parent ? parent.width - 40 : 360)
        height: renameCol.implicitHeight + 44
        padding: 0
        background: Rectangle { radius: 26; color: theme.surfaceContainerLow; border.width: 1; border.color: theme.outlineVariant }
        Overlay.modal: Rectangle { color: "#881B1116" }

        ColumnLayout {
            id: renameCol
            anchors.fill: parent; anchors.margins: 22; spacing: 14
            Text {
                text: "Rename PurrMo Clip"
                font.family: theme.fontDisplay; font.weight: Font.DemiBold; font.pixelSize: 20; color: theme.inkOnSurface
            }
            TextField {
                id: renameField
                Layout.fillWidth: true
                placeholderText: "Clip title"
                maximumLength: 48
                font.family: theme.fontBody; font.pixelSize: 15
                color: theme.inkOnSurface
                background: Rectangle {
                    radius: 16
                    color: theme.surfaceContainer
                    border.width: renameField.activeFocus ? 2 : 1
                    border.color: renameField.activeFocus ? theme.primary : theme.outline
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Rectangle {
                    radius: 18; color: "transparent"; implicitWidth: 78; height: 40
                    Text { anchors.centerIn: parent; text: "Cancel"; font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.primary }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.pendingRenameClip = null }
                }
                Rectangle {
                    radius: 20
                    color: renameField.text.trim().length > 0 ? theme.primary : theme.surfaceContainerHigh
                    implicitWidth: 84; height: 40
                    Text {
                        anchors.centerIn: parent; text: "Save"
                        font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14
                        color: renameField.text.trim().length > 0 ? theme.inkOnPrimary : theme.inkOnSurfaceVariant
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: renameField.text.trim().length > 0
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: {
                            vm.renameClip(root.pendingRenameClip.id, renameField.text.trim())
                            root.pendingRenameClip = null
                        }
                    }
                }
            }
        }
    }

    // Delete Confirmation Dialog
    Popup {
        id: deletePopup
        visible: root.pendingDeleteClip !== null
        modal: true
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onClosed: root.pendingDeleteClip = null
        anchors.centerIn: Overlay.overlay
        width: Math.min(380, parent ? parent.width - 40 : 360)
        height: delCol.implicitHeight + 44
        padding: 0
        background: Rectangle { radius: 26; color: theme.surfaceContainerLow; border.width: 1; border.color: theme.outlineVariant }
        Overlay.modal: Rectangle { color: "#881B1116" }

        ColumnLayout {
            id: delCol
            anchors.fill: parent; anchors.margins: 22; spacing: 14
            Text { text: "Delete Clip?"; font.family: theme.fontDisplay; font.weight: Font.DemiBold; font.pixelSize: 20; color: theme.inkOnSurface }
            Text {
                Layout.fillWidth: true; wrapMode: Text.WordWrap
                text: "This removes the rendered clip from PurrMo on this device. Copies already saved to your Videos/PurrMo folder stay safe."
                font.family: theme.fontBody; font.weight: Font.Medium; font.pixelSize: 14; color: theme.inkOnSurfaceVariant
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Rectangle {
                    radius: 18; color: "transparent"; implicitWidth: 78; height: 40
                    Text { anchors.centerIn: parent; text: "Cancel"; font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.primary }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.pendingDeleteClip = null }
                }
                Rectangle {
                    radius: 20; color: theme.primary; implicitWidth: 88; height: 40
                    Text { anchors.centerIn: parent; text: "Delete"; font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.inkOnPrimary }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            var cid = root.pendingDeleteClip.id
                            if (root.selectedClipId === cid) {
                                root.selectedClipId = 0
                                vm.clearPendingDetailClip()
                            }
                            vm.deleteClip(cid)
                            root.pendingDeleteClip = null
                        }
                    }
                }
            }
        }
    }

    // =========================================================================
    // EMPTY STATE vs CLIPS GRID
    // =========================================================================
    ColumnLayout {
        visible: vm.savedClipsCount === 0
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 56)
        spacing: 0

        RoundedImage {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: parent.width * 0.78
            Layout.preferredHeight: 190
            radius: 28
            source: "qrc:/images/img_purrmo_empty_gallery.webp"
            fillMode: Image.PreserveAspectCrop
        }

        Item { Layout.preferredHeight: 22 }

        Text {
            Layout.fillWidth: true
            text: "No PurrMos Yet"
            font.family: theme.fontDisplay; font.weight: Font.DemiBold; font.pixelSize: 22
            color: theme.inkOnSurface; horizontalAlignment: Text.AlignHCenter
        }

        Item { Layout.preferredHeight: 8 }

        Text {
            Layout.fillWidth: true
            text: "Pick a video or try our sample cat clip in the Studio to create your first silky slow-motion masterpiece."
            font.family: theme.fontBody; font.weight: Font.Medium; font.pixelSize: 14
            color: theme.inkOnSurfaceVariant; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
        }

        Item { Layout.preferredHeight: 22 }

        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            implicitWidth: openStudioLbl.implicitWidth + 44
            height: 50; radius: 25
            color: theme.primary
            Text {
                id: openStudioLbl; anchors.centerIn: parent; text: "Open Studio"
                font.family: theme.fontDisplay; font.weight: Font.Medium; font.pixelSize: 14; color: theme.inkOnPrimary
            }
            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.goToStudioRequested() }
        }
    }

    ColumnLayout {
        visible: vm.savedClipsCount > 0
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(900, parent.width - 36)
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Layout.bottomMargin: 4

            Text {
                text: "My PurrMo Clips"
                font.family: theme.fontDisplay; font.weight: Font.DemiBold; font.pixelSize: 22
                color: theme.inkOnSurface
            }
            Item { Layout.fillWidth: true }
            Rectangle {
                radius: height / 2; color: theme.primaryContainer
                implicitWidth: countBadgeText.implicitWidth + 24; implicitHeight: countBadgeText.implicitHeight + 10
                Text {
                    id: countBadgeText; anchors.centerIn: parent
                    text: vm.savedClipsCount + (vm.savedClipsCount === 1 ? " clip" : " clips")
                    font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 12
                    color: theme.inkOnPrimaryContainer
                }
            }
        }

        GridView {
            id: clipsGrid
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            readonly property int cols: Math.max(1, Math.floor((width + 12) / 180))
            cellWidth: width / cols
            cellHeight: 212
            model: vm.savedClips

            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Item {
                width: clipsGrid.cellWidth
                height: clipsGrid.cellHeight

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 6
                    radius: 22
                    color: theme.surfaceContainerLow
                    border.width: 1
                    border.color: theme.outlineVariant
                    clip: true

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 132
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
                                size: 36
                                visible: (modelData.thumbnailUrl || "").length === 0
                            }

                            // Play circle
                            Rectangle {
                                anchors.centerIn: parent
                                width: 40; height: 40; radius: 20
                                color: "#9926141D"
                                PurrMoIcon { anchors.centerIn: parent; name: "PlayArrow"; color: "#FFFFFF"; size: 24 }
                            }

                            // Speed / FPS badge
                            Rectangle {
                                anchors.top: parent.top; anchors.left: parent.left; anchors.margins: 8
                                radius: height / 2; color: theme.withAlpha(theme.primary, 0.92)
                                implicitWidth: cSpdText.implicitWidth + 16; implicitHeight: cSpdText.implicitHeight + 6
                                Text {
                                    id: cSpdText; anchors.centerIn: parent; text: modelData.badgeLabel
                                    font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 11; color: theme.inkOnPrimary
                                }
                            }

                            // Saved checkmark
                            Rectangle {
                                visible: modelData.savedToGallery === true
                                anchors.top: parent.top; anchors.right: parent.right; anchors.margins: 8
                                width: 22; height: 22; radius: 11
                                color: theme.withAlpha(theme.tertiaryContainer, 0.95)
                                PurrMoIcon { anchors.centerIn: parent; name: "CheckCircle"; color: theme.inkOnTertiaryContainer; size: 14 }
                            }

                            // Duration pill
                            Rectangle {
                                anchors.bottom: parent.bottom; anchors.right: parent.right; anchors.margins: 8
                                radius: height / 2; color: "#AA26141D"
                                implicitWidth: cDurText.implicitWidth + 14; implicitHeight: cDurText.implicitHeight + 6
                                Text {
                                    id: cDurText; anchors.centerIn: parent
                                    text: vm.formatDuration(modelData.outputDurationMs)
                                    font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 11; color: "#FFEEF4"
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: 12
                            Layout.rightMargin: 4
                            Layout.topMargin: 8
                            Layout.bottomMargin: 10
                            spacing: 4

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    font.family: theme.fontBody; font.weight: Font.Bold; font.pixelSize: 14
                                    color: theme.inkOnSurface; elide: Text.ElideRight
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: vm.formatClipDate(modelData.createdAtMs) + " \u00B7 " + modelData.qualityPreset
                                    font.family: theme.fontBody; font.weight: Font.Medium; font.pixelSize: 12
                                    color: theme.inkOnSurfaceVariant; elide: Text.ElideRight
                                }
                            }

                            Rectangle {
                                width: 34; height: 34; radius: 17; color: "transparent"
                                PurrMoIcon { anchors.centerIn: parent; name: "MoreVert"; color: theme.inkOnSurfaceVariant; size: 20 }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: (mouse) => {
                                        mouse.accepted = true
                                        clipMenu.open()
                                    }
                                }

                                Menu {
                                    id: clipMenu
                                    background: Rectangle {
                                        radius: 16
                                        color: theme.surfaceContainerLow
                                        border.width: 1
                                        border.color: theme.outlineVariant
                                    }
                                    MenuItem {
                                        text: "Save to Gallery"
                                        onTriggered: vm.saveClipToGallery(modelData.id)
                                    }
                                    MenuItem {
                                        text: "Share"
                                        onTriggered: root.shareClipRequested(modelData.title, modelData.filePath)
                                    }
                                    MenuItem {
                                        text: "Rename"
                                        onTriggered: root.pendingRenameClip = modelData
                                    }
                                    MenuItem {
                                        text: "Delete"
                                        onTriggered: root.pendingDeleteClip = modelData
                                    }
                                }
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        z: -1
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selectedClipId = modelData.id
                    }
                }
            }
        }
    }
}
