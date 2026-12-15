//! Every material's opacity from its whole alpha program and its blend state (audit 02 §3.3.1, §11.2): its class
//! (OPAQUE, CUTOUT, BLEND, ADDITIVE, BLEND + CUTOUT, ADDITIVE + CUTOUT, and the two the census also found, LOGIC and
//! NEVER), what its final alpha reads, and, where the alpha test's answer is a function of one map's texel alpha alone,
//! that function: the input an opacity micromap is baked from (omm_bake.rs).
//!
//! The final alpha is followed symbolically through the material's stages as programs.rs writes them (the alpha the
//! raster tests is the last stage's alpha register, through low8; prev starts at 1; the registers start at the
//! material's register colours). An input is *varying* when it changes across a draw's pixels (a map's texel, the
//! vertex alpha where the mesh's vertices disagree, lit alpha, a konst or register a clip can drive) and *constant*
//! otherwise. The census's cases (§11.2):
//!  - C-01: tests alpha, not blended, drawn on a mesh of more than one matrix (the skinned path);
//!  - C-03: tests alpha by a compare that is not one GREATER or GEQUAL step;
//!  - C-04: a GREATER/GEQUAL cutout whose alpha is not exactly its base map's texel alpha (C-15 when lit alpha is why);
//!  - C-05: tests alpha and is blended (drawn translucent).

use super::model_ir::{MaterialIr, ModelIr, ShapeIr, ATTR_COLOR0, NONE};
use super::model_write::MeshStreams;
use super::programs;

/// What the final alpha reads, by bit. Bits 0 to 7 are maps 0 to 7.
pub const READS_VERTEX: u32 = 1 << 8;
pub const READS_KONST: u32 = 1 << 9;
pub const READS_REGISTER: u32 = 1 << 10;
pub const READS_SWAP: u32 = 1 << 11;
pub const READS_NO_MAP: u32 = 1 << 12;
pub const READS_SCALE: u32 = 1 << 13;
pub const READS_TEV_COMPARE: u32 = 1 << 14;
pub const READS_LIT_ALPHA: u32 = 1 << 15;
pub const READS_MATERIAL_COLOUR: u32 = 1 << 16;
pub const READS_NO_STREAM: u32 = 1 << 17;
pub const READS_MAPS: u32 = 0xFF;

/// A material's opacity class (NebulaModelOpacity.class in the OPAC section).
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash, PartialOrd, Ord)]
#[repr(u8)]
pub enum OpacityClass {
    Opaque = 0,
    Cutout = 1,
    Blend = 2,
    Additive = 3,
    BlendCutout = 4,
    AdditiveCutout = 5,
    /// Drawn through a logic op (four materials on the disc).
    Logic = 6,
    /// Its alpha test passes no value it can take: never drawn.
    Never = 7,
}

impl OpacityClass {
    pub fn name(self) -> &'static str {
        match self {
            OpacityClass::Opaque => "OPAQUE",
            OpacityClass::Cutout => "CUTOUT",
            OpacityClass::Blend => "BLEND",
            OpacityClass::Additive => "ADDITIVE",
            OpacityClass::BlendCutout => "BLEND+CUTOUT",
            OpacityClass::AdditiveCutout => "ADDITIVE+CUTOUT",
            OpacityClass::Logic => "LOGIC",
            OpacityClass::Never => "NEVER",
        }
    }
    /// Whether the material discards by its alpha test somewhere (a cutout of any blend).
    pub fn cuts(self) -> bool {
        matches!(self, OpacityClass::Cutout | OpacityClass::BlendCutout | OpacityClass::AdditiveCutout)
    }
}

/// What the alpha test does over the values the final alpha takes.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum AlphaTest {
    /// Every value passes (or there is no test).
    None,
    /// No value passes.
    Never,
    /// Some pass and some fail: the test is live.
    Cutout,
}

/// The test as programs.rs describe() reads it: one step, or a program of two compares.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum AlphaMode {
    None,
    Greater,
    GEqual,
    Less,
    LEqual,
    Program,
}

/// The final alpha, symbolically: what it reads (`reads`), which of those vary across a draw (`varying`), its value
/// where it is constant, and the map whose texel alpha it is exactly (no swap, no factor, no bias), if any.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Alpha {
    pub reads: u32,
    pub varying: u32,
    pub constant: Option<f32>,
    pub pure_map: Option<u8>,
}

impl Alpha {
    fn constant(v: f32) -> Alpha {
        Alpha { reads: 0, varying: 0, constant: Some(v), pure_map: None }
    }
}

/// A material's opacity as the cook decides it.
#[derive(Clone, Debug)]
pub struct MaterialOpacity {
    pub class: OpacityClass,
    pub test: AlphaTest,
    pub mode: AlphaMode,
    pub alpha: Alpha,
    /// The first map a stage's colour reads (programs.rs base_slot); 0xFF none.
    pub base_slot: u8,
    /// Drawn on a mesh of more than one matrix.
    pub skinned: bool,
    pub c01: bool,
    pub c03: bool,
    /// Why a GREATER/GEQUAL cutout's alpha is not its base map's texel alpha (C04_* bits); 0 when it is, or not C-04.
    pub c04: u32,
    pub c05: bool,
    /// The test's answer as a function of one map's texel alpha alone, where it is one (omm_bake.rs reads it).
    pub texel: Option<TexelAlpha>,
}

pub const C04_NO_BASE_MAP: u32 = 1 << 0;
pub const C04_NOT_BASE_MAP: u32 = 1 << 1;
pub const C04_OTHER_MAP: u32 = 1 << 2;
pub const C04_VERTEX_ALPHA: u32 = 1 << 3;
/// C-15: coverage that changes with the console's per-vertex light.
pub const C04_LIT_ALPHA: u32 = 1 << 4;
pub const C04_SWAP_OR_COMPARE: u32 = 1 << 5;
pub const C04_CONSTANT_FACTOR: u32 = 1 << 6;

/// An operand of the alpha program once every input but one map's texel alpha is known.
#[derive(Clone, Copy, Debug, PartialEq)]
enum Operand {
    Constant(f32),
    Texel,
    /// prev, r0, r1, r2 as computed by earlier stages.
    Register(usize),
}

#[derive(Clone, Copy, Debug, PartialEq)]
struct Stage {
    inputs: [Operand; 4],
    minus: bool,
    bias: f32,
    scale: f32,
    clamp: bool,
    out: usize,
}

/// The alpha test as a function of one map's texel alpha: the map's slot, the program (every other input a known
/// constant) and the test. `passes(a)` is the raster's answer for a sampled texel alpha `a` (0 to 1).
#[derive(Clone, Debug, PartialEq)]
pub struct TexelAlpha {
    /// The slot whose map's alpha is the only varying input (map n through coordinate n).
    pub slot: u8,
    /// The coordinate the stages read the map through.
    pub coord: u8,
    stages: Vec<Stage>,
    /// The last stage's alpha register (programs.rs: the tested value is that register through low8).
    tested: usize,
    comp: [u8; 2],
    refs: [f32; 2],
    logic: u8,
    /// Where the answer changes: the test passes for a >= threshold (rising) or a <= threshold (falling), found
    /// over the program's own floats; None when every a in 0..1 gives the same answer.
    pub threshold: Option<f32>,
    pub rising: bool,
    /// The answer where it does not change (threshold None).
    pub always: bool,
}

/// programs.rs operand(): a register read as an operand is its low 8 bits (identity on 0..256/255).
fn low8(x: f32) -> f32 {
    x - (x * (255.0 / 256.0)).floor() * (256.0 / 255.0)
}

fn compare(function: u8, a: f32, r: f32) -> bool {
    match function & 7 {
        0 => false,
        1 => a < r,
        2 => a == r,
        3 => a <= r,
        4 => a > r,
        5 => a != r,
        6 => a >= r,
        _ => true,
    }
}

impl TexelAlpha {
    /// The final alpha for texel alpha `a`, in the raster's order of operations (programs.rs combine_text: lerp is
    /// a + c (b - a); bias 128/255; scale 2, 4, 0.5; saturate where the stage clamps; low8 on the tested register).
    pub fn alpha(&self, a: f32) -> f32 {
        let mut regs = [1.0f32, 0.0, 0.0, 0.0];
        // Registers r0..r2 start constant (TexelAlpha exists only when none is read before it is written); prev 1.
        for s in &self.stages {
            let value = |o: Operand, regs: &[f32; 4], operand: bool| -> f32 {
                match o {
                    Operand::Constant(v) => v,
                    Operand::Texel => a,
                    Operand::Register(r) => {
                        if operand {
                            low8(regs[r])
                        } else {
                            regs[r]
                        }
                    }
                }
            };
            let (x, y, z, d) = (value(s.inputs[0], &regs, true), value(s.inputs[1], &regs, true), value(s.inputs[2], &regs, true), value(s.inputs[3], &regs, false));
            let mix = x + z * (y - x);
            let mut v = if s.minus { d - mix } else { d + mix };
            v = (v + s.bias) * s.scale;
            if s.clamp {
                v = v.clamp(0.0, 1.0);
            }
            regs[s.out] = v;
        }
        low8(regs[self.tested])
    }

    /// Whether the raster keeps a pixel whose sampled texel alpha is `a`.
    pub fn passes(&self, a: f32) -> bool {
        let v = self.alpha(a);
        let (x, y) = (compare(self.comp[0], v, self.refs[0]), compare(self.comp[1], v, self.refs[1]));
        match self.logic & 3 {
            0 => x && y,
            1 => x || y,
            2 => x != y,
            _ => x == y,
        }
    }

    /// The answer for every texel alpha in [lo, hi] (0 to 1), with `margin` on both sides for the GPU's own rounding:
    /// Some(pass) when it is the same for all of them, None when the range holds both answers (or comes within the
    /// margin of where the answer changes).
    pub fn answer_over(&self, lo: f32, hi: f32, margin: f32) -> Option<bool> {
        match self.threshold {
            None => Some(self.always),
            Some(t) => {
                let (lo, hi) = (lo - margin, hi + margin);
                if self.rising {
                    if lo >= t {
                        Some(true)
                    } else if hi < t {
                        Some(false)
                    } else {
                        None
                    }
                } else if hi <= t {
                    Some(true)
                } else if lo > t {
                    Some(false)
                } else {
                    None
                }
            }
        }
    }
}

/// Samples of 0..1 the program's shape is checked on (one interval of passing values, monotone alpha).
const SHAPE_SAMPLES: u32 = 255 * 64;

/// A material's final alpha (the last stage's alpha register through low8), followed symbolically; `vertex` the alpha
/// range of each colour channel's vertex stream over the meshes drawn with it (None: a mesh lacks the stream, or the
/// material is drawn on none).
pub fn final_alpha(m: &MaterialIr, vertex: [Option<(u8, u8)>; 2]) -> Alpha {
    final_alpha_and_program(m, vertex).0
}

fn final_alpha_and_program(m: &MaterialIr, vertex: [Option<(u8, u8)>; 2]) -> (Alpha, Option<(Vec<Stage>, usize, u8, u8)>) {
    // prev starts at 1 (programs.rs: float4 prev = 1); r0..r2 at the material's registers, which a clip can drive.
    let mut regs = [Alpha::constant(1.0); 4];
    let mut register_written = [true, false, false, false];
    for r in 0..3 {
        regs[r + 1] = Alpha { reads: READS_REGISTER, varying: 0, constant: Some(m.registers[r][3] as f32 / 255.0), pure_map: None };
    }
    let n = (m.pixel_stage_count as usize).min(m.stages.len());
    let mut program = Vec::with_capacity(n);
    // The program stays a function of one map when every operand is that map's alpha, a fixed constant or a
    // computed register; `decidable` turns false at the first input that is not.
    let mut decidable = true;
    let mut map_read: Option<(u8, u8)> = None;
    let mut last_out = 0usize;
    for s in &m.stages[..n] {
        let swap_alpha = |sel: u8| m.swaps.get(sel as usize & 3).map(|w| w[3]).unwrap_or(3);
        let mut input = |i: u8, regs: &[Alpha; 4]| -> (Alpha, Option<Operand>) {
            match i {
                0..=3 => {
                    let r = i as usize;
                    // A register read before any stage writes it is the material's register colour: a clip may drive it.
                    let op = if register_written[r] { Some(Operand::Register(r)) } else { None };
                    (regs[r], op)
                }
                4 => {
                    if s.map == 0xFF {
                        (Alpha { reads: READS_NO_MAP, varying: READS_NO_MAP, constant: None, pure_map: None }, None)
                    } else if swap_alpha(s.texture_swap) != 3 {
                        let v = (1u32 << (s.map & 7)) | READS_SWAP;
                        (Alpha { reads: v, varying: v, constant: None, pure_map: None }, None)
                    } else {
                        let v = 1u32 << (s.map & 7);
                        let op = match map_read {
                            None => {
                                map_read = Some((s.map, s.coord));
                                Some(Operand::Texel)
                            }
                            Some(read) if read == (s.map, s.coord) => Some(Operand::Texel),
                            Some(_) => None,
                        };
                        (Alpha { reads: v, varying: v, constant: None, pure_map: Some(s.map) }, op)
                    }
                }
                5 => {
                    let ch = match s.channel {
                        2 | 4 => 0usize,
                        3 | 5 => 1,
                        6 => return (Alpha::constant(0.0), Some(Operand::Constant(0.0))),
                        _ => return (Alpha { reads: READS_VERTEX, varying: READS_VERTEX, constant: None, pure_map: None }, None),
                    };
                    if swap_alpha(s.raster_swap) != 3 {
                        return (Alpha { reads: READS_VERTEX | READS_SWAP, varying: READS_VERTEX | READS_SWAP, constant: None, pure_map: None }, None);
                    }
                    let a = m.channels[2 * ch + 1];
                    // Lit alpha is mat * saturate((amb * 255 + lights) / 255) (programs.rs): exactly mat when the
                    // ambient alpha is 1 everywhere (lights add, never subtract).
                    let ambient_one = if a.ambient_source != 0 { vertex[ch] == Some((255, 255)) } else { m.ambient_color[ch][3] == 255 };
                    if a.enable != 0 && !ambient_one {
                        (Alpha { reads: READS_LIT_ALPHA, varying: READS_LIT_ALPHA, constant: None, pure_map: None }, None)
                    } else if a.material_source != 0 {
                        match vertex[ch] {
                            Some((lo, hi)) if lo == hi => {
                                let v = lo as f32 / 255.0;
                                (Alpha::constant(v), Some(Operand::Constant(v)))
                            }
                            Some(_) => (Alpha { reads: READS_VERTEX, varying: READS_VERTEX, constant: None, pure_map: None }, None),
                            // No vertex colour stream: the stream's default, 1.
                            None => (Alpha { reads: READS_NO_STREAM, varying: 0, constant: Some(1.0), pure_map: None }, Some(Operand::Constant(1.0))),
                        }
                    } else {
                        // The material colour: a colour clip (BPK) can drive it.
                        (Alpha { reads: READS_MATERIAL_COLOUR, varying: 0, constant: Some(m.material_color[ch][3] as f32 / 255.0), pure_map: None }, None)
                    }
                }
                6 => {
                    let sel = s.alpha_constant;
                    if sel < 8 {
                        let v = (8 - sel) as f32 / 8.0;
                        // programs.rs FRACTION: the combiner's 8-bit steps on the 0-1 scale.
                        let exact = [1.0, 223.0 / 255.0, 191.0 / 255.0, 159.0 / 255.0, 128.0 / 255.0, 96.0 / 255.0, 64.0 / 255.0, 32.0 / 255.0][sel as usize];
                        (Alpha::constant(v), Some(Operand::Constant(exact)))
                    } else if (0x10..=0x1F).contains(&sel) {
                        let x = (sel - 0x10) as usize;
                        // A konst colour: a register clip (BRK) can drive it.
                        (Alpha { reads: READS_KONST, varying: 0, constant: Some(m.constants[x % 4][x / 4] as f32 / 255.0), pure_map: None }, None)
                    } else {
                        (Alpha { reads: READS_KONST, varying: READS_KONST, constant: None, pure_map: None }, None)
                    }
                }
                _ => (Alpha::constant(0.0), Some(Operand::Constant(0.0))),
            }
        };
        let (a, oa) = input(s.alpha_in[0], &regs);
        let (b, ob) = input(s.alpha_in[1], &regs);
        let (c, oc) = input(s.alpha_in[2], &regs);
        let (d, od) = input(s.alpha_in[3], &regs);
        let compare_op = s.alpha_op >= 2 || s.alpha_bias == 3;
        let out = if compare_op {
            decidable = false;
            Alpha { reads: a.reads | b.reads | c.reads | d.reads | READS_TEV_COMPARE, varying: a.varying | b.varying | c.varying | d.varying | READS_TEV_COMPARE, constant: None, pure_map: None }
        } else {
            match (oa, ob, oc, od) {
                (Some(x), Some(y), Some(z), Some(w)) if decidable => program.push(Stage {
                    inputs: [x, y, z, w],
                    minus: s.alpha_op & 1 == 1,
                    bias: [0.0, 128.0 / 255.0, -128.0 / 255.0][(s.alpha_bias % 3) as usize],
                    scale: [1.0, 2.0, 4.0, 0.5][(s.alpha_scale & 3) as usize],
                    clamp: s.alpha_clamp != 0,
                    out: (s.alpha_out & 3) as usize,
                }),
                _ => decidable = false,
            }
            let is = |x: &Alpha, v: f32| x.constant == Some(v);
            // lerp = (1 - c) a + c b
            let (lk, lvar, lpure, lreads) = if is(&c, 0.0) {
                (a.constant, a.varying, a.pure_map, a.reads | c.reads)
            } else if is(&c, 1.0) {
                (b.constant, b.varying, b.pure_map, b.reads | c.reads)
            } else if is(&a, 0.0) && is(&b, 1.0) {
                (c.constant, c.varying, c.pure_map, c.reads)
            } else if is(&a, 0.0) && is(&b, 0.0) {
                (Some(0.0), 0, None, 0)
            } else {
                let k = match (a.constant, b.constant, c.constant) {
                    (Some(av), Some(bv), Some(cv)) => Some((1.0 - cv) * av + cv * bv),
                    _ => None,
                };
                let pure = if a.pure_map.is_some() && a.pure_map == b.pure_map { a.pure_map } else { None };
                (k, a.varying | b.varying | c.varying, pure, a.reads | b.reads | c.reads)
            };
            let zero_lerp = lk == Some(0.0);
            let sign = if s.alpha_op & 1 == 1 { -1.0 } else { 1.0 };
            let bias = [0.0, 128.0 / 255.0, -128.0 / 255.0, 0.0][(s.alpha_bias & 3) as usize];
            let scale = [1.0, 2.0, 4.0, 0.5][(s.alpha_scale & 3) as usize];
            let identity = s.alpha_bias == 0 && (s.alpha_scale & 3) == 0 && sign == 1.0;
            let varying = d.varying | if zero_lerp { 0 } else { lvar };
            let reads = d.reads | if zero_lerp { 0 } else { lreads } | if identity { 0 } else { READS_SCALE };
            let constant = match (d.constant, lk) {
                (Some(dk), Some(l)) => {
                    let v = (dk + sign * l + bias) * scale;
                    Some(if s.alpha_clamp != 0 { v.clamp(0.0, 1.0) } else { v })
                }
                _ => None,
            };
            let pure_map = if !identity {
                None
            } else if zero_lerp {
                d.pure_map
            } else if d.constant == Some(0.0) {
                lpure
            } else {
                None
            };
            Alpha { reads, varying, constant, pure_map }
        };
        let o = (s.alpha_out & 3) as usize;
        regs[o] = out;
        register_written[o] = true;
        last_out = o;
    }
    // The tested value: the last stage's alpha register (prev, 1, when there is no stage).
    let tested = if n == 0 { Alpha::constant(1.0) } else { regs[last_out] };
    let program = (decidable && n > 0 && map_read.is_some()).then(|| (program, last_out, map_read.unwrap().0, map_read.unwrap().1));
    (tested, program)
}

fn holds(m: &MaterialIr, a: u8) -> bool {
    let (x, y) = (compare(m.alpha_comp0, a as f32, m.alpha_ref0 as f32), compare(m.alpha_comp1, a as f32, m.alpha_ref1 as f32));
    match m.alpha_op & 3 {
        0 => x && y,
        1 => x || y,
        2 => x != y,
        _ => x == y,
    }
}

/// programs.rs describe(): NONE, GREATER, GEQUAL, LESS, LEQUAL or PROGRAM.
pub fn alpha_mode(m: &MaterialIr) -> AlphaMode {
    let (comp0, op, comp1) = (m.alpha_comp0, m.alpha_op & 3, m.alpha_comp1);
    let one = match (op, comp0, comp1) {
        (0, _, 7) => Some(comp0),
        (0, 7, _) => Some(comp1),
        (1, _, 0) => Some(comp0),
        (1, 0, _) => Some(comp1),
        _ => None,
    };
    let untested = (comp0 == 7 && comp1 == 7) || (op == 1 && (comp0 == 7 || comp1 == 7));
    match one {
        _ if untested => AlphaMode::None,
        Some(7) => AlphaMode::None,
        Some(4) => AlphaMode::Greater,
        Some(6) => AlphaMode::GEqual,
        Some(1) => AlphaMode::Less,
        Some(3) => AlphaMode::LEqual,
        _ => {
            let first = (0..=255u8).find(|&a| holds(m, a));
            let last = (0..=255u8).rev().find(|&a| holds(m, a));
            match (first, last) {
                (Some(f), Some(l)) if (f..=l).all(|a| holds(m, a)) => match (f, l) {
                    (0, 255) => AlphaMode::None,
                    (_, 255) => AlphaMode::GEqual,
                    (0, _) => AlphaMode::LEqual,
                    _ => AlphaMode::Program,
                },
                _ => AlphaMode::Program,
            }
        }
    }
}

/// Whether map `slot` is read through its own plain coordinate `coord` alone: a generator of a mesh coordinate through
/// the identity, with no warp moving it (anything else moves under a clip or with the view).
fn plain_coordinate(m: &MaterialIr, slot: u8, coord: u8) -> bool {
    let Some(c) = m.coords.get(coord as usize) else { return false };
    c.matrix == NONE
        && (4..=11).contains(&c.source)
        && c.kind == 1
        && !m.stages.iter().take(m.pixel_stage_count as usize).any(|s| s.map == slot && (s.coord != coord || s.warp.iter().any(|&w| w != 0)))
}

/// A cutout as a ray tests it, over one map's 8-bit texel alpha (omm_bake.rs bakes the cook's states from it).
pub struct RayTest {
    /// The material's slot whose map is read, and the coordinate it is read through.
    pub slot: u8,
    pub coord: u8,
    pub passes: [bool; 256],
}

/// The ray's test of material `m` (its opacity `o`), where the cook can answer it before the ray does: by the raster's
/// own program where that is a function of one map's alpha; else as the ray's shader asks (rt_common.hlsli cutout_there,
/// rt_glue.cpp draw_map_of): the first map's alpha against the form's cutoff, for a compare that keeps the higher
/// alphas. That shader reads no channel's alpha, so a leaf whose alpha is its map's by its light's (every flower of
/// Gusty Garden's planets, C04_LIT_ALPHA) is met by its map alone, and a state made the same way answers as it does.
pub fn ray_test(m: &MaterialIr, o: &MaterialOpacity) -> Option<RayTest> {
    if o.test != AlphaTest::Cutout || o.class != OpacityClass::Cutout {
        return None;
    }
    if let Some(t) = &o.texel {
        t.threshold?;
        return Some(RayTest { slot: t.slot, coord: t.coord, passes: std::array::from_fn(|a| t.passes(a as f32 / 255.0)) });
    }
    if o.base_slot == 0xFF || !matches!(o.mode, AlphaMode::Greater | AlphaMode::GEqual) {
        return None;
    }
    let form = programs::describe(m, programs::Form::default()).ok()?;
    let greater = match form.alpha_mode {
        programs::ALPHA_GREATER => true,
        programs::ALPHA_GEQUAL => false,
        _ => return None,
    };
    let coord = m.stages.iter().take(m.pixel_stage_count as usize).find(|s| s.map == o.base_slot)?.coord;
    if form.base_slot != o.base_slot || !plain_coordinate(m, o.base_slot, coord) {
        return None;
    }
    let passes = std::array::from_fn(|a| {
        let a = a as f32 / 255.0;
        if greater { a > form.alpha_cutoff } else { a >= form.alpha_cutoff }
    });
    Some(RayTest { slot: o.base_slot, coord, passes })
}

/// The test's answer as a function of one map's texel alpha, where the program is one and its passing values are one
/// interval reaching an end of 0..1 (a single threshold): what a micromap can be baked from. None otherwise.
fn texel_alpha(m: &MaterialIr, program: Option<(Vec<Stage>, usize, u8, u8)>) -> Option<TexelAlpha> {
    let (stages, tested, slot, coord) = program?;
    if !plain_coordinate(m, slot, coord) {
        return None;
    }
    let mut t = TexelAlpha {
        slot,
        coord,
        stages,
        tested,
        comp: [m.alpha_comp0, m.alpha_comp1],
        refs: [f32::from(m.alpha_ref0) / 255.0, f32::from(m.alpha_ref1) / 255.0],
        logic: m.alpha_op,
        threshold: None,
        rising: true,
        always: false,
    };
    // Its shape over 0..1: the passing samples one run touching an end, the alpha monotone.
    let samples: Vec<(f32, bool)> = (0..=SHAPE_SAMPLES).map(|k| {
        let a = k as f32 / SHAPE_SAMPLES as f32;
        (t.alpha(a), t.passes(a))
    }).collect();
    let rising_alpha = samples.windows(2).all(|w| w[1].0 >= w[0].0);
    let falling_alpha = samples.windows(2).all(|w| w[1].0 <= w[0].0);
    if !rising_alpha && !falling_alpha {
        return None;
    }
    let changes = samples.windows(2).filter(|w| w[0].1 != w[1].1).count();
    match changes {
        0 => {
            t.always = samples[0].1;
            Some(t)
        }
        1 => {
            let rising = !samples[0].1;
            // Bisect the change over the program's own floats.
            let k = samples.windows(2).position(|w| w[0].1 != w[1].1).unwrap();
            let (mut lo, mut hi) = (k as f32 / SHAPE_SAMPLES as f32, (k + 1) as f32 / SHAPE_SAMPLES as f32);
            for _ in 0..64 {
                let mid = 0.5 * (lo + hi);
                if mid <= lo || mid >= hi {
                    break;
                }
                if t.passes(mid) == samples[0].1 {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            // Rising: passes from hi up; falling: passes up to lo.
            t.rising = rising;
            t.threshold = Some(if rising { hi } else { lo });
            Some(t)
        }
        _ => None,
    }
}

/// The material's class and the census cases, given whether it is drawn skinned and its meshes' vertex alpha.
pub fn classify(m: &MaterialIr, skinned: bool, vertex: [Option<(u8, u8)>; 2]) -> MaterialOpacity {
    let (alpha, program) = final_alpha_and_program(m, vertex);
    let pass_all = (0..=255u8).all(|x| holds(m, x));
    let pass_none = !(0..=255u8).any(|x| holds(m, x));
    let test = if let Some(k) = alpha.constant {
        if holds(m, (k.clamp(0.0, 1.0) * 255.0).round() as u8) { AlphaTest::None } else { AlphaTest::Never }
    } else if pass_all {
        AlphaTest::None
    } else if pass_none {
        AlphaTest::Never
    } else {
        AlphaTest::Cutout
    };
    let mode = alpha_mode(m);
    let n = (m.pixel_stage_count as usize).min(m.stages.len());
    let base_slot = m.stages[..n].iter().find(|s| s.map != 0xFF && s.color_in.contains(&8)).map_or(0xFF, |s| s.map);
    let translucent = m.mode & 3 == 0;
    let cut = test == AlphaTest::Cutout;
    let additive = m.blend_type == 1 && m.blend_dst == 1;
    let blended = (m.blend_type == 1 && !(m.blend_src == 1 && m.blend_dst == 0) && !additive) || m.blend_type == 3;
    let class = if m.blend_type == 2 {
        OpacityClass::Logic
    } else if additive {
        if cut { OpacityClass::AdditiveCutout } else { OpacityClass::Additive }
    } else if blended || translucent {
        if cut { OpacityClass::BlendCutout } else { OpacityClass::Blend }
    } else if test == AlphaTest::Never {
        OpacityClass::Never
    } else if cut {
        OpacityClass::Cutout
    } else {
        OpacityClass::Opaque
    };
    let pure_base = base_slot != 0xFF && alpha.pure_map == Some(base_slot);
    let geq = matches!(mode, AlphaMode::Greater | AlphaMode::GEqual);
    let mut c04 = 0;
    if cut && geq && !pure_base {
        if base_slot == 0xFF {
            c04 |= C04_NO_BASE_MAP;
        } else {
            let other = (alpha.varying & READS_MAPS) & !(1u32 << (base_slot & 7));
            if alpha.varying & (1u32 << (base_slot & 7)) == 0 {
                c04 |= C04_NOT_BASE_MAP;
            }
            if other != 0 {
                c04 |= C04_OTHER_MAP;
            }
            if alpha.varying & READS_VERTEX != 0 {
                c04 |= C04_VERTEX_ALPHA;
            }
            if alpha.varying & READS_LIT_ALPHA != 0 {
                c04 |= C04_LIT_ALPHA;
            }
            if alpha.varying & (READS_SWAP | READS_TEV_COMPARE | READS_NO_MAP | READS_KONST) != 0 {
                c04 |= C04_SWAP_OR_COMPARE;
            }
            if c04 == 0 {
                c04 |= C04_CONSTANT_FACTOR;
            }
        }
    }
    let texel = if cut && !translucent && !additive && !blended { texel_alpha(m, program) } else { None };
    MaterialOpacity {
        class,
        test,
        mode,
        alpha,
        base_slot,
        skinned,
        c01: cut && !translucent && skinned,
        c03: cut && !geq,
        c04,
        c05: cut && translucent,
        texel,
    }
}

/// Each used material of a model classified (None for a material no shape draws), from its meshes (`meshes[i]` is
/// shape i's, model_write::flatten): skinned where a mesh of it has more than one matrix, its vertex alpha the range
/// over its meshes' colour streams.
pub fn classify_model(ir: &ModelIr, meshes: &[MeshStreams]) -> Vec<Option<MaterialOpacity>> {
    let mut out = vec![None; ir.materials.len()];
    for (mi, m) in ir.materials.iter().enumerate() {
        let drawn: Vec<(&ShapeIr, &MeshStreams)> = ir.shapes.iter().zip(meshes).filter(|(s, _)| s.material as usize == mi).collect();
        if drawn.is_empty() {
            continue;
        }
        let skinned = drawn.iter().any(|(_, s)| s.single_matrix == NONE);
        let mut vertex: [Option<(u8, u8)>; 2] = [None, None];
        for k in 0..2 {
            let (mut lo, mut hi, mut any, mut missing) = (255u8, 0u8, false, false);
            for (shape, mesh) in &drawn {
                if shape.groups.iter().any(|g| g.attributes & (ATTR_COLOR0 << k) == 0) {
                    missing = true;
                }
                let colours = if k == 0 { &mesh.colors } else { &mesh.colors1 };
                for &c in colours.iter() {
                    let a = (c & 0xFF) as u8;
                    lo = lo.min(a);
                    hi = hi.max(a);
                    any = true;
                }
            }
            vertex[k] = if any && !missing { Some((lo, hi)) } else { None };
        }
        out[mi] = Some(classify(m, skinned, vertex));
    }
    out
}

/// OPAC, for the tracer and optional (a reader that does not know it skips it): a record a material, OPAC_BYTES each:
/// class u8, test u8 (0 none, 1 never, 2 cutout), mode u8, base slot u8; c-flags u8 (bit 0 C-01, 1 C-03, 2 C-05,
/// 3 texel-decided), texel slot u8, texel coordinate u8, rising u8; reads u32; varying u32; C-04 reasons u32;
/// threshold f32 (texel alpha where the answer changes; -1 none). A material no shape draws is all zero but its
/// class 0xFF.
pub const OPAC_BYTES: usize = 24;

pub fn opac_section(classes: &[Option<MaterialOpacity>]) -> Vec<u8> {
    let mut out = Vec::with_capacity(classes.len() * OPAC_BYTES);
    for c in classes {
        let mut r = [0u8; OPAC_BYTES];
        match c {
            None => r[0] = 0xFF,
            Some(o) => {
                r[0] = o.class as u8;
                r[1] = match o.test {
                    AlphaTest::None => 0,
                    AlphaTest::Never => 1,
                    AlphaTest::Cutout => 2,
                };
                r[2] = o.mode as u8;
                r[3] = o.base_slot;
                r[4] = u8::from(o.c01) | u8::from(o.c03) << 1 | u8::from(o.c05) << 2 | u8::from(o.texel.is_some()) << 3;
                if let Some(t) = &o.texel {
                    r[5] = t.slot;
                    r[6] = t.coord;
                    r[7] = u8::from(t.rising);
                }
                r[8..12].copy_from_slice(&o.alpha.reads.to_le_bytes());
                r[12..16].copy_from_slice(&o.alpha.varying.to_le_bytes());
                r[16..20].copy_from_slice(&o.c04.to_le_bytes());
                let threshold = o.texel.as_ref().and_then(|t| t.threshold).unwrap_or(-1.0);
                r[20..24].copy_from_slice(&threshold.to_le_bytes());
            }
        }
        out.extend_from_slice(&r);
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cook::model_ir::{CoordIr, StageIr};

    fn stage(map: u8, alpha_in: [u8; 4]) -> StageIr {
        StageIr { coord: map, map, channel: 0xFF, alpha_in, alpha_out: 0, alpha_clamp: 1, ..StageIr::default() }
    }

    fn cutout(stages: Vec<StageIr>, comp0: u8, ref0: u8) -> MaterialIr {
        let mut m = MaterialIr { alpha_comp0: comp0, alpha_ref0: ref0, alpha_op: 0, alpha_comp1: 7, mode: 1, ..MaterialIr::default() };
        m.pixel_stage_count = stages.len() as u32;
        m.stages = stages;
        m.swaps = [[0, 1, 2, 3]; 4];
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: NONE }];
        m
    }

    #[test]
    fn a_base_map_cutout_is_decided_by_its_texels() {
        // alpha = tex0.a (d = 0, lerp(0, 0, 0) + tex: a = 7 (0), b = 4 (t.a), c = 7 (0)... written as d = t.a).
        let mut s = stage(0, [7, 7, 7, 4]);
        s.color_in = [15, 15, 15, 8];
        let m = cutout(vec![s], 6, 128);
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.class, OpacityClass::Cutout);
        assert_eq!(o.mode, AlphaMode::GEqual);
        assert_eq!(o.alpha.pure_map, Some(0));
        assert_eq!(o.c04, 0);
        let t = o.texel.expect("decidable");
        assert!(t.rising);
        // GEQUAL 128/255: 128/255 passes, 127/255 fails, and the threshold sits between them.
        assert!(t.passes(128.0 / 255.0));
        assert!(!t.passes(127.0 / 255.0));
        let th = t.threshold.unwrap();
        assert!(th > 127.0 / 255.0 && th <= 128.0 / 255.0, "{th}");
        assert_eq!(t.answer_over(0.6, 1.0, 1e-4), Some(true));
        assert_eq!(t.answer_over(0.0, 0.4, 1e-4), Some(false));
        assert_eq!(t.answer_over(0.4, 0.6, 1e-4), None);
    }

    #[test]
    fn a_constant_factor_moves_the_threshold_and_stays_decidable() {
        // alpha = tex0.a * 0.5 (lerp(0, t.a, ka) with ka = 128/255): C-04 by a constant factor, still one map.
        let mut s = stage(0, [7, 4, 6, 7]);
        s.alpha_constant = 4;
        s.color_in = [15, 15, 15, 8];
        let m = cutout(vec![s], 6, 64);
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.c04, C04_CONSTANT_FACTOR);
        let t = o.texel.expect("decidable");
        // t.a * 128/255 >= 64/255  <=>  t.a >= 0.5
        assert!(t.passes(0.5 + 1e-3));
        assert!(!t.passes(0.5 - 1e-3));
    }

    #[test]
    fn lit_alpha_and_vertex_alpha_are_not_decidable() {
        // alpha = tex0.a * ras.a, channel 0 alpha lit with ambient below 1: C-15.
        let mut s = stage(0, [7, 4, 5, 7]);
        s.channel = 4;
        s.color_in = [15, 15, 15, 8];
        let mut m = cutout(vec![s], 6, 128);
        m.channels[1].enable = 1;
        m.ambient_color[0][3] = 195;
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.class, OpacityClass::Cutout);
        assert!(o.c04 & C04_LIT_ALPHA != 0);
        // The raster's answer is no function of the map alone; the ray's is, as its shader asks: the map against the
        // cutoff, a lit leaf's the plain one's. Not where the coordinate moves, nor for a compare that keeps the lower.
        assert!(o.texel.is_none());
        let t = ray_test(&m, &o).expect("a lit leaf has the ray's test");
        assert!((t.slot, t.coord) == (0, 0) && t.passes[128] && !t.passes[127]);
        let mut greater = m.clone();
        greater.alpha_comp0 = 4;
        assert!(!ray_test(&greater, &classify(&greater, false, [None, None])).unwrap().passes[128], "greater than, not from");
        let mut moved = m.clone();
        moved.coords[0].matrix = 0;
        assert!(ray_test(&moved, &classify(&moved, false, [None, None])).is_none(), "a coordinate a clip moves");
        let mut below = m.clone();
        below.alpha_comp0 = 1;
        assert!(ray_test(&below, &classify(&below, false, [None, None])).is_none(), "a compare that keeps the lower alphas");
        assert!(o.texel.is_none());
        // The same with the channel unlit and vertex alpha that varies: C-04 vertex alpha.
        m.channels[1].enable = 0;
        m.channels[1].material_source = 1;
        let o = classify(&m, true, [Some((0, 255)), None]);
        assert!(o.c04 & C04_VERTEX_ALPHA != 0);
        assert!(o.c01, "skinned, tested, not blended");
        assert!(o.texel.is_none());
        // Vertex alpha that is one value everywhere is a constant: decidable again.
        let o = classify(&m, true, [Some((255, 255)), None]);
        assert!(o.texel.is_some());
    }

    #[test]
    fn blend_and_additive_classes_follow_the_blend_state() {
        let mut s = stage(0, [7, 7, 7, 4]);
        s.color_in = [15, 15, 15, 8];
        let mut m = cutout(vec![s], 6, 128);
        m.blend_type = 1;
        m.blend_src = 4;
        m.blend_dst = 5;
        assert_eq!(classify(&m, false, [None, None]).class, OpacityClass::BlendCutout);
        m.blend_dst = 1;
        assert_eq!(classify(&m, false, [None, None]).class, OpacityClass::AdditiveCutout);
        m.alpha_comp0 = 7;
        assert_eq!(classify(&m, false, [None, None]).class, OpacityClass::Additive);
        m.blend_type = 0;
        m.mode = 0;
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.class, OpacityClass::Blend, "translucent without a blend is drawn blended");
        m.mode = 1;
        assert_eq!(classify(&m, false, [None, None]).class, OpacityClass::Opaque);
        m.blend_type = 2;
        assert_eq!(classify(&m, false, [None, None]).class, OpacityClass::Logic);
    }

    #[test]
    fn a_test_no_value_passes_is_never() {
        // alpha the constant 0 (no stage reads a map), GEQUAL 1: never drawn.
        let mut m = cutout(vec![stage(0, [7, 7, 7, 7])], 6, 1);
        m.stages[0].map = 0xFF;
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.class, OpacityClass::Never);
    }

    #[test]
    fn a_two_compare_program_is_c03() {
        let mut s = stage(0, [7, 7, 7, 4]);
        s.color_in = [15, 15, 15, 8];
        // pass where a > 64 && a < 192: neither end, PROGRAM.
        let mut m = cutout(vec![s], 4, 64);
        m.alpha_comp1 = 1;
        m.alpha_ref1 = 192;
        m.alpha_op = 0;
        let o = classify(&m, false, [None, None]);
        assert_eq!(o.mode, AlphaMode::Program);
        assert!(o.c03);
        // Its passing values are one interval in the middle: not a single threshold, not decidable.
        assert!(o.texel.is_none());
    }

    #[test]
    fn opac_records_round_trip_their_fields() {
        let mut s = stage(0, [7, 7, 7, 4]);
        s.color_in = [15, 15, 15, 8];
        let m = cutout(vec![s], 6, 128);
        let o = classify(&m, false, [None, None]);
        let bytes = opac_section(&[Some(o), None]);
        assert_eq!(bytes.len(), 2 * OPAC_BYTES);
        assert_eq!(bytes[0], OpacityClass::Cutout as u8);
        assert_eq!(bytes[1], 2);
        assert_eq!(bytes[4] & 8, 8);
        let th = f32::from_le_bytes(bytes[20..24].try_into().unwrap());
        assert!(th > 0.49 && th < 0.51);
        assert_eq!(bytes[OPAC_BYTES], 0xFF);
    }
}
