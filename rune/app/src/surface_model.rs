//! Every engine command, from the engine's own description of it (W1, the generic command surface).
//!
//! The engine publishes its whole control surface in `control.commands_list`: per command an id, a
//! group, a sentence, `mutating`, a `requires` declaration and a JSON schema for its arguments and its
//! result. This module reads that (nothing here is hard-coded per command), builds a typed form for any
//! command from its argument schema, checks what was typed against the schema BEFORE anything is sent
//! (and says why a value is refused, never clamping it), and turns a reply into readable lines.
//!
//! Field kinds come from the schema alone: an integer or number with its range, an enum as a choice,
//! a boolean as on / off / not given, a string (a path when the property is named so), an object id
//! picked from the project when a string property names a track, clip, channel or device target, and
//! a JSON editor for arrays, objects and properties with several or no types (the value is checked
//! against the schema recursively). Pure: no engine, no UI.

use serde_json::{Map, Value};

/// One JSON schema node, as the engine writes them (type, enum, minimum/maximum, items,
/// properties/required, description, format). A node with no `type` accepts any JSON value.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Schema {
    pub types: Vec<String>,
    pub choices: Vec<Value>,
    pub min: Option<f64>,
    pub max: Option<f64>,
    pub items: Option<Box<Schema>>,
    pub props: Vec<(String, Schema)>,
    pub required: Vec<String>,
    pub closed: bool,
    pub help: String,
    pub format: Option<String>,
}

impl Schema {
    pub fn parse(v: &Value) -> Schema {
        let types = match &v["type"] {
            Value::String(t) => vec![t.clone()],
            Value::Array(a) => a.iter().filter_map(|t| t.as_str().map(String::from)).collect(),
            _ => Vec::new(),
        };
        let props = v["properties"].as_object().map(|m| m.iter().map(|(k, s)| (k.clone(), Schema::parse(s))).collect()).unwrap_or_default();
        Schema {
            types,
            choices: v["enum"].as_array().cloned().unwrap_or_default(),
            min: v["minimum"].as_f64(),
            max: v["maximum"].as_f64(),
            items: v.get("items").map(|i| Box::new(Schema::parse(i))),
            props,
            required: v["required"].as_array().map(|a| a.iter().filter_map(|r| r.as_str().map(String::from)).collect()).unwrap_or_default(),
            closed: v["additionalProperties"] == Value::Bool(false),
            help: v["description"].as_str().unwrap_or("").to_string(),
            format: v["format"].as_str().map(String::from),
        }
    }
    fn allows(&self, t: &str) -> bool {
        self.types.is_empty() || self.types.iter().any(|x| x == t || (x == "number" && t == "integer"))
    }
    /// The types in words ("whole number", "text or list").
    pub fn type_words(&self) -> String {
        if self.types.is_empty() {
            return "any JSON value".into();
        }
        self.types.iter().map(|t| match t.as_str() {
            "integer" => "whole number",
            "number" => "number",
            "boolean" => "on or off",
            "string" => "text",
            "array" => "list",
            "object" => "object",
            "null" => "null",
            other => other,
        }).collect::<Vec<_>>().join(" or ")
    }
}

/// One engine command as `control.commands_list` describes it.
#[derive(Clone, Debug, PartialEq)]
pub struct CommandSpec {
    pub id: String,
    pub group: String,
    pub description: String,
    pub mutating: bool,
    pub requires: Vec<String>,
    pub args: Schema,
    pub result: Schema,
}

impl CommandSpec {
    pub fn parse(v: &Value) -> Option<CommandSpec> {
        let id = v["id"].as_str()?.to_string();
        let group = v["group"].as_str().map(String::from).unwrap_or_else(|| id.split('.').next().unwrap_or("").to_string());
        Some(CommandSpec {
            id,
            group,
            description: v["description"].as_str().unwrap_or("").to_string(),
            mutating: v["mutating"].as_bool().unwrap_or(false),
            requires: v["requires"].as_array().map(|a| a.iter().filter_map(|r| r.as_str().map(String::from)).collect()).unwrap_or_default(),
            args: Schema::parse(&v["args_schema"]),
            result: Schema::parse(&v["result_schema"]),
        })
    }
    /// "track.set_mute" as "Track: Set Mute".
    pub fn title(&self) -> String {
        title_of(&self.id)
    }
    /// The first sentence of the engine's description (menus and lists).
    pub fn summary(&self) -> String {
        let d = self.description.trim();
        let end = d.find(". ").map_or(d.len(), |i| i + 1);
        d[..end.min(d.len())].chars().take(160).collect()
    }
    /// What the engine declares the command needs, in words (empty when it needs nothing).
    pub fn requires_words(&self) -> String {
        self.requires.iter().map(|r| match r.as_str() {
            "display" => "a display (the engine's serve mode has none, so it answers that it requires one)".to_string(),
            "human" => "a person to confirm it in the engine's own window".to_string(),
            "device" => "a running audio device".to_string(),
            other => other.to_string(),
        }).collect::<Vec<_>>().join("; ")
    }
}

pub fn title_of(id: &str) -> String {
    let words = |s: &str| s.split('_').filter(|w| !w.is_empty()).map(|w| {
        let mut c = w.chars();
        c.next().map_or(String::new(), |f| f.to_uppercase().collect::<String>() + c.as_str())
    }).collect::<Vec<_>>().join(" ");
    match id.split_once('.') {
        Some((g, v)) => format!("{}: {}", words(g), words(v)),
        None => words(id),
    }
}

/// The engine's whole surface: every command, and the groups with their sizes (in the engine's order).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Catalog {
    pub commands: Vec<CommandSpec>,
    pub groups: Vec<(String, usize)>,
}

impl Catalog {
    pub fn parse(reply: &Value) -> Result<Catalog, String> {
        let list = reply["commands"].as_array().ok_or("control.commands_list answered without a 'commands' list")?;
        let mut commands: Vec<CommandSpec> = list.iter().filter_map(CommandSpec::parse).collect();
        commands.sort_by(|a, b| a.id.cmp(&b.id));
        let mut groups: Vec<(String, usize)> = Vec::new();
        for c in &commands {
            match groups.iter_mut().find(|g| g.0 == c.group) {
                Some(g) => g.1 += 1,
                None => groups.push((c.group.clone(), 1)),
            }
        }
        groups.sort();
        Ok(Catalog { commands, groups })
    }
    /// The catalogue back in the engine's reply shape (id, group, description, argument schemas with
    /// their types, ranges and enums), for panels that read enumerations from it (W2, W3): the one
    /// `control.commands_list` read a connection makes is shared, never read again per panel.
    pub fn to_value(&self) -> Value {
        fn node(s: &Schema) -> Value {
            let mut m = Map::new();
            match s.types.len() {
                0 => {}
                1 => {
                    m.insert("type".into(), Value::String(s.types[0].clone()));
                }
                _ => {
                    m.insert("type".into(), s.types.iter().map(|t| Value::String(t.clone())).collect());
                }
            }
            if !s.choices.is_empty() {
                m.insert("enum".into(), Value::Array(s.choices.clone()));
            }
            for (k, v) in [("minimum", s.min), ("maximum", s.max)] {
                if let Some(n) = v.and_then(serde_json::Number::from_f64) {
                    m.insert(k.into(), Value::Number(n));
                }
            }
            if let Some(i) = &s.items {
                m.insert("items".into(), node(i));
            }
            if !s.props.is_empty() {
                m.insert("properties".into(), Value::Object(s.props.iter().map(|(k, p)| (k.clone(), node(p))).collect()));
                m.insert("required".into(), s.required.iter().map(|r| Value::String(r.clone())).collect());
            }
            if !s.help.is_empty() {
                m.insert("description".into(), Value::String(s.help.clone()));
            }
            Value::Object(m)
        }
        let list: Vec<Value> = self.commands.iter().map(|c| serde_json::json!({"id": c.id, "group": c.group, "description": c.description, "mutating": c.mutating, "requires": c.requires, "args_schema": node(&c.args)})).collect();
        serde_json::json!({"commands": list, "count": self.commands.len()})
    }
    pub fn get(&self, id: &str) -> Option<&CommandSpec> {
        self.commands.binary_search_by(|c| c.id.as_str().cmp(id)).ok().map(|i| &self.commands[i])
    }
    pub fn in_group<'a>(&'a self, group: &'a str) -> impl Iterator<Item = &'a CommandSpec> + 'a {
        self.commands.iter().filter(move |c| c.group == group)
    }
    /// Commands whose id, title or description hold every word of `query` (ids first).
    pub fn search(&self, query: &str) -> Vec<&CommandSpec> {
        let words: Vec<String> = query.split_whitespace().map(str::to_lowercase).collect();
        if words.is_empty() {
            return Vec::new();
        }
        let mut hits: Vec<(u8, &CommandSpec)> = self.commands.iter().filter_map(|c| {
            let id = c.id.to_lowercase();
            let hay = format!("{id} {} {}", c.title().to_lowercase(), c.description.to_lowercase());
            words.iter().all(|w| hay.contains(w)).then(|| (if words.iter().all(|w| id.contains(w)) { 0 } else { 1 }, c))
        }).collect();
        hits.sort_by(|a, b| a.0.cmp(&b.0).then(a.1.id.cmp(&b.1.id)));
        hits.into_iter().map(|h| h.1).collect()
    }
}

/// What an id field picks from: the project's objects as the store holds them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum IdKind {
    Track,
    Clip,
    Channel,
    /// A device chain's target: a track or a mixer channel.
    Target,
}

#[derive(Clone, Debug, PartialEq)]
pub enum FieldKind {
    Integer { min: Option<f64>, max: Option<f64> },
    Number { min: Option<f64>, max: Option<f64> },
    Bool,
    Choice(Vec<String>),
    Text,
    Path,
    Id(IdKind),
    /// Typed as JSON and checked against the schema (arrays, objects, several or no types).
    Json,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Field {
    pub name: String,
    pub kind: FieldKind,
    pub required: bool,
    pub schema: Schema,
}

impl Field {
    /// The field's rule in words, for its help line and the refusal sentences.
    pub fn rule(&self) -> String {
        let range = |min: Option<f64>, max: Option<f64>| match (min, max) {
            (Some(a), Some(b)) => format!(" from {} to {}", num(a), num(b)),
            (Some(a), None) => format!(", at least {}", num(a)),
            (None, Some(b)) => format!(", at most {}", num(b)),
            _ => String::new(),
        };
        let what = match &self.kind {
            FieldKind::Integer { min, max } => format!("a whole number{}", range(*min, *max)),
            FieldKind::Number { min, max } => format!("a number{}", range(*min, *max)),
            FieldKind::Bool => "on or off".into(),
            FieldKind::Choice(c) => format!("one of: {}", c.join(", ")),
            FieldKind::Text => "text".into(),
            FieldKind::Path => "a file or folder path".into(),
            FieldKind::Id(k) => format!("a {} id from the project", id_words(*k)),
            FieldKind::Json => format!("JSON ({})", self.schema.type_words()),
        };
        let need = if self.required { "required" } else { "optional: leave empty to let the engine decide" };
        let help = if self.schema.help.is_empty() { String::new() } else { format!(". {}", self.schema.help) };
        format!("{what}; {need}{help}")
    }
}

pub fn id_words(k: IdKind) -> &'static str {
    match k {
        IdKind::Track => "track",
        IdKind::Clip => "clip",
        IdKind::Channel => "mixer channel",
        IdKind::Target => "track or channel",
    }
}

fn num(v: f64) -> String {
    if v.fract() == 0.0 && v.abs() < 1e15 { format!("{}", v as i64) } else { format!("{v}") }
}

/// The field kind a property's schema asks for.
pub fn field_kind(name: &str, s: &Schema) -> FieldKind {
    if s.types.len() != 1 {
        return FieldKind::Json;
    }
    match s.types[0].as_str() {
        "integer" => FieldKind::Integer { min: s.min, max: s.max },
        "number" => FieldKind::Number { min: s.min, max: s.max },
        "boolean" => FieldKind::Bool,
        "string" if !s.choices.is_empty() => FieldKind::Choice(s.choices.iter().map(|c| c.as_str().map_or_else(|| c.to_string(), String::from)).collect()),
        "string" => match name {
            "track" => FieldKind::Id(IdKind::Track),
            "clip" => FieldKind::Id(IdKind::Clip),
            "channel" => FieldKind::Id(IdKind::Channel),
            "target" => FieldKind::Id(IdKind::Target),
            n if n == "path" || n == "dir" || n == "file" || n == "out" || n.ends_with("_path") || n.ends_with("_dir") => FieldKind::Path,
            _ => FieldKind::Text,
        },
        _ => FieldKind::Json,
    }
}

/// The form for a command: one field per argument, required ones first, in the schema's order.
pub fn form(spec: &CommandSpec) -> Vec<Field> {
    let mut out: Vec<Field> = spec.args.props.iter().map(|(name, s)| Field { name: name.clone(), kind: field_kind(name, s), required: spec.args.required.contains(name), schema: s.clone() }).collect();
    out.sort_by_key(|f| !f.required);
    out
}

/// One field's typed text as a JSON value (`None`: left empty). `Err` says why it is refused.
pub fn parse_field(f: &Field, text: &str) -> Result<Option<Value>, String> {
    let t = text.trim();
    if t.is_empty() {
        return if f.required { Err(format!("{} is required ({})", f.name, f.rule())) } else { Ok(None) };
    }
    let v = match &f.kind {
        FieldKind::Integer { .. } => {
            let n: f64 = t.parse().map_err(|_| format!("{}: \"{t}\" is not a number; it takes {}", f.name, f.rule()))?;
            if n.fract() != 0.0 {
                return Err(format!("{}: {t} is not a whole number; it takes {}", f.name, f.rule()));
            }
            Value::from(n as i64)
        }
        FieldKind::Number { .. } => {
            let n: f64 = t.parse().map_err(|_| format!("{}: \"{t}\" is not a number; it takes {}", f.name, f.rule()))?;
            serde_json::Number::from_f64(n).map(Value::Number).ok_or(format!("{}: {t} is not a finite number", f.name))?
        }
        FieldKind::Bool => match t {
            "true" | "on" | "yes" | "1" => Value::Bool(true),
            "false" | "off" | "no" | "0" => Value::Bool(false),
            _ => return Err(format!("{}: \"{t}\" is not on or off", f.name)),
        },
        FieldKind::Choice(_) | FieldKind::Text | FieldKind::Path | FieldKind::Id(_) => Value::String(t.to_string()),
        FieldKind::Json => match serde_json::from_str::<Value>(t) {
            Ok(v) => v,
            Err(_) if f.schema.allows("string") => Value::String(t.to_string()),
            Err(e) => return Err(format!("{}: not valid JSON ({e}); it takes {}", f.name, f.rule())),
        },
    };
    check(&f.schema, &v, &f.name)?;
    Ok(Some(v))
}

/// Check a value against a schema node, recursively. `Err` names the place and the rule.
pub fn check(s: &Schema, v: &Value, at: &str) -> Result<(), String> {
    let kind = match v {
        Value::Null => "null",
        Value::Bool(_) => "boolean",
        Value::Number(n) if n.is_i64() || n.is_u64() || n.as_f64().is_some_and(|f| f.fract() == 0.0) => "integer",
        Value::Number(_) => "number",
        Value::String(_) => "string",
        Value::Array(_) => "array",
        Value::Object(_) => "object",
    };
    if !s.allows(kind) {
        return Err(format!("{at}: expected {}, got {}", s.type_words(), kind));
    }
    if !s.choices.is_empty() && !s.choices.contains(v) {
        return Err(format!("{at}: {v} is not one of {}", s.choices.iter().map(Value::to_string).collect::<Vec<_>>().join(", ")));
    }
    if let Some(n) = v.as_f64() {
        if s.min.is_some_and(|m| n < m) || s.max.is_some_and(|m| n > m) {
            return Err(format!("{at}: {} is outside {}..{} (refused, not clamped)", num(n), s.min.map_or("-".into(), num), s.max.map_or("-".into(), num)));
        }
    }
    match v {
        Value::Array(items) => {
            if let Some(is) = &s.items {
                for (i, x) in items.iter().enumerate() {
                    check(is, x, &format!("{at}[{i}]"))?;
                }
            }
        }
        Value::Object(m) => check_object(s, m, at)?,
        _ => {}
    }
    Ok(())
}

fn check_object(s: &Schema, m: &Map<String, Value>, at: &str) -> Result<(), String> {
    for r in &s.required {
        if !m.contains_key(r) {
            return Err(format!("{at}: missing required property '{r}'"));
        }
    }
    for (k, x) in m {
        match s.props.iter().find(|p| p.0 == *k) {
            Some((_, ps)) => check(ps, x, &format!("{at}.{k}"))?,
            None if s.closed && !s.props.is_empty() => return Err(format!("{at}: '{k}' is not a property it takes")),
            None => {}
        }
    }
    Ok(())
}

/// The arguments object for a filled form, or every field's refusal (field index, sentence).
pub fn build_args(fields: &[Field], texts: &[String]) -> Result<Value, Vec<(usize, String)>> {
    let mut args = Map::new();
    let mut errs = Vec::new();
    for (i, f) in fields.iter().enumerate() {
        match parse_field(f, texts.get(i).map_or("", String::as_str)) {
            Ok(Some(v)) => {
                args.insert(f.name.clone(), v);
            }
            Ok(None) => {}
            Err(e) => errs.push((i, e)),
        }
    }
    if errs.is_empty() { Ok(Value::Object(args)) } else { Err(errs) }
}

/// A reply as readable lines, `key: value` with nesting indented; at most `max` lines (the rest counted).
pub fn reply_lines(v: &Value, max: usize) -> Vec<String> {
    let mut out = Vec::new();
    lines(v, 0, None, &mut out, max + 1);
    if out.len() > max {
        out.truncate(max);
        out.push("... (more: the full reply is in the protocol log)".into());
    }
    out
}

fn lines(v: &Value, depth: usize, key: Option<&str>, out: &mut Vec<String>, cap: usize) {
    if out.len() >= cap {
        return;
    }
    let pad = "  ".repeat(depth);
    let head = key.map_or(String::new(), |k| format!("{k}: "));
    match v {
        Value::Object(m) if m.is_empty() => out.push(format!("{pad}{head}(nothing)")),
        Value::Object(m) => {
            if key.is_some() {
                out.push(format!("{pad}{}", head.trim_end()));
            }
            for (k, x) in m {
                lines(x, depth + usize::from(key.is_some()), Some(k), out, cap);
            }
        }
        Value::Array(a) if a.is_empty() => out.push(format!("{pad}{head}(none)")),
        Value::Array(a) if a.iter().all(|x| !x.is_object() && !x.is_array()) => {
            out.push(format!("{pad}{head}{}", a.iter().map(scalar).collect::<Vec<_>>().join(", ")));
        }
        Value::Array(a) => {
            out.push(format!("{pad}{head}{} item(s)", a.len()));
            for (i, x) in a.iter().enumerate() {
                lines(x, depth + 1, Some(&format!("{}", i + 1)), out, cap);
            }
        }
        x => out.push(format!("{pad}{head}{}", scalar(x))),
    }
}

fn scalar(v: &Value) -> String {
    match v {
        Value::String(s) => s.clone(),
        Value::Bool(true) => "yes".into(),
        Value::Bool(false) => "no".into(),
        x => x.to_string(),
    }
}

/// A refusal in words: the engine's kind and reason, said as the engine said them.
pub fn refusal(kind: &str, message: &str) -> String {
    let what = match kind {
        "invalid_args" => "the arguments were refused",
        "not_found" => "not found",
        "refused" => "refused",
        "requires" => "this engine cannot do it",
        "irreversible" => "cannot be undone",
        "busy" => "the engine is busy",
        "" => "failed",
        k => k,
    };
    format!("{what}: {message} ({kind})")
}
