//! W15: the mixer's view options (Qt `MixerViewOptions.cpp`, the Mixer View menu of
//! `shell/ShellCommandMenus.cpp:384`), as the engine holds them (`window.mixer_view`, interface
//! state: no undo step, measured). Rune's strips are drawn with them: the strip width (the Qt
//! widths 40 / 56 / 88 scaled to Rune's strip), which sections a strip shows (pan, channel number,
//! meter line, inserts, sends; the Qt rule: the routing view and the compact density hide the
//! inserts, compact hides the sends too), which channels are shown (the engine's own
//! `visible_channels` for the chosen filter), and the meters: what they show (RMS or the held
//! pre-fader peak), their scale (-42, -60 or -24 dB floor, or linear), how fast they fall (the Qt
//! per-tick factors: about 116, 26 and 12 dB a second) and how long the peak line is held.
//!
//! Follow Arranger Selection (Qt `MixerViewOptions.cpp` `shows`: "following shows the focused
//! arranger track's channel; the manual set is kept as it was"): the engine follows the Qt shell's
//! focused track, which a serve-mode engine has none of (it answers the master alone), so with the
//! "selected" filter and following on Rune shows the master and its own selected track's channel,
//! by the same rule, and leaves the engine's manual set untouched. With following off the
//! engine's `selected_channels` decide; the Console view adds and removes the selected channel.
//!
//! Not drawable from the engine's reads: the Qt default meter mode `peak` shows the channel's
//! post-fader peak, which `mixer.meters` does not report (it has the RMS and the held pre-fader
//! peak); in that mode the bar is the RMS raised by 3 dB (exact for a sine only), as before.

use serde_json::{Value, json};

use crate::desk::DeskView;
use crate::model::TrackId;
use crate::state::App;

/// What a meter bar shows.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Mode {
    /// The post-fader peak, estimated from the RMS (no engine read reports it).
    Peak,
    Rms,
    /// The held pre-fader peak.
    PreFader,
}

/// The floor of the meter's scale in dB (`None`: linear amplitude).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Scale(pub Option<f32>);

/// The meter options (what `zene.rs` needs each frame).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct MeterOpts {
    pub mode: Mode,
    pub scale: Scale,
    /// The factor a falling bar is divided by per 60 Hz tick (Qt `meterFallOff`).
    pub fall: f32,
    /// Seconds the peak line stays (`None`: no peak line).
    pub hold: Option<f32>,
    /// False until the engine's options are read: the look from before them is kept.
    pub known: bool,
}

impl Default for MeterOpts {
    fn default() -> Self {
        MeterOpts { mode: Mode::Peak, scale: Scale(Some(-42.0)), fall: 1.25, hold: Some(1.5), known: false }
    }
}

/// The view options a strip is drawn with.
#[derive(Clone, Debug, PartialEq)]
pub struct MixerOpts {
    pub width: f32,
    pub compact: bool,
    pub routing: bool,
    pub pan: bool,
    pub number: bool,
    pub meter_info: bool,
    pub inserts: bool,
    pub sends: bool,
    /// The channels the engine's filter shows (`None`: not read, every strip).
    pub visible: Option<Vec<String>>,
    pub follow: bool,
    pub selected: Vec<String>,
    pub meter: MeterOpts,
}

impl Default for MixerOpts {
    fn default() -> Self {
        MixerOpts { width: crate::mixer::STRIP_W, compact: false, routing: false, pan: true, number: false, meter_info: false, inserts: true, sends: false, visible: None, follow: false, selected: Vec::new(), meter: MeterOpts::default() }
    }
}

pub fn meter_of(v: &Value) -> MeterOpts {
    MeterOpts {
        mode: match v["meter_mode"].as_str() { Some("rms") => Mode::Rms, Some("pre_fader") => Mode::PreFader, _ => Mode::Peak },
        scale: Scale(match v["meter_scale"].as_str() { Some("db60") => Some(-60.0), Some("db24") => Some(-24.0), Some("linear") => None, _ => Some(-42.0) }),
        fall: match v["meter_falloff"].as_str() { Some("slow") => 1.0233, Some("medium") => 1.0512, _ => 1.25 },
        hold: match v["peak_hold"].as_str() { Some("off") => None, Some("3s") => Some(3.0), Some("6s") => Some(6.0), _ => Some(1.5) },
        known: true,
    }
}

/// The options of an engine answer (`window.mixer_view`).
pub fn from(v: &Value) -> MixerOpts {
    let routing = v["view"] == "routing";
    let compact = v["density"] == "compact";
    let list = |k: &str| v[k].as_array().map(|a| a.iter().filter_map(|x| x.as_str().map(String::from)).collect::<Vec<_>>());
    MixerOpts {
        // The Qt widths (40 / 56 / 88) in proportion to Rune's normal strip; narrow no less than the pan control needs.
        width: match v["strip_width"].as_str() { Some("narrow") => NARROW, Some("wide") => crate::mixer::STRIP_W * 88.0 / 56.0, _ => crate::mixer::STRIP_W },
        compact,
        routing,
        pan: v["show_pan"] != false,
        number: v["show_number"] == true,
        meter_info: v["show_meter_info"] == true,
        inserts: v["show_inserts"] != false && !routing && !compact,
        sends: v["show_sends"] == true && (routing || !compact),
        visible: list("visible_channels"),
        follow: v["follow_selection"] == true,
        selected: list("selected_channels").unwrap_or_default(),
        meter: meter_of(v),
    }
}

fn read(d: Option<&DeskView>) -> Option<&Value> {
    d?.get("window.mixer_view", &json!({}))
}

/// The options the mixer is drawn with now (the defaults until the engine's are read).
pub fn of(s: &App) -> MixerOpts {
    let Some(v) = read(s.engine.desk()) else { return MixerOpts::default() };
    let mut o = from(v);
    if o.follow && v["filter"] == "selected" {
        // Following: the master (the first channel) and the selected track's channel.
        let master = s.engine.mixer_view().and_then(|m| m.channels.first().map(|c| c.0.clone()));
        o.visible = Some(master.into_iter().chain(crate::desk_ui::selected_channel(s).map(|c| c.1)).collect());
    }
    o
}

/// The engine's manual "selected" set with `ch` added, or removed if it is there (the Qt strip's toggle).
pub fn toggled(v: &Value, ch: &str) -> Vec<String> {
    let mut ids: Vec<String> = v["selected_channels"].as_array().into_iter().flatten().filter_map(|x| x.as_str().map(String::from)).collect();
    match ids.iter().position(|x| x == ch) {
        Some(i) => { ids.remove(i); }
        None => ids.push(ch.to_string()),
    }
    ids
}

pub fn meter_opts(d: Option<&DeskView>) -> MeterOpts {
    read(d).map(meter_of).unwrap_or_default()
}

impl MixerOpts {
    /// Whether a strip on engine channel `ch` is shown (a strip with no channel of its own always is).
    pub fn shows(&self, ch: Option<&str>) -> bool {
        match (&self.visible, ch) {
            (Some(v), Some(c)) => v.iter().any(|x| x == c),
            _ => true,
        }
    }
}

impl Scale {
    /// A linear amplitude as the bar's height, 0..1 (the top is +6 dB, or amplitude 2).
    pub fn height(self, amp: f32) -> f32 {
        if amp <= 0.0 {
            return 0.0;
        }
        match self.0 {
            None => (amp / 2.0).clamp(0.0, 1.0),
            Some(floor) => ((20.0 * amp.log10() - floor) / (6.0 - floor)).clamp(0.0, 1.0),
        }
    }
}

/// One strip's meter between frames: the falling bar and the held peak line, as amplitudes.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Bar {
    pub amp: f32,
    pub held: f32,
    /// Seconds since the held peak was set.
    pub age: f32,
}

#[derive(Default)]
pub struct MeterState(pub Vec<(TrackId, Bar)>);

impl MeterOpts {
    /// The amplitude a bar shows for a channel's RMS and held pre-fader peak.
    pub fn source(&self, rms: f32, pre_peak: f32) -> f32 {
        match self.mode {
            Mode::Peak => rms * 1.41,
            Mode::Rms => rms,
            Mode::PreFader => pre_peak,
        }
    }
    /// A bar `dt` seconds later with `target` read now: it rises at once, falls by the Qt factor per
    /// 60 Hz tick, and its peak line stays for the hold time, then falls to the bar.
    pub fn step(&self, b: Bar, target: f32, dt: f32) -> Bar {
        let amp = target.max(b.amp / self.fall.powf(dt * 60.0));
        let amp = if amp < 1e-5 { 0.0 } else { amp };
        let Some(hold) = self.hold else { return Bar { amp, held: 0.0, age: 0.0 } };
        if amp >= b.held {
            Bar { amp, held: amp, age: 0.0 }
        } else if b.age + dt >= hold {
            Bar { amp, held: amp, age: 0.0 }
        } else {
            Bar { amp, held: b.held, age: b.age + dt }
        }
    }
}

impl MeterState {
    /// Advance track `id`'s bar and answer (bar height, peak line height), each 0..1.
    pub fn advance(&mut self, o: &MeterOpts, id: TrackId, target: f32, dt: f32) -> (f32, f32) {
        let i = match self.0.iter().position(|x| x.0 == id) {
            Some(i) => i,
            None => {
                self.0.push((id, Bar::default()));
                self.0.len() - 1
            }
        };
        let b = o.step(self.0[i].1, target, dt);
        self.0[i].1 = b;
        (o.scale.height(b.amp), o.scale.height(b.held))
    }
}

/// A narrow strip: the pan control (56) and its margin.
pub const NARROW: f32 = 60.0;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn meters_scale_fall_and_hold_as_the_view_options_say() {
        let o = from(&json!({"strip_width": "wide", "density": "compact", "view": "mix", "show_sends": true, "show_inserts": true, "show_pan": false, "show_number": true,
            "meter_mode": "rms", "meter_scale": "db60", "meter_falloff": "slow", "peak_hold": "3s", "visible_channels": ["ch-1"], "follow_selection": true, "selected_channels": []}));
        assert!((o.width - crate::mixer::STRIP_W * 88.0 / 56.0).abs() < 0.01);
        assert!(!o.inserts && !o.sends && !o.pan && o.number, "compact hides inserts and sends");
        assert!(o.shows(Some("ch-1")) && !o.shows(Some("ch-2")) && o.shows(None));
        assert!(from(&json!({"view": "routing", "show_sends": true, "show_inserts": true})).sends, "the routing view keeps the sends");
        assert!(!from(&json!({"view": "routing", "show_sends": true, "show_inserts": true})).inserts);
        let m = o.meter;
        assert_eq!((m.mode, m.scale, m.hold), (Mode::Rms, Scale(Some(-60.0)), Some(3.0)));
        assert_eq!(m.source(0.5, 0.9), 0.5);
        assert_eq!(MeterOpts { mode: Mode::PreFader, ..m }.source(0.5, 0.9), 0.9);
        // Scales: 0 dB on the -60 dB scale is 60/66 of the way up; -30 dB is below the -24 dB floor.
        assert!((Scale(Some(-60.0)).height(1.0) - 60.0 / 66.0).abs() < 1e-4);
        assert_eq!(Scale(Some(-24.0)).height(0.0316), 0.0);
        assert_eq!(Scale(None).height(1.0), 0.5);
        // Fall: slow is 1.0233 a tick, so one second (60 ticks) is about 12 dB; fast about 116 dB.
        let one = Bar { amp: 1.0, held: 1.0, age: 0.0 };
        let slow = m.step(one, 0.0, 1.0);
        assert!((20.0 * slow.amp.log10() + 12.0).abs() < 0.2, "{}", 20.0 * slow.amp.log10());
        assert_eq!(slow.held, 1.0, "the peak line is held");
        assert_eq!(m.step(Bar { age: 2.5, ..slow }, 0.0, 1.0).held, m.step(Bar { age: 2.5, ..slow }, 0.0, 1.0).amp, "and let go after three seconds");
        let fast = MeterOpts { fall: 1.25, ..m }.step(one, 0.0, 0.5);
        assert!(20.0 * fast.amp.max(1e-9).log10() < -50.0);
        assert_eq!(MeterOpts { hold: None, ..m }.step(one, 0.5, 0.1).held, 0.0, "peak hold off: no line");
        assert_eq!(m.step(one, 1.5, 0.1).amp, 1.5, "a rise is shown at once");
    }
}
