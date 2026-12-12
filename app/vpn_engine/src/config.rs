//! The tunnel configuration of an `up` command (docs/bridge/vpn_engine.md), parsed and validated.
//!
//! Keys arrive as base64 strings over the control pipe and are decoded straight into fixed arrays that are
//! wiped when dropped; nothing in this module logs or formats a key.

use std::fmt;
use std::net::{IpAddr, Ipv4Addr, Ipv6Addr};

use base64::Engine as _;
use serde::Deserialize;
use zeroize::{Zeroize, Zeroizing};

/// An IP network (address + prefix length), e.g. `10.64.0.2/32` or `::/0`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Cidr {
    pub addr: IpAddr,
    pub prefix: u8,
}

impl Cidr {
    pub fn parse(s: &str) -> Result<Cidr, String> {
        let s = s.trim();
        let (a, p) = match s.split_once('/') {
            Some((a, p)) => (a, Some(p)),
            None => (s, None),
        };
        let addr: IpAddr = a.parse().map_err(|_| format!("not an IP address: {a:?}"))?;
        let max = if addr.is_ipv4() { 32 } else { 128 };
        let prefix = match p {
            Some(p) => p.parse::<u8>().ok().filter(|p| *p <= max).ok_or_else(|| format!("bad prefix length in {s:?}"))?,
            None => max,
        };
        Ok(Cidr { addr, prefix })
    }

    pub fn contains(&self, ip: IpAddr) -> bool {
        match (self.addr, ip) {
            (IpAddr::V4(net), IpAddr::V4(ip)) => {
                if self.prefix == 0 {
                    return true;
                }
                let mask = u32::MAX << (32 - u32::from(self.prefix));
                (u32::from(net) & mask) == (u32::from(ip) & mask)
            }
            (IpAddr::V6(net), IpAddr::V6(ip)) => {
                if self.prefix == 0 {
                    return true;
                }
                let mask = u128::MAX << (128 - u32::from(self.prefix));
                (u128::from(net) & mask) == (u128::from(ip) & mask)
            }
            _ => false,
        }
    }
}

impl fmt::Display for Cidr {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}/{}", self.addr, self.prefix)
    }
}

/// A 32-byte WireGuard key; wiped on drop, never printed.
#[derive(Clone)]
pub struct Key(pub [u8; 32]);

impl Drop for Key {
    fn drop(&mut self) {
        self.0.zeroize();
    }
}

impl fmt::Debug for Key {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("Key(<redacted>)")
    }
}

impl Key {
    /// Standard base64 (44 characters, as in WireGuard .conf files).
    pub fn from_base64(s: &str) -> Result<Key, String> {
        let mut raw = Zeroizing::new(
            base64::engine::general_purpose::STANDARD.decode(s.trim().as_bytes()).map_err(|_| "not base64".to_string())?,
        );
        if raw.len() != 32 {
            raw.zeroize();
            return Err("a key must be 32 bytes".into());
        }
        let mut k = [0u8; 32];
        k.copy_from_slice(&raw);
        Ok(Key(k))
    }

    pub fn to_base64(&self) -> String {
        base64::engine::general_purpose::STANDARD.encode(self.0)
    }
}

/// Where the peer listens: an IP endpoint, or a host name resolved with the system resolver (the tunnel cannot
/// resolve its own endpoint).
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Endpoint {
    Ip(std::net::SocketAddr),
    Host(String, u16),
}

impl Endpoint {
    pub fn parse(s: &str) -> Result<Endpoint, String> {
        let s = s.trim();
        if let Ok(sa) = s.parse::<std::net::SocketAddr>() {
            if sa.port() == 0 {
                return Err("endpoint port must not be 0".into());
            }
            return Ok(Endpoint::Ip(sa));
        }
        let (host, port) = s.rsplit_once(':').ok_or_else(|| format!("endpoint needs host:port: {s:?}"))?;
        let port: u16 = port.parse().ok().filter(|p| *p != 0).ok_or_else(|| format!("bad endpoint port: {s:?}"))?;
        if host.is_empty() || host.len() > 253 || host.starts_with('[') {
            return Err(format!("bad endpoint host: {s:?}"));
        }
        if !host.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'.' || b == b'_') {
            return Err(format!("bad endpoint host: {s:?}"));
        }
        Ok(Endpoint::Host(host.to_ascii_lowercase(), port))
    }
}

/// The wire form of `config` in `{"cmd":"up","config":{...}}`.
#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WireConfig {
    pub private_key: Zeroizing<String>,
    #[serde(default)]
    pub address: Vec<String>,
    #[serde(default)]
    pub dns: Vec<String>,
    pub peer: WirePeer,
    #[serde(default)]
    pub mtu: Option<u16>,
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
pub struct WirePeer {
    pub public_key: String,
    #[serde(default)]
    pub preshared_key: Option<Zeroizing<String>>,
    pub endpoint: String,
    #[serde(default)]
    pub allowed_ips: Vec<String>,
    #[serde(default)]
    pub keepalive: Option<u16>,
}

/// Default MTU of WireGuard tunnels (and of every provider config seen so far).
pub const DEFAULT_MTU: u16 = 1420;

/// A validated tunnel configuration.
pub struct TunnelConfig {
    pub private_key: Key,
    pub peer_public_key: Key,
    pub preshared_key: Option<Key>,
    pub endpoint: Endpoint,
    /// Our addresses inside the tunnel (at most one IPv4 and one IPv6 are used).
    pub addr_v4: Option<Ipv4Addr>,
    pub addr_v6: Option<Ipv6Addr>,
    pub dns: Vec<IpAddr>,
    pub allowed_ips: Vec<Cidr>,
    /// PersistentKeepalive in seconds, only when the config asks for one (an idle tunnel then sends nothing; a dead
    /// server is noticed from requests that get no answer, see engine.rs).
    pub keepalive: Option<u16>,
    pub mtu: u16,
}

impl fmt::Debug for TunnelConfig {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.debug_struct("TunnelConfig")
            .field("endpoint", &self.endpoint)
            .field("addr_v4", &self.addr_v4)
            .field("addr_v6", &self.addr_v6)
            .field("dns", &self.dns)
            .field("allowed_ips", &self.allowed_ips)
            .field("keepalive", &self.keepalive)
            .field("mtu", &self.mtu)
            .finish_non_exhaustive()
    }
}

impl TunnelConfig {
    pub fn from_wire(w: WireConfig) -> Result<TunnelConfig, String> {
        let private_key = Key::from_base64(&w.private_key).map_err(|e| format!("private_key: {e}"))?;
        let peer_public_key = Key::from_base64(&w.peer.public_key).map_err(|e| format!("peer.public_key: {e}"))?;
        let preshared_key = match &w.peer.preshared_key {
            Some(s) if !s.trim().is_empty() => {
                Some(Key::from_base64(s).map_err(|e| format!("peer.preshared_key: {e}"))?)
            }
            _ => None,
        };
        let endpoint = Endpoint::parse(&w.peer.endpoint).map_err(|e| format!("peer.endpoint: {e}"))?;

        let mut addr_v4 = None;
        let mut addr_v6 = None;
        for a in &w.address {
            let c = Cidr::parse(a).map_err(|e| format!("address: {e}"))?;
            match c.addr {
                IpAddr::V4(v4) if addr_v4.is_none() => {
                    if v4.is_unspecified() || v4.is_multicast() || v4.is_broadcast() || v4.is_loopback() {
                        return Err(format!("address: not usable: {a}"));
                    }
                    addr_v4 = Some(v4)
                }
                IpAddr::V6(v6) if addr_v6.is_none() => {
                    if v6.is_unspecified() || v6.is_multicast() || v6.is_loopback() {
                        return Err(format!("address: not usable: {a}"));
                    }
                    addr_v6 = Some(v6)
                }
                _ => {} // Extra addresses of the same family are not needed for outgoing connections.
            }
        }
        if addr_v4.is_none() && addr_v6.is_none() {
            return Err("address: at least one tunnel address is required".into());
        }

        let mut dns = Vec::new();
        for d in &w.dns {
            // Configs may list search domains next to servers ("DNS = 10.64.0.1, example.com"): skip names.
            if let Ok(ip) = d.trim().parse::<IpAddr>() {
                if ip.is_unspecified() || ip.is_multicast() || ip.is_loopback() {
                    return Err(format!("dns: not usable: {d}"));
                }
                dns.push(ip);
            }
        }
        // Only servers reachable through the tunnel are any good (the engine never resolves outside it).
        dns.retain(|ip| (ip.is_ipv4() && addr_v4.is_some()) || (ip.is_ipv6() && addr_v6.is_some()));
        if dns.is_empty() {
            return Err("dns: at least one DNS server reachable in the tunnel is required".into());
        }
        dns.truncate(4);

        let mut allowed_ips = Vec::new();
        for a in &w.peer.allowed_ips {
            allowed_ips.push(Cidr::parse(a).map_err(|e| format!("peer.allowed_ips: {e}"))?);
        }
        if allowed_ips.is_empty() {
            return Err("peer.allowed_ips: empty (nothing would go through the tunnel)".into());
        }
        for d in &dns {
            if !allowed_ips.iter().any(|c| c.contains(*d)) {
                return Err(format!("dns: {d} is outside peer.allowed_ips"));
            }
        }

        let mtu = w.mtu.unwrap_or(DEFAULT_MTU);
        if !(1280..=1500).contains(&mtu) {
            return Err(format!("mtu: {mtu} is outside 1280..1500"));
        }
        let keepalive = match w.peer.keepalive {
            Some(0) | None => None,
            Some(k) => Some(k.clamp(10, 3600)),
        };

        Ok(TunnelConfig {
            private_key,
            peer_public_key,
            preshared_key,
            endpoint,
            addr_v4,
            addr_v6,
            dns,
            allowed_ips,
            keepalive,
            mtu,
        })
    }

    /// Whether a destination may be reached through this tunnel: a unicast address of a family we have an address
    /// for, inside the peer's allowed IPs. Anything else is refused (never sent outside the tunnel).
    pub fn may_route(&self, ip: IpAddr) -> bool {
        let usable = match ip {
            IpAddr::V4(v4) => {
                self.addr_v4.is_some()
                    && !(v4.is_unspecified() || v4.is_loopback() || v4.is_multicast() || v4.is_broadcast())
                    && v4.octets()[0] != 0
            }
            IpAddr::V6(v6) => {
                self.addr_v6.is_some()
                    && !(v6.is_unspecified() || v6.is_loopback() || v6.is_multicast())
                    && v6.to_ipv4_mapped().is_none()
            }
        };
        usable && self.allowed_ips.iter().any(|c| c.contains(ip))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn key(b: u8) -> String {
        base64::engine::general_purpose::STANDARD.encode([b; 32])
    }

    fn wire(json: serde_json::Value) -> Result<TunnelConfig, String> {
        let w: WireConfig = serde_json::from_value(json).map_err(|e| e.to_string())?;
        TunnelConfig::from_wire(w)
    }

    fn base() -> serde_json::Value {
        serde_json::json!({
            "private_key": key(1),
            "address": ["10.64.0.2/32", "fc00:bbbb::2/128"],
            "dns": ["10.64.0.1"],
            "peer": {"public_key": key(2), "endpoint": "198.51.100.7:51820", "allowed_ips": ["0.0.0.0/0", "::/0"]}
        })
    }

    #[test]
    fn parses_a_full_config() {
        let c = wire(base()).unwrap();
        assert_eq!(c.addr_v4, Some("10.64.0.2".parse().unwrap()));
        assert_eq!(c.addr_v6, Some("fc00:bbbb::2".parse().unwrap()));
        assert_eq!(c.endpoint, Endpoint::Ip("198.51.100.7:51820".parse().unwrap()));
        assert_eq!(c.mtu, DEFAULT_MTU);
        assert_eq!(c.keepalive, None);
        assert_eq!(c.private_key.0, [1; 32]);
        assert!(c.preshared_key.is_none());
    }

    #[test]
    fn debug_output_never_shows_keys() {
        let c = wire(base()).unwrap();
        let s = format!("{c:?} {:?}", c.private_key);
        assert!(!s.contains(&key(1)) && !s.contains("[1, 1"));
        assert!(s.contains("redacted") || !s.contains("private_key"));
    }

    #[test]
    fn rejects_bad_keys_and_fields() {
        let mut j = base();
        j["private_key"] = "short".into();
        assert!(wire(j).unwrap_err().contains("private_key"));
        let mut j = base();
        j["peer"]["public_key"] = base64::engine::general_purpose::STANDARD.encode([0u8; 31]).into();
        assert!(wire(j).unwrap_err().contains("public_key"));
        let mut j = base();
        j["surprise"] = 1.into();
        assert!(wire(j).is_err());
    }

    #[test]
    fn requires_dns_inside_the_tunnel() {
        let mut j = base();
        j["dns"] = serde_json::json!([]);
        assert!(wire(j).unwrap_err().contains("dns"));
        let mut j = base();
        j["dns"] = serde_json::json!(["10.64.0.1", "example.com"]);
        assert_eq!(wire(j).unwrap().dns.len(), 1);
        let mut j = base();
        j["peer"]["allowed_ips"] = serde_json::json!(["192.168.5.0/24"]);
        assert!(wire(j).unwrap_err().contains("outside"));
        // A v6 DNS server without a v6 tunnel address is dropped.
        let mut j = base();
        j["address"] = serde_json::json!(["10.64.0.2/32"]);
        j["dns"] = serde_json::json!(["fc00::1"]);
        assert!(wire(j).is_err());
    }

    #[test]
    fn endpoints() {
        assert_eq!(Endpoint::parse("[2001:db8::1]:51820").unwrap(), Endpoint::Ip("[2001:db8::1]:51820".parse().unwrap()));
        assert_eq!(Endpoint::parse("se-got-wg-001.relays.example:51820").unwrap(),
                   Endpoint::Host("se-got-wg-001.relays.example".into(), 51820));
        assert!(Endpoint::parse("1.2.3.4").is_err());
        assert!(Endpoint::parse("1.2.3.4:0").is_err());
        assert!(Endpoint::parse("bad host:1").is_err());
    }

    #[test]
    fn routing_rules() {
        let c = wire(base()).unwrap();
        assert!(c.may_route("93.184.216.34".parse().unwrap()));
        assert!(c.may_route("2606:2800:220:1::1".parse().unwrap()));
        assert!(!c.may_route("127.0.0.1".parse().unwrap()));
        assert!(!c.may_route("0.0.0.0".parse().unwrap()));
        assert!(!c.may_route("224.0.0.1".parse().unwrap()));
        assert!(!c.may_route("::ffff:1.2.3.4".parse().unwrap()));
        let mut j = base();
        j["address"] = serde_json::json!(["10.64.0.2/32"]);
        let c4 = wire(j).unwrap();
        assert!(!c4.may_route("2606:2800:220:1::1".parse().unwrap()), "no IPv6 escapes without a v6 address");
        let mut j = base();
        j["peer"]["allowed_ips"] = serde_json::json!(["10.0.0.0/8"]);
        j["dns"] = serde_json::json!(["10.64.0.1"]);
        let c = wire(j).unwrap();
        assert!(c.may_route("10.1.2.3".parse().unwrap()));
        assert!(!c.may_route("8.8.8.8".parse().unwrap()));
    }

    #[test]
    fn cidr() {
        let c = Cidr::parse("10.0.0.0/8").unwrap();
        assert!(c.contains("10.255.1.1".parse().unwrap()));
        assert!(!c.contains("11.0.0.1".parse().unwrap()));
        assert!(Cidr::parse("::/0").unwrap().contains("::1".parse().unwrap()));
        assert!(Cidr::parse("1.2.3.4/33").is_err());
        assert_eq!(Cidr::parse("1.2.3.4").unwrap().prefix, 32);
    }

    #[test]
    fn keepalive_and_mtu() {
        let mut j = base();
        j["peer"]["keepalive"] = 5.into();
        j["mtu"] = 1280.into();
        let c = wire(j).unwrap();
        assert_eq!(c.keepalive, Some(10));
        let mut j = base();
        j["peer"]["keepalive"] = 25.into();
        assert_eq!(wire(j).unwrap().keepalive, Some(25));
        let mut j = base();
        j["peer"]["keepalive"] = 0.into();
        assert_eq!(wire(j).unwrap().keepalive, None);
        assert_eq!(c.mtu, 1280);
        let mut j = base();
        j["mtu"] = 9000.into();
        assert!(wire(j).is_err());
    }
}
