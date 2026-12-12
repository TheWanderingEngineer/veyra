//! The engine: control commands in, events out, one tunnel at a time, one SOCKS5 listener on 127.0.0.1.
//!
//! Kill switch: the engine never opens a connection outside the tunnel. A SOCKS request that cannot be served
//! through the tunnel fails; while the tunnel is down (no handshake) requests fail at once.

use std::cell::{Cell, RefCell};
use std::net::{IpAddr, SocketAddr};
use std::rc::Rc;
use std::time::{Duration, Instant, SystemTime};

use serde_json::Value;
use tokio::net::{TcpListener, TcpStream};
use tokio::sync::mpsc::UnboundedReceiver;
use tokio::task::JoinSet;
use zeroize::Zeroizing;

use crate::config::{Endpoint, TunnelConfig};
use crate::dns::DnsError;
use crate::peercheck::PeerGuard;
use crate::protocol::{self, Command, Stats};
use crate::resolver::Resolver;
use crate::socks::{self, rep, Target};
use crate::stack::{self, ConnectError, Hooks, Link, Net, NetShared, WgDevice};

/// A tunnel without a completed handshake for this long is reported `down` (and requests fail fast).
const DOWN_AFTER: Duration = Duration::from_secs(10);
/// Requests without any answer from the server for this long start a handshake (WireGuard's REKEY_TIMEOUT).
const NO_ANSWER_HANDSHAKE: Duration = Duration::from_secs(5);
/// Most simultaneous proxied connections.
const MAX_CONNS: usize = 2048;
const SOCKS_HANDSHAKE_TIMEOUT: Duration = Duration::from_secs(10);
const CONNECT_TIMEOUT: Duration = Duration::from_secs(10);

/// Where events go (a writer thread prints them, one per line).
#[derive(Clone)]
pub struct EventSink(std::sync::mpsc::Sender<String>);

impl EventSink {
    pub fn new(tx: std::sync::mpsc::Sender<String>) -> EventSink {
        EventSink(tx)
    }
    pub fn send(&self, line: String) {
        let _ = self.0.send(line);
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum State {
    Connecting,
    Up,
    Down,
}

/// State shared by the tunnel's driver hooks and the engine.
struct Status {
    state: Cell<State>,
    last_handshake: Cell<Option<Instant>>,
    rtt: Cell<Option<u32>>,
    want_rebind: Cell<bool>,
}

struct ClientHooks {
    status: Rc<Status>,
    ev: EventSink,
    last_retry: Instant,
    last_wall: SystemTime,
    last_mono: Instant,
}

impl Hooks for ClientHooks {
    fn on_tick(&mut self, net: &mut Net) {
        let now = Instant::now();
        // Woke from sleep: wall time moved much more than monotonic time (macOS' monotonic clock stops in sleep).
        let wall = SystemTime::now();
        let dw = wall.duration_since(self.last_wall).unwrap_or_default();
        let dm = now.duration_since(self.last_mono);
        if dw > dm + Duration::from_secs(20) || dm > Duration::from_secs(20) {
            self.status.want_rebind.set(true);
        }
        self.last_wall = wall;
        self.last_mono = now;

        let (since, _tx, _rx, _loss, rtt) = net.dev.tunn.stats();
        if let Some(d) = since {
            let at = now.checked_sub(d).unwrap_or(now);
            let newer = match self.status.last_handshake.get() {
                None => true,
                Some(prev) => at > prev + Duration::from_millis(500),
            };
            if newer {
                let first = self.status.last_handshake.get().is_none();
                self.status.last_handshake.set(Some(at));
                self.status.rtt.set(rtt);
                self.status.state.set(State::Up);
                net.dev.counters.handshake_pending_since = None;
                self.ev.send(protocol::ev_handshake(rtt, first));
            }
        }
        // Requests sent, nothing at all back for 5 s (WireGuard's REKEY_TIMEOUT): the server may be gone. Ask for a
        // handshake now instead of waiting for BoringTun (15 s) or the next rekey (2 min); an idle tunnel sends nothing.
        let unanswered = net.dev.counters.unanswered_since;
        if let Some(u) = unanswered {
            if now.duration_since(u) >= NO_ANSWER_HANDSHAKE && net.dev.counters.handshake_pending_since.is_none() {
                self.last_retry = now;
                net.dev.force_handshake();
            }
        }
        if let Some(t) = net.dev.counters.handshake_pending_since {
            let waited = now.duration_since(t);
            // Down once a handshake is outstanding and nothing has come back for 10 s (counted from the first
            // unanswered request, so a dead server shows within ~10 s of the browser using the tunnel).
            let silent = now.duration_since(unanswered.map_or(t, |u| u.min(t)));
            if silent > DOWN_AFTER && self.status.state.get() != State::Down {
                self.status.state.set(State::Down);
                self.ev.send(protocol::ev_down(&None, "no_handshake"));
            }
            // BoringTun retries for 90 s on its own while it has data queued; keep trying for as long as we are on.
            let every = if waited < Duration::from_secs(60) { Duration::from_secs(5) } else { Duration::from_secs(15) };
            if waited >= every && now.duration_since(self.last_retry) >= every {
                self.last_retry = now;
                net.dev.force_handshake();
            }
        }
    }
}

struct ConnCounters {
    open: Cell<usize>,
    connects: Cell<u64>,
    failures: Cell<u64>,
}

struct Tunnel {
    ns: Rc<NetShared>,
    cfg: TunnelConfig,
    status: Rc<Status>,
    resolver: Rc<Resolver>,
    tasks: RefCell<JoinSet<()>>,
    counters: ConnCounters,
}

impl Tunnel {
    fn spawn<F: std::future::Future<Output = ()> + 'static>(&self, f: F) {
        self.tasks.borrow_mut().spawn_local(f);
    }

    fn stats(&self) -> Stats {
        let n = self.ns.net.borrow();
        let (_since, tx, rx, _loss, _rtt) = n.dev.tunn.stats();
        Stats {
            state: match self.status.state.get() {
                State::Connecting => "connecting",
                State::Up => "up",
                State::Down => "down",
            },
            rx: rx as u64,
            tx: tx as u64,
            last_handshake_s: self.status.last_handshake.get().map(|t| t.elapsed().as_secs()),
            rtt_ms: self.status.rtt.get(),
            conns: self.counters.open.get(),
            connects: self.counters.connects.get(),
            connect_failures: self.counters.failures.get(),
            dns_queries: self.resolver.queries.get(),
            rejected_clients: 0,
        }
    }

    /// Our tunnel address for a destination of this family.
    fn local_for(&self, ip: IpAddr) -> Option<IpAddr> {
        match ip {
            IpAddr::V4(_) => self.cfg.addr_v4.map(IpAddr::V4),
            IpAddr::V6(_) => self.cfg.addr_v6.map(IpAddr::V6),
        }
    }
}

async fn resolve_endpoint(ep: &Endpoint) -> Result<SocketAddr, String> {
    match ep {
        Endpoint::Ip(sa) => Ok(*sa),
        Endpoint::Host(h, port) => {
            let target = format!("{h}:{port}");
            let r = tokio::task::spawn_blocking(move || {
                use std::net::ToSocketAddrs;
                target.to_socket_addrs().map(|i| i.collect::<Vec<_>>())
            })
            .await
            .map_err(|_| "resolver task failed".to_string())?
            .map_err(|e| format!("cannot resolve the endpoint: {e}"))?;
            r.iter().find(|a| a.is_ipv4()).or(r.first()).copied().ok_or_else(|| "the endpoint has no address".into())
        }
    }
}

fn bind_addr_for(peer: SocketAddr) -> SocketAddr {
    if peer.is_ipv4() {
        "0.0.0.0:0".parse().unwrap()
    } else {
        "[::]:0".parse().unwrap()
    }
}

async fn build_tunnel(cfg: TunnelConfig, ev: &EventSink) -> Result<Rc<Tunnel>, (&'static str, String)> {
    let peer = resolve_endpoint(&cfg.endpoint).await.map_err(|e| ("endpoint", e))?;
    let udp = stack::udp_socket(bind_addr_for(peer), Some(peer)).map_err(|e| ("socket", e.to_string()))?;

    let secret = x25519_dalek::StaticSecret::from(cfg.private_key.0);
    let public = x25519_dalek::PublicKey::from(cfg.peer_public_key.0);
    let psk = cfg.preshared_key.as_ref().map(|k| k.0);
    let mut idx = [0u8; 4];
    rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut idx);
    let index = u32::from_ne_bytes(idx) >> 8; // BoringTun shifts it left by 8.
    let tunn = boringtun::noise::Tunn::new(secret, public, psk, cfg.keepalive, index, None);

    let link = Link { udp: Some(Rc::new(udp)), peer: Some(peer), connected: true, paused: false };
    let dev = WgDevice::new(tunn, link, cfg.allowed_ips.clone(), cfg.mtu as usize);
    let addrs: Vec<IpAddr> =
        cfg.addr_v4.map(IpAddr::V4).into_iter().chain(cfg.addr_v6.map(IpAddr::V6)).collect();
    let mut net = Net::new(dev, &addrs, false);
    let resolver = Rc::new(Resolver::new(&mut net, cfg.dns.clone(), cfg.addr_v4.is_some(), cfg.addr_v6.is_some()));
    net.dev.force_handshake();

    let status = Rc::new(Status {
        state: Cell::new(State::Connecting),
        last_handshake: Cell::new(None),
        rtt: Cell::new(None),
        want_rebind: Cell::new(false),
    });
    let ns = Rc::new(NetShared { net: RefCell::new(net), wake: tokio::sync::Notify::new() });
    let t = Rc::new(Tunnel {
        ns: ns.clone(),
        cfg,
        status: status.clone(),
        resolver: resolver.clone(),
        tasks: RefCell::new(JoinSet::new()),
        counters: ConnCounters { open: Cell::new(0), connects: Cell::new(0), failures: Cell::new(0) },
    });
    let mut hooks = ClientHooks {
        status,
        ev: ev.clone(),
        last_retry: Instant::now(),
        last_wall: SystemTime::now(),
        last_mono: Instant::now(),
    };
    let ns2 = ns.clone();
    t.spawn(async move { stack::drive(ns2, &mut hooks).await });
    t.spawn(resolver.receive_loop(ns));
    Ok(t)
}

/// New UDP socket (new source port, possibly a new interface), endpoint resolved again, handshake now.
async fn rebind(t: &Tunnel) {
    let peer = match resolve_endpoint(&t.cfg.endpoint).await {
        Ok(p) => p,
        Err(_) => match t.ns.net.borrow().dev.link.peer {
            Some(p) => p,
            None => return,
        },
    };
    let Ok(udp) = stack::udp_socket(bind_addr_for(peer), Some(peer)) else { return };
    {
        let mut n = t.ns.net.borrow_mut();
        n.dev.link.udp = Some(Rc::new(udp));
        n.dev.link.peer = Some(peer);
        n.dev.counters.handshake_pending_since = None;
        n.dev.force_handshake();
    }
    t.ns.wake.notify_one();
}

struct Rejections {
    count: Cell<u64>,
    last_event: Cell<Option<Instant>>,
}

/// Keeps the open-connection count right however the task ends.
struct OpenConn<'a>(&'a ConnCounters);

impl Drop for OpenConn<'_> {
    fn drop(&mut self) {
        self.0.open.set(self.0.open.get() - 1);
    }
}

async fn serve_client(
    t: Rc<Tunnel>,
    mut stream: TcpStream,
    client: SocketAddr,
    server: SocketAddr,
    guard: Rc<PeerGuard>,
    rejections: Rc<Rejections>,
    ev: EventSink,
) {
    if let Err(r) = guard.check(client, server) {
        let n = rejections.count.get() + 1;
        rejections.count.set(n);
        let quiet = rejections.last_event.get().is_some_and(|t| t.elapsed() < Duration::from_secs(10));
        if !quiet {
            rejections.last_event.set(Some(Instant::now()));
            ev.send(protocol::ev_rejected(&r.0, n));
        }
        let _ = socket2::SockRef::from(&stream).set_linger(Some(Duration::ZERO));
        return;
    }
    if t.counters.open.get() >= MAX_CONNS {
        return;
    }
    t.counters.open.set(t.counters.open.get() + 1);
    let _open = OpenConn(&t.counters);

    let target = match tokio::time::timeout(SOCKS_HANDSHAKE_TIMEOUT, socks::accept(&mut stream)).await {
        Ok(Ok(target)) => target,
        _ => return,
    };
    if t.status.state.get() == State::Down {
        let _ = socks::reply(&mut stream, rep::GENERAL_FAILURE).await;
        return;
    }
    let candidates: Vec<SocketAddr> = match target {
        Target::Ip(sa) => vec![sa],
        Target::Name(name, port) => match t.resolver.resolve(&t.ns, &name).await {
            Ok(ips) => ips.into_iter().map(|ip| SocketAddr::new(ip, port)).collect(),
            Err(e) => {
                let code = match e {
                    DnsError::NotFound | DnsError::BadName => rep::HOST_UNREACHABLE,
                    _ => rep::GENERAL_FAILURE,
                };
                let _ = socks::reply(&mut stream, code).await;
                return;
            }
        },
    };
    let routable: Vec<SocketAddr> = candidates.into_iter().filter(|sa| t.cfg.may_route(sa.ip())).take(3).collect();
    if routable.is_empty() {
        let _ = socks::reply(&mut stream, rep::NOT_ALLOWED).await;
        return;
    }

    t.counters.connects.set(t.counters.connects.get() + 1);
    let mut last = rep::HOST_UNREACHABLE;
    let mut connected = None;
    for dst in routable {
        let Some(local) = t.local_for(dst.ip()) else { continue };
        let h = match t.ns.net.borrow_mut().tcp_connect(local, dst) {
            Ok(h) => h,
            Err(_) => {
                last = rep::GENERAL_FAILURE;
                continue;
            }
        };
        t.ns.wake.notify_one();
        match stack::tcp_established(&t.ns, h, CONNECT_TIMEOUT).await {
            Ok(()) => {
                connected = Some(h);
                break;
            }
            Err(e) => {
                last = if e == ConnectError::Refused { rep::CONNECTION_REFUSED } else { rep::HOST_UNREACHABLE };
                stack::tcp_abort(&t.ns, h);
                t.ns.net.borrow_mut().retire(h);
            }
        }
    }
    let Some(h) = connected else {
        t.counters.failures.set(t.counters.failures.get() + 1);
        let _ = socks::reply(&mut stream, last).await;
        return;
    };
    if socks::reply(&mut stream, rep::SUCCEEDED).await.is_err() {
        stack::tcp_abort(&t.ns, h);
        t.ns.net.borrow_mut().retire(h);
        return;
    }
    stack::relay(&t.ns, h, stream).await;
}

/// The listening socket: 127.0.0.1 only, random port, exclusive (Windows: no other process can bind it too).
fn listen() -> std::io::Result<TcpListener> {
    use socket2::{Domain, Socket, Type};
    let s = Socket::new(Domain::IPV4, Type::STREAM, None)?;
    #[cfg(windows)]
    unsafe {
        use std::os::windows::io::AsRawSocket;
        use windows_sys::Win32::Networking::WinSock::{setsockopt, SOCKET, SOL_SOCKET, SO_EXCLUSIVEADDRUSE};
        let on: i32 = 1;
        setsockopt(s.as_raw_socket() as SOCKET, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, &on as *const i32 as *const u8, 4);
    }
    s.bind(&SocketAddr::from(([127, 0, 0, 1], 0)).into())?;
    s.listen(1024)?;
    s.set_nonblocking(true)?;
    TcpListener::from_std(s.into())
}

async fn accept_loop(
    l: TcpListener,
    addr: SocketAddr,
    current: Rc<RefCell<Option<Rc<Tunnel>>>>,
    guard: Option<Rc<PeerGuard>>,
    rejections: Rc<Rejections>,
    ev: EventSink,
) {
    loop {
        let (stream, client) = match l.accept().await {
            Ok(x) => x,
            Err(_) => {
                tokio::time::sleep(Duration::from_millis(20)).await;
                continue;
            }
        };
        // No tunnel (between a failed "up" and the next one) or no way to check clients: refuse (kill switch).
        let (Some(t), Some(g)) = (current.borrow().clone(), guard.clone()) else {
            drop(stream);
            continue;
        };
        let t2 = t.clone();
        t.spawn(serve_client(t2, stream, client, addr, g, rejections.clone(), ev.clone()));
    }
}

pub struct Engine {
    ev: EventSink,
    guard: Option<Rc<PeerGuard>>,
    current: Rc<RefCell<Option<Rc<Tunnel>>>>,
    listener: Option<(SocketAddr, tokio::task::JoinHandle<()>)>,
    rejections: Rc<Rejections>,
    stats_on: bool,
}

impl Engine {
    fn new(ev: EventSink) -> Engine {
        let guard = match PeerGuard::new() {
            Ok(g) => Some(Rc::new(g)),
            Err(e) => {
                ev.send(protocol::ev_error(&None, "peer_check_unavailable", &e));
                None
            }
        };
        Engine {
            ev,
            guard,
            current: Rc::new(RefCell::new(None)),
            listener: None,
            rejections: Rc::new(Rejections { count: Cell::new(0), last_event: Cell::new(None) }),
            stats_on: false,
        }
    }

    /// Closes the tunnel and waits until all of its tasks (driver, connections) are gone.
    async fn take_tunnel(&mut self) {
        let t = self.current.borrow_mut().take();
        if let Some(t) = t {
            let mut set = std::mem::take(&mut *t.tasks.borrow_mut());
            set.shutdown().await;
        }
    }

    fn ensure_listener(&mut self) -> std::io::Result<SocketAddr> {
        if let Some((addr, _)) = &self.listener {
            return Ok(*addr);
        }
        let l = listen()?;
        let addr = l.local_addr()?;
        let task = tokio::task::spawn_local(accept_loop(
            l,
            addr,
            self.current.clone(),
            self.guard.clone(),
            self.rejections.clone(),
            self.ev.clone(),
        ));
        self.listener = Some((addr, task));
        Ok(addr)
    }

    fn stats(&self) -> Stats {
        let mut s = match self.current.borrow().as_ref() {
            Some(t) => t.stats(),
            None => Stats { state: "off", ..Default::default() },
        };
        s.rejected_clients = self.rejections.count.get();
        s
    }

    async fn handle(&mut self, line: Zeroizing<String>) {
        let cmd = match protocol::parse(&line) {
            Ok(c) => c,
            Err(e) => {
                self.ev.send(protocol::ev_error(&protocol::id_of(&line), "bad_command", &e));
                return;
            }
        };
        drop(line);
        match cmd {
            Command::Up { id, config } => self.up(id, config).await,
            Command::Down { id } => {
                self.take_tunnel().await;
                if let Some((_, task)) = self.listener.take() {
                    task.abort();
                    let _ = task.await; // The listening socket is closed when this returns.
                }
                self.ev.send(protocol::ev_down(&id, "requested"));
            }
            Command::Stats { id, on } => match on {
                Some(on) => {
                    self.stats_on = on;
                    if on {
                        self.ev.send(protocol::ev_stats(&id, &self.stats()));
                    }
                }
                None => self.ev.send(protocol::ev_stats(&id, &self.stats())),
            },
            Command::NetworkChanged { id } => {
                let t = self.current.borrow().clone();
                if let Some(t) = t {
                    rebind(&t).await;
                }
                self.ev.send(protocol::ev_pong(&id));
            }
            Command::Ping { id } => self.ev.send(protocol::ev_pong(&id)),
        }
    }

    async fn up(&mut self, id: Option<Value>, wire: crate::config::WireConfig) {
        let cfg = match TunnelConfig::from_wire(wire) {
            Ok(c) => c,
            Err(e) => {
                self.ev.send(protocol::ev_error(&id, "bad_config", &e));
                return;
            }
        };
        // Switching location: the old tunnel goes first; its connections are closed.
        self.take_tunnel().await;
        let t = match build_tunnel(cfg, &self.ev).await {
            Ok(t) => t,
            Err((code, msg)) => {
                // The listener (if any) stays: the browser's proxy setting keeps pointing here and fails closed.
                self.ev.send(protocol::ev_error(&id, code, &msg));
                return;
            }
        };
        *self.current.borrow_mut() = Some(t);
        match self.ensure_listener() {
            Ok(addr) => self.ev.send(protocol::ev_ready(&id, &addr.to_string())),
            Err(e) => {
                self.take_tunnel().await;
                self.ev.send(protocol::ev_error(&id, "listen", &e.to_string()));
            }
        }
    }

    async fn housekeeping(&mut self) {
        let t = self.current.borrow().clone();
        if let Some(t) = t {
            // Finished connection tasks leave a result in the set: drop them.
            {
                let mut tasks = t.tasks.borrow_mut();
                while tasks.try_join_next().is_some() {}
            }
            if t.status.want_rebind.replace(false) {
                rebind(&t).await;
            }
        }
    }
}

/// Runs the engine until the command channel closes (stdin closed: the browser is gone).
pub async fn run(mut cmds: UnboundedReceiver<Zeroizing<String>>, ev: EventSink) {
    ev.send(protocol::ev_hello());
    let mut eng = Engine::new(ev.clone());
    let mut stats_tick = tokio::time::interval(Duration::from_secs(2));
    stats_tick.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);
    let mut housekeeping = tokio::time::interval(Duration::from_secs(1));
    loop {
        tokio::select! {
            line = cmds.recv() => match line {
                Some(line) => eng.handle(line).await,
                None => break,
            },
            _ = stats_tick.tick(), if eng.stats_on => ev.send(protocol::ev_stats(&None, &eng.stats())),
            _ = housekeeping.tick() => eng.housekeeping().await,
        }
    }
    eng.take_tunnel().await;
}

/// Reads stdin lines on a thread (blocking reads); the channel closes at EOF. Lines are wiped after use.
pub fn spawn_stdin_reader() -> UnboundedReceiver<Zeroizing<String>> {
    let (tx, rx) = tokio::sync::mpsc::unbounded_channel();
    std::thread::Builder::new()
        .name("control-in".into())
        .spawn(move || {
            use std::io::BufRead;
            let stdin = std::io::stdin();
            let mut lock = stdin.lock();
            loop {
                let mut buf = Zeroizing::new(Vec::with_capacity(1024));
                let mut too_long = false;
                loop {
                    let avail = match lock.fill_buf() {
                        Ok(b) => b,
                        Err(_) => return,
                    };
                    if avail.is_empty() {
                        return; // EOF
                    }
                    let (take, end) = match avail.iter().position(|b| *b == b'\n') {
                        Some(i) => (i + 1, true),
                        None => (avail.len(), false),
                    };
                    if buf.len() + take <= protocol::MAX_LINE {
                        buf.extend_from_slice(&avail[..take]);
                    } else {
                        too_long = true;
                    }
                    lock.consume(take);
                    if end {
                        break;
                    }
                }
                if too_long {
                    let _ = tx.send(Zeroizing::new("{\"cmd\":\"too_long\"}".to_string()));
                    continue;
                }
                let s = String::from_utf8_lossy(&buf).trim().to_string();
                if !s.is_empty() && tx.send(Zeroizing::new(s)).is_err() {
                    return;
                }
            }
        })
        .expect("stdin thread");
    rx
}

/// Prints events on a thread; exits the process when stdout is gone.
pub fn spawn_stdout_writer() -> EventSink {
    let (tx, rx) = std::sync::mpsc::channel::<String>();
    std::thread::Builder::new()
        .name("control-out".into())
        .spawn(move || {
            use std::io::Write;
            let stdout = std::io::stdout();
            for line in rx {
                let mut out = stdout.lock();
                if out.write_all(line.as_bytes()).and_then(|_| out.write_all(b"\n")).and_then(|_| out.flush()).is_err() {
                    std::process::exit(0);
                }
            }
        })
        .expect("stdout thread");
    EventSink::new(tx)
}
