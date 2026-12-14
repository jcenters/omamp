use std::time::Duration;

use serde_json::{json, Value};
use url::Url;

use crate::model::{BrowseCard, ServiceConfig, ServiceKind, Track};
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

const SAVED_TRACKS_URL: &str = "https://api.spotify.com/v1/me/tracks";

pub fn fetch_library(cfg: &ServiceConfig) -> Result<Vec<Track>, String> {
    if cfg.token.is_empty() {
        return Err("Spotify library sync needs an access token".into());
    }
    let agent = ureq::AgentBuilder::new()
        .redirects(0)
        .timeout(Duration::from_secs(15))
        .build();
    library_pages(|url| {
        agent.get(url)
            .set("Authorization", &format!("Bearer {}", cfg.token))
            .call()
            .map_err(|e| format!("Spotify library fetch failed: {e}"))?
            .into_json().map_err(|e| format!("Invalid Spotify library response: {e}"))
    })
}

fn parse_saved_tracks_next_url(next: &str) -> Option<Url> {
    if next.contains('\\') || next.chars().any(char::is_control) {
        return None;
    }
    let expected = Url::parse(SAVED_TRACKS_URL).ok()?;
    let parsed = Url::parse(next).ok()?;
    if parsed.origin() != expected.origin()
        || !parsed.username().is_empty()
        || parsed.password().is_some()
        || parsed.fragment().is_some()
        || parsed.path() != expected.path()
    {
        return None;
    }
    let before_query = next.split(['?', '#']).next()?;
    let after_scheme = before_query.split_once("://")?.1;
    let raw_path = after_scheme.find('/').map(|i| &after_scheme[i..])?;
    (raw_path == expected.path()).then_some(parsed)
}

fn parse_saved_track_item(item: &Value) -> Result<Option<Track>, String> {
    let obj = item.as_object().ok_or("Invalid Spotify saved track")?;
    let track_val = obj.get("track").ok_or("Invalid Spotify saved track")?;
    if track_val.is_null() {
        return Ok(None);
    }
    let track_obj = track_val.as_object().ok_or("Invalid Spotify saved track")?;
    if let Some(id_val) = track_obj.get("id") {
        if !id_val.is_string() && !id_val.is_null() {
            return Err("Invalid Spotify saved track".into());
        }
    }
    if let Some(kind) = track_obj.get("type").filter(|v| !v.is_null()) {
        if kind.as_str() != Some("track") {
            return Err("Invalid Spotify saved track".into());
        }
    }
    if track_obj.get("name").is_some_and(|v| !v.is_null() && !v.is_string())
        || track_obj.get("duration_ms").is_some_and(|v| !v.is_null() && v.as_u64().is_none())
        || track_obj.get("track_number").is_some_and(|v| !v.is_null() && v.as_u64().is_none())
        || track_obj.get("artists").is_some_and(|v| {
            !v.is_null() && v.as_array().is_none_or(|a| !a.iter().all(Value::is_object))
        })
        || track_obj.get("album").is_some_and(|v| !v.is_null() && !v.is_object())
    {
        return Err("Invalid Spotify saved track".into());
    }
    let is_local = match track_obj.get("is_local") {
        Some(Value::Bool(b)) => *b,
        Some(_) => return Err("Invalid Spotify saved track".into()),
        None => false,
    };
    let uri_is_local = match track_obj.get("uri") {
        Some(Value::String(u)) => u.starts_with("spotify:local:"),
        Some(Value::Null) | None => false,
        Some(_) => return Err("Invalid Spotify saved track".into()),
    };
    let is_playable = match track_obj.get("is_playable") {
        Some(Value::Bool(b)) => Some(*b),
        Some(_) => return Err("Invalid Spotify saved track".into()),
        None => None,
    };
    let empty_markets = match track_obj.get("available_markets") {
        Some(Value::Array(markets)) if markets.iter().all(Value::is_string) => markets.is_empty(),
        Some(Value::Null) | None => false,
        Some(_) => return Err("Invalid Spotify saved track".into()),
    };
    let restricted = match track_obj.get("restrictions") {
        Some(Value::Object(r)) => match r.get("reason").and_then(Value::as_str) {
            Some(reason) if !reason.trim().is_empty() => true,
            _ => return Err("Invalid Spotify saved track".into()),
        },
        Some(Value::Null) | None => false,
        Some(_) => return Err("Invalid Spotify saved track".into()),
    };
    if is_local || uri_is_local {
        return Ok(None);
    }
    if is_playable == Some(false) || (is_playable != Some(true) && (empty_markets || restricted)) {
        return Ok(None);
    }
    let id = track_obj
        .get("id")
        .and_then(Value::as_str)
        .filter(|s| !s.is_empty() && !s.chars().any(|c| c.is_whitespace() || c.is_control()))
        .ok_or("Invalid Spotify saved track")?;
    let track = map_track(track_val).ok_or("Invalid Spotify saved track")?;
    debug_assert_eq!(track.service_track_id, id);
    Ok(Some(track))
}

fn library_pages(mut fetch: impl FnMut(&str) -> Result<Value, String>) -> Result<Vec<Track>, String> {
    let mut url = format!("{SAVED_TRACKS_URL}?limit=50");
    let mut visited_urls = std::collections::HashSet::from([url.clone()]);
    let mut tracks = Vec::new();
    let mut raw_entries: u64 = 0;
    let mut expected_total = None;
    let mut seen = std::collections::HashSet::new();
    loop {
        let page = fetch(&url)?;
        let page_obj = page.as_object().ok_or("Invalid Spotify library page")?;
        let total = page_obj.get("total").and_then(Value::as_u64).ok_or("Missing Spotify library total")?;
        if *expected_total.get_or_insert(total) != total
            || page_obj.get("offset").and_then(Value::as_u64) != Some(raw_entries)
        {
            return Err("Spotify library changed or returned an unexpected page".into());
        }
        let items = page_obj.get("items").and_then(Value::as_array).ok_or("Missing Spotify library items")?;
        let page_len = u64::try_from(items.len()).map_err(|_| "Incomplete or invalid Spotify library pagination")?;
        raw_entries = raw_entries
            .checked_add(page_len)
            .filter(|&n| n <= total)
            .ok_or("Incomplete or invalid Spotify library pagination")?;
        for item in items {
            if let Some(track) = parse_saved_track_item(item)? {
                if seen.insert(track.id.clone()) {
                    tracks.push(track);
                }
            }
        }
        match page_obj.get("next") {
            Some(Value::Null) if raw_entries == total => return Ok(tracks),
            Some(Value::String(next)) if !items.is_empty() && raw_entries < total => {
                let parsed = parse_saved_tracks_next_url(next)
                    .ok_or("Incomplete or invalid Spotify library pagination")?;
                if !visited_urls.insert(parsed.into()) {
                    return Err("Incomplete or invalid Spotify library pagination".into());
                }
                url = next.clone();
            }
            _ => return Err("Incomplete or invalid Spotify library pagination".into()),
        }
    }
}

#[cfg(test)]
mod library_tests {
    use super::*;
    use crate::db::Database;
    use std::path::Path;

    #[test]
    fn sync_only_applies_a_complete_saved_track_snapshot() {
        let next = "https://api.spotify.com/v1/me/tracks?offset=50&limit=50";
        let first = json!({"total":51,"offset":0,"next":next,"items": (0..50).map(|i|
            json!({"track":{"id":i.to_string()}})).collect::<Vec<_>>()});
        let last = json!({"total":51,"offset":50,"next":null,"items":[{"track":{"id":"last"}}]});
        for final_page in [Err("offline".into()), Ok(json!({})),
            Ok(json!({"total":51,"offset":50,"next":null,"items":[]})), Ok(last)] {
            let mut db = Database::open(Path::new(":memory:")).unwrap();
            db.upsert_tracks(&[map_track(&json!({"id":"previous"})).unwrap()]).unwrap();
            let valid = final_page.as_ref().is_ok_and(|p| p["items"][0]["track"]["id"] == "last");
            let mut pages = [Ok(first.clone()), final_page].into_iter();
            let result = library_pages(|url| {
                if pages.len() == 1 { assert_eq!(url, next); }
                pages.next().expect("unexpected page")
            }).and_then(|tracks| db.replace_service_tracks(ServiceKind::Spotify, &tracks));
            assert_eq!(result.is_ok(), valid);
            let stored = db.query_tracks(Some(ServiceKind::Spotify), "");
            if valid {
                assert_eq!(stored.len(), 51);
                assert!(stored.iter().any(|t| t.service_track_id == "last"));
            } else {
                assert_eq!(stored.len(), 1);
                assert_eq!(stored[0].service_track_id, "previous");
            }
        }
    }

    #[test]
    fn skips_genuine_null_local_and_delisted_while_counting_raw_entries() {
        let next = "https://api.spotify.com/v1/me/tracks?offset=4&limit=4";
        let first = json!({
            "total": 7,
            "offset": 0,
            "next": next,
            "items": [
                {"track": {"id": "playable-1", "name": "One"}},
                {"added_at": "2026-01-01T00:00:00Z", "track": null},
                {"track": {"id": null, "is_local": true, "name": "Local File"}},
                {"track": {"id": "delisted-1", "is_playable": false, "name": "Unplayable"}}
            ]
        });
        let second = json!({
            "total": 7,
            "offset": 4,
            "next": null,
            "items": [
                {"track": {"id": "delisted-2", "available_markets": []}},
                {"track": {"id": "delisted-3", "restrictions": {"reason": "market"}}},
                {"track": {"id": "playable-2", "name": "Two"}}
            ]
        });
        let mut pages = [Ok(first), Ok(second)].into_iter();
        let tracks = library_pages(|_| pages.next().expect("unexpected page"))
            .expect("valid paginated snapshot with skipped entries");
        let ids: Vec<_> = tracks.iter().map(|t| t.service_track_id.as_str()).collect();
        assert_eq!(ids, ["playable-1", "playable-2"]);
    }

    #[test]
    fn dedupes_playable_ids_within_and_across_pages() {
        let next = "https://api.spotify.com/v1/me/tracks?offset=3&limit=3";
        let first = json!({
            "total": 5,
            "offset": 0,
            "next": next,
            "items": [
                {"track": {"id": "dup", "name": "First Dup"}},
                {"track": {"id": "dup", "name": "Same Page Dup"}},
                {"track": {"id": "unique-1", "name": "Unique One"}}
            ]
        });
        let second = json!({
            "total": 5,
            "offset": 3,
            "next": null,
            "items": [
                {"track": {"id": "dup", "name": "Cross Page Relinked Dup", "is_playable": true}},
                {"track": {"id": "unique-2", "name": "Unique Two"}}
            ]
        });
        let mut pages = [Ok(first), Ok(second)].into_iter();
        let tracks = library_pages(|_| pages.next().expect("unexpected page"))
            .expect("duplicate playable IDs should be deduped");
        let got: Vec<_> = tracks.iter().map(|t| (t.service_track_id.as_str(), t.title.as_str())).collect();
        assert_eq!(got, [("dup", "First Dup"), ("unique-1", "Unique One"), ("unique-2", "Unique Two")]);
    }

    #[test]
    fn validates_next_url_by_origin_and_path() {
        for valid_next in [
            "https://api.spotify.com/v1/me/tracks?limit=1&offset=1&locale=en-US",
            "https://api.spotify.com:443/v1/me/tracks?offset=1&limit=1",
            "HTTPS://API.SPOTIFY.COM/v1/me/tracks?offset=1",
        ] {
            let mut calls = 0;
            let tracks = library_pages(|url| {
                calls += 1;
                match calls {
                    1 => Ok(json!({
                        "total": 2,
                        "offset": 0,
                        "next": valid_next,
                        "items": [{"track": {"id": "first"}}]
                    })),
                    2 => {
                        assert_eq!(url, valid_next);
                        Ok(json!({
                            "total": 2,
                            "offset": 1,
                            "next": null,
                            "items": [{"track": {"id": "second"}}]
                        }))
                    }
                    _ => panic!("unexpected call"),
                }
            })
            .expect("valid origin and path should pass");
            assert_eq!(tracks.len(), 2);
        }

        for bad_next in [
            "http://api.spotify.com/v1/me/tracks?offset=1&limit=1",
            "https://evil.example/v1/me/tracks?offset=1&limit=1",
            "https://api.spotify.com.evil.example/v1/me/tracks?offset=1&limit=1",
            "https://api.spotify.com@evil.example/v1/me/tracks?offset=1&limit=1",
            "https://token@api.spotify.com/v1/me/tracks?offset=1&limit=1",
            "https://api.spotify.com:8443/v1/me/tracks?offset=1&limit=1",
            "https://api.spotify.com/v1/me/tracks/extra?offset=1&limit=1",
            "https://api.spotify.com/v1/me/tracks/?offset=1&limit=1",
            "https://api.spotify.com/v1/me/playlists?offset=1&limit=1",
            "https://api.spotify.com/v1/me/tracks/../playlists?offset=1&limit=1",
            "https://api.spotify.com/v1/me/playlists/../tracks?offset=1&limit=1",
            "https://api.spotify.com/v1/me/tracks?offset=1#frag",
            "https://api.spotify.com/v1/me/tracks?limit=50",
            "/v1/me/tracks?offset=1&limit=1",
            "",
        ] {
            let mut calls = 0;
            let res = library_pages(|_| {
                calls += 1;
                assert_eq!(calls, 1, "must not fetch untrusted next URL: {bad_next}");
                Ok(json!({
                    "total": 2,
                    "offset": 0,
                    "next": bad_next,
                    "items": [{"track": {"id": "first"}}]
                }))
            });
            assert!(res.is_err(), "expected {bad_next} to be rejected");
            assert_eq!(calls, 1);
        }
    }

    #[test]
    fn fails_closed_on_malformed_or_incomplete_pages_and_items() {
        assert_eq!(
            library_pages(|_| Ok(json!({"total": 0, "offset": 0, "next": null, "items": []}))).unwrap().len(),
            0
        );
        assert_eq!(
            library_pages(|_| Ok(json!({
                "total": 2,
                "offset": 0,
                "next": null,
                "items": [{"track": null}, {"track": {"is_local": true}}]
            })))
            .unwrap()
            .len(),
            0
        );

        let single_bad_pages = [
            json!([]),
            json!({"offset": 0, "next": null, "items": []}),
            json!({"total": 1, "offset": 0, "items": [{"track": {"id": "1"}}]}),
            json!({"total": 1, "offset": 0, "next": false, "items": [{"track": {"id": "1"}}]}),
            json!({"total": 2, "offset": 0, "next": null, "items": [{"track": {"id": "1"}}]}),
            json!({"total": 2, "offset": 0, "next": null, "items": [{"track": null}]}),
            json!({"total": 1, "offset": 0, "next": null, "items": [{"track": {"id": "1"}}, {"track": null}]}),
            json!({
                "total": 1,
                "offset": 0,
                "next": "https://api.spotify.com/v1/me/tracks?offset=1&limit=50",
                "items": [{"track": {"id": "1"}}]
            }),
            json!({
                "total": 1,
                "offset": 0,
                "next": "https://api.spotify.com/v1/me/tracks?offset=0&limit=50",
                "items": []
            }),
        ];
        for bad_page in single_bad_pages {
            assert!(
                library_pages(|_| Ok(bad_page.clone())).is_err(),
                "expected malformed/incomplete page to fail closed: {bad_page}"
            );
        }

        // Offset on page 2 matching playable count (1) instead of raw count (2) must fail closed,
        // and total changing mid-sync must fail closed.
        let next = "https://api.spotify.com/v1/me/tracks?offset=2&limit=2";
        let page1 = json!({
            "total": 3,
            "offset": 0,
            "next": next,
            "items": [{"track": {"id": "1"}}, {"track": null}]
        });
        for bad_page2 in [
            json!({"total": 3, "offset": 1, "next": null, "items": [{"track": {"id": "2"}}]}),
            json!({"total": 4, "offset": 2, "next": null, "items": [{"track": {"id": "2"}}, {"track": {"id": "3"}}]}),
        ] {
            let mut seq = [Ok(page1.clone()), Ok(bad_page2.clone())].into_iter();
            assert!(
                library_pages(|_| seq.next().expect("unexpected page")).is_err(),
                "expected inconsistent second page to fail closed: {bad_page2}"
            );
        }

        let bad_items = [
            json!(null),
            json!({}),
            json!({"added_at": "2026-01-01T00:00:00Z"}),
            json!({"track": "not-an-object"}),
            json!({"track": {}}),
            json!({"track": {"name": "No ID"}}),
            json!({"track": {"id": null, "name": "Null ID without local/delisted"}}),
            json!({"track": {"id": null, "is_local": false}}),
            json!({"track": {"id": ""}}),
            json!({"track": {"id": "   "}}),
            json!({"track": {"id": 42}}),
            json!({"track": {"is_local": "yes", "id": null}}),
            json!({"track": {"is_local": true, "id": 42}}),
            json!({"track": {"is_playable": "no", "id": "1"}}),
            json!({"track": {"is_playable": false, "id": 42}}),
            json!({"track": {"available_markets": "US", "id": "1"}}),
            json!({"track": {"restrictions": {}, "id": "1"}}),
            json!({"track": {"id": "1", "type": "episode"}}),
            json!({"track": {"id": "1", "duration_ms": "300"}}),
            json!({"track": {"id": "1", "name": 99}}),
            json!({"track": {"id": "1", "artists": "Artist"}}),
            json!({"track": {"id": "1", "album": "Album"}}),
        ];
        for bad_item in bad_items {
            let page = json!({"total": 1, "offset": 0, "next": null, "items": [bad_item]});
            assert!(
                library_pages(|_| Ok(page.clone())).is_err(),
                "expected malformed item to fail closed: {page}"
            );
        }
    }
}

pub fn search(cfg: &ServiceConfig, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    Ok(search_rich(cfg, query, limit)?.0)
}

pub fn search_rich(
    cfg: &ServiceConfig,
    query: &str,
    limit: usize,
) -> Result<(Vec<Track>, Vec<BrowseCard>), String> {
    if cfg.token.is_empty() || query.trim().is_empty() {
        return Ok((Vec::new(), Vec::new()));
    }
    let count = limit.min(50);
    let url = format!(
        "https://api.spotify.com/v1/search?type=track,playlist&limit={count}&q={}",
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
    let tracks: Vec<Track> = items.iter().filter_map(map_track).collect();

    let pl_items = body["playlists"]["items"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let playlists: Vec<BrowseCard> = pl_items
        .iter()
        .filter_map(|p| {
            let id = p["id"].as_str()?;
            let title = p["name"].as_str().unwrap_or("").trim().to_string();
            if title.is_empty() {
                return None;
            }
            let owner = p["owner"]["display_name"].as_str().unwrap_or("Spotify");
            let total = p["tracks"]["total"].as_u64().unwrap_or(0);
            let subtitle = format!("{owner} • {total} tracks");
            let art_url = p["images"]
                .as_array()
                .and_then(|imgs| imgs.first())
                .and_then(|i| i["url"].as_str())
                .unwrap_or("")
                .to_string();
            Some(BrowseCard {
                kind: "playlist".to_string(),
                service: "spotify".to_string(),
                browse_id: id.to_string(),
                title,
                subtitle,
                art_url,
            })
        })
        .collect();
    Ok((tracks, playlists))
}

pub fn browse_playlist(
    cfg: &ServiceConfig,
    playlist_id: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    if cfg.token.is_empty() {
        return Err("Spotify is not connected".into());
    }
    let url = format!(
        "https://api.spotify.com/v1/playlists/{}?fields=name,owner(display_name),images,tracks.items(track)",
        urlencoding::encode(playlist_id)
    );
    let resp = http_agent()
        .get(&url)
        .set("Authorization", &format!("Bearer {}", cfg.token))
        .call()
        .map_err(|e| format!("Spotify playlist fetch failed: {e}"))?;
    let body: Value = resp.into_json().map_err(|e| e.to_string())?;
    let title = body["name"].as_str().unwrap_or("Playlist").to_string();
    let owner = body["owner"]["display_name"].as_str().unwrap_or("Spotify");
    let art_url = body["images"]
        .as_array()
        .and_then(|imgs| imgs.first())
        .and_then(|i| i["url"].as_str())
        .unwrap_or("")
        .to_string();
    let items = body["tracks"]["items"]
        .as_array()
        .cloned()
        .unwrap_or_default();
    let tracks: Vec<Track> = items
        .iter()
        .filter_map(|item| map_track(&item["track"]))
        .collect();
    let subtitle = format!("{owner} • {} tracks", tracks.len());
    Ok((title, subtitle, art_url, tracks))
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
