use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{BrowseCard, ServiceConfig, ServiceKind, Track};

const CLIENT_NAME: &str = "Omamp";
const CLIENT_VERSION: &str = "0.1.0";

#[cfg(test)]
mod credential_regression {
    use super::*;
    #[test]
    fn unicode_error_text() {
        let msg = "界".repeat(39) + "🙂tail";
        let resp = ureq::Response::new(500, "Error", &msg).unwrap();
        let text = format_ureq_err("fixture", ureq::Error::Status(500, resp));
        assert!(text.starts_with("fixture: HTTP 500"));
    }
    #[test]
    fn public_track_has_no_private_locations() {
        let item = json!({"Id":"7","ImageTags":{"Primary":"art"}});
        let track = map_item(&item).unwrap();
        assert!(track.stream_ref.is_empty() && track.art_url.is_empty());
        assert_eq!(track.service_track_id, "7");
    }
    #[test]
    fn http_requires_explicit_scheme() {
        assert_eq!(clean_base("music.test:8080").unwrap(), "https://music.test:8080");
        assert_eq!(clean_base("http://music.test:8080").unwrap(), "http://music.test:8080");
    }
}

fn clean_base(url: &str) -> Result<String, String> {
    super::provider_base(url, ServiceKind::Jellyfin)
}

fn auth_header(token: Option<&str>, device_id: &str) -> String {
    let mut h = format!(
        "MediaBrowser Client=\"{CLIENT_NAME}\", Device=\"Omarchy\", DeviceId=\"{device_id}\", Version=\"{CLIENT_VERSION}\""
    );
    if let Some(tok) = token.filter(|t| !t.is_empty()) {
        h.push_str(&format!(", Token=\"{tok}\""));
    }
    h
}

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .redirects(0)
        .timeout(Duration::from_secs(15))
        .build()
}

fn format_ureq_err(prefix: &str, err: ureq::Error) -> String {
    match err {
        ureq::Error::Status(401, _) => {
            format!("{prefix}: unauthorized (HTTP 401) — check username, password, or API key")
        }
        ureq::Error::Status(403, _) => {
            format!("{prefix}: forbidden (HTTP 403) — check user permissions or API key")
        }
        ureq::Error::Status(404, _) => {
            format!("{prefix}: endpoint not found (HTTP 404) — check the Jellyfin server URL")
        }
        ureq::Error::Status(code, resp) => {
            let body = resp.into_string().unwrap_or_default();
            let detail = body.trim();
            if detail.is_empty() {
                format!("{prefix}: HTTP {code}")
            } else {
                format!("{prefix}: HTTP {code} ({})", detail.chars().take(120).collect::<String>())
            }
        }
        ureq::Error::Transport(t) => format!("{prefix}: could not reach server ({t})"),
    }
}

/// Connects to Jellyfin using either a username+password (returns access token + user_id)
/// or an existing API key / access token.
pub fn connect(
    server_url: &str,
    username: &str,
    password: &str,
    api_key: &str,
) -> Result<ServiceConfig, String> {
    let base = clean_base(server_url)?;
    let device_id = format!("omamp-{:08x}", rand::random::<u32>());
    let agent = http_agent();

    if !api_key.trim().is_empty() {
        let token = api_key.trim().to_string();
        let auth = auth_header(Some(&token), &device_id);

        // Try /Users (admin API key), then fall back to /Users/Me (user access token).
        let (user_id, resolved_user) = match agent
            .get(&format!("{base}/Users"))
            .set("Accept", "application/json")
            .set("Authorization", &auth)
            .set("X-Emby-Token", &token)
            .call()
        {
            Ok(resp) => {
                let users: Vec<Value> = resp.into_json().map_err(|e| e.to_string())?;
                let matched = users
                    .iter()
                    .find(|u| {
                        username.trim().is_empty()
                            || u["Name"]
                                .as_str()
                                .is_some_and(|n| n.eq_ignore_ascii_case(username.trim()))
                    })
                    .or_else(|| users.first());
                (
                    matched
                        .and_then(|u| u["Id"].as_str())
                        .unwrap_or("")
                        .to_string(),
                    matched
                        .and_then(|u| u["Name"].as_str())
                        .unwrap_or(if username.trim().is_empty() { "API Key" } else { username.trim() })
                        .to_string(),
                )
            }
            Err(_) => {
                let resp = agent
                    .get(&format!("{base}/Users/Me"))
                    .set("Accept", "application/json")
                    .set("Authorization", &auth)
                    .set("X-Emby-Token", &token)
                    .call()
                    .map_err(|e| format_ureq_err("Jellyfin API key check failed", e))?;
                let me: Value = resp.into_json().map_err(|e| e.to_string())?;
                (
                    me["Id"].as_str().unwrap_or("").to_string(),
                    me["Name"]
                        .as_str()
                        .unwrap_or(if username.trim().is_empty() { "Jellyfin" } else { username.trim() })
                        .to_string(),
                )
            }
        };

        return Ok(ServiceConfig {
            service: ServiceKind::Jellyfin,
            server_url: base,
            username: resolved_user,
            token,
            extra: json!({ "user_id": user_id, "device_id": device_id }),
        });
    }

    if username.trim().is_empty() {
        return Err("Provide Jellyfin username & password, or an API key".into());
    }

    let auth = auth_header(None, &device_id);
    let resp = agent
        .post(&format!("{base}/Users/AuthenticateByName"))
        .set("Accept", "application/json")
        .set("Authorization", &auth)
        .set("X-Emby-Authorization", &auth)
        .send_json(json!({
            "Username": username.trim(),
            "Pw": password,
        }))
        .map_err(|e| format_ureq_err("Jellyfin sign-in failed", e))?;

    let body: Value = resp
        .into_json()
        .map_err(|e| format!("Jellyfin auth decode failed: {e}"))?;
    let token = body["AccessToken"]
        .as_str()
        .ok_or_else(|| "Jellyfin did not return an AccessToken".to_string())?
        .to_string();
    let user_id = body["User"]["Id"].as_str().unwrap_or("").to_string();
    let user_name = body["User"]["Name"]
        .as_str()
        .unwrap_or(username.trim())
        .to_string();

    Ok(ServiceConfig {
        service: ServiceKind::Jellyfin,
        server_url: base,
        username: user_name,
        token,
        extra: json!({ "user_id": user_id, "device_id": device_id }),
    })
}

pub fn fetch_library(cfg: &ServiceConfig, limit: usize) -> Result<Vec<Track>, String> {
    query_items(cfg, "", limit)
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    query_items(cfg, query, limit)
}

fn query_items(cfg: &ServiceConfig, search_term: &str, limit: usize) -> Result<Vec<Track>, String> {
    let base = clean_base(&cfg.server_url)?;
    let device_id = cfg.extra["device_id"].as_str().unwrap_or("omamp");
    let user_id = cfg.extra["user_id"].as_str().unwrap_or("");
    if !user_id.is_empty() { super::browse_id(user_id)?; }
    let path = if user_id.is_empty() {
        format!("{base}/Items")
    } else {
        format!("{base}/Users/{user_id}/Items")
    };

    let mut url = format!(
        "{path}?IncludeItemTypes=Audio&Recursive=true&Fields=MediaSources,Artists,AlbumArtist,Album,ProductionYear,IndexNumber&SortBy=AlbumArtist,Album,IndexNumber,SortName&Limit={limit}"
    );
    if !search_term.trim().is_empty() {
        url.push_str("&SearchTerm=");
        url.push_str(&urlencoding::encode(search_term.trim()));
    }

    let auth = auth_header(Some(&cfg.token), device_id);
    let resp = http_agent()
        .get(&url)
        .set("Accept", "application/json")
        .set("Authorization", &auth)
        .set("X-Emby-Token", &cfg.token)
        .call()
        .map_err(|e| format_ureq_err("Jellyfin library request failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["Items"].as_array().cloned().unwrap_or_default();

    Ok(items
        .iter()
        .filter_map(|item| map_item(item))
        .collect())
}

pub fn search_playlists(cfg: &ServiceConfig, query: &str, limit: usize) -> Vec<BrowseCard> {
    let q = query.trim();
    if q.is_empty() {
        return Vec::new();
    }
    let Ok(base) = clean_base(&cfg.server_url) else { return Vec::new(); };
    let device_id = cfg.extra["device_id"].as_str().unwrap_or("omamp");
    let user_id = cfg.extra["user_id"].as_str().unwrap_or("");
    if !user_id.is_empty() && super::browse_id(user_id).is_err() { return Vec::new(); }
    let path = if user_id.is_empty() {
        format!("{base}/Items")
    } else {
        format!("{base}/Users/{user_id}/Items")
    };
    let url = format!(
        "{path}?IncludeItemTypes=Playlist&Recursive=true&Fields=ChildCount&SearchTerm={}&Limit={limit}",
        urlencoding::encode(q)
    );
    let auth = auth_header(Some(&cfg.token), device_id);
    let Ok(resp) = http_agent()
        .get(&url)
        .set("Accept", "application/json")
        .set("Authorization", &auth)
        .set("X-Emby-Token", &cfg.token)
        .call()
    else {
        return Vec::new();
    };
    let Ok(body) = resp.into_json::<Value>() else {
        return Vec::new();
    };
    let items = body["Items"].as_array().cloned().unwrap_or_default();
    items
        .iter()
        .filter_map(|item| {
            let id = item["Id"].as_str()?;
            let title = item["Name"].as_str().unwrap_or("").trim().to_string();
            if title.is_empty() {
                return None;
            }
            let count = item["ChildCount"].as_u64().unwrap_or(0);
            let subtitle = if count > 0 {
                format!("{count} tracks")
            } else {
                "Jellyfin playlist".to_string()
            };
            let art_url = String::new();
            Some(BrowseCard {
                kind: "playlist".to_string(),
                service: "jellyfin".to_string(),
                browse_id: id.to_string(),
                title,
                subtitle,
                art_url,
            })
        })
        .collect()
}

pub fn browse_playlist(
    cfg: &ServiceConfig,
    playlist_id: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    let base = clean_base(&cfg.server_url)?;
    let playlist_id = super::browse_id(playlist_id)?;
    let device_id = cfg.extra["device_id"].as_str().unwrap_or("omamp");
    let user_id = cfg.extra["user_id"].as_str().unwrap_or("");
    if !user_id.is_empty() { super::browse_id(user_id)?; }
    let auth = auth_header(Some(&cfg.token), device_id);

    let mut title = String::from("Playlist");
    let art_url = String::new();
    if !user_id.is_empty() {
        if let Ok(meta_resp) = http_agent()
            .get(&format!("{base}/Users/{user_id}/Items/{playlist_id}"))
            .set("Accept", "application/json")
            .set("Authorization", &auth)
            .set("X-Emby-Token", &cfg.token)
            .call()
        {
            if let Ok(meta) = meta_resp.into_json::<Value>() {
                if let Some(name) = meta["Name"].as_str() {
                    title = name.to_string();
                }
            }
        }
    }

    let mut url = format!(
        "{base}/Playlists/{playlist_id}/Items?Fields=MediaSources,Artists,AlbumArtist,Album,ProductionYear,IndexNumber"
    );
    if !user_id.is_empty() {
        url.push_str(&format!("&UserId={}", urlencoding::encode(user_id)));
    }
    let resp = http_agent()
        .get(&url)
        .set("Accept", "application/json")
        .set("Authorization", &auth)
        .set("X-Emby-Token", &cfg.token)
        .call()
        .map_err(|e| format_ureq_err("Jellyfin playlist fetch failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["Items"].as_array().cloned().unwrap_or_default();
    let tracks: Vec<Track> = items.iter().filter_map(|item| map_item(item)).collect();
    let subtitle = format!("{} tracks", tracks.len());
    Ok((title, subtitle, art_url, tracks))
}

fn map_item(item: &Value) -> Option<Track> {
    let id = item["Id"].as_str()?.to_string();
    let title = item["Name"].as_str().unwrap_or("Untitled").to_string();
    let artist = item["Artists"]
        .as_array()
        .and_then(|arr| {
            let names: Vec<&str> = arr.iter().filter_map(|v| v.as_str()).collect();
            if names.is_empty() {
                None
            } else {
                Some(names.join(", "))
            }
        })
        .or_else(|| item["AlbumArtist"].as_str().map(str::to_string))
        .unwrap_or_else(|| "Unknown Artist".to_string());
    let album = item["Album"].as_str().unwrap_or("").to_string();
    let ticks = item["RunTimeTicks"].as_u64().unwrap_or(0);
    let duration_ms = ticks / 10_000;
    let track_number = item["IndexNumber"].as_u64().map(|n| n as u32);
    let year = item["ProductionYear"].as_u64().map(|y| y as u32);

    let media_source = item["MediaSources"].as_array().and_then(|a| a.first());
    let bitrate_kbps = media_source
        .and_then(|m| m["Bitrate"].as_u64())
        .map(|b| (b / 1000) as u32);
    let format = media_source
        .and_then(|m| m["Container"].as_str())
        .unwrap_or("STREAM")
        .to_ascii_uppercase();

    Some(Track {
        id: Track::make_id(ServiceKind::Jellyfin, &id),
        service: ServiceKind::Jellyfin,
        service_track_id: id,
        title,
        artist,
        album,
        duration_ms,
        track_number,
        year,
        art_url: String::new(),
        stream_ref: String::new(),
        bitrate_kbps,
        sample_rate_hz: None,
        format,
    })
}
