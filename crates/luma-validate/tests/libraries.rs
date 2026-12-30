//! The rules on a mod's libraries (L502-L512), on real libraries: `data/lib.c` built by `data/build.sh` for each
//! format the game loads (PE x64 and arm64; ELF x64 with RELA and with RELR, arm64; Mach-O arm64 with rebase opcodes
//! and with chained fixups, x64). A correct library passes on every one, which proves `luma_mod` and every import row
//! are read through the format's relocations; each broken variant gives its finding.

use luma_validate::names::Names;
use luma_validate::semver::Version;
use luma_validate::{message, validate, Game, Input, Report, Source};

mod common;
use common::*;

fn lib(path: &str) -> Vec<u8> {
    let full = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data").join(path);
    std::fs::read(&full).unwrap_or_else(|e| panic!("{}: {e} (run tests/data/build.sh)", full.display()))
}

/// The game's names the libraries ask for, as the kernel's `.rows` files give them.
fn names() -> Names {
    let mut n = Names { api: 1, ..Names::default() };
    n.add_rows("MR::getPlayerPos\tVec3f *()\thook\t1\nGameSystem::update\tvoid()\thook\t2\nLiveActor::LiveActor\t(const char *)\ttell\t3\n")
        .unwrap();
    n
}

fn entry_name(platform: &str) -> &'static str {
    if platform.starts_with("windows") {
        "mod.dll"
    } else if platform.starts_with("macos") || platform.starts_with("ios") {
        "mod.dylib"
    } else {
        "mod.so"
    }
}

/// A mod with `entry` as its library for `platform`, and extra libraries listed under code.libraries.
fn code_mod(platform: &str, entry: &[u8], extras: &[(&str, Vec<u8>)], native: bool) -> Vec<u8> {
    let mut code = format!(r#"{{"platforms": ["{platform}"]"#);
    if !extras.is_empty() {
        let list: Vec<String> = extras.iter().map(|(n, _)| format!("\"{n}\"")).collect();
        code += &format!(r#", "libraries": {{"{platform}": [{}]}}"#, list.join(", "));
    }
    code += "}";
    let mut over = vec![("code", code.as_str())];
    if native {
        over.push(("permissions", r#"[{"name": "native", "why": "Loads its own helper library."}]"#));
    }
    let mut files = vec![file(&format!("code/{platform}/{}", entry_name(platform)), entry)];
    for (n, data) in extras {
        files.push(deflated(&format!("code/{platform}/{n}"), data));
    }
    luma(&over, &files)
}

fn check(bytes: &[u8], platform: &str, with_names: bool) -> Report {
    let names = names();
    check_with(bytes, platform, with_names.then_some(&names))
}

fn check_with(bytes: &[u8], platform: &str, names: Option<&Names>) -> Report {
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names, store: None };
    let platforms = [platform];
    let input = Input { source: Source::Bytes(bytes, "test.luma"), game: Some(&game), installed: &[], platforms: &platforms, options: None, position: None };
    let report = validate(&input);
    // The same input gives the same report, and every message is whole in every language.
    let again = validate(&input);
    assert_eq!(format!("{:?}", report.findings), format!("{:?}", again.findings));
    for f in &report.findings {
        assert_eq!(unfilled(f), None);
    }
    report
}

fn codes(r: &Report) -> Vec<u16> {
    r.findings.iter().map(|f| f.code).collect()
}

fn english(r: &Report, code: u16) -> String {
    let f = r.findings.iter().find(|f| f.code == code).unwrap_or_else(|| panic!("L{code} not given: {:?}", codes(r)));
    message(f, "UsEnglish")
}

/// Every built form of the correct library, with the platform that loads it.
const GOOD: [(&str, &str); 9] = [
    ("pe-x64/good.dll", "windows-x64"),
    ("pe-arm64/good.dll", "windows-arm64"),
    ("elf-x64/good.so", "linux-x64"),
    ("elf-x64-relr/good.so", "linux-x64"),
    ("elf-arm64/good.so", "linux-arm64"),
    ("elf-arm64/good.so", "android-arm64"),
    ("macho-arm64/good.dylib", "macos-arm64"),
    ("macho-arm64-chained/good.dylib", "macos-arm64"),
    ("macho-x64/good.dylib", "macos-x64"),
];

#[test]
fn a_correct_library_passes_in_every_format() {
    for (path, platform) in GOOD {
        let report = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert!(report.findings.is_empty(), "{path} as {platform}: {:?}", report.findings);
        // It imports no service: nothing is left unchecked.
        assert!(report.not_checked.is_empty(), "{path} as {platform}: {:?}", report.not_checked);
    }
}

#[test]
fn every_import_row_is_read_in_every_format() {
    // A name the game lacks is named from the row read through the format's relocations: the row's name and
    // signature pointers resolve, in the rebase-opcode, chained, RELA and RELR forms alike.
    for (path, platform) in [
        ("pe-x64/missing.dll", "windows-x64"),
        ("elf-x64/missing.so", "linux-x64"),
        ("macho-arm64/missing.dylib", "macos-arm64"),
    ] {
        let report = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert_eq!(codes(&report), vec![505], "{path}");
        assert_eq!(
            english(&report, 505),
            format!("test.mod: code/{platform}/{}: the game has no function \"MR::noSuchFunction\" with the signature \"void()\".", entry_name(platform)),
            "{path}"
        );
    }
}

#[test]
fn the_variants_that_load_pass() {
    for v in ["optional_missing", "constructor_after", "no_imports"] {
        let report = check(&code_mod("windows-x64", &lib(&format!("pe-x64/{v}.dll")), &[], false), "windows-x64", true);
        assert!(report.findings.is_empty(), "{v}: {:?}", report.findings);
    }
}

#[test]
fn each_broken_library_gives_its_finding() {
    let w = "windows-x64";
    let one = |v: &str| check(&code_mod(w, &lib(&format!("pe-x64/{v}.dll")), &[], false), w, true);

    // The name is the game's under another signature: L505 lists the game's signatures for it.
    let r = one("wrong_signature");
    assert_eq!(codes(&r), vec![505]);
    assert_eq!(
        english(&r, 505),
        "test.mod: code/windows-x64/mod.dll: the game has no function \"MR::getPlayerPos\" with the signature \"int()\" (its signatures: \"Vec3f *()\")."
    );
    assert_eq!(
        message(&r.findings[0], "JpJapanese"),
        "test.mod：code/windows-x64/mod.dll：ゲームにシグネチャ \"int()\" の関数 \"MR::getPlayerPos\"（あるシグネチャ：\"Vec3f *()\"）はありません。"
    );
    // The kept report carries the list as it was said.
    let kept = luma_validate::Saved::parse(&luma_validate::Saved::from_report(&r, "key").to_bytes()).unwrap();
    assert_eq!(kept.findings, r.findings);

    // No signature asked: it binds while the game has one function of that name, and is L505 naming them all when
    // it has several.
    let r = one("no_signature");
    assert!(r.findings.is_empty(), "{:?}", r.findings);
    let mut two = names();
    two.add_rows("MR::getPlayerPos\tVec3f *(s32)\thook\t4\n").unwrap();
    let r = check_with(&code_mod(w, &lib("pe-x64/no_signature.dll"), &[], false), w, Some(&two));
    assert_eq!(codes(&r), vec![505]);
    assert_eq!(
        english(&r, 505),
        "test.mod: code/windows-x64/mod.dll: the game has no single function \"MR::getPlayerPos\": the import names no signature and it has several (\"Vec3f *()\", \"Vec3f *(s32)\")."
    );

    let r = one("constructor_wrap");
    assert_eq!(codes(&r), vec![512]);
    assert!(english(&r, 512).contains("LiveActor::LiveActor"), "{}", english(&r, 512));

    let r = one("bad_row");
    assert_eq!(codes(&r), vec![512]);

    let r = one("short_info");
    assert_eq!(codes(&r), vec![512]);

    let r = one("newer");
    assert_eq!(codes(&r), vec![508]);
    assert!(english(&r, 508).contains('2') && english(&r, 508).contains('1'), "{}", english(&r, 508));

    let r = one("no_export");
    assert_eq!(codes(&r), vec![503]);
    let r = check(&code_mod("linux-x64", &lib("elf-x64/no_export.so"), &[], false), "linux-x64", true);
    assert_eq!(codes(&r), vec![503]);

    // Not a library of the platform: a program, another machine, another format, no format at all.
    for (bytes, why) in [
        (lib("pe-x64/program.exe"), "program"),
        (lib("pe-arm64/good.dll"), "arm64 in x64"),
        (lib("elf-x64/good.so"), "ELF on Windows"),
        (b"not a library at all".to_vec(), "text"),
    ] {
        let r = check(&code_mod(w, &bytes, &[], false), w, true);
        assert_eq!(codes(&r), vec![502], "{why}");
    }
}

#[test]
fn a_library_the_system_runs_code_from_at_load_is_refused() {
    // The system's loader would run it before LumaCore's `begin`, so a C++ constructor there
    // finds no core. Each form names what the format calls it.
    for (path, platform, what) in [
        ("pe-x64/runs_at_load.dll", "windows-x64", "AddressOfEntryPoint"),
        ("elf-x64/runs_at_load.so", "linux-x64", "DT_INIT_ARRAY"),
        ("macho-arm64/runs_at_load.dylib", "macos-arm64", "__DATA_CONST,__mod_init_func"),
        // macOS 13 and later: the linker turns the constructor pointers into 32-bit offsets.
        ("macho-arm64-chained/runs_at_load.dylib", "macos-arm64", "__TEXT,__init_offsets"),
    ] {
        let r = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert_eq!(codes(&r), vec![509], "{path}: {:?}", r.findings);
        let text = english(&r, 509);
        assert!(text.contains(what) && text.contains("luma.h"), "{path}: {text}");
        assert!(text.starts_with(&format!("test.mod: code/{platform}/{}: the system would run its ", entry_name(platform))), "{text}");
    }
}

#[test]
fn a_library_the_system_runs_code_from_when_it_closes_it_is_refused() {
    // The kernel closes the library after `finish`, when the mod's memory is freed.
    for (path, platform, what) in [
        ("elf-x64/runs_at_close.so", "linux-x64", "DT_FINI_ARRAY"),
        ("elf-x64/fini.so", "linux-x64", "DT_FINI"),
        ("macho-arm64/runs_at_close.dylib", "macos-arm64", "__mod_term_func"),
    ] {
        let r = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert_eq!(codes(&r), vec![509], "{path}: {:?}", r.findings);
        let text = english(&r, 509);
        assert!(text.contains(what) && text.contains("when it closes it") && text.contains("luma.h"), "{path}: {text}");
    }
}

#[test]
fn tls_data_alone_loads_and_a_tls_callback_is_refused() {
    // A-3: the directory alone runs nothing; its callbacks run at load and close.
    let w = "windows-x64";
    let r = check(&code_mod(w, &lib("pe-x64/tls_data.dll"), &[], false), w, true);
    assert!(r.findings.is_empty(), "{:?}", r.findings);
    let r = check(&code_mod(w, &lib("pe-x64/tls_callback.dll"), &[], false), w, true);
    assert_eq!(codes(&r), vec![509], "{:?}", r.findings);
    let text = english(&r, 509);
    assert!(text.contains("TLS callbacks") && text.contains("when it loads it"), "{text}");
}

#[test]
fn a_mach_o_segment_with_more_sections_than_it_holds_is_not_read_in_part() {
    // A-2: a segment command whose sections run past its size is not a readable library (no partial read).
    let mut d = lib("macho-arm64/good.dylib");
    let u32_at = |d: &[u8], at: usize| u32::from_le_bytes(d[at..at + 4].try_into().unwrap());
    let mut at = 32;
    let mut done = false;
    for _ in 0..u32_at(&d, 16) {
        let (cmd, size) = (u32_at(&d, at), u32_at(&d, at + 4) as usize);
        if cmd == 0x19 && u32_at(&d, at + 64) > 0 {
            let more = ((size - 72) / 80 + 1) as u32;
            d[at + 64..at + 68].copy_from_slice(&more.to_le_bytes());
            done = true;
            break;
        }
        at += size;
    }
    assert!(done);
    let m = "macos-arm64";
    let r = check(&code_mod(m, &d, &[], false), m, true);
    assert_eq!(codes(&r), vec![502], "{:?}", r.findings);
}

#[test]
fn service_and_other_mod_imports_are_read_and_checked_as_far_as_the_mod_shows() {
    // Kinds 5 and 6. What is left to the host (its services, the needed mod's exports) is said.
    let left = |r: &Report| r.not_checked.iter().map(|n| (n.code, n.because)).collect::<Vec<_>>();
    for (path, platform) in [("pe-x64/service.dll", "windows-x64"), ("elf-x64/service.so", "linux-x64")] {
        let r = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert!(r.findings.is_empty(), "{path}: {:?}", r.findings);
        assert_eq!(left(&r), vec![(505, "Missing.Services"), (506, "Missing.Services")], "{path}");
    }
    let w = "windows-x64";
    // A version text other than "<major>.<minor>" is L505 with `sig` as found (services/registry.md 2).
    let r = check(&code_mod(w, &lib("pe-x64/service_bad.dll"), &[], false), w, true);
    assert_eq!(codes(&r), vec![505]);
    assert!(english(&r, 505).contains("service \"net\" at version one"), "{}", english(&r, 505));
    let r = check(&code_mod(w, &lib("pe-x64/mod_function_bad.dll"), &[], false), w, true);
    assert_eq!(codes(&r), vec![512]);

    // Another mod's function: refused as the kernel refuses it unless the mod needs that mod (then bound against the
    // needed mod's exports: a_needed_mod_s_exports_bind_its_imports).
    for (path, platform) in [("pe-x64/mod_function.dll", "windows-x64"), ("elf-x64/mod_function.so", "linux-x64")] {
        let r = check(&code_mod(platform, &lib(path), &[], false), platform, true);
        assert_eq!(codes(&r), vec![505], "{path}: {:?}", r.findings);
        let text = english(&r, 505);
        assert!(text.contains("\"lumakit/hud.meter\"") && text.contains("of a mod that is on"), "{text}");
    }
}

/// A mod for `platform` with the library `entry`, needing `lumakit` (or being it, `id`).
fn needing_mod(platform: &str, entry: &[u8], id: &str) -> Vec<u8> {
    let code = format!(r#"{{"platforms": ["{platform}"]}}"#);
    let id = format!("\"{id}\"");
    let needs = if id == "\"lumakit\"" { "-" } else { r#"[{"id": "lumakit", "version": ">=1.0.0"}]"# };
    luma(&[("id", id.as_str()), ("code", code.as_str()), ("needs", needs)], &[file(&format!("code/{platform}/{}", entry_name(platform)), entry)])
}

/// `bytes` checked with the other installed mods `installed`.
fn check_among(bytes: &[u8], platform: &str, installed: &[luma_validate::Installed]) -> Report {
    let names = names();
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names: Some(&names), store: None };
    let platforms = [platform];
    validate(&Input { source: Source::Bytes(bytes, "test.luma"), game: Some(&game), installed, platforms: &platforms, options: None, position: None })
}

#[test]
fn a_needed_library_function_s_permission_is_in_use() {
    // MODQA-049: the library's interface file names what a function needs of the mod that calls it; kept in its
    // report, it shows the permission in use for a mod that imports the function (no L218), as LumaLink's S0164 reads it.
    let platform = "windows-x64";
    let interface = "// The library's interface.\n// the permission net.local (a header comment, of no module)\nmodule hud\n\
                     // The meter. In dev mode, or for a calling mod the player\n// granted the permission inspect.progress; nothing otherwise.\n\
                     pub fn meter(v: u32)  // lumi1:0123456789abcdef\n// A bar.\npub fn bar()  // lumi1:aaaaaaaaaaaaaaaa\n\
                     // the permission system.links\nlet x = 1\npub fn after_a_line()  // lumi1:01\n\
                     module player/state\n// Needs the permission \"input.inject\".\npub task play()  // lumi1:02\n";
    let code = format!(r#"{{"platforms": ["{platform}"]}}"#);
    let kit_bytes = luma(
        &[("id", "\"lumakit\""), ("code", code.as_str())],
        &[file(&format!("code/{platform}/mod.dll"), &lib("pe-x64/library_mod.dll")), file("code/lumakit.lumi", interface.as_bytes())],
    );
    let kit = check_among(&kit_bytes, platform, &[]);
    assert!(kit.findings.is_empty(), "{:?}", kit.findings);
    assert_eq!(kit.touches.export_permissions, vec!["hud.meter\u{1f}inspect.progress".to_string(), "player.state.play\u{1f}input.inject".to_string()]);
    // As the game keeps it in the library's report, and as LumaLink takes it from the mod folder.
    let again = luma_validate::Saved::parse(&luma_validate::Saved::from_report(&kit, "game").to_bytes()).unwrap();
    let installed = [again.installed("lumakit.luma", true).unwrap()];
    assert_eq!(installed[0].touches.export_permissions, kit.touches.export_permissions);

    // mod_function imports lumakit/hud.meter (and hud.dial, optional).
    let asking = |permission: &str| {
        let permissions = format!(r#"[{{"name": "{permission}", "why": "The meter it shows."}}]"#);
        luma(
            &[("id", "\"test.mod\""), ("code", code.as_str()), ("needs", r#"[{"id": "lumakit", "version": ">=1.0.0"}]"#), ("permissions", permissions.as_str())],
            &[file(&format!("code/{platform}/mod.dll"), &lib("pe-x64/mod_function.dll"))],
        )
    };
    let r = check_among(&asking("inspect.progress"), platform, &installed);
    assert!(r.findings.is_empty(), "the permission hud.meter needs is in use: {:?}", r.findings);
    // One that no function it imports needs (play's, a function it does not import) is still unused.
    let r = check_among(&asking("input.inject"), platform, &installed);
    assert_eq!(codes(&r), vec![218], "{:?}", r.findings);
    // A library without the interface file says nothing of it: L218 as before.
    let mut plain = installed[0].clone();
    plain.touches.export_permissions.clear();
    let r = check_among(&asking("inspect.progress"), platform, &[plain]);
    assert_eq!(codes(&r), vec![218], "{:?}", r.findings);
}

#[test]
fn a_needed_mod_s_exports_bind_its_imports() {
    // Each format's library mod and the mods importing from it: the exports are read from LumaModInfo through the
    // format's relocations (PE base relocations, ELF RELA, Mach-O rebase opcodes and chained fixups), kept in the
    // library's report, and each import is bound against them as the kernel's modExport binds it.
    for (platform, folder, ext, library) in [
        ("windows-x64", "pe-x64", "dll", "pe-x64/library_mod.dll"),
        ("linux-x64", "elf-x64", "so", "elf-x64/library_mod.so"),
        ("macos-arm64", "macho-arm64", "dylib", "macho-arm64/library_mod.dylib"),
        ("macos-arm64", "macho-arm64", "dylib", "macho-arm64-chained/library_mod.dylib"),
    ] {
        let kit = check_among(&needing_mod(platform, &lib(library), "lumakit"), platform, &[]);
        assert!(kit.findings.is_empty(), "{library}: {:?}", kit.findings);
        let sep = '\u{1f}';
        assert_eq!(
            kit.touches.exports,
            vec![format!("{platform}{sep}hud.bar{sep}lumi1:aaaaaaaaaaaaaaaa"), format!("{platform}{sep}hud.meter{sep}lumi1:0123456789abcdef")],
            "{library}"
        );
        // As the game keeps it in the library's report, and as LumaLink takes it from the mod folder.
        let kept = luma_validate::Saved::from_report(&kit, "game");
        let again = luma_validate::Saved::parse(&kept.to_bytes()).unwrap();
        let installed = [again.installed("lumakit.luma", true).unwrap()];
        assert_eq!(installed[0].touches.exports, kit.touches.exports);

        let importer = |variant: &str| check_among(&needing_mod(platform, &lib(&format!("{folder}/{variant}.{ext}")), "test.mod"), platform, &installed);
        // Exported with that signature: bound; nothing left unchecked.
        let r = importer("mod_function");
        assert!(r.findings.is_empty(), "{library}: {:?}", r.findings);
        assert!(!r.not_checked.iter().any(|n| n.code == 505), "{library}: {:?}", r.not_checked);
        // Exported with another signature.
        let r = importer("mod_function_other_signature");
        assert_eq!(codes(&r), vec![505], "{library}: {:?}", r.findings);
        assert_eq!(
            english(&r, 505),
            format!("test.mod: code/{platform}/{}: the game has no function \"lumakit/hud.meter\" with the signature \"lumi1:ffffffffffffffff\".", entry_name(platform))
        );
        // Not exported (the optional one is left unbound, as the kernel leaves it).
        let r = importer("mod_function_missing");
        assert_eq!(codes(&r), vec![505], "{library}: {:?}", r.findings);
        assert!(english(&r, 505).contains("\"lumakit/hud.dial\" of a mod that is on"), "{}", english(&r, 505));
        // The needed mod installed with code for another platform only (MODQA-021): L505 says it has no code here, not
        // that it lacks the function.
        let mut elsewhere = installed[0].clone();
        let other_platform = if platform == "ios-arm64" { "android-x64" } else { "ios-arm64" };
        elsewhere.touches.exports = elsewhere.touches.exports.iter().map(|e| e.replacen(platform, other_platform, 1)).collect();
        let r = check_among(&needing_mod(platform, &lib(&format!("{folder}/mod_function.{ext}")), "test.mod"), platform, std::slice::from_ref(&elsewhere));
        assert!(!r.findings.is_empty() && r.findings.iter().all(|f| f.code == 505), "{library}: {:?}", r.findings);
        assert!(english(&r, 505).contains(&format!("of lumakit, which has no code for {platform}.")), "{}", english(&r, 505));
        // The needed mod not installed: L800, not a guess about its exports.
        let alone = check_among(&needing_mod(platform, &lib(&format!("{folder}/mod_function_missing.{ext}")), "test.mod"), platform, &[]);
        assert_eq!(codes(&alone), vec![800], "{library}: {:?}", alone.findings);
    }
}

/// A modpack of the library mod and a mod importing from it (MODQA-029): the importer's imports bind against the
/// member's exports as against an installed library's, with the library first or after it; a function the library
/// does not give is still L505, and the member's count of errors reads without a plural.
#[test]
fn a_pack_member_s_imports_bind_against_a_member_library() {
    use luma_validate::pack::{validate_pack, PackInput};
    use sha2::{Digest, Sha256};
    let sha = |d: &[u8]| -> String { Sha256::digest(d).iter().map(|b| format!("{b:02x}")).collect() };
    let platform = "windows-x64";
    let names = names();
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names: Some(&names), store: None };
    let platforms = [platform];
    let pack_of = |members: &[(&str, &Vec<u8>)]| -> Vec<u8> {
        let list: Vec<String> = members
            .iter()
            .map(|(id, b)| format!(r#"{{"id": "{id}", "version": "1.0.0", "file": "mods/{id}.luma", "sha256": "{}", "required": true, "enabled_by_default": true}}"#, sha(b)))
            .collect();
        let json = format!(
            r#"{{"format": "1.0", "id": "test.pack", "version": "1.0.0", "name": "Test Pack", "summary": "A pack made to test.", "authors": ["G"], "game": {{"id": "RMG"}}, "mods": [{}]}}"#,
            list.join(", ")
        );
        let mut entries = vec![file("pack.json", json.as_bytes())];
        entries.extend(members.iter().map(|(id, b)| file(&format!("mods/{id}.luma"), b)));
        zip(&entries)
    };
    let check = |bytes: &[u8]| validate_pack(&PackInput { source: Source::Bytes(bytes, "test.lumas"), game: Some(&game), installed: &[], platforms: &platforms });
    let kit = needing_mod(platform, &lib("pe-x64/library_mod.dll"), "lumakit");
    let user = needing_mod(platform, &lib("pe-x64/mod_function.dll"), "test.mod");
    for order in [[("lumakit", &kit), ("test.mod", &user)], [("test.mod", &user), ("lumakit", &kit)]] {
        let r = check(&pack_of(&order));
        assert!(r.passed(), "{:?}: {:?}", order.map(|(id, _)| id), r.findings);
        assert!(!r.findings.iter().any(|f| f.code == 505), "{:?}", r.findings);
    }
    let missing = needing_mod(platform, &lib("pe-x64/mod_function_missing.dll"), "test.mod");
    let r = check(&pack_of(&[("lumakit", &kit), ("test.mod", &missing)]));
    let codes: Vec<u16> = r.findings.iter().map(|f| f.code).collect();
    assert_eq!(codes.iter().filter(|&&c| c == 505).count(), 1, "{:?}", r.findings);
    assert!(codes.contains(&904), "{:?}", r.findings);
    let count = r.findings.iter().find(|f| f.code == 904).map(|f| message(f, "UsEnglish")).unwrap_or_default();
    assert!(count.ends_with("\"mods/test.mod.luma\" has errors of its own (1), listed under its name."), "{count}");
}

#[test]
fn a_mod_of_another_runtime_layout_than_the_mod_it_calls_is_refused() {
    // LumaModInfo's last field, read when its size covers it: a library mod of layout 1, kept in its report; a mod of
    // layout 2 that calls one of its functions is L513 (before the signature, as the kernel refuses it), one of
    // layout 1 or of none (0, a mod built before the field) binds. A mod that calls a library of layout 0 binds too.
    for (platform, folder, ext, library) in [
        ("windows-x64", "pe-x64", "dll", "pe-x64/library_mod_layout1.dll"),
        ("linux-x64", "elf-x64", "so", "elf-x64/library_mod_layout1.so"),
        ("macos-arm64", "macho-arm64", "dylib", "macho-arm64/library_mod_layout1.dylib"),
        ("macos-arm64", "macho-arm64", "dylib", "macho-arm64-chained/library_mod_layout1.dylib"),
    ] {
        let kit = check_among(&needing_mod(platform, &lib(library), "lumakit"), platform, &[]);
        assert!(kit.findings.is_empty(), "{library}: {:?}", kit.findings);
        assert_eq!(kit.touches.runtime_layouts, vec![format!("{platform}\u{1f}1")], "{library}");
        let kept = luma_validate::Saved::from_report(&kit, "game");
        let again = luma_validate::Saved::parse(&kept.to_bytes()).unwrap();
        let installed = [again.installed("lumakit.luma", true).unwrap()];
        assert_eq!(installed[0].touches.runtime_layouts, kit.touches.runtime_layouts);
        let importer = |variant: &str, installed: &[luma_validate::Installed]| {
            check_among(&needing_mod(platform, &lib(&format!("{folder}/{variant}.{ext}")), "test.mod"), platform, installed)
        };
        let r = importer("mod_function_layout2", &installed);
        assert_eq!(codes(&r), vec![513], "{library}: {:?}", r.findings);
        assert_eq!(
            english(&r, 513),
            format!(
                "test.mod: code/{platform}/{}: test.mod is built with LumaScript runtime layout 2 and lumakit, whose hud.meter it calls, with layout 1. Rebuild the older one with a current LumaLink, or update it.",
                entry_name(platform)
            )
        );
        for variant in ["mod_function_layout1", "mod_function"] {
            let r = importer(variant, &installed);
            assert!(r.findings.is_empty(), "{library} {variant}: {:?}", r.findings);
        }
        // The library of no layout: every importer binds.
        let plain = check_among(&needing_mod(platform, &lib(&format!("{}/library_mod.{ext}", library.split('/').next().unwrap())), "lumakit"), platform, &[]);
        assert!(plain.touches.runtime_layouts.is_empty(), "{library}: {:?}", plain.touches.runtime_layouts);
        let plain = [luma_validate::Saved::parse(&luma_validate::Saved::from_report(&plain, "game").to_bytes()).unwrap().installed("lumakit.luma", true).unwrap()];
        let r = importer("mod_function_layout2", &plain);
        assert!(r.findings.is_empty(), "{library}: {:?}", r.findings);
    }
}

#[test]
fn a_service_import_is_checked_against_the_game_s_catalog() {
    use luma_validate::names::Services;
    let w = "windows-x64";
    let with = |rows: &str| {
        let mut n = names();
        n.services = Some(Services::from_json(format!(r#"{{"services": {rows}}}"#).as_bytes()).unwrap());
        n
    };
    // service.dll asks for net 1.0 (not optional): the same major and a minor at least that binds (services/registry.md
    // 2).
    let bytes = code_mod(w, &lib("pe-x64/service.dll"), &[], false);
    for (rows, want) in [
        (r#"[{"name": "net", "major": 1, "minor": 0, "permission": null}]"#, vec![]),
        (r#"[{"name": "fs", "major": 1, "minor": 0, "permission": null}, {"name": "net", "major": 1, "minor": 3, "permission": null}]"#, vec![]),
        (r#"[{"name": "net", "major": 2, "minor": 0, "permission": null}]"#, vec![505]),
        (r#"[{"name": "fs", "major": 1, "minor": 0, "permission": null}]"#, vec![505]),
        ("[]", vec![505]),
        (r#"[{"name": "net", "major": 1, "minor": 0, "permission": "net"}]"#, vec![506]),
    ] {
        let n = with(rows);
        let r = check_with(&bytes, w, Some(&n));
        assert_eq!(codes(&r), want, "{rows}: {:?}", r.findings);
        assert!(r.not_checked.is_empty(), "{rows}: {:?}", r.not_checked);
        // What the host's consent question reads (consent.md 1.3), and the C accessor's source.
        assert_eq!(r.touches.services, vec!["windows-x64\u{1f}net\u{1f}1.0".to_string()], "{rows}");
    }
    let r = check_with(&bytes, w, Some(&with(r#"[{"name": "net", "major": 1, "minor": 0, "permission": "net"}]"#)));
    assert_eq!(english(&r, 506), "test.mod uses net without asking for the \"net\" permission.");
    let r = check_with(&bytes, w, Some(&with("[]")));
    assert!(english(&r, 505).contains("service \"net\" at version 1.0"), "{}", english(&r, 505));

    // L218: a permission nothing imports. service.dll imports net, not net.local; a mod with no code needs none.
    let code = format!(r#"{{"platforms": ["{w}"]}}"#);
    let asks = r#"[{"name": "net.local", "why": "Finds a partner on your network."}]"#;
    let mod_ = luma(&[("code", code.as_str()), ("permissions", asks)], &[file(&format!("code/{w}/mod.dll"), &lib("pe-x64/service.dll"))]);
    let r = check_with(&mod_, w, Some(&with(r#"[{"name": "net", "major": 1, "minor": 0, "permission": null}]"#)));
    assert_eq!(codes(&r), vec![218], "{:?}", r.findings);
    assert_eq!(english(&r, 218), "test.mod asks for the \"net.local\" permission, but no code of it imports a service that needs it.");
    // `native` with no extra library is the same Note.
    let r = check(&luma(&[("code", code.as_str()), ("permissions", r#"[{"name": "native", "why": "Its own helper."}]"#)], &[file(&format!("code/{w}/mod.dll"), &lib("pe-x64/good.dll"))]), w, true);
    assert_eq!(codes(&r), vec![218], "{:?}", r.findings);

    // The catalog's own form (services/registry.md 9): anything else does not read, so a wrong file is never a game
    // with fewer services.
    for bad in [
        r#"{}"#,
        r#"{"services": [{"name": "Net", "major": 1, "minor": 0, "permission": null}]}"#,
        r#"{"services": [{"name": "net", "major": 1, "minor": 70000, "permission": null}]}"#,
        r#"{"services": [{"name": "net", "major": 1, "minor": 0, "permission": "fs"}]}"#,
        r#"{"services": [{"name": "net", "major": 1, "minor": 0}]}"#,
        r#"{"services": [{"name": "net", "major": 1, "minor": 0, "permission": null}, {"name": "fs", "major": 1, "minor": 0, "permission": null}]}"#,
        r#"{"services": [{"name": "net", "major": 1, "minor": 0, "permission": null}, {"name": "net", "major": 1, "minor": 2, "permission": null}]}"#,
    ] {
        assert!(Services::from_json(bad.as_bytes()).is_err(), "{bad}");
    }
    let two = Services::from_json(br#"{"services": [{"name": "net", "major": 1, "minor": 2, "permission": null}, {"name": "net", "major": 2, "minor": 0, "permission": null}]}"#).unwrap();
    assert_eq!((two.find("net", 1, 1).map(|s| s.minor), two.find("net", 2, 0).map(|s| s.major), two.find("net", 1, 3)), (Some(2), Some(2), None));
}

#[test]
fn without_the_game_s_names_the_name_rules_say_they_were_not_checked() {
    let report = check(&code_mod("windows-x64", &lib("pe-x64/good.dll"), &[], false), "windows-x64", false);
    assert!(report.findings.is_empty(), "{:?}", report.findings);
    let left: Vec<u16> = report.not_checked.iter().map(|n| n.code).collect();
    assert_eq!(left, vec![505, 508]);
}

#[test]
fn a_library_that_needs_another_names_it_unless_the_mod_ships_it() {
    // Windows and Mach-O name the library a symbol comes from; ELF names only the libraries needed. Mach-O binds it
    // through the bind table or the chained fixups' imports.
    for (platform, entry, extra) in [
        ("windows-x64", "pe-x64/uses_extra.dll", "pe-x64/extra.dll"),
        ("linux-x64", "elf-x64/uses_extra.so", "elf-x64/extra.so"),
        ("macos-arm64", "macho-arm64/uses_extra.dylib", "macho-arm64/extra.dylib"),
        ("macos-arm64", "macho-arm64-chained/uses_extra.dylib", "macho-arm64/extra.dylib"),
    ] {
        let extra_name = extra.rsplit('/').next().unwrap();
        let r = check(&code_mod(platform, &lib(entry), &[], false), platform, true);
        assert!(!r.findings.is_empty() && codes(&r).iter().all(|&c| c == 504), "{entry}: {:?}", r.findings);
        assert!(r.findings.iter().any(|f| message(f, "UsEnglish").contains(extra_name)), "{entry}: {:?}", r.findings);
        assert!(r.findings.iter().any(|f| message(f, "UsEnglish").contains("extra_value")), "{entry}: {:?}", r.findings);

        // Shipped as an extra library, with the native permission: nothing to say.
        let r = check(&code_mod(platform, &lib(entry), &[(extra_name, lib(extra))], true), platform, true);
        assert!(r.findings.is_empty(), "{entry} with {extra_name}: {:?}", r.findings);

        // Shipped without the permission: L509.
        let r = check(&code_mod(platform, &lib(entry), &[(extra_name, lib(extra))], false), platform, true);
        assert_eq!(codes(&r), vec![509], "{entry}");
    }
}

/// `data` with the external undefined symbol `name` of its Mach-O symbol table made local, so only what dyld reads (the
/// bind tables, the chained fixups' imports) still says it is bound.
fn macho_symbol_hidden(data: &[u8], name: &str) -> Vec<u8> {
    let u32_at = |d: &[u8], at: usize| u32::from_le_bytes(d[at..at + 4].try_into().unwrap()) as usize;
    let mut d = data.to_vec();
    let mut at = 32;
    for _ in 0..u32_at(&d, 16) {
        if u32_at(&d, at) == 2 {
            let (symoff, nsyms, stroff) = (u32_at(&d, at + 8), u32_at(&d, at + 12), u32_at(&d, at + 16));
            for i in 0..nsyms {
                let s = symoff + i * 16;
                let strx = stroff + u32_at(&d, s);
                let end = d[strx..].iter().position(|&b| b == 0).unwrap();
                if &d[strx..strx + end] == name.as_bytes() && d[s + 4] == 0x01 {
                    d[s + 4] = 0x00;
                    return d;
                }
            }
        }
        at += u32_at(&d, at + 4);
    }
    panic!("no undefined {name}");
}

#[test]
fn a_mach_o_library_that_loads_or_binds_from_another_names_it() {
    let m = "macos-arm64";
    // Only loaded (LC_LOAD_DYLIB, no symbol): loaded as a whole.
    let r = check(&code_mod(m, &lib("macho-arm64/needs_extra.dylib"), &[], false), m, true);
    assert_eq!(codes(&r), vec![504], "{:?}", r.findings);
    assert_eq!(english(&r, 504), "test.mod: code/macos-arm64/mod.dylib needs @loader_path/extra.dylib (loaded as a whole); a mod's own library may need nothing from the system.");
    // Bound by the bind table or the chained fixups' imports alone, the symbol table not saying so.
    for path in ["macho-arm64/uses_extra.dylib", "macho-arm64-chained/uses_extra.dylib"] {
        let bound = macho_symbol_hidden(&lib(path), "_extra_value");
        let r = check(&code_mod(m, &bound, &[], false), m, true);
        assert_eq!(codes(&r), vec![504], "{path}: {:?}", r.findings);
        assert!(english(&r, 504).contains("\"extra_value\"") && english(&r, 504).contains("@loader_path/extra.dylib"), "{path}: {:?}", r.findings);
        // Shipped as an extra library with the native permission, it is the mod's own.
        let r = check(&code_mod(m, &bound, &[("extra.dylib", lib("macho-arm64/extra.dylib"))], true), m, true);
        assert!(r.findings.is_empty(), "{path}: {:?}", r.findings);
    }
}

#[test]
fn a_library_whose_offsets_pass_the_end_does_not_read() {
    // A section header table at 2^64 - 1: the library does not read. A program header's file offset of 2^64 - 1 on
    // the segment that holds the dynamic table: the loader would not find its tables, so it does not read either. A
    // luma_mod at an address near 2^64: luma_mod does not read. A sum past the 64-bit range is never a panic.
    let a = "android-x64";
    let r = check(&code_mod(a, &lib("elf-x64/sections_past_end.so"), &[], false), a, true);
    assert_eq!(codes(&r), vec![502], "{:?}", r.findings);
    assert_eq!(r.findings[0].args.iter().find(|(k, _)| *k == "found").map(|(_, v)| format!("{v:?}")), Some("Phrase(\"Lib.BadElf\")".to_string()));
    let r = check(&code_mod(a, &lib("elf-x64/segment_past_end.so"), &[], false), a, true);
    assert_eq!(codes(&r), vec![502], "{:?}", r.findings);
    // good.so with luma_mod's symbol, wherever it stands in the file, moved to the top of the address range.
    let mut far = lib("elf-x64/good.so");
    let (at, far_address) = (0x2b98u64.to_le_bytes(), (u64::MAX - 7).to_le_bytes());
    let places: Vec<usize> = far.windows(8).enumerate().filter(|(_, w)| *w == at).map(|(i, _)| i).collect();
    for i in places {
        // A symbol's value is preceded by its name, binding and section: a defined global object's binding byte is 0x11.
        if i >= 8 && far[i - 4] == 0x11 {
            far[i..i + 8].copy_from_slice(&far_address);
        }
    }
    let r = check(&code_mod(a, &far, &[], false), a, true);
    assert_eq!(codes(&r), vec![512], "{:?}", r.findings);
    assert_eq!(format!("{:?}", r.findings[0].args), "[(\"why\", Phrase(\"Lib.InfoUnreadable\"))]");
}

#[test]
fn an_extra_library_lists_what_it_needs() {
    let w = "windows-x64";
    let r = check(&code_mod(w, &lib("pe-x64/uses_extra.dll"), &[("helper.dll", lib("pe-x64/helper.dll")), ("extra.dll", lib("pe-x64/extra.dll"))], true), w, true);
    assert_eq!(codes(&r), vec![510], "{:?}", r.findings);
    let text = english(&r, 510);
    assert!(text.contains("helper.dll") && text.contains("extra.dll") && text.contains("extra_value"), "{text}");
}

#[test]
fn no_damaged_byte_of_a_library_makes_it_panic() {
    // Every byte of each form's headers and luma_mod changed three ways; the validator reports or passes, never
    // panics or loops.
    for (path, platform) in [
        GOOD[0],
        GOOD[2],
        GOOD[3],
        GOOD[6],
        GOOD[7],
        ("macho-arm64/uses_extra.dylib", "macos-arm64"),
        ("macho-arm64-chained/uses_extra.dylib", "macos-arm64"),
    ] {
        let good = lib(path);
        let span = good.len().min(4096);
        for at in 0..span {
            for v in [0x00u8, 0xff, good[at] ^ 0x80] {
                let mut bad = good.clone();
                bad[at] = v;
                let _ = check(&code_mod(platform, &bad, &[], false), platform, true);
            }
        }
        // And every aligned 32- and 64-bit field set to all ones: an offset, size or count at its largest.
        for at in (0..span).step_by(4) {
            for width in [4usize, 8] {
                if at + width <= good.len() {
                    let mut bad = good.clone();
                    bad[at..at + width].fill(0xff);
                    let _ = check(&code_mod(platform, &bad, &[], false), platform, true);
                }
            }
        }
        for cut in (0..good.len()).step_by(7) {
            let _ = check(&code_mod(platform, &good[..cut], &[], false), platform, true);
        }
    }
}

#[test]
fn two_mods_replacing_one_function_refuse_the_later() {
    let w = "windows-x64";
    let bytes = code_mod(w, &lib("pe-x64/replace.dll"), &[], false);
    let alone = check(&bytes, w, true);
    assert!(alone.findings.is_empty(), "{:?}", alone.findings);
    assert_eq!(alone.touches.functions, vec!["GameSystem::update\u{1f}void()".to_string()]);

    let names = names();
    let game = Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names: Some(&names), store: None };
    let other = luma_validate::Installed {
        id: "other.mod".into(),
        version: Version::parse("1.0.0").unwrap(),
        on: true,
        file: "other.luma".into(),
        conflicts: Vec::new(),
        needs: Vec::new(),
        touches: alone.touches.clone(),
    };
    let installed = [other];
    let run = |position: Option<usize>, on: bool| {
        let mut list = installed.clone();
        list[0].on = on;
        let platforms = [w];
        let r = validate(&Input { source: Source::Bytes(&bytes, "test.luma"), game: Some(&game), installed: &list, platforms: &platforms, options: None, position });
        r.findings.iter().map(|f| (f.code, message(f, "UsEnglish"))).collect::<Vec<_>>()
    };
    // Below the other in the list: refused, naming the function and the other mod.
    assert_eq!(
        run(None, true),
        vec![(805, "test.mod: code/windows-x64/mod.dll replaces \"GameSystem::update\" (void()), which other.mod replaces already; only one mod may replace a function.".to_string())]
    );
    // At the top, or the other off: nothing (the other mod's own check names the clash).
    assert!(run(Some(0), true).is_empty());
    assert!(run(None, false).is_empty());
}

/// Objects 10: a virtual call (kind 8) binds a virtual a record declares with a row, by name and signature; a class's
/// number (kind 3) is any record, by its name or an alias's (the kernel's class_of). pe-x64/method.dll asks
/// "LiveActor::calcAndSetBaseMtx" "void()" and the class LiveActor; method_bad.dll a plain function, the virtual with
/// another signature, one with no row, an optional one not there, and the class NoSuchClass.
#[test]
fn a_virtual_call_and_a_class_number_are_checked_against_the_types_file() {
    use luma_validate::names::Types;
    let record = |name: &str, virtuals: Option<&str>| {
        let v = virtuals.map_or(String::new(), |v| format!(r#", "virtuals": {v}"#));
        format!(r#"{{"kind": "class", "name": "{name}", "size": 8, "align": 4, "polymorphic": true, "abstract": false, "trivial_copy": false, "trivial_destroy": false, "no_copy": false, "bases": [], "fields": [], "reachable": []{v}}}"#)
    };
    let virtuals = r#"[{"name": "LiveActor::calcAndSetBaseMtx", "signature": "void()", "pure": false, "row": true},
                       {"name": "LiveActor::noRow", "signature": "void()", "pure": false, "row": false}]"#;
    let file = |types: &[String]| format!(r#"{{"types": [{}], "globals": [], "left_out": []}}"#, types.join(", "));
    let with = |json: String| {
        let mut n = names();
        n.types = Some(Types::from_json(json.as_bytes()).unwrap_or_else(|e| panic!("{e}")));
        n
    };
    let full = with(file(&[record("LiveActor", Some(virtuals)), record("NameObj", Some("[]"))]));
    let w = "windows-x64";
    let good = code_mod(w, &lib("pe-x64/method.dll"), &[], false);
    let bad = code_mod(w, &lib("pe-x64/method_bad.dll"), &[], false);

    let r = check_with(&good, w, Some(&full));
    assert!(r.findings.is_empty() && r.not_checked.is_empty(), "{:?} {:?}", r.findings, r.not_checked);
    let r = check_with(&bad, w, Some(&full));
    assert_eq!(codes(&r), vec![505, 505, 505, 505], "{:?}", r.findings);
    // Findings come sorted (by place, then text); each is looked for by its text.
    let texts: Vec<String> = r.findings.iter().map(|f| message(f, "UsEnglish")).collect();
    let head = "test.mod: code/windows-x64/mod.dll: the game has no ";
    for want in [
        "virtual function \"MR::getPlayerPos\" with the signature \"Vec3f *()\".",
        "virtual function \"LiveActor::calcAndSetBaseMtx\" with the signature \"int()\" (its signatures: \"void()\").",
        "virtual function \"LiveActor::noRow\" with the signature \"void()\".",
        "class \"NoSuchClass\".",
    ] {
        assert!(texts.contains(&format!("{head}{want}")), "{want}: {texts:?}");
    }
    let jp: Vec<String> = r.findings.iter().map(|f| message(f, "JpJapanese")).collect();
    assert!(jp.contains(&"test.mod：code/windows-x64/mod.dll：ゲームにシグネチャ \"Vec3f *()\" のバーチャル関数 \"MR::getPlayerPos\"はありません。".to_string()), "{jp:?}");

    // An alias names the record for kind 3, as class_of finds it.
    let aliased = with(file(&[record("LiveActorBase", Some(virtuals)), r#"{"kind": "alias", "name": "LiveActor", "of": "LiveActorBase", "record": "LiveActorBase"}"#.to_string()]));
    let r = check_with(&good, w, Some(&aliased));
    assert!(r.findings.is_empty(), "{:?}", r.findings);

    // A types file of before objects 7a (no record has `virtuals`): kind 8 is not checked, kind 3 is.
    let old = with(file(&[record("LiveActor", None)]));
    let r = check_with(&good, w, Some(&old));
    assert!(r.findings.is_empty(), "{:?}", r.findings);
    assert_eq!(r.not_checked.iter().map(|n| (n.code, n.because)).collect::<Vec<_>>(), vec![(505, "Missing.Virtuals")]);
    let r = check_with(&bad, w, Some(&old));
    assert_eq!(codes(&r), vec![505]);
    // No types file: neither is checked.
    let r = check(&good, w, true);
    assert!(r.findings.is_empty(), "{:?}", r.findings);
    assert_eq!(r.not_checked.iter().map(|n| (n.code, n.because, n.places)).collect::<Vec<_>>(), vec![(505, "Missing.Types", 2)]);

    // The reader: `virtuals` in its form, each name and signature once in the file.
    let refused = |v: &str| Types::from_json(file(&[record("LiveActor", Some(v))]).as_bytes()).unwrap_err().to_string();
    assert_eq!(refused("{}"), "types[0].virtuals: not a list");
    assert_eq!(refused(r#"[{"name": "A::f", "signature": "void()", "pure": false}]"#), "types[0].virtuals[0].row: missing, or not true or false");
    assert_eq!(refused(r#"[{"name": "A::f", "pure": false, "row": true}]"#), "types[0].virtuals[0].signature: missing, or not text");
    let twice = file(&[record("A", Some(r#"[{"name": "A::f", "signature": "void()", "pure": false, "row": true}]"#)), record("B", Some(r#"[{"name": "A::f", "signature": "void()", "pure": true, "row": false}]"#))]);
    assert_eq!(Types::from_json(twice.as_bytes()).unwrap_err().to_string(), "types[1].virtuals[0]: a second virtual \"A::f\" \"void()\"");
}

/// L514: a service that came with a later release needs a `nebula` range that starts there. The library asks for net 1.0;
/// here its two texts are changed to one of the services that are new.
#[test]
fn a_new_service_needs_the_release_that_has_it() {
    let w = "windows-x64";
    let asking = |name: &[u8; 4], version: &[u8; 4]| {
        let mut dll = lib("pe-x64/service.dll");
        for (from, to) in [(b"net\0", name), (b"1.0\0", version)] {
            let at: Vec<usize> = (0..dll.len() - 4).filter(|i| dll[*i..].starts_with(from) && (*i == 0 || dll[*i - 1] == 0)).collect();
            assert_eq!(at.len(), 1, "{from:?}");
            dll[at[0]..at[0] + 4].copy_from_slice(to);
        }
        dll
    };
    let with = |dll: &[u8], nebula: Option<&str>| {
        let code = format!(r#"{{"platforms": ["{w}"]}}"#);
        let range = nebula.map(|n| format!("{n:?}"));
        let mut keys = vec![("code", code.as_str())];
        if let Some(r) = &range {
            keys.push(("nebula", r.as_str()));
        }
        check_with(&luma(&keys, &[file(&format!("code/{w}/mod.dll"), dll)]), w, None)
    };
    let new = asking(b"mii\0", b"1.3\0");
    for (nebula, said) in [(Some(">=2.0.0"), true), (Some(">=2.0.2 <3.0.0"), true), (Some("^2"), true), (Some(">=2.1.0"), false), (Some("^2.1.0"), false), (Some(">2.0.2"), false)] {
        assert_eq!(codes(&with(&new, nebula)).contains(&514), said, "{nebula:?}");
    }
    let r = with(&new, Some(">=2.0.0"));
    assert_eq!(english(&r, 514), "test.mod: code/windows-x64/mod.dll uses the service \"mii\" at version 1.3, which is new in Nebula 2.1.0. Write \"nebula\": \">=2.1.0\" in luma.json.");
    // What 2.0 has keeps its range.
    for old in [asking(b"mii\0", b"1.2\0"), asking(b"net\0", b"1.0\0")] {
        assert!(!codes(&with(&old, Some(">=2.0.0"))).contains(&514));
    }
}

/// Registry 2's grammar is L505 whatever the flags; an optional import of a service the
/// game lacks gives nothing; an optional import of a permissioned service the mod does not declare is L506 and is not
/// a required service. A catalog row with a key other than the four does not read.
#[test]
fn service_imports_follow_the_grammar_and_optional_rules() {
    use luma_validate::names::Services;
    let w = "windows-x64";
    let mut n = names();
    n.services = Some(Services::from_json(br#"{"services": [{"name": "net", "major": 1, "minor": 0, "permission": null}, {"name": "net.local", "major": 1, "minor": 0, "permission": "net.local"}]}"#).unwrap());
    let r = check_with(&code_mod(w, &lib("pe-x64/service_more.dll"), &[], false), w, Some(&n));
    let mut got: Vec<(u16, String)> = r.findings.iter().map(|f| (f.code, message(f, "UsEnglish"))).collect();
    got.sort();
    let head = "test.mod: code/windows-x64/mod.dll: the game has no service";
    let want: Vec<(u16, String)> = vec![
        (505, format!("{head} \"Net\" at version 1.0 or a later one with the same major number.")),
        (505, format!("{head} \"net\" at version 01.0 or a later one with the same major number.")),
        (505, format!("{head} \"net\" at version 1.70000 or a later one with the same major number.")),
        (505, format!("{head} \"net..x\" at version 1.0 or a later one with the same major number.")),
        (506, "test.mod uses net.local without asking for the \"net.local\" permission.".to_string()),
    ];
    let mut want = want;
    want.sort();
    assert_eq!(got, want);
    assert!(r.not_checked.is_empty(), "{:?}", r.not_checked);
    // Optional imports are never required; the bad rows are not either (they bind nothing).
    assert!(r.touches.services.is_empty(), "{:?}", r.touches.services);

    let refused = Services::from_json(br#"{"services": [{"name": "net", "major": 1, "minor": 0, "permission": null, "minr": 3}]}"#).unwrap_err();
    assert_eq!(refused.to_string(), "services[0].minr: not a key of a service row (name, major, minor, permission)");
    // The root may carry other keys: it is the self-description.
    assert!(Services::from_json(br#"{"self": 1, "services": []}"#).is_ok());
}

/// A library's optional import of a permissioned service it does not declare is no L506: the game gives it the
/// permissions of the mods that need it and checks the calling mod's at each call. A service it needs, undeclared, is
/// L506 as for any mod.
#[test]
fn a_library_uses_optional_permissioned_services_for_its_users() {
    use luma_validate::names::Services;
    let w = "windows-x64";
    let mut n = names();
    n.services = Some(Services::from_json(br#"{"services": [{"name": "net.local", "major": 1, "minor": 0, "permission": "net.local"}, {"name": "save.game", "major": 1, "minor": 0, "permission": "save.game"}]}"#).unwrap());
    let r = check_with(&code_mod(w, &lib("pe-x64/library_service.dll"), &[], false), w, Some(&n));
    let got: Vec<(u16, String)> = r.findings.iter().map(|f| (f.code, message(f, "UsEnglish"))).collect();
    assert_eq!(got, vec![(506, "test.mod uses save.game without asking for the \"save.game\" permission.".to_string())]);
}

/// The offset of the first load command `cmd` of a 64-bit Mach-O.
fn load_command(d: &[u8], cmd: u32) -> usize {
    let word = |at: usize| u32::from_le_bytes(d[at..at + 4].try_into().unwrap());
    let mut at = 32;
    for _ in 0..word(16) {
        if word(at) == cmd {
            return at;
        }
        at += word(at + 4) as usize;
    }
    panic!("no load command {cmd:#x}");
}

/// L511 on every library of an iOS mod: built for iOS devices (LC_BUILD_VERSION platform 2), and not encrypted.
#[test]
fn a_library_ios_will_not_load_is_refused_with_why() {
    let ios = "ios-arm64";
    let mac = lib("macho-arm64/good.dylib");
    let at = load_command(&mac, 0x32);
    let mut phone = mac.clone();
    phone[at + 8..at + 12].copy_from_slice(&2u32.to_le_bytes());

    // Built for iOS devices: no L511, as the mod's own library and as an extra one.
    let r = check(&code_mod(ios, &phone, &[("helper.dylib", phone.clone())], true), ios, true);
    assert!(!codes(&r).contains(&511), "{:?}", r.findings);

    // A macOS build: named with the system it is for.
    let r = check(&code_mod(ios, &phone, &[("helper.dylib", mac.clone())], true), ios, true);
    let text = english(&r, 511);
    assert!(text.contains("helper.dylib") && text.contains("macOS"), "{text}");
    let r = check(&code_mod(ios, &mac, &[], false), ios, true);
    assert!(english(&r, 511).contains("mod.dylib"), "{:?}", r.findings);

    // The iOS Simulator is another platform (7).
    let mut sim = mac.clone();
    sim[at + 8..at + 12].copy_from_slice(&7u32.to_le_bytes());
    let r = check(&code_mod(ios, &phone, &[("helper.dylib", sim)], true), ios, true);
    assert!(english(&r, 511).contains("iOS Simulator"), "{:?}", r.findings);

    // No platform said, and encrypted: the build version command turned into LC_ENCRYPTION_INFO_64 with a crypt id.
    let mut sealed = mac.clone();
    sealed[at..at + 4].copy_from_slice(&0x2Cu32.to_le_bytes());
    sealed[at + 16..at + 20].copy_from_slice(&1u32.to_le_bytes());
    let r = check(&code_mod(ios, &phone, &[("helper.dylib", sealed)], true), ios, true);
    let texts: Vec<String> = r.findings.iter().filter(|f| f.code == 511).map(|f| message(f, "UsEnglish")).collect();
    assert_eq!(texts.len(), 2, "{texts:?}");
    assert!(texts.iter().any(|t| t.contains("encrypted")) && texts.iter().any(|t| t.contains("does not say")), "{texts:?}");
}

/// pe-x64/unwind.dll or pe-arm64/unwind.dll (functions with unwind data, as LumaLink builds a mod's), with its
/// sections and exception directory found as the system finds them, to edit into lies.
struct Unwind {
    data: Vec<u8>,
    /// The optional header's file offset.
    opt: usize,
    /// (virtual address, file offset, size in the file) of each section.
    sections: Vec<(u32, u32, u32)>,
}

impl Unwind {
    fn load(path: &str) -> Unwind {
        let data = lib(path);
        let u32_at = |at: usize| u32::from_le_bytes(data[at..at + 4].try_into().unwrap());
        let coff = u32_at(0x3c) as usize + 4;
        let count = u16::from_le_bytes(data[coff + 2..coff + 4].try_into().unwrap()) as usize;
        let opt_size = u16::from_le_bytes(data[coff + 16..coff + 18].try_into().unwrap()) as usize;
        let opt = coff + 20;
        let sections = (0..count).map(|i| opt + opt_size + 40 * i).map(|h| (u32_at(h + 12), u32_at(h + 20), u32_at(h + 16))).collect();
        Unwind { data, opt, sections }
    }
    fn get(&self, at: usize) -> u32 {
        u32::from_le_bytes(self.data[at..at + 4].try_into().unwrap())
    }
    fn set(&mut self, at: usize, v: u32) {
        self.data[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
    fn off(&self, rva: u32) -> usize {
        let &(va, raw, _) = self.sections.iter().find(|&&(va, _, size)| rva >= va && rva < va + size).expect("in a section");
        (raw + rva - va) as usize
    }
    fn image(&self) -> u32 {
        self.get(self.opt + 56)
    }
    /// The exception directory's place in the data directories (its address, then its size).
    fn directory(&self) -> usize {
        self.opt + 112 + 3 * 8
    }
    /// The file offset of entry `i` (`step` bytes each).
    fn entry(&self, i: usize, step: usize) -> usize {
        self.off(self.get(self.directory())) + i * step
    }
    fn refused(&self, platform: &str, why: &str) {
        let r = check(&code_mod(platform, &self.data, &[], false), platform, true);
        assert_eq!(codes(&r), vec![502], "{why}: {:?}", r.findings);
        assert!(english(&r, 502).ends_with("it is a damaged PE file."), "{why}: {}", english(&r, 502));
    }
    fn passes(&self, platform: &str, why: &str) {
        let r = check(&code_mod(platform, &self.data, &[], false), platform, true);
        assert!(r.findings.is_empty(), "{why}: {:?}", r.findings);
    }
}

#[test]
fn x64_unwind_tables_that_lie_are_refused() {
    // N-2037: the system's unwinder trusts .pdata and the unwind data it names (the guard's walk in its fault
    // handler, a C++ throw): an entry or its data outside the image is read there, a chain that loops is followed
    // for ever. Each lie is a damaged file, refused before the library loads.
    let w = "windows-x64";
    let good = Unwind::load("pe-x64/unwind.dll");
    good.passes(w, "as built");
    let entries = good.get(good.directory() + 4) as usize / 12;
    assert!(entries >= 3, "{entries} entries");
    let e0 = good.entry(0, 12);
    let info0 = good.off(good.get(e0 + 8));
    let last = good.entry(entries - 1, 12);
    let info_last = good.off(good.get(last + 8));
    let codes_of = |u: &Unwind, info: usize| u.data[info + 2] as usize;
    let tail = |u: &Unwind, info: usize| info + 4 + 2 * (codes_of(u, info) + (codes_of(u, info) & 1));
    let lie = |why: &str, edit: &dyn Fn(&mut Unwind)| {
        let mut u = Unwind::load("pe-x64/unwind.dll");
        edit(&mut u);
        u.refused(w, why);
    };
    lie("unwind data past the image", &|u| {
        let image = u.image();
        u.set(e0 + 8, image)
    });
    lie("unwind data not on 4 bytes", &|u| {
        let at = u.get(e0 + 8);
        u.set(e0 + 8, at + 2)
    });
    lie("a function that ends where it begins", &|u| {
        let begin = u.get(e0);
        u.set(e0 + 4, begin)
    });
    lie("a function past its code section", &|u| {
        let image = u.image();
        u.set(e0 + 4, image - 4)
    });
    lie("entries out of order", &|u| {
        let one = u.entry(1, 12);
        let (a, b) = (u.data[e0..e0 + 12].to_vec(), u.data[one..one + 12].to_vec());
        u.data[e0..e0 + 12].copy_from_slice(&b);
        u.data[one..one + 12].copy_from_slice(&a);
    });
    lie("a directory that is not whole entries", &|u| {
        let at = u.directory() + 4;
        let size = u.get(at);
        u.set(at, size - 4)
    });
    lie("a directory past the image", &|u| {
        let at = u.directory() + 4;
        u.set(at, 12 * 0x10000)
    });
    lie("unwind version 3", &|u| u.data[info0] = (u.data[info0] & !7) | 3);
    lie("an operation no unwinder knows", &|u| u.data[info0 + 5] = (u.data[info0 + 5] & 0xf0) | 11);
    lie("ALLOC_LARGE with OpInfo 2", &|u| {
        assert!(codes_of(u, info0) > 0);
        u.data[info0 + 5] = 0x21
    });
    lie("a code that runs past the count", &|u| {
        // The last code made SAVE_NONVOL_FAR, three slots, where one slot is left.
        let last_code = info0 + 4 + 2 * (codes_of(u, info0) - 1);
        u.data[last_code + 1] = 0x05
    });
    lie("a chain that loops", &|u| {
        // The last entry's data chains to an entry naming that same data.
        let at = tail(u, info_last);
        let (begin, end, info) = (u.get(last), u.get(last + 4), u.get(last + 8));
        u.data[info_last] = (u.data[info_last] & 7) | (4 << 3);
        u.set(at, begin);
        u.set(at + 4, end);
        u.set(at + 8, info);
    });
    lie("a handler outside the code", &|u| {
        let at = tail(u, info_last);
        u.data[info_last] = (u.data[info_last] & 7) | (1 << 3);
        let rdata = u.sections[1].0;
        u.set(at, rdata);
    });
    lie("a chain with a handler", &|u| u.data[info_last] = (u.data[info_last] & 7) | (5 << 3));
    // What the compilers write passes: a chain to another function's data, a handler in the code.
    let mut chained = Unwind::load("pe-x64/unwind.dll");
    let at = tail(&chained, info_last);
    let (begin, end, info) = (chained.get(e0), chained.get(e0 + 4), chained.get(e0 + 8));
    chained.data[info_last] = (chained.data[info_last] & 7) | (4 << 3);
    chained.set(at, begin);
    chained.set(at + 4, end);
    chained.set(at + 8, info);
    chained.passes(w, "a chain to another function's data");
    let mut handled = Unwind::load("pe-x64/unwind.dll");
    let at = tail(&handled, info_last);
    handled.data[info_last] = (handled.data[info_last] & 7) | (1 << 3);
    handled.set(at, begin);
    handled.passes(w, "a handler in the code");
}

#[test]
fn arm64_unwind_tables_that_lie_are_refused() {
    let w = "windows-arm64";
    let good = Unwind::load("pe-arm64/unwind.dll");
    good.passes(w, "as built");
    let entries = good.get(good.directory() + 4) as usize / 8;
    let word = |u: &Unwind, i: usize| u.get(u.entry(i, 8) + 4);
    let packed = (0..entries).find(|&i| word(&good, i) & 3 != 0).expect("a packed entry");
    let full = (0..entries).find(|&i| word(&good, i) & 3 == 0).expect("an entry with .xdata");
    let (p, f) = (good.entry(packed, 8), good.entry(full, 8));
    let xdata = good.off(word(&good, full));
    let lie = |why: &str, edit: &dyn Fn(&mut Unwind)| {
        let mut u = Unwind::load("pe-arm64/unwind.dll");
        edit(&mut u);
        u.refused(w, why);
    };
    lie("the reserved flag 3", &|u| {
        let v = u.get(p + 4);
        u.set(p + 4, v | 3)
    });
    lie("a packed length past the code", &|u| {
        let v = u.get(p + 4);
        u.set(p + 4, v | (0x7ff << 2))
    });
    lie(".xdata past the image", &|u| {
        let image = u.image();
        u.set(f + 4, image)
    });
    lie(".xdata version 1", &|u| {
        let v = u.get(xdata);
        u.set(xdata, v | (1 << 18))
    });
    lie("more code words than the image holds", &|u| {
        // The extended header: 65535 epilog scopes and 255 code words.
        let v = u.get(xdata);
        u.set(xdata, v & 0x7_ffff & !(1 << 21));
        u.set(xdata + 4, 0x00ff_ffff);
    });
    lie("an epilog starting past the codes", &|u| {
        let v = u.get(xdata);
        let (epilogs, single) = ((v >> 22) & 0x1f, v & (1 << 21) != 0);
        assert!(!single && epilogs > 0, "the first .xdata has epilog scopes");
        let scope = u.get(xdata + 4);
        u.set(xdata + 4, scope | (0x3ff << 22))
    });
    lie("a handler outside the code", &|u| {
        // X set; the handler's address goes after the codes, where the next record starts.
        let v = u.get(xdata);
        let at = xdata + 4 + 4 * ((v >> 22) & 0x1f) as usize + 4 * (v >> 27) as usize;
        u.set(xdata, v | (1 << 20));
        let rdata = u.sections[1].0;
        u.set(at, rdata);
    });
}

#[test]
fn every_byte_of_the_unwind_tables_changed_reads_or_is_refused() {
    // The hostile-input sweep: each byte of the exception directory and the first 16 of each unwind record it names,
    // set to 0, 255 and with a low and a high bit flipped. The validator never panics and says nothing but L502
    // (check_with also asks the same report twice).
    for (path, platform, step) in [("pe-x64/unwind.dll", "windows-x64", 12usize), ("pe-arm64/unwind.dll", "windows-arm64", 8)] {
        let good = Unwind::load(path);
        let size = good.get(good.directory() + 4) as usize;
        let mut places: Vec<usize> = (good.entry(0, step)..good.entry(0, step) + size).collect();
        for i in 0..size / step {
            let data = good.get(good.entry(i, step) + step - 4);
            if step == 8 && data & 3 != 0 {
                continue; // packed: no record
            }
            let off = good.off(data);
            places.extend(off..off + 16);
        }
        for at in places {
            let b = good.data[at];
            for v in [0u8, 0xff, b ^ 1, b ^ 0x80] {
                let mut u = Unwind::load(path);
                u.data[at] = v;
                let r = check(&code_mod(platform, &u.data, &[], false), platform, true);
                assert!(r.findings.iter().all(|f| f.code == 502), "{path} byte {at:#x} = {v:#x}: {:?}", r.findings);
            }
        }
    }
}

/// Tier 2 and 3 (CONTRACT-M1-M2 4), on real libraries: imports of services (kind 5) or another mod's functions
/// (kind 6) alone are Tier 2; any import of the game's own (a function here) is Tier 3.
#[test]
fn a_mod_s_tier_is_what_its_libraries_import() {
    for (variant, tier) in [
        ("service", luma_validate::Tier::Services),
        ("mod_function", luma_validate::Tier::Services),
        ("no_imports", luma_validate::Tier::Services),
        ("good", luma_validate::Tier::Native),
    ] {
        for platform in ["windows-x64", "linux-x64"] {
            let folder = if platform.starts_with("windows") { "pe-x64" } else { "elf-x64" };
            let ending = if platform.starts_with("windows") { "dll" } else { "so" };
            let path = format!("{folder}/{variant}.{ending}");
            if !std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data").join(&path).exists() {
                continue;
            }
            let r = check(&code_mod(platform, &lib(&path), &[], false), platform, true);
            assert_eq!(r.tier, tier, "{path}");
        }
    }
}
