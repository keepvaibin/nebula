//! A stage's sky as light: a cube in scene-linear colour made from the sky's own models, with the suns and moons that
//! are painted in them left out (the celestial record draws and shines them, and once is enough), and the stars taken
//! out of the picture as points with a place and a strength, so they stay sharp at any size.
//!
//! A planet or a wide lava sun stays in the picture, and its texels are marked: its light comes from the record, so the
//! sky's own light is summed without them.

use super::celestial::{Kind, Stage};
use super::debake::{cross, dot, luma, srgb_to_linear, unit, V3};
use super::debake_map::{Art, At, Laid, TOGETHER};
use super::art_split::{self, Cover};

/// The cells a side of a cube's face the stars are listed by (celestial_sky.hlsl kStarCells).
pub const STAR_CELLS: usize = 64;
/// How far past its edges a cell lists stars, radians: the widest spot one is drawn with.
const STAR_REACH: f64 = 0.012;
/// How far from a sky's brightest texel its glow is weighed for its middle, degrees (`Sky::brightest_open`).
pub const SKY_SUN_SPREAD: f64 = 12.0;
/// How far above and below a sky's brightest part its ring of sky at the same height reaches, degrees.
pub const SKY_SUN_RING: f64 = 3.0;
/// The side a sky's brightest part is found at: each texel the mean of the finer ones under it, so that no one bright
/// texel of the art stands for a glow.
pub const SKY_SUN_SIDE: usize = 256;

/// A star: its place in the sky's own space and its light, the art's white over one steradian as 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Star {
    pub toward: V3,
    pub light: V3,
}

/// A texel's light. A sky of 4096 a side has a hundred million.
pub type Texel = [f32; 3];

fn wide(c: Texel) -> V3 {
    c.map(f64::from)
}

pub struct Sky {
    pub side: usize,
    /// Six faces (+x -x +y -y +z -z), rows down, linear, the art's white as 1.
    pub light: Vec<Texel>,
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

/// The solid angle of a texel: exact, or for one so small that the two are one to a millionth, its middle's.
pub fn texel_angle(side: usize, x: usize, y: usize) -> f64 {
    if side >= 1024 {
        let middle = |n: usize| (2 * n + 1) as f64 / side as f64 - 1.0;
        let (u, v) = (middle(x), middle(y));
        let far = u * u + v * v + 1.0;
        return 4.0 / (side * side) as f64 / (far * far.sqrt());
    }
    let at = |x: f64, y: f64| (x * y).atan2((x * x + y * y + 1.0).sqrt());
    let c = |n: usize| 2.0 * n as f64 / side as f64 - 1.0;
    let (x0, x1, y0, y1) = (c(x), c(x + 1), c(y), c(y + 1));
    at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0)
}

/// `texel_angle` of every texel of a face, its rows on end.
fn texel_angles(side: usize) -> Vec<f64> {
    if side >= 1024 {
        return (0..side * side).map(|n| texel_angle(side, n % side, n / side)).collect();
    }
    // Four texels share a corner, and all six faces a texel's angle.
    let c = |n: usize| 2.0 * n as f64 / side as f64 - 1.0;
    let row = |y: f64| -> Vec<f64> { (0..=side).map(c).map(|x| (x * y).atan2((x * x + y * y + 1.0).sqrt())).collect() };
    let mut over = row(c(0));
    let mut angles = Vec::with_capacity(side * side);
    for y in 0..side {
        let under = row(c(y + 1));
        angles.extend((0..side).map(|x| under[x + 1] - under[x] - over[x + 1] + over[x]));
        over = under;
    }
    angles
}

/// Where rays from the middle meet a triangle: whether they do, how far, and the corners' shares.
struct Meets {
    meets: [bool; TOGETHER],
    far: [f64; TOGETHER],
    shares: [[f64; TOGETHER]; 3],
}

#[inline(always)]
fn meet(d: &[V3; TOGETHER], p: [V3; 3]) -> Meets {
    let sub = |a: V3, b: V3| [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    let (e1, e2) = (sub(p[1], p[0]), sub(p[2], p[0]));
    let s = p[0].map(|v| -v);
    let q = cross(s, e1);
    let along = dot(e2, q);
    let mut out = Meets { meets: [false; TOGETHER], far: [0.0; TOGETHER], shares: [[0.0; TOGETHER]; 3] };
    for n in 0..TOGETHER {
        let h = cross(d[n], e2);
        let det = dot(e1, h);
        let (u, v, t) = (dot(s, h) / det, dot(d[n], q) / det, along / det);
        out.meets[n] = (det.abs() >= 1e-12) & (u >= -1e-9) & (v >= -1e-9) & (u + v <= 1.0 + 1e-9) & (t > 0.0);
        out.far[n] = t;
        (out.shares[0][n], out.shares[1][n], out.shares[2][n]) = (1.0 - u - v, u, v);
    }
    out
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

/// How many rows of a face are drawn or halved at once: each worker holds as many, at twice the side.
const BAND: usize = 16;

/// A cube's texels in bands of rows, each with its face and its first row: every worker writes its own.
fn bands<'a>(side: usize, light: &'a mut [Texel], own: &'a mut [bool]) -> Vec<(usize, usize, &'a mut [Texel], &'a mut [bool])> {
    let rows = BAND.min(side);
    let one = light.chunks_mut(rows * side).zip(own.chunks_mut(rows * side));
    one.enumerate().map(|(n, (light, own))| (n * rows / side, n * rows % side, light, own)).collect()
}

/// The largest side a face is cooked at.
pub const SIDE_MOST: usize = 4096;
/// The smallest: a sky of plain colours.
pub const SIDE_LEAST: usize = 64;

/// A sky's models with their split stages, ready to draw.
pub struct Drawn<'a> {
    models: Vec<(&'a str, &'a Laid<'a>, Vec<Option<art_split::Split>>)>,
}

impl<'a> Drawn<'a> {
    /// The models of a sky, the outermost first.
    pub fn new(models: &[(&'a str, &'a Laid<'a>)]) -> Drawn<'a> {
        Drawn { models: models.iter().map(|&(name, laid)| (name, laid, laid.ir.materials.iter().map(|m| art_split::split(m).ok()).collect())).collect() }
    }

    /// The side at which a face's texel is no larger than the finest of the art's (nine tenths of the sky's drawn area
    /// counted), a power of two: what a larger cube would add is nothing but the same texels again.
    pub fn side(&self) -> usize {
        // (how many of its map's texels lie in a steradian, over how many steradians), a triangle.
        let mut fine: Vec<(f64, f64)> = Vec::new();
        for (_, laid, splits) in &self.models {
            for (k, shape) in laid.ir.shapes.iter().enumerate() {
                let index = shape.material as usize;
                let (Some(m), Some(Some(split))) = (laid.ir.materials.get(index), splits.get(index)) else { continue };
                let mut maps = std::collections::BTreeSet::new();
                split.art.iter().for_each(|&id| split.full.maps(id, &mut maps));
                let (mesh, posed) = (&laid.meshes[k], &laid.posed[k]);
                let art = Art::new(laid, m, split);
                for t in posed.indices.chunks_exact(3) {
                    let corner = [0, 1, 2].map(|c: usize| t[c] as usize);
                    let p = corner.map(|c| posed.positions[c]);
                    let solid = solid_angle(p);
                    let most = maps
                        .iter()
                        .filter(|f| !mesh.indices.is_empty() && !f.warped)
                        .filter_map(|f| {
                            let (picture, _) = laid.picture(m, f.map)?;
                            let at = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]].map(|share| art.coordinate(k, f.coord, &At { corner, share }));
                            let side = |a: usize| [(at[a][0] - at[0][0]) * picture.width as f64, (at[a][1] - at[0][1]) * picture.height as f64];
                            let (a, b) = (side(1), side(2));
                            Some((a[0] * b[1] - a[1] * b[0]).abs() / 2.0)
                        })
                        .fold(0.0, f64::max);
                    if solid > 1e-9 {
                        fine.push((most / solid, solid));
                    }
                }
            }
        }
        fine.sort_by(|a, b| a.0.total_cmp(&b.0));
        let whole: f64 = fine.iter().map(|f| f.1).sum();
        let mut under = 0.0;
        let dense = fine.iter().find(|f| {
            under += f.1;
            under >= 0.9 * whole
        });
        // At a face's middle a texel spans 2 / side radians.
        let side = dense.map_or(0.0, |d| 2.0 * d.0.sqrt());
        (side.ceil().min(SIDE_MOST as f64) as usize).next_power_of_two().clamp(SIDE_LEAST, SIDE_MOST)
    }

    /// Some rows of a face, from where the models all stand: the camera. `stage` says which painted bodies go and which
    /// stay marked.
    fn band(&self, stage: &Stage, face: usize, side: usize, rows: std::ops::Range<usize>) -> (Vec<Texel>, Vec<bool>) {
        #[cfg(target_arch = "x86_64")]
        if std::arch::is_x86_feature_detected!("avx") {
            // SAFETY: the processor has it.
            return unsafe { self.band_avx(stage, face, side, rows) };
        }
        self.band_of(stage, face, side, rows)
    }

    /// The same code, compiled for lanes twice as wide: no operation is fused or left out, so it gives the same bits.
    #[cfg(target_arch = "x86_64")]
    #[target_feature(enable = "avx")]
    unsafe fn band_avx(&self, stage: &Stage, face: usize, side: usize, rows: std::ops::Range<usize>) -> (Vec<Texel>, Vec<bool>) {
        self.band_of(stage, face, side, rows)
    }

    #[inline(always)]
    fn band_of(&self, stage: &Stage, face: usize, side: usize, rows: std::ops::Range<usize>) -> (Vec<Texel>, Vec<bool>) {
        let count = rows.len() * side;
        let (mut light, mut own) = (vec![[0.0; 3]; count], vec![false; count]);
        for (name, laid, splits) in &self.models {
            let mut depth = vec![f64::MAX; count];
            let order = |c: Cover| u8::from(!matches!(c, Cover::Opaque | Cover::Cutout));
            let mut shapes: Vec<(u8, usize)> = Vec::new();
            for (k, s) in laid.ir.shapes.iter().enumerate() {
                if let Some(split) = splits.get(s.material as usize).and_then(Option::as_ref) {
                    shapes.push((order(split.cover), k));
                }
            }
            shapes.sort_unstable();
            for (_, k) in shapes {
                let index = laid.ir.shapes[k].material as usize;
                let m = &laid.ir.materials[index];
                let split = splits[index].as_ref().expect("kept above");
                let body = stage.bodies.iter().find(|b| b.painted.as_ref().is_some_and(|p| p.model == *name && p.material == m.name));
                if body.is_some_and(|b| !in_the_picture(b.kind)) {
                    continue;
                }
                let art = Art::new(laid, m, split);
                let posed = &laid.posed[k];
                for t in posed.indices.chunks_exact(3) {
                    let corner = [0, 1, 2].map(|c: usize| t[c] as usize);
                    let p = corner.map(|c| posed.positions[c]);
                    let Some([x0, x1, y0, y1]) = bounds(face, side, p) else { continue };
                    let mut triangle = None;
                    for (y, x) in (y0.max(rows.start)..y1.min(rows.end)).flat_map(|y| (x0..x1).step_by(TOGETHER).map(move |x| (y, x))) {
                        // A row's texels some at a time: no triangle has a texel twice.
                        let ways = std::array::from_fn(|n| direction(face, ((x + n) as f64 + 0.5) / side as f64, (y as f64 + 0.5) / side as f64));
                        let mut met = meet(&ways, p);
                        let at = (y - rows.start) * side + x;
                        for n in 0..TOGETHER {
                            met.meets[n] = met.meets[n] && x + n < x1 && met.far[n] <= depth[at + n];
                        }
                        if met.meets == [false; TOGETHER] {
                            continue;
                        }
                        let triangle = triangle.get_or_insert_with(|| art.triangle(k, corner));
                        let shown = art.shown_together(triangle, &met.shares);
                        for (n, ([r, g, b, a], _)) in shown.into_iter().enumerate().filter(|(n, _)| met.meets[*n]) {
                            let (n, far) = (at + n, met.far[n]);
                            let a = a.clamp(0.0, 1.0);
                            let c = [r, g, b].map(|v| srgb_to_linear(v.clamp(0.0, 1.0)));
                            let under = wide(light[n]);
                            let shown = match split.cover {
                                Cover::Opaque => c,
                                Cover::Cutout if a < 0.5 => continue,
                                Cover::Cutout => c,
                                Cover::Blend => [0, 1, 2].map(|k: usize| under[k] + (c[k] - under[k]) * a),
                                // Added whole where its factor is one, else by its alpha.
                                Cover::Add => [0, 1, 2].map(|k: usize| under[k] + c[k] * if m.blend_src == 1 { 1.0 } else { a }),
                                Cover::Modulate => [0, 1, 2].map(|k: usize| under[k] * c[k]),
                            };
                            light[n] = shown.map(|v| v as f32);
                            if matches!(split.cover, Cover::Opaque | Cover::Cutout) {
                                depth[n] = far;
                                own[n] = body.is_some();
                            } else if a > 0.5 && body.is_some() {
                                own[n] = true;
                            }
                        }
                    }
                }
            }
        }
        (light, own)
    }

    /// The whole sky at a side, drawn at twice it and halved, its stars still in the picture.
    pub fn draw(&self, stage: &Stage, side: usize) -> Sky {
        let mut sky = Sky { side, light: vec![[0.0; 3]; 6 * side * side], own: vec![false; 6 * side * side], stars: Vec::new() };
        super::workers::map(bands(side, &mut sky.light, &mut sky.own), |(face, row, light, own)| {
            let (drawn, marked) = self.band(stage, face, side * 2, 2 * row..2 * (row + light.len() / side));
            halve(side * 2, row, (&drawn, &marked), light, own);
        });
        sky
    }

    /// A stage's sky, cooked: its stars taken out of the picture. The walls of a room have none.
    pub fn cook(&self, stage: &Stage, side: usize) -> Sky {
        let mut sky = self.draw(stage, side);
        if !stage.interior {
            sky.take_stars();
        }
        sky
    }
}

/// The solid angle of a triangle seen from the middle (Van Oosterom and Strackee 1983).
fn solid_angle(p: [V3; 3]) -> f64 {
    let d = p.map(unit);
    let over = 1.0 + dot(d[0], d[1]) + dot(d[1], d[2]) + dot(d[2], d[0]);
    2.0 * dot(d[0], cross(d[1], d[2])).abs().atan2(over)
}

/// Rows of a face at half its side, from `row` on, out of its own rows from twice `row` on: each texel the mean of its
/// four by their solid angles. Drawn large and halved, a map finer than the cube's texels keeps its mean and does not
/// alias.
fn halve(from: usize, row: usize, (large, marks): (&[Texel], &[bool]), light: &mut [Texel], own: &mut [bool]) {
    let side = from / 2;
    for (n, (light, own)) in light.iter_mut().zip(own).enumerate() {
        let (x, y) = (n % side, n / side);
        let (mut sum, mut over, mut marked) = ([0.0; 3], 0.0, 0);
        for (dx, dy) in [(0, 0), (1, 0), (0, 1), (1, 1)] {
            let m = (2 * y + dy) * from + 2 * x + dx;
            let angle = texel_angle(from, 2 * x + dx, 2 * (row + y) + dy);
            over += angle;
            marked += usize::from(marks[m]);
            (0..3).for_each(|k| sum[k] += f64::from(large[m][k]) * angle);
        }
        *light = sum.map(|v| (v / over) as f32);
        *own = marked >= 2;
    }
}

/// Whether a body stays painted in the sky (celestial_sky.hlsl in_the_cube): one that fills a part of it does; a sun's
/// or a moon's disc the renderer draws.
pub fn in_the_picture(kind: Kind) -> bool {
    matches!(kind, Kind::PlanetShine | Kind::LavaSun | Kind::GalaxyCore)
}

/// The mean of a block of a face's texels, `by` a side, its column and row counted in blocks.
fn block_mean(texels: &[Texel], side: usize, by: usize, x: usize, y: usize) -> V3 {
    let mut sum = [0.0; 3];
    for row in y * by..(y + 1) * by {
        texels[row * side + x * by..][..by].iter().for_each(|c| (0..3).for_each(|k| sum[k] += f64::from(c[k])));
    }
    sum.map(|v| v / (by * by) as f64)
}

/// Takes a face's stars out of its texels (Sky::take_stars): the narrowest first, then wider ones in blocks of two texels,
/// four and so on while a block is no wider than a third of a degree.
fn stars_of(face: usize, side: usize, texels: &mut [Texel], body: &[bool]) -> Vec<Star> {
    let mut found = Vec::new();
    // What a block shows, kept as its texels change.
    let mut shown: Vec<f32> = texels.iter().map(|c| luma(wide(*c)) as f32).collect();
    let mut by = 1;
    loop {
        let across = side / by;
        for y in 2..across - 2 {
            for x in 2..across - 2 {
                let own = shown[y * across + x];
                if own < 0.02 || body[(y * side + x) * by] {
                    continue;
                }
                let at = |dx: isize, dy: isize| y.wrapping_add_signed(dy) * across + x.wrapping_add_signed(dx);
                let near = (-1..=1).flat_map(|dy| (-1..=1).map(move |dx| (dx, dy)));
                if near.clone().any(|(dx, dy)| shown[at(dx, dy)] > own) {
                    continue;
                }
                let ring = (-2..=2).flat_map(|dy: isize| (-2..=2).map(move |dx: isize| (dx, dy))).filter(|(dx, dy)| dx.abs().max(dy.abs()) == 2);
                let brightest = ring.clone().map(|(dx, dy)| shown[at(dx, dy)]).fold(0.0, f32::max);
                if own < 3.0 * brightest.max(0.005) {
                    continue;
                }
                let blocks = ring.map(|(dx, dy)| block_mean(texels, side, by, x.wrapping_add_signed(dx), y.wrapping_add_signed(dy)));
                let under = blocks.fold([0.0; 3], |s, c| [0, 1, 2].map(|k: usize| s[k] + c[k] / 16.0));
                let (mut star, mut toward) = ([0.0; 3], [0.0; 3]);
                for row in (y - 1) * by..(y + 2) * by {
                    for column in (x - 1) * by..(x + 2) * by {
                        let n = row * side + column;
                        if body[n] {
                            continue;
                        }
                        let a = texel_angle(side, column, row);
                        let over = [0, 1, 2].map(|k: usize| (f64::from(texels[n][k]) - under[k]).max(0.0) * a);
                        let d = direction(face, (column as f64 + 0.5) / side as f64, (row as f64 + 0.5) / side as f64);
                        for k in 0..3 {
                            star[k] += over[k];
                            toward[k] += d[k] * luma(over);
                            texels[n][k] = (f64::from(texels[n][k]) - over[k] / a) as f32;
                        }
                    }
                }
                for (dx, dy) in near {
                    shown[at(dx, dy)] = luma(block_mean(texels, side, by, x.wrapping_add_signed(dx), y.wrapping_add_signed(dy))) as f32;
                }
                found.push(Star { toward: unit(toward), light: star });
            }
        }
        if across / 2 < STAR_SIDE {
            return found;
        }
        let half = across / 2;
        shown = (0..half * half)
            .map(|n| {
                let at = (n / half * 2 * across) + n % half * 2;
                (shown[at] + shown[at + 1] + shown[at + across] + shown[at + across + 1]) / 4.0
            })
            .collect();
        by *= 2;
    }
}

impl Sky {
    pub fn angle(&self, n: usize) -> f64 {
        let on = n % (self.side * self.side);
        texel_angle(self.side, on % self.side, on / self.side)
    }

    /// The sky at half the side.
    pub fn halved(&self) -> Sky {
        let (from, side) = (self.side, self.side / 2);
        let mut sky = Sky { side, light: vec![[0.0; 3]; 6 * side * side], own: vec![false; 6 * side * side], stars: self.stars.clone() };
        super::workers::map(bands(side, &mut sky.light, &mut sky.own), |(face, row, light, own)| {
            let at = (face * from + 2 * row) * from;
            halve(from, row, (&self.light[at..at + 4 * light.len()], &self.own[at..at + 4 * light.len()]), light, own);
        });
        sky
    }

    /// The sky and its every half, down to one texel a face.
    pub fn levels(self) -> Vec<Sky> {
        let mut levels = vec![self];
        while let Some(half) = levels.last().filter(|l| l.side > 1).map(Sky::halved) {
            levels.push(half);
        }
        levels
    }

    /// All the light of the sky over the sphere, its stars with it.
    pub fn whole(&self) -> V3 {
        let mut sum = [0.0; 3];
        for (n, c) in self.light.iter().enumerate() {
            let a = self.angle(n);
            (0..3).for_each(|k| sum[k] += f64::from(c[k]) * a);
        }
        for s in &self.stars {
            (0..3).for_each(|k| sum[k] += s.light[k]);
        }
        sum
    }

    /// The mean light of the sky without the bodies the record shines for.
    pub fn fill(&self) -> V3 {
        let (mut sum, mut over) = ([0.0; 3], 0.0);
        let angles = texel_angles(self.side);
        for (n, c) in self.light.iter().enumerate() {
            let a = angles[n % angles.len()];
            over += a;
            if !self.own[n] {
                (0..3).for_each(|k| sum[k] += f64::from(c[k]) * a);
            }
        }
        sum.map(|v| v / f64::max(over, 1e-9))
    }

    /// Takes the stars out of the picture: a texel, or a wider block of them, brighter than all its neighbours and three
    /// times the ring two away, no wider than that ring, is a star, and what it has over the ring is its light. The
    /// picture keeps the ring's light in its place, so the whole stays the same. The brightest STARS_MOST are the
    /// catalogue; what a fine picture holds past them stays in it, each on one texel.
    pub fn take_stars(&mut self) {
        let side = self.side;
        let mut found: Vec<Vec<Star>> = vec![Vec::new(); 6];
        let faces = self.light.chunks_mut(side * side).zip(self.own.chunks(side * side)).zip(&mut found).enumerate();
        super::workers::map(faces, |(face, ((light, own), found))| *found = stars_of(face, side, light, own));
        self.stars = found.concat();
        self.stars.sort_by(|a, b| luma(b.light).total_cmp(&luma(a.light)));
        for s in self.stars.split_off(self.stars.len().min(STARS_MOST)) {
            let n = self.texel(s.toward);
            let a = self.angle(n);
            (0..3).for_each(|k| self.light[n][k] += (s.light[k] / a) as f32);
        }
    }

    /// The texel a direction falls on.
    fn texel(&self, d: V3) -> usize {
        let (face, u, v) = place(d);
        let on = |x: f64| ((x * self.side as f64) as usize).min(self.side - 1);
        (face * self.side + on(v)) * self.side + on(u)
    }

    /// The brightest spot that stands out of the sky about it: its place and how many times the sky's mean it is. A
    /// painted sun left in shows here.
    pub fn brightest(&self) -> (V3, f64) {
        let mean = luma(self.whole()) / (4.0 * std::f64::consts::PI);
        let n = (0..self.light.len()).max_by(|&a, &b| luma(wide(self.light[a])).total_cmp(&luma(wide(self.light[b])))).unwrap_or(0);
        let on = n % (self.side * self.side);
        let half = 0.5 / self.side as f64;
        let d = direction(n / (self.side * self.side), (on % self.side) as f64 / self.side as f64 + half, (on / self.side) as f64 / self.side as f64 + half);
        (d, luma(wide(self.light[n])) / mean.max(1e-9))
    }

    /// Where the sky's own light comes from: the middle of its brightest open part (no painted body the record shines for
    /// in it) at least `least` (a sine) over the horizon square to `up`, the light-weighted way of the texels within
    /// `SKY_SUN_SPREAD` degrees of its brightest that hold at least half of that; and how far it stands out of the sky
    /// about it: its brightest over the mean of the ring of open sky at its height, the glow itself left out. A glow the
    /// art paints for a sun stands out of its ring; a day sky's haze along its horizon, as bright all the way round, does
    /// not (Honeyhive's half-day sky brightest at 8 degrees in every bearing), nor does the rim of a brighter part under
    /// the horizon (it measures 0). All in the model's space. None: the sky is all bodies, or dark, over the horizon.
    pub fn brightest_open(&self, up: V3, least: f64) -> Option<(V3, f64)> {
        let half = 0.5 / self.side as f64;
        let at = |n: usize| {
            let on = n % (self.side * self.side);
            direction(n / (self.side * self.side), (on % self.side) as f64 / self.side as f64 + half, (on / self.side) as f64 / self.side as f64 + half)
        };
        let light = |n: usize| luma(wide(self.light[n]));
        let open = || (0..self.light.len()).filter(|&n| !self.own[n]);
        let peak = open().filter(|&n| dot(at(n), up) >= least).max_by(|&a, &b| light(a).total_cmp(&light(b)))?;
        let most = light(peak);
        if !(most > 0.0) {
            return None;
        }
        let near = SKY_SUN_SPREAD.to_radians().cos();
        let middle = at(peak);
        if open().any(|n| dot(at(n), up) < least && dot(at(n), middle) >= near && light(n) > most) {
            return Some((middle, 0.0));
        }
        let height = dot(middle, up).clamp(-1.0, 1.0).asin();
        let (mut sum, mut over) = (0.0, 0.0);
        let angles = texel_angles(self.side);
        for n in open() {
            let d = at(n);
            if (dot(d, up).clamp(-1.0, 1.0).asin() - height).abs() <= SKY_SUN_RING.to_radians() && dot(d, middle) < near {
                let angle = angles[n % angles.len()];
                sum += light(n) * angle;
                over += angle;
            }
        }
        let ring = if over > 0.0 { sum / over } else { 0.0 };
        let mut way = [0.0; 3];
        for n in open() {
            let d = at(n);
            if light(n) >= 0.5 * most && dot(d, middle) >= near && dot(d, up) >= least {
                (0..3).for_each(|k| way[k] += d[k] * light(n) * angles[n % angles.len()]);
            }
        }
        // A glow alone at its height (the ring all dark) stands out as far as a measure can say.
        Some((unit(way), if ring > 0.0 { most / ring } else { f64::MAX }))
    }

    /// The light-weighted mean way of the open sky (no painted body the record shines for) at least `least` (a sine) over
    /// the horizon square to `up`, in the model's space, and how far it leans (its length over the light's sum, 0 to 1:
    /// an even dome over its horizon leans a half, along `up`). None: nothing open there gives light.
    pub fn mean_way_open(&self, up: V3, least: f64) -> Option<(V3, f64)> {
        let half = 0.5 / self.side as f64;
        let (mut way, mut sum) = ([0.0; 3], 0.0);
        let angles = texel_angles(self.side);
        for n in (0..self.light.len()).filter(|&n| !self.own[n]) {
            let on = n % (self.side * self.side);
            let d = direction(n / (self.side * self.side), (on % self.side) as f64 / self.side as f64 + half, (on / self.side) as f64 / self.side as f64 + half);
            if dot(d, up) < least {
                continue;
            }
            let w = luma(wide(self.light[n])) * angles[n % angles.len()];
            if w > 0.0 {
                (0..3).for_each(|k| way[k] += d[k] * w);
                sum += w;
            }
        }
        let long = dot(way, way).sqrt();
        (sum > 0.0 && long > 0.0).then(|| (unit(way), long / sum))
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

    /// The mean light about a way of the sky, its bodies left out: every texel by its solid angle and by `weight` of its
    /// direction. None where nothing is weighed.
    pub fn mean(&self, weight: &dyn Fn(V3) -> f64) -> Option<V3> {
        let (mut sum, mut over) = ([0.0; 3], 0.0);
        let half = 0.5 / self.side as f64;
        let angles = texel_angles(self.side);
        for (n, c) in self.light.iter().enumerate().filter(|n| !self.own[n.0]) {
            let on = n % (self.side * self.side);
            let d = direction(n / (self.side * self.side), (on % self.side) as f64 / self.side as f64 + half, (on / self.side) as f64 / self.side as f64 + half);
            let w = weight(d) * angles[n % angles.len()];
            if w > 0.0 {
                over += w;
                (0..3).for_each(|k| sum[k] += f64::from(c[k]) * w);
            }
        }
        (over > 0.0).then(|| sum.map(|v| v / over))
    }

    /// Adds the faint stars that the art's texels were too large to show: a magnitude and a half under its faintest own
    /// star, at half the light 2^1.5 times as many in all (stars spread evenly through space), in the colours of its own
    /// stars, where the sky behind is dark and no body stands. The same seed gives the same stars on every machine:
    /// whole numbers, and no function but the square root.
    pub fn add_faint_stars(&mut self, seed: u32) -> usize {
        let own = self.stars.len();
        let Some(least) = self.stars.iter().map(|s| luma(s.light)).min_by(f64::total_cmp).filter(|_| own >= STARS_LEAST) else { return 0 };
        let mut random = Random(u64::from(seed) << 32 | 0x9E37_79B9);
        let mut light = least;
        let mut count = own as f64;
        for _ in 0..2 {
            light *= 0.5;
            // As many as the catalogue has room for.
            let more = (count * (2.0 * std::f64::consts::SQRT_2 - 1.0)).min((STARS_MOST - self.stars.len()) as f64);
            count += more;
            for _ in 0..more as usize {
                let d = random.direction();
                let n = self.texel(d);
                let like = self.stars[(random.next() % own as u64) as usize].light;
                // Between this step's light and the last's.
                let light = light * (1.0 + random.share());
                if !self.own[n] && luma(wide(self.light[n])) < STAR_SKY_MOST {
                    let over = light / luma(like).max(1e-30);
                    self.stars.push(Star { toward: d, light: like.map(|v| v * over) });
                }
            }
        }
        self.stars.len() - own
    }
}

/// The most stars a sky has, twice what an eye can see of the real one: few enough that a pixel looks through a handful.
pub const STARS_MOST: usize = 16384;
/// The side at which a texel is a third of a degree: as wide as a star is painted.
const STAR_SIDE: usize = 256;
/// A sky with fewer stars of its own than this is a day's or a room's, and gets no faint ones.
pub const STARS_LEAST: usize = 64;
/// The brightest sky a faint star shows before.
const STAR_SKY_MOST: f64 = 0.05;

/// SplitMix64 (Steele et al. 2014).
pub struct Random(pub u64);

impl Random {
    pub fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let z = (self.0 ^ self.0 >> 30).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        let z = (z ^ z >> 27).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ z >> 31
    }
    /// 0 to 1.
    pub fn share(&mut self) -> f64 {
        (self.next() >> 11) as f64 / (1u64 << 53) as f64
    }
    /// Even over the sphere: a point of the ball, set on its surface.
    pub fn direction(&mut self) -> V3 {
        loop {
            let p = [(); 3].map(|()| 2.0 * self.share() - 1.0);
            let far = dot(p, p);
            if (0.01..=1.0).contains(&far) {
                return unit(p);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_faces_angles_are_its_texels_own() {
        for side in [1, 2, 8, 64, 256, 1024] {
            for (n, angle) in texel_angles(side).into_iter().enumerate() {
                assert_eq!(angle.to_bits(), texel_angle(side, n % side, n / side).to_bits(), "texel {n} of {side}");
            }
        }
    }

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
        assert!(luma(wide(sky.light[spot(20, 30)])) < 0.02 && luma(wide(sky.light[spot(36, 46)])) > 0.49);
        // Between the two texels, nearer the brighter.
        let (_, u, _) = place(sky.stars[0].toward);
        assert!(u * 64.0 > 20.5 && u * 64.0 < 21.0, "{}", u * 64.0);
        // Every star is found through the cell its own place and its edges fall in.
        let (cells, listed) = sky.cells();
        for s in &sky.stars {
            let (face, u, v) = place(s.toward);
            let c = cells[(face * STAR_CELLS + (v * 64.0) as usize) * STAR_CELLS + (u * 64.0) as usize];
            assert!(listed[c[0] as usize..(c[0] + c[1]) as usize].contains(s));
        }
    }

    /// One painted star is one star of one light, however many texels it lies over.
    #[test]
    fn a_star_is_one_at_every_side() {
        let toward = direction(4, 0.4013, 0.3021);
        let light = |side: usize| {
            let mut sky = dark(side);
            for (n, c) in sky.light.iter_mut().enumerate().skip(4 * side * side).take(side * side) {
                let on = n % (side * side);
                let d = direction(4, ((on % side) as f64 + 0.5) / side as f64, ((on / side) as f64 + 0.5) / side as f64);
                let off = [0, 1, 2].map(|k: usize| d[k] - toward[k]);
                let spot = 0.6 * (-dot(off, off) / (2.0 * 0.0025 * 0.0025)).exp() as f32;
                *c = c.map(|v| v + spot);
            }
            let before = sky.whole();
            sky.take_stars();
            let after = sky.whole();
            assert!((0..3).all(|k| (after[k] / before[k] - 1.0).abs() < 1e-6), "{side}: {before:?} {after:?}");
            let near: Vec<&Star> = sky.stars.iter().filter(|s| dot(s.toward, toward) > 0.9999).collect();
            assert!(near.len() == sky.stars.len() && !near.is_empty() && near.len() < 4, "{side}: {} stars", near.len());
            let of: f64 = near.iter().map(|s| luma(s.light)).sum();
            assert!(luma(near[0].light) > 0.8 * of, "{side}: one star in pieces");
            of
        };
        let whole = 0.6 * 2.0 * std::f64::consts::PI * 0.0025 * 0.0025;
        for side in [256, 512, 1024] {
            assert!((light(side) / whole - 1.0).abs() < 0.2, "{side}: {} of {whole}", light(side));
        }
    }

    #[test]
    fn a_sky_has_no_more_stars_than_a_pixel_can_look_through() {
        let mut sky = dark(512);
        // A star on every fifth texel each way: sixty thousand.
        for (n, c) in sky.light.iter_mut().enumerate().filter(|(n, _)| n % 512 % 5 == 2 && n / 512 % 512 % 5 == 2) {
            *c = [0.5 + (n % 97) as f32 / 97.0; 3];
        }
        let before = sky.whole();
        sky.take_stars();
        assert_eq!(sky.stars.len(), STARS_MOST);
        let after = sky.whole();
        assert!((0..3).all(|k| (after[k] / before[k] - 1.0).abs() < 1e-6), "{before:?} {after:?}");
        assert_eq!(sky.add_faint_stars(3), 0, "the catalogue is full");
        assert!(sky.light.iter().any(|c| c[0] > 0.4), "the rest are in the picture");
    }

    #[test]
    fn faint_stars_are_the_same_every_time_and_few_in_light() {
        let mut sky = dark(64);
        for n in 0..200usize {
            let mut random = Random(n as u64);
            sky.stars.push(Star { toward: random.direction(), light: [1e-4, 1.1e-4, 1.3e-4].map(|v| v * (1.0 + n as f64 * 0.05)) });
        }
        // A body's face hides what is behind it.
        sky.own[..64 * 64].fill(true);
        let bare = sky.whole();
        let mut again = Sky { side: 64, light: sky.light.clone(), own: sky.own.clone(), stars: sky.stars.clone() };
        let added = sky.add_faint_stars(7);
        // 200 (8 - 1) over the sphere, five of its six faces open.
        assert!(added > 1100 && added < 1230, "{added}");
        again.add_faint_stars(7);
        assert_eq!(sky.stars, again.stars);
        again.stars.truncate(200);
        again.add_faint_stars(8);
        assert_ne!(sky.stars, again.stars, "another seed, another sky");
        let faintest = luma(sky.stars[0].light);
        assert!(sky.stars[200..].iter().all(|s| luma(s.light) <= faintest && place(s.toward).0 != 0 && (dot(s.toward, s.toward) - 1.0).abs() < 1e-12));
        let more = luma(sky.whole()) / luma(bare) - 1.0;
        assert!(more > 0.0 && more < 0.6, "{more}");
        // A day's sky has none.
        let mut day = dark(64);
        assert_eq!(day.add_faint_stars(7), 0);
    }

    #[test]
    fn a_sky_halved_keeps_its_light() {
        let mut sky = dark(16);
        for (n, c) in sky.light.iter_mut().enumerate() {
            *c = [(n % 7) as f32 / 7.0, (n % 5) as f32, 0.3];
        }
        let (a, b) = (sky.whole(), sky.halved().whole());
        // To one step of a texel's 32 bits.
        assert!((0..3).all(|k| (a[k] / b[k] - 1.0).abs() < 1e-7), "{a:?} {b:?}");
    }

    #[test]
    fn a_skys_own_light_is_found_where_it_glows_and_not_on_a_body() {
        let mut sky = dark(64);
        let glow = unit([0.3, 0.8, -0.5]);
        let planet = unit([0.0, -1.0, 0.1]);
        let up = [0.0, 1.0, 0.0];
        for n in 0..sky.light.len() {
            let on = n % (64 * 64);
            let d = direction(n / (64 * 64), (on % 64) as f64 / 64.0 + 0.5 / 64.0, (on / 64) as f64 / 64.0 + 0.5 / 64.0);
            // A soft glow 6 degrees wide, and a painted planet brighter still that the record shines for.
            let off = dot(d, glow).clamp(-1.0, 1.0).acos().to_degrees();
            let shine = (4.0 * (-(off / 6.0).powi(2)).exp()) as f32;
            sky.light[n] = [0.01 + shine, 0.012 + shine, 0.02 + shine];
            if dot(d, planet) > 0.9 {
                sky.light[n] = [9.0; 3];
                sky.own[n] = true;
            }
        }
        let (way, stands) = sky.brightest_open(up, -1.0).unwrap();
        assert!(dot(way, glow) > 0.9995, "{way:?}");
        assert!(stands > 50.0, "{stands}");
        // Planted: the planet left unmarked, its texels are the brightest and the sun stands in it.
        let mut bare = Sky { side: 64, light: sky.light.clone(), own: vec![false; sky.own.len()], stars: Vec::new() };
        assert!(dot(bare.brightest_open(up, -1.0).unwrap().0, planet) > 0.9);
        // Over a horizon the glow is under, the brightest is found over it, and never under.
        bare.own = sky.own.clone();
        let (over, _) = sky.brightest_open(up, 0.9).unwrap();
        assert!(over[1] > 0.9, "{over:?}");
        assert!(sky.brightest_open(up, 1.5).is_none(), "nothing to look through");
        // A haze along the horizon, brightest at 8 degrees all the way round: no glow of its own however bright.
        let mut haze = dark(64);
        for n in 0..haze.light.len() {
            let on = n % (64 * 64);
            let d = direction(n / (64 * 64), (on % 64) as f64 / 64.0 + 0.5 / 64.0, (on / 64) as f64 / 64.0 + 0.5 / 64.0);
            let height = d[1].clamp(-1.0, 1.0).asin().to_degrees();
            haze.light[n] = [(0.05 + 2.0 * (-((height - 8.0) / 6.0).powi(2)).exp()) as f32; 3];
        }
        let (band, measure) = haze.brightest_open(up, 0.087).unwrap();
        assert!(measure < 1.2 && band[1] < 0.3, "{band:?} {measure}");
        // The same haze brighter still under the horizon: its rim over it measures 0.
        let mut low = dark(64);
        for n in 0..low.light.len() {
            let on = n % (64 * 64);
            let d = direction(n / (64 * 64), (on % 64) as f64 / 64.0 + 0.5 / 64.0, (on / 64) as f64 / 64.0 + 0.5 / 64.0);
            low.light[n] = [(0.05 + 2.0 * (1.0 - d[1]).max(0.0)) as f32; 3];
        }
        assert_eq!(low.brightest_open(up, 0.1).unwrap().1, 0.0);
        // The mean way over the horizon leans to the glow; an even dome's stands straight up and leans a half.
        let (lean, _) = sky.mean_way_open(up, 0.0).unwrap();
        assert!(dot(lean, glow) > dot(up, glow), "{lean:?}");
        let (straight, half) = dark(64).mean_way_open(up, 0.0).unwrap();
        assert!(straight[1] > 0.9999 && (half - 0.5).abs() < 0.01, "{straight:?} {half}");
        assert!(dark(8).mean_way_open(up, 1.5).is_none());
        let mut bodies = dark(8);
        bodies.own.fill(true);
        assert!(bodies.brightest_open(up, -1.0).is_none(), "a sky that is all bodies has no light of its own");
    }

    /// `Drawn::band` a texel at a time: the rule the wide one is held to.
    fn band_by_texels(drawn: &Drawn, stage: &Stage, face: usize, side: usize, rows: std::ops::Range<usize>) -> (Vec<Texel>, Vec<bool>) {
        let (mut light, mut own) = (vec![[0.0; 3]; rows.len() * side], vec![false; rows.len() * side]);
        for (name, laid, splits) in &drawn.models {
            let mut depth = vec![f64::MAX; light.len()];
            for late in [false, true] {
                for (k, shape) in laid.ir.shapes.iter().enumerate() {
                    let index = shape.material as usize;
                    let (m, split) = (&laid.ir.materials[index], splits[index].as_ref().unwrap());
                    let body = stage.bodies.iter().find(|b| b.painted.as_ref().is_some_and(|p| p.model == *name && p.material == m.name));
                    if late == matches!(split.cover, Cover::Opaque | Cover::Cutout) || body.is_some_and(|b| !in_the_picture(b.kind)) {
                        continue;
                    }
                    let art = Art::new(laid, m, split);
                    for t in laid.posed[k].indices.chunks_exact(3) {
                        let corner = [0, 1, 2].map(|c: usize| t[c] as usize);
                        let p = corner.map(|c| laid.posed[k].positions[c]);
                        let Some([x0, x1, y0, y1]) = bounds(face, side, p) else { continue };
                        for (y, x) in (y0.max(rows.start)..y1.min(rows.end)).flat_map(|y| (x0..x1).map(move |x| (y, x))) {
                            let d = direction(face, (x as f64 + 0.5) / side as f64, (y as f64 + 0.5) / side as f64);
                            let sub = |a: V3, b: V3| [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
                            let (e1, e2, s) = (sub(p[1], p[0]), sub(p[2], p[0]), p[0].map(|v| -v));
                            let (h, q) = (cross(d, e2), cross(s, e1));
                            let det = dot(e1, h);
                            let (u, v, far) = (dot(s, h) / det, dot(d, q) / det, dot(e2, q) / det);
                            let n = (y - rows.start) * side + x;
                            let meets = det.abs() >= 1e-12 && u >= -1e-9 && v >= -1e-9 && u + v <= 1.0 + 1e-9 && far > 0.0;
                            if !meets || far > depth[n] {
                                continue;
                            }
                            let [r, g, b, a] = art.shown_on(&art.triangle(k, corner), [1.0 - u - v, u, v], false, None).0;
                            let (a, under) = (a.clamp(0.0, 1.0), wide(light[n]));
                            let c = [r, g, b].map(|v| srgb_to_linear(v.clamp(0.0, 1.0)));
                            let shown = match split.cover {
                                Cover::Cutout if a < 0.5 => continue,
                                Cover::Opaque | Cover::Cutout => c,
                                Cover::Blend => [0, 1, 2].map(|k: usize| under[k] + (c[k] - under[k]) * a),
                                Cover::Add => [0, 1, 2].map(|k: usize| under[k] + c[k] * if m.blend_src == 1 { 1.0 } else { a }),
                                Cover::Modulate => [0, 1, 2].map(|k: usize| under[k] * c[k]),
                            };
                            light[n] = shown.map(|v| v as f32);
                            if !late {
                                (depth[n], own[n]) = (far, body.is_some());
                            } else if a > 0.5 && body.is_some() {
                                own[n] = true;
                            }
                        }
                    }
                }
            }
        }
        (light, own)
    }

    /// Balls about the camera, each with another picture, another way to repeat it, another matrix and another cover, two of
    /// them painted bodies: the rows are those drawn a texel at a time, on this processor and on any.
    #[test]
    fn a_sky_drawn_some_texels_at_a_time_is_the_one_drawn_a_texel_at_a_time() {
        use super::super::celestial::{Body, Painted, Toward};
        use super::super::debake_map::{tests::ball, Picture};
        use super::super::model_ir::{ModelIr, CoordMatrixIr};
        let mut random = Random(5);
        // The blend's kind, source and destination; an alpha test.
        let covers = [((0, 0, 0), false), ((0, 0, 0), true), ((1, 4, 5), false), ((1, 1, 1), false), ((1, 4, 1), false), ((1, 0, 3), false), ((1, 4, 5), false)];
        let made: Vec<(String, ModelIr)> = covers
            .iter()
            .enumerate()
            .map(|(n, &((kind, from, to), tested))| {
                let paint = |up: [f64; 3]| 0.6 + 0.4 * up[n % 3];
                let mut ir = ball(5 + n, 7 + 2 * n, &|up| 0.5 + 0.5 * up, (n % 2 == 1).then_some(&paint));
                // Not a ball: a dent in its side has a texel meet it more than once.
                for (i, p) in ir.arrays.positions.iter_mut().enumerate() {
                    *p = p.map(|v| v * (1.0 - 0.1 * n as f32) * if i % 5 == 0 { 0.6 } else { 1.0 });
                }
                let m = &mut ir.materials[0];
                (m.name, m.blend_type, m.blend_src, m.blend_dst) = (format!("Shell{n}"), kind, from, to);
                m.stages[0].alpha_in = [7, 7, 7, 4];
                if tested {
                    (m.alpha_comp0, m.alpha_ref0, m.alpha_op, m.alpha_comp1) = (4, 128, 0, 7);
                }
                if n % 3 != 0 {
                    m.coords[0].matrix = 0;
                    m.matrices.push(CoordMatrixIr { slot: 0, projection: 0, info: 0, center: [0.5; 3], scale: [2.5, -1.5], rotation: 0.4 * n as f32, translation: [0.3, -1.7], effect: [[0.0; 4]; 4] });
                }
                (ir.textures[0].wrap_s, ir.textures[0].wrap_t) = (n as u8 % 3, (n as u8 / 2) % 3);
                (format!("Shell{n}"), ir)
            })
            .collect();
        let laid: Vec<(&str, Laid)> = made
            .iter()
            .enumerate()
            .map(|(n, (name, ir))| {
                let mut laid = Laid::new(ir).unwrap();
                let (w, h) = [(64, 32), (24, 20), (5, 7)][n % 3];
                laid.pictures[0] = Some(Picture::new(w, h, (0..w * h).map(|_| (random.next() as u32).to_le_bytes()).collect()));
                (name.as_str(), laid)
            })
            .collect();
        let drawn = Drawn::new(&laid.iter().map(|(name, laid)| (*name, laid)).collect::<Vec<_>>());
        assert_eq!(drawn.models.iter().map(|m| m.2[0].as_ref().unwrap().cover).collect::<std::collections::BTreeSet<_>>().len(), 5, "every cover");
        let body = |n: usize, kind| Body { kind, toward: Toward::Sky, radius: 1.0, light: [1.0; 3], painted: Some(Painted { model: format!("Shell{n}"), material: format!("Shell{n}") }), line: 0 };
        let stage = Stage {
            name: String::new(), sky: Vec::new(), turn: [0.0; 3], scale: 1.0, lighting: 0.0, exposure: [1.0; 2], interior: false, portals: Vec::new(), phases: Vec::new(), line: 0,
            bodies: vec![body(2, Kind::PlanetShine), body(6, Kind::Sun), body(1, Kind::LavaSun)],
        };
        let bits = |(light, own): (Vec<Texel>, Vec<bool>)| (light.into_iter().map(|c| c.map(f32::to_bits)).collect::<Vec<_>>(), own);
        for (face, side, rows) in (0..6).flat_map(|face| [(face, 53, 0..53), (face, 64, 16..48), (face, 4, 1..3)]) {
            let rule = bits(band_by_texels(&drawn, &stage, face, side, rows.clone()));
            assert!(side < 50 || (rule.1.contains(&true) && rule.1.contains(&false)));
            assert!(rule == bits(drawn.band(&stage, face, side, rows.clone())), "face {face} of {side}");
            assert!(rule == bits(drawn.band_of(&stage, face, side, rows)), "face {face} of {side}: without the wide lanes");
        }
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
