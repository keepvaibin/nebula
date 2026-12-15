//! The parts of an imported American game that only the enhanced and the traced picture read, and whose loss the game would
//! not tell: the surfaces' section, the skies, the baked light, the fluid packs, and the colour textures' form. Run with
//! LUMA_GAME_PAK=<game.pak> and --ignored, on a store made by this build's importer.
//!
//! An import whose surfaces the tables do not name leaves the section out and goes on (another region's disc has none):
//! for the American disc that is always a fault of the cook or of data/materials.tsv, and this says so.

use nebula_import::cook::{fluid_pack, pbr_pack, store, texture};
use nebula_import::store_view::PakStore;
use std::path::PathBuf;

const STAGES: usize = 48;

fn pak() -> PathBuf {
    PathBuf::from(std::env::var("LUMA_GAME_PAK").expect("LUMA_GAME_PAK names a game.pak"))
}

#[test]
#[ignore = "needs an imported game: LUMA_GAME_PAK"]
fn the_store_has_its_surfaces_skies_and_baked_light() {
    let pak = pak();
    let view = PakStore::open(&pak).unwrap();
    let files: Vec<&str> = view.files().collect();
    let under = |folder: &str| files.iter().filter(|f| f.trim_start_matches('/').starts_with(&format!("{folder}/"))).count();
    let pack = pbr_pack::Pack::read(&store::read_file(&pak, pbr_pack::PATH).expect("the store has no surfaces' section")).unwrap();
    assert!(pack.records.len() > 4000 && pack.uses.len() > 7000, "{} records, {} uses", pack.records.len(), pack.uses.len());
    assert_eq!(pack.stages.len(), STAGES);
    assert_eq!(under(pbr_pack::SKIES), pack.skies.len(), "a file a sky");
    for sky in &pack.skies {
        let bytes = store::read_file(&pak, &format!("{}/{}", pbr_pack::SKIES, sky.name)).unwrap();
        assert_eq!((bytes.len() as u64, pbr_pack::sum(&bytes)), (sky.bytes, sky.sum), "{}", sky.name);
    }
    let mut lit = 0;
    for stage in &pack.stages {
        let path = format!("{}/{}", pbr_pack::probe_bake::PROBES, stage.name);
        if store::has_file(&pak, &path).unwrap() {
            let probes = pbr_pack::probe_bake::Probes::read(&store::read_file(&pak, &path).unwrap()).unwrap();
            assert_eq!(probes.stage, stage.name);
            assert!(!probes.records.is_empty(), "{path}");
            lit += 1;
        } else {
            println!("{}: no baked light (a stage with no ground)", stage.name);
        }
    }
    println!("{} records, {} uses, {} skies, {lit} stages with baked light", pack.records.len(), pack.uses.len(), pack.skies.len());
    assert_eq!(under(pbr_pack::probe_bake::PROBES), lit, "a file a stage, no other");
    assert!(lit + 4 >= STAGES, "only {lit} of {STAGES} stages have baked light");
}

#[test]
#[ignore = "needs an imported game: LUMA_GAME_PAK"]
fn every_stage_has_both_fluid_packs() {
    let pak = pak();
    let view = PakStore::open(&pak).unwrap();
    for name in ["Fluid.nfld", "FluidMobile.nfld"] {
        let of_tier: Vec<&str> = view.files().filter(|f| f.rsplit('/').next() == Some(name)).collect();
        assert_eq!(of_tier.len(), STAGES, "{name}");
        for path in of_tier {
            fluid_pack::read(&store::read_file(&pak, path).unwrap()).unwrap_or_else(|e| panic!("{path}: {e:?}"));
        }
    }
}

/// A model's opaque disc blocks are BC7 in a computer's store, with their levels down to one texel.
#[test]
#[ignore = "needs an imported game: LUMA_GAME_PAK"]
fn the_models_textures_are_this_devices_blocks_with_their_levels() {
    let pak = pak();
    let view = PakStore::open(&pak).unwrap();
    let files: Vec<String> = view.files().filter(|f| f.to_ascii_lowercase().ends_with(".bdl")).map(str::to_string).collect();
    let (mut by_layout, mut short) = ([0usize; 6], Vec::new());
    for path in &files {
        let bytes = store::read_file(&pak, path).unwrap();
        for at in (0..bytes.len().saturating_sub(texture::HEADER)).step_by(4) {
            if &bytes[at..at + 8] != b"NbTextur" {
                continue;
            }
            let record = &bytes[at..];
            texture::verify_record(record).unwrap_or_else(|e| panic!("{path} at {at}: {e}"));
            let word = |n: usize| u32::from_le_bytes(record[n..n + 4].try_into().unwrap());
            by_layout[usize::from(record[28])] += 1;
            // Levels made here (flag bit 0) go down to one texel.
            if record[30] & 1 != 0 && word(24) != 32 - word(16).max(word(20)).leading_zeros() {
                short.push(format!("{path} at {at}: {} levels of {}x{}", word(24), word(16), word(20)));
            }
        }
    }
    println!("{} models; records by layout (RGBA8, L8, LA8, BC1, ASTC, BC7): {by_layout:?}", files.len());
    assert!(short.is_empty(), "{}", short.join("\n"));
    assert!(by_layout[5] > 4000, "BC7 records: {}", by_layout[5]);
    assert_eq!((by_layout[3], by_layout[4]), (0, 0), "another device's blocks in a computer's store");
}
