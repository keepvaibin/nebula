// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Every use of a surface on the disc with both things the cook writes of it: the tracer's record (RTMT, rt_measure.rs)
//! and the surface record (pbr_pack.rs made_of). PBR_DISC names the disc; PBR_OUT (a folder) takes uses.tsv, one line a
//! use. The test fails where the two say two things of one surface.

use super::super::census_invariants::{albedo_range, each_model, shipped, stem, walk};
use super::super::debake::srgb_to_linear;
use super::super::debake_map::{clean_model, Art, Laid};
use super::super::materials_table::{encoded, Family, Surface, Transport};
use super::super::programs::Written;
use super::super::{art_split, hit_record, model_ir, model_write, rt_measure};
use super::made_of;
use std::io::Write as _;

fn family_name(f: Family) -> String {
    format!("{f:?}").to_ascii_lowercase()
}

fn hue_sat(c: [f64; 3]) -> (f64, f64, f64) {
    let (most, least) = (c[0].max(c[1]).max(c[2]), c[0].min(c[1]).min(c[2]));
    if most <= 0.0 || most == least {
        return (0.0, 0.0, most);
    }
    let d = most - least;
    let h = if most == c[0] { (c[1] - c[2]) / d } else if most == c[1] { 2.0 + (c[2] - c[0]) / d } else { 4.0 + (c[0] - c[1]) / d };
    ((h * 60.0).rem_euclid(360.0), d / most, most)
}

/// The share of a surface's area whose colour, its painted light out, is not its metal's (a grey metal's: coloured; a
/// gold's, a copper's, a brass's: of another hue, or grey), and the mean colour it has there, sRGB as "r g b" bytes.
fn coloured_share(laid: &Laid, m: &model_ir::MaterialIr, split: &art_split::Split, material: usize, clean: &super::super::debake_map::CleanMaterial, s: &Surface) -> (f64, String) {
    let art = Art::new(laid, m, split);
    let (points, _) = art.points(material, 512);
    let own = hue_sat(s.f0.map(f64::from));
    let grey = s.f0_from_art || own.1 < 0.15;
    let (mut other, mut sum) = (0usize, [0.0f64; 3]);
    for (shape, at) in &points {
        let (held, _) = art.shown(*shape, at, false);
        let c = [held[0], held[1], held[2]].map(|v| encoded(srgb_to_linear((v / clean.over).clamp(0.0, 1.0)) * clean.level.exp2()));
        let (h, sat, value) = hue_sat(c);
        (0..3).for_each(|k| sum[k] += c[k]);
        let off = if grey { sat >= 0.3 } else { sat >= 0.3 && (h - own.0).abs().min(360.0 - (h - own.0).abs()) > 30.0 || sat < 0.2 };
        other += usize::from(off && value >= 0.1);
    }
    let n = points.len().max(1);
    (other as f64 / n as f64, sum.map(|v| format!("{:.0}", v / n as f64 * 255.0)).join(" "))
}

#[test]
#[ignore = "needs a disc: PBR_DISC, PBR_OUT"]
fn every_use_has_one_answer() {
    let disc = std::path::PathBuf::from(std::env::var("PBR_DISC").expect("PBR_DISC"));
    let out = std::path::PathBuf::from(std::env::var("PBR_OUT").expect("PBR_OUT"));
    std::fs::create_dir_all(&out).unwrap();
    let tables = shipped().unwrap();
    let mut written = Written::default();
    walk(&disc, &mut |file, bytes| {
        let lower = file.to_ascii_lowercase();
        if lower.ends_with(".brk") {
            written.add(file, &super::super::clip::read(&bytes)?);
        } else if lower.ends_with(".btk") || lower.ends_with(".btp") {
            written.add_moves(file, &super::super::clip::read(&bytes)?);
        }
        Ok(())
    })
    .unwrap();
    let show = std::env::var("PBR_SHOW").unwrap_or_default();
    let programs = std::sync::Mutex::new(Vec::new());
    let seen = std::sync::Mutex::new(std::collections::HashSet::new());
    let art = out.join("art");
    std::fs::create_dir_all(&art).unwrap();
    let rows = each_model(&disc, &|file, _, ir| {
        let model = stem(file);
        let laid = Laid::new(ir).unwrap();
        let (made, _) = made_of(&model, &laid, &tables, &written).unwrap();
        let meshes: Vec<_> = ir.shapes.iter().map(|s| model_write::flatten(&ir.arrays, s, None).unwrap()).collect();
        let traced = rt_measure::rtmt(ir, &model, &meshes, 0).unwrap_or_default();
        let vertex = rt_measure::vertex_means(ir, &laid.meshes);
        let splits: Vec<Option<art_split::Split>> = ir.materials.iter().map(|m| art_split::split(m).ok()).collect();
        let clean = clean_model(&laid, &splits, &|i| {
            let m = made.iter().find(|m| m.material as usize == i)?;
            albedo_range(tables.substances.get(&tables.materials.row(m.signature, &model, &ir.materials[i].name)?.substance)?)
        });
        let mut lines = Vec::new();
        for m in &made {
            let i = m.material as usize;
            let name = &ir.materials[i].name;
            let split = art_split::split(&ir.materials[i]).unwrap();
            let row = tables.materials.row(m.signature, &model, name).unwrap();
            let substance = tables.substances.get(&row.substance).unwrap();
            let s = &m.surface;
            let record = &traced[i * rt_measure::RTMT_BYTES..][..rt_measure::RTMT_BYTES];
            let class = record[0];
            let table = hit_record::OfTable::new(row, substance);
            let (reading, _) = rt_measure::reading_of(ir, &model, i, Some(&table), &rt_measure::as_traced(ir, &model, i, &ir.materials[i]), 0.0, vertex[i]);
            let want = hit_record::traced_of(s, substance.family);
            let mut faults: Vec<&str> = Vec::new();
            // Its class is its substance's, but where the substance cannot say it (hit_record::table_class), or its row does.
            if hit_record::table_class(reading.class, true, reading.signals.blend, substance.family, want.class) != reading.class {
                faults.push("class");
            }
            if reading.class as u8 != class {
                faults.push("byte");
            }
            if (reading.metal - want.metal).abs() > 0.01 {
                faults.push("metal");
            }
            if (reading.roughness - want.roughness).abs() > 0.01 {
                faults.push("rough");
            }
            // A surface the game does not draw has no record to disagree with: the tracer's stand-in is all that is said.
            if (reading.class == hit_record::Class::Glass || reading.class == hit_record::Class::Water) && s.transport == Transport::Opaque && substance.family != Family::None {
                faults.push("clear-class-solid-record");
            }
            // What its program draws over its maps' means, what the tracer's record takes for its colour, and the row's own.
            let means = rt_measure::map_means(ir, &ir.materials[i]);
            let drawn = hit_record::paint_colour(&ir.materials[i], &|n| means.get(usize::from(n)).copied().flatten(), vertex[i]);
            // Of a painted highlight sprite: what it shows with the sprite black, and with it.
            let sprites = &ir.materials[i].highlight_maps;
            let light = |c: [f32; 3]| 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2];
            let bare = hit_record::paint_colour(&ir.materials[i], &|n| if sprites.contains(&n) { Some([0.0, 0.0, 0.0, 1.0]) } else { means.get(usize::from(n)).copied().flatten() }, vertex[i]);
            let sprite = if sprites.is_empty() { "-".to_string() } else { format!("{:.3} {:.3}", light(bare), light(drawn)) };
            let shade = hit_record::shade_colour(&ir.materials[i], &|n| means.get(usize::from(n)).copied().flatten(), vertex[i]);
            // A surface the game draws in colour has no black record: a lamp's, a pane's and a bare metal's colour is
            // elsewhere. (The Hungry Luma's body, 2026-12-22: his register took more off than his picture gives.)
            let most = |c: [f32; 3]| c[0].max(c[1]).max(c[2]);
            let paints = s.transport == Transport::Opaque && s.metalness == 0.0 && !matches!(substance.family, Family::None | Family::Light);
            if paints && most(s.art.gain) <= 0.0 && most(s.art.base) <= 0.0 && most(drawn) > 0.1 {
                faults.push("black");
            }
            let said = reading.review_colour.map_or("-".to_string(), |c| format!("{:.3} {:.3} {:.3}", c[0], c[1], c[2]));
            if show.split(',').any(|w| w == model) {
                let m = &ir.materials[i];
                programs.lock().unwrap().push(format!(
                    "{model}/{name}\tblend {} registers {:?} constants {:?} colour {:?} ambient {:?} means {:?} vertex {:?} drawn {drawn:?}\nstages (colour in, op bias scale out, constant, channel, map) {:?}",
                    reading.signals.blend, m.registers, m.constants, m.material_color, m.ambient_color, means, vertex[i], m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())].iter().map(|s| (s.color_in, s.color_op, s.color_bias, s.color_scale, s.color_out, s.color_constant, s.channel, s.map, (s.alpha_in, s.alpha_op, s.alpha_bias, s.alpha_scale, s.alpha_constant, s.color_clamp))).collect::<Vec<_>>()
                ));
            }
            let painted = coloured_share(&laid, &ir.materials[i], &split, i, &clean[i], s);
            // A bare metal much of whose art is another colour: its maps as pictures, once a signature, to look at.
            if s.metalness >= 0.5 && !s.f0_from_art && painted.0 > 0.15 && !model.starts_with("mini") && seen.lock().unwrap().insert(m.signature) {
                let safe: String = name.chars().map(|c| if c.is_ascii_alphanumeric() { c } else { '_' }).collect();
                for (n, &t) in ir.materials[i].textures.iter().enumerate() {
                    let level = ir.textures.get(t as usize).and_then(|t| ir.records.get(t.record)).and_then(|r| super::super::texture::record_level0(r));
                    if let Some((w, h, texels)) = level {
                        let mut bytes = format!("P6\n{w} {h}\n255\n").into_bytes();
                        texels.iter().for_each(|t| bytes.extend_from_slice(&t[..3]));
                        std::fs::write(art.join(format!("{:016x}_{n}_{model}_{safe}.ppm", m.signature)), bytes).unwrap();
                    }
                }
            }
            lines.push(format!(
                "{model}\t{name}\t{:016x}\t{}\t{}\t{:?}\t{}\t{class}\t{}\t{:.3}\t{:.3}\t{:.3}\t{:.3}\t{:.3}\t{:.3}\t{:.3}\t{}\t{}\t{:.3} {:.3} {:.3}\t{:.4}\t{}\t{:?}\t{}\t{}\t{:.3}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
                m.signature,
                row.substance,
                family_name(substance.family),
                s.transport,
                reading.class.name(),
                reading.rule,
                reading.roughness,
                reading.metal,
                reading.ior,
                s.roughness,
                s.metalness,
                s.ior,
                s.coat,
                s.coat_roughness,
                u8::from(s.f0_from_art),
                s.f0[0],
                s.f0[1],
                s.f0[2],
                m.fit.off,
                split.lit,
                split.cover,
                row.only,
                format!("{:?}", row.set),
                painted.0,
                painted.1,
                format!("{:.3} {:.3} {:.3}", drawn[0], drawn[1], drawn[2]),
                format!("{:.3} {:.3} {:.3}", reading.base[0], reading.base[1], reading.base[2]),
                said,
                sprite,
                format!("{:.3} {:.3} {:.3}", shade[0], shade[1], shade[2]),
                faults.join(","),
            ));
        }
        lines
    })
    .unwrap();
    let mut shown = programs.into_inner().unwrap();
    shown.sort();
    std::fs::write(out.join("programs.txt"), shown.join("\n")).unwrap();
    let mut table = std::io::BufWriter::new(std::fs::File::create(out.join("uses.tsv")).unwrap());
    writeln!(
        table,
        "model\tmaterial\tsignature\tsubstance\tfamily\ttransport\tclass\tclass_byte\trule\tt_rough\tt_metal\tt_ior\trough\tmetal\tior\tcoat\tcoat_rough\tf0_art\tf0\toff\tlit\tcover\tonly\treview\tcoloured\tmean\tdrawn\tbase\trow_colour\tsprite\tshade\tfaults"
    )
    .unwrap();
    let mut bad = Vec::new();
    let mut total = 0;
    for line in rows.into_iter().flatten() {
        total += 1;
        if !line.ends_with('\t') {
            bad.push(line.clone());
        }
        writeln!(table, "{line}").unwrap();
    }
    println!("{total} uses, {} where the tracer's record and the surface record say two things", bad.len());
    assert!(bad.is_empty(), "{} of {total} uses have two answers; the first: {}", bad.len(), bad.iter().take(12).cloned().collect::<Vec<_>>().join("\n"));
}
