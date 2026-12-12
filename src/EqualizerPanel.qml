import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// 10-band parametric biquad Equalizer controlling the Rust DSP pipeline.
Item {
    id: root

    readonly property var bandLabels: ["32", "64", "125", "250", "500", "1K", "2K", "4K", "8K", "16K"]
    readonly property var presets: ["Flat", "Bass Boost", "Rock", "Electronic", "Jazz", "Classical", "Vocal", "Loudness"]

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Switch {
                id: eqSwitch
                text: qsTr("Equalizer")
                checked: backend.eqEnabled
                onToggled: backend.setEqEnabled(checked)
            }

            Item { Layout.fillWidth: true }

            Button {
                text: qsTr("Reset")
                flat: true
                leftPadding: 8
                rightPadding: 8
                Material.roundedScale: theme.radius
                onClicked: {
                    backend.setEqPreamp(0.0)
                    backend.applyEqPreset("Flat")
                }
            }
        }

        // Preset chips
        Flow {
            Layout.fillWidth: true
            spacing: 4

            Repeater {
                model: root.presets
                delegate: Button {
                    id: presetBtn
                    required property string modelData
                    readonly property bool active: backend.eqPreset === modelData
                    text: modelData
                    highlighted: active
                    flat: !active
                    leftPadding: 8
                    rightPadding: 8
                    topPadding: 2
                    bottomPadding: 2
                    Material.roundedScale: theme.radius
                    font.pixelSize: 11
                    implicitHeight: 26
                    onClicked: backend.applyEqPreset(modelData)
                    contentItem: Label {
                        text: presetBtn.text
                        font: presetBtn.font
                        color: presetBtn.active ? theme.accentForeground : theme.foreground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        // Preamp slider
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Label {
                text: qsTr("Preamp")
                font.pixelSize: 11
                color: theme.colors.dark_foreground || theme.foreground
            }

            Slider {
                Layout.fillWidth: true
                implicitHeight: 24
                from: -12
                to: 12
                stepSize: 0.5
                value: backend.eqPreamp
                enabled: backend.eqEnabled
                onMoved: backend.setEqPreamp(value)
            }

            Label {
                Layout.preferredWidth: 44
                horizontalAlignment: Text.AlignRight
                font.pixelSize: 10
                text: (backend.eqPreamp >= 0 ? "+" : "") + backend.eqPreamp.toFixed(1) + " dB"
                color: theme.colors.muted || theme.foreground
            }
        }

        // 10 compact frequency bands fitted cleanly inside the 310px drawer
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Repeater {
                model: 10
                delegate: ColumnLayout {
                    required property int index
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: 26
                    spacing: 2

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        font.pixelSize: 9
                        color: theme.colors.muted || theme.foreground
                        text: {
                            const v = Number(backend.eqBands[index] || 0)
                            return (v > 0 ? "+" : "") + Math.round(v)
                        }
                    }

                    Slider {
                        id: bandSlider
                        Layout.alignment: Qt.AlignHCenter
                        Layout.fillHeight: true
                        Layout.preferredWidth: 24
                        implicitWidth: 24
                        padding: 0
                        orientation: Qt.Vertical
                        from: -12
                        to: 12
                        stepSize: 0.5
                        enabled: backend.eqEnabled
                        value: Number(backend.eqBands[index] || 0)
                        onMoved: backend.setEqBand(index, value)

                        background: Rectangle {
                            x: (bandSlider.availableWidth - width) / 2
                            y: bandSlider.topPadding + 6
                            width: 3
                            height: Math.max(10, bandSlider.availableHeight - 12)
                            radius: 1
                            color: theme.colors.selection

                            Rectangle {
                                width: parent.width
                                height: bandSlider.visualPosition < 1 ? parent.height * (1 - bandSlider.visualPosition) : 0
                                y: parent.height - height
                                radius: 1
                                color: bandSlider.enabled ? theme.accent : (theme.colors.muted || theme.foreground)
                            }
                        }

                        handle: Rectangle {
                            x: (bandSlider.availableWidth - width) / 2
                            y: bandSlider.topPadding + bandSlider.visualPosition * Math.max(0, bandSlider.availableHeight - height)
                            width: 12
                            height: 12
                            radius: Math.min(6, Math.max(2, theme.radius))
                            color: bandSlider.enabled ? theme.accent : (theme.colors.muted || theme.foreground)
                        }
                    }

                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        font.pixelSize: 9
                        color: theme.colors.dark_foreground || theme.foreground
                        text: root.bandLabels[index]
                    }
                }
            }
        }
    }
}
