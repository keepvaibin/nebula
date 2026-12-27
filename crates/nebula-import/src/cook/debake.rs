//! The light the game painted into its art, taken back out, so that the sun, the sky and the bounce light of the enhanced
//! and traced pictures do not light a surface a second time. A vertex colour's is found here; a map's in debake_map.rs.
//! What comes out is a gain in stops a vertex: the cook writes it beside the mesh (RTGN), and the surface records'
//! levels (pbr_pack.rs) count on it.
//!
//! One way for every model: no name, no joint and no list of characters sets a model apart. A mod's table may give its
//! own material a share of it (`debake`, 0 keeps the paint as it is).

use std::collections::HashMap;

#[path = "debake_rays.rs"]
mod rays;

/// A stop is this many steps of a gain's byte, which so holds four stops either way (rt_common.hlsli kRtGainSteps).
pub const GAIN_STEPS: f64 = 31.0;

pub(super) fn srgb_to_linear(v: f64) -> f64 {
    if v <= 0.04045 {
        v / 12.92
    } else {
        ((v + 0.055) / 1.055).powf(2.4)
    }
}

pub fn luma(c: [f64; 3]) -> f64 {
    0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]
}

/// A gain as the RTGN word: a signed log2 byte a channel (red in the low byte), GAIN_STEPS an octave.
pub fn encode(g: [f64; 3]) -> u32 {
    let mut word = 0u32;
    for (k, v) in g.iter().enumerate() {
        let step = (v.max(1e-6).log2() * GAIN_STEPS).round().clamp(-128.0, 127.0) as i32;
        word |= ((step as u32) & 255) << (8 * k);
    }
    word
}

pub fn decode(word: u32) -> [f64; 3] {
    [0, 1, 2].map(|k| ((((word >> (8 * k)) & 255) as u8 as i8) as f64 / GAIN_STEPS).exp2())
}

/// Whether a material's vertex colour holds painted light: the mesh's first colour is the colour channel's material
/// (or ambient) source, and the material is not added to what is behind it (a glow's colour is its light, not shade).
/// A vertex colour its `ray` calls albedo (`vertex_colour: albedo`) is the surface's own colour: nothing to de-light.
pub fn debakes(m: &super::model_ir::MaterialIr) -> bool {
    let additive = m.blend_type == 1 && m.blend_dst == 1;
    let channel = &m.channels[0];
    !m.ray.vertex_albedo() && m.channel_count > 0 && !additive && (channel.material_source == 1 || channel.ambient_source == 1)
}

/// The `debake` column of a pack's RtMaterials.tsv: rows of model stem, material name (a trailing * matches names that
/// begin so; names match whatever their case, as the class columns do) and how much of its painted light comes out, from
/// 0 to 1 or `auto`, which is all of it. An empty cell gives no row. In one table the first row that matches a material
/// gives its share (pack_tables.rs takes the highest layer's).
#[derive(Clone, Debug, PartialEq)]
pub struct Overrides(Vec<(String, String, f64)>);

impl Overrides {
    /// The table's file is named as `label` in what it refuses. A table without a `debake` column (a pack may class its
    /// materials alone) has no row.
    pub fn parse(text: &str, label: &str) -> anyhow::Result<Overrides> {
        let mut rows = Vec::new();
        let mut columns: Option<(usize, usize, Option<usize>)> = None;
        for (number, line) in text.lines().enumerate() {
            let line = line.trim_end_matches('\r');
            if line.is_empty() || line.starts_with('#') {
                continue;
            }
            let cells: Vec<&str> = line.split('\t').collect();
            let Some((model_at, material_at, share_at)) = columns else {
                let names: Vec<String> = cells.iter().map(|c| c.trim().to_ascii_lowercase().replace('_', " ")).collect();
                let position = |what: &str| names.iter().position(|n| n == what);
                columns = Some((position("model").unwrap_or(0), position("material").unwrap_or(1), position("debake")));
                continue;
            };
            let Some(at) = share_at else { continue };
            let cell = cells.get(at).copied().unwrap_or("").trim();
            if cell.is_empty() {
                continue;
            }
            let share = if cell.eq_ignore_ascii_case("auto") {
                1.0
            } else {
                let share: f64 = cell.parse().map_err(|_| anyhow::anyhow!("{label} line {}: debake {cell:?} is not a number or auto", number + 1))?;
                if !(0.0..=1.0).contains(&share) {
                    anyhow::bail!("{label} line {}: debake {share} is not between 0 and 1", number + 1);
                }
                share
            };
            let (Some(model), Some(material)) = (cells.get(model_at), cells.get(material_at)) else { continue };
            rows.push((model.trim().to_ascii_lowercase(), material.trim().to_ascii_lowercase(), share));
        }
        Ok(Overrides(rows))
    }

    /// The share of the first row of this table that matches the material, None: it has none.
    pub fn row(&self, stem: &str, material: &str) -> Option<f64> {
        let (stem, material) = (stem.to_ascii_lowercase(), material.to_ascii_lowercase());
        self.0
            .iter()
            .find(|(model, name, _)| {
                // C-13: a table row's own key, `name` or `prefix*`, as a person wrote it for that material.
                *model == stem && name.strip_suffix('*').map_or(*name == material, |prefix| material.starts_with(prefix))
            })
            .map(|row| row.2)
    }
}

// ---- The split, in the bind pose, for every model ------------------------------------------------------------------
//
// What the enhanced and traced pictures' surface records take (materials_table.rs). The shading in a vertex colour was
// painted once, on the model as it was built, so it is a fact of the bind pose: it is fitted there and taken out of the
// vertex, and the surface that is left is right in every pose. No model is exempt and no share is held back.
//
//   log C(v) = log T(v) + log S(v) + log A(v)
//
//   C  what the split stages show at the vertex at full light, with every map at one neutral level (so a blend between
//      two maps is not read as light);
//   S  the painted light: second-order spherical harmonics of the bind normal and a gradient over the height;
//   A  the model's own occlusion in the bind pose, RAYS rays a vertex against its own mesh, by the power the paint
//      follows it with;
//   T  the artist's tint: all that is left. Paint of different hues has a level each, so moss over dirt is a tint and
//      not a light.
//
// The gain (2^stops, STOPS either way) is S and A taken out. A part passes when what is left does not follow the normal
// any more (CORRELATION); the rest are listed.

/// How far a gain goes either way, in stops, and the steps of its byte.
pub const STOPS: f64 = 4.0;
/// Rays a vertex for the bind pose's own occlusion.
pub const RAYS: usize = 256;
/// The most the tint's luminance may correlate with the direction of the bind normal (C-05).
pub const CORRELATION: f64 = 0.1;
/// How far an occlusion ray reaches, as a share of the model's radius: creases and undersides, not the next hill.
const OCCLUSION_REACH: f64 = 0.35;
/// Paint under this luminance holds no light to read (linear).
const PAINT_LEAST: f64 = 1.0 / 1024.0;
/// Two paints of hues further apart than this (log2 of the channels against their mean) are two tints.
const TINT_APART: f64 = 0.45;
const TINTS_MOST: usize = 6;
/// Direction terms past the constant: three of order 1 and five of order 2.
const HARMONICS: usize = 8;

/// A gain in stops as a byte: 128 is none.
pub fn encode_stops(stops: f64) -> u8 {
    (128.0 + stops.clamp(-STOPS, STOPS) * 127.0 / STOPS).round() as u8
}

pub fn decode_stops(byte: u8) -> f64 {
    (f64::from(byte) - 128.0) * STOPS / 127.0
}

pub type V3 = [f64; 3];
pub fn dot(a: V3, b: V3) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn sub(a: V3, b: V3) -> V3 {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
pub fn cross(a: V3, b: V3) -> V3 {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
pub fn unit(a: V3) -> V3 {
    let l = dot(a, a).sqrt();
    if l > 1e-12 {
        [a[0] / l, a[1] / l, a[2] / l]
    } else {
        [0.0; 3]
    }
}

/// A model's drawn part in its bind pose: each shape's vertices moved by the joint it is fixed to, a weighted one's as
/// the file holds them (they are in the model's space already).
pub struct Posed {
    pub positions: Vec<V3>,
    /// Unit, from the mesh's own normals or, where it has none, from its triangles.
    pub normals: Vec<V3>,
    pub indices: Vec<u32>,
}

/// Three rows of four: a place in the model.
pub type Place = [[f64; 4]; 3];

/// Each joint's place in the model at rest.
pub fn rest_joints(ir: &super::model_ir::ModelIr) -> Vec<Place> {
    let mut world: Vec<Option<Place>> = vec![None; ir.joints.len()];
    let own = |k: usize, parent_scale: V3| {
        let j = &ir.joints[k];
        let [(sx, cx), (sy, cy), (sz, cz)] = j.rotation.map(|a| f64::from(a).sin_cos());
        // Rz Ry Rx, each column by the joint's scale.
        let r = [
            [cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz],
            [cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz],
            [-sy, sx * cy, cx * cy],
        ];
        let mut m = [[0.0; 4]; 3];
        for (row, line) in m.iter_mut().enumerate() {
            for c in 0..3 {
                line[c] = r[row][c] * f64::from(j.scale[c]) / if j.scale_compensate == 1 { parent_scale[row] } else { 1.0 };
            }
            line[3] = f64::from(j.translation[row]);
        }
        m
    };
    for start in 0..ir.joints.len() {
        // Parents first; a chain longer than the joint count is a loop and ends there.
        let mut chain = vec![start];
        while chain.len() <= ir.joints.len() {
            let parent = ir.joints[chain[chain.len() - 1]].parent as usize;
            match world.get(parent) {
                Some(None) => chain.push(parent),
                _ => break,
            }
        }
        for &k in chain.iter().rev() {
            if world[k].is_some() {
                continue;
            }
            let parent = ir.joints[k].parent as usize;
            let scale = ir.joints.get(parent).map_or([1.0; 3], |p| p.scale.map(|s| if s == 0.0 { 1.0 } else { f64::from(s) }));
            let m = own(k, scale);
            world[k] = Some(match world.get(parent).copied().flatten() {
                None => m,
                Some(p) => {
                    let mut out = [[0.0; 4]; 3];
                    for (line, p) in out.iter_mut().zip(&p) {
                        for (c, v) in line.iter_mut().enumerate() {
                            *v = p[0] * m[0][c] + p[1] * m[1][c] + p[2] * m[2][c] + if c == 3 { p[3] } else { 0.0 };
                        }
                    }
                    out
                }
            });
        }
    }
    world.into_iter().map(|m| m.unwrap_or([[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]])).collect()
}

/// A mesh in the bind pose. `draw_matrix(v)` is vertex v's, as the model's draw table has it: (0, joint) or (1, envelope).
pub fn pose(positions: &[[f32; 3]], normals: &[[f32; 3]], indices: &[u32], joints: &[Place], draw_matrix: &dyn Fn(usize) -> (u8, u32)) -> Posed {
    let wide = |v: [f32; 3]| v.map(f64::from);
    let mut out = Posed { positions: Vec::with_capacity(positions.len()), normals: Vec::new(), indices: indices.to_vec() };
    let matrix = |v: usize| match draw_matrix(v) {
        (0, joint) => joints.get(joint as usize),
        _ => None,
    };
    for (v, &p) in positions.iter().enumerate() {
        let p = wide(p);
        out.positions.push(match matrix(v) {
            Some(m) => [0, 1, 2].map(|r: usize| m[r][0] * p[0] + m[r][1] * p[1] + m[r][2] * p[2] + m[r][3]),
            None => p,
        });
    }
    if !positions.is_empty() && normals.len() == positions.len() {
        for (v, &n) in normals.iter().enumerate() {
            let n = wide(n);
            out.normals.push(unit(match matrix(v) {
                // The cofactors: right under a scale that is not even, and the sign of a mirrored joint.
                Some(m) => {
                    let col = |c: usize| [m[0][c], m[1][c], m[2][c]];
                    let (a, b, c) = (col(0), col(1), col(2));
                    let (ca, cb, cc) = (cross(b, c), cross(c, a), cross(a, b));
                    let s = if dot(a, ca) < 0.0 { -1.0 } else { 1.0 };
                    [0, 1, 2].map(|r: usize| s * (ca[r] * n[0] + cb[r] * n[1] + cc[r] * n[2]))
                }
                None => n,
            }));
        }
    } else {
        // No normals in the mesh: its triangles', gathered over the vertices that stand at one place.
        let mut at: HashMap<[i64; 3], V3> = HashMap::new();
        let key = |p: V3| p.map(|x| (x * 64.0).round() as i64);
        for t in indices.chunks_exact(3) {
            let [a, b, c] = [0, 1, 2].map(|k: usize| out.positions[t[k] as usize]);
            let n = cross(sub(b, a), sub(c, a));
            for p in [a, b, c] {
                let sum = at.entry(key(p)).or_default();
                *sum = [sum[0] + n[0], sum[1] + n[1], sum[2] + n[2]];
            }
        }
        out.normals = out.positions.iter().map(|&p| unit(at.get(&key(p)).copied().unwrap_or_default())).collect();
    }
    out
}

/// A tree of boxes over a model's triangles, for its own occlusion.
pub struct Occluders {
    nodes: Vec<Node>,
    /// A corner and two edges.
    triangles: Vec<[V3; 3]>,
    /// The same triangles as many rays at once find them (debake_rays.rs).
    quick: rays::Quick,
    pub radius: f64,
}

struct Node {
    low: V3,
    high: V3,
    /// Leaf: its first triangle. Else: its right child (the left one follows it).
    at: u32,
    count: u32,
}

impl Occluders {
    pub fn new(parts: &[&Posed]) -> Occluders {
        let mut faces: Vec<([V3; 3], V3)> = Vec::new();
        for part in parts {
            for t in part.indices.chunks_exact(3) {
                let [a, b, c] = [0, 1, 2].map(|k: usize| part.positions[t[k] as usize]);
                let (e, f) = (sub(b, a), sub(c, a));
                if dot(cross(e, f), cross(e, f)) > 0.0 {
                    faces.push(([a, e, f], [0, 1, 2].map(|k: usize| (a[k] + b[k] + c[k]) / 3.0)));
                }
            }
        }
        let mut out = Occluders { nodes: Vec::with_capacity(faces.len()), triangles: Vec::new(), quick: Default::default(), radius: 0.0 };
        if !faces.is_empty() {
            out.build(&mut faces[..], 0);
            out.triangles = faces.into_iter().map(|f| f.0).collect();
            let d = sub(out.nodes[0].high, out.nodes[0].low);
            out.radius = 0.5 * dot(d, d).sqrt();
            out.quick = rays::Quick::new(&out.nodes, &out.triangles);
        }
        out
    }

    fn build(&mut self, faces: &mut [([V3; 3], V3)], first: usize) {
        let (mut low, mut high) = ([f64::MAX; 3], [f64::MIN; 3]);
        let (mut clow, mut chigh) = ([f64::MAX; 3], [f64::MIN; 3]);
        for ([a, e, f], c) in faces.iter() {
            for k in 0..3 {
                low[k] = low[k].min(a[k]).min(a[k] + e[k]).min(a[k] + f[k]);
                high[k] = high[k].max(a[k]).max(a[k] + e[k]).max(a[k] + f[k]);
                clow[k] = clow[k].min(c[k]);
                chigh[k] = chigh[k].max(c[k]);
            }
        }
        let me = self.nodes.len();
        self.nodes.push(Node { low, high, at: first as u32, count: faces.len() as u32 });
        if faces.len() <= 4 {
            return;
        }
        let axis = (0..3).max_by(|&a, &b| (chigh[a] - clow[a]).total_cmp(&(chigh[b] - clow[b]))).unwrap_or(0);
        let middle = faces.len() / 2;
        faces.select_nth_unstable_by(middle, |x, y| x.1[axis].total_cmp(&y.1[axis]));
        let (left, right) = faces.split_at_mut(middle);
        self.build(left, first);
        self.nodes[me].at = self.nodes.len() as u32;
        self.nodes[me].count = 0;
        self.build(right, first + middle);
    }

    /// The share of the light of an even sky that reaches a point: 1 open, 0 closed in. What stands at the reach's end
    /// takes nothing, so that no edge shows there.
    pub fn open(&self, at: V3, normal: V3, seed: u32) -> f64 {
        if self.nodes.is_empty() || normal == [0.0; 3] {
            return 1.0;
        }
        let reach = self.radius * OCCLUSION_REACH;
        let side = if normal[0].abs() < 0.8 { [1.0, 0.0, 0.0] } else { [0.0, 1.0, 0.0] };
        let t = unit(cross(side, normal));
        let b = cross(normal, t);
        // Off the surface by a ten-thousandth of the model: past its own triangles, under any crease worth a shade.
        let lift = self.radius * 1e-4;
        let from = [0, 1, 2].map(|k: usize| at[k] + normal[k] * lift);
        let turn = f64::from(seed.wrapping_mul(0x9E37_79B9) >> 8) / f64::from(1u32 << 24);
        let to: [V3; RAYS] = std::array::from_fn(|i| {
            let (r, c, s, z) = on_the_spiral(i, turn);
            [0, 1, 2].map(|k: usize| t[k] * r * c + b[k] * r * s + normal[k] * z)
        });
        let mut blocked = 0.0;
        for d in rays::nearest(self, from, normal, &to, reach) {
            if d < reach {
                let left = 1.0 - d / reach;
                blocked += left * left;
            }
        }
        1.0 - blocked / RAYS as f64
    }
}

/// Ray `i` of a point's RAYS, cosine-weighted, on a golden spiral turned by `turn`: how far it leans from the normal (a
/// sine), the cosine and sine of its angle about it, and its height.
fn on_the_spiral(i: usize, turn: f64) -> (f64, f64, f64, f64) {
    let r2 = (i as f64 + 0.5) / RAYS as f64;
    let (s, c) = (std::f64::consts::TAU * (i as f64 * 0.618_033_988_749_895 + turn).fract()).sin_cos();
    (r2.sqrt(), c, s, (1.0 - r2).sqrt())
}

/// A part of a model as the split takes it.
pub struct Part<'a> {
    pub posed: &'a Posed,
    /// What the surface's stages show at each vertex at full light, every map at one neutral level (linear).
    pub paint: Vec<V3>,
    /// The part's mean linear albedo with this paint on it, and the range its substance keeps (0.02 to 0.90 at most).
    pub albedo: f64,
    pub range: [f64; 2],
}

/// What came of a part.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Cleaned {
    /// One paint all over: no light in it to take out.
    Even,
    /// The tint follows the normal no more.
    Clean,
    /// Within each tint nothing follows the normal, but the tints themselves lie by side (moss on top): for review.
    TintBySide,
    /// No smooth light explains how the paint follows the sides (a few flat faces, each its own shade): all its
    /// brightness was taken for light, and its hues stay. For review.
    Flat,
    /// Something still follows the normal: for review.
    Left,
}

#[derive(Clone, Debug)]
pub struct Unpainted {
    /// A vertex's gain in stops.
    pub stops: Vec<f64>,
    pub state: Cleaned,
    /// The correlation of luminance and normal before and after, and after with each tint's own level set aside.
    pub before: f64,
    pub after: f64,
    pub within: f64,
    /// The power the paint follows the model's own occlusion with, and how many tints it has.
    pub occlusion: f64,
    pub tints: usize,
    /// The paint's spread before (its largest over its smallest luminance, in stops, 2 percent of the area cut at each end).
    pub spread: f64,
}

/// Solves a small system of normal equations (symmetric, a little ridge on it already).
fn solve(mut a: Vec<Vec<f64>>, mut b: Vec<f64>) -> Option<Vec<f64>> {
    let n = b.len();
    for k in 0..n {
        let pivot = (k..n).max_by(|&x, &y| a[x][k].abs().total_cmp(&a[y][k].abs()))?;
        if a[pivot][k].abs() < 1e-14 {
            return None;
        }
        a.swap(k, pivot);
        b.swap(k, pivot);
        let row = a[k].clone();
        for r in k + 1..n {
            let f = a[r][k] / row[k];
            for (v, own) in a[r].iter_mut().zip(&row).skip(k) {
                *v -= f * own;
            }
            b[r] -= f * b[k];
        }
    }
    for k in (0..n).rev() {
        for c in k + 1..n {
            b[k] -= a[k][c] * b[c];
        }
        b[k] /= a[k][k];
    }
    b.iter().all(|v| v.is_finite()).then_some(b)
}

/// The most terms of a fit beside the tints: a direction's harmonics, the height and the openness.
const TERMS: usize = HARMONICS + 2;

/// Least squares of `y` over the points, weighted. A point's row is a 1 in the column of its tint (of `tints`) and the
/// first `terms` of `of` after them: made as it is needed, for a map has a million points. These terms carry a ridge, so
/// one the part's shape cannot tell from another (a ball's height and its normal) shares the work and neither runs away.
fn least_squares(tints: usize, terms: usize, tint: &dyn Fn(usize) -> usize, of: impl Fn(usize) -> [f64; TERMS], y: &[f64], w: &[f64]) -> Option<Vec<f64>> {
    let n = tints + terms;
    if n == 0 || y.is_empty() {
        return None;
    }
    let (mut a, mut b) = (vec![vec![0.0; n]; n], vec![0.0; n]);
    let (mut own, mut own_b) = ([[0.0; TERMS]; TERMS], [0.0; TERMS]);
    for (v, (&y, &w)) in y.iter().zip(w).enumerate() {
        let (tint, row) = (tint(v), of(v));
        let row = &row[..terms];
        // The other tints' columns are 0 here, and add nothing.
        b[tint] += w * y;
        a[tint][tint] += w;
        for (sum, r) in a[tint][tints..].iter_mut().zip(row) {
            *sum += w * r;
        }
        for i in 0..terms {
            let wi = w * row[i];
            own_b[i] += wi * y;
            for j in i..terms {
                own[i][j] += wi * row[j];
            }
        }
    }
    for i in 0..terms {
        b[tints + i] = own_b[i];
        a[tints + i][tints + i..].copy_from_slice(&own[i][i..terms]);
    }
    for i in 0..n {
        for j in 0..i {
            a[i][j] = a[j][i];
        }
        a[i][i] += if i >= tints { 1e-4 } else { 1e-9 };
    }
    solve(a, b)
}

/// The sum of the first terms by their factors.
fn sum_of(row: &[f64], factors: &[f64]) -> f64 {
    row.iter().zip(factors).map(|(a, b)| a * b).sum()
}

/// The multiple correlation of a value and the normal's three components: how much of the value the facing explains,
/// whatever the direction it lies along. Weighted; 0 where the value or the facing does not vary.
pub fn facing_correlation(normals: &[V3], value: &[f64], weight: &[f64]) -> f64 {
    let total: f64 = weight.iter().sum();
    if total <= 0.0 {
        return 0.0;
    }
    let mean = value.iter().zip(weight).map(|(v, w)| v * w).sum::<f64>() / total;
    let spread = value.iter().zip(weight).map(|(v, w)| w * (v - mean) * (v - mean)).sum::<f64>() / total;
    // A part in a hundred of the mean is under the paint's own 8-bit step.
    if spread <= (0.01 * mean.abs()).powi(2) {
        return 0.0;
    }
    let w: Vec<f64> = weight.iter().map(|w| w / total).collect();
    let Some(c) = least_squares(1, 3, &|_| 0, |v| harmonic_terms(normals[v]), value, &w) else { return 0.0 };
    let explained: f64 = normals.iter().zip(&w).map(|(r, w)| w * (c[0] + c[1] * r[0] + c[2] * r[1] + c[3] * r[2] - mean).powi(2)).sum();
    (explained / spread).clamp(0.0, 1.0).sqrt()
}

pub fn quantile_of(values: &[f64], weight: &[f64], q: f64) -> f64 {
    let mut pairs: Vec<(f64, f64)> = values.iter().copied().zip(weight.iter().copied()).filter(|p| p.1 > 0.0 && p.0.is_finite()).collect();
    pairs.sort_by(|a, b| a.0.total_cmp(&b.0));
    let whole: f64 = pairs.iter().map(|p| p.1).sum();
    let mut under = 0.0;
    let found = pairs.iter().find(|p| {
        under += p.1;
        under >= q * whole
    });
    found.or(pairs.last()).map_or(0.0, |p| p.0)
}

/// The tints of a paint: vertices gathered by hue and saturation, whatever their brightness. Each vertex's tint, and
/// how many there are.
fn tints(paint: &[V3], weight: &[f64]) -> (Vec<usize>, usize) {
    let hue = |c: V3| {
        let l = c.map(|v| v.max(PAINT_LEAST).log2());
        sub(l, [(l[0] + l[1] + l[2]) / 3.0; 3])
    };
    let hues: Vec<V3> = paint.iter().map(|&c| hue(c)).collect();
    let apart = |a: V3, b: V3| dot(sub(a, b), sub(a, b)).sqrt();
    let total: f64 = weight.iter().sum::<f64>().max(1e-30);
    let mut centres: Vec<V3> = vec![[0, 1, 2].map(|k: usize| hues.iter().zip(weight).map(|(h, w)| h[k] * w).sum::<f64>() / total)];
    let mut of = vec![0usize; paint.len()];
    loop {
        for _ in 0..8 {
            let mut sum = vec![([0.0f64; 3], 0.0f64); centres.len()];
            for (i, &h) in hues.iter().enumerate() {
                let k = (0..centres.len()).min_by(|&a, &b| apart(h, centres[a]).total_cmp(&apart(h, centres[b]))).unwrap_or(0);
                of[i] = k;
                for (s, h) in sum[k].0.iter_mut().zip(h) {
                    *s += h * weight[i];
                }
                sum[k].1 += weight[i];
            }
            for (c, (s, w)) in centres.iter_mut().zip(&sum) {
                if *w > 0.0 {
                    *c = s.map(|v| v / w);
                }
            }
        }
        // One more where a fiftieth of the part stands apart from every centre: at the heaviest vertex of it.
        let far: Vec<usize> = (0..hues.len()).filter(|&i| centres.iter().all(|&c| apart(hues[i], c) > TINT_APART)).collect();
        let share: f64 = far.iter().map(|&i| weight[i]).sum();
        if centres.len() == TINTS_MOST || share < 0.02 * total {
            return (of, centres.len());
        }
        let Some(next) = far.into_iter().max_by(|&a, &b| weight[a].total_cmp(&weight[b])) else { return (of, centres.len()) };
        centres.push(hues[next]);
    }
}

/// The gains of a mesh's first vertices carried to the rest of it: the points a finer surface adds between them
/// (pn_aen.rs, card_trim.rs). Each settles at the mean of what it is joined to, the nearer the more; what is joined to
/// none of the first takes their mean.
pub fn spread(known: &[f64], positions: &[[f32; 3]], triangles: &[&[u32]]) -> Vec<f64> {
    let mean = known.iter().sum::<f64>() / known.len().max(1) as f64;
    let mut out: Vec<f64> = (0..positions.len()).map(|v| known.get(v).copied().unwrap_or(mean)).collect();
    let Some(more) = positions.len().checked_sub(known.len()).filter(|&n| n > 0) else { return out };
    let mut joined: Vec<Vec<(usize, f64)>> = vec![Vec::new(); more];
    for t in triangles.iter().flat_map(|t| t.chunks_exact(3)) {
        for (a, b) in [(t[0], t[1]), (t[1], t[2]), (t[2], t[0]), (t[1], t[0]), (t[2], t[1]), (t[0], t[2])] {
            let (a, b) = (a as usize, b as usize);
            if let (Some(row), Some(p), Some(q)) = (a.checked_sub(known.len()).and_then(|k| joined.get_mut(k)), positions.get(a), positions.get(b)) {
                let way: f64 = (0..3).map(|k| f64::from(p[k] - q[k]).powi(2)).sum::<f64>().sqrt();
                row.push((b, 1.0 / way.max(1e-6)));
            }
        }
    }
    // Each edge of the first mesh holds a few points, so a few passes settle them.
    for _ in 0..24 {
        for (k, row) in joined.iter().enumerate().filter(|(_, r)| !r.is_empty()) {
            let whole: f64 = row.iter().map(|r| r.1).sum();
            out[known.len() + k] = row.iter().map(|&(b, w)| out[b] * w).sum::<f64>() / whole;
        }
    }
    out
}

/// Each vertex's share of the part's area.
pub fn vertex_areas(posed: &Posed) -> Vec<f64> {
    let n = posed.positions.len();
    let mut weight = vec![0.0f64; n];
    for t in posed.indices.chunks_exact(3) {
        let [a, b, c] = [0, 1, 2].map(|k: usize| posed.positions[t[k] as usize]);
        let f = cross(sub(b, a), sub(c, a));
        for &v in t {
            weight[v as usize] += dot(f, f).sqrt() / 6.0;
        }
    }
    let area: f64 = weight.iter().sum();
    for w in &mut weight {
        *w = if area > 0.0 { *w / area } else { 1.0 / n.max(1) as f64 };
    }
    weight
}

/// The harmonics of a direction past the constant.
pub fn harmonics(d: V3) -> [f64; HARMONICS] {
    let [x, y, z] = d;
    [x, y, z, x * y, y * z, z * x, x * x - y * y, 3.0 * z * z - 1.0]
}

/// The same as a fit's terms, room for two more after them.
fn harmonic_terms(d: V3) -> [f64; TERMS] {
    let [a, b, c, d, e, f, g, h] = harmonics(d);
    [a, b, c, d, e, f, g, h, 0.0, 0.0]
}

/// A part's painted light and occlusion taken out.
pub fn unpaint(part: &Part, occluders: &Occluders) -> Unpainted {
    let n = part.posed.positions.len();
    let normals = &part.posed.normals;
    let weight = vertex_areas(part.posed);
    // The first of the vertices at one place with one normal, for each.
    let mut known: HashMap<[i64; 6], usize> = HashMap::new();
    let cell = 1e4 / occluders.radius.max(1e-9);
    let first: Vec<usize> = (0..n)
        .map(|v| {
            let (p, d) = (part.posed.positions[v], normals[v]);
            let key = [p[0] * cell, p[1] * cell, p[2] * cell, d[0] * 64.0, d[1] * 64.0, d[2] * 64.0].map(|x| x.round() as i64);
            *known.entry(key).or_insert(v)
        })
        .collect();
    // Each vertex's own openness, that of the first at its place: the dearest thing a model's cook asks for, and even
    // paint does without.
    let open = std::cell::OnceCell::new();
    let open = || {
        open.get_or_init(|| {
            let mut open = vec![0.0; n];
            for (v, &first) in first.iter().enumerate() {
                open[v] = if first == v { occluders.open(part.posed.positions[v], normals[v], v as u32) } else { open[first] };
            }
            open
        })
        .as_slice()
    };
    let (bottom, top) = part.posed.positions.iter().fold((f64::MAX, f64::MIN), |(l, h), p| (l.min(p[1]), h.max(p[1])));
    let rise = (top - bottom).max(1e-9);
    let height: Vec<f64> = part.posed.positions.iter().map(|p| (p[1] - bottom) / rise - 0.5).collect();
    let (mut out, painted) =
        light_in(&Samples { paint: &part.paint, normals, height: &height, open: &open, weight: &weight, places: known.len(), flat: true });
    let light: Vec<f64> = part.paint.iter().map(|&c| luma(c)).collect();
    level(&mut out, part.albedo, part.range, &light, &weight, &painted);
    deep_and_under(&mut out.stops, &light, normals, &open, &weight);
    out
}

/// Paint under this share of the lit corners' is near black.
const NEAR_BLACK: f64 = 0.25;
/// What an open face turned down and painted near black keeps of the lit corners' light.
const UNDER_FLOOR: f64 = 0.25;
/// A place open less than this share of what the lit corners are is closed in: a pit, a trench, a mouth.
const CLOSED_IN: f64 = 0.8;

/// Painted near black, a corner is either a depth or a face the game's lamps never reach. Where the shape closes in
/// there, the darkness is the drawing's mark of a depth (a sand pit, a trench) and goes far past what the shape's own
/// shade gives back: only that shade is taken out of it. An open face turned down was painted for lamps from above:
/// traced light reaches it, so it keeps a floor of the lit corners' light. And no dark corner ends darker beside the
/// lit ones than it was painted. `stops`: `level`'s, moved in place; `open`: each corner's own openness, asked for where a
/// corner is near black.
pub fn deep_and_under<'a>(stops: &mut [f64], light: &[f64], normals: &[V3], open: &dyn Fn() -> &'a [f64], weight: &[f64]) {
    let bright = quantile_of(light, weight, 0.9);
    let lit: Vec<usize> = (0..stops.len()).filter(|&v| light[v] >= 0.6 * bright).collect();
    if bright <= PAINT_LEAST || lit.is_empty() {
        return;
    }
    let of_lit = |values: &[f64]| {
        let (a, w): (Vec<f64>, Vec<f64>) = lit.iter().map(|&v| (values[v], weight[v])).unzip();
        quantile_of(&a, &w, 0.5)
    };
    let gain = of_lit(stops);
    let shades = std::cell::LazyCell::new(|| {
        let clear = of_lit(open()).max(1.0 / 16.0);
        open().iter().map(|open| open / clear).collect::<Vec<_>>()
    });
    for v in 0..stops.len() {
        let share = light[v] / bright;
        if share >= 0.5 {
            continue;
        }
        let mut s = stops[v].max(gain);
        if share < NEAR_BLACK {
            let shade = shades[v];
            if shade < CLOSED_IN {
                s = gain + (1.0 / shade.max(0.25)).log2();
            } else if normals[v][1] < -0.3 {
                s = s.max(gain + (UNDER_FLOOR / share.max(PAINT_LEAST)).log2());
            }
        }
        stops[v] = s.clamp(-STOPS, STOPS);
    }
}

/// Points of a surface with paint on them: a mesh's vertices, or a map's texels where they lie on the mesh
/// (debake_map.rs). Each list is a point each.
pub struct Samples<'a> {
    pub paint: &'a [V3],
    pub normals: &'a [V3],
    /// Minus a half at the bottom, a half at the top.
    pub height: &'a [f64],
    /// The model's own openness there (Occluders::open), worked out when it is asked for.
    pub open: &'a dyn Fn() -> &'a [f64],
    /// Shares of the area: their sum is 1.
    pub weight: &'a [f64],
    /// How many of the points stand apart.
    pub places: usize,
    /// Where nothing smooth explains the paint, all its brightness may go (Cleaned::Flat): a mesh's paint, never a
    /// map, whose brightness is its drawing.
    pub flat: bool,
}

/// The light painted over a surface, in stops about its own mean (with its sign: lit is positive), and what the paint
/// is like without it. `stops` is left empty.
pub fn light_in(samples: &Samples) -> (Unpainted, Vec<f64>) {
    let &Samples { paint, normals, height, open, weight, places, flat } = samples;
    let n = paint.len();
    let light: Vec<f64> = paint.iter().map(|&c| luma(c)).collect();
    let (low, high) = (quantile_of(&light, weight, 0.02).max(PAINT_LEAST), quantile_of(&light, weight, 0.98).max(PAINT_LEAST));
    let spread = (high / low).log2();
    let before = facing_correlation(normals, &light, weight);
    let mut out = Unpainted { stops: Vec::new(), state: Cleaned::Even, before, after: before, within: before, occlusion: 0.0, tints: 1, spread };
    // Nothing that varies by more than the 8-bit paint's own steps.
    if n < 3 || (spread < 1.0 / 30.0 && before < CORRELATION) {
        return (out, vec![0.0; n]);
    }
    let (tint, count) = tints(paint, weight);
    out.tints = count;
    let log: Vec<f64> = light.iter().map(|l| l.max(PAINT_LEAST).log2()).collect();
    // As many terms as the separate points can bear.
    let directions = match places {
        0..=3 => 0,
        4..=19 => 3,
        _ => HARMONICS,
    };
    let with_height = places >= 12;
    let open: Vec<f64> = if with_height { open().iter().map(|o| o.max(0.05).log2()).collect() } else { Vec::new() };
    let terms_all = directions + if with_height { 2 } else { 0 };
    let row = |v: usize| {
        let mut row = harmonic_terms(normals[v]);
        if with_height {
            (row[directions], row[directions + 1]) = (height[v], open[v]);
        }
        row
    };
    let tint_of = |v: usize| tint[v];
    // Robust (Huber): a painted mark or a black seam is the artist's, and does not bend the light's fit.
    let mut w = weight.to_vec();
    let mut terms: Option<Vec<f64>> = None;
    for _ in 0..12 {
        let Some(mut c) = least_squares(count, terms_all, &tint_of, row, &log, &w) else { break };
        if with_height && c[c.len() - 1] < 0.0 {
            // Paint that brightens where the model closes in is not occlusion: fit without it.
            let last = c.len() - 1;
            if let Some(d) = least_squares(count, terms_all - 1, &tint_of, row, &log, &w) {
                c = d;
            }
            c.resize(last + 1, 0.0);
            c[last] = 0.0;
        }
        let off: Vec<f64> = (0..n).map(|v| (log[v] - row(v)[..terms_all].iter().zip(&c[count..]).fold(c[tint_of(v)], |sum, (a, b)| sum + a * b)).abs()).collect();
        let scale = (1.4826 * quantile_of(&off, weight, 0.5)).max(0.02);
        for ((w, &own), off) in w.iter_mut().zip(weight).zip(&off) {
            *w = own * (1.345 * scale / off.max(1e-12)).min(1.0);
        }
        terms = Some(c);
    }
    let Some(terms) = terms else {
        out.state = Cleaned::Left;
        return (out, vec![0.0; n]);
    };
    if with_height {
        out.occlusion = terms[terms.len() - 1];
    }
    // The painted light in stops, against its own area mean: what comes out.
    let mut painted: Vec<f64> = (0..n).map(|v| sum_of(&row(v)[..terms_all], &terms[count..])).collect();
    let left = |painted: &[f64]| -> Vec<f64> { light.iter().zip(painted).map(|(l, p)| l * 2f64.powf(-p.clamp(-STOPS, STOPS))).collect() };
    // Each vertex against its tint's mean.
    let against_tint = |left: &[f64]| -> Vec<f64> {
        let mut sum = vec![(0.0, 0.0); count];
        for v in 0..n {
            sum[tint[v]].0 += left[v] * weight[v];
            sum[tint[v]].1 += weight[v];
        }
        (0..n).map(|v| left[v] * sum[tint[v]].1 / sum[tint[v]].0.max(1e-12)).collect()
    };
    let centre = |painted: &mut Vec<f64>| {
        let m: f64 = painted.iter().zip(weight).map(|(p, w)| p * w).sum();
        painted.iter_mut().for_each(|p| *p -= m);
    };
    centre(&mut painted);
    // What the robust fit set aside can still follow the facing (a shade painted with a hard edge). A few plain fits of
    // what is left take that out as well; each tint keeps its level.
    for _ in 0..12 {
        let now = against_tint(&left(&painted));
        if facing_correlation(normals, &now, weight) < 0.25 * CORRELATION {
            break;
        }
        // On the luminance itself, as the test is, and not on its logarithm.
        let Some(c) = least_squares(count, directions, &tint_of, row, &now, weight) else { break };
        for (v, p) in painted.iter_mut().enumerate() {
            let lift = 1.0 + sum_of(&row(v)[..directions], &c[count..]);
            *p += lift.clamp(0.25, 4.0).log2();
        }
        centre(&mut painted);
    }
    let judge = |painted: &[f64]| -> (f64, f64) {
        let now = left(painted);
        (facing_correlation(normals, &now, weight), facing_correlation(normals, &against_tint(&now), weight))
    };
    (out.after, out.within) = judge(&painted);
    if out.after >= CORRELATION && out.within >= CORRELATION {
        // The tints were not what told the sides apart (a shade painted in another hue reads as a tint of its own): the
        // whole part as one paint, its luminance alone; the hues stay.
        let mut one = painted.clone();
        for _ in 0..24 {
            let now = left(&one);
            let mean: f64 = now.iter().zip(weight).map(|(v, w)| v * w).sum::<f64>().max(1e-12);
            let now: Vec<f64> = now.iter().map(|v| v / mean).collect();
            if facing_correlation(normals, &now, weight) < 0.25 * CORRELATION {
                break;
            }
            let Some(c) = least_squares(1, directions, &|_| 0, row, &now, weight) else { break };
            for (v, p) in one.iter_mut().enumerate() {
                let lift = row(v)[..directions].iter().zip(&c[1..]).fold(c[0], |sum, (a, b)| sum + a * b);
                *p = (*p + lift.clamp(0.25, 4.0).log2()).clamp(-STOPS, STOPS);
            }
            centre(&mut one);
        }
        let (after, within) = judge(&one);
        if after.min(within) < out.after.min(out.within) {
            (out.after, out.within, painted) = (after, within, one);
        }
    }
    if flat && out.after >= CORRELATION && out.within >= CORRELATION {
        let mean = light.iter().zip(weight).map(|(l, w)| l * w).sum::<f64>().max(PAINT_LEAST);
        let mut whole: Vec<f64> = light.iter().map(|l| (l.max(PAINT_LEAST) / mean).log2()).collect();
        centre(&mut whole);
        let (after, within) = judge(&whole);
        if after < CORRELATION {
            (out.after, out.within, painted) = (after, within, whole);
            out.state = Cleaned::Flat;
            return (out, painted);
        }
    }
    out.state = if out.after < CORRELATION {
        Cleaned::Clean
    } else if out.within < CORRELATION {
        Cleaned::TintBySide
    } else {
        Cleaned::Left
    };
    (out, painted)
}

/// The gains from the painted light, and the part's level: the surface is what the paint was where it was lit (the
/// light's own ninth decile), held to the range its substance keeps. The level was what turned a character pale when
/// the old split lifted its shade: here it is set apart from the shape of the light, and by what the part is made of.
pub fn level(out: &mut Unpainted, albedo: f64, range: [f64; 2], light: &[f64], weight: &[f64], painted: &[f64]) {
    let lit = quantile_of(painted, weight, 0.9);
    let mean = |stops: &dyn Fn(usize) -> f64| -> f64 { (0..light.len()).map(|v| weight[v] * light[v] * 2f64.powf(stops(v))).sum() };
    let before = mean(&|_| 0.0).max(1e-9);
    // No point is lifted past the brightest its paint shows: the light's fit is smooth, and where a small part (a nose,
    // an ear) is painted bright on a side the fit takes for shade, the lift went up to four stops over white. The
    // renderers hold a colour under white, and Mario's face came out even grey.
    let bright = quantile_of(light, weight, 0.98).max(PAINT_LEAST);
    let lift = |v: usize| (lit - painted[v]).min((bright / light[v].max(PAINT_LEAST)).log2().max(0.0)).clamp(-STOPS, STOPS);
    let after = mean(&lift);
    let now = albedo * after / before;
    // No surface is brighter than the brightest its paint shows, nor outside its substance's range.
    let most = albedo * bright.max(before) / before;
    let shift = if now > 0.0 { (now.min(most).clamp(range[0], range[1]) / now).log2() } else { 0.0 };
    out.stops = (0..light.len()).map(|v| (lift(v) + shift).clamp(-STOPS, STOPS)).collect();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_table_gives_a_material_its_share() {
        let parse = |text: &str| Overrides::parse(text, "a table");
        let t = parse("# note\nmodel\tmaterial\tclass\tdebake\nCave\tWall_v\t\t1\ncave\tDecal*\t\t0\ncave\tMoss\t\tauto\ncave\tRock\tmetal\n").unwrap();
        assert_eq!(t.row("cave", "Wall_v"), Some(1.0));
        assert_eq!(t.row("CAVE", "DecalLeaf"), Some(0.0), "a trailing * matches the names that begin so");
        assert_eq!(t.row("cave", "Moss"), Some(1.0), "auto is all of it");
        assert_eq!((t.row("cave", "Rock"), t.row("other", "Wall_v")), (None, None), "an empty or missing cell gives none");
        assert!(parse("model\tmaterial\tdebake\na\tb\t1.5\n").is_err(), "a share past 1 is refused");
        assert!(parse("model\tmaterial\tdebake\na\tb\tsome\n").is_err(), "a share that is not a number is refused");
        assert_eq!(parse("model\tmaterial\na\tb\n").unwrap().row("a", "b"), None, "a table may have no such column");
    }

    #[test]
    fn a_pit_stays_dark_and_an_open_underside_does_not_stay_black() {
        // Lit sand; a pit's floor (closed in) and its wall painted near black; a black underside in the open; a face
        // the light's fit darkened past its paint; a black face turned up, in the open: the drawing's own mark.
        let light = [1.0, 1.0, 1.0, 0.02, 0.1, 0.02, 0.4, 0.02];
        let normals: Vec<V3> = [1.0, 1.0, 1.0, 1.0, 0.0, -1.0, 0.0, 1.0].iter().map(|&y| [0.0, y, 1.0 - f64::abs(y)]).collect();
        let open = [1.0, 1.0, 1.0, 0.4, 0.7, 1.0, 1.0, 1.0];
        // What the fit gave: the pit lifted by three stops, one face pushed down.
        let mut stops = [0.0, 0.0, 0.0, 3.0, 2.5, 0.5, -1.0, 0.0];
        deep_and_under(&mut stops, &light, &normals, &|| &open, &[0.125; 8]);
        // With no corner near black nobody asks how open the corners are.
        deep_and_under(&mut [0.5; 8], &[1.0, 0.9, 0.5, 0.4, 1.0, 0.3, 0.26, 1.0], &normals, &|| panic!("asked for"), &[0.125; 8]);
        let after: Vec<f64> = (0..8).map(|v| light[v] * 2f64.powf(stops[v])).collect();
        assert!((after[3] - 0.05).abs() < 1e-6, "the floor of the pit keeps its dark but for the shape's own shade: {after:?}");
        assert!((after[4] - 0.1 / 0.7).abs() < 1e-6, "and the wall: {after:?}");
        assert!((after[5] - UNDER_FLOOR).abs() < 1e-6, "an open underside is lifted to the floor: {after:?}");
        assert_eq!(stops[6], 0.0, "no dark corner ends darker than it was painted");
        assert_eq!(&stops[..3], &[0.0; 3], "the lit corners are left");
        assert_eq!(stops[7], 0.0, "a black mark in the open, turned up, stays");
    }

    #[test]
    fn the_gain_byte_round_trips() {
        for g in [0.0625, 0.3, 1.0, 1.013, 1.5, 2.0, 3.3, 16.0] {
            let back = decode(encode([g, g * 0.9, g.min(1.0)]));
            assert!((back[0] - g).abs() / g < 0.012, "{g} to {:?}", back);
        }
        assert_eq!(encode([1.0; 3]), 0, "a gain of 1 is the word 0");
    }

    // ---- the whole split in the bind pose

    fn ball(n: usize, radius: f64, at: V3) -> Posed {
        let mut p = Posed { positions: Vec::new(), normals: Vec::new(), indices: Vec::new() };
        for i in 0..=n {
            for j in 0..=2 * n {
                let (a, b) = (std::f64::consts::PI * i as f64 / n as f64, std::f64::consts::PI * j as f64 / n as f64);
                let d = [a.sin() * b.cos(), a.cos(), a.sin() * b.sin()];
                p.positions.push([0, 1, 2].map(|k: usize| at[k] + radius * d[k]));
                p.normals.push(d);
                if i < n && j < 2 * n {
                    let (row, k) = ((2 * n + 1) as u32, (i * (2 * n + 1) + j) as u32);
                    p.indices.extend([k, k + 1, k + row, k + 1, k + row + 1, k + row]);
                }
            }
        }
        p
    }

    fn taken(posed: &Posed, paint: Vec<V3>) -> (Unpainted, Vec<f64>) {
        let occluders = Occluders::new(&[posed]);
        let light: Vec<f64> = paint.iter().map(|&c| luma(c)).collect();
        let out = unpaint(&Part { posed, paint, albedo: 0.3, range: [0.02, 0.9] }, &occluders);
        let left = light.iter().zip(&out.stops).map(|(l, s)| l * 2f64.powf(*s)).collect();
        (out, left)
    }

    #[test]
    fn a_painted_sun_goes_whole_and_darkens_as_well_as_lifts() {
        let b = ball(16, 100.0, [0.0; 3]);
        let sun = unit([0.4, 0.8, 0.3]);
        let paint: Vec<V3> = b.normals.iter().map(|&n| [0.6, 0.4, 0.2].map(|c| c * (0.15 + 0.85 * dot(n, sun).max(0.0)))).collect();
        let (out, left) = taken(&b, paint);
        assert!(out.before > 0.8, "{}", out.before);
        assert_eq!(out.state, Cleaned::Clean, "before {} after {} within {}", out.before, out.after, out.within);
        assert!(out.after < CORRELATION);
        let w = vertex_areas(&b);
        assert!(quantile_of(&left, &w, 0.95) / quantile_of(&left, &w, 0.05) < 2.2, "a six-fold shade comes to about two");
        assert!(out.stops.iter().any(|&s| s < 0.0) && out.stops.iter().any(|&s| s > 1.0));
    }

    /// The sums over the points as they were made of whole rows, the tints' zeros and all.
    fn of_whole_rows(x: &[Vec<f64>], y: &[f64], w: &[f64], free: usize) -> Option<Vec<f64>> {
        let n = x.first()?.len();
        let (mut a, mut b) = (vec![vec![0.0; n]; n], vec![0.0; n]);
        for ((row, &y), &w) in x.iter().zip(y).zip(w) {
            for i in 0..n {
                let wi = w * row[i];
                b[i] += wi * y;
                for j in i..n {
                    a[i][j] += wi * row[j];
                }
            }
        }
        for i in 0..n {
            for j in 0..i {
                a[i][j] = a[j][i];
            }
            a[i][i] += if i >= free { 1e-4 } else { 1e-9 };
        }
        solve(a, b)
    }

    /// Bit for bit: the game file is made of what these fits give.
    #[test]
    fn a_fit_gives_the_same_whether_its_rows_are_kept_or_not() {
        let mut seed = 1u64;
        let mut next = || {
            seed = seed.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
            (seed >> 11) as f64 / (1u64 << 53) as f64 * 2.0 - 1.0
        };
        for (tints, terms) in [(1, 3), (1, 0), (1, 8), (3, 10), (5, 9), (2, 5), (6, 0)] {
            let count = 500;
            let of: Vec<usize> = (0..count).map(|v| if v < tints { v } else { (next().abs() * tints as f64) as usize % tints }).collect();
            let rest: Vec<[f64; TERMS]> = (0..count).map(|_| std::array::from_fn(|_| next())).collect();
            let (y, w): (Vec<f64>, Vec<f64>) = (0..count).map(|v| (next() * 5.0, if v % 17 == 0 { 0.0 } else { next().abs() })).unzip();
            let rows: Vec<Vec<f64>> = (0..count).map(|v| (0..tints).map(|t| f64::from(u8::from(t == of[v]))).chain(rest[v][..terms].iter().copied()).collect()).collect();
            let bits = |c: Option<Vec<f64>>| c.unwrap().iter().map(|v| v.to_bits()).collect::<Vec<_>>();
            assert_eq!(bits(least_squares(tints, terms, &|v| of[v], |v| rest[v], &y, &w)), bits(of_whole_rows(&rows, &y, &w, tints)), "{tints} tints, {terms} terms");
        }
    }

    /// Openness is most of a model's cook, and most vertex colours are one white: they do without.
    #[test]
    fn an_even_paint_asks_for_no_openness() {
        let normals: Vec<V3> = (0..40).map(|n| unit([f64::from(n % 5) - 2.0, f64::from(n % 7) - 3.0, 1.0])).collect();
        let samples = Samples { paint: &[[0.7, 0.6, 0.5]; 40], normals: &normals, height: &[0.0; 40], open: &|| panic!("asked for"), weight: &[1.0 / 40.0; 40], places: 40, flat: true };
        assert_eq!(light_in(&samples).0.state, Cleaned::Even);
    }

    #[test]
    fn a_tint_by_hue_is_kept() {
        // Moss over dirt, no light in it: green above, brown below, about the same brightness.
        let b = ball(16, 100.0, [0.0; 3]);
        let paint: Vec<V3> = b.normals.iter().map(|n| if n[1] > 0.2 { [0.10, 0.30, 0.05] } else { [0.35, 0.18, 0.08] }).collect();
        let (out, _) = taken(&b, paint.clone());
        assert_eq!(out.tints, 2);
        let off = out.stops.iter().fold((f64::MAX, f64::MIN), |(l, h), &s| (l.min(s), h.max(s)));
        assert!(off.1 - off.0 < 0.1, "the two tints keep their levels: {off:?}");
        // The same under a painted sun: the sun goes, the tints stay.
        let lit: Vec<V3> = paint.iter().zip(&b.normals).map(|(c, n)| c.map(|v| v * (0.3 + 0.7 * n[0].max(0.0)))).collect();
        let (out, _) = taken(&b, lit);
        assert!(out.within < CORRELATION, "{}", out.within);
    }

    #[test]
    fn a_part_too_small_to_fit_a_light_to_loses_its_whole_brightness() {
        // Three corners, each facing its own way and each darker than the last: nothing to fit, and it is shading.
        let part = Posed {
            positions: vec![[0.0, 0.0, 0.0], [10.0, 0.0, 0.0], [0.0, 0.0, 10.0]],
            normals: vec![[0.0, 1.0, 0.0], unit([1.0, 1.0, 0.0]), unit([0.0, 0.3, 1.0])],
            indices: vec![0, 1, 2],
        };
        let (out, left) = taken(&part, vec![[0.6, 0.3, 0.1], [0.3, 0.15, 0.05], [0.12, 0.06, 0.02]]);
        assert_eq!(out.state, Cleaned::Flat, "before {} after {}", out.before, out.after);
        assert!((left[0] / left[1] - 1.0).abs() < 1e-6 && (left[0] / left[2] - 1.0).abs() < 1e-6, "one brightness, its hue kept: {left:?}");
    }

    #[test]
    fn the_models_own_occlusion_is_found_and_taken_out() {
        // A ball that rests on a wide plate: the plate's middle is closed in.
        let b = ball(12, 60.0, [0.0, 62.0, 0.0]);
        let mut plate = Posed { positions: Vec::new(), normals: Vec::new(), indices: Vec::new() };
        for i in 0..=24u32 {
            for j in 0..=24u32 {
                plate.positions.push([f64::from(i) * 12.0 - 144.0, 0.0, f64::from(j) * 12.0 - 144.0]);
                plate.normals.push([0.0, 1.0, 0.0]);
                if i < 24 && j < 24 {
                    let k = i * 25 + j;
                    plate.indices.extend([k, k + 1, k + 25, k + 1, k + 26, k + 25]);
                }
            }
        }
        let middle = 12 * 25 + 12;
        let occluders = Occluders::new(&[&b, &plate]);
        let open: Vec<f64> = plate.positions.iter().map(|&p| occluders.open(p, [0.0, 1.0, 0.0], 1)).collect();
        assert!(open[middle] < 0.3 && open[0] > 0.95, "{} {}", open[middle], open[0]);
        let paint = open.iter().map(|a| [0.5 * a; 3]).collect();
        let out = unpaint(&Part { posed: &plate, paint, albedo: 0.3, range: [0.02, 0.9] }, &occluders);
        assert!((out.occlusion - 1.0).abs() < 0.2, "{}", out.occlusion);
        assert!(out.stops[middle] > 1.0, "the closed-in middle is lifted");
    }

    #[test]
    fn the_level_is_the_substances() {
        let b = ball(16, 100.0, [0.0; 3]);
        let occluders = Occluders::new(&[&b]);
        let paint: Vec<V3> = b.normals.iter().map(|n| [0.2 + 0.8 * n[1].max(0.0); 3]).collect();
        let out = unpaint(&Part { posed: &b, paint: paint.clone(), albedo: 0.5, range: [0.1, 0.35] }, &occluders);
        let w = vertex_areas(&b);
        let mean = |g: &dyn Fn(usize) -> f64| (0..paint.len()).map(|v| w[v] * paint[v][0] * g(v)).sum::<f64>();
        let albedo = 0.5 * mean(&|v| 2f64.powf(out.stops[v])) / mean(&|_| 1.0);
        assert!((albedo - 0.35).abs() < 1e-6, "a lifted skin does not go pale past what skin is: {albedo}");
    }

    #[test]
    fn a_bright_point_on_the_painted_shade_is_not_lifted_past_its_paint() {
        // A face lit from above, its nose painted as bright as its brow on the side the fit takes for shade.
        let b = ball(16, 100.0, [0.0; 3]);
        let nose = |n: &V3| n[1] < -0.2 && n[1] > -0.5 && n[2] > 0.8;
        let skin = [1.0, 0.57, 0.26];
        let paint: Vec<V3> = b.normals.iter().map(|n| skin.map(|c| c * if nose(n) { 1.0 } else { 0.12 + 0.88 * n[1].max(0.0) })).collect();
        let (out, _) = taken(&b, paint.clone());
        let w = vertex_areas(&b);
        let light: Vec<f64> = paint.iter().map(|&c| luma(c)).collect();
        let bright = quantile_of(&light, &w, 0.98);
        let shift = |v: usize| light[v] * 2f64.powf(out.stops[v]);
        let most = (0..paint.len()).map(shift).fold(0.0f64, f64::max);
        let held = (0..paint.len()).filter(|&v| nose(&b.normals[v])).map(shift).fold(0.0f64, f64::max);
        assert!(b.normals.iter().any(nose), "the nose has points");
        assert!(out.stops.iter().any(|&s| s > 1.0), "the painted shade is still lifted");
        assert!(held <= most * 1.0001 && most <= bright * 1.05, "no point over the brightest of the paint: {most} of {bright}");
    }

    #[test]
    fn a_rigid_part_is_placed_by_its_joint() {
        use super::super::model_ir::{JointIr, ModelIr, NONE};
        let joint = |parent: u32, translation: [f32; 3], rotation: [f32; 3]| JointIr { parent, translation, rotation, scale: [1.0; 3], ..Default::default() };
        let half = std::f32::consts::FRAC_PI_2;
        let ir = ModelIr { joints: vec![joint(1, [0.0, 10.0, 0.0], [0.0; 3]), joint(NONE, [5.0, 0.0, 0.0], [0.0, 0.0, half])], ..Default::default() };
        let joints = rest_joints(&ir);
        let posed = pose(&[[1.0, 0.0, 0.0]; 2], &[[1.0, 0.0, 0.0]; 2], &[], &joints, &|v| (v as u8, 0));
        let close = |a: V3, b: V3| dot(sub(a, b), sub(a, b)) < 1e-10;
        assert!(close(posed.positions[0], [-5.0, 1.0, 0.0]), "{:?}", posed.positions[0]);
        assert!(close(posed.normals[0], [0.0, 1.0, 0.0]));
        assert!(close(posed.positions[1], [1.0, 0.0, 0.0]), "a weighted vertex is in the model's space as it is");
    }

    #[test]
    fn the_stops_byte_round_trips() {
        for s in [-4.0, -1.3, 0.0, 0.02, 2.5, 4.0] {
            assert!((decode_stops(encode_stops(s)) - s).abs() <= STOPS / 127.0 / 2.0 + 1e-12);
        }
        assert_eq!((encode_stops(0.0), encode_stops(9.0), encode_stops(-9.0)), (128, 255, 1));
    }

    /// A finer surface's points take the gains of the edge they stand on, and one joined to nothing the mean.
    #[test]
    fn gains_spread_to_the_points_a_finer_surface_adds() {
        let at = |x: f32, y: f32| [x, y, 0.0];
        // An edge of 3 with its two points a third of the way from either end, and a corner above.
        let places = [at(0.0, 0.0), at(3.0, 0.0), at(1.5, 100.0), at(1.0, 0.0), at(2.0, 0.0), at(9.0, 9.0)];
        let got = super::spread(&[0.0, 3.0, 1.5], &places, &[&[0, 1, 2], &[0, 3, 2, 3, 4, 2, 4, 1, 2]]);
        assert_eq!(got[..3], [0.0, 3.0, 1.5], "the first keep theirs");
        assert!((got[3] - 1.0).abs() < 0.02 && (got[4] - 2.0).abs() < 0.02, "{got:?}");
        assert_eq!(got[5], 1.5, "joined to none: their mean");
        assert_eq!(super::spread(&[1.0], &places[..1], &[]), [1.0]);
    }
}
