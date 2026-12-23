//! How the pictures of every material's art lie on its mesh, over the game's disc: what a finished colour picture can be
//! made of (cook/finished.rs) and what cannot.

use nebula_import::cook::art_split::{self, Node, Split};
use nebula_import::cook::census_invariants::{each_model, shipped};
use nebula_import::cook::debake::debakes;
use nebula_import::cook::debake_map::Laid;
use nebula_import::cook::pbr_pack::{self, Gathered};
use nebula_import::cook::programs::Written;
use std::collections::BTreeSet;

/// PBR_DISC, PBR_OUT (a folder): the whole section cooked with its finished pictures. finished.tsv: a line a material
/// with its record's distance from its art (fits), unfinished.tsv: a line a material that needed a picture and has
/// none, pictures/: each picture's record by its hash.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn write_the_finished_pictures() {
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(out.join("pictures")).unwrap();
    let tables = shipped().unwrap();
    let mut gathered = pbr_pack::gather(disc.as_ref(), &tables).unwrap();
    let pictures = gathered.take_pictures();
    let mut unfinished: Vec<String> = gathered
        .unfinished()
        .iter()
        .map(|(model, material, off, apart, why)| format!("{model}\t{material}\t{off:.4}\t{apart:.4}\t{}\n", why.map_or("no-gain".into(), |w| format!("{w:?}"))))
        .collect();
    unfinished.sort();
    let mut read: Vec<String> = gathered
        .pictured()
        .iter()
        .map(|(model, material, hash, before, after, apart)| format!("{model}\t{material}\t{hash:016x}\t{before:.4}\t{after:.4}\t{apart:.4}\n"))
        .collect();
    read.sort();
    std::fs::write(out.join("pictured.tsv"), read.concat()).unwrap();
    println!("{} materials read one", read.len());
    let mut tinted: Vec<String> = gathered
        .tinted()
        .iter()
        .map(|(model, material, before, after, map)| format!("{model}\t{material}\t{before:.4}\t{after:.4}\t{}\n", if *map { "map" } else { "none" }))
        .collect();
    tinted.sort();
    std::fs::write(out.join("tinted.tsv"), tinted.concat()).unwrap();
    println!("{} materials given corner tints", tinted.len());
    let (pack, report) = gathered.cook(&tables, 16, &mut |_| Ok(())).unwrap();
    let made: std::collections::BTreeSet<u64> = pack.maps.iter().filter(|m| m[1] & !0xFF == pbr_pack::finished::MADE_MARK).map(|m| m[0]).collect();
    assert!(made.iter().all(|h| pictures.contains_key(h)), "a picture the records name is not among those written");
    assert_eq!(made.len(), pictures.len(), "a picture written that no record names");
    let bytes: usize = pictures.values().map(Vec::len).sum();
    let mut fits: Vec<String> = report.fits.iter().map(|(model, material, fit)| format!("{model}\t{material}\t{:.4}\t{}\n", fit.off, fit.map)).collect();
    fits.sort();
    for (hash, record) in &pictures {
        std::fs::write(out.join("pictures").join(format!("{hash:016x}.ntex")), record).unwrap();
    }
    let off = |limit: f64| report.fits.iter().filter(|(_, _, f)| f.off > limit).count();
    let mut why = std::collections::BTreeMap::new();
    for line in &unfinished {
        *why.entry(line.trim_end().rsplit('\t').next().unwrap().to_string()).or_insert(0usize) += 1;
    }
    println!("{} surfaces; off their art by more than 0.10: {}, by more than 0.02: {}", report.fits.len(), off(0.10), off(0.02));
    println!("{} finished pictures, {:.1} MB", pictures.len(), bytes as f64 / 1e6);
    println!("needed one and have none: {} {why:?}", unfinished.len());
    let now: std::collections::BTreeMap<String, f64> = report.fits.iter().map(|(model, material, fit)| (format!("{model}\t{material}"), fit.off)).collect();
    let mut still = std::collections::BTreeMap::new();
    for line in &unfinished {
        let part: Vec<&str> = line.trim_end().split('\t').collect();
        if now.get(&format!("{}\t{}", part[0], part[1])).is_some_and(|&off| off > 0.10) {
            *still.entry(part[4].to_string()).or_insert(0usize) += 1;
        }
    }
    println!("of those, still off by more than 0.10: {still:?}");
    std::fs::write(out.join("unfinished.tsv"), unfinished.concat()).unwrap();
    std::fs::write(out.join("finished-fits.tsv"), fits.concat()).unwrap();
}
