import QtQuick
import QtQuick.Controls
import Omamp 1.0

// Compact embedded GPU visualizer for the Now Playing panel.
// Shares the 8 LED dot-matrix visualizers + Balam interactive light synth (mode 8).
Item {
    id: root
    implicitHeight: 120

    property var spectrum: (!paused && visible && backend.playing) ? backend.spectrum : []
    property double levelLeft: (!paused && visible && backend.playing) ? backend.levelLeft : 0
    property double levelRight: (!paused && visible && backend.playing) ? backend.levelRight : 0
    property int styleIndex: 0
    property bool paused: false
    property bool windowFocused: true
    readonly property bool isBalam: (((styleIndex % 9) + 9) % 9) === 8
    readonly property bool padActive: windowFocused && typeof gamepad !== "undefined" && gamepad
    signal styleClicked()

    function styleLabel(idx) {
        switch (((idx % 9) + 9) % 9) {
        case 0: return qsTr("Spectrum")
        case 1: return qsTr("Reactor")
        case 2: return qsTr("Terrain")
        case 3: return qsTr("Plasma")
        case 4: return qsTr("Galaxy")
        case 5: return qsTr("Waveform")
        case 6: return qsTr("Sparks")
        case 7: return qsTr("Cascade")
        case 8: return qsTr("Balam")
        default: return qsTr("Spectrum")
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: Math.min(4, theme.radius)
        color: theme.colors.darker_background || theme.background
        border.color: theme.colors.selection
        border.width: 1
        clip: true

        DotMatrixDisplay {
            anchors.fill: parent
            anchors.margins: 2
            visible: !root.isBalam
            active: !root.isBalam && root.visible && !root.paused && backend.playing
            compact: true
            styleIndex: root.styleIndex
            playing: backend.playing
            spectrum: root.spectrum
            levelLeft: root.levelLeft
            levelRight: root.levelRight

            backgroundColor: theme.colors.darker_background || theme.background
            unlitColor: theme.colors.selection
            accentColor: theme.accent
            foregroundColor: theme.foreground
            themeColors: theme.colors
            lightTheme: theme.light
        }

        BalamDisplay {
            anchors.fill: parent
            anchors.margins: 2
            visible: root.isBalam
            active: root.isBalam && root.visible && !root.paused
            compact: true
            playing: backend.playing
            spectrum: root.spectrum
            levelLeft: root.levelLeft
            levelRight: root.levelRight
            padX: root.padActive ? gamepad.leftX : 0
            padY: root.padActive ? gamepad.leftY : 0
            rightX: root.padActive ? gamepad.rightX : 0
            rightY: root.padActive ? gamepad.rightY : 0
            buttonA: root.padActive ? gamepad.buttonA : false
            buttonB: root.padActive ? gamepad.buttonB : false
            buttonC: root.padActive ? gamepad.buttonC : false
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.styleClicked()
        }

        Rectangle {
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: 5
            implicitWidth: modeLbl.implicitWidth + 10
            implicitHeight: modeLbl.implicitHeight + 4
            radius: Math.min(3, theme.radius)
            color: theme.colors.darker_background || theme.background
            opacity: 0.78

            Label {
                id: modeLbl
                anchors.centerIn: parent
                text: root.styleLabel(root.styleIndex)
                textFormat: Text.PlainText
                font.pixelSize: 10
                font.bold: true
                color: theme.colors.muted || theme.foreground
            }
        }
    }
}
