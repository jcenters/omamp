use std::process::Command;

use serde_json::{json, Value};

use crate::model::{ServiceConfig, ServiceKind, Track};

fn normalize_browser(raw: &str) -> String {
    let lower = raw.trim().to_ascii_lowercase();
    match lower.as_str() {
        "" => String::new(),
        "google chrome" | "chrome" => "chrome".to_string(),
        "chromium" => "chromium".to_string(),
        "brave" | "brave browser" => "brave".to_string(),
        "firefox" | "mozilla firefox" => "firefox".to_string(),
        "edge" | "microsoft edge" => "edge".to_string(),
        "vivaldi" => "vivaldi".to_string(),
        "opera" => "opera".to_string(),
        other => other.to_string(),
    }
}

/// Configures YouTube Music. Uses `yt-dlp` for metadata search and direct audio stream
/// extraction, with optional browser cookie profile (e.g. `chromium`, `chrome`, `firefox`).
pub fn connect(cookies_from_browser: &str) -> Result<ServiceConfig, String> {
    let ok = Command::new("yt-dlp")
        .arg("--version")
        .output()
        .map(|o| o.status.success())
        .unwrap_or(false);
    if !ok {
        return Err("yt-dlp is not installed on PATH (install yt-dlp to enable YouTube Music)".into());
    }
    let browser = normalize_browser(cookies_from_browser);
    let label = if browser.is_empty() {
        "Public (yt-dlp)".to_string()
    } else {
        format!("Cookies: {browser}")
    };
    Ok(ServiceConfig {
        service: ServiceKind::YouTubeMusic,
        server_url: "https://music.youtube.com".to_string(),
        username: label,
        token: String::new(),
        extra: json!({ "cookies_from_browser": browser }),
    })
}

/// Fetches a starter discovery mix when connecting or syncing with an empty search box.
pub fn fetch_initial(cfg: Option<&ServiceConfig>, limit: usize) -> Result<Vec<Track>, String> {
    search(cfg, "top music hits official audio", limit)
}

pub fn search(cfg: Option<&ServiceConfig>, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    let q = query.trim();
    if q.is_empty() {
        return Ok(Vec::new());
    }
    let count = limit.clamp(1, 25);
    let browser = cfg
        .and_then(|c| c.extra["cookies_from_browser"].as_str())
        .map(normalize_browser)
        .unwrap_or_default();

    // Run with browser cookies if configured; fall back cleanly to public yt-dlp if the browser
    // profile doesn't exist or its keyring is locked.
    let out = run_ytdlp_search(&browser, q, count).or_else(|err| {
        if !browser.is_empty() {
            run_ytdlp_search("", q, count)
        } else {
            Err(err)
        }
    })?;

    let mut tracks = Vec::new();
    for line in out.lines() {
        if let Ok(v) = serde_json::from_str::<Value>(line) {
            if let Some(t) = map_entry(&v) {
                tracks.push(t);
            }
        }
    }
    Ok(tracks)
}

fn run_ytdlp_search(browser: &str, query: &str, count: usize) -> Result<String, String> {
    let mut cmd = Command::new("yt-dlp");
    cmd.args([
        "--flat-playlist",
        "--dump-json",
        "--no-warnings",
        "--skip-download",
    ]);
    if !browser.is_empty() {
        cmd.args(["--cookies-from-browser", browser]);
    }
    cmd.arg(format!("ytsearch{count}:{query}"));

    let out = cmd
        .output()
        .map_err(|e| format!("Failed to invoke yt-dlp: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("YouTube Music search failed: {}", err.trim()));
    }
    Ok(String::from_utf8_lossy(&out.stdout).to_string())
}

/// Resolves a direct playable audio URL for a YouTube / YouTube Music video ID.
pub fn resolve_stream(cfg: Option<&ServiceConfig>, video_id: &str) -> Result<String, String> {
    let target = if video_id.starts_with("http://") || video_id.starts_with("https://") {
        video_id.to_string()
    } else {
        format!("https://music.youtube.com/watch?v={video_id}")
    };
    let browser = cfg
        .and_then(|c| c.extra["cookies_from_browser"].as_str())
        .map(normalize_browser)
        .unwrap_or_default();

    run_ytdlp_stream(&browser, &target).or_else(|err| {
        if !browser.is_empty() {
            run_ytdlp_stream("", &target)
        } else {
            Err(err)
        }
    })
}

fn run_ytdlp_stream(browser: &str, target: &str) -> Result<String, String> {
    let mut cmd = Command::new("yt-dlp");
    cmd.args([
        "-f",
        "bestaudio[ext=m4a]/bestaudio/best",
        "--get-url",
        "--no-warnings",
        "--no-playlist",
    ]);
    if !browser.is_empty() {
        cmd.args(["--cookies-from-browser", browser]);
    }
    cmd.arg(target);

    let out = cmd
        .output()
        .map_err(|e| format!("Failed to invoke yt-dlp: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("yt-dlp stream resolve failed: {}", err.trim()));
    }
    let url = String::from_utf8_lossy(&out.stdout)
        .lines()
        .next()
        .unwrap_or("")
        .trim()
        .to_string();
    if url.is_empty() {
        return Err("yt-dlp returned no audio stream URL".into());
    }
    Ok(url)
}

pub fn resolve_search_audio_url(query: &str) -> Result<String, String> {
    let out = Command::new("yt-dlp")
        .args([
            "-f",
            "bestaudio[ext=m4a]/bestaudio/best",
            "--get-url",
            "--no-warnings",
            "--no-playlist",
            &format!("ytsearch1:{query}"),
        ])
        .output()
        .map_err(|e| format!("Failed to invoke yt-dlp: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("yt-dlp match failed: {}", err.trim()));
    }
    let url = String::from_utf8_lossy(&out.stdout)
        .lines()
        .next()
        .unwrap_or("")
        .trim()
        .to_string();
    if url.is_empty() {
        return Err("No matching audio stream found".into());
    }
    Ok(url)
}

fn map_entry(v: &Value) -> Option<Track> {
    let id = v["id"].as_str()?.to_string();
    let title = v["title"].as_str().unwrap_or("Untitled").to_string();
    let artist = v["artist"]
        .as_str()
        .or_else(|| v["uploader"].as_str())
        .or_else(|| v["channel"].as_str())
        .unwrap_or("YouTube Music")
        .to_string();
    let album = v["album"].as_str().unwrap_or("YouTube Music").to_string();
    let duration_ms = (v["duration"].as_f64().unwrap_or(0.0) * 1000.0) as u64;
    let art_url = v["thumbnail"]
        .as_str()
        .or_else(|| {
            v["thumbnails"]
                .as_array()
                .and_then(|arr| arr.last())
                .and_then(|t| t["url"].as_str())
        })
        .map(str::to_string)
        .unwrap_or_else(|| format!("https://i.ytimg.com/vi/{id}/hqdefault.jpg"));

    Some(Track {
        id: Track::make_id(ServiceKind::YouTubeMusic, &id),
        service: ServiceKind::YouTubeMusic,
        service_track_id: id.clone(),
        title,
        artist,
        album,
        duration_ms,
        track_number: None,
        year: None,
        art_url,
        stream_ref: format!("ytm:{id}"),
        bitrate_kbps: Some(160),
        sample_rate_hz: Some(48000),
        format: "OPUS".into(),
    })
}
