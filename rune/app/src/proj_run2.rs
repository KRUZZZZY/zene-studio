//! The Project panel's render, stem and script actions (wave 2, W5), split from `proj_run.rs`:
//! each reads its fields, checks them against the engine's schema ranges (refused, never clamped)
//! and becomes one engine command.

use serde_json::{Value, json};

use crate::proj::*;
use crate::proj_run::{Plan, int_in, job, need, path_of};
use crate::project_file::typed_path;
use crate::state::*;

impl App {
    pub(crate) fn proj_plan_render(&mut self, act: &str, arg: &str) -> Result<Plan, String> {
        let t = |k: &str| self.proj.text(k).to_string();
        let cat = self.engine.surface().and_then(|v| v.catalog());
        let fmt = self.proj.choice("re.format").unwrap_or("wav").to_string();
        Ok(match act {
            "rp.add" => {
                let (lo, hi) = range(cat, "export.preset_add", "sample_rate");
                let rate = int_in(&t("rp.rate"), "the sample rate", lo.or(Some(44100.0)), hi.or(Some(192000.0)))?;
                let pick = |slot: &str| self.proj.choice(slot).map(String::from).ok_or(format!("Choose the {} first", slot.trim_start_matches("rp.")));
                Plan::Run("export.preset_add", json!({"name": need(&t("rp.name"), "a name for the preset")?, "sample_rate": rate, "bit_depth": pick("rp.bit_depth")?, "stereo_mode": pick("rp.stereo_mode")?}), "Add Render Preset".into())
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
            "re.stems" => {
                let mut a = json!({"out": path_of(&t("re.stems_dir"), "the folder for the stems")?, "format": fmt});
                if !t("re.tail").trim().is_empty() {
                    let (lo, hi) = range(cat, "render.stems", "tail_bars");
                    a["tail_bars"] = json!(int_in(&t("re.tail"), "the tail in bars", lo.or(Some(0.0)), hi)?);
                }
                Plan::Run("render.stems", a, "Export Stems".into())
            }
            "re.sections" => {
                Plan::Run("render.sections", json!({"out": path_of(&t("re.sections_dir"), "the folder for the sections")?, "format": fmt}), "Export Sections".into())
            }
            "re.queue" => {
                let p = path_of(&t("re.queue_out"), "the file to render to")?;
                if let Some(q) = self.fresh_or_ask(&p) {
                    return Ok(Plan::Ask(q));
                }
                Plan::Run("render.queue_add", json!({"out": p, "format": fmt}), "Queue Render".into())
            }
            "re.queue_cancel" => {
                Plan::Run("render.queue_cancel", json!({"job": arg.parse::<i64>().map_err(|_| "no such job")?}), "Cancel Queued Render".into())
            }
            "re.queue_clear" => {
                Plan::Run("render.queue_clear", json!({}), "Clear Finished Renders".into())
            }
            "re.bounce" => {
                let mut a = json!({"mute_sources": self.proj.choice("re.mute") != Some("no")});
                if !t("re.bounce_out").trim().is_empty() {
                    a["out"] = json!(typed_path(&t("re.bounce_out"))?);
                }
                Plan::Run("range.bounce", a, "Bounce Range".into())
            }
            "st.start" => {
                let src = path_of(&t("st.source"), "the audio file to separate")?;
                let mut a = json!({"source": src});
                if let Some(q) = self.proj.choice("st.quality") {
                    a["quality"] = json!(q);
                }
                Plan::Run("stem.job_start", a, "Start Stem Separation".into())
            }
            "st.cancel" => {
                Plan::Run("stem.job_cancel", json!({"job_id": job(arg)?}), "Cancel Stem Separation".into())
            }
            "st.result" => {
                Plan::Run("stem.job_result", json!({"job_id": job(arg)?, "out": path_of(&t("st.out"), "the folder for the four stems")?}), "Write Stems".into())
            }
            "st.tracks" => {
                Plan::Run("stem.tracks_create", json!({"job_id": job(arg)?}), "Stems to Tracks".into())
            }
            "st.download" => {
                Plan::Run("stem.model_download", json!({}), "Download Stem Model".into())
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
