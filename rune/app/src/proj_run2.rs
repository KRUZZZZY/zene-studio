//! The Project panel's render, stem and script actions (wave 2, W5), split from `proj_run.rs`:
//! each reads its fields, checks them against the engine's schema ranges (refused, never clamped)
//! and becomes one engine command.

use serde_json::{Value, json};

use crate::proj::*;
use crate::proj_run::{Plan, int_in, need, path_of};
use crate::state::*;

/// W19: `a` with the chosen encoder settings ("as set" and nothing chosen: without).
fn with_encoder(mut a: Value, bit_rate: Option<&str>, level: Option<&str>) -> Value {
    for (k, v) in [("bit_rate", bit_rate), ("compression_level", level)] {
        if let Some(n) = v.and_then(|v| v.parse::<i64>().ok()) {
            a[k] = json!(n);
        }
    }
    a
}

impl App {
    /// The chosen encoder setting of `fmt`, beside a format that has it.
    fn encoded(&self, a: Value, fmt: &str) -> Value {
        with_encoder(a, self.proj.choice("re.bit_rate").filter(|_| crate::export_more::has_bit_rate(fmt)), self.proj.choice("re.level").filter(|_| fmt == "flac"))
    }

    pub(crate) fn proj_plan_render(&mut self, act: &str, arg: &str) -> Result<Plan, String> {
        let t = |k: &str| self.proj.text(k).to_string();
        let cat = self.engine.surface().and_then(|v| v.catalog());
        let fmt = self.proj.choice("re.format").unwrap_or("wav").to_string();
        Ok(match act {
            "rp.add" => {
                let (lo, hi) = range(cat, "export.preset_add", "sample_rate");
                let rate = int_in(&t("rp.rate"), "the sample rate", lo.or(Some(44100.0)), hi.or(Some(192000.0)))?;
                let pick = |slot: &str| self.proj.choice(slot).map(String::from).ok_or(format!("Choose the {} first", slot.trim_start_matches("rp.")));
                Plan::Run("export.preset_add", with_encoder(json!({"name": need(&t("rp.name"), "a name for the preset")?, "sample_rate": rate, "bit_depth": pick("rp.bit_depth")?, "stereo_mode": pick("rp.stereo_mode")?}), self.proj.choice("rp.bit_rate"), self.proj.choice("rp.level")), "Add Render Preset".into())
            }
            "rp.remove" => {
                Plan::Run("export.preset_remove", json!({"name": arg}), "Remove Render Preset".into())
            }
            "re.dither" => {
                Plan::Run("export.set_dither", json!({"mode": arg}), "Export Dither".into())
            }
            "re.src" => {
                Plan::Run("export.set_src_quality", json!({"src_quality": arg}), "Resampling Quality".into())
            }
            "re.loudness" => {
                Plan::Run("export.set_loudness_report", json!({"enabled": arg == "on"}), "Loudness Report".into())
            }
            "re.format" => {
                self.proj.choose("re.format", arg);
                Plan::Nothing
            }
            // W19: the encoder of the next stems and queued files; the settings' own is no choice.
            "re.bit_rate" | "re.level" => {
                self.proj.choose(act, arg);
                Plan::Nothing
            }
            "re.stems" => {
                let mut a = json!({"out": path_of(&t("re.stems_dir"), "the folder for the stems")?, "format": fmt});
                if !t("re.tail").trim().is_empty() {
                    let (lo, hi) = range(cat, "render.stems", "tail_bars");
                    a["tail_bars"] = json!(int_in(&t("re.tail"), "the tail in bars", lo.or(Some(0.0)), hi)?);
                }
                Plan::Run("render.stems", self.encoded(a, &fmt), "Export Stems".into())
            }
            "re.sections" => {
                Plan::Run("render.sections", json!({"out": path_of(&t("re.sections_dir"), "the folder for the sections")?, "format": fmt}), "Export Sections".into())
            }
            "re.queue" => {
                let p = path_of(&t("re.queue_out"), "the file to render to")?;
                if let Some(q) = self.fresh_or_ask(&p) {
                    return Ok(Plan::Ask(q));
                }
                Plan::Run("render.queue_add", self.encoded(json!({"out": p, "format": fmt}), &fmt), "Queue Render".into())
            }
            "re.queue_cancel" => {
                Plan::Run("render.queue_cancel", json!({"job": arg.parse::<i64>().map_err(|_| "no such job")?}), "Cancel Queued Render".into())
            }
            "re.queue_clear" => {
                Plan::Run("render.queue_clear", json!({}), "Clear Finished Renders".into())
            }
            "sc.run_file" => {
                Plan::Run("script.run", self.script_args(json!({"path": path_of(&t("sc.path"), "the Lua script")?}))?, "Run Script".into())
            }
            "sc.run_named" => {
                Plan::Run("script.run", self.script_args(json!({"name": arg}))?, "Run Script".into())
            }
            "sc.run_source" => {
                Plan::Run("script.run", self.script_args(json!({"source": need(&t("sc.source"), "a line of Lua")?}))?, "Run Script".into())
            }
            "sc.memory" => {
                let (lo, hi) = range(cat, "script.set_memory_budget", "bytes");
                Plan::Run("script.set_memory_budget", json!({"bytes": int_in(&t("sc.memory"), "the script memory budget", lo, hi)?}), "Script Memory Budget".into())
            }
            a => return Err(format!("no Project action {a}")),
        })
    }

    fn script_args(&self, mut a: Value) -> Result<Value, String> {
        let b = self.proj.text("sc.budget");
        if !b.trim().is_empty() {
            let (lo, hi) = range(self.engine.surface().and_then(|v| v.catalog()), "script.run", "budget");
            a["budget"] = json!(int_in(b, "the instruction budget", lo.or(Some(1.0)), hi)?);
        }
        Ok(a)
    }
}
