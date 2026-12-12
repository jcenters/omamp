use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::Duration;

/// Default per-user runtime socket for bar plugin and CLI control.
pub fn socket_path() -> PathBuf {
    let dir = dirs::runtime_dir().unwrap_or_else(std::env::temp_dir);
    dir.join("omamp.sock")
}

pub struct IpcServer {
    path: PathBuf,
    stop: Arc<AtomicBool>,
}

impl IpcServer {
    pub fn start<F>(path: PathBuf, handler: F) -> Result<Self, String>
    where
        F: Fn(&str) -> String + Send + Sync + 'static,
    {
        if path.exists() {
            let _ = fs::remove_file(&path);
        }
        let listener =
            UnixListener::bind(&path).map_err(|e| format!("bind ipc socket {}: {e}", path.display()))?;
        listener
            .set_nonblocking(true)
            .map_err(|e| format!("nonblocking ipc: {e}"))?;

        let stop = Arc::new(AtomicBool::new(false));
        let stop_bg = stop.clone();
        let handler = Arc::new(handler);

        thread::spawn(move || {
            while !stop_bg.load(Ordering::Relaxed) {
                match listener.accept() {
                    Ok((stream, _)) => {
                        let h = handler.clone();
                        thread::spawn(move || handle_client(stream, h));
                    }
                    Err(ref e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                        thread::sleep(Duration::from_millis(40));
                    }
                    Err(_) => break,
                }
            }
        });

        Ok(Self { path, stop })
    }
}

impl Drop for IpcServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        let _ = fs::remove_file(&self.path);
    }
}

fn handle_client<F>(mut stream: UnixStream, handler: Arc<F>)
where
    F: Fn(&str) -> String + Send + Sync,
{
    let _ = stream.set_read_timeout(Some(Duration::from_secs(3)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(3)));
    let mut reader = BufReader::new(match stream.try_clone() {
        Ok(s) => s,
        Err(_) => return,
    });
    let mut line = String::new();
    if reader.read_line(&mut line).is_ok() && !line.trim().is_empty() {
        let reply = handler(line.trim());
        let _ = stream.write_all(reply.as_bytes());
        let _ = stream.write_all(b"\n");
        let _ = stream.flush();
    }
}

/// Sends a single JSON command to a running `omamp` instance over Unix IPC.
pub fn send_command(command_json: &str) -> Result<String, String> {
    let path = socket_path();
    let mut stream = UnixStream::connect(&path)
        .map_err(|e| format!("Omamp is not running ({}): {e}", path.display()))?;
    let _ = stream.set_read_timeout(Some(Duration::from_secs(3)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(3)));
    stream
        .write_all(command_json.as_bytes())
        .map_err(|e| format!("ipc write: {e}"))?;
    stream
        .write_all(b"\n")
        .map_err(|e| format!("ipc write: {e}"))?;
    stream.flush().map_err(|e| format!("ipc flush: {e}"))?;

    let mut reader = BufReader::new(stream);
    let mut reply = String::new();
    reader
        .read_line(&mut reply)
        .map_err(|e| format!("ipc read: {e}"))?;
    Ok(reply.trim().to_string())
}
