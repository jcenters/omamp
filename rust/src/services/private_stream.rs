use std::{io::Read, time::Duration};
use url::Url;
use crate::model::{ServiceConfig, ServiceKind};

#[cfg(test)]
mod tests {
    use super::*;
    use std::{io::{BufRead, BufReader, Write}, net::TcpListener};

    #[test]
    fn authenticated_provider_requests_return_only_stream_bytes() {
        for service in [ServiceKind::Plex, ServiceKind::Jellyfin, ServiceKind::Navidrome] {
            let listener = TcpListener::bind("127.0.0.1:0").unwrap();
            let cfg = ServiceConfig { service, server_url: format!("http://{}/music", listener.local_addr().unwrap()), username: "fixture".into(), token: "synthetic-token".into(), extra: serde_json::json!({"salt":"fixture-salt"}) };
            let server = std::thread::spawn(move || {
                for step in 0..if service == ServiceKind::Plex { 2 } else { 1 } {
                    let (mut socket, _) = listener.accept().unwrap();
                    let request = BufReader::new(&socket).lines().map(Result::unwrap).take_while(|line| !line.is_empty()).collect::<Vec<_>>();
                    let metadata = service == ServiceKind::Plex && step == 0;
                    match service {
                        ServiceKind::Plex | ServiceKind::Jellyfin => {
                            let header = if service == ServiceKind::Plex { "X-Plex-Token" } else { "X-Emby-Token" };
                            assert!(request.iter().any(|s| s.eq_ignore_ascii_case(&format!("{header}: synthetic-token"))));
                            assert!(!request[0].contains("synthetic-token"));
                            let path = if metadata { "/music/library/metadata/7" } else if service == ServiceKind::Plex { "/music/library/parts/42" } else { "/music/Audio/7/stream?static=true" };
                            assert!(request[0].contains(path));
                        }
                        _ => { assert!(request[0].contains("/music/rest/stream?u=fixture&t=synthetic-token&s=fixture-salt")); assert!(request[0].contains("&id=7")); }
                    }
                    let body = if metadata { r#"{"MediaContainer":{"Metadata":[{"Media":[{"Part":[{"key":"/library/parts/42"}]}]}]}}"# } else { "audio-fixture" };
                    write!(socket, "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",body.len()).unwrap();
                }
            });
            let mut bytes = String::new();
            open_private_stream(&cfg, "7").unwrap().read_to_string(&mut bytes).unwrap();
            assert_eq!(bytes, "audio-fixture");
            server.join().unwrap();
        }
    }

    #[test]
    fn provider_base_rejects_dot_hosts_and_malformed_scheme_prefixes() {
        for bad in [
            "https://.",
            "https://..",
            "http://..",
            "http:/music.test:8096",
            "https:/music.test:32400",
            "HTTP:/192.168.1.10:32400",
        ] {
            assert!(
                provider_base(bad, ServiceKind::Plex).is_err(),
                "expected error for {bad}"
            );
        }
        assert_eq!(
            provider_base("music.test:32400/plex/web/index.html?x=1#y", ServiceKind::Plex).unwrap(),
            "https://music.test:32400/plex"
        );
        assert_eq!(
            provider_base("http://music.test:32400/", ServiceKind::Plex).unwrap(),
            "http://music.test:32400"
        );
    }
}

#[derive(Clone)]
pub enum PlaybackSource {
    Public(String),
    Provider(ServiceConfig, String),
}

pub(super) fn provider_base(raw: &str, service: ServiceKind) -> Result<String, String> {
    let raw = raw.trim();
    if raw.is_empty() || raw.starts_with('/') || raw.contains('\\') || raw.chars().any(char::is_control) {
        return Err("A server hostname or HTTP(S) URL is required".into());
    }
    let explicit = raw.contains("://");
    if !explicit && raw.split('/').next().unwrap_or("").ends_with(':') {
        return Err("Invalid server URL".into());
    }
    let mut u = Url::parse(&if explicit { raw.to_owned() } else { format!("https://{raw}") })
        .map_err(|_| "Invalid server URL")?;
    let valid_host = u.host_str().is_some_and(|h| !h.trim_matches('.').is_empty());
    if !matches!(u.scheme(), "https" | "http") || !valid_host || !u.username().is_empty() || u.password().is_some() {
        return Err("Use an HTTP(S) server URL without embedded credentials".into());
    }
    u.set_query(None);
    u.set_fragment(None);
    let mut parts: Vec<_> = u.path_segments().into_iter().flatten().filter(|p| !p.is_empty()).collect();
    if service == ServiceKind::Navidrome {
        if parts.last() == Some(&"rest") { parts.pop(); }
    } else if let Some(i) = parts.iter().position(|p| p.eq_ignore_ascii_case("web")) { parts.truncate(i); }
    let path = parts.join("/");
    u.set_path(&path);
    Ok(u.as_str().trim_end_matches('/').into())
}

pub fn open_private_stream(cfg: &ServiceConfig, id: &str) -> Result<Box<dyn Read + Send>, String> {
    let base = provider_base(&cfg.server_url, cfg.service)?;
    if id.is_empty() || id == "." || id == ".." { return Err("Invalid provider track ID".into()); }
    let id = urlencoding::encode(id);
    let agent = ureq::AgentBuilder::new().redirects(0).timeout_connect(Duration::from_secs(12))
        .timeout_read(Duration::from_secs(30)).timeout_write(Duration::from_secs(15)).build();
    let req = match cfg.service {
        ServiceKind::Jellyfin => agent.get(&format!("{base}/Audio/{id}/stream?static=true")).set("X-Emby-Token", &cfg.token),
        ServiceKind::Navidrome => {
            let auth = super::navidrome::make_auth_query(&cfg.username, &cfg.token, cfg.extra["salt"].as_str().unwrap_or(""));
            agent.get(&format!("{base}/rest/stream?{auth}&id={id}"))
        }
        ServiceKind::Plex => {
            let meta = agent.get(&format!("{base}/library/metadata/{id}"))
                .set("X-Plex-Token", &cfg.token).set("Accept", "application/json").call().map_err(|_| "Plex track lookup failed")?;
            let body: serde_json::Value = meta.into_json().map_err(|_| "Invalid Plex track metadata")?;
            let key = body.pointer("/MediaContainer/Metadata/0/Media/0/Part/0/key").and_then(|v| v.as_str())
                .filter(|k| k.starts_with("/library/parts/")).ok_or("Missing Plex media part")?;
            agent.get(&format!("{base}{key}")).set("X-Plex-Token", &cfg.token)
        }
        _ => return Err("Not a private stream provider".into()),
    };
    // Subsonic authentication uses query parameters; never stringify request errors.
    let response = req.call().map_err(|_| "Provider stream request failed")?;
    if !(200..300).contains(&response.status()) { return Err("Unexpected provider stream response".into()); }
    Ok(response.into_reader())
}
