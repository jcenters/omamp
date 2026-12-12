import QtQuick
import Quickshell.Services.Mpris
import qs.Commons
import qs.Commons as Commons
import qs.Ui

// Compact Omamp launcher + visualizer remote. Now-playing and transport live in
// Omarchy's built-in `omarchy.media` widget; this one adds what it can't:
// launching Omamp and switching its dot-matrix visualizer while unfocused.
BarWidget {
  id: root
  moduleName: "josh.omamp"

  readonly property color barFg: root.bar ? root.bar.barForeground : Commons.Color.popups.text
  readonly property color popupFg: root.bar ? root.bar.foreground : Commons.Color.popups.text
  readonly property string barFont: root.bar ? root.bar.fontFamily : Style.font.family

  readonly property var mprisPlayers: Mpris.players ? Mpris.players.values : []
  readonly property var omampPlayer: {
    var list = mprisPlayers || []
    for (var i = 0; i < list.length; ++i) {
      var p = list[i]
      if (!p) continue
      var de = String(p.desktopEntry || "").toLowerCase()
      var id = String(p.identity || "").toLowerCase()
      var bus = String(p.dbusName || "").toLowerCase()
      if (de === "omamp" || id === "omamp" || bus.indexOf("omamp") !== -1)
        return p
    }
    return null
  }

  // Preview override for `omarchy agent look plugin --set ...`
  property bool previewRunning: false
  readonly property bool running: omampPlayer !== null || previewRunning
  readonly property bool isPlaying: omampPlayer ? !!omampPlayer.isPlaying : false

  property bool popupOpen: false
  readonly property bool acceptsUnderFullscreen: true

  function close() { popupOpen = false }

  function openOrLaunch() {
    if (!root.bar) return
    if (omampPlayer && typeof omampPlayer.raise === "function") omampPlayer.raise()
    else if (running) root.bar.run("omamp raise")
    else root.bar.run("uwsm-app -- omamp")
    root.popupOpen = false
  }

  function runVisualizerAction(arg) {
    if (!root.bar) return
    root.bar.run("omamp visualizer " + arg)
  }

  Commons.Translations {
    id: strings
    directory: Qt.resolvedUrl("i18n")
  }

  implicitWidth: glyph.implicitWidth + Style.space(14)
  implicitHeight: barSize

  Text {
    id: glyph
    textFormat: Text.PlainText
    anchors.centerIn: parent
    // Music-note glyph; accent while Omamp is playing, dimmed when idle or closed.
    text: "\uDB81\uDF5A"
    color: root.isPlaying ? Commons.Color.accent : Qt.darker(root.barFg, root.running ? 1.0 : 1.5)
    font.family: root.barFont
    font.pixelSize: Style.font.body
  }

  MouseArea {
    anchors.fill: parent
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton

    onClicked: function(mouse) {
      if (mouse.button === Qt.RightButton) root.runVisualizerAction("next")
      else if (mouse.button === Qt.MiddleButton) root.openOrLaunch()
      else root.popupOpen = !root.popupOpen
    }

    onWheel: function(wheel) {
      if (!root.running) return
      root.runVisualizerAction(wheel.angleDelta.y > 0 ? "prev" : "next")
    }

    onEntered: if (root.bar) root.bar.showTooltip(root, strings.t("tooltip.idle"))
    onExited: if (root.bar) root.bar.hideTooltip(root)
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(10)

      Button {
        width: parent.width
        text: root.running ? strings.t("openPlayer") : strings.t("launchPlayer")
        foreground: root.popupFg
        horizontalPadding: Style.spacing.controlPaddingX
        verticalPadding: Style.spacing.controlPaddingY
        onClicked: root.openOrLaunch()
      }

      PanelSeparator {
        visible: root.running
        foreground: root.popupFg
      }

      Column {
        visible: root.running
        width: parent.width
        spacing: Style.space(6)

        Row {
          width: parent.width
          spacing: Style.space(6)

          Text {
            textFormat: Text.PlainText
            text: strings.t("visualizer")
            color: Qt.darker(root.popupFg, 1.3)
            font.family: root.barFont
            font.pixelSize: Style.font.caption
            font.bold: true
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - visControlsRow.implicitWidth - Style.space(6)
            elide: Text.ElideRight
          }

          Row {
            id: visControlsRow
            spacing: Style.space(4)

            Button {
              iconText: "\uDB80\uDD41"
              foreground: root.popupFg
              horizontalPadding: Style.space(6)
              verticalPadding: Style.space(3)
              onClicked: root.runVisualizerAction("prev")
            }

            Button {
              iconText: "\uDB80\uDD42"
              foreground: root.popupFg
              horizontalPadding: Style.space(6)
              verticalPadding: Style.space(3)
              onClicked: root.runVisualizerAction("next")
            }

            Button {
              text: strings.t("auto")
              foreground: root.popupFg
              horizontalPadding: Style.space(8)
              verticalPadding: Style.space(3)
              onClicked: root.runVisualizerAction("auto")
            }
          }
        }

        Grid {
          width: parent.width
          columns: 4
          spacing: Style.space(4)

          Repeater {
            model: [
              { id: "spectrum", label: "Spectrum" },
              { id: "reactor",  label: "Reactor"  },
              { id: "terrain",  label: "Terrain"  },
              { id: "plasma",   label: "Plasma"   },
              { id: "galaxy",   label: "Galaxy"   },
              { id: "waveform", label: "Wave"     },
              { id: "sparks",   label: "Sparks"   },
              { id: "cascade",  label: "Cascade"  }
            ]
            delegate: Button {
              required property var modelData
              width: (parent.width - Style.space(12)) / 4
              text: modelData.label
              foreground: root.popupFg
              horizontalPadding: Style.space(3)
              verticalPadding: Style.space(4)
              onClicked: root.runVisualizerAction(modelData.id)
            }
          }
        }
      }
    }
  }
}
