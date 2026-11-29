//! W8: the drawn automation lanes' data and geometry. What the engine says about every automation
//! lane of the project (`automation.get_state {automated_only: true}`: each owner track's automated
//! parameters, the lane track that carries each one's clip, its points, its mode, whether the
//! owner's lanes are folded), and the pure rules the lane views use: value to height and back, the
//! curve between two points, the point under a pointer. No drawing and no engine here (the views are
//! `auto_lane_view.rs`, the reads `zene_arrange.rs`).
//!
//! Units: point ticks are UI ticks (480 a beat; the engine's are 48); values are the parameter's own
//! unit (what `plugin.param_get` reports), range-checked by the engine against `min..max`.

use std::collections::HashMap;

use serde_json::Value;

/// The engine ticks of one UI tick count (`zene_view::TICK_SCALE`).
const SCALE: i64 = 10;

/// One automation point. `curve`/`bend` are the point's own curve to the next point: the engine's
/// `automation.get_state` does not report them on the measured build (W2 GAP4), so they are `None`
/// unless the engine reports them, or this UI set them and the engine confirmed (`as_set_here`).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct AutoPoint {
    pub tick: i64,
    pub value: f64,
    /// The engine's cubic-Hermite tangents (value per ENGINE tick), for the `cubic-hermite` progression.
    pub in_tan: f64,
    pub out_tan: f64,
    pub curve: Option<String>,
    pub bend: Option<f64>,
    /// The curve shown was set by this UI (the engine reports none): said in the point's name.
    pub as_set_here: bool,
}

/// One drawn lane: an automation track that follows `owner` and carries `param`'s clip.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Lane {
    /// The lane's own track (engine id) and the track it follows.
    pub lane: String,
    pub owner: String,
    pub owner_name: String,
    pub param: String,
    pub name: String,
    pub min: f64,
    pub max: f64,
    /// The parameter's value now (its manual value when the curve is off).
    pub value: f64,
    pub mode: String,
    /// The clip's progression: `discrete`, `linear` or `cubic-hermite`.
    pub progression: String,
    pub points: Vec<AutoPoint>,
}

impl Lane {
    pub fn point(&self, tick: i64) -> Option<&AutoPoint> {
        self.points.iter().find(|p| p.tick == tick)
    }
    /// The curve's value at `tick` (UI ticks), as drawn.
    pub fn value_at(&self, tick: f64) -> f64 {
        let ps = &self.points;
        match ps.iter().position(|p| p.tick as f64 > tick) {
            None => ps.last().map_or(self.value, |p| p.value),
            Some(0) => ps[0].value,
            Some(i) => seg_value(&ps[i - 1], &ps[i], &self.progression, tick),
        }
    }
    /// One step of the value from the keyboard: a hundredth of the range (a tenth with `coarse`).
    pub fn step(&self, coarse: bool) -> f64 {
        (self.max - self.min).abs() / if coarse { 10.0 } else { 100.0 }
    }
    pub fn clamp(&self, v: f64) -> f64 {
        v.clamp(self.min.min(self.max), self.max.max(self.min))
    }
}

/// Every lane of the project and each owner's fold state.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Lanes {
    pub known: bool,
    /// Lane track (engine id) -> its lane.
    pub by_lane: HashMap<String, Lane>,
    /// Owner track (engine id) -> its lanes are folded under it.
    pub collapsed: HashMap<String, bool>,
    /// Reads applied so far (a move shown before its read waits for the next one).
    pub reads: u64,
}

impl Lanes {
    /// The lanes following `owner`, in no particular order.
    pub fn of_owner<'a>(&'a self, owner: &'a str) -> impl Iterator<Item = &'a Lane> + 'a {
        self.by_lane.values().filter(move |l| l.owner == owner)
    }
    pub fn folded(&self, owner: &str) -> bool {
        self.collapsed.get(owner).copied().unwrap_or(false)
    }
}

fn f(v: &Value, k: &str) -> f64 {
    v[k].as_f64().unwrap_or(0.0)
}

/// `automation.get_state {automated_only: true}` -> the project's lanes. The curves this UI set
/// before (`old`) are kept for points the engine reports none for, while the point is still there.
pub fn parse_lanes(v: &Value, old: &Lanes) -> Lanes {
    let mut out = Lanes { known: true, reads: old.reads + 1, ..Default::default() };
    for t in v["tracks"].as_array().into_iter().flatten() {
        let owner = t["id"].as_str().unwrap_or("").to_string();
        out.collapsed.insert(owner.clone(), t["lanes_collapsed"].as_bool().unwrap_or(false));
        for p in t["parameters"].as_array().into_iter().flatten() {
            let a = &p["automation"];
            let Some(lane) = a["track"].as_str().filter(|x| !x.is_empty()) else { continue };
            let prev = old.by_lane.get(lane);
            let points = a["points"].as_array().into_iter().flatten().map(|x| {
                let tick = x["ticks"].as_i64().unwrap_or(0) * SCALE;
                let reported = x["curve"].as_str().map(String::from);
                let kept = prev.and_then(|l| l.point(tick)).filter(|q| q.as_set_here && reported.is_none());
                AutoPoint {
                    tick,
                    value: f(x, "value"),
                    in_tan: f(x, "in_tangent"),
                    out_tan: f(x, "out_tangent"),
                    curve: reported.clone().or_else(|| kept.and_then(|q| q.curve.clone())),
                    bend: x["bend"].as_f64().or_else(|| kept.and_then(|q| q.bend)),
                    as_set_here: reported.is_none() && kept.is_some(),
                }
            }).collect();
            out.by_lane.insert(lane.to_string(), Lane {
                lane: lane.to_string(),
                owner: owner.clone(),
                owner_name: t["name"].as_str().unwrap_or("").to_string(),
                param: p["id"].as_str().unwrap_or("").to_string(),
                name: p["name"].as_str().unwrap_or("").to_string(),
                min: f(p, "min"),
                max: if p["max"].is_number() { f(p, "max") } else { 1.0 },
                value: f(p, "value"),
                mode: p["mode"].as_str().unwrap_or("").to_string(),
                progression: a["progression"].as_str().unwrap_or("discrete").to_string(),
                points,
            });
        }
    }
    out
}

/// Remember a curve this UI set and the engine accepted (the engine reports none back).
pub fn remember_curve(l: &mut Lanes, lane: &str, tick: i64, curve: &str, bend: Option<f64>) {
    if let Some(p) = l.by_lane.get_mut(lane).and_then(|x| x.points.iter_mut().find(|p| p.tick == tick)) {
        if p.curve.is_none() || p.as_set_here {
            p.curve = Some(curve.to_string());
            p.bend = bend;
            p.as_set_here = true;
        }
    }
}

/// The value between two points at `tick` (UI ticks): the first point's own curve when known, else
/// the clip's progression.
pub fn seg_value(a: &AutoPoint, b: &AutoPoint, progression: &str, tick: f64) -> f64 {
    let span = (b.tick - a.tick).max(1) as f64;
    let u = ((tick - a.tick as f64) / span).clamp(0.0, 1.0);
    let lin = a.value + (b.value - a.value) * u;
    match a.curve.as_deref() {
        Some("hold") => a.value,
        Some("linear") => lin,
        Some("smooth") => a.value + (b.value - a.value) * (u * u * (3.0 - 2.0 * u)),
        Some("bend") => {
            // Bend -1..1: below zero the curve starts slow, above it starts fast.
            let k = a.bend.unwrap_or(0.0).clamp(-1.0, 1.0);
            let e = if k >= 0.0 { 1.0 / (1.0 + 3.0 * k) } else { 1.0 - 3.0 * k };
            a.value + (b.value - a.value) * u.powf(e)
        }
        _ => match progression {
            "linear" => lin,
            "cubic-hermite" => {
                let dt = span / SCALE as f64;
                let (u2, u3) = (u * u, u * u * u);
                (2.0 * u3 - 3.0 * u2 + 1.0) * a.value + (u3 - 2.0 * u2 + u) * dt * a.out_tan + (-2.0 * u3 + 3.0 * u2) * b.value + (u3 - u2) * dt * b.in_tan
            }
            _ => a.value,
        },
    }
}

/// Where a lane is drawn: its left tick, the zoom, and its size in points. Values map onto the
/// height with a small margin top and bottom so the extremes stay visible and grabbable.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Geo {
    pub t0: f64,
    pub px_per_tick: f64,
    pub w: f32,
    pub h: f32,
    pub min: f64,
    pub max: f64,
}

pub const PAD: f32 = 5.0;

impl Geo {
    pub fn x(&self, tick: f64) -> f32 {
        ((tick - self.t0) * self.px_per_tick) as f32
    }
    pub fn tick(&self, x: f32) -> f64 {
        self.t0 + x as f64 / self.px_per_tick
    }
    pub fn y(&self, v: f64) -> f32 {
        let span = (self.max - self.min).abs().max(1e-9);
        let u = ((v - self.min.min(self.max)) / span).clamp(0.0, 1.0) as f32;
        PAD + (1.0 - u) * (self.h - 2.0 * PAD).max(1.0)
    }
    pub fn value(&self, y: f32) -> f64 {
        let u = (1.0 - (y - PAD) / (self.h - 2.0 * PAD).max(1.0)).clamp(0.0, 1.0) as f64;
        self.min.min(self.max) + u * (self.max - self.min).abs()
    }
    /// The curve as a polyline over the visible width: the points, and samples between them where
    /// the segment is not straight (holds as steps).
    pub fn polyline(&self, l: &Lane) -> Vec<[f32; 2]> {
        let mut out = Vec::new();
        let (vis0, vis1) = (self.tick(0.0), self.tick(self.w));
        let ps = &l.points;
        if ps.is_empty() {
            return vec![[0.0, self.y(l.value)], [self.w, self.y(l.value)]];
        }
        out.push([self.x(vis0.min(ps[0].tick as f64)).min(0.0), self.y(ps[0].value)]);
        for (i, a) in ps.iter().enumerate() {
            let ax = self.x(a.tick as f64);
            out.push([ax, self.y(a.value)]);
            let Some(b) = ps.get(i + 1) else { break };
            if (b.tick as f64) < vis0 || (a.tick as f64) > vis1 {
                out.push([self.x(b.tick as f64), self.y(a.value)]);
                continue;
            }
            let bx = self.x(b.tick as f64);
            let n = (((bx - ax) / 3.0).ceil() as usize).clamp(1, 400);
            for k in 1..n {
                let t = a.tick as f64 + (b.tick - a.tick) as f64 * k as f64 / n as f64;
                out.push([self.x(t), self.y(seg_value(a, b, &l.progression, t))]);
            }
            out.push([bx, self.y(seg_value(a, b, &l.progression, b.tick as f64 - 0.001))]);
        }
        out.push([self.w.max(self.x(ps[ps.len() - 1].tick as f64)), self.y(ps[ps.len() - 1].value)]);
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn state() -> Value {
        json!({"tracks": [{"id": "trk-9", "name": "K", "lanes_collapsed": true, "parameters": [
            {"id": "inst/0", "name": "Osc 1 volume", "min": 0, "max": 200, "value": 33, "mode": "read",
             "automation": {"track": "trk-10", "progression": "discrete", "points": [
                {"ticks": 0, "value": 10, "out_tangent": 0.5}, {"ticks": 192, "value": 100}]}},
            {"id": "inst/1", "name": "Osc 1 panning", "min": -100, "max": 100, "value": 0, "mode": "read"}]}]})
    }

    #[test]
    fn lanes_come_from_the_owners_parameters_and_keep_a_curve_set_here() {
        let mut l = parse_lanes(&state(), &Lanes::default());
        let lane = &l.by_lane["trk-10"];
        assert_eq!((lane.owner.as_str(), lane.param.as_str(), lane.points.len()), ("trk-9", "inst/0", 2));
        assert_eq!(lane.points[1].tick, 1920, "UI ticks");
        assert!(l.folded("trk-9") && l.by_lane.len() == 1, "a parameter without a clip has no lane");
        remember_curve(&mut l, "trk-10", 0, "linear", None);
        let again = parse_lanes(&state(), &l);
        assert_eq!((again.by_lane["trk-10"].points[0].curve.as_deref(), again.by_lane["trk-10"].points[0].as_set_here), (Some("linear"), true));
        // A curve the engine reports wins over the one remembered.
        let mut v = state();
        v["tracks"][0]["parameters"][0]["automation"]["points"][0]["curve"] = json!("smooth");
        let rep = parse_lanes(&v, &again);
        assert_eq!((rep.by_lane["trk-10"].points[0].curve.as_deref(), rep.by_lane["trk-10"].points[0].as_set_here), (Some("smooth"), false));
    }

    #[test]
    fn curves_steps_and_geometry() {
        let mut l = parse_lanes(&state(), &Lanes::default()).by_lane.remove("trk-10").unwrap();
        assert_eq!(l.value_at(960.0), 10.0, "discrete holds");
        l.progression = "linear".into();
        assert_eq!(l.value_at(960.0), 55.0);
        l.points[0].curve = Some("hold".into());
        assert_eq!(l.value_at(960.0), 10.0, "a point's own curve wins");
        assert_eq!(l.value_at(5000.0), 100.0, "after the last point it holds");
        let g = Geo { t0: 0.0, px_per_tick: 0.1, w: 400.0, h: 50.0, min: 0.0, max: 200.0 };
        assert_eq!((g.y(200.0), g.y(0.0)), (PAD, 50.0 - PAD));
        assert!((g.value(g.y(77.0)) - 77.0).abs() < 1e-3);
        assert!(g.polyline(&l).len() >= 4);
    }
}

/// The UI id of an engine object id (`~N`, a not-yet-named local object, keeps N). Here, not in `zene_view`,
/// because the drawn lanes need it on every platform and `zene_view` is unix-only.
pub fn ui_id(eid: &str) -> u32 {
    match eid.strip_prefix('~') {
        Some(n) => n.parse().unwrap_or(0),
        None => zene_link::store::model::id_number(eid).unwrap_or(0),
    }
}
