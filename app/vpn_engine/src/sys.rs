//! Small OS helpers: process identity (peer checks), the parent watchdog (no orphan engines) and socket options.

#[cfg(windows)]
pub use win::disable_udp_connreset;

#[cfg(windows)]
pub mod win {
    use std::net::Ipv4Addr;
    use windows_sys::Win32::Foundation::{CloseHandle, FILETIME, HANDLE, INVALID_HANDLE_VALUE};
    use windows_sys::Win32::NetworkManagement::IpHelper::{
        GetExtendedTcpTable, MIB_TCPROW_OWNER_PID, TCP_TABLE_OWNER_PID_CONNECTIONS,
    };
    use windows_sys::Win32::Networking::WinSock::{WSAIoctl, AF_INET, SIO_UDP_CONNRESET, SOCKET};
    use windows_sys::Win32::System::Diagnostics::ToolHelp::{
        CreateToolhelp32Snapshot, Process32FirstW, Process32NextW, PROCESSENTRY32W, TH32CS_SNAPPROCESS,
    };
    use windows_sys::Win32::System::Threading::{
        GetCurrentProcess, GetCurrentProcessId, GetProcessTimes, OpenProcess, QueryFullProcessImageNameW,
        WaitForSingleObject, INFINITE, PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_SYNCHRONIZE,
    };

    /// Without this, an ICMP "port unreachable" for an earlier datagram makes the next receive fail.
    pub fn disable_udp_connreset(s: &socket2::Socket) {
        use std::os::windows::io::AsRawSocket;
        let off: u32 = 0;
        let mut ret: u32 = 0;
        unsafe {
            WSAIoctl(
                s.as_raw_socket() as SOCKET,
                SIO_UDP_CONNRESET,
                &off as *const u32 as *const _,
                4,
                std::ptr::null_mut(),
                0,
                &mut ret,
                std::ptr::null_mut(),
                None,
            );
        }
    }

    pub fn current_pid() -> u32 {
        unsafe { GetCurrentProcessId() }
    }

    /// The parent PID recorded for |pid| (None if |pid| is not running).
    pub fn parent_pid_of(pid: u32) -> Option<u32> {
        unsafe {
            let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if snap == INVALID_HANDLE_VALUE {
                return None;
            }
            let mut e: PROCESSENTRY32W = std::mem::zeroed();
            e.dwSize = std::mem::size_of::<PROCESSENTRY32W>() as u32;
            let mut found = None;
            if Process32FirstW(snap, &mut e) != 0 {
                loop {
                    if e.th32ProcessID == pid {
                        found = Some(e.th32ParentProcessID);
                        break;
                    }
                    if Process32NextW(snap, &mut e) == 0 {
                        break;
                    }
                }
            }
            CloseHandle(snap);
            found
        }
    }

    /// The PID owning the IPv4 TCP connection local=(lip, lport) remote=(rip, rport).
    pub fn tcp_owner_pid(lip: Ipv4Addr, lport: u16, rip: Ipv4Addr, rport: u16) -> Option<u32> {
        let mut size: u32 = 64 * 1024;
        for _ in 0..4 {
            let mut buf = vec![0u64; (size as usize).div_ceil(8)];
            let r = unsafe {
                GetExtendedTcpTable(buf.as_mut_ptr() as *mut _, &mut size, 0, AF_INET as u32, TCP_TABLE_OWNER_PID_CONNECTIONS, 0)
            };
            if r == 122 {
                // ERROR_INSUFFICIENT_BUFFER: |size| now holds what is needed.
                size += 4096;
                continue;
            }
            if r != 0 {
                return None;
            }
            let bytes = buf.as_ptr() as *const u8;
            let n = unsafe { *(bytes as *const u32) } as usize;
            let rows = unsafe { bytes.add(4) as *const MIB_TCPROW_OWNER_PID };
            let want_l = u32::from_ne_bytes(lip.octets());
            let want_r = u32::from_ne_bytes(rip.octets());
            let lp = u32::from(lport.to_be());
            let rp = u32::from(rport.to_be());
            for i in 0..n {
                let row = unsafe { std::ptr::read_unaligned(rows.add(i)) };
                if row.dwLocalAddr == want_l && (row.dwLocalPort & 0xFFFF) == lp && row.dwRemoteAddr == want_r
                    && (row.dwRemotePort & 0xFFFF) == rp
                {
                    return Some(row.dwOwningPid);
                }
            }
            return None;
        }
        None
    }

    /// A process handle (closed on drop).
    pub struct Process(HANDLE, bool);

    impl Process {
        pub fn open(pid: u32, synchronize: bool) -> Option<Process> {
            let access = PROCESS_QUERY_LIMITED_INFORMATION | if synchronize { PROCESS_SYNCHRONIZE } else { 0 };
            let h = unsafe { OpenProcess(access, 0, pid) };
            if h.is_null() {
                None
            } else {
                Some(Process(h, true))
            }
        }

        pub fn current() -> Process {
            Process(unsafe { GetCurrentProcess() }, false)
        }

        /// Creation time (100 ns units since 1601).
        pub fn created(&self) -> u64 {
            let mut c: FILETIME = unsafe { std::mem::zeroed() };
            let mut x: FILETIME = unsafe { std::mem::zeroed() };
            let mut k: FILETIME = unsafe { std::mem::zeroed() };
            let mut u: FILETIME = unsafe { std::mem::zeroed() };
            if unsafe { GetProcessTimes(self.0, &mut c, &mut x, &mut k, &mut u) } == 0 {
                return u64::MAX;
            }
            (u64::from(c.dwHighDateTime) << 32) | u64::from(c.dwLowDateTime)
        }

        pub fn image_path(&self) -> Option<String> {
            let mut buf = vec![0u16; 32768];
            let mut len = buf.len() as u32;
            if unsafe { QueryFullProcessImageNameW(self.0, 0, buf.as_mut_ptr(), &mut len) } == 0 {
                return None;
            }
            Some(String::from_utf16_lossy(&buf[..len as usize]))
        }

        fn raw(&self) -> HANDLE {
            self.0
        }
    }

    impl Drop for Process {
        fn drop(&mut self) {
            if self.1 {
                unsafe { CloseHandle(self.0) };
            }
        }
    }

    /// Exits the engine as soon as |p| (the parent) exits, even if the control pipe were somehow kept open.
    pub fn watch_process_exit(p: &Process) {
        let h = p.raw() as usize;
        std::thread::Builder::new()
            .name("parent-watch".into())
            .spawn(move || {
                unsafe { WaitForSingleObject(h as HANDLE, INFINITE) };
                std::process::exit(0);
            })
            .ok();
    }
}

#[cfg(target_os = "macos")]
pub mod mac {
    use std::net::{IpAddr, SocketAddr};

    pub fn pid_path(pid: u32) -> Option<String> {
        let mut buf = vec![0u8; libc::PROC_PIDPATHINFO_MAXSIZE as usize];
        let n = unsafe { libc::proc_pidpath(pid as i32, buf.as_mut_ptr() as *mut _, buf.len() as u32) };
        if n <= 0 {
            return None;
        }
        buf.truncate(n as usize);
        String::from_utf8(buf).ok()
    }

    pub struct BsdInfo {
        pub ppid: u32,
        pub start_us: u64,
    }

    pub fn bsd_info(pid: u32) -> Option<BsdInfo> {
        let mut info: libc::proc_bsdinfo = unsafe { std::mem::zeroed() };
        let size = std::mem::size_of::<libc::proc_bsdinfo>() as i32;
        let n = unsafe { libc::proc_pidinfo(pid as i32, libc::PROC_PIDTBSDINFO, 0, &mut info as *mut _ as *mut _, size) };
        if n != size {
            return None;
        }
        Some(BsdInfo { ppid: info.pbi_ppid, start_us: info.pbi_start_tvsec * 1_000_000 + info.pbi_start_tvusec })
    }

    pub fn child_pids(parent: u32) -> Vec<u32> {
        let mut pids = vec![0i32; 512];
        let bytes = unsafe {
            libc::proc_listchildpids(parent as i32, pids.as_mut_ptr() as *mut _, (pids.len() * 4) as i32)
        };
        if bytes <= 0 {
            return Vec::new();
        }
        // proc_listchildpids returns a count of PIDs on current macOS (bytes on some older releases): clamp.
        let n = (bytes as usize).min(pids.len());
        pids.truncate(n);
        pids.into_iter().filter(|p| *p > 0).map(|p| p as u32).collect()
    }

    // <sys/proc_info.h>, the parts needed for PROC_PIDFDSOCKETINFO (stable ABI since 10.5).
    const PROC_PIDLISTFDS: i32 = 1;
    const PROC_PIDFDSOCKETINFO: i32 = 3;
    const PROX_FDTYPE_SOCKET: u32 = 2;
    const SOCKINFO_TCP: i32 = 2;
    const INI_IPV4: u8 = 0x1;

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct ProcFdInfo {
        proc_fd: i32,
        proc_fdtype: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct ProcFileInfo {
        fi_openflags: u32,
        fi_status: u32,
        fi_offset: i64,
        fi_type: i32,
        fi_guardflags: u32,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct VinfoStat {
        vst_dev: u32,
        vst_mode: u16,
        vst_nlink: u16,
        vst_ino: u64,
        vst_uid: u32,
        vst_gid: u32,
        vst_atime: i64,
        vst_atimensec: i64,
        vst_mtime: i64,
        vst_mtimensec: i64,
        vst_ctime: i64,
        vst_ctimensec: i64,
        vst_birthtime: i64,
        vst_birthtimensec: i64,
        vst_size: i64,
        vst_blocks: i64,
        vst_blksize: i32,
        vst_flags: u32,
        vst_gen: u32,
        vst_rdev: u32,
        vst_qspare: [i64; 2],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct SockbufInfo {
        sbi_cc: u32,
        sbi_hiwat: u32,
        sbi_mbcnt: u32,
        sbi_mbmax: u32,
        sbi_lowat: u32,
        sbi_flags: i16,
        sbi_timeo: i16,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct In4In6Addr {
        i46a_pad32: [u32; 3],
        i46a_addr4: [u8; 4],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    union InAddrUnion {
        ina_46: In4In6Addr,
        ina_6: [u8; 16],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct InSockInfo {
        insi_fport: i32,
        insi_lport: i32,
        insi_gencnt: u64,
        insi_flags: u32,
        insi_flow: u32,
        insi_vflag: u8,
        insi_ip_ttl: u8,
        rfu_1: u32,
        insi_faddr: InAddrUnion,
        insi_laddr: InAddrUnion,
        insi_v4: u8,
        insi_v6: InV6,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct InV6 {
        in6_hlim: u8,
        in6_cksum: i32,
        in6_ifindex: u16,
        in6_hops: i16,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct TcpSockInfo {
        tcpsi_ini: InSockInfo,
        tcpsi_state: i32,
        tcpsi_timer: [i32; 4],
        tcpsi_mss: i32,
        tcpsi_flags: u32,
        rfu_1: u32,
        tcpsi_tp: u64,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    union SoiProto {
        pri_in: InSockInfo,
        pri_tcp: TcpSockInfo,
        _max: [u8; 528],
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct SocketInfo {
        soi_stat: VinfoStat,
        soi_so: u64,
        soi_pcb: u64,
        soi_type: i32,
        soi_protocol: i32,
        soi_family: i32,
        soi_options: i16,
        soi_linger: i16,
        soi_state: i16,
        soi_qlen: i16,
        soi_incqlen: i16,
        soi_qlimit: i16,
        soi_timeo: i16,
        soi_error: u16,
        soi_oobmark: u32,
        soi_rcv: SockbufInfo,
        soi_snd: SockbufInfo,
        soi_kind: i32,
        rfu_1: u32,
        soi_proto: SoiProto,
    }

    #[repr(C)]
    #[derive(Clone, Copy)]
    struct SocketFdInfo {
        pfi: ProcFileInfo,
        psi: SocketInfo,
    }

    extern "C" {
        fn proc_pidinfo(pid: i32, flavor: i32, arg: u64, buffer: *mut libc::c_void, buffersize: i32) -> i32;
        fn proc_pidfdinfo(pid: i32, fd: i32, flavor: i32, buffer: *mut libc::c_void, buffersize: i32) -> i32;
    }

    /// Whether |pid| holds the client end of the loopback TCP connection client -> server.
    pub fn owns_tcp_socket(pid: u32, client: SocketAddr, server: SocketAddr) -> bool {
        let (IpAddr::V4(cip), IpAddr::V4(sip)) = (client.ip(), server.ip()) else { return false };
        let mut fds = vec![ProcFdInfo { proc_fd: 0, proc_fdtype: 0 }; 4096];
        let bytes = unsafe {
            proc_pidinfo(pid as i32, PROC_PIDLISTFDS, 0, fds.as_mut_ptr() as *mut _,
                         (fds.len() * std::mem::size_of::<ProcFdInfo>()) as i32)
        };
        if bytes <= 0 {
            return false;
        }
        fds.truncate(bytes as usize / std::mem::size_of::<ProcFdInfo>());
        let want_l = i32::from(client.port().to_be());
        let want_f = i32::from(server.port().to_be());
        for fd in fds.iter().rev() {
            // Newest descriptors last: the connection was just made.
            if fd.proc_fdtype != PROX_FDTYPE_SOCKET {
                continue;
            }
            let mut si: SocketFdInfo = unsafe { std::mem::zeroed() };
            let size = std::mem::size_of::<SocketFdInfo>() as i32;
            let n = unsafe { proc_pidfdinfo(pid as i32, fd.proc_fd, PROC_PIDFDSOCKETINFO, &mut si as *mut _ as *mut _, size) };
            if n != size || si.psi.soi_kind != SOCKINFO_TCP {
                continue;
            }
            let ini = unsafe { si.psi.soi_proto.pri_tcp.tcpsi_ini };
            if ini.insi_vflag & INI_IPV4 == 0 {
                continue;
            }
            if (ini.insi_lport & 0xFFFF) != want_l || (ini.insi_fport & 0xFFFF) != want_f {
                continue;
            }
            let (l, f) = unsafe { (ini.insi_laddr.ina_46.i46a_addr4, ini.insi_faddr.ina_46.i46a_addr4) };
            if l == cip.octets() && f == sip.octets() {
                return true;
            }
        }
        false
    }

    /// Exits when the parent goes away (re-parented to launchd).
    pub fn watch_parent(parent: u32) {
        std::thread::Builder::new()
            .name("parent-watch".into())
            .spawn(move || loop {
                std::thread::sleep(std::time::Duration::from_millis(500));
                if unsafe { libc::getppid() } as u32 != parent {
                    std::process::exit(0);
                }
            })
            .ok();
    }

    #[cfg(test)]
    mod tests {
        #[test]
        fn struct_layouts_match_the_sdk() {
            // Values printed by a C program against the macOS 26 SDK (<sys/proc_info.h>, arm64).
            use super::*;
            use std::mem::{offset_of, size_of};
            assert_eq!(size_of::<SocketFdInfo>(), 792);
            assert_eq!(size_of::<ProcFileInfo>(), 24);
            assert_eq!(size_of::<SocketInfo>(), 768);
            assert_eq!(offset_of!(SocketInfo, soi_kind), 232);
            assert_eq!(offset_of!(SocketInfo, soi_proto), 240);
            assert_eq!(size_of::<VinfoStat>(), 136);
            assert_eq!(size_of::<SockbufInfo>(), 24);
            assert_eq!(size_of::<InSockInfo>(), 80);
            assert_eq!(offset_of!(InSockInfo, insi_lport), 4);
            assert_eq!(offset_of!(InSockInfo, insi_vflag), 24);
            assert_eq!(offset_of!(InSockInfo, insi_faddr), 32);
            assert_eq!(offset_of!(InSockInfo, insi_laddr), 48);
            assert_eq!(offset_of!(InSockInfo, insi_v4), 64);
            assert_eq!(offset_of!(InSockInfo, insi_v6), 68);
            assert_eq!(size_of::<TcpSockInfo>(), 120);
            assert_eq!(size_of::<ProcFdInfo>(), 8);
        }
    }
}
