//! The whole cook of every model of the US disc (audit 02 §11):
//!  - G-09: two cooks of each model are byte-identical;
//!  - G-15: THIN comes from geometry: every cull-none material the audit's census calls a closed hull (its rule:
//!    places keyed by value and joint space, more than 2 % one-triangle edges an open sheet) is not THIN in the cook,
//!    the census's counts (1,030 cull-none materials: 565 open, 464 closed, 1 twin) are reproduced, and THIN taken
//!    from the cull state (the planted fault) fails the same check;
//!  - card trim and micromaps over the disc, each micromap's triangles checked for parity by dense sampling.
//!
//! Run: NEBULA_DISC_ISO=<US disc> cargo test --release -p nebula-import --test cook_disc -- --ignored --nocapture

mod disc;

use nebula_import::cook::model_ir::{self, ModelIr};
use nebula_import::cook::thin_geom::{self, ThinClass};
use nebula_import::cook::{self, card_trim, model_write, omm_bake, opacity_symbolic, pn_aen, programs};
use std::collections::HashMap;

/// The audit's census rule for one model's triangles: places keyed by position value and draw matrix.
fn joint_space_triangles(ir: &ModelIr) -> Vec<(u32, [u32; 3])> {
    let mut ids: HashMap<([u32; 3], u32), u32> = HashMap::new();
    let mut out = Vec::new();
    for shape in &ir.shapes {
        let tables = pn_aen::group_tables(shape);
        for (g, group) in shape.groups.iter().enumerate() {
            for t in group.indices.chunks_exact(3) {
                let mut p = [0u32; 3];
                for k in 0..3 {
                    let c = &group.corners[t[k] as usize];
                    let v = ir.arrays.positions.get(c.position as usize).copied().unwrap_or([0.0; 3]);
                    let key = ([v[0].to_bits(), v[1].to_bits(), v[2].to_bits()], pn_aen::resolved_matrix(&tables[g], group.attributes, c));
                    let next = ids.len() as u32;
                    p[k] = *ids.entry(key).or_insert(next);
                }
                out.push((shape.material, p));
            }
        }
    }
    out
}

/// G-15's check: no material the census calls a closed hull is thin in `cook`. Returns the offenders.
fn closed_hulls_thin(census: &[(String, ThinClass)], cook: &[bool]) -> Vec<String> {
    census.iter().zip(cook).filter(|((_, c), &thin)| *c == ThinClass::ClosedHull && thin).map(|((n, _), _)| n.clone()).collect()
}

#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release"]
fn every_disc_model_cooks_alike_twice_with_thin_from_geometry_trimmed_cards_and_true_micromaps() {
    let Some(path) = disc::disc_path() else { return };
    let started = std::time::Instant::now();
    let disc = disc::load(&path).unwrap();
    let written = programs::written_or_unknown();
    let mut failures: Vec<String> = Vec::new();
    let (mut census_classes, mut cook_thin, mut planted_thin): (Vec<(String, ThinClass)>, Vec<bool>, Vec<bool>) = (Vec::new(), Vec::new(), Vec::new());
    let mut cook_counts: HashMap<&'static str, u64> = HashMap::new();
    let mut trim = card_trim::TrimStats::default();
    let mut omm = omm_bake::OmmStats::default();
    let (mut parity_triangles, mut parity_failures, mut coverage_records, mut models, mut bytes_total) = (0u64, 0u64, 0u32, 0u64, 0u64);
    for m in &disc.models {
        let mut stats = cook::Stats::default();
        let Ok(ir) = model_ir::read_file(&m.bytes, model_ir::Source::of(&m.bytes), &mut stats) else { continue };
        models += 1;
        // G-09.
        let first = model_write::write(&ir, &m.stem, &written, &mut Default::default());
        let second = model_write::write(&ir, &m.stem, &written, &mut Default::default());
        match (first, second) {
            (Ok(a), Ok(b)) => {
                bytes_total += a.len() as u64;
                if a != b {
                    failures.push(format!("{} ({}): two cooks differ", m.stem, m.arc));
                }
            }
            (Err(e), _) | (_, Err(e)) => failures.push(format!("{} ({}): cook: {e:#}", m.stem, m.arc)),
        }
        // The pieces, as write_model runs them, for the counts.
        let Ok(model_write::ModelMeshes { meshes: mut flat, refine, .. }) = model_write::model_meshes(&ir) else { continue };
        let opacity = opacity_symbolic::classify_model(&ir, &flat);
        let mut records = ir.records.clone();
        coverage_records += model_write::cutout_coverage(&ir, &opacity, &mut records).unwrap_or(0);
        let (_, t) = card_trim::trim_and_bend(&ir, &mut flat, &opacity, &records);
        trim.cards += t.cards;
        trim.trimmed += t.trimmed;
        trim.area_before += t.area_before;
        trim.area_after += t.area_after;
        trim.triangles_before += t.triangles_before;
        trim.triangles_after += t.triangles_after;
        trim.skipped_not_affine += t.skipped_not_affine;
        trim.skipped_refined += t.skipped_refined;
        trim.kept_whole += t.kept_whole;
        trim.check_failures += t.check_failures;
        trim.clumps += t.clumps;
        trim.bent_vertices += t.bent_vertices;
        let _swaps = omm_bake::ArchiveSwaps::known(disc.swaps.get(&m.arc).cloned().flatten());
        let _ = omm_bake::rtom_section(&ir, &flat, &opacity, &records, &mut omm);
        // Parity: every 8th triangle of each micromapped mesh (both forms), 4 samples a micro-triangle side.
        if let Some(textures) = omm_bake::model_textures(&ir, &records) {
            for (shape, mesh) in ir.shapes.iter().zip(&flat) {
                let Some(o) = opacity.get(shape.material as usize).and_then(Option::as_ref) else { continue };
                let material = &ir.materials[shape.material as usize];
                let Some(test) = opacity_symbolic::ray_test(material, o) else { continue };
                let (coord, passes, textures) = (test.coord as usize, test.passes, omm_bake::shown_maps(material, test.slot, &ir.materials, &textures));
                if mesh.single_matrix == model_ir::NONE || !mesh.has_coord(coord) || textures.is_empty() {
                    continue;
                }
                for list in [&mesh.indices, &mesh.refined_indices] {
                    let picked: Vec<u32> = list.chunks_exact(3).step_by(8).flatten().copied().collect();
                    if picked.is_empty() {
                        continue;
                    }
                    let map = omm_bake::bake_mesh(mesh, &picked, coord, &textures, &passes);
                    parity_triangles += u64::from(map.triangles);
                    let bad = omm_bake::parity_failures(&map, mesh, &picked, coord, &textures, &passes, 4);
                    if bad != 0 {
                        failures.push(format!("{} ({}): {bad} micro-triangles fail parity", m.stem, m.arc));
                    }
                    parity_failures += bad;
                }
            }
        }
        // G-15.
        let cull: Vec<u8> = ir.materials.iter().map(|x| x.cull).collect();
        let census = thin_geom::classify(ir.materials.len(), &cull, &joint_space_triangles(&ir));
        let triangles: Vec<(u32, [u32; 3])> = refine.triangle_places.iter().zip(&ir.shapes).flat_map(|(t, s)| t.iter().map(move |p| (s.material, *p))).collect();
        let cooked = thin_geom::classify(ir.materials.len(), &cull, &triangles);
        for (mi, ((c, _), (k, _))) in census.iter().zip(&cooked).enumerate() {
            if *c == ThinClass::Culled {
                continue;
            }
            census_classes.push((format!("{}/{}", m.stem, ir.materials[mi].name), *c));
            cook_thin.push(k.thin());
            planted_thin.push(cull[mi] == 0);
            *cook_counts.entry(match k {
                ThinClass::OpenSheet => "open",
                ThinClass::TwinSheet => "twin",
                ThinClass::ClosedHull => "closed",
                ThinClass::Culled => "culled",
            })
            .or_insert(0) += 1;
        }
    }
    let count = |c: ThinClass| census_classes.iter().filter(|(_, x)| *x == c).count();
    eprintln!(
        "models {models}, cooked bytes {bytes_total}; census cull-none {} (open {}, closed {}, twin {}); cook {:?}",
        census_classes.len(),
        count(ThinClass::OpenSheet),
        count(ThinClass::ClosedHull),
        count(ThinClass::TwinSheet),
        cook_counts
    );
    eprintln!("coverage-kept records {coverage_records}; cards {trim:?}");
    eprintln!("micromaps {omm:?}; parity: {parity_triangles} triangles checked, {parity_failures} micro-triangles failing");
    if trim.check_failures != 0 {
        failures.push(format!("{} card trims clip a passing texel", trim.check_failures));
    }
    let offenders = closed_hulls_thin(&census_classes, &cook_thin);
    if !offenders.is_empty() {
        failures.push(format!("{} closed hulls THIN: {:?}", offenders.len(), &offenders[..offenders.len().min(10)]));
    }
    // The planted fault: THIN from the cull state flags every closed hull.
    let planted = closed_hulls_thin(&census_classes, &planted_thin);
    eprintln!("planted THIN-from-cull: {} closed hulls flagged (must be the census's {})", planted.len(), count(ThinClass::ClosedHull));
    assert_eq!(planted.len(), count(ThinClass::ClosedHull), "the planted cull-state THIN must fail the check on every closed hull");
    assert_eq!((census_classes.len(), count(ThinClass::OpenSheet), count(ThinClass::ClosedHull), count(ThinClass::TwinSheet)), (1030, 565, 464, 1), "the census's counts");
    eprintln!("{:.1} s", started.elapsed().as_secs_f64());
    assert!(failures.is_empty(), "{} failures:\n{}", failures.len(), failures.iter().take(40).cloned().collect::<Vec<_>>().join("\n"));
}
