use crate::model::{RadarSnapshot, SourceMode};
use serde::Deserialize;
use std::io::{ErrorKind, Read, Write};
use std::net::{TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct HttpEndpoint {
    pub host: String,
    pub port: u16,
    pub base_path: String,
}

pub fn parse_http_endpoint(url: &str) -> Option<HttpEndpoint> {
    let rest = url.strip_prefix("http://")?;
    let auth_end = rest.find(['/', '?']).unwrap_or(rest.len());
    let authority = &rest[..auth_end];
    if authority.is_empty() {
        return None;
    }
    let (host, port_str) = if authority.starts_with('[') {
        let close = authority.find(']')?;
        if close <= 1 {
            return None;
        }
        let h = &authority[1..close];
        let p = if close + 1 < authority.len() {
            authority[close + 1..].strip_prefix(':')?
        } else {
            ""
        };
        (h, p)
    } else if let Some(colon) = authority.rfind(':') {
        (&authority[..colon], &authority[colon + 1..])
    } else {
        (authority, "")
    };
    if host.is_empty() || host.len() > 253 {
        return None;
    }
    let port = if port_str.is_empty() {
        80
    } else {
        let p: u16 = port_str.parse().ok()?;
        if p == 0 {
            return None;
        }
        p
    };
    let mut base_path = if let Some(slash) = rest.find('/') {
        let q = rest.find('?').unwrap_or(rest.len());
        if q > slash {
            rest[slash..q].to_string()
        } else {
            "/".to_string()
        }
    } else {
        "/".to_string()
    };
    if !base_path.ends_with('/') {
        base_path.push('/');
    }
    Some(HttpEndpoint {
        host: host.to_string(),
        port,
        base_path,
    })
}

#[derive(Debug, Clone, Default)]
pub struct WebSourceState {
    pub snapshot: RadarSnapshot,
    pub status: String,
    pub map_report: String,
    pub map_keys: Vec<String>,
    pub hz: u32,
    pub connected: bool,
    pub attempted: bool,
}

#[derive(Debug, Clone, Default, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct HostingStatus {
    #[serde(default)]
    pub available: Option<bool>,
    #[serde(default)]
    pub enabled: bool,
    #[serde(default)]
    pub starting: bool,
    #[serde(default)]
    pub urls: Vec<String>,
    #[serde(default)]
    pub generated_password: String,
    #[serde(default)]
    pub error: String,
}

pub fn http_json_request(
    endpoint: &HttpEndpoint,
    api_path: &str,
    post_body: Option<&str>,
) -> Result<String, String> {
    let addr = format!("{}:{}", endpoint.host, endpoint.port)
        .to_socket_addrs()
        .map_err(|_| format!("Could not resolve {}", endpoint.host))?
        .next()
        .ok_or_else(|| format!("Could not resolve {}", endpoint.host))?;
    let mut stream = TcpStream::connect_timeout(&addr, Duration::from_millis(1500))
        .map_err(|_| "Could not reach Sladar.".to_string())?;
    let _ = stream.set_read_timeout(Some(Duration::from_millis(4000)));
    let _ = stream.set_write_timeout(Some(Duration::from_millis(2000)));

    let full_path = format!(
        "{}{}",
        endpoint.base_path.trim_end_matches('/'),
        api_path
    );
    let host_hdr = if endpoint.host.contains(':') {
        format!("[{}]:{}", endpoint.host, endpoint.port)
    } else {
        format!("{}:{}", endpoint.host, endpoint.port)
    };
    let req = if let Some(body) = post_body {
        format!(
            "POST {full_path} HTTP/1.1\r\nHost: {host_hdr}\r\nX-Sladar-Settings: 1\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
            body.len()
        )
    } else {
        format!(
            "GET {full_path} HTTP/1.1\r\nHost: {host_hdr}\r\nX-Sladar-Settings: 1\r\nConnection: close\r\n\r\n"
        )
    };
    stream
        .write_all(req.as_bytes())
        .map_err(|_| "Failed sending request to Sladar.".to_string())?;
    let mut resp = Vec::new();
    let _ = stream.take(256 * 1024).read_to_end(&mut resp);
    let text = String::from_utf8_lossy(&resp);
    let (hdrs, body) = text
        .split_once("\r\n\r\n")
        .ok_or_else(|| "Invalid HTTP response from Sladar.".to_string())?;
    let status_line = hdrs.lines().next().unwrap_or("");
    let ok = status_line.contains(" 200 ");
    if !ok {
        return Err(if body.trim().is_empty() {
            format!("HTTP error: {status_line}")
        } else {
            body.trim().to_string()
        });
    }
    Ok(body.to_string())
}

pub struct WebSseRunner {
    stop_flag: Arc<AtomicBool>,
    version: Arc<AtomicU64>,
    state: Arc<Mutex<WebSourceState>>,
    worker: Option<JoinHandle<()>>,
}

impl WebSseRunner {
    pub fn new() -> Self {
        Self {
            stop_flag: Arc::new(AtomicBool::new(false)),
            version: Arc::new(AtomicU64::new(0)),
            state: Arc::new(Mutex::new(WebSourceState::default())),
            worker: None,
        }
    }

    pub fn is_running(&self) -> bool {
        self.worker.is_some()
    }

    pub fn version(&self) -> u64 {
        self.version.load(Ordering::Acquire)
    }

    pub fn latest(&self) -> WebSourceState {
        self.state.lock().unwrap().clone()
    }

    pub fn start(&mut self, url: &str) -> bool {
        let Some(endpoint) = parse_http_endpoint(url) else {
            return false;
        };
        if self.worker.is_some() {
            return true;
        }
        self.stop_flag.store(false, Ordering::SeqCst);
        let stop = Arc::clone(&self.stop_flag);
        let ver = Arc::clone(&self.version);
        let shared = Arc::clone(&self.state);
        self.worker = Some(thread::spawn(move || run_sse_loop(endpoint, stop, ver, shared)));
        true
    }

    pub fn stop(&mut self) {
        self.stop_flag.store(true, Ordering::SeqCst);
        if let Some(handle) = self.worker.take() {
            let _ = handle.join();
        }
    }
}

impl Drop for WebSseRunner {
    fn drop(&mut self) {
        self.stop();
    }
}

fn fetch_map_catalog(endpoint: &HttpEndpoint) -> Vec<String> {
    let Ok(body) = http_json_request(endpoint, "/api/maps", None) else {
        return Vec::new();
    };
    let Ok(keys) = serde_json::from_str::<Vec<String>>(&body) else {
        return Vec::new();
    };
    let mut clean: Vec<String> = keys
        .into_iter()
        .filter(|k| {
            !k.is_empty()
                && k.len() <= 128
                && k.bytes()
                    .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
        })
        .collect();
    clean.sort();
    clean.dedup();
    clean
}

fn run_sse_loop(
    endpoint: HttpEndpoint,
    stop: Arc<AtomicBool>,
    version: Arc<AtomicU64>,
    shared: Arc<Mutex<WebSourceState>>,
) {
    let mut last_seq: Option<u64> = None;

    while !stop.load(Ordering::Relaxed) {
        let addr_opt = format!("{}:{}", endpoint.host, endpoint.port)
            .to_socket_addrs()
            .ok()
            .and_then(|mut it| it.next());
        let Some(addr) = addr_opt else {
            {
                let mut st = shared.lock().unwrap();
                st.connected = false;
                st.attempted = true;
                st.hz = 0;
                st.status = format!("Could not resolve {}", endpoint.host);
            }
            version.fetch_add(1, Ordering::Release);
            sleep_interruptible(&stop, 1500);
            continue;
        };

        let Ok(mut stream) = TcpStream::connect_timeout(&addr, Duration::from_millis(1500)) else {
            {
                let mut st = shared.lock().unwrap();
                st.connected = false;
                st.attempted = true;
                st.hz = 0;
                st.snapshot.source = SourceMode::Waiting;
                st.status = format!(
                    "Waiting for Sladar at http://{}:{}{}",
                    endpoint.host, endpoint.port, endpoint.base_path
                );
            }
            version.fetch_add(1, Ordering::Release);
            sleep_interruptible(&stop, 1000);
            continue;
        };

        let _ = stream.set_nodelay(true);
        let _ = stream.set_read_timeout(Some(Duration::from_millis(200)));
        let _ = stream.set_write_timeout(Some(Duration::from_millis(1000)));

        let stream_path = format!("{}api/stream", endpoint.base_path);
        let host_hdr = if endpoint.host.contains(':') {
            format!("[{}]:{}", endpoint.host, endpoint.port)
        } else {
            format!("{}:{}", endpoint.host, endpoint.port)
        };
        let req = format!(
            "GET {stream_path} HTTP/1.1\r\nHost: {host_hdr}\r\nAccept: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n"
        );
        if stream.write_all(req.as_bytes()).is_err() {
            sleep_interruptible(&stop, 1000);
            continue;
        }

        let mut buf: Vec<u8> = Vec::with_capacity(16384);
        let mut header_done = false;
        let mut chunked = false;
        let mut chunk_rem: usize = 0;
        let mut raw_bytes: Vec<u8> = Vec::with_capacity(16384);
        let mut read_tmp = [0u8; 8192];

        let mut frames_in_win: u32 = 0;
        let mut hz_win_start = Instant::now();
        let mut measured_hz: u32 = 0;
        let maps = fetch_map_catalog(&endpoint);
        if !maps.is_empty() {
            shared.lock().unwrap().map_keys = maps;
        }

        while !stop.load(Ordering::Relaxed) {
            match stream.read(&mut read_tmp) {
                Ok(0) => break,
                Ok(n) => {
                    buf.extend_from_slice(&read_tmp[..n]);
                    if buf.len() > 512 * 1024 {
                        break;
                    }
                    if !header_done {
                        if let Some(pos) = find_subsequence(&buf, b"\r\n\r\n") {
                            let hdr = String::from_utf8_lossy(&buf[..pos]);
                            if !hdr.lines().next().unwrap_or("").contains(" 200 ") {
                                break;
                            }
                            chunked = hdr
                                .to_ascii_lowercase()
                                .contains("transfer-encoding: chunked");
                            buf.drain(..pos + 4);
                            header_done = true;
                            last_seq = None;
                            {
                                let mut st = shared.lock().unwrap();
                                st.connected = true;
                                st.attempted = true;
                                st.status.clear();
                            }
                            version.fetch_add(1, Ordering::Release);
                        } else {
                            continue;
                        }
                    }

                    if chunked {
                        if !decode_chunked_bytes(&mut buf, &mut chunk_rem, &mut raw_bytes) {
                            break;
                        }
                    } else {
                        raw_bytes.extend_from_slice(&buf);
                        buf.clear();
                    }
                    if raw_bytes.len() > 256 * 1024 {
                        raw_bytes.clear();
                    }

                    // Drain complete SSE blocks from raw bytes before UTF-8 decoding so multi-byte
                    // characters split across TCP read chunks are never corrupted.
                    let mut newest_snap: Option<RadarSnapshot> = None;
                    let mut new_map_report: Option<String> = None;
                    while let Some((end_idx, sep_len)) = find_sse_separator_bytes(&raw_bytes) {
                        let block_str = String::from_utf8_lossy(&raw_bytes[..end_idx]);
                        let mut event_name = String::new();
                        let mut data = String::new();
                        for line in block_str.lines() {
                            let line = line.trim_end_matches('\r');
                            if let Some(v) = line.strip_prefix("event:") {
                                event_name = v.trim().to_string();
                            } else if let Some(v) = line.strip_prefix("data:") {
                                if !data.is_empty() {
                                    data.push('\n');
                                }
                                data.push_str(v.strip_prefix(' ').unwrap_or(v));
                            }
                        }
                        drop(block_str);
                        raw_bytes.drain(..end_idx + sep_len);
                        if event_name == "map-source" {
                            new_map_report = Some(data);
                        } else if event_name == "radar" && !data.is_empty() {
                            if let Some(snap) = RadarSnapshot::from_json(&data) {
                                if last_seq.map_or(true, |prev| snap.sequence > prev || snap.sequence == 0) {
                                    last_seq = Some(snap.sequence);
                                    newest_snap = Some(snap);
                                    frames_in_win += 1;
                                }
                            }
                        }
                    }

                    let elapsed = hz_win_start.elapsed().as_millis();
                    if elapsed >= 500 {
                        measured_hz = ((frames_in_win as u128 * 1000) / elapsed.max(1)) as u32;
                        frames_in_win = 0;
                        hz_win_start = Instant::now();
                    }

                    if newest_snap.is_some() || new_map_report.is_some() {
                        let mut st = shared.lock().unwrap();
                        if let Some(mr) = new_map_report {
                            st.map_report = mr;
                        }
                        if let Some(snap) = newest_snap {
                            st.snapshot = snap;
                            st.hz = measured_hz;
                        }
                        version.fetch_add(1, Ordering::Release);
                    }
                }
                Err(e) if matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::TimedOut | ErrorKind::Interrupted) => {
                    continue;
                }
                Err(_) => break,
            }
        }

        {
            let mut st = shared.lock().unwrap();
            st.connected = false;
            st.attempted = true;
            st.hz = 0;
        }
        version.fetch_add(1, Ordering::Release);
        sleep_interruptible(&stop, 1000);
    }
}

fn find_subsequence(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack.windows(needle.len()).position(|w| w == needle)
}

fn find_sse_separator_bytes(buf: &[u8]) -> Option<(usize, usize)> {
    let lf = find_subsequence(buf, b"\n\n").map(|i| (i, 2));
    let crlf = find_subsequence(buf, b"\r\n\r\n").map(|i| (i, 4));
    match (lf, crlf) {
        (Some(a), Some(b)) => Some(if a.0 < b.0 { a } else { b }),
        (Some(a), None) => Some(a),
        (None, Some(b)) => Some(b),
        (None, None) => None,
    }
}

fn decode_chunked_bytes(buf: &mut Vec<u8>, rem: &mut usize, out: &mut Vec<u8>) -> bool {
    loop {
        if *rem > 0 {
            let take = (*rem).min(buf.len());
            out.extend_from_slice(&buf[..take]);
            buf.drain(..take);
            *rem -= take;
            if *rem == 0 {
                if buf.len() < 2 {
                    return true;
                }
                if &buf[..2] == b"\r\n" {
                    buf.drain(..2);
                }
            } else {
                return true;
            }
        }
        let Some(pos) = find_subsequence(buf, b"\r\n") else {
            return true;
        };
        let line = String::from_utf8_lossy(&buf[..pos]).to_string();
        buf.drain(..pos + 2);
        let hex = line.split(';').next().unwrap_or("").trim();
        let Ok(size) = usize::from_str_radix(hex, 16) else {
            return false;
        };
        if size == 0 {
            return false;
        }
        *rem = size;
    }
}

fn sleep_interruptible(stop: &AtomicBool, total_ms: u64) {
    let mut waited = 0u64;
    while waited < total_ms && !stop.load(Ordering::Relaxed) {
        let step = (total_ms - waited).min(50);
        thread::sleep(Duration::from_millis(step));
        waited += step;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    #[test]
    fn endpoint_parsing() {
        let ep = parse_http_endpoint("http://127.0.0.1:8380/").unwrap();
        assert_eq!(ep.host, "127.0.0.1");
        assert_eq!(ep.port, 8380);
        assert_eq!(ep.base_path, "/");
        assert!(parse_http_endpoint("https://example.com/").is_none());
    }

    #[test]
    fn sse_runner_coalesces_burst() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let srv = thread::spawn(move || {
            for _ in 0..2 {
                if let Ok((mut s, _)) = listener.accept() {
                    let mut req = [0u8; 512];
                    let n = s.read(&mut req).unwrap_or(0);
                    let req_str = String::from_utf8_lossy(&req[..n]);
                    if req_str.starts_with("GET /api/maps") {
                        let _ = s.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n[\"de_mirage\"]");
                    } else {
                        let body = concat!(
                            "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n",
                            "event: map-source\ndata: map de_mirage\n\n",
                            "event: radar\ndata: {\"sequence\":10,\"source\":\"live\",\"localTeam\":3,\"players\":[]}\n\n",
                            "event: radar\ndata: {\"sequence\":99,\"source\":\"live\",\"localTeam\":3,\"players\":[{\"id\":1,\"name\":\"Local\",\"team\":3,\"alive\":true,\"local\":true,\"health\":100,\"position\":{\"x\":1,\"y\":2,\"z\":3},\"yaw\":-90.0,\"pitch\":0.0}]}\n\n"
                        );
                        let _ = s.write_all(body.as_bytes());
                        thread::sleep(Duration::from_millis(250));
                    }
                }
            }
        });

        let mut runner = WebSseRunner::new();
        assert!(runner.start(&format!("http://127.0.0.1:{port}/")));
        let mut got = WebSourceState::default();
        for _ in 0..100 {
            got = runner.latest();
            if got.snapshot.sequence == 99 {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        runner.stop();
        let _ = srv.join();
        assert_eq!(got.snapshot.sequence, 99);
        assert_eq!(got.map_report, "map de_mirage");
        assert_eq!(got.snapshot.players.len(), 1);
    }

    #[test]
    fn sse_preserves_multibyte_utf8_split_across_tcp_reads() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let srv = thread::spawn(move || {
            for _ in 0..2 {
                if let Ok((mut s, _)) = listener.accept() {
                    let mut req = [0u8; 512];
                    let n = s.read(&mut req).unwrap_or(0);
                    let req_str = String::from_utf8_lossy(&req[..n]);
                    if req_str.starts_with("GET /api/maps") {
                        let _ = s.write_all(b"HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n[]");
                    } else {
                        let hdr = b"HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n";
                        let payload = "event: radar\ndata: {\"sequence\":5,\"source\":\"live\",\"localTeam\":3,\"players\":[{\"id\":1,\"name\":\"Ace🎯Pro\",\"team\":2,\"alive\":true,\"health\":100,\"position\":{\"x\":1,\"y\":2,\"z\":3}}]}\n\n".as_bytes();
                        // Split right inside the 4-byte UTF-8 emoji '🎯'
                        let split_at = payload.windows(4).position(|w| w == "🎯".as_bytes()).unwrap() + 2;
                        let _ = s.write_all(hdr);
                        let _ = s.write_all(&payload[..split_at]);
                        let _ = s.flush();
                        thread::sleep(Duration::from_millis(25));
                        let _ = s.write_all(&payload[split_at..]);
                        let _ = s.flush();
                        thread::sleep(Duration::from_millis(200));
                    }
                }
            }
        });

        let mut runner = WebSseRunner::new();
        assert!(runner.start(&format!("http://127.0.0.1:{port}/")));
        let mut got = WebSourceState::default();
        for _ in 0..100 {
            got = runner.latest();
            if got.snapshot.sequence == 5 {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        runner.stop();
        let _ = srv.join();
        assert_eq!(got.snapshot.sequence, 5);
        assert_eq!(got.snapshot.players[0].name, "Ace🎯Pro");
    }
}
