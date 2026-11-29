//! The Tools panel's loudness, mastering, masking and hardware actions (wave 3, W11): each checked
//! here, then one engine command (`pt_send`). Typed values are checked against the engine's own
//! ranges before sending; a value outside is refused with the rule, never clamped.

use serde_json::{Value, json};

use crate::ptools::*;
use crate::state::*;
use crate::surface::RunState;

/// A typed number inside `[lo, hi]`, or why not.
pub fn number(name: &str, text: &str, lo: f64, hi: f64) -> Result<f64, String> {
    let v: f64 = text.trim().parse().map_err(|_| format!("{name}: \"{}\" is not a number ({lo} to {hi})", text.trim()))?;
    if !(lo..=hi).contains(&v) {
        return Err(format!("{name}: {v} is outside {lo} to {hi} (the engine's range); nothing was sent"));
    }
    Ok(v)
}

impl App {
    pub fn run_ptools2(&mut self, c: PtCmd) {
        match c {
            PtCmd::Arm(on) => self.pt_send("meter.arm".into(), json!({"enabled": on}), (if on { "Loudness meter: armed (a new measurement)" } else { "Loudness meter: disarmed" }).into(), false),
            PtCmd::Reference => match number("Reference level (dBFS)", &field_text(self, "pt.reference"), -30.0, 0.0) {
                Ok(v) => self.pt_send("meter.set_reference".into(), json!({"dbfs": v}), format!("Reference level {v} dBFS"), false),
                Err(e) => self.status = e,
            },
            PtCmd::Measure(path) => {
                let p = path.unwrap_or_else(|| field_text(self, "pt.measure"));
                if !p.starts_with('/') && !std::path::Path::new(&p).is_absolute() {
                    return self.status = "Measure a file: type its full path (or Browse)".into();
                }
                self.pt_send("meter.measure_file".into(), json!({"path": p}), "Measure File".into(), true);
            }
            PtCmd::Genre(g) => self.ptools.genre = Some(g).filter(|g| !g.is_empty()),
            PtCmd::Target(t) => self.ptools.target = Some(t).filter(|t| !t.is_empty()),
            PtCmd::Master => self.master(),
            c => self.run_ptools3(c),
        }
    }

    fn master(&mut self) {
        let dir = field_text(self, "pt.master_dir");
        if !std::path::Path::new(&dir).is_absolute() {
            return self.status = "Auto-Master: type the folder for the candidates (a full path), or Browse".into();
        }
        let mut a = json!({"out_dir": dir});
        if let Some(g) = &self.ptools.genre {
            a["genre"] = json!(g);
        }
        if let Some(t) = &self.ptools.target {
            a["delivery_target"] = json!(t);
        }
        self.pt_send("mastering.run".into(), a, "Auto-Master".into(), false);
    }

    fn run_ptools3(&mut self, c: PtCmd) {
        match c {
            PtCmd::Tick(ch) => {
                if let Some(i) = self.ptools.ticked.iter().position(|x| *x == ch) {
                    self.ptools.ticked.remove(i);
                } else {
                    self.ptools.ticked.push(ch);
                }
                self.masking_stale();
            }
            PtCmd::Priority(ch, p) => {
                self.ptools.priority.retain(|x| x.0 != ch);
                self.ptools.priority.push((ch, p));
                self.masking_stale();
            }
            PtCmd::Report => self.masking_report(),
            PtCmd::Clash(i) => self.ptools.clash = Some(i),
            PtCmd::Apply => self.masking_apply(),
            c => self.run_ptools4(c),
        }
    }

    /// A tick or a priority changed after a report: its rows may be stale, so they go until Report runs again.
    fn masking_stale(&mut self) {
        if self.ptools.report.take().is_some() {
            self.ptools.clash = None;
            self.status = "Channel selection or priorities changed: press Report again".into();
        }
    }

    fn masking_report(&mut self) {
        let ids = self.ptools.ticked.clone();
        if ids.len() < 2 {
            return self.status = "Masking Report: tick two or more channels first".into();
        }
        let pr: serde_json::Map<String, Value> = ids.iter().map(|c| (c.clone(), json!(self.ptools.priority_of(c)))).collect();
        let mut a = json!({"channels": ids, "priorities": pr});
        let th = field_text(self, "pt.threshold");
        if !th.is_empty() {
            match number("Threshold (dB)", &th, 3.0, 40.0) {
                Ok(v) => a["threshold_db"] = json!(v),
                Err(e) => return self.status = e,
            }
        }
        self.ptools.clash = None;
        self.pt_send("mixer.masking_report".into(), a, "Masking Report".into(), false);
        self.ptools.report = self.ptools.runs.last().filter(|r| r.1 == "Masking Report").map(|r| r.0);
    }

    /// The last report's clashes, as the engine answered (`None` until it has).
    pub fn clashes(&self) -> Option<Vec<Value>> {
        let seq = self.ptools.report?;
        match &self.engine.surface()?.run(seq)?.state {
            RunState::Done(v) => Some(v["clashes"].as_array().cloned().unwrap_or_default()),
            _ => None,
        }
    }

    fn masking_apply(&mut self) {
        let Some(c) = self.ptools.clash.and_then(|i| self.clashes().and_then(|v| v.get(i).cloned())) else {
            return self.status = "Masking Report: pick a clash first".into();
        };
        let label = format!("Apply masking cut {} dB on {}", c["cut_db"], c["target"].as_str().unwrap_or(""));
        self.pt_send("mixer.apply_masking_proposal".into(), json!({"strip_eq": c["strip_eq"]}), label, false);
        // As the Qt dialog: the report runs again after an apply.
        self.masking_report();
    }

    fn run_ptools4(&mut self, c: PtCmd) {
        let ch = self.ptools.channel.clone();
        let need = |s: &mut App| -> Option<String> {
            if ch.is_none() {
                s.status = "Pick a mixer channel first".into();
            }
            ch.clone()
        };
        match c {
            PtCmd::Channel(c) => {
                self.ptools.channel = Some(c);
                self.ptools.pad = None;
            }
            PtCmd::Output(o) => {
                if let Some(c) = need(self) {
                    self.pt_send("mixer.hardware_output".into(), json!({"channel": c, "output": o}), format!("Hardware output {o}"), false);
                }
            }
            PtCmd::Insert(on) => {
                if let Some(c) = need(self) {
                    self.insert(c, on);
                }
            }
            PtCmd::Ping => {
                if let Some(c) = need(self) {
                    self.pt_send("mixer.hardware_insert_ping".into(), json!({"channel": c}), "Measure Insert Latency".into(), false);
                }
            }
            PtCmd::Format(f) => {
                if let Some(c) = need(self) {
                    self.pt_send("mixer.channel_format".into(), json!({"channel": c, "format": f}), format!("Speaker format {f}"), false);
                }
            }
            PtCmd::Pan(x, y) => {
                if let Some(c) = need(self) {
                    self.pan(c, x, y);
                }
            }
            PtCmd::PanOff => {
                if let Some(c) = need(self) {
                    self.pt_send("mixer.surround_pan".into(), json!({"channel": c, "enabled": false}), "Surround panner off".into(), false);
                }
            }
            PtCmd::Downmix(reset) => self.downmix(reset),
            _ => {}
        }
    }

    fn insert(&mut self, c: String, on: Option<bool>) {
        let mut a = json!({"channel": c});
        if let Some(on) = on {
            a["enabled"] = json!(on);
        }
        for (k, key) in [("send", "pt.send"), ("return", "pt.return")] {
            let t = field_text(self, key);
            if !t.is_empty() {
                a[k] = json!(t);
            }
        }
        let mix = field_text(self, "pt.mix");
        if !mix.is_empty() {
            match number("Mix (0 dry .. 1 wet)", &mix, 0.0, 1.0) {
                Ok(v) => a["mix"] = json!(v),
                Err(e) => return self.status = e,
            }
        }
        let lat = field_text(self, "pt.latency");
        if !lat.is_empty() {
            match lat.parse::<i64>() {
                Ok(v) => a["latency_frames"] = json!(v),
                Err(_) => return self.status = format!("Latency: \"{lat}\" is not a whole number of frames"),
            }
        }
        self.pt_send("mixer.hardware_insert".into(), a, "Hardware Insert".into(), false);
    }

    fn pan(&mut self, c: String, x: f64, y: f64) {
        self.ptools.pad = None;
        if !(-1.0..=1.0).contains(&x) || !(-1.0..=1.0).contains(&y) {
            return self.status = format!("Surround position ({x:.2}, {y:.2}) is outside -1..1; nothing was sent");
        }
        let mut a = json!({"channel": c, "x": (x * 100.0).round() / 100.0, "y": (y * 100.0).round() / 100.0});
        for (k, key) in [("lfe", "pt.lfe"), ("spread", "pt.spread")] {
            let t = field_text(self, key);
            if !t.is_empty() {
                match number(k, &t, 0.0, 1.0) {
                    Ok(v) => a[k] = json!(v),
                    Err(e) => return self.status = e,
                }
            }
        }
        self.pt_send("mixer.surround_pan".into(), a, format!("Surround position {x:.2}, {y:.2}"), false);
    }

    fn downmix(&mut self, reset: bool) {
        if reset {
            return self.pt_send("mixer.downmix_options".into(), json!({"reset": true}), "Downmix defaults".into(), false);
        }
        let mut a = json!({});
        for (k, key, lo, hi) in [("center_db", "pt.center", -60.0, 6.0), ("surround_db", "pt.surround", -60.0, 6.0), ("lfe_db", "pt.lfe_db", -60.0, 12.0)] {
            let t = field_text(self, key);
            if !t.is_empty() {
                match number(k, &t, lo, hi) {
                    Ok(v) => a[k] = json!(v),
                    Err(e) => return self.status = e,
                }
            }
        }
        let lfe = field_text(self, "pt.keep_lfe");
        if !lfe.is_empty() {
            a["lfe"] = json!(matches!(lfe.as_str(), "on" | "yes" | "true" | "1"));
        }
        if a.as_object().is_some_and(|o| o.is_empty()) {
            return self.status = "Downmix: type a centre, surround or LFE level first".into();
        }
        self.pt_send("mixer.downmix_options".into(), a, "Downmix Options".into(), false);
    }
}
