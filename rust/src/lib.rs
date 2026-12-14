pub mod audio;
pub mod db;
pub mod dsp;
pub mod ipc;
pub mod lyrics;
pub mod model;
pub mod services;

use std::ffi::{c_void, CStr, CString};
use std::os::raw::c_char;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

pub type NotifyCallback = extern "C" fn(*mut c_void);

#[derive(Clone, Copy)]
struct CallbackSlot {
    func: NotifyCallback,
    ctx: usize,
}

impl CallbackSlot {
    fn invoke(self) {
        (self.func)(self.ctx as *mut c_void);
    }
}

use rand::Rng;
use serde_json::{json, Value};

use crate::audio::AudioEngine;
use crate::db::Database;
use crate::ipc::IpcServer;
use crate::model::{EqSettings, PlayerSnapshot, RepeatMode, ServiceKind, Track};

struct EngineState {
    db: Database,
    cover_cache_dir: PathBuf,
    queue: Vec<Track>,
    queue_index: Option<usize>,
    shuffle: bool,
    repeat: RepeatMode,
    eq: EqSettings,
    status_message: String,
    active_source_url: Option<services::PlaybackSource>,
    raise_requested: bool,
    library_dirty: bool,
    visualizer_style: i32,
    visualizer_auto: bool,
}

pub struct OmampCore {
    state: Arc<Mutex<EngineState>>,
    audio: Arc<AudioEngine>,
    ipc_notify: Arc<Mutex<Option<CallbackSlot>>>,
    _ipc: Option<IpcServer>,
    enable_audio: bool,
}

impl Drop for OmampCore {
    fn drop(&mut self) {
        if self.enable_audio {
            services::ytm::shutdown_workers();
        }
    }
}

impl OmampCore {
    pub fn new(db_path: Option<PathBuf>, enable_audio: bool, enable_ipc: bool) -> Result<Self, String> {
        let path = db_path.unwrap_or_else(Database::default_path);
        let db = Database::open(&path)?;
        let eq = db.load_eq();
        let cover_cache_dir = path
            .parent()
            .unwrap_or_else(|| Path::new("."))
            .join("covers");

        let audio = Arc::new(AudioEngine::new(enable_audio));
        audio.update_eq(&eq);

        // Pre-warm the YouTube Music stream resolver in the background at launch
        // so the very first track plays immediately without cold Python/keyring startup.
        if enable_audio {
            if let Some(ytm_cfg) = db.load_service_config(ServiceKind::YouTubeMusic) {
                services::ytm::prewarm(Some(&ytm_cfg));
            }
        }

        let state = Arc::new(Mutex::new(EngineState {
            db,
            cover_cache_dir,
            queue: Vec::new(),
            queue_index: None,
            shuffle: false,
            repeat: RepeatMode::Off,
            eq,
            status_message: String::new(),
            active_source_url: None,
            raise_requested: false,
            library_dirty: false,
            visualizer_style: 0,
            visualizer_auto: false,
        }));

        let ipc_notify: Arc<Mutex<Option<CallbackSlot>>> = Arc::new(Mutex::new(None));

        let ipc_server = if enable_ipc {
            let st_ipc = state.clone();
            let au_ipc = audio.clone();
            let cb_ipc = ipc_notify.clone();
            IpcServer::start(ipc::socket_path(), move |req| {
                let res = dispatch_json(&st_ipc, &au_ipc, req);
                if let Some(cb) = *cb_ipc.lock().unwrap() {
                    cb.invoke();
                }
                res
            })
            .ok()
        } else {
            None
        };

        Ok(Self {
            state,
            audio,
            ipc_notify,
            _ipc: ipc_server,
            enable_audio,
        })
    }

    pub fn handle_command(&self, json_str: &str) -> String {
        dispatch_json(&self.state, &self.audio, json_str)
    }

    pub fn snapshot(&self) -> PlayerSnapshot {
        build_snapshot(&self.state, &self.audio)
    }
}

fn build_snapshot(state: &Arc<Mutex<EngineState>>, audio: &Arc<AudioEngine>) -> PlayerSnapshot {

    let st = state.lock().unwrap();
    let current = st
        .queue_index
        .and_then(|i| st.queue.get(i))
        .cloned();
    let duration_ms = current.as_ref().map(|t| t.duration_ms).unwrap_or(0);
    let pos = audio.position_ms();
    let (spectrum, level_left, level_right) = audio.telemetry();

    PlayerSnapshot {
        playing: audio.is_playing(),
        current_track: current,
        queue_index: st.queue_index.map(|i| i as i64).unwrap_or(-1),
        queue_len: st.queue.len(),
        position_ms: if duration_ms > 0 { pos.min(duration_ms) } else { pos },
        duration_ms,
        volume: audio.volume(),
        muted: audio.muted(),
        balance: audio.balance(),
        shuffle: st.shuffle,
        repeat: st.repeat,
        eq: st.eq.clone(),
        spectrum,
        level_left,
        level_right,
        status_message: st.status_message.clone(),
    }
}

fn play_at_index(
    state: &Arc<Mutex<EngineState>>,
    audio: &Arc<AudioEngine>,
    index: usize,
    start_ms: u64,
) -> Result<PlayerSnapshot, String> {
    let (track, resolved_url) = {
        let st = state.lock().unwrap();
        let track = st
            .queue
            .get(index)
            .cloned()
            .ok_or_else(|| "Queue index out of range".to_string())?;
        let url = services::resolve_playable_url(&st.db, &track)?;
        (track, url)
    };

    audio.play_source(resolved_url.clone(), start_ms)?;

    let next_prefetch: Vec<(Track, Option<crate::model::ServiceConfig>)> = {
        let mut st = state.lock().unwrap();
        st.queue_index = Some(index);
        st.active_source_url = Some(resolved_url);
        st.status_message = format!("Playing {} — {}", track.title, track.artist);
        let cfg = st.db.load_service_config(ServiceKind::YouTubeMusic);
        [index + 1, index + 2]
            .into_iter()
            .filter_map(|i| st.queue.get(i).cloned())
            .filter(|t| t.service == ServiceKind::YouTubeMusic)
            .map(|t| (t, cfg.clone()))
            .collect()
    };

    // Silently pre-resolve the next 2 YouTube Music tracks on the dedicated prefetch worker
    // so Next / auto-advance starts in ~75ms without blocking interactive clicks.
    if !next_prefetch.is_empty() {
        std::thread::spawn(move || {
            for (next_track, cfg) in next_prefetch {
                let id = next_track
                    .stream_ref
                    .strip_prefix("ytm:")
                    .unwrap_or(&next_track.service_track_id);
                services::ytm::prefetch_stream(cfg.as_ref(), id);
            }
        });
    }

    Ok(build_snapshot(state, audio))
}

fn advance_track(
    state: &Arc<Mutex<EngineState>>,
    audio: &Arc<AudioEngine>,
    delta: i32,
    natural_end: bool,
) -> Result<PlayerSnapshot, String> {
    let next_idx = {
        let st = state.lock().unwrap();
        if st.queue.is_empty() {
            drop(st); // build_snapshot acquires the same mutex.
            return Ok(build_snapshot(state, audio));
        }
        let cur = st.queue_index.unwrap_or(0);
        if natural_end && st.repeat == RepeatMode::One {
            Some(cur)
        } else if st.shuffle && st.queue.len() > 1 && delta > 0 {
            let mut rng = rand::thread_rng();
            let mut pick = rng.gen_range(0..st.queue.len());
            if pick == cur {
                pick = (pick + 1) % st.queue.len();
            }
            Some(pick)
        } else if delta > 0 {
            if cur + 1 < st.queue.len() {
                Some(cur + 1)
            } else if st.repeat == RepeatMode::All {
                Some(0)
            } else {
                None
            }
        } else if cur > 0 {
            Some(cur - 1)
        } else if st.repeat == RepeatMode::All {
            Some(st.queue.len() - 1)
        } else {
            Some(0)
        }
    };

    if let Some(idx) = next_idx {
        play_at_index(state, audio, idx, 0)
    } else {
        audio.stop();
        Ok(build_snapshot(state, audio))
    }
}

fn dispatch_json(state: &Arc<Mutex<EngineState>>, audio: &Arc<AudioEngine>, raw: &str) -> String {
    let req: Value = match serde_json::from_str(raw) {
        Ok(v) => v,
        Err(e) => return json!({ "ok": false, "error": format!("Invalid JSON: {e}") }).to_string(),
    };
    let op = req["op"].as_str().unwrap_or("");
    match dispatch_op(state, audio, op, &req) {
        Ok(data) => json!({ "ok": true, "data": data }).to_string(),
        Err(err) => {
            if let Ok(mut st) = state.lock() {
                st.status_message = err.clone();
            }
            json!({ "ok": false, "error": err }).to_string()
        }
    }
}

fn dispatch_op(
    state: &Arc<Mutex<EngineState>>,
    audio: &Arc<AudioEngine>,
    op: &str,
    req: &Value,
) -> Result<Value, String> {
    match op {
        "snapshot" | "status" => {
            let snap = build_snapshot(state, audio);
            Ok(serde_json::to_value(snap).unwrap_or(Value::Null))
        }
        "consume_raise" => {
            let mut st = state.lock().unwrap();
            let raised = st.raise_requested;
            st.raise_requested = false;
            let library_dirty = st.library_dirty;
            st.library_dirty = false;
            Ok(json!({
                "raise": raised,
                "library_dirty": library_dirty,
                "visualizer_style": st.visualizer_style,
                "visualizer_auto": st.visualizer_auto,
            }))
        }
        "raise" => {
            state.lock().unwrap().raise_requested = true;
            Ok(json!({ "raised": true }))
        }
        "visualizer" => {
            const MODE_COUNT: i32 = 9;
            const MODE_NAMES: [&str; 9] = [
                "spectrum", "reactor", "terrain", "plasma",
                "galaxy", "waveform", "sparks", "cascade", "balam",
            ];
            let mut st = state.lock().unwrap();
            let action = req["action"].as_str().unwrap_or("next").to_lowercase();
            match action.as_str() {
                "next" => st.visualizer_style = (st.visualizer_style + 1).rem_euclid(MODE_COUNT),
                "prev" | "previous" => st.visualizer_style = (st.visualizer_style - 1).rem_euclid(MODE_COUNT),
                "auto" => {
                    st.visualizer_auto = req["enabled"].as_bool().unwrap_or(!st.visualizer_auto);
                }
                "set" => {
                    if let Some(idx) = req["style"].as_i64() {
                        st.visualizer_style = (idx as i32).rem_euclid(MODE_COUNT);
                    } else if let Some(name) = req["name"].as_str() {
                        let lower = name.trim().to_lowercase();
                        if let Some(pos) = MODE_NAMES.iter().position(|&n| n == lower) {
                            st.visualizer_style = pos as i32;
                        } else if let Ok(num) = lower.parse::<i32>() {
                            // Support 1-based user numbers ("1".."8") or 0 ("0")
                            let zero_based = if (1..=MODE_COUNT).contains(&num) { num - 1 } else { num };
                            st.visualizer_style = zero_based.rem_euclid(MODE_COUNT);
                        }
                    }
                }
                "status" => {}
                other => {
                    if let Some(pos) = MODE_NAMES.iter().position(|&n| n == other) {
                        st.visualizer_style = pos as i32;
                    } else if let Ok(num) = other.parse::<i32>() {
                        let zero_based = if (1..=MODE_COUNT).contains(&num) { num - 1 } else { num };
                        st.visualizer_style = zero_based.rem_euclid(MODE_COUNT);
                    }
                }
            }
            let idx = st.visualizer_style.rem_euclid(MODE_COUNT) as usize;
            Ok(json!({
                "style": idx,
                "name": MODE_NAMES[idx],
                "auto": st.visualizer_auto,
            }))
        }
        "play" => {
            let has_current = state.lock().unwrap().queue_index.is_some();
            if has_current {
                audio.set_playing(true);
                Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
            } else if !state.lock().unwrap().queue.is_empty() {
                let snap = play_at_index(state, audio, 0, 0)?;
                Ok(serde_json::to_value(snap).unwrap())
            } else {
                Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
            }
        }
        "pause" => {
            audio.set_playing(false);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "toggle" => {
            if audio.is_playing() {
                audio.set_playing(false);
                Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
            } else {
                dispatch_op(state, audio, "play", req)
            }
        }
        "stop" => {
            audio.stop();
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "advance_ended" => {
            let still_current = {
                let st = state.lock().unwrap();
                st.queue_index.and_then(|i| st.queue.get(i)).map(|t| t.id.as_str()) == req["track_id"].as_str()
            };
            let snap = if still_current && !audio.is_playing() {
                advance_track(state, audio, 1, true)?
            } else {
                build_snapshot(state, audio)
            };
            Ok(serde_json::to_value(snap).unwrap())
        }
        "next" => {
            let snap = advance_track(state, audio, 1, false)?;
            Ok(serde_json::to_value(snap).unwrap())
        }
        "prev" => {
            if audio.position_ms() > 3000 {
                let idx = state.lock().unwrap().queue_index;
                if let Some(i) = idx {
                    let snap = play_at_index(state, audio, i, 0)?;
                    return Ok(serde_json::to_value(snap).unwrap());
                }
            }
            let snap = advance_track(state, audio, -1, false)?;
            Ok(serde_json::to_value(snap).unwrap())
        }
        "seek" => {
            let ms = req["position_ms"].as_u64().unwrap_or(0);
            let active = {
                let st = state.lock().unwrap();
                let id = st.queue_index.and_then(|i| st.queue.get(i)).map(|t| t.id.as_str());
                if req["track_id"].as_str().is_some_and(|expected| Some(expected) != id) {
                    drop(st);
                    return Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap());
                }
                (st.queue_index, st.active_source_url.clone())
            };
            if let (Some(_idx), Some(url)) = active {
                let was_playing = audio.is_playing();
                audio.play_source(url, ms)?;
                audio.set_playing(was_playing);
            }
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "volume" => {
            let v = req["value"].as_f64().unwrap_or(0.85) as f32;
            audio.set_volume(v);
            if v > 0.0 && audio.muted() {
                audio.set_muted(false);
            }
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "mute" => {
            let next = req["muted"].as_bool().unwrap_or(!audio.muted());
            audio.set_muted(next);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "balance" => {
            let b = req["value"].as_f64().unwrap_or(0.0) as f32;
            audio.set_balance(b);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "shuffle" => {
            let mut st = state.lock().unwrap();
            st.shuffle = req["enabled"].as_bool().unwrap_or(!st.shuffle);
            drop(st);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "repeat" => {
            let mut st = state.lock().unwrap();
            st.repeat = match req["mode"].as_str() {
                Some(m) => RepeatMode::from_str_loose(m),
                None => st.repeat.next(),
            };
            drop(st);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "set_eq" => {
            let eq: EqSettings = serde_json::from_value(req["eq"].clone())
                .map_err(|e| format!("invalid eq settings: {e}"))?;
            audio.update_eq(&eq);
            let mut st = state.lock().unwrap();
            let _ = st.db.save_eq(&eq);
            st.eq = eq;
            drop(st);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "apply_eq_preset" => {
            let name = req["preset"].as_str().unwrap_or("Flat");
            let bands = EqSettings::preset_bands(name)
                .ok_or_else(|| format!("Unknown EQ preset: {name}"))?;
            let mut st = state.lock().unwrap();
            st.eq.bands_db = bands;
            st.eq.preset = name.to_string();
            st.eq.enabled = true;
            let eq = st.eq.clone();
            let _ = st.db.save_eq(&eq);
            drop(st);
            audio.update_eq(&eq);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "play_local_file" => {
            let path = Path::new(req["path"].as_str().unwrap_or(""));
            if !path.is_absolute() || !path.is_file() || !services::local::is_audio_file(path) {
                return Err("Expected a local audio file".into());
            }
            let cache = state.lock().unwrap().cover_cache_dir.clone();
            let track = services::local::read_track(path, &cache).ok_or("Cannot read audio file")?;
            dispatch_op(state, audio, "set_queue_and_play", &json!({ "tracks": [track], "index": 0 }))
        }
        "set_queue_and_play" => {
            let mut tracks: Vec<Track> = serde_json::from_value(req["tracks"].clone())
                .map_err(|e| format!("invalid tracks: {e}"))?;
            tracks.iter_mut().for_each(Track::clear_private_locations);
            let index = req["index"].as_u64().unwrap_or(0) as usize;
            {
                let mut st = state.lock().unwrap();
                let _ = st.db.upsert_playlist_only_tracks(&tracks);
                st.queue = tracks;
                st.queue_index = None;
            }
            if state.lock().unwrap().queue.is_empty() {
                audio.stop();
                return Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap());
            }
            let clamped = index.min(state.lock().unwrap().queue.len() - 1);
            let snap = play_at_index(state, audio, clamped, 0)?;
            Ok(serde_json::to_value(snap).unwrap())
        }
        "play_queue_index" => {
            let index = req["index"].as_u64().unwrap_or(0) as usize;
            let snap = play_at_index(state, audio, index, 0)?;
            Ok(serde_json::to_value(snap).unwrap())
        }
        "enqueue_track" => {
            let mut track: Track = serde_json::from_value(req["track"].clone())
                .map_err(|e| format!("invalid track: {e}"))?;
            let mut st = state.lock().unwrap();
            let _ = st.db.upsert_playlist_only_tracks(std::slice::from_ref(&track));
            track.clear_private_locations();
            st.queue.push(track);
            let queue = st.queue.clone();
            drop(st);
            Ok(json!({ "queue": queue }))
        }
        "remove_queue_index" => {
            let idx = req["index"].as_u64().unwrap_or(0) as usize;
            let mut st = state.lock().unwrap();
            if idx < st.queue.len() {
                st.queue.remove(idx);
                if let Some(cur) = st.queue_index {
                    if idx < cur {
                        st.queue_index = Some(cur - 1);
                    } else if idx == cur {
                        st.queue_index = if st.queue.is_empty() {
                            None
                        } else {
                            Some(cur.min(st.queue.len() - 1))
                        };
                    }
                }
            }
            let queue = st.queue.clone();
            drop(st);
            Ok(json!({ "queue": queue }))
        }
        "clear_queue" => {
            audio.stop();
            let mut st = state.lock().unwrap();
            st.queue.clear();
            st.queue_index = None;
            st.active_source_url = None;
            drop(st);
            Ok(serde_json::to_value(build_snapshot(state, audio)).unwrap())
        }
        "get_queue" => {
            let st = state.lock().unwrap();
            Ok(json!({
                "queue": st.queue,
                "queue_index": st.queue_index.map(|i| i as i64).unwrap_or(-1)
            }))
        }
        "query_tracks" => {
            let svc = req["service"].as_str().and_then(ServiceKind::from_str_loose);
            let search = req["search"].as_str().unwrap_or("");
            let tracks = state.lock().unwrap().db.query_tracks(svc, search);
            Ok(json!({ "tracks": tracks }))
        }
        "service_statuses" => {
            let statuses = services::service_statuses(&state.lock().unwrap().db);
            Ok(json!({ "services": statuses }))
        }
        "local_folders" => {
            let folders = state.lock().unwrap().db.list_local_folders();
            Ok(json!({ "folders": folders }))
        }
        "add_local_folder" => {
            let folder = req["path"].as_str().unwrap_or("").trim();
            if folder.is_empty() {
                return Err("Folder path is required".into());
            }
            let cover_dir = {
                let st = state.lock().unwrap();
                st.db.add_local_folder(folder)?;
                st.cover_cache_dir.clone()
            };
            let scanned = services::local::scan_folders(&[folder.to_string()], &cover_dir);
            let count = scanned.len();
            {
                let mut st = state.lock().unwrap();
                st.db.upsert_tracks(&scanned)?;
                st.library_dirty = true;
                st.status_message = format!("Indexed {count} local tracks");
            }
            Ok(json!({ "indexed": count }))
        }
        "remove_local_folder" => {
            let folder = req["path"].as_str().unwrap_or("");
            state.lock().unwrap().db.remove_local_folder(folder)?;
            Ok(json!({ "removed": folder }))
        }
        "rescan_local" => {
            let (folders, cover_dir) = {
                let st = state.lock().unwrap();
                (st.db.list_local_folders(), st.cover_cache_dir.clone())
            };
            let scanned = services::local::scan_folders(&folders, &cover_dir);
            let count = scanned.len();
            state
                .lock()
                .unwrap()
                .db
                .replace_service_tracks(ServiceKind::Local, &scanned)?;
            Ok(json!({ "indexed": count }))
        }
        "connect_service" => {
            let svc_name = req["service"].as_str().unwrap_or("");
            let service = ServiceKind::from_str_loose(svc_name)
                .ok_or_else(|| format!("Unknown service: {svc_name}"))?;
            let cfg = match service {
                ServiceKind::Jellyfin => services::jellyfin::connect(
                    req["server_url"].as_str().unwrap_or(""),
                    req["username"].as_str().unwrap_or(""),
                    req["password"].as_str().unwrap_or(""),
                    req["token"].as_str().unwrap_or(""),
                )?,
                ServiceKind::Plex => services::plex::connect(
                    req["server_url"].as_str().unwrap_or(""),
                    req["token"].as_str().unwrap_or(""),
                )?,
                ServiceKind::Navidrome => services::navidrome::connect(
                    req["server_url"].as_str().unwrap_or(""),
                    req["username"].as_str().unwrap_or(""),
                    req["password"].as_str().unwrap_or(""),
                )?,
                ServiceKind::Spotify => services::spotify::connect(
                    req["client_id"].as_str().unwrap_or(""),
                    req["token"].as_str().unwrap_or(""),
                )?,
                ServiceKind::YouTubeMusic => {
                    services::ytm::connect(req["cookies_from_browser"].as_str().unwrap_or("auto"))?
                }
                ServiceKind::SoundCloud => services::soundcloud::connect(
                    req["token"].as_str().unwrap_or(""),
                    req["client_id"].as_str().unwrap_or(""),
                )?,
                ServiceKind::Local => {
                    return dispatch_op(state, audio, "add_local_folder", req);
                }
            };

            state.lock().unwrap().db.save_service_config(&cfg)?;
            if service == ServiceKind::Spotify && cfg.token.is_empty() {
                let mut st = state.lock().unwrap();
                st.status_message = "Spotify configured — an access token is needed to sync".into();
                return Ok(json!({ "synced": 0, "services": services::service_statuses(&st.db) }));
            }
            // Immediately load library for server-backed and authenticated services.
            let synced = match service {
                ServiceKind::Jellyfin => services::jellyfin::fetch_library(&cfg, 500)?,
                ServiceKind::Plex => services::plex::fetch_library(&cfg, 500)?,
                ServiceKind::Navidrome => services::navidrome::fetch_library(&cfg, 500)?,
                ServiceKind::Spotify => services::spotify::fetch_library(&cfg)?,
                ServiceKind::YouTubeMusic => {
                    let headers = services::ytm::fetch_playlist_headers(&cfg)?;
                    let mut st = state.lock().unwrap();
                    let count = headers.len();
                    for (title, browse_id) in headers {
                        let remote_key = format!("ytm:{browse_id}");
                        let _ = st.db.upsert_remote_playlist(&remote_key, &title);
                    }
                    st.status_message = if count > 0 {
                        format!("Connected YouTube Music ({count} playlists — click any playlist to load)")
                    } else {
                        "YouTube Music ready — search any song above".to_string()
                    };
                    Vec::new()
                }
                ServiceKind::SoundCloud | ServiceKind::Local => Vec::new(),
            };
            if !synced.is_empty() || service != ServiceKind::YouTubeMusic {
                state
                    .lock()
                    .unwrap()
                    .db
                    .replace_service_tracks(service, &synced)?;
            }
            if service != ServiceKind::YouTubeMusic {
                let mut st = state.lock().unwrap();
                st.status_message = if synced.is_empty() && service == ServiceKind::Jellyfin {
                    format!(
                        "Connected {} ({}) — no audio library items found on this server",
                        service.display_name(),
                        cfg.username
                    )
                } else {
                    format!(
                        "Connected {} ({} tracks)",
                        service.display_name(),
                        synced.len()
                    )
                };
            }
            let statuses = services::service_statuses(&state.lock().unwrap().db);
            Ok(json!({ "synced": synced.len(), "services": statuses }))
        }
        "disconnect_service" => {
            let svc_name = req["service"].as_str().unwrap_or("");
            let service = ServiceKind::from_str_loose(svc_name)
                .ok_or_else(|| format!("Unknown service: {svc_name}"))?;
            if service == ServiceKind::YouTubeMusic {
                services::ytm::shutdown_workers();
            }
            let mut st = state.lock().unwrap();
            st.db.delete_service_config(service)?;
            st.db.replace_service_tracks(service, &[])?;
            if service == ServiceKind::YouTubeMusic && st.active_source_url.as_ref().is_some_and(|src| {
                matches!(src, services::PlaybackSource::Public(u) if u.starts_with("ytdlp+cookies://") || u.starts_with("direct-http://"))
            }) {
                st.active_source_url = None;
            }
            let statuses = services::service_statuses(&st.db);
            Ok(json!({ "services": statuses }))
        }
        "plex_start_pin" => services::plex::start_pin(),
        "plex_poll_pin" => {
            let pin_id = req["pin_id"].as_i64().unwrap_or(0);
            let client_id = req["client_id"].as_str().unwrap_or("");
            let token = services::plex::poll_pin(pin_id, client_id)?;
            Ok(json!({ "token": token }))
        }
        "sync_service" => {
            let svc_name = req["service"].as_str().unwrap_or("");
            let service = ServiceKind::from_str_loose(svc_name)
                .ok_or_else(|| format!("Unknown service: {svc_name}"))?;
            if service == ServiceKind::Local {
                return dispatch_op(state, audio, "rescan_local", req);
            }
            let cfg = state
                .lock()
                .unwrap()
                .db
                .load_service_config(service)
                .ok_or_else(|| format!("{} is not connected", service.display_name()))?;
            let tracks = match service {
                ServiceKind::Jellyfin => services::jellyfin::fetch_library(&cfg, 1000)?,
                ServiceKind::Plex => services::plex::fetch_library(&cfg, 1000)?,
                ServiceKind::Navidrome => services::navidrome::fetch_library(&cfg, 1000)?,
                ServiceKind::Spotify => services::spotify::fetch_library(&cfg)?,
                ServiceKind::YouTubeMusic => {
                    let headers = services::ytm::fetch_playlist_headers(&cfg)?;
                    let mut st = state.lock().unwrap();
                    for (title, browse_id) in &headers {
                        let remote_key = format!("ytm:{browse_id}");
                        let _ = st.db.upsert_remote_playlist(&remote_key, title);
                    }
                    st.status_message = format!("Refreshed YouTube Music ({} playlists)", headers.len());
                    return Ok(json!({ "synced": headers.len() }));
                }
                ServiceKind::SoundCloud | ServiceKind::Local => Vec::new(),
            };
            let count = tracks.len();
            {
                let mut st = state.lock().unwrap();
                st.db.replace_service_tracks(service, &tracks)?;
                st.status_message = format!("Refreshed {} ({count} tracks)", service.display_name());
            }
            Ok(json!({ "synced": count }))
        }
        "remote_search" => {
            let svc_name = req["service"].as_str().unwrap_or("");
            let query = req["query"].as_str().unwrap_or("").trim();
            let service = ServiceKind::from_str_loose(svc_name)
                .ok_or_else(|| format!("Unknown service: {svc_name}"))?;
            if query.is_empty() {
                return Ok(json!({ "tracks": [], "artists": [], "albums": [], "playlists": [] }));
            }
            let cfg = state.lock().unwrap().db.load_service_config(service);
            if service == ServiceKind::YouTubeMusic {
                let rich = services::ytm::search_rich(cfg.as_ref(), query)?;
                return Ok(json!({
                    "tracks": rich.tracks,
                    "artists": rich.artists,
                    "albums": rich.albums,
                    "playlists": rich.playlists,
                }));
            }
            let (tracks, playlists) = match service {
                ServiceKind::Local => (
                    state.lock().unwrap().db.query_tracks(Some(ServiceKind::Local), query),
                    Vec::new(),
                ),
                ServiceKind::Jellyfin => {
                    let c = cfg.ok_or("Jellyfin is not connected")?;
                    std::thread::scope(|s| {
                        let h_tracks = s.spawn(|| services::jellyfin::search(&c, query, 50));
                        let h_playlists = s.spawn(|| services::jellyfin::search_playlists(&c, query, 20));
                        let tracks = h_tracks.join().unwrap_or_else(|_| Ok(Vec::new()))?;
                        let playlists = h_playlists.join().unwrap_or_default();
                        Ok::<_, String>((tracks, playlists))
                    })?
                }
                ServiceKind::Plex => {
                    let c = cfg.ok_or("Plex is not connected")?;
                    std::thread::scope(|s| {
                        let h_tracks = s.spawn(|| services::plex::search(&c, query, 50));
                        let h_playlists = s.spawn(|| services::plex::search_playlists(&c, query, 20));
                        let tracks = h_tracks.join().unwrap_or_else(|_| Ok(Vec::new()))?;
                        let playlists = h_playlists.join().unwrap_or_default();
                        Ok::<_, String>((tracks, playlists))
                    })?
                }
                ServiceKind::Navidrome => {
                    let c = cfg.ok_or("Navidrome is not connected")?;
                    std::thread::scope(|s| {
                        let h_tracks = s.spawn(|| services::navidrome::search(&c, query, 50));
                        let h_playlists = s.spawn(|| services::navidrome::search_playlists(&c, query, 20));
                        let tracks = h_tracks.join().unwrap_or_else(|_| Ok(Vec::new()))?;
                        let playlists = h_playlists.join().unwrap_or_default();
                        Ok::<_, String>((tracks, playlists))
                    })?
                }
                ServiceKind::Spotify => {
                    let c = cfg.ok_or("Spotify is not connected")?;
                    services::spotify::search_rich(&c, query, 30)?
                }
                ServiceKind::YouTubeMusic => (Vec::new(), Vec::new()),
                ServiceKind::SoundCloud => (
                    services::soundcloud::search(cfg.as_ref(), query, 25)?,
                    Vec::new(),
                ),
            };
            Ok(json!({ "tracks": tracks, "artists": [], "albums": [], "playlists": playlists }))
        }
        "browse_remote" => {
            let svc_name = req["service"].as_str().unwrap_or("ytm");
            let kind = req["kind"].as_str().unwrap_or("album");
            let browse_id = req["browse_id"].as_str().unwrap_or("").trim();
            if browse_id.is_empty() {
                return Err("browse_id is required".into());
            }
            let service = ServiceKind::from_str_loose(svc_name).unwrap_or(ServiceKind::YouTubeMusic);
            let cfg = state.lock().unwrap().db.load_service_config(service);
            match kind {
                "artist" => {
                    let (title, art_url, tracks, albums) =
                        services::ytm::browse_artist(cfg.as_ref(), browse_id)?;
                    Ok(json!({
                        "kind": "artist",
                        "title": title,
                        "subtitle": format!("{} songs · {} albums", tracks.len(), albums.len()),
                        "art_url": art_url,
                        "tracks": tracks,
                        "albums": albums,
                    }))
                }
                "playlist" => {
                    let (title, subtitle, art_url, tracks) = match service {
                        ServiceKind::Plex => {
                            let c = cfg.ok_or("Plex is not connected")?;
                            services::plex::browse_playlist(&c, browse_id)?
                        }
                        ServiceKind::Jellyfin => {
                            let c = cfg.ok_or("Jellyfin is not connected")?;
                            services::jellyfin::browse_playlist(&c, browse_id)?
                        }
                        ServiceKind::Spotify => {
                            let c = cfg.ok_or("Spotify is not connected")?;
                            services::spotify::browse_playlist(&c, browse_id)?
                        }
                        ServiceKind::Navidrome => {
                            let c = cfg.ok_or("Navidrome is not connected")?;
                            services::navidrome::browse_playlist(&c, browse_id)?
                        }
                        _ => services::ytm::browse_playlist(cfg.as_ref(), browse_id)?,
                    };
                    Ok(json!({
                        "kind": "playlist",
                        "title": title,
                        "subtitle": subtitle,
                        "art_url": art_url,
                        "tracks": tracks,
                        "albums": [],
                    }))
                }
                _ => {
                    let (title, subtitle, art_url, tracks) =
                        services::ytm::browse_album(cfg.as_ref(), browse_id)?;
                    Ok(json!({
                        "kind": "album",
                        "title": title,
                        "subtitle": subtitle,
                        "art_url": art_url,
                        "tracks": tracks,
                        "albums": [],
                    }))
                }
            }
        }
        "list_playlists" => {
            let playlists = state.lock().unwrap().db.list_playlists();
            Ok(json!({ "playlists": playlists }))
        }
        "create_playlist" => {
            let name = req["name"].as_str().unwrap_or("");
            let mut st = state.lock().unwrap();
            let pl = st.db.create_playlist(name)?;
            if !req["track"].is_null() {
                if let Ok(track) = serde_json::from_value::<Track>(req["track"].clone()) {
                    let _ = st.db.add_track_to_playlist(&pl.id, &track);
                }
            }
            Ok(json!({ "playlist": pl }))
        }
        "rename_playlist" => {
            let id = req["id"].as_str().unwrap_or("");
            let name = req["name"].as_str().unwrap_or("");
            state.lock().unwrap().db.rename_playlist(id, name)?;
            Ok(json!({ "renamed": true }))
        }
        "delete_playlist" => {
            let id = req["id"].as_str().unwrap_or("");
            state.lock().unwrap().db.delete_playlist(id)?;
            Ok(json!({ "deleted": true }))
        }
        "prefetch_track" => {
            let track: Track = serde_json::from_value(req["track"].clone())
                .map_err(|e| format!("invalid track: {e}"))?;
            if track.service == ServiceKind::YouTubeMusic {
                let cfg = state
                    .lock()
                    .unwrap()
                    .db
                    .load_service_config(ServiceKind::YouTubeMusic);
                std::thread::spawn(move || {
                    let id = track
                        .stream_ref
                        .strip_prefix("ytm:")
                        .unwrap_or(&track.service_track_id);
                    services::ytm::prefetch_stream(cfg.as_ref(), id);
                });
            }
            Ok(json!({ "queued": true }))
        }
        "playlist_tracks" => {
            let id = req["id"].as_str().unwrap_or("");
            let force = req["force"].as_bool().unwrap_or(false);
            let (cached, remote_id, ytm_cfg) = {
                let st = state.lock().unwrap();
                let cached = st.db.playlist_tracks(id);
                let pl = st.db.get_playlist(id);
                let remote = pl.map(|p| p.remote_id).unwrap_or_default();
                let ytm_cfg = st.db.load_service_config(ServiceKind::YouTubeMusic);
                (cached, remote, ytm_cfg)
            };
            let result_tracks = if (!cached.is_empty() && !force) || remote_id.is_empty() {
                cached
            } else if let Some(browse_id) = remote_id.strip_prefix("ytm:") {
                if let Some(cfg) = ytm_cfg.as_ref() {
                    let fetched = services::ytm::fetch_playlist_tracks(cfg, browse_id)?;
                    state
                        .lock()
                        .unwrap()
                        .db
                        .replace_playlist_tracks(id, &fetched)?;
                    fetched
                } else {
                    cached
                }
            } else {
                cached
            };
            // Pre-resolve the first 2 YouTube Music tracks of any opened playlist in the background.
            let prefetch_list: Vec<Track> = result_tracks
                .iter()
                .filter(|t| t.service == ServiceKind::YouTubeMusic)
                .take(2)
                .cloned()
                .collect();
            if !prefetch_list.is_empty() {
                let cfg_bg = ytm_cfg.clone();
                std::thread::spawn(move || {
                    for t in prefetch_list {
                        let vid = t.stream_ref.strip_prefix("ytm:").unwrap_or(&t.service_track_id);
                        services::ytm::prefetch_stream(cfg_bg.as_ref(), vid);
                    }
                });
            }
            Ok(json!({ "tracks": result_tracks }))
        }
        "add_to_playlist" => {
            let pl_id = req["playlist_id"].as_str().unwrap_or("");
            let track: Track = serde_json::from_value(req["track"].clone())
                .map_err(|e| format!("invalid track: {e}"))?;
            state
                .lock()
                .unwrap()
                .db
                .add_track_to_playlist(pl_id, &track)?;
            Ok(json!({ "added": true }))
        }
        "remove_from_playlist" => {
            let pl_id = req["playlist_id"].as_str().unwrap_or("");
            let pos = req["position"].as_u64().unwrap_or(0) as usize;
            state
                .lock()
                .unwrap()
                .db
                .remove_from_playlist(pl_id, pos)?;
            Ok(json!({ "removed": true }))
        }
        "fetch_lyrics" => {
            let track: Track = serde_json::from_value(req["track"].clone())
                .map_err(|e| format!("invalid track: {e}"))?;
            if track.service == ServiceKind::Local {
                if let Some(local) = lyrics::load_local_lrc(Path::new(&track.stream_ref)) {
                    return Ok(serde_json::to_value(local).unwrap());
                }
            }
            let fetched = lyrics::fetch_lrclib(
                &track.title,
                &track.artist,
                &track.album,
                track.duration_ms,
            )?;
            Ok(match fetched {
                Some(res) => serde_json::to_value(res).unwrap(),
                None => json!({ "synced": false, "source": "none", "lines": [] }),
            })
        }
        _ => Err(format!("Unknown operation: {op}")),
    }
}

// ============================================================================
// C ABI FFI for the Qt Quick C++ shell
// ============================================================================

fn into_c_string(s: String) -> *mut c_char {
    CString::new(s)
        .unwrap_or_else(|_| CString::new("{\"ok\":false,\"error\":\"interior nul\"}").unwrap())
        .into_raw()
}

/// Creates a new OmampCore Rust engine handle.
/// `db_path` may be null/empty to use the default XDG data directory.
#[no_mangle]
pub unsafe extern "C" fn omamp_new(
    db_path: *const c_char,
    enable_audio: bool,
    enable_ipc: bool,
) -> *mut OmampCore {
    let path = if db_path.is_null() {
        None
    } else {
        CStr::from_ptr(db_path)
            .to_str()
            .ok()
            .filter(|s| !s.is_empty())
            .map(PathBuf::from)
    };
    match OmampCore::new(path, enable_audio, enable_ipc) {
        Ok(core) => Box::into_raw(Box::new(core)),
        Err(_) => std::ptr::null_mut(),
    }
}

#[no_mangle]
pub unsafe extern "C" fn omamp_set_ipc_callback(
    ptr: *mut OmampCore,
    cb: Option<NotifyCallback>,
    ctx: *mut c_void,
) {
    if ptr.is_null() {
        return;
    }
    let core = &*ptr;
    *core.ipc_notify.lock().unwrap() = cb.map(|func| CallbackSlot {
        func,
        ctx: ctx as usize,
    });
}

#[no_mangle]
pub unsafe extern "C" fn omamp_free(ptr: *mut OmampCore) {
    if !ptr.is_null() {
        drop(Box::from_raw(ptr));
    }
}

#[no_mangle]
pub unsafe extern "C" fn omamp_command(ptr: *mut OmampCore, cmd_json: *const c_char) -> *mut c_char {
    if ptr.is_null() || cmd_json.is_null() {
        return into_c_string("{\"ok\":false,\"error\":\"null pointer\"}".to_string());
    }
    let core = &*ptr;
    let raw = match CStr::from_ptr(cmd_json).to_str() {
        Ok(s) => s,
        Err(_) => return into_c_string("{\"ok\":false,\"error\":\"invalid utf8\"}".to_string()),
    };
    into_c_string(core.handle_command(raw))
}

#[no_mangle]
pub unsafe extern "C" fn omamp_ipc_call(cmd_json: *const c_char) -> *mut c_char {
    if cmd_json.is_null() {
        return into_c_string("{\"ok\":false,\"error\":\"null command\"}".to_string());
    }
    let raw = match CStr::from_ptr(cmd_json).to_str() {
        Ok(s) => s,
        Err(_) => return into_c_string("{\"ok\":false,\"error\":\"invalid utf8\"}".to_string()),
    };
    match ipc::send_command(raw) {
        Ok(reply) => into_c_string(reply),
        Err(e) => into_c_string(json!({ "ok": false, "error": e }).to_string()),
    }
}

#[repr(C)]
pub struct OmampTelemetry {
    pub playing: bool,
    pub track_ended: bool,
    pub position_ms: u64,
    pub level_left: f32,
    pub level_right: f32,
    pub spectrum: [f32; 32],
}

/// Zero-allocation, zero-JSON fast path called on the 30fps playback timer.
/// Reports completion only; never resolves a source or touches the state mutex.
#[no_mangle]
pub unsafe extern "C" fn omamp_poll_telemetry(
    ptr: *mut OmampCore,
    out: *mut OmampTelemetry,
) -> bool {
    if ptr.is_null() || out.is_null() {
        return false;
    }
    let core = &*ptr;
    let ended = core.audio.take_track_ended();
    let (spec, l, r) = core.audio.telemetry();
    let mut arr = [0.0_f32; 32];
    for (dst, src) in arr.iter_mut().zip(spec.iter()) {
        *dst = *src;
    }
    *out = OmampTelemetry {
        playing: core.audio.is_playing(),
        track_ended: ended,
        position_ms: core.audio.position_ms(),
        level_left: l,
        level_right: r,
        spectrum: arr,
    };
    true
}

#[no_mangle]
pub unsafe extern "C" fn omamp_string_free(s: *mut c_char) {
    if !s.is_null() {
        drop(CString::from_raw(s));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn empty_queue_navigation_returns_without_blocking() {
        let (done, result) = std::sync::mpsc::channel();
        let worker = std::thread::spawn(move || {
            let dir = tempdir().unwrap();
            let core = OmampCore::new(Some(dir.path().join("test.db")), false, false).unwrap();
            for op in ["next", "prev"] {
                let reply: Value = serde_json::from_str(&core.handle_command(&json!({"op": op}).to_string())).unwrap();
                assert_eq!(reply["ok"], true);
                assert!(reply["data"]["current_track"].is_null());
            }
            done.send(()).unwrap();
        });
        result.recv_timeout(std::time::Duration::from_secs(3)).expect("empty queue navigation blocked");
        worker.join().unwrap();
    }

    #[test]
    fn pending_spotify_connection_and_refresh_preserve_library() {
        let dir = tempdir().unwrap();
        let core = OmampCore::new(Some(dir.path().join("fixture.db")), false, false).unwrap();
        let track = Track {
            id: "spotify:old".into(), service: ServiceKind::Spotify, service_track_id: "old".into(),
            title: "old".into(), artist: String::new(), album: String::new(), duration_ms: 0,
            track_number: None, year: None, art_url: String::new(), stream_ref: String::new(),
            bitrate_kbps: None, sample_rate_hz: None, format: String::new(),
        };
        core.state.lock().unwrap().db.upsert_tracks(&[track]).unwrap();
        let connect: Value = serde_json::from_str(&core.handle_command(
            r#"{"op":"connect_service","service":"spotify","client_id":"fixture"}"#)).unwrap();
        assert_eq!(connect["ok"], true);
        let count = || core.state.lock().unwrap().db.query_tracks(Some(ServiceKind::Spotify), "").len();
        assert_eq!(count(), 1);
        let refresh: Value = serde_json::from_str(&core.handle_command(
            r#"{"op":"sync_service","service":"spotify"}"#)).unwrap();
        assert_eq!(refresh["ok"], false);
        assert_eq!(count(), 1);
    }

    #[test]
    fn public_replies_strip_legacy_provider_urls() {
        let dir = tempdir().unwrap();
        let core = OmampCore::new(Some(dir.path().join("fixture.db")), false, false).unwrap();
        for service in ["plex", "jellyfin", "navidrome"] {
            let track = json!({"service": service, "id":format!("{service}:7"), "service_track_id":"7", "title":"fixture", "artist":"", "album":"", "format":"", "duration_ms":0, "stream_ref":"http://fixture.invalid/?token=synthetic-token", "art_url":"http://fixture.invalid/art?token=synthetic-token"});
            for cmd in [json!({"op":"enqueue_track", "track":track}), json!({"op":"get_queue"}), json!({"op":"status"}), json!({"op":"query_tracks"})] {
                if cmd["op"] == "status" {
                    let mut st = core.state.lock().unwrap();
                    st.queue_index = st.queue.len().checked_sub(1);
                }
                let reply = core.handle_command(&cmd.to_string());
                let data: Value = serde_json::from_str(&reply).unwrap();
                assert_eq!(data["ok"], true, "{reply}");
                assert!(!reply.contains("synthetic-token"));
            }
        }
    }

    #[test]
    fn engine_manages_queue_eq_and_playlists() {
        let dir = tempdir().unwrap();
        let core = OmampCore::new(Some(dir.path().join("omamp.db")), false, false).unwrap();

        let status: Value = serde_json::from_str(&core.handle_command(r#"{"op":"service_statuses"}"#)).unwrap();
        assert_eq!(status["ok"], true);
        assert_eq!(status["data"]["services"].as_array().unwrap().len(), 7);

        let pl: Value = serde_json::from_str(&core.handle_command(r#"{"op":"create_playlist","name":"Omarchy Mix"}"#)).unwrap();
        assert_eq!(pl["ok"], true);
        assert_eq!(pl["data"]["playlist"]["name"], "Omarchy Mix");

        let eq: Value = serde_json::from_str(&core.handle_command(r#"{"op":"apply_eq_preset","preset":"Bass Boost"}"#)).unwrap();
        assert_eq!(eq["ok"], true);
        assert_eq!(eq["data"]["eq"]["preset"], "Bass Boost");
        assert_eq!(eq["data"]["eq"]["bands_db"][0], 6.0);
    }
}
