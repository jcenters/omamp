use std::collections::HashMap;
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::PathBuf;
use std::process::{Child, ChildStdin, ChildStdout, Command, Stdio};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use base64::Engine;
use serde_json::{json, Value};
use sha1::{Digest, Sha1};

use crate::model::{ServiceConfig, ServiceKind, Track};

const YTM_ORIGIN: &str = "https://music.youtube.com";
const YTM_UA: &str =
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

struct CookieCache {
    spec: String,
    cookies: HashMap<String, String>,
    cookie_file: PathBuf,
    fetched_at: Instant,
}

fn cookie_cache() -> &'static Mutex<Option<CookieCache>> {
    static CACHE: OnceLock<Mutex<Option<CookieCache>>> = OnceLock::new();
    CACHE.get_or_init(|| Mutex::new(None))
}

struct CachedStream {
    direct_ref: String,
    resolved_at: Instant,
}

fn stream_cache() -> &'static Mutex<HashMap<String, CachedStream>> {
    static CACHE: OnceLock<Mutex<HashMap<String, CachedStream>>> = OnceLock::new();
    CACHE.get_or_init(|| Mutex::new(HashMap::new()))
}

struct WarmResolver {
    spec: String,
    _child: Child,
    stdin: ChildStdin,
    stdout: BufReader<ChildStdout>,
}

fn warm_resolver() -> &'static Mutex<Option<WarmResolver>> {
    static WORKER: OnceLock<Mutex<Option<WarmResolver>>> = OnceLock::new();
    WORKER.get_or_init(|| Mutex::new(None))
}

fn prefetch_resolver() -> &'static Mutex<Option<WarmResolver>> {
    static WORKER: OnceLock<Mutex<Option<WarmResolver>>> = OnceLock::new();
    WORKER.get_or_init(|| Mutex::new(None))
}

const RESOLVER_SCRIPT: &str = r#"
import sys, json, os, shutil
ytdlp_bin = shutil.which("yt-dlp") or "/usr/bin/yt-dlp"
sys.path.insert(0, ytdlp_bin)
import yt_dlp

cookie_file = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] else None

def make_ydl(fast):
    opts = {
        "quiet": True,
        "no_warnings": True,
        "format": "bestaudio[protocol=https]/bestaudio[protocol=http]/bestaudio/best",
        "js_runtimes": {"node": {}},
    }
    if cookie_file and os.path.isfile(cookie_file):
        opts["cookiefile"] = cookie_file
    if fast:
        opts["extractor_args"] = {"youtube": {"player_client": ["web_music"], "player_skip": ["webpage"]}}
    return yt_dlp.YoutubeDL(opts)

ydl_fast = make_ydl(True)
ydl_fallback = make_ydl(False)

for raw in sys.stdin:
    target = raw.strip()
    if not target:
        continue
    try:
        try:
            info = ydl_fast.extract_info(target, download=False)
        except Exception:
            info = ydl_fallback.extract_info(target, download=False)
        url = info.get("url") or ""
        hdrs = info.get("http_headers") or {}
        hdr_str = "".join(f"{k}: {v}\r\n" for k, v in hdrs.items())
        if url:
            print(json.dumps({"ok": True, "url": url, "headers": hdr_str}), flush=True)
        else:
            print(json.dumps({"ok": False, "error": "no url"}), flush=True)
    except Exception as e:
        print(json.dumps({"ok": False, "error": str(e)[:200]}), flush=True)
"#;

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

/// Uses cliamp's zero-network `yt-dlp` browser cookie export trick to extract `.youtube.com`
/// cookies from the user's existing browser session without ever asking the user to copy cookies.
/// Keeps a private `0600` cookie file cached for 30 minutes so the warm playback resolver never
/// re-unlocks GNOME Keyring per song.
fn export_youtube_cookies_from_browser(spec: &str) -> Result<(HashMap<String, String>, PathBuf), String> {
    if let Ok(guard) = cookie_cache().lock() {
        if let Some(entry) = guard.as_ref() {
            if entry.spec == spec
                && entry.cookie_file.is_file()
                && entry.fetched_at.elapsed() < Duration::from_secs(1800)
            {
                return Ok((entry.cookies.clone(), entry.cookie_file.clone()));
            }
        }
    }

    let tmp_dir = dirs::runtime_dir()
        .unwrap_or_else(std::env::temp_dir)
        .join("omamp-cookies");
    fs::create_dir_all(&tmp_dir).map_err(|e| format!("create cookie dir: {e}"))?;
    let cookie_file: PathBuf = tmp_dir.join(format!("ytm-{}.txt", std::process::id()));
    fs::write(&cookie_file, "# Netscape HTTP Cookie File\n")
        .map_err(|e| format!("prepare cookie file: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = fs::set_permissions(&cookie_file, fs::Permissions::from_mode(0o600));
    }

    let mut child = Command::new("yt-dlp")
        .args([
            "--ignore-config",
            "--no-cache-dir",
            "--simulate",
            "--cookies-from-browser",
            spec,
            "--cookies",
        ])
        .arg(&cookie_file)
        .args(["--load-info-json", "-"])
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| {
            let _ = fs::remove_file(&cookie_file);
            format!("Failed to invoke yt-dlp: {e}")
        })?;

    if let Some(mut stdin) = child.stdin.take() {
        let _ = stdin.write_all(b"[]");
    }
    let output = child.wait_with_output().map_err(|e| {
        let _ = fs::remove_file(&cookie_file);
        format!("yt-dlp cookie export failed: {e}")
    })?;

    let raw = fs::read_to_string(&cookie_file).unwrap_or_default();

    if !output.status.success() && raw.lines().count() <= 1 {
        let _ = fs::remove_file(&cookie_file);
        return Err(format!("Could not read cookies from '{spec}'"));
    }

    let mut cookies = HashMap::new();
    for line in raw.lines() {
        if line.is_empty() || (line.starts_with('#') && !line.starts_with("#HttpOnly_")) {
            continue;
        }
        let cols: Vec<&str> = line.split('\t').collect();
        if cols.len() >= 7 {
            let dom = cols[0].trim_start_matches("#HttpOnly_");
            if dom.ends_with("youtube.com") {
                cookies.insert(cols[5].to_string(), cols[6].to_string());
            }
        }
    }

    if cookies.contains_key("SAPISID") || cookies.contains_key("__Secure-3PAPISID") {
        if let Ok(mut guard) = cookie_cache().lock() {
            *guard = Some(CookieCache {
                spec: spec.to_string(),
                cookies: cookies.clone(),
                cookie_file: cookie_file.clone(),
                fetched_at: Instant::now(),
            });
        }
        Ok((cookies, cookie_file))
    } else {
        let _ = fs::remove_file(&cookie_file);
        Err(format!(
            "No signed-in YouTube Music session found in '{spec}'"
        ))
    }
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
        .map(|(map, _)| map)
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
    let body = json!({
        "context": web_remix_context(),
        "query": q,
        // Official YouTube Music "Songs" filter param.
        "params": "EgWKAQIIAWoKEAMQBBAJEAoQBQ%3D%3D"
    });
    let data = innertube_post("search", body, cookies.as_ref())?;
    Ok(extract_tracks(&data, limit.clamp(1, 50)))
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
        let cookie_path = if !browser.is_empty() {
            export_youtube_cookies_from_browser(&browser)
                .ok()
                .map(|(_, p)| p.to_string_lossy().to_string())
                .unwrap_or_default()
        } else {
            String::new()
        };
        let _ = ensure_worker(warm_resolver(), &browser, &cookie_path);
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

    if let Ok(cache) = stream_cache().lock() {
        if let Some(entry) = cache.get(&target) {
            if entry.resolved_at.elapsed() < Duration::from_secs(3 * 3600) {
                return Ok(entry.direct_ref.clone());
            }
        }
    }

    let browser = cfg
        .and_then(|c| c.extra["cookies_from_browser"].as_str())
        .map(str::trim)
        .unwrap_or("");

    let cookie_path = if !browser.is_empty() {
        export_youtube_cookies_from_browser(browser)
            .ok()
            .map(|(_, p)| p.to_string_lossy().to_string())
            .unwrap_or_default()
    } else {
        String::new()
    };

    let slot = if background {
        prefetch_resolver()
    } else {
        warm_resolver()
    };
    if let Ok(direct_ref) = resolve_via_worker(slot, browser, &cookie_path, &target) {
        if let Ok(mut cache) = stream_cache().lock() {
            cache.insert(
                target,
                CachedStream {
                    direct_ref: direct_ref.clone(),
                    resolved_at: Instant::now(),
                },
            );
        }
        return Ok(direct_ref);
    }

    if browser.is_empty() {
        Ok(format!("ytdlp://{target}"))
    } else {
        Ok(format!("ytdlp+cookies://{browser}|{target}"))
    }
}

fn ensure_worker(
    slot: &'static Mutex<Option<WarmResolver>>,
    spec: &str,
    cookie_path: &str,
) -> Result<(), String> {
    let mut guard = slot.lock().map_err(|_| "resolver lock".to_string())?;
    let needs_spawn = match guard.as_ref() {
        Some(w) => w.spec != spec,
        None => true,
    };
    if needs_spawn {
        *guard = None;
        let mut child = Command::new("python3")
            .args(["-u", "-c", RESOLVER_SCRIPT, cookie_path])
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .map_err(|e| format!("spawn resolver: {e}"))?;
        let stdin = child.stdin.take().ok_or("resolver stdin")?;
        let stdout = BufReader::new(child.stdout.take().ok_or("resolver stdout")?);
        *guard = Some(WarmResolver {
            spec: spec.to_string(),
            _child: child,
            stdin,
            stdout,
        });
    }
    Ok(())
}

fn resolve_via_worker(
    slot: &'static Mutex<Option<WarmResolver>>,
    spec: &str,
    cookie_path: &str,
    target: &str,
) -> Result<String, String> {
    ensure_worker(slot, spec, cookie_path)?;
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
