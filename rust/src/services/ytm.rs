use std::collections::HashMap;
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use base64::Engine;
use serde_json::{json, Value};
use sha1::{Digest, Sha1};

use crate::model::{BrowseCard, ServiceConfig, ServiceKind, Track};

const YTM_ORIGIN: &str = "https://music.youtube.com";
const YTM_UA: &str =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
const YTM_COOKIE_HELPER: &str = include_str!("ytm_cookies.py");
const COOKIE_TTL: Duration = Duration::from_secs(1800);

#[derive(Clone)]
struct ScopedSession {
    cookies: HashMap<String, String>,
    jar: String,
    generation: u64,
}

struct CookieCache {
    spec: String,
    session: ScopedSession,
    fetched_at: Instant,
}

fn cookie_cache() -> &'static Mutex<Option<CookieCache>> {
    static CACHE: OnceLock<Mutex<Option<CookieCache>>> = OnceLock::new();
    CACHE.get_or_init(|| Mutex::new(None))
}

fn next_session_generation() -> u64 {
    static GEN: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
    GEN.fetch_add(1, std::sync::atomic::Ordering::Relaxed)
}

#[derive(Hash, PartialEq, Eq)]
struct StreamCacheKey {
    spec: String,
    target: String,
}

struct CachedStream {
    direct_ref: String,
    resolved_at: Instant,
}

fn stream_cache() -> &'static Mutex<HashMap<StreamCacheKey, CachedStream>> {
    static CACHE: OnceLock<Mutex<HashMap<StreamCacheKey, CachedStream>>> = OnceLock::new();
    CACHE.get_or_init(|| Mutex::new(HashMap::new()))
}

struct WarmResolver {
    spec: String,
    session_gen: u64,
    child: Child,
    stdin: ChildStdin,
    stdout: BufReader<ChildStdout>,
}

impl Drop for WarmResolver {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn purge_legacy_cookie_files() {
    let mut dirs = Vec::new();
    if let Some(rt) = dirs::runtime_dir() {
        dirs.push(rt.join("omamp-cookies"));
    }
    let tmp = std::env::temp_dir().join("omamp-cookies");
    if !dirs.contains(&tmp) {
        dirs.push(tmp);
    }
    for dir in dirs {
        let _ = fs::remove_file(dir.join(format!("ytm-{}.txt", std::process::id())));
        let _ = fs::remove_dir(&dir);
    }
}

pub fn shutdown_workers() {
    if let Ok(mut guard) = warm_resolver().lock() {
        *guard = None;
    }
    if let Ok(mut guard) = prefetch_resolver().lock() {
        *guard = None;
    }
    if let Ok(mut guard) = cookie_cache().lock() {
        *guard = None;
    }
    if let Ok(mut guard) = stream_cache().lock() {
        guard.clear();
    }
    purge_legacy_cookie_files();
}

fn warm_resolver() -> &'static Mutex<Option<WarmResolver>> {
    static WORKER: OnceLock<Mutex<Option<WarmResolver>>> = OnceLock::new();
    WORKER.get_or_init(|| Mutex::new(None))
}

fn prefetch_resolver() -> &'static Mutex<Option<WarmResolver>> {
    static WORKER: OnceLock<Mutex<Option<WarmResolver>>> = OnceLock::new();
    WORKER.get_or_init(|| Mutex::new(None))
}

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

fn keyring_suffix() -> &'static str {
    // Detect active Linux secret-service keyring so Chromium/Chrome v11 cookies decrypt automatically.
    let has_gnome = Command::new("pgrep")
        .args(["-x", "gnome-keyring-d"])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map(|s| s.success())
        .unwrap_or(false)
        || Command::new("pgrep")
            .args(["-f", "gnome-keyring-daemon"])
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .status()
            .map(|s| s.success())
            .unwrap_or(false);
    if has_gnome {
        return "+gnomekeyring";
    }
    let has_kwallet = Command::new("pgrep")
        .args(["-f", "kwalletd"])
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .status()
        .map(|s| s.success())
        .unwrap_or(false);
    if has_kwallet {
        return "+kwallet";
    }
    ""
}

/// Normalizes a user-supplied browser name into yt-dlp `--cookies-from-browser` specs to try.
/// Supports explicit `browser+keyring:profile` specs (like `chrome+gnomekeyring:Default`) as well
/// as friendly names (`chrome`, `chromium`, `brave`, `firefox`, `auto`).
fn candidate_browser_specs(input: &str) -> Vec<String> {
    let trimmed = input.trim();
    let lower = trimmed.to_ascii_lowercase();
    let kr = keyring_suffix();

    if lower.is_empty() || lower == "auto" {
        let mut list = Vec::new();
        for b in ["chrome", "chromium", "brave", "vivaldi", "edge"] {
            if !kr.is_empty() {
                list.push(format!("{b}{kr}:Default"));
                list.push(format!("{b}{kr}"));
            }
            list.push(b.to_string());
        }
        list.push("firefox".to_string());
        return list;
    }

    // Preserve explicit yt-dlp specs containing `+` or `:` verbatim (just lowercase the browser prefix).
    if trimmed.contains('+') || trimmed.contains(':') {
        return vec![trimmed.to_string()];
    }

    let base = match lower.as_str() {
        "google chrome" | "chrome" => "chrome",
        "chromium" => "chromium",
        "brave" | "brave browser" => "brave",
        "firefox" | "mozilla firefox" => "firefox",
        "edge" | "microsoft edge" => "edge",
        "vivaldi" => "vivaldi",
        "opera" => "opera",
        other => other,
    };

    let mut out = Vec::new();
    if base != "firefox" && !kr.is_empty() {
        out.push(format!("{base}{kr}:Default"));
        out.push(format!("{base}{kr}"));
    }
    out.push(base.to_string());
    out
}

/// Extracts YouTube Music session cookies from the user's existing browser session entirely
/// in memory via `ytm_cookies.py` (never writing an unscoped browser cookie jar to disk).
/// Caches the scoped session in memory for 30 minutes so warm resolvers do not re-unlock keyrings.
fn export_youtube_cookies_from_browser(spec: &str) -> Result<ScopedSession, String> {
    purge_legacy_cookie_files();
    if let Ok(guard) = cookie_cache().lock() {
        if let Some(entry) = guard.as_ref() {
            if entry.spec == spec && entry.fetched_at.elapsed() < COOKIE_TTL {
                return Ok(entry.session.clone());
            }
        }
    }

    let mut child = Command::new("python3")
        .args(["-u", "-c", YTM_COOKIE_HELPER, "export"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|e| format!("Failed to invoke Python cookie helper: {e}"))?;

    if let Some(mut stdin) = child.stdin.take() {
        let payload = json!({ "spec": spec }).to_string();
        let _ = writeln!(stdin, "{payload}");
    }
    let output = child
        .wait_with_output()
        .map_err(|e| format!("yt-dlp cookie export failed: {e}"))?;

    let stdout = String::from_utf8_lossy(&output.stdout);
    let resp: Value = serde_json::from_str(stdout.trim())
        .map_err(|_| format!("Could not read cookies from '{spec}'"))?;

    if resp["ok"].as_bool() != Some(true) {
        return Err(resp["error"]
            .as_str()
            .map(str::to_string)
            .unwrap_or_else(|| format!("Could not read cookies from '{spec}'")));
    }

    let mut cookies = HashMap::new();
    if let Some(obj) = resp["cookies"].as_object() {
        for (k, v) in obj {
            if let Some(val) = v.as_str() {
                cookies.insert(k.clone(), val.to_string());
            }
        }
    }
    let jar = resp["jar"].as_str().unwrap_or("").to_string();

    let has_auth = cookies.contains_key("SAPISID")
        || cookies.contains_key("__Secure-3PAPISID")
        || cookies.contains_key("__Secure-1PAPISID");

    if !has_auth {
        return Err(format!(
            "No signed-in YouTube Music session found in '{spec}'"
        ));
    }

    let session = ScopedSession {
        cookies,
        jar,
        generation: next_session_generation(),
    };

    if let Ok(mut guard) = cookie_cache().lock() {
        *guard = Some(CookieCache {
            spec: spec.to_string(),
            session: session.clone(),
            fetched_at: Instant::now(),
        });
    }
    Ok(session)
}

fn sapisid_auth_header(cookies: &HashMap<String, String>) -> Option<String> {
    let sapisid = cookies
        .get("SAPISID")
        .or_else(|| cookies.get("__Secure-3PAPISID"))
        .or_else(|| cookies.get("__Secure-1PAPISID"))?;
    let ts = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    let mut hasher = Sha1::new();
    hasher.update(format!("{ts} {sapisid} {YTM_ORIGIN}"));
    let hash = format!("{:x}", hasher.finalize());
    Some(format!("SAPISIDHASH {ts}_{hash}"))
}

fn cookie_header_from_map(cookies: &HashMap<String, String>) -> String {
    cookies
        .iter()
        .map(|(k, v)| format!("{k}={v}"))
        .collect::<Vec<_>>()
        .join("; ")
}

fn innertube_post(
    endpoint: &str,
    body: Value,
    cookies: Option<&HashMap<String, String>>,
) -> Result<Value, String> {
    let url = format!("{YTM_ORIGIN}/youtubei/v1/{endpoint}?prettyPrint=false");
    let mut req = http_agent()
        .post(&url)
        .set("Content-Type", "application/json")
        .set("User-Agent", YTM_UA)
        .set("Origin", YTM_ORIGIN)
        .set("Referer", &format!("{YTM_ORIGIN}/"))
        .set("X-YouTube-Client-Name", "67")
        .set("X-YouTube-Client-Version", "1.20241120.01.00");

    if let Some(map) = cookies.filter(|m| !m.is_empty()) {
        req = req
            .set("Cookie", &cookie_header_from_map(map))
            .set("X-Goog-AuthUser", "0");
        if let Some(auth) = sapisid_auth_header(map) {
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

/// Connects YouTube Music using the user's existing browser session (matching cliamp's
/// `--cookies-from-browser` + automatic Linux keyring detection). No cookie copying or OAuth needed.
pub fn connect(browser_input: &str) -> Result<ServiceConfig, String> {
    let ok = Command::new("yt-dlp")
        .arg("--version")
        .output()
        .map(|o| o.status.success())
        .unwrap_or(false);
    if !ok {
        return Err("yt-dlp is not installed on PATH (install yt-dlp to enable YouTube Music)".into());
    }

    let candidates = candidate_browser_specs(browser_input);
    let mut resolved_spec = String::new();
    for spec in &candidates {
        if export_youtube_cookies_from_browser(spec).is_ok() {
            resolved_spec = spec.clone();
            break;
        }
    }

    if resolved_spec.is_empty() {
        shutdown_workers();
    }

    let (username, authenticated) = if !resolved_spec.is_empty() {
        (format!("Browser: {resolved_spec}"), true)
    } else if !browser_input.trim().is_empty() && !browser_input.trim().eq_ignore_ascii_case("auto")
    {
        return Err(format!(
            "Could not find a signed-in YouTube Music session in '{}'. Sign in to music.youtube.com in your browser, or use a yt-dlp spec like chrome+gnomekeyring:Default.",
            browser_input.trim()
        ));
    } else {
        ("Public search (no browser session)".to_string(), false)
    };

    Ok(ServiceConfig {
        service: ServiceKind::YouTubeMusic,
        server_url: YTM_ORIGIN.to_string(),
        username,
        token: String::new(),
        extra: json!({
            "cookies_from_browser": resolved_spec,
            "authenticated": authenticated
        }),
    })
}

fn load_cookies_for_cfg(cfg: &ServiceConfig) -> Option<HashMap<String, String>> {
    let spec = cfg.extra["cookies_from_browser"]
        .as_str()
        .filter(|s| !s.trim().is_empty())?;
    export_youtube_cookies_from_browser(spec)
        .ok()
        .map(|session| session.cookies)
}

/// Fetches ONLY the user's YouTube Music playlist headers (`(title, browse_id)`) in 1 fast request
/// so Connect finishes in ~1-2 seconds; each playlist's tracks lazy-load on click.
pub fn fetch_playlist_headers(cfg: &ServiceConfig) -> Result<Vec<(String, String)>, String> {
    let Some(cookies) = load_cookies_for_cfg(cfg) else {
        return Ok(Vec::new());
    };

    let body = json!({
        "context": web_remix_context(),
        "browseId": "FEmusic_liked_playlists"
    });
    let data = innertube_post("browse", body, Some(&cookies))?;
    let mut playlist_refs = Vec::new();
    collect_playlist_refs(&data, &mut playlist_refs);
    playlist_refs.retain(|(_, bid)| bid != "VLSS");
    Ok(playlist_refs)
}

/// Lazy-loads tracks for a single YouTube Music playlist (`browse_id` like `VLPL...` or `VLLM`).
pub fn fetch_playlist_tracks(cfg: &ServiceConfig, browse_id: &str) -> Result<Vec<Track>, String> {
    let cookies = load_cookies_for_cfg(cfg);
    let body = json!({
        "context": web_remix_context(),
        "browseId": browse_id
    });
    let data = innertube_post("browse", body, cookies.as_ref())?;
    Ok(extract_tracks(&data, 200))
}

/// Searches official YouTube Music **Songs** via YouTube Music's Innertube `WEB_REMIX` API
/// (returns official music tracks with artist, album, cover art, and duration — never random YouTube videos).
pub fn search(cfg: Option<&ServiceConfig>, query: &str, limit: usize) -> Result<Vec<Track>, String> {
    let q = query.trim();
    if q.is_empty() {
        return Ok(Vec::new());
    }
    let cookies = cfg.and_then(load_cookies_for_cfg);
    search_songs_paginated(cookies.as_ref(), q, limit.clamp(1, 60))
}

#[derive(Debug, Clone, serde::Serialize)]
pub struct YtmRichSearch {
    pub tracks: Vec<Track>,
    pub artists: Vec<BrowseCard>,
    pub albums: Vec<BrowseCard>,
    pub playlists: Vec<BrowseCard>,
}

/// Runs Songs (paginated to ~40 tracks), Artists, Albums, and Featured/Community Playlists
/// searches in parallel against YouTube Music's Innertube `WEB_REMIX` API.
pub fn search_rich(cfg: Option<&ServiceConfig>, query: &str) -> Result<YtmRichSearch, String> {
    let q = query.trim();
    if q.is_empty() {
        return Ok(YtmRichSearch {
            tracks: Vec::new(),
            artists: Vec::new(),
            albums: Vec::new(),
            playlists: Vec::new(),
        });
    }
    let cookies = cfg.and_then(load_cookies_for_cfg);
    let c_ref = cookies.as_ref();

    std::thread::scope(|s| {
        let h_songs = s.spawn(|| search_songs_paginated(c_ref, q, 40));
        let h_artists = s.spawn(|| search_cards(c_ref, q, "artist", "EgWKAQIgAWoKEAMQBBAJEAoQBQ==", 12));
        let h_albums = s.spawn(|| search_cards(c_ref, q, "album", "EgWKAQIYAWoKEAMQBBAJEAoQBQ==", 20));
        let h_featured = s.spawn(|| search_cards(c_ref, q, "playlist", "EgeKAQQoADgBagwQDhAKEAMQBRAJEAQ=", 8));
        let h_community = s.spawn(|| search_cards(c_ref, q, "playlist", "EgeKAQQoAEABagoQAxAEEAkQChAF", 20));

        let tracks = h_songs.join().unwrap_or_else(|_| Ok(Vec::new()))?;
        let artists = h_artists.join().unwrap_or_default();
        let albums = h_albums.join().unwrap_or_default();
        let featured = h_featured.join().unwrap_or_default();
        let community = h_community.join().unwrap_or_default();

        let mut playlists = Vec::new();
        let mut seen = std::collections::HashSet::new();
        for card in featured.into_iter().chain(community.into_iter()) {
            if playlists.len() >= 24 {
                break;
            }
            if seen.insert(card.browse_id.clone()) {
                playlists.push(card);
            }
        }

        Ok(YtmRichSearch {
            tracks,
            artists,
            albums,
            playlists,
        })
    })
}

fn search_songs_paginated(
    cookies: Option<&HashMap<String, String>>,
    query: &str,
    limit: usize,
) -> Result<Vec<Track>, String> {
    let body = json!({
        "context": web_remix_context(),
        "query": query,
        "params": "EgWKAQIIAWoKEAMQBBAJEAoQBQ=="
    });
    let page1 = innertube_post("search", body, cookies)?;
    let mut tracks = extract_tracks(&page1, limit);

    // Follow 1 continuation page if we want more than ~20 songs (yields ~40 songs cleanly).
    if tracks.len() < limit {
        if let Some(tok) = find_continuation_token(&page1) {
            let cont_body = json!({
                "context": web_remix_context(),
                "continuation": tok
            });
            if let Ok(page2) = innertube_post("search", cont_body, cookies) {
                let mut seen: std::collections::HashSet<String> =
                    tracks.iter().map(|t| t.service_track_id.clone()).collect();
                for t in extract_tracks(&page2, limit) {
                    if tracks.len() >= limit {
                        break;
                    }
                    if seen.insert(t.service_track_id.clone()) {
                        tracks.push(t);
                    }
                }
            }
        }
    }
    Ok(tracks)
}

fn search_cards(
    cookies: Option<&HashMap<String, String>>,
    query: &str,
    kind: &str,
    params: &str,
    limit: usize,
) -> Vec<BrowseCard> {
    let body = json!({
        "context": web_remix_context(),
        "query": query,
        "params": params
    });
    let Ok(data) = innertube_post("search", body, cookies) else {
        return Vec::new();
    };
    let mut renderers = Vec::new();
    collect_renderers(&data, &mut renderers);
    let mut out = Vec::new();
    let mut seen = std::collections::HashSet::new();

    for r in renderers {
        if out.len() >= limit {
            break;
        }
        let browse_id = r["navigationEndpoint"]["browseEndpoint"]["browseId"]
            .as_str()
            .unwrap_or("")
            .trim();
        if browse_id.is_empty() || !seen.insert(browse_id.to_string()) {
            continue;
        }
        let Some(flex) = r["flexColumns"].as_array() else {
            continue;
        };
        let title = flex
            .first()
            .map(|c| join_runs(&c["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"]))
            .unwrap_or_default();
        if title.is_empty() {
            continue;
        }
        let subtitle = flex
            .get(1)
            .map(|c| join_runs(&c["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"]))
            .unwrap_or_default();
        let raw_art = r["thumbnail"]["musicThumbnailRenderer"]["thumbnail"]["thumbnails"]
            .as_array()
            .and_then(|arr| arr.last())
            .and_then(|t| t["url"].as_str())
            .unwrap_or("");
        let art_url = upgrade_art_resolution(raw_art);

        out.push(BrowseCard {
            kind: kind.to_string(),
            service: "ytm".to_string(),
            browse_id: browse_id.to_string(),
            title,
            subtitle,
            art_url,
        });
    }
    out
}

/// Browses a specific YouTube Music Album (`MPREb_...`), returning `(title, artist, art_url, tracks)`.
pub fn browse_album(
    cfg: Option<&ServiceConfig>,
    browse_id: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    let cookies = cfg.and_then(load_cookies_for_cfg);
    let body = json!({
        "context": web_remix_context(),
        "browseId": browse_id
    });
    let data = innertube_post("browse", body, cookies.as_ref())?;
    let (album_title, album_subtitle, album_art) = extract_header_meta(&data);
    // Extract artist name from subtitle (e.g. "Album • Foo Fighters • 2009" or "Foo Fighters")
    let album_artist = parse_artist_from_subtitle(&album_subtitle);

    let mut tracks = extract_tracks(&data, 200);
    for (idx, t) in tracks.iter_mut().enumerate() {
        t.track_number = Some((idx + 1) as u32);
        if t.album.is_empty() && !album_title.is_empty() {
            t.album = album_title.clone();
        }
        if (t.artist.is_empty() || t.artist == "YouTube Music") && !album_artist.is_empty() {
            t.artist = album_artist.clone();
        }
        if !album_art.is_empty()
            && (t.art_url.is_empty() || t.art_url.contains("i.ytimg.com/vi/"))
        {
            t.art_url = album_art.clone();
        }
    }
    Ok((album_title, album_subtitle, album_art, tracks))
}

/// Browses a public or featured YouTube Music Playlist (`VL...` / `PL...` / `RDCLAK...`),
/// returning `(title, subtitle, art_url, tracks)`.
pub fn browse_playlist(
    cfg: Option<&ServiceConfig>,
    browse_id: &str,
) -> Result<(String, String, String, Vec<Track>), String> {
    let trimmed = browse_id.trim();
    let normalized_id = if !trimmed.starts_with("VL")
        && (trimmed.starts_with("PL") || trimmed.starts_with("RDCLAK") || trimmed.starts_with("OLAK") || trimmed.starts_with("UU"))
    {
        format!("VL{trimmed}")
    } else {
        trimmed.to_string()
    };

    let cookies = cfg.and_then(load_cookies_for_cfg);
    let body = json!({
        "context": web_remix_context(),
        "browseId": normalized_id
    });
    let data = innertube_post("browse", body, cookies.as_ref())?;
    let (title, mut subtitle, art_url) = extract_header_meta(&data);
    let mut tracks = extract_tracks(&data, 200);

    if tracks.len() < 150 {
        if let Some(tok) = find_continuation_token(&data) {
            let cont_body = json!({
                "context": web_remix_context(),
                "continuation": tok
            });
            if let Ok(page2) = innertube_post("browse", cont_body, cookies.as_ref()) {
                let mut seen: std::collections::HashSet<String> =
                    tracks.iter().map(|t| t.service_track_id.clone()).collect();
                for t in extract_tracks(&page2, 200) {
                    if tracks.len() >= 200 {
                        break;
                    }
                    if seen.insert(t.service_track_id.clone()) {
                        tracks.push(t);
                    }
                }
            }
        }
    }

    for (idx, t) in tracks.iter_mut().enumerate() {
        t.track_number = Some((idx + 1) as u32);
        if t.art_url.is_empty() && !art_url.is_empty() {
            t.art_url = art_url.clone();
        }
    }
    if subtitle.is_empty() {
        subtitle = format!("{} tracks", tracks.len());
    }

    Ok((title, subtitle, art_url, tracks))
}

/// Browses a specific YouTube Music Artist (`UC...`), returning `(name, art_url, tracks, albums)`.
pub fn browse_artist(
    cfg: Option<&ServiceConfig>,
    browse_id: &str,
) -> Result<(String, String, Vec<Track>, Vec<BrowseCard>), String> {
    let cookies = cfg.and_then(load_cookies_for_cfg);
    let body = json!({
        "context": web_remix_context(),
        "browseId": browse_id
    });
    let data = innertube_post("browse", body, cookies.as_ref())?;
    let (artist_name, _sub, artist_art) = extract_header_meta(&data);

    // Collect artist's discography (albums & singles) from musicTwoRowItemRenderer.
    let mut albums = Vec::new();
    collect_album_cards(&data, &mut albums);

    // Follow the artist's "See all songs" shelf playlist if present (yields up to 100 official songs!).
    let mut tracks = if let Some(all_songs_bid) = find_artist_songs_browse_id(&data) {
        let more_body = json!({
            "context": web_remix_context(),
            "browseId": all_songs_bid
        });
        innertube_post("browse", more_body, cookies.as_ref())
            .map(|d| extract_tracks(&d, 100))
            .unwrap_or_else(|_| extract_tracks(&data, 50))
    } else {
        extract_tracks(&data, 50)
    };

    for t in &mut tracks {
        if (t.artist.is_empty() || t.artist == "YouTube Music") && !artist_name.is_empty() {
            t.artist = artist_name.clone();
        }
    }

    Ok((artist_name, artist_art, tracks, albums))
}

/// Pre-warms the cookie cache and interactive resolver in the background at app startup
/// so the very first YouTube Music play never waits for Python boot or keyring unlock.
pub fn prewarm(cfg: Option<&ServiceConfig>) {
    let browser = cfg
        .and_then(|c| c.extra["cookies_from_browser"].as_str())
        .map(str::trim)
        .unwrap_or("")
        .to_string();
    std::thread::spawn(move || {
        let session = if !browser.is_empty() {
            export_youtube_cookies_from_browser(&browser).ok()
        } else {
            None
        };
        let jar = session.as_ref().map(|s| s.jar.as_str()).unwrap_or("");
        let gen = session.as_ref().map(|s| s.generation).unwrap_or(0);
        let worker_spec = if session.is_some() { browser.as_str() } else { "" };
        let _ = ensure_worker(warm_resolver(), worker_spec, gen, jar);
    });
}

/// Resolves a direct authenticated stream URL + headers using our warm persistent `yt_dlp`
/// worker (cached in memory for 3 hours -> 75ms instant start on seek/next/replay).
/// Uses a dedicated prefetch worker when `background == true` so prefetching never blocks clicks.
pub fn resolve_stream(cfg: Option<&ServiceConfig>, video_id: &str) -> Result<String, String> {
    resolve_stream_inner(cfg, video_id, false)
}

pub fn prefetch_stream(cfg: Option<&ServiceConfig>, video_id: &str) {
    let _ = resolve_stream_inner(cfg, video_id, true);
}

fn resolve_stream_inner(
    cfg: Option<&ServiceConfig>,
    video_id: &str,
    background: bool,
) -> Result<String, String> {
    let target = if video_id.starts_with("http://") || video_id.starts_with("https://") {
        video_id.to_string()
    } else {
        format!("{YTM_ORIGIN}/watch?v={video_id}")
    };

    let browser = cfg
        .and_then(|c| c.extra["cookies_from_browser"].as_str())
        .map(str::trim)
        .unwrap_or("");

    let session = if !browser.is_empty() {
        export_youtube_cookies_from_browser(browser).ok()
    } else {
        None
    };
    let effective_spec = if session.is_some() { browser } else { "" };
    let cache_key = StreamCacheKey {
        spec: effective_spec.to_string(),
        target: target.clone(),
    };

    if let Ok(cache) = stream_cache().lock() {
        if let Some(entry) = cache.get(&cache_key) {
            if entry.resolved_at.elapsed() < Duration::from_secs(3 * 3600) {
                return Ok(entry.direct_ref.clone());
            }
        }
    }

    let jar = session.as_ref().map(|s| s.jar.as_str()).unwrap_or("");
    let gen = session.as_ref().map(|s| s.generation).unwrap_or(0);

    let slot = if background {
        prefetch_resolver()
    } else {
        warm_resolver()
    };
    if let Ok(direct_ref) = resolve_via_worker(slot, effective_spec, gen, jar, &target) {
        if let Ok(mut cache) = stream_cache().lock() {
            cache.insert(
                cache_key,
                CachedStream {
                    direct_ref: direct_ref.clone(),
                    resolved_at: Instant::now(),
                },
            );
        }
        return Ok(direct_ref);
    }

    if effective_spec.is_empty() {
        Ok(format!("ytdlp://{target}"))
    } else {
        Ok(format!("ytdlp+cookies://{effective_spec}|{target}"))
    }
}

/// Spawns a fallback streaming child whose cookie store contains ONLY the in-memory scoped YouTube
/// jar — never passing `--cookies-from-browser` or writing cookies to disk.
pub fn spawn_scoped_stream(spec: &str, target: &str) -> Result<Child, String> {
    let jar = if spec.trim().is_empty() {
        String::new()
    } else {
        export_youtube_cookies_from_browser(spec.trim())
            .map(|s| s.jar)
            .unwrap_or_default()
    };

    let mut child = Command::new("python3")
        .args(["-u", "-c", YTM_COOKIE_HELPER, "stream"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|e| format!("Failed to start scoped yt-dlp stream: {e}"))?;

    let init = json!({
        "jar": jar,
        "target": target,
    })
    .to_string();

    if let Some(mut stdin) = child.stdin.take() {
        if writeln!(stdin, "{init}").is_err() || stdin.flush().is_err() {
            let _ = child.kill();
            let _ = child.wait();
            return Err("Failed to initialize scoped yt-dlp stream".into());
        }
    }
    Ok(child)
}

fn ensure_worker(
    slot: &'static Mutex<Option<WarmResolver>>,
    spec: &str,
    session_gen: u64,
    jar: &str,
) -> Result<(), String> {
    let mut guard = slot.lock().map_err(|_| "resolver lock".to_string())?;
    let needs_spawn = match guard.as_ref() {
        Some(w) => w.spec != spec || w.session_gen != session_gen,
        None => true,
    };
    if needs_spawn {
        *guard = None;
        let mut child = Command::new("python3")
            .args(["-u", "-c", YTM_COOKIE_HELPER, "resolve"])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("spawn resolver: {e}"))?;
        let mut stdin = child.stdin.take().ok_or("resolver stdin")?;
        let init = json!({ "jar": jar }).to_string();
        if writeln!(stdin, "{init}").is_err() || stdin.flush().is_err() {
            let _ = child.kill();
            let _ = child.wait();
            return Err("initialize resolver stdin".into());
        }
        let stdout = BufReader::new(child.stdout.take().ok_or("resolver stdout")?);
        *guard = Some(WarmResolver {
            spec: spec.to_string(),
            session_gen,
            child,
            stdin,
            stdout,
        });
    }
    Ok(())
}

fn resolve_via_worker(
    slot: &'static Mutex<Option<WarmResolver>>,
    spec: &str,
    session_gen: u64,
    jar: &str,
    target: &str,
) -> Result<String, String> {
    ensure_worker(slot, spec, session_gen, jar)?;
    let mut guard = slot.lock().map_err(|_| "resolver lock".to_string())?;
    let worker = guard.as_mut().ok_or("no worker")?;
    if writeln!(worker.stdin, "{target}").is_err() || worker.stdin.flush().is_err() {
        *guard = None;
        return Err("resolver write failed".into());
    }
    let mut line = String::new();
    match worker.stdout.read_line(&mut line) {
        Ok(0) | Err(_) => {
            *guard = None;
            return Err("resolver exited".into());
        }
        Ok(_) => {}
    }
    let resp: Value = serde_json::from_str(line.trim()).map_err(|e| e.to_string())?;
    if resp["ok"].as_bool() != Some(true) {
        return Err(resp["error"].as_str().unwrap_or("resolve failed").to_string());
    }
    let url = resp["url"].as_str().unwrap_or("");
    let hdrs = resp["headers"].as_str().unwrap_or("");
    if url.is_empty() {
        return Err("empty url".into());
    }
    let hdr_b64 = base64::engine::general_purpose::STANDARD.encode(hdrs.as_bytes());
    Ok(format!("direct-http://{hdr_b64}|{url}"))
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
                if browse_id.starts_with("VL") {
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

fn find_continuation_token(val: &Value) -> Option<String> {
    match val {
        Value::Object(map) => {
            if let Some(tok) = map
                .get("nextContinuationData")
                .and_then(|c| c["continuation"].as_str())
            {
                if !tok.is_empty() {
                    return Some(tok.to_string());
                }
            }
            for v in map.values() {
                if let Some(found) = find_continuation_token(v) {
                    return Some(found);
                }
            }
            None
        }
        Value::Array(arr) => {
            for v in arr {
                if let Some(found) = find_continuation_token(v) {
                    return Some(found);
                }
            }
            None
        }
        _ => None,
    }
}

fn find_artist_songs_browse_id(val: &Value) -> Option<String> {
    match val {
        Value::Object(map) => {
            if let Some(sh) = map.get("musicShelfRenderer") {
                if let Some(bid) = sh["bottomEndpoint"]["browseEndpoint"]["browseId"].as_str() {
                    if !bid.is_empty() {
                        return Some(bid.to_string());
                    }
                }
            }
            for v in map.values() {
                if let Some(found) = find_artist_songs_browse_id(v) {
                    return Some(found);
                }
            }
            None
        }
        Value::Array(arr) => {
            for v in arr {
                if let Some(found) = find_artist_songs_browse_id(v) {
                    return Some(found);
                }
            }
            None
        }
        _ => None,
    }
}

fn collect_album_cards(val: &Value, out: &mut Vec<BrowseCard>) {
    match val {
        Value::Object(map) => {
            if let Some(r) = map.get("musicTwoRowItemRenderer") {
                let browse_id = r["navigationEndpoint"]["browseEndpoint"]["browseId"]
                    .as_str()
                    .unwrap_or("");
                if browse_id.starts_with("MPREb_") && !out.iter().any(|c| c.browse_id == browse_id) {
                    let title = join_runs(&r["title"]["runs"]);
                    if !title.is_empty() {
                        let subtitle = join_runs(&r["subtitle"]["runs"]);
                        let raw_art = r["thumbnailRenderer"]["musicThumbnailRenderer"]["thumbnail"]
                            ["thumbnails"]
                            .as_array()
                            .and_then(|arr| arr.last())
                            .and_then(|t| t["url"].as_str())
                            .unwrap_or("");
                        out.push(BrowseCard {
                            kind: "album".to_string(),
                            service: "ytm".to_string(),
                            browse_id: browse_id.to_string(),
                            title,
                            subtitle,
                            art_url: upgrade_art_resolution(raw_art),
                        });
                    }
                }
            }
            for v in map.values() {
                collect_album_cards(v, out);
            }
        }
        Value::Array(arr) => {
            for v in arr {
                collect_album_cards(v, out);
            }
        }
        _ => {}
    }
}

fn extract_header_meta(root: &Value) -> (String, String, String) {
    fn walk(val: &Value) -> Option<(String, String, String)> {
        match val {
            Value::Object(map) => {
                for key in [
                    "musicResponsiveHeaderRenderer",
                    "musicDetailHeaderRenderer",
                    "musicImmersiveHeaderRenderer",
                    "musicVisualHeaderRenderer",
                ] {
                    if let Some(h) = map.get(key) {
                        let title = join_runs(&h["title"]["runs"]);
                        let mut sub = join_runs(&h["straplineTextOne"]["runs"]);
                        if sub.is_empty() {
                            sub = join_runs(&h["subtitle"]["runs"]);
                        }
                        let second_sub = join_runs(&h["secondSubtitle"]["runs"]);
                        if !second_sub.is_empty() {
                            if sub.is_empty() {
                                sub = second_sub;
                            } else {
                                sub = format!("{sub} • {second_sub}");
                            }
                        }
                        let raw_art = h["thumbnail"]["musicThumbnailRenderer"]["thumbnail"]
                            ["thumbnails"]
                            .as_array()
                            .or_else(|| {
                                h["thumbnail"]["croppedSquareThumbnailRenderer"]["thumbnail"]
                                    ["thumbnails"]
                                    .as_array()
                            })
                            .and_then(|arr| arr.last())
                            .and_then(|t| t["url"].as_str())
                            .unwrap_or("");
                        if !title.is_empty() {
                            return Some((title, sub, upgrade_art_resolution(raw_art)));
                        }
                    }
                }
                for v in map.values() {
                    if let Some(found) = walk(v) {
                        return Some(found);
                    }
                }
                None
            }
            Value::Array(arr) => {
                for v in arr {
                    if let Some(found) = walk(v) {
                        return Some(found);
                    }
                }
                None
            }
            _ => None,
        }
    }
    walk(root).unwrap_or_default()
}

fn parse_artist_from_subtitle(sub: &str) -> String {
    let parts: Vec<&str> = sub
        .split(['•', '·'])
        .map(str::trim)
        .filter(|p| !p.is_empty())
        .collect();
    for p in &parts {
        let lower = p.to_ascii_lowercase();
        if matches!(lower.as_str(), "album" | "single" | "ep" | "playlist") {
            continue;
        }
        if p.len() == 4 && p.chars().all(|c| c.is_ascii_digit()) {
            continue;
        }
        return (*p).to_string();
    }
    parts.first().copied().unwrap_or("").to_string()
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
        if let Some(runs) =
            meta_col["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"].as_array()
        {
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

    if album.is_empty() {
        if let Some(col2) = flex.get(2) {
            let txt = join_runs(&col2["musicResponsiveListItemFlexColumnRenderer"]["text"]["runs"]);
            if !txt.is_empty() && !txt.ends_with("plays") {
                album = txt;
            }
        }
    }

    if duration_ms == 0 {
        if let Some(fixed) = r["fixedColumns"].as_array() {
            for col in fixed {
                let txt =
                    join_runs(&col["musicResponsiveListItemFixedColumnRenderer"]["text"]["runs"]);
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

    let raw_art = r["thumbnail"]["musicThumbnailRenderer"]["thumbnail"]["thumbnails"]
        .as_array()
        .and_then(|arr| arr.last())
        .and_then(|t| t["url"].as_str())
        .map(str::to_string)
        .unwrap_or_else(|| format!("https://i.ytimg.com/vi/{video_id}/hqdefault.jpg"));
    let art_url = upgrade_art_resolution(&raw_art);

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
        format: String::new(),
    })
}

/// Upgrades tiny 60px/120px Google album art thumbnails to crisp 600x600 square covers.
fn upgrade_art_resolution(url: &str) -> String {
    if (url.contains("lh3.googleusercontent.com") || url.contains("yt3.ggpht.com"))
        && url.contains("=w")
    {
        if let Some(pos) = url.rfind('=') {
            return format!("{}=w600-h600-l90-rj", &url[..pos]);
        }
    }
    url.to_string()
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

#[cfg(test)]
mod tests {
    use super::*;
    use rusqlite::Connection;
    use tempfile::tempdir;

    #[test]
    fn synthetic_browser_profile_scopes_in_memory_and_protects_lifecycle() {
        shutdown_workers();
        let dir = tempdir().unwrap();
        let profile = dir.path().join("synthetic-ff");
        fs::create_dir_all(&profile).unwrap();
        let db_path = profile.join("cookies.sqlite");
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "PRAGMA user_version = 15;
                 CREATE TABLE moz_cookies (
                     host TEXT, name TEXT, value TEXT, path TEXT,
                     expiry INTEGER, isSecure INTEGER, originAttributes TEXT
                 );
                 INSERT INTO moz_cookies VALUES ('.youtube.com', 'SAPISID', 'synthetic-sid', '/', 0, 1, '');
                 INSERT INTO moz_cookies VALUES ('www.youtube.com', 'WATCH', 'synthetic-watch', '/', 0, 1, '');
                 INSERT INTO moz_cookies VALUES ('music.youtube.com', 'ADMIN', 'synthetic-admin', '/admin', 0, 1, '');
                 INSERT INTO moz_cookies VALUES ('example.invalid', 'UNRELATED', 'never-export', '/', 0, 1, '');
                 INSERT INTO moz_cookies VALUES ('notyoutube.com', 'LOOKALIKE', 'never-export-2', '/', 0, 1, '');",
            )
            .unwrap();
        }

        let spec = format!("firefox:{}", profile.display());
        let cfg = connect(&spec).expect("connect synthetic profile");
        assert_eq!(cfg.extra["authenticated"], true);
        assert_eq!(cfg.extra["cookies_from_browser"], spec);

        // Verify scoped session contents in memory.
        let session = export_youtube_cookies_from_browser(&spec).unwrap();
        assert_eq!(session.cookies.get("SAPISID").map(String::as_str), Some("synthetic-sid"));
        assert!(!session.cookies.contains_key("WATCH"));
        assert!(!session.cookies.contains_key("ADMIN"));
        assert!(!session.cookies.contains_key("UNRELATED"));
        assert!(!session.cookies.contains_key("LOOKALIKE"));
        assert!(session.jar.contains("SAPISID"));
        assert!(session.jar.contains("WATCH"));
        assert!(!session.jar.contains("ADMIN"));
        assert!(!session.jar.contains("UNRELATED"));
        assert!(!session.jar.contains("LOOKALIKE"));

        // Verify no omamp-cookies file was written to runtime or temp directories.
        for base in [dirs::runtime_dir(), Some(std::env::temp_dir())]
            .into_iter()
            .flatten()
        {
            let cookie_file = base
                .join("omamp-cookies")
                .join(format!("ytm-{}.txt", std::process::id()));
            assert!(!cookie_file.exists(), "unexpected cookie file {}", cookie_file.display());
        }

        // Seed stream cache and verify shutdown_workers purges both cookie_cache and stream_cache.
        stream_cache().lock().unwrap().insert(
            StreamCacheKey {
                spec: spec.clone(),
                target: "https://music.youtube.com/watch?v=synthetic".into(),
            },
            CachedStream {
                direct_ref: "direct-http://|https://example.invalid/audio".into(),
                resolved_at: Instant::now(),
            },
        );
        assert!(cookie_cache().lock().unwrap().is_some());
        assert!(!stream_cache().lock().unwrap().is_empty());

        shutdown_workers();
        assert!(cookie_cache().lock().unwrap().is_none());
        assert!(stream_cache().lock().unwrap().is_empty());
    }
}
