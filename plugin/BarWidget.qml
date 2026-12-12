import QtQuick
import Quickshell.Services.Mpris
import qs.Commons
import qs.Commons as Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "josh.omamp"

  readonly property color barFg: root.bar ? root.bar.barForeground : Commons.Color.popups.text
  readonly property color popupFg: root.bar ? root.bar.foreground : Commons.Color.popups.text
  readonly property string barFont: root.bar ? root.bar.fontFamily : Style.font.family
  readonly property bool barVertical: !!root.bar && !!root.bar.vertical

  // Read live MPRIS players directly from Quickshell (third-party bar widgets
  // do not have access to firstPartyServiceFor).
  readonly property var mprisPlayers: Mpris.players ? Mpris.players.values : []

  // Find the Omamp MPRIS player reactively, with zero polling.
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

  // Preview overrides for `omarchy agent look plugin --set ...`
  property string previewTitle: ""
  property string previewArtist: ""
  property string previewAlbum: ""
  property bool previewPlaying: false

  readonly property bool running: omampPlayer !== null || previewTitle !== ""
  readonly property bool isPlaying: omampPlayer ? !!omampPlayer.isPlaying : previewPlaying
  readonly property string title: omampPlayer ? String(omampPlayer.trackTitle || "") : previewTitle
  readonly property string artist: omampPlayer ? String(omampPlayer.trackArtist || "") : previewArtist
  readonly property string album: omampPlayer ? String(omampPlayer.trackAlbum || "") : previewAlbum
  readonly property string artUrl: omampPlayer && omampPlayer.trackArtUrl ? String(omampPlayer.trackArtUrl) : ""
  readonly property bool hasTrack: title !== "" || artist !== ""

  readonly property string glyphIcon: hasTrack ? (isPlaying ? "󰏤" : "󰐊") : "󰝚"

  property bool popupOpen: false
  readonly property bool acceptsUnderFullscreen: true
  property real maxLabelWidth: 190

  function close() { popupOpen = false }

  // Neutralize HTML/rich-text markup before handing untrusted metadata to shared tooltip sinks.
  function sanitizePlain(value) {
    return String(value || "")
      .replace(/&/g, "&amp;")
      .replace(/</g, "&lt;")
      .replace(/>/g, "&gt;")
      .slice(0, 140)
  }

  function runPlayerAction(action) {
    var p = omampPlayer
    if (p) {
      if (action === "playPause") {
        if (p.isPlaying && p.canPause) p.pause()
        else if (!p.isPlaying && p.canPlay) p.play()
        else if (p.canTogglePlaying) p.togglePlaying()
      } else if (action === "next" && p.canGoNext) {
        p.next()
      } else if (action === "previous" && p.canGoPrevious) {
        p.previous()
      }
      return
    }
    if (root.bar) {
      if (action === "playPause") root.bar.run("omamp toggle")
      else if (action === "next") root.bar.run("omamp next")
      else if (action === "previous") root.bar.run("omamp prev")
    }
  }

  function openOrLaunch() {
    if (!root.bar) return
    if (omampPlayer) {
      if (typeof omampPlayer.raise === "function") omampPlayer.raise()
      else root.bar.run("omamp raise")
    } else {
      root.bar.run("uwsm-app -- omamp")
    }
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

  implicitWidth: row.implicitWidth + Style.space(14)
  implicitHeight: barSize

  Row {
    id: row
    anchors.centerIn: parent
    spacing: Style.space(6)

    Text {
      id: glyph
      textFormat: Text.PlainText
      anchors.verticalCenter: parent.verticalCenter
      text: root.glyphIcon
      property real dim: root.isPlaying ? 1.0 : 1.35
      color: root.isPlaying ? Commons.Color.accent : Qt.darker(root.barFg, dim)
      font.family: root.barFont
      font.pixelSize: Style.font.body
      Behavior on dim {
        enabled: !root.bar || root.bar.foregroundAnimationEnabled
        NumberAnimation { duration: Style.duration(160) }
      }
    }

    Item {
      id: scrollClip
      width: Math.min(root.maxLabelWidth, labelText.implicitWidth)
      height: glyph.height
      clip: true
      anchors.verticalCenter: parent.verticalCenter
      visible: !root.barVertical && root.hasTrack

      Text {
        id: labelText
        textFormat: Text.PlainText
        text: root.title + (root.artist ? " · " + root.artist : "")
        color: root.barFg
        font.family: root.barFont
        font.pixelSize: Style.font.body
        anchors.verticalCenter: parent.verticalCenter

        property bool needsScroll: implicitWidth > scrollClip.width

        NumberAnimation on x {
          id: scrollAnim
          running: labelText.needsScroll && root.isPlaying && root.visible && !!root.bar
                   && !root.bar.barHidden && !root.underFullscreen && !root.bar.sessionLocked
                   && !root.popupOpen && !root.barVertical && !Style.reduceMotion
          onRunningChanged: if (!running) labelText.x = 0
          loops: Animation.Infinite
          duration: Style.duration(Math.max(6000, labelText.implicitWidth * 25))
          from: scrollClip.width
          to: -labelText.implicitWidth
          easing.type: Easing.Linear
        }
      }
    }
  }

  MouseArea {
    anchors.fill: parent
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton

    onClicked: function(mouse) {
      if (mouse.button === Qt.RightButton) {
        if (root.running) root.runPlayerAction("playPause")
        else root.openOrLaunch()
      } else if (mouse.button === Qt.MiddleButton) {
        if (root.running) root.runPlayerAction("next")
      } else {
        root.popupOpen = !root.popupOpen
      }
    }

    onWheel: function(wheel) {
      if (!root.running) return
      if (wheel.angleDelta.y > 0) root.runPlayerAction("previous")
      else if (wheel.angleDelta.y < 0) root.runPlayerAction("next")
    }

    onEntered: {
      if (!root.bar) return
      var tip = root.hasTrack
        ? root.sanitizePlain(root.title + (root.artist ? " — " + root.artist : ""))
        : strings.t("tooltip.idle")
      root.bar.showTooltip(root, tip)
    }
    onExited: if (root.bar) root.bar.hideTooltip(root)
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(320))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    Column {
      id: column
      width: parent.width
      spacing: Style.space(10)

      Row {
        spacing: Style.space(10)
        width: parent.width

        BorderSurface {
          width: Style.space(64)
          height: Style.space(64)
          radius: Style.spacing.labelGap
          color: Style.normalFillFor(root.popupFg, Commons.Color.accent)
          borderSpec: Border.controlSpec("normal", root.popupFg, Commons.Color.accent)

          SizedImage {
            id: albumArt
            anchors.fill: parent
            anchors.margins: Style.space(2)
            crop: true
            cache: false
            url: popup.visible && root.artUrl !== "" ? root.artUrl : ""
            visible: String(url) !== ""
          }

          Text {
            textFormat: Text.PlainText
            anchors.centerIn: parent
            visible: albumArt.status !== Image.Ready
            text: "󰝚"
            color: root.popupFg
            font.family: root.barFont
            font.pixelSize: Style.font.displayLarge
          }
        }

        Column {
          spacing: Style.space(4)
          width: parent.width - Style.space(74)

          Text {
            textFormat: Text.PlainText
            text: root.hasTrack ? root.title : (root.running ? strings.t("nothingPlaying") : strings.t("notRunning"))
            color: root.popupFg
            font.family: root.barFont
            font.pixelSize: Style.font.subtitle
            font.bold: true
            elide: Text.ElideRight
            width: parent.width
          }

          Text {
            textFormat: Text.PlainText
            text: root.artist
            color: Qt.darker(root.popupFg, 1.3)
            font.family: root.barFont
            font.pixelSize: Style.font.bodySmall
            elide: Text.ElideRight
            width: parent.width
            visible: text !== ""
          }

          Text {
            textFormat: Text.PlainText
            text: root.album
            color: Qt.darker(root.popupFg, 1.6)
            font.family: root.barFont
            font.pixelSize: Style.font.caption
            elide: Text.ElideRight
            width: parent.width
            visible: text !== ""
          }
        }
      }

      Row {
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: Style.space(6)
        visible: root.running
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true

        Button {
          iconText: "󰒮"
          foreground: root.popupFg
          horizontalPadding: Style.spacing.controlPaddingX
          verticalPadding: Style.spacing.controlPaddingY
          onClicked: root.runPlayerAction("previous")
        }

        Button {
          iconText: root.isPlaying ? "󰏤" : "󰐊"
          foreground: root.popupFg
          horizontalPadding: Style.spacing.panelGap
          verticalPadding: Style.spacing.controlPaddingY
          iconSize: Style.font.iconLarge
          onClicked: root.runPlayerAction("playPause")
        }

        Button {
          iconText: "󰒭"
          foreground: root.popupFg
          horizontalPadding: Style.spacing.controlPaddingX
          verticalPadding: Style.spacing.controlPaddingY
          onClicked: root.runPlayerAction("next")
        }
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
              iconText: "󰅁"
              foreground: root.popupFg
              horizontalPadding: Style.space(6)
              verticalPadding: Style.space(3)
              onClicked: root.runVisualizerAction("prev")
            }

            Button {
              iconText: "󰅂"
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

      PanelSeparator {
        foreground: root.popupFg
      }

      Button {
        width: parent.width
        text: root.running ? strings.t("openPlayer") : strings.t("launchPlayer")
        foreground: root.popupFg
        horizontalPadding: Style.spacing.controlPaddingX
        verticalPadding: Style.spacing.controlPaddingY
        onClicked: root.openOrLaunch()
      }
    }
  }
}
