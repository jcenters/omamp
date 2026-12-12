import QtQuick

// Big block LED dot-matrix scrolling marquee.
// Renders the dot-matrix glyph strip ONCE when text/theme changes, then scrolls purely on the GPU (0 repaints/sec).
Item {
    id: root
    implicitHeight: 96
    clip: true

    property string text: ""
    property bool active: visible
    property real speedPxPerSec: 95

    readonly property int dotPitch: 11
    readonly property real dotRadius: 4.1
    readonly property int glyphCols: 5
    readonly property int glyphRows: 7
    readonly property int charAdvance: 6

    readonly property var fontMap: ({
        "A": ["01110","10001","10001","11111","10001","10001","10001"],
        "B": ["11110","10001","10001","11110","10001","10001","11110"],
        "C": ["01110","10001","10000","10000","10000","10001","01110"],
        "D": ["11100","10010","10001","10001","10001","10010","11100"],
        "E": ["11111","10000","10000","11110","10000","10000","11111"],
        "F": ["11111","10000","10000","11110","10000","10000","10000"],
        "G": ["01110","10001","10000","10111","10001","10001","01110"],
        "H": ["10001","10001","10001","11111","10001","10001","10001"],
        "I": ["01110","00100","00100","00100","00100","00100","01110"],
        "J": ["00111","00010","00010","00010","10010","10010","01100"],
        "K": ["10001","10010","10100","11000","10100","10010","10001"],
        "L": ["10000","10000","10000","10000","10000","10000","11111"],
        "M": ["10001","11011","10101","10101","10001","10001","10001"],
        "N": ["10001","11001","10101","10011","10001","10001","10001"],
        "O": ["01110","10001","10001","10001","10001","10001","01110"],
        "P": ["11110","10001","10001","11110","10000","10000","10000"],
        "Q": ["01110","10001","10001","10001","10101","10010","01101"],
        "R": ["11110","10001","10001","11110","10100","10010","10001"],
        "S": ["01111","10000","10000","01110","00001","00001","11110"],
        "T": ["11111","00100","00100","00100","00100","00100","00100"],
        "U": ["10001","10001","10001","10001","10001","10001","01110"],
        "V": ["10001","10001","10001","10001","10001","01010","00100"],
        "W": ["10001","10001","10001","10101","10101","11011","10001"],
        "X": ["10001","10001","01010","00100","01010","10001","10001"],
        "Y": ["10001","10001","01010","00100","00100","00100","00100"],
        "Z": ["11111","00001","00010","00100","01000","10000","11111"],
        "0": ["01110","10011","10101","10101","11001","10001","01110"],
        "1": ["00100","01100","00100","00100","00100","00100","01110"],
        "2": ["01110","10001","00001","00110","01000","10000","11111"],
        "3": ["11110","00001","00001","01110","00001","00001","11110"],
        "4": ["00010","00110","01010","10010","11111","00010","00010"],
        "5": ["11111","10000","11110","00001","00001","10001","01110"],
        "6": ["01110","10000","11110","10001","10001","10001","01110"],
        "7": ["11111","00001","00010","00100","01000","01000","01000"],
        "8": ["01110","10001","10001","01110","10001","10001","01110"],
        "9": ["01110","10001","10001","01111","00001","00010","01100"],
        " ": ["00000","00000","00000","00000","00000","00000","00000"],
        ".": ["00000","00000","00000","00000","00000","01100","01100"],
        ",": ["00000","00000","00000","00000","00100","00100","01000"],
        ":": ["00000","00100","00100","00000","00100","00100","00000"],
        "-": ["00000","00000","00000","11111","00000","00000","00000"],
        "—": ["00000","00000","00000","11111","00000","00000","00000"],
        "·": ["00000","00000","00100","01110","00100","00000","00000"],
        "•": ["00000","00000","00100","01110","00100","00000","00000"],
        "/": ["00001","00010","00010","00100","01000","01000","10000"],
        "&": ["01100","10010","10100","01000","10101","10010","01101"],
        "'": ["00100","00100","01000","00000","00000","00000","00000"],
        "\"": ["01010","01010","00000","00000","00000","00000","00000"],
        "!": ["00100","00100","00100","00100","00100","00000","00100"],
        "?": ["01110","10001","00001","00110","00100","00000","00100"],
        "(": ["00010","00100","01000","01000","01000","00100","00010"],
        ")": ["01000","00100","00010","00010","00010","00100","01000"],
        "+": ["00000","00100","00100","11111","00100","00100","00000"],
        "#": ["01010","11111","01010","01010","11111","01010","00000"]
    })

    readonly property string normalizedText: ((root.text || "OMAMP").toUpperCase().slice(0, 64)) + "   •   "
    readonly property int stripWidth: Math.max(dotPitch * charAdvance, normalizedText.length * charAdvance * dotPitch)

    property real scrollOffset: 0

    onNormalizedTextChanged: {
        scrollOffset = 0
        stripA.requestPaint()
        stripB.requestPaint()
    }

    Connections {
        target: theme
        function onChanged() {
            bgGrid.requestPaint()
            stripA.requestPaint()
            stripB.requestPaint()
        }
    }

    // Pure GPU x-translation animation (zero Canvas repaints while scrolling).
    FrameAnimation {
        running: root.active && root.visible && root.width > 0
        onTriggered: {
            const dt = Math.min(0.05, frameTime)
            root.scrollOffset = (root.scrollOffset + root.speedPxPerSec * dt) % root.stripWidth
        }
    }

    function paintStrip(ctx, w, h) {
        ctx.clearRect(0, 0, w, h)
        if (w <= 0 || h <= 0)
            return
        const pitch = root.dotPitch
        const radius = root.dotRadius
        const topY = Math.round((h - root.glyphRows * pitch) / 2) + pitch / 2
        const msg = root.normalizedText
        ctx.fillStyle = theme.accent.toString()

        for (let ci = 0; ci < msg.length; ++ci) {
            const bitmap = root.fontMap[msg.charAt(ci)] || root.fontMap[" "]
            const baseCol = ci * root.charAdvance
            for (let lc = 0; lc < root.glyphCols; ++lc) {
                const x = (baseCol + lc) * pitch + pitch * 0.5
                for (let r = 0; r < root.glyphRows; ++r) {
                    if (bitmap[r].charAt(lc) !== "1")
                        continue
                    const y = topY + r * pitch
                    ctx.globalAlpha = theme.light ? 0.18 : 0.25
                    ctx.beginPath()
                    ctx.arc(x, y, radius * 1.4, 0, Math.PI * 2)
                    ctx.fill()
                    ctx.globalAlpha = 1.0
                    ctx.beginPath()
                    ctx.arc(x, y, radius, 0, Math.PI * 2)
                    ctx.fill()
                }
            }
        }
        ctx.globalAlpha = 1.0
    }

    // Static unlit LED dot-matrix board (painted once on resize/theme change)
    Canvas {
        id: bgGrid
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            if (width <= 0 || height <= 0)
                return
            const pitch = root.dotPitch
            const radius = root.dotRadius * 0.78
            const cols = Math.ceil(width / pitch) + 1
            const topY = Math.round((height - root.glyphRows * pitch) / 2) + pitch / 2
            ctx.globalAlpha = theme.light ? 0.18 : 0.28
            ctx.fillStyle = theme.colors.selection.toString()
            for (let c = 0; c < cols; ++c) {
                const x = c * pitch + pitch * 0.5
                for (let r = 0; r < root.glyphRows; ++r) {
                    ctx.beginPath()
                    ctx.arc(x, topY + r * pitch, radius, 0, Math.PI * 2)
                    ctx.fill()
                }
            }
            ctx.globalAlpha = 1.0
        }
    }

    // Seamless looping pair of pre-rendered dot-matrix strips scrolled on the GPU
    Canvas {
        id: stripA
        x: -root.scrollOffset
        y: 0
        width: root.stripWidth
        height: root.height
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: root.paintStrip(getContext("2d"), width, height)
    }

    Canvas {
        id: stripB
        x: root.stripWidth - root.scrollOffset
        y: 0
        width: root.stripWidth
        height: root.height
        visible: x < root.width
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: root.paintStrip(getContext("2d"), width, height)
    }
}
