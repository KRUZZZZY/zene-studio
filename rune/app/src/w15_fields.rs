//! W15: the typed values the Qt device dialogs ask for and the earlier panels only stepped or fixed
//! (`ClipEffectsDialog.cpp:64`: a clip effect's parameter typed into a number box;
//! `EffectDeviceMenu.cpp:128`: "Randomise by..." asks the amount; `:236`: "Blend A and B..." asks
//! the amount). Each is one desk field (`desk_edit.rs` hands the keys it does not know to
//! `field_act` here): the text is checked against the range the engine documents and refused with
//! the reason, never clamped, then sent as the one command its field names. The engine itself
//! clamps a randomise or blend amount outside 0..1 without saying so (measured), which is why the
//! check is made here.

use serde_json::{Value, json};

use crate::desk::parse_in;

/// A typed amount: `0.25`, or a percentage `25%`; 0..1, refused outside it.
pub fn amount(text: &str, what: &str) -> Result<f64, String> {
    let t = text.trim();
    match t.strip_suffix('%') {
        Some(p) => parse_in(p, what, 0.0, 100.0).map(|v| v / 100.0).map_err(|e| format!("{e} (as a percentage)")),
        None => parse_in(t, what, 0.0, 1.0),
    }
}

/// The field key of a device parameter typed into (`lo..hi` is the engine's range of it).
pub fn param_key(target: &str, plugin: &str, index: i64, lo: f64, hi: f64) -> String {
    format!("pval:{target}:{plugin}:{index}:{lo}:{hi}")
}

/// The command a submitted W15 field asks for: (command, arguments, label), or why it is refused.
pub fn field_act(key: &str, text: &str) -> Result<(&'static str, Value, &'static str), String> {
    let parts: Vec<&str> = key.split(':').collect();
    let arg = |i: usize| parts.get(i).copied().unwrap_or("").to_string();
    let num = |i: usize, d: f64| parts.get(i).and_then(|x| x.parse::<f64>().ok()).unwrap_or(d);
    Ok(match parts[0] {
        "pval" => {
            let v = parse_in(text, "the parameter", num(4, 0.0), num(5, 1.0))?;
            ("plugin.param_set", json!({"target": arg(1), "plugin": arg(2), "index": arg(3).parse::<i64>().unwrap_or(0), "value": v}), "Device Parameter")
        }
        "rand" => ("plugin.randomise", json!({"target": arg(1), "plugin": arg(2), "amount": amount(text, "the amount to randomise by")?}), "Randomise Device"),
        "blend" => ("plugin.blend", json!({"target": arg(1), "plugin": arg(2), "amount": amount(text, "the blend between A and B")?}), "Blend A and B"),
        k => return crate::w15_more::field_act(k, &parts, text),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn typed_device_values_are_one_command_or_refused_never_clamped() {
        let (c, a, _) = field_act(&param_key("clip-3", "fx-9", 5, 0.0, 200.0), "33.25").unwrap();
        assert_eq!((c, &a), ("plugin.param_set", &json!({"target": "clip-3", "plugin": "fx-9", "index": 5, "value": 33.25})));
        assert!(field_act(&param_key("clip-3", "fx-9", 5, 0.0, 200.0), "250").unwrap_err().contains("outside 0..200"));
        assert!(field_act("pval:clip-3:fx-9:5:0:200", "loud").unwrap_err().contains("not a number"));
        assert_eq!(field_act("rand:ch-1:fx-2", "0.4").unwrap().1["amount"], 0.4);
        assert_eq!(field_act("rand:ch-1:fx-2", "40%").unwrap().1["amount"], 0.4);
        assert!(field_act("rand:ch-1:fx-2", "1.5").unwrap_err().contains("outside 0..1"), "the engine would clamp it silently");
        assert!(field_act("blend:ch-1:fx-2", "150%").unwrap_err().contains("percentage"));
        assert_eq!(field_act("blend:ch-1:fx-2", "0").unwrap().0, "plugin.blend");
        assert!(field_act("nothing", "1").is_err());
    }
}
