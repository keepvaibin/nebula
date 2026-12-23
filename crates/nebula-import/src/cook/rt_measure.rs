//! What a ray reads of a model's materials, as the model's optional RTMT section.
//!
//! hit_record.rs reads each material's class and numbers from its own data; this file adds what only the model's
//! meshes and maps say (the thickness light crosses, the painted reflection's colour, a glow's colour from the
//! maps), finishes the reading, and writes one record a material.
//!
//! RTMT (Section flags 0: a reader that does not know it skips it): `count` records of RTMT_BYTES, in the materials'
//! order, then the colour programs the records point at (program: RTMT_PROGRAM_HEAD_BYTES, then RTMT_STAGE_BYTES a
//! stage), which the tracer places beside the model's geometry and runs at each hit (rt_common.hlsli rt_program_colour).
//! The section is for the tracer alone; the raster never reads it.

use super::hit_record::{self, Class, Reading};
use super::model_ir::{MaterialIr, ModelIr, PbrMaterial, NONE, PBR_EMISSIVE, PBR_METAL_ROUGH};
use super::model_write::{flatten, mesh_bounds, MeshStreams};
use anyhow::Result;
use std::collections::HashMap;

/// A material's hit record.
pub const RTMT_BYTES: usize = 120;
/// Byte 119, bit 6: the painted reflection's stage is added over the full base (env_added): a later stage whose d is
/// the stages before it. The tracer leaves that stage out of the base's colour and lays the reflection over the base at
/// weight 1 by Fresnel, where a mixed one trades base for reflection by its share (Agent 3, 12-10 06:21: rt_record.h
/// reads byte 119's warp by mask, bits 0-5).
pub const RTMT_ENV_ADDED: u8 = 0x40;
/// A colour program's head (program): what its stages read besides the map and the vertex, 28 words.
pub const RTMT_PROGRAM_HEAD_BYTES: usize = 112;
/// One combiner stage of a colour program, five words.
pub const RTMT_STAGE_BYTES: usize = 20;
/// A colour program's mark (its first word's top byte): registries.cpp takes no program without it.
pub const RTMT_PROGRAM_MARK: u32 = 0x50;
/// A stage's first word, bit 18: it reads another map than the colour map through the colour map's own coordinate (the
/// same coordinate, or one made the same way: its source, kind and matrix), so the hit samples that map at its point
/// (rt_common.hlsli rt_program_colour) rather than taking its mean: Mario's face's second map, a decal over a body.
pub const RTMT_STAGE_SAME_COORD: u32 = 1 << 18;
/// A stage's first word, bit 19: it reads its map through the program's other coordinate (head word 0 bits 20-23), the
/// mesh's first coordinate by another matrix than the colour map's, which the tracer reads there (rt_common.hlsli
/// rt_program_colour) rather than taking its mean: Reverse's fall, its broad columns map 1's alpha through coordinate 1
/// over map 0's fine streaks through coordinate 0.
pub const RTMT_STAGE_OTHER_COORD: u32 = 1 << 19;
/// Program head word 0, bits 20-23: the other coordinate (RTMT_STAGE_OTHER_COORD), from 1, 0 none; bit 19: it is the mesh's
/// first coordinate as it is (no matrix moves it).
pub const RTMT_PROGRAM_OTHER_SHIFT: u32 = 20;
pub const RTMT_PROGRAM_OTHER_OWN: u32 = 1 << 19;
/// The same bit in a program with no other coordinate: a part of the Observatory the game keeps dark until its light is back
/// (rt_marks.tsv `fades`): its mirror, its coat and its shine go down with its paint (rt_records.cpp rt_record_program).
pub const RTMT_PROGRAM_DIMS: u32 = RTMT_PROGRAM_OTHER_OWN;
/// A program's head, word 0: its material's colour is not its stages' (a rule or a review gave it), so no hit runs it. It is there for
/// the colours the game changes in play: what they do to the stages' colour is done to the material's record (rt_records.cpp
/// rt_record_program). Without it a bomb never turned red before it burst, nor the spin lever orange.
pub const RTMT_PROGRAM_RECORD_ONLY: u32 = 1 << 18;
/// Program head word 19, bit 3 of a channel's four: its ambient is the vertex colour, not the ambient register (the
/// engine's RtLook::ambient_vertex lights such a draw by the frame's neutral light, so no register tints its sky).
pub const RTMT_CHANNEL_AMBIENT_VERTEX: u32 = 8;
/// A colour program's warp block (warp), after its stages where its record names a warp coordinate (byte 119).
pub const RTMT_WARP_BYTES: usize = 32;
/// The warp block's first word, bit 24: the warp map's coordinate is the mesh's first as it is (no matrix moves it).
pub const RTMT_WARP_OWN_COORD: u32 = 1 << 24;

/// Record flags (byte 2).
pub const HIT_LIT: u8 = 1 << 0; // a colour channel sums lights
pub const HIT_TWO_SIDED: u8 = 1 << 1;
pub const HIT_ALPHA_TEST: u8 = 1 << 2;
pub const HIT_VERTEX_COLOUR: u8 = 1 << 3; // its material colour is the vertex's
pub const HIT_ENVIRONMENT: u8 = 1 << 4; // it reads a map through the normal
pub const HIT_DRAWN_SHADOW: u8 = 1 << 5; // a shadow drawn by hand: a tracer neither draws it nor lets it cast one
/// Its colour is the record's alone (base_alone): a rule took the painted reflection's tint as its colour, and its first
/// map is the dark base that reflection covers, so a hit reads that map's alpha, never its colour (rt_surface.hlsl,
/// rt_shade.hlsli rt_hit_read). The bit was the old de-light study's painted shadow, never written.
pub const HIT_BASE_ALONE: u8 = 1 << 6;
pub const HIT_DRAWN_SHEEN: u8 = 1 << 7; // a painted sheen drawn as an added layer over a body that mirrors

/// Record flags 2 (byte 101, the record's first reserved byte; every bit of byte 2 is taken).
/// The material is painted (Class::Painted: its vertex colour or texture is its light, not lit) and its vertex colour
/// holds light painted by the game's artists that debake.rs takes out (debake::debakes): once de-baked it is a surface
/// like any other, so the tracer shades it as a diffuse surface in bounce light (the sun, the sky and the lights land
/// on it) and not as unlit emission. The same holds for a painted material whose light is painted in its map and taken
/// out on some mesh (model_write::unpainted). A painted material that does not de-bake keeps its colour as what it
/// shows.
pub const HIT2_PAINTED_LIT: u8 = 1 << 0;
/// Bit 1 of flags 2: the material is the back-face twin of a coplanar front and back pair of water sheets (data/rt_water.tsv
/// `twin_backface`: CxSeaMat and FxSeaMatBuckFace, GxCupMat and BxCupMatBackFace, WaterFace and WaterBack, the waterfalls'
/// FallBackFaceMat). The tracer leaves the twin out of its scene so the pair is one air-to-water surface, the front
/// sheet's; the front twin never has the bit.
pub const HIT2_TWIN_BACKFACE: u8 = 1 << 1;
/// Bit 2 of flags 2: a black hole's core (rt_materials.tsv `traced` lens, Reading::traced_lens; hidden as well): the
/// runtime takes its draw's bound as a lens (rt_glue.cpp) that bends the rays passing near it.
pub const HIT2_LENS: u8 = 1 << 2;
/// Bit 3 of flags 2: a stand-in the tracer replaces (rt_materials.tsv `traced` hidden or lens, a `ray`'s traced
/// "hidden"; Reading::traced_hidden): a blended draw of it is neither in the tracer's scene nor drawn while it traces.
pub const HIT2_HIDDEN: u8 = 1 << 3;
/// Bit 4 of flags 2: a lit material whose colour does not rise with light (hit_record::colour_unlit): its lights reach
/// its alpha alone and its program never darkens its colour by that alpha, so the raster shows its colour whole on
/// every side (Ghostly's tower, the Galaxy Reactor's stone: the light adds a glow through the alpha on the faces turned
/// from it). The runtime gives its draw an ambient of white (rt_glue.cpp), not the stage's.
pub const HIT2_COLOUR_UNLIT: u8 = 1 << 4;
/// Bit 5 of flags 2: a blended overlay the tracer leaves to the game (rt_materials.tsv `traced` raster,
/// Reading::traced_raster): never in its scene, drawn over the traced picture as the game draws it (a crystal cage's
/// painted highlight, which by the traced Fresnel mirror alone left the cage a flat teal under a dark sky).
pub const HIT2_RASTER: u8 = 1 << 5;
/// Bit 6 of flags 2: its painted reflection is multiplied by the vertex colour (Signals::environment_by_vertex): the
/// tracer tints it by the art's hue at the pixel (rt_common.hlsli rt_env_tint_art), not the record's tint alone.
pub const HIT2_ENV_BY_VERTEX: u8 = 1 << 6;
/// Bit 7 of flags 2: one material for rock and the lava in it (rt_materials.tsv `traced` hot, Reading::hot_hue; Bonefin's
/// column): lit as a surface, and where its art is hot (hue 0 to 40 degrees, saturation and value over 0.5) it shows
/// itself as well, its art by that share times its emission (rt_record.h kRtmtHotHue2, rt_frame.hlsli rt_hot_hue).
pub const HIT2_HOT_HUE: u8 = 1 << 7;

/// Where the record keeps a water surface's wave scale (data/rt_water.tsv `wave_scale`): byte 102, the record's second
/// reserved byte, one byte = round(wave_scale x 255), so 255 is the open sea's full waves and 0 a wall of a water
/// model, no body's surface (the cup under Beach Bowl's sea): the tracer keeps it beside its water rings. Every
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
    // Areas are of the plain triangles alone: the refinement is not wanted.
    let Ok(meshes) = ir.shapes.iter().map(|s| flatten(&ir.arrays, s, None)).collect::<Result<Vec<MeshStreams>>>() else {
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

/// What materials.tsv says of each material of `ir`, by its signature as the surface record is made (pbr_pack.rs
/// made_of). None: no row is its (a mod's model, a glTF material).
pub fn table_surfaces(ir: &ModelIr, stem: &str) -> Vec<Option<hit_record::OfTable>> {
    use super::materials_table::{shipped, Shipped};
    static SHIPPED: std::sync::OnceLock<Option<Shipped>> = std::sync::OnceLock::new();
    let none = || ir.materials.iter().map(|_| None).collect();
    if !ir.pbr.is_empty() {
        return none();
    }
    let (Some(tables), Ok(laid)) = (SHIPPED.get_or_init(|| shipped().ok()).as_ref(), super::debake_map::Laid::new(ir)) else { return none() };
    let model = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    ir.materials
        .iter()
        .map(|m| {
            let split = super::art_split::split(m).ok()?;
            let row = tables.materials.row(laid.signature(m, &split).0, &model, &m.name)?;
            Some(hit_record::OfTable::new(row, tables.substances.get(&row.substance)?))
        })
        .collect()
}

/// A reading as the cook finishes it (hit_record::finish, then the art's numbers): the painted reflection's map gives
/// its colour and, for metal and gloss, the roughness.
pub fn finish_reading(ir: &ModelIr, stem: &str, material: usize, table: Option<&hit_record::OfTable>, thickness: f32, vertex: [f32; 3], r: &mut Reading) {
    use hit_record::{mean_colour, roughness_of_map};
    let Some(m) = ir.materials.get(material) else { return };
    // Its colour as its stages give it, before a metal's rules take another (hit_record::review_unmetal).
    let art = r.base;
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
                    if r.class == Class::Metal && r.base == r.signals.environment_tint {
                        r.base = metal_base_of_map(r.base, r.env_tint);
                    }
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
    let means = map_means(ir, m);
    r.shown = hit_record::shown_with_maps(m, &|n| means.get(usize::from(n)).copied().flatten());
    hit_record::art_over_dark_rule(m, r);
    // A being's body, not a part that is metal (rt_marks.tsv; the eye beamer's MetalMat_v stays a mirror).
    let being = super::programs::mesh_skinned(ir, m) && !super::rt_marks::material(&m.name).has(super::rt_marks::METAL);
    hit_record::being_coat_rule(being, r);
    let ray = &m.ray;
    let was_metal = r.class == Class::Metal;
    hit_record::finish_with_table(table, stem, &m.name, thickness, ray, r);
    // A far twin looks as its near model does: one with a row of materials.tsv keeps its own class and numbers, and
    // takes the rest (its tint, its waves).
    let own = table.map(|_| r.clone());
    hit_record::follow_twin(stem, &m.name, r);
    if let Some(own) = own {
        (r.class, r.roughness, r.metal, r.ior, r.transmission) = (own.class, own.roughness, own.metal, own.ior, own.transmission);
        (r.metal_kind, r.decided, r.rule) = (own.metal_kind, own.decided, own.rule);
    }
    // A glTF material is read from its own numbers (pbr_reading): no painted sheen, face rule or metal kind by name;
    // a metal kind its `ray` names is applied as for the game's metals.
    if !ir.pbr.is_empty() {
        if ray.metal_kind.is_some_and(|k| k != 255) {
            hit_record::metal_finish(stem, &m.name, r);
        }
        return;
    }
    // A character's face part (a skinned mesh's, rt_marks.tsv) is a plain surface and never a sheen body.
    let face = super::programs::mesh_skinned(ir, m) && hit_record::face_kind(&m.name) != 0;
    // A review row's class stands over the readings below (rt_census.rs, the universal families): the body under a
    // painted sheen is the cook's guess from the program, the row the review's choice.
    let reviewed = r.rule == hit_record::REVIEW_RULE;
    // The body under a painted sheen mirrors for real (the sheen is not drawn while tracing).
    if let Some(hit_record::SheenRole::Body { kind, .. }) = hit_record::sheen_roles_kept(ir, stem).get(material).copied() {
        if !face && !reviewed && table.is_none() {
            hit_record::promote_sheen_body(kind, r);
        }
    }
    // A review row (an ice being's) is kept on its face too.
    if face && table.is_none() && r.rule != "the review (RtMaterials.tsv)" {
        hit_record::face_plain(r);
    }
    // Painted metal, never bare (rt_census.rs painted_not_bare): a metal whose paint, what the game shows of it, is
    // saturated and not a warm metal's hue is coloured paint over metal, a satin coat of metal 0 in its art's colour.
    // It runs before the cook guesses a metal's kind by its name or colour (metal_finish), so only a kind its review
    // row names stands; its colour stays its stages' (its program kept, keep_program).
    let paint = hit_record::paint_colour(m, &|n| means.get(usize::from(n)).copied().flatten(), vertex);
    let model = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    if table.is_none()
        && super::rt_census::under_painted_metal_law(r.class, r.metal)
        && (super::rt_census::painted_not_bare(paint) || super::rt_marks::material(&m.name).has(super::rt_marks::PAINT))
        && !super::rt_census::painted_metal_exempt(&model, &m.name, r.metal_kind)
    {
        r.class = Class::Gloss;
        r.metal = 0.0;
        r.metal_kind = 0;
        r.ior = 1.5;
        r.roughness = super::rt_census::PAINTED_METAL_ROUGHNESS;
        r.rule = super::rt_census::PAINTED_METAL_RULE;
        r.decided = hit_record::Decided { roughness: true, metal: true, index: true, kind: 0, ..r.decided };
    }
    // A metal's F0 by its kind, the art a tint.
    let named_kind = reviewed && r.metal_kind != 0 && r.metal_kind != 255;
    hit_record::metal_finish(stem, &m.name, r);
    // A kind its review names over a painted map: the kind's hue, never the map's (Battlerock's iron disks, owner 12-17).
    // The record's colour is a gain on the map alone, so the map's own mean (the material's registers are not in the gain).
    if let Some(map) = colour_map_mean(ir, m) {
        hit_record::metal_kind_over_paint(named_kind, [map[0], map[1], map[2]], r);
    }
    hit_record::review_unmetal(reviewed && was_metal, art, r);
    hit_record::coat_in_its_sheen(reviewed, r);
    hit_record::coat_of_kind(reviewed, r);
    // A review's colour over every rule's.
    if let Some(colour) = r.review_colour {
        r.base = colour;
    }
    audit_row(stem, &m.name, r);
}

/// A metal whose colour a rule took from its painted reflection's tint (hit_record.rs: the reflection carries the look
/// over a dark base) in that reflection's colour as the game paints it, its map by the tint: the map's hue (`hue`, the
/// tint by the map's mean, its largest channel 1) at the tint's brightness. By the tint alone (the map read white)
/// the Pull-Star capsules' teal and Dreadnought's green cannons traced as white chrome.
pub(crate) fn metal_base_of_map(base: [f32; 3], hue: [f32; 3]) -> [f32; 3] {
    let top = base[0].max(base[1]).max(base[2]);
    hue.map(|v| (v * top).clamp(0.0, 1.0))
}

/// Each of a material's maps' level 0 mean (RGBA, 0 to 1), by its map number; None where the map cannot be read.
pub(super) fn map_means(ir: &ModelIr, m: &MaterialIr) -> Vec<Option<[f32; 4]>> {
    m.textures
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
        .collect()
}

/// Each of a material's maps, by its map number, whether it is a level map: one value over its whole level 0 and
/// levels under it, each level its own (the game's fade by distance: Beach Bowl's sea, CxSeaMat, takes its alpha
/// from TransparencyMM, clear by the eye and its cyan whole far off). Read by its mean the sea was a pale film over
/// the sand everywhere; read at the hit's footprint it is the game's.
fn level_maps(ir: &ModelIr, m: &MaterialIr) -> Vec<bool> {
    m.textures
        .iter()
        .map(|&t| {
            let Some(record) = ir.textures.get(t as usize).and_then(|x| ir.records.get(x.record)) else {
                return false;
            };
            super::texture::record_level_count(record) > 1
                && super::texture::record_level0(record).is_some_and(|(_, _, texels)| {
                    texels.first().is_some_and(|first| {
                        texels.iter().all(|t| (0..4).all(|c| t[c].abs_diff(first[c]) <= LEVEL_MAP_SPREAD))
                    })
                })
        })
        .collect()
}

/// The most a level map's level 0 texel stands from its first (of 255): its encoding's rounding.
const LEVEL_MAP_SPREAD: u8 = 4;

/// A material's colour program: its stages as the hit runs them (rt_common.hlsli rt_program_colour, the combiner of
/// material_marks.rs evaluate and of the generated programs), so a ray meets the colour the game draws, not one colour
/// by the map and the vertex (a stage that blends by the vertex colour, adds a register or stretches the result, as
/// the Dusty Dune sands do, has no such colour). Little-endian words; the head (RTMT_PROGRAM_HEAD_BYTES):
/// ```text
///   0 stage count (bits 0-7), the map the hit samples (8-15: the first stage's that reads a map's colour, as the
///     form's base_slot; where none does, the first stage's that reads a map's alpha (a glass shell whose look is its
///     painted reflection's alpha over a register's colour, rt_surface.hlsl); 255 none), colour channels (16-17),
///     RTMT_PROGRAM_RECORD_ONLY (18), RTMT_PROGRAM_OTHER_OWN (19), the other coordinate (20-23, RTMT_PROGRAM_OTHER_SHIFT), RTMT_PROGRAM_MARK (24-31: a
///     reader of the older stage copies finds none)
///   1-4 the swap tables, a byte a channel      5-10 registers C0-C2, signed 16 bits a channel (x 255), r g then b a
///  11-14 the constant colours (RGBA8)          15-16 the material colours    17-18 the ambient colours
///  19 the channels' bits, four a channel (COLOR0 ALPHA0 COLOR1 ALPHA1): 1 enabled, 2 from the vertex, 4 lit, 8 its
///     ambient from the vertex (RTMT_CHANNEL_AMBIENT_VERTEX: Bonefin's bones, RTAAA-017, Agent 3 12-10 09:02); from bit
///     16 a lit channel's light function, four bits a channel: its diffuse function (0 none, 1 signed, 2 clamped) and its
///     attenuation << 2 as the raster takes it (programs.rs light_list: 1 specular, 2 none, 3 spot); 0 unlit
///  20-27 maps 0-7 where the hit does not sample them: their mean (RGBA8); an environment map black (the traced
///     reflection is its light), a map past the material's mid grey
/// ```
/// then a stage in five words: map | channel << 8 | raster swap << 16 | RTMT_STAGE_SAME_COORD | RTMT_STAGE_OTHER_COORD |
/// texture swap << 20 |
/// colour constant << 24;
/// the colour inputs a b c d; colour op | bias << 8 | scale << 12 | clamp << 16 | alpha constant << 24; the alpha
/// inputs; alpha op | bias << 8 | scale << 12 | clamp << 16. The colour out and alpha out registers are bits 20-21 of
/// the third and fifth words.
pub fn program(m: &MaterialIr, count: usize, means: &[Option<[f32; 4]>], level_maps: &[bool]) -> Vec<u8> {
    let stages = &m.stages[..count.min(m.stages.len())];
    let environment = hit_record::environment_maps(m);
    let colour_stage = stages.iter().find(|s| s.map != 0xFF && s.color_in.contains(&8));
    // Where no stage reads a map's colour, the map whose alpha a stage reads (its colour then reads no map: only the
    // shell's alpha takes it). Space Junk's and Good Egg's glass bubbles (FaceMat: C0 white by its reflection map's
    // alpha) named none, and the tracer's shell never read their reflection: black glass where the game draws a pale veil.
    let colour_slot = colour_stage.map_or_else(
        || stages.iter().find(|s| s.map != 0xFF && s.alpha_in.contains(&4)).map_or(0xFF, |s| s.map),
        |s| s.map,
    );
    let same_coord = |s: &super::model_ir::StageIr| -> bool {
        let Some(c) = colour_stage else { return false };
        if s.map == 0xFF || s.map == c.map || s.coord == 0xFF || c.coord == 0xFF || environment.contains(&s.map) {
            return false;
        }
        if s.coord == c.coord {
            return true;
        }
        // A level map (level_maps) reads its level's value through any coordinate made from the same source: the
        // hit reads it at its footprint, its coordinate no matter.
        let level_map = level_maps.get(usize::from(s.map)).copied().unwrap_or(false);
        match (m.coords.get(usize::from(s.coord)), m.coords.get(usize::from(c.coord))) {
            (Some(a), Some(b)) => a.kind == b.kind && a.source == b.source && (a.matrix == b.matrix || level_map),
            _ => false,
        }
    };
    // A map read through another coordinate than the colour map's, made from the mesh's first coordinate (two rows, a
    // matrix or none): the first such coordinate is the program's other, and every stage reading through it is marked.
    let other_coord = |s: &super::model_ir::StageIr| -> bool {
        let Some(c) = colour_stage else { return false };
        if s.map == 0xFF || s.map == c.map || s.coord == 0xFF || s.coord == c.coord || s.coord > 7 || environment.contains(&s.map) || same_coord(s) {
            return false;
        }
        m.coords.get(usize::from(s.coord)).is_some_and(|a| a.source == 4 && a.kind == 1)
            && m.coords.get(usize::from(c.coord)).is_some_and(|b| b.source == 4 && b.kind == 1)
    };
    let other = stages.iter().find(|s| other_coord(s)).map(|s| s.coord);
    let other_own = other.is_some_and(|c| m.coords.get(usize::from(c)).is_some_and(|a| a.matrix == NONE));
    let rgba8 = |v: [f32; 4]| u32::from_le_bytes(v.map(|c| (c.clamp(0.0, 1.0) * 255.0).round() as u8));
    let half = |a: i16, b: i16| u32::from(a as u16) | u32::from(b as u16) << 16;
    let mut w: Vec<u32> = Vec::with_capacity(RTMT_PROGRAM_HEAD_BYTES / 4 + stages.len() * RTMT_STAGE_BYTES / 4);
    w.push(
        stages.len() as u32
            | u32::from(colour_slot) << 8
            | m.channel_count.min(2) << 16
            | if other_own { RTMT_PROGRAM_OTHER_OWN } else { 0 }
            | other.map_or(0, |c| u32::from(c) + 1) << RTMT_PROGRAM_OTHER_SHIFT
            | RTMT_PROGRAM_MARK << 24,
    );
    w.extend(m.swaps.iter().map(|t| u32::from_le_bytes(t.map(|c| c & 3))));
    for r in &m.registers[..3] {
        w.extend([half(r[0], r[1]), half(r[2], r[3])]);
    }
    w.extend(m.constants.iter().map(|k| u32::from_le_bytes(*k)));
    w.extend(m.material_color.iter().map(|c| u32::from_le_bytes(*c)));
    w.extend(m.ambient_color.iter().map(|c| u32::from_le_bytes(*c)));
    w.push((0..4).fold(0u32, |bits, k| {
        let c = &m.channels[k];
        let lit = c.enable != 0 && c.light_mask != 0;
        let attenuation = match c.attenuation {
            0 => 1,
            1 => 3,
            _ => 2,
        };
        let function = if lit { (u32::from(c.diffuse) & 3) | attenuation << 2 } else { 0 };
        bits | (u32::from(c.enable != 0)
            | u32::from(c.material_source != 0) << 1
            | u32::from(c.light_mask != 0) << 2
            | if c.ambient_source != 0 { RTMT_CHANNEL_AMBIENT_VERTEX } else { 0 })
            << (4 * k)
            | function << (16 + 4 * k)
    }));
    for n in 0..8u8 {
        let mean = if environment.contains(&n) {
            [0.0, 0.0, 0.0, 1.0]
        } else {
            means.get(usize::from(n)).copied().flatten().unwrap_or([0.5, 0.5, 0.5, 1.0])
        };
        w.push(rgba8(mean));
    }
    debug_assert_eq!(w.len() * 4, RTMT_PROGRAM_HEAD_BYTES);
    for s in stages {
        w.push(
            u32::from(s.map)
                | u32::from(s.channel) << 8
                | u32::from(s.raster_swap & 3) << 16
                | if same_coord(s) { RTMT_STAGE_SAME_COORD } else { 0 }
                | if other == Some(s.coord) && other_coord(s) { RTMT_STAGE_OTHER_COORD } else { 0 }
                | u32::from(s.texture_swap & 3) << 20
                | u32::from(s.color_constant) << 24,
        );
        w.push(u32::from_le_bytes(s.color_in));
        w.push(u32::from(s.color_op) | u32::from(s.color_bias & 15) << 8 | u32::from(s.color_scale & 3) << 12 | u32::from(s.color_clamp != 0) << 16 | u32::from(s.color_out & 3) << 20 | u32::from(s.alpha_constant) << 24);
        w.push(u32::from_le_bytes(s.alpha_in));
        w.push(u32::from(s.alpha_op) | u32::from(s.alpha_bias & 15) << 8 | u32::from(s.alpha_scale & 3) << 12 | u32::from(s.alpha_clamp != 0) << 16 | u32::from(s.alpha_out & 3) << 20);
    }
    w.iter().flat_map(|v| v.to_le_bytes()).collect()
}

/// Where the cook's material reports go (`nebula-import rt-census`): the classifier's audit (RT-SELF-AUDIT-RUBRIC: each
/// finished reading's model, material, class, roughness, metal, base colour and rule, and a painted reflection's row)
/// and the full census (each record as the renderer reads it). Nothing is written where none is set.
#[derive(Clone, Debug, Default)]
pub struct Reports {
    pub class_audit: Option<std::path::PathBuf>,
    pub census: Option<std::path::PathBuf>,
}

static REPORTS: std::sync::RwLock<Option<Reports>> = std::sync::RwLock::new(None);

/// Sets where the cook's material reports go for the cooks that follow (None: none written).
pub fn set_reports(reports: Option<Reports>) {
    *REPORTS.write().unwrap_or_else(std::sync::PoisonError::into_inner) = reports;
}

fn report_path(which: fn(&Reports) -> &Option<std::path::PathBuf>) -> Option<std::path::PathBuf> {
    REPORTS.read().unwrap_or_else(std::sync::PoisonError::into_inner).as_ref().and_then(|r| which(r).clone())
}

/// The reports' files, written a row at a time by the cook's threads.
static AUDIT_WRITING: std::sync::Mutex<()> = std::sync::Mutex::new(());

fn audit_row(stem: &str, name: &str, r: &Reading) {
    use std::io::Write;
    let Some(path) = report_path(|r| &r.class_audit) else { return };
    let _one = AUDIT_WRITING.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
        let _ = writeln!(
            file,
            "{stem}\t{name}\t{:?}\t{:.2}\t{:.2}\t{:.2} {:.2} {:.2}\t{}",
            r.class, r.roughness, r.metal, r.base[0], r.base[1], r.base[2], r.rule
        );
    }
}

/// The columns of the full census (Reports::census): a row a material record as the renderer reads it.
pub const CENSUS_HEAD: &str = "model\tmaterial\tclass\troughness\tmetal\tior\ttransmission\ttint keep\tbase\temission\tenvironment share\t\
lit\tblend\thidden\tlens\tdrawn sheen\tdrawn shadow\ttwin backface\tglow\tglow strength\tglow rule\tmetal kind\tthrough\twave scale\trule";

/// The full census's row of one record (Reports::census): what the record says, its hit flags read back into words,
/// its glow and the rule that chose its class. Nothing is written without it.
fn census_row(stem: &str, name: &str, r: &Reading, flags: [u8; 2], glow: [f32; 4], glow_rule: u8, measure: &Measure, paint: [f32; 3]) {
    use std::io::Write;
    let Some(path) = report_path(|r| &r.census) else { return };
    let _one = AUDIT_WRITING.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) else { return };
    let on = |f: u8, bit: u8| u8::from(f & bit != 0);
    let tint_keep = if r.tint_keep < 0.0 { "class".to_string() } else { format!("{:.2}", r.tint_keep) };
    let _ = writeln!(
        file,
        "{stem}\t{name}\t{}\t{:.2}\t{:.2}\t{:.2}\t{:.2}\t{tint_keep}\t{:.2} {:.2} {:.2}\t{:.2} {:.2} {:.2}\t{:.2}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{:.2} {:.2} {:.2}\t{}\t{}\t{}\t{:.2}\t{:.2}\t{}\t{:.2}\t{:.2}\t{}\t{:.2}\t{}",
        r.class.name(),
        r.roughness,
        r.metal,
        r.ior,
        r.transmission,
        r.base[0],
        r.base[1],
        r.base[2],
        r.emission[0],
        r.emission[1],
        r.emission[2],
        r.signals.environment_share,
        on(flags[0], HIT_LIT),
        r.signals.blend,
        on(flags[1], HIT2_HIDDEN),
        on(flags[1], HIT2_LENS),
        on(flags[0], HIT_DRAWN_SHEEN),
        on(flags[0], HIT_DRAWN_SHADOW),
        on(flags[1], HIT2_TWIN_BACKFACE),
        glow[0],
        glow[1],
        glow[2],
        glow[3],
        ["none", "row", "name", "class", "bloom"].get(usize::from(glow_rule)).unwrap_or(&"?"),
        r.metal_kind,
        r.through,
        r.wave_scale,
        r.rule,
        r.thickness,
        measure.thickness(),
        u8::from(measure.closed),
        r.body,
        format!("{:.3} {:.3} {:.3}", paint[0], paint[1], paint[2])
    );
}

/// The class audit's row of a material with a painted reflection (Reports::class_audit, after its class row): whether
/// its colour is the record's alone and why, its colour map's mean luminance, the reflection's share, and its coordinate.
fn audit_environment(stem: &str, name: &str, r: &Reading, read_base: [f32; 3], colour_mean: Option<[f32; 4]>, env: [u8; 2], added: bool) {
    use std::io::Write;
    let Some(path) = report_path(|r| &r.class_audit) else { return };
    let _one = AUDIT_WRITING.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    let luma = colour_mean.map_or(-1.0, |m| 0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]);
    if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
        let _ = writeln!(
            file,
            "{stem}\t{name}\tpainted reflection\talone {}\ttint {}\tcolour map {luma:.3}\tshare {:.2}\tcoordinate {} space {}\tadded {added}",
            base_alone(r, read_base, colour_mean),
            r.base == r.signals.environment_tint,
            r.signals.environment_share,
            env[0],
            env[1]
        );
    }
}

/// Whether a finished reading's colour is its record's alone (HIT_BASE_ALONE), with a painted reflection and a colour
/// other than its stages give (`read_base`): a rule gave it the reflection's tint over a dark base (hit_record.rs: a
/// metal, or a gloss not of a metal's hue), or it is a metal (its kind's or a review's colour) whose colour map is
/// dark (`colour_mean`, its map's mean: the base the reflection covers; Space Junk's chrome bands, black under it). A
/// review's coat in its painted reflection's hue (hit_record::coat_in_its_sheen: a gloss of metal kind art) over a dark
/// map is its colour alone as a metal's is: a Koopa shell's coat, not its dark base under it.
pub fn base_alone(r: &Reading, read_base: [f32; 3], colour_mean: Option<[f32; 4]>) -> bool {
    let dark_map = colour_mean.is_some_and(|m| 0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2] < DARK_MAP);
    let coat = r.class == Class::Gloss && r.metal_kind == 255 && r.rule == hit_record::REVIEW_RULE;
    r.signals.environment
        && r.base != read_base
        && (r.base == r.signals.environment_tint || ((r.class == Class::Metal || coat) && dark_map))
}

/// A colour map darker than this (its mean's luminance, 0 to 1) is a dark base, not a metal's colour.
const DARK_MAP: f32 = 0.2;

/// The mean of the map a material's first colour stage reads (program's colour slot); None where none is read or known.
fn colour_map_mean(ir: &ModelIr, m: &MaterialIr) -> Option<[f32; 4]> {
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    let slot = m.stages[..count].iter().find(|s| s.map != 0xFF && s.color_in.contains(&8))?.map;
    map_means(ir, m).get(usize::from(slot)).copied().flatten()
}

/// Record flags 2 of a finished reading (HIT2_PAINTED_LIT, HIT2_TWIN_BACKFACE, HIT2_LENS, HIT2_HIDDEN, HIT2_COLOUR_UNLIT,
/// HIT2_RASTER, HIT2_ENV_BY_VERTEX, HIT2_HOT_HUE). A review's painted row of kind art is never painted and lit: it
/// shows itself (its art as the game draws it: an inside lit by its paint, Good Egg's capsule). `unpainted`: painted light is taken out of its art on some mesh
/// (model_write::unpainted).
pub fn flags2(m: &MaterialIr, r: &Reading, unpainted: bool) -> u8 {
    let shows_art = painted_as_art(r);
    let painted_lit = r.class == Class::Painted && !shows_art && (super::debake::debakes(m) || unpainted);
    (if painted_lit { HIT2_PAINTED_LIT } else { 0 })
        | (if r.twin_backface { HIT2_TWIN_BACKFACE } else { 0 })
        | (if r.traced_lens { HIT2_LENS } else { 0 })
        | (if r.traced_hidden { HIT2_HIDDEN } else { 0 })
        | (if hit_record::colour_unlit(m) { HIT2_COLOUR_UNLIT } else { 0 })
        | (if r.traced_raster { HIT2_RASTER } else { 0 })
        | (if r.signals.environment && r.signals.environment_by_vertex && r.env_map != 0xFF { HIT2_ENV_BY_VERTEX } else { 0 })
        | (if r.hot_hue && r.class != Class::Emissive { HIT2_HOT_HUE } else { 0 })
}

/// A review's painted row of kind art (RtMaterials.tsv): it shows its art as the game draws it, never lit by the tracer.
pub fn painted_as_art(r: &Reading) -> bool {
    r.class == Class::Painted && r.metal_kind == 255 && r.rule == hit_record::REVIEW_RULE
}

/// The census's rule for a review row of kind program whose record keeps its colour program (rt_census.rs TIER_C_PROGRAM).
pub const PROGRAM_KEPT: &str = "the review: its colour program kept (rt_materials.tsv kind program)";
/// The same row where the cook has no program to keep (no colour stage): the census test refuses it.
pub const PROGRAM_NONE: &str = "the review asks its colour program kept, and it has none";

/// A review row of kind program (Reading::keep_program): its colour back to the one its stages give (`read_base`),
/// whatever a rule made it, so its record keeps the program (a base other than the read one has none). A review's colour
/// stands over it.
pub fn keep_program(read_base: [f32; 3], r: &mut Reading) {
    if r.keep_program && r.review_colour.is_none() {
        r.base = read_base;
    }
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
/// 104 f32 body   108 f32 shine   112 f32 tint_keep
/// 116 u8 env_coord (the coordinate env_map is read through, from 1; 0 none)   117 u8 env_space (ENV_*)
/// 118 u8 base_coord (bits 0-3: the coordinate the colour map is read through where it is the mesh's first, from 1; 0 where it is
///        another; bits 4-7: the coordinate that lays a light by the place, from 1, place_light.rs placed)   119 u8 warp (warp: the coordinate the colour map's warp map is read through, from 1,
///        bits 0-3, 0 no warp; its matrix, 1 to 3, bits 4-5; bit 6 RTMT_ENV_ADDED)
/// ```
fn record(r: &Reading, flags: [u8; 2], stages: usize, swaps: &[[u8; 4]; 4], glow: [f32; 4], glow_source: u8, stages_at: u32, coords: [u8; 4]) -> [u8; RTMT_BYTES] {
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
    let env_tint = hit_record::env_stage_tint(r);
    for v in glow.iter().chain(&env_tint) {
        f(&mut out, *v);
    }
    out.extend_from_slice(&[r.env_map, flags[1], wave_scale_byte(r.wave_scale), (r.through.clamp(0.0, 1.0) * 255.0).round() as u8]);
    for v in [r.body, r.shine, r.tint_keep] {
        f(&mut out, v);
    }
    out.extend_from_slice(&coords);
    out.try_into().expect("a record is RTMT_BYTES long")
}

/// A spot lamp's cone (rt_glow.tsv's spot cell, hit_record::glow_spot) in the high bits of the painted reflection's
/// coordinate bytes, which a lamp with no painted reflection (env_map 255) never uses: byte 117 bits 3-7 the outer
/// half-angle in RTMT_SPOT_STEP-degree steps (1 to 30; 0: not a spot), byte 116 bits 4-7 the inner half-angle as
/// fifteenths of the outer as packed (the runtime reads env_coord as byte 116 & 15 and env_space as byte 117 & 7).
/// Written only on a light (glow strength not 0) with no painted reflection.
pub const RTMT_SPOT_STEP: f32 = 3.0;
pub const RTMT_SPOT_OUTER_SHIFT: u32 = 3;
pub const RTMT_SPOT_INNER_SHIFT: u32 = 4;

/// The spot's bits as (byte 116's, byte 117's): see RTMT_SPOT_STEP.
pub fn spot_bits(inner: f32, outer: f32) -> (u8, u8) {
    let steps = (outer / RTMT_SPOT_STEP).round().clamp(1.0, 30.0);
    let share = (inner / (steps * RTMT_SPOT_STEP) * 15.0).round().clamp(1.0, 15.0);
    ((share as u8) << RTMT_SPOT_INNER_SHIFT, (steps as u8) << RTMT_SPOT_OUTER_SHIFT)
}

/// The half-angles (inner, outer, degrees) a record's bytes 116 and 117 give back; None: not a spot.
pub fn spot_of(byte116: u8, byte117: u8) -> Option<(f32, f32)> {
    let steps = byte117 >> RTMT_SPOT_OUTER_SHIFT;
    (steps != 0).then(|| {
        let outer = f32::from(steps) * RTMT_SPOT_STEP;
        (outer * f32::from(byte116 >> RTMT_SPOT_INNER_SHIFT) / 15.0, outer)
    })
}

/// What a painted reflection's coordinate reads (record byte 117, low two bits), as the raster's programs give it
/// (programs.rs coord_source): the normal in the eye's space, the model's own, or the world's.
pub const ENV_EYE: u8 = 0;
pub const ENV_OBJECT: u8 = 1;
pub const ENV_WORLD: u8 = 2;
/// Byte 117: a three-row coordinate, divided by its third row (programs.rs is_projective).
pub const ENV_PROJECTIVE: u8 = 1 << 2;

/// The coordinate the first stage that reads the painted reflection's map (`env_map`) reads it through, from 1, and
/// what that coordinate reads (ENV_*): the tracer turns the normal at a hit through the same matrix rows the draw
/// gives it (rt_glue.cpp, rt_reflect.hlsl environment_seen). [0, 0] where no stage reads it through the normal.
/// Whether a material's painted reflection (its env map, `env_map`) is added over the full base: the first stage that
/// reads that map's colour is a later stage (not the first: there it is the colour itself, as a coin's gold) that adds
/// (op 0) onto the stages before it (d = CPREV). The flip panels' faces (prev + K x map 1), Bonefin's bones
/// (prev + 2 lerp(ras, C1, map 1)): their share is the most the stage can add, not a weight that trades the base away.
pub fn env_added(m: &MaterialIr, env_map: u8) -> bool {
    const CPREV: u8 = 0;
    const TEXC: u8 = 8;
    const TEXA: u8 = 9;
    if env_map == 0xFF {
        return false;
    }
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    m.stages[..count]
        .iter()
        .enumerate()
        .find(|(_, s)| s.map == env_map && s.color_in[..3].iter().any(|&c| c == TEXC || c == TEXA))
        .is_some_and(|(i, s)| i > 0 && s.color_in[3] == CPREV && s.color_op == 0)
}

pub fn env_coordinate(m: &MaterialIr, env_map: u8) -> [u8; 2] {
    if env_map == 0xFF {
        return [0, 0];
    }
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    let Some(stage) = m.stages[..count].iter().find(|s| s.map == env_map) else { return [0, 0] };
    let Some(c) = m.coords.get(usize::from(stage.coord)) else { return [0, 0] };
    if c.source != 1 || c.kind == 10 || (2..=9).contains(&c.kind) || stage.coord == 0xFF {
        return [0, 0];
    }
    let mode = if c.matrix != NONE {
        m.matrices.iter().find(|x| u32::from(x.slot) == c.matrix).map_or(0, |x| x.info & 0x3f)
    } else {
        0
    };
    let space = if mode == 0 {
        ENV_OBJECT
    } else if super::programs::world_mode(mode) || m.on_billboard {
        ENV_WORLD
    } else {
        ENV_EYE
    };
    [stage.coord + 1, space | if c.kind == 0 { ENV_PROJECTIVE } else { 0 }]
}

/// The coordinate the colour map (the first stage that reads a map's colour, programs.rs describe's base_slot) is read
/// through, from 1, where it is the mesh's first coordinate (two rows: a scrolling fall's, a lava's flow, a stretched
/// tile): the tracer reads the map through the same rows the draw gives it (rt_glue.cpp rt_coordinates, rt_common.hlsli
/// rt_base_coordinate). One with no matrix in the file is among them: an animation gives it one as it plays (the toy
/// key's picture is four squares of colour, and the game slides it to the red one), and until then its rows are the
/// identity. 0 where it is no first coordinate of the mesh.
pub fn base_coordinate(m: &MaterialIr) -> u8 {
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    let Some(stage) = m.stages[..count].iter().find(|s| s.map != 0xFF && s.color_in.contains(&8)) else { return 0 };
    let Some(c) = m.coords.get(usize::from(stage.coord)) else { return 0 };
    if c.source != 4 || c.kind != 1 || stage.coord == 0xFF {
        return 0;
    }
    stage.coord + 1
}

/// The coordinate the game reads an `art=warp` material's bend map through, from 1, where it is the mesh's first
/// coordinate (as base_coordinate, which it falls back to).
pub(super) fn warp_picture_coordinate(m: &MaterialIr) -> u8 {
    let bend = m.warp_orders.first().map(|o| o[0]);
    match bend.and_then(|c| m.coords.get(usize::from(c)).map(|at| (c, at))) {
        Some((c, at)) if at.source == 4 && at.kind == 1 => c + 1,
        _ => base_coordinate(m),
    }
}

/// The warp of the colour map's stage (GX's indirect stage, programs.rs: Honeyhive's and the beach's falls, their fine
/// streaks the Fall map moved by WaterIndirect's offsets): the record's byte 119, the coordinate its warp map is read
/// through (from 1) with its matrix's number (1 to 3) in bits 4-5, and
/// the block the tracer moves the colour map's coordinate by (rt_common.hlsli rt_warp_coordinate), RTMT_WARP_BYTES:
/// ```text
///   0 the warp map (0-7) | the warp coordinate's scale down, log2: s << 8, t << 12 | the offsets' bias (s t u: 128
///     off each, bits 16-18) | RTMT_WARP_OWN_COORD
///   1-3 the matrix's first row, 4-6 its second (f32): the offsets (the map's alpha, blue and green, 0 to 255, less
///     their bias) to texels of the colour map    7 0
/// ```
/// None where its stage has no warp, or one of the forms the game draws with none of its materials (programs.rs
/// refuses them: bump offsets, a wrapped coordinate, one added to the stage before, the matrices made from the
/// coordinate), or one whose maps or coordinates are not read from the mesh's first coordinate.
pub fn warp(m: &MaterialIr, count: usize) -> Option<(u8, [u32; 8])> {
    if !m.has_indirect || m.warp_orders.is_empty() {
        return None;
    }
    let stages = &m.stages[..count.min(m.stages.len())];
    let stage = stages.iter().find(|s| s.map != 0xFF && s.color_in.contains(&8))?;
    let w = &stage.warp;
    let (ind_stage, format, bias, matrix, wrap_s, wrap_t, add_prev, ind_alpha) = (w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[8]);
    if format != 0 || wrap_s != 0 || wrap_t != 0 || add_prev != 0 || ind_alpha != 0 || !(1..=3).contains(&matrix) {
        return None;
    }
    let order = m.warp_orders.get(usize::from(ind_stage))?;
    let (coord, map, scale_s, scale_t) = (order[0], order[1], order[2], order[3]);
    let rows = m.warps.get(usize::from(matrix - 1))?.rows;
    let (c, colour) = (m.coords.get(usize::from(coord))?, m.coords.get(usize::from(stage.coord))?);
    if map > 7 || map == stage.map || scale_s > 15 || scale_t > 15 || c.source != 4 || c.kind != 1 || colour.source != 4
        || hit_record::environment_maps(m).contains(&map)
        || rows.iter().flatten().any(|v| !v.is_finite())
    {
        return None;
    }
    let mut block = [0u32; 8];
    block[0] = u32::from(map)
        | u32::from(scale_s) << 8
        | u32::from(scale_t) << 12
        | u32::from(bias & 7) << 16
        | if c.matrix == NONE { RTMT_WARP_OWN_COORD } else { 0 };
    for (k, v) in rows.iter().flatten().enumerate() {
        block[1 + k] = v.to_bits();
    }
    Some((coord + 1 | matrix << 4, block))
}

/// Each material's mean vertex colour over its meshes (0xRRGGBBAA): the paint the census reads (hit_record::paint_colour);
/// with none, the stand-in 0.5.
pub fn vertex_means(ir: &ModelIr, meshes: &[MeshStreams]) -> Vec<[f32; 3]> {
    let mut sums = vec![([0.0f64; 3], 0usize); ir.materials.len()];
    for (shape, streams) in ir.shapes.iter().zip(meshes) {
        let Some((sum, n)) = sums.get_mut(shape.material as usize) else { continue };
        for &c in &streams.colors {
            for (k, shift) in [24u32, 16, 8].into_iter().enumerate() {
                sum[k] += f64::from((c >> shift) & 255) / 255.0;
            }
            *n += 1;
        }
    }
    sums.into_iter().map(|(sum, n)| if n > 0 { sum.map(|v| (v / n as f64) as f32) } else { [0.5; 3] }).collect()
}

/// The material as the tracer reads it: a review's kept sprite (hit_record::sprite_kept) with its highlight sprites as its
/// painted reflection (its program's means, its coordinate, its flags all from that reading), any other as it is.
pub fn as_traced<'a>(ir: &ModelIr, stem: &str, material: usize, m: &'a MaterialIr) -> std::borrow::Cow<'a, MaterialIr> {
    if !m.highlight_maps.is_empty() && ir.pbr.get(material).is_none() && hit_record::sprite_kept(stem, &m.name) {
        std::borrow::Cow::Owned(hit_record::sprite_as_reflection(m))
    } else {
        std::borrow::Cow::Borrowed(m)
    }
}

/// A material's whole reading (`m`: as_traced's), and the colour its stages give as read (a rule or a review that gives
/// another keeps its own: no program). Both writers of a material's numbers take it, the tracer's record (rtmt) and the
/// surface record (pbr_pack.rs): what is decided of a surface is read once, one way.
pub fn reading_of(ir: &ModelIr, stem: &str, material: usize, table: Option<&hit_record::OfTable>, m: &MaterialIr, thickness: f32, vertex: [f32; 3]) -> (Reading, [f32; 3]) {
    // A glTF material says its numbers itself; the game's are read from their stages.
    let mut r = match ir.pbr.get(material) {
        Some(p) => hit_record::pbr_reading(p, &pbr_means(ir, m, p)),
        None => hit_record::read(m),
    };
    let read_base = r.base;
    // A hand-written shader's `ray` rows (materials.md 3.4 layer 3) in place of what its factors say.
    if m.surface.is_some() {
        hit_record::apply_ray_rows(&mut r, &m.ray);
    }
    finish_reading(ir, stem, material, table, thickness, vertex, &mut r);
    (r, read_base)
}

/// The Observatory before its light is back: its models (marked `fades`, rt_marks.tsv) add a register less one half to
/// their paint, and the game winds the register down, to black at nothing (the flower beds, the tiled domes, the walls).
/// The hits run no program of theirs; their record follows the register (rtmt), so a locked part is black in the picture and in
/// every mirror, and has its paint as the file holds it once the game lights it.
pub fn restoration_fade(stem: &str, m: &MaterialIr) -> bool {
    let stages = m.stages.iter().take(m.pixel_stage_count as usize);
    super::rt_marks::model(stem).has(super::rt_marks::FADES) && stages.into_iter().any(|s| matches!(s.color_in[3], 2 | 4 | 6) && s.color_op == 0 && s.color_bias == 2)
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
    let vertex_means = vertex_means(ir, meshes);
    let tables = table_surfaces(ir, stem);
    let sheens = if ir.pbr.is_empty() { hit_record::sheen_roles_kept(ir, stem) } else { Vec::new() };
    let mut records = Vec::with_capacity(ir.materials.len() * RTMT_BYTES);
    let mut stages: Vec<u8> = Vec::new();
    let after_records = at as usize + ir.materials.len() * RTMT_BYTES;
    for (i, m) in ir.materials.iter().enumerate() {
        let m = as_traced(ir, stem, i, m);
        let m: &MaterialIr = &m;
        let count = if ir.pbr.get(i).is_some() { 0 } else { (m.pixel_stage_count as usize).min(m.stages.len()) };
        let vertex = vertex_means[i];
        let (mut r, read_base) = reading_of(ir, stem, i, tables[i].as_ref(), m, measures[i].thickness(), vertex);
        // A gem is as thick as its own solid, or an open sheet's wall (rt_census::gem_thickness).
        if super::rt_census::is_gem(r.class == Class::Glass, r.ior) {
            r.thickness = super::rt_census::gem_thickness(measures[i].thickness(), measures[i].closed);
        }
        // The paint the census writes (column 29), as the law in finish_reading read it.
        let means = map_means(ir, m);
        let paint = hit_record::paint_colour(m, &|n| means.get(usize::from(n)).copied().flatten(), vertex);
        keep_program(read_base, &mut r);
        // A vertex colour its `ray` calls albedo holds no painted light: no environment share of it.
        if m.ray.vertex_albedo() {
            r.signals.environment_share = 0.0;
        }
        // A live pane (rt_census.rs LIVE_PANES) transmits fully: its reflection is the traced Fresnel mirror, so no share of
        // its program's painted sphere map. At 0.50 the reflections pass laid half that map over the sky it shows, a grey
        // veil over the stars at 3.5x the PT (RTAAA-055, lk-dome-window).
        if super::rt_census::LIVE_PANES.iter().any(|(s, n)| s.eq_ignore_ascii_case(stem) && *n == m.name) {
            r.signals.environment_share = 0.0;
        }
        let colour_mean = colour_map_mean(ir, m);
        if r.signals.environment {
            audit_environment(stem, &m.name, &r, read_base, colour_mean, env_coordinate(m, r.env_map), env_added(m, r.env_map));
        }
        let s = &r.signals;
        let bit = |on: bool, flag: u8| if on { flag } else { 0 };
        let flags = bit(s.lit, HIT_LIT)
            | bit(s.two_sided, HIT_TWO_SIDED)
            | bit(s.alpha_test, HIT_ALPHA_TEST)
            | bit(s.vertex_colour, HIT_VERTEX_COLOUR)
            | bit(s.environment, HIT_ENVIRONMENT)
            | bit(base_alone(&r, read_base, colour_mean), HIT_BASE_ALONE)
            | bit(hit_record::drawn_shadow(stem, &m.name, r.class), HIT_DRAWN_SHADOW)
            | bit(matches!(sheens.get(i), Some(hit_record::SheenRole::Sheen { body: Some(_) })), HIT_DRAWN_SHEEN);
        // A `ray` glow in place of the cook's.
        let (glow, rule) = match m.ray.glow.as_ref() {
            Some(g) => (hit_record::ray_glow(&r, g), hit_record::GLOW_NONE),
            None => hit_record::glow_with_rule(stem, &m.name, &r),
        };
        // A layer the tracer leaves out (a painted sheen or highlight shell, a black hole's core) is no light: its
        // brightness was paint over the body the tracer draws (crystalbox HiLightMat, the pull-star bubble's halo).
        let (glow, rule) = if r.traced_hidden || r.traced_lens || r.traced_raster { ([0.0; 4], hit_record::GLOW_NONE) } else { (glow, rule) };
        // Its colour program (program), where the colour is its stages' as read, and no restoration fade.
        let count = if r.base == read_base && !restoration_fade(stem, m) { count } else { 0 };
        if r.keep_program && r.review_colour.is_none() {
            r.rule = if count != 0 { PROGRAM_KEPT } else { PROGRAM_NONE };
        }
        // Another colour's program goes along for what the game changes in play (RTMT_PROGRAM_RECORD_ONLY). So does a restoration
        // fade's: the Observatory's locked parts are black until the game gives them their light.
        let held = if count == 0 && ir.pbr.get(i).is_none() { (m.pixel_stage_count as usize).min(m.stages.len()) } else { count };
        let stages_at = if held == 0 { 0 } else { (after_records + stages.len()) as u32 };
        // Its warp (warp), after its stages: only with a program, which says where the block is.
        let warped = if count != 0 { warp(m, count) } else { None };
        if held != 0 {
            let mut bytes = program(m, held, &map_means(ir, m), &level_maps(ir, m));
            if count == 0 {
                let head = u32::from_le_bytes(bytes[..4].try_into().unwrap()) | RTMT_PROGRAM_RECORD_ONLY;
                bytes[..4].copy_from_slice(&head.to_le_bytes());
            }
            let head = u32::from_le_bytes(bytes[..4].try_into().unwrap());
            if head >> RTMT_PROGRAM_OTHER_SHIFT & 15 == 0 && super::rt_marks::model(stem).has(super::rt_marks::FADES) {
                bytes[..4].copy_from_slice(&(head | RTMT_PROGRAM_DIMS).to_le_bytes());
            }
            stages.extend_from_slice(&bytes);
        }
        if let Some((_, block)) = &warped {
            stages.extend(block.iter().flat_map(|v| v.to_le_bytes()));
        }
        let env = env_coordinate(m, r.env_map);
        let added = if env_added(m, r.env_map) { RTMT_ENV_ADDED } else { 0 };
        // A bend map that stands for the picture (art=warp) is read where the game reads it, not where it reads the
        // colour: through the colour's rows Melty Molten's rock was smeared (2 by 1.36 for the bend's 2 by 2).
        let bent = tables.get(i).and_then(Option::as_ref).is_some_and(|t| t.art_warp);
        let base = if bent { warp_picture_coordinate(m) } else { base_coordinate(m) };
        let by_place = super::place_light::placed(m).map_or(0, |(_, coord)| coord + 1);
        let mut coords = [env[0], env[1], base | by_place << 4, warped.map_or(0, |(c, _)| c) | added];
        // A spot lamp's cone (RTMT_SPOT_STEP), in the painted reflection's bytes a lamp with none never reads.
        if glow[3] != 0.0 && r.env_map == 0xFF {
            if let Some((inner, outer)) = hit_record::glow_spot(stem, &m.name) {
                let (low, high) = spot_bits(inner, outer);
                coords[0] |= low;
                coords[1] |= high;
            }
        }
        // A painted surface that is solid and gives no light takes the stage's light like any other (a butterfly, an
        // eye, a tree of sweets): it showed the game's flat picture, and no lamp or shadow reached it.
        let solid = r.signals.blend == 0 && glow[3] == 0.0 && r.emission == [0.0; 3];
        let flags = [flags, flags2(m, &r, ir.pbr.is_empty() && (solid || super::model_write::unpainted(ir, stem, i)))];
        census_row(stem, &m.name, &r, flags, glow, rule, &measures[i], paint);
        records.extend_from_slice(&record(&r, flags, held, &m.swaps, glow, r.glow_source | rule << 5, stages_at, coords));
    }
    records.extend_from_slice(&stages);
    Some(records)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cook::model_ir::StageIr;

    /// A material whose stage 0 is `first` and stage 1 reads map 1 with colour inputs `env` (the painted reflection).
    fn with_env(first: [u8; 4], env: [u8; 4], op: u8) -> MaterialIr {
        let mut m = white("env");
        m.pixel_stage_count = 2;
        m.stages[0].color_in = first;
        m.stages.push(StageIr { coord: 1, map: 1, channel: 0, color_in: env, color_op: op, alpha_in: [7, 7, 7, 0], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        m
    }

    #[test]
    fn an_added_painted_reflection_is_marked_and_a_first_or_mixed_one_is_not() {
        // The flip panels' face: prev + K x map 1.
        let panel = with_env([14, 2, 10, 15], [15, 14, 8, 0], 0);
        assert!(env_added(&panel, 1));
        // The bones' stage 2: prev + lerp(ras, C1, map 1).
        assert!(env_added(&with_env([14, 2, 10, 15], [10, 4, 8, 0], 0), 1));
        // Subtracted, or mixed with prev by the map (lerp(prev, C1, map), d zero): not added.
        assert!(!env_added(&with_env([14, 2, 10, 15], [15, 14, 8, 0], 1), 1));
        assert!(!env_added(&with_env([14, 2, 10, 15], [0, 4, 8, 15], 0), 1));
        // No env map, or another map named.
        assert!(!env_added(&panel, 0xFF));
        assert!(!env_added(&panel, 0));
        // The gold coin: its first stage is the env map's (lerp(ras, map, map) + ras), the colour itself.
        let mut coin = white("coin");
        coin.stages[0] = StageIr { coord: 0, map: 0, channel: 0, color_in: [10, 8, 8, 10], alpha_in: [7, 7, 7, 0], color_clamp: 1, alpha_clamp: 1, ..Default::default() };
        assert!(!env_added(&coin, 0));
    }

    #[test]
    fn an_added_painted_reflection_sets_bit_6_of_byte_119_beside_the_warp() {
        let r = hit_record::read(&white("r"));
        let coords = [2, 1, 0, 3 | 1 << 4 | RTMT_ENV_ADDED];
        let out = record(&r, [0, 0], 0, &[[0, 1, 2, 3]; 4], [0.0; 4], 0, 0, coords);
        assert_eq!(out[119] & 15, 3, "the warp's coordinate kept");
        assert_eq!(out[119] >> 4 & 3, 1, "the warp's matrix kept");
        assert_eq!(out[119] & RTMT_ENV_ADDED, RTMT_ENV_ADDED);
        assert_eq!(out[116..118], [2, 1]);
    }

    /// An unlit material of a plain white colour, opaque.
    fn white(name: &str) -> MaterialIr {
        let mut m = MaterialIr { name: name.into(), channel_count: 1, pixel_stage_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        m.stages.push(StageIr { coord: 0xFF, map: 0xFF, channel: 0, color_in: [15, 15, 15, 10], alpha_in: [7, 7, 7, 5], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        m.material_color = [[255; 4]; 2];
        m.swaps = [[0, 1, 2, 3]; 4];
        m
    }

    /// A fall's colour stage warped by its warp map (Honeyhive's FallMat: Fall through coordinate 0, WaterIndirect
    /// through coordinate 1, matrix 1 of 0.25, the offsets' three biases): byte 119's coordinate and matrix, and the
    /// block the tracer moves the colour map's coordinate by; bump offsets or a warp added to the stage before give none.
    #[test]
    fn a_warped_colour_stage_gives_its_warp_block() {
        use super::super::model_ir::{CoordIr, WarpIr};
        let mut m = white("FallMat");
        m.has_indirect = true;
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: 0 }, CoordIr { kind: 1, source: 4, matrix: 1 }];
        m.textures = vec![0, 1];
        m.stages[0].coord = 0;
        m.stages[0].map = 0;
        m.stages[0].color_in = [2, 14, 8, 10];
        m.stages[0].warp = [0, 0, 7, 1, 0, 0, 0, 0, 0];
        m.warp_orders = vec![[1, 1, 0, 0]];
        m.warps = vec![WarpIr { rows: [[0.25, 0.0, 0.0], [0.0, 0.25, 0.0]] }];
        let (coord, block) = warp(&m, 1).expect("a warp");
        assert_eq!(coord, 2 | 1 << 4, "coordinate 1 from 1, matrix 1");
        assert_eq!(block[0], 1 | 7 << 16, "map 1, no scale, the three biases");
        assert_eq!((f32::from_bits(block[1]), f32::from_bits(block[5])), (0.25, 0.25));
        m.coords[1].matrix = NONE;
        assert_eq!(warp(&m, 1).map(|(_, b)| b[0] & RTMT_WARP_OWN_COORD), Some(RTMT_WARP_OWN_COORD), "the mesh's own coordinate");
        m.stages[0].warp[1] = 1;
        assert!(warp(&m, 1).is_none(), "bump offsets");
        m.stages[0].warp[1] = 0;
        m.stages[0].warp[6] = 1;
        assert!(warp(&m, 1).is_none(), "added to the stage before");
        m.stages[0].warp = [0; 9];
        assert!(warp(&m, 1).is_none(), "no warp");
    }

    /// A colour program holds what the hit's stages read besides the map and the vertex, as rt_common.hlsli
    /// rt_program_colour reads it: the Dusty Dune quicksand's two stages (C1 x (map x vertex + C2)), its registers,
    /// its vertex colour channel, map 0's mean, a map it has not as mid grey.
    /// Bonefin's bones (BoneA_v, cook dump 12-10): COLOR0 lit, its material and its ambient from the vertex colour,
    /// ALPHA0 lit from registers: bit 3 of COLOR0's four set, ALPHA0's clear.
    #[test]
    fn a_channel_whose_ambient_is_the_vertex_colour_says_so() {
        use super::super::model_ir::ChannelIr;
        let mut m = white("BoneA_v");
        m.channels[0] = ChannelIr { enable: 1, material_source: 1, ambient_source: 1, light_mask: 3, diffuse: 2, attenuation: 1 };
        m.channels[1] = ChannelIr { enable: 1, material_source: 0, ambient_source: 0, light_mask: 4, diffuse: 2, attenuation: 1 };
        let w19 = |m: &MaterialIr| {
            let bytes = program(m, 1, &[], &[]);
            u32::from_le_bytes(bytes[19 * 4..20 * 4].try_into().unwrap())
        };
        let bones = w19(&m);
        assert_eq!(bones & 15, 1 | 2 | 4 | RTMT_CHANNEL_AMBIENT_VERTEX, "COLOR0 on, from the vertex, lit, its ambient the vertex's");
        assert_eq!(bones >> 4 & 15, 1 | 4, "ALPHA0 on, lit, from registers");
        m.channels[0].ambient_source = 0;
        assert_eq!(w19(&m) & RTMT_CHANNEL_AMBIENT_VERTEX, 0, "a register ambient unmarked");
    }

    #[test]
    fn a_colour_program_holds_its_stages_and_what_they_read() {
        let mut m = white("DeathSand_v");
        m.pixel_stage_count = 2;
        m.channels[0].material_source = 1;
        m.channels[1] = super::super::model_ir::ChannelIr { enable: 1, material_source: 1, light_mask: 4, ..Default::default() };
        m.registers = [[255, 255, 255, 4], [230, 198, 76, 255], [89, 89, 8, 255], [0, 0, 0, 0]];
        m.registers[0][0] = -3;
        m.constants[0] = [0, 0, 0, 196];
        m.stages[0] = StageIr { coord: 0, map: 0, channel: 4, color_in: [15, 8, 10, 6], alpha_in: [6, 7, 5, 7], color_clamp: 1, alpha_clamp: 1, raster_swap: 1, alpha_constant: 0x1C, ..Default::default() };
        m.stages.push(StageIr { coord: 0xFF, map: 0xFF, channel: 4, color_in: [15, 4, 0, 1], alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, color_constant: 0x1F, color_out: 2, alpha_out: 3, ..Default::default() });
        m.swaps[1] = [0, 0, 0, 1];
        let bytes = program(&m, 2, &[Some([0.75, 0.48, 0.0, 1.0])], &[]);
        assert_eq!(bytes.len(), RTMT_PROGRAM_HEAD_BYTES + 2 * RTMT_STAGE_BYTES);
        let w = |i: usize| u32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap());
        assert_eq!(w(0), 2 | 0 << 8 | 1 << 16 | RTMT_PROGRAM_MARK << 24, "two stages, map 0 sampled, one colour channel, the mark");
        assert_eq!(w(2), u32::from_le_bytes([0, 0, 0, 1]), "channel order 1");
        assert_eq!((w(5) & 0xFFFF) as u16 as i16, -3, "a register's signed channel");
        assert_eq!(w(5) >> 16, 255);
        assert_eq!((w(7), w(8)), (230 | 198 << 16, 76 | 255 << 16), "C1");
        assert_eq!(w(11), u32::from_le_bytes([0, 0, 0, 196]), "constant 0");
        assert_eq!(w(19) & 0xFF, 2 | (1 | 2 | 4) << 4, "COLOR0 from the vertex, off; ALPHA0 on, from the vertex, lit");
        assert_eq!(w(19) & (RTMT_CHANNEL_AMBIENT_VERTEX | RTMT_CHANNEL_AMBIENT_VERTEX << 4), 0, "both ambients the register's");
        assert_eq!(w(20), u32::from_le_bytes([191, 122, 0, 255]), "map 0's mean");
        assert_eq!(w(21), u32::from_le_bytes([128, 128, 128, 255]), "a map it has not: mid grey");
        let stage = |n: usize, k: usize| w(28 + n * 5 + k);
        assert_eq!(stage(0, 0), 0 | 4 << 8 | 1 << 16);
        assert_eq!(stage(0, 1), u32::from_le_bytes([15, 8, 10, 6]));
        assert_eq!(stage(0, 2), 1 << 16 | 0x1C << 24, "clamped, alpha constant K0_A");
        assert_eq!(stage(1, 0), 0xFF | 4 << 8 | 0x1F << 24, "no map, colour constant K3_A");
        assert_eq!(stage(1, 2) >> 20 & 3, 2, "colour out C1");
        assert_eq!(stage(1, 4) >> 20 & 3, 3, "alpha out A2");
        // Its record points at it, after the records.
        let ir = ModelIr { materials: vec![m.clone()], ..Default::default() };
        let section = rtmt(&ir, "testmodel", &[], 1000).unwrap();
        let at = u32::from_le_bytes(section[48..52].try_into().unwrap());
        assert_eq!((section[1], at), (2, 1000 + RTMT_BYTES as u32));
        assert_eq!(section[RTMT_BYTES..], program(&m, 2, &[], &[])[..], "the model has no maps: mid grey");
        assert_eq!(stage(0, 0) & RTMT_STAGE_SAME_COORD, 0, "the colour map itself is the hit's sample, not marked");
    }

    /// A stage that reads another map through the colour map's coordinate (the same one, or one made the same way) is
    /// marked RTMT_STAGE_SAME_COORD, so the hit samples that map at its point; a map through another coordinate, or an
    /// environment map (read through the normal), keeps its mean.
    #[test]
    fn a_map_through_the_colour_maps_coordinate_is_marked() {
        use super::super::model_ir::{CoordIr, StageIr};
        let mut m = white("Face0");
        let tex0 = CoordIr { kind: 1, source: 4, matrix: NONE };
        m.coords = vec![tex0, tex0, CoordIr { kind: 1, source: 5, matrix: NONE }, CoordIr { kind: 1, source: 1, matrix: 0 }];
        let reads = |coord: u8, map: u8| StageIr { coord, map, color_in: [15, 15, 15, 8], alpha_in: [7, 7, 7, 7], ..Default::default() };
        m.stages = vec![reads(0, 0), reads(0, 1), reads(1, 2), reads(2, 3), reads(3, 4)];
        m.pixel_stage_count = 5;
        let bytes = program(&m, 5, &[], &[]);
        let w = |i: usize| u32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap());
        let marked = |n: usize| w(28 + n * 5) & RTMT_STAGE_SAME_COORD != 0;
        assert!(!marked(0), "the colour map: the hit's own sample");
        assert!(marked(1), "another map through the same coordinate");
        assert!(marked(2), "another map through a coordinate made the same way");
        assert!(!marked(3), "a map through another coordinate keeps its mean");
        assert!(!marked(4), "an environment map keeps its own path");
        assert_eq!(w(28 + 5) & 0xFF, 1, "the mark leaves the map's number");
    }

    /// The Observatory's fade (a picture times the corner colour plus C0 less one half) is known by its form; a stage
    /// that adds no register less one half, and the same form on a model elsewhere, keep their programs.
    #[test]
    fn the_observatorys_restoration_fade_is_known_by_its_form() {
        use super::super::model_ir::StageIr;
        let mut m = white("yellowflower_v");
        m.stages = vec![StageIr { color_in: [15, 8, 10, 2], color_bias: 2, ..Default::default() }];
        m.pixel_stage_count = 1;
        assert!(restoration_fade("astrochildroom", &m));
        assert!(!restoration_fade("honeyqueenplanet", &m), "a model without the mark: a live register is the game's own colour");
        // Its record keeps its stages (RTMT_PROGRAM_RECORD_ONLY): by the register the part is black until the game lights it.
        let along = |m: &MaterialIr| {
            let r = rtmt(&ModelIr { materials: vec![m.clone()], ..Default::default() }, "astrochildroom", &[], 0).unwrap();
            u32::from_le_bytes(r[48..52].try_into().unwrap()) != 0
        };
        assert!(along(&m), "a locked part would show its colours before its Grand Star");
        let dims = |stem: &str| {
            let r = rtmt(&ModelIr { materials: vec![m.clone()], ..Default::default() }, stem, &[], 0).unwrap();
            let at = u32::from_le_bytes(r[48..52].try_into().unwrap()) as usize;
            u32::from_le_bytes(r[at..at + 4].try_into().unwrap()) & RTMT_PROGRAM_DIMS != 0
        };
        assert!(dims("astrochildroom"), "its mirror would stay whole in the dark");
        assert!(!dims("honeyqueenplanet"), "a model without the mark keeps its coat as it is");
        m.stages[0].color_bias = 0;
        assert!(!restoration_fade("astrochildroom", &m), "no half taken off: not the fade");
        assert!(along(&m), "a colour that is no fade keeps its program");
    }

    /// A level map (one value a level: CxSeaMat's TransparencyMM) read through a coordinate of the same source by
    /// another matrix is marked, so the hit reads its level at its footprint; another map through that coordinate
    /// keeps its mean, and a level map through another source too.
    #[test]
    fn a_level_map_through_a_coordinate_of_the_same_source_is_marked() {
        use super::super::model_ir::{CoordIr, StageIr};
        let mut m = white("CxSeaMat");
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: 0 }, CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 1, source: 5, matrix: NONE }];
        let reads = |coord: u8, map: u8| StageIr { coord, map, color_in: [15, 15, 15, 8], alpha_in: [7, 7, 7, 4], ..Default::default() };
        m.stages = vec![reads(0, 0), reads(1, 1), reads(1, 2), reads(2, 1)];
        m.pixel_stage_count = 4;
        let bytes = program(&m, 4, &[], &[false, true, false]);
        let w = |i: usize| u32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap());
        let marked = |n: usize| w(28 + n * 5) & RTMT_STAGE_SAME_COORD != 0;
        assert!(marked(1), "a level map through the same source by another matrix");
        assert!(!marked(2), "another map through that coordinate keeps its mean");
        assert!(!marked(3), "a level map through another source keeps its mean");
    }

    /// A map read through another coordinate of the mesh's first (two rows, by another matrix or none) is marked
    /// RTMT_STAGE_OTHER_COORD and the head names that coordinate, so the hit reads it there (Reverse's fall: map 1's
    /// alpha through coordinate 1); the first such coordinate is the program's one, a map through a third coordinate,
    /// another source or the colour map's own coordinate is not marked.
    #[test]
    fn a_map_through_another_coordinate_of_the_first_source_is_marked() {
        use super::super::model_ir::{CoordIr, StageIr};
        let mut m = white("FallMat_v_x");
        m.coords = vec![
            CoordIr { kind: 1, source: 4, matrix: 0 },
            CoordIr { kind: 1, source: 4, matrix: 1 },
            CoordIr { kind: 1, source: 5, matrix: NONE },
            CoordIr { kind: 1, source: 4, matrix: 2 },
        ];
        let reads = |coord: u8, map: u8| StageIr { coord, map, color_in: [15, 15, 15, 8], alpha_in: [7, 7, 7, 4], ..Default::default() };
        m.stages = vec![reads(0, 0), reads(1, 1), reads(2, 2), reads(3, 3), reads(1, 4)];
        m.pixel_stage_count = 5;
        let bytes = program(&m, 5, &[], &[]);
        let w = |i: usize| u32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap());
        let other = |n: usize| w(28 + n * 5) & RTMT_STAGE_OTHER_COORD != 0;
        assert_eq!(w(0) >> RTMT_PROGRAM_OTHER_SHIFT & 15, 2, "the other coordinate, 1 from 1");
        assert_eq!(w(0) & RTMT_PROGRAM_OTHER_OWN, 0, "moved by a matrix");
        assert_eq!(w(0) >> 24, RTMT_PROGRAM_MARK, "the mark stands");
        assert!(!other(0), "the colour map: the hit's own sample");
        assert!(other(1) && other(4), "maps through coordinate 1");
        assert!(!other(2), "another source keeps its mean");
        assert!(!other(3), "a third coordinate keeps its mean");
        m.coords[1].matrix = NONE;
        let bytes = program(&m, 5, &[], &[]);
        let head = u32::from_le_bytes(bytes[0..4].try_into().unwrap());
        assert_eq!(head & RTMT_PROGRAM_OTHER_OWN, RTMT_PROGRAM_OTHER_OWN, "the mesh's first coordinate as it is");
        m.coords[1].source = 5;
        m.coords[3].source = 5;
        let bytes = program(&m, 5, &[], &[]);
        let head = u32::from_le_bytes(bytes[0..4].try_into().unwrap());
        assert_eq!(head >> RTMT_PROGRAM_OTHER_SHIFT & 15, 0, "none from the first source: none named");
    }

    /// One material's record (RTMT_BYTES) of the model `stem`.
    fn record_of(stem: &str, name: &str) -> Vec<u8> {
        let ir = ModelIr { materials: vec![white(name)], ..Default::default() };
        rtmt(&ir, stem, &[], 0).unwrap()[..RTMT_BYTES].to_vec()
    }

    /// A glow row's spot cell reaches the record in bytes 116 and 117's high bits (RTMT_SPOT_STEP), only on a light with no
    /// painted reflection: Captain Toad's headlamp (inner 20, outer 38) back as 20.8 and 39; a lamp of every way has none;
    /// a pack's row stands over the shipped one; a bad cell is refused.
    #[test]
    fn a_glow_rows_spot_is_in_the_record() {
        use super::super::pack_tables::{test_scope, Kind::Glow};
        assert_eq!(spot_bits(20.0, 38.0), (8 << RTMT_SPOT_INNER_SHIFT, 13 << RTMT_SPOT_OUTER_SHIFT));
        let lamp = record_of("kinopiogoodslight", "lambert27_v_x");
        assert_eq!(float(&lamp, 84), 450.0, "its light");
        let (inner, outer) = spot_of(lamp[116], lamp[117]).expect("a spot");
        assert!((outer - 39.0).abs() < 1e-4 && (inner - 20.8).abs() < 1e-4, "{inner} {outer}");
        assert_eq!((lamp[116] & 15, lamp[117] & 7), (0, 0), "its painted reflection's coordinate untouched");
        assert_eq!(spot_of(record_of("coin", "CoinMat_v")[116], record_of("coin", "CoinMat_v")[117]), None, "a glint lights every way");
        {
            let _pack = test_scope(&[(Glow, "kinopiogoodslight/lambert27_v_x\town\t450\t40 60\n")]);
            let wide = record_of("kinopiogoodslight", "lambert27_v_x");
            assert_eq!(spot_of(wide[116], wide[117]), Some((40.0, 60.0)));
        }
        {
            let _pack = test_scope(&[(Glow, "kinopiogoodslight/lambert27_v_x\town\t450\n")]);
            let round = record_of("kinopiogoodslight", "lambert27_v_x");
            assert_eq!(spot_of(round[116], round[117]), None, "the pack's row has no spot");
        }
        for bad in ["40 20", "0 30", "20 120", "twenty 38", "20"] {
            assert!(hit_record::check_glow_table(&format!("lamp\town\t100\t{bad}\n"), "t").is_err(), "{bad}");
        }
        assert!(hit_record::check_glow_table("lamp\town\t100\t20 38\nlamp2\town\t100\t\n", "t").is_ok());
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
        for (stem, name) in [("marioshadow", "soil03_kagenasi_v"), ("testmodel", "Rock_v"), ("jumpbeamer", "Beam")] {
            assert_eq!(record_of(stem, name)[2] & HIT_DRAWN_SHADOW, 0, "{stem} {name}");
        }
    }

    /// A metal whose colour is its painted reflection's tint takes that reflection's map's hue at the tint's brightness:
    /// a teal map's capsule is teal, a grey map's chrome keeps its tint.
    #[test]
    fn a_metal_painted_by_its_reflection_takes_its_maps_hue() {
        let teal = metal_base_of_map([0.99, 0.98, 0.96], [0.2, 0.9, 1.0]);
        assert!((teal[0] - 0.198).abs() < 1e-3 && (teal[1] - 0.891).abs() < 1e-3 && (teal[2] - 0.99).abs() < 1e-3, "{teal:?}");
        let grey = metal_base_of_map([0.76, 0.78, 0.78], [0.97, 1.0, 1.0]);
        assert!((grey[1] - 0.78).abs() < 1e-3 && (grey[0] - 0.7566).abs() < 1e-3, "{grey:?}");
    }

    /// A colour a rule took from the painted reflection's tint (over the dark base its map is) is the record's alone;
    /// the colour its stages give, a reflection's tint some later row replaced, and a material with no painted
    /// reflection are not.
    #[test]
    fn a_colour_from_the_reflections_tint_is_the_records_alone() {
        assert_eq!(HIT_BASE_ALONE, 1 << 6);
        let mut r = hit_record::read(&white("Chrome_v"));
        let read_base = [0.05, 0.05, 0.06];
        r.signals.environment = true;
        r.signals.environment_tint = [0.76, 0.78, 0.78];
        r.base = r.signals.environment_tint;
        let (dark, bright) = (Some([0.05, 0.05, 0.06, 1.0]), Some([0.6, 0.6, 0.6, 1.0]));
        assert!(base_alone(&r, read_base, bright), "the rule's tint");
        assert!(!base_alone(&r, r.base, dark), "the stages' own colour, though it equals the tint");
        let mut reviewed = r.clone();
        reviewed.base = [0.2, 0.64, 0.8];
        reviewed.class = Class::Metal;
        assert!(base_alone(&reviewed, read_base, dark), "a metal's review colour over a dark map");
        assert!(!base_alone(&reviewed, read_base, bright), "a metal's review colour over a map with its own colour");
        assert!(!base_alone(&reviewed, read_base, None), "no colour map known");
        reviewed.class = Class::Gloss;
        assert!(!base_alone(&reviewed, read_base, dark), "a gloss's review colour");
        let mut coat = reviewed.clone();
        coat.metal_kind = 255;
        assert!(!base_alone(&coat, read_base, dark), "a gloss of kind art no review gave");
        coat.rule = hit_record::REVIEW_RULE;
        assert!(base_alone(&coat, read_base, dark), "a review's coat in its painted reflection's hue over a dark map");
        assert!(!base_alone(&coat, read_base, bright), "a review's coat over a map with its own colour");
        let mut plain = r.clone();
        plain.signals.environment = false;
        assert!(!base_alone(&plain, read_base, dark), "no painted reflection");
        // A plain material's record has not the bit.
        assert_eq!(record_of("testmodel", "Rock_v")[2] & HIT_BASE_ALONE, 0);
    }

    /// A painted reflection's coordinate is in its record (bytes 116 and 117) as the raster's program reads it: its number
    /// from 1, the eye's normal under an environment matrix, the world's under a world mode, the model's own with no
    /// matrix, the projective bit for a three-row coordinate; none where the map is not read through the normal.
    #[test]
    fn a_painted_reflections_coordinate_is_in_its_record() {
        use crate::cook::model_ir::{CoordIr, CoordMatrixIr};
        let mut m = white("Chrome_v");
        m.pixel_stage_count = 2;
        m.stages[0] = StageIr { coord: 0, map: 0, channel: 0, color_in: [15, 8, 10, 15], alpha_in: [7, 7, 7, 5], color_clamp: 1, alpha_clamp: 1, ..Default::default() };
        m.stages.push(StageIr { coord: 1, map: 1, channel: 0xFF, color_in: [15, 8, 15, 0], alpha_in: [7, 7, 7, 0], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        let matrix = |slot: u8, info: u8| CoordMatrixIr { slot, projection: 0, info, center: [0.5; 3], scale: [1.0; 2], rotation: 0.0, translation: [0.0; 2], effect: [[0.0; 4]; 4] };
        m.matrices = vec![matrix(1, 6), matrix(2, 2)];
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 1, source: 1, matrix: 1 }];
        assert_eq!(env_coordinate(&m, 1), [2, ENV_EYE], "coordinate 1 from 1, the eye's normal");
        assert_eq!(env_coordinate(&m, 0), [0, 0], "map 0 is read through the mesh's coordinates");
        assert_eq!(env_coordinate(&m, 0xFF), [0, 0], "no painted reflection");
        assert_eq!(env_coordinate(&m, 3), [0, 0], "a map no stage reads");
        m.coords[1].matrix = 2;
        assert_eq!(env_coordinate(&m, 1), [2, ENV_WORLD], "a world mode");
        m.coords[1] = CoordIr { kind: 0, source: 1, matrix: NONE };
        assert_eq!(env_coordinate(&m, 1), [2, ENV_OBJECT | ENV_PROJECTIVE], "no matrix: the model's own normal; three rows");
        m.coords[1].kind = 10;
        assert_eq!(env_coordinate(&m, 1), [0, 0], "a colour's coordinate");
        // The record holds it.
        m.coords[1] = CoordIr { kind: 1, source: 1, matrix: 1 };
        let mut r = hit_record::read(&m);
        r.env_map = 1;
        let env = env_coordinate(&m, 1);
        let bytes = record(&r, [0, 0], 0, &m.swaps, [0.0; 4], 0, 0, [env[0], env[1], base_coordinate(&m), 0]);
        assert_eq!(bytes[116..120], [2, ENV_EYE, 1, 0], "the colour map read through the mesh's first coordinate, the material's 0, from 1");
        assert_eq!(bytes[100], 1, "env_map");
    }

    /// The colour map's coordinate is in its record (byte 118) where it is the mesh's first (a scrolling fall's, or one an
    /// animation gives a matrix): its number from 1; 0 for a three-row one, one from the normal, a second coordinate
    /// set, a material whose stages read no map's colour.
    #[test]
    fn a_moved_colour_maps_coordinate_is_in_its_record() {
        use crate::cook::model_ir::{CoordIr, CoordMatrixIr};
        let mut m = white("taki_v");
        m.pixel_stage_count = 2;
        m.stages[0] = StageIr { coord: 1, map: 0, channel: 0, color_in: [15, 8, 10, 15], alpha_in: [7, 7, 7, 5], color_clamp: 1, alpha_clamp: 1, ..Default::default() };
        m.stages.push(StageIr { coord: 0, map: 1, channel: 0, color_in: [15, 8, 0, 15], alpha_in: [7, 7, 7, 0], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        let matrix = |slot: u8| CoordMatrixIr { slot, projection: 0, info: 0, center: [0.5; 3], scale: [1.0; 2], rotation: 0.0, translation: [0.0, 0.25], effect: [[0.0; 4]; 4] };
        m.matrices = vec![matrix(1)];
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 1, source: 4, matrix: 1 }];
        assert_eq!(base_coordinate(&m), 2, "the first colour stage's coordinate 1, from 1");
        // A bend map standing for the picture is read through its own coordinate; with none it is the colour map's.
        assert_eq!(warp_picture_coordinate(&m), 2, "no bend map");
        m.warp_orders = vec![[0, 1, 0, 0]];
        assert_eq!(warp_picture_coordinate(&m), 1, "the bend map's coordinate 0, from 1");
        m.warp_orders.clear();
        m.coords[1].matrix = NONE;
        assert_eq!(base_coordinate(&m), 2, "no matrix in the file: an animation gives it one");
        m.coords[1] = CoordIr { kind: 0, source: 4, matrix: 1 };
        assert_eq!(base_coordinate(&m), 0, "three rows");
        m.coords[1] = CoordIr { kind: 1, source: 5, matrix: 1 };
        assert_eq!(base_coordinate(&m), 0, "the mesh's second coordinates");
        m.coords[1] = CoordIr { kind: 1, source: 1, matrix: 1 };
        assert_eq!(base_coordinate(&m), 0, "the normal");
        m.coords[1] = CoordIr { kind: 1, source: 4, matrix: 1 };
        let r = hit_record::read(&m);
        let bytes = record(&r, [0, 0], 0, &m.swaps, [0.0; 4], 0, 0, [0, 0, base_coordinate(&m), 0]);
        assert_eq!(bytes[116..120], [0, 0, 2, 0]);
        m.stages[0].color_in = [15, 15, 15, 10];
        m.stages[1].color_in = [15, 15, 15, 10];
        assert_eq!(base_coordinate(&m), 0, "no stage reads a map's colour");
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
        assert_eq!(record_of("testmodel", "Rock_v")[101] & HIT2_TWIN_BACKFACE, 0);
    }

    /// A black hole's core (rt_materials.tsv `traced` lens) is a lens and hidden; a stand-in the review hides (the cup's
    /// waterfall's back-face twin, a screen-warp layer) is hidden and no lens; an ordinary material is neither.
    #[test]
    fn a_black_holes_core_is_a_lens_and_a_hidden_row_is_hidden() {
        assert_eq!((HIT2_LENS, HIT2_HIDDEN), (4, 8));
        let core = record_of("blackhole", "BKMat");
        assert_eq!(core[101] & (HIT2_LENS | HIT2_HIDDEN), HIT2_LENS | HIT2_HIDDEN);
        for (stem, name) in [("heavenlybeachplanetwater", "AxCupFallMatBackFace_v_x"), ("foresthomeplanetindirect", "FallBackFaceMat_v")] {
            let twin = record_of(stem, name);
            assert_eq!(twin[101] & (HIT2_LENS | HIT2_HIDDEN), HIT2_HIDDEN, "{stem} {name}");
        }
        assert_eq!(record_of("blackholerange", "DustMat_v_x")[101] & (HIT2_LENS | HIT2_HIDDEN), 0);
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
        assert_eq!(record_of("floaterlandplanetwater", "CxSeaMat_v_x")[HIT_WAVE_SCALE_AT], 255, "the open sea");
        assert_eq!(record_of("heavenlybeachplanetwater", "CxSeaMat")[HIT_WAVE_SCALE_AT], 115, "Beach Bowl's lagoon, 0.45");
        assert_eq!(record_of("teresaroomplanet", "WaterFace")[HIT_WAVE_SCALE_AT], 255, "an empty cell is 1.0");
        for stem in ["heavenlybeachplanetwater", "floaterlandplanetwater"] {
            for name in ["GxCupMat", "BxCupMatBackFace"] {
                let cup = record_of(stem, name);
                assert_eq!((cup[0], cup[HIT_WAVE_SCALE_AT]), (Class::Water as u8, 0), "{stem} {name}: the cup is a wall, no body's surface");
            }
        }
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

    /// The fields the tracer reads besides its class and colour lie where its reader takes them (runtime
    /// render/core/rt_record.h kRtmt*At): glow_source at 3, emission at 32, glow at 72, through at 103, tint_keep at 112.
    #[test]
    fn a_records_light_and_tint_lie_where_the_tracer_reads_them() {
        let mut r = hit_record::read(&white("Rock_v"));
        r.emission = [2.0, 0.25, 0.0];
        r.tint_keep = 0.6;
        r.through = 1.0;
        let bytes = record(&r, [0, 0], 0, &[[0, 1, 2, 3]; 4], [1.0, 0.5, 0.25, -300.0], 2 | hit_record::GLOW_NAME << 5, 0, [0, 0, 0, 0]);
        assert_eq!(bytes[3], 2 | hit_record::GLOW_NAME << 5, "glow_source");
        assert_eq!([32, 36, 40].map(|at| float(&bytes, at)), [2.0, 0.25, 0.0], "emission");
        assert_eq!([72, 76, 80, 84].map(|at| float(&bytes, at)), [1.0, 0.5, 0.25, -300.0], "glow");
        assert_eq!((bytes[103], float(&bytes, 112)), (255, 0.6), "through, tint_keep");
    }

    /// The record's env_tint (88) is the stage's colour alone: the tracer multiplies the map's own sample by it, so the
    /// map's mean that the cook folds into Reading::env_tint for its colour rules stays out (RTAAA-001: a gold map under
    /// a white stage showed its gold twice). A metal's base still takes the folded hue.
    #[test]
    fn a_records_reflection_tint_is_its_stages_colour_without_the_maps() {
        let mut r = hit_record::read(&white("Rock_v"));
        r.env_map = 1;
        r.signals.environment_tint = [0.5, 0.5, 0.5];
        r.env_tint = [1.0, 0.72, 0.11];
        let at = |r: &hit_record::Reading| {
            let bytes = record(r, [0, 0], 0, &[[0, 1, 2, 3]; 4], [0.0; 4], 0, 0, [0, 0, 0, 0]);
            [88, 92, 96].map(|at| float(&bytes, at))
        };
        assert_eq!(at(&r), [1.0, 1.0, 1.0], "a white stage over a gold map: white");
        r.signals.environment_tint = [0.6, 0.3, 0.0];
        assert_eq!(at(&r), [1.0, 0.5, 0.0], "a coloured stage: its colour, largest channel 1");
        r.env_tint = [0.0; 3];
        assert_eq!(at(&r), [0.0; 3], "no painted reflection's colour: none");
    }

    /// A pack's RtMaterials rows stand over the shipped rows of a game material, field by field (a cell it leaves empty
    /// keeps the shipped number), and give its own model's materials their class and numbers; where two layers have a row
    /// for one material the later layer's number stands, in either order.
    #[test]
    fn a_packs_material_rows_change_a_game_materials_class_and_numbers() {
        use super::super::pack_tables::{test_scope, Kind::Materials};
        // The shipped row: breakablecage tethu_v*, a metal of roughness 0.22 (Tier A weathered) and metal 1.
        let shipped = record_of("breakablecage", "tethu_v");
        assert_eq!((shipped[0], float(&shipped, 4), float(&shipped, 8)), (Class::Metal as u8, 0.22, 1.0));
        let other = record_of("breakablecage", "Other_v");
        {
            let _pack = test_scope(&[(Materials, "model\tmaterial\tclass\troughness\tnote\nbreakablecage\ttethu_v\tgloss\t0.6\tits own\n")]);
            let over = record_of("breakablecage", "tethu_v");
            assert_eq!((over[0], float(&over, 4), float(&over, 8)), (Class::Gloss as u8, 0.6, 1.0), "class and roughness are the pack's, metal stays");
            assert_eq!(record_of("breakablecage", "Other_v"), other, "a material the pack's rows are not for");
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
        // The shipped row: coin, its gold a collectible's gentle glint (AAA 12-10: 50 cd, no pool).
        let shipped = record_of("coin", "CoinMat_v");
        assert_eq!((glow(&shipped), shipped[3] >> 5), ([1.0, 0.8, 0.25, 50.0], hit_record::GLOW_ROW));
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

    /// A record whose colour a rule gives has its stages along, marked as the record's own: no hit runs them, and what the game changes
    /// in play still reaches the record. One whose colour is its stages' has them unmarked.
    #[test]
    fn a_colour_of_a_rule_keeps_its_stages_for_what_the_game_changes() {
        let head = |r: &[u8]| {
            let at = u32::from_le_bytes(r[48..52].try_into().unwrap()) as usize;
            (r[1], (at != 0).then(|| u32::from_le_bytes(r[at..at + 4].try_into().unwrap()) & (RTMT_PROGRAM_RECORD_ONLY | 0xFF)))
        };
        let of = |name: &str, colour: Option<&str>| {
            use super::super::pack_tables::{test_scope, Kind};
            let row = colour.map(|c| format!("model\tmaterial\tclass\troughness\tmetal\tcolour\nonlymodel\t{name}\tgloss\t0.4\t0\t{c}\n"));
            let _pack = row.as_ref().map(|r| test_scope(&[(Kind::Materials, r.as_str())]));
            let mut m = white(name);
            m.pixel_stage_count = 1;
            m.registers[0] = [128, 64, 32, 255];
            m.stages[0].color_in = [15, 15, 15, 2];
            let ir = ModelIr { materials: vec![m], ..Default::default() };
            head(&rtmt(&ir, "onlymodel", &[], 0).unwrap())
        };
        assert_eq!(of("Own_v", None), (1, Some(1)));
        assert_eq!(of("Given_v", Some("0.9 0.1 0.1")), (1, Some(1 | RTMT_PROGRAM_RECORD_ONLY)));
    }

    /// A review of kind program takes its colour back to the read one (its record keeps the program) unless the review
    /// gives a colour; a review's painted row of kind art shows its art (no HIT2_PAINTED_LIT) where a painted row of no
    /// kind with painted light in its vertex colour is lit; a row traced hot sets HIT2_HOT_HUE on a lit class only.
    #[test]
    fn a_program_is_kept_an_art_shows_itself_and_hot_rock_is_marked() {
        let mut r = hit_record::read(&white("Star"));
        r.keep_program = true;
        r.base = [1.0, 1.0, 1.0];
        keep_program([0.4, 0.3, 0.2], &mut r);
        assert_eq!(r.base, [0.4, 0.3, 0.2], "the read colour: its program kept");
        r.review_colour = Some([0.1, 0.2, 0.3]);
        r.base = [0.1, 0.2, 0.3];
        keep_program([0.4, 0.3, 0.2], &mut r);
        assert_eq!(r.base, [0.1, 0.2, 0.3], "a review's colour stands");
        let mut plain = hit_record::read(&white("Plain"));
        plain.base = [1.0, 1.0, 1.0];
        keep_program([0.4, 0.3, 0.2], &mut plain);
        assert_eq!(plain.base, [1.0, 1.0, 1.0], "no kind program: the rules' colour stands");

        let mut m = white("Wall");
        m.channels[0].material_source = 1;
        assert!(super::super::debake::debakes(&m), "its vertex colour holds painted light");
        let mut wall = hit_record::read(&m);
        wall.class = Class::Painted;
        wall.rule = hit_record::REVIEW_RULE;
        assert_eq!(flags2(&m, &wall, false) & HIT2_PAINTED_LIT, HIT2_PAINTED_LIT, "painted, no kind: lit by the tracer");
        wall.metal_kind = 255;
        assert!(painted_as_art(&wall));
        assert_eq!(flags2(&m, &wall, false) & HIT2_PAINTED_LIT, 0, "painted of kind art: its art as the game draws it");
        wall.rule = "not lit, opaque";
        assert_eq!(flags2(&m, &wall, false) & HIT2_PAINTED_LIT, HIT2_PAINTED_LIT, "kind art from no review is no review's");

        let mut rock = hit_record::read(&white("Rock"));
        assert_eq!(flags2(&white("Rock"), &rock, false) & HIT2_HOT_HUE, 0);
        rock.hot_hue = true;
        assert_eq!(flags2(&white("Rock"), &rock, false) & HIT2_HOT_HUE, HIT2_HOT_HUE, "rock with lava in it");
        rock.class = Class::Emissive;
        assert_eq!(flags2(&white("Rock"), &rock, false) & HIT2_HOT_HUE, 0, "an emissive shows itself whole already");
    }
}
