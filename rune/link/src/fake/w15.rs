//! W15 (wave 4): what the real engine was measured to do (`0.4.0-alpha.8838`, probes in the lane's
//! scratch directory) where the wave-3 fakes had guessed or left out.
//!
//! - `plugin.randomise` / `plugin.blend` that change no parameter (`changed: 0`: an amount of 0, or A
//!   and B equal) make no undo step and no event.
//! - `plugin.param_search` refuses an empty query, and without a `target` searches every track's
//!   instrument and every chain of the project.

use serde_json::{Value, json};

use super::project::FProject;

type Reply = Result<Value, (&'static str, String)>;

/// Whether a valid edit changed nothing (no undo step and no event, as the engine).
pub fn noop(cmd: &str, r: &Value) -> bool {
    matches!(cmd, "plugin.randomise" | "plugin.blend") && r["changed"] == 0
}

fn matches_of(p: &FProject, t: &str, q: &str, out: &mut Vec<Value>) {
    if let Some(i) = p.instruments.get(t) {
        out.extend(i.params.iter().enumerate().filter(|(_, x)| x.name.to_lowercase().contains(q)).map(|(k, x)| json!({"target": t, "plugin": "inst", "device": i.name, "index": k, "name": x.name, "alias": ""})));
    }
    for d in p.chains.get(t).into_iter().flatten() {
        let alias = |n: &str| super::options::alias(p, t, &d.id, n);
        out.extend(d.params.iter().enumerate().filter(|(_, x)| x.name.to_lowercase().contains(q) || alias(&x.name).to_lowercase().contains(q)).map(|(k, x)| json!({"target": t, "plugin": d.id, "device": d.name, "index": k, "name": x.name, "alias": alias(&x.name)})));
    }
}

pub fn param_search(p: &FProject, a: &Value) -> Reply {
    let q = a["query"].as_str().unwrap_or("").to_lowercase();
    if q.is_empty() {
        return Err(("invalid_args", "'query' is the text to look for".into()));
    }
    let mut out = Vec::new();
    match a["target"].as_str() {
        Some(t) => matches_of(p, t, &q, &mut out),
        None => {
            let mut ts: Vec<String> = p.tracks.iter().map(|t| t.id.clone()).collect();
            ts.extend(p.channels.iter().map(|c| c.id.clone()));
            for t in ts {
                matches_of(p, &t, &q, &mut out);
            }
        }
    }
    Ok(json!({"count": out.len(), "parameters": out, "query": a["query"], "truncated": false}))
}
