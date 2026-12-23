//! The census's tests (rt_census.rs): the shipped tables against data/rt_census.tsv, a whole cook's census against it
//! (ignored: it needs a cook's `nebula-import rt-census` file), and the dumps the particle and stage censuses are made
//! from (ignored: they need a cooked pak).

use super::super::hit_record::{self, Class, ReviewTable, WaterTable};
use super::super::materials_table;
use super::super::rt_data::{self, Table};
use super::super::rt_measure;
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
        assert!(
            c.len() == 3 || c.len() == 4 && super::super::hit_record::parse_spot(c[3]).is_ok_and(|s| s.is_some()),
            "rt_glow.tsv {line:?}: a key, a colour, a strength and at most a spot, nothing more"
        );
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

/// Whether a family's pattern takes `name`: a trailing `*` the names that begin so, a trailing `?` one character
/// more, a leading `*` the names that end so, a `*` at both ends the names that hold it; whatever their case.
fn family_matches(pattern: &str, name: &str) -> bool {
    let (p, n) = (pattern.to_ascii_lowercase(), name.to_ascii_lowercase());
    if let Some(inner) = p.strip_prefix('*').and_then(|q| q.strip_suffix('*')) {
        n.contains(inner)
    } else if let Some(head) = p.strip_suffix('*') {
        n.starts_with(head)
    } else if let Some(head) = p.strip_suffix('?') {
        n.starts_with(head) && n.len() == p.len()
    } else if let Some(tail) = p.strip_prefix('*') {
        n.ends_with(tail)
    } else {
        p == n
    }
}

/// The census's pairs a family's patterns take.
fn in_family<'a>(families: &'a BTreeMap<(String, String), String>, patterns: &[(&str, &str)]) -> BTreeSet<(&'a str, &'a str)> {
    families
        .keys()
        .filter(|(m, n)| patterns.iter().any(|(pm, pn)| family_matches(pm, m) && family_matches(pn, n)))
        .map(|(m, n)| (m.as_str(), n.as_str()))
        .collect()
}

/// A family's members and their merged rows, each held to `recipe` (class and each number it gives) and not left out
/// while tracing (`hidden` false) or left out (`hidden` true); the faults, and how many members.
fn held_to(table: &ReviewTable, members: &BTreeSet<(&str, &str)>, recipe: &Recipe, label: &str) -> (Vec<String>, usize) {
    let mut faults = Vec::new();
    for &(model, material) in members {
        let Some(row) = table.merged(model, material) else {
            faults.push(format!("{label} {model} {material}: no row"));
            continue;
        };
        let same = |a: Option<f32>, b: Option<f32>| b.is_none() || a.is_some_and(|a| (a - b.unwrap()).abs() < 1e-6);
        let ok = row.class == Class::by_name(recipe.class)
            && same(row.roughness, recipe.roughness)
            && same(row.ior, recipe.ior)
            && same(row.tint_keep, recipe.tint_keep)
            && same(row.body, recipe.body)
            && row.metal.is_none_or(|m| m == 0.0 || recipe.class == "metal")
            && row.traced_hidden != Some(true)
            && !row.traced_raster
            && !row.traced_lens;
        if !ok {
            faults.push(format!(
                "{label} {model} {material}: {:?} roughness {:?} ior {:?} tint {:?} body {:?} metal {:?} hidden {:?} raster {}",
                row.class, row.roughness, row.ior, row.tint_keep, row.body, row.metal, row.traced_hidden, row.traced_raster
            ));
        }
    }
    (faults, members.len())
}

/// Each of a family's shells is left out while tracing (traced hidden), never drawn by the game over the picture.
fn hidden(table: &ReviewTable, members: &BTreeSet<(&str, &str)>, label: &str) -> Vec<String> {
    members
        .iter()
        .filter(|(m, n)| !table.merged(m, n).is_some_and(|r| r.traced_hidden == Some(true) && !r.traced_raster))
        .map(|(m, n)| format!("{label} {m} {n}: drawn while tracing"))
        .collect()
}

/// The most of its art's tint a clear thing keeps: a crystal (ior 1.7 or more) its recipe's, a shell (thickness 0) 0.35,
/// other glass and ice 0.15.
fn clear_tint_most(ior: Option<f32>, shell: bool) -> f32 {
    if ior.is_some_and(|i| i >= 1.7) {
        CRYSTAL.tint_keep.unwrap()
    } else if shell {
        0.35
    } else {
        0.15
    }
}

/// rt_materials.tsv's raw rows by their cells' names (the debake column is read by debake.rs, not the review).
fn material_rows() -> Vec<(usize, BTreeMap<&'static str, &'static str>)> {
    let (head, rows) = table_rows(MATERIALS);
    rows.into_iter().map(|(line, c)| (line, head.iter().zip(c.iter().chain(std::iter::repeat(&""))).map(|(h, v)| (*h, v.trim())).collect())).collect()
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

/// The effects table's rows by name: class, luminance, shape.
fn effect_rows() -> BTreeMap<String, (String, String, String)> {
    let (head, rows) = table_rows(rt_data::EFFECTS);
    let at = |name: &str| head.iter().position(|h| *h == name).unwrap_or_else(|| panic!("rt_effects.tsv has no {name} column"));
    let (class, luminance, shape) = (at("class"), at("luminance"), at("shape"));
    let cell = |c: &Vec<&str>, i: usize| c.get(i).map_or(String::new(), |s| s.to_ascii_lowercase());
    rows.iter().map(|(_, c)| (c[0].to_string(), (cell(c, class), cell(c, luminance), cell(c, shape)))).collect()
}

/// 1b. Bubbles (BUBBLE_SHAPE): every row the table draws as a bubble is a water effect named for a bubble, never a
/// fire's, never a light; at least BUBBLES_LEAST of them.
#[test]
fn every_bubble_row_is_a_water_bubble() {
    let rows = effect_rows();
    let mut faults = Vec::new();
    let mut count = 0;
    for (name, (class, luminance, shape)) in &rows {
        if shape != BUBBLE_SHAPE && shape != FILM_SHAPE {
            continue;
        }
        count += 1;
        let lower = name.to_ascii_lowercase();
        if !lower.contains(BUBBLE_WORD) || lower.contains("fire") || lower.contains("wind") || class != "water" || luminance.parse::<f32>().unwrap_or(1.0) != 0.0 {
            faults.push(format!("{name}: a bubble shape on {class} luminance {luminance}"));
        }
    }
    assert!(count >= BUBBLES_LEAST, "the bubbles: {count}");
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 1c. Bubbles by their sprites (ignored: NEBULA_RT_PARTICLE_CENSUS names particle_census's file): an effect is a bubble
/// row exactly where its name says bubble, its class is water and its sprite is a round water ball drawn as a billboard.
#[test]
#[ignore]
fn every_bubble_emitter_is_a_bubble_row() {
    let Some(path) = std::env::var_os("NEBULA_RT_PARTICLE_CENSUS") else { panic!("NEBULA_RT_PARTICLE_CENSUS names particle_census's file") };
    let rows = effect_rows();
    let mut faults = Vec::new();
    for line in std::fs::read_to_string(path).unwrap().lines() {
        let v: serde_json::Value = serde_json::from_str(line).unwrap();
        let name = v["name"].as_str().unwrap();
        let sprite = v["particle"]["textures"]["sprite"].as_str().unwrap_or("");
        let kind = v["particle"]["shape"]["type"].as_str().unwrap_or("");
        let Some((class, _, shape)) = rows.get(name) else { continue };
        let want = name.to_ascii_lowercase().contains(BUBBLE_WORD) && class == "water" && BUBBLE_SPRITES.contains(&sprite) && kind == "billboard";
        if want != (shape == BUBBLE_SHAPE || shape == FILM_SHAPE) {
            faults.push(format!("{name}: shape {shape:?}, sprite {sprite} {kind}, class {class}"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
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

/// The Dark Matter Plant's arrow walls are brick that no light leaves: as signs glowing at 45 they were flat sheets.
/// Each is one still picture of bricks and arrows (art=still): the green wall's arrows, at 1.1 of a brick tile, are laid
/// at 1 (finished.rs STILL_NEAR).
#[test]
fn the_arrow_walls_are_brick() {
    let table = include_str!("../../data/materials.tsv");
    for signature in ["f0c4ff47441f5106", "851debca4d768d66", "cc06ae809cec26d9", "bfbd5d97870b4ad2", "d27eb67603f6c573"] {
        let row = table.lines().find(|l| l.starts_with(signature)).unwrap_or_else(|| panic!("{signature}: no row"));
        assert_eq!(row.split('\t').collect::<Vec<_>>()[2..4], ["brick", "art=still"], "{row}");
    }
}

/// Marble planet's frame has no picture but a gold reflection: taken as its art it was a black metal. Its gold is by the
/// paint on its corners.
#[test]
fn the_marble_planet_frame_is_gold_by_its_paint() {
    let table = include_str!("../../data/materials.tsv");
    let row = table.lines().find(|l| l.starts_with("1fd64989974e89af\t\t")).expect("the frame's row");
    let cell: Vec<&str> = row.split('\t').collect();
    assert_eq!(cell[2], "gold", "{row}");
    assert!(cell[3].split(' ').any(|v| v == "f0=paint"), "{row}");
}

/// Freezeflame's cave slabs and walls show their tiles and cracks by the picture that pushes their painted reflection
/// about: traced without it they were flat pale plates.
#[test]
fn freezeflames_slabs_keep_their_tiles() {
    let table = include_str!("../../data/materials.tsv");
    for material in ["Surface_093_C_v", "Amarb01L_v", "Rock_015_C_v"] {
        let only = format!("icewaterupdownplanet/{material}");
        let row = table.lines().find(|l| l.split('\t').nth(1) == Some(&only)).unwrap_or_else(|| panic!("{only}: no row"));
        assert!(row.split('\t').nth(3).is_some_and(|set| set.split(' ').any(|v| v == "art=warp")), "{row}");
        // The cave's posts are brown stone: untinted they stood pale green-grey.
        assert_eq!(material == "Amarb01L_v", row.split('\t').nth(3).is_some_and(|set| set.contains("tint=0.55,0.32,0.2")), "{row}");
    }
}

/// Dark Matter's turning gratings and the spiked mines are painted by their pictures as they are, and the sand
/// planet's thorns are a dull steel.
#[test]
fn the_gratings_keep_their_paint_and_the_thorns_are_dull() {
    let review = ReviewTable::shipped();
    let row = |model, material| review.merged(model, material).unwrap_or_else(|| panic!("{model} {material}: no row"));
    assert_eq!(row("darkhopperrotatestepa", "Color01_v").colour, Some([1.0; 3]), "pink, purple, grey and brown, not olive");
    assert_eq!(row("spacemine", "Body_Mat").colour, Some([1.0; 3]), "green, grey and cream, not dark olive");
    assert_eq!(row("icemountainplanet", "Hyouga03_v").colour, None, "Freezeflame's tower: its own art, not a dark hand colour");
    assert!(row("flexiblesandplanet", "TogeMat_v").roughness.is_some_and(|r| r >= 0.4), "polished, they mirrored black space");
}

/// 3. Crystal cages: their dust and their painted sheen (the cyan the game adds) left out while tracing (AAA 12-10: no
/// raster row; the solid crystal's own mirror and refraction in its place); clear glass and ice keep 0.15 of their
/// art's tint at most, a crystal (ior 1.7 or more: CRYSTAL) its recipe's, a shell (thickness 0: its two walls take the
/// colour once) 0.35, ice floors (ICE) and the Ice Flower's forms (ICE_FORMS) 0.7.
#[test]
fn crystal_cage_shells_are_hidden_and_clear_bodies_keep_little_tint() {
    let (families, models) = census();
    let review = ReviewTable::shipped();
    let (mut sheens, mut dust) = (0, 0);
    for (model, names) in models.iter().filter(|(m, _)| m.starts_with("crystalcage") || m.starts_with("crystalbox")) {
        for name in names.iter().filter(|n| n.starts_with("HiLightMat")) {
            sheens += 1;
            let row = review.merged(model, name);
            assert!(row.as_ref().is_some_and(|r| r.traced_hidden == Some(true) && !r.traced_raster), "{model} {name}: a cage's sheen drawn");
        }
        for name in names.iter().filter(|n| n.starts_with("DustMat")) {
            dust += 1;
            let row = review.merged(model, name);
            assert!(row.as_ref().is_some_and(|r| r.traced_hidden == Some(true) && !r.traced_raster), "{model} {name}: a cage's dust drawn");
        }
    }
    assert!(sheens >= 40 && dust >= 2, "the cages' layers: {sheens} sheens, {dust} dust");
    let ice = in_family(&families, &ICE_FLOORS);
    // The water globes' tint is held exactly by WATER_GLOBE: their colour is the water law's per WATER_GLOBE_THICKNESS,
    // not a solid glass's tint.
    // The water balls and the ice blocks are held exactly by those recipes too (m17).
    let water_globes: BTreeSet<_> = in_family(&families, &WATER_GLOBES).union(&in_family(&families, &WATER_BALLS)).copied().collect();
    let ice: BTreeSet<_> = ice.union(&in_family(&families, &ICE_BLOCKS)).copied().collect();
    // The crystal cages and the Beacon's green ring keep their own colour, held exactly by TINTED_CAGE and BEACON_RINGS.
    let tinted: BTreeSet<_> = in_family(&families, &TINTED_CAGES).union(&in_family(&families, &BEACON_RINGS)).copied().collect();
    for (model, material) in families.keys() {
        if tinted.contains(&(model.as_str(), material.as_str())) {
            continue;
        }
        let Some(row) = review.merged(model, material) else { continue };
        let clear = row.class == Some(Class::Glass) || row.ior.is_some_and(|i| i >= 1.7 || (1.30..=1.32).contains(&i));
        let water_globe = water_globes.contains(&(model.as_str(), material.as_str()));
        if !clear || water_globe || ICE_FORMS.contains(&model.as_str()) || ice.contains(&(model.as_str(), material.as_str())) {
            continue;
        }
        let most = clear_tint_most(row.ior, row.thickness == Some(0.0));
        assert!(row.tint_keep.is_none_or(|t| t <= most), "{model} {material}: clear glass keeps {:?} of its tint", row.tint_keep);
    }
}

/// Splash foam is wet (FOAM_SPLASHES: roughness in FOAM_ROUGHNESS).
#[test]
fn splash_foam_is_wet() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let foam = in_family(&families, &FOAM_SPLASHES);
    assert_eq!(foam.len(), FOAM_SPLASHES.len(), "each splash a material of the game");
    let faults: Vec<String> = foam
        .iter()
        .filter_map(|&(model, material)| {
            let row = review.merged(model, material)?;
            let ok = row.class == Some(Class::WaterFoam) && row.roughness.is_some_and(|r| (FOAM_ROUGHNESS.0..=FOAM_ROUGHNESS.1).contains(&r));
            (!ok).then(|| format!("splash {model} {material}: {:?} roughness {:?}", row.class, row.roughness))
        })
        .collect();
    assert!(faults.is_empty(), "{faults:#?}");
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
        let foam = review.merged(model, material).and_then(|r| r.class).map_or(hit_record::falling_water(material), |c| c == Class::WaterFoam);
        assert!(foam, "{model} {material}: a fall that is not foam");
        if material.to_ascii_lowercase().contains("backface") {
            assert!(water.row_for(model, material).is_some_and(|r| r.twin_backface), "{model} {material}: a fall's back face not its front's twin");
        }
    }
    assert!(falls >= 15, "the falls: {falls}");
}

/// 5. Every painted shell (a highlight, a fake reflection, a screen warp) is left out while tracing (hidden: no row is
/// left to the game's raster) or kept with its reason (KEPT_SHELLS).
#[test]
fn every_painted_shell_is_hidden_or_kept_for_a_reason() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    for (model, material) in family(&families, "highlight or sheen shell") {
        let hidden = review.merged(model, material).is_some_and(|r| r.traced_hidden == Some(true) && !r.traced_raster);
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
        for column in ["sun gain", "sun size", "ambient gain", "sky gain", "air", "water clear"] {
            number(row, column);
        }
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

/// 8. One row a material: no model and material named by two rows, and no cell of a pair set by two rows (a later row
/// would win field by field and the earlier one's cell would be dead: 338 such cells over 64 pairs before 12-09).
#[test]
fn no_pair_has_a_cell_set_twice() {
    let (families, _) = census();
    let rows = material_rows();
    let cells = ["class", "roughness", "metal", "ior", "thickness", "tint keep", "body", "shine", "emission", "traced", "kind", "through", "debake", "colour"];
    let mut keys = BTreeSet::new();
    for (line, row) in &rows {
        assert!(keys.insert((row["model"].to_ascii_lowercase(), row["material"].to_string())), "rt_materials.tsv line {line}: {} {} has a row before", row["model"], row["material"]);
    }
    let mut faults = Vec::new();
    for (model, material) in families.keys() {
        let set: Vec<&(usize, BTreeMap<&str, &str>)> =
            rows.iter().filter(|(_, r)| r["model"].eq_ignore_ascii_case(model) && name_matches(r["material"], material)).collect();
        for cell in cells {
            let lines: Vec<usize> = set.iter().filter(|(_, r)| r.get(cell).is_some_and(|v| !v.is_empty())).map(|(l, _)| *l).collect();
            if lines.len() > 1 {
                faults.push(format!("{model} {material}: {cell} set by lines {lines:?}"));
            }
        }
    }
    assert!(faults.is_empty(), "{} cells set twice:\n{}", faults.len(), faults.join("\n"));
}

/// 9. One gem family of two kinds (the owner's m16 order): every crystal that holds something clear cut crystal
/// (CLEAR_CRYSTAL, CLEAR_CRYSTALS), every other translucent jade (CRYSTAL), each a solid with its body inside, its skin a
/// crisp mirror, as thick as itself: no row gives a
/// thickness, the cook sets it by gem_thickness; never the shell hack of thickness 0, never a per-place body), its painted shells and the cages' sheens left out
/// (CRYSTAL_SHELLS, CRYSTAL_SHEENS); no crystal's layer the game's raster; and no glass outside the family a gem (an ior
/// in GEM_IOR_RANGE) or a crystal with a body.
#[test]
fn every_crystal_is_one_gemstone() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    assert!((JADE_BODY_RANGE.0..=JADE_BODY_RANGE.1).contains(&JADE_BODY), "the jade body {JADE_BODY}");
    assert!((CLEAR_BODY_RANGE.0..=CLEAR_BODY_RANGE.1).contains(&CLEAR_BODY), "the clear crystal's body {CLEAR_BODY}");
    assert!(CRYSTAL.ior.is_some_and(|i| (GEM_IOR_RANGE.0..=GEM_IOR_RANGE.1).contains(&i)) && CRYSTAL.body == Some(JADE_BODY), "the jade recipe");
    assert!(CLEAR_CRYSTAL.ior == CRYSTAL.ior && CLEAR_CRYSTAL.body == Some(CLEAR_BODY), "the clear crystal recipe");
    assert!(CLEAR_CRYSTAL.tint_keep.unwrap() < CRYSTAL.tint_keep.unwrap(), "a clear crystal paler than jade");
    let bodies = in_family(&families, &CRYSTAL_BODIES);
    let clear = in_family(&families, &CLEAR_CRYSTALS);
    let jade: BTreeSet<(&str, &str)> = bodies.difference(&clear).copied().collect();
    let (mut faults, count) = held_to(review, &jade, &CRYSTAL, "jade");
    let tinted = in_family(&families, &TINTED_CAGES);
    assert!(tinted.len() >= 9 && tinted.is_subset(&clear), "the tinted cages clear crystals: {}", tinted.len());
    let pale: BTreeSet<(&str, &str)> = clear.difference(&tinted).copied().collect();
    let (more, pale_count) = held_to(review, &pale, &CLEAR_CRYSTAL, "clear crystal");
    faults.extend(more);
    let (more, tinted_count) = held_to(review, &tinted, &TINTED_CAGE, "tinted cage");
    faults.extend(more);
    let clear_count = pale_count + tinted_count;
    // Jade 38 since gold6: the Astro core's four crystal shell materials show themselves, painted (CORE_SHELL_COATS).
    assert!(count + clear_count >= 110 && count >= 38 && clear_count >= 60, "the crystals: jade {count}, clear {clear_count}");
    assert!(clear.is_subset(&bodies), "every clear crystal a crystal");
    let cage_bodies = in_family(&families, &CAGE_BODIES);
    assert!(cage_bodies.len() >= 20 && cage_bodies.is_subset(&clear), "the cages' and boxes' bodies clear: {}", cage_bodies.len());
    let shells = in_family(&families, &CRYSTAL_SHELLS);
    assert!(shells.len() >= 15, "the crystals' shells: {}", shells.len());
    faults.extend(hidden(review, &shells, "crystal shell"));
    let sheens = in_family(&families, &CRYSTAL_SHEENS);
    assert!(sheens.len() >= 40, "the cages' sheens: {}", sheens.len());
    // A gem is as thick as itself: its closed solid's 3V/A, or an open sheet's wall, which the cook sets.
    assert_eq!(gem_thickness(84.0, true), 84.0, "a closed gem takes its measure");
    assert_eq!(gem_thickness(372.0, false), OPEN_GEM_THICKNESS, "an open sheet is a sheet, not half its bounds");
    assert_eq!(gem_thickness(0.0, true), OPEN_GEM_THICKNESS, "a closed gem with no volume is a sheet");
    assert!(OPEN_GEM_THICKNESS < 4.0, "an open gem under the tracer's thin-glass line (kThinGlass 4)");
    assert!(is_gem(true, CRYSTAL.ior.unwrap()) && !is_gem(true, 1.5) && !is_gem(false, 1.78), "a gem by its optics");
    for &(model, material) in &bodies {
        let thickness = review.merged(model, material).and_then(|r| r.thickness);
        if thickness.is_some() {
            faults.push(format!("crystal {model} {material}: a row's thickness {thickness:?}; a gem is as thick as itself"));
        }
    }
    faults.extend(hidden(review, &sheens, "crystal sheen"));
    for (model, material) in families.keys() {
        let Some(row) = review.merged(model, material) else { continue };
        let key = (model.as_str(), material.as_str());
        let glass = row.class == Some(Class::Glass);
        if glass && !bodies.contains(&key) && row.ior.is_some_and(|i| i >= GEM_IOR_RANGE.0) {
            faults.push(format!("{model} {material}: a gem's ior {:?} outside the gem family", row.ior));
        }
        if model.starts_with("crystal") && glass && !bodies.contains(&key) && row.body.is_some_and(|b| b > 0.0) {
            faults.push(format!("{model} {material}: a crystal with a body {:?} outside the gem family", row.body));
        }
        if model.starts_with("crystal") && row.traced_raster {
            faults.push(format!("{model} {material}: a crystal's layer left to the game's raster"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 10. One ice family (ICE): every ice floor clear frosted ice by the one recipe; the game's painted mirror view over
/// it left out (ICE_SHELLS: the traced reflection instead, Mario inverted in it); its frost cracks kept, painted over
/// it; Freezeflame's lake polished clear ice, its painted face left out, nothing of it the game's raster.
#[test]
fn every_ice_floor_is_one_clear_ice() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let floors = in_family(&families, &ICE_FLOORS);
    // A lake's body is held to its own mirror-ice recipe below (ICE_LAKE_METAL), the other floors to ICE.
    let lakes: BTreeSet<(&str, &str)> = ICE_LAKES.iter().map(|(m, b, ..)| (*m, *b)).collect();
    let plain: BTreeSet<(&str, &str)> = floors.difference(&lakes).copied().collect();
    let (mut faults, count) = held_to(review, &plain, &ICE, "ice");
    let (more, faces) = held_to(review, &in_family(&families, &ICE_FACES), &ICE_FACE, "ice face");
    faults.extend(more);
    let (more, sheets) = held_to(review, &in_family(&families, &ICE_SHEETS), &ICE_SHEET, "ice sheet");
    faults.extend(more);
    let blocks = in_family(&families, &ICE_BLOCKS);
    let (more, block_count) = held_to(review, &blocks, &ICE, "ice block");
    faults.extend(more);
    assert_eq!(block_count, ICE_BLOCKS.len(), "each ice block a material of the game");
    for &(model, material) in &blocks {
        if review.merged(model, material).is_some_and(|r| r.thickness.is_some()) {
            faults.push(format!("ice block {model} {material}: a thickness cell; a block is as thick as itself"));
        }
    }
    let block_sheens = in_family(&families, &ICE_BLOCK_SHEENS);
    assert_eq!(block_sheens.len(), ICE_BLOCK_SHEENS.len(), "each ice block's sheen a material of the game");
    faults.extend(hidden(review, &block_sheens, "ice block's sheen"));
    // 20: the Beacon's turning ring (astrorotatestepa/b Ice_v) left for a silvered pane (BEACON_RINGS, the owner 12-18).
    assert!(count + faces + sheets >= 20 && faces >= 2 && sheets >= 1, "the ice floors: {count}, faces {faces}, sheets {sheets}");
    let stones = in_family(&families, &STONE_NOT_CLEAR);
    assert_eq!(stones.len(), STONE_NOT_CLEAR.len(), "each stone a material of the game");
    let (more, _) = held_to(review, &stones, &STONE, "stone");
    faults.extend(more);
    for &(model, material) in &stones {
        let row = review.merged(model, material);
        let grey = row.as_ref().and_then(|r| r.colour).is_none_or(|c| super::super::material_marks::hue_saturation(c).1 <= STONE_SATURATION_MOST);
        if !grey || !row.as_ref().is_some_and(|r| !r.keep_program && r.thickness.is_none() && r.body.is_none()) {
            faults.push(format!("stone {model} {material}: not a stone's own grey, or a program or a clear thing's cells"));
        }
    }
    faults.extend(hidden(review, &in_family(&families, &ICE_SHELLS), "ice shell"));
    for (model, body, face, _) in ICE_LAKES {
        let b = review.merged(model, body);
        // The body: an ice floor (held to ICE above), a drawn sheet that keeps its program (the lake's own blue).
        let in_floors = floors.contains(&(model, body));
        let sheet = b.as_ref().is_some_and(|r| r.thickness == Some(0.0) && r.traced_hidden != Some(true) && !r.traced_raster && r.colour.is_none());
        if !in_floors || !sheet {
            faults.push(format!("ice lake {model} {body}: not a drawn ice sheet that keeps its program ({:?})",
                                b.map(|r| (r.class, r.thickness, r.traced_hidden, r.traced_raster, r.colour))));
        }
        // Its mirror-ice silver share: ICE's ior, tint and body, metal in ICE_LAKE_METAL at ICE_LAKE_ROUGHNESS.
        let b = review.merged(model, body);
        let mirror = b.as_ref().is_some_and(|r| {
            r.class == Some(Class::Glass) && r.ior == ICE.ior && r.tint_keep == ICE.tint_keep && r.body == ICE.body
                && r.roughness == Some(ICE_LAKE_ROUGHNESS) && r.metal.is_some_and(|m| (ICE_LAKE_METAL.0..=ICE_LAKE_METAL.1).contains(&m))
        });
        if !mirror {
            faults.push(format!("ice lake {model} {body}: no mirror-ice silver share ({:?})", b.map(|r| (r.class, r.metal, r.roughness, r.ior))));
        }
        // The face, the game's painted frost sheen, left out: the body's traced mirror stands for it.
        let f = review.merged(model, face);
        if !f.as_ref().is_some_and(|r| r.traced_hidden == Some(true) && !r.traced_raster) {
            faults.push(format!("ice lake {model} {face}: drawn ({:?})", f.map(|r| (r.class, r.traced_hidden, r.traced_raster))));
        }
    }
    for (model, material) in in_family(&families, &ICE_CRACKS) {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Painted) && r.traced_hidden != Some(true) && !r.traced_raster) {
            faults.push(format!("ice crack {model} {material}: not painted over the ice"));
        }
    }
    for (model, names) in census().1.iter().filter(|(m, _)| m.starts_with("iceringiceplanet")) {
        for name in names {
            if review.merged(model, name).is_some_and(|r| r.traced_raster) {
                faults.push(format!("{model} {name}: Freezeflame's lake left to the game's raster"));
            }
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// Zero unreviewed glass or water (the owner's m17 order): every pair the census files as crystal, glass or shell, or
/// as water (REVIEWED_FAMILIES), has a row: the review's (rt_materials.tsv) or the water table's (rt_water.tsv). None is
/// left to the cook's fallback (a matte dielectric of roughness 1, or a 0.45 translucent sheet): Rosalina's bedroom
/// dome and the kitchen window cooked matte, the water cannon's bullets a translucent sheet.
#[test]
fn every_glass_and_water_pair_has_a_row() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let water = WaterTable::parse(WATER).unwrap();
    let mut faults = Vec::new();
    let mut count = 0;
    for ((model, material), family) in &families {
        if !REVIEWED_FAMILIES.contains(&family.as_str()) {
            continue;
        }
        count += 1;
        let watered = water.0.iter().any(|w| w.model.eq_ignore_ascii_case(model) && name_matches(&w.material, material));
        let row = review.merged(model, material);
        if !watered && row.is_none() {
            faults.push(format!("{family}: {model} {material}: no row"));
        }
        if !watered && row.as_ref().is_some_and(|r| r.class == Some(Class::Dielectric) && r.roughness.is_none_or(|v| v >= 0.95)) {
            faults.push(format!("{family}: {model} {material}: a row that leaves it the fallback matte"));
        }
    }
    assert!(count >= 300, "the glass and water pairs: {count}");
    assert!(faults.is_empty(), "{} unreviewed:\n{}", faults.len(), faults.join("\n"));
}

/// 11. Glass spheres and domes (SPHERE): clear crisp glass by the one recipe, their painted inside and rim glow left out
/// (SPHERE_SHELLS): no opaque, painted or cloudy bubble.
#[test]
fn every_glass_sphere_is_clear() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let spheres = in_family(&families, &SPHERES);
    let voids = in_family(&families, &VOID_SPHERES);
    assert!(voids.len() == VOID_SPHERES.len() && voids.is_subset(&spheres), "each void sphere a sphere of the game");
    assert!((VOID_SPHERE_BODY_RANGE.0..=VOID_SPHERE_BODY_RANGE.1).contains(&VOID_SPHERE_BODY), "the void sphere's body {VOID_SPHERE_BODY}");
    let clear_spheres: BTreeSet<(&str, &str)> = spheres.difference(&voids).copied().collect();
    let (mut faults, count) = held_to(review, &clear_spheres, &SPHERE, "sphere");
    let (more, void_count) = held_to(review, &voids, &Recipe { body: Some(VOID_SPHERE_BODY), ..SPHERE }, "void sphere");
    faults.extend(more);
    assert_eq!(count + void_count, SPHERES.len(), "each sphere a material of the game");
    // Every hollow glass a thin double-faced shell, no body (HOLLOW_GLASS): the spheres, the glazed windows, the domes.
    let tinted: BTreeSet<(&str, &str)> = TINTED_PANES.iter().flat_map(|&(m, n, _)| in_family(&families, &[(m, n)])).collect();
    assert_eq!(tinted.len(), TINTED_PANES.len(), "each tinted pane a material of the game");
    let hollow: BTreeSet<_> =
        spheres.union(&in_family(&families, &GLAZED_WINDOWS)).copied().chain(in_family(&families, &GLASS_DOMES)).chain(tinted.iter().copied()).collect();
    assert!(hollow.len() >= SPHERES.len() + GLAZED_WINDOWS.len() + GLASS_DOMES.len() + TINTED_PANES.len(), "the hollow glass: {}", hollow.len());
    for &(model, material) in &hollow {
        let row = review.merged(model, material);
        let body = if voids.contains(&(model, material)) { Some(VOID_SPHERE_BODY) } else { HOLLOW_GLASS.body };
        let shell = row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Glass) && r.thickness == Some(HOLLOW_GLASS_THICKNESS) && r.body == body
                && r.ior == HOLLOW_GLASS.ior && r.roughness == HOLLOW_GLASS.roughness
        });
        if !shell {
            faults.push(format!("hollow glass {model} {material}: not a clear thin shell {:?}", row.map(|r| (r.class, r.thickness, r.body, r.ior, r.roughness))));
        }
    }
    let globes = in_family(&families, &WATER_GLOBES);
    let (globe_faults, globe_count) = held_to(review, &globes, &WATER_GLOBE, "water globe");
    for &(model, material) in &globes {
        let thickness = review.merged(model, material).and_then(|r| r.thickness);
        if thickness != Some(WATER_GLOBE_THICKNESS) {
            faults.push(format!("water globe {model} {material}: thickness {thickness:?}, not a ball of water {WATER_GLOBE_THICKNESS} deep"));
        }
    }
    assert_eq!(globe_count, WATER_GLOBES.len(), "each water globe a material of the game");
    faults.extend(globe_faults);
    let globe_shells = in_family(&families, &WATER_GLOBE_SHELLS);
    assert_eq!(globe_shells.len(), WATER_GLOBE_SHELLS.len(), "each globe's water shell a material of the game");
    faults.extend(hidden(review, &globe_shells, "water globe shell"));
    faults.extend(hidden(review, &in_family(&families, &SPHERE_SHELLS), "sphere shell"));
    let crystal_casts = in_family(&families, &CRYSTAL_CASTS);
    assert!(crystal_casts.len() >= CRYSTAL_CASTS.len(), "each crystal cast a material of the game");
    let casts = SPHERE_CASTS.iter().map(|&p| (p, SPHERE_CAST_HUE, SPHERE_CAST_SAT, "a light cyan cast"));
    let casts = casts.chain(WATER_GLOBES.iter().map(|&p| (p, WATER_GLOBE_HUE, WATER_GLOBE_SAT, "the water's cyan-blue")));
    let casts = casts.chain(crystal_casts.iter().map(|&p| (p, CRYSTAL_CAST_HUE, CRYSTAL_CAST_SAT, "a crystal's identity hue")));
    for ((model, material), hues, sats, what) in casts {
        let colour = review.merged(model, material).and_then(|r| r.colour);
        let ok = colour.is_some_and(|c| {
            let (hue, sat) = super::super::material_marks::hue_saturation(c);
            (hues.0..=hues.1).contains(&hue) && (sats.0..=sats.1).contains(&sat)
        });
        if !ok {
            faults.push(format!("{model} {material}: not {what} ({colour:?})"));
        }
    }
    for (model, material, tint) in SPHERE_TINTS {
        let got = review.merged(model, material).and_then(|r| r.tint_keep);
        if !got.is_some_and(|t| (t - tint).abs() < 1e-6) {
            faults.push(format!("sphere {model} {material}: tint {got:?}, its own {tint}"));
        }
    }
    assert_eq!(SPHERE_TINTS.len(), SPHERES.len(), "each sphere's tint");
    for (model, material, tint) in TINTED_PANES {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.tint_keep.is_some_and(|t| (t - tint).abs() < 1e-6) && r.colour.is_none() && !r.traced_raster && r.traced_hidden != Some(true)) {
            faults.push(format!("tinted pane {model} {material}: {:?}, its own tint {tint} over its own art", row.map(|r| (r.tint_keep, r.colour))));
        }
    }
    // Insect wings: a soft translucent membrane, never glass: no index, no thickness, no tint, the sun half through.
    let wings = in_family(&families, &INSECT_WINGS);
    let (more, wing_count) = held_to(review, &wings, &INSECT_WING, "insect wing");
    faults.extend(more);
    assert!(wing_count >= 6, "the insect wings: {wing_count}");
    for &(model, material) in &wings {
        let row = review.merged(model, material);
        let soft = row.as_ref().is_some_and(|r| {
            r.ior.is_none() && r.thickness.is_none() && r.tint_keep.is_none() && r.through.is_some_and(|t| (t - INSECT_WING_THROUGH).abs() < 1e-6)
        });
        if !soft {
            faults.push(format!("insect wing {model} {material}: not a soft membrane (no ior, thickness or tint; the sun {INSECT_WING_THROUGH} through)"));
        }
    }
    // Balls of water in the air: the water globe's optics, as thick as their solid; their painted rims left out.
    let balls = in_family(&families, &WATER_BALLS);
    let (more, ball_count) = held_to(review, &balls, &WATER_GLOBE, "water ball");
    faults.extend(more);
    assert_eq!(ball_count, WATER_BALLS.len(), "each water ball a material of the game");
    for &(model, material) in &balls {
        if review.merged(model, material).is_some_and(|r| r.thickness.is_some()) {
            faults.push(format!("water ball {model} {material}: a thickness cell; a ball is as thick as itself"));
        }
    }
    faults.extend(hidden(review, &in_family(&families, &WATER_BALL_HALOS), "water ball's rim"));
    // Water the game draws opaque: smooth water over its own colour.
    let coats = in_family(&families, &WATER_COATS);
    let (more, coat_count) = held_to(review, &coats, &WATER_COAT, "opaque water");
    faults.extend(more);
    assert!(coat_count >= 20, "the opaque water: {coat_count}");
    for &(model, material) in &spheres {
        let inside_out = SPHERE_SHELLS.iter().any(|(m, _)| *m == model);
        if inside_out && !review.merged(model, material).is_some_and(|r| r.thickness == Some(0.0)) {
            faults.push(format!("sphere {model} {material}: its inside left out, yet not a shell (thickness 0)"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// The words (in the art's names: English and the artists' romaji) of iron, steel, bolts, screws, nuts, rust, burnt and
/// dark metal and cannon iron: weathered hull iron.
const TIER_A_WEATHERED_WORDS: [&str; 17] = [
    "iron", "tetu", "tethu", "tetsu", "tekkotu", "steel", "bolt", "neji", "screw", "nut", "sabi", "rust", "burn", "kusizasi", "darkmetal",
    "cannonshell", "cannonball",
];

/// A Tier A material's finish: polished when the game paints it as a mirror (env_share at least TIER_A_MIRROR_SHARE),
/// else weathered when its name is of hull iron (TIER_A_WEATHERED_WORDS), else polished.
fn tier_a_finish(material: &str, env_share: f32) -> f32 {
    if env_share >= TIER_A_MIRROR_SHARE {
        return TIER_A_POLISHED;
    }
    let name = material.to_ascii_lowercase();
    if TIER_A_WEATHERED_WORDS.iter().any(|w| name.contains(w)) { TIER_A_WEATHERED } else { TIER_A_POLISHED }
}

/// Whether a material's name names a bare metal (NAMED_METAL_WORDS, gold aside: gold is warm).
fn names_a_metal(material: &str) -> bool {
    let name = material.to_ascii_lowercase();
    !name.contains("gold") && NAMED_METAL_WORDS.iter().any(|w| *w != "gold" && name.contains(w))
}

/// The paint colours a metal's name can carry (bluemetal_v, redmetal_v, yellowmetal_v, redtekkotu_v, PinkMetalMat_v):
/// a metal named for its paint is painted whatever its hue reads (yellow paint and brass share a hue).
const PAINT_COLOUR_WORDS: [&str; 7] = ["red", "blue", "green", "yellow", "purple", "pink", "orange"];

/// Whether a named metal is named for its paint's colour (PAINT_COLOUR_WORDS).
fn named_for_paint(material: &str) -> bool {
    let name = material.to_ascii_lowercase();
    names_a_metal(material) && PAINT_COLOUR_WORDS.iter().any(|w| name.contains(w))
}

/// The words of a material's name that name a bare metal: a row that sets the class of a pair the census files as
/// metal and named so makes it a metal (class metal, or a metal cell of 0.5 or more), unless PAINTED_OVER_METAL says
/// why not (AAA 12-10, the owner: never again a metal downgraded to match RT-off).
const NAMED_METAL_WORDS: [&str; 9] = ["gold", "silver", "platinum", "iron", "metal", "tetu", "tekkotu", "chain", "steel"];

/// 12. Three tiers of metal. Tier A: every row of class metal (and every gloss of metal 1) is metal 1 at one of Tier A's
/// two finishes, polished or weathered (weathered only by a hull iron's name: tier_a_finish), the named
/// ones of their kind (TIER_A), the bare metals restored (BARE_METALS) among them. Tier B (TIER_B_MEMBERS):
/// a satin coat, gloss metal 0, no metal kind (its art's colour); the clearcoats (CLEARCOAT_MEMBERS) crisp. No named
/// metal downgraded (NAMED_METAL_WORDS). Tier C (TIER_C_MEMBERS): a bright coat of kind art, self-lit, a light; the coins
/// and stars gleaming gold (GOLD_COLLECTIBLES, TIER_C_PROGRAM: metal GOLD_METAL), the purple coin anodized (PURPLE_METAL).
/// No Launch Star, Koopa shell, Luma or Polari a metal.
/// The painted-metal law reads metals alone: a glass row's metal is its back silvering, never paint over metal.
#[test]
fn a_silvered_pane_is_no_painted_metal() {
    use super::super::hit_record::Class;
    assert!(under_painted_metal_law(Class::Metal, 0.0));
    assert!(under_painted_metal_law(Class::Metal, 1.0));
    assert!(under_painted_metal_law(Class::Gloss, 0.5));
    assert!(!under_painted_metal_law(Class::Gloss, 0.4));
    assert!(!under_painted_metal_law(Class::Glass, BEACON_RING_METAL));
    assert!(!under_painted_metal_law(Class::Glass, MIRROR_FLOOR_METAL));
}

#[test]
fn metals_are_bare_painted_or_collectible() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let glows = glows();
    assert!((TIER_A_POLISHED_RANGE.0..=TIER_A_POLISHED_RANGE.1).contains(&TIER_A_POLISHED), "the polished finish {TIER_A_POLISHED}");
    assert!((TIER_A_WEATHERED_RANGE.0..=TIER_A_WEATHERED_RANGE.1).contains(&TIER_A_WEATHERED), "the weathered finish {TIER_A_WEATHERED}");
    // Painted metal, never bare: blue, red, green and purple paint is paint; grey, silver, gold, brass and copper are
    // metal, and the game's own gold art (gold_v, a pure yellow: a yellow paint shows by its name, named_for_paint);
    // yellow-green is paint; near black is no colour; a reviewed kind stands.
    for (paint, want) in [([0.06, 0.32, 0.54], true), ([0.27, 0.0, 0.0], true), ([0.33, 0.0, 0.68], true), ([0.50, 0.71, 0.0], true),
                          ([0.34, 0.33, 0.31], false), ([0.94, 0.84, 0.61], false), ([0.43, 0.28, 0.0], false), ([0.0, 0.0, 0.05], false),
                          ([0.457, 0.447, 0.031], false)] {
        assert_eq!(painted_not_bare(paint), want, "paint {paint:?}");
    }
    assert!(names_a_metal("bluemetal_v") && names_a_metal("iron_v") && names_a_metal("k_tetu_S_v") && !names_a_metal("goldmetal1_v") && !names_a_metal("lambert3_v"));
    assert!(named_for_paint("yellowmetal_v") && named_for_paint("redtekkotu_v") && !named_for_paint("whitemetal_v") && !named_for_paint("bluepla_v"));
    assert!(painted_metal_exempt("x", "y", 1) && painted_metal_exempt("flippanel", "Metal_v", 0) && !painted_metal_exempt("x", "y", 255));
    // The purple coin: the owner's anodized violet (PURPLE_METAL) stands over the law, though its kind is art.
    assert!(painted_metal_exempt("purplecoin", "lambert3_v", 255));
    // The star plates: one silver in every dome, whatever the hue of its star.
    for dome in ["bedroom", "kitchen", "machine", "observatory", "tower", "well"] {
        assert!(painted_metal_exempt(&format!("astrostarplate{dome}"), "silver_v(2)", 0), "{dome}");
        assert!(!painted_metal_exempt(&format!("astrostarplate{dome}"), "silver_v(3)", 0), "{dome}: its pipe is no metal");
    }
    assert!(!painted_metal_exempt("astrostarplatebedroom", "StoneDesignMat_v", 0));
    assert!((0.30..=0.35).contains(&PAINTED_METAL_ROUGHNESS) && (TIER_B_ROUGHNESS.0..=TIER_B_ROUGHNESS.1).contains(&PAINTED_METAL_ROUGHNESS));
    // A row of rt_marks.tsv says a metal is under paint exactly where its name does.
    for (_, material) in families.keys() {
        assert_eq!(super::super::rt_marks::material(material).has(super::super::rt_marks::PAINT), named_for_paint(material), "{material}");
    }
    let mut faults = Vec::new();
    for (model, material) in families.keys() {
        let Some(row) = review.merged(model, material) else { continue };
        if row.class == Some(Class::Metal) || (row.class == Some(Class::Gloss) && row.metal == Some(1.0)) {
            let r = row.roughness.unwrap_or(-1.0);
            let finish = owner_finish(model, material).unwrap_or(if r == TIER_A_WEATHERED { tier_a_finish(material, 0.0) } else { TIER_A_POLISHED });
            if row.metal != Some(1.0) || r != finish {
                faults.push(format!("tier A {model} {material}: metal {:?} roughness {:?}, not a Tier A finish of its name", row.metal, row.roughness));
            }
        }
        let never = ["superspindriver", "spindriver", "koura", "kourashine", "butler"];
        if (never.contains(&model.as_str()) || model.starts_with("tico") || model.starts_with("straytico"))
            && (row.class == Some(Class::Metal) || row.metal.is_some_and(|m| m > 0.0))
        {
            faults.push(format!("{model} {material}: a collectible or a being as a metal"));
        }
    }
    for (model, material, kind) in TIER_A {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Metal) && r.metal_kind == kind) {
            faults.push(format!("tier A {model} {material}: not a metal of kind {kind:?}"));
        }
    }
    let b = in_family(&families, &TIER_B_MEMBERS);
    let (mut more, count) = held_to(review, &b, &TIER_B, "tier B");
    assert!(count >= 50, "tier B: {count}");
    for &(model, material) in &b {
        let row = review.merged(model, material).unwrap();
        if row.metal_kind.is_some() || !row.roughness.is_some_and(|r| (TIER_B_ROUGHNESS.0..=TIER_B_ROUGHNESS.1).contains(&r)) || row.metal != Some(0.0) {
            more.push(format!("tier B {model} {material}: kind {:?} roughness {:?} metal {:?}", row.metal_kind, row.roughness, row.metal));
        }
    }
    // The bare metals restored (AAA 12-10): each a Tier A metal (checked above for every class metal row).
    let bare = in_family(&families, &BARE_METALS);
    assert!(bare.len() >= 150, "the bare metals: {}", bare.len());
    for &(model, material) in &bare {
        if !review.merged(model, material).is_some_and(|r| r.class == Some(Class::Metal) && r.metal == Some(1.0) && r.traced_hidden != Some(true)) {
            more.push(format!("bare metal {model} {material}: not a metal"));
        }
    }
    let coats = in_family(&families, &CLEARCOAT_MEMBERS);
    let (more_coats, coat_count) = held_to(review, &coats, &CLEARCOAT, "clearcoat");
    assert!(coat_count >= 15, "the clearcoats: {coat_count}");
    more.extend(more_coats);
    for &(model, material) in &coats {
        let row = review.merged(model, material).unwrap();
        let kind_ok = row.metal_kind.is_none() || row.keep_program;
        if !kind_ok || row.metal != Some(0.0) || row.colour.is_some() || !row.roughness.is_some_and(|r| (CLEARCOAT_ROUGHNESS.0..=CLEARCOAT_ROUGHNESS.1).contains(&r)) {
            more.push(format!("clearcoat {model} {material}: kind {:?} metal {:?} roughness {:?} colour {:?}", row.metal_kind, row.metal, row.roughness, row.colour));
        }
    }
    // No named metal downgraded (AAA 12-10): a row that sets the class of a pair the census files as metal, its name a
    // metal's, makes it a metal (class metal or a metal cell of 0.5 or more), or PAINTED_OVER_METAL says why not.
    for (model, material) in family(&families, "metal") {
        let name = material.to_ascii_lowercase();
        if !NAMED_METAL_WORDS.iter().any(|w| name.contains(w)) {
            continue;
        }
        let Some(row) = review.merged(model, material) else { continue };
        let painted = PAINTED_OVER_METAL.iter().any(|(m, n, _)| family_matches(m, model) && family_matches(n, material));
        let metal = row.class == Some(Class::Metal) || row.metal.is_some_and(|m| m >= 0.5);
        if row.class.is_some() && !metal && !painted && !matches!(row.class, Some(Class::Glass | Class::Emissive)) {
            more.push(format!("{model} {material}: a named metal downgraded to {:?} metal {:?}", row.class, row.metal));
        }
    }
    for (model, material) in TIER_B_COATED {
        let row = review.merged(model, material);
        let ok = row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Gloss)
                && r.metal_kind == Some(255)
                && r.shine == Some(1.0)
                && r.metal.is_none_or(|m| m == 0.0)
                && r.roughness.is_some_and(|x| (TIER_B_ROUGHNESS.0..=TIER_B_ROUGHNESS.1).contains(&x))
        });
        if !ok {
            more.push(format!("tier B coated {model} {material}: {:?}", row.map(|r| (r.class, r.metal_kind, r.shine, r.roughness))));
        }
    }
    let c = in_family(&families, &TIER_C_MEMBERS);
    let (more_c, count) = held_to(review, &c, &TIER_C, "tier C");
    assert!(count >= 4, "tier C: {count}");
    more.extend(more_c);
    let program = in_family(&families, &TIER_C_PROGRAM);
    let coat_programs = in_family(&families, &TIER_C_COAT_PROGRAM);
    assert!(coat_programs.len() >= 2 && coat_programs.iter().all(|p| c.contains(p)), "the Launch Star's materials: {coat_programs:?}");
    let gold = in_family(&families, &GOLD_COLLECTIBLES);
    assert!(gold.len() >= 6 && program.len() >= 4, "the gold collectibles: {}, the stars: {}", gold.len(), program.len());
    for &(model, material) in c.iter().chain(gold.iter()).chain(program.iter()) {
        let row = review.merged(model, material).unwrap_or_default();
        let lit = row.emission.is_some_and(|e| e.iter().all(|v| *v > 0.0 && *v <= 1.0));
        let is_program = program.contains(&(model, material));
        let coat_program = coat_programs.contains(&(model, material));
        let is_gold = is_program || gold.contains(&(model, material));
        let gold_kind = hit_record::METAL_KINDS.iter().position(|(n, _)| *n == GOLD_KIND).map(|k| k as u8 + 1);
        let kind = if is_program || coat_program { None } else if is_gold { gold_kind } else { Some(255) };
        let metal_ok = if is_gold { row.metal == Some(GOLD_METAL) && row.roughness == Some(GOLD_ROUGHNESS) } else { row.metal == Some(0.0) };
        if row.class != Some(Class::Gloss) || row.metal_kind != kind || row.keep_program != (is_program || coat_program) || row.colour.is_some() || !metal_ok || !lit
            || !glow_of(&glows, model, material).is_some_and(|g| g > 0.0)
        {
            more.push(format!("tier C {model} {material}: {:?} kind {:?} metal {:?} roughness {:?} emission {:?} glow {:?}", row.class, row.metal_kind, row.metal,
                              row.roughness, row.emission, glow_of(&glows, model, material)));
        }
    }
    let hull_kind = hit_record::METAL_KINDS.iter().position(|(n, _)| *n == HULL_KIND).map(|k| k as u8 + 1);
    let hulls = in_family(&families, &BRONZE_HULLS);
    assert!(hulls.len() >= 4, "Megaleg's hulls: {}", hulls.len());
    for (model, material) in hulls {
        let row = review.merged(model, material).unwrap_or_default();
        if row.class != Some(Class::Metal) || row.metal_kind != hull_kind {
            more.push(format!("bronze hull {model} {material}: {:?} kind {:?}", row.class, row.metal_kind));
        }
    }
    for (model, material) in in_family(&families, &PURPLE_COINS) {
        let row = review.merged(model, material).unwrap_or_default();
        if row.class != Some(Class::Gloss) || row.metal != Some(PURPLE_METAL) || row.roughness != Some(GOLD_ROUGHNESS) || row.metal_kind != Some(255) || row.colour != Some(PURPLE_COLOUR)
            || row.traced_hidden == Some(true) || row.traced_raster || glow_of(&glows, model, material).is_some_and(|g| g > 0.0) || row.emission != Some(PURPLE_EMISSION)
        {
            more.push(format!("purple coin {model} {material}: {:?}", (row.class, row.metal, row.metal_kind, row.roughness, row.colour)));
        }
    }
    faults.extend(more);
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 13. Lumas and Polari soft and matte (SOFT_BEINGS: dielectric, roughness in SOFT_ROUGHNESS); no character a metal but
/// CHARACTER_METALS.
#[test]
fn beings_are_soft_and_never_metal() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let soft = in_family(&families, &SOFT_BEINGS);
    let (mut faults, count) = held_to(review, &soft, &SOFT, "soft");
    assert!(count >= 30, "the soft beings: {count}");
    for &(model, material) in &soft {
        let row = review.merged(model, material).unwrap();
        if !row.roughness.is_some_and(|r| (SOFT_ROUGHNESS.0..=SOFT_ROUGHNESS.1).contains(&r)) || row.metal != Some(0.0) {
            faults.push(format!("soft {model} {material}: roughness {:?} metal {:?}", row.roughness, row.metal));
        }
    }
    for (model, material) in POLARIS {
        assert!(soft.contains(&(model, material)), "Polari {model} {material} a soft being of the game");
        let polari = review.merged(model, material).and_then(|r| r.colour);
        let brown = polari.is_some_and(|c| {
            let (hue, sat) = super::super::material_marks::hue_saturation(c);
            (POLARI_HUE.0..=POLARI_HUE.1).contains(&hue) && sat >= POLARI_SATURATION && c.iter().all(|v| *v <= POLARI_VALUE_MOST)
        });
        if !brown {
            faults.push(format!("Polari {model} {material}: not deep chocolate-brown ({polari:?})"));
        }
    }
    for (model, material) in family(&families, "character") {
        let metal = review.merged(model, material).is_some_and(|r| r.class == Some(Class::Metal) || r.metal.is_some_and(|m| m > 0.0));
        if metal && !CHARACTER_METALS.iter().any(|(m, n, _)| family_matches(m, model) && family_matches(n, material)) {
            faults.push(format!("{model} {material}: a character as a metal"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 13b. No raster row at all and no clear stone (AAA 12-10, the owner: nothing is left to the 2007 raster over the
/// traced picture). No row of rt_materials.tsv says `traced` raster, and no pair of the game merges to it; the panes
/// the game drew over its raster are traced clear glass (TRACED_PANES); the glass planets' warp shell left out
/// (HIDDEN_FILLS); the
/// glazed windows one recipe, thin panes; the matte openings matte with their program; the live programs kept; no
/// clear family member named as a stone or rock.
#[test]
fn no_raster_crutch_and_no_clear_stone() {
    let (families, models) = census();
    let review = ReviewTable::shipped();
    let mut faults = Vec::new();
    for (line, row) in material_rows() {
        if row["traced"].eq_ignore_ascii_case("raster") {
            faults.push(format!("rt_materials.tsv line {line}: {} {} traced raster", row["model"], row["material"]));
        }
    }
    for (model, names) in &models {
        for name in names {
            if review.merged(model, name).is_some_and(|r| r.traced_raster) {
                faults.push(format!("{model} {name}: left to the game's raster"));
            }
        }
    }
    let panes = in_family(&families, &TRACED_PANES);
    assert_eq!(panes.len(), TRACED_PANES.len(), "each traced pane a material of the game");
    for (model, material) in panes {
        if !review.merged(model, material).is_some_and(|r| r.class == Some(Class::Glass) && r.traced_hidden != Some(true) && r.ior.is_some_and(|i| i >= 1.4)) {
            faults.push(format!("pane {model} {material}: not traced clear glass"));
        }
    }
    let fills = in_family(&families, &HIDDEN_FILLS);
    assert_eq!(fills.len(), HIDDEN_FILLS.len(), "each fill a material of the game");
    faults.extend(hidden(review, &fills, "glass planet's warp shell"));
    let windows = in_family(&families, &GLAZED_WINDOWS);
    assert!(windows.len() >= 5, "the glazed windows: {}", windows.len());
    let backed = in_family(&families, &BACKED_WINDOWS);
    assert_eq!(backed.len(), BACKED_WINDOWS.len(), "each backed window a material of the game");
    faults.extend(held_to(review, &backed, &BACKED_COAT, "backed window").0);
    for &(model, material) in &backed {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.metal == Some(0.0) && r.colour == Some(BACKED_COLOUR)) {
            faults.push(format!("backed window {model} {material}: not a clear coat over its pale silver pane ({:?})", row.map(|r| (r.metal, r.colour))));
        }
    }
    // A Starshroom's cabin is its own: a backed Starshroom window with one is clear glass. The ship's window on
    // teardropplanet is backed whatever the Starshroom beside it holds.
    for &(model, _) in backed.iter().filter(|(m, _)| m.starts_with("ufokinoko")) {
        if families.keys().any(|(m, n)| m == model && (n.starts_with("CockpitMeter") || n.starts_with("UFO_InsideWall"))) {
            faults.push(format!("backed window {model}: its model has a cabin, so its window is clear (GLAZED_WINDOWS)"));
        }
    }
    for &(model, _) in &windows {
        if model.starts_with("ufokinoko") && !families.keys().any(|(m, n)| m == model && n.starts_with("UFO_InsideWall")) {
            faults.push(format!("glazed window {model}: no cabin behind it, so its window is backed (BACKED_WINDOWS)"));
        }
    }
    let core = in_family(&families, &CORE_SHELL_COATS);
    assert_eq!(core.len(), 4, "the Astro core's shell materials: {core:?}");
    for &(model, material) in &core {
        let row = review.merged(model, material);
        // Row 294: a solid shell that gives no light is lit; never the art kind, which shows the game's flat picture.
        if !row.as_ref().is_some_and(|r| r.metal_kind != Some(255) && r.traced_hidden != Some(true) && !r.traced_raster) {
            faults.push(format!("core shell {model} {material}: shown as drawn or left out ({:?})",
                                row.map(|r| (r.class, r.metal_kind, r.traced_hidden, r.traced_raster))));
        }
    }
    faults.extend(held_to(review, &windows, &GLAZED, "glazed window").0);
    for &(model, material) in &windows {
        if !review.merged(model, material).is_some_and(|r| r.thickness == Some(0.0) && r.colour.is_none()) {
            faults.push(format!("glazed window {model} {material}: not a thin pane over its own art"));
        }
    }
    let domes = in_family(&families, &GLASS_DOMES);
    assert_eq!(domes.len(), GLASS_DOMES.len(), "each glass dome a material of the game");
    faults.extend(held_to(review, &domes, &GLAZED, "glass dome").0);
    for &(model, material) in &domes {
        if !review.merged(model, material).is_some_and(|r| r.thickness == Some(0.0)) {
            faults.push(format!("glass dome {model} {material}: not a thin pane"));
        }
    }
    let openings = in_family(&families, &MATTE_OPENINGS);
    assert_eq!(openings.len(), MATTE_OPENINGS.len(), "each opening a material of the game");
    for (model, material) in openings {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Dielectric) && r.roughness == Some(1.0) && r.metal == Some(0.0) && r.keep_program) {
            faults.push(format!("opening {model} {material}: not matte with its program ({:?})", row.map(|r| (r.class, r.roughness, r.metal))));
        }
    }
    let floors = in_family(&families, &MIRROR_FLOORS);
    assert_eq!(floors.len(), MIRROR_FLOORS.len(), "each mirror floor a material of the game");
    for (model, material) in floors {
        let row = review.merged(model, material);
        let ok = row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Glass) && r.metal == Some(MIRROR_FLOOR_METAL) && r.roughness == Some(0.02) && r.ior == Some(1.5) && !r.traced_raster && r.traced_hidden != Some(true)
        });
        if !ok {
            faults.push(format!("mirror floor {model} {material}: not a back-silvered pane ({:?})", row.map(|r| (r.class, r.metal, r.roughness))));
        }
    }
    let rings = in_family(&families, &BEACON_RINGS);
    assert_eq!(rings.len(), 2, "the Beacon's ring, both of its models");
    for (model, material) in rings {
        let row = review.merged(model, material);
        let ok = row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Glass) && r.metal == Some(BEACON_RING_METAL) && r.roughness == Some(0.02) && r.ior == Some(1.5)
                && r.tint_keep == Some(BEACON_RING_TINT_KEEP) && r.body == Some(BEACON_RING_BODY) && !r.traced_raster && r.traced_hidden != Some(true)
        });
        if !ok {
            faults.push(format!("the Beacon's ring {model} {material}: not a silvered pane ({:?})", row.map(|r| (r.class, r.metal, r.roughness, r.tint_keep, r.body))));
        }
    }
    // No row gives a magenta colour (MAGENTA_HUE at a saturation over MAGENTA_SATURATION): the RTAAA-019 guard on
    // every colour cell of the table.
    for (model, material) in families.keys() {
        if let Some(c) = review.merged(model, material).and_then(|r| r.colour) {
            let (hue, sat) = super::super::material_marks::hue_saturation(c);
            if (MAGENTA_HUE.0..=MAGENTA_HUE.1).contains(&hue) && sat > MAGENTA_SATURATION {
                faults.push(format!("{model} {material}: a magenta colour {c:?}"));
            }
        }
    }
    let live = in_family(&families, &LIVE_PROGRAMS);
    assert!(live.len() >= 17, "the live programs: {}", live.len());
    for (model, material) in live {
        if !review.merged(model, material).is_some_and(|r| r.keep_program && r.colour.is_none()) {
            faults.push(format!("live program {model} {material}: its program not kept"));
        }
    }
    // The Observatory's pipes: paint that shows its art under a coat, no metal, each a light of its own colour.
    let neon = in_family(&families, &LIVE_NEON);
    assert_eq!(neon.len(), 6, "a pipe a dome");
    let lit = self::glows();
    for &(model, material) in &neon {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Painted) && r.metal == Some(0.0) && r.metal_kind == Some(255) && !r.keep_program && r.roughness == Some(LIVE_NEON_ROUGHNESS)
        }) {
            faults.push(format!("live neon {model} {material}: {:?}", row.map(|r| (r.class, r.metal, r.metal_kind, r.roughness))));
        }
        if lit.get(&format!("{model}/{material}")) != Some(&LIVE_NEON_LIGHT.0) {
            faults.push(format!("live neon {model} {material}: its light {:?}", lit.get(&format!("{model}/{material}"))));
        }
    }
    let (brass, glows) = (in_family(&families, &LIVE_BRASS), in_family(&families, &LIVE_GLOWS));
    assert_eq!((brass.len(), glows.len()), (LIVE_BRASS.len(), LIVE_GLOWS.len()), "each live brass and glow a material of the game");
    for &(model, material) in &brass {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Gloss) && r.metal == Some(1.0) && r.roughness == Some(LIVE_BRASS_ROUGHNESS)) {
            faults.push(format!("live brass {model} {material}: {:?}", row.map(|r| (r.class, r.metal, r.roughness))));
        }
    }
    for &(model, material) in &glows {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Emissive) && r.metal.is_none() && r.emission.is_none()) {
            faults.push(format!("live glow {model} {material}: {:?}", row.map(|r| (r.class, r.metal, r.emission))));
        }
    }
    let panes = in_family(&families, &LIVE_PANES);
    assert_eq!(panes.len(), LIVE_PANES.len(), "each live pane a material of the game");
    assert!(panes.is_subset(&in_family(&families, &LIVE_PROGRAMS)), "each live pane a live program");
    for &(model, material) in &panes {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Gloss) && r.metal == Some(0.0) && r.roughness == BACKED_COAT.roughness) {
            faults.push(format!("live pane {model} {material}: {:?}", row.map(|r| (r.class, r.metal, r.roughness))));
        }
    }
    let clear: BTreeSet<(&str, &str)> = [&ICE_FLOORS[..], &ICE_FACES, &ICE_SHEETS, &CRYSTAL_BODIES, &SPHERES, &GLAZED_WINDOWS, &GLASS_DOMES, &THIN_FILM_BUBBLES, &AIR_BUBBLES]
        .iter()
        .flat_map(|p| in_family(&families, p))
        .collect();
    for &(model, material) in &clear {
        let name = material.to_ascii_lowercase();
        if STONE_WORDS.iter().any(|w| name.contains(w)) || STONE_NOT_CLEAR.iter().any(|(m, n)| *m == model && *n == material) {
            faults.push(format!("{model} {material}: a stone in a clear family"));
        }
    }
    for (model, material) in families.keys() {
        if STONE_NOT_CLEAR.iter().any(|(m, n)| m == model && n == material)
            && review.merged(model, material).is_some_and(|r| matches!(r.class, Some(Class::Glass | Class::Translucent)) || r.ior.is_some())
        {
            faults.push(format!("{model} {material}: a stone as a clear thing"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 13b. Every Star Bit is an opaque body that shines in its own live colour, to the tracer's record and the surface's (RC11 3.1).
#[test]
fn a_star_bit_is_a_clear_gem_to_both_records() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let tables = super::super::census_invariants::shipped().unwrap();
    let mut faults = Vec::new();
    // Every Star Bit: clear glass to the walk, keeping its own colour; a `gem` that gives no light to the surface's record.
    for (model, material) in families.keys().filter(|(model, material)| material.starts_with("StarPiece1_v") && model != "foo") {
        let row = review.merged(model, material);
        if row.as_ref().and_then(|r| r.class) != Some(Class::Glass) || row.and_then(|r| r.tint_keep).is_none_or(|k| k < 0.5) {
            faults.push(format!("{model}/{material}: a Star Bit that is no clear coloured gem"));
        }
    }
    for (signature, only) in [
        (0x1722_54c1_ad5c_6bb6_u64, ""),
        (0xd4b5_68f3_ae87_454b, "demopeachcastlegate/StarPiece1_v"),
        (0xd4b5_68f3_ae87_454b, "ticofatgoodsstarpiece/StarPiece1_v"),
        (0xe9b3_78ba_db14_4bee, "starpiececluster/StarPieceClusterMat_v"),
    ] {
        let row = tables.materials.iter().find(|r| r.signature == signature && r.only == only);
        if row.is_none_or(|r| r.substance != "gem" || r.set.emission.is_some()) {
            faults.push(format!("{signature:016x} {only}: not a gem"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 13b. The tracer's record and the surface's agree on what a ray does at a named body (RC11 4.1 to 4.8): the class of its
/// review row (rt_materials.tsv) tells the walk, the transport of its own row of materials.tsv the light. Each named use
/// has a row of its own there, so a signature it shares with ice, water or a pane is not changed for the others.
#[test]
fn what_is_drawn_opaque_is_opaque_to_both_records() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let tables = super::super::census_invariants::shipped().unwrap();
    let mut own: BTreeMap<String, Vec<(&materials_table::Row, materials_table::Surface)>> = BTreeMap::new();
    for row in tables.materials.iter().filter(|r| r.only.contains('/')) {
        let substance = tables.substances.get(&row.substance).unwrap();
        own.entry(row.only.clone()).or_default().push((row, materials_table::surface(row, substance, materials_table::ArtColour::MAP)));
    }
    let mut faults = Vec::new();
    let mut opaque = |model: &str, material: &str, class: Option<Class>| {
        let use_ = format!("{model}/{material}");
        match own.get(&use_).map(Vec::as_slice) {
            Some([(_, s)]) if s.transport == materials_table::Transport::Opaque && s.metalness == 0.0 => {}
            rows => faults.push(format!("{use_}: {:?}, no opaque row of its own", rows.map(|r| r.iter().map(|(r, s)| (&r.substance, s.transport)).collect::<Vec<_>>()))),
        }
        let row = review.merged(model, material);
        if row.as_ref().and_then(|r| r.class) != class || row.is_some_and(|r| r.traced_hidden == Some(true)) {
            faults.push(format!("{use_}: not reviewed as {class:?}"));
        }
    };
    let backed = in_family(&families, &BACKED_WINDOWS);
    assert_eq!(backed.len(), 10);
    for &(model, material) in backed.iter().filter(|w| **w != ("astrodomebedroom", "DomeMat_v")) {
        opaque(model, material, Some(Class::Gloss));
    }
    opaque("icemountainplanet", "Hyouga03_v", Some(Class::Gloss));
    opaque("icemountainplanet", "marb02L_v", Some(Class::Gloss));
    opaque("icewaterupdownplanet", "Amarb01L_v", Some(Class::Gloss));
    opaque("icewaterupdownplanet", "Surface_093_C_v", Some(Class::Gloss));
    opaque("icewaterupdownplanet", "Rock_015_C_v", Some(Class::Dielectric));
    // Its own reading tells the rays (painted, drawn opaque): a review row here was the rock's most common class, and the
    // eleven pieces it breaks into took its polish.
    opaque("rock", "IndTex_v", None);
    for pipe in ["EarthenPipeMat_v", "EarthenPipeMat_v(2)"] {
        opaque("earthenpipestream", pipe, None);
    }
    // The bedroom's dome, one surface of its signature, is matte paint by that signature's row.
    assert_eq!(review.merged("astrodomebedroom", "DomeMat_v").unwrap().class, Some(Class::Gloss));
    // What only its name or a wildcard called crystal or ice (RC11 4.5), and the gems beside it that stay gems.
    for (model, material, class) in [
        ("crystalswitch", "lambert4", Some(Class::Metal)),
        ("crystalswitch", "lambert2", Some(Class::Glass)),
        ("crystalswitch", "lambert3", Some(Class::Glass)),
        ("assemblyblockplanet", "CryA_v", Some(Class::Glass)),
        ("tshapeplanetlow", "MaterialCode:Ice_v", Some(Class::Gloss)),
        ("tshapeplanet", "crystal_v", Some(Class::Glass)),
        ("icemeramerakingshock", "Beam_v", Some(Class::Translucent)),
        ("icemerameraking", "BodyMat_v", Some(Class::Glass)),
        ("wormeatenhill", "lambert5_v", Some(Class::Gloss)),
        ("wormeatenplanetd", "lambert2_v(4)", Some(Class::Gloss)),
        ("wormeatenplanetd", "lambert2_v(8)", Some(Class::Gloss)),
    ] {
        assert!(families.contains_key(&(model.to_string(), material.to_string())), "{model}/{material} is the game's");
        let got = review.merged(model, material).and_then(|r| r.class);
        if got != class {
            faults.push(format!("{model}/{material}: {got:?}, not {class:?}"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 13b. What is a closed body of leaves, grass, spikes or paper lets no light through (RC11 4.8; measured on the meshes: no
/// edge of it open, or a skin on the ground); tufts, leaf cards, petals and pages still do.
#[test]
fn only_what_is_thin_lets_light_through() {
    let tables = super::super::census_invariants::shipped().unwrap();
    let transport = |signature: u64, only: &str| {
        let row = tables.materials.iter().find(|r| r.signature == signature && r.only == only).unwrap_or_else(|| panic!("{signature:016x} {only}: no row"));
        materials_table::surface(row, tables.substances.get(&row.substance).unwrap(), materials_table::ArtColour::MAP).transport
    };
    for (signature, only) in [
        (0x27e7_4465_c288_7edd_u64, ""),     // lavamazecubeplanet/LeefMat_v: the hedges
        (0x6493_d2e4_9aee_71af, ""),         // lavamazecubeplanetlow/LeefMat_v
        (0x31ce_2aa1_0d6f_410e, ""),         // CactusSpikeMat_v: three-sided spikes, their feet in the cactus
        (0x9b3c_187b_81ee_f041, ""),         // palmisland/LawnMat_v: the island's ground
        (0xbe8f_4928_4ab5_ac69, ""),         // the race planets' karekusa_v: patches of dead grass on the ground
        (0x24d7_0a90_fd8f_3fd8, "twinpeanutsplanetalow/kokedama_low_v"),
        (0x77cb_726f_9f03_2c55, ""),         // astrolibrary/BookShelfMat_v
        (0x2049_f481_2d4c_9629, ""),         // astroroomlibrary/Book_v
        (0x3802_683d_1c24_085f, ""),         // the mansion's Book_A_v and naka_08_v
        (0xd528_ea0a_c7aa_bb16, ""),         // the mansion's Book_B_v
    ] {
        assert_eq!(transport(signature, only), materials_table::Transport::Opaque, "{signature:016x} {only}");
    }
    for signature in [
        0x24d7_0a90_fd8f_3fd8_u64,  // twinpeanutsplaneta/Grasses_v: tufts of fourteen triangles
        0xfbda_bd2f_aeb0_16cf,      // teresamansiongateplanet/Grass1_v: tufts of five
    ] {
        assert_eq!(transport(signature, ""), materials_table::Transport::Thin, "{signature:016x}");
    }
}

/// 13c. Seam 5, lights: no crystal shell is a lamp (every crystal cage and box, whole and breaking, 0 by its own row; no
/// crystal shell or sheen layer lit); the Star Bits in a cage a glint (STAR_BITS_IN_CAGE candela); the shell's search
/// light a headlight (SEARCH_LIGHT); no mark, emote, counter, cursor, speed line, dust, smoke, water, debris or shadow
/// effect a light; no effect of the game left out of the picture, and the luminous ones lights (EFFECT_LIGHTS_LEAST).
#[test]
fn no_shell_mark_or_streak_is_a_light() {
    let (families, models) = census();
    let glows = glows();
    let mut faults = Vec::new();
    for model in CRYSTAL_LAMP_MODELS {
        assert!(models.contains_key(model), "{model}: a model of the game");
        if glows.contains_key(model) {
            faults.push(format!("{model}: a model row in rt_glow.tsv (its painted sheen would no longer read as a sheen)"));
        }
    }
    for (model, material) in in_family(&families, &CAGE_BODIES) {
        if !CRYSTAL_LAMP_MODELS.contains(&model) {
            continue;
        }
        if glows.get(&format!("{model}/{}", material.to_ascii_lowercase())) != Some(&0.0) {
            faults.push(format!("{model} {material}: a crystal shell's body with no 0 row of its own in rt_glow.tsv"));
        }
    }
    for (model, names) in models.iter().filter(|(m, _)| m.starts_with("crystalcage") || m.starts_with("crystalbox")) {
        for name in names {
            if glow_of(&glows, model, name).is_some_and(|g| g != 0.0) {
                faults.push(format!("{model} {name}: a crystal shell lit"));
            }
        }
    }
    for (model, material) in in_family(&families, &CRYSTAL_SHELLS).union(&in_family(&families, &CRYSTAL_SHEENS)) {
        if glow_of(&glows, model, material).is_some_and(|g| g != 0.0) {
            faults.push(format!("{model} {material}: a crystal shell layer lit"));
        }
    }
    let dummy = glows.get("starpiecedummy").copied().unwrap_or(-1.0);
    if !(STAR_BITS_IN_CAGE.0..=STAR_BITS_IN_CAGE.1).contains(&dummy) {
        faults.push(format!("starpiecedummy {dummy}: not a Star Bit's glint"));
    }
    let (head, rows) = table_rows(rt_data::EFFECTS);
    let at = |name: &str| head.iter().position(|h| *h == name).unwrap();
    let (effect, class, luminance) = (at("effect"), at("class"), at("luminance"));
    let (mut search, mut lights) = (None, 0usize);
    for (line, c) in &rows {
        let lum: f32 = c[luminance].parse().unwrap();
        if c[effect] == "KouraSearchLight00" {
            search = Some(lum);
        }
        // AAA 12-10: the game's table leaves no effect out; each has its class (a mod's table may still say it).
        if c[class] == "not added to the picture" {
            faults.push(format!("rt_effects.tsv line {line}: {} left out of the picture, no class of its own", c[effect]));
        }
        // The orange pool under Captain Toad on Deep Dark's beach (Agent 3 12-10): the coin pick-up's sparkle, no lamp.
        if c[effect] == "CoinGet01" && lum != 0.0 {
            faults.push(format!("CoinGet01 {lum}: the coin's sparkle a lamp"));
        }
        lights += usize::from(lum > 0.0);
        let named = NON_LIGHT_EFFECT_WORDS.iter().any(|w| c[effect].contains(w));
        if (NON_LIGHT_EFFECT_CLASSES.contains(&c[class]) || named) && lum != 0.0 {
            faults.push(format!("rt_effects.tsv line {line}: {} ({}) {lum}, not a light", c[effect], c[class]));
        }
    }
    if !search.is_some_and(|l| (SEARCH_LIGHT.0..=SEARCH_LIGHT.1).contains(&l)) {
        faults.push(format!("KouraSearchLight00 {search:?}: not a headlight's"));
    }
    if lights < EFFECT_LIGHTS_LEAST {
        faults.push(format!("{lights} effects are lights: the fire, sparks, beams, magic and stars of the game unlit"));
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 14. Shimmer: honey a liquid-gold luster, Sweet Sweet's candy glossy, Bonefin's lava self-lit orange-red and a warm
/// light on its rock, Good Egg's capsule lamps accents.
#[test]
fn honey_candy_lava_and_lamps_shimmer_as_they_should() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let glows = glows();
    let mut faults = Vec::new();
    for (label, patterns, most) in [("honey", &HONEY[..], 0.12f32), ("candy", &CANDY[..], 0.2)] {
        let members = in_family(&families, patterns);
        assert!(members.len() >= if label == "honey" { 5 } else { 4 }, "{label}: {}", members.len());
        for (model, material) in members {
            let row = review.merged(model, material);
            if !row.as_ref().is_some_and(|r| r.class == Some(Class::Gloss) && r.roughness.is_some_and(|x| x <= most) && r.metal == Some(0.0)) {
                faults.push(format!("{label} {model} {material}: {:?}", row.map(|r| (r.class, r.roughness, r.metal))));
            }
        }
    }
    let plain = in_family(&families, &HONEY_PLAIN);
    assert_eq!(plain.len(), HONEY_PLAIN.len(), "each plain honey a material of the game");
    for (model, material) in plain {
        if review.merged(model, material).is_some_and(|r| r.class == Some(Class::Gloss) || r.roughness.is_some_and(|x| x < 0.5)) {
            faults.push(format!("plain honey {model} {material}: a row polishes it"));
        }
    }
    let saturated = in_family(&families, &PROGRAM_SATURATED);
    assert_eq!(saturated.len(), PROGRAM_SATURATED.len(), "each saturated metal a material of the game");
    for (model, material) in saturated {
        let row = review.merged(model, material);
        let white = row.as_ref().and_then(|r| r.colour).is_some_and(|c| {
            let (lo, hi) = (c.iter().copied().fold(1.0f32, f32::min), c.iter().copied().fold(0.0f32, f32::max));
            lo >= PROGRAM_SATURATED_LEAST && hi - lo <= PROGRAM_SATURATED_SPREAD
        });
        if !white || !row.as_ref().is_some_and(|r| r.class == Some(Class::Metal) && r.metal == Some(1.0)) {
            faults.push(format!("saturated metal {model} {material}: not a white metal ({:?})", row.map(|r| (r.class, r.colour))));
        }
    }
    let (films, airs) = (in_family(&families, &THIN_FILM_BUBBLES), in_family(&families, &AIR_BUBBLES));
    assert_eq!(films.len() + airs.len(), THIN_FILM_BUBBLES.len() + AIR_BUBBLES.len(), "each bubble a material of the game");
    faults.extend(held_to(review, &films, &THIN_FILM, "film bubble").0);
    faults.extend(held_to(review, &airs, &AIR_BODY, "air bubble").0);
    for &(model, material) in &films {
        // rt_clear.hlsl: a film is glass of water's index (within 0.04) thinner than kRtFilmThick (4 units).
        if !review.merged(model, material).is_some_and(|r| r.thickness == Some(0.0)) {
            faults.push(format!("film bubble {model} {material}: not a shell (thickness 0), so no film"));
        }
    }
    for &(model, material) in &airs {
        // rt_clear.hlsl: an air body is glass under kRtAirMost (1.05); a solid, so rt_transmit bends the view through it.
        if !review.merged(model, material).is_some_and(|r| r.ior.is_some_and(|i| i > 1.0 && i < AIR_MOST) && r.thickness.is_some_and(|t| t >= AIR_BODY_THICKNESS)) {
            faults.push(format!("air bubble {model} {material}: an index the clear pass does not read as air, or no solid ball"));
        }
    }
    for model in UNLIT_GLOWS {
        assert!(families.keys().any(|(m, _)| m == model), "{model}: a model of the game");
        let lit = glows.iter().any(|(k, g)| (k == model || k.starts_with(&format!("{model}/"))) && *g != 0.0);
        if lit || glows.get(model) != Some(&0.0) {
            faults.push(format!("unlit glow {model}: not held at 0 in rt_glow.tsv (its class would light it)"));
        }
    }
    let (key, least, most) = CAPTAIN_TOAD_LAMP;
    if !glows.get(key).is_some_and(|g| (least..=most).contains(g)) || glows.get(key.split('/').next().unwrap()).is_some() {
        faults.push(format!("{key}: Captain Toad's headlamp not a warm lamp of its own ({:?})", glows.get(key)));
    }
    let spot = super::super::hit_record::glow_spot("kinopiogoodslight", "lambert27_v_x");
    if spot != Some(CAPTAIN_TOAD_SPOT) {
        faults.push(format!("{key}: Captain Toad's headlamp not its spot ({spot:?})"));
    }
    for model in GLINTS {
        assert!(families.keys().any(|(m, _)| m == model), "{model}: a model of the game");
        if !glows.get(model).is_some_and(|g| (GLINT.0..=GLINT.1).contains(g)) {
            faults.push(format!("{model} {:?}: not a collectible's glint", glows.get(model)));
        }
    }
    for key in RAILS {
        if !glows.get(key).is_some_and(|g| (RAIL.0..=RAIL.1).contains(g)) {
            faults.push(format!("{key} {:?}: not an electric rail's faint light", glows.get(key)));
        }
    }
    if glows.contains_key("electricrailpoint") {
        faults.push("electricrailpoint: the fence's post is a golden ball, not a lamp".to_string());
    }
    for (key, least) in HERO_LIGHTS {
        if !glows.get(key).is_some_and(|g| *g >= least) {
            faults.push(format!("{key} {:?}: under its {least} cd", glows.get(key)));
        }
    }
    // The RingBeamer's ring is a hazard's line of light as a rail is, not a floodlight: at 800 cd it laid hot pink over all of
    // Flipswitch's blue panels (row 23), and at 80 the Dreadnought's deck still. Its candela are a metre's (RING_MOST).
    if glows.get("jumpbeamerbeam/beam").is_some_and(|g| *g > RING_MOST) {
        faults.push(format!("jumpbeamerbeam/beam {:?}: over the ring's most", glows.get("jumpbeamerbeam/beam")));
    }
    // A form's light is its whole light, split over its materials (one lamp a glowing draw): each of its materials a
    // row of its own, the model row 0, the rows' sum the form's light.
    for (form, light) in FORM_LIGHTS {
        let materials: Vec<&str> = families.keys().filter(|(m, _)| m == form).map(|(_, n)| n.as_str()).collect();
        assert!(materials.len() >= 3, "{form}: a model of the game");
        if glows.get(form) != Some(&0.0) {
            faults.push(format!("{form}: its model row {:?}, not 0 (each draw is a lamp)", glows.get(form)));
        }
        let mut sum = 0.0;
        for material in &materials {
            match glows.get(&format!("{form}/{}", material.to_ascii_lowercase())) {
                Some(g) => sum += g,
                None => faults.push(format!("{form} {material}: no row of its own, so its model row's light")),
            }
        }
        if (sum - light).abs() > 0.5 {
            faults.push(format!("{form}: its materials' lights sum to {sum} cd, not {light}"));
        }
    }
    for (key, inner, outer) in CONE_LIGHTS {
        let (model, material) = key.split_once('/').unwrap();
        assert!(families.keys().any(|(m, n)| m == model && n.eq_ignore_ascii_case(material)), "{key}: a material of the game");
        let spot = super::super::hit_record::glow_spot(model, material);
        if !glows.get(key).is_some_and(|g| *g > 0.0) || spot != Some((inner, outer)) {
            faults.push(format!("{key}: a light cone not a spot of its measured cone ({:?} cd, spot {spot:?})", glows.get(key)));
        }
    }
    let sheened = in_family(&families, &ADDED_SHEEN_FACES);
    assert_eq!(sheened.len(), ADDED_SHEEN_FACES.len(), "each added-sheen face a material of the game");
    for (model, material) in sheened {
        if !review.merged(model, material).is_some_and(|r| r.class == Some(Class::Gloss) && r.metal == Some(0.0) && r.metal_kind.is_none()) {
            faults.push(format!("added-sheen face {model} {material}: not a gloss in its own colour"));
        }
    }
    for (model, material) in in_family(&families, &LAVA) {
        let row = review.merged(model, material);
        let hot = row.as_ref().and_then(|r| r.emission).is_some_and(|e| e[0] >= 0.9 && e[0] > e[1] && e[1] > e[2]);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Emissive)) || !hot {
            faults.push(format!("lava {model} {material}: not self-lit orange-red"));
        }
    }
    let colours: BTreeMap<String, Vec<f32>> = GLOW
        .lines()
        .map(|l| l.trim_end_matches('\r'))
        .filter(|l| !l.trim().is_empty() && !l.starts_with('#'))
        .filter_map(|l| {
            let c: Vec<&str> = l.split('\t').collect();
            Some((c.first()?.to_string(), c.get(1)?.split_whitespace().filter_map(|v| v.parse().ok()).collect()))
        })
        .collect();
    for key in LAVA_GLOWS {
        let warm = colours.get(key).is_some_and(|c| c.len() == 3 && c[0] >= 0.9 && c[0] > c[1] && c[1] > c[2]);
        if !warm || !glows.get(key).is_some_and(|g| *g >= 400.0) {
            faults.push(format!("{key}: no warm light on the volcano's rock"));
        }
    }
    for (model, material) in in_family(&families, &HOT_ROCK) {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.traced_hot && r.class != Some(Class::Emissive) && r.emission.is_some_and(|e| e.iter().all(|v| *v > 0.0))) {
            faults.push(format!("hot rock {model} {material}: not lit rock whose hot art shows itself"));
        }
    }
    let lamps: Vec<(&String, &f32)> = glows.iter().filter(|(k, _)| k.starts_with(ACCENT_LAMPS) && k.contains("lamp")).collect();
    assert!(lamps.len() >= 30, "Good Egg's lamps: {}", lamps.len());
    let accents: Vec<(String, f32)> = lamps.into_iter().map(|(k, v)| (k.clone(), *v)).collect();
    for key in CAPSULE_LAMPS {
        let candela = glows.get(key).copied().unwrap_or(0.0);
        if candela != CAPSULE_LAMP {
            faults.push(format!("{key}: {candela} cd, not the capsule's lamp ({CAPSULE_LAMP} a fixture chain)"));
        }
    }
    for (key, candela) in accents {
        if !(ACCENT_LAMP.0..=ACCENT_LAMP.1).contains(&candela) {
            faults.push(format!("{key}: {candela} cd, not a warm accent lamp"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 15. Every stage with a sun in its sky has its sun from the game (auto or object) or a fixed vector, never the key
/// light or none (VISIBLE_SUN_STAGES), its fill and sun never set by hand (row 396, f21bde37ff: both gains 1); a low
/// sun stays low (LOW_SUN_STAGES); a desert's haze stays light (HAZE_MOST).
#[test]
fn a_visible_sun_casts_the_shadows() {
    let parsed = rt_data::parse(Table::Stages, rt_data::STAGES, "rt_stages.tsv", false).unwrap();
    let mut faults = Vec::new();
    for stage in VISIBLE_SUN_STAGES {
        let row = parsed.find(stage).unwrap_or_else(|| panic!("{stage}: no row"));
        let sun = parsed.cell(row, "sun").trim().to_ascii_lowercase();
        if sun == "key" || sun == "none" || sun.is_empty() {
            faults.push(format!("{stage}: sun {sun:?} under a sky that shows the game's sun"));
        }
        let (fill, gain): (f32, f32) = (parsed.cell(row, "ambient gain").parse().unwrap(), parsed.cell(row, "sun gain").parse().unwrap());
        if fill != 1.0 || gain != 1.0 {
            faults.push(format!("{stage}: ambient {fill} sun {gain}: a light set by hand"));
        }
    }
    for (stage, most) in LOW_SUN_STAGES {
        let row = parsed.find(stage).unwrap();
        let v: Vec<f32> = parsed.cell(row, "sun").split_whitespace().filter_map(|x| x.parse().ok()).collect();
        let high = if v.len() == 3 { (v[1] / (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt()).asin().to_degrees() } else { 90.0 };
        if high > most {
            faults.push(format!("{stage}: its low sun {high:.1} degrees up (lifted, it lights from above)"));
        }
        let sky: f32 = parsed.cell(row, "sky gain").parse().unwrap();
        if sky > 1.5 {
            faults.push(format!("{stage}: sky gain {sky} washes out the low sun's shadows"));
        }
    }
    for (stage, most) in HAZE_MOST {
        let air: f32 = parsed.cell(parsed.find(stage).unwrap(), "air").parse().unwrap();
        if air > most {
            faults.push(format!("{stage}: air {air} washes the far planets out"));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// 16. The insides the game draws unlit with no light of their own (UNLIT_INSIDES): painted of kind art, shown as the
/// game draws them, never relit; and no row of kind art or program that is neither a metal, a coat nor painted.
#[test]
fn unlit_insides_show_their_art() {
    let (families, _) = census();
    let review = ReviewTable::shipped();
    let insides = in_family(&families, &UNLIT_INSIDES);
    assert_eq!(insides.len(), UNLIT_INSIDES.len(), "each inside a material of the game");
    let mut faults = Vec::new();
    // Row 294 (e4045fe849): the drifting backdrop rocks are solid and give no light, so they are lit, never shown as drawn.
    let rocks: Vec<_> = families.keys().filter(|(m, n)| m.starts_with("asteroid") && n == "Asteroid_v").collect();
    assert!(rocks.len() >= 6, "the backdrop rocks: {rocks:?}");
    for (model, material) in rocks {
        if review.merged(model, material).is_some_and(|r| r.class == Some(Class::Painted) && r.metal_kind == Some(255)) {
            faults.push(format!("backdrop rock {model} {material}: shown as drawn, no lamp on it and no shadow"));
        }
    }
    for &(model, material) in &insides {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Painted) && r.metal_kind == Some(255) && r.traced_hidden != Some(true) && r.colour.is_none()) {
            faults.push(format!("inside {model} {material}: not painted of kind art ({:?})", row.map(|r| (r.class, r.metal_kind))));
        }
    }
    let lit = in_family(&families, &LIT_PAINT);
    // Good Egg's capsule (8); every Gearmo's body is a PROGRAM_COATS coat (m17), its head ATLAS_PAINT (RTAAA-041, RTAAA-046).
    assert!(lit.len() >= 8, "the lit paint: {}", lit.len());
    let mut coats = 0;
    for &(pm, pn, roughness) in &PROGRAM_COATS {
        for (model, material) in in_family(&families, &[(pm, pn)]) {
            coats += 1;
            let row = review.merged(model, material);
            if !row.as_ref().is_some_and(|r| {
                r.class == Some(Class::Gloss) && r.roughness == Some(roughness) && r.metal == Some(0.0) && r.keep_program && r.traced_hidden != Some(true) && r.colour.is_none()
            }) {
                faults.push(format!("program coat {model} {material}: not a gloss {roughness} that keeps its program ({:?})", row.map(|r| (r.class, r.roughness, r.keep_program))));
            }
        }
    }
    assert!(coats >= 9, "the program coats: {coats}");
    let atlas = in_family(&families, &ATLAS_PAINT);
    assert_eq!(atlas.len(), ATLAS_PAINT.len(), "each atlas paint a material of the game");
    for &(model, material) in &atlas {
        let row = review.merged(model, material);
        let want = ATLAS_PAINT_FACE;
        let ok = row.as_ref().is_some_and(|r| {
            r.class == Some(Class::Dielectric)
                && !r.keep_program
                && r.metal == Some(0.0)
                && r.roughness == Some(ATLAS_PAINT_ROUGHNESS)
                && r.traced_hidden != Some(true)
                && r.colour == Some(want)
        });
        if !ok {
            faults.push(format!("atlas paint {model} {material}: not paint in its atlas's colour {want:?} ({:?})", row.map(|r| (r.class, r.metal, r.colour))));
        }
        if in_family(&families, &BARE_METALS).contains(&(model, material)) {
            faults.push(format!("atlas paint {model} {material}: also a bare metal"));
        }
    }
    for &(model, material) in &lit {
        let row = review.merged(model, material);
        if !row.as_ref().is_some_and(|r| r.class == Some(Class::Dielectric) && r.keep_program && r.metal == Some(0.0) && r.traced_hidden != Some(true) && r.colour.is_none()) {
            faults.push(format!("lit paint {model} {material}: not lit paint that keeps its program ({:?})", row.map(|r| (r.class, r.metal_kind))));
        }
    }
    // A live glow (LIVE_GLOWS, by name only) keeps its program as an emissive: its colour is its live vertex colour,
    // which no cooked base holds (RTAAA-043).
    let live_glows = in_family(&families, &LIVE_GLOWS);
    for (model, material) in families.keys() {
        let Some(row) = review.merged(model, material) else { continue };
        let glow = live_glows.contains(&(model.as_str(), material.as_str())) && row.class == Some(Class::Emissive);
        if row.keep_program && !glow && !matches!(row.class, Some(Class::Gloss | Class::Dielectric | Class::Painted)) {
            faults.push(format!("{model} {material}: kind program on a {:?} (a clear or metal class has no program to keep)", row.class));
        }
    }
    assert!(faults.is_empty(), "{}", faults.join("\n"));
}

/// The pipes' rows as the program mends a pak cooked before them (rt_mends.h): the same numbers in both, and the surface a
/// panel of that light.
#[test]
fn the_pipes_rows_are_the_programs_mend() {
    let mend = include_str!("../../../../runtime/src/render/core/rt_mends.h");
    let number = |name: &str| -> f32 {
        let at = mend.find(&format!("{name} = ")).unwrap_or_else(|| panic!("rt_mends.h names {name}")) + name.len() + 3;
        let end = mend[at..].find(['f', ',', ';']).unwrap() + at;
        mend[at..end].parse().unwrap_or_else(|_| panic!("{name}: {:?}", &mend[at..end]))
    };
    assert_eq!(number("kRtPipeRoughness"), LIVE_NEON_ROUGHNESS);
    assert_eq!((number("kRtPipeCandela"), number("kRtPipeLight")), LIVE_NEON_LIGHT);
    assert!(mend.contains(&format!("kRtPipeMaterial = \"{}\"", LIVE_NEON[0].1)));
    let rows: Vec<&str> = include_str!("../../data/materials.tsv").lines().filter(|l| l.contains("astrostarplatebedroom/silver_v(3)")).collect();
    assert_eq!(rows.len(), 1, "{rows:?}");
    let cells: Vec<&str> = rows[0].split('\t').collect();
    assert_eq!((cells[1], cells[2]), ("", "panel"));
    assert_eq!(cells[3], format!("rough={LIVE_NEON_ROUGHNESS} coat=0 emission={}", LIVE_NEON_LIGHT.1));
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
        if c.len() >= 30 && c[0] != "NebulaPlaceholder" {
            cooked.entry((c[0].clone(), c[1].clone())).or_insert(c);
        }
    }
    let (want, got): (BTreeSet<_>, BTreeSet<_>) = (families.keys().collect(), cooked.keys().collect());
    assert_eq!(want.difference(&got).count() + got.difference(&want).count(), 0, "the census's pairs and the cook's: {:?} {:?}",
               want.difference(&got).take(5).collect::<Vec<_>>(), got.difference(&want).take(5).collect::<Vec<_>>());
    // Columns: 2 class, 3 roughness, 4 metal, 5 ior, 7 tint keep, 9 emission, 13 hidden, 14 lens, 15 drawn sheen,
    // 17 twin backface, 19 glow strength.
    let (crystals, crystal_shells) = (in_family(&families, &CRYSTAL_BODIES), in_family(&families, &CRYSTAL_SHELLS));
    let crystal_sheens = in_family(&families, &CRYSTAL_SHEENS);
    let clear_crystals = in_family(&families, &CLEAR_CRYSTALS);
    let program = in_family(&families, &TIER_C_PROGRAM);
    let kept: BTreeSet<_> = program.union(&in_family(&families, &TIER_C_COAT_PROGRAM)).copied().collect();
    let insides = in_family(&families, &UNLIT_INSIDES);
    let coated: BTreeSet<(&str, &str)> = TIER_B_COATED.iter().copied().collect();
    let purple = in_family(&families, &PURPLE_COINS);
    let coins = in_family(&families, &GOLD_COLLECTIBLES);
    let gold: BTreeSet<_> = coins.union(&program).copied().collect();
    let bare = in_family(&families, &BARE_METALS);
    let lit_paint = in_family(&families, &LIT_PAINT);
    let program_coats: BTreeMap<(&str, &str), f32> =
        PROGRAM_COATS.iter().flat_map(|&(pm, pn, r)| in_family(&families, &[(pm, pn)]).into_iter().map(move |k| (k, r))).collect();
    let atlas_paint = in_family(&families, &ATLAS_PAINT);
    let (live_brass, live_glows) = (in_family(&families, &LIVE_BRASS), in_family(&families, &LIVE_GLOWS));
    let backed = in_family(&families, &BACKED_WINDOWS);
    let globes = in_family(&families, &WATER_GLOBES);
    let live_panes = in_family(&families, &LIVE_PANES);
    let (airs, fills) = (in_family(&families, &AIR_BUBBLES), in_family(&families, &HIDDEN_FILLS));
    let (ice_floors, ice_shells) = (in_family(&families, &ICE_FLOORS), in_family(&families, &ICE_SHELLS));
    let (ice_blocks, water_balls) = (in_family(&families, &ICE_BLOCKS), in_family(&families, &WATER_BALLS));
    let (spheres, sphere_shells) = (in_family(&families, &SPHERES), in_family(&families, &SPHERE_SHELLS));
    let tier_c = in_family(&families, &TIER_C_MEMBERS);
    let tier_b: BTreeSet<_> = in_family(&families, &TIER_B_MEMBERS).union(&in_family(&families, &CLEARCOAT_MEMBERS)).copied().collect();
    let soft = in_family(&families, &SOFT_BEINGS);
    let stones = in_family(&families, &STONE_NOT_CLEAR);
    let (mut faults, mut checked) = (Vec::new(), 0usize);
    let mut gems = (0usize, 0usize);
    let mut painted_metals = 0usize;
    for ((model, material), f) in &families {
        let c = &cooked[&(model.clone(), material.clone())];
        let (class, glow) = (c[2].as_str(), c[19].parse::<f32>().unwrap_or(0.0));
        let pair = format!("{model} {material}");
        checked += 1;
        let not_fire = NOT_FIRE.iter().any(|(m, n, _)| m == model && n == material);
        match f.as_str() {
            "fire or lava" if class == "metal" => faults.push(format!("{pair}: fire as a metal")),
            "fire or lava" if !not_fire && !matches!(class, "emissive" | "painted") && glow == 0.0 => faults.push(format!("{pair}: fire neither self-lit nor a light ({class})")),
            // A sheen shell is left out while tracing (nothing is left to the game's raster), or one of KEPT_SHELLS.
            "highlight or sheen shell" if c[13] != "1" && !KEPT_SHELLS.iter().any(|(m, n, _)| m == model && n == material) => {
                faults.push(format!("{pair}: a shell drawn"))
            }
            "painted sheen over a body" if c[15] != "1" => faults.push(format!("{pair}: a sheen not drawn over its body")),
            "waterfall or foam" if class != "water_foam" => faults.push(format!("{pair}: a fall as {class}")),
            "black hole core" if c[14] != "1" => faults.push(format!("{pair}: a black hole with no lens")),
            _ => {}
        }
        // No pair is left to the game's raster (AAA 12-10).
        if review.merged(model, material).is_some_and(|r| r.traced_raster) {
            faults.push(format!("{pair}: left to the game's raster"));
        }
        if stones.contains(&(model.as_str(), material.as_str())) && class != "gloss" {
            faults.push(format!("{pair}: a stone cooked as {class}"));
        }
        if f == "waterfall or foam" && material.to_ascii_lowercase().contains("backface") && c[17] != "1" {
            faults.push(format!("{pair}: a fall's back face not a twin"));
        }
        // As test 3: clear glass keeps 0.15 of its tint, a shell (its row's thickness 0) or a crystal (ior 1.7 or more)
        // 0.35, an ice floor and the Ice Flower's forms 0.7. A water globe is held at WATER_GLOBE's tint exactly (below).
        // The ice blocks and the water balls (m17) are held at ICE's and WATER_GLOBE's tint exactly (below).
        let ice = ice_floors.contains(&(model.as_str(), material.as_str())) || ice_blocks.contains(&(model.as_str(), material.as_str()));
        let water_globe = globes.contains(&(model.as_str(), material.as_str())) || water_balls.contains(&(model.as_str(), material.as_str()));
        let cell = |i: usize| c[i].parse::<f32>().unwrap_or(f32::NAN);
        let exact = |recipe: &Recipe| {
            class == recipe.class
                && recipe.tint_keep.is_none_or(|t| (cell(7) - t).abs() <= 0.005)
                && recipe.ior.is_none_or(|i| (cell(5) - i).abs() <= 0.005)
                && recipe.roughness.is_none_or(|r| (cell(3) - r).abs() <= 0.005)
        };
        if ice_blocks.contains(&(model.as_str(), material.as_str())) && !exact(&ICE) {
            faults.push(format!("{pair}: an ice block cooked {class} roughness {} ior {} tint {}", c[3], c[5], c[7]));
        }
        if water_balls.contains(&(model.as_str(), material.as_str())) && !exact(&WATER_GLOBE) {
            faults.push(format!("{pair}: a water ball cooked {class} roughness {} ior {} tint {}", c[3], c[5], c[7]));
        }
        let shell = review.merged(model, material).is_some_and(|r| r.thickness == Some(0.0));
        let most = clear_tint_most(c[5].parse::<f32>().ok(), shell);
        if matches!(class, "glass" | "translucent" | "water") && !ice && !water_globe && !ICE_FORMS.contains(&model.as_str()) && c[7].parse::<f32>().is_ok_and(|t| t > most + 0.005) {
            faults.push(format!("{pair}: {class} keeps {} of its tint", c[7]));
        }
        // The universal families as cooked (tests 9 to 13 read the rows; here the cook's own numbers).
        let key = (model.as_str(), material.as_str());
        let number = |i: usize| c[i].parse::<f32>().unwrap_or(f32::NAN);
        if crystals.contains(&key) && (class != "glass" || (number(5) - 1.78).abs() > 0.005 || number(3) > 0.02 || c[13] == "1") {
            faults.push(format!("{pair}: a crystal cooked {class} ior {} roughness {} hidden {}", c[5], c[3], c[13]));
        }
        if (crystal_shells.contains(&key) || ice_shells.contains(&key) || sphere_shells.contains(&key)) && c[13] != "1" {
            faults.push(format!("{pair}: a family's painted shell drawn while tracing"));
        }
        if crystal_sheens.contains(&key) && (c[13] != "1" || glow != 0.0) {
            faults.push(format!("{pair}: a cage's sheen drawn while tracing, or a light"));
        }
        // Over 1.0: the record packs 1.0 as 0, the class's own glass 1.5 (Agent 10 12-10 17:45).
        if airs.contains(&key) && (class != "glass" || number(5) <= 1.0 || number(5) >= AIR_MOST) {
            faults.push(format!("{pair}: an air bubble cooked {class} ior {}", c[5]));
        }
        if fills.contains(&key) && c[13] != "1" {
            faults.push(format!("{pair}: a glass planet's warp shell drawn while tracing"));
        }
        if bare.contains(&key) && (class != "metal" || number(4) < 1.0) && c[24] != PAINTED_METAL_RULE {
            faults.push(format!("{pair}: a bare metal cooked {class} metal {}", c[4]));
        }
        if gold.contains(&key) && (class != "gloss" || number(4) < 0.9) {
            faults.push(format!("{pair}: a gold collectible cooked {class} metal {}", c[4]));
        }
        // A coin's colour is gold's F0, its sheen's hue a tint: each channel (linear) from F0 x (1 - METAL_TINT) to F0.
        if coins.contains(&key) {
            let f0 = hit_record::METAL_KINDS.iter().find(|(n, _)| *n == GOLD_KIND).unwrap().1;
            let base: Vec<f32> = c[8].split_whitespace().map(|v| v.parse::<f32>().unwrap_or(f32::NAN)).collect();
            let linear = |v: f32| if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) };
            if base.len() != 3 || (0..3).any(|i| !(f0[i] * (1.0 - hit_record::METAL_TINT) - 0.01..=f0[i] + 0.01).contains(&linear(base[i]))) {
                faults.push(format!("{pair}: a coin's colour {} not gold's F0 {f0:?} in its tint", c[8]));
            }
        }
        let violet = c[8].split(' ').filter_map(|v| v.parse::<f32>().ok()).zip(PURPLE_COLOUR).all(|(got, want)| (got - want).abs() <= 0.006);
        if purple.contains(&key) && (class != "gloss" || (number(4) - PURPLE_METAL).abs() > 0.005 || c[13] == "1" || !violet) {
            faults.push(format!("{pair}: the purple coin cooked {class} metal {}", c[4]));
        }
        // Gearmo's atlas paint cooks dielectric in its row's colour, its program not kept (RTAAA-041).
        if atlas_paint.contains(&key) {
            let want = ATLAS_PAINT_FACE;
            let base_ok = c[8].split(' ').filter_map(|v| v.parse::<f32>().ok()).zip(want).filter(|(got, w)| (got - w).abs() <= 0.006).count() == 3;
            if class != "dielectric" || c[13] == "1" || !base_ok || c[24] == rt_measure::PROGRAM_KEPT {
                faults.push(format!("{pair}: atlas paint cooked {class} base {} rule {:?}", c[8], c[24]));
            }
        }
        // The Observatory's brass and compass star cook with their live program (RTAAA-043): never the clear glass
        // that drew them black.
        if live_brass.contains(&key) && (class != "gloss" || number(4) != 1.0 || c[13] == "1" || c[24] != rt_measure::PROGRAM_KEPT) {
            faults.push(format!("{pair}: live brass cooked {class} metal {} hidden {} rule {:?}", c[4], c[13], c[24]));
        }
        if live_glows.contains(&key) && (class != "emissive" || c[13] == "1" || c[24] != rt_measure::PROGRAM_KEPT) {
            faults.push(format!("{pair}: a live glow cooked {class} hidden {} rule {:?}", c[13], c[24]));
        }
        // Lit paint cooks dielectric, drawn, its live program kept: a Gearmo's colour is its own C0 (RTAAA-046).
        if lit_paint.contains(&key) && (class != "dielectric" || c[13] == "1" || c[24] != rt_measure::PROGRAM_KEPT) {
            faults.push(format!("{pair}: lit paint cooked {class} hidden {} rule {:?}", c[13], c[24]));
        }
        if let Some(&roughness) = program_coats.get(&key) {
            if class != "gloss" || (number(3) - roughness).abs() > 0.005 || number(4) != 0.0 || c[13] == "1" || c[24] != rt_measure::PROGRAM_KEPT {
                faults.push(format!("{pair}: a program coat cooked {class} roughness {} metal {} rule {}", c[3], c[4], c[24]));
            }
        }
        if kept.contains(&key) && c[24] != rt_measure::PROGRAM_KEPT {
            faults.push(format!("{pair}: a star's colour program dropped (rule {:?})", c[24]));
        }
        if (insides.contains(&key) || coated.contains(&key)) && (class != "painted" || c[13] == "1") {
            faults.push(format!("{pair}: an inside or a coated panel cooked {class} hidden {}", c[13]));
        }
        // A kept sprite (kind sprite: Flip-Swap's dashes) cooks its sprite as a painted reflection, never the traced sun's
        // highlight in its place.
        if review.merged(model, material).is_some_and(|r| r.keep_sprite) && c[24].starts_with("a painted highlight sprite") {
            faults.push(format!("{pair}: a kept sprite cooked as the traced sun's highlight (share {})", c[10]));
        }
        // A lake body cooks its program's own colour (its base as read: the program kept), drawn, passing nothing.
        if let Some((.., lake)) = ICE_LAKES.iter().find(|(m, b, ..)| (*m, *b) == key) {
            let base: Vec<f32> = c[8].split(' ').filter_map(|v| v.parse().ok()).collect();
            let kept = base.len() == 3 && (0..3).all(|i| (base[i] - lake[i]).abs() <= 0.006);
            let silver = (ICE_LAKE_METAL.0 - 0.005..=ICE_LAKE_METAL.1 + 0.005).contains(&number(4)) && (number(3) - ICE_LAKE_ROUGHNESS).abs() <= 0.006;
            if !silver {
                faults.push(format!("{pair}: a lake body cooked metal {} roughness {}, no mirror-ice silver share", c[4], c[3]));
            }
            if class != "glass" || number(6) != 0.0 || c[13] == "1" || !kept {
                faults.push(format!("{pair}: a lake body cooked {class} transmission {} hidden {} base {} (its program's {lake:?})", c[6], c[13], c[8]));
            }
        }
        if ice && (class != "glass" || (number(5) - 1.31).abs() > 0.005 || c[13] == "1") {
            faults.push(format!("{pair}: ice cooked {class} ior {} hidden {}", c[5], c[13]));
        }
        // A sphere keeps its own tint (SPHERE_TINTS), within the cook's two places.
        let sphere_tint = SPHERE_TINTS.iter().find(|(m, n, _)| (*m, *n) == key).map_or(0.15, |(.., t)| *t);
        if spheres.contains(&key) && (class != "glass" || number(3) > 0.02 || (number(7) - sphere_tint).abs() > 0.005 || c[13] == "1") {
            faults.push(format!("{pair}: a glass sphere cooked {class} roughness {} tint {} hidden {}", c[3], c[7], c[13]));
        }
        // A reviewed Tier A metal cooks metal 1 at its finish: polished when the game paints it as a mirror (column 10),
        // else by its name (tier_a_finish); the owner's own finish stands over both (OWNER_FINISHES).
        if class == "metal" && review.merged(model, material).is_some_and(|r| r.class == Some(Class::Metal)) {
            let finish = owner_finish(model, material).unwrap_or_else(|| tier_a_finish(material, number(10)));
            if number(4) < 1.0 || (number(3) - finish).abs() > 0.005 {
                faults.push(format!("{pair}: tier A cooked metal {} roughness {}, its finish {finish} (share {})", c[4], c[3], c[10]));
            }
        }
        // No glass whose colour is wholly a live program (the cook's read base PROGRAM_READ_BASE under the class rule):
        // it draws black over nothing. Its family is LIVE_PROGRAMS; a live pane cooks a crisp clear coat, drawn.
        if class == "glass" && c[13] != "1" && c[24] == "blended with a painted reflection or a warp" && c[8] == PROGRAM_READ_BASE {
            faults.push(format!("{pair}: glass of a live program's read base {} (drawn black over nothing)", c[8]));
        }
        if live_panes.contains(&key) && (class != "gloss" || (number(3) - 0.02).abs() > 0.006 || number(4) != 0.0 || c[13] == "1" || c[24] != rt_measure::PROGRAM_KEPT) {
            faults.push(format!("{pair}: a live pane cooked {class} roughness {} metal {} hidden {} rule {}", c[3], c[4], c[13], c[24]));
        }
        // A live pane transmits fully: no painted share over the sky it shows (RTAAA-055: 0.50 was a grey veil, 3.5x the PT).
        if live_panes.contains(&key) && number(10) != 0.0 {
            faults.push(format!("{pair}: a live pane with a painted share {}", c[10]));
        }
        // A Tier B unlit tone (hit_record::unlit_tone_rule: Space Junk's MetalA_v panels) is painted as the game draws
        // it, its art's teal, never lit black in space: the coat over it is the renderer's to add (agent-board 12-09).
        let tone = tier_b.contains(&key) && class == "painted" && c[24] == hit_record::UNLIT_TONE;
        if (tier_b.contains(&key) || tier_c.contains(&key)) && ((class != "gloss" && !tone) || number(4) != 0.0) {
            faults.push(format!("{pair}: a coat cooked {class} metal {}", c[4]));
        }
        if (tier_c.contains(&key) || gold.contains(&key)) && (glow <= 0.0 || c[9].split_whitespace().all(|v| v.parse::<f32>().unwrap_or(0.0) == 0.0)) {
            faults.push(format!("{pair}: a collectible cooked with no glow ({glow}) or emission {}", c[9]));
        }
        if tier_c.contains(&key) || gold.contains(&key) {
            let most = |i: usize| c[i].split_whitespace().filter_map(|v| v.parse::<f32>().ok()).fold(0.0f32, f32::max);
            let share = if most(8) > 0.0 { most(9) / most(8) } else { f32::INFINITY };
            if (share - TIER_C_GLOW_SHARE).abs() > TIER_C_GLOW_SHARE_SLACK {
                faults.push(format!("{pair}: its glow on screen {share:.2} of its colour (emission {} over its record {}), not {TIER_C_GLOW_SHARE}", c[9], c[8]));
            }
        }
        if POLARIS.contains(&key) && !c[8].split(' ').filter_map(|v| v.parse::<f32>().ok()).all(|v| v <= POLARI_VALUE_MOST + 0.005) {
            faults.push(format!("{pair}: Polari cooked {}, not deep chocolate-brown", c[8]));
        }
        // The water globes cook as glass, drawn, at their row's tint, in their row's hue (RTAAA-024): with no row a globe
        // cooked clear white and showed no water.
        let hue_in = |hues: (f32, f32)| {
            let v: Vec<f32> = c[8].split(' ').filter_map(|v| v.parse::<f32>().ok()).collect();
            v.len() == 3 && (hues.0..=hues.1).contains(&super::super::material_marks::hue_saturation([v[0], v[1], v[2]]).0)
        };
        for (members, tint, ior, hues, what) in [
            (&globes, WATER_GLOBE.tint_keep, Some(WATER_GLOBE_IOR), WATER_GLOBE_HUE, "a water globe"),
        ] {
            let tint_ok = tint.is_none_or(|t| (number(7) - t).abs() <= 0.005);
            let ior_ok = ior.is_none_or(|i| (number(5) - i).abs() <= 0.015);
            if members.contains(&key) && (class != "glass" || c[13] == "1" || !tint_ok || !ior_ok || !hue_in(hues)) {
                faults.push(format!("{pair}: {what} cooked {class} ior {} tint {} hidden {} base {}", c[5], c[7], c[13], c[8]));
            }
        }
        // A backed window cooks a clear coat over its pale silver pane, drawn (RTAAA-032): never glass on the opaque
        // layer, where its body never runs. Gloss is shaded by the tracer whatever the game's own channel sums (column
        // 11, HIT_LIT, is 0 on the Starshrooms' windows), so the class is the check, not that column.
        let silver = c[8].split(' ').filter_map(|v| v.parse::<f32>().ok()).zip(BACKED_COLOUR).all(|(got, want)| (got - want).abs() <= 0.006);
        if backed.contains(&key) && (class != "gloss" || (number(3) - 0.02).abs() > 0.006 || number(4) != 0.0 || c[13] == "1" || !silver) {
            faults.push(format!("{pair}: a backed window cooked {class} roughness {} metal {} hidden {} base {}", c[3], c[4], c[13], c[8]));
        }
        if FOAM_SPLASHES.contains(&key) && !(FOAM_ROUGHNESS.0 - 0.005..=FOAM_ROUGHNESS.1 + 0.005).contains(&number(3)) {
            faults.push(format!("{pair}: splash foam cooked roughness {}", c[3]));
        }
        if soft.contains(&key) && (class != "dielectric" || number(4) != 0.0 || !(SOFT_ROUGHNESS.0..=SOFT_ROUGHNESS.1).contains(&number(3))) {
            faults.push(format!("{pair}: a Luma or Polari cooked {class} roughness {} metal {}", c[3], c[4]));
        }
        if f == "character" && (class == "metal" || number(4) > 0.0) && !CHARACTER_METALS.iter().any(|(m, n, _)| family_matches(m, model) && family_matches(n, material)) {
            faults.push(format!("{pair}: a character cooked {class} metal {}", c[4]));
        }
        if (c[13] == "1" || c[14] == "1") && glow != 0.0 {
            faults.push(format!("{pair}: left out while tracing, yet a light"));
        }
        // Column 20, what made it a light: none is lit by its class alone (12-10, Agent 9's mark); a light is a
        // row of rt_glow.tsv, a lava or sun by name, or the bloom pass's.
        if c[20] == "class" && glow != 0.0 {
            faults.push(format!("{pair}: a light by its class alone ({glow})"));
        }
        // Column 29, the paint (hit_record::paint_colour): a metal cooked a metal never wears coloured paint unless its
        // review row names its kind (or it is the owner's Tier A), and one the law made painted metal does, as a satin
        // coat of metal 0 (painted_not_bare, both ways). A kind the cook guessed is no exemption. A glass row's metal is
        // its back silvering, never a bare metal (under_painted_metal_law: the Beacon's ring).
        let paint: Vec<f32> = c[29].split(' ').filter_map(|v| v.parse().ok()).collect();
        let painted = (paint.len() == 3 && painted_not_bare([paint[0], paint[1], paint[2]])) || named_for_paint(material);
        let reviewed_kind = review.merged(model, material).and_then(|row| row.metal_kind).unwrap_or(0);
        if (class == "metal" || (class != "glass" && number(4) >= 0.5)) && painted && !painted_metal_exempt(model, material, reviewed_kind) {
            faults.push(format!("{pair}: coloured paint ({}) cooked a bare metal", c[29]));
        }
        if c[24] == PAINTED_METAL_RULE {
            painted_metals += 1;
            if !painted || class != "gloss" || number(4) != 0.0 || (number(3) - PAINTED_METAL_ROUGHNESS).abs() > 0.006 {
                faults.push(format!("{pair}: painted metal cooked {class} metal {} roughness {} paint {}", c[4], c[3], c[29]));
            }
        }
        // Columns 25 thickness, 26 measured, 27 closed: a gem is as thick as its closed solid, or an open sheet
        // (gem_thickness, Agent 10's m16 gem law); no other cooked glass is a gem.
        if is_gem(class == "glass", number(5)) {
            let (thickness, measured, closed) = (number(25), number(26), c[27] == "1");
            let want = gem_thickness(measured, closed);
            if (thickness - want).abs() > 0.006 * want.max(1.0) {
                faults.push(format!("{pair}: a gem cooked thickness {thickness}, its own {want} (measured {measured}, closed {closed})"));
            }
            if !crystals.contains(&key) {
                faults.push(format!("{pair}: a gem outside the gem family"));
            }
            // Column 28 the body, 7 the tint kept: a crystal that holds something clear cut, every other jade.
            let want = if in_family(&families, &TINTED_CAGES).contains(&key) { TINTED_CAGE } else if clear_crystals.contains(&key) { CLEAR_CRYSTAL } else { CRYSTAL };
            if (number(28) - want.body.unwrap()).abs() > 0.006 || (number(7) - want.tint_keep.unwrap()).abs() > 0.006 {
                faults.push(format!("{pair}: a gem cooked body {} tint {}, not its kind's {:?} {:?}", c[28], c[7], want.body, want.tint_keep));
            }
            if closed { gems.0 += 1 } else { gems.1 += 1 }
        }
    }
    assert!(gems.0 >= 75 && gems.1 >= 30, "the gems cooked closed {} and open {}", gems.0, gems.1);
    assert!(painted_metals >= PAINTED_METALS_LEAST, "the painted metals: {painted_metals}");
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

/// A review row's colour is the art's, encoded (hit_record::Decided::colour, pbr_pack::by_review): where it stands for a
/// material whose signature row (materials.tsv) gives a linear albedo, it is that albedo encoded once. The Star Chips'
/// rows held the albedo itself, which the shader then decoded a second time: the blue chip traced navy, the yellow one
/// brown-orange.
#[test]
fn a_review_colour_over_a_signature_albedo_is_it_encoded_once() {
    const SIGNATURES: &str = include_str!("../../data/materials.tsv");
    let mut albedo: BTreeMap<String, [f64; 3]> = BTreeMap::new();
    for line in SIGNATURES.lines().filter(|l| !l.starts_with('#')) {
        let cells: Vec<&str> = line.split('\t').collect();
        let Some(given) = cells.iter().find_map(|c| c.trim().strip_prefix("albedo=")) else { continue };
        let v: Vec<f64> = given.split(',').filter_map(|x| x.trim().parse().ok()).collect();
        if let (Some(name), [r, g, b]) = (cells.get(1), v.as_slice()) {
            albedo.insert(name.trim().to_ascii_lowercase(), [*r, *g, *b]);
        }
    }
    let mut met = 0usize;
    let mut wrong = Vec::new();
    for (line, row) in material_rows() {
        let colour: Vec<f64> = row["colour"].split_whitespace().filter_map(|x| x.parse().ok()).collect();
        let name = format!("{}/{}", row["model"], row["material"]).to_ascii_lowercase();
        let (Some(linear), [r, g, b]) = (albedo.get(&name), colour.as_slice()) else { continue };
        met += 1;
        let want = linear.map(super::super::materials_table::encoded);
        if [*r, *g, *b].iter().zip(want).any(|(c, w)| (c - w).abs() > 0.002) {
            wrong.push(format!("line {line} {name}: colour {r} {g} {b}, its albedo {linear:?} encoded is {:.3} {:.3} {:.3}", want[0], want[1], want[2]));
        }
    }
    assert!(met >= 2, "the Star Chips' rows are met ({met})");
    assert!(wrong.is_empty(), "a review colour over a signature albedo is it encoded once:\n{}", wrong.join("\n"));
}

/// Surfaces the census still files under water, falls or fire, or would file there: the fluid registry (fluid.tsv)
/// lists every row of those three families, so such a pair moves only together with its registry row.
const FILED_WITH_THE_FLUIDS: [(&str, &str); 33] = [
    ("astrodomeskya", "WaterMat_v"),
    ("bumpappearplanet", "mizu_soko_v_x"),
    ("coinblock", "FireBarCore_Mat_v"),
    ("dinopackunbattlelv2planet", "Lava_v"),
    ("electricbazooka", "WaterBazooka0_v"),
    ("electricbazooka", "WaterBazooka1_v"),
    ("electricbazooka", "WaterBazooka2_v"),
    ("electricbazookabreak", "WaterBazooka1_v"),
    ("exterminatemerameraplanet", "FloorMat_v"),
    ("firebarcore", "FireBarCore_Mat_v"),
    ("firebubble", "lambert17"),
    ("firepressure", "FirePressure1_v"),
    ("firepressure", "FirePressure2_v"),
    ("foresthomeplanet", "seal00_v_x"),
    ("icelavaislandlavamovablestepa", "Lava_v"),
    ("icemountainplanet", "Blue01_v_x"),
    ("iceringfireplanet", "Lava_01_v"),
    ("mechakoopapartsarmright", "Flame_v"),
    ("mechakoopapartsbodylow", "Flame_v"),
    ("minihatenagalaxy", "FireBarCore_Mat_v"),
    ("miniicevolcanogalaxy", "Yellow_v"),
    ("miniicevolcanogalaxy", "lambert33_v"),
    ("mirrormodeltwinfalllake", "mizunaka_renga_v"),
    ("oceanjshapeplanet", "Lava2_v"),
    ("oceanpierfloatera", "OceanPierFloaterAMat_v"),
    ("twinfalllakeplanet", "mizunaka_tuchi_v"),
    ("waterbazooka", "WaterBazooka1_v"),
    ("waterbazooka", "WaterBazooka2_v"),
    ("waterbazookabreak", "WaterBazooka1_v"),
    ("waterpressure", "WaterPressure1_v"),
    ("waterpressure", "WaterPressure2_v"),
    ("waterroadcaveplanet", "stream_v_x"),
    ("waterroadcaveplanetlow", "WaterRoadCaveStepA:PhantomCaveStepA_00_v"),
];

/// Row 489: the census's families were given by names, so a model called ice had its rocks and its wood filed as ice,
/// and the guards judged them as ice. A surface materials.tsv names (by its `only`, or first in its `seen on`) is filed
/// under a family that can be made of that substance. The families that are no kind of stuff (character, lamp or glow,
/// sky, other surface and the like) hold anything.
#[test]
fn a_surface_is_filed_as_what_it_is_made_of() {
    use materials_table::Family as F;
    let (families, _) = census();
    let tables = materials_table::shipped().expect("the shipped tables");
    let (head, rows) = table_rows(include_str!("../../data/materials.tsv"));
    assert_eq!((head[1], head[2], head[6]), ("only", "substance", "seen on"));
    let mut named: BTreeMap<(&str, &str), &str> = BTreeMap::new();
    for (_, c) in &rows {
        if let Some(pair) = c[1].split_once('/') {
            named.insert(pair, c[2]);
        }
    }
    for (_, c) in &rows {
        if c[1].is_empty() {
            if let Some(pair) = c.get(6).and_then(|seen| seen.split(" +").next()).and_then(|seen| seen.split_once('/')) {
                named.entry(pair).or_insert(c[2]);
            }
        }
    }
    let mut faults = Vec::new();
    let mut held = 0;
    for (&(model, material), &substance) in &named {
        let Some(filed) = families.get(&(model.to_string(), material.to_string())) else { continue };
        let made = tables.substances.get(substance).expect("a substance").family;
        // Paint lies on stone and wood as on metal; painted metal is metal.
        let paint = made == F::Paint && substance != "painted-metal";
        let can = match filed.as_str() {
            "metal" => matches!(made, F::Metal | F::Paint),
            "wood" => made == F::Wood || paint,
            "ice" => matches!(made, F::Ice | F::Glass),
            "snow" => made == F::Snow,
            "sand" => matches!(made, F::Earth | F::Stone),
            "stone or ground" => matches!(made, F::Stone | F::Earth) || paint || substance == "lava-crust",
            "foliage" => made == F::Leaf,
            "water" => matches!(made, F::Water | F::Liquid),
            "waterfall or foam" => made == F::Water,
            // Bodies and flames named fire that are none stand in NOT_FIRE, each with why.
            "fire or lava" => matches!(made, F::Lava | F::Star | F::Light) || NOT_FIRE.iter().any(|(m, n, _)| *m == model && *n == material),
            _ => continue,
        };
        held += 1;
        if !can && !FILED_WITH_THE_FLUIDS.contains(&(model, material)) {
            faults.push(format!("{model} {material}: filed as {filed}, made of {substance}"));
        }
    }
    assert!(held > 700, "only {held} surfaces held: the tables are no longer read");
    assert!(faults.is_empty(), "{} surfaces filed as what they are not made of:\n{}", faults.len(), faults.join("\n"));
}
