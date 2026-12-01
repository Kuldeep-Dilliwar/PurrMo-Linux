import QtQuick

Canvas {
    id: root
    required property var theme

    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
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
        ctx.fillStyle = theme.background
        ctx.fillRect(0, 0, w, h)

        var maxDim = Math.max(w, h)
        var r1 = maxDim * 0.58
        var cx1 = w * 0.15
        var cy1 = h * 0.08
        var g1 = ctx.createRadialGradient(cx1, cy1, 0, cx1, cy1, r1)
        g1.addColorStop(0.0, Qt.rgba(theme.primaryContainer.r, theme.primaryContainer.g, theme.primaryContainer.b, 0.45))
        g1.addColorStop(1.0, "transparent")
        ctx.fillStyle = g1
        ctx.beginPath()
        ctx.arc(cx1, cy1, r1, 0, Math.PI * 2)
        ctx.fill()

        var r2 = maxDim * 0.48
        var cx2 = w * 0.88
        var cy2 = h * 0.30
        var g2 = ctx.createRadialGradient(cx2, cy2, 0, cx2, cy2, r2)
        g2.addColorStop(0.0, Qt.rgba(theme.tertiaryContainer.r, theme.tertiaryContainer.g, theme.tertiaryContainer.b, 0.32))
        g2.addColorStop(1.0, "transparent")
        ctx.fillStyle = g2
        ctx.beginPath()
        ctx.arc(cx2, cy2, r2, 0, Math.PI * 2)
        ctx.fill()
    }
}
