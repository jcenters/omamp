import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: miniMode ? 440 : 1120
    height: miniMode ? 132 : 720
    minimumWidth: miniMode ? 360 : 420
    minimumHeight: miniMode ? 120 : 320
    visible: true
    title: backend.hasTrack ? (backend.trackTitle + " — Omamp") : "Omamp"
    color: theme.background
    font.family: "monospace"

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Right contextual panel tab: 0 Now Playing, 1 Lyrics, 2 EQ, 3 Queue
    property int drawerTab: 0
    property int searchTab: 0 // 0: Songs, 1: Artists, 2: Albums, 3: Playlists
    property int artistBrowseTab: 0 // 0: Songs, 1: Albums
    property bool drawerOpen: true
    property bool drawerManualInNarrow: false
    property bool sidebarManualInNarrow: false
    readonly property bool narrowWindow: win.width < 920
    readonly property bool ultraNarrow: win.width < 600
    readonly property bool shortWindow: win.height < 600
    readonly property bool effectiveDrawerOpen: narrowWindow ? (drawerOpen && drawerManualInNarrow) : drawerOpen
    readonly property bool effectiveSidebarOpen: ultraNarrow ? sidebarManualInNarrow : true
    property bool miniMode: false
    readonly property int visualizerStyle: backend.visualizerStyle
    property bool ambientAutoActive: false
    property bool ambientManualPinned: false
    // Set when the user leaves the visualizer by keyboard, so it doesn't pop straight back
    // while the pointer is still outside the window. Cleared when the pointer re-enters.
    property bool ambientSnoozed: false

    function dismissAmbient() {
        ambientManualPinned = false
        ambientAutoActive = false
        ambientSnoozed = true
    }
    readonly property bool ambientActive: (ambientManualPinned || ambientAutoActive)
                                          && !win.typing && !win.miniMode && !helpPopup.opened
    readonly property bool balamKeyboardActive: win.ambientActive && (((win.visualizerStyle % 9) + 9) % 9) === 8
    readonly property bool visualizerAnimating: backend.playing
                                                && (win.ambientActive
                                                    || (!win.miniMode && win.effectiveDrawerOpen && win.drawerTab === 0))
    onVisualizerAnimatingChanged: backend.setVisualizerActive(visualizerAnimating)
    Component.onCompleted: backend.setVisualizerActive(visualizerAnimating)

    function toggleDrawer() {
        if (narrowWindow) {
            if (effectiveDrawerOpen) {
                drawerManualInNarrow = false
            } else {
                drawerOpen = true
                drawerManualInNarrow = true
            }
        } else {
            drawerOpen = !drawerOpen
        }
    }

    function openDrawerTab(tab) {
        drawerOpen = true
        if (narrowWindow)
            drawerManualInNarrow = true
        drawerTab = tab
    }
    property var pendingTrackForPlaylist: null
    property var pendingPrefetchTrack: null

    readonly property bool typing: searchField.activeFocus || serviceDialog.opened
                                || playlistDialog.opened || addToPlaylistPopup.opened

    function serviceColor(svc) {
        if (svc === "local") return theme.colors.blue || theme.accent
        if (svc === "jellyfin") return theme.colors.magenta || theme.accent
        if (svc === "plex") return theme.colors.yellow || theme.accent
        if (svc === "navidrome") return theme.colors.cyan || theme.accent
        if (svc === "spotify") return theme.colors.green || theme.accent
        if (svc === "ytm") return theme.colors.red || theme.accent
        if (svc === "soundcloud") return theme.colors.orange || theme.accent
        return theme.accent
    }

    function serviceLabel(svc) {
        if (svc === "local") return qsTr("Local")
        if (svc === "jellyfin") return "Jellyfin"
        if (svc === "plex") return "Plex"
        if (svc === "navidrome") return "Navidrome"
        if (svc === "spotify") return "Spotify"
        if (svc === "ytm") return "YouTube Music"
        if (svc === "soundcloud") return "SoundCloud"
        return qsTr("All Music")
    }

    function isRealCodec(fmt) {
        if (!fmt) return false
        const f = String(fmt).toUpperCase()
        return f !== "YTM" && f !== "SPOTIFY" && f !== "STREAM" && f !== "AUDIO"
    }

    function showServiceColumn() {
        return backend.activeService === "all" || backend.activePlaylistId !== ""
    }
    function activeServiceObject() {
        for (let i = 0; i < backend.services.length; ++i) {
            if (backend.services[i].service === backend.activeService)
                return backend.services[i]
        }
        return null
    }

    function moveTrackCursor(delta) {
        if (trackList.count === 0)
            return
        let next = trackList.currentIndex
        if (next < 0)
            next = delta > 0 ? 0 : trackList.count - 1
        else
            next = Math.max(0, Math.min(trackList.count - 1, next + delta))
        trackList.scrollVelocity = 0
        trackList.currentIndex = next
        trackList.positionViewAtIndex(next, ListView.Contain)
        if (next >= 0 && next < backend.tracks.length)
            schedulePrefetch(backend.tracks[next])
    }

    function schedulePrefetch(track) {
        if (!track || track.service !== "ytm")
            return
        pendingPrefetchTrack = track
        prefetchTimer.restart()
    }

    Timer {
        id: prefetchTimer
        interval: 220
        onTriggered: {
            if (win.pendingPrefetchTrack)
                backend.prefetchTrack(win.pendingPrefetchTrack)
        }
    }

    Timer {
        id: ambientIdleTimer
        interval: 800
        running: !windowHover.hovered && backend.hasTrack && !win.typing && !win.miniMode
                 && !helpPopup.opened && !win.ambientAutoActive && !win.ambientSnoozed
        onTriggered: win.ambientAutoActive = true
    }

    // Optional auto-cycle mode while in idle visualizer (toggled via bar plugin, CLI, or Alt+V).
    Timer {
        id: visualizerAutoCycleTimer
        interval: 28000
        repeat: true
        running: win.ambientActive && backend.visualizerAutoCycle
        onTriggered: backend.cycleVisualizer(1)
    }

    // cliamp-compatible keyboard shortcuts (single-key bindings pause while typing).
    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: backend.togglePlay() }
    Shortcut { sequence: "s"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.stop() }
    Shortcut { sequence: ">"; enabled: !win.typing; onActivated: backend.nextTrack() }
    Shortcut { sequence: "."; enabled: !win.typing; onActivated: backend.nextTrack() }
    Shortcut { sequence: "<"; enabled: !win.typing; onActivated: backend.prevTrack() }
    Shortcut { sequence: ","; enabled: !win.typing; onActivated: backend.prevTrack() }
    Shortcut { sequence: "Left"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.seekRelativeMs(-5000) }
    Shortcut { sequence: "Right"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.seekRelativeMs(5000) }
    Shortcut { sequence: "Shift+Left"; enabled: !win.typing; onActivated: backend.seekRelativeMs(-30000) }
    Shortcut { sequence: "Shift+Right"; enabled: !win.typing; onActivated: backend.seekRelativeMs(30000) }
    Shortcut { sequence: "+"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.adjustVolume(0.05) }
    Shortcut { sequence: "="; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.adjustVolume(0.05) }
    Shortcut { sequence: "-"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.adjustVolume(-0.05) }
    Shortcut { sequence: "m"; enabled: !win.typing; onActivated: backend.toggleMute() }
    Shortcut { sequence: "z"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.toggleShuffle() }
    Shortcut { sequence: "r"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.cycleRepeat() }

    // Vim & arrow track list navigation
    Shortcut { sequence: "j"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(1) } }
    Shortcut { sequence: "Down"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(1) } }
    Shortcut { sequence: "k"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(-1) } }
    Shortcut { sequence: "Up"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(-1) } }
    Shortcut { sequence: "g"; enabled: !win.typing && trackList.count > 0; onActivated: { if (win.ambientActive) win.dismissAmbient(); trackList.scrollVelocity = 0; trackList.currentIndex = 0; trackList.positionViewAtBeginning() } }
    Shortcut { sequence: "Home"; enabled: !win.typing && trackList.count > 0; onActivated: { if (win.ambientActive) win.dismissAmbient(); trackList.scrollVelocity = 0; trackList.currentIndex = 0; trackList.positionViewAtBeginning() } }
    Shortcut { sequence: "Shift+G"; enabled: !win.typing && trackList.count > 0; onActivated: { if (win.ambientActive) win.dismissAmbient(); trackList.scrollVelocity = 0; trackList.currentIndex = trackList.count - 1; trackList.positionViewAtEnd() } }
    Shortcut { sequence: "End"; enabled: !win.typing && trackList.count > 0; onActivated: { if (win.ambientActive) win.dismissAmbient(); trackList.scrollVelocity = 0; trackList.currentIndex = trackList.count - 1; trackList.positionViewAtEnd() } }
    Shortcut { sequence: "PgDown"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(10) } }
    Shortcut { sequence: "Ctrl+D"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(10) } }
    Shortcut { sequence: "PgUp"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(-10) } }
    Shortcut { sequence: "Ctrl+U"; enabled: !win.typing; onActivated: { if (win.ambientActive) win.dismissAmbient(); win.moveTrackCursor(-10) } }
    Shortcut { sequence: "Return"; enabled: !win.typing && !win.ambientActive && trackList.currentIndex >= 0; onActivated: backend.playTrackIndex(trackList.currentIndex) }
    Shortcut { sequence: "Enter"; enabled: !win.typing && !win.ambientActive && trackList.currentIndex >= 0; onActivated: backend.playTrackIndex(trackList.currentIndex) }
    Shortcut { sequence: "/"; enabled: !win.typing && !win.miniMode; onActivated: { win.ambientManualPinned = false; win.ambientAutoActive = false; searchField.forceActiveFocus() } }
    Shortcut { sequence: "Ctrl+F"; enabled: !win.miniMode; onActivated: { win.ambientManualPinned = false; win.ambientAutoActive = false; searchField.forceActiveFocus() } }

    // Playlist, queue, EQ, lyrics, visualizer (cliamp parity)
    Shortcut { sequence: "a"; enabled: !win.typing && trackList.currentIndex >= 0 && trackList.currentIndex < backend.tracks.length; onActivated: backend.enqueueTrack(backend.tracks[trackList.currentIndex]) }
    Shortcut { sequence: "Shift+A"; enabled: !win.typing; onActivated: win.openDrawerTab(3) }
    Shortcut { sequence: "w"; enabled: !win.typing && trackList.currentIndex >= 0 && trackList.currentIndex < backend.tracks.length; onActivated: { win.pendingTrackForPlaylist = backend.tracks[trackList.currentIndex]; addToPlaylistPopup.open() } }
    Shortcut { sequence: "x"; enabled: !win.typing && !win.balamKeyboardActive && backend.activePlaylistId !== "" && trackList.currentIndex >= 0; onActivated: backend.removeTrackFromPlaylist(backend.activePlaylistId, trackList.currentIndex) }
    Shortcut { sequence: "o"; enabled: !win.typing && !win.balamKeyboardActive; onActivated: backend.chooseLocalFolder() }
    Shortcut { sequence: "e"; enabled: !win.typing; onActivated: { win.openDrawerTab(2); backend.cycleEqPreset(1) } }
    Shortcut { sequence: "Alt+E"; enabled: !win.typing; onActivated: { win.openDrawerTab(2); backend.cycleEqPreset(-1) } }
    Shortcut { sequence: "y"; enabled: !win.typing; onActivated: { if (win.effectiveDrawerOpen && win.drawerTab === 1) win.drawerTab = 0; else win.openDrawerTab(1) } }
    Shortcut { sequence: "v"; enabled: !win.typing; onActivated: backend.cycleVisualizer(1) }
    Shortcut { sequence: "Alt+V"; enabled: !win.typing; onActivated: backend.toggleVisualizerAutoCycle() }
    Shortcut { sequence: "Shift+V"; enabled: !win.typing; onActivated: { win.ambientManualPinned = !win.ambientManualPinned; if (!win.ambientManualPinned) win.ambientAutoActive = false } }
    Shortcut { sequence: "1"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(0) }
    Shortcut { sequence: "2"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(1) }
    Shortcut { sequence: "3"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(2) }
    Shortcut { sequence: "4"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(3) }
    Shortcut { sequence: "5"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(4) }
    Shortcut { sequence: "6"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(5) }
    Shortcut { sequence: "7"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(6) }
    Shortcut { sequence: "8"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(7) }
    Shortcut { sequence: "9"; enabled: win.ambientActive; onActivated: backend.setVisualizerStyle(8) }
    Shortcut { sequence: "Ctrl+B"; onActivated: win.toggleDrawer() }
    Shortcut { sequence: "Ctrl+M"; onActivated: win.miniMode = !win.miniMode }

    // Provider quick-switches (Shift+letter, matching cliamp)
    Shortcut { sequence: "Shift+L"; enabled: !win.typing; onActivated: backend.selectService("local") }
    Shortcut { sequence: "Shift+P"; enabled: !win.typing; onActivated: backend.selectService("plex") }
    Shortcut { sequence: "Shift+J"; enabled: !win.typing; onActivated: backend.selectService("jellyfin") }
    Shortcut { sequence: "Shift+Y"; enabled: !win.typing; onActivated: backend.selectService("ytm") }
    Shortcut { sequence: "Shift+S"; enabled: !win.typing; onActivated: backend.selectService("spotify") }
    Shortcut { sequence: "Shift+C"; enabled: !win.typing; onActivated: backend.selectService("soundcloud") }
    Shortcut { sequence: "Shift+N"; enabled: !win.typing; onActivated: backend.selectService("navidrome") }
    Shortcut { sequence: "b"; enabled: !win.typing; onActivated: { win.ambientManualPinned = false; win.ambientAutoActive = false; backend.selectService("all") } }
    Shortcut { sequence: "Escape"; enabled: !win.typing; onActivated: {
        if (win.ambientActive) { win.dismissAmbient() }
        else if (helpPopup.opened) { helpPopup.close() }
        else if (backend.browseKind !== "") { backend.backToSearchResults() }
        else if (backend.searchQuery !== "") { searchField.text = ""; backend.setSearchQuery("") }
        else if (backend.activePlaylistId !== "" || backend.activeService !== "all") { backend.selectService("all") }
    } }

    // Help & quit
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }
    Shortcut { sequence: "Ctrl+K"; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }
    Shortcut { sequence: "F1"; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "q"; enabled: !win.typing; onActivated: {
        if (win.ambientActive) { win.dismissAmbient() }
        else if (helpPopup.opened) { helpPopup.close() }
        else { Qt.quit() }
    } }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        TapHandler {
            acceptedButtons: Qt.AllButtons
            gesturePolicy: TapHandler.ReleaseWithinBounds
            onTapped: function(eventPoint) {
                const p = searchField.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                if (!searchField.contains(p))
                    searchField.focus = false
            }
        }

        HoverHandler {
            id: windowHover
            onHoveredChanged: {
                if (hovered) {
                    win.ambientAutoActive = false
                    win.ambientSnoozed = false
                }
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Main workspace (hidden cleanly in Mini Mode)
            RowLayout {
                visible: !win.miniMode
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // ------------------------------------------------------------
                // Left Navigation Rail: Unified Scrollable Sources + Playlists
                // ------------------------------------------------------------
                Rectangle {
                    visible: win.effectiveSidebarOpen
                    Layout.preferredWidth: win.width < 760 ? 156 : win.width < 980 ? 184 : 226
                    Layout.fillHeight: true
                    color: theme.colors.darker_background || theme.background

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.leftMargin: win.shortWindow ? 8 : 10
                        anchors.rightMargin: win.shortWindow ? 8 : 10
                        anchors.topMargin: win.shortWindow ? 8 : 10
                        anchors.bottomMargin: 4
                        spacing: 6

                        // Pinned app wordmark + busy indicator
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8

                            Rectangle {
                                implicitWidth: 10
                                implicitHeight: 10
                                radius: 5
                                color: theme.accent
                            }

                            Label {
                                text: "OMAMP"
                                font.pixelSize: 13
                                font.bold: true
                                font.letterSpacing: 1.4
                            }

                            Item { Layout.fillWidth: true }

                            Label {
                                visible: backend.busy
                                text: qsTr("Loading")
                                font.pixelSize: 11
                                color: theme.accent
                            }
                        }

                        // Single unified scrollable block for SOURCES + PLAYLISTS
                        Flickable {
                            id: sidebarScroll
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            contentWidth: width
                            contentHeight: sidebarCol.implicitHeight + 12
                            boundsBehavior: Flickable.StopAtBounds
                            pixelAligned: true
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            property real scrollVelocity: 0
                            function clampY(y) {
                                const maxY = Math.max(0, contentHeight - height)
                                return Math.max(0, Math.min(maxY, y))
                            }
                            FrameAnimation {
                                running: Math.abs(sidebarScroll.scrollVelocity) > 10
                                onTriggered: {
                                    const dt = Math.min(0.05, frameTime)
                                    const nextY = sidebarScroll.contentY - sidebarScroll.scrollVelocity * dt
                                    const clamped = sidebarScroll.clampY(nextY)
                                    sidebarScroll.contentY = clamped
                                    if (clamped !== nextY) sidebarScroll.scrollVelocity = 0
                                    else sidebarScroll.scrollVelocity *= Math.pow(0.86, dt * 60)
                                }
                            }
                            WheelHandler {
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                onWheel: function(event) {
                                    if (event.pixelDelta.y !== 0) {
                                        const step = event.pixelDelta.y * 1.6
                                        sidebarScroll.contentY = sidebarScroll.clampY(sidebarScroll.contentY - step)
                                        sidebarScroll.scrollVelocity = Math.max(-3500, Math.min(3500, step * 24))
                                    } else if (event.angleDelta.y !== 0) {
                                        const boost = event.angleDelta.y * 10
                                        sidebarScroll.scrollVelocity = Math.max(-4500, Math.min(4500, sidebarScroll.scrollVelocity * 0.55 + boost))
                                    }
                                    event.accepted = true
                                }
                            }

                            ColumnLayout {
                                id: sidebarCol
                                width: sidebarScroll.width
                                spacing: 4

                                // Sources heading
                                Label {
                                    text: qsTr("SOURCES")
                                    font.pixelSize: 10
                                    font.bold: true
                                    font.letterSpacing: 1.0
                                    color: theme.colors.muted || theme.foreground
                                    Layout.topMargin: 4
                                }

                                // All Music item
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 32
                                    radius: Math.min(4, theme.radius)
                                    color: (backend.activeService === "all" && backend.activePlaylistId === "")
                                           ? theme.colors.selection : "transparent"

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        spacing: 8

                                        Rectangle {
                                            implicitWidth: 7
                                            implicitHeight: 7
                                            radius: 4
                                            color: theme.accent
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("All Music")
                                            font.pixelSize: 13
                                            elide: Text.ElideRight
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: backend.selectService("all")
                                    }
                                }

                                // Service list (all 7 services)
                                Repeater {
                                    model: backend.services
                                    delegate: Rectangle {
                                        required property var modelData
                                        readonly property bool selected: backend.activeService === modelData.service
                                                                         && backend.activePlaylistId === ""
                                        Layout.fillWidth: true
                                        implicitHeight: 32
                                        radius: Math.min(4, theme.radius)
                                        color: selected ? theme.colors.selection : "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 8
                                            spacing: 8

                                            Rectangle {
                                                implicitWidth: 7
                                                implicitHeight: 7
                                                radius: 4
                                                color: modelData.connected
                                                       ? win.serviceColor(modelData.service)
                                                       : (theme.colors.muted || theme.foreground)
                                                opacity: modelData.connected ? 1.0 : 0.45
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                textFormat: Text.PlainText
                                                text: win.serviceLabel(modelData.service)
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }

                                            Label {
                                                visible: modelData.track_count > 0
                                                textFormat: Text.PlainText
                                                text: String(modelData.track_count)
                                                font.pixelSize: 11
                                                color: theme.colors.muted || theme.foreground
                                            }

                                            Rectangle {
                                                implicitWidth: 22
                                                implicitHeight: 22
                                                radius: Math.min(4, theme.radius)
                                                color: cfgHover.hovered ? theme.colors.selection : "transparent"

                                                HoverHandler { id: cfgHover }

                                                IconGlyph {
                                                    anchors.centerIn: parent
                                                    name: modelData.connected ? "settings" : "plus"
                                                    size: 13
                                                    color: theme.colors.dark_foreground || theme.foreground
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: serviceDialog.openFor(modelData.service, win.serviceLabel(modelData.service))
                                                }
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            anchors.rightMargin: 32
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: backend.selectService(modelData.service)
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 6
                                    Layout.bottomMargin: 4
                                    implicitHeight: 1
                                    color: theme.colors.selection
                                }

                                // Mixed Playlists header
                                RowLayout {
                                    Layout.fillWidth: true

                                    Label {
                                        text: qsTr("PLAYLISTS")
                                        font.pixelSize: 10
                                        font.bold: true
                                        font.letterSpacing: 1.0
                                        color: theme.colors.muted || theme.foreground
                                    }

                                    Item { Layout.fillWidth: true }

                                    Rectangle {
                                        objectName: "newPlaylistButton"
                                        implicitWidth: 22
                                        implicitHeight: 22
                                        radius: Math.min(4, theme.radius)
                                        color: plAddHover.hovered ? theme.colors.selection : "transparent"

                                        HoverHandler { id: plAddHover }

                                        IconGlyph {
                                            anchors.centerIn: parent
                                            name: "plus"
                                            size: 14
                                            color: theme.colors.dark_foreground || theme.foreground
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: playlistDialog.open()
                                        }
                                    }
                                }

                                Repeater {
                                    model: backend.playlists
                                    delegate: Rectangle {
                                        required property var modelData
                                        readonly property bool selected: backend.activePlaylistId === modelData.id
                                        Layout.fillWidth: true
                                        implicitHeight: 32
                                        radius: Math.min(4, theme.radius)
                                        color: selected ? theme.colors.selection : "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 10
                                            anchors.rightMargin: 8
                                            spacing: 6

                                            Label {
                                                Layout.fillWidth: true
                                                textFormat: Text.PlainText
                                                text: modelData.name
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }

                                            Label {
                                                visible: modelData.track_count > 0
                                                textFormat: Text.PlainText
                                                text: String(modelData.track_count)
                                                font.pixelSize: 11
                                                color: theme.colors.muted || theme.foreground
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: backend.openPlaylist(modelData.id)
                                        }
                                    }
                                }

                                Label {
                                    visible: backend.playlists.length === 0
                                    Layout.fillWidth: true
                                    Layout.topMargin: 8
                                    horizontalAlignment: Text.AlignHCenter
                                    text: qsTr("No playlists yet")
                                    font.pixelSize: 12
                                    color: theme.colors.muted || theme.foreground
                                }
                            }
                        }
                    }
                }

                // Vertical hairline divider
                Rectangle {
                    visible: win.effectiveSidebarOpen
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: theme.colors.selection
                }

                // ------------------------------------------------------------
                // Center Library / Track List Pane
                // ------------------------------------------------------------
                ColumnLayout {
                    id: middlePane
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 0

                    readonly property bool hasServiceActions: backend.activeService !== "all" && backend.activePlaylistId === ""
                    readonly property bool stackedToolbar: middlePane.width < (hasServiceActions ? 620 : 540)

                    // Top toolbar: title + search + actions + drawer toggle (stacks cleanly on narrow tiles)
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: middlePane.stackedToolbar ? Math.max(96, toolbarCol.implicitHeight + 16) : 56
                        color: theme.background

                        ColumnLayout {
                            id: toolbarCol
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            anchors.topMargin: middlePane.stackedToolbar ? 8 : 0
                            anchors.bottomMargin: middlePane.stackedToolbar ? 8 : 0
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.fillHeight: !middlePane.stackedToolbar
                                spacing: 8

                                // Compact sidebar toggle button when window is ultra-narrow (< 600px)
                                Rectangle {
                                    visible: win.ultraNarrow
                                    implicitWidth: 28
                                    implicitHeight: 28
                                    radius: Math.min(4, theme.radius)
                                    color: sideToggleHover.hovered ? theme.colors.selection : "transparent"

                                    HoverHandler { id: sideToggleHover }

                                    Label {
                                        anchors.centerIn: parent
                                        text: "☰"
                                        font.pixelSize: 13
                                        color: theme.foreground
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: win.sidebarManualInNarrow = !win.sidebarManualInNarrow
                                    }
                                }

                                Label {
                                    objectName: "viewHeading"
                                    Layout.maximumWidth: middlePane.stackedToolbar
                                                         ? Math.max(120, middlePane.width * 0.45)
                                                         : Math.max(110, middlePane.width * 0.30)
                                    textFormat: Text.PlainText
                                    text: {
                                        if (backend.activePlaylistId !== "") {
                                            for (let i = 0; i < backend.playlists.length; ++i) {
                                                if (backend.playlists[i].id === backend.activePlaylistId)
                                                    return backend.playlists[i].name
                                            }
                                        }
                                        return win.serviceLabel(backend.activeService)
                                    }
                                    font.pixelSize: middlePane.width < 460 ? 15 : 18
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    visible: middlePane.width >= 380
                                    textFormat: Text.PlainText
                                    text: qsTr("%Ln tracks", "", backend.tracks.length)
                                    font.pixelSize: 12
                                    color: theme.colors.muted || theme.foreground
                                }

                                Item {
                                    visible: middlePane.stackedToolbar
                                    Layout.fillWidth: true
                                }

                                // Inline search box when middle pane is wide enough (>= 520px)
                                Item {
                                    id: inlineSearchHost
                                    visible: !middlePane.stackedToolbar
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 160
                                    Layout.maximumWidth: 340
                                    Layout.preferredHeight: 34
                                }

                                Button {
                                    visible: backend.searchQuery.trim() !== ""
                                    text: qsTr("Search")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    onClicked: { win.searchTab = 0; backend.runRemoteSearch() }
                                }

                                Button {
                                    readonly property var svcObj: win.activeServiceObject()
                                    readonly property bool svcConnected: !!svcObj && !!svcObj.connected
                                    visible: backend.activeService !== "all" && backend.activePlaylistId === ""
                                             && (backend.activeService === "local" || !svcConnected)
                                    text: backend.activeService === "local" ? qsTr("Add folder") : qsTr("Connect")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    onClicked: serviceDialog.openFor(backend.activeService, win.serviceLabel(backend.activeService))
                                }

                                Button {
                                    readonly property var svcObj: win.activeServiceObject()
                                    readonly property bool svcConnected: !!svcObj && !!svcObj.connected
                                    visible: backend.activeService !== "all" && backend.activePlaylistId === ""
                                             && backend.activeService !== "soundcloud" && middlePane.width >= 440
                                             && (backend.activeService === "local" || svcConnected)
                                    text: qsTr("Refresh")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    onClicked: backend.syncService(backend.activeService)
                                }

                                Button {
                                    visible: backend.activePlaylistId !== ""
                                    text: qsTr("Delete")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    onClicked: backend.deletePlaylist(backend.activePlaylistId)
                                }

                                // Drawer toggle
                                Button {
                                    text: win.effectiveDrawerOpen ? qsTr("Hide panel") : qsTr("Panel")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    onClicked: win.toggleDrawer()
                                }
                            }

                            // Second full-width search row when middle pane is narrow (< 520px)
                            Item {
                                id: stackedSearchHost
                                visible: middlePane.stackedToolbar
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                            }
                        }

                        // Single flat Omarchy search box reparented smoothly between inline and stacked hosts
                        Rectangle {
                            parent: middlePane.stackedToolbar ? stackedSearchHost : inlineSearchHost
                            anchors.fill: parent
                            radius: Math.min(4, theme.radius)
                            color: theme.colors.darker_background || theme.background
                            border.color: searchField.activeFocus ? theme.accent : theme.colors.selection
                            border.width: 1
                            clip: true

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 6
                                spacing: 6

                                Item {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    clip: true

                                    TextInput {
                                        id: searchField
                                        objectName: "searchField"
                                        anchors.fill: parent
                                        verticalAlignment: TextInput.AlignVCenter
                                        color: theme.foreground
                                        selectionColor: theme.colors.selection
                                        selectedTextColor: theme.foreground
                                        font.pixelSize: 13
                                        clip: true
                                        text: backend.searchQuery
                                        onTextEdited: { win.searchTab = 0; backend.setSearchQuery(text) }
                                        onAccepted: { win.searchTab = 0; backend.runRemoteSearch(); focus = false }
                                        Keys.onEscapePressed: focus = false
                                    }

                                    Label {
                                        anchors.fill: parent
                                        verticalAlignment: Text.AlignVCenter
                                        visible: searchField.text.length === 0
                                        text: qsTr("Search songs, artists, albums, playlists...")
                                        font.pixelSize: 13
                                        color: theme.colors.muted || theme.foreground
                                        elide: Text.ElideRight
                                    }
                                }

                                Rectangle {
                                    visible: searchField.text.length > 0
                                    implicitWidth: 20
                                    implicitHeight: 20
                                    radius: Math.min(4, theme.radius)
                                    color: clearSearchHover.hovered ? theme.colors.selection : "transparent"

                                    HoverHandler { id: clearSearchHover }

                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: "close"
                                        size: 11
                                        color: theme.colors.muted || theme.foreground
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            searchField.text = ""
                                            backend.setSearchQuery("")
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: theme.colors.selection
                    }

                    // Slim indeterminate activity bar while searching, syncing, or loading a playlist
                    ProgressBar {
                        visible: backend.busy
                        Layout.fillWidth: true
                        implicitHeight: 3
                        indeterminate: true
                    }

                    // Visible error banner whenever a connection or playback error occurs
                    Rectangle {
                        visible: backend.lastError !== ""
                        Layout.fillWidth: true
                        implicitHeight: mainErrRow.implicitHeight + 12
                        color: theme.colors.darker_background || theme.background

                        RowLayout {
                            id: mainErrRow
                            anchors.fill: parent
                            anchors.leftMargin: 16
                            anchors.rightMargin: 12
                            anchors.topMargin: 6
                            anchors.bottomMargin: 6
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: theme.colors.red || theme.accent
                                textFormat: Text.PlainText
                                text: backend.lastError
                            }

                            Button {
                                text: qsTr("Dismiss")
                                flat: true
                                Material.roundedScale: theme.radius
                                onClicked: backend.clearError()
                            }
                        }
                    }

                    // Artist / Album drill-down header (visible when viewing a searched artist or album)
                    Rectangle {
                        visible: backend.browseKind !== ""
                        Layout.fillWidth: true
                        implicitHeight: 72
                        color: theme.colors.darker_background || theme.background

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12

                            Rectangle {
                                implicitWidth: backLbl.implicitWidth + 16
                                implicitHeight: 28
                                radius: Math.min(4, theme.radius)
                                color: backHover.hovered ? theme.colors.selection : "transparent"
                                border.color: theme.colors.selection
                                border.width: 1

                                HoverHandler { id: backHover }

                                Label {
                                    id: backLbl
                                    anchors.centerIn: parent
                                    text: "← " + qsTr("Back")
                                    font.pixelSize: 12
                                    color: theme.foreground
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.backToSearchResults()
                                }
                            }

                            Rectangle {
                                visible: backend.browseArtUrl !== ""
                                implicitWidth: 48
                                implicitHeight: 48
                                radius: backend.browseKind === "artist" ? 24 : Math.min(4, theme.radius)
                                color: theme.colors.lighter_background || theme.background
                                border.color: theme.colors.selection
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    source: backend.browseArtUrl
                                    fillMode: Image.PreserveAspectCrop
                                    smooth: true
                                    mipmap: true
                                    sourceSize: Qt.size(128, 128)
                                    asynchronous: true
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                Label {
                                    Layout.fillWidth: true
                                    textFormat: Text.PlainText
                                    text: backend.browseTitle
                                    font.pixelSize: 15
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Label {
                                    Layout.fillWidth: true
                                    visible: backend.browseSubtitle !== ""
                                    textFormat: Text.PlainText
                                    text: backend.browseSubtitle
                                    font.pixelSize: 11
                                    color: theme.colors.muted || theme.foreground
                                    elide: Text.ElideRight
                                }
                            }

                            // When viewing an Artist with discography albums, toggle between Songs and Albums
                            RowLayout {
                                visible: backend.browseKind === "artist" && backend.browseAlbums.length > 0
                                spacing: 4

                                Repeater {
                                    model: [
                                        { idx: 0, label: qsTr("Songs") + " (" + backend.tracks.length + ")" },
                                        { idx: 1, label: qsTr("Albums") + " (" + backend.browseAlbums.length + ")" }
                                    ]
                                    delegate: Rectangle {
                                        required property var modelData
                                        readonly property bool active: win.artistBrowseTab === modelData.idx
                                        implicitWidth: abLbl.implicitWidth + 16
                                        implicitHeight: 28
                                        radius: Math.min(4, theme.radius)
                                        color: active ? theme.accent : (abHover.hovered ? theme.colors.selection : "transparent")
                                        border.color: active ? theme.accent : theme.colors.selection
                                        border.width: 1

                                        HoverHandler { id: abHover }

                                        Label {
                                            id: abLbl
                                            anchors.centerIn: parent
                                            textFormat: Text.PlainText
                                            text: modelData.label
                                            font.pixelSize: 11
                                            font.bold: active
                                            color: active ? theme.accentForeground : theme.foreground
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: win.artistBrowseTab = modelData.idx
                                        }
                                    }
                                }
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: theme.colors.selection
                        }
                    }

                    // Search scope tabs (Songs / Artists / Albums / Playlists) shown when remote search returns extra buckets
                    Rectangle {
                        visible: backend.browseKind === ""
                                 && (backend.searchArtists.length > 0 || backend.searchAlbums.length > 0 || backend.searchPlaylists.length > 0)
                        Layout.fillWidth: true
                        implicitHeight: 40
                        color: theme.colors.darker_background || theme.background

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 6

                            Repeater {
                                model: {
                                    const tabs = [{ idx: 0, label: qsTr("Songs") + " (" + backend.tracks.length + ")" }]
                                    if (backend.searchArtists.length > 0)
                                        tabs.push({ idx: 1, label: qsTr("Artists") + " (" + backend.searchArtists.length + ")" })
                                    if (backend.searchAlbums.length > 0)
                                        tabs.push({ idx: 2, label: qsTr("Albums") + " (" + backend.searchAlbums.length + ")" })
                                    if (backend.searchPlaylists.length > 0)
                                        tabs.push({ idx: 3, label: qsTr("Playlists") + " (" + backend.searchPlaylists.length + ")" })
                                    return tabs
                                }
                                delegate: Rectangle {
                                    required property var modelData
                                    readonly property bool active: win.searchTab === modelData.idx
                                    implicitWidth: stLbl.implicitWidth + 18
                                    implicitHeight: 26
                                    radius: Math.min(4, theme.radius)
                                    color: active ? theme.accent : (stHover.hovered ? theme.colors.selection : "transparent")
                                    border.color: active ? theme.accent : theme.colors.selection
                                    border.width: 1

                                    HoverHandler { id: stHover }

                                    Label {
                                        id: stLbl
                                        anchors.centerIn: parent
                                        textFormat: Text.PlainText
                                        text: modelData.label
                                        font.pixelSize: 11
                                        font.bold: active
                                        color: active ? theme.accentForeground : theme.foreground
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: win.searchTab = modelData.idx
                                    }
                                }
                            }

                            Item { Layout.fillWidth: true }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            color: theme.colors.selection
                        }
                    }

                    // Track list, Artist/Album results list, or empty state
                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        readonly property bool showingCards: (backend.browseKind === ""
                                                              && ((win.searchTab === 1 && backend.searchArtists.length > 0)
                                                                  || (win.searchTab === 2 && backend.searchAlbums.length > 0)
                                                                  || (win.searchTab === 3 && backend.searchPlaylists.length > 0)))
                                                             || (backend.browseKind === "artist" && win.artistBrowseTab === 1 && backend.browseAlbums.length > 0)

                        ListView {
                            id: browseCardList
                            visible: parent.showingCards
                            anchors.fill: parent
                            anchors.margins: 8
                            clip: true
                            spacing: 4
                            boundsBehavior: Flickable.StopAtBounds
                            pixelAligned: true
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                            model: {
                                if (backend.browseKind === "artist" && win.artistBrowseTab === 1)
                                    return backend.browseAlbums
                                if (win.searchTab === 1)
                                    return backend.searchArtists
                                if (win.searchTab === 2)
                                    return backend.searchAlbums
                                if (win.searchTab === 3)
                                    return backend.searchPlaylists
                                return []
                            }

                            delegate: Rectangle {
                                required property var modelData
                                width: ListView.view.width
                                height: 60
                                radius: Math.min(4, theme.radius)
                                color: cardHover.hovered ? (theme.colors.lighter_background || theme.background) : "transparent"

                                HoverHandler { id: cardHover }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 12
                                    spacing: 12

                                    Rectangle {
                                        implicitWidth: 46
                                        implicitHeight: 46
                                        radius: modelData.kind === "artist" ? 23 : Math.min(4, theme.radius)
                                        color: theme.colors.darker_background || theme.background
                                        border.color: theme.colors.selection
                                        clip: true

                                        Image {
                                            anchors.fill: parent
                                            source: modelData.art_url || ""
                                            fillMode: Image.PreserveAspectCrop
                                            smooth: true
                                            mipmap: true
                                            sourceSize: Qt.size(128, 128)
                                            asynchronous: true
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        Label {
                                            Layout.fillWidth: true
                                            textFormat: Text.PlainText
                                            text: modelData.title || ""
                                            font.pixelSize: 13
                                            font.bold: true
                                            elide: Text.ElideRight
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            textFormat: Text.PlainText
                                            text: modelData.subtitle || ""
                                            font.pixelSize: 11
                                            color: theme.colors.dark_foreground || theme.foreground
                                            elide: Text.ElideRight
                                        }
                                    }

                                    Label {
                                        text: "›"
                                        font.pixelSize: 18
                                        color: theme.colors.muted || theme.foreground
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        win.artistBrowseTab = 0
                                        backend.openRemoteBrowse(modelData.kind || "album",
                                                                 modelData.browse_id || "",
                                                                 modelData.title || "",
                                                                 modelData.art_url || "",
                                                                 modelData.service || "")
                                    }
                                }
                            }
                        }

                        ListView {
                            id: trackList
                            visible: !parent.showingCards
                            objectName: "trackList"
                            anchors.fill: parent
                            anchors.margins: 8
                            clip: true
                            model: backend.tracks
                            spacing: 2
                            boundsBehavior: Flickable.StopAtBounds
                            pixelAligned: true
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            property real scrollVelocity: 0

                            function clampY(y) {
                                const maxY = Math.max(0, contentHeight - height)
                                return Math.max(0, Math.min(maxY, y))
                            }

                            // 60fps inertial glide that runs ONLY while momentum is active (0 CPU idle).
                            FrameAnimation {
                                running: Math.abs(trackList.scrollVelocity) > 10
                                onTriggered: {
                                    const dt = Math.min(0.05, frameTime)
                                    const nextY = trackList.contentY - trackList.scrollVelocity * dt
                                    const clamped = trackList.clampY(nextY)
                                    trackList.contentY = clamped
                                    if (clamped !== nextY) {
                                        trackList.scrollVelocity = 0
                                    } else {
                                        trackList.scrollVelocity *= Math.pow(0.86, dt * 60)
                                    }
                                }
                            }

                            WheelHandler {
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                onWheel: function(event) {
                                    if (event.pixelDelta.y !== 0) {
                                        // Smooth 1:1 touchpad response + natural glide inertia
                                        const step = event.pixelDelta.y * 1.8
                                        trackList.contentY = trackList.clampY(trackList.contentY - step)
                                        trackList.scrollVelocity = Math.max(-4500, Math.min(4500, step * 28))
                                    } else if (event.angleDelta.y !== 0) {
                                        // Crisp mouse wheel acceleration with momentum
                                        const boost = event.angleDelta.y * 12
                                        trackList.scrollVelocity = Math.max(-5500, Math.min(5500, trackList.scrollVelocity * 0.55 + boost))
                                    }
                                    event.accepted = true
                                }
                            }

                            delegate: Rectangle {
                                required property int index
                                required property var modelData
                                readonly property bool isCurrent: backend.trackId === modelData.id
                                readonly property bool isCursor: ListView.isCurrentItem
                                width: ListView.view.width
                                height: 48
                                radius: Math.min(4, theme.radius)
                                color: isCurrent ? theme.colors.selection
                                     : (isCursor || rowHover.hovered) ? (theme.colors.lighter_background || theme.background)
                                     : "transparent"

                                // Keyboard cursor marker (j / k / arrows move this)
                                Rectangle {
                                    visible: isCursor
                                    anchors.left: parent.left
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 3
                                    height: parent.height - 14
                                    radius: 1
                                    color: theme.accent
                                }

                                HoverHandler { id: rowHover }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 10
                                    spacing: 10

                                    // Track number or crisp 3-bar active indicator
                                    Item {
                                        Layout.preferredWidth: 24
                                        Layout.preferredHeight: 20

                                        IconGlyph {
                                            anchors.centerIn: parent
                                            visible: isCurrent
                                            name: backend.playing ? "playing-bars" : "paused-bars"
                                            size: 14
                                            color: backend.playing ? theme.accent : (theme.colors.muted || theme.foreground)
                                        }

                                        Label {
                                            anchors.fill: parent
                                            visible: !isCurrent
                                            horizontalAlignment: Text.AlignRight
                                            verticalAlignment: Text.AlignVCenter
                                            font.pixelSize: 12
                                            color: theme.colors.muted || theme.foreground
                                            text: String(index + 1)
                                        }
                                    }

                                    // Compact service color dot when track list is too narrow for full pill badge
                                    Rectangle {
                                        visible: win.showServiceColumn() && trackList.width < 420
                                        Layout.preferredWidth: 6
                                        Layout.preferredHeight: 6
                                        radius: 3
                                        color: win.serviceColor(modelData.service)
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 110
                                        spacing: 1

                                        Label {
                                            Layout.fillWidth: true
                                            textFormat: Text.PlainText
                                            text: modelData.title || ""
                                            font.pixelSize: 13
                                            font.bold: isCurrent
                                            color: isCurrent ? theme.accent : theme.foreground
                                            elide: Text.ElideRight
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            textFormat: Text.PlainText
                                            text: (modelData.artist || "") + (modelData.album ? " · " + modelData.album : "")
                                            font.pixelSize: 11
                                            color: theme.colors.dark_foreground || theme.foreground
                                            elide: Text.ElideRight
                                        }
                                    }

                                    // Service pill badge ONLY shown in All Music / mixed playlists when list is wide enough
                                    Item {
                                        visible: win.showServiceColumn() && trackList.width >= 420
                                        Layout.preferredWidth: trackList.width < 560 ? 74 : 96
                                        Layout.preferredHeight: 20

                                        Rectangle {
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.right: parent.right
                                            width: Math.min(parent.width, svcText.implicitWidth + 12)
                                            height: 20
                                            radius: Math.min(4, theme.radius)
                                            color: "transparent"
                                            border.color: win.serviceColor(modelData.service)
                                            border.width: 1
                                            clip: true

                                            Label {
                                                id: svcText
                                                anchors.centerIn: parent
                                                width: Math.min(implicitWidth, parent.width - 6)
                                                horizontalAlignment: Text.AlignHCenter
                                                elide: Text.ElideRight
                                                textFormat: Text.PlainText
                                                text: win.serviceLabel(modelData.service)
                                                font.pixelSize: 10
                                                color: win.serviceColor(modelData.service)
                                            }
                                        }
                                    }

                                    // Real audio codecs only (FLAC, MP3, AAC, OPUS); hidden on narrow tiles so titles breathe
                                    Label {
                                        visible: backend.activeService !== "ytm" && backend.activeService !== "soundcloud"
                                                 && trackList.width >= 500
                                        opacity: win.isRealCodec(modelData.format) ? 1.0 : 0.0
                                        Layout.preferredWidth: 38
                                        horizontalAlignment: Text.AlignRight
                                        font.pixelSize: 10
                                        color: theme.colors.muted || theme.foreground
                                        textFormat: Text.PlainText
                                        text: modelData.format || ""
                                    }

                                    // Right slot: duration normally, swapped cleanly on hover to +Q / +P (saves 72px/row!)
                                    Item {
                                        Layout.preferredWidth: rowHover.hovered ? 72 : 44
                                        Layout.preferredHeight: 26

                                        Label {
                                            anchors.fill: parent
                                            visible: !rowHover.hovered
                                            horizontalAlignment: Text.AlignRight
                                            verticalAlignment: Text.AlignVCenter
                                            font.pixelSize: 12
                                            color: theme.colors.dark_foreground || theme.foreground
                                            textFormat: Text.PlainText
                                            text: backend.formatDuration(Number(modelData.duration_ms || 0))
                                        }

                                        Row {
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.right: parent.right
                                            spacing: 4
                                            visible: rowHover.hovered

                                            Rectangle {
                                                implicitWidth: 34
                                                implicitHeight: 26
                                                radius: Math.min(4, theme.radius)
                                                color: qHover.hovered ? theme.colors.selection : "transparent"

                                                HoverHandler { id: qHover }

                                                Label {
                                                    anchors.centerIn: parent
                                                    text: "+Q"
                                                    font.pixelSize: 11
                                                    color: theme.foreground
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    enabled: rowHover.hovered
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: backend.enqueueTrack(modelData)
                                                }
                                            }

                                            Rectangle {
                                                implicitWidth: 34
                                                implicitHeight: 26
                                                radius: Math.min(4, theme.radius)
                                                color: pHover.hovered ? theme.colors.selection : "transparent"

                                                HoverHandler { id: pHover }

                                                Label {
                                                    anchors.centerIn: parent
                                                    text: "+P"
                                                    font.pixelSize: 11
                                                    color: theme.foreground
                                                }

                                                MouseArea {
                                                    anchors.fill: parent
                                                    enabled: rowHover.hovered
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: {
                                                        win.pendingTrackForPlaylist = modelData
                                                        addToPlaylistPopup.open()
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    anchors.rightMargin: rowHover.hovered ? 82 : 0
                                    cursorShape: Qt.PointingHandCursor
                                    onDoubleClicked: backend.playTrackIndex(index)
                                    onClicked: { searchField.focus = false; trackList.currentIndex = index }
                                }
                            }
                        }

                        // Calm inline state while debounced/remote search or loading runs
                        Label {
                            anchors.centerIn: parent
                            visible: !parent.showingCards && trackList.count === 0 && (backend.remoteSearching || backend.busy)
                            font.pixelSize: 15
                            font.bold: true
                            color: theme.colors.dark_foreground || theme.foreground
                            text: qsTr("Searching...")
                        }

                        // Empty state (handles search misses distinctly from empty servers)
                        ColumnLayout {
                            anchors.centerIn: parent
                            visible: !parent.showingCards && trackList.count === 0 && !backend.busy && !backend.remoteSearching
                            spacing: 12
                            width: Math.min(parent.width - 48, 380)

                            readonly property bool hasSearch: backend.searchQuery.trim() !== ""
                            readonly property bool hasOtherTabResults: backend.searchArtists.length > 0
                                                                       || backend.searchAlbums.length > 0
                                                                       || backend.searchPlaylists.length > 0
                            readonly property bool awaitingMoreChars: hasSearch && backend.canRemoteSearch && !backend.remoteSearchCompleted
                            readonly property var activeSvcObj: win.activeServiceObject()
                            readonly property bool activeSvcConnected: !!activeSvcObj && !!activeSvcObj.connected

                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                font.pixelSize: 16
                                font.bold: true
                                textFormat: Text.PlainText
                                text: parent.awaitingMoreChars
                                      ? qsTr("Keep typing to search...")
                                      : parent.hasSearch && parent.hasOtherTabResults
                                      ? qsTr("No songs matched \"%1\"").arg(backend.searchQuery.trim())
                                      : parent.hasSearch
                                      ? qsTr("No results for \"%1\"").arg(backend.searchQuery.trim())
                                      : backend.activePlaylistId !== ""
                                      ? qsTr("This playlist is empty")
                                      : qsTr("No tracks in %1").arg(win.serviceLabel(backend.activeService))
                            }

                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                font.pixelSize: 12
                                color: theme.colors.dark_foreground || theme.foreground
                                textFormat: Text.PlainText
                                text: parent.awaitingMoreChars
                                      ? qsTr("Results from %1 appear automatically, or press Enter now.").arg(win.serviceLabel(backend.activeService === "all" ? "ytm" : backend.activeService))
                                      : parent.hasSearch && parent.hasOtherTabResults
                                      ? qsTr("Check Artists, Albums, or Playlists above.")
                                      : parent.hasSearch
                                      ? qsTr("Try a different search term.")
                                      : backend.activePlaylistId !== ""
                                      ? qsTr("Add tracks from any service using +P to build a mixed playlist.")
                                      : (backend.activeService === "ytm" || backend.activeService === "soundcloud")
                                      ? qsTr("Search for songs, artists, albums, or playlists above, or pick a playlist from the sidebar.")
                                      : (parent.activeSvcConnected && backend.activeService !== "local")
                                      ? qsTr("Connected — no audio tracks were found on this server.")
                                      : qsTr("Connect Jellyfin, Plex, Navidrome, Spotify, YouTube Music, SoundCloud, or add a local music folder.")
                            }

                            Button {
                                id: emptyActionBtn
                                Layout.alignment: Qt.AlignHCenter
                                visible: (parent.hasSearch && !parent.awaitingMoreChars && !parent.hasOtherTabResults)
                                         || (!parent.hasSearch && backend.activePlaylistId === ""
                                             && !(parent.activeSvcConnected && backend.activeService !== "local"))
                                text: parent.hasSearch
                                      ? qsTr("Clear search")
                                      : (backend.activeService === "all" || backend.activeService === "local")
                                      ? qsTr("Add music folder")
                                      : qsTr("Connect %1").arg(win.serviceLabel(backend.activeService))
                                highlighted: true
                                Material.roundedScale: theme.radius
                                background: Rectangle {
                                    implicitWidth: 140
                                    implicitHeight: 36
                                    radius: Math.min(6, theme.radius)
                                    color: emptyActionBtn.down ? Qt.darker(theme.accent, 1.12)
                                         : emptyActionBtn.hovered ? Qt.lighter(theme.accent, 1.08)
                                         : theme.accent
                                }
                                onClicked: {
                                    if (parent.hasSearch) {
                                        searchField.text = ""
                                        backend.setSearchQuery("")
                                    } else {
                                        const target = backend.activeService === "all" ? "local" : backend.activeService
                                        serviceDialog.openFor(target, win.serviceLabel(target))
                                    }
                                }
                                contentItem: Label {
                                    text: emptyActionBtn.text
                                    font: emptyActionBtn.font
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }
                }

                // Vertical hairline divider before contextual panel
                Rectangle {
                    visible: win.effectiveDrawerOpen
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    color: theme.colors.selection
                }

                // ------------------------------------------------------------
                // Right Contextual Drawer: Now Playing, Lyrics, EQ, Queue
                // ------------------------------------------------------------
                Rectangle {
                    visible: win.effectiveDrawerOpen
                    Layout.preferredWidth: Math.min(304, Math.max(220, Math.round(win.width * 0.28)))
                    Layout.fillHeight: true
                    color: theme.colors.darker_background || theme.background

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        // Drawer tab strip
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.margins: 8
                            spacing: 4

                            Repeater {
                                model: [
                                    { label: qsTr("Now"), tab: 0 },
                                    { label: qsTr("Lyrics"), tab: 1 },
                                    { label: qsTr("EQ"), tab: 2 },
                                    { label: qsTr("Queue"), tab: 3 }
                                ]
                                delegate: Rectangle {
                                    id: tabBtn
                                    required property var modelData
                                    readonly property bool active: win.drawerTab === modelData.tab
                                    Layout.fillWidth: true
                                    implicitHeight: 30
                                    radius: Math.min(4, theme.radius)
                                    color: active ? theme.accent
                                         : tabHover.hovered ? theme.colors.selection
                                         : "transparent"

                                    HoverHandler { id: tabHover }

                                    Label {
                                        anchors.centerIn: parent
                                        textFormat: Text.PlainText
                                        text: modelData.label
                                        font.pixelSize: 12
                                        font.bold: tabBtn.active
                                        color: tabBtn.active ? theme.accentForeground : theme.foreground
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: win.drawerTab = modelData.tab
                                    }
                                }
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: theme.colors.selection
                        }

                        StackLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            currentIndex: win.drawerTab

                            // Tab 0: Now Playing + Rust FFT Visualizer
                            Item {
                                id: nowPlayingTab
                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: win.shortWindow ? 10 : 14
                                    spacing: win.shortWindow ? 8 : 12

                                    // Cover art frame (scales cleanly on shorter Hyprland tiles so visualizer never clips)
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: Math.max(84, Math.min(210, Math.round(nowPlayingTab.height * 0.34)))
                                        radius: Math.min(4, theme.radius)
                                        color: theme.colors.lighter_background || theme.background
                                        border.color: theme.colors.selection
                                        border.width: 1
                                        clip: true

                                        Image {
                                            id: coverImg
                                            anchors.fill: parent
                                            source: backend.trackArtUrl
                                            fillMode: Image.PreserveAspectCrop
                                            smooth: true
                                            mipmap: true
                                            sourceSize: Qt.size(512, 512)
                                            asynchronous: true
                                            visible: status === Image.Ready
                                        }

                                        IconGlyph {
                                            anchors.centerIn: parent
                                            visible: coverImg.status !== Image.Ready
                                            name: "music"
                                            size: 48
                                            color: theme.colors.muted || theme.foreground
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        textFormat: Text.PlainText
                                        text: backend.hasTrack ? backend.trackTitle : qsTr("Nothing playing")
                                        font.pixelSize: 16
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        textFormat: Text.PlainText
                                        text: backend.hasTrack ? backend.trackArtist : qsTr("Pick a track or press Space")
                                        font.pixelSize: 13
                                        color: theme.colors.dark_foreground || theme.foreground
                                        elide: Text.ElideRight
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: backend.hasTrack
                                        spacing: 8

                                        Rectangle {
                                            implicitWidth: npSvc.implicitWidth + 12
                                            implicitHeight: 20
                                            radius: Math.min(4, theme.radius)
                                            color: "transparent"
                                            border.color: win.serviceColor(backend.trackService)
                                            border.width: 1

                                            Label {
                                                id: npSvc
                                                anchors.centerIn: parent
                                                textFormat: Text.PlainText
                                                text: win.serviceLabel(backend.trackService)
                                                font.pixelSize: 10
                                                color: win.serviceColor(backend.trackService)
                                            }
                                        }

                                        Label {
                                            font.pixelSize: 11
                                            color: theme.colors.muted || theme.foreground
                                            textFormat: Text.PlainText
                                            text: backend.trackFormat + (backend.trackBitrate > 0 ? " · " + backend.trackBitrate + " kbps" : "")
                                        }
                                    }

                                    VisualizerCanvas {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        Layout.minimumHeight: 88
                                        styleIndex: win.visualizerStyle
                                        windowFocused: win.active
                                        paused: win.ambientActive || !win.effectiveDrawerOpen || win.drawerTab !== 0
                                        onStyleClicked: backend.cycleVisualizer(1)
                                    }
                                }
                            }

                            // Tab 1: Synced Lyrics (LRCLIB + local .lrc)
                            Item {
                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 12
                                    spacing: 8

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            Layout.fillWidth: true
                                            font.pixelSize: 11
                                            color: theme.colors.muted || theme.foreground
                                            textFormat: Text.PlainText
                                            text: backend.lyricsSource !== ""
                                                  ? qsTr("Source: %1").arg(backend.lyricsSource)
                                                  : qsTr("Synced lyrics (LRCLIB / .lrc)")
                                        }
                                        Button {
                                            text: qsTr("Refresh")
                                            flat: true
                                            Material.roundedScale: theme.radius
                                            onClicked: backend.fetchLyricsForCurrent()
                                        }
                                    }

                                    ListView {
                                        id: lyricsList
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        clip: true
                                        model: backend.lyricsLines
                                        spacing: 8
                                        currentIndex: backend.activeLyricsIndex

                                        onCurrentIndexChanged: {
                                            if (currentIndex >= 0)
                                                positionViewAtIndex(currentIndex, ListView.Center)
                                        }

                                        delegate: Label {
                                            required property int index
                                            required property var modelData
                                            readonly property bool activeLine: index === backend.activeLyricsIndex
                                            width: ListView.view.width
                                            textFormat: Text.PlainText
                                            text: modelData.text || ""
                                            wrapMode: Text.Wrap
                                            font.pixelSize: activeLine ? 15 : 13
                                            font.bold: activeLine
                                            color: activeLine ? theme.accent : (theme.colors.dark_foreground || theme.foreground)
                                        }

                                        Label {
                                            anchors.centerIn: parent
                                            visible: lyricsList.count === 0
                                            width: parent.width - 24
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.Wrap
                                            color: theme.colors.muted || theme.foreground
                                            text: qsTr("No lyrics loaded for this track.")
                                        }
                                    }
                                }
                            }

                            // Tab 2: 10-Band Rust DSP Equalizer
                            EqualizerPanel {}

                            // Tab 3: Queue
                            Item {
                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 8

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            Layout.fillWidth: true
                                            font.pixelSize: 12
                                            color: theme.colors.muted || theme.foreground
                                            textFormat: Text.PlainText
                                            text: qsTr("%Ln queued", "", backend.queue.length)
                                        }
                                        Button {
                                            text: qsTr("Clear")
                                            flat: true
                                            Material.roundedScale: theme.radius
                                            onClicked: backend.clearQueue()
                                        }
                                    }

                                    ListView {
                                        id: queueList
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        clip: true
                                        model: backend.queue
                                        spacing: 2

                                        delegate: Rectangle {
                                            required property int index
                                            required property var modelData
                                            readonly property bool active: index === backend.queueIndex
                                            width: ListView.view.width
                                            height: 42
                                            radius: Math.min(4, theme.radius)
                                            color: active ? theme.colors.selection : "transparent"

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: 8
                                                anchors.rightMargin: 4
                                                spacing: 6

                                                ColumnLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 1
                                                    Label {
                                                        Layout.fillWidth: true
                                                        textFormat: Text.PlainText
                                                        text: modelData.title || ""
                                                        font.pixelSize: 12
                                                        font.bold: active
                                                        color: active ? theme.accent : theme.foreground
                                                        elide: Text.ElideRight
                                                    }
                                                    Label {
                                                        Layout.fillWidth: true
                                                        textFormat: Text.PlainText
                                                        text: modelData.artist || ""
                                                        font.pixelSize: 10
                                                        color: theme.colors.muted || theme.foreground
                                                        elide: Text.ElideRight
                                                    }
                                                }

                                                Button {
                                                    flat: true
                                                    implicitWidth: 26
                                                    implicitHeight: 26
                                                    padding: 0
                                                    Material.roundedScale: theme.radius
                                                    onClicked: backend.removeQueueIndex(index)
                                                    contentItem: Item {
                                                        IconGlyph {
                                                            anchors.centerIn: parent
                                                            name: "close"
                                                            size: 12
                                                            color: theme.colors.muted || theme.foreground
                                                        }
                                                    }
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                anchors.rightMargin: 30
                                                cursorShape: Qt.PointingHandCursor
                                                onDoubleClicked: backend.playQueueIndex(index)
                                            }
                                        }

                                        Label {
                                            anchors.centerIn: parent
                                            visible: queueList.count === 0
                                            text: qsTr("Queue is empty")
                                            color: theme.colors.muted || theme.foreground
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Horizontal hairline above transport bar
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: theme.colors.selection
            }

            // ----------------------------------------------------------------
            // Bottom Transport Bar (also serves as the full Mini Mode UI)
            // ----------------------------------------------------------------
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: win.miniMode ? 124 : 96
                color: theme.colors.darker_background || theme.background

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    anchors.topMargin: 8
                    anchors.bottomMargin: 8
                    spacing: 2

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        // Now playing mini block
                        RowLayout {
                            Layout.preferredWidth: win.miniMode ? 160 : Math.min(250, Math.max(100, Math.round(win.width * 0.24)))
                            Layout.fillWidth: win.miniMode
                            spacing: 10

                            Rectangle {
                                visible: win.width >= 560 || win.miniMode
                                implicitWidth: 42
                                implicitHeight: 42
                                radius: Math.min(4, theme.radius)
                                color: theme.colors.lighter_background || theme.background
                                border.color: theme.colors.selection
                                clip: true

                                Image {
                                    id: miniArt
                                    anchors.fill: parent
                                    source: backend.trackArtUrl
                                    fillMode: Image.PreserveAspectCrop
                                    smooth: true
                                    mipmap: true
                                    sourceSize: Qt.size(96, 96)
                                    asynchronous: true
                                    visible: status === Image.Ready
                                }
                                IconGlyph {
                                    anchors.centerIn: parent
                                    visible: miniArt.status !== Image.Ready
                                    name: "music"
                                    size: 18
                                    color: theme.colors.muted || theme.foreground
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1

                                Label {
                                    Layout.fillWidth: true
                                    textFormat: Text.PlainText
                                    text: backend.hasTrack ? backend.trackTitle : qsTr("Omamp")
                                    font.pixelSize: 13
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    textFormat: Text.PlainText
                                    text: backend.hasTrack ? backend.trackArtist : (backend.statusMessage || qsTr("Ready"))
                                    font.pixelSize: 11
                                    color: theme.colors.dark_foreground || theme.foreground
                                    elide: Text.ElideRight
                                }
                            }
                        }

                        // Transport controls (crisp vector icons, never system emojis; L-to-R in RTL too)
                        RowLayout {
                            Layout.alignment: Qt.AlignHCenter
                            spacing: 6
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true

                            Button {
                                visible: !win.miniMode && win.width >= 540
                                flat: true
                                implicitWidth: 34
                                implicitHeight: 34
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: backend.toggleShuffle()
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: "shuffle"
                                        size: 15
                                        color: backend.shuffle ? theme.accent : (theme.colors.muted || theme.foreground)
                                    }
                                }
                            }

                            Button {
                                flat: true
                                implicitWidth: 36
                                implicitHeight: 36
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: backend.prevTrack()
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: "prev"
                                        size: 16
                                        color: theme.foreground
                                    }
                                }
                            }

                            Rectangle {
                                id: playButton
                                objectName: "playButton"
                                implicitWidth: 44
                                implicitHeight: 34
                                radius: Math.min(4, theme.radius)
                                color: playMouse.pressed ? Qt.darker(theme.accent, 1.15) : theme.accent

                                IconGlyph {
                                    id: playGlyphItem
                                    objectName: "playGlyph"
                                    anchors.centerIn: parent
                                    name: backend.playing ? "pause" : "play"
                                    size: 16
                                    color: theme.accentForeground
                                }

                                MouseArea {
                                    id: playMouse
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.togglePlay()
                                }
                            }

                            Button {
                                flat: true
                                implicitWidth: 36
                                implicitHeight: 36
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: backend.nextTrack()
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: "next"
                                        size: 16
                                        color: theme.foreground
                                    }
                                }
                            }

                            Button {
                                visible: !win.miniMode && win.width >= 540
                                flat: true
                                implicitWidth: 34
                                implicitHeight: 34
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: backend.cycleRepeat()
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: backend.repeatMode === "one" ? "repeat-one" : "repeat"
                                        size: 15
                                        color: backend.repeatMode !== "off" ? theme.accent : (theme.colors.muted || theme.foreground)
                                    }
                                }
                            }
                        }

                        Item { Layout.fillWidth: !win.miniMode }

                        // Volume + Mini Mode + Help
                        RowLayout {
                            spacing: 6

                            Button {
                                flat: true
                                implicitWidth: 30
                                implicitHeight: 30
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: backend.toggleMute()
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: backend.muted || backend.volume <= 0.01 ? "mute" : "volume"
                                        size: 16
                                        color: backend.muted ? theme.accent : theme.foreground
                                    }
                                }
                            }

                            Slider {
                                visible: !win.miniMode && win.width >= 500
                                Layout.preferredWidth: win.width < 700 ? 64 : 100
                                from: 0
                                to: 1
                                value: backend.muted ? 0 : backend.volume
                                onMoved: backend.setVolume(value)
                            }

                            Button {
                                objectName: "miniModeButton"
                                flat: true
                                implicitWidth: 30
                                implicitHeight: 30
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: win.miniMode = !win.miniMode
                                contentItem: Item {
                                    IconGlyph {
                                        anchors.centerIn: parent
                                        name: win.miniMode ? "expand" : "mini"
                                        size: 15
                                        color: theme.foreground
                                    }
                                }
                            }

                            Button {
                                visible: !win.miniMode
                                text: "?"
                                flat: true
                                implicitWidth: 30
                                implicitHeight: 30
                                padding: 0
                                Material.roundedScale: theme.radius
                                onClicked: helpPopup.opened ? helpPopup.close() : helpPopup.open()
                            }
                        }
                    }

                    // Seek timeline row
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Label {
                            Layout.preferredWidth: 40
                            font.pixelSize: 11
                            color: theme.colors.muted || theme.foreground
                            textFormat: Text.PlainText
                            text: backend.formattedPosition
                        }

                        Slider {
                            Layout.fillWidth: true
                            implicitHeight: 24
                            from: 0
                            to: Math.max(1, backend.durationMs)
                            value: Math.min(backend.positionMs, Math.max(1, backend.durationMs))
                            enabled: backend.hasTrack && backend.durationMs > 0
                            onMoved: backend.seekMs(Math.round(value))
                        }

                        Label {
                            Layout.preferredWidth: 40
                            horizontalAlignment: Text.AlignRight
                            font.pixelSize: 11
                            color: theme.colors.muted || theme.foreground
                            textFormat: Text.PlainText
                            text: backend.formattedDuration
                        }
                    }
                }
            }
        }

        // Full-window unified LED dot-matrix idle display when pointer leaves window (or Shift+V)
        AmbientVisualizer {
            active: win.ambientActive
            windowFocused: win.active
            styleIndex: win.visualizerStyle
            onCycleStyleRequested: function(delta) { backend.cycleVisualizer(delta) }
            onDismissRequested: {
                win.ambientManualPinned = false
                win.ambientAutoActive = false
            }
        }
    }

    // ------------------------------------------------------------------------
    // Dialogs & Popups
    // ------------------------------------------------------------------------
    ServiceDialog {
        id: serviceDialog
    }

    Dialog {
        id: playlistDialog
        objectName: "playlistDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("New mixed playlist")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            border.width: 1
            radius: theme.radius
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        onOpened: {
            playlistNameField.text = ""
            playlistNameField.forceActiveFocus()
        }
        onAccepted: {
            if (playlistNameField.text.trim() !== "")
                backend.createPlaylist(playlistNameField.text.trim())
        }

        TextField {
            id: playlistNameField
            implicitWidth: 320
            placeholderText: qsTr("Playlist name")
            onAccepted: playlistDialog.accept()
        }
    }

    Popup {
        id: addToPlaylistPopup
        anchors.centerIn: Overlay.overlay
        width: 356
        modal: true
        focus: true
        padding: 16
        onOpened: {
            newPlInlineInput.text = ""
        }
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            border.width: 1
            radius: theme.radius
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Add to playlist")
                font.pixelSize: 14
                font.bold: true
            }

            // Inline create new playlist & add track immediately
            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Rectangle {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 180
                    implicitHeight: 34
                    radius: Math.min(4, theme.radius)
                    color: theme.colors.darker_background || theme.background
                    border.color: newPlInlineInput.activeFocus ? theme.accent : theme.colors.selection
                    border.width: 1
                    clip: true

                    TextInput {
                        id: newPlInlineInput
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: TextInput.AlignVCenter
                        color: theme.foreground
                        selectionColor: theme.colors.selection
                        selectedTextColor: theme.foreground
                        font.pixelSize: 13
                        clip: true
                        onAccepted: {
                            if (text.trim() !== "") {
                                backend.createPlaylistAndAddTrack(text.trim(), win.pendingTrackForPlaylist || ({}))
                                addToPlaylistPopup.close()
                            }
                        }
                    }

                    Label {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        visible: newPlInlineInput.text.length === 0
                        text: qsTr("New playlist name")
                        font.pixelSize: 12
                        color: theme.colors.muted || theme.foreground
                        elide: Text.ElideRight
                    }
                }

                Rectangle {
                    implicitWidth: createAddLbl.implicitWidth + 18
                    implicitHeight: 34
                    radius: Math.min(4, theme.radius)
                    color: newPlInlineInput.text.trim() !== "" ? theme.accent : theme.colors.selection
                    opacity: newPlInlineInput.text.trim() !== "" ? 1.0 : 0.55

                    Label {
                        id: createAddLbl
                        anchors.centerIn: parent
                        text: qsTr("Create & add")
                        font.pixelSize: 12
                        font.bold: true
                        color: newPlInlineInput.text.trim() !== "" ? theme.accentForeground : theme.foreground
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: newPlInlineInput.text.trim() !== ""
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            backend.createPlaylistAndAddTrack(newPlInlineInput.text.trim(), win.pendingTrackForPlaylist || ({}))
                            addToPlaylistPopup.close()
                        }
                    }
                }
            }

            Rectangle {
                visible: backend.playlists.length > 0
                Layout.fillWidth: true
                implicitHeight: 1
                color: theme.colors.selection
            }

            ListView {
                visible: backend.playlists.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(260, backend.playlists.length * 36)
                clip: true
                spacing: 2
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: backend.playlists

                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width
                    height: 34
                    radius: Math.min(4, theme.radius)
                    color: plPickHover.hovered ? theme.colors.selection : "transparent"

                    HoverHandler { id: plPickHover }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 6

                        Label {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            text: modelData.name
                            font.pixelSize: 13
                            elide: Text.ElideRight
                        }

                        Label {
                            visible: Number(modelData.track_count || 0) > 0
                            textFormat: Text.PlainText
                            text: String(modelData.track_count)
                            font.pixelSize: 11
                            color: theme.colors.muted || theme.foreground
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (win.pendingTrackForPlaylist)
                                backend.addTrackToPlaylist(modelData.id, win.pendingTrackForPlaylist)
                            addToPlaylistPopup.close()
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: helpPopup
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        width: Math.min(win.width - 48, 960)
        height: Math.min(win.height - 48, helpContent.implicitHeight + padding * 2)
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            border.width: 1
            radius: theme.radius
        }

        readonly property var sections: ({
            playback: { title: qsTr("Playback"), rows: [
                { keys: "Space", action: qsTr("Play or pause") },
                { keys: "s", action: qsTr("Stop") },
                { keys: "> or .", action: qsTr("Next track") },
                { keys: "< or ,", action: qsTr("Previous track") },
                { keys: "← →", action: qsTr("Seek 5 seconds") },
                { keys: "Shift+← →", action: qsTr("Seek 30 seconds") },
                { keys: "+  -", action: qsTr("Volume up or down") },
                { keys: "m", action: qsTr("Mute") },
                { keys: "z", action: qsTr("Shuffle") },
                { keys: "r", action: qsTr("Repeat: off, all, or one") }
            ] },
            browse: { title: qsTr("Browse"), rows: [
                { keys: "j k  or  ↑ ↓", action: qsTr("Move the selection") },
                { keys: "g  G", action: qsTr("Jump to the top or bottom") },
                { keys: "PgUp  PgDn", action: qsTr("Move a page") },
                { keys: "Enter", action: qsTr("Play the selected track") },
                { keys: "/  or  Ctrl+F", action: qsTr("Filter, or search the service") },
                { keys: "Esc", action: qsTr("Go back or clear the search") },
                { keys: "b", action: qsTr("Back to All Music") },
                { keys: "Shift+L P J Y S C N", action: qsTr("Switch source: Local, Plex, Jellyfin, YouTube Music, Spotify, SoundCloud, Navidrome") }
            ] },
            library: { title: qsTr("Library"), rows: [
                { keys: "a", action: qsTr("Add to the queue") },
                { keys: "Shift+A", action: qsTr("Open the queue") },
                { keys: "w", action: qsTr("Add to a playlist") },
                { keys: "x", action: qsTr("Remove from the playlist") },
                { keys: "o", action: qsTr("Add a music folder") },
                { keys: "e  Alt+E", action: qsTr("Next or previous equalizer preset") },
                { keys: "y", action: qsTr("Show or hide lyrics") }
            ] },
            visualizer: { title: qsTr("Visualizer"), rows: [
                { keys: "v", action: qsTr("Next visualizer") },
                { keys: "Shift+V", action: qsTr("Full-screen visualizer") },
                { keys: "1 – 9", action: qsTr("Pick a visualizer while full screen") },
                { keys: "Balam + Pad", action: qsTr("Arrows/Sticks steer, Z/X/C or A/B/X FX, [/] Bank, -/= Effect, 0 Secret Bank 10, S/Y Symmetry") },
                { keys: "Alt+V", action: qsTr("Cycle visualizers automatically") },
                { keys: "Super+Alt+V", action: qsTr("Next visualizer from any window (Hyprland binding)") },
                { keys: "Super+Alt+Shift+V", action: qsTr("Previous visualizer from any window (Hyprland binding)") }
            ] },
            window: { title: qsTr("Window"), rows: [
                { keys: "Ctrl+B", action: qsTr("Show or hide the side panel") },
                { keys: "Ctrl+M", action: qsTr("Mini mode") },
                { keys: "?  Ctrl+K  F1", action: qsTr("Show or hide this list") },
                { keys: "q  Ctrl+Q", action: qsTr("Quit") }
            ] }
        })

        // One section: a small heading, then one row per shortcut.
        component HelpSection: ColumnLayout {
            property var section
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            spacing: 4

            Label {
                text: section.title
                font.pixelSize: 11
                font.bold: true
                font.letterSpacing: 1.0
                color: theme.colors.muted || theme.foreground
                Layout.bottomMargin: 2
            }

            Repeater {
                model: section.rows
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 14

                    Label {
                        Layout.preferredWidth: 144
                        Layout.alignment: Qt.AlignTop
                        textFormat: Text.PlainText
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                        wrapMode: Text.WordWrap
                    }

                    Label {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        textFormat: Text.PlainText
                        text: modelData.action
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }

        Flickable {
            anchors.fill: parent
            clip: true
            contentWidth: width
            contentHeight: helpContent.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            ColumnLayout {
                id: helpContent
                width: parent.width
                spacing: 16
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

                Label {
                    text: qsTr("Keyboard shortcuts")
                    font.pixelSize: 16
                    font.bold: true
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: helpPopup.width >= 700 ? 2 : 1
                    columnSpacing: 40
                    rowSpacing: 18

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.alignment: Qt.AlignTop
                        spacing: 18
                        HelpSection { section: helpPopup.sections.playback }
                        HelpSection { section: helpPopup.sections.library }
                        HelpSection { section: helpPopup.sections.window }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        Layout.alignment: Qt.AlignTop
                        spacing: 18
                        HelpSection { section: helpPopup.sections.browse }
                        HelpSection { section: helpPopup.sections.visualizer }
                    }
                }
            }
        }
    }
}
