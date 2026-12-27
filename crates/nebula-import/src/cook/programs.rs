//! A material's programs: one vertex and one pixel shader written for exactly what it does, numbered by first use so that
//! materials differing only in which constants, textures or coordinates they name share a program. The compiled set and
//! its table come from tools/dev/build_programs.py over these texts.

use super::clip::{self, ClipIr, Track, KIND_REGISTERS};
use super::model_ir::*;
use super::{archive, in_turn, pak_files, Stats};
use anyhow::{bail, Context, Result};
use std::collections::{BTreeSet, HashMap, HashSet};
use std::fmt::Write as _;
use std::fs::File;
use std::io::{BufWriter, Write as _};
use std::path::Path;

// What a constant row holds: the cook's own row numbers, which the programs read rows by and which end in constant_rows.rs (the model file holds none).
pub const ROW_REGISTER: u32 = 0; // registers 1 to 3
pub const ROW_CONSTANT: u32 = 3; // constant colours 0 to 3
pub const ROW_MATERIAL_COLOR: u32 = 7;
pub const ROW_AMBIENT_COLOR: u32 = 9;
pub const ROW_FOG: u32 = 11; // start, end, near, far
pub const ROW_FOG_COLOR: u32 = 12;
pub const ROW_ALPHA_REF: u32 = 13;
pub const ROW_OVERRIDE: u32 = 14; // the replacing forms' values
// The counted kinds: kind << 16 | index.
pub const ROW_SCALE: u32 = 1 << 16; // + coordinate: xy its scale, zw its map's size
pub const ROW_WARP: u32 = 2 << 16; // + two per warp matrix
pub const ROW_COORD: u32 = 3 << 16; // + three per coordinate

const CC: [&str; 16] = [
    "prev.rgb", "prev.aaa", "r0.rgb", "r0.aaa", "r1.rgb", "r1.aaa", "r2.rgb", "r2.aaa", "t.rgb", "t.aaa", "ras.rgb", "ras.aaa",
    "float3(1.0, 1.0, 1.0)", "float3(128.0, 128.0, 128.0) / 255.0", "k.rgb", "float3(0.0, 0.0, 0.0)",
];
const CA: [&str; 8] = ["prev.a", "r0.a", "r1.a", "r2.a", "t.a", "ras.a", "ka", "0.0"];
/// The fixed constant selections, as the combiner's 8-bit values on the 0-1 scale.
const FRACTION: [&str; 8] = ["1.0", "223.0 / 255.0", "191.0 / 255.0", "159.0 / 255.0", "128.0 / 255.0", "96.0 / 255.0", "64.0 / 255.0", "32.0 / 255.0"];
const FRACTION_VALUE: [f32; 8] = [1.0, 223.0 / 255.0, 191.0 / 255.0, 159.0 / 255.0, 128.0 / 255.0, 96.0 / 255.0, 64.0 / 255.0, 32.0 / 255.0];
const BIAS: [&str; 3] = ["", " + 128.0 / 255.0", " - 128.0 / 255.0"];
const SCALE: [&str; 4] = ["", " * 2.0", " * 4.0", " * 0.5"];
const DEST: [&str; 4] = ["prev", "r0", "r1", "r2"];
/// The alpha test's compares of the pixel's alpha (`A`) with a reference (`R`), in float (P-303: no rounding to 255 steps).
const COMPARE: [&str; 8] = ["false", "A < R", "A == R", "A <= R", "A > R", "A != R", "A >= R", "true"];
const RGBA: [char; 4] = ['r', 'g', 'b', 'a'];

/// Which program of a material. Everything else about it comes from the material.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub struct Form {
    /// 0 the material's stages. Otherwise a pass that replaces them: 1 texture 0 at alpha 1/4, 2 the channel colour at alpha
    /// A0, 3 the channel colour at alpha RASA - K(1 - A0), 4 the channel colour at alpha (A1 + (A0 - A1) RASA) / 2, 5 texture
    /// 0 halved with stage 0's own alpha.
    pub replace: u8,
    /// Coordinate 0 is the vertex's normal through the identity, normalized.
    pub normal_coord: bool,
    /// Lit at the pixel, plainly or enhanced by a view flag.
    pub lit: bool,
    /// NEBULA_FORM_PASS_*: an edit of the material made before its programs are written.
    pub pass: u8,
    /// Linear fog over a material cooked without any: the player's light list.
    pub fog_linear: bool,
}

pub const PASS_PLAYER_LIGHT: u8 = 1;
pub const PASS_REFLECTION_ALPHA: u8 = 2;
pub const PASS_PLAYER_OPACITY: u8 = 16;
pub const PASS_FLEXIBLE_COORDINATES: u8 = 32;

/// The material as a pass draws it. Light: the second colour channel unlit. Reflection: alpha from register 2 at stage 0.
/// Opacity: one stage, texture 0's colour, alpha from register 2, no channels, no alpha test. Flexible: the first three
/// coordinates are the first UV through their own matrices.
pub fn with_pass(source: &MaterialIr, pass: u8) -> MaterialIr {
    let mut m = source.clone();
    let off = ChannelIr { enable: 0, material_source: 0, ambient_source: 0, light_mask: 0, diffuse: 2, attenuation: 2 };
    let alpha_register2 = |s: &mut StageIr| {
        s.alpha_in = [3, 7, 7, 7];
        (s.alpha_op, s.alpha_bias, s.alpha_scale, s.alpha_clamp, s.alpha_out) = (0, 0, 0, 1, 0);
        (s.raster_swap, s.texture_swap) = (0, 0);
    };
    if pass & PASS_PLAYER_LIGHT != 0 {
        m.channels[2] = off;
    }
    if pass & PASS_PLAYER_OPACITY != 0 {
        // The pass's one stage: the material's first, or a stage of its own when it has none (P-310).
        if m.stages.is_empty() {
            m.stages.push(StageIr::default());
        }
        m.pixel_stage_count = 1;
        m.channel_count = 0;
        m.coords.truncate(1);
        (m.alpha_comp0, m.alpha_op, m.alpha_comp1) = (7, 0, 7);
        m.channels = [off; 4];
        m.warp_orders.clear();
        if let Some(s) = m.stages.first_mut() {
            alpha_register2(s);
            s.color_in = [8, 15, 15, 15];
            (s.color_op, s.color_bias, s.color_scale, s.color_clamp, s.color_out) = (0, 0, 0, 1, 0);
            (s.coord, s.map, s.channel) = (0, 0, 255);
            s.warp = [0; 9];
        }
    }
    if pass & PASS_REFLECTION_ALPHA != 0 {
        if let Some(s) = m.stages.first_mut() {
            alpha_register2(s);
        }
    }
    if pass & PASS_FLEXIBLE_COORDINATES != 0 {
        for c in m.coords.iter_mut().take(3) {
            *c = CoordIr { kind: 1, source: 4, matrix: 0 };
        }
    }
    m
}

/// The range a register can hold, in the 0-1 scale of the stages: colour and alpha, from the material's value and every
/// animation track that can write it.
#[derive(Clone, Copy, PartialEq, Debug)]
pub struct Range(pub f32, pub f32);

impl Range {
    const UNIT: Range = Range(0.0, 1.0);
    const UNKNOWN: Range = Range(-4.0, 4.0);
    fn one(v: f32) -> Range {
        Range(v, v)
    }
    fn add(self, o: Range) -> Range {
        Range(self.0 + o.0, self.1 + o.1)
    }
    fn sub(self, o: Range) -> Range {
        Range(self.0 - o.1, self.1 - o.0)
    }
    fn mul(self, o: Range) -> Range {
        let v = [self.0 * o.0, self.0 * o.1, self.1 * o.0, self.1 * o.1];
        Range(v.iter().copied().fold(f32::MAX, f32::min), v.iter().copied().fold(f32::MIN, f32::max))
    }
    fn hull(self, o: Range) -> Range {
        Range(self.0.min(o.0), self.1.max(o.1))
    }
    fn saturate(self) -> Range {
        Range(self.0.clamp(0.0, 1.0), self.1.clamp(0.0, 1.0))
    }
    /// Its low 8 bits are itself: floor(x * 255 / 256) is 0 over the whole range.
    fn stays(self) -> bool {
        self.0 >= 0.0 && self.1 < 256.0 / 255.0
    }
}

#[derive(Clone, Copy, Debug)]
pub struct Registers {
    pub color: [Range; 3],
    pub alpha: [Range; 3],
    /// The alpha test's references are the material's (a model's: Material.cpp fills them from its file); a layout's come
    /// from its own data.
    pub alpha_refs: bool,
}

impl Registers {
    pub fn of(m: &MaterialIr) -> Registers {
        let value = |r: usize, c: usize| Range::one(m.registers[r][c] as f32 / 255.0);
        let mut out = Registers { color: [Range::UNIT; 3], alpha: [Range::UNIT; 3], alpha_refs: true };
        for r in 0..3 {
            out.color[r] = value(r, 0).hull(value(r, 1)).hull(value(r, 2));
            out.alpha[r] = value(r, 3);
        }
        out
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug, PartialOrd, Ord)]
pub enum Input {
    Normal,
    Color0,
    Color1,
    /// A coordinate of the mesh, by its number.
    Coord(u8),
    Tangent,
    Binormal,
}

#[derive(Default, Clone)]
pub struct Text {
    pub vertex: String,
    pub pixel: String,
    /// What each constant row of the stage holds.
    pub vertex_rows: Vec<u32>,
    pub pixel_rows: Vec<u32>,
    /// The material's texture numbers, in the order the pixel stage reads them (TEX(n), SAMP(n): program.hlsli).
    pub textures: Vec<u8>,
    /// What each vertex attribute after position and matrix reads, in order: COLOR, NORMAL by name, UVn for coordinates.
    pub inputs: Vec<Input>,
    pub alpha_test: bool,
}

/// Rows of one stage, numbered by first use.
#[derive(Default)]
struct Rows(Vec<u32>);

impl Rows {
    fn at(&mut self, what: u32) -> String {
        let n = match self.0.iter().position(|&r| r == what) {
            Some(n) => n,
            None => {
                self.0.push(what);
                self.0.len() - 1
            }
        };
        format!("m[{n}]")
    }
    fn declare(&self, register: u32, name: &str) -> String {
        if self.0.is_empty() {
            return String::new();
        }
        format!("cbuffer {name} : register(b{register}) {{\n    float4 m[{}];\n}};\n", self.0.len())
    }
}

/// Numbers in first-use order.
#[derive(Default)]
struct Numbers(Vec<u8>);

impl Numbers {
    fn at(&mut self, what: u8) -> usize {
        match self.0.iter().position(|&r| r == what) {
            Some(n) => n,
            None => {
                self.0.push(what);
                self.0.len() - 1
            }
        }
    }
}

fn konst_color(rows: &mut Rows, sel: u8) -> Result<String> {
    if sel < 8 {
        let f = FRACTION[sel as usize];
        return Ok(format!("float3({f}, {f}, {f})"));
    }
    if (0x0C..=0x0F).contains(&sel) {
        return Ok(format!("{}.rgb", rows.at(ROW_CONSTANT + (sel - 0x0C) as u32)));
    }
    if (0x10..=0x1F).contains(&sel) {
        let comp = RGBA[((sel - 0x10) / 4) as usize];
        return Ok(format!("{}.{comp}{comp}{comp}", rows.at(ROW_CONSTANT + ((sel - 0x10) % 4) as u32)));
    }
    bail!("constant colour selection {sel}")
}

fn konst_alpha(rows: &mut Rows, sel: u8) -> Result<String> {
    if sel < 8 {
        return Ok(FRACTION[sel as usize].to_string());
    }
    if (0x10..=0x1F).contains(&sel) {
        return Ok(format!("{}.{}", rows.at(ROW_CONSTANT + ((sel - 0x10) % 4) as u32), RGBA[((sel - 0x10) / 4) as usize]));
    }
    bail!("constant alpha selection {sel}")
}

fn swizzle(table: &[u8; 4]) -> String {
    table.iter().map(|&c| RGBA[(c & 3) as usize]).collect()
}

fn register_of(name: &str) -> Option<usize> {
    DEST.iter().position(|r| *r == name.split('.').next().unwrap_or(name))
}

/// Where a coordinate's vector comes from.
#[derive(Clone, Copy, PartialEq, Eq)]
enum From {
    ObjectPosition,
    ObjectNormal,
    EyePosition,
    EyeNormal,
    WorldPosition,
    WorldNormal,
    Tangent,
    Binormal,
    Uv(u8),
    Color,
}

/// What a form's program does, for FORM (nebula_model.h NebulaModelFormEntry, R3.9): its alpha test as one compare with
/// a float cutoff where it is one; the slot of the map the first stage reads as its colour; the constant row a stage adds
/// as its colour (a glow); each coordinate's source and kind.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Description {
    pub alpha_mode: u8,
    pub alpha_cutoff: f32,
    pub base_slot: u8,
    pub glow: Option<u32>,
    pub coord_from: [u8; 8],
    pub coord_kind: [u8; 8],
}

/// NEBULA_FORM_ALPHA_*.
pub const ALPHA_NONE: u8 = 0;
pub const ALPHA_GREATER: u8 = 1;
pub const ALPHA_GEQUAL: u8 = 2;
pub const ALPHA_LESS: u8 = 3;
pub const ALPHA_LEQUAL: u8 = 4;
pub const ALPHA_PROGRAM: u8 = 5;
/// NEBULA_FORM_COORD_KIND_*.
pub const COORD_KIND_UV: u8 = 1;
pub const COORD_KIND_ENVIRONMENT: u8 = 2;
pub const COORD_KIND_PROJECTION: u8 = 3;
pub const COORD_KIND_PLANAR: u8 = 4;
pub const COORD_KIND_COLOR: u8 = 5;

/// A test of two compares (`op` GX's and, or, xor, xnor) that is one compare of alpha: alpha is 8 bits where the GPU
/// tests it, so trying every value finds where the test holds; a run from a step up is GEQUAL that step, a run down to one
/// LEQUAL, every value none. None: a band, an equality, a gap, a test that never draws (the program tests).
fn one_step(comp0: u8, op: u8, comp1: u8, refs: [u8; 2]) -> Option<(u8, f32)> {
    let compare = |comp: u8, a: u8, r: u8| match comp {
        0 => false,
        1 => a < r,
        2 => a == r,
        3 => a <= r,
        4 => a > r,
        5 => a != r,
        6 => a >= r,
        _ => true,
    };
    let holds = |a: u8| {
        let (x, y) = (compare(comp0, a, refs[0]), compare(comp1, a, refs[1]));
        match op {
            0 => x && y,
            1 => x || y,
            2 => x != y,
            _ => x == y,
        }
    };
    let first = (0..=255u8).find(|&a| holds(a))?;
    let last = (0..=255u8).rev().find(|&a| holds(a))?;
    if !(first..=last).all(holds) {
        return None;
    }
    match (first, last) {
        (0, 255) => Some((ALPHA_NONE, 0.0)),
        (_, 255) => Some((ALPHA_GEQUAL, f32::from(first) / 255.0)),
        (0, _) => Some((ALPHA_LEQUAL, f32::from(last) / 255.0)),
        _ => None,
    }
}

pub fn describe(source: &MaterialIr, form: Form) -> Result<Description> {
    let m = &with_pass(source, form.pass);
    let (comp0, op, comp1) = (m.alpha_comp0, m.alpha_op & 3, m.alpha_comp1);
    // The references the program reads (constant_rows ROW_ALPHA_REF): 0 under the player's opacity pass.
    let refs = if form.pass & PASS_PLAYER_OPACITY != 0 { [0.0, 0.0] } else { [f32::from(m.alpha_ref0) / 255.0, f32::from(m.alpha_ref1) / 255.0] };
    let one = match (op, comp0, comp1) {
        (0, _, 7) => Some((comp0, refs[0])),
        (0, 7, _) => Some((comp1, refs[1])),
        (1, _, 0) => Some((comp0, refs[0])),
        (1, 0, _) => Some((comp1, refs[1])),
        _ => None,
    };
    let untested = (comp0 == 7 && comp1 == 7) || (op == 1 && (comp0 == 7 || comp1 == 7));
    let (alpha_mode, alpha_cutoff) = match one {
        _ if untested => (ALPHA_NONE, 0.0),
        Some((7, _)) => (ALPHA_NONE, 0.0),
        Some((4, r)) => (ALPHA_GREATER, r),
        Some((6, r)) => (ALPHA_GEQUAL, r),
        Some((1, r)) => (ALPHA_LESS, r),
        Some((3, r)) => (ALPHA_LEQUAL, r),
        // Two compares that are one (the same twice, one that every alpha passes or none does): that one.
        _ => {
            let byte_refs = if form.pass & PASS_PLAYER_OPACITY != 0 { [0, 0] } else { [m.alpha_ref0, m.alpha_ref1] };
            one_step(comp0, op, comp1, byte_refs).unwrap_or((ALPHA_PROGRAM, 0.0))
        }
    };
    let stages = &m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())];
    let base_slot = if form.replace != 0 {
        0xFF
    } else {
        stages.iter().find(|s| s.map != 0xFF && s.color_in.contains(&8)).map_or(0xFF, |s| s.map)
    };
    let glow = if form.replace != 0 {
        None
    } else {
        stages.iter().find(|s| s.color_in[3] == 14 && (0x0C..=0x1F).contains(&s.color_constant)).map(|s| {
            let n = if s.color_constant < 0x10 { s.color_constant - 0x0C } else { (s.color_constant - 0x10) % 4 };
            ROW_CONSTANT + u32::from(n)
        })
    };
    let (mut coord_from, mut coord_kind) = ([0u8; 8], [0u8; 8]);
    for (c, coord) in m.coords.iter().enumerate().take(8) {
        let (from, kind) = if form.normal_coord && c == 0 {
            (2, COORD_KIND_ENVIRONMENT)
        } else {
            match coord_source(m, coord) {
                Ok(From::Uv(n)) => (16 + n, if is_projective(coord) { COORD_KIND_PROJECTION } else { COORD_KIND_UV }),
                Ok(From::Color) => (9, COORD_KIND_COLOR),
                Ok(From::Tangent) => (7, COORD_KIND_PLANAR),
                Ok(From::Binormal) => (8, COORD_KIND_PLANAR),
                Ok(normal @ (From::ObjectNormal | From::WorldNormal | From::EyeNormal)) => {
                    let kind = if is_projective(coord) { COORD_KIND_PROJECTION } else { COORD_KIND_ENVIRONMENT };
                    (match normal { From::ObjectNormal => 2, From::WorldNormal => 4, _ => 6 }, kind)
                }
                Ok(position) => (
                    match position { From::ObjectPosition => 1, From::WorldPosition => 3, _ => 5 },
                    if is_projective(coord) { COORD_KIND_PROJECTION } else { COORD_KIND_PLANAR },
                ),
                // A kind no program draws (emboss): named as none, as generate refuses it where a stage reads it.
                Err(_) => (0, 0),
            }
        };
        coord_from[c] = from;
        coord_kind[c] = kind;
    }
    Ok(Description { alpha_mode, alpha_cutoff, base_slot, glow, coord_from, coord_kind })
}

/// Modes whose matrix today carries the inverse view read world space instead; the game leaves that factor out.
pub fn world_mode(mode: u8) -> bool {
    matches!(mode, 2 | 5 | 8 | 10 | 11)
}

fn coord_source(m: &MaterialIr, c: &CoordIr) -> Result<From> {
    if (2..=9).contains(&c.kind) {
        bail!("coordinate kind {} (emboss)", c.kind);
    }
    if c.kind == 10 {
        return Ok(From::Color);
    }
    let mode = if c.matrix != NONE {
        let slot = c.matrix;
        m.matrices.iter().find(|x| u32::from(x.slot) == slot).map_or(0, |x| x.info & 0x3f)
    } else {
        0
    };
    Ok(match c.source {
        0 if mode == 0 => From::ObjectPosition,
        1 if mode == 0 => From::ObjectNormal,
        0 if world_mode(mode) || m.on_billboard => From::WorldPosition,
        1 if world_mode(mode) || m.on_billboard => From::WorldNormal,
        0 => From::EyePosition,
        1 => From::EyeNormal,
        2 => From::Tangent,
        3 => From::Binormal,
        4..=19 => From::Uv(c.source - 4),
        32 | 33 => From::Color,
        n => bail!("coordinate source {n}"),
    })
}

/// A projection: a three-row coordinate, divided per pixel (P-304). Its third row is the game's: a texture projected on the
/// scene from a position, a highlight sprite projected from a normal; a two-row coordinate is never divided.
fn is_projective(c: &CoordIr) -> bool {
    c.kind == 0
}

struct Pixel<'a> {
    m: &'a MaterialIr,
    form: Form,
    rows: Rows,
    maps: Numbers,
    coords: Numbers,
    lines: Vec<String>,
    /// For each coordinate: read as texels by a warp; the maps it is sampled from.
    texels: BTreeSet<u8>,
    sampled: Vec<(u8, u8)>,
    color_read: [bool; 2],
    env_coords: BTreeSet<u8>,
    /// The coordinates whose every map is a painted highlight sprite (HIGHLIGHT_FETCH in a lit form).
    sprite_coords: BTreeSet<u8>,
    /// A glTF material's light (MaterialIr pbr; pbr_lines): its lines, and the stage they go before (its glow), or
    /// None: after the last.
    pbr_lines: Vec<String>,
    pbr_before: Option<usize>,
}

impl Pixel<'_> {
    fn uses_tex(s: &StageIr) -> bool {
        s.map != 0xFF && (s.color_in.contains(&8) || s.color_in.contains(&9) || s.alpha_in.contains(&4))
    }
    fn uses_warp(s: &StageIr) -> bool {
        s.warp.iter().any(|&b| b != 0)
    }
    fn stages(&self) -> &[StageIr] {
        &self.m.stages[..self.m.pixel_stage_count as usize]
    }
    fn warp_used(&self) -> bool {
        !self.m.warp_orders.is_empty() && self.stages().iter().any(Self::uses_warp)
    }
    /// Which coordinates are sampled from which maps and read as texels: a coordinate's scale over the size of the one map
    /// it samples cancels.
    fn survey(&mut self) {
        let warp = self.warp_used();
        let (replace, stages) = (self.form.replace, self.stages().to_vec());
        if replace == 1 || replace == 5 {
            self.sampled.push((0, 0));
            return;
        }
        if replace != 0 {
            return;
        }
        let mut warp_stages = BTreeSet::new();
        for s in &stages {
            if Self::uses_tex(s) {
                if warp && Self::uses_warp(s) {
                    self.texels.insert(s.coord);
                    warp_stages.insert(s.warp[0]);
                } else {
                    self.sampled.push((s.coord, s.map));
                }
            }
        }
        for n in warp_stages {
            if let Some(order) = self.m.warp_orders.get(n as usize) {
                self.sampled.push((order[0], order[1]));
            }
        }
        if let Some((slot, _)) = self.m.normal_map.filter(|_| self.form.lit) {
            self.sampled.push((slot, slot));
        }
        if self.form.lit {
            for slot in super::model_write::pbr_slots(self.m) {
                self.sampled.push((slot, slot));
            }
        }
    }
    fn plain_coord(&self, c: u8) -> bool {
        if self.texels.contains(&c) {
            return false;
        }
        let maps: BTreeSet<u8> = self.sampled.iter().filter(|x| x.0 == c).map(|x| x.1).collect();
        maps.len() == 1
    }
    fn projective(&self, c: u8) -> bool {
        if self.form.normal_coord && c == 0 {
            return false;
        }
        self.m.coords.get(c as usize).is_some_and(is_projective)
    }
    fn coord_value(&mut self, c: u8) -> String {
        let n = self.coords.at(c);
        if self.projective(c) {
            format!("(i.uv{n}.xy / i.uv{n}.z)")
        } else {
            format!("i.uv{n}")
        }
    }
    /// The coordinate with which a texture is sampled, without a warp.
    fn sample_coord(&mut self, c: u8, map: u8, divide: Option<(u32, u32)>) -> String {
        let value = self.coord_value(c);
        // A warp map's scale down; none at 1 by 1 (P-303: no constant left unfolded).
        let part = divide.filter(|&d| d != (1, 1)).map_or(String::new(), |(s, t)| format!(" / float2({s}.0, {t}.0)"));
        if self.plain_coord(c) {
            return format!("{value}{part}");
        }
        let scale = self.rows.at(ROW_SCALE + c as u32);
        let size = self.rows.at(ROW_SCALE + map as u32);
        format!("({value} * {scale}.xy){part} / {size}.zw")
    }
    fn sample(&mut self, map: u8, coord: &str) -> String {
        let n = self.maps.at(map);
        format!("TEX({n}).Sample(SAMP({n}), {coord})")
    }
    fn raster(&mut self, channel: u8) -> Result<&'static str> {
        Ok(match channel {
            4 => {
                self.color_read[0] = true;
                "i.color"
            }
            5 => {
                self.color_read[1] = true;
                "i.color1"
            }
            7 | 8 => bail!("bump alpha raster"),
            _ => "float4(0.0, 0.0, 0.0, 0.0)",
        })
    }
}

/// A stage's input as it is, in float (P-303: a register is not wrapped to its low 8 bits); what it can hold.
fn operand(name: &str, state: &[[Range; 2]; 4], k_range: Range) -> (String, Range) {
    let base = name.split('.').next().unwrap_or(name);
    let field = name.split('.').nth(1).unwrap_or("");
    if let Some(reg) = register_of(name) {
        let range = if field.starts_with('a') { state[reg][1] } else { state[reg][0] };
        if range.stays() {
            return (name.to_string(), range);
        }
        return (format!("low8({name})"), Range(0.0, 256.0 / 255.0));
    }
    let range = match base {
        "t" | "ras" => Range::UNIT,
        "k" | "ka" => k_range,
        _ if name.starts_with("float3(1.0") || name == "1.0" => Range::one(1.0),
        _ if name.starts_with("float3(128.0") => Range::one(128.0 / 255.0),
        _ => Range::one(0.0),
    };
    (name.to_string(), range)
}

fn direct(name: &str, state: &[[Range; 2]; 4], k_range: Range) -> Range {
    if let Some(reg) = register_of(name) {
        let field = name.split('.').nth(1).unwrap_or("");
        return if field.starts_with('a') { state[reg][1] } else { state[reg][0] };
    }
    operand(name, state, k_range).1
}

/// A stage's sum `d + lerp(a, b, c)` (or `d - lerp(...)`), its bias and scale, written without the terms that fold exactly
/// (P-303: no lerp of zeros, no zero added): lerp(a, b, 0) and lerp(a, a, c) are a, lerp(0, b, c) is b * c (b where c is
/// one, c where b is one), and d + 0 is d. Each fold is the same number lerp gives (a + c * (b - a)), so no picture moves.
/// `zero` is the result's zero: "0.0" or "float3(0.0, 0.0, 0.0)".
fn combine_text(d: &str, minus: bool, a: &str, b: &str, c: &str, bias: &str, scale: &str, zero: &str) -> String {
    let is_zero = |x: &str| x == "0.0" || x == "float3(0.0, 0.0, 0.0)";
    let is_one = |x: &str| x == "1.0" || x == "float3(1.0, 1.0, 1.0)";
    let mix = if is_zero(c) || a == b {
        (!is_zero(a)).then(|| a.to_string())
    } else if is_zero(a) {
        if is_zero(b) {
            None
        } else if is_one(c) {
            Some(b.to_string())
        } else if is_one(b) {
            Some(c.to_string())
        } else {
            Some(format!("{b} * {c}"))
        }
    } else {
        Some(format!("lerp({a}, {b}, {c})"))
    };
    let sum = match (mix, is_zero(d)) {
        (None, true) => zero.to_string(),
        (None, false) => d.to_string(),
        (Some(m), true) if minus => format!("-({m})"),
        (Some(m), true) => m,
        (Some(m), false) => format!("{d} {} {m}", if minus { "-" } else { "+" }),
    };
    if bias.is_empty() && scale.is_empty() {
        format!("({sum})")
    } else {
        format!("({sum}{bias}){scale}")
    }
}

fn combine_range(d: Range, sign: i32, a: Range, b: Range, c: Range, bias: u8, scale: u8) -> Range {
    let mix = a.mul(Range::one(1.0).sub(c)).add(b.mul(c));
    let mut v = if sign < 0 { d.sub(mix) } else { d.add(mix) };
    v = match bias % 3 {
        1 => v.add(Range::one(128.0 / 255.0)),
        2 => v.sub(Range::one(128.0 / 255.0)),
        _ => v,
    };
    match scale & 3 {
        1 => v.mul(Range::one(2.0)),
        2 => v.mul(Range::one(4.0)),
        3 => v.mul(Range::one(0.5)),
        _ => v,
    }
}

fn alpha_stage(s: &StageIr, state: &[[Range; 2]; 4], k_range: Range) -> Result<(String, Range)> {
    let names = [CA[s.alpha_in[0] as usize & 7], CA[s.alpha_in[1] as usize & 7], CA[s.alpha_in[2] as usize & 7], CA[s.alpha_in[3] as usize & 7]];
    let (a, ra) = operand(names[0], state, k_range);
    let (b, rb) = operand(names[1], state, k_range);
    let (c, rc) = operand(names[2], state, k_range);
    let d = names[3];
    let rd = direct(d, state, k_range);
    let op = s.alpha_op;
    let (expr, range) = if op <= 1 {
        (
            combine_text(d, op == 1, &a, &b, &c, BIAS[s.alpha_bias as usize % 3], SCALE[s.alpha_scale as usize & 3], "0.0"),
            combine_range(rd, if op == 1 { -1 } else { 1 }, ra, rb, rc, s.alpha_bias, s.alpha_scale),
        )
    } else if op == 14 || op == 15 {
        let cmp = if op == 14 { ">" } else { "==" };
        (format!("{d} + ({a} {cmp} {b} ? {c} : 0.0)"), Range::UNKNOWN)
    } else {
        bail!("alpha compare op {op} on colour channels");
    };
    Ok(if s.alpha_clamp != 0 { (format!("saturate({expr})"), range.saturate()) } else { (expr, range) })
}

fn color_stage(s: &StageIr, state: &[[Range; 2]; 4], k_range: Range) -> Result<(String, Range)> {
    let names = [CC[s.color_in[0] as usize & 15], CC[s.color_in[1] as usize & 15], CC[s.color_in[2] as usize & 15], CC[s.color_in[3] as usize & 15]];
    let (a, ra) = operand(names[0], state, k_range);
    let (b, rb) = operand(names[1], state, k_range);
    let (c, rc) = operand(names[2], state, k_range);
    let d = names[3];
    let rd = direct(d, state, k_range);
    let op = s.color_op;
    let (expr, range) = if op <= 1 {
        (
            combine_text(d, op == 1, &a, &b, &c, BIAS[s.color_bias as usize % 3], SCALE[s.color_scale as usize & 3], "float3(0.0, 0.0, 0.0)"),
            combine_range(rd, if op == 1 { -1 } else { 1 }, ra, rb, rc, s.color_bias, s.color_scale),
        )
    } else if op == 14 || op == 15 {
        let cmp = if op == 14 { ">" } else { "==" };
        (format!("{d} + float3({a} {cmp} {b}) * {c}"), Range::UNKNOWN)
    } else {
        // One, two or three channels compared as one number, the last channel first (red, green then red, blue then
        // green then red), in float: not rebuilt from 8-bit steps (P-303).
        let channels: &[char] = match op & !1 {
            8 => &['r'],
            10 => &['g', 'r'],
            12 => &['b', 'g', 'r'],
            _ => bail!("colour op {op}"),
        };
        let test = if op % 2 == 0 { channel_greater(&format!("({a})"), &format!("({b})"), channels) } else { channel_equal(&format!("({a})"), &format!("({b})"), channels) };
        (format!("{d} + ({test} ? {c} : float3(0.0, 0.0, 0.0))"), Range::UNKNOWN)
    };
    Ok(if s.color_clamp != 0 { (format!("saturate({expr})"), range.saturate()) } else { (expr, range) })
}

/// a greater than b, read as one number whose first channel is the most significant.
fn channel_greater(a: &str, b: &str, channels: &[char]) -> String {
    let (c, rest) = (channels[0], &channels[1..]);
    if rest.is_empty() {
        return format!("{a}.{c} > {b}.{c}");
    }
    format!("({a}.{c} > {b}.{c} || ({a}.{c} == {b}.{c} && {}))", channel_greater(a, b, rest))
}

fn channel_equal(a: &str, b: &str, channels: &[char]) -> String {
    let fields: String = channels.iter().rev().collect();
    if channels.len() == 1 {
        format!("{a}.{fields} == {b}.{fields}")
    } else {
        format!("all({a}.{fields} == {b}.{fields})")
    }
}

fn constant_range(sel: u8) -> Range {
    if (sel as usize) < FRACTION_VALUE.len() {
        Range::one(FRACTION_VALUE[sel as usize])
    } else {
        Range::UNIT
    }
}

/// The varying a perspective fog reads its distance from: the lit forms' eye-space position, else the fog's own
/// (`fog_eye`, written by the vertex stage when `fog_reads_eye`).
fn fog_eye(form: Form) -> &'static str {
    if form.lit {
        "i.lit_eye"
    } else {
        "i.fog_eye"
    }
}

/// Whether a fog type measures its distance from the eye (a perspective type, 2-7): the vertex stage hands the pixel
/// its eye-space position.
fn fog_reads_eye(fog_type: u8) -> bool {
    fog_type != 0 && fog_type & 8 == 0
}

/// The fog over the stages' colour. A perspective type's distance is the eye-space position's length (radial), not its
/// depth along the view: the same distance at every place on the screen, so a wide or ultrawide picture's sides fog as
/// its middle does and turning the camera never moves the fog across the scenery. The fog's start and end are the
/// game's (along the view at the middle, where both measures agree). An orthographic type (10-15) reads the depth
/// between its near and far as the console's depth runs, near 0 to far 1: the host's depth is reversed (1 at the near
/// plane, frame_pass.h viewport_pixels), so the console's is 1 - z.
fn fog_lines(fog_type: u8, rows: &mut Rows, eye: &str) -> Vec<String> {
    if fog_type == 0 {
        return Vec::new();
    }
    let fog = rows.at(ROW_FOG);
    let color = rows.at(ROW_FOG_COLOR);
    let ze = if fog_type & 8 != 0 { format!("lerp({fog}.z, {fog}.w, 1.0 - i.pos.z)") } else { format!("length({eye})") };
    let amount = format!("fog_amount({ze}, {fog}.x, {fog}.y)");
    let curved = match fog_type & 7 {
        4 => format!("fog_exp({amount})"),
        5 => format!("fog_exp2({amount})"),
        6 => format!("fog_rev_exp({amount})"),
        7 => format!("fog_rev_exp2({amount})"),
        _ => amount,
    };
    // program.hlsli program_fog_curve: the colour fogged by its amount.
    vec![format!("    prev.rgb = program_fog_curve(prev.rgb, {color}.rgb, {curved});")]
}

fn replace_lines(p: &mut Pixel, fog_type: u8) -> Result<()> {
    let stages = p.stages().to_vec();
    let mode = p.form.replace;
    let first = stages.first().copied();
    let k0 = match &first {
        Some(s) => konst_alpha(&mut p.rows, s.alpha_constant)?,
        None => "1.0".to_string(),
    };
    let ovr = p.rows.at(ROW_OVERRIDE);
    let texture0 = if p.m.coords.is_empty() {
        "float4(0.0, 0.0, 0.0, 0.0)".to_string()
    } else {
        let coord = p.sample_coord(0, 0, None);
        p.sample(0, &coord)
    };
    p.lines.push("    float4 prev;".into());
    let mut tested = "prev.a".to_string();
    match mode {
        1 => {
            p.lines.push(format!("    const float4 t = {texture0};"));
            p.lines.push("    prev = float4(t.rgb, 0.25);".into());
        }
        2 | 3 | 4 => {
            p.color_read[0] = true;
            p.lines.push("    const float4 ras = i.color;".into());
            p.lines.push(match mode {
                2 => format!("    prev = float4(ras.rgb, {ovr}.y);"),
                3 => format!("    prev = float4(ras.rgb, saturate(ras.a - {k0} * (1.0 - {ovr}.y)));"),
                _ => format!("    prev = float4(ras.rgb, saturate(lerp({ovr}.z, {ovr}.y, ras.a) * 0.5));"),
            });
        }
        5 => {
            // Stage 0's alpha with no channel: its operands as the material names them.
            p.lines.push(format!("    const float4 t = {texture0};"));
            p.lines.push("    const float4 ras = float4(0.0, 0.0, 0.0, 0.0);".into());
            p.lines.push(format!("    const float ka = {k0};"));
            let a0 = match &first {
                Some(s) => {
                    let mut state = [[Range::UNKNOWN; 2]; 4];
                    state[0] = [Range::one(1.0); 2];
                    for reg in 1..4 {
                        let name = DEST[reg];
                        let row = p.rows.at(ROW_REGISTER + reg as u32 - 1);
                        if s.alpha_in.iter().any(|&x| x as usize == reg) {
                            p.lines.push(format!("    const float4 {name} = {row};"));
                        }
                    }
                    if s.alpha_in.contains(&0) {
                        p.lines.push("    const float4 prev_in = float4(1.0, 1.0, 1.0, 1.0);".into());
                    }
                    alpha_stage(s, &state, Range::UNIT)?.0.replace("prev.a", "prev_in.a")
                }
                None => "1.0".to_string(),
            };
            p.lines.push(format!("    const float a0 = {a0};"));
            p.lines.push(format!("    prev = float4(saturate(t.rgb * 0.5), {ovr}.y > 0.0 ? {ovr}.y : a0);"));
            tested = "(a0 >= 0.0 ? a0 : prev.a)".to_string();
        }
        _ => bail!("replacing form {mode}"),
    }
    p.lines.push(format!("    if (round({tested} * 255.0) <= {ovr}.w) {{"));
    p.lines.push("        discard;".into());
    p.lines.push("    }".into());
    let fog = fog_lines(fog_type, &mut p.rows, fog_eye(p.form));
    p.lines.extend(fog);
    Ok(())
}

fn stage_lines(p: &mut Pixel, registers: &Registers) -> Result<bool> {
    let stages = p.stages().to_vec();
    let warp_used = p.warp_used();
    let reads_before_write = |reg: usize| -> bool {
        let (mut color_written, mut alpha_written) = (false, false);
        for s in &stages {
            let reads_color = s.color_in.iter().any(|&x| (x as usize) / 2 == reg && x < 8 && x & 1 == 0);
            let reads_alpha_in_color = s.color_in.iter().any(|&x| (x as usize) / 2 == reg && x < 8 && x & 1 == 1);
            let reads_alpha = s.alpha_in.iter().any(|&x| x as usize == reg);
            if (reads_color && !color_written) || ((reads_alpha_in_color || reads_alpha) && !alpha_written) {
                return true;
            }
            color_written |= s.color_out as usize & 3 == reg;
            alpha_written |= s.alpha_out as usize & 3 == reg;
        }
        false
    };
    let last = stages.last().copied();
    let mentioned = |reg: usize| -> bool {
        stages.iter().any(|s| {
            s.color_in.iter().any(|&x| (x as usize) / 2 == reg && x < 8)
                || s.alpha_in.iter().any(|&x| x as usize == reg)
                || s.color_out as usize & 3 == reg
                || s.alpha_out as usize & 3 == reg
        })
    };
    let mut state = [[Range::UNKNOWN; 2]; 4];
    state[0] = [Range::one(1.0); 2];
    p.lines.push("    float4 prev = float4(1.0, 1.0, 1.0, 1.0);".into());
    for reg in 1..4 {
        state[reg] = [registers.color[reg - 1], registers.alpha[reg - 1]];
        if mentioned(reg) {
            if reads_before_write(reg) {
                let row = p.rows.at(ROW_REGISTER + reg as u32 - 1);
                p.lines.push(format!("    float4 {} = {row};", DEST[reg]));
            } else {
                p.lines.push(format!("    float4 {} = float4(0.0, 0.0, 0.0, 0.0);", DEST[reg]));
            }
        }
    }
    let mut warp_stages = BTreeSet::new();
    if warp_used {
        for s in &stages {
            if Pixel::uses_tex(s) && Pixel::uses_warp(s) {
                warp_stages.insert(s.warp[0]);
            }
        }
        for &n in &warp_stages {
            let Some(order) = p.m.warp_orders.get(n as usize).copied() else {
                bail!("a stage warps from order {n}, past the material's");
            };
            let (coord, imap, scale_s, scale_t) = (order[0], order[1], order[2], order[3]);
            let c = p.sample_coord(coord, imap, Some((1u32 << scale_s, 1u32 << scale_t)));
            let sampled = p.sample(imap, &c);
            // The warp map's three offsets on the 0-255 scale, in float (P-304: not rounded to 8-bit integers).
            p.lines.push(format!("    const float3 warp{n} = {sampled}.abg * 255.0;"));
        }
    }
    for (number, s) in stages.iter().enumerate() {
        if p.pbr_before == Some(number) {
            // A glTF material's light, before its glow (MaterialIr pbr): prev is its base colour, then lit, in 0 to 1.
            let lines = std::mem::take(&mut p.pbr_lines);
            p.lines.extend(lines);
            state[0][0] = Range::UNIT;
        }
        p.lines.push("    {".into());
        let reads_t = s.color_in.contains(&8) || s.color_in.contains(&9) || s.alpha_in.contains(&4);
        if Pixel::uses_tex(s) && reads_t {
            let (c, map) = (s.coord, s.map);
            let mut coord = String::new();
            if warp_used && Pixel::uses_warp(s) {
                // The warp in UV units, in float (P-304): the map's offsets less their bias, through the warp's matrix
                // rows over the sampled map's size, added once to the coordinate. The console's other forms (offsets
                // of 3 to 5 bits for bump maps, a wrapped coordinate, a warp added to the previous stage's) are drawn
                // by no material of the game and are refused by name.
                let w = &s.warp;
                let (ind_stage, fmt, bias, matrix, wrap_s, wrap_t, add_prev, ind_alpha) = (w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[8]);
                if ind_alpha != 0 {
                    bail!("bump alpha");
                }
                if fmt != 0 {
                    bail!("a warp of {}-bit offsets (a bump map)", [8, 5, 4, 3][fmt as usize & 3]);
                }
                if wrap_s != 0 || wrap_t != 0 {
                    bail!("a warp over a wrapped coordinate");
                }
                if add_prev != 0 {
                    bail!("a warp added to the previous stage's coordinate");
                }
                let base = p.sample_coord(c, map, None);
                let less = |k: u8| if bias & (1 << k) != 0 { "128.0" } else { "0.0" };
                p.lines.push(format!("        const float3 sv = warp{ind_stage} - float3({}, {}, {});", less(0), less(1), less(2)));
                let size = p.rows.at(ROW_SCALE + map as u32);
                let off = match matrix {
                    1..=3 => {
                        let m = matrix as u32 - 1;
                        let r0 = p.rows.at(ROW_WARP + 2 * m);
                        let r1 = p.rows.at(ROW_WARP + 2 * m + 1);
                        format!("float2(dot({r0}.xyz, sv), dot({r1}.xyz, sv)) / {size}.zw")
                    }
                    5..=7 => "base * (sv.x / 256.0)".to_string(),
                    9..=11 => "base * (sv.y / 256.0)".to_string(),
                    _ => "float2(0.0, 0.0)".to_string(),
                };
                p.lines.push(format!("        const float2 base = {base};"));
                p.lines.push(format!("        const float2 warped = base + {off};"));
                coord = "warped".to_string();
            }
            if coord.is_empty() {
                coord = p.sample_coord(c, map, None);
            }
            let sampled = p.sample(map, &coord);
            let sampled = format!("{sampled}.{}", swizzle(&p.m.swaps[s.texture_swap as usize & 3]));
            let wrapped = if p.form.lit && p.env_coords.contains(&c) { format!("enh_env({sampled})") } else { sampled };
            // A painted highlight sprite: not drawn under the relight in a lit form; the sun's highlight stands for it.
            let wrapped = if p.form.lit && p.sprite_coords.contains(&c) { format!("HIGHLIGHT_FETCH({wrapped})") } else { wrapped };
            p.lines.push(format!("        const float4 t = {wrapped};"));
        } else if reads_t {
            p.lines.push("        const float4 t = float4(0.0, 0.0, 0.0, 0.0);".into());
        }
        if s.color_in.contains(&10) || s.color_in.contains(&11) || s.alpha_in.contains(&5) {
            let raster = p.raster(s.channel)?;
            let swap = swizzle(&p.m.swaps[s.raster_swap as usize & 3]);
            p.lines.push(format!("        const float4 ras = {raster}.{swap};"));
        }
        let mut k_color = Range::UNIT;
        if s.color_in.contains(&14) {
            let value = konst_color(&mut p.rows, s.color_constant)?;
            p.lines.push(format!("        const float3 k = {value};"));
            k_color = constant_range(s.color_constant);
        }
        let mut k_alpha = Range::UNIT;
        if s.alpha_in.contains(&6) {
            let value = konst_alpha(&mut p.rows, s.alpha_constant)?;
            p.lines.push(format!("        const float ka = {value};"));
            k_alpha = constant_range(s.alpha_constant);
        }
        let (color, color_range) = color_stage(s, &state, k_color)?;
        let (alpha, alpha_range) = alpha_stage(s, &state, k_alpha)?;
        p.lines.push(format!("        const float3 rc = {color};"));
        p.lines.push(format!("        const float ra = {alpha};"));
        p.lines.push(format!("        {}.rgb = rc;", DEST[s.color_out as usize & 3]));
        p.lines.push(format!("        {}.a = ra;", DEST[s.alpha_out as usize & 3]));
        p.lines.push(format!("        NATIVE_STAGE({number}, float4(rc, ra))"));
        p.lines.push("    }".into());
        state[s.color_out as usize & 3][0] = color_range;
        state[s.alpha_out as usize & 3][1] = alpha_range;
    }
    // What prev.a can be, on the 0-255 scale of the material's references: the last stage's alpha where its range is
    // known to stay in 0 to 1; else unknown, and no test is left out.
    let mut tested_range = None;
    match last {
        Some(s) => {
            let (c, a) = (s.color_out as usize & 3, s.alpha_out as usize & 3);
            let value = format!("float4({}.rgb, {}.a)", DEST[c], DEST[a]);
            if state[c][0].stays() && state[a][1].stays() {
                p.lines.push(format!("    prev = {value};"));
            } else {
                p.lines.push(format!("    prev = low8({value});"));
            }
            let range = if state[a][1].stays() { state[a][1] } else { Range(0.0, 256.0 / 255.0) };
            if range.0 >= 0.0 && range.1 <= 1.0 {
                tested_range = Some(((range.0 * 255.0).floor() as u32, (range.1 * 255.0).ceil() as u32));
            }
        }
        None => tested_range = Some((255, 255)),
    }
    // A glTF material's light after its last stage, when no glow follows it (MaterialIr pbr).
    let lines = std::mem::take(&mut p.pbr_lines);
    p.lines.extend(lines);
    let always = registers.alpha_refs && tested_range.is_some_and(|range| alpha_test_passes(p.m, range));
    Ok(alpha_test_lines(p, always))
}

/// The material's alpha test on prev (its two comparisons and their logic), when it has one: whether it has.
/// always: its own references pass every value prev.a can take (stage_lines' ranges); false where prev.a is unknown.
fn alpha_test_lines(p: &mut Pixel, always: bool) -> bool {
    let m = p.m;
    let (comp0, op, comp1) = (m.alpha_comp0, m.alpha_op, m.alpha_comp1);
    let mut tested = false;
    if !(comp0 == 7 && comp1 == 7) && !(op == 1 && (comp0 == 7 || comp1 == 7)) {
        tested = true;
        // A test its own references pass for every value prev.a can take discards nothing: the raster forms leave it
        // out (early depth stays on). The per-sample form keeps it (its presence marks a cutout), and so does the
        // material's alpha-test flag.
        if always {
            p.lines.push("#if NATIVE_SAMPLE".into());
        }
        let logic = ["&&", "||", "!=", "=="][op as usize & 3];
        let refs = p.rows.at(ROW_ALPHA_REF);
        let c0 = COMPARE[comp0 as usize & 7].replace('A', "prev.a").replace('R', &format!("{refs}.x"));
        let c1 = COMPARE[comp1 as usize & 7].replace('A', "prev.a").replace('R', &format!("{refs}.y"));
        p.lines.push(format!("    if (!(({c0}) {logic} ({c1}))) {{"));
        p.lines.push("        discard;".into());
        p.lines.push("    }".into());
        if always {
            p.lines.push("#endif".into());
        }
    }
    tested
}

/// A material's metal, roughness and occlusion before its light (MaterialIr pbr): the factors by their maps.
fn pbr_factor_lines(p: &mut Pixel, shade: &PbrShading, indent: &str) -> Vec<String> {
    let mut out = Vec::new();
    out.push(format!("{indent}float pbr_metal = {:?};", shade.metal.clamp(0.0, 1.0)));
    out.push(format!("{indent}float pbr_rough = {:?};", shade.roughness.clamp(0.0, 1.0)));
    out.push(format!("{indent}float pbr_ao = 1.0;"));
    if let Some(slot) = shade.metal_rough {
        let coord = p.sample_coord(slot, slot, None);
        let texel = p.sample(slot, &coord);
        out.push(format!("{indent}const float4 pbr_mr = {texel};"));
        out.push(format!("{indent}pbr_metal *= pbr_mr.b;"));
        out.push(format!("{indent}pbr_rough *= pbr_mr.g;"));
    }
    if let Some((slot, strength)) = shade.occlusion {
        let coord = p.sample_coord(slot, slot, None);
        let texel = p.sample(slot, &coord);
        out.push(format!("{indent}pbr_ao = 1.0 + {:?} * ({texel}.r - 1.0);", strength.clamp(0.0, 1.0)));
    }
    out
}

/// A hand-written surface shader's file-scope text (MaterialIr surface; materials.md section 3.4): SurfaceIn with what
/// it reads, Surface, its parameters as globals of their names, a function per texture, then its code under its own
/// file's lines.
fn surface_globals(p: &mut Pixel, sf: &SurfaceIr) -> String {
    use super::surface_shader::{READ_NORMAL, READ_TIME, READ_VIEW, READ_WORLD};
    let mut out = String::from("struct SurfaceIn {\n    float2 uv0;\n    float2 uv1;\n    float4 color;\n");
    for (bit, field) in [(READ_NORMAL, "float3 normal"), (READ_WORLD, "float3 world_position"), (READ_VIEW, "float3 view"), (READ_TIME, "float time")] {
        if sf.reads & bit != 0 {
            let _ = writeln!(out, "    {field};");
        }
    }
    out.push_str("};\nstruct Surface {\n    float3 base;\n    float alpha;\n    float3 normal;\n    float roughness;\n    float metal;\n    float3 emission;\n};\n");
    for (name, four, _) in &sf.params {
        let _ = writeln!(out, "static {} {name};", if *four { "float4" } else { "float" });
    }
    for (name, slot) in &sf.textures {
        let n = p.maps.at(*slot);
        let _ = writeln!(out, "float4 {name}(float2 uv) {{ return TEX({n}).Sample(SAMP({n}), uv); }}");
        let _ = writeln!(out, "float4 {name}_level(float2 uv, float lod) {{ return TEX({n}).SampleLevel(SAMP({n}), uv, lod); }}");
    }
    let file = sf.file.replace(['"', '\\'], "_");
    let _ = writeln!(out, "#line 1 \"{file}\"");
    out.push_str(&sf.code);
    if !sf.code.ends_with('\n') {
        out.push('\n');
    }
    out.push_str("#line 1 \"program\"\n");
    out
}


/// A surface shader's ray-hit form (materials.md section 3.4, layer 3): the same `surface` run at a ray's hit, in a
/// namespace of its own (`RT_MOD_SURFACE_NS`, `rt_mod` unless the includer names another), so the tracer can include
/// every mod material's form in one program. The includer gives, before it:
/// - `struct RtModHit { float2 uv; float4 color; float3 normal; float3 world_position; float3 view; float time; float lod; }`:
///   the hit's first coordinate (the tracer's vertices carry no second: uv1 is uv0), its vertex colour (1 without),
///   its smooth normal and the way back to the ray's start (world space, unit), its place (game units), the frame's
///   time (view_scale.y) and the ray cone's map level;
/// - `struct RtModSurface { float3 base; float alpha; float3 normal; float roughness; float metal; float3 emission; }`:
///   in, what the hit record says (base x the vertex colour where the record says so, not x a map; display-encoded);
///   out, what the shader made of it;
/// - `float4 rt_mod_place(uint place)`: the material's place on this hit's item (0 to 2 registers, -4 to 4; 3 to 6
///   constant colours, 0 to 1), as content.model set_param leaves it;
/// - `float4 rt_mod_map(uint slot, float2 uv, float lod)`: the material's map `slot` at `uv`, level `lod`.
/// It calls `RT_MOD_SURFACE_NS::surface_hit(RtModHit h, inout RtModSurface o)`. A texture function samples at the
/// cone's level; `ddx`, `ddy` and `fwidth` are 0 (a hit has no neighbours); `discard` and `clip` leave alpha 0, which the
/// tracer reads as no surface there. Class and through stay the record's (shader.json `ray`).
pub fn ray_hit_form(sf: &SurfaceIr) -> String {
    use super::surface_shader::{READ_NORMAL, READ_TIME, READ_VIEW, READ_WORLD};
    let mut out = String::from("#ifndef RT_MOD_SURFACE_NS\n#define RT_MOD_SURFACE_NS rt_mod\n#endif\nnamespace RT_MOD_SURFACE_NS {\n");
    out.push_str("struct SurfaceIn {\n    float2 uv0;\n    float2 uv1;\n    float4 color;\n");
    for (bit, field) in [(READ_NORMAL, "float3 normal"), (READ_WORLD, "float3 world_position"), (READ_VIEW, "float3 view"), (READ_TIME, "float time")] {
        if sf.reads & bit != 0 {
            let _ = writeln!(out, "    {field};");
        }
    }
    out.push_str("};\nstruct Surface {\n    float3 base;\n    float alpha;\n    float3 normal;\n    float roughness;\n    float metal;\n    float3 emission;\n};\n");
    for (name, four, _) in &sf.params {
        let _ = writeln!(out, "static {} {name};", if *four { "float4" } else { "float" });
    }
    out.push_str("static float rt_mod_lod_;\nstatic bool rt_mod_cut_;\n");
    for (name, slot) in &sf.textures {
        let _ = writeln!(out, "float4 {name}(float2 uv) {{ return rt_mod_map({slot}u, uv, rt_mod_lod_); }}");
        let _ = writeln!(out, "float4 {name}_level(float2 uv, float lod) {{ return rt_mod_map({slot}u, uv, lod); }}");
    }
    // What a pixel has and a hit does not: neighbours (ddx, ddy, fwidth: 0) and an end that drops it (no surface there).
    out.push_str(concat!(
        "#define ddx(v) ((v) - (v))\n#define ddy(v) ((v) - (v))\n#define ddx_coarse(v) ((v) - (v))\n#define ddy_coarse(v) ((v) - (v))\n",
        "#define ddx_fine(v) ((v) - (v))\n#define ddy_fine(v) ((v) - (v))\n#define fwidth(v) ((v) - (v))\n",
        "#define discard rt_mod_cut_ = true\n#define clip(v) (rt_mod_cut_ = rt_mod_cut_ || any((v) < 0))\n",
    ));
    let file = sf.file.replace(['"', '\\'], "_");
    let _ = writeln!(out, "#line 1 \"{file}\"");
    out.push_str(&sf.code);
    if !sf.code.ends_with('\n') {
        out.push('\n');
    }
    out.push_str("#line 1 \"program\"\n");
    out.push_str("#undef ddx\n#undef ddy\n#undef ddx_coarse\n#undef ddy_coarse\n#undef ddx_fine\n#undef ddy_fine\n#undef fwidth\n#undef discard\n#undef clip\n");
    out.push_str("void surface_hit(RtModHit h, inout RtModSurface o) {\n");
    for (name, four, place) in &sf.params {
        let _ = writeln!(out, "    {name} = rt_mod_place({place}u){};", if *four { "" } else { ".x" });
    }
    out.push_str("    rt_mod_lod_ = h.lod;\n    rt_mod_cut_ = false;\n");
    out.push_str("    const float3 rt_n_ = dot(h.normal, h.normal) > 0.0 ? normalize(h.normal) : float3(0.0, 0.0, 1.0);\n");
    out.push_str("    SurfaceIn si = (SurfaceIn)0;\n");
    for k in 0..2 {
        if sf.uv[k] {
            let _ = writeln!(out, "    si.uv{k} = h.uv;");
        }
    }
    out.push_str("    si.color = h.color;\n");
    if sf.reads & READ_NORMAL != 0 {
        out.push_str("    si.normal = rt_n_;\n");
    }
    if sf.reads & READ_WORLD != 0 {
        out.push_str("    si.world_position = h.world_position;\n");
    }
    if sf.reads & READ_VIEW != 0 {
        out.push_str("    si.view = dot(h.view, h.view) > 0.0 ? normalize(h.view) : rt_n_;\n");
    }
    if sf.reads & READ_TIME != 0 {
        out.push_str("    si.time = h.time;\n");
    }
    out.push_str(concat!(
        "    Surface s;\n    s.base = o.base;\n    s.alpha = o.alpha;\n    s.normal = rt_n_;\n    s.roughness = o.roughness;\n",
        "    s.metal = o.metal;\n    s.emission = o.emission;\n    surface(si, s);\n",
        "    o.base = saturate(s.base);\n    o.alpha = rt_mod_cut_ ? 0.0 : saturate(s.alpha);\n",
        "    o.normal = dot(s.normal, s.normal) > 0.0 ? normalize(s.normal) : rt_n_;\n",
        "    o.roughness = saturate(s.roughness);\n    o.metal = saturate(s.metal);\n    o.emission = max(s.emission, 0.0);\n",
        "}\n}\n",
    ));
    out
}

/// A surface shader's call, before the material's light (it may turn the normal): its parameters from their places,
/// the factors, SurfaceIn, Surface from the material's colour, metal, roughness and glow, `surface`, its normal.
fn surface_head_lines(p: &mut Pixel, sf: &SurfaceIr, shade: &PbrShading) -> Vec<String> {
    use super::surface_shader::{READ_NORMAL, READ_TIME, READ_VIEW, READ_WORLD};
    let mut out = Vec::new();
    for (name, four, place) in &sf.params {
        let row = if *place < 3 { p.rows.at(ROW_REGISTER + u32::from(*place)) } else { p.rows.at(ROW_CONSTANT + u32::from(*place) - 3) };
        out.push(format!("    {name} = {row}{};", if *four { "" } else { ".x" }));
    }
    out.extend(pbr_factor_lines(p, shade, "    "));
    // glTF's base colour: the factor (constant colour 0) x COLOR_0 with vertex colours (gltf.rs), else the factor as
    // the material colour.
    let base = if p.m.channels[0].material_source != 0 { format!("i.color * {}", p.rows.at(ROW_CONSTANT)) } else { p.rows.at(ROW_MATERIAL_COLOR) };
    out.push(format!("    const float4 surf_base = {base};"));
    out.push("    const float3 surf_n = dot(i.lit_nrm, i.lit_nrm) > 0.0 ? normalize(i.lit_nrm) : float3(0.0, 0.0, 1.0);".into());
    out.push("    SurfaceIn si = (SurfaceIn)0;".into());
    for k in 0..2 {
        if sf.uv[k] {
            out.push(format!("    si.uv{k} = i.surf_uv{k};"));
        }
    }
    out.push(format!("    si.color = {};", if p.color_read[0] { "i.color" } else { "float4(1.0, 1.0, 1.0, 1.0)" }));
    if sf.reads & READ_NORMAL != 0 {
        out.push("    si.normal = surf_n;".into());
    }
    if sf.reads & READ_WORLD != 0 {
        out.push("    si.world_position = i.surf_world;".into());
    }
    if sf.reads & READ_VIEW != 0 {
        out.push("    si.view = dot(i.lit_eye, i.lit_eye) > 0.0 ? normalize(-i.lit_eye) : float3(0.0, 0.0, 1.0);".into());
    }
    if sf.reads & READ_TIME != 0 {
        out.push("    si.time = view_scale.y;".into());
    }
    let [er, eg, eb] = sf.emission;
    out.push("    Surface s;".into());
    out.push("    s.base = surf_base.rgb;".into());
    out.push("    s.alpha = surf_base.a;".into());
    out.push("    s.normal = surf_n;".into());
    out.push("    s.roughness = pbr_rough;".into());
    out.push("    s.metal = pbr_metal;".into());
    out.push(format!("    s.emission = float3({er:?}, {eg:?}, {eb:?});"));
    out.push("    surface(si, s);".into());
    out.push("    i.lit_nrm = dot(s.normal, s.normal) > 0.0 ? s.normal : surf_n;".into());
    out
}

/// A surface shader's record lit (program_pbr.hlsli), its emission added, the material's alpha test and fog.
fn surface_tail_lines(p: &mut Pixel, fog_type: u8) -> bool {
    p.lines.push("    float4 prev = float4(saturate(s.base), saturate(s.alpha));".into());
    p.lines.push("    {".into());
    p.lines.push("        const float surf_metal = saturate(s.metal);".into());
    p.lines.push("        const float surf_rough = saturate(s.roughness);".into());
    p.lines.push("        const float4 pbr_env = pbr_reflection(prev.rgb, surf_metal, surf_rough, pbr_ao);".into());
    p.lines.push("        prev.rgb = pbr_finish(prev.rgb, surf_metal, surf_rough, pbr_ao, pbr_env.rgb);".into());
    p.lines.push("    }".into());
    p.lines.push("    prev.rgb += max(s.emission, 0.0);".into());
    let tested = alpha_test_lines(p, false);
    let fog = fog_lines(fog_type, &mut p.rows, fog_eye(p.form));
    p.lines.extend(fog);
    tested
}

/// A map sampled at the same varying coordinate by more than one stage: one tap, taken once before the stages, in the
/// raster forms. Each such sample becomes the tap's name. A varying is never written in a pixel stage and no stage
/// branches, so the tap and its derivatives are the ones each stage took. Returns the taps' declarations.
fn shared_taps(lines: &mut [String]) -> Vec<String> {
    const OPEN: &str = "TEX(";
    let mut found: Vec<(String, usize)> = Vec::new();
    for line in lines.iter() {
        let mut from = 0;
        while let Some(at) = line[from..].find(OPEN).map(|x| x + from) {
            from = at + OPEN.len();
            let Some(expr) = plain_sample(&line[at..]) else { continue };
            match found.iter_mut().find(|(e, _)| *e == expr) {
                Some(entry) => entry.1 += 1,
                None => found.push((expr, 1)),
            }
        }
    }
    let mut declarations = Vec::new();
    for (expr, count) in found {
        if count < 2 {
            continue;
        }
        let name = format!("tap{}", declarations.len());
        for line in lines.iter_mut() {
            *line = line.replace(&expr, &name);
        }
        declarations.push(format!("    const float4 {name} = {expr};"));
    }
    declarations
}

/// `TEX(n).Sample(SAMP(n), c)` at the start of `text` with c made of what no stage writes: a varying (`i.uvK`), the
/// material's rows (`m[K]` and their fields), constants, and arithmetic (P-303: one texture sampled again at the same
/// coordinate by each stage that reads it). A coordinate that reads what a stage makes (`warped`, a register, a
/// texel) is not one. The whole expression.
fn plain_sample(text: &str) -> Option<String> {
    let rest = text.strip_prefix("TEX(")?;
    let digits = rest.find(|c: char| !c.is_ascii_digit())?;
    let n = &rest[..digits];
    let open = format!("TEX({n}).Sample(SAMP({n}), ");
    let coord_from = text.strip_prefix(open.as_str()).map(|_| open.len())?;
    let mut depth = 1usize;
    let mut close = None;
    for (k, ch) in text[coord_from..].char_indices() {
        match ch {
            '(' => depth += 1,
            ')' => {
                depth -= 1;
                if depth == 0 {
                    close = Some(coord_from + k);
                    break;
                }
            }
            _ => {}
        }
    }
    let close = close?;
    let coord = &text[coord_from..close];
    let mut reads_varying = false;
    let mut word = String::new();
    for ch in coord.chars().chain(std::iter::once(' ')) {
        if ch.is_ascii_alphanumeric() || ch == '_' {
            word.push(ch);
            continue;
        }
        if !word.is_empty() && !word.starts_with(|c: char| c.is_ascii_digit()) {
            let fixed = matches!(word.as_str(), "i" | "m" | "float2" | "x" | "y" | "z" | "w" | "xy" | "zw" | "yx" | "wz");
            let varying = word.strip_prefix("uv").is_some_and(|k| !k.is_empty() && k.chars().all(|c| c.is_ascii_digit()));
            if !fixed && !varying {
                return None;
            }
            reads_varying |= varying;
        }
        word.clear();
        if !(ch.is_ascii_whitespace() || "()[].,*/+-".contains(ch)) {
            return None;
        }
    }
    reads_varying.then(|| text[..=close].to_string())
}


/// Whether the material's alpha test passes every value round(prev.a * 255) can take (`range`, inclusive) with its own
/// references: then the program needs no discard.
fn alpha_test_passes(m: &MaterialIr, (lo, hi): (u32, u32)) -> bool {
    // Some(pass) when the compare's answer is the same over the whole range.
    let compare = |function: u8, r: u32| -> Option<bool> {
        let (yes, no) = match function & 7 {
            0 => (false, true),
            1 => (hi < r, lo >= r),
            2 => (lo == r && hi == r, r < lo || r > hi),
            3 => (hi <= r, lo > r),
            4 => (lo > r, hi <= r),
            5 => (r < lo || r > hi, lo == r && hi == r),
            6 => (lo >= r, hi < r),
            _ => (true, false),
        };
        if yes {
            Some(true)
        } else if no {
            Some(false)
        } else {
            None
        }
    };
    let (a, b) = (compare(m.alpha_comp0, u32::from(m.alpha_ref0)), compare(m.alpha_comp1, u32::from(m.alpha_ref1)));
    match m.alpha_op & 3 {
        0 => a == Some(true) && b == Some(true),
        1 => a == Some(true) || b == Some(true),
        2 => matches!((a, b), (Some(true), Some(false)) | (Some(false), Some(true))),
        _ => matches!((a, b), (Some(true), Some(true)) | (Some(false), Some(false))),
    }
}

/// One channel's lines in the vertex stage, or its body in a lit pixel stage: `target.part = ...` with what it reads.
struct Channel {
    target: &'static str,
    vertex: &'static str,
}

/// `(lit terms)`: each light with its attenuation and diffuse.
fn light_list(c: &ChannelIr) -> Vec<(u32, u32, u32)> {
    let atten = match c.attenuation {
        0 => 1,
        1 => 3,
        _ => 2,
    };
    (0..8).filter(|n| (c.light_mask >> n) & 1 != 0).map(|n| (n, atten, c.diffuse as u32)).collect()
}

fn channel_is_lit(c: &ChannelIr) -> bool {
    c.enable != 0
}

fn channel_lines(m: &MaterialIr, ch: usize, names: &Channel, eye: &str, nrm: &str, base: &str, rows: &mut Rows, out: &mut Vec<String>) {
    let target = names.target;
    let vtx = names.vertex;
    if ch >= m.channel_count as usize {
        out.push(format!("    {target} = {vtx};"));
        return;
    }
    for (part, c) in [("rgb", &m.channels[2 * ch]), ("a", &m.channels[2 * ch + 1])] {
        let mat = if c.material_source != 0 {
            format!("{vtx}.{part}")
        } else {
            format!("{}.{part}", rows.at(ROW_MATERIAL_COLOR + ch as u32))
        };
        if c.enable == 0 {
            out.push(format!("    {target}.{part} = {mat};"));
            continue;
        }
        let amb = if c.ambient_source != 0 {
            format!("{vtx}.{part}")
        } else {
            format!("{}.{part}", rows.at(ROW_AMBIENT_COLOR + ch as u32))
        };
        let terms: Vec<String> =
            light_list(c).iter().map(|(n, atten, diffuse)| format!("light_term({base}, {n}u, {atten}u, {diffuse}u, {eye}, {nrm}).{part}")).collect();
        let terms = if terms.is_empty() { "0.0".to_string() } else { terms.join(" + ") };
        let level = format!("saturate((({amb}) * 255.0 + {terms}) / 255.0)");
        out.push(format!("    {target}.{part} = {mat} * {level};"));
    }
}

/// The enhanced lit channel: lights in linear light (program_lit.hlsli).
fn enhanced_channel_lines(m: &MaterialIr, ch: usize, names: &Channel, eye: &str, nrm: &str, base: &str, metal: bool, rows: &mut Rows, out: &mut Vec<String>) {
    let target = names.target;
    let vtx = names.vertex;
    if ch >= m.channel_count as usize {
        out.push(format!("    {target} = {vtx};"));
        return;
    }
    let c = &m.channels[2 * ch];
    if c.enable != 0 {
        let mat = if c.material_source != 0 { format!("{vtx}.rgb") } else { format!("{}.rgb", rows.at(ROW_MATERIAL_COLOR + ch as u32)) };
        let amb = if c.ambient_source != 0 { format!("{vtx}.rgb") } else { format!("{}.rgb", rows.at(ROW_AMBIENT_COLOR + ch as u32)) };
        out.push("    {".into());
        out.push(format!("        const float3 enh_mat = {mat};"));
        out.push(format!("        const float3 enh_amb = {amb};"));
        out.push("        const float3 enh_amb_lin = enh_lin(enh_amb);".into());
        out.push("        float3 enh_acc = enh_amb_lin * enh_sky(g_enh);".into());
        for (i, (n, atten, diffuse)) in light_list(c).iter().enumerate() {
            out.push(format!(
                "        enh_add_light({base}, {n}u, {}, {diffuse}u, {}, {metal}, {eye}, enh_amb, enh_amb_lin, enh_acc);",
                if *atten == 3 { "true" } else { "false" },
                if i == 0 { "true" } else { "false" },
            ));
        }
        out.push("        enh_acc *= enh_sky_reflection(g_enh, enh_amb_lin);".into());
        let level = "enh_srgb(enh_shoulder(max(enh_acc, 0.0)))";
        out.push(format!("        {target}.rgb = enh_mat * {level};"));
        out.push("    }".into());
    } else {
        let mat = if c.material_source != 0 { format!("{vtx}.rgb") } else { format!("{}.rgb", rows.at(ROW_MATERIAL_COLOR + ch as u32)) };
        out.push(format!("    {target}.rgb = {mat};"));
    }
    let a = &m.channels[2 * ch + 1];
    let mat = if a.material_source != 0 { format!("{vtx}.a") } else { format!("{}.a", rows.at(ROW_MATERIAL_COLOR + ch as u32)) };
    if a.enable == 0 {
        out.push(format!("    {target}.a = {mat};"));
    } else {
        let amb = if a.ambient_source != 0 { format!("{vtx}.a") } else { format!("{}.a", rows.at(ROW_AMBIENT_COLOR + ch as u32)) };
        let terms: Vec<String> =
            light_list(a).iter().map(|(n, atten, diffuse)| format!("light_term({base}, {n}u, {atten}u, {diffuse}u, {eye}, {nrm}).a")).collect();
        let terms = if terms.is_empty() { "0.0".to_string() } else { terms.join(" + ") };
        out.push(format!("    {target}.a = {mat} * saturate(({amb} * 255.0 + {terms}) / 255.0);"));
    }
}

/// A glTF material's lit channel 0 (program_pbr.hlsli): the light set's ambient and lights summed apart from the
/// material's colour, which the channel passes on unlit so that the stages make the base colour; the alpha as
/// channel_lines writes it.
fn pbr_channel_lines(m: &MaterialIr, eye: &str, base: &str, rows: &mut Rows, out: &mut Vec<String>) {
    let names = Channel { target: "lit0", vertex: "i.color" };
    if m.channel_count == 0 {
        out.push("    lit0 = i.color;".into());
        return;
    }
    let c = &m.channels[0];
    let mat = if c.material_source != 0 { "i.color.rgb".to_string() } else { format!("{}.rgb", rows.at(ROW_MATERIAL_COLOR)) };
    if c.enable != 0 {
        let amb = if c.ambient_source != 0 { "i.color.rgb".to_string() } else { format!("{}.rgb", rows.at(ROW_AMBIENT_COLOR)) };
        out.push("    {".into());
        out.push(format!("        const float3 pbr_amb = {amb};"));
        out.push("        pbr_begin(pbr_amb);".into());
        for (k, (n, atten, diffuse)) in light_list(c).iter().enumerate() {
            out.push(format!(
                "        pbr_add_light({base}, {n}u, {}, {diffuse}u, {}, {eye}, pbr_amb);",
                if *atten == 3 { "true" } else { "false" },
                if k == 0 { "true" } else { "false" },
            ));
        }
        out.push("    }".into());
    } else {
        out.push("    pbr_begin(float3(1.0, 1.0, 1.0));".into());
    }
    out.push(format!("    lit0.rgb = {mat};"));
    let mut alpha = Vec::new();
    channel_lines(m, 0, &names, eye, "g_enh.N", base, rows, &mut alpha);
    out.extend(alpha.into_iter().filter(|l| l.trim_start().starts_with("lit0.a")));
}

/// A glTF material's light after its base colour (program_pbr.hlsli): metal and roughness by their factors and map,
/// the occlusion, the stage's reflection (pbr_reflection), then pbr_finish on prev.
fn pbr_lines(p: &mut Pixel, shade: &PbrShading) -> Vec<String> {
    let mut out = vec!["    {".to_string()];
    out.extend(pbr_factor_lines(p, shade, "        "));
    out.push("        const float4 pbr_env = pbr_reflection(prev.rgb, pbr_metal, pbr_rough, pbr_ao);".into());
    out.push("        prev.rgb = pbr_finish(prev.rgb, pbr_metal, pbr_rough, pbr_ao, pbr_env.rgb);".into());
    out.push("    }".into());
    out
}

fn light_terms_any(m: &MaterialIr) -> bool {
    (0..2 * (m.channel_count as usize).min(2)).any(|k| channel_is_lit(&m.channels[k]) && m.channels[k].light_mask != 0)
}

/// Whether the material has a lit form at all: lights, or a coordinate generated from the normal.
pub fn has_lit_form(m: &MaterialIr) -> Result<bool> {
    if light_terms_any(m) {
        return Ok(true);
    }
    for c in &m.coords {
        if matches!(coord_source(m, c)?, From::EyeNormal | From::WorldNormal | From::ObjectNormal) {
            return Ok(true);
        }
    }
    Ok(false)
}

/// The program's varyings. Its own coordinates take TEXCOORD0 up; the lit varyings (three, five with a normal map's
/// tangent and bitangent) and the motion varyings (two) follow them in that order, so their places move with the
/// coordinate count; a surface shader's own varyings after them; `gain` after the motion pair.
fn varyings(uv_kinds: &[bool], color: [bool; 2], lit: bool, normal_mapped: bool, surface: &[(&str, String)]) -> String {
    let lit_first = uv_kinds.len();
    let surface_first = lit_first + if lit { 3 } else { 0 } + if normal_mapped { 2 } else { 0 };
    let motion_first = surface_first + surface.len();
    let mut s = format!("#define NEBULA_MOTION_CURRENT_INDEX {motion_first}\n#define NEBULA_MOTION_PREVIOUS_INDEX {}\n", motion_first + 1);
    s.push_str("struct Varyings {\n");
    if lit {
        let _ = writeln!(s, "    PER_SAMPLE float3 lit_eye : TEXCOORD{lit_first};\n    PER_SAMPLE float3 lit_nrm : TEXCOORD{};\n    nointerpolation uint lit_light : TEXCOORD{};", lit_first + 1, lit_first + 2);
    }
    if normal_mapped {
        let _ = writeln!(s, "    PER_SAMPLE float3 lit_tan : TEXCOORD{};\n    PER_SAMPLE float3 lit_bin : TEXCOORD{};", lit_first + 3, lit_first + 4);
    }
    for (k, (ty, name)) in surface.iter().enumerate() {
        let _ = writeln!(s, "    PER_SAMPLE {ty} {name} : TEXCOORD{};", surface_first + k);
    }
    s.push_str("    float4 pos : SV_Position;\n");
    if color[0] {
        s.push_str("    PER_SAMPLE float4 color : COLOR0;\n");
    }
    if color[1] {
        s.push_str("    PER_SAMPLE float4 color1 : COLOR1;\n");
    }
    for (k, three) in uv_kinds.iter().enumerate() {
        let _ = writeln!(s, "    PER_SAMPLE {} uv{k} : TEXCOORD{k};", if *three { "float3" } else { "float2" });
    }
    s.push_str("    VARYINGS_MOTION\n};\n");
    s
}

/// A material's two programs in one form. `fog_type` is the material's own; `skinned`: its mesh has a matrix per vertex.
pub fn generate(source: &MaterialIr, form: Form, skinned: bool, registers: &Registers) -> Result<Text> {
    // A glTF material is lit at the pixel in its plain form too (MaterialIr pbr): its metal and roughness are its look,
    // whatever the lighting setting.
    let form = if source.pbr.is_some() && form.replace == 0 { Form { lit: true, ..form } } else { form };
    let edited;
    let m = if form.pass != 0 {
        edited = with_pass(source, form.pass);
        &edited
    } else {
        source
    };
    let fog_type = if form.fog_linear { 2 } else { m.fog.kind };
    let mut env_coords = BTreeSet::new();
    for (i, c) in m.coords.iter().enumerate() {
        // A coordinate whose every map is a colour ramp (MaterialIr ramp_maps) keeps its own fetch.
        let mut maps = m.stages.iter().filter(|s| s.map != 0xFF && usize::from(s.coord) == i).map(|s| s.map).peekable();
        let ramp_only = maps.peek().is_some() && maps.all(|map| m.ramp_maps.contains(&map));
        if !ramp_only && matches!(coord_source(m, c)?, From::EyeNormal | From::WorldNormal | From::ObjectNormal) {
            env_coords.insert(i as u8);
        }
    }
    // A coordinate whose every map is a painted highlight sprite is no environment's (MaterialIr highlight_maps).
    let mut sprite_coords = BTreeSet::new();
    for i in 0..m.coords.len() {
        let mut maps = m.stages.iter().filter(|s| s.map != 0xFF && usize::from(s.coord) == i).map(|s| s.map).peekable();
        if maps.peek().is_some() && maps.all(|map| m.highlight_maps.contains(&map)) {
            sprite_coords.insert(i as u8);
        }
    }
    env_coords.retain(|c| !sprite_coords.contains(c));
    let lit_channels = form.lit && light_terms_any(m);
    // A normal map turns the lit form's pixel normal; the other forms light by vertex.
    let normal_map = m.normal_map.filter(|_| form.lit && form.replace == 0);
    let metal = !env_coords.is_empty();
    let mut p = Pixel {
        m,
        form,
        rows: Rows::default(),
        maps: Numbers::default(),
        coords: Numbers::default(),
        lines: Vec::new(),
        texels: BTreeSet::new(),
        sampled: Vec::new(),
        color_read: [false; 2],
        env_coords: env_coords.clone(),
        sprite_coords,
        pbr_lines: Vec::new(),
        pbr_before: None,
    };
    p.survey();
    let pbr = m.pbr.filter(|_| form.lit && form.replace == 0);
    // A hand-written surface shader (MaterialIr surface): in place of the stages, in every lit form. Its channel 0 sums
    // the light (pbr_channel_lines), so it reads colour 0.
    let surface = m.surface.as_ref().filter(|_| pbr.is_some());
    if surface.is_some() {
        p.color_read[0] = true;
    }
    if let (Some(shade), None) = (pbr, surface) {
        p.pbr_lines = pbr_lines(&mut p, &shade);
        let count = m.pixel_stage_count as usize;
        p.pbr_before = (shade.glow_last && count > 1).then(|| count - 1);
    }
    let mut alpha_test = false;
    if form.replace != 0 {
        replace_lines(&mut p, fog_type)?;
        alpha_test = true;
    } else if surface.is_some() {
        alpha_test |= surface_tail_lines(&mut p, fog_type);
    } else {
        alpha_test |= stage_lines(&mut p, registers)?;
        if form.lit && pbr.is_none() {
            // A highlight comes from a lit colour channel the stages read (its sky reflection and first light) or, with no
            // channel lit, from the environment's key light (enh_key_highlight).
            let highlights = !lit_channels
                || (0..2).any(|ch| p.color_read[ch] && ch < m.channel_count as usize && m.channels[2 * ch].enable != 0);
            p.lines.push(if highlights {
                "    if (enh_on()) prev.rgb = enh_finish(prev.rgb, g_enh);".into()
            } else {
                "    if (enh_on()) prev.rgb = enh_finish_bare(prev.rgb);".into()
            });
        }
        let fog = fog_lines(fog_type, &mut p.rows, fog_eye(p.form));
        p.lines.extend(fog);
    }
    // glTF 2.0 normalTexture: normalize((texel x 2 - 1) x (scale, scale, 1)) in the surface's tangent space (tangent,
    // bitangent, normal), here unnormalized, as enh_begin takes its normal; the map's texels are data, not sRGB colour.
    let mut normal_lines: Vec<String> = Vec::new();
    if let Some((slot, scale)) = normal_map {
        let coord = p.sample_coord(slot, slot, None);
        let texel = p.sample(slot, &coord);
        normal_lines.push("    {".into());
        normal_lines.push(format!("        const float3 nm = {texel}.rgb * 2.0 - 1.0;"));
        for (name, of) in [("nm_t", "i.lit_tan"), ("nm_b", "i.lit_bin"), ("nm_n", "i.lit_nrm")] {
            normal_lines.push(format!("        const float3 {name} = dot({of}, {of}) > 0.0 ? normalize({of}) : {of};"));
        }
        normal_lines.push(format!("        i.lit_nrm = (nm_t * nm.x + nm_b * nm.y) * {scale:?} + nm_n * nm.z;"));
        normal_lines.push("    }".into());
    }
    // The lit form's channels run in the pixel stage and read both vertex colours.
    let mut lit_body: Vec<String> = Vec::new();
    let mut lit_rows_used = false;
    if lit_channels {
        lit_rows_used = true;
        let names = [Channel { target: "lit0", vertex: "i.color" }, Channel { target: "lit1", vertex: "i.color1" }];
        let (mut plain, mut enhanced) = (Vec::new(), Vec::new());
        let mut pbr_body = Vec::new();
        for ch in 0..2 {
            if ch == 0 && !p.color_read[0] && !p.color_read[1] {
                continue;
            }
            if !p.color_read[ch] {
                continue;
            }
            if ch == 0 && pbr.is_some() {
                // A glTF material: its own light, the same with the enhanced setting or without (program_pbr.hlsli).
                pbr_channel_lines(m, "i.lit_eye", "i.lit_light", &mut p.rows, &mut pbr_body);
                continue;
            }
            channel_lines(m, ch, &names[ch], "i.lit_eye", "g_enh.N", "i.lit_light", &mut p.rows, &mut plain);
            enhanced_channel_lines(m, ch, &names[ch], "i.lit_eye", "g_enh.N", "i.lit_light", metal, &mut p.rows, &mut enhanced);
        }
        lit_body.push("    float4 lit0 = float4(0.0, 0.0, 0.0, 0.0);".into());
        lit_body.push("    float4 lit1 = float4(0.0, 0.0, 0.0, 0.0);".into());
        lit_body.extend(pbr_body);
        if !plain.is_empty() || !enhanced.is_empty() {
            lit_body.push("    if (enh_on()) {".into());
            lit_body.extend(enhanced.iter().map(|l| format!("    {l}")));
            lit_body.push("    } else {".into());
            lit_body.extend(plain.iter().map(|l| format!("    {l}")));
            lit_body.push("    }".into());
        }
    }

    // Vertex stage: writes exactly what the pixel stage reads, numbered as it reads them.
    let coords_read: Vec<u8> = p.coords.0.clone();
    let mut v_rows = Rows::default();
    let mut inputs: Vec<Input> = Vec::new();
    let mut body: Vec<String> = Vec::new();
    let color_written = if lit_channels { [p.color_read[0], p.color_read[1]] } else { p.color_read };
    let needs_color0_for_coords = coords_read.iter().any(|&c| {
        !(form.normal_coord && c == 0) && m.coords.get(c as usize).is_some_and(|x| matches!(coord_source(m, x), Ok(From::Color)))
    });
    let needs_channel0 = color_written[0] || (needs_color0_for_coords && !lit_channels);
    if form.lit {
        body.push("    o.lit_eye = p.eye;".into());
        body.push("    o.lit_nrm = nrm;".into());
        body.push("    o.lit_light = p.light;".into());
    }
    if normal_map.is_some() {
        for (input, line) in [(Input::Tangent, "    o.lit_tan = lit_normal(p, v.tangent);"), (Input::Binormal, "    o.lit_bin = lit_normal(p, v.binormal);")] {
            if !inputs.contains(&input) {
                inputs.push(input);
            }
            body.push(line.into());
        }
    }
    let mut reads_color = [false; 2];
    let names = [Channel { target: "c0", vertex: "v.color0" }, Channel { target: "c1", vertex: "v.color1" }];
    if lit_channels {
        for ch in 0..2 {
            if color_written[ch] {
                body.push(format!("    o.color{} = v.color{ch};", if ch == 0 { "" } else { "1" }));
                reads_color[ch] = true;
            }
        }
    } else {
        for ch in 0..2 {
            let wanted = if ch == 0 { needs_channel0 } else { color_written[1] };
            if !wanted {
                continue;
            }
            body.push(format!("    float4 c{ch} = float4(0.0, 0.0, 0.0, 0.0);"));
            let mut lines = Vec::new();
            channel_lines(m, ch, &names[ch], "p.eye", "nrm", "p.light", &mut v_rows, &mut lines);
            if lines.iter().any(|l| l.contains(names[ch].vertex)) {
                reads_color[ch] = true;
            }
            body.extend(lines);
            if color_written[ch] {
                body.push(format!("    o.color{} = c{ch};", if ch == 0 { "" } else { "1" }));
            }
        }
    }
    let mut uv_kinds = Vec::new();
    for (k, &c) in coords_read.iter().enumerate() {
        if form.normal_coord && c == 0 {
            body.push("    {".into());
            body.push("        const float3 n = dot(v.nrm, v.nrm) > 0.0 ? normalize(v.nrm) : v.nrm;".into());
            body.push(format!("        o.uv{k} = n.xy;"));
            body.push("    }".into());
            uv_kinds.push(false);
            continue;
        }
        let Some(coord) = m.coords.get(c as usize) else {
            bail!("a stage reads coordinate {c}, past the material's {}", m.coords.len());
        };
        let source = coord_source(m, coord)?;
        if source == From::Color {
            let from = if lit_channels { "v.color0" } else { "c0" };
            if lit_channels {
                reads_color[0] = true;
            }
            body.push(format!("    o.uv{k} = {from}.rg;"));
            uv_kinds.push(false);
            continue;
        }
        let vector = match source {
            From::ObjectPosition => "float4(v.pos, 1.0)".to_string(),
            From::ObjectNormal => "float4(v.nrm, 1.0)".to_string(),
            From::EyePosition => "float4(p.eye, 1.0)".to_string(),
            From::EyeNormal => format!("float4({}(p, v.nrm), 1.0)", if skinned { "eye_normal_skinned" } else { "eye_normal_rigid" }),
            From::WorldPosition => "float4(world_position(p, v.pos), 1.0)".to_string(),
            From::WorldNormal => format!("float4({}(p, v.nrm), 1.0)", if skinned { "world_normal_skinned" } else { "world_normal_rigid" }),
            From::Tangent => {
                if !inputs.contains(&Input::Tangent) {
                    inputs.push(Input::Tangent);
                }
                "float4(v.tangent, 1.0)".to_string()
            }
            From::Binormal => {
                if !inputs.contains(&Input::Binormal) {
                    inputs.push(Input::Binormal);
                }
                "float4(v.binormal, 1.0)".to_string()
            }
            From::Uv(n) => {
                let at = match inputs.iter().filter(|i| matches!(i, Input::Coord(_))).position(|i| *i == Input::Coord(n)) {
                    Some(at) => at,
                    None => {
                        inputs.push(Input::Coord(n));
                        inputs.iter().filter(|i| matches!(i, Input::Coord(_))).count() - 1
                    }
                };
                format!("float4(v.uv{at}, 1.0, 1.0)")
            }
            From::Color => unreachable!(),
        };
        let (a, b, d) = (ROW_COORD + 3 * c as u32, ROW_COORD + 3 * c as u32 + 1, ROW_COORD + 3 * c as u32 + 2);
        let projective = is_projective(coord);
        body.push("    {".into());
        body.push(format!("        const float4 c = {vector};"));
        if projective {
            let (ra, rb, rd) = (v_rows.at(a), v_rows.at(b), v_rows.at(d));
            body.push(format!("        float3 res = float3(dot(c, {ra}), dot(c, {rb}), dot(c, {rd}));"));
            body.push(format!("        o.uv{k} = res;"));
        } else {
            let (ra, rb) = (v_rows.at(a), v_rows.at(b));
            body.push(format!("        o.uv{k} = float2(dot(c, {ra}), dot(c, {rb}));"));
        }
        body.push("    }".into());
        uv_kinds.push(projective);
    }

    // Lit lines name the turned normal; only a stage that reads it pays for it.
    if body.iter().any(|l| l.contains(", nrm)") || l.contains("= nrm;")) {
        body.insert(0, "    const float3 nrm = lit_normal(p, v.nrm);".into());
    }
    // A surface shader's varyings: the mesh's coordinate sets 0 and 1 as they are, the world position if it reads it.
    let mut surface_vary: Vec<(&str, String)> = Vec::new();
    if let Some(sf) = surface {
        for k in 0..2u8 {
            if !sf.uv[usize::from(k)] {
                continue;
            }
            let at = match inputs.iter().filter(|i| matches!(i, Input::Coord(_))).position(|i| *i == Input::Coord(k)) {
                Some(at) => at,
                None => {
                    inputs.push(Input::Coord(k));
                    inputs.iter().filter(|i| matches!(i, Input::Coord(_))).count() - 1
                }
            };
            body.push(format!("    o.surf_uv{k} = v.uv{at};"));
            surface_vary.push(("float2", format!("surf_uv{k}")));
        }
        if sf.reads & super::surface_shader::READ_WORLD != 0 {
            body.push("    o.surf_world = world_position(p, v.pos);".into());
            surface_vary.push(("float3", "surf_world".into()));
        }
    }
    // A perspective fog's distance (fog_lines): the eye-space position, the lit forms' own varying or the fog's.
    if fog_reads_eye(fog_type) && !form.lit {
        body.push("    o.fog_eye = p.eye;".into());
        surface_vary.push(("float3", "fog_eye".into()));
    }
    let read_normal = body.iter().any(|l| l.contains("v.nrm"));
    let vary = varyings(&uv_kinds, color_written, form.lit, normal_map.is_some(), &surface_vary);
    let mut vertex_in = String::from("struct VertexIn {\n    float3 pos : POSITION;\n    uint draw_matrix : BLENDINDICES;\n");
    let mut final_inputs = Vec::new();
    if read_normal {
        vertex_in.push_str("    float3 nrm : NORMAL;\n");
        final_inputs.push(Input::Normal);
    }
    for ch in 0..2 {
        if reads_color[ch] {
            let _ = writeln!(vertex_in, "    float4 color{ch} : COLOR{ch};");
            final_inputs.push(if ch == 0 { Input::Color0 } else { Input::Color1 });
        }
    }
    let mut uv = 0;
    for i in &inputs {
        match i {
            Input::Coord(_) => {
                let _ = writeln!(vertex_in, "    float2 uv{uv} : TEXCOORD{uv};");
                uv += 1;
            }
            Input::Tangent => vertex_in.push_str("    float3 tangent : TANGENT;\n"),
            Input::Binormal => vertex_in.push_str("    float3 binormal : BINORMAL;\n"),
            _ => {}
        }
        final_inputs.push(*i);
    }
    vertex_in.push_str("};\n");

    let mut vertex = String::from("#include \"program.hlsli\"\n");
    vertex.push_str(&v_rows.declare(1, "MaterialVertex"));
    vertex.push_str(&vertex_in);
    vertex.push_str(&vary);
    vertex.push_str("Varyings program_vs(VertexIn v, uint instance : SV_InstanceID) {\n    Varyings o = (Varyings)0;\n    const Place p = native_place(v.pos, v.draw_matrix, instance);\n    PLACE_OUT(o, p);\n");
    for l in &body {
        vertex.push_str(l);
        vertex.push('\n');
    }
    vertex.push_str("    return o;\n}\n");

    let mut pixel = String::from("#include \"program.hlsli\"\n");
    if form.lit {
        pixel.push_str("#include \"program_lit.hlsli\"\n");
    }
    if pbr.is_some() {
        pixel.push_str("#include \"program_pbr.hlsli\"\n");
    }
    // A surface shader's text and call (the rows they read are declared with the rest).
    let (surface_text, surface_head) = match (surface, pbr) {
        (Some(sf), Some(shade)) => (surface_globals(&mut p, sf), surface_head_lines(&mut p, sf, &shade)),
        _ => (String::new(), Vec::new()),
    };
    pixel.push_str(&p.rows.declare(2, "MaterialPixel"));
    pixel.push_str(&vary);
    let taps = shared_taps(&mut p.lines);
    pixel.push_str(&surface_text);
    pixel.push_str("NativeOut program_ps(Varyings i) {\n");
    if form.lit {
        for l in normal_lines.iter().chain(&surface_head) {
            pixel.push_str(l);
            pixel.push('\n');
        }
        pixel.push_str("    g_enh = enh_begin(i.lit_eye, i.lit_nrm);\n");
    }
    if lit_rows_used {
        for l in &lit_body {
            pixel.push_str(l);
            pixel.push('\n');
        }
        if p.color_read[0] {
            pixel.push_str("    i.color = lit0;\n");
        }
        if p.color_read[1] {
            pixel.push_str("    i.color1 = lit1;\n");
        }
    } else if form.lit && form.replace == 0 {
        pixel.push_str("    if (enh_on()) enh_key_highlight(i.lit_light, g_enh, i.lit_eye);\n");
    }
    for l in &taps {
        pixel.push_str(l);
        pixel.push('\n');
    }
    for l in &p.lines {
        pixel.push_str(l);
        pixel.push('\n');
    }
    if form.lit {
        pixel.push_str("    PROGRAM_RETURN(float4(max(prev.rgb, 0.0), saturate(prev.a)));\n}\n");
    } else {
        pixel.push_str("    PROGRAM_RETURN(saturate(prev));\n}\n");
    }

    let textures = p.maps.0.clone();
    Ok(Text { vertex, pixel, vertex_rows: v_rows.0, pixel_rows: p.rows.0, textures, inputs: final_inputs, alpha_test })
}

/// The headers a mod's programs include, for building them on the player's machine.
pub const HEADERS: [(&str, &str); 4] = [
    ("nebula_limits.hlsli", include_str!("../../../../runtime/src/render/materials/nebula_limits.hlsli")),
    ("program.hlsli", include_str!("../../../../runtime/src/render/materials/program.hlsli")),
    ("program_lit.hlsli", include_str!("../../../../runtime/src/render/materials/program_lit.hlsli")),
    ("program_pbr.hlsli", include_str!("../../../../runtime/src/render/materials/program_pbr.hlsli")),
];

/// How a form names a vertex attribute (nebula_model.h NEBULA_INPUT_*).
pub fn input_code(input: &Input) -> u8 {
    match input {
        Input::Normal => 0,
        Input::Color0 => 1,
        Input::Color1 => 2,
        Input::Tangent => 3,
        Input::Binormal => 4,
        Input::Coord(k) => 16 + *k,
    }
}

/// What the game's own animations write, once the store's cook has walked them. Unset (a mod's conversion): anything.
static WRITTEN: std::sync::Mutex<Option<std::sync::Arc<Written>>> = std::sync::Mutex::new(None);

pub fn written_or_unknown() -> std::sync::Arc<Written> {
    WRITTEN.lock().unwrap_or_else(|e| e.into_inner()).clone().unwrap_or_else(|| Written::unknown().into())
}

/// Files read, looked through by the workers (`find`) and what each holds taken (`take`), in the files' own order. `tell`
/// hears the share done after each file, and the same share again while none is ready; false ends it. A file that does not
/// read or whose work fails ends it at its turn, with every file before it taken.
fn each_in_order<F: Send>(
    order: &[&super::PakFile],
    room: u64,
    read: &mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>,
    find: &(dyn Fn(&super::PakFile, Vec<u8>) -> Result<F> + Sync),
    held: &dyn Fn(&F) -> u64,
    take: &mut dyn FnMut(F),
    tell: &mut dyn FnMut(f64) -> bool,
) -> Result<()> {
    struct Walk<'a, F> {
        order: &'a [&'a super::PakFile],
        read: &'a mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>,
        held: &'a dyn Fn(&F) -> u64,
        take: &'a mut dyn FnMut(F),
        tell: &'a mut dyn FnMut(f64) -> bool,
        done: u64,
        whole: u64,
    }
    impl<F: Send> in_turn::Files for Walk<'_, F> {
        type Job = (usize, Result<Vec<u8>>);
        type Done = Result<F>;
        fn share(&self, index: usize) -> u64 {
            in_turn::walk_share(self.order[index].length, None)
        }
        fn read(&mut self, index: usize) -> Result<in_turn::Read<Self::Job>> {
            let file = self.order[index];
            let bytes = (self.read)(file);
            let share = in_turn::walk_share(file.length, bytes.as_deref().ok());
            Ok(in_turn::Read::Work((index, bytes), share))
        }
        fn held(&self, done: &Result<F>) -> u64 {
            done.as_ref().map_or(0, self.held)
        }
        fn tell(&mut self, done: Option<usize>) -> Result<()> {
            self.done += done.map_or(0, |index| self.order[index].length);
            anyhow::ensure!((self.tell)(self.done as f64 / self.whole as f64), "the import was cancelled");
            Ok(())
        }
        fn take(&mut self, _: usize, done: Option<Result<F>>) -> Result<()> {
            done.map_or(Ok(()), |found| found.map(&mut self.take))
        }
    }
    let whole = order.iter().map(|f| f.length).sum::<u64>().max(1);
    in_turn::run(order.len(), room, &mut Walk { order, read, held, take, tell, done: 0, whole }, |(index, bytes)| {
        std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| bytes.and_then(|b| find(order[index], b))))
            .unwrap_or_else(|_| Err(anyhow::anyhow!("{} could not be read", order[index].path)))
    })
}

/// Every animation that can write a register, for the store's whole cook, and the readings of the models that others
/// follow (hit_record.rs TWINS).
///
/// The files are gone through twice. First for the animations and the models' names; then those that hold a model another
/// one asks for are read again, for its readings are of its textures as they are cooked, and to encode them takes many
/// times what all the rest here does: of the game's models one in ten is asked for. Both times the files are worked on
/// side by side (each_in_order) and what they hold is taken in the disc's order, so the store is the same, byte for byte,
/// as one whose files were walked one at a time.
pub fn prepare_written_files(
    files: &[super::PakFile],
    room: u64,
    read: &mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>,
    tell: &mut dyn FnMut(f64) -> bool,
) -> Result<()> {
    use super::hit_record;
    #[derive(Default)]
    struct Found {
        writes: Vec<(String, clip::ClipIr)>,
        moves: Vec<(String, clip::ClipIr)>,
        models: Vec<String>,
    }
    let find = |file: &super::PakFile, bytes: Vec<u8>| -> Result<Found> {
        let mut found = Found::default();
        walk_file(&format!("/{}", file.path), bytes, &mut |name, bytes| {
            let lower = name.to_ascii_lowercase();
            if lower.ends_with(".brk") {
                found.writes.push((name.to_string(), clip::read(&bytes).with_context(|| name.to_string())?));
            } else if lower.ends_with(".btk") || lower.ends_with(".btp") {
                found.moves.push((name.to_string(), clip::read(&bytes).with_context(|| name.to_string())?));
            } else if super::native_data::is_model_file(&bytes) {
                found.models.push(hit_record::model_stem(name));
            }
            Ok(())
        })?;
        Ok(found)
    };
    let order = walked_files(files);
    let mut written = Written::default();
    // The models of each file, in `order`.
    let mut models: Vec<Vec<String>> = Vec::with_capacity(order.len());
    let mut take = |found: Found| {
        found.writes.iter().for_each(|(name, clip)| written.add(name, clip));
        found.moves.iter().for_each(|(name, clip)| written.add_moves(name, clip));
        models.push(found.models);
    };
    // What a file holds of these is next to nothing.
    each_in_order(&order, room, read, &find, &|_| 0, &mut take, &mut |share| tell(share * NAMES_SHARE))?;
    // Every asked model read once before the cook (hit_record.rs TWINS: the near and far twins, the bloom twins).
    let asked = hit_record::twins_asked(models.iter().flatten());
    let holding: Vec<_> = order.into_iter().zip(&models).filter(|(_, held)| held.iter().any(|m| asked.contains(m))).map(|(file, _)| file).collect();
    let find = |file: &super::PakFile, bytes: Vec<u8>| -> Result<Vec<(String, super::model_ir::ModelIr)>> {
        let mut found = Vec::new();
        walk_file(&format!("/{}", file.path), bytes, &mut |name, bytes| {
            if super::native_data::is_model_file(&bytes) && asked.contains(&hit_record::model_stem(name)) {
                found.extend(hit_record::twins_read(&bytes).map(|ir| (name.to_string(), ir)));
            }
            Ok(())
        })?;
        Ok(found)
    };
    hit_record::twins_begin();
    let held = |found: &Vec<(String, super::model_ir::ModelIr)>| found.iter().flat_map(|(_, ir)| &ir.records).map(|r| r.len() as u64).sum();
    each_in_order(&holding, room, read, &find, &held, &mut |found| found.iter().for_each(|(name, ir)| hit_record::twins_put(name, ir)),
        &mut |share| tell(NAMES_SHARE + share * (1.0 - NAMES_SHARE)))?;
    *WRITTEN.lock().unwrap_or_else(|e| e.into_inner()) = Some(written.into());
    Ok(())
}

/// How much of the time before the cook its first way through the files takes (prepare_written_files).
const NAMES_SHARE: f64 = 0.4;

/// A mod's conversion: the texts its models name, by file name (`v<hash>.hlsl`, `p<hash>.hlsl`), which the host builds when
/// the mod didn't bring them; and pixel programs the mod wrote, by material name.
pub static MOD_TEXTS: std::sync::Mutex<Option<std::collections::BTreeMap<String, String>>> = std::sync::Mutex::new(None);
pub static MOD_WRITTEN: std::sync::Mutex<Option<std::collections::BTreeMap<String, String>>> = std::sync::Mutex::new(None);

/// program_table.cpp's flags of a program, as tools/dev/compile_programs.py derives them for the game's own: 1 a vertex
/// program reads world_ values, 2 a pixel program is lit (includes program_lit.hlsli), 4 it sums the key light (light 0)
/// itself. The game reads them for a mod's programs from `flags.tsv` beside their texts (cook_plan).
pub const FLAG_READS_WORLD: u32 = 1;
pub const FLAG_LIT: u32 = 2;
pub const FLAG_SUMS_KEY: u32 = 4;

pub fn text_flags(pixel: bool, text: &str) -> u32 {
    if !pixel {
        return if text.contains("world_") { FLAG_READS_WORLD } else { 0 };
    }
    let lit = if text.contains("program_lit.hlsli") { FLAG_LIT } else { 0 };
    let keyed = ["light_term(i.lit_light, 0u", "enh_add_light(i.lit_light, 0u", "pbr_add_light(i.lit_light, 0u"].iter().any(|w| text.contains(w));
    let written_lit = text.lines().any(|line| {
        let words: Vec<&str> = line.trim_start().trim_start_matches('#').split_whitespace().collect();
        line.trim_start().starts_with('#') && words.len() >= 3 && words[0] == "define" && words[1] == "NATIVE_LIT" && words[2] == "1"
    });
    lit | if keyed || written_lit { FLAG_SUMS_KEY } else { 0 }
}

/// The texture coordinates a vertex text reads, by its `#define NATIVE_COORDS n`; 0 for a generated one.
pub fn text_coords(text: &str) -> u32 {
    text.lines()
        .find_map(|line| {
            let t = line.trim_start();
            let words: Vec<&str> = t.trim_start_matches('#').split_whitespace().collect();
            (t.starts_with('#') && words.len() >= 3 && words[0] == "define" && words[1] == "NATIVE_COORDS").then(|| words[2].parse().ok()).flatten()
        })
        .unwrap_or(0)
}

/// A form's texts as the file will name them: a mod's own pixel program in place of the plain form's, each text noted for a
/// mod's conversion.
pub fn finish_text(material: &str, form: Form, t: &mut Text) {
    if form == Form::default() {
        if let Some(words) = MOD_WRITTEN.lock().unwrap_or_else(|e| e.into_inner()).as_ref().and_then(|w| w.get(material)) {
            t.pixel = words.clone();
        }
    }
    if let Some(texts) = MOD_TEXTS.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        texts.insert(format!("v{:016x}.hlsl", text_hash(&t.vertex)), t.vertex.clone());
        texts.insert(format!("p{:016x}.hlsl", text_hash(&t.pixel)), t.pixel.clone());
    }
}

/// A layout material's program (material_layout::programs) as a material. Registers can hold anything a layout animation
/// writes, so they stay unknown to the range analysis.
pub fn material_from_program(p: &super::material::LayoutProgram) -> MaterialIr {
    let mut m = MaterialIr { name: String::new(), has_stage_colors: true, ..MaterialIr::default() };
    m.pixel_stage_count = p.stages.len() as u32;
    m.channel_count = u32::from(p.channel_count);
    for s in &p.stages {
        let mut warp = [0u8; 9];
        warp.copy_from_slice(&s[25..34]);
        m.stages.push(StageIr {
            coord: s[0],
            map: s[1],
            channel: s[2],
            color_in: [s[3], s[4], s[5], s[6]],
            color_op: s[7],
            color_bias: s[8],
            color_scale: s[9],
            color_clamp: s[10],
            color_out: s[11],
            alpha_in: [s[12], s[13], s[14], s[15]],
            alpha_op: s[16],
            alpha_bias: s[17],
            alpha_scale: s[18],
            alpha_clamp: s[19],
            alpha_out: s[20],
            raster_swap: s[21],
            texture_swap: s[22],
            color_constant: s[23],
            alpha_constant: s[24],
            warp,
        });
    }
    for g in &p.generators {
        // Normalized coding: mode, projective, position or normal source; row; the matrix place.
        let row = g[1] & 15;
        let projective = g[0] & 4 != 0;
        let source = match row {
            13 => 0,
            14 => 1,
            5..=12 => row - 1,
            2 => 19,
            n => n,
        };
        m.coords.push(CoordIr { kind: u8::from(!projective), source: if source >= 19 { source + 13 } else { source }, matrix: if g[2] == 60 { NONE } else { u32::from(g[2].saturating_sub(30) / 3) } });
    }
    // The four channels are enabled by nothing here; the first two read the material sources the layout names.
    for c in 0..4 {
        m.channels[c] = ChannelIr {
            enable: 0,
            material_source: if c < 2 { p.channel_sources[c] } else { 0 },
            ambient_source: 0,
            light_mask: 0,
            diffuse: 0,
            attenuation: 1,
        };
    }
    m.swaps = p.swaps;
    m.warp_orders = p.orders.clone();
    (m.alpha_comp0, m.alpha_op, m.alpha_comp1) = (p.alpha[0], p.alpha[1], p.alpha[2]);
    m
}

/// Registers a layout's materials and animations can write: unknown.
pub fn layout_registers() -> Registers {
    Registers { color: [Range::UNKNOWN; 3], alpha: [Range::UNKNOWN; 3], alpha_refs: false }
}

/// The first 64 bits of a text's SHA-1: how the store names a program.
pub fn text_hash(text: &str) -> u64 {
    use sha1::{Digest, Sha1};
    let mut hash = Sha1::new();
    hash.update(text.replace('\r', "").as_bytes());
    let d = hash.finalize();
    u64::from_le_bytes(d[..8].try_into().unwrap())
}

/// The replacing passes a model can be drawn under (P-309): each draws the model's materials with values of its own, so a
/// model has their forms only when something declares it is drawn under them: the game's draw site that draws it
/// (DRAW_SITES), or the content itself (a glTF's `extras.nebula.passes`, ModelIr::passes).
/// The player's draw (PlayerModel): its light, the reflection's alpha and its opacity.
pub const PASSES_PLAYER: u8 = 1 << 0;
/// The flexible sphere's shape callback (FlexibleSphere): the flexible coordinates.
pub const PASSES_FLEXIBLE: u8 = 1 << 1;
/// The search light's cone (MarioSearchLight): its own values in place of material 0's (replace 2 to 4).
pub const PASSES_SEARCH_LIGHT: u8 = 1 << 2;
/// The names of the passes as content declares them (`extras.nebula.passes`), with their bits.
pub const PASS_NAMES: [(&str, u8); 3] = [("player", PASSES_PLAYER), ("flexible", PASSES_FLEXIBLE), ("search_light", PASSES_SEARCH_LIGHT)];

/// The game's player models: PlayerModel draws them under the player's passes.
const REPLACED_MODELS: [&str; 29] = [
    "Mario", "Luigi", "MarioHandL", "MarioHandR", "MarioFace", "LuigiFace", "MarioShadow", "LuigiShadow", "IceMario", "IceLuigi",
    "IceMarioHandL", "IceMarioHandR", "InvincibleMarioHandL", "InvincibleMarioHandR", "InvincibleMario", "InvincibleLuigi",
    "BeeMario", "BeeLuigi", "HopperMario", "HopperLuigi", "BoneMario", "BoneLuigi", "SearchLightCone", "FlexibleSphere",
    "FlexibleSandPlanetParts", "ScaleDownRelayPlanet", "GhostMario", "GhostLuigi", "Koura",
];

/// The models the flexible sphere's shape callback draws.
const FLEXIBLE_MODELS: [&str; 3] = ["FlexibleSphere", "FlexibleSandPlanetParts", "ScaleDownRelayPlanet"];

/// The game's draw sites that draw a disc model under replacing passes, by the model's file name.
const DRAW_SITES: [(u8, &[&str]); 3] =
    [(PASSES_PLAYER, &REPLACED_MODELS), (PASSES_FLEXIBLE, &FLEXIBLE_MODELS), (PASSES_SEARCH_LIGHT, &["SearchLightCone"])];

/// The replacing passes a model is drawn under: what its content declares and what the game's draw sites declare for its
/// name (a mod's model under a disc model's name is drawn by the same site). `stem` is its file name without extension.
pub fn passes_of(stem: &str, ir: &ModelIr) -> u8 {
    DRAW_SITES.iter().filter(|(_, names)| names.iter().any(|n| n.eq_ignore_ascii_case(stem))).fold(ir.passes, |p, (bit, _)| p | bit)
}

/// Every form a material of a model cooks: its own, lit if it has lights or reads a normal, and those of the replacing
/// passes the model is drawn under (`passes`, passes_of).
pub fn forms_of(passes: u8, m: &MaterialIr, index: usize) -> Result<Vec<Form>> {
    let lit = has_lit_form(m)?;
    let with_lit = |out: &mut Vec<Form>, f: Form, needs: bool| {
        out.push(f);
        if needs {
            out.push(Form { lit: true, ..f });
        }
    };
    let mut out = Vec::new();
    with_lit(&mut out, Form::default(), lit);
    if passes & PASSES_FLEXIBLE != 0 {
        with_lit(&mut out, Form { pass: PASS_FLEXIBLE_COORDINATES, ..Form::default() }, has_lit_form(&with_pass(m, PASS_FLEXIBLE_COORDINATES))?);
    }
    if passes & PASSES_PLAYER != 0 {
        // The alpha lists can stand over a replacing pass (PlayerModel flags 2 and 11), the light list over anything drawn plainly.
        for pass in [0, PASS_PLAYER_LIGHT, PASS_REFLECTION_ALPHA, PASS_PLAYER_OPACITY] {
            // Opacity reads texture 0: a material with none (the shadow models) never draws under it.
            if pass == PASS_PLAYER_OPACITY && (m.coords.is_empty() || m.textures.is_empty()) {
                continue;
            }
            let lit = has_lit_form(&with_pass(m, pass))?;
            if pass != 0 {
                with_lit(&mut out, Form { pass, ..Form::default() }, lit);
            }
            with_lit(&mut out, Form { replace: 1, pass, ..Form::default() }, false);
            with_lit(&mut out, Form { replace: 5, pass, ..Form::default() }, false);
            with_lit(&mut out, Form { normal_coord: true, pass, ..Form::default() }, lit);
            if pass == PASS_PLAYER_LIGHT {
                with_lit(&mut out, Form { pass, fog_linear: true, ..Form::default() }, lit);
                with_lit(&mut out, Form { normal_coord: true, pass, fog_linear: true, ..Form::default() }, lit);
            }
        }
    }
    if passes & PASSES_SEARCH_LIGHT != 0 && index == 0 {
        for replace in 2..=4 {
            with_lit(&mut out, Form { replace, ..Form::default() }, light_terms_any(m));
        }
    }
    Ok(out)
}

/// What a track can hold: an empty one writes 0, one entry its value.
fn track_range(c: &ClipIr, t: &Track) -> Range {
    let (at, n) = (t.at as usize, t.count as usize);
    let value = |i: usize| c.values[at + i];
    if n < 2 {
        return Range::one(if n == 0 { 0.0 } else { value(0) });
    }
    let stride = t.stride as usize;
    if stride < 3 {
        return (0..n).map(|i| Range::one(value(i))).reduce(Range::hull).unwrap_or(Range::one(0.0));
    }
    let mut r = Range::one(value(1));
    for k in 0..n {
        r = r.hull(Range::one(value(k * stride + 1)));
        if k + 1 < n {
            // Hermite between two keys: fine samples, and a margin of one step for what falls between them.
            let (t0, v0, m0) = (value(k * stride), value(k * stride + 1), value(k * stride + stride - 1));
            let (t1, v1, m1) = (value((k + 1) * stride), value((k + 1) * stride + 1), value((k + 1) * stride + 2));
            let d = t1 - t0;
            for i in 1..32 {
                let x = i as f32 / 32.0;
                let (x2, x3) = (x * x, x * x * x);
                let v = v0 * (2.0 * x3 - 3.0 * x2 + 1.0) + m0 * d * (x3 - 2.0 * x2 + x) + v1 * (-2.0 * x3 + 3.0 * x2) + m1 * d * (x3 - x2);
                r = r.hull(Range::one(v));
            }
        }
    }
    Range(r.0 - 1.0, r.1 + 1.0)
}

/// A file's archive, as clips and the models they move share it: the path up to its `.arc`, else its folder.
fn archive_of(file: &str) -> String {
    let file = file.trim_start_matches('/').to_ascii_lowercase();
    let end = file.find(".arc").map(|at| at + 4).or_else(|| file.rfind('/')).unwrap_or(0);
    file[..end].to_string()
}

/// An archive's own name, which is its model's.
fn archive_stem(file: &str) -> String {
    let archive = archive_of(file);
    let name = archive.rsplit('/').next().unwrap_or(&archive);
    name.strip_suffix(".arc").unwrap_or(name).to_string()
}

/// A track's value at its first or its last key.
fn track_end(c: &ClipIr, t: &Track, last: bool) -> f32 {
    let (stride, value) = (usize::from(t.stride), usize::from(t.stride >= 3));
    let key = if last { (t.count as usize).saturating_sub(1) } else { 0 };
    match t.count {
        0 => 0.0,
        1 => c.values[t.at as usize],
        _ => c.values[t.at as usize + key * if stride < 3 { 1 } else { stride } + value],
    }
}

/// What register animations can write, by material name: every animation of the game, because an actor can play another
/// archive's. Colour and alpha of registers 0 to 2.
#[derive(Default, Clone)]
pub struct Written(HashMap<Vec<u8>, [[Option<Range>; 2]; 3]>, bool, HashMap<(String, Vec<u8>), super::pbr_pack::finished::Moves>, HashMap<(String, Vec<u8>), TurnedOn>,
    HashMap<(String, Vec<u8>), std::collections::BTreeSet<(u8, u32)>>);

/// What the clip that turns a part of the Observatory on (REVIVAL) gives one of its materials: registers C0 to C2 and
/// constants K0 to K3 at its first frame and its last, in steps of 1/255; None where it leaves one alone.
type TurnedOn = [Option<[[f32; 4]; 2]>; 7];

/// The clip a part of the Observatory comes on with; the game holds it at its first frame until the player has the star.
const REVIVAL: &str = "revival.brk";

impl Written {
    /// For materials cooked apart from the game's whole set (a mod's): any animation may write any register.
    pub fn unknown() -> Written {
        Written(HashMap::new(), true, HashMap::new(), HashMap::new(), HashMap::new())
    }
    /// What the texture matrix and pattern clips of an archive move, by material: `file` any file of the archive.
    pub fn add_moves(&mut self, file: &str, c: &ClipIr) {
        for (e, t) in c.targets.iter().enumerate() {
            if let (clip::KIND_PATTERN, Some(track)) = (c.kind, c.tracks.get(e)) {
                let named = c.indices.iter().skip(track.at as usize).take(track.count as usize);
                self.4.entry((archive_stem(file), t.name.clone())).or_default().extend(named.map(|&n| (t.slot, n)));
            }
            let of = self.2.entry((archive_of(file), t.name.clone())).or_default();
            let bit = 1u16.checked_shl(u32::from(t.slot)).unwrap_or(0);
            match c.kind {
                clip::KIND_TEXTURE_MATRICES => of.matrices |= bit,
                clip::KIND_PATTERN => of.maps |= bit,
                _ => {}
            }
        }
    }
    pub fn moves(&self, file: &str, material: &str) -> super::pbr_pack::finished::Moves {
        self.2.get(&(archive_of(file), material.as_bytes().to_vec())).copied().unwrap_or_default()
    }
    pub fn add(&mut self, file: &str, c: &ClipIr) {
        if c.kind != KIND_REGISTERS {
            return;
        }
        if file.to_ascii_lowercase().ends_with(REVIVAL) {
            for (e, target) in c.targets.iter().enumerate() {
                let slot = usize::from(target.slot) + if e < c.first_count as usize { 0 } else { 3 };
                if (e < c.first_count as usize && target.slot >= 3) || slot >= 7 {
                    continue;
                }
                let ends = [false, true].map(|last| [0, 1, 2, 3].map(|k| track_end(c, &c.tracks[e * 4 + k], last)));
                self.3.entry((archive_stem(file), target.name.clone())).or_default()[slot] = Some(ends);
            }
        }
        for e in 0..c.first_count as usize {
            let target = &c.targets[e];
            let slot = target.slot as usize;
            if slot >= 3 {
                continue;
            }
            let row = self.0.entry(target.name.clone()).or_default();
            for k in 0..4 {
                let r = track_range(c, &c.tracks[e * 4 + k]);
                let r = Range(r.0 / 255.0, r.1 / 255.0);
                let at = &mut row[slot][usize::from(k == 3)];
                *at = Some(at.map_or(r, |o| o.hull(r)));
            }
        }
    }
    /// The model as the player has it for the rest of the game: a paint its file holds turned off, every colour the clip
    /// raises standing where the clip begins (the Observatory's centre at no star: constant 0), at the clip's end. What
    /// the tracer reads of a surface is cooked from it, its colour and its program's own values alike, so that the game's
    /// lit values change nothing and its dark ones darken. Cooked dark, the lit ones were eight times the colour: lime.
    pub fn turned_on<'a>(&self, model: &str, ir: &'a ModelIr) -> std::borrow::Cow<'a, ModelIr> {
        const NEAR: f32 = 8.0; // steps of 1/255 a value may stand off the clip's first frame
        const RISE: f32 = 40.0; // and has to rise by, to be one the clip turns on
        let most = |c: &[f32; 4]| c[0].max(c[1]).max(c[2]);
        let mut out = std::borrow::Cow::Borrowed(ir);
        for (i, m) in ir.materials.iter().enumerate() {
            let Some(row) = self.3.get(&(model.to_ascii_lowercase(), m.name.as_bytes().to_vec())) else { continue };
            let held = |n: usize| if n < 3 { m.registers[n].map(f32::from) } else { m.constants[n - 3].map(f32::from) };
            let raised: Vec<(usize, [f32; 4], [f32; 4])> =
                (0..7).filter_map(|n| row[n].map(|[first, last]| (n, first, last))).filter(|(_, first, last)| most(last) >= most(first) + RISE).collect();
            let off = |(n, first, _): &(usize, [f32; 4], [f32; 4])| (0..3).all(|k| (held(*n)[k] - first[k]).abs() <= NEAR);
            if raised.is_empty() || !raised.iter().all(off) {
                continue; // nothing is raised, or its file has it on
            }
            let m = &mut out.to_mut().materials[i];
            for (n, _, last) in raised {
                for k in 0..4 {
                    let v = last[k].round();
                    if n < 3 { m.registers[n][k] = v.clamp(-1024.0, 1023.0) as i16 } else { m.constants[n - 3][k] = v.clamp(0.0, 255.0) as u8 }
                }
            }
        }
        out
    }
    /// `m`, a material of `model`, with each other picture its pattern clips give one of its maps (`textures` in the model).
    pub fn swapped(&self, model: &str, m: &MaterialIr, textures: usize) -> Vec<MaterialIr> {
        let Some(named) = self.4.get(&(model.to_ascii_lowercase(), m.name.as_bytes().to_vec())) else { return Vec::new() };
        let mut out = Vec::new();
        for &(slot, n) in named {
            if (n as usize) < textures && m.textures.get(usize::from(slot)).is_some_and(|own| *own != n) {
                let mut other = m.clone();
                other.textures[usize::from(slot)] = n;
                out.push(other);
            }
        }
        out
    }
    pub fn registers(&self, m: &MaterialIr) -> Registers {
        let mut out = Registers::of(m);
        if self.1 {
            return Registers { color: [Range::UNKNOWN; 3], alpha: [Range::UNKNOWN; 3], alpha_refs: true };
        }
        if let Some(row) = self.0.get(m.name.as_bytes()) {
            for r in 0..3 {
                if let Some(v) = row[r][0] {
                    out.color[r] = out.color[r].hull(v);
                }
                if let Some(v) = row[r][1] {
                    out.alpha[r] = out.alpha[r].hull(v);
                }
            }
        }
        out
    }
}

fn walk_partition_files(files: &[super::PakFile], read: &mut dyn FnMut(&super::PakFile) -> Result<Vec<u8>>,
    visit: &mut dyn FnMut(&str, Vec<u8>) -> Result<()>) -> Result<()> {
    for file in walked_files(files) {
        walk_file(&format!("/{}", file.path), read(file)?, visit)?;
    }
    Ok(())
}

/// The partition's files that can hold a model or an animation, in disc order, so a reader of the source reads forwards.
fn walked_files(files: &[super::PakFile]) -> Vec<&super::PakFile> {
    let mut order: Vec<_> = files
        .iter()
        .filter(|file| {
            let lower = file.path.to_ascii_lowercase();
            [".arc", ".szs", ".bdl", ".bmd", ".brk"].iter().any(|ending| lower.ends_with(ending))
        })
        .collect();
    order.sort_by_key(|f| f.offset);
    order
}

/// One file given to `visit`, expanded; an archive's members each by itself, archives inside it too.
fn walk_file(name: &str, mut bytes: Vec<u8>, visit: &mut dyn FnMut(&str, Vec<u8>) -> Result<()>) -> Result<()> {
    if archive::is_compressed(&bytes) {
        bytes = archive::expand(&bytes)?;
    }
    if archive::is_archive(&bytes) {
        for member in archive::members(&bytes)? {
            let file = member.path.rsplit('/').next().unwrap_or(&member.path);
            walk_file(&format!("{name}/{file}"), member.bytes, visit)?;
        }
        return Ok(());
    }
    visit(name, bytes)
}

/// Every model, archive member and animation of a disc's game partition, as the cook meets them. `input` is what
/// `nebula-import import` takes: a disc image or an emulator's extraction (a cooked game.pak holds cooked models, not
/// the disc's).
pub(super) fn walk_files(input: &Path, visit: &mut dyn FnMut(&str, Vec<u8>) -> Result<()>) -> Result<()> {
    let mut partition = crate::Partition::open(input)?;
    partition.read_files(|system, read| walk_partition_files(&pak_files(system.fst())?, read, visit))
}

/// Whether a mesh names its matrix per vertex.
pub fn mesh_skinned(ir: &ModelIr, m: &MaterialIr) -> bool {
    ir.shapes.get(m.mesh as usize).is_some_and(|s| s.groups.iter().any(|g| g.attributes & ATTR_MATRIX != 0))
}

/// Every form's texts of a model's materials, as model_write cooks them: (material, form, texts). `stem` is the model's
/// file name without its extension.
fn model_texts(name: &str, stem: &str, ir: &ModelIr, written: &Written) -> Result<Vec<(usize, Form, Text)>> {
    let mut out = Vec::new();
    for (i, m) in ir.materials.iter().enumerate() {
        let registers = written.registers(m);
        for form in forms_of(passes_of(stem, ir), m, i)? {
            let t = generate(m, form, mesh_skinned(ir, m), &registers).with_context(|| format!("{name} material {} form {form:?}", m.name))?;
            out.push((i, form, t));
        }
    }
    Ok(out)
}

/// `nebula-import programs DISC OUT`: every text of the game in OUT/v<hash>.hlsl and p<hash>.hlsl, and OUT/forms.tsv naming
/// each model's material forms. tools/dev/build_programs.py compiles them.
pub fn write_set(input: &Path, output: &Path) -> Result<()> {
    std::fs::create_dir_all(output)?;
    let mut written = Written::default();
    walk_files(input, &mut |name, bytes| {
        if name.to_ascii_lowercase().ends_with(".brk") {
            written.add(name, &clip::read(&bytes).with_context(|| name.to_string())?);
        }
        Ok(())
    })?;
    let mut table = BufWriter::new(File::create(output.join("forms.tsv"))?);
    let mut seen = HashSet::new();
    let mut stats = Stats::default();
    let emit = |text: &str, prefix: char, seen: &mut HashSet<(char, u64)>| -> Result<u64> {
        let hash = text_hash(text);
        if seen.insert((prefix, hash)) {
            std::fs::write(output.join(format!("{prefix}{hash:016x}.hlsl")), text)?;
        }
        Ok(hash)
    };
    walk_files(input, &mut |name, bytes| {
        if bytes.starts_with(b"RLYT") && bytes.get(4..6) != Some(&[255, 254][..]) {
            for (i, program) in super::material::layout::file_programs(&bytes).with_context(|| name.to_string())?.iter().enumerate() {
                let m = material_from_program(program);
                let t = generate(&m, Form::default(), false, &layout_registers()).with_context(|| format!("{name} layout program {i}"))?;
                let (v, p) = (emit(&t.vertex, 'v', &mut seen)?, emit(&t.pixel, 'p', &mut seen)?);
                writeln!(table, "{name}\t{i}\t0\t0\t0\t{v:016x}\t{p:016x}\t{}\t{}\t0\t0", t.vertex_rows.len(), t.pixel_rows.len())?;
            }
            return Ok(());
        }
        let source = Source::of(&bytes);
        if source == Source::Table {
            return Ok(());
        }
        let ir = read_file(&bytes, source, &mut stats).with_context(|| name.to_string())?;
        let stem = name.rsplit('/').next().unwrap_or(name);
        let stem = stem.split('.').next().unwrap_or(stem);
        for (i, form, t) in model_texts(name, stem, &ir, &written)? {
            let (v, p) = (emit(&t.vertex, 'v', &mut seen)?, emit(&t.pixel, 'p', &mut seen)?);
            writeln!(table, "{name}\t{i}\t{}\t{}\t{}\t{v:016x}\t{p:016x}\t{}\t{}\t{}\t{}", form.replace, u8::from(form.normal_coord), u8::from(form.lit), t.textures.len(), u8::from(t.alpha_test), form.pass, u8::from(form.fog_linear))?;
        }
        Ok(())
    })?;
    // The store's own model, which no disc file holds: the placeholder a mod's missing class draws (cook/mod.rs
    // write_store places it).
    let name = format!("/{}/{}", super::PLACEHOLDER_ARCHIVE, super::PLACEHOLDER_MODEL);
    for (i, form, t) in model_texts(&name, super::PLACEHOLDER_STEM, &super::placeholder_ir()?, &written)? {
        let (v, p) = (emit(&t.vertex, 'v', &mut seen)?, emit(&t.pixel, 'p', &mut seen)?);
        writeln!(table, "{name}\t{i}\t{}\t{}\t{}\t{v:016x}\t{p:016x}\t{}\t{}\t{}\t{}", form.replace, u8::from(form.normal_coord), u8::from(form.lit), t.textures.len(), u8::from(t.alpha_test), form.pass, u8::from(form.fog_linear))?;
    }
    table.flush()?;
    println!("{} texts", seen.len());
    Ok(())
}

#[cfg(test)]
mod fold_tests {
    use super::combine_text;

    #[test]
    fn a_stage_writes_no_term_that_folds() {
        let z3 = "float3(0.0, 0.0, 0.0)";
        let one3 = "float3(1.0, 1.0, 1.0)";
        // The lerp of zeros and the zero added (P-303's p0c5b5ae9): nothing but the zero.
        assert_eq!(combine_text(z3, false, z3, z3, "t.rgb", "", "", z3), format!("({z3})"));
        // lerp(0, b, c) is b * c; b where c is one; c where b is one.
        assert_eq!(combine_text(z3, false, z3, "ras.rgb", "t.rgb", "", "", z3), "(ras.rgb * t.rgb)");
        assert_eq!(combine_text("prev.rgb", false, z3, one3, "t.rgb", "", "", z3), "(prev.rgb + t.rgb)");
        assert_eq!(combine_text(z3, false, z3, "k.rgb", one3, "", "", z3), "(k.rgb)");
        // lerp(a, b, 0) and lerp(a, a, c) are a.
        assert_eq!(combine_text("0.0", false, "ras.a", "0.0", "0.0", "", "", "0.0"), "(ras.a)");
        assert_eq!(combine_text("0.0", false, "t.a", "t.a", "ka", "", "", "0.0"), "(t.a)");
        // A difference from zero keeps its sign; bias and scale stay where they were.
        assert_eq!(combine_text("0.0", true, "0.0", "t.a", "ras.a", "", "", "0.0"), "(-(t.a * ras.a))");
        assert_eq!(combine_text("prev.rgb", false, "t.rgb", "r0.rgb", "k.rgb", " - 128.0 / 255.0", " * 2.0", z3),
                   "(prev.rgb + lerp(t.rgb, r0.rgb, k.rgb) - 128.0 / 255.0) * 2.0");
        // Nothing mixed: d alone.
        assert_eq!(combine_text("r1.rgb", true, z3, z3, "t.rgb", "", " * 0.5", z3), "(r1.rgb) * 0.5");
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The Observatory's centre (astrobasecentera's pink and white): its file holds the colour turned off, its archive's
    /// revival clip raises it. The tracer's record and program are cooked from the clip's end; a file that holds it lit, a
    /// clip of another name or of another model's archive changes nothing.
    #[test]
    fn a_part_that_comes_on_is_cooked_lit() {
        let clip = |constant: u8, last: f32| ClipIr {
            kind: KIND_REGISTERS,
            frames: 119,
            second_count: 1,
            tracks: (0..4u32).map(|k| Track { count: 2, stride: 3, integer_keys: false, at: k * 6 }).collect(),
            targets: vec![clip::Target { name: b"pink".to_vec(), material: 0, slot: constant, center: [0.0; 3] }],
            values: (0..4).flat_map(|k| if k < 3 { [0.0, 0.0, 0.0, 119.0, last, 0.0] } else { [0.0, 255.0, 0.0, 119.0, 255.0, 0.0] }).collect(),
            ..ClipIr::default()
        };
        let model = |constant: u8| {
            let pink = MaterialIr { name: "pink".into(), constants: [[constant, constant, constant, 255], [255; 4], [255; 4], [255; 4]], ..MaterialIr::default() };
            ModelIr { materials: vec![pink, MaterialIr { name: "other".into(), ..MaterialIr::default() }], ..ModelIr::default() }
        };
        let mut written = Written::default();
        written.add("/ObjectData/Center.arc/Revival.brk", &clip(0, 127.0));
        written.add("/ObjectData/Lamp.arc/Active.brk", &clip(0, 200.0));
        let shown = |name: &str, file: u8| written.turned_on(name, &model(file)).materials.iter().map(|m| m.constants[0]).collect::<Vec<_>>();
        assert_eq!(shown("center", 0), [[127, 127, 127, 255], [0; 4]], "off in its file: as the clip leaves it");
        assert_eq!(shown("center", 126)[0], [126, 126, 126, 255], "lit in its file: the file's own");
        assert_eq!(shown("lamp", 0)[0], [0, 0, 0, 255], "a lamp that comes on now and then stays as its file has it");
        assert_eq!(shown("centertop", 0)[0], [0, 0, 0, 255], "another model");
        assert!(matches!(written.turned_on("center", &model(126)), std::borrow::Cow::Borrowed(_)), "no copy where nothing changes");
    }

    #[test]
    fn files_worked_on_side_by_side_are_taken_in_the_discs_order() {
        use super::super::PakFile;
        use std::sync::atomic::{AtomicU64, AtomicUsize, Ordering};
        // 120 files, the first of each ten the slowest to work on: whatever is ready first, the disc's order is kept.
        let files: Vec<PakFile> = (0..120).map(|n| PakFile { node: n, path: format!("f{n}.arc"), offset: 0, length: if n == 60 { 200 << 20 } else { 3 << 20 } }).collect();
        let order: Vec<&PakFile> = files.iter().collect();
        const ROOM: u64 = 96 << 20;
        let (read_bytes, taken_bytes, at_once, most) = (AtomicU64::new(0), AtomicU64::new(0), AtomicUsize::new(0), AtomicUsize::new(0));
        let work = |file: &PakFile, bytes: Vec<u8>| -> Result<usize> {
            most.fetch_max(at_once.fetch_add(1, Ordering::SeqCst) + 1, Ordering::SeqCst);
            std::thread::sleep(std::time::Duration::from_millis(if file.node % 10 == 0 { 12 } else { 1 }));
            at_once.fetch_sub(1, Ordering::SeqCst);
            anyhow::ensure!(bytes == file.node.to_le_bytes(), "another file's bytes");
            Ok(file.node)
        };
        let mut read = |file: &PakFile| {
            // What is read and not yet taken, three times its size with what its members take, leaves room for another
            // file when one is read, or it is that file's turn.
            let ahead = read_bytes.fetch_add(file.length, Ordering::SeqCst) - taken_bytes.load(Ordering::SeqCst);
            anyhow::ensure!(ahead == 0 || (ahead + file.length) * 3 <= ROOM, "{ahead} bytes wait to be taken");
            Ok(file.node.to_le_bytes().to_vec())
        };
        let (mut got, mut shares) = (Vec::new(), Vec::new());
        let held = |n: &usize| files[*n].length * 3;
        each_in_order(&order, ROOM, &mut read, &work, &held, &mut |n| { got.push(n); taken_bytes.fetch_add(files[n].length, Ordering::SeqCst); }, &mut |s| { shares.push(s); true }).unwrap();
        assert_eq!(got, (0..120).collect::<Vec<_>>());
        shares.dedup();  // the same share again while no file is ready
        shares.retain(|&s| s > 0.0); // and nothing yet, where the first file took a while
        assert!(shares.len() == 120 && shares.windows(2).all(|w| w[0] < w[1]) && shares[119] == 1.0);
        assert!(most.load(Ordering::SeqCst) > 1 || std::thread::available_parallelism().map_or(1, |n| n.get()) == 1, "one file at a time");

        // A file that does not read, one whose work fails and one whose work panics: each ends it at its turn, in its words.
        let said = |reads: usize, fails: usize, panics: usize, stop: usize| {
            let mut got = Vec::new();
            let error = each_in_order(&order, ROOM, &mut |f| if f.node == reads { bail!("no bytes") } else { Ok(Vec::new()) },
                &|f, _| if f.node == fails { bail!("not a file of the game") } else if f.node == panics { std::panic::resume_unwind(Box::new(())) } else { Ok(f.node) },
                &|_| 0, &mut |n| got.push(n), &mut |s| s < stop as f64 / 120.0).unwrap_err();
            (got.len(), error.to_string())
        };
        assert_eq!(said(30, 200, 200, 999), (30, "no bytes".to_string()));
        assert_eq!(said(200, 30, 20, 999), (20, "f20.arc could not be read".to_string()));
        assert_eq!(said(40, 30, 200, 999), (30, "not a file of the game".to_string()));
        let (taken, why) = said(200, 200, 200, 10);
        assert!(taken < 120 && why == "the import was cancelled", "{taken} {why}");
    }

    /// A cancel is heard while every file given out is still worked on, not only when one of them is done.
    #[test]
    fn a_cancel_is_heard_while_a_file_is_worked_on() {
        use super::super::PakFile;
        use std::sync::{Condvar, Mutex};
        let files: Vec<PakFile> = (0..3).map(|n| PakFile { node: n, path: format!("f{n}.arc"), offset: 0, length: 4 }).collect();
        let (cancelled, heard) = (Mutex::new(false), Condvar::new());
        // Each file takes until the cancel is heard; 20 s without it and the file ends by itself.
        let work = |_: &PakFile, _: Vec<u8>| -> Result<()> {
            drop(heard.wait_timeout_while(cancelled.lock().unwrap(), std::time::Duration::from_secs(20), |c| !*c).unwrap());
            Ok(())
        };
        let mut shares = Vec::new();
        let error = each_in_order(&files.iter().collect::<Vec<_>>(), 1 << 20, &mut |_| Ok(vec![0; 4]), &work, &|_| 0, &mut |_| {}, &mut |share| {
            shares.push(share);
            *cancelled.lock().unwrap() = true;
            heard.notify_all();
            false
        })
        .unwrap_err();
        assert_eq!((error.to_string().as_str(), shares), ("the import was cancelled", vec![0.0]), "asked with nothing done yet");
    }

    #[test]
    fn the_opacity_pass_gives_a_material_of_no_stage_a_stage_of_its_own() {
        // P-310: a material with no stage under the player's opacity pass read one stage past its list.
        let m = with_pass(&MaterialIr::default(), PASS_PLAYER_OPACITY);
        assert_eq!((m.pixel_stage_count, m.stages.len()), (1, 1));
        assert_eq!((m.stages[0].map, m.stages[0].color_in), (0, [8, 15, 15, 15]));
    }

    /// A material of one textured stage under `fog_kind` (model_ir FogIr: 2-7 perspective, 10-15 orthographic).
    fn fogged(fog_kind: u8) -> MaterialIr {
        let mut m = with_pass(&MaterialIr::default(), PASS_PLAYER_OPACITY);
        m.coords.push(Default::default());
        m.fog.kind = fog_kind;
        m
    }

    /// Perspective fog is radial: the pixel's distance is the length of its eye-space position, which the vertex stage
    /// hands on (the lit forms' lit_eye, else the fog's own fog_eye), never the depth along the view (SV_Position's w),
    /// which thins the fog at a wide picture's sides. Orthographic fog reads the console's depth, 1 - the host's
    /// reversed z. A material without fog carries no fog varying.
    #[test]
    fn fog_is_radial_and_orthographic_fog_reads_the_consoles_depth() {
        let registers = layout_registers();
        for kind in [2u8, 4, 5, 6, 7] {
            let t = generate(&fogged(kind), Form::default(), false, &registers).unwrap();
            assert!(t.pixel.contains("fog_amount(length(i.fog_eye), "), "type {kind}: {}", t.pixel);
            assert!(!t.pixel.contains("i.pos.w"), "type {kind}: no depth along the view");
            assert!(t.vertex.contains("o.fog_eye = p.eye;"), "type {kind}: {}", t.vertex);
            assert!(t.pixel.contains("float3 fog_eye : TEXCOORD") && t.vertex.contains("float3 fog_eye : TEXCOORD"));
            let lit = generate(&fogged(kind), Form { lit: true, ..Form::default() }, false, &registers).unwrap();
            assert!(lit.pixel.contains("fog_amount(length(i.lit_eye), "), "lit type {kind}: {}", lit.pixel);
            assert!(!lit.pixel.contains("fog_eye") && !lit.vertex.contains("fog_eye"), "a lit form has its eye already");
        }
        for kind in [10u8, 12, 15] {
            let t = generate(&fogged(kind), Form::default(), false, &registers).unwrap();
            assert!(t.pixel.contains(", 1.0 - i.pos.z), "), "type {kind}: {}", t.pixel);
            assert!(!t.pixel.contains("fog_eye") && !t.vertex.contains("fog_eye"), "type {kind}: no eye varying");
        }
        let plain = generate(&fogged(0), Form::default(), false, &registers).unwrap();
        assert!(!plain.pixel.contains("fog") && !plain.vertex.contains("fog_eye"), "{}", plain.pixel);
        // The player's light list's linear fog over a material cooked without any is radial too.
        let linear = generate(&fogged(0), Form { fog_linear: true, ..Form::default() }, false, &registers).unwrap();
        assert!(linear.pixel.contains("fog_amount(length(i.fog_eye), "), "{}", linear.pixel);
    }

    fn tested(alpha_comp0: u8, alpha_op: u8, alpha_comp1: u8, alpha_ref0: u8, alpha_ref1: u8) -> MaterialIr {
        MaterialIr { alpha_comp0, alpha_op, alpha_comp1, alpha_ref0, alpha_ref1, ..MaterialIr::default() }
    }

    #[test]
    fn shared_taps_only_for_the_same_plain_sample() {
        let mut lines: Vec<String> = [
            "    const float4 t = TEX(1).Sample(SAMP(1), i.uv1).rgba;",
            "    const float4 t = TEX(1).Sample(SAMP(1), i.uv1 / float2(2.0, 1.0)).rgba;",
            "    const float4 t = TEX(2).Sample(SAMP(2), warped).rgba;",
            "    const float4 t = TEX(1).Sample(SAMP(1), i.uv12).rgba;",
            "    const float4 t = TEX(1).Sample(SAMP(1), i.uv1).rgba;",
            "    const float4 t = TEX(2).Sample(SAMP(2), warped).rgba;",
            "    const float4 t = TEX(1).Sample(SAMP(1), (i.uv1 * m[3].xy) / m[4].zw).rgba;",
        ]
        .iter()
        .map(|l| l.to_string())
        .collect();
        lines.push("    const float4 t = TEX(1).Sample(SAMP(1), (i.uv1 * m[3].xy) / m[4].zw).rgba;".to_string());
        lines.push("    const float4 t = TEX(3).Sample(SAMP(3), (texel * m[3].xy) / m[4].zw).rgba;".to_string());
        lines.push("    const float4 t = TEX(3).Sample(SAMP(3), (texel * m[3].xy) / m[4].zw).rgba;".to_string());
        let taps = shared_taps(&mut lines);
        assert_eq!(
            taps,
            vec![
                "    const float4 tap0 = TEX(1).Sample(SAMP(1), i.uv1);".to_string(),
                "    const float4 tap1 = TEX(1).Sample(SAMP(1), (i.uv1 * m[3].xy) / m[4].zw);".to_string(),
            ]
        );
        assert_eq!(lines[0], "    const float4 t = tap0.rgba;");
        assert_eq!(lines[4], lines[0]);
        // A coordinate made of the varying and the material's rows, taken twice, is one tap (P-303, p0264e6cf).
        assert_eq!(lines[6], "    const float4 t = tap1.rgba;");
        assert_eq!(lines[7], lines[6]);
        // A divided coordinate, another varying and a warp stay as they were; so does what reads a stage's own value.
        for i in [1, 2, 3, 5, 8, 9] {
            assert!(!lines[i].contains("tap"), "{}", lines[i]);
        }
    }

    /// Every program text of the placeholder model is in the program set the runtime is built with: without them a mod's
    /// missing class drew nothing (ledger N-2022). Its material is in no animation, so any cook's registers are these.
    #[test]
    fn the_placeholder_programs_are_in_the_set() {
        let table = include_str!("../../../../runtime/src/render/programs/table.tsv");
        let set: HashSet<&str> = table.lines().filter_map(|l| l.split('\t').nth(1)).collect();
        let ir = super::super::placeholder_ir().unwrap();
        let texts = model_texts("placeholder", super::super::PLACEHOLDER_STEM, &ir, &Written::default()).unwrap();
        assert!(!texts.is_empty());
        for (i, form, t) in texts {
            for text in [&t.vertex, &t.pixel] {
                let hash = format!("{:016x}", text_hash(text));
                assert!(set.contains(hash.as_str()), "material {i} form {form:?}: text {hash} is not in the program set");
            }
        }
    }

    #[test]
    fn a_form_describes_its_alpha_test_and_its_coordinates() {
        let mut m = tested(6, 0, 7, 128, 0);
        m.coords = vec![
            CoordIr { kind: 1, source: 4, matrix: NONE },
            CoordIr { kind: 1, source: 1, matrix: NONE },
            CoordIr { kind: 0, source: 0, matrix: NONE },
            CoordIr { kind: 1, source: 0, matrix: NONE },
            CoordIr { kind: 0, source: 5, matrix: NONE },
        ];
        let d = describe(&m, Form::default()).unwrap();
        assert_eq!((d.alpha_mode, d.alpha_cutoff), (ALPHA_GEQUAL, 128.0 / 255.0));
        // A mesh set through a transform; a normal (an environment); a position divided (a projection) and through
        // two rows (planar); a three-row coordinate of a mesh set is divided too (a projection).
        assert_eq!(&d.coord_from[..6], &[16, 2, 1, 1, 17, 0]);
        assert_eq!(&d.coord_kind[..6], &[COORD_KIND_UV, COORD_KIND_ENVIRONMENT, COORD_KIND_PROJECTION, COORD_KIND_PLANAR, COORD_KIND_PROJECTION, 0]);
        // The normal-coordinate form's coordinate 0 is the normal.
        let d = describe(&m, Form { normal_coord: true, ..Form::default() }).unwrap();
        assert_eq!((d.coord_from[0], d.coord_kind[0]), (2, COORD_KIND_ENVIRONMENT));
        // Each single compare by its name; the other reference left out by "and always" or "or never".
        assert_eq!(describe(&tested(4, 0, 7, 10, 0), Form::default()).unwrap().alpha_mode, ALPHA_GREATER);
        assert_eq!(describe(&tested(7, 0, 1, 0, 200), Form::default()).unwrap().alpha_cutoff, 200.0 / 255.0);
        assert_eq!(describe(&tested(3, 1, 0, 9, 0), Form::default()).unwrap().alpha_mode, ALPHA_LEQUAL);
        // A band of two references, an equality, a test that never draws: the program tests.
        assert_eq!(describe(&tested(4, 0, 1, 10, 200), Form::default()).unwrap().alpha_mode, ALPHA_PROGRAM);
        assert_eq!(describe(&tested(2, 0, 7, 10, 0), Form::default()).unwrap().alpha_mode, ALPHA_PROGRAM);
        assert_eq!(describe(&tested(0, 0, 7, 0, 0), Form::default()).unwrap().alpha_mode, ALPHA_PROGRAM);
        // Untested: both always, or "or" with an always.
        assert_eq!(describe(&tested(7, 0, 7, 0, 0), Form::default()).unwrap().alpha_mode, ALPHA_NONE);
        assert_eq!(describe(&tested(4, 1, 7, 10, 0), Form::default()).unwrap().alpha_mode, ALPHA_NONE);
        // Two compares that are one: the same twice; one every alpha passes; the looser of two "or"; one of a pair
        // under its other's bound.
        let one = |m: &MaterialIr| {
            let d = describe(m, Form::default()).unwrap();
            (d.alpha_mode, d.alpha_cutoff)
        };
        assert_eq!(one(&tested(6, 0, 6, 128, 128)), (ALPHA_GEQUAL, 128.0 / 255.0));
        assert_eq!(one(&tested(4, 0, 3, 0, 255)), (ALPHA_GEQUAL, 1.0 / 255.0));
        assert_eq!(one(&tested(6, 1, 6, 128, 200)), (ALPHA_GEQUAL, 128.0 / 255.0));
        assert_eq!(one(&tested(3, 0, 1, 100, 255)), (ALPHA_LEQUAL, 100.0 / 255.0));
        assert_eq!(one(&tested(6, 0, 3, 0, 255)), (ALPHA_NONE, 0.0));
        // A difference of two (xor) that is a band stays the program's.
        assert_eq!(one(&tested(6, 2, 6, 10, 200)).0, ALPHA_PROGRAM);
    }

    #[test]
    fn alpha_test_passes_only_when_every_value_does() {
        // "alpha >= 0" and always: every value.
        assert!(alpha_test_passes(&tested(6, 0, 7, 0, 0), (0, 256)));
        // "alpha > 0": 0 fails, unless the stages keep alpha at 1 or more.
        assert!(!alpha_test_passes(&tested(4, 0, 7, 0, 0), (0, 255)));
        assert!(alpha_test_passes(&tested(4, 0, 7, 0, 0), (1, 255)));
        // "alpha < 128" over an alpha that stays 255 (no stages): never; with "or always": every value.
        assert!(!alpha_test_passes(&tested(1, 0, 7, 128, 0), (255, 255)));
        assert!(alpha_test_passes(&tested(1, 1, 7, 128, 0), (255, 255)));
        // A compare answered both ways over the range is not folded, even where the two together always pass.
        assert!(!alpha_test_passes(&tested(1, 1, 4, 128, 127), (0, 256)));
        // Exclusive or of a pass and a fail; equivalence of two fails.
        assert!(alpha_test_passes(&tested(7, 2, 0, 0, 0), (0, 256)));
        assert!(alpha_test_passes(&tested(0, 3, 0, 0, 0), (0, 256)));
        assert!(!alpha_test_passes(&tested(7, 3, 0, 0, 0), (0, 256)));
        // Equal and not equal over a single value.
        assert!(alpha_test_passes(&tested(2, 0, 7, 200, 0), (200, 200)));
        assert!(alpha_test_passes(&tested(5, 0, 7, 10, 0), (20, 255)));
        assert!(!alpha_test_passes(&tested(5, 0, 7, 10, 0), (0, 255)));
    }
}
