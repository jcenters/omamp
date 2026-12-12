import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Pure GPU scene-graph 32-band audio visualizer (zero Canvas/FBO overhead).
Item {
    id: root
    implicitHeight: 112

    property var spectrum: backend.spectrum
    property double levelLeft: backend.levelLeft
    property double levelRight: backend.levelRight
    property int styleIndex: 0 // 0: Bars, 1: Mirror, 2: Scope
    signal styleClicked()

    Rectangle {
        anchors.fill: parent
        radius: Math.min(4, theme.radius)
        color: theme.colors.darker_background || theme.background
        border.color: theme.colors.selection
        border.width: 1
        clip: true

        Item {
            id: plotArea
            anchors.fill: parent
            anchors.margins: 8

            Repeater {
                model: 32
                delegate: Rectangle {
                    required property int index
                    readonly property real val: Math.max(0.04, Math.min(1.0, Number(root.spectrum[index]) || 0))
                    readonly property real gap: 2
                    readonly property real barW: Math.max(2, (plotArea.width - gap * 31) / 32)

                    x: index * (barW + gap)
                    width: barW
                    height: root.styleIndex === 2
                            ? Math.max(3, barW)
                            : Math.max(2, val * (plotArea.height - 4))
                    y: root.styleIndex === 0
                       ? (plotArea.height - height)
                       : root.styleIndex === 1
                       ? ((plotArea.height - height) / 2)
                       : (plotArea.height - 4 - val * (plotArea.height - 8) - height / 2)
                    radius: root.styleIndex === 2 ? height / 2 : 0
                    color: val > 0.08 ? theme.accent : (theme.colors.muted || theme.foreground)
                }
            }
        }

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
