// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! All of a point's rays through a model's tree of boxes at once (debake.rs `Occluders::open`).
//!
//! One ray after another, the tree's nodes came from memory 256 times for each vertex of the disc: three fifths of the
//! time a disc's models took. The rays of a point have one origin, so they go through the tree side by side, eight
//! neighbours to a block, and a node is read once for all that meet it.
//!
//! The answers are those of one ray at a time, bit for bit. A ray is tested against the same boxes and the same triangles
//! in the same order, with the same operations on 64-bit floats; only rays that miss a box are left out sooner. The tests
//! hold it to the plain rule.

use super::{cross, dot, sub, Occluders, RAYS, V3};
use std::sync::OnceLock;

const LANES: usize = 8;
const BLOCKS: usize = RAYS / LANES;
/// From so many blocks on, their spans are looked at first.
const BY_SPANS: u32 = 4;

/// Eight rays: their ways, the inverse of those, and how far each goes (its nearest hit so far).
#[repr(align(64))]
#[derive(Clone, Copy)]
struct Block {
    to: [[f64; LANES]; 3],
    inverse: [[f64; LANES]; 3],
    best: [f64; LANES],
}

/// The least and the greatest of each block's inverses, and the farthest any of its rays goes.
struct Spans {
    low: [[f64; BLOCKS]; 3],
    high: [[f64; BLOCKS]; 3],
    most: [f64; BLOCKS],
}

// f64::min asks for NaN as well; there is none here, and these are one instruction.
#[inline(always)]
fn least(a: f64, b: f64) -> f64 {
    if a < b { a } else { b }
}

#[inline(always)]
fn most(a: f64, b: f64) -> f64 {
    if a > b { a } else { b }
}

/// Which ray is in which place: neighbours on the half sphere share a block. The rays lie on a spiral that each vertex
/// turns about its normal, so neighbours stay neighbours.
fn places() -> &'static [u8; RAYS] {
    static PLACES: OnceLock<[u8; RAYS]> = OnceLock::new();
    PLACES.get_or_init(|| {
        let at: Vec<[f64; 2]> = (0..RAYS).map(|i| super::on_the_spiral(i, 0.0)).map(|(r, c, s, _)| [r * c, r * s]).collect();
        let mut order: Vec<u8> = (0..RAYS).map(|i| i as u8).collect();
        let (mut size, mut axis) = (RAYS, 0);
        while size > LANES {
            for part in order.chunks_exact_mut(size) {
                part.sort_by(|&a, &b| at[a as usize][axis].total_cmp(&at[b as usize][axis]));
            }
            (size, axis) = (size / 2, 1 - axis);
        }
        order.try_into().expect("a place for each ray")
    })
}

/// How far each ray from `from` goes before it meets a triangle, `reach` at most. `to`: their ways.
pub(super) fn nearest(tree: &Occluders, from: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    #[cfg(target_arch = "x86_64")]
    if std::arch::is_x86_feature_detected!("avx") {
        // SAFETY: the processor has it.
        return unsafe { nearest_avx(tree, from, to, reach) };
    }
    walk(tree, from, to, reach)
}

/// The same code, compiled for four lanes at once: no operation is fused or left out, so it gives the same bits.
#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx")]
unsafe fn nearest_avx(tree: &Occluders, from: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    walk(tree, from, to, reach)
}

#[inline(always)]
fn walk(tree: &Occluders, from: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    let places = places();
    let mut rays = [Block { to: [[0.0; LANES]; 3], inverse: [[0.0; LANES]; 3], best: [reach; LANES] }; BLOCKS];
    let mut spans = Spans { low: [[f64::MAX; BLOCKS]; 3], high: [[f64::MIN; BLOCKS]; 3], most: [reach; BLOCKS] };
    for (place, &ray) in places.iter().enumerate() {
        let (block, lane) = (place / LANES, place % LANES);
        for (a, &d) in to[ray as usize].iter().enumerate() {
            let inverse = 1.0 / if d.abs() < 1e-12 { 1e-12f64.copysign(d) } else { d };
            rays[block].to[a][lane] = d;
            rays[block].inverse[a][lane] = inverse;
            spans.low[a][block] = least(spans.low[a][block], inverse);
            spans.high[a][block] = most(spans.high[a][block], inverse);
        }
    }
    // The nodes to come, each with the rays that met the one above it. The tree halves at each step: 64 levels hold more
    // triangles than a model can have.
    let mut stack = [(0u32, 0u32, [0u8; BLOCKS]); 66];
    stack[0] = (0, u32::MAX, [u8::MAX; BLOCKS]);
    let mut top = usize::from(!tree.nodes.is_empty());
    while top > 0 {
        top -= 1;
        let (k, mut blocks, mut lanes) = stack[top];
        let node = &tree.nodes[k as usize];
        let (low, high) = (sub(node.low, from), sub(node.high, from));
        if blocks.count_ones() >= BY_SPANS {
            blocks &= spans.meet(low, high);
        }
        let mut left = blocks;
        while left != 0 {
            let b = left.trailing_zeros() as usize;
            left &= left - 1;
            lanes[b] &= rays[b].meet(low, high);
            if lanes[b] == 0 {
                blocks &= !(1 << b);
            }
        }
        if blocks == 0 {
            continue;
        }
        if node.count == 0 {
            stack[top] = (k + 1, blocks, lanes);
            stack[top + 1] = (node.at, blocks, lanes);
            top += 2;
            continue;
        }
        for triangle in &tree.triangles[node.at as usize..(node.at + node.count) as usize] {
            let mut left = blocks;
            while left != 0 {
                let b = left.trailing_zeros() as usize;
                left &= left - 1;
                rays[b].hit(from, triangle, lanes[b]);
            }
        }
        let mut left = blocks;
        while left != 0 {
            let b = left.trailing_zeros() as usize;
            left &= left - 1;
            spans.most[b] = rays[b].best.iter().fold(0.0, |far, &one| most(far, one));
        }
    }
    let mut out = [0.0; RAYS];
    for (place, &ray) in places.iter().enumerate() {
        out[ray as usize] = rays[place / LANES].best[place % LANES];
    }
    out
}

impl Spans {
    /// The blocks of which a ray may meet a box (`low`, `high`: from the rays' origin). A product grows with each of its
    /// factors, rounded as well, so what a ray of the block finds lies between what the ends of its span find: a block that
    /// is left out holds no ray that meets the box.
    #[inline(always)]
    fn meet(&self, low: V3, high: V3) -> u32 {
        let (mut near, mut far) = ([0.0f64; BLOCKS], self.most);
        for a in 0..3 {
            for b in 0..BLOCKS {
                let (l0, l1) = (low[a] * self.low[a][b], low[a] * self.high[a][b]);
                let (h0, h1) = (high[a] * self.low[a][b], high[a] * self.high[a][b]);
                near[b] = most(near[b], least(least(l0, l1), least(h0, h1)));
                far[b] = least(far[b], most(most(l0, l1), most(h0, h1)));
            }
        }
        let mut meet = 0;
        for b in 0..BLOCKS {
            meet |= u32::from(near[b] <= far[b]) << b;
        }
        meet
    }
}

impl Block {
    /// The rays that meet a box before what they have hit.
    #[inline(always)]
    fn meet(&self, low: V3, high: V3) -> u8 {
        let (mut near, mut far) = ([0.0f64; LANES], self.best);
        for a in 0..3 {
            for n in 0..LANES {
                let (t0, t1) = (low[a] * self.inverse[a][n], high[a] * self.inverse[a][n]);
                near[n] = most(near[n], least(t0, t1));
                far[n] = least(far[n], most(t0, t1));
            }
        }
        let mut meet = 0;
        for n in 0..LANES {
            meet |= u8::from(near[n] <= far[n]) << n;
        }
        meet
    }

    /// Moller and Trumbore's test of a triangle (a corner and two edges) for the rays of `lanes`.
    #[inline(always)]
    fn hit(&mut self, from: V3, &[a, e, f]: &[V3; 3], lanes: u8) {
        let s = sub(from, a);
        let q = cross(s, e);
        let along = dot(f, q);
        let to = &self.to;
        let (mut det, mut u, mut v) = ([0.0f64; LANES], [0.0f64; LANES], [0.0f64; LANES]);
        for n in 0..LANES {
            let p = [to[1][n] * f[2] - to[2][n] * f[1], to[2][n] * f[0] - to[0][n] * f[2], to[0][n] * f[1] - to[1][n] * f[0]];
            det[n] = e[0] * p[0] + e[1] * p[1] + e[2] * p[2];
            u[n] = s[0] * p[0] + s[1] * p[1] + s[2] * p[2];
            v[n] = to[0][n] * q[0] + to[1][n] * q[1] + to[2][n] * q[2];
        }
        // Most triangles are missed by all eight: seen without a division, with room for the rounding of one.
        const ROOM: f64 = 1.0 + 1e-9;
        let mut may = 0;
        for n in 0..LANES {
            let size = det[n].abs();
            let turned = |x: f64| if det[n] < 0.0 { -x } else { x };
            let (u, v, t) = (turned(u[n]), turned(v[n]), turned(along));
            let on = (u >= size * -1e-9) & (v >= size * -1e-9) & (u + v <= size * ROOM) & (t >= 0.0) & (t <= self.best[n] * size * ROOM);
            may |= u8::from(on) << n;
        }
        if may & lanes == 0 {
            return;
        }
        for n in 0..LANES {
            let (u, v, t) = (u[n] / det[n], v[n] / det[n], along / det[n]);
            let on = (lanes >> n & 1 != 0) & (det[n].abs() >= 1e-14) & (u >= 0.0) & (u <= 1.0) & (v >= 0.0) & (u + v <= 1.0) & (t > 0.0) & (t < self.best[n]);
            self.best[n] = if on { t } else { self.best[n] };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::{Node, Posed};
    use super::*;

    /// The rule: one ray at a time.
    fn plain(tree: &Occluders, from: V3, to: V3, reach: f64) -> f64 {
        let inverse = to.map(|d| 1.0 / if d.abs() < 1e-12 { 1e-12f64.copysign(d) } else { d });
        let mut best = reach;
        let mut stack = vec![0u32; usize::from(!tree.nodes.is_empty())];
        while let Some(k) = stack.pop() {
            let node: &Node = &tree.nodes[k as usize];
            let (mut near, mut far) = (0.0f64, best);
            for a in 0..3 {
                let (t0, t1) = ((node.low[a] - from[a]) * inverse[a], (node.high[a] - from[a]) * inverse[a]);
                near = near.max(t0.min(t1));
                far = far.min(t0.max(t1));
            }
            if near > far {
                continue;
            }
            if node.count == 0 {
                stack.extend([k + 1, node.at]);
                continue;
            }
            for &[a, e, f] in &tree.triangles[node.at as usize..(node.at + node.count) as usize] {
                let p = cross(to, f);
                let det = dot(e, p);
                if det.abs() < 1e-14 {
                    continue;
                }
                let s = sub(from, a);
                let u = dot(s, p) / det;
                if !(0.0..=1.0).contains(&u) {
                    continue;
                }
                let q = cross(s, e);
                let v = dot(to, q) / det;
                if v < 0.0 || u + v > 1.0 {
                    continue;
                }
                let t = dot(f, q) / det;
                if t > 0.0 && t < best {
                    best = t;
                }
            }
        }
        best
    }

    struct Random(u64);

    impl Random {
        fn next(&mut self) -> f64 {
            self.0 ^= self.0 << 13;
            self.0 ^= self.0 >> 7;
            self.0 ^= self.0 << 17;
            (self.0 >> 11) as f64 / (1u64 << 53) as f64
        }
    }

    /// Shapes with what is hard for a box test: flat faces along the axes, faces twice over, slivers, one point's fans.
    fn shape(kind: u32, count: u32, random: &mut Random) -> Posed {
        let mut out = Posed { positions: Vec::new(), normals: Vec::new(), indices: Vec::new() };
        for i in 0..count {
            let middle = [0; 3].map(|_| (random.next() - 0.5) * 100.0);
            let size = if i % 7 == 0 { 60.0 } else { 6.0 };
            for corner in 0..3 {
                let mut p = [0, 1, 2].map(|k: usize| middle[k] + (random.next() - 0.5) * size);
                match kind {
                    1 => p[i as usize % 3] = (middle[i as usize % 3] / 10.0).round() * 10.0,
                    2 => p = p.map(|v| (v / 5.0).round() * 5.0),
                    3 if corner == 0 => p = [0.0; 3],
                    _ => {}
                }
                out.positions.push(p);
                out.normals.push([0.0, 1.0, 0.0]);
                out.indices.push(3 * i + corner);
            }
            if i % 5 == 0 {
                out.indices.extend([3 * i, 3 * i + 1, 3 * i + 2]);
            }
        }
        out
    }

    #[test]
    fn all_rays_at_once_find_what_one_at_a_time_finds() {
        let mut random = Random(0x9E37_79B9_7F4A_7C15);
        let mut hits = 0;
        for round in 0..160 {
            let (kind, count) = (round % 4, [1, 3, 5, 40, 400][round as usize % 5]);
            let posed = shape(kind, count, &mut random);
            let tree = Occluders::new(&[&posed]);
            for point in 0..6 {
                // On a corner, on a plane of a flat box, anywhere.
                let from = match point % 3 {
                    0 => posed.positions[point * posed.positions.len() / 6],
                    1 => [0, 1, 2].map(|k: usize| tree.nodes.last().map_or(0.0, |n| if k == round as usize % 3 { n.low[k] } else { random.next() * 40.0 - 20.0 })),
                    _ => [0; 3].map(|_| (random.next() - 0.5) * 120.0),
                };
                let mut to: [V3; RAYS] = std::array::from_fn(|_| super::super::unit([0; 3].map(|_| random.next() - 0.5)));
                // Along the axes and in their planes, where an inverse has no end.
                for (n, way) in to.iter_mut().enumerate().take(24) {
                    way[n % 3] = 0.0;
                    if n < 6 {
                        *way = [0, 1, 2].map(|k: usize| if k == n % 3 { if n < 3 { 1.0 } else { -1.0 } } else { 0.0 });
                    } else if n % 2 == 0 {
                        way[n % 3] = -1e-13;
                    }
                }
                let reach = [1e9, 50.0, 7.0][point % 3];
                let rule = to.map(|to| plain(&tree, from, to, reach).to_bits());
                hits += rule.iter().filter(|&&t| t != reach.to_bits()).count();
                assert_eq!(rule, nearest(&tree, from, &to, reach).map(f64::to_bits), "round {round}, point {point}");
                assert_eq!(rule, walk(&tree, from, &to, reach).map(f64::to_bits), "round {round}, point {point}: without the wide lanes");
            }
        }
        assert!(hits > 10_000, "{hits} hits say little");
        let empty = Occluders::new(&[]);
        assert_eq!(nearest(&empty, [0.0; 3], &[[0.0, 1.0, 0.0]; RAYS], 3.0), [3.0; RAYS]);
    }

    #[test]
    fn each_ray_has_one_place() {
        let mut seen = [false; RAYS];
        places().iter().for_each(|&n| seen[n as usize] = true);
        assert!(seen.iter().all(|&s| s));
    }

    /// cargo test --release the_rate_of_the_rays -- --ignored --nocapture
    #[test]
    #[ignore]
    fn the_rate_of_the_rays() {
        let mut random = Random(7);
        let posed = shape(0, 6000, &mut random);
        let tree = Occluders::new(&[&posed]);
        let ways: [V3; RAYS] = std::array::from_fn(|i| {
            let (r, c, s, z) = super::super::on_the_spiral(i, 0.3);
            [r * c, z, r * s]
        });
        let points: Vec<V3> = posed.positions.iter().step_by(37).copied().collect();
        let reach = tree.radius * super::super::OCCLUSION_REACH;
        let mut sums = [0u64; 3];
        for (n, sum) in sums.iter_mut().enumerate() {
            let start = std::time::Instant::now();
            for &p in &points {
                let all = match n {
                    0 => ways.map(|to| plain(&tree, p, to, reach)),
                    1 => walk(&tree, p, &ways, reach),
                    _ => nearest(&tree, p, &ways, reach),
                };
                *sum = all.iter().fold(*sum, |s, t| s.wrapping_add(t.to_bits()));
            }
            println!("{}: {:.0} us a point", ["one at a time", "side by side", "with the processor's own lanes"][n], start.elapsed().as_secs_f64() * 1e6 / points.len() as f64);
        }
        assert!(sums[0] == sums[1] && sums[1] == sums[2]);
    }
}
