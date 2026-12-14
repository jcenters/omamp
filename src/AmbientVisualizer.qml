import QtQuick
import QtQuick.Controls
import Omamp 1.0

// Full-window idle visualizer display.
// Modes 0..7 render the unified GPU LED dot-matrix board;
// Mode 8 renders Balam, an interactive light-synth visualizer with gamepad & keyboard controls.
Item {
    id: root
    objectName: "ambientVisualizer"
    anchors.fill: parent

    property bool active: false
    property bool windowFocused: true
    property int styleIndex: 0
    readonly property bool isBalam: (((styleIndex % 9) + 9) % 9) === 8
    readonly property bool padActive: windowFocused && active && isBalam && typeof gamepad !== "undefined" && gamepad

    // Keyboard pad state (active while Balam is fullscreen).
    property bool keyLeft: false
    property bool keyRight: false
    property bool keyUp: false
    property bool keyDown: false
    property bool keyA: false
    property bool keyB: false
    property bool keyC: false
    property bool hudVisible: true

    signal dismissRequested()
    signal cycleStyleRequested(int delta)

    visible: opacity > 0.01
    opacity: active ? 1.0 : 0.0
    focus: active && isBalam

    Behavior on opacity {
        NumberAnimation { duration: 200; easing.type: Easing.OutCubic }
    }

    onActiveChanged: {
        if (active && isBalam) {
            forceActiveFocus()
        } else {
            keyLeft = keyRight = keyUp = keyDown = keyA = keyB = keyC = false
        }
    }

    onIsBalamChanged: {
        if (active && isBalam) {
            forceActiveFocus()
        }
    }

    DotMatrixDisplay {
        id: matrix
        anchors.fill: parent
        visible: !root.isBalam
        active: !root.isBalam && root.active && root.visible
        compact: false
        styleIndex: root.styleIndex
        playing: backend.playing
        spectrum: root.visible && backend.playing ? backend.spectrum : []
        levelLeft: root.visible && backend.playing ? backend.levelLeft : 0
        levelRight: root.visible && backend.playing ? backend.levelRight : 0
        progress: root.visible && backend.durationMs > 0 ? Math.min(1.0, backend.positionMs / backend.durationMs) : 0.0
        timeText: root.visible ? (backend.formattedPosition + " / " + backend.formattedDuration) : ""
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

    BalamDisplay {
        id: balam
        objectName: "balamDisplay"
        anchors.fill: parent
        visible: root.isBalam
        active: root.isBalam && root.active && root.visible
        compact: false
        playing: backend.playing
        spectrum: root.visible && backend.playing ? backend.spectrum : []
        levelLeft: root.visible && backend.playing ? backend.levelLeft : 0
        levelRight: root.visible && backend.playing ? backend.levelRight : 0

        padX: {
            const k = (root.keyRight ? 1.0 : 0.0) - (root.keyLeft ? 1.0 : 0.0)
            const g = root.padActive ? gamepad.leftX : 0.0
            return Math.abs(k) > 0.01 ? k : g
        }
        padY: {
            const k = (root.keyDown ? 1.0 : 0.0) - (root.keyUp ? 1.0 : 0.0)
            const g = root.padActive ? gamepad.leftY : 0.0
            return Math.abs(k) > 0.01 ? k : g
        }
        rightX: root.padActive ? gamepad.rightX : 0.0
        rightY: root.padActive ? gamepad.rightY : 0.0
        buttonA: root.keyA || (root.padActive ? gamepad.buttonA : false)
        buttonB: root.keyB || (root.padActive ? gamepad.buttonB : false)
        buttonC: root.keyC || (root.padActive ? gamepad.buttonC : false)
    }

    Connections {
        target: (typeof gamepad !== "undefined" && gamepad) ? gamepad : null
        enabled: root.padActive
        function onNextEffectRequested() { balam.nextEffect() }
        function onPrevEffectRequested() { balam.prevEffect() }
        function onNextBankRequested() { balam.nextBank() }
        function onPrevBankRequested() { balam.prevBank() }
        function onCycleSymmetryRequested() { balam.cycleSymmetry() }
        function onToggleHudRequested() { root.hudVisible = !root.hudVisible }
        function onTogglePauseRequested() { balam.toggleFreeze() }
        function onResetOverridesRequested() { balam.resetOverrides() }
        function onRandomEffectRequested() { balam.randomEffect() }
    }

    Keys.onPressed: function(event) {
        if (!root.active || !root.isBalam)
            return
        switch (event.key) {
        case Qt.Key_Left: root.keyLeft = true; event.accepted = true; return
        case Qt.Key_Right: root.keyRight = true; event.accepted = true; return
        case Qt.Key_Up: root.keyUp = true; event.accepted = true; return
        case Qt.Key_Down: root.keyDown = true; event.accepted = true; return
        case Qt.Key_Z: root.keyA = true; event.accepted = true; return
        case Qt.Key_X: root.keyB = true; event.accepted = true; return
        case Qt.Key_C: root.keyC = true; event.accepted = true; return
        case Qt.Key_BracketLeft: balam.prevBank(); event.accepted = true; return
        case Qt.Key_BracketRight: balam.nextBank(); event.accepted = true; return
        case Qt.Key_Minus: balam.prevEffect(); event.accepted = true; return
        case Qt.Key_Equal:
        case Qt.Key_Plus: balam.nextEffect(); event.accepted = true; return
        case Qt.Key_0: balam.bank = 10; balam.effect = 5; event.accepted = true; return
        case Qt.Key_S: balam.cycleSymmetry(); event.accepted = true; return
        case Qt.Key_O: root.hudVisible = !root.hudVisible; event.accepted = true; return
        case Qt.Key_P: balam.toggleFreeze(); event.accepted = true; return
        case Qt.Key_R: balam.resetOverrides(); event.accepted = true; return
        }
    }

    Keys.onReleased: function(event) {
        if (!root.isBalam)
            return
        switch (event.key) {
        case Qt.Key_Left: root.keyLeft = false; event.accepted = true; return
        case Qt.Key_Right: root.keyRight = false; event.accepted = true; return
        case Qt.Key_Up: root.keyUp = false; event.accepted = true; return
        case Qt.Key_Down: root.keyDown = false; event.accepted = true; return
        case Qt.Key_Z: root.keyA = false; event.accepted = true; return
        case Qt.Key_X: root.keyB = false; event.accepted = true; return
        case Qt.Key_C: root.keyC = false; event.accepted = true; return
        }
    }

    // Persistent Balam OSD overlay (toggle with O or Gamepad Start).
    Rectangle {
        visible: root.isBalam && root.hudVisible
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 18
        implicitWidth: Math.min(parent.width - 36, hudCol.implicitWidth + 24)
        implicitHeight: hudCol.implicitHeight + 18
        radius: 4
        color: "#CC0B0B14"
        border.color: theme.accent
        border.width: 1
        z: 5

        Column {
            id: hudCol
            anchors.fill: parent
            anchors.margins: 9
            spacing: 4

            Row {
                spacing: 10
                Label {
                    text: "BALAM  " + balam.presetCode
                    textFormat: Text.PlainText
                    font.pixelSize: 13
                    font.bold: true
                    color: theme.accent
                }
                Label {
                    text: balam.presetSummary
                    textFormat: Text.PlainText
                    font.pixelSize: 11
                    color: theme.foreground
                    anchors.verticalCenter: parent.verticalCenter
                }
                Label {
                    text: "SYM:" + balam.symmetryLabel + (balam.frozen ? "  [FROZEN]" : "")
                    textFormat: Text.PlainText
                    font.pixelSize: 11
                    color: theme.colors.muted || theme.foreground
                    anchors.verticalCenter: parent.verticalCenter
                }
            }

            Label {
                text: (typeof gamepad !== "undefined" && gamepad && gamepad.connected)
                      ? qsTr("PAD: %1  |  LB/RB Effect  LT/RT Bank  Y Sym  A/B/X FX  Sticks Warp").arg(gamepad.deviceName)
                      : qsTr("KEYS: Arrows Steer  Z/X/C FX  [/] Bank  -/= Effect  0 Secret  S Sym  P Freeze  O HUD")
                textFormat: Text.PlainText
                font.pixelSize: 10
                color: theme.colors.muted || theme.foreground
            }
        }
    }

    WheelHandler {
        enabled: root.active
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        property real wheelAccum: 0
        onWheel: function(event) {
            const dy = event.angleDelta.y !== 0 ? event.angleDelta.y : event.pixelDelta.y * 2
            wheelAccum += dy
            if (Math.abs(wheelAccum) >= 90) {
                root.cycleStyleRequested(wheelAccum > 0 ? -1 : 1)
                wheelAccum = 0
            }
            event.accepted = true
        }
    }

    MouseArea {
        anchors.fill: parent
        enabled: root.active
        acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
        onClicked: function(mouse) {
            if (mouse.button === Qt.RightButton) {
                if (root.isBalam)
                    balam.nextEffect()
                else
                    root.cycleStyleRequested(1)
                return
            }
            if (mouse.button === Qt.MiddleButton) {
                if (root.isBalam)
                    balam.prevEffect()
                else
                    root.cycleStyleRequested(-1)
                return
            }
            // Clicking the bottom-right readout cycles visualizer modes without dismissing.
            if (mouse.x >= width - 220 && mouse.y >= height - 74) {
                root.cycleStyleRequested(1)
                return
            }
            root.dismissRequested()
        }
    }
}
