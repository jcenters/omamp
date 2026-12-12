import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Real-time audio visualizer driven by the Rust backend's 32-band FFT spectrum.
Item {
    id: root
    implicitHeight: 112

    property var spectrum: backend.spectrum
    property double levelLeft: backend.levelLeft
    property double levelRight: backend.levelRight
    property int styleIndex: 0 // 0: Bars, 1: Mirror, 2: Scope
    signal styleClicked()

    onSpectrumChanged: canvas.requestPaint()
    onStyleIndexChanged: canvas.requestPaint()

    Connections {
        target: theme
        function onChanged() { canvas.requestPaint() }
    }

    Rectangle {
        anchors.fill: parent
        radius: Math.min(4, theme.radius)
        color: theme.colors.darker_background || theme.background
        border.color: theme.colors.selection
        border.width: 1

        Canvas {
            id: canvas
            anchors.fill: parent
            anchors.margins: 8
            onPaint: {
                var ctx = getContext("2d")
                ctx.clearRect(0, 0, width, height)
                var bands = root.spectrum || []
                var n = bands.length
                if (n === 0 || width <= 0 || height <= 0)
                    return

                var accent = theme.accent.toString()
                var muted = (theme.colors.muted || theme.foreground).toString()
                var gap = 2
                var barW = Math.max(2, (width - gap * (n - 1)) / n)

                if (root.styleIndex === 0) {
                    // Classic Omarchy crisp bars
                    for (let i = 0; i < n; ++i) {
                        const v = Math.max(0.04, Math.min(1.0, Number(bands[i]) || 0))
                        const h = Math.max(2, v * (height - 4))
                        const x = i * (barW + gap)
                        const y = height - h
                        ctx.fillStyle = v > 0.08 ? accent : muted
                        ctx.fillRect(x, y, barW, h)
                    }
                } else if (root.styleIndex === 1) {
                    // Symmetric vertical mirror bars
                    const mid = height / 2
                    for (let j = 0; j < n; ++j) {
                        const vm = Math.max(0.04, Math.min(1.0, Number(bands[j]) || 0))
                        const hm = Math.max(2, vm * (mid - 2))
                        const xm = j * (barW + gap)
                        ctx.fillStyle = vm > 0.08 ? accent : muted
                        ctx.fillRect(xm, mid - hm, barW, hm * 2)
                    }
                } else {
                    // Frequency polyline scope
                    ctx.beginPath()
                    ctx.strokeStyle = accent
                    ctx.lineWidth = 2
                    for (let k = 0; k < n; ++k) {
                        const vs = Math.max(0.0, Math.min(1.0, Number(bands[k]) || 0))
                        const xs = (k / Math.max(1, n - 1)) * width
                        const ys = height - 4 - vs * (height - 8)
                        if (k === 0) ctx.moveTo(xs, ys)
                        else ctx.lineTo(xs, ys)
                    }
                    ctx.stroke()
                }
            }
        }

        // Click to cycle visualizer style.
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.styleClicked()
        }

        Label {
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 6
            text: root.styleIndex === 0 ? qsTr("Bars")
                : root.styleIndex === 1 ? qsTr("Mirror")
                : qsTr("Scope")
            font.pixelSize: 10
            color: theme.colors.muted || theme.foreground
        }
    }
}
