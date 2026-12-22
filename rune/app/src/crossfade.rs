//! W8: the crossfade editor dialog (the Qt app's `CrossfadeEditorDialog`): for the two selected
//! overlapping audio clips, the outgoing fade's and the incoming fade's lengths and shapes and the
//! mode (`clamp`, edge fades over the overlap; `container`, the V-shaped fade for a clip inside
//! another), with both curves drawn over the overlap as they are set. Apply sends ONE
//! `clip.crossfade` (one engine undo step); a refusal is said in the engine's words and the dialog
//! stays. The shapes are the engine's (the names `clip.set_fade` documents); the two modes are the
//! ones `clip.crossfade` documents (its schema gives no enum). Modal: Escape or Cancel closes it.

use rune::{El, col, row, canvas};

use crate::arrange_model::ArrOp;
use crate::model::*;
use crate::state::*;
use crate::theme::*;
use crate::ui::{button, label, on_do, toggle};

pub const MODES: [&str; 2] = ["clamp", "container"];
const W: f32 = 420.0;
const H: f32 = 120.0;

#[derive(Clone, Debug, PartialEq)]
pub struct XfadeUi {
    pub out: ClipId,
    pub inc: ClipId,
    /// UI ticks.
    pub overlap: i64,
    pub out_len: i64,
    pub in_len: i64,
    pub out_shape: String,
    pub in_shape: String,
    pub mode: &'static str,
}

/// The gain (0..1) of a fade of `shape` at `u` (0 at its start, 1 at its end, rising).
pub fn gain(shape: &str, u: f64) -> f64 {
    let u = u.clamp(0.0, 1.0);
    match shape {
        "exponential" => u * u,
        "logarithmic" => u.sqrt(),
        "s_curve" => u * u * (3.0 - 2.0 * u),
        "equal_power" => (u * std::f64::consts::FRAC_PI_2).sin(),
        _ => u,
    }
}

impl App {
    /// Open the editor on the two selected overlapping audio clips.
    pub fn open_crossfade(&mut self) {
        let mut cs: Vec<Clip> = self.sel.clips().iter().filter_map(|id| self.project.clip(*id)).cloned().collect();
        cs.sort_by_key(|c| c.start);
        let ok = cs.len() == 2 && cs.iter().all(|c| matches!(c.kind, ClipKind::Audio { .. })) && cs[0].track == cs[1].track && cs[0].end() > cs[1].start;
        if !ok {
            self.status = "Select the two overlapping audio clips on one track first".into();
            return;
        }
        let overlap = (cs[0].end().min(cs[1].end()) - cs[1].start).max(ENGINE_TICK);
        let sh = self.engine.arrange().and_then(|v| v.enums.fade_shapes.first().cloned()).unwrap_or_else(|| "linear".into());
        self.arr.xfade = Some(XfadeUi { out: cs[0].id, inc: cs[1].id, overlap, out_len: overlap, in_len: overlap, out_shape: sh.clone(), in_shape: sh, mode: MODES[0] });
    }
    fn xf(&mut self, f: impl FnOnce(&mut XfadeUi)) {
        if let Some(x) = self.arr.xfade.as_mut() {
            f(x);
        }
    }
    pub fn apply_crossfade(&mut self) {
        let Some(x) = self.arr.xfade.clone() else { return };
        let op = ArrOp::Raw {
            cmd: "clip.crossfade",
            args: serde_json::json!({"out_length": x.out_len / 10, "in_length": x.in_len / 10, "out_shape": x.out_shape, "in_shape": x.in_shape, "mode": x.mode}),
            tracks: vec![],
            clips: vec![("out", x.out), ("in", x.inc)],
            label: "Crossfade Clips",
            edit: true,
            scopes: vec![zene_link::store::Scope::ClipStates],
        };
        if self.arr_op(op) {
            self.arr.xfade = None;
        }
    }
}

fn btn(t: &Theme, key: &str, name: &str, f: impl Fn(&mut App) + 'static) -> El {
    on_do(button(t).key(key.to_string()).label(name.to_string()).help(name.to_string()).child(label(name.to_string(), T_SMALL, t.text)), f)
}

fn side(s: &App, t: &Theme, x: &XfadeUi, out: bool) -> El {
    let (len, shape) = if out { (x.out_len, &x.out_shape) } else { (x.in_len, &x.in_shape) };
    let which = if out { "out" } else { "in" };
    let step = (TPB / 16).max(ENGINE_TICK);
    let mut shapes = row().gap(3.0).flex_wrap().role("radiogroup").label(format!("Fade-{which} shape"));
    for sh in s.engine.arrange().map(|v| v.enums.fade_shapes.clone()).unwrap_or_default() {
        let on = *shape == sh;
        let sh2 = sh.clone();
        shapes = shapes.child(on_do(toggle(t, on, t.accent).key(format!("xf-{which}-shape-{sh}")).label(format!("Fade-{which} shape {sh}")).child(label(sh.clone(), T_SMALL, if on { t.on_accent } else { t.text })),
            move |s| s.xf(|x| if out { x.out_shape = sh2.clone() } else { x.in_shape = sh2.clone() })));
    }
    col().gap(4.0)
        .child(row().gap(4.0).center_y().child(label(format!("Fade {which}: {} beats", len as f64 / TPB as f64), T_LABEL, t.text).w(150.0))
            .child(btn(t, &format!("xf-{which}-shorter"), &format!("Fade {which} shorter"), move |s| s.xf(|x| { let l = if out { &mut x.out_len } else { &mut x.in_len }; *l = (*l - step).max(ENGINE_TICK); })))
            .child(btn(t, &format!("xf-{which}-longer"), &format!("Fade {which} longer"), move |s| s.xf(|x| { let l = if out { &mut x.out_len } else { &mut x.in_len }; *l += step; }))))
        .child(shapes)
}

/// The two curves over the overlap: the outgoing clip's falling, the incoming one's rising.
fn curves(t: &Theme, x: &XfadeUi) -> El {
    let span = x.out_len.max(x.in_len).max(x.overlap).max(1) as f32;
    let px = |tick: i64| tick as f32 / span * W;
    let mut out = Vec::new();
    let mut inc = Vec::new();
    for i in 0..=60 {
        let u = i as f64 / 60.0;
        out.push([px((x.overlap - x.out_len).max(0)) + px(x.out_len) * u as f32, 4.0 + (H - 8.0) * gain(&x.out_shape, u) as f32]);
        inc.push([px(x.in_len) * u as f32, H - 4.0 - (H - 8.0) * gain(&x.in_shape, u) as f32]);
    }
    let sh = rune::Shape::new().stroke(out, 2.0, t.accent).stroke(inc, 2.0, t.select);
    rune::el().key("xf-curves").size(W, H).fill(t.bg).border(1.0, t.line).role("img")
        .label(format!("Crossfade curves: fade out {} over {} beats, fade in {} over {} beats", x.out_shape, x.out_len as f64 / TPB as f64, x.in_shape, x.in_len as f64 / TPB as f64))
        .child(canvas(sh).absolute(0.0, 0.0).size(W, H).inert())
}

/// The dialog over the window, while it is open.
pub fn layer(root: El, s: &App, t: &Theme) -> El {
    let Some(x) = s.arr.xfade.clone() else { return root };
    let mut modes = row().gap(4.0).role("radiogroup").label("Crossfade mode");
    for m in MODES {
        let on = x.mode == m;
        modes = modes.child(on_do(toggle(t, on, t.accent).key(format!("xf-mode-{m}")).label(format!("Mode {m}")).child(label(m, T_SMALL, if on { t.on_accent } else { t.text })), move |s| s.xf(|x| x.mode = m)));
    }
    let body = col().w(460.0).padding(16.0).gap(8.0).radius(9.0).fill(t.panel).border(1.0, t.line).role("dialog").label("Crossfade editor")
        .modal(false, |s: &mut App| s.arr.xfade = None)
        .child(label("Crossfade editor", T_STRONG, t.text))
        .child(label(format!("Overlap {} beats. Clamp: edge fades over the overlap. Container: the V-shaped fade for a clip inside another (its own fade lengths).", x.overlap as f64 / TPB as f64), T_SMALL, t.text_dim).wrap())
        .child(curves(t, &x)).child(side(s, t, &x, true)).child(side(s, t, &x, false)).child(modes)
        .child(row().gap(6.0).child(btn(t, "xf-apply", "Apply crossfade", |s| s.apply_crossfade())).child(btn(t, "xf-cancel", "Cancel", |s| s.arr.xfade = None)));
    root.child(rune::el().key("xf-scrim").pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0)).hit().fill(t.scrim))
        // Integration: bounded by the window like the other questions; it scrolls inside when short.
        .child(col().key("xf-dialog").pin(Some(0.0), Some(16.0), Some(0.0), Some(16.0)).justify_center().center_y()
            .child(body.shrink().min_h(0.0).scroll(rune::ScrollSpec { stick_bottom: false })))
}
