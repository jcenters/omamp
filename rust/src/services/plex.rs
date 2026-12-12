use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{ServiceConfig, ServiceKind, Track};

const PRODUCT: &str = "Omamp";
const VERSION: &str = "0.1.0";

fn clean_base(url: &str) -> Result<String, String> {
    let mut s = url.trim().to_string();
    if s.is_empty() {
        return Err("Plex server URL is required (e.g. http://192.168.1.101:32400)".into());
    }
    if let Some((before_hash, _)) = s.split_once('#') {
        s = before_hash.to_string();
    }
    if let Some((before_q, _)) = s.split_once('?') {
        s = before_q.to_string();
    }
    if !s.starts_with("http://") && !s.starts_with("https://") {
        s = format!("http://{s}");
    }
    let lower = s.to_ascii_lowercase();
    if let Some(pos) = lower.find("/web") {
        s.truncate(pos);
    }
    Ok(s.trim_end_matches('/').to_string())
}

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(15))
        .build()
}

fn apply_plex_headers(req: ureq::Request, token: &str, client_id: &str) -> ureq::Request {
    let req = req
        .set("Accept", "application/json")
        .set("X-Plex-Product", PRODUCT)
        .set("X-Plex-Version", VERSION)
        .set("X-Plex-Client-Identifier", client_id)
        .set("X-Plex-Platform", "Linux")
        .set("X-Plex-Device", "Omarchy");
    if token.is_empty() {
        req
    } else {
        req.set("X-Plex-Token", token)
    }
}

/// Starts a Plex.tv PIN auth session (returns `{ pin_id, code, auth_url, client_id }`).
pub fn start_pin() -> Result<Value, String> {
    let client_id = format!("omamp-{:08x}", rand::random::<u32>());
    let resp = apply_plex_headers(
        http_agent().post("https://plex.tv/api/v2/pins?strong=true"),
        "",
        &client_id,
    )
    .call()
    .map_err(|e| format!("Plex PIN request failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let id = body["id"].as_i64().unwrap_or(0);
    let code = body["code"].as_str().unwrap_or("").to_string();
    let auth_url = format!(
        "https://app.plex.tv/auth#?clientID={}&code={}&context%5Bdevice%5D%5Bproduct%5D={PRODUCT}",
        urlencoding::encode(&client_id),
        urlencoding::encode(&code)
    );
    Ok(json!({
        "pin_id": id,
        "code": code,
        "auth_url": auth_url,
        "client_id": client_id,
    }))
}

/// Polls a Plex.tv PIN; returns `Some(auth_token)` once the user completes sign-in.
pub fn poll_pin(pin_id: i64, client_id: &str) -> Result<Option<String>, String> {
    let resp = apply_plex_headers(
        http_agent().get(&format!("https://plex.tv/api/v2/pins/{pin_id}")),
        "",
        client_id,
    )
    .call()
    .map_err(|e| format!("Plex PIN poll failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    Ok(body["authToken"]
        .as_str()
        .filter(|s| !s.is_empty())
        .map(str::to_string))
}

/// Connects to a Plex server directly with URL + X-Plex-Token and discovers its Music section.
pub fn connect(server_url: &str, token: &str) -> Result<ServiceConfig, String> {
    let base = clean_base(server_url)?;
    let tok = token.trim();
    if tok.is_empty() {
        return Err("X-Plex-Token is required".into());
    }
    let client_id = format!("omamp-{:08x}", rand::random::<u32>());
    let resp = apply_plex_headers(
        http_agent().get(&format!("{base}/library/sections")),
        tok,
        &client_id,
    )
    .call()
    .map_err(|e| format!("Plex server check failed: {e}"))?;

    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let dirs = body["MediaContainer"]["Directory"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let music_section = dirs
        .iter()
        .find(|d| d["type"].as_str() == Some("artist"))
        .ok_or_else(|| "No Music library section found on this Plex server".to_string())?;

    let section_id = music_section["key"].as_str().unwrap_or("1").to_string();
    let section_title = music_section["title"]
        .as_str()
        .unwrap_or("Music")
        .to_string();

    Ok(ServiceConfig {
        service: ServiceKind::Plex,
        server_url: base,
        username: section_title,
        token: tok.to_string(),
        extra: json!({ "section_id": section_id, "client_id": client_id }),
    })
}

pub fn fetch_library(cfg: &ServiceConfig, limit: usize) -> Result<Vec<Track>, String> {
    let base = cfg.server_url.trim_end_matches('/');
    let sec = cfg.extra["section_id"].as_str().unwrap_or("1");
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!(
        "{base}/library/sections/{sec}/all?type=10&X-Plex-Container-Start=0&X-Plex-Container-Size={limit}"
    );
    let resp = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id)
        .call()
        .map_err(|e| format!("Plex library fetch failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["MediaContainer"]["Metadata"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(items.iter().filter_map(|m| map_track(cfg, m)).collect())
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    if query.trim().is_empty() {
        return fetch_library(cfg, limit);
    }
    let base = cfg.server_url.trim_end_matches('/');
    let sec = cfg.extra["section_id"].as_str().unwrap_or("1");
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!(
        "{base}/library/sections/{sec}/search?type=10&query={}&X-Plex-Container-Start=0&X-Plex-Container-Size={limit}",
        urlencoding::encode(query.trim())
    );
    let resp = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id)
        .call()
        .map_err(|e| format!("Plex search failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["MediaContainer"]["Metadata"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(items.iter().filter_map(|m| map_track(cfg, m)).collect())
}

fn map_track(cfg: &ServiceConfig, m: &Value) -> Option<Track> {
    let rating_key = m["ratingKey"].as_str()?.to_string();
    let title = m["title"].as_str().unwrap_or("Untitled").to_string();
    let artist = m["originalTitle"]
        .as_str()
        .or_else(|| m["grandparentTitle"].as_str())
        .unwrap_or("Unknown Artist")
        .to_string();
    let album = m["parentTitle"].as_str().unwrap_or("").to_string();
    let duration_ms = m["duration"].as_u64().unwrap_or(0);
    let track_number = m["index"].as_u64().map(|n| n as u32);
    let year = m["year"].as_u64().map(|y| y as u32);

    let media = m["Media"].as_array().and_then(|a| a.first());
    let part_key = media
        .and_then(|md| md["Part"].as_array())
        .and_then(|p| p.first())
        .and_then(|p| p["key"].as_str());
    let bitrate_kbps = media
        .and_then(|md| md["bitrate"].as_u64())
        .map(|b| b as u32);
    let format = media
        .and_then(|md| md["audioCodec"].as_str())
        .unwrap_or("STREAM")
        .to_ascii_uppercase();

    let base = cfg.server_url.trim_end_matches('/');
    let tok = urlencoding::encode(&cfg.token);
    let thumb = m["thumb"].as_str().or_else(|| m["parentThumb"].as_str());
    let art_url = thumb
        .map(|t| format!("{base}{t}?X-Plex-Token={tok}"))
        .unwrap_or_default();
    let stream_ref = part_key
        .map(|k| format!("{base}{k}?X-Plex-Token={tok}"))
        .unwrap_or_else(|| format!("{base}/library/metadata/{rating_key}?X-Plex-Token={tok}"));

    Some(Track {
        id: Track::make_id(ServiceKind::Plex, &rating_key),
        service: ServiceKind::Plex,
        service_track_id: rating_key,
        title,
        artist,
        album,
        duration_ms,
        track_number,
        year,
        art_url,
        stream_ref,
        bitrate_kbps,
        sample_rate_hz: None,
        format,
    })
}
