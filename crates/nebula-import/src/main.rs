//! Windows Setup's importer.
//!
//! Built with the `folders-only` feature it refuses disc images.
//!
//!   nebula-import identify <disc image or folder>
//!       One JSON line (InputIdentity::to_json). Exit code 0 when Nebula supports the game, 2 when it does not.
//!   nebula-import import <disc image or folder> --output <content folder>
//!       Writes the content folder. Prints `STEP <n>/<count> <text>` before each step and `PROGRESS <done> <total>`
//!       (bytes) while it copies. The game's files are cooked (nebula_import::cook) as they are packed.
//!   nebula-import room
//!       The free room an import needs on the drive of its output, in bytes (ROOM_NEEDED).
//!   nebula-import cook <content folder> --output <content folder>
//!       Cooks a content folder packed before cooking (an update's migration, D-07), with the same output lines.
//!   nebula-import movie <AV1 WebM or IVF> [<WAV, FLAC or Ogg Vorbis>] <name>.nmov
//!       A replacement movie for the movies folder, played on every system in place of the game's movie <name>.
//!   nebula-import luma-target <luma folder> <Nebula version> [--no-dev-mode]
//!       Writes target.json and capabilities.json into a package's luma folder (its self-description, services list
//!       and SDK already there), as LumaLink reads them to match this Nebula (CONTRACT-M1-M2 2).
//!
//! import, cook and overlay take `--workers N` among their options: how many files are cooked at once, 1 to 64, over
//! NEBULA_IMPORT_WORKERS and the default (cook/workers.rs).
//!
//! A failure prints `Error: <reason>` on stderr and exits with code 1.

use anyhow::{bail, Result};
use nebula_import::{cook, identify_input, Partition};
use std::ffi::OsString;
use std::path::Path;
use std::process::ExitCode;

/// A PROGRESS line every quarter percent, and at the start and the end.
fn print_progress(reported: &mut u64, done: u64, total: u64) {
    if done == 0 || done == total || done.saturating_sub(*reported) >= (total / 400).max(1) {
        println!("PROGRESS {done} {total}");
        *reported = done;
    }
}

fn main() -> ExitCode {
    // The delay-load hook that lets the program run on Windows 7 (windows7.rs): named so the link keeps it.
    #[cfg(all(windows, target_env = "msvc"))]
    std::hint::black_box(&nebula_import::windows7::__pfnDliFailureHook2);
    let arguments: Vec<OsString> = std::env::args_os().skip(1).collect();
    match run(&arguments) {
        Ok(code) => code,
        Err(error) => {
            eprintln!("Error: {error:#}");
            ExitCode::from(1)
        }
    }
}

/// `--help`: each command, on stdout.
const USAGE: &str = "\
Usage: nebula-import COMMAND
  identify IMAGE                          names the disc image and whether Nebula plays it (JSON)
  import IMAGE --output FOLDER            packs the disc image's files as game.pak in FOLDER
  room                                    prints the free room an import needs, in bytes
  cook FOLDER --output FOLDER             cooks a game.pak's files for Nebula
  overlay PLAN --output FILE              cooks the mods a start's plan lists
  movie VIDEO [SOUND] NAME.nmov           an AV1 WebM or IVF video (and its sound) as a Nebula movie
  luma-target LUMA-FOLDER VERSION [--no-dev-mode]
                                          writes target.json and capabilities.json for LumaLink in LUMA-FOLDER
  --help                                  prints this
With import, cook and overlay: --workers N, how many files are cooked at once, 1 to 64 (else the environment's
NEBULA_IMPORT_WORKERS, else every processor but one).
";

/// The arguments without `--workers N`, and its N: taken from the commands that cook, wherever among their options it
/// stands. A wrong N ends the command before anything is read.
fn take_workers(arguments: &[OsString]) -> Result<(Vec<OsString>, Option<usize>)> {
    let cooks = arguments.first().is_some_and(|command| ["import", "cook", "overlay", "rt-census"].iter().any(|one| command == one));
    let (mut rest, mut workers) = (Vec::new(), None);
    let mut each = arguments.iter();
    while let Some(argument) = each.next() {
        // A folder or file of that name after --output is that name.
        if !cooks || argument != "--workers" || rest.last().is_some_and(|before| before == "--output") {
            rest.push(argument.clone());
            continue;
        }
        let said = each.next().map(|value| value.to_string_lossy().into_owned());
        let allowed = format!("--workers takes one whole number from 1 to {}", cook::workers::MOST);
        let Some(n) = said.as_deref().and_then(cook::workers::parse) else {
            match said {
                Some(said) => bail!("{allowed}, not {said:?}"),
                None => bail!("{allowed}"),
            }
        };
        if workers.replace(n).is_some() {
            bail!("{allowed}, once");
        }
    }
    Ok((rest, workers))
}

fn run(arguments: &[OsString]) -> Result<ExitCode> {
    let (arguments, workers) = take_workers(arguments)?;
    if let Some(workers) = workers {
        cook::workers::set_option(workers);
    }
    if arguments.first().is_some_and(|command| ["import", "cook", "overlay", "rt-census"].iter().any(|one| command == one)) {
        println!("{}", cook::workers::said());
    }
    match arguments.as_slice() {
        [option] if option == "--help" || option == "-h" => {
            print!("{USAGE}");
            Ok(ExitCode::SUCCESS)
        }
        #[cfg(feature = "proof-tools")]
        [command, input, output] if command == "model-census" => {
            cook::model_census::run(Path::new(input), Path::new(output))?;
            Ok(ExitCode::SUCCESS)
        }
        #[cfg(feature = "proof-tools")]
        [command, input, output] if command == "clip-census" => {
            cook::clip_census::run(Path::new(input), Path::new(output))?;
            Ok(ExitCode::SUCCESS)
        }
        #[cfg(feature = "proof-tools")]
        [command, input, output] if command == "curve-proof" => {
            cook::model_census::run_curves(Path::new(input), Path::new(output))?;
            Ok(ExitCode::SUCCESS)
        }
        // The ray tracing census (cook/rt_census.rs): the ordinary cook, with each material record written a row at a time
        // to `census` (rt_measure::CENSUS_HEAD's columns, no header) and, if named, the classifier's audit to `audit`.
        // Not in the usage text: a tool for the people who keep data/rt_*.tsv.
        [command, input, output, census, rest @ ..] if command == "rt-census" && rest.len() <= 1 => {
            let reports = cook::rt_measure::Reports { census: Some(census.into()), class_audit: rest.first().map(Into::into) };
            for path in reports.census.iter().chain(&reports.class_audit) {
                if path.exists() {
                    bail!("{} exists: a report is written a row at a time, from empty", path.display());
                }
            }
            cook::rt_measure::set_reports(Some(reports));
            let mut partition = Partition::open(Path::new(input))?;
            let (size, stats) = partition.write_content(Path::new(output), &mut |_, _| true)?;
            cook::rt_measure::set_reports(None);
            say_left_out(&stats);
            println!("rt-census: game.pak {size} bytes; census in {}", Path::new(census).display());
            Ok(ExitCode::SUCCESS)
        }
        [command, input] if command == "identify" => {
            let identity = identify_input(Path::new(input))?;
            println!("{}", identity.to_json());
            Ok(if identity.supported { ExitCode::SUCCESS } else { ExitCode::from(2) })
        }
        [command, input, option, output] if command == "import" && option == "--output" => {
            println!("STEP 1/2 Validating the game");
            let mut partition = Partition::open(Path::new(input))?;
            println!("STEP 2/2 Packing the game files");
            let mut reported = 0u64;
            let (size, stats) = partition.write_content(Path::new(output), &mut |done, total| {
                print_progress(&mut reported, done, total);
                true
            })?;
            say_left_out(&stats);
            println!("game.pak: {size} bytes");
            Ok(ExitCode::SUCCESS)
        }
        [command] if command == "room" => {
            println!("{}", nebula_import::ROOM_NEEDED);
            Ok(ExitCode::SUCCESS)
        }
        [command, plan, option, output] if command == "overlay" && option == "--output" => {
            let (stats, failed) = cook::overlay::cook_plan(Path::new(plan), Path::new(output))?;
            for (path, reason) in &failed {
                println!("LEFT OUT {path}: {reason}");
            }
            println!("{}", stats.summary());
            Ok(ExitCode::SUCCESS)
        }
        [command, input] if command == "collision-proof" => {
            let (models, leaves) = cook::kcl::prove_disc(Path::new(input))?;
            println!("collision models proved: {models}, octree leaves agreeing: {leaves}");
            Ok(ExitCode::SUCCESS)
        }
        [command, luma, version] if command == "luma-target" => luma_target(luma, version, true),
        [command, luma, version, option] if command == "luma-target" && option == "--no-dev-mode" => luma_target(luma, version, false),
        [command, input, output] if command == "movie" => movie(input, None, output),
        [command, input, audio, output] if command == "movie" => movie(input, Some(audio), output),
        [command, input, output] if command == "programs" => {
            cook::programs::write_set(Path::new(input), Path::new(output))?;
            Ok(ExitCode::SUCCESS)
        }
        [command, input, option, output] if command == "cook" && option == "--output" => {
            println!("STEP 1/1 Cooking the game files");
            let mut reported = 0u64;
            let stats = cook::cook_content(Path::new(input), Path::new(output), &mut |done, total| {
                print_progress(&mut reported, done, total);
                true
            })?;
            // Each file the store leaves out, named with why, so each can be checked against what the game opens.
            let mut left_out = stats.left_out.clone();
            left_out.sort();
            for item in &left_out {
                println!("LEFT OUT {}: {}", item.path, luma_validate::phrase(item.why, "UsEnglish"));
            }
            say_left_out(&stats);
            println!("{}", stats.summary());
            Ok(ExitCode::SUCCESS)
        }
        _ => bail!("these are not a command it knows: nebula-import --help lists each"),
    }
}

/// Says when a store has no surfaces' section (cook::Stats::surfaces): the enhanced and the traced picture then go without
/// its skies and its records. A disc of another region has none; the American one always does.
fn say_left_out(stats: &cook::Stats) {
    if let Some(why) = &stats.surfaces {
        println!("LEFT OUT the surfaces' section: {why}");
    }
    if !stats.lacking.is_empty() {
        let files: Vec<&str> = stats.lacking.iter().map(String::as_str).collect();
        println!(
            "LEFT OUT {} stage files this disc does not have: {}. Those places have no water or sky and cannot be played. \
             Make the game file again from a complete copy of your disc.",
            files.len(),
            files.join(", ")
        );
    }
}

/// `nebula-import luma-target`: target.json and capabilities.json from the luma folder's own files, read as LumaLink
/// reads them (Names::from_rows_folder), so the two never say more than the folder holds.
fn luma_target(luma: &OsString, version: &OsString, dev_mode: bool) -> Result<ExitCode> {
    use luma_validate::names::Names;
    let luma = Path::new(luma);
    let version = version.to_string_lossy();
    let Some(nebula) = luma_validate::semver::Version::parse(&version) else { bail!("{version} is not a version") };
    // LUMA_API, from the self-description the folder ships.
    let self_path = luma.join("smg_game.luma-self.json");
    let self_bytes = std::fs::read(&self_path).map_err(|e| anyhow::anyhow!("{}: {e}", self_path.display()))?;
    let root = luma_validate::json::parse(&self_bytes).map_err(|e| anyhow::anyhow!("{}: line {}: {}", self_path.display(), e.pos.line, e.what))?;
    let Some(api) = root.get("module").and_then(|m| m.get("luma_api")).and_then(|v| v.as_i64()).filter(|n| (1..=u32::MAX as i64).contains(n)) else {
        bail!("{}: no module.luma_api", self_path.display())
    };
    let mut names = Names::from_rows_folder(luma, api as u32).map_err(|e| anyhow::anyhow!("{e}"))?;
    if names.renderer_features.is_none() && root.get("renderer").is_some() {
        names.renderer_features = Some(luma_validate::names::renderer_features_from_json(&self_bytes).map_err(|e| anyhow::anyhow!("{}: {e}", self_path.display()))?);
    }
    let Some(services) = names.services.as_ref() else { bail!("{} has no {}", luma.display(), luma_validate::names::SERVICES_FILE) };
    // LumaKit's version, from the shipped kit's own luma.json.
    let kit = luma.join("mods").join("lumakit.luma");
    let lumakit = kit.is_file().then(|| {
        let input = luma_validate::Input { source: luma_validate::Source::File(&kit), game: None, installed: &[], platforms: &[], options: None, position: None };
        luma_validate::validate(&input).about.map(|a| a.version.to_string())
    });
    let lumakit = lumakit.flatten();
    let input = luma_validate::target::TargetInput {
        nebula: &nebula,
        store: (cook::store::VERSION, cook::store::MINOR),
        lumakit: lumakit.as_deref(),
        services,
        renderer_features: names.renderer_features.as_ref(),
        api: api as u32,
        dev_mode,
    };
    std::fs::write(luma.join("target.json"), luma_validate::target::target_json(&input))?;
    std::fs::write(luma.join("capabilities.json"), luma_validate::target::capabilities_json(&input))?;
    println!("luma-target: Nebula {nebula}, LumaCore {}, {} services", luma_validate::target::lumacore_api(services, api as u32), services.rows.len());
    Ok(ExitCode::SUCCESS)
}

/// `nebula-import movie`: the cooked movie written to `output`, and what it is.
fn movie(input: &OsString, audio: Option<&OsString>, output: &OsString) -> Result<ExitCode> {
    let name = |path: &OsString| Path::new(path).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
    let sound = match audio {
        Some(path) => Some((name(path), std::fs::read(path)?)),
        None => None,
    };
    let video = name(input);
    let cooked = cook::movie_cook::cook_file(&video, std::fs::read(input)?, sound.as_ref().map(|(n, b)| (n.as_str(), b.clone())));
    let (nmov, facts) = cooked.map_err(|error| match cook::refuse::refusal_of(&error) {
        Some(finding) => anyhow::anyhow!(luma_validate::reason(finding, "UsEnglish")),
        None => error,
    })?;
    std::fs::write(output, &nmov)?;
    println!(
        "{}: {} x {}, {} frames at {:.3} a second ({:.1} s), sound {:.1} s",
        name(output),
        facts.width,
        facts.height,
        facts.frames,
        facts.rate,
        facts.seconds,
        facts.audio_seconds
    );
    Ok(ExitCode::SUCCESS)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn words(line: &str) -> Vec<OsString> {
        line.split(' ').map(OsString::from).collect()
    }

    #[test]
    fn workers_is_taken_from_among_a_cooking_commands_options() {
        for (line, rest, workers) in [
            ("import disc.iso --output out", "import disc.iso --output out", None),
            ("import --workers 4 disc.iso --output out", "import disc.iso --output out", Some(4)),
            ("import disc.iso --workers 4 --output out", "import disc.iso --output out", Some(4)),
            ("overlay plan --output file --workers 64", "overlay plan --output file", Some(64)),
            ("cook folder --output --workers", "cook folder --output --workers", None),
            ("identify --workers 4", "identify --workers 4", None),
        ] {
            assert_eq!(take_workers(&words(line)).unwrap(), (words(rest), workers), "{line}");
        }
        for (line, said) in [
            ("import d --output o --workers 0", "--workers takes one whole number from 1 to 64, not \"0\""),
            ("import d --output o --workers 65", "--workers takes one whole number from 1 to 64, not \"65\""),
            ("import d --output o --workers all", "--workers takes one whole number from 1 to 64, not \"all\""),
            ("import d --output o --workers", "--workers takes one whole number from 1 to 64"),
            ("cook d --workers 2 --output o --workers 3", "--workers takes one whole number from 1 to 64, once"),
        ] {
            assert_eq!(take_workers(&words(line)).unwrap_err().to_string(), said, "{line}");
        }
    }
}
