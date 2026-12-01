import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Layouts
import "./components"

ApplicationWindow {
    id: win
    visible: true
    width: 1024
    height: 820
    minimumWidth: 440
    minimumHeight: 620
    title: "PurrMo \u2014 Silky Optical-Flow Slow Motion"
    color: win.appTheme.background

    Material.theme: win.appTheme.dark ? Material.Dark : Material.Light
    Material.accent: win.appTheme.primary
    Material.primary: win.appTheme.primary

    readonly property var appVm: vm
    readonly property Theme appTheme: Theme {
        dark: win.appVm.darkThemeEnabled
    }

    readonly property bool useNavigationRail: width >= 600

    Connections {
        target: win.appVm
        function onFallbackFileDialogRequested() {
            fallbackFileDialog.open()
        }
    }

    FileDialog {
        id: fallbackFileDialog
        title: "Pick a Video for PurrMo"
        nameFilters: ["Video files (*.mp4 *.mov *.mkv *.webm *.avi *.m4v)", "All files (*)"]
        onAccepted: win.appVm.loadVideoFromPathOrUrl(selectedFile.toString(), false)
    }

    ShareClipDialog {
        id: shareDialog
        theme: win.appTheme
        vm: win.appVm
    }

    RenderQueueSheet {
        id: queueSheet
        theme: win.appTheme
        vm: win.appVm
        snapshot: win.appVm.queueSnapshot
        visible: win.appVm.showQueueSheet
        onClosed: win.appVm.showQueueSheet = false
        onOpenCompletedClip: (cid) => win.appVm.openClipDetailInGallery(cid)
    }

    Shortcut {
        sequence: "Ctrl+O"
        context: Qt.ApplicationShortcut
        onActivated: win.appVm.pickVideo(win)
    }

    Shortcut {
        sequence: "Space"
        context: Qt.ApplicationShortcut
        onActivated: {
            if (win.appVm.activeTab === 0 && !queueSheet.visible) {
                studioScreen.toggleActivePlayer()
            }
        }
    }

    // Drag & Drop video anywhere on the window
    DropArea {
        anchors.fill: parent
        z: 100
        onDropped: (drop) => {
            if (drop.hasUrls && drop.urls.length > 0) {
                win.appVm.loadVideoFromPathOrUrl(drop.urls[0].toString(), true)
            }
        }
    }

    // Background Strawberry Milk Radial Glow Atmosphere
    StrawberryMilkAtmosphere {
        anchors.fill: parent
        theme: win.appTheme
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Top App Bar
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 64

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 18
                anchors.rightMargin: 14
                spacing: 10

                CatEarBrandMark {
                    theme: win.appTheme
                    size: 34
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    Text {
                        text: "PurrMo"
                        font.family: win.appTheme.fontDisplay
                        font.weight: Font.DemiBold
                        font.pixelSize: 20
                        color: win.appTheme.inkOnSurface
                    }
                    Text {
                        text: "Silky Optical-Flow Slow Motion"
                        font.family: win.appTheme.fontBody
                        font.weight: Font.Bold
                        font.pixelSize: 11
                        color: win.appTheme.inkOnSurfaceVariant
                    }
                }

                Rectangle {
                    width: 42; height: 42; radius: 21
                    color: "transparent"
                    PurrMoIcon {
                        anchors.centerIn: parent
                        name: win.appTheme.dark ? "LightMode" : "DarkMode"
                        color: win.appTheme.primary
                        size: 22
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: win.appVm.toggleDarkTheme()
                    }
                }
            }
        }

        // Main Content (NavigationRail + Stack on wide desktop; Stack + NavigationBar on narrow)
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // Adaptive Left NavigationRail (width >= 600)
            Rectangle {
                visible: win.useNavigationRail
                Layout.preferredWidth: 86
                Layout.fillHeight: true
                color: win.appTheme.surfaceContainerLow

                ColumnLayout {
                    anchors.top: parent.top
                    anchors.topMargin: 16
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 14

                    // Rail Item 1: Studio
                    ColumnLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 4
                        Rectangle {
                            Layout.alignment: Qt.AlignHCenter
                            width: 56; height: 32; radius: 16
                            color: win.appVm.activeTab === 0 ? win.appTheme.secondaryContainer : "transparent"
                            PurrMoIcon {
                                anchors.centerIn: parent
                                name: win.appVm.activeTab === 0 ? "AutoAwesome" : "AutoAwesomeOutlined"
                                color: win.appVm.activeTab === 0 ? win.appTheme.inkOnSecondaryContainer : win.appTheme.inkOnSurfaceVariant
                                size: 22
                            }
                            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.appVm.activeTab = 0 }
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: "Studio"
                            font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 12
                            color: win.appVm.activeTab === 0 ? win.appTheme.inkOnSurface : win.appTheme.inkOnSurfaceVariant
                        }
                    }

                    // Rail Item 2: My Clips
                    ColumnLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 4
                        Item {
                            Layout.alignment: Qt.AlignHCenter
                            width: 56; height: 32
                            Rectangle {
                                anchors.fill: parent; radius: 16
                                color: win.appVm.activeTab === 1 ? win.appTheme.secondaryContainer : "transparent"
                                PurrMoIcon {
                                    anchors.centerIn: parent
                                    name: win.appVm.activeTab === 1 ? "VideoLibrary" : "VideoLibraryOutlined"
                                    color: win.appVm.activeTab === 1 ? win.appTheme.inkOnSecondaryContainer : win.appTheme.inkOnSurfaceVariant
                                    size: 22
                                }
                                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.appVm.activeTab = 1 }
                            }
                            Rectangle {
                                visible: win.appVm.savedClipsCount > 0
                                anchors.top: parent.top; anchors.right: parent.right; anchors.rightMargin: 6
                                height: 16; radius: 8
                                width: Math.max(16, railBadgeTxt.implicitWidth + 8)
                                color: win.appTheme.error
                                Text {
                                    id: railBadgeTxt; anchors.centerIn: parent
                                    text: win.appVm.savedClipsCount
                                    font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 10; color: win.appTheme.inkOnError
                                }
                            }
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: "My Clips"
                            font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 12
                            color: win.appVm.activeTab === 1 ? win.appTheme.inkOnSurface : win.appTheme.inkOnSurfaceVariant
                        }
                    }
                }
            }

            // Center Stack + Top Queue Banner
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Compact live Queue Banner
                Rectangle {
                    id: queueBanner
                    readonly property var qs: win.appVm.queueSnapshot || {}
                    readonly property bool shouldShow: ((qs.hasActiveJob === true) || ((qs.pendingCount || 0) > 0)) &&
                                                       (win.appVm.isRenderDialogMinimized || win.appVm.activeTab !== 0)
                    visible: shouldShow
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 18
                    Layout.topMargin: 6
                    Layout.bottomMargin: 6
                    implicitHeight: bannerCol.implicitHeight + 20
                    radius: 20
                    color: win.appTheme.primaryContainer
                    border.width: 1
                    border.color: win.appTheme.withAlpha(win.appTheme.primary, 0.35)

                    ColumnLayout {
                        id: bannerCol
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 6

                        readonly property var ap: queueBanner.qs.activeProgress || win.appVm.renderProgress || {}
                        readonly property var aj: queueBanner.qs.activeJob || {}

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            PurrMoIcon { name: "Pets"; color: win.appTheme.primary; size: 18 }

                            Text {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 14
                                color: win.appTheme.inkOnPrimaryContainer
                                text: {
                                    var pct = bannerCol.ap.pct !== undefined ? bannerCol.ap.pct : 0
                                    var eta = (bannerCol.ap.etaShort && bannerCol.ap.etaShort.length > 0)
                                                  ? (" \u00B7 " + bannerCol.ap.etaShort) : ""
                                    var name = bannerCol.aj.displayName ? bannerCol.aj.displayName : "Weaving queue"
                                    return name + " \u00B7 " + pct + "%" + eta
                                }
                            }

                            Rectangle {
                                radius: height / 2
                                color: win.appTheme.withAlpha(win.appTheme.primary, 0.16)
                                implicitWidth: qManageTxt.implicitWidth + 18
                                implicitHeight: qManageTxt.implicitHeight + 8
                                Text {
                                    id: qManageTxt; anchors.centerIn: parent
                                    font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 11; color: win.appTheme.primary
                                    text: {
                                        var pending = queueBanner.qs.pendingCount || 0
                                        var bTotal = queueBanner.qs.batchTotalCount || 1
                                        var bIdx = queueBanner.qs.currentBatchIndex || 1
                                        var pct = bannerCol.ap.pct !== undefined ? bannerCol.ap.pct : 0
                                        if (pending > 0) {
                                            var lbl = bTotal > 1 ? (bIdx + "/" + bTotal) : (pct + "%")
                                            return lbl + " \u00B7 +" + pending + " queued"
                                        }
                                        return "Manage Queue"
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            height: 4; radius: 2
                            color: win.appTheme.surfaceContainerHigh
                            Rectangle {
                                width: parent.width * Math.max(0.0, Math.min(1.0, bannerCol.ap.fraction || 0.0))
                                height: parent.height; radius: 2; color: win.appTheme.primary
                            }
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: win.appVm.showQueueSheet = true
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    StudioScreen {
                        id: studioScreen
                        anchors.fill: parent
                        visible: win.appVm.activeTab === 0
                        theme: win.appTheme
                        vm: win.appVm
                        queuedWaitingCount: (win.appVm.queueSnapshot && win.appVm.queueSnapshot.pendingCount) ? win.appVm.queueSnapshot.pendingCount : 0
                        onPickVideoRequested: win.appVm.pickVideo(win)
                        onOpenGalleryRequested: win.appVm.activeTab = 1
                        onShareClipRequested: (title, path) => {
                            shareDialog.clipTitle = title
                            shareDialog.clipPath = path
                            shareDialog.open()
                        }
                    }

                    GalleryScreen {
                        id: galleryScreen
                        anchors.fill: parent
                        visible: win.appVm.activeTab === 1
                        theme: win.appTheme
                        vm: win.appVm
                        onGoToStudioRequested: win.appVm.activeTab = 0
                        onShareClipRequested: (title, path) => {
                            shareDialog.clipTitle = title
                            shareDialog.clipPath = path
                            shareDialog.open()
                        }
                    }
                }
            }
        }

        // Bottom NavigationBar when narrow (width < 600)
        Rectangle {
            visible: !win.useNavigationRail
            Layout.fillWidth: true
            Layout.preferredHeight: 68
            color: win.appTheme.surfaceContainerLow

            RowLayout {
                anchors.fill: parent
                spacing: 0

                Item {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    Column {
                        anchors.centerIn: parent; spacing: 3
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 56; height: 30; radius: 15
                            color: win.appVm.activeTab === 0 ? win.appTheme.secondaryContainer : "transparent"
                            PurrMoIcon {
                                anchors.centerIn: parent
                                name: win.appVm.activeTab === 0 ? "AutoAwesome" : "AutoAwesomeOutlined"
                                color: win.appVm.activeTab === 0 ? win.appTheme.inkOnSecondaryContainer : win.appTheme.inkOnSurfaceVariant
                                size: 21
                            }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "Studio"
                            font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 12
                            color: win.appVm.activeTab === 0 ? win.appTheme.inkOnSurface : win.appTheme.inkOnSurfaceVariant
                        }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.appVm.activeTab = 0 }
                }

                Item {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    Column {
                        anchors.centerIn: parent; spacing: 3
                        Item {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 56; height: 30
                            Rectangle {
                                anchors.fill: parent; radius: 15
                                color: win.appVm.activeTab === 1 ? win.appTheme.secondaryContainer : "transparent"
                                PurrMoIcon {
                                    anchors.centerIn: parent
                                    name: win.appVm.activeTab === 1 ? "VideoLibrary" : "VideoLibraryOutlined"
                                    color: win.appVm.activeTab === 1 ? win.appTheme.inkOnSecondaryContainer : win.appTheme.inkOnSurfaceVariant
                                    size: 21
                                }
                            }
                            Rectangle {
                                visible: win.appVm.savedClipsCount > 0
                                anchors.top: parent.top; anchors.right: parent.right; anchors.rightMargin: 6
                                height: 15; radius: 7.5
                                width: Math.max(15, navBadgeTxt.implicitWidth + 6)
                                color: win.appTheme.error
                                Text {
                                    id: navBadgeTxt; anchors.centerIn: parent
                                    text: win.appVm.savedClipsCount
                                    font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 10; color: win.appTheme.inkOnError
                                }
                            }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "My Clips"
                            font.family: win.appTheme.fontBody; font.weight: Font.Bold; font.pixelSize: 12
                            color: win.appVm.activeTab === 1 ? win.appTheme.inkOnSurface : win.appTheme.inkOnSurfaceVariant
                        }
                    }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: win.appVm.activeTab = 1 }
                }
            }
        }
    }

    // Floating Snackbar Pill
    Rectangle {
        id: snackbarPill
        visible: win.appVm.snackbarMessage.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: win.useNavigationRail ? 24 : 84
        z: 200
        radius: 18
        color: win.appTheme.inkOnSurface
        width: Math.min(parent.width - 40, snackTxt.implicitWidth + 32)
        height: snackTxt.implicitHeight + 22

        Text {
            id: snackTxt
            anchors.centerIn: parent
            width: parent.width - 32
            text: win.appVm.snackbarMessage
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            font.family: win.appTheme.fontBody
            font.weight: Font.Bold
            font.pixelSize: 13
            color: win.appTheme.surface
        }

        Timer {
            id: snackTimer
            interval: 3400
            running: snackbarPill.visible
            onTriggered: win.appVm.consumeSnackbar()
        }
        onVisibleChanged: {
            if (visible) snackTimer.restart()
        }

        MouseArea {
            anchors.fill: parent
            onClicked: win.appVm.consumeSnackbar()
        }
    }
}
