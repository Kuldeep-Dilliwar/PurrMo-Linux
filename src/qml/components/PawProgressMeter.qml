import QtQuick

Canvas {
    id: root
    required property var theme
    property real progress: 0.0
    property real smoothProgress: 0.0

    implicitHeight: 26
    height: 26

    Behavior on smoothProgress {
        NumberAnimation { duration: 120; easing.type: Easing.OutCubic }
    }

    onProgressChanged: smoothProgress = Math.max(0.0, Math.min(1.0, progress))
    onSmoothProgressChanged: requestPaint()
    onWidthChanged: requestPaint()
    Connections {
        target: root.theme
        function onDarkChanged() { root.requestPaint() }
    }

    onPaint: {
        var ctx = getContext("2d")
        var w = width
        var h = height
        if (w <= 0 || h <= 0) return
        ctx.clearRect(0, 0, w, h)

        var trackH = 12
        var cy = h / 2.0
        var r = trackH / 2.0
        var padR = 11
        var usableW = Math.max(1.0, w - padR * 2.0)
        var fillX = padR + usableW * smoothProgress

        // Track background
        ctx.fillStyle = theme.surfaceContainerHigh
        ctx.beginPath()
        ctx.roundedRect(0, cy - trackH / 2.0, w, trackH, r, r)
        ctx.fill()

        // Gradient progress fill
        var grad = ctx.createLinearGradient(0, 0, w, 0)
        grad.addColorStop(0.0, theme.primary)
        grad.addColorStop(1.0, theme.tertiary)
        ctx.fillStyle = grad
        ctx.beginPath()
        ctx.roundedRect(0, cy - trackH / 2.0, Math.max(trackH, fillX), trackH, r, r)
        ctx.fill()

        // Cute cat paw badge riding at progress head
        ctx.fillStyle = theme.primary
        ctx.beginPath()
        ctx.arc(fillX, cy, padR, 0, Math.PI * 2)
        ctx.fill()

        // Main center pad + 3 tiny toe beans
        ctx.fillStyle = theme.inkOnPrimary
        ctx.beginPath()
        ctx.arc(fillX, cy + padR * 0.14, padR * 0.34, 0, Math.PI * 2)
        ctx.fill()

        ctx.beginPath()
        ctx.arc(fillX - padR * 0.34, cy - padR * 0.22, padR * 0.15, 0, Math.PI * 2)
        ctx.fill()

        ctx.beginPath()
        ctx.arc(fillX, cy - padR * 0.34, padR * 0.16, 0, Math.PI * 2)
        ctx.fill()

        ctx.beginPath()
        ctx.arc(fillX + padR * 0.34, cy - padR * 0.22, padR * 0.15, 0, Math.PI * 2)
        ctx.fill()
    }
}
