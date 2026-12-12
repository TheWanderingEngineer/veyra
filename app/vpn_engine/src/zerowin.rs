//! Works around a smoltcp 0.14 behaviour that can stall a TCP connection for good.
//!
//! When the far side's receive window is 0, smoltcp sends a zero-window probe that carries one new byte and counts
//! that byte as sent. Its later ACKs then carry a sequence number past the far side's RCV.NXT. A receiver whose window
//! is still 0 must not accept such a segment (RFC 9293 3.10.7.4), so it ignores the acknowledgement in it; smoltcp
//! (and Linux) drop it entirely. If the far side is itself waiting for those ACKs before it can read (both directions
//! full at once: an echo, a busy WebSocket, a big upload answered with a big download), neither side moves again.
//! Seen in the engine tests as a 5 MB echo that stopped after about 1 MB.
//!
//! Fix, on the packets only: while the far side advertises a zero window, our outgoing segments of that connection
//! are replaced by a pure ACK at exactly the far side's RCV.NXT (always acceptable, so the ACK gets through), and a
//! probe that carried data is followed by a classic window probe one below RCV.NXT (out of window, so the far side
//! answers with its current window, as Linux probes do). smoltcp's own state is untouched: the byte it believes it
//! sent is resent by its normal recovery once the window opens.

use std::collections::HashMap;
use std::net::IpAddr;

use smoltcp::wire::{IpAddress, Ipv4Packet, Ipv6Packet, TcpPacket, TcpSeqNumber};

const FIN: u8 = 0x01;
const SYN: u8 = 0x02;
const RST: u8 = 0x04;
const ACK: u8 = 0x10;

/// Most connections tracked at once (a zero window is short-lived; beyond this the oldest state is dropped).
const MAX_FLOWS: usize = 4096;

/// (our address, our port, far address, far port).
type Flow = (IpAddr, u16, IpAddr, u16);

#[derive(Default)]
pub struct ZeroWindows {
    /// Connections whose far side last advertised a zero window, with the far side's acknowledgement number.
    far_ack: HashMap<Flow, u32>,
    pub rewritten: u64,
}

struct Tcp {
    src: IpAddr,
    dst: IpAddr,
    sport: u16,
    dport: u16,
    seq: u32,
    ack: u32,
    flags: u8,
    win: u16,
    /// Offset of the TCP header and of the payload in the packet.
    tcp_at: usize,
    payload_at: usize,
    payload_len: usize,
}

fn parse(p: &[u8]) -> Option<Tcp> {
    let (src, dst, tcp_at, end) = match p.first()? >> 4 {
        4 => {
            if p.len() < 20 || p[9] != 6 {
                return None;
            }
            let ihl = ((p[0] & 0x0F) as usize) * 4;
            let total = u16::from_be_bytes([p[2], p[3]]) as usize;
            let frag = u16::from_be_bytes([p[6], p[7]]) & 0x3FFF;
            if ihl < 20 || total > p.len() || total < ihl + 20 || frag != 0 {
                return None;
            }
            let s: [u8; 4] = p[12..16].try_into().ok()?;
            let d: [u8; 4] = p[16..20].try_into().ok()?;
            (IpAddr::from(s), IpAddr::from(d), ihl, total)
        }
        6 => {
            if p.len() < 60 || p[6] != 6 {
                return None;
            }
            let total = 40 + u16::from_be_bytes([p[4], p[5]]) as usize;
            if total > p.len() || total < 60 {
                return None;
            }
            let s: [u8; 16] = p[8..24].try_into().ok()?;
            let d: [u8; 16] = p[24..40].try_into().ok()?;
            (IpAddr::from(s), IpAddr::from(d), 40, total)
        }
        _ => return None,
    };
    let t = &p[tcp_at..end];
    let doff = ((t[12] >> 4) as usize) * 4;
    if doff < 20 || doff > t.len() {
        return None;
    }
    Some(Tcp {
        src,
        dst,
        sport: u16::from_be_bytes([t[0], t[1]]),
        dport: u16::from_be_bytes([t[2], t[3]]),
        seq: u32::from_be_bytes([t[4], t[5], t[6], t[7]]),
        ack: u32::from_be_bytes([t[8], t[9], t[10], t[11]]),
        flags: t[13],
        win: u16::from_be_bytes([t[14], t[15]]),
        tcp_at,
        payload_at: tcp_at + doff,
        payload_len: end - tcp_at - doff,
    })
}

/// a > b in sequence space.
fn seq_after(a: u32, b: u32) -> bool {
    (a.wrapping_sub(b) as i32) > 0
}

impl ZeroWindows {
    /// Every decrypted packet, before smoltcp sees it.
    pub fn inbound(&mut self, p: &[u8]) {
        let Some(t) = parse(p) else { return };
        let flow = (t.dst, t.dport, t.src, t.sport);
        if t.flags & (RST | SYN) != 0 || t.flags & ACK == 0 || t.win != 0 {
            if !self.far_ack.is_empty() {
                self.far_ack.remove(&flow);
            }
            return;
        }
        if self.far_ack.len() >= MAX_FLOWS && !self.far_ack.contains_key(&flow) {
            self.far_ack.clear();
        }
        self.far_ack.insert(flow, t.ack);
    }

    /// Every packet smoltcp sends. Returns the packets to send instead, if any.
    pub fn outbound(&mut self, p: &[u8]) -> Option<Vec<Vec<u8>>> {
        if self.far_ack.is_empty() {
            return None;
        }
        let t = parse(p)?;
        if t.flags & (SYN | RST | FIN) != 0 || t.flags & ACK == 0 {
            return None;
        }
        let far_ack = *self.far_ack.get(&(t.src, t.sport, t.dst, t.dport))?;
        if t.payload_len == 0 && !seq_after(t.seq, far_ack) {
            return None; // Already acceptable.
        }
        self.rewritten += 1;
        let mut out = vec![header_only(p, &t, far_ack)?];
        if t.payload_len > 0 {
            out.push(header_only(p, &t, far_ack.wrapping_sub(1))?);
        }
        Some(out)
    }
}

/// A copy of the IP + TCP headers of |p| without payload, with sequence number |seq| and fresh checksums.
fn header_only(p: &[u8], t: &Tcp, seq: u32) -> Option<Vec<u8>> {
    let mut v = p[..t.payload_at].to_vec();
    let ip_len = v.len();
    match (t.src, t.dst) {
        (IpAddr::V4(s), IpAddr::V4(d)) => {
            let mut ip = Ipv4Packet::new_unchecked(&mut v[..]);
            ip.set_total_len(ip_len as u16);
            ip.fill_checksum();
            let mut tcp = TcpPacket::new_unchecked(&mut v[t.tcp_at..]);
            tcp.set_seq_number(TcpSeqNumber(seq as i32));
            tcp.fill_checksum(&IpAddress::Ipv4(s), &IpAddress::Ipv4(d));
        }
        (IpAddr::V6(s), IpAddr::V6(d)) => {
            let mut ip = Ipv6Packet::new_unchecked(&mut v[..]);
            ip.set_payload_len((ip_len - 40) as u16);
            let mut tcp = TcpPacket::new_unchecked(&mut v[t.tcp_at..]);
            tcp.set_seq_number(TcpSeqNumber(seq as i32));
            tcp.fill_checksum(&IpAddress::Ipv6(s), &IpAddress::Ipv6(d));
        }
        _ => return None,
    }
    Some(v)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::Ipv4Addr;

    fn pkt(src: [u8; 4], dst: [u8; 4], sport: u16, dport: u16, seq: u32, ack: u32, win: u16, payload: &[u8]) -> Vec<u8> {
        let mut v = vec![0u8; 40 + payload.len()];
        v[0] = 0x45;
        v[2..4].copy_from_slice(&((40 + payload.len()) as u16).to_be_bytes());
        v[8] = 64;
        v[9] = 6;
        v[12..16].copy_from_slice(&src);
        v[16..20].copy_from_slice(&dst);
        let t = &mut v[20..];
        t[0..2].copy_from_slice(&sport.to_be_bytes());
        t[2..4].copy_from_slice(&dport.to_be_bytes());
        t[4..8].copy_from_slice(&seq.to_be_bytes());
        t[8..12].copy_from_slice(&ack.to_be_bytes());
        t[12] = 5 << 4;
        t[13] = ACK;
        t[14..16].copy_from_slice(&win.to_be_bytes());
        v[40..].copy_from_slice(payload);
        let mut ip = Ipv4Packet::new_unchecked(&mut v[..]);
        ip.fill_checksum();
        let mut tcp = TcpPacket::new_unchecked(&mut v[20..]);
        tcp.fill_checksum(&IpAddress::Ipv4(Ipv4Addr::from(src)), &IpAddress::Ipv4(Ipv4Addr::from(dst)));
        v
    }

    const US: [u8; 4] = [10, 77, 0, 2];
    const FAR: [u8; 4] = [10, 77, 0, 1];

    #[test]
    fn ack_past_a_zero_window_is_pulled_back() {
        let mut z = ZeroWindows::default();
        // Nothing tracked: untouched.
        assert!(z.outbound(&pkt(US, FAR, 40000, 7, 1004, 500, 100, &[])).is_none());
        // The far side acknowledged up to 1000 and has no room.
        z.inbound(&pkt(FAR, US, 7, 40000, 500, 1000, 0, &[]));
        // A pure ACK at 1000: fine as it is.
        assert!(z.outbound(&pkt(US, FAR, 40000, 7, 1000, 500, 100, &[])).is_none());
        // Another connection: untouched.
        assert!(z.outbound(&pkt(US, FAR, 40001, 7, 1004, 500, 100, &[])).is_none());
        // A pure ACK at 1004 (after earlier probes): moved to 1000.
        let r = z.outbound(&pkt(US, FAR, 40000, 7, 1004, 600, 100, &[])).unwrap();
        assert_eq!(r.len(), 1);
        let t = parse(&r[0]).unwrap();
        assert_eq!((t.seq, t.ack, t.payload_len), (1000, 600, 0));
        let tcp = TcpPacket::new_checked(&r[0][20..]).unwrap();
        assert!(tcp.verify_checksum(&IpAddress::Ipv4(Ipv4Addr::from(US)), &IpAddress::Ipv4(Ipv4Addr::from(FAR))));
        assert!(Ipv4Packet::new_checked(&r[0][..]).unwrap().verify_checksum());
        // A one-byte probe: an ACK at 1000, then a window probe at 999, both without data.
        let r = z.outbound(&pkt(US, FAR, 40000, 7, 1000, 600, 100, b"x")).unwrap();
        assert_eq!(r.len(), 2);
        assert_eq!(parse(&r[0]).unwrap().seq, 1000);
        assert_eq!(parse(&r[1]).unwrap().seq, 999);
        assert!(r.iter().all(|p| p.len() == 40 && parse(p).unwrap().payload_len == 0));
        // The window opened: untouched again.
        z.inbound(&pkt(FAR, US, 7, 40000, 500, 1000, 50, &[]));
        assert!(z.outbound(&pkt(US, FAR, 40000, 7, 1004, 600, 100, b"x")).is_none());
        assert_eq!(z.rewritten, 2);
    }

    #[test]
    fn sequence_wraps() {
        assert!(seq_after(5, u32::MAX - 5));
        assert!(!seq_after(u32::MAX - 5, 5));
        assert!(!seq_after(7, 7));
    }
}
