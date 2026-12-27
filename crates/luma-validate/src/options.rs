//! What an option of luma.json may hold (docs/modding/reference/luma-json.md): its kinds, the text a value of it has
//! (as `mods.option` reads it) and the rules of `enabled_when` and `visible_when`. The manifest's check, pack.json's
//! check and LumaLink take them from here; the game's reader is held to the same table of cases
//! (tests/data/option-values.tsv).

use crate::json::{Kind, Value};

/// Every kind, the last three from format 1.2.
pub const KINDS: [&str; 8] = ["choice", "number", "toggle", "text", "key", "color", "mii", "button"];
/// The kinds format 1.2 adds.
pub const KINDS_1_2: [&str; 3] = ["color", "mii", "button"];
/// The comparisons of a rule; one of them beside "option".
pub const COMPARISONS: [&str; 4] = ["equals", "not_equals", "not_empty", "in"];
/// Rules inside rules, and rules in one "all" or "any".
pub const MAX_RULE_DEPTH: usize = 4;
pub const MAX_RULES: usize = 16;

/// A colour as the game keeps it (#RRGGBB, or #RRGGBBAA with `alpha`), in capitals; None for anything else.
pub fn color_value(text: &str, alpha: bool) -> Option<String> {
    let digits = text.strip_prefix('#')?;
    let ok = digits.len() == if alpha { 8 } else { 6 } && digits.bytes().all(|b| b.is_ascii_hexdigit());
    ok.then(|| text.to_ascii_uppercase())
}

/// A Mii's ID: "" (no Mii) or its create ID as 16 lower-case hex digits.
pub fn mii_value(text: &str) -> Option<String> {
    let ok = text.is_empty() || (text.len() == 16 && text.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)));
    ok.then(|| text.to_string())
}

/// A number on the option's range and steps, as the shortest decimal.
pub fn number_text(option: &Value, n: f64) -> Option<String> {
    let (min, max) = (option.get("min")?.as_f64()?, option.get("max")?.as_f64()?);
    if !n.is_finite() || !(min..=max).contains(&n) {
        return None;
    }
    if let Some(step) = option.get("step").and_then(Value::as_f64).filter(|s| *s > 0.0) {
        let steps = (n - min) / step;
        if (steps - steps.round()).abs() > 1e-6 {
            return None;
        }
    }
    Some(if n == 0.0 { "0".to_string() } else { format!("{n}") })
}

/// `text` as a value of `option` (its object in luma.json), in the form `mods.option` reads it; None when the option
/// does not take it. A button has no value, and a key option's is the player's binding.
pub fn value_of_text(option: &Value, text: &str) -> Option<String> {
    let alpha = option.get("alpha").and_then(Value::as_bool) == Some(true);
    match option.get("kind")?.as_str()? {
        "toggle" => matches!(text, "0" | "1").then(|| text.to_string()),
        "choice" => option.get("values")?.items().iter().any(|v| v.as_str() == Some(text)).then(|| text.to_string()),
        "number" => {
            let plain = !text.is_empty() && text.bytes().all(|b| b.is_ascii_digit() || b"-.eE+".contains(&b)) && !text.starts_with('+');
            number_text(option, text.parse::<f64>().ok().filter(|_| plain)?)
        }
        "text" => {
            let max = option.get("max_length").and_then(Value::as_i64).unwrap_or(256).clamp(0, 256) as usize;
            (text.chars().count() <= max && !text.chars().any(char::is_control)).then(|| text.to_string())
        }
        "color" => color_value(text, alpha),
        "mii" => mii_value(text),
        _ => None,
    }
}

/// A JSON value as luma.json and pack.json write an option's (a toggle true or false, a number a number, the rest
/// text), in the form `mods.option` reads it.
pub fn value_of_json(option: &Value, value: &Value) -> Option<String> {
    match (option.get("kind")?.as_str()?, &value.kind) {
        ("toggle", Kind::Bool(b)) => Some(if *b { "1" } else { "0" }.to_string()),
        ("toggle", _) => None,
        ("number", Kind::Number(n, _)) => number_text(option, *n),
        ("number", _) => None,
        (_, Kind::String(s)) => value_of_text(option, s),
        _ => None,
    }
}
