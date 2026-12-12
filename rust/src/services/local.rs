use std::fs;
use std::path::{Path, PathBuf};

use lofty::file::{AudioFile, TaggedFileExt};
use lofty::probe::Probe;
use lofty::tag::Accessor;
use sha2::{Digest, Sha256};
use walkdir::WalkDir;

use crate::model::{ServiceKind, Track};

const AUDIO_EXTS: &[&str] = &[
    "mp3", "flac", "m4a", "aac", "ogg", "opus", "wav", "aiff", "aif", "wv", "alac", "webm",
];

pub fn is_audio_file(path: &Path) -> bool {
    path.extension()
        .and_then(|e| e.to_str())
        .map(|e| AUDIO_EXTS.contains(&e.to_ascii_lowercase().as_str()))
        .unwrap_or(false)
}

pub fn scan_folders(folders: &[String], cover_cache_dir: &Path) -> Vec<Track> {
    let _ = fs::create_dir_all(cover_cache_dir);
    let mut tracks = Vec::new();
    for folder in folders {
        let root = Path::new(folder);
        if !root.exists() {
            continue;
        }
        if root.is_file() {
            if let Some(t) = read_track(root, cover_cache_dir) {
                tracks.push(t);
            }
            continue;
        }
        for entry in WalkDir::new(root).follow_links(true).into_iter().flatten() {
            if entry.file_type().is_file() && is_audio_file(entry.path()) {
                if let Some(t) = read_track(entry.path(), cover_cache_dir) {
                    tracks.push(t);
                }
            }
        }
    }
    tracks
}

pub fn read_track(path: &Path, cover_cache_dir: &Path) -> Option<Track> {
    let canonical = fs::canonicalize(path).unwrap_or_else(|_| path.to_path_buf());
    let path_str = canonical.to_string_lossy().to_string();
    let fallback_title = canonical
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or("Unknown Track")
        .to_string();
    let ext = canonical
        .extension()
        .and_then(|e| e.to_str())
        .unwrap_or("AUDIO")
        .to_ascii_uppercase();

    let mut title = fallback_title;
    let mut artist = String::from("Unknown Artist");
    let mut album = canonical
        .parent()
        .and_then(|p| p.file_name())
        .and_then(|n| n.to_str())
        .unwrap_or("Local Music")
        .to_string();
    let mut duration_ms = 0_u64;
    let mut track_number = None;
    let mut year = None;
    let mut bitrate_kbps = None;
    let mut sample_rate_hz = None;
    let mut art_url = String::new();

    if let Ok(tagged) = Probe::open(&canonical).and_then(|p| p.read()) {
        let props = tagged.properties();
        duration_ms = props.duration().as_millis() as u64;
        bitrate_kbps = props.audio_bitrate();
        sample_rate_hz = props.sample_rate();

        if let Some(tag) = tagged.primary_tag().or_else(|| tagged.first_tag()) {
            if let Some(t) = tag.title().filter(|s| !s.trim().is_empty()) {
                title = t.to_string();
            }
            if let Some(a) = tag.artist().filter(|s| !s.trim().is_empty()) {
                artist = a.to_string();
            }
            if let Some(al) = tag.album().filter(|s| !s.trim().is_empty()) {
                album = al.to_string();
            }
            track_number = tag.track();
            year = tag.year();

            if let Some(pic) = tag.pictures().first() {
                if let Some(cached) = cache_embedded_cover(pic.data(), cover_cache_dir) {
                    art_url = format!("file://{}", cached.to_string_lossy());
                }
            }
        }
    }

    if art_url.is_empty() {
        if let Some(sidecar) = find_folder_cover(canonical.parent()) {
            art_url = format!("file://{}", sidecar.to_string_lossy());
        }
    }

    Some(Track {
        id: Track::make_id(ServiceKind::Local, &path_str),
        service: ServiceKind::Local,
        service_track_id: path_str.clone(),
        title,
        artist,
        album,
        duration_ms,
        track_number,
        year,
        art_url,
        stream_ref: path_str,
        bitrate_kbps,
        sample_rate_hz,
        format: ext,
    })
}

fn cache_embedded_cover(bytes: &[u8], cache_dir: &Path) -> Option<PathBuf> {
    if bytes.is_empty() {
        return None;
    }
    let ext = if bytes.starts_with(&[0x89, b'P', b'N', b'G']) {
        "png"
    } else if bytes.starts_with(b"RIFF") {
        "webp"
    } else {
        "jpg"
    };
    let hash = hex::encode_sha256(bytes);
    let dest = cache_dir.join(format!("{hash}.{ext}"));
    if !dest.exists() {
        let _ = fs::create_dir_all(cache_dir);
        fs::write(&dest, bytes).ok()?;
    }
    Some(dest)
}

fn find_folder_cover(dir: Option<&Path>) -> Option<PathBuf> {
    let dir = dir?;
    for name in [
        "cover.jpg",
        "cover.png",
        "folder.jpg",
        "folder.png",
        "front.jpg",
        "album.jpg",
        "Cover.jpg",
        "Folder.jpg",
    ] {
        let p = dir.join(name);
        if p.is_file() {
            return Some(p);
        }
    }
    None
}

mod hex {
    use super::*;
    pub fn encode_sha256(bytes: &[u8]) -> String {
        let digest = Sha256::digest(bytes);
        let mut out = String::with_capacity(16);
        for b in &digest[..8] {
            out.push_str(&format!("{b:02x}"));
        }
        out
    }
}
