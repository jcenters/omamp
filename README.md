# Omamp

![Omamp on Omarchy](docs/screenshot.png)

![Omamp Dot-Matrix Idle Visualizer](docs/visualizer.png)

**Omamp** is an Omarchy-native, Electron-free multi-service desktop music player inspired by [Soranix](https://github.com/mixooo/Soranix) and [`cliamp`](https://github.com/bjarneo/cliamp), built with a **Rust core** (`omamp-core`) and a **Qt Quick (QML)** desktop UI plus an **Omarchy shell menu bar plugin**.

## Features

- **Rust backend (`rust/`):**
  - Real-time audio playback pipeline (`ffmpeg` PCM decoding + native `cpal` ALSA/PipeWire output, with automatic headless fallback for CI/offscreen testing)
  - Pure-Rust DSP: 10-band biquad peaking equalizer (32 Hz–16 kHz, preamp, 8 presets) + 32-band logarithmic FFT spectrum analyzer + stereo VU
  - SQLite persistence (`~/.local/share/omamp/omamp.db`) for local library index, service configs, EQ settings, and cross-service mixed playlists
  - Synced lyrics via local `.lrc` sidecars and [LRCLIB](https://lrclib.net)
  - Unix domain socket IPC (`$XDG_RUNTIME_DIR/omamp.sock`) for headless CLI, global keybinds, and Omarchy bar control
  - All 7 music sources wired:
    - **Local files** (`lofty` metadata, embedded + folder cover art, `.lrc` lyrics, native `xdg-desktop-portal` folder picker)
    - **YouTube Music** (automatic `cliamp`-style browser + keyring session cookies, lazy-loaded personal playlists, parallel **Songs / Artists / Albums** search & artist/album drill-down, dual warm `yt-dlp` stream workers with background prefetching)
    - **Plex** (direct URL + `X-Plex-Token` and Plex.tv PIN sign-in with automatic server/token discovery, library sync, search, direct streaming)
    - **Jellyfin** (username/password or API key auth, library sync, search, direct streaming)
    - **Navidrome / OpenSubsonic** (salted MD5 token auth, library sync, search, direct streaming)
    - **Spotify** (Web API library & search + native `yt-dlp` audio stream matching with no Electron or Widevine)
    - **SoundCloud** (OAuth token / public `client_id` / `yt-dlp` fallback)
- **Unified GPU Dot-Matrix Idle Display (`src/dotmatrixdisplay.*`):**
  - Automatically fills the window when unfocused (or pinned via `Shift+V`) with ONE seamless hardware LED dot-matrix board — 5×7 scrolling track marquee, center-out stereo VU rail, progress rail, and 3×5 LED telemetry footer
  - **8 beat-reactive dot-matrix visualizers** (also mirrored in compact form in the Now Playing drawer):
    1. **Spectrum** — mirrored hi-fi cascade with gravity peak embers & beat ripples
    2. **Reactor** — pulsing bass core, rotating 32-spoke polar turbine, expanding beat shockwaves
    3. **Terrain** — 3D scrolling synthwave wireframe audio mountain horizon + segmented sun
    4. **Plasma** — demoscene audio-warped topographic interference field
    5. **Galaxy** — 3D beat-warp starfield + rotating 3-arm spiral nebula
    6. **Waveform** — 3-layer harmonic audio ribbons + stereo Lissajous orbit
    7. **Sparks** — 2D physics particle fountains + beat-triggered fireworks
    8. **Cascade** — FFT-driven digital rain waterfall + beat sonar sweeps
- **Omarchy Native Look & Feel (`src/`):**
  - Live Omarchy theme matching (`~/.local/state/omarchy/current/theme/colors.toml`, light and dark modes, Hyprland corner rounding via event socket)
  - Follows Omarchy's system `monospace` font alias (`omarchy font set`) and language / RTL mirroring (`~/.config/omarchy/language`)
  - Responsive layout that scales down cleanly to narrow/short Hyprland tiles
  - Theme-reactive **Accent Paper** dot-matrix icon template (`share/omamp.svg.tpl`)
  - Native **MPRIS2 D-Bus** (`org.mpris.MediaPlayer2.omamp`)
- **Omarchy Integration:**
  - Publishes MPRIS, so Omarchy's built-in `omarchy.media` bar widget, OSD, and media keys work out of the box
  - Optional **`josh.omamp` bar widget (`plugin/`)**: a compact icon that launches Omamp and switches its dot-matrix visualizer while unfocused (click for the picker, right-click next, scroll to cycle, middle-click to open)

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
| `v` / `Shift+V` / `Alt+V` | Cycle visualizer, pin full-screen idle display, or toggle auto-cycle |
| `1`–`8` | Jump directly to a visualizer mode (while in idle display) |
| `Shift+L` `P` `J` `Y` `S` `C` `N` | Switch source (Local, Plex, Jellyfin, YouTube Music, Spotify, SoundCloud, Navidrome) |
| `b` / `Esc` | Back to All Music / exit idle display / back from artist or album / clear search |
| `Ctrl+B` / `Ctrl+M` / `o` | Toggle side panel, Mini Mode, or add local music folder |
| `?` / `Ctrl+K` / `F1` | Show or hide keyboard shortcuts |
| `q` / `Ctrl+Q` | Exit idle display or quit |

## CLI & Unfocused Control

```bash
omamp                          # Launch desktop player
omamp ~/Music                  # Launch and index a folder
omamp status                   # JSON playback snapshot
omamp toggle                   # Play / pause
omamp next | prev              # Skip tracks
omamp volume 75                # Set volume (0-100)
omamp mute                     # Toggle mute
omamp visualizer next | prev   # Cycle visualizer (works while unfocused)
omamp visualizer terrain       # Jump to a mode (1-8 or name)
omamp visualizer auto          # Toggle 28s auto-cycle in idle mode
omamp raise                    # Focus the Omamp window
```

## Build, Test & Install

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Show now-playing in the bar with Omarchy's built-in widget, and optionally add the Omamp visualizer remote:

```bash
omarchy plugin enable omarchy.media
omarchy bar move omarchy.media --section centerBegin --index 0

mkdir -p ~/.config/omarchy/plugins/josh.omamp
cp -r plugin/* ~/.config/omarchy/plugins/josh.omamp/
omarchy bar put josh.omamp --section right
```

Switch visualizers from anywhere with Hyprland bindings (`~/.config/hypr/bindings.lua`):

```lua
o.bind("SUPER + ALT + V", "Omamp next visualizer", "omamp visualizer next")
o.bind("SUPER + ALT + SHIFT + V", "Omamp previous visualizer", "omamp visualizer prev")
```

Install the themed Accent Paper icon:

```bash
cp share/omamp.svg.tpl ~/.config/omarchy/icons/accent-paper/omamp.svg.tpl
rm -f ~/.local/share/icons/hicolor/scalable/apps/omamp.svg
omarchy icons set accent-paper
```
