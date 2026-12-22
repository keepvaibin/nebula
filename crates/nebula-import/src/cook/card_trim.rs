//! Conservative card trim and card-clump bent normals (audit 02 §11.5).
//!
//! **Trim.** A card is a flat, isolated triangle or quad (two triangles sharing one edge) of a cull-none material whose
//! alpha test is decided by one map's alpha alone (opacity_symbolic::TexelAlpha with a threshold). Each card is cut
//! down to a convex polygon of at most 8 sides that holds every point a sample could take a passing texel from:
//!  - every texture of the model counts, not only the one bound: a texture-pattern clip swaps a slot's texture for
//!    another of the model's own (its frames are numbers in the model's texture table), so the kept region is the union;
//!  - every level a sampler can reach (the texture's min_lod to max_lod, all its levels when it mips) counts, each with
//!    its own texels;
//!  - each passing texel is grown by its sampler's footprint: half a texel for a bilinear tap, plus eight texels when
//!    the sampler may filter anisotropically (the renderer allows up to 16 taps along the major axis, renderer_d3d11.cpp
//!    sampler rule), nothing for a point sample; wrap modes (repeat, mirror, clamp) are followed;
//!  - the region removed is therefore transparent to the test at every level, through every filter: the picture is
//!    the same in every mode, Original included, and the BLAS loses only area no ray could stop on.
//! Every attribute of the card must be affine over it (a quad's fourth corner where the other three put it), so the
//! trimmed polygon carries the same colour, normal and coordinate fields the two triangles did. A card whose triangles
//! the watertight refinement subdivided keeps its triangles.
//!
//! **Bent normals.** Cards whose bounds overlap form a clump; a clump of two or more cards gets, at each vertex, the
//! authored normal blended halfway toward the direction from the clump's area centroid, renormalised (Enhanced and RT
//! read it; Original reads the authored normals).

use super::model_ir::*;
use super::model_write::MeshStreams;
use super::opacity_symbolic::{AlphaTest, MaterialOpacity};
use super::texture;
use std::collections::HashMap;

type P2 = [f64; 2];
type D3 = [f64; 3];

/// Taps the renderer may take along an anisotropic footprint's major axis.
pub const MOST_ANISOTROPY: f64 = 16.0;
/// At most this many sides to a trimmed card.
pub const MOST_SIDES: usize = 8;
/// A trim is kept when it removes at least this share of the card's area.
pub const LEAST_SAVING: f64 = 0.05;

/// One level of a texture as the trim reads it: which texels pass the material's test.
#[derive(Clone)]
pub struct LevelPass {
    pub width: u32,
    pub height: u32,
    pub pass: Vec<bool>,
}

/// A texture's passing texels at every level a sampler can reach, its wrap modes and its footprint growth (texels).
#[derive(Clone)]
pub struct TexturePass {
    pub levels: Vec<LevelPass>,
    pub wrap_s: u8,
    pub wrap_t: u8,
    pub grow: f64,
}

/// How far a sample at a point can reach, in texels of the level it reads, past the texel the point is in: the
/// texture's sampler as the renderer builds it (renderer_d3d11.cpp: anisotropic only with linear filters and levels,
/// never on authored levels).
pub fn footprint_growth(t: &TextureIr, authored_levels: bool) -> f64 {
    let min_linear = matches!(t.min_filter, 1 | 3 | 5);
    let mag_linear = t.mag_filter != 0;
    let mips = !matches!(t.min_filter, 0 | 1);
    let bilinear = if min_linear || mag_linear { 0.5 } else { 0.0 };
    // Assumed possible wherever the renderer could choose it (a wider footprint is only ever more conservative).
    let anisotropic = mips && min_linear && mag_linear && !authored_levels;
    bilinear + if anisotropic { MOST_ANISOTROPY / 2.0 } else { 0.0 }
}

/// The levels of `levels` a sampler of `t` can reach.
fn reachable(t: &TextureIr, count: usize) -> std::ops::Range<usize> {
    if matches!(t.min_filter, 0 | 1) || count == 0 {
        return 0..count.min(1);
    }
    let lo = (t.min_lod.max(0.0).floor() as usize).min(count - 1);
    let hi = if t.max_lod > 0.0 { (t.max_lod.ceil() as usize + 1).min(count) } else { count };
    lo..hi.max(lo + 1)
}

/// A texture's passing texels for a test (passes[a] for texel alpha a), from its record; None when the record cannot
/// be read (then nothing may be trimmed against it).
pub fn texture_pass(t: &TextureIr, record: &[u8], passes: &[bool; 256]) -> Option<TexturePass> {
    let levels = texture::record_levels(record)?;
    let authored = record.get(30).is_some_and(|f| f & 2 != 0);
    let range = reachable(t, levels.len());
    let levels = levels[range]
        .iter()
        .map(|(w, h, texels)| LevelPass { width: *w, height: *h, pass: texels.iter().map(|c| passes[c[3] as usize]).collect() })
        .collect();
    Some(TexturePass { levels, wrap_s: t.wrap_s, wrap_t: t.wrap_t, grow: footprint_growth(t, authored) })
}

fn wrap(i: i64, n: u32, mode: u8) -> u32 {
    let n = n as i64;
    match mode {
        0 => i.clamp(0, n - 1) as u32,
        2 => {
            let p = i.rem_euclid(2 * n);
            (if p < n { p } else { 2 * n - 1 - p }) as u32
        }
        _ => i.rem_euclid(n) as u32,
    }
}

fn cross2(o: P2, a: P2, b: P2) -> f64 {
    (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])
}

/// Andrew's monotone chain, counter-clockwise, collinear points dropped.
pub fn convex_hull(mut points: Vec<P2>) -> Vec<P2> {
    points.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    points.dedup();
    if points.len() < 3 {
        return points;
    }
    let mut hull: Vec<P2> = Vec::with_capacity(points.len() * 2);
    for pass in 0..2 {
        let start = hull.len();
        let iter: Box<dyn Iterator<Item = &P2>> = if pass == 0 { Box::new(points.iter()) } else { Box::new(points.iter().rev()) };
        for &p in iter {
            while hull.len() >= start + 2 && cross2(hull[hull.len() - 2], hull[hull.len() - 1], p) <= 0.0 {
                hull.pop();
            }
            hull.push(p);
        }
        hull.pop();
    }
    hull
}

pub fn area(poly: &[P2]) -> f64 {
    let n = poly.len();
    (0..n).map(|i| poly[i][0] * poly[(i + 1) % n][1] - poly[(i + 1) % n][0] * poly[i][1]).sum::<f64>() * 0.5
}

/// Sutherland-Hodgman: `subject` clipped to the convex counter-clockwise `clip`.
pub fn clip_convex(subject: &[P2], clip: &[P2]) -> Vec<P2> {
    let mut out = subject.to_vec();
    for i in 0..clip.len() {
        if out.is_empty() {
            break;
        }
        let (a, b) = (clip[i], clip[(i + 1) % clip.len()]);
        let input = std::mem::take(&mut out);
        for j in 0..input.len() {
            let (p, q) = (input[j], input[(j + 1) % input.len()]);
            let (dp, dq) = (cross2(a, b, p), cross2(a, b, q));
            if dp >= 0.0 {
                out.push(p);
            }
            if (dp >= 0.0) != (dq >= 0.0) {
                let t = dp / (dp - dq);
                out.push([p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t]);
            }
        }
    }
    out
}

/// Whether `p` lies in the convex counter-clockwise `poly` (within `eps` of it).
fn inside(poly: &[P2], p: P2, eps: f64) -> bool {
    (0..poly.len()).all(|i| {
        let (a, b) = (poly[i], poly[(i + 1) % poly.len()]);
        let l = ((b[0] - a[0]).powi(2) + (b[1] - a[1]).powi(2)).sqrt();
        cross2(a, b, p) >= -eps * l
    })
}

/// The convex polygon (counter-clockwise, in UV) of the card `card` (convex, counter-clockwise, UV) that holds every
/// point a sample could take a passing texel of any of `textures` from; None when the whole card must stay or nothing
/// at all passes on it (the card is then left as it is: an empty card is still the game's).
pub fn kept_polygon(card: &[P2], textures: &[&TexturePass]) -> Option<Vec<P2>> {
    let (mut lo, mut hi) = ([f64::MAX; 2], [f64::MIN; 2]);
    for p in card {
        for k in 0..2 {
            lo[k] = lo[k].min(p[k]);
            hi[k] = hi[k].max(p[k]);
        }
    }
    let mut points: Vec<P2> = Vec::new();
    for t in textures {
        for level in &t.levels {
            let (w, h) = (level.width as f64, level.height as f64);
            let g = t.grow;
            // Texel rows and columns whose grown square can meet the card's bounds.
            let (x0, x1) = (((lo[0] * w) - g - 1.0).floor() as i64, ((hi[0] * w) + g + 1.0).ceil() as i64);
            let (y0, y1) = (((lo[1] * h) - g - 1.0).floor() as i64, ((hi[1] * h) + g + 1.0).ceil() as i64);
            if (x1 - x0) as f64 * (y1 - y0) as f64 > 4.0e7 {
                return None;
            }
            for y in y0..=y1 {
                let row = wrap(y, level.height, t.wrap_t) as usize * level.width as usize;
                // A row's passing texels as maximal runs: a run's grown squares make one rectangle, so the row's
                // union is exactly its runs' rectangles, each clipped to the card.
                let (v0, v1) = ((y as f64 - g) / h, (y as f64 + 1.0 + g) / h);
                if v1 <= lo[1] || v0 >= hi[1] {
                    continue;
                }
                let mut x = x0;
                while x <= x1 {
                    if !level.pass[row + wrap(x, level.width, t.wrap_s) as usize] {
                        x += 1;
                        continue;
                    }
                    let start = x;
                    while x + 1 <= x1 && level.pass[row + wrap(x + 1, level.width, t.wrap_s) as usize] {
                        x += 1;
                    }
                    let (u0, u1) = ((start as f64 - g) / w, (x as f64 + 1.0 + g) / w);
                    if u1 > lo[0] && u0 < hi[0] {
                        points.extend(clip_convex(&[[u0, v0], [u1, v0], [u1, v1], [u0, v1]], card));
                    }
                    x += 1;
                }
            }
        }
    }
    let hull = convex_hull(points);
    if hull.len() < 3 {
        return None;
    }
    let reduced = reduce_sides(hull, card)?;
    let whole = area(card);
    if area(&reduced) > whole * (1.0 - LEAST_SAVING) {
        return None;
    }
    Some(reduced)
}

/// The hull with sides removed (each by meeting its two neighbours' lines, the least added area first) until it has at
/// most MOST_SIDES, never leaving the card; None when that cannot be done.
fn reduce_sides(mut poly: Vec<P2>, card: &[P2]) -> Option<Vec<P2>> {
    while poly.len() > MOST_SIDES {
        let n = poly.len();
        let mut best: Option<(f64, usize, P2)> = None;
        for i in 0..n {
            // Side i runs poly[i] .. poly[i + 1]; its neighbours poly[i - 1] .. poly[i] and poly[i + 1] .. poly[i + 2].
            let (a, b, c, d) = (poly[(i + n - 1) % n], poly[i], poly[(i + 1) % n], poly[(i + 2) % n]);
            let (r, s) = ([b[0] - a[0], b[1] - a[1]], [d[0] - c[0], d[1] - c[1]]);
            let den = r[0] * s[1] - r[1] * s[0];
            if den.abs() < 1e-18 {
                continue;
            }
            let t = ((c[0] - a[0]) * s[1] - (c[1] - a[1]) * s[0]) / den;
            if t < 1.0 {
                // The lines meet behind b: removing the side would cut the hull.
                continue;
            }
            let x = [a[0] + r[0] * t, a[1] + r[1] * t];
            if !inside(card, x, 1e-9) {
                continue;
            }
            let added = cross2(b, x, c).abs() * 0.5;
            if best.is_none_or(|(least, _, _)| added < least) {
                best = Some((added, i, x));
            }
        }
        let (_, i, x) = best?;
        let n = poly.len();
        poly[i] = x;
        poly.remove((i + 1) % n);
    }
    Some(poly)
}

/// What the trim did to a model.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct TrimStats {
    pub cards: u64,
    pub trimmed: u64,
    pub area_before: f64,
    pub area_after: f64,
    pub triangles_before: u64,
    pub triangles_after: u64,
    pub skipped_not_affine: u64,
    pub skipped_refined: u64,
    /// Cards every part of which a sample can take a passing texel from, at some reachable level and footprint (or
    /// whose trim would save under LEAST_SAVING): left whole.
    pub kept_whole: u64,
    /// Trims the independent check (every_passing_texel_kept, texel by texel at every reachable level) refused: left
    /// whole, and never expected (the disc test requires 0).
    pub check_failures: u64,
    pub clumps: u64,
    pub bent_vertices: u64,
}

struct Card {
    mesh: usize,
    /// Its triangles' places in the mesh's index list (index of the first index).
    triangles: Vec<usize>,
    /// Its corners (mesh vertices), counter-clockwise in UV, no three in a line.
    corners: Vec<u32>,
    /// Every vertex of its triangles.
    vertices: Vec<u32>,
}

fn vertex_pos(m: &MeshStreams, v: u32) -> D3 {
    let p = m.positions[v as usize];
    [p[0] as f64, p[1] as f64, p[2] as f64]
}

/// The cards of a mesh, in the opacity coordinate `coord`: regions of triangles joined across shared edges (the same two
/// vertices on both sides: an attribute seam ends a region) that lie in one plane, on one draw matrix, wound alike in
/// UV, and whose union is a convex polygon in UV (the summed areas equal the hull's, the hull's corners are vertices).
/// One or two triangles of a quad are the common case; a subdivided card is one region. Whether every attribute is one
/// affine function of UV over it is checked where it is trimmed.
fn find_cards(mesh_index: usize, m: &MeshStreams, coord: usize) -> Vec<Card> {
    let tri = |t: usize| [m.indices[t * 3], m.indices[t * 3 + 1], m.indices[t * 3 + 2]];
    let count = m.indices.len() / 3;
    let uv_of = |v: u32| -> P2 {
        let t = m.coord(v as usize, coord);
        [t[0] as f64, t[1] as f64]
    };
    let plane = |t: usize| -> Option<D3> {
        let [a, b, c] = tri(t).map(|v| vertex_pos(m, v));
        let n = cross(sub(b, a), sub(c, a));
        let l = dot(n, n).sqrt();
        (l > 0.0).then(|| [n[0] / l, n[1] / l, n[2] / l])
    };
    let turn = |t: usize| {
        let [a, b, c] = tri(t).map(uv_of);
        cross2(a, b, c)
    };
    // Triangles by their (smaller, larger) vertex edges.
    let mut by_edge: HashMap<(u32, u32), Vec<usize>> = HashMap::new();
    for t in 0..count {
        let v = tri(t);
        for k in 0..3 {
            let (x, y) = (v[k], v[(k + 1) % 3]);
            by_edge.entry((x.min(y), x.max(y))).or_default().push(t);
        }
    }
    let mut done = vec![false; count];
    let mut cards = Vec::new();
    for seed in 0..count {
        if done[seed] {
            continue;
        }
        done[seed] = true;
        let Some(normal) = plane(seed) else { continue };
        if turn(seed).abs() <= 1e-14 {
            continue;
        }
        let seed_corner = vertex_pos(m, tri(seed)[0]);
        let offset = dot(normal, seed_corner);
        let matrix = m.matrices[tri(seed)[0] as usize];
        let wound = turn(seed) > 0.0;
        let size = {
            let [a, b, c] = tri(seed).map(|v| vertex_pos(m, v));
            dot(sub(b, a), sub(b, a)).max(dot(sub(c, a), sub(c, a))).sqrt()
        };
        let joins = |t: usize| -> bool {
            let v = tri(t);
            v.iter().all(|&x| m.matrices[x as usize] == matrix)
                && turn(t).abs() > 1e-14
                && (turn(t) > 0.0) == wound
                && plane(t).is_some_and(|n| dot(n, normal) > 1.0 - 1e-6)
                && v.iter().all(|&x| (dot(normal, vertex_pos(m, x)) - offset).abs() <= 1e-5 * size.max(1.0))
        };
        if !joins(seed) {
            continue;
        }
        let mut region = vec![seed];
        let mut k = 0;
        while k < region.len() {
            let v = tri(region[k]);
            for e in 0..3 {
                let (x, y) = (v[e], v[(e + 1) % 3]);
                for &o in &by_edge[&(x.min(y), x.max(y))] {
                    if !done[o] && joins(o) {
                        done[o] = true;
                        region.push(o);
                    }
                }
            }
            k += 1;
        }
        region.sort_unstable();
        let mut vertices: Vec<u32> = region.iter().flat_map(|&t| tri(t)).collect();
        vertices.sort_unstable();
        vertices.dedup();
        let hull = convex_hull(vertices.iter().map(|&v| uv_of(v)).collect());
        let summed: f64 = region.iter().map(|&t| turn(t).abs() * 0.5).sum();
        if hull.len() < 3 || (area(&hull).abs() - summed).abs() > 1e-9 * summed {
            continue;
        }
        let Some(corners) = hull.iter().map(|h| vertices.iter().copied().find(|&v| uv_of(v) == *h)).collect::<Option<Vec<u32>>>() else { continue };
        cards.push(Card { mesh: mesh_index, triangles: region.iter().map(|&t| t * 3).collect(), corners, vertices });
    }
    cards
}

fn sub(a: D3, b: D3) -> D3 {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}

fn dot(a: D3, b: D3) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn cross(a: D3, b: D3) -> D3 {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

/// An affine map of UV onto attributes, fitted to three corners: value(u) = v0 + (u - u0) solved.
struct Affine {
    u0: P2,
    inv: [[f64; 2]; 2],
}

impl Affine {
    fn new(uv: [P2; 3]) -> Option<Affine> {
        let (e1, e2) = ([uv[1][0] - uv[0][0], uv[1][1] - uv[0][1]], [uv[2][0] - uv[0][0], uv[2][1] - uv[0][1]]);
        let det = e1[0] * e2[1] - e1[1] * e2[0];
        if !(det.abs() > 1e-14) {
            return None;
        }
        Some(Affine { u0: uv[0], inv: [[e2[1] / det, -e2[0] / det], [-e1[1] / det, e1[0] / det]] })
    }
    /// The barycentric weights of corners 0, 1, 2 at uv.
    fn weights(&self, uv: P2) -> [f64; 3] {
        let d = [uv[0] - self.u0[0], uv[1] - self.u0[1]];
        let b1 = self.inv[0][0] * d[0] + self.inv[0][1] * d[1];
        let b2 = self.inv[1][0] * d[0] + self.inv[1][1] * d[1];
        [1.0 - b1 - b2, b1, b2]
    }
}

/// Every attribute of vertex `v` as floats, in a fixed order: position, normal, both colours' bytes, every coordinate.
fn attributes(m: &MeshStreams, v: u32) -> Vec<f64> {
    let i = v as usize;
    let mut a: Vec<f64> = Vec::with_capacity(16);
    a.extend(m.positions[i].iter().map(|&x| x as f64));
    a.extend(m.normals[i].iter().map(|&x| x as f64));
    for c in [m.colors[i], m.colors1[i]] {
        for s in (0..32).step_by(8) {
            a.push(((c >> s) & 0xFF) as f64);
        }
    }
    for k in 0..m.coordinates.len() {
        let t = m.coord(i, k);
        a.push(t[0] as f64);
        a.push(t[1] as f64);
    }
    a
}

/// The cook's trim of every card of a model and the bent normals of its clumps. `opacity[i]` is material i's class
/// (opacity_symbolic::classify_model); `records` the texture records as the model will write them. Returns each mesh's
/// bent normals (None for a mesh with no clumped card) and the counts.
pub fn trim_and_bend(ir: &ModelIr, meshes: &mut [MeshStreams], opacity: &[Option<MaterialOpacity>], records: &[Vec<u8>]) -> (Vec<Option<Vec<[f32; 3]>>>, TrimStats) {
    let mut stats = TrimStats::default();
    let mut bent: Vec<Option<Vec<[f32; 3]>>> = vec![None; meshes.len()];
    // The passing texels of every texture of the model, per material test (by its pass table).
    let mut pass_cache: HashMap<(usize, [u64; 4]), Option<TexturePass>> = HashMap::new();
    let mut polygon_cache: HashMap<(Vec<u64>, [u64; 4]), Option<Vec<P2>>> = HashMap::new();
    let mut all_cards: Vec<(Card, Vec<P2>)> = Vec::new();
    for (si, shape) in ir.shapes.iter().enumerate() {
        let Some(material) = ir.materials.get(shape.material as usize) else { continue };
        let Some(Some(o)) = opacity.get(shape.material as usize) else { continue };
        let Some(texel) = o.texel.as_ref() else { continue };
        if material.cull != 0 || o.test != AlphaTest::Cutout || texel.threshold.is_none() {
            continue;
        }
        let mut passes = [false; 256];
        for (a, p) in passes.iter_mut().enumerate() {
            *p = texel.passes(a as f32 / 255.0);
        }
        let mut key = [0u64; 4];
        for (a, &p) in passes.iter().enumerate() {
            key[a / 64] |= u64::from(p) << (a % 64);
        }
        let mut textures: Vec<TexturePass> = Vec::new();
        let mut readable = true;
        for (ti, t) in ir.textures.iter().enumerate() {
            let got = pass_cache.entry((ti, key)).or_insert_with(|| records.get(t.record).and_then(|r| texture_pass(t, r, &passes))).clone();
            match got {
                Some(p) => textures.push(p),
                None => readable = false,
            }
        }
        if !readable || textures.is_empty() {
            continue;
        }
        let refs: Vec<&TexturePass> = textures.iter().collect();
        let coord = texel.coord as usize;
        let m = &meshes[si];
        if !m.has_coord(coord) {
            continue;
        }
        let cards = find_cards(si, m, coord);
        stats.cards += cards.len() as u64;
        let refined: std::collections::HashSet<[u32; 3]> = m.refined_indices.chunks_exact(3).map(|t| [t[0], t[1], t[2]]).collect();
        for card in cards {
            // A card the refinement subdivided keeps its triangles.
            if !m.refined_indices.is_empty() && card.triangles.iter().any(|&t| !refined.contains(&[m.indices[t], m.indices[t + 1], m.indices[t + 2]])) {
                stats.skipped_refined += 1;
                continue;
            }
            let uv_of = |v: u32| -> P2 {
                let t = m.coord(v as usize, coord);
                [t[0] as f64, t[1] as f64]
            };
            // Every attribute of every vertex of the card one affine function of UV, fitted to its first three
            // corners (the hull's: never in a line).
            let uv: Vec<P2> = card.corners.iter().map(|&v| uv_of(v)).collect();
            let Some(fit) = Affine::new([uv[0], uv[1], uv[2]]) else {
                stats.skipped_not_affine += 1;
                continue;
            };
            let base: Vec<Vec<f64>> = card.corners[..3].iter().map(|&v| attributes(m, v)).collect();
            let affine = card.vertices.iter().all(|&v| {
                let got = attributes(m, v);
                let w = fit.weights(uv_of(v));
                (0..got.len()).all(|k| {
                    let want = base[0][k] * w[0] + base[1][k] * w[1] + base[2][k] * w[2];
                    let scale = base.iter().map(|a| a[k].abs()).fold(1.0, f64::max);
                    // Colours are bytes: half a step; the rest relative.
                    let tol = if (6..14).contains(&k) { 0.5 } else { 1e-4 * scale };
                    (want - got[k]).abs() <= tol
                })
            });
            if !affine {
                stats.skipped_not_affine += 1;
                continue;
            }
            let ukey: Vec<u64> = uv.iter().flat_map(|p| [p[0].to_bits(), p[1].to_bits()]).collect();
            let kept = polygon_cache.entry((ukey, key)).or_insert_with(|| kept_polygon(&uv, &refs)).clone();
            let Some(kept) = kept else {
                stats.kept_whole += 1;
                continue;
            };
            if !refs.iter().all(|t| every_passing_texel_kept(&uv, &kept, t)) {
                stats.check_failures += 1;
                continue;
            }
            all_cards.push((card, kept));
        }
    }
    // Apply the trims, mesh by mesh.
    for of_one_mesh in all_cards.chunk_by(|a, b| a.0.mesh == b.0.mesh) {
        let mesh = of_one_mesh[0].0.mesh;
        let coord = opacity[ir.shapes[mesh].material as usize].as_ref().and_then(|o| o.texel.as_ref()).map(|t| t.coord as usize).unwrap();
        apply_trims(&mut meshes[mesh], coord, of_one_mesh, &mut stats);
    }
    // Clumps: cards of one mesh whose bounds overlap (grown by 1 % of their size).
    // Every card of an eligible mesh, trimmed or not, takes part in its clump (found again on the trimmed mesh).
    for (si, shape) in ir.shapes.iter().enumerate() {
        let Some(Some(o)) = opacity.get(shape.material as usize) else { continue };
        if o.texel.is_none() || ir.materials.get(shape.material as usize).is_none_or(|m| m.cull != 0) || o.test != AlphaTest::Cutout {
            continue;
        }
        let m = &meshes[si];
        let coord = o.texel.as_ref().map_or(0, |t| t.coord as usize);
        if !m.has_coord(coord) {
            continue;
        }
        let cards = find_cards(si, m, coord);
        if cards.len() < 2 {
            continue;
        }
        let bounds: Vec<(D3, D3)> = cards
            .iter()
            .map(|c| {
                let (mut lo, mut hi) = ([f64::MAX; 3], [f64::MIN; 3]);
                for &v in &c.corners {
                    let p = vertex_pos(m, v);
                    for k in 0..3 {
                        lo[k] = lo[k].min(p[k]);
                        hi[k] = hi[k].max(p[k]);
                    }
                }
                let g = (0..3).map(|k| hi[k] - lo[k]).fold(0.0, f64::max) * 0.01;
                ([lo[0] - g, lo[1] - g, lo[2] - g], [hi[0] + g, hi[1] + g, hi[2] + g])
            })
            .collect();
        let mut parent: Vec<usize> = (0..cards.len()).collect();
        fn root(p: &mut Vec<usize>, i: usize) -> usize {
            let mut r = i;
            while p[r] != r {
                r = p[r];
            }
            let mut i = i;
            while p[i] != r {
                let n = p[i];
                p[i] = r;
                i = n;
            }
            r
        }
        let mut order: Vec<usize> = (0..cards.len()).collect();
        order.sort_by(|&a, &b| bounds[a].0[0].partial_cmp(&bounds[b].0[0]).unwrap_or(std::cmp::Ordering::Equal));
        for (oi, &a) in order.iter().enumerate() {
            for &b in &order[oi + 1..] {
                if bounds[b].0[0] > bounds[a].1[0] {
                    break;
                }
                if (0..3).all(|k| bounds[a].0[k] <= bounds[b].1[k] && bounds[b].0[k] <= bounds[a].1[k]) {
                    let (ra, rb) = (root(&mut parent, a), root(&mut parent, b));
                    if ra != rb {
                        parent[ra.max(rb)] = ra.min(rb);
                    }
                }
            }
        }
        let mut clumps: HashMap<usize, Vec<usize>> = HashMap::new();
        for i in 0..cards.len() {
            let r = root(&mut parent, i);
            clumps.entry(r).or_default().push(i);
        }
        let mut normals: Vec<[f32; 3]> = m.normals.clone();
        let mut any = false;
        let mut roots: Vec<usize> = clumps.keys().copied().collect();
        roots.sort_unstable();
        for r in roots {
            let members = &clumps[&r];
            if members.len() < 2 {
                continue;
            }
            stats.clumps += 1;
            // The clump's area centroid over its cards' triangles.
            let (mut sum, mut total) = ([0.0f64; 3], 0.0f64);
            for &c in members {
                for &t in &cards[c].triangles {
                    let (a, b, d) = (vertex_pos(m, m.indices[t]), vertex_pos(m, m.indices[t + 1]), vertex_pos(m, m.indices[t + 2]));
                    let e1 = [b[0] - a[0], b[1] - a[1], b[2] - a[2]];
                    let e2 = [d[0] - a[0], d[1] - a[1], d[2] - a[2]];
                    let cr = [e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]];
                    let ar = (cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]).sqrt() * 0.5;
                    for k in 0..3 {
                        sum[k] += ar * (a[k] + b[k] + d[k]) / 3.0;
                    }
                    total += ar;
                }
            }
            if !(total > 0.0) {
                continue;
            }
            let centre = [sum[0] / total, sum[1] / total, sum[2] / total];
            let mut vertices: Vec<u32> = Vec::new();
            for &c in members {
                for &t in &cards[c].triangles {
                    vertices.extend_from_slice(&[m.indices[t], m.indices[t + 1], m.indices[t + 2]]);
                }
            }
            vertices.sort_unstable();
            vertices.dedup();
            for v in vertices {
                if let Some(n) = bend(m.normals[v as usize], vertex_pos(m, v), centre) {
                    normals[v as usize] = n;
                    stats.bent_vertices += 1;
                    any = true;
                }
            }
        }
        if any {
            bent[si] = Some(normals);
        }
    }
    (bent, stats)
}

/// The authored normal blended halfway toward the direction from the clump's centre, renormalised; None where either
/// is undefined or they cancel.
pub fn bend(n: [f32; 3], p: D3, centre: D3) -> Option<[f32; 3]> {
    let n = [n[0] as f64, n[1] as f64, n[2] as f64];
    let ln = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt();
    let d = [p[0] - centre[0], p[1] - centre[1], p[2] - centre[2]];
    let ld = (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]).sqrt();
    if !(ln > 0.0 && ld > 0.0) {
        return None;
    }
    let s = [n[0] / ln + d[0] / ld, n[1] / ln + d[1] / ld, n[2] / ln + d[2] / ld];
    let ls = (s[0] * s[0] + s[1] * s[1] + s[2] * s[2]).sqrt();
    if !(ls > 1e-6) {
        return None;
    }
    Some([(s[0] / ls) as f32, (s[1] / ls) as f32, (s[2] / ls) as f32])
}

/// One mesh's trims: each card's triangles replaced, in the plain and refined lists alike, by a fan of new vertices.
/// The new vertices join the plain mesh's own, before the refinement's: a plain draw is handed vertex_count vertices and
/// no more (Direct3D 12 ends its stream there, and so do the tracer's skinning and structures).
fn apply_trims(m: &mut MeshStreams, opacity_coord: usize, cards: &[(Card, Vec<P2>)], stats: &mut TrimStats) {
    // Every card's triangles by their vertices, read before the first replacement moves what follows it in the list.
    let olds: Vec<Vec<[u32; 3]>> = cards.iter().map(|(card, _)| card.triangles.iter().map(|&t| [m.indices[t], m.indices[t + 1], m.indices[t + 2]]).collect()).collect();
    let first_new = m.positions.len();
    for ((card, kept), old) in cards.iter().zip(&olds) {
        let uv_of = |m: &MeshStreams, v: u32, k: usize| -> P2 {
            let t = m.coord(v as usize, k);
            [t[0] as f64, t[1] as f64]
        };
        let uv: Vec<P2> = card.corners.iter().map(|&v| uv_of(m, v, opacity_coord)).collect();
        let fit = Affine::new([uv[0], uv[1], uv[2]]).unwrap();
        let attrs: Vec<Vec<f64>> = card.corners.iter().map(|&v| attributes(m, v)).collect();
        let before = area(&uv).abs();
        stats.area_before += before;
        stats.area_after += area(kept).abs();
        stats.trimmed += 1;
        stats.triangles_before += card.triangles.len() as u64;
        stats.triangles_after += (kept.len() - 2) as u64;
        // The card's winding: its first triangle's turn in UV.
        let [a, b, c] = old[0].map(|v| uv_of(m, v, opacity_coord));
        let counter = cross2(a, b, c) > 0.0;
        let first = m.positions.len() as u32;
        let matrix = m.matrices[card.corners[0] as usize];
        for p in kept {
            let w = fit.weights(*p);
            let at = |k: usize| attrs[0][k] * w[0] + attrs[1][k] * w[1] + attrs[2][k] * w[2];
            m.positions.push([at(0) as f32, at(1) as f32, at(2) as f32]);
            let n = [at(3), at(4), at(5)];
            let l = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt();
            m.normals.push(if l > 0.0 { [(n[0] / l) as f32, (n[1] / l) as f32, (n[2] / l) as f32] } else { [0.0; 3] });
            m.tangents.push([[0.0; 3]; 2]);
            let colour = |base: usize| (0..4).map(|s| ((at(base + s) + 0.5).floor().clamp(0.0, 255.0) as u32) << (8 * s)).fold(0, |x, y| x | y);
            m.colors.push(colour(6));
            m.colors1.push(colour(10));
            for k in 0..m.coordinates.len() {
                if k == opacity_coord {
                    m.coords.push([p[0] as f32, p[1] as f32]);
                } else {
                    m.coords.push([at(14 + 2 * k) as f32, at(15 + 2 * k) as f32]);
                }
            }
            m.matrices.push(matrix);
        }
        let mut fan: Vec<u32> = Vec::new();
        for i in 1..kept.len() as u32 - 1 {
            if counter {
                fan.extend_from_slice(&[first, first + i, first + i + 1]);
            } else {
                fan.extend_from_slice(&[first, first + i + 1, first + i]);
            }
        }
        replace_triangles(&mut m.indices, old, &fan);
        if !m.refined_indices.is_empty() {
            replace_triangles(&mut m.refined_indices, old, &fan);
        }
    }
    join_plain_mesh(m, first_new);
}

/// The vertices from `first_new` on move to the end of the plain mesh's, the refinement's after them, in every stream and
/// both lists.
fn join_plain_mesh(m: &mut MeshStreams, first_new: usize) {
    let base = m.base_vertices as usize;
    let (new, refinement) = (m.positions.len() - first_new, first_new - base);
    m.positions[base..].rotate_right(new);
    m.normals[base..].rotate_right(new);
    m.tangents[base..].rotate_right(new);
    m.colors[base..].rotate_right(new);
    m.colors1[base..].rotate_right(new);
    m.matrices[base..].rotate_right(new);
    let room = m.coordinates.len();
    m.coords[base * room..].rotate_right(new * room);
    for i in m.indices.iter_mut().chain(m.refined_indices.iter_mut()) {
        let v = *i as usize;
        if v >= first_new {
            *i -= refinement as u32;
        } else if v >= base {
            *i += new as u32;
        }
    }
    m.base_vertices += new as u32;
}

/// `list`'s triangles equal (in order) to `old` removed, `new` put where the first of them was.
fn replace_triangles(list: &mut Vec<u32>, old: &[[u32; 3]], new: &[u32]) {
    let mut out: Vec<u32> = Vec::with_capacity(list.len() + new.len());
    let mut placed = false;
    for t in list.chunks_exact(3) {
        if old.iter().any(|o| o == t) {
            if !placed {
                out.extend_from_slice(new);
                placed = true;
            }
        } else {
            out.extend_from_slice(t);
        }
    }
    *list = out;
}

/// Whether point `uv` of a level-`level` texture could be reached by a sample that takes a passing texel: the check the
/// tests run densely against a trim (every passing texel's grown square inside the kept polygon).
pub fn every_passing_texel_kept(card: &[P2], kept: &[P2], t: &TexturePass) -> bool {
    let (mut lo, mut hi) = ([f64::MAX; 2], [f64::MIN; 2]);
    for p in card {
        for k in 0..2 {
            lo[k] = lo[k].min(p[k]);
            hi[k] = hi[k].max(p[k]);
        }
    }
    for level in &t.levels {
        let (w, h) = (level.width as f64, level.height as f64);
        let g = t.grow;
        for y in ((lo[1] * h) - g - 1.0).floor() as i64..=((hi[1] * h) + g + 1.0).ceil() as i64 {
            for x in ((lo[0] * w) - g - 1.0).floor() as i64..=((hi[0] * w) + g + 1.0).ceil() as i64 {
                if !level.pass[wrap(y, level.height, t.wrap_t) as usize * level.width as usize + wrap(x, level.width, t.wrap_s) as usize] {
                    continue;
                }
                let square = [[(x as f64 - g) / w, (y as f64 - g) / h], [(x as f64 + 1.0 + g) / w, (y as f64 - g) / h], [(x as f64 + 1.0 + g) / w, (y as f64 + 1.0 + g) / h], [(x as f64 - g) / w, (y as f64 + 1.0 + g) / h]];
                for p in clip_convex(&square, card) {
                    if !inside(kept, p, 1e-9) {
                        return false;
                    }
                }
            }
        }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    fn disc_texture(size: u32, levels: u32, grow: f64) -> TexturePass {
        // An opaque disc of radius 0.2 at (0.3, 0.6) on a transparent field, its levels by box filter of coverage.
        let mut out = Vec::new();
        for l in 0..levels {
            let (w, h) = (size >> l, size >> l);
            let mut pass = vec![false; (w * h) as usize];
            for y in 0..h {
                for x in 0..w {
                    let (u, v) = ((x as f64 + 0.5) / w as f64, (y as f64 + 0.5) / h as f64);
                    // A coarser level's texel passes where its footprint meets the disc (as coverage mips keep it).
                    let reach = 0.5 / w as f64 * std::f64::consts::SQRT_2;
                    pass[(y * w + x) as usize] = ((u - 0.3).powi(2) + (v - 0.6).powi(2)).sqrt() <= 0.2 + if l > 0 { reach } else { 0.0 };
                }
            }
            out.push(LevelPass { width: w, height: h, pass });
        }
        TexturePass { levels: out, wrap_s: 1, wrap_t: 1, grow }
    }

    #[test]
    fn a_trim_keeps_every_passing_texel_at_every_level_and_has_at_most_eight_sides() {
        // A coarsest level that passes keeps everything.
        let full = disc_texture(64, 7, 0.5);
        assert!(kept_polygon(&[[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]], &[&full]).is_none());
        let card = vec![[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]];
        for grow in [0.0, 0.5, 8.5] {
            // Three levels (64, 32, 16): a 1x1 level whose texel passes would keep the whole card, rightly.
            let t = disc_texture(64, 3, grow);
            let kept = kept_polygon(&card, &[&t]);
            if grow == 8.5 {
                // Coarse levels grown by eight texels cover the card: nothing is trimmed.
                assert!(kept.is_none(), "an anisotropic footprint keeps the whole card");
                continue;
            }
            let kept = kept.expect("the disc's card trims");
            assert!(kept.len() <= MOST_SIDES && kept.len() >= 3, "{} sides", kept.len());
            assert!(area(&kept) > 0.0, "counter-clockwise");
            assert!(area(&kept) < 0.95, "{}", area(&kept));
            assert!(every_passing_texel_kept(&card, &kept, &t), "grow {grow}: a passing texel clipped");
            assert!(kept.iter().all(|&p| inside(&card, p, 1e-9)), "inside the card");
        }
    }

    /// The planted fault: a trim polygon pulled in by a texel's width clips passing texels, and the check sees it.
    #[test]
    fn a_trim_pulled_in_is_refused_by_the_check() {
        let card = vec![[0.0, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]];
        let t = disc_texture(64, 3, 0.5);
        let kept = kept_polygon(&card, &[&t]).unwrap();
        let c = kept.iter().fold([0.0, 0.0], |s, p| [s[0] + p[0] / kept.len() as f64, s[1] + p[1] / kept.len() as f64]);
        let shrunk: Vec<P2> = kept.iter().map(|p| [c[0] + (p[0] - c[0]) * 0.97, c[1] + (p[1] - c[1]) * 0.97]).collect();
        assert!(!every_passing_texel_kept(&card, &shrunk, &t));
    }

    #[test]
    fn wrap_modes_follow_the_sampler() {
        assert_eq!((wrap(-1, 4, 1), wrap(4, 4, 1)), (3, 0), "repeat");
        assert_eq!((wrap(-1, 4, 2), wrap(4, 4, 2), wrap(7, 4, 2), wrap(8, 4, 2)), (0, 3, 0, 0), "mirror");
        assert_eq!((wrap(-5, 4, 0), wrap(9, 4, 0)), (0, 3), "clamp");
    }

    #[test]
    fn bent_normals_lean_halfway_out_of_the_clump() {
        let n = bend([0.0, 0.0, 1.0], [1.0, 0.0, 0.0], [0.0, 0.0, 0.0]).unwrap();
        let s = std::f32::consts::FRAC_1_SQRT_2;
        assert!((n[0] - s).abs() < 1e-6 && n[1].abs() < 1e-6 && (n[2] - s).abs() < 1e-6, "{n:?}");
        assert!(bend([1.0, 0.0, 0.0], [-1.0, 0.0, 0.0], [0.0, 0.0, 0.0]).is_none(), "opposed: left as authored");
    }

    #[test]
    fn a_quad_card_is_found_trimmed_and_drawn_as_a_fan_in_both_lists() {
        // A unit quad card of one mesh, UV over the whole texture; a second triangle elsewhere is no card.
        let mut m = MeshStreams { coordinates: vec![true], ..Default::default() };
        let corners = [([0.0f32, 0.0, 0.0], [0.0f32, 0.0]), ([10.0, 0.0, 0.0], [1.0, 0.0]), ([10.0, 10.0, 0.0], [1.0, 1.0]), ([0.0, 10.0, 0.0], [0.0, 1.0])];
        for (p, uv) in corners {
            m.positions.push(p);
            m.normals.push([0.0, 0.0, 1.0]);
            m.tangents.push([[0.0; 3]; 2]);
            m.colors.push(0xFFFF_FFFF);
            m.colors1.push(0);
            m.coords.push(uv);
            m.matrices.push(0);
        }
        m.indices = vec![0, 1, 2, 0, 2, 3];
        let cards = find_cards(0, &m, 0);
        assert_eq!(cards.len(), 1);
        assert_eq!(cards[0].corners.len(), 4);
        let mut list = m.indices.clone();
        replace_triangles(&mut list, &[[0, 1, 2], [0, 2, 3]], &[9, 9, 9]);
        assert_eq!(list, vec![9, 9, 9]);
    }

    /// Two quad cards of one mesh, then a vertex the refinement added: both cards are trimmed to their own five-sided
    /// fans, every corner of the plain list is one of the plain mesh's own vertices (a Direct3D 12 draw of it is handed
    /// no other), and the refinement's vertex is still where it was.
    #[test]
    fn two_trimmed_cards_keep_their_own_fans_within_the_plain_mesh() {
        let mut m = MeshStreams { coordinates: vec![true], ..Default::default() };
        let put = |m: &mut MeshStreams, p: [f32; 3], uv: [f32; 2]| {
            m.positions.push(p);
            m.normals.push([0.0, 0.0, 1.0]);
            m.tangents.push([[0.0; 3]; 2]);
            m.colors.push(0xFFFF_FFFF);
            m.colors1.push(0);
            m.coords.push(uv);
            m.matrices.push(0);
        };
        for x in [0.0f32, 20.0] {
            for (dx, dy) in [(0.0f32, 0.0f32), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)] {
                put(&mut m, [x + 10.0 * dx, 10.0 * dy, 0.0], [dx, dy]);
            }
        }
        m.indices = vec![0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7];
        m.base_vertices = 8;
        // What the refinement would add: a vertex past the plain mesh's and a refined triangle that names it.
        put(&mut m, [5.0, -3.0, 1.0], [0.5, 0.0]);
        m.refined_indices = [m.indices.clone(), vec![0, 8, 1]].concat();
        let cards = find_cards(0, &m, 0);
        assert_eq!(cards.len(), 2);
        let kept: Vec<P2> = vec![[0.1, 0.1], [0.9, 0.1], [0.9, 0.6], [0.5, 0.9], [0.1, 0.6]];
        let trims: Vec<(Card, Vec<P2>)> = cards.into_iter().map(|c| (c, kept.clone())).collect();
        apply_trims(&mut m, 0, &trims, &mut TrimStats::default());
        assert_eq!(m.positions.len(), 8 + 1 + 10);
        let past: Vec<u32> = m.indices.iter().copied().filter(|&i| i >= m.base_vertices).collect();
        assert!(past.is_empty(), "plain corners past the plain mesh's {} vertices: {past:?}", m.base_vertices);
        // Three triangles a card, each wholly of its own card's five new corners.
        let xs: Vec<(f32, f32)> = m.indices.chunks_exact(3).map(|t| {
            let x = [t[0], t[1], t[2]].map(|i| m.positions[i as usize][0]);
            (x.iter().copied().fold(f32::MAX, f32::min), x.iter().copied().fold(f32::MIN, f32::max))
        }).collect();
        assert_eq!(m.indices.len(), 6 * 3, "triangles at x {xs:?}");
        assert_eq!((xs.iter().filter(|x| x.0 >= 1.0 && x.1 <= 9.0).count(), xs.iter().filter(|x| x.0 >= 21.0 && x.1 <= 29.0).count()), (3, 3), "{xs:?}");
        // The refined list: the same six, then the refinement's triangle with its own vertex.
        assert_eq!(m.refined_indices.len(), 7 * 3);
        assert_eq!(m.refined_indices[..18], m.indices[..]);
        let added = m.refined_indices[18..].iter().map(|&i| m.positions[i as usize]).nth(1).unwrap();
        assert_eq!(added, [5.0, -3.0, 1.0]);
        assert_eq!(m.coords.len(), m.positions.len());
        assert_eq!(m.matrices.len(), m.positions.len());
    }

    /// A card subdivided into a 2x2 grid (8 triangles, an interior vertex) is one card of four corners; a bent one
    /// (its middle vertex lifted off the plane) is none.
    #[test]
    fn a_subdivided_card_is_one_card_and_a_bent_one_is_none() {
        let build = |lift: f32| {
            let mut m = MeshStreams { coordinates: vec![true], ..Default::default() };
            for y in 0..3 {
                for x in 0..3 {
                    let z = if (x, y) == (1, 1) { lift } else { 0.0 };
                    m.positions.push([x as f32 * 5.0, y as f32 * 5.0, z]);
                    m.normals.push([0.0, 0.0, 1.0]);
                    m.tangents.push([[0.0; 3]; 2]);
                    m.colors.push(0xFFFF_FFFF);
                    m.colors1.push(0);
                    m.coords.push([x as f32 / 2.0, y as f32 / 2.0]);
                    m.matrices.push(0);
                }
            }
            for y in 0..2u32 {
                for x in 0..2u32 {
                    let a = y * 3 + x;
                    m.indices.extend_from_slice(&[a, a + 1, a + 4, a, a + 4, a + 3]);
                }
            }
            m
        };
        let flat = build(0.0);
        let cards = find_cards(0, &flat, 0);
        assert_eq!(cards.len(), 1);
        assert_eq!((cards[0].corners.len(), cards[0].triangles.len(), cards[0].vertices.len()), (4, 8, 9));
        assert!(find_cards(0, &build(1.0), 0).iter().all(|c| c.triangles.len() < 8), "a bent grid is not one card");
    }
}
