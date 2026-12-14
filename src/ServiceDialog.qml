import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Unified connection dialog for all 7 Omamp music sources.
Dialog {
    id: root
    objectName: "serviceDialog"
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    title: qsTr("Connect %1").arg(serviceDisplayName)
    Material.roundedScale: theme.radius

    property string serviceKey: "jellyfin"
    property string serviceDisplayName: "Jellyfin"
    property string dialogError: ""
    property bool connecting: false

    function openFor(key, displayName) {
        serviceKey = key
        serviceDisplayName = displayName
        dialogError = ""
        connecting = false
        urlField.text = ""
        userField.text = ""
        passField.text = ""
        tokenField.text = ""
        extraField.text = ""
        ytmBrowserCombo.currentIndex = 0

        for (let i = 0; i < backend.services.length; ++i) {
            const s = backend.services[i]
            if (s.service === key) {
                urlField.text = s.server_url || ""
                userField.text = s.username || ""
                break
            }
        }
        open()
    }

    Connections {
        target: backend
        function onServiceConnected(svc) {
            if (root.opened && svc === root.serviceKey) {
                root.connecting = false
                root.dialogError = ""
                root.close()
            }
        }
        function onServiceConnectFailed(svc, err) {
            if (root.opened && svc === root.serviceKey) {
                root.connecting = false
                root.dialogError = err
            }
        }
        function onPlexPinChanged() {
            if (root.opened && root.serviceKey === "plex" && backend.plexAuthToken !== "" && !root.connecting) {
                tokenField.text = backend.plexAuthToken
                root.connecting = true
                root.dialogError = ""
                backend.connectService("plex", {
                    server_url: urlField.text.trim(),
                    token: backend.plexAuthToken
                })
            }
        }
    }

    onOpened: {
        if (serviceKey === "jellyfin" || serviceKey === "plex" || serviceKey === "navidrome")
            urlField.forceActiveFocus()
        else if (serviceKey === "local")
            folderField.forceActiveFocus()
        else if (serviceKey === "ytm")
            extraField.forceActiveFocus()
        else
            tokenField.forceActiveFocus()
    }

    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection
        border.width: 1
        radius: theme.radius
    }

    ColumnLayout {
        implicitWidth: 440
        spacing: 12
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        // Inline connection error banner
        Rectangle {
            visible: root.dialogError !== ""
            Layout.fillWidth: true
            implicitHeight: errLabel.implicitHeight + 16
            radius: Math.min(4, theme.radius)
            color: theme.colors.darker_background || theme.background
            border.color: theme.colors.red || theme.accent
            border.width: 1

            Label {
                id: errLabel
                anchors.fill: parent
                anchors.margins: 8
                wrapMode: Text.Wrap
                font.pixelSize: 12
                color: theme.colors.red || theme.accent
                textFormat: Text.PlainText
                text: root.dialogError
            }
        }

        // Local music folders
        ColumnLayout {
            visible: root.serviceKey === "local"
            Layout.fillWidth: true
            spacing: 8

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 12
                color: theme.colors.dark_foreground || theme.foreground
                text: qsTr("Add local folders containing MP3, FLAC, M4A, Opus, OGG, or WAV files.")
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: folderField
                    Layout.fillWidth: true
                    placeholderText: qsTr("Folder path (e.g. ~/Music)")
                    onAccepted: {
                        if (text.trim() !== "") {
                            backend.addLocalFolder(text.trim())
                            text = ""
                        }
                    }
                }

                Button {
                    text: qsTr("Browse")
                    Material.roundedScale: theme.radius
                    onClicked: backend.chooseLocalFolder()
                }
            }

            Repeater {
                model: backend.localFolders
                delegate: RowLayout {
                    required property string modelData
                    Layout.fillWidth: true
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        text: modelData
                        elide: Text.ElideMiddle
                        font.pixelSize: 12
                    }
                    Button {
                        text: qsTr("Remove")
                        flat: true
                        Material.roundedScale: theme.radius
                        onClicked: backend.removeLocalFolder(modelData)
                    }
                }
            }
        }

        // Server URL (Jellyfin, Plex, Navidrome)
        TextField {
            id: urlField
            visible: root.serviceKey === "jellyfin" || root.serviceKey === "plex" || root.serviceKey === "navidrome"
            Layout.fillWidth: true
            placeholderText: root.serviceKey === "jellyfin" ? qsTr("Server URL (e.g. http://192.168.1.101:8096)")
                           : root.serviceKey === "plex" ? qsTr("Server URL (e.g. http://192.168.1.101:32400)")
                           : qsTr("Server URL (e.g. https://music.example.com)")
        }

        // Username (Jellyfin, Navidrome)
        TextField {
            id: userField
            visible: root.serviceKey === "jellyfin" || root.serviceKey === "navidrome"
            Layout.fillWidth: true
            placeholderText: qsTr("Username")
        }

        // Password (Jellyfin, Navidrome)
        TextField {
            id: passField
            visible: root.serviceKey === "jellyfin" || root.serviceKey === "navidrome"
            Layout.fillWidth: true
            echoMode: TextInput.Password
            placeholderText: qsTr("Password")
            onAccepted: saveBtn.clicked()
        }

        // Token / API key (Jellyfin optional, Plex required, Spotify OAuth, SoundCloud OAuth)
        TextField {
            id: tokenField
            visible: root.serviceKey === "jellyfin" || root.serviceKey === "plex"
                  || root.serviceKey === "spotify" || root.serviceKey === "soundcloud"
            Layout.fillWidth: true
            echoMode: TextInput.Password
            placeholderText: root.serviceKey === "jellyfin" ? qsTr("API key (optional instead of password)")
                           : root.serviceKey === "plex" ? qsTr("X-Plex-Token")
                           : root.serviceKey === "spotify" ? qsTr("Spotify OAuth access token")
                           : qsTr("SoundCloud OAuth token (optional)")
            onAccepted: saveBtn.clicked()
        }

        // Plex.tv PIN helper row
        RowLayout {
            visible: root.serviceKey === "plex"
            Layout.fillWidth: true
            spacing: 8

            Button {
                text: qsTr("Sign in with Plex.tv PIN")
                flat: true
                enabled: !root.connecting
                Material.roundedScale: theme.radius
                onClicked: backend.startPlexPin()
            }

            Label {
                visible: backend.plexPinCode !== "" && backend.plexAuthToken === ""
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: 12
                color: theme.accent
                textFormat: Text.PlainText
                text: qsTr("PIN: %1 — approve in browser").arg(backend.plexPinCode)
            }

            Label {
                visible: backend.plexAuthToken !== ""
                Layout.fillWidth: true
                elide: Text.ElideRight
                font.pixelSize: 12
                color: theme.colors.green || theme.accent
                text: qsTr("Plex.tv signed in — discovering server...")
            }
        }

        // YouTube Music browser session picker (zero cookie copying — reads your existing browser session via yt-dlp + keyring)
        ColumnLayout {
            visible: root.serviceKey === "ytm"
            Layout.fillWidth: true
            spacing: 8

            Label {
                Layout.fillWidth: true
                font.pixelSize: 12
                color: theme.colors.dark_foreground || theme.foreground
                text: qsTr("Browser session (loads your YouTube Music playlists automatically):")
                wrapMode: Text.Wrap
            }

            ComboBox {
                id: ytmBrowserCombo
                Layout.fillWidth: true
                Material.roundedScale: theme.radius
                model: ["Auto-detect", "Chrome", "Chromium", "Brave", "Firefox", "Custom"]
            }

            TextField {
                id: ytmCustomField
                visible: ytmBrowserCombo.currentIndex === 5
                Layout.fillWidth: true
                placeholderText: qsTr("yt-dlp browser spec (e.g. chrome+gnomekeyring:Default)")
                onAccepted: saveBtn.clicked()
            }
        }

        // Extra field (Client ID for Spotify/SoundCloud)
        TextField {
            id: extraField
            visible: root.serviceKey === "spotify" || root.serviceKey === "soundcloud"
            Layout.fillWidth: true
            placeholderText: qsTr("Client ID (optional)")
            onAccepted: saveBtn.clicked()
        }

        Label {
            visible: root.serviceKey === "spotify" || root.serviceKey === "ytm" || root.serviceKey === "soundcloud"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: 11
            color: theme.colors.muted || theme.foreground
            text: root.serviceKey === "spotify"
                ? qsTr("Spotify library & search use the Web API; audio streams match natively through yt-dlp with no Electron or Widevine.")
                : root.serviceKey === "ytm"
                ? qsTr("Uses your signed-in browser session (with automatic GNOME Keyring / KWallet support) to load your playlists and stream via yt-dlp.")
                : qsTr("SoundCloud supports OAuth tokens, public client IDs, or public search via yt-dlp.")
        }

        // Live progress bar while connecting so the dialog never appears frozen
        ProgressBar {
            visible: root.connecting
            Layout.fillWidth: true
            indeterminate: true
        }

        // Action row
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Button {
                visible: root.serviceKey !== "local"
                text: qsTr("Disconnect")
                flat: true
                enabled: !root.connecting
                Material.roundedScale: theme.radius
                onClicked: {
                    backend.disconnectService(root.serviceKey)
                    root.close()
                }
            }

            Item { Layout.fillWidth: true }

            Button {
                text: qsTr("Close")
                flat: true
                Material.roundedScale: theme.radius
                onClicked: root.close()
            }

            Button {
                id: saveBtn
                text: root.connecting ? qsTr("Connecting...")
                    : root.serviceKey === "local" ? qsTr("Add folder") : qsTr("Connect")
                highlighted: true
                enabled: !root.connecting
                Material.roundedScale: theme.radius
                onClicked: {
                    root.dialogError = ""
                    if (root.serviceKey === "local") {
                        if (folderField.text.trim() !== "") {
                            backend.addLocalFolder(folderField.text.trim())
                            folderField.text = ""
                        } else {
                            backend.rescanLocal()
                        }
                        root.close()
                    } else {
                        let ytmSpec = "auto"
                        if (root.serviceKey === "ytm") {
                            const idx = ytmBrowserCombo.currentIndex
                            if (idx === 1) ytmSpec = "chrome"
                            else if (idx === 2) ytmSpec = "chromium"
                            else if (idx === 3) ytmSpec = "brave"
                            else if (idx === 4) ytmSpec = "firefox"
                            else if (idx === 5) ytmSpec = ytmCustomField.text.trim()
                        }
                        root.connecting = true
                        backend.connectService(root.serviceKey, {
                            server_url: urlField.text.trim(),
                            username: userField.text.trim(),
                            password: passField.text,
                            token: tokenField.text.trim() || (root.serviceKey === "plex" ? backend.plexAuthToken : ""),
                            client_id: extraField.text.trim(),
                            cookies_from_browser: ytmSpec
                        })
                    }
                }
                contentItem: Label {
                    text: saveBtn.text
                    font: saveBtn.font
                    color: theme.accentForeground
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
