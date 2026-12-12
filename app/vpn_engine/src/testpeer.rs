//! Test-only WireGuard peer ("the VPN server") for unit tests, e2e and the benchmark. Built only with the
//! `test-peer` feature (CMake: VEYRA_TEST_HOOKS); never packaged.
//!
//! It answers WireGuard on 127.0.0.1, terminates the tunnel's TCP with its own smoltcp stack (any destination
//! address) and serves, at its tunnel address 10.77.0.1 (fd77::1 with --v6):
//!   * DNS on port 53: `*.vpn.test` -> 10.77.0.1; `*.nx.vpn.test` -> NXDOMAIN; other names: see Forward.
//!   * HTTP on port 80: `/ip` -> {"ip": <client tunnel address>, ...}, `/dns-log`, `/bytes?n=N`, `/` (a page).
//!   * echo on 7, discard on 9, chargen on 19 (benchmark).
//! Connections to other destinations follow Forward:
//!   * Loopback (default): to 127.0.0.1:<same port> on this machine (names resolve to 198.18.x.y), so an e2e can
//!     serve pages on localhost and reach them only through the tunnel;
//!   * Real: to the real destination through this machine's network (names resolved by the system): a mini exit;
//!   * None: refused.

use std::cell::RefCell;
use std::collections::{HashSet, VecDeque};
use std::future::poll_fn;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};
use std::rc::Rc;
use std::task::Poll;
use std::time::{Duration, Instant};

use base64::Engine as _;
use serde_json::json;
use smoltcp::iface::SocketHandle;
use smoltcp::socket::{tcp, udp};
use smoltcp::wire::{IpAddress, IpListenEndpoint};

use crate::config::Cidr;
use crate::dns;
use crate::stack::{self, Hooks, Link, Net, NetShared, WgDevice};

pub const SERVER_V4: Ipv4Addr = Ipv4Addr::new(10, 77, 0, 1);
pub const CLIENT_V4: Ipv4Addr = Ipv4Addr::new(10, 77, 0, 2);
pub const SERVER_V6: Ipv6Addr = Ipv6Addr::new(0xfd77, 0, 0, 0, 0, 0, 0, 1);
pub const CLIENT_V6: Ipv6Addr = Ipv6Addr::new(0xfd77, 0, 0, 0, 0, 0, 0, 2);

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Forward {
    Loopback,
    Real,
    None,
}

#[derive(Clone, Debug)]
pub struct Options {
    pub listen: SocketAddr,
    pub v6: bool,
    pub forward: Forward,
    pub mtu: u16,
}

impl Default for Options {
    fn default() -> Self {
        Options { listen: "127.0.0.1:0".parse().unwrap(), v6: false, forward: Forward::Loopback, mtu: 1420 }
    }
}

pub enum Control {
    Pause,
    Resume,
    Quit,
}

/// A running test peer (on its own thread).
pub struct Peer {
    pub endpoint: SocketAddr,
    /// The `config` object of an engine `up` command for this peer.
    pub client_config: serde_json::Value,
    /// The same as a WireGuard .conf file.
    pub conf: String,
    pub control: std::sync::mpsc::Sender<Control>,
    pub events: std::sync::mpsc::Receiver<String>,
    thread: Option<std::thread::JoinHandle<()>>,
}

impl Drop for Peer {
    fn drop(&mut self) {
        let _ = self.control.send(Control::Quit);
        if let Some(t) = self.thread.take() {
            let _ = t.join();
        }
    }
}

fn random_key() -> [u8; 32] {
    let mut k = [0u8; 32];
    rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut k);
    k
}

fn b64(k: &[u8]) -> String {
    base64::engine::general_purpose::STANDARD.encode(k)
}

/// Starts a peer with fresh keys.
pub fn start(opts: Options) -> std::io::Result<Peer> {
    let server_secret = x25519_dalek::StaticSecret::from(random_key());
    let client_secret = x25519_dalek::StaticSecret::from(random_key());
    let server_public = x25519_dalek::PublicKey::from(&server_secret);
    let client_public = x25519_dalek::PublicKey::from(&client_secret);

    // Bound here and handed to the peer's thread as it is: releasing the port and binding it again there let a test
    // running in parallel take it in between ("address already in use").
    let std_udp = stack::udp_socket_std(opts.listen, None)?;
    let endpoint = std_udp.local_addr()?;
    let mut address = vec![format!("{CLIENT_V4}/32")];
    let mut allowed = vec!["0.0.0.0/0".to_string()];
    let mut dns_servers = vec![SERVER_V4.to_string()];
    if opts.v6 {
        address.push(format!("{CLIENT_V6}/128"));
        allowed.push("::/0".into());
        dns_servers.push(SERVER_V6.to_string());
    }
    let client_config = json!({
        "private_key": b64(client_secret.as_bytes()),
        "address": address,
        "dns": dns_servers,
        "mtu": opts.mtu,
        "peer": {
            "public_key": b64(server_public.as_bytes()),
            "endpoint": endpoint.to_string(),
            "allowed_ips": allowed,
        }
    });
    let conf = format!(
        "# Veyra VPN test peer (test builds only)\n[Interface]\nPrivateKey = {}\nAddress = {}\nDNS = {}\nMTU = {}\n\n[Peer]\nPublicKey = {}\nAllowedIPs = {}\nEndpoint = {}\n",
        b64(client_secret.as_bytes()),
        address.join(", "),
        dns_servers.join(", "),
        opts.mtu,
        b64(server_public.as_bytes()),
        allowed.join(", "),
        endpoint
    );

    let (ctl_tx, ctl_rx) = std::sync::mpsc::channel();
    let (ev_tx, ev_rx) = std::sync::mpsc::channel();
    let (ready_tx, ready_rx) = std::sync::mpsc::channel();
    let thread = std::thread::Builder::new().name("testpeer".into()).spawn(move || {
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
        let local = tokio::task::LocalSet::new();
        local.block_on(&rt, async move {
            let udp = match tokio::net::UdpSocket::from_std(std_udp) {
                Ok(u) => u,
                Err(e) => {
                    let _ = ready_tx.send(Err(e));
                    return;
                }
            };
            let _ = ready_tx.send(Ok(()));
            serve(opts, udp, server_secret, client_public, ctl_rx, ev_tx).await;
        });
    })?;
    ready_rx.recv().map_err(|_| std::io::Error::other("test peer thread died"))??;
    Ok(Peer { endpoint, client_config, conf, control: ctl_tx, events: ev_rx, thread: Some(thread) })
}

struct ServerHooks {
    flows: Rc<RefCell<HashSet<(SocketAddr, SocketAddr)>>>,
    new_flows: Rc<RefCell<Vec<(SocketHandle, SocketAddr, SocketAddr)>>>,
    ev: std::sync::mpsc::Sender<String>,
    last_handshake: Option<Instant>,
    flow_wake: Rc<tokio::sync::Notify>,
    forward: Forward,
}

impl Hooks for ServerHooks {
    fn before_poll(&mut self, net: &mut Net) {
        let Some(syns) = net.dev.syns.as_mut() else { return };
        if syns.is_empty() {
            return;
        }
        let syns = std::mem::take(syns);
        for (dst, src) in syns {
            // Closed ports of our own address (and everything when not forwarding) get smoltcp's RST.
            let ours = dst.ip() == IpAddr::V4(SERVER_V4) || dst.ip() == IpAddr::V6(SERVER_V6);
            if (ours && ![7, 9, 19, 80].contains(&dst.port())) || (!ours && self.forward == Forward::None) {
                continue;
            }
            if !self.flows.borrow_mut().insert((dst, src)) {
                continue; // A retransmitted SYN of a flow we already listen for.
            }
            let mut s = Net::new_tcp_socket();
            if s.listen(IpListenEndpoint { addr: Some(IpAddress::from(dst.ip())), port: dst.port() }).is_err() {
                self.flows.borrow_mut().remove(&(dst, src));
                continue;
            }
            let h = net.sockets.add(s);
            self.new_flows.borrow_mut().push((h, dst, src));
            self.flow_wake.notify_one();
        }
    }

    fn on_tick(&mut self, net: &mut Net) {
        if let (Some(d), ..) = net.dev.tunn.stats() {
            let at = Instant::now().checked_sub(d).unwrap_or_else(Instant::now);
            if self.last_handshake.is_none_or(|p| at > p + Duration::from_millis(500)) {
                self.last_handshake = Some(at);
                let _ = self.ev.send(json!({"ev": "peer_handshake"}).to_string());
            }
        }
    }
}

struct Shared {
    ns: Rc<NetShared>,
    opts: Options,
    ev: std::sync::mpsc::Sender<String>,
    dns_log: RefCell<VecDeque<String>>,
    flows: Rc<RefCell<HashSet<(SocketAddr, SocketAddr)>>>,
}

async fn serve(
    opts: Options,
    udp: tokio::net::UdpSocket,
    server_secret: x25519_dalek::StaticSecret,
    client_public: x25519_dalek::PublicKey,
    ctl: std::sync::mpsc::Receiver<Control>,
    ev: std::sync::mpsc::Sender<String>,
) {
    let tunn = boringtun::noise::Tunn::new(server_secret, client_public, None, None, 1, None);
    let link = Link { udp: Some(Rc::new(udp)), peer: None, connected: false, paused: false };
    let mut allowed = vec![Cidr { addr: IpAddr::V4(CLIENT_V4), prefix: 32 }];
    let mut addrs = vec![IpAddr::V4(SERVER_V4)];
    if opts.v6 {
        allowed.push(Cidr { addr: IpAddr::V6(CLIENT_V6), prefix: 128 });
        addrs.push(IpAddr::V6(SERVER_V6));
    }
    let mut dev = WgDevice::new(tunn, link, allowed, opts.mtu as usize);
    dev.syns = Some(Vec::new());
    let mut net = Net::new(dev, &addrs, true);
    let mut dns_sock = udp::Socket::new(
        udp::PacketBuffer::new(vec![udp::PacketMetadata::EMPTY; 256], vec![0u8; 256 * 1024]),
        udp::PacketBuffer::new(vec![udp::PacketMetadata::EMPTY; 256], vec![0u8; 256 * 1024]),
    );
    dns_sock.bind(53).unwrap();
    let dns_h = net.sockets.add(dns_sock);
    let ns = Rc::new(NetShared { net: RefCell::new(net), wake: tokio::sync::Notify::new() });

    let flows = Rc::new(RefCell::new(HashSet::new()));
    let new_flows = Rc::new(RefCell::new(Vec::new()));
    let shared = Rc::new(Shared { ns: ns.clone(), opts, ev: ev.clone(), dns_log: RefCell::new(VecDeque::new()), flows: flows.clone() });

    let flow_wake = Rc::new(tokio::sync::Notify::new());
    let mut hooks = ServerHooks { flows, new_flows: new_flows.clone(), ev: ev.clone(), last_handshake: None, flow_wake: flow_wake.clone(), forward: shared.opts.forward };
    let ns2 = ns.clone();
    tokio::task::spawn_local(async move { stack::drive(ns2, &mut hooks).await });
    tokio::task::spawn_local(dns_server(shared.clone(), dns_h));

    loop {
        // Control commands and new connections, checked often (the driver queues flows while polling).
        loop {
            match ctl.try_recv() {
                Ok(Control::Pause) => ns.net.borrow_mut().dev.link.paused = true,
                Ok(Control::Resume) => ns.net.borrow_mut().dev.link.paused = false,
                Ok(Control::Quit) | Err(std::sync::mpsc::TryRecvError::Disconnected) => return,
                Err(std::sync::mpsc::TryRecvError::Empty) => break,
            }
        }
        let fresh: Vec<_> = std::mem::take(&mut *new_flows.borrow_mut());
        for (h, dst, src) in fresh {
            tokio::task::spawn_local(handle_flow(shared.clone(), h, dst, src));
        }
        tokio::select! {
            _ = flow_wake.notified() => {}
            _ = tokio::time::sleep(Duration::from_millis(50)) => {}
        }
    }
}

async fn handle_flow(sh: Rc<Shared>, h: SocketHandle, dst: SocketAddr, src: SocketAddr) {
    let ns = &sh.ns;
    let ok = stack::tcp_established(ns, h, Duration::from_secs(10)).await.is_ok();
    if !ok {
        stack::tcp_abort(ns, h);
        ns.net.borrow_mut().retire(h);
        sh.flows.borrow_mut().remove(&(dst, src));
        return;
    }
    let ours = dst.ip() == IpAddr::V4(SERVER_V4) || dst.ip() == IpAddr::V6(SERVER_V6);
    let _ = sh.ev.send(json!({"ev": "conn", "dst": dst.to_string(), "src": src.to_string()}).to_string());
    if ours {
        match dst.port() {
            80 => http(&sh, h, src).await,
            7 => echo(&sh, h).await,
            9 => discard(&sh, h).await,
            19 => chargen(&sh, h).await,
            _ => stack::tcp_abort(ns, h),
        }
        stack::tcp_close(ns, h);
        ns.net.borrow_mut().retire(h);
    } else {
        let target = match sh.opts.forward {
            Forward::Loopback => Some(SocketAddr::from(([127, 0, 0, 1], dst.port()))),
            Forward::Real => Some(dst),
            Forward::None => None,
        };
        let stream = match target {
            Some(t) => tokio::time::timeout(Duration::from_secs(10), tokio::net::TcpStream::connect(t)).await.ok().and_then(|r| r.ok()),
            None => None,
        };
        match stream {
            Some(s) => {
                stack::relay(ns, h, s).await;
            }
            None => {
                stack::tcp_abort(ns, h);
                ns.net.borrow_mut().retire(h);
            }
        }
    }
    sh.flows.borrow_mut().remove(&(dst, src));
}

async fn echo(sh: &Shared, h: SocketHandle) {
    let mut buf = vec![0u8; 64 * 1024];
    loop {
        match stack::tcp_read(&sh.ns, h, &mut buf).await {
            Ok(0) | Err(_) => return,
            Ok(n) => {
                if stack::tcp_write_all(&sh.ns, h, &buf[..n]).await.is_err() {
                    return;
                }
            }
        }
    }
}

/// Reads until the end, then closes (the client times its upload until our close arrives).
async fn discard(sh: &Shared, h: SocketHandle) {
    loop {
        let r = poll_fn(|cx| {
            let mut n = sh.ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            if s.can_recv() {
                let k = s.recv(|b| (b.len(), b.len())).unwrap_or(0);
                return Poll::Ready(Some(k));
            }
            if !s.may_recv() {
                return Poll::Ready(None);
            }
            s.register_recv_waker(cx.waker());
            Poll::Pending
        })
        .await;
        match r {
            Some(_) => sh.ns.wake.notify_one(),
            None => return,
        }
    }
}

/// Sends data as fast as the tunnel takes it until the client goes away.
async fn chargen(sh: &Shared, h: SocketHandle) {
    loop {
        let r = poll_fn(|cx| {
            let mut n = sh.ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            if !s.may_send() || (s.state() == tcp::State::CloseWait) {
                return Poll::Ready(false);
            }
            if s.can_send() {
                let _ = s.send(|b| {
                    for (i, x) in b.iter_mut().enumerate() {
                        *x = b'a' + (i % 26) as u8;
                    }
                    (b.len(), ())
                });
                return Poll::Ready(true);
            }
            s.register_send_waker(cx.waker());
            Poll::Pending
        })
        .await;
        if !r {
            return;
        }
        sh.ns.wake.notify_one();
    }
}

async fn http(sh: &Shared, h: SocketHandle, src: SocketAddr) {
    let mut req = Vec::new();
    let mut buf = [0u8; 4096];
    while !req.windows(4).any(|w| w == b"\r\n\r\n") {
        match stack::tcp_read(&sh.ns, h, &mut buf).await {
            Ok(0) | Err(_) => return,
            Ok(n) => req.extend_from_slice(&buf[..n]),
        }
        if req.len() > 16 * 1024 {
            return;
        }
    }
    let line = String::from_utf8_lossy(&req).lines().next().unwrap_or("").to_string();
    let path = line.split_whitespace().nth(1).unwrap_or("/").to_string();
    let (status, ctype, body): (&str, &str, Vec<u8>) = if path == "/ip" {
        let b = json!({"ip": src.ip().to_string(), "port": src.port(), "via": "veyra-vpn-testpeer"}).to_string();
        ("200 OK", "application/json", b.into_bytes())
    } else if path == "/dns-log" {
        let names: Vec<String> = sh.dns_log.borrow().iter().cloned().collect();
        ("200 OK", "application/json", json!({ "names": names }).to_string().into_bytes())
    } else if let Some(n) = path.strip_prefix("/bytes?n=") {
        let n: usize = n.parse().unwrap_or(0).min(1 << 30);
        let head = format!("HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: {n}\r\nConnection: close\r\n\r\n");
        if stack::tcp_write_all(&sh.ns, h, head.as_bytes()).await.is_err() {
            return;
        }
        let chunk = vec![b'x'; 64 * 1024];
        let mut left = n;
        while left > 0 {
            let k = left.min(chunk.len());
            if stack::tcp_write_all(&sh.ns, h, &chunk[..k]).await.is_err() {
                return;
            }
            left -= k;
        }
        return;
    } else if path == "/" || path.starts_with("/?") {
        let b = format!(
            "<!doctype html><meta charset=utf-8><title>Veyra VPN test peer</title><h1>Veyra VPN test peer</h1><p id=ip>{}</p>",
            src.ip()
        );
        ("200 OK", "text/html; charset=utf-8", b.into_bytes())
    } else {
        ("404 Not Found", "text/plain", b"not found".to_vec())
    };
    let head = format!(
        "HTTP/1.1 {status}\r\nContent-Type: {ctype}\r\nContent-Length: {}\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        body.len()
    );
    let _ = stack::tcp_write_all(&sh.ns, h, head.as_bytes()).await;
    let _ = stack::tcp_write_all(&sh.ns, h, &body).await;
}

/// A stable fake address in 198.18.0.0/15 for a name (loopback forwarding ignores the address anyway).
fn synthetic_v4(name: &str) -> Ipv4Addr {
    let mut h: u32 = 2166136261;
    for b in name.bytes() {
        h = (h ^ u32::from(b)).wrapping_mul(16777619);
    }
    Ipv4Addr::new(198, 18 + ((h >> 16) & 1) as u8, ((h >> 8) & 0xFF) as u8, (h & 0xFF).max(1) as u8)
}

async fn dns_server(sh: Rc<Shared>, h: SocketHandle) {
    loop {
        let queries: Vec<(Vec<u8>, udp::UdpMetadata)> = poll_fn(|cx| {
            let mut n = sh.ns.net.borrow_mut();
            let s = n.sockets.get_mut::<udp::Socket>(h);
            if !s.can_recv() {
                s.register_recv_waker(cx.waker());
                return Poll::Pending;
            }
            let mut out = Vec::new();
            while let Ok((d, m)) = s.recv() {
                out.push((d.to_vec(), m));
            }
            Poll::Ready(out)
        })
        .await;
        for (data, meta) in queries {
            let Ok(q) = dns::parse_query(&data) else { continue };
            {
                let mut log = sh.dns_log.borrow_mut();
                log.push_back(q.name.clone());
                if log.len() > 200 {
                    log.pop_front();
                }
            }
            let _ = sh.ev.send(json!({"ev": "dns", "name": q.name, "qtype": q.qtype}).to_string());
            let (addrs, nx): (Vec<IpAddr>, bool) = if q.name == "nx.vpn.test" || q.name.ends_with(".nx.vpn.test") {
                (vec![], true)
            } else if q.name == "vpn.test" || q.name.ends_with(".vpn.test") {
                let mut a = vec![IpAddr::V4(SERVER_V4)];
                if sh.opts.v6 {
                    a.push(IpAddr::V6(SERVER_V6));
                }
                (a, false)
            } else {
                match sh.opts.forward {
                    Forward::Loopback => (vec![IpAddr::V4(synthetic_v4(&q.name))], false),
                    Forward::Real => {
                        let name = q.name.clone();
                        let r = tokio::task::spawn_blocking(move || {
                            use std::net::ToSocketAddrs;
                            (name.as_str(), 0).to_socket_addrs().map(|i| i.map(|s| s.ip()).collect::<Vec<_>>())
                        })
                        .await;
                        match r {
                            Ok(Ok(a)) if !a.is_empty() => (a, false),
                            _ => (vec![], true),
                        }
                    }
                    Forward::None => (vec![], true),
                }
            };
            let resp = dns::build_response(&q, &addrs, 60, nx);
            let mut n = sh.ns.net.borrow_mut();
            let s = n.sockets.get_mut::<udp::Socket>(h);
            let mut m = udp::UdpMetadata::from(meta.endpoint);
            m.local_address = meta.local_address;
            let _ = s.send_slice(&resp, m);
            drop(n);
            sh.ns.wake.notify_one();
        }
    }
}
