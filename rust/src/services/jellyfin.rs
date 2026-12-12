use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{ServiceConfig, ServiceKind, Track};

const CLIENT_NAME: &str = "Omamp";
const CLIENT_VERSION: &str = "0.1.0";

fn clean_base(url: &str) -> Result<String, String> {
    let s = url.trim().trim_end_matches('/');
    if s.is_empty() {
        return Err("Jellyfin server URL is required".into());
    }
    let normalized = if s.starts_with("http://") || s.starts_with("https://") {
        s.to_string()
    } else {
        format!("http://{s}")
    };
    Ok(normalized)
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
        .timeout(Duration::from_secs(15))
        .build()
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
        let resp = agent
            .get(&format!("{base}/Users"))
            .set("Authorization", &auth_header(Some(&token), &device_id))
            .call()
            .map_err(|e| format!("Jellyfin API key check failed: {e}"))?;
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
        let user_id = matched
            .and_then(|u| u["Id"].as_str())
            .unwrap_or("")
            .to_string();
        let resolved_user = matched
            .and_then(|u| u["Name"].as_str())
            .unwrap_or(username)
            .to_string();

        return Ok(ServiceConfig {
            service: ServiceKind::Jellyfin,
            server_url: base,
            username: resolved_user,
            token,
            extra: json!({ "user_id": user_id, "device_id": device_id }),
        });
    }

    if username.trim().is_empty() {
        return Err("Provide Jellyfin username & password or an API key".into());
    }

    let resp = agent
        .post(&format!("{base}/Users/AuthenticateByName"))
        .set("Authorization", &auth_header(None, &device_id))
        .send_json(json!({
            "Username": username.trim(),
            "Pw": password,
        }))
        .map_err(|e| format!("Jellyfin sign-in failed: {e}"))?;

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
    let base = cfg.server_url.trim_end_matches('/');
    let device_id = cfg.extra["device_id"].as_str().unwrap_or("omamp");
    let user_id = cfg.extra["user_id"].as_str().unwrap_or("");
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

    let resp = http_agent()
        .get(&url)
        .set("Authorization", &auth_header(Some(&cfg.token), device_id))
        .call()
        .map_err(|e| format!("Jellyfin library request failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["Items"].as_array().cloned().unwrap_or_default();

    Ok(items
        .iter()
        .filter_map(|item| map_item(cfg, item))
        .collect())
}

fn map_item(cfg: &ServiceConfig, item: &Value) -> Option<Track> {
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

    let base = cfg.server_url.trim_end_matches('/');
    let art_id = item["AlbumId"]
        .as_str()
        .filter(|_| item["AlbumPrimaryImageTag"].is_string())
        .or_else(|| {
            if item["ImageTags"]["Primary"].is_string() {
                Some(id.as_str())
            } else {
                None
            }
        });
    let art_url = art_id
        .map(|aid| {
            format!(
                "{base}/Items/{aid}/Images/Primary?fillWidth=400&quality=90&api_key={}",
                urlencoding::encode(&cfg.token)
            )
        })
        .unwrap_or_default();

    let stream_ref = format!(
        "{base}/Audio/{id}/stream?static=true&api_key={}",
        urlencoding::encode(&cfg.token)
    );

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
        art_url,
        stream_ref,
        bitrate_kbps,
        sample_rate_hz: None,
        format,
    })
}
