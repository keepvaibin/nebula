//! A stage's light as a grid of probes: what the enhanced raster picture lights a surface's shade by where no ray is traced
//! (runtime/include/galaxy/render/pbr/irradiance_probes.h reads it, runtime/shaders/pbr/irradiance_probes.hlsli looks it up).
//!
//! What is baked is the light that is there for as long as the stage is: the sky's and the wide bodies' (a lava sea, a
//! planet that fills the sky), each as far as the stage's own ground lets it in, what the ground gives of its own, and all
//! of it and the sun's thrown on by the ground, three times over. The sun's own light is not in it: the renderer has that
//! exactly.
//!
//! A probe holds, for the light of each colour, its mean and the eight harmonics of the first and second order over it, for
//! a face of any bearing (the light over pi: what a white wall there shows, cd/m2), drawn in until no bearing of it is
//! below nothing; and how far it is to the ground about it on an octahedral map of 8 by 8, the mean and the spread, so a
//! point behind a wall does not take the light in front of it.
//!
//! The probes stand on two lattices, in bricks of 4 by 4 by 4 where the ground is near and nowhere else: one as close as
//! the bytes the platform has let it be (`DESKTOP`, `MOBILE`; a small stage's a metre apart, a large one's farther), and one
//! four times as wide about it, for what is in the air of a cave or between two planets. Past both is the open.
//!
//! `NPRO`, version 1: one buffer a shader loads from as it lies. Little-endian, every part at a multiple of sixteen bytes
//! and after the one before it, so one content has one form:
//!
//!   head    160  the magic, the version, the head's bytes, a spare; the whole's bytes and the sum of all after the sum (64
//!                bits each); the close lattice's first place and its spacing, its bricks along x, y, z and how many are
//!                there; the same of the wide one; the stage's name (32); the record of the open (32)
//!   index     2  for each brick of the close lattice, x first, then of the wide one: its number, 0xFFFF where it has none
//!   records  32  a probe: the mean (three of nine bits, one exponent of five), 24 signed bytes of harmonics over it (eight
//!                of red, of green, of blue), the bodies' share of its light, its worth (0: it stands in the ground), two spares
//!   depths  128  a probe: 64 pairs of bytes, the mean distance and its spread over `REACH` spacings, rows down

use super::super::celestial::{self, Stage};
use super::super::debake::V3;
use super::super::debake_map::Laid;
use super::super::fluid_bodies::Mtx;
use super::super::materials_table::{from_shared_exponent, shared_exponent};
use super::super::sky_hdr::{self, Sky};
use super::super::table::{self, Cell, Kind, TableIr};
use super::sum;
use anyhow::{ensure, Result};
use std::collections::{BTreeMap, BTreeSet};
use std::sync::atomic::{AtomicUsize, Ordering};

pub const MAGIC: [u8; 4] = *b"NPRO";
pub const VERSION: u32 = 1;
/// The folder of the stages' probes in the store, each by its stage's name.
pub const PROBES: &str = "NebulaData/Probes";
pub const HEAD: usize = 160;
pub const RECORD: usize = 32;
/// A probe's depth map: texels a side, and its bytes.
pub const OCTA: usize = 8;
pub const DEPTH: usize = OCTA * OCTA * 2;
pub const BRICK: usize = 4;
pub const BRICK_PROBES: usize = BRICK * BRICK * BRICK;
pub const NO_BRICK: u16 = 0xFFFF;
/// The most a stage's probes take on a computer, and on a phone or a tablet.
pub const DESKTOP: usize = 10 << 20;
pub const MOBILE: usize = 5 << 20;
/// The farthest a distance says, in spacings: the cell's diagonal and a face's bias, twice.
pub const REACH: f32 = 3.464_101_6;
/// How much wider the second lattice is.
pub const WIDER: f32 = 4.0;
/// How close probes stand at the closest, units (a metre).
pub const SPACING_LEAST: f32 = 100.0;
/// Past this a stage's close probes stand only where it is played: within PLAY to twice that of what it places, units.
pub const SPACING_WIDE: f32 = 250.0;
pub const PLAY: f32 = 2500.0;
/// Rays a probe looks along, rays to each wide body's disc, and how often light is thrown on.
const RAYS: usize = 192;
const DISC_RAYS: usize = 32;
const BOUNCES: usize = 3;
/// A probe a quarter of whose rays meet the back of the ground stands in it. It takes its neighbours' light, and counts for
/// little beside one that stands free.
const INSIDE: f32 = 0.25;
const FILLED: f32 = 8.0 / 255.0;
/// Where the lattice stands in its own cells: the game's walls are at round places, and a probe in a wall's own plane sees
/// half of each side.
const SET_OFF: F3 = [0.314_159, 0.271_828, 0.387_299];
/// Texels a side of a face of the sky as a ray that met nothing reads it: as wide as a ray's share of the sphere.
const SKY_SIDE: usize = 16;
/// How far off a surface its light is looked up, in spacings (irradiance_probes.hlsli kProbeBias).
pub const BIAS: f32 = 0.3;
const PI: f32 = std::f32::consts::PI;
const NAME: usize = 32;

pub type F3 = [f32; 3];

fn add(a: F3, b: F3) -> F3 {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}
fn sub(a: F3, b: F3) -> F3 {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn times(a: F3, s: f32) -> F3 {
    a.map(|v| v * s)
}
fn by(a: F3, b: F3) -> F3 {
    [a[0] * b[0], a[1] * b[1], a[2] * b[2]]
}
fn dot(a: F3, b: F3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: F3, b: F3) -> F3 {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
fn unit(a: F3) -> F3 {
    let l = dot(a, a).sqrt();
    if l > 1e-20 { times(a, 1.0 / l) } else { [0.0, 1.0, 0.0] }
}
fn luma(c: F3) -> f32 {
    dot(c, [0.2126, 0.7152, 0.0722])
}
/// Two directions square to `d` and to each other.
fn across(d: F3) -> [F3; 2] {
    let t = unit(cross(if d[0].abs() < 0.8 { [1.0, 0.0, 0.0] } else { [0.0, 1.0, 0.0] }, d));
    [t, cross(d, t)]
}

// ---- The light of a face of any bearing (irradiance_probes.hlsli, word for word).

/// The harmonics of the first and second order at a bearing, each between -1 and 1, so that those of two bearings
/// multiplied and added are the angle's cosine (the first three) and its second Legendre polynomial (the last five).
pub fn harmonics(d: F3) -> [f32; 8] {
    let [x, y, z] = d;
    const R3: f32 = 1.732_050_8;
    [x, y, z, R3 * x * y, R3 * y * z, 1.5 * z * z - 0.5, R3 * x * z, 0.5 * R3 * (x * x - y * y)]
}
/// What each order counts for in the light a face takes: 3 x 2/3 of the first, 5 x 1/4 of the second.
const ORDER: [f32; 8] = [2.0, 2.0, 2.0, 1.25, 1.25, 1.25, 1.25, 1.25];

/// A probe's light before it is packed: the mean of each colour, and the harmonics over it.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Light {
    pub mean: F3,
    pub order: [[f32; 8]; 3],
}

impl Light {
    /// The light over pi on a face that looks along `n`.
    pub fn at(&self, n: F3) -> F3 {
        let h = harmonics(n);
        [0, 1, 2].map(|c: usize| self.mean[c] * (1.0 + (0..8).map(|k| self.order[c][k] * ORDER[k] * h[k]).sum::<f32>()))
    }

    /// Of light seen: a direction, what comes along it, and how much of the sphere it stands for.
    pub fn of(seen: impl Iterator<Item = (F3, F3, f32)>) -> Light {
        let mut out = Light::default();
        for (d, l, share) in seen {
            let h = harmonics(d);
            for c in 0..3 {
                out.mean[c] += l[c] * share;
                (0..8).for_each(|k| out.order[c][k] += l[c] * share * h[k]);
            }
        }
        for c in 0..3 {
            let over = if out.mean[c] > 1e-12 { 1.0 / out.mean[c] } else { 0.0 };
            out.order[c].iter_mut().for_each(|v| *v *= over);
        }
        out
    }

    /// The mean of some, each by its weight.
    fn mixed(of: &[(Light, f32)]) -> Light {
        let mut out = Light::default();
        let whole: f32 = of.iter().map(|o| o.1).sum();
        for (light, w) in of {
            for c in 0..3 {
                let part = light.mean[c] * w / whole.max(1e-12);
                out.mean[c] += part;
                (0..8).for_each(|k| out.order[c][k] += light.order[c][k] * part);
            }
        }
        for c in 0..3 {
            let over = if out.mean[c] > 1e-12 { 1.0 / out.mean[c] } else { 0.0 };
            out.order[c].iter_mut().for_each(|v| *v *= over);
        }
        out
    }
}

/// Bearings evenly over the sphere (a golden spiral).
pub fn spiral(count: usize) -> Vec<F3> {
    (0..count)
        .map(|i| {
            let z = 1.0 - (2.0 * i as f64 + 1.0) / count as f64;
            let (s, c) = (std::f64::consts::TAU * (i as f64 * 0.618_033_988_749_895).fract()).sin_cos();
            let r = (1.0 - z * z).sqrt();
            [(r * c) as f32, (r * s) as f32, z as f32]
        })
        .collect()
}

/// The harmonics at the bearings a probe's light is held above nothing on.
pub struct Held(Vec<[f32; 8]>);
impl Default for Held {
    fn default() -> Held {
        let corners = (0..27).map(|n| [n % 3, n / 3 % 3, n / 9].map(|v: i32| v as f32 - 1.0)).filter(|d| *d != [0.0; 3]).map(unit);
        let of = |d: F3| -> [f32; 8] {
            let h = harmonics(d);
            std::array::from_fn(|k| h[k] * ORDER[k])
        };
        Held(spiral(486).into_iter().chain(corners).map(of).collect())
    }
}

impl Held {
    /// The least of 1 + the harmonics, as packed bytes have them, over every bearing.
    fn least(&self, bytes: &[i8; 8]) -> f32 {
        let order: [f32; 8] = bytes.map(|b| f32::from(b) / 127.0);
        self.0.iter().map(|h| 1.0 + (0..8).map(|k| h[k] * order[k]).sum::<f32>()).fold(f32::MAX, f32::min)
    }

    /// The packed harmonics of one colour: theirs, or where some bearing would take less than nothing, drawn in toward the
    /// mean (the second order by the square of the first's share) just until none does.
    fn pack(&self, order: &[f32; 8]) -> [i8; 8] {
        let drawn = |s: f32| -> [i8; 8] {
            std::array::from_fn(|k| (order[k] * if k < 3 { s } else { s * s } * 127.0).round().clamp(-127.0, 127.0) as i8)
        };
        const LEAST: f32 = 0.004;
        let whole = drawn(1.0);
        if self.least(&whole) >= LEAST {
            return whole;
        }
        let (mut low, mut high) = (0.0f32, 1.0f32);
        for _ in 0..8 {
            let middle = 0.5 * (low + high);
            if self.least(&drawn(middle)) >= LEAST { low = middle } else { high = middle }
        }
        drawn(low)
    }
}

/// A probe as it lies in the file.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Record(pub [u32; 8]);

impl Record {
    /// `bodies`: the share of its light that comes of the stage's bodies, `worth`: how far it is to be gone by, 0 to 1.
    pub fn pack(light: &Light, bodies: f32, worth: f32, held: &Held) -> Record {
        let mut w = [0u32; 8];
        w[0] = shared_exponent(light.mean);
        for c in 0..3 {
            for (k, b) in held.pack(&light.order[c]).into_iter().enumerate() {
                w[1 + 2 * c + k / 4] |= u32::from(b as u8) << (8 * (k % 4));
            }
        }
        let byte = |v: f32| (v.clamp(0.0, 1.0) * 255.0).round() as u32;
        w[7] = byte(bodies) | byte(worth) << 8;
        Record(w)
    }
    fn harmonic(&self, c: usize, k: usize) -> i8 {
        (self.0[1 + 2 * c + k / 4] >> (8 * (k % 4)) & 255) as u8 as i8
    }
    pub fn open(&self) -> Light {
        let mut out = Light { mean: from_shared_exponent(self.0[0]), ..Light::default() };
        for c in 0..3 {
            (0..8).for_each(|k| out.order[c][k] = f32::from(self.harmonic(c, k)).max(-127.0) / 127.0);
        }
        out
    }
    pub fn bodies(&self) -> f32 {
        (self.0[7] & 255) as f32 / 255.0
    }
    pub fn worth(&self) -> f32 {
        (self.0[7] >> 8 & 255) as f32 / 255.0
    }
    fn bytes(&self) -> [u8; RECORD] {
        std::array::from_fn(|k| (self.0[k / 4] >> (8 * (k % 4))) as u8)
    }
    fn read(b: &[u8]) -> Record {
        Record(std::array::from_fn(|k| u32::from_le_bytes([b[k * 4], b[k * 4 + 1], b[k * 4 + 2], b[k * 4 + 3]])))
    }
}

// ---- The octahedral map of a probe's distances.

fn octa_fold(x: f32, y: f32) -> [f32; 2] {
    let way = |v: f32| if v >= 0.0 { 1.0 } else { -1.0 };
    [(1.0 - y.abs()) * way(x), (1.0 - x.abs()) * way(y)]
}
/// A bearing's place on the map, 0 to 1 across and down.
pub fn octa_place(d: F3) -> [f32; 2] {
    let over = 1.0 / (d[0].abs() + d[1].abs() + d[2].abs()).max(1e-20);
    let (x, y) = (d[0] * over, d[1] * over);
    let [x, y] = if d[2] >= 0.0 { [x, y] } else { octa_fold(x, y) };
    [x * 0.5 + 0.5, y * 0.5 + 0.5]
}
pub fn octa_direction(u: f32, v: f32) -> F3 {
    let (x, y) = (u * 2.0 - 1.0, v * 2.0 - 1.0);
    let z = 1.0 - x.abs() - y.abs();
    let [x, y] = if z >= 0.0 { [x, y] } else { octa_fold(x, y) };
    unit([x, y, z])
}
/// A texel past the map's edge: where the sphere goes on.
fn octa_texel(x: i32, y: i32) -> usize {
    let side = OCTA as i32;
    let (mut x, mut y) = (x, y);
    if x < 0 || x >= side {
        (x, y) = (x.clamp(0, side - 1), side - 1 - y);
    }
    if y < 0 || y >= side {
        (x, y) = (side - 1 - x, y.clamp(0, side - 1));
    }
    (y * side + x) as usize
}

// ---- The probes of a stage.

/// One lattice of them.
#[derive(Clone, Debug, PartialEq)]
pub struct Level {
    /// Its first probe, and how far it is from one to the next.
    pub origin: F3,
    pub spacing: f32,
    /// How many bricks it is along each axis, and which are there, x first.
    pub bricks: [u32; 3],
    pub index: Vec<u16>,
}

impl Level {
    /// The probe at a place of the lattice.
    pub fn probe(&self, at: [i32; 3]) -> Option<usize> {
        let brick = at.map(|v| v >> 2);
        if (0..3).any(|k| brick[k] < 0 || brick[k] as u32 >= self.bricks[k]) {
            return None;
        }
        let cell = (brick[2] as u32 * self.bricks[1] + brick[1] as u32) * self.bricks[0] + brick[0] as u32;
        let number = self.index[cell as usize];
        (number != NO_BRICK).then(|| usize::from(number) * BRICK_PROBES + ((at[0] & 3) | (at[1] & 3) << 2 | (at[2] & 3) << 4) as usize)
    }

    fn stands(&self, place: [i32; 3]) -> F3 {
        add(self.origin, times(place.map(|v| v as f32), self.spacing))
    }

    /// Its probes' places, in the order of their numbers.
    fn places(&self) -> impl Iterator<Item = [i32; 3]> + '_ {
        let [x, y, _] = self.bricks;
        self.index.iter().enumerate().filter(|c| *c.1 != NO_BRICK).flat_map(move |(cell, _)| {
            let brick = [cell as u32 % x, cell as u32 / x % y, cell as u32 / x / y];
            (0..BRICK_PROBES).map(move |n| [0, 1, 2].map(|k: usize| brick[k] as i32 * 4 + (n >> (2 * k) & 3) as i32))
        })
    }

    fn there(&self) -> usize {
        self.index.iter().filter(|&&n| n != NO_BRICK).count()
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Probes {
    pub stage: String,
    /// The close lattice and the wide one; the wide one's bricks are numbered on from the close one's.
    pub levels: [Level; 2],
    /// The light where no probe stands: the whole sky's, or in a room the mean of its probes'.
    pub open: Record,
    pub records: Vec<Record>,
    /// For each probe OCTA x OCTA of a mean distance and its spread, over REACH spacings of its lattice.
    pub depths: Vec<[[u8; 2]; OCTA * OCTA]>,
}

/// The light of the eight probes about a place, each times its weight, and the weights.
#[derive(Clone, Copy, Debug, Default)]
struct Eight {
    light: F3,
    bodies: f32,
    whole: f32,
    near: f32,
}

/// What a point's light is: over pi, for a face of one bearing, and the bodies' share of it.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Found {
    pub light: F3,
    pub bodies: f32,
    /// How much of it is the probes' (the rest is the open's).
    pub held: f32,
}

/// How long a file is with so many cells of both lattices and so many bricks.
fn size(cells: usize, bricks: usize) -> usize {
    (HEAD + cells * 2).next_multiple_of(16) + bricks * BRICK_PROBES * (RECORD + DEPTH)
}

impl Probes {
    /// The mean distance from a probe along `d` and its spread, the four texels about it mixed.
    fn distance(&self, probe: usize, d: F3, reach: f32) -> [f32; 2] {
        let map = &self.depths[probe];
        let [u, v] = octa_place(d).map(|v| v * OCTA as f32 - 0.5);
        let (x, y) = (u.floor(), v.floor());
        let (fx, fy) = (u - x, v - y);
        let (x, y) = (x as i32, y as i32);
        let texel = |dx: i32, dy: i32| map[octa_texel(x + dx, y + dy)].map(|b| f32::from(b) / 255.0);
        let (a, b, c, d) = (texel(0, 0), texel(1, 0), texel(0, 1), texel(1, 1));
        [0, 1].map(|k: usize| {
            let top = a[k] + (b[k] - a[k]) * fx;
            let bottom = c[k] + (d[k] - c[k]) * fx;
            (top + (bottom - top) * fy) * reach
        })
    }

    /// The eight probes of a lattice about `at`, which is looked up from `off`: each by its nearness, by how far it stands
    /// before the face, and by whether the ground is between (Chebyshev's bound on its distances: Majercik et al. 2019).
    fn eight(&self, level: &Level, at: F3, off: F3, n: F3) -> Eight {
        let grid = times(sub(off, level.origin), 1.0 / level.spacing);
        let first = grid.map(f32::floor);
        let part = sub(grid, first);
        let h = harmonics(n);
        let reach = REACH * level.spacing;
        let mut out = Eight::default();
        for k in 0..8u32 {
            let step = [k & 1, k >> 1 & 1, k >> 2].map(|v| v as i32);
            let share = [0, 1, 2].map(|a: usize| if step[a] == 1 { part[a] } else { 1.0 - part[a] });
            let linear = share[0] * share[1] * share[2];
            let place = [0, 1, 2].map(|a: usize| first[a] as i32 + step[a]);
            let Some(probe) = level.probe(place) else { continue };
            let record = self.records[probe];
            let from = level.stands(place);
            // A probe behind the face counts for little, and the turn from one to the other is soft.
            let toward = unit(sub(from, at));
            let before = 0.5 * dot(toward, n) + 0.5;
            let mut weight = before * before + 0.2;
            let way = sub(off, from);
            let far = dot(way, way).sqrt();
            let [mean, spread] = self.distance(probe, times(way, 1.0 / far.max(1e-6)), reach);
            let blur = spread.max(reach / 255.0);
            let past = (far - mean).max(0.0);
            let seen = blur * blur / (blur * blur + past * past);
            weight *= (seen * seen * seen).max(1e-4);
            weight *= record.worth();
            // Under a fifth of the light of one, a weight falls off faster: light does not come through a wall by little.
            if weight < 0.2 {
                weight *= weight * weight * 25.0;
            }
            let w = weight * linear;
            let o = record.open();
            let own = [0, 1, 2].map(|c: usize| o.mean[c] * (1.0 + (0..8).map(|k| o.order[c][k] * ORDER[k] * h[k]).sum::<f32>()).max(0.0));
            out.light = add(out.light, times(own, w));
            out.bodies += record.bodies() * w;
            out.whole += w;
            out.near += linear;
        }
        out
    }

    /// The light of a face at `at` that looks along `n`, seen along `view` (toward the eye): the close lattice's, where its
    /// bricks end the wide one's, and past that the open's. irradiance_probes.hlsli `probe_light` is this, step for step.
    pub fn light(&self, at: F3, n: F3, view: F3) -> Found {
        let mut out = Found::default();
        for level in &self.levels {
            if out.held < 1.0 {
                let off = add(at, times(add(times(n, 0.2), times(view, 0.8)), BIAS * level.spacing));
                let e = self.eight(level, at, off, n);
                if e.whole > 0.0 {
                    let share = (1.0 - out.held) * e.near.min(1.0);
                    out.light = add(out.light, times(e.light, share / e.whole));
                    out.bodies += e.bodies * share / e.whole;
                    out.held += share;
                }
            }
        }
        let rest = 1.0 - out.held;
        out.light = add(out.light, times(self.open.open().at(n).map(|v| v.max(0.0)), rest));
        out.bodies += self.open.bodies() * rest;
        out
    }

    /// The file's bytes.
    pub fn to_bytes(&self) -> Vec<u8> {
        let bricks = self.records.len() / BRICK_PROBES;
        let total = size(self.levels.iter().map(|l| l.index.len()).sum(), bricks);
        let mut out = Vec::with_capacity(total);
        out.extend(MAGIC);
        [VERSION, HEAD as u32, 0].iter().for_each(|w| out.extend(w.to_le_bytes()));
        out.extend((total as u64).to_le_bytes());
        out.extend([0; 8]);
        for l in &self.levels {
            l.origin.iter().chain([&l.spacing]).for_each(|v| out.extend(v.to_le_bytes()));
            l.bricks.iter().chain([&(l.there() as u32)]).for_each(|v| out.extend(v.to_le_bytes()));
        }
        debug_assert!(self.stage.len() < NAME);
        out.extend(self.stage.as_bytes());
        out.resize(96 + NAME, 0);
        out.extend(self.open.bytes());
        debug_assert_eq!(out.len(), HEAD);
        self.levels.iter().flat_map(|l| &l.index).for_each(|w| out.extend(w.to_le_bytes()));
        out.resize(out.len().next_multiple_of(16), 0);
        self.records.iter().for_each(|r| out.extend(r.bytes()));
        self.depths.iter().flatten().for_each(|d| out.extend(d));
        debug_assert_eq!(out.len(), total);
        let sum = sum(&out[32..]);
        out[24..32].copy_from_slice(&sum.to_le_bytes());
        out
    }

    /// Opens a file. Everything in it is held to what the bake writes: one cut short, changed or made by hand is refused
    /// whole, with why (irradiance_probes.cpp `IrradianceProbes::open`, rule for rule).
    pub fn read(bytes: &[u8]) -> Result<Probes> {
        let word = |at: usize| u32::from_le_bytes(bytes[at..at + 4].try_into().expect("four bytes"));
        let long = |at: usize| u64::from_le_bytes(bytes[at..at + 8].try_into().expect("eight bytes"));
        let real = |at: usize| f32::from_bits(word(at));
        ensure!(bytes.len() >= HEAD && bytes[..4] == MAGIC, "not a stage's probes");
        ensure!(word(4) == VERSION, "probes of version {}, this build reads {VERSION}", word(4));
        ensure!(word(8) as usize == HEAD && word(12) == 0, "a head of another shape");
        ensure!(long(16) == bytes.len() as u64 && bytes.len() % 16 == 0, "the probes are {} bytes long and say {}", bytes.len(), long(16));
        ensure!(long(24) == sum(&bytes[32..]), "the probes' sum is wrong: they are damaged");
        let mut levels = Vec::with_capacity(2);
        let (mut cells, mut count) = (0u64, 0usize);
        for at in [32, 64] {
            let (origin, spacing) = ([0, 4, 8].map(|k| real(at + k)), real(at + 12));
            ensure!(origin.iter().all(|v| v.is_finite() && v.abs() <= 1e7), "a lattice that starts nowhere");
            ensure!((1.0..=1e7).contains(&spacing), "a lattice of no size");
            let (bricks, there) = ([16, 20, 24].map(|k| word(at + k)), word(at + 28) as usize);
            ensure!(bricks.iter().all(|&b| (1..=4096).contains(&b)), "a lattice of {bricks:?} bricks");
            cells += bricks.iter().map(|&b| u64::from(b)).product::<u64>();
            ensure!(cells <= 1 << 24 && there > 0 && there < usize::from(NO_BRICK), "{there} bricks of {cells}");
            count += there;
            levels.push((Level { origin, spacing, bricks, index: Vec::new() }, count));
        }
        ensure!(count < usize::from(NO_BRICK) && size(cells as usize, count) == bytes.len(), "{count} bricks of {cells} in {} bytes", bytes.len());
        let name = &bytes[96..96 + NAME];
        let end = name.iter().position(|&b| b == 0).filter(|&n| n > 0);
        ensure!(end.is_some_and(|n| name[n..].iter().all(|&b| b == 0)), "probes of no stage");
        let stage = std::str::from_utf8(&name[..end.unwrap_or(0)])?.to_string();
        let open = Record::read(&bytes[96 + NAME..HEAD]);
        let (mut end, mut next) = (HEAD, 0usize);
        for (level, upto) in &mut levels {
            let first = end;
            end += level.bricks.iter().map(|&b| b as usize).product::<usize>() * 2;
            level.index = bytes[first..end].chunks_exact(2).map(|b| u16::from_le_bytes([b[0], b[1]])).collect();
            for &n in level.index.iter().filter(|&&n| n != NO_BRICK) {
                ensure!(usize::from(n) == next, "brick {n} is out of its order");
                next += 1;
            }
            ensure!(next == *upto, "{next} bricks on the lattices and {upto} in the file");
        }
        let at = end.next_multiple_of(16);
        ensure!(bytes[end..at].iter().all(|&b| b == 0), "the index ends in something");
        let (records, depths) = bytes[at..].split_at(count * BRICK_PROBES * RECORD);
        let records: Vec<Record> = records.chunks_exact(RECORD).map(Record::read).collect();
        let held = Held::default();
        for (n, r) in records.iter().chain([&open]).enumerate() {
            ensure!(r.0[7] >> 16 == 0, "a spare byte of probe {n} is not zero");
            for c in 0..3 {
                let bytes: [i8; 8] = std::array::from_fn(|k| r.harmonic(c, k));
                ensure!(bytes.iter().all(|&b| b != i8::MIN) && held.least(&bytes) >= 0.0, "probe {n} gives a face less than no light");
            }
        }
        let depths = depths.chunks_exact(DEPTH).map(|b| std::array::from_fn(|k| [b[2 * k], b[2 * k + 1]])).collect();
        let [close, wide]: [(Level, usize); 2] = levels.try_into().expect("two lattices");
        Ok(Probes { stage, levels: [close.0, wide.0], open, records, depths })
    }
}

// ---- The ground.

/// What a part of the ground does with light.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Matter {
    pub albedo: F3,
    /// Its own light, cd/m2.
    pub emission: F3,
    /// A sheet: lit from both sides, and no side of it is the ground's inside.
    pub sheet: bool,
}

/// A model's drawn faces in its own space, and what each is of.
#[derive(Clone, Debug, Default)]
pub struct Solid {
    /// Its corners, turned so that the face looks the way the mesh's normals do.
    pub faces: Vec<[F3; 3]>,
    pub of: Vec<u16>,
    pub matter: Vec<Matter>,
}

#[derive(Clone, Copy)]
struct Face {
    a: F3,
    e: F3,
    f: F3,
    n: F3,
    of: u32,
}

#[derive(Clone, Copy)]
struct Node {
    low: F3,
    high: F3,
    /// A leaf's first face; else its right child (the left one follows it).
    at: u32,
    count: u32,
}

type Bounds = (F3, F3);
const NO_BOUNDS: Bounds = ([f32::MAX; 3], [f32::MIN; 3]);
fn grown(b: Bounds, p: F3) -> Bounds {
    ([0, 1, 2].map(|k: usize| b.0[k].min(p[k])), [0, 1, 2].map(|k: usize| b.1[k].max(p[k])))
}

impl Face {
    fn corners(&self) -> [F3; 3] {
        [self.a, add(self.a, self.e), add(self.a, self.f)]
    }
    fn middle(&self, k: usize) -> f32 {
        self.a[k] + (self.e[k] + self.f[k]) / 3.0
    }
}

/// The stage's ground, all in its own space, and a tree of boxes over it.
#[derive(Default)]
pub struct Ground {
    faces: Vec<Face>,
    matter: Vec<Matter>,
    nodes: Vec<Node>,
    /// The cells of PLAY about what the stage places.
    play: BTreeSet<[i32; 3]>,
}

struct Hit {
    far: f32,
    face: u32,
}

impl Ground {
    /// Adds a model where a placement puts it: `rows` three of four.
    pub fn place(&mut self, solid: &Solid, rows: &[[f32; 4]; 3]) {
        let point = |p: F3| [0, 1, 2].map(|r: usize| rows[r][0] * p[0] + rows[r][1] * p[1] + rows[r][2] * p[2] + rows[r][3]);
        // A mirrored placement turns every face over.
        let columns = [0, 1, 2].map(|c: usize| [0, 1, 2].map(|r: usize| rows[r][c]));
        let mirrored = dot(cross(columns[0], columns[1]), columns[2]) < 0.0;
        let first = self.matter.len() as u32;
        self.matter.extend(&solid.matter);
        for (face, &of) in solid.faces.iter().zip(&solid.of) {
            let [a, b, c] = face.map(point);
            let (b, c) = if mirrored { (c, b) } else { (b, c) };
            let (e, f) = (sub(b, a), sub(c, a));
            let n = cross(e, f);
            if dot(n, n) > 1e-12 && [a, b, c].iter().flatten().all(|v| v.is_finite() && v.abs() < 1e6) {
                self.faces.push(Face { a, e, f, n: unit(n), of: first + u32::from(of) });
            }
        }
    }

    /// A thing the stage places stands here: the game is played about it.
    pub fn mark(&mut self, at: F3) {
        let cell = at.map(|v| (v / PLAY).floor() as i32);
        self.play.extend((0..27).map(|k| [cell[0] + k % 3 - 1, cell[1] + k / 3 % 3 - 1, cell[2] + k / 9 - 1]));
    }
    /// Whether a cube has a cell of those in it.
    fn played(&self, middle: F3, side: f32) -> bool {
        let cell = |by: f32| middle.map(|v| ((v + by) / PLAY).floor() as i32);
        let (low, high) = (cell(-0.5 * side), cell(0.5 * side));
        (low[0]..=high[0]).any(|x| (low[1]..=high[1]).any(|y| (low[2]..=high[2]).any(|z| self.play.contains(&[x, y, z]))))
    }

    pub fn len(&self) -> usize {
        self.faces.len()
    }
    pub fn is_empty(&self) -> bool {
        self.faces.is_empty()
    }

    /// Makes the tree, once everything is placed.
    pub fn close(&mut self) {
        self.nodes.clear();
        let mut faces = std::mem::take(&mut self.faces);
        if !faces.is_empty() {
            self.build(&mut faces, 0);
        }
        self.faces = faces;
    }

    fn build(&mut self, faces: &mut [Face], first: usize) {
        let all = faces.iter().fold(NO_BOUNDS, |b, t| t.corners().into_iter().fold(b, grown));
        let middles = faces.iter().fold(NO_BOUNDS, |b, t| grown(b, [0, 1, 2].map(|k: usize| t.middle(k))));
        let me = self.nodes.len();
        self.nodes.push(Node { low: all.0, high: all.1, at: first as u32, count: faces.len() as u32 });
        if faces.len() <= 4 {
            return;
        }
        // The split of least cost over sixteen bins of the widest axis (each side's faces by its box's surface).
        let wide = sub(middles.1, middles.0);
        let axis = if wide[0] >= wide[1] && wide[0] >= wide[2] { 0 } else if wide[1] >= wide[2] { 1 } else { 2 };
        const BINS: usize = 16;
        let bin = |t: &Face| (((t.middle(axis) - middles.0[axis]) / wide[axis].max(1e-20) * BINS as f32) as usize).min(BINS - 1);
        let mut bins = [(NO_BOUNDS, 0usize); BINS];
        for t in faces.iter() {
            let b = &mut bins[bin(t)];
            *b = (t.corners().into_iter().fold(b.0, grown), b.1 + 1);
        }
        let cost = |part: &[(Bounds, usize)]| {
            let (b, n) = part.iter().filter(|b| b.1 > 0).fold((NO_BOUNDS, 0), |(b, n), p| (grown(grown(b, p.0 .0), p.0 .1), n + p.1));
            let d = sub(b.1, b.0);
            if n == 0 { f32::MAX } else { (d[0] * d[1] + d[1] * d[2] + d[2] * d[0]) * n as f32 }
        };
        let whole: [f32; BINS] = std::array::from_fn(|k| if k == 0 { f32::INFINITY } else { cost(&bins[..k]) + cost(&bins[k..]) });
        let best = (1..BINS).min_by(|&a, &b| whole[a].total_cmp(&whole[b])).unwrap_or(BINS / 2);
        let mut at = 0;
        for k in 0..faces.len() {
            if bin(&faces[k]) < best {
                faces.swap(k, at);
                at += 1;
            }
        }
        if at == 0 || at == faces.len() {
            at = faces.len() / 2;
            faces.select_nth_unstable_by(at, |x, y| x.middle(axis).total_cmp(&y.middle(axis)));
        }
        let (left, right) = faces.split_at_mut(at);
        self.build(left, first);
        self.nodes[me].at = self.nodes.len() as u32;
        self.nodes[me].count = 0;
        self.build(right, first + at);
    }

    /// The nearest face on a ray within `reach`; with `any`, some face.
    fn meet(&self, from: F3, to: F3, reach: f32, any: bool) -> Option<Hit> {
        let inverse = to.map(|d| 1.0 / if d.abs() < 1e-12 { 1e-12f32.copysign(d) } else { d });
        let enters = |n: &Node, best: f32| -> Option<f32> {
            let (mut near, mut far) = (0.0f32, best);
            for a in 0..3 {
                let (p, q) = ((n.low[a] - from[a]) * inverse[a], (n.high[a] - from[a]) * inverse[a]);
                (near, far) = (near.max(p.min(q)), far.min(p.max(q)));
            }
            (near <= far * (1.0 + 1e-6)).then_some(near)
        };
        let (mut best, mut face) = (reach, None);
        let mut stack: Vec<u32> = Vec::with_capacity(64);
        stack.extend((!self.nodes.is_empty()).then_some(0));
        while let Some(k) = stack.pop() {
            let node = &self.nodes[k as usize];
            if enters(node, best).is_none() {
                continue;
            }
            if node.count == 0 {
                // The nearer child first.
                let (p, q) = (enters(&self.nodes[k as usize + 1], best), enters(&self.nodes[node.at as usize], best));
                let left = p.map(|p| (k + 1, p));
                let right = q.map(|q| (node.at, q));
                let left_first = p.unwrap_or(f32::MAX) <= q.unwrap_or(f32::MAX);
                let order = if left_first { [right, left] } else { [left, right] };
                stack.extend(order.into_iter().flatten().map(|c| c.0));
                continue;
            }
            for (i, t) in self.faces[node.at as usize..(node.at + node.count) as usize].iter().enumerate() {
                let p = cross(to, t.f);
                let det = dot(t.e, p);
                if det.abs() < 1e-12 {
                    continue;
                }
                let s = sub(from, t.a);
                let u = dot(s, p) / det;
                let q = cross(s, t.e);
                let v = dot(to, q) / det;
                let far = dot(t.f, q) / det;
                if u >= 0.0 && v >= 0.0 && u + v <= 1.0 && far > 0.0 && far < best {
                    (best, face) = (far, Some(node.at + i as u32));
                    if any {
                        return face.map(|face| Hit { far, face });
                    }
                }
            }
        }
        face.map(|face| Hit { far: best, face })
    }
}

// ---- Where the ground is: the stages' placed objects.

/// An object a stage's tables place.
#[derive(Clone, Debug)]
struct Row {
    name: String,
    mtx: Mtx,
    scale: F3,
    first_arg: i32,
    /// It goes along a path or turns: no ground.
    moves: bool,
}

/// What an archive of the stages' says: its own objects, and the zones it takes in.
#[derive(Clone, Debug, Default)]
struct Tables {
    objects: Vec<Row>,
    zones: Vec<Row>,
}

/// Every stage's objects and every object's shape, gathered a file at a time.
#[derive(Debug, Default)]
pub struct Grounds {
    stages: BTreeMap<String, Tables>,
    /// By the object's name in lower case.
    solids: BTreeMap<String, Solid>,
    /// The objects with a collision of their own.
    stood_on: BTreeSet<String>,
}

/// The tables that place objects, and the one that places zones.
const OBJECTS: [&str; 3] = ["objinfo", "mappartsinfo", "childobjinfo"];
const ZONES: &str = "stageobjinfo";
/// What the Observatory's domes' names end in, by their number from 1: the game makes the name so.
const DOMES: [&str; 6] = ["Observatory", "Well", "Kitchen", "BedRoom", "Machine", "Tower"];
/// An object smaller than this across, as it is placed, is a thing that stands on the ground (a crate, a bolt), units.
const GROUND_LEAST: f32 = 500.0;

/// A file's folder, its archive's name and its own name, in lower case: `/ObjectData/Rock.arc/rock.bdl`.
fn placed_in(file: &str) -> Option<(String, String, String)> {
    let file = file.trim_start_matches('/').to_ascii_lowercase();
    let mut parts = file.split('/');
    let (folder, archive, own) = (parts.next()?, parts.next()?, parts.next()?);
    let archive = archive.strip_suffix(".arc")?;
    parts.next().is_none().then(|| (folder.to_string(), archive.to_string(), own.to_string()))
}

/// The object whose own model a file is: the one of its archive's name.
pub fn own_model(file: &str) -> Option<String> {
    let (folder, archive, own) = placed_in(file)?;
    (folder == "objectdata" && own.split('.').next() == Some(archive.as_str())).then_some(archive)
}

/// A table's number in a column, whatever it is kept as.
fn number(t: &TableIr, row: usize, name: &str) -> Option<f32> {
    let hash = table::column_hash(name);
    let c = t.columns.iter().position(|c| c.hash == hash)?;
    match (&t.rows[row][c], t.columns[c].kind) {
        (Cell::Bits(b), Kind::Float) => Some(f32::from_bits(*b)),
        (Cell::Bits(b), Kind::Int) => {
            let shift = 32 - u32::from(t.columns[c].width.clamp(1, 32));
            Some((((b << shift) as i32) >> shift) as f32)
        }
        (Cell::Bits(b), Kind::Field) => Some(*b as f32),
        _ => None,
    }
}
fn rows_of(t: &TableIr) -> impl Iterator<Item = Row> + '_ {
    let name = t.columns.iter().position(|c| c.hash == table::column_hash("name"));
    (0..t.rows.len()).filter_map(move |row| {
        let Cell::Text(name) = &t.rows[row][name?] else { return None };
        let three = |of: &str, none: f32| ["x", "y", "z"].map(|a| number(t, row, &format!("{of}_{a}")).unwrap_or(none));
        Some(Row {
            name: String::from_utf8_lossy(name).to_ascii_lowercase(),
            mtx: Mtx::tr_degrees(three("pos", 0.0), three("dir", 0.0)),
            scale: three("scale", 1.0),
            first_arg: number(t, row, "Obj_arg0").unwrap_or(-1.0) as i32,
            moves: number(t, row, "CommonPath_ID").is_some_and(|p| p >= 0.0) || number(t, row, "RotateSpeed").is_some_and(|s| s != 0.0),
        })
    })
}

impl Grounds {
    /// A file of the disc, whatever it is.
    pub fn file(&mut self, file: &str, bytes: &[u8]) {
        let Some((folder, archive, own)) = placed_in(file) else { return };
        if folder == "objectdata" && own.strip_suffix(".kcl") == Some(archive.as_str()) {
            self.stood_on.insert(archive);
        } else if folder == "stagedata" && (own == ZONES || OBJECTS.contains(&own.as_str())) {
            if let Ok(Some(t)) = TableIr::from_bcsv(bytes) {
                let tables = self.stages.entry(archive).or_default();
                if own == ZONES { &mut tables.zones } else { &mut tables.objects }.extend(rows_of(&t));
            }
        }
    }

    /// An object's own model: the faces whose material has `matter`.
    pub fn solid(&mut self, object: String, laid: &Laid, matter: &dyn Fn(u32) -> Option<Matter>) {
        let mut out = Solid::default();
        for (shape, posed) in laid.ir.shapes.iter().zip(&laid.posed) {
            let Some(own) = matter(shape.material) else { continue };
            let of = out.matter.iter().position(|m| *m == own).unwrap_or(out.matter.len());
            if of == out.matter.len() {
                out.matter.push(own);
            }
            for t in posed.indices.chunks_exact(3) {
                let at = |k: usize| posed.positions[t[k] as usize].map(|v| v as f32);
                let up = (0..3).fold([0.0; 3], |n, k| add(n, posed.normals[t[k] as usize].map(|v| v as f32)));
                let [a, b, c] = [at(0), at(1), at(2)];
                let turned = dot(cross(sub(b, a), sub(c, a)), up) < 0.0;
                out.faces.push(if turned { [a, c, b] } else { [a, b, c] });
                out.of.push(of as u16);
            }
        }
        if !out.faces.is_empty() {
            // An object's model lies once in its archive; of two discs' worth the first stays.
            self.solids.entry(object).or_insert(out);
        }
    }

    /// Adds what was gathered of the files after these.
    pub fn merge(&mut self, after: Grounds) {
        for (name, t) in after.stages {
            let own = self.stages.entry(name).or_default();
            own.objects.extend(t.objects);
            own.zones.extend(t.zones);
        }
        for (name, s) in after.solids {
            self.solids.entry(name).or_insert(s);
        }
        self.stood_on.extend(after.stood_on);
    }

    /// A stage's ground: the objects with a collision of their own that it and its zones place and that stay where they are.
    /// A place taken by one object in more than one of the stage's scenarios is taken once.
    pub fn of(&self, stage: &str) -> Ground {
        let mut out = Ground::default();
        let mut there: BTreeSet<(String, [i32; 3])> = BTreeSet::new();
        let Some(own) = self.stages.get(&stage.to_ascii_lowercase()) else { return out };
        let zones = own.zones.iter().filter_map(|z| Some((z.mtx, self.stages.get(&z.name)?)));
        for (zone, tables) in std::iter::once((Mtx::IDENTITY, own)).chain(zones) {
            for row in &tables.objects {
                out.mark(zone.concat(&row.mtx).column(3));
            }
            for row in tables.objects.iter().filter(|r| !r.moves) {
                let dome = || Some(format!("{}{}", row.name, DOMES.get(usize::try_from(row.first_arg).ok()?.checked_sub(1)?)?.to_ascii_lowercase()));
                let found = |name: String| self.stood_on.contains(&name).then(|| self.solids.get(&name).map(|s| (name, s))).flatten();
                let Some((name, solid)) = found(row.name.clone()).or_else(|| found(dome()?)) else { continue };
                let mtx = zone.concat(&row.mtx).scaled(row.scale);
                let bounds = solid.faces.iter().flatten().fold(NO_BOUNDS, |b, p| grown(b, mtx.point(*p)));
                let size = sub(bounds.1, bounds.0);
                let place = add(bounds.0, times(size, 0.5)).map(|v| (v / 10.0).round() as i32);
                if dot(size, size).sqrt() >= GROUND_LEAST && there.insert((name, place)) {
                    out.place(solid, &mtx.m);
                }
            }
        }
        out.close();
        out
    }
}

// ---- What lights it.

/// A body far off, as the bake has it.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Lamp {
    pub toward: F3,
    /// The half angle of its disc, radians.
    pub radius: f32,
    /// Lux over pi: what a white wall square to it shows, cd/m2.
    pub light: F3,
    /// The renderer lights by it itself: only what the ground throws on of it is baked.
    pub sharp: bool,
}

impl Lamp {
    /// A place of its disc, by two numbers from 0 to 1, each as much of it as the next.
    fn to(&self, u: f32, v: f32) -> F3 {
        let radius = self.radius.min(0.5 * PI);
        let z = 1.0 - u * (1.0 - radius.cos());
        let r = (1.0 - z * z).max(0.0).sqrt();
        let [t, b] = across(self.toward);
        let (s, c) = (2.0 * PI * v).sin_cos();
        unit(add(times(self.toward, z), add(times(t, r * c), times(b, r * s))))
    }
    /// Its radiance, and its share of the sphere.
    fn spread(&self) -> (F3, f32) {
        let radius = self.radius.clamp(1e-3, 0.5 * PI);
        (times(self.light, 1.0 / (radius.sin() * radius.sin())), 0.5 * (1.0 - radius.cos()))
    }
}

/// All that comes to a stage from outside it.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Outside {
    /// Six faces of SKY_SIDE squared texels in the sky's space, cd/m2, the record's bodies left out; empty: none.
    pub sky: Vec<F3>,
    /// The stage's space to the sky's.
    pub turn: [F3; 3],
    pub lamps: Vec<Lamp>,
    /// A room: where no probe stands is no sky.
    pub room: bool,
}

/// A body of a stage's record: where it stands, its half angle (degrees), its light (lux), and whether it lights with a
/// hard edge.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Shining {
    pub toward: V3,
    pub radius: f64,
    pub light: V3,
    pub sharp: bool,
}

impl Outside {
    /// A stage's: its sky, and its bodies where `celestial::place_of` has them.
    pub fn of(stage: &Stage, sky: Option<&SmallSky>, bodies: &[Shining]) -> Outside {
        let rows = celestial::turn_rows(stage.turn);
        let lamp = |s: &Shining| Lamp {
            toward: unit(s.toward.map(|v| v as f32)),
            radius: s.radius.to_radians() as f32,
            light: s.light.map(|v| (v / std::f64::consts::PI) as f32),
            sharp: s.sharp,
        };
        let portals = stage.portals.iter().map(|p| lamp(&Shining { toward: p.toward, radius: p.radius, light: p.light, sharp: false }));
        // In a room the bodies are past its walls: the windows' rows say what comes in.
        let bodies: &[Shining] = if stage.interior { &[] } else { bodies };
        let lamps = bodies.iter().map(lamp).chain(portals).collect();
        let sky = sky.filter(|_| !stage.interior).map_or(Vec::new(), |s| s.0.iter().map(|c| times(*c, stage.scale as f32)).collect());
        // The rows turn the sky into the stage; a direction of the stage goes back by their columns.
        Outside { sky, turn: [0, 1, 2].map(|r: usize| [0, 1, 2].map(|c: usize| rows[c][r] as f32)), lamps, room: stage.interior }
    }

    /// The sky's light along a direction that meets nothing.
    fn along(&self, d: F3) -> F3 {
        if self.sky.is_empty() {
            return [0.0; 3];
        }
        let (face, u, v) = sky_hdr::place(self.turn.map(|r| f64::from(dot(r, d))));
        let texel = |v: f64| ((v * SKY_SIDE as f64) as usize).min(SKY_SIDE - 1);
        self.sky[(face * SKY_SIDE + texel(v)) * SKY_SIDE + texel(u)]
    }
    fn wide(&self) -> impl Iterator<Item = &Lamp> {
        self.lamps.iter().filter(|l| !l.sharp)
    }
}

/// A sky of SKY_SIDE texels a face side with the record's bodies left out, the art's white as 1: what a bake keeps of it.
#[derive(Clone, Debug, PartialEq)]
pub struct SmallSky(Vec<F3>);

impl SmallSky {
    /// `levels`: the sky and its halves.
    pub fn of(levels: &[Sky]) -> SmallSky {
        let Some(sky) = levels.iter().find(|l| l.side <= 256).or(levels.last()) else { return SmallSky(Vec::new()) };
        let fill = sky.fill().map(|v| v as f32);
        let wide = (sky.side / SKY_SIDE).max(1);
        let mut out = Vec::with_capacity(6 * SKY_SIDE * SKY_SIDE);
        for n in 0..6 * SKY_SIDE * SKY_SIDE {
            let (face, y, x) = (n / (SKY_SIDE * SKY_SIDE), n / SKY_SIDE % SKY_SIDE, n % SKY_SIDE);
            let (mut sum, mut count) = ([0.0f32; 3], 0.0f32);
            // A sky smaller than the bake's gives a texel to more than one.
            let (u, v) = (x * sky.side / SKY_SIDE, y * sky.side / SKY_SIDE);
            for k in 0..wide * wide {
                let at = (face * sky.side + v + k / wide) * sky.side + u + k % wide;
                if !sky.own[at] {
                    sum = add(sum, sky.light[at]);
                    count += 1.0;
                }
            }
            out.push(if count > 0.0 { times(sum, 1.0 / count) } else { fill });
        }
        SmallSky(out)
    }
}

// ---- The bake.

impl Level {
    /// The bricks that hold the ground at a spacing, numbered from `first`; None: they and what is there go past `bytes`.
    /// `play`: only the ones near what the stage places.
    fn about(ground: &Ground, spacing: f32, play: bool, first: usize, bytes: usize) -> Option<Level> {
        let root = ground.nodes.first()?;
        let brick = spacing * BRICK as f32;
        // What is looked up stands up to a bias off its face, and a brick's probes are asked for from a step before its first
        // to a step after its last.
        let room = (1.0 + BIAS) * spacing;
        let off = times(SET_OFF, spacing);
        let cell = |v: F3, by: f32| [0, 1, 2].map(|k: usize| ((v[k] + by - off[k]) / brick).floor());
        let (low, high) = (cell(root.low, -room), cell(root.high, room));
        let bricks = [0, 1, 2].map(|k: usize| f64::from(high[k] - low[k]) + 1.0);
        if bricks.iter().any(|&b| b > 4096.0) || bricks.iter().product::<f64>() * 2.0 > bytes as f64 / 4.0 {
            return None;
        }
        let bricks = bricks.map(|b| b as u32);
        let origin = add(times(low, brick), off);
        let mut there = vec![false; bricks.iter().map(|&b| b as usize).product()];
        let mut count = first;
        for t in &ground.faces {
            let corners = t.corners();
            let (low, high) = corners.into_iter().fold(NO_BOUNDS, grown);
            let cell = |v: f32, k: usize| (((v - origin[k]) / brick).floor().max(0.0) as u32).min(bricks[k] - 1);
            let span = [0, 1, 2].map(|k: usize| cell(low[k] - room, k)..=cell(high[k] + room, k));
            for k in span[2].clone() {
                for j in span[1].clone() {
                    for i in span[0].clone() {
                        let n = ((k * bricks[1] + j) * bricks[0] + i) as usize;
                        let middle = add(origin, times([i, j, k].map(|v| v as f32 * BRICK as f32 + 1.5), spacing));
                        if there[n] || !in_box(&corners, t.n, middle, (2.5 + BIAS) * spacing) || play && !ground.played(middle, brick) {
                            continue;
                        }
                        there[n] = true;
                        count += 1;
                        if count >= usize::from(NO_BRICK) || size(there.len(), count) > bytes {
                            return None;
                        }
                    }
                }
            }
        }
        let mut next = first as u16;
        let mut number = |t: &bool| {
            let own = if *t { next } else { NO_BRICK };
            next += u16::from(*t);
            own
        };
        let index = there.iter().map(&mut number).collect();
        (count > first).then_some(Level { origin, spacing, bricks, index })
    }

    /// The two lattices at the closest spacing, in steps of a twelfth, whose bricks go in `bytes`. A stage too large to have
    /// close ones all over has them where it is played, and the wide ones all over.
    fn closest(ground: &Ground, bytes: usize) -> Option<[Level; 2]> {
        let steps = std::iter::successors(Some(SPACING_LEAST), |s| Some(s * 1.083)).take_while(|s| *s < 1e6);
        steps.into_iter().find_map(|s| {
            let close = Level::about(ground, s, s > SPACING_WIDE && !ground.play.is_empty(), 0, bytes)?;
            let wide = Level::about(ground, s * WIDER, false, close.there(), bytes)?;
            (size(close.index.len() + wide.index.len(), close.there() + wide.there()) <= bytes).then_some([close, wide])
        })
    }
}

/// Whether a triangle touches a cube: the three kinds of separating axes (Akenine-Moller 2001).
fn in_box(corners: &[F3; 3], n: F3, middle: F3, half: f32) -> bool {
    let p = corners.map(|c| sub(c, middle));
    if (0..3).any(|k| p.iter().all(|v| v[k] > half) || p.iter().all(|v| v[k] < -half)) {
        return false;
    }
    if dot(n, p[0]).abs() > half * (n[0].abs() + n[1].abs() + n[2].abs()) {
        return false;
    }
    let edges = [sub(p[1], p[0]), sub(p[2], p[1]), sub(p[0], p[2])];
    edges.iter().all(|e| {
        [[0.0, -e[2], e[1]], [e[2], 0.0, -e[0]], [-e[1], e[0], 0.0]].iter().all(|axis| {
            let at = p.map(|v| dot(v, *axis));
            let r = half * (axis[0].abs() + axis[1].abs() + axis[2].abs());
            at[0].min(at[1]).min(at[2]) <= r && at[0].max(at[1]).max(at[2]) >= -r
        })
    })
}

/// Does `work` for each number below `count` on every core, and gives what each made in order.
fn on_every_core<T: Send>(count: usize, work: &(dyn Fn(usize) -> T + Sync)) -> Vec<T> {
    let threads = std::thread::available_parallelism().map_or(4, |n| n.get()).min(count.max(1));
    const RUN: usize = 64;
    let next = AtomicUsize::new(0);
    let mut runs: Vec<(usize, Vec<T>)> = std::thread::scope(|scope| {
        let one = || {
            let mut own = Vec::new();
            loop {
                let first = next.fetch_add(RUN, Ordering::Relaxed);
                if first >= count {
                    return own;
                }
                own.push((first, (first..(first + RUN).min(count)).map(work).collect()));
            }
        };
        let each: Vec<_> = (0..threads).map(|_| scope.spawn(one)).collect();
        each.into_iter().flat_map(|t| t.join().expect("a thread of the bake")).collect()
    });
    runs.sort_by_key(|r| r.0);
    runs.into_iter().flat_map(|r| r.1).collect()
}

/// What a probe's ray met, kept between the bounces: light as records hold it.
#[derive(Clone, Copy)]
struct Seen {
    /// A face of the ground, the top bit for its other side; NOTHING: the open; BACK: the ground from inside.
    face: u32,
    far: f32,
    /// What comes of it before any light is thrown on: of the sky and its own glow, and of the sharp bodies.
    lasting: u32,
    bodies: u32,
}
const OTHER: u32 = 1 << 31;
const NOTHING: u32 = u32::MAX;
const BACK: u32 = u32::MAX - 1;

/// The R2 sequence, two numbers from 0 to 1 (Roberts 2018).
fn r2(n: usize) -> [f32; 2] {
    [0.754_877_666_246_69, 0.569_840_290_998_05].map(|s| ((n as f64 + 0.5) * s).fract() as f32)
}

/// Of light seen, the light and the bodies' share of it.
fn gathered(seen: &[(F3, F3, f32, f32)]) -> (Light, f32) {
    let whole: f32 = seen.iter().map(|s| luma(s.1) * s.2).sum();
    let bodies: f32 = seen.iter().map(|s| s.3 * s.2).sum();
    (Light::of(seen.iter().map(|s| (s.0, s.1, s.2))), if whole > 1e-12 { bodies / whole } else { 0.0 })
}

/// The light where nothing stands between.
fn open_sky(outside: &Outside, held: &Held) -> Record {
    const ALL: usize = 4096;
    let mut seen: Vec<_> = spiral(ALL).iter().map(|&d| (d, outside.along(d), 1.0 / ALL as f32, 0.0)).collect();
    for l in outside.wide() {
        let (light, share) = l.spread();
        seen.extend((0..DISC_RAYS).map(|k| {
            let [u, v] = r2(k);
            (l.to(u, v), light, share / DISC_RAYS as f32, luma(light))
        }));
    }
    let (light, bodies) = gathered(&seen);
    Record::pack(&light, bodies, 1.0, held)
}

/// Bakes a stage's probes in at most `bytes`; None for a stage with no ground. The same ground and light give the same
/// bytes on every run, whatever the number of cores.
pub fn bake(stage: &str, ground: &Ground, outside: &Outside, bytes: usize) -> Option<Probes> {
    let levels = Level::closest(ground, bytes)?;
    let held = Held::default();
    let cells: Vec<(usize, [i32; 3])> = levels.iter().enumerate().flat_map(|(l, level)| level.places().map(move |p| (l, p))).collect();
    let count = cells.len();
    let mut probes = Probes {
        stage: stage.to_string(),
        levels,
        open: open_sky(outside, &held),
        records: vec![Record::default(); count],
        depths: vec![[[0; 2]; OCTA * OCTA]; count],
    };
    let places: Vec<F3> = cells.iter().map(|&(l, c)| probes.levels[l].stands(c)).collect();
    let rays = spiral(RAYS);

    // What every ray meets, once, and how much of each wide body's disc a probe sees.
    let met: Vec<(Vec<Seen>, Vec<u32>)> = on_every_core(count, &|n| {
        let seen = rays.iter().enumerate().map(|(r, &d)| ray(ground, outside, places[n], d, r2(n * RAYS + r))).collect();
        let discs = outside.wide().map(|l| {
            (0..DISC_RAYS).fold(0u32, |bits, k| {
                let [u, v] = r2(k);
                bits | u32::from(ground.meet(places[n], l.to(u, v), f32::MAX, true).is_none()) << k
            })
        });
        (seen, discs.collect())
    });

    // How much of each texel of the distances a ray is: a lobe about it.
    let lobes: Vec<[f32; RAYS]> = (0..OCTA * OCTA)
        .map(|t| {
            let d = octa_direction(((t % OCTA) as f32 + 0.5) / OCTA as f32, ((t / OCTA) as f32 + 0.5) / OCTA as f32);
            let w: [f32; RAYS] = std::array::from_fn(|r| dot(d, rays[r]).max(0.0).powi(48));
            let whole: f32 = w.iter().sum();
            w.map(|v| v / whole.max(1e-12))
        })
        .collect();
    probes.depths = on_every_core(count, &|n| {
        let reach = REACH * probes.levels[cells[n].0].spacing;
        let far: [f32; RAYS] = std::array::from_fn(|r| {
            let s = &met[n].0[r];
            // The ground from inside is near however far it is: a probe in a wall is no witness of what is past it.
            (if s.face == BACK { 0.2 * s.far } else { s.far }).min(reach) / reach
        });
        std::array::from_fn(|t| {
            let mean: f32 = (0..RAYS).map(|r| lobes[t][r] * far[r]).sum();
            let square: f32 = (0..RAYS).map(|r| lobes[t][r] * far[r] * far[r]).sum();
            [mean, (square - mean * mean).max(0.0).sqrt()].map(|v| (v * 255.0).round().clamp(0.0, 255.0) as u8)
        })
    });
    let free: Vec<bool> = met.iter().map(|m| (m.0.iter().filter(|s| s.face == BACK).count() as f32) < INSIDE * RAYS as f32).collect();

    let mut made: Vec<(Light, f32)> = Vec::new();
    let mut worth: Vec<f32> = Vec::new();
    for bounce in 0..=BOUNCES {
        made = on_every_core(count, &|n| {
            let (seen, discs) = &met[n];
            let mut all: Vec<(F3, F3, f32, f32)> = Vec::with_capacity(RAYS + discs.len() * DISC_RAYS);
            for (s, &d) in seen.iter().zip(&rays) {
                let (mut light, mut bodies) = (add(from_shared_exponent(s.lasting), from_shared_exponent(s.bodies)), luma(from_shared_exponent(s.bodies)));
                if bounce > 0 && s.face != NOTHING && s.face != BACK {
                    let face = &ground.faces[(s.face & !OTHER) as usize];
                    let normal = if s.face & OTHER == 0 { face.n } else { times(face.n, -1.0) };
                    let found = probes.light(add(places[n], times(d, s.far)), normal, normal);
                    let thrown = by(found.light, ground.matter[face.of as usize].albedo);
                    light = add(light, thrown);
                    bodies += luma(thrown) * found.bodies;
                }
                all.push((d, light, 1.0 / RAYS as f32, bodies));
            }
            for (l, bits) in outside.wide().zip(discs) {
                let (light, share) = l.spread();
                for k in (0..DISC_RAYS).filter(|k| bits >> k & 1 != 0) {
                    let [u, v] = r2(k);
                    all.push((l.to(u, v), light, share / DISC_RAYS as f32, luma(light)));
                }
            }
            gathered(&all)
        });
        worth = free.iter().map(|&f| f32::from(u8::from(f))).collect();
        fill(&probes.levels, &cells, &mut made, &mut worth);
        probes.records = (0..count).map(|n| Record::pack(&made[n].0, made[n].1, worth[n], &held)).collect();
    }
    if outside.room {
        // Each probe by how much of the room it sees: one past its walls sees none of it.
        let sees = |n: usize| met[n].0.iter().filter(|s| s.face != NOTHING && s.face != BACK).count() as f32;
        let there: Vec<(Light, f32)> = (0..count).filter(|&n| worth[n] == 1.0).map(|n| (made[n].0, sees(n))).collect();
        let whole: f32 = there.iter().map(|t| luma(t.0.mean) * t.1).sum();
        let bodies: f32 = (0..count).filter(|&n| worth[n] == 1.0).map(|n| made[n].1 * luma(made[n].0.mean) * sees(n)).sum();
        probes.open = Record::pack(&Light::mixed(&there), if whole > 0.0 { bodies / whole } else { 0.0 }, 1.0, &held);
    }
    Some(probes)
}

/// One ray of a probe: what it met, and what that gives before any light is thrown on.
fn ray(ground: &Ground, outside: &Outside, from: F3, d: F3, [u, v]: [f32; 2]) -> Seen {
    let Some(hit) = ground.meet(from, d, f32::MAX, false) else {
        return Seen { face: NOTHING, far: f32::MAX, lasting: shared_exponent(outside.along(d)), bodies: shared_exponent([0.0; 3]) };
    };
    let face = &ground.faces[hit.face as usize];
    let matter = &ground.matter[face.of as usize];
    let front = dot(face.n, d) < 0.0;
    if !front && !matter.sheet {
        return Seen { face: BACK, far: hit.far, lasting: shared_exponent([0.0; 3]), bodies: shared_exponent([0.0; 3]) };
    }
    // The sharp bodies' light on it: one ray to a place of the disc, another for every ray and probe.
    let normal = if front { face.n } else { times(face.n, -1.0) };
    let at = add(add(from, times(d, hit.far)), times(normal, 1e-4 * hit.far + 0.05));
    let mut lit = [0.0; 3];
    for l in outside.lamps.iter().filter(|l| l.sharp) {
        let to = l.to(u, v);
        let facing = dot(normal, to);
        if facing > 0.0 && ground.meet(at, to, f32::MAX, true).is_none() {
            lit = add(lit, times(l.light, facing));
        }
    }
    Seen {
        face: hit.face | if front { 0 } else { OTHER },
        far: hit.far,
        lasting: shared_exponent(matter.emission),
        bodies: shared_exponent(by(lit, matter.albedo)),
    }
}

/// A probe in the ground takes the mean of its neighbours that have light, a brick deep: what a face between it and them is
/// lit by when no free probe is near.
fn fill(levels: &[Level; 2], cells: &[(usize, [i32; 3])], made: &mut [(Light, f32)], worth: &mut [f32]) {
    for _ in 0..BRICK {
        let mut filled = Vec::new();
        for n in (0..cells.len()).filter(|&n| worth[n] == 0.0) {
            let about = (0..27).map(|k| [k % 3 - 1, k / 3 % 3 - 1, k / 9 - 1]).filter(|s| *s != [0; 3]);
            let near: Vec<usize> = about
                .filter_map(|s| levels[cells[n].0].probe([0, 1, 2].map(|a: usize| cells[n].1[a] + s[a])))
                .filter(|&p| worth[p] > 0.0)
                .collect();
            if !near.is_empty() {
                let light = Light::mixed(&near.iter().map(|&p| (made[p].0, 1.0)).collect::<Vec<_>>());
                filled.push((n, (light, near.iter().map(|&p| made[p].1).sum::<f32>() / near.len() as f32)));
            }
        }
        for (n, m) in filled {
            (made[n], worth[n]) = (m, FILLED);
        }
    }
}
