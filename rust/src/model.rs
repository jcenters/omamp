use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ServiceKind {
    Local,
    Jellyfin,
    Plex,
    Navidrome,
    Spotify,
    #[serde(rename = "ytm")]
    YouTubeMusic,
    SoundCloud,
}

impl ServiceKind {
    pub fn as_str(&self) -> &'static str {
        match self {
            Self::Local => "local",
            Self::Jellyfin => "jellyfin",
            Self::Plex => "plex",
            Self::Navidrome => "navidrome",
            Self::Spotify => "spotify",
            Self::YouTubeMusic => "ytm",
            Self::SoundCloud => "soundcloud",
        }
    }

    pub fn uses_private_stream(self) -> bool {
        matches!(self, Self::Plex | Self::Jellyfin | Self::Navidrome)
    }

    pub fn display_name(&self) -> &'static str {
        match self {
            Self::Local => "Local",
            Self::Jellyfin => "Jellyfin",
            Self::Plex => "Plex",
            Self::Navidrome => "Navidrome",
            Self::Spotify => "Spotify",
            Self::YouTubeMusic => "YouTube Music",
            Self::SoundCloud => "SoundCloud",
        }
    }

    pub fn from_str_loose(s: &str) -> Option<Self> {
        match s.trim().to_ascii_lowercase().as_str() {
            "local" | "files" => Some(Self::Local),
            "jellyfin" => Some(Self::Jellyfin),
            "plex" => Some(Self::Plex),
            "navidrome" | "subsonic" => Some(Self::Navidrome),
            "spotify" => Some(Self::Spotify),
            "ytm" | "youtube" | "youtubemusic" | "youtube_music" => Some(Self::YouTubeMusic),
            "soundcloud" | "sc" => Some(Self::SoundCloud),
            _ => None,
        }
    }

    pub fn all() -> &'static [ServiceKind] {
        &[
            Self::Local,
            Self::Jellyfin,
            Self::Plex,
            Self::Navidrome,
            Self::Spotify,
            Self::YouTubeMusic,
            Self::SoundCloud,
        ]
    }
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct Track {
    pub id: String,
    pub service: ServiceKind,
    pub service_track_id: String,
    pub title: String,
    pub artist: String,
    pub album: String,
    pub duration_ms: u64,
    pub track_number: Option<u32>,
    pub year: Option<u32>,
    pub art_url: String,
    pub stream_ref: String,
    pub bitrate_kbps: Option<u32>,
    pub sample_rate_hz: Option<u32>,
    pub format: String,
}

impl Track {
    pub fn clear_private_locations(&mut self) {
        if self.service.uses_private_stream() {
            self.stream_ref.clear();
            self.art_url.clear();
        }
    }

    pub fn make_id(service: ServiceKind, service_track_id: &str) -> String {
        format!("{}:{}", service.as_str(), service_track_id)
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Playlist {
    pub id: String,
    pub name: String,
    pub track_count: usize,
    pub services: Vec<ServiceKind>,
    pub updated_at: i64,
    #[serde(default)]
    pub remote_id: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum RepeatMode {
    Off,
    All,
    One,
}

impl RepeatMode {
    pub fn next(self) -> Self {
        match self {
            Self::Off => Self::All,
            Self::All => Self::One,
            Self::One => Self::Off,
        }
    }

    pub fn as_str(self) -> &'static str {
        match self {
            Self::Off => "off",
            Self::All => "all",
            Self::One => "one",
        }
    }

    pub fn from_str_loose(s: &str) -> Self {
        match s.trim().to_ascii_lowercase().as_str() {
            "all" | "playlist" => Self::All,
            "one" | "track" => Self::One,
            _ => Self::Off,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EqSettings {
    pub enabled: bool,
    pub preamp_db: f32,
    pub bands_db: [f32; 10],
    pub preset: String,
}

impl Default for EqSettings {
    fn default() -> Self {
        Self {
            enabled: true,
            preamp_db: 0.0,
            bands_db: [0.0; 10],
            preset: "Flat".to_string(),
        }
    }
}

impl EqSettings {
    pub const FREQUENCIES: [f32; 10] = [
        32.0, 64.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0,
    ];

    pub fn preset_bands(name: &str) -> Option<[f32; 10]> {
        match name.to_ascii_lowercase().as_str() {
            "flat" => Some([0.0; 10]),
            "bass boost" => Some([6.0, 5.0, 3.5, 1.5, 0.0, 0.0, 0.0, 0.5, 1.0, 1.0]),
            "rock" => Some([4.5, 3.0, 1.5, -1.0, -1.5, 0.5, 2.5, 3.5, 4.0, 4.0]),
            "electronic" => Some([5.0, 4.0, 1.5, 0.0, -1.5, 1.0, 1.5, 3.0, 4.5, 5.0]),
            "jazz" => Some([2.5, 1.5, 0.5, 1.5, -1.0, -1.0, 0.5, 1.5, 2.5, 3.0]),
            "classical" => Some([3.0, 2.0, 1.0, 0.0, 0.0, 0.0, -1.0, -1.5, 1.5, 3.0]),
            "vocal" => Some([-2.0, -1.5, 0.0, 2.0, 4.0, 4.0, 2.5, 1.0, -0.5, -1.5]),
            "loudness" => Some([5.0, 3.5, 0.0, -1.0, -2.0, -1.0, 0.5, 2.0, 4.0, 4.5]),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct LyricsLine {
    pub time_ms: Option<u64>,
    pub text: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct LyricsResult {
    pub synced: bool,
    pub source: String,
    pub lines: Vec<LyricsLine>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ServiceStatus {
    pub service: ServiceKind,
    pub display_name: String,
    pub connected: bool,
    pub status_text: String,
    pub server_url: String,
    pub username: String,
    pub track_count: usize,
    pub capabilities: Vec<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct PlayerSnapshot {
    pub playing: bool,
    pub current_track: Option<Track>,
    pub queue_index: i64,
    pub queue_len: usize,
    pub position_ms: u64,
    pub duration_ms: u64,
    pub volume: f32,
    pub muted: bool,
    pub balance: f32,
    pub shuffle: bool,
    pub repeat: RepeatMode,
    pub eq: EqSettings,
    pub spectrum: Vec<f32>,
    pub level_left: f32,
    pub level_right: f32,
    pub status_message: String,
}

impl Default for PlayerSnapshot {
    fn default() -> Self {
        Self {
            playing: false,
            current_track: None,
            queue_index: -1,
            queue_len: 0,
            position_ms: 0,
            duration_ms: 0,
            volume: 0.85,
            muted: false,
            balance: 0.0,
            shuffle: false,
            repeat: RepeatMode::Off,
            eq: EqSettings::default(),
            spectrum: vec![0.0; 32],
            level_left: 0.0,
            level_right: 0.0,
            status_message: String::new(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ServiceConfig {
    pub service: ServiceKind,
    pub server_url: String,
    pub username: String,
    pub token: String,
    pub extra: serde_json::Value,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct BrowseCard {
    pub kind: String,      // "artist" | "album" | "playlist"
    pub service: String,   // "ytm" | "plex" | "jellyfin" | "spotify" | "navidrome"
    pub browse_id: String,
    pub title: String,
    pub subtitle: String,
    pub art_url: String,
}
