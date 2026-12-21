// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Every stage of the game lit from outside by one fixed key, on the game's own disc: the whole section cooked, each
//! stage's record checked as the renderer checks it (celestial.cpp), and its key (its sun, else its brightest wide
//! body) a unit way of the stage that no camera turns. The suns the cook places on their skies' brightest parts are
//! written out with how far those parts stand over their skies.

/// PBR_DISC (the game's disc), PBR_OUT (a folder): keys.tsv, and a failure for any stage without one.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn every_stage_has_one_locked_key() {
    use nebula_import::cook::{celestial, census_invariants, pbr_pack};
    let tables = census_invariants::shipped().unwrap();
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(&out).unwrap();
    let side = std::env::var("PBR_SIDE").ok().and_then(|s| s.parse().ok()).unwrap_or(512usize);
    let (pack, report) = pbr_pack::cook(disc.as_ref(), &tables, side, &mut |_| Ok(())).unwrap();
    let placed: std::collections::BTreeMap<&str, ([f64; 3], f64)> = report.sky_suns.iter().map(|(s, w, t)| (s.as_str(), (*w, *t))).collect();
    let mut text = String::from("stage\tkey\tkind\ttoward\theight\tsky stands\n");
    let mut faults = Vec::new();
    let skies = pack.skies.len() as u32;
    assert_eq!(pack.stages.len(), tables.celestial.len(), "a record for every stage of the table");
    for row in &pack.stages {
        if let Err(why) = celestial::check(&row.celestial, skies) {
            faults.push(format!("{}: {why}", row.name));
            continue;
        }
        let interior = tables.celestial.iter().find(|s| s.name == row.name).is_some_and(|s| s.interior);
        match celestial::key_of(&row.celestial) {
            Some((body, way, kind)) => {
                let long = way.iter().map(|v| v * v).sum::<f32>().sqrt();
                if (long - 1.0).abs() > 1e-3 {
                    faults.push(format!("{}: its key is {long} long", row.name));
                }
                let height = way[1].clamp(-1.0, 1.0).asin().to_degrees();
                let stands = placed.get(row.name.as_str()).map_or(String::new(), |p| format!("{:.1}", p.1));
                text += &format!("{}\t{body}\t{kind:?}\t{:.4} {:.4} {:.4}\t{height:.1}\t{stands}\n", row.name, way[0], way[1], way[2]);
            }
            None if interior => text += &format!("{}\t-\troom\t\t\t\n", row.name),
            None => faults.push(format!("{}: nothing lights it", row.name)),
        }
    }
    // A sun placed on its sky stands over its stage's horizon by 5 degrees at least (the stage's up is its y): one under it
    // lit the ground from below its plane. The test's own number, not the cook's.
    for (stage, way, _) in &report.sky_suns {
        if way[1] < 0.0871557 - 1e-6 {
            faults.push(format!("{stage}: its sun stands {:.1} degrees over its horizon, under 5", way[1].clamp(-1.0, 1.0).asin().to_degrees()));
        }
    }
    std::fs::write(out.join("keys.tsv"), &text).unwrap();
    print!("{text}");
    assert!(faults.is_empty(), "{}", faults.join("\n"));
    let stages = tables.celestial.iter().filter(|s| s.bodies.iter().any(|b| b.toward.in_the_sky())).count();
    assert_eq!(report.sky_suns.len(), stages, "every sun of the table that stands in its sky was placed there");
}
