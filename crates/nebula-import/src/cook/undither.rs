// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The game's colour pictures without their dither, for the tracer. (The Original and Enhanced looks draw the disc's own.)
//!
//! The disc's pictures hold 5 or 6 bits a channel (or 4), and were dithered to fit them: a flat floor is a fine checker of
//! two neighbour values, and blocks of 4 by 4 texels stand a step apart. A television did not show it; a large, sharp
//! picture close by does.
//!
//! What marks a dither is not its strength but that it comes again, texel for texel, over a whole surface. The strongest part
//! of every ordered dither is the checker of single texels, and the disc's stand up to five steps high (four colours a block
//! had to do for a lawn). So that part goes first (`checker`), wherever it stands out from the patterns of nearly its period,
//! at any strength: grain, grass or stone hold as much of the ones as of the other. A few pictures were drawn twice as large
//! after they were dithered: theirs is a checker of squares of two, and goes the same way (`checker_of_pairs`).
//!
//! Of what is left, a stored texel says only that the drawn colour lay within a step of it. So the smoothest picture within
//! that step is found (`solve`: the least sum of squares of the differences between neighbours that are one
//! step apart, each texel held to its step), and what lies between it and the stored one is looked at for what it is:
//!
//! * the part that comes again every two or four texels (`comb`) is ordered dither, and is taken away wherever there is one,
//!   whatever faint relief lies under it: the relief, slower than that or without a beat, stays;
//! * the rest is taken away as well where the picture's ground holds nothing over a step (`ground`) and that rest is no
//!   stronger than rounding alone;
//! * neither is, where it has a shape or follows lines (`dither`): wood grain, pebbles, cells, snow and brick keep every texel.
//!
//! The limits were set on all 2616 pictures of the disc that have such a step: ordered dither comes again by 0.2 to 0.97 of
//! its strength, painted grain by 0.05 at the most.
//!
//! Only additions, products, quotients, roots and comparisons of f32 and f64: the same bytes on every machine.

use super::debake_map::Picture;
use super::texture::{self, Format};
use std::collections::HashMap;
use std::sync::{Arc, Mutex};

type C3 = [f32; 3];

#[path = "undither_field.rs"]
mod field;
use field::Field;

/// Pairs of neighbours this many steps apart or nearer are one surface; past the second they have an edge between them.
const PAIR: [f32; 2] = [1.25, 2.0];
/// How far, in texels, a texel's colour is settled with its neighbours'.
const REACH: f32 = 8.0;
const ROUNDS: usize = 40;
const OVER: f32 = 1.8;
/// `ground`: a texel about it this many steps off is detail, one past `OTHER` is of another part of the picture; and the
/// shares of detail over which ground stops being ground.
const DETAIL: f32 = 2.1;
const OTHER: f32 = 5.0;
const DETAIL_SHARE: [f32; 2] = [0.05, 0.15];
/// A drawing: how much of what is taken away one small filter leaves, and how much of that runs one way and not across.
const SHAPE: [f32; 2] = [0.34, 0.46];
const LINE: [f32; 2] = [0.15, 0.28];
/// A dither: how much of it comes again two or four texels on.
const AGAIN: [f32; 2] = [0.08, 0.2];
/// The checker of single texels: how many times its strength (squared) is that of the patterns beside it, and its height in
/// steps, the three channels together.
const STANDS_OUT: [f32; 2] = [8.0, 14.0];
const HEIGHT: [f32; 2] = [0.12, 0.2];
/// How much of all that turns from texel to texel is the checker: 0.15 and more in the disc's, 0.04 at the most by chance
/// in a grain.
const PART: [f32; 2] = [0.04, 0.08];
/// From one texel to the next, in steps, the picture under a checker: a surface, or an edge of the drawing.
const SLOPE: [f32; 2] = [1.5, 3.0];
/// How high the checker stands over all texels, against over the plain ones alone. A dither was laid over the finished
/// picture and runs on across its edges (0.7 to 1.2 on the disc); what small drawn tiles leak beside their edges does not
/// (0.13 to 0.53).
const RUNS_ON: [f32; 2] = [0.55, 0.7];
/// Rounding alone, by its strength (steps, squared, the three channels together): beside an ordered dither, and without one.
const REST: [f32; 2] = [0.07, 0.12];
const FAINT: [f32; 2] = [0.25, 0.33];
/// A level of fewer texels a way is left as it is.
const LEAST: usize = 8;
/// A picture is made where more than this share of its texels moves by `MOVED` or more.
const WORTH: f64 = 0.01;
const MOVED: u8 = 2;

/// What one step of a format is, a channel, in 255ths; and how far from a stored texel the drawn colour may have lain, in
/// steps: a CMPR texel is a mix of two rounded colours, the others the nearest value (half a step, and a byte's own rounding
/// of it). Eight bits a channel round nothing off, but a few such pictures were dithered before they were stored: a step of
/// five bits for them, and no bound. None: a palette's.
fn step_of(format: Format) -> Option<(C3, f32)> {
    const FIVE: f32 = 255.0 / 31.0;
    const SIX: f32 = 255.0 / 63.0;
    match format {
        Format::Cmpr => Some(([FIVE, SIX, FIVE], 1.0)),
        Format::Rgb565 => Some(([FIVE, SIX, FIVE], 0.625)),
        Format::Rgb5a3 => Some(([FIVE; 3], 0.625)),
        Format::I4 | Format::Ia4 => Some(([17.0; 3], 0.5)),
        Format::I8 | Format::Ia8 | Format::Rgba8 => Some(([FIVE; 3], 0.0)),
        _ => None,
    }
}

/// 1 at `limits[0]` and under, 0 at `limits[1]` and over.
fn under(v: f32, limits: [f32; 2]) -> f32 {
    ((limits[1] - v) / (limits[1] - limits[0])).clamp(0.0, 1.0)
}

/// A level's texels without their dither, their alpha as it was (a picture of brightness alone has it for its alpha too, and
/// keeps the two one); None where it is too small to have any.
fn level(texels: &[[u8; 4]], size: [usize; 2], again: [bool; 2], step: C3, bound: f32) -> Option<Vec<[u8; 4]>> {
    let field = Field::new(size, again);
    if size.iter().any(|&n| n < LEAST || n % 4 != 0) || texels.len() != field.len() {
        return None;
    }
    let d = [0, 1, 2].map(|k: usize| texels.iter().map(|t| f32::from(t[k]) / step[k]).collect());
    let byte = |v: f32| v.round().clamp(0.0, 255.0) as u8;
    let bright = texels.iter().all(|t| t[..3] == [t[3]; 3]);
    let u = field.clean(d, bound);
    let own = |(i, t): (usize, &[u8; 4])| {
        let c = [0, 1, 2].map(|k: usize| byte(u[k][i] * step[k]));
        [c[0], c[1], c[2], if bright { c[0] } else { t[3] }]
    };
    Some(texels.iter().enumerate().map(own).collect())
}

/// A picture of the game's without its dither.
pub struct Clean {
    /// Its record, for the store of made pictures, and that record's image id.
    pub record: Vec<u8>,
    pub hash: u64,
    /// Its first level.
    pub picture: Picture,
}

/// A cooked record's picture without its dither, each of its levels for itself; None where it has none worth a picture
/// (WORTH). `wrap`: as the texture is drawn (0 clamp, 1 repeat, 2 mirror).
fn clean(record: &[u8], wrap: [u8; 2]) -> Option<Clean> {
    let format = Format::from_code(u32::from(*record.get(texture::FORMAT_AT)?))?;
    let (step, bound) = step_of(format)?;
    let again = wrap.map(|w| w == 1);
    // Some twenty numbers a texel, and its levels a few times.
    let texels = [16, 20].map(|at| record.get(at..at + 4).map_or(0, |b| u64::from(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))));
    let _work = super::memory::borrow(texels[0].saturating_mul(texels[1]).saturating_mul(120));
    let mut levels = texture::record_levels(record)?;
    // A picture of brightness alone is its own alpha. The cook's filter (texture.rs remove_texel_checker) cleans the colour alone: the
    // checker left in the alpha came back into the colour, which a BC7 block holds on one line with it.
    if matches!(format, Format::I4 | Format::I8) {
        levels.iter_mut().flat_map(|l| &mut l.2).for_each(|t| t[3] = t[0]);
    }
    let first = levels.first()?;
    let own = level(&first.2, [first.0 as usize, first.1 as usize], again, step, bound)?;
    let seen = first.2.iter().filter(|t| t[3] > 0).count();
    let moved = own.iter().zip(&first.2).filter(|(a, b)| a[3] > 0 && (0..3).any(|k| a[k].abs_diff(b[k]) >= MOVED)).count();
    if moved as f64 <= WORTH * seen as f64 {
        return None;
    }
    levels[0].2 = own;
    for (w, h, texels) in &mut levels[1..] {
        if let Some(own) = level(texels, [*w as usize, *h as usize], again, step, bound) {
            *texels = own;
        }
    }
    let record = texture::again_record(record, &levels.iter().map(|l| l.2.clone()).collect::<Vec<_>>()).ok()?;
    let (w, h, texels) = levels.swap_remove(0);
    let hash = u64::from_le_bytes(record[texture::IMAGE_ID_AT..][..8].try_into().ok()?);
    Some(Clean { record, hash, picture: Picture::new(w as usize, h as usize, texels) })
}

/// The pictures asked for last, KNOWN_BYTES of them: the disc's models that share one lie near one another, so nearly all
/// are made once. One that was let go is made again, the same.
#[derive(Default)]
struct Known {
    made: HashMap<Key, Entry>,
    bytes: usize,
    asked: u64,
}

/// A record's hash, and which ways the picture is repeated.
type Key = (u64, [bool; 2]);

/// When it was asked for last, its bytes, and the picture: None where it has no dither.
type Entry = (u64, usize, Option<Arc<Clean>>);

const KNOWN_BYTES: usize = 16 << 20;

impl Known {
    fn get(&mut self, key: &Key) -> Option<Option<Arc<Clean>>> {
        self.asked += 1;
        let entry = self.made.get_mut(key)?;
        entry.0 = self.asked;
        Some(entry.2.clone())
    }

    fn put(&mut self, key: Key, made: Option<Arc<Clean>>) {
        let held = made.as_ref().map_or(0, |c| c.record.capacity() + c.picture.texels.capacity() * 4);
        let bytes = held + std::mem::size_of::<(Key, Entry)>();
        self.bytes += bytes;
        self.bytes -= self.made.insert(key, (self.asked, bytes, made)).map_or(0, |was| was.1);
        while self.bytes > KNOWN_BYTES {
            let Some(oldest) = self.made.iter().min_by_key(|(_, entry)| entry.0).map(|(key, _)| *key) else { break };
            self.bytes -= self.made.remove(&oldest).map_or(0, |entry| entry.1);
        }
    }
}

static KNOWN: Mutex<Option<Known>> = Mutex::new(None);

fn known() -> std::sync::MutexGuard<'static, Option<Known>> {
    KNOWN.lock().unwrap_or_else(std::sync::PoisonError::into_inner)
}

/// Lets the pictures go: the models are read.
pub fn forget() {
    *known() = None;
}

/// `clean`, worked out once for all the models that carry the picture.
pub fn of(record: &[u8], wrap: [u8; 2]) -> Option<Arc<Clean>> {
    let key = (texture::xxh64(record), wrap.map(|w| w == 1));
    if let Some(found) = known().get_or_insert_with(Known::default).get(&key) {
        return found;
    }
    // Not under the lock: two threads may both work it out, and get the same.
    let made = clean(record, wrap).map(Arc::new);
    known().get_or_insert_with(Known::default).put(key, made.clone());
    made
}

#[cfg(test)]
#[path = "undither_tests.rs"]
mod tests;
