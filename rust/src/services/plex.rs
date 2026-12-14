use std::time::Duration;

use serde_json::{json, Value};

use crate::model::{BrowseCard, ServiceConfig, ServiceKind, Track};

const PRODUCT: &str = "Omamp";
const VERSION: &str = "0.1.0";

#[cfg(test)]
mod credential_regression {
    use super::*;
    #[test]
    fn public_track_has_no_private_locations() {
        let item = json!({"ratingKey":"7","thumb":"/cover"});
        let track = map_track(&item).unwrap();
        assert!(track.stream_ref.is_empty() && track.art_url.is_empty());
        assert_eq!(track.service_track_id, "7");
    }
    #[test]
    fn http_requires_explicit_scheme() {
        assert_eq!(clean_base("music.test:8080").unwrap(), "https://music.test:8080");
        assert_eq!(clean_base("http://music.test:8080").unwrap(), "http://music.test:8080");
    }

    #[test]
    fn discovery_normalizes_https_and_never_downgrades_to_http() {
        use std::net::TcpListener;

        let http_listener = TcpListener::bind("127.0.0.1:0").unwrap();
        http_listener.set_nonblocking(true).unwrap();
        let http_addr = http_listener.local_addr().unwrap();

        let resources = vec![
            json!({
                "name": "NotAServer",
                "provides": "client,pubsub-server",
                "accessToken": "wrong-token",
                "connections": [
                    {"uri": "https://client.plex.test:32400", "local": true, "relay": false}
                ]
            }),
            json!({
                "name": "HomePlex",
                "provides": "server",
                "accessToken": "synthetic-server-token",
                "connections": [
                    {"uri": format!("http://{http_addr}"), "local": true, "relay": false},
                    {"uri": format!("HTTP://{http_addr}"), "local": true, "relay": false},
                    {"uri": format!("{http_addr}"), "local": true, "relay": false},
                    {"uri": "ftp://plex.test:32400", "local": true, "relay": false},
                    {"uri": "https://user:fixture@plex.test:32400", "local": true, "relay": false},
                    {"uri": "https://plex.test:32400\\bad", "local": true, "relay": false},
                    {"uri": "https://plex.test:32400\r\n", "local": true, "relay": false},
                    {"uri": "https://.", "local": true, "relay": false},
                    {"uri": "https://", "local": true, "relay": false},
                ]
            }),
        ];

        // Even with a live plain-HTTP socket, automatic discovery must reject all non-HTTPS/unsafe URIs
        // and never send a single request over HTTP.
        let err = discover_from_resources(&resources, "synthetic-account-token", "", "omamp-test")
            .unwrap_err();
        assert!(err.contains("no reachable"));
        assert!(
            http_listener.accept().is_err(),
            "automatic discovery must never connect to an http:// endpoint"
        );

        // Valid HTTPS discovery URIs are normalized (scheme/host case, /web suffix, query, fragment, slash)
        // and probed in local -> remote -> relay priority order.
        let https_resources = vec![json!({
            "name": "NormalizedPlex",
            "provides": "server,controller",
            "accessToken": "synthetic-server-token",
            "connections": [
                {"uri": "https://relay.plex.test:32400/", "local": false, "relay": true},
                {"uri": "HTTPS://Remote.Plex.Test:32400/plex/web/index.html?ignore=1#frag", "local": false, "relay": false},
                {"uri": "HTTPS://Local.Plex.Test:32400/?ignore=1#frag", "local": true, "relay": false},
                {"uri": "http://insecure.plex.test:32400", "local": true, "relay": false},
            ]
        })];
        let mut probed = Vec::new();
        let resolved = discover_from_resources_with(
            &https_resources,
            "synthetic-account-token",
            "",
            |uri, tok| {
                probed.push((uri.to_string(), tok.to_string()));
                uri == "https://remote.plex.test:32400/plex"
            },
        )
        .unwrap();
        assert_eq!(
            probed,
            vec![
                ("https://local.plex.test:32400".to_string(), "synthetic-server-token".to_string()),
                ("https://remote.plex.test:32400/plex".to_string(), "synthetic-server-token".to_string()),
            ]
        );
        assert_eq!(
            resolved,
            (
                "https://remote.plex.test:32400/plex".to_string(),
                "synthetic-server-token".to_string(),
                "NormalizedPlex".to_string(),
            )
        );
    }
}

fn clean_base(url: &str) -> Result<String, String> {
    super::provider_base(url, ServiceKind::Plex)
}

fn http_agent() -> ureq::Agent {
    ureq::AgentBuilder::new()
        .redirects(0)
        .timeout(Duration::from_secs(12))
        .build()
}

fn format_ureq_err(prefix: &str, err: ureq::Error) -> String {
    match err {
        ureq::Error::Status(401, _) => {
            format!("{prefix}: unauthorized (HTTP 401) — invalid or expired X-Plex-Token (try Sign in with Plex.tv PIN)")
        }
        ureq::Error::Status(404, _) => {
            format!("{prefix}: not found (HTTP 404) — check the Plex server URL")
        }
        ureq::Error::Status(code, _) => format!("{prefix}: HTTP {code}"),
        ureq::Error::Transport(t) => format!("{prefix}: could not reach server ({t})"),
    }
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
    .map_err(|e| format_ureq_err("Plex PIN request failed", e))?;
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
    .map_err(|e| format_ureq_err("Plex PIN poll failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    Ok(body["authToken"]
        .as_str()
        .filter(|s| !s.is_empty())
        .map(str::to_string))
}

/// Discovers Plex Media Servers for a Plex.tv account token and returns the first reachable
/// `(server_url, server_access_token, server_name)`.
pub fn discover_server(
    account_token: &str,
    preferred_url: &str,
    client_id: &str,
) -> Result<(String, String, String), String> {
    let resp = apply_plex_headers(
        http_agent().get("https://plex.tv/api/v2/resources?includeHttps=1&includeRelay=1"),
        account_token,
        client_id,
    )
    .call()
    .map_err(|e| format_ureq_err("Plex server discovery failed", e))?;
    let resources: Vec<Value> = resp.into_json().map_err(|e| e.to_string())?;
    discover_from_resources(&resources, account_token, preferred_url, client_id)
}

fn discover_from_resources(resources: &[Value], account_token: &str, preferred_url: &str, client_id: &str) -> Result<(String, String, String), String> {
    let agent = ureq::AgentBuilder::new().redirects(0).timeout(Duration::from_secs(4)).build();
    discover_from_resources_with(resources, account_token, preferred_url, |uri, tok| {
        apply_plex_headers(agent.get(&format!("{uri}/library/sections")), tok, client_id)
            .call().is_ok_and(|response| (200..300).contains(&response.status()))
    })
}

fn discover_from_resources_with(resources: &[Value], account_token: &str, preferred_url: &str, mut probe: impl FnMut(&str, &str) -> bool) -> Result<(String, String, String), String> {
    let mut candidates: Vec<(String, String, String)> = Vec::new();
    for res in resources {
        let provides = res["provides"].as_str().unwrap_or("");
        if !provides.split(',').any(|kind| kind.trim() == "server") {
            continue;
        }
        let srv_token = res["accessToken"]
            .as_str()
            .filter(|s| !s.is_empty())
            .unwrap_or(account_token)
            .to_string();
        let name = res["name"].as_str().unwrap_or("Plex").to_string();

        // If user provided a specific server URL (e.g. Tailscale/LAN IP), try it with this server's token first!
        if !preferred_url.trim().is_empty() {
            if let Ok(cleaned) = clean_base(preferred_url) {
                candidates.push((cleaned, srv_token.clone(), name.clone()));
            }
        }

        if let Some(conns) = res["connections"].as_array() {
            // Prefer local non-relay, then direct remote, then relay.
            let mut sorted: Vec<&Value> = conns.iter().collect();
            sorted.sort_by_key(|c| {
                let local = c["local"].as_bool().unwrap_or(false);
                let relay = c["relay"].as_bool().unwrap_or(false);
                match (local, relay) {
                    (true, false) => 0,
                    (false, false) => 1,
                    _ => 2,
                }
            });
            for c in sorted {
                if let Some(uri) = c["uri"].as_str().filter(|u| u.get(..8).is_some_and(|s| s.eq_ignore_ascii_case("https://")) && !u.chars().any(char::is_control)).and_then(|u| clean_base(u).ok()) {
                    candidates.push((
                        uri,
                        srv_token.clone(),
                        name.clone(),
                    ));
                }
            }
        }
    }

    for (uri, tok, name) in candidates {
        if probe(&uri, &tok) {
            return Ok((uri, tok, name));
        }
    }

    Err("Signed into Plex.tv, but no reachable Plex Media Server was found. Enter your server URL (e.g. http://192.168.1.101:32400).".into())
}

/// Connects to a Plex server directly with URL + X-Plex-Token, OR auto-discovers the server
/// from a Plex.tv account token (such as one obtained via Plex.tv PIN sign-in).
pub fn connect(server_url: &str, token: &str) -> Result<ServiceConfig, String> {
    let tok = token.trim();
    if tok.is_empty() {
        return Err("Provide an X-Plex-Token or sign in with Plex.tv PIN first".into());
    }
    if tok.len() == 4 && tok.chars().all(|c| c.is_ascii_alphanumeric()) {
        return Err("That looks like a 4-character Plex PIN code, not an auth token. Approve the sign-in in your browser first.".into());
    }

    let client_id = format!("omamp-{:08x}", rand::random::<u32>());

    // If URL is given, try connecting directly first; if 401 or blank URL, try Plex.tv resource
    // discovery so a Plex.tv account token resolves the right server accessToken automatically.
    let (base, effective_token, body) = if !server_url.trim().is_empty() {
        let b = clean_base(server_url)?;
        match apply_plex_headers(
            http_agent().get(&format!("{b}/library/sections")),
            tok,
            &client_id,
        )
        .call()
        {
            Ok(resp) => {
                let body: Value = resp.into_json().map_err(|e| e.to_string())?;
                (b, tok.to_string(), body)
            }
            Err(ureq::Error::Status(401, _)) => {
                // Retry via Plex.tv resource discovery to exchange account token -> server accessToken.
                let (disc_url, srv_tok, _) = discover_server(tok, &b, &client_id)?;
                let resp = apply_plex_headers(
                    http_agent().get(&format!("{disc_url}/library/sections")),
                    &srv_tok,
                    &client_id,
                )
                .call()
                .map_err(|e| format_ureq_err("Plex server check failed", e))?;
                let body: Value = resp.into_json().map_err(|e| e.to_string())?;
                (disc_url, srv_tok, body)
            }
            Err(e) => return Err(format_ureq_err("Plex server check failed", e)),
        }
    } else {
        let (disc_url, srv_tok, _) = discover_server(tok, "", &client_id)?;
        let resp = apply_plex_headers(
            http_agent().get(&format!("{disc_url}/library/sections")),
            &srv_tok,
            &client_id,
        )
        .call()
        .map_err(|e| format_ureq_err("Plex server check failed", e))?;
        let body: Value = resp.into_json().map_err(|e| e.to_string())?;
        (disc_url, srv_tok, body)
    };

    let dirs = body["MediaContainer"]["Directory"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let music_section = dirs.iter().find(|d| d["type"].as_str() == Some("artist"));

    let (section_id, section_title) = match music_section {
        Some(ms) => (
            ms["key"].as_str().unwrap_or("1").to_string(),
            ms["title"].as_str().unwrap_or("Music").to_string(),
        ),
        None => {
            let names: Vec<&str> = dirs
                .iter()
                .filter_map(|d| d["title"].as_str())
                .collect();
            let detail = if names.is_empty() {
                "none".to_string()
            } else {
                names.join(", ")
            };
            return Err(format!(
                "Connected to Plex, but no Music library was found on this server (libraries: {detail})."
            ));
        }
    };

    Ok(ServiceConfig {
        service: ServiceKind::Plex,
        server_url: base,
        username: section_title,
        token: effective_token,
        extra: json!({ "section_id": section_id, "client_id": client_id }),
    })
}

pub fn fetch_library(cfg: &ServiceConfig, limit: usize) -> Result<Vec<Track>, String> {
    let base = clean_base(&cfg.server_url)?;
    let sec = super::browse_id(cfg.extra["section_id"].as_str().unwrap_or("1"))?;
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!(
        "{base}/library/sections/{sec}/all?type=10&X-Plex-Container-Start=0&X-Plex-Container-Size={limit}"
    );
    let resp = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id)
        .call()
        .map_err(|e| format_ureq_err("Plex library fetch failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["MediaContainer"]["Metadata"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(items.iter().filter_map(|m| map_track(m)).collect())
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    if query.trim().is_empty() {
        return fetch_library(cfg, limit);
    }
    let base = clean_base(&cfg.server_url)?;
    let sec = super::browse_id(cfg.extra["section_id"].as_str().unwrap_or("1"))?;
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!(
        "{base}/library/sections/{sec}/search?type=10&query={}&X-Plex-Container-Start=0&X-Plex-Container-Size={limit}",
        urlencoding::encode(query.trim())
    );
    let resp = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id)
        .call()
        .map_err(|e| format_ureq_err("Plex search failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let items = body["MediaContainer"]["Metadata"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    Ok(items.iter().filter_map(|m| map_track(m)).collect())
}

pub fn search_playlists(cfg: &ServiceConfig, query: &str, limit: usize) -> Vec<BrowseCard> {
    let q = query.trim().to_ascii_lowercase();
    if q.is_empty() {
        return Vec::new();
    }
    let Ok(base) = clean_base(&cfg.server_url) else { return Vec::new(); };
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!("{base}/playlists/all?playlistType=audio");
    let Ok(resp) = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id).call() else {
        return Vec::new();
    };
    let Ok(body) = resp.into_json::<Value>() else {
        return Vec::new();
    };
    let items = body["MediaContainer"]["Metadata"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let mut out = Vec::new();
    for m in items {
        if out.len() >= limit {
            break;
        }
        let Some(rating_key) = m["ratingKey"].as_str() else {
            continue;
        };
        let title = m["title"].as_str().unwrap_or("").trim().to_string();
        if title.is_empty() || !title.to_ascii_lowercase().contains(&q) {
            continue;
        }
        let count = m["leafCount"].as_u64().unwrap_or(0);
        let subtitle = if count == 1 {
            "1 track".to_string()
        } else {
            format!("{count} tracks")
        };
        let art_url = String::new();
        out.push(BrowseCard {
            kind: "playlist".to_string(),
            service: "plex".to_string(),
            browse_id: rating_key.to_string(),
            title,
            subtitle,
            art_url,
        });
    }
    out
}

pub fn browse_playlist(
    cfg: &ServiceConfig,
    rating_key: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    let base = clean_base(&cfg.server_url)?;
    let rating_key = super::browse_id(rating_key)?;
    let client_id = cfg.extra["client_id"].as_str().unwrap_or("omamp");
    let url = format!("{base}/playlists/{rating_key}/items");
    let resp = apply_plex_headers(http_agent().get(&url), &cfg.token, client_id)
        .call()
        .map_err(|e| format_ureq_err("Plex playlist fetch failed", e))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let mc = &body["MediaContainer"];
    let title = mc["title"].as_str().unwrap_or("Playlist").to_string();
    let art_url = String::new();
    let items = mc["Metadata"].as_array().cloned().unwrap_or_default();
    let tracks: Vec<Track> = items.iter().filter_map(|m| map_track(m)).collect();
    let subtitle = format!("{} tracks", tracks.len());
    Ok((title, subtitle, art_url, tracks))
}

fn map_track(m: &Value) -> Option<Track> {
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
    let bitrate_kbps = media
        .and_then(|md| md["bitrate"].as_u64())
        .map(|b| b as u32);
    let format = media
        .and_then(|md| md["audioCodec"].as_str())
        .unwrap_or("STREAM")
        .to_ascii_uppercase();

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
        art_url: String::new(),
        stream_ref: String::new(),
        bitrate_kbps,
        sample_rate_hz: None,
        format,
    })
}
