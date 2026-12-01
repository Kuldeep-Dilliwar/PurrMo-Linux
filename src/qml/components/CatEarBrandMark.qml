import QtQuick

Canvas {
    id: root
    required property var theme
    property real size: 34

    width: size
    height: size
    implicitWidth: size
    implicitHeight: size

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

        // Left & right cat ears
        ctx.fillStyle = theme.primary
        ctx.beginPath()
        ctx.moveTo(w * 0.14, h * 0.50)
        ctx.lineTo(w * 0.18, h * 0.10)
        ctx.lineTo(w * 0.44, h * 0.32)
        ctx.closePath()
        ctx.fill()

        ctx.beginPath()
        ctx.moveTo(w * 0.86, h * 0.50)
        ctx.lineTo(w * 0.82, h * 0.10)
        ctx.lineTo(w * 0.56, h * 0.32)
        ctx.closePath()
        ctx.fill()

        // Inner ear blush triangles
        ctx.fillStyle = theme.primaryContainer
        ctx.beginPath()
        ctx.moveTo(w * 0.21, h * 0.42)
        ctx.lineTo(w * 0.23, h * 0.20)
        ctx.lineTo(w * 0.37, h * 0.33)
        ctx.closePath()
        ctx.fill()

        ctx.beginPath()
        ctx.moveTo(w * 0.79, h * 0.42)
        ctx.lineTo(w * 0.77, h * 0.20)
        ctx.lineTo(w * 0.63, h * 0.33)
        ctx.closePath()
        ctx.fill()

        // Round kitty face
        ctx.fillStyle = theme.primary
        ctx.beginPath()
        ctx.ellipse(w * 0.10, h * 0.28, w * 0.80, h * 0.64)
        ctx.fill()

        // Tiny eyes & nose sparkle
        ctx.fillStyle = theme.inkOnPrimary
        ctx.beginPath()
        ctx.arc(w * 0.36, h * 0.57, w * 0.055, 0, Math.PI * 2)
        ctx.arc(w * 0.64, h * 0.57, w * 0.055, 0, Math.PI * 2)
        ctx.fill()

        ctx.fillStyle = theme.primaryContainer
        ctx.beginPath()
        ctx.arc(w * 0.50, h * 0.65, w * 0.04, 0, Math.PI * 2)
        ctx.fill()
    }
}
