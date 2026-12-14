pub mod jellyfin;
pub mod local;
pub mod navidrome;
pub mod plex;

// Plex keys and Jellyfin IDs occupy exactly one opaque URL path segment.
fn browse_id(id: &str) -> Result<&str, String> {
    if !id.is_empty() && id.bytes().all(|b| b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_')) {
        Ok(id)
    } else {
        Err("Invalid provider item ID".into())
    }
}
#[cfg(test)]
#[test]
fn provider_browse_ids_are_single_segments() {
    for valid in ["105", "a3bb-2c10", "media_4"] { assert_eq!(browse_id(valid).unwrap(), valid); }
    for invalid in ["", ".", "..", "a/b", "q?x", "a%2Fb"] { assert!(browse_id(invalid).is_err()); }
}

mod private_stream;
pub use private_stream::{open_private_stream, PlaybackSource};
use private_stream::provider_base;
pub mod soundcloud;
pub mod spotify;
pub mod ytm;

use std::path::Path;

use crate::db::Database;
use crate::model::{ServiceKind, ServiceStatus, Track};

pub fn service_statuses(db: &Database) -> Vec<ServiceStatus> {
    let local_folders = db.list_local_folders();
    ServiceKind::all()
        .iter()
        .map(|&service| {
            let track_count = db.count_tracks(service);
            let cfg = db.load_service_config(service);
            let (connected, status_text, server_url, username, capabilities) = match service {
                ServiceKind::Local => (
                    !local_folders.is_empty(),
                    if local_folders.is_empty() {
                        "Add a music folder".to_string()
                    } else {
                        format!("{} folder(s) indexed", local_folders.len())
                    },
                    local_folders.join(", "),
                    String::new(),
                    vec!["FLAC/MP3/M4A/Opus".into(), "Embedded Art".into(), ".lrc Lyrics".into()],
                ),
                ServiceKind::Jellyfin => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| format!("Connected as {}", x.username))
                            .unwrap_or_else(|| "Not connected".into()),
                        c.map(|x| x.server_url.clone()).unwrap_or_default(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["Direct Stream".into(), "Search".into(), "Library Sync".into()],
                    )
                }
                ServiceKind::Plex => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| format!("Connected ({})", x.username))
                            .unwrap_or_else(|| "Not connected".into()),
                        c.map(|x| x.server_url.clone()).unwrap_or_default(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["Plex PIN / Token".into(), "Direct Stream".into(), "Search".into()],
                    )
                }
                ServiceKind::Navidrome => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| format!("Connected as {}", x.username))
                            .unwrap_or_else(|| "Not connected".into()),
                        c.map(|x| x.server_url.clone()).unwrap_or_default(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["OpenSubsonic".into(), "Salted Token".into(), "Direct Stream".into()],
                    )
                }
                ServiceKind::Spotify => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| format!("Connected ({})", x.username))
                            .unwrap_or_else(|| "Not connected".into()),
                        c.map(|x| x.server_url.clone()).unwrap_or_default(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["Web API Library".into(), "Search".into(), "YTM Audio Match".into()],
                    )
                }
                ServiceKind::YouTubeMusic => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| x.username.clone())
                            .unwrap_or_else(|| "Ready via yt-dlp".into()),
                        "https://music.youtube.com".into(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["Search".into(), "Direct Audio".into(), "Browser Cookies".into()],
                    )
                }
                ServiceKind::SoundCloud => {
                    let c = cfg.as_ref();
                    (
                        c.is_some(),
                        c.map(|x| format!("Connected ({})", x.username))
                            .unwrap_or_else(|| "Not connected".into()),
                        "https://soundcloud.com".into(),
                        c.map(|x| x.username.clone()).unwrap_or_default(),
                        vec!["OAuth / Public".into(), "Search".into(), "Streams".into()],
                    )
                }
            };

            ServiceStatus {
                service,
                display_name: service.display_name().to_string(),
                connected,
                status_text,
                server_url,
                username,
                track_count,
                capabilities,
            }
        })
        .collect()
}

pub fn resolve_playable_url(db: &Database, track: &Track) -> Result<PlaybackSource, String> {
    if track.service.uses_private_stream() {
        let cfg = db.load_service_config(track.service).ok_or("Provider is not connected")?;
        return Ok(PlaybackSource::Provider(cfg, track.service_track_id.clone()));
    }
    resolve_public_url(db, track).map(PlaybackSource::Public)
}

fn resolve_public_url(db: &Database, track: &Track) -> Result<String, String> {
    match track.service {
        ServiceKind::Local => {
            if Path::new(&track.stream_ref).exists() {
                Ok(track.stream_ref.clone())
            } else {
                Err(format!("Local file not found: {}", track.stream_ref))
            }
        }
        ServiceKind::Jellyfin | ServiceKind::Plex | ServiceKind::Navidrome => Err("Private provider requires authorization".into()),
        ServiceKind::YouTubeMusic => {
            let cfg = db.load_service_config(ServiceKind::YouTubeMusic);
            let id = track
                .stream_ref
                .strip_prefix("ytm:")
                .unwrap_or(&track.service_track_id);
            ytm::resolve_stream(cfg.as_ref(), id)
        }
        ServiceKind::SoundCloud => {
            let url = track
                .stream_ref
                .strip_prefix("sc:")
                .unwrap_or(&track.stream_ref);
            soundcloud::resolve_stream(url)
        }
        ServiceKind::Spotify => spotify::resolve_stream(track),
    }
}
