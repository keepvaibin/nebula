//! The BC7 fit held to its plain rule: `plain` is the encoder every game.pak of v2.0.0 was made with, step by step as it
//! was first written, and the fast one gives its blocks, byte for byte.

use super::super::*;
use super::{end_of, lanes, palette_of, to_bc7, Packed, MODE1, MODE6};

/// The rule. Never made faster, never changed: a game.pak is the same bytes on every machine and from every version.
mod plain {
    use super::super::super::*;

    /// A value's code and what it widens to, for the test of the codes alone.
    pub fn code_and_wide(value: f32, pbit: u32, code_bits: u32) -> (u32, u32) {
        let form = FitForm { code_bits, alpha: true, shared_pbit: false, index_bits: 4 };
        let code = bc7_code(value, pbit, form);
        (code, bc7_endpoint(code, pbit, form))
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
}

/// A small linear congruential generator: the same texels every run.
struct Dice(u32);

impl Dice {
    fn byte(&mut self) -> u8 {
        self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
        (self.0 >> 24) as u8
    }
    fn below(&mut self, n: u32) -> u32 {
        (u32::from(self.byte()) << 8 | u32::from(self.byte())) % n
    }
    fn colour(&mut self, alpha: bool) -> [u8; 4] {
        [self.byte(), self.byte(), self.byte(), if alpha { self.byte() } else { 255 }]
    }
    /// The nth block: noise, one colour, two, a slope, a slope with grain, a console block, a few near colours, and each
    /// with alpha too.
    fn block(&mut self, n: u32) -> [[u8; 4]; 16] {
        let alpha = n / 8 % 3 == 2;
        let (a, b) = (self.colour(alpha), self.colour(alpha));
        let mix = |t: u32, of: u32| -> [u8; 4] { std::array::from_fn(|c| ((u32::from(a[c]) * (of - t) + u32::from(b[c]) * t + of / 2) / of) as u8) };
        let near = |dice: &mut Dice, t: [u8; 4], most: u32| -> [u8; 4] {
            std::array::from_fn(|c| if c == 3 && !alpha { 255 } else { (i32::from(t[c]) + dice.below(2 * most + 1) as i32 - most as i32).clamp(0, 255) as u8 })
        };
        match n % 8 {
            0 => std::array::from_fn(|_| self.colour(alpha)),
            1 => [a; 16],
            2 => {
                let picks = self.below(0x1_0000);
                std::array::from_fn(|i| if picks >> i & 1 == 0 { a } else { b })
            }
            3 => {
                let (x, y) = (1 + self.below(6), 1 + self.below(6));
                std::array::from_fn(|i| mix(i as u32 % 4 * x + i as u32 / 4 * y, 3 * (x + y)))
            }
            4 => {
                let most = 1 + self.below(12);
                std::array::from_fn(|i| near(self, mix(i as u32, 15), most))
            }
            5 => {
                let mut block: [u8; 8] = std::array::from_fn(|_| self.byte());
                if block[1] < block[3] {
                    block.swap(1, 3);
                }
                cmpr_texels(&block).map(|t| [t[0], t[1], t[2], 255])
            }
            6 => std::array::from_fn(|_| near(self, a, 2)),
            _ => {
                let few: [[u8; 4]; 3] = std::array::from_fn(|_| near(self, a, 40));
                std::array::from_fn(|_| few[self.below(3) as usize])
            }
        }
    }
}

/// Every kind of block, the same bytes as the rule's.
#[test]
fn a_block_is_the_plain_rules_block() {
    let mut dice = Dice(2026);
    let mut modes = [0u32; 8];
    for n in 0..if cfg!(debug_assertions) { 6_000 } else { 400_000 } {
        let block = dice.block(n);
        let fast = to_bc7(&block);
        assert_eq!(fast, plain::to_bc7(&block), "block {n}: {block:?}");
        modes[fast[0].trailing_zeros() as usize] += 1;
    }
    assert!(modes[1] > 500 && modes[6] > 500, "both modes are met: {modes:?}");
}

/// Every one-colour block of a grey, and of its three channels a parity apart.
#[test]
fn one_colour_is_the_plain_rules_block() {
    for v in 0..=255u8 {
        for colour in [[v, v, v, 255], [v, v ^ 1, v, 255], [v, 255 - v, v / 2, 255], [v, v, v, v], [v ^ 1, v, 255 - v, v]] {
            assert_eq!(to_bc7(&[colour; 16]), plain::to_bc7(&[colour; 16]), "{colour:?}");
        }
    }
}

/// An endpoint's codes at every 64th of a value, where the rounding and the ties lie, and at the floats beside them.
#[test]
fn an_endpoint_takes_the_plain_rules_codes() {
    for form in [&MODE6, &MODE1] {
        for pbit in 0..2u32 {
            for step in 0..=255 * 64u32 {
                let v = step as f32 / 64.0;
                for v in [f32::from_bits(v.to_bits().saturating_sub(1)), v, f32::from_bits(v.to_bits() + 1)].map(|v| v.clamp(0.0, 255.0)) {
                    let (code, wide) = plain::code_and_wide(v, pbit, form.code_bits);
                    let end = end_of(&[v; 4], pbit as f32, form);
                    assert_eq!((end.codes[1] as u32, end.wide[1] as u32), (code, wide), "{v} with p-bit {pbit} at {} bits", form.code_bits);
                }
            }
        }
    }
}

/// This processor's instructions give what plain arithmetic gives, for a subset's own texels and no other.
#[test]
fn the_nearest_colours_are_plain_arithmetics() {
    let mut dice = Dice(5);
    for n in 0..4_000 {
        let block = dice.block(n);
        let form = if n % 2 == 0 { &MODE6 } else { &MODE1 };
        let ends = [dice.colour(true), dice.colour(true)].map(|e| e.map(f32::from));
        let palette = palette_of([&ends[0], &ends[1]], form.weights());
        let colours = &palette[..form.weights().len()];
        let members = 1 | dice.below(0x1_0000) as u16;
        let packed = Packed::of(&block, members, true);
        assert_eq!(lanes::assign(&packed, colours), super::plain::assign(&packed, colours), "block {n}");
        let [a, b]: [[i16; 16]; 2] = std::array::from_fn(|_| std::array::from_fn(|_| i16::from(dice.byte())));
        assert_eq!(lanes::dot(&a, &b), super::plain::dot(&a, &b));
    }
}

#[test]
fn a_weight_is_the_tables() {
    for form in [&MODE6, &MODE1] {
        for (k, &w) in form.weights().iter().enumerate() {
            assert_eq!(form.weight(k as i16), w as i16);
        }
    }
}

/// The rate of both, for the reports: `cargo test --release -- --ignored --nocapture the_rate_of_the_fit`.
/// NEBULA_BLOCKS: a file of a disc's own blocks (64 bytes each, row by row) to take in place of made ones.
#[test]
#[ignore = "a measure, not a check"]
fn the_rate_of_the_fit() {
    let mut dice = Dice(77);
    let kinds: Vec<Vec<[[u8; 4]; 16]>> = match std::env::var("NEBULA_BLOCKS") {
        Ok(path) => {
            let bytes = std::fs::read(path).unwrap();
            vec![bytes.chunks_exact(64).map(|b| std::array::from_fn(|i| [b[i * 4], b[i * 4 + 1], b[i * 4 + 2], b[i * 4 + 3]])).collect()]
        }
        Err(_) => (0..8).map(|kind| (0..5_000).map(|n| dice.block(n * 8 + kind)).collect()).collect(),
    };
    for (kind, of) in kinds.iter().enumerate() {
        let time = |f: &dyn Fn(&[[u8; 4]; 16]) -> [u8; 16]| {
            let start = std::time::Instant::now();
            let blocks: Vec<[u8; 16]> = of.iter().map(f).collect();
            (start.elapsed().as_secs_f64() * 1e9 / of.len() as f64, blocks)
        };
        let (fast, plain) = (time(&|b| to_bc7(b)), time(&|b| plain::to_bc7(b)));
        assert!(fast.1 == plain.1, "kind {kind}: other blocks");
        println!("kind {kind}: {} blocks, {:.0} ns each, the rule {:.0}: {:.1} times", of.len(), fast.0, plain.0, plain.0 / fast.0);
    }
}
