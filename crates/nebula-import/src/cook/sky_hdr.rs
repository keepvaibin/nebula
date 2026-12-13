//! A stage's sky as light: a cube in scene-linear colour made from the sky's own models, with the suns and moons that
//! are painted in them left out (the celestial record draws and shines them, and once is enough), and the stars taken
//! out of the picture as points with a place and a strength, so they stay sharp at any size.
//!
//! A planet or a wide lava sun stays in the picture, and its texels are marked: its light comes from the record, so the
//! sky's own light is summed without them.

use super::celestial::{Kind, Stage};
use super::debake::{cross, dot, luma, srgb_to_linear, unit, V3};
use super::debake_map::{Art, At, Laid};
use super::materials_table::shared_exponent;
use super::tev_split::{self, Cover};

/// The cells a side of a cube's face the stars are listed by (celestial_sky.hlsl kStarCells).
pub const STAR_CELLS: usize = 64;
/// How far past its edges a cell lists stars, radians: the widest spot one is drawn with.
const STAR_REACH: f64 = 0.012;

/// A star: its place in the sky's own space and its light, the art's white over one steradian as 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Star {
    pub toward: V3,
    pub light: V3,
}

pub struct Sky {
    pub side: usize,
    /// Six faces (+x -x +y -y +z -z), rows down, linear, the art's white as 1.
    pub light: Vec<V3>,
    /// Whether a body of the record shines in the texel's stead.
    pub own: Vec<bool>,
    pub stars: Vec<Star>,
}

/// The direction through a point of a face, its place 0 to 1 across and down (D3D's and Vulkan's order).
pub fn direction(face: usize, u: f64, v: f64) -> V3 {
    let (a, b) = (2.0 * u - 1.0, 2.0 * v - 1.0);
    unit(match face {
        0 => [1.0, -b, -a],
        1 => [-1.0, -b, a],
        2 => [a, 1.0, b],
        3 => [a, -1.0, -b],
        4 => [a, -b, 1.0],
        _ => [-a, -b, -1.0],
    })
}

/// The face a direction falls on and its place there.
pub fn place(d: V3) -> (usize, f64, f64) {
    let a = d.map(f64::abs);
    let (face, m, u, v) = if a[0] >= a[1] && a[0] >= a[2] {
        if d[0] > 0.0 { (0, a[0], -d[2], -d[1]) } else { (1, a[0], d[2], -d[1]) }
    } else if a[1] >= a[2] {
        if d[1] > 0.0 { (2, a[1], d[0], d[2]) } else { (3, a[1], d[0], -d[2]) }
    } else if d[2] > 0.0 {
        (4, a[2], d[0], -d[1])
    } else {
        (5, a[2], -d[0], -d[1])
    };
    (face, (u / m + 1.0) / 2.0, (v / m + 1.0) / 2.0)
}

/// The solid angle of a texel.
pub fn texel_angle(side: usize, x: usize, y: usize) -> f64 {
    let at = |x: f64, y: f64| (x * y).atan2((x * x + y * y + 1.0).sqrt());
    let c = |n: usize| 2.0 * n as f64 / side as f64 - 1.0;
    let (x0, x1, y0, y1) = (c(x), c(x + 1), c(y), c(y + 1));
    at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0)
}

/// Where a ray from the middle meets a triangle: how far, and the corners' shares.
fn meet(d: V3, p: [V3; 3]) -> Option<(f64, V3)> {
    let sub = |a: V3, b: V3| [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    let (e1, e2) = (sub(p[1], p[0]), sub(p[2], p[0]));
    let h = cross(d, e2);
    let det = dot(e1, h);
    if det.abs() < 1e-12 {
        return None;
    }
    let s = p[0].map(|v| -v);
    let u = dot(s, h) / det;
    let q = cross(s, e1);
    let v = dot(d, q) / det;
    let t = dot(e2, q) / det;
    (u >= -1e-9 && v >= -1e-9 && u + v <= 1.0 + 1e-9 && t > 0.0).then_some((t, [1.0 - u - v, u, v]))
}

/// A triangle's texels on a face: the bounds of what of it lies in front of the face's plane.
fn bounds(face: usize, side: usize, p: [V3; 3]) -> Option<[usize; 4]> {
    let (x, y, z) = (direction(face, 1.0, 0.5), direction(face, 0.5, 1.0), direction(face, 0.5, 0.5));
    // The face's own frame: its middle, and its ways across and down.
    let across = unit(cross(cross(z, x), z));
    let down = unit(cross(cross(z, y), z));
    let q = p.map(|p| [dot(p, across), dot(p, down), dot(p, z)]);
    let least = 1e-3 * q.iter().map(|q| q[2].abs().max(q[0].abs()).max(q[1].abs())).fold(0.0, f64::max);
    let mut lo = [f64::MAX; 2];
    let mut hi = [f64::MIN; 2];
    let mut add = |q: V3| {
        for k in 0..2 {
            let v = (q[k] / q[2] + 1.0) / 2.0 * side as f64;
            (lo[k], hi[k]) = (lo[k].min(v), hi[k].max(v));
        }
    };
    for k in 0..3 {
        let (a, b) = (q[k], q[(k + 1) % 3]);
        if a[2] >= least {
            add(a);
        }
        if (a[2] >= least) != (b[2] >= least) {
            let t = (least - a[2]) / (b[2] - a[2]);
            add([0, 1, 2].map(|c: usize| a[c] + (b[c] - a[c]) * t));
        }
    }
    let held = |v: f64| v.clamp(0.0, side as f64) as usize;
    (lo[0] < hi[0]).then(|| [held(lo[0].floor()), held(hi[0].ceil()), held(lo[1].floor()), held(hi[1].ceil())]).filter(|b| b[0] < b[1] && b[2] < b[3])
}

/// Draws the sky's models on a cube, the outermost first, from where they all stand: the camera. `stage` says which
/// painted bodies go and which stay marked.
pub fn draw(stage: &Stage, models: &[(&str, &Laid)], side: usize) -> anyhow::Result<Sky> {
    let count = 6 * side * side;
    let mut sky = Sky { side, light: vec![[0.0; 3]; count], own: vec![false; count], stars: Vec::new() };
    for (name, laid) in models {
        let mut depth = vec![f64::MAX; count];
        let order = |c: Cover| match c {
            Cover::Opaque | Cover::Cutout => 0,
            _ => 1,
        };
        let mut shapes: Vec<(u8, usize)> = Vec::new();
        let splits: Vec<Option<tev_split::Split>> = laid.ir.materials.iter().map(|m| tev_split::split(m).ok()).collect();
        for (k, s) in laid.ir.shapes.iter().enumerate() {
            if let Some(split) = splits.get(s.material as usize).and_then(Option::as_ref) {
                shapes.push((order(split.cover), k));
            }
        }
        shapes.sort();
        for (_, k) in shapes {
            let index = laid.ir.shapes[k].material as usize;
            let m = &laid.ir.materials[index];
            let split = splits[index].as_ref().expect("kept above");
            let body = stage.bodies.iter().find(|b| b.painted.as_ref().is_some_and(|p| p.model == *name && p.material == m.name));
            if body.is_some_and(|b| !in_the_picture(b.kind)) {
                continue;
            }
            let art = Art { laid, m, split };
            let posed = &laid.posed[k];
            for t in posed.indices.chunks_exact(3) {
                let corner = [0, 1, 2].map(|c: usize| t[c] as usize);
                let p = corner.map(|c| posed.positions[c]);
                for face in 0..6 {
                    let Some([x0, x1, y0, y1]) = bounds(face, side, p) else { continue };
                    for y in y0..y1 {
                        for x in x0..x1 {
                            let d = direction(face, (x as f64 + 0.5) / side as f64, (y as f64 + 0.5) / side as f64);
                            let n = (face * side + y) * side + x;
                            let Some((far, share)) = meet(d, p).filter(|m| m.0 <= depth[n]) else { continue };
                            let [r, g, b, a] = art.show(k, &At { corner, share }, false);
                            let a = a.clamp(0.0, 1.0);
                            let c = [r, g, b].map(|v| srgb_to_linear(v.clamp(0.0, 1.0)));
                            let under = sky.light[n];
                            sky.light[n] = match split.cover {
                                Cover::Opaque => c,
                                Cover::Cutout if a < 0.5 => continue,
                                Cover::Cutout => c,
                                Cover::Blend => [0, 1, 2].map(|k: usize| under[k] + (c[k] - under[k]) * a),
                                // Added whole where its factor is one, else by its alpha.
                                Cover::Add => [0, 1, 2].map(|k: usize| under[k] + c[k] * if m.blend_src == 1 { 1.0 } else { a }),
                                Cover::Modulate => [0, 1, 2].map(|k: usize| under[k] * c[k]),
                            };
                            if matches!(split.cover, Cover::Opaque | Cover::Cutout) {
                                depth[n] = far;
                                sky.own[n] = body.is_some();
                            } else if a > 0.5 && body.is_some() {
                                sky.own[n] = true;
                            }
                        }
                    }
                }
            }
        }
    }
    Ok(sky)
}

/// A stage's sky, cooked: drawn at twice the side and halved, its stars taken out.
pub fn cook(stage: &Stage, models: &[(&str, &Laid)], side: usize) -> anyhow::Result<Sky> {
    let mut sky = draw(stage, models, side * 2)?.halved();
    sky.take_stars();
    Ok(sky)
}

/// Whether a body stays painted in the sky (celestial_sky.hlsl in_the_cube): one that fills a part of it does; a sun's
/// or a moon's disc the renderer draws.
pub fn in_the_picture(kind: Kind) -> bool {
    matches!(kind, Kind::PlanetShine | Kind::LavaSun | Kind::GalaxyCore)
}

impl Sky {
    pub fn angle(&self, n: usize) -> f64 {
        let on = n % (self.side * self.side);
        texel_angle(self.side, on % self.side, on / self.side)
    }

    /// The sky at half the side, each texel the mean of its four by their solid angles: drawn large and halved, a map
    /// finer than the cube's texels keeps its mean and does not alias.
    pub fn halved(&self) -> Sky {
        let side = self.side / 2;
        let mut out = Sky { side, light: Vec::with_capacity(6 * side * side), own: Vec::with_capacity(6 * side * side), stars: self.stars.clone() };
        for n in 0..6 * side * side {
            let (face, y, x) = (n / (side * side), n / side % side, n % side);
            let (mut sum, mut over, mut own) = ([0.0; 3], 0.0, 0);
            for (dx, dy) in [(0, 0), (1, 0), (0, 1), (1, 1)] {
                let m = (face * self.side + 2 * y + dy) * self.side + 2 * x + dx;
                let a = self.angle(m);
                over += a;
                own += usize::from(self.own[m]);
                (0..3).for_each(|k| sum[k] += self.light[m][k] * a);
            }
            out.light.push(sum.map(|v| v / over));
            out.own.push(own >= 2);
        }
        out
    }

    /// All the light of the sky over the sphere, its stars with it.
    pub fn whole(&self) -> V3 {
        let mut sum = [0.0; 3];
        for (n, c) in self.light.iter().enumerate() {
            let a = self.angle(n);
            (0..3).for_each(|k| sum[k] += c[k] * a);
        }
        for s in &self.stars {
            (0..3).for_each(|k| sum[k] += s.light[k]);
        }
        sum
    }

    /// The mean light of the sky without the bodies the record shines for.
    pub fn fill(&self) -> V3 {
        let (mut sum, mut over) = ([0.0; 3], 0.0);
        for (n, c) in self.light.iter().enumerate() {
            let a = self.angle(n);
            over += a;
            if !self.own[n] {
                (0..3).for_each(|k| sum[k] += c[k] * a);
            }
        }
        sum.map(|v| v / f64::max(over, 1e-9))
    }

    /// Takes the stars out of the picture: a texel brighter than all its neighbours and three times the ring two texels
    /// out, no wider than that ring, is a star, and what it has over the ring is its light. The picture keeps the ring's
    /// light in its place, so the whole stays the same.
    pub fn take_stars(&mut self) {
        let side = self.side;
        let mut found: Vec<(usize, Star)> = Vec::new();
        let light = self.light.clone();
        let mut taken = vec![false; light.len()];
        for face in 0..6 {
            for y in 2..side - 2 {
                for x in 2..side - 2 {
                    let at = |dx: isize, dy: isize| (face * side + y.wrapping_add_signed(dy)) * side + x.wrapping_add_signed(dx);
                    let n = at(0, 0);
                    let own = luma(light[n]);
                    if own < 0.02 || self.own[n] || taken[n] {
                        continue;
                    }
                    let near = (-1..=1).flat_map(|dy| (-1..=1).map(move |dx| (dx, dy)));
                    if near.clone().any(|(dx, dy)| (dx, dy) != (0, 0) && luma(light[at(dx, dy)]) > own) {
                        continue;
                    }
                    let ring: Vec<V3> =
                        (-2..=2).flat_map(|dy: isize| (-2..=2).map(move |dx: isize| (dx, dy))).filter(|(dx, dy)| dx.abs().max(dy.abs()) == 2).map(|(dx, dy)| light[at(dx, dy)]).collect();
                    let brightest = ring.iter().map(|c| luma(*c)).fold(0.0, f64::max);
                    if own < 3.0 * brightest.max(0.005) {
                        continue;
                    }
                    let under = [0, 1, 2].map(|k: usize| ring.iter().map(|c| c[k]).sum::<f64>() / ring.len() as f64);
                    let (mut star, mut toward) = ([0.0; 3], [0.0; 3]);
                    for (dx, dy) in near {
                        let n = at(dx, dy);
                        if taken[n] {
                            continue;
                        }
                        let a = self.angle(n);
                        let over = [0, 1, 2].map(|k: usize| (light[n][k] - under[k]).max(0.0) * a);
                        let d = direction(face, (n % side) as f64 / side as f64 + 0.5 / side as f64, ((n / side) % side) as f64 / side as f64 + 0.5 / side as f64);
                        for k in 0..3 {
                            star[k] += over[k];
                            toward[k] += d[k] * luma(over);
                            self.light[n][k] = light[n][k] - over[k] / a;
                        }
                        taken[n] = true;
                    }
                    found.push((n, Star { toward: unit(toward), light: star }));
                }
            }
        }
        self.stars = found.into_iter().map(|f| f.1).collect();
    }

    /// The brightest spot that stands out of the sky about it: its place and how many times the sky's mean it is. A
    /// painted sun left in shows here.
    pub fn brightest(&self) -> (V3, f64) {
        let mean = luma(self.whole()) / (4.0 * std::f64::consts::PI);
        let n = (0..self.light.len()).max_by(|&a, &b| luma(self.light[a]).total_cmp(&luma(self.light[b]))).unwrap_or(0);
        let on = n % (self.side * self.side);
        let half = 0.5 / self.side as f64;
        let d = direction(n / (self.side * self.side), (on % self.side) as f64 / self.side as f64 + half, (on / self.side) as f64 / self.side as f64 + half);
        (d, luma(self.light[n]) / mean.max(1e-9))
    }

    /// The cells' first star and count, and the stars in the cells' order (a star near an edge is in both cells).
    pub fn cells(&self) -> (Vec<[u32; 2]>, Vec<Star>) {
        let mut lists: Vec<Vec<usize>> = vec![Vec::new(); 6 * STAR_CELLS * STAR_CELLS];
        for (i, s) in self.stars.iter().enumerate() {
            let mut cells = Vec::new();
            let side = unit(cross(s.toward, if s.toward[1].abs() < 0.9 { [0.0, 1.0, 0.0] } else { [1.0, 0.0, 0.0] }));
            let up = cross(side, s.toward);
            for k in 0..9 {
                let (sin, cos) = (f64::from(k) * std::f64::consts::FRAC_PI_4).sin_cos();
                let r = if k == 8 { 0.0 } else { STAR_REACH * std::f64::consts::SQRT_2 };
                let d = unit([0, 1, 2].map(|c: usize| s.toward[c] + (side[c] * cos + up[c] * sin) * r));
                let (face, u, v) = place(d);
                let cell = |x: f64| ((x * STAR_CELLS as f64) as usize).min(STAR_CELLS - 1);
                cells.push((face * STAR_CELLS + cell(v)) * STAR_CELLS + cell(u));
            }
            cells.sort_unstable();
            cells.dedup();
            cells.into_iter().for_each(|c| lists[c].push(i));
        }
        let (mut heads, mut stars) = (Vec::with_capacity(lists.len()), Vec::new());
        for list in lists {
            heads.push([stars.len() as u32, list.len() as u32]);
            stars.extend(list.into_iter().map(|i| self.stars[i]));
        }
        (heads, stars)
    }

    /// The cooked file: `NSKY`, version 1, the side, the stars' count, the sky's fill (three floats) and a spare; then
    /// the texels, three of nine bits and an exponent of five; then a bit a texel for the bodies'; then the cells; then
    /// the stars (place, light in the same form).
    pub fn to_bytes(&self) -> Vec<u8> {
        let (cells, stars) = self.cells();
        let mut out = Vec::with_capacity(32 + self.light.len() * 5 + cells.len() * 8 + stars.len() * 16);
        out.extend(b"NSKY");
        for w in [1, self.side as u32, stars.len() as u32] {
            out.extend(w.to_le_bytes());
        }
        self.fill().iter().chain([&0.0]).for_each(|v| out.extend((*v as f32).to_le_bytes()));
        self.light.iter().for_each(|c| out.extend(shared_exponent(c.map(|v| v as f32)).to_le_bytes()));
        for eight in self.own.chunks(8) {
            out.push(eight.iter().enumerate().fold(0, |b, (k, &own)| b | u8::from(own) << k));
        }
        out.resize(out.len().next_multiple_of(4), 0);
        cells.iter().flatten().for_each(|w| out.extend(w.to_le_bytes()));
        for s in &stars {
            s.toward.iter().for_each(|v| out.extend((*v as f32).to_le_bytes()));
            out.extend(shared_exponent(s.light.map(|v| v as f32)).to_le_bytes());
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dark(side: usize) -> Sky {
        Sky { side, light: vec![[0.01, 0.012, 0.02]; 6 * side * side], own: vec![false; 6 * side * side], stars: Vec::new() }
    }

    #[test]
    fn a_direction_and_its_place_on_the_cube_are_one() {
        for n in 0..6000 {
            let (z, a) = (1.0 - 2.0 * (n as f64 + 0.5) / 6000.0, n as f64 * 2.399963);
            let r = (1.0 - z * z).sqrt();
            let d = [r * a.cos(), z, r * a.sin()];
            let (face, u, v) = place(d);
            let back = direction(face, u, v);
            assert!((0..3).all(|k| (back[k] - d[k]).abs() < 1e-9), "{d:?} {back:?}");
        }
        let whole: f64 = (0..32 * 32).map(|n| texel_angle(32, n % 32, n / 32)).sum::<f64>() * 6.0;
        assert!((whole - 4.0 * std::f64::consts::PI).abs() < 1e-9);
    }

    #[test]
    fn stars_leave_the_picture_and_their_light_stays() {
        let mut sky = dark(64);
        let spot = |x: usize, y: usize| (4 * 64 + y) * 64 + x;
        sky.light[spot(20, 30)] = [0.9, 0.9, 0.8];
        sky.light[spot(21, 30)] = [0.4, 0.4, 0.4];
        sky.light[spot(50, 10)] = [0.5, 0.2, 0.1];
        // A bright cloud is no star.
        for y in 40..52 {
            for x in 30..44 {
                sky.light[spot(x, y)] = [0.5; 3];
            }
        }
        let before = sky.whole();
        sky.take_stars();
        assert_eq!(sky.stars.len(), 2);
        let after = sky.whole();
        assert!((0..3).all(|k| (after[k] / before[k] - 1.0).abs() < 1e-9), "{before:?} {after:?}");
        assert!(luma(sky.light[spot(20, 30)]) < 0.02 && luma(sky.light[spot(36, 46)]) > 0.49);
        // Between the two texels, nearer the brighter.
        let (_, u, _) = place(sky.stars[1].toward);
        assert!(u * 64.0 > 20.5 && u * 64.0 < 21.0, "{}", u * 64.0);
        // Every star is found through the cell its own place and its edges fall in.
        let (cells, listed) = sky.cells();
        for s in &sky.stars {
            let (face, u, v) = place(s.toward);
            let c = cells[(face * STAR_CELLS + (v * 64.0) as usize) * STAR_CELLS + (u * 64.0) as usize];
            assert!(listed[c[0] as usize..(c[0] + c[1]) as usize].contains(s));
        }
        let bytes = sky.to_bytes();
        assert_eq!(bytes.len(), 32 + 6 * 64 * 64 * 4 + 6 * 64 * 64 / 8 + cells.len() * 8 + listed.len() * 16);
    }

    #[test]
    fn the_bytes_are_the_renderers() {
        // pbr_tests.cpp `a_sky_is_read` makes this sky by the same rule and has the same sum of its bytes, the mean
        // light (words 4 to 7) left out of both.
        let part = |n: usize, by: usize| (n % by) as f32 / by as f32;
        let light = (0..384).map(|n| [part(n, 7), 3.0 * part(n, 5), 0.25].map(f64::from)).collect();
        let sky = Sky { side: 8, light, own: (0..384).map(|n| n % 3 == 0).collect(), stars: Vec::new() };
        let mut bytes = sky.to_bytes();
        bytes[16..32].fill(0);
        let sum = bytes.iter().fold(0xCBF2_9CE4_8422_2325u64, |h, &b| (h ^ u64::from(b)).wrapping_mul(0x100_0000_01B3));
        assert_eq!(sum, 0x71AA_9937_BEDE_D420);
    }

    #[test]
    fn a_sky_halved_keeps_its_light() {
        let mut sky = dark(16);
        for (n, c) in sky.light.iter_mut().enumerate() {
            *c = [(n % 7) as f64 / 7.0, (n % 5) as f64, 0.3];
        }
        let (a, b) = (sky.whole(), sky.halved().whole());
        assert!((0..3).all(|k| (a[k] / b[k] - 1.0).abs() < 1e-9), "{a:?} {b:?}");
    }

    #[test]
    fn a_bodys_texels_are_not_the_skys_light() {
        let mut sky = dark(16);
        let bare = sky.fill();
        sky.light[..256].fill([1.0; 3]);
        sky.own[..256].fill(true);
        let with = sky.fill();
        assert!((0..3).all(|k| with[k] < bare[k]) && (with[0] / bare[0] - 5.0 / 6.0).abs() < 1e-9);
    }
}
