//! The pak's section of surfaces, stages and skies: `NPBR`, version 1. The renderer maps it and reads it where it lies
//! (runtime/include/galaxy/render/pbr/pbr_pak.h): the surface records are one buffer a shader loads from by a number,
//! four loads of four words, and nothing in it has to be opened, sorted or copied first.
//!
//! Little-endian; every section starts at a multiple of sixteen bytes and follows the one before it, so one content has
//! one form: cooked twice, the bytes are the same. The header is 64 bytes, then 32 for each of the nine sections, in this
//! order:
//!
//!   keys     16  a signature (materials_table.rs `signature`), its first record and how many it has, by signature
//!   records  64  SurfaceRecord, by signature and then by their words; a map in one is a number of `maps`
//!   uses     16  a model (`model_key`), a material of it, its record, by model and material
//!   maps     16  a texture record's two hashes (nebula_cooked_texture.h), in order
//!   stages  768  a name, its `Celestial` (celestial.h) and its `StageSky`, by name
//!   skies    96  a name, its cube's shape, its stars, its mean light and the length and sum of its texels
//!   mips     16  where each level of each cube's texels lies in the sky's own stream
//!   cells     8  the first star and the count of each cell of each cube with stars
//!   stars    16  a direction in the sky's space, and an illuminance of one shared exponent
//!
//! A sky's texels are large and are read one sky at a time, so they are a stream of their own (`SkyStream`): the levels
//! one after another, the largest first, each six faces of rows of texels of one shared exponent (RGB9E5).

use super::art_split::{self, Cover, Split};
use super::celestial::{self, Painted, SkyBodies, Stage, STAGE_BYTES};
use super::census_invariants::{albedo_range, each_model, pulses, stage_of, stem, walk, Tables};
use super::debake::{luma, srgb_to_linear, V3};
use super::debake_map::{clean_model, vertex_stops, Art, Laid, Picture};
use super::hit_record::{self, Class, Reading};
use super::materials_table::{self, encoded, shared_exponent, texture_slot, ArtColour, Family, SurfaceRecord, Transport, ART_MOST, NO_TEXTURE};
use super::model_ir::{self, ModelIr};
use super::place_light;
use super::programs::Written;
use super::rt_measure;
use super::sky_hdr::{Drawn, Sky, SIDE_MOST, SKY_SUN_SIDE, STAR_CELLS};
use super::texture::xxh64;
use super::Stats;
use anyhow::{bail, ensure, Context, Result};
use std::collections::{BTreeMap, BTreeSet};
use std::path::Path;

pub const MAGIC: [u8; 4] = *b"NPBR";
pub const VERSION: u32 = 1;
/// The section's file in the store, and the folder of the skies' streams, each by its sky's name.
pub const PATH: &str = "NebulaData/Surfaces.npbr";
pub const SKIES: &str = "NebulaData/Sky";
const HEADER: usize = 64;
const SECTION: usize = 32;
/// How long each section's rows are, in the file's order.
pub const STRIDES: [usize; 9] = [16, 64, 16, 16, 768, 96, 16, 8, 16];
const HEAD: usize = HEADER + SECTION * STRIDES.len();
/// The most rows a section may have: what no cook comes near, and no faulty count passes.
const MOST: [u64; 9] = [1 << 20, 1 << 20, 1 << 20, 1 << 19, 4096, 4096, 4096 * 13, 4096 * CELLS as u64, 1 << 26];
/// A sky's cells, where it has stars.
pub const CELLS: usize = 6 * STAR_CELLS * STAR_CELLS;
/// The form of a sky's texels: three of nine bits and an exponent of five.
const SHARED_EXPONENT: u32 = 1;
const NAME: usize = 32;

/// The sum the section and a sky's texels are held to: FNV-1a's 64 bits over their words.
pub fn sum(bytes: &[u8]) -> u64 {
    bytes.chunks_exact(4).fold(0xCBF2_9CE4_8422_2325, |h, w| (h ^ u64::from(u32::from_le_bytes([w[0], w[1], w[2], w[3]]))).wrapping_mul(0x100_0000_01B3))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Key {
    pub signature: u64,
    pub first: u32,
    pub count: u32,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub struct Use {
    pub model: u64,
    pub material: u32,
    pub record: u32,
}

/// What a stage's air and its stars take from its sky: all in the stage's space and in cd/m2, the same for as long as
/// the stage is there.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct StageSky {
    /// The sky's mean light overhead, about the horizon and underfoot, its bodies left out.
    pub zenith: [f32; 3],
    pub horizon: [f32; 3],
    pub nadir: [f32; 3],
    /// The tint an area of the stage may give its air, and nothing else of the light: between these, channel by channel,
    /// over the stage's own air; and the most times its own density.
    pub air_low: [f32; 3],
    pub air_high: [f32; 3],
    pub air_density: f32,
    /// The catalogue's seed, and its stars a steradian.
    pub star_seed: u32,
    pub star_density: f32,
    /// Which body is the stage's one sun; u32::MAX: none has a disc.
    pub sun: u32,
    /// The lighting sky's least mean, cd/m2 (celestial.tsv lighting); 0: the drawn sky as it is.
    pub lighting: f32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct StageRow {
    pub name: String,
    /// celestial.h `Celestial`.
    pub celestial: Box<[u8; STAGE_BYTES]>,
    pub sky: StageSky,
}

#[derive(Clone, Debug, PartialEq)]
pub struct SkyRow {
    pub name: String,
    pub side: u32,
    pub mip_first: u32,
    pub mip_count: u32,
    pub cell_first: u32,
    pub cell_count: u32,
    pub star_first: u32,
    pub star_count: u32,
    /// Its mean light with its bodies left out, the art's white as 1.
    pub fill: [f32; 3],
    /// Its stream's length and sum.
    pub bytes: u64,
    pub sum: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Mip {
    pub at: u64,
    pub side: u32,
    pub bytes: u32,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct StarRow {
    pub toward: [f32; 3],
    pub light: u32,
}

/// The section, open.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Pack {
    pub keys: Vec<Key>,
    pub records: Vec<SurfaceRecord>,
    pub uses: Vec<Use>,
    pub maps: Vec<[u64; 2]>,
    pub stages: Vec<StageRow>,
    pub skies: Vec<SkyRow>,
    pub mips: Vec<Mip>,
    pub cells: Vec<[u32; 2]>,
    pub stars: Vec<StarRow>,
}

/// A model as `uses` names it: its file's xxh64 and its name together, for two files of the disc hold the same bytes and
/// are of different materials (a planet's and its twin's).
pub fn model_key(name: &str, file: u64) -> u64 {
    xxh64(&[&file.to_le_bytes(), name.as_bytes()].concat())
}

/// The texels of one sky, by its name.
pub struct SkyStream {
    pub name: String,
    pub bytes: Vec<u8>,
    /// SkyRow.sum: two skies of one sum and one length are one picture.
    pub sum: u64,
}

/// Takes each sky's texels as they are cooked, half a gigabyte of them at the most: no two skies are held at once.
pub type TakeSky<'a> = dyn FnMut(SkyStream) -> Result<()> + 'a;
/// Told the share of the section's skies done, 0 to 1; an error stops the cook.
pub type Tell<'a> = dyn FnMut(f64) -> Result<()> + 'a;

fn put_name(out: &mut Vec<u8>, name: &str) {
    let mut cell = [0u8; NAME];
    cell[..name.len()].copy_from_slice(name.as_bytes());
    out.extend(cell);
}
fn put3(out: &mut Vec<u8>, v: [f32; 3]) {
    v.iter().for_each(|v| out.extend(v.to_le_bytes()));
}
fn word(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().expect("four bytes"))
}
fn long(b: &[u8], at: usize) -> u64 {
    u64::from_le_bytes(b[at..at + 8].try_into().expect("eight bytes"))
}
fn real(b: &[u8], at: usize) -> f32 {
    f32::from_bits(word(b, at))
}
fn three(b: &[u8], at: usize) -> [f32; 3] {
    [real(b, at), real(b, at + 4), real(b, at + 8)]
}
fn name(b: &[u8]) -> Result<String> {
    let end = b[..NAME].iter().position(|&c| c == 0).filter(|&n| n > 0).context("a row has no name")?;
    ensure!(b[end..NAME].iter().all(|&c| c == 0) && b[..end].is_ascii(), "a name ends in something");
    Ok(String::from_utf8_lossy(&b[..end]).into_owned())
}

impl Pack {
    /// The section's bytes.
    pub fn to_bytes(&self) -> Vec<u8> {
        let mut parts: [Vec<u8>; 9] = Default::default();
        for k in &self.keys {
            parts[0].extend(k.signature.to_le_bytes());
            parts[0].extend(k.first.to_le_bytes());
            parts[0].extend(k.count.to_le_bytes());
        }
        self.records.iter().flat_map(|r| r.words).for_each(|w| parts[1].extend(w.to_le_bytes()));
        for u in &self.uses {
            parts[2].extend(u.model.to_le_bytes());
            parts[2].extend(u.material.to_le_bytes());
            parts[2].extend(u.record.to_le_bytes());
        }
        self.maps.iter().flatten().for_each(|h| parts[3].extend(h.to_le_bytes()));
        for s in &self.stages {
            let out = &mut parts[4];
            put_name(out, &s.name);
            out.extend(s.celestial.iter());
            put3(out, s.sky.zenith);
            out.extend(s.sky.star_density.to_le_bytes());
            put3(out, s.sky.horizon);
            out.extend(s.sky.star_seed.to_le_bytes());
            put3(out, s.sky.nadir);
            out.extend(s.sky.sun.to_le_bytes());
            put3(out, s.sky.air_low);
            out.extend(s.sky.air_density.to_le_bytes());
            put3(out, s.sky.air_high);
            out.extend(s.sky.lighting.to_le_bytes());
        }
        for s in &self.skies {
            let out = &mut parts[5];
            put_name(out, &s.name);
            for w in [s.side, SHARED_EXPONENT, s.mip_first, s.mip_count, s.cell_first, s.cell_count, s.star_first, s.star_count] {
                out.extend(w.to_le_bytes());
            }
            put3(out, s.fill);
            out.extend([0; 4]);
            out.extend(s.bytes.to_le_bytes());
            out.extend(s.sum.to_le_bytes());
        }
        for m in &self.mips {
            parts[6].extend(m.at.to_le_bytes());
            parts[6].extend(m.side.to_le_bytes());
            parts[6].extend(m.bytes.to_le_bytes());
        }
        self.cells.iter().flatten().for_each(|w| parts[7].extend(w.to_le_bytes()));
        for s in &self.stars {
            put3(&mut parts[8], s.toward);
            parts[8].extend(s.light.to_le_bytes());
        }

        let total = parts.iter().fold(HEAD, |at, p| (at + p.len()).next_multiple_of(16));
        let mut body = Vec::with_capacity(total - HEADER);
        let mut at = HEAD;
        for (k, p) in parts.iter().enumerate() {
            body.extend((k as u32 + 1).to_le_bytes());
            body.extend((STRIDES[k] as u32).to_le_bytes());
            for v in [p.len() / STRIDES[k], at, p.len()] {
                body.extend((v as u64).to_le_bytes());
            }
            at = (at + p.len()).next_multiple_of(16);
        }
        for p in &parts {
            body.extend(p);
            body.resize(body.len().next_multiple_of(16), 0);
        }
        let mut out = Vec::with_capacity(total);
        out.extend(MAGIC);
        for w in [VERSION, HEAD as u32, STRIDES.len() as u32] {
            out.extend(w.to_le_bytes());
        }
        out.extend((total as u64).to_le_bytes());
        out.extend(sum(&body).to_le_bytes());
        out.resize(HEADER, 0);
        out.extend(body);
        debug_assert_eq!(out.len(), total);
        out
    }

    /// Opens a section. Every count, place and number in it is held to what the cook writes: a file cut short, changed
    /// or made by hand is refused whole, with why. What opens is written again to the same bytes.
    pub fn read(bytes: &[u8]) -> Result<Pack> {
        ensure!(bytes.len() >= HEAD && bytes[..4] == MAGIC, "not a section of surfaces and skies");
        ensure!(word(bytes, 4) == VERSION, "surfaces and skies of version {}, this build reads {VERSION}", word(bytes, 4));
        ensure!(word(bytes, 8) as usize == HEAD && word(bytes, 12) as usize == STRIDES.len(), "a head of another shape");
        ensure!(long(bytes, 16) == bytes.len() as u64 && bytes.len() % 16 == 0, "the section is {} bytes long and says {}", bytes.len(), long(bytes, 16));
        ensure!(bytes[32..HEADER].iter().all(|&b| b == 0), "a spare word of the head is not zero");
        ensure!(long(bytes, 24) == sum(&bytes[HEADER..]), "the section's sum is wrong: it is damaged");
        let mut at = HEAD;
        let mut parts: Vec<&[u8]> = Vec::new();
        for (k, &stride) in STRIDES.iter().enumerate() {
            let row = &bytes[HEADER + k * SECTION..][..SECTION];
            let (kind, own, count, offset, size) = (word(row, 0), word(row, 4), long(row, 8), long(row, 16), long(row, 24));
            ensure!(kind == k as u32 + 1 && own as usize == stride, "section {k} is of another kind");
            ensure!(count <= MOST[k] && size == count * stride as u64, "section {k} cannot have {count} rows in {size} bytes");
            ensure!(offset == at as u64 && size <= (bytes.len() - at) as u64, "section {k} lies outside its place");
            parts.push(&bytes[at..at + size as usize]);
            let end = at + size as usize;
            at = end.next_multiple_of(16);
            ensure!(at <= bytes.len() && bytes[end..at].iter().all(|&b| b == 0), "section {k} ends in something");
        }
        ensure!(at == bytes.len(), "there is more after the last section");

        let rows = |k: usize| parts[k].chunks_exact(STRIDES[k]);
        let mut out = Pack {
            keys: rows(0).map(|b| Key { signature: long(b, 0), first: word(b, 8), count: word(b, 12) }).collect(),
            records: rows(1)
                .map(|b| {
                    let mut words = [0u32; 16];
                    words.iter_mut().enumerate().for_each(|(k, v)| *v = word(b, k * 4));
                    SurfaceRecord { words }
                })
                .collect(),
            uses: rows(2).map(|b| Use { model: long(b, 0), material: word(b, 8), record: word(b, 12) }).collect(),
            maps: rows(3).map(|b| [long(b, 0), long(b, 8)]).collect(),
            mips: rows(6).map(|b| Mip { at: long(b, 0), side: word(b, 8), bytes: word(b, 12) }).collect(),
            cells: rows(7).map(|b| [word(b, 0), word(b, 4)]).collect(),
            stars: rows(8).map(|b| StarRow { toward: three(b, 0), light: word(b, 12) }).collect(),
            ..Pack::default()
        };
        for b in rows(4) {
            let (record, sky) = b[NAME..].split_at(STAGE_BYTES);
            out.stages.push(StageRow {
                name: name(b)?,
                celestial: Box::new(record.try_into().expect("a record")),
                sky: StageSky {
                    zenith: three(sky, 0),
                    star_density: real(sky, 12),
                    horizon: three(sky, 16),
                    star_seed: word(sky, 28),
                    nadir: three(sky, 32),
                    sun: word(sky, 44),
                    air_low: three(sky, 48),
                    air_density: real(sky, 60),
                    air_high: three(sky, 64),
                    lighting: real(sky, 76),
                },
            });
        }
        for b in rows(5) {
            let at = &b[NAME..];
            ensure!(word(at, 4) == SHARED_EXPONENT && word(at, 44) == 0, "a sky of an unknown form");
            out.skies.push(SkyRow {
                name: name(b)?,
                side: word(at, 0),
                mip_first: word(at, 8),
                mip_count: word(at, 12),
                cell_first: word(at, 16),
                cell_count: word(at, 20),
                star_first: word(at, 24),
                star_count: word(at, 28),
                fill: three(at, 32),
                bytes: long(at, 48),
                sum: long(at, 56),
            });
        }
        out.check()?;
        Ok(out)
    }

    /// What the rows must be to each other; the cook holds itself to it too (pbr_pak.cpp `PbrPak::open`, rule for rule).
    pub fn check(&self) -> Result<()> {
        let mut at = 0u64;
        for (n, k) in self.keys.iter().enumerate() {
            ensure!(n == 0 || self.keys[n - 1].signature < k.signature, "signature {:016x} is out of its order", k.signature);
            ensure!(k.count > 0 && u64::from(k.first) == at, "signature {:016x} has no records of its own", k.signature);
            at += u64::from(k.count);
        }
        ensure!(at == self.records.len() as u64, "{at} records by the signatures and {} in the table", self.records.len());
        for (n, r) in self.records.iter().enumerate() {
            let held = |w: u32| w & NO_TEXTURE == NO_TEXTURE || ((w & NO_TEXTURE) as usize) < self.maps.len();
            ensure!(r.words[11..15].iter().all(|&w| held(w)), "record {n} names a map the table does not hold");
            let height = r.words[15] as u16;
            ensure!(height == materials_table::NO_HEIGHT || usize::from(height) < self.maps.len(), "record {n} names a height the table does not hold");
        }
        ensure!(self.uses.windows(2).all(|w| (w[0].model, w[0].material) < (w[1].model, w[1].material)), "the uses are out of their order");
        ensure!(self.uses.iter().all(|u| (u.record as usize) < self.records.len()), "a material of a record that is not there");
        ensure!(self.maps.windows(2).all(|w| w[0] < w[1]), "the maps are out of their order");

        let light = |v: [f32; 3]| v.iter().all(|v| v.is_finite() && *v >= 0.0);
        ensure!(self.stages.windows(2).all(|w| w[0].name < w[1].name), "the stages are out of their order");
        for s in &self.stages {
            celestial::check(&s.celestial, self.skies.len() as u32).map_err(|e| anyhow::anyhow!("{}: {e}", s.name))?;
            ensure!(s.sky.sun == celestial::sun_of(&s.celestial), "{}: its sun is not the one it names", s.name);
            let stars = s.sky.star_density.is_finite() && s.sky.star_density >= 0.0;
            let lit = s.sky.lighting.is_finite() && s.sky.lighting >= 0.0;
            ensure!(light(s.sky.zenith) && light(s.sky.horizon) && light(s.sky.nadir) && stars && lit, "{}: its sky is no light", s.name);
            let air = s.sky.air_low.iter().zip(s.sky.air_high).all(|(&low, high)| low > 0.0 && low <= 1.0 && high >= 1.0 && high.is_finite());
            ensure!(air && s.sky.air_density.is_finite() && s.sky.air_density >= 1.0, "{}: its air has no bounds", s.name);
        }
        ensure!(self.skies.windows(2).all(|w| w[0].name < w[1].name), "the skies are out of their order");
        let (mut mips, mut cells, mut stars) = (0u64, 0u64, 0u64);
        for s in &self.skies {
            ensure!(s.side.is_power_of_two() && s.side as usize <= SIDE_MOST, "{}: a sky of {} texels a side", s.name, s.side);
            ensure!(light(s.fill), "{}: its mean is no light", s.name);
            ensure!(u64::from(s.mip_first) == mips && s.mip_count == s.side.trailing_zeros() + 1, "{}: its levels are not its own", s.name);
            mips += u64::from(s.mip_count);
            ensure!(mips <= self.mips.len() as u64, "{}: levels the table does not hold", s.name);
            let mut at = 0u64;
            for (k, m) in self.mips[s.mip_first as usize..mips as usize].iter().enumerate() {
                let bytes = 24 * u64::from(s.side >> k).pow(2);
                ensure!(m.side == s.side >> k && u64::from(m.bytes) == bytes && m.at == at, "{}: level {k} is out of its place", s.name);
                at = (at + bytes).next_multiple_of(16);
            }
            ensure!(s.bytes == at, "{}: its texels are {} bytes and {at} by its levels", s.name, s.bytes);
            let count = if s.star_count > 0 { CELLS as u32 } else { 0 };
            ensure!(u64::from(s.cell_first) == cells && s.cell_count == count && u64::from(s.star_first) == stars, "{}: its stars are not its own", s.name);
            cells += u64::from(s.cell_count);
            stars += u64::from(s.star_count);
            ensure!(cells <= self.cells.len() as u64 && stars <= self.stars.len() as u64, "{}: stars the table does not hold", s.name);
            let mut at = 0u64;
            for c in &self.cells[s.cell_first as usize..cells as usize] {
                ensure!(u64::from(c[0]) == at, "{}: a cell of stars out of its place", s.name);
                at += u64::from(c[1]);
            }
            ensure!(at == u64::from(s.star_count), "{}: {at} stars by its cells and {} in all", s.name, s.star_count);
        }
        ensure!(
            mips == self.mips.len() as u64 && cells == self.cells.len() as u64 && stars == self.stars.len() as u64,
            "levels, cells or stars of no sky"
        );
        let unit = |v: [f32; 3]| (v.iter().map(|v| v * v).sum::<f32>() - 1.0).abs() < 1e-3;
        ensure!(self.stars.iter().all(|s| unit(s.toward)), "a star with no direction");
        Ok(())
    }

    /// Adds a cooked sky: its row, its levels, its stars; its texels are the stream that comes back. A sky's name is
    /// past every one before it.
    /// `levels`: the sky and its halves (Sky::levels).
    pub fn add_sky(&mut self, name: &str, levels: &[Sky]) -> SkyStream {
        let sky = &levels[0];
        let (cells, stars) = if sky.stars.is_empty() { Default::default() } else { sky.cells() };
        let mut row = SkyRow {
            name: name.to_string(),
            side: sky.side as u32,
            mip_first: self.mips.len() as u32,
            mip_count: levels.len() as u32,
            cell_first: self.cells.len() as u32,
            cell_count: cells.len() as u32,
            star_first: self.stars.len() as u32,
            star_count: stars.len() as u32,
            fill: wide_level(levels).fill().map(|v| v as f32),
            bytes: 0,
            sum: 0,
        };
        let mut bytes = Vec::with_capacity(sky.light.len() * 16 / 3 + 16 * levels.len());
        for level in levels {
            let at = bytes.len();
            level.light.iter().for_each(|c| bytes.extend(shared_exponent(*c).to_le_bytes()));
            self.mips.push(Mip { at: at as u64, side: level.side as u32, bytes: (bytes.len() - at) as u32 });
            bytes.resize(bytes.len().next_multiple_of(16), 0);
        }
        (row.bytes, row.sum) = (bytes.len() as u64, sum(&bytes));
        self.cells.extend(cells);
        self.stars.extend(stars.iter().map(|s| StarRow { toward: s.toward.map(|v| v as f32), light: shared_exponent(s.light.map(|v| v as f32)) }));
        self.skies.push(row);
        SkyStream { name: name.to_string(), sum: self.skies[self.skies.len() - 1].sum, bytes }
    }
}

/// The level a sky's wide means are taken from: texels of a third of a degree are fine enough for thirty degrees.
fn wide_level(levels: &[Sky]) -> &Sky {
    levels.iter().find(|l| l.side <= 256).unwrap_or(&levels[0])
}

// ---- What a stage takes from its sky.

/// The most times its own density an area may make a stage's air.
const AIR_DENSITY: f32 = 2.0;
/// How far a channel of the air's tint may go past what the sky itself shows somewhere.
const AIR_ROOM: f64 = 1.25;

/// `levels`: the stage's cooked sky and its halves, None where it has none; `record` its `Celestial`.
pub fn stage_sky(stage: &Stage, levels: Option<&[Sky]>, record: &[u8; STAGE_BYTES]) -> StageSky {
    let sky = levels.map(wide_level);
    let rows = celestial::turn_rows(stage.turn);
    let about = |within: &dyn Fn(f64) -> bool| -> V3 {
        let mean = sky.and_then(|s| s.mean(&|d| f64::from(u8::from(within(celestial::turned(&rows, d)[1])))));
        mean.unwrap_or([0.0; 3]).map(|v| v * stage.scale)
    };
    // Within thirty degrees of straight up and of straight down, and within fifteen of the horizon.
    let (zenith, horizon, nadir) = (about(&|up| up > 0.866), about(&|up| up.abs() < 0.2588), about(&|up| up < -0.866));
    // The colours the stage's own air scatters: what its sky and its bodies (a room's windows) give, each at a luminance
    // of one; an area's tint stays among these.
    let given = stage.bodies.iter().map(|b| b.light).chain(stage.portals.iter().map(|p| p.light));
    let seen: Vec<V3> = [zenith, horizon, nadir].into_iter().chain(given).filter(|c| luma(*c) > 1e-6).map(|c| c.map(|v| v / luma(c))).collect();
    let end = |pick: &dyn Fn(f64, f64) -> f64| [0, 1, 2].map(|k: usize| seen.iter().fold(1.0, |a, c| pick(a, c[k])));
    StageSky {
        zenith: zenith.map(|v| v as f32),
        horizon: horizon.map(|v| v as f32),
        nadir: nadir.map(|v| v as f32),
        air_low: end(&f64::min).map(|v| (v / AIR_ROOM).max(0.05) as f32),
        air_high: end(&f64::max).map(|v| (v * AIR_ROOM).min(4.0) as f32),
        air_density: AIR_DENSITY,
        star_seed: star_seed(stage),
        star_density: levels.map_or(0.0, |l| (l[0].stars.len() as f64 / (4.0 * std::f64::consts::PI)) as f32),
        sun: celestial::sun_of(record),
        lighting: stage.lighting as f32,
    }
}

/// A sky's catalogue hangs on its models alone: two stages under one sky see the same stars.
pub fn star_seed(stage: &Stage) -> u32 {
    xxh64(stage.sky.join(" ").as_bytes()) as u32
}

// ---- A surface's record.

/// How a surface's record stands to the game's own art.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Fit {
    /// The mean difference of the record's colour from the split art's, over the art's mean luminance.
    pub off: f64,
    pub map: bool,
    pub vertex: bool,
}

/// Points a record's art is found over.
const FIT_POINTS: usize = 1024;
/// How much more of the art a map, the vertex colour or a base has to bring in to be worth its place in a record.
const FIT_WORTH: f64 = 0.005;
/// Two fits this near each other are alike: the one that shows more of its map is taken.
const FIT_ALIKE: f64 = 0.001;
/// What colour a record adds that its art has not (the mean of its channels' spread past the art's own, over the art's mean luminance)
/// counts this much beside the luminance it is off by. By luminance alone a blue costs next to nothing: Bonefin's coast, grey stone
/// whose stages take a half off, was held by a form that left the dark of it vivid blue.
const FIT_STAIN: f64 = 0.5;
/// Paint on a mesh's corners this dark (the mean gain that takes it out, in stops: one and a half times) is not left to
/// a record's own colour: the record reads the corners' colour, where the gains reach it (held_stops).
const PAINT_DARK: f64 = 0.585;
/// How much further off its art a record that reads the corners' colour may be, for the paint's sake.
const PAINT_WORTH: f64 = 0.05;

/// What a record holds of a material's colour.
struct Colour {
    /// The albedo's slot, its index the material's own map.
    slot: u32,
    /// Surface::read_by of it.
    by: u8,
    art: ArtColour,
    fit: Fit,
}

/// The `gain` and `base` of least squares for pairs (what the gain is times, what the base is times) and their targets.
fn least(pairs: &[([f64; 2], f64)]) -> [f64; 2] {
    let (mut aa, mut ab, mut bb, mut ay, mut by) = (0.0, 0.0, 0.0, 0.0, 0.0);
    for ([a, b], y) in pairs {
        aa += a * a;
        ab += a * b;
        bb += b * b;
        ay += a * y;
        by += b * y;
    }
    let most = f64::from(ART_MOST);
    let alone = |xx: f64, xy: f64| if xx > 1e-9 { (xy / xx).clamp(-most, most) } else { 0.0 };
    let d = aa * bb - ab * ab;
    // Two that tell the same story are one.
    if d <= 1e-6 * aa * bb || d <= 1e-12 {
        return if aa >= bb { [alone(aa, ay), 0.0] } else { [0.0, alone(bb, by)] };
    }
    let gain = ((ay * bb - by * ab) / d).clamp(-most, most);
    [gain, alone(bb, by - gain * ab)]
}

/// A paint's split `x` with its painted reflections at `level` (art_split::at_level). One whose stages take a half off is read there with
/// its reflections in, or with them out: the reading as bright as what the stages show over the reflection's whole picture is the
/// paint's. A bean planet's fur leads from its corners' colour to a dark one by a map near white; with that map out the half took
/// nothing off, a flat green three times as bright. However far apart the two lie, what the stages show decides: Bonefin's shell and
/// its fish's bones are nearly black in the game, and a moss ball beside a light one is dark green.
fn read_at_level(laid: &Laid, m: &model_ir::MaterialIr, material: usize, x: Split, level: f64) -> Split {
    if !x.sunk {
        return art_split::at_level(m, x, level);
    }
    let bright = |split: &Split| {
        let art = Art { laid, m, split };
        let (points, _) = art.points(material, 256);
        points.iter().map(|(shape, at)| three_luma(art.shown_with(*shape, at, false, None).0)).sum::<f64>().max(1e-6)
    };
    let mut greys: Vec<f64> = x.view_maps.iter().filter_map(|&n| laid.picture(m, n)).flat_map(|(p, _)| p.texels.iter().map(grey_of)).collect();
    greys.sort_by(f64::total_cmp);
    let raised = art_split::at_level(m, x, level);
    let (Ok(plain), false) = (art_split::split_under(m, level), greys.is_empty()) else { return raised };
    // The reflection's picture in equal shares, each at its middle.
    let steps = 0..REFLECTION_SHARES;
    let shown = steps.map(|n| art_split::split(m).map_or(0.0, |x| bright(&art_split::at_level(m, x, greys[greys.len() * (2 * n + 1) / (2 * REFLECTION_SHARES)])))).sum::<f64>();
    let off = |split: &Split| (bright(split) * REFLECTION_SHARES as f64 / shown.max(1e-6)).ln().abs();
    if off(&plain) < off(&raised) { plain } else { raised }
}

/// How many shares of a painted reflection's picture `read_at_level` runs the stages at.
const REFLECTION_SHARES: usize = 8;

fn grey_of(t: &[u8; 4]) -> f64 {
    (f64::from(t[0]) + f64::from(t[1]) + f64::from(t[2])) / 765.0
}

fn three_luma(c: [f64; 4]) -> f64 {
    luma([c[0], c[1], c[2]].map(|v| srgb_to_linear(v.clamp(0.0, 1.0))))
}

/// Whether a map lies on the mesh by a coordinate the mesh holds: one of its own, or a picture laid by the place, which the
/// cook writes there (place_light.rs laid). The game makes others from the place, the normal or a colour; a record reads its
/// map by the mesh's alone. Melty Molten's domes add the lava's heat by their height over it, and a record that held that ramp
/// laid it round them by the mesh's coordinates: half yellow, half black. So no ramp laid by the place is such a picture.
fn lies_on_the_mesh(laid: &Laid, m: &model_ir::MaterialIr, map: u8, coord: u8) -> bool {
    m.coords.get(usize::from(coord)).is_some_and(|c| (4..=11).contains(&c.source))
        || place_light::laid(m).is_some_and(|l| l.0 == coord) && laid.picture(m, map).is_some_and(|(p, _)| !p.ramp)
}

/// Whether a map of an art is a picture on the surface: its texels differ (Picture::varies), and the mesh says where they lie. One
/// read by the normal or the look is a reflection: a record reads its map by the mesh's own coordinates alone.
fn pictures(laid: &Laid, m: &model_ir::MaterialIr, map: u8, coord: u8) -> bool {
    lies_on_the_mesh(laid, m, map, coord) && laid.picture(m, map).is_some_and(|(p, _)| p.varies())
}

/// Water shows what lies under and over it by its own optics; its art is the console's foam and shine, read where it has a
/// picture of its own colour and by nothing else (a fall's sheet takes its white water from the map's alpha).
fn shows_pictures(family: Family) -> bool {
    family != Family::Water
}

/// Whether a record has lost the picture its art draws: a lake of mud or lava in one flat colour. The cook stops on one
/// (made_of). `flat`: its signature's row gives one colour in the art's place (albedo=).
fn picture_lost(laid: &Laid, m: &model_ir::MaterialIr, split: &Split, family: Family, map: Option<[u64; 2]>, flat: bool) -> bool {
    let mut maps = BTreeSet::new();
    split.art[..3].iter().for_each(|&id| split.full.maps(id, &mut maps));
    map.is_none() && !flat && shows_pictures(family) && maps.iter().any(|f| pictures(laid, m, f.map, f.coord))
}

/// A material's art as a record holds it (ArtColour): one map of the mesh, the vertex colour or not, a gain and a base.
/// The art's stages can mix more than one map; the record takes the map, and the form, that leave the least of it out,
/// and `Fit::off` says how much that is. With `pictured` a map that is a picture (`pictures`) is always kept, as faintly as the
/// game shows it (ArtColour::detail). `level` and `over`: CleanMaterial's. `based`: the record has room for a base.
/// `lit`: a surface, which keeps its hue past white (Art::surface), and no light.
fn colour_of(art: &Art, material: usize, level: f64, over: f64, based: bool, lit: bool, pictured: bool) -> Colour {
    colour_over(art, &[], material, level, over, based, lit, pictured, None)
}

/// `colour_over` for a material with dark paint on its corners (PAINT_DARK). A record that reads no corner colour holds
/// the paint's mean as its own colour and loses the gains that take it out: the surface stands near black. So it is
/// found again among the forms that read the corners' colour, and that one is taken where it is nearly as near its art.
#[allow(clippy::too_many_arguments)]
fn colour_painted(art: &Art, others: &[model_ir::MaterialIr], material: usize, level: f64, over: f64, based: bool, lit: bool, pictured: bool, painted: bool, made: Option<&FinishedMap>) -> Colour {
    let free = colour_over(art, others, material, level, over, based, lit, pictured, made);
    if !painted || free.art.vertex_on_map || free.art.vertex_on_base {
        return free;
    }
    let held = colour_over_forms(art, others, material, level, over, based, lit, pictured, made, true);
    if held.fit.off <= free.fit.off + PAINT_WORTH { held } else { free }
}

/// Whether the paint on a material's corners is dark (PAINT_DARK) and its row takes it out.
fn paint_is_dark(clean: &super::debake_map::CleanMaterial, model: &str, name: &str) -> bool {
    let (sum, n) = clean.shapes.iter().flat_map(|s| s.1.iter()).fold((0.0, 0usize), |(sum, n), &v| (sum + v, n + 1));
    n > 0 && sum / n as f64 >= PAINT_DARK && super::pack_tables::debake_share(model, name) > 0.0
}

/// A finished picture in the model's maps' place (finished.rs).
struct FinishedMap<'a> {
    plan: &'a finished::Plan,
    picture: &'a Picture,
    /// The map whose painted light is out of the picture, and so out of what it is held to (Art::shown_with).
    swap: Option<(u32, &'a Picture)>,
}

/// The place of a finished picture among a material's (map, coordinate) pairs.
const MADE_PAIR: (u8, u8) = (u8::MAX, u8::MAX);

/// `colour_of`; with `made` the one map is that picture.
#[allow(clippy::too_many_arguments)]
fn colour_over(art: &Art, others: &[model_ir::MaterialIr], material: usize, level: f64, over: f64, based: bool, lit: bool, pictured: bool, made: Option<&FinishedMap>) -> Colour {
    colour_over_forms(art, others, material, level, over, based, lit, pictured, made, false)
}

/// `colour_over`; with `corners` only the forms that read the corners' colour over the map and whatever stands beside it.
/// `others`: the material with each other picture the game gives its map (Written::swapped). The one line is found over them all:
/// over the file's alone, a dark red one, the white egg of Good Egg's boss, which the game shows by another, was salmon.
#[allow(clippy::too_many_arguments)]
fn colour_over_forms(art: &Art, others: &[model_ir::MaterialIr], material: usize, level: f64, over: f64, based: bool, lit: bool, pictured: bool, made: Option<&FinishedMap>, corners: bool) -> Colour {
    let arts: Vec<Art> = std::iter::once(art.m).chain(if made.is_some() { &[] } else { others }).map(|m| Art { laid: art.laid, m, split: art.split }).collect();
    let (own, _) = art.points(material, FIT_POINTS);
    let points: Vec<(usize, super::debake_map::At, &Art)> = arts.iter().flat_map(|a| own.iter().map(move |(shape, at)| (*shape, *at, a))).collect();
    let first = |c: [f64; 4]| [c[0], c[1], c[2]];
    let mut maps = BTreeSet::new();
    art.split.art[..3].iter().for_each(|&id| art.split.full.maps(id, &mut maps));
    let maps: BTreeSet<(u8, u8)> = if made.is_some() { BTreeSet::from([MADE_PAIR]) } else { maps.into_iter().map(|f| (f.map, f.coord)).collect() };
    let both: Vec<(V3, V3)> = points
        .iter()
        .map(|(shape, at, art)| {
            let (held, open) = match made {
                Some(m) if m.plan.still => m.plan.seen(art, *shape, at, m.swap),
                _ => art.shown_with(*shape, at, false, made.and_then(|m| m.swap)),
            };
            let held = first(held);
            // Only light takes a surface past white with its hue to keep. A program with no light in it clips the paint
            // itself, a channel at a time, and that is the paint's colour (an orange of twice itself is yellow).
            if lit && art.split.lit { (art_split::hue_kept(held, open), open.map(|v| v.max(0.0))) } else { (held, held) }
        })
        .collect();
    let target: Vec<V3> = both.iter().map(|b| b.0.map(|v| srgb_to_linear((v / over).clamp(0.0, 1.0)) * level.exp2())).collect();
    let shown: Vec<V3> = target.iter().map(|t| t.map(encoded)).collect();
    // The same before the screen's limit: where the stages only multiply, a gain past 1 says it exactly, and the record's
    // own limit (ArtColour::at) does what the console's did. Found beside the limited one; the nearer is taken.
    let past = lit && art.split.lit && both.iter().any(|b| b.1.iter().any(|&v| v > 1.0));
    let by = encoded(level.exp2());
    let opened: Vec<V3> = both.iter().zip(&shown).map(|(b, s)| if b.1.iter().any(|&v| v > 1.0) { b.1.map(|v| v / over * by) } else { *s }).collect();
    let vertex: Vec<V3> = points
        .iter()
        .map(|(shape, at, art)| {
            let mut sum = [0.0; 3];
            for (&v, share) in at.corner.iter().zip(at.share) {
                let own = first(art.colours(&art.laid.meshes[*shape], v)[0]);
                (0..3).for_each(|k| sum[k] += own[k] * share);
            }
            sum
        })
        .collect();
    let whole = target.iter().map(|t| luma(*t)).sum::<f64>().max(1e-9);
    let texels_of = |(map, coord): (u8, u8)| -> Vec<V3> {
        if let Some(m) = made {
            return points.iter().map(|(shape, at, _)| first(m.picture.at(m.plan.place(art.laid, *shape, at), m.plan.wrap))).collect();
        }
        let read = |(shape, at, art): &(usize, super::debake_map::At, &Art)| {
            art.laid.picture(art.m, map).map_or([1.0; 3], |(p, wrap)| first(p.at(art.coordinate(*shape, coord, at), wrap)))
        };
        points.iter().map(read).collect()
    };
    let slot_of = |(map, coord): (u8, u8)| {
        if let Some(m) = made {
            return m.plan.slot();
        }
        let source = art.m.coords.get(usize::from(coord)).map_or(4, |c| c.source);
        texture_slot(u32::from(map), source.saturating_sub(4).min(7), art.laid.picture(art.m, map).map_or([1, 1], |p| p.1))
    };
    let by_of = |(_, coord): (u8, u8)| if made.is_some() { 0 } else { read_by(art.m, coord) };
    let off_of = |texels: &[V3], own: ArtColour| -> f64 {
        let each = target.iter().enumerate().map(|(n, t)| {
            let c = if lit { own.at(texels[n], vertex[n]) } else { own.light_at(texels[n], vertex[n]) };
            luma([0, 1, 2].map(|k: usize| (t[k] - c[k]).abs()))
        });
        each.sum::<f64>() / whole
    };
    let spread = |c: &V3| c[0].max(c[1]).max(c[2]) - c[0].min(c[1]).min(c[2]);
    let stain_of = |texels: Option<&[V3]>, own: ArtColour| -> f64 {
        let each = target.iter().enumerate().map(|(n, t)| {
            let texel = texels.map_or([1.0; 3], |x| x[n]);
            let c = if lit { own.at(texel, vertex[n]) } else { own.light_at(texel, vertex[n]) };
            (spread(&c) - spread(t)).max(0.0)
        });
        each.sum::<f64>() / whole
    };
    // Every form of a record's art over the texels of one map at one strength, and what each leaves out.
    let forms = [(false, false, false), (true, false, false), (false, false, true), (true, false, true), (false, true, true), (true, true, true)];
    let each_form = |map: Option<&[V3]>, detail: f32, told: &mut dyn FnMut(f64, ArtColour, bool)| {
        for (shown, (on_map, on_base, base)) in [&shown, &opened].into_iter().take(1 + usize::from(past)).flat_map(|s| forms.map(|f| (s, f))) {
            // Without a map the gain is a colour, and a base says nothing new but beside the vertex colour.
            if base && (!based || map.is_none() && on_map == on_base) || corners && (!on_map || base && !on_base) {
                continue;
            }
            let texel = |n: usize| map.map_or([1.0; 3], |m| m[n]);
            let seen = |n: usize, k: usize| if detail < 1.0 { 1.0 + (texel(n)[k] - 1.0) * f64::from(detail) } else { texel(n)[k] };
            let mut own = ArtColour { vertex_on_map: on_map, vertex_on_base: on_base, detail, ..ArtColour::MAP };
            for k in 0..3 {
                let pairs: Vec<([f64; 2], f64)> = (0..points.len())
                    .map(|n| {
                        let a = seen(n, k) * if on_map { vertex[n][k] } else { 1.0 };
                        let b = if !base { 0.0 } else if on_base { vertex[n][k] } else { 1.0 };
                        ([a, b], shown[n][k])
                    })
                    .collect();
                let [g, b] = least(&pairs);
                (own.gain[k], own.base[k]) = (g as f32, b as f32);
            }
            told(map.map_or_else(|| off_of(&vec![[1.0; 3]; points.len()], own), |m| off_of(m, own)), own, base);
        }
    };
    let mut best: Option<(f64, Colour)> = None;
    #[cfg(test)]
    tests::FORMS.with(|f| f.borrow_mut().push((String::new(), None, 0.0, 0.0, ArtColour::MAP)));
    for map in std::iter::once(None).chain(maps.iter().copied().map(Some)) {
        let texels = map.map(texels_of);
        let held = made.is_some() || map.is_none_or(|(map, coord)| lies_on_the_mesh(art.laid, art.m, map, coord));
        each_form(texels.as_deref(), 1.0, &mut |off, own, base| {
            let vertex = own.vertex_on_map || own.vertex_on_base;
            let plain = off + FIT_WORTH * f64::from(u8::from(map.is_some()) + u8::from(vertex) + u8::from(base));
            let stain = stain_of(texels.as_deref(), own);
            let cost = plain + FIT_STAIN * stain;
            #[cfg(test)]
            tests::FORMS.with(|f| f.borrow_mut().push((art.m.name.clone(), map, plain, if held { stain } else { f64::MAX }, own)));
            if held && !matches!(&best, Some(b) if b.0 <= cost) {
                best = Some((cost, Colour { slot: map.map_or(NO_TEXTURE, slot_of), by: map.map_or(0, by_of), art: own, fit: Fit { off, map: map.is_some(), vertex } }));
            }
        });
    }
    let best = best.expect("one choice at least").1;
    let drawn: Vec<(u8, u8)> = maps.into_iter().filter(|&(map, coord)| made.map_or_else(|| pictures(art.laid, art.m, map, coord), |m| m.picture.varies())).collect();
    if best.fit.map || !pictured || drawn.is_empty() {
        return best;
    }
    // A surface the game draws a picture on keeps it. At its whole strength the map said less than the paint on the mesh:
    // it is a pattern laid faintly over that paint (Bubble Breeze's mud over the swamp's shade, Dark Matter Plant's lava),
    // and a record holds one or the other at full strength. So it is found again with the strength beside it, which
    // holds both; of those as near as makes no matter the strongest.
    if points.is_empty() {
        return Colour { slot: slot_of(drawn[0]), by: by_of(drawn[0]), art: ArtColour::MAP, fit: Fit { off: 0.0, map: true, vertex: false } };
    }
    // By what the record holds of it: a map that hardly changes under the points can be told from the base only by numbers
    // past the record's (8 at the most).
    let held = |own: ArtColour| SurfaceRecord::pack(&materials_table::Surface { art: own, ..materials_table::Surface::default() }).unpack().art;
    let mut kept: Vec<(f64, f64, (u8, u8), ArtColour)> = Vec::new();
    for &map in &drawn {
        let texels = texels_of(map);
        for step in 1..=materials_table::DETAIL_STEPS {
            each_form(Some(&texels), step as f32 / materials_table::DETAIL_STEPS as f32, &mut |_, own, _| {
                let own_held = held(own);
                let (off, stain) = (off_of(&texels, own_held), stain_of(Some(&texels), own_held));
                #[cfg(test)]
                tests::FORMS.with(|f| f.borrow_mut().push((format!("{} faintly", art.m.name), Some(map), off, stain, own)));
                kept.push((off + FIT_STAIN * stain, off, map, own));
            });
        }
    }
    let least_off = kept.iter().fold(f64::MAX, |a, k| a.min(k.0));
    let (_, off, map, own) = kept
        .into_iter()
        .filter(|k| k.0 <= least_off + FIT_ALIKE)
        .max_by(|a, b| a.3.detail.total_cmp(&b.3.detail).then(b.0.total_cmp(&a.0)))
        .expect("a form at least");
    Colour { slot: slot_of(map), by: by_of(map), art: own, fit: Fit { off, map: true, vertex: own.vertex_on_map || own.vertex_on_base } }
}

/// The finished colour pictures (finished.rs), here so that no line of another lane's module list is needed.
#[path = "finished.rs"]
pub mod finished;

/// Surfaces whose art takes its corner colour as a mask (corner_tint.rs), here for the same reason.
#[path = "corner_tint.rs"]
pub mod corner_tint;

/// A record off its art by more than this, and by more than TINT_GAIN less with its corners tinted, is given corner tints.
const TINT_OFF: f64 = 0.05;
const TINT_GAIN: f64 = 0.03;

/// Where the game file keeps a finished picture: by its record's image id (rt_records.cpp rt_picture_path).
pub fn picture_path(hash: u64) -> String {
    format!("NebulaData/Surfaces/{hash:016x}.ntex")
}

/// The gains in stops found for a model's vertices (RTGN): what the finished surfaces are read through. What else the
/// cook found of each material is kept for finished_colour, which reads this model's records next.
pub(super) fn cooked_stops(model: &str, laid: &Laid, tables: &Tables, written: &Written) -> Result<Vec<Vec<f64>>> {
    let (made, stops) = made_of(model, laid, tables, written)?;
    let mut kept = super::debake_map::kept();
    let found = made
        .into_iter()
        .filter_map(|one| {
            let i = one.material as usize;
            let (cleaned, level, over) = std::mem::take(kept.get_mut(i)?);
            let family = tables.materials.row(one.signature, model, &laid.ir.materials[i].name).and_then(|row| tables.substances.get(&row.substance))?.family;
            Some((one.material, Cooked { pictured: shows_pictures(family), level, over, cleaned, made: one }))
        })
        .collect();
    COOKED.with(|c| *c.borrow_mut() = found);
    Ok(stops)
}

/// What the last cooked_stops on this thread found of each material.
struct Cooked {
    made: Made,
    level: f64,
    over: f64,
    cleaned: Option<(u32, Vec<[u8; 4]>)>,
    /// Its substance shows pictures (shows_pictures).
    pictured: bool,
}

thread_local! {
    static COOKED: std::cell::RefCell<BTreeMap<u32, Cooked>> = const { std::cell::RefCell::new(BTreeMap::new()) };
}

// shade_core.hlsli kShadeBaseMost.
const SHADE_BASE_MOST: f64 = 0.9;

/// The mean colour a finished record shows over its material, linear, as the renderer reads it (the census judges it):
/// its art over the model's map, finished picture or none and the vertex colours, under the corner words the game file
/// holds (rt_shade.hlsli: `look * clean`). `maps` is the section's. A finished picture or corner tints are made again
/// as the cook makes them, and taken only where they are the ones the record names. None: the record's map is none of
/// the material's, or its picture is not the one this importer makes.
pub(super) fn finished_colour(art: &Art, material: usize, s: &materials_table::Surface, maps: &[[u64; 2]], lit: bool, gains: &[Vec<f64>], share: f64) -> Option<[f64; 3]> {
    COOKED.with(|c| {
        let cooked = c.borrow();
        read_finished(art, cooked.get(&(material as u32)), material, s, maps, lit, gains, share)
    })
}

#[allow(clippy::too_many_arguments)]
fn read_finished(art: &Art, cooked: Option<&Cooked>, material: usize, s: &materials_table::Surface, maps: &[[u64; 2]], lit: bool, gains: &[Vec<f64>], share: f64) -> Option<[f64; 3]> {
    let (laid, m) = (art.laid, art.m);
    let slot = s.texture[0];
    let named = if slot & NO_TEXTURE == NO_TEXTURE { None } else { Some(*maps.get((slot & NO_TEXTURE) as usize)?) };
    // One of the game's own pictures without its dither (`undither`): it is read as that picture.
    let named = named.map(|n| (0..8u8).find(|&map| undithered(laid, m, map) == Some(n)).and_then(|map| map_hashes(art, map)).unwrap_or(n));
    // The art as the cook split it: a paint's picture keeps its painted reflection (art_split::split_under).
    let under = cooked.filter(|c| (art.split.under_read || art.split.sunk) && c.made.surface.metalness == 0.0);
    let under = under.and_then(|_| {
        let level = reflection_level(laid, m, art.split)?;
        if art.split.sunk { Some(read_at_level(laid, m, material, art_split::split(m).ok()?, level)) } else { art_split::split_under(m, level).ok() }
    });
    let split = under.as_ref().unwrap_or(art.split);
    let cooks = Art { laid, m, split };

    let finished = named.filter(|n| n[1] & !0xFF == finished::MADE_MARK);
    if s.thick.is_some_and(|t| t.is_lava()) {
        // Its map is the cook's picture of the lava, and what it shows of the scene's light is none of the picture's.
        let own = cooked?.made.surface.texture[0] & NO_TEXTURE;
        let picture = super::lava_picture::of(laid, material, split, (own != NO_TEXTURE).then_some(own as u8));
        let count = picture.texels.len() as f64;
        let light = picture.texels.iter().fold([0.0; 3], |sum, t| std::array::from_fn(|c| sum[c] + srgb_to_linear(f64::from(t[c]) / 255.0) / count));
        let record = super::texture::glow_record(picture.size[0], picture.size[1], picture.texels).ok()?;
        return (finished.map(|n| n[0]) == Some(long(&record, 32))).then_some(light);
    }
    if let Some(one) = cooked.map(|c| &c.made).filter(|one| has_lines_elsewhere(one)) {
        // Its map is its lines' picture, and gives no colour.
        let record = lines_record(laid, one)?;
        return (finished.map(|n| n[0]) == Some(long(&record, 32))).then(|| s.art.base.map(|v| srgb_to_linear(f64::from(v))));
    }
    let picture_of_its_own = match (finished, cooked) {
        (Some(n), Some(c)) => Some(
            // A still picture's row is not at hand here: the plan that makes the record's picture is the one.
            [false, true].into_iter().find_map(|still| {
                let moves = finished::Moves { still, ..Default::default() };
                let plan = finished::plan(laid, material, split, rt_measure::base_coordinate(m), moves).ok()?;
                let cleaned = c.cleaned.as_ref().and_then(|(texture, texels)| {
                    let drawn = laid.pictures.get(*texture as usize)?.as_ref()?;
                    Some((*texture, Picture::new(drawn.width, drawn.height, texels.clone())))
                });
                let cut = c.made.surface.texture[0] & NO_TEXTURE;
                let texels = plan.draw(&cooks, material, c.over, lit, cleaned.as_ref().map(|(t, p)| (*t, p)), (cut != NO_TEXTURE).then_some(cut as u8));
                let record = super::texture::made_record(plan.size[0], plan.size[1], texels.clone()).ok()?;
                if long(&record, 32) != n[0] {
                    return None;
                }
                Some((Picture::new(plan.size[0] as usize, plan.size[1] as usize, texels), plan, cleaned.is_some()))
            })?,
        ),
        (Some(_), None) => return None,
        (None, _) => None,
    };
    let mapped = match named {
        Some(want) if picture_of_its_own.is_none() => {
            let mut read = BTreeSet::new();
            split.art[..3].iter().for_each(|&id| split.full.maps(id, &mut read));
            let found = read.into_iter().map(|f| (f.map, f.coord)).find(|&pair| slot_of(laid, m, pair) & !NO_TEXTURE == slot & !NO_TEXTURE && map_hashes(art, pair.0) == Some(want));
            Some(found?)
        }
        _ => None,
    };
    // Corner tints: a record that is not the one the art's forms give, where the cook's second pass makes it so. (A base
    // form is read as any record is.)
    let tint = cooked.filter(|c| lit && picture_of_its_own.is_none() && s.art != c.made.surface.art).and_then(|c| {
        let choices = tint_choices(laid, m, split, &c.made, c.pictured);
        let based = s.metalness == 0.0 || s.f0_from_art;
        let tint = corner_tint::second(&cooks, material, c.level, c.over, &choices, based, c.made.fit.off).filter(|t| !t.shapes.is_empty())?;
        let choice = choices[tint.choice];
        let same = choice.map_or(named.is_none(), |pair| slot_of(laid, m, pair) & !NO_TEXTURE == slot & !NO_TEXTURE);
        (tint.art == s.art && same).then_some(tint.shapes)
    });
    // The corner words the file holds (held_stops, model_write.rs rt_gains).
    let held = tint.is_some()
        || s.art.vertex_on_map
        || s.art.vertex_on_base
        || (!super::debake::debakes(m) && !s.f0_from_art && named.is_some() && !picture_of_its_own.as_ref().is_some_and(|p| p.2));
    let words = |shape: usize, v: usize| -> V3 {
        let gain = gains.get(shape).and_then(|g| g.get(v)).filter(|_| held && share > 0.0).map_or(1.0, |&stops| 2f64.powf(stops * share));
        let own = tint.as_ref().and_then(|t| t.iter().find(|t| t.0 == shape)).and_then(|t| t.1.get(v));
        super::debake::decode(super::debake::encode([0, 1, 2].map(|k: usize| gain * own.map_or(1.0, |o| o[k]))))
    };

    let (points, _) = art.points(material, FIT_POINTS);
    let mut sum = [0.0; 3];
    for (shape, at) in &points {
        let (mut vertex, mut clean) = ([0.0; 3], [0.0; 3]);
        for (&v, weight) in at.corner.iter().zip(at.share) {
            let own = art.colours(&laid.meshes[*shape], v)[0];
            let word = words(*shape, v);
            (0..3).for_each(|k| {
                vertex[k] += own[k] * weight;
                clean[k] += word[k] * weight;
            });
        }
        let mut texel = [1.0; 3];
        if let Some((picture, plan, _)) = &picture_of_its_own {
            let t = picture.at(plan.place(laid, *shape, at), plan.wrap);
            texel = [t[0], t[1], t[2]];
        } else if let Some((map, coord)) = mapped {
            if let Some((p, wrap)) = laid.picture(m, map) {
                let t = p.at(art.coordinate(*shape, coord, at), wrap);
                texel = [t[0], t[1], t[2]];
            }
        }
        let shown = if lit { s.art.at(texel, vertex) } else { s.art.light_at(texel, vertex) };
        let mut c = [0, 1, 2].map(|k: usize| shown[k] * clean[k]);
        // As the tracer holds it (rt_shade.hlsli, pbr_within): the whole colour comes down until no channel passes what an
        // albedo may be (shade_core.hlsli kShadeBaseMost), or 1 where it is a metal's reflectance. Light is not held.
        if lit {
            let most = if s.metalness < 0.5 { SHADE_BASE_MOST } else { 1.0 };
            let strongest = c.iter().fold(0.0f64, |a, &v| a.max(v));
            if strongest > most {
                c = c.map(|v| v * most / strongest);
            }
        }
        (0..3).for_each(|k| sum[k] += c[k] / points.len() as f64);
    }
    Some(sum)
}

/// What a record says of the coordinate `coord` its colour's map is read through (Surface::read_by).
fn read_by(m: &model_ir::MaterialIr, coord: u8) -> u8 {
    // One laid by the place is the mesh's first coordinate, which no row of the draw moves.
    let still = place_light::laid(m).is_some_and(|l| l.0 == coord);
    if coord < 8 && !still && coord + 1 != rt_measure::base_coordinate(m) { coord + 1 } else { 0 }
}

/// A record's word for a map a material's art fetches by one of its mesh's coordinates.
fn slot_of(laid: &Laid, m: &model_ir::MaterialIr, (map, coord): (u8, u8)) -> u32 {
    let source = m.coords.get(usize::from(coord)).map_or(4, |c| c.source);
    texture_slot(u32::from(map), source.saturating_sub(4).min(7), laid.picture(m, map).map_or([1, 1], |p| p.1))
}

/// The maps a record with corner tints may read (corner_tint.rs): a map its art fetches by a coordinate of the mesh, or
/// none. What covers is read in the record's map, so a cut or blended surface keeps it; one that keeps a picture keeps a
/// picture (colour_of).
fn tint_choices(laid: &Laid, m: &model_ir::MaterialIr, split: &Split, one: &Made, pictured: bool) -> Vec<Option<(u8, u8)>> {
    let mut fetched = BTreeSet::new();
    split.art[..3].iter().for_each(|&id| split.full.maps(id, &mut fetched));
    let maps: BTreeSet<(u8, u8)> = fetched
        .into_iter()
        .filter(|f| lies_on_the_mesh(laid, m, f.map, f.coord))
        .map(|f| (f.map, f.coord))
        .collect();
    let now = one.surface.texture[0];
    let drawn: Vec<(u8, u8)> = maps.iter().copied().filter(|&(map, coord)| pictures(laid, m, map, coord)).collect();
    if split.cover != Cover::Opaque {
        if now & NO_TEXTURE == NO_TEXTURE {
            vec![None]
        } else {
            maps.into_iter().filter(|&pair| slot_of(laid, m, pair) == now).map(Some).collect()
        }
    } else if pictured && one.fit.map && !drawn.is_empty() {
        drawn.into_iter().map(Some).collect()
    } else {
        std::iter::once(None).chain(maps.into_iter().map(Some)).collect()
    }
}

/// The two hashes of a material's map, as a record's maps name it.
fn map_hashes(art: &Art, map: u8) -> Option<[u64; 2]> {
    let ir = art.laid.ir;
    let n = *art.m.textures.get(usize::from(map))? as usize;
    let record = ir.records.get(ir.textures.get(n)?.record).filter(|r| r.len() >= super::texture::HEADER)?;
    Some([long(record, 32), long(record, 40)])
}

/// The same for a map of the model's without its dither (undither.rs), as a record that shows it names it.
fn undithered(laid: &Laid, m: &model_ir::MaterialIr, map: u8) -> Option<[u64; 2]> {
    Some([laid.undithered(m, map)?.hash, finished::MADE_MARK | 1 << map])
}

/// A cooked surface, its maps still the model's own.
#[derive(Clone)]
struct Made {
    material: u32,
    signature: u64,
    surface: materials_table::Surface,
    /// What each map of `surface` is: the two hashes of its record.
    maps: [Option<[u64; 2]>; 4],
    /// What its height map is, likewise.
    height: Option<[u64; 2]>,
    fit: Fit,
    /// Dark paint on its corners (paint_is_dark).
    painted: bool,
    /// It is a light by its substance or its row, and not only a body lit from inside (glow_face.rs).
    shines: bool,
}

impl Made {
    /// Whether its light is a ramp laid by the place (place_light.rs), and not its art's.
    fn lit_by_place(&self) -> bool {
        let [colour, .., light] = self.surface.texture;
        light != colour && light & NO_TEXTURE != NO_TEXTURE && light >> 20 & 7 == u32::from(place_light::PLACE) && light >> 23 & 3 != 3
    }
    /// Its colour's map from here on, and its light's with it, which the art lays out: but for a light laid by the place.
    fn colour_map(&mut self, slot: u32, by: u8, map: Option<[u64; 2]>) {
        let own = self.lit_by_place();
        (self.surface.texture[0], self.surface.read_by, self.maps[0]) = (slot, by, map);
        if !own {
            (self.surface.texture[3], self.maps[3]) = (slot, map);
        }
    }
}

/// A review row's emission of 1.
use super::glow_face::WHITE_CD;

/// A surface with what was decided of it by name laid over what its signature's substance gives (hit_record.rs `Decided`).
/// The order a number is settled in, each over the one before: the substance (substances.tsv), the signature's row
/// (materials.tsv), the material's own review row (rt_materials.tsv, the packs' after), the painted-metal law
/// (rt_census.rs). What the tracer's rules only guess is never laid over it. `metal`: a metal's reflectance straight on
/// and near the edge, by its name in substances.tsv.
///
/// A clear surface's metal is its silvering (rt_clear.hlsl: the Observatory's mirror floor), no metal's reflectance.
fn by_review(s: &mut materials_table::Surface, r: &Reading, metal: &dyn Fn(&str) -> Option<([f32; 3], [f32; 3])>) {
    let d = &r.decided;
    let clear = matches!(r.class, Class::Glass | Class::Water | Class::WaterFoam | Class::Translucent);
    if d.roughness {
        s.roughness = r.roughness;
        // The highlight its row asks for, not a second one its substance lays over it.
        s.coat = 0.0;
    }
    if d.index && r.metal < 0.5 {
        s.ior = r.ior.min(2.0);
    }
    if let Some(colour) = d.colour {
        s.art = ArtColour { gain: colour, ..ArtColour::MAP };
    }
    // A row's glow, where its substance gives none of its own (a coin, an item block, two lavas): the record was what
    // the eye and every ray read, and they were dark in it.
    if d.emission && s.emission == [0.0; 3] {
        s.emission = r.emission.map(|v| v * WHITE_CD);
    }
    if !d.metal {
        return;
    }
    let was = s.metalness >= 0.5;
    s.metalness = if clear { 0.0 } else { r.metal };
    if s.metalness <= 0.0 {
        (s.f0, s.edge_tint, s.f0_from_art) = ([0.0; 3], [1.0; 3], false);
        return;
    }
    let named = hit_record::METAL_KINDS.get(usize::from(d.kind).wrapping_sub(1)).and_then(|(name, _)| metal(name));
    if let Some((f0, edge)) = named {
        (s.f0, s.edge_tint, s.f0_from_art) = (f0, edge, false);
    } else if d.kind != 0 || !was {
        // Its art's own colour: what its row says, or what a surface its substance calls no metal has.
        (s.f0, s.f0_from_art) = ([0.0; 3], true);
        s.edge_tint = if was { s.edge_tint } else { [1.0; 3] };
    }
}

/// How far apart, in the art's encoded values, a mesh's corners have to stand a colour for them to be a painting.
const PAINT_SPREAD: f64 = 0.1;

/// A review row's colour on an art that draws no picture of the mesh and paints its corners (a coin's star): the paint
/// stays, laid about the row's colour, which was all the record held.
fn row_on_paint(art: &Art, material: usize, row: ArtColour, drawn: &Colour) -> ArtColour {
    if drawn.slot & NO_TEXTURE != NO_TEXTURE || !(drawn.art.vertex_on_map || drawn.art.vertex_on_base) {
        return row;
    }
    let (points, _) = art.points(material, FIT_POINTS);
    let (mut sum, mut low, mut high) = ([0.0; 3], [f64::MAX; 3], [f64::MIN; 3]);
    for (shape, at) in &points {
        let mut vertex = [0.0; 3];
        for (&v, share) in at.corner.iter().zip(at.share) {
            let own = art.colours(&art.laid.meshes[*shape], v)[0];
            (0..3).for_each(|k| vertex[k] += own[k] * share);
        }
        // In the art's encoded values, where the row's colour and the record's words are.
        let shown = drawn.art.at([1.0; 3], vertex).map(encoded);
        for k in 0..3 {
            (sum[k], low[k], high[k]) = (sum[k] + shown[k], low[k].min(shown[k]), high[k].max(shown[k]));
        }
    }
    if !(0..3).any(|k| high[k] - low[k] > PAINT_SPREAD) {
        return row;
    }
    let by: [f32; 3] = [0, 1, 2].map(|k| (f64::from(row.gain[k]) / (sum[k] / points.len() as f64).max(0.02)) as f32);
    let held = |c: [f32; 3]| [0, 1, 2].map(|k| (c[k] * by[k]).clamp(-materials_table::ART_MOST, materials_table::ART_MOST));
    ArtColour { gain: held(drawn.art.gain), base: held(drawn.art.base), ..drawn.art }
}

#[cfg(test)]
#[path = "surface_census.rs"]
mod surface_census;

/// `f0=paint`: the metal's reflectance `f0` times the paint on each corner (Marble planet's gold frame, its ring red).
fn own_by_paint(f0: [f32; 3]) -> ArtColour {
    ArtColour { gain: [0.0; 3], base: f0.map(|v| encoded(f64::from(v)) as f32), vertex_on_base: true, ..ArtColour::MAP }
}

/// `art=warp`: the map that warps the material's reflections, as the record's picture about the surface's own colour
/// `flat`: its slot, and the art with its gain over the picture's mean, its light and dark `contrast` times as strong
/// about that mean (the colour there stays `flat`), below none turned over: the game shows a slab's grooves light where
/// the picture has them dark. None where no picture warps.
fn warp_picture(laid: &Laid, m: &model_ir::MaterialIr, flat: ArtColour, contrast: f32) -> Option<(u32, ArtColour)> {
    let &[coord, map, ..] = m.warp_orders.first()?;
    let source = m.coords.get(usize::from(coord))?.source;
    let (picture, wrap) = laid.picture(m, map)?;
    // A colour its base alone holds (one plain metal, or `f0=paint`, a metal by the paint on its corners): the picture lies on that.
    // The game adds its reflection over the painted colour, so the picture's part has no corner paint: with it, the Gateway planets'
    // seams, painted all but black, were black lines in the gold.
    let flat = if flat.gain == [0.0; 3] { ArtColour { gain: flat.base, base: [0.0; 3], ..flat } } else { flat };
    let gain = [0, 1, 2].map(|k| (flat.gain[k] * contrast / picture.mean[k].max(0.05) as f32).clamp(-ART_MOST, ART_MOST));
    let base = [0, 1, 2].map(|k| flat.base[k] + flat.gain[k] * (1.0 - contrast));
    Some((texture_slot(u32::from(map), source.saturating_sub(4).min(7), wrap), ArtColour { gain, base, detail: 1.0, ..flat }))
}

/// The level (0 to 1) a picture's green lies over in `share` of its texels.
fn highest(picture: &Picture, share: f32) -> f32 {
    let mut greens: Vec<u8> = picture.texels.iter().map(|t| t[1]).collect();
    greens.sort_unstable();
    let at = ((1.0 - share) * greens.len() as f32) as usize;
    greens.get(at.min(greens.len().saturating_sub(1))).map_or(1.0, |&g| f32::from(g) / 255.0)
}

/// `relief=warp`: the map that warps the material's reflections, as the relief of `s`, `units` from its lowest to its
/// highest with its mean on the mesh: its slot. The height lies by the colour map's coordinate and wraps: None where no
/// picture warps, and where the surface has no colour map or one that lies by another coordinate.
fn relief(laid: &Laid, m: &model_ir::MaterialIr, s: &mut materials_table::Surface, units: f32) -> Option<u32> {
    let &[coord, map, ..] = m.warp_orders.first()?;
    let source = m.coords.get(usize::from(coord))?.source;
    let (picture, wrap) = laid.picture(m, map)?;
    let colour = s.texture[0];
    if colour & NO_TEXTURE == NO_TEXTURE || colour & !NO_TEXTURE != texture_slot(0, source.checked_sub(4)?.min(7), wrap) {
        return None;
    }
    s.height = materials_table::Height { slot: u16::from(map), scale: units, mid: picture.mean[0] as f32, mode: materials_table::HeightMode::Parallax };
    Some(u32::from(map))
}

/// The material's own first picture read by a coordinate of the mesh, held as the record's map with its light and dark
/// taken `contrast` times about its mean, the colour there the record's level (`flat`: gain at white paint, over the
/// picture's mean, and base). None where no stage reads a picture by the mesh.
fn grain_picture(laid: &Laid, m: &model_ir::MaterialIr, flat: ArtColour, contrast: f32) -> Option<(u32, ArtColour)> {
    let stages = &m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())];
    let (stage, source) = stages.iter().filter(|s| s.map != 0xFF).find_map(|s| {
        let source = m.coords.get(usize::from(s.coord))?.source;
        (4..=11).contains(&source).then_some((s, source))
    })?;
    let (picture, wrap) = laid.picture(m, stage.map)?;
    let level = [0, 1, 2].map(|k| flat.base[k] + flat.gain[k] * picture.mean[k] as f32);
    let gain = [0, 1, 2].map(|k| (level[k] * contrast / picture.mean[k].max(0.05) as f32).clamp(-ART_MOST, ART_MOST));
    let base = [0, 1, 2].map(|k| level[k] * (1.0 - contrast));
    // The level's paint is the paint of what held it: a flag left from a gain of none turned saucers with no paint black.
    let painted = if flat.gain == [0.0; 3] { flat.vertex_on_base } else { flat.vertex_on_map };
    Some((texture_slot(u32::from(stage.map), source.saturating_sub(4).min(7), wrap), ArtColour { gain, base, vertex_on_map: painted, vertex_on_base: painted, detail: 1.0 }))
}

/// A model's surfaces by the tables, and each shape's `vertex_stops`.
fn made_of(model: &str, laid: &Laid, tables: &Tables, written: &Written) -> Result<(Vec<Made>, Vec<Vec<f64>>)> {
    let ir = laid.ir;
    let splits: Vec<Option<Split>> = ir.materials.iter().map(|m| art_split::split(m).ok()).collect();
    let found: Vec<_> = ir
        .materials
        .iter()
        .zip(&splits)
        .map(|(m, s)| {
            let signature = laid.signature(m, s.as_ref()?).0;
            let row = tables.materials.row(signature, model, &m.name)?;
            Some((signature, row, tables.substances.get(&row.substance)?))
        })
        .collect();
    // C-01 lists it: the census's gate stops a disc that has one.
    if let Some(i) = found.iter().position(Option::is_none) {
        bail!("{model}/{}: no row of materials.tsv is its", ir.materials[i].name);
    }
    let vertex = rt_measure::vertex_means(ir, &laid.meshes);
    let metal = |name: &str| tables.substances.get(name).map(|s| (s.surface.f0, s.surface.edge_tint));
    // What it is made of settles how its art is read: a record has room for a metal's reflectance or a base, not both.
    let made: Vec<Option<_>> = ir
        .materials
        .iter()
        .enumerate()
        .map(|(i, m)| {
            let (Some(_), Some((_, row, substance))) = (&splits[i], &found[i]) else { return None };
            let table = hit_record::OfTable::new(row, substance);
            let reading = rt_measure::reading_of(ir, model, i, Some(&table), &rt_measure::as_traced(ir, model, i, m), 0.0, vertex[i]).0;
            let mut s = table.surface;
            by_review(&mut s, &reading, &metal);
            // The review names the kind of metal; a row's own reflectance is of this one surface.
            if let Some(f0) = row.set.f0.filter(|_| s.metalness > 0.0) {
                (s.f0, s.f0_from_art) = (f0, false);
            }
            Some((reading, s))
        })
        .collect();
    // A paint shows a picture's painted reflection over its colour at the reflection's own level, a metal at all of it
    // (art_split::at_level).
    let splits: Vec<Option<Split>> = splits
        .into_iter()
        .zip(&made)
        .zip(ir.materials.iter().enumerate())
        .map(|((split, made), (i, m))| match (split, made) {
            (Some(x), Some((_, s))) if (x.under_read || x.ramp || x.sunk) && s.metalness == 0.0 => {
                let level = reflection_level(laid, m, &x);
                Some(if let Some(level) = level { read_at_level(laid, m, i, x, level) } else { x })
            }
            (split, _) => split,
        })
        .collect();
    let clean = clean_model(laid, &splits, &|i| albedo_range(found[i].as_ref()?.2));
    let mut out = Vec::new();
    for (i, m) in ir.materials.iter().enumerate() {
        let (Some(split), Some((signature, row, substance)), Some((reading, s))) = (&splits[i], &found[i], &made[i]) else { continue };
        // A model of the signature that binds no picture of that name is read as it is.
        let opened = row.set.open.as_ref().and_then(|mask| mask_open(ir, m, mask));
        let m = opened.as_ref().unwrap_or(m);
        let mut s = s.clone();
        let based = s.metalness == 0.0 || s.f0_from_art;
        let painted = paint_is_dark(&clean[i], model, &m.name);
        // A mask opened: its cleaning was worked out with the mask shut, so the art is taken as it is.
        let (level, over) = if opened.is_some() { (0.0, 1.0) } else { (clean[i].level, clean[i].over) };
        let colour = colour_painted(&Art { laid, m, split }, &written.swapped(model, m, ir.textures.len()), i, level, over, based, albedo_range(substance).is_some(), shows_pictures(substance.family), painted, None);
        // A row's own colour stands in the place of the art's gain and base. A review row's is a tint: the picture the art
        // draws stays under it (Gearmo's face, a window's frame), and an art with none is that one colour. A signature's
        // albedo= is a flat colour, its picture left out. The art lays its light out as it does its colour: one map is both.
        let flat = row.set.albedo.is_some();
        s.art = match reading.decided.colour {
            _ if flat => s.art,
            // Its art with the mask open is its colour, whole.
            _ if opened.is_some() => colour.art,
            Some(_) => row_on_paint(&Art { laid, m, split }, i, s.art, &colour),
            None => colour.art,
        };
        if row.set.f0_paint {
            s.art = own_by_paint(s.f0);
        }
        let contrast = row.set.warp_contrast.unwrap_or(1.0);
        let warped = if row.set.art_warp {
            warp_picture(laid, m, s.art, contrast)
        } else if row.set.art_grain {
            grain_picture(laid, m, s.art, contrast)
        } else {
            None
        };
        if let Some((_, art)) = warped {
            s.art = art;
        }
        if let Some(tint) = row.set.tint {
            s.art = s.art.tinted(tint);
        }
        if let Some(under) = row.set.under {
            s.art = s.art.over(under);
        }
        s.texture[0] = warped.map_or(if flat { NO_TEXTURE } else { colour.slot }, |w| w.0);
        s.texture[3] = s.texture[0];
        // With art=warp the wet mask is the bending map itself: the tracer finds one map in both places and wears the stone
        // bright and smooth, to coat_rough=, where it is highest: over the share coat= of it (rt_shade.hlsli rt_paint_at).
        if let Some((slot, _)) = warped.filter(|_| row.set.wet && row.set.art_warp) {
            if let Some((picture, _)) = laid.picture(m, (slot & NO_TEXTURE) as u8) {
                (s.texture[1], s.coat) = (s.texture[0], highest(picture, s.coat));
            }
        }
        // A liquid's and a lava's picture is laid by what it is (lava_picture.rs), and the cook's own by the coordinate it was made on.
        s.read_by = if warped.is_none() && !flat && s.thick.is_none() { colour.by } else { 0 };
        s.pulse = pulses(m, split, written);
        s.two_sided = m.cull == 0;
        s.cover = match split.cover {
            Cover::Opaque => 0,
            Cover::Cutout => 1,
            Cover::Blend | Cover::Modulate => 2,
            Cover::Add => 3,
        };
        // What its face shows of the light it gives: one number for the two (glow_face.rs).
        let glow = hit_record::glow_with_rule(model, &m.name, reading).0[3];
        let shines = s.emission != [0.0; 3];
        super::glow_face::lay(&mut s, super::glow_face::Kin::of(substance), reading.class, glow, Art { laid, m, split }.points(i, 0).1);
        let hashes = |slot: u32| -> Option<[u64; 2]> {
            let n = *m.textures.get((slot & NO_TEXTURE) as usize)? as usize;
            let record = ir.records.get(ir.textures.get(n)?.record).filter(|r| r.len() >= super::texture::HEADER)?;
            Some([long(record, 32), long(record, 40)])
        };
        let height = row.set.relief.and_then(|units| relief(laid, m, &mut s, units)).and_then(hashes);
        let mut maps = s.texture.map(|t| if t & NO_TEXTURE == NO_TEXTURE { None } else { hashes(t) });
        // A thick liquid whose lines the game draws on another layer: their picture is in the emission's place, on the
        // mesh's first coordinate and repeated, until the model's pictures are finished (lines_given). It must give no
        // light there, and be one of the model's.
        if let Some(name) = &row.set.thick_picture {
            let picture = ir.textures.iter().find(|t| t.name == *name).and_then(|t| ir.records.get(t.record)).filter(|r| r.len() >= super::texture::HEADER);
            let Some(picture) = picture.filter(|_| s.emission == [0.0; 3]) else {
                bail!("{model}/{}: thick= names {name:?}, and the model has no such picture or the surface gives light", m.name);
            };
            (s.texture[3], maps[3]) = (texture_slot(0, 0, [1, 1]), Some([long(picture, 32), long(picture, 40)]));
            if let Some(own) = s.thick.filter(|t| t.is_ice()).and_then(|t| ice_register(m, t.kind)) {
                s.art = ArtColour { gain: own, ..ArtColour::MAP };
            }
        }
        // The heat about a rock's foot (place_light.rs): its light in place of an even glow over the whole of it. A thick liquid's light is
        // its own picture's.
        if let Some((map, weight)) = Some(&s).filter(|s| s.thick.is_none()).and_then(|_| place_light::of(&Art { laid, m, split })) {
            let own = s.emission.iter().copied().fold(0.0, f32::max);
            let whole = if own > 0.0 { own } else { place_light::PLACE_CD };
            s.emission = weight.map(|w| whole * srgb_to_linear(w) as f32);
            s.texture[3] = texture_slot(u32::from(map), place_light::PLACE, laid.picture(m, map).map_or([1, 1], |p| p.1));
            maps[3] = hashes(s.texture[3]);
        }
        if picture_lost(laid, m, split, substance.family, maps[0], flat) {
            bail!("{model}/{}: {}, its picture lost", m.name, row.substance);
        }
        out.push(Made { material: i as u32, signature: *signature, surface: s, maps, height, fit: colour.fit, painted, shines });
    }
    let mut stops = vertex_stops(ir.shapes.len(), &clean);
    for (of, shape) in stops.iter_mut().zip(&ir.shapes) {
        if found.get(shape.material as usize).and_then(|f| f.as_ref()).is_some_and(|f| f.1.set.art_whole) {
            of.clear(); // its corners' paint is its colour: nothing of it is taken out as light
        }
    }
    Ok((out, stops))
}

/// The colour the game's own registers give a surface of ice, as its last stage combines them, encoded: a clear skin adds its
/// facets' picture times the material's colour, by the stage's scale (half of it here: ART's ceiling; rt_ice.hlsli takes it
/// twice); frosted ice shows its constant less a half where its painted sky is black, and goes to white with it.
fn ice_register(m: &model_ir::MaterialIr, kind: materials_table::ThickKind) -> Option<[f32; 3]> {
    const KONST: u8 = 14;
    const ZERO: u8 = 15;
    const LESS_HALF: u8 = 2;
    let last = m.stages.last()?;
    let scale = [1.0, 2.0, 4.0, 0.5][usize::from(last.color_scale & 3)];
    let of = |c: [u8; 4]| [0, 1, 2].map(|k| f32::from(c[k]) / 255.0);
    match kind {
        materials_table::ThickKind::Ice if last.color_in[3] == ZERO => Some(of(m.material_color[0]).map(|v| (v * scale * 0.5).min(1.0))),
        materials_table::ThickKind::IceWhite if last.color_in[3] == KONST && last.color_bias == LESS_HALF => {
            let konst = m.constants.get(usize::from(last.color_constant.checked_sub(12)?))?;
            Some(of(*konst).map(|v| ((v - 0.5) * scale).clamp(0.0, 1.0)))
        }
        _ => None,
    }
}

/// `m` with the picture `mask` not bound: the art reads it white (materials.tsv open=), as the game shows the surface
/// while the mask stands open over all of it. None: the material has no picture of that name.
fn mask_open(ir: &ModelIr, m: &model_ir::MaterialIr, mask: &str) -> Option<model_ir::MaterialIr> {
    let mut out = m.clone();
    let mut found = false;
    for n in &mut out.textures {
        if ir.textures.get(*n as usize).is_some_and(|t| t.name == mask) {
            (*n, found) = (u32::MAX, true);
        }
    }
    found.then_some(out)
}

/// A thick liquid whose lines are a picture its own draw never binds (materials.tsv thick=KIND:HOLLOW:RIDGE:PICTURE). The game
/// finds a record's picture among the ones its material binds, and drops a record whose picture is not there
/// (rt_records.cpp use_of): the body of Bowser's dark matter was traced with no record at all, black and with no line.
fn has_lines_elsewhere(one: &Made) -> bool {
    let s = &one.surface;
    s.thick.is_some_and(|t| !t.is_lava()) && s.texture[0] & NO_TEXTURE == NO_TEXTURE && s.texture[3] & NO_TEXTURE != NO_TEXTURE
}

/// The picture of such a liquid's lines as the game file keeps it, beside the section as a finished picture is.
fn lines_record(laid: &Laid, one: &Made) -> Option<Vec<u8>> {
    let want = one.maps[3]?;
    let at = laid.ir.textures.iter().position(|t| {
        laid.ir.records.get(t.record).is_some_and(|r| r.len() >= super::texture::HEADER && [long(r, 32), long(r, 40)] == want)
    })?;
    let picture = laid.pictures.get(at)?.as_ref()?;
    super::texture::made_record(picture.width as u32, picture.height as u32, picture.texels.clone()).ok()
}

/// Such a liquid with its lines' picture (`hash`) for its colour map, which gives its relief and nothing of its colour: that
/// stays the row's. With none it is no thick liquid. Returns the record for a run that cannot read the picture.
fn lines_given(one: &mut Made, hash: Option<u64>) -> Made {
    let slot = one.surface.texture[3];
    (one.surface.texture[3], one.maps[3]) = (NO_TEXTURE, None);
    let mut plain = one.clone();
    // Ice stays ice without its frost's picture (its frost then lies by the place); a liquid has no relief then.
    plain.surface.thick = one.surface.thick.filter(|t| t.is_ice()).map(|t| materials_table::Thick { hollow: 0.0, ridge: 0.0, ..t });
    let Some(hash) = hash else {
        one.surface.thick = plain.surface.thick;
        return plain;
    };
    let art = one.surface.art;
    one.surface.art = ArtColour { gain: [0.0; 3], base: [0, 1, 2].map(|k| art.gain[k] + art.base[k]), ..ArtColour::MAP };
    one.surface.texture[0] = slot;
    one.surface.texture[3] = slot;
    one.maps[0] = Some([hash, finished::MADE_MARK]);
    one.maps[3] = one.maps[0];
    one.fit = Fit { off: 0.0, map: true, vertex: false };
    plain
}

impl Gathered {
    /// Gives each material of a model that needs one its finished picture (finished.rs): where a record's one map is far
    /// from the art, or the art with its map's painted light out is far from what is drawn. The record as it was goes
    /// with the model under `key ^ PLAIN_KEY`, for a run whose packs change one of the pictures that went in. A material
    /// without one whose art its corners' colours shape past what a record says is given corner tints (corner_tint.rs).
    /// Returns the materials whose map's painted light is out of their picture, and each shape's corner tints (empty
    /// where none).
    #[allow(clippy::too_many_arguments)]
    fn finish(&mut self, file: &str, model: &str, key: u64, laid: &Laid, tables: &Tables, written: &Written, made: &mut [Made]) -> (BTreeSet<u32>, Vec<Vec<V3>>) {
        let ir = laid.ir;
        let splits: Vec<Option<Split>> = ir
            .materials
            .iter()
            .enumerate()
            .map(|(i, m)| {
                let split = art_split::split(m).ok()?;
                let metal = made.iter().any(|x| x.material as usize == i && x.surface.metalness > 0.0);
                let level = if (split.under_read || split.ramp || split.sunk) && !metal { reflection_level(laid, m, &split) } else { None };
                Some(if let Some(level) = level { read_at_level(laid, m, i, split, level) } else { split })
            })
            .collect();
        let substances: Vec<_> = made
            .iter()
            .map(|one| {
                let row = tables.materials.row(one.signature, model, &ir.materials[one.material as usize].name)?;
                tables.substances.get(&row.substance)
            })
            .collect();
        let kept = super::debake_map::kept();
        let mut done = BTreeSet::new();
        let mut plain = Vec::new();
        let mut pictured_here = BTreeSet::new();
        let unfinished_from = self.unfinished.len();
        for one in made.iter_mut().filter(|one| one.surface.thick.is_some_and(|t| t.is_lava())) {
            let i = one.material as usize;
            // Its picture's alpha is its height, so what covers by its own alpha stays the game's picture.
            let split = splits[i].as_ref().filter(|_| one.surface.cover == 0 && one.surface.height.slot == materials_table::NO_HEIGHT);
            let Some((split, record)) = split.and_then(|split| {
                let slot = one.surface.texture[0] & NO_TEXTURE;
                let picture = super::lava_picture::of(laid, i, split, (slot != NO_TEXTURE).then_some(slot as u8));
                Some((split, super::texture::glow_record(picture.size[0], picture.size[1], picture.texels).ok()?))
            }) else {
                one.surface.thick = None;
                continue;
            };
            let hash = long(&record, 32);
            self.pictures.entry(hash).or_insert(record);
            pictured_here.insert(one.material);
            let mut was = one.clone();
            was.surface.thick = None;
            plain.push(was);
            let slot = one.surface.texture[0];
            one.surface.art = ArtColour::MAP;
            one.surface.texture[0] = if slot & NO_TEXTURE == NO_TEXTURE { materials_table::texture_slot(0, 0, [1, 1]) } else { slot };
            one.surface.texture[3] = one.surface.texture[0];
            let sources = split.art[..3].iter().fold(BTreeSet::new(), |mut all, &id| {
                split.full.maps(id, &mut all);
                all
            });
            one.maps[0] = Some([hash, finished::MADE_MARK | sources.iter().fold(0u64, |bits, f| bits | 1 << (f.map & 7))]);
            one.maps[3] = one.maps[0];
            one.fit = Fit { off: 0.0, map: true, vertex: false };
        }
        for one in made.iter_mut().filter(|one| has_lines_elsewhere(one)) {
            let record = lines_record(laid, one);
            if let Some(record) = &record {
                self.pictures.entry(long(record, 32)).or_insert_with(|| record.clone());
                pictured_here.insert(one.material);
                done.insert(one.material);
            }
            plain.push(lines_given(one, record.map(|record| long(&record, 32))));
        }
        for (one, substance) in made.iter_mut().zip(&substances) {
            let i = one.material as usize;
            let (Some(split), Some(substance)) = (&splits[i], substance) else { continue };
            if pictured_here.contains(&one.material) {
                continue;
            }
            let m = &ir.materials[i];
            let art = Art { laid, m, split };
            let Some((cleaned_map, level, over)) = kept.get(i) else { continue };
            let (level, over) = (*level, *over);
            let cleaned = cleaned_map.as_ref().and_then(|(texture, texels)| {
                let drawn = laid.pictures.get(*texture as usize)?.as_ref()?;
                Some((*texture, Picture::new(drawn.width, drawn.height, texels.clone())))
            });
            let swap = cleaned.as_ref().map(|(t, p)| (*t, p));
            let apart = swap.map_or(0.0, |s| finished::cleaned_apart(&art, i, s));
            // Its row asks for one still picture of its layers (art=still): made whatever the record's distance, and
            // the cook stops where it cannot be.
            let row = tables.materials.row(one.signature, model, &m.name);
            if row.is_some_and(|r| r.set.open.is_some()) {
                continue; // made with its mask open; the steps below would read the mask where the file has it
            }
            let still = row.is_some_and(|r| r.set.art_still);
            if !still && one.fit.off <= FINISH_OFF && apart <= FINISH_APART {
                continue;
            }
            let based = one.surface.metalness == 0.0 || one.surface.f0_from_art;
            let lit = albedo_range(substance).is_some();
            let pictured = shows_pictures(substance.family);
            let mut skip = |why: Option<finished::Why>| self.unfinished.push((model.to_string(), one.material, one.fit.off, apart, why));
            // A surface whose colour a row gives keeps it.
            let was = colour_painted(&art, &written.swapped(model, m, laid.ir.textures.len()), i, level, over, based, lit, pictured, one.painted, None);
            if one.surface.art != was.art {
                skip(Some(finished::Why::RowColour));
                continue;
            }
            let moves = if still { finished::Moves { still, ..Default::default() } } else { written.moves(file, &m.name) };
            let plan = match finished::plan(laid, i, split, rt_measure::base_coordinate(m), moves) {
                Ok(plan) => plan,
                Err(why) => {
                    if still {
                        self.unknown.get_or_insert(format!("art=still on {model}/{}: no one still picture ({why:?})", m.name));
                    }
                    skip(Some(why));
                    continue;
                }
            };
            let cut = one.surface.texture[0] & NO_TEXTURE;
            let texels = plan.draw(&art, i, over, lit, swap, (cut != NO_TEXTURE).then_some(cut as u8));
            let picture = Picture::new(plan.size[0] as usize, plan.size[1] as usize, texels);
            let source = FinishedMap { plan: &plan, picture: &picture, swap };
            let colour = colour_painted(&art, &[], i, level, over, based, lit, pictured, one.painted, Some(&source));
            let better = still || colour.fit.off < one.fit.off - FINISH_GAIN || (apart > FINISH_APART && colour.fit.off <= one.fit.off + FINISH_GAIN);
            let record = if better && colour.fit.map { super::texture::made_record(plan.size[0], plan.size[1], picture.texels.clone()).ok() } else { None };
            let Some(record) = record else {
                if still {
                    self.unknown.get_or_insert(format!("art=still on {model}/{}: the record holds no map", m.name));
                }
                skip(None);
                continue;
            };
            let hash = long(&record, 32);
            self.pictures.entry(hash).or_insert(record);
            self.pictured.push((model.to_string(), one.material, hash, one.fit.off, colour.fit.off, apart));
            pictured_here.insert(one.material);
            plain.push(one.clone());
            one.surface.art = colour.art;
            one.colour_map(colour.slot, colour.by, Some([hash, finished::MADE_MARK | u64::from(plan.sources)]));
            one.fit = colour.fit;
            if swap.is_some() {
                done.insert(one.material);
            }
        }
        let mut tints = vec![Vec::new(); ir.shapes.len()];
        let mut done_again = BTreeSet::new();
        for (one, substance) in made.iter_mut().zip(&substances) {
            let i = one.material as usize;
            let (Some(split), Some(substance), Some((_, level, over))) = (&splits[i], substance, kept.get(i)) else { continue };
            // Only a lit surface with no light of its own: the corners' words are the surface's colour's.
            if one.fit.off <= TINT_OFF || pictured_here.contains(&one.material) || albedo_range(substance).is_none() || (one.shines && !one.lit_by_place()) {
                continue;
            }
            let m = &ir.materials[i];
            let art = Art { laid, m, split };
            let based = one.surface.metalness == 0.0 || one.surface.f0_from_art;
            let pictured = shows_pictures(substance.family);
            // A surface whose colour a row gives keeps it.
            if one.surface.art != colour_painted(&art, &written.swapped(model, m, laid.ir.textures.len()), i, *level, *over, based, true, pictured, one.painted, None).art {
                continue;
            }
            let choices = tint_choices(laid, m, split, one, pictured);
            let Some(tint) = corner_tint::second(&art, i, *level, *over, &choices, based, one.fit.off) else { continue };
            let (slot, by) = choices[tint.choice].map_or((NO_TEXTURE, 0), |pair| (slot_of(laid, m, pair), read_by(m, pair.1)));
            let hashes = |slot: u32| -> Option<[u64; 2]> {
                let n = *m.textures.get((slot & NO_TEXTURE) as usize)? as usize;
                let record = ir.records.get(ir.textures.get(n)?.record).filter(|r| r.len() >= super::texture::HEADER)?;
                Some([long(record, 32), long(record, 40)])
            };
            self.tinted.push((model.to_string(), one.material, one.fit.off, tint.off, slot != NO_TEXTURE));
            one.surface.art = tint.art;
            one.colour_map(slot, by, if slot == NO_TEXTURE { None } else { hashes(slot) });
            one.fit = Fit { off: tint.off, map: slot != NO_TEXTURE, vertex: tint.art.vertex_on_map || tint.art.vertex_on_base };
            for (shape, of) in tint.shapes {
                tints[shape] = of;
            }
            done_again.insert(one.material);
        }
        for one in made.iter_mut() {
            let m = &ir.materials[one.material as usize];
            plain.extend(self.undither(laid, m, one, written.moves(file, &m.name)));
        }
        if !plain.is_empty() {
            self.models.push((String::new(), key ^ PLAIN_KEY, plain));
        }
        let mine = self.unfinished.split_off(unfinished_from);
        self.unfinished.extend(mine.into_iter().filter(|u| !done_again.contains(&u.1)));
        (done, tints)
    }

    /// A record that shows one of the game's own pictures shows it without its dither from here on, where it has one
    /// (undither.rs). What comes back is the record as it was, for a run whose packs change that picture. Only what gives a
    /// surface its colour, and its light where that is laid by the same picture: a mask, a normal map and a height are
    /// numbers and no colours, and are read as the disc has them. So is a picture that a clip swaps for another, and one
    /// whose alpha cuts holes: the holes were cooked by the disc's own texels.
    fn undither(&mut self, laid: &Laid, m: &model_ir::MaterialIr, one: &mut Made, moves: finished::Moves) -> Option<Made> {
        let (slot, was) = (one.surface.texture[0], one.maps[0]?);
        let map = u8::try_from(slot & NO_TEXTURE).ok().filter(|&map| map < 8 && moves.maps >> map & 1 == 0)?;
        if was[1] & !0xFF == finished::MADE_MARK {
            return None;
        }
        let clean = laid.undithered(m, map)?;
        if one.surface.cover == 1 && clean.picture.texels.iter().any(|t| t[3] != 255) {
            return None;
        }
        let as_it_was = one.clone();
        self.pictures.entry(clean.hash).or_insert_with(|| clean.record.clone());
        let named = undithered(laid, m, map);
        if one.surface.texture[3] == slot && one.maps[3] == Some(was) {
            one.maps[3] = named;
        }
        one.maps[0] = named;
        Some(as_it_was)
    }
}

/// A record off its art by more than this is given a finished picture; so is one whose art, its map's painted light
/// out, is this far from what is drawn; a picture has to bring the record this much nearer to be worth its place.
const FINISH_OFF: f64 = 0.10;
const FINISH_APART: f64 = 0.10;
const FINISH_GAIN: f64 = 0.02;

/// What a finished surface's record is told from, in the section's uses: the same model, this set apart
/// (rt_records.cpp kRtPlainModel).
pub const PLAIN_KEY: u64 = 0x706C_6169_6E5F_7761;

/// Takes away the corner gains of a material whose record does not hold the paint they were worked out from (one
/// with corner tints holds its whole art, and keeps them): the
/// tracer multiplies a surface's colour by its corners' gains wherever they stand (rt_shade.hlsli rt_paint_at). Paint
/// on the corners is in the record only where the record reads the vertex colour; paint in a map wherever the record
/// reads a map, save where the paint is already out of its finished picture (`done`) and where the paint is a metal's
/// reflectance (f0_from_art): what a metal's picture draws is what it sends back, and taken out as light it left steel
/// doors black.
fn held_stops(ir: &ModelIr, made: &[Made], done: &BTreeSet<u32>, tints: &[Vec<V3>], stops: &mut [Vec<f64>]) {
    let tinted: BTreeSet<u32> = ir.shapes.iter().zip(tints).filter(|(_, t)| !t.is_empty()).map(|(s, _)| s.material).collect();
    for one in made {
        let s = &one.surface;
        let held = tinted.contains(&one.material)
            || s.art.vertex_on_map
            || s.art.vertex_on_base
            || (!super::debake::debakes(&ir.materials[one.material as usize]) && !s.f0_from_art && s.texture[0] & NO_TEXTURE != NO_TEXTURE && !done.contains(&one.material));
        if !held {
            for (shape, of) in stops.iter_mut().enumerate() {
                if ir.shapes[shape].material == one.material {
                    of.clear();
                }
            }
        }
    }
}

/// A material's painted reflection at its own level: the mean of the maps it reads by the view, as a stage reads them.
fn reflection_level(laid: &Laid, m: &super::model_ir::MaterialIr, split: &Split) -> Option<f64> {
    let means: Vec<f64> = split
        .view_maps
        .iter()
        .filter_map(|&n| laid.picture(m, n))
        .map(|(p, _)| p.texels.iter().map(grey_of).sum::<f64>() / p.texels.len().max(1) as f64)
        .collect();
    (!means.is_empty()).then(|| means.iter().sum::<f64>() / means.len() as f64)
}

/// A wrap's step (program_lit.hlsli kEnhWrapStep).
pub const WRAP_STEPS: f64 = 1024.0;

/// How far light comes round each material's bends inside it, for the raster's lights: over its triangles, by their
/// area, the mean of scatter / (scatter + bend), the bend a triangle's least radius by its corners' normals
/// (surface_closure.hlsli `pbr_wrap_of`, rt_shade.hlsli `rt_bend`). Three bytes of 1 / WRAP_STEPS, red lowest; 0 where
/// no light wanders inside.
fn wraps_of(laid: &Laid, made: &[Made]) -> Vec<u32> {
    let mut sum = vec![([0.0f64; 3], 0.0f64); laid.ir.materials.len()];
    let scatter: BTreeMap<u32, [f32; 3]> = made
        .iter()
        .filter(|m| m.surface.transport != Transport::Thin && m.surface.scatter.iter().any(|&s| s > 0.0))
        .map(|m| (m.material, m.surface.scatter))
        .collect();
    for (shape, posed) in laid.ir.shapes.iter().zip(&laid.posed) {
        let (Some(scatter), Some(sum)) = (scatter.get(&shape.material), sum.get_mut(shape.material as usize)) else { continue };
        let apart = |a: [f64; 3], b: [f64; 3]| [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
        let square = |v: [f64; 3]| v.iter().map(|c| c * c).sum::<f64>();
        for t in posed.indices.chunks_exact(3) {
            let [p, n] = [&posed.positions, &posed.normals].map(|of| [0, 1, 2].map(|k: usize| of[t[k] as usize]));
            let (u, v) = (apart(p[1], p[0]), apart(p[2], p[0]));
            let area = square([u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]).sqrt();
            let sharp = (0..3).map(|k| square(apart(n[(k + 1) % 3], n[k])) / square(apart(p[(k + 1) % 3], p[k])).max(1e-6)).fold(0.0, f64::max).sqrt();
            for k in 0..3 {
                let s = f64::from(scatter[k]) * sharp;
                sum.0[k] += area * s / (s + 1.0);
            }
            sum.1 += area;
        }
    }
    sum.iter()
        .map(|(w, area)| (0..3).fold(0, |word, k| word | ((w[k] / area.max(f64::MIN_POSITIVE) * WRAP_STEPS).round().min(255.0) as u32) << (8 * k)))
        .collect()
}

/// What the cook has to say of itself.
#[derive(Debug, Default)]
pub struct Report {
    /// Every surface by how its record stands to the art: model, material, fit.
    pub fits: Vec<(String, u32, Fit)>,
    /// Each sky: its name, the side its art asks for, its own stars and the faint ones.
    pub skies: Vec<(String, usize, usize, usize)>,
    /// Each stage whose sun the cook placed in its sky (celestial.rs `Toward::Sky`, `Toward::SkyMean`): its name, that
    /// sun's way in the stage, and its measure (how many times the sky about it the brightest part is; how far the mean leans).
    pub sky_suns: Vec<(String, V3, f64)>,
}

/// What the section is made from, gathered a file at a time in the order of the disc: by the import as it cooks each
/// file, or by a walk of the disc (`cook`).
#[derive(Default)]
pub struct Gathered {
    models: Vec<(String, u64, Vec<Made>)>,
    stages: BTreeSet<String>,
    /// Stages of the tables whose files this disc does not carry (Gathered::lack): no sky record of theirs is made.
    lacked: BTreeSet<String>,
    /// The files of the sky models the stages name.
    skies: BTreeMap<String, Vec<u8>>,
    /// The first model the tables do not know, and why: there is no section without it.
    unknown: Option<String>,
    /// The finished pictures' records by their hash (finished.rs), and the materials that needed one and have none:
    /// model, material, its record's and its cleaned art's distance, and why (None: the picture did not help).
    pictures: BTreeMap<u64, Vec<u8>>,
    unfinished: Vec<(String, u32, f64, f64, Option<finished::Why>)>,
    /// The materials that read a finished picture: model, material, picture, how far off before and after, how far the
    /// cleaned map is from the drawn one.
    pictured: Vec<(String, u32, u64, f64, f64, f64)>,
    tinted: Vec<(String, u32, f64, f64, bool)>,
}

impl std::fmt::Debug for Gathered {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        write!(f, "{} models, {} stages, {} skies", self.models.len(), self.stages.len(), self.skies.len())
    }
}

impl Gathered {
    /// A file of the disc, whatever it is.
    pub fn file(&mut self, file: &str, bytes: &[u8], tables: &Tables) {
        self.stages.extend(stage_of(file));
        let model = stem(file);
        let wanted = || tables.celestial.iter().flat_map(|s| &s.sky).any(|s| *s == model);
        // A clip or a table beside the model has its name and is no model.
        if super::native_data::is_model_file(bytes) && model_ir::Source::of(bytes) != model_ir::Source::Table && wanted() {
            self.skies.entry(model).or_insert_with(|| bytes.to_vec());
        }
    }

    /// A model of the disc, its own bytes' `hash` beside it. What comes back takes the light painted into its art out,
    /// in stops a vertex of each shape (debake_map.rs `vertex_stops`), and each material's wrap (`wraps_of`); None for a
    /// model the tables do not know.
    pub fn model(&mut self, file: &str, hash: u64, ir: &ModelIr, tables: &Tables, written: &Written) -> Option<(Vec<Vec<f64>>, Vec<u32>)> {
        let model = stem(file);
        let own = ir; // the model that is written: a part that comes on is read in a copy, which ends here
        let ir = &*written.turned_on(&model, own);
        let made = Laid::new(ir)
            .and_then(|laid| made_of(&model, &laid, tables, written).map(|(made, stops)| { let wraps = wraps_of(&laid, &made); (made, stops, wraps) }))
            .with_context(|| file.to_string());
        match made {
            Ok((mut made, mut stops, wraps)) => {
                let key = model_key(&model, hash);
                let (done, tints) = match Laid::new(ir) {
                    Ok(laid) => self.finish(file, &model, key, &laid, tables, written, &mut made),
                    Err(_) => (BTreeSet::new(), Vec::new()),
                };
                held_stops(ir, &made, &done, &tints, &mut stops);
                if tints.iter().any(|t| !t.is_empty()) {
                    let _ = own.tints.set(tints);
                }
                self.models.push((model, key, made));
                Some((stops, wraps))
            }
            Err(why) => {
                self.unknown.get_or_insert(format!("{why:#}"));
                None
            }
        }
    }

    /// Every material gathered: its model's name, its number in the model and its record.
    pub fn materials(&self) -> impl Iterator<Item = (&str, u32, &materials_table::Surface)> {
        self.models.iter().filter(|x| !x.0.is_empty()).flat_map(|(model, _, made)| made.iter().map(move |m| (model.as_str(), m.material, &m.surface)))
    }

    /// The finished pictures the section's records name, taken for the store: `picture_path` each.
    pub fn take_pictures(&mut self) -> BTreeMap<u64, Vec<u8>> {
        std::mem::take(&mut self.pictures)
    }

    /// The materials that read a finished picture (the fields' order).
    /// Each material given corner tints: its model, its number, how far off it was and is, and whether it reads a map.
    pub fn tinted(&self) -> &[(String, u32, f64, f64, bool)] {
        &self.tinted
    }

    pub fn pictured(&self) -> &[(String, u32, u64, f64, f64, f64)] {
        &self.pictured
    }

    /// The materials that needed a finished picture and have none.
    pub fn unfinished(&self) -> &[(String, u32, f64, f64, Option<finished::Why>)] {
        &self.unfinished
    }

    /// Adds what was gathered of the files after these.
    pub fn merge(&mut self, after: Gathered) {
        self.models.extend(after.models);
        self.stages.extend(after.stages);
        after.skies.into_iter().for_each(|(name, bytes)| {
            self.skies.entry(name).or_insert(bytes);
        });
        self.unknown = self.unknown.take().or(after.unknown);
        self.pictures.extend(after.pictures);
        self.unfinished.extend(after.unfinished);
        self.pictured.extend(after.pictured);
        self.tinted.extend(after.tinted);
    }

    /// Says which stages the disc lacks files of (a trimmed or damaged copy): the section is made without them.
    pub fn lack(&mut self, stages: impl IntoIterator<Item = String>) {
        self.lacked.extend(stages);
    }

    /// The section, each sky's texels to `take`.
    pub fn cook(self, tables: &Tables, side_most: usize, take: &mut TakeSky) -> Result<(Pack, Report)> {
        self.cook_told(tables, side_most, take, &mut |_| Ok(()))
    }

    /// `cook`, telling `tell` the share done (0 to 1) as the skies' models are read and after each step of each sky; an
    /// error from it stops the cook.
    pub fn cook_told(self, tables: &Tables, side_most: usize, take: &mut TakeSky, tell: &mut Tell) -> Result<(Pack, Report)> {
        if let Some(why) = self.unknown {
            bail!("{why}");
        }
        let (mut pack, mut report) = (Pack::default(), Report::default());
        surfaces(&mut pack, &self.models, &mut report);
        // What the disc lacks files of is left out of both, or the tables' check would refuse every stage's sky.
        let stages: BTreeSet<String> = self.stages.difference(&self.lacked).cloned().collect();
        let celestial: Vec<celestial::Stage> = tables.celestial.iter().filter(|s| !self.lacked.contains(&s.name)).cloned().collect();
        skies(&mut pack, &stages, &celestial, &self.skies, side_most, take, tell, &mut report)?;
        pack.check()?;
        Ok((pack, report))
    }
}

/// Cooks the whole disc by the tables: the section and what it did, each sky's texels to `take`. `side_most`: the largest
/// a sky's face may be (SIDE_MOST for the game; a test takes less).
pub fn cook(disc: &Path, tables: &Tables, side_most: usize, take: &mut TakeSky) -> Result<(Pack, Report)> {
    gather(disc, tables)?.cook(tables, side_most, take)
}

/// What a walk of the whole disc gathers.
pub fn gather(disc: &Path, tables: &Tables) -> Result<Gathered> {
    let (mut gathered, mut written) = (Gathered::default(), Written::default());
    walk(disc, &mut |file, bytes| {
        gathered.file(file, &bytes, tables);
        // C-13: the file's kind, by its ending.
        let lower = file.to_ascii_lowercase();
        if lower.ends_with(".brk") {
            written.add(file, &super::clip::read(&bytes).with_context(|| file.to_string())?);
        } else if lower.ends_with(".btk") || lower.ends_with(".btp") {
            written.add_moves(file, &super::clip::read(&bytes).with_context(|| file.to_string())?);
        }
        Ok(())
    })?;
    let each = each_model(disc, &|file, hash, ir| {
        let mut one = Gathered::default();
        one.model(file, hash, ir, tables, &written);
        one
    })?;
    each.into_iter().for_each(|one| gathered.merge(one));
    Ok(gathered)
}

/// The record table: one record for every one that is different, by signature and then by words.
fn surfaces(pack: &mut Pack, made: &[(String, u64, Vec<Made>)], report: &mut Report) {
    let each = || made.iter().flat_map(|(model, key, made)| made.iter().map(move |m| (model, *key, m)));
    let maps: BTreeSet<[u64; 2]> = each().flat_map(|(_, _, m)| m.maps.into_iter().chain([m.height])).flatten().collect();
    pack.maps = maps.into_iter().collect();
    let record = |m: &Made| -> SurfaceRecord {
        let mut s = m.surface;
        for (slot, map) in s.texture.iter_mut().zip(m.maps) {
            *slot = match map.and_then(|h| pack.maps.binary_search(&h).ok()) {
                Some(n) => *slot & !NO_TEXTURE | n as u32,
                None => NO_TEXTURE,
            };
        }
        if s.height.slot != materials_table::NO_HEIGHT {
            let named = m.height.and_then(|h| pack.maps.binary_search(&h).ok()).and_then(|n| u16::try_from(n).ok());
            s.height.slot = named.unwrap_or(materials_table::NO_HEIGHT);
        }
        SurfaceRecord::pack(&s)
    };
    let mut table: BTreeMap<(u64, [u32; 16]), u32> = each().map(|(_, _, m)| ((m.signature, record(m).words), 0)).collect();
    for (n, (key, at)) in table.iter_mut().enumerate() {
        *at = n as u32;
        match pack.keys.last_mut().filter(|k| k.signature == key.0) {
            Some(k) => k.count += 1,
            None => pack.keys.push(Key { signature: key.0, first: n as u32, count: 1 }),
        }
    }
    // One model's file lies in more than one archive of the disc: the same bytes, the same rows.
    let uses: BTreeSet<Use> = each().map(|(_, model, m)| Use { model, material: m.material, record: table[&(m.signature, record(m).words)] }).collect();
    pack.records = table.keys().map(|k| SurfaceRecord { words: k.1 }).collect();
    pack.uses = uses.into_iter().collect();
    report.fits = each().filter(|x| !x.0.is_empty()).map(|(model, _, m)| (model.clone(), m.material, m.fit)).collect();
}

/// What makes two stages' skies one: the models, and the painted bodies that are drawn by the record or marked.
type Shared = (Vec<String>, Vec<(Painted, celestial::Kind)>);

/// The stages under each sky that is cooked.
fn skies_of(stages: &[Stage]) -> BTreeMap<Shared, Vec<&Stage>> {
    let shared = |s: &Stage| -> Shared { (s.sky.clone(), s.bodies.iter().filter_map(|b| Some((b.painted.clone()?, b.kind))).collect()) };
    let mut groups: BTreeMap<Shared, Vec<&Stage>> = BTreeMap::new();
    stages.iter().filter(|s| !s.sky.is_empty()).for_each(|s| groups.entry(shared(s)).or_default().push(s));
    groups
}

/// Every sky's cube and every stage's record.
/// The share of the skies' time their models' reading takes, before the first sky (one timed import, row 588).
const SKY_PREPARATION: f64 = 0.2;

#[allow(clippy::too_many_arguments)]
fn skies(
    pack: &mut Pack,
    stages: &BTreeSet<String>,
    celestial: &[celestial::Stage],
    files: &BTreeMap<String, Vec<u8>>,
    side_most: usize,
    take: &mut TakeSky,
    tell: &mut Tell,
    report: &mut Report,
) -> Result<()> {
    let read = |(name, bytes): (&String, &Vec<u8>)| -> Result<(String, ModelIr)> {
        Ok((name.clone(), model_ir::read_file(bytes, model_ir::Source::of(bytes), &mut Stats::default()).with_context(|| name.clone())?))
    };
    let steps = (2 * files.len()).max(1) as f64;
    let mut models: BTreeMap<String, ModelIr> = BTreeMap::new();
    for file in files {
        let (name, ir) = read(file)?;
        models.insert(name, ir);
        tell(SKY_PREPARATION * models.len() as f64 / steps)?;
    }
    let mut laid: BTreeMap<&str, Laid> = BTreeMap::new();
    for (n, ir) in &models {
        laid.insert(n.as_str(), Laid::new(ir).with_context(|| n.clone())?);
        tell(SKY_PREPARATION * (models.len() + laid.len()) as f64 / steps)?;
    }
    let model = |name: &str| laid.get(name).with_context(|| format!("the disc has no sky {name}"));
    let mut bodies = SkyBodies::new();
    for p in celestial.iter().flat_map(|s| &s.bodies).filter_map(|b| b.painted.as_ref()) {
        let sky = model(&p.model)?;
        if let Some(seen) = sky.ir.materials.iter().position(|m| m.name == p.material).and_then(|i| celestial::seen(sky, i)) {
            bodies.insert(p.clone(), seen);
        }
    }
    let faults = celestial::faults(celestial, stages, &bodies);
    ensure!(faults.is_empty(), "{}", faults.join("\n"));

    let groups = skies_of(celestial);
    // A sky is called by its outermost model, and numbered where two would be alike.
    let mut names: BTreeMap<String, &Shared> = BTreeMap::new();
    for key in groups.keys() {
        let called = (0..).map(|n| if n == 0 { key.0[0].clone() } else { format!("{}~{n}", key.0[0]) }).find(|n| !names.contains_key(n)).expect("a free name");
        ensure!(called.len() < NAME, "{called}: a name of more than 31 letters");
        names.insert(called, key);
    }
    let mut rows: BTreeMap<String, StageRow> = BTreeMap::new();
    let count = names.len().max(1) as f64;
    for (nth, (called, key)) in names.into_iter().enumerate() {
        // Where the bar stands after `part` of this sky.
        let at = |part: f64| SKY_PREPARATION + (1.0 - SKY_PREPARATION) * (nth as f64 + part) / count;
        let parts: Vec<(&str, &Laid)> = key.0.iter().map(|m| Ok((m.as_str(), model(m)?))).collect::<Result<_>>()?;
        let drawn = Drawn::new(&parts);
        let (under, side) = (&groups[key], drawn.side());
        let mut sky = drawn.cook(under[0], side.min(side_most));
        tell(at(0.55))?;
        let own = sky.stars.len();
        let faint = sky.add_faint_stars(star_seed(under[0]));
        report.skies.push((called.clone(), side, own, faint));
        let number = pack.skies.len() as u32;
        let levels = sky.levels();
        tell(at(0.7))?;
        let finder = levels.iter().find(|l| l.side <= SKY_SUN_SIDE);
        for s in under {
            // Over the stage's horizon, turned as its sky: its suns light from above its ground's plane.
            let turn = celestial::turn_rows(s.turn);
            let up = turn[1];  // the stage's up in the sky model's space: its y is this row's dot with a way of the model
            let find = |t: celestial::Toward| match t {
                celestial::Toward::Sky => finder.and_then(|l| l.brightest_open(up, celestial::SKY_SUN_RISE_LEAST)),
                _ => finder.and_then(|l| l.mean_way_open(up, celestial::SKY_SUN_RISE_LEAST)),
            };
            let placed = s.placed(&find).map_err(anyhow::Error::msg)?;
            for (b, was) in placed.bodies.iter().zip(&s.bodies) {
                if let (true, celestial::Toward::At(way)) = (was.toward.in_the_sky(), b.toward) {
                    report.sky_suns.push((s.name.clone(), way, find(was.toward).map_or(0.0, |f| f.1)));
                }
            }
            let s = &placed;
            let record = celestial::record(s, Some(number), &bodies).map_err(anyhow::Error::msg)?;
            rows.insert(s.name.clone(), StageRow { name: s.name.clone(), sky: stage_sky(s, Some(&levels), &record), celestial: Box::new(record) });
        }
        tell(at(0.85))?;
        take(pack.add_sky(&called, &levels))?;
        tell(at(1.0))?;
    }
    for s in celestial.iter().filter(|s| s.sky.is_empty()) {
        let record = celestial::record(s, None, &bodies).map_err(anyhow::Error::msg)?;
        rows.insert(s.name.clone(), StageRow { name: s.name.clone(), sky: stage_sky(s, None, &record), celestial: Box::new(record) });
    }
    pack.stages = rows.into_values().collect();
    Ok(())
}

#[cfg(test)]
pub(super) mod tests {
    use super::super::debake;
    use super::super::sky_hdr::{Random, Star};
    use super::*;

    /// A form tried for a record's art: the material, its map, what it costs without its stain, its stain, the form.
    pub type Tried = (String, Option<(u8, u8)>, f64, f64, ArtColour);
    thread_local! {
        /// Every form colour_over_forms tried on this thread, an empty name before each material's.
        pub static FORMS: std::cell::RefCell<Vec<Tried>> = const { std::cell::RefCell::new(Vec::new()) };
    }

    /// A model's records, their maps the model's own: each one's material, its surface and the coordinate the file's record of the
    /// material names (rt_measure.rs, byte 118).
    pub fn surfaces_of(model: &str, laid: &Laid, tables: &Tables) -> Result<Vec<(usize, materials_table::Surface, u8)>> {
        let named = |one: Made| {
            let m = &laid.ir.materials[one.material as usize];
            let bent = tables.materials.row(one.signature, model, &m.name).is_some_and(|r| r.set.art_warp);
            (one.material as usize, one.surface, if bent { rt_measure::warp_picture_coordinate(m) } else { rt_measure::base_coordinate(m) })
        };
        Ok(made_of(model, laid, tables, &Written::default())?.0.into_iter().map(named).collect())
    }

    /// The materials of a folder of the game's models (NEBULA_MODELS) whose record takes another form because of the colour the nearest
    /// one adds (FIT_STAIN): both, with what they are off by.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn which_records_a_stain_decides() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        // NEBULA_ONLY: words, a comma between; every record of the models whose names hold one is told, changed or not.
        let only: Vec<String> = std::env::var("NEBULA_ONLY").map(|w| w.split(',').map(str::to_owned).collect()).unwrap_or_default();
        files.retain(|p| only.is_empty() || only.iter().any(|w| p.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase().contains(w.as_str())));
        let tables = super::super::census_invariants::shipped().unwrap();
        let (next, told) = (std::sync::atomic::AtomicUsize::new(0), std::sync::Mutex::new(Vec::new()));
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
                scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
                    let Some(ir) = hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                    let laid = Laid::new(&ir).unwrap();
                    FORMS.with(|f| f.borrow_mut().clear());
                    if let Err(why) = made_of(&model, &laid, &tables, &Written::default()) {
                        told.lock().unwrap().push(format!("{model}\tNOT MADE: stain {why:#}"));
                    }
                    // The faint forms of a material are a choice of their own (its map kept at a strength).
                    FORMS.with(|f| for forms in f.borrow().split(|t| t.0.is_empty()).flat_map(|t| t.chunk_by(|a, b| a.0 == b.0)).filter(|t| !t.is_empty()) {
                        let least = |cost: &dyn Fn(&Tried) -> f64| forms.iter().fold(&forms[0], |a, t| if cost(t) < cost(a) { t } else { a });
                        let (old, new) = (least(&|t| t.2), least(&|t| t.2 + FIT_STAIN * t.3));
                        if old != new || !only.is_empty() {
                            told.lock().unwrap().push(format!("{model}/{}\toff {:.3} stain {:.3} {:?} {:.2?} {:.2?} -> off {:.3} stain {:.3} {:?} {:.2?} {:.2?}", old.0, old.2, old.3.min(99.0), old.1, old.4.gain, old.4.base, new.2, new.3, new.1, new.4.gain, new.4.base));
                        }
                    });
                });
            }
        });
        let mut told = told.into_inner().unwrap();
        told.sort();
        println!("{} records\n{}", told.len(), told.join("\n"));
    }

    /// Freezeflame's lake (55 77 92, four times), its islands (40 38 122, twice) and its slide (202 253 254 less a half): each
    /// ice its own colour, never one blue for all.
    #[test]
    fn ice_takes_its_colour_from_its_own_registers() {
        use materials_table::ThickKind;
        let of = |colour: [u8; 4], konst: [u8; 4], d: u8, bias: u8, scale: u8, kind| {
            let stage = model_ir::StageIr { color_in: [15, 8, 10, d], color_bias: bias, color_scale: scale, color_constant: 15, ..Default::default() };
            let m = model_ir::MaterialIr { material_color: [colour; 2], constants: [[255; 4], [255; 4], [255; 4], konst], stages: vec![stage], ..Default::default() };
            ice_register(&m, kind).map(|c| c.map(|v| (v * 255.0).round()))
        };
        assert_eq!(of([55, 77, 92, 255], [255; 4], 15, 0, 2, ThickKind::Ice), Some([110.0, 154.0, 184.0]));
        assert_eq!(of([40, 38, 122, 255], [255; 4], 15, 0, 1, ThickKind::Ice), Some([40.0, 38.0, 122.0]));
        assert_eq!(of([204; 4], [202, 253, 254, 255], 14, 2, 0, ThickKind::IceWhite), Some([75.0, 126.0, 127.0]));
        assert_eq!(of([0, 40, 65, 255], [136; 4], 14, 2, 1, ThickKind::Ice), None, "a far wall keeps its own");
    }

    /// A liquid whose lines lie on another layer gets them as a picture of its own: the game reads no picture its draw
    /// does not bind, and drops the whole record for one it cannot find.
    #[test]
    fn a_liquids_lines_come_from_another_layer() {
        let texels: Vec<[u8; 4]> = (0..64u8).map(|n| [if n % 8 < 3 { 120 } else { 255 }; 4]).collect();
        let game = super::super::texture::made_record(8, 8, texels.clone()).unwrap();
        let named = [long(&game, 32), long(&game, 40)];
        let ir = ModelIr {
            textures: vec![model_ir::TextureIr {
                name: "B_Numa".into(),
                format: 0,
                width: 8,
                height: 8,
                wrap_s: 1,
                wrap_t: 1,
                mipmap: 0,
                anisotropy: 0,
                min_filter: 1,
                mag_filter: 1,
                min_lod: 0.0,
                max_lod: 0.0,
                levels: 1,
                lod_bias: 0.0,
                record: 0,
            }],
            records: vec![game],
            ..Default::default()
        };
        let laid = Laid { ir: &ir, pictures: vec![Some(Picture::new(8, 8, texels))], meshes: Vec::new(), posed: Vec::new() };
        let thick = Some(materials_table::Thick { kind: materials_table::ThickKind::DarkMatter, hollow: 1.0, ridge: 0.47 });
        let slot = texture_slot(0, 0, [1, 1]);
        let surface = materials_table::Surface { thick, art: ArtColour::even([0.03, 0.02, 0.04]), texture: [NO_TEXTURE, NO_TEXTURE, NO_TEXTURE, slot], ..Default::default() };
        let body = Made { material: 0, signature: 0, surface, maps: [None, None, None, Some(named)], height: None, fit: Fit { off: 0.0, map: false, vertex: false }, painted: false, shines: false };
        assert!(has_lines_elsewhere(&body));

        let mut one = body.clone();
        let hash = long(&lines_record(&laid, &one).unwrap(), 32);
        let plain = lines_given(&mut one, Some(hash));
        assert_eq!(one.maps[0], Some([hash, finished::MADE_MARK]), "marked, so the game loads it from beside the section");
        assert_eq!((one.maps[3], one.surface.texture[0], one.surface.texture[3]), (one.maps[0], slot, slot));
        assert_eq!((one.surface.art.gain, one.surface.art.base), ([0.0; 3], body.surface.art.gain), "the lines give no colour");
        assert!(one.surface.thick.is_some() && !has_lines_elsewhere(&one));
        for record in [&plain, &{ let mut lost = body.clone(); lines_given(&mut lost, None); lost }] {
            assert_eq!((record.surface.thick, record.maps, record.surface.texture[3]), (None, [None; 4], NO_TEXTURE), "no picture: no liquid, and no name of one");
            assert_eq!(record.surface.art, body.surface.art);
        }

        // Planted: a name that is none of the model's pictures gives none.
        let mut other = body.clone();
        other.maps[3] = Some([1, 2]);
        assert!(lines_record(&laid, &other).is_none());
    }

    /// A floor the disc holds dithered is shown without it, and its light with it where the same picture gives that; the
    /// record as it was is kept for a run whose packs change the picture. What a mask or a normal map reads, a picture a
    /// clip swaps, a cutout's holes and a flat floor are left as they are.
    #[test]
    fn a_dithered_floor_shows_its_clean_picture() {
        // RGB565, 4 by 4 texels a tile: one texel in four a step of red up; its alpha is 1. RGB5A3 the same with holes.
        let tiled = |of: &dyn Fn(usize, usize) -> u16| -> Vec<u8> {
            (0..64).flat_map(|t| (0..16).map(move |n| (t % 8 * 4 + n % 4, t / 8 * 4 + n / 4))).flat_map(|(x, y)| of(x, y).to_be_bytes()).collect()
        };
        let dot = |x: usize, y: usize| u16::from(x % 2 == 0 && y % 2 == 0);
        let cooked = |format, data: &[u8]| super::super::texture::cook(&super::super::texture::Image { format, width: 32, height: 32, levels: 1, data, palette: None }).unwrap();
        use super::super::texture::Format;
        let floor = cooked(Format::Rgb565, &tiled(&|x, y| (12 + dot(x, y)) << 11 | 24 << 5 | 12));
        let holes = cooked(Format::Rgb5a3, &tiled(&|x, y| if x > 28 { 0 } else { 0x8000 | (12 + dot(x, y)) << 10 | 12 << 5 | 12 }));
        let flat = cooked(Format::Rgb565, &tiled(&|_, _| 12 << 11 | 24 << 5 | 12));
        let hashes = |r: &[u8]| Some([long(r, 32), long(r, 40)]);
        let maps = [hashes(&floor), hashes(&holes), hashes(&flat)];
        let texture = |record| {
            let mut t = model_ir::plain_texture("floor".into(), 32, 32, 0);
            (t.wrap_s, t.wrap_t, t.record) = (1, 1, record);
            t
        };
        let ir = ModelIr { textures: vec![texture(0), texture(1), texture(2)], records: vec![floor, holes, flat], ..Default::default() };
        let laid = Laid::new(&ir).unwrap();
        let m = model_ir::MaterialIr { textures: vec![0, 1, 2], ..Default::default() };
        let still = finished::Moves::default();
        let made = |map: u8, light: bool, cover: u8| {
            let slot = texture_slot(map.into(), 0, [1, 1]);
            let texture = [slot, slot, NO_TEXTURE, if light { slot } else { NO_TEXTURE }];
            let surface = materials_table::Surface { texture, cover, art: ArtColour::MAP, ..Default::default() };
            let own = maps[usize::from(map)];
            Made { material: 0, signature: 0, surface, maps: [own, own, None, own.filter(|_| light)], height: None, fit: Fit { off: 0.0, map: true, vertex: false }, painted: false, shines: false }
        };

        let mut gathered = Gathered::default();
        let mut one = made(0, true, 0);
        let was = gathered.undither(&laid, &m, &mut one, still).expect("the floor holds dither");
        let named = undithered(&laid, &m, 0);
        assert_eq!((one.maps[0], one.maps[3]), (named, named), "its colour and its light are the clean picture");
        assert_eq!(one.maps[1], maps[0], "its mask reads the disc's own numbers");
        assert_eq!(one.surface.texture, was.surface.texture, "laid as the game's own is");
        assert_eq!(was.maps, [maps[0], maps[0], None, maps[0]], "and the record as it was, for a pack that changes the picture");
        let [hash, mark] = named.unwrap();
        assert_eq!(mark, finished::MADE_MARK | 1, "marked with the map that went in");
        let texels = super::super::texture::record_level0(&gathered.pictures[&hash]).unwrap().2;
        assert!(texels.iter().all(|t| t[0].abs_diff(texels[0][0]) <= 1 && t[3] == 255), "the picture in the store is flat");
        assert!(gathered.undither(&laid, &m, &mut one, still).is_none(), "once");

        let mut dark = made(0, false, 0);
        assert!(gathered.undither(&laid, &m, &mut dark, still).is_some());
        assert_eq!((dark.maps[0], dark.maps[3], dark.surface.texture[3]), (named, None, NO_TEXTURE), "a floor that gives no light gets none");
        for (what, mut one, moves) in [
            ("a picture its clip swaps", made(0, true, 0), finished::Moves { maps: 1, ..still }),
            ("a cutout's holes", made(1, true, 1), still),
            ("a flat floor", made(2, true, 0), still),
        ] {
            let (before, pictures) = (one.maps, gathered.pictures.len());
            assert!(gathered.undither(&laid, &m, &mut one, moves).is_none() && one.maps == before && gathered.pictures.len() == pictures, "{what} is left as it is");
        }
        assert!(gathered.undither(&laid, &m, &mut made(1, true, 2), still).is_some(), "the same picture where its alpha only blends");
    }

    /// Every record of the game's models (NEBULA_MODELS) that shows a picture without its dither: it can still be read as the
    /// surface it is, in the colour it had, and every picture it names is among those written.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn the_games_records_without_dither() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        let tables = super::super::census_invariants::shipped().unwrap();
        let next = std::sync::atomic::AtomicUsize::new(0);
        // Each such record by its name, with how far its colour moved; what cannot be read; the pictures and their bytes.
        let told = std::sync::Mutex::new((Vec::new(), Vec::new(), BTreeMap::new(), 0usize));
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
                scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
                    let Some(ir) = super::super::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                    let (mut gathered, written) = (Gathered::default(), Written::default());
                    if gathered.model(&format!("{model}.bdl"), 1, &ir, &tables, &written).is_none() {
                        continue;
                    }
                    let (key, laid, mut pack) = (model_key(&model, 1), Laid::new(&ir).unwrap(), Pack::default());
                    surfaces(&mut pack, &gathered.models, &mut Report::default());
                    let gains = cooked_stops(&model, &laid, &tables, &written).unwrap_or_default();
                    let record = |key: u64, i: usize| pack.uses.iter().find(|u| (u.model, u.material) == (key, i as u32)).map(|u| pack.records[u.record as usize].unpack());
                    for (i, m) in ir.materials.iter().enumerate() {
                        let (Some(shown), Some(plain)) = (record(key, i), record(key ^ PLAIN_KEY, i)) else { continue };
                        let of = pack.maps[(shown.texture[0] & NO_TEXTURE) as usize];
                        let own = (0..8u8).any(|map| undithered(&laid, m, map) == Some(of));
                        let mut told = told.lock().unwrap();
                        told.3 += usize::from(!own);
                        if !own {
                            continue;
                        }
                        let Ok(split) = art_split::split(m) else { continue };
                        let art = Art { laid: &laid, m, split: &split };
                        let share = super::super::pack_tables::debake_share(&model, &m.name);
                        let colour = |s: &materials_table::Surface| finished_colour(&art, i, s, &pack.maps, s.emission == [0.0; 3], &gains, share);
                        match (gathered.pictures.contains_key(&of[0]), colour(&shown), colour(&plain)) {
                            (true, Some(now), Some(was)) => told.0.push(((0..3).map(|k| (now[k] - was[k]).abs()).fold(0.0, f64::max), format!("{model}/{} {was:.3?} -> {now:.3?}", m.name))),
                            (_, _, None) => {} // the plain one cannot be read either
                            (there, now, was) => told.1.push(format!("{model}/{}: picture {there}, read {now:?}, before {was:?}", m.name)),
                        }
                    }
                    told.lock().unwrap().2.extend(gathered.pictures.iter().map(|(&h, r)| (h, r.len())));
                });
            }
        });
        let (mut read, lost, pictures, others) = told.into_inner().unwrap();
        read.sort_by(|a, b| b.0.total_cmp(&a.0));
        println!("{} records show a clean picture, {others} a finished one; {} pictures in all, {:.1} MB", read.len(), pictures.len(), pictures.values().sum::<usize>() as f64 / 1e6);
        read.iter().take(25).for_each(|r| println!("{:.4} {}", r.0, r.1));
        assert!(lost.is_empty(), "{} records cannot be read: {lost:#?}", lost.len());
        assert!(read.iter().any(|r| r.1.starts_with("ringbeamerrushplanet/floor1_v ")), "the Dreadnought's deck is not among them");
        assert!(read[0].0 < 0.02, "a surface changed its colour: {}", read[0].1);
    }

    /// A ball of eight faces `r` units about, of one material that light wanders `scatter` units inside of.
    fn ball(r: f32, scatter: [f32; 3], transport: Transport) -> u32 {
        let ir = ModelIr {
            materials: vec![Default::default()],
            shapes: vec![model_ir::ShapeIr { material: 0, ..Default::default() }],
            ..Default::default()
        };
        let corners = [[1.0, 0.0, 0.0], [-1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, -1.0, 0.0], [0.0, 0.0, 1.0], [0.0, 0.0, -1.0f64]];
        let indices = [0u32, 1].iter().flat_map(|&x| [2, 3].iter().flat_map(move |&y| [4, 5].iter().flat_map(move |&z| [x, y, z]))).collect();
        let posed = debake::Posed { positions: corners.map(|c| c.map(|v| v * f64::from(r))).to_vec(), normals: corners.to_vec(), indices };
        let laid = Laid { ir: &ir, pictures: Vec::new(), meshes: Vec::new(), posed: vec![posed] };
        let surface = materials_table::Surface { scatter, transport, ..Default::default() };
        wraps_of(&laid, &[Made { material: 0, signature: 0, surface, maps: [None; 4], height: None, fit: Fit { off: 0.0, map: false, vertex: false }, painted: false, shines: false }])[0]
    }

    #[test]
    fn an_assembly_blocks_core_is_a_light() {
        let tables = super::super::census_invariants::shipped().unwrap();
        for (signature, model, material) in [
            (0x1863da6c90cfcc13, "assemblyblockpartsa", "coreA_v"),
            (0x41ec7af99ce8564d, "assemblyblockpartse", "coreE_v"),
            (0x89b38604706d85d1, "assemblyblockpartstimera", "coreA_v"),
        ] {
            let row = tables.materials.row(signature, model, material).unwrap();
            assert_eq!(tables.substances.get(&row.substance).unwrap().family, Family::Light, "{model}/{material}");
        }
        for stem in ["a", "b", "c", "d", "e", "timera"] {
            let name = format!("assemblyblockparts{stem}");
            assert!(hit_record::glow_with_rule(&name, "coreA_v", &hit_record::read(&Default::default())).0[3] > 100.0, "{name}: its lamp lights the glass and who stands on it");
        }
    }

    /// The order a number is settled in: the substance, the review row over it, the painted-metal law over both; and what
    /// a rule of the tracer's only guessed is never laid over the substance.
    #[test]
    fn what_was_decided_stands_over_the_substance_and_a_guess_does_not() {
        use super::super::hit_record::{read, Decided};
        let substances = &super::super::census_invariants::shipped().unwrap().substances;
        let metal = |name: &str| substances.get(name).map(|s| (s.surface.f0, s.surface.edge_tint));
        let of = |name: &str| substances.get(name).unwrap().surface;
        let laid = |name: &str, class: Class, roughness: f32, metalness: f32, decided: Decided| {
            let mut r = read(&Default::default());
            (r.class, r.roughness, r.metal, r.decided) = (class, roughness, metalness, decided);
            let mut s = of(name);
            by_review(&mut s, &r, &metal);
            s
        };
        let both = Decided { roughness: true, metal: true, ..Default::default() };
        assert_eq!(laid("marble", Class::Dielectric, 1.0, 0.0, Decided::default()), of("marble"), "a guess is not laid over marble's polish");
        // The Observatory's ring: silver by its signature, blue paint over metal by the law.
        let ring = laid("silver", Class::Gloss, 0.32, 0.0, both);
        assert_eq!((ring.roughness, ring.metalness, ring.f0, ring.f0_from_art), (0.32, 0.0, [0.0; 3], false));
        // Painted by its signature, a bare metal of its art's colour by its row (the owner's Tier A).
        let bare = laid("painted-metal", Class::Metal, 0.14, 1.0, Decided { kind: 255, ..both });
        assert_eq!((bare.roughness, bare.metalness, bare.f0_from_art, bare.coat), (0.14, 1.0, true, 0.0));
        // A metal by name: that metal's own reflectance.
        let gold = laid("star", Class::Gloss, 0.14, 0.95, Decided { kind: 1, ..both });
        assert_eq!((gold.metalness, gold.f0, gold.f0_from_art), (0.95, of("gold").f0, false));
        // A metal its substance knows and its row does not name keeps its reflectance.
        assert_eq!(laid("steel", Class::Metal, 0.2, 1.0, both).f0, of("steel").f0);
        // A clear pane's metal is its silvering.
        let pane = laid("glass-pane", Class::Glass, 0.02, 0.7, both);
        assert_eq!((pane.roughness, pane.metalness), (0.02, 0.0));
        // Steel by its signature, a gem by its row (the crystal switch): light goes into it, no metal sends it back.
        let gem = laid("steel", Class::Glass, 0.015, 0.0, Decided { index: true, ..both });
        assert_eq!((gem.metalness, gem.f0, gem.f0_from_art), (0.0, [0.0; 3], false));
        let red = laid("plastic", Class::Gloss, 0.2, 0.0, Decided { colour: Some([0.8, 0.1, 0.1]), ..both });
        assert_eq!(red.art, ArtColour { gain: [0.8, 0.1, 0.1], ..ArtColour::MAP });
        // A row's glow reaches the record; a guess's does not, and a substance that glows keeps its own.
        let glow = |name: &str, emission: bool| {
            let mut r = read(&Default::default());
            (r.class, r.emission, r.decided) = (Class::Gloss, [0.5, 0.25, 0.0], Decided { emission, ..Default::default() });
            let mut s = of(name);
            by_review(&mut s, &r, &metal);
            s.emission
        };
        assert_eq!(glow("gold", true), [50.0, 25.0, 0.0], "a coin's row");
        assert_eq!(glow("gold", false), [0.0; 3]);
        let mut ember = of("ember");
        ember.emission = [270.0; 3];
        let mut r = read(&Default::default());
        (r.class, r.emission, r.decided) = (Class::Emissive, [0.5; 3], Decided { emission: true, ..Default::default() });
        by_review(&mut ember, &r, &metal);
        assert_eq!(ember.emission, [270.0; 3], "what glows of itself keeps its own");
    }

    #[test]
    fn light_comes_round_skin_by_its_bend_and_round_nothing_else() {
        let skin = [0.8, 0.3, 0.15];
        let at = |word: u32| [0, 8, 16].map(|s| f64::from(word >> s & 255) / WRAP_STEPS);
        let small = at(ball(4.0, skin, Transport::Opaque));
        for k in 0..3 {
            let want = f64::from(skin[k]) / (f64::from(skin[k]) + 4.0);
            assert!((small[k] - want).abs() < 1.0 / WRAP_STEPS, "a ball's bend is its radius: {small:?}");
        }
        let large = at(ball(40.0, skin, Transport::Opaque));
        assert!(large[0] > large[1] && large[1] > large[2] && large[2] > 0.0 && large[0] < small[0], "{large:?}: less round a gentle bend, red the most");
        assert_eq!(ball(4.0, [0.0; 3], Transport::Opaque), 0, "light wanders in no stone");
        assert_eq!(ball(4.0, skin, Transport::Thin), 0, "a leaf lets its light through, round no bend");
        assert_eq!(ball(0.01, [9.0; 3], Transport::Opaque), 0xFF_FFFF, "no more than its byte holds, and no word of another's");
    }

    /// The share of each material's edges that no second triangle of the whole posed model meets (corners welded by place,
    /// a hundredth of a unit): near 0, a skin over a body; near 1, cards.
    fn open_edges(laid: &Laid) -> Vec<f32> {
        let key = |p: [f64; 3]| p.map(|v| (v * 100.0).round() as i64);
        let each = |visit: &mut dyn FnMut(usize, ([i64; 3], [i64; 3]))| {
            for (shape, posed) in laid.ir.shapes.iter().zip(&laid.posed) {
                for t in posed.indices.chunks_exact(3) {
                    let c = [t[0], t[1], t[2]].map(|i| key(posed.positions[i as usize]));
                    if c[0] == c[1] || c[1] == c[2] || c[2] == c[0] {
                        continue;
                    }
                    (0..3).for_each(|k| visit(shape.material as usize, (c[k].min(c[(k + 1) % 3]), c[k].max(c[(k + 1) % 3]))));
                }
            }
        };
        let mut met = std::collections::HashMap::<_, u32>::new();
        each(&mut |_, edge| *met.entry(edge).or_default() += 1);
        let mut of = vec![(0u32, 0u32); laid.ir.materials.len()];
        each(&mut |material, edge| {
            of[material].0 += u32::from(met[&edge] == 1);
            of[material].1 += 1;
        });
        of.iter().map(|&(open, all)| open as f32 / all.max(1) as f32).collect()
    }

    /// Stone, earth, a liquid or lava read by the tracer as a metal: what no use of the game may be. (One whose art has
    /// a picture and whose record has none stops `made_of` itself: the list has it as UNREAD.)
    fn fault_of(model: &str, m: &model_ir::MaterialIr, one: &Made, class: Class, tables: &Tables) -> Option<String> {
        let row = tables.materials.row(one.signature, model, &m.name)?;
        let ground = matches!(tables.substances.get(&row.substance)?.family, Family::Stone | Family::Earth | Family::Liquid | Family::Lava);
        (ground && class == Class::Metal).then(|| format!("{model}/{}: {}, a metal to the tracer", m.name, row.substance))
    }

    /// A map that says little beside the paint on a mesh (Bubble Breeze's mud, Dark Matter Plant's lava) stays in the record,
    /// though the paint alone fits nearly as well; a dummy of one colour and a reflection are no picture.
    #[test]
    fn a_faint_picture_is_kept_and_a_dummy_is_not() {
        use super::super::census_invariants::tests::{asset, ball, Asset};
        use super::super::debake_map::Picture;
        fn paint(n: V3) -> f64 {
            0.3 + 0.5 * n[1].max(0.0)
        }
        let swamp = asset("swamp", [[255; 3]; 2], paint, "mud", "");
        // Two specks on an even map; the even map alone, a dummy; the specks on a map read by the look.
        for (what, specks, kept) in [(swamp.clone(), 2, true), (swamp.clone(), 0, false), (Asset { seen: true, ..swamp }, 2, false)] {
            let (ir, _, mesh, posed) = ball(&what);
            let pictures = vec![Some(Picture::new(16, 16, (0..256).map(|n| [if n % 128 < 1 && n / 128 < specks { 190 } else { 255 }; 3]).map(|[r, g, b]| [r, g, b, 255]).collect()))];
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            let split = art_split::split(m).unwrap();
            let made = |pictured: bool| colour_of(&Art { laid: &laid, m, split: &split }, 0, 0.0, 1.0, true, true, pictured);
            let (by_fit, by_rule) = (made(false), made(true));
            assert_eq!(by_fit.slot & NO_TEXTURE, NO_TEXTURE, "the fit alone leaves it out: {:?}", by_fit.fit);
            assert_eq!(by_rule.slot & NO_TEXTURE != NO_TEXTURE, kept, "{:?}", by_rule.fit);
            assert!(!kept || by_rule.fit.off < 0.01, "as it looks in the game: {:?}", by_rule.fit);
            // The cook's own rule: a record without the map is refused for any family but water, unless a row colours it.
            let lost = |family, map, coloured| picture_lost(&laid, m, &split, family, map, coloured);
            for family in [Family::Liquid, Family::Lava, Family::Stone] {
                assert_eq!((lost(family, None, false), lost(family, None, true), lost(family, Some([1, 2]), false)), (kept, false, false));
            }
            assert!(!lost(Family::Water, None, false));
        }
    }

    /// A map a pattern clip gives other pictures is fitted over them all. The boss's egg of Good Egg has a dark red one in its
    /// file, whose green the program cuts to nothing; the game shows it a white one, and its record made that salmon.
    #[test]
    fn a_swapped_picture_keeps_its_hue() {
        use super::super::census_invariants::tests::{asset, ball};
        use super::super::clip::{ClipIr, Target, Track, KIND_PATTERN};
        use super::super::debake_map::Picture;
        let (mut ir, _, mesh, posed) = ball(&asset("egg", [[255; 3]; 2], |_| 1.0, "bone", ""));
        let checks = |dark: [u8; 3], light: [u8; 3]| Picture::new(16, 16, (0..256).map(|n| if (n / 4 + n / 64) % 2 == 0 { dark } else { light }).map(|[r, g, b]| [r, g, b, 255]).collect());
        ir.textures.push(ir.textures[0].clone());
        let m = &mut ir.materials[0];
        m.name = "Shell".into();
        m.stages[0].color_in = [15, 12, 8, 2]; // register 0 and the map: a grey step down
        m.registers[0] = [-60, -60, -60, 0];
        m.textures = vec![0, 1];
        let mut written = Written::default();
        let named = |indices| ClipIr {
            kind: KIND_PATTERN,
            tracks: vec![Track { count: 2, at: 0, ..Track::default() }],
            targets: vec![Target { name: b"Shell".to_vec(), material: 0, slot: 0, center: [0.0; 3] }],
            indices,
            ..ClipIr::default()
        };
        written.add_moves("/ObjectData/Egg.arc/Egg/Vs1.btp", &named(vec![0, 1]));
        let laid = Laid { ir: &ir, pictures: vec![Some(checks([110, 60, 55], [215, 60, 50])), Some(checks([235, 235, 225], [120, 120, 110]))], meshes: vec![mesh], posed: vec![posed] };
        let m = &ir.materials[0];
        let split = art_split::split(m).unwrap();
        let art = Art { laid: &laid, m, split: &split };
        let others = written.swapped("egg", m, 2);
        assert_eq!((others.len(), others[0].textures[0], written.swapped("egg", m, 1).len(), written.swapped("nut", m, 2).len()), (1, 1, 0, 0));
        let white = |others: &[model_ir::MaterialIr]| {
            let own = colour_painted(&art, others, 0, 0.0, 1.0, true, true, true, false, None).art;
            [0, 1, 2].map(|k: usize| own.gain[k] * [0.922, 0.922, 0.882][k] + own.base[k])
        };
        let (alone, all) = (white(&[]), white(&others));
        assert!(alone[1] < 0.5 * alone[0], "by the file's picture alone the white turns red: {alone:?}");
        assert!((all[1] - all[0]).abs() < 0.08 && all[2] > 0.85 * all[0] && all[0] > 0.5, "white, as the game shows it: {all:?}");
    }

    /// A record keeps the map that fits its art best, and says which coordinate reads it where the stages' first colour is read through
    /// another: the tracer moves the picture by that one's rows (a saucer's brushed rim, a tenth of its map long, was at the whole of it).
    #[test]
    fn a_records_picture_says_the_coordinate_that_reads_it() {
        use super::super::census_invariants::shipped;
        use super::super::census_invariants::tests::{asset, ball};
        use super::super::debake_map::Picture;
        use super::super::model_ir::{CoordIr, StageIr};
        let what = asset("saucer", [[200, 180, 120], [40, 40, 40]], |_| 1.0, "painted-metal", "");
        // Which of the two coordinates reads the checks; the other reads an even map.
        for checks in [0u8, 1] {
            let (mut ir, pictures, mesh, posed): (_, Vec<Option<Picture>>, _, _) = ball(&what);
            let m = &mut ir.materials[0];
            m.coords.push(CoordIr { matrix: 0, ..m.coords[0] });
            (m.matrices[0].info, m.matrices[0].scale) = (0, [4.0, 1.0]);
            m.stages.push(StageIr { map: 1, coord: 1, color_in: [15, 8, 0, 15], ..m.stages[0] });
            (m.pixel_stage_count, m.textures) = (2, vec![0, 1]);
            ir.textures.push(ir.textures[0].clone());
            ir.textures.iter_mut().for_each(|t| t.record = 0);
            ir.records = vec![vec![1; super::super::texture::HEADER]];
            let mut pictures = vec![pictures.into_iter().next().unwrap(), Some(Picture::new(16, 16, vec![[230, 230, 230, 255]; 256]))];
            pictures.rotate_left(usize::from(checks));
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            assert_eq!(rt_measure::base_coordinate(m), 1);
            let mut tables = shipped().unwrap();
            let signature = laid.signature(m, &art_split::split(m).unwrap()).0;
            let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{signature:016x}\t\tpainted-metal\t\tverified\tone colour\tsaucer\n");
            tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
            let s = &made_of("saucer", &laid, &tables, &Written::default()).unwrap().0[0].surface;
            assert_eq!((s.texture[0] & NO_TEXTURE, s.read_by), (u32::from(checks), [0, 2][usize::from(checks)]), "map {checks}");
            assert_eq!(SurfaceRecord::pack(s).unpack().read_by, s.read_by);
        }
    }

    /// A review row's colour is laid over the picture an art draws, and stands alone where it draws none; only a
    /// signature's albedo= leaves the picture out. Gearmo's own row (rt_materials.tsv), on a ball that bears his names.
    #[test]
    fn a_reviewed_colour_keeps_the_picture_under_it() {
        use super::super::census_invariants::tests::{asset, ball, Asset};
        use super::super::census_invariants::shipped;
        use super::super::debake_map::Picture;
        use super::super::rt_census::ATLAS_PAINT_FACE;
        const PICTURE: [u64; 2] = [0x1122_3344_5566_7788, 0x99AA_BBCC_DDEE_FF01];
        let atlas = asset("caretaker", [[200, 180, 120], [40, 40, 40]], |_| 1.0, "painted-metal", "");
        // What the art is, the signature's settings, whether the record has the picture.
        for (what, set, kept) in [(atlas.clone(), "", true), (atlas.clone(), "albedo=0.07,0.045,0.035", false), (Asset { seen: true, ..atlas }, "", false)] {
            let (mut ir, pictures, mesh, posed): (_, Vec<Option<Picture>>, _, _) = ball(&what);
            ir.materials[0].name = "BodyMat2_v".into();
            let mut record = vec![0; super::super::texture::HEADER];
            record[32..40].copy_from_slice(&PICTURE[0].to_le_bytes());
            record[40..48].copy_from_slice(&PICTURE[1].to_le_bytes());
            (ir.records, ir.textures[0].record) = (vec![record], 0);
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            let split = art_split::split(m).unwrap();
            let mut tables = shipped().unwrap();
            let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{:016x}\t\tpainted-metal\t{set}\tverified\tone colour\tcaretaker\n", laid.signature(m, &split).0);
            tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
            let (made, _) = made_of("caretaker", &laid, &tables, &Written::default()).unwrap();
            let s = &made[0].surface;
            assert_eq!(s.art.gain, ATLAS_PAINT_FACE, "the row's colour, {set:?}");
            assert_eq!((s.texture[0] & NO_TEXTURE != NO_TEXTURE, s.texture[3] == s.texture[0], made[0].maps[0]), (kept, true, kept.then_some(PICTURE)), "{set:?}");
            // A record that drops the picture all the same stops the cook, the row's colour or not.
            assert_eq!(picture_lost(&laid, m, &split, Family::Metal, None, !set.is_empty()), kept);
        }
    }

    /// Melty Molten's rock: `wet=mask` beside `art=warp` names the bending map as the mask too, the level its highest share lies
    /// over and the patch's roughness in the coat's place; either alone names none.
    #[test]
    fn a_bending_map_is_the_mask_of_what_it_wears() {
        let steps = Picture::new(10, 1, (0..10u8).map(|k| [0, 10 * k, 0, 255]).collect());
        assert_eq!([0.2, 0.5, 0.0, 1.0].map(|share| (highest(&steps, share) * 255.0).round()), [80.0, 50.0, 90.0, 0.0], "two of ten lie from the ninth up");
        use super::super::census_invariants::shipped;
        use super::super::census_invariants::tests::{asset, ball};
        for (set, both) in [("wet=mask art=warp:2 coat=0.2 coat_rough=0.12", true), ("art=warp:2", false), ("wet=mask", false)] {
            let set = format!("albedo=0.03,0.03,0.01 {set}");
            let (mut ir, pictures, mesh, posed): (_, Vec<Option<Picture>>, _, _) = ball(&asset("slab", [[90, 90, 90], [160, 160, 160]], |_| 1.0, "rock", ""));
            ir.materials[0].warp_orders = vec![[0, 0, 0, 0]];
            (ir.records, ir.textures[0].record) = (vec![vec![7; super::super::texture::HEADER]], 0);
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let split = art_split::split(&ir.materials[0]).unwrap();
            let mut tables = shipped().unwrap();
            let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{:016x}\t\trock\t{set}\tverified\tone colour\tslab\n", laid.signature(&ir.materials[0], &split).0);
            tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
            let (made, _) = made_of("slab", &laid, &tables, &Written::default()).unwrap();
            let (s, maps) = (&made[0].surface, &made[0].maps);
            assert_eq!((s.texture[1] & NO_TEXTURE != NO_TEXTURE, maps[1].is_some() && maps[1] == maps[0]), (both, both), "{set}");
            let level = highest(laid.picture(&ir.materials[0], 0).expect("its picture").0, 0.2);
            assert!(!both || (s.wet_mask && s.texture[1] == s.texture[0] && (s.coat, s.coat_roughness) == (level, 0.12)), "{set}: {s:?}");
        }
    }

    /// A coin's star is painted on its corners and its map is a painted reflection: a review row's colour sets the coin's
    /// hue and the star stays. A mesh painted one colour all over takes the row's colour alone.
    #[test]
    fn a_reviewed_colour_keeps_the_paint_on_the_corners() {
        use super::super::census_invariants::tests::{asset, ball, Asset};
        use super::super::census_invariants::shipped;
        let star: fn([f64; 3]) -> f64 = |n| if n[1] > 0.5 { 1.0 } else { 0.4 };
        let one: fn([f64; 3]) -> f64 = |_| 1.0;
        let record = |paint: fn([f64; 3]) -> f64| {
            let what = Asset { seen: true, ..asset("purplecoin", [[150, 110, 190], [160, 120, 200]], paint, "painted-metal", "") };
            let (mut ir, pictures, mesh, posed) = ball(&what);
            ir.materials[0].name = "lambert3_v".into();
            // Half the reflection over the corners' colour.
            ir.materials[0].stages[0].color_in = [15, 8, 12, 10];
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            let split = art_split::split(m).unwrap();
            let mut tables = shipped().unwrap();
            let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{:016x}\t\tpainted-metal\t\tverified\ta coin\tpurplecoin\n", laid.signature(m, &split).0);
            tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
            made_of("purplecoin", &laid, &tables, &Written::default()).unwrap().0[0].surface.art
        };
        let (painted, plain) = (record(star), record(one));
        assert!(!plain.vertex_on_map && !plain.vertex_on_base, "one colour all over: {plain:?}");
        assert!(painted.vertex_on_map || painted.vertex_on_base, "the star is lost: {painted:?}");
        let (lit, shade) = (painted.at([1.0; 3], [1.0; 3]).map(materials_table::encoded), painted.at([1.0; 3], [0.4; 3]).map(materials_table::encoded));
        assert!((0..3).all(|k| lit[k] >= f64::from(plain.gain[k]) - 1e-3 && shade[k] <= f64::from(plain.gain[k]) + 1e-3), "{lit:?} {shade:?} about {:?}", plain.gain);
        assert!(lit[2] > shade[2] + 0.1, "{lit:?} {shade:?}");
    }

    /// A program with no light in it that doubles a map past white clips it a channel at a time, and the record says
    /// that colour; where light comes into the same stage the hue stays.
    #[test]
    fn paint_doubled_past_white_is_clipped_and_under_light_keeps_its_hue() {
        use super::super::census_invariants::tests::{asset, ball};
        use super::super::census_invariants::shipped;
        let one: fn([f64; 3]) -> f64 = |_| 1.0;
        let record = |raster: u8| {
            let (mut ir, pictures, mesh, posed) = ball(&asset("plate", [[220, 160, 0], [220, 160, 0]], one, "painted-metal", ""));
            ir.materials[0].stages[0].color_in = [15, 8, raster, 15];
            ir.materials[0].stages[0].color_scale = 1;
            ir.materials[0].channels[0].enable = 1;
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            let split = art_split::split(m).unwrap();
            let mut tables = shipped().unwrap();
            let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{:016x}\t\tpainted-metal\t\tverified\ta plate\tplate\n", laid.signature(m, &split).0);
            tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
            let surface = made_of("plate", &laid, &tables, &Written::default()).unwrap().0[0].surface;
            let read = surface.texture[0] & NO_TEXTURE != NO_TEXTURE;
            let texel = if read { [220.0, 160.0, 0.0].map(|v| v / 255.0) } else { [1.0; 3] };
            surface.art.at(texel, [1.0; 3]).map(materials_table::encoded)
        };
        let (unlit, lit) = (record(12), record(10));
        // (A painted metal's albedo stops at 0.90, 0.955 as drawn.)
        assert!(unlit[0] > 0.93 && (unlit[1] / unlit[0] - 1.0).abs() < 0.02 && unlit[2] < 0.02, "clipped to yellow: {unlit:?}");
        assert!(lit[0] > 0.93 && (lit[1] / lit[0] - 160.0 / 220.0).abs() < 0.03, "the orange's hue under light: {lit:?}");
    }

    /// A part of the Observatory that comes on (programs.rs turned_on), its corner colour a mask of its two paints: the corner
    /// tints its record is read with reach the model that is written, not the copy the lit colours were read in. Lost, the
    /// record's gain stood alone and the whole part was one flat colour.
    #[test]
    fn a_part_that_comes_on_keeps_its_corner_tints() {
        use super::super::census_invariants::shipped;
        use super::super::clip::{self, ClipIr, Target, Track};
        use super::super::model_ir::{ArraysIr, Corner, GroupIr, MaterialIr, ShapeIr, StageIr, ATTR_COLOR0, ATTR_NORMAL};
        // The first constant times the corner's red, and a quarter of white in its place by its green: no gain on the corner's
        // own colour says that.
        let stage = |raster_swap, color_constant, color_in| StageIr { map: 0xFF, coord: 0xFF, channel: 4, color_in, alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, raster_swap, color_constant, ..Default::default() };
        let mut m = MaterialIr { name: "Sand_v".into(), pixel_stage_count: 2, swaps: [[0, 1, 2, 3], [0, 0, 0, 3], [1, 1, 1, 3], [0, 1, 2, 3]], alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        m.stages = vec![stage(1, 0x0C, [15, 14, 10, 15]), stage(2, 6, [0, 14, 10, 15])];
        m.constants = [[0, 0, 0, 255], [255; 4], [255; 4], [255; 4]];
        let mut arrays = ArraysIr::default();
        let mut group = GroupIr { attributes: ATTR_NORMAL | ATTR_COLOR0, ..Default::default() };
        // Four squares, each of one corner colour.
        for (n, paint) in [0x0000_00FF_u32, 0xFF00_00FF, 0x00FF_00FF, 0xFFFF_00FF].into_iter().enumerate() {
            arrays.colors[0].push(paint);
            for (x, y) in [(0.0f32, 0.0f32), (1.0, 0.0), (0.0, 1.0), (1.0, 1.0)] {
                let at = arrays.positions.len() as u32;
                arrays.positions.push([(x + 2.0 * n as f32) * 100.0, 0.0, y * 100.0]);
                arrays.normals.push([0.0, 1.0, 0.0]);
                group.corners.push(Corner { position: at, normal: at, tangent: 0, binormal: 0, color: [n as u32, 0], coord: Vec::new(), matrix: 0, texture_matrix: Vec::new() });
            }
            group.indices.extend([0, 2, 1, 1, 2, 3].map(|v| v + 4 * n as u32));
        }
        let ir = ModelIr { arrays, draw_matrices: vec![(0, 0)], materials: vec![m], shapes: vec![ShapeIr { groups: vec![group], material: 0, ..Default::default() }], ..Default::default() };
        // The clip that turns the part on: that constant from black to its sand.
        let lit = [255.0f32, 191.0, 64.0, 255.0];
        let clip = ClipIr {
            kind: clip::KIND_REGISTERS,
            frames: 119,
            second_count: 1,
            tracks: (0..4u32).map(|k| Track { count: 2, stride: 3, integer_keys: false, at: k * 6 }).collect(),
            targets: vec![Target { name: b"Sand_v".to_vec(), material: 0, slot: 0, center: [0.0; 3] }],
            values: (0..4).flat_map(|k| [0.0, if k == 3 { 255.0 } else { 0.0 }, 0.0, 119.0, lit[k], 0.0]).collect(),
            ..ClipIr::default()
        };
        let mut written = Written::default();
        written.add("/ObjectData/Part.arc/Revival.brk", &clip);
        let on = written.turned_on("part", &ir);
        assert!(matches!(on, std::borrow::Cow::Owned(_)), "read in a copy that has it on");
        let signature = Laid::new(&on).unwrap().signature(&on.materials[0], &art_split::split(&on.materials[0]).unwrap()).0;
        let mut tables = shipped().unwrap();
        let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{signature:016x}\t\tbrick\t\tverified\ta mask\tpart\n");
        tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
        let mut gathered = Gathered::default();
        gathered.model("/ObjectData/Part.arc/Part.bdl", 1, &ir, &tables, &written).unwrap_or_else(|| panic!("{:?}", gathered.unknown));
        assert_eq!(gathered.tinted().len(), 1, "its record is read with corner tints");
        let tints = ir.tints.get().expect("the written model has them");
        assert!(tints[0].len() == 16 && (1..4).all(|n| tints[0][4 * n] != tints[0][0]), "a colour a square: {tints:?}");
    }

    /// Marble planet's frame draws a gold reflection alone: by `f0=paint` it is the metal's gold on a white corner and
    /// redder on an orange one, never the black its art is.
    #[test]
    fn a_metal_by_its_paint_is_never_black() {
        let art = own_by_paint([1.0, 0.66, 0.15]);
        let (white, orange) = (art.at([1.0; 3], [1.0; 3]), art.at([1.0; 3], [1.0, 0.36, 0.0]));
        assert!(white[0] > 0.9 && (white[1] - 0.66).abs() < 0.02 && (white[2] - 0.15).abs() < 0.02, "{white:?}");
        assert!(orange[0] > 0.9 && orange[1] < 0.2 && orange[2] < 0.01, "{orange:?}");
    }

    /// A surface drawn as a painted reflection that a picture pushes about holds no map: with `art=warp` its record
    /// holds that picture, about the same colour.
    #[test]
    fn the_picture_that_warps_a_reflection_is_the_pattern() {
        use super::super::census_invariants::tests::{asset, ball};
        let what = asset("slab", [[90, 90, 90], [160, 160, 160]], |_| 1.0, "marble", "");
        let (mut ir, pictures, mesh, posed) = ball(&what);
        ir.materials[0].warp_orders = vec![[0, 0, 0, 0]];
        let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
        let flat = ArtColour { gain: [0.5; 3], ..ArtColour::MAP };
        let (slot, art) = warp_picture(&laid, &ir.materials[0], flat, 1.0).expect("a picture warps");
        assert_eq!(slot & NO_TEXTURE, 0, "the warp's map");
        let mean = laid.picture(&ir.materials[0], 0).expect("its picture").0.mean;
        assert!((0..3).all(|k| (f64::from(art.gain[k]) * mean[k] - 0.5).abs() < 1e-5), "{art:?} {mean:?}");
        // At four times the contrast the mean still shows the colour, and a tenth under it shows four tenths less.
        let (_, four) = warp_picture(&laid, &ir.materials[0], flat, 4.0).expect("a picture warps");
        for k in 0..3 {
            let shown = |texel: f64| f64::from(four.gain[k]) * texel + f64::from(four.base[k]);
            assert!((shown(mean[k]) - 0.5).abs() < 1e-5 && (shown(0.9 * mean[k]) - 0.3).abs() < 1e-5, "{four:?} {mean:?}");
        }
        // Turned over, the mean still shows the colour and a tenth under it shows that much more.
        let (_, over) = warp_picture(&laid, &ir.materials[0], flat, -4.0).expect("a picture warps");
        for k in 0..3 {
            let shown = |texel: f64| f64::from(over.gain[k]) * texel + f64::from(over.base[k]);
            assert!((shown(mean[k]) - 0.5).abs() < 1e-5 && (shown(0.9 * mean[k]) - 0.7).abs() < 1e-5, "{over:?} {mean:?}");
        }
        // A metal by its corners' paint: at white paint and the picture's mean its own colour, and where the paint is black the
        // picture's own share of it is left, as the game's reflection is: a seam painted black is no black line.
        let (_, painted) = warp_picture(&laid, &ir.materials[0], own_by_paint([0.2; 3]), 0.4).expect("a picture warps");
        let whole = encoded(0.2);
        for (paint, share) in [(1.0, 1.0), (0.5, 0.7), (0.0, 0.4)] {
            let shown = painted.at([0, 1, 2].map(|k| mean[k]), [paint; 3]).map(encoded);
            assert!(shown.iter().all(|v| (v - share * whole).abs() < 1e-3), "{painted:?} at {paint}: {shown:?}");
        }
        let mut none = ir.materials[0].clone();
        none.warp_orders.clear();
        assert!(warp_picture(&laid, &none, flat, 1.0).is_none());
        // The same map as the relief: its mean on the mesh, by the colour's own coordinate or not at all.
        let mut skin = materials_table::Surface { art, ..Default::default() };
        assert!(relief(&laid, &ir.materials[0], &mut skin, 32.0).is_none() && skin.height.slot == materials_table::NO_HEIGHT, "no colour map to lie by");
        skin.texture[0] = slot;
        assert_eq!(relief(&laid, &ir.materials[0], &mut skin, 32.0), Some(0));
        assert!(skin.height.scale == 32.0 && (f64::from(skin.height.mid) - mean[0]).abs() < 1e-5, "{:?} {mean:?}", skin.height);
        let made = |height| Made { material: 0, signature: 1, surface: skin, maps: [Some([9, 9]), None, None, None], height, fit: Fit { off: 0.0, map: true, vertex: false }, painted: false, shines: false };
        let mut pack = Pack::default();
        surfaces(&mut pack, &[("slab".into(), 1, vec![made(Some([4, 4]))])], &mut Report::default());
        let shown = pack.records[0].unpack();
        assert_eq!((pack.maps.clone(), shown.texture[0] & NO_TEXTURE, shown.height.slot), (vec![[4, 4], [9, 9]], 1, 0), "its height is named in the pack's maps, beside its colour");
        let mut bare = Pack::default();
        surfaces(&mut bare, &[("slab".into(), 1, vec![made(None)])], &mut Report::default());
        assert_eq!(bare.records[0].unpack().height.slot, materials_table::NO_HEIGHT, "a height that is no picture of the model's is none");
        skin.texture[0] = slot ^ 1 << 20;
        assert!(relief(&laid, &ir.materials[0], &mut skin, 32.0).is_none(), "a colour that lies by another coordinate");
        // Its own picture as grain, from a record that held one flat colour: the mean still shows it.
        let mut own = ir.materials[0].clone();
        own.pixel_stage_count = 1;
        (own.stages[0].map, own.stages[0].coord) = (0, 0);
        own.coords = vec![super::super::model_ir::CoordIr { kind: 1, source: 4, matrix: 30 }];
        let level = ArtColour { gain: [0.0; 3], base: [0.4; 3], vertex_on_map: true, ..ArtColour::MAP };
        let (_, grain) = grain_picture(&laid, &own, level, 2.0).expect("it reads a picture by the mesh");
        assert!(!grain.vertex_on_map && !grain.vertex_on_base, "a mesh without paint is no black one: {grain:?}");
        for k in 0..3 {
            let shown = |texel: f64| f64::from(grain.gain[k]) * texel + f64::from(grain.base[k]);
            assert!((shown(mean[k]) - 0.4).abs() < 1e-5 && (shown(0.9 * mean[k]) - 0.32).abs() < 1e-5, "{grain:?} {mean:?}");
        }
        own.coords[0].source = 1;
        assert!(grain_picture(&laid, &own, level, 2.0).is_none(), "a sphere picture is no grain");
    }

    /// Dark paint on a mesh's corners (an egg shell's shade) is not left to the record's own colour: there the gains
    /// that take it out were dropped and the surface stood near black.
    #[test]
    fn dark_corner_paint_is_read_from_the_corners_and_keeps_its_gains() {
        use super::super::census_invariants::tests::{asset, ball};
        use super::super::census_invariants::shipped;
        use super::super::debake_map::Picture;
        let shell = asset("eggshell", [[200, 190, 170], [150, 140, 120]], |_| 0.2, "rock", "");
        let (mut ir, pictures, mesh, posed): (_, Vec<Option<Picture>>, _, _) = ball(&shell);
        // The map's record, so the surface can name its picture.
        let mut record = vec![0; super::super::texture::HEADER];
        record[32..48].copy_from_slice(&[7; 16]);
        (ir.records, ir.textures[0].record) = (vec![record], 0);
        let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
        let split = art_split::split(&ir.materials[0]).unwrap();
        let mut tables = shipped().unwrap();
        let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{:016x}\t\trock\t\tverified\ta shell\teggshell\n", laid.signature(&ir.materials[0], &split).0);
        tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
        let (made, mut stops) = made_of("eggshell", &laid, &tables, &Written::default()).unwrap();
        let mean = stops[0].iter().sum::<f64>() / stops[0].len().max(1) as f64;
        assert!(made[0].painted && mean >= PAINT_DARK, "the paint is dark: {mean}");
        assert!(made[0].surface.art.vertex_on_map, "the record reads the corners' colour: {:?}", made[0].surface.art);
        assert!(made[0].fit.off < PAINT_WORTH, "{:?}", made[0].fit);
        held_stops(&ir, &made, &BTreeSet::new(), &[], &mut stops);
        assert!(!stops[0].is_empty(), "the gains that take the paint out reach the game file");
        // The same row with `art=whole` keeps the corners' paint as it is drawn (the Observatory's cream disc).
        let whole = text.replace("\trock\t\t", "\trock\tart=whole\t");
        assert_ne!(whole, text);
        tables.materials = materials_table::Materials::parse(&whole, &tables.substances).unwrap();
        let (made, stops) = made_of("eggshell", &laid, &tables, &Written::default()).unwrap();
        assert!(stops[0].is_empty() && made[0].surface.art.vertex_on_map, "nothing of a whole paint is taken out: {:?}", made[0].surface.art);
    }

    /// A bean planet's fur: map * corners, then + lerp(corners, a dark constant, a map by the normal) - 1/2, doubled. The map is near
    /// white, so the half bites: read with the map out it was over twice as bright, and flat. The same stages over corners all of one
    /// grey show next to nothing of them, and that is their paint too (Bonefin's bones, nearly black in the game).
    #[test]
    fn a_fur_that_stands_on_a_half_taken_off_is_read_as_the_stages_show_it() {
        use super::super::census_invariants::tests::{asset, ball};
        use super::super::debake_map::Picture;
        // The mean light with the map out, at the map's level, and as it is read.
        let read = |paint: fn(V3) -> f64| {
            let (mut ir, mut pictures, mesh, posed): (_, Vec<Option<Picture>>, _, _) = ball(&asset("bean", [[30, 130, 48], [40, 160, 60]], paint, "felt", ""));
            pictures.push(Some(Picture::new(4, 1, vec![[164, 164, 164, 255], [204; 4], [204; 4], [244, 244, 244, 255]])));
            let second = ir.textures[0].clone();
            ir.textures.push(second);
            let m = &mut ir.materials[0];
            let mut second = m.stages[0].clone();
            (second.map, second.coord, second.color_in, second.color_bias, second.color_scale) = (1, 1, [10, 14, 8, 0], 2, 1);
            m.stages.push(second);
            m.pixel_stage_count = 2;
            m.constants[0] = [105, 63, 95, 255];
            m.textures.push(1);
            m.coords.push(super::super::model_ir::CoordIr { kind: 1, source: 1, matrix: 0 });
            let laid = Laid { ir: &ir, pictures, meshes: vec![mesh], posed: vec![posed] };
            let m = &ir.materials[0];
            let x = art_split::split(m).unwrap();
            assert!(x.sunk);
            let level = reflection_level(&laid, m, &x).unwrap();
            let light = |split: &Split| {
                let art = Art { laid: &laid, m, split };
                let (points, _) = art.points(0, 256);
                points.iter().map(|(shape, at)| three_luma(art.shown_with(*shape, at, false, None).0)).sum::<f64>() / points.len() as f64
            };
            [light(&art_split::split_under(m, level).unwrap()), light(&art_split::at_level(m, art_split::split(m).unwrap(), level)), light(&read_at_level(&laid, m, 0, x, level))]
        };
        let [without, shown, bean] = read(|n| 0.2 + 0.8 * (0.5 + 0.5 * n[1]));
        assert!(without > 2.0 * shown && bean == shown, "the fur: {without} {shown} {bean}");
        let [without, shown, bones] = read(|_| 0.4);
        assert!(without > 4.0 * shown && bones == shown, "the bones: {without} {shown} {bones}");
    }

    /// Every material of a folder of the game's models (NEBULA_MODELS: `<model>.bdl`, `.bmd`) as both writers take it, the
    /// tracer's record and the surface's, a line each to NEBULA_USES: what a change of the tables changes is the two
    /// files' difference, with no cook of the disc. No clip is read (a pulse is not told), and a far twin follows its near
    /// model by the files' names, the near one's the shorter and so the first. With NEBULA_RULES set, what breaks the
    /// census's rules of a surface (census_invariants.rs C-02 to C-11) goes to the file's name with `.rules` after it (it
    /// reads every model's pictures a second time: twice as long).
    #[test]
    #[ignore = "NEBULA_MODELS and NEBULA_USES name the models' folder and the file it writes"]
    fn every_use_of_the_models_is_listed() {
        use super::super::hit_record;
        let (Some(folder), Some(out)) = (std::env::var_os("NEBULA_MODELS"), std::env::var_os("NEBULA_USES")) else { panic!("NEBULA_MODELS and NEBULA_USES") };
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort_by_key(|p| p.file_stem().unwrap().to_ascii_lowercase());
        assert!(files.iter().any(|p| p.extension().unwrap() == "bmd"), "some of the game's models are .bmd (Sunshine Mario, Peach's hands)");
        assert!(files.len() > 1000, "the game has some 1750 models: {}", files.len());
        hit_record::twins_begin();
        let models: Vec<(String, ModelIr)> = files
            .iter()
            .filter_map(|p| Some((p.file_stem()?.to_str()?.to_ascii_lowercase(), hit_record::twins_read(&std::fs::read(p).ok()?)?)))
            .collect();
        models.iter().for_each(|(name, ir)| hit_record::twins_put(name, ir));
        let tables = super::super::census_invariants::shipped().unwrap();
        let (next, lines) = (std::sync::atomic::AtomicUsize::new(0), std::sync::Mutex::new(BTreeMap::<String, Vec<String>>::new()));
        let broken = std::sync::Mutex::new(Vec::<String>::new());
        let glows = std::sync::Mutex::new(Vec::<String>::new());
        let (facts, judged) = (std::sync::Mutex::new(BTreeMap::new()), std::env::var_os("NEBULA_RULES").is_some());
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get().saturating_sub(4).max(1)) {
                scope.spawn(|| while let Some((model, ir)) = models.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let laid = Laid::new(ir).unwrap();
                    let made = match made_of(model, &laid, &tables, &Written::default()) {
                        Ok((made, _)) => made,
                        Err(why) => {
                            lines.lock().unwrap().insert(model.clone(), vec![format!("{model}\tUNREAD {why}")]);
                            continue;
                        }
                    };
                    if judged {
                        let found = super::super::census_invariants::laid_facts(model, &laid, &tables, &Written::default());
                        facts.lock().unwrap().insert(model.clone(), found);
                    }
                    let (vertex, open) = (rt_measure::vertex_means(ir, &laid.meshes), open_edges(&laid));
                    let of = rt_measure::table_surfaces(ir, model);
                    let three = |v: [f32; 3]| v.map(|v| format!("{:.3}", v + 0.0)).join(",");
                    let rows = made.iter().map(|one| {
                        let (i, s) = (one.material as usize, &one.surface);
                        let m = &ir.materials[i];
                        let r = rt_measure::reading_of(ir, model, i, of[i].as_ref(), &rt_measure::as_traced(ir, model, i, m), 0.0, vertex[i]).0;
                        let glow = hit_record::glow_with_rule(model, &m.name, &r).0;
                        broken.lock().unwrap().extend(fault_of(model, m, one, r.class, &tables));
                        let kin = super::super::glow_face::Kin::of(tables.materials.row(one.signature, model, &m.name).and_then(|row| tables.substances.get(&row.substance)).unwrap());
                        if !r.traced_hidden {
                            glows.lock().unwrap().extend(super::super::glow_face::fault(s, kin, r.class, glow[3]).map(|why| format!("{model}/{} {why}", m.name)));
                        }
                        format!(
                            "{model}/{}\t{i}\t{:016x}\t{}\t{:?}\t{:.2}\t{:.3}\t{}\t{}\t{:?}\t{:.2}\t{:.3}\t{:.2}\t{}\t{}\t{}\t{}\t{:.2}\t{}\t{}\t{},{:.1}\t{}\t{:.3}",
                            m.name, one.signature, tables.materials.row(one.signature, model, &m.name).unwrap().substance,
                            r.class, r.metal, r.roughness, r.traced_hidden, r.rule,
                            s.transport, s.metalness, s.roughness, s.coat, u8::from(one.maps[0].is_some()), three(s.art.gain),
                            if s.metalness > 0.0 && !s.f0_from_art { format!("F0={}", three(s.f0)) } else { three(s.art.base) },
                            three(s.through), s.thin_spread, s.cover, three(s.emission), three([glow[0], glow[1], glow[2]]), glow[3], u8::from(s.two_sided), open[i]
                        )
                    });
                    let rows = rows.collect();
                    lines.lock().unwrap().insert(model.clone(), rows);
                });
            }
        });
        hit_record::twins_clear();
        let head = "use\tindex\tsignature\tsubstance\tclass\thit_metal\thit_rough\thidden\trule\ttransport\tmetal\trough\tcoat\tmap\tgain\tbase\tthrough\tspread\tcover\temission\tglow\ttwo_sided\topen_edges\n";
        let lines = lines.into_inner().unwrap();
        if judged {
            let corpus = super::super::census_invariants::Corpus { surfaces: facts.into_inner().unwrap().into_values().flatten().collect(), ..Default::default() };
            let verdicts = super::super::census_invariants::judge(&corpus, &tables, &[]);
            let broken: Vec<String> = verdicts.iter().take(11).flat_map(|v| v.failures.iter().map(move |f| format!("{}\t{f}", v.id))).collect();
            let mut rules = out.clone();
            rules.push(".rules");
            std::fs::write(rules, broken.join("\n") + "\n").unwrap();
        }
        std::fs::write(out, format!("{head}{}\n", lines.values().flatten().cloned().collect::<Vec<_>>().join("\n"))).unwrap();
        let broken = broken.into_inner().unwrap();
        assert!(broken.is_empty(), "{} uses are ground read as metal:\n{}", broken.len(), broken.join("\n"));
        let glows = glows.into_inner().unwrap();
        assert!(glows.is_empty(), "{} uses glow by two numbers (glow_face.rs):\n{}", glows.len(), glows.join("\n"));
        let unread: Vec<&String> = lines.values().flatten().filter(|l| l.contains("\tUNREAD ")).collect();
        assert!(unread.is_empty(), "a model the tables do not know, or a picture lost: {unread:?}");
    }

    const HEAD_ROW: &str = "stage\trow\ttoward\tradius\tlight\tof\tturn\texposure\tsky\tnote\n";

    /// Three surfaces of two signatures, two stages and one sky of eight texels a side with four stars: every section
    /// has a row, and nothing in it needs a disc.
    fn small() -> (Pack, Vec<SkyStream>) {
        let stages = celestial::parse(&format!(
            "{HEAD_ROW}OrbitGalaxy\tstage\t\t\t\torbit\t30 0 0\t60 120\t80\nOrbitGalaxy\tsun\tmesh\t1\t314 300 280\torbit/Sun\nOrbitGalaxy\tplanet-shine\t0 -1 0\t60\t20 20 30\nOrbitGalaxy\tphase\t\t\t1 0.5 0.25\t1\t\t30 60\t0.5\nRoomGalaxy\tinterior\t\t\t\t\t\t40 90\nRoomGalaxy\tportal\t1 0 0\t20\t90 100 120\n"
        ))
        .unwrap();
        let seen = celestial::Seen { toward: [0.0, 0.0, -1.0], radius: 9.0, mean: [0.1; 3], material: 3 };
        let bodies = SkyBodies::from([(Painted { model: "orbit".into(), material: "Sun".into() }, seen)]);
        let part = |n: usize, by: usize| (n % by) as f64 / by as f64;
        let mut sky = Sky { side: 8, light: (0..384).map(|n| [part(n, 7) as f32, 3.0 * part(n, 5) as f32, 0.25]).collect(), own: (0..384).map(|n| n % 3 == 0).collect(), stars: Vec::new() };
        let mut random = Random(11);
        sky.stars = (0..4).map(|n| Star { toward: random.direction(), light: [1e-4 * f64::from(n + 1), 2e-4, 3e-4] }).collect();

        let mut pack = Pack { maps: vec![[1, 0], [1, 2], [0xFFFF_FFFF_FFFF_FFFF, 7]], ..Pack::default() };
        let rock = materials_table::Surface { art: ArtColour { base: [0.1, 0.0, -0.2], ..ArtColour::even([0.4, 0.3, 0.2]) }, texture: [texture_slot(2, 1, [1, 2]), NO_TEXTURE, NO_TEXTURE, NO_TEXTURE], ..Default::default() };
        let lamp = materials_table::Surface { art: ArtColour { gain: [2.0, 1.0, 0.5], vertex_on_map: true, ..ArtColour::MAP }, emission: [3000.0, 900.0, 40.0], texture: [0, NO_TEXTURE, NO_TEXTURE, 0], ..Default::default() };
        pack.keys = vec![Key { signature: 0x11, first: 0, count: 2 }, Key { signature: 0xF000_0000_0000_0001, first: 2, count: 1 }];
        pack.records = [materials_table::Surface { roughness: 0.2, ..rock }, rock, lamp].iter().map(SurfaceRecord::pack).collect();
        pack.uses = vec![Use { model: 5, material: 0, record: 1 }, Use { model: 5, material: 1, record: 2 }, Use { model: 9, material: 0, record: 0 }];
        let levels = sky.levels();
        for (s, sky) in stages.iter().zip([Some(levels.as_slice()), None]) {
            let record = celestial::record(s, sky.map(|_| 0), &bodies).unwrap();
            pack.stages.push(StageRow { name: s.name.clone(), sky: stage_sky(s, sky, &record), celestial: Box::new(record) });
        }
        let stream = pack.add_sky("orbit", &levels);
        (pack, vec![stream])
    }

    /// The bytes as pairs of words, a run of one pair as `pair*count`.
    fn words(bytes: &[u8]) -> String {
        let mut runs: Vec<([u32; 2], usize)> = Vec::new();
        for w in bytes.chunks_exact(8).map(|w| [word(w, 0), word(w, 4)]) {
            match runs.last_mut().filter(|l| l.0 == w) {
                Some(l) => l.1 += 1,
                None => runs.push((w, 1)),
            }
        }
        let text: Vec<String> = runs.iter().map(|&([a, b], n)| if n > 1 { format!("{a:08x}{b:08x}*{n}") } else { format!("{a:08x}{b:08x}") }).collect();
        text.chunks(6).map(|r| r.join(" ")).collect::<Vec<_>>().join("\n")
    }

    const GOLDEN: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../runtime/src/render/pbr/pbr_pak_golden.txt");

    fn golden() -> String {
        let (pack, streams) = small();
        format!(
            "# A small NPBR section as the importer writes it (pbr_pack.rs) and the renderer reads it (pbr_pak.h), as pairs of words;\n# `*n` after a pair is n of it. Then, after the line `sky`, its one sky's texels.\n{}\nsky\n{}\n",
            words(&pack.to_bytes()),
            words(&streams[0].bytes)
        )
    }

    #[test]
    fn the_section_is_the_golden_file_s() {
        assert_eq!(golden(), include_str!("../../../../runtime/src/render/pbr/pbr_pak_golden.txt").replace('\r', ""));
    }

    /// Writes pbr_pak_golden.txt anew after the section is changed on purpose.
    #[test]
    #[ignore = "writes pbr_pak_golden.txt"]
    fn write_the_golden_section() {
        std::fs::write(GOLDEN, golden()).unwrap();
    }

    #[test]
    fn what_is_read_is_written_again_to_the_same_bytes() {
        let (pack, streams) = small();
        let bytes = pack.to_bytes();
        assert_eq!((bytes.len() % 16, bytes.clone()), (0, small().0.to_bytes()), "made twice, one form");
        let read = Pack::read(&bytes).unwrap();
        assert_eq!(read, pack);
        assert_eq!(read.to_bytes(), bytes);
        assert_eq!((read.skies[0].bytes, read.skies[0].sum), (streams[0].bytes.len() as u64, sum(&streams[0].bytes)));
        // 8, 4, 2 and 1 texels a side; the last is six texels and padding.
        assert_eq!(read.mips.iter().map(|m| (m.at, m.side, m.bytes)).collect::<Vec<_>>(), [(0, 8, 1536), (1536, 4, 384), (1920, 2, 96), (2016, 1, 24)]);
        assert_eq!(read.stages[0].sky.sun, 0);
        assert_eq!(read.stages[1].sky.sun, u32::MAX, "a room has none");
        assert_eq!(read.stages[1].sky.zenith, [0.0; 3]);
        let empty = Pack::default();
        assert_eq!(Pack::read(&empty.to_bytes()).unwrap(), empty);
    }

    /// Changes words of the section, puts its sum right again, and gives what the reader says.
    fn after(plant: &dyn Fn(&mut Vec<u8>)) -> String {
        let mut bytes = small().0.to_bytes();
        plant(&mut bytes);
        if bytes.len() >= HEADER {
            let right = sum(&bytes[HEADER..]).to_le_bytes();
            bytes[24..32].copy_from_slice(&right);
        }
        Pack::read(&bytes).expect_err("a planted fault is refused").to_string()
    }

    #[test]
    fn a_damaged_section_is_refused() {
        let put = |at: usize, v: u32| move |b: &mut Vec<u8>| b[at..at + 4].copy_from_slice(&v.to_le_bytes());
        let whole = small().0.to_bytes();
        // Cut anywhere, it is refused and never read past its end.
        for n in (0..whole.len()).step_by(977).chain([0, 3, 4, 63, 64, HEAD - 1, HEAD, whole.len() - 16, whole.len() - 1]) {
            assert!(Pack::read(&whole[..n]).is_err(), "cut at {n}");
        }
        // One bit anywhere: its sum says so.
        for n in (0..whole.len()).step_by(1009) {
            let mut bad = whole.clone();
            bad[n] ^= 0x10;
            assert!(Pack::read(&bad).is_err(), "a bit of byte {n}");
        }
        // Faults that bring their own right sum.
        assert!(after(&put(0, 0)).contains("not a section"));
        assert!(after(&put(4, 2)).contains("version 2"));
        assert!(after(&put(8, 64)).contains("another shape"));
        assert!(after(&put(12, 10)).contains("another shape"));
        assert!(after(&put(16, 64)).contains("bytes long"));
        assert!(after(&put(40, 1)).contains("spare word"));
        assert!(after(&|b| b.extend([0; 16])).contains("bytes long"));
        let section = |k: usize| HEADER + k * SECTION;
        let row = |k: usize| long(&whole, section(k) + 16) as usize;
        assert!(after(&put(section(1), 7)).contains("another kind"));
        assert!(after(&put(section(1) + 8, 4)).contains("cannot have"), "a row more than its bytes");
        assert!(after(&|b| {
            put(section(1) + 8, u32::MAX)(b);
            put(section(1) + 12, u32::MAX)(b);
        })
        .contains("cannot have"), "a count that would run over");
        assert!(after(&put(section(2) + 16, 0)).contains("outside its place"));
        assert!(after(&put(row(0) + 8, 1)).contains("no records of its own"));
        assert!(after(&put(row(0) + 4, u32::MAX)).contains("out of its order"));
        assert!(after(&put(row(1) + 44, 3)).contains("a map the table does not hold"));
        assert!(after(&put(row(2) + 12, 3)).contains("not there"));
        assert!(after(&put(row(2), 6)).contains("out of their order"));
        assert!(after(&put(row(3), 9)).contains("maps are out"));
        let celestial = row(4) + NAME;
        assert!(after(&put(celestial, 3f32.to_bits())).contains("no direction"));
        assert!(after(&put(celestial, f32::NAN.to_bits())).contains("no direction"));
        assert!(after(&put(celestial + 48 + 28, celestial::Kind::AuthoredSkySun as u32)).contains("more than one sun"));
        assert!(after(&put(celestial + STAGE_BYTES - 20, 1)).contains("a sky the pak does not hold"));
        assert!(after(&put(celestial + STAGE_BYTES + 44, 1)).contains("not the one it names"));
        assert!(after(&put(celestial + STAGE_BYTES, (-1f32).to_bits())).contains("no light"));
        assert!(after(&put(celestial + STAGE_BYTES + 48, 0)).contains("no bounds"));
        assert!(after(&put(row(4), 0)).contains("no name"));
        let sky = row(5) + NAME;
        assert!(after(&put(sky, 9)).contains("texels a side"));
        assert!(after(&put(sky, 16)).contains("levels are not its own"));
        assert!(after(&put(sky + 4, 2)).contains("unknown form"));
        assert!(after(&put(sky + 48, 5)).contains("by its levels"));
        assert!(after(&put(sky + 28, 9)).contains("stars"));
        assert!(after(&put(row(6) + 8, 4)).contains("out of its place"));
        assert!(after(&put(row(7) + 4, 5)).contains("cell of stars"));
        assert!(after(&put(row(8), 5f32.to_bits())).contains("no direction"));
    }

    #[test]
    fn an_areas_tint_stays_among_the_skys_own_colours() {
        let (pack, _) = small();
        for s in &pack.stages {
            assert!((0..3).all(|k| s.sky.air_low[k] > 0.0 && s.sky.air_low[k] <= 1.0 && s.sky.air_high[k] >= 1.0 && s.sky.air_high[k] <= 4.0), "{:?}", s.sky);
        }
        // The room's bluish window: its air may go to blue further than to red.
        let room = &pack.stages[1].sky;
        assert!(room.air_high[2] > room.air_high[0] && room.air_low[0] < room.air_low[2]);
    }
}
