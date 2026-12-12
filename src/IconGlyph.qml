import QtQuick

// Crisp vector icons drawn in the active Omarchy theme color (never system emoji fonts).
Item {
    id: root
    implicitWidth: size
    implicitHeight: size

    property string name: "play"
    property color color: theme.foreground
    property int size: 16

    onNameChanged: canvas.requestPaint()
    onColorChanged: canvas.requestPaint()
    onSizeChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        renderTarget: Canvas.FramebufferObject
        renderStrategy: Canvas.Cooperative

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            ctx.clearRect(0, 0, width, height)
            const w = width
            const h = height
            const c = root.color.toString()
            ctx.fillStyle = c
            ctx.strokeStyle = c
            ctx.lineCap = "round"
            ctx.lineJoin = "round"

            const n = root.name
            if (n === "play") {
                // Balanced play triangle: geometric centroid sits slightly right of base,
                // so x=0.25..0.77 lands dead-center optically inside a centered square box.
                ctx.beginPath()
                ctx.moveTo(w * 0.25, h * 0.16)
                ctx.lineTo(w * 0.77, h * 0.50)
                ctx.lineTo(w * 0.25, h * 0.84)
                ctx.closePath()
                ctx.fill()
            } else if (n === "pause") {
                const bw = Math.max(2, Math.round(w * 0.18))
                const leftX = Math.round(w * 0.24)
                const rightX = Math.round(w - leftX - bw)
                ctx.fillRect(leftX, Math.round(h * 0.18), bw, Math.round(h * 0.64))
                ctx.fillRect(rightX, Math.round(h * 0.18), bw, Math.round(h * 0.64))
            } else if (n === "prev") {
                const bw = Math.max(2, w * 0.14)
                ctx.fillRect(w * 0.18, h * 0.22, bw, h * 0.56)
                ctx.beginPath()
                ctx.moveTo(w * 0.80, h * 0.22)
                ctx.lineTo(w * 0.36, h * 0.50)
                ctx.lineTo(w * 0.80, h * 0.78)
                ctx.closePath()
                ctx.fill()
            } else if (n === "next") {
                const bw = Math.max(2, w * 0.14)
                ctx.beginPath()
                ctx.moveTo(w * 0.20, h * 0.22)
                ctx.lineTo(w * 0.64, h * 0.50)
                ctx.lineTo(w * 0.20, h * 0.78)
                ctx.closePath()
                ctx.fill()
                ctx.fillRect(w * 0.82 - bw, h * 0.22, bw, h * 0.56)
            } else if (n === "shuffle") {
                ctx.lineWidth = Math.max(1.5, w * 0.11)
                ctx.beginPath()
                ctx.moveTo(w * 0.16, h * 0.30)
                ctx.lineTo(w * 0.36, h * 0.30)
                ctx.lineTo(w * 0.64, h * 0.70)
                ctx.lineTo(w * 0.82, h * 0.70)
                ctx.moveTo(w * 0.16, h * 0.70)
                ctx.lineTo(w * 0.36, h * 0.70)
                ctx.lineTo(w * 0.64, h * 0.30)
                ctx.lineTo(w * 0.82, h * 0.30)
                ctx.stroke()
                // Arrowheads
                ctx.beginPath()
                ctx.moveTo(w * 0.72, h * 0.19)
                ctx.lineTo(w * 0.86, h * 0.30)
                ctx.lineTo(w * 0.72, h * 0.41)
                ctx.moveTo(w * 0.72, h * 0.59)
                ctx.lineTo(w * 0.86, h * 0.70)
                ctx.lineTo(w * 0.72, h * 0.81)
                ctx.stroke()
            } else if (n === "repeat" || n === "repeat-one") {
                ctx.lineWidth = Math.max(1.5, w * 0.11)
                ctx.beginPath()
                ctx.moveTo(w * 0.22, h * 0.44)
                ctx.lineTo(w * 0.22, h * 0.28)
                ctx.lineTo(w * 0.76, h * 0.28)
                ctx.moveTo(w * 0.66, h * 0.18)
                ctx.lineTo(w * 0.78, h * 0.28)
                ctx.lineTo(w * 0.66, h * 0.38)
                ctx.moveTo(w * 0.78, h * 0.56)
                ctx.lineTo(w * 0.78, h * 0.72)
                ctx.lineTo(w * 0.24, h * 0.72)
                ctx.moveTo(w * 0.34, h * 0.62)
                ctx.lineTo(w * 0.22, h * 0.72)
                ctx.lineTo(w * 0.34, h * 0.82)
                ctx.stroke()
                if (n === "repeat-one") {
                    ctx.fillRect(w * 0.47, h * 0.40, Math.max(1.6, w * 0.09), h * 0.22)
                }
            } else if (n === "volume" || n === "mute") {
                // Speaker cone
                ctx.beginPath()
                ctx.moveTo(w * 0.16, h * 0.38)
                ctx.lineTo(w * 0.34, h * 0.38)
                ctx.lineTo(w * 0.54, h * 0.20)
                ctx.lineTo(w * 0.54, h * 0.80)
                ctx.lineTo(w * 0.34, h * 0.62)
                ctx.lineTo(w * 0.16, h * 0.62)
                ctx.closePath()
                ctx.fill()
                ctx.lineWidth = Math.max(1.5, w * 0.10)
                if (n === "volume") {
                    ctx.beginPath()
                    ctx.arc(w * 0.56, h * 0.50, w * 0.16, -0.75, 0.75)
                    ctx.stroke()
                    ctx.beginPath()
                    ctx.arc(w * 0.56, h * 0.50, w * 0.28, -0.82, 0.82)
                    ctx.stroke()
                } else {
                    ctx.beginPath()
                    ctx.moveTo(w * 0.66, h * 0.36)
                    ctx.lineTo(w * 0.86, h * 0.64)
                    ctx.moveTo(w * 0.86, h * 0.36)
                    ctx.lineTo(w * 0.66, h * 0.64)
                    ctx.stroke()
                }
            } else if (n === "playing-bars") {
                const bw = Math.max(2, w * 0.20)
                ctx.fillRect(w * 0.12, h * 0.46, bw, h * 0.42)
                ctx.fillRect(w * 0.40, h * 0.16, bw, h * 0.72)
                ctx.fillRect(w * 0.68, h * 0.32, bw, h * 0.56)
            } else if (n === "paused-bars") {
                const bw = Math.max(2, w * 0.20)
                ctx.fillRect(w * 0.12, h * 0.62, bw, h * 0.24)
                ctx.fillRect(w * 0.40, h * 0.50, bw, h * 0.36)
                ctx.fillRect(w * 0.68, h * 0.58, bw, h * 0.28)
            } else if (n === "mini") {
                ctx.lineWidth = Math.max(1.5, w * 0.10)
                ctx.strokeRect(w * 0.16, h * 0.18, w * 0.68, h * 0.64)
                ctx.fillRect(w * 0.24, h * 0.56, w * 0.52, h * 0.18)
            } else if (n === "expand") {
                ctx.lineWidth = Math.max(1.5, w * 0.10)
                ctx.strokeRect(w * 0.16, h * 0.18, w * 0.68, h * 0.64)
                ctx.fillRect(w * 0.24, h * 0.26, w * 0.22, h * 0.48)
            } else if (n === "music") {
                ctx.lineWidth = Math.max(2.0, w * 0.08)
                ctx.beginPath()
                ctx.moveTo(w * 0.38, h * 0.70)
                ctx.lineTo(w * 0.38, h * 0.26)
                ctx.lineTo(w * 0.74, h * 0.18)
                ctx.lineTo(w * 0.74, h * 0.62)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(w * 0.30, h * 0.72, w * 0.11, 0, Math.PI * 2)
                ctx.arc(w * 0.66, h * 0.64, w * 0.11, 0, Math.PI * 2)
                ctx.fill()
            } else if (n === "plus") {
                ctx.lineWidth = Math.max(1.5, w * 0.11)
                ctx.beginPath()
                ctx.moveTo(w * 0.50, h * 0.22)
                ctx.lineTo(w * 0.50, h * 0.78)
                ctx.moveTo(w * 0.22, h * 0.50)
                ctx.lineTo(w * 0.78, h * 0.50)
                ctx.stroke()
            } else if (n === "settings") {
                ctx.lineWidth = Math.max(1.4, w * 0.10)
                ctx.beginPath()
                ctx.moveTo(w * 0.18, h * 0.32)
                ctx.lineTo(w * 0.82, h * 0.32)
                ctx.moveTo(w * 0.18, h * 0.68)
                ctx.lineTo(w * 0.82, h * 0.68)
                ctx.stroke()
                ctx.beginPath()
                ctx.arc(w * 0.36, h * 0.32, w * 0.11, 0, Math.PI * 2)
                ctx.arc(w * 0.64, h * 0.68, w * 0.11, 0, Math.PI * 2)
                ctx.fill()
            } else if (n === "close") {
                ctx.lineWidth = Math.max(1.5, w * 0.11)
                ctx.beginPath()
                ctx.moveTo(w * 0.26, h * 0.26)
                ctx.lineTo(w * 0.74, h * 0.74)
                ctx.moveTo(w * 0.74, h * 0.26)
                ctx.lineTo(w * 0.26, h * 0.74)
                ctx.stroke()
            }
        }
    }
}
