//! The fake engine's preferences (W6): the Settings catalogue (`settings.*`), the audio and MIDI
//! device lists, update checks, feedback routing, the crash reporter, safe start, telemetry and the
//! help reads, answered in the real engine's shapes and words (measured 2026-11-29 on
//! `0.4.0-alpha.8823`/`8824` in a sandbox; probes in the W6 scratch directory).
//!
//! The audio device list and choice are the recorder's (`record.rs`, Q050-514). Copied behaviour:
//! `settings.set`, the presets, `settings.import`,
//! `app.update_check_set` and `feedback.*` are ONE undo step each and announce an edit, but leave the
//! project's `modified` flag alone (`FPrefs`, journalled with the project, carried across
//! `project.new`/`open`); `crash.enable/disable`, `safestart.set_skip/clear` announce an edit and make
//! no step, `midi.reconnect_arm` neither (`FPrefsRt`, runtime state); `app.update_check_run` is refused while checks are
//! off (the fake never contacts anything, on or off); `crash.upload_report` is refused (no upload).

use std::collections::BTreeMap;

use serde_json::{Value, json};

use super::project::{FProject, Reply};

/// The MIDI inputs the fake's client lists.
pub const INPUTS: &[&str] = &["14:0 Midi Through:Midi Through Port-0"];

/// The engine's catalogue: (key, page, title), in its order.
pub const CATALOGUE: &[(&str, &str, &str)] = &[
    ("app/language", "General", "Language of the interface"),
    ("app/openlastproject", "General", "Open the last project at start"),
    ("app/nommpz", "General", "Save projects uncompressed (.mmp)"),
    ("app/disablebackup", "General", "Do not keep a backup when saving"),
    ("app/savecontainerv2", "General", "Save .mmpz projects as v2 containers (larger; older builds cannot open them)"),
    ("app/sololegacybehavior", "General", "Solo: the legacy behaviour"),
    ("app/loopmarkermode", "General", "How the loop markers are dragged"),
    ("ui/trackdeletionwarning", "General", "Warn before deleting a track"),
    ("ui/mixerchanneldeletionwarning", "General", "Warn before deleting a mixer channel"),
    ("tooltips/disabled", "General", "Hide tooltips"),
    ("ui/displaywaveform", "Display", "Draw the waveform of the output"),
    ("ui/printnotelabels", "Display", "Show note names on notes"),
    ("ui/showfaderticks", "Display", "Show tick marks on faders"),
    ("ui/compacttrackbuttons", "Display", "Compact track buttons"),
    ("ui/oneinstrumenttrackwindow", "Display", "Only one instrument window open at a time"),
    ("ui/sidebaronright", "Display", "Side bar on the right"),
    ("ui/letpreviewsfinish", "Display", "Let previews in the browser play to the end"),
    ("ui/smoothscroll", "Display", "Smooth scrolling in the editors"),
    ("ui/animateafp", "Display", "Animate the sample player"),
    ("ui/autoscroll", "Display", "Follow the play position in the editors"),
    ("ui/detachbehavior", "Display", "Where a detached window opens"),
    ("ui/vstalwaysontop", "Plug-ins", "Plug-in windows always on top"),
    ("ui/vstembedmethod", "Plug-ins", "How plug-in editors are embedded"),
    ("ui/enableautosave", "Saving", "Save a recovery copy automatically"),
    ("ui/enablerunningautosave", "Saving", "Also while playing"),
    ("ui/saveinterval", "Saving", "Minutes between recovery copies"),
    ("ui/disableautoquit", "Audio", "Keep instruments running when silent"),
    ("audioengine/framesperaudiobuffer", "Audio", "Buffer size (frames per period)"),
    ("audioengine/samplerate", "Audio", "Sample rate"),
    ("audioengine/sanitizemix", "Audio", "Clean the mix of invalid samples"),
    ("midi/autoquantize", "MIDI", "Quantise recorded notes automatically"),
    ("ui/scale", "Appearance", "Interface scale"),
    ("ui/palette", "Appearance", "Colour palette: dark, high contrast or light"),
    ("ui/density", "Appearance", "Accessible mode: larger targets, strong focus rings, high contrast, reduced motion"),
    ("ui/theme", "Customise", "Theme colours"),
    ("ui/header", "Customise", "Header buttons"),
    ("ui/shortcuts", "Customise", "Keyboard shortcuts"),
    ("ui/workflows", "Customise", "Workflows (the shared library)"),
    ("ui/workflows.scope", "Customise", "Where workflows are kept: shared by every project or with each project"),
    ("ui/shell.layouts", "Customise", "Saved window layouts"),
];

const DUMMY: &str = "Dummy (no sound output)";

/// Journalled preferences (the engine's configuration file).
#[derive(Clone, Debug, PartialEq)]
pub struct FPrefs {
    pub settings: BTreeMap<String, String>,
    pub presets: Vec<(String, BTreeMap<String, String>)>,
    pub updates: Option<bool>,
    pub prereleases: bool,
    pub feedback: bool,
}

impl Default for FPrefs {
    fn default() -> Self {
        FPrefs { settings: BTreeMap::new(), presets: Vec::new(), updates: None, prereleases: false, feedback: false }
    }
}

/// Runtime state: not journalled.
#[derive(Clone, Debug)]
pub struct FPrefsRt {
    pub crash_armed: bool,
    pub reconnect: bool,
    pub skip: bool,
    pub marker: bool,
    /// A crash report left by an earlier run (a test puts one there). The engine offers it at start,
    /// which writes its `offered` sentinel: it is then already acknowledged (measured).
    pub report: bool,
}

impl Default for FPrefsRt {
    fn default() -> Self {
        FPrefsRt { crash_armed: true, reconnect: true, skip: true, marker: true, report: false }
    }
}

fn s<'a>(a: &'a Value, k: &str) -> &'a str {
    a[k].as_str().unwrap_or("")
}

fn known(key: &str) -> bool {
    CATALOGUE.iter().any(|c| c.0 == key)
}

fn key_ok(key: &str) -> Result<(), (&'static str, String)> {
    match key.split_once('/') {
        Some((c, a)) if !c.is_empty() && !a.is_empty() => Ok(()),
        _ => Err(("invalid_args", format!("'{key}' is not a config key of the form <class>/<attribute>, e.g. audioengine/audiodev"))),
    }
}

fn entry(p: &FPrefs, c: &(&str, &str, &str)) -> Value {
    let v = p.settings.get(c.0);
    json!({"key": c.0, "page": c.1, "title": c.2, "present": v.is_some(), "value": v.cloned().unwrap_or_default()})
}

fn updates_json(p: &FPrefs) -> Value {
    json!({"answered": p.updates.is_some(), "current_version": "fake-1", "enabled": p.updates == Some(true), "feed": "https://api.github.com/repos/KRUZZZZY/zene-studio/releases?per_page=10",
        "in_progress": false, "last_check": "", "prereleases": p.prereleases, "result": {"notes": "", "reason": "", "state": "none", "title": "", "url": "", "version": ""}, "user_agent": "ZeneStudio/fake-1 (linux; x86_64)"})
}

/// The help reads and the journalled preferences' reads.
pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let f = &p.prefs;
    Some(Ok(match cmd {
        // W10: the position format, read (or "set" to what it already is: no step), as the engine answers.
        "transport.time_format" if a["format"].as_str().is_none_or(|x| x == time_format(f)) => time_format_json(time_format(f)),
        "settings.search" => {
            let words: Vec<String> = s(a, "text").to_lowercase().split_whitespace().map(String::from).collect();
            let found: Vec<Value> = CATALOGUE.iter().filter(|c| words.iter().all(|w| format!("{} {} {}", c.0, c.1, c.2).to_lowercase().contains(w.as_str()))).map(|c| entry(f, c)).collect();
            json!({"count": found.len(), "settings": found})
        }
        "settings.get" => {
            if let Err(e) = key_ok(s(a, "key")) {
                return Some(Err(e));
            }
            let v = f.settings.get(s(a, "key"));
            json!({"key": s(a, "key"), "present": v.is_some(), "value": v.cloned().unwrap_or_default()})
        }
        "settings.preset_list" => json!({"max_presets": 32, "presets": f.presets.iter().map(|(n, m)| json!({"name": n, "settings": m.len()})).collect::<Vec<_>>()}),
        "settings.export" => {
            let set: serde_json::Map<String, Value> = f.settings.iter().filter(|(k, _)| known(k)).map(|(k, v)| (k.clone(), json!(v))).collect();
            let n = set.len();
            if let Err(e) = std::fs::write(s(a, "file"), json!({"format": "zene-settings", "settings": set}).to_string()) {
                return Some(Err(("io", format!("cannot write '{}': {e}", s(a, "file")))));
            }
            json!({"file": s(a, "file"), "settings": n})
        }
        "audio.io_list" => json!({"backend": DUMMY, "device": DUMMY, "note": "this backend opens a stereo pair only: anything routed beyond outputs 1/2 plays nowhere (JACK, ALSA and PortAudio open more)",
            "inputs": {"buses": [{"available": true, "channels": "1/2", "kind": "stereo", "name": "In 1/2"}], "capture": false, "channels": [{"available": true, "name": "In 1", "number": 1}, {"available": true, "name": "In 2", "number": 2}], "granted": 2, "requested": 2},
            "outputs": {"buses": [{"available": true, "channels": "1/2", "kind": "stereo", "name": "Out 1/2"}], "channels": [{"available": true, "name": "Out 1", "number": 1}, {"available": true, "name": "Out 2", "number": 2}], "granted": 2, "multichannel": false, "requested": 2}, "routes": []}),
        "midi.device_list" => json!({"client": "ALSA-Sequencer (Advanced Linux Sound Architecture)", "configured": "", "count": 2, "readable": INPUTS, "writable": ["14:0 Midi Through:Midi Through Port-0"]}),
        "app.update_check_get" => {
            let mut v = updates_json(f);
            // W12: a check answered earlier in the session (placed by a test; nothing is ever requested).
            if let Some(r) = p.w12.update_result.as_ref().filter(|_| f.updates == Some(true)) {
                v["result"] = r.clone();
                v["last_check"] = json!("2026-11-29T12:00:00Z");
            }
            v
        }
        "app.update_check_run" if f.updates != Some(true) => return Some(Err(("refused", "update checks are off, so no request is made: turn them on with app.update_check_set first".into()))),
        // The fake makes no request at all: it only answers as the engine does when a check starts.
        "app.update_check_run" => json!({"started": true, "in_progress": true}),
        "feedback.get_state" => json!({"enabled": f.feedback, "feedback_routes": [], "pdc_suspended": f.feedback, "warning": "feedback routing can in some instances be useful, but can risk damaging audio equipment (REAPER User Guide, main changes 6.66-6.70)",
            "suspension": if f.feedback { "compensation is SUSPENDED for cycle-permitted sends" } else { "nothing is suspended: the submode is off" }}),
        "app.version" => json!({"product": "Zene Studio", "proto": 1, "version": "fake-1", "build_options": ""}),
        "app.whats_new" => json!({"all": [{"version": "0.5.0", "title": "Zene Studio 0.5.0", "items": ["Settings presets, search and backup (Customise > Settings)."]}], "notes": {}}),
        "app.tours" => json!({"tours": [{"name": "first-beat", "steps": 6, "title": "Your first beat"}, {"name": "mixing", "steps": 4, "title": "Mixing"}, {"name": "recording", "steps": 4, "title": "Recording"}]}),
        "app.ask" => {
            let q = s(a, "question").to_lowercase();
            let answers = if q.contains("record") {
                json!([{"id": "record", "kind": "manual", "score": 3.3, "title": "Recording", "text": "Arm a track with the record button in its header and press Record."}, {"id": "transport.record", "kind": "command", "score": 7.1, "title": "Record", "text": "Start playback in record mode."}])
            } else {
                json!([])
            };
            json!({"answers": answers, "offline": true, "searched": 961})
        }
        "telemetry.status" => json!({"compiled_in": true, "enabled": false, "may_send": false, "payload_json": "{\"client_version\":\"fake-1\",\"payload_schema_version\":\"1\"}", "transport_endpoint_reason": "no endpoint is configured (the telemetry/endpoint config key is empty)"}),
        _ => return None,
    }))
}

fn apply(f: &mut FPrefs, values: &BTreeMap<String, String>) -> Value {
    for (k, v) in values {
        f.settings.insert(k.clone(), v.clone());
    }
    json!({"applied": values.len(), "applies": "now; settings read at start take effect at the next start", "ignored": []})
}

/// The journalled preferences: `Some` for a command of theirs (the project's `modified` is untouched).
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let f = &mut p.prefs;
    Some(Ok(match cmd {
        // W10: a change of format is one undo step (a preference in the engine's config, `ui/timeformat`).
        "transport.time_format" => match s(a, "format") {
            x @ ("bars_beats" | "ticks" | "time") => {
                f.settings.insert("ui/timeformat".into(), x.into());
                time_format_json(x)
            }
            x => return Some(Err(("invalid_args", format!("format: '{x}' is not one of bars_beats, ticks, time")))),
        },
        "settings.set" => {
            let key = s(a, "key").to_string();
            if let Err(e) = key_ok(&key) {
                return Some(Err(e));
            }
            let previous = f.settings.insert(key.clone(), s(a, "value").to_string()).unwrap_or_default();
            json!({"key": key, "value": s(a, "value"), "previous": previous, "persisted": true, "present": true})
        }
        "settings.preset_save" => {
            let m: BTreeMap<String, String> = f.settings.iter().filter(|(k, _)| known(k)).map(|(k, v)| (k.clone(), v.clone())).collect();
            let n = m.len();
            f.presets.retain(|x| x.0 != s(a, "name"));
            f.presets.push((s(a, "name").to_string(), m));
            json!({"count": f.presets.len(), "name": s(a, "name"), "settings": n})
        }
        "settings.preset_apply" => match f.presets.iter().find(|x| x.0 == s(a, "name")).map(|x| x.1.clone()) {
            Some(m) => apply(f, &m),
            None => return Some(Err(("not_found", format!("no settings preset '{}'", s(a, "name"))))),
        },
        "settings.preset_remove" => {
            if !f.presets.iter().any(|x| x.0 == s(a, "name")) {
                return Some(Err(("not_found", format!("no settings preset '{}'", s(a, "name")))));
            }
            f.presets.retain(|x| x.0 != s(a, "name"));
            json!({"count": f.presets.len(), "name": s(a, "name")})
        }
        "settings.import" => {
            let file = s(a, "file");
            let v: Value = match std::fs::read_to_string(file).map_err(|e| e.to_string()).and_then(|t| serde_json::from_str(&t).map_err(|e| e.to_string())) {
                Ok(v) => v,
                Err(e) => return Some(Err(("invalid_args", format!("cannot read '{file}': {e}")))),
            };
            let m: BTreeMap<String, String> = v["settings"].as_object().into_iter().flatten().filter(|(k, _)| known(k)).filter_map(|(k, x)| x.as_str().map(|x| (k.clone(), x.to_string()))).collect();
            apply(f, &m)
        }
        "app.update_check_set" => {
            if let Some(e) = a["enabled"].as_bool() {
                f.updates = Some(e);
            } else if f.updates.is_none() {
                f.updates = Some(false);
            }
            if let Some(x) = a["prereleases"].as_bool() {
                f.prereleases = x;
            }
            json!({"answered": true, "enabled": f.updates == Some(true), "prereleases": f.prereleases})
        }
        "feedback.enable" | "feedback.disable" => {
            f.feedback = cmd == "feedback.enable";
            json!({"enabled": f.feedback, "feedback_routes": [], "pdc_suspended": f.feedback})
        }
        _ => return None,
    }))
}

/// Runtime state (no undo step): `Some((reply, announces an edit))` for a command of theirs.
pub fn interface(rt: &mut FPrefsRt, cmd: &str, a: &Value) -> Option<(Reply, bool)> {
    const REPORT: &str = "/fake/workspace/crash-reports/zene-crash-report.txt";
    Some(match cmd {
        "crash.list_reports" => (Ok(json!({"agree": true, "armed": rt.crash_armed, "installed": rt.crash_armed, "pending": false, "offered": rt.report, "report_count": u8::from(rt.report), "report_path": REPORT,
            "reports": if rt.report { json!([{"bytes": 80, "exists": true, "modified_unix": 1795928853, "path": REPORT}]) } else { json!([]) },
            "upload": {"supported": false, "note": "this build has no upload: include/CrashReporter.h states that the module has no socket, no DNS, no telemetry and no network code of any kind, and the report is a local text file a human attaches to a bug report by hand. crash.upload_report is registered and refuses, so the absence is answerable rather than a mystery"}})), false),
        "crash.enable" | "crash.disable" => {
            rt.crash_armed = cmd == "crash.enable";
            (Ok(json!({"armed": rt.crash_armed, "enabled": rt.crash_armed, "installed": rt.crash_armed})), true)
        }
        "crash.acknowledge_report" if rt.report => (Err(("refused", format!("crash.acknowledge_report: the report at {REPORT} is ALREADY acknowledged (its `offered` sentinel exists), so nothing was changed"))), false),
        "crash.acknowledge_report" => (Err(("not_found", format!("crash.acknowledge_report: there is no report to acknowledge at {REPORT}"))), false),
        "crash.discard_report" if rt.report => {
            rt.report = false;
            (Ok(json!({"discarded": true, "offered": false, "pending": false, "removed_count": 2, "report_path": REPORT})), false)
        }
        "crash.discard_report" => (Err(("not_found", format!("crash.discard_report: there is no crash report to discard at {REPORT} (and no offered sentinel beside it), so nothing was written"))), false),
        "crash.upload_report" => (Err(("refused", "crash.upload_report: this build has NO upload. Nothing was sent and nothing was written.".into())), false),
        "midi.reconnect_status" => (Ok(json!({"assignment_count": 0, "assignments": [], "client": "ALSA-Sequencer (Advanced Linux Sound Architecture)", "enabled": rt.reconnect, "live_count": 0, "lost": 0, "lost_count": 0, "notice": "polled", "persisted": rt.reconnect, "reconnects": 0})), false),
        "midi.reconnect_arm" => {
            let was = rt.reconnect;
            rt.reconnect = a["enabled"].as_bool().unwrap_or(true);
            (Ok(json!({"changed": was != rt.reconnect, "enabled": rt.reconnect, "persisted": rt.reconnect, "notice": "polled"})), false)
        }
        "safestart.get_state" => (Ok(json!({"safe_start": false, "marker_present": rt.marker, "skip_enabled": rt.skip, "previous_run_exited_cleanly": true, "acknowledged": false,
            "offer": {"made": false, "text": "Nothing is offered: this session did not start safe."}})), false),
        "safestart.set_skip" => {
            let was = rt.skip;
            rt.skip = a["enabled"].as_bool().unwrap_or(true);
            (Ok(json!({"changed": was != rt.skip, "skip_enabled": rt.skip, "was": was, "safe_start": false, "marker_present": rt.marker})), true)
        }
        "safestart.clear" => {
            rt.marker = false;
            (Ok(json!({"cleared": true, "marker_present": false})), true)
        }
        "safestart.acknowledge" => (Err(("not_found", "safestart.acknowledge: this session did not start safe, so there is no offer of a normal start to accept".into())), false),
        _ => return None,
    })
}

fn time_format(f: &FPrefs) -> &str {
    f.settings.get("ui/timeformat").map_or("bars_beats", String::as_str)
}

/// `transport.time_format`'s answer (measured on `0.4.0-alpha.8829`).
fn time_format_json(x: &str) -> Value {
    let label = match x {
        "ticks" => "Ticks",
        "time" => "Time (min:sec)",
        _ => "Bars|Beats",
    };
    json!({"format": x, "formats": ["bars_beats", "ticks", "time"], "label": label})
}
