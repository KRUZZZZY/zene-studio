//! W9: the drum rack panel (Qt `DrumRackPanel.cpp`) for the selected drum rack (its folder track):
//! the pads drawn as a grid (name and trigger key; each a focusable button that selects the pad),
//! the selected pad's name (typed), trigger key (stepped by a semitone or an octave), sample
//! (replaced by a chosen file) and its own effect chain on its channel (add a built-in effect,
//! bypass, remove: `plugin.*` on the pad's channel, refused where the chain is shared), Add Pad
//! (`track.drum_rack_pad_add`) and, for any other track, a new drum rack from the chosen file
//! (`track.drum_rack`). A file is chosen by typing its path or with Browse (the system dialog).
//! Reads: `track.drum_rack_get_state`; every edit is one engine undo step.

use rune::{El, TextEdit, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::DeskView;
use crate::desk_ui::{act, btn, chip, column, note};
use crate::state::*;
use crate::theme::*;
use crate::ui::{entry, label, on_do};

pub const FILE: &str = "w9.sample";

pub fn wants(s: &App) -> Vec<(String, Value)> {
    s.focus_track().map(|id| vec![("track.drum_rack_get_state".to_string(), json!({"track": crate::devices_w9::trk(id)}))]).unwrap_or_default()
}

/// The chosen sample file (typed, or from the system dialog).
pub fn chosen(s: &App) -> String {
    s.proj.text(FILE).trim().to_string()
}

/// The file chooser shared by the W9 views: a typed path (Enter keeps it), Browse (the system
/// dialog) and the chosen file said. `kp` prefixes the keys (`<kp>-path`, `<kp>-browse`).
pub fn file_row(s: &App, t: &Theme, kp: &str) -> El {
    rune::col().gap(3.0)
        .child(entry(t, &format!("{kp}-path"), "File path (Enter keeps it)", 230.0, &s.desk.rack.path, |s| &mut s.desk.rack.path, |s, text| { s.proj.set_text(FILE, text.trim()); true }))
        .child(btn(t, format!("{kp}-browse"), "Browse...", "Choose a file with the system dialog".into(), Command::Proj(crate::proj::ProjCmd::Browse(FILE.into()))))
        .child(note(t, if chosen(s).is_empty() { "No file chosen.".to_string() } else { format!("Chosen: {}", chosen(s)) }))
}

fn file_col(s: &App, t: &Theme, folder: Option<&str>) -> El {
    let mut c = column(t, "drum-file", "Sample file", Some(260.0)).child(file_row(s, t, "drum"));
    let f = chosen(s);
    match folder {
        Some(fd) => c = c.child(btn(t, "drum-add-pad".into(), "Add pad", "Add a pad playing the chosen file".into(), act("track.drum_rack_pad_add", json!({"track": fd, "sample": f}), "Add Pad"))),
        None => c = c.child(btn(t, "drum-new".into(), "New drum rack", "Build a drum rack whose first pad plays the chosen file".into(), act("track.drum_rack", json!({"name": "Drum Rack", "pads": [{"sample": f}]}), "New Drum Rack"))),
    }
    c
}

fn pad_tile(s: &App, t: &Theme, p: &Value, i: usize) -> El {
    let id = p["track"].as_str().unwrap_or("").to_string();
    let (n, k) = (p["name"].as_str().unwrap_or("").to_string(), p["key"].as_i64().unwrap_or(36));
    let on = s.desk.rack.pad.as_deref() == Some(id.as_str());
    let id2 = id.clone();
    on_do(crate::ui::toggle(t, on, t.accent).key(format!("drum-pad-{i}")).w(76.0).h(52.0).label(format!("Pad {}: {n}, key {}", i + 1, crate::rack_ui::note_name(k))).help(format!("Select pad {}", i + 1))
        .child(rune::col().gap(2.0).child(label(n.clone(), T_SMALL, if on { t.on_accent } else { t.text }).truncate()).child(label(crate::rack_ui::note_name(k), T_NUM_SMALL, if on { t.on_accent } else { t.text_dim }))), move |s: &mut App| {
            s.desk.rack.pad = Some(id2.clone());
            s.desk.rack.pad_name = TextEdit::new(&n);
        })
}

fn pad_col(s: &App, t: &Theme, p: &Value) -> El {
    let id = p["track"].as_str().unwrap_or("").to_string();
    let (n, k) = (p["name"].as_str().unwrap_or("").to_string(), p["key"].as_i64().unwrap_or(36));
    let mut c = column(t, "drum-pad", &format!("Pad: {n}"), Some(300.0))
        .child(row().gap(3.0).center_y().child(label("Name", T_SMALL, t.text_dim).w(50.0)).child(entry(t, "drum-name", &format!("Name of pad {n} (Enter renames it)"), 180.0, &s.desk.rack.pad_name, |s| &mut s.desk.rack.pad_name, submit_name)));
    let key = |by: i64| act("track.drum_rack_pad_set", json!({"track": id, "key": k + by}), "Pad Key");
    let mut kr = row().gap(2.0).center_y().role("group").label(format!("Trigger key of pad {n}: {}", crate::rack_ui::note_name(k))).child(label(format!("Key {}", crate::rack_ui::note_name(k)), T_SMALL, t.text).w(70.0));
    for (txt, by) in [("-12", -12), ("-1", -1), ("+1", 1), ("+12", 12)] {
        let msg = Command::Desk(crate::desk::DeskCmd::Say(format!("The trigger key is 0..127: {} is outside it", k + by)));
        kr = kr.child(btn(t, format!("drum-key{txt}"), txt, format!("Trigger key of pad {n} {txt}"), if (0..=127).contains(&(k + by)) { key(by) } else { msg }));
    }
    let smp = p["sample"].as_str().filter(|x| !x.is_empty()).unwrap_or("(embedded)").to_string();
    c = c.child(kr).child(label(format!("Sample: {}", smp.rsplit('/').next().unwrap_or(&smp)), T_SMALL, t.text_dim).truncate().help(smp.clone()))
        .child(btn(t, "drum-sample".into(), "Use the chosen file", format!("Replace the sample of pad {n} with the chosen file"), act("track.drum_rack_pad_set", json!({"track": id, "sample": chosen(s)}), "Pad Sample")));
    let ch = p["channel"].as_str().unwrap_or("").to_string();
    let shared = p["chain_shared"] == true;
    c = c.child(crate::ui::section(t, "Effects"));
    for fx in p["chain"].as_array().into_iter().flatten() {
        let (fid, dn, on) = (fx["id"].as_str().unwrap_or("").to_string(), fx["display_name"].as_str().unwrap_or("").to_string(), fx["enabled"] != false);
        c = c.child(row().gap(3.0).center_y().role("listitem").label(format!("{dn}{}", if on { "" } else { " (bypassed)" }))
            .child(label(dn.clone(), T_SMALL, t.text).grow(1.0))
            .child(chip(t, format!("drum-fx-on-{fid}"), if on { "On" } else { "Off" }, format!("{dn} on pad {n} (press to switch)"), on, act("plugin.bypass", json!({"target": ch, "plugin": fid, "bypass": on}), "Bypass Pad Effect")))
            .child(btn(t, format!("drum-fx-rm-{fid}"), "Remove", format!("Remove {dn} from pad {n}"), act("plugin.unload", json!({"target": ch, "plugin": fid}), "Remove Pad Effect"))));
    }
    if shared {
        return c.child(note(t, "This pad's channel is shared with other tracks: its effects are edited on the channel."));
    }
    let mut add = row().w_full().flex_wrap().gap(2.0).label("Add a built-in effect to this pad");
    for e in s.engine.mixer_view().map(|m| m.catalog.clone()).unwrap_or_default().iter().filter(|e| e.problem.is_none()).take(12) {
        add = add.child(btn(t, format!("drum-fx-add-{}", e.device), &e.name, format!("Add {} to pad {n}", e.name), act("plugin.load", json!({"target": ch, "device": e.device}), "Add Pad Effect")));
    }
    c.child(add)
}

fn submit_name(s: &mut App, text: String) -> bool {
    let Some(pad) = s.desk.rack.pad.clone() else { return true };
    if text.trim().is_empty() {
        s.status = "A pad needs a name: nothing was sent".into();
        return false;
    }
    s.run(act("track.drum_rack_pad_set", json!({"track": pad, "name": text.trim()}), "Pad Name"));
    true
}

pub fn view(s: &App, t: &Theme, d: &DeskView) -> El {
    let r0 = row().grow(1.0).min_w(0.0).h_full().gap(1.0).scroll_x();
    let Some(id) = s.focus_track() else {
        return r0.child(column(t, "drum-none", "Drum rack", None).child(note(t, "Select a drum rack's folder track, or any track to build a new drum rack.")));
    };
    let tr = crate::devices_w9::trk(id);
    let Some(v) = d.get("track.drum_rack_get_state", &json!({"track": tr})).cloned() else {
        let why = d.failure("track.drum_rack_get_state", &json!({"track": tr})).map(String::from);
        return r0.child(column(t, "drum-none", "Drum rack", Some(320.0)).child(note(t, why.map_or("Reading the drum rack...".to_string(), |w| format!("{w}. Select a drum rack's folder track, or build one from a file.")))))
            .child(file_col(s, t, None));
    };
    let pads = v["pads"].as_array().cloned().unwrap_or_default();
    let mut grid = column(t, "drum-grid", &format!("Drum rack: {} ({} pads, bus {})", v["name"].as_str().unwrap_or(""), pads.len(), v["bus"].as_str().unwrap_or("")), Some(340.0));
    for (r, chunk) in pads.chunks(4).enumerate() {
        let mut line = row().gap(4.0);
        for (k, p) in chunk.iter().enumerate() {
            line = line.child(pad_tile(s, t, p, r * 4 + k));
        }
        grid = grid.child(line);
    }
    let mut r0 = r0.child(grid);
    if let Some(p) = pads.iter().find(|p| Some(p["track"].as_str().unwrap_or("")) == s.desk.rack.pad.as_deref()) {
        r0 = r0.child(pad_col(s, t, p));
    }
    r0.child(file_col(s, t, Some(&tr)))
}
