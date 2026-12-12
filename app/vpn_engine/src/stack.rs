//! The tunnel's network stack: a smoltcp interface whose "device" is a WireGuard session (BoringTun) over one UDP
//! socket. Everything runs on one thread (a current-thread Tokio runtime): the driver task moves datagrams in and
//! out and polls smoltcp; connection tasks move bytes between local TCP streams and smoltcp sockets, reading and
//! writing straight into smoltcp's buffers (no extra copies, no locks).
//!
//! Shared by the engine (client role) and the test peer (server role).

use std::cell::RefCell;
use std::collections::{HashSet, VecDeque};
use std::future::poll_fn;
use std::io;
use std::net::{IpAddr, SocketAddr};
use std::rc::Rc;
use std::task::Poll;
use std::time::{Duration, Instant};

use boringtun::noise::{Tunn, TunnResult};
use smoltcp::iface::{Config, Interface, SocketHandle, SocketSet};
use smoltcp::phy::{Checksum, ChecksumCapabilities, Device, DeviceCapabilities, Medium};
use smoltcp::socket::tcp;
use smoltcp::time::Instant as SInstant;
use smoltcp::wire::{HardwareAddress, IpAddress, IpCidr};
use tokio::net::{TcpStream, UdpSocket};
use tokio::sync::Notify;

use crate::config::Cidr;
use crate::zerowin::ZeroWindows;

/// Per-connection buffers. The receive buffer bounds the TCP window (1 MiB: ~170 Mbit/s per connection at 50 ms
/// RTT, several connections in parallel for a page). Memory is committed lazily as a connection uses it.
pub const TCP_RX_BUF: usize = 1 << 20;
pub const TCP_TX_BUF: usize = 512 << 10;
/// Most queued, not yet processed decrypted packets (back-pressure: beyond this they are dropped, TCP resends).
const RX_QUEUE_MAX: usize = 4096;
/// Largest datagram / packet handled.
const BUF_LEN: usize = 65536 + 64;
/// WireGuard timers are serviced this often (BoringTun wants 100..250 ms).
pub const TICK: Duration = Duration::from_millis(100);

/// Counters and timestamps of the link (read by the engine for events and stats).
#[derive(Default, Debug)]
pub struct Counters {
    /// When a handshake initiation went out with no completed handshake since (None: none outstanding).
    pub handshake_pending_since: Option<Instant>,
    pub last_rx: Option<Instant>,
    pub rx_packets: u64,
    pub tx_packets: u64,
    pub rx_dropped: u64,
    pub tx_dropped: u64,
    pub rx_rejected: u64,
    /// A handshake message was handled since the driver last looked (it then runs the tick hook at once).
    pub handshake_seen: bool,
    /// When we first sent a packet that the far side answers (TCP data, SYN or FIN; UDP, i.e. DNS) with nothing at all
    /// received from the peer since (None: everything sent was answered, or nothing was sent). The engine starts a
    /// handshake when this gets old (a dead server is noticed without waiting for the 2-minute rekey).
    pub unanswered_since: Option<Instant>,
}

/// The UDP side of the tunnel.
pub struct Link {
    pub udp: Option<Rc<UdpSocket>>,
    /// Where datagrams go. For the client the socket is connected to it; the server learns it from the client.
    pub peer: Option<SocketAddr>,
    pub connected: bool,
    /// Test hook of the test peer: drop all traffic (simulates a dead tunnel).
    pub paused: bool,
}

impl Link {
    fn send(&self, counters: &mut Counters, pkt: &[u8]) {
        if self.paused {
            counters.tx_dropped += 1;
            return;
        }
        // A handshake initiation (type 1, 148 bytes) starts the "outstanding handshake" clock.
        if pkt.len() == 148 && pkt[0] == 1 && counters.handshake_pending_since.is_none() {
            counters.handshake_pending_since = Some(Instant::now());
        }
        let Some(udp) = &self.udp else {
            counters.tx_dropped += 1;
            return;
        };
        // Straight to the OS (Tokio's try_send would refuse until its reactor has seen the socket writable, which
        // dropped the very first handshake initiation of every tunnel).
        let sock = socket2::SockRef::from(udp.as_ref());
        let r = if self.connected {
            sock.send(pkt)
        } else if let Some(peer) = self.peer {
            sock.send_to(pkt, &peer.into())
        } else {
            counters.tx_dropped += 1;
            return;
        };
        match r {
            Ok(_) => counters.tx_packets += 1,
            Err(_) => counters.tx_dropped += 1, // Full socket buffer or no route: TCP resends.
        }
    }
}

/// smoltcp device over a WireGuard session.
pub struct WgDevice {
    pub tunn: Tunn,
    pub link: Link,
    pub counters: Counters,
    /// Decrypted packets may only come from these sources (the peer's allowed IPs; for the test peer, the client's
    /// tunnel addresses).
    pub allowed_src: Vec<Cidr>,
    /// Server role: TCP SYNs seen since the last poll, (destination, source).
    pub syns: Option<Vec<(SocketAddr, SocketAddr)>>,
    rx: VecDeque<Vec<u8>>,
    pool: Vec<Vec<u8>>,
    out: Box<[u8]>,
    ipbuf: Box<[u8]>,
    mtu: usize,
    pub zw: ZeroWindows,
}

impl WgDevice {
    pub fn new(tunn: Tunn, link: Link, allowed_src: Vec<Cidr>, mtu: usize) -> WgDevice {
        WgDevice {
            tunn,
            link,
            counters: Counters::default(),
            allowed_src,
            syns: None,
            rx: VecDeque::with_capacity(256),
            pool: Vec::with_capacity(256),
            out: vec![0u8; BUF_LEN].into_boxed_slice(),
            ipbuf: vec![0u8; BUF_LEN].into_boxed_slice(),
            mtu,
            zw: ZeroWindows::default(),
        }
    }

    /// Handles one datagram from the network.
    pub fn on_datagram(&mut self, from: SocketAddr, data: &[u8]) {
        if self.link.paused {
            self.counters.rx_dropped += 1;
            return;
        }
        if self.link.connected {
            // The kernel already filters a connected socket; double-check anyway.
            if Some(from) != self.link.peer {
                return;
            }
        }
        if matches!(data.first(), Some(1) | Some(2)) {
            self.counters.handshake_seen = true;
        }
        let res = self.tunn.decapsulate(Some(from.ip()), data, &mut self.out);
        let (pkt, src): (&[u8], IpAddr) = match res {
            TunnResult::WriteToNetwork(p) => {
                if !self.link.connected {
                    self.link.peer = Some(from); // Authenticated (handshake / cookie): roam to the sender.
                }
                self.link.send(&mut self.counters, p);
                loop {
                    match self.tunn.decapsulate(None, &[], &mut self.out) {
                        TunnResult::WriteToNetwork(p) => self.link.send(&mut self.counters, p),
                        _ => break,
                    }
                }
                self.counters.last_rx = Some(Instant::now());
                self.counters.unanswered_since = None;
                return;
            }
            TunnResult::WriteToTunnelV4(p, src) => (p, IpAddr::V4(src)),
            TunnResult::WriteToTunnelV6(p, src) => (p, IpAddr::V6(src)),
            TunnResult::Done => {
                // A keepalive or a handshake message that needed no answer.
                self.counters.last_rx = Some(Instant::now());
                self.counters.unanswered_since = None;
                if !self.link.connected {
                    self.link.peer = Some(from);
                }
                return;
            }
            TunnResult::Err(_) => {
                self.counters.rx_rejected += 1;
                return;
            }
        };
        if !self.link.connected {
            self.link.peer = Some(from);
        }
        self.counters.last_rx = Some(Instant::now());
        self.counters.unanswered_since = None;
        if !self.allowed_src.iter().any(|c| c.contains(src)) {
            self.counters.rx_rejected += 1;
            return;
        }
        if self.rx.len() >= RX_QUEUE_MAX {
            self.counters.rx_dropped += 1;
            return;
        }
        if let Some(syns) = &mut self.syns {
            if let Some(s) = tcp_syn_endpoints(pkt) {
                syns.push(s);
            }
        }
        self.zw.inbound(pkt);
        self.counters.rx_packets += 1;
        let mut v = self.pool.pop().unwrap_or_default();
        v.clear();
        v.extend_from_slice(pkt);
        self.rx.push_back(v);
    }

    /// Services BoringTun's timers (handshake retries, keepalives, rekeying).
    pub fn tick(&mut self) {
        match self.tunn.update_timers(&mut self.out) {
            TunnResult::WriteToNetwork(p) => self.link.send(&mut self.counters, p),
            _ => {}
        }
    }

    /// Sends a handshake initiation now (connect, network change).
    pub fn force_handshake(&mut self) {
        if let TunnResult::WriteToNetwork(p) = self.tunn.format_handshake_initiation(&mut self.out, true) {
            self.link.send(&mut self.counters, p);
        }
    }

    pub fn queued(&self) -> usize {
        self.rx.len()
    }
}

/// Whether the far side answers this packet: TCP with data, SYN or FIN (a pure ACK gets no answer), or UDP (DNS).
fn expects_answer(p: &[u8]) -> bool {
    let (proto, l4) = match p.first().map(|b| b >> 4) {
        Some(4) if p.len() >= 20 => (p[9], ((p[0] & 0x0F) as usize) * 4),
        Some(6) if p.len() >= 40 => (p[6], 40),
        _ => return false,
    };
    match proto {
        17 => true,
        6 if p.len() >= l4 + 20 => {
            let flags = p[l4 + 13];
            let data_at = l4 + ((p[l4 + 12] >> 4) as usize) * 4;
            let total = if p[0] >> 4 == 4 { u16::from_be_bytes([p[2], p[3]]) as usize } else { 40 + u16::from_be_bytes([p[4], p[5]]) as usize };
            (flags & 0x03 != 0 && flags & 0x04 == 0) || total > data_at
        }
        _ => false,
    }
}

/// (destination, source) of a TCP SYN (without ACK) in an IP packet.
fn tcp_syn_endpoints(p: &[u8]) -> Option<(SocketAddr, SocketAddr)> {
    let (src, dst, tcp) = match p.first()? >> 4 {
        4 => {
            let ihl = ((p[0] & 0x0F) as usize) * 4;
            if p.len() < ihl + 20 || p[9] != 6 {
                return None;
            }
            let s: [u8; 4] = p[12..16].try_into().ok()?;
            let d: [u8; 4] = p[16..20].try_into().ok()?;
            (IpAddr::from(s), IpAddr::from(d), &p[ihl..])
        }
        6 => {
            if p.len() < 60 || p[6] != 6 {
                return None;
            }
            let s: [u8; 16] = p[8..24].try_into().ok()?;
            let d: [u8; 16] = p[24..40].try_into().ok()?;
            (IpAddr::from(s), IpAddr::from(d), &p[40..])
        }
        _ => return None,
    };
    let flags = tcp[13];
    if flags & 0x02 == 0 || flags & 0x10 != 0 {
        return None;
    }
    let sport = u16::from_be_bytes([tcp[0], tcp[1]]);
    let dport = u16::from_be_bytes([tcp[2], tcp[3]]);
    Some((SocketAddr::new(dst, dport), SocketAddr::new(src, sport)))
}

pub struct RxTok<'a> {
    buf: Vec<u8>,
    pool: &'a mut Vec<Vec<u8>>,
}

impl smoltcp::phy::RxToken for RxTok<'_> {
    fn consume<R, F: FnOnce(&[u8]) -> R>(self, f: F) -> R {
        let r = f(&self.buf);
        if self.pool.len() < 1024 {
            self.pool.push(self.buf);
        }
        r
    }
}

pub struct TxTok<'a> {
    tunn: &'a mut Tunn,
    link: &'a Link,
    counters: &'a mut Counters,
    out: &'a mut [u8],
    ipbuf: &'a mut [u8],
    zw: &'a mut ZeroWindows,
}

fn send_one(tunn: &mut Tunn, link: &Link, counters: &mut Counters, out: &mut [u8], pkt: &[u8]) {
    match tunn.encapsulate(pkt, out) {
        TunnResult::WriteToNetwork(p) => link.send(counters, p),
        TunnResult::Err(_) => counters.tx_dropped += 1,
        _ => {}
    }
}

impl smoltcp::phy::TxToken for TxTok<'_> {
    fn consume<R, F: FnOnce(&mut [u8]) -> R>(self, len: usize, f: F) -> R {
        let pkt = &mut self.ipbuf[..len];
        let r = f(pkt);
        if self.counters.unanswered_since.is_none() && expects_answer(pkt) {
            self.counters.unanswered_since = Some(Instant::now());
        }
        match self.zw.outbound(pkt) {
            None => send_one(self.tunn, self.link, self.counters, self.out, pkt),
            Some(pkts) => {
                for p in &pkts {
                    send_one(self.tunn, self.link, self.counters, self.out, p);
                }
            }
        }
        r
    }
}

impl Device for WgDevice {
    type RxToken<'a> = RxTok<'a>;
    type TxToken<'a> = TxTok<'a>;

    fn receive(&mut self, _ts: SInstant) -> Option<(RxTok<'_>, TxTok<'_>)> {
        let buf = self.rx.pop_front()?;
        let WgDevice { tunn, link, counters, pool, out, ipbuf, zw, .. } = self;
        Some((RxTok { buf, pool }, TxTok { tunn, link, counters, out, ipbuf, zw }))
    }

    fn transmit(&mut self, _ts: SInstant) -> Option<TxTok<'_>> {
        let WgDevice { tunn, link, counters, out, ipbuf, zw, .. } = self;
        Some(TxTok { tunn, link, counters, out, ipbuf, zw })
    }

    fn capabilities(&self) -> DeviceCapabilities {
        let mut caps = DeviceCapabilities::default();
        caps.medium = Medium::Ip;
        caps.max_transmission_unit = self.mtu;
        caps.max_burst_size = None;
        // WireGuard authenticates every packet; checksums are only computed for what we send.
        let mut ck = ChecksumCapabilities::default();
        ck.ipv4 = Checksum::Tx;
        ck.tcp = Checksum::Tx;
        ck.udp = Checksum::Tx;
        ck.icmpv4 = Checksum::Tx;
        ck.icmpv6 = Checksum::Tx;
        caps.checksum = ck;
        caps
    }
}

/// The interface, its sockets and the device.
pub struct Net {
    pub iface: Interface,
    pub sockets: SocketSet<'static>,
    pub dev: WgDevice,
    epoch: Instant,
    /// Local TCP ports in use (client role).
    ports: HashSet<u16>,
    /// Sockets whose connection task finished: removed once closed (or after a grace period).
    retired: Vec<(SocketHandle, Instant, u16)>,
}

impl Net {
    /// |addrs|: our tunnel addresses. |any_ip|: accept packets for any destination (test peer).
    pub fn new(mut dev: WgDevice, addrs: &[IpAddr], any_ip: bool) -> Net {
        let epoch = Instant::now();
        let mut cfg = Config::new(HardwareAddress::Ip);
        let mut seed = [0u8; 8];
        rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut seed);
        cfg.random_seed = u64::from_ne_bytes(seed);
        let mut iface = Interface::new(cfg, &mut dev, SInstant::from_micros(0));
        iface.update_ip_addrs(|a| {
            for ip in addrs {
                let prefix = if ip.is_ipv4() { 32 } else { 128 };
                let _ = a.push(IpCidr::new(IpAddress::from(*ip), prefix));
            }
        });
        // Everything is "on link" behind the tunnel: default routes via our own address (with Medium::Ip the
        // gateway is never resolved).
        for ip in addrs {
            match ip {
                IpAddr::V4(v4) => {
                    let _ = iface.routes_mut().add_default_ipv4_route(*v4);
                }
                IpAddr::V6(v6) => {
                    let _ = iface.routes_mut().add_default_ipv6_route(*v6);
                }
            }
        }
        iface.set_any_ip(any_ip);
        Net { iface, sockets: SocketSet::new(Vec::new()), dev, epoch, ports: HashSet::new(), retired: Vec::new() }
    }

    fn now(&self) -> SInstant {
        SInstant::from_micros(self.epoch.elapsed().as_micros() as i64)
    }

    pub fn poll(&mut self) {
        let now = self.now();
        self.iface.poll(now, &mut self.dev, &mut self.sockets);
    }

    pub fn poll_delay(&mut self) -> Option<Duration> {
        let now = self.now();
        self.iface.poll_delay(now, &self.sockets).map(|d| Duration::from_micros(d.total_micros()))
    }

    /// A fresh TCP socket tuned for proxying.
    pub fn new_tcp_socket() -> tcp::Socket<'static> {
        let mut s = tcp::Socket::new(
            tcp::SocketBuffer::new(vec![0u8; TCP_RX_BUF]),
            tcp::SocketBuffer::new(vec![0u8; TCP_TX_BUF]),
        );
        s.set_nagle_enabled(false);
        s.set_congestion_control(tcp::CongestionControl::Cubic);
        s.set_ack_delay(Some(smoltcp::time::Duration::from_millis(5)));
        s
    }

    /// Opens a connection from |local| (one of our addresses) to |dst|.
    pub fn tcp_connect(&mut self, local: IpAddr, dst: SocketAddr) -> io::Result<SocketHandle> {
        let port = self.alloc_port().ok_or_else(|| io::Error::new(io::ErrorKind::AddrInUse, "no free port"))?;
        let mut s = Net::new_tcp_socket();
        if let Err(e) = s.connect(self.iface.context(), (IpAddress::from(dst.ip()), dst.port()), (IpAddress::from(local), port)) {
            self.ports.remove(&port);
            return Err(io::Error::new(io::ErrorKind::InvalidInput, format!("connect: {e:?}")));
        }
        Ok(self.sockets.add(s))
    }

    fn alloc_port(&mut self) -> Option<u16> {
        if self.ports.len() > 20000 {
            return None;
        }
        let mut r = [0u8; 2];
        for _ in 0..64 {
            rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut r);
            let p = 32768 + (u16::from_ne_bytes(r) % 28000);
            if self.ports.insert(p) {
                return Some(p);
            }
        }
        None
    }

    /// Hands a finished connection's socket to the reaper.
    pub fn retire(&mut self, h: SocketHandle) {
        let port = self.sockets.get::<tcp::Socket>(h).local_endpoint().map(|e| e.port).unwrap_or(0);
        self.retired.push((h, Instant::now(), port));
    }

    /// Removes retired sockets that are closed (or have lingered for 30 s: they are reset first).
    pub fn reap(&mut self) {
        let now = Instant::now();
        let mut i = 0;
        while i < self.retired.len() {
            let (h, since, port) = self.retired[i];
            let s = self.sockets.get_mut::<tcp::Socket>(h);
            let state = s.state();
            let done = matches!(state, tcp::State::Closed | tcp::State::TimeWait);
            if done || now.duration_since(since) > Duration::from_secs(60) {
                self.sockets.remove(h);
                self.ports.remove(&port);
                self.retired.swap_remove(i);
                continue;
            }
            if now.duration_since(since) > Duration::from_secs(30) {
                s.abort();
            }
            i += 1;
        }
    }

    pub fn open_tcp_count(&self) -> usize {
        self.sockets.iter().count() - self.retired.len()
    }
}

/// A Net plus the notification that makes the driver poll soon (after a connection task queued or consumed data).
pub struct NetShared {
    pub net: RefCell<Net>,
    pub wake: Notify,
}

pub type NetRef = Rc<NetShared>;

/// What the driver calls besides moving packets.
pub trait Hooks {
    /// Before every poll (the test peer opens listeners for new SYNs here).
    fn before_poll(&mut self, _net: &mut Net) {}
    /// Every TICK, after the WireGuard timers.
    fn on_tick(&mut self, _net: &mut Net) {}
}

/// Runs the tunnel until the task is dropped/aborted.
pub async fn drive(ns: NetRef, hooks: &mut dyn Hooks) {
    let mut buf = vec![0u8; BUF_LEN];
    let mut next_tick = Instant::now();
    let mut next_reap = Instant::now();
    loop {
        let (udp, delay) = {
            let mut n = ns.net.borrow_mut();
            hooks.before_poll(&mut n);
            n.poll();
            let d = n.poll_delay().unwrap_or(TICK);
            (n.dev.link.udp.clone(), d)
        };
        let wait = delay.min(next_tick.saturating_duration_since(Instant::now()));
        if wait.is_zero() {
            tokio::task::yield_now().await;
        } else {
            tokio::select! {
                biased;
                r = async {
                    match &udp {
                        Some(u) => u.readable().await,
                        None => std::future::pending().await,
                    }
                } => {
                    if r.is_err() {
                        tokio::time::sleep(Duration::from_millis(50)).await;
                    }
                }
                _ = ns.wake.notified() => {}
                _ = tokio::time::sleep(wait) => {}
            }
        }
        if let Some(u) = &udp {
            let mut n = ns.net.borrow_mut();
            for _ in 0..256 {
                match u.try_recv_from(&mut buf) {
                    Ok((len, from)) => n.dev.on_datagram(from, &buf[..len]),
                    Err(e) if e.kind() == io::ErrorKind::WouldBlock => break,
                    // Windows reports ICMP "port unreachable" of an earlier send as a receive error.
                    Err(e) if e.kind() == io::ErrorKind::ConnectionReset => continue,
                    Err(_) => break,
                }
                if n.dev.queued() >= 512 {
                    break; // Let smoltcp process (and ACK) before reading more.
                }
            }
            if std::mem::take(&mut n.dev.counters.handshake_seen) {
                hooks.on_tick(&mut n); // Report a completed handshake now, not at the next tick.
            }
        }
        let now = Instant::now();
        if now >= next_tick {
            next_tick = now + TICK;
            let mut n = ns.net.borrow_mut();
            n.dev.tick();
            hooks.on_tick(&mut n);
        }
        if now >= next_reap {
            next_reap = now + Duration::from_secs(1);
            ns.net.borrow_mut().reap();
        }
    }
}

/// Creates the UDP socket of a tunnel: bigger kernel buffers (bursts at high rates), Windows' "connection reset"
/// reports for UDP turned off, connected to |peer| when given (client).
pub fn udp_socket(bind: SocketAddr, peer: Option<SocketAddr>) -> io::Result<UdpSocket> {
    UdpSocket::from_std(udp_socket_std(bind, peer)?)
}

/// The same, as a plain (non-blocking) socket: usable before a Tokio runtime exists, e.g. bound on one thread and
/// handed to another (the test peer), so the port is never released in between.
pub fn udp_socket_std(bind: SocketAddr, peer: Option<SocketAddr>) -> io::Result<std::net::UdpSocket> {
    use socket2::{Domain, Protocol, Socket, Type};
    let s = Socket::new(Domain::for_address(bind), Type::DGRAM, Some(Protocol::UDP))?;
    let _ = s.set_recv_buffer_size(8 << 20);
    let _ = s.set_send_buffer_size(4 << 20);
    s.bind(&bind.into())?;
    #[cfg(windows)]
    crate::sys::disable_udp_connreset(&s);
    if let Some(p) = peer {
        s.connect(&p.into())?;
    }
    s.set_nonblocking(true)?;
    Ok(s.into())
}

// ----------------------------------------------------------------------------- async helpers on smoltcp sockets

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ConnectError {
    Refused,
    Timeout,
}

/// Waits until the connection opened with `Net::tcp_connect` is established.
pub async fn tcp_established(ns: &NetShared, h: SocketHandle, timeout: Duration) -> Result<(), ConnectError> {
    let wait = poll_fn(|cx| {
        let mut n = ns.net.borrow_mut();
        let s = n.sockets.get_mut::<tcp::Socket>(h);
        match s.state() {
            tcp::State::Established | tcp::State::CloseWait => Poll::Ready(Ok(())),
            tcp::State::SynSent | tcp::State::SynReceived | tcp::State::Listen => {
                s.register_send_waker(cx.waker());
                Poll::Pending
            }
            _ => Poll::Ready(Err(ConnectError::Refused)),
        }
    });
    match tokio::time::timeout(timeout, wait).await {
        Ok(r) => r,
        Err(_) => Err(ConnectError::Timeout),
    }
}

/// Reads into |buf|; Ok(0) at the end of the stream.
pub async fn tcp_read(ns: &NetShared, h: SocketHandle, buf: &mut [u8]) -> io::Result<usize> {
    let n = poll_fn(|cx| {
        let mut n = ns.net.borrow_mut();
        let s = n.sockets.get_mut::<tcp::Socket>(h);
        if s.can_recv() {
            return Poll::Ready(s.recv_slice(buf).map_err(|_| io::Error::from(io::ErrorKind::BrokenPipe)));
        }
        if !s.may_recv() {
            return Poll::Ready(if s.state() == tcp::State::Closed {
                Err(io::Error::from(io::ErrorKind::ConnectionReset))
            } else {
                Ok(0)
            });
        }
        s.register_recv_waker(cx.waker());
        Poll::Pending
    })
    .await?;
    if n > 0 {
        ns.wake.notify_one();
    }
    Ok(n)
}

/// Writes all of |data|.
pub async fn tcp_write_all(ns: &NetShared, h: SocketHandle, mut data: &[u8]) -> io::Result<()> {
    while !data.is_empty() {
        let k = poll_fn(|cx| {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            if !s.may_send() {
                return Poll::Ready(Err(io::Error::from(io::ErrorKind::BrokenPipe)));
            }
            if s.can_send() {
                return Poll::Ready(s.send_slice(data).map_err(|_| io::Error::from(io::ErrorKind::BrokenPipe)));
            }
            s.register_send_waker(cx.waker());
            Poll::Pending
        })
        .await?;
        data = &data[k..];
        ns.wake.notify_one();
    }
    Ok(())
}

/// Sends FIN after the queued data.
pub fn tcp_close(ns: &NetShared, h: SocketHandle) {
    ns.net.borrow_mut().sockets.get_mut::<tcp::Socket>(h).close();
    ns.wake.notify_one();
}

pub fn tcp_abort(ns: &NetShared, h: SocketHandle) {
    ns.net.borrow_mut().sockets.get_mut::<tcp::Socket>(h).abort();
    ns.wake.notify_one();
}

/// Byte counts of a finished relay.
#[derive(Debug, Default, Clone, Copy)]
pub struct Relayed {
    pub up: u64,
    pub down: u64,
}

/// Client -> tunnel: reads the stream straight into the socket's send buffer.
async fn pump_up(ns: &NetShared, h: SocketHandle, stream: &TcpStream, total: &mut u64) -> io::Result<()> {
    loop {
        stream.readable().await?;
        let ok = poll_fn(|cx| {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            if !s.may_send() {
                return Poll::Ready(false);
            }
            if s.can_send() {
                return Poll::Ready(true);
            }
            s.register_send_waker(cx.waker());
            Poll::Pending
        })
        .await;
        if !ok {
            return Err(io::Error::from(io::ErrorKind::BrokenPipe));
        }
        let r = {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            s.send(|b| match stream.try_read(b) {
                Ok(k) => (k, Ok(k)),
                Err(e) => (0, Err(e)),
            })
        };
        match r {
            Ok(Ok(0)) => {
                tcp_close(ns, h); // The client finished sending: FIN after the queued data.
                return Ok(());
            }
            Ok(Ok(k)) => {
                *total += k as u64;
                ns.wake.notify_one();
            }
            Ok(Err(e)) if e.kind() == io::ErrorKind::WouldBlock => {}
            Ok(Err(e)) => return Err(e),
            Err(_) => return Err(io::Error::from(io::ErrorKind::BrokenPipe)),
        }
    }
}

/// Tunnel -> client: writes straight from the socket's receive buffer into the stream.
async fn pump_down(ns: &NetShared, h: SocketHandle, stream: &TcpStream, total: &mut u64) -> io::Result<()> {
    loop {
        let state = poll_fn(|cx| {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            if s.can_recv() {
                return Poll::Ready(true);
            }
            if !s.may_recv() {
                return Poll::Ready(false);
            }
            s.register_recv_waker(cx.waker());
            Poll::Pending
        })
        .await;
        if !state {
            let reset = ns.net.borrow_mut().sockets.get_mut::<tcp::Socket>(h).state() == tcp::State::Closed;
            if reset {
                return Err(io::Error::from(io::ErrorKind::ConnectionReset));
            }
            // The far side finished: pass the FIN on.
            let _ = socket2::SockRef::from(stream).shutdown(std::net::Shutdown::Write);
            return Ok(());
        }
        stream.writable().await?;
        let r = {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<tcp::Socket>(h);
            s.recv(|b| match stream.try_write(b) {
                Ok(k) => (k, Ok(k)),
                Err(e) => (0, Err(e)),
            })
        };
        match r {
            Ok(Ok(k)) => {
                *total += k as u64;
                ns.wake.notify_one(); // The window opened: let smoltcp tell the far side.
            }
            Ok(Err(e)) if e.kind() == io::ErrorKind::WouldBlock => {}
            Ok(Err(e)) => return Err(e),
            Err(_) => return Ok(()),
        }
    }
}

/// Moves bytes both ways until both directions finished (FIN) or one failed (then both are reset). The socket is
/// retired afterwards.
pub async fn relay(ns: &NetShared, h: SocketHandle, stream: TcpStream) -> Relayed {
    let _ = stream.set_nodelay(true);
    let mut up = 0u64;
    let mut down = 0u64;
    let failed = {
        let a = pump_up(ns, h, &stream, &mut up);
        let b = pump_down(ns, h, &stream, &mut down);
        tokio::pin!(a);
        tokio::pin!(b);
        let mut a_done = false;
        let mut b_done = false;
        let mut failed = false;
        while !(a_done && b_done) {
            tokio::select! {
                r = &mut a, if !a_done => { a_done = true; if r.is_err() { failed = true; break; } }
                r = &mut b, if !b_done => { b_done = true; if r.is_err() { failed = true; break; } }
            }
        }
        failed
    };
    if failed {
        tcp_abort(ns, h);
        let _ = socket2::SockRef::from(&stream).set_linger(Some(Duration::ZERO));
    }
    drop(stream);
    ns.net.borrow_mut().retire(h);
    Relayed { up, down }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn syn_detection() {
        // IPv4 TCP SYN 10.0.0.2:40000 -> 1.2.3.4:443.
        let mut p = vec![0u8; 40];
        p[0] = 0x45;
        p[9] = 6;
        p[12..16].copy_from_slice(&[10, 0, 0, 2]);
        p[16..20].copy_from_slice(&[1, 2, 3, 4]);
        p[20..22].copy_from_slice(&40000u16.to_be_bytes());
        p[22..24].copy_from_slice(&443u16.to_be_bytes());
        p[33] = 0x02;
        let (dst, src) = tcp_syn_endpoints(&p).unwrap();
        assert_eq!(dst, "1.2.3.4:443".parse().unwrap());
        assert_eq!(src, "10.0.0.2:40000".parse().unwrap());
        p[33] = 0x12; // SYN-ACK
        assert!(tcp_syn_endpoints(&p).is_none());
        assert!(tcp_syn_endpoints(&p[..30]).is_none());
        assert!(tcp_syn_endpoints(&[]).is_none());
    }
}

