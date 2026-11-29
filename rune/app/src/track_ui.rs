//! W9: the track's own column of the Devices panel's Instrument view - what the Qt instrument track
//! window (`InstrumentTrackWindow.cpp`) and sample track window (`SampleTrackWindow.cpp`) carry
//! above their tabs, for the selected instrument or sample track: its name (typed; `track.rename`),
//! mute and solo, the mixer channel it feeds (previous / next, a channel of its own), and for an
//! instrument track the note delay (`track.set_delay`, read back from the engine), opening a file
//! in the instrument (`plugin.open_file`: a sample in the Audio File Processor, an .sfz in the SFZ
//! Player) and the track preset (`track.preset_save` / `track.preset_load`, the window's Save
//! button). The window's Effects tab is the Chain view; its Plugin tab the Synth view.
//!
//! Not here, because the engine has no command for them (W9 report,
//! `repro_instrument_window_gaps.py`): the track's own volume, panning, pitch and pitch range, the
//! envelope / filter / LFO page, chord stacking and arpeggio, MIDI input, the tuning page and the
//! test keyboard. The fader and pan of the channel the track feeds are on its mixer strip.

use rune::{El, row};
use serde_json::{Value, json};

use crate::command::Command;
use crate::desk::{DeskCmd, DeskView};
use crate::desk_ui::{act, btn, chip, column, note, value};
use crate::model::TrackKind;
use crate::state::*;
use crate::theme::*;
use crate::ui::{label, section};

/// The selected instrument or sample track: (id, engine id, name, it is an instrument track).
pub fn track(s: &App) -> Option<(crate::model::TrackId, String, String, bool)> {
    let id = s.focus_track()?;
    let t = s.project.track(id)?;
    matches!(t.kind, TrackKind::Instrument | TrackKind::Audio).then(|| (id, crate::devices_w9::trk(id), t.name.clone(), t.kind == TrackKind::Instrument))
}

pub fn wants(s: &App) -> Vec<(String, Value)> {
    match track(s) {
        Some((_, tr, _, true)) => vec![("track.set_delay".to_string(), json!({"track": tr}))],
        _ => Vec::new(),
    }
}

const GAPS_INSTRUMENT: &str = "The engine has no command for this track's own volume, panning, pitch and pitch range, its envelopes, filter and LFOs, chord stacking and arpeggio, MIDI input or tuning: they are not shown. The channel's fader and pan are on the mixer strip.";
const GAPS_SAMPLE: &str = "The engine has no command for a sample track's own volume and panning: they are not shown. The channel's fader and pan are on the mixer strip.";

pub fn track_col(s: &App, t: &Theme, d: &DeskView) -> Option<El> {
    let (id, tr, name, inst) = track(s)?;
    let tk = s.project.track(id)?;
    let mut c = column(t, "trk-col", &format!("{} track: {name}", if inst { "Instrument" } else { "Sample" }), Some(290.0));
    c = c.child(row().gap(3.0).center_y().child(label("Name", T_SMALL, t.text_dim).w(50.0))
        .child(value(s, t, format!("trk-name:{tr}"), "Track name", name.clone(), name.clone(), 190.0)));
    c = c.child(row().gap(3.0).flex_wrap()
        .child(chip(t, "trk-mute".into(), "Mute", format!("Mute {name}"), tk.mute, Command::SetMute(id, !tk.mute)))
        .child(chip(t, "trk-solo".into(), "Solo", format!("Solo {name}"), tk.solo, Command::SetSolo(id, !tk.solo))));
    // The mixer channel it feeds.
    let mv = s.engine.mixer_view();
    let feeds = mv.and_then(|m| m.strip(id)).and_then(|i| i.feeds.as_ref()).map(|f| f.1.clone()).unwrap_or_else(|| "none".into());
    c = c.child(row().gap(3.0).center_y().role("group").label(format!("{name} feeds the mixer channel {feeds}"))
        .child(label(format!("Channel: {feeds}"), T_SMALL, t.text).grow(1.0).truncate())
        .child(btn(t, "trk-ch-prev".into(), "<", format!("Feed {name} into the previous mixer channel"), Command::RouteTrackStep(id, -1)))
        .child(btn(t, "trk-ch-next".into(), ">", format!("Feed {name} into the next mixer channel"), Command::RouteTrackStep(id, 1)))
        .child(btn(t, "trk-ch-own".into(), "Own", format!("Give {name} a mixer channel of its own"), Command::OwnChannel(id))));
    c = c.child(row().gap(3.0).flex_wrap()
        .child(btn(t, "trk-effects".into(), "Effects", format!("{name}'s effects as device cards (Chain view)"), Command::Desk(DeskCmd::View("chain")))));
    if inst {
        let delay = d.get("track.set_delay", &json!({"track": tr})).and_then(|v| v["delay_ms"].as_i64());
        c = c.child(row().gap(3.0).center_y().child(label("Note delay", T_SMALL, t.text_dim).w(70.0))
            .child(value(s, t, format!("trk-delay:{tr}"), "Start every note this many milliseconds later (0 to 500)", delay.map_or("...".into(), |v| format!("{v} ms")), delay.map_or(String::new(), |v| v.to_string()), 70.0))
            .child(btn(t, "trk-panel".into(), "Panel", format!("{name}'s instrument as knobs and switches (Synth view)"), Command::Desk(DeskCmd::View("synth")))));
        let f = crate::drum_ui::chosen(s);
        c = c.child(section(t, "File and preset")).child(crate::drum_ui::file_row(s, t, "trk"))
            .child(row().gap(3.0).flex_wrap()
                .child(btn(t, "trk-open-file".into(), "Open in instrument", format!("Open the chosen file in {name}'s instrument"), act("plugin.open_file", json!({"target": tr, "path": f}), "Open File in Instrument")))
                .child(btn(t, "trk-preset-save".into(), "Save preset", format!("Save {name}'s instrument, effects and settings to the chosen file"), act("track.preset_save", json!({"track": tr, "path": f}), "Save Track Preset")))
                .child(btn(t, "trk-preset-load".into(), "Load preset", format!("Put the chosen preset file on {name}"), act("track.preset_load", json!({"track": tr, "path": f}), "Load Track Preset"))));
    }
    Some(c.child(note(t, if inst { GAPS_INSTRUMENT } else { GAPS_SAMPLE })))
}
