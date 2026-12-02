//! W15: the typed fields of the mixer and device panels this lane added (`w15_fields.rs` hands them on).

use serde_json::Value;

/// The command a submitted field asks for, or why it is refused.
pub fn field_act(kind: &str, _parts: &[&str], _text: &str) -> Result<(&'static str, Value, &'static str), String> {
    Err(format!("no desk field {kind}"))
}
