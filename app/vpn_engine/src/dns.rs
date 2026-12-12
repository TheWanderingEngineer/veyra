//! Minimal DNS wire format (RFC 1035) for the tunnel's stub resolver: A/AAAA queries out, answers in (with CNAME
//! chains and name compression), plus the responder side used by the test peer. Every name the browser asks for
//! is resolved by the config's DNS server inside the tunnel; the system resolver is never used for them.

use std::net::IpAddr;

pub const TYPE_A: u16 = 1;
pub const TYPE_CNAME: u16 = 5;
pub const TYPE_AAAA: u16 = 28;
const CLASS_IN: u16 = 1;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum DnsError {
    /// The name does not exist (NXDOMAIN) or has no address of the asked type.
    NotFound,
    /// The server failed (SERVFAIL, REFUSED, ...).
    ServerFailure,
    /// The answer did not fit in UDP (no usable records in it).
    Truncated,
    Malformed,
    Timeout,
    /// The name is not a valid host name.
    BadName,
}

/// Lower-cases and checks a host name (letters, digits, '-', '_', dots; labels of 1..63; at most 253 octets).
pub fn normalize_name(name: &str) -> Result<String, DnsError> {
    let n = name.strip_suffix('.').unwrap_or(name).to_ascii_lowercase();
    if n.is_empty() || n.len() > 253 {
        return Err(DnsError::BadName);
    }
    for label in n.split('.') {
        if label.is_empty() || label.len() > 63 {
            return Err(DnsError::BadName);
        }
        if !label.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_') {
            return Err(DnsError::BadName);
        }
    }
    Ok(n)
}

fn put_name(out: &mut Vec<u8>, name: &str) {
    for label in name.split('.') {
        out.push(label.len() as u8);
        out.extend_from_slice(label.as_bytes());
    }
    out.push(0);
}

/// A recursive query for |name| (already normalized) of |qtype|.
pub fn build_query(id: u16, name: &str, qtype: u16) -> Vec<u8> {
    let mut q = Vec::with_capacity(18 + name.len());
    q.extend_from_slice(&id.to_be_bytes());
    q.extend_from_slice(&0x0100u16.to_be_bytes()); // RD
    q.extend_from_slice(&1u16.to_be_bytes()); // QDCOUNT
    q.extend_from_slice(&[0, 0, 0, 0, 0, 0]);
    put_name(&mut q, name);
    q.extend_from_slice(&qtype.to_be_bytes());
    q.extend_from_slice(&CLASS_IN.to_be_bytes());
    q
}

fn u16_at(b: &[u8], i: usize) -> Result<u16, DnsError> {
    b.get(i..i + 2).map(|s| u16::from_be_bytes([s[0], s[1]])).ok_or(DnsError::Malformed)
}

fn u32_at(b: &[u8], i: usize) -> Result<u32, DnsError> {
    b.get(i..i + 4).map(|s| u32::from_be_bytes([s[0], s[1], s[2], s[3]])).ok_or(DnsError::Malformed)
}

/// Reads a (possibly compressed) name at |pos|; returns it lower-cased and the position after it.
fn read_name(msg: &[u8], mut pos: usize) -> Result<(String, usize), DnsError> {
    let mut name = String::new();
    let mut end = None;
    let mut jumps = 0;
    loop {
        let len = *msg.get(pos).ok_or(DnsError::Malformed)? as usize;
        if len & 0xC0 == 0xC0 {
            let ptr = (u16_at(msg, pos)? & 0x3FFF) as usize;
            if end.is_none() {
                end = Some(pos + 2);
            }
            jumps += 1;
            if jumps > 32 || ptr >= msg.len() {
                return Err(DnsError::Malformed);
            }
            pos = ptr;
            continue;
        }
        if len & 0xC0 != 0 {
            return Err(DnsError::Malformed);
        }
        pos += 1;
        if len == 0 {
            break;
        }
        let label = msg.get(pos..pos + len).ok_or(DnsError::Malformed)?;
        if !name.is_empty() {
            name.push('.');
        }
        for &b in label {
            name.push(b.to_ascii_lowercase() as char);
        }
        if name.len() > 255 {
            return Err(DnsError::Malformed);
        }
        pos += len;
    }
    Ok((name, end.unwrap_or(pos)))
}

/// Addresses of an answer and the smallest TTL among the records used.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Answer {
    pub addrs: Vec<IpAddr>,
    pub ttl: u32,
}

/// Parses the response to `build_query(id, name, qtype)`. Checks the ID, the QR bit and the question, follows CNAME
/// chains that start at |name| and collects the A/AAAA records of the chain.
pub fn parse_response(msg: &[u8], id: u16, name: &str, qtype: u16) -> Result<Answer, DnsError> {
    if msg.len() < 12 || u16_at(msg, 0)? != id {
        return Err(DnsError::Malformed);
    }
    let flags = u16_at(msg, 2)?;
    if flags & 0x8000 == 0 {
        return Err(DnsError::Malformed);
    }
    let rcode = flags & 0x000F;
    let truncated = flags & 0x0200 != 0;
    let qd = u16_at(msg, 4)?;
    let an = u16_at(msg, 6)?;
    if qd != 1 {
        return Err(DnsError::Malformed);
    }
    let (qname, mut pos) = read_name(msg, 12)?;
    if qname != name || u16_at(msg, pos)? != qtype || u16_at(msg, pos + 2)? != CLASS_IN {
        return Err(DnsError::Malformed);
    }
    pos += 4;
    match rcode {
        0 => {}
        3 => return Err(DnsError::NotFound),
        _ => return Err(DnsError::ServerFailure),
    }

    let mut chain = vec![name.to_string()];
    let mut addrs = Vec::new();
    let mut ttl = u32::MAX;
    let mut records = Vec::new();
    for _ in 0..an {
        let (owner, p) = read_name(msg, pos)?;
        let rtype = u16_at(msg, p)?;
        let rclass = u16_at(msg, p + 2)?;
        let rttl = u32_at(msg, p + 4)?;
        let rdlen = u16_at(msg, p + 8)? as usize;
        let rdata_at = p + 10;
        if msg.len() < rdata_at + rdlen {
            return Err(DnsError::Malformed);
        }
        records.push((owner, rtype, rclass, rttl, rdata_at, rdlen));
        pos = rdata_at + rdlen;
    }
    // CNAMEs may come in any order: extend the chain until it stops growing.
    loop {
        let before = chain.len();
        for (owner, rtype, rclass, rttl, at, _len) in &records {
            if *rtype == TYPE_CNAME && *rclass == CLASS_IN && chain.contains(owner) {
                let (target, _) = read_name(msg, *at)?;
                if !chain.contains(&target) && chain.len() < 16 {
                    chain.push(target);
                    ttl = ttl.min(*rttl);
                }
            }
        }
        if chain.len() == before {
            break;
        }
    }
    for (owner, rtype, rclass, rttl, at, len) in &records {
        if *rclass != CLASS_IN || !chain.contains(owner) || *rtype != qtype {
            continue;
        }
        let ip = match (*rtype, *len) {
            (TYPE_A, 4) => IpAddr::from(<[u8; 4]>::try_from(&msg[*at..*at + 4]).unwrap()),
            (TYPE_AAAA, 16) => IpAddr::from(<[u8; 16]>::try_from(&msg[*at..*at + 16]).unwrap()),
            _ => continue,
        };
        if !addrs.contains(&ip) {
            addrs.push(ip);
        }
        ttl = ttl.min(*rttl);
    }
    if addrs.is_empty() {
        return Err(if truncated { DnsError::Truncated } else { DnsError::NotFound });
    }
    Ok(Answer { addrs, ttl })
}

/// A parsed query (responder side).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Query {
    pub id: u16,
    pub name: String,
    pub qtype: u16,
}

pub fn parse_query(msg: &[u8]) -> Result<Query, DnsError> {
    if msg.len() < 12 {
        return Err(DnsError::Malformed);
    }
    let flags = u16_at(msg, 2)?;
    if flags & 0x8000 != 0 || u16_at(msg, 4)? != 1 {
        return Err(DnsError::Malformed);
    }
    let (name, pos) = read_name(msg, 12)?;
    Ok(Query { id: u16_at(msg, 0)?, name, qtype: u16_at(msg, pos)? })
}

/// A response to |q| with the given addresses (only those matching the query type are written); NXDOMAIN when
/// |nxdomain|.
pub fn build_response(q: &Query, addrs: &[IpAddr], ttl: u32, nxdomain: bool) -> Vec<u8> {
    let records: Vec<&IpAddr> = addrs
        .iter()
        .filter(|a| (q.qtype == TYPE_A && a.is_ipv4()) || (q.qtype == TYPE_AAAA && a.is_ipv6()))
        .collect();
    let mut r = Vec::with_capacity(64 + records.len() * 28);
    r.extend_from_slice(&q.id.to_be_bytes());
    let flags: u16 = 0x8180 | if nxdomain { 3 } else { 0 }; // QR, RD, RA
    r.extend_from_slice(&flags.to_be_bytes());
    r.extend_from_slice(&1u16.to_be_bytes());
    r.extend_from_slice(&(if nxdomain { 0 } else { records.len() as u16 }).to_be_bytes());
    r.extend_from_slice(&[0, 0, 0, 0]);
    put_name(&mut r, if q.name.is_empty() { "invalid" } else { &q.name });
    r.extend_from_slice(&q.qtype.to_be_bytes());
    r.extend_from_slice(&CLASS_IN.to_be_bytes());
    if !nxdomain {
        for a in records {
            r.extend_from_slice(&0xC00Cu16.to_be_bytes()); // pointer to the question name
            match a {
                IpAddr::V4(v4) => {
                    r.extend_from_slice(&TYPE_A.to_be_bytes());
                    r.extend_from_slice(&CLASS_IN.to_be_bytes());
                    r.extend_from_slice(&ttl.to_be_bytes());
                    r.extend_from_slice(&4u16.to_be_bytes());
                    r.extend_from_slice(&v4.octets());
                }
                IpAddr::V6(v6) => {
                    r.extend_from_slice(&TYPE_AAAA.to_be_bytes());
                    r.extend_from_slice(&CLASS_IN.to_be_bytes());
                    r.extend_from_slice(&ttl.to_be_bytes());
                    r.extend_from_slice(&16u16.to_be_bytes());
                    r.extend_from_slice(&v6.octets());
                }
            }
        }
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names() {
        assert_eq!(normalize_name("Example.COM.").unwrap(), "example.com");
        assert_eq!(normalize_name("_dmarc.a-b.example").unwrap(), "_dmarc.a-b.example");
        assert!(normalize_name("").is_err());
        assert!(normalize_name("a..b").is_err());
        assert!(normalize_name("bad name").is_err());
        assert!(normalize_name(&"a".repeat(64)).is_err());
        assert!(normalize_name(&format!("{}.com", "a.".repeat(130))).is_err());
    }

    #[test]
    fn query_roundtrip_through_responder() {
        let q = build_query(0x1234, "www.example.com", TYPE_A);
        let parsed = parse_query(&q).unwrap();
        assert_eq!(parsed, Query { id: 0x1234, name: "www.example.com".into(), qtype: TYPE_A });
        let addrs: Vec<IpAddr> = vec!["93.184.216.34".parse().unwrap(), "2001:db8::1".parse().unwrap()];
        let resp = build_response(&parsed, &addrs, 300, false);
        let a = parse_response(&resp, 0x1234, "www.example.com", TYPE_A).unwrap();
        assert_eq!(a.addrs, vec!["93.184.216.34".parse::<IpAddr>().unwrap()]);
        assert_eq!(a.ttl, 300);

        let q6 = parse_query(&build_query(7, "www.example.com", TYPE_AAAA)).unwrap();
        let a6 = parse_response(&build_response(&q6, &addrs, 60, false), 7, "www.example.com", TYPE_AAAA).unwrap();
        assert_eq!(a6.addrs, vec!["2001:db8::1".parse::<IpAddr>().unwrap()]);
    }

    #[test]
    fn errors() {
        let q = parse_query(&build_query(9, "nope.example", TYPE_A)).unwrap();
        let nx = build_response(&q, &[], 0, true);
        assert_eq!(parse_response(&nx, 9, "nope.example", TYPE_A), Err(DnsError::NotFound));
        // Wrong ID / wrong question / not a response.
        let ok = build_response(&q, &["1.2.3.4".parse().unwrap()], 5, false);
        assert_eq!(parse_response(&ok, 10, "nope.example", TYPE_A), Err(DnsError::Malformed));
        assert_eq!(parse_response(&ok, 9, "other.example", TYPE_A), Err(DnsError::Malformed));
        assert_eq!(parse_response(&build_query(9, "nope.example", TYPE_A), 9, "nope.example", TYPE_A),
                   Err(DnsError::Malformed));
        // Empty answer = no address of that type.
        let empty = build_response(&q, &["2001:db8::1".parse().unwrap()], 5, false);
        assert_eq!(parse_response(&empty, 9, "nope.example", TYPE_A), Err(DnsError::NotFound));
        // Garbage never panics.
        for n in 0..ok.len() {
            let _ = parse_response(&ok[..n], 9, "nope.example", TYPE_A);
        }
        let mut loopy = ok.clone();
        loopy[12] = 0xC0;
        loopy[13] = 12;
        assert!(parse_response(&loopy, 9, "nope.example", TYPE_A).is_err());
    }

    #[test]
    fn follows_cname_chains() {
        // Hand-built: www.example.com CNAME edge.cdn.example, edge.cdn.example A 192.0.2.10, plus an unrelated A.
        let mut m = Vec::new();
        m.extend_from_slice(&[0, 5, 0x81, 0x80, 0, 1, 0, 3, 0, 0, 0, 0]);
        put_name(&mut m, "www.example.com");
        m.extend_from_slice(&[0, 1, 0, 1]);
        // Unrelated record first (must be ignored).
        put_name(&mut m, "evil.example");
        m.extend_from_slice(&[0, 1, 0, 1, 0, 0, 0, 9, 0, 4, 6, 6, 6, 6]);
        // A record of the CNAME target before the CNAME itself.
        put_name(&mut m, "edge.cdn.example");
        m.extend_from_slice(&[0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 0, 2, 10]);
        m.extend_from_slice(&[0xC0, 12]); // owner = question name
        m.extend_from_slice(&[0, 5, 0, 1, 0, 0, 0, 20]);
        let mut target = Vec::new();
        put_name(&mut target, "edge.cdn.example");
        m.extend_from_slice(&(target.len() as u16).to_be_bytes());
        m.extend_from_slice(&target);
        let a = parse_response(&m, 5, "www.example.com", TYPE_A).unwrap();
        assert_eq!(a.addrs, vec!["192.0.2.10".parse::<IpAddr>().unwrap()]);
        assert_eq!(a.ttl, 20);
    }
}
