//! G-16 (audit 02 §11.1): the watertight surface cooked from every model of the US disc. CS-01 = 0 (no crack or
//! T-junction: every edge's faces emit the same segments, and geometrically the refined surface's open boundary is the
//! plain one's subdivided, pn_aen::watertight_violations), CS-05 = 0 (no bending edge from one end's normal), CS-08 = 0 (no weld across joint spaces), and each
//! galaxy within 512k static triangles and 24 MiB of static BLAS (32 B a triangle compacted, audit §2.9).
//!
//! Run: NEBULA_DISC_ISO=<US disc> cargo test --release -p nebula-import --test pn_aen_disc -- --ignored --nocapture
//! NEBULA_CENSUS_OUT=<folder> writes models.tsv and galaxies.tsv there.

mod disc;

use nebula_import::cook::{self, model_ir, pn_aen};
use std::collections::HashMap;
use std::io::Write;

const GALAXY_TRIANGLES: u64 = 512 * 1024;
const GALAXY_BLAS: u64 = 24 * 1024 * 1024;
const BLAS_BYTES_A_TRIANGLE: u64 = 32;

struct Row {
    stem: String,
    arc: String,
    stats: pn_aen::RefineStats,
    tau: f64,
    violations: (u64, u64),
}

#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release"]
fn every_disc_model_cooks_watertight_within_each_galaxys_limits() {
    let Some(path) = disc::disc_path() else { return };
    let started = std::time::Instant::now();
    let disc = disc::load(&path).unwrap();
    eprintln!("disc read: {} models, {} galaxies, {:.1} s", disc.models.len(), disc.galaxies.len(), started.elapsed().as_secs_f64());
    let mut rows: Vec<Row> = Vec::new();
    let mut failures: Vec<String> = Vec::new();
    let mut unread = 0;
    for m in &disc.models {
        let mut stats = cook::Stats::default();
        let ir = match model_ir::read_file(&m.bytes, model_ir::Source::of(&m.bytes), &mut stats) {
            Ok(ir) => ir,
            Err(_) => {
                unread += 1;
                continue;
            }
        };
        let r = match pn_aen::refine_model(&ir) {
            Ok(r) => r,
            Err(e) => {
                failures.push(format!("{} ({}): refine: {e:#}", m.stem, m.arc));
                continue;
            }
        };
        let violations = pn_aen::watertight_violations(&ir, &r);
        // The game reads a model with envelopes only with an inverse bind for every joint (nebula_model.h).
        if !r.envelopes.is_empty() && r.inverse_binds.len() < ir.joints.len() {
            failures.push(format!("{} ({}): {} envelopes, {} inverse binds for {} joints", m.stem, m.arc, r.envelopes.len(), r.inverse_binds.len(), ir.joints.len()));
        }
        let s = &r.stats;
        if s.cs01 != 0 || s.cs05 != 0 || s.cs08 != 0 || violations != (0, 0) {
            failures.push(format!("{} ({}): CS-01 {} CS-05 {} CS-08 {} unexplained open segments {} missing chains {}", m.stem, m.arc, s.cs01, s.cs05, s.cs08, violations.0, violations.1));
        }
        rows.push(Row { stem: m.stem.clone(), arc: m.arc.clone(), stats: r.stats, tau: r.tau, violations });
    }
    let by_stem: HashMap<&str, &Row> = rows.iter().map(|r| (r.stem.as_str(), r)).collect();
    let mut galaxy_lines = Vec::new();
    for (g, stems) in &disc.galaxies {
        let (mut plain, mut refined, mut found) = (0u64, 0u64, 0usize);
        let mut largest: Vec<(u64, &str)> = Vec::new();
        for s in stems {
            if let Some(r) = by_stem.get(s.as_str()) {
                found += 1;
                plain += r.stats.plain_triangles;
                refined += r.stats.refined_triangles;
                largest.push((r.stats.refined_triangles, s));
            }
        }
        largest.sort_by(|a, b| b.cmp(a));
        let blas = refined * BLAS_BYTES_A_TRIANGLE;
        if refined > GALAXY_TRIANGLES || blas > GALAXY_BLAS {
            failures.push(format!("{g}: {refined} triangles, {:.1} MiB BLAS over the limit; largest {:?}", blas as f64 / 1048576.0, &largest[..largest.len().min(5)]));
        }
        galaxy_lines.push((g.clone(), stems.len(), found, plain, refined, blas));
    }
    let total = |f: fn(&pn_aen::RefineStats) -> u64| rows.iter().map(|r| f(&r.stats)).sum::<u64>();
    eprintln!(
        "models refined {}, unread {unread}; plain triangles {}, refined {}; bent edges smooth {} crease {}; folded faces {} (edges made straight {}); capped edges {}; source T-junction edges {}; attribute splits {}; new envelopes {}; walked binds off the model's inverse binds {}",
        rows.len(),
        total(|s| s.plain_triangles),
        total(|s| s.refined_triangles),
        total(|s| s.bent_smooth),
        total(|s| s.bent_crease),
        total(|s| s.folded_faces),
        total(|s| s.demoted_edges),
        total(|s| s.capped_edges),
        total(|s| s.junction_edges),
        total(|s| s.attribute_splits),
        total(|s| s.new_envelopes),
        total(|s| s.bind_disagreements),
    );
    eprintln!("CS-01 {} CS-05 {} CS-08 {}; unexplained open segments {}, missing chains {}", total(|s| s.cs01), total(|s| s.cs05), total(|s| s.cs08), rows.iter().map(|r| r.violations.0).sum::<u64>(), rows.iter().map(|r| r.violations.1).sum::<u64>());
    let mut by_size = galaxy_lines.clone();
    by_size.sort_by(|a, b| b.4.cmp(&a.4));
    for (g, names, found, plain, refined, blas) in by_size.iter().take(8) {
        eprintln!("  {g}: {found}/{names} models, plain {plain}, refined {refined} ({:.2}x), BLAS {:.1} MiB", *refined as f64 / (*plain).max(1) as f64, *blas as f64 / 1048576.0);
    }
    if let Some(out) = std::env::var_os("NEBULA_CENSUS_OUT") {
        let out = std::path::PathBuf::from(out);
        std::fs::create_dir_all(&out).unwrap();
        let mut w = std::io::BufWriter::new(std::fs::File::create(out.join("models.tsv")).unwrap());
        writeln!(w, "stem\tarc\ttau\tplaces\tedges\tplain_tris\trefined_tris\tbent_smooth\tbent_crease\tfolded\tdemoted\tcapped\tjunction\tmost_bow\tcs01\tcs05\tcs08\tunexplained\tmissing\tsplits\tnew_env\tbind_off\tclasses").unwrap();
        for r in &rows {
            let s = &r.stats;
            writeln!(
                w,
                "{}\t{}\t{:.3}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{:.3}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                r.stem, r.arc, r.tau, s.places, s.edges, s.plain_triangles, s.refined_triangles, s.bent_smooth, s.bent_crease, s.folded_faces, s.demoted_edges, s.capped_edges, s.junction_edges, s.most_bow, s.cs01, s.cs05, s.cs08, r.violations.0, r.violations.1, s.attribute_splits, s.new_envelopes, s.bind_disagreements,
                s.by_class.iter().map(|(c, n)| format!("{c:?}={n}")).collect::<Vec<_>>().join(",")
            )
            .unwrap();
        }
        let mut w = std::io::BufWriter::new(std::fs::File::create(out.join("galaxies.tsv")).unwrap());
        writeln!(w, "galaxy\tnames\tmodels\tplain_tris\trefined_tris\tblas_bytes").unwrap();
        for (g, names, found, plain, refined, blas) in &galaxy_lines {
            writeln!(w, "{g}\t{names}\t{found}\t{plain}\t{refined}\t{blas}").unwrap();
        }
    }
    eprintln!("{:.1} s", started.elapsed().as_secs_f64());
    assert!(failures.is_empty(), "{} failures:\n{}", failures.len(), failures.iter().take(60).cloned().collect::<Vec<_>>().join("\n"));
    assert_eq!(rows.len() + unread, disc.models.len());
    assert!(rows.len() >= 1756, "the audit read 1,756 models; this read {}", rows.len());
}

/// One model's watertight report in full, for diagnosis: NEBULA_DIAG_MODEL=<stem> (lower case).
#[test]
#[ignore = "diagnosis: NEBULA_DIAG_MODEL=<stem> and the US disc"]
fn diagnose_one_model() {
    let Some(path) = disc::disc_path() else { return };
    let Some(want) = std::env::var_os("NEBULA_DIAG_MODEL") else { return };
    let want = want.to_string_lossy().to_ascii_lowercase();
    let disc = disc::load(&path).unwrap();
    let m = disc.models.iter().find(|m| m.stem == want).expect("no such model");
    let mut stats = cook::Stats::default();
    let ir = model_ir::read_file(&m.bytes, model_ir::Source::of(&m.bytes), &mut stats).unwrap();
    let r = pn_aen::refine_model(&ir).unwrap();
    eprintln!("{} tau {:.3} {:?}", m.stem, r.tau, r.stats);
    let b = pn_aen::bind_space(&ir);
    eprintln!("scale mode {}, joints {}, inverse binds {}", ir.scale_mode, ir.joints.len(), ir.inverse_binds.len());
    for j in 0..ir.joints.len() {
        let (w, k) = (&b.world[j], &b.walked[j]);
        let apart = (0..3).map(|r| (0..4).map(|c| (w[r][c] - k[r][c]).abs()).fold(0.0, f64::max)).fold(0.0, f64::max);
        if b.from_inverse_bind[j] && apart > 1e-3 {
            let jt = &ir.joints[j];
            eprintln!("joint {j} {} parent {} scale {:?} rot {:?} t {:?} compensate {}\n  from inverse bind {:?}\n  walked            {:?}", jt.name, jt.parent as i64, jt.scale, jt.rotation, jt.translation, jt.scale_compensate, w, k);
        }
    }
    let w = pn_aen::watertight_report(&ir, &r);
    for (p, q, n) in w.unexplained.iter().take(40) {
        eprintln!("unexplained open segment {p:?} -> {q:?} x{n}");
    }
    for (p, q, n) in w.missing.iter().take(40) {
        eprintln!("missing chain {p:?} -> {q:?} x{n}");
    }
    eprintln!("{} unexplained, {} missing", w.unexplained.len(), w.missing.len());
}
