use std::fs;
use std::path::Path;
use std::process::Command;
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};
use sha1::{Digest, Sha1};

use crate::model::{ServiceConfig, ServiceKind, Track};

const YTM_ORIGIN: &str = "https://music.youtube.com";
const YTM_UA: &str =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(15))
        .build()
}

fn web_remix_context() -> Value {
    json!({
        "client": {
            "clientName": "WEB_REMIX",
            "clientVersion": "1.20241120.01.00",
            "hl": "en",
            "gl": "US"
        }
    })
}

/// Parses either a raw HTTP `Cookie:` header string or a Netscape `cookies.txt` file
/// into a clean `name=value; ...` cookie header.
fn resolve_cookie_header(input: &str) -> String {
    let trimmed = input.trim();
    if trimmed.is_empty() {
        return String::new();
    }
    if Path::new(trimmed).is_file() {
        if let Ok(content) = fs::read_to_string(trimmed) {
            let mut pairs = Vec::new();
            for line in content.lines() {
                let l = line.trim();
                if l.is_empty() || l.starts_with('#') {
                    continue;
                }
                let cols: Vec<&str> = l.split('\t').collect();
                if cols.len() >= 7 {
                    let domain = cols[0];
                    if domain.contains("youtube.com") || domain.contains("google.com") {
                        pairs.push(format!("{}={}", cols[5], cols[6]));
                    }
                }
            }
            if !pairs.is_empty() {
                return pairs.join("; ");
            }
        }
    }
    trimmed
        .strip_prefix("Cookie:")
        .or_else(|| trimmed.strip_prefix("cookie:"))
        .unwrap_or(trimmed)
        .trim()
        .to_string()
}

fn extract_sapisid(cookie_header: &str) -> Option<String> {
    for part in cookie_header.split(';') {
        let (k, v) = part.trim().split_once('=')?;
        let key = k.trim();
        if key == "SAPISID" || key == "__Secure-3PAPISID" || key == "__Secure-1PAPISID" {
            let val = v.trim();
            if !val.is_empty() {
                return Some(val.to_string());
            }
        }
    }
    None
}

fn sapisid_auth_header(cookie_header: &str) -> Option<String> {
    let sapisid = extract_sapisid(cookie_header)?;
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let mut hasher = Sha1::new();
    hasher.update(format!("{ts} {sapisid} {YTM_ORIGIN}"));
    let hash = format!("{:x}", hasher.finalize());
    Some(format!("SAPISIDHASH {ts}_{hash}"))
}

fn innertube_post(endpoint: &str, body: Value, cookie_header: &str) -> Result<Value, String> {
    let url = format!("{YTM_ORIGIN}/youtubei/v1/{endpoint}?prettyPrint=false");
    let mut req = http_agent()
        .post(&url)
        .set("Content-Type", "application/json")
        .set("User-Agent", YTM_UA)
        .set("Origin", YTM_ORIGIN)
        .set("Referer", &format!("{YTM_ORIGIN}/"))
        .set("X-YouTube-Client-Name", "67")
        .set("X-YouTube-Client-Version", "1.20241120.01.00");

    if !cookie_header.is_empty() {
        req = req.set("Cookie", cookie_header);
        if let Some(auth) = sapisid_auth_header(cookie_header) {
            req = req
                .set("Authorization", &auth)
                .set("X-Origin", YTM_ORIGIN);
        }
    }

    let resp = req
        .send_json(body)
        .map_err(|e| format!("YouTube Music API request failed: {e}"))?;
    resp.into_json()
        .map_err(|e| format!("YouTube Music response decode failed: {e}"))
}

/// Connects YouTube Music.
/// - `cookie_or_path`: optional raw `Cookie:` header from music.youtube.com or path to a `cookies.txt`
///   file (enables loading your own Liked Music and YouTube Music playlists).
/// - Leave blank for public YouTube Music song search & playback via `yt-dlp`.
pub fn connect(cookie_or_path: &str) -> Result<ServiceConfig, String> {
    let ok = Command::new("yt-dlp")
        .arg("--version")
        .output()
        .map(|o| o.status.success())
        .unwrap_or(false);
    if !ok {
        return Err("yt-dlp is not installed on PATH (install yt-dlp to enable YouTube Music)".into());
    }

    let cookie_header = resolve_cookie_header(cookie_or_path);
    let has_auth = sapisid_auth_header(&cookie_header).is_some();
    if !cookie_or_path.trim().is_empty() && !has_auth {
        return Err(
            "To load your YouTube Music playlists, paste a Cookie header from music.youtube.com (containing SAPISID) or a cookies.txt path — or leave blank for public YouTube Music search."
                .into(),
        );
    }

    let label = if has_auth {
        "Signed in (Cookie)".to_string()
    } else {
        "YouTube Music (Search)".to_string()
    };

    Ok(ServiceConfig {
        service: ServiceKind::YouTubeMusic,
        server_url: YTM_ORIGIN.to_string(),
        username: label,
        token: cookie_header,
        extra: json!({ "authenticated": has_auth }),
    })
}

/// Fetches the user's own Liked Music (`VLLM`) when authenticated with a YouTube Music cookie.
/// Returns an empty list (never random videos) when not signed in so the user can search cleanly.
pub fn fetch_library(cfg: &ServiceConfig) -> Result<Vec<Track>, String> {
    if cfg.token.trim().is_empty() {
        return Ok(Vec::new());
    }
    let body = json!({
        "context": web_remix_context(),
        "browseId": "VLLM"
    });
    let data = innertube_post("browse", body, &cfg.token)?;
    Ok(extract_tracks(&data, 200))
}

/// Fetches the user's personal YouTube Music playlists as `(playlist_name, tracks)` pairs.
pub fn fetch_user_playlists(cfg: &ServiceConfig) -> Result<Vec<(String, Vec<Track>)>, String> {
    if cfg.token.trim().is_empty() {
        return Ok(Vec::new());
    }
    let body = json!({
        "context": web_remix_context(),
        "browseId": "FEmusic_liked_playlists"
    });
    let data = innertube_post("browse", body, &cfg.token)?;
    let mut playlist_refs = Vec::new();
    collect_playlist_refs(&data, &mut playlist_refs);

    let mut out = Vec::new();
    for (title, browse_id) in playlist_refs.into_iter().take(12) {
        let pbody = json!({
            "context": web_remix_context(),
            "browseId": browse_id
        });
        if let Ok(pdata) = innertube_post("browse", pbody, &cfg.token) {
            let tracks = extract_tracks(&pdata, 100);
            if !tracks.is_empty() {
                out.push((title, tracks));
            }
        }
    }
    Ok(out)
}

/// Searches official YouTube Music **Songs** via YouTube Music's Innertube `WEB_REMIX` API
/// (returns official music tracks with artist, album, cover art, and duration — never random YouTube videos).
pub fn search(cfg: Option<&ServiceConfig>, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    let q = query.trim();
    if q.is_empty() {
        return Ok(Vec::new());
    }
    let cookie = cfg.map(|c| c.token.as_str()).unwrap_or("");
    let body = json!({
        "context": web_remix_context(),
        "query": q,
        // Official YouTube Music "Songs" filter param.
        "params": "EgWKAQIIAWoKEAMQBBAJEAoQBQ%3D%3D"
    });
    let data = innertube_post("search", body, cookie)?;
    let tracks = extract_tracks(&data, limit.clamp(1, 50));
    Ok(tracks)
}

/// Returns a `ytdlp://` stream reference so `AudioEngine` pipes `yt-dlp -o -` directly into
/// `ffmpeg` (avoiding Google's HTTP 403 rejection of raw ffmpeg URL fetches).
pub fn resolve_stream(_cfg: Option<&ServiceConfig>, video_id: &str) -> Result<String, String> {
    let target = if video_id.starts_with("http://") || video_id.starts_with("https://") {
        video_id.to_string()
    } else {
        format!("{YTM_ORIGIN}/watch?v={video_id}")
    };
    Ok(format!("ytdlp://{target}"))
}

pub fn resolve_search_audio_url(query: &str) -> Result<String, String> {
    let hits = search(None, query, 1)?;
    let first = hits
        .into_iter()
        .next()
        .ok_or_else(|| "No matching YouTube Music song found".to_string())?;
    resolve_stream(None, &first.service_track_id)
}

fn extract_tracks(root: &Value, limit: usize) -> Vec<Track> {
    let mut renderers = Vec::new();
    collect_renderers(root, &mut renderers);
    let mut out = Vec::new();
    let mut seen = std::collections::HashSet::new();

    for r in renderers {
        if out.len() >= limit {
            break;
        }
        if let Some(t) = parse_responsive_item(r) {
            if seen.insert(t.service_track_id.clone()) {
                out.push(t);
            }
        }
    }
    out
}

fn collect_renderers<'a>(val: &'a Value, out: &mut Vec<&'a Value>) {
    match val {
        Value::Object(map) => {
            if let Some(r) = map.get("musicResponsiveListItemRenderer") {
                out.push(r);
            }
            for v in map.values() {
                collect_renderers(v, out);
            }
        }
        Value::Array(arr) => {
            for v in arr {
                collect_renderers(v, out);
            }
        }
        _ => {}
    }
}

fn collect_playlist_refs(val: &Value, out: &mut Vec<(String, String)>) {
    match val {
        Value::Object(map) => {
            if let Some(r) = map.get("musicTwoRowItemRenderer") {
                let browse_id = r["navigationEndpoint"]["browseEndpoint"]["browseId"]
                    .as_str()
                    .unwrap_or("");
                if browse_id.starts_with("VL") && browse_id != "VLLM" {
                    let title = join_runs(&r["title"]["runs"]);
                    if !title.is_empty() && !out.iter().any(|(_, id)| id == browse_id) {
                        out.push((title, browse_id.to_string()));
                    }
                }
            }
            for v in map.values() {
                collect_playlist_refs(v, out);
            }
        }
        Value::Array(arr) => {
            for v in arr {
                collect_playlist_refs(v, out);
            }
        }
        _ => {}
    }
}

fn parse_responsive_item(r: &Value) -> Option<Track> {
    let video_id = r["playlistItemData"]["videoId"]
        .as_str()
        .or_else(|| {
            r["overlay"]["musicItemThumbnailOverlayRenderer"]["content"]["musicPlayButtonRenderer"]
                ["playNavigationEndpoint"]["watchEndpoint"]["videoId"]
                .as_str()
        })?
        .to_string();

    let flex = r["flexColumns"].as_array()?;
    let title = flex
        .first()
        .map(|c| join_runs(&c["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"]))
        .filter(|s| !s.is_empty())?;

    let mut artist = String::new();
    let mut album = String::new();
    let mut duration_ms = 0_u64;

    if let Some(meta_col) = flex.get(1) {
        if let Some(runs) = meta_col["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"].as_array() {
            let mut parts: Vec<String> = Vec::new();
            let mut current = String::new();
            for run in runs {
                let txt = run["text"].as_str().unwrap_or("");
                if txt.trim() == "•" || txt.trim() == "·" {
                    if !current.trim().is_empty() {
                        parts.push(current.trim().to_string());
                        current.clear();
                    }
                } else {
                    current.push_str(txt);
                }
            }
            if !current.trim().is_empty() {
                parts.push(current.trim().to_string());
            }

            // Filter out leading "Song" / "Video" labels if present.
            if parts
                .first()
                .is_some_and(|p| p.eq_ignore_ascii_case("song") || p.eq_ignore_ascii_case("video"))
            {
                parts.remove(0);
            }
            if let Some(last) = parts.last() {
                if let Some(ms) = parse_mm_ss(last) {
                    duration_ms = ms;
                    parts.pop();
                }
            }
            if !parts.is_empty() {
                artist = parts[0].clone();
            }
            if parts.len() >= 2 {
                album = parts[1].clone();
            }
        }
    }

    if duration_ms == 0 {
        if let Some(fixed) = r["fixedColumns"].as_array() {
            for col in fixed {
                let txt = join_runs(&col["musicResponsiveListItemFixedColumnRenderer"]["text"]["runs"]);
                if let Some(ms) = parse_mm_ss(&txt) {
                    duration_ms = ms;
                    break;
                }
            }
        }
    }

    if artist.is_empty() {
        artist = String::from("YouTube Music");
    }

    let art_url = r["thumbnail"]["musicThumbnailRenderer"]["thumbnail"]["thumbnails"]
        .as_array()
        .and_then(|arr| arr.last())
        .and_then(|t| t["url"].as_str())
        .map(str::to_string)
        .unwrap_or_else(|| format!("https://i.ytimg.com/vi/{video_id}/hqdefault.jpg"));

    Some(Track {
        id: Track::make_id(ServiceKind::YouTubeMusic, &video_id),
        service: ServiceKind::YouTubeMusic,
        service_track_id: video_id.clone(),
        title,
        artist,
        album,
        duration_ms,
        track_number: None,
        year: None,
        art_url,
        stream_ref: format!("ytm:{video_id}"),
        bitrate_kbps: Some(160),
        sample_rate_hz: Some(48000),
        format: "YTM".into(),
    })
}

fn join_runs(runs: &Value) -> String {
    runs.as_array()
        .map(|arr| {
            arr.iter()
                .filter_map(|r| r["text"].as_str())
                .collect::<String>()
                .trim()
                .to_string()
        })
        .unwrap_or_default()
}

fn parse_mm_ss(s: &str) -> Option<u64> {
    let parts: Vec<&str> = s.trim().split(':').collect();
    match parts.len() {
        2 => {
            let m: u64 = parts[0].parse().ok()?;
            let sec: u64 = parts[1].parse().ok()?;
            Some((m * 60 + sec) * 1000)
        }
        3 => {
            let h: u64 = parts[0].parse().ok()?;
            let m: u64 = parts[1].parse().ok()?;
            let sec: u64 = parts[2].parse().ok()?;
            Some((h * 3600 + m * 60 + sec) * 1000)
        }
        _ => None,
    }
}
