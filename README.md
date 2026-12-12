# Omamp

![Omamp on Omarchy](docs/screenshot.png)

**Omamp** is an Omarchy-native, Electron-free multi-service desktop music player inspired by [Soranix](https://github.com/mixooo/Soranix), built with a **Rust core** (`omamp-core`) and a **Qt Quick (QML)** desktop UI plus an **Omarchy shell menu bar plugin**.

## Architecture

- **Rust backend (`rust/`):**
  - Real-time audio playback pipeline (`ffmpeg` PCM decoding + native `cpal` ALSA/PipeWire output, with automatic headless fallback for CI/offscreen testing)
  - Pure-Rust DSP: 10-band biquad peaking equalizer (32 Hz–16 kHz, preamp, 8 presets) + 32-band logarithmic FFT spectrum analyzer + stereo VU
  - SQLite persistence (`~/.local/share/omamp/omamp.db`) for local library index, service configs, EQ settings, and cross-service mixed playlists
  - Synced lyrics via local `.lrc` sidecars and [LRCLIB](https://lrclib.net)
  - Unix domain socket IPC (`$XDG_RUNTIME_DIR/omamp.sock`) for headless CLI and bar control
  - All 7 music sources scaffolded and wired:
    - **Local files** (`lofty` metadata, embedded + folder cover art, `.lrc` lyrics, native `xdg-desktop-portal` folder picker)
    - **Jellyfin** (username/password or API key auth, library sync, search, direct streaming)
    - **Plex** (direct URL + `X-Plex-Token` and Plex.tv PIN sign-in, music library discovery, search, direct streaming)
    - **Navidrome / OpenSubsonic** (salted MD5 token auth, library sync, search, direct streaming)
    - **Spotify** (Web API library & search + native `yt-dlp` audio stream matching with no Electron or Widevine)
    - **YouTube Music** (`yt-dlp` search & direct audio streaming, optional browser cookie profile)
    - **SoundCloud** (OAuth token / public `client_id` / `yt-dlp` fallback)
- **Qt Quick frontend (`src/`):**
  - Live Omarchy theme matching (`~/.local/state/omarchy/current/theme/colors.toml`, light and dark modes, Hyprland corner rounding via event socket)
  - Live Omarchy language & RTL mirroring (`~/.config/omarchy/language`)
  - Native **MPRIS2 D-Bus** (`org.mpris.MediaPlayer2.omamp`) for hardware media keys and shell integration
- **Omarchy Bar Plugin (`plugin/` -> `~/.config/omarchy/plugins/josh.omamp/`):**
  - Event-driven Quickshell bar widget backed by Omarchy's MPRIS service (zero polling)
  - Shows now-playing track/artist in the bar, right-click play/pause, scroll skip, and left-click `PopupCard` with cover art, transport buttons, and quick raise/launch

## Keyboard Shortcuts (`cliamp`-compatible)

| Key | Action |
|---|---|
| `Space` / `s` | Play, pause, or stop |
| `>` `.` / `<` `,` | Next or previous track |
| `Left` `Right` / `Shift+Left` `Shift+Right` | Seek 5s or 30s |
| `+` `=` / `-` / `m` | Volume up, down, or mute |
| `z` / `r` | Toggle shuffle or cycle repeat (Off / All / One) |
| `j` `k` / `↑` `↓` / `g` `G` / `Enter` | Navigate track list and play |
| `PageUp` `PageDown` / `Ctrl+U` `Ctrl+D` | Page up or down |
| `/` / `Ctrl+F` | Focus filter or search service |
| `a` / `Shift+A` / `w` / `x` | Queue track, open Queue, add to playlist, or remove |
| `e` / `Alt+E` | Cycle EQ presets (forward / backward) |
| `y` | Toggle synced Lyrics |
| `v` / `Shift+V` | Cycle visualizer style or toggle full-screen LED dot-matrix visualizer |
| `Shift+L` `P` `J` `Y` `S` `C` `N` | Switch source (Local, Plex, Jellyfin, YouTube Music, Spotify, SoundCloud, Navidrome) |
| `b` / `Esc` | Back to All Music / exit full-screen visualizer / clear search |
| `Ctrl+B` / `Ctrl+M` / `o` | Toggle side panel, Mini Mode, or add local music folder |
| `?` / `Ctrl+K` / `F1` | Show or hide keyboard shortcuts |
| `q` / `Ctrl+Q` | Exit full-screen visualizer or quit |

## CLI

```bash
omamp                  # Launch desktop player
omamp ~/Music          # Launch and index a folder
omamp status           # JSON playback snapshot
omamp toggle           # Play / pause
omamp next | prev      # Skip tracks
omamp volume 75        # Set volume (0-100)
omamp mute             # Toggle mute
omamp raise            # Focus the Omamp window
```

## Build, Test & Install

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Install the Omarchy bar plugin:

```bash
mkdir -p ~/.config/omarchy/plugins/josh.omamp
cp -r plugin/* ~/.config/omarchy/plugins/josh.omamp/
omarchy bar put josh.omamp --section right
```
