//! W19: MIDI learn. While it is on ([`MODE`], a chip in every view that shows knobs) each knob, switch and
//! selector has a button of its own: Learn waits for the next controller moved on any MIDI input and maps it
//! (`midi.learn_start`; the engine makes the mapping, one undo step), a mapped one says its controller and has Unmap
//! (`controller.unmap`). Devices > Control lists every mapping of the song (`controller.surface_state`).
//!
//! - **How a parameter is named** ([`Place`]): by its owner's id and its own, never by a name another one may have. The
//!   song's tempo, pitch and volume have no owner: they are named, and no other parameter's full name is one word.
//! - **What a controller moves** the engine says itself (`parameter_moved`): the shown knobs are read again
//!   (`DeskLink::on_event`), a channel's fader takes the value (`store::events::moved`). The learn's state is asked for
//!   twice a second while the mode is on.

use rune::{El, row};
use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::desk_ui::{act, btn, chip, note};
use crate::knobs::Owner;
use crate::state::*;
use crate::theme::*;
use crate::ui::label;

pub const MODE: &str = "midi-learn";
const START: &str = "midi.learn_start";
const STATE: &str = "midi.learn_get_state";
const MAPS: &str = "controller.surface_state";

pub fn on(s: &App) -> bool {
    s.desk.choice(MODE) == Some("on")
}

/// The reads of the mode, wherever its knobs are shown.
pub fn wants(s: &App) -> Vec<(String, Value)> {
    if on(s) { [STATE, MAPS].iter().map(|c| (c.to_string(), json!({}))).collect() } else { Vec::new() }
}

/// The song's mappings, as the engine lists them.
pub fn mappings(d: &DeskView) -> &[Value] {
    d.get(MAPS, &json!({})).and_then(|v| v["controls"].as_array()).map_or(&[], |v| v)
}

fn state(d: &DeskView) -> &Value {
    d.get(STATE, &json!({})).unwrap_or(&Value::Null)
}

/// Where a parameter is, as the engine's MIDI commands take it and list it.
#[derive(Clone, Debug, PartialEq)]
pub enum Place {
    /// A track's or mixer channel's: `param` (its own knob) or `parameter` (a device's, `<device>/<index>`).
    Owned { owner: String, key: &'static str, id: String },
    /// A song controller's own knob, by the controller's place in the list.
    Controller(i64, String),
    /// The song's own, by its name.
    Song(&'static str),
}

/// The song's own parameters that take a controller: the key here, and the engine's name.
const SONG: [(&str, &str); 3] = [("tempo", "Tempo"), ("pitch", "Master pitch"), ("volume", "Master volume")];

impl Place {
    pub fn device(owner: &str, device: &str, index: &str) -> Place {
        Place::Owned { owner: owner.into(), key: "parameter", id: format!("{device}/{index}") }
    }

    /// A track's own knob, or a mixer channel's `volume` or `pan`.
    pub fn own(owner: &str, param: &str) -> Place {
        Place::Owned { owner: owner.into(), key: "param", id: param.into() }
    }

    /// Where the mapping `m` of the engine's list is. None for one the engine only names.
    fn of(m: &Value) -> Option<Place> {
        if let (Some(i), Some(param)) = (m["index"].as_i64(), m["param"].as_str()) {
            return Some(Place::Controller(i, param.into()));
        }
        let key = ["param", "parameter"].into_iter().find(|k| m[*k].is_string())?;
        Some(Place::Owned { owner: m["track"].as_str()?.into(), key, id: m[key].as_str()?.into() })
    }

    fn args(&self) -> Value {
        match self {
            Place::Owned { owner, key, id } => json!({"track": owner, *key: id}),
            Place::Controller(i, param) => json!({"index": i, "param": param}),
            Place::Song(name) => json!({"target": name}),
        }
    }

    fn mapping<'a>(&self, list: &'a [Value]) -> Option<&'a Value> {
        list.iter().find(|m| match (Place::of(m), self) {
            (None, Place::Song(name)) => m["control"] == *name,
            (at, _) => at.as_ref() == Some(self),
        })
    }
}

/// The place of the parameter `param` of an owner of knobs.
pub fn place_of(o: &Owner, param: &str) -> Place {
    match o {
        Owner::Controller(i, _) => Place::Controller(*i, param.into()),
        Owner::Device(t, id, _) => Place::device(t, id, param),
        Owner::Track(id, _) => Place::own(id, param),
    }
}

fn cc(m: &Value) -> String {
    let ch = m["channel"].as_i64().unwrap_or(1);
    format!("CC {}{}", m["controller"], if ch == 1 { String::new() } else { format!(" ch {ch}") })
}

/// The switch of the mode. Off, a learn under way is cancelled.
pub fn toggle(s: &App, t: &Theme, key: String) -> El {
    let on = on(s);
    let waits = on && s.engine.desk().is_some_and(|d| state(d)["learning"] == true);
    let b = crate::ui::toggle(t, on, t.accent).key(key).h(TARGET).label("MIDI learn").help("Give every knob shown a Learn button: press it, then move a control on the MIDI controller")
        .child(label("MIDI learn", T_SMALL, if on { t.on_accent } else { t.text }));
    crate::ui::on_do(b, move |s: &mut App| {
        s.desk.choose(MODE, if on { "" } else { "on" });
        s.status = if on { "MIDI learn off".into() } else { "MIDI learn: press Learn at a knob, then move a control on the MIDI controller".into() };
        if waits {
            s.run(act("midi.learn_cancel", json!({}), "Cancel MIDI Learn"));
        }
    })
}

/// What the learn is doing: what it waits for, or the last mapping made and why the last one failed.
pub fn bar(t: &Theme, d: &DeskView) -> El {
    let st = state(d);
    let c = row().w_full().gap(4.0).center_y().key("learn-bar").role("status");
    if !crate::knobs::has(d, START) && !d.commands.is_empty() {
        return c.child(note(t, "This engine has no MIDI learn for a client: map a parameter by its controller number in the Instrument view."));
    }
    if st["learning"] == true {
        let what = st["control"].as_str().unwrap_or("").to_string();
        return c.label(format!("Learning {what}: move a control on the MIDI controller")).child(label(format!("Learning {what}: move a control on the MIDI controller"), T_SMALL, t.accent).grow(1.0).wrap())
            .child(btn(t, "learn-cancel".into(), "Cancel", format!("Stop learning {what}"), act("midi.learn_cancel", json!({}), "Cancel MIDI Learn")));
    }
    let said = match (st["refusal"].as_str().filter(|x| !x.is_empty()), st["last"].as_object()) {
        (Some(why), _) => why.to_string(),
        (None, Some(_)) => format!("Last learned: {} is {}", cc(&st["last"]), st["last"]["control"].as_str().unwrap_or("")),
        _ => "Press Learn at a knob, then move a control on the MIDI controller.".into(),
    };
    c.label(said.clone()).child(label(said, T_SMALL, t.text_dim).grow(1.0).wrap())
}

/// What the mode shows at the mixer's strips, for their memo; empty while it is off.
pub fn version(s: &App) -> String {
    s.engine.desk().filter(|_| on(s)).map_or(String::new(), |d| format!("{:?}{:?}{}", mappings(d), s.desk.choice("learn-key"), state(d)["learning"]))
}

/// The mode's buttons of one parameter; `key` names it on screen, `who` for a reader.
pub fn buttons(s: &App, t: &Theme, key: &str, who: &str, place: &Place) -> Option<El> {
    let d = s.engine.desk().filter(|_| on(s))?;
    let m = place.mapping(mappings(d));
    let waits = state(d)["learning"] == true && s.desk.choice("learn-key") == Some(key);
    let text = if waits { "Move it...".to_string() } else { m.map_or("Learn".to_string(), cc) };
    let what = match m {
        Some(m) => format!("{who} is on {}: learn another controller", cc(m)),
        None => format!("Learn a MIDI controller for {who}"),
    };
    let go = if waits { act("midi.learn_cancel", json!({}), "Cancel MIDI Learn") } else { act(START, place.args(), "MIDI Learn") };
    let k = key.to_string();
    let b = crate::ui::toggle(t, waits, t.accent).key(format!("learn-{key}")).h(TARGET).label(what.clone()).help(what).child(label(text, T_SMALL, if waits { t.on_accent } else { t.text }));
    let mut c = row().gap(2.0).center_y().child(crate::ui::on_do(b, move |s: &mut App| {
        s.desk.choose("learn-key", &k);
        s.run(go.clone());
    }));
    if m.is_some() {
        c = c.child(btn(t, format!("unlearn-{key}"), "x", format!("Take {who} off its MIDI controller"), act("controller.unmap", place.args(), "Unmap Controller")));
    }
    Some(c)
}

/// The song's tempo, pitch and volume, each with its Learn button (Devices > Control, while the mode is on).
pub fn song(s: &App, t: &Theme) -> El {
    let mut c = row().w_full().gap(8.0).flex_wrap().key("learn-song").role("group").label("The song's own parameters");
    for (key, name) in SONG {
        let who = format!("the song's {}", name.to_lowercase());
        c = c.child(row().gap(3.0).center_y().child(label(name, T_SMALL, t.text)).children(buttons(s, t, &format!("song-{key}"), &who, &Place::Song(name))));
    }
    c
}

/// `Wobble>Oscillator speed`: a song controller's own knob by the controller's name. The engine's `control` has only the
/// kind (`LFO Controller>...`), the same for all of them.
fn controllers_own(d: &DeskView, m: &Value) -> Option<String> {
    let i = usize::try_from(m["index"].as_i64()?).ok()?;
    let c = d.get("songcontroller.list", &json!({}))?["controllers"].get(i)?["name"].as_str()?;
    Some(format!("{c}>{}", m["display_name"].as_str()?))
}

/// The song's mappings, each with its soft takeover, its LED feedback (W16) and Unmap.
pub fn list(t: &Theme, d: &DeskView) -> El {
    let all = mappings(d);
    let mut c = rune::col().w_full().gap(2.0).key("ctl-maps").role("list").label("MIDI mappings");
    for (i, m) in all.iter().enumerate() {
        let ctl = m["control"].as_str().unwrap_or("").to_string();
        let called = controllers_own(d, m).unwrap_or_else(|| if ctl.is_empty() { "unnamed control".into() } else { ctl.clone() });
        let what = format!("{called} ({})", format_args!("CC {} ch {}", m["controller"], m["channel"]));
        // One without a place (its device is gone from every chain) is still reached by name.
        let place = Place::of(m).map(|p| p.args());
        let flag = |on: bool| {
            let mut a = place.clone().unwrap_or_else(|| json!({"control": ctl}));
            a["enabled"] = json!(on);
            a
        };
        let (soft, led) = (m["soft_takeover"] == true, m["feedback"] == true);
        let r = row().gap(3.0).center_y().key(format!("ctl-{i}")).role("listitem").label(format!("Mapped: {what}")).child(label(what.clone(), T_SMALL, t.text).grow(1.0).truncate())
            .child(chip(t, format!("ctl-soft-{i}"), "Soft", format!("Soft takeover for {what}"), soft, act("controller.soft_takeover", flag(!soft), "Soft Takeover")))
            // W16: Qt's LED feedback toggle beside Soft takeover (`MidiControllerMenu.cpp:57`).
            .child(chip(t, format!("ctl-led-{i}"), "LED", format!("LED feedback for {what}: the controller's lights and motor faders follow the parameter"), led, act("controller.feedback", flag(!led), "LED Feedback")));
        let unmap = place.clone().unwrap_or_else(|| json!({"target": ctl}));
        c = c.child(r.child(btn(t, format!("ctl-unmap-{i}"), "Unmap", format!("Take {what} off its controller"), act("controller.unmap", unmap, "Unmap Controller"))));
    }
    if all.is_empty() {
        c = c.child(note(t, "No MIDI controller mappings in this project."));
    }
    c
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_mapping_is_found_by_its_place_never_by_a_name_another_one_shares() {
        let list = [json!({"control": "Keys>Volume", "track": "trk-1", "param": "vol", "controller": 7, "channel": 1}), json!({"control": "Keys>Volume", "track": "trk-2", "param": "vol", "controller": 8, "channel": 3}),
            json!({"control": "Amp>Volume", "track": "ch-2", "parameter": "fx-7/3", "controller": 9, "channel": 1}), json!({"control": "gone", "controller": 1})];
        let cc_of = |p: Place| p.mapping(&list).map(cc);
        assert_eq!(cc_of(Place::own("trk-2", "vol")), Some("CC 8 ch 3".into()));
        assert_eq!(cc_of(Place::own("trk-1", "env.vol.attack")), None);
        assert_eq!(cc_of(Place::device("ch-2", "fx-7", "3")), Some("CC 9".into()));
        assert_eq!(cc_of(Place::device("ch-1", "fx-7", "3")), None);
        assert_eq!(Place::own("ch-2", "volume").args(), json!({"track": "ch-2", "param": "volume"}));
        assert_eq!(Place::of(&list[3]), None);
        // Two LFOs of one name, and the tempo, which the engine only names.
        let list = [json!({"control": "LFO>Oscillator speed", "index": 0, "param": "speed", "controller": 1}), json!({"control": "LFO>Oscillator speed", "index": 1, "param": "speed", "controller": 2}), json!({"control": "Tempo", "controller": 3})];
        let cc_of = |p: Place| p.mapping(&list).map(|m| m["controller"].clone());
        assert_eq!(cc_of(Place::Controller(1, "speed".into())), Some(json!(2)));
        assert_eq!(cc_of(Place::Controller(1, "base".into())), None);
        assert_eq!((cc_of(Place::Song("Tempo")), cc_of(Place::Song("Master pitch"))), (Some(json!(3)), None));
        assert_eq!((Place::Controller(1, "speed".into()).args(), Place::Song("Tempo").args()), (json!({"index": 1, "param": "speed"}), json!({"target": "Tempo"})));
    }
}
