use crate::options::RemoteCommand;
use std::fs;
use std::io::{ErrorKind, Read, Write};
use std::os::fd::AsRawFd;
use std::os::unix::fs::PermissionsExt;
use std::os::unix::net::{UnixListener, UnixStream};
use std::path::Path;
use std::time::Duration;

pub fn send_remote_command(path: &str, cmd: RemoteCommand) -> Result<(), String> {
    let wire = cmd.wire_name();
    if wire.is_empty() {
        return Err("Invalid remote command".to_string());
    }
    let mut stream = UnixStream::connect(path)
        .map_err(|e| format!("Could not connect to sladar-overlay at {path} ({e})"))?;
    let _ = stream.set_read_timeout(Some(Duration::from_millis(500)));
    let _ = stream.set_write_timeout(Some(Duration::from_millis(500)));
    stream
        .write_all(format!("{wire}\n").as_bytes())
        .map_err(|_| "Failed to send command to sladar-overlay".to_string())?;
    let mut reply = [0u8; 64];
    let n = stream
        .read(&mut reply)
        .map_err(|_| "No response from sladar-overlay".to_string())?;
    if n == 0 {
        return Err("No response from sladar-overlay".to_string());
    }
    let text = String::from_utf8_lossy(&reply[..n]);
    if !text.starts_with("ok") {
        return Err(format!("sladar-overlay rejected command: {}", text.trim()));
    }
    Ok(())
}

pub struct ControlServer {
    listener: Option<UnixListener>,
    path: String,
}

impl ControlServer {
    pub fn start(path: &str) -> Result<Self, String> {
        if path.is_empty() || path.len() >= 104 {
            return Err(format!("Control socket path is too long: {path}"));
        }
        // Probe if an existing overlay instance owns this socket.
        match UnixStream::connect(path) {
            Ok(_) => {
                return Err(format!(
                    "Control socket {path} is already in use by another sladar-overlay instance (pass --socket to isolate)"
                ));
            }
            Err(e) if e.kind() == ErrorKind::ConnectionRefused => {
                let _ = fs::remove_file(path);
            }
            Err(e) if e.kind() == ErrorKind::NotFound => {}
            Err(e) => {
                return Err(format!("Cannot reuse control socket {path} ({e})"));
            }
        }

        let prev_umask = unsafe { libc::umask(0o077) };
        let bound = UnixListener::bind(path);
        unsafe { libc::umask(prev_umask) };
        let listener = bound.map_err(|e| format!("Could not bind control socket {path} ({e})"))?;
        let _ = fs::set_permissions(Path::new(path), fs::Permissions::from_mode(0o600));
        listener
            .set_nonblocking(true)
            .map_err(|e| format!("Could not set nonblocking on {path} ({e})"))?;

        Ok(Self {
            listener: Some(listener),
            path: path.to_string(),
        })
    }

    pub fn raw_fd(&self) -> Option<i32> {
        self.listener.as_ref().map(|l| l.as_raw_fd())
    }

    pub fn accept_one(&self) -> Option<RemoteCommand> {
        let listener = self.listener.as_ref()?;
        let (mut stream, _) = listener.accept().ok()?;
        let _ = stream.set_read_timeout(Some(Duration::from_millis(100)));
        let _ = stream.set_write_timeout(Some(Duration::from_millis(100)));
        let mut buf = [0u8; 64];
        if let Ok(n) = stream.read(&mut buf) {
            if n > 0 {
                let cmd = RemoteCommand::from_wire_name(&String::from_utf8_lossy(&buf[..n]));
                let reply = if cmd != RemoteCommand::None {
                    b"ok\n".as_slice()
                } else {
                    b"err\n".as_slice()
                };
                let _ = stream.write_all(reply);
                return Some(cmd);
            }
        }
        Some(RemoteCommand::None)
    }

    pub fn stop(&mut self) {
        self.listener.take();
        if !self.path.is_empty() {
            let _ = fs::remove_file(&self.path);
            self.path.clear();
        }
    }
}

impl Drop for ControlServer {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::MetadataExt;
    use std::thread;

    #[test]
    fn ipc_roundtrip_and_duplicate_guard() {
        let sock = format!("/tmp/sladar-rs-ipc-{}.sock", std::process::id());
        let mut srv = ControlServer::start(&sock).unwrap();
        let meta = fs::metadata(&sock).unwrap();
        assert_eq!(meta.mode() & 0o777, 0o600);
        assert!(ControlServer::start(&sock).is_err());

        let sock_c = sock.clone();
        let handle = thread::spawn(move || send_remote_command(&sock_c, RemoteCommand::ToggleMenu));
        let mut got = RemoteCommand::None;
        for _ in 0..50 {
            if let Some(cmd) = srv.accept_one() {
                if cmd != RemoteCommand::None {
                    got = cmd;
                    break;
                }
            } else {
                thread::sleep(Duration::from_millis(5));
            }
        }
        assert!(handle.join().unwrap().is_ok());
        assert_eq!(got, RemoteCommand::ToggleMenu);
        srv.stop();
        assert!(!Path::new(&sock).exists());
    }
}
