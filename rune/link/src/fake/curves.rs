//! The fake engine's W8 note curves and step input: a note's own pitch curve
//! (`note.pitch_curve_get`/`_set`), its time-varying MPE stream (`note.expression_stream_get`/`_set`)
//! and `note.step_input`, in the shapes the real engine answered (probed 2026-11-29 on
//! `0.4.0-alpha.8823`, `~/.cache/zene-tmp/rune-w8/p5.py`). A fixture for the deterministic tests;
//! the real-engine tests are the evidence.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn note_ok(p: &FProject, a: &Value) -> Result<(String, String), (&'static str, String)> {
    let (c, n) = (a["clip"].as_str().unwrap_or("").to_string(), a["note"].as_str().unwrap_or("").to_string());
    if !p.notes.iter().any(|x| x.id == n && x.clip == c) {
        return Err(("not_found", format!("no note '{n}' in clip '{c}'")));
    }
    Ok((c, n))
}

fn stream(p: &FProject, n: &str) -> Value {
    p.tools.streams.get(n).cloned().unwrap_or_else(|| json!({"pitch": [], "pressure": [], "timbre": []}))
}

pub fn read(p: &FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.pitch_curve_get" => note_ok(p, a).map(|(c, n)| json!({"clip": c, "note": n, "points": p.tools.pitch_curves.get(&n).cloned().unwrap_or_default()})),
        "note.expression_stream_get" => note_ok(p, a).map(|(c, n)| {
            let mut v = stream(p, &n);
            let has = ["pitch", "pressure", "timbre"].iter().any(|k| v[*k].as_array().is_some_and(|x| !x.is_empty()));
            v["clip"] = json!(c);
            v["note"] = json!(n);
            v["has_stream"] = json!(has);
            v["max_pitch_cents"] = json!(4800);
            v
        }),
        _ => return None,
    })
}

fn sorted(v: &Value, val: &str, lo: f64, hi: f64) -> Result<Vec<Value>, (&'static str, String)> {
    let mut out: Vec<Value> = v.as_array().cloned().unwrap_or_default();
    for x in &out {
        let (t, y) = (x["tick"].as_i64().unwrap_or(-1), x[val].as_f64().unwrap_or(f64::NAN));
        if t < 0 || !(lo..=hi).contains(&y) {
            return Err(bad(format!("a point needs tick >= 0 and {lo} <= {val} <= {hi}")));
        }
    }
    out.sort_by_key(|x| x["tick"].as_i64().unwrap_or(0));
    Ok(out)
}

pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    Some(match cmd {
        "note.pitch_curve_set" => note_ok(p, a).and_then(|(c, n)| {
            let mut pts = sorted(&a["points"], "semitones", -60.0, 60.0)?;
            // As the engine (W8 probe p6): a curve whose first point is later starts at 0 semitones.
            if pts.first().is_some_and(|x| x["tick"].as_i64().unwrap_or(0) > 0) {
                pts.insert(0, json!({"semitones": 0, "tick": 0}));
            }
            if pts.is_empty() { p.tools.pitch_curves.remove(&n); } else { p.tools.pitch_curves.insert(n.clone(), pts.clone()); }
            Ok(json!({"clip": c, "note": n, "notes": 1, "points": pts}))
        }),
        "note.expression_stream_set" => note_ok(p, a).and_then(|(c, n)| {
            let mut v = stream(p, &n);
            for (axis, lo, hi) in [("pitch", -4800.0, 4800.0), ("pressure", 0.0, 127.0), ("timbre", 0.0, 127.0)] {
                if a.get(axis).is_some() {
                    v[axis] = json!(sorted(&a[axis], "value", lo, hi)?);
                }
            }
            p.tools.streams.insert(n.clone(), v.clone());
            v["clip"] = json!(c);
            v["note"] = json!(n);
            v["has_stream"] = json!(true);
            Ok(v)
        }),
        "note.step_input" => {
            let c = a["clip"].as_str().unwrap_or("").to_string();
            let step = a["step"].as_i64().unwrap_or(12).max(1);
            let pos = a["position"].as_i64().unwrap_or(0);
            let len = a["length"].as_i64().unwrap_or(step);
            let r = p.edit("note.add", &json!({"clip": c, "key": a["key"], "position": pos, "length": len, "velocity": a["velocity"].as_i64().unwrap_or(100)}));
            r.map(|v| v.unwrap_or_default()).map(|v| json!({"clip": c, "cursor": pos + step, "length": len, "note_count": p.notes.iter().filter(|n| n.clip == c).count(), "notes": [v["note"]], "position": pos, "selected": true, "step": step, "velocity": a["velocity"].as_i64().unwrap_or(100)}))
        }
        _ => return None,
    })
}
