// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The rule undither_field.rs is held to: the same steps, texel by texel, as the disc's pictures were first made with.

use super::super::*;

fn dot(a: C3, b: C3) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

pub fn squares(a: &[C3]) -> Vec<f32> {
    a.iter().map(|&c| dot(c, c)).collect()
}

fn less(a: &[C3], b: &[C3]) -> Vec<C3> {
    a.iter().zip(b).map(|(a, b)| [a[0] - b[0], a[1] - b[1], a[2] - b[2]]).collect()
}

/// A picture's extent, and whether it goes on past its edges into its other side (a repeat) or ends there.
#[derive(Clone, Copy)]
pub struct Field {
    pub size: [usize; 2],
    pub again: [bool; 2],
}

impl Field {
    fn len(&self) -> usize {
        self.size[0] * self.size[1]
    }

    /// Where each place of an axis lies `by` texels on.
    fn places(&self, axis: usize, by: isize) -> Vec<usize> {
        let n = self.size[axis] as isize;
        (0..n).map(|i| if self.again[axis] { (i + by).rem_euclid(n) } else { (i + by).clamp(0, n - 1) } as usize).collect()
    }

    /// Each texel with the one `by` from it.
    fn pairs(&self, by: [isize; 2], mut f: impl FnMut(usize, usize)) {
        let (xs, ys) = (self.places(0, by[0]), self.places(1, by[1]));
        let w = self.size[0];
        for (y, &to) in ys.iter().enumerate() {
            for (x, &at) in xs.iter().enumerate() {
                f(y * w + x, to * w + at);
            }
        }
    }

    /// The sum of the texels `taps` names about each, each by its share.
    fn gather(&self, a: &[C3], taps: &[([isize; 2], f32)]) -> Vec<C3> {
        let mut out = vec![[0.0f32; 3]; a.len()];
        for &(by, share) in taps {
            self.pairs(by, |to, from| (0..3).for_each(|k| out[to][k] += a[from][k] * share));
        }
        out
    }

    /// The mean over the 2 r + 1 texels a way about each.
    fn mean(&self, a: &[f32], r: usize) -> Vec<f32> {
        let [w, h] = self.size;
        let far = r as isize;
        let share = 1.0 / (2 * r + 1) as f64;
        let mut across = vec![0.0f32; a.len()];
        let (fore, back) = (self.places(0, far), self.places(0, -far));
        let window: Vec<usize> = (-far..=far).map(|k| self.places(0, k)[0]).collect();
        for (row, out) in a.chunks_exact(w).zip(across.chunks_exact_mut(w)) {
            let mut sum: f64 = window.iter().map(|&x| f64::from(row[x])).sum();
            for x in 0..w {
                out[x] = (sum * share) as f32;
                if x + 1 < w {
                    sum += f64::from(row[fore[x + 1]]) - f64::from(row[back[x]]);
                }
            }
        }
        let (fore, back) = (self.places(1, far), self.places(1, -far));
        let mut sum = vec![0.0f64; w];
        for k in -far..=far {
            let from = self.places(1, k)[0] * w;
            (0..w).for_each(|x| sum[x] += f64::from(across[from + x]));
        }
        let mut out = vec![0.0f32; a.len()];
        for y in 0..h {
            for x in 0..w {
                out[y * w + x] = (sum[x] * share) as f32;
                if y + 1 < h {
                    sum[x] += f64::from(across[fore[y + 1] * w + x]) - f64::from(across[back[y] * w + x]);
                }
            }
        }
        out
    }

    /// The mean the tests are taken over: some 7 texels about each, softly.
    fn about(&self, a: &[f32]) -> Vec<f32> {
        self.mean(&self.mean(a, 5), 2)
    }

    /// The mean a checker is looked for over: some 20 texels about each. What comes again stands the clearer over chance the
    /// more texels say so.
    fn wide(&self, a: &[f32]) -> Vec<f32> {
        self.mean(&self.mean(a, 7), 3)
    }

    /// The smoothest picture within `bound` of `d`, in steps: its channels are d's.
    fn solve(&self, d: &[C3], bound: f32) -> Vec<C3> {
        let [w, h] = self.size;
        let weights = |by: [isize; 2]| -> Vec<f32> {
            let mut out = vec![0.0f32; d.len()];
            // An edge that ends has no neighbour: its texel is its own there, and weighs nothing.
            self.pairs(by, |a, b| out[a] = if a == b { 0.0 } else { under((0..3).fold(0.0f32, |r, k| r.max((d[b][k] - d[a][k]).abs())), PAIR) });
            out
        };
        let near = [[1, 0], [-1, 0], [0, 1], [0, -1]].map(|by| (weights(by), self.places(usize::from(by[1] != 0), by[0] + by[1])));
        let hold = 1.0 / (REACH * REACH);
        let mut u = d.to_vec();
        for half in (0..ROUNDS * 2).map(|n| n % 2) {
            for y in 0..h {
                for x in ((y + half) % 2..w).step_by(2) {
                    let i = y * w + x;
                    let of: [(usize, f32); 4] = std::array::from_fn(|n| (if n < 2 { y * w + near[n].1[x] } else { near[n].1[y] * w + x }, near[n].0[i]));
                    let all = of.iter().fold(hold, |s, n| s + n.1);
                    for k in 0..3 {
                        let mean = of.iter().fold(hold * d[i][k], |s, n| s + n.1 * u[n.0][k]) / all;
                        u[i][k] = (u[i][k] + OVER * (mean - u[i][k])).clamp(d[i][k] - bound, d[i][k] + bound);
                    }
                }
            }
        }
        u
    }

    /// Puts the stored picture's own level back into `u`: the mean of what was taken from each block of 4 by 4 texels,
    /// the median of nine blocks (a block that stands off alone is the format's), spread by a cubic B-spline. A soft
    /// painted shape of a step's height, a cheek or a mottled brick, stays.
    fn give_back(&self, d: &[C3], u: &mut [C3]) {
        let [w, h] = self.size;
        let blocks = Field { size: [w / 4, h / 4], again: self.again };
        let mut taken = vec![[0.0f32; 3]; blocks.len()];
        for (i, (d, u)) in d.iter().zip(u.iter()).enumerate() {
            let to = &mut taken[i / w / 4 * (w / 4) + i % w / 4];
            (0..3).for_each(|k| to[k] += (d[k] - u[k]) / 16.0);
        }
        let mut nine = vec![[[0.0f32; 9]; 3]; blocks.len()];
        for n in 0..9 {
            blocks.pairs([n as isize % 3 - 1, n as isize / 3 - 1], |to, from| (0..3).for_each(|k| nine[to][k][n] = taken[from][k]));
        }
        let middle = |mut v: [f32; 9]| {
            v.sort_by(f32::total_cmp);
            v[4]
        };
        let level: Vec<C3> = nine.into_iter().map(|of| of.map(middle)).collect();
        let spline = |axis: usize| -> Vec<[(usize, f32); 4]> {
            let near = [-2isize, -1, 0, 1, 2].map(|k| blocks.places(axis, k));
            (0..self.size[axis])
                .map(|i| {
                    // A block's four texels lie 1/8, 3/8, 5/8 and 7/8 along it, its centre at 1/2.
                    let t = ((i % 4) as f32 + 0.5) / 4.0 - 0.5;
                    let (first, f) = if t >= 0.0 { (1, t) } else { (0, t + 1.0) };
                    let g = 1.0 - f;
                    let weights = [g * g * g / 6.0, (3.0 * f * f * f - 6.0 * f * f + 4.0) / 6.0, (-3.0 * f * f * f + 3.0 * f * f + 3.0 * f + 1.0) / 6.0, f * f * f / 6.0];
                    std::array::from_fn(|n| (near[first + n][i / 4], weights[n]))
                })
                .collect()
        };
        let (xs, ys) = (spline(0), spline(1));
        for (i, u) in u.iter_mut().enumerate() {
            for (row, wy) in ys[i / w] {
                for (column, wx) in xs[i % w] {
                    (0..3).for_each(|k| u[k] += level[row * (w / 4) + column][k] * wx * wy);
                }
            }
        }
    }

    /// A small filter along both ways: `taps` about the middle one.
    fn soft(&self, a: &[C3], taps: &[f32]) -> Vec<C3> {
        let along = |way: [isize; 2]| -> Vec<([isize; 2], f32)> { taps.iter().enumerate().map(|(n, &share)| (way.map(|v| v * (n as isize - taps.len() as isize / 2)), share)).collect() };
        self.gather(&self.gather(a, &along([1, 0])), &along([0, 1]))
    }

    /// The checker of single texels in `d`: what turns its sign from each texel to the next, as high as it stands about each
    /// place, where there is far more of it than of the four patterns whose period is an eighth off.
    fn checker(&self, d: &[C3]) -> Vec<C3> {
        let w = self.size[0];
        // One small filter holds nothing of a checker, so all of it is in what the filter takes away; and what the filter
        // leaves shows the picture's own edges, whose texels say nothing of a checker.
        let under_it = self.soft(d, &[0.25, 0.5, 0.25]);
        let mut edge = vec![0.0f32; d.len()];
        for by in [[1, 0], [-1, 0], [0, 1], [0, -1]] {
            self.pairs(by, |a, b| edge[a] = (0..3).fold(edge[a], |r, k| r.max((under_it[b][k] - under_it[a][k]).abs())));
        }
        let plain: Vec<f32> = edge.iter().map(|&e| under(e, SLOPE)).collect();
        let detail = less(d, &under_it);
        let fine: Vec<C3> = detail.iter().zip(&plain).map(|(c, p)| c.map(|v| v * p)).collect();
        let turned = |by: &dyn Fn(usize, usize) -> f32| -> Vec<C3> { fine.iter().enumerate().map(|(i, c)| c.map(|v| v * by(i % w, i / w))).collect() };
        let strength = |a: &[C3]| -> Vec<f32> {
            let mut all = vec![0.0f32; a.len()];
            for k in 0..3 {
                let mean = self.wide(&a.iter().map(|c| c[k]).collect::<Vec<_>>());
                all.iter_mut().zip(&mean).for_each(|(all, m)| *all += m * m);
            }
            all
        };
        let sign = |x: usize, y: usize| if (x + y) % 2 == 0 { 1.0 } else { -1.0 };
        let own = turned(&sign);
        let is = strength(&own);
        // The cosine at each eighth of a turn; its sine is the one two eighths back.
        const H: f32 = std::f32::consts::FRAC_1_SQRT_2;
        const COS: [f32; 8] = [1.0, H, 0.0, -H, -1.0, -H, 0.0, H];
        let mut beside = vec![0.0f32; d.len()];
        for [across, down] in [[3, 4], [4, 3], [3, 3], [3, 5]] {
            for back in [0, 6] {
                let part = strength(&turned(&|x, y| COS[(across * x + down * y + back) % 8]));
                beside.iter_mut().zip(&part).for_each(|(all, p)| *all += p * 0.25);
            }
        }
        let surface = self.wide(&plain);
        let over_all = strength(&detail.iter().enumerate().map(|(i, c)| c.map(|v| v * sign(i % w, i / w))).collect::<Vec<_>>());
        let all = self.wide(&squares(&fine));
        let stands = |i: usize| {
            let part = is[i] / (surface[i] * all[i] + 1e-4);
            let runs_on = over_all[i].sqrt() * surface[i] / (is[i].sqrt() + 1e-4);
            (1.0 - under(is[i] / (beside[i] + 1e-4), STANDS_OUT)) * (1.0 - under(is[i].sqrt(), HEIGHT)) * (1.0 - under(part, PART)) * (1.0 - under(runs_on, RUNS_ON))
        };
        let share = self.mean(&(0..d.len()).map(stands).collect::<Vec<f32>>(), 2);
        const WIDE: [f32; 5] = [0.0625, 0.25, 0.375, 0.25, 0.0625];
        let near = |a: &[C3]| self.soft(&self.soft(a, &WIDE), &WIDE);
        let (height, of) = (near(&own), near(&plain.iter().map(|&p| [p; 3]).collect::<Vec<_>>()));
        (0..d.len())
            .map(|i| {
                let one = height[i].map(|v| v / of[i][0].max(0.02) * sign(i % w, i / w));
                // A texel that stands off by itself, far past the checker's own height, is ink on the surface: it keeps all it has.
                let off = (0..3).fold(0.0f32, |r, k| r.max((detail[i][k] - one[k]).abs() - 2.0 * one[k].abs()));
                one.map(|v| v * share[i] * under(off, SLOPE))
            })
            .collect()
    }

    /// The same of squares of two texels, in a picture that was dithered and then drawn twice as large: the checker of the
    /// picture at half its size. Squares more than some steps apart are a drawing's.
    fn checker_of_pairs(&self, d: &[C3]) -> Vec<C3> {
        let half = Field { size: self.size.map(|n| n / 2), again: self.again };
        if half.size.iter().any(|&n| n < 2 * LEAST) {
            return vec![[0.0; 3]; d.len()];
        }
        let w = self.size[0];
        let of = |i: usize| i / w / 2 * half.size[0] + i % w / 2;
        let mut small = vec![[0.0f32; 3]; half.len()];
        d.iter().enumerate().for_each(|(i, c)| (0..3).for_each(|k| small[of(i)][k] += c[k] * 0.25));
        let squares: Vec<C3> = half.checker(&small).into_iter().map(|c| c.map(|v| v * under(c.iter().fold(0.0, |r, v| r.max(v.abs())), PAIR))).collect();
        (0..d.len()).map(|i| squares[of(i)]).collect()
    }

    /// How far a texel's surroundings hold nothing over a step: of the texels about it that are of its own part of the
    /// picture, few are detail.
    fn ground(&self, d: &[C3]) -> Vec<f32> {
        const R: isize = 3;
        let mut count = vec![[0.0f32; 2]; d.len()];
        for y in -R..=R {
            for x in (-R..=R).filter(|&x| x != 0 || y != 0) {
                self.pairs([x, y], |a, b| {
                    let r = (0..3).fold(0.0f32, |r, k| r.max((d[b][k] - d[a][k]).abs()));
                    if r < OTHER {
                        count[a][0] += 1.0;
                        count[a][1] += f32::from(u8::from(r > DETAIL));
                    }
                });
            }
        }
        count.into_iter().map(|[own, off]| if own < (2 * R + 2) as f32 { 0.0 } else { under(off / own, DETAIL_SHARE) }).collect()
    }

    /// What of `e` is finer than four texels, and the part of that which comes again every four (so every two as well): the
    /// mean of the texels 4 and 8 on, any way, that are of the same part of the picture `d`. Across an edge there is another
    /// ground, whose dither is not this one's; where little of its own part lies about a texel, little is said of it.
    pub fn comb(&self, d: &[C3], e: &[C3]) -> (Vec<C3>, Vec<C3>) {
        let four: Vec<([isize; 2], f32)> = (0..16).map(|n| ([2 - n % 4, 2 - n / 4], 1.0 / 16.0)).collect();
        let fine = less(e, &self.gather(e, &four));
        let mut sum = vec![([0.0f32; 3], 0.0f32); e.len()];
        for n in 0..25isize {
            let by = [n % 5 - 2, n / 5 - 2];
            let share = ((3 - by[0].abs()) * (3 - by[1].abs())) as f32 / 81.0;
            self.pairs(by.map(|v| v * 4), |a, b| {
                if (0..3).all(|k| (d[b][k] - d[a][k]).abs() < OTHER) {
                    (0..3).for_each(|k| sum[a].0[k] += fine[b][k] * share);
                    sum[a].1 += share;
                }
            });
        }
        (fine, sum.into_iter().map(|(c, all)| c.map(|v| v / all.max(0.5))).collect())
    }

    /// `d` (in steps) without its dither.
    pub fn clean(&self, d: &[C3], bound: f32) -> Vec<C3> {
        let d = &less(d, &self.checker(d))[..];
        let d = &less(d, &self.checker_of_pairs(d))[..];
        if bound == 0.0 {
            return d.to_vec();
        }
        let mut u = self.solve(d, bound);
        self.give_back(d, &mut u);
        let e = less(d, &u);
        let whole = self.about(&squares(&e));

        // One small filter: a pattern of single texels is gone, a shape is not.
        let soft = self.soft(&e, &[0.25, 0.5, 0.25]);
        let left = self.about(&squares(&soft));

        // Along eight ways, how like the mean of the texels 3 to 8 off to either side a texel is.
        const WAYS: [[isize; 2]; 8] = [[1, 0], [2, 1], [1, 1], [1, 2], [0, 1], [-1, 2], [-1, 1], [-2, 1]];
        let along = WAYS.map(|way| {
            let length = ((way[0] * way[0] + way[1] * way[1]) as f64).sqrt();
            let taps: Vec<([isize; 2], f32)> =
                (3..=8).flat_map(|k| [f64::from(k), -f64::from(k)]).map(|k| (way.map(|v| (k * v as f64 / length + 0.5).floor() as isize), 1.0 / 12.0)).collect();
            self.about(&self.gather(&soft, &taps).iter().zip(&soft).map(|(&a, &b)| dot(a, b)).collect::<Vec<_>>())
        });

        let (fine, beat) = self.comb(d, &e);
        let own = self.about(&squares(&fine));
        let again = [2isize, 4].map(|n| {
            let taps: Vec<([isize; 2], f32)> = [[n, 0], [0, n], [n, n], [-n, n]].into_iter().flat_map(|by| [(by, 0.125), (by.map(|v| -v), 0.125)]).collect();
            self.about(&self.gather(&fine, &taps).iter().zip(&fine).map(|(&a, &b)| dot(a, b)).collect::<Vec<_>>())
        });
        let rest = less(&e, &beat);
        let (rest_is, ground) = (self.about(&squares(&rest)), self.ground(d));

        let (mut part, mut all) = (vec![0.0f32; d.len()], vec![0.0f32; d.len()]);
        for i in 0..d.len() {
            let line = (0..8).fold(-1.0f32, |most, k| most.max(along[k][i] - along[(k + 4) % 8][i].max(0.0))) / (left[i] + 0.1 * (whole[i] + 1e-4));
            let no_drawing = under(left[i] / (whole[i] + 1e-4), SHAPE) * under(line, LINE);
            let ordered = 1.0 - under(again[0][i].max(again[1][i]) / (own[i] + 0.02), AGAIN);
            all[i] = ground[i] * no_drawing * (under(rest_is[i], REST) * ordered).max(under(whole[i], FAINT) * (1.0 - ordered));
            part[i] = (ordered * no_drawing).max(all[i]);
        }
        let (part, all) = (self.mean(&part, 2), self.mean(&all, 2));
        (0..d.len()).map(|i| [0, 1, 2].map(|k| d[i][k] - beat[i][k] * part[i] - rest[i][k] * all[i])).collect()
    }
}
