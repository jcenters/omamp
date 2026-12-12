use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{ServiceConfig, ServiceKind, Track};
use crate::services::ytm;

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(15))
        .build()
}

/// Configures Spotify via either a Web API OAuth access token (for library/search)
/// or Client ID (for PKCE OAuth setup). Audio streams resolve through YouTube Music
/// matching (Soranix Spotify-Free style) or a configured librespot daemon.
pub fn connect(client_id: &str, access_token: &str) -> Result<ServiceConfig, String> {
    let cid = client_id.trim();
    let tok = access_token.trim();
    if cid.is_empty() && tok.is_empty() {
        return Err("Provide a Spotify OAuth access token or Client ID".into());
    }

    let mut username = String::from("Spotify");
    if !tok.is_empty() {
        let resp = http_agent()
            .get("https://api.spotify.com/v1/me")
            .set("Authorization", &format!("Bearer {tok}"))
            .call()
            .map_err(|e| format!("Spotify token check failed: {e}"))?;
        let profile: Value = resp.into_json().map_err(|e| e.to_string())?;
        if let Some(name) = profile["display_name"]
            .as_str()
            .or_else(|| profile["id"].as_str())
        {
            username = name.to_string();
        }
    }

    Ok(ServiceConfig {
        service: ServiceKind::Spotify,
        server_url: "https://api.spotify.com/v1".to_string(),
        username,
        token: tok.to_string(),
        extra: json!({
            "client_id": cid,
            "playback_mode": if tok.is_empty() { "pkce_pending" } else { "ytm_match" }
        }),
    })
}

pub fn fetch_library(cfg: &ServiceConfig, limit: usize) -> Result<Vec<Track>, String> {
    if cfg.token.is_empty() {
        return Ok(Vec::new());
    }
    let count = limit.min(50);
    let resp = http_agent()
        .get(&format!("https://api.spotify.com/v1/me/tracks?limit={count}"))
        .set("Authorization", &format!("Bearer {}", cfg.token))
        .call()
        .map_err(|e| format!("Spotify library fetch failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["items"].as_array().cloned().unwrap_or_default();
    Ok(items
        .iter()
        .filter_map(|item| map_track(&item["track"]))
        .collect())
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    if cfg.token.is_empty() || query.trim().is_empty() {
        return Ok(Vec::new());
    }
    let count = limit.min(50);
    let url = format!(
        "https://api.spotify.com/v1/search?type=track&limit={count}&q={}",
        urlencoding::encode(query.trim())
    );
    let resp = http_agent()
        .get(&url)
        .set("Authorization", &format!("Bearer {}", cfg.token))
        .call()
        .map_err(|e| format!("Spotify search failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["tracks"]["items"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(items.iter().filter_map(map_track).collect())
}

/// Resolves playable audio for a Spotify track by matching artist + title on YouTube Music
/// (mirroring Soranix's Spotify Free / no-Widevine approach on Linux aarch64).
pub fn resolve_stream(track: &Track) -> Result<String, String> {
    let query = format!("{} {} audio", track.artist, track.title);
    ytm::resolve_search_audio_url(&query)
}

fn map_track(t: &Value) -> Option<Track> {
    let id = t["id"].as_str()?.to_string();
    let title = t["name"].as_str().unwrap_or("Untitled").to_string();
    let artist = t["artists"]
        .as_array()
        .map(|arr| {
            arr.iter()
                .filter_map(|a| a["name"].as_str())
                .collect::<Vec<_>>()
                .join(", ")
        })
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| "Unknown Artist".to_string());
    let album = t["album"]["name"].as_str().unwrap_or("").to_string();
    let duration_ms = t["duration_ms"].as_u64().unwrap_or(0);
    let track_number = t["track_number"].as_u64().map(|n| n as u32);
    let art_url = t["album"]["images"]
        .as_array()
        .and_then(|imgs| imgs.first())
        .and_then(|i| i["url"].as_str())
        .unwrap_or("")
        .to_string();

    Some(Track {
        id: Track::make_id(ServiceKind::Spotify, &id),
        service: ServiceKind::Spotify,
        service_track_id: id.clone(),
        title,
        artist,
        album,
        duration_ms,
        track_number,
        year: None,
        art_url,
        stream_ref: format!("spotify:track:{id}"),
        bitrate_kbps: Some(256),
        sample_rate_hz: Some(48000),
        format: "SPOTIFY".into(),
    })
}
