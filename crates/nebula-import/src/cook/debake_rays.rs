// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! All of a point's rays through a model at once (debake.rs `Occluders::open`).
//!
//! The rule is `one`: a ray by itself through the tree of boxes that halves the model at each step. What it gives is in
//! every game file there is, and with it what it misses: where a ray runs along the edge of a box, a hit that lies on the
//! same edge is left out by the last bit of a number. A dozen of the disc's models have such corners.
//!
//! 256 rays a vertex, one after another, were three fifths of the time a disc's models took. The rays of a point have one
//! origin, so they go side by side, eight neighbours to a block, through a tree of their own (`Quick`): one that is made
//! for few steps, whose boxes are a little too large, and which is walked in 32-bit numbers with room for their rounding.
//! It leaves out nothing that the rule can find (short of a ray within a billionth of a triangle's own plane, whose hit is
//! chance), so a ray's nearest hit there is the rule's or nearer. It is the rule's where the ray meets the box of the hit's
//! own leaf in the rule's tree: that box lies in all those above it, and so do the numbers it is tested by, each rounded the
//! same way. That is one test a ray; the few it fails for are asked again by the rule. So the answers are the rule's, bit for
//! bit, on every processor.

use super::{cross, dot, sub, Node, Occluders, RAYS, V3};
use std::sync::OnceLock;

const LANES: usize = 8;
const BLOCKS: usize = RAYS / LANES;
/// How much larger a box is made, by the size of the numbers it is made of: some forty times what 32 bits round off.
const ROOM: f32 = 4e-6;
/// The most steps of the quick tree that are not halves.
const FREE: usize = 40;

/// One ray through the rule's tree: how far it goes before it meets a triangle, `reach` at most.
fn one(tree: &Occluders, from: V3, to: V3, reach: f64) -> f64 {
    let inverse = inverse(to);
    let mut best = reach;
    let mut stack = [0u32; 66];
    let mut top = usize::from(!tree.nodes.is_empty());
    while top > 0 {
        top -= 1;
        let k = stack[top];
        let node = &tree.nodes[k as usize];
        if !meets(node, from, inverse, best) {
            continue;
        }
        if node.count == 0 {
            (stack[top], stack[top + 1]) = (k + 1, node.at);
            top += 2;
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

fn inverse(to: V3) -> V3 {
    to.map(|d| 1.0 / if d.abs() < 1e-12 { 1e-12f64.copysign(d) } else { d })
}

/// Whether a ray meets a box of the rule's tree before it is `best` far.
fn meets(node: &Node, from: V3, inverse: V3, best: f64) -> bool {
    let (mut near, mut far) = (0.0f64, best);
    for a in 0..3 {
        let (t0, t1) = ((node.low[a] - from[a]) * inverse[a], (node.high[a] - from[a]) * inverse[a]);
        near = near.max(t0.min(t1));
        far = far.min(t0.max(t1));
    }
    near <= far
}

/// The tree the rays of a point go through together.
#[derive(Default)]
pub(super) struct Quick {
    nodes: Vec<Node>,
    faces: Vec<Face>,
}

/// A triangle (a corner and two edges), how long its edges are, and its leaf in the rule's tree.
#[derive(Clone, Copy)]
struct Face {
    at: [V3; 3],
    long: [f32; 2],
    leaf: u32,
}

const NO_BOX: [V3; 2] = [[f64::MAX; 3], [f64::MIN; 3]];

fn join(a: [V3; 2], b: [V3; 2]) -> [V3; 2] {
    [[0, 1, 2].map(|k: usize| a[0][k].min(b[0][k])), [0, 1, 2].map(|k: usize| a[1][k].max(b[1][k]))]
}

impl Face {
    fn around(&self) -> [V3; 2] {
        let [a, e, f] = self.at;
        let of = |by: fn(f64, f64) -> f64| [0, 1, 2].map(|k: usize| by(by(a[k], a[k] + e[k]), a[k] + f[k]));
        [of(f64::min), of(f64::max)]
    }

    fn middle(&self, axis: usize) -> f64 {
        let [a, e, f] = self.at;
        a[axis] + (e[axis] + f[axis]) / 3.0
    }
}

impl Quick {
    pub fn new(nodes: &[Node], triangles: &[[V3; 3]]) -> Quick {
        let of_leaf = |(leaf, node): (usize, &Node)| {
            let own = &triangles[node.at as usize..][..node.count as usize];
            own.iter().map(move |&at| Face { at, long: [at[1], at[2]].map(|e| dot(e, e).sqrt() as f32), leaf: leaf as u32 }).collect::<Vec<_>>()
        };
        let mut faces: Vec<Face> = nodes.iter().enumerate().filter(|(_, n)| n.count != 0).flat_map(of_leaf).collect();
        let mut out = Quick { nodes: Vec::with_capacity(faces.len()), faces: Vec::new() };
        if !faces.is_empty() {
            out.build(&mut faces, 0, 0);
        }
        out.faces = faces;
        out
    }

    fn build(&mut self, faces: &mut [Face], first: usize, depth: usize) {
        let mut around = NO_BOX;
        let mut middles = NO_BOX;
        for face in faces.iter() {
            around = join(around, face.around());
            middles = join(middles, [[0, 1, 2].map(|a| face.middle(a)); 2]);
        }
        let me = self.nodes.len();
        self.nodes.push(Node { low: around[0], high: around[1], at: first as u32, count: faces.len() as u32 });
        if faces.len() <= 4 {
            return;
        }
        let split = if depth < FREE { cheapest(faces, middles) } else { 0 };
        // Past FREE steps the tree halves at each, so its depth has an end whatever the model.
        let split = if split != 0 { split } else {
            let long = |a: usize| middles[1][a] - middles[0][a];
            let axis = (0..3).max_by(|&a, &b| long(a).total_cmp(&long(b))).unwrap_or(0);
            faces.select_nth_unstable_by(faces.len() / 2, |x, y| x.middle(axis).total_cmp(&y.middle(axis)));
            faces.len() / 2
        };
        let (left, right) = faces.split_at_mut(split);
        self.build(left, first, depth + 1);
        self.nodes[me].at = self.nodes.len() as u32;
        self.nodes[me].count = 0;
        self.build(right, first + split, depth + 1);
    }
}

/// Sorts faces to the sides of the plane that the fewest rays have to look past (a side costs its box's surface by its
/// faces); how many stand on the first side. 0: no plane parts them.
fn cheapest(faces: &mut [Face], middles: [V3; 2]) -> usize {
    const PLACES: usize = 16;
    type Side = ([V3; 2], usize);
    let place = |face: &Face, a: usize| (((face.middle(a) - middles[0][a]) / (middles[1][a] - middles[0][a]) * PLACES as f64) as usize).min(PLACES - 1);
    let cost = |(around, count): Side| {
        let [x, y, z] = sub(around[1], around[0]);
        if count == 0 { 0.0 } else { (x * y + y * z + z * x) * count as f64 }
    };
    let add = |a: Side, b: Side| (join(a.0, b.0), a.1 + b.1);
    let mut best = (f64::MAX, 0, 0);
    for a in (0..3).filter(|&a| middles[1][a] > middles[0][a]) {
        let mut places = [(NO_BOX, 0); PLACES];
        for face in faces.iter() {
            let to = &mut places[place(face, a)];
            *to = add(*to, (face.around(), 1));
        }
        let mut after = [0.0; PLACES];
        let mut side = (NO_BOX, 0);
        for n in (1..PLACES).rev() {
            side = add(side, places[n]);
            after[n] = cost(side);
        }
        let mut side = (NO_BOX, 0);
        for n in 1..PLACES {
            side = add(side, places[n - 1]);
            let both = cost(side) + after[n];
            if side.1 != 0 && side.1 != faces.len() && both < best.0 {
                best = (both, a, n);
            }
        }
    }
    let mut first = 0;
    for n in 0..faces.len() {
        if place(&faces[n], best.1) < best.2 {
            faces.swap(n, first);
            first += 1;
        }
    }
    first
}

/// A distance in 32 bits, never less than it is.
#[inline(always)]
fn about(far: f64) -> f32 {
    far as f32 * (1.0 + ROOM)
}

/// Eight rays: their ways, the inverse of those, how far each goes (its nearest hit so far) and the face it met. The
/// ways, the inverses and (`about`) the distances in 32 bits as well.
#[repr(align(64))]
#[derive(Clone, Copy)]
struct Block {
    way: [[f32; LANES]; 3],
    inverse: [[f32; LANES]; 3],
    about: [f32; LANES],
    to: [[f64; LANES]; 3],
    best: [f64; LANES],
    face: [u32; LANES],
}

// f32::min asks for NaN as well; there is none here, and these are one instruction.
#[inline(always)]
fn least(a: f32, b: f32) -> f32 {
    if a < b { a } else { b }
}

#[inline(always)]
fn most(a: f32, b: f32) -> f32 {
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

/// How far each ray from `from` goes before it meets a triangle, `reach` at most. `to`: their ways (unit), all of them on
/// `normal`'s side.
pub(super) fn nearest(tree: &Occluders, from: V3, normal: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    #[cfg(target_arch = "x86_64")]
    if std::arch::is_x86_feature_detected!("avx") {
        // SAFETY: the processor has it.
        return unsafe { nearest_avx(tree, from, normal, to, reach) };
    }
    walk(tree, from, normal, to, reach)
}

/// The same code, compiled for lanes twice as wide: no operation is fused or left out, so it gives the same bits.
#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx")]
unsafe fn nearest_avx(tree: &Occluders, from: V3, normal: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    walk(tree, from, normal, to, reach)
}

#[inline(always)]
fn walk(tree: &Occluders, from: V3, normal: V3, to: &[V3; RAYS], reach: f64) -> [f64; RAYS] {
    let (places, quick) = (places(), &tree.quick);
    let mut rays = [Block { way: [[0.0; LANES]; 3], inverse: [[0.0; LANES]; 3], about: [about(reach); LANES], to: [[0.0; LANES]; 3], best: [reach; LANES], face: [u32::MAX; LANES] }; BLOCKS];
    for (place, &ray) in places.iter().enumerate() {
        let (block, lane) = (place / LANES, place % LANES);
        let to = to[ray as usize];
        for (a, inverse) in inverse(to).map(|v| v as f32).into_iter().enumerate() {
            rays[block].to[a][lane] = to[a];
            rays[block].way[a][lane] = to[a] as f32;
            rays[block].inverse[a][lane] = inverse;
        }
    }
    // A node's box from the rays' origin, with room; and how far off it is (squared), None where no ray can meet it: past
    // them all, or behind the point.
    let (normal, past) = (normal.map(|n| n as f32), about(reach) * about(reach) * (1.0 + ROOM));
    let seen = |k: u32| {
        let node = &quick.nodes[k as usize];
        let (mut low, mut high) = ([0.0f32; 3], [0.0f32; 3]);
        let (mut off, mut before) = (0.0, 0.0);
        for a in 0..3 {
            let (l, h) = ((node.low[a] - from[a]) as f32, (node.high[a] - from[a]) as f32);
            let room = (l.abs() + h.abs()) * ROOM;
            (low[a], high[a]) = (l - room, h + room);
            let gap = most(most(low[a], -high[a]), 0.0);
            off += gap * gap;
            before += most(low[a] * normal[a], high[a] * normal[a]);
        }
        (off <= past && before >= 0.0).then_some((off, low, high))
    };
    // The nodes to come, each with its box and the rays that met the one above it.
    let mut stack = [(0u32, [0.0f32; 3], [0.0f32; 3], 0u32, [0u8; BLOCKS]); FREE + 34];
    let mut top = 0;
    if let Some((_, low, high)) = (!quick.nodes.is_empty()).then(|| seen(0)).flatten() {
        stack[0] = (0, low, high, u32::MAX, [u8::MAX; BLOCKS]);
        top = 1;
    }
    while top > 0 {
        top -= 1;
        let (k, low, high, mut blocks, mut lanes) = stack[top];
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
        let node = &quick.nodes[k as usize];
        if node.count == 0 {
            // The nearer one first: what it holds hides what is in the other.
            let (one, other) = (seen(k + 1).map(|s| (k + 1, s)), seen(node.at).map(|s| (node.at, s)));
            let turned = matches!((&one, &other), (Some((_, one)), Some((_, other))) if one.0 < other.0);
            for (k, (_, low, high)) in if turned { [other, one] } else { [one, other] }.into_iter().flatten() {
                stack[top] = (k, low, high, blocks, lanes);
                top += 1;
            }
            continue;
        }
        for n in node.at..node.at + node.count {
            let face = Seen::new(&quick.faces[n as usize], from);
            let mut left = blocks;
            while left != 0 {
                let b = left.trailing_zeros() as usize;
                left &= left - 1;
                if rays[b].may_hit(&face) & lanes[b] != 0 {
                    rays[b].hit(from, &quick.faces[n as usize].at, n, lanes[b]);
                }
            }
        }
    }
    let mut out = [0.0; RAYS];
    for (place, &ray) in places.iter().enumerate() {
        let (block, lane, to) = (&rays[place / LANES], place % LANES, to[ray as usize]);
        let (best, face) = (block.best[lane], block.face[lane]);
        let sure = face == u32::MAX || meets(&tree.nodes[quick.faces[face as usize].leaf as usize], from, inverse(to), best);
        out[ray as usize] = if sure { best } else { one(tree, from, to, reach) };
    }
    out
}

/// A face from the rays' origin, in 32 bits, and how much its numbers may be off.
struct Seen {
    e: [f32; 3],
    f: [f32; 3],
    s: [f32; 3],
    q: [f32; 3],
    along: f32,
    off: [f32; 4],
}

impl Seen {
    #[inline(always)]
    fn new(face: &Face, from: V3) -> Seen {
        let [a, e, f] = face.at;
        let s = sub(from, a);
        let q = cross(s, e);
        let [long_e, long_f] = face.long;
        let far = dot(s, s).sqrt() as f32;
        // Each number is a sum of six products of its vectors' parts: ROOM is some ten times what they round off.
        let off = [long_e * long_f, far * long_f, far * long_e, far * long_e * long_f].map(|v| v * ROOM);
        let narrow = |v: V3| v.map(|v| v as f32);
        Seen { e: narrow(e), f: narrow(f), s: narrow(s), q: narrow(q), along: dot(f, q) as f32, off }
    }
}

impl Block {
    /// The rays that meet a box before what they have hit.
    #[inline(always)]
    fn meet(&self, low: [f32; 3], high: [f32; 3]) -> u8 {
        let (mut near, mut far) = ([0.0f32; LANES], self.about);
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

    /// The rays that `hit` may find to meet a face: its numbers without the division, each with the room its rounding
    /// needs. Most faces are missed by all eight.
    #[inline(always)]
    fn may_hit(&self, face: &Seen) -> u8 {
        let (way, [off_det, off_u, off_v, off_t]) = (&self.way, face.off);
        let mut on = [false; LANES];
        for n in 0..LANES {
            let (e, f, s, q) = (face.e, face.f, face.s, face.q);
            let p = [way[1][n] * f[2] - way[2][n] * f[1], way[2][n] * f[0] - way[0][n] * f[2], way[0][n] * f[1] - way[1][n] * f[0]];
            let det = e[0] * p[0] + e[1] * p[1] + e[2] * p[2];
            let u = s[0] * p[0] + s[1] * p[1] + s[2] * p[2];
            let v = way[0][n] * q[0] + way[1][n] * q[1] + way[2][n] * q[2];
            let (size, turned) = (det.abs(), if det < 0.0 { -1.0 } else { 1.0 });
            let (u, v, t) = (u * turned, v * turned, face.along * turned);
            let inside = (u >= -off_u) & (v >= -off_v) & (u + v <= size + off_det + off_u + off_v);
            let before = (t >= -off_t) & (t <= self.about[n] * (size + off_det) + off_t);
            // Edge on, not even the sign is sure.
            on[n] = (inside & before) | (size <= off_det);
        }
        let mut may = 0;
        for n in 0..LANES {
            may |= u8::from(on[n]) << n;
        }
        may
    }

    /// The rule's test of a triangle (Moller and Trumbore's) for the rays of `lanes`.
    #[inline(always)]
    fn hit(&mut self, from: V3, &[a, e, f]: &[V3; 3], face: u32, lanes: u8) {
        let s = sub(from, a);
        let q = cross(s, e);
        let along = dot(f, q);
        let to = &self.to;
        for n in 0..LANES {
            let p = [to[1][n] * f[2] - to[2][n] * f[1], to[2][n] * f[0] - to[0][n] * f[2], to[0][n] * f[1] - to[1][n] * f[0]];
            let det = e[0] * p[0] + e[1] * p[1] + e[2] * p[2];
            let u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det;
            let v = (to[0][n] * q[0] + to[1][n] * q[1] + to[2][n] * q[2]) / det;
            let t = along / det;
            let on = (lanes >> n & 1 != 0) & (det.abs() >= 1e-14) & (u >= 0.0) & (u <= 1.0) & (v >= 0.0) & (u + v <= 1.0) & (t > 0.0) & (t < self.best[n]);
            self.best[n] = if on { t } else { self.best[n] };
            self.about[n] = about(self.best[n]);
            self.face[n] = if on { face } else { self.face[n] };
        }
    }
}

#[cfg(test)]
mod tests {
    use super::super::Posed;
    use super::*;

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
                let normal = if round % 3 == 0 { [[1.0, 0.0, 0.0], [0.0, -1.0, 0.0], [0.0, 0.0, 1.0]][point % 3] } else { super::super::unit([0; 3].map(|_| random.next() - 0.5)) };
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
                // All on the normal's side, or flat along the surface.
                for way in to.iter_mut().filter(|way| dot(**way, normal) < 0.0) {
                    *way = way.map(|d| -d);
                }
                let reach = [1e9, 50.0, 7.0][point % 3];
                let rule = to.map(|to| one(&tree, from, to, reach).to_bits());
                hits += rule.iter().filter(|&&t| t != reach.to_bits()).count();
                assert_eq!(rule, nearest(&tree, from, normal, &to, reach).map(f64::to_bits), "round {round}, point {point}");
                assert_eq!(rule, walk(&tree, from, normal, &to, reach).map(f64::to_bits), "round {round}, point {point}: without the wide lanes");
            }
        }
        assert!(hits > 10_000, "{hits} hits say little");
        let empty = Occluders::new(&[]);
        assert_eq!(nearest(&empty, [0.0; 3], [0.0, 1.0, 0.0], &[[0.0, 1.0, 0.0]; RAYS], 3.0), [3.0; RAYS]);
    }

    /// A ray that all but lies in a triangle's plane: in 32 bits not even the side that it comes from is sure.
    #[test]
    fn a_face_seen_edge_on_is_found() {
        let mut random = Random(0x2545_F491_4F6C_DD1D);
        let mut hits = 0;
        for round in 0..200 {
            let tree = Occluders::new(&[&shape(0, 40, &mut random)]);
            let [a, e, f] = tree.triangles[round % tree.triangles.len()];
            let unit = super::super::unit;
            let (normal, along) = (unit(cross(e, f)), unit([0, 1, 2].map(|k: usize| unit(e)[k] + unit(f)[k])));
            // Off the face, and all but on its corner.
            let near = [1.0, 1e-3, 1e-5][round % 3];
            let from: V3 = [0, 1, 2].map(|k: usize| a[k] - near * 0.4 * e[k] - near * 0.3 * f[k] + 1e-7 * normal[k]);
            let to: [V3; RAYS] = std::array::from_fn(|_| {
                let (u, v) = (random.next() * 0.6, random.next() * 0.4);
                unit([0, 1, 2].map(|k: usize| a[k] + u * e[k] + v * f[k] - from[k]))
            });
            let rule = to.map(|to| one(&tree, from, to, 1e9).to_bits());
            hits += rule.iter().filter(|&&t| t != 1e9f64.to_bits()).count();
            assert_eq!(rule, nearest(&tree, from, along, &to, 1e9).map(f64::to_bits), "round {round}");
        }
        assert!(hits > 10_000, "{hits} hits say little");
    }

    /// Each face a seventeenth as far off as the last: every plane parts one of them from the rest.
    #[test]
    fn the_quick_tree_has_an_end_to_its_depth() {
        let mut posed = Posed { positions: Vec::new(), normals: Vec::new(), indices: (0..720).collect() };
        for n in 0..240 {
            let at = -1e8 * 17f64.powi(-n);
            posed.positions.extend([[at, -1.0, -1.0], [at, 2.0, -1.0], [at, -1.0, 2.0]]);
            posed.normals.extend([[0.0, 1.0, 0.0]; 3]);
        }
        let tree = Occluders::new(&[&posed]);
        let to: [V3; RAYS] = std::array::from_fn(|n| super::super::unit([-1.0, 1e-3 * n as f64 / RAYS as f64, 1e-3]));
        let rule = to.map(|to| one(&tree, [0.0; 3], to, 1e9).to_bits());
        assert_eq!(rule, nearest(&tree, [0.0; 3], [-1.0, 0.0, 0.0], &to, 1e9).map(f64::to_bits));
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
                    0 => ways.map(|to| one(&tree, p, to, reach)),
                    1 => walk(&tree, p, [0.0, 1.0, 0.0], &ways, reach),
                    _ => nearest(&tree, p, [0.0, 1.0, 0.0], &ways, reach),
                };
                *sum = all.iter().fold(*sum, |s, t| s.wrapping_add(t.to_bits()));
            }
            println!("{}: {:.0} us a point", ["one at a time", "side by side", "with the processor's own lanes"][n], start.elapsed().as_secs_f64() * 1e6 / points.len() as f64);
        }
        assert!(sums[0] == sums[1] && sums[1] == sums[2]);
    }
}
