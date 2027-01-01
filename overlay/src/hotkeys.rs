use crate::options::{HotkeySpec, CONTROL_MASK, LOCK_MASK, MOD1_MASK, MOD2_MASK, MOD4_MASK, SHIFT_MASK};
use crate::sys::{
    Display, GSourceFunc, KeyCode, RuntimeLibs, Window, XErrorEvent, XEventBuffer, X11_GRAB_MODE_ASYNC, X11_KEY_PRESS,
};
use std::env;
use std::ffi::{c_int, c_uint, c_void, CString};
use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::Arc;
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

const LOCK_PERMUTATIONS: [u32; 4] = [0, LOCK_MASK, MOD2_MASK, LOCK_MASK | MOD2_MASK];

fn shell_single_quote(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('\'');
    for ch in text.chars() {
        if ch == '\'' {
            out.push_str("'\\''");
        } else if !matches!(ch, '\0' | '\n' | '\r') {
            out.push(ch);
        }
    }
    out.push('\'');
    out
}

fn format_hyprland_mods(modifiers: u32) -> String {
    let mut parts = Vec::new();
    if (modifiers & CONTROL_MASK) != 0 {
        parts.push("CTRL");
    }
    if (modifiers & MOD1_MASK) != 0 {
        parts.push("ALT");
    }
    if (modifiers & SHIFT_MASK) != 0 {
        parts.push("SHIFT");
    }
    if (modifiers & MOD4_MASK) != 0 {
        parts.push("SUPER");
    }
    parts.join(" ")
}

pub fn format_hyprland_bind_command(spec: &HotkeySpec, exe_path: &str, control_socket_path: &str) -> String {
    let mods = format_hyprland_mods(spec.modifiers);
    format!(
        "keyword bind {mods}, {}, exec, {} --socket {} --toggle",
        spec.key,
        shell_single_quote(exe_path),
        shell_single_quote(control_socket_path)
    )
}

pub fn format_hyprland_unbind_command(spec: &HotkeySpec) -> String {
    let mods = format_hyprland_mods(spec.modifiers);
    format!("keyword unbind {mods}, {}", spec.key)
}

fn send_hyprland_ipc(socket_path: &str, command: &str) -> Option<String> {
    let mut stream = UnixStream::connect(socket_path).ok()?;
    let _ = stream.set_read_timeout(Some(Duration::from_millis(500)));
    let _ = stream.set_write_timeout(Some(Duration::from_millis(500)));
    stream.write_all(command.as_bytes()).ok()?;
    let mut buf = [0u8; 256];
    let n = stream.read(&mut buf).unwrap_or(0);
    Some(String::from_utf8_lossy(&buf[..n]).into_owned())
}

fn resolve_hyprland_ipc_socket() -> Option<String> {
    let sig = env::var("HYPRLAND_INSTANCE_SIGNATURE").ok()?;
    if sig.is_empty() {
        return None;
    }
    if let Ok(xdg) = env::var("XDG_RUNTIME_DIR") {
        if xdg.starts_with('/') {
            let p = format!("{}/hypr/{sig}/.socket.sock", xdg.trim_end_matches('/'));
            if Path::new(&p).exists() {
                return Some(p);
            }
        }
    }
    let fallback = format!("/tmp/hypr/{sig}/.socket.sock");
    if Path::new(&fallback).exists() {
        return Some(fallback);
    }
    None
}

pub struct HyprlandHotkeyRegistrar {
    ipc_socket_path: String,
    spec: Option<HotkeySpec>,
}

impl HyprlandHotkeyRegistrar {
    pub fn new() -> Self {
        Self {
            ipc_socket_path: String::new(),
            spec: None,
        }
    }

    #[cfg(test)]
    pub fn active(&self) -> bool {
        self.spec.is_some()
    }

    pub fn start(
        &mut self,
        spec: &HotkeySpec,
        control_socket_path: &str,
        ipc_override: Option<&str>,
        exe_override: Option<&str>,
    ) -> bool {
        self.stop();
        let ipc_path = match ipc_override {
            Some(p) if !p.is_empty() => p.to_string(),
            _ => match resolve_hyprland_ipc_socket() {
                Some(p) => p,
                None => return false,
            },
        };
        let exe_path = match exe_override {
            Some(e) if !e.is_empty() => e.to_string(),
            _ => match std::env::current_exe() {
                Ok(p) => p.to_string_lossy().into_owned(),
                Err(_) => return false,
            },
        };
        if control_socket_path.is_empty() {
            return false;
        }
        let cmd = format_hyprland_bind_command(spec, &exe_path, control_socket_path);
        let Some(resp) = send_hyprland_ipc(&ipc_path, &cmd) else {
            return false;
        };
        if !resp.contains("ok") {
            return false;
        }
        self.ipc_socket_path = ipc_path;
        self.spec = Some(spec.clone());
        true
    }

    pub fn stop(&mut self) {
        if let Some(spec) = self.spec.take() {
            let _ = send_hyprland_ipc(&self.ipc_socket_path, &format_hyprland_unbind_command(&spec));
            self.ipc_socket_path.clear();
        }
    }
}

impl Drop for HyprlandHotkeyRegistrar {
    fn drop(&mut self) {
        self.stop();
    }
}

// X11 global hotkey listener using XGrabKey.
static X11_GRAB_ERROR: AtomicI32 = AtomicI32::new(0);

unsafe extern "C" fn x11_grab_error_handler(_dpy: *mut Display, ev: *mut XErrorEvent) -> c_int {
    if !ev.is_null() {
        X11_GRAB_ERROR.store((*ev).error_code as i32, Ordering::SeqCst);
    }
    0
}

pub struct X11HotkeyListener {
    stop_flag: Arc<AtomicBool>,
    wake_write: c_int,
    worker: Option<JoinHandle<()>>,
}

impl X11HotkeyListener {
    pub fn new() -> Self {
        Self {
            stop_flag: Arc::new(AtomicBool::new(false)),
            wake_write: -1,
            worker: None,
        }
    }

    pub fn start(
        &mut self,
        libs: &Arc<RuntimeLibs>,
        spec: &HotkeySpec,
        on_trigger: GSourceFunc,
        user_data: usize,
    ) -> Result<(), String> {
        self.stop();
        let (
            Some(x_open),
            Some(x_close),
            Some(x_root_fn),
            Some(x_conn),
            Some(x_pending),
            Some(x_next),
            Some(x_flush),
            Some(x_sync),
            Some(x_str_keysym),
            Some(x_keysym_kc),
            Some(x_grab),
            Some(x_ungrab),
            Some(x_set_err),
            Some(x_get_err),
            Some(g_idle_add),
        ) = (
            libs.XOpenDisplay,
            libs.XCloseDisplay,
            libs.XDefaultRootWindow,
            libs.XConnectionNumber,
            libs.XPending,
            libs.XNextEvent,
            libs.XFlush,
            libs.XSync,
            libs.XStringToKeysym,
            libs.XKeysymToKeycode,
            libs.XGrabKey,
            libs.XUngrabKey,
            libs.XSetErrorHandler,
            libs.XGetErrorText,
            libs.g_idle_add,
        )
        else {
            return Err("X11 hotkey symbols are unavailable".to_string());
        };

        let mut pipes = [-1 as c_int; 2];
        if unsafe { libc::pipe(pipes.as_mut_ptr()) } != 0 {
            return Err("could not create hotkey wakeup pipe".to_string());
        }
        for &fd in &pipes {
            unsafe {
                let f = libc::fcntl(fd, libc::F_GETFD);
                if f != -1 {
                    libc::fcntl(fd, libc::F_SETFD, f | libc::FD_CLOEXEC);
                }
                let s = libc::fcntl(fd, libc::F_GETFL);
                if s != -1 {
                    libc::fcntl(fd, libc::F_SETFL, s | libc::O_NONBLOCK);
                }
            }
        }

        let dpy = unsafe { x_open(std::ptr::null()) };
        if dpy.is_null() {
            unsafe {
                libc::close(pipes[0]);
                libc::close(pipes[1]);
            }
            return Err("could not open X11 display for global hotkey".to_string());
        }

        let c_key = CString::new(spec.key.as_str()).map_err(|_| "invalid hotkey name".to_string())?;
        let keysym = unsafe { x_str_keysym(c_key.as_ptr()) };
        if keysym == 0 {
            unsafe {
                x_close(dpy);
                libc::close(pipes[0]);
                libc::close(pipes[1]);
            }
            return Err(format!("unknown X11 keysym '{}' for --hotkey {}", spec.key, spec.label));
        }
        let keycode: KeyCode = unsafe { x_keysym_kc(dpy, keysym) };
        if keycode == 0 {
            unsafe {
                x_close(dpy);
                libc::close(pipes[0]);
                libc::close(pipes[1]);
            }
            return Err(format!("current keyboard layout has no keycode for '{}'", spec.key));
        }

        let root: Window = unsafe { x_root_fn(dpy) };
        X11_GRAB_ERROR.store(0, Ordering::SeqCst);
        let prev = unsafe { x_set_err(Some(x11_grab_error_handler)) };
        for extra in LOCK_PERMUTATIONS {
            unsafe {
                x_grab(
                    dpy,
                    keycode as c_int,
                    spec.modifiers | extra,
                    root,
                    1,
                    X11_GRAB_MODE_ASYNC,
                    X11_GRAB_MODE_ASYNC,
                );
            }
        }
        unsafe {
            x_sync(dpy, 0);
            x_set_err(prev);
        }

        let err_code = X11_GRAB_ERROR.load(Ordering::SeqCst);
        if err_code != 0 {
            let mut buf = [0i8; 128];
            unsafe {
                x_get_err(dpy, err_code, buf.as_mut_ptr(), buf.len() as c_int);
                for extra in LOCK_PERMUTATIONS {
                    x_ungrab(dpy, keycode as c_int, spec.modifiers | extra, root);
                }
                x_flush(dpy);
                x_close(dpy);
                libc::close(pipes[0]);
                libc::close(pipes[1]);
            }
            let msg = unsafe { std::ffi::CStr::from_ptr(buf.as_ptr()) }
                .to_string_lossy()
                .into_owned();
            return Err(format!(
                "could not grab global hotkey {} ({msg}); another application may have grabbed it",
                spec.label
            ));
        }

        let dpy_addr = dpy as usize;
        let stop = Arc::clone(&self.stop_flag);
        stop.store(false, Ordering::SeqCst);
        let mods = spec.modifiers;
        let wake_read = pipes[0];
        self.wake_write = pipes[1];

        self.worker = Some(thread::spawn(move || {
            let dpy = dpy_addr as *mut Display;
            let x_fd = unsafe { x_conn(dpy) };
            let mut last_trigger: Option<Instant> = None;
            let tracked = SHIFT_MASK | CONTROL_MASK | MOD1_MASK | MOD4_MASK;

            while !stop.load(Ordering::Relaxed) {
                while !stop.load(Ordering::Relaxed) && unsafe { x_pending(dpy) } > 0 {
                    let mut ev = XEventBuffer::default();
                    unsafe { x_next(dpy, (&mut ev as *mut XEventBuffer).cast()) };
                    if unsafe { ev.event_type } != X11_KEY_PRESS {
                        continue;
                    }
                    let xk = unsafe { ev.xkey };
                    if xk.keycode != keycode as c_uint || (xk.state & tracked) != mods {
                        continue;
                    }
                    let now = Instant::now();
                    if last_trigger.map_or(false, |t| now.duration_since(t) < Duration::from_millis(150)) {
                        continue;
                    }
                    last_trigger = Some(now);
                    unsafe {
                        g_idle_add(on_trigger, user_data as *mut c_void);
                    }
                }
                if stop.load(Ordering::Relaxed) {
                    break;
                }
                let mut fds = [
                    libc::pollfd {
                        fd: x_fd,
                        events: libc::POLLIN,
                        revents: 0,
                    },
                    libc::pollfd {
                        fd: wake_read,
                        events: libc::POLLIN,
                        revents: 0,
                    },
                ];
                let ready = unsafe { libc::poll(fds.as_mut_ptr(), 2, -1) };
                if ready < 0 {
                    if std::io::Error::last_os_error().raw_os_error() == Some(libc::EINTR) {
                        continue;
                    }
                    break;
                }
                if (fds[1].revents & (libc::POLLIN | libc::POLLHUP | libc::POLLERR)) != 0 {
                    break;
                }
                if (fds[0].revents & (libc::POLLERR | libc::POLLHUP | libc::POLLNVAL)) != 0 {
                    break;
                }
            }

            unsafe {
                for extra in LOCK_PERMUTATIONS {
                    x_ungrab(dpy, keycode as c_int, mods | extra, root);
                }
                x_flush(dpy);
                x_close(dpy);
                libc::close(wake_read);
            }
        }));

        Ok(())
    }

    pub fn stop(&mut self) {
        self.stop_flag.store(true, Ordering::SeqCst);
        if self.wake_write >= 0 {
            let b: u8 = 1;
            unsafe {
                libc::write(self.wake_write, (&b as *const u8).cast(), 1);
            }
        }
        if let Some(handle) = self.worker.take() {
            let _ = handle.join();
        }
        if self.wake_write >= 0 {
            unsafe { libc::close(self.wake_write) };
            self.wake_write = -1;
        }
    }
}

impl Drop for X11HotkeyListener {
    fn drop(&mut self) {
        self.stop();
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::net::UnixListener;

    #[test]
    fn hyprland_bind_and_unbind_roundtrip() {
        let ins = HotkeySpec {
            modifiers: 0,
            key: "Insert".to_string(),
            label: "Insert".to_string(),
        };
        assert_eq!(
            format_hyprland_bind_command(&ins, "/usr/bin/sladar-overlay", "/run/user/1000/sladar-overlay.sock"),
            "keyword bind , Insert, exec, '/usr/bin/sladar-overlay' --socket '/run/user/1000/sladar-overlay.sock' --toggle"
        );
        assert_eq!(format_hyprland_unbind_command(&ins), "keyword unbind , Insert");

        let sock = format!("/tmp/sladar-rs-hypr-{}.sock", std::process::id());
        let _ = std::fs::remove_file(&sock);
        let listener = UnixListener::bind(&sock).unwrap();
        let mock = thread::spawn(move || {
            let mut cmds = Vec::new();
            for _ in 0..2 {
                if let Ok((mut cli, _)) = listener.accept() {
                    let mut buf = [0u8; 512];
                    let n = cli.read(&mut buf).unwrap_or(0);
                    cmds.push(String::from_utf8_lossy(&buf[..n]).into_owned());
                    let _ = cli.write_all(b"ok");
                }
            }
            cmds
        });

        let mut reg = HyprlandHotkeyRegistrar::new();
        assert!(reg.start(&ins, "/tmp/ctrl.sock", Some(&sock), Some("/tmp/sladar-overlay")));
        assert!(reg.active());
        reg.stop();
        assert!(!reg.active());
        let cmds = mock.join().unwrap();
        let _ = std::fs::remove_file(&sock);
        assert_eq!(cmds.len(), 2);
        assert!(cmds[0].starts_with("keyword bind , Insert, exec,"));
        assert_eq!(cmds[1], "keyword unbind , Insert");
    }
}
