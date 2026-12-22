// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The fifteen rules of the surface census (C-01 to C-15) over the finished game file: every surface is judged as the file
//! holds it. The gate runs this (import/census). Run by hand: PBR_DISC=<disc image> LUMA_GAME_PAK=<game.pak>, --ignored;
//! PBR_OUT=<folder> writes what every rule lists there (census.txt).
//!
//! data/census_known.tsv names what breaks a rule today and is still to be mended. A failure it does not name fails this
//! test, and so does a line of it that no longer fails: the list can only shrink.

use nebula_import::cook::census_invariants::{corpus_of, judge, shipped, sources};
use nebula_import::cook::{pbr_pack, store};
use std::collections::BTreeSet;
use std::path::PathBuf;

const KNOWN: &str = include_str!("../data/census_known.tsv");

#[test]
#[ignore = "needs a disc and its game file: PBR_DISC, LUMA_GAME_PAK"]
fn the_finished_game_file_passes_the_fifteen_rules() {
    let disc = PathBuf::from(std::env::var("PBR_DISC").expect("PBR_DISC names the disc image"));
    let pak = PathBuf::from(std::env::var("LUMA_GAME_PAK").expect("LUMA_GAME_PAK names the disc's game.pak"));
    let tables = shipped().unwrap();
    let pack = pbr_pack::Pack::read(&store::read_file(&pak, pbr_pack::PATH).expect("the game file has no surfaces' section")).unwrap();
    let corpus = corpus_of(&disc, &tables, Some(&pack)).unwrap();
    assert!(corpus.surfaces.iter().filter(|f| f.finished.is_some()).count() > 7000, "the game file's surfaces are not the disc's");
    let verdicts = judge(&corpus, &tables, &sources());

    let known: BTreeSet<(&str, &str)> = KNOWN
        .lines()
        .filter(|l| !l.is_empty() && !l.starts_with('#'))
        .map(|l| l.split_once('\t').expect("census_known.tsv: rule, a tab, the name"))
        .collect();
    let mut said = String::new();
    let mut broken: BTreeSet<(&str, &str)> = BTreeSet::new();
    let mut new = Vec::new();
    for v in &verdicts {
        println!("{} {:<52} checked {:>6}  failed {:>4}", v.id, v.what, v.checked, v.failures.len());
        assert!(v.checked > 0, "{} looked at nothing", v.id);
        for (of, why) in v.broken.iter().zip(&v.failures) {
            said += &format!("{}\t{of}\t{why}\n", v.id);
            broken.insert((v.id, of));
            if !known.contains(&(v.id, of.as_str())) {
                new.push(format!("{} {why}", v.id));
            }
        }
    }
    if let Ok(out) = std::env::var("PBR_OUT") {
        std::fs::write(PathBuf::from(out).join("census.txt"), said).unwrap();
    }
    let mended: Vec<String> = known.difference(&broken).map(|(rule, of)| format!("{rule}\t{of}")).collect();
    println!("{} names break a rule, {} failures not on the list, {} lines of the list mended", broken.len(), new.len(), mended.len());
    assert!(new.is_empty(), "{} surfaces break a rule and are not in data/census_known.tsv:\n{}", new.len(), new.join("\n"));
    assert!(mended.is_empty(), "{} lines of data/census_known.tsv no longer fail: take them out\n{}", mended.len(), mended.join("\n"));
}
