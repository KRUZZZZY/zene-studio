//! Windows: the engine's named pipe (`src/core/ControlServerWin32.cpp`) as a [`Stream`] (Q050-524).
//!
//! The pipe is opened for overlapped I/O. A plain file handle would not do: Windows runs the operations of a
//! synchronous handle one after the other, so the reader thread, which always waits in a read, would hold up
//! every write for ever. Each operation here waits on its own event and on the stream's `closed` event, so
//! `shutdown` ends a blocked read or write on any handle, as it does on a unix socket.

use std::ffi::c_void;
use std::fs::{File, OpenOptions};
use std::io::{self, ErrorKind, Read, Write};
use std::os::windows::fs::OpenOptionsExt;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::path::Path;
use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::{Arc, RwLock};
use std::time::{Duration, Instant};

use crate::error::LinkError;
use crate::transport::{MAX_SOCKET_PATH, PIPE_PREFIX, Stream, Transport};

type Handle = *mut c_void;

/// `OVERLAPPED` (minwinbase.h).
#[repr(C)]
pub(crate) struct Overlapped {
    internal: usize,
    internal_high: usize,
    offset: u32,
    offset_high: u32,
    event: Handle,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateEventW(attributes: *const c_void, manual_reset: i32, initial: i32, name: *const u16) -> Handle;
    fn SetEvent(event: Handle) -> i32;
    fn ReadFile(file: Handle, buffer: *mut c_void, bytes: u32, read: *mut u32, o: *mut Overlapped) -> i32;
    fn WriteFile(file: Handle, buffer: *const c_void, bytes: u32, written: *mut u32, o: *mut Overlapped) -> i32;
    fn GetOverlappedResult(file: Handle, o: *mut Overlapped, transferred: *mut u32, wait: i32) -> i32;
    fn CancelIoEx(file: Handle, o: *mut Overlapped) -> i32;
    fn WaitForMultipleObjects(count: u32, handles: *const Handle, all: i32, ms: u32) -> u32;
}

pub(crate) const FILE_FLAG_OVERLAPPED: u32 = 0x4000_0000;
/// The engine may learn who connects, and may not act as them.
const SECURITY_IDENTIFICATION: u32 = 0x0001_0000;
pub(crate) const INFINITE: u32 = u32::MAX;
const WAIT_OBJECT_0: u32 = 0;
const WAIT_TIMEOUT: u32 = 258;
const ERROR_FILE_NOT_FOUND: i32 = 2;
const ERROR_BROKEN_PIPE: i32 = 109;
const ERROR_NO_DATA: i32 = 232;
const ERROR_PIPE_BUSY: i32 = 231;
const ERROR_PIPE_NOT_CONNECTED: i32 = 233;
const ERROR_IO_PENDING: i32 = 997;

/// The engine makes the pipe's next instance as the last one is taken; a client that comes in between is told
/// the pipe is busy, and waits this long at most.
const BUSY_WAIT: Duration = Duration::from_secs(2);

/// A manual-reset event, not signalled.
fn event() -> io::Result<OwnedHandle> {
    // SAFETY: null attributes and name are allowed; the returned handle is ours alone.
    unsafe {
        let h = CreateEventW(std::ptr::null(), 1, 0, std::ptr::null());
        if h.is_null() { Err(io::Error::last_os_error()) } else { Ok(OwnedHandle::from_raw_handle(h)) }
    }
}

struct Shared {
    /// The pipe; `None` once shut down. An operation holds it for reading, so it is never closed under one.
    pipe: RwLock<Option<File>>,
    closed: OwnedHandle,
    /// Milliseconds a read and a write may take; `INFINITE` for no limit.
    read_ms: AtomicU32,
    write_ms: AtomicU32,
}

pub(crate) struct PipeStream {
    shared: Arc<Shared>,
    /// This handle's own operations are one at a time (`&mut self`), so one event does.
    done: OwnedHandle,
}

impl PipeStream {
    pub(crate) fn new(pipe: File) -> io::Result<PipeStream> {
        let shared = Shared { pipe: RwLock::new(Some(pipe)), closed: event()?, read_ms: AtomicU32::new(INFINITE), write_ms: AtomicU32::new(INFINITE) };
        Ok(PipeStream { shared: Arc::new(shared), done: event()? })
    }

    /// A second handle on the same pipe.
    pub(crate) fn try_clone(&self) -> io::Result<PipeStream> {
        Ok(PipeStream { shared: self.shared.clone(), done: event()? })
    }

    /// How long a read waits (the fake engine's idle close; the link's own reads wait for ever).
    pub(crate) fn set_read_timeout(&self, t: Option<Duration>) {
        self.shared.read_ms.store(millis(t), Ordering::Relaxed);
    }

    /// Start one operation with `start` and wait for it, for `closed`, or for `ms`. The bytes moved.
    pub(crate) fn run(&self, ms: u32, start: impl FnOnce(Handle, *mut Overlapped) -> i32) -> io::Result<u32> {
        let guard = self.shared.pipe.read().unwrap_or_else(|e| e.into_inner());
        let Some(pipe) = guard.as_ref().map(|f| f.as_raw_handle() as Handle) else {
            return Err(ErrorKind::BrokenPipe.into());
        };
        let mut o = Overlapped { internal: 0, internal_high: 0, offset: 0, offset_high: 0, event: self.done.as_raw_handle() as Handle };
        let mut moved = 0u32;
        // SAFETY: `o`, its event and the caller's buffer outlive the operation: this function returns only once
        // the operation has ended (GetOverlappedResult waits, after a cancel too), and `guard` keeps the pipe open.
        unsafe {
            if start(pipe, &mut o) == 0 {
                let e = io::Error::last_os_error();
                if e.raw_os_error() != Some(ERROR_IO_PENDING) {
                    return Err(e);
                }
            }
            let waits = [o.event, self.shared.closed.as_raw_handle() as Handle];
            let woke = WaitForMultipleObjects(2, waits.as_ptr(), 0, ms);
            if woke != WAIT_OBJECT_0 {
                CancelIoEx(pipe, &mut o);
            }
            let ok = GetOverlappedResult(pipe, &mut o, &mut moved, 1) != 0;
            match (ok, woke) {
                // It ended before the cancel reached it: those bytes count.
                (true, _) => Ok(moved),
                (false, WAIT_OBJECT_0) => Err(io::Error::last_os_error()),
                (false, WAIT_TIMEOUT) => Err(ErrorKind::TimedOut.into()),
                (false, _) => Err(ErrorKind::BrokenPipe.into()),
            }
        }
    }
}

fn millis(t: Option<Duration>) -> u32 {
    t.map_or(INFINITE, |t| u32::try_from(t.as_millis()).unwrap_or(INFINITE - 1).min(INFINITE - 1))
}

/// Whether `e` says the other end is gone or this one was shut down: a read then answers "end of stream".
fn ended(e: &io::Error) -> bool {
    e.kind() == ErrorKind::BrokenPipe || matches!(e.raw_os_error(), Some(ERROR_BROKEN_PIPE | ERROR_NO_DATA | ERROR_PIPE_NOT_CONNECTED))
}

fn count(len: usize) -> u32 {
    u32::try_from(len).unwrap_or(u32::MAX)
}

impl Read for PipeStream {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if buf.is_empty() {
            return Ok(0);
        }
        let (at, len) = (buf.as_mut_ptr(), count(buf.len()));
        let ms = self.shared.read_ms.load(Ordering::Relaxed);
        // SAFETY: `buf` is borrowed until `run` returns, which is after the operation has ended.
        match self.run(ms, |pipe, o| unsafe { ReadFile(pipe, at.cast(), len, std::ptr::null_mut(), o) }) {
            Ok(n) => Ok(n as usize),
            Err(e) if ended(&e) => Ok(0),
            Err(e) => Err(e),
        }
    }
}

impl Write for PipeStream {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        if buf.is_empty() {
            return Ok(0);
        }
        let (at, len) = (buf.as_ptr(), count(buf.len()));
        let ms = self.shared.write_ms.load(Ordering::Relaxed);
        // SAFETY: as in `read`.
        self.run(ms, |pipe, o| unsafe { WriteFile(pipe, at.cast(), len, std::ptr::null_mut(), o) }).map(|n| n as usize)
    }
    /// Nothing is kept back here, and FlushFileBuffers would wait for the engine to read.
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

impl Stream for PipeStream {
    fn try_clone_box(&self) -> Result<Box<dyn Stream>, LinkError> {
        Ok(Box::new(self.try_clone()?))
    }
    fn shutdown(&self) {
        // SAFETY: the event is open as long as `shared` is.
        unsafe { SetEvent(self.shared.closed.as_raw_handle() as Handle) };
        // Every operation is ending now, so this waits a moment at most; closing the pipe tells the engine.
        self.shared.pipe.write().unwrap_or_else(|e| e.into_inner()).take();
    }
    fn set_write_timeout(&self, t: Option<Duration>) {
        self.shared.write_ms.store(millis(t), Ordering::Relaxed);
    }
}

pub struct PipeTransport;

impl Transport for PipeTransport {
    fn connect(&self, endpoint: &Path) -> Result<Box<dyn Stream>, LinkError> {
        let shown = endpoint.display().to_string();
        if !shown.to_ascii_lowercase().starts_with(PIPE_PREFIX) {
            return Err(LinkError::NotASocket(shown));
        }
        if shown.chars().count() > MAX_SOCKET_PATH {
            return Err(LinkError::PathTooLong(shown));
        }
        let since = Instant::now();
        loop {
            let opened = OpenOptions::new().read(true).write(true).share_mode(0).custom_flags(FILE_FLAG_OVERLAPPED).security_qos_flags(SECURITY_IDENTIFICATION).open(endpoint);
            match opened {
                Ok(pipe) => return Ok(Box::new(PipeStream::new(pipe)?)),
                Err(e) => match e.raw_os_error() {
                    Some(ERROR_PIPE_BUSY) if since.elapsed() < BUSY_WAIT => std::thread::sleep(Duration::from_millis(10)),
                    Some(ERROR_PIPE_BUSY) => return Err(LinkError::Refused(shown)),
                    Some(ERROR_FILE_NOT_FOUND) => return Err(LinkError::NotFound(shown)),
                    _ => return Err(LinkError::Io(format!("{shown}: {e}"))),
                },
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use std::io::{BufRead, BufReader};
    use std::sync::mpsc;

    use super::*;

    unsafe extern "system" {
        fn CreateNamedPipeW(name: *const u16, open: u32, mode: u32, instances: u32, out: u32, inn: u32, ms: u32, attributes: *const c_void) -> Handle;
        fn ConnectNamedPipe(pipe: Handle, o: *mut Overlapped) -> i32;
    }

    fn name(what: &str) -> String {
        format!("{PIPE_PREFIX}zene-link-test-{}-{what}", std::process::id())
    }

    /// One instance of a pipe made with the engine's own flags; `accept` waits for its client.
    fn instance(name: &str) -> PipeStream {
        let wide: Vec<u16> = name.encode_utf16().chain([0]).collect();
        const DUPLEX_OVERLAPPED: u32 = 3 | FILE_FLAG_OVERLAPPED;
        const REJECT_REMOTE_CLIENTS: u32 = 8;
        // SAFETY: `wide` ends in a NUL; the handle is checked and then owned by the stream.
        let h = unsafe { CreateNamedPipeW(wide.as_ptr(), DUPLEX_OVERLAPPED, REJECT_REMOTE_CLIENTS, 255, 1 << 16, 1 << 16, 0, std::ptr::null()) };
        assert_ne!(h as isize, -1, "{}", io::Error::last_os_error());
        PipeStream::new(unsafe { File::from_raw_handle(h) }).unwrap()
    }

    fn accept(s: &PipeStream) {
        const ERROR_PIPE_CONNECTED: i32 = 535;
        // SAFETY: as every operation of `run`.
        if let Err(e) = s.run(INFINITE, |pipe, o| unsafe { ConnectNamedPipe(pipe, o) }) {
            assert_eq!(e.raw_os_error(), Some(ERROR_PIPE_CONNECTED), "{e}");
        }
    }

    /// A client and a server end, connected.
    fn pair(what: &str) -> (Box<dyn Stream>, PipeStream) {
        let name = name(what);
        let server = instance(&name);
        let client = PipeTransport.connect(Path::new(&name)).unwrap();
        accept(&server);
        (client, server)
    }

    #[test]
    fn a_write_goes_out_while_another_handle_waits_in_a_read() {
        let (mut client, server) = pair("duplex");
        let reader = client.try_clone_box().unwrap();
        let (tx, rx) = mpsc::channel();
        let t = std::thread::spawn(move || {
            let mut line = String::new();
            BufReader::new(reader).read_line(&mut line).unwrap();
            tx.send(line).unwrap();
        });
        assert!(rx.recv_timeout(Duration::from_millis(100)).is_err(), "nothing was sent, yet the read ended");
        let mut back = server.try_clone_box().unwrap();
        client.write_all(b"ping\n").unwrap();
        let mut asked = String::new();
        BufReader::new(server).read_line(&mut asked).unwrap();
        back.write_all(b"pong\n").unwrap();
        assert_eq!((asked.as_str(), rx.recv_timeout(Duration::from_secs(5)).unwrap().as_str()), ("ping\n", "pong\n"));
        t.join().unwrap();
    }

    #[test]
    fn shutdown_ends_a_blocked_read_and_the_other_end_sees_it() {
        let (client, mut server) = pair("shutdown");
        let mut reader = client.try_clone_box().unwrap();
        let t = std::thread::spawn(move || reader.read(&mut [0u8; 8]).unwrap());
        std::thread::sleep(Duration::from_millis(50));
        client.shutdown();
        assert_eq!(t.join().unwrap(), 0);
        assert_eq!(server.read(&mut [0u8; 8]).unwrap(), 0, "the other end sees the end of the stream");
        assert!(client.try_clone_box().unwrap().write(b"x").is_err());
    }

    #[test]
    fn a_write_nobody_reads_times_out() {
        let (mut client, _server) = pair("stalled");
        client.set_write_timeout(Some(Duration::from_millis(200)));
        let e = client.write_all(&vec![b'x'; 8 << 20]).unwrap_err();
        assert_eq!(e.kind(), ErrorKind::TimedOut, "{e}");
    }

    #[test]
    fn a_busy_pipe_is_waited_for_and_missing_or_foreign_names_are_typed() {
        let busy = name("busy");
        let first = instance(&busy);
        let _held = PipeTransport.connect(Path::new(&busy)).unwrap();
        accept(&first);
        let (n, later) = (busy.clone(), Duration::from_millis(150));
        let t = std::thread::spawn(move || {
            std::thread::sleep(later);
            instance(&n)
        });
        assert!(PipeTransport.connect(Path::new(&busy)).is_ok(), "the next instance came within the wait");
        t.join().unwrap();
        assert!(matches!(PipeTransport.connect(Path::new(&name("nobody"))).err(), Some(LinkError::NotFound(_))));
        assert!(matches!(PipeTransport.connect(Path::new(r"C:\engine.sock")).err(), Some(LinkError::NotASocket(_))));
        let long = format!("{PIPE_PREFIX}{}", "x".repeat(300));
        assert!(matches!(PipeTransport.connect(Path::new(&long)).err(), Some(LinkError::PathTooLong(_))));
    }
}
