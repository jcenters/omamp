use std::process::Command;
use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{ServiceConfig, ServiceKind, Track};

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(15))
        .build()
}

/// Connects SoundCloud via an OAuth token (from soundcloud.com `oauth_token` cookie,
/// matching Soranix) and/or public `client_id` + `yt-dlp` fallback for stream extraction.
pub fn connect(oauth_token: &str, client_id: &str) -> Result<ServiceConfig, String> {
    let tok = oauth_token.trim();
    let cid = client_id.trim();
    let mut username = String::from("SoundCloud");

    if !tok.is_empty() {
        let resp = http_agent()
            .get("https://api-v2.soundcloud.com/me")
            .set("Authorization", &format!("OAuth {tok}"))
            .call()
            .map_err(|e| format!("SoundCloud token verification failed: {e}"))?;
        let me: Value = resp.into_json().map_err(|e| e.to_string())?;
        if let Some(name) = me["username"].as_str() {
            username = name.to_string();
        }
    } else if cid.is_empty() {
        let has_ytdlp = Command::new("yt-dlp")
            .arg("--version")
            .output()
            .map(|o| o.status.success())
            .unwrap_or(false);
        if !has_ytdlp {
            return Err("Provide a SoundCloud OAuth token / Client ID or install yt-dlp".into());
        }
        username = String::from("Public (yt-dlp)");
    }

    Ok(ServiceConfig {
        service: ServiceKind::SoundCloud,
        server_url: "https://api-v2.soundcloud.com".to_string(),
        username,
        token: tok.to_string(),
        extra: json!({ "client_id": cid }),
    })
}

pub fn search(cfg: Option<&ServiceConfig>, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    let q = query.trim();
    if q.is_empty() {
        return Ok(Vec::new());
    }

    if let Some(c) = cfg {
        let cid = c.extra["client_id"].as_str().unwrap_or("");
        if !c.token.is_empty() || !cid.is_empty() {
            let mut url = format!(
                "https://api-v2.soundcloud.com/search/tracks?q={}&limit={}",
                urlencoding::encode(q),
                limit.clamp(1, 50)
            );
            if !cid.is_empty() {
                url.push_str("&client_id=");
                url.push_str(&urlencoding::encode(cid));
            }
            let mut req = http_agent().get(&url);
            if !c.token.is_empty() {
                req = req.set("Authorization", &format!("OAuth {}", c.token));
            }
            if let Ok(resp) = req.call() {
                if let Ok(body) = resp.into_json::<Value>() {
                    let items = body["collection"].as_array().cloned().unwrap_or_default();
                    let mapped: Vec<Track> = items.iter().filter_map(map_api_track).collect();
                    if !mapped.is_empty() {
                        return Ok(mapped);
                    }
                }
            }
        }
    }

    // Fallback via yt-dlp scsearch.
    let count = limit.clamp(1, 20);
    let out = Command::new("yt-dlp")
        .args([
            "--flat-playlist",
            "--dump-json",
            "--no-warnings",
            "--skip-download",
            &format!("scsearch{count}:{q}"),
        ])
        .output()
        .map_err(|e| format!("SoundCloud search failed: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("SoundCloud search failed: {}", err.trim()));
    }

    let stdout = String::from_utf8_lossy(&out.stdout);
    let mut tracks = Vec::new();
    for line in stdout.lines() {
        if let Ok(v) = serde_json::from_str::<Value>(line) {
            if let Some(t) = map_ytdlp_track(&v) {
                tracks.push(t);
            }
        }
    }
    Ok(tracks)
}

pub fn resolve_stream(permalink_or_id: &str) -> Result<String, String> {
    let out = Command::new("yt-dlp")
        .args([
            "-f",
            "bestaudio/best",
            "--get-url",
            "--no-warnings",
            "--no-playlist",
            permalink_or_id,
        ])
        .output()
        .map_err(|e| format!("SoundCloud stream resolve failed: {e}"))?;
    if !out.status.success() {
        let err = String::from_utf8_lossy(&out.stderr);
        return Err(format!("SoundCloud stream resolve failed: {}", err.trim()));
    }
    let url = String::from_utf8_lossy(&out.stdout)
        .lines()
        .next()
        .unwrap_or("")
        .trim()
        .to_string();
    if url.is_empty() {
        return Err("SoundCloud returned no playable stream URL".into());
    }
    Ok(url)
}

fn map_api_track(t: &Value) -> Option<Track> {
    let id = t["id"].as_i64()?.to_string();
    let title = t["title"].as_str().unwrap_or("Untitled").to_string();
    let artist = t["user"]["username"]
        .as_str()
        .unwrap_or("SoundCloud")
        .to_string();
    let duration_ms = t["duration"].as_u64().unwrap_or(0);
    let art_url = t["artwork_url"]
        .as_str()
        .map(|u| u.replace("-large", "-t500x500"))
        .unwrap_or_default();
    let permalink = t["permalink_url"].as_str().unwrap_or("").to_string();

    Some(Track {
        id: Track::make_id(ServiceKind::SoundCloud, &id),
        service: ServiceKind::SoundCloud,
        service_track_id: id,
        title,
        artist,
        album: String::from("SoundCloud"),
        duration_ms,
        track_number: None,
        year: None,
        art_url,
        stream_ref: format!("sc:{permalink}"),
        bitrate_kbps: Some(128),
        sample_rate_hz: Some(44100),
        format: "MP3".into(),
    })
}

fn map_ytdlp_track(v: &Value) -> Option<Track> {
    let url = v["url"]
        .as_str()
        .or_else(|| v["webpage_url"].as_str())?
        .to_string();
    let id = v["id"].as_str().unwrap_or(&url).to_string();
    let title = v["title"].as_str().unwrap_or("Untitled").to_string();
    let artist = v["uploader"]
        .as_str()
        .unwrap_or("SoundCloud")
        .to_string();
    let duration_ms = (v["duration"].as_f64().unwrap_or(0.0) * 1000.0) as u64;
    let art_url = v["thumbnail"].as_str().unwrap_or("").to_string();

    Some(Track {
        id: Track::make_id(ServiceKind::SoundCloud, &id),
        service: ServiceKind::SoundCloud,
        service_track_id: id,
        title,
        artist,
        album: String::from("SoundCloud"),
        duration_ms,
        track_number: None,
        year: None,
        art_url,
        stream_ref: format!("sc:{url}"),
        bitrate_kbps: Some(128),
        sample_rate_hz: Some(44100),
        format: "STREAM".into(),
    })
}
