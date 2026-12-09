//! Format 1.1 of luma.json (CONTRACT-M1-M2 3-5): what it adds, that 1.0 stays as it was, and the compatibility tiers
//! across releases 2.0.0, 2.0.1, 2.1.0 and 3.0.0.

use luma_validate::semver::Version;
use luma_validate::{message, validate, Game, Input, Report, Source, Store, Table, Tier};

mod common;
use common::*;

fn check(bytes: &[u8]) -> Report {
    validate(&Input { source: Source::Bytes(bytes, "test.luma"), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None })
}

fn check_on(bytes: &[u8], game: &Game) -> Report {
    validate(&Input { source: Source::Bytes(bytes, "test.luma"), game: Some(game), installed: &[], platforms: &["windows-x64"], options: None, position: None })
}

fn codes(r: &Report) -> Vec<u16> {
    r.findings.iter().map(|f| f.code).collect()
}

fn says(r: &Report) -> Vec<String> {
    r.findings.iter().map(|f| message(f, "UsEnglish")).collect()
}

const V11: (&str, &str) = ("format", r#""1.1""#);

/// A PNG's first bytes: enough for the validator, which reads sizes from headers only.
fn png(w: u32, h: u32) -> Vec<u8> {
    let mut v = b"\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR".to_vec();
    v.extend_from_slice(&w.to_be_bytes());
    v.extend_from_slice(&h.to_be_bytes());
    v.extend_from_slice(&[8, 6, 0, 0, 0]);
    v
}

/// A lossless WebP's header.
fn webp(w: u32, h: u32) -> Vec<u8> {
    let mut v = b"RIFF\0\0\0\0WEBPVP8L\0\0\0\0\x2f".to_vec();
    let bits = (w - 1) | ((h - 1) << 14);
    v.extend_from_slice(&bits.to_le_bytes());
    v.extend_from_slice(&[0; 8]);
    v
}

/// An extended WebP's header (VP8X: 24-bit canvas sizes).
fn webp_x(w: u32, h: u32) -> Vec<u8> {
    let mut v = b"RIFF\0\0\0\0WEBPVP8X\x0a\0\0\0\0\0\0\0".to_vec();
    v.extend_from_slice(&(w - 1).to_le_bytes()[..3]);
    v.extend_from_slice(&(h - 1).to_le_bytes()[..3]);
    v.extend_from_slice(&[0; 4]);
    v
}

/// A baseline JPEG's first segments.
fn jpeg(w: u16, h: u16) -> Vec<u8> {
    let mut v = vec![0xff, 0xd8, 0xff, 0xe0, 0, 4, 0, 0, 0xff, 0xc0, 0, 11, 8];
    v.extend_from_slice(&h.to_be_bytes());
    v.extend_from_slice(&w.to_be_bytes());
    v.extend_from_slice(&[3, 0, 0]);
    v
}

#[test]
fn a_full_1_1_manifest_passes_with_nothing_to_say() {
    let r = check(&luma(
        &[
            V11,
            ("description", r#""media/about.md""#),
            ("banner", r#""media/banner.webp""#),
            ("icon", r#""media/icon.jpg""#),
            ("pictures", r#"["media/a.png", {"path": "media/b.webp", "caption": "The dome at dusk"}]"#),
            ("credits", r#"[{"name": "keepvaibin", "role": "Lighting"}]"#),
            ("categories", r#"["Textures", "Quality of Life"]"#),
            ("tags", r#"["hd", "vanilla-plus"]"#),
            ("links", r#"{"home": "https://example.com", "discord": "https://discord.gg/x"}"#),
            ("text", r#"{"EuFrench": {"description": "Des **textures** nettes."}}"#),
        ],
        &[
            file("media/about.md", b"# Cosmic HD\n\nHand-painted **4K** textures.\n\n![The dome](media/inline.png)\n\n> [!TIP]\n> Pair it with [badge:gold]NEW[/badge] music.\n"),
            file("media/banner.webp", &webp(1200, 400)),
            file("media/icon.jpg", &jpeg(256, 256)),
            file("media/a.png", &png(1920, 1080)),
            file("media/b.webp", &webp_x(3840, 2160)),
            file("media/inline.png", &png(800, 450)),
        ],
    ));
    assert!(r.passed() && r.findings.is_empty(), "{:?}", says(&r));
    assert_eq!(r.tier, Tier::Assets);
}

#[test]
fn every_1_0_mod_reads_as_it_did() {
    // The 1.0 base mod, an 8-picture list, a PNG icon, a game-control key default: no finding.
    let pics: Vec<E> = (0..8).map(|i| file(&format!("media/p{i}.png"), &png(64, 64))).collect();
    let list: Vec<String> = (0..8).map(|i| format!("\"media/p{i}.png\"")).collect();
    let mut files = pics;
    files.push(file("media/icon.png", &png(64, 64)));
    let pictures = format!("[{}]", list.join(", "));
    let r = check(&luma(
        &[("pictures", &pictures), ("icon", r#""media/icon.png""#), ("options", r#"[{"key": "jump", "kind": "key", "name": "Jump", "default": "a"}]"#)],
        &files,
    ));
    assert!(r.findings.is_empty(), "{:?}", says(&r));
    // In 1.0 `description` is still the previous engine's name of `summary`.
    let r = check(&luma(&[("description", r#""Old""#)], &[]));
    assert_eq!(codes(&r), vec![220]);
}

#[test]
fn what_1_1_adds_is_l222_under_1_0() {
    for (key, value, files) in [
        ("banner", r#""media/b.png""#, vec![file("media/b.png", &png(1200, 400))]),
        ("credits", r#"[{"name": "a", "role": "b"}]"#, vec![]),
        ("categories", r#"["Audio"]"#, vec![]),
        ("tags", r#"["hd"]"#, vec![]),
        ("pictures", r#"[{"path": "media/a.png"}]"#, vec![file("media/a.png", &png(64, 64))]),
        ("links", r#"{"donate": "https://example.com"}"#, vec![]),
        ("options", r#"[{"key": "fly", "kind": "key", "name": "Fly", "default": "key:f5"}]"#, vec![]),
        ("layers", r#"[{"name": "base", "when": {"nebula": ">=2.0.0"}}]"#, vec![file("layers/base/textures/a.png", &png(4, 4))]),
        ("save_mode", r#""own""#, vec![]),
    ] {
        let r = check(&luma(&[(key, value)], &files));
        assert!(codes(&r).contains(&222), "{key}: {:?}", says(&r));
        let mut over = vec![(key, value)];
        over.push(V11);
        let r = check(&luma(&over, &files));
        assert!(!codes(&r).contains(&222) && r.passed(), "{key} with 1.1: {:?}", says(&r));
    }
}

#[test]
fn key_defaults_take_desktop_keys_mice_chords_and_both_devices() {
    let ok = [
        r#""key:f5""#, r#""key:w""#, r#""key:lshift""#, r#""key:space""#, r#""key:0""#, r#""key:f12""#, r#""mouse:middle""#,
        r#""minus+dpad_up""#, r#""a+b+z""#, r#"{"keyboard": "key:f4", "pad": "minus+dpad_up"}"#, r#"{"pad": "c"}"#,
        r#"{"keyboard": "mouse:right"}"#,
    ];
    for d in ok {
        let opt = format!(r#"[{{"key": "act", "kind": "key", "name": "Act", "default": {d}}}]"#);
        let r = check(&luma(&[V11, ("options", &opt)], &[]));
        assert!(r.findings.is_empty(), "{d}: {:?}", says(&r));
    }
    let bad = [
        (r#""key:f13""#, "KeyDefaultUnknown"),
        (r#""key:f0""#, "KeyDefaultUnknown"),
        (r#""key:ctrl""#, "KeyDefaultUnknown"),
        (r#""mouse:wheel""#, "KeyDefaultUnknown"),
        (r#""a+a""#, "names a control twice"),
        (r#""a+b+c+z""#, "KeyDefaultUnknown"),
        (r#"{"keyboard": "a"}"#, "not for that device"),
        (r#"{"pad": "key:f5"}"#, "not for that device"),
        (r#"{}"#, "neither keyboard nor pad"),
    ];
    for (d, why) in bad {
        let opt = format!(r#"[{{"key": "act", "kind": "key", "name": "Act", "default": {d}}}]"#);
        let r = check(&luma(&[V11, ("options", &opt)], &[]));
        assert_eq!(codes(&r), vec![210], "{d}: {:?}", says(&r));
        let text = says(&r).join(" ");
        assert!(why == "KeyDefaultUnknown" && text.contains("key:<key>") || text.contains(why), "{d}: {text}");
    }
}

#[test]
fn number_options_take_any_finite_range() {
    // livesplit-link's port option: 1..65535, and ranges past it, pass.
    for (min, max, d) in [("1", "65535", "16834"), ("0", "1000000", "999999"), ("-65535", "65535", "0")] {
        let opt = format!(r#"[{{"key": "port", "kind": "number", "name": "Port", "min": {min}, "max": {max}, "step": 1, "default": {d}}}]"#);
        let r = check(&luma(&[("options", &opt)], &[]));
        assert!(r.findings.is_empty(), "{min}..{max}: {:?}", says(&r));
    }
}

#[test]
fn the_korean_disc_is_a_region() {
    let r = check(&luma(&[("game", r#"{"id": "RMG", "regions": ["RMGK01", "RMGE01"]}"#)], &[]));
    assert!(r.findings.is_empty(), "{:?}", says(&r));
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGK01"), extra_languages: &[], names: None, device_features: None, store: None };
    let r = check_on(&luma(&[("game", r#"{"id": "RMG", "regions": ["RMGE01"]}"#)], &[]), &game);
    assert_eq!(codes(&r), vec![208]);
    assert!(says(&r)[0].contains("RMGK01"));
}

#[test]
fn presentation_values_are_checked_by_name() {
    let cases = [
        ("categories", r#"["Weapons"]"#),
        ("categories", r#"["Audio", "Audio"]"#),
        ("categories", r#"["Audio", "UI", "Stages", "Gameplay"]"#),
        ("tags", r#"["HD"]"#),
        ("tags", r#"["-hd"]"#),
        ("tags", r#"["a-very-long-tag-name-over-24"]"#),
        ("credits", r#"[{"name": "a"}]"#),
        ("credits", r#"[{"name": "a", "role": "b", "x": 1}]"#),
    ];
    for (key, value) in cases {
        let r = check(&luma(&[V11, (key, value)], &[]));
        assert!(!r.passed(), "{key} {value}: passed");
    }
}

#[test]
fn media_kinds_and_sizes() {
    let one = |key: &str, value: &str, data: Vec<u8>, name: &str| check(&luma(&[V11, (key, value)], &[file(name, &data)]));
    assert!(one("banner", r#""media/b.png""#, png(2048, 1024), "media/b.png").passed());
    assert_eq!(codes(&one("banner", r#""media/b.png""#, png(4096, 1024), "media/b.png")), vec![209]);
    assert_eq!(codes(&one("icon", r#""media/i.webp""#, webp(100, 50), "media/i.webp")), vec![209]);
    assert!(one("icon", r#""media/i.webp""#, webp(512, 512), "media/i.webp").passed());
    // An animated WebP is refused (the game shows still pictures); an extended still one is taken.
    let mut moving = webp_x(640, 480);
    moving[20] |= 0x02;
    assert_eq!(codes(&one("pictures", r#"["media/m.webp"]"#, moving, "media/m.webp")), vec![209]);
    assert!(one("pictures", r#"["media/m.webp"]"#, webp_x(640, 480), "media/m.webp").passed());
    assert_eq!(codes(&one("pictures", r#"["media/x.gif"]"#, b"GIF89a".to_vec(), "media/x.gif")), vec![209]);
    // 1.0's icon is a PNG only.
    let r = check(&luma(&[("icon", r#""media/i.webp""#)], &[file("media/i.webp", &webp(64, 64))]));
    assert_eq!(codes(&r), vec![209]);
    // 12 pictures in 1.1, 8 in 1.0.
    let files: Vec<E> = (0..13).map(|i| file(&format!("media/p{i}.png"), &png(8, 8))).collect();
    let list = |n: usize| format!("[{}]", (0..n).map(|i| format!("\"media/p{i}.png\"")).collect::<Vec<_>>().join(", "));
    assert!(check(&luma(&[V11, ("pictures", &list(12))], &files[..12])).passed());
    assert!(!check(&luma(&[V11, ("pictures", &list(13))], &files)).passed());
    assert!(!check(&luma(&[("pictures", &list(9))], &files[..9])).passed());
}

#[test]
fn a_description_s_problems_name_their_line_and_its_pictures_must_be_there() {
    let r = check(&luma(&[V11, ("description", r#""media/d.md""#)], &[file("media/d.md", b"fine\n\nsee <script>\n\n![x](media/gone.png)\n")]));
    let found: Vec<(u16, String, Option<u32>)> = r.findings.iter().map(|f| (f.code, f.file.clone(), f.line)).collect();
    assert!(found.contains(&(223, "media/d.md".into(), Some(3))), "{found:?}");
    assert!(found.contains(&(209, "media/d.md".into(), Some(5))), "{found:?}");
    // An unused file in media/ is still L215; one a description shows is used.
    let r = check(&luma(&[V11, ("description", r#""![a](media/in.png)""#)], &[file("media/in.png", &png(8, 8)), file("media/spare.png", &png(8, 8))]));
    assert_eq!(codes(&r), vec![215], "{:?}", says(&r));
    // Not UTF-8, and over 64 KiB.
    assert!(!check(&luma(&[V11, ("description", r#""media/d.md""#)], &[file("media/d.md", b"\xff\xfe")])).passed());
    assert!(!check(&luma(&[V11, ("description", r#""media/d.md""#)], &[file("media/d.md", &vec![b'a'; 70 << 10])])).passed());
}

/// A store of a few game files: ObjectData/Kuribo.arc and a table.
struct GameFiles {
    has_kuribo: bool,
}

impl Store for GameFiles {
    fn path(&self, lower: &str) -> Option<String> {
        match lower {
            "objectdata/kuribo.arc" if self.has_kuribo => Some("ObjectData/Kuribo.arc".into()),
            "stage/table.bcsv" => Some("stage/table.bcsv".into()),
            _ => None,
        }
    }
    fn table(&self, path: &str) -> Option<Table> {
        (path == "stage/table.bcsv").then(|| Table {
            key: vec!["name".into()],
            columns: vec![("name".into(), luma_validate::ColumnType::Text), ("count".into(), luma_validate::ColumnType::Int { min: 0, max: 99 })],
            rows: Some(["Alpha".to_string()].into_iter().collect()),
            ..Table::default()
        })
    }
    fn may_be_new(&self, _path: &str) -> bool {
        false
    }
}

/// The tiers across releases (CONTRACT-M1-M2 4): a mod built for 2.0 checked against 2.0.0, 2.0.1, 2.1.0 and 3.0.0.
#[test]
fn the_tiers_across_releases() {
    let layer = ("layers", r#"[{"name": "base"}]"#);
    let assets = luma(&[layer, ("nebula", r#"">=2.0.0""#)], &[file("layers/base/files/ObjectData/Kuribo.arc", b"x"), file("layers/base/textures/tex1_64x64_0123456789abcdef_14.png", &png(64, 64))]);
    let bounded = luma(&[layer, ("nebula", r#"">=2.0.0 <2.1.0""#)], &[file("layers/base/files/ObjectData/Kuribo.arc", b"x")]);
    let data = luma(&[layer, ("nebula", r#"">=2.0.0 <3.0.0""#)], &[file("layers/base/patches/stage/table.bcsv.json", br#"{"patch": 1, "key": ["name"], "set": [{"where": {"name": "Alpha"}, "values": {"count": 3}}]}"#)]);
    let data_gone = luma(&[layer, ("nebula", r#"">=2.0.0""#)], &[file("layers/base/patches/stage/table.bcsv.json", br#"{"patch": 1, "key": ["name"], "set": [{"where": {"name": "Alpha"}, "values": {"speed": 3}}]}"#)]);
    let with = GameFiles { has_kuribo: true };
    let without = GameFiles { has_kuribo: false };
    for (release, store, kuribo) in [("2.0.0", &with, true), ("2.0.1", &with, true), ("2.1.0", &without, false), ("3.0.0", &without, false)] {
        let game = Game { nebula: Version::parse(release).unwrap(), region: Some("RMGE01"), extra_languages: &[], names: None, device_features: None, store: Some(store) };
        // Tier 0: always loads; a file the later release lost is a Note (L310), never a refusal.
        let r = check_on(&assets, &game);
        assert_eq!(r.tier, Tier::Assets);
        assert!(r.passed(), "{release}: {:?}", says(&r));
        assert_eq!(codes(&r).contains(&310), !kuribo, "{release}: {:?}", says(&r));
        // Tier 0 with an upper bound: past it, L809 (a Note) and still no error.
        let r = check_on(&bounded, &game);
        assert!(r.passed(), "{release}: {:?}", says(&r));
        assert_eq!(codes(&r).contains(&809), release >= "2.1.0", "{release}: {:?}", says(&r));
        // Tier 1: schema-checked; the patch fits every release with the column, L809 past the bound.
        let r = check_on(&data, &game);
        assert_eq!(r.tier, Tier::Data);
        assert!(r.passed(), "{release}: {:?}", says(&r));
        assert_eq!(codes(&r).contains(&809), release == "3.0.0");
        // A column the table does not have is refused by name, whatever the release.
        let r = check_on(&data_gone, &game);
        assert!(!r.passed() && says(&r).iter().any(|s| s.contains("speed")), "{release}: {:?}", says(&r));
    }
    // Below the range's start is still L803.
    let game = Game { nebula: Version::parse("1.9.0").unwrap(), region: None, extra_languages: &[], names: None, device_features: None, store: None };
    assert_eq!(codes(&check_on(&bounded, &game)), vec![803]);
    // Built for this very release, a path the game lacks is L302 (the author's mistake, not a vanished file).
    let game = Game { nebula: Version::parse("2.1.0").unwrap(), region: None, extra_languages: &[], names: None, device_features: None, store: Some(&without) };
    let current = luma(&[layer, ("nebula", r#"">=2.1.0""#)], &[file("layers/base/files/ObjectData/Kuribo.arc", b"x")]);
    assert_eq!(codes(&check_on(&current, &game)), vec![302]);
}

#[test]
fn when_nebula_takes_a_range() {
    let files = [file("layers/v2/textures/a.png", &png(4, 4))];
    let ok = check(&luma(&[V11, ("layers", r#"[{"name": "v2", "when": {"nebula": ">=2.0.0 <3.0.0"}}]"#)], &files));
    assert!(ok.passed(), "{:?}", says(&ok));
    let bad = check(&luma(&[V11, ("layers", r#"[{"name": "v2", "when": {"nebula": "two"}}]"#)], &files));
    assert_eq!(codes(&bad), vec![204]);
}

#[test]
fn save_mode_takes_the_three_modes() {
    for mode in ["shared", "own", "copy"] {
        let value = format!("\"{mode}\"");
        let r = check(&luma(&[V11, ("save_mode", &value)], &[]));
        assert!(r.findings.is_empty(), "{mode}: {:?}", says(&r));
    }
    for bad in [r#""mine""#, "1", r#"["own"]"#] {
        let r = check(&luma(&[V11, ("save_mode", bad)], &[]));
        assert_eq!(codes(&r), vec![204], "{bad}: {:?}", says(&r));
    }
    let r = check(&luma(&[V11, ("save_mode", r#""mine""#)], &[]));
    assert!(says(&r)[0].contains("\"copy\""), "{:?}", says(&r));
}
