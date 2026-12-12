//! The control protocol: one JSON object per line on stdin (commands) and stdout (events).
//! The full contract is docs/bridge/vpn_engine.md.

use serde::Deserialize;
use serde_json::{json, Value};

use crate::config::WireConfig;

/// Version of this protocol (in the `hello` event). Bumped on incompatible changes only.
pub const PROTOCOL_VERSION: u32 = 1;
/// Longest accepted command line (a config is well under 2 KiB).
pub const MAX_LINE: usize = 64 * 1024;

#[derive(Deserialize)]
#[serde(tag = "cmd", rename_all = "snake_case")]
pub enum Command {
    Up {
        #[serde(default)]
        id: Option<Value>,
        config: WireConfig,
    },
    Down {
        #[serde(default)]
        id: Option<Value>,
    },
    /// `on: true` starts a `stats` event every 2 s, `false` stops it; without `on`, one event now.
    Stats {
        #[serde(default)]
        id: Option<Value>,
        #[serde(default)]
        on: Option<bool>,
    },
    /// The OS network changed (or the machine woke up): new UDP socket, endpoint resolved again, new handshake.
    NetworkChanged {
        #[serde(default)]
        id: Option<Value>,
    },
    Ping {
        #[serde(default)]
        id: Option<Value>,
    },
}

/// Parses a command line. Errors never echo the line (it may hold a key), only serde's position/field message.
pub fn parse(line: &str) -> Result<Command, String> {
    serde_json::from_str::<Command>(line).map_err(|e| {
        // serde messages name fields and types, never values of strings; keep the category + position only.
        // Quoted string values ("invalid type: string \"...\"") are blanked out.
        let msg = e.to_string();
        let cut = msg.find(" at line").unwrap_or(msg.len());
        let mut out = String::new();
        let mut quoted = false;
        for c in msg[..cut].chars() {
            if c == '"' {
                quoted = !quoted;
                out.push_str(if quoted { "\"…" } else { "\"" });
            } else if !quoted {
                out.push(c);
            }
        }
        format!("bad command: {out}")
    })
}

/// Best effort: the `id` of a line that failed to parse, so the error can be matched to the request.
pub fn id_of(line: &str) -> Option<Value> {
    serde_json::from_str::<Value>(line).ok()?.get("id").cloned()
}

fn with_id(mut v: Value, id: &Option<Value>) -> String {
    if let Some(id) = id {
        v["id"] = id.clone();
    }
    v.to_string()
}

pub fn ev_hello() -> String {
    json!({"ev": "hello", "version": env!("CARGO_PKG_VERSION"), "protocol": PROTOCOL_VERSION}).to_string()
}

pub fn ev_ready(id: &Option<Value>, socks: &str) -> String {
    with_id(json!({"ev": "ready", "socks": socks}), id)
}

pub fn ev_handshake(rtt_ms: Option<u32>, first: bool) -> String {
    json!({"ev": "handshake", "rtt_ms": rtt_ms, "first": first}).to_string()
}

pub fn ev_down(id: &Option<Value>, reason: &str) -> String {
    with_id(json!({"ev": "down", "reason": reason}), id)
}

pub fn ev_error(id: &Option<Value>, code: &str, message: &str) -> String {
    with_id(json!({"ev": "error", "code": code, "message": message}), id)
}

pub fn ev_pong(id: &Option<Value>) -> String {
    with_id(json!({"ev": "pong"}), id)
}

pub fn ev_rejected(reason: &str, count: u64) -> String {
    json!({"ev": "client_rejected", "reason": reason, "count": count}).to_string()
}

#[derive(Debug, Default, Clone)]
pub struct Stats {
    pub state: &'static str,
    pub rx: u64,
    pub tx: u64,
    pub last_handshake_s: Option<u64>,
    pub rtt_ms: Option<u32>,
    pub conns: usize,
    pub connects: u64,
    pub connect_failures: u64,
    pub dns_queries: u64,
    pub rejected_clients: u64,
}

pub fn ev_stats(id: &Option<Value>, s: &Stats) -> String {
    with_id(
        json!({
            "ev": "stats", "state": s.state, "rx": s.rx, "tx": s.tx,
            "last_handshake_s": s.last_handshake_s, "rtt_ms": s.rtt_ms, "conns": s.conns,
            "connects": s.connects, "connect_failures": s.connect_failures, "dns_queries": s.dns_queries,
            "rejected_clients": s.rejected_clients,
        }),
        id,
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_commands() {
        assert!(matches!(parse(r#"{"cmd":"down","id":3}"#), Ok(Command::Down { id: Some(_) })));
        assert!(matches!(parse(r#"{"cmd":"stats","on":true}"#), Ok(Command::Stats { on: Some(true), .. })));
        assert!(matches!(parse(r#"{"cmd":"network_changed"}"#), Ok(Command::NetworkChanged { .. })));
        assert!(matches!(parse(r#"{"cmd":"ping","id":"a"}"#), Ok(Command::Ping { .. })));
        assert!(parse(r#"{"cmd":"rm -rf"}"#).is_err());
        assert!(parse("not json").is_err());
    }

    #[test]
    fn errors_never_echo_secrets() {
        let line = r#"{"cmd":"up","id":1,"config":{"private_key":"SECRETSECRETSECRETSECRETSECRETSECRETSECRET=","peer":5}}"#;
        let e = match parse(line) {
            Err(e) => e,
            Ok(_) => panic!("must fail"),
        };
        assert!(!e.contains("SECRET"), "{e}");
        assert_eq!(id_of(line), Some(json!(1)));
        let line = r#"{"cmd":"up","config":{"private_key":"k","mtu":"SECRET","peer":{"public_key":"x","endpoint":"y"}}}"#;
        let e = match parse(line) {
            Err(e) => e,
            Ok(_) => panic!("must fail"),
        };
        assert!(!e.contains("SECRET"), "{e}");
    }

    #[test]
    fn events_are_single_lines() {
        for e in [ev_hello(), ev_ready(&Some(json!(1)), "127.0.0.1:1"), ev_handshake(Some(20), true),
                  ev_down(&None, "requested"), ev_error(&Some(json!("x")), "bad_config", "a\nb"), ev_pong(&None),
                  ev_stats(&None, &Stats::default())] {
            assert!(!e.contains('\n'));
            let v: Value = serde_json::from_str(&e).unwrap();
            assert!(v["ev"].is_string());
        }
        assert_eq!(serde_json::from_str::<Value>(&ev_ready(&Some(json!(7)), "x")).unwrap()["id"], json!(7));
    }
}
