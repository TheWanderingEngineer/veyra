//! End-to-end tests of the real `veyra-vpn` binary against the in-process test peer (no network needed).
//! Run: cargo test --features test-peer

#![cfg(feature = "test-peer")]

use std::io::{BufRead, BufReader, Read, Write};
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::{mpsc, Mutex};
use std::time::{Duration, Instant};

use serde_json::{json, Value};
use veyra_vpn::testpeer::{self, Control, Options};

/// Tests run in parallel and start processes. On macOS a pipe made for one child is marked close-on-exec only after
/// it exists, so a child started at that moment by another test inherits it: the engine then sees no EOF on stdin
/// until that unrelated process ends. All process starts in this file go through this lock. (Veyra itself starts
/// the engine with POSIX_SPAWN_CLOEXEC_DEFAULT, see docs/bridge/vpn_engine.md.)
static SPAWN: Mutex<()> = Mutex::new(());

fn spawn(cmd: &mut Command) -> Child {
    let _g = SPAWN.lock().unwrap_or_else(|e| e.into_inner());
    cmd.spawn().unwrap()
}

fn output(cmd: &mut Command) -> std::process::Output {
    let child = spawn(cmd.stdin(Stdio::null()).stdout(Stdio::piped()).stderr(Stdio::piped()));
    child.wait_with_output().unwrap()
}

struct Engine {
    child: Child,
    stdin: Option<ChildStdin>,
    events: mpsc::Receiver<Value>,
}

impl Engine {
    fn start() -> Engine {
        let mut child = spawn(Command::new(env!("CARGO_BIN_EXE_veyra-vpn"))
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::inherit()));
        let out = child.stdout.take().unwrap();
        let (tx, rx) = mpsc::channel();
        std::thread::spawn(move || {
            for line in BufReader::new(out).lines() {
                let Ok(line) = line else { break };
                let v: Value = serde_json::from_str(&line).expect("every stdout line is JSON");
                if tx.send(v).is_err() {
                    break;
                }
            }
        });
        let stdin = child.stdin.take();
        let e = Engine { child, stdin, events: rx };
        let hello = e.wait("hello", 5);
        assert_eq!(hello["protocol"], 1);
        e
    }

    fn send(&mut self, v: Value) {
        let s = self.stdin.as_mut().unwrap();
        writeln!(s, "{v}").unwrap();
        s.flush().unwrap();
    }

    fn wait(&self, ev: &str, secs: u64) -> Value {
        let deadline = Instant::now() + Duration::from_secs(secs);
        loop {
            match self.events.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
                Ok(v) if v["ev"] == ev => return v,
                Ok(_) => continue,
                Err(_) => panic!("no {ev} event within {secs} s"),
            }
        }
    }

    fn up(&mut self, cfg: &Value) -> SocketAddr {
        self.send(json!({"cmd": "up", "id": 1, "config": cfg}));
        let r = self.wait("ready", 5);
        assert_eq!(r["id"], 1);
        r["socks"].as_str().unwrap().parse().unwrap()
    }
}

impl Drop for Engine {
    fn drop(&mut self) {
        drop(self.stdin.take());
        for _ in 0..200 {
            if let Ok(Some(_)) = self.child.try_wait() {
                return;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        let _ = self.child.kill();
        panic!("engine did not exit after stdin closed");
    }
}

/// Blocking SOCKS5 CONNECT; returns the stream on success or the reply code.
fn socks(proxy: SocketAddr, atyp_payload: &[u8]) -> Result<TcpStream, u8> {
    let mut s = TcpStream::connect(proxy).unwrap();
    s.set_read_timeout(Some(Duration::from_secs(30))).unwrap();
    s.write_all(&[5, 1, 0]).unwrap();
    let mut g = [0u8; 2];
    s.read_exact(&mut g).unwrap();
    assert_eq!(g, [5, 0]);
    let mut req = vec![5, 1, 0];
    req.extend_from_slice(atyp_payload);
    s.write_all(&req).unwrap();
    let mut r = [0u8; 10];
    s.read_exact(&mut r).unwrap();
    if r[1] == 0 {
        Ok(s)
    } else {
        Err(r[1])
    }
}

fn ip4(ip: [u8; 4], port: u16) -> Vec<u8> {
    let mut v = vec![1];
    v.extend_from_slice(&ip);
    v.extend_from_slice(&port.to_be_bytes());
    v
}

fn name(n: &str, port: u16) -> Vec<u8> {
    let mut v = vec![3, n.len() as u8];
    v.extend_from_slice(n.as_bytes());
    v.extend_from_slice(&port.to_be_bytes());
    v
}

fn get(mut s: TcpStream, path: &str) -> String {
    s.write_all(format!("GET {path} HTTP/1.1\r\nHost: t\r\n\r\n").as_bytes()).unwrap();
    let mut out = String::new();
    s.read_to_string(&mut out).unwrap();
    out
}

#[test]
fn pages_dns_and_forwarding_go_through_the_tunnel() {
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    let hs = e.wait("handshake", 10);
    assert_eq!(hs["first"], true);

    // The test peer's web server sees the tunnel address, not 127.0.0.1.
    let body = get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip");
    assert!(body.contains("\"ip\":\"10.77.0.2\""), "{body}");

    // Names are resolved by the peer's DNS server, inside the tunnel.
    let body = get(socks(proxy, &name("whoami.vpn.test", 80)).unwrap(), "/dns-log");
    assert!(body.contains("whoami.vpn.test"), "{body}");
    assert_eq!(socks(proxy, &name("gone.nx.vpn.test", 80)).err(), Some(4), "NXDOMAIN -> host unreachable");

    // A local web server reached only through the tunnel (198.18.x.y / TEST-NET addresses are not routable here).
    let local = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = local.local_addr().unwrap().port();
    std::thread::spawn(move || {
        for s in local.incoming().take(2) {
            let mut s = s.unwrap();
            let mut buf = [0u8; 1024];
            let _ = s.read(&mut buf);
            s.write_all(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello").unwrap();
        }
    });
    let body = get(socks(proxy, &ip4([203, 0, 113, 9], port)).unwrap(), "/");
    assert!(body.ends_with("hello"), "{body}");
    let body = get(socks(proxy, &name("site.example", port)).unwrap(), "/");
    assert!(body.ends_with("hello"), "{body}");

    // Never outside the tunnel: loopback, unspecified and v6 (no v6 address in this config) are refused.
    assert_eq!(socks(proxy, &ip4([127, 0, 0, 1], port)).err(), Some(2));
    assert_eq!(socks(proxy, &ip4([0, 0, 0, 0], 80)).err(), Some(2));
    let mut v6 = vec![4];
    v6.extend_from_slice(&"2001:db8::1".parse::<std::net::Ipv6Addr>().unwrap().octets());
    v6.extend_from_slice(&80u16.to_be_bytes());
    assert_eq!(socks(proxy, &v6).err(), Some(2));
    assert_eq!(socks(proxy, &name("localhost", 80)).err(), Some(4));

    // A closed port in the tunnel: refused, not hanging.
    let t = Instant::now();
    assert!(socks(proxy, &ip4([10, 77, 0, 1], 81)).is_err());
    assert!(t.elapsed() < Duration::from_secs(5));

    // Big transfer, byte count checked.
    let mut s = socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap();
    s.write_all(b"GET /bytes?n=20000000 HTTP/1.1\r\nHost: t\r\n\r\n").unwrap();
    let mut all = Vec::new();
    s.read_to_end(&mut all).unwrap();
    let body_at = all.windows(4).position(|w| w == b"\r\n\r\n").unwrap() + 4;
    assert_eq!(all.len() - body_at, 20_000_000);

    // Echo both ways, 5 MB.
    let mut s = socks(proxy, &ip4([10, 77, 0, 1], 7)).unwrap();
    let data: Vec<u8> = (0..5_000_000u32).map(|i| (i * 7 % 251) as u8).collect();
    let d2 = data.clone();
    let mut w = s.try_clone().unwrap();
    let writer = std::thread::spawn(move || {
        w.write_all(&d2).unwrap();
        w.shutdown(std::net::Shutdown::Write).unwrap();
    });
    let mut back = Vec::new();
    s.read_to_end(&mut back).unwrap();
    writer.join().unwrap();
    assert!(back == data, "echo mismatch ({} bytes back)", back.len());

    e.send(json!({"cmd": "stats", "id": "s"}));
    let st = e.wait("stats", 5);
    assert_eq!(st["state"], "up");
    assert!(st["rx"].as_u64().unwrap() > 20_000_000);
    assert!(st["dns_queries"].as_u64().unwrap() >= 2);

    e.send(json!({"cmd": "down", "id": 9}));
    let d = e.wait("down", 5);
    assert_eq!(d["reason"], "requested");
    assert!(TcpStream::connect_timeout(&proxy, Duration::from_secs(1)).is_err(), "listener closed after down");
}

#[test]
fn kill_switch_while_the_tunnel_is_dead_and_recovery() {
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    assert!(get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));

    peer.control.send(Control::Pause).unwrap();
    e.send(json!({"cmd": "network_changed", "id": 2}));
    e.wait("pong", 5);
    let d = e.wait("down", 20);
    assert_eq!(d["reason"], "no_handshake");
    // Fails at once, and never reaches anything outside the tunnel.
    let t = Instant::now();
    assert_eq!(socks(proxy, &ip4([10, 77, 0, 1], 80)).err(), Some(1));
    assert!(t.elapsed() < Duration::from_secs(2));

    peer.control.send(Control::Resume).unwrap();
    let hs = e.wait("handshake", 20);
    assert_eq!(hs["first"], false);
    assert!(get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));
}

#[test]
fn open_connections_survive_a_network_change() {
    // network_changed: new UDP socket (new local port, like a new Wi-Fi), new handshake; the server roams to it.
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    let mut s = socks(proxy, &ip4([10, 77, 0, 1], 7)).unwrap();
    let mut buf = [0u8; 5];
    s.write_all(b"hello").unwrap();
    s.read_exact(&mut buf).unwrap();
    assert_eq!(&buf, b"hello");
    for round in 0..3 {
        e.send(json!({"cmd": "network_changed", "id": round}));
        e.wait("pong", 5);
        let t = Instant::now();
        s.write_all(b"again").unwrap();
        s.read_exact(&mut buf).unwrap();
        assert_eq!(&buf, b"again");
        assert!(t.elapsed() < Duration::from_secs(3), "took {:?}", t.elapsed());
    }
    // New connections work too.
    assert!(get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));
}

#[test]
fn a_dead_server_is_noticed_without_a_network_change() {
    // The server stops answering while the network stays the same (no network_changed): a request into the tunnel
    // must lead to a handshake and to `down` within 15 s, not at the next rekey (2 min).
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    assert!(get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));

    peer.control.send(Control::Pause).unwrap();
    std::thread::sleep(Duration::from_millis(300)); // The peer applies it within 50 ms.
    let t = Instant::now();
    let request = std::thread::spawn(move || socks(proxy, &ip4([10, 77, 0, 1], 80)).err());
    let d = e.wait("down", 15);
    assert_eq!(d["reason"], "no_handshake");
    let took = t.elapsed();
    assert!(took < Duration::from_secs(15), "down after {took:?}");
    assert!(request.join().unwrap().is_some(), "the request into the dead tunnel failed");
    // Down: new requests fail at once.
    let t = Instant::now();
    assert_eq!(socks(proxy, &ip4([10, 77, 0, 1], 80)).err(), Some(1));
    assert!(t.elapsed() < Duration::from_secs(2));

    peer.control.send(Control::Resume).unwrap();
    let hs = e.wait("handshake", 20);
    assert_eq!(hs["first"], false);
    assert!(get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));
    eprintln!("dead server noticed after {took:?}");
}

#[test]
fn switching_location_keeps_the_proxy_port() {
    let a = testpeer::start(Options::default()).unwrap();
    let b = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let p1 = e.up(&a.client_config);
    e.wait("handshake", 10);
    let p2 = e.up(&b.client_config);
    assert_eq!(p1, p2);
    e.wait("handshake", 10);
    assert!(get(socks(p2, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip").contains("10.77.0.2"));
    // b saw the connection, a did not after the switch.
    let mut saw_b = false;
    while let Ok(ev) = b.events.try_recv() {
        saw_b |= ev.contains("\"conn\"");
    }
    assert!(saw_b);
}

#[test]
fn bad_configs_are_errors_without_secrets() {
    let mut e = Engine::start();
    let secret = "c2VjcmV0c2VjcmV0c2VjcmV0c2VjcmV0c2VjcmV0MTI=";
    e.send(json!({"cmd": "up", "id": 5, "config": {"private_key": secret, "address": [], "dns": [],
        "peer": {"public_key": secret, "endpoint": "127.0.0.1:1", "allowed_ips": ["0.0.0.0/0"]}}}));
    let err = e.wait("error", 5);
    assert_eq!(err["id"], 5);
    assert_eq!(err["code"], "bad_config");
    assert!(!err.to_string().contains(secret));
    e.send(json!({"cmd": "warp"}));
    assert_eq!(e.wait("error", 5)["code"], "bad_command");
    e.send(json!({"cmd": "ping", "id": 6}));
    assert_eq!(e.wait("pong", 5)["id"], 6);
}

#[test]
fn other_processes_may_not_use_the_proxy() {
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    // A different program (a sibling of the engine, but not Veyra's executable) tries to use the proxy.
    let out = output(Command::new(env!("CARGO_BIN_EXE_veyra-vpn-testpeer")).args(["probe", &proxy.to_string()]));
    let text = String::from_utf8_lossy(&out.stdout);
    assert!(text.contains("refused"), "probe output: {text}");
    let r = e.wait("client_rejected", 5);
    assert!(r["count"].as_u64().unwrap() >= 1);
    // This process (the engine's parent) still may.
    assert!(socks(proxy, &ip4([10, 77, 0, 1], 80)).is_ok());
}

/// Repeated bidirectional transfers (catches stalls): cargo test --release --features test-peer -- --ignored
#[test]
#[ignore]
fn echo_stress() {
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    for round in 0..15 {
        let t = Instant::now();
        let mut s = socks(proxy, &ip4([10, 77, 0, 1], 7)).unwrap();
        s.set_read_timeout(Some(Duration::from_secs(60))).unwrap();
        let data: Vec<u8> = (0..5_000_000u32).map(|i| (i * 7 % 251) as u8).collect();
        let d2 = data.clone();
        let mut w = s.try_clone().unwrap();
        let writer = std::thread::spawn(move || {
            w.write_all(&d2).unwrap();
            w.shutdown(std::net::Shutdown::Write).unwrap();
        });
        let mut back = Vec::new();
        let r = s.read_to_end(&mut back);
        e.send(json!({"cmd": "stats"}));
        let st = e.wait("stats", 5);
        eprintln!("round {round}: {:?} {} bytes in {:?}; {st}", r.as_ref().err(), back.len(), t.elapsed());
        r.unwrap();
        writer.join().unwrap();
        assert!(back == data);
    }
}

/// Chromium's network service is a child process of the browser running the same executable (Windows) or a helper
/// inside the same app bundle (macOS): such a child may use the proxy. Here the test process (the engine's parent)
/// starts itself again as that child.
#[test]
fn children_of_the_browser_process_may_use_the_proxy() {
    let peer = testpeer::start(Options::default()).unwrap();
    let mut e = Engine::start();
    let proxy = e.up(&peer.client_config);
    e.wait("handshake", 10);
    let out = output(
        Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "child_client", "--ignored", "--nocapture", "--test-threads", "1"])
            .env("VEYRA_VPN_TEST_PROXY", proxy.to_string()),
    );
    let text = String::from_utf8_lossy(&out.stdout);
    assert!(text.contains("CHILD_OK 10.77.0.2"), "{text}");
}

#[test]
#[ignore]
fn child_client() {
    let Ok(p) = std::env::var("VEYRA_VPN_TEST_PROXY") else { return };
    let proxy: SocketAddr = p.parse().unwrap();
    let body = get(socks(proxy, &ip4([10, 77, 0, 1], 80)).unwrap(), "/ip");
    println!("CHILD_OK {}", if body.contains("10.77.0.2") { "10.77.0.2" } else { "?" });
}

fn process_alive(pid: u32) -> bool {
    if cfg!(windows) {
        let out = output(Command::new("tasklist").args(["/FI", &format!("PID eq {pid}"), "/NH"]));
        String::from_utf8_lossy(&out.stdout).contains("veyra-vpn")
    } else {
        output(Command::new("kill").args(["-0", &pid.to_string()])).status.success()
    }
}

/// No orphans even when stdin stays open: the engine watches the process that started it. Here a helper process
/// starts the engine with the test's own pipe as its stdin, then is killed; the pipe stays open, the engine must go.
#[test]
fn the_engine_exits_when_its_parent_dies() {
    let mut helper = spawn(
        Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "engine_parent", "--ignored", "--nocapture", "--test-threads", "1"])
            .env("VEYRA_VPN_TEST_PARENT", "1")
            .stdin(Stdio::piped())
            .stdout(Stdio::piped()),
    );
    let mut lines = BufReader::new(helper.stdout.take().unwrap()).lines();
    let pid: u32 = loop {
        let l = lines.next().expect("helper ended").unwrap();
        // libtest may print "test engine_parent ... " in front of it on the same line.
        if let Some(i) = l.find("ENGINE_PID ") {
            break l[i + 11..].trim().parse().unwrap();
        }
    };
    std::thread::sleep(Duration::from_millis(300));
    assert!(process_alive(pid));
    helper.kill().unwrap();
    helper.wait().unwrap();
    let t = Instant::now();
    while process_alive(pid) {
        assert!(t.elapsed() < Duration::from_secs(5), "engine {pid} outlived its parent");
        std::thread::sleep(Duration::from_millis(100));
    }
    drop(helper.stdin.take()); // The pipe stayed open until here.
}

#[test]
#[ignore]
fn engine_parent() {
    if std::env::var_os("VEYRA_VPN_TEST_PARENT").is_none() {
        return;
    }
    let c = Command::new(env!("CARGO_BIN_EXE_veyra-vpn"))
        .stdin(Stdio::inherit())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .unwrap();
    println!("ENGINE_PID {}", c.id());
    std::io::stdout().flush().unwrap();
    std::thread::sleep(Duration::from_secs(60));
}
