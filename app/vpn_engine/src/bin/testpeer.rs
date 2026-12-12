//! veyra-vpn-testpeer (test builds only): a local WireGuard "VPN server" for e2e tests, and the engine benchmark.
//!
//!   veyra-vpn-testpeer serve [--listen 127.0.0.1:0] [--forward loopback|real|none] [--v6] [--mtu N] [--conf-out F]
//!       Prints {"ev":"listening","endpoint":..,"client_config":{..},"conf":".."} and then events (peer_handshake,
//!       conn, dns) as JSON lines. stdin: {"cmd":"pause"} / {"cmd":"resume"} (drop all tunnel traffic / stop
//!       dropping), {"cmd":"quit"}; EOF quits.
//!   veyra-vpn-testpeer bench --engine <veyra-vpn> [--seconds 5] [--streams 4] [--json]
//!       Starts a peer, runs the engine against it (this process is the engine's parent, so it may use the proxy)
//!       and measures handshake time, connect latency and throughput through the tunnel.
//!   veyra-vpn-testpeer probe <socks addr>
//!       Tries a SOCKS5 greeting as an unrelated process; prints "refused" or "accepted" (peer-check test).

use std::io::{BufRead, BufReader, Write};
use std::net::SocketAddr;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::mpsc;
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use veyra_vpn::socks::{self, Target};
use veyra_vpn::testpeer::{self, Control, Forward, Options};

fn usage() -> ! {
    eprintln!("usage: veyra-vpn-testpeer serve [--listen ADDR] [--forward loopback|real|none] [--v6] [--mtu N] [--conf-out FILE]");
    eprintln!("       veyra-vpn-testpeer bench --engine PATH [--seconds N] [--streams N] [--json]");
    std::process::exit(2);
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match args.first().map(|s| s.as_str()) {
        Some("serve") => serve(&args[1..]),
        Some("bench") => bench(&args[1..]),
        Some("probe") => probe(&args[1..]),
        _ => usage(),
    }
}

fn opt<'a>(args: &'a [String], name: &str) -> Option<&'a str> {
    args.iter().position(|a| a == name).and_then(|i| args.get(i + 1)).map(|s| s.as_str())
}

fn serve(args: &[String]) {
    let mut o = Options::default();
    if let Some(l) = opt(args, "--listen") {
        o.listen = l.parse().unwrap_or_else(|_| usage());
    }
    if let Some(f) = opt(args, "--forward") {
        o.forward = match f {
            "loopback" => Forward::Loopback,
            "real" => Forward::Real,
            "none" => Forward::None,
            _ => usage(),
        };
    }
    o.v6 = args.iter().any(|a| a == "--v6");
    if let Some(m) = opt(args, "--mtu") {
        o.mtu = m.parse().unwrap_or_else(|_| usage());
    }
    let peer = testpeer::start(o).expect("start test peer");
    if let Some(path) = opt(args, "--conf-out") {
        std::fs::write(path, &peer.conf).expect("write conf");
    }
    println!(
        "{}",
        json!({"ev": "listening", "endpoint": peer.endpoint.to_string(), "client_config": peer.client_config, "conf": peer.conf})
    );
    let _ = std::io::stdout().flush();

    let control = peer.control.clone();
    std::thread::spawn(move || {
        let stdin = std::io::stdin();
        for line in stdin.lock().lines() {
            let Ok(line) = line else { break };
            let cmd = serde_json::from_str::<Value>(&line).ok().and_then(|v| v["cmd"].as_str().map(String::from));
            match cmd.as_deref() {
                Some("pause") => drop(control.send(Control::Pause)),
                Some("resume") => drop(control.send(Control::Resume)),
                Some("quit") => break,
                _ => {}
            }
        }
        let _ = control.send(Control::Quit);
        std::thread::sleep(Duration::from_millis(100));
        std::process::exit(0);
    });
    for ev in peer.events.iter() {
        println!("{ev}");
        let _ = std::io::stdout().flush();
    }
}

fn probe(args: &[String]) {
    use std::io::Read;
    let addr: SocketAddr = args.first().and_then(|a| a.parse().ok()).unwrap_or_else(|| usage());
    let mut s = std::net::TcpStream::connect(addr).expect("connect");
    s.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    let _ = s.write_all(&[5, 1, 0]);
    let mut r = [0u8; 2];
    match s.read_exact(&mut r) {
        Ok(()) if r == [5, 0] => println!("accepted"),
        _ => println!("refused"),
    }
}

// ------------------------------------------------------------------------------------------------- benchmark

struct EngineProc {
    child: Child,
    stdin: Option<ChildStdin>,
    events: mpsc::Receiver<Value>,
}

impl EngineProc {
    fn start(path: &str) -> EngineProc {
        let mut child = Command::new(path)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::inherit())
            .spawn()
            .unwrap_or_else(|e| panic!("cannot start {path}: {e}"));
        let stdout = child.stdout.take().unwrap();
        let (tx, rx) = mpsc::channel();
        std::thread::spawn(move || {
            for line in BufReader::new(stdout).lines() {
                let Ok(line) = line else { break };
                if let Ok(v) = serde_json::from_str::<Value>(&line) {
                    if tx.send(v).is_err() {
                        break;
                    }
                }
            }
        });
        let stdin = child.stdin.take();
        EngineProc { child, stdin, events: rx }
    }

    fn send(&mut self, v: Value) {
        let s = self.stdin.as_mut().unwrap();
        writeln!(s, "{v}").unwrap();
        s.flush().unwrap();
    }

    fn wait_event(&self, ev: &str, timeout: Duration) -> Value {
        let deadline = Instant::now() + timeout;
        loop {
            let left = deadline.saturating_duration_since(Instant::now());
            match self.events.recv_timeout(left) {
                Ok(v) if v["ev"] == ev => return v,
                Ok(v) if v["ev"] == "error" => panic!("engine error: {v}"),
                Ok(_) => continue,
                Err(_) => panic!("no {ev} event within {timeout:?}"),
            }
        }
    }
}

async fn socks_connect(proxy: SocketAddr, target: Target) -> std::io::Result<tokio::net::TcpStream> {
    let mut s = tokio::net::TcpStream::connect(proxy).await?;
    s.set_nodelay(true)?;
    let code = socks::connect(&mut s, &target).await?;
    if code != 0 {
        return Err(std::io::Error::other(format!("SOCKS reply {code}")));
    }
    Ok(s)
}

async fn http_get(proxy: SocketAddr, target: Target, path: &str) -> std::io::Result<String> {
    let mut s = socks_connect(proxy, target).await?;
    s.write_all(format!("GET {path} HTTP/1.1\r\nHost: x\r\n\r\n").as_bytes()).await?;
    let mut out = Vec::new();
    s.read_to_end(&mut out).await?;
    Ok(String::from_utf8_lossy(&out).to_string())
}

fn server(port: u16) -> Target {
    Target::Ip(SocketAddr::from((testpeer::SERVER_V4, port)))
}

/// Download: read from chargen for |secs|; returns Mbit/s over all streams.
async fn download(proxy: SocketAddr, streams: usize, secs: f64) -> f64 {
    let mut set = tokio::task::JoinSet::new();
    let start = Instant::now();
    for _ in 0..streams {
        set.spawn_local(async move {
            let mut s = socks_connect(proxy, server(19)).await.expect("connect chargen");
            let mut buf = vec![0u8; 256 * 1024];
            let mut total = 0u64;
            let t0 = Instant::now();
            while t0.elapsed().as_secs_f64() < secs {
                match s.read(&mut buf).await {
                    Ok(0) | Err(_) => break,
                    Ok(n) => total += n as u64,
                }
            }
            total
        });
    }
    let mut total = 0u64;
    while let Some(r) = set.join_next().await {
        total += r.unwrap();
    }
    total as f64 * 8.0 / start.elapsed().as_secs_f64() / 1e6
}

/// Upload: write to discard for |secs|, then wait until the peer has read everything (it closes on EOF).
async fn upload(proxy: SocketAddr, streams: usize, secs: f64) -> f64 {
    let mut set = tokio::task::JoinSet::new();
    let start = Instant::now();
    for _ in 0..streams {
        set.spawn_local(async move {
            let mut s = socks_connect(proxy, server(9)).await.expect("connect discard");
            let buf = vec![b'u'; 256 * 1024];
            let mut total = 0u64;
            let t0 = Instant::now();
            while t0.elapsed().as_secs_f64() < secs {
                match s.write(&buf).await {
                    Ok(n) => total += n as u64,
                    Err(_) => break,
                }
            }
            let _ = s.shutdown().await;
            let mut sink = [0u8; 64];
            let _ = tokio::time::timeout(Duration::from_secs(30), s.read(&mut sink)).await;
            total
        });
    }
    let mut total = 0u64;
    while let Some(r) = set.join_next().await {
        total += r.unwrap();
    }
    total as f64 * 8.0 / start.elapsed().as_secs_f64() / 1e6
}

fn median(mut v: Vec<f64>) -> f64 {
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    v[v.len() / 2]
}

fn bench(args: &[String]) {
    let engine_path = opt(args, "--engine").unwrap_or_else(|| usage()).to_string();
    let secs: f64 = opt(args, "--seconds").map(|s| s.parse().unwrap_or_else(|_| usage())).unwrap_or(5.0);
    let streams: usize = opt(args, "--streams").map(|s| s.parse().unwrap_or_else(|_| usage())).unwrap_or(4);
    let as_json = args.iter().any(|a| a == "--json");

    let peer = testpeer::start(Options::default()).expect("start test peer");
    let mut eng = EngineProc::start(&engine_path);
    eng.wait_event("hello", Duration::from_secs(5));
    let t_up = Instant::now();
    eng.send(json!({"cmd": "up", "id": 1, "config": peer.client_config}));
    let ready = eng.wait_event("ready", Duration::from_secs(5));
    let ready_ms = t_up.elapsed().as_secs_f64() * 1000.0;
    let hs = eng.wait_event("handshake", Duration::from_secs(10));
    let handshake_ms = t_up.elapsed().as_secs_f64() * 1000.0;
    let proxy: SocketAddr = ready["socks"].as_str().unwrap().parse().unwrap();

    let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
    let local = tokio::task::LocalSet::new();
    let results = local.block_on(&rt, async move {
        // First request: connect + HTTP through the tunnel.
        let t = Instant::now();
        let body = http_get(proxy, server(80), "/ip").await.expect("GET /ip");
        let first_ms = t.elapsed().as_secs_f64() * 1000.0;
        assert!(body.contains("10.77.0.2"), "the peer must see the tunnel address: {body}");
        // Name resolution through the tunnel (first: DNS query; then cached).
        let t = Instant::now();
        http_get(proxy, Target::Name("bench.vpn.test".into(), 80), "/ip").await.expect("GET by name");
        let dns_ms = t.elapsed().as_secs_f64() * 1000.0;
        let mut lat = Vec::new();
        for _ in 0..30 {
            let t = Instant::now();
            http_get(proxy, server(80), "/ip").await.expect("GET");
            lat.push(t.elapsed().as_secs_f64() * 1000.0);
        }
        let connect_ms = median(lat);
        let down1 = download(proxy, 1, secs).await;
        let up1 = upload(proxy, 1, secs).await;
        let down_n = download(proxy, streams, secs).await;
        let up_n = upload(proxy, streams, secs).await;
        json!({
            "first_request_ms": first_ms, "dns_first_request_ms": dns_ms, "request_median_ms": connect_ms,
            "download_mbit_1": down1, "upload_mbit_1": up1,
            "download_mbit_n": down_n, "upload_mbit_n": up_n,
        })
    });

    // Engine lifetime: closing stdin must end it promptly.
    let mut stats_eng = eng;
    stats_eng.send(json!({"cmd": "stats"}));
    let stats = stats_eng.wait_event("stats", Duration::from_secs(5));
    drop(stats_eng.stdin.take());
    let t_exit = Instant::now();
    let mut exited = false;
    while t_exit.elapsed() < Duration::from_secs(5) {
        if let Ok(Some(_)) = stats_eng.child.try_wait() {
            exited = true;
            break;
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    let exit_ms = t_exit.elapsed().as_secs_f64() * 1000.0;
    if !exited {
        let _ = stats_eng.child.kill();
    }

    let mut out = results;
    out["platform"] = json!(format!("{}-{}", std::env::consts::OS, std::env::consts::ARCH));
    out["seconds"] = json!(secs);
    out["streams"] = json!(streams);
    out["ready_ms"] = json!(ready_ms);
    out["handshake_ms"] = json!(handshake_ms);
    out["handshake_rtt_ms"] = hs["rtt_ms"].clone();
    out["exit_after_stdin_close_ms"] = json!(if exited { Some(exit_ms) } else { None });
    out["engine_stats"] = stats;
    if as_json {
        println!("{out}");
    } else {
        println!("Veyra VPN engine benchmark ({}), local test tunnel, {} s per run", out["platform"], secs);
        println!("  up -> ready            {:8.1} ms", ready_ms);
        println!("  up -> handshake        {:8.1} ms", handshake_ms);
        println!("  first request          {:8.1} ms", out["first_request_ms"].as_f64().unwrap());
        println!("  first request by name  {:8.1} ms (DNS in the tunnel)", out["dns_first_request_ms"].as_f64().unwrap());
        println!("  request (median of 30) {:8.1} ms (SOCKS + TCP connect + HTTP)", out["request_median_ms"].as_f64().unwrap());
        println!("  download, 1 stream     {:8.0} Mbit/s", out["download_mbit_1"].as_f64().unwrap());
        println!("  upload,   1 stream     {:8.0} Mbit/s", out["upload_mbit_1"].as_f64().unwrap());
        println!("  download, {} streams    {:8.0} Mbit/s", streams, out["download_mbit_n"].as_f64().unwrap());
        println!("  upload,   {} streams    {:8.0} Mbit/s", streams, out["upload_mbit_n"].as_f64().unwrap());
        println!("  engine exit after stdin closed: {}", if exited { format!("{exit_ms:.0} ms") } else { "NO (killed)".into() });
    }
    drop(peer);
}
