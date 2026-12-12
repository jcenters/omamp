import QtQuick
import Omamp 1.0

// Full-window unified LED dot-matrix idle display.
// Text marquee, stereo VU rail, 8 music-reactive visualizers, progress bar,
// and 3x5 LED time/mode footer all live on ONE physical GPU dot-matrix board.
Item {
    id: root
    objectName: "ambientVisualizer"
    anchors.fill: parent

    property bool active: false
    property int styleIndex: 0

    signal dismissRequested()
    signal cycleStyleRequested()

    visible: opacity > 0.01
    opacity: active ? 1.0 : 0.0
    Behavior on opacity {
        NumberAnimation { duration: 200; easing.type: Easing.OutCubic }
    }

    DotMatrixDisplay {
        id: matrix
        anchors.fill: parent
        active: root.active && root.visible
        compact: false
        styleIndex: root.styleIndex
        playing: backend.playing
        spectrum: backend.spectrum
        levelLeft: backend.levelLeft
        levelRight: backend.levelRight
        progress: backend.durationMs > 0 ? Math.min(1.0, backend.positionMs / backend.durationMs) : 0.0
        timeText: backend.formatDuration(backend.positionMs) + " / " + backend.formatDuration(backend.durationMs)
        marqueeText: {
            if (!backend.hasTrack)
                return "OMAMP  *  READY"
            let s = backend.trackTitle
            if (backend.trackArtist)
                s += "  *  " + backend.trackArtist
            if (backend.trackAlbum)
                s += "  *  " + backend.trackAlbum
            return s
        }

        backgroundColor: theme.colors.darker_background || theme.background
        unlitColor: theme.colors.selection
        accentColor: theme.accent
        foregroundColor: theme.foreground
        themeColors: theme.colors
        lightTheme: theme.light
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.active
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onClicked: function(mouse) {
            if (mouse.button === Qt.RightButton) {
                root.cycleStyleRequested()
                return
            }
            // Clicking the bottom-right LED mode readout cycles visualizer modes without dismissing.
            if (mouse.x >= width - 220 && mouse.y >= height - 74) {
                root.cycleStyleRequested()
                return
            }
            root.dismissRequested()
        }
    }
}
