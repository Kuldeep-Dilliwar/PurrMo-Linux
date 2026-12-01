import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtMultimedia

Item {
    id: root
    required property var theme
    required property var vm

    property url videoSource: ""
    property string badgeLabel: ""
    property string resolutionLabel: ""
    property double trimStartMs: 0
    property double trimEndMs: -1
    property real playbackSpeed: 1.0
    property bool muteAudio: false
    property bool suspendHardwareDecoder: false
    property string posterSource: ""
    property string suspendedBadgeText: ""
    property bool canResumeFromSuspended: false
    signal requestResumeFromSuspended()

    readonly property bool isPlaying: mediaPlayer.playbackState === MediaPlayer.PlayingState
    readonly property bool isPrepared: mediaPlayer.mediaStatus === MediaPlayer.LoadedMedia ||
                                       mediaPlayer.mediaStatus === MediaPlayer.BufferedMedia ||
                                       mediaPlayer.mediaStatus === MediaPlayer.BufferingMedia ||
                                       mediaPlayer.mediaStatus === MediaPlayer.EndOfMedia
    readonly property double effectiveStartMs: Math.max(0, trimStartMs)
    readonly property double totalDurationMs: mediaPlayer.duration > 0 ? mediaPlayer.duration : 0
    readonly property double displayedTotalMs: {
        if (trimEndMs > trimStartMs && trimEndMs > 0) {
            return Math.max(0, trimEndMs - effectiveStartMs)
        }
        return Math.max(0, totalDurationMs - effectiveStartMs)
    }
    property double currentPosMs: 0
    property bool hasFirstFrame: false

    implicitHeight: 300
    height: Math.max(240, Math.min(380, width * 0.75))

    function togglePlayPause() {
        if (suspendHardwareDecoder) {
            if (canResumeFromSuspended) {
                requestResumeFromSuspended()
            }
            return
        }
        if (mediaPlayer.playbackState === MediaPlayer.PlayingState) {
            mediaPlayer.pause()
        } else {
            if (mediaPlayer.position < effectiveStartMs ||
                (trimEndMs > 0 && mediaPlayer.position >= trimEndMs - 40)) {
                mediaPlayer.position = effectiveStartMs
            }
            mediaPlayer.play()
        }
    }

    function syncPlayerSource() {
        hasFirstFrame = false
        if (suspendHardwareDecoder) {
            mediaPlayer.stop()
            mediaPlayer.source = ""
            currentPosMs = 0
        } else if (videoSource && videoSource.toString().length > 0) {
            if (mediaPlayer.source !== videoSource) {
                mediaPlayer.source = videoSource
            }
            mediaPlayer.playbackRate = playbackSpeed
            mediaPlayer.play()
        } else {
            mediaPlayer.stop()
            mediaPlayer.source = ""
        }
    }

    onVideoSourceChanged: syncPlayerSource()
    onSuspendHardwareDecoderChanged: syncPlayerSource()
    onPlaybackSpeedChanged: mediaPlayer.playbackRate = playbackSpeed
    onTrimStartMsChanged: {
        if (!suspendHardwareDecoder && isPrepared) {
            if (mediaPlayer.position < effectiveStartMs) {
                mediaPlayer.position = effectiveStartMs
                currentPosMs = 0
            }
        }
    }
    onTrimEndMsChanged: {
        if (!suspendHardwareDecoder && isPrepared && trimEndMs > 0) {
            if (mediaPlayer.position >= trimEndMs) {
                mediaPlayer.position = effectiveStartMs
                currentPosMs = 0
            }
        }
    }

    Component.onCompleted: syncPlayerSource()
    Component.onDestruction: {
        mediaPlayer.stop()
        mediaPlayer.source = ""
    }

    MediaPlayer {
        id: mediaPlayer
        audioOutput: AudioOutput {
            id: audioOut
            muted: root.muteAudio
            volume: root.muteAudio ? 0.0 : 1.0
        }
        videoOutput: videoOutput
        playbackRate: root.playbackSpeed
        loops: (root.trimStartMs <= 0 && (root.trimEndMs <= 0 || root.trimEndMs >= mediaPlayer.duration - 60))
                   ? MediaPlayer.Infinite
                   : 1

        onMediaStatusChanged: {
            if (mediaStatus === MediaPlayer.LoadedMedia) {
                if (root.effectiveStartMs > 0) {
                    position = root.effectiveStartMs
                }
                if (!root.suspendHardwareDecoder) {
                    play()
                }
            } else if (mediaStatus === MediaPlayer.EndOfMedia && !root.suspendHardwareDecoder) {
                position = root.effectiveStartMs
                play()
            }
        }
    }

    Timer {
        interval: 80
        repeat: true
        running: !root.suspendHardwareDecoder && root.isPlaying
        onTriggered: {
            var pos = mediaPlayer.position
            if (root.trimEndMs > 0 && pos >= root.trimEndMs - 40) {
                mediaPlayer.position = root.effectiveStartMs
                root.currentPosMs = 0
            } else {
                root.currentPosMs = Math.max(0, pos - root.effectiveStartMs)
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: 26
        color: "#1F1218"
        clip: true

        VideoOutput {
            id: videoOutput
            anchors.fill: parent
            anchors.margins: 2
            fillMode: VideoOutput.PreserveAspectFit
            visible: !root.suspendHardwareDecoder
        }

        Connections {
            target: videoOutput.videoSink
            function onVideoFrameChanged(frame) {
                if (!root.suspendHardwareDecoder && !root.hasFirstFrame && mediaPlayer.position >= 0) {
                    root.hasFirstFrame = true
                }
            }
        }

        // Poster frame shown during warm-up / offscreen software backend OR when decoder is suspended
        Image {
            anchors.fill: parent
            anchors.margins: 2
            source: (root.suspendHardwareDecoder || !root.hasFirstFrame) ? root.posterSource : ""
            fillMode: Image.PreserveAspectFit
            visible: (root.suspendHardwareDecoder || !root.hasFirstFrame) && root.posterSource.length > 0
            asynchronous: false
        }
        Rectangle {
            anchors.fill: parent
            color: "#661F1218"
            visible: root.suspendHardwareDecoder
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.togglePlayPause()
        }

        // Top metadata badges
        RowLayout {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 12
            spacing: 8

            Rectangle {
                radius: height / 2
                color: theme.withAlpha(theme.primary, 0.90)
                implicitWidth: badgeText.implicitWidth + 24
                implicitHeight: badgeText.implicitHeight + 12

                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: root.badgeLabel
                    font.family: theme.fontBody
                    font.weight: Font.Bold
                    font.pixelSize: 12
                    color: theme.inkOnPrimary
                }
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                radius: height / 2
                color: "#AA26141D"
                implicitWidth: resText.implicitWidth + 20
                implicitHeight: resText.implicitHeight + 10

                Text {
                    id: resText
                    anchors.centerIn: parent
                    text: root.resolutionLabel
                    font.family: theme.fontBody
                    font.weight: Font.Bold
                    font.pixelSize: 11
                    color: "#FFEEF4"
                }
            }
        }

        // Center suspended hardware-priority overlay OR paused play button
        Column {
            anchors.centerIn: parent
            spacing: 10
            visible: root.suspendHardwareDecoder

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 62
                height: 62
                radius: 31
                color: theme.withAlpha(theme.primary, 0.92)
                visible: root.canResumeFromSuspended

                PurrMoIcon {
                    anchors.centerIn: parent
                    name: "PlayArrow"
                    color: theme.inkOnPrimary
                    size: 34
                }
            }

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: root.suspendedBadgeText.length > 0
                radius: height / 2
                color: "#CC26141D"
                implicitWidth: suspRow.implicitWidth + 24
                implicitHeight: suspRow.implicitHeight + 12

                Row {
                    id: suspRow
                    anchors.centerIn: parent
                    spacing: 6
                    PurrMoIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "Bolt"
                        color: theme.primaryContainer
                        size: 14
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.suspendedBadgeText
                        font.family: theme.fontBody
                        font.weight: Font.Bold
                        font.pixelSize: 11
                        color: "#FFEEF4"
                    }
                }
            }
        }

        Rectangle {
            anchors.centerIn: parent
            width: 62
            height: 62
            radius: 31
            color: theme.withAlpha(theme.primary, 0.92)
            visible: !root.suspendHardwareDecoder && root.isPrepared && !root.isPlaying
            opacity: visible ? 1.0 : 0.0
            Behavior on opacity { NumberAnimation { duration: 150 } }

            PurrMoIcon {
                anchors.centerIn: parent
                name: "PlayArrow"
                color: theme.inkOnPrimary
                size: 34
            }
        }

        // Bottom live timecode + play/pause pill
        RowLayout {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 12

            Rectangle {
                radius: height / 2
                color: "#AA26141D"
                implicitWidth: timeText.implicitWidth + 20
                implicitHeight: timeText.implicitHeight + 10

                Text {
                    id: timeText
                    anchors.centerIn: parent
                    text: vm.formatDuration(root.currentPosMs) + " / " +
                          (root.displayedTotalMs > 0 ? vm.formatDuration(root.displayedTotalMs) : "--")
                    font.family: theme.fontBody
                    font.weight: Font.Bold
                    font.pixelSize: 11
                    color: "#FFEEF4"
                }
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                width: 48
                height: 48
                radius: 24
                color: "#CC26141D"

                PurrMoIcon {
                    anchors.centerIn: parent
                    name: root.isPlaying ? "Pause" : "PlayArrow"
                    color: "#FFEEF4"
                    size: 22
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.togglePlayPause()
                }
            }
        }

        Rectangle {
            anchors.fill: parent
            radius: 26
            color: "transparent"
            border.width: 1
            border.color: theme.withAlpha(theme.outlineVariant, 0.35)
        }
    }
}
