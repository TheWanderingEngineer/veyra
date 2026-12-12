//! SOCKS5 server side (RFC 1928), CONNECT only, "no authentication" only (Chromium's SOCKS5 client supports
//! nothing else; who may connect is decided by the peer-process check before the handshake, see peercheck.rs).

use std::net::{IpAddr, Ipv4Addr, Ipv6Addr, SocketAddr};

use tokio::io::{AsyncRead, AsyncReadExt, AsyncWrite, AsyncWriteExt};

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Target {
    Ip(SocketAddr),
    /// A host name (resolved inside the tunnel) and port.
    Name(String, u16),
}

/// SOCKS5 reply codes.
pub mod rep {
    pub const SUCCEEDED: u8 = 0x00;
    pub const GENERAL_FAILURE: u8 = 0x01;
    pub const NOT_ALLOWED: u8 = 0x02;
    pub const NETWORK_UNREACHABLE: u8 = 0x03;
    pub const HOST_UNREACHABLE: u8 = 0x04;
    pub const CONNECTION_REFUSED: u8 = 0x05;
    pub const TTL_EXPIRED: u8 = 0x06;
    pub const COMMAND_NOT_SUPPORTED: u8 = 0x07;
    pub const ADDRESS_TYPE_NOT_SUPPORTED: u8 = 0x08;
}

#[derive(Debug)]
pub enum HandshakeError {
    Io(std::io::Error),
    /// A protocol violation; the reply (if any) was already sent.
    Protocol(&'static str),
}

impl From<std::io::Error> for HandshakeError {
    fn from(e: std::io::Error) -> Self {
        HandshakeError::Io(e)
    }
}

/// Reads the greeting and the request. On success the caller connects and then calls `reply`.
pub async fn accept<S: AsyncRead + AsyncWrite + Unpin>(s: &mut S) -> Result<Target, HandshakeError> {
    let mut hdr = [0u8; 2];
    s.read_exact(&mut hdr).await?;
    if hdr[0] != 5 {
        return Err(HandshakeError::Protocol("not SOCKS5"));
    }
    let mut methods = [0u8; 255];
    let n = hdr[1] as usize;
    s.read_exact(&mut methods[..n]).await?;
    if !methods[..n].contains(&0) {
        s.write_all(&[5, 0xFF]).await?;
        return Err(HandshakeError::Protocol("client offers no usable auth method"));
    }
    s.write_all(&[5, 0]).await?;

    let mut req = [0u8; 4];
    s.read_exact(&mut req).await?;
    if req[0] != 5 || req[2] != 0 {
        return Err(HandshakeError::Protocol("bad request header"));
    }
    if req[1] != 1 {
        reply(s, rep::COMMAND_NOT_SUPPORTED).await?;
        return Err(HandshakeError::Protocol("only CONNECT is supported"));
    }
    let target = match req[3] {
        1 => {
            let mut b = [0u8; 6];
            s.read_exact(&mut b).await?;
            let ip = Ipv4Addr::new(b[0], b[1], b[2], b[3]);
            Target::Ip(SocketAddr::new(IpAddr::V4(ip), u16::from_be_bytes([b[4], b[5]])))
        }
        4 => {
            let mut b = [0u8; 18];
            s.read_exact(&mut b).await?;
            let ip = Ipv6Addr::from(<[u8; 16]>::try_from(&b[..16]).unwrap());
            Target::Ip(SocketAddr::new(IpAddr::V6(ip), u16::from_be_bytes([b[16], b[17]])))
        }
        3 => {
            let mut len = [0u8; 1];
            s.read_exact(&mut len).await?;
            let mut b = vec![0u8; len[0] as usize + 2];
            s.read_exact(&mut b).await?;
            let port = u16::from_be_bytes([b[b.len() - 2], b[b.len() - 1]]);
            b.truncate(len[0] as usize);
            let name = match String::from_utf8(b) {
                Ok(n) => n,
                Err(_) => {
                    reply(s, rep::GENERAL_FAILURE).await?;
                    return Err(HandshakeError::Protocol("host name is not UTF-8"));
                }
            };
            // Some clients send IP literals as names.
            let literal = name.strip_prefix('[').and_then(|n| n.strip_suffix(']')).unwrap_or(&name);
            match literal.parse::<IpAddr>() {
                Ok(ip) => Target::Ip(SocketAddr::new(ip, port)),
                Err(_) => Target::Name(name, port),
            }
        }
        _ => {
            reply(s, rep::ADDRESS_TYPE_NOT_SUPPORTED).await?;
            return Err(HandshakeError::Protocol("unknown address type"));
        }
    };
    let port = match &target {
        Target::Ip(sa) => sa.port(),
        Target::Name(_, p) => *p,
    };
    if port == 0 {
        reply(s, rep::NOT_ALLOWED).await?;
        return Err(HandshakeError::Protocol("port 0"));
    }
    Ok(target)
}

/// Sends the reply to the request (bound address 0.0.0.0:0: clients do not use it for CONNECT).
pub async fn reply<S: AsyncWrite + Unpin>(s: &mut S, code: u8) -> std::io::Result<()> {
    s.write_all(&[5, code, 0, 1, 0, 0, 0, 0, 0, 0]).await
}

/// Client side, used by the tests and the benchmark: no-auth greeting + CONNECT; returns the reply code.
pub async fn connect<S: AsyncRead + AsyncWrite + Unpin>(s: &mut S, target: &Target) -> std::io::Result<u8> {
    let mut msg = vec![5, 1, 0, 5, 1, 0];
    match target {
        Target::Ip(SocketAddr::V4(a)) => {
            msg.push(1);
            msg.extend_from_slice(&a.ip().octets());
            msg.extend_from_slice(&a.port().to_be_bytes());
        }
        Target::Ip(SocketAddr::V6(a)) => {
            msg.push(4);
            msg.extend_from_slice(&a.ip().octets());
            msg.extend_from_slice(&a.port().to_be_bytes());
        }
        Target::Name(n, p) => {
            msg.push(3);
            msg.push(n.len() as u8);
            msg.extend_from_slice(n.as_bytes());
            msg.extend_from_slice(&p.to_be_bytes());
        }
    }
    s.write_all(&msg).await?;
    let mut greet = [0u8; 2];
    s.read_exact(&mut greet).await?;
    if greet != [5, 0] {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "SOCKS greeting refused"));
    }
    let mut rep = [0u8; 4];
    s.read_exact(&mut rep).await?;
    let skip = match rep[3] {
        1 => 6,
        4 => 18,
        3 => {
            let mut l = [0u8; 1];
            s.read_exact(&mut l).await?;
            l[0] as usize + 2
        }
        _ => return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "bad SOCKS reply")),
    };
    let mut rest = vec![0u8; skip];
    s.read_exact(&mut rest).await?;
    Ok(rep[1])
}

#[cfg(test)]
mod tests {
    use super::*;

    fn rt() -> tokio::runtime::Runtime {
        tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap()
    }

    #[test]
    fn handshake_variants() {
        rt().block_on(async {
            for target in [
                Target::Ip("93.184.216.34:443".parse().unwrap()),
                Target::Ip("[2001:db8::5]:80".parse().unwrap()),
                Target::Name("www.example.com".into(), 443),
            ] {
                let (mut c, mut s) = tokio::io::duplex(1024);
                let t2 = target.clone();
                let server = async move {
                    let got = accept(&mut s).await.unwrap();
                    assert_eq!(got, t2);
                    reply(&mut s, rep::SUCCEEDED).await.unwrap();
                };
                let client = async move { connect(&mut c, &target).await.unwrap() };
                let ((), code) = tokio::join!(server, client);
                assert_eq!(code, rep::SUCCEEDED);
            }
        });
    }

    #[test]
    fn ip_literal_names_become_ips() {
        rt().block_on(async {
            let (mut c, mut s) = tokio::io::duplex(1024);
            let client = async move {
                let _ = connect(&mut c, &Target::Name("[2001:db8::1]".into(), 80)).await;
            };
            let server = async move { accept(&mut s).await.unwrap() };
            let (_, got) = tokio::join!(client, server);
            assert_eq!(got, Target::Ip("[2001:db8::1]:80".parse().unwrap()));
        });
    }

    #[test]
    fn refuses_other_commands_and_auth() {
        rt().block_on(async {
            // Username/password only.
            let (mut c, mut s) = tokio::io::duplex(1024);
            c.write_all(&[5, 1, 2]).await.unwrap();
            assert!(accept(&mut s).await.is_err());
            let mut r = [0u8; 2];
            c.read_exact(&mut r).await.unwrap();
            assert_eq!(r, [5, 0xFF]);
            // BIND.
            let (mut c, mut s) = tokio::io::duplex(1024);
            c.write_all(&[5, 1, 0, 5, 2, 0, 1, 1, 2, 3, 4, 0, 80]).await.unwrap();
            assert!(accept(&mut s).await.is_err());
            let mut r = [0u8; 12];
            c.read_exact(&mut r).await.unwrap();
            assert_eq!(r[3], rep::COMMAND_NOT_SUPPORTED);
            // SOCKS4.
            let (mut c, mut s) = tokio::io::duplex(1024);
            c.write_all(&[4, 1, 0, 80, 1, 2, 3, 4, 0]).await.unwrap();
            assert!(accept(&mut s).await.is_err());
        });
    }
}
