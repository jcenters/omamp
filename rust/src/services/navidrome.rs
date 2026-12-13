use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{BrowseCard, ServiceConfig, ServiceKind, Track};

const API_VERSION: &str = "1.16.1";
const CLIENT_NAME: &str = "Omamp";

fn clean_base(url: &str) -> Result<String, String> {
    let s = url.trim().trim_end_matches('/');
    if s.is_empty() {
        return Err("Navidrome / Subsonic server URL is required".into());
    }
    let normalized = if s.starts_with("http://") || s.starts_with("https://") {
        s.to_string()
    } else {
        format!("http://{s}")
    };
    Ok(normalized
        .trim_end_matches("/rest")
        .trim_end_matches('/')
        .to_string())
}

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(15))
        .build()
}

fn make_auth_query(user: &str, token: &str, salt: &str) -> String {
    format!(
        "u={}&t={}&s={}&v={API_VERSION}&c={CLIENT_NAME}&f=json",
        urlencoding::encode(user),
        urlencoding::encode(token),
        urlencoding::encode(salt)
    )
}

/// Connects using Subsonic salted MD5 token authentication; the plaintext password is never stored.
pub fn connect(server_url: &str, username: &str, password: &str) -> Result<ServiceConfig, String> {
    let base = clean_base(server_url)?;
    let user = username.trim();
    if user.is_empty() || password.is_empty() {
        return Err("Navidrome username and password are required".into());
    }
    let salt = format!("{:016x}", rand::random::<u64>());
    let token = format!("{:x}", md5::compute(format!("{password}{salt}")));
    let url = format!("{base}/rest/ping?{}", make_auth_query(user, &token, &salt));
    let resp = http_agent()
        .get(&url)
        .call()
        .map_err(|e| format!("Navidrome ping failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let sub = &body["subsonic-response"];
    if sub["status"].as_str() != Some("ok") {
        let msg = sub["error"]["message"]
            .as_str()
            .unwrap_or("Authentication rejected");
        return Err(format!("Navidrome error: {msg}"));
    }

    Ok(ServiceConfig {
        service: ServiceKind::Navidrome,
        server_url: base,
        username: user.to_string(),
        token,
        extra: json!({ "salt": salt }),
    })
}

pub fn fetch_library(cfg: &ServiceConfig, limit: usize) -> Result<Vec<Track>, String> {
    search(cfg, "", limit)
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    let base = cfg.server_url.trim_end_matches('/');
    let salt = cfg.extra["salt"].as_str().unwrap_or("");
    let auth = make_auth_query(&cfg.username, &cfg.token, salt);
    let url = format!(
        "{base}/rest/search3?{auth}&query={}&songCount={limit}&albumCount=0&artistCount=0",
        urlencoding::encode(query.trim())
    );
    let resp = http_agent()
        .get(&url)
        .call()
        .map_err(|e| format!("Navidrome search failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let songs = body["subsonic-response"]["searchResult3"]["song"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(songs
        .iter()
        .filter_map(|s| map_song(cfg, salt, s))
        .collect())
}

pub fn search_playlists(cfg: &ServiceConfig, query: &str, limit: usize) -> Vec<BrowseCard> {
    let q = query.trim().to_ascii_lowercase();
    if q.is_empty() {
        return Vec::new();
    }
    let base = cfg.server_url.trim_end_matches('/');
    let salt = cfg.extra["salt"].as_str().unwrap_or("");
    let auth = make_auth_query(&cfg.username, &cfg.token, salt);
    let url = format!("{base}/rest/getPlaylists?{auth}");
    let Ok(resp) = http_agent().get(&url).call() else {
        return Vec::new();
    };
    let Ok(body) = resp.into_json::<Value>() else {
        return Vec::new();
    };
    let pls = body["subsonic-response"]["playlists"]["playlist"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let mut out = Vec::new();
    for p in pls {
        if out.len() >= limit {
            break;
        }
        let Some(id) = p["id"].as_str() else {
            continue;
        };
        let title = p["name"].as_str().unwrap_or("").trim().to_string();
        if title.is_empty() || !title.to_ascii_lowercase().contains(&q) {
            continue;
        }
        let count = p["songCount"].as_u64().unwrap_or(0);
        let subtitle = format!("{count} tracks");
        let art_url = p["coverArt"]
            .as_str()
            .map(|cid| {
                format!(
                    "{base}/rest/getCoverArt?{auth}&id={}&size=400",
                    urlencoding::encode(cid)
                )
            })
            .unwrap_or_default();
        out.push(BrowseCard {
            kind: "playlist".to_string(),
            service: "navidrome".to_string(),
            browse_id: id.to_string(),
            title,
            subtitle,
            art_url,
        });
    }
    out
}

pub fn browse_playlist(
    cfg: &ServiceConfig,
    playlist_id: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    let base = cfg.server_url.trim_end_matches('/');
    let salt = cfg.extra["salt"].as_str().unwrap_or("");
    let auth = make_auth_query(&cfg.username, &cfg.token, salt);
    let url = format!(
        "{base}/rest/getPlaylist?{auth}&id={}",
        urlencoding::encode(playlist_id)
    );
    let resp = http_agent()
        .get(&url)
        .call()
        .map_err(|e| format!("Navidrome playlist fetch failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let pl = &body["subsonic-response"]["playlist"];
    let title = pl["name"].as_str().unwrap_or("Playlist").to_string();
    let art_url = pl["coverArt"]
        .as_str()
        .map(|cid| {
            format!(
                "{base}/rest/getCoverArt?{auth}&id={}&size=400",
                urlencoding::encode(cid)
            )
        })
        .unwrap_or_default();
    let entries = pl["entry"].as_array().cloned().unwrap_or_default();
    let tracks: Vec<Track> = entries
        .iter()
        .filter_map(|s| map_song(cfg, salt, s))
        .collect();
    let subtitle = format!("{} tracks", tracks.len());
    Ok((title, subtitle, art_url, tracks))
}

fn map_song(cfg: &ServiceConfig, salt: &str, s: &Value) -> Option<Track> {
    let id = s["id"].as_str()?.to_string();
    let title = s["title"].as_str().unwrap_or("Untitled").to_string();
    let artist = s["artist"]
        .as_str()
        .unwrap_or("Unknown Artist")
        .to_string();
    let album = s["album"].as_str().unwrap_or("").to_string();
    let duration_ms = s["duration"].as_u64().unwrap_or(0) * 1000;
    let track_number = s["track"].as_u64().map(|n| n as u32);
    let year = s["year"].as_u64().map(|y| y as u32);
    let bitrate_kbps = s["bitRate"].as_u64().map(|b| b as u32);
    let format = s["suffix"]
        .as_str()
        .unwrap_or("STREAM")
        .to_ascii_uppercase();

    let base = cfg.server_url.trim_end_matches('/');
    let auth = make_auth_query(&cfg.username, &cfg.token, salt);
    let art_url = s["coverArt"]
        .as_str()
        .map(|cid| {
            format!(
                "{base}/rest/getCoverArt?{auth}&id={}&size=400",
                urlencoding::encode(cid)
            )
        })
        .unwrap_or_default();
    let stream_ref = format!(
        "{base}/rest/stream?{auth}&id={}",
        urlencoding::encode(&id)
    );

    Some(Track {
        id: Track::make_id(ServiceKind::Navidrome, &id),
        service: ServiceKind::Navidrome,
        service_track_id: id,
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
