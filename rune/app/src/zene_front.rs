//! The connection's side of Rune as the engine's front end (W20; what it answers is `front.rs`).
//!
//! - **Attach**: once per connection, as soon as its event subscription stands (the engine sends the
//!   requests as events of it): `interface.attach` with the commands Rune answers and its action list.
//!   A new connection, or a new subscription after an overflow, attaches again. While another front end
//!   is attached (`busy`) it is tried again every [`RETRY`]; a refusal for good is kept in its words.
//! - **Requests** arrive as `interface_request` events and wait for the frame's `front::poll`; replies
//!   are sent at once, never waited for. A question Rune asks for one is answered by a later frame.
//! - **The key map** (decision D2) is the engine's: read after attaching and after every
//!   `shortcuts_changed` event, whoever changed it.

use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Completion, Connection, LinkError};

use crate::front::{Answer, Ask, Attach, FrontState, HANDLES, KeyRow, NAME, Refusal, Request, Then, Work};

const RETRY: Duration = Duration::from_secs(2);

#[derive(Default)]
pub struct FrontLink {
    pub state: FrontState,
    conn: Option<Connection>,
    /// The subscription attached under.
    subscription: Option<u64>,
    attaching: Option<u64>,
    retry: Option<Instant>,
    work: Vec<Work>,
    asks: Vec<(u64, Ask)>,
    replies: Vec<u64>,
    keys_req: Option<u64>,
    keys_stale: bool,
    level_req: Option<u64>,
    level_stale: bool,
    messages: Vec<String>,
    /// A project was opened (the first one too): its layout list is to be read.
    opened: bool,
}

fn refusal(e: &LinkError) -> Refusal {
    match e {
        LinkError::Remote { kind, message, .. } => Refusal { kind: kind.clone(), message: message.clone() },
        e => Refusal { kind: "refused".into(), message: e.to_string() },
    }
}

fn rows(v: &Value) -> Vec<KeyRow> {
    let text = |b: &Value, k: &str| b[k].as_str().unwrap_or("").to_string();
    v["bindings"].as_array().into_iter().flatten().filter(|b| b["scope"] == "").map(|b| KeyRow { id: text(b, "id"), keys: text(b, "keys"), overridden: b["overridden"] == true }).collect()
}

impl FrontLink {
    /// `opened`: the engine is a new one, with its project (not the same one reached again).
    pub fn on_new_connection(&mut self, opened: bool) {
        *self = FrontLink { opened, state: FrontState { version: self.state.version + 1, connection: self.state.connection + 1, ..Default::default() }, ..Default::default() };
    }

    fn set(&mut self, a: Attach) {
        if self.state.attach != a {
            self.state.attach = a;
            self.state.version += 1;
        }
    }

    pub fn on_event(&mut self, ev: &Value) {
        // An undo can bring the level back without naming it.
        if matches!(ev["command"].as_str(), Some("view.announcements" | "control.undo" | "control.redo" | "control.history_jump")) {
            self.level_stale = true;
        }
        match ev["event"].as_str() {
            Some("interface_request") => self.work.push(Work::Request(Request {
                id: ev["request"].as_str().unwrap_or("").into(),
                command: ev["command"].as_str().unwrap_or("").into(),
                args: ev["args"].clone(),
            })),
            Some("shortcuts_changed") => self.keys_stale = true,
            // Another project, not an edit of this one: its own layout is looked at (`ws_layouts`).
            Some("project_changed") if matches!(ev["command"].as_str(), Some("project.open" | "project.new" | "project.new_document" | "project.switch" | "project.alternative_switch" | "project.restore_revision")) => self.opened = true,
            _ => {}
        }
    }

    /// Once a frame: attach when it is due, read the key map when it changed.
    pub fn pump(&mut self, conn: &Connection, subscription: Option<u64>) {
        if self.conn.is_none() {
            self.conn = Some(conn.clone());
        }
        let Some(sub) = subscription else { return };
        if self.subscription != Some(sub) {
            // The same connection under a new subscription: the engine still has this window attached.
            if self.state.attach == Attach::On {
                let _ = conn.send("interface.detach", json!({}));
            }
            self.subscription = Some(sub);
            self.attaching = None;
            self.retry = None;
            self.set(Attach::Waiting);
            self.send_attach(conn);
        } else if self.retry.is_some_and(|t| Instant::now() >= t) {
            self.retry = None;
            self.send_attach(conn);
        }
        if self.opened && self.state.attach == Attach::On {
            self.opened = self.ask(Ask { reply: None, cmd: "window.layout_list".into(), args: json!({}), then: Then::Opened }).is_err();
        }
        if self.keys_stale && self.keys_req.is_none() && self.state.attach == Attach::On {
            self.keys_req = conn.send("shortcuts.list", json!({})).ok();
            self.keys_stale = self.keys_req.is_none();
        }
        if self.level_stale && self.level_req.is_none() && self.state.attach == Attach::On {
            self.level_req = conn.send("view.announcements", json!({})).ok();
            self.level_stale = self.level_req.is_none();
        }
    }

    fn send_attach(&mut self, conn: &Connection) {
        self.attaching = conn.send("interface.attach", json!({"name": NAME, "handles": HANDLES, "actions": crate::keys_engine::actions()})).ok();
        if self.attaching.is_none() {
            self.retry = Some(Instant::now() + RETRY);
        }
    }

    pub fn on_completion(&mut self, c: &Completion) -> bool {
        if self.attaching == Some(c.id) {
            self.attaching = None;
            match &c.result {
                Ok(_) => {
                    self.keys_stale = true;
                    self.level_stale = true;
                    self.set(Attach::On);
                }
                Err(e) if e.remote_kind() == Some("busy") => {
                    self.retry = Some(Instant::now() + RETRY);
                    self.set(Attach::Refused(refusal(e).message));
                }
                // The command is unknown to an engine from before it.
                Err(e) if e.remote_kind() == Some("not_found") => self.set(Attach::Unsupported),
                Err(e) => self.set(Attach::Refused(refusal(e).message)),
            }
        } else if self.keys_req == Some(c.id) {
            self.keys_req = None;
            match &c.result {
                Ok(v) => self.state.keys = Some(rows(v)),
                Err(e) => self.messages.push(format!("The engine's key map could not be read: {}", refusal(e).message)),
            }
            self.state.version += 1;
        } else if self.level_req == Some(c.id) {
            self.level_req = None;
            // An engine without the command: this window's own setting stays in use.
            let level = c.result.as_ref().ok().and_then(|v| v["level"].as_str()).map(String::from);
            if self.state.announce != level {
                self.state.announce = level;
                self.state.version += 1;
            }
        } else if let Some(i) = self.replies.iter().position(|r| *r == c.id) {
            self.replies.remove(i);
            if let Err(e) = &c.result {
                self.messages.push(format!("An interface request was answered too late: {}", refusal(e).message));
            }
        } else if let Some(i) = self.asks.iter().position(|a| a.0 == c.id) {
            let (_, ask) = self.asks.remove(i);
            self.work.push(Work::Answered(ask, c.result.clone().map_err(|e| refusal(&e))));
        } else {
            return false;
        }
        true
    }

    pub fn take(&mut self) -> Vec<Work> {
        std::mem::take(&mut self.work)
    }

    pub fn reply(&mut self, request: &str, answer: Answer) {
        let args = match answer {
            Ok(v) => json!({"request": request, "result": v}),
            Err(r) => json!({"request": request, "error": {"kind": r.kind, "message": r.message}}),
        };
        if let Some(id) = self.conn.as_ref().and_then(|c| c.send("interface.reply", args).ok()) {
            self.replies.push(id);
        }
    }

    pub fn ask(&mut self, ask: Ask) -> Result<(), String> {
        let conn = self.conn.as_ref().ok_or("the engine is not connected")?;
        let id = conn.send(&ask.cmd, ask.args.clone()).map_err(|e| e.to_string())?;
        self.asks.push((id, ask));
        Ok(())
    }

    /// The window goes: the engine refuses its interface commands again at once.
    pub fn detach(&mut self) {
        if self.state.attach == Attach::On {
            if let Some(c) = &self.conn {
                let _ = c.send("interface.detach", json!({}));
            }
            self.set(Attach::Waiting);
        }
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    pub fn busy(&self) -> bool {
        self.attaching.is_some() || self.keys_req.is_some() || self.level_req.is_some() || (self.level_stale && self.state.attach == Attach::On) || (self.keys_stale && self.state.attach == Attach::On) || self.asks.iter().any(|a| !matches!(a.1.then, Then::Preview(crate::previews::For::Scope(_, false))))
    }

    /// Something came that only the UI's next frame takes ([`ZeneFront::take`]).
    pub fn waits_for_a_frame(&self) -> bool {
        !self.work.is_empty()
    }
}
