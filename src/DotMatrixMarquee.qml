import QtQuick

// Big block LED dot-matrix scrolling marquee drawn in the active Omarchy theme accent.
Item {
    id: root
    implicitHeight: 96

    property string text: ""
    property bool active: visible
    property real scrollX: 0
    property real speedPxPerSec: 95

    readonly property int dotPitch: 11
    readonly property real dotRadius: 4.1
    readonly property int glyphCols: 5
    readonly property int glyphRows: 7
    readonly property int charAdvance: 6 // 5 dot columns + 1 blank column

    // Complete 5x7 LED dot-matrix pixel font (each string has 7 rows of 5 bits).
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

    readonly property string normalizedText: {
        const s = (root.text || "OMAMP").toUpperCase()
        return s + "   •   "
    }

    readonly property int loopWidthPx: Math.max(1, normalizedText.length * charAdvance * dotPitch)

    onTextChanged: {
        scrollX = 0
        canvas.requestPaint()
    }

    Connections {
        target: theme
        function onChanged() { canvas.requestPaint() }
    }

    FrameAnimation {
        running: root.active && root.visible && root.width > 0
        onTriggered: {
            const dt = Math.min(0.05, frameTime)
            root.scrollX = (root.scrollX + root.speedPxPerSec * dt) % root.loopWidthPx
            canvas.requestPaint()
        }
    }

    Canvas {
        id: canvas
        anchors.fill: parent

        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            if (width <= 0 || height <= 0)
                return

            const pitch = root.dotPitch
            const radius = root.dotRadius
            const colsVisible = Math.ceil(width / pitch) + 2
            const topY = Math.round((height - root.glyphRows * pitch) / 2) + pitch / 2

            const msg = root.normalizedText
            const msgCols = msg.length * root.charAdvance
            if (msgCols <= 0)
                return

            const colOffset = Math.floor(root.scrollX / pitch)
            const subPx = root.scrollX - colOffset * pitch

            const offColor = theme.colors.selection.toString()
            const onColor = theme.accent.toString()

            // Pass 1: Subtle unlit dot-matrix board grid
            ctx.globalAlpha = theme.light ? 0.18 : 0.28
            ctx.fillStyle = offColor
            for (let c = 0; c < colsVisible; ++c) {
                const x = c * pitch - subPx + pitch * 0.5
                for (let r = 0; r < root.glyphRows; ++r) {
                    const y = topY + r * pitch
                    ctx.beginPath()
                    ctx.arc(x, y, radius * 0.78, 0, Math.PI * 2)
                    ctx.fill()
                }
            }

            // Pass 2: Soft LED glow halo + crisp lit dots
            ctx.fillStyle = onColor
            for (let c2 = 0; c2 < colsVisible; ++c2) {
                const virtualCol = (colOffset + c2) % msgCols
                const charIdx = Math.floor(virtualCol / root.charAdvance)
                const localCol = virtualCol % root.charAdvance
                if (localCol >= root.glyphCols)
                    continue
                const ch = msg.charAt(charIdx)
                const bitmap = root.fontMap[ch] || root.fontMap[" "]
                const x2 = c2 * pitch - subPx + pitch * 0.5

                for (let r2 = 0; r2 < root.glyphRows; ++r2) {
                    if (bitmap[r2].charAt(localCol) !== "1")
                        continue
                    const y2 = topY + r2 * pitch
                    ctx.globalAlpha = theme.light ? 0.18 : 0.26
                    ctx.beginPath()
                    ctx.arc(x2, y2, radius * 1.45, 0, Math.PI * 2)
                    ctx.fill()

                    ctx.globalAlpha = 1.0
                    ctx.beginPath()
                    ctx.arc(x2, y2, radius, 0, Math.PI * 2)
                    ctx.fill()
                }
            }
            ctx.globalAlpha = 1.0
        }
    }
}
