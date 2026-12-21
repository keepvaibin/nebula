// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Checks mods against an imported game with every rule the validator has, and counts what it says.
//!
//!     mod-check --pak GAME.PAK --names FOLDER --nebula 2.0.0 [--with KIT.luma]... [--platform windows-x64]...
//!               [--out REPORT.json] MOD...
//!
//! MOD is a `.luma` or a folder laid out as one is inside. FOLDER holds what a build says of its game: the `.rows` files,
//! luma_types.json, luma_functions.json, luma_services.json, smg_game.luma-placement.json and smg_game.luma-self.json (the
//! programs' `luma` folder, or a build's own). `--with` gives mods that count as installed and on (LumaKit).
//!
//! Every mod's errors, notes and rules not checked are counted apart. A rule that some input given here would have checked
//! counts against the mod; one that only the running game can check (validator CHECKED_BY_THE_GAME) is told and does not.
//! Exit code: 0 no error and no such rule left, 1 some, 2 the check could not be made.

use anyhow::{bail, Context, Result};
use luma_validate::names::{renderer_features_from_json, Names};
use luma_validate::semver::Version;
use luma_validate::{message, phrase, validate, Game, Input, Installed, Level, NotChecked, Report, Source, PLATFORMS};
use nebula_import::store_view::PakStore;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use std::process::ExitCode;

const LANGUAGE: &str = "UsEnglish";

#[derive(Default)]
struct Args {
    pak: Option<PathBuf>,
    names: Option<PathBuf>,
    nebula: Option<String>,
    with: Vec<PathBuf>,
    platforms: Vec<String>,
    out: Option<PathBuf>,
    mods: Vec<PathBuf>,
}

fn arguments(given: impl Iterator<Item = String>) -> Result<Args> {
    let mut args = Args::default();
    let mut given = given;
    while let Some(word) = given.next() {
        let mut value = || given.next().with_context(|| format!("{word} needs a value"));
        match word.as_str() {
            "--pak" => args.pak = Some(value()?.into()),
            "--names" => args.names = Some(value()?.into()),
            "--nebula" => args.nebula = Some(value()?),
            "--with" => args.with.push(value()?.into()),
            "--platform" => args.platforms.push(value()?),
            "--out" => args.out = Some(value()?.into()),
            _ if word.starts_with("--") => bail!("no such option: {word}"),
            _ => args.mods.push(word.into()),
        }
    }
    if args.platforms.is_empty() {
        args.platforms.push("windows-x64".into());
    }
    if let Some(unknown) = args.platforms.iter().find(|p| !PLATFORMS.contains(&p.as_str())) {
        bail!("no such platform: {unknown} (there are {})", PLATFORMS.join(", "));
    }
    if args.mods.is_empty() {
        bail!("no mod named");
    }
    Ok(args)
}

/// The names a build gives its game. A folder without one of its parts would leave rules unchecked: refused by name.
fn names_of(folder: &Path) -> Result<Names> {
    let own = folder.join("smg_game.luma-self.json");
    let text = std::fs::read(&own).with_context(|| own.display().to_string())?;
    let described: Value = serde_json::from_slice(&text).with_context(|| own.display().to_string())?;
    let api = described["module"]["luma_api"].as_u64().and_then(|n| u32::try_from(n).ok()).with_context(|| format!("{}: no module.luma_api", own.display()))?;
    let mut names = Names::from_rows_folder(folder, api).map_err(|e| anyhow::anyhow!("{e}"))?;
    // A build that says nothing of its renderer's features: a mod's `renderer.features` are then the running game's to check.
    if names.renderer_features.is_none() && described.get("renderer").is_some() {
        names.renderer_features = Some(renderer_features_from_json(&text).map_err(|e| anyhow::anyhow!("{}: {e}", own.display()))?);
    }
    let parts = [("functions (*.rows)", !names.functions.is_empty()), ("types", names.types.is_some()), ("function facts", names.function_facts.is_some()),
                 ("services", names.services.is_some()), ("placement facts", names.factory.is_some())];
    let lacks: Vec<&str> = parts.iter().filter(|p| !p.1).map(|p| p.0).collect();
    if !lacks.is_empty() {
        bail!("{} has no {}", folder.display(), lacks.join(", no "));
    }
    Ok(names)
}

fn source_of(path: &Path) -> Source<'_> {
    if path.is_dir() { Source::Folder(path) } else { Source::File(path) }
}

fn shown(path: &Path) -> String {
    path.file_name().map_or_else(|| path.display().to_string(), |n| n.to_string_lossy().into_owned())
}

fn installed_of(path: &Path, report: &Report) -> Result<Installed> {
    let about = report.about.as_ref().with_context(|| format!("{}: its luma.json does not read", path.display()))?;
    Ok(Installed { id: about.id.clone(), version: about.version.clone(), on: true, file: shown(path), conflicts: about.conflicts.clone(),
                   needs: about.needs.clone(), touches: report.touches.clone() })
}

fn count(report: &Report, level: Level) -> usize {
    report.findings.iter().filter(|f| f.level == level).count()
}

/// The rules an input given here would have checked.
fn owed(report: &Report) -> Vec<&NotChecked> {
    report.not_checked.iter().filter(|n| n.needs_input()).collect()
}

fn as_json(path: &Path, report: &Report) -> Value {
    json!({
        "mod": shown(path),
        "id": report.about.as_ref().map(|a| a.id.clone()),
        "version": report.about.as_ref().map(|a| a.version.to_string()),
        "tier": report.tier.number(),
        "errors": count(report, Level::Error),
        "notes": count(report, Level::Note),
        "not_checked": report.not_checked.len(),
        "not_checked_owed": owed(report).len(),
        "findings": report.findings.iter().map(|f| json!({"code": f.code, "error": f.level == Level::Error, "file": f.file, "line": f.line,
                                                          "column": f.column, "pointer": f.pointer, "message": message(f, LANGUAGE)})).collect::<Vec<_>>(),
        "rules_not_checked": report.not_checked.iter().map(|n| json!({"code": n.code, "because": phrase(n.because, LANGUAGE), "places": n.places,
                                                                     "owed": n.needs_input()})).collect::<Vec<_>>(),
    })
}

fn run(args: &Args) -> Result<bool> {
    let names = names_of(args.names.as_deref().context("--names names the build's luma folder")?)?;
    let store = PakStore::open(args.pak.as_deref().context("--pak names a game.pak")?)?;
    let said = args.nebula.as_deref().context("--nebula gives the release the mods are checked for")?;
    let nebula = Version::parse(said).with_context(|| format!("{said} is not a version"))?;
    // A computer whose graphics have every feature the game knows: a mod that asks for one the game has not is told all the same.
    let device: Option<Vec<String>> = names.renderer_features.as_ref().map(|f| f.iter().cloned().collect());
    let game = Game { nebula, region: Some(store.game_id()), extra_languages: &[], device_features: device.as_deref(), names: Some(&names), store: Some(&store) };
    let platforms: Vec<&str> = args.platforms.iter().map(String::as_str).collect();
    let check = |path: &Path, installed: &[Installed]| {
        validate(&Input { source: source_of(path), game: Some(&game), installed, platforms: &platforms, options: None, position: None })
    };
    let mut installed = Vec::new();
    for path in &args.with {
        installed.push(installed_of(path, &check(path, &[]))?);
    }
    let (mut rows, mut whole) = (Vec::new(), [0usize; 4]);
    for path in &args.mods {
        if !path.exists() {
            bail!("no such mod: {}", path.display());
        }
        let own = check(path, &[]).about.map(|a| a.id);
        let others: Vec<Installed> = installed.iter().filter(|i| Some(&i.id) != own.as_ref()).cloned().collect();
        let report = check(path, &others);
        let found = [count(&report, Level::Error), count(&report, Level::Note), owed(&report).len(), report.not_checked.len() - owed(&report).len()];
        println!("{:28} {} errors, {} notes, {} rules not checked for want of an input, {} left to the running game", shown(path), found[0], found[1], found[2], found[3]);
        for f in &report.findings {
            println!("    {} L{} {}{}: {}", if f.level == Level::Error { "ERROR" } else { "note " }, f.code, f.file, f.line.map_or(String::new(), |l| format!(":{l}")), message(f, LANGUAGE));
        }
        for n in &report.not_checked {
            println!("    {} L{}, {} places: {}", if n.needs_input() { "NOT CHECKED" } else { "by the game" }, n.code, n.places, phrase(n.because, LANGUAGE));
        }
        whole.iter_mut().zip(found).for_each(|(w, f)| *w += f);
        rows.push(as_json(path, &report));
    }
    println!("{} mods against store {} of {}, {} installed: {} errors, {} notes, {} rules not checked for want of an input, {} left to the running game",
             rows.len(), nebula_import::cook::store::VERSION, store.game_id(), installed.len(), whole[0], whole[1], whole[2], whole[3]);
    if let Some(out) = &args.out {
        let text = json!({"store": nebula_import::cook::store::VERSION, "game": store.game_id(), "nebula": said, "platforms": platforms, "luma_api": names.api,
                          "errors": whole[0], "notes": whole[1], "not_checked_owed": whole[2], "left_to_the_game": whole[3], "mods": rows});
        std::fs::write(out, serde_json::to_string_pretty(&text)? + "\n").with_context(|| out.display().to_string())?;
    }
    Ok(whole[0] == 0 && whole[2] == 0)
}

fn main() -> ExitCode {
    match arguments(std::env::args().skip(1)).and_then(|args| run(&args)) {
        Ok(true) => ExitCode::SUCCESS,
        Ok(false) => ExitCode::from(1),
        Err(error) => {
            eprintln!("mod-check: {error:#}");
            ExitCode::from(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(words: &[&str]) -> Result<Args> {
        arguments(words.iter().map(|w| w.to_string()))
    }

    #[test]
    fn the_command_line_is_held_to_its_words() {
        let all = args(&["--pak", "p", "--names", "n", "--nebula", "2.0.0", "--with", "a", "--with", "b", "--platform", "android-arm64", "--out", "o", "x", "y"]).unwrap();
        assert_eq!((all.with.len(), all.platforms, all.mods.len()), (2, vec!["android-arm64".to_string()], 2));
        assert_eq!(args(&["x"]).unwrap().platforms, ["windows-x64"]);
        for (words, says) in [(&["--pak"][..], "--pak needs a value"), (&["--pack", "p", "x"], "no such option: --pack"), (&["--pak", "p"], "no mod named"),
                              (&["--platform", "windows", "x"], "no such platform: windows")] {
            let said = args(words).err().unwrap().to_string();
            assert!(said.starts_with(says), "{said}");
        }
    }

    /// MOD_CHECK_NAMES: the folder of a build's names. Each part taken out of a copy of it is missed by its name: with it
    /// gone the validator would leave its rules unchecked and find nothing.
    #[test]
    #[ignore = "reads a build's names (MOD_CHECK_NAMES)"]
    fn names_without_a_part_are_refused() {
        let from = PathBuf::from(std::env::var_os("MOD_CHECK_NAMES").expect("MOD_CHECK_NAMES"));
        let copy = |without: &str| {
            let to = std::env::temp_dir().join(format!("mod-check-names-{}-{}", std::process::id(), without.replace('.', "")));
            let mut folders = vec![(from.clone(), to.clone())];
            while let Some((from, to)) = folders.pop() {
                std::fs::create_dir_all(&to).unwrap();
                for entry in std::fs::read_dir(from).unwrap() {
                    let path = entry.unwrap().path();
                    let name = shown(&path);
                    if path.is_dir() {
                        folders.push((path, to.join(name)));
                    } else if !name.ends_with(without) {
                        std::fs::copy(&path, to.join(name)).unwrap();
                    }
                }
            }
            let said = names_of(&to).map(|_| ()).map_err(|e| format!("{e:#}"));
            std::fs::remove_dir_all(&to).unwrap();
            said
        };
        assert_eq!(copy("nothing"), Ok(()));
        for (without, says) in [(".rows", "functions (*.rows)"), ("luma_types.json", "types"), ("luma_functions.json", "function facts"), ("luma_services.json", "services"),
                                ("luma-placement.json", "placement facts"), ("luma-self.json", "luma-self.json")] {
            let said = copy(without).expect_err(without);
            assert!(said.contains(says), "{without}: {said}");
        }
    }

    /// MOD_CHECK_PAK and MOD_CHECK_NAMES: a right mod passes with no rule left out; the same mod with one fault in it fails by
    /// the fault's rule, and one that only wants an input says so.
    #[test]
    #[ignore = "reads an imported game (MOD_CHECK_PAK) and a build's names (MOD_CHECK_NAMES)"]
    fn a_fault_in_a_mod_is_told() {
        let input = |name: &str| std::env::var(name).unwrap_or_else(|_| panic!("{name} is not set"));
        let (pak, names) = (input("MOD_CHECK_PAK"), input("MOD_CHECK_NAMES"));
        let from = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../../tests/mods/world/mods/fn-native-trace");
        let json = std::fs::read_to_string(from.join("luma.json")).unwrap();
        let source = std::fs::read_to_string(from.join("source/fn-native-trace.c")).unwrap();
        let told = |what: &str, json: &str, source: &str| {
            let to = std::env::temp_dir().join(format!("mod-check-{}-{what}", std::process::id()));
            let (folder, out) = (to.join("fn-native-trace"), to.join("out.json"));
            std::fs::create_dir_all(folder.join("source")).unwrap();
            std::fs::write(folder.join("luma.json"), json).unwrap();
            std::fs::write(folder.join("source/fn-native-trace.c"), source).unwrap();
            let words = ["--pak", &pak, "--names", &names, "--nebula", "2.0.0", "--out", out.to_str().unwrap(), folder.to_str().unwrap()];
            let held = run(&args(&words).unwrap()).unwrap();
            let report: Value = serde_json::from_slice(&std::fs::read(&out).unwrap()).unwrap();
            std::fs::remove_dir_all(&to).unwrap();
            let codes: Vec<u64> = report["mods"][0]["findings"].as_array().unwrap().iter().filter(|f| f["error"] == true).map(|f| f["code"].as_u64().unwrap()).collect();
            assert_eq!(report["errors"].as_u64().unwrap() as usize, codes.len());
            assert_eq!(held, codes.is_empty() && report["not_checked_owed"] == 0, "{what}: {report}");
            codes
        };
        let changed = |text: &str, old: &str, new: &str| {
            assert_eq!(text.matches(old).count(), 1, "{old}");
            text.replace(old, new)
        };
        assert_eq!(told("right", &json, &source), Vec::<u64>::new());
        let faults = [("no-such-permission", changed(&json, "\"name\": \"native\"", "\"name\": \"natives\"")), ("another-game", changed(&json, "\"id\": \"RMG\"", "\"id\": \"SB4\"")),
                      ("a-format-to-come", changed(&json, "\"format\": \"1.0\"", "\"format\": \"9.0\"")), ("a-slip", changed(&json, "\"version\": \"1.0.0\"", "\"version\": \"1\""))];
        for (what, json) in faults {
            assert!(!told(what, &json, &source).is_empty(), "{what} passes");
        }
    }
}
