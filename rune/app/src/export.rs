//! Render and export (Q050-513): File > Render / Export... asks for the settings and the file, then
//! the engine renders the saved-or-not session (`render.render`) while the UI goes on.
//!
//! - **The question is modal only while it asks** (format, range, render preset, destination, and a
//!   confirmation before replacing a file it names). Starting the render closes it; the render then
//!   runs in the background and a card at the bottom right shows it: the task's stable name, its
//!   phase as observed (sent, the engine's task running, checking the file), the time so far, that
//!   the engine measures no percentage, Cancel, and at the end the outcome, which stays there to be
//!   read until it is dismissed (File > Render Status shows it again). Transport and editing never
//!   wait for it (the interaction contract's §2.5 items 4 and 5).
//! - **The engine is the truth**: the formats are its `render.render` schema's (what this build has
//!   encoders for), the sample rate and bit depth are its export preset's (`export.preset_list`), the
//!   render is its task (`task.list`), and the file is believed only after `zene_link::export`
//!   has read it back. A demo has no renderer and says so.
//! - Choosing a render preset is `export.preset_apply`, which the engine records as a step in the
//!   project's undo journal and announces as a project change (measured): the dialog says so, and
//!   Undo names it "Render Preset".
//!
//! `export_ui.rs` draws the question and the card; `zene_link::export` runs and checks the render.

use std::path::PathBuf;
use std::time::Duration;

use rune::TextEdit;
use serde_json::{Value, json};
use zene_link::export::{FORMATS, Outcome, Phase, RenderJob, RenderRequest, destination, expected_duration};
use zene_link::{Completion, ConnOptions, Connection};

use crate::model::*;
use crate::state::App;

/// What part of the song to render.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RangeChoice {
    /// The whole song (the engine renders to the bar after the last clip).
    Song,
    /// The loop region.
    Loop,
    /// From the start of one bar to the end of another (typed).
    Bars,
    /// W11: an exact span in engine ticks (Range > Render Range: no rounding to bars).
    Span,
    /// W11: the song without the extra bar at its end (the Qt dialog's "Export as loop").
    SongExact,
}

#[derive(Clone, Debug)]
pub struct ExportDialog {
    pub format: String,
    pub range: RangeChoice,
    pub path: TextEdit,
    pub from_bar: TextEdit,
    pub to_bar: TextEdit,
    pub problem: Option<String>,
    /// The file that exists and would be replaced: asked once, by name.
    pub overwrite: Option<PathBuf>,
    /// W11: `stereo` or `surround` (one WAV channel per speaker of a surround master).
    pub channels: String,
    /// W11: the exact span a Span range renders, in engine ticks.
    pub span: Option<(i64, i64)>,
    /// W19: the file's encoder where it is not the settings': kbit/s of an MP3 or Ogg, a FLAC's level; and how often
    /// the range (a whole song's loop section) plays, typed.
    pub bit_rate: Option<i64>,
    pub compression: Option<i64>,
    pub repeats: TextEdit,
}

/// The export UI's state in the App: the question, and whether the render card shows.
#[derive(Clone, Debug, Default)]
pub struct ExportUi {
    pub dialog: Option<ExportDialog>,
    pub card: bool,
}

#[derive(Clone, Debug, PartialEq)]
pub enum ExportCmd {
    /// Open the question (File > Render / Export...).
    Open,
    Format(String),
    Range(RangeChoice),
    /// Type into the destination field (scripts).
    Path(String),
    /// Type the bars of a Bars range (scripts).
    Bars(String, String),
    /// Apply an engine render preset (`None`: the engine's defaults).
    Preset(Option<String>),
    /// Render (or, with a file to replace, ask first).
    Start,
    /// Replace the named file and render.
    ConfirmOverwrite,
    CloseDialog,
    Cancel,
    ShowCard,
    HideCard,
    /// W11 (`export_more.rs`): the channels, an exact span, the song without its extra bar.
    Channels(String),
    Span(i64, i64),
    /// W19 (`export_more.rs`): this file's bit rate and FLAC level (`None`: the settings'), the repeats typed (scripts).
    BitRate(Option<i64>),
    Compression(Option<i64>),
    Repeats(String),
}

/// The engine's render settings as last read.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Settings {
    pub sample_rate: u32,
    pub bit_depth: String,
    pub stereo_mode: String,
    pub preset: Option<String>,
    /// W19: the encoder the applied preset sets, if it does.
    pub bit_rate: Option<i64>,
    pub compression: Option<i64>,
}

/// W19: what the engine's encoders take and what a render uses unless told otherwise (`export.get_settings`).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Encoders {
    pub bit_rates: Vec<i64>,
    pub bit_rate: i64,
    pub level: i64,
    pub level_max: i64,
}

impl Encoders {
    /// `None` for an engine that publishes none.
    pub fn parse(v: &Value) -> Option<Encoders> {
        let bit_rates: Vec<i64> = v["bit_rate_choices"].as_array()?.iter().filter_map(Value::as_i64).collect();
        Some(Encoders { bit_rates, bit_rate: v["bit_rate"].as_i64()?, level: v["compression_level"].as_i64()?, level_max: v["compression_level_max"].as_i64()? })
    }
}

#[derive(Clone, Debug, Default)]
pub struct RenderInfo {
    pub formats: Vec<String>,
    /// The formats came from the engine's own schema (else the built-in list, said so).
    pub formats_from_engine: bool,
    pub settings: Option<Settings>,
    pub presets: Vec<String>,
    /// W19: the encoders' settings, and whether a render can repeat its range (`render.render`'s `loop_repeats`).
    pub encoders: Option<Encoders>,
    pub repeats: bool,
}

/// A render that has ended: what was asked, how it went, how long the engine took.
#[derive(Clone, Debug)]
pub struct Finished {
    pub req: RenderRequest,
    pub outcome: Outcome,
    pub reply_ms: Option<f64>,
    pub task: Option<zene_link::export::TaskSeen>,
}

/// The engine half: reads, the running job, the last result. Held by the engine link.
#[derive(Default)]
pub struct Renderer {
    pub info: RenderInfo,
    schema_gen: Option<u64>,
    schema_req: Option<u64>,
    presets_req: Option<u64>,
    want_presets: bool,
    /// W19: `export.get_settings`, read with the presets and again after one is applied.
    want_encoders: bool,
    encoders_req: Option<u64>,
    want_preset: Option<Option<String>>,
    preset_req: Option<u64>,
    pub job: Option<RenderJob>,
    queued: Option<RenderRequest>,
    pub last: Option<Finished>,
    messages: Vec<String>,
    /// Requests that are journal steps of the engine (sent here, named for Undo): (id, cmd, name).
    steps: Vec<(u64, &'static str, &'static str)>,
    /// Measurements: the schema read's size.
    pub schema_bytes: usize,
    /// Renders ended so far (the view redraws when it changes).
    pub finished: u64,
    /// Bumped when a settings read is answered (formats, presets, a preset applied): the open question
    /// redraws with what the engine said instead of "Reading the engine's render settings...".
    pub settings_seen: u64,
}

impl Renderer {
    pub fn take_messages(&mut self) -> Vec<String> {
        let mut m = std::mem::take(&mut self.messages);
        if let Some(j) = &mut self.job {
            m.extend(j.take_messages());
        }
        m
    }
    pub fn take_steps(&mut self) -> Vec<(u64, &'static str, &'static str)> {
        std::mem::take(&mut self.steps)
    }
    pub fn running(&self) -> bool {
        self.job.is_some() || self.queued.is_some()
    }
    /// A read of the render settings is wanted or unanswered (the formats, the presets, a preset being
    /// applied): the link is not idle until they are answered, so a settle waits for them.
    pub fn reading(&self) -> bool {
        self.want_presets || self.want_preset.is_some() || self.schema_req.is_some() || self.presets_req.is_some() || self.preset_req.is_some() || self.want_encoders || self.encoders_req.is_some()
    }
    /// Read the presets (and, once per connection, the formats) again: the question is opening.
    pub fn refresh(&mut self) {
        self.want_encoders = true;
        self.want_presets = true;
    }
    pub fn start(&mut self, req: RenderRequest) -> Result<(), String> {
        if self.running() {
            return Err("A render is already running: wait for it to end or cancel it".into());
        }
        self.queued = Some(req);
        Ok(())
    }
    pub fn cancel(&mut self) -> Result<(), String> {
        match (&mut self.job, self.queued.take()) {
            (_, Some(_)) => {
                self.messages.push("Render cancelled before it was sent: nothing was written".into());
                Ok(())
            }
            (Some(j), None) => j.cancel(),
            (None, None) => Err("No render is running".into()),
        }
    }
    pub fn apply_preset(&mut self, name: Option<String>) -> Result<(), String> {
        if self.running() {
            return Err("The render settings cannot change while a render runs".into());
        }
        self.want_preset = Some(name);
        Ok(())
    }

    /// Once per frame on the commands connection (`generation` names the connection; `socket` is
    /// where a render opens its own).
    pub fn pump(&mut self, conn: &Connection, generation: u64, socket: &std::path::Path) {
        if self.want_presets && self.schema_gen != Some(generation) && self.schema_req.is_none() {
            // The formats this build renders: `render.render`'s schema (once per connection; the
            // registry is large, ~0.9 MB, so it is read when the question first opens, not at start).
            if let Ok(id) = conn.send("control.commands_list", json!({})) {
                self.schema_req = Some(id);
                self.schema_gen = Some(generation);
            }
        }
        if self.want_presets && self.presets_req.is_none() {
            if let Ok(id) = conn.send("export.preset_list", json!({})) {
                self.presets_req = Some(id);
                self.want_presets = false;
            }
        }
        if self.want_encoders && self.encoders_req.is_none() {
            if let Ok(id) = conn.send("export.get_settings", json!({})) {
                self.encoders_req = Some(id);
                self.want_encoders = false;
            }
        }
        if self.preset_req.is_none() {
            if let Some(name) = self.want_preset.take() {
                let args = match &name {
                    Some(n) => json!({"name": n}),
                    None => json!({}),
                };
                match conn.send("export.preset_apply", args) {
                    Ok(id) => {
                        self.preset_req = Some(id);
                        self.steps.push((id, "export.preset_apply", "Render Preset"));
                    }
                    Err(e) => self.messages.push(format!("The render preset was not changed: {e}")),
                }
            }
        }
        if let Some(req) = self.queued.take() {
            self.job = Some(RenderJob::start(socket, req, ConnOptions::default()));
        }
        if let Some(j) = &mut self.job {
            j.pump(conn);
            if let Phase::Finished(outcome) = j.phase() {
                let j = self.job.take().unwrap();
                self.finished += 1;
                self.messages.push(sentence(&j.req, &outcome));
                self.last = Some(Finished { req: j.req.clone(), outcome, reply_ms: j.reply_ms(), task: j.task.clone() });
            }
        }
    }

    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if let Some(j) = &mut self.job {
            if j.on_completion(c) {
                return true;
            }
        }
        if [self.schema_req, self.presets_req, self.preset_req, self.encoders_req].contains(&Some(c.id)) {
            self.settings_seen += 1;
        }
        if self.schema_req == Some(c.id) {
            self.schema_req = None;
            match &c.result {
                Ok(v) => {
                    self.schema_bytes = v.to_string().len();
                    let cmd = v["commands"].as_array().into_iter().flatten().find(|x| x["id"] == "render.render");
                    let list: Vec<String> = cmd.and_then(|x| x["args_schema"]["properties"]["format"]["enum"].as_array()).into_iter().flatten().filter_map(|f| f.as_str().map(String::from)).collect();
                    self.info.repeats = cmd.is_some_and(|x| x["args_schema"]["properties"]["loop_repeats"].is_object());
                    if !list.is_empty() {
                        self.info.formats = list;
                        self.info.formats_from_engine = true;
                    }
                }
                Err(_) => self.schema_gen = None,
            }
            return true;
        }
        if self.presets_req == Some(c.id) {
            self.presets_req = None;
            if let Ok(v) = &c.result {
                self.see_presets(v);
            }
            return true;
        }
        if self.encoders_req == Some(c.id) {
            self.encoders_req = None;
            self.info.encoders = c.result.as_ref().ok().and_then(Encoders::parse);
            return true;
        }
        if self.preset_req == Some(c.id) {
            self.preset_req = None;
            self.want_encoders = true;
            match &c.result {
                Ok(v) => {
                    self.info.settings = Some(settings(v));
                    let s = self.info.settings.as_ref().unwrap();
                    self.messages.push(format!("Render settings: {} (the engine records this as an undo step)", describe(s)));
                }
                Err(e) => self.messages.push(format!("The render preset was not changed: {}", reason(e))),
            }
            return true;
        }
        false
    }

    fn see_presets(&mut self, v: &Value) {
        self.info.presets = v["presets"].as_array().into_iter().flatten().filter_map(|p| p["name"].as_str().map(String::from)).collect();
        self.info.settings = Some(settings(&v["settings"]));
    }

    /// The formats to offer: the engine's, else the built-in list.
    pub fn formats(&self) -> Vec<String> {
        if self.info.formats.is_empty() { FORMATS.iter().map(|s| s.to_string()).collect() } else { self.info.formats.clone() }
    }
}

fn reason(e: &zene_link::LinkError) -> String {
    match e {
        zene_link::LinkError::Remote { message, .. } => message.clone(),
        e => e.to_string(),
    }
}

fn settings(v: &Value) -> Settings {
    Settings {
        sample_rate: v["sample_rate"].as_u64().unwrap_or(44_100) as u32,
        bit_depth: v["bit_depth"].as_str().unwrap_or("16").into(),
        stereo_mode: v["stereo_mode"].as_str().unwrap_or("").into(),
        preset: v["applied_preset"].as_str().filter(|s| !s.is_empty()).map(String::from),
        bit_rate: v["bit_rate"].as_i64(),
        compression: v["compression_level"].as_i64(),
    }
}

pub fn describe(s: &Settings) -> String {
    let stereo = match s.stereo_mode.as_str() {
        "jointstereo" => "joint stereo",
        "mono" => "mono",
        _ => "stereo",
    };
    let src = match &s.preset {
        Some(p) => format!("preset \"{p}\""),
        None => "the engine's defaults".into(),
    };
    format!("{:.1} kHz, {}-bit, {stereo}{} ({src})", s.sample_rate as f64 / 1000.0, s.bit_depth, crate::export_more::encoder_words(s.bit_rate, s.compression))
}

/// The one sentence a finished render is announced with (once, in the status line).
pub fn sentence(req: &RenderRequest, o: &Outcome) -> String {
    let name = req.out.file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    match o {
        Outcome::Done(f) => {
            let dur = f.duration_s.map_or("duration not read for this format".into(), |d| format!("{d:.2} s"));
            let sound = match f.silent() {
                Some(true) => "; the file is SILENT (no 100 ms window above -60 dBFS)".to_string(),
                Some(false) => format!(", peak {:.1} dBFS", f.audio.as_ref().map_or(0.0, |a| a.peak_dbfs())),
                None => String::new(),
            };
            format!("Rendered {name}: {}, {dur}{sound}", f.format.to_uppercase())
        }
        Outcome::Failed(why) => format!("Render of {name} failed: {why}"),
        Outcome::Cancelled(_) => format!("Render of {name} cancelled: nothing was written; an existing file of that name is as it was"),
        Outcome::CheckFailed(why, _) => format!("Render of {name} is not usable: {why}"),
    }
}

/// A typed bar number (1-based).
fn bar_number(text: &str, what: &str) -> Result<i64, String> {
    let n: i64 = text.trim().parse().map_err(|_| format!("{what}: \"{}\" is not a bar number", text.trim()))?;
    if n < 1 { Err(format!("{what}: bars start at 1")) } else { Ok(n) }
}

/// Engine ticks (48 a beat) of a UI tick count (480 a beat).
pub fn engine_ticks(ui: i64) -> i64 {
    ui * 48 / TPB
}

impl ExportDialog {
    pub fn new(format: &str, default_dir: Option<PathBuf>, song: &str) -> ExportDialog {
        let dir = default_dir.unwrap_or_else(std::env::temp_dir);
        let stem: String = song.chars().map(|c| if c.is_alphanumeric() || c == '-' || c == '_' { c } else { '-' }).collect();
        let stem = if stem.trim_matches('-').is_empty() { "render".to_string() } else { stem };
        let path = dir.join(format!("{stem}.{format}"));
        ExportDialog { format: format.into(), range: RangeChoice::Song, path: TextEdit::new(path.display().to_string()), from_bar: TextEdit::new("1"), to_bar: TextEdit::new("4"), problem: None, overwrite: None, channels: "stereo".into(), span: None, bit_rate: None, compression: None, repeats: TextEdit::new("1") }
    }

    /// The range in engine ticks, or why it cannot be rendered.
    pub fn ticks(&self, p: &Project) -> Result<Option<(i64, i64)>, String> {
        match self.range {
            RangeChoice::Span | RangeChoice::SongExact => crate::export_more::exact(self, p),
            RangeChoice::Song => Ok(None),
            RangeChoice::Loop => match p.loop_region {
                Some(l) if l.end > l.start => Ok(Some((engine_ticks(l.start), engine_ticks(l.end)))),
                _ => Err("This project has no loop region to render".into()),
            },
            RangeChoice::Bars => {
                let (a, b) = (bar_number(&self.from_bar.text, "From")?, bar_number(&self.to_bar.text, "To")?);
                if b < a {
                    return Err(format!("To (bar {b}) is before From (bar {a})"));
                }
                Ok(Some((engine_ticks((a - 1) * BAR), engine_ticks(b * BAR))))
            }
        }
    }

    /// The format's extension in the path follows a format change (only when it was the old one's).
    pub fn set_format(&mut self, f: &str) {
        let old = format!(".{}", self.format);
        if self.path.text.to_lowercase().ends_with(&old) {
            let keep = self.path.text.len() - old.len();
            let text = format!("{}.{f}", &self.path.text[..keep]);
            self.path = TextEdit::new(text);
        }
        self.format = f.into();
        self.problem = None;
        self.overwrite = None;
    }
}

/// The request the question describes, checked: the file (the extension follows the format), the
/// range and the duration it should have.
pub fn request(d: &ExportDialog, p: &Project) -> Result<RenderRequest, String> {
    let out = destination(&d.path.text, &d.format)?;
    let range = d.ticks(p)?;
    let song_end = p.clips.iter().map(|c| engine_ticks(c.start + c.len)).max().unwrap_or(0);
    let repeats = crate::export_more::repeats(d)?;
    let expected = crate::export_more::repeated(d, p, repeats, expected_duration(range, song_end, p.tempo as f64, engine_ticks(BAR)));
    let channels = (d.channels == "surround").then(|| d.channels.clone());
    // W19: an encoder's setting goes with a format that has it; the engine refuses it beside another.
    let (bit_rate, compression) = (d.bit_rate.filter(|_| crate::export_more::has_bit_rate(&d.format)), d.compression.filter(|_| d.format == "flac"));
    Ok(RenderRequest { out, format: d.format.clone(), range, expected, channels, bit_rate, compression, repeats })
}

/// Elapsed time as the card says it.
pub fn clock(d: Duration) -> String {
    let s = d.as_secs_f64();
    if s < 60.0 { format!("{s:.1} s") } else { format!("{}:{:04.1}", (s / 60.0) as u64, s % 60.0) }
}

impl App {
    pub fn run_export(&mut self, c: ExportCmd) {
        match c {
            ExportCmd::Open => {
                let Some(r) = self.engine.renderer() else {
                    self.status = "Rendering needs the engine: start Zene with --engine-bin or attach with --engine. The demo has no renderer".into();
                    return;
                };
                r.refresh();
                let format = self.export.dialog.as_ref().map_or("wav".to_string(), |d| d.format.clone());
                let dir = self.engine.file_info().and_then(|i| i.file).and_then(|f| f.parent().map(PathBuf::from));
                if self.export.dialog.is_none() {
                    self.export.dialog = Some(ExportDialog::new(&format, dir, &self.file_title().unwrap_or_else(|| self.project.name.clone())));
                }
                self.menu = None;
            }
            ExportCmd::Format(f) => {
                if let Some(d) = &mut self.export.dialog {
                    d.set_format(&f);
                }
            }
            ExportCmd::Range(r) => {
                if let Some(d) = &mut self.export.dialog {
                    d.range = r;
                    d.problem = None;
                }
            }
            ExportCmd::Path(p) => {
                if let Some(d) = &mut self.export.dialog {
                    d.path = TextEdit::new(p);
                    d.overwrite = None;
                }
            }
            ExportCmd::Bars(a, b) => {
                if let Some(d) = &mut self.export.dialog {
                    d.range = RangeChoice::Bars;
                    d.from_bar = TextEdit::new(a);
                    d.to_bar = TextEdit::new(b);
                }
            }
            ExportCmd::Preset(name) => match self.engine.renderer().map(|r| r.apply_preset(name)) {
                Some(Err(e)) => self.status = e,
                None => self.status = "Render presets are the engine's: no engine is attached".into(),
                Some(Ok(())) => {}
            },
            ExportCmd::Start | ExportCmd::ConfirmOverwrite => self.start_render(c == ExportCmd::ConfirmOverwrite),
            ExportCmd::CloseDialog => self.export.dialog = None,
            ExportCmd::Cancel => match self.engine.renderer().map(|r| r.cancel()) {
                Some(Ok(())) => self.status = "Cancelling the render (through the engine's task list)".into(),
                Some(Err(e)) => self.status = e,
                None => {}
            },
            ExportCmd::ShowCard => {
                self.export.card = true;
                self.menu = None;
            }
            ExportCmd::HideCard => self.export.card = false,
            c => self.run_export_more(c),
        }
    }

    fn start_render(&mut self, confirmed: bool) {
        let Some(d) = self.export.dialog.clone() else { return };
        let req = match request(&d, &self.project) {
            Ok(r) => r,
            Err(e) => {
                if let Some(d) = &mut self.export.dialog {
                    d.problem = Some(e.clone());
                }
                self.status = format!("Not rendered: {e}");
                return;
            }
        };
        if req.out.exists() && !(confirmed && d.overwrite.as_ref() == Some(&req.out)) {
            if let Some(d) = &mut self.export.dialog {
                d.overwrite = Some(req.out.clone());
                d.problem = None;
            }
            return;
        }
        let name = req.task_title();
        match self.engine.renderer().map(|r| r.start(req)) {
            Some(Ok(())) => {
                self.export.dialog = None;
                self.export.card = true;
                self.status = format!("{name}: sent to the engine; it renders in the background");
            }
            Some(Err(e)) => {
                if let Some(d) = &mut self.export.dialog {
                    d.problem = Some(e.clone());
                }
                self.status = e;
            }
            None => self.status = "Rendering needs the engine".into(),
        }
    }
}

/// A command script line `render.*` (headless runs and tests).
pub fn parse(id: &str, rest: &str) -> Result<ExportCmd, String> {
    let rest = rest.trim();
    Ok(match id {
        "render.open" => ExportCmd::Open,
        "render.format" => ExportCmd::Format(rest.to_lowercase()),
        "render.range" => match rest {
            "song" => ExportCmd::Range(RangeChoice::Song),
            "loop" => ExportCmd::Range(RangeChoice::Loop),
            "song_exact" => ExportCmd::Range(RangeChoice::SongExact),
            r => match r.split_once(char::is_whitespace) {
                Some((a, b)) => ExportCmd::Bars(a.into(), b.trim().into()),
                None => return Err(format!("render.range: song, loop or FROM TO bars (got '{r}')")),
            },
        },
        "render.path" => ExportCmd::Path(rest.into()),
        "render.channels" => ExportCmd::Channels(rest.into()),
        "render.bit_rate" => ExportCmd::BitRate(crate::export_more::setting(rest)?),
        "render.compression" => ExportCmd::Compression(crate::export_more::setting(rest)?),
        "render.repeats" => ExportCmd::Repeats(rest.into()),
        "render.preset" => ExportCmd::Preset((!rest.is_empty() && rest != "-").then(|| rest.to_string())),
        "render.start" => ExportCmd::Start,
        "render.replace" => ExportCmd::ConfirmOverwrite,
        "render.close" => ExportCmd::CloseDialog,
        "render.cancel" => ExportCmd::Cancel,
        "render.status" => ExportCmd::ShowCard,
        _ => return Err(format!("unknown command: {id}")),
    })
}
