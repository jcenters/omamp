import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Full-window ambient LED dot-matrix marquee + full-screen FFT visualizer.
// Activates automatically when the pointer leaves the window (or toggled with Shift+V).
Rectangle {
    id: root
    objectName: "ambientVisualizer"
    anchors.fill: parent
    color: theme.colors.darker_background || theme.background

    property bool active: false
    property int styleIndex: 0 // 0: LED Bars, 1: Mirror, 2: Scope
    property var peaks: []

    signal dismissRequested()

    visible: opacity > 0.01
    opacity: active ? 1.0 : 0.0
    Behavior on opacity {
        NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
    }

    Connections {
        target: backend
        function onTelemetryChanged() {
            if (root.visible)
                visCanvas.requestPaint()
        }
    }

    Connections {
        target: theme
        function onChanged() {
            if (root.visible)
                visCanvas.requestPaint()
        }
    }

    onStyleIndexChanged: visCanvas.requestPaint()
    onVisibleChanged: if (visible) visCanvas.requestPaint()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Big block LED dot-matrix scrolling track marquee across the top
        DotMatrixMarquee {
            Layout.fillWidth: true
            Layout.preferredHeight: 112
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            Layout.topMargin: 10
            active: root.active
            text: {
                if (!backend.hasTrack)
                    return "OMAMP  •  READY"
                let s = backend.trackTitle
                if (backend.trackArtist)
                    s += "  •  " + backend.trackArtist
                if (backend.trackAlbum)
                    s += "  •  " + backend.trackAlbum
                return s
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: theme.colors.selection
            opacity: 0.6
        }

        // Full-screen LED-segmented FFT visualizer canvas
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Canvas {
                id: visCanvas
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                anchors.topMargin: 18
                anchors.bottomMargin: 24

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (width <= 0 || height <= 0)
                        return

                    const bands = backend.spectrum || []
                    const n = bands.length
                    if (n === 0)
                        return

                    if (root.peaks.length !== n) {
                        const arr = []
                        for (let p = 0; p < n; ++p) arr.push(0.0)
                        root.peaks = arr
                    }

                    const accent = theme.accent.toString()
                    const fg = theme.foreground.toString()
                    const sel = theme.colors.selection.toString()
                    const gap = Math.max(4, Math.round(width / (n * 5)))
                    const barW = Math.max(6, (width - gap * (n - 1)) / n)

                    if (root.styleIndex === 0) {
                        // LED brick-segmented spectrum bars with floating peak caps
                        const segH = 8
                        const segGap = 3
                        const step = segH + segGap
                        const totalSegs = Math.max(6, Math.floor(height / step))

                        for (let i = 0; i < n; ++i) {
                            const v = Math.max(0.03, Math.min(1.0, Number(bands[i]) || 0))
                            root.peaks[i] = Math.max(v, root.peaks[i] * 0.94)
                            const litSegs = Math.max(1, Math.round(v * totalSegs))
                            const peakSeg = Math.min(totalSegs - 1, Math.round(root.peaks[i] * totalSegs))
                            const x = i * (barW + gap)

                            // Faint unlit LED slots
                            ctx.globalAlpha = theme.light ? 0.12 : 0.20
                            ctx.fillStyle = sel
                            for (let s = 0; s < totalSegs; ++s) {
                                const sy = height - (s + 1) * step
                                ctx.fillRect(x, sy, barW, segH)
                            }

                            // Lit LED bricks
                            for (let s2 = 0; s2 < litSegs; ++s2) {
                                const sy2 = height - (s2 + 1) * step
                                const frac = s2 / totalSegs
                                ctx.globalAlpha = 0.65 + 0.35 * frac
                                ctx.fillStyle = accent
                                ctx.fillRect(x, sy2, barW, segH)
                            }

                            // Floating peak-hold LED brick
                            if (v > 0.04) {
                                ctx.globalAlpha = 0.95
                                ctx.fillStyle = fg
                                const py = height - (peakSeg + 1) * step
                                ctx.fillRect(x, py, barW, Math.max(3, segH * 0.6))
                            }
                        }
                        ctx.globalAlpha = 1.0
                    } else if (root.styleIndex === 1) {
                        // Symmetric mirrored LED bars
                        const mid = height / 2
                        for (let j = 0; j < n; ++j) {
                            const vm = Math.max(0.03, Math.min(1.0, Number(bands[j]) || 0))
                            const hm = Math.max(4, vm * (mid - 8))
                            const xm = j * (barW + gap)
                            ctx.fillStyle = vm > 0.05 ? accent : sel
                            ctx.globalAlpha = vm > 0.05 ? 0.92 : 0.35
                            ctx.fillRect(xm, mid - hm, barW, hm * 2)
                        }
                        ctx.globalAlpha = 1.0
                    } else {
                        // Crisp glowing scope curve
                        ctx.beginPath()
                        ctx.strokeStyle = accent
                        ctx.lineWidth = 3
                        for (let k = 0; k < n; ++k) {
                            const vs = Math.max(0.0, Math.min(1.0, Number(bands[k]) || 0))
                            const xs = (k / Math.max(1, n - 1)) * width
                            const ys = height - 12 - vs * (height - 24)
                            if (k === 0) ctx.moveTo(xs, ys)
                            else ctx.lineTo(xs, ys)
                        }
                        ctx.stroke()
                    }
                }
            }

            // Quiet bottom-corner time & mode hint
            RowLayout {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                anchors.bottomMargin: 6

                Label {
                    font.pixelSize: 11
                    color: theme.colors.muted || theme.foreground
                    text: backend.formatDuration(backend.positionMs) + " / " + backend.formatDuration(backend.durationMs)
                }

                Item { Layout.fillWidth: true }

                Label {
                    font.pixelSize: 11
                    color: theme.colors.muted || theme.foreground
                    text: root.styleIndex === 0 ? qsTr("Bars")
                        : root.styleIndex === 1 ? qsTr("Mirror")
                        : qsTr("Scope")
                }
            }
        }

        // Razor-thin edge progress bar
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 3
            color: theme.colors.selection

            Rectangle {
                height: parent.height
                width: backend.durationMs > 0
                       ? parent.width * Math.min(1.0, backend.positionMs / backend.durationMs)
                       : 0
                color: theme.accent
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.active
        onClicked: root.dismissRequested()
    }
}
