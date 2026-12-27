//! What ray tracing reads of a material: its class and numbers, from its own data and never its name.
//!
//! A material's stages are evaluated here on the CPU (the same combiner the generated programs run) with chosen
//! inputs: every map mid grey, an environment map white or black, the lit channel on or off. What the result does
//! under those changes is the evidence: how much of the look an environment map carries (metal against gloss), what
//! the surface shows with no light at all (emission), what light adds (its base colour).
//! The model writes the result as its optional RTMT section (rt_measure.rs). The combiner and the maps' marks (ramp,
//! highlight sprite, fade) are material_marks.rs; this file reads their result.

use super::rt_marks;
use super::pack_tables;
use super::material_marks::{evaluate, hue_saturation, luminance, normal_maps};
use super::materials_table::{self, copy_of, Family, Substance, Transport};
use super::model_ir::{read_file, MaterialIr, ModelIr, PbrMaterial, Source, StageIr, NONE, PBR_BLEND, PBR_DOUBLE_SIDED, PBR_MASK, PBR_UNLIT};
use super::Stats;
use std::collections::BTreeMap;

/// A material's class at a ray's hit. The numbers are the model file's.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
#[repr(u8)]
pub enum Class {
    /// Lit, opaque, no painted reflection: ground, wood, cloth, skin, most characters.
    Dielectric = 0,
    /// A lit base with a painted reflection or an authored highlight over it: plastic, paint, polished things.
    Gloss = 1,
    /// A painted reflection carries the look over a dark base: chrome, gold, steel.
    Metal = 2,
    /// Blended, with a painted reflection or a warp: glass, crystal, bubbles.
    Glass = 3,
    /// Alpha-tested: leaves, fences, grates. Two-sided ones are thin sheets.
    Cutout = 4,
    /// Shaded through a ramp map: keeps its own look.
    Ramp = 5,
    /// Not lit and added to what is behind it, or bright with no light: glows, beams, halos, lava.
    Emissive = 6,
    /// Not lit, opaque: the vertex colour or the texture is the light (painted).
    Painted = 7,
    /// Blended without a reflection: soft translucents (smoke sheets, decals, shadows' blobs).
    Translucent = 8,
    /// A water surface (data/rt_water.tsv).
    Water = 9,
    /// Falling water, a waterfall's sheet and foam: an aerated, translucent, lit sheet that scatters white. The tracer
    /// shades it as a lit sheet with some of the light let through, never as deep water (no absorption by depth,
    /// no Beer-Lambert). Named by the material (falling_water, foam) where it is blended, or a row of rt_water.tsv, so
    /// still water stays Water. Class number 10, RTMT's klass byte.
    WaterFoam = 10,
}

/// How many classes there are (Class as u8 is below this).
pub const CLASS_COUNT: u8 = 11;

impl Class {
    pub fn name(self) -> &'static str {
        match self {
            Class::Dielectric => "dielectric",
            Class::Gloss => "gloss",
            Class::Metal => "metal",
            Class::Glass => "glass",
            Class::Cutout => "cutout",
            Class::Ramp => "ramp",
            Class::Emissive => "emissive",
            Class::Painted => "painted",
            Class::Translucent => "translucent",
            Class::Water => "water",
            Class::WaterFoam => "water_foam",
        }
    }

    pub fn by_name(name: &str) -> Option<Class> {
        [
            Class::Dielectric,
            Class::Gloss,
            Class::Metal,
            Class::Glass,
            Class::Cutout,
            Class::Ramp,
            Class::Emissive,
            Class::Painted,
            Class::Translucent,
            Class::Water,
            Class::WaterFoam,
        ]
        .into_iter()
        .find(|c| c.name() == name)
    }
}

/// What the data shows (the design's evidence signals that need nothing but the material).
#[derive(Clone, Copy, Debug, Default)]
pub struct Signals {
    pub lit: bool,
    pub specular: bool,
    pub vertex_colour: bool,
    pub environment: bool,
    pub ramp: bool,
    pub bump: bool,
    pub warp: bool,
    pub alpha_test: bool,
    /// 0 opaque, 1 blended by alpha, 2 added, 3 other blends.
    pub blend: u8,
    pub two_sided: bool,
    pub depth_write: bool,
    pub animated_coords: bool,
    /// How far the result moves between a white and a black environment map, 0 to 1.
    pub environment_share: f32,
    /// The result with no light and black environment maps: what the surface shows by itself.
    pub unlit: [f32; 3],
    /// What full light adds to it (below 0 where the light darkens it: a lit alpha that mixes a glow out on the lit
    /// side, colour_unlit's Ghostly tower), so that unlit + lit_gain is the colour under full light.
    pub lit_gain: [f32; 3],
    /// What a white environment map adds (the colour it is multiplied by), its hue, 0 to 360, and its saturation.
    pub environment_tint: [f32; 3],
    pub environment_hue: f32,
    pub environment_saturation: f32,
    /// The painted reflection is multiplied by the vertex colour (environment_by_vertex): its hue is the art's at each
    /// vertex, not one tint for the whole material.
    pub environment_by_vertex: bool,
}

/// What a person decided of a material, by a review row of its own (rt_materials.tsv, a pack's RtMaterials.tsv) or by the
/// painted-metal law, as against what the cook's rules guess from its stages. The surface record takes these over its
/// substance's numbers (pbr_pack.rs `by_review`) and leaves the guesses: one record a material, and nothing decided lost.
/// The numbers themselves are the reading's, as its last rule leaves them.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Decided {
    pub roughness: bool,
    pub metal: bool,
    pub index: bool,
    /// The metal its row names (METAL_KINDS' place + 1), 255 its art's own colour; 0 none named.
    pub kind: u8,
    /// The colour its row gives, encoded.
    pub colour: Option<[f32; 3]>,
    /// Its row says how much it glows (the reading's emission).
    pub emission: bool,
}

/// The class, its numbers and the rules that chose it.
#[derive(Clone, Debug)]
pub struct Reading {
    pub decided: Decided,
    pub class: Class,
    pub signals: Signals,
    pub base: [f32; 3],
    pub emission: [f32; 3],
    pub roughness: f32,
    pub metal: f32,
    pub ior: f32,
    pub transmission: f32,
    pub rule: &'static str,
    /// The record's glow_source byte (rt_measure.rs).
    pub glow_source: u8,
    /// What it shows with its glow_source row white, where that row is black at the cook (a lamp the game
    /// lights by a register: the Observatory's StarLightMat_v); 0 otherwise.
    pub glow_lit: [f32; 3],
    /// What it shows under full light with each map at its own mean (shown_with_maps; the cook's
    /// rt_measure::finish_reading fills it); None before, or with no map read.
    pub shown: Option<[f32; 3]>,
    /// Units light crosses inside it: the model's meshes give it (rt_measure::Measure); 0 until then.
    pub thickness: f32,
    /// Its painted reflection's colour, largest channel 1 (the map's mean joins at the cook).
    pub env_tint: [f32; 3],
    /// The map read through the normal, 255 none.
    pub env_map: u8,
    /// The review's numbers (RtMaterials.tsv); below 0: the class's own.
    pub body: f32,
    pub shine: f32,
    pub tint_keep: f32,
    /// The review's `traced` "hidden": a stand-in the tracer replaces (an opaque painted inside behind clear
    /// glass, a painted rim): hit flag 7, neither drawn nor met by a ray while tracing reflections.
    pub traced_hidden: bool,
    /// The review's `traced` "lens": a black hole's core (hidden as well, HIT2_LENS): the tracer bends the rays that pass
    /// near it about its centre and darkens those it swallows, in place of its painted warp (rt_apply.hlsl rt_lens).
    pub traced_lens: bool,
    /// The review's `traced` "raster": a blended overlay the tracer has no stand-in for (a crystal cage's painted
    /// highlight added over its glass, HIT2_RASTER): never in the tracer's scene, drawn by the game over the traced
    /// picture as it draws it.
    pub traced_raster: bool,
    /// A metal's kind (METAL_KINDS' place + 1), 0 not yet chosen, 255 the review's `art` (its colour as it is).
    pub metal_kind: u8,
    /// The share of the sun its far side takes (a crown of leaves, a cloud), 0 none.
    pub through: f32,
    /// A water row's `twin_backface` (data/rt_water.tsv): the back-face twin of a coplanar front and back pair of water
    /// sheets, which the tracer leaves out so the pair is one air-to-water surface. False for every other material.
    pub twin_backface: bool,
    /// A water row's `wave_scale` (data/rt_water.tsv), 0 to 1: how much of the open sea's waves this body has (1 open
    /// sea, less for a calm spring or pool). 1 for every material a row does not say otherwise of.
    pub wave_scale: f32,
    /// The review's `kind` "program": its colour is its stages' as the game draws them, whatever a rule gave its base
    /// (rt_measure.rs keeps the read colour, so the record keeps its colour program: a Power Star's live registers).
    pub keep_program: bool,
    /// The review's `traced` "hot": one material for rock and the lava in it (HIT2_HOT_HUE): lit as a surface, and where
    /// its art is hot it shows itself as well, by its emission.
    pub hot_hue: bool,
    /// The review's `colour`: the colour it shows, over every rule's (rt_measure::finish_reading sets it last).
    pub review_colour: Option<[f32; 3]>,
}

/// The models that glow (data/rt_glow.tsv): a model's file stem to its light's colour (None: the material's own) and
/// strength.
const GLOW_TABLE: &str = include_str!("../../data/rt_glow.tsv");

/// The glow tables in the order a row is looked for: the packs' (the highest layer first), then the shipped one.
fn with_glow_tables<R>(f: impl FnOnce(&[&str]) -> R) -> R {
    let packs = pack_tables::current();
    let mut tables: Vec<&str> = packs.as_deref().map_or(Vec::new(), |p| p.glow.iter().rev().map(String::as_str).collect());
    tables.push(GLOW_TABLE);
    f(&tables)
}

/// Whether a glow table (the shipped one or a pack's RtGlow.tsv) is as its rows are read (glow_row, glow_with_rule): each
/// row a name (a model, `model/material` or `class:kind`), a colour (`own`, or r g b of 0 and over) and a strength
/// in candela (negative: a scale of the class's), tab-separated; `#` and empty lines are skipped. A fault is refused,
/// naming `label` and the line.
pub fn check_glow_table(text: &str, label: &str) -> anyhow::Result<()> {
    for (number, line) in text.lines().enumerate() {
        let (number, line) = (number + 1, line.trim_end_matches('\r'));
        if line.trim().is_empty() || line.starts_with('#') {
            continue;
        }
        let fields: Vec<&str> = line.split('\t').collect();
        if fields.len() < 3 || fields[0].trim().is_empty() {
            anyhow::bail!("{label} line {number}: the row {line:?} is not: model, colour or own, candela");
        }
        let colour = fields[1].trim();
        if colour != "own" {
            let parts: Vec<Option<f32>> = colour.split_whitespace().map(|v| v.parse::<f32>().ok().filter(|v| v.is_finite() && *v >= 0.0)).collect();
            if parts.len() != 3 || parts.iter().any(Option::is_none) {
                anyhow::bail!("{label} line {number} ({}): the colour {colour:?} is not own or three numbers, r g b", fields[0].trim());
            }
        }
        if !fields[2].trim().parse::<f32>().is_ok_and(f32::is_finite) {
            anyhow::bail!("{label} line {number} ({}): the candela {:?} is not a number", fields[0].trim(), fields[2].trim());
        }
        if let Some(spot) = fields.get(3) {
            if parse_spot(spot).is_err() {
                anyhow::bail!(
                    "{label} line {number} ({}): the spot {:?} is not two half-angles in degrees, inner then outer, 0 < inner <= outer <= {SPOT_WIDEST}",
                    fields[0].trim(),
                    spot.trim()
                );
            }
        }
    }
    Ok(())
}

/// The models others follow (twins_asked), read before the cook: each model's materials (lower-case name, as read
/// and finished) by its stem, and the materials of the game's bloom twins (`<model>bloom`, by `<model>`). Set by
/// programs::prepare_written_files; None outside a game's cook.
pub struct Twins {
    near: std::collections::HashMap<String, Vec<(String, Reading)>>,
    /// Each near material's area (its meshes' triangles, square units), in `near`'s order.
    areas: std::collections::HashMap<String, Vec<f64>>,
    bloom: std::collections::HashMap<String, std::collections::HashSet<String>>,
}

static TWINS: std::sync::RwLock<Option<Twins>> = std::sync::RwLock::new(None);

/// The cook begins: the twins' table is empty and filling.
pub fn twins_begin() {
    *TWINS.write().unwrap_or_else(|e| e.into_inner()) =
        Some(Twins {
            near: std::collections::HashMap::new(),
            areas: std::collections::HashMap::new(),
            bloom: std::collections::HashMap::new(),
        });
}

/// The cook ends.
pub fn twins_clear() {
    *TWINS.write().unwrap_or_else(|e| e.into_inner()) = None;
}

/// The stem a model goes by: its file's name without folder and extension, in lower case.
pub fn model_stem(name: &str) -> String {
    let file = name.rsplit('/').next().unwrap_or(name);
    file.split('.').next().unwrap_or(file).to_ascii_lowercase()
}

/// Of the stems of a pak's models those whose readings another model's cook asks for: each near model of a far twin that
/// is there (twin_of), which a far twin's own near model can be again, and the bloom twins (in_bloom).
pub fn twins_asked<'a>(stems: impl IntoIterator<Item = &'a String>) -> std::collections::HashSet<String> {
    let stems: std::collections::HashSet<&str> = stems.into_iter().map(String::as_str).collect();
    let near = stems.iter().filter_map(|stem| near_stem(stem)).filter(|near| stems.contains(near));
    near.chain(stems.iter().copied().filter(|stem| bloom_of(stem).is_some())).map(str::to_string).collect()
}

/// The model whose bloom twin this is.
fn bloom_of(stem: &str) -> Option<&str> {
    // C-13: the game's file convention: the model its bloom pass draws again.
    stem.strip_suffix("bloom")
}

/// One model file read before the cook, on any thread. A file that does not read is left out here (its cook says why).
pub fn twins_read(bytes: &[u8]) -> Option<ModelIr> {
    read_file(bytes, Source::of(bytes), &mut Stats::default()).ok()
}

/// That model's readings, in the disc's order: a far twin's follow the near models put before it (follow_twin), so this
/// part is never done out of turn.
pub fn twins_put(name: &str, ir: &ModelIr) {
    let stem = model_stem(name);
    let tables = super::rt_measure::table_surfaces(ir, &stem);
    let materials: Vec<(String, Reading)> = ir
        .materials
        .iter()
        .enumerate()
        .map(|(i, m)| {
            let mut r = read(m);
            super::rt_measure::finish_reading(ir, &stem, i, tables[i].as_ref(), 0.0, [0.5; 3], &mut r);
            (m.name.to_ascii_lowercase(), r)
        })
        .collect();
    // Its materials' areas (a far twin's class is its near model's of the largest area).
    let areas = super::rt_measure::twin_areas(ir);
    let mut twins = TWINS.write().unwrap_or_else(|e| e.into_inner());
    let Some(twins) = twins.as_mut() else { return };
    twins.areas.entry(stem.clone()).or_insert(areas);
    if let Some(base) = bloom_of(&stem) {
        twins.bloom.entry(base.to_string()).or_default().extend(materials.iter().map(|(n, _)| n.clone()));
    }
    twins.near.entry(stem).or_insert(materials);
}

/// The main model's stem of a far twin's (`stem` ends "low", "middle" or "break"), None for any other model.
fn near_stem(stem: &str) -> Option<&str> {
    // C-13: the game's file convention, and no guess about what a thing is made of.
    stem.strip_suffix("low").or_else(|| stem.strip_suffix("middle")).or_else(|| stem.strip_suffix("break"))
}

/// For a far twin's material (`stem` ends "low", "middle" or "break" (a breaking piece) and its
/// near model is in the pak), the near model's
/// stem, the near material's name and its reading: the one of the same name, else (`by_name` false) the first of the
/// near model's most common class.
pub fn twin_of(stem: &str, material: &str, by_name: bool) -> Option<(String, String, Reading)> {
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    let base = near_stem(&stem)?;
    let twins = TWINS.read().unwrap_or_else(|e| e.into_inner());
    let near = twins.as_ref()?.near.get(base)?;
    let name = material.to_ascii_lowercase();
    if let Some((n, r)) = near.iter().find(|(n, _)| *n == name) {
        return Some((base.to_string(), n.clone(), r.clone()));
    }
    if by_name {
        return None;
    }
    // The class of the largest area (by materials where the near model's meshes did not read).
    let areas = twins.as_ref()?.areas.get(base);
    let total: f64 = areas.map_or(0.0, |m| m.iter().sum());
    let mut weight: BTreeMap<Class, f64> = BTreeMap::new();
    for (i, (_, r)) in near.iter().enumerate() {
        let a = if total > 0.0 { areas.and_then(|m| m.get(i)).copied().unwrap_or(0.0) } else { 1.0 };
        *weight.entry(r.class).or_default() += a;
    }
    let (&most, _) = weight.iter().max_by(|a, b| a.1.total_cmp(b.1).then(b.0.cmp(a.0)))?;
    near.iter().find(|(_, r)| r.class == most).map(|(n, r)| (base.to_string(), n.clone(), r.clone()))
}

/// The rules that read a material's own row and stand over its near twin's class: a review row, a water row
/// (still or falling) and lava or a sun by its row. A far twin's water (cocotwinalow water_low_v) stays water and its
/// magma (koopavs3cylinderinsideplanetlow magma_lod_v) a hot body, where the near model's most common class would
/// have made each an opaque dielectric.
pub const OWN_ROW_RULES: [&str; 4] =
    ["the review (RtMaterials.tsv)", "water (rt_water.tsv)", "falling water or foam (rt_water.tsv)", "lava or a sun (rt_marks.tsv)"];

/// A far twin's material takes its near model's class and numbers (twin_of), unless its own row chose its class
/// (OWN_ROW_RULES). Its colour, maps and emission stay its own. A material the near model has no material of its name
/// for takes the near model's most common class only where that is not a clear one (glass, water, translucent) over an
/// opaque reading of its own: Good Egg's far capsule model holds its tower's blocks too, and by the near model's most
/// common class, the capsule's ice, every block of the tower was traced as ice glass (RTQA-005).
/// A material with a row of materials.tsv keeps the class and numbers its row gives (rt_measure.rs finish_reading).
pub fn follow_twin(stem: &str, material: &str, r: &mut Reading) {
    if OWN_ROW_RULES.contains(&r.rule) {
        return;
    }
    let Some((_, near_name, near)) = twin_of(stem, material, false) else { return };
    let clear = |c: Class| matches!(c, Class::Glass | Class::Water | Class::WaterFoam | Class::Translucent);
    let named = near_name == material.to_ascii_lowercase();
    if !named && clear(near.class) && !clear(r.class) {
        return;
    }
    r.class = near.class;
    r.roughness = near.roughness;
    r.metal = near.metal;
    r.ior = near.ior;
    r.transmission = near.transmission;
    r.tint_keep = near.tint_keep;
    r.body = near.body;
    r.shine = near.shine;
    r.twin_backface = near.twin_backface;
    r.wave_scale = near.wave_scale;
    // What was decided of the near model is decided of its twin; its colour stays its own.
    if near.decided.emission {
        r.emission = near.emission;
    }
    r.decided = Decided { colour: r.decided.colour, ..near.decided };
    r.rule = "its near twin's";
}

/// Whether the game draws a material of the model `stem` again in its bloom pass (a `<stem>bloom` model
/// with a material of the same name).
fn in_bloom(stem: &str, material: &str) -> bool {
    let twins = TWINS.read().unwrap_or_else(|e| e.into_inner());
    twins.as_ref().and_then(|t| t.bloom.get(stem)).is_some_and(|names| names.contains(&material.to_ascii_lowercase()))
}

/// The widest spot half-angle a glow row may give (degrees): past it a lamp lights its whole front, a lamp of every way.
pub const SPOT_WIDEST: f32 = 90.0;

/// A glow row's spot cell (rt_glow.tsv's fourth column, `inner outer`): the half-angles in degrees from the lamp's axis
/// within which its light is whole and past which there is none. Ok(None): no cell, a lamp that lights every way.
pub fn parse_spot(cell: &str) -> Result<Option<(f32, f32)>, ()> {
    let cell = cell.trim();
    if cell.is_empty() {
        return Ok(None);
    }
    let parts: Vec<f32> = cell.split_whitespace().map(|v| v.parse::<f32>().map_err(|_| ())).collect::<Result<_, _>>()?;
    match parts[..] {
        [inner, outer] if inner > 0.0 && inner <= outer && outer <= SPOT_WIDEST => Ok(Some((inner, outer))),
        _ => Err(()),
    }
}

/// The spot of a material of the model `stem`'s light (rt_glow.tsv's spot cell, inner then outer half-angle in degrees):
/// a lamp that shines one way, its axis the side its flat face turns to (Captain Toad's headlamp, a disc the runtime's
/// cone test cannot read as a spot). From the row glow_with_rule takes the light from (the highest layer's, a material's
/// row before its model's); None: no row, or a row of a lamp that lights every way.
pub fn glow_spot(stem: &str, material: &str) -> Option<(f32, f32)> {
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    let one = format!("{stem}/{}", material.to_ascii_lowercase());
    let line = with_glow_tables(|tables| tables.iter().find_map(|table| glow_line(table, &one).or_else(|| glow_line(table, &stem))).map(str::to_string))?;
    parse_spot(line.split('\t').nth(3).unwrap_or("")).ok().flatten()
}

/// A glow table's whole row for `wanted` (a model's stem, or `model/material`).
fn glow_line<'a>(table: &'a str, wanted: &str) -> Option<&'a str> {
    table.lines().filter(|line| !line.starts_with('#')).map(|line| line.trim_end_matches('\r')).find(|line| line.split('\t').next().is_some_and(|name| name.trim() == wanted))
}

/// A glow table's row for `wanted` (a model's stem, or `model/material`): its colour and strength fields.
fn glow_row<'a>(table: &'a str, wanted: &str) -> Option<(&'a str, &'a str)> {
    table.lines().filter(|line| !line.starts_with('#')).find_map(|line| {
        let mut fields = line.split('\t');
        let (Some(name), Some(colour), Some(strength)) = (fields.next(), fields.next(), fields.next()) else { return None };
        (name.trim() == wanted).then_some((colour, strength))
    })
}

/// The light a material of the model `stem` gives: its colour and, last, its strength (0: none). From the table by
/// the model's name; else a surface that is added to what is behind it and bright lights by its own colour.
/// Whether a material is a shadow drawn by hand (rt_marks.tsv): every material of a model made to be something's shadow
/// (the player's, a launch star's, a boss's, a drop shadow's volume), or a shadow decal among a model's materials,
/// blended or painted.
pub fn drawn_shadow(stem: &str, material: &str, class: Class) -> bool {
    let (model, material) = (rt_marks::model(stem), rt_marks::material(material));
    if model.and(material).has(rt_marks::NO_SHADOW) {
        return false;
    }
    model.has(rt_marks::SHADOW) || (material.has(rt_marks::SHADOW) && matches!(class, Class::Translucent | Class::Painted | Class::Glass))
}

/// Whether a material is lava or a sun's surface (rt_marks.tsv); not on a bloom copy, an Observatory miniature or a sky.
pub(super) fn lava_or_sun(stem: &str, material: &str) -> bool {
    !rt_marks::model(stem).has(rt_marks::COPY) && rt_marks::material(material).has(rt_marks::LAVA)
}

/// What the sheen's and its model's rows (rt_marks.tsv) say its body is.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SheenKind {
    Crystal,
    Ice,
    Glass,
    Unknown,
}

/// What part of a face a material is (rt_marks.tsv): 2 an eye (not a lid), 1 another face part (a lid, a mouth, a lip, a
/// moustache, a cheek, an eyebrow, a lash, a tooth), 0 none. A part of a skinned mesh (a character's, programs.rs
/// mesh_skinned) is a face part: face_plain, never a sheen layer, and its program takes the game's light as any other. A
/// light, a cone or a beam (Kingfin's and Megaleg's eye-light cones, an eye beamer's beam) is none.
pub fn face_kind(material: &str) -> u32 {
    let marks = rt_marks::material(material);
    if marks.has(rt_marks::EYE) {
        2
    } else {
        u32::from(marks.has(rt_marks::FACE))
    }
}

/// An eye (face_kind's 2; an eye-light cone or a beamer's beam is none): it is never a
/// mirror ball (finish) and never glows with its model (glow_with_rule).
pub fn is_eye(material: &str) -> bool {
    face_kind(material) == 2
}

/// A face part is a plain surface: no light through it (the thin sheet's), and no mirror, clear or metal
/// class (an environment map's, a painted sprite's): a dielectric at 0.45. Its painted reflection stays as drawn (a
/// dielectric mirrors nothing in the tracer).
pub fn face_plain(r: &mut Reading) {
    r.transmission = 0.0;
    if matches!(r.class, Class::Gloss | Class::Glass | Class::Metal | Class::Translucent | Class::Water | Class::WaterFoam) {
        r.class = Class::Dielectric;
        r.roughness = 0.45;
        r.metal = 0.0;
        r.ior = 1.5;
        r.rule = "a face part: a plain surface";
    }
}

pub fn sheen_kind(stem: &str, material: &str) -> SheenKind {
    let marks = rt_marks::model(stem).and(rt_marks::material(material));
    if marks.has(rt_marks::OVER_ICE) {
        SheenKind::Ice
    } else if marks.has(rt_marks::OVER_GLASS) {
        SheenKind::Glass
    } else if marks.has(rt_marks::OVER_CRYSTAL) {
        SheenKind::Crystal
    } else {
        SheenKind::Unknown
    }
}

/// A painted sheen drawn as an added layer: added to what is behind it (blend
/// 2), half or more of its look a painted environment map, no glow by the tables nor by its own row. While tracing it is
/// not drawn: the body it covers mirrors for real (sheen_roles).
pub fn sheen_layer(stem: &str, material: &str, r: &Reading) -> bool {
    let s = &r.signals;
    if r.class != Class::Emissive || s.blend != 2 || !s.environment || s.environment_share < 0.5 {
        return false;
    }
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    let name = material.to_ascii_lowercase();
    if rt_marks::material(material).has(rt_marks::GLOWS) {
        return false;
    }
    let one = format!("{stem}/{name}");
    !with_glow_tables(|tables| tables.iter().any(|table| glow_row(table, &one).or_else(|| glow_row(table, &stem)).is_some()))
}

/// What a material is to its model's painted sheens.
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum SheenRole {
    None,
    /// A sheen layer and the body it covers (none found: it stays drawn).
    Sheen { body: Option<usize> },
    /// The body under the sheen `sheen`.
    Body { sheen: usize, kind: SheenKind },
}

/// Every material's role: the sheens by data, each one's body the other material whose corners' places (a
/// quarter unit) hold 80 % or more of the sheen's, the most shared.
pub fn sheen_roles(ir: &ModelIr, stem: &str) -> Vec<SheenRole> {
    let n = ir.materials.len();
    let mut roles = vec![SheenRole::None; n];
    let sheens: Vec<usize> = (0..n)
        .filter(|&i| {
            let m = &ir.materials[i];
            let mut r = read(m);
            finish(stem, &m.name, 0.0, &mut r);
            // A face part is never a sheen layer.
            sheen_layer(stem, &m.name, &r) && !(super::programs::mesh_skinned(ir, m) && face_kind(&m.name) != 0)
        })
        .collect();
    if sheens.is_empty() {
        return roles;
    }
    let key = |p: [f32; 3]| [(p[0] * 4.0).round() as i32, (p[1] * 4.0).round() as i32, (p[2] * 4.0).round() as i32];
    // An overlay the game adds (blend 1, destination one) is light on a surface, never a body.
    let added = |b: usize| ir.materials[b].blend_type == 1 && ir.materials[b].blend_dst == 1;
    let mut places: Vec<std::collections::HashSet<[i32; 3]>> = vec![std::collections::HashSet::new(); n];
    // Each material's corners once, for a sheen drawn as a shell off its body.
    let mut points: Vec<Vec<[f32; 3]>> = vec![Vec::new(); n];
    for shape in &ir.shapes {
        let Some(set) = places.get_mut(shape.material as usize) else { continue };
        for group in &shape.groups {
            for corner in &group.corners {
                if let Some(&p) = ir.arrays.positions.get(corner.position as usize) {
                    if set.insert(key(p)) {
                        points[shape.material as usize].push(p);
                    }
                }
            }
        }
    }
    for &s in &sheens {
        let own = &places[s];
        let mut best: Option<(usize, f32)> = None;
        if !own.is_empty() {
            for b in (0..n).filter(|b| !sheens.contains(b) && !added(*b)) {
                let shared = own.iter().filter(|p| places[b].contains(*p)).count() as f32 / own.len() as f32;
                if shared >= 0.8 && best.map_or(true, |(_, most)| shared > most) {
                    best = Some((b, shared));
                }
            }
        }
        // No body with its corners: a shell a little off its body. The share of the sheen's corners within 5 % of
        // its own size (its box's diagonal, at least 1 unit) of a body's corner, through a grid of cells that size.
        if best.is_none() && !points[s].is_empty() {
            let (mut lo, mut hi) = ([f32::MAX; 3], [f32::MIN; 3]);
            for p in &points[s] {
                for k in 0..3 {
                    lo[k] = lo[k].min(p[k]);
                    hi[k] = hi[k].max(p[k]);
                }
            }
            let diagonal = ((hi[0] - lo[0]).powi(2) + (hi[1] - lo[1]).powi(2) + (hi[2] - lo[2]).powi(2)).sqrt();
            let reach = (0.05 * diagonal).max(1.0);
            let cell = |p: [f32; 3]| [(p[0] / reach).floor() as i32, (p[1] / reach).floor() as i32, (p[2] / reach).floor() as i32];
            // Of the bodies near enough, the one nearest the sheen's size (a shell is its body's size; a base it sits
            // on is larger): the least |ln(its diagonal / the sheen's)|.
            let mut misfit = f32::MAX;
            for b in (0..n).filter(|b| !sheens.contains(b) && !added(*b) && !points[*b].is_empty()) {
                let (mut blo, mut bhi) = ([f32::MAX; 3], [f32::MIN; 3]);
                for q in &points[b] {
                    for k in 0..3 {
                        blo[k] = blo[k].min(q[k]);
                        bhi[k] = bhi[k].max(q[k]);
                    }
                }
                let body_diagonal = ((bhi[0] - blo[0]).powi(2) + (bhi[1] - blo[1]).powi(2) + (bhi[2] - blo[2]).powi(2)).sqrt();
                let off = (body_diagonal.max(1e-3) / diagonal.max(1e-3)).ln().abs();
                let mut grid: std::collections::HashMap<[i32; 3], Vec<[f32; 3]>> = std::collections::HashMap::new();
                for &q in &points[b] {
                    grid.entry(cell(q)).or_default().push(q);
                }
                let near = points[s]
                    .iter()
                    .filter(|p| {
                        let c = cell(**p);
                        (-1..=1).any(|x| {
                            (-1..=1).any(|y| {
                                (-1..=1).any(|z| {
                                    grid.get(&[c[0] + x, c[1] + y, c[2] + z]).is_some_and(|qs| {
                                        qs.iter().any(|q| (q[0] - p[0]).powi(2) + (q[1] - p[1]).powi(2) + (q[2] - p[2]).powi(2) <= reach * reach)
                                    })
                                })
                            })
                        })
                    })
                    .count() as f32
                    / points[s].len() as f32;
                if near >= 0.8 && off < misfit {
                    misfit = off;
                    best = Some((b, near));
                }
            }
        }
        roles[s] = SheenRole::Sheen { body: best.map(|(b, _)| b) };
        if let Some((b, _)) = best {
            if roles[b] == SheenRole::None {
                roles[b] = SheenRole::Body { sheen: s, kind: sheen_kind(stem, &ir.materials[s].name) };
            }
        }
    }
    roles
}

thread_local! {
    // The last model's roles (finish_reading asks once a material): its address, sizes and stem.
    static SHEEN_ROLES: std::cell::RefCell<((usize, usize, usize, usize), String, Vec<SheenRole>)> = Default::default();
}

/// sheen_roles of `ir`, kept for the model's materials' turns.
pub fn sheen_roles_kept(ir: &ModelIr, stem: &str) -> Vec<SheenRole> {
    let id = (ir as *const ModelIr as usize, ir.materials.len(), ir.shapes.len(), ir.arrays.positions.len());
    SHEEN_ROLES.with(|cell| {
        let mut kept = cell.borrow_mut();
        if kept.0 != id || kept.1 != stem {
            *kept = (id, stem.to_string(), sheen_roles(ir, stem));
        }
        kept.2.clone()
    })
}

/// The rule a review row's class leaves on a reading (ReviewTable::apply).
pub const REVIEW_RULE: &str = "the review (RtMaterials.tsv)";

/// A review's gloss of kind art over a painted reflection (rt_census.rs TIER_C, a hero collectible: a coin, a Launch
/// Star): its colour the painted reflection's hue, the gold or purple the game paints it, at its own brightness but
/// never under COAT_LEAST (the game adds that reflection over its lit art: the coat stands for both). As a metal it
/// took a metal kind's F0 by its colour (the coin's white art read silver) and mirrored dark space; as a gloss over its
/// white art alone it read a pale coin.
pub fn coat_in_its_sheen(reviewed: bool, r: &mut Reading) {
    if !reviewed || r.class != Class::Gloss || r.metal_kind != 255 || r.env_map == 0xFF {
        return;
    }
    let top = r.base[0].max(r.base[1]).max(r.base[2]).max(COAT_LEAST);
    r.base = super::rt_measure::metal_base_of_map([top; 3], r.env_tint);
}

/// The least brightness of a hero collectible's coat (coat_in_its_sheen).
pub const COAT_LEAST: f32 = 0.8;

/// A review's gloss of a named metal kind (rt_census.rs GOLD_COLLECTIBLES, the coins: kind gold) takes its kind's
/// measured F0 (METAL_KINDS) as its colour. Its painted reflection's hue (or, with none, its art's) tints it by
/// METAL_TINT, as metal_finish does for a metal. As a coat in its sheen's hue at the art's brightness (coat_in_its_sheen),
/// the coin's F0 was linear 0.73 0.54 0.21 and read dark olive-bronze in RT and the path tracer alike (RTAAA-035, Agent 9
/// 12-10 21:22); gold's own is 1.0 0.766 0.336. Its ior stays 1.5: only a metal's ior carries its kind.
pub fn coat_of_kind(reviewed: bool, r: &mut Reading) {
    if !reviewed || r.class != Class::Gloss {
        return;
    }
    let Some(&(_, f0)) = METAL_KINDS.get(usize::from(r.metal_kind).wrapping_sub(1)) else { return };
    let tint = if r.env_map != 0xFF { r.env_tint } else { r.base };
    let art = tint.map(srgb_to_linear);
    let top = art[0].max(art[1]).max(art[2]);
    let hue = if top > 1e-4 { art.map(|v| v / top) } else { [1.0; 3] };
    for c in 0..3 {
        r.base[c] = linear_to_srgb(f0[c] * (1.0 + (hue[c] - 1.0) * METAL_TINT));
    }
}

/// A metal a review makes another class (rt_census.rs TIER_B: a painted or weathered metal, a satin coat over its art;
/// SOFT_BEINGS) shows its art: the colour its stages give (`art`, so its colour program is kept), not the colour a
/// metal's rules gave it (its kind's F0, its painted reflection's tint over a dark base). A review's coat of kind art
/// (coat_in_its_sheen) takes the reflection's hue instead.
pub fn review_unmetal(reviewed_metal: bool, art: [f32; 3], r: &mut Reading) {
    if reviewed_metal && r.class != Class::Metal && r.metal_kind != 255 {
        r.base = art;
    }
}

/// The body under a painted sheen mirrors for real: a mirroring class unless it has one.
pub fn promote_sheen_body(kind: SheenKind, r: &mut Reading) {
    if matches!(r.class, Class::Glass | Class::Metal | Class::Gloss | Class::Water) {
        return;
    }
    let (class, ior, roughness) = match kind {
        SheenKind::Crystal => (Class::Glass, 1.8, 0.02),
        SheenKind::Ice => (Class::Glass, 1.31, 0.08),
        SheenKind::Glass => (Class::Glass, 1.5, 0.02),
        SheenKind::Unknown => (Class::Gloss, 1.5, 0.1),
    };
    r.class = class;
    r.ior = ior;
    r.roughness = roughness;
    r.metal = 0.0;
    if class == Class::Glass {
        r.transmission = 1.0;
        r.tint_keep = 0.0;
    }
    r.rule = "the body under a painted sheen";
}

/// What made a material a light, in the record's glow_source bits 5-7 (effective_table.py "glow rule").
pub const GLOW_NONE: u8 = 0;
pub const GLOW_ROW: u8 = 1;
pub const GLOW_NAME: u8 = 2;
pub const GLOW_CLASS: u8 = 3;
/// The game's own bloom pass: a material its `*bloom` twin draws again.
pub const GLOW_BLOOM: u8 = 4;

/// The kind of light a glowing material is, by its own row of rt_marks.tsv, else its model's, and its luminance
/// (candela a square metre of the surface as the eye sees it; CHOSEN, the emitter sweep tunes them). rt_glow.tsv rows
/// `class:<kind>` override the value.
pub fn glow_kind(stem: &str, material: &str) -> (&'static str, f32) {
    rt_marks::material(material).light().or_else(|| rt_marks::model(stem).light()).unwrap_or(rt_marks::PLAIN_LIGHT)
}

/// The light a material of the model `stem` gives: its colour and, last, its strength (0: none; above 0 candela,
/// below 0 a luminance the renderer makes an intensity by the mesh's size).
pub fn glow_of(stem: &str, material: &str, r: &Reading) -> [f32; 4] {
    glow_with_rule(stem, material, r).0
}

/// A glowing material's bright colour (glow_with_rule): what it shows with its own maps, else its emission, else what
/// its animated row shows white, else its colour under full light.
fn bright_colour(r: &Reading) -> [f32; 3] {
    let lamp = luminance(r.glow_lit) > luminance(r.base);
    match r.shown {
        Some(shown) if !lamp && luminance(shown) > 0.02 => shown,
        _ if luminance(r.emission) > 0.05 => r.emission,
        _ if lamp => r.glow_lit,
        _ => r.base,
    }
}

/// A light's colour with its strongest channel at 1.
fn unit_glow(colour: [f32; 3]) -> [f32; 3] {
    let top = colour[0].max(colour[1]).max(colour[2]).max(1e-3);
    [colour[0] / top, colour[1] / top, colour[2] / top]
}

/// The colour a material's own light has (glow_with_rule's `own`).
pub fn own_glow_colour(r: &Reading) -> [f32; 3] {
    unit_glow(bright_colour(r))
}

/// glow_of and what made it a light (GLOW_*). A row of rt_glow.tsv first (a row of one
/// material, `model/material`, before a row of the model); else, past what is no light by data,
/// lava and suns by their names and the bloom pass's materials, at their kind's luminance. An emissive-class
/// material with no row is no light (12-10, Agent 9's mark on the 95 class-lit parts): the game lights nothing from
/// an emissive, and most were sprites (beams, halos, plates) that laid light where the game has none, as the Toad
/// Brigade's headlamp did on Toy Time's block. The real lights among them (torches, lava edges, the sun) have rows.
pub fn glow_with_rule(stem: &str, material: &str, r: &Reading) -> ([f32; 4], u8) {
    const NONE: ([f32; 4], u8) = ([0.0; 4], GLOW_NONE);
    // Water is never a light, whatever its brightness.
    if r.class == Class::Water {
        return NONE;
    }
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    let name = material.to_ascii_lowercase();
    let one = format!("{stem}/{name}");
    // The material's bright colour: its emission, else its colour under full light, else (black at the cook, a row
    // the game animates lights it) what it shows with that row white.
    // What it shows with its own maps first (a lava's red map under a yellow register is red-orange light), unless
    // its row lights it or it shows almost nothing at the cook.
    let colour = bright_colour(r);
    let own = || unit_glow(colour);
    // A row: (its own material's, its colour's numbers, its strength).
    // The highest layer that has a row for the material or its model gives it (a pack's row of the model stands over the
    // shipped row of one of its materials: the pack chose).
    let row = with_glow_tables(|tables| {
        tables
            .iter()
            .find_map(|table| glow_row(table, &one).map(|(c, s)| (true, c, s)).or_else(|| glow_row(table, &stem).map(|(c, s)| (false, c, s))))
            .map(|(single, colour, strength)| {
                let parts: Vec<f32> = colour.split_whitespace().filter_map(|v| v.parse().ok()).collect();
                (single, parts, strength.trim().parse::<f32>().unwrap_or(0.0))
            })
    });
    if let Some((single, parts, strength)) = row {
        // A model's see-through parts (eyes, shadows' blobs) and its eyes are not what glows; a row of the material
        // itself says it is.
        if (r.class == Class::Translucent || is_eye(material)) && !single {
            return NONE;
        }
        let c = if parts.len() == 3 { [parts[0], parts[1], parts[2]] } else { own() };
        // A row of lava or a sun (its strength set by the energy audit) is still a hot body; a row of 0 says its name lies.
        return ([c[0], c[1], c[2], strength], if lava_or_sun(&stem, &name) && strength != 0.0 { GLOW_NAME } else { GLOW_ROW });
    }
    // A far twin's material glows as its near model's of the same name.
    if let Some((near_stem, near_name, near)) = twin_of(&stem, material, true) {
        return glow_with_rule(&near_stem, &near_name, &near);
    }
    // Not a light by data: the sky, a bloom pass's twin (the game's second draw of a glow), an
    // Observatory miniature, a painted sheen that is not drawn while tracing, what light passes through.
    if rt_marks::model(&stem).has(rt_marks::SKY.and(rt_marks::COPY))
        || matches!(r.class, Class::Translucent | Class::Glass | Class::WaterFoam)
        || sheen_layer(&stem, material, r)
    {
        return NONE;
    }
    let rule = if lava_or_sun(&stem, &name) {
        GLOW_NAME
    } else if r.class == Class::Emissive {
        return NONE;
    } else if in_bloom(&stem, &name) {
        GLOW_BLOOM
    } else {
        return NONE;
    };
    // A fixed colour (no row the game animates) that shows under a twentieth of white is no light; a live one the
    // renderer turns on and off as the game does (rt_walk.cpp live_glow).
    if r.glow_source == 0 && luminance(colour) < 0.05 {
        return NONE;
    }
    let (kind, value) = glow_kind(&stem, &name);
    let key = format!("class:{kind}");
    let scale = with_glow_tables(|tables| tables.iter().find_map(|table| glow_row(table, &key)).map(|(_, strength)| strength.trim().parse::<f32>().unwrap_or(value)))
        .unwrap_or(value);
    if !(scale > 0.0) {
        return NONE;
    }
    let c = own();
    ([c[0], c[1], c[2], -scale], rule)
}

/// For a material that shows nothing at the cook, the row (glow_source's codes, as there) that lights it most
/// when white, and what it shows then; None when no row shows a twentieth of white.
fn glow_probe(m: &MaterialIr) -> Option<(u8, [f32; 3])> {
    let whole = luminance(signals(m).unlit);
    let mut best: Option<(f32, u8, [f32; 3])> = None;
    let mut consider = |t: &MaterialIr, code: u8| {
        let lit = signals(t).unlit;
        let rise = luminance(lit) - whole;
        if rise >= 0.05 && best.map_or(true, |b| rise > b.0) {
            best = Some((rise, code, lit));
        }
    };
    for r in 0..3 {
        let mut t = m.clone();
        t.registers[r][..3].copy_from_slice(&[255; 3]);
        consider(&t, 1 + r as u8);
    }
    for k in 0..4 {
        let mut t = m.clone();
        t.constants[k][..3].copy_from_slice(&[255; 3]);
        consider(&t, 4 + k as u8);
    }
    for n in 0..2 {
        let mut t = m.clone();
        t.material_color[n][..3].copy_from_slice(&[255; 3]);
        consider(&t, 8 + n as u8);
    }
    best.map(|(_, code, lit)| (code, lit))
}

/// The maps a material reads through a coordinate made from the normal that are its painted reflections: not those
/// that hold a colour ramp.
pub fn environment_maps(m: &MaterialIr) -> Vec<u8> {
    normal_maps(m).into_iter().filter(|map| !m.ramp_maps.contains(map) && !m.highlight_maps.contains(map)).collect()
}

fn ramp_maps(m: &MaterialIr) -> bool {
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    !m.ramp_maps.is_empty() || m.stages[..count].iter().any(|s: &StageIr| s.map != 0xFF && m.coords.get(s.coord as usize).is_some_and(|c| c.kind == 10 || c.source == 32 || c.source == 33))
}

/// Colour channel `code` as the rasteriser hands it over, with `light` of the lights' sum (0 none, 1 full): the
/// material colour (the register, or mid grey where it is the vertex's) times ambient plus light, clamped.
fn raster_colour(m: &MaterialIr, code: u8, light: f32) -> [f32; 4] {
    raster_colour_with(m, code, light, 0.5)
}

/// The most times a material's program shows its vertex colour (the light a vertex colour holds as the game draws
/// it), at least 1: what its stages multiply the vertex colour by, as its output's slope between a vertex colour of
/// 1/32 and 1/16 grey under full light with every map white (a constant added to it moves no slope; a stage that
/// clamps there only lowers it). A program that doubles its vertex colour twice shows it four times over, Dark
/// Room's stone 2.5 times (twice a register's 0.64 by the vertex colour, then twice again), the common map by vertex
/// colour by two twice. At most VERTEX_SHOWN_MOST; 1 where no stage reads a vertex colour.
pub fn vertex_shown(m: &MaterialIr) -> f32 {
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    if !m.stages[..count].iter().any(|s| s.color_in.iter().any(|&i| i == RASTER_COLOUR)) {
        return 1.0;
    }
    let white = |_: u8| [1.0f32; 4];
    let at = |vertex: f32| {
        let out = evaluate(m, &white, &|code| raster_colour_with(m, code, 1.0, vertex));
        (out[0] + out[1] + out[2]) / 3.0
    };
    let slope = (at(1.0 / 16.0) - at(1.0 / 32.0)) * 32.0;
    if slope.is_finite() { slope.clamp(1.0, VERTEX_SHOWN_MOST) } else { 1.0 }
}
/// The most vertex_shown gives.
pub const VERTEX_SHOWN_MOST: f32 = 4.0;

/// raster_colour with the vertex colour at `vertex` (grey, 0 to 1) where a channel reads it.
fn raster_colour_with(m: &MaterialIr, code: u8, light: f32, vertex: f32) -> [f32; 4] {
    raster_colour_rgb(m, code, light, [vertex, vertex, vertex, 1.0])
}

/// What the game shows of a material under full light: every map at its own mean (`mean`, its painted reflections
/// too; None: mid grey) and its vertex colour at `vertex` (its meshes' mean, 0 to 1), as its stages draw it: the paint a
/// player sees. The census's painted-metal guard reads it (rt_census::painted_not_bare): Bowser's blue coin ramp is
/// blue paint over iron, not bare iron.
pub fn paint_colour(m: &MaterialIr, mean: &dyn Fn(u8) -> Option<[f32; 4]>, vertex: [f32; 3]) -> [f32; 3] {
    let map = |n: u8| mean(n).unwrap_or([0.5, 0.5, 0.5, 1.0]);
    let out = evaluate(m, &map, &|code| raster_colour_rgb(m, code, 1.0, [vertex[0], vertex[1], vertex[2], 1.0]));
    [out[0], out[1], out[2]].map(|v| v.clamp(0.0, 1.0))
}

/// paint_colour with no light but the channels' ambient: the colour a program makes where it does not wash out white.
#[cfg(test)]
pub fn shade_colour(m: &MaterialIr, mean: &dyn Fn(u8) -> Option<[f32; 4]>, vertex: [f32; 3]) -> [f32; 3] {
    let map = |n: u8| mean(n).unwrap_or([0.5, 0.5, 0.5, 1.0]);
    let out = evaluate(m, &map, &|code| raster_colour_rgb(m, code, 0.0, [vertex[0], vertex[1], vertex[2], 1.0]));
    [out[0], out[1], out[2]].map(|v| v.clamp(0.0, 1.0))
}

/// raster_colour with the vertex colour at `vertex` (RGBA, 0 to 1) where a channel reads it. As the game's channels
/// (programs.rs channel_lines): the colour channel makes RGB and its alpha channel A, each its material colour (the
/// vertex's or its register's) times its ambient (the vertex's, ambient_source, or its register's) plus its light,
/// where it is lit. Kingfin's bones take their ambient from the vertex; a lit alpha is lit.
fn raster_colour_rgb(m: &MaterialIr, code: u8, light: f32, vertex: [f32; 4]) -> [f32; 4] {
    let channels = 2 * (m.channel_count as usize).min(2);
    let n = match code {
        0 | 4 => 0usize,
        1 | 5 => 1usize,
        _ => return [0.0; 4],
    };
    if n * 2 >= channels {
        return [1.0; 4];
    }
    let register = |c: [u8; 4]| c.map(|v| f32::from(v) / 255.0);
    let (material, ambient) = (register(m.material_color[n & 1]), register(m.ambient_color[n & 1]));
    let mut out = [0.0; 4];
    for (parts, channel) in [(0..3, &m.channels[n * 2]), (3..4, &m.channels[n * 2 + 1])] {
        for k in parts {
            let base = if channel.material_source != 0 { vertex[k] } else { material[k] };
            out[k] = if channel.enable == 0 {
                base
            } else {
                let amb = if channel.ambient_source != 0 { vertex[k] } else { ambient[k] };
                base * if channel.light_mask != 0 { (amb + light).min(1.0) } else { amb }
            };
        }
    }
    out
}

/// The dark-base rules' reading where its own maps show the art bright. The rules judge the base with every map at mid
/// grey; with its maps at their own means and the painted reflection away (`shown`), a lit art bright enough (the
/// rules' own 0.2) is the colour and the reflection a sheen on it: a strong gloss over that art (the base as the class
/// reads it, maps mid grey, x 2). As a mirror metal (no diffuse) such a surface traced what it faced: TearDrop's Koopa
/// shell a grey rock, Lubba's body, the Bomb planets' ground, the review's floors and stones; 147 materials took
/// the rule, the art bright under many. One whose art stays dark under its own maps (chrome, a dark body) keeps it, as
/// does one with no map but its reflection (Bowser's gold plates). The review's rows come after (finish_with).
pub fn art_over_dark_rule(m: &MaterialIr, r: &mut Reading) {
    const METAL: &str = "the painted reflection carries half the look or more over a dark base";
    const TINT: &str = "a painted reflection carries half the look or more over a dark base, not a metal's hue: its tint is the colour";
    if r.rule != METAL && r.rule != TINT {
        return;
    }
    let Some(art) = r.shown else { return };
    if luminance(art) < 0.2 {
        return;
    }
    let Some(full) = shown_with_maps(m, &|_| Some([0.5, 0.5, 0.5, 1.0])) else { return };
    r.class = Class::Gloss;
    r.metal = 0.0;
    let lifted = full.map(|v| (v * 2.0).clamp(0.0, 1.0));
    // Where the maps at mid grey still read dark (stages that take a map's alpha or its excess over grey), that
    // reading is not the art: the base stays as read, so the hit keeps the material's program (rt_measure.rs: a base
    // a rule changed has none) and its stages draw the art from its own maps. By the mid-grey reading Gearmo's head
    // (caretaker BodyMat2_v: black at mid grey, its face cream under its own maps) took a black base and no program,
    // a dark mirror with no face (RTQA-010).
    if luminance(lifted) < 0.2 {
        r.rule = ART_BY_PROGRAM;
        return;
    }
    r.base = lifted;
    r.rule = "a strong painted reflection over its art, which its own maps show bright (the dark base was its maps at mid grey)";
}

/// art_over_dark_rule's reading where the maps at mid grey stay dark: a gloss over the art its program draws.
pub const ART_BY_PROGRAM: &str = "a strong painted reflection over its art, which its own maps show bright and its program draws";
/// A being's body that the dark-base rule made a bare metal (its own maps show it dark too, so art_over_dark_rule left
/// it): a clear coat over its art, as RTQA-010 asks of every character. Its base back to the one the rule read, so the
/// hit keeps the material's program (rt_measure.rs: a base a rule changed has none) and its stages draw the art. As a
/// metal its base was the painted reflection's hue at full brightness (rt_measure.rs metal_base_of_map): Polari
/// (butler Body1_v), black under a white sheen in the game, traced a pale grey mirror beside Rosalina.
pub fn being_coat_rule(being: bool, r: &mut Reading) {
    if !being || r.class != Class::Metal || r.rule != DARK_BASE_METAL {
        return;
    }
    r.class = Class::Gloss;
    r.metal = 0.0;
    r.base = r.signals.environment_tint;
    r.rule = BEING_COAT;
}
pub const BEING_COAT: &str = "a being's painted reflection over its dark art: a clear coat, its program draws the art";
pub const DARK_BASE_METAL: &str = "the painted reflection carries half the look or more over a dark base";

/// What the material shows under full light with map n at `mean(n)` (RGBA 0-1; None: mid grey), its environment
/// maps black (as signals' full): the art's colour as drawn. None when no stage reads a map that is not an environment's.
pub fn shown_with_maps(m: &MaterialIr, mean: &dyn Fn(u8) -> Option<[f32; 4]>) -> Option<[f32; 3]> {
    let environment = environment_maps(m);
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    if !m.stages[..count].iter().any(|s| s.map != 0xFF && !environment.contains(&s.map)) {
        return None;
    }
    let map = |n: u8| -> [f32; 4] {
        if environment.contains(&n) {
            [0.0, 0.0, 0.0, 1.0]
        } else {
            mean(n).unwrap_or([0.5, 0.5, 0.5, 1.0])
        }
    };
    let out = evaluate(m, &map, &|code| raster_colour(m, code, 1.0));
    Some([out[0], out[1], out[2]].map(|v| v.clamp(0.0, 1.0)))
}

/// A stage's colour input that is the raster colour (GX TEV).
const RASTER_COLOUR: u8 = 10;

/// Colour channel n as the rasteriser hands it over (raster_colour) with its alpha channel lit too: the alpha's own
/// material and ambient alpha, the light added where its channel sums lights.
fn raster_lit(m: &MaterialIr, code: u8, light: f32) -> [f32; 4] {
    raster_colour(m, code, light)
}

/// A lit material whose colour does not rise with light: its program run under no light and under full light (both
/// channels lit as the raster lights them, maps mid grey, painted reflections none) shows no brighter a colour under
/// full light. Its lights reach its alpha alone and never darken its colour (Ghostly's tower and the Galaxy Reactor's
/// stone: the light only adds a glow through the alpha on the faces turned from it), or its ambient is already white;
/// the raster shows its colour whole on every side. The many planets whose colour the lit alpha darkens rise.
pub fn colour_unlit(m: &MaterialIr) -> bool {
    let channels = 2 * (m.channel_count as usize).min(2);
    if !(0..channels).any(|k| m.channels[k].enable != 0 && m.channels[k].light_mask != 0) {
        return false;
    }
    let environment = environment_maps(m);
    let map = |n: u8| -> [f32; 4] { if environment.contains(&n) { [0.0, 0.0, 0.0, 1.0] } else { [0.5, 0.5, 0.5, 1.0] } };
    let shown = |light: f32| {
        let c = evaluate(m, &map, &|code| raster_lit(m, code, light));
        luminance([c[0], c[1], c[2]].map(|v| v.clamp(0.0, 1.0)))
    };
    shown(1.0) - shown(0.0) <= COLOUR_RISE_LEAST
}

/// The least rise in the colour's luminance from no light to full light that makes a lit material's colour lit: an
/// 8-bit step and a half.
const COLOUR_RISE_LEAST: f32 = 0.006;

pub fn signals(m: &MaterialIr) -> Signals {
    let channels = 2 * (m.channel_count as usize).min(2);
    let lit_channel = |k: usize| m.channels[k].enable != 0 && m.channels[k].light_mask != 0;
    let lit = (0..channels).any(lit_channel);
    let environment = environment_maps(m);
    let grey = [0.5f32, 0.5, 0.5, 1.0];
    let raster = |light: f32| move |code: u8| -> [f32; 4] { raster_colour(m, code, light) };
    let map = |environment_value: f32| {
        let environment = environment.clone();
        move |n: u8| -> [f32; 4] { if environment.contains(&n) { [environment_value, environment_value, environment_value, 1.0] } else { grey } }
    };
    let unlit = evaluate(m, &map(0.0), &raster(0.0));
    let full = evaluate(m, &map(0.0), &raster(1.0));
    let mirrored = evaluate(m, &map(1.0), &raster(1.0));
    let tint = [mirrored[0] - full[0], mirrored[1] - full[1], mirrored[2] - full[2]].map(|v| v.max(0.0));
    let share = luminance(tint) / luminance([mirrored[0], mirrored[1], mirrored[2]].map(|v| v.clamp(0.0, 1.0))).max(1e-3);
    let (hue, saturation) = hue_saturation(tint);
    let count = (m.pixel_stage_count as usize).min(m.stages.len());
    // The reflection a darker vertex colour leaves: one the program multiplies by the vertex colour (Bowser's Star
    // Reactor's arena: vertex colour + its glow + the map x the vertex colour - a half) takes the art's hue at each
    // vertex, its green walls and yellow and blue tower, where one tint for the material (grey under the vertex grey
    // the rules judge by) drew them all a grey teal over a dim base.
    let vertex_colour = channels != 0 && m.channels[0].material_source != 0;
    let by_vertex = vertex_colour && !environment.is_empty() && luminance(tint) > 0.02 && {
        let dim = |code: u8| -> [f32; 4] { raster_colour_with(m, code, 1.0, 0.25) };
        let full_dim = evaluate(m, &map(0.0), &dim);
        let mirrored_dim = evaluate(m, &map(1.0), &dim);
        let tint_dim = [mirrored_dim[0] - full_dim[0], mirrored_dim[1] - full_dim[1], mirrored_dim[2] - full_dim[2]].map(|v| v.max(0.0));
        luminance(tint_dim) <= VERTEX_FOLLOW * luminance(tint)
    };
    Signals {
        lit,
        specular: (0..channels).any(|k| lit_channel(k) && m.channels[k].attenuation == 0),
        vertex_colour: channels != 0 && m.channels[0].material_source != 0,
        environment: !environment.is_empty(),
        ramp: ramp_maps(m),
        bump: m.coords.iter().any(|c| c.source == 2 || c.source == 3),
        warp: m.has_indirect && m.stages[..count].iter().any(|s| s.warp.iter().any(|&b| b != 0)),
        alpha_test: !alpha_test_always(m),
        blend: match (m.blend_type, m.blend_src, m.blend_dst) {
            (0, _, _) => 0,
            // Drawn blended for a fade of the whole material (material_marks.rs mark_fades): opaque to the class rules.
            (1, 4, 5) if m.fade_opaque => 0,
            (1, 4, 5) => 1,
            (1, _, 1) => 2,
            _ => 3,
        },
        two_sided: m.cull == 0,
        depth_write: m.depth_write != 0,
        animated_coords: m.matrices.len() > 0 && m.coords.iter().any(|c| c.matrix != NONE),
        environment_share: if environment.is_empty() { 0.0 } else { share.clamp(0.0, 1.0) },
        unlit: [unlit[0], unlit[1], unlit[2]].map(|v| v.clamp(0.0, 4.0)),
        lit_gain: [full[0] - unlit[0], full[1] - unlit[1], full[2] - unlit[2]].map(|v| v.clamp(-4.0, 4.0)),
        environment_tint: tint.map(|v| v.clamp(0.0, 1.0)),
        environment_hue: hue,
        environment_saturation: saturation,
        environment_by_vertex: by_vertex,
    }
}

/// A reflection that falls to this share of itself or less when the vertex colour halves follows the vertex colour
/// (a product halves it; a sum leaves it whole).
const VERTEX_FOLLOW: f32 = 0.75;

/// Whether the alpha test passes whatever the alpha (nebula_model.h `nebula_alpha_test_always`).
fn alpha_test_always(m: &MaterialIr) -> bool {
    let (a, b) = (m.alpha_comp0, m.alpha_comp1);
    match m.alpha_op {
        0 => a == 7 && b == 7,
        1 => a == 7 || b == 7,
        2 => (a == 0 && b == 7) || (a == 7 && b == 0),
        3 => (a == 0 && b == 0) || (a == 7 && b == 7),
        _ => false,
    }
}

/// The class and numbers the signals give (the design's 2b.3, the rules that need the material alone).
/// A clear material's index and roughness (rt_marks.tsv): crystal 1.8 (as the art asks), ice 1.31 and a little rough,
/// other glass 1.5.
fn clear_kind(stem: &str, name: &str) -> (f32, Option<f32>) {
    let marks = rt_marks::model(stem).and(rt_marks::material(name));
    if marks.has(rt_marks::CRYSTAL) {
        (1.8, None)
    } else if marks.has(rt_marks::ICE) {
        (1.31, Some(0.08))
    } else {
        (1.5, None)
    }
}

/// What the cook adds to a glTF material's factors from its maps and mesh (model_write: the maps' level 0).
#[derive(Clone, Copy, Debug)]
pub struct PbrMeans {
    /// The metal-roughness map's mean blue (metal) and green (roughness), 0 to 1; 1 without the map.
    pub metal: f32,
    pub roughness: f32,
    /// The emissive map's mean colour, linear; white without the map.
    pub emissive: [f32; 3],
    /// Its mesh's colours (COLOR_0) multiply its base colour.
    pub vertex_colour: bool,
}

impl Default for PbrMeans {
    fn default() -> PbrMeans {
        PbrMeans { metal: 1.0, roughness: 1.0, emissive: [1.0; 3], vertex_colour: false }
    }
}

/// What a ray reads of a glTF material: glTF says each number itself, so
/// nothing is evaluated. The tracer reads no metal-roughness map: each factor is cooked times its map's mean. The base
/// colour is the factor alone: the tracer multiplies it by texture 0 at the hit.
pub fn pbr_reading(p: &PbrMaterial, means: &PbrMeans) -> Reading {
    let unlit = p.flags & PBR_UNLIT != 0;
    let blend = p.alpha_mode == PBR_BLEND;
    let base = [p.base_color[0], p.base_color[1], p.base_color[2]].map(|v| v.clamp(0.0, 1.0));
    let metal = (p.metal * means.metal).clamp(0.0, 1.0);
    // Under the game's matte (shade_core.hlsli kShadeMatte, 0.95): a fully rough PBR dielectric keeps its Fresnel.
    const PBR_ROUGH_MOST: f32 = 0.94;
    let roughness = (p.roughness * means.roughness).clamp(0.0, PBR_ROUGH_MOST);
    // KHR_materials_unlit: the base colour is what it shows, with no light.
    let emission = if unlit { base } else { [0, 1, 2].map(|k| (p.emissive[k] * means.emissive[k]).max(0.0)) };
    let transmission = p.transmission.unwrap_or(if blend { 1.0 - p.base_color[3].clamp(0.0, 1.0) } else { 0.0 });
    // The emissive carries the look: unlit, or its glow at least as bright as what light shows of its base.
    let glows = unlit || (luminance(emission) > 0.05 && luminance(emission) >= luminance(base));
    let (class, rule) = if blend && p.transmission.is_some_and(|t| t > 0.0) {
        (Class::Glass, "glTF: blended, with KHR_materials_transmission")
    } else if blend {
        (Class::Translucent, "glTF: blended")
    } else if metal >= 0.5 {
        (Class::Metal, "glTF: metallic 0.5 or more")
    } else if glows {
        (Class::Emissive, "glTF: unlit, or its emissive carries the look")
    } else if roughness <= 0.4 {
        (Class::Gloss, "glTF: roughness 0.4 or less")
    } else {
        (Class::Dielectric, "glTF: rough, not metal")
    };
    let signals = Signals {
        lit: !unlit,
        vertex_colour: means.vertex_colour,
        alpha_test: p.alpha_mode == PBR_MASK,
        blend: u8::from(blend),
        two_sided: p.flags & PBR_DOUBLE_SIDED != 0,
        depth_write: !blend,
        unlit: emission,
        lit_gain: if unlit { [0.0; 3] } else { base },
        ..Signals::default()
    };
    Reading {
        decided: Decided::default(),
        class,
        signals,
        base,
        emission,
        roughness,
        metal,
        ior: p.ior,
        transmission,
        rule,
        glow_source: 0,
        glow_lit: [0.0; 3],
        shown: None,
        thickness: 0.0,
        env_tint: [0.0; 3],
        env_map: 0xFF,
        body: -1.0,
        shine: -1.0,
        tint_keep: -1.0,
        traced_hidden: false,
        traced_lens: false,
        traced_raster: false,
        metal_kind: 255, // its colour as the file gives it
        through: 0.0,
        twin_backface: false,
        wave_scale: 1.0,
        keep_program: false,
        hot_hue: false,
        review_colour: None,
    }
}

/// A surface shader's `ray` rows (materials.md 3.4 layer 3) over what the cook read of its material's factors:
/// each row given replaces its number; a class named sets the rule that says so. Colours are clamped as the reading's.
pub fn apply_ray_rows(r: &mut Reading, rows: &super::model_ir::RayRows) {
    if let Some(class) = rows.class.as_deref().and_then(Class::by_name) {
        r.class = class;
        r.rule = "shader.json ray: class";
    }
    if let Some(base) = rows.base {
        r.base = base.map(|v| v.clamp(0.0, 1.0));
        r.signals.lit_gain = if r.signals.lit { r.base } else { [0.0; 3] };
    }
    if let Some(e) = rows.emission {
        r.emission = e.map(|v| v.max(0.0));
        r.signals.unlit = r.emission;
    }
    if let Some(v) = rows.roughness {
        r.roughness = v.clamp(0.0, 1.0);
    }
    if let Some(v) = rows.metal {
        r.metal = v.clamp(0.0, 1.0);
    }
    if let Some(v) = rows.through {
        r.transmission = v.clamp(0.0, 1.0);
    }
}

/// A surface shader's `ray` numbers the cook's own rules set while it finishes a record (finish_with, after its class
/// rules, before the review's rows): ior, thickness, body, shine, tint_keep, traced, sun_through and metal_kind. A
/// metal's kind is applied as metal_finish does (rt_measure::finish_reading).
pub fn ray_numbers(r: &mut Reading, rows: &super::model_ir::RayRows) {
    if let Some(v) = rows.ior {
        r.ior = v.clamp(1.0, 3.0);
    }
    if let Some(v) = rows.thickness {
        r.thickness = v.max(0.0);
    }
    if let Some(v) = rows.body {
        r.body = v.clamp(0.0, 1.0);
    }
    if let Some(v) = rows.shine {
        r.shine = v.clamp(0.0, 16.0);
    }
    if let Some(v) = rows.tint_keep {
        r.tint_keep = v.clamp(0.0, 1.0);
    }
    if let Some(v) = rows.traced_hidden {
        r.traced_hidden = v;
    }
    if let Some(v) = rows.sun_through {
        r.through = v.clamp(0.0, 1.0);
    }
    if let Some(v) = rows.metal_kind {
        r.metal_kind = v;
    }
}

/// A surface shader's `ray` glow as the record's glow: its colour (the material's own, glow_with_rule's, where it
/// names none) and its strength.
pub fn ray_glow(r: &Reading, glow: &super::model_ir::RayGlow) -> [f32; 4] {
    let c = glow.colour.unwrap_or_else(|| own_glow_colour(r));
    [c[0], c[1], c[2], glow.strength]
}

/// Falling water (rt_marks.tsv): a waterfall's or a splash's sheet, or foam.
pub(super) fn falling_water(name: &str) -> bool {
    rt_marks::material(name).has(rt_marks::FALL)
}

/// WaterFoam's numbers: matte (roughness 1: no mirror of its own), a lit sheet that lets half the light through, no
/// tint of its art's (white water scatters white), water's index.
fn foam_numbers(r: &mut Reading) {
    r.class = Class::WaterFoam;
    r.roughness = 1.0;
    r.metal = 0.0;
    r.ior = 1.33;
    r.transmission = 0.5;
    r.tint_keep = 0.0;
}

pub fn read(m: &MaterialIr) -> Reading {
    let s = signals(m);
    let full = [s.unlit[0] + s.lit_gain[0], s.unlit[1] + s.lit_gain[1], s.unlit[2] + s.lit_gain[2]];
    // Maps were mid grey: twice the result is the colour under a white map, the nearest thing to a base colour the
    // material alone gives (the textures' own means refine it at the cook).
    let base = full.map(|v| (v * 2.0).clamp(0.0, 1.0));
    let dark_base = luminance(full) < 0.2;
    let env_map = environment_maps(m).first().copied().unwrap_or(0xFF);
    let mut r = Reading {
        decided: Decided::default(),
        class: Class::Dielectric,
        signals: s,
        base,
        emission: [0.0; 3],
        roughness: 0.45,
        metal: 0.0,
        ior: 1.5,
        transmission: 0.0,
        rule: "",
        glow_source: 0,
        glow_lit: [0.0; 3],
        shown: None,
        thickness: 0.0,
        env_tint: unit_colour(s.environment_tint),
        env_map,
        body: -1.0,
        shine: -1.0,
        tint_keep: -1.0,
        traced_hidden: false,
        traced_lens: false,
        traced_raster: false,
        metal_kind: 0,
        through: 0.0,
        twin_backface: false,
        wave_scale: 1.0,
        keep_program: false,
        hot_hue: false,
        review_colour: None,
    };
    let metal_hue = s.environment_saturation < 0.15 || (8.0..=60.0).contains(&s.environment_hue);
    if s.blend == 2 {
        // Only what is added to the picture behind it is a glow by the data alone: a blended, bright, unlit surface
        // may as well be water or cracked crystal (the first audit's mistakes). The game's draw category settles
        // the rest at run time (bloom and glare buffers).
        r.class = Class::Emissive;
        r.emission = s.unlit.map(|v| (v * 2.0).min(4.0));
        r.rule = "added to what is behind it";
    } else if s.blend != 0 && falling_water(&m.name) {
        // A waterfall's sheet is drawn as glass is (warped or reflecting, blended), but its colour is the white water
        // (an aerated, lit, translucent sheet; not glass, whose colour gives way to what is behind it, and not
        // deep water, which absorbs by depth).
        foam_numbers(&mut r);
        r.rule = "falling water or foam (rt_marks.tsv), blended";
    } else if s.blend != 0 && (s.environment || s.warp) {
        r.class = Class::Glass;
        r.roughness = 0.02;
        r.transmission = 1.0;
        r.rule = "blended with a painted reflection or a warp";
    } else if s.blend != 0 {
        r.class = Class::Translucent;
        r.transmission = 0.5;
        r.rule = "blended, no reflection";
    } else if s.ramp {
        r.class = Class::Ramp;
        r.rule = "a ramp map";
    } else if s.environment && s.environment_share >= 0.5 && dark_base && metal_hue {
        r.class = Class::Metal;
        r.metal = 1.0;
        r.roughness = 0.15;
        r.base = s.environment_tint;
        r.rule = "the painted reflection carries half the look or more over a dark base";
    } else if s.environment && !s.lit && s.environment_share >= 0.3 && metal_hue {
        // Not lit at all and a third or more of it a painted reflection, in a metal's hue: the art's way to draw
        // metal that keeps its brightness everywhere (coins).
        r.class = Class::Metal;
        r.metal = 1.0;
        r.roughness = 0.2;
        r.rule = "unlit, a third or more a painted reflection in a metal's hue";
    } else if s.environment && s.environment_share >= 0.5 && !dark_base {
        r.class = Class::Gloss;
        r.roughness = 0.1;
        r.rule = "a strong painted reflection over a bright base";
    } else if s.environment || s.specular {
        r.class = Class::Gloss;
        r.roughness = if s.environment { 0.2 } else { 0.3 };
        r.rule = if s.environment { "a painted reflection over a lit base" } else { "an authored highlight" };
        if s.environment && s.environment_share >= 0.5 && dark_base {
            // Half its look or more is the painted reflection over a dark base (a painted pipe's green, a lacquered
            // post's red): its colour is the reflection's tint, as a metal's is; the dark base alone traced it black
            // under a night sky.
            r.base = s.environment_tint;
            r.rule = "a painted reflection carries half the look or more over a dark base, not a metal's hue: its tint is the colour";
        }
    } else if !s.lit {
        r.class = Class::Painted;
        r.roughness = 0.9;
        r.rule = "not lit, opaque";
    } else {
        // No highlight and no painted reflection: the game shows it matte (grass, earth, sand, wood, stone): a fully
        // rough dielectric. The traced sun leaves a faint sheen at grazing angles and no glare: at 0.45 its highlight
        // burned white on a backlit field; at 0.8 a backlit dune seen low took 0.15 to 0.43 of the sun's light as a
        // grey sheen (GGX's forward lobe by Fresnel), as bright as the sand's own gold, and Dusty Dune's sands showed
        // pale; at 1 a third of that.
        r.roughness = 1.0;
        r.rule = "lit, opaque, no painted reflection";
    }
    // A lit opaque material whose shine is a painted highlight sprite (no painted reflection of its own): a gloss
    // with the sprite's roughness and no painted bit, so the tracer gives it a mirror by Fresnel, not by a share.
    if !m.highlight_maps.is_empty() && s.lit && s.blend == 0 && r.env_map == 0xFF && matches!(r.class, Class::Dielectric | Class::Gloss) {
        r.class = Class::Gloss;
        r.roughness = m.highlight_rough;
        r.rule = "a painted highlight sprite: the traced sun's highlight and a mirror by Fresnel";
    }
    // Holes are not a look (14.2 change 1): an alpha-tested material keeps the class its look gives; a two-sided one
    // is a thin sheet that lets some light through.
    if s.alpha_test && s.blend == 0 && s.two_sided {
        r.transmission = r.transmission.max(0.25);
    }
    r.glow_source = glow_source(m);
    // An emissive surface black at the cook is lit by a row the game animates: that row, and what it shows.
    if r.class == Class::Emissive && r.glow_source == 0 && luminance(r.signals.unlit) < 0.02 {
        if let Some((code, lit)) = glow_probe(m) {
            r.glow_source = code;
            r.glow_lit = lit;
        }
    }
    r
}

/// A colour with its largest channel at 1 (black stays black).
/// Its painted reflection's colour as the draw's stage gives it, largest channel 1: what the tracer multiplies its map's
/// sample by (rt_common.hlsli rt_env_tint; the RTMT record's env_tint, rt_measure::record). The map's own colour is in
/// that sample, so the record leaves out the map's mean that env_tint carries for the cook's colour rules (a metal's
/// base, coat_in_its_sheen): with it a gold map showed its gold twice (the Launch Star a flat orange, its white
/// highlights orange). Zero where it has no painted reflection's colour.
pub fn env_stage_tint(r: &Reading) -> [f32; 3] {
    if r.env_tint == [0.0; 3] {
        return [0.0; 3];
    }
    let stage = unit_colour(r.signals.environment_tint);
    if stage == [0.0; 3] { r.env_tint } else { stage }
}

fn unit_colour(c: [f32; 3]) -> [f32; 3] {
    let top = c[0].max(c[1]).max(c[2]);
    if top <= 1e-4 {
        return [0.0; 3];
    }
    c.map(|v| (v / top).clamp(0.0, 1.0))
}

/// Which of the material's colours carries what it shows unlit, as the record's glow_source (rt_measure.rs):
/// 1 + the NEBULA_ROW_* code (registers 1 to 3: 0 to 2, constants 0 to 3: 3 to 6, material colours: 7, 8) of the one
/// whose loss darkens the unlit result most, when that is a quarter of it or more; 16 the vertex colour; 0 none (a
/// glow then keeps the colour it was cooked with).
pub fn glow_source(m: &MaterialIr) -> u8 {
    let shown = |m: &MaterialIr| luminance(signals(m).unlit);
    let whole = shown(m);
    if whole < 0.02 {
        return 0;
    }
    let mut best = (0.0f32, 0u8);
    let mut consider = |drop: f32, code: u8| {
        if drop > best.0 {
            best = (drop, code);
        }
    };
    for r in 0..3 {
        let mut t = m.clone();
        t.registers[r][0] = 0;
        t.registers[r][1] = 0;
        t.registers[r][2] = 0;
        consider(whole - shown(&t), 1 + r as u8);
    }
    for k in 0..4 {
        let mut t = m.clone();
        t.constants[k][0] = 0;
        t.constants[k][1] = 0;
        t.constants[k][2] = 0;
        consider(whole - shown(&t), 4 + k as u8);
    }
    for n in 0..2 {
        let mut t = m.clone();
        t.material_color[n][0] = 0;
        t.material_color[n][1] = 0;
        t.material_color[n][2] = 0;
        consider(whole - shown(&t), 8 + n as u8);
    }
    if m.channel_count != 0 && m.channels[0].material_source != 0 {
        // The vertex colour: the reading takes it as mid grey; with the register as black instead, what it carried.
        let mut t = m.clone();
        t.channels[0].material_source = 0;
        t.material_color[0] = [0, 0, 0, t.material_color[0][3]];
        consider(whole - shown(&t), 16);
    }
    if best.0 >= 0.25 * whole {
        best.1
    } else {
        0
    }
}

/// Water surfaces (data/rt_water.tsv): a model's file stem and a material name (a trailing `*`:
/// names that begin so), both in any case.
const WATER_TABLE: &str = include_str!("../../data/rt_water.tsv");

/// One row of data/rt_water.tsv.
#[derive(Clone, Debug, PartialEq)]
pub struct WaterRow {
    /// The model's file stem, lower case.
    pub model: String,
    /// The material's name, or its beginning and a trailing `*`.
    pub material: String,
    /// `twin_backface` 1: the material is the back-face twin of a coplanar front and back pair of water sheets (the
    /// spec's CxSeaMat and FxSeaMatBuckFace, GxCupMat and BxCupMatBackFace, WaterFace and WaterBack, and the waterfalls'
    /// FallBackFaceMat). Empty or 0: not.
    pub twin_backface: bool,
    /// `wave_scale`, 0 to 1: 1 the open sea's waves (OceanBowl, OceanSphere and the sea materials), 0.25 to 0.45 a calm
    /// spring, pool or fountain, 0 a wall of a water model (no body's surface). Empty: 1.
    pub wave_scale: f32,
}

/// data/rt_water.tsv: header `model`, `material`, then optionally `twin_backface` and `wave_scale` (a name's `_` may be
/// a space); `#` lines and empty lines are skipped, a row may be shorter than the header (the cells it leaves out are
/// empty).
#[derive(Clone, Debug, Default, PartialEq)]
pub struct WaterTable(pub Vec<WaterRow>);

impl WaterTable {
    /// The table as its text says it. A column this reader does not know, a row without a model or a material, a
    /// `twin_backface` that is not 0 or 1 and a `wave_scale` that is not a number from 0 to 1 are refused, naming the
    /// line and its row.
    pub fn parse(text: &str) -> anyhow::Result<WaterTable> {
        Self::parse_in(text, "rt_water.tsv")
    }

    /// parse, the table's file named as `label` in what it refuses (a pack's `NebulaData/RtWater.tsv`).
    pub fn parse_in(text: &str, label: &str) -> anyhow::Result<WaterTable> {
        let mut head: Option<Vec<String>> = None;
        let mut rows = Vec::new();
        for (number, line) in text.lines().enumerate() {
            let (number, line) = (number + 1, line.trim_end_matches('\r'));
            if line.trim().is_empty() || line.starts_with('#') {
                continue;
            }
            let cells: Vec<&str> = line.split('\t').collect();
            let Some(head) = &head else {
                let names: Vec<String> = cells.iter().map(|c| c.trim().to_ascii_lowercase().replace('_', " ")).collect();
                if let Some(unknown) = names.iter().find(|n| !matches!(n.as_str(), "model" | "material" | "twin backface" | "wave scale")) {
                    anyhow::bail!("{label} line {number}: the column {unknown:?} is not one of model, material, twin_backface, wave_scale");
                }
                for needed in ["model", "material"] {
                    if !names.iter().any(|n| n == needed) {
                        anyhow::bail!("{label} line {number}: no {needed} column");
                    }
                }
                if let Some(again) = names.iter().enumerate().find(|(i, n)| names[..*i].contains(n)) {
                    anyhow::bail!("{label} line {number}: the column {:?} is given twice", again.1);
                }
                head = Some(names);
                continue;
            };
            let cell = |what: &str| head.iter().position(|h| h == what).and_then(|c| cells.get(c)).map_or("", |v| v.trim());
            let (model, material) = (cell("model"), cell("material"));
            if model.is_empty() || material.is_empty() {
                anyhow::bail!("{label} line {number}: a row needs a model and a material");
            }
            let at = format!("{label} line {number} ({model} {material})");
            let twin_backface = match cell("twin backface") {
                "" | "0" => false,
                "1" => true,
                other => anyhow::bail!("{at}: twin_backface {other:?} is not 0 or 1"),
            };
            let wave_scale = match cell("wave scale") {
                "" => 1.0,
                other => other
                    .parse::<f32>()
                    .ok()
                    .filter(|v| v.is_finite() && (0.0..=1.0).contains(v))
                    .ok_or_else(|| anyhow::anyhow!("{at}: wave_scale {other:?} is not a number from 0 to 1"))?,
            };
            rows.push(WaterRow { model: model.to_ascii_lowercase(), material: material.to_string(), twin_backface, wave_scale });
        }
        if head.is_none() {
            anyhow::bail!("{label}: no header row");
        }
        Ok(WaterTable(rows))
    }

    /// The first row for the material `name` of the model `stem` (its file stem).
    pub fn row_for(&self, stem: &str, name: &str) -> Option<&WaterRow> {
        // C-13: the table's own rows, by the names they are for.
        let find = |name: &str| self.0.iter().find(|row| row.model.eq_ignore_ascii_case(stem) && name_matches(&row.material, name));
        find(name).or_else(|| find(copy_of(name)?))
    }

    /// The table this cooker ships.
    pub fn shipped() -> &'static WaterTable {
        static TABLE: std::sync::OnceLock<WaterTable> = std::sync::OnceLock::new();
        TABLE.get_or_init(|| WaterTable::parse(WATER_TABLE).expect("data/rt_water.tsv"))
    }
}

/// The review's overrides (data/rt_materials.tsv).
const MATERIALS_TABLE: &str = include_str!("../../data/rt_materials.tsv");

pub(crate) fn name_matches(pattern: &str, name: &str) -> bool {
    let (pattern, name) = (pattern.trim().to_ascii_lowercase(), name.to_ascii_lowercase());
    match pattern.strip_suffix('*') {
        // C-13: a table's row for the names that begin so.
        Some(head) => name.starts_with(head),
        None => pattern == name,
    }
}

/// What the tracer takes a surface for: its finished record's numbers and the family of its substance. One answer for the
/// two things the cook writes of a surface (the record and the tracer's class), so they cannot part.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Traced {
    pub class: Class,
    pub roughness: f32,
    pub metal: f32,
    pub ior: f32,
}

pub fn traced_of(s: &materials_table::Surface, family: Family) -> Traced {
    let clear = s.transport != Transport::Opaque;
    let class = if family == Family::Metal || s.metalness >= 0.5 {
        Class::Metal
    } else {
        match family {
            Family::Water if clear => Class::Water,
            Family::Water => Class::WaterFoam,
            Family::Glass | Family::Gem | Family::Ice | Family::Film if clear => Class::Glass,
            Family::Ghost | Family::Membrane | Family::Liquid if clear => Class::Translucent,
            _ if s.coat > 0.0 || s.roughness < 0.5 => Class::Gloss,
            _ => Class::Dielectric,
        }
    };
    Traced { class, roughness: s.roughness, metal: s.metalness, ior: s.ior }
}

/// What materials.tsv says of one material (rt_measure::table_surfaces): the surface its record is made of and what it
/// is made of.
#[derive(Clone, Copy, Debug)]
pub struct OfTable {
    pub surface: materials_table::Surface,
    pub family: Family,
    /// Its row's `art=warp`: the record's picture is the bend map (pbr_pack.rs warp_picture).
    pub art_warp: bool,
}

impl OfTable {
    pub fn new(row: &materials_table::Row, substance: &Substance) -> OfTable {
        OfTable { surface: materials_table::surface(row, substance, materials_table::ArtColour::MAP), family: substance.family, art_warp: row.set.art_warp }
    }
}

/// The class a material with a row of materials.tsv is traced as: what its substance is (traced_of), whatever the cook
/// had guessed from its stages or an older review row had said (`read`). What a substance cannot say stays as read: a
/// light, a picture that shows itself (a review row's `painted`, or an unlit one on no metal or glass), what only adds
/// light (blend 2), what is drawn through (a blend over the frame), and water whitened by its fall.
pub fn table_class(read: Class, reviewed: bool, blend: u8, family: Family, wanted: Class) -> Class {
    let opaque = matches!(wanted, Class::Gloss | Class::Dielectric);
    match read {
        Class::Emissive => read,
        _ if family == Family::None || blend == 2 => read,
        // A membrane (a wing, a film) is lit. Drawn blended it is the thin kind of glass, which the clear layer
        // lights: as translucent the game's own unlit draw stayed, and shone in the dark. Cut out or opaque it is a
        // surface like any other.
        _ if family == Family::Membrane => if blend == 1 { Class::Glass } else { Class::Gloss },
        Class::Painted if opaque || reviewed && wanted != Class::Metal => read,
        Class::Translucent | Class::Glass if blend != 0 && (opaque || wanted == Class::Metal) => Class::Translucent,
        Class::WaterFoam if wanted == Class::Water => read,
        _ => wanted,
    }
}

/// Glass the tracer takes for something else than a pane by the index its review row gives it (rt_transmit.hlsl crystal and
/// water_body, rt_bubble.hlsli kRtAirMost): a cut stone, a globe of water, a body of air.
fn known_by_its_index(r: &Reading) -> bool {
    use super::rt_census::{AIR_MOST, WATER_GLOBE_IOR, WATER_GLOBE_THICKNESS};
    r.ior >= 1.7 || r.ior < AIR_MOST || (r.ior - WATER_GLOBE_IOR).abs() < 0.015 && r.thickness >= WATER_GLOBE_THICKNESS
}

/// The table's last word over the cook's guesses and the shipped review rows: the class its substance is, and the
/// record's own numbers, so the tracer and the surface record say one thing of the surface.
fn table_settles(t: &OfTable, stem: &str, name: &str, r: &mut Reading) {
    let reviewed = r.rule == REVIEW_RULE;
    let class = table_class(r.class, reviewed, r.signals.blend, t.family, traced_of(&t.surface, t.family).class);
    if class != r.class {
        r.class = class;
        r.transmission = if matches!(class, Class::Glass | Class::Water) { 1.0 } else { 0.0 };
        r.rule = TABLE_RULE;
        // The clear classes' own: untinted, and a shell where its name gives no body of its own (finish_with_layers).
        if matches!(class, Class::Glass | Class::Water) && t.family != Family::Membrane {
            r.tint_keep = 0.0;
        }
        if class == Class::Glass && clear_kind(stem, &name.to_ascii_lowercase()).1.is_none() && t.surface.ior < 1.7 {
            r.thickness = 0.0;
        }
    }
    // What no substance says of a pane stays the review row's: its silvering (a back-silvered floor, a ring) and the index
    // and skin of what the tracer knows by its index: a cut stone (1.7 and over), a ball of water in glass (a water globe:
    // as a window pane's 1.5 it bent the view, and the planet's far side and core were not seen in it) and a body of air.
    let pane = reviewed && r.class == Class::Glass;
    if !(pane && known_by_its_index(r)) {
        r.roughness = t.surface.roughness;
        r.ior = t.surface.ior;
    }
    if !pane {
        r.metal = t.surface.metalness;
    }
    if r.class == Class::Metal {
        // The kind whose reflectance is nearest the record's (METAL_KINDS), or its art's colour.
        let off = |f0: [f32; 3]| (0..3).map(|c| (f0[c] - t.surface.f0[c]).abs()).sum::<f32>();
        let nearest = METAL_KINDS.iter().enumerate().min_by(|a, b| off(a.1 .1).total_cmp(&off(b.1 .1)));
        r.metal_kind = if t.surface.f0_from_art { 255 } else { nearest.map_or(255, |(k, _)| k as u8 + 1) };
    }
    // What the shipped row decided of the numbers is the table's now; its colour stays decided, and so does the light it
    // gives a surface whose substance has none (pbr_pack.rs by_review: a coin, a ? block, a Launch Star).
    r.decided = Decided { colour: r.decided.colour, emission: r.decided.emission, ..Default::default() };
}

pub const TABLE_RULE: &str = "what it is made of (materials.tsv)";

/// What the tables say of the material `name` of the model `stem` (its file stem): water first, then the review's
/// overrides, last. `measured`: the thickness its meshes give.
pub fn finish(stem: &str, name: &str, measured: f32, r: &mut Reading) {
    finish_with(stem, name, measured, &super::model_ir::RayRows::default(), r);
}

/// finish, a shader's `ray` numbers (ray_numbers) over the cook's own before the review's rows.
///
/// The tables are the shipped ones with a pack's over them while a pack cooks (pack_tables.rs): a pack's water row for
/// the material stands over the shipped one, and its review rows apply after the shipped rows, field by field.
pub fn finish_with(stem: &str, name: &str, measured: f32, ray: &super::model_ir::RayRows, r: &mut Reading) {
    finish_with_table(None, stem, name, measured, ray, r);
}

/// finish_with for a material with a row of materials.tsv (`table`): the row has the last word over the guesses, and a
/// pack's rows come after it.
pub fn finish_with_table(table: Option<&OfTable>, stem: &str, name: &str, measured: f32, ray: &super::model_ir::RayRows, r: &mut Reading) {
    let packs = pack_tables::current();
    let mut water = vec![WaterTable::shipped()];
    let mut review = vec![ReviewTable::shipped()];
    if let Some(packs) = &packs {
        water.extend(packs.water.iter());
        review.extend(packs.materials.iter());
    }
    finish_with_layers(&water, &review, table, stem, name, measured, ray, r);
}

/// Whether a review row (the shipped table's, then a cooking pack's) gives the material `name` of the model `stem` the
/// `kind` sprite: its painted highlight sprites are read, when traced, as its painted reflection (sprite_as_reflection),
/// where the cook would give the traced sun's highlight in their place. Flip-Swap's panels: the game's sprite through
/// the eye's normal draws white dashes round the ? and along the edges (RTAAA-015); the sun's traced highlight drew none.
pub fn sprite_kept(stem: &str, name: &str) -> bool {
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    let packs = pack_tables::current();
    let mut review = vec![ReviewTable::shipped()];
    if let Some(packs) = &packs {
        review.extend(packs.materials.iter());
    }
    review.iter().any(|table| table.sprite_kept(&stem, name))
}

/// The material as the tracer reads a kept sprite (sprite_kept): its highlight sprites no longer set apart, so they
/// are its painted reflection maps (environment_maps), read through their own coordinate (the eye's normal) as the
/// game reads them. The raster's program is compiled from the material as it is: this copy is the tracer's alone.
pub fn sprite_as_reflection(m: &MaterialIr) -> MaterialIr {
    MaterialIr { highlight_maps: Vec::new(), highlight_rough: 0.0, ..m.clone() }
}

/// finish_with over the water and review tables given (the shipped ones; a test's own).
#[cfg(test)]
fn finish_with_tables(water: &WaterTable, review_table: &str, stem: &str, name: &str, measured: f32, ray: &super::model_ir::RayRows, r: &mut Reading) {
    let review = if review_table.is_empty() { ReviewTable::default() } else { ReviewTable::parse(review_table, "a test's table").unwrap() };
    finish_with_layers(&[water], &[&review], None, stem, name, measured, ray, r);
}

/// finish_with over layers of water and review tables, the lowest first: the highest layer's water row for the
/// material is the one that stands, each layer's review rows apply in turn.
#[allow(clippy::too_many_arguments)]
fn finish_with_layers(water: &[&WaterTable], review: &[&ReviewTable], table: Option<&OfTable>, stem: &str, name: &str, measured: f32, ray: &super::model_ir::RayRows, r: &mut Reading) {
    let stem = stem.split('.').next().unwrap_or(stem).to_ascii_lowercase();
    r.thickness = measured;
    let water_row = water.iter().rev().find_map(|table| table.row_for(&stem, name));
    let is_water = water_row.is_some();
    if let Some(row) = water_row {
        r.twin_backface = row.twin_backface;
        r.wave_scale = row.wave_scale;
    }
    if is_water && falling_water(name) {
        // A water row that is falling water or foam is no deep water: an aerated sheet (RT-ZERO-CIRCLE-SPEC trap 11).
        foam_numbers(r);
        r.rule = "falling water or foam (rt_water.tsv)";
    } else if is_water {
        r.class = Class::Water;
        r.ior = 1.33;
        r.roughness = 0.03;
        r.metal = 0.0;
        r.transmission = 1.0;
        r.rule = "water (rt_water.tsv)";
    }
    // Lava and suns: they shine of themselves. The emissive class shows them as they are on screen (draw flag
    // 64: no share, no shadow, no added light) and to every ray; glow_of makes them lights. The review's rows after.
    if lava_or_sun(&stem, &name.to_ascii_lowercase()) && !matches!(r.class, Class::Water | Class::Glass | Class::Translucent) {
        r.class = Class::Emissive;
        r.rule = "lava or a sun (rt_marks.tsv)";
    }
    // White water: a fall's or a splash's sheet scatters white, none of its art's tint, whatever its
    // class (an opaque painted sheet too). Glass and water keep theirs; the review's rows come after.
    if falling_water(name) && !matches!(r.class, Class::Glass | Class::Water) {
        r.tint_keep = 0.0;
    }
    // The clear classes: the surface untinted, the colour absorption; glass's index by
    // its row (rt_marks.tsv). The review's rows come after and may say otherwise.
    if r.class == Class::Glass || r.class == Class::Water {
        r.tint_keep = 0.0;
    }
    if r.class == Class::Glass {
        let (ior, roughness) = clear_kind(&stem, &name.to_ascii_lowercase());
        r.ior = ior;
        if let Some(roughness) = roughness {
            r.roughness = roughness;
        }
        // The game's other glass is a shell (capsules, bubbles, barriers, tanks, windows, transparent
        // planets): a closed mesh's 3V/A made each a solid ball to rt_transmit. Crystal and ice keep the body.
        if roughness.is_none() && ior < 1.7 {
            r.thickness = 0.0;
        }
        // A crystal keeps the colour its program gives: the Pull Star Path pillars read pale (0.81 1 1, the vertex
        // colour mid grey) are the game's teal-green over their vertex colours (a constant 0 1 0.52 plus a lerp of a
        // register and the highlight map by the vertex colour). Made white as a crystal with no hue, the base was no
        // longer the program's and the program went with it (rt_measure.rs): Space Junk's ring a white glass (e53).
    }
    r.through = foliage_through(&stem, &name.to_ascii_lowercase(), r);
    // An eye read as metal (an environment map's) is a small gloss, never a mirror ball; a lit opaque eye a wet
    // cornea's gloss (the sun's catchlight), still a plain surface (face_plain). The rows after.
    if r.class == Class::Metal && is_eye(name) {
        r.class = Class::Gloss;
        r.roughness = 0.2;
        r.metal = 0.0;
        r.ior = 1.5;
        r.rule = "an eye: a small gloss";
    } else if r.class == Class::Dielectric && is_eye(name) && r.roughness > 0.2 {
        r.roughness = 0.2;
        r.rule = "an eye: a wet gloss";
    }
    ray_numbers(r, ray);
    // The shipped review rows (the first layer), the real table over them (`table`), a pack's rows over both.
    for (layer, rows) in review.iter().enumerate() {
        rows.apply(&stem, name, r);
        if let Some(table) = table.filter(|_| layer == 0) {
            table_settles(table, &stem, name, r);
        }
    }
}

/// One row of a review table: the model and the material it is for (a trailing `*`: the names that begin so) and what
/// it says; None: its cell is empty and the cook's number stays.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ReviewRow {
    pub(super) model: String,
    pub(super) material: String,
    pub(super) class: Option<Class>,
    pub(super) roughness: Option<f32>,
    pub(super) metal: Option<f32>,
    pub(super) ior: Option<f32>,
    pub(super) thickness: Option<f32>,
    pub(super) tint_keep: Option<f32>,
    pub(super) body: Option<f32>,
    pub(super) shine: Option<f32>,
    pub(super) emission: Option<[f32; 3]>,
    pub(super) traced_hidden: Option<bool>,
    pub(super) traced_lens: bool,
    pub(super) traced_raster: bool,
    pub(super) through: Option<f32>,
    pub(super) metal_kind: Option<u8>,
    /// `kind` "program": its colour program kept (Reading::keep_program).
    pub(super) keep_program: bool,
    /// `traced` "hot": rock with lava in it (Reading::hot_hue).
    pub(super) traced_hot: bool,
    /// `kind` "sprite": its painted highlight sprite read as its painted reflection when traced (sprite_kept).
    pub(super) keep_sprite: bool,
    /// `colour` (r g b, 0 to 1): the colour it shows in place of its stages' (its program then not kept).
    pub(super) colour: Option<[f32; 3]>,
}

/// The review's overrides: data/rt_materials.tsv, or a pack's RtMaterials.tsv. Its `debake` column is read by debake.rs.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct ReviewTable(Vec<ReviewRow>);

/// The columns of a review table (a name's `_` may be a space).
pub(super) const REVIEW_COLUMNS: [&str; 17] = [
    "model", "material", "class", "roughness", "metal", "ior", "thickness", "tint keep", "body", "shine", "emission", "note", "traced", "kind",
    "through", "debake", "colour",
];

/// The class names a row's `class` may be (Class::by_name).
pub(super) const CLASS_LIST: &str = "dielectric, gloss, metal, glass, cutout, ramp, emissive, painted, translucent, water, water_foam";

impl ReviewTable {
    /// The table as its text says it; `#` lines and empty lines are skipped, a row may be shorter than the header (the
    /// cells it leaves out are empty). A column that is not REVIEW_COLUMNS, a row without a model or a material, a class
    /// that is none, a number that is not one, an emission or a colour that is not three numbers (a colour's each 0 to 1), a
    /// `traced` that is not hidden, lens, raster or hot and a `kind` that is not art, program, sprite or a metal are refused,
    /// naming `label`, the line and its row.
    pub fn parse(text: &str, label: &str) -> anyhow::Result<ReviewTable> {
        use anyhow::{anyhow, bail};
        let mut head: Option<Vec<String>> = None;
        let mut rows = Vec::new();
        for (number, line) in text.lines().enumerate() {
            let (number, line) = (number + 1, line.trim_end_matches('\r'));
            if line.trim().is_empty() || line.starts_with('#') {
                continue;
            }
            let cells: Vec<&str> = line.split('\t').collect();
            let Some(head) = &head else {
                let names: Vec<String> = cells.iter().map(|c| c.trim().to_ascii_lowercase().replace('_', " ")).collect();
                if let Some(unknown) = names.iter().find(|n| !REVIEW_COLUMNS.contains(&n.as_str())) {
                    bail!("{label} line {number}: the column {unknown:?} is not one of {}", REVIEW_COLUMNS.join(", "));
                }
                for needed in ["model", "material"] {
                    if !names.iter().any(|n| n == needed) {
                        bail!("{label} line {number}: no {needed} column");
                    }
                }
                if let Some(again) = names.iter().enumerate().find(|(i, n)| names[..*i].contains(n)) {
                    bail!("{label} line {number}: the column {:?} is given twice", again.1);
                }
                head = Some(names);
                continue;
            };
            let cell = |what: &str| head.iter().position(|h| h == what).and_then(|c| cells.get(c)).map_or("", |v| v.trim());
            let (model, material) = (cell("model"), cell("material"));
            if model.is_empty() || material.is_empty() {
                bail!("{label} line {number}: a row needs a model and a material");
            }
            let at = format!("{label} line {number} ({model} {material})");
            let number_of = |what: &str| -> anyhow::Result<Option<f32>> {
                match cell(what) {
                    "" => Ok(None),
                    v => v.parse::<f32>().ok().filter(|x| x.is_finite()).map(Some).ok_or_else(|| anyhow!("{at}: {what} {v:?} is not a number")),
                }
            };
            let class = match cell("class") {
                "" => None,
                v => Some(Class::by_name(&v.to_ascii_lowercase()).ok_or_else(|| anyhow!("{at}: class {v:?} is not one of {CLASS_LIST}"))?),
            };
            let three = |what: &str| -> anyhow::Result<Option<[f32; 3]>> {
                match cell(what) {
                    "" => Ok(None),
                    v => {
                        let words: Vec<&str> = v.split_whitespace().collect();
                        let numbers: Vec<f32> = words.iter().filter_map(|x| x.parse::<f32>().ok().filter(|x| x.is_finite())).collect();
                        if words.len() != 3 || numbers.len() != 3 {
                            bail!("{at}: {what} {v:?} is not three numbers, r g b");
                        }
                        Ok(Some([numbers[0], numbers[1], numbers[2]]))
                    }
                }
            };
            let emission = three("emission")?;
            let colour = three("colour")?;
            if let Some(c) = colour.filter(|c| c.iter().any(|v| !(0.0..=1.0).contains(v))) {
                bail!("{at}: colour {c:?} is not three numbers from 0 to 1");
            }
            let traced_lens = cell("traced").eq_ignore_ascii_case("lens");
            let traced_raster = cell("traced").eq_ignore_ascii_case("raster");
            let traced_hot = cell("traced").eq_ignore_ascii_case("hot");
            let traced_hidden = match cell("traced") {
                "" => None,
                v if v.eq_ignore_ascii_case("hidden") || traced_lens => Some(true),
                _ if traced_raster || traced_hot => None,
                v => bail!("{at}: traced {v:?} is not hidden, lens, raster or hot"),
            };
            let keep_program = cell("kind").eq_ignore_ascii_case("program");
            let keep_sprite = cell("kind").eq_ignore_ascii_case("sprite");
            let metal_kind = match cell("kind").to_ascii_lowercase().as_str() {
                "" | "program" | "sprite" => None,
                "art" => Some(255),
                v => Some(
                    METAL_KINDS.iter().position(|(n, _)| *n == v).map(|k| k as u8 + 1).ok_or_else(|| anyhow!("{at}: kind {v:?} is not art, program, sprite or a metal's name"))?,
                ),
            };
            rows.push(ReviewRow {
                model: model.to_ascii_lowercase(),
                material: material.to_string(),
                class,
                roughness: number_of("roughness")?,
                metal: number_of("metal")?,
                ior: number_of("ior")?,
                thickness: number_of("thickness")?,
                tint_keep: number_of("tint keep")?,
                body: number_of("body")?,
                shine: number_of("shine")?,
                emission,
                traced_hidden,
                traced_lens,
                traced_raster,
                through: number_of("through")?,
                metal_kind,
                keep_program,
                traced_hot,
                keep_sprite,
                colour,
            });
        }
        if head.is_none() {
            bail!("{label}: no header row");
        }
        Ok(ReviewTable(rows))
    }

    /// What the table's rows say of the material `name` of the model `stem`, merged in the table's order (a later row's
    /// cell over an earlier one's, as apply lays them); None: no row is for it. The census's tests read the tables so.
    #[cfg(test)]
    pub(super) fn merged(&self, stem: &str, name: &str) -> Option<ReviewRow> {
        let mut out: Option<ReviewRow> = None;
        let found = self.named(stem, name);
        for row in self.0.iter().filter(|row| row.model.eq_ignore_ascii_case(stem) && name_matches(&row.material, found)) {
            let m = out.get_or_insert_with(|| ReviewRow { model: row.model.clone(), material: name.to_string(), ..Default::default() });
            m.class = row.class.or(m.class);
            m.roughness = row.roughness.or(m.roughness);
            m.metal = row.metal.or(m.metal);
            m.ior = row.ior.or(m.ior);
            m.thickness = row.thickness.or(m.thickness);
            m.tint_keep = row.tint_keep.or(m.tint_keep);
            m.body = row.body.or(m.body);
            m.shine = row.shine.or(m.shine);
            m.emission = row.emission.or(m.emission);
            m.traced_hidden = row.traced_hidden.or(m.traced_hidden);
            m.traced_lens |= row.traced_lens;
            m.traced_raster |= row.traced_raster;
            m.through = row.through.or(m.through);
            m.metal_kind = row.metal_kind.or(m.metal_kind);
            m.keep_program |= row.keep_program;
            m.traced_hot |= row.traced_hot;
            m.keep_sprite |= row.keep_sprite;
            m.colour = row.colour.or(m.colour);
        }
        out
    }

    /// The table this cooker ships (data/rt_materials.tsv).
    pub fn shipped() -> &'static ReviewTable {
        static TABLE: std::sync::OnceLock<ReviewTable> = std::sync::OnceLock::new();
        TABLE.get_or_init(|| ReviewTable::parse(MATERIALS_TABLE, "rt_materials.tsv").expect("data/rt_materials.tsv"))
    }

    /// Whether a row for the material `name` of the model `stem` (lower case) has `kind` sprite.
    fn sprite_kept(&self, stem: &str, name: &str) -> bool {
        let name = self.named(stem, name);
        self.0.iter().any(|row| row.keep_sprite && row.model.eq_ignore_ascii_case(stem) && name_matches(&row.material, name))
    }

    /// The name its rows are found by: its own, or, a numbered copy with none, the one it copies.
    fn named<'a>(&self, stem: &str, name: &'a str) -> &'a str {
        let own = self.0.iter().any(|row| row.model.eq_ignore_ascii_case(stem) && name_matches(&row.material, name));
        match copy_of(name) {
            Some(base) if !own => base,
            _ => name,
        }
    }

    /// Each row for the material `name` of the model `stem` (lower case), in the table's order: its fields over what `r`
    /// holds.
    fn apply(&self, stem: &str, name: &str, r: &mut Reading) {
        let name = self.named(stem, name);
        for row in &self.0 {
            if !row.model.eq_ignore_ascii_case(stem) || !name_matches(&row.material, name) {
                continue;
            }
            if let Some(class) = row.class {
                r.class = class;
                r.rule = REVIEW_RULE;
                // Water, and falling water, are water's index unless the row says otherwise: a row naming a fall's sheet
                // water_foam left the painted surface's 1.5 (glass: F0 0.04, total reflection past 41.8 degrees), and
                // Beach Bowl's lower fall refracted as glass (owner 12-17).
                if matches!(class, Class::Water | Class::WaterFoam) && row.ior.is_none() {
                    r.ior = 1.33;
                }
            }
            if let Some(v) = row.roughness {
                r.roughness = v.clamp(0.0, 1.0);
                r.decided.roughness = true;
            }
            if let Some(v) = row.metal {
                r.metal = v.clamp(0.0, 1.0);
                r.decided.metal = true;
            }
            if let Some(v) = row.ior {
                r.ior = v.clamp(1.0, 3.0);
                r.decided.index = true;
            }
            if let Some(v) = row.thickness {
                r.thickness = v.max(0.0);
            }
            if let Some(v) = row.tint_keep {
                r.tint_keep = v.clamp(0.0, 1.0);
            }
            if let Some(v) = row.body {
                r.body = v.clamp(0.0, 1.0);
            }
            if let Some(v) = row.shine {
                r.shine = v.clamp(0.0, 16.0);
            }
            if let Some(v) = row.emission {
                r.emission = v.map(|x| x.clamp(0.0, 16.0));
                r.decided.emission = true;
            }
            if let Some(v) = row.traced_hidden {
                r.traced_hidden = v;
            }
            if row.traced_lens {
                r.traced_lens = true;
            }
            if row.traced_raster {
                r.traced_raster = true;
            }
            if let Some(v) = row.through {
                r.through = v.clamp(0.0, 1.0);
            }
            if let Some(v) = row.metal_kind {
                r.metal_kind = v;
                r.decided.kind = v;
            }
            if row.keep_program {
                r.keep_program = true;
            }
            if row.traced_hot {
                r.hot_hue = true;
            }
            if let Some(v) = row.colour {
                r.base = v;
                r.review_colour = Some(v);
                r.decided.colour = Some(v);
            }
        }
    }
}

/// A review table's rows for the material `name` of the model `stem` (lower case), a test's table.
#[cfg(test)]
fn review(table: &str, stem: &str, name: &str, r: &mut Reading) {
    ReviewTable::parse(table, "a test's table").unwrap().apply(stem, name, r);
}

/// The metals' F0, linear (Lagarde and de Rousiers 2014, Hoffman 2015: the spectral
/// means in sRGB primaries; brass Real-Time Rendering 4th ed. 9.2). rt_material.hlsli rt_grey_metal_hue holds the grey
/// ones' hue. Weathered steel: bare steel's hue (iron's) under an oxide film and grime, a third of its light gone (F0
/// 0.33 by the owner's 0.28 to 0.38, 12-17): Battlerock's saucer hulls, which at iron's 0.565 and roughness 0.30
/// mirrored the yellow nebula as cream.
pub const METAL_KINDS: [(&str, [f32; 3]); 8] = [
    ("gold", [1.000, 0.766, 0.336]),
    ("silver", [0.972, 0.960, 0.915]),
    ("copper", [0.955, 0.638, 0.538]),
    ("iron", [0.562, 0.565, 0.578]),
    ("chrome", [0.550, 0.556, 0.554]),
    ("brass", [0.910, 0.778, 0.423]),
    ("platinum", [0.673, 0.637, 0.585]),
    ("weathered-steel", [0.328, 0.330, 0.338]),
];
/// The share of the sun a crown of leaves' far side takes (light through the
/// leaves; rt_frame.hlsli kCardThrough, a card's), and a cloud's.
pub const FOLIAGE_THROUGH: f32 = 0.6;
pub const CLOUD_THROUGH: f32 = 0.5;
pub const FALL_THROUGH: f32 = 0.3;

/// A material's through-light (rt_marks.tsv): falling water FALL_THROUGH whatever its class; leaves FOLIAGE_THROUGH, a
/// cloud CLOUD_THROUGH, only on a class that takes light on its body (dielectric, gloss, painted, ramp), never a sky's.
pub fn foliage_through(stem: &str, name: &str, r: &Reading) -> f32 {
    if rt_marks::model(stem).has(rt_marks::SKY) {
        return 0.0;
    }
    let marks = rt_marks::material(name);
    if marks.has(rt_marks::FALL) {
        return FALL_THROUGH;
    }
    if !matches!(r.class, Class::Dielectric | Class::Gloss | Class::Painted | Class::Ramp) {
        return 0.0;
    }
    if marks.has(rt_marks::LEAVES) {
        FOLIAGE_THROUGH
    } else if marks.has(rt_marks::CLOUD) {
        CLOUD_THROUGH
    } else {
        0.0
    }
}

/// How far a metal's art colour tints its kind's F0 (rt_mirror.hlsli kMetalTint).
pub const METAL_TINT: f32 = 0.25;

fn srgb_to_linear(c: f32) -> f32 {
    let c = c.clamp(0.0, 1.0);
    if c <= 0.04045 { c / 12.92 } else { ((c + 0.055) / 1.055).powf(2.4) }
}

fn linear_to_srgb(c: f32) -> f32 {
    let c = c.clamp(0.0, 1.0);
    if c <= 0.0031308 { c * 12.92 } else { 1.055 * c.powf(1.0 / 2.4) - 0.055 }
}

/// A metal's kind by its art colour (sRGB): saturated (0.3 and over) gold from 35 to 65 degrees, copper from 5 to
/// 35, another hue none (a painted metal keeps its colour); grey, silver from linear luminance 0.5, else iron.
pub fn metal_kind_of_colour(base: [f32; 3]) -> u8 {
    let (hue, saturation) = hue_saturation(base);
    if saturation >= 0.3 {
        return if (35.0..=65.0).contains(&hue) {
            1
        } else if (5.0..35.0).contains(&hue) {
            3
        } else {
            0
        };
    }
    if luminance(base.map(srgb_to_linear)) >= 0.5 { 2 } else { 4 }
}

/// A metal's F0 by its kind, the art's hue (its linear colour over its largest channel) a tint of METAL_TINT; the
/// result as its base (sRGB) and its kind in its index field (1 + kind / 100; 1.5 none: item word 15 bits 12-19).
pub fn metal_finish(stem: &str, material: &str, r: &mut Reading) {
    if r.class != Class::Metal {
        return;
    }
    r.ior = 1.5;
    if r.metal_kind == 255 {
        return;
    }
    // Its review row's, its own name's row (rt_marks.tsv), its model's, its colour.
    let mut kind = r.metal_kind;
    if kind == 0 {
        kind = rt_marks::material(material).metal();
    }
    if kind == 0 {
        kind = rt_marks::model(stem).metal();
    }
    if kind == 0 {
        kind = metal_kind_of_colour(r.base);
    }
    let Some(&(_, f0)) = METAL_KINDS.get(usize::from(kind).wrapping_sub(1)) else { return };
    let art = r.base.map(srgb_to_linear);
    let top = art[0].max(art[1]).max(art[2]);
    let hue = if top > 1e-4 { art.map(|v| v / top) } else { [1.0; 3] };
    for c in 0..3 {
        r.base[c] = linear_to_srgb(f0[c] * (1.0 + (hue[c] - 1.0) * METAL_TINT));
    }
    r.metal_kind = kind;
    r.ior = 1.0 + f32::from(kind) / 100.0;
}

/// A metal kind its review names, over art painted in another hue (Battlerock's iron disks over a yellow map, owner
/// 12-17). A grey kind's hue is the renderer's (rt_material.hlsli rt_grey_metal_hue: the kind's F0 over its luminance,
/// times the art's luminance), so the record's colour, a gain on the art (a byte a channel, 0 to 1), sets only how bright:
/// a grey, the kind's F0 luminance over the map's mean (`paint`, sRGB, the colour map the gain multiplies; not what the
/// game shows, whose registers are no part of the gain), at most 1. The map's light and dark are kept. A gain that took
/// the hue as well left the yellow map's iron at F0 about 0.02 (its blue raised only by the rest brought down), and with
/// metal_finish's gain the disks were the map times iron's grey: cream. Only a grey metal's (iron, silver, chrome: its
/// F0 within 10% across): a gold's, a brass's or a copper's art carries its own hue, which the renderer keeps.
pub fn metal_kind_over_paint(named: bool, paint: [f32; 3], r: &mut Reading) {
    if !named || r.class != Class::Metal {
        return;
    }
    let Some(&(_, f0)) = METAL_KINDS.get(usize::from(r.metal_kind).wrapping_sub(1)) else { return };
    if f0[0].min(f0[1]).min(f0[2]) < 0.9 * f0[0].max(f0[1]).max(f0[2]) {
        return;
    }
    let paint = luminance(paint.map(srgb_to_linear)).max(1e-3);
    let grey = linear_to_srgb((luminance(f0) / paint).clamp(0.0, 1.0));
    r.base = [grey; 3];
}

/// Roughness from the art (14.2 change 4): a painted environment map's sharpness, the mean size of its luminance's
/// gradient over level 0's texels (0 to 1 a texel), as roughness: crisp chrome 0.03, a soft gradient 0.35.
pub fn roughness_of_map(width: u32, height: u32, texels: &[[u8; 4]]) -> Option<f32> {
    let (w, h) = (width as usize, height as usize);
    if w < 2 || h < 2 || texels.len() < w * h {
        return None;
    }
    let l = |x: usize, y: usize| {
        let t = texels[y * w + x];
        (0.2126 * f32::from(t[0]) + 0.7152 * f32::from(t[1]) + 0.0722 * f32::from(t[2])) / 255.0
    };
    let mut sum = 0.0f64;
    for y in 0..h - 1 {
        for x in 0..w - 1 {
            let (dx, dy) = (l(x + 1, y) - l(x, y), l(x, y + 1) - l(x, y));
            sum += f64::from((dx * dx + dy * dy).sqrt());
        }
    }
    let s = (sum / ((w - 1) * (h - 1)) as f64) as f32;
    Some((0.35 - 3.5 * s).clamp(0.03, 0.35))
}

/// The mean colour of level 0's texels, largest channel 1.
pub fn mean_colour(texels: &[[u8; 4]]) -> Option<[f32; 3]> {
    if texels.is_empty() {
        return None;
    }
    let mut sum = [0.0f64; 3];
    for t in texels {
        for c in 0..3 {
            sum[c] += f64::from(t[c]);
        }
    }
    let n = texels.len() as f64 * 255.0;
    Some(unit_colour([(sum[0] / n) as f32, (sum[1] / n) as f32, (sum[2] / n) as f32]))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clear_kinds_by_name() {
        assert_eq!(clear_kind("assemblyblockpartsa", "crystal_v"), (1.8, None));
        assert_eq!(clear_kind("stardustartplanet", "crya_v"), (1.8, None));
        assert_eq!(clear_kind("smallmazeplanet", "icemat"), (1.31, Some(0.08)));
        assert_eq!(clear_kind("icecube", "lambert2(2)"), (1.31, Some(0.08)));
        assert_eq!(clear_kind("karikariice", "omotemat_v"), (1.31, Some(0.08)));
        assert_eq!(clear_kind("bathtubplanet", "glass_v"), (1.5, None));
    }

    // The shadow models by name, with their materials and classes as the cook reads them
    // (journal/SHADOWS.md); flagged, they are neither drawn nor met by a ray with traced light (draw_walker.cpp, rt_walk.cpp).
    #[test]
    fn shadow_models_by_name() {
        assert!(drawn_shadow("jumpbeamerbeamshadow", "Beam", Class::Translucent));
        assert!(drawn_shadow("koopashockwaveshadow", "Beam", Class::Translucent));
        assert!(drawn_shadow("koopaplanetshadow", "KoopaShadow_v_x", Class::Translucent));
        assert!(drawn_shadow("miniaturegalaxyshadow", "ShadowMat", Class::Glass));
        assert!(drawn_shadow("spindrivershadow", "StarShadow_v", Class::Painted));
        assert!(drawn_shadow("superspindrivershadow", "StarShadow_v", Class::Painted));
        assert!(drawn_shadow("shadowvolumesphere", "lambert1", Class::Painted));
        assert!(drawn_shadow("marioshadow", "MarioShadow", Class::Painted));
        assert!(!drawn_shadow("jumpbeamer", "Beam", Class::Translucent));
        assert!(!drawn_shadow("spindriver", "StarShadow_v", Class::Metal));
    }

    fn stage(colour: [u8; 4], alpha: [u8; 4]) -> StageIr {
        StageIr { coord: 0xFF, map: 0xFF, channel: 0xFF, color_in: colour, alpha_in: alpha, color_clamp: 1, alpha_clamp: 1, ..Default::default() }
    }

    #[test]
    fn a_stage_passes_its_raster_colour() {
        // d = raster colour, a = b = c = zero: the stage's result is the raster colour.
        let mut m = MaterialIr { pixel_stage_count: 1, ..Default::default() };
        let mut s = stage([15, 15, 15, 10], [7, 7, 7, 5]);
        s.channel = 0;
        m.stages.push(s);
        m.swaps = [[0, 1, 2, 3]; 4];
        let out = evaluate(&m, &|_| [0.0; 4], &|_| [0.25, 0.5, 0.75, 1.0]);
        assert_eq!(out, [0.25, 0.5, 0.75, 1.0]);
    }

    #[test]
    fn a_channel_takes_its_ambient_from_the_vertex_and_lights_its_alpha() {
        // m17: a channel reads its ambient from the vertex where ambient_source says so (Kingfin's bones), and the alpha
        // channel (channels[1]) is lit as the game lights it, not passed as its material register alone.
        let mut m = MaterialIr { channel_count: 1, ..Default::default() };
        m.material_color = [[200, 100, 50, 128]; 2];
        m.ambient_color = [[0; 4]; 2];
        m.channels[0] = super::super::model_ir::ChannelIr { enable: 1, ambient_source: 1, light_mask: 1, ..Default::default() };
        m.channels[1] = super::super::model_ir::ChannelIr { enable: 1, ..Default::default() };
        let vertex = [0.5, 0.25, 0.0, 1.0];
        let dark = raster_colour_rgb(&m, 0, 0.0, vertex);
        assert!((dark[0] - 200.0 / 255.0 * 0.5).abs() < 1e-6 && (dark[1] - 100.0 / 255.0 * 0.25).abs() < 1e-6 && dark[2] == 0.0, "{dark:?}");
        // The alpha: its material 128 times its ambient register 0, no light mask: 0, not the register's 128.
        assert_eq!(dark[3], 0.0);
        let lit = raster_colour_rgb(&m, 0, 1.0, vertex);
        assert!((lit[0] - 200.0 / 255.0).abs() < 1e-6 && lit[3] == 0.0, "{lit:?}");
    }

    #[test]
    fn a_stage_modulates_a_map_by_a_constant() {
        // lerp(0, map, constant) with the fixed constant 1/2 (selection 4: 128/255).
        let mut m = MaterialIr { pixel_stage_count: 1, ..Default::default() };
        let mut s = stage([15, 8, 14, 15], [7, 4, 6, 7]);
        s.map = 0;
        s.color_constant = 4;
        s.alpha_constant = 4;
        m.stages.push(s);
        m.swaps = [[0, 1, 2, 3]; 4];
        let out = evaluate(&m, &|_| [1.0, 0.5, 0.0, 1.0], &|_| [0.0; 4]);
        assert!((out[0] - 128.0 / 255.0).abs() < 1e-6 && (out[1] - 64.0 / 255.0).abs() < 1e-6 && out[2] == 0.0);
    }

    #[test]
    fn an_unlit_opaque_material_is_painted_and_an_added_one_emissive() {
        let mut m = MaterialIr { pixel_stage_count: 1, channel_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        let mut s = stage([15, 15, 15, 10], [7, 7, 7, 5]);
        s.channel = 0;
        m.stages.push(s);
        m.swaps = [[0, 1, 2, 3]; 4];
        m.material_color = [[255; 4]; 2];
        assert_eq!(read(&m).class, Class::Painted);
        m.blend_type = 1;
        m.blend_src = 4;
        m.blend_dst = 1;
        assert_eq!(read(&m).class, Class::Emissive);
    }

    #[test]
    fn art_dark_at_mid_grey_keeps_its_program() {
        // A map's excess over grey, doubled ((map - 1/2) x 2): black with the map at mid grey, its art bright under its
        // own map (Gearmo's head). The rule keeps the base as read (the program draws the art); a map passed as it is
        // reads bright at mid grey and takes that base.
        let over_grey = |bias: u8, scale: u8| {
            let mut m = painted();
            m.coords.push(super::super::model_ir::CoordIr { kind: 1, source: 4, matrix: NONE });
            m.stages[0] = stage([15, 15, 15, 8], [7, 7, 7, 5]);
            m.stages[0].map = 0;
            m.stages[0].coord = 0;
            m.stages[0].channel = 0;
            (m.stages[0].color_bias, m.stages[0].color_scale) = (bias, scale);
            m
        };
        let ruled = |m: &MaterialIr| {
            let mut r = read(m);
            r.rule = "the painted reflection carries half the look or more over a dark base";
            r.base = [0.02, 0.02, 0.02];
            r.shown = Some([0.8, 0.75, 0.6]);
            art_over_dark_rule(m, &mut r);
            r
        };
        let dark = ruled(&over_grey(2, 1));
        assert_eq!((dark.class, dark.base, dark.rule), (Class::Gloss, [0.02, 0.02, 0.02], ART_BY_PROGRAM), "the base as read");
        let bright = ruled(&over_grey(0, 0));
        assert!(bright.base[0] > 0.9 && bright.rule != ART_BY_PROGRAM, "mid grey x 2: {:?}", bright.base);
    }

    #[test]
    fn a_beings_dark_metal_is_a_coat_that_keeps_its_program() {
        // Polari: the dark-base rule made his body a metal, its base the sheen's tint, which the map then took to its
        // hue at full brightness. A being's goes back to the tint as read (its program kept), a gloss; a prop's stays.
        let ruled = || {
            let mut r = read(&painted());
            r.class = Class::Metal;
            r.metal = 1.0;
            r.rule = DARK_BASE_METAL;
            r.signals.environment_tint = [0.4, 0.4, 0.42];
            r.base = [0.95, 0.95, 1.0];
            r
        };
        let mut being = ruled();
        being_coat_rule(true, &mut being);
        assert_eq!((being.class, being.metal, being.base, being.rule), (Class::Gloss, 0.0, [0.4, 0.4, 0.42], BEING_COAT));
        let mut prop = ruled();
        being_coat_rule(false, &mut prop);
        assert_eq!((prop.class, prop.base), (Class::Metal, [0.95, 0.95, 1.0]), "a prop's metal stays");
        let mut gloss = ruled();
        gloss.class = Class::Gloss;
        being_coat_rule(true, &mut gloss);
        assert_eq!(gloss.base, [0.95, 0.95, 1.0], "only the dark-base metal");
    }

    /// A review's `kind` program keeps the colour program (no metal kind), its `traced` hot marks rock with lava in it, its
    /// `colour` sets the colour it shows; a colour that is not three numbers from 0 to 1 is refused, naming the row.
    #[test]
    fn a_reviews_program_hot_rock_and_colour_are_read_and_a_bad_colour_refused() {
        let head = "model	material	class	emission	traced	kind	colour
";
        let table = ReviewTable::parse(
            &format!("{head}star	Foo	gloss			program
rock	Rock		1 1 1	hot
lake	Body	painted				0.24 0.51 0.68
"),
            "a test's table",
        )
        .unwrap();
        let mut star = read(&painted());
        table.apply("star", "Foo", &mut star);
        assert!(star.keep_program && !star.hot_hue && star.review_colour.is_none());
        assert_eq!((star.class, star.metal_kind), (Class::Gloss, 0), "kind program is no metal kind");
        let mut rock = read(&painted());
        table.apply("rock", "Rock", &mut rock);
        assert!(rock.hot_hue && !rock.traced_hidden && !rock.keep_program);
        assert_eq!(rock.emission, [1.0; 3]);
        let mut lake = read(&painted());
        table.apply("lake", "Body", &mut lake);
        assert_eq!((lake.base, lake.review_colour), ([0.24, 0.51, 0.68], Some([0.24, 0.51, 0.68])));
        assert!(!lake.traced_hidden && !lake.keep_program);
        let merged = table.merged("lake", "Body").unwrap();
        assert_eq!(merged.colour, Some([0.24, 0.51, 0.68]));
        for (bad, said) in [("1.2 0 0", "from 0 to 1"), ("0.5 0.5", "three numbers"), ("red", "three numbers")] {
            let text = format!("{head}lake	Body	painted				{bad}
");
            let refused = format!("{:#}", ReviewTable::parse(&text, "a test's table").unwrap_err());
            assert!(refused.contains("line 2 (lake Body)") && refused.contains(said), "{bad}: {refused}");
        }
        let refused = format!("{:#}", ReviewTable::parse(&format!("{head}x	y			warm
"), "t").unwrap_err());
        assert!(refused.contains("not hidden, lens, raster or hot"), "{refused}");
    }

    #[test]
    fn a_reviews_coat_takes_its_sheens_hue_and_an_unmetalled_metal_its_art() {
        // A coin: a review's gloss of kind art over a gold painted reflection is that gold, at least COAT_LEAST bright.
        let coin = || {
            let mut r = read(&painted());
            r.class = Class::Gloss;
            r.metal = 0.0;
            r.metal_kind = 255;
            r.env_map = 1;
            r.env_tint = [1.0, 0.85, 0.5];
            r.base = [0.5, 0.5, 0.5];
            r.rule = REVIEW_RULE;
            r
        };
        let mut r = coin();
        coat_in_its_sheen(true, &mut r);
        assert_eq!(r.base, [COAT_LEAST, COAT_LEAST * 0.85, COAT_LEAST * 0.5], "the sheen's gold at the least brightness");
        let mut bright = coin();
        bright.base = [0.9, 0.9, 0.9];
        coat_in_its_sheen(true, &mut bright);
        assert_eq!(bright.base, [0.9, 0.9 * 0.85, 0.45], "at its own brightness over the least");
        for (label, change) in [
            ("no review", (|r: &mut Reading| r.rule = "x") as fn(&mut Reading)),
            ("a metal kind", |r: &mut Reading| r.metal_kind = 1),
            ("no painted reflection", |r: &mut Reading| r.env_map = 0xFF),
            ("a dielectric", |r: &mut Reading| r.class = Class::Dielectric),
        ] {
            let mut r = coin();
            change(&mut r);
            let reviewed = r.rule == REVIEW_RULE;
            coat_in_its_sheen(reviewed, &mut r);
            assert_eq!(r.base, [0.5, 0.5, 0.5], "{label}: its colour stays");
        }
        // A Koopa shell: a metal by the cook (its kind's gold), a satin coat by the review: its art's own colour back.
        let shell = || {
            let mut r = read(&painted());
            r.class = Class::Gloss;
            r.metal_kind = 0;
            r.base = [1.0, 0.89, 0.57];
            r
        };
        let mut r = shell();
        review_unmetal(true, [0.2, 0.6, 0.3], &mut r);
        assert_eq!(r.base, [0.2, 0.6, 0.3], "the art's colour, so its program is kept");
        let mut kept = shell();
        review_unmetal(false, [0.2, 0.6, 0.3], &mut kept);
        assert_eq!(kept.base, [1.0, 0.89, 0.57], "not a metal before the review, or no review: as it was");
        let mut metal = shell();
        metal.class = Class::Metal;
        review_unmetal(true, [0.2, 0.6, 0.3], &mut metal);
        assert_eq!(metal.base, [1.0, 0.89, 0.57], "still a metal");
        let mut coat = shell();
        coat.metal_kind = 255;
        review_unmetal(true, [0.2, 0.6, 0.3], &mut coat);
        assert_eq!(coat.base, [1.0, 0.89, 0.57], "a coat in its sheen's hue (coat_in_its_sheen) instead");
    }

    #[test]
    fn a_reviews_gloss_of_a_metal_kind_takes_its_kinds_f0() {
        // A coin of kind gold over a gold painted reflection: gold's F0, the reflection's hue a tint of METAL_TINT.
        let coin = || {
            let mut r = read(&painted());
            r.class = Class::Gloss;
            r.metal = 0.95;
            r.metal_kind = 1;
            r.env_map = 1;
            r.env_tint = [0.87, 0.76, 0.49];
            r.base = [1.0, 1.0, 1.0];
            r.ior = 1.5;
            r.rule = REVIEW_RULE;
            r
        };
        let gold = METAL_KINDS[0].1;
        let hue = [0.87f32, 0.76, 0.49].map(srgb_to_linear);
        let want: [f32; 3] = std::array::from_fn(|c| linear_to_srgb(gold[c] * (1.0 + (hue[c] / hue[0] - 1.0) * METAL_TINT)));
        let mut r = coin();
        coat_of_kind(true, &mut r);
        assert_eq!((r.base, r.ior), (want, 1.5), "gold's F0 in its sheen's hue; its ior kept");
        assert!(r.base[0] > 0.99 && srgb_to_linear(r.base[2]) >= gold[2] * (1.0 - METAL_TINT), "{:?}", r.base);
        let mut plain = coin();
        plain.env_map = 0xFF;
        coat_of_kind(true, &mut plain);
        assert_eq!(plain.base, gold.map(linear_to_srgb), "no painted reflection: its white art leaves gold's own F0");
        for (label, change) in [
            ("no review", (|r: &mut Reading| r.rule = "x") as fn(&mut Reading)),
            ("kind art", |r: &mut Reading| r.metal_kind = 255),
            ("no kind", |r: &mut Reading| r.metal_kind = 0),
            ("a metal (metal_finish's)", |r: &mut Reading| r.class = Class::Metal),
        ] {
            let mut r = coin();
            change(&mut r);
            let reviewed = r.rule == REVIEW_RULE;
            coat_of_kind(reviewed, &mut r);
            assert_eq!(r.base, [1.0, 1.0, 1.0], "{label}: its colour stays");
        }
    }

    /// The real table has the last word over the shipped review rows for the class and the numbers, and a pack's rows
    /// stand over both.
    #[test]
    fn the_real_table_stands_over_the_shipped_row_and_a_packs_row_over_both() {
        let tables = super::super::census_invariants::shipped().unwrap();
        let paint = tables.substances.get("painted-metal").unwrap();
        let of = OfTable { surface: paint.surface, family: paint.family, art_warp: false };
        let head = "model\tmaterial\tclass\troughness\tmetal\n";
        let shipped = ReviewTable::parse(&format!("{head}pipe\tMat_v\tmetal\t0.14\t1\n"), "shipped").unwrap();
        let read_over = |layers: &[&ReviewTable]| {
            let mut r = read(&painted());
            finish_with_layers(&[WaterTable::shipped()], layers, Some(&of), "pipe", "Mat_v", 0.0, &Default::default(), &mut r);
            r
        };
        let r = read_over(&[&shipped]);
        assert_eq!((r.metal, r.roughness, r.ior), (of.surface.metalness, of.surface.roughness, of.surface.ior));
        assert_eq!(r.class, traced_of(&of.surface, of.family).class);
        assert_ne!(r.class, Class::Metal, "a shipped row made paint a bare metal");
        let pack = ReviewTable::parse(&format!("{head}pipe\tMat_v\tmetal\t0.22\t1\n"), "a pack").unwrap();
        let r = read_over(&[&shipped, &pack]);
        assert_eq!((r.class, r.metal, r.roughness), (Class::Metal, 1.0, 0.22), "a mod's row no longer lies on top");
    }

    /// The light a shipped row gives a surface is still decided after the real table's last word: a coin is gold by the
    /// table, and shines by its row. Lost, every coin, ? block and Launch Star was as dark as its room.
    #[test]
    fn the_real_table_keeps_the_light_a_shipped_row_gives() {
        let tables = super::super::census_invariants::shipped().unwrap();
        let gold = tables.substances.get("gold").unwrap();
        let of = OfTable { surface: gold.surface, family: gold.family, art_warp: false };
        for (model, material, light) in [("coin", "lambert3_v", [0.28; 3]), ("purplecoin", "lambert3_v", [0.35, 0.12, 0.45]), ("itemblock", "ItemBlock", [0.5; 3])] {
            let mut r = read(&painted());
            finish_with_table(Some(&of), model, material, 0.0, &Default::default(), &mut r);
            assert!(r.decided.emission, "{model}/{material}: the light its row gives is lost");
            assert_eq!(r.emission, light, "{model}/{material}");
        }
        let mut r = read(&painted());
        finish_with_table(Some(&of), "no such model", "Mat_v", 0.0, &Default::default(), &mut r);
        assert!(!r.decided.emission, "no row, no light");
    }

    /// The real table has the last word on a surface's index (table_settles), and the gem law (rt_census::gem_thickness)
    /// and the shaders' cut stone (index 1.7 and over) go by that index: what the table calls a gem must have a gem's,
    /// or every crystal, jewel and Star Bit is traced as a plain body of glass, dull and grey in the dark.
    #[test]
    fn a_crystal_of_the_real_table_is_still_a_gem() {
        let tables = super::super::materials_table::shipped().unwrap();
        for (signature, model, material) in [
            (0x8286e3a72d23b56au64, "crystalcages", "IndTex"),
            (0xec7cfb84370b273c, "crystalbox", "IndTex"),
            (0xe1976109d516f39e, "crystalswitch", "lambert3"),
            (0xd4b568f3ae87454b, "demopeachcastlegate", "StarPiece1_v"),
        ] {
            let row = tables.materials.row(signature, model, material).unwrap_or_else(|| panic!("{model}/{material}: no row"));
            let of = OfTable::new(row, tables.substances.get(&row.substance).unwrap());
            let mut r = read(&painted());
            finish_with_table(Some(&of), model, material, 0.0, &Default::default(), &mut r);
            assert!(
                super::super::rt_census::is_gem(r.class == Class::Glass, r.ior) && r.roughness <= 0.02,
                "{model}/{material}: a crystal cooked {:?}, index {}, roughness {}",
                r.class,
                r.ior,
                r.roughness
            );
        }
    }

    /// No substance says how a pane is silvered, or that one is a cut stone: a review row's glass keeps its silvering (the
    /// Observatory's mirror floor, the Beacon's ring) and, from index 1.7 up, its index and skin (an empty star shell).
    #[test]
    fn the_table_leaves_a_reviewed_pane_its_silvering_and_its_cut() {
        let tables = super::super::materials_table::shipped().unwrap();
        let cooked = |signature: u64, model: &str, material: &str| {
            let row = tables.materials.row(signature, model, material).unwrap_or_else(|| panic!("{model}/{material}: no row"));
            let of = OfTable::new(row, tables.substances.get(&row.substance).unwrap());
            let mut r = read(&painted());
            finish_with_table(Some(&of), model, material, 0.0, &Default::default(), &mut r);
            r
        };
        for (signature, model, material, silver) in
            [(0xd013081766b878bcu64, "astrobasea", "glass_v_x", 0.3f32), (0x6ae8ced5251b01ab, "astrorotatestepa", "Ice_v", 0.1)]
        {
            let r = cooked(signature, model, material);
            assert!(r.class == Class::Glass && (r.metal - silver).abs() < 1e-6, "{model}/{material}: cooked {:?}, silvering {}", r.class, r.metal);
        }
        for (signature, model, material) in [(0x3ca38ad91670fa39u64, "grandstar", "GrandStarEmpty"), (0x8419a4ea1dfad51e, "capsulecage", "CrystalBackFace")] {
            let r = cooked(signature, model, material);
            assert!(r.class == Class::Glass && r.ior >= 1.7 && r.roughness <= 0.02, "{model}/{material}: a cut shell cooked index {}, roughness {}", r.ior, r.roughness);
        }
    }

    /// A water globe (Snow Cap's, Space Junk's) and Mario's air bubble are known to the tracer by the index their review row
    /// gives them: the table's substance (a window pane, a soap film) leaves it to them.
    #[test]
    fn the_table_leaves_a_water_globe_and_an_air_bubble_their_index() {
        use super::super::rt_census::{AIR_BUBBLES, AIR_INDEX, WATER_GLOBES, WATER_GLOBE_IOR, WATER_GLOBE_THICKNESS};
        let tables = super::super::materials_table::shipped().unwrap();
        let globes = WATER_GLOBES.iter().zip([0x84b22feef4b19929u64, 0xd4b568f3ae87454b]).map(|(g, s)| (g, s, WATER_GLOBE_IOR));
        for (&(model, material), signature, index) in globes.chain(AIR_BUBBLES.iter().map(|b| (b, 0xfea4a30960131460, AIR_INDEX))) {
            let row = tables.materials.row(signature, model, material).unwrap_or_else(|| panic!("{model}/{material}: no row"));
            let of = OfTable::new(row, tables.substances.get(&row.substance).unwrap());
            let mut r = read(&painted());
            r.signals.blend = 1;
            finish_with_table(Some(&of), model, material, 0.0, &Default::default(), &mut r);
            assert!(r.class == Class::Glass && (r.ior - index).abs() < 1e-6, "{model}/{material}: cooked {:?}, index {}, not {index}", r.class, r.ior);
            assert!(index < 1.1 || r.thickness >= WATER_GLOBE_THICKNESS, "{model}/{material}: a ball of water {} deep", r.thickness);
        }
    }

    /// Space Junk's domes over the maze planet are clear glass (rt_census.rs GLASS_DOMES). Taken as ice they cooked at
    /// ice's index, drew with ice's frost body and lay over the planet inside as a milky veil.
    #[test]
    fn a_glass_dome_is_glass_to_the_substance_table_too() {
        let tables = super::super::materials_table::shipped().unwrap();
        for (model, material) in super::super::rt_census::GLASS_DOMES {
            let row = tables.materials.row(0x84b22feef4b19929, model, material).unwrap_or_else(|| panic!("{model}/{material}: no row"));
            let of = OfTable::new(row, tables.substances.get(&row.substance).unwrap());
            let mut r = read(&painted());
            finish_with_table(Some(&of), model, material, 0.0, &Default::default(), &mut r);
            assert!(
                r.class == Class::Glass && (r.ior - 1.5).abs() < 0.01 && r.roughness <= 0.02,
                "{model}/{material}: a glass dome cooked {:?}, index {}, roughness {}", r.class, r.ior, r.roughness
            );
        }
    }

    #[test]
    fn a_substance_does_not_undo_a_light_or_a_see_through_draw() {
        assert_eq!(table_class(Class::Emissive, true, 0, Family::Metal, Class::Metal), Class::Emissive);
        assert_eq!(table_class(Class::Translucent, false, 1, Family::Paint, Class::Gloss), Class::Translucent);
        assert_eq!(table_class(Class::Gloss, true, 0, Family::Metal, Class::Metal), Class::Metal);
        assert_eq!(table_class(Class::Metal, true, 0, Family::Paint, Class::Gloss), Class::Gloss);
        // A wing drawn blended is lit as thin glass; a butterfly's cut-out wing is a lit surface.
        assert_eq!(table_class(Class::Translucent, true, 1, Family::Membrane, Class::Translucent), Class::Glass);
        assert_eq!(table_class(Class::Painted, false, 0, Family::Membrane, Class::Translucent), Class::Gloss);
    }

    /// The sea cups under Beach Bowl's and Buoy Base's seas and the walls of Sea Slide's ring of water are water to
    /// both tables that say what they are.
    #[test]
    fn the_sea_cups_and_channel_walls_are_water() {
        let tables = super::super::census_invariants::shipped().unwrap();
        for (signature, model, material) in [
            (0x6669a71a17e7cff8u64, "floaterlandplanetwater", "GxCupMat"),
            (0x6669a71a17e7cff8, "floaterlandplanetwater", "BxCupMatBackFace"),
            (0xd4b568f3ae87454b, "heavenlybeachplanetwater", "GxCupMat"),
            (0xfee2ce17c9de4894, "heavenlybeachplanetwater", "BxCupMatBackFace"),
            (0x47ad1842ca784e06, "oceanringplanet", "Tube2_v"),
            (0x47ad1842ca784e06, "oceanringplanet", "TubuOut_v"),
        ] {
            let row = tables.materials.row(signature, model, material).unwrap();
            assert_eq!(row.substance, "water", "{model} {material}: materials.tsv");
            assert!(WaterTable::shipped().row_for(model, material).is_some(), "{model} {material}: no row of rt_water.tsv");
        }
    }

    fn painted() -> MaterialIr {
        let mut m = MaterialIr { pixel_stage_count: 1, channel_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        let mut s = stage([15, 15, 15, 10], [7, 7, 7, 5]);
        s.channel = 0;
        m.stages.push(s);
        m.swaps = [[0, 1, 2, 3]; 4];
        m.material_color = [[255; 4]; 2];
        m
    }

    /// A kept sprite (kind sprite): the reading of sprite_as_reflection takes the sprite as its painted reflection; the
    /// material itself (the raster's) keeps it a highlight sprite, no painted reflection.
    #[test]
    fn a_kept_sprite_is_the_tracers_painted_reflection_and_the_raster_keeps_its_sprite() {
        let mut m = painted();
        m.coords.push(super::super::model_ir::CoordIr { kind: 1, source: 1, matrix: NONE });
        let mut s = stage([8, 15, 15, 0], [7, 7, 7, 0]);
        s.coord = 0;
        s.map = 0;
        m.stages.push(s);
        m.pixel_stage_count = 2;
        m.highlight_maps = vec![0];
        m.highlight_rough = 0.3;
        assert_eq!((read(&m).env_map, read(&m).signals.environment), (0xFF, false), "a highlight sprite: no painted reflection");
        let kept = sprite_as_reflection(&m);
        assert_eq!((read(&kept).env_map, read(&kept).signals.environment), (0, true), "kept: the sprite is its painted reflection");
        assert_eq!((m.highlight_maps.as_slice(), kept.stages.len()), (&[0u8][..], m.stages.len()), "the material itself unchanged");
        let table = ReviewTable::parse("model\tmaterial\tkind\npanel\tFlip*\tsprite\npanel\tOther\tprogram\n", "a test's table").unwrap();
        assert!(table.sprite_kept("panel", "Flip00_v") && !table.sprite_kept("panel", "Other") && !table.sprite_kept("rock", "Flip00_v"));
        assert_eq!(table.merged("panel", "Flip00_v").map(|r| (r.keep_sprite, r.metal_kind, r.keep_program)), Some((true, None, false)));
    }

    #[test]
    fn a_reflection_times_the_vertex_colour_follows_it_and_an_added_one_does_not() {
        // Bowser's Star Reactor's arena: the vertex colour, then that colour times the reflection map added to it (a
        // zero, b the raster colour, c the map, d the previous). An unlit vertex-coloured channel.
        let arena = |second: [u8; 4]| {
            let mut m = painted();
            m.channels[0].material_source = 1;
            m.coords.push(super::super::model_ir::CoordIr { kind: 1, source: 1, matrix: NONE });
            let mut s = stage(second, [7, 7, 7, 0]);
            s.channel = 0;
            s.coord = 0;
            s.map = 0;
            m.stages.push(s);
            m.pixel_stage_count = 2;
            m
        };
        let product = signals(&arena([15, 10, 8, 0]));
        assert!(product.environment && product.environment_by_vertex, "the map times the vertex colour takes its hue");
        // The map added on its own (a the map, b and c zero, d the previous): one tint for the material.
        let added = signals(&arena([8, 15, 15, 0]));
        assert!(added.environment && !added.environment_by_vertex, "an added map keeps the material's tint");
        // A material colour (no vertex colour) never follows one.
        let mut fixed = arena([15, 10, 8, 0]);
        fixed.channels[0].material_source = 0;
        assert!(!signals(&fixed).environment_by_vertex);
    }

    #[test]
    fn a_program_shows_its_vertex_colour_by_what_its_stages_multiply_it_by() {
        // The vertex colour passed as it is: shown once. By the map, doubled: twice. Doubled again at a second stage
        // (Dark Room's stone): four times. A constant added to it moves no slope; none past VERTEX_SHOWN_MOST; a program
        // that reads no vertex colour 1.
        let vertex = || {
            let mut m = painted();
            m.channels[0].material_source = 1;
            m
        };
        assert_eq!(vertex_shown(&vertex()), 1.0, "passed as it is");
        let mut doubled = vertex();
        doubled.stages[0] = stage([15, 8, 10, 15], [7, 7, 7, 5]);
        doubled.stages[0].channel = 0;
        doubled.stages[0].map = 0;
        doubled.stages[0].color_scale = 1;
        assert!((vertex_shown(&doubled) - 2.0).abs() < 1e-4, "{}", vertex_shown(&doubled));
        let mut twice = doubled.clone();
        twice.stages.push(stage([15, 15, 15, 0], [7, 7, 7, 0]));
        twice.stages[1].color_scale = 1;
        twice.pixel_stage_count = 2;
        assert!((vertex_shown(&twice) - 4.0).abs() < 1e-4, "{}", vertex_shown(&twice));
        let mut offset = doubled.clone();
        offset.stages[0].color_in[3] = 2;
        offset.registers[0] = [32, 32, 32, 255];
        assert!((vertex_shown(&offset) - 2.0).abs() < 1e-4, "an added constant: {}", vertex_shown(&offset));
        let mut eight = twice.clone();
        eight.stages[1].color_scale = 2;
        assert_eq!(vertex_shown(&eight), VERTEX_SHOWN_MOST, "eight times held at the most");
        let mut none = doubled.clone();
        none.stages[0].color_in = [15, 15, 15, 8];
        assert_eq!(vertex_shown(&none), 1.0, "no vertex colour read");
    }

    #[test]
    fn a_crown_of_leaves_and_a_cloud_let_the_sun_through() {
        // Good Egg's crown (a closed, lit mesh) by its name; a cloud; the trunk, a sky's cloud card and glass none;
        // the review's column over the name.
        let mut r = read(&painted());
        r.class = Class::Dielectric;
        assert_eq!(foliage_through("diskgardenplanet", "leafmat_v", &r), FOLIAGE_THROUGH);
        assert_eq!(foliage_through("raincloud", "cloudmat", &r), CLOUD_THROUGH);
        assert_eq!(foliage_through("cocotwina", "coconuttree_v", &r), 0.0);
        assert_eq!(foliage_through("cloudsky", "cloudmat", &r), 0.0);
        let mut glass = read(&painted());
        glass.class = Class::Glass;
        assert_eq!(foliage_through("anything", "leaf_v", &glass), 0.0);
        assert_eq!(foliage_through("heavenlybeachplanetwater", "dxfallmat_v_x", &glass), FALL_THROUGH);
        review("model\tmaterial\tthrough\nanything\tLeaf_v\t0.3\n", "anything", "Leaf_v", &mut r);
        assert!((r.through - 0.3).abs() < 1e-6);
    }

    #[test]
    fn the_players_forms_and_the_core_read_their_rows() {
        // The game's own tables: Boo Mario a ghost, the spring's coil iron, the core's light a luminance (so it
        // grows with the core) and its halo none, the rainbow form 1500 cd over its materials.
        let mut boo = read(&painted());
        finish("teresamario", "body_m_v", 10.0, &mut boo);
        assert_eq!(boo.class, Class::Translucent);
        let mut coil = read(&painted());
        finish("hoppermario.arc", "Snake_v", 10.0, &mut coil);
        assert_eq!(coil.class, Class::Metal);
        assert_eq!(METAL_KINDS[coil.metal_kind as usize - 1].0, "iron");
        // A named iron over a yellow map: a grey gain (the hue is the renderer's), the art times it at iron's
        // luminance; a map darker than iron keeps the whole of its light (gain 1).
        let mut disk = coil.clone();
        disk.class = Class::Metal;
        let cream = [0.89, 0.77, 0.55];
        for (map, gain_most) in [([0.95, 0.90, 0.20], false), (cream, false), ([0.30, 0.30, 0.30], true)] {
            metal_kind_over_paint(true, map, &mut disk);
            assert!(disk.base[0] == disk.base[1] && disk.base[1] == disk.base[2], "{:?}", disk.base);
            let lit = luminance(map.map(srgb_to_linear)) * srgb_to_linear(disk.base[0]);
            if gain_most {
                assert!(disk.base[0] > 0.9999, "{:?}", disk.base);
            } else {
                assert!((lit - luminance([0.562, 0.565, 0.578])).abs() < 0.005, "{map:?} {lit}");
            }
        }
        // A gold over its own paint keeps the gain metal_finish gave it.
        let mut door = coil.clone();
        door.class = Class::Metal;
        door.metal_kind = METAL_KINDS.iter().position(|(n, _)| *n == "gold").unwrap() as u8 + 1;
        metal_kind_over_paint(true, [0.9, 0.75, 0.3], &mut door);
        assert_eq!(door.base, coil.base);
        // Not named, no change.
        let mut kept = coil.clone();
        kept.class = Class::Metal;
        metal_kind_over_paint(false, cream, &mut kept);
        assert_eq!(kept.base, coil.base);
        let r = read(&painted());
        // The core's luminance as the energy audit sets it (a reviewed luminance, below zero).
        assert!(glow_of("astrocore", "CoreMat", &r)[3] < 0.0);
        assert_eq!(glow_of("astrocore", "NovaMat_v_x", &r)[3], 0.0);
        assert_eq!(glow_of("astrocore", "GlowMat", &r)[3], 0.0);
        // The rainbow form's 1500 cd split over its materials (rt_census.rs FORM_LIGHTS): the body's 600, an eyeball none.
        assert_eq!(glow_of("invinciblemario", "Body1_v", &r)[3], 600.0);
        assert_eq!(glow_of("invinciblemario", "EyeballL_v", &r)[3], 0.0);
    }

    #[test]
    fn a_metal_takes_its_kinds_f0_and_its_art_only_tints_it() {
        // Gold by its name over a blue art colour: gold's F0 a quarter towards blue's hue, at most gold's own.
        let mut r = read(&painted());
        r.class = Class::Metal;
        r.base = [0.2, 0.2, 0.8];
        metal_finish("astrobasea.arc", "Gold_v", &mut r);
        let lin = r.base.map(srgb_to_linear);
        let gold = METAL_KINDS[0].1;
        assert_eq!(r.metal_kind, 1);
        assert!((r.ior - 1.01).abs() < 1e-6);
        for c in 0..3 {
            assert!(lin[c] <= gold[c] + 1e-3 && lin[c] >= gold[c] * (1.0 - METAL_TINT) - 1e-3, "{c}: {lin:?}");
        }
        assert!(lin[0] > lin[2], "still gold");
        // Silver before iron; a generic name by its colour; a painted (green) metal keeps its colour; `art` keeps it.
        assert_eq!(rt_marks::material("fixironsilver_v").metal(), 2);
        assert_eq!(rt_marks::material("fixirongold").metal(), 1);
        assert_eq!(rt_marks::material("boltmat_v").metal(), 4);
        assert_eq!(metal_kind_of_colour([0.9, 0.9, 0.88]), 2);
        assert_eq!(metal_kind_of_colour([0.3, 0.3, 0.32]), 4);
        assert_eq!(metal_kind_of_colour([0.9, 0.7, 0.2]), 1);
        assert_eq!(metal_kind_of_colour([0.2, 0.8, 0.2]), 0);
        let mut green = read(&painted());
        green.class = Class::Metal;
        green.base = [0.2, 0.8, 0.2];
        metal_finish("anything", "Metal_v", &mut green);
        assert!(green.metal_kind == 0 && green.base == [0.2, 0.8, 0.2] && green.ior == 1.5);
        let mut art = read(&painted());
        art.class = Class::Metal;
        art.base = [0.5, 0.5, 0.5];
        review("model\tmaterial\tclass\tkind\nanything\tGold_v\tmetal\tart\n", "anything", "Gold_v", &mut art);
        metal_finish("anything", "Gold_v", &mut art);
        assert!(art.metal_kind == 255 && art.base == [0.5, 0.5, 0.5] && art.ior == 1.5);
        let mut iron = read(&painted());
        iron.class = Class::Metal;
        review("model\tmaterial\tkind\nanything\tGold_v\tiron\n", "anything", "Gold_v", &mut iron);
        metal_finish("anything", "Gold_v", &mut iron);
        assert!(iron.metal_kind == 4 && (iron.ior - 1.04).abs() < 1e-6);
        // Not a metal: nothing changes.
        let mut plain = read(&painted());
        let before = (plain.base, plain.ior);
        metal_finish("anything", "Gold_v", &mut plain);
        assert!((plain.base, plain.ior) == before && plain.metal_kind == 0);
    }

    #[test]
    fn a_face_part_is_a_plain_surface() {
        // An alpha-tested two-sided eyeball (a thin sheet by its shape) lets no light through once plain,
        // and a glossy part becomes a dielectric; the names.
        let mut m = painted();
        (m.alpha_comp0, m.alpha_ref0, m.alpha_comp1, m.alpha_op, m.cull) = (4, 128, 0, 0, 0);
        m.name = "EyeballL_v".into();
        let mut eye = read(&m);
        assert!(eye.transmission >= 0.25, "the thin sheet's, before");
        face_plain(&mut eye);
        assert!(eye.transmission == 0.0 && !matches!(eye.class, Class::Gloss | Class::Glass | Class::Metal | Class::Translucent));
        let mut gloss = read(&m);
        gloss.class = Class::Metal;
        gloss.metal = 1.0;
        face_plain(&mut gloss);
        assert!(gloss.class == Class::Dielectric && gloss.metal == 0.0);
        // An eye read as metal is a small gloss; an eye-light cone is no eye.
        let mut metal_eye = read(&m);
        (metal_eye.class, metal_eye.metal) = (Class::Metal, 1.0);
        finish("powerstar", "Eye", 0.0, &mut metal_eye);
        assert!(metal_eye.class == Class::Gloss && metal_eye.metal == 0.0 && metal_eye.roughness == 0.2);
        let mut lit_eye = read(&m);
        (lit_eye.class, lit_eye.roughness, lit_eye.metal) = (Class::Dielectric, 0.8, 0.0);
        finish("mario", "EyeballL_v", 0.0, &mut lit_eye);
        assert!(lit_eye.class == Class::Dielectric && lit_eye.roughness == 0.2, "{:?}", lit_eye.class);
        let mut lid = read(&m);
        (lid.class, lid.roughness, lid.metal) = (Class::Dielectric, 0.8, 0.0);
        finish("mario", "EyeLid_v", 0.0, &mut lid);
        assert!(lid.roughness == 0.8, "a lid is no eye");
        assert!(is_eye("Eye") && is_eye("Eye1_v") && !is_eye("EyeLightCone_v_x") && !is_eye("EyeLid_v"));
        assert_eq!(face_kind("EyeballL_v"), 2);
        assert_eq!(face_kind("Penguin_EyeM_Mat_v"), 2);
        assert_eq!(face_kind("EyeLid_v"), 1);
        assert_eq!(face_kind("Lip_v"), 1);
        assert_eq!(face_kind("Face_v"), 1);
        assert_eq!(face_kind("Body1_v"), 0);
        assert_eq!(face_kind("SideFaceMat_v"), 0);
        assert_eq!(face_kind("lightcone_eyeA_v_x"), 0);
        assert_eq!(face_kind("EyeLightCone_v_x"), 0);
        assert_eq!(face_kind("EyeBeam_v"), 0);
        // An eye's light named for its light alone (Megaleg's core bloom), never an eye.
        assert_eq!(face_kind("EyeLight_v_x"), 0);
        assert!(!is_eye("eyelightcone_v_x") && is_eye("EyeballL_v"));
        assert_eq!(face_kind("FlipPanel"), 0);
    }

    #[test]
    fn a_lit_colour_from_the_vertex_colour_is_de_lit() {
        // The vertex colour as the colour, unlit or lit, takes the cooker's gain; a lit colour from a register
        // does not (the game's live colour); blended alike.
        let mut m = painted();
        m.channels[0].material_source = 1;
        assert!(super::super::debake::debakes(&m), "painted from the vertex colour");
        m.channels[0].enable = 1;
        m.channels[0].light_mask = 1;
        assert!(super::super::debake::debakes(&m), "lit, its colour the vertex colour");
        (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 5);
        assert!(super::super::debake::debakes(&m), "blended by the same rule");
        m.blend_type = 0;
        m.channels[0].material_source = 0;
        assert!(!super::super::debake::debakes(&m), "lit, its colour a register (the vertex colour unread)");
    }

    #[test]
    fn a_colour_the_light_does_not_brighten_is_unlit() {
        // The vertex colour unlit and the light in the alpha alone (the game's planets' vertex program).
        let mut m = painted();
        m.channel_count = 1;
        m.channels[0].material_source = 1;
        (m.channels[1].enable, m.channels[1].light_mask) = (1, 1);
        m.ambient_color[0] = [0, 0, 0, 100];
        // The colour as drawn, the lit alpha unread by it (Ghostly's tower, its glow aside): unlit.
        assert!(colour_unlit(&m), "the colour stays whole on every side");
        // The colour darkened by the lit alpha (most planets: rasc x rasa): lit.
        m.stages[0].color_in = [15, 10, 11, 15];
        assert!(!colour_unlit(&m), "the lit alpha darkens the colour");
        // Its ambient already white: no face darker than another, unlit.
        m.ambient_color[0] = [0, 0, 0, 255];
        assert!(colour_unlit(&m), "a white ambient leaves nothing to rise");
        // A colour channel lit as usual: lit.
        let mut lit = painted();
        (lit.channels[0].enable, lit.channels[0].light_mask) = (1, 1);
        lit.ambient_color[0] = [60, 60, 60, 255];
        assert!(!colour_unlit(&lit), "a lit colour channel rises");
        // Not lit at all: the painted class's, not this flag's.
        assert!(!colour_unlit(&painted()));
    }

    #[test]
    fn an_alpha_tested_material_keeps_its_look() {
        // Holes are not a look: an unlit alpha-tested sheet is painted and lets some light through, two-sided.
        let mut m = painted();
        m.alpha_comp0 = 4;
        m.alpha_ref0 = 128;
        m.alpha_comp1 = 0;
        m.alpha_op = 0;
        m.cull = 0;
        let r = read(&m);
        assert_eq!(r.class, Class::Painted);
        assert!(r.signals.alpha_test && r.transmission >= 0.25);
    }

    #[test]
    fn the_colour_a_glow_shows_is_found() {
        // The stage passes the raster colour, the register's material colour: losing it loses everything.
        let m = painted();
        assert_eq!(glow_source(&m), 8, "material colour 0: NEBULA_ROW_MATERIAL_COLOR + 1");
        let mut dark = painted();
        dark.material_color = [[0, 0, 0, 255]; 2];
        assert_eq!(glow_source(&dark), 0, "nothing shown: no source");
    }

    /// A pack's `class:<kind>` row of RtGlow.tsv sets the strength of what glows by its class (the kind of its name), the
    /// later layer's standing; a strength of 0 turns the kind off for the pack.
    #[test]
    fn a_packs_class_row_sets_the_strength_of_a_kind() {
        use super::super::pack_tables::{test_scope, Kind::Glow};
        let mut m = painted();
        (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 1);
        m.name = "CableMat_v".into();
        let r = read(&m);
        assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &r).0[3], -300.0);
        for (layers, wanted) in [(["class:lava\town\t90\n", "class:lava\town\t95\n"], -95.0), (["class:lava\town\t95\n", "class:lava\town\t90\n"], -90.0)] {
            let _pack = test_scope(&[(Glow, layers[0]), (Glow, layers[1])]);
            assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &r), ([1.0, 1.0, 1.0, wanted], GLOW_NAME));
            assert_eq!(glow_with_rule("testplanet", "SunMat_v", &r).0[3], -400.0, "another kind keeps its own");
        }
        let _pack = test_scope(&[(Glow, "class:lava\town\t0\n")]);
        assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &r).1, GLOW_NONE);
    }

    #[test]
    fn what_glows_is_found_by_its_data() {
        // An added surface is no light by its class alone (12-10); a row lights it, at the row's strength; a painted
        // one, a sky's and a bloom twin's do not; lava by its name.
        let mut m = painted();
        (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 1);
        m.name = "CableMat_v".into();
        let r = read(&m);
        assert_eq!(r.class, Class::Emissive);
        assert_eq!(glow_with_rule("testmodel", "CableMat_v", &r).1, GLOW_NONE, "an emissive with no row");
        assert_eq!(glow_with_rule("testmodel", "LaserBeam_v", &r).1, GLOW_NONE, "a beam with no row");
        {
            use super::super::pack_tables::{test_scope, Kind::Glow};
            let _pack = test_scope(&[(Glow, "testmodel/cablemat_v\town\t-150\n")]);
            assert_eq!(glow_with_rule("testmodel", "CableMat_v", &r), ([1.0, 1.0, 1.0, -150.0], GLOW_ROW), "its row lights it");
            assert_eq!(glow_with_rule("testmodel", "LaserBeam_v", &r).1, GLOW_NONE, "another material of the model");
        }
        assert_eq!(glow_with_rule("vrsky", "CableMat_v", &r).1, GLOW_NONE);
        assert_eq!(glow_with_rule("testmodelbloom", "CableMat_v", &r).1, GLOW_NONE);
        assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &r), ([1.0, 1.0, 1.0, -300.0], GLOW_NAME));
        // A row of lava sets its colour (a saturated orange-red) at the lava class's luminance and keeps the name rule.
        let row = glow_with_rule("lavahomeplanet", "lavamat_v", &r);
        assert_eq!(row, ([1.0, 0.4, 0.1, -300.0], GLOW_NAME));
        // The colour it shows with its own map (a red-orange map under a yellow-green register), not the register's.
        let mut lava = r.clone();
        lava.base = [0.55, 1.0, 0.02];
        lava.shown = Some([0.5, 0.25, 0.0]);
        assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &lava), ([1.0, 0.5, 0.0, -300.0], GLOW_NAME));
        // A material showing almost nothing at the cook keeps the colour it had.
        lava.shown = Some([0.01, 0.0, 0.0]);
        assert_eq!(glow_with_rule("lavatestplanet", "lavamat_v", &lava).0[1], 1.0);
        let mut dark = m.clone();
        dark.material_color = [[0, 0, 0, 255]; 2];
        let d = read(&dark);
        assert_eq!(d.class, Class::Emissive);
        assert_eq!(d.glow_source, 8, "material colour 0 lights it");
        assert_eq!(glow_with_rule("testmodel", "StarLightMat_v", &d).1, GLOW_NONE, "a live emissive with no row");
        let flat = read(&painted());
        assert_eq!(glow_with_rule("testmodel", "CableMat_v", &flat).1, GLOW_NONE);
    }

    #[test]
    fn a_lamp_a_sign_and_a_barrier_that_glowed_now_light() {
        let mut m = painted();
        (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 1);
        let r = read(&m);
        let rows: [(&str, &str, f32); 19] = [
            ("dorayakifortressplanet", "BarrierMat_v", 600.0),
            ("piefortress", "BarrierMat_v", 600.0),
            ("piefortresslow", "BarrierMat_v", 600.0),
            ("teresamansionglaringlighta", "lambert3_v_x", 400.0),
            ("sandriverglaringlighta", "lambert3_v_x", 400.0),
            ("ghostshipcaveplanet", "TeresaRoomGlaringLight01:LightMat_v_x", 400.0),
            ("warppod", "LightMat_v", 150.0),
            ("astrodomeobservatory", "Z_SpotLight_v", 150.0),
            ("heavensdoorappearstepa", "AppearLightMat_v", 80.0),
            ("gravitylightroad", "GravityLightMat_v_x", 150.0),
            ("gravitylightroad", "AGravityLightMat_v_x", 150.0),
            ("astrocountdownplate", "StarNumber01_v_x", 60.0),
            ("astrocountdownplate", "StarNumber01_v_x(2)", 60.0),
            ("astrostarplatebedroom", "StoneFlatMat_v_x", 60.0),
            ("astrostarplatekitchen", "StoneFlatMat_v_x", 60.0),
            ("astrostarplatemachine", "StoneFlatMat_v_x", 60.0),
            ("astrostarplateobservatory", "StoneFlatMat_v_x", 60.0),
            ("astrostarplatetower", "StoneFlatMat_v_x", 60.0),
            ("astrostarplatewell", "StoneFlatMat_v_x", 60.0),
        ];
        for (model, material, candela) in rows {
            assert_eq!(glow_with_rule(model, material, &r).0[3], candela, "{model}/{material} lights what is near it");
        }
        // A crystal's painted highlight is no light.
        assert_eq!(glow_with_rule("crystalbox", "HiLightMat", &r).1, GLOW_NONE);
    }

    #[test]
    fn a_model_is_read_before_the_cook_where_another_asks_for_it() {
        let asked = |stems: &[&str]| {
            let stems: Vec<String> = stems.iter().map(|s| model_stem(&format!("/ObjectData/{s}.arc/{s}.bdl"))).collect();
            let mut asked: Vec<String> = twins_asked(&stems).into_iter().collect();
            asked.sort();
            asked
        };
        assert_eq!(asked(&["Ship", "ShipLow", "Rock", "Sun", "SunBloom"]), ["ship", "sunbloom"], "a far twin's near model and a bloom twin");
        assert_eq!(asked(&["Ab", "AbLow", "AbLowBreak", "CMiddle"]), ["ab", "ablow"], "a near model that is a far twin itself; one that is not there");
        // Whatever twin_of and in_bloom look a model up by is among them.
        for far in ["shiplow", "shipmiddle", "shipbreak"] {
            assert_eq!(asked(&["ship", far]), [near_stem(far).unwrap()]);
        }
    }

    #[test]
    fn a_far_twin_follows_its_near_model() {
        // A far twin's material takes the near one's class by name, else the near model's most
        // common class; a material its bloom twin draws again glows.
        let mut gloss = read(&painted());
        gloss.class = Class::Gloss;
        gloss.roughness = 0.1;
        (gloss.twin_backface, gloss.wave_scale) = (true, 0.3);
        let plain = read(&painted());
        let mut twins = Twins {
            near: std::collections::HashMap::new(),
            areas: std::collections::HashMap::new(),
            bloom: std::collections::HashMap::new(),
        };
        twins.near.insert("testtwin".into(), vec![("road_v".into(), gloss.clone()), ("grass_v".into(), plain.clone()),
                                                  ("rock_v".into(), plain.clone())]);
        twins.bloom.insert("testtwin".into(), ["grass_v".to_string()].into_iter().collect());
        *TWINS.write().unwrap() = Some(twins);
        let mut far = read(&painted());
        follow_twin("testtwinlow", "Road_v", &mut far);
        assert!(far.class == Class::Gloss && far.roughness == 0.1 && far.rule == "its near twin's");
        assert_eq!((far.twin_backface, far.wave_scale), (true, 0.3), "a far twin's water is its near model's: no pop");
        let mut other = read(&painted());
        other.class = Class::Metal;
        follow_twin("testtwinmiddle", "Lod_v", &mut other);
        assert_eq!(other.class, plain.class, "the near model's most common class");
        let mut none = read(&painted());
        none.class = Class::Metal;
        follow_twin("othermodellow", "Road_v", &mut none);
        assert_eq!(none.class, Class::Metal);
        // A far twin's own water row or lava name keeps its class over the near model's most common one.
        for (rule, class) in [("water (rt_water.tsv)", Class::Water), ("falling water or foam (rt_water.tsv)", Class::WaterFoam),
                              ("lava or a sun (rt_marks.tsv)", Class::Emissive)] {
            let mut own = read(&painted());
            (own.class, own.rule) = (class, rule);
            follow_twin("testtwinlow", "Water_low_v", &mut own);
            assert!(own.class == class && own.rule == rule, "{rule}: {:?}", own.class);
        }
        assert_eq!(glow_with_rule("testtwin", "Grass_v", &plain).1, GLOW_BLOOM);
        assert_eq!(glow_with_rule("testtwinlow", "Grass_v", &plain).1, GLOW_BLOOM, "the near one's glow");
        assert_eq!(glow_with_rule("testtwin", "Rock_v", &plain).1, GLOW_NONE);
        // A near model mostly clear (Good Egg's capsule: its ice): a far material of another name keeps its own opaque
        // reading; one of the same name, and a clear one of its own, take the near class.
        let mut ice = read(&painted());
        (ice.class, ice.ior) = (Class::Glass, 1.31);
        TWINS.write().unwrap().as_mut().unwrap().near.insert("testcapsule".into(),
            vec![("icemat_v".into(), ice.clone()), ("iceback_v".into(), ice.clone()), ("refiron_v".into(), gloss.clone())]);
        let mut block = read(&painted());
        block.class = Class::Dielectric;
        let own_rule = block.rule;
        follow_twin("testcapsulelow", "lambert2_v", &mut block);
        assert!(block.class == Class::Dielectric && block.rule == own_rule, "an opaque block stays opaque: {:?}", block.class);
        let mut named = read(&painted());
        follow_twin("testcapsulelow", "IceMat_v", &mut named);
        assert!(named.class == Class::Glass && named.ior == 1.31, "the same name takes the near ice");
        let mut clear_own = read(&painted());
        clear_own.class = Class::Translucent;
        follow_twin("testcapsulelow", "Shell_v", &mut clear_own);
        assert_eq!(clear_own.class, Class::Glass, "a clear far material takes the near model's clear class");
        twins_clear();
    }

    #[test]
    fn lava_and_suns_are_named_so() {
        for (stem, name) in [("lavahomeplanet", "lavamat_v"), ("lavameteoplanet", "lava_m_v"), ("lavajshapeplanet", "lava2_v"),
                             ("floaterotakingplanet", "lava00_v"), ("iceringfireplanet", "lava_01_v"), ("hellballrotatepartsa", "lava_v"),
                             ("koopavs3cylinderinsideplanetlow", "magma_lod_v"), ("bossplanetr50", "yougan"),
                             ("koopabattlesunplanet", "sunmat"), ("lavajambosunplanet", "sunmat_v"), ("lavahomevolcanoflow", "lavamat"),
                             ("lavaprominenceenvironment", "prominencemat_v_x"), ("lavaprominencetriple", "prominencemat_v")] {
            assert!(lava_or_sun(stem, name), "{stem}/{name}");
        }
        for (stem, name) in [("lavahomeplanet", "lavarock_v"), ("lavahomeplanet", "lavaundergorund_v"),
                             ("lavahomevolcanoinnerflow", "lavaedgemat_v"), ("koopabattlemapplanetbloom", "lavamat_v"),
                             ("minihellprominencegalaxy", "sunmat_v"), ("vrdarkspace", "sunmat"), ("koopavs3sandplanet", "suna_v"),
                             ("lavahomeplanet", "meltmountain_v"), ("lavaprominencetriplebloom", "prominencemat_v")] {
            assert!(!lava_or_sun(stem, name), "{stem}/{name}");
        }
    }

    #[test]
    fn sheens_say_their_body() {
        assert_eq!(sheen_kind("crystalcages.bdl", "HiLightMat"), SheenKind::Crystal);
        assert_eq!(sheen_kind("capsulecage", "CrystalFaceMat(2)"), SheenKind::Crystal);
        assert_eq!(sheen_kind("bosskameck", "StickJewelHiLightMat_v"), SheenKind::Crystal);
        assert_eq!(sheen_kind("koopavs3dryiceplanet", "DIceFace01_v"), SheenKind::Ice);
        assert_eq!(sheen_kind("mariofreezeice", "Break_HiLightMat(3)"), SheenKind::Ice);
        assert_eq!(sheen_kind("someplanet", "glass_omote_v"), SheenKind::Glass);
        assert_eq!(sheen_kind("starpiececluster", "StarPieceClusterMat_v"), SheenKind::Unknown);
    }

    #[test]
    fn falling_water_is_named_so() {
        for name in ["FallMat_v_x", "A_FallMat_v_x", "zz_FallMat_v_x", "DxFallMat_v_x", "HxCupFallMat_v_x", "ExFallMatSplash_v_x", "taki_v_x",
                     "FallBackFaceMat_v", "AxCupFallMatBackFace_v_x"] {
            assert!(falling_water(name), "{name}");
        }
        for name in ["glass_v_x", "OtaKingLow_a_v", "crystal_v", "WaterMat_v_x", "Rainfall_v", "FallenLeaf_v", "MyFallMat_v"] {
            assert!(!falling_water(name), "{name}");
        }
    }

    #[test]
    fn water_and_overrides_finish_a_reading() {
        let m = painted();
        let mut r = read(&m);
        finish("heavenlybeachplanetwater.bdl", "CxSeaMat", 40.0, &mut r);
        assert_eq!(r.class, Class::Water);
        assert!((r.ior - 1.33).abs() < 1e-6 && (r.thickness - 40.0).abs() < 1e-6);
        let mut other = read(&m);
        finish("somethingelse", "CxSeaMat", 3.0, &mut other);
        assert_eq!(other.class, Class::Painted);
        assert!(name_matches("Water*", "watermat_v_x") && !name_matches("Water", "watermat"));
    }

    #[test]
    fn blended_falling_water_and_foam_read_as_water_foam() {
        // A blended sheet whose row is falling water is water foam (an aerated lit sheet, number 10); the same
        // blend under another name stays translucent, and an opaque painted sheet keeps its class.
        let blended = |name: &str| {
            let mut m = painted();
            m.name = name.to_string();
            (m.blend_type, m.blend_src, m.blend_dst) = (1, 4, 5);
            read(&m)
        };
        for name in ["DxFallMat_v_x", "FallBackFaceMat_v", "taki_v_x"] {
            let r = blended(name);
            assert_eq!(r.class, Class::WaterFoam, "{name}");
            assert_eq!(r.class as u8, 10);
            assert!(r.roughness == 1.0 && r.tint_keep == 0.0 && (r.ior - 1.33).abs() < 1e-6 && r.transmission == 0.5, "{name}");
        }
        assert_eq!(blended("GlassMat_v").class, Class::Translucent);
        let mut opaque = painted();
        opaque.name = "FallMat_v_x".to_string();
        assert_eq!(read(&opaque).class, Class::Painted);
        assert_eq!(Class::by_name("water_foam"), Some(Class::WaterFoam));
        assert_eq!(Class::WaterFoam.name(), "water_foam");
    }

    #[test]
    fn a_water_row_that_is_falling_water_is_foam_and_still_water_stays_water() {
        let rows = "model\tmaterial\nsomeplanet\tFallMat_v_x\nsomeplanet\tWaterMat_v_x\nsomeplanet\tDxFall*\n";
        let finished = |name: &str| {
            let mut r = read(&painted());
            finish_with_tables(&WaterTable::parse(rows).unwrap(), "", "someplanet", name, 5.0, &super::super::model_ir::RayRows::default(), &mut r);
            r
        };
        let fall = finished("FallMat_v_x");
        assert_eq!(fall.class, Class::WaterFoam);
        assert!(fall.roughness == 1.0 && fall.transmission == 0.5 && fall.tint_keep == 0.0, "not deep water: no absorption, matte, no tint");
        assert_eq!(finished("DxFallMat_v_x").class, Class::WaterFoam, "a row's trailing * and falling water");
        let still = finished("WaterMat_v_x");
        assert_eq!(still.class, Class::Water);
        assert!((still.ior - 1.33).abs() < 1e-6 && still.transmission == 1.0 && still.roughness < 0.1, "still water keeps its clear, absorbing form");
        assert_eq!(finished("Other_v").class, Class::Painted, "not in the table");
    }

    #[test]
    fn the_reviews_falling_water_rows_say_water_foam() {
        // The shipped rows for two falls' splash foam (white water scatters: no tint, no mirror) name the class, wet
        // with a sheen (roughness 0.35 to 0.45, the owner's m12 audit 12-10: at 1.0 it read as chalk).
        for (stem, name) in [("heavenlybeachplanetwater", "ExFallMatSplash_v"), ("reversekingdomplanet", "taki_ike_v")] {
            let mut r = read(&painted());
            finish(stem, name, 0.0, &mut r);
            assert_eq!(r.class, Class::WaterFoam, "{stem} {name}");
            assert!((0.35..=0.45).contains(&r.roughness) && r.tint_keep == 0.0, "{stem} {name}");
            assert!((r.ior - 1.33).abs() < 1e-6, "{stem} {name}: water's index, not the painted surface's 1.5");
        }
    }

    #[test]
    fn the_water_table_reads_its_two_columns_and_their_defaults() {
        let t = WaterTable::parse(
            "# a note\nmodel\tmaterial\ttwin_backface\twave_scale\n\
             SeaStem\tSea_v\t\t1.0\nSeaStem\tSeaBack_v\t1\t1.0\npoolstem\tPool*\t0\t0.3\nplain\tWater\n",
        )
        .unwrap();
        let rows: Vec<(&str, &str, bool, f32)> = t.0.iter().map(|r| (r.model.as_str(), r.material.as_str(), r.twin_backface, r.wave_scale)).collect();
        assert_eq!(rows, [("seastem", "Sea_v", false, 1.0), ("seastem", "SeaBack_v", true, 1.0), ("poolstem", "Pool*", false, 0.3), ("plain", "Water", false, 1.0)]);
        // A row of the old two-column form, and a header that spells its names with a space: the defaults.
        let old = WaterTable::parse("model\tmaterial\nplain\tWater\n").unwrap();
        assert_eq!((old.0[0].twin_backface, old.0[0].wave_scale), (false, 1.0));
        let spaced = WaterTable::parse("model\tmaterial\ttwin backface\twave scale\nplain\tWater\t1\t0.5\n").unwrap();
        assert_eq!((spaced.0[0].twin_backface, spaced.0[0].wave_scale), (true, 0.5));
        // The first row that matches (a model's stem in any case, a trailing * on the name) says.
        assert_eq!(t.row_for("POOLSTEM", "pool_deep").map(|r| r.wave_scale), Some(0.3));
        assert!(t.row_for("poolstem", "Other").is_none() && t.row_for("other", "Pool_v").is_none());
    }

    #[test]
    fn the_water_table_refuses_a_value_it_does_not_know_and_names_the_row() {
        let head = "model\tmaterial\ttwin_backface\twave_scale\n";
        for (row, wanted) in [
            ("ocean\tSea_v\tyes\t", "twin_backface \"yes\" is not 0 or 1"),
            ("ocean\tSea_v\t2\t", "twin_backface \"2\" is not 0 or 1"),
            ("ocean\tSea_v\t\tchoppy", "wave_scale \"choppy\" is not a number from 0 to 1"),
            ("ocean\tSea_v\t\t1.5", "wave_scale \"1.5\" is not a number from 0 to 1"),
            ("ocean\tSea_v\t\t-0.1", "wave_scale \"-0.1\" is not a number from 0 to 1"),
            ("ocean\tSea_v\t\tNaN", "wave_scale \"NaN\" is not a number from 0 to 1"),
            ("ocean\tSea_v\t\tinf", "wave_scale \"inf\" is not a number from 0 to 1"),
        ] {
            let said = format!("{:#}", WaterTable::parse(&format!("{head}fine\tWater\n{row}\n")).unwrap_err());
            assert!(said.contains("line 3 (ocean Sea_v)") && said.contains(wanted), "{row}: {said}");
        }
        for (text, wanted) in [
            ("model\tmaterial\tcalm\nocean\tSea_v\n", "the column \"calm\""),
            ("model\tmaterial\twave_scale\twave_scale\nocean\tSea_v\n", "given twice"),
            ("material\twave_scale\nSea_v\t1\n", "no model column"),
            ("model\tmaterial\n\tSea_v\n", "needs a model and a material"),
            ("# only a note\n", "no header row"),
        ] {
            let said = format!("{:#}", WaterTable::parse(text).unwrap_err());
            assert!(said.contains(wanted), "{text:?}: {said}");
        }
    }

    /// The shipped table: every back-face twin of a coplanar pair has the flag and no front sheet has, a calm body's
    /// scale is the spec's 0.25 to 0.45 and a cup's wall 0, and the cook reads them into the reading.
    #[test]
    fn the_shipped_water_table_marks_each_back_face_twin_and_no_front() {
        let table = WaterTable::shipped();
        let finished = |stem: &str, name: &str| {
            let mut r = read(&painted());
            finish(stem, name, 0.0, &mut r);
            r
        };
        for (stem, name) in [
            ("floaterlandplanetwater", "FxSeaMatBuckFace_v"),
            ("floaterlandplanetwater", "BxCupMatBackFace"),
            ("heavenlybeachplanetwater", "FxSeaMatBuckFace"),
            ("heavenlybeachplanetwater", "BxCupMatBackFace"),
            ("ghostshipcaveplanet", "WaterBack_v"),
            ("underseatunnelplanet", "WaterBack_v"),
            ("foresthomeplanetindirect", "FallBackFaceMat_v"),
            ("reversekingdomplanetindirect", "FallBackFaceMat_v"),
        ] {
            assert!(finished(stem, name).twin_backface, "{stem} {name}");
        }
        for (stem, name) in [
            ("floaterlandplanetwater", "CxSeaMat_v_x"),
            ("floaterlandplanetwater", "GxCupMat"),
            ("heavenlybeachplanetwater", "CxSeaMat"),
            ("ghostshipcaveplanet", "WaterFace_v_x"),
            ("underseatunnelplanet", "WaterFace_v_x"),
            ("teresaroomplanet", "WaterFace"),
            ("astrobasea", "SpringMat_v_x"),
            ("someothermodel", "WaterBack_v"),
        ] {
            assert!(!finished(stem, name).twin_backface, "{stem} {name}");
        }
        // Completeness by name: a row is a twin exactly when its name says back face or inside (the Gambol planet's
        // water_insied, its surface's inner sheet; the ice layers are not here).
        for row in &table.0 {
            let lower = row.material.to_ascii_lowercase();
            let named = lower.contains("backface") || lower.contains("buckface") || lower.contains("waterback") || lower.contains("insied");
            assert_eq!(row.twin_backface, named, "{} {}", row.model, row.material);
        }
        // The open sea 1, the calm bodies 0.25 to 0.45, and what the cook reads.
        assert_eq!(finished("floaterlandplanetwater", "CxSeaMat_v_x").wave_scale, 1.0);
        assert_eq!(finished("heavenlybeachplanetwater", "CxSeaMat").wave_scale, 0.45, "Beach Bowl's lagoon");
        assert_eq!(finished("astrobasea", "SpringMat_v_x").wave_scale, 0.25);
        assert_eq!(finished("honeyqueenplanet", "WaterMat_v_x").wave_scale, 0.35);
        assert_eq!(finished("teresaroomplanet", "WaterFace").wave_scale, 1.0, "an empty cell is 1");
        assert_eq!(finished("notwater", "Rock_v").wave_scale, 1.0);
        // 0 is a wall of a water's model, no body's surface (fluid.tsv solid): the two sea cups and their twins alone.
        let walls: Vec<(&str, &str)> = table.0.iter().filter(|r| r.wave_scale == 0.0).map(|r| (r.model.as_str(), r.material.as_str())).collect();
        assert_eq!(walls.len(), 4, "{walls:?}");
        assert!(walls.iter().all(|(_, material)| ["GxCupMat", "BxCupMatBackFace"].contains(material)), "{walls:?}");
        for row in table.0.iter().filter(|r| r.wave_scale > 0.0 && r.wave_scale < 1.0) {
            assert!((0.25..=0.45).contains(&row.wave_scale), "{} {}: {}", row.model, row.material, row.wave_scale);
        }
        assert!(finished("pukupukugambolplanet", "water_insied").twin_backface && !finished("pukupukugambolplanet", "water_up_v_x").twin_backface);
        assert!(table.0.iter().any(|r| r.wave_scale < 1.0) && table.0.iter().filter(|r| r.twin_backface).count() == 11, "eight water and fall twins, the cup fall's and the Gambol planet's two");
    }

    /// A review row or a water row for a material holds for its numbered copies, unless the copy is named itself.
    #[test]
    fn a_row_for_a_material_holds_for_its_numbered_copies() {
        let table = "model\tmaterial\troughness\nboss\tLeg_v\t0.1\nboss\tLeg_v(3)\t0.7\n";
        let rough = |name: &str| {
            let mut r = read(&MaterialIr { name: name.to_string(), ..painted() });
            review(table, "boss", name, &mut r);
            r.roughness
        };
        assert_eq!((rough("Leg_v"), rough("Leg_v(2)"), rough("Leg_v(3)")), (0.1, 0.1, 0.7));
        let water = WaterTable::parse("model\tmaterial\ttwin_backface\twave_scale\nsea\tSea\t\t0.5\n").unwrap();
        assert!(water.row_for("sea", "Sea(2)").is_some() && water.row_for("sea", "Seam").is_none());
    }

    #[test]
    fn a_crisp_map_is_smooth_and_a_soft_one_rough() {
        let flat = vec![[128u8, 128, 128, 255]; 16];
        assert!((roughness_of_map(4, 4, &flat).unwrap() - 0.35).abs() < 1e-6, "no detail: the softest");
        let mut checker = vec![[0u8, 0, 0, 255]; 16];
        for (i, t) in checker.iter_mut().enumerate() {
            if (i % 4 + i / 4) % 2 == 0 {
                *t = [255, 255, 255, 255];
            }
        }
        assert!((roughness_of_map(4, 4, &checker).unwrap() - 0.03).abs() < 1e-6, "every texel an edge: chrome");
        assert_eq!(mean_colour(&[[255, 128, 0, 255]]).unwrap()[0], 1.0);
    }

    /// The material classes of docs/modding/how-tos/writing-material-shaders.md, in its order, and the numbers each reading takes from glTF.
    #[test]
    fn a_gltf_material_is_classed_as_the_ray_tracing_page_says() {
        use super::super::model_ir::PBR_OPAQUE;
        let means = PbrMeans::default();
        let of = |edit: &dyn Fn(&mut PbrMaterial)| {
            let mut p = PbrMaterial { metal: 0.0, roughness: 0.8, ..PbrMaterial::default() };
            edit(&mut p);
            pbr_reading(&p, &means)
        };
        // glTF's default material is fully metal.
        assert_eq!(pbr_reading(&PbrMaterial::default(), &means).class, Class::Metal);
        let glass = of(&|p| {
            p.alpha_mode = PBR_BLEND;
            p.transmission = Some(1.0);
            p.ior = 1.33;
        });
        assert_eq!((glass.class, glass.transmission, glass.ior, glass.signals.blend), (Class::Glass, 1.0, 1.33, 1));
        let see_through = of(&|p| {
            p.alpha_mode = PBR_BLEND;
            p.base_color[3] = 0.25;
        });
        assert_eq!((see_through.class, see_through.transmission), (Class::Translucent, 0.75));
        assert_eq!(of(&|p| p.metal = 0.5).class, Class::Metal);
        let unlit = of(&|p| {
            p.flags = PBR_UNLIT;
            p.base_color = [0.2, 0.4, 0.6, 1.0];
        });
        assert_eq!((unlit.class, unlit.emission, unlit.signals.lit), (Class::Emissive, [0.2, 0.4, 0.6], false));
        assert_eq!(of(&|p| p.emissive = [1.0, 1.0, 1.0]).class, Class::Emissive);
        assert_eq!(of(&|p| p.roughness = 0.4).class, Class::Gloss);
        let rough = of(&|p| p.alpha_mode = PBR_OPAQUE);
        assert_eq!((rough.class, rough.env_map, rough.env_tint, rough.transmission), (Class::Dielectric, 0xFF, [0.0; 3], 0.0));
        // The maps' means scale the factors; a mask tests alpha.
        let mapped = pbr_reading(
            &PbrMaterial { metal: 1.0, roughness: 0.5, alpha_mode: PBR_MASK, ..PbrMaterial::default() },
            &PbrMeans { metal: 0.25, roughness: 0.5, ..PbrMeans::default() },
        );
        assert_eq!((mapped.class, mapped.metal, mapped.roughness, mapped.signals.alpha_test), (Class::Gloss, 0.25, 0.25, true));
    }
}
