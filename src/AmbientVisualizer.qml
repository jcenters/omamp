import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Full-window ambient LED dot-matrix marquee + pure GPU scene-graph LED-segmented FFT visualizer.
// Activates automatically when the pointer leaves the window (or toggled with Shift+V).
Rectangle {
    id: root
    objectName: "ambientVisualizer"
    anchors.fill: parent
    color: theme.colors.darker_background || theme.background

    property bool active: false
    property int styleIndex: 0 // 0: LED Bars, 1: Mirror, 2: Scope

    signal dismissRequested()

    visible: opacity > 0.01
    opacity: active ? 1.0 : 0.0
    Behavior on opacity {
        NumberAnimation { duration: 180; easing.type: Easing.OutCubic }
    }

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

        // Pure GPU LED-segmented 32-band FFT visualizer (zero Canvas rasterization per frame)
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Item {
                id: visPlot
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                anchors.topMargin: 18
                anchors.bottomMargin: 28
                clip: true

                readonly property real gap: Math.max(4, Math.round(width / 160))
                readonly property real barW: Math.max(6, (width - gap * 31) / 32)
                readonly property int segStep: 11

                // 32 GPU columns
                Repeater {
                    model: 32
                    delegate: Item {
                        required property int index
                        readonly property real rawVal: Math.max(0.03, Math.min(1.0, Number(backend.spectrum[index]) || 0))
                        property real peakVal: 0.03

                        onRawValChanged: {
                            if (rawVal >= peakVal) peakVal = rawVal
                            else peakVal = Math.max(rawVal, peakVal * 0.94)
                        }

                        x: index * (visPlot.barW + visPlot.gap)
                        y: 0
                        width: visPlot.barW
                        height: visPlot.height

                        // Faint unlit column track (visible in Bars mode)
                        Rectangle {
                            visible: root.styleIndex === 0
                            anchors.fill: parent
                            color: theme.colors.selection
                            opacity: theme.light ? 0.14 : 0.22
                        }

                        // Lit spectrum bar (snapped to LED brick rows in Bars mode)
                        Rectangle {
                            readonly property real rawH: Math.max(8, rawVal * visPlot.height)
                            readonly property real snappedH: root.styleIndex === 0
                                ? Math.max(visPlot.segStep, Math.round(rawH / visPlot.segStep) * visPlot.segStep)
                                : rawH

                            width: parent.width
                            height: root.styleIndex === 2 ? Math.max(6, parent.width * 0.7) : snappedH
                            y: root.styleIndex === 0
                               ? (parent.height - height)
                               : root.styleIndex === 1
                               ? ((parent.height - height) / 2)
                               : (parent.height - 8 - rawVal * (parent.height - 16) - height / 2)
                            radius: root.styleIndex === 2 ? height / 2 : 0
                            color: theme.accent
                            opacity: rawVal > 0.05 ? 0.94 : 0.45
                        }

                        // Peak-hold LED cap
                        Rectangle {
                            visible: root.styleIndex === 0 && rawVal > 0.04
                            width: parent.width
                            height: 4
                            y: Math.max(0, parent.height - Math.round((peakVal * visPlot.height) / visPlot.segStep) * visPlot.segStep - 6)
                            color: theme.foreground
                            opacity: 0.9
                        }
                    }
                }

                // Crisp horizontal LED brick-gap mask lines (gives authentic segmented LED matrix at 0 CPU)
                Repeater {
                    model: root.styleIndex === 0 ? Math.max(0, Math.min(80, Math.ceil(visPlot.height / visPlot.segStep))) : 0
                    delegate: Rectangle {
                        required property int index
                        x: 0
                        y: visPlot.height - index * visPlot.segStep
                        width: visPlot.width
                        height: 3
                        color: root.color
                    }
                }
            }

            // Quiet bottom-corner time & mode readout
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
