//! The fake engine's chain wiring (`patcher.get_state`, `patcher.set_wiring`; wave 3, W9), as
//! measured on the real engine (`0.4.0-alpha.8831`, W9 probes p8, p24-p27 and
//! `repro_patcher_dropped_patch.py` in the W9 scratch folder):
//!
//! - A chain renders through its routing graph - and so can be re-wired - only when it has at least
//!   one effect and every effect has no audio-ports model. Of the built-ins that is Neural Amp
//!   Modeler and RNNoise Denoiser ([`GRAPH_ONLY`]); any other device in the chain makes it a plain
//!   effect loop: not editable, and a wiring with edges is refused.
//! - The nodes are roles (`input`, `effect:<index>`), so an authored wiring survives moves, bypasses
//!   and loads. Unloading a device the wiring names drops the patch (`patch_dropped`), and from then
//!   on the engine reports the chain as not editable until a whole valid wiring WITH its `output` is
//!   set again (a reset changes nothing there): an engine gap, mirrored.
//! - `patcher.set_wiring` is session state: no undo step, the project is not marked modified, an
//!   undo of another edit leaves it alone. No edges (or an empty list) puts the derived wiring back.
//! - Refusals, in the engine's words: an unknown node, an unknown output node, a cable into the
//!   input, the same cable twice, a cycle, an output the input cannot reach.

use serde_json::{Value, json};

use super::project::{FProject, Reply};
use super::racks::NOT_ROUTED;

/// The built-in effects without an audio-ports model (plug-in names).
pub const GRAPH_ONLY: &[&str] = &["neuralamp", "rnnoisedenoiser"];

/// One chain's authored wiring, or the mark a dropped one leaves.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct FWiring {
    pub target: String,
    pub edges: Vec<(String, String)>,
    pub output: String,
    pub dropped: bool,
}

fn bad(msg: String) -> (&'static str, String) {
    ("invalid_args", msg)
}

fn node(i: usize) -> String {
    if i == 0 { "input".into() } else { format!("effect:{}", i - 1) }
}

/// The node index of a role among `n` effects (0: the input).
fn index(r: &str, n: usize) -> Option<usize> {
    if r == "input" {
        return Some(0);
    }
    r.strip_prefix("effect:").and_then(|x| x.parse::<usize>().ok()).filter(|k| *k < n).map(|k| k + 1)
}

fn derived(n: usize) -> (Vec<(String, String)>, String) {
    ((0..n).map(|i| (node(i), node(i + 1))).collect(), if n == 0 { String::new() } else { node(n) })
}

fn graph_only(p: &FProject, t: &str) -> bool {
    p.chains.get(t).is_some_and(|c| !c.is_empty() && c.iter().all(|d| GRAPH_ONLY.contains(&d.plugin.as_str())))
}

fn stored<'a>(p: &'a FProject, t: &str) -> Option<&'a FWiring> {
    p.desk.devices.rackx.wirings.iter().find(|w| w.target == t)
}

fn wiring_json(edges: &[(String, String)], output: &str) -> Value {
    let es: Vec<Value> = edges.iter().map(|e| json!({"from": e.0, "from_port": 0, "to": e.1, "to_port": 0})).collect();
    json!({"edges": es, "edge_count": edges.len(), "output": output})
}

pub fn state(p: &FProject, a: &Value) -> Reply {
    let t = a["target"].as_str().unwrap_or("").to_string();
    let n = p.chains.get(&t).map_or(0, |c| c.len());
    let w = stored(p, &t);
    let dropped = w.is_some_and(|w| w.dropped);
    let routed = graph_only(p, &t) && !dropped;
    let authored = w.filter(|w| !w.dropped && routed);
    let (edges, output) = authored.map_or_else(|| derived(n), |w| (w.edges.clone(), w.output.clone()));
    Ok(json!({"target": t, "kind": if t.starts_with("ch-") { "channel" } else { "track" }, "effect_count": n, "routes_through_graph": routed,
        "wiring": if authored.is_some() { "authored" } else { "derived" }, "patch_dropped": dropped,
        "effective_wiring": wiring_json(&edges, &output),
        "graph": {"nodes": [], "node_count": if routed { n + 1 } else { 0 }, "connections": [], "connection_count": if routed { edges.len() } else { 0 }, "processing_order": [], "output_node": -1, "prepared": routed, "frames": 0, "channels": 0},
        "editable": {"editable": routed, "node_set": "derived", "persisted": false, "reason": if routed { "" } else { NOT_ROUTED }}}))
}

/// Whether `to` is reached from `from` along the edges (node indices).
fn reaches(edges: &[(usize, usize)], from: usize, to: usize) -> bool {
    let (mut seen, mut todo) = (vec![from], vec![from]);
    while let Some(x) = todo.pop() {
        for e in edges.iter().filter(|e| e.0 == x) {
            if !seen.contains(&e.1) {
                seen.push(e.1);
                todo.push(e.1);
            }
        }
    }
    seen.contains(&to)
}

fn checked(a: &Value, n: usize, dropped: bool) -> Result<(Vec<(String, String)>, String), (&'static str, String)> {
    const NO_NODE: &str = "the wiring names a node this chain's graph does not have";
    let mut edges = Vec::new();
    let mut ix = Vec::new();
    for e in a["edges"].as_array().into_iter().flatten() {
        let (f, t) = (e["from"].as_str().unwrap_or("").to_string(), e["to"].as_str().unwrap_or("").to_string());
        let unknown = |r: &str| bad(format!("{r} names no node of this chain: it has {n} effect(s)"));
        let (fi, ti) = (index(&f, n).ok_or_else(|| unknown(&f))?, index(&t, n).ok_or_else(|| unknown(&t))?);
        edges.push((f, t));
        ix.push((fi, ti));
    }
    let output = match a["output"].as_str() {
        Some(o) => o.to_string(),
        None if dropped => return Err(bad(NO_NODE.into())),
        None => node(n),
    };
    let out = index(&output, n).ok_or_else(|| bad(format!("the output node {output} names no node of this chain: it has {n} effect(s)")))?;
    if ix.iter().any(|e| e.1 == 0) {
        return Err(bad("input has 0 input port(s), so to_port 0 is out of range".into()));
    }
    if (0..ix.len()).any(|i| ix[..i].contains(&ix[i])) {
        return Err(bad(NO_NODE.into()));
    }
    if ix.iter().any(|e| reaches(&ix, e.1, e.0)) {
        return Err(bad("the wiring has a cycle: this graph is a DAG and a feedback path is not expressible in it".into()));
    }
    if !reaches(&ix, 0, out) {
        return Err(bad(format!("the chain's input cannot reach the output node {output}, so the graph would render silence; wire a path to it, or point `output` at a node the input reaches")));
    }
    Ok((edges, output))
}

pub fn set(p: &mut FProject, a: &Value) -> Reply {
    let t = a["target"].as_str().unwrap_or("").to_string();
    let n = p.chains.get(&t).map_or(0, |c| c.len());
    let none = a["edges"].as_array().is_none_or(|e| e.is_empty());
    let before = state(p, a)?;
    let dropped = stored(p, &t).is_some_and(|w| w.dropped);
    if !graph_only(p, &t) {
        return if none { Ok(with(before.clone(), false, &before)) } else { Err(bad("the wiring names a node this chain's graph does not have".into())) };
    }
    let list = &mut p.desk.devices.rackx.wirings;
    if none {
        // The derived wiring again; a dropped patch stays dropped (measured).
        let had = list.iter().any(|w| w.target == t && !w.dropped);
        list.retain(|w| w.target != t || w.dropped);
        return Ok(with(state(p, a)?, had, &before));
    }
    let (edges, output) = checked(a, n, dropped)?;
    list.retain(|w| w.target != t);
    list.push(FWiring { target: t, edges, output, dropped: false });
    let now = state(p, a)?;
    let changed = now["effective_wiring"] != before["effective_wiring"] || now["editable"] != before["editable"];
    Ok(with(now, changed, &before))
}

fn with(mut v: Value, changed: bool, before: &Value) -> Value {
    v["changed"] = json!(changed);
    v["previous"] = before["effective_wiring"].clone();
    v
}

/// Before a device leaves `target`: an authored wiring that names the last node is dropped.
pub fn unloading(p: &mut FProject, target: &str, plugin: &str) {
    let Some(n) = p.chains.get(target).filter(|c| c.iter().any(|d| d.id == plugin)).map(|c| c.len()) else { return };
    if let Some(w) = p.desk.devices.rackx.wirings.iter_mut().find(|w| w.target == target && !w.dropped) {
        let gone = node(n);
        if w.output == gone || w.edges.iter().any(|e| e.0 == gone || e.1 == gone) {
            *w = FWiring { target: target.to_string(), dropped: true, ..FWiring::default() };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn amps(n: usize) -> (FProject, String) {
        let mut p = FProject::with_tracks(&["A".to_string()], 120);
        let ch = p.tracks[0].channel.clone().unwrap();
        for _ in 0..n {
            p.edit("plugin.load", &json!({"target": ch, "device": "dev-14"})).unwrap();
        }
        (p, ch)
    }

    fn e(a: &str, b: &str) -> Value {
        json!({"from": a, "to": b})
    }

    #[test]
    fn a_graph_only_chain_is_rewired_and_refuses_what_the_engine_refuses() {
        let (mut p, ch) = amps(3);
        let st = |p: &FProject| state(p, &json!({"target": ch})).unwrap();
        assert_eq!((st(&p)["editable"]["editable"].clone(), st(&p)["wiring"].clone()), (json!(true), json!("derived")));
        let r = set(&mut p, &json!({"target": ch, "edges": [e("input", "effect:0"), e("input", "effect:1"), e("effect:0", "effect:2"), e("effect:1", "effect:2")], "output": "effect:2"})).unwrap();
        assert_eq!((r["changed"].clone(), r["wiring"].clone(), r["effective_wiring"]["edge_count"].clone()), (json!(true), json!("authored"), json!(4)));
        let err = |p: &mut FProject, edges: Value, out: &str| set(p, &json!({"target": ch, "edges": edges, "output": out})).unwrap_err().1;
        assert!(err(&mut p, json!([e("input", "effect:0"), e("effect:0", "effect:1"), e("effect:1", "effect:0")]), "effect:1").contains("cycle"));
        assert!(err(&mut p, json!([e("input", "effect:0")]), "effect:7").starts_with("the output node effect:7 names no node"));
        assert!(err(&mut p, json!([e("effect:0", "input")]), "effect:0").starts_with("input has 0 input port"));
        assert!(err(&mut p, json!([e("input", "effect:0")]), "effect:2").contains("cannot reach the output node effect:2"));
        assert!(err(&mut p, json!([e("input", "effect:9")]), "effect:2").starts_with("effect:9 names no node"));
        assert_eq!(st(&p)["effective_wiring"]["edge_count"], 4, "a refusal changes nothing");
        // No edges: the derived wiring again.
        let r = set(&mut p, &json!({"target": ch})).unwrap();
        assert_eq!((r["changed"].clone(), r["wiring"].clone()), (json!(true), json!("derived")));
    }

    #[test]
    fn a_dropped_patch_leaves_the_chain_unwirable_until_a_whole_wiring_is_set() {
        let (mut p, ch) = amps(4);
        set(&mut p, &json!({"target": ch, "edges": [e("input", "effect:0"), e("effect:0", "effect:3")], "output": "effect:3"})).unwrap();
        let last = p.chains.get(&ch).unwrap()[3].id.clone();
        p.edit("plugin.unload", &json!({"target": ch, "plugin": last})).unwrap();
        let st = state(&p, &json!({"target": ch})).unwrap();
        assert_eq!((st["patch_dropped"].clone(), st["editable"]["editable"].clone(), st["effective_wiring"]["edge_count"].clone()), (json!(true), json!(false), json!(3)));
        assert_eq!(set(&mut p, &json!({"target": ch})).unwrap()["changed"], false);
        let r = set(&mut p, &json!({"target": ch, "edges": [e("input", "effect:0"), e("effect:0", "effect:1"), e("effect:1", "effect:2")], "output": "effect:2"})).unwrap();
        assert_eq!((r["changed"].clone(), r["editable"]["editable"].clone()), (json!(true), json!(true)));
        // Any other device makes the chain a plain effect loop.
        p.edit("plugin.load", &json!({"target": ch, "device": "dev-10"})).unwrap();
        assert_eq!(state(&p, &json!({"target": ch})).unwrap()["editable"]["editable"], false);
    }
}
