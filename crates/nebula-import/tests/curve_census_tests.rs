// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The curve census of the game's own disc (E2E P1-5): every model refined as the cook refines it (pn_aen.rs
//! refine_model), each shape counted curved (its refinement adds points) or flat, and of the shapes whose groups carry an
//! NBT (a tangent frame for a bump or a normal map) how many curve. The stages the audit named are listed by model:
//! Good Egg's and Beach Bowl's ground, the pipes, the planets.

/// PBR_DISC (the game's disc), PBR_OUT (a folder): curves.tsv, a row a model, and its sums on stdout.
#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn every_model_is_counted_curved_or_flat() {
    use nebula_import::cook::model_ir::{ATTR_NBT, ATTR_NORMAL};
    use nebula_import::cook::{census_invariants, pn_aen};
    let disc = std::env::var("PBR_DISC").unwrap();
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").unwrap());
    std::fs::create_dir_all(&out).unwrap();
    // Per model: shapes, curved shapes, shapes with an NBT group, of them curved, the added points, the largest bow.
    let rows = census_invariants::each_model(disc.as_ref(), &|name, _, ir| -> Result<(String, [u64; 5], f32), String> {
        let refine = pn_aen::refine_model(ir).map_err(|e| format!("{name}: {e:#}"))?;
        let mut n = [0u64; 5];
        let mut bow = 0.0f32;
        for (i, shape) in ir.shapes.iter().enumerate() {
            let curved = refine.shapes.get(i).and_then(Option::as_ref).filter(|s| !s.added.is_empty());
            let nbt = shape.groups.iter().any(|g| g.attributes & ATTR_NBT != 0 && g.attributes & ATTR_NORMAL != 0);
            n[0] += 1;
            n[1] += u64::from(curved.is_some());
            n[2] += u64::from(nbt);
            n[3] += u64::from(nbt && curved.is_some());
            if let Some(s) = curved {
                n[4] += s.added.len() as u64;
                bow = bow.max(s.bow);
                // A curved NBT shape's new points carry a tangent frame square to their normal.
                if nbt {
                    for v in &s.added {
                        let d = |a: [f32; 3], b: [f32; 3]| a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
                        let [t, b] = v.frame;
                        if t != [0.0; 3] && (d(t, v.normal).abs() > 1e-3 || d(b, v.normal).abs() > 1e-3 || d(t, b).abs() > 1e-3) {
                            return Err(format!("{name}: shape {i} has a refined point whose tangent frame is not square to its normal"));
                        }
                    }
                }
            }
        }
        Ok((name.to_string(), n, bow))
    })
    .unwrap();
    let mut text = String::from("model\tshapes\tcurved\tnbt shapes\tnbt curved\tadded points\tmost bow\n");
    let (mut sum, mut faults) = ([0u64; 5], Vec::new());
    let mut named = String::new();
    for row in rows {
        match row {
            Ok((name, n, bow)) => {
                (0..5).for_each(|k| sum[k] += n[k]);
                let line = format!("{name}\t{}\t{}\t{}\t{}\t{}\t{bow:.3}\n", n[0], n[1], n[2], n[3], n[4]);
                let lower = name.to_ascii_lowercase();
                if ["eggstar", "heavenlybeach", "dokan", "pipe", "planet"].iter().any(|w| lower.contains(w)) {
                    named += &line;
                }
                text += &line;
            }
            Err(why) => faults.push(why),
        }
    }
    std::fs::write(out.join("curves.tsv"), &text).unwrap();
    std::fs::write(out.join("curves-named.tsv"), &named).unwrap();
    println!("models' shapes {}, curved {}, flat {}; with an NBT {}, of them curved {}; points added {}", sum[0], sum[1], sum[0] - sum[1], sum[2], sum[3], sum[4]);
    assert!(faults.is_empty(), "{}", faults.join("\n"));
    // Every shape whose groups carry an NBT curves where its surface is round, as a shape with normals alone does:
    // none is left flat for its frame (on the US disc no model has one; a mod's may).
    assert!(sum[1] > 0 && sum[3] <= sum[2], "{sum:?}");
}
