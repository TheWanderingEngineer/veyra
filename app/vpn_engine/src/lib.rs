//! Veyra's browser-only VPN engine (docs/bridge/vpn_engine.md): a userspace WireGuard client with its own TCP/IP
//! stack that serves a SOCKS5 proxy on 127.0.0.1 to the Veyra process that started it, and to nobody else.

pub mod config;
pub mod dns;
pub mod engine;
pub mod peercheck;
pub mod protocol;
pub mod resolver;
pub mod socks;
pub mod stack;
pub mod sys;
pub mod zerowin;

#[cfg(feature = "test-peer")]
pub mod testpeer;
