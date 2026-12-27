// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The arithmetic of undither.rs over whole pictures.
//!
//! A picture is held a channel at a time and worked through a row at a time, so a processor does four or eight texels at
//! once; what a step needs no more is let go. Every texel gets the same operations in the same order as the plain rule,
//! which goes texel by texel and stands in the tests (undither_plain.rs): the same numbers, in less than half the time.

use super::{under, AGAIN, C3, DETAIL, DETAIL_SHARE, FAINT, HEIGHT, LEAST, LINE, OTHER, OVER, PAIR, PART, REACH, REST, ROUNDS, RUNS_ON, SHAPE, SLOPE, STANDS_OUT};

/// One number a texel.
pub type Plane = Vec<f32>;
/// Three channels.
pub type Colour = [Plane; 3];

/// A picture's extent, and whether it goes on past its edges into its other side (a repeat) or ends there.
#[derive(Clone, Copy)]
pub struct Field {
    size: [usize; 2],
    again: [bool; 2],
    /// The processor has lanes for eight texels (AVX, which not every one has).
    #[cfg(target_arch = "x86_64")]
    eight: bool,
}

/// A step over a whole picture, compiled twice from one text: for every processor, and for eight lanes. No operation is
/// fused or left out in either, so both give the same numbers.
macro_rules! by_lanes {
    ($($(#[$about:meta])* $see:vis fn $name:ident / $eight:ident / $plain:ident(&self, $($a:ident: $t:ty),*) -> $r:ty;)*) => {
        impl Field {
            $(
                $(#[$about])*
                $see fn $name(&self, $($a: $t),*) -> $r {
                    #[cfg(target_arch = "x86_64")]
                    if self.eight {
                        // SAFETY: `new` asked the processor.
                        return unsafe { self.$eight($($a),*) };
                    }
                    self.$plain($($a),*)
                }

                #[cfg(target_arch = "x86_64")]
                #[target_feature(enable = "avx")]
                unsafe fn $eight(&self, $($a: $t),*) -> $r {
                    self.$plain($($a),*)
                }
            )*
        }
    };
}

by_lanes! {
    /// `d` (in steps) without its dither.
    pub fn clean / clean_eight / clean_plain(&self, d: Colour, bound: f32) -> Colour;
    /// The sum of the texels `taps` names about each, each by its share.
    fn gather / gather_eight / gather_plain(&self, a: &[f32], taps: &[([isize; 2], f32)]) -> Plane;
    /// The mean over the 2 r + 1 texels a way about each.
    fn mean / mean_eight / mean_plain(&self, a: &[f32], r: usize) -> Plane;
    /// `a` turned by a pattern of eight texels a way.
    fn turned / turned_eight / turned_plain(&self, a: &[f32], by: &dyn Fn(usize, usize) -> f32) -> Plane;
    /// The checker of single texels in `d`: what turns its sign from each texel to the next, as high as it stands about each
    /// place, where there is far more of it than of the four patterns whose period is an eighth off.
    fn checker / checker_eight / checker_plain(&self, d: &Colour) -> Colour;
    /// The smoothest picture within `bound` of `d`, in steps: its channels are d's.
    ///
    /// Every other texel is settled with its four neighbours, then the ones between: a texel of the one half has all its
    /// neighbours in the other, so a half's texels stand side by side in a plane of their own, and do not wait for each other.
    fn solve / solve_eight / solve_plain(&self, d: &Colour, bound: f32) -> Colour;
    /// Puts the stored picture's own level back into `u`: the mean of what was taken from each block of 4 by 4 texels,
    /// the median of nine blocks (a block that stands off alone is the format's), spread by a cubic B-spline. A soft
    /// painted shape of a step's height, a cheek or a mottled brick, stays.
    fn give_back / give_back_eight / give_back_plain(&self, d: &Colour, u: &mut Colour) -> ();
    /// How far a texel's surroundings hold nothing over a step: of the texels about it that are of its own part of the
    /// picture, few are detail.
    fn ground / ground_eight / ground_plain(&self, d: &[Wide; 3]) -> Plane;
    /// What of `e` is finer than four texels, and the part of that which comes again every four (so every two as well): the
    /// mean of the texels 4 and 8 on, any way, that are of the same part of the picture `d`. Across an edge there is another
    /// ground, whose dither is not this one's; where little of its own part lies about a texel, little is said of it.
    fn comb / comb_eight / comb_plain(&self, d: &[Wide; 3], e: &Colour) -> (Colour, Colour);
}

/// How far to the side any step looks.
const MARGIN: usize = 8;

/// A plane with its rows gone on by MARGIN texels at each end, as the picture goes on past its edges.
struct Wide {
    rows: Plane,
    width: usize,
}

impl Wide {
    /// Row `y`, `by` texels on.
    #[inline(always)]
    fn row(&self, y: usize, by: isize) -> &[f32] {
        &self.rows[(y * (self.width + 2 * MARGIN)).wrapping_add_signed(MARGIN as isize + by)..][..self.width]
    }
}

// f32::max and min ask for NaN as well; there is none here, and these are one instruction.
#[inline(always)]
fn most(a: f32, b: f32) -> f32 {
    if a > b { a } else { b }
}

#[inline(always)]
fn held(v: f32, low: f32, high: f32) -> f32 {
    let v = if v < low { low } else { v };
    if v > high { high } else { v }
}

/// The same with no call: a sum's start, as the standard library has it.
fn nothing() -> f64 {
    std::iter::empty::<f64>().sum()
}

#[inline(always)]
fn less(a: &Colour, b: &Colour) -> Colour {
    [0, 1, 2].map(|k: usize| a[k].iter().zip(&b[k]).map(|(a, b)| a - b).collect())
}

/// a . b
#[inline(always)]
fn dots(a: &Colour, b: &Colour) -> Plane {
    let n = a[0].len();
    let ([a0, a1, a2], [b0, b1, b2]) = ([0, 1, 2].map(|k: usize| &a[k][..n]), [0, 1, 2].map(|k: usize| &b[k][..n]));
    (0..n).map(|i| a0[i] * b0[i] + a1[i] * b1[i] + a2[i] * b2[i]).collect()
}

impl Field {
    pub fn new(size: [usize; 2], again: [bool; 2]) -> Field {
        Field {
            size,
            again,
            #[cfg(target_arch = "x86_64")]
            eight: std::arch::is_x86_feature_detected!("avx"),
        }
    }

    /// The same without the eight lanes, as on a processor that has none.
    #[cfg(test)]
    pub fn plain(self) -> Field {
        Field {
            #[cfg(target_arch = "x86_64")]
            eight: false,
            ..self
        }
    }

    pub fn len(&self) -> usize {
        self.size[0] * self.size[1]
    }

    /// Where a place of an axis lies `by` texels on.
    #[inline(always)]
    fn place(&self, axis: usize, at: usize, by: isize) -> usize {
        let n = self.size[axis] as isize;
        let i = at as isize + by;
        (if self.again[axis] { i.rem_euclid(n) } else { i.clamp(0, n - 1) }) as usize
    }

    #[inline(always)]
    fn widen(&self, a: &[f32]) -> Wide {
        let w = self.size[0];
        let mut rows = Vec::with_capacity((w + 2 * MARGIN) * self.size[1]);
        let left: [usize; MARGIN] = std::array::from_fn(|n| self.place(0, 0, n as isize - MARGIN as isize));
        let right: [usize; MARGIN] = std::array::from_fn(|n| self.place(0, w - 1, n as isize + 1));
        for row in a.chunks_exact(w) {
            rows.extend(left.map(|x| row[x]));
            rows.extend_from_slice(row);
            rows.extend(right.map(|x| row[x]));
        }
        Wide { rows, width: w }
    }

    #[inline(always)]
    fn gather_plain(&self, a: &[f32], taps: &[([isize; 2], f32)]) -> Plane {
        let w = self.size[0];
        let a = self.widen(a);
        let mut out = vec![0.0f32; self.len()];
        for (y, out) in out.chunks_exact_mut(w).enumerate() {
            for &(by, share) in taps {
                for (out, a) in out.iter_mut().zip(a.row(self.place(1, y, by[1]), by[0])) {
                    *out += a * share;
                }
            }
        }
        out
    }

    /// `out` for each row and each of its texels, from this one's colour and that of the texel `by` from it.
    #[inline(always)]
    fn against(&self, a: &[Wide; 3], y: usize, by: [isize; 2], mut out: impl FnMut(usize, C3, C3)) {
        let to = self.place(1, y, by[1]);
        let own = [0, 1, 2].map(|k: usize| a[k].row(y, 0));
        let other = [0, 1, 2].map(|k: usize| a[k].row(to, by[0]));
        for x in 0..self.size[0] {
            out(x, [own[0][x], own[1][x], own[2][x]], [other[0][x], other[1][x], other[2][x]]);
        }
    }

    #[inline(always)]
    fn mean_plain(&self, a: &[f32], r: usize) -> Plane {
        let [w, h] = self.size;
        let mut across = vec![0.0f32; a.len()];
        let mut y = 0;
        while h - y >= 8 {
            self.mean_across::<8>(a, &mut across, y, r);
            y += 8;
        }
        while h - y >= 4 {
            self.mean_across::<4>(a, &mut across, y, r);
            y += 4;
        }
        while y < h {
            self.mean_across::<1>(a, &mut across, y, r);
            y += 1;
        }
        let far = r as isize;
        let share = 1.0 / (2 * r + 1) as f64;
        let mut sum = vec![0.0f64; w];
        for k in -far..=far {
            for (sum, a) in sum.iter_mut().zip(&across[self.place(1, 0, k) * w..][..w]) {
                *sum += f64::from(*a);
            }
        }
        let mut out = vec![0.0f32; a.len()];
        for (y, out) in out.chunks_exact_mut(w).enumerate() {
            if y + 1 < h {
                let (fore, back) = (&across[self.place(1, y + 1, far) * w..][..w], &across[self.place(1, y, -far) * w..][..w]);
                for (((out, sum), fore), back) in out.iter_mut().zip(&mut sum).zip(fore).zip(back) {
                    *out = (*sum * share) as f32;
                    *sum += f64::from(*fore) - f64::from(*back);
                }
            } else {
                out.iter_mut().zip(&sum).for_each(|(out, sum)| *out = (sum * share) as f32);
            }
        }
        out
    }

    /// `mean` along `ROWS` rows from `y` on, side by side: each row's sum goes on from texel to texel.
    #[inline(always)]
    fn mean_across<const ROWS: usize>(&self, a: &[f32], out: &mut [f32], y: usize, r: usize) {
        let w = self.size[0];
        let far = r as isize;
        let share = 1.0 / (2 * r + 1) as f64;
        // The rows on end, gone on at both sides.
        let mut on_end = vec![[0.0f32; ROWS]; w + 2 * MARGIN];
        for n in 0..ROWS {
            let row = &a[(y + n) * w..][..w];
            on_end[MARGIN..][..w].iter_mut().zip(row).for_each(|(to, v)| to[n] = *v);
        }
        for n in 0..MARGIN {
            on_end[n] = on_end[MARGIN + self.place(0, 0, n as isize - MARGIN as isize)];
            on_end[MARGIN + w + n] = on_end[MARGIN + self.place(0, w - 1, n as isize + 1)];
        }
        let mut sum = [nothing(); ROWS];
        for of in &on_end[MARGIN.wrapping_add_signed(-far)..][..2 * r + 1] {
            for n in 0..ROWS {
                sum[n] += f64::from(of[n]);
            }
        }
        let mut means = vec![[0.0f32; ROWS]; w];
        for x in 0..w {
            for n in 0..ROWS {
                means[x][n] = (sum[n] * share) as f32;
            }
            // Past the last texel nothing reads the sum.
            let (fore, back) = (&on_end[(MARGIN + x + 1 + r).min(w + 2 * MARGIN - 1)], &on_end[MARGIN + x - r]);
            for n in 0..ROWS {
                sum[n] += f64::from(fore[n]) - f64::from(back[n]);
            }
        }
        for n in 0..ROWS {
            out[(y + n) * w..][..w].iter_mut().zip(&means).for_each(|(to, of)| *to = of[n]);
        }
    }

    /// The mean the tests are taken over: some 7 texels about each, softly.
    fn about(&self, a: &[f32]) -> Plane {
        self.mean(&self.mean(a, 5), 2)
    }

    /// The mean a checker is looked for over: some 20 texels about each. What comes again stands the clearer over chance the
    /// more texels say so.
    fn wide(&self, a: &[f32]) -> Plane {
        self.mean(&self.mean(a, 7), 3)
    }

    #[inline(always)]
    fn solve_plain(&self, d: &Colour, bound: f32) -> Colour {
        let [w, h] = self.size;
        let half = w / 2;
        // A half's row, with room for the texel past each end.
        let row = |y: usize| y * (half + 2) + 1;
        // The first texel of a row that is in a half.
        let first = |y: usize, n: usize| (y + n) % 2;
        let part = |a: &[f32]| -> [Plane; 2] {
            [0, 1].map(|n| {
                let mut out = vec![0.0f32; (half + 2) * h];
                for (y, a) in a.chunks_exact(w).enumerate() {
                    out[row(y)..][..half].iter_mut().zip(a[first(y, n)..].iter().step_by(2)).for_each(|(to, v)| *to = *v);
                }
                out
            })
        };
        let near: [[Plane; 2]; 4] = {
            let wide = [0, 1, 2].map(|k: usize| self.widen(&d[k]));
            [[1, 0], [-1, 0], [0, 1], [0, -1]].map(|by: [isize; 2]| {
                let mut out = vec![0.0f32; d[0].len()];
                for (y, out) in out.chunks_exact_mut(w).enumerate() {
                    // An edge that ends has no neighbour: its texel is its own there, and weighs nothing.
                    if self.place(1, y, by[1]) != y || by[1] == 0 {
                        self.against(&wide, y, by, |x, a, b| out[x] = under((0..3).fold(0.0, |r, k| most(r, (b[k] - a[k]).abs())), PAIR));
                    }
                    if by[0] != 0 && !self.again[0] {
                        out[if by[0] > 0 { w - 1 } else { 0 }] = 0.0;
                    }
                }
                part(&out)
            })
        };
        let hold = 1.0 / (REACH * REACH);
        let all = [0, 1].map(|n: usize| -> Plane { (0..near[0][n].len()).map(|i| hold + near[0][n][i] + near[1][n][i] + near[2][n][i] + near[3][n][i]).collect() });
        [0, 1, 2].map(|k: usize| {
            let d = part(&d[k]);
            let mut u = d.clone();
            for n in (0..ROUNDS * 2).map(|round| round % 2) {
                let (one, two) = u.split_at_mut(1);
                let (own, other) = if n == 0 { (&mut one[0], &mut two[0]) } else { (&mut two[0], &mut one[0]) };
                for y in 0..h {
                    (other[row(y) - 1], other[row(y) + half]) = (other[row(y) + half - 1], other[row(y)]);
                }
                for y in 0..h {
                    let at = row(y);
                    // The other half's texel after this one has this one's number, or the next where this row's own begins
                    // a texel later.
                    let after = at + first(y, n);
                    let (right, left) = (&other[after..][..half], &other[after - 1..][..half]);
                    let (down, up) = (&other[row(self.place(1, y, 1))..][..half], &other[row(self.place(1, y, -1))..][..half]);
                    let [r, l, b, t] = [0, 1, 2, 3].map(|way: usize| &near[way][n][at..][..half]);
                    let (d, all, u) = (&d[n][at..][..half], &all[n][at..][..half], &mut own[at..][..half]);
                    for i in 0..half {
                        let mean = (hold * d[i] + r[i] * right[i] + l[i] * left[i] + b[i] * down[i] + t[i] * up[i]) / all[i];
                        u[i] = held(u[i] + OVER * (mean - u[i]), d[i] - bound, d[i] + bound);
                    }
                }
            }
            let mut out = vec![0.0f32; w * h];
            for (n, u) in u.iter().enumerate() {
                for (y, out) in out.chunks_exact_mut(w).enumerate() {
                    out[first(y, n)..].iter_mut().step_by(2).zip(&u[row(y)..][..half]).for_each(|(to, v)| *to = *v);
                }
            }
            out
        })
    }

    #[inline(always)]
    fn give_back_plain(&self, d: &Colour, u: &mut Colour) {
        let [w, _] = self.size;
        let blocks = Field { size: self.size.map(|n| n / 4), ..*self };
        let [across, down] = blocks.size;
        // A block's four texels lie 1/8, 3/8, 5/8 and 7/8 along it, its centre at 1/2: the first of the four blocks about
        // each, and their weights.
        let spline: [(isize, [f32; 4]); 4] = std::array::from_fn(|i| {
            let t = (i as f32 + 0.5) / 4.0 - 0.5;
            let (first, f) = if t >= 0.0 { (-1, t) } else { (-2, t + 1.0) };
            let g = 1.0 - f;
            (first, [g * g * g / 6.0, (3.0 * f * f * f - 6.0 * f * f + 4.0) / 6.0, (-3.0 * f * f * f + 3.0 * f * f + 3.0 * f + 1.0) / 6.0, f * f * f / 6.0])
        });
        for k in 0..3 {
            let mut taken = vec![0.0f32; blocks.len()];
            for (y, (d, u)) in d[k].chunks_exact(w).zip(u[k].chunks_exact(w)).enumerate() {
                for ((to, d), u) in taken[y / 4 * across..][..across].iter_mut().zip(d.chunks_exact(4)).zip(u.chunks_exact(4)) {
                    for x in 0..4 {
                        *to += (d[x] - u[x]) / 16.0;
                    }
                }
            }
            let mut level = vec![0.0f32; blocks.len()];
            for y in 0..down {
                for x in 0..across {
                    let mut nine: [f32; 9] = std::array::from_fn(|n| taken[blocks.place(1, y, n as isize / 3 - 1) * across + blocks.place(0, x, n as isize % 3 - 1)]);
                    nine.sort_unstable_by(f32::total_cmp);
                    level[y * across + x] = nine[4];
                }
            }
            // Each block row spread along the texels, a row for each of the four blocks about them.
            let mut spread = vec![0.0f32; 4 * w * down];
            for (y, spread) in spread.chunks_exact_mut(4 * w).enumerate() {
                for (n, spread) in spread.chunks_exact_mut(w).enumerate() {
                    for (x, to) in spread.iter_mut().enumerate() {
                        let (first, weights) = spline[x % 4];
                        *to = level[y * across + blocks.place(0, x / 4, first + n as isize)] * weights[n];
                    }
                }
            }
            for (y, u) in u[k].chunks_exact_mut(w).enumerate() {
                let (first, weights) = spline[y % 4];
                for (n, weight) in weights.into_iter().enumerate() {
                    let of = &spread[blocks.place(1, y / 4, first + n as isize) * 4 * w..][..4 * w];
                    for of in of.chunks_exact(w) {
                        u.iter_mut().zip(of).for_each(|(u, of)| *u += of * weight);
                    }
                }
            }
        }
    }

    /// A small filter along both ways: `taps` about the middle one.
    fn soft(&self, a: &[f32], taps: &[f32]) -> Plane {
        let along = |way: [isize; 2]| -> Vec<([isize; 2], f32)> { taps.iter().enumerate().map(|(n, &share)| (way.map(|v| v * (n as isize - taps.len() as isize / 2)), share)).collect() };
        self.gather(&self.gather(a, &along([1, 0])), &along([0, 1]))
    }

    #[inline(always)]
    fn turned_plain(&self, a: &[f32], by: &dyn Fn(usize, usize) -> f32) -> Plane {
        let mut out = Vec::with_capacity(a.len());
        for (y, a) in a.chunks_exact(self.size[0]).enumerate() {
            let row: [f32; 8] = std::array::from_fn(|x| by(x, y));
            for a in a.chunks(8) {
                out.extend(a.iter().zip(row).map(|(a, by)| a * by));
            }
        }
        out
    }

    /// How strong a pattern is about each texel, the three channels together.
    fn strength(&self, a: &Colour, by: &dyn Fn(usize, usize) -> f32) -> Plane {
        let mut all = vec![0.0f32; self.len()];
        for a in a {
            let mean = self.wide(&self.turned(a, by));
            all.iter_mut().zip(&mean).for_each(|(all, m)| *all += m * m);
        }
        all
    }

    #[inline(always)]
    fn checker_plain(&self, d: &Colour) -> Colour {
        // One small filter holds nothing of a checker, so all of it is in what the filter takes away; and what the filter
        // leaves shows the picture's own edges, whose texels say nothing of a checker.
        let under_it = [0, 1, 2].map(|k: usize| self.soft(&d[k], &[0.25, 0.5, 0.25]));
        let mut plain = vec![0.0f32; self.len()];
        {
            let wide = [0, 1, 2].map(|k: usize| self.widen(&under_it[k]));
            for (y, edge) in plain.chunks_exact_mut(self.size[0]).enumerate() {
                for by in [[1, 0], [-1, 0], [0, 1], [0, -1]] {
                    self.against(&wide, y, by, |x, a, b| edge[x] = (0..3).fold(edge[x], |r, k| most(r, (b[k] - a[k]).abs())));
                }
                edge.iter_mut().for_each(|e| *e = under(*e, SLOPE));
            }
        }
        let detail = less(d, &under_it);
        drop(under_it);
        let fine: Colour = [0, 1, 2].map(|k: usize| detail[k].iter().zip(&plain).map(|(v, p)| v * p).collect());
        let sign = |x: usize, y: usize| if (x + y) % 2 == 0 { 1.0 } else { -1.0 };
        let is = self.strength(&fine, &sign);
        // The cosine at each eighth of a turn; its sine is the one two eighths back.
        const H: f32 = std::f32::consts::FRAC_1_SQRT_2;
        const COS: [f32; 8] = [1.0, H, 0.0, -H, -1.0, -H, 0.0, H];
        let mut beside = vec![0.0f32; self.len()];
        for [across, down] in [[3, 4], [4, 3], [3, 3], [3, 5]] {
            for back in [0, 6] {
                let part = self.strength(&fine, &|x, y| COS[(across * x + down * y + back) % 8]);
                beside.iter_mut().zip(&part).for_each(|(all, p)| *all += p * 0.25);
            }
        }
        let surface = self.wide(&plain);
        let over_all = self.strength(&detail, &sign);
        let all = self.wide(&dots(&fine, &fine));
        let share: Plane = {
            let n = self.len();
            let (is, beside, surface, over_all, all) = (&is[..n], &beside[..n], &surface[..n], &over_all[..n], &all[..n]);
            let stands = (0..n)
                .map(|i| {
                    let part = is[i] / (surface[i] * all[i] + 1e-4);
                    let runs_on = over_all[i].sqrt() * surface[i] / (is[i].sqrt() + 1e-4);
                    (1.0 - under(is[i] / (beside[i] + 1e-4), STANDS_OUT)) * (1.0 - under(is[i].sqrt(), HEIGHT)) * (1.0 - under(part, PART)) * (1.0 - under(runs_on, RUNS_ON))
                })
                .collect::<Plane>();
            self.mean(&stands, 2)
        };
        drop((is, beside, surface, over_all, all));
        const WIDE: [f32; 5] = [0.0625, 0.25, 0.375, 0.25, 0.0625];
        let near = |a: &[f32]| self.soft(&self.soft(a, &WIDE), &WIDE);
        let of = near(&plain);
        drop(plain);
        let mut one = fine.map(|fine| {
            let height = near(&self.turned(&fine, &sign));
            let level: Plane = height.iter().zip(&of).map(|(v, of)| v / most(*of, 0.02)).collect();
            self.turned(&level, &sign)
        });
        let n = self.len();
        let (share, [d0, d1, d2]) = (&share[..n], [0, 1, 2].map(|k: usize| &detail[k][..n]));
        let [o0, o1, o2] = &mut one;
        let (o0, o1, o2) = (&mut o0[..n], &mut o1[..n], &mut o2[..n]);
        for i in 0..n {
            // A texel that stands off by itself, far past the checker's own height, is ink on the surface: it keeps all it has.
            let off = |r: f32, d: f32, o: f32| most(r, (d - o).abs() - 2.0 * o.abs());
            let ink = under(off(off(off(0.0, d0[i], o0[i]), d1[i], o1[i]), d2[i], o2[i]), SLOPE);
            (o0[i], o1[i], o2[i]) = (o0[i] * share[i] * ink, o1[i] * share[i] * ink, o2[i] * share[i] * ink);
        }
        one
    }

    /// The same of squares of two texels, in a picture that was dithered and then drawn twice as large: the checker of the
    /// picture at half its size, taken from `d`. Squares more than some steps apart are a drawing's.
    fn less_checker_of_pairs(&self, mut d: Colour) -> Colour {
        let half = Field { size: self.size.map(|n| n / 2), ..*self };
        if half.size.iter().any(|&n| n < 2 * LEAST) {
            return d;
        }
        let (w, across) = (self.size[0], half.size[0]);
        let small = [0, 1, 2].map(|k: usize| {
            let mut out = vec![0.0f32; half.len()];
            for (y, d) in d[k].chunks_exact(w).enumerate() {
                for (to, d) in out[y / 2 * across..][..across].iter_mut().zip(d.chunks_exact(2)) {
                    *to += d[0] * 0.25;
                    *to += d[1] * 0.25;
                }
            }
            out
        });
        let [mut c0, mut c1, mut c2] = half.checker(&small);
        for ((c0, c1), c2) in c0.iter_mut().zip(&mut c1).zip(&mut c2) {
            let by = under(most(most(most(0.0, c0.abs()), c1.abs()), c2.abs()), PAIR);
            (*c0, *c1, *c2) = (*c0 * by, *c1 * by, *c2 * by);
        }
        for (d, c) in d.iter_mut().zip([c0, c1, c2]) {
            for (y, d) in d.chunks_exact_mut(w).enumerate() {
                for (d, c) in d.chunks_exact_mut(2).zip(&c[y / 2 * across..][..across]) {
                    (d[0], d[1]) = (d[0] - c, d[1] - c);
                }
            }
        }
        d
    }

    #[inline(always)]
    fn ground_plain(&self, d: &[Wide; 3]) -> Plane {
        const R: isize = 3;
        let w = self.size[0];
        let (mut own, mut off) = (vec![0.0f32; w], vec![0.0f32; w]);
        let mut out = Vec::with_capacity(self.len());
        for y in 0..self.size[1] {
            own.fill(0.0);
            off.fill(0.0);
            for down in -R..=R {
                for across in (-R..=R).filter(|&x| x != 0 || down != 0) {
                    let (own, off) = (&mut own[..w], &mut off[..w]);
                    self.against(d, y, [across, down], |x, a, b| {
                        let r = (0..3).fold(0.0, |r, k| most(r, (b[k] - a[k]).abs()));
                        own[x] += if r < OTHER { 1.0 } else { 0.0 };
                        off[x] += if (r < OTHER) & (r > DETAIL) { 1.0 } else { 0.0 };
                    });
                }
            }
            out.extend(own.iter().zip(&off).map(|(&own, &off)| if own < (2 * R + 2) as f32 { 0.0 } else { under(off / own, DETAIL_SHARE) }));
        }
        out
    }

    #[inline(always)]
    fn comb_plain(&self, d: &[Wide; 3], e: &Colour) -> (Colour, Colour) {
        let w = self.size[0];
        let four: Vec<([isize; 2], f32)> = (0..16).map(|n| ([2 - n % 4, 2 - n / 4], 1.0 / 16.0)).collect();
        let fine = [0, 1, 2].map(|k: usize| -> Plane { e[k].iter().zip(&self.gather(&e[k], &four)).map(|(e, g)| e - g).collect() });
        let from = [0, 1, 2].map(|k: usize| self.widen(&fine[k]));
        let mut beat = [0; 3].map(|_| vec![0.0f32; self.len()]);
        let (mut all, mut same) = (vec![0.0f32; w], vec![0u32; w]);
        for y in 0..self.size[1] {
            all.fill(0.0);
            for n in 0..25isize {
                let by = [n % 5 - 2, n / 5 - 2];
                let share = ((3 - by[0].abs()) * (3 - by[1].abs())) as f32 / 81.0;
                let by = by.map(|v| v * 4);
                {
                    let (all, same) = (&mut all[..w], &mut same[..w]);
                    self.against(d, y, by, |x, a, b| {
                        let one = ((b[0] - a[0]).abs() < OTHER) & ((b[1] - a[1]).abs() < OTHER) & ((b[2] - a[2]).abs() < OTHER);
                        same[x] = u32::from(one);
                        all[x] = if one { all[x] + share } else { all[x] };
                    });
                }
                let to = self.place(1, y, by[1]);
                for (beat, from) in beat.iter_mut().zip(&from) {
                    for ((sum, of), same) in beat[y * w..][..w].iter_mut().zip(from.row(to, by[0])).zip(&same) {
                        *sum = if *same != 0 { *sum + of * share } else { *sum };
                    }
                }
            }
            for beat in &mut beat {
                beat[y * w..][..w].iter_mut().zip(&all).for_each(|(v, all)| *v /= most(*all, 0.5));
            }
        }
        (fine, beat)
    }

    #[inline(always)]
    fn clean_plain(&self, d: Colour, bound: f32) -> Colour {
        let checker = self.checker(&d);
        let d = less(&d, &checker);
        drop(checker);
        let mut d = self.less_checker_of_pairs(d);
        if bound == 0.0 {
            return d;
        }
        let e = {
            let mut u = self.solve(&d, bound);
            self.give_back(&d, &mut u);
            less(&d, &u)
        };
        let whole = self.about(&dots(&e, &e));

        // One small filter: a pattern of single texels is gone, a shape is not. How much of it goes along lines: along eight
        // ways, how like the mean of the texels 3 to 8 off to either side a texel is, and how much more than across them.
        let (left, line) = {
            let soft = [0, 1, 2].map(|k: usize| self.soft(&e[k], &[0.25, 0.5, 0.25]));
            const WAYS: [[isize; 2]; 8] = [[1, 0], [2, 1], [1, 1], [1, 2], [0, 1], [-1, 2], [-1, 1], [-2, 1]];
            let along = |way: [isize; 2]| {
                let length = ((way[0] * way[0] + way[1] * way[1]) as f64).sqrt();
                let taps: Vec<([isize; 2], f32)> =
                    (3..=8).flat_map(|k| [f64::from(k), -f64::from(k)]).map(|k| (way.map(|v| (k * v as f64 / length + 0.5).floor() as isize), 1.0 / 12.0)).collect();
                self.about(&dots(&[0, 1, 2].map(|k: usize| self.gather(&soft[k], &taps)), &soft))
            };
            let mut line = vec![-1.0f32; self.len()];
            for k in 0..4 {
                let (one, across) = (along(WAYS[k]), along(WAYS[k + 4]));
                for ((line, one), across) in line.iter_mut().zip(&one).zip(&across) {
                    *line = most(most(*line, one - most(*across, 0.0)), across - most(*one, 0.0));
                }
            }
            (self.about(&dots(&soft, &soft)), line)
        };

        let wide = [0, 1, 2].map(|k: usize| self.widen(&d[k]));
        let (fine, beat) = self.comb(&wide, &e);
        let ground = self.ground(&wide);
        drop(wide);
        let own = self.about(&dots(&fine, &fine));
        let again = [2isize, 4].map(|n| {
            let taps: Vec<([isize; 2], f32)> = [[n, 0], [0, n], [n, n], [-n, n]].into_iter().flat_map(|by| [(by, 0.125), (by.map(|v| -v), 0.125)]).collect();
            self.about(&dots(&[0, 1, 2].map(|k: usize| self.gather(&fine[k], &taps)), &fine))
        });
        drop(fine);
        let rest = less(&e, &beat);
        drop(e);
        let rest_is = self.about(&dots(&rest, &rest));

        let n = self.len();
        let (mut part, mut all) = (vec![0.0f32; n], vec![0.0f32; n]);
        {
            let (part, all) = (&mut part[..n], &mut all[..n]);
            let (left, line, whole, own, ground, rest_is) = (&left[..n], &line[..n], &whole[..n], &own[..n], &ground[..n], &rest_is[..n]);
            let [two, four] = [0, 1].map(|k: usize| &again[k][..n]);
            for i in 0..n {
                let line = line[i] / (left[i] + 0.1 * (whole[i] + 1e-4));
                let no_drawing = under(left[i] / (whole[i] + 1e-4), SHAPE) * under(line, LINE);
                let ordered = 1.0 - under(most(two[i], four[i]) / (own[i] + 0.02), AGAIN);
                all[i] = ground[i] * no_drawing * most(under(rest_is[i], REST) * ordered, under(whole[i], FAINT) * (1.0 - ordered));
                part[i] = most(ordered * no_drawing, all[i]);
            }
        }
        let (part, all) = (self.mean(&part, 2), self.mean(&all, 2));
        for ((d, beat), rest) in d.iter_mut().zip(&beat).zip(&rest) {
            for ((((d, beat), part), rest), all) in d.iter_mut().zip(beat).zip(&part).zip(rest).zip(&all) {
                *d = *d - beat * part - rest * all;
            }
        }
        d
    }
}
