//! A render through the engine and the check of the file it wrote (Q050-513).
//!
//! `render.render` renders the session in a child process and answers only when the child ends; the
//! connection that sent it gets nothing else first, while every other connection is served
//! (`docs/RENDER-CHILD-WAIT.md` in the engine tree). So a render here runs on a connection AND a
//! thread of its own: the UI's commands connection and its frames never wait for it. Meanwhile the
//! render is a task in the engine's task list (`task.list`: kind `render`, title `Render <file>`,
//! state `running`, `progress` -1 because the engine measures none), which the tracker reads on the
//! commands connection to show that the engine has the render and to cancel it (`task.cancel`).
//! Nothing here invents a percentage: the phases are what was observed.
//!
//! When the reply comes, the file is checked from its own bytes before success is claimed: it
//! exists and is the size the engine reported, its SHA-256 equals the engine's (so an older file of
//! the same name is never taken for this render), its container is the format asked for, its
//! duration (WAV, FLAC, Ogg Vorbis headers) is the expected one, and for WAV how much of it is
//! sound ([`crate::wav`]). A render the engine refused, a cancelled one and a file that fails the
//! check each end differently and say why.

use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde_json::{Value, json};

use crate::conn::{Completion, ConnOptions, Connection};
use crate::error::LinkError;
use crate::media;
use crate::transport::default_transport;
use crate::wav::{self, WavStats};

/// The formats every engine build so far renders (`render.render`'s `format` enum lists what the
/// running build has encoders for; read it when it can be read).
pub const FORMATS: [&str; 4] = ["wav", "flac", "ogg", "mp3"];
/// How far a measured duration may be from the expected one. The engine renders in whole periods
/// (measured: 88,064 frames for a 2.000 s bar at 44.1 kHz, 3 ms short).
pub const DURATION_TOLERANCE_S: f64 = 0.05;
/// The engine's own bound on a render child is 10 minutes; the reply is waited for a little longer.
pub const RENDER_TIMEOUT: Duration = Duration::from_secs(660);
/// How often the task list is read while a render runs.
pub const TASK_POLL: Duration = Duration::from_millis(250);

/// What the user asked for.
#[derive(Clone, Debug, PartialEq, Default)]
pub struct RenderRequest {
    pub out: PathBuf,
    pub format: String,
    /// `[start, end)` in engine ticks; `None`: the whole song.
    pub range: Option<(i64, i64)>,
    /// The duration the file should have, and how it was worked out (shown with the result).
    pub expected: Option<(f64, String)>,
    /// `render.render`'s `channels` (W11): `surround` writes one WAV channel per speaker of a surround
    /// master; `None` leaves the engine's default (stereo, a surround master folded down).
    pub channels: Option<String>,
    /// W19: the encoder of this file, over the render preset's: kbit/s (mp3, ogg), FLAC's level. `None`: the settings'.
    pub bit_rate: Option<i64>,
    pub compression: Option<i64>,
    /// W19: how often the range (of a whole song: its loop section) plays; 0 and 1: once.
    pub repeats: i64,
}

impl RenderRequest {
    pub fn args(&self) -> Value {
        let mut a = json!({"out": self.out.display().to_string(), "format": self.format});
        if let Some((s, e)) = self.range {
            a["start_ticks"] = json!(s);
            a["end_ticks"] = json!(e);
        }
        if let Some(c) = &self.channels {
            a["channels"] = json!(c);
        }
        let more = [("bit_rate", self.bit_rate), ("compression_level", self.compression), ("loop_repeats", Some(self.repeats).filter(|n| *n > 1))];
        for (k, v) in more.into_iter().filter_map(|(k, v)| Some((k, v?))) {
            a[k] = json!(v);
        }
        a
    }
    /// The task title the engine gives this render (`ControlCommandsProject.cpp`: "Render <file name>").
    pub fn task_title(&self) -> String {
        format!("Render {}", self.out.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default())
    }
}

/// Turn a typed destination into the file to render to, or say why it cannot be one. Checked here,
/// before anything is sent, is only what Rune can see for itself: an absolute path; a name whose
/// extension is the format's (added when there is none; a different audio extension is refused,
/// because the engine writes the format asked for whatever the name says: measured, a FLAC file
/// named `.wav`); a folder that exists and can be written to; not a folder itself. Everything else
/// is the engine's to refuse, and its reason is shown.
pub fn destination(text: &str, format: &str) -> Result<PathBuf, String> {
    let text = text.trim();
    if text.is_empty() {
        return Err("Type the file to render to".into());
    }
    let mut p = PathBuf::from(text);
    if !p.is_absolute() {
        return Err(format!("\"{text}\" is not a full path: type the whole path, from the root of the disk"));
    }
    match p.extension().map(|e| e.to_string_lossy().to_lowercase()) {
        None => {
            p.set_extension(format);
        }
        Some(e) if e == format || (format == "ogg" && e == "oga") => {}
        Some(e) if FORMATS.contains(&e.as_str()) || e == "wave" || e == "aiff" => {
            return Err(format!("The name ends in .{e} but the format is {}: the engine writes {} whatever the name says. Change the name or the format", format.to_uppercase(), format.to_uppercase()));
        }
        Some(_) => {
            // "song.final": an extension that is not a format's; the format's is added.
            let name = format!("{}.{format}", p.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default());
            p.set_file_name(name);
        }
    }
    if p.is_dir() {
        return Err(format!("{} is a folder: type a file name inside it", p.display()));
    }
    let dir = p.parent().filter(|d| !d.as_os_str().is_empty()).ok_or("The path names no folder")?;
    match std::fs::metadata(dir) {
        Err(_) => return Err(format!("The folder {} does not exist: nothing was rendered", dir.display())),
        Ok(m) if !m.is_dir() => return Err(format!("{} is not a folder: nothing was rendered", dir.display())),
        Ok(_) => {}
    }
    // Ask the file system the way the engine's write would: create and remove a probe beside it.
    let probe = dir.join(format!(".zene-rune-render-probe-{}", std::process::id()));
    match std::fs::OpenOptions::new().write(true).create_new(true).open(&probe) {
        Ok(_) => {
            let _ = std::fs::remove_file(&probe);
        }
        Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {}
        Err(e) => return Err(format!("The folder {} cannot be written to ({e}): nothing was rendered", dir.display())),
    }
    Ok(p)
}

/// The file the engine wrote, as Rune read it back.
#[derive(Clone, Debug, PartialEq)]
pub struct FileReport {
    pub path: PathBuf,
    pub format: String,
    pub bytes: u64,
    pub sample_rate: Option<u32>,
    pub channels: Option<u16>,
    pub bit_depth: Option<String>,
    /// From the file's own header; `None` for MP3 (not read).
    pub duration_s: Option<f64>,
    pub expected: Option<(f64, String)>,
    /// WAV only: peak, RMS and the sound windows.
    pub audio: Option<WavStats>,
    pub sha256: String,
    pub preset: String,
}

impl FileReport {
    pub fn silent(&self) -> Option<bool> {
        self.audio.as_ref().map(WavStats::is_silent)
    }
    pub fn to_json(&self) -> Value {
        json!({"path": self.path.display().to_string(), "format": self.format, "bytes": self.bytes, "sample_rate": self.sample_rate, "channels": self.channels,
               "bit_depth": self.bit_depth, "duration_s": self.duration_s, "expected_s": self.expected.as_ref().map(|e| e.0), "expected_how": self.expected.as_ref().map(|e| e.1.clone()),
               "audio": self.audio.as_ref().map(WavStats::to_json), "sha256": self.sha256, "preset": self.preset})
    }
}

/// How a render ended.
#[derive(Clone, Debug, PartialEq)]
pub enum Outcome {
    /// The file is there and passed every check.
    Done(FileReport),
    /// The engine refused or the render failed: its reason. Nothing was claimed.
    Failed(String),
    /// Cancelled from the task list; the destination is as it was.
    Cancelled(String),
    /// The engine answered success but the file is not what it said (missing, empty, older,
    /// another format, another length): what is wrong. Never shown as success.
    CheckFailed(String, Option<FileReport>),
}

/// Where a render is, as observed.
#[derive(Clone, Debug, PartialEq)]
pub enum Phase {
    /// Connecting the render's own connection and sending.
    Starting,
    /// Sent; waiting for the engine's reply.
    Rendering,
    /// Replied; reading the file back.
    Checking,
    Finished(Outcome),
}

/// The engine's task-list entry for the render.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct TaskSeen {
    pub id: i64,
    pub state: String,
    pub status: String,
    /// The engine's `progress`, when it measures one (it reports -1 for renders).
    pub progress: Option<f64>,
}

struct JobState {
    phase: Phase,
    /// When `render.render` went out on the render connection.
    sent: Option<Instant>,
    /// The engine's reply time, milliseconds from send.
    reply_ms: Option<f64>,
}

/// One render: its thread, its task in the engine and its cancel.
pub struct RenderJob {
    pub req: RenderRequest,
    state: Arc<Mutex<JobState>>,
    pub started: Instant,
    started_epoch_ms: i64,
    pub task: Option<TaskSeen>,
    task_req: Option<u64>,
    last_poll: Option<Instant>,
    cancel_req: Option<u64>,
    /// The user asked to cancel (sent once the task's id is known).
    pub cancel_wanted: bool,
    messages: Vec<String>,
    /// Task-list reads sent (measurements).
    pub polls: u32,
}

fn epoch_ms(t: SystemTime) -> i64 {
    t.duration_since(UNIX_EPOCH).map_or(0, |d| d.as_millis() as i64)
}

impl RenderJob {
    /// Start a render of `req` on a connection of its own to `socket`. Returns at once.
    pub fn start(socket: &Path, req: RenderRequest, opts: ConnOptions) -> RenderJob {
        let state = Arc::new(Mutex::new(JobState { phase: Phase::Starting, sent: None, reply_ms: None }));
        let (st, sock, r) = (state.clone(), socket.to_path_buf(), req.clone());
        let begun = SystemTime::now();
        let spawned = std::thread::Builder::new().name("zene-render".into()).spawn(move || run(&st, &sock, &r, begun, opts));
        if let Err(e) = spawned {
            state.lock().unwrap().phase = Phase::Finished(Outcome::Failed(format!("the render could not be started: {e}")));
        }
        RenderJob { req, state, started: Instant::now(), started_epoch_ms: epoch_ms(begun), task: None, task_req: None, last_poll: None, cancel_req: None, cancel_wanted: false, messages: Vec::new(), polls: 0 }
    }

    pub fn phase(&self) -> Phase {
        self.state.lock().unwrap().phase.clone()
    }
    pub fn finished(&self) -> bool {
        matches!(self.phase(), Phase::Finished(_))
    }
    /// Milliseconds from sending `render.render` to its reply, once replied.
    pub fn reply_ms(&self) -> Option<f64> {
        self.state.lock().unwrap().reply_ms
    }
    /// Milliseconds since `render.render` went out (while it runs).
    pub fn sent_for(&self) -> Option<Duration> {
        self.state.lock().unwrap().sent.map(|s| s.elapsed())
    }
    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    /// Ask for the cancel: `task.cancel` as soon as the engine's task is known.
    pub fn cancel(&mut self) -> Result<(), String> {
        match self.phase() {
            Phase::Finished(_) => Err("The render has already ended".into()),
            Phase::Checking => Err("The engine has finished the render; Rune is reading the file back".into()),
            _ => {
                self.cancel_wanted = true;
                Ok(())
            }
        }
    }

    /// Once per frame, on the commands connection: read the task list while the render runs (at
    /// most one read in flight, every `TASK_POLL`), and send a wanted cancel.
    pub fn pump(&mut self, conn: &Connection) {
        let rendering = matches!(self.phase(), Phase::Starting | Phase::Rendering);
        if let (true, Some(t), None) = (self.cancel_wanted && rendering, self.task.as_ref(), self.cancel_req) {
            if let Ok(id) = conn.send("task.cancel", json!({"id": t.id})) {
                self.cancel_req = Some(id);
            }
        }
        if !rendering || self.task_req.is_some() || self.last_poll.is_some_and(|t| t.elapsed() < TASK_POLL) {
            return;
        }
        if let Ok(id) = conn.send("task.list", json!({})) {
            self.task_req = Some(id);
            self.last_poll = Some(Instant::now());
            self.polls += 1;
        }
    }

    /// A reply on the commands connection, if it is one of ours.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.task_req == Some(c.id) {
            self.task_req = None;
            if let Ok(v) = &c.result {
                self.see_tasks(v);
            }
            return true;
        }
        if self.cancel_req == Some(c.id) {
            if let Err(e) = &c.result {
                // Too late (it ended) or refused: said; the render's own reply decides the outcome.
                self.messages.push(format!("The cancel was not taken: {}", reason(e)));
                self.cancel_wanted = false;
            }
            return true;
        }
        false
    }

    /// The engine's entry for this render: the newest render task with this file's title that
    /// started no earlier than this render (2 s of clock slack).
    fn see_tasks(&mut self, v: &Value) {
        let title = self.req.task_title();
        let found = v["tasks"].as_array().into_iter().flatten()
            .filter(|t| t["kind"] == "render" && t["title"].as_str() == Some(title.as_str()) && t["started_ms"].as_i64().unwrap_or(0) >= self.started_epoch_ms - 2000)
            .max_by_key(|t| t["id"].as_i64().unwrap_or(0));
        if let Some(t) = found {
            let p = t["progress"].as_f64().filter(|p| (0.0..=1.0).contains(p) && t["state"] == "running");
            self.task = Some(TaskSeen { id: t["id"].as_i64().unwrap_or(0), state: t["state"].as_str().unwrap_or("").into(), status: t["status"].as_str().unwrap_or("").into(), progress: p });
        }
    }
}

fn reason(e: &LinkError) -> String {
    match e {
        LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

/// The render thread: send, wait for the reply, read the file back.
fn run(st: &Mutex<JobState>, socket: &Path, req: &RenderRequest, begun: SystemTime, opts: ConnOptions) {
    let finish = |o: Outcome| st.lock().unwrap().phase = Phase::Finished(o);
    let conn = match Connection::open(&*default_transport(), socket, opts) {
        Ok(c) => c,
        Err(e) => return finish(Outcome::Failed(format!("Rune could not open a connection for the render: {e}"))),
    };
    let t0 = Instant::now();
    {
        let mut s = st.lock().unwrap();
        s.phase = Phase::Rendering;
        s.sent = Some(t0);
    }
    let reply = conn.call("render.render", req.args(), RENDER_TIMEOUT);
    conn.close();
    st.lock().unwrap().reply_ms = Some(t0.elapsed().as_secs_f64() * 1000.0);
    match reply {
        Err(LinkError::Remote { message, .. }) if message.contains("cancelled") => finish(Outcome::Cancelled(message)),
        Err(e @ LinkError::Remote { .. }) => finish(Outcome::Failed(reason(&e))),
        Err(LinkError::Timeout { ms, .. }) => finish(Outcome::Failed(format!("no answer from the engine within {} s; the render may still be running in the engine's task list", ms / 1000))),
        Err(e) => finish(Outcome::Failed(format!("the connection to the engine ended during the render ({e}); no file is claimed"))),
        Ok(v) => {
            st.lock().unwrap().phase = Phase::Checking;
            finish(inspect(&v, req, begun));
        }
    }
}

/// Read the file the engine says it wrote and compare it with what was asked and what the engine
/// reported. Public for the tests.
pub fn inspect(reply: &Value, req: &RenderRequest, begun: SystemTime) -> Outcome {
    let path = reply["path"].as_str().map(PathBuf::from).unwrap_or_else(|| req.out.clone());
    let fail = |why: String, r: Option<FileReport>| Outcome::CheckFailed(format!("The engine reported success, but {why}"), r);
    let meta = match std::fs::metadata(&path) {
        Ok(m) => m,
        Err(e) => return fail(format!("{} cannot be read ({e})", path.display()), None),
    };
    if meta.len() == 0 {
        return fail(format!("{} is empty", path.display()), None);
    }
    // Leading bytes for the container and the encoded formats' headers; WAV is read whole below.
    let head = match read_head(&path, &req.format) {
        Ok(b) => b,
        Err(e) => return fail(format!("{} cannot be read ({e})", path.display()), None),
    };
    let sha = media::sha256_file(&path).unwrap_or_default();
    let mut r = FileReport {
        path: path.clone(),
        format: media::sniff(&head).unwrap_or("unknown").to_string(),
        bytes: meta.len(),
        sample_rate: reply["sample_rate"].as_u64().map(|v| v as u32),
        channels: reply["channels"].as_u64().map(|v| v as u16),
        bit_depth: reply["bit_depth"].as_str().map(String::from),
        duration_s: None,
        expected: req.expected.clone(),
        audio: None,
        sha256: sha.clone(),
        preset: reply["applied_preset"].as_str().unwrap_or("").to_string(),
    };
    if let Some(b) = reply["bytes"].as_u64().filter(|b| *b != meta.len()) {
        return fail(format!("{} is {} bytes and the engine reported {b}", path.display(), meta.len()), Some(r));
    }
    if let Some(s) = reply["sha256"].as_str().filter(|s| !s.is_empty() && *s != sha) {
        return fail(format!("{} is not the file the engine wrote (its SHA-256 differs from the engine's {}...): it was changed or replaced", path.display(), &s[..s.len().min(12)]), Some(r));
    }
    if meta.modified().is_ok_and(|m| m + Duration::from_secs(2) < begun) {
        return fail(format!("{} is older than this render: it is a previous file, not this render's", path.display()), Some(r));
    }
    if r.format != req.format {
        return fail(format!("{} holds {} data, not the {} asked for", path.display(), r.format.to_uppercase(), req.format.to_uppercase()), Some(r));
    }
    let header = match r.format.as_str() {
        "wav" => match wav::analyze(&path) {
            Ok(w) => {
                r.sample_rate = Some(w.sample_rate);
                r.channels = Some(w.channels);
                if let Some(f) = reply["frames"].as_u64().filter(|f| *f != w.frames) {
                    let n = w.frames;
                    r.audio = Some(w);
                    return fail(format!("its header holds {n} frames and the engine reported {f}"), Some(r));
                }
                let d = w.duration_s;
                r.audio = Some(w);
                Some(d)
            }
            Err(e) => return fail(format!("{} is not a readable WAV file ({e})", path.display()), Some(r)),
        },
        "flac" => media::flac_info(&head).map(|i| {
            r.sample_rate = Some(i.sample_rate);
            r.channels = Some(i.channels);
            i.duration_s()
        }),
        "ogg" => match std::fs::read(&path).ok().and_then(|b| media::ogg_vorbis_info(&b)) {
            Some(i) => {
                r.sample_rate = Some(i.sample_rate);
                r.channels = Some(i.channels);
                Some(i.duration_s())
            }
            None => None,
        },
        _ => None,
    };
    r.duration_s = header;
    if let (Some(d), Some((want, how))) = (header, &req.expected) {
        if (d - want).abs() > DURATION_TOLERANCE_S {
            return fail(format!("{} lasts {d:.3} s and {want:.3} s was expected ({how})", path.display()), Some(r));
        }
    }
    Outcome::Done(r)
}

fn read_head(path: &Path, format: &str) -> std::io::Result<Vec<u8>> {
    use std::io::Read;
    let mut f = std::fs::File::open(path)?;
    let mut b = vec![0u8; if format == "wav" { 64 } else { 64 * 1024 }];
    let n = f.read(&mut b)?;
    b.truncate(n);
    Ok(b)
}

/// The duration a render should have, and how it was worked out. `range`: `[start, end)` ticks;
/// `None`: the whole song, which the engine renders to the bar after the last clip's end (measured
/// on `0.4.0-alpha.8823`: a song ending at bar 4 exactly renders 5 bars, one ending inside bar 8
/// renders 8). Assumes one tempo and `ticks_per_bar` (4/4: 192): a tempo map or another metre would
/// show as a duration mismatch, which says so.
pub fn expected_duration(range: Option<(i64, i64)>, song_end: i64, tempo: f64, ticks_per_bar: i64) -> Option<(f64, String)> {
    if tempo <= 0.0 || ticks_per_bar <= 0 {
        return None;
    }
    let secs = |ticks: i64| ticks as f64 * 60.0 / tempo / 48.0;
    let bar = |t: i64| t as f64 / ticks_per_bar as f64;
    Some(match range {
        Some((s, e)) => (secs(e - s), format!("{} bars at {tempo} bpm", fmt_bars(bar(e - s)))),
        None => {
            let bars = song_end.max(0) / ticks_per_bar + 1;
            (secs(bars * ticks_per_bar), format!("the song to the bar after its last clip: {bars} bars at {tempo} bpm"))
        }
    })
}

fn fmt_bars(b: f64) -> String {
    if (b - b.round()).abs() < 1e-9 { format!("{}", b.round() as i64) } else { format!("{b:.2}") }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("zene-export-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn destinations_are_checked_before_anything_is_sent() {
        let d = tmp("dest");
        let s = |p: &Path| p.display().to_string();
        assert!(destination("", "wav").is_err());
        assert!(destination("song.wav", "wav").unwrap_err().contains("not a full path"));
        assert_eq!(destination(&s(&d.join("song")), "flac").unwrap(), d.join("song.flac"));
        assert_eq!(destination(&s(&d.join("song.final")), "wav").unwrap(), d.join("song.final.wav"));
        assert_eq!(destination(&s(&d.join("Song.WAV")), "wav").unwrap(), d.join("Song.WAV"));
        assert!(destination(&s(&d.join("song.wav")), "flac").unwrap_err().contains("the format is FLAC"));
        assert!(destination(&s(&d.join("missing/x.wav")), "wav").unwrap_err().contains("does not exist"));
        std::fs::create_dir_all(d.join("dir.wav")).unwrap();
        assert!(destination(&s(&d.join("dir.wav")), "wav").unwrap_err().contains("is a folder"));
        assert!(std::fs::read_dir(&d).unwrap().all(|e| !e.unwrap().file_name().to_string_lossy().contains("probe")), "the write probe is removed");
    }

    #[test]
    fn the_expected_duration_follows_the_engines_rule() {
        // A song ending exactly at bar 4 renders 5 bars; one ending inside bar 8 renders 8 (measured).
        assert_eq!(expected_duration(None, 768, 120.0, 192).unwrap().0, 10.0);
        assert_eq!(expected_duration(None, 1374, 120.0, 192).unwrap().0, 16.0);
        assert_eq!(expected_duration(None, 168, 120.0, 192).unwrap().0, 2.0);
        let (s, how) = expected_duration(Some((192, 576)), 0, 120.0, 192).unwrap();
        assert_eq!((s, how.as_str()), (4.0, "2 bars at 120 bpm"));
        assert!(expected_duration(None, 0, 0.0, 192).is_none());
    }

    #[test]
    fn a_file_is_believed_only_when_it_is_the_one_the_engine_wrote() {
        let d = tmp("inspect");
        let out = d.join("r.wav");
        // One second of a quiet tone at 8 kHz, stereo 16-bit.
        let pcm: Vec<u8> = (0..8000).flat_map(|i| {
            let v = ((i as f64 * 0.3).sin() * 8000.0) as i16;
            [v.to_le_bytes(), v.to_le_bytes()].concat()
        }).collect();
        let bytes = wav::pcm_bytes(&pcm, 2, 8000, 16);
        std::fs::write(&out, &bytes).unwrap();
        let sha = media::sha256_file(&out).unwrap();
        let req = RenderRequest { out: out.clone(), format: "wav".into(), range: Some((0, 96)), expected: Some((1.0, "test".into())), ..Default::default() };
        let reply = json!({"path": out.display().to_string(), "frames": 8000, "bytes": bytes.len(), "sha256": sha, "sample_rate": 8000, "bit_depth": "16"});
        let begun = SystemTime::now() - Duration::from_secs(1);
        match inspect(&reply, &req, begun) {
            Outcome::Done(r) => {
                assert_eq!((r.format.as_str(), r.sample_rate, r.channels, r.bytes), ("wav", Some(8000), Some(2), bytes.len() as u64));
                assert!((r.duration_s.unwrap() - 1.0).abs() < 1e-9 && r.silent() == Some(false));
            }
            o => panic!("{o:?}"),
        }
        let check = |reply: Value, req: &RenderRequest, begun: SystemTime| match inspect(&reply, req, begun) {
            Outcome::CheckFailed(why, _) => why,
            o => panic!("expected a failed check, got {o:?}"),
        };
        // Another file under the engine's name (a stale one): its hash gives it away.
        assert!(check(json!({"path": out.display().to_string(), "sha256": "00ff", "bytes": bytes.len()}), &req, begun).contains("SHA-256"));
        // A file from before this render started.
        assert!(check(json!({"path": out.display().to_string()}), &req, SystemTime::now() + Duration::from_secs(60)).contains("older than this render"));
        // The wrong length, the wrong container, an empty file, no file.
        let long = RenderRequest { expected: Some((2.0, "2 bars".into())), ..req.clone() };
        assert!(check(reply.clone(), &long, begun).contains("lasts 1.000 s and 2.000 s was expected (2 bars)"));
        let flac = RenderRequest { format: "flac".into(), ..req.clone() };
        assert!(check(reply.clone(), &flac, begun).contains("holds WAV data, not the FLAC"));
        assert!(check(json!({"path": out.display().to_string(), "frames": 7999}), &req, begun).contains("engine reported 7999"));
        std::fs::write(&out, b"").unwrap();
        assert!(check(json!({"path": out.display().to_string()}), &req, begun).contains("is empty"));
        std::fs::remove_file(&out).unwrap();
        assert!(check(json!({"path": out.display().to_string()}), &req, begun).contains("cannot be read"));
    }
}
