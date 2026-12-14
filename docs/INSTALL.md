# Installing and using Omamp

Omamp is a music player for [Omarchy](https://omarchy.org). It plays your own files and streams from YouTube Music, Plex, Jellyfin, Navidrome, Spotify, and SoundCloud, and it follows your Omarchy theme, font, and language.

## 1. Install

### Build it yourself

```bash
sudo pacman -S --needed base-devel cmake rust git \
  qt6-base qt6-declarative qt6-svg qt6-wayland \
  sqlite alsa-lib ffmpeg yt-dlp xdg-desktop-portal procps-ng

git clone https://github.com/jcenters/omamp
cd omamp
./bin/build
cmake --install build --prefix ~/.local
```

The first build takes a few minutes. When it finishes, Omamp is in the app launcher.

### From the Omarchy package repository (once it is accepted)

```bash
sudo pacman -S omamp
```

## 2. Start it

Press `Super + Space`, type **Omamp**, and press Enter. Or run `omamp` in a terminal.

## 3. Add your music

Click the **+** (or the gear icon, once connected) next to a source in the left sidebar.

| Source | What to do |
|---|---|
| **Local** | Click **Add folder**, or press `o`, and pick your music folder. |
| **YouTube Music** | Sign in to YouTube Music in Chrome or Chromium first, then click **Connect**. Omamp reads that login for you, so there is nothing to paste. Your playlists appear in the sidebar. |
| **Plex** | Click **Sign in with Plex.tv PIN**, approve the code in your browser, and Omamp looks for an HTTPS server. For an HTTP-only server on a trusted LAN, enter its full `http://` address explicitly; discovery never downgrades to HTTP. |
| **Jellyfin** | Enter your server address, username, and password. |
| **Navidrome** | Enter your server address, username, and password. |
| **Spotify / SoundCloud** | Open the source and follow the prompts. |

Plex, Jellyfin, and Navidrome audio is fetched inside Omamp so the decoder does not receive your server credentials. Playback can continue for the full track. The current decoder input is not directly seekable: Omamp can restart and skip forward to positions in the first five minutes, but rejects later seek targets rather than re-downloading the entire prefix. A stalled server read may take up to its read timeout to close; at most two private inputs can be open at once.

Press `/` to search. Press Enter to also search the streaming service (YouTube Music shows Songs, Artists, and Albums tabs).

## 4. Play

- **Space** plays or pauses. **Enter** plays the selected track.
- **j / k** (or the arrow keys) move through the list. **g / G** jump to the top or bottom.
- **> / <** skip tracks. **← / →** seek.
- **a** adds a track to the queue, **w** adds it to a playlist (you can create one on the spot).
- Press **?** or **Ctrl+K** to see every shortcut.

## 5. The visualizer

Move your mouse off the Omamp window, or press **Shift+V**, and the whole window becomes a dot-matrix display with the track title scrolling across the top. It has eight modes.

- **v** or a right-click: next mode.
- **1 – 8**: pick a mode directly.
- **Alt+V**: cycle automatically.
- **Esc** or a click: back to the library.

## 6. Optional: Omarchy integration

Show what is playing in the top bar:

```bash
omarchy plugin enable omarchy.media
omarchy bar move omarchy.media --section centerBegin --index 0
```

Switch visualizers from any window by adding these to `~/.config/hypr/bindings.lua`:

```lua
o.bind("SUPER + ALT + V", "Omamp next visualizer", "omamp visualizer next")
o.bind("SUPER + ALT + SHIFT + V", "Omamp previous visualizer", "omamp visualizer prev")
```

## Troubleshooting

- **YouTube Music will not connect:** make sure you are signed in to YouTube Music in Chrome or Chromium, then try again.
- **No sound:** check that PipeWire is running (`wpctl status`).
- **Report a bug:** https://github.com/jcenters/omamp/issues
