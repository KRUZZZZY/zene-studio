//! The accessibility check of Rune's own tree (wave 3, W12): the Qt app's Help > Accessibility Check
//! (`window.accessibility_report`, which walks the Qt main window and which serve mode refuses) made
//! for Rune's window. It counts the controls a screen reader would announce with no name, those that
//! act but whose role says nothing, switches, check boxes and sliders that report no state or value,
//! and those Tab cannot reach (they take a click but not focus), and lists at most 50 of them by key.
//!
//! The walk needs the runtime's tree, which app code does not hold: a check asked for
//! (`StudioCmd::Audit`) is run by the window after its next drawn frame (`on_frame`, installed with
//! `App::on_frame_drawn`), and the report is taken into the app's state at the next poll (`take`).

use std::cell::RefCell;

use serde_json::Value;

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Report {
    pub controls: usize,
    pub nameless: usize,
    pub roleless: usize,
    pub stateless: usize,
    pub unreachable: usize,
    /// One sentence per finding, at most 50 of each kind.
    pub findings: Vec<String>,
}

impl Report {
    pub fn summary(&self) -> String {
        let bad = self.nameless + self.roleless + self.stateless + self.unreachable;
        if bad == 0 {
            return format!("{} controls checked: every one has a name, a role that says what it is, its state, and is reached by Tab.", self.controls);
        }
        format!("{} controls checked: {} without a name, {} whose role says nothing, {} without their state or value, {} Tab cannot reach.", self.controls, self.nameless, self.roleless, self.stateless, self.unreachable)
    }
}

fn has(v: &Value, field: &str, what: &str) -> bool {
    v[field].as_array().is_some_and(|a| a.iter().any(|x| x == what))
}

fn walk(v: &Value, out: &mut Vec<Value>) {
    if v.get("role").is_some() {
        out.push(v.clone());
    }
    for c in v["children"].as_array().into_iter().flatten() {
        walk(c, out);
    }
}

/// Check an accessibility tree as the runtime reports it (`Runtime::accessibility_json`).
pub fn check(tree: &Value) -> Report {
    let mut nodes = Vec::new();
    walk(tree, &mut nodes);
    let mut r = Report::default();
    let mut said = [0usize; 4];
    let mut say = |r: &mut Report, kind: usize, text: String| {
        said[kind] += 1;
        if said[kind] <= 50 {
            r.findings.push(text);
        }
    };
    for n in &nodes {
        let role = n["role"].as_str().unwrap_or("");
        let name = n["name"].as_str().unwrap_or("").trim();
        let interactive = ["click", "focus", "increment", "decrement", "set-value"].iter().any(|a| has(n, "actions", a));
        if !interactive {
            continue;
        }
        r.controls += 1;
        let key = n["key"].as_str().unwrap_or("(no key)");
        if name.is_empty() {
            r.nameless += 1;
            say(&mut r, 0, format!("No name: a {role} ({key})"));
        }
        if ["group", "label", "generic-container", "unknown"].contains(&role) {
            r.roleless += 1;
            say(&mut r, 1, format!("Role says nothing: {name:?} is a {role} that acts ({key})"));
        }
        let checkable = ["check-box", "radio-button", "switch", "menu-item-check-box", "menu-item-radio"].contains(&role);
        if (checkable && !has(n, "states", "checked") && !has(n, "states", "unchecked")) || (role == "slider" && n.get("range").is_none() && n.get("value").is_none()) {
            r.stateless += 1;
            say(&mut r, 2, format!("No state or value: {name:?}, a {role} ({key})"));
        }
        if has(n, "actions", "click") && !has(n, "actions", "focus") {
            r.unreachable += 1;
            say(&mut r, 3, format!("Tab cannot reach: {name:?}, a {role} ({key})"));
        }
    }
    r
}

thread_local! {
    static DONE: RefCell<Option<Report>> = const { RefCell::new(None) };
}

/// After a drawn frame: run the check when one was asked for (the report waits for `take`).
pub fn on_frame(rt: &rune::Runtime<crate::state::App>) {
    if rt.state.studio.audit_asked && DONE.with(|d| d.borrow().is_none()) {
        let r = check(&rt.accessibility_json());
        DONE.with(|d| *d.borrow_mut() = Some(r));
    }
}

/// At a poll: the report of a check that ran; true when it changed what the view shows.
pub fn take(s: &mut crate::state::App) -> bool {
    let Some(r) = DONE.with(|d| d.borrow_mut().take()) else { return false };
    s.studio.audit_asked = false;
    s.status = r.summary();
    s.studio.audit = Some(r);
    true
}

#[cfg(test)]
mod tests {
    use serde_json::json;

    #[test]
    fn the_check_counts_nameless_roleless_stateless_and_unreachable_controls() {
        let tree = json!({"role": "window", "children": [
            {"role": "button", "name": "Play", "key": "play", "actions": ["click", "focus"]},
            {"role": "button", "name": "", "key": "mystery", "actions": ["click", "focus"]},
            {"role": "group", "name": "Strip", "key": "strip", "actions": ["click", "focus"]},
            {"role": "switch", "name": "Sync", "key": "sync", "actions": ["click", "focus"]},
            {"role": "slider", "name": "Volume", "key": "vol", "actions": ["focus", "increment"], "value": "0 dB"},
            {"role": "button", "name": "Hidden", "key": "hidden", "actions": ["click"]},
            {"role": "label", "name": "just text"}
        ]});
        let r = super::check(&tree);
        assert_eq!((r.controls, r.nameless, r.roleless, r.stateless, r.unreachable), (6, 1, 1, 1, 1));
        assert!(r.findings.iter().any(|f| f.contains("mystery")) && r.findings.iter().any(|f| f.contains("Tab cannot reach") && f.contains("hidden")));
        assert!(r.summary().contains("6 controls checked: 1 without a name"));
    }
}
