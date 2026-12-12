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

## Keyboard Shortcuts

| Key | Action |
|---|---|
| `Space` | Play or pause |
| `N` / `P` | Next or previous track |
| `S` / `R` | Toggle shuffle or cycle repeat (Off / All / One) |
| `+` / `-` / `M` | Volume up, down, or mute |
| `/` | Focus search (Enter runs remote service search) |
| `V` / `L` / `E` / `U` | Switch side panel to Now Playing, Lyrics, EQ, or Queue |
| `D` / `W` | Toggle side panel or compact Mini Mode |
| `?` / `F1` | Show or hide keyboard shortcuts |
| `Q` / `Ctrl+Q` | Quit |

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
