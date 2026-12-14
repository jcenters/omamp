use std::fs;
use std::io::{self, BufRead, BufReader, Write};
use std::os::unix::fs::{FileTypeExt, MetadataExt};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

const MAX_CLIENTS: usize = 8;
const MAX_REQUEST: usize = 64 * 1024;
const MAX_REPLY: usize = 8 * 1024 * 1024;
const TIMEOUT: Duration = Duration::from_secs(3);

pub fn socket_path() -> PathBuf {
    dirs::runtime_dir().unwrap_or_else(|| PathBuf::from(format!("/run/user/{}", rustix::process::geteuid().as_raw()))).join("omamp.sock")
}

fn private_parent(path: &Path) -> Result<(), String> {
    let dir = path.parent().filter(|p| p.is_absolute()).ok_or("IPC requires an absolute runtime directory")?;
    let md = fs::symlink_metadata(dir).map_err(|e| format!("IPC runtime directory: {e}"))?;
    if !md.is_dir() || md.uid() != rustix::process::geteuid().as_raw() || md.mode() & 0o077 != 0 {
        return Err("IPC runtime directory must be private and owned by the current user".into());
    }
    Ok(())
}

fn same_user(stream: &UnixStream) -> bool {
    rustix::net::sockopt::socket_peercred(stream).is_ok_and(|cred| cred.uid == rustix::process::geteuid())
}

#[cfg(test)]
fn is_server_alive(path: &Path) -> bool {
    private_parent(path).is_ok() && UnixStream::connect(path).is_ok_and(|s| same_user(&s))
}

pub struct IpcServer {
    path: PathBuf,
    stop: Arc<AtomicBool>,
}

impl IpcServer {
    pub fn start<F>(path: PathBuf, handler: F) -> Result<Self, String>
    where F: Fn(&str) -> String + Send + Sync + 'static,
    {
        private_parent(&path)?;
        match fs::symlink_metadata(&path) {
            Ok(md) if md.file_type().is_socket() && md.uid() == rustix::process::geteuid().as_raw() => {
                match UnixStream::connect(&path) {
                    Err(e) if e.kind() == io::ErrorKind::ConnectionRefused => fs::remove_file(&path).map_err(|e| e.to_string())?,
                    _ => return Err("IPC socket is already in use".into()),
                }
            }
            Err(e) if e.kind() == io::ErrorKind::NotFound => (),
            _ => return Err("IPC socket path is unavailable".into()),
        }
        let listener = UnixListener::bind(&path).map_err(|e| format!("bind ipc socket: {e}"))?;
        let stop = Arc::new(AtomicBool::new(false));
        let server = Self { path, stop: stop.clone() };
        listener.set_nonblocking(true).map_err(|e| e.to_string())?;
        let handler = Arc::new(handler);
        let active = Arc::new(AtomicUsize::new(0));
        thread::Builder::new().spawn(move || {
            while !stop.load(Ordering::Relaxed) {
                match listener.accept() {
                    Ok((stream, _)) if same_user(&stream) && active.load(Ordering::Relaxed) < MAX_CLIENTS => {
                        active.fetch_add(1, Ordering::Relaxed);
                        let permit = ClientPermit(active.clone());
                        let h = handler.clone();
                        let _ = thread::Builder::new().spawn(move || {
                            let _permit = permit;
                            handle_client(stream, h);
                        });
                    }
                    Ok(_) => (),
                    Err(ref e) if e.kind() == io::ErrorKind::WouldBlock => thread::sleep(Duration::from_millis(25)),
                    Err(_) => break,
                }
            }
        }).map_err(|e| e.to_string())?;
        Ok(server)
    }
}

struct ClientPermit(Arc<AtomicUsize>);
impl Drop for ClientPermit {
    fn drop(&mut self) { self.0.fetch_sub(1, Ordering::Relaxed); }
}

impl Drop for IpcServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        let _ = fs::remove_file(&self.path);
    }
}

// One newline-terminated frame, bounded both in bytes and total time.
fn read_frame(stream: &UnixStream, limit: usize) -> io::Result<String> {
    let deadline = Instant::now() + TIMEOUT;
    let mut reader = BufReader::new(stream);
    let mut frame = Vec::new();
    loop {
        let remaining = deadline.checked_duration_since(Instant::now()).filter(|t| !t.is_zero()).ok_or(io::ErrorKind::TimedOut)?;
        stream.set_read_timeout(Some(remaining))?;
        let buf = reader.fill_buf()?;
        if buf.is_empty() { return Err(io::ErrorKind::UnexpectedEof.into()); }
        let end = buf.iter().position(|&b| b == b'\n');
        let n = end.unwrap_or(buf.len());
        if n > limit - frame.len() { return Err(io::ErrorKind::InvalidData.into()); }
        frame.extend_from_slice(&buf[..n]);
        if end.is_some() { return String::from_utf8(frame).map_err(|_| io::ErrorKind::InvalidData.into()); }
        reader.consume(n);
    }
}

fn handle_client<F>(mut stream: UnixStream, handler: Arc<F>) where F: Fn(&str) -> String + Send + Sync {
    if stream.set_write_timeout(Some(TIMEOUT)).is_err() { return; }
    if let Ok(req) = read_frame(&stream, MAX_REQUEST) {
        if req.trim().is_empty() { return; }
        let reply = handler(req.trim());
        let reply = if reply.len() > MAX_REPLY || reply.contains('\n') { r#"{"ok":false,"error":"IPC reply exceeds frame limits"}"# } else { &reply };
        let _ = writeln!(stream, "{reply}");
    }
}

pub fn send_command(command_json: &str) -> Result<String, String> {
    let command_json = command_json.trim();
    if command_json.len() > MAX_REQUEST || command_json.contains('\n') || command_json.is_empty() { return Err("Invalid IPC request frame".into()); }
    let path = socket_path();
    private_parent(&path)?;
    let mut stream = UnixStream::connect(&path).map_err(|e| format!("Omamp is not running ({}): {e}", path.display()))?;
    if !same_user(&stream) { return Err("IPC peer UID mismatch".into()); }
    stream.set_write_timeout(Some(TIMEOUT)).map_err(|e| e.to_string())?;
    writeln!(stream, "{command_json}").map_err(|e| format!("ipc write: {e}"))?;
    read_frame(&stream, MAX_REPLY).map_err(|e| format!("ipc read: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;
    use tempfile::tempdir;

    #[test]
    fn frame_limit_counts_payload_not_delimiter() {
        for (limit, accepted) in [(4, true), (3, false)] {
            let (mut writer, reader) = UnixStream::pair().unwrap();
            writer.write_all(b"ping\n").unwrap();
            assert!(same_user(&reader));
            assert_eq!(read_frame(&reader, limit).ok().as_deref(), accepted.then_some("ping"));
        }
    }

    #[test]
    fn busy_workers_do_not_prevent_recovery() {
        use std::os::unix::fs::PermissionsExt;
        use std::sync::mpsc;
        let dir = tempdir().unwrap();
        fs::set_permissions(dir.path(), fs::Permissions::from_mode(0o700)).unwrap();
        let sock = dir.path().join("omamp.sock");
        let (started, events) = mpsc::channel();
        let _server = IpcServer::start(sock.clone(), move |_| {
            let (release, wait) = mpsc::channel::<()>();
            started.send(release).unwrap();
            let _ = wait.recv_timeout(TIMEOUT);
            "done".into()
        }).unwrap();
        let mut clients = Vec::new();
        for _ in 0..MAX_CLIENTS {
            let mut stream = UnixStream::connect(&sock).unwrap();
            stream.write_all(b"ping\n").unwrap();
            clients.push((stream, events.recv_timeout(TIMEOUT).unwrap()));
        }
        let excess = UnixStream::connect(&sock).unwrap();
        assert!(read_frame(&excess, MAX_REPLY).is_err());
        for (stream, release) in clients {
            release.send(()).unwrap();
            assert_eq!(read_frame(&stream, MAX_REPLY).unwrap(), "done");
        }
    }

    #[test]
    fn refuses_public_socket_directory() {
        use std::os::unix::fs::PermissionsExt;
        let dir = tempdir().unwrap();
        fs::set_permissions(dir.path(), fs::Permissions::from_mode(0o755)).unwrap();
        assert!(IpcServer::start(dir.path().join("omamp.sock"), |_| String::new()).is_err());
    }

    #[test]
    fn refuses_to_hijack_live_socket() {
        let dir = tempdir().unwrap();
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(dir.path(), fs::Permissions::from_mode(0o700)).unwrap();
        let sock = dir.path().join("omamp.sock");

        let server1 = IpcServer::start(sock.clone(), |req| format!("first:{req}")).unwrap();
        assert!(is_server_alive(&sock));

        let second = IpcServer::start(sock.clone(), |req| format!("second:{req}"));
        assert!(second.is_err());

        // First server must still own the socket and respond cleanly.
        let mut stream = UnixStream::connect(&sock).unwrap();
        stream.write_all(b"ping\n").unwrap();
        stream.flush().unwrap();
        let mut reply = String::new();
        BufReader::new(stream).read_line(&mut reply).unwrap();
        assert_eq!(reply.trim(), "first:ping");

        drop(server1);
        assert!(!is_server_alive(&sock));

        // After clean drop, a new server can bind the same socket path.
        let server2 = IpcServer::start(sock.clone(), |req| format!("recovered:{req}")).unwrap();
        assert!(is_server_alive(&sock));
        drop(server2);
    }
}
