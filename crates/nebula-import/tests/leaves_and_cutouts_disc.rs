// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Two audits of the US disc for the traced picture (E2E P1-4):
//!  - Gusty Garden's two-sided sheets: every cull-none material of every model its zones place whose geometry is a sheet
//!    (thin_geom: open or twin) and whose leaf-family substance the tracer must light from both sides. The traced
//!    surface is thin by its cooked record's transport (rt_offset.hlsli rt_record_thin); a leaf, petal or grass sheet
//!    whose row's substance is not thin is shaded from the eye's side alone and goes black when the sun is behind it.
//!  - The cooked opacity micromaps' triangles: how many are wholly opaque, wholly transparent, or mixed, and how many
//!    meshes are opaque throughout (what a back end without micromaps can take at no cost: Metal).
//!
//! Run: NEBULA_DISC_ISO=<US disc> cargo test --release -p nebula-import --test leaves_and_cutouts_disc -- --ignored --nocapture

mod disc;

use nebula_import::cook::debake_map::Laid;
use nebula_import::cook::materials_table::{self, Family, Transport};
use nebula_import::cook::model_ir;
use nebula_import::cook::opacity_symbolic::{self, OpacityClass};
use nebula_import::cook::thin_geom::{self, ThinClass};
use nebula_import::cook::{self, art_split, model_write, omm_bake};

#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release"]
fn gusty_gardens_two_sided_leaves_are_thin() {
    audit(false);
}

#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release (some 15 minutes)"]
fn the_cooked_micromaps_are_counted() {
    audit(true);
}

/// `micromaps`: bake and count every micromap of the disc (slow); else Gusty Garden's sheets and its own micromaps.
fn audit(micromaps: bool) {
    let Some(path) = disc::disc_path() else { return };
    let disc = disc::load(&path).unwrap();
    let tables = materials_table::shipped().unwrap();
    let gusty: std::collections::BTreeSet<String> =
        disc.galaxies.get("CosmosGardenGalaxy").expect("Gusty Garden's zones").iter().map(|s| s.to_ascii_lowercase()).collect();
    let (mut sheets, mut leaves, mut dark) = (0u32, 0u32, Vec::new());
    let mut listed = String::from("model/material\tgeometry\talpha test\tsubstance\tfamily\ttransport\n");
    // Micromaps: triangles wholly opaque, wholly transparent, mixed; meshes with a micromap, and opaque throughout.
    let mut tri = [0u64; 3];
    // Micro-triangles: opaque, transparent, unknown (what a ray reads the map at with the cook's states, rt_common.hlsli cutout_state).
    let mut micro = [0u64; 3];
    let (mut mapped, mut whole) = (0u64, 0u64);
    // Gusty Garden's alpha-tested triangles, and those with states.
    let mut cut = [0u64; 2];
    for m in &disc.models {
        let here = gusty.contains(&m.stem.to_ascii_lowercase());
        if !micromaps && !here {
            continue;
        }
        let mut stats = cook::Stats::default();
        let Ok(ir) = model_ir::read_file(&m.bytes, model_ir::Source::of(&m.bytes), &mut stats) else { continue };
        let Ok(model_write::ModelMeshes { meshes: flat, refine, .. }) = model_write::model_meshes(&ir) else { continue };
        let opacity = opacity_symbolic::classify_model(&ir, &flat);
        // The micromaps, as the cook bakes them (omm_bake::rtom_section's choice of mesh).
        let _swaps = omm_bake::ArchiveSwaps::known(disc.swaps.get(&m.arc).cloned().flatten());
        if let Some(textures) = omm_bake::model_textures(&ir, &ir.records) {
            for (shape, mesh) in ir.shapes.iter().zip(&flat) {
                let Some(o) = opacity.get(shape.material as usize).and_then(Option::as_ref) else { continue };
                if o.test != opacity_symbolic::AlphaTest::Cutout {
                    continue;
                }
                cut[0] += u64::from(here) * (mesh.indices.len() / 3) as u64;
                let material = &ir.materials[shape.material as usize];
                let Some(test) = opacity_symbolic::ray_test(material, o) else { continue };
                let (coord, shown) = (test.coord as usize, omm_bake::shown_maps(material, test.slot, &ir.materials, &textures));
                if mesh.single_matrix == model_ir::NONE || !mesh.has_coord(coord) || shown.is_empty() {
                    continue;
                }
                cut[1] += u64::from(here) * (mesh.indices.len() / 3) as u64;
                let map = omm_bake::bake_mesh(mesh, &mesh.indices, coord, &shown, &test.passes);
                mapped += 1;
                let mut all_opaque = true;
                for t in 0..map.triangles {
                    let states: Vec<u8> = (0..omm_bake::MICRO as u32).map(|i| omm_bake::state_of(&map, t, i)).collect();
                    let k = if states.iter().all(|&s| s == omm_bake::OPAQUE) {
                        0
                    } else if states.iter().all(|&s| s == omm_bake::TRANSPARENT) {
                        1
                    } else {
                        2
                    };
                    all_opaque &= k == 0;
                    for &s in &states {
                        micro[match s {
                            omm_bake::OPAQUE => 0,
                            omm_bake::TRANSPARENT => 1,
                            _ => 2,
                        }] += 1;
                    }
                    tri[k] += 1;
                }
                whole += u64::from(all_opaque && map.triangles > 0);
            }
        }
        if micromaps {
            continue;
        }
        let cull: Vec<u8> = ir.materials.iter().map(|x| x.cull).collect();
        let triangles: Vec<(u32, [u32; 3])> = refine.triangle_places.iter().zip(&ir.shapes).flat_map(|(t, s)| t.iter().map(move |p| (s.material, *p))).collect();
        let classes = thin_geom::classify(ir.materials.len(), &cull, &triangles);
        let laid = Laid::new(&ir).unwrap();
        for (mi, material) in ir.materials.iter().enumerate() {
            let (class, _) = classes[mi];
            if cull[mi] != 0 || !matches!(class, ThinClass::OpenSheet | ThinClass::TwinSheet) {
                continue;
            }
            sheets += 1;
            let cutout = opacity[mi].as_ref().is_some_and(|o| matches!(o.class, OpacityClass::Cutout | OpacityClass::BlendCutout | OpacityClass::AdditiveCutout));
            let found = art_split::split(material).ok().and_then(|split| {
                let signature = laid.signature(material, &split).0;
                let row = tables.materials.row(signature, &m.stem, &material.name)?;
                Some((row.substance.clone(), tables.substances.get(&row.substance)?))
            });
            let (substance, family, transport) =
                found.as_ref().map_or(("(none)".to_string(), None, None), |(n, s)| (n.clone(), Some(s.family), Some(s.surface.transport)));
            listed += &format!(
                "{}/{}\t{}\t{}\t{substance}\t{family:?}\t{transport:?}\n",
                m.stem,
                material.name,
                class.name(),
                if cutout { "yes" } else { "no" }
            );
            if family == Some(Family::Leaf) {
                leaves += 1;
                if transport != Some(Transport::Thin) {
                    dark.push(format!("{}/{} ({substance}, {transport:?})", m.stem, material.name));
                }
            }
        }
    }
    let out = std::env::var("PBR_OUT").map(std::path::PathBuf::from).unwrap_or_else(|_| std::env::temp_dir());
    std::fs::create_dir_all(&out).unwrap();
    if micromaps {
        return report_micromaps(mapped, whole, tri, micro);
    }
    std::fs::write(out.join("gusty-sheets.tsv"), &listed).unwrap();
    println!("Gusty Garden: {sheets} two-sided sheet materials, {leaves} of a leaf substance, {} of them not thin", dark.len());
    let all = micro.iter().sum::<u64>().max(1);
    println!(
        "Gusty Garden's cutouts: {} of {} triangles have the cook's states, which answer {:.1}% of their places",
        cut[1],
        cut[0],
        100.0 * (micro[0] + micro[1]) as f64 / all as f64
    );
    // Its flower planets, whose alpha is their map's by their light's, had none (E2E P1-4).
    assert!(cut[1] * 4 > cut[0] * 3 && (micro[0] + micro[1]) * 2 > all, "the cook answers most of what a ray asks of Gusty Garden's leaves");
    assert!(sheets > 0, "Gusty Garden has two-sided sheets (its flowers and grass)");
    assert!(dark.is_empty(), "leaf sheets lit from one side only:\n{}", dark.join("\n"));
}

fn report_micromaps(mapped: u64, whole: u64, tri: [u64; 3], micro: [u64; 3]) {
    println!(
        "micromaps: {mapped} meshes ({whole} opaque throughout); triangles wholly opaque {}, wholly transparent {}, mixed {}",
        tri[0], tri[1], tri[2]
    );
    let all = (micro[0] + micro[1] + micro[2]).max(1) as f64;
    println!(
        "micro-triangles: opaque {} ({:.1}%), transparent {} ({:.1}%), unknown {} ({:.1}%): the states answer {:.1}% of the places a ray can meet",
        micro[0],
        100.0 * micro[0] as f64 / all,
        micro[1],
        100.0 * micro[1] as f64 / all,
        micro[2],
        100.0 * micro[2] as f64 / all,
        100.0 * (micro[0] + micro[1]) as f64 / all
    );
    assert!(mapped > 0 && micro[2] < micro[0] + micro[1] + micro[2], "the disc's cutouts have micromaps, and they decide something");
}

/// Every map a cutout can be swapped to counts in its states, or they would be of one map where the game shows another
/// (omm_bake::shown_maps). Clips of a model's own archive are read there. Two swaps come from elsewhere, both the player's
/// eyelids: MarioAnime.arc's clips, which the game binds to Mario and Luigi alone (MarioActorDraw.cpp: its only
/// initModelManagerWithAnm with an archive of clips), and the `mario_eyeLid` maps (three or four), which
/// MarioActor::swapTexture takes by number in each of the player's models that has them. No material names those maps.
#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release"]
fn every_map_the_player_blinks_through_is_counted() {
    const EYELID: &str = "EyeLid_v";
    let Some(path) = disc::disc_path() else { return };
    let disc = disc::load(&path).unwrap();
    let clips = disc.swaps.iter().find(|(arc, _)| arc.ends_with("/MarioAnime.arc")).and_then(|(_, s)| s.as_ref()).expect("MarioAnime.arc's clips");
    let frames = &clips[EYELID.to_ascii_lowercase().as_bytes()];
    assert!(frames.len() > 1, "its clips blink: {frames:?}");
    let mut blink: Vec<String> = Vec::new();
    for m in &disc.models {
        let mut stats = cook::Stats::default();
        let Ok(ir) = model_ir::read_file(&m.bytes, model_ir::Source::of(&m.bytes), &mut stats) else { continue };
        let Some(lid) = ir.materials.iter().find(|x| x.name == EYELID) else { continue };
        let mut swapped: Vec<u32> = Vec::new();
        if m.stem == "mario" || m.stem == "luigi" {
            swapped.extend(frames.iter().filter(|t| (**t as usize) < ir.textures.len()));
        }
        if let Some(first) = ir.textures.iter().position(|t| t.name == "mario_eyeLid.0") {
            let lids = (first..(first + 4).min(ir.textures.len())).filter(|t| ir.textures[*t].name.starts_with("mario_eyeLid"));
            swapped.extend(lids.map(|t| t as u32));
        }
        if swapped.is_empty() {
            continue;
        }
        // Its maps numbered in place of read, so what the slot counts says which.
        let numbered: Vec<_> = (0..ir.textures.len() as u32).map(|t| omm_bake::AlphaLevels { levels: vec![(t, 0, vec![])], wrap_s: 0, wrap_t: 0 }).collect();
        let _own = omm_bake::ArchiveSwaps::known(disc.swaps.get(&m.arc).cloned().flatten());
        let counted: Vec<u32> = omm_bake::shown_maps(lid, 0, &ir.materials, &numbered).iter().map(|t| t.levels[0].0).collect();
        for t in &swapped {
            assert!(counted.contains(t), "{}: its eyelid blinks to {} ({t}), which its states do not count ({counted:?})", m.stem, ir.textures[*t as usize].name);
        }
        blink.push(format!("{} {}", m.stem, swapped.len()));
    }
    println!("eyelids and the maps they are swapped to: {}", blink.join(", "));
    assert!(["mario ", "luigi ", "beemario "].iter().all(|n| blink.iter().any(|b| b.starts_with(n))), "the player's models are checked");
}
