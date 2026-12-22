//! The fake engine's end of the control endpoint: a unix socket, or on Windows a named pipe made with the
//! engine's own flags (`src/core/ControlServerWin32.cpp`). Both sides have the same few names and methods, so
//! the server above is one piece of code.

#[cfg(unix)]
pub use std::os::unix::net::{UnixListener as Listener, UnixStream as Conn};

#[cfg(windows)]
pub use pipe::{Conn, Listener};

#[cfg(windows)]
mod pipe {
    use std::ffi::c_void;
    use std::io::{self, ErrorKind, Read, Write};
    use std::net::Shutdown;
    use std::path::Path;
    use std::sync::Mutex;
    use std::time::Duration;

    use crate::error::LinkError;
    use crate::pipe::{FILE_FLAG_OVERLAPPED, INFINITE, PipeStream, PipeTransport};
    use crate::transport::{Stream, Transport};

    unsafe extern "system" {
        fn CreateNamedPipeW(name: *const u16, open: u32, mode: u32, instances: u32, out: u32, inn: u32, ms: u32, attributes: *const c_void) -> *mut c_void;
        fn ConnectNamedPipe(pipe: *mut c_void, o: *mut crate::pipe::Overlapped) -> i32;
    }

    /// One client's connection.
    pub struct Conn(PipeStream);

    impl Conn {
        pub fn connect(name: &Path) -> Result<(), LinkError> {
            PipeTransport.probe(name)
        }
        pub fn try_clone(&self) -> io::Result<Conn> {
            self.0.try_clone().map(Conn)
        }
        pub fn shutdown(&self, _: Shutdown) -> io::Result<()> {
            Stream::shutdown(&self.0);
            Ok(())
        }
        pub fn set_read_timeout(&self, t: Option<Duration>) -> io::Result<()> {
            self.0.set_read_timeout(t);
            Ok(())
        }
    }

    impl Read for Conn {
        fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
            self.0.read(buf)
        }
    }

    impl Write for Conn {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            self.0.write(buf)
        }
        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    /// A pipe's name, with the instance the next client takes always there.
    pub struct Listener {
        name: Vec<u16>,
        next: Mutex<Option<PipeStream>>,
    }

    impl Listener {
        /// Refused when an engine already serves `name`, as a socket's bind is.
        pub fn bind(name: &Path) -> io::Result<Listener> {
            let name: Vec<u16> = name.to_string_lossy().encode_utf16().chain([0]).collect();
            let first = instance(&name, true)?;
            Ok(Listener { name, next: Mutex::new(Some(first)) })
        }

        /// Every client, as it comes.
        pub fn incoming(&self) -> impl Iterator<Item = io::Result<Conn>> + '_ {
            std::iter::from_fn(|| Some(self.accept()))
        }

        fn accept(&self) -> io::Result<Conn> {
            const ERROR_PIPE_CONNECTED: i32 = 535;
            let mut next = self.next.lock().unwrap();
            let s = match next.take() {
                Some(s) => s,
                None => instance(&self.name, false)?,
            };
            // SAFETY: `run` keeps the pipe open and the OVERLAPPED alive until the operation has ended.
            let came = s.run(INFINITE, |pipe, o| unsafe { ConnectNamedPipe(pipe, o) });
            // The next instance comes before this one is served: the name never disappears between clients.
            *next = instance(&self.name, false).ok();
            match came {
                Err(e) if e.raw_os_error() != Some(ERROR_PIPE_CONNECTED) => Err(e),
                _ => Ok(Conn(s)),
            }
        }
    }

    fn instance(name: &[u16], first: bool) -> io::Result<PipeStream> {
        const DUPLEX: u32 = 3;
        const FIRST_PIPE_INSTANCE: u32 = 0x0008_0000;
        const REJECT_REMOTE_CLIENTS: u32 = 8;
        const ERROR_ACCESS_DENIED: i32 = 5;
        let open = DUPLEX | FILE_FLAG_OVERLAPPED | if first { FIRST_PIPE_INSTANCE } else { 0 };
        // SAFETY: `name` ends in a NUL; the handle is checked and then owned by the stream.
        let h = unsafe { CreateNamedPipeW(name.as_ptr(), open, REJECT_REMOTE_CLIENTS, 255, 1 << 16, 1 << 16, 0, std::ptr::null()) };
        if h as isize == -1 {
            let e = io::Error::last_os_error();
            return Err(if first && e.raw_os_error() == Some(ERROR_ACCESS_DENIED) { ErrorKind::AddrInUse.into() } else { e });
        }
        // SAFETY: a fresh handle that nothing else holds.
        PipeStream::new(unsafe { std::os::windows::io::FromRawHandle::from_raw_handle(h) })
    }
}

/// Whether a request's path is absolute: by this platform's rule, or in the fake's own library (`/fake/...`,
/// which is the same on each).
pub(super) fn absolute(path: &str) -> bool {
    path.starts_with('/') || std::path::Path::new(path).is_absolute()
}

/// A short absolute folder for a test's files (a unix socket's path must stay short).
pub fn tmp() -> std::path::PathBuf {
    if cfg!(windows) { std::env::temp_dir() } else { "/tmp".into() }
}

/// Whether process `pid` runs.
#[cfg(unix)]
pub fn alive(pid: u32) -> bool {
    std::process::Command::new("kill").args(["-0", &pid.to_string()]).stderr(std::process::Stdio::null()).status().is_ok_and(|s| s.success())
}

/// End process `pid` as a crash would, with no chance to clean up.
#[cfg(unix)]
pub fn kill(pid: u32) {
    let _ = std::process::Command::new("kill").args(["-9", &pid.to_string()]).status();
}

#[cfg(windows)]
pub use process::{alive, kill};

#[cfg(windows)]
mod process {
    use std::ffi::c_void;
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};

    unsafe extern "system" {
        fn OpenProcess(access: u32, inherit: i32, pid: u32) -> *mut c_void;
        fn TerminateProcess(process: *mut c_void, code: u32) -> i32;
        fn WaitForSingleObject(handle: *mut c_void, ms: u32) -> u32;
    }
    const TERMINATE: u32 = 1;
    const SYNCHRONIZE: u32 = 0x0010_0000;
    const WAIT_TIMEOUT: u32 = 258;

    fn open(pid: u32, access: u32) -> Option<OwnedHandle> {
        // SAFETY: the handle is checked, then owned.
        unsafe {
            let h = OpenProcess(access, 0, pid);
            (!h.is_null()).then(|| OwnedHandle::from_raw_handle(h))
        }
    }

    /// Whether process `pid` runs. One that ended is still there while somebody holds a handle to it; the wait
    /// tells the two apart.
    pub fn alive(pid: u32) -> bool {
        // SAFETY: `h` is open.
        open(pid, SYNCHRONIZE).is_some_and(|h| unsafe { WaitForSingleObject(h.as_raw_handle(), 0) } == WAIT_TIMEOUT)
    }

    /// End process `pid` as a crash would, with no chance to clean up.
    pub fn kill(pid: u32) {
        if let Some(h) = open(pid, TERMINATE) {
            // SAFETY: `h` is open.
            unsafe { TerminateProcess(h.as_raw_handle(), 9) };
        }
    }
}
