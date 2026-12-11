//! `.lumas` modpacks (CONTRACT-M1-M2 6): a good pack passes with its members checked, and each pack rule (L900-L912)
//! has a broken pack that gives it, with its message filled in all 14 languages.

use luma_validate::pack::{validate_pack, PackInput, PackReport};
use luma_validate::semver::Version;
use luma_validate::{message, Game, Source, Tier};
use sha2::{Digest, Sha256};

mod common;
use common::*;

fn sha(data: &[u8]) -> String {
    Sha256::digest(data).iter().map(|b| format!("{b:02x}")).collect()
}

/// A member `.luma`: the base manifest with `id`, `version` and more keys.
fn member(id: &str, version: &str, over: &[(&str, &str)], more: &[E]) -> Vec<u8> {
    let id_json = format!("\"{id}\"");
    let version_json = format!("\"{version}\"");
    let mut keys = vec![("id", id_json.as_str()), ("version", version_json.as_str())];
    keys.extend_from_slice(over);
    luma(&keys, more)
}

struct Entry {
    id: &'static str,
    version: &'static str,
    bytes: Vec<u8>,
    required: bool,
    on: bool,
}

fn entry(id: &'static str, bytes: Vec<u8>) -> Entry {
    Entry { id, version: "1.0.0", bytes, required: true, on: true }
}

/// A pack of `members` (each stored at mods/<id>.luma with its true sha256), pack.json first, with `extra` keys.
fn pack(members: &[Entry], extra: &str, more: &[E]) -> Vec<u8> {
    let list: Vec<String> = members
        .iter()
        .map(|m| {
            format!(
                r#"{{"id": "{}", "version": "{}", "file": "mods/{}.luma", "sha256": "{}", "required": {}, "enabled_by_default": {}}}"#,
                m.id,
                m.version,
                m.id,
                sha(&m.bytes),
                m.required,
                m.on
            )
        })
        .collect();
    let json = format!(
        r#"{{"format": "1.0", "id": "test.pack", "version": "1.0.0", "name": "Test Pack", "summary": "A pack made to test.", "authors": ["G"], "game": {{"id": "RMG"}}, "mods": [{}]{extra}}}"#,
        list.join(", ")
    );
    let mut entries = vec![file("pack.json", json.as_bytes())];
    entries.extend(members.iter().map(|m| file(&format!("mods/{}.luma", m.id), &m.bytes)));
    entries.extend_from_slice(more);
    zip(&entries)
}

fn check(bytes: &[u8]) -> PackReport {
    validate_pack(&PackInput { source: Source::Bytes(bytes, "test.lumas"), game: None, installed: &[], platforms: &["windows-x64"] })
}

fn codes(r: &PackReport) -> Vec<u16> {
    r.findings.iter().map(|f| f.code).collect()
}

fn says(r: &PackReport) -> Vec<String> {
    r.findings.iter().map(|f| format!("{} {}", f.file, message(f, "UsEnglish"))).collect()
}

fn options(key: &str, kind: &str, extra: &str, default: &str) -> String {
    format!(r#"[{{"key": "{key}", "kind": "{kind}", "name": "Opt"{extra}, "default": {default}}}]"#)
}

#[test]
fn a_good_pack_passes_and_reports_its_members() {
    let hard = member("hard.mode", "1.1.0", &[("options", &options("hp", "number", r#", "min": 1, "max": 6, "step": 1"#, "3"))], &[]);
    let tex = member("hd.tex", "1.0.0", &[("layers", r#"[{"name": "base"}]"#)], &[file("layers/base/textures/a.png", b"\x89PNG\r\n\x1a\n")]);
    let r = check(&pack(
        &[entry("hd.tex", tex), Entry { id: "hard.mode", version: "1.1.0", bytes: hard, required: false, on: false }],
        r#", "saves": "own", "options": {"hard.mode": {"hp": 1}}"#,
        &[],
    ));
    assert!(r.passed(), "{:?}", says(&r));
    assert!(r.findings.is_empty(), "{:?}", says(&r));
    assert_eq!(r.id.as_deref(), Some("test.pack"));
    assert!(r.saves_own);
    assert_eq!(r.members.len(), 2);
    assert!(r.members.iter().all(|m| m.report.as_ref().is_some_and(|x| x.passed())));
    assert_eq!(r.tier, Tier::Assets);
    assert_eq!(r.options["hard.mode"]["hp"], "1");
    // The same input, the same report.
    assert_eq!(codes(&check(&pack(&[entry("a.mod", member("a.mod", "1.0.0", &[], &[]))], "", &[]))), Vec::<u16>::new());
}

#[test]
fn every_pack_rule_has_a_broken_pack() {
    let plain = |id: &'static str| entry(id, member(id, "1.0.0", &[], &[]));
    let good = pack(&[plain("a.mod")], "", &[]);
    // pack.json not first: rebuild with mods/ before it.
    let a = member("a.mod", "1.0.0", &[], &[]);
    let json = String::from_utf8(zip_entry(&good, "pack.json")).unwrap();
    let not_first = zip(&[file("mods/a.mod.luma", &a), file("pack.json", json.as_bytes())]);
    let deflate = zip(&[file("pack.json", json.as_bytes()), deflated("mods/a.mod.luma", &a)]);
    let wrong_sha = String::from_utf8(json.clone().into_bytes()).unwrap().replace(&sha(&a), &"0".repeat(64));
    let needs_off = Entry { id: "lib.mod", version: "1.0.0", bytes: member("lib.mod", "1.0.0", &[], &[]), required: false, on: false };
    let needer = entry("b.mod", member("b.mod", "1.0.0", &[("needs", r#"[{"id": "lib.mod", "version": ">=1.0.0"}]"#)], &[]));
    let conflicter = entry("c.mod", member("c.mod", "1.0.0", &[("conflicts", r#"[{"id": "a.mod", "why": "Both change Mario."}]"#)], &[]));
    let after_b = entry("d.mod", member("d.mod", "1.0.0", &[("load", r#"{"after": ["e.mod"]}"#)], &[]));
    let after_a = entry("e.mod", member("e.mod", "1.0.0", &[("load", r#"{"after": ["d.mod"]}"#)], &[]));
    let layer = ("layers", r#"[{"name": "base"}]"#);
    let rep1 = entry("f.mod", member("f.mod", "1.0.0", &[layer], &[file("layers/base/files/ObjectData/Kuribo.arc", b"1")]));
    let rep2 = entry("g.mod", member("g.mod", "1.0.0", &[layer], &[file("layers/base/files/ObjectData/Kuribo.arc", b"2")]));
    let asks = entry("h.mod", member("h.mod", "1.0.0", &[("permissions", r#"[{"name": "system.clipboard", "why": "Copies the run's time."}]"#)], &[]));
    let broken_member = entry("i.mod", member("i.mod", "1.0.0", &[("name", "7")], &[]));
    let mislabelled = Entry { id: "j.mod", version: "2.0.0", bytes: member("j.mod", "1.0.0", &[], &[]), required: true, on: true };

    let cases: Vec<(u16, Vec<u8>)> = vec![
        (900, zip(&[file("mods/a.mod.luma", &a)])),
        (900, not_first),
        (901, deflate),
        (901, pack(&[plain("a.mod")], "", &[file("mods/stray.luma", b"x")])),
        (901, String::from_utf8(json.clone().into_bytes()).map(|j| zip(&[file("pack.json", j.replace("mods/a.mod.luma", "mods/none.luma").as_bytes()), file("mods/a.mod.luma", &a)])).unwrap()),
        (902, zip(&[file("pack.json", wrong_sha.as_bytes()), file("mods/a.mod.luma", &a)])),
        (903, pack(&[mislabelled], "", &[])),
        (904, pack(&[broken_member], "", &[])),
        (905, pack(&[after_b, after_a], "", &[])),
        (906, pack(&[needer, needs_off], "", &[])),
        (907, pack(&[plain("a.mod"), conflicter], "", &[])),
        (908, pack(&[rep1, rep2], "", &[])),
        (909, pack(&[plain("a.mod")], r#", "options": {"nobody": {}}"#, &[])),
        (909, pack(&[plain("a.mod")], r#", "options": {"a.mod": {"speed": 2}}"#, &[])),
        (910, String::from_utf8(json.clone().into_bytes()).map(|j| {
            let j = j.replacen(r#""mods": ["#, r#""mods": [{"id": "x.mod", "version": "1.0.0", "external": {"url": "http://example.com/x.luma", "sha256": "abc"}}, "#, 1);
            zip(&[file("pack.json", j.as_bytes()), file("mods/a.mod.luma", &a)])
        }).unwrap()),
        (911, pack(&[asks], "", &[])),
        (912, String::from_utf8(json.clone().into_bytes()).map(|j| {
            let first = j.find(r#"{"id": "a.mod""#).unwrap();
            let end = j[first..].find('}').unwrap() + first + 1;
            let one = j[first..end].to_string();
            zip(&[file("pack.json", j.replacen(&one, &format!("{one}, {one}"), 1).as_bytes()), file("mods/a.mod.luma", &a)])
        }).unwrap()),
    ];
    let mut failures = Vec::new();
    for (i, (code, bytes)) in cases.iter().enumerate() {
        let r = check(bytes);
        if !codes(&r).contains(code) {
            failures.push(format!("case {i}: L{code} not given; got {:?}", says(&r)));
        }
        for f in &r.findings {
            if let Some(u) = unfilled(f) {
                failures.push(format!("case {i}: unfilled: {u}"));
            }
        }
        let again = check(bytes);
        if codes(&again) != codes(&r) {
            failures.push(format!("case {i}: a second run differs"));
        }
    }
    assert!(failures.is_empty(), "\n{}", failures.join("\n"));
}

#[test]
fn a_member_s_own_findings_carry_its_name() {
    let r = check(&pack(&[entry("i.mod", member("i.mod", "1.0.0", &[("name", "7")], &[]))], "", &[]));
    assert!(r.findings.iter().any(|f| f.code == 204 && f.file == "mods/i.mod.luma!luma.json"), "{:?}", says(&r));
}

#[test]
fn pack_json_findings_name_pack_json() {
    let r = check(&pack(&[entry("a.mod", member("a.mod", "1.0.0", &[], &[]))], r#", "colour": 1"#, &[]));
    assert_eq!(codes(&r), vec![202]);
    assert!(message(&r.findings[0], "UsEnglish").contains("pack.json line"), "{:?}", says(&r));
}

/// A member's overlap with an installed mod (L305) is said when the member is on, and not while it is off by
/// default (MODQA-033): which change is used only matters once it is on.
#[test]
fn a_member_off_by_default_says_no_overlap() {
    struct KuriboStore;
    impl luma_validate::Store for KuriboStore {
        fn path(&self, lower: &str) -> Option<String> {
            (lower == "objectdata/kuribo.arc").then(|| "ObjectData/Kuribo.arc".to_string())
        }
        fn table(&self, _: &str) -> Option<luma_validate::Table> {
            None
        }
        fn may_be_new(&self, _: &str) -> bool {
            false
        }
    }
    let store = KuriboStore;
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names: None, store: Some(&store) };
    let layer = [("layers", r#"[{"name": "base"}]"#)];
    let a = member("a.mod", "1.0.0", &layer, &[file("layers/base/files/ObjectData/Kuribo.arc", b"x")]);
    let installed = luma_validate::Installed {
        id: "other.mod".into(),
        version: Version::parse("1.0.0").unwrap(),
        on: true,
        file: "other.mod.luma".into(),
        conflicts: Vec::new(),
        needs: Vec::new(),
        touches: luma_validate::Touches { replaces: vec!["objectdata/kuribo.arc".into()], ..Default::default() },
    };
    let overlaps = |on: bool| -> Vec<String> {
        let mut e = entry("a.mod", a.clone());
        e.required = false;
        e.on = on;
        let bytes = pack(&[e], "", &[]);
        let r = validate_pack(&PackInput { source: Source::Bytes(&bytes, "test.lumas"), game: Some(&game), installed: std::slice::from_ref(&installed), platforms: &["windows-x64"] });
        r.findings.iter().filter(|f| luma_validate::overlap_note(f.code)).map(|f| message(f, "UsEnglish")).collect()
    };
    let on = overlaps(true);
    assert_eq!(on.len(), 1, "{on:?}");
    assert!(on[0].contains("other.mod"), "{on:?}");
    assert!(overlaps(false).is_empty(), "{:?}", overlaps(false));
}

#[test]
fn an_installed_pack_s_folder_is_checked_as_its_file() {
    let a = member("a.mod", "1.0.0", &[], &[]);
    let bytes = pack(&[entry("a.mod", a.clone())], "", &[]);
    let json = zip_entry(&bytes, "pack.json");
    let dir = std::env::temp_dir().join(format!("lumas-test-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(dir.join("mods")).unwrap();
    std::fs::write(dir.join("pack.json"), &json).unwrap();
    std::fs::write(dir.join("mods/a.mod.luma"), &a).unwrap();
    let r = validate_pack(&PackInput { source: Source::Folder(&dir), game: None, installed: &[], platforms: &["windows-x64"] });
    let _ = std::fs::remove_dir_all(&dir);
    assert!(r.passed() && r.members[0].report.is_some(), "{:?}", says(&r));
}

#[test]
fn a_pack_s_nebula_range_is_its_members_range() {
    let game = Game { nebula: Version::parse("3.0.0").unwrap(), region: None, extra_languages: &[], names: None, device_features: None, store: None };
    let bytes = pack(&[entry("a.mod", member("a.mod", "1.0.0", &[], &[]))], r#", "nebula": ">=2.0.0 <3.0.0""#, &[]);
    let r = validate_pack(&PackInput { source: Source::Bytes(&bytes, "t.lumas"), game: Some(&game), installed: &[], platforms: &["windows-x64"] });
    assert_eq!(codes(&r), vec![809]);
}

#[test]
fn no_damaged_byte_makes_it_panic() {
    let bytes = pack(&[entry("a.mod", member("a.mod", "1.0.0", &[], &[]))], "", &[]);
    for i in (0..bytes.len()).step_by(7) {
        let mut b = bytes.clone();
        b[i] ^= 0x5a;
        let _ = check(&b);
        let _ = check(&b[..i]);
    }
}

/// The stored bytes of entry `name` of a zip written by `common::zip` (entries are stored, so the data follows the
/// local header).
fn zip_entry(bytes: &[u8], name: &str) -> Vec<u8> {
    let mut at = 0;
    while at + 30 <= bytes.len() && bytes[at..at + 4] == [0x50, 0x4b, 3, 4] {
        let size = u32::from_le_bytes(bytes[at + 18..at + 22].try_into().unwrap()) as usize;
        let n = u16::from_le_bytes([bytes[at + 26], bytes[at + 27]]) as usize;
        let x = u16::from_le_bytes([bytes[at + 28], bytes[at + 29]]) as usize;
        let start = at + 30 + n + x;
        if &bytes[at + 30..at + 30 + n] == name.as_bytes() {
            return bytes[start..start + size].to_vec();
        }
        at = start + size;
    }
    panic!("no entry {name}");
}
