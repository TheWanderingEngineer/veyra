//! Stub resolver inside the tunnel: A/AAAA queries to the config's DNS servers over a smoltcp UDP socket, with a
//! small TTL cache and de-duplication of concurrent lookups. The system resolver is never used for browser names.

use std::cell::{Cell, RefCell};
use std::collections::HashMap;
use std::future::poll_fn;
use std::net::IpAddr;
use std::rc::Rc;
use std::task::Poll;
use std::time::{Duration, Instant};

use smoltcp::iface::SocketHandle;
use smoltcp::socket::udp;
use smoltcp::wire::{IpAddress, IpEndpoint};
use tokio::sync::{oneshot, Notify};

use crate::dns::{self, DnsError};
use crate::stack::{Net, NetShared};

const MAX_CACHE: usize = 4096;

type Outcome = Result<Vec<IpAddr>, DnsError>;

struct Inflight {
    done: Notify,
    result: RefCell<Option<Outcome>>,
}

pub struct Resolver {
    handle: SocketHandle,
    servers: Vec<IpAddr>,
    want_v4: bool,
    want_v6: bool,
    pending: RefCell<HashMap<u16, oneshot::Sender<Vec<u8>>>>,
    cache: RefCell<HashMap<String, (Instant, Outcome)>>,
    inflight: RefCell<HashMap<String, Rc<Inflight>>>,
    pub queries: Cell<u64>,
}

impl Resolver {
    /// Adds the resolver's UDP socket to |net|.
    pub fn new(net: &mut Net, servers: Vec<IpAddr>, want_v4: bool, want_v6: bool) -> Resolver {
        let mut s = udp::Socket::new(
            udp::PacketBuffer::new(vec![udp::PacketMetadata::EMPTY; 128], vec![0u8; 128 * 1024]),
            udp::PacketBuffer::new(vec![udp::PacketMetadata::EMPTY; 128], vec![0u8; 32 * 1024]),
        );
        let mut r = [0u8; 2];
        rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut r);
        let port = 20000 + (u16::from_ne_bytes(r) % 10000);
        s.bind(port).expect("bind resolver socket");
        let handle = net.sockets.add(s);
        Resolver {
            handle,
            servers,
            want_v4,
            want_v6,
            pending: RefCell::new(HashMap::new()),
            cache: RefCell::new(HashMap::new()),
            inflight: RefCell::new(HashMap::new()),
            queries: Cell::new(0),
        }
    }

    /// Runs forever: hands answers to the waiting queries (by ID; only from our servers' port 53).
    pub async fn receive_loop(self: Rc<Self>, ns: Rc<NetShared>) {
        loop {
            let answers: Vec<Vec<u8>> = poll_fn(|cx| {
                let mut n = ns.net.borrow_mut();
                let s = n.sockets.get_mut::<udp::Socket>(self.handle);
                if !s.can_recv() {
                    s.register_recv_waker(cx.waker());
                    return Poll::Pending;
                }
                let mut out = Vec::new();
                while let Ok((data, meta)) = s.recv() {
                    let from = meta.endpoint;
                    if from.port == 53 && self.servers.iter().any(|ip| IpAddress::from(*ip) == from.addr) {
                        out.push(data.to_vec());
                    }
                }
                Poll::Ready(out)
            })
            .await;
            for a in answers {
                if a.len() >= 2 {
                    let id = u16::from_be_bytes([a[0], a[1]]);
                    if let Some(tx) = self.pending.borrow_mut().remove(&id) {
                        let _ = tx.send(a);
                    }
                }
            }
        }
    }

    async fn query(&self, ns: &NetShared, server: IpAddr, name: &str, qtype: u16, wait: Duration)
        -> Result<dns::Answer, DnsError> {
        let (tx, rx) = oneshot::channel();
        let id = {
            let mut pending = self.pending.borrow_mut();
            let mut r = [0u8; 2];
            loop {
                rand_core::RngCore::fill_bytes(&mut rand_core::OsRng, &mut r);
                let id = u16::from_ne_bytes(r);
                if !pending.contains_key(&id) {
                    pending.insert(id, tx);
                    break id;
                }
            }
        };
        let q = dns::build_query(id, name, qtype);
        let sent = {
            let mut n = ns.net.borrow_mut();
            let s = n.sockets.get_mut::<udp::Socket>(self.handle);
            s.send_slice(&q, IpEndpoint::new(IpAddress::from(server), 53)).is_ok()
        };
        if !sent {
            self.pending.borrow_mut().remove(&id);
            return Err(DnsError::ServerFailure);
        }
        self.queries.set(self.queries.get() + 1);
        ns.wake.notify_one();
        let res = tokio::time::timeout(wait, rx).await;
        self.pending.borrow_mut().remove(&id);
        match res {
            Ok(Ok(msg)) => dns::parse_response(&msg, id, name, qtype),
            _ => Err(DnsError::Timeout),
        }
    }

    async fn lookup(&self, ns: &NetShared, name: &str) -> (Outcome, u32) {
        let mut last = DnsError::Timeout;
        for attempt in 0..3usize {
            let server = self.servers[attempt % self.servers.len()];
            let wait = Duration::from_millis([1500, 2500, 4000][attempt]);
            let a = async {
                if self.want_v4 { Some(self.query(ns, server, name, dns::TYPE_A, wait).await) } else { None }
            };
            let aaaa = async {
                if self.want_v6 { Some(self.query(ns, server, name, dns::TYPE_AAAA, wait).await) } else { None }
            };
            let (a, aaaa) = tokio::join!(a, aaaa);
            let mut addrs = Vec::new();
            let mut ttl = u32::MAX;
            let mut not_found = 0;
            let mut answered = 0;
            for r in [a, aaaa].into_iter().flatten() {
                answered += 1;
                match r {
                    Ok(ans) => {
                        ttl = ttl.min(ans.ttl);
                        addrs.extend(ans.addrs);
                    }
                    Err(DnsError::NotFound) => not_found += 1,
                    Err(e) => last = e,
                }
            }
            if !addrs.is_empty() {
                // IPv4 first: connects try addresses in this order.
                addrs.sort_by_key(|ip| ip.is_ipv6());
                return (Ok(addrs), ttl);
            }
            if answered > 0 && not_found == answered {
                return (Err(DnsError::NotFound), 0);
            }
        }
        (Err(last), 0)
    }

    /// Resolves |name| through the tunnel.
    pub async fn resolve(&self, ns: &NetShared, name: &str) -> Outcome {
        let name = dns::normalize_name(name)?;
        if name == "localhost" || name.ends_with(".localhost") {
            return Err(DnsError::NotFound);
        }
        let now = Instant::now();
        if let Some((exp, r)) = self.cache.borrow().get(&name) {
            if *exp > now {
                return r.clone();
            }
        }
        let existing = self.inflight.borrow().get(&name).cloned();
        if let Some(f) = existing {
            let notified = f.done.notified();
            tokio::pin!(notified);
            notified.as_mut().enable();
            if let Some(r) = f.result.borrow().clone() {
                return r;
            }
            notified.await;
            return f.result.borrow().clone().unwrap_or(Err(DnsError::Timeout));
        }
        let f = Rc::new(Inflight { done: Notify::new(), result: RefCell::new(None) });
        self.inflight.borrow_mut().insert(name.clone(), f.clone());
        let (r, rttl) = self.lookup(ns, &name).await;
        let ttl = match &r {
            // The record TTL, kept between 10 s and 5 min.
            Ok(_) => Duration::from_secs(u64::from(rttl.clamp(10, 300))),
            Err(DnsError::NotFound) => Duration::from_secs(15),
            Err(_) => Duration::ZERO,
        };
        if !ttl.is_zero() {
            let mut cache = self.cache.borrow_mut();
            if cache.len() >= MAX_CACHE {
                cache.retain(|_, (exp, _)| *exp > now);
                if cache.len() >= MAX_CACHE {
                    cache.clear();
                }
            }
            cache.insert(name.clone(), (Instant::now() + ttl, r.clone()));
        }
        *f.result.borrow_mut() = Some(r.clone());
        self.inflight.borrow_mut().remove(&name);
        f.done.notify_waiters();
        r
    }
}
