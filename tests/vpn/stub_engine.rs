// Test-only stand-in for the veyra-vpn engine (tests/vpn, docs/bridge/vpn_engine.md): speaks the engine's
// JSON-lines protocol on stdin/stdout and runs a plain SOCKS5 proxy on 127.0.0.1 (no WireGuard). Std only:
//   rustc -O --edition 2021 tests/vpn/stub_engine.rs -o <dir>/veyra-vpn-stub(.exe)
//
// Environment (set by the e2e scripts before they start Veyra; the engine inherits it):
//   VEYRA_VPN_STUB_LOG   file to append "CONNECT <host>:<port>" lines to (one per SOCKS connection) and
//                        "UP <endpoint>" per up command (never keys).
//   VEYRA_VPN_STUB_MODE  "ok" (default): ready, then a handshake; "nohandshake": ready only; "fail": exit 3
//                        right after the up command.
//   VEYRA_VPN_STUB_CTL   a file read at every up command: if it says "fail", the engine exits 3 (a dead engine that
//                        keeps dying: the kill switch test), whatever the mode.
// Host names ending in ".vpntest" resolve to 127.0.0.1 here (and nowhere else): a page that loads one proved
// that the name went to the proxy unresolved (no DNS leak).

use std::io::{BufRead, BufReader, Read, Write};
use std::net::{Shutdown, TcpListener, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

static RX: AtomicU64 = AtomicU64::new(0);
static TX: AtomicU64 = AtomicU64::new(0);
static STATS: AtomicBool = AtomicBool::new(false);

fn log_line(line: &str) {
    if let Ok(path) = std::env::var("VEYRA_VPN_STUB_LOG") {
        if let Ok(mut f) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
            let _ = writeln!(f, "{}", line);
        }
    }
}

fn emit(out: &Arc<Mutex<std::io::Stdout>>, line: &str) {
    let mut o = out.lock().unwrap();
    let _ = writeln!(o, "{}", line);
    let _ = o.flush();
}

// The string value of "key" in a flat-enough JSON line (test input only).
fn json_str(line: &str, key: &str) -> Option<String> {
    let pat = format!("\"{}\":\"", key);
    let start = line.find(&pat)? + pat.len();
    let end = line[start..].find('"')? + start;
    Some(line[start..end].to_string())
}

fn copy(mut from: TcpStream, mut to: TcpStream, counter: &'static AtomicU64) {
    let mut buf = [0u8; 32 * 1024];
    loop {
        match from.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => {
                counter.fetch_add(n as u64, Ordering::Relaxed);
                if to.write_all(&buf[..n]).is_err() {
                    break;
                }
            }
        }
    }
    let _ = to.shutdown(Shutdown::Write);
}

fn socks(mut c: TcpStream) -> std::io::Result<()> {
    c.set_read_timeout(Some(Duration::from_secs(10)))?;
    let mut head = [0u8; 2];
    c.read_exact(&mut head)?;
    if head[0] != 5 {
        return Ok(());
    }
    let mut methods = vec![0u8; head[1] as usize];
    c.read_exact(&mut methods)?;
    if !methods.contains(&0) {
        c.write_all(&[5, 0xff])?;
        return Ok(());
    }
    c.write_all(&[5, 0])?;
    let mut req = [0u8; 4];
    c.read_exact(&mut req)?;
    let host = match req[3] {
        1 => {
            let mut a = [0u8; 4];
            c.read_exact(&mut a)?;
            format!("{}.{}.{}.{}", a[0], a[1], a[2], a[3])
        }
        3 => {
            let mut len = [0u8; 1];
            c.read_exact(&mut len)?;
            let mut name = vec![0u8; len[0] as usize];
            c.read_exact(&mut name)?;
            String::from_utf8_lossy(&name).to_string()
        }
        4 => {
            let mut a = [0u8; 16];
            c.read_exact(&mut a)?;
            let words: Vec<String> = a.chunks(2).map(|w| format!("{:x}", (w[0] as u16) << 8 | w[1] as u16)).collect();
            format!("[{}]", words.join(":"))
        }
        _ => return Ok(()),
    };
    let mut port = [0u8; 2];
    c.read_exact(&mut port)?;
    let port = u16::from_be_bytes(port);
    log_line(&format!("CONNECT {}:{} cmd={}", host, port, req[1]));
    if req[1] != 1 {
        // Only CONNECT (no UDP ASSOCIATE, no BIND).
        c.write_all(&[5, 7, 0, 1, 0, 0, 0, 0, 0, 0])?;
        return Ok(());
    }
    let target = if host.ends_with(".vpntest") { "127.0.0.1".to_string() } else { host.clone() };
    let addr = (target.trim_matches(|ch| ch == '[' || ch == ']'), port).to_socket_addrs().ok().and_then(|mut a| a.next());
    let upstream = addr.and_then(|a| TcpStream::connect_timeout(&a, Duration::from_secs(5)).ok());
    let Some(upstream) = upstream else {
        c.write_all(&[5, 4, 0, 1, 0, 0, 0, 0, 0, 0])?;
        return Ok(());
    };
    c.write_all(&[5, 0, 0, 1, 0, 0, 0, 0, 0, 0])?;
    c.set_read_timeout(None)?;
    let (c2, u2) = (c.try_clone()?, upstream.try_clone()?);
    let t = thread::spawn(move || copy(c2, u2, &TX));
    copy(upstream, c, &RX);
    let _ = t.join();
    Ok(())
}

fn main() {
    let out = Arc::new(Mutex::new(std::io::stdout()));
    let mode = std::env::var("VEYRA_VPN_STUB_MODE").unwrap_or_else(|_| "ok".into());
    emit(&out, "{\"ev\":\"hello\",\"version\":\"stub\",\"protocol\":1}");
    let listener = TcpListener::bind("127.0.0.1:0").expect("bind");
    let port = listener.local_addr().unwrap().port();
    thread::spawn(move || {
        for c in listener.incoming().flatten() {
            thread::spawn(move || {
                let _ = socks(c);
            });
        }
    });
    {
        let out = out.clone();
        thread::spawn(move || loop {
            thread::sleep(Duration::from_secs(2));
            if STATS.load(Ordering::Relaxed) {
                emit(&out, &format!("{{\"ev\":\"stats\",\"rx\":{},\"tx\":{}}}", RX.load(Ordering::Relaxed),
                                    TX.load(Ordering::Relaxed)));
            }
        });
    }
    let stdin = std::io::stdin();
    for line in BufReader::new(stdin.lock()).lines() {
        let Ok(line) = line else { break };
        match json_str(&line, "cmd").as_deref() {
            Some("up") => {
                log_line(&format!("UP {}", json_str(&line, "endpoint").unwrap_or_default()));
                let ctl = std::env::var("VEYRA_VPN_STUB_CTL").ok().and_then(|p| std::fs::read_to_string(p).ok()).unwrap_or_default();
                if mode == "fail" || ctl.contains("fail") {
                    std::process::exit(3);
                }
                emit(&out, &format!("{{\"ev\":\"ready\",\"socks\":\"127.0.0.1:{}\"}}", port));
                if mode != "nohandshake" {
                    thread::sleep(Duration::from_millis(50));
                    emit(&out, "{\"ev\":\"handshake\",\"rtt_ms\":12}");
                }
            }
            Some("stats") => STATS.store(line.contains("\"on\":true"), Ordering::Relaxed),
            Some("down") => {
                emit(&out, "{\"ev\":\"down\",\"reason\":\"requested\"}");
                break;
            }
            _ => {}
        }
    }
    // stdin closed (or down): exit, as the real engine does.
}
