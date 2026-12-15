//! The US disc's models and galaxies, for the cook's census tests (audit 02 §11): every model file in the disc's
//! archives, once by stem, and each galaxy's models (its ZoneList's zones, their placement tables' names, the
//! ObjectData archives those names have).

#![allow(dead_code)]

use nebula_import::cook::{self, archive, native_data, omm_bake, table};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::PathBuf;

pub struct DiscModel {
    pub stem: String,
    pub arc: String,
    pub bytes: Vec<u8>,
}

pub struct Disc {
    /// Unique by stem, in disc order.
    pub models: Vec<DiscModel>,
    /// Galaxy name to the stems its zones place.
    pub galaxies: BTreeMap<String, Vec<String>>,
    /// What each archive's texture-pattern clips swap (omm_bake::swaps_of), by the archive's path.
    pub swaps: HashMap<String, Option<omm_bake::Swaps>>,
}

/// The disc image: NEBULA_DISC_ISO, else the default path. None (with the reason printed) when it is absent.
pub fn disc_path() -> Option<PathBuf> {
    let path = std::env::var_os("NEBULA_DISC_ISO").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("D:/NebulaWork/testimg/SMG-rebuilt.iso"));
    if path.is_file() {
        Some(path)
    } else {
        eprintln!("no disc image at {} (set NEBULA_DISC_ISO)", path.display());
        None
    }
}

fn stem_of(path: &str) -> String {
    let file = path.rsplit('/').next().unwrap_or(path);
    file.split('.').next().unwrap_or(file).to_string()
}

fn texts(t: &table::TableIr, col: &str) -> Vec<String> {
    let h = table::column_hash(col);
    let Some(ci) = t.columns.iter().position(|c| c.hash == h) else { return vec![] };
    t.rows
        .iter()
        .filter_map(|r| match r.get(ci) {
            Some(table::Cell::Text(b)) => Some(String::from_utf8_lossy(b).to_string()),
            _ => None,
        })
        .collect()
}

pub fn load(path: &std::path::Path) -> anyhow::Result<Disc> {
    let mut partition = nebula_import::Partition::open(path)?;
    let mut models: Vec<DiscModel> = Vec::new();
    let mut arc_models: HashMap<String, Vec<String>> = HashMap::new();
    let mut galaxy_zones: BTreeMap<String, Vec<String>> = BTreeMap::new();
    let mut zone_names: HashMap<String, HashSet<String>> = HashMap::new();
    let mut swaps = HashMap::new();
    partition.read_files(|system, read| {
        let files = cook::pak_files(system.fst())?;
        for f in &files {
            let lower = f.path.to_ascii_lowercase();
            let ext = lower.rsplit('.').next().unwrap_or("").to_string();
            if !matches!(ext.as_str(), "arc" | "bdl" | "bmd" | "szs") {
                continue;
            }
            let Ok(mut bytes) = read(f) else { continue };
            if archive::is_compressed(&bytes) {
                let Ok(b) = archive::expand(&bytes) else { continue };
                bytes = b;
            }
            let file_stem = stem_of(&f.path);
            if archive::is_archive(&bytes) {
                let Ok(members) = archive::members(&bytes) else { continue };
                swaps.insert(f.path.clone(), omm_bake::swaps_of(&members, None));
                for m in members {
                    let mut mb = m.bytes;
                    if archive::is_compressed(&mb) {
                        if let Ok(b) = archive::expand(&mb) {
                            mb = b;
                        }
                    }
                    let ml = m.path.to_ascii_lowercase();
                    if native_data::is_model_file(&mb) {
                        let s = stem_of(&m.path).to_ascii_lowercase();
                        if lower.starts_with("objectdata/") {
                            arc_models.entry(file_stem.to_ascii_lowercase()).or_default().push(s.clone());
                        }
                        models.push(DiscModel { stem: s, arc: f.path.clone(), bytes: mb });
                    } else if lower.starts_with("stagedata/") && table::is_bcsv(&mb) {
                        if ml.ends_with("zonelist.bcsv") {
                            if let Ok(Some(t)) = table::TableIr::from_bcsv(&mb) {
                                let g = file_stem.trim_end_matches("Scenario").to_string();
                                for z in texts(&t, "ZoneName") {
                                    galaxy_zones.entry(g.clone()).or_default().push(z);
                                }
                            }
                        } else if ml.contains("placement/") {
                            if let Ok(Some(t)) = table::TableIr::from_bcsv(&mb) {
                                let zone = file_stem.trim_end_matches("Map").to_string();
                                let e = zone_names.entry(zone).or_default();
                                for n in texts(&t, "name") {
                                    e.insert(n.to_ascii_lowercase());
                                }
                            }
                        }
                    }
                }
            } else if native_data::is_model_file(&bytes) {
                models.push(DiscModel { stem: file_stem.to_ascii_lowercase(), arc: f.path.clone(), bytes });
            }
        }
        Ok(())
    })?;
    let mut seen = HashSet::new();
    models.retain(|m| seen.insert(m.stem.clone()));
    let mut galaxies = BTreeMap::new();
    for (g, zones) in &galaxy_zones {
        let mut stems: Vec<String> = Vec::new();
        let mut have = HashSet::new();
        let mut names: Vec<&String> = zones.iter().filter_map(|z| zone_names.get(z)).flatten().collect();
        names.sort();
        names.dedup();
        for n in names {
            for s in arc_models.get(n).into_iter().flatten() {
                if have.insert(s.clone()) {
                    stems.push(s.clone());
                }
            }
        }
        stems.sort();
        galaxies.insert(g.clone(), stems);
    }
    Ok(Disc { models, galaxies, swaps })
}
