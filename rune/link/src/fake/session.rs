//! The fake engine's clip launcher (W4): grid, cells, scenes, launch quantisation, launches and
//! stops (not journalled, as the engine), follow actions on/off, capture and the setlist. Shapes as
//! the real engine answered them (probed on 0.4.0-alpha.8823): columns carry `phase`.

use serde_json::{Value, json};

use super::project::{FProject, Reply};

fn bad(m: impl Into<String>) -> (&'static str, String) {
    ("invalid_args", m.into())
}

fn cell(a: &Value) -> Result<(i64, i64), (&'static str, String)> {
    Ok((a["track"].as_i64().ok_or(bad("'track' is required"))?, a["scene"].as_i64().ok_or(bad("'scene' is required"))?))
}

/// The launcher's commands.
pub fn edit(p: &mut FProject, cmd: &str, a: &Value) -> Option<Reply> {
    let x = &mut p.tools;
    Some(Ok(match cmd {
        "session.set_grid" => {
            x.grid = (a["scenes"].as_i64().unwrap_or(0), a["tracks"].as_i64().unwrap_or(0));
            let g = x.grid;
            x.slots.retain(|s| s["scene"].as_i64().unwrap_or(0) < g.0 && s["track"].as_i64().unwrap_or(0) < g.1);
            json!({"grid": {"scenes": g.0, "tracks": g.1, "clips": x.slots.len()}})
        }
        "session.set_slot" => {
            let (t, sc) = match cell(a) { Ok(c) => c, Err(e) => return Some(Err(e)) };
            if t >= x.grid.1 || sc >= x.grid.0 {
                return Some(Err(bad(format!("slot (track {t}, scene {sc}) is outside the {} x {} grid; session.set_grid resizes it", x.grid.1, x.grid.0))));
            }
            let mut slot = x.slot(t, sc).cloned().unwrap_or(json!({"track": t, "scene": sc, "type": "empty", "pattern": 0, "name": "", "mode": "trigger", "quantisation": "global", "follow_actions": [], "source": ""}));
            for (k, v) in a.as_object().into_iter().flatten() {
                slot[k] = v.clone();
            }
            x.slots.retain(|s| !(s["track"] == t && s["scene"] == sc));
            if slot["type"] != "empty" {
                x.slots.push(slot.clone());
            }
            json!({"slot": slot})
        }
        "session.clear_slot" => {
            let (t, sc) = match cell(a) { Ok(c) => c, Err(e) => return Some(Err(e)) };
            x.slots.retain(|s| !(s["track"] == t && s["scene"] == sc));
            x.playing.retain(|c| *c != (t, sc));
            json!({"cleared": true})
        }
        "session.set_scene" => {
            let sc = a["scene"].as_i64().unwrap_or(0);
            if let Some(n) = a["name"].as_str() { x.scenes.insert(sc, n.into()); }
            json!({"scene": {"scene": sc, "name": x.scenes.get(&sc)}})
        }
        "session.set_quantisation" => {
            x.quant = a["quantisation"].as_str().unwrap_or("bar").into();
            json!({"quantisation": x.quant})
        }
        "session.launch_slot" => {
            let (t, sc) = match cell(a) { Ok(c) => c, Err(e) => return Some(Err(e)) };
            if x.slot(t, sc).is_none() {
                return Some(Err(bad(format!("slot (track {t}, scene {sc}) is empty: there is no clip to launch; session.set_slot defines one"))));
            }
            x.playing.retain(|c| c.0 != t);
            x.playing.push((t, sc));
            json!({"track": t, "scene": sc, "scheduled_tick": 0})
        }
        "session.launch_scene" => {
            let sc = a["scene"].as_i64().unwrap_or(0);
            let cells: Vec<i64> = x.slots.iter().filter(|s| s["scene"] == sc).filter_map(|s| s["track"].as_i64()).collect();
            x.playing.retain(|c| !cells.contains(&c.0));
            x.playing.extend(cells.iter().map(|t| (*t, sc)));
            json!({"scene": sc, "clips": cells.len()})
        }
        "session.stop_slot" => {
            let (t, _) = match cell(a) { Ok(c) => c, Err(e) => return Some(Err(e)) };
            x.playing.retain(|c| c.0 != t);
            json!({"stopped": true})
        }
        "session.stop_all" => {
            x.playing.clear();
            json!({"reset_requested": true})
        }
        "session.back_to_arrangement" => {
            x.playing.clear();
            json!({"handed_back": true, "recorded": 0})
        }
        "session.set_follow_actions" => {
            x.follow_off = a["enabled"] == false;
            json!({"follow_actions_enabled": !x.follow_off})
        }
        "session.capture_scene" => {
            if x.playing.is_empty() {
                return Some(Err(("not_found", "no cell is playing".into())));
            }
            let sc = x.grid.0;
            x.grid.0 += 1;
            let copies: Vec<Value> = x.playing.iter().filter_map(|(t, s0)| x.slot(*t, *s0).cloned()).map(|mut s| { s["scene"] = json!(sc); s }).collect();
            x.slots.extend(copies);
            x.scenes.insert(sc, a["name"].as_str().unwrap_or("Captured").into());
            json!({"scene": sc})
        }
        "session.setlist" => {
            x.setlist = a["items"].as_array().into_iter().flatten().filter_map(|v| v.as_str().map(String::from)).collect();
            json!({"items": x.setlist, "index": -1})
        }
        _ => return None,
    }))
}
