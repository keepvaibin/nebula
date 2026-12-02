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
//! Which form a store holds is the device's that cooks it (`device_form`): ASTC on phones and tablets, BC1 elsewhere.
//! `bc1_texels` and `astc_texels` decode a block as the GPU does, in 8-bit values (the run time's expand_record_level
//! decodes the same way for a GPU that samples neither form).

use std::cell::RefCell;
use std::collections::HashMap;

/// A record's block form (nebula_cooked_texture.h layouts).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum BlockForm {
    Bc1,
    Astc,
}

/// The block form of a store this build cooks: what its device's GPU samples.
pub const fn device_form() -> BlockForm {
    if cfg!(any(target_os = "android", target_os = "ios")) {
        BlockForm::Astc
    } else {
        BlockForm::Bc1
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

#[cfg(test)]
#[path = "block_forms_tests.rs"]
mod tests;
