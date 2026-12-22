//! Windows: what [`crate::process::at_exit`] stands on. A job object that ends every process in it when its last
//! handle closes, which Windows does when this process ends, whatever way it ends (a kill too).

use std::ffi::c_void;
use std::io;
use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
use std::sync::OnceLock;

type Handle = *mut c_void;

/// `JOBOBJECT_EXTENDED_LIMIT_INFORMATION` (winnt.h) with its nested structures laid flat.
#[repr(C)]
#[derive(Default)]
struct Limits {
    process_time: i64,
    job_time: i64,
    flags: u32,
    min_working_set: usize,
    max_working_set: usize,
    active_processes: u32,
    affinity: usize,
    priority_class: u32,
    scheduling_class: u32,
    io: [u64; 6],
    memory: [usize; 4],
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn CreateJobObjectW(attributes: *const c_void, name: *const u16) -> Handle;
    fn SetInformationJobObject(job: Handle, class: i32, info: *const c_void, len: u32) -> i32;
    fn AssignProcessToJobObject(job: Handle, process: Handle) -> i32;
}

const EXTENDED_LIMIT_INFORMATION: i32 = 9;
const KILL_ON_JOB_CLOSE: u32 = 0x2000;

fn kill_on_close() -> io::Result<OwnedHandle> {
    // SAFETY: null attributes and name are allowed; the handle is checked, then owned; `limits` is the class's structure.
    unsafe {
        let h = CreateJobObjectW(std::ptr::null(), std::ptr::null());
        if h.is_null() {
            return Err(io::Error::last_os_error());
        }
        let job = OwnedHandle::from_raw_handle(h);
        let limits = Limits { flags: KILL_ON_JOB_CLOSE, ..Default::default() };
        let len = std::mem::size_of::<Limits>() as u32;
        if SetInformationJobObject(h, EXTENDED_LIMIT_INFORMATION, (&raw const limits).cast(), len) == 0 {
            return Err(io::Error::last_os_error());
        }
        Ok(job)
    }
}

/// End `child` when this process ends.
pub fn hold(child: &std::process::Child) -> io::Result<()> {
    static JOB: OnceLock<Option<OwnedHandle>> = OnceLock::new();
    let Some(job) = JOB.get_or_init(|| kill_on_close().ok()) else {
        return Err(io::Error::other("no job object could be made"));
    };
    // SAFETY: both handles are open for the length of the call.
    match unsafe { AssignProcessToJobObject(job.as_raw_handle() as Handle, child.as_raw_handle() as Handle) } {
        0 => Err(io::Error::last_os_error()),
        _ => Ok(()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_job_ends_its_process_when_it_closes() {
        assert_eq!(std::mem::size_of::<Limits>(), if cfg!(target_pointer_width = "64") { 144 } else { 112 });
        let job = kill_on_close().unwrap();
        let mut child = std::process::Command::new("ping").args(["-n", "60", "127.0.0.1"]).stdout(std::process::Stdio::null()).spawn().unwrap();
        // SAFETY: both handles are open.
        assert_ne!(unsafe { AssignProcessToJobObject(job.as_raw_handle() as Handle, child.as_raw_handle() as Handle) }, 0);
        assert!(child.try_wait().unwrap().is_none());
        let t0 = std::time::Instant::now();
        drop(job);
        child.wait().unwrap();
        assert!(t0.elapsed() < std::time::Duration::from_secs(10));
    }
}
