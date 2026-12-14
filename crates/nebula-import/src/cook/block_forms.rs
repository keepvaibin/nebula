//! The disc's CMPR blocks in the forms GPUs sample (nebula_cooked_texture.h NEBULA_TEXTURE_BC1, NEBULA_TEXTURE_ASTC4).
//!
//! A CMPR block is BC1's layout with the console's own mixes: two RGB565 colours c0, c1 and sixteen 2-bit indices; with
//! c0 > c1 the third and fourth colours are (5 c0 + 3 c1) / 8 and (3 c0 + 5 c1) / 8 rounded down, else the third is
//! (c0 + c1) / 2 rounded down (the fourth, transparent, never appears: the cook takes opaque blocks only). A BC1 GPU mixes
//! at 2/3 and 1/3 instead, and an ASTC GPU at the weights its block names. Each block is written once in one form,
//! fitted so that what the GPU shows is the console's colours as closely as that form holds them:
//!
//! - BC1: endpoints refit per channel (within 4 steps of the console's, 565 still) so the four colours BC1 makes from them
//!   come nearest the console's four. A block whose texels take two colours or fewer is exact.
//! - ASTC 4x4: one partition, LDR RGB direct endpoints at 8 bits, a 4x4 grid of weights at 3, 4, 6, 8 or 12 levels: the
//!   weights of the colours the block's texels take and the endpoints (within 6 of the console's colours) fitted
//!   together. A block of two colours or fewer is exact; the others come within a 255th or two (the console's 3/8 is no
//!   ASTC weight).
//!
//! - BC7 (computers): the decoded texels encoded afresh (see `to_bc7` below), the console's levels and the cook's own
//!   alike, so no level is held in RGB565.
//!
//! Which form a store holds is the device's that cooks it (`device_form`): ASTC on phones and tablets, BC7 elsewhere.
//! BC1 stays for a store cooked to it on purpose (tests, a device without BC7). `bc1_texels`, `astc_texels` and
//! `bc7_texels` decode a block as the GPU does, in 8-bit values (the run time's expand_record_level decodes the same way
//! for a GPU that samples none of the forms).

use std::cell::RefCell;
use std::collections::HashMap;

/// A record's block form (nebula_cooked_texture.h layouts).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BlockForm {
    Bc1,
    Astc,
    Bc7,
}

/// The block form of a store this build cooks: what its device's GPU samples.
pub const fn device_form() -> BlockForm {
    if cfg!(any(target_os = "android", target_os = "ios")) {
        BlockForm::Astc
    } else {
        BlockForm::Bc7
    }
}

pub const BC1_BLOCK: usize = 8;
pub const ASTC_BLOCK: usize = 16;

fn widen(code: u32, bits: u32) -> u32 {
    if bits == 5 {
        (code << 3) | (code >> 2)
    } else {
        (code << 2) | (code >> 4)
    }
}

/// What a source block's mixes are: the console's CMPR (5/8 + 3/8, the mean, rounded down) or BC1's (thirds rounded to
/// nearest, the mean rounded down: the cook's own blocks of levels it made, texture.rs encode_blocks).
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Source {
    Cmpr,
    Bc1,
}

/// A source block's parts: its endpoint codes per channel (5, 6, 5 bits), whether it has four colours, its indices.
struct Console {
    codes: [[u32; 2]; 3],
    four: bool,
    indices: u32,
}

const CHANNEL_BITS: [u32; 3] = [5, 6, 5];

fn console(block: &[u8]) -> Console {
    let c0 = u16::from_le_bytes([block[0], block[1]]) as u32;
    let c1 = u16::from_le_bytes([block[2], block[3]]) as u32;
    let split = |c: u32| [c >> 11, (c >> 5) & 63, c & 31];
    let (a, b) = (split(c0), split(c1));
    Console {
        codes: [[a[0], b[0]], [a[1], b[1]], [a[2], b[2]]],
        four: c0 > c1,
        indices: u32::from_le_bytes([block[4], block[5], block[6], block[7]]),
    }
}

/// A source block's four values of one channel (8-bit), from its endpoint codes.
fn targets(source: Source, codes: [u32; 2], bits: u32, four: bool) -> [u32; 4] {
    let (a, b) = (widen(codes[0], bits), widen(codes[1], bits));
    match (source, four) {
        (Source::Cmpr, true) => [a, b, (5 * a + 3 * b) >> 3, (3 * a + 5 * b) >> 3],
        (Source::Bc1, true) => bc1_values([a, b], true),
        (_, false) => {
            let half = (a + b) / 2;
            [a, b, half, half]
        }
    }
}

/// Which of the four colours a block's texels take (bit k: index k).
fn used(indices: u32) -> u32 {
    (0..16).fold(0, |m, i| m | 1 << ((indices >> (2 * i)) & 3))
}

/// An error and its tie-break: the largest over the used colours, then their sum.
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug)]
struct Error {
    most: u32,
    sum: u32,
}

impl Error {
    const NONE: Error = Error { most: 0, sum: 0 };
    fn add(self, e: u32) -> Error {
        Error { most: self.most.max(e), sum: self.sum + e }
    }
    fn join(self, other: Error) -> Error {
        Error { most: self.most.max(other.most), sum: self.sum + other.sum }
    }
}

// ---- BC1

/// One channel of a BC1 block decoded as the GPU mixes (8-bit, the thirds rounded to nearest): index 0 and 1 the
/// endpoints, 2 and 3 their mixes (four colours) or 2 their mean (three).
fn bc1_values(e: [u32; 2], four: bool) -> [u32; 4] {
    let (a, b) = (e[0], e[1]);
    if four {
        [a, b, (2 * a + b + 1) / 3, (a + 2 * b + 1) / 3]
    } else {
        [a, b, (a + b) / 2, 0]
    }
}

/// The BC1 index each console index takes (an unused one's is 0): the used colour nearest index 0 at BC1's index 0,
/// the farthest at 1, each one between at either of BC1's places nearest its own; one list per choice.
fn bc1_maps(four: bool, mask: u32) -> Vec<[u32; 4]> {
    let place = places(Source::Cmpr, four);
    let used: Vec<usize> = (0..4).filter(|&k| mask & (1 << k) != 0).collect();
    let lo = used.iter().map(|&k| place[k]).min().unwrap_or(0);
    let hi = used.iter().map(|&k| place[k]).max().unwrap_or(0);
    // BC1's indices by place (four colours: 0, 2, 3, 1 at 0, 8, 16, 24; three: 0, 2, 1 at 0, 12, 24).
    let ladder: &[(u32, u32)] = if four { &[(0, 0), (8, 2), (16, 3), (24, 1)] } else { &[(0, 0), (12, 2), (24, 1)] };
    let choices: Vec<Vec<u32>> = (0..4)
        .map(|k| {
            if mask & (1 << k) == 0 || hi == lo || place[k] == lo {
                vec![0]
            } else if place[k] == hi {
                vec![1]
            } else {
                let ideal = 24 * (place[k] - lo);
                let span = hi - lo;
                let above = ladder.iter().position(|&(v, _)| v * span >= ideal).unwrap_or(ladder.len() - 1);
                let mut c = vec![ladder[above].1];
                if above > 0 && ladder[above].0 * span != ideal {
                    c.push(ladder[above - 1].1);
                }
                c
            }
        })
        .collect();
    // The console's own order first (what a BC1 GPU showed of the console's block), then the others.
    let own = [0, 1, 2, if four { 3 } else { 0 }];
    let mut out = vec![std::array::from_fn(|k| if mask & (1 << k) != 0 { own[k] } else { 0 })];
    for &m0 in &choices[0] {
        for &m1 in &choices[1] {
            for &m2 in &choices[2] {
                for &m3 in &choices[3] {
                    if !out.contains(&[m0, m1, m2, m3]) {
                        out.push([m0, m1, m2, m3]);
                    }
                }
            }
        }
    }
    out
}

/// The nearest code of `bits` bits to an 8-bit value.
fn nearest_code(v: u32, bits: u32) -> u32 {
    let top = (1u32 << bits) - 1;
    (0..=top).min_by_key(|&c| widen(c, bits).abs_diff(v)).unwrap()
}

/// One channel's BC1 endpoint codes for a CMPR channel and a map of its indices: the codes within 4 steps of those
/// nearest the console's colours at BC1's indices 0 and 1 whose BC1 values (exact thirds, the mean rounded down as
/// bc1_texels, in thirds of a 255th) come nearest the console's at the used indices.
fn bc1_channel(codes: [u32; 2], bits: u32, four: bool, mask: u32, map: [u32; 4]) -> ([u32; 2], Error) {
    let t = targets(Source::Cmpr, codes, bits, four);
    // An endpoint no used colour takes stays near the console's own.
    let centre = |m: u32| (0..4).find(|&k| mask & (1 << k) != 0 && map[k] == m).map_or(codes[m as usize], |k| nearest_code(t[k], bits));
    let centre = [centre(0), centre(1)];
    let top = (1u32 << bits) - 1;
    let range = |c: u32| c.saturating_sub(4)..=(c + 4).min(top);
    let mut best = (centre, Error { most: u32::MAX, sum: u32::MAX });
    for p in range(centre[0]) {
        for q in range(centre[1]) {
            let (a, b) = (widen(p, bits), widen(q, bits));
            let three = if four { [3 * a, 3 * b, 2 * a + b, a + 2 * b] } else { [3 * a, 3 * b, 3 * ((a + b) / 2), 0] };
            let mut error = Error::NONE;
            for k in 0..4 {
                if mask & (1 << k) != 0 {
                    error = error.add(three[map[k] as usize].abs_diff(3 * t[k]));
                }
            }
            if error < best.1 {
                best = ([p, q], error);
            }
        }
    }
    best
}

thread_local! {
    static BC1_FITS: RefCell<HashMap<(u32, u32, u32, bool, u32, [u32; 4]), ([u32; 2], Error)>> = RefCell::new(HashMap::new());
    static ASTC_FITS: RefCell<HashMap<(Source, u32, u32, u32, bool, u32, Config), ([u32; 2], Error)>> = RefCell::new(HashMap::new());
}

/// A CMPR block as a BC1 block (8 bytes).
pub fn to_bc1(block: &[u8]) -> [u8; BC1_BLOCK] {
    let c = console(block);
    let mask = used(c.indices);
    let mut best: Option<([u32; 4], [[u32; 2]; 3], Error)> = None;
    for map in bc1_maps(c.four, mask) {
        let mut e = [[0u32; 2]; 3];
        let mut error = Error::NONE;
        for ch in 0..3 {
            let key = (c.codes[ch][0], c.codes[ch][1], CHANNEL_BITS[ch], c.four, mask, map);
            let (pair, channel_error) =
                BC1_FITS.with(|fits| *fits.borrow_mut().entry(key).or_insert_with(|| bc1_channel(c.codes[ch], CHANNEL_BITS[ch], c.four, mask, map)));
            e[ch] = pair;
            error = error.join(channel_error);
        }
        if best.as_ref().map_or(true, |b| error < b.2) {
            best = Some((map, e, error));
        }
    }
    let (map, e, _) = best.unwrap();
    let pack = |k: usize| (e[0][k] << 11 | e[1][k] << 5 | e[2][k]) as u16;
    let indices = (0..16).fold(0u32, |acc, i| acc | map[((c.indices >> (2 * i)) & 3) as usize] << (2 * i));
    let (mut c0, mut c1, mut indices) = (pack(0), pack(1), indices);
    // BC1 has four colours when c0 > c1: the endpoints swap (with them the indices 0 and 1, 2 and 3) when the order is
    // the other's; equal endpoints make every colour the same, index 0.
    if c.four {
        if c0 < c1 {
            std::mem::swap(&mut c0, &mut c1);
            indices ^= 0x5555_5555;
        } else if c0 == c1 {
            indices = 0;
        }
    } else if c0 > c1 {
        std::mem::swap(&mut c0, &mut c1);
        // Index 2 (the mean) stays; 0 and 1 swap.
        indices ^= !(indices >> 1) & 0x5555_5555;
    }
    let mut out = [0u8; BC1_BLOCK];
    out[0..2].copy_from_slice(&c0.to_le_bytes());
    out[2..4].copy_from_slice(&c1.to_le_bytes());
    out[4..8].copy_from_slice(&indices.to_le_bytes());
    out
}

/// A BC1 block's texels as a BC1 GPU shows them (row by row; a three-colour block's index 3 transparent black).
pub fn bc1_texels(block: &[u8]) -> [[u8; 4]; 16] {
    let c0 = u16::from_le_bytes([block[0], block[1]]) as u32;
    let c1 = u16::from_le_bytes([block[2], block[3]]) as u32;
    let indices = u32::from_le_bytes([block[4], block[5], block[6], block[7]]);
    let four = c0 > c1;
    let split = |c: u32| [widen(c >> 11, 5), widen((c >> 5) & 63, 6), widen(c & 31, 5)];
    let (a, b) = (split(c0), split(c1));
    let mut entries = [[0u8; 4]; 4];
    for ch in 0..3 {
        let v = bc1_values([a[ch], b[ch]], four);
        for k in 0..4 {
            entries[k][ch] = v[k] as u8;
        }
    }
    for (k, entry) in entries.iter_mut().enumerate() {
        entry[3] = if four || k != 3 { 255 } else { 0 };
    }
    std::array::from_fn(|i| entries[((indices >> (2 * i)) & 3) as usize])
}

// ---- ASTC

/// A weight range: its block mode bits (a 4x4 grid, one plane), its trits (1 or 0) and plain bits per weight, and its
/// weights' values (0 to 64) by their code.
struct Range {
    mode: u32,
    trits: bool,
    bits: u32,
    values: &'static [u32],
}

const RANGE_3: Range = Range { mode: 0x051, trits: true, bits: 0, values: &[0, 32, 64] };
const RANGE_4: Range = Range { mode: 0x042, trits: false, bits: 2, values: &[0, 21, 43, 64] };
const RANGE_6: Range = Range { mode: 0x043, trits: true, bits: 1, values: &[0, 64, 12, 52, 25, 39] };
const RANGE_8: Range = Range { mode: 0x053, trits: false, bits: 3, values: &[0, 9, 18, 27, 37, 46, 55, 64] };
const RANGE_12: Range = Range { mode: 0x251, trits: true, bits: 2, values: &[0, 64, 17, 47, 5, 59, 23, 41, 11, 53, 28, 36] };
const RANGES: [&Range; 5] = [&RANGE_3, &RANGE_4, &RANGE_6, &RANGE_8, &RANGE_12];

/// A fit's weights for the console's indices 0 to 3 (values 0 to 64; an unused index's is 0), and its range.
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
struct Config {
    range: usize,
    weights: [u32; 4],
}

/// Where a source block's colours lie between its endpoints, in 24ths: index 0 at 0, 1 at 24, the mixes at 9 and 15
/// (CMPR's eighths) or 8 and 16 (BC1's thirds), or the mean at 12.
fn places(source: Source, four: bool) -> [u32; 4] {
    match (source, four) {
        (Source::Cmpr, true) => [0, 24, 9, 15],
        (Source::Bc1, true) => [0, 24, 8, 16],
        (_, false) => [0, 24, 12, 12],
    }
}

/// The weights tried for a block's used colours: in each range, the used colour nearest index 0 at weight 0, the farthest
/// at 64, each one between at either of the range's two values nearest its place.
fn configs(source: Source, four: bool, mask: u32) -> Vec<Config> {
    let place = places(source, four);
    let used: Vec<usize> = (0..4).filter(|&k| mask & (1 << k) != 0).collect();
    let lo = used.iter().map(|&k| place[k]).min().unwrap_or(0);
    let hi = used.iter().map(|&k| place[k]).max().unwrap_or(0);
    // The weights the run time gave the console's block at upload before (25 and 39 of 64, or 32) first, then the others.
    let own = if four { Config { range: 2, weights: [0, 64, 25, 39] } } else { Config { range: 0, weights: [0, 64, 32, 32] } };
    let mut out = vec![Config { range: own.range, weights: std::array::from_fn(|k| if mask & (1 << k) != 0 { own.weights[k] } else { 0 }) }];
    for (r, range) in RANGES.iter().enumerate() {
        let mut values: Vec<u32> = range.values.to_vec();
        values.sort_unstable();
        // Each used index's candidate weights.
        let choices: Vec<Vec<u32>> = (0..4)
            .map(|k| {
                if mask & (1 << k) == 0 {
                    vec![0]
                } else if hi == lo || place[k] == lo {
                    vec![0]
                } else if place[k] == hi {
                    vec![64]
                } else {
                    // 64 (place - lo) / (hi - lo), between the two values around it.
                    let ideal = 64 * (place[k] - lo);
                    let span = hi - lo;
                    let above = values.iter().position(|&v| v * span >= ideal).unwrap_or(values.len() - 1);
                    let mut c = vec![values[above]];
                    if above > 0 && values[above] * span != ideal {
                        c.push(values[above - 1]);
                    }
                    c
                }
            })
            .collect();
        for &w0 in &choices[0] {
            for &w1 in &choices[1] {
                for &w2 in &choices[2] {
                    for &w3 in &choices[3] {
                        let config = Config { range: r, weights: [w0, w1, w2, w3] };
                        if !out.contains(&config) {
                            out.push(config);
                        }
                    }
                }
            }
        }
    }
    out
}

/// One channel of an ASTC LDR interpolation at 16 bits: the endpoints widened (e * 257) and mixed at w / 64.
fn astc_value(e0: u32, e1: u32, w: u32) -> u32 {
    (e0 * 257 * (64 - w) + e1 * 257 * w + 32) >> 6
}

/// One channel's endpoints for a CMPR channel at a config's weights: within 6 of the console's values at the weights 0
/// and 64 (the colours nearest and farthest from index 0), those whose 16-bit mixes come nearest the console's values
/// (widened to 16 bits) at the used indices.
fn astc_channel(source: Source, codes: [u32; 2], bits: u32, four: bool, mask: u32, config: &Config) -> ([u32; 2], Error) {
    let t = targets(source, codes, bits, four);
    // An endpoint no used colour takes stays near the console's own.
    let at = |w: u32, own: u32| (0..4).find(|&k| mask & (1 << k) != 0 && config.weights[k] == w).map_or(own, |k| t[k]);
    let (c0, c1) = (at(0, t[0]), at(64, t[1]));
    let range = |c: u32| c.saturating_sub(6)..=(c + 6).min(255);
    let mut best = ([c0, c1], Error { most: u32::MAX, sum: u32::MAX });
    for e0 in range(c0) {
        for e1 in range(c1) {
            let mut error = Error::NONE;
            for k in 0..4 {
                if mask & (1 << k) != 0 {
                    error = error.add(astc_value(e0, e1, config.weights[k]).abs_diff(t[k] * 257));
                }
            }
            if error < best.1 {
                best = ([e0, e1], error);
            }
        }
    }
    best
}

/// Bits into a 128-bit block, from bit `at` up.
fn put(block: &mut u128, at: u32, value: u128, count: u32) {
    *block |= (value & ((1u128 << count) - 1)) << at;
}

/// The smallest 8-bit code that decodes to five trits (ASTC's trit packing, run backwards).
fn trit_code(t: [u32; 5]) -> u32 {
    static CODES: std::sync::OnceLock<[u8; 243]> = std::sync::OnceLock::new();
    let codes = CODES.get_or_init(|| {
        let mut codes = [0u8; 243];
        let mut seen = [false; 243];
        for code in 0..256u32 {
            let v = decode_trits(code);
            let index = (v[0] + 3 * (v[1] + 3 * (v[2] + 3 * (v[3] + 3 * v[4])))) as usize;
            if !seen[index] {
                seen[index] = true;
                codes[index] = code as u8;
            }
        }
        codes
    });
    codes[(t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])))) as usize] as u32
}

/// The five trits an 8-bit code holds (ASTC's integer sequence encoding).
fn decode_trits(t: u32) -> [u32; 5] {
    let bit = |n: u32| (t >> n) & 1;
    let (c, t4, t3);
    if (t >> 2) & 7 == 7 {
        c = ((t >> 5) & 7) << 2 | (t & 3);
        t4 = 2;
        t3 = 2;
    } else {
        c = t & 31;
        if (t >> 5) & 3 == 3 {
            t4 = 2;
            t3 = bit(7);
        } else {
            t4 = bit(7);
            t3 = (t >> 5) & 3;
        }
    }
    let cb = |n: u32| (c >> n) & 1;
    let (t2, t1, t0);
    if c & 3 == 3 {
        t2 = 2;
        t1 = cb(4);
        t0 = cb(3) << 1 | (cb(2) & !cb(3) & 1);
    } else if (c >> 2) & 3 == 3 {
        t2 = 2;
        t1 = 2;
        t0 = c & 3;
    } else {
        t2 = cb(4);
        t1 = (c >> 2) & 3;
        t0 = cb(1) << 1 | (cb(0) & !cb(1) & 1);
    }
    [t0, t1, t2, t3, t4]
}

/// Where each of a trit group's five values puts its share of the group's code: (first bit, count).
const TRIT_BITS: [(u32, u32); 5] = [(0, 2), (2, 2), (4, 1), (5, 2), (7, 1)];

/// The sixteen weight codes as an integer sequence (at most 64 bits), first value at bit 0.
fn weight_sequence(codes: &[u32; 16], range: &Range) -> (u128, u32) {
    let (mut sequence, mut at) = (0u128, 0u32);
    if !range.trits {
        for &q in codes {
            put(&mut sequence, at, q as u128, range.bits);
            at += range.bits;
        }
        return (sequence, at);
    }
    for first in (0..16).step_by(5) {
        let count = (16 - first).min(5);
        let mut trits = [0u32; 5];
        for k in 0..count {
            trits[k] = codes[first + k] >> range.bits;
        }
        let code = trit_code(trits);
        for k in 0..count {
            put(&mut sequence, at, codes[first + k] as u128, range.bits);
            at += range.bits;
            let (from, bits) = TRIT_BITS[k];
            put(&mut sequence, at, (code >> from) as u128, bits);
            at += bits;
        }
    }
    (sequence, at)
}

/// A CMPR or BC1 block as an ASTC 4x4 block (16 bytes).
pub fn to_astc(block: &[u8], source: Source) -> [u8; ASTC_BLOCK] {
    let c = console(block);
    let mask = used(c.indices);
    let configs = configs(source, c.four, mask);
    let mut best: Option<(usize, [[u32; 2]; 3], Error)> = None;
    for (n, config) in configs.iter().enumerate() {
        let mut e = [[0u32; 2]; 3];
        let mut error = Error::NONE;
        for ch in 0..3 {
            let key = (source, c.codes[ch][0], c.codes[ch][1], CHANNEL_BITS[ch], c.four, mask, *config);
            let (pair, channel_error) = ASTC_FITS.with(|fits| {
                *fits.borrow_mut().entry(key).or_insert_with(|| astc_channel(source, c.codes[ch], CHANNEL_BITS[ch], c.four, mask, config))
            });
            e[ch] = pair;
            error = error.join(channel_error);
        }
        if best.as_ref().map_or(true, |b| error < b.2) {
            best = Some((n, e, error));
        }
    }
    let (n, mut e, _) = best.unwrap();
    let config = &configs[n];
    let range = RANGES[config.range];
    let mut weights = config.weights;
    // LDR RGB direct swaps its endpoints (and contracts blue) when the second's sum is the smaller: the larger sum goes
    // second, the weights turned with it.
    if e.iter().map(|p| p[1]).sum::<u32>() < e.iter().map(|p| p[0]).sum::<u32>() {
        for p in e.iter_mut() {
            p.swap(0, 1);
        }
        weights = weights.map(|w| 64 - w);
    }
    let code_of = |w: u32| range.values.iter().position(|&v| v == w).unwrap() as u32;
    let codes: [u32; 16] = std::array::from_fn(|i| code_of(weights[((c.indices >> (2 * i)) & 3) as usize]));
    let mut bits = 0u128;
    put(&mut bits, 0, range.mode as u128, 11);
    put(&mut bits, 13, 8, 4);
    for (i, v) in [e[0][0], e[0][1], e[1][0], e[1][1], e[2][0], e[2][1]].into_iter().enumerate() {
        put(&mut bits, 17 + 8 * i as u32, v as u128, 8);
    }
    // The weights' sequence runs down from bit 127.
    let (sequence, _) = weight_sequence(&codes, range);
    bits |= sequence.reverse_bits();
    bits.to_le_bytes()
}

/// An ASTC block this cook writes as an ASTC GPU shows it, in 8-bit values (row by row): None for a block of another
/// mode (the run time's decoder reads the same subset, texture_store.cpp).
pub fn astc_texels(block: &[u8]) -> Option<[[u8; 4]; 16]> {
    let bits = u128::from_le_bytes(block.try_into().ok()?);
    let take = |at: u32, count: u32| ((bits >> at) & ((1u128 << count) - 1)) as u32;
    let mode = take(0, 11);
    let range = RANGES.iter().find(|r| r.mode == mode)?;
    if take(11, 2) != 0 || take(13, 4) != 8 {
        return None;
    }
    let e: [u32; 6] = std::array::from_fn(|i| take(17 + 8 * i as u32, 8));
    let stream = bits.reverse_bits();
    let read = |at: u32, count: u32| ((stream >> at) & ((1u128 << count) - 1)) as u32;
    let mut codes = [0u32; 16];
    let mut at = 0u32;
    if range.trits {
        for first in (0..16).step_by(5) {
            let count = (16 - first).min(5);
            let mut low = [0u32; 5];
            let mut code = 0u32;
            for k in 0..count {
                low[k] = read(at, range.bits);
                at += range.bits;
                let (from, n) = TRIT_BITS[k];
                code |= read(at, n) << from;
                at += n;
            }
            let trits = decode_trits(code);
            for k in 0..count {
                codes[first + k] = trits[k] << range.bits | low[k];
            }
        }
    } else {
        for code in codes.iter_mut() {
            *code = read(at, range.bits);
            at += range.bits;
        }
    }
    if codes.iter().any(|&q| q as usize >= range.values.len()) {
        return None;
    }
    // The second endpoint's sum below the first's would mean blue contraction: this cook never writes it.
    if e[1] + e[3] + e[5] < e[0] + e[2] + e[4] {
        return None;
    }
    let to8 = |v16: u32| ((v16 * 255 + 32767) / 65535) as u8;
    Some(std::array::from_fn(|i| {
        let w = range.values[codes[i] as usize];
        [to8(astc_value(e[0], e[1], w)), to8(astc_value(e[2], e[3], w)), to8(astc_value(e[4], e[5], w)), 255]
    }))
}

/// The console's colours of a CMPR block's texels (row by row; the cook's reference).
pub fn cmpr_texels(block: &[u8]) -> [[u8; 4]; 16] {
    let c = console(block);
    let t: [[u32; 4]; 3] = std::array::from_fn(|ch| targets(Source::Cmpr, c.codes[ch], CHANNEL_BITS[ch], c.four));
    std::array::from_fn(|i| {
        let k = ((c.indices >> (2 * i)) & 3) as usize;
        [t[0][k] as u8, t[1][k] as u8, t[2][k] as u8, if c.four || k != 3 { 255 } else { 0 }]
    })
}

// ---- BC7 (nebula_cooked_texture.h NEBULA_TEXTURE_BC7): what a computer's GPU samples ----
//
// A computer's store holds its colour blocks as BC7, 16 bytes a 4x4 block, from the decoded 8-bit texels: the disc's
// CMPR levels as the console showed them (5/8 + 3/8 mixes) and the levels the cook makes from them in linear light.
// BC1 held both in RGB565 endpoints at 2/3 + 1/3 mixes, so a made level was 565 twice over and banded. `to_bc7` writes
// mode 6 (one subset, RGBA endpoints at 7 bits and a p-bit each, 16 weights) or, for an opaque block, mode 1 (two
// subsets, RGB endpoints at 6 bits and a p-bit each subset, 8 weights) over the partitions nearest the block's two
// colours: whichever comes nearer the texels. `bc7_texels` decodes every mode as Direct3D 11 defines BC7 (a GPU's own
// decode; the run time's CPU decode is third_party/bcdec's, the same arithmetic).

pub const BC7_BLOCK: usize = 16;

const WEIGHTS2: [u32; 4] = [0, 21, 43, 64];
const WEIGHTS3: [u32; 8] = [0, 9, 18, 27, 37, 46, 55, 64];
const WEIGHTS4: [u32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];

fn bc7_weights(bits: u32) -> &'static [u32] {
    match bits {
        2 => &WEIGHTS2,
        3 => &WEIGHTS3,
        _ => &WEIGHTS4,
    }
}

/// BC7's mix of two 8-bit endpoints at a weight of 64ths.
fn bc7_mix(e0: u32, e1: u32, w: u32) -> u32 {
    ((64 - w) * e0 + w * e1 + 32) >> 6
}

/// An endpoint of `bits` bits (its p-bit included) widened to 8 by repeating its top bits.
fn bc7_widen(value: u32, bits: u32) -> u32 {
    if bits >= 8 {
        return value;
    }
    let v = value << (8 - bits);
    v | (v >> bits)
}

/// A mode's layout: subsets, partition bits, rotation bits, index-selection bits, colour and alpha bits an endpoint,
/// a p-bit an endpoint or a p-bit a subset, index bits and second index bits.
struct Bc7Mode {
    subsets: u32,
    partition_bits: u32,
    rotation_bits: u32,
    selection_bits: u32,
    colour_bits: u32,
    alpha_bits: u32,
    endpoint_pbits: bool,
    shared_pbits: bool,
    index_bits: u32,
    index2_bits: u32,
}

#[rustfmt::skip]
const BC7_MODES: [Bc7Mode; 8] = [
    Bc7Mode { subsets: 3, partition_bits: 4, rotation_bits: 0, selection_bits: 0, colour_bits: 4, alpha_bits: 0, endpoint_pbits: true, shared_pbits: false, index_bits: 3, index2_bits: 0 },
    Bc7Mode { subsets: 2, partition_bits: 6, rotation_bits: 0, selection_bits: 0, colour_bits: 6, alpha_bits: 0, endpoint_pbits: false, shared_pbits: true, index_bits: 3, index2_bits: 0 },
    Bc7Mode { subsets: 3, partition_bits: 6, rotation_bits: 0, selection_bits: 0, colour_bits: 5, alpha_bits: 0, endpoint_pbits: false, shared_pbits: false, index_bits: 2, index2_bits: 0 },
    Bc7Mode { subsets: 2, partition_bits: 6, rotation_bits: 0, selection_bits: 0, colour_bits: 7, alpha_bits: 0, endpoint_pbits: true, shared_pbits: false, index_bits: 2, index2_bits: 0 },
    Bc7Mode { subsets: 1, partition_bits: 0, rotation_bits: 2, selection_bits: 1, colour_bits: 5, alpha_bits: 6, endpoint_pbits: false, shared_pbits: false, index_bits: 2, index2_bits: 3 },
    Bc7Mode { subsets: 1, partition_bits: 0, rotation_bits: 2, selection_bits: 0, colour_bits: 7, alpha_bits: 8, endpoint_pbits: false, shared_pbits: false, index_bits: 2, index2_bits: 2 },
    Bc7Mode { subsets: 1, partition_bits: 0, rotation_bits: 0, selection_bits: 0, colour_bits: 7, alpha_bits: 7, endpoint_pbits: true, shared_pbits: false, index_bits: 4, index2_bits: 0 },
    Bc7Mode { subsets: 2, partition_bits: 6, rotation_bits: 0, selection_bits: 0, colour_bits: 5, alpha_bits: 5, endpoint_pbits: true, shared_pbits: false, index_bits: 2, index2_bits: 0 },
];

/// The subset of texel `i` in a block of `subsets` subsets, and whether it is its subset's anchor (one index bit
/// fewer).
fn bc7_subset(subsets: u32, partition: usize, i: usize) -> (usize, bool) {
    match subsets {
        1 => (0, i == 0),
        2 => (PARTITIONS2[partition][i] as usize, i == 0 || i == ANCHORS2[partition] as usize),
        _ => (PARTITIONS3[partition][i] as usize, i == 0 || i == ANCHORS3[partition][0] as usize || i == ANCHORS3[partition][1] as usize),
    }
}

struct BitReader {
    bits: u128,
    at: u32,
}

impl BitReader {
    fn take(&mut self, count: u32) -> u32 {
        if count == 0 {
            return 0;
        }
        let v = ((self.bits >> self.at) & ((1u128 << count) - 1)) as u32;
        self.at += count;
        v
    }
}

#[derive(Default)]
struct BitWriter {
    bits: u128,
    at: u32,
}

impl BitWriter {
    fn put(&mut self, value: u32, count: u32) {
        debug_assert!(count == 32 || value >> count == 0, "a field wider than its bits");
        self.bits |= (value as u128) << self.at;
        self.at += count;
    }
    fn finish(self) -> [u8; BC7_BLOCK] {
        debug_assert_eq!(self.at, 128, "a BC7 block is 128 bits");
        self.bits.to_le_bytes()
    }
}

/// A BC7 block's texels (row by row), as a GPU decodes it. A block of no mode (its first byte 0) is transparent black.
pub fn bc7_texels(block: &[u8]) -> [[u8; 4]; 16] {
    let bits = u128::from_le_bytes(block[..BC7_BLOCK].try_into().expect("a BC7 block is 16 bytes"));
    let mode = bits.trailing_zeros();
    if mode >= 8 {
        return [[0; 4]; 16];
    }
    let m = &BC7_MODES[mode as usize];
    let mut r = BitReader { bits, at: mode + 1 };
    let partition = r.take(m.partition_bits) as usize;
    let rotation = r.take(m.rotation_bits);
    let selection = r.take(m.selection_bits);
    let ends = (m.subsets * 2) as usize;
    let mut e = [[0u32; 4]; 6];
    for c in 0..3 {
        for end in e.iter_mut().take(ends) {
            end[c] = r.take(m.colour_bits);
        }
    }
    if m.alpha_bits > 0 {
        for end in e.iter_mut().take(ends) {
            end[3] = r.take(m.alpha_bits);
        }
    }
    let mut pbit = 0u32;
    if m.endpoint_pbits {
        pbit = 1;
        for end in e.iter_mut().take(ends) {
            let p = r.take(1);
            for v in end.iter_mut() {
                *v = *v << 1 | p;
            }
        }
    } else if m.shared_pbits {
        pbit = 1;
        for s in 0..m.subsets as usize {
            let p = r.take(1);
            for end in &mut e[s * 2..s * 2 + 2] {
                for v in end.iter_mut().take(3) {
                    *v = *v << 1 | p;
                }
            }
        }
    }
    for end in e.iter_mut().take(ends) {
        for v in end.iter_mut().take(3) {
            *v = bc7_widen(*v, m.colour_bits + pbit);
        }
        end[3] = if m.alpha_bits == 0 { 255 } else { bc7_widen(end[3], m.alpha_bits + if m.endpoint_pbits { 1 } else { 0 }) };
    }
    let mut index = [0u32; 16];
    for (i, slot) in index.iter_mut().enumerate() {
        let (_, anchor) = bc7_subset(m.subsets, partition, i);
        *slot = r.take(m.index_bits - anchor as u32);
    }
    let mut index2 = [0u32; 16];
    if m.index2_bits > 0 {
        for (i, slot) in index2.iter_mut().enumerate() {
            *slot = r.take(m.index2_bits - (i == 0) as u32);
        }
    }
    let (w1, w2) = (bc7_weights(m.index_bits), bc7_weights(m.index2_bits));
    std::array::from_fn(|i| {
        let (s, _) = bc7_subset(m.subsets, partition, i);
        let (colour_w, alpha_w) = if m.index2_bits == 0 {
            (w1[index[i] as usize], w1[index[i] as usize])
        } else if selection == 0 {
            (w1[index[i] as usize], w2[index2[i] as usize])
        } else {
            (w2[index2[i] as usize], w1[index[i] as usize])
        };
        let (a, b) = (e[s * 2], e[s * 2 + 1]);
        let mut t = [
            bc7_mix(a[0], b[0], colour_w),
            bc7_mix(a[1], b[1], colour_w),
            bc7_mix(a[2], b[2], colour_w),
            bc7_mix(a[3], b[3], alpha_w),
        ];
        match rotation {
            1 => t.swap(3, 0),
            2 => t.swap(3, 1),
            3 => t.swap(3, 2),
            _ => {}
        }
        [t[0] as u8, t[1] as u8, t[2] as u8, t[3] as u8]
    })
}

/// One subset's fit: its endpoints' codes (without p-bits), their p-bits, the indices of its texels (in block order,
/// 0 for the others), the sum of squared errors over its texels in 8-bit values.
#[derive(Clone)]
struct SubsetFit {
    codes: [[u32; 4]; 2],
    pbits: [u32; 2],
    indices: [u32; 16],
    error: u64,
}

/// How a mode holds a subset's endpoints for the fit.
#[derive(Clone, Copy)]
struct FitForm {
    code_bits: u32,     // a channel's code, without its p-bit
    alpha: bool,        // alpha is coded (else it is 255)
    shared_pbit: bool,  // one p-bit for both endpoints (else one each)
    index_bits: u32,
}

/// The endpoint `value` widened from `code` with its p-bit.
fn bc7_endpoint(code: u32, pbit: u32, form: FitForm) -> u32 {
    bc7_widen(code << 1 | pbit, form.code_bits + 1)
}

/// The code (with p-bit `pbit`) whose widened value is nearest `value` (0 to 255).
fn bc7_code(value: f32, pbit: u32, form: FitForm) -> u32 {
    let top = (1u32 << form.code_bits) - 1;
    let guess = ((value / 255.0 * ((top * 2 + 1) as f32) - pbit as f32) / 2.0).round().clamp(0.0, top as f32) as u32;
    let mut best = guess;
    for code in guess.saturating_sub(1)..=(guess + 1).min(top) {
        if (bc7_endpoint(code, pbit, form) as f32 - value).abs() < (bc7_endpoint(best, pbit, form) as f32 - value).abs() {
            best = code;
        }
    }
    best
}

/// The indices nearest the texels of `members` between two widened endpoints, and their squared error.
fn bc7_assign(texels: &[[u8; 4]; 16], members: &[usize], ends: [[u32; 4]; 2], form: FitForm, indices: &mut [u32; 16]) -> u64 {
    let weights = bc7_weights(form.index_bits);
    let palette: Vec<[u32; 4]> = weights
        .iter()
        .map(|&w| std::array::from_fn(|c| bc7_mix(ends[0][c], ends[1][c], w)))
        .collect();
    let mut total = 0u64;
    for &i in members {
        let t = texels[i];
        let mut best = (u64::MAX, 0u32);
        for (k, p) in palette.iter().enumerate() {
            let d: u64 = (0..4).map(|c| (t[c] as i64 - p[c] as i64).pow(2) as u64).sum();
            if d < best.0 {
                best = (d, k as u32);
            }
        }
        indices[i] = best.1;
        total += best.0;
    }
    total
}

/// A subset of one colour exactly, where the form holds it: two endpoints near the colour and a weight between them
/// that mixes to it in every channel (an endpoint's p-bit is shared by its channels, so one endpoint alone holds only
/// colours whose channels share a parity).
fn bc7_flat(colour: [u8; 4], members: &[usize], form: FitForm) -> Option<SubsetFit> {
    let channels = if form.alpha { 4 } else { 3 };
    if !form.alpha && colour[3] != 255 {
        return None;
    }
    let weights = bc7_weights(form.index_bits);
    let top = (1u32 << form.code_bits) - 1;
    let pbit_choices: &[[u32; 2]] = if form.shared_pbit { &[[0, 0], [1, 1]] } else { &[[0, 0], [0, 1], [1, 0], [1, 1]] };
    for &pbits in pbit_choices {
        for (k, &w) in weights.iter().enumerate() {
            let mut codes = [[0u32; 4]; 2];
            let found = (0..channels).all(|c| {
                let target = colour[c] as u32;
                let near = bc7_code(target as f32, pbits[0], form);
                for q0 in near.saturating_sub(2)..=(near + 2).min(top) {
                    for q1 in near.saturating_sub(2)..=(near + 2).min(top) {
                        if bc7_mix(bc7_endpoint(q0, pbits[0], form), bc7_endpoint(q1, pbits[1], form), w) == target {
                            codes[0][c] = q0;
                            codes[1][c] = q1;
                            return true;
                        }
                    }
                }
                false
            });
            if found {
                let mut indices = [0u32; 16];
                for &i in members {
                    indices[i] = k as u32;
                }
                return Some(SubsetFit { codes, pbits, indices, error: 0 });
            }
        }
    }
    None
}

/// The subset of `members` fitted in `form`: endpoints from the texels' extremes along their main axis, then indices and
/// endpoints refitted in turn (least squares), every p-bit choice tried at each step.
fn bc7_fit(texels: &[[u8; 4]; 16], members: &[usize], form: FitForm) -> SubsetFit {
    if members.iter().all(|&i| texels[i] == texels[members[0]]) {
        if let Some(fit) = bc7_flat(texels[members[0]], members, form) {
            return fit;
        }
    }
    let channels = if form.alpha { 4 } else { 3 };
    let point = |i: usize| -> [f32; 4] { std::array::from_fn(|c| if c < channels { texels[i][c] as f32 } else { 255.0 }) };
    let n = members.len().max(1) as f32;
    let mut mean = [0f32; 4];
    for &i in members {
        let p = point(i);
        for c in 0..4 {
            mean[c] += p[c] / n;
        }
    }
    let mut cov = [[0f32; 4]; 4];
    for &i in members {
        let p = point(i);
        for a in 0..4 {
            for b in 0..4 {
                cov[a][b] += (p[a] - mean[a]) * (p[b] - mean[b]);
            }
        }
    }
    let mut axis = [1f32, 1.0, 1.0, if form.alpha { 1.0 } else { 0.0 }];
    for _ in 0..8 {
        let next: [f32; 4] = std::array::from_fn(|a| (0..4).map(|b| cov[a][b] * axis[b]).sum());
        let scale = next.iter().fold(0f32, |m, v| m.max(v.abs()));
        if scale <= f32::EPSILON {
            break;
        }
        axis = next.map(|v| v / scale);
    }
    let along = |p: [f32; 4]| (0..4).map(|c| (p[c] - mean[c]) * axis[c]).sum::<f32>();
    let (mut low, mut high) = (f32::MAX, f32::MIN);
    for &i in members {
        let t = along(point(i));
        low = low.min(t);
        high = high.max(t);
    }
    let norm = axis.iter().map(|v| v * v).sum::<f32>().max(f32::EPSILON);
    let mut start: [[f32; 4]; 2] = [
        std::array::from_fn(|c| mean[c] + axis[c] * low / norm),
        std::array::from_fn(|c| mean[c] + axis[c] * high / norm),
    ];
    if members.len() <= 1 || high - low <= f32::EPSILON {
        let p = point(members[0]);
        start = [p, p];
    }
    let pbit_choices: &[[u32; 2]] = if form.shared_pbit { &[[0, 0], [1, 1]] } else { &[[0, 0], [0, 1], [1, 0], [1, 1]] };
    let weights = bc7_weights(form.index_bits);
    let mut best: Option<SubsetFit> = None;
    // From the extremes, and from them drawn apart by an eighth and a quarter of their distance: BC7's weights are not
    // even, and texels between the extremes often fall nearer its weights from ends a little beyond them.
    for reach in [0.0f32, 0.125, 0.25] {
    let mut ends: [[f32; 4]; 2] = std::array::from_fn(|e| {
        std::array::from_fn(|c| {
            let away = (start[e][c] - start[1 - e][c]) * reach * 0.5;
            (start[e][c] + away).clamp(0.0, 255.0)
        })
    });
    for _ in 0..8 {
        let mut round_best: Option<SubsetFit> = None;
        for &pbits in pbit_choices {
            let codes: [[u32; 4]; 2] = std::array::from_fn(|e| std::array::from_fn(|c| if c < channels { bc7_code(ends[e][c].clamp(0.0, 255.0), pbits[e], form) } else { 0 }));
            let widened: [[u32; 4]; 2] = std::array::from_fn(|e| std::array::from_fn(|c| if c < channels { bc7_endpoint(codes[e][c], pbits[e], form) } else { 255 }));
            let mut indices = [0u32; 16];
            let error = bc7_assign(texels, members, widened, form, &mut indices);
            if round_best.as_ref().map_or(true, |b| error < b.error) {
                round_best = Some(SubsetFit { codes, pbits, indices, error });
            }
        }
        let fit = round_best.expect("a p-bit choice");
        if best.as_ref().map_or(true, |b| fit.error < b.error) {
            best = Some(fit.clone());
        }
        if fit.error == 0 {
            break;
        }
        // Least squares for both endpoints, channel by channel, at the indices just found.
        let (mut aa, mut ab, mut bb) = (0f32, 0f32, 0f32);
        let (mut ax, mut bx) = ([0f32; 4], [0f32; 4]);
        for &i in members {
            let w = weights[fit.indices[i] as usize] as f32 / 64.0;
            let p = point(i);
            aa += (1.0 - w) * (1.0 - w);
            ab += w * (1.0 - w);
            bb += w * w;
            for c in 0..4 {
                ax[c] += (1.0 - w) * p[c];
                bx[c] += w * p[c];
            }
        }
        let det = aa * bb - ab * ab;
        if det.abs() <= 1e-6 {
            break;
        }
        for c in 0..channels {
            ends[0][c] = ((bb * ax[c] - ab * bx[c]) / det).clamp(0.0, 255.0);
            ends[1][c] = ((aa * bx[c] - ab * ax[c]) / det).clamp(0.0, 255.0);
        }
    }
    if best.as_ref().is_some_and(|b| b.error == 0) {
        break;
    }
    }
    best.expect("a fit")
}

/// A subset's endpoints swapped and its indices turned round where its anchor texel's index has its top bit set: the
/// anchor's index is written without it.
fn bc7_anchor(fit: &mut SubsetFit, members: &[usize], anchor: usize, index_bits: u32) {
    let top = (1u32 << index_bits) - 1;
    if fit.indices[anchor] >> (index_bits - 1) == 0 {
        return;
    }
    fit.codes.swap(0, 1);
    fit.pbits.swap(0, 1);
    for &i in members {
        fit.indices[i] = top - fit.indices[i];
    }
}

fn bc7_mode6(texels: &[[u8; 4]; 16]) -> (u64, [u8; BC7_BLOCK]) {
    let form = FitForm { code_bits: 7, alpha: true, shared_pbit: false, index_bits: 4 };
    let members: Vec<usize> = (0..16).collect();
    let mut fit = bc7_fit(texels, &members, form);
    bc7_anchor(&mut fit, &members, 0, 4);
    let mut w = BitWriter::default();
    w.put(1 << 6, 7);
    for c in 0..4 {
        w.put(fit.codes[0][c], 7);
        w.put(fit.codes[1][c], 7);
    }
    w.put(fit.pbits[0], 1);
    w.put(fit.pbits[1], 1);
    for i in 0..16 {
        w.put(fit.indices[i], if i == 0 { 3 } else { 4 });
    }
    (fit.error, w.finish())
}

/// The partitions to try in mode 1: those that split the block nearest as its two colours do (two means over the
/// texels, started at the ends of their main axis), the four with the fewest texels on the other side.
fn bc7_partitions(texels: &[[u8; 4]; 16]) -> Vec<usize> {
    let p = |i: usize| -> [f32; 3] { [texels[i][0] as f32, texels[i][1] as f32, texels[i][2] as f32] };
    let distance = |a: [f32; 3], b: [f32; 3]| (0..3).map(|c| (a[c] - b[c]).powi(2)).sum::<f32>();
    let luma = |i: usize| p(i)[0] * 0.3 + p(i)[1] * 0.59 + p(i)[2] * 0.11;
    let (lo, hi) = (0..16).fold((0usize, 0usize), |(lo, hi), i| (if luma(i) < luma(lo) { i } else { lo }, if luma(i) > luma(hi) { i } else { hi }));
    let mut centres = [p(lo), p(hi)];
    let mut labels = [0u8; 16];
    for _ in 0..4 {
        for (i, l) in labels.iter_mut().enumerate() {
            *l = (distance(p(i), centres[1]) < distance(p(i), centres[0])) as u8;
        }
        for (k, centre) in centres.iter_mut().enumerate() {
            let members: Vec<usize> = (0..16).filter(|&i| labels[i] as usize == k).collect();
            if !members.is_empty() {
                *centre = std::array::from_fn(|c| members.iter().map(|&i| p(i)[c]).sum::<f32>() / members.len() as f32);
            }
        }
    }
    let mut scored: Vec<(u32, usize)> = (0..64)
        .map(|part| {
            let differ = (0..16).filter(|&i| PARTITIONS2[part][i] != labels[i]).count() as u32;
            (differ.min(16 - differ), part)
        })
        .collect();
    scored.sort();
    scored.into_iter().take(4).map(|(_, part)| part).collect()
}

fn bc7_mode1(texels: &[[u8; 4]; 16], partition: usize) -> (u64, [u8; BC7_BLOCK]) {
    let form = FitForm { code_bits: 6, alpha: false, shared_pbit: true, index_bits: 3 };
    let subsets: [Vec<usize>; 2] = std::array::from_fn(|s| (0..16).filter(|&i| PARTITIONS2[partition][i] as usize == s).collect());
    let anchors = [0usize, ANCHORS2[partition] as usize];
    let fits: Vec<SubsetFit> = (0..2)
        .map(|s| {
            let mut fit = bc7_fit(texels, &subsets[s], form);
            bc7_anchor(&mut fit, &subsets[s], anchors[s], 3);
            fit
        })
        .collect();
    let mut indices = [0u32; 16];
    for (s, members) in subsets.iter().enumerate() {
        for &i in members {
            indices[i] = fits[s].indices[i];
        }
    }
    let mut w = BitWriter::default();
    w.put(0b10, 2);
    w.put(partition as u32, 6);
    for c in 0..3 {
        for fit in fits.iter() {
            w.put(fit.codes[0][c], 6);
            w.put(fit.codes[1][c], 6);
        }
    }
    w.put(fits[0].pbits[0], 1);
    w.put(fits[1].pbits[0], 1);
    for (i, &index) in indices.iter().enumerate() {
        w.put(index, if anchors.contains(&i) { 2 } else { 3 });
    }
    (fits[0].error + fits[1].error, w.finish())
}

/// A 4x4 block of texels (row by row) as BC7: mode 6, or mode 1 where the block is opaque and that comes nearer.
pub fn to_bc7(texels: &[[u8; 4]; 16]) -> [u8; BC7_BLOCK] {
    let mut best = bc7_mode6(texels);
    if best.0 > 0 && texels.iter().all(|t| t[3] == 255) {
        for partition in bc7_partitions(texels) {
            let candidate = bc7_mode1(texels, partition);
            if candidate.0 < best.0 {
                best = candidate;
            }
        }
    }
    best.1
}

/// A level's texels (w by h, rows) as BC7 blocks, rows of blocks; a block past the level's edge repeats its last row
/// and column.
pub fn bc7_blocks(level: &[[u8; 4]], w: usize, h: usize, out: &mut Vec<u8>) {
    for by in (0..h).step_by(4) {
        for bx in (0..w).step_by(4) {
            let block: [[u8; 4]; 16] = std::array::from_fn(|i| level[(by + i / 4).min(h - 1) * w + (bx + i % 4).min(w - 1)]);
            out.extend_from_slice(&to_bc7(&block));
        }
    }
}

// The BC7 partitions, as Direct3D 11 defines them (third_party/bcdec/bcdec.h holds the same).
/// The subset of each texel (row by row) of the 64 two-subset partitions.
const PARTITIONS2: [[u8; 16]; 64] = [
    [0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1],
    [0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1],
    [0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1],
    [0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1],
    [0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1],
    [0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1],
    [0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1],
    [0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1],
    [0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0],
    [0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0],
    [0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0],
    [0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0],
    [0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0],
    [0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0],
    [0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1],
    [0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0],
    [0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0],
    [0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0],
    [0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0],
    [0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0],
    [0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0],
    [0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0],
    [0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0],
    [0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1],
    [0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1],
    [0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0],
    [0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0],
    [0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0],
    [0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0],
    [0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1],
    [0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 1],
    [0, 1, 1, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 1, 0],
    [0, 0, 0, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 0, 0, 0],
    [0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0],
    [0, 0, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0],
    [0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0],
    [0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1],
    [0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1],
    [0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0],
    [0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0],
    [0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0],
    [0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0],
    [0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0],
    [0, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1],
    [0, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1],
    [0, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0],
    [0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0],
    [0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1],
    [0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1],
    [0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1],
    [0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1],
    [0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1],
    [0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0],
    [0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0],
    [0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1],
];
/// The subset of each texel of the 64 three-subset partitions.
const PARTITIONS3: [[u8; 16]; 64] = [
    [0, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 1, 2, 2, 2, 2],
    [0, 0, 0, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 2, 1],
    [0, 0, 0, 0, 2, 0, 0, 1, 2, 2, 1, 1, 2, 2, 1, 1],
    [0, 2, 2, 2, 0, 0, 2, 2, 0, 0, 1, 1, 0, 1, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2],
    [0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 2, 2],
    [0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1],
    [0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1],
    [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2],
    [0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2],
    [0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2],
    [0, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2],
    [0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2],
    [0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2],
    [0, 0, 1, 1, 0, 1, 1, 2, 1, 1, 2, 2, 1, 2, 2, 2],
    [0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0, 2, 2, 2, 0],
    [0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 2, 1, 1, 2, 2],
    [0, 1, 1, 1, 0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0],
    [0, 0, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2],
    [0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1],
    [0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2, 0, 2, 2, 2],
    [0, 0, 0, 1, 0, 0, 0, 1, 2, 2, 2, 1, 2, 2, 2, 1],
    [0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2],
    [0, 0, 0, 0, 1, 1, 0, 0, 2, 2, 1, 0, 2, 2, 1, 0],
    [0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1, 0, 0, 0, 0],
    [0, 0, 1, 2, 0, 0, 1, 2, 1, 1, 2, 2, 2, 2, 2, 2],
    [0, 1, 1, 0, 1, 2, 2, 1, 1, 2, 2, 1, 0, 1, 1, 0],
    [0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 1, 1, 2, 2, 1],
    [0, 0, 2, 2, 1, 1, 0, 2, 1, 1, 0, 2, 0, 0, 2, 2],
    [0, 1, 1, 0, 0, 1, 1, 0, 2, 0, 0, 2, 2, 2, 2, 2],
    [0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1],
    [0, 0, 0, 0, 2, 0, 0, 0, 2, 2, 1, 1, 2, 2, 2, 1],
    [0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 2, 2, 2],
    [0, 2, 2, 2, 0, 0, 2, 2, 0, 0, 1, 2, 0, 0, 1, 1],
    [0, 0, 1, 1, 0, 0, 1, 2, 0, 0, 2, 2, 0, 2, 2, 2],
    [0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0],
    [0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0],
    [0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0],
    [0, 1, 2, 0, 2, 0, 1, 2, 1, 2, 0, 1, 0, 1, 2, 0],
    [0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 2, 2, 0, 0, 1, 1],
    [0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 1, 1],
    [0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2],
    [0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 1, 2, 1, 2, 1],
    [0, 0, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 1, 1, 2, 2],
    [0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 1, 1],
    [0, 2, 2, 0, 1, 2, 2, 1, 0, 2, 2, 0, 1, 2, 2, 1],
    [0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 0, 1],
    [0, 0, 0, 0, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1],
    [0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2],
    [0, 2, 2, 2, 0, 1, 1, 1, 0, 2, 2, 2, 0, 1, 1, 1],
    [0, 0, 0, 2, 1, 1, 1, 2, 0, 0, 0, 2, 1, 1, 1, 2],
    [0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2],
    [0, 2, 2, 2, 0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2],
    [0, 0, 0, 2, 1, 1, 1, 2, 1, 1, 1, 2, 0, 0, 0, 2],
    [0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 2, 2],
    [0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2],
    [0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 2, 2, 2, 2, 2, 2],
    [0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2],
    [0, 0, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2],
    [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2],
    [0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1],
    [0, 2, 2, 2, 1, 2, 2, 2, 0, 2, 2, 2, 1, 2, 2, 2],
    [0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2],
    [0, 1, 1, 1, 2, 0, 1, 1, 2, 2, 0, 1, 2, 2, 2, 0],
];
/// The second subset's anchor texel of each two-subset partition (the first subset's is texel 0).
const ANCHORS2: [u8; 64] = [15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2, 15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15];
/// The second and third subsets' anchor texels of each three-subset partition.
const ANCHORS3: [[u8; 2]; 64] = [[3, 15], [3, 8], [15, 8], [15, 3], [8, 15], [3, 15], [15, 3], [15, 8], [8, 15], [8, 15], [6, 15], [6, 15], [6, 15], [5, 15], [3, 15], [3, 8], [3, 15], [3, 8], [8, 15], [15, 3], [3, 15], [3, 8], [6, 15], [10, 8], [5, 3], [8, 15], [8, 6], [6, 10], [8, 15], [5, 15], [15, 10], [15, 8], [8, 15], [15, 3], [3, 15], [5, 10], [6, 10], [10, 8], [8, 9], [15, 10], [15, 6], [3, 15], [15, 8], [5, 15], [15, 3], [15, 6], [15, 6], [15, 8], [3, 15], [15, 3], [5, 15], [5, 15], [5, 15], [8, 15], [5, 15], [10, 15], [5, 15], [10, 15], [8, 15], [13, 15], [15, 3], [12, 15], [3, 15], [3, 8]];

#[cfg(test)]
mod bc7_tests {
    use super::*;

    /// Blocks of every mode (three of each, random bits under the mode's own) and their texels as the reference decoder
    /// gives them (third_party/bcdec's bcdec_bc7, the run time's CPU decode).
    #[rustfmt::skip]
    const REFERENCE: [([u8; 16], [[u8; 4]; 16]); 24] = [
    ([0x05, 0x04, 0x8B, 0xA2, 0xE8, 0x1C, 0x7E, 0x8C, 0x98, 0xC8, 0x0A, 0xBE, 0xF7, 0x12, 0xB3, 0x75], [[6, 81, 57, 255], [0, 82, 49, 255], [35, 75, 99, 255], [41, 74, 107, 255], [24, 213, 67, 255], [17, 79, 73, 255], [41, 74, 107, 255], [98, 201, 163, 255], [74, 8, 74, 255], [66, 42, 73, 255], [90, 216, 181, 255], [106, 185, 146, 255], [32, 180, 68, 255], [32, 180, 68, 255], [90, 216, 181, 255], [132, 138, 91, 255]]),
    ([0x65, 0xF5, 0x67, 0xF3, 0xFE, 0xA9, 0x6C, 0x7F, 0x49, 0x6C, 0xAC, 0x27, 0x16, 0xDA, 0x4F, 0x01], [[187, 142, 198, 255], [178, 218, 236, 255], [173, 255, 255, 255], [180, 199, 227, 255], [181, 82, 33, 255], [182, 179, 217, 255], [187, 142, 198, 255], [133, 142, 115, 255], [174, 89, 54, 255], [163, 100, 86, 255], [49, 66, 66, 255], [163, 171, 132, 255], [174, 89, 54, 255], [177, 86, 43, 255], [247, 247, 181, 255], [247, 247, 181, 255]]),
    ([0x77, 0x4A, 0x92, 0xF6, 0x03, 0xC7, 0x4D, 0x52, 0xF4, 0x8B, 0xAA, 0xA8, 0x9F, 0x29, 0xED, 0xC4], [[54, 215, 49, 255], [73, 81, 116, 255], [41, 140, 41, 255], [151, 138, 131, 255], [77, 48, 132, 255], [82, 16, 148, 255], [56, 127, 58, 255], [166, 119, 106, 255], [68, 113, 99, 255], [58, 182, 65, 255], [71, 114, 76, 255], [119, 180, 182, 255], [82, 16, 148, 255], [68, 113, 99, 255], [41, 140, 41, 255], [119, 180, 182, 255]]),
    ([0x76, 0xB9, 0x54, 0xB6, 0x93, 0xC2, 0x71, 0x34, 0x74, 0xAB, 0x85, 0xDF, 0x64, 0xEC, 0xBE, 0x24], [[209, 73, 191, 255], [231, 78, 211, 255], [74, 42, 66, 255], [74, 42, 66, 255], [177, 112, 176, 255], [168, 112, 191, 255], [168, 112, 191, 255], [154, 112, 214, 255], [158, 112, 206, 255], [172, 112, 184, 255], [163, 112, 199, 255], [181, 112, 169, 255], [165, 63, 150, 255], [209, 73, 191, 255], [209, 73, 191, 255], [209, 73, 191, 255]]),
    ([0xAE, 0x59, 0x5B, 0xCB, 0xCB, 0x2D, 0x1E, 0x67, 0xDF, 0xB9, 0x89, 0x3F, 0x64, 0xDE, 0xD0, 0x5F], [[125, 96, 184, 255], [102, 46, 159, 255], [208, 91, 145, 255], [201, 28, 185, 255], [208, 91, 145, 255], [102, 46, 159, 255], [211, 122, 126, 255], [208, 91, 145, 255], [203, 43, 175, 255], [208, 91, 145, 255], [136, 121, 196, 255], [213, 137, 116, 255], [204, 59, 166, 255], [201, 28, 185, 255], [183, 223, 247, 255], [125, 96, 184, 255]]),
    ([0xD6, 0xB1, 0x87, 0xE5, 0xA1, 0xEB, 0x62, 0xC8, 0xD3, 0x18, 0x9E, 0x9C, 0x1C, 0x94, 0xE3, 0x17], [[165, 155, 44, 255], [186, 140, 36, 255], [117, 174, 50, 255], [231, 98, 26, 255], [152, 163, 48, 255], [175, 136, 38, 255], [154, 149, 42, 255], [197, 133, 32, 255], [135, 162, 46, 255], [117, 174, 50, 255], [120, 185, 60, 255], [197, 133, 32, 255], [231, 98, 26, 255], [120, 185, 60, 255], [175, 148, 40, 255], [98, 187, 54, 255]]),
    ([0x44, 0xC7, 0xBB, 0x60, 0x2E, 0x48, 0xE1, 0x64, 0xC6, 0xB7, 0x17, 0xBC, 0xD7, 0x8F, 0x36, 0xE7], [[24, 132, 247, 255], [56, 143, 201, 255], [0, 156, 8, 255], [0, 156, 8, 255], [0, 156, 8, 255], [189, 132, 123, 255], [156, 99, 247, 255], [134, 83, 247, 255], [90, 49, 247, 255], [112, 65, 247, 255], [56, 143, 201, 255], [91, 154, 153, 255], [123, 165, 107, 255], [24, 132, 247, 255], [0, 156, 8, 255], [127, 140, 85, 255]]),
    ([0x64, 0x34, 0xAD, 0xD2, 0xFF, 0x00, 0xA8, 0x05, 0x5A, 0x1B, 0x82, 0xE9, 0xFC, 0x4D, 0x56, 0xEE], [[198, 5, 160, 255], [148, 181, 198, 255], [148, 181, 198, 255], [250, 70, 162, 255], [165, 0, 49, 255], [173, 165, 33, 255], [165, 170, 87, 255], [247, 0, 165, 255], [165, 0, 49, 255], [156, 176, 144, 255], [156, 176, 144, 255], [247, 0, 165, 255], [165, 0, 49, 255], [165, 170, 87, 255], [148, 181, 198, 255], [250, 70, 162, 255]]),
    ([0xE4, 0x2F, 0xB9, 0x9A, 0x6B, 0x58, 0xFA, 0xC5, 0xA7, 0x73, 0x7A, 0x7D, 0x5F, 0x5A, 0xF1, 0x62], [[138, 102, 236, 255], [138, 102, 236, 255], [138, 102, 236, 255], [231, 198, 247, 255], [138, 102, 236, 255], [33, 41, 231, 255], [84, 71, 234, 255], [206, 205, 181, 255], [189, 132, 239, 255], [84, 71, 234, 255], [33, 41, 231, 255], [225, 152, 244, 255], [138, 102, 236, 255], [189, 132, 239, 255], [33, 41, 231, 255], [189, 239, 165, 255]]),
    ([0x18, 0xA0, 0xAB, 0x72, 0xD9, 0x24, 0x21, 0x9A, 0x93, 0xA3, 0x73, 0x75, 0x93, 0x5C, 0xA2, 0x1F], [[209, 39, 201, 255], [183, 25, 175, 255], [209, 39, 201, 255], [187, 122, 225, 255], [183, 25, 175, 255], [170, 18, 162, 255], [183, 25, 175, 255], [229, 69, 231, 255], [196, 32, 188, 255], [209, 39, 201, 255], [196, 32, 188, 255], [101, 231, 213, 255], [170, 18, 162, 255], [170, 18, 162, 255], [209, 39, 201, 255], [229, 69, 231, 255]]),
    ([0x48, 0x2F, 0x94, 0x00, 0x19, 0xDF, 0x3F, 0xEA, 0x17, 0x5A, 0x8D, 0x01, 0x36, 0x25, 0xC5, 0x38], [[63, 249, 36, 255], [68, 192, 13, 255], [33, 129, 20, 255], [107, 251, 64, 255], [68, 192, 13, 255], [0, 70, 26, 255], [63, 249, 36, 255], [107, 251, 64, 255], [68, 192, 13, 255], [22, 248, 10, 255], [107, 251, 64, 255], [33, 129, 20, 255], [22, 248, 10, 255], [148, 252, 90, 255], [33, 129, 20, 255], [0, 70, 26, 255]]),
    ([0x08, 0x54, 0x97, 0x61, 0xAD, 0xB9, 0x1E, 0x18, 0x9B, 0x20, 0x64, 0x13, 0x45, 0xC5, 0x44, 0x86], [[163, 214, 62, 255], [170, 204, 76, 255], [185, 134, 117, 255], [185, 134, 117, 255], [157, 224, 46, 255], [170, 204, 76, 255], [185, 134, 117, 255], [190, 67, 160, 255], [157, 224, 46, 255], [170, 204, 76, 255], [185, 134, 117, 255], [195, 3, 201, 255], [150, 234, 32, 255], [170, 204, 76, 255], [195, 3, 201, 255], [190, 67, 160, 255]]),
    ([0x50, 0x69, 0xBB, 0xBE, 0x20, 0xA5, 0xFD, 0x17, 0x3D, 0x62, 0xDE, 0xEE, 0x6A, 0x97, 0x6A, 0x38], [[123, 91, 104, 156], [222, 91, 132, 239], [222, 91, 132, 239], [222, 105, 132, 239], [222, 102, 132, 239], [173, 98, 118, 198], [74, 88, 90, 115], [173, 91, 118, 198], [173, 105, 118, 198], [222, 88, 132, 239], [123, 88, 104, 156], [74, 98, 90, 115], [123, 102, 104, 156], [74, 81, 90, 115], [222, 102, 132, 239], [74, 84, 90, 115]]),
    ([0x30, 0xB6, 0xBB, 0xDA, 0x4F, 0x6B, 0x64, 0xF7, 0x26, 0x88, 0xFC, 0xB9, 0x4B, 0x53, 0xAF, 0x63], [[138, 134, 179, 200], [24, 115, 239, 181], [24, 173, 57, 239], [91, 154, 117, 220], [115, 173, 57, 239], [24, 154, 117, 220], [138, 173, 57, 239], [138, 134, 179, 200], [115, 173, 57, 239], [138, 115, 239, 181], [68, 134, 179, 200], [24, 115, 239, 181], [138, 115, 239, 181], [24, 134, 179, 200], [182, 115, 239, 181], [115, 134, 179, 200]]),
    ([0xD0, 0x85, 0xD5, 0xA4, 0xBE, 0xB6, 0xF2, 0x76, 0xD5, 0x01, 0xAD, 0x0C, 0xDD, 0x1C, 0x8C, 0x92], [[57, 105, 131, 145], [83, 151, 206, 102], [57, 174, 131, 145], [91, 128, 231, 88], [41, 174, 82, 173], [57, 151, 131, 145], [99, 174, 255, 74], [91, 151, 231, 88], [75, 151, 182, 116], [65, 151, 155, 131], [41, 151, 82, 173], [91, 174, 231, 88], [41, 105, 82, 173], [83, 105, 206, 102], [75, 105, 182, 116], [75, 151, 182, 116]]),
    ([0xE0, 0x2E, 0x98, 0xC1, 0xE6, 0x25, 0x2E, 0x90, 0x77, 0x55, 0x99, 0x83, 0xB1, 0x93, 0x49, 0x58], [[93, 44, 11, 172], [95, 77, 11, 154], [96, 108, 228, 137], [95, 77, 157, 154], [95, 77, 228, 154], [95, 77, 11, 154], [95, 77, 82, 154], [95, 77, 157, 154], [92, 12, 82, 189], [96, 108, 157, 137], [92, 12, 11, 189], [96, 108, 82, 137], [93, 44, 11, 172], [92, 12, 157, 189], [92, 12, 82, 189], [96, 108, 82, 137]]),
    ([0xE0, 0x2C, 0xB9, 0x25, 0x85, 0x5E, 0x53, 0x11, 0x2F, 0x34, 0xF2, 0x49, 0x45, 0xE4, 0xCD, 0xDD], [[134, 56, 84, 211], [134, 56, 121, 211], [134, 56, 84, 211], [88, 44, 121, 209], [183, 70, 84, 213], [183, 70, 121, 213], [134, 56, 159, 211], [88, 44, 196, 209], [134, 56, 121, 211], [183, 70, 196, 213], [229, 82, 84, 215], [229, 82, 196, 215], [88, 44, 121, 209], [134, 56, 196, 211], [183, 70, 121, 213], [183, 70, 196, 213]]),
    ([0x60, 0x29, 0xDF, 0x9B, 0xED, 0x1A, 0x27, 0x22, 0x69, 0x84, 0x48, 0xAE, 0x56, 0xD8, 0x6D, 0x6E], [[116, 223, 92, 82], [116, 221, 127, 96], [116, 217, 199, 124], [116, 223, 92, 82], [137, 219, 164, 110], [93, 223, 92, 82], [116, 223, 92, 82], [72, 221, 127, 96], [116, 223, 92, 82], [72, 221, 127, 96], [93, 219, 164, 110], [116, 223, 92, 82], [93, 217, 199, 124], [72, 221, 127, 96], [93, 221, 127, 96], [116, 221, 127, 96]]),
    ([0x40, 0x0E, 0x75, 0x5A, 0x58, 0x33, 0xC6, 0xDA, 0x2D, 0x78, 0x56, 0xB4, 0x2D, 0xE3, 0xC0, 0x10], [[103, 104, 138, 192], [73, 145, 188, 196], [117, 84, 114, 189], [110, 94, 126, 191], [103, 104, 138, 192], [94, 116, 153, 193], [87, 126, 165, 194], [139, 52, 75, 186], [153, 33, 52, 184], [73, 145, 188, 196], [80, 135, 176, 195], [162, 21, 37, 182], [57, 167, 215, 199], [146, 43, 64, 185], [57, 167, 215, 199], [64, 157, 203, 198]]),
    ([0xC0, 0x16, 0x78, 0x92, 0x33, 0xBD, 0x73, 0xCF, 0x6A, 0x97, 0xD0, 0x9F, 0xF0, 0x38, 0x6A, 0x0E], [[124, 64, 125, 129], [132, 69, 136, 132], [138, 74, 145, 135], [151, 84, 163, 141], [91, 39, 77, 115], [178, 103, 202, 152], [192, 114, 222, 158], [151, 84, 163, 141], [91, 39, 77, 115], [192, 114, 222, 158], [145, 79, 154, 138], [112, 54, 106, 124], [159, 89, 174, 144], [132, 69, 136, 132], [186, 109, 213, 155], [91, 39, 77, 115]]),
    ([0xC0, 0xDC, 0x4A, 0xFE, 0x71, 0x0B, 0x67, 0xA5, 0x49, 0xD3, 0x37, 0x83, 0xF3, 0xD2, 0xEE, 0x89], [[108, 185, 198, 96], [108, 185, 198, 96], [109, 195, 203, 97], [91, 86, 145, 79], [102, 151, 180, 90], [109, 195, 203, 97], [109, 195, 203, 97], [100, 141, 174, 88], [109, 195, 203, 97], [87, 63, 133, 75], [111, 206, 209, 99], [91, 86, 145, 79], [89, 73, 139, 77], [89, 73, 139, 77], [98, 130, 169, 86], [100, 141, 174, 88]]),
    ([0x80, 0x6B, 0x7E, 0x73, 0xDB, 0xC8, 0xA5, 0x9D, 0x7B, 0x94, 0xA7, 0xDA, 0x06, 0x8C, 0x81, 0x09], [[180, 169, 174, 71], [207, 182, 182, 44], [154, 227, 219, 81], [154, 227, 219, 81], [154, 227, 219, 81], [125, 142, 158, 125], [154, 227, 219, 81], [200, 175, 91, 100], [177, 202, 156, 90], [154, 227, 219, 81], [207, 182, 182, 44], [200, 175, 91, 100], [177, 202, 156, 90], [200, 175, 91, 100], [207, 182, 182, 44], [207, 182, 182, 44]]),
    ([0x80, 0x4E, 0xAC, 0x71, 0x5E, 0x01, 0xC5, 0x29, 0x8C, 0xCB, 0xA7, 0x0F, 0xC8, 0x2C, 0xD4, 0x0B], [[138, 186, 56, 146], [149, 130, 51, 138], [160, 72, 45, 129], [149, 130, 51, 138], [149, 53, 184, 107], [143, 93, 140, 160], [143, 93, 140, 160], [138, 130, 97, 211], [149, 53, 184, 107], [149, 53, 184, 107], [149, 53, 184, 107], [154, 16, 227, 56], [143, 93, 140, 160], [143, 93, 140, 160], [138, 130, 97, 211], [138, 130, 97, 211]]),
    ([0x80, 0xA0, 0x3F, 0xB1, 0x5D, 0x38, 0xC8, 0x77, 0x31, 0x03, 0xF9, 0x0D, 0xF4, 0x74, 0xE9, 0x92], [[182, 168, 206, 48], [116, 29, 182, 115], [56, 130, 113, 146], [127, 27, 159, 184], [117, 148, 158, 98], [116, 29, 182, 115], [56, 130, 113, 146], [116, 29, 182, 115], [243, 186, 251, 0], [127, 27, 159, 184], [56, 130, 113, 146], [127, 27, 159, 184], [182, 168, 206, 48], [116, 29, 182, 115], [243, 186, 251, 0], [127, 27, 159, 184]]),
    ];

    #[test]
    fn bc7_decodes_every_mode_as_the_reference_does() {
        for (n, (block, texels)) in REFERENCE.iter().enumerate() {
            assert_eq!(&bc7_texels(block), texels, "block {n} (mode {})", block[0].trailing_zeros());
        }
    }

    /// A small linear congruential generator: the same texels every run.
    struct Texels(u32);
    impl Texels {
        fn byte(&mut self) -> u8 {
            self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            (self.0 >> 24) as u8
        }
    }

    fn error(a: &[[u8; 4]; 16], b: &[[u8; 4]; 16]) -> (u32, f64) {
        let mut most = 0u32;
        let mut sum = 0f64;
        for (x, y) in a.iter().zip(b) {
            for c in 0..4 {
                let d = (x[c] as i32 - y[c] as i32).unsigned_abs();
                most = most.max(d);
                sum += (d * d) as f64;
            }
        }
        (most, (sum / 64.0).sqrt())
    }

    #[test]
    fn bc7_holds_two_colours_within_two() {
        let mut g = Texels(7);
        for _ in 0..200 {
            let colours = [[g.byte(), g.byte(), g.byte(), 255], [g.byte(), g.byte(), g.byte(), 255]];
            let picks = g.byte() as u32 | (g.byte() as u32) << 8;
            let block: [[u8; 4]; 16] = std::array::from_fn(|i| colours[(picks >> i & 1) as usize]);
            let (most, _) = error(&bc7_texels(&to_bc7(&block)), &block);
            // Mode 6's p-bit is shared by an endpoint's four channels (a channel of the other parity is a 255th off) and
            // mode 1's endpoints are 7 bits: the nearer in all is within two 255ths.
            assert!(most <= 2, "two colours {colours:?}: {most}");
        }
        // One colour is held exactly, whatever the parities of its channels.
        let mut g = Texels(31);
        for _ in 0..500 {
            let flat = [[g.byte(), g.byte(), g.byte(), 255]; 16];
            assert_eq!(bc7_texels(&to_bc7(&flat)), flat, "one colour");
            let clear = [[g.byte(), g.byte(), g.byte(), g.byte()]; 16];
            assert_eq!(bc7_texels(&to_bc7(&clear)), clear, "one colour with alpha");
        }
    }

    /// A smooth ramp, the case BC1's RGB565 endpoints band: BC7 keeps every texel within two 255ths.
    #[test]
    fn bc7_keeps_a_ramp_without_banding() {
        for (start, end) in [([10u8, 20, 30], [40u8, 52, 61]), ([200, 180, 160], [230, 214, 200]), ([0, 0, 0], [255, 255, 255])] {
            let block: [[u8; 4]; 16] = std::array::from_fn(|i| {
                let t = i as f32 / 15.0;
                let mix = |c: usize| (start[c] as f32 + (end[c] as f32 - start[c] as f32) * t).round() as u8;
                [mix(0), mix(1), mix(2), 255]
            });
            let (most, _) = error(&bc7_texels(&to_bc7(&block)), &block);
            assert!(most <= 2, "ramp {start:?} to {end:?}: {most} 255ths");
            // BC1 at the same ramp: its 565 endpoints and four colours band it.
            let bc1: [[u8; 4]; 16] = bc1_texels(&encode_bc1_for_test(&block));
            assert!(error(&bc1, &block).0 > most, "BC1 bands the ramp more than BC7");
        }
    }

    /// The disc's opaque CMPR blocks: BC7 of their console texels within a few 255ths, nearer than BC1's thirds on average.
    #[test]
    fn bc7_comes_near_the_console_colours() {
        let mut g = Texels(99);
        let (mut bc7_sum, mut bc1_sum) = (0f64, 0f64);
        let mut worst = 0u32;
        for _ in 0..400 {
            let mut b: [u8; 8] = std::array::from_fn(|_| g.byte());
            let (c0, c1) = (u16::from_le_bytes([b[0], b[1]]), u16::from_le_bytes([b[2], b[3]]));
            if c0 <= c1 {
                b[0..2].copy_from_slice(&c1.max(1).to_le_bytes());
                b[2..4].copy_from_slice(&c0.min(c1.max(1) - 1).to_le_bytes());
            }
            let console = cmpr_texels(&b);
            let (most, rms) = error(&bc7_texels(&to_bc7(&console)), &console);
            worst = worst.max(most);
            bc7_sum += rms;
            bc1_sum += error(&bc1_texels(&to_bc1(&b)), &console).1;
        }
        // Measured: 15 at the worst of 400 random blocks (whose four colours lie far apart), and a mean error under
        // two fifths of BC1's.
        assert!(worst <= 16, "the worst block: {worst}");
        assert!(bc7_sum < bc1_sum * 0.45, "BC7 {bc7_sum} against BC1 {bc1_sum}");
    }

    #[test]
    fn bc7_keeps_alpha_in_mode_6() {
        let block: [[u8; 4]; 16] = std::array::from_fn(|i| [90, 120, 150, (i * 17) as u8]);
        let out = to_bc7(&block);
        assert_eq!(out[0].trailing_zeros(), 6, "a block with alpha is mode 6");
        // Sixteen even steps of alpha against BC7's sixteen weights, which are not even: within four 255ths.
        assert!(error(&bc7_texels(&out), &block).0 <= 4);
    }

    #[test]
    fn bc7_levels_repeat_their_edges() {
        let level: Vec<[u8; 4]> = (0..6).map(|i| [i * 40, 0, 0, 255]).collect();
        let mut out = Vec::new();
        bc7_blocks(&level, 3, 2, &mut out);
        assert_eq!(out.len(), BC7_BLOCK);
        let t = bc7_texels(&out);
        assert_eq!(t[3][0], t[2][0], "the column past the edge repeats the last");
        assert_eq!(t[12][0], t[4][0], "the rows past the edge repeat the last");
    }

    /// A BC1 block of a level's texels the way texture.rs encode_blocks makes one (end points along the main axis), for
    /// the banding comparison.
    fn encode_bc1_for_test(block: &[[u8; 4]; 16]) -> [u8; BC1_BLOCK] {
        let to565 = |c: [u8; 4]| -> u16 { ((c[0] as u16 >> 3) << 11) | ((c[1] as u16 >> 2) << 5) | (c[2] as u16 >> 3) };
        let luma = |c: [u8; 4]| c[0] as u32 * 3 + c[1] as u32 * 6 + c[2] as u32;
        let (lo, hi) = block.iter().fold((block[0], block[0]), |(lo, hi), &t| (if luma(t) < luma(lo) { t } else { lo }, if luma(t) > luma(hi) { t } else { hi }));
        let (mut c0, mut c1) = (to565(hi), to565(lo));
        if c0 < c1 {
            std::mem::swap(&mut c0, &mut c1);
        }
        let palette: [[i32; 3]; 4] = {
            let w5 = |v: u16| ((v << 3) | (v >> 2)) as i32;
            let w6 = |v: u16| ((v << 2) | (v >> 4)) as i32;
            let a = [w5(c0 >> 11), w6(c0 >> 5 & 63), w5(c0 & 31)];
            let b = [w5(c1 >> 11), w6(c1 >> 5 & 63), w5(c1 & 31)];
            [a, b, std::array::from_fn(|c| (2 * a[c] + b[c] + 1) / 3), std::array::from_fn(|c| (a[c] + 2 * b[c] + 1) / 3)]
        };
        let mut indices = 0u32;
        for (i, t) in block.iter().enumerate() {
            let d = |p: &[i32; 3]| (0..3).map(|c| (t[c] as i32 - p[c]).pow(2)).sum::<i32>();
            let best = (0..4).min_by_key(|&k| d(&palette[k])).unwrap() as u32;
            indices |= best << (2 * i);
        }
        let mut out = [0u8; BC1_BLOCK];
        out[0..2].copy_from_slice(&c0.to_le_bytes());
        out[2..4].copy_from_slice(&c1.to_le_bytes());
        out[4..8].copy_from_slice(&indices.to_le_bytes());
        out
    }
}

#[cfg(test)]
#[path = "block_forms_tests.rs"]
mod tests;
