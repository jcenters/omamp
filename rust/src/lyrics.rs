use std::fs;
use std::path::Path;
use std::time::Duration;

use serde::Deserialize;

use crate::model::{LyricsLine, LyricsResult};

/// Parses synced `.lrc` text (`[mm:ss.xx] Line`) or plain text lines.
pub fn parse_lrc(raw: &str, source: &str) -> LyricsResult {
    let mut synced_lines = Vec::new();
    let mut plain_lines = Vec::new();

    for line in raw.lines() {
        let trimmed = line.trim();
        if trimmed.is_empty() {
            continue;
        }
        let mut rest = trimmed;
        let mut timestamps = Vec::new();
        while rest.starts_with('[') {
            if let Some(close) = rest.find(']') {
                let tag = &rest[1..close];
                if let Some(ms) = parse_timestamp(tag) {
                    timestamps.push(ms);
                    rest = rest[close + 1..].trim_start();
                    continue;
                }
            }
            break;
        }
        if !timestamps.is_empty() {
            for ts in timestamps {
                synced_lines.push(LyricsLine {
                    time_ms: Some(ts),
                    text: rest.to_string(),
                });
            }
        } else if !trimmed.starts_with('[') {
            plain_lines.push(LyricsLine {
                time_ms: None,
                text: trimmed.to_string(),
            });
        }
    }

    if !synced_lines.is_empty() {
        synced_lines.sort_by_key(|l| l.time_ms.unwrap_or(0));
        LyricsResult {
            synced: true,
            source: source.to_string(),
            lines: synced_lines,
        }
    } else {
        LyricsResult {
            synced: false,
            source: source.to_string(),
            lines: plain_lines,
        }
    }
}

fn parse_timestamp(tag: &str) -> Option<u64> {
    let (min, sec) = tag.split_once(':')?;
    let (sec, frac) = match sec.split_once('.') {
        Some((_, "")) => return None,
        Some(parts) => parts,
        None => (sec, ""),
    };
    if min.is_empty() || sec.is_empty() || !min.bytes().chain(sec.bytes()).chain(frac.bytes()).all(|b| b.is_ascii_digit()) { return None; }
    let secs: u64 = sec.parse().ok()?;
    if secs >= 60 { return None; }
    let ms = frac.bytes().take(3).zip([100, 10, 1]).map(|(b, scale)| u64::from(b - b'0') * scale).sum();
    min.parse::<u64>().ok()?.checked_mul(60)?.checked_add(secs)?.checked_mul(1000)?.checked_add(ms)
}

/// Checks for a sidecar `.lrc` file beside a local audio file.
pub fn load_local_lrc(audio_path: &Path) -> Option<LyricsResult> {
    let lrc_path = audio_path.with_extension("lrc");
    let raw = fs::read_to_string(&lrc_path).ok()?;
    let parsed = parse_lrc(&raw, "local-lrc");
    if parsed.lines.is_empty() {
        None
    } else {
        Some(parsed)
    }
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct LrclibResponse {
    synced_lyrics: Option<String>,
    plain_lyrics: Option<String>,
}

/// Fetches synced or plain lyrics from LRCLIB (https://lrclib.net).
pub fn fetch_lrclib(
    title: &str,
    artist: &str,
    album: &str,
    duration_ms: u64,
) -> Result<Option<LyricsResult>, String> {
    if title.trim().is_empty() {
        return Ok(None);
    }
    let agent = ureq::AgentBuilder::new()
        .timeout(Duration::from_secs(8))
        .user_agent("Omamp/0.1.0 (https://github.com/omacom/omamp)")
        .build();

    let mut url = format!(
        "https://lrclib.net/api/get?track_name={}&artist_name={}",
        urlencoding::encode(title),
        urlencoding::encode(artist)
    );
    if !album.trim().is_empty() {
        url.push_str("&album_name=");
        url.push_str(&urlencoding::encode(album));
    }
    if duration_ms > 0 {
        url.push_str(&format!("&duration={}", duration_ms / 1000));
    }

    let resp = match agent.get(&url).call() {
        Ok(r) => r,
        Err(ureq::Error::Status(404, _)) => return search_lrclib(&agent, title, artist),
        Err(e) => return Err(format!("LRCLIB request failed: {e}")),
    };

    let body: LrclibResponse = resp
        .into_json()
        .map_err(|e| format!("LRCLIB decode failed: {e}"))?;
    Ok(convert_lrclib(body))
}

fn search_lrclib(
    agent: &ureq::Agent,
    title: &str,
    artist: &str,
) -> Result<Option<LyricsResult>, String> {
    let q = if artist.trim().is_empty() {
        title.to_string()
    } else {
        format!("{artist} {title}")
    };
    let url = format!("https://lrclib.net/api/search?q={}", urlencoding::encode(&q));
    let resp = agent
        .get(&url)
        .call()
        .map_err(|e| format!("LRCLIB search failed: {e}"))?;
    let items: Vec<LrclibResponse> = resp
        .into_json()
        .map_err(|e| format!("LRCLIB search decode failed: {e}"))?;
    for item in items {
        if item.synced_lyrics.as_deref().is_some_and(|s| !s.trim().is_empty()) {
            return Ok(convert_lrclib(item));
        }
    }
    Ok(None)
}

fn convert_lrclib(body: LrclibResponse) -> Option<LyricsResult> {
    if let Some(synced) = body.synced_lyrics.filter(|s| !s.trim().is_empty()) {
        return Some(parse_lrc(&synced, "lrclib"));
    }
    if let Some(plain) = body.plain_lyrics.filter(|s| !s.trim().is_empty()) {
        return Some(parse_lrc(&plain, "lrclib"));
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_invalid_timestamp_fields() {
        for tag in ["00:60", "01:02.123x", "00:30.音", "18446744073709551615:00", "00:01."] {
            assert_eq!(parse_timestamp(tag), None, "{tag}");
        }
    }

    #[test]
    fn credential_regression_lrc() {
        for bad in ["00:10.12é", "00:10.123x", "18446744073709551615:59", "00:60.3"] {
            assert_eq!(parse_timestamp(bad), None);
        }
    }

    #[test]
    fn parses_synced_lrc_timestamps() {
        let raw = "[ar:Artist]\n[00:12.50] First line\n[01:02.345] Second line\n";
        let res = parse_lrc(raw, "test");
        assert!(res.synced);
        assert_eq!(res.lines.len(), 2);
        assert_eq!(res.lines[0].time_ms, Some(12_500));
        assert_eq!(res.lines[0].text, "First line");
        assert_eq!(res.lines[1].time_ms, Some(62_345));
    }
}
