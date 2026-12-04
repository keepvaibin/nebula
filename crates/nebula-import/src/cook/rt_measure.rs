//! What a ray reads of a model's materials, as the model's optional RTMT section.
//!
//! hit_record.rs reads each material's class and numbers from its own data; this file adds what only the model's
//! meshes and maps say (the thickness light crosses, the painted reflection's colour, a glow's colour from the
//! maps), finishes the reading, and writes one record a material.
//!
//! RTMT (Section flags 0: a reader that does not know it skips it): `count` records of RTMT_BYTES, in the materials'
//! order, then each material's stage copy (RTMT_STAGE_BYTES a stage), which the records point at. The section is
//! for the tracer alone; the raster never reads it.

use super::hit_record::{self, Class, Reading};
use super::model_ir::{MaterialIr, ModelIr, PbrMaterial, PBR_EMISSIVE, PBR_METAL_ROUGH};
use super::model_write::{flatten, mesh_bounds, model_curves, MeshStreams};
use anyhow::Result;
use std::collections::HashMap;

/// A material's hit record.
pub const RTMT_BYTES: usize = 120;
/// One combiner stage of a material's stage copy, as the game's file orders it.
pub const RTMT_STAGE_BYTES: usize = 36;

/// Record flags (byte 2).
pub const HIT_LIT: u8 = 1 << 0; // a colour channel sums lights
pub const HIT_TWO_SIDED: u8 = 1 << 1;
pub const HIT_ALPHA_TEST: u8 = 1 << 2;
pub const HIT_VERTEX_COLOUR: u8 = 1 << 3; // its material colour is the vertex's
pub const HIT_ENVIRONMENT: u8 = 1 << 4; // it reads a map through the normal
pub const HIT_DRAWN_SHADOW: u8 = 1 << 5; // a shadow drawn by hand: a tracer neither draws it nor lets it cast one
/// Bit 6 (painted shadow: painted on a model whose paint holds the shadows things cast on it) is not written: it came
/// from the old de-light study, which debake.rs's frequency-split gains (the RTGN section) replace.
pub const HIT_PAINTED_SHADOW: u8 = 1 << 6;
pub const HIT_DRAWN_SHEEN: u8 = 1 << 7; // a painted sheen drawn as an added layer over a body that mirrors

/// Record flags 2 (byte 101, the record's first reserved byte; every bit of byte 2 is taken).
/// The material is painted (Class::Painted: its vertex colour or texture is its light, not lit) and its vertex colour
/// holds light painted by the game's artists that debake.rs takes out (debake::debakes): once de-baked it is a surface
/// like any other, so the tracer shades it as a diffuse surface in bounce light (the sun, the sky and the lights land
/// on it) and not as unlit emission. The same holds for a painted material whose light is painted in its map
/// (debake_map::debakes_map). A painted material that does not de-bake keeps its colour as what it shows.
pub const HIT2_PAINTED_LIT: u8 = 1 << 0;
/// Bit 1 of flags 2: the material is the back-face twin of a coplanar front and back pair of water sheets (data/rt_water.tsv
/// `twin_backface`: CxSeaMat and FxSeaMatBuckFace, GxCupMat and BxCupMatBackFace, WaterFace and WaterBack, the waterfalls'
/// FallBackFaceMat). The tracer leaves the twin out of its scene so the pair is one air-to-water surface, the front
/// sheet's; the front twin never has the bit.
pub const HIT2_TWIN_BACKFACE: u8 = 1 << 1;

/// Where the record keeps a water surface's wave scale (data/rt_water.tsv `wave_scale`): byte 102, the record's second
/// reserved byte, one byte = round(wave_scale x 255), so 255 is the open sea's full waves and 0 a flat surface. Every
/// record carries it, 255 (1.0) where no water row says otherwise; only a water class reads it. Within 1/255 of the table's
/// value, which is 0 to 1.
pub const HIT_WAVE_SCALE_AT: usize = 102;

/// A wave scale (0 to 1) as the record's byte (HIT_WAVE_SCALE_AT).
pub fn wave_scale_byte(scale: f32) -> u8 {
    (scale.clamp(0.0, 1.0) * 255.0).round() as u8
}

/// How much light crosses inside each material: over the meshes it draws, their bounds, area and enclosed volume, and
/// whether together they close (every edge, corners welded by place, shared by two triangles).
#[derive(Clone, Copy)]
struct Measure {
    low: [f32; 3],
    high: [f32; 3],
    area: f64,
    volume: f64,
    closed: bool,
    seen: bool,
}

impl Measure {
    fn new() -> Measure {
        Measure { low: [f32::MAX; 3], high: [f32::MIN; 3], area: 0.0, volume: 0.0, closed: true, seen: false }
    }

    fn add(&mut self, positions: &[[f32; 3]], indices: &[u32]) {
        let (low, high) = mesh_bounds(positions);
        for k in 0..3 {
            self.low[k] = self.low[k].min(low[k]);
            self.high[k] = self.high[k].max(high[k]);
        }
        self.seen = self.seen || !positions.is_empty();
        let mut welded: HashMap<[u32; 3], u32> = HashMap::new();
        let mut id = |p: [f32; 3]| {
            let next = welded.len() as u32;
            *welded.entry(p.map(f32::to_bits)).or_insert(next)
        };
        let mut edges: HashMap<(u32, u32), u32> = HashMap::new();
        for t in indices.chunks_exact(3) {
            let (Some(&a), Some(&b), Some(&c)) = (positions.get(t[0] as usize), positions.get(t[1] as usize), positions.get(t[2] as usize)) else {
                self.closed = false;
                continue;
            };
            let (u, v) = ([b[0] - a[0], b[1] - a[1], b[2] - a[2]], [c[0] - a[0], c[1] - a[1], c[2] - a[2]]);
            let n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
            self.area += 0.5 * f64::from((n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt());
            self.volume += f64::from(a[0] * (b[1] * c[2] - b[2] * c[1]) + a[1] * (b[2] * c[0] - b[0] * c[2]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6.0;
            let k = [id(a), id(b), id(c)];
            for (p, q) in [(k[0], k[1]), (k[1], k[2]), (k[2], k[0])] {
                *edges.entry((p.min(q), p.max(q))).or_default() += 1;
            }
        }
        if edges.values().any(|&n| n != 2) {
            self.closed = false;
        }
    }

    /// Units light crosses inside the material: a closed mesh's 3 x volume / area, else half the smallest extent of
    /// its meshes' bounds (at least 1).
    fn thickness(&self) -> f32 {
        if !self.seen {
            return 0.0;
        }
        if self.closed && self.area > 0.0 && self.volume.abs() > 0.0 {
            return (3.0 * self.volume.abs() / self.area) as f32;
        }
        let smallest = (0..3).map(|k| self.high[k] - self.low[k]).fold(f32::MAX, f32::min);
        (0.5 * smallest).max(1.0)
    }
}

/// What a near model gives its far twins: each material's area (its meshes' triangles, square units).
pub fn twin_areas(ir: &ModelIr) -> Vec<f64> {
    let mut area = vec![0.0f64; ir.materials.len()];
    let curved = model_curves(ir);
    let Ok(meshes) = ir.shapes.iter().map(|s| flatten(&ir.arrays, s, curved.as_ref())).collect::<Result<Vec<MeshStreams>>>() else {
        return area;
    };
    for (shape, s) in ir.shapes.iter().zip(&meshes) {
        let Some(sum) = area.get_mut(shape.material as usize) else { continue };
        for t in s.indices.chunks_exact(3) {
            let [a, b, c] = [t[0] as usize, t[1] as usize, t[2] as usize];
            let (Some(pa), Some(pb), Some(pc)) = (s.positions.get(a), s.positions.get(b), s.positions.get(c)) else { continue };
            let u = [f64::from(pb[0] - pa[0]), f64::from(pb[1] - pa[1]), f64::from(pb[2] - pa[2])];
            let v = [f64::from(pc[0] - pa[0]), f64::from(pc[1] - pa[1]), f64::from(pc[2] - pa[2])];
            let n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
            *sum += (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt() / 2.0;
        }
    }
    area
}

/// A model texture's level 0, as texels.
fn level0(ir: &ModelIr, texture: u32) -> Option<(u32, u32, Vec<[u8; 4]>)> {
    ir.textures.get(texture as usize).and_then(|t| ir.records.get(t.record)).and_then(|bytes| super::texture::record_level0(bytes))
}

/// What a glTF material's maps and mesh add to its factors: the metal-roughness map's mean blue and green (linear), the
/// emissive map's mean colour (sRGB texels, as linear light), and whether its mesh's colours multiply the base.
fn pbr_means(ir: &ModelIr, m: &MaterialIr, p: &PbrMaterial) -> hit_record::PbrMeans {
    let mut means = hit_record::PbrMeans { vertex_colour: m.channels[0].material_source != 0, ..Default::default() };
    let mean = |texels: &[[u8; 4]], c: usize, decode: fn(f32) -> f32| -> f32 {
        texels.iter().map(|t| f64::from(decode(f32::from(t[c]) / 255.0))).sum::<f64>() as f32 / texels.len().max(1) as f32
    };
    let linear = |v: f32| v;
    let srgb = |v: f32| if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) };
    if let Some((_, _, texels)) = level0(ir, p.maps[PBR_METAL_ROUGH]).filter(|(_, _, t)| !t.is_empty()) {
        means.roughness = mean(&texels, 1, linear);
        means.metal = mean(&texels, 2, linear);
    }
    if let Some((_, _, texels)) = level0(ir, p.maps[PBR_EMISSIVE]).filter(|(_, _, t)| !t.is_empty()) {
        means.emissive = [0, 1, 2].map(|c| mean(&texels, c, srgb));
    }
    means
}

/// A reading as the cook finishes it (hit_record::finish, then the art's numbers): the painted reflection's map gives
/// its colour and, for metal and gloss, the roughness.
pub fn finish_reading(ir: &ModelIr, stem: &str, material: usize, thickness: f32, r: &mut Reading) {
    use hit_record::{mean_colour, roughness_of_map};
    let Some(m) = ir.materials.get(material) else { return };
    if r.env_map != 0xFF {
        let record = m
            .textures
            .get(r.env_map as usize)
            .and_then(|&t| ir.textures.get(t as usize))
            .and_then(|t| ir.records.get(t.record))
            .and_then(|bytes| super::texture::record_level0(bytes));
        if let Some((w, h, texels)) = record {
            if let Some(mean) = mean_colour(&texels) {
                let tint = [r.env_tint[0] * mean[0], r.env_tint[1] * mean[1], r.env_tint[2] * mean[2]];
                let top = tint[0].max(tint[1]).max(tint[2]);
                if top > 1e-4 {
                    r.env_tint = tint.map(|v| v / top);
                }
            }
            if matches!(r.class, Class::Metal | Class::Gloss) {
                if let Some(roughness) = roughness_of_map(w, h, &texels) {
                    r.roughness = roughness;
                }
            }
        }
    }
    // What it shows with its own maps (each map's level 0 mean, RGBA): a glow's colour.
    let means: Vec<Option<[f32; 4]>> = m
        .textures
        .iter()
        .map(|&t| {
            let (_, _, texels) = super::texture::record_level0(ir.records.get(ir.textures.get(t as usize)?.record)?)?;
            if texels.is_empty() {
                return None;
            }
            let mut sum = [0.0f64; 4];
            for texel in &texels {
                for c in 0..4 {
                    sum[c] += f64::from(texel[c]);
                }
            }
            let n = texels.len() as f64 * 255.0;
            Some(sum.map(|v| (v / n) as f32))
        })
        .collect();
    r.shown = hit_record::shown_with_maps(m, &|n| means.get(usize::from(n)).copied().flatten());
    let ray = &m.ray;
    hit_record::finish_with(stem, &m.name, thickness, ray, r);
    // A far twin looks as its near model does.
    hit_record::follow_twin(stem, &m.name, r);
    // A glTF material is read from its own numbers (pbr_reading): no painted sheen, face rule or metal kind by name;
    // a metal kind its `ray` names is applied as for the game's metals.
    if !ir.pbr.is_empty() {
        if ray.metal_kind.is_some_and(|k| k != 255) {
            hit_record::metal_finish(stem, &m.name, r);
        }
        return;
    }
    // A character's face part (a skinned mesh's, by its name) is a plain surface and never a sheen body.
    let face = super::programs::mesh_skinned(ir, m) && hit_record::face_kind(&m.name) != 0;
    // The body under a painted sheen mirrors for real (the sheen is not drawn while tracing).
    if let Some(hit_record::SheenRole::Body { kind, .. }) = hit_record::sheen_roles_kept(ir, stem).get(material).copied() {
        if !face {
            hit_record::promote_sheen_body(kind, r);
        }
    }
    // A review row (an ice being's) is kept on its face too.
    if face && r.rule != "the review (rt_materials.tsv)" {
        hit_record::face_plain(r);
    }
    // A metal's F0 by its kind, the art a tint.
    hit_record::metal_finish(stem, &m.name, r);
    audit_row(stem, &m.name, r);
}

/// The classifier's audit (RT-SELF-AUDIT-RUBRIC: every material's class): with NEBULA_RT_CLASS_AUDIT naming a file,
/// each finished reading appends its row there (the model, the material, the class, roughness, metal, base colour,
/// the rule that chose it). Nothing is written without it.
fn audit_row(stem: &str, name: &str, r: &Reading) {
    use std::io::Write;
    static WRITING: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let Some(path) = std::env::var_os("NEBULA_RT_CLASS_AUDIT") else { return };
    let _one = WRITING.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
        let _ = writeln!(
            file,
            "{stem}\t{name}\t{:?}\t{:.2}\t{:.2}\t{:.2} {:.2} {:.2}\t{}",
            r.class, r.roughness, r.metal, r.base[0], r.base[1], r.base[2], r.rule
        );
    }
}

/// Record flags 2 of a finished reading (HIT2_PAINTED_LIT, HIT2_TWIN_BACKFACE).
pub fn flags2(m: &MaterialIr, r: &Reading) -> u8 {
    let painted_lit = r.class == Class::Painted && (super::debake::debakes(m) || super::debake_map::debakes_map(m));
    (if painted_lit { HIT2_PAINTED_LIT } else { 0 }) | (if r.twin_backface { HIT2_TWIN_BACKFACE } else { 0 })
}

/// One material's record (RTMT_BYTES): nebula_model.h's old NebulaModelHit, field for field.
/// ```text
///   0 u8 klass (Class)      1 u8 stage_count       2 u8 flags (HIT_*)    3 u8 glow_source (low 5 bits: where a glow's
///                                                                           colour comes from; bits 5-7: what made it a light, GLOW_*)
///   4 f32 roughness   8 f32 metal   12 f32 ior   16 f32 transmission
///  20 f32 base[3] (0 to 1, under full light, maps mid grey)   32 f32 emission[3]   44 f32 environment_share
///  48 u32 stages_at (from the model's start, 0 none)   52 u8 swaps[4][4]   68 f32 thickness (units)
///  72 f32 glow[4] (colour, then candela; below 0 a luminance; 0 no light)   88 f32 env_tint[3]
/// 100 u8 env_map (255 none)   101 u8 flags2 (HIT2_*)   102 u8 wave_scale x 255 (HIT_WAVE_SCALE_AT)
/// 103 u8 through (share of the sun x 255)
/// 104 f32 body   108 f32 shine   112 f32 tint_keep   116 f32 reserved
/// ```
fn record(r: &Reading, flags: [u8; 2], stages: usize, swaps: &[[u8; 4]; 4], glow: [f32; 4], glow_source: u8, stages_at: u32) -> [u8; RTMT_BYTES] {
    let mut out = Vec::with_capacity(RTMT_BYTES);
    let f = |out: &mut Vec<u8>, v: f32| out.extend_from_slice(&v.to_le_bytes());
    out.extend_from_slice(&[r.class as u8, stages as u8, flags[0], glow_source]);
    for v in [r.roughness, r.metal, r.ior, r.transmission] {
        f(&mut out, v);
    }
    for v in r.base.iter().chain(&r.emission) {
        f(&mut out, *v);
    }
    f(&mut out, r.signals.environment_share);
    out.extend_from_slice(&stages_at.to_le_bytes());
    for table in swaps {
        out.extend_from_slice(table);
    }
    f(&mut out, r.thickness);
    for v in glow.iter().chain(&r.env_tint) {
        f(&mut out, *v);
    }
    out.extend_from_slice(&[r.env_map, flags[1], wave_scale_byte(r.wave_scale), (r.through.clamp(0.0, 1.0) * 255.0).round() as u8]);
    for v in [r.body, r.shine, r.tint_keep, 0.0] {
        f(&mut out, v);
    }
    out.try_into().expect("a record is RTMT_BYTES long")
}

/// A model's RTMT section: a record a material, then every material's stage copy. `at` is where the section starts
/// in the model (4-aligned; the records' stages_at count from the model's start); None for a model with no materials. `meshes`
/// are the model's meshes as write() flattens them (their bounds and triangles give each material's thickness).
pub fn rtmt(ir: &ModelIr, stem: &str, meshes: &[MeshStreams], at: u32) -> Option<Vec<u8>> {
    if ir.materials.is_empty() {
        return None;
    }
    let mut measures = vec![Measure::new(); ir.materials.len()];
    for (shape, streams) in ir.shapes.iter().zip(meshes) {
        if let Some(m) = measures.get_mut(shape.material as usize) {
            m.add(&streams.positions, &streams.indices);
        }
    }
    let sheens = if ir.pbr.is_empty() { hit_record::sheen_roles_kept(ir, stem) } else { Vec::new() };
    let mut records = Vec::with_capacity(ir.materials.len() * RTMT_BYTES);
    let mut stages: Vec<u8> = Vec::new();
    let after_records = at as usize + ir.materials.len() * RTMT_BYTES;
    for (i, m) in ir.materials.iter().enumerate() {
        // A glTF material says its numbers itself; the game's are read from their stages.
        let (mut r, count) = match ir.pbr.get(i) {
            Some(p) => (hit_record::pbr_reading(p, &pbr_means(ir, m, p)), 0),
            None => (hit_record::read(m), (m.pixel_stage_count as usize).min(m.stages.len())),
        };
        // A hand-written shader's `ray` rows (materials.md 3.4 layer 3) in place of what its factors say.
        if m.surface.is_some() {
            hit_record::apply_ray_rows(&mut r, &m.ray);
        }
        finish_reading(ir, stem, i, measures[i].thickness(), &mut r);
        // A vertex colour its `ray` calls albedo holds no painted light: no environment share of it.
        if m.ray.vertex_albedo() {
            r.signals.environment_share = 0.0;
        }
        let s = &r.signals;
        let bit = |on: bool, flag: u8| if on { flag } else { 0 };
        let flags = bit(s.lit, HIT_LIT)
            | bit(s.two_sided, HIT_TWO_SIDED)
            | bit(s.alpha_test, HIT_ALPHA_TEST)
            | bit(s.vertex_colour, HIT_VERTEX_COLOUR)
            | bit(s.environment, HIT_ENVIRONMENT)
            | bit(hit_record::drawn_shadow(stem, &m.name, r.class), HIT_DRAWN_SHADOW)
            | bit(matches!(sheens.get(i), Some(hit_record::SheenRole::Sheen { body: Some(_) })), HIT_DRAWN_SHEEN);
        // A `ray` glow in place of the cook's.
        let (glow, rule) = match m.ray.glow.as_ref() {
            Some(g) => (hit_record::ray_glow(&r, g), hit_record::GLOW_NONE),
            None => hit_record::glow_with_rule(stem, &m.name, &r),
        };
        let stages_at = if count == 0 { 0 } else { (after_records + stages.len()) as u32 };
        for s in &m.stages[..count] {
            stages.extend_from_slice(&[s.coord, s.map, s.channel]);
            stages.extend_from_slice(&s.color_in);
            stages.extend_from_slice(&[s.color_op, s.color_bias, s.color_scale, s.color_clamp, s.color_out]);
            stages.extend_from_slice(&s.alpha_in);
            stages.extend_from_slice(&[s.alpha_op, s.alpha_bias, s.alpha_scale, s.alpha_clamp, s.alpha_out]);
            stages.extend_from_slice(&[s.raster_swap, s.texture_swap, s.color_constant, s.alpha_constant]);
            stages.extend_from_slice(&s.warp);
            stages.extend_from_slice(&[0, 0]);
        }
        records.extend_from_slice(&record(&r, [flags, flags2(m, &r)], count, &m.swaps, glow, r.glow_source | rule << 5, stages_at));
    }
    records.extend_from_slice(&stages);
    Some(records)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cook::model_ir::StageIr;

    /// An unlit material of a plain white colour, opaque.
    fn white(name: &str) -> MaterialIr {
        let mut m = MaterialIr { name: name.into(), channel_count: 1, pixel_stage_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        m.stages.push(StageIr { coord: 0xFF, map: 0xFF, channel: 0, color_in: [15, 15, 15, 10], alpha_in: [7, 7, 7, 5], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        m.material_color = [[255; 4]; 2];
        m.swaps = [[0, 1, 2, 3]; 4];
        m
    }

    /// One material's record (RTMT_BYTES) of the model `stem`.
    fn record_of(stem: &str, name: &str) -> Vec<u8> {
        let ir = ModelIr { materials: vec![white(name)], ..Default::default() };
        rtmt(&ir, stem, &[], 0).unwrap()[..RTMT_BYTES].to_vec()
    }

    /// A shadow drawn by hand (a shadow model or decal, hit_record::drawn_shadow) has HIT_DRAWN_SHADOW in its record's flags
    /// (byte 2), so a renderer that traces shadows can leave it out and RT off draws it as before; a "without shadow"
    /// (kagenasi) material and an ordinary one have not.
    #[test]
    fn a_drawn_shadow_has_its_bit_in_the_record() {
        assert_eq!(HIT_DRAWN_SHADOW, 1 << 5);
        for (stem, name) in [("marioshadow", "MarioShadow"), ("spindrivershadow", "StarShadow_v"), ("shadowvolumesphere", "lambert1")] {
            assert_eq!(record_of(stem, name)[2] & HIT_DRAWN_SHADOW, HIT_DRAWN_SHADOW, "{stem} {name}");
        }
        for (stem, name) in [("marioshadow", "kagenasi_v"), ("testmodel", "Rock_v"), ("jumpbeamer", "Beam")] {
            assert_eq!(record_of(stem, name)[2] & HIT_DRAWN_SHADOW, 0, "{stem} {name}");
        }
    }

    /// A back-face twin of a coplanar pair of water sheets has bit 1 of flags 2 (byte 101), its front twin has not, and the
    /// bit is beside HIT2_PAINTED_LIT, not in its place.
    #[test]
    fn a_back_face_twin_has_its_bit_and_its_front_twin_has_not() {
        assert_eq!(HIT2_TWIN_BACKFACE, 2);
        for (stem, front, back) in [
            ("floaterlandplanetwater", "CxSeaMat_v_x", "FxSeaMatBuckFace_v"),
            ("floaterlandplanetwater", "GxCupMat", "BxCupMatBackFace"),
            ("ghostshipcaveplanet", "WaterFace_v_x", "WaterBack_v"),
            ("underseatunnelplanet", "WaterFace_v_x", "WaterBack_v"),
        ] {
            let (front, back) = (record_of(stem, front), record_of(stem, back));
            assert_eq!((front[0], back[0]), (Class::Water as u8, Class::Water as u8), "{stem}");
            assert_eq!((front[101] & HIT2_TWIN_BACKFACE, back[101] & HIT2_TWIN_BACKFACE), (0, HIT2_TWIN_BACKFACE), "{stem}");
            assert_eq!(front[101] & HIT2_PAINTED_LIT, 0, "a water sheet is not a painted-lit one");
        }
        // The waterfall's twin: foam, and its twin too.
        let fall = record_of("foresthomeplanetindirect", "FallBackFaceMat_v");
        assert_eq!((fall[0], fall[101] & HIT2_TWIN_BACKFACE), (Class::WaterFoam as u8, HIT2_TWIN_BACKFACE));
        // Any other material: no bit.
        assert_eq!(record_of("testmodel", "Rock_v")[101], 0);
    }

    /// A water row's wave_scale is one byte of the record (HIT_WAVE_SCALE_AT), the value x 255 within 1/255; an empty cell
    /// and every material no row speaks of is 1.0 (255).
    #[test]
    fn a_water_rows_wave_scale_is_its_byte() {
        assert_eq!(HIT_WAVE_SCALE_AT, 102);
        let decoded = |r: &[u8]| f32::from(r[HIT_WAVE_SCALE_AT]) / 255.0;
        let pool = record_of("astrobasea", "SpringMat_v_x");
        assert!((decoded(&pool) - 0.25).abs() <= 1.0 / 255.0 && pool[HIT_WAVE_SCALE_AT] == 64, "{}", pool[HIT_WAVE_SCALE_AT]);
        let hive = record_of("honeyqueenplanet", "WaterMat_v_x");
        assert!((decoded(&hive) - 0.35).abs() <= 1.0 / 255.0);
        assert_eq!(record_of("heavenlybeachplanetwater", "CxSeaMat")[HIT_WAVE_SCALE_AT], 255, "the open sea");
        assert_eq!(record_of("teresaroomplanet", "WaterFace")[HIT_WAVE_SCALE_AT], 255, "an empty cell is 1.0");
        assert_eq!(record_of("testmodel", "Rock_v")[HIT_WAVE_SCALE_AT], 255, "no water row: 1.0");
        assert_eq!([0.0, 1.0, 0.5, -1.0, 2.0].map(wave_scale_byte), [0, 255, 128, 0, 255]);
        // The neighbours of the byte are the record's: environment map before it, the sun's share after.
        assert_eq!(pool[100], 255);
        assert_eq!(pool[103], 0);
    }

    /// The record's `through` byte (the share of the sun a crown of leaves' far side takes x 255) and its glow_source's
    /// bits 5 to 7 (what made it a light) are written as nebula_model.h's NebulaModelHit says.
    #[test]
    fn a_record_carries_its_sun_through_and_what_made_it_a_light() {
        let mut leaves = white("LeafMat_v");
        leaves.channels[0].enable = 1;
        leaves.channels[0].light_mask = 1;
        let mut lava = white("LavaMat_v");
        (lava.blend_type, lava.blend_src, lava.blend_dst) = (1, 4, 1);
        let ir = ModelIr { materials: vec![leaves, lava], ..Default::default() };
        let bytes = rtmt(&ir, "testmodel", &[], 0).unwrap();
        let record = |i: usize| &bytes[i * RTMT_BYTES..(i + 1) * RTMT_BYTES];
        assert_eq!(record(0)[103], (hit_record::FOLIAGE_THROUGH * 255.0).round() as u8, "leaves let the sun through");
        assert_eq!(record(0)[3] >> 5, hit_record::GLOW_NONE, "no light");
        assert_eq!((record(1)[0], record(1)[103]), (Class::Emissive as u8, 0));
        assert_eq!(record(1)[3] >> 5, hit_record::GLOW_NAME, "lava is a light by its name");
        assert!(f32::from_le_bytes(record(1)[72 + 12..72 + 16].try_into().unwrap()) < 0.0, "a luminance, below 0");
    }

    fn float(record: &[u8], at: usize) -> f32 {
        f32::from_le_bytes(record[at..at + 4].try_into().unwrap())
    }

    /// A pack's RtMaterials rows stand over the shipped rows of a game material, field by field (a cell it leaves empty
    /// keeps the shipped number), and give its own model's materials their class and numbers; where two layers have a row
    /// for one material the later layer's number stands, in either order.
    #[test]
    fn a_packs_material_rows_change_a_game_materials_class_and_numbers() {
        use super::super::pack_tables::{test_scope, Kind::Materials};
        // The shipped row: arrowswitch Metal_v, a metal of roughness 0.29 and metal 1.
        let shipped = record_of("arrowswitch", "Metal_v");
        assert_eq!((shipped[0], float(&shipped, 4), float(&shipped, 8)), (Class::Metal as u8, 0.29, 1.0));
        let other = record_of("arrowswitch", "Other_v");
        {
            let _pack = test_scope(&[(Materials, "model\tmaterial\tclass\troughness\tnote\narrowswitch\tmetal_v\tgloss\t0.6\tits own\n")]);
            let over = record_of("arrowswitch", "Metal_v");
            assert_eq!((over[0], float(&over, 4), float(&over, 8)), (Class::Gloss as u8, 0.6, 1.0), "class and roughness are the pack's, metal stays");
            assert_eq!(record_of("arrowswitch", "Other_v"), other, "a material the pack's rows are not for");
        }
        // Its own model: no shipped row; the plain white material is not a glass before.
        let plain = record_of("packmodel", "Wall_v");
        assert_ne!(plain[0], Class::Glass as u8);
        let own = "model\tmaterial\tclass\tior\nPackModel\tWall_*\tglass\t1.9\n";
        {
            let _pack = test_scope(&[(Materials, own)]);
            let record = record_of("packmodel", "Wall_v");
            assert_eq!((record[0], float(&record, 12)), (Class::Glass as u8, 1.9));
            assert_eq!(record_of("packmodel", "Floor_v")[0], plain[0], "a row of another material is not read for this one");
            assert_eq!(record_of("othermodel", "Wall_v")[0], plain[0], "nor one of another model");
        }
        assert_eq!(record_of("packmodel", "Wall_v"), plain, "the pack's tables go with its scope");
        // Two layers: the later wins, in either order.
        let (low, high) = ("model\tmaterial\troughness\npackmodel\tWall_v\t0.2\n", "model\tmaterial\troughness\npackmodel\tWall_v\t0.7\n");
        for (layers, wanted) in [([low, high], 0.7), ([high, low], 0.2)] {
            let _pack = test_scope(&[(Materials, layers[0]), (Materials, layers[1])]);
            assert_eq!(float(&record_of("packmodel", "Wall_v"), 4), wanted);
        }
    }

    /// A pack's RtWater row changes a game water material's `twin_backface` and `wave_scale` bytes (its row stands whole over
    /// the shipped one), makes its own model's material water, and the later layer's row stands over an earlier one's.
    #[test]
    fn a_packs_water_rows_change_the_twin_and_wave_bytes() {
        use super::super::pack_tables::{test_scope, Kind::Water};
        let head = "model\tmaterial\ttwin_backface\twave_scale\n";
        // The shipped row: a back-face twin of the open sea.
        let shipped = record_of("floaterlandplanetwater", "FxSeaMatBuckFace_v");
        assert_eq!((shipped[0], shipped[101] & HIT2_TWIN_BACKFACE, shipped[HIT_WAVE_SCALE_AT]), (Class::Water as u8, HIT2_TWIN_BACKFACE, 255));
        {
            let _pack = test_scope(&[(Water, &format!("{head}floaterlandplanetwater\tFxSeaMatBuckFace_v\t0\t0.4\n"))]);
            let over = record_of("floaterlandplanetwater", "FxSeaMatBuckFace_v");
            assert_eq!((over[0], over[101] & HIT2_TWIN_BACKFACE, over[HIT_WAVE_SCALE_AT]), (Class::Water as u8, 0, 102), "twin cleared, 0.4 x 255");
            assert_eq!(record_of("floaterlandplanetwater", "CxSeaMat_v_x")[HIT_WAVE_SCALE_AT], 255, "the sheet beside it keeps the shipped row");
        }
        // Its own model's pond.
        assert_ne!(record_of("packmodel", "Pond_v")[0], Class::Water as u8);
        {
            let _pack = test_scope(&[(Water, &format!("{head}packmodel\tPond_*\t1\t0.5\n"))]);
            let pond = record_of("packmodel", "Pond_v");
            assert_eq!((pond[0], pond[101] & HIT2_TWIN_BACKFACE, pond[HIT_WAVE_SCALE_AT]), (Class::Water as u8, HIT2_TWIN_BACKFACE, 128));
            assert_eq!((float(&pond, 12), float(&pond, 4)), (1.33, 0.03), "water's own numbers");
        }
        // A pack's row for a material the shipped table calls water, a calm spring: its row stands, not the shipped one.
        assert_eq!(record_of("astrobasea", "SpringMat_v_x")[HIT_WAVE_SCALE_AT], 64);
        let (low, high) = (format!("{head}astrobasea\tSpringMat_v_x\t\t0.3\n"), format!("{head}astrobasea\tSpringMat_v_x\t\t0.6\n"));
        for (layers, wanted) in [([&low, &high], 153), ([&high, &low], 77)] {
            let _pack = test_scope(&[(Water, layers[0].as_str()), (Water, layers[1].as_str())]);
            assert_eq!(record_of("astrobasea", "SpringMat_v_x")[HIT_WAVE_SCALE_AT], wanted);
        }
    }

    /// A pack's RtGlow row stands over the shipped row of a model (a row of a pack's model alone is a light too), the later
    /// layer's over an earlier one's, and a pack's `class:` scale changes what the class rule gives.
    #[test]
    fn a_packs_glow_rows_change_the_light_a_record_gives() {
        use super::super::pack_tables::{test_scope, Kind::Glow};
        let glow = |r: &[u8]| [72, 76, 80, 84].map(|at| float(r, at));
        // The shipped row: coin, a gold light of 40 candela.
        let shipped = record_of("coin", "CoinMat_v");
        assert_eq!((glow(&shipped), shipped[3] >> 5), ([1.0, 0.8, 0.25, 40.0], hit_record::GLOW_ROW));
        {
            let _pack = test_scope(&[(Glow, "# a blue coin\ncoin\t0 0 1\t55\n")]);
            let over = record_of("coin", "CoinMat_v");
            assert_eq!((glow(&over), over[3] >> 5), ([0.0, 0.0, 1.0, 55.0], hit_record::GLOW_ROW));
        }
        assert_eq!(glow(&record_of("packlamp", "Lamp_v"))[3], 0.0);
        {
            let _pack = test_scope(&[(Glow, "packlamp\town\t77\n")]);
            let lamp = record_of("packlamp", "Lamp_v");
            assert_eq!((glow(&lamp)[3], lamp[3] >> 5), (77.0, hit_record::GLOW_ROW));
        }
        for (layers, wanted) in [(["coin\t0 0 1\t55\n", "coin\t0 1 0\t66\n"], [0.0, 1.0, 0.0, 66.0]), (["coin\t0 1 0\t66\n", "coin\t0 0 1\t55\n"], [0.0, 0.0, 1.0, 55.0])] {
            let _pack = test_scope(&[(Glow, layers[0]), (Glow, layers[1])]);
            assert_eq!(glow(&record_of("coin", "CoinMat_v")), wanted);
        }
    }
}
