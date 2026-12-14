use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use rusqlite::{params, Connection, OptionalExtension};

use crate::model::{EqSettings, Playlist, ServiceConfig, ServiceKind, Track};

pub struct Database {
    conn: Connection,
}

impl Database {
    pub fn open(path: &Path) -> Result<Self, String> {
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent).map_err(|e| format!("create db dir: {e}"))?;
        }
        let conn = Connection::open(path).map_err(|e| format!("open sqlite: {e}"))?;
        conn.execute_batch(
            "
            PRAGMA journal_mode = WAL;
            PRAGMA foreign_keys = ON;

            CREATE TABLE IF NOT EXISTS settings (
                key TEXT PRIMARY KEY,
                value TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS local_folders (
                path TEXT PRIMARY KEY,
                added_at INTEGER NOT NULL
            );

            CREATE TABLE IF NOT EXISTS tracks (
                id TEXT PRIMARY KEY,
                service TEXT NOT NULL,
                service_track_id TEXT NOT NULL,
                title TEXT NOT NULL,
                artist TEXT NOT NULL,
                album TEXT NOT NULL,
                duration_ms INTEGER NOT NULL,
                track_number INTEGER,
                year INTEGER,
                art_url TEXT NOT NULL,
                stream_ref TEXT NOT NULL,
                bitrate_kbps INTEGER,
                sample_rate_hz INTEGER,
                format TEXT NOT NULL,
                updated_at INTEGER NOT NULL,
                in_library INTEGER NOT NULL DEFAULT 1
            );
            CREATE INDEX IF NOT EXISTS idx_tracks_service ON tracks(service);

            CREATE TABLE IF NOT EXISTS playlists (
                id TEXT PRIMARY KEY,
                name TEXT NOT NULL,
                updated_at INTEGER NOT NULL,
                remote_id TEXT NOT NULL DEFAULT ''
            );

            CREATE TABLE IF NOT EXISTS playlist_items (
                playlist_id TEXT NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,
                position INTEGER NOT NULL,
                track_id TEXT NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,
                PRIMARY KEY (playlist_id, position)
            );

            CREATE TABLE IF NOT EXISTS service_configs (
                service TEXT PRIMARY KEY,
                server_url TEXT NOT NULL,
                username TEXT NOT NULL,
                token TEXT NOT NULL,
                extra_json TEXT NOT NULL
            );
            ",
        )
        .map_err(|e| format!("init schema: {e}"))?;

        // Safe migrations for existing databases.
        let _ = conn.execute(
            "ALTER TABLE playlists ADD COLUMN remote_id TEXT NOT NULL DEFAULT ''",
            [],
        );
        let _ = conn.execute(
            "ALTER TABLE tracks ADD COLUMN in_library INTEGER NOT NULL DEFAULT 1",
            [],
        );

        // Old provider tracks contained reusable credentials. Keep IDs and playlist membership.
        conn.execute("UPDATE tracks SET art_url='', stream_ref=''
                      WHERE service IN ('plex','jellyfin','navidrome') AND (art_url!='' OR stream_ref!='')", [])
            .map_err(|e| format!("migrate provider track metadata: {e}"))?;
        Ok(Self { conn })
    }

    pub fn default_path() -> PathBuf {
        let base = dirs::data_local_dir().unwrap_or_else(|| PathBuf::from("."));
        base.join("omamp").join("omamp.db")
    }

    fn now_secs() -> i64 {
        SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0)
    }

    pub fn get_setting(&self, key: &str) -> Option<String> {
        self.conn
            .query_row("SELECT value FROM settings WHERE key = ?1", [key], |r| {
                r.get::<_, String>(0)
            })
            .optional()
            .ok()
            .flatten()
    }

    pub fn set_setting(&self, key: &str, value: &str) -> Result<(), String> {
        self.conn
            .execute(
                "INSERT INTO settings (key, value) VALUES (?1, ?2)
                 ON CONFLICT(key) DO UPDATE SET value = excluded.value",
                params![key, value],
            )
            .map_err(|e| format!("save setting: {e}"))?;
        Ok(())
    }

    pub fn load_eq(&self) -> EqSettings {
        self.get_setting("eq")
            .and_then(|s| serde_json::from_str(&s).ok())
            .unwrap_or_default()
    }

    pub fn save_eq(&self, eq: &EqSettings) -> Result<(), String> {
        let json = serde_json::to_string(eq).map_err(|e| e.to_string())?;
        self.set_setting("eq", &json)
    }

    pub fn list_local_folders(&self) -> Vec<String> {
        let mut stmt = match self
            .conn
            .prepare("SELECT path FROM local_folders ORDER BY added_at ASC")
        {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        };
        stmt.query_map([], |r| r.get::<_, String>(0))
            .ok()
            .map(|rows| rows.filter_map(Result::ok).collect())
            .unwrap_or_default()
    }

    pub fn add_local_folder(&self, path: &str) -> Result<(), String> {
        self.conn
            .execute(
                "INSERT OR IGNORE INTO local_folders (path, added_at) VALUES (?1, ?2)",
                params![path, Self::now_secs()],
            )
            .map_err(|e| format!("add folder: {e}"))?;
        Ok(())
    }

    pub fn remove_local_folder(&mut self, path: &str) -> Result<(), String> {
        if path.is_empty() { return Err("Folder path cannot be empty".into()); }
        let tx = self.conn.transaction().map_err(|e| e.to_string())?;
        tx.execute("DELETE FROM local_folders WHERE path = ?1", [path])
            .map_err(|e| format!("remove folder: {e}"))?;
        let prefix = format!("{}/", path.trim_end_matches('/'));
        tx.execute(
            "DELETE FROM tracks WHERE service = 'local' AND (stream_ref = ?1 OR instr(stream_ref, ?2) = 1)",
            params![path, prefix],
        ).map_err(|e| format!("remove folder tracks: {e}"))?;
        tx.commit().map_err(|e| e.to_string())
    }

    pub fn upsert_tracks(&mut self, tracks: &[Track]) -> Result<(), String> {
        self.upsert_tracks_with_flag(tracks, true)
    }

    pub fn upsert_playlist_only_tracks(&mut self, tracks: &[Track]) -> Result<(), String> {
        self.upsert_tracks_with_flag(tracks, false)
    }

    fn upsert_tracks_with_flag(&mut self, tracks: &[Track], in_library: bool) -> Result<(), String> {
        let tx = self.conn.transaction().map_err(|e| e.to_string())?;
        Self::upsert_tracks_in(&tx, tracks, in_library)?;
        tx.commit().map_err(|e| e.to_string())
    }

    fn upsert_tracks_in(tx: &rusqlite::Transaction<'_>, tracks: &[Track], in_library: bool) -> Result<(), String> {
        let now = Self::now_secs();
        let flag: i64 = if in_library { 1 } else { 0 };
        {
            let mut stmt = tx
                .prepare(
                    "INSERT INTO tracks (
                        id, service, service_track_id, title, artist, album,
                        duration_ms, track_number, year, art_url, stream_ref,
                        bitrate_kbps, sample_rate_hz, format, updated_at, in_library
                    ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13, ?14, ?15, ?16)
                    ON CONFLICT(id) DO UPDATE SET
                        title = excluded.title,
                        artist = excluded.artist,
                        album = excluded.album,
                        duration_ms = excluded.duration_ms,
                        track_number = excluded.track_number,
                        year = excluded.year,
                        art_url = excluded.art_url,
                        stream_ref = excluded.stream_ref,
                        bitrate_kbps = excluded.bitrate_kbps,
                        sample_rate_hz = excluded.sample_rate_hz,
                        format = excluded.format,
                        updated_at = excluded.updated_at,
                        in_library = MAX(tracks.in_library, excluded.in_library)",
                )
                .map_err(|e| e.to_string())?;

            for t in tracks {
                stmt.execute(params![
                    t.id,
                    t.service.as_str(),
                    t.service_track_id,
                    t.title,
                    t.artist,
                    t.album,
                    t.duration_ms as i64,
                    t.track_number.map(|v| v as i64),
                    t.year.map(|v| v as i64),
                    if t.service.uses_private_stream() { "" } else { &t.art_url },
                    if t.service.uses_private_stream() { "" } else { &t.stream_ref },
                    t.bitrate_kbps.map(|v| v as i64),
                    t.sample_rate_hz.map(|v| v as i64),
                    t.format,
                    now,
                    flag
                ])
                .map_err(|e| e.to_string())?;
            }
        }
        Ok(())
    }

    pub fn replace_service_tracks(
        &mut self,
        service: ServiceKind,
        tracks: &[Track],
    ) -> Result<(), String> {
        let keep: HashSet<&str> = tracks.iter().map(|t| t.id.as_str()).collect();
        let tx = self.conn.transaction().map_err(|e| e.to_string())?;
        Self::upsert_tracks_in(&tx, tracks, true)?;
        // Delete stale tracks for this service not in playlists.
        let existing: Vec<String> = {
            let mut stmt = tx
                .prepare("SELECT id FROM tracks WHERE service = ?1")
                .map_err(|e| e.to_string())?;
            let rows = stmt
                .query_map([service.as_str()], |r| r.get::<_, String>(0))
                .map_err(|e| e.to_string())?
                .collect::<Result<_, _>>()
                .map_err(|e| e.to_string())?;
            rows
        };
        for id in existing {
            if !keep.contains(id.as_str()) {
                tx.execute(
                    "DELETE FROM tracks WHERE id = ?1 AND NOT EXISTS (SELECT 1 FROM playlist_items WHERE track_id = ?1)",
                    [id],
                ).map_err(|e| e.to_string())?;
            }
        }
        tx.commit().map_err(|e| e.to_string())
    }

    pub fn query_tracks(&self, service: Option<ServiceKind>, search: &str) -> Vec<Track> {
        let q = search.trim().to_ascii_lowercase();
        let like = format!("%{q}%");

        let is_ytm = matches!(service, Some(ServiceKind::YouTubeMusic));
        let sql = match (service, is_ytm, q.is_empty()) {
            (Some(_), true, true) => {
                // YouTube Music view shows tracks from the user's own playlists / likes
                // (never random stray search results, and never misleadingly empty).
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks
                 WHERE service = ?1
                   AND (in_library = 1 OR EXISTS (SELECT 1 FROM playlist_items pi WHERE pi.track_id = tracks.id))
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
            (Some(_), true, false) => {
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks
                 WHERE service = ?1
                   AND (in_library = 1 OR EXISTS (SELECT 1 FROM playlist_items pi WHERE pi.track_id = tracks.id))
                   AND (LOWER(title) LIKE ?2 OR LOWER(artist) LIKE ?2 OR LOWER(album) LIKE ?2)
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
            (Some(_), false, true) => {
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks WHERE in_library = 1 AND service = ?1
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
            (Some(_), false, false) => {
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks WHERE in_library = 1 AND service = ?1
                   AND (LOWER(title) LIKE ?2 OR LOWER(artist) LIKE ?2 OR LOWER(album) LIKE ?2)
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
            (None, _, true) => {
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks WHERE in_library = 1
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
            (None, _, false) => {
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks
                 WHERE in_library = 1
                   AND (LOWER(title) LIKE ?1 OR LOWER(artist) LIKE ?1 OR LOWER(album) LIKE ?1)
                 ORDER BY LOWER(artist), LOWER(album), COALESCE(track_number, 9999), LOWER(title)
                 LIMIT 2000"
            }
        };

        let mut stmt = match self.conn.prepare(sql) {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        };

        let mapper = |r: &rusqlite::Row<'_>| -> rusqlite::Result<Track> {
            let svc_str: String = r.get(1)?;
            Ok(Track {
                id: r.get(0)?,
                service: ServiceKind::from_str_loose(&svc_str).unwrap_or(ServiceKind::Local),
                service_track_id: r.get(2)?,
                title: r.get(3)?,
                artist: r.get(4)?,
                album: r.get(5)?,
                duration_ms: r.get::<_, i64>(6)?.max(0) as u64,
                track_number: r.get::<_, Option<i64>>(7)?.map(|v| v.max(0) as u32),
                year: r.get::<_, Option<i64>>(8)?.map(|v| v.max(0) as u32),
                art_url: r.get(9)?,
                stream_ref: r.get(10)?,
                bitrate_kbps: r.get::<_, Option<i64>>(11)?.map(|v| v.max(0) as u32),
                sample_rate_hz: r.get::<_, Option<i64>>(12)?.map(|v| v.max(0) as u32),
                format: r.get(13)?,
            })
        };

        let rows = match (service, q.is_empty()) {
            (Some(s), true) => stmt.query_map([s.as_str()], mapper),
            (Some(s), false) => stmt.query_map(params![s.as_str(), like], mapper),
            (None, true) => stmt.query_map([], mapper),
            (None, false) => stmt.query_map([like], mapper),
        };

        rows.ok()
            .map(|it| it.filter_map(Result::ok).collect())
            .unwrap_or_default()
    }

    pub fn count_tracks(&self, service: ServiceKind) -> usize {
        let sql = if service == ServiceKind::YouTubeMusic {
            "SELECT COUNT(*) FROM tracks
             WHERE service = ?1
               AND (in_library = 1 OR EXISTS (SELECT 1 FROM playlist_items pi WHERE pi.track_id = tracks.id))"
        } else {
            "SELECT COUNT(*) FROM tracks WHERE in_library = 1 AND service = ?1"
        };
        self.conn
            .query_row(sql, [service.as_str()], |r| r.get::<_, i64>(0))
            .unwrap_or(0)
            .max(0) as usize
    }

    pub fn get_track(&self, id: &str) -> Option<Track> {
        self.conn
            .query_row(
                "SELECT id, service, service_track_id, title, artist, album, duration_ms,
                        track_number, year, art_url, stream_ref, bitrate_kbps, sample_rate_hz, format
                 FROM tracks WHERE id = ?1",
                [id],
                |r| {
                    let svc_str: String = r.get(1)?;
                    Ok(Track {
                        id: r.get(0)?,
                        service: ServiceKind::from_str_loose(&svc_str).unwrap_or(ServiceKind::Local),
                        service_track_id: r.get(2)?,
                        title: r.get(3)?,
                        artist: r.get(4)?,
                        album: r.get(5)?,
                        duration_ms: r.get::<_, i64>(6)?.max(0) as u64,
                        track_number: r.get::<_, Option<i64>>(7)?.map(|v| v.max(0) as u32),
                        year: r.get::<_, Option<i64>>(8)?.map(|v| v.max(0) as u32),
                        art_url: r.get(9)?,
                        stream_ref: r.get(10)?,
                        bitrate_kbps: r.get::<_, Option<i64>>(11)?.map(|v| v.max(0) as u32),
                        sample_rate_hz: r.get::<_, Option<i64>>(12)?.map(|v| v.max(0) as u32),
                        format: r.get(13)?,
                    })
                },
            )
            .optional()
            .ok()
            .flatten()
    }

    pub fn list_playlists(&self) -> Vec<Playlist> {
        let mut stmt = match self
            .conn
            .prepare("SELECT id, name, updated_at, COALESCE(remote_id, '') FROM playlists ORDER BY LOWER(name)")
        {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        };
        let raw: Vec<(String, String, i64, String)> = stmt
            .query_map([], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)))
            .ok()
            .map(|it| it.filter_map(Result::ok).collect())
            .unwrap_or_default();

        raw.into_iter()
            .map(|(id, name, updated_at, remote_id)| {
                let tracks = self.playlist_tracks(&id);
                let mut services = Vec::new();
                for t in &tracks {
                    if !services.contains(&t.service) {
                        services.push(t.service);
                    }
                }
                Playlist {
                    id,
                    name,
                    track_count: tracks.len(),
                    services,
                    updated_at,
                    remote_id,
                }
            })
            .collect()
    }

    pub fn get_playlist(&self, id: &str) -> Option<Playlist> {
        self.list_playlists().into_iter().find(|p| p.id == id)
    }

    pub fn upsert_remote_playlist(&self, remote_id: &str, name: &str) -> Result<Playlist, String> {
        let trimmed = name.trim();
        let now = Self::now_secs();
        let existing_id: Option<String> = self
            .conn
            .query_row(
                "SELECT id FROM playlists WHERE remote_id = ?1",
                [remote_id],
                |r| r.get(0),
            )
            .optional()
            .ok()
            .flatten();

        let id = if let Some(eid) = existing_id {
            self.conn
                .execute(
                    "UPDATE playlists SET name = ?1, updated_at = ?2 WHERE id = ?3",
                    params![trimmed, now, eid],
                )
                .map_err(|e| format!("update remote playlist: {e}"))?;
            eid
        } else {
            let rand_part: u32 = rand::random();
            let nid = format!("pl-{now}-{rand_part:08x}");
            self.conn
                .execute(
                    "INSERT INTO playlists (id, name, updated_at, remote_id) VALUES (?1, ?2, ?3, ?4)",
                    params![nid, trimmed, now, remote_id],
                )
                .map_err(|e| format!("insert remote playlist: {e}"))?;
            nid
        };

        Ok(Playlist {
            id,
            name: trimmed.to_string(),
            track_count: 0,
            services: Vec::new(),
            updated_at: now,
            remote_id: remote_id.to_string(),
        })
    }

    pub fn replace_playlist_tracks(&mut self, playlist_id: &str, tracks: &[Track]) -> Result<(), String> {
        // Keep playlist tracks out of the global All Music library unless they already live there.
        let tx = self.conn.transaction().map_err(|e| e.to_string())?;
        Self::upsert_tracks_in(&tx, tracks, false)?;
        tx
            .execute("DELETE FROM playlist_items WHERE playlist_id = ?1", [playlist_id])
            .map_err(|e| format!("clear playlist items: {e}"))?;
        for (i, t) in tracks.iter().enumerate() {
            tx
                .execute(
                    "INSERT INTO playlist_items (playlist_id, position, track_id) VALUES (?1, ?2, ?3)",
                    params![playlist_id, i as i64, t.id],
                )
                .map_err(|e| format!("insert playlist item: {e}"))?;
        }
        tx
            .execute(
                "UPDATE playlists SET updated_at = ?1 WHERE id = ?2",
                params![Self::now_secs(), playlist_id],
            )
            .map_err(|e| e.to_string())?;
        tx.commit().map_err(|e| e.to_string())
    }

    pub fn create_playlist(&self, name: &str) -> Result<Playlist, String> {
        let trimmed = name.trim();
        if trimmed.is_empty() {
            return Err("Playlist name cannot be empty".into());
        }
        let now = Self::now_secs();
        let rand_part: u32 = rand::random();
        let id = format!("pl-{now}-{rand_part:08x}");
        self.conn
            .execute(
                "INSERT INTO playlists (id, name, updated_at, remote_id) VALUES (?1, ?2, ?3, '')",
                params![id, trimmed, now],
            )
            .map_err(|e| format!("create playlist: {e}"))?;
        Ok(Playlist {
            id,
            name: trimmed.to_string(),
            track_count: 0,
            services: Vec::new(),
            updated_at: now,
            remote_id: String::new(),
        })
    }

    pub fn rename_playlist(&self, id: &str, name: &str) -> Result<(), String> {
        let trimmed = name.trim();
        if trimmed.is_empty() {
            return Err("Playlist name cannot be empty".into());
        }
        self.conn
            .execute(
                "UPDATE playlists SET name = ?1, updated_at = ?2 WHERE id = ?3",
                params![trimmed, Self::now_secs(), id],
            )
            .map_err(|e| format!("rename playlist: {e}"))?;
        Ok(())
    }

    pub fn delete_playlist(&self, id: &str) -> Result<(), String> {
        self.conn
            .execute("DELETE FROM playlists WHERE id = ?1", [id])
            .map_err(|e| format!("delete playlist: {e}"))?;
        Ok(())
    }

    pub fn add_track_to_playlist(&mut self, playlist_id: &str, track: &Track) -> Result<(), String> {
        self.upsert_playlist_only_tracks(std::slice::from_ref(track))?;
        let next_pos: i64 = self
            .conn
            .query_row(
                "SELECT COALESCE(MAX(position), -1) + 1 FROM playlist_items WHERE playlist_id = ?1",
                [playlist_id],
                |r| r.get(0),
            )
            .unwrap_or(0);
        self.conn
            .execute(
                "INSERT INTO playlist_items (playlist_id, position, track_id) VALUES (?1, ?2, ?3)",
                params![playlist_id, next_pos, track.id],
            )
            .map_err(|e| format!("add track to playlist: {e}"))?;
        self.conn
            .execute(
                "UPDATE playlists SET updated_at = ?1 WHERE id = ?2",
                params![Self::now_secs(), playlist_id],
            )
            .ok();
        Ok(())
    }

    pub fn remove_from_playlist(&mut self, playlist_id: &str, position: usize) -> Result<(), String> {
        let tx = self.conn.transaction().map_err(|e| e.to_string())?;
        tx
            .execute(
                "DELETE FROM playlist_items WHERE playlist_id = ?1 AND position = ?2",
                params![playlist_id, position as i64],
            )
            .map_err(|e| format!("remove playlist item: {e}"))?;
        // Compact positions cleanly.
        let ids: Vec<String> = {
            let mut stmt = tx
                .prepare("SELECT track_id FROM playlist_items WHERE playlist_id = ?1 ORDER BY position ASC")
                .map_err(|e| e.to_string())?;
            let rows = stmt
                .query_map([playlist_id], |r| r.get::<_, String>(0))
                .map_err(|e| e.to_string())?
                .collect::<Result<_, _>>()
                .map_err(|e| e.to_string())?;
            rows
        };
        tx
            .execute("DELETE FROM playlist_items WHERE playlist_id = ?1", [playlist_id])
            .map_err(|e| e.to_string())?;
        for (i, tid) in ids.iter().enumerate() {
            tx
                .execute(
                    "INSERT INTO playlist_items (playlist_id, position, track_id) VALUES (?1, ?2, ?3)",
                    params![playlist_id, i as i64, tid],
                )
                .map_err(|e| e.to_string())?;
        }
        tx.commit().map_err(|e| e.to_string())
    }

    pub fn playlist_tracks(&self, playlist_id: &str) -> Vec<Track> {
        let mut stmt = match self.conn.prepare(
            "SELECT t.id, t.service, t.service_track_id, t.title, t.artist, t.album, t.duration_ms,
                    t.track_number, t.year, t.art_url, t.stream_ref, t.bitrate_kbps, t.sample_rate_hz, t.format
             FROM playlist_items pi
             JOIN tracks t ON t.id = pi.track_id
             WHERE pi.playlist_id = ?1
             ORDER BY pi.position ASC",
        ) {
            Ok(s) => s,
            Err(_) => return Vec::new(),
        };
        stmt.query_map([playlist_id], |r| {
            let svc_str: String = r.get(1)?;
            Ok(Track {
                id: r.get(0)?,
                service: ServiceKind::from_str_loose(&svc_str).unwrap_or(ServiceKind::Local),
                service_track_id: r.get(2)?,
                title: r.get(3)?,
                artist: r.get(4)?,
                album: r.get(5)?,
                duration_ms: r.get::<_, i64>(6)?.max(0) as u64,
                track_number: r.get::<_, Option<i64>>(7)?.map(|v| v.max(0) as u32),
                year: r.get::<_, Option<i64>>(8)?.map(|v| v.max(0) as u32),
                art_url: r.get(9)?,
                stream_ref: r.get(10)?,
                bitrate_kbps: r.get::<_, Option<i64>>(11)?.map(|v| v.max(0) as u32),
                sample_rate_hz: r.get::<_, Option<i64>>(12)?.map(|v| v.max(0) as u32),
                format: r.get(13)?,
            })
        })
        .ok()
        .map(|it| it.filter_map(Result::ok).collect())
        .unwrap_or_default()
    }

    pub fn save_service_config(&self, cfg: &ServiceConfig) -> Result<(), String> {
        let extra = serde_json::to_string(&cfg.extra).unwrap_or_else(|_| "{}".to_string());
        self.conn
            .execute(
                "INSERT INTO service_configs (service, server_url, username, token, extra_json)
                 VALUES (?1, ?2, ?3, ?4, ?5)
                 ON CONFLICT(service) DO UPDATE SET
                   server_url = excluded.server_url,
                   username = excluded.username,
                   token = excluded.token,
                   extra_json = excluded.extra_json",
                params![
                    cfg.service.as_str(),
                    cfg.server_url,
                    cfg.username,
                    cfg.token,
                    extra
                ],
            )
            .map_err(|e| format!("save service config: {e}"))?;
        Ok(())
    }

    pub fn load_service_config(&self, service: ServiceKind) -> Option<ServiceConfig> {
        self.conn
            .query_row(
                "SELECT server_url, username, token, extra_json FROM service_configs WHERE service = ?1",
                [service.as_str()],
                |r| {
                    let extra_str: String = r.get(3)?;
                    Ok(ServiceConfig {
                        service,
                        server_url: r.get(0)?,
                        username: r.get(1)?,
                        token: r.get(2)?,
                        extra: serde_json::from_str(&extra_str).unwrap_or(serde_json::json!({})),
                    })
                },
            )
            .optional()
            .ok()
            .flatten()
    }

    pub fn delete_service_config(&self, service: ServiceKind) -> Result<(), String> {
        self.conn
            .execute(
                "DELETE FROM service_configs WHERE service = ?1",
                [service.as_str()],
            )
            .map_err(|e| format!("delete service config: {e}"))?;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    fn local(path: &str) -> Track {
        Track {
            id: path.into(), service: ServiceKind::Local, service_track_id: path.into(),
            title: path.into(), artist: String::new(), album: String::new(), duration_ms: 0,
            track_number: None, year: None, art_url: String::new(), stream_ref: path.into(),
            bitrate_kbps: None, sample_rate_hz: None, format: String::new(),
        }
    }

    #[test]
    fn folder_removal_is_literal_and_atomic() {
        let mut db = Database::open(Path::new(":memory:")).unwrap();
        let folder = "/Music/a_%";
        db.add_local_folder(folder).unwrap();
        let pl = db.create_playlist("test").unwrap();
        let paths = ["/Music/a_%/1", "/Music/aXY/2", "/music/a_%/3", "/Music/a_%x/4"];
        for path in paths { db.add_track_to_playlist(&pl.id, &local(path)).unwrap(); }
        db.conn.execute_batch("CREATE TRIGGER stop BEFORE DELETE ON tracks BEGIN SELECT RAISE(ABORT,'stop'); END").unwrap();
        assert!(db.remove_local_folder(folder).is_err());
        assert_eq!(db.list_local_folders(), [folder]);
        db.conn.execute_batch("DROP TRIGGER stop").unwrap();
        db.remove_local_folder(folder).unwrap();
        let remaining: Vec<_> = db.playlist_tracks(&pl.id).into_iter().map(|t| t.id).collect();
        assert_eq!(remaining, paths[1..]);
    }

    #[test]
    fn interrupted_playlist_rewrites_preserve_entries_and_metadata() {
        for replace in [true, false] {
            let mut db = Database::open(Path::new(":memory:")).unwrap();
            let pl = db.create_playlist("fixture").unwrap();
            let original = [local("a"), local("b"), local("a")];
            db.replace_playlist_tracks(&pl.id, &original).unwrap();
            db.conn.execute_batch("CREATE TRIGGER stop BEFORE INSERT ON playlist_items WHEN NEW.position = 1 BEGIN SELECT RAISE(ABORT,'stop'); END").unwrap();
            let result = if replace {
                let mut changed = local("a");
                changed.title = "changed".into();
                db.replace_playlist_tracks(&pl.id, &[changed, local("new")])
            } else { db.remove_from_playlist(&pl.id, 0) };
            assert!(result.is_err());
            let titles: Vec<_> = db.playlist_tracks(&pl.id).into_iter().map(|t| t.title).collect();
            assert_eq!(titles, ["a", "b", "a"]);
        }
    }

    #[test]
    fn credential_regression_legacy_provider_rows() {
        let dir = tempdir().unwrap();
        let path = dir.path().join("migration.sqlite");
        let db = Database::open(&path).unwrap();
        for service in ["plex", "jellyfin", "navidrome", "local"] {
            db.conn.execute("INSERT INTO tracks(id, service, service_track_id, title, artist, album, duration_ms, art_url, stream_ref, format, updated_at, in_library) VALUES (?1,?1,'7','fixture','','',0,'fixture-art','fixture-stream','',0,0)", [service]).unwrap();
        }
        let pl = db.create_playlist("fixture").unwrap();
        db.conn.execute("INSERT INTO playlist_items VALUES (?1,0,'plex')", [&pl.id]).unwrap();
        drop(db);
        let db = Database::open(&path).unwrap();
        assert_eq!(db.playlist_tracks(&pl.id)[0].service_track_id, "7");
        let clean: i64 = db.conn.query_row("SELECT count(*) FROM tracks WHERE service!='local' AND stream_ref='' AND art_url='' AND in_library=0", [], |r| r.get(0)).unwrap();
        assert_eq!(clean, 3);
        let preserved: String = db.conn.query_row("SELECT stream_ref FROM tracks WHERE service='local'", [], |r| r.get(0)).unwrap();
        assert_eq!(preserved, "fixture-stream");
    }

    #[test]
    fn failed_service_prune_rolls_back_snapshot() {
        let mut db = Database::open(Path::new(":memory:")).unwrap();
        db.upsert_tracks(&[local("previous")]).unwrap();
        db.conn.execute_batch("CREATE TRIGGER stop BEFORE DELETE ON tracks BEGIN SELECT RAISE(ABORT,'stop'); END").unwrap();
        assert!(db.replace_service_tracks(ServiceKind::Local, &[local("next")]).is_err());
        let stored = db.query_tracks(Some(ServiceKind::Local), "");
        assert_eq!(stored.len(), 1);
        assert_eq!(stored[0].id, "previous");
    }

    #[test]
    fn mixed_playlist_persists_across_services() {
        let dir = tempdir().unwrap();
        let mut db = Database::open(&dir.path().join("test.db")).unwrap();

        let pl = db.create_playlist("Night Drive").unwrap();
        let t1 = Track {
            id: Track::make_id(ServiceKind::Jellyfin, "jf1"),
            service: ServiceKind::Jellyfin,
            service_track_id: "jf1".into(),
            title: "Resonance".into(),
            artist: "HOME".into(),
            album: "Odyssey".into(),
            duration_ms: 212_000,
            track_number: Some(8),
            year: Some(2014),
            art_url: String::new(),
            stream_ref: "http://example.invalid/stream/jf1".into(),
            bitrate_kbps: Some(320),
            sample_rate_hz: Some(44100),
            format: "FLAC".into(),
        };
        let t2 = Track {
            id: Track::make_id(ServiceKind::Plex, "px2"),
            service: ServiceKind::Plex,
            service_track_id: "px2".into(),
            title: "Nightcall".into(),
            artist: "Kavinsky".into(),
            album: "OutRun".into(),
            duration_ms: 258_000,
            track_number: Some(4),
            year: Some(2010),
            art_url: String::new(),
            stream_ref: "http://example.invalid/stream/px2".into(),
            bitrate_kbps: Some(320),
            sample_rate_hz: Some(44100),
            format: "MP3".into(),
        };
        db.add_track_to_playlist(&pl.id, &t1).unwrap();
        db.add_track_to_playlist(&pl.id, &t2).unwrap();

        let lists = db.list_playlists();
        assert_eq!(lists.len(), 1);
        assert_eq!(lists[0].track_count, 2);
        assert_eq!(lists[0].services, vec![ServiceKind::Jellyfin, ServiceKind::Plex]);

        let tracks = db.playlist_tracks(&pl.id);
        assert_eq!(tracks.len(), 2);
        assert_eq!(tracks[0].title, "Resonance");
        assert_eq!(tracks[1].title, "Nightcall");
    }
}
