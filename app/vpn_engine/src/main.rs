//! veyra-vpn: started by Veyra with piped stdin/stdout (docs/bridge/vpn_engine.md). Exits when stdin closes.

fn main() {
    let mut args = std::env::args().skip(1);
    if let Some(a) = args.next() {
        if a == "--version" {
            println!("veyra-vpn {}", env!("CARGO_PKG_VERSION"));
            return;
        }
        eprintln!("veyra-vpn takes no arguments; it is started by Veyra and controlled over stdin/stdout");
        std::process::exit(2);
    }
    let rt = tokio::runtime::Builder::new_current_thread()
        .enable_all()
        .build()
        .expect("runtime");
    let ev = veyra_vpn::engine::spawn_stdout_writer();
    let cmds = veyra_vpn::engine::spawn_stdin_reader();
    let local = tokio::task::LocalSet::new();
    local.block_on(&rt, veyra_vpn::engine::run(cmds, ev));
    // stdin closed: the browser is gone (or told us to stop). Leave at once; the OS closes every socket.
    std::process::exit(0);
}
