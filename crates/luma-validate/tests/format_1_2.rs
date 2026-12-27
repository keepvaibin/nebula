//! Format 1.2 of luma.json: sections, help lines, rules, the color, mii and button kinds, the slider and unit of a
//! number, a choice's pictures and preview; all of it L222 under 1.0 and 1.1.

use luma_validate::{json, message, options, validate, Input, Report, Source};

mod common;
use common::*;

const V12: (&str, &str) = ("format", r#""1.2""#);
const V11: (&str, &str) = ("format", r#""1.1""#);

fn check(format: (&str, &str), extra: &[(&str, &str)], files: &[E]) -> Report {
    let mut all = vec![format];
    all.extend_from_slice(extra);
    let bytes = luma(&all, files);
    validate(&Input { source: Source::Bytes(&bytes, "test.luma"), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None })
}

fn codes(r: &Report) -> Vec<u16> {
    r.findings.iter().map(|f| f.code).collect()
}

fn says(r: &Report) -> Vec<String> {
    r.findings.iter().map(|f| message(f, "UsEnglish")).collect()
}

fn png() -> Vec<u8> {
    let mut v = b"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR".to_vec();
    v.extend_from_slice(&64u32.to_be_bytes());
    v.extend_from_slice(&64u32.to_be_bytes());
    v.extend_from_slice(&[8, 6, 0, 0, 0]);
    v.extend_from_slice(&[0; 4]);
    v.extend_from_slice(b"\0\0\0\x02IDAT\x78\x9c\0\0\0\0");
    v.extend_from_slice(b"\0\0\0\0IEND\xae\x42\x60\x82");
    v
}

const EVERY: &str = r##"[
  {"key": "who", "kind": "mii", "name": "Mii", "default": "", "section": "Character", "help": "Whose face."},
  {"key": "body", "kind": "choice", "name": "Body", "default": "small", "section": "Character", "values": ["small", "tall"],
   "value_names": {"small": "Small", "tall": "Tall"}, "value_images": {"small": "media/small.png", "tall": "media/tall.png"},
   "preview": {"kind": "mii_body", "mii_option": "who"}},
  {"key": "match", "kind": "button", "name": "Match the Mii's color", "enabled_when": {"option": "who", "not_empty": true},
   "disabled_reason": "Choose a Mii first."},
  {"key": "shirt", "kind": "color", "name": "Shirt", "default": "#3060C0", "section": "Colors"},
  {"key": "glow", "kind": "color", "name": "Glow", "default": "#FFFFFF80", "alpha": true, "section": "Colors",
   "visible_when": {"all": [{"option": "body", "in": ["tall"]}, {"any": [{"option": "shirt", "not_equals": "#000000"}, {"option": "size", "equals": 2}]}]}},
  {"key": "size", "kind": "number", "name": "Size", "default": 1, "min": 0.5, "max": 2, "step": 0.5, "display": "slider", "unit": "x",
   "visible_when": {"option": "big", "equals": true}},
  {"key": "big", "kind": "toggle", "name": "Big", "default": false}
]"##;

#[test]
fn a_full_1_2_manifest_passes_with_nothing_to_say() {
    let text = r#"{"EuFrench": {"sections": {"Character": "Personnage", "Colors": "Couleurs"},
        "options": {"who": {"name": "Mii", "help": "Le visage."}, "match": {"disabled_reason": "Choisissez un Mii."}}}}"#;
    let r = check(V12, &[("options", EVERY), ("text", text)], &[file("media/small.png", &png()), file("media/tall.png", &png())]);
    assert!(r.passed() && r.findings.is_empty(), "{:?}", says(&r));
}

#[test]
fn what_1_2_adds_is_l222_under_1_0_and_1_1() {
    for (option, files) in [
        (r#""section": "S""#, vec![]),
        (r#""help": "H""#, vec![]),
        (r#""enabled_when": {"option": "other", "equals": "a"}"#, vec![]),
        (r#""visible_when": {"option": "other", "equals": "a"}"#, vec![]),
    ] {
        let options = format!(
            r#"[{{"key": "other", "kind": "choice", "name": "O", "default": "a", "values": ["a", "z"], "value_names": {{"a": "A", "z": "Z"}}}},
                {{"key": "o", "kind": "toggle", "name": "T", "default": false, {option}}}]"#
        );
        for format in [V11, ("format", r#""1.0""#)] {
            let r = check(format, &[("options", &options)], &files);
            assert!(codes(&r).contains(&222), "{option} under {}: {:?}", format.1, says(&r));
            assert!(says(&r).iter().any(|s| s.contains(r#"write "format": "1.2""#)), "{:?}", says(&r));
        }
        let r = check(V12, &[("options", &options)], &files);
        assert!(r.passed() && r.findings.is_empty(), "{option}: {:?}", says(&r));
    }
    for option in [
        r##"{"key": "o", "kind": "color", "name": "N", "default": "#000000"}"##,
        r#"{"key": "o", "kind": "mii", "name": "N", "default": ""}"#,
        r#"{"key": "o", "kind": "button", "name": "N"}"#,
        r#"{"key": "o", "kind": "number", "name": "N", "default": 1, "min": 0, "max": 2, "step": 1, "display": "slider"}"#,
        r#"{"key": "o", "kind": "number", "name": "N", "default": 1, "min": 0, "max": 2, "step": 1, "unit": "%"}"#,
    ] {
        let list = format!("[{option}]");
        let r = check(V11, &[("options", &list)], &[]);
        assert!(codes(&r).contains(&222), "{option}: {:?}", says(&r));
        let r = check(V12, &[("options", &list)], &[]);
        assert!(r.passed() && r.findings.is_empty(), "{option}: {:?}", says(&r));
    }
    let r = check(V11, &[("text", r#"{"EuFrench": {"sections": {"S": "T"}}}"#)], &[]);
    assert!(codes(&r).contains(&222), "{:?}", says(&r));
    // A 1.1 key keeps naming 1.1.
    let r = check(("format", r#""1.0""#), &[("tags", r#"["hd"]"#)], &[]);
    assert!(says(&r).iter().any(|s| s.contains(r#"write "format": "1.1""#)), "{:?}", says(&r));
}

#[test]
fn a_bad_1_2_option_is_refused() {
    // (the option under test, the code, a part of the message)
    let others = r##"{"key": "m", "kind": "mii", "name": "M", "default": ""},
        {"key": "b", "kind": "button", "name": "B"},
        {"key": "c", "kind": "color", "name": "C", "default": "#000000"},
        {"key": "h", "kind": "choice", "name": "H", "default": "a", "values": ["a"], "value_names": {"a": "A"}}"##;
    let toggle = |rest: &str| format!(r#"{{"key": "o", "kind": "toggle", "name": "T", "default": false, {rest}}}"#);
    for (option, code, part) in [
        (r#"{"key": "o", "kind": "color", "name": "N", "default": "red"}"#.to_string(), 210, "#RRGGBB"),
        (r##"{"key": "o", "kind": "color", "name": "N", "default": "#000000", "alpha": true}"##.to_string(), 210, "#RRGGBBAA"),
        (r#"{"key": "o", "kind": "color", "name": "N"}"#.to_string(), 203, "default"),
        (r#"{"key": "o", "kind": "mii", "name": "N", "default": "0123456789abcdef"}"#.to_string(), 210, "no Mii"),
        (r#"{"key": "o", "kind": "button", "name": "N", "default": ""}"#.to_string(), 202, "default"),
        (r#"{"key": "o", "kind": "number", "name": "N", "default": 1, "min": 0, "max": 2, "step": 1, "display": "dial"}"#.to_string(), 204, "slider"),
        (r##"{"key": "o", "kind": "color", "name": "N", "default": "#000000", "unit": "x"}"##.to_string(), 202, "unit"),
        (toggle(r#""disabled_reason": "No""#), 210, "enabled_when"),
        (toggle(r#""enabled_when": {"option": "nothing", "equals": 1}"#), 210, "not an option"),
        (toggle(r#""enabled_when": {"option": "o", "equals": true}"#), 210, "itself"),
        (toggle(r#""enabled_when": {"option": "b", "equals": 1}"#), 210, "no value to compare"),
        (toggle(r#""enabled_when": {"option": "h", "equals": "q"}"#), 210, "never holds"),
        (toggle(r#""enabled_when": {"option": "h", "not_empty": true}"#), 210, "never holds"),
        (toggle(r#""enabled_when": {"option": "c", "equals": "red"}"#), 210, "never holds"),
        (toggle(r#""enabled_when": {"option": "h", "in": []}"#), 210, "never holds"),
        (toggle(r#""enabled_when": {"option": "h", "equals": "a", "not_equals": "a"}"#), 210, "at most 4 deep"),
        (toggle(r#""visible_when": {"all": []}"#), 210, "at most 4 deep"),
        (toggle(r#""visible_when": {"all": [{"any": [{"all": [{"any": [{"option": "h", "equals": "a"}]}]}]}]}"#), 210, "at most 4 deep"),
    ] {
        let list = format!("[{others}, {option}]");
        let r = check(V12, &[("options", &list)], &[]);
        assert!(!r.passed(), "{option}");
        assert!(r.findings.iter().any(|f| f.code == code && message(f, "UsEnglish").contains(part)), "{option}: {code} {part}: {:?}", says(&r));
    }
    // A circle, said once.
    let circle = r#"[{"key": "a", "kind": "toggle", "name": "A", "default": false, "enabled_when": {"option": "b", "equals": true}},
        {"key": "b", "kind": "toggle", "name": "B", "default": false, "visible_when": {"option": "c", "equals": true}},
        {"key": "c", "kind": "toggle", "name": "C", "default": false, "enabled_when": {"option": "a", "equals": true}}]"#;
    let r = check(V12, &[("options", circle)], &[]);
    assert_eq!(says(&r).iter().filter(|s| s.contains("circle")).count(), 1, "{:?}", says(&r));
    // A choice's pictures: of its values, present, and in media/.
    for (images, code) in [(r#"{"z": "media/a.png"}"#, 210), (r#"{"a": "media/none.png"}"#, 209), (r#"{"a": "a.png"}"#, 209)] {
        let list = format!(r#"[{{"key": "h", "kind": "choice", "name": "H", "default": "a", "values": ["a"], "value_names": {{"a": "A"}}, "value_images": {images}}}]"#);
        let r = check(V12, &[("options", &list)], &[file("media/a.png", &png())]);
        assert!(codes(&r).contains(&code), "{images}: {code}: {:?}", says(&r));
    }
    // A preview's mii option has to be one.
    let list = r#"[{"key": "t", "kind": "toggle", "name": "T", "default": false},
        {"key": "h", "kind": "choice", "name": "H", "default": "a", "values": ["a"], "value_names": {"a": "A"}, "preview": {"kind": "mii_body", "mii_option": "t"}}]"#;
    let r = check(V12, &[("options", list)], &[]);
    assert!(says(&r).iter().any(|s| s.contains("not a mii option")), "{:?}", says(&r));
    // A layer is not chosen by a color, mii or button option.
    for option in [r##"{"key": "o", "kind": "color", "name": "N", "default": "#000000"}"##, r#"{"key": "o", "kind": "button", "name": "N"}"#] {
        let list = format!("[{option}]");
        let r = check(
            V12,
            &[("options", &list), ("layers", r#"[{"name": "base", "when": {"option": {"o": "1"}}}]"#)],
            &[file("layers/base/textures/a.png", &png())],
        );
        assert!(codes(&r).contains(&301), "{option}: {:?}", says(&r));
    }
}

#[test]
fn every_value_of_the_table_is_kept_as_it_says() {
    let table = include_str!("data/option-values.tsv");
    let mut rows = 0;
    for line in table.lines().filter(|l| !l.starts_with('#')) {
        let columns: Vec<&str> = line.split('\t').collect();
        let [option, value, stored] = columns[..] else { panic!("{line}") };
        let option = json::parse(option.as_bytes()).expect(line);
        let value = json::parse(value.as_bytes()).expect(line);
        let stored = (stored != "refused").then(|| json::parse(stored.as_bytes()).expect(line).as_str().expect(line).to_string());
        assert_eq!(options::value_of_text(&option, value.as_str().expect(line)), stored, "{line}");
        rows += 1;
    }
    assert!(rows > 40, "{rows}");
}
