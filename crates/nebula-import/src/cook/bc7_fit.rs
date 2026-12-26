//! BC7's fit of a block (block_forms.rs `to_bc7`): each subset's endpoints from the texels' extremes along their main
//! axis, then indices and endpoints refitted in turn (least squares), every p-bit choice tried at each step.
//!
//! Nearly every texel of a computer's import passes here, so it is written for speed, and every step gives the bits the
//! plain rule gives (bc7_fit_tests.rs `plain` is that rule, and the two are compared there): a block fitted another way
//! would be another game.pak. The floats are IEEE singles in the rule's own order; what is summed in whole numbers here
//! (the least squares' sums) is exact in both.

use super::{bc7_mix, bc7_widen, ANCHORS2, BC7_BLOCK, PARTITIONS2, WEIGHTS3, WEIGHTS4};
use std::sync::OnceLock;

type Texels = [[u8; 4]; 16];

/// How a mode holds a subset's endpoints: a channel's code bits without its p-bit, whether alpha is coded (else it is
/// 255), one p-bit for both endpoints or one each, and the index bits.
struct Form {
    code_bits: u32,
    alpha: bool,
    shared_pbit: bool,
    index_bits: u32,
}

const MODE6: Form = Form { code_bits: 7, alpha: true, shared_pbit: false, index_bits: 4 };
const MODE1: Form = Form { code_bits: 6, alpha: false, shared_pbit: true, index_bits: 3 };

impl Form {
    #[inline(always)]
    fn weights(&self) -> &'static [u32] {
        if self.index_bits == 3 { &WEIGHTS3 } else { &WEIGHTS4 }
    }
    #[inline(always)]
    fn pbits(&self) -> &'static [[usize; 2]] {
        if self.shared_pbit { &[[0, 0], [1, 1]] } else { &[[0, 0], [0, 1], [1, 0], [1, 1]] }
    }
    /// The weight of an index: 64ths of the way, to the nearest (WEIGHTS3, WEIGHTS4), with no table to look in.
    #[inline(always)]
    fn weight(&self, index: i16) -> i16 {
        let (add, by) = if self.index_bits == 3 { (3, 9363) } else { (7, 4370) };
        (((index as u16 * 64 + add) as u32 * by) >> 16) as i16
    }
    #[inline(always)]
    const fn top(&self) -> u32 {
        (1 << self.code_bits) - 1
    }
}

/// One subset's fit: its endpoints' codes (without p-bits), their p-bits, its texels' indices in the subset's order, and
/// the sum of squared errors over them in 8-bit values.
#[derive(Clone, Copy)]
struct Fit {
    codes: [[u8; 4]; 2],
    pbits: [usize; 2],
    indices: [i16; 16],
    error: u32,
}

/// An endpoint in one p-bit: each channel's code and what it widens to.
#[derive(Clone, Copy, Default)]
struct End {
    codes: [f32; 4],
    wide: [f32; 4],
}

/// The codes whose widened values are nearest `value` (0 to 255) with a p-bit: of two as near, the one the scale gives.
/// A channel the form does not code is 255. Written a step at a time over the four channels, which a compiler then takes
/// at once.
#[inline(always)]
fn end_of(value: &[f32; 4], pbit: f32, form: &Form) -> End {
    let (scale, top) = ((form.top() * 2 + 1) as f32, form.top() as f32);
    let six = form.code_bits == 6;
    let mut guess = [0f32; 4];
    for c in 0..4 {
        // Rounded half up: no value is so far under nought that the rule's half away from it would differ, held at 0.
        let at = (value[c] / 255.0 * scale - pbit) / 2.0;
        let at = if at > 0.0 { at } else { 0.0 };
        // SAFETY: 0 to 127.5.
        let whole = unsafe { at.to_int_unchecked::<i32>() } as f32;
        let near = whole + if at - whole >= 0.5 { 1.0 } else { 0.0 };
        guess[c] = if near < top { near } else { top };
    }
    let mut end = End::default();
    let mut least = [0f32; 4];
    for c in 0..4 {
        (end.codes[c], end.wide[c]) = (guess[c], widened(guess[c], pbit, six));
        least[c] = (end.wide[c] - value[c]).abs();
    }
    for step in [-1.0f32, 1.0] {
        for c in 0..4 {
            let code = guess[c] + step;
            let code = if code > 0.0 { code } else { 0.0 };
            let code = if code < top { code } else { top };
            let wide = widened(code, pbit, six);
            let off = (wide - value[c]).abs();
            let nearer = off < least[c];
            end.codes[c] = if nearer { code } else { end.codes[c] };
            end.wide[c] = if nearer { wide } else { end.wide[c] };
            least[c] = if nearer { off } else { least[c] };
        }
    }
    if !form.alpha {
        (end.codes[3], end.wide[3]) = (0.0, 255.0);
    }
    end
}

/// A code and its p-bit as eight bits: seven widen by the top one repeated below.
#[inline(always)]
fn widened(code: f32, pbit: f32, six: bool) -> f32 {
    let whole = code * 2.0 + pbit;
    if six { whole * 2.0 + if whole >= 64.0 { 1.0 } else { 0.0 } } else { whole }
}

/// A subset's texels, packed: channels in pairs for the distances, a channel at a time for the sums. Places past the
/// last texel hold it again, and `own` leaves out what is found for them.
struct Packed {
    count: usize,
    pairs: [[[i16; 8]; 2]; 4],
    channels: [[i16; 16]; 4],
    points: [[f32; 4]; 16],
    own: [[u32; 4]; 4],
}

impl Packed {
    #[inline(always)]
    fn of(texels: &Texels, members: u16, alpha: bool) -> Packed {
        let count = members.count_ones() as usize;
        let mut p = Packed { count, pairs: [[[0; 8]; 2]; 4], channels: [[0; 16]; 4], points: [[0.0; 4]; 16], own: [[0; 4]; 4] };
        let (mut left, mut texel) = (members, [0u8; 4]);
        for k in 0..16 {
            if left != 0 {
                texel = texels[left.trailing_zeros() as usize];
                left &= left - 1;
                p.own[k / 4][k % 4] = u32::MAX;
            }
            for c in 0..4 {
                p.pairs[k / 4][c / 2][(k % 4) * 2 + c % 2] = i16::from(texel[c]);
                // What the endpoints are fitted to: 255 where alpha is not coded.
                let v = if c < 3 || alpha { texel[c] } else { 255 };
                p.channels[c][k] = i16::from(v);
                p.points[k][c] = f32::from(v);
            }
        }
        p
    }
}

/// The colours between two widened endpoints, one a weight, their channels in pairs, each pair four times over.
type Palette = [[[i16; 8]; 2]; 16];

#[inline(always)]
fn palette_of(ends: [&[f32; 4]; 2], weights: &[u32]) -> Palette {
    let (mut from, mut to) = ([[0i16; 8]; 2], [[0i16; 8]; 2]);
    for half in 0..2 {
        for k in 0..8 {
            from[half][k] = ends[0][half * 2 + k % 2] as i16;
            to[half][k] = ends[1][half * 2 + k % 2] as i16;
        }
    }
    let mut out = [[[0i16; 8]; 2]; 16];
    for (entry, &w) in out.iter_mut().zip(weights) {
        let w = w as i16;
        for half in 0..2 {
            for k in 0..8 {
                entry[half][k] = ((64 - w) * from[half][k] + w * to[half][k] + 32) >> 6;
            }
        }
    }
    out
}

/// The indices nearest a subset's texels, the first of those as near (0 past its last texel), and their squared error.
type Assigned = ([i16; 16], u32);

/// The two inner loops, in the instructions every processor of a kind has. `plain` below is what they do.
#[cfg(target_arch = "x86_64")]
mod lanes {
    use super::{Assigned, Packed};
    use std::arch::x86_64::*;

    #[inline(always)]
    fn load(v: &[i16; 8]) -> __m128i {
        // SAFETY: SSE2 is every x86-64's, and the load is of the array's 16 bytes, wherever they lie.
        unsafe { _mm_loadu_si128(v.as_ptr().cast()) }
    }

    #[inline(always)]
    pub fn assign(p: &Packed, palette: &[[[i16; 8]; 2]]) -> Assigned {
        // Four texels at a time: sixteen times each squared distance, the colour's number in the low four bits, as the low
        // bits of a float of 2^23 and up, whose order is theirs: SSE2 has a least of floats and none of 32-bit integers.
        // The largest is 16 x 4 x 255 x 255 + 15, under 2^23.
        const FLOAT: i32 = 0x4B00_0000;
        // SAFETY: SSE2 is every x86-64's, and the loads and the store are of whole arrays.
        unsafe {
            let (mut total, mut found) = (_mm_setzero_si128(), [_mm_setzero_si128(); 4]);
            for (group, texels) in p.pairs.iter().enumerate().take(p.count.div_ceil(4)) {
                let (rg, ba) = (load(&texels[0]), load(&texels[1]));
                let mut least = _mm_set1_ps(f32::MAX);
                for (k, colour) in palette.iter().enumerate() {
                    let x = _mm_sub_epi16(rg, load(&colour[0]));
                    let y = _mm_sub_epi16(ba, load(&colour[1]));
                    let d = _mm_add_epi32(_mm_madd_epi16(x, x), _mm_madd_epi16(y, y));
                    least = _mm_min_ps(least, _mm_castsi128_ps(_mm_or_si128(_mm_slli_epi32::<4>(d), _mm_set1_epi32(FLOAT | k as i32))));
                }
                let own = _mm_loadu_si128(p.own[group].as_ptr().cast());
                let v = _mm_and_si128(_mm_xor_si128(_mm_castps_si128(least), _mm_set1_epi32(FLOAT)), own);
                total = _mm_add_epi32(total, _mm_srli_epi32::<4>(v));
                found[group] = _mm_and_si128(v, _mm_set1_epi32(15));
            }
            let total = _mm_add_epi32(total, _mm_shuffle_epi32::<0b01_00_11_10>(total));
            let total = _mm_add_epi32(total, _mm_shuffle_epi32::<0b10_11_00_01>(total));
            let mut indices = [0i16; 16];
            _mm_storeu_si128(indices.as_mut_ptr().cast(), _mm_packs_epi32(found[0], found[1]));
            _mm_storeu_si128(indices.as_mut_ptr().add(8).cast(), _mm_packs_epi32(found[2], found[3]));
            (indices, _mm_cvtsi128_si32(total) as u32)
        }
    }

    #[inline(always)]
    pub fn dot(a: &[i16; 16], b: &[i16; 16]) -> i32 {
        // SAFETY: as above.
        unsafe {
            let at = |v: &[i16; 16], k: usize| _mm_loadu_si128(v.as_ptr().add(k).cast());
            let sum = _mm_add_epi32(_mm_madd_epi16(at(a, 0), at(b, 0)), _mm_madd_epi16(at(a, 8), at(b, 8)));
            let sum = _mm_add_epi32(sum, _mm_shuffle_epi32::<0b01_00_11_10>(sum));
            _mm_cvtsi128_si32(_mm_add_epi32(sum, _mm_shuffle_epi32::<0b10_11_00_01>(sum)))
        }
    }
}

#[cfg(target_arch = "aarch64")]
mod lanes {
    use super::{Assigned, Packed};
    use std::arch::aarch64::*;

    #[inline(always)]
    pub fn assign(p: &Packed, palette: &[[[i16; 8]; 2]]) -> Assigned {
        // SAFETY: NEON is every 64-bit ARM's, and the loads and the stores are of whole arrays.
        unsafe {
            let (mut total, mut indices) = (0u32, [0i16; 16]);
            for (group, texels) in p.pairs.iter().enumerate().take(p.count.div_ceil(4)) {
                let (rg, ba) = (vld1q_s16(texels[0].as_ptr()), vld1q_s16(texels[1].as_ptr()));
                // Four texels at a time: sixteen times each squared distance, the colour's number in the low four bits.
                let mut least = vdupq_n_u32(u32::MAX);
                for (k, colour) in palette.iter().enumerate() {
                    let x = vsubq_s16(rg, vld1q_s16(colour[0].as_ptr()));
                    let y = vsubq_s16(ba, vld1q_s16(colour[1].as_ptr()));
                    let x = vpaddq_s32(vmull_s16(vget_low_s16(x), vget_low_s16(x)), vmull_high_s16(x, x));
                    let y = vpaddq_s32(vmull_s16(vget_low_s16(y), vget_low_s16(y)), vmull_high_s16(y, y));
                    let d = vreinterpretq_u32_s32(vaddq_s32(x, y));
                    least = vminq_u32(least, vorrq_u32(vshlq_n_u32::<4>(d), vdupq_n_u32(k as u32)));
                }
                let v = vandq_u32(least, vld1q_u32(p.own[group].as_ptr()));
                total += vaddvq_u32(vshrq_n_u32::<4>(v));
                vst1_s16(indices.as_mut_ptr().add(group * 4), vreinterpret_s16_u16(vmovn_u32(vandq_u32(v, vdupq_n_u32(15)))));
            }
            (indices, total)
        }
    }

    #[inline(always)]
    pub fn dot(a: &[i16; 16], b: &[i16; 16]) -> i32 {
        super::plain::dot(a, b) // the compiler's own NEON is as good
    }
}

#[cfg(not(any(target_arch = "x86_64", target_arch = "aarch64")))]
use plain as lanes;

/// The same in plain arithmetic: what a processor of another kind runs, and what the others are held to.
#[cfg_attr(target_arch = "x86_64", allow(dead_code))]
mod plain {
    use super::{Assigned, Packed};

    #[cfg_attr(target_arch = "aarch64", allow(dead_code))]
    pub fn assign(p: &Packed, palette: &[[[i16; 8]; 2]]) -> Assigned {
        let (mut indices, mut total) = ([0i16; 16], 0u32);
        for (k, index) in indices.iter_mut().enumerate().take(p.count) {
            let texel = |c: usize| i32::from(p.pairs[k / 4][c / 2][k % 4 * 2 + c % 2]);
            let off = |colour: &[[i16; 8]; 2]| -> u32 { (0..4).map(|c| (texel(c) - i32::from(colour[c / 2][c % 2])).pow(2) as u32).sum() };
            let (least, number) = palette.iter().enumerate().map(|(n, colour)| (off(colour), n)).min().expect("a colour");
            (*index, total) = (number as i16, total + least);
        }
        (indices, total)
    }

    #[inline(always)]
    pub fn dot(a: &[i16; 16], b: &[i16; 16]) -> i32 {
        a.iter().zip(b).map(|(&a, &b)| i32::from(a) * i32::from(b)).sum()
    }
}

/// Where a form holds a value exactly: two codes near it and a weight between them that mixes to it. By p-bit choice,
/// weight and value; `NOWHERE` where there are none.
struct Exact(Vec<[u8; 2]>);

const NOWHERE: [u8; 2] = [u8::MAX; 2];

impl Exact {
    fn of(form: &'static Form) -> &'static Exact {
        static HELD: [OnceLock<Exact>; 2] = [OnceLock::new(), OnceLock::new()];
        HELD[usize::from(form.alpha)].get_or_init(|| {
            let wide = |code: u32, pbit: usize| bc7_widen(code << 1 | pbit as u32, form.code_bits + 1);
            let mut held = Vec::with_capacity(form.pbits().len() * form.weights().len() * 256);
            for pbits in form.pbits() {
                for &w in form.weights() {
                    for value in 0..256u32 {
                        let near = end_of(&[value as f32; 4], pbits[0] as f32, form).codes[0] as u32;
                        let codes = || near.saturating_sub(2)..=(near + 2).min(form.top());
                        let found = codes().flat_map(|a| codes().map(move |b| (a, b))).find(|&(a, b)| bc7_mix(wide(a, pbits[0]), wide(b, pbits[1]), w) == value);
                        held.push(found.map_or(NOWHERE, |(a, b)| [a as u8, b as u8]));
                    }
                }
            }
            Exact(held)
        })
    }
}

/// A subset of one colour exactly, where the form holds it (an endpoint's p-bit is shared by its channels, so one endpoint
/// alone holds only colours whose channels share a parity).
fn flat(colour: [u8; 4], form: &'static Form) -> Option<Fit> {
    if !form.alpha && colour[3] != 255 {
        return None;
    }
    let channels = if form.alpha { 4 } else { 3 };
    let weights = form.weights().len();
    Exact::of(form).0.chunks_exact(256).enumerate().find(|(_, of)| (0..channels).all(|c| of[usize::from(colour[c])] != NOWHERE)).map(|(n, of)| {
        let mut codes = [[0u8; 4]; 2];
        for c in 0..channels {
            [codes[0][c], codes[1][c]] = of[usize::from(colour[c])];
        }
        Fit { codes, pbits: form.pbits()[n / weights], indices: [(n % weights) as i16; 16], error: 0 }
    })
}

/// The subset's extremes along its main axis.
#[inline(never)]
fn extremes(p: &Packed, alpha: bool) -> [[f32; 4]; 2] {
    let points = &p.points[..p.count];
    let n = p.count as f32;
    let mut mean = [0f32; 4];
    for point in points {
        for c in 0..4 {
            mean[c] += point[c] / n;
        }
    }
    let mut cov = [[0f32; 4]; 4];
    for point in points {
        let off: [f32; 4] = std::array::from_fn(|c| point[c] - mean[c]);
        for a in 0..4 {
            for b in 0..4 {
                cov[a][b] += off[a] * off[b];
            }
        }
    }
    let mut axis = [1f32, 1.0, 1.0, if alpha { 1.0 } else { 0.0 }];
    for _ in 0..8 {
        // cov is even about its diagonal: its rows by one element of the axis at a time are the columns' sums in order.
        let mut next = [0f32; 4];
        for b in 0..4 {
            for a in 0..4 {
                next[a] += cov[b][a] * axis[b];
            }
        }
        let scale = next.iter().fold(0f32, |m, v| if v.abs() > m { v.abs() } else { m });
        if scale <= f32::EPSILON {
            break;
        }
        axis = next.map(|v| v / scale);
    }
    let (mut low, mut high) = (f32::MAX, f32::MIN);
    for point in points {
        let t: f32 = (0..4).map(|c| (point[c] - mean[c]) * axis[c]).sum();
        low = low.min(t);
        high = high.max(t);
    }
    if p.count <= 1 || high - low <= f32::EPSILON {
        return [p.points[0]; 2];
    }
    let norm = axis.iter().map(|v| v * v).sum::<f32>().max(f32::EPSILON);
    [low, high].map(|t| std::array::from_fn(|c| mean[c] + axis[c] * t / norm))
}

/// How many times indices and endpoints are refitted in turn.
const ROUNDS: usize = 8;
/// How far the first endpoints are drawn apart, of their distance: BC7's weights are not even, and texels between the
/// extremes often fall nearer its weights from ends a little beyond them.
const REACHES: [f32; 3] = [0.0, 0.125, 0.25];

/// The subset of the texels in `members` (a bit each) fitted in mode 6's form or mode 1's: a function for each, its form's
/// numbers in the code.
fn fit<const MODE: u32>(texels: &Texels, members: u16) -> Fit {
    let form = if MODE == 6 { &MODE6 } else { &MODE1 };
    let first = texels[members.trailing_zeros() as usize & 15];
    if (0..16).all(|i| members >> i & 1 == 0 || texels[i] == first) {
        if let Some(fit) = flat(first, form) {
            return fit;
        }
    }
    let p = Packed::of(texels, members, form.alpha);
    let weights = form.weights();
    let sums: [i32; 4] = std::array::from_fn(|c| p.channels[c][..p.count].iter().map(|&v| i32::from(v)).sum());
    let start = extremes(&p, form.alpha);
    let mut best: Option<Fit> = None;
    // A round is told by its endpoints' codes alone, so one met again, with as many rounds to go or fewer, leads to
    // nothing that was not seen: most fits stand still after two or three.
    let mut met = [(0u128, 0usize); REACHES.len() * ROUNDS];
    let mut rounds = 0;
    for reach in REACHES {
        let mut ends: [[f32; 4]; 2] = std::array::from_fn(|e| {
            std::array::from_fn(|c| {
                let away = (start[e][c] - start[1 - e][c]) * reach * 0.5;
                (start[e][c] + away).clamp(0.0, 255.0)
            })
        });
        for round in 0..ROUNDS {
            let coded = [[end_of(&ends[0], 0.0, form), end_of(&ends[0], 1.0, form)], [end_of(&ends[1], 0.0, form), end_of(&ends[1], 1.0, form)]];
            let mut key = [0u8; 16];
            for (k, byte) in key.iter_mut().enumerate() {
                // SAFETY: a code is 0 to 127.
                *byte = unsafe { coded[k / 8][k / 4 % 2].codes[k % 4].to_int_unchecked::<u8>() };
            }
            let (key, to_go) = (u128::from_ne_bytes(key), ROUNDS - round);
            if met[..rounds].iter().any(|(seen, went)| *seen == key && *went >= to_go) {
                break;
            }
            met[rounds] = (key, to_go);
            rounds += 1;
            let (mut pbits, mut indices, mut error) = ([0usize; 2], [0i16; 16], u32::MAX);
            for &choice in form.pbits() {
                let palette = palette_of([&coded[0][choice[0]].wide, &coded[1][choice[1]].wide], weights);
                let (found, off) = lanes::assign(&p, &palette[..weights.len()]);
                if off < error {
                    (pbits, indices, error) = (choice, found, off);
                }
            }
            if best.is_none_or(|b| error < b.error) {
                let codes = std::array::from_fn(|e| coded[e][pbits[e]].codes.map(|v| v as u8));
                best = Some(Fit { codes, pbits, indices, error });
            }
            if error == 0 {
                return best.expect("a fit");
            }
            // Least squares for both endpoints, channel by channel, at the indices just found: in 64ths, which hold every
            // sum exactly. (Past the last texel the index is 0, and so its weight.)
            let share: [i16; 16] = std::array::from_fn(|k| form.weight(indices[k]));
            let (along, square) = (lanes::dot(&share, &[1; 16]), lanes::dot(&share, &share));
            let to: [i32; 4] = std::array::from_fn(|c| lanes::dot(&share, &p.channels[c]));
            let bb = square as f32 / 4096.0;
            let ab = (64 * along - square) as f32 / 4096.0;
            let aa = (4096 * p.count as i32 - 128 * along + square) as f32 / 4096.0;
            let det = aa * bb - ab * ab;
            if det.abs() <= 1e-6 {
                break;
            }
            let bx = to.map(|t| t as f32 / 64.0);
            let ax: [f32; 4] = std::array::from_fn(|c| (64 * sums[c] - to[c]) as f32 / 64.0);
            // A channel that is not coded is fitted too and never read (end_of).
            ends[0] = std::array::from_fn(|c| ((bb * ax[c] - ab * bx[c]) / det).clamp(0.0, 255.0));
            ends[1] = std::array::from_fn(|c| ((aa * bx[c] - ab * ax[c]) / det).clamp(0.0, 255.0));
        }
    }
    best.expect("a fit")
}

impl Fit {
    /// Its endpoints swapped and its indices turned round where its anchor texel's index has its top bit set: the anchor's
    /// index is written without it.
    fn anchored(mut self, anchor: usize, form: &Form) -> Fit {
        if self.indices[anchor] >> (form.index_bits - 1) != 0 {
            self.codes.swap(0, 1);
            self.pbits.swap(0, 1);
            self.indices = self.indices.map(|i| (1 << form.index_bits) - 1 - i);
        }
        self
    }
}

/// Bits written up from the first.
struct Bits {
    bits: u128,
    at: u32,
}

impl Bits {
    fn put(&mut self, value: u32, count: u32) {
        debug_assert!(value >> count == 0, "a field wider than its bits");
        self.bits |= u128::from(value) << self.at;
        self.at += count;
    }
    fn block(self) -> [u8; BC7_BLOCK] {
        debug_assert_eq!(self.at, 128, "a BC7 block is 128 bits");
        self.bits.to_le_bytes()
    }
}

fn mode6(texels: &Texels) -> (u32, [u8; BC7_BLOCK]) {
    let fit = fit::<6>(texels, u16::MAX).anchored(0, &MODE6);
    let mut w = Bits { bits: 1 << 6, at: 7 };
    for c in 0..4 {
        w.put(u32::from(fit.codes[0][c]), 7);
        w.put(u32::from(fit.codes[1][c]), 7);
    }
    w.put(fit.pbits[0] as u32, 1);
    w.put(fit.pbits[1] as u32, 1);
    for (i, &index) in fit.indices.iter().enumerate() {
        w.put(index as u32, if i == 0 { 3 } else { 4 });
    }
    (fit.error, w.block())
}

/// The texels of each partition's second subset, a bit each.
const SECONDS: [u16; 64] = {
    let mut out = [0u16; 64];
    let mut part = 0;
    while part < 64 {
        let mut i = 0;
        while i < 16 {
            out[part] |= (PARTITIONS2[part][i] as u16) << i;
            i += 1;
        }
        part += 1;
    }
    out
};

/// The partitions to try in mode 1: those that split the block nearest as its two colours do (two means over the
/// texels, started at the ends of their main axis), the four with the fewest texels on the other side.
fn partitions(texels: &Texels) -> [usize; 4] {
    let points: [[f32; 3]; 16] = std::array::from_fn(|i| std::array::from_fn(|c| f32::from(texels[i][c])));
    let light = points.map(|p| p[0] * 0.3 + p[1] * 0.59 + p[2] * 0.11);
    let (mut low, mut high) = (0, 0);
    for i in 0..16 {
        low = if light[i] < light[low] { i } else { low };
        high = if light[i] > light[high] { i } else { high };
    }
    let mut centres = [points[low], points[high]];
    let mut labels = 0u16;
    for round in 0..4 {
        let mut now = 0u16;
        for (i, p) in points.iter().enumerate() {
            let off = |centre: &[f32; 3]| {
                let d: [f32; 3] = std::array::from_fn(|c| (p[c] - centre[c]) * (p[c] - centre[c]));
                d[0] + d[1] + d[2]
            };
            now |= u16::from(off(&centres[1]) < off(&centres[0])) << i;
        }
        // The same sides give the same means, and those the same sides again.
        if round > 0 && now == labels {
            break;
        }
        labels = now;
        for (centre, side) in centres.iter_mut().zip([!labels, labels]) {
            if side == 0 {
                continue;
            }
            let mut sum = [0u32; 3];
            for (i, texel) in texels.iter().enumerate() {
                for c in 0..3 {
                    sum[c] += u32::from(texel[c]) * u32::from(side >> i & 1);
                }
            }
            *centre = sum.map(|s| s as f32 / side.count_ones() as f32);
        }
    }
    // The least four by how many differ, the first of those that differ as much: 5 bits of one over 6 of the other.
    let mut least = [u32::MAX; 4];
    for (part, second) in SECONDS.iter().enumerate() {
        let differ = (second ^ labels).count_ones();
        let mut one = differ.min(16 - differ) << 6 | part as u32;
        for kept in &mut least {
            if one < *kept {
                std::mem::swap(kept, &mut one);
            }
        }
    }
    least.map(|v| (v & 63) as usize)
}

/// Mode 1 in a partition, where it comes nearer than `limit`.
fn mode1(texels: &Texels, partition: usize, limit: u32) -> Option<(u32, [u8; BC7_BLOCK])> {
    let sides = [!SECONDS[partition], SECONDS[partition]];
    // An anchor's place among its subset's texels: the first, and the second subset's by the table.
    let anchor = (sides[1] & ((1u16 << ANCHORS2[partition]) - 1)).count_ones() as usize;
    let first = fit::<1>(texels, sides[0]);
    if first.error >= limit {
        return None;
    }
    let second = fit::<1>(texels, sides[1]);
    if first.error + second.error >= limit {
        return None;
    }
    let fits = [first.anchored(0, &MODE1), second.anchored(anchor, &MODE1)];
    let mut w = Bits { bits: 0b10, at: 2 };
    w.put(partition as u32, 6);
    for c in 0..3 {
        for fit in &fits {
            w.put(u32::from(fit.codes[0][c]), 6);
            w.put(u32::from(fit.codes[1][c]), 6);
        }
    }
    w.put(fits[0].pbits[0] as u32, 1);
    w.put(fits[1].pbits[0] as u32, 1);
    let mut next = [0usize; 2];
    for i in 0..16 {
        let side = usize::from(sides[1] >> i & 1);
        let index = fits[side].indices[next[side]];
        next[side] += 1;
        w.put(index as u32, if i == 0 || i == usize::from(ANCHORS2[partition]) { 2 } else { 3 });
    }
    Some((fits[0].error + fits[1].error, w.block()))
}

/// A 4x4 block of texels (row by row) as BC7: mode 6, or mode 1 where the block is opaque and that comes nearer.
pub fn to_bc7(texels: &[[u8; 4]; 16]) -> [u8; BC7_BLOCK] {
    let mut best = mode6(texels);
    if best.0 > 0 && texels.iter().all(|t| t[3] == 255) {
        for partition in partitions(texels) {
            if let Some(nearer) = mode1(texels, partition, best.0) {
                best = nearer;
            }
        }
    }
    best.1
}

#[cfg(test)]
#[path = "bc7_fit_tests.rs"]
mod tests;
