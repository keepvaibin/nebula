//! The census's tests (rt_census.rs): the shipped tables against data/rt_census.tsv, a whole cook's census against it
//! (ignored: it needs a cook's `nebula-import rt-census` file), and the dumps the particle and stage censuses are made
//! from (ignored: they need a cooked pak).

use super::super::hit_record::{self, Class, ReviewTable, WaterTable};
use super::super::rt_data::{self, Table};
use super::*;
use std::collections::{BTreeMap, BTreeSet};

const CENSUS: &str = include_str!("../../data/rt_census.tsv");
const STAGE_LIST: &str = include_str!("../../data/rt_census_stages.txt");
const MATERIALS: &str = include_str!("../../data/rt_materials.tsv");
const GLOW: &str = include_str!("../../data/rt_glow.tsv");
const WATER: &str = include_str!("../../data/rt_water.tsv");

/// A table's rows after its header, each split at its tabs (`#` and empty lines skipped), with its line.
fn table_rows(text: &str) -> (Vec<&str>, Vec<(usize, Vec<&str>)>) {
    let mut lines = text.lines().enumerate().map(|(i, l)| (i + 1, l.trim_end_matches('\r'))).filter(|(_, l)| !l.trim().is_empty() && !l.starts_with('#'));
    let head = lines.next().map(|(_, l)| l.split('\t').collect()).unwrap_or_default();
    (head, lines.map(|(i, l)| (i, l.split('\t').collect())).collect())
}

/// The census: each pair's family, and each model's materials.
fn census() -> (BTreeMap<(String, String), String>, BTreeMap<String, BTreeSet<String>>) {
    let (head, rows) = table_rows(CENSUS);
    assert_eq!(head, ["model", "material", "family"]);
    let mut families = BTreeMap::new();
    let mut models: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for (line, c) in rows {
        assert_eq!(c.len(), 3, "rt_census.tsv line {line}");
        assert!(families.insert((c[0].to_string(), c[1].to_string()), c[2].to_string()).is_none(), "rt_census.tsv line {line}: twice");
        models.entry(c[0].to_string()).or_default().insert(c[1].to_string());
    }
    (families, models)
}

fn family<'a>(families: &'a BTreeMap<(String, String), String>, name: &'a str) -> impl Iterator<Item = (&'a str, &'a str)> + 'a {
    families.iter().filter(move |(_, f)| f.as_str() == name).map(|((m, n), _)| (m.as_str(), n.as_str()))
}

fn name_matches(pattern: &str, name: &str) -> bool {
    match pattern.strip_suffix('*') {
        Some(head) => name.to_ascii_lowercase().starts_with(&head.to_ascii_lowercase()),
        None => pattern.eq_ignore_ascii_case(name),
    }
}

/// The glow table's rows: key (a model, model/material, or class:kind) to strength.
fn glows() -> BTreeMap<String, f32> {
    let mut out = BTreeMap::new();
    for line in GLOW.lines().map(|l| l.trim_end_matches('\r')).filter(|l| !l.trim().is_empty() && !l.starts_with('#')) {
        let c: Vec<&str> = line.split('\t').collect();
        assert_eq!(c.len(), 3, "rt_glow.tsv {line:?}: a key, a colour and a strength, nothing more");
        let colour: Vec<f32> = c[1].split_whitespace().filter_map(|v| v.parse().ok()).collect();
        assert!(c[1] == "own" || colour.len() == 3 && colour.iter().all(|v| (0.0..=1.0).contains(v)), "rt_glow.tsv {line:?}: colour");
        let strength: f32 = c[2].trim().parse().unwrap_or_else(|_| panic!("rt_glow.tsv {line:?}: strength"));
        assert!(out.insert(c[0].trim().to_string(), strength).is_none(), "rt_glow.tsv {line:?}: a second row for its key is never read");
    }
    out
}

fn glow_of(glows: &BTreeMap<String, f32>, model: &str, material: &str) -> Option<f32> {
    let key = format!("{model}/{}", material.to_ascii_lowercase());
    glows.get(&key).or_else(|| glows.get(model)).copied()
}

/// 1. Every table's columns are known, given once and each read (rt_materials.tsv's reserved ones said so), and every
/// row names a model and material the game has: none is dead.
#[test]
fn the_tables_columns_are_known_once_read_and_no_row_is_dead() {
    let (_, models) = census();
    let (head, rows) = table_rows(MATERIALS);
    let head: Vec<String> = head.iter().map(|h| h.trim().to_ascii_lowercase().replace('_', " ")).collect();
    assert_eq!(head, hit_record::REVIEW_COLUMNS, "rt_materials.tsv's header is the review's columns, each once");
    // Every column the header names is one the cook applies (REVIEW_COLUMNS; debake by debake.rs, note for people);
    // a column no row sets yet (through: by name today) is an override a pack may use, not a dead one.
    for reserved in RESERVED_COLUMNS {
        assert!(head.iter().any(|h| h == reserved), "{reserved} is a column");
    }
    for (line, c) in &rows {
        assert!(c.len() <= head.len(), "rt_materials.tsv line {line}: more cells than columns");
        let names = models.get(&c[0].to_ascii_lowercase());
        assert!(names.is_some_and(|n| n.iter().any(|n| name_matches(c[1], n))), "rt_materials.tsv line {line}: {} {} is no material of the game", c[0], c[1]);
    }
    for key in glows().keys().filter(|k| !k.starts_with("class:")) {
        let found = match key.split_once('/') {
            Some((m, n)) => models.get(m).is_some_and(|names| names.iter().any(|x| x.eq_ignore_ascii_case(n))),
            None => models.contains_key(key),
        };
        assert!(found, "rt_glow.tsv {key}: no model or material of the game");
    }
    let water = WaterTable::parse(WATER).unwrap();
    let mut seen = BTreeSet::new();
    for row in &water.0 {
        assert!(seen.insert((row.model.clone(), row.material.clone())), "rt_water.tsv {} {}: twice", row.model, row.material);
        let names = models.get(&row.model.to_ascii_lowercase());
        assert!(names.is_some_and(|n| n.iter().any(|n| name_matches(&row.material, n))), "rt_water.tsv {} {}: no material of the game", row.model, row.material);
    }
    let (stages, effects) = (table_rows(rt_data::STAGES), table_rows(rt_data::EFFECTS));
    assert!(rt_data::parse(Table::Stages, rt_data::STAGES, "rt_stages.tsv", false).is_ok() && !stages.1.is_empty());
    assert!(rt_data::parse(Table::Effects, rt_data::EFFECTS, "rt_effects.tsv", false).is_ok() && !effects.1.is_empty());
}

/// 2. Fire and lava: no row makes a fire being a metal; Li'l Cinder is self-lit and a light.
#[test]
fn fire_and_lava_are_never_metal() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let glows = glows();
    for (model, material) in family(&families, "fire or lava") {
        let row = review.merged(model, material);
        assert!(row.as_ref().and_then(|r| r.class) != Some(Class::Metal), "{model} {material}: fire as a metal");
        assert!(row.as_ref().and_then(|r| r.metal).is_none_or(|m| m == 0.0), "{model} {material}: fire with metal {:?}", row.and_then(|r| r.metal));
    }
    let cinder = review.merged("meramera", "MiniIga23:MiniIga7:lambert20_v").unwrap();
    assert_eq!((cinder.class, cinder.metal), (Some(Class::Emissive), Some(0.0)));
    assert!(glow_of(&glows, "meramera", "MiniIga23:MiniIga7:lambert20_v").is_some_and(|g| g > 0.0), "Li'l Cinder lights what is near it");
    for (model, material, why) in NOT_FIRE {
        assert_eq!(families.get(&(model.to_string(), material.to_string())).map(String::as_str), Some("fire or lava"), "{model} {material} ({why})");
    }
}

/// 3. Crystal cages: their painted highlight left to the game over the traced glass, their dust layers left out while
/// tracing; clear crystal and ice keep
/// 0.15 of their art's tint at most (the Ice Flower's forms excepted: ICE_FORMS), a shell (thickness 0: its two walls
/// take the colour once, not along a body's way) 0.35, a Star Bit crystal's body (CRYSTAL_BODIES) exactly
/// CRYSTAL_BODY_TINT.
#[test]
fn crystal_cage_shells_are_hidden_and_clear_bodies_keep_little_tint() {
    let (families, models) = census();
    let review = ReviewTable::shipped();
    let mut cages = 0;
    for (model, names) in models.iter().filter(|(m, _)| m.starts_with("crystalcage") || m.starts_with("crystalbox")) {
        for name in names.iter().filter(|n| n.starts_with("HiLightMat") || n.starts_with("DustMat")) {
            cages += 1;
            let row = review.merged(model, name);
            if name.starts_with("HiLightMat") {
                assert!(row.as_ref().is_some_and(|r| r.traced_raster && r.traced_hidden != Some(true)), "{model} {name}: a cage's highlight not left to the game");
            } else {
                assert_eq!(row.and_then(|r| r.traced_hidden), Some(true), "{model} {name}: a cage's dust drawn while tracing");
            }
        }
    }
    assert!(cages >= 40, "the cages' layers: {cages}");
    for (model, material) in families.keys() {
        let Some(row) = review.merged(model, material) else { continue };
        let clear = row.class == Some(Class::Glass) || row.ior.is_some_and(|i| i >= 1.7 || (1.30..=1.32).contains(&i));
        if clear && CRYSTAL_BODIES.contains(&model.as_str()) && material.starts_with("IndTex") {
            assert_eq!(row.tint_keep, Some(CRYSTAL_BODY_TINT), "{model} {material}: a Star Bit crystal keeps {CRYSTAL_BODY_TINT} of its colour");
        } else if clear && !ICE_FORMS.contains(&model.as_str()) {
            let most = if row.thickness == Some(0.0) { 0.35 } else { 0.15 };
            assert!(row.tint_keep.is_none_or(|t| t <= most), "{model} {material}: clear glass keeps {:?} of its tint", row.tint_keep);
        }
    }
}

/// 4. Falls: every waterfall is foam (by its name or its row), and every back-face sheet of a fall is its front's
/// twin (rt_water.tsv twin_backface), left out of the traced scene.
#[test]
fn falls_are_foam_and_their_back_faces_are_twins() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let water = WaterTable::shipped();
    let mut falls = 0;
    for (model, material) in family(&families, "waterfall or foam") {
        falls += 1;
        // A row's class stands over the name's: it must be foam; with none, the name must say a fall or foam.
        let foam = review.merged(model, material).and_then(|r| r.class).map_or(hit_record::foam_or_fall(material), |c| c == Class::WaterFoam);
        assert!(foam, "{model} {material}: a fall that is not foam");
        if material.to_ascii_lowercase().contains("backface") {
            assert!(water.row_for(model, material).is_some_and(|r| r.twin_backface), "{model} {material}: a fall's back face not its front's twin");
        }
    }
    assert!(falls >= 15, "the falls: {falls}");
}

/// 5. Every painted shell (a highlight, a fake reflection, a screen warp) is left out while tracing (hidden, or left to
/// the game over the traced picture: `traced` raster) or kept with its reason (KEPT_SHELLS).
#[test]
fn every_painted_shell_is_hidden_or_kept_for_a_reason() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    for (model, material) in family(&families, "highlight or sheen shell") {
        let hidden = review.merged(model, material).is_some_and(|r| r.traced_hidden == Some(true) || r.traced_raster);
        let kept = KEPT_SHELLS.iter().any(|(m, n, _)| *m == model && *n == material);
        assert!(hidden != kept, "{model} {material}: a shell neither hidden nor kept, or both");
    }
    let black_hole = review.merged("blackhole", "BKMat").unwrap();
    assert!(black_hole.traced_lens, "the black hole's core bends the rays");
}

/// 6. Every stage the game loads has its row, every number given and in its bounds: no air under a space sky, no
/// day's sky light on a dark one; no row for a stage the game does not load.
#[test]
fn every_stage_has_a_row_with_every_number_in_bounds() {
    let parsed = rt_data::parse(Table::Stages, rt_data::STAGES, "rt_stages.tsv", false).unwrap();
    let (head, list) = table_rows(STAGE_LIST);
    assert_eq!(head, ["stage", "sky"]);
    assert_eq!(list.len(), 48, "the stages the game loads");
    let number = |row: &rt_data::Row, column: &str| -> f32 {
        parsed.cell(row, column).parse().unwrap_or_else(|_| panic!("{}: {column} {:?}", row.cells[0], parsed.cell(row, column)))
    };
    for (_, cells) in &list {
        let (stage, skies) = (cells[0], cells.get(1).copied().unwrap_or(""));
        let row = parsed.find(stage).unwrap_or_else(|| panic!("{stage}: no row, the renderer's defaults"));
        assert!(!parsed.cell(row, "sun").is_empty(), "{stage}: sun");
        for column in ["sun gain", "sun size", "ambient gain", "sky gain", "exposure low", "exposure high", "air", "water clear"] {
            number(row, column);
        }
        assert!(number(row, "exposure high") >= number(row, "exposure low"), "{stage}: exposure");
        let skies: Vec<&str> = skies.split_whitespace().collect();
        if !skies.is_empty() && skies.iter().all(|s| SPACE_SKIES.contains(s)) {
            assert_eq!(number(row, "air"), 0.0, "{stage}: air under a space sky ({skies:?})");
        }
        if skies.iter().any(|s| DARK_SKIES.contains(s)) {
            assert!(number(row, "sky gain") <= 1.5, "{stage}: a dark sky lit as day");
        }
        assert!(!parsed.cell(row, "note").is_empty(), "{stage}: a row says why its numbers are so");
    }
    let names: BTreeSet<String> = list.iter().map(|(_, c)| c[0].to_ascii_lowercase()).collect();
    for row in &parsed.rows {
        assert!(names.contains(&row.cells[0].to_ascii_lowercase()), "{}: no stage the game loads", row.cells[0]);
    }
}

/// 7. A whole cook's records (the rows `nebula-import rt-census` writes, NEBULA_RT_CENSUS naming the file) against the census: the same pairs, and each family as it
/// must be in the cook's own classes and flags.
#[test]
#[ignore]
fn the_cooks_census_keeps_every_family_as_it_must_be() {
    let Some(path) = std::env::var_os("NEBULA_RT_CENSUS") else { panic!("NEBULA_RT_CENSUS names the file a cook wrote") };
    let text = std::fs::read_to_string(path).unwrap();
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let mut cooked: BTreeMap<(String, String), Vec<String>> = BTreeMap::new();
    for line in text.lines() {
        let c: Vec<String> = line.split('\t').map(str::to_string).collect();
        if c.len() >= 25 && c[0] != "NebulaPlaceholder" {
            cooked.entry((c[0].clone(), c[1].clone())).or_insert(c);
        }
    }
    let (want, got): (BTreeSet<_>, BTreeSet<_>) = (families.keys().collect(), cooked.keys().collect());
    assert_eq!(want.difference(&got).count() + got.difference(&want).count(), 0, "the census's pairs and the cook's: {:?} {:?}",
               want.difference(&got).take(5).collect::<Vec<_>>(), got.difference(&want).take(5).collect::<Vec<_>>());
    // Columns: 2 class, 7 tint keep, 13 hidden, 14 lens, 15 drawn sheen, 17 twin backface, 19 glow strength.
    let (mut faults, mut checked) = (Vec::new(), 0usize);
    for ((model, material), f) in &families {
        let c = &cooked[&(model.clone(), material.clone())];
        let (class, glow) = (c[2].as_str(), c[19].parse::<f32>().unwrap_or(0.0));
        let pair = format!("{model} {material}");
        checked += 1;
        let not_fire = NOT_FIRE.iter().any(|(m, n, _)| m == model && n == material);
        match f.as_str() {
            "fire or lava" if class == "metal" => faults.push(format!("{pair}: fire as a metal")),
            "fire or lava" if !not_fire && !matches!(class, "emissive" | "painted") && glow == 0.0 => faults.push(format!("{pair}: fire neither self-lit nor a light ({class})")),
            // A sheen shell is left out while tracing, or left to the game over the traced picture (its review row's
            // traced raster, as a crystal cage's highlight: test 3), or one of KEPT_SHELLS.
            "highlight or sheen shell" if c[13] != "1" && !review.merged(model, material).is_some_and(|r| r.traced_raster) && !KEPT_SHELLS.iter().any(|(m, n, _)| m == model && n == material) => faults.push(format!("{pair}: a shell drawn")),
            "painted sheen over a body" if c[15] != "1" => faults.push(format!("{pair}: a sheen not drawn over its body")),
            "waterfall or foam" if class != "water_foam" => faults.push(format!("{pair}: a fall as {class}")),
            "black hole core" if c[14] != "1" => faults.push(format!("{pair}: a black hole with no lens")),
            _ => {}
        }
        if f == "waterfall or foam" && material.to_ascii_lowercase().contains("backface") && c[17] != "1" {
            faults.push(format!("{pair}: a fall's back face not a twin"));
        }
        let crystal = CRYSTAL_BODIES.contains(&model.as_str()) && material.starts_with("IndTex");
        // As test 3: a shell (6: thickness 0, its two walls take the colour once) 0.35, a body 0.15.
        let most = if crystal { CRYSTAL_BODY_TINT } else if c[6].parse::<f32>().is_ok_and(|t| t == 0.0) { 0.35 } else { 0.15 };
        if matches!(class, "glass" | "translucent" | "water") && !ICE_FORMS.contains(&model.as_str()) && c[7].parse::<f32>().is_ok_and(|t| t > most) {
            faults.push(format!("{pair}: {class} keeps {} of its tint", c[7]));
        }
        if (c[13] == "1" || c[14] == "1") && glow != 0.0 {
            faults.push(format!("{pair}: left out while tracing, yet a light"));
        }
    }
    assert!(faults.is_empty(), "{} of {checked} pairs:\n{}", faults.len(), faults.join("\n"));
}

mod dump {
    use crate::cook::{effects, particle_json, particles, store};

    /// The game's particles written one JSON line each to NEBULA_RT_PARTICLE_CENSUS, from the cooked pak NEBULA_RT_PAK
    /// (`cargo test -- --ignored particle_census`): the census of rt_effects.tsv's rows is made from it.
    #[test]
    #[ignore]
    fn particle_census() {
        let (Some(pak), Some(out)) = (std::env::var_os("NEBULA_RT_PAK"), std::env::var_os("NEBULA_RT_PARTICLE_CENSUS")) else {
            panic!("NEBULA_RT_PAK and NEBULA_RT_PARTICLE_CENSUS name the cooked pak and the census file");
        };
        let pak = std::path::PathBuf::from(pak);
        let ir = particles::read_nptc(&store::read_file(&pak, effects::PARTICLES).unwrap()).unwrap();
        let names = particle_json::names_index(&store::read_file(&pak, effects::PARTICLE_NAMES).unwrap()).unwrap();
        let all = effects::extract(&ir, &names, &|_| true);
        let mut text = String::new();
        for (name, particle) in all["replace"].as_object().unwrap() {
            text.push_str(&serde_json::json!({ "name": name, "particle": particle }).to_string());
            text.push('\n');
        }
        std::fs::write(out, text).unwrap();
    }

    /// The game's stages (a galaxy the game loads has its StageData/<name>/<name>Scenario.arc) and their zones, one a
    /// line, written to NEBULA_RT_STAGE_CENSUS from the cooked pak NEBULA_RT_PAK
    /// (`cargo test -- --ignored stage_census`): rt_stages.tsv's coverage is checked against it.
    #[test]
    #[ignore]
    fn stage_census() {
        let (Some(pak), Some(out)) = (std::env::var_os("NEBULA_RT_PAK"), std::env::var_os("NEBULA_RT_STAGE_CENSUS")) else {
            panic!("NEBULA_RT_PAK and NEBULA_RT_STAGE_CENSUS name the cooked pak and the census file");
        };
        // Each stage folder and what it holds at its top (the pak holds a stage's archives as folders), and the words
        // its tables hold (object and zone names are their ASCII cells).
        type Set = std::collections::BTreeSet<String>;
        let mut tops: std::collections::BTreeMap<String, Set> = Default::default();
        let mut words: std::collections::BTreeMap<String, Set> = Default::default();
        store::visit_folder(&std::path::PathBuf::from(pak), "StageData", &mut |relative, bytes| {
            let mut parts = relative.split('/');
            let (Some(folder), Some(next)) = (parts.next(), parts.next()) else { return };
            tops.entry(folder.to_string()).or_default().insert(next.to_ascii_lowercase());
            let base = folder.strip_suffix("Map").or(folder.strip_suffix("Scenario")).unwrap_or(folder).to_string();
            let found = words.entry(base).or_default();
            for word in bytes.split(|b| !b.is_ascii_alphanumeric()).filter(|w| w.len() >= 3) {
                found.insert(String::from_utf8_lossy(word).into_owned());
            }
        })
        .unwrap();
        // A stage the game loads has its scenario table (<name>Scenario/scenariodata.bcsv); the stage is <name>, the
        // name the renderer finds its row by. Every other folder is a zone placed in a stage. Each line: the stage, then
        // the sky objects (a name ending in Sky, or a Vr dome) its own tables and its zones' tables place.
        let sky = |w: &String| w.ends_with("Sky") || (w.starts_with("Vr") || w.starts_with("VR")) && w.len() > 3;
        let text: String = tops
            .iter()
            .filter_map(|(name, top)| {
                let stage = name.strip_suffix("Scenario")?;
                if !top.contains("scenariodata.bcsv") {
                    return None;
                }
                let own = words.get(stage).cloned().unwrap_or_default();
                let mut skies: Set = own.iter().filter(|w| sky(w)).cloned().collect();
                for zone in own.iter().filter(|w| *w != stage && words.contains_key(*w)) {
                    skies.extend(words[zone].iter().filter(|w| sky(w)).cloned());
                }
                Some(format!("{stage}\t{}\n", skies.into_iter().collect::<Vec<_>>().join(" ")))
            })
            .collect();
        std::fs::write(out, text).unwrap();
    }
}
