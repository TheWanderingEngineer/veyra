//! "Only Veyra may use the proxy" (docs/bridge/vpn_engine.md, Security).
//!
//! Chromium's SOCKS5 client cannot authenticate (no username/password, no TLS), so a per-launch secret cannot be
//! presented by the browser's network stack. Instead every accepted connection is attributed to the process that
//! owns the client end of the loopback TCP connection, and accepted only when that process is
//!   * the engine's parent (the Veyra browser process that started it, which owns the control pipe), or
//!   * a direct child of that parent running the same executable (Windows: the same veyra.exe; macOS: any
//!     executable inside the parent's Veyra.app bundle, i.e. the "Veyra Helper" processes: the network service).
//! Anything else (other programs, other users, another Veyra instance) is closed before a single SOCKS byte is
//! answered. Ancestry is checked against the live parent: on Windows the engine holds a handle to its parent, so
//! the parent's PID cannot be reused while the engine runs, and a child must have been created after the parent;
//! on macOS the candidates are taken from the parent's current list of children.
//!
//! Windows: GetExtendedTcpTable(TCP_TABLE_OWNER_PID_CONNECTIONS) maps the client's (address, port) to a PID.
//! macOS: proc_listchildpids + proc_pidfdinfo(PROC_PIDFDSOCKETINFO) find the process holding that socket.
//! Results are cached per process instance (PID + start time).

use std::net::SocketAddr;

#[derive(Debug)]
pub struct Rejected(pub String);

pub struct PeerGuard {
    imp: imp::Guard,
}

impl PeerGuard {
    /// Reads who the parent is. Fails when the parent cannot be identified (then nothing may connect).
    pub fn new() -> Result<PeerGuard, String> {
        Ok(PeerGuard { imp: imp::Guard::new()? })
    }

    /// |client| = the connection's remote address (the client's socket), |server| = our listening address.
    pub fn check(&self, client: SocketAddr, server: SocketAddr) -> Result<u32, Rejected> {
        if !client.ip().is_loopback() {
            return Err(Rejected("not a loopback client".into()));
        }
        self.imp.check(client, server)
    }

    pub fn parent_pid(&self) -> u32 {
        self.imp.parent_pid
    }
}

#[cfg(windows)]
mod imp {
    use super::Rejected;
    use crate::sys::win::*;
    use std::cell::RefCell;
    use std::collections::HashMap;
    use std::net::{IpAddr, SocketAddr};

    pub struct Guard {
        own_pid: u32,
        pub parent_pid: u32,
        parent: Process,
        parent_path: String,
        cache: RefCell<HashMap<(u32, u64), bool>>,
    }

    impl Guard {
        pub fn new() -> Result<Guard, String> {
            let own_pid = current_pid();
            let parent_pid = parent_pid_of(own_pid).ok_or("cannot find the parent process")?;
            let parent = Process::open(parent_pid, true).ok_or("cannot open the parent process")?;
            let own = Process::current();
            if parent.created() > own.created() {
                return Err("the parent process has exited".into());
            }
            let parent_path = parent.image_path().ok_or("cannot read the parent's executable path")?.to_lowercase();
            // The handle stays open for the engine's lifetime: the parent's PID cannot be reused meanwhile.
            crate::sys::win::watch_process_exit(&parent);
            Ok(Guard { own_pid, parent_pid, parent, parent_path, cache: RefCell::new(HashMap::new()) })
        }

        pub fn check(&self, client: SocketAddr, server: SocketAddr) -> Result<u32, Rejected> {
            let (IpAddr::V4(cip), IpAddr::V4(sip)) = (client.ip(), server.ip()) else {
                return Err(Rejected("IPv6 clients are not served".into()));
            };
            let pid = tcp_owner_pid(cip, client.port(), sip, server.port())
                .ok_or_else(|| Rejected("connection owner not found".into()))?;
            if pid == self.own_pid || pid == self.parent_pid {
                return Ok(pid);
            }
            let p = Process::open(pid, false).ok_or_else(|| Rejected(format!("cannot open process {pid}")))?;
            let key = (pid, p.created());
            if let Some(ok) = self.cache.borrow().get(&key) {
                return if *ok { Ok(pid) } else { Err(Rejected(format!("process {pid} is not Veyra"))) };
            }
            let ok = parent_pid_of(pid) == Some(self.parent_pid)
                && p.created() >= self.parent.created()
                && p.image_path().map(|s| s.to_lowercase()) == Some(self.parent_path.clone());
            let mut cache = self.cache.borrow_mut();
            if cache.len() > 256 {
                cache.clear();
            }
            cache.insert(key, ok);
            if ok {
                Ok(pid)
            } else {
                Err(Rejected(format!("process {pid} is not Veyra")))
            }
        }
    }
}

#[cfg(target_os = "macos")]
mod imp {
    use super::Rejected;
    use crate::sys::mac::*;
    use std::cell::{Cell, RefCell};
    use std::collections::HashMap;
    use std::net::SocketAddr;

    pub struct Guard {
        own_pid: u32,
        pub parent_pid: u32,
        /// The parent's executable, and the bundle (".../Veyra.app/") it is in, if any.
        parent_path: String,
        bundle: Option<String>,
        last_hit: Cell<u32>,
        cache: RefCell<HashMap<(u32, u64), bool>>,
    }

    impl Guard {
        pub fn new() -> Result<Guard, String> {
            let own_pid = std::process::id();
            let parent_pid = unsafe { libc::getppid() } as u32;
            if parent_pid <= 1 {
                return Err("no parent process".into());
            }
            let parent_path = pid_path(parent_pid).ok_or("cannot read the parent's executable path")?;
            let bundle = parent_path.find(".app/Contents/").map(|i| parent_path[..i + 5].to_string());
            crate::sys::mac::watch_parent(parent_pid);
            Ok(Guard {
                own_pid,
                parent_pid,
                parent_path,
                bundle,
                last_hit: Cell::new(0),
                cache: RefCell::new(HashMap::new()),
            })
        }

        fn is_veyra_child(&self, pid: u32) -> bool {
            let Some(info) = bsd_info(pid) else { return false };
            let key = (pid, info.start_us);
            if let Some(ok) = self.cache.borrow().get(&key) {
                return *ok;
            }
            let ok = info.ppid == self.parent_pid
                && match pid_path(pid) {
                    Some(p) => match &self.bundle {
                        Some(b) => p.starts_with(b.as_str()),
                        None => p == self.parent_path,
                    },
                    None => false,
                };
            let mut cache = self.cache.borrow_mut();
            if cache.len() > 256 {
                cache.clear();
            }
            cache.insert(key, ok);
            ok
        }

        pub fn check(&self, client: SocketAddr, server: SocketAddr) -> Result<u32, Rejected> {
            let mut candidates = vec![self.last_hit.get(), self.parent_pid, self.own_pid];
            candidates.extend(child_pids(self.parent_pid));
            let mut seen = Vec::with_capacity(candidates.len());
            for pid in candidates {
                if pid == 0 || seen.contains(&pid) {
                    continue;
                }
                seen.push(pid);
                if !owns_tcp_socket(pid, client, server) {
                    continue;
                }
                if pid == self.parent_pid || pid == self.own_pid || self.is_veyra_child(pid) {
                    self.last_hit.set(pid);
                    return Ok(pid);
                }
                return Err(Rejected(format!("process {pid} is not Veyra")));
            }
            Err(Rejected("connection owner is not a Veyra process".into()))
        }
    }
}

#[cfg(not(any(windows, target_os = "macos")))]
mod imp {
    use super::Rejected;
    use std::net::SocketAddr;

    /// Other platforms are not supported: fail closed.
    pub struct Guard {
        pub parent_pid: u32,
    }

    impl Guard {
        pub fn new() -> Result<Guard, String> {
            Ok(Guard { parent_pid: 0 })
        }
        pub fn check(&self, _c: SocketAddr, _s: SocketAddr) -> Result<u32, Rejected> {
            Err(Rejected("peer checks are not implemented on this platform".into()))
        }
    }
}
