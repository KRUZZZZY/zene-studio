//! The engine's content library behind the browser (Q050-509): `browser.roots`, `browser.tags`,
//! `browser.query` (paged), `plugin.list` for instruments, `sample.peaks` by path for row art, and
//! `browser.preview`/`preview_stop`. Every request is sent without waiting; replies come back
//! through `ZeneEngine::on_completion`.
//!
//! - **Stale answers never show.** Each query has a generation; a page of an older generation is
//!   dropped when it arrives (counted), so typing fast never shows results of an earlier text.
//! - **Bounded.** Pages of 50; row art for the audio items of the pages read, at most 2 requests in
//!   flight and 256 overviews kept; a source whose peaks are still building is asked again after the
//!   engine's `retry_ms`, not in a loop.
//! - **Honest.** An item the engine reports as unreadable carries the engine's reason; a failed add
//!   or preview marks the row with the engine's answer. Audition plays through the engine's own
//!   device: with the Dummy device nothing is heard, and the UI claims only what the engine says
//!   (`previewing`), never sound.

use std::collections::{HashMap, VecDeque};
use std::sync::Arc;
use std::time::{Duration, Instant};

use serde_json::{Value, json};
use zene_link::{Completion, Connection};

use crate::library::{LibFilter, LibItem, LibKind, LibView};

const PAGE: usize = 50;
const ART_BUCKETS: i64 = 48;
const MAX_ART_IN_FLIGHT: usize = 2;
const MAX_ART: usize = 256;

#[derive(Clone, Debug)]
enum Req {
    Roots,
    Tags,
    Page { generation: u64, offset: usize },
    Instruments { generation: u64 },
    Art(String),
    Preview(Option<String>),
}

#[derive(Default)]
pub struct LibraryLink {
    pub view: LibView,
    generation: u64,
    filter: LibFilter,
    reqs: HashMap<u64, Req>,
    art_queue: VecDeque<String>,
    art_retry: Vec<(String, Instant)>,
    art_in_flight: usize,
    /// Content adds in flight: request id -> item key (a refusal marks the row).
    adds: HashMap<u64, String>,
    /// Instruments as `plugin.list` answered, filtered here (it has no text argument).
    instruments: Option<Vec<LibItem>>,
    /// Pages dropped because a newer query was made.
    pub stale_dropped: u64,
    pub requests: u64,
    pub art_bytes: u64,
    messages: Vec<String>,
    started: bool,
}

/// One `browser.query` item.
fn parse_item(v: &Value) -> Option<LibItem> {
    let path = v["path"].as_str().filter(|p| !p.is_empty())?.to_string();
    let meta = &v["metadata"];
    let invalid = meta["valid"] == false;
    let problem = meta["error"].as_str().filter(|e| !e.is_empty()).map(String::from).or_else(|| invalid.then(|| "the engine cannot read this file".to_string()));
    let name = v["name"].as_str().filter(|n| !n.is_empty()).map(String::from).unwrap_or_else(|| std::path::Path::new(&path).file_stem().map(|s| s.to_string_lossy().into_owned()).unwrap_or_default());
    Some(LibItem {
        key: path.clone(),
        name,
        kind: LibKind::from_engine(v["kind"].as_str().unwrap_or("")),
        path: Some(path),
        plugin: None,
        duration_s: meta["duration_seconds"].as_f64(),
        size_bytes: v["size_bytes"].as_u64(),
        tempo: v["tempo_bpm"].as_f64().filter(|_| v["tempo_known"] != false),
        key_name: v["key"].as_str().filter(|k| !k.is_empty() && *k != "unknown").map(String::from),
        tags: v["tags"].as_array().into_iter().flatten().filter_map(|t| t.as_str().map(String::from)).collect(),
        problem,
    })
}

/// One `plugin.list` instrument.
fn parse_instrument(v: &Value) -> Option<LibItem> {
    // The engine: `name` is the plug-in's key (`tripleoscillator`), `display_name` what people read.
    let plugin = v["key"].as_str().or(v["plugin"].as_str()).or(v["name"].as_str()).filter(|n| !n.is_empty()).map(String::from)?;
    let name = v["display_name"].as_str().filter(|n| !n.is_empty()).map(String::from).unwrap_or_else(|| plugin.clone());
    let loadable = v["loadable"].as_bool().unwrap_or(true);
    let problem = (!loadable).then(|| v["reason"].as_str().filter(|r| !r.is_empty()).map(String::from).unwrap_or_else(|| "the engine reports this plug-in as not loadable (missing or failed to load)".to_string()));
    let vendor = v["vendor"].as_str().filter(|x| !x.is_empty());
    let format = v["format"].as_str().filter(|x| !x.is_empty());
    let tags: Vec<String> = [format, vendor].into_iter().flatten().map(String::from).collect();
    Some(LibItem { key: format!("plugin:{plugin}"), name, kind: LibKind::Instrument, path: None, plugin: Some(plugin), duration_s: None, size_bytes: None, tempo: None, key_name: None, tags, problem })
}

impl LibraryLink {
    fn send(&mut self, conn: &Connection, cmd: &str, args: Value, r: Req) -> bool {
        match conn.send(cmd, args) {
            Ok(id) => {
                self.reqs.insert(id, r);
                self.requests += 1;
                true
            }
            Err(_) => false,
        }
    }

    /// After a new Ready: the roots, the tags and the first page.
    pub fn start(&mut self, conn: &Connection) {
        self.reqs.clear();
        self.art_in_flight = 0;
        self.started = true;
        self.send(conn, "browser.roots", json!({}), Req::Roots);
        self.send(conn, "browser.tags", json!({}), Req::Tags);
        let f = self.filter.clone();
        self.query(conn, &f);
    }

    /// A new query (a new generation): what was shown stays until the first page of it arrives.
    pub fn query(&mut self, conn: &Connection, f: &LibFilter) {
        self.generation += 1;
        self.filter = f.clone();
        self.view.loading = true;
        self.view.error = None;
        self.view.version += 1;
        let g = self.generation;
        if f.kind == Some(LibKind::Instrument) {
            if self.instruments.is_some() {
                self.show_instruments();
                return;
            }
            self.send(conn, "plugin.list", json!({"kind": "instrument"}), Req::Instruments { generation: g });
            return;
        }
        self.send(conn, "browser.query", self.query_args(0), Req::Page { generation: g, offset: 0 });
    }

    fn query_args(&self, offset: usize) -> Value {
        let f = &self.filter;
        let mut a = json!({"limit": PAGE, "offset": offset});
        if !f.text.trim().is_empty() {
            a["text"] = json!(f.text.trim());
        }
        if let Some(k) = f.kind.and_then(LibKind::query_kind) {
            a["kind"] = json!(k);
        }
        if let Some(t) = &f.tag {
            a["tags"] = json!([t]);
        }
        if let Some(r) = &f.root {
            a["root"] = json!(r);
        }
        a
    }

    /// The next page of the current query, if there is one and none is being read.
    pub fn more(&mut self, conn: &Connection) {
        if !self.view.more || self.view.loading {
            return;
        }
        self.view.loading = true;
        self.view.version += 1;
        let (g, off) = (self.generation, self.view.items.len());
        self.send(conn, "browser.query", self.query_args(off), Req::Page { generation: g, offset: off });
    }

    pub fn preview(&mut self, conn: &Connection, path: Option<&str>) {
        match path {
            Some(p) => self.send(conn, "browser.preview", json!({"path": p}), Req::Preview(Some(p.to_string()))),
            None => self.send(conn, "browser.preview_stop", json!({}), Req::Preview(None)),
        };
    }

    /// A content add went out as store edit `id` for item `key`.
    pub fn adding(&mut self, id: u64, key: &str) {
        self.adds.insert(id, key.to_string());
    }

    /// An edit's answer: a refused add marks its row with the engine's reason.
    pub fn on_outcome(&mut self, id: u64, err: Option<&str>) {
        let Some(key) = self.adds.remove(&id) else { return };
        self.view.failures.retain(|f| f.0 != key);
        if let Some(e) = err {
            self.view.failures.push((key, e.to_string()));
        }
        self.view.version += 1;
    }

    /// A failure found before anything was sent (a lane that refuses the item).
    pub fn fail(&mut self, key: &str, why: &str) {
        self.view.failures.retain(|f| f.0 != key);
        self.view.failures.push((key.to_string(), why.to_string()));
        self.view.version += 1;
    }

    /// Row art requests in flight, queued or waiting for a retry.
    pub fn art_pending(&self) -> usize {
        self.art_in_flight + self.art_queue.len() + self.art_retry.len()
    }

    pub fn take_messages(&mut self) -> Vec<String> {
        std::mem::take(&mut self.messages)
    }

    fn show_instruments(&mut self) {
        let text = self.filter.text.trim().to_lowercase();
        let all = self.instruments.clone().unwrap_or_default();
        self.view.items = all.into_iter().filter(|i| text.is_empty() || i.name.to_lowercase().contains(&text)).collect();
        self.view.matched = Some(self.view.items.len());
        self.view.more = false;
        self.view.loading = false;
        self.view.version += 1;
    }

    /// Every frame: row art due for a retry, then new art requests up to the bound.
    pub fn pump(&mut self, conn: &Connection) {
        if !self.started {
            return;
        }
        let now = Instant::now();
        let due: Vec<String> = self.art_retry.iter().filter(|r| r.1 <= now).map(|r| r.0.clone()).collect();
        self.art_retry.retain(|r| r.1 > now);
        for p in due {
            self.art_queue.push_front(p);
        }
        while self.art_in_flight < MAX_ART_IN_FLIGHT {
            let Some(path) = self.art_queue.pop_front() else { break };
            if self.view.art(&path).is_some() {
                continue;
            }
            if self.send(conn, "sample.peaks", json!({"path": path, "buckets": ART_BUCKETS}), Req::Art(path.clone())) {
                self.art_in_flight += 1;
            }
        }
    }

    /// A reply that is the library's; false if it is not.
    pub fn on_completion(&mut self, c: &Completion) -> bool {
        let Some(r) = self.reqs.remove(&c.id) else { return false };
        match r {
            Req::Roots => {
                if let Ok(v) = &c.result {
                    self.view.roots = v["roots"].as_array().into_iter().flatten().filter_map(|r| {
                        let id = r["id"].as_str()?.to_string();
                        let name = r["name"].as_str().or(r["label"].as_str()).map(String::from).unwrap_or_else(|| id.replace('-', " "));
                        Some((id, name, r["exists"].as_bool().unwrap_or(true)))
                    }).collect();
                }
            }
            Req::Tags => {
                if let Ok(v) = &c.result {
                    self.view.tags = v["tags"].as_array().into_iter().flatten().filter_map(|t| {
                        let name = t["tag"].as_str().or(t["name"].as_str()).or(t.as_str())?.to_string();
                        Some((name, t["count"].as_u64().unwrap_or(0)))
                    }).collect();
                }
            }
            Req::Page { generation, offset } => {
                if generation != self.generation {
                    self.stale_dropped += 1;
                    return true;
                }
                self.view.loading = false;
                match &c.result {
                    Ok(v) => {
                        let items: Vec<LibItem> = v["items"].as_array().into_iter().flatten().filter_map(parse_item).collect();
                        let n = items.len();
                        if offset == 0 {
                            self.view.items.clear();
                        }
                        self.view.items.truncate(offset);
                        for i in items.iter().filter(|i| i.kind == LibKind::Audio && i.problem.is_none()) {
                            if let Some(p) = &i.path {
                                self.art_queue.push_back(p.clone());
                            }
                        }
                        self.view.items.extend(items);
                        self.view.matched = v["matched"].as_u64().map(|m| m as usize);
                        self.view.more = n == PAGE && self.view.matched.is_none_or(|m| self.view.items.len() < m);
                        self.view.error = None;
                    }
                    Err(e) => {
                        self.view.error = Some(format!("The engine could not search its library: {e}"));
                        self.view.more = false;
                    }
                }
            }
            Req::Instruments { generation } => {
                match &c.result {
                    Ok(v) => self.instruments = Some(v["devices"].as_array().into_iter().flatten().filter(|d| d["kind"].as_str().is_none_or(|k| k == "instrument")).filter_map(parse_instrument).collect()),
                    Err(e) => self.view.error = Some(format!("The engine could not list its instruments: {e}")),
                }
                if generation == self.generation {
                    self.show_instruments();
                } else {
                    self.stale_dropped += 1;
                }
            }
            Req::Art(path) => {
                self.art_in_flight = self.art_in_flight.saturating_sub(1);
                match &c.result {
                    Ok(v) if v["status"] == "building" => {
                        let ms = v["retry_ms"].as_u64().unwrap_or(250).clamp(20, 5000);
                        self.art_retry.push((path, Instant::now() + Duration::from_millis(ms)));
                    }
                    Ok(v) => {
                        let vals = v["base64"].as_str().and_then(|b| zene_link::b64::decode_f32le(b).ok()).or_else(|| v["values"].as_array().map(|a| a.iter().filter_map(|x| x.as_f64().map(|f| f as f32)).collect()));
                        self.art_bytes += v["bytes"].as_u64().unwrap_or(0);
                        if let Some(vals) = vals {
                            if self.view.art.len() >= MAX_ART {
                                self.view.art.remove(0);
                            }
                            self.view.art.retain(|a| a.0 != path);
                            self.view.art.push((path, Some(Arc::from(vals))));
                        }
                    }
                    // No art for an unreadable source: the row says why it cannot be used.
                    Err(_) => {}
                }
            }
            Req::Preview(path) => match &c.result {
                Ok(v) => {
                    // The engine answers `playing` (true while its preview runs).
                    self.view.previewing = match path {
                        Some(p) if v["playing"] != false && v["previewing"] != false => Some(p),
                        _ => None,
                    };
                }
                Err(e) => {
                    if let Some(p) = path {
                        self.fail(&p, &format!("preview: {e}"));
                        self.messages.push(format!("The engine could not preview it: {e}"));
                    }
                }
            },
        }
        self.view.version += 1;
        true
    }
}
