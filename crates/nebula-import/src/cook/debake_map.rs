//! De-baking a map's light (RT-ZERO-CIRCLE-SPEC 3.5, the second half of "vertex-coloured or unwrapped-map surfaces").
//!
//! Some of the game's surfaces carry their light in a map and not in a vertex colour: a planet's own texture, unwrapped
//! over the mesh (one tile), painted with a bright top and a dark underside. Its brightness at the vertices is read
//! from a coarse copy of the map and goes through the same frequency split as a vertex colour (debake.rs): the gain
//! it comes to is written in the same RTGN section, and the tracer multiplies the albedo by it whatever its source;
//! for a map-lit material the albedo it multiplies is the map's.
//!
//! A mesh takes it only when all of these hold; any other is left as painted (a gain of 1):
//! - the material's colour is the map's alone: no colour channel lit, opaque (an added, emitting one is a blend), its
//!   vertex colour unread, and a stage with a map and a coordinate (`debakes_map`). A material whose vertex colour holds painted
//!   light (`debake::debakes`) takes the vertex path only: the vertex colour is the light painted for the mesh and
//!   the map is the surface's own art, so the map is not judged as light on top of it;
//! - the map is one tile of the mesh's own coordinate (MAP_LIGHT_TILE a side): an unwrapped map can be painted for
//!   the mesh, a tiled one is a pattern;
//! - its brightness follows the facing (MAP_LIGHT_FIT, MAP_LIGHT_LEAST): light painted for a mesh lies by what the
//!   surface faces, art does not.

use super::debake::{self, luma, solve4, srgb_to_linear};
use super::hit_record;
use super::limits::NONE;
use super::model_ir::{MaterialIr, ModelIr};
use super::model_write::MeshStreams;
use super::art_split::{self, Atom, Fetch, Inputs, Row, Split};
use super::texture;
use std::collections::{BTreeMap, BTreeSet};

/// How far a map's coordinate may run over its mesh and still be one tile (an unwrapped map: its brightness can be
/// light painted for that mesh; a tiled one's is its pattern).
const MAP_LIGHT_TILE: f64 = 1.05;
/// The share of the variance of a map's brightness (against its mean) that an ambient and one directional light over
/// the vertex normals must explain for the map to follow the facing.
const MAP_LIGHT_FIT: f64 = 0.6;
/// The least directional part of a map's light, against its mean (1): under it the map lies even to the facing.
const MAP_LIGHT_LEAST: f64 = 0.05;
/// The most texels a side of the coarse copy of a map: its broad shading, not its detail.
const COARSE_SIDE: usize = 16;
/// The least mean luminance (linear) of a map at the vertices: a map black all over has no light to take out.
const MAP_LEAST_MEAN: f64 = 1e-3;
/// The fewest vertices a mesh must have for its map's light to be fitted.
const FIT_LEAST: usize = 16;

/// Whether a material's meshes may hold painted light in their first map alone: no colour channel's rgb lit, opaque
/// (what is added to the picture behind it is a glow, and a glow's colour is its light), its vertex colour unread (and
/// not one that is painted light, which takes the vertex path alone), and a stage with a map and a coordinate. Which of
/// its meshes do is `map_colours`'s.
pub fn debakes_map(m: &MaterialIr) -> bool {
    if debake::debakes(m) {
        return false;
    }
    let rgb_lit = (0..(m.channel_count as usize).min(2)).any(|ch| m.channels[2 * ch].enable != 0 && m.channels[2 * ch].light_mask != 0);
    let r = hit_record::read(m);
    !rgb_lit
        && r.signals.blend == 0
        && !r.signals.vertex_colour
        && m.stages.iter().any(|s| s.map != 0xFF && s.coord != 0xFF)
}

/// A mesh's first map at its vertices (linear colour) where it holds light: the map one tile of the mesh's coordinate
/// and its brightness following the facing. None otherwise (a tiled map, one that does not follow the facing, or
/// none readable: see `map_at_vertices`).
pub fn map_colours(ir: &ModelIr, material: usize, s: &MeshStreams) -> Option<Vec<[f64; 3]>> {
    let colours = map_at_vertices(ir, material, s)?;
    let m = ir.materials.get(material)?;
    let stage = m.stages.iter().find(|stage| stage.map != 0xFF && stage.coord != 0xFF)?;
    let k = usize::from(m.coords.get(usize::from(stage.coord))?.source.checked_sub(4)?);
    let (mut low, mut high) = ([f64::MAX; 2], [f64::MIN; 2]);
    for i in 0..s.positions.len() {
        let uv = s.coord(i, k);
        for a in 0..2 {
            low[a] = low[a].min(f64::from(uv[a]));
            high[a] = high[a].max(f64::from(uv[a]));
        }
    }
    if (0..2).any(|a| !(high[a] - low[a] <= MAP_LIGHT_TILE)) {
        return None;
    }
    let light: Vec<f64> = colours.iter().map(|&c| luma(c)).collect();
    let mean = light.iter().sum::<f64>() / light.len() as f64;
    let ratios: Vec<f64> = light.iter().map(|&l| l / mean).collect();
    map_follows_facing(s, &ratios).then_some(colours)
}

/// Whether the brightness of a map (`ratios`, against its mean 1) follows the facing: an ambient and one directional
/// light fitted over the vertex normals (least squares) explain MAP_LIGHT_FIT of its variance, and the directional
/// part is at least MAP_LIGHT_LEAST.
fn map_follows_facing(s: &MeshStreams, ratios: &[f64]) -> bool {
    if s.normals.len() != ratios.len() {
        return false;
    }
    let (mut a, mut b) = ([[0.0f64; 4]; 4], [0.0f64; 4]);
    let mut rows = Vec::with_capacity(ratios.len());
    for (n, &y) in s.normals.iter().zip(ratios) {
        let n = n.map(f64::from);
        let length = (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]).sqrt();
        if length <= 1e-6 {
            continue;
        }
        let x = [1.0, n[0] / length, n[1] / length, n[2] / length];
        for i in 0..4 {
            for j in 0..4 {
                a[i][j] += x[i] * x[j];
            }
            b[i] += x[i] * y;
        }
        rows.push((x, y));
    }
    if rows.len() < FIT_LEAST {
        return false;
    }
    let Some(fit) = solve4(a, b) else { return false };
    let mean = rows.iter().map(|r| r.1).sum::<f64>() / rows.len() as f64;
    let (mut total, mut left) = (0.0f64, 0.0f64);
    for (x, y) in &rows {
        total += (y - mean).powi(2);
        left += (y - (0..4).map(|k| fit[k] * x[k]).sum::<f64>()).powi(2);
    }
    let directional = (fit[1] * fit[1] + fit[2] * fit[2] + fit[3] * fit[3]).sqrt();
    total > 1e-9 && 1.0 - left / total >= MAP_LIGHT_FIT && directional >= MAP_LIGHT_LEAST
}

/// The first map's colour (linear light) at each vertex of a mesh, read from a coarse copy of the map (at most
/// COARSE_SIDE texels a side, box-filtered by alpha where alpha is coverage), where the material's first stage with a
/// map takes one of the mesh's own coordinates through no matrix. None where there is no such map (a generated or
/// moving coordinate, no texels) or the map is black all over the mesh.
fn map_at_vertices(ir: &ModelIr, material: usize, s: &MeshStreams) -> Option<Vec<[f64; 3]>> {
    let m = ir.materials.get(material)?;
    let stage = m.stages.iter().find(|stage| stage.map != 0xFF && stage.coord != 0xFF)?;
    let coord = m.coords.get(usize::from(stage.coord))?;
    // A plain coordinate of the mesh (sources 4 to 11: coordinates 0 to 7) through no matrix, of the plain kinds (0
    // and 1: 3x4 and 2x4; a bump kind's light-offset coordinate or kind 10 is not the surface's own uv).
    if coord.matrix != NONE || !(4..=11).contains(&coord.source) || coord.kind > 1 {
        return None;
    }
    let k = usize::from(coord.source - 4);
    if !s.has_coord(k) || s.coords.len() != s.positions.len() * s.coordinates.len() || s.positions.is_empty() {
        return None;
    }
    let texture = ir.textures.get(*m.textures.get(usize::from(stage.map))? as usize)?;
    let record = ir.records.get(texture.record)?;
    let (width, height, texels) = texture::record_level0(record)?;
    let (width, height) = (width as usize, height as usize);
    if width == 0 || height == 0 || texels.len() < width * height {
        return None;
    }
    // An intensity layout's alpha is its intensity, not a coverage: every texel counts in full.
    let alpha_counts = record.get(28) != Some(&texture::LAYOUT_L8);
    let (across, down) = (width.min(COARSE_SIDE), height.min(COARSE_SIDE));
    let mut cells = vec![[0.0f64; 4]; across * down]; // a cell's colour times alpha, and its alpha
    for y in 0..height {
        for x in 0..width {
            let t = texels[y * width + x];
            let alpha = if alpha_counts { f64::from(t[3]) / 255.0 } else { 1.0 };
            let cell = &mut cells[(y * down / height) * across + x * across / width];
            for c in 0..3 {
                cell[c] += srgb_to_linear(f64::from(t[c]) / 255.0) * alpha;
            }
            cell[3] += alpha;
        }
    }
    let covered: f64 = cells.iter().map(|c| c[3]).sum();
    if covered <= 0.0 {
        return None;
    }
    let all = [0, 1, 2].map(|c| cells.iter().map(|cell| cell[c]).sum::<f64>() / covered);
    let grid: Vec<[f64; 3]> = cells.iter().map(|c| if c[3] > 1e-6 { [c[0] / c[3], c[1] / c[3], c[2] / c[3]] } else { all }).collect();
    // Where a coordinate falls among `n` cells by the map's wrap (0 clamp, 1 repeat, 2 mirror): two cells and the share
    // of the second.
    let place = |u: f64, mode: u8, n: usize| -> (usize, usize, f64) {
        let u = match mode {
            1 => u - u.floor(),
            2 => {
                let f = u - 2.0 * (u * 0.5).floor();
                if f > 1.0 {
                    2.0 - f
                } else {
                    f
                }
            }
            _ => u.clamp(0.0, 1.0),
        };
        let at = u * n as f64 - 0.5;
        let low = at.floor();
        let cell = |i: i64| -> usize {
            if mode == 1 {
                i.rem_euclid(n as i64) as usize
            } else {
                i.clamp(0, n as i64 - 1) as usize
            }
        };
        (cell(low as i64), cell(low as i64 + 1), at - low)
    };
    let seen: Vec<[f64; 3]> = (0..s.positions.len())
        .map(|i| {
            let uv = s.coord(i, k);
            let (u, v) = (f64::from(uv[0]), f64::from(uv[1]));
            if !u.is_finite() || !v.is_finite() || u.abs() > 1e6 || v.abs() > 1e6 {
                return all;
            }
            let (x0, x1, px) = place(u, texture.wrap_s, across);
            let (y0, y1, py) = place(v, texture.wrap_t, down);
            [0, 1, 2].map(|c| {
                let top = grid[y0 * across + x0][c] * (1.0 - px) + grid[y0 * across + x1][c] * px;
                let bottom = grid[y1 * across + x0][c] * (1.0 - px) + grid[y1 * across + x1][c] * px;
                top * (1.0 - py) + bottom * py
            })
        })
        .collect();
    let mean = seen.iter().map(|&c| luma(c)).sum::<f64>() / seen.len() as f64;
    (mean > MAP_LEAST_MEAN).then_some(seen)
}

// ---- A map's own light, taken out of its texels --------------------------------------------------------------------
//
// The other half of debake.rs's whole split: a surface the game draws with no light holds it in its map. The mesh's
// bind normals are laid into the map through its unwrapping; where the islands of the map each face one way, the same
// fit that cleans a vertex colour cleans the texels, and what comes out is an albedo map, not a gain: filters, mips and
// a texture pack read one clean picture. A map whose texels lie on faces that look different ways is a pattern, and
// its light cannot have been painted for one of them: it is left as it is.

/// The least a texel's normals agree for its light to be one thing (the length of their mean).
const FACES_ONE_WAY: f64 = 0.85;
/// The least share of the map's drawn area that such texels must hold.
const UNWRAPPED: f64 = 0.6;
/// The least of the map's light that the facing must explain before any is taken out (the correlation, not its square):
/// under it the art varies for its own reasons.
const MAP_FOLLOWS: f64 = 0.3;

/// A mesh that draws a map: its bind pose, its own coordinate and each vertex's openness (Occluders::open).
pub struct MapUse<'a> {
    pub posed: &'a debake::Posed,
    pub uv: Vec<[f64; 2]>,
    pub open: &'a [f64],
}

/// What came of a map.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum MapState {
    /// A pattern over faces that look many ways: no light of one sun can be in it.
    Pattern,
    /// Unwrapped, and its brightness does not follow the facing: art alone.
    Art,
    /// Light taken out, and what is left follows the facing no more.
    Clean,
    /// Light taken out; the tints themselves lie by side.
    TintBySide,
    /// Something still follows the facing.
    Left,
}

pub struct MapCleaned {
    pub state: MapState,
    /// The albedo map (sRGB, alpha as it was); empty where nothing was taken out.
    pub texels: Vec<[u8; 4]>,
    pub before: f64,
    pub after: f64,
    /// The share of the drawn area whose texels face one way.
    pub unwrapped: f64,
}

/// The coordinate number a material's stage reads a map through where it is the mesh's own, unmoved: sources 4 to 11
/// of the plain kinds, through no matrix.
pub fn plain_coordinate(m: &MaterialIr, coord: u8) -> Option<usize> {
    let c = m.coords.get(usize::from(coord))?;
    (c.matrix == NONE && (4..=11).contains(&c.source) && c.kind <= 1).then(|| usize::from(c.source - 4))
}

fn to_srgb_byte(v: f64) -> u8 {
    let v = v.clamp(0.0, 1.0);
    let s = if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 };
    (s * 255.0).round() as u8
}

/// A map's painted light taken out of its texels. `wrap` as TextureIr's (0 clamp, 1 repeat, 2 mirror). `range`: the
/// albedo its substance keeps.
pub fn unpaint_map(width: usize, height: usize, texels: &[[u8; 4]], wrap: [u8; 2], uses: &[MapUse], range: [f64; 2]) -> MapCleaned {
    let count = width * height;
    let mut out = MapCleaned { state: MapState::Pattern, texels: Vec::new(), before: 0.0, after: 0.0, unwrapped: 0.0 };
    if count == 0 || texels.len() < count {
        return out;
    }
    // Each texel's normals, openness, height and area, gathered from every triangle that draws it.
    #[derive(Clone, Copy, Default)]
    struct Cell {
        normal: [f64; 3],
        open: f64,
        height: f64,
        area: f64,
    }
    let mut cells = vec![Cell::default(); count];
    let place = |i: i64, n: usize, mode: u8| -> usize {
        let n = n as i64;
        (match mode {
            1 => i.rem_euclid(n),
            2 => {
                let k = i.rem_euclid(2 * n);
                if k < n { k } else { 2 * n - 1 - k }
            }
            _ => i.clamp(0, n - 1),
        }) as usize
    };
    for mesh in uses {
        let (bottom, top) = mesh.posed.positions.iter().fold((f64::MAX, f64::MIN), |(l, h), p| (l.min(p[1]), h.max(p[1])));
        let rise = (top - bottom).max(1e-9);
        for t in mesh.posed.indices.chunks_exact(3) {
            let v = [0, 1, 2].map(|k: usize| t[k] as usize);
            let uv = v.map(|v| [mesh.uv[v][0] * width as f64, mesh.uv[v][1] * height as f64]);
            if uv.iter().flatten().any(|x| !x.is_finite() || x.abs() > 1e6) {
                continue;
            }
            let p = v.map(|v| mesh.posed.positions[v]);
            let side = |a: usize| [0, 1, 2].map(|k: usize| p[a][k] - p[0][k]);
            let face = debake::cross(side(1), side(2));
            let area = debake::dot(face, face).sqrt() / 2.0;
            if area <= 0.0 {
                continue;
            }
            let mut put = |x: i64, y: i64, at: [f64; 3], share: f64| {
                let cell = &mut cells[place(y, height, wrap[1]) * width + place(x, width, wrap[0])];
                let w = area * share;
                for k in 0..3 {
                    cell.normal[k] += w * (0..3).map(|c| at[c] * mesh.posed.normals[v[c]][k]).sum::<f64>();
                }
                cell.open += w * (0..3).map(|c| at[c] * mesh.open[v[c]]).sum::<f64>();
                cell.height += w * (0..3).map(|c| at[c] * ((p[c][1] - bottom) / rise - 0.5)).sum::<f64>();
                cell.area += w;
            };
            let (x0, x1) = uv.iter().fold((f64::MAX, f64::MIN), |(l, h), q| (l.min(q[0]), h.max(q[0])));
            let (y0, y1) = uv.iter().fold((f64::MAX, f64::MIN), |(l, h), q| (l.min(q[1]), h.max(q[1])));
            let whole = (uv[1][0] - uv[0][0]) * (uv[2][1] - uv[0][1]) - (uv[2][0] - uv[0][0]) * (uv[1][1] - uv[0][1]);
            // A triangle over more texels than the map has many times over is a tiled pattern: a grid of points of it.
            let boxed = ((x1 - x0).ceil() + 1.0) * ((y1 - y0).ceil() + 1.0);
            let mut inside: Vec<(i64, i64, [f64; 3])> = Vec::new();
            if whole.abs() > 1e-9 && boxed <= 4.0 * count as f64 + 64.0 {
                for y in (y0 - 0.5).floor() as i64..=(y1 + 0.5).ceil() as i64 {
                    for x in (x0 - 0.5).floor() as i64..=(x1 + 0.5).ceil() as i64 {
                        let q = [x as f64 + 0.5, y as f64 + 0.5];
                        let edge = |a: [f64; 2], b: [f64; 2]| ((a[0] - q[0]) * (b[1] - q[1]) - (b[0] - q[0]) * (a[1] - q[1])) / whole;
                        let at = [edge(uv[1], uv[2]), edge(uv[2], uv[0]), edge(uv[0], uv[1])];
                        if at.iter().all(|&b| b >= -1e-9) {
                            inside.push((x, y, at));
                        }
                    }
                }
            }
            if inside.is_empty() {
                // Too small to hold a texel's middle, or too large to walk: its own middle points.
                const POINTS: usize = 8;
                for i in 0..POINTS {
                    for j in 0..POINTS - i {
                        let (a, b) = ((i as f64 + 1.0 / 3.0) / POINTS as f64, (j as f64 + 1.0 / 3.0) / POINTS as f64);
                        let at = [1.0 - a - b, a, b];
                        let q = [0, 1].map(|k: usize| at[0] * uv[0][k] + at[1] * uv[1][k] + at[2] * uv[2][k]);
                        inside.push((q[0].floor() as i64, q[1].floor() as i64, at));
                    }
                }
            }
            let share = 1.0 / inside.len() as f64;
            for (x, y, at) in inside {
                put(x, y, at, share);
            }
        }
    }
    let total: f64 = cells.iter().map(|c| c.area).sum();
    if total <= 0.0 {
        return out;
    }
    // The texels whose light is one thing: their faces look one way, and the map shows there.
    let mut at: Vec<usize> = Vec::new();
    let mut one_way = 0.0;
    for (i, c) in cells.iter().enumerate() {
        if c.area > 0.0 && debake::dot(c.normal, c.normal).sqrt() >= FACES_ONE_WAY * c.area {
            one_way += c.area;
            if texels[i][3] > 8 {
                at.push(i);
            }
        }
    }
    out.unwrapped = one_way / total;
    if out.unwrapped < UNWRAPPED || at.len() < FIT_LEAST {
        return out;
    }
    let normals: Vec<[f64; 3]> = at.iter().map(|&i| debake::unit(cells[i].normal)).collect();
    let of = |f: &dyn Fn(&Cell) -> f64| -> Vec<f64> { at.iter().map(|&i| f(&cells[i]) / cells[i].area).collect() };
    let (open, rise) = (of(&|c| c.open), of(&|c| c.height));
    let area: f64 = at.iter().map(|&i| cells[i].area).sum();
    let weight: Vec<f64> = at.iter().map(|&i| cells[i].area / area).collect();
    let paint: Vec<[f64; 3]> =
        at.iter().map(|&i| [0, 1, 2].map(|c: usize| srgb_to_linear(f64::from(texels[i][c]) / 255.0))).collect();
    let (mut found, painted) =
        debake::light_in(&debake::Samples { paint: &paint, normals: &normals, height: &rise, open: &open, weight: &weight, places: at.len(), flat: false });
    (out.before, out.after) = (found.before, found.after);
    if found.before < MAP_FOLLOWS {
        out.state = MapState::Art;
        out.after = found.before;
        return out;
    }
    out.state = match found.state {
        debake::Cleaned::Even | debake::Cleaned::Clean => MapState::Clean,
        debake::Cleaned::TintBySide => MapState::TintBySide,
        debake::Cleaned::Flat | debake::Cleaned::Left => MapState::Left,
    };
    let light: Vec<f64> = paint.iter().map(|&c| luma(c)).collect();
    let mean: f64 = light.iter().zip(&weight).map(|(l, w)| l * w).sum();
    debake::level(&mut found, mean, range, &light, &weight, &painted);
    // The gain of every texel: where nothing was fitted, that of the nearest texels that were, grown ring by ring, so a
    // filter's reach over an island's edge reads the island's own.
    let mut gain: Vec<Option<f64>> = vec![None; count];
    for (&i, &g) in at.iter().zip(&found.stops) {
        gain[i] = Some(g);
    }
    let mut front: Vec<usize> = at;
    while !front.is_empty() {
        let mut next: BTreeMap<usize, (f64, f64)> = BTreeMap::new();
        for &i in &front {
            let Some(g) = gain[i] else { continue };
            let (x, y) = ((i % width) as i64, (i / width) as i64);
            for (dx, dy) in [(-1, 0), (1, 0), (0, -1), (0, 1)] {
                let k = place(y + dy, height, wrap[1]) * width + place(x + dx, width, wrap[0]);
                if gain[k].is_none() {
                    let sum = next.entry(k).or_default();
                    *sum = (sum.0 + g, sum.1 + 1.0);
                }
            }
        }
        front = next.keys().copied().collect();
        for (k, (g, n)) in next {
            gain[k] = Some(g / n);
        }
    }
    out.texels = texels[..count]
        .iter()
        .zip(&gain)
        .map(|(t, g)| {
            let lift = 2f64.powf(g.unwrap_or(0.0));
            let c = [0, 1, 2].map(|c: usize| srgb_to_linear(f64::from(t[c]) / 255.0) * lift);
            // A channel past white would turn the hue: the colour is scaled, not cut.
            let over = c[0].max(c[1]).max(c[2]).max(1.0);
            let c = c.map(|v| to_srgb_byte(v / over));
            [c[0], c[1], c[2], t[3]]
        })
        .collect();
    out
}

// ---- A model, cleaned whole ----
//
// Every model goes the same way, jointed or not: its stages are split (art_split.rs), its meshes posed at rest, its
// vertex paint or its unwrapped map cleaned, and each material measured as it is drawn. Nothing here asks what the
// model is called or whether it moves: the light was painted for the rest pose and is taken out in the rest pose.

/// A texture's level 0.
pub struct Picture {
    pub width: usize,
    pub height: usize,
    pub texels: Vec<[u8; 4]>,
    /// Its mean (0 to 1, as stored).
    pub mean: [f64; 4],
    /// What it holds: its size and texels, whatever file or name it came from.
    pub hash: u64,
}

impl Picture {
    pub fn new(width: usize, height: usize, texels: Vec<[u8; 4]>) -> Picture {
        let mut sum = [0.0f64; 4];
        let mut bytes = Vec::with_capacity(8 + texels.len() * 4);
        bytes.extend((width as u32).to_le_bytes());
        bytes.extend((height as u32).to_le_bytes());
        for t in &texels {
            bytes.extend(t);
            for (s, &v) in sum.iter_mut().zip(t) {
                *s += f64::from(v) / 255.0;
            }
        }
        let n = texels.len().max(1) as f64;
        Picture { width, height, mean: sum.map(|s| s / n), hash: texture::xxh64(&bytes), texels }
    }
    /// The texel at a coordinate, wrapped as the texture is (0 clamp, 1 repeat, 2 mirror).
    pub fn at(&self, uv: [f64; 2], wrap: [u8; 2]) -> [f64; 4] {
        let place = |v: f64, n: usize, mode: u8| -> usize {
            let i = (v * n as f64).floor().clamp(-1e9, 1e9) as i64;
            let n = n as i64;
            (match mode {
                1 => i.rem_euclid(n),
                2 => {
                    let k = i.rem_euclid(2 * n);
                    if k < n { k } else { 2 * n - 1 - k }
                }
                _ => i.clamp(0, n - 1),
            }) as usize
        };
        match self.texels.get(place(uv[1], self.height, wrap[1]) * self.width + place(uv[0], self.width, wrap[0])) {
            Some(t) => t.map(|v| f64::from(v) / 255.0),
            None => [1.0; 4],
        }
    }
}

/// A model read for cleaning: its pictures, its meshes and their rest pose.
pub struct Laid<'a> {
    pub ir: &'a ModelIr,
    /// By texture number; None where the record is none.
    pub pictures: Vec<Option<Picture>>,
    /// By shape.
    pub meshes: Vec<MeshStreams>,
    pub posed: Vec<debake::Posed>,
}

impl Laid<'_> {
    pub fn new(ir: &ModelIr) -> anyhow::Result<Laid<'_>> {
        let pictures = ir
            .textures
            .iter()
            .map(|t| ir.records.get(t.record).and_then(|r| texture::record_level0(r)).map(|(w, h, texels)| Picture::new(w as usize, h as usize, texels)))
            .collect();
        let meshes = ir.shapes.iter().map(|s| super::model_write::flatten(&ir.arrays, s, None)).collect::<anyhow::Result<Vec<_>>>()?;
        let joints = debake::rest_joints(ir);
        let posed = meshes
            .iter()
            .map(|s| {
                let matrix = |v: usize| {
                    let n = s.matrices.get(v).copied().unwrap_or(s.single_matrix);
                    ir.draw_matrices.get(n as usize).copied().unwrap_or((1, 0))
                };
                debake::pose(&s.positions, &s.normals, &s.indices, &joints, &matrix)
            })
            .collect();
        Ok(Laid { ir, pictures, meshes, posed })
    }

    pub fn picture(&self, m: &MaterialIr, map: u8) -> Option<(&Picture, [u8; 2])> {
        let n = *m.textures.get(usize::from(map))? as usize;
        Some((self.pictures.get(n)?.as_ref()?, self.ir.textures.get(n).map(|t| [t.wrap_s, t.wrap_t])?))
    }

    /// A surface's signature (materials_table.rs `signature`): the split program, what its kept maps hold, and its
    /// constants that are not a tint. The program's own hash comes with it.
    pub fn signature(&self, m: &MaterialIr, split: &Split) -> (u64, u64) {
        let program = texture::xxh64(split.canonical().as_bytes());
        let maps: Vec<u64> = split.maps_in_order().into_iter().map(|n| self.picture(m, n).map_or(0, |p| p.0.hash)).collect();
        let constants: Vec<u8> =
            split.rows_in_order().into_iter().filter(|r| !r.1).map(|(row, _)| (art_split::row_value(m, row) * 255.0).round().clamp(0.0, 255.0) as u8).collect();
        (super::materials_table::signature(program, &maps, &constants, &texture::xxh64), program)
    }

    /// The shapes a material draws.
    pub fn shapes_of(&self, material: usize) -> impl Iterator<Item = usize> + '_ {
        self.ir.shapes.iter().enumerate().filter(move |(_, s)| s.material as usize == material).map(|(k, _)| k)
    }
}

/// A point of a mesh: a triangle's corners and their shares.
#[derive(Clone, Copy, Debug)]
pub struct At {
    pub corner: [usize; 3],
    pub share: [f64; 3],
}

/// A material's split stages over its meshes: what they show at a point, in the Wii's own encoded values.
pub struct Art<'a> {
    pub laid: &'a Laid<'a>,
    pub m: &'a MaterialIr,
    pub split: &'a Split,
}

struct ArtAt<'a> {
    m: &'a MaterialIr,
    maps: &'a dyn Fn(Fetch) -> [f64; 4],
    ramp: &'a dyn Fn(u8) -> [f64; 4],
    vertex: [[f64; 4]; 2],
}

impl Inputs for ArtAt<'_> {
    fn map(&self, fetch: Fetch) -> f64 {
        (self.maps)(fetch)[fetch.channel as usize]
    }
    fn ramp_top(&self, map: u8, channel: u8) -> f64 {
        (self.ramp)(map)[channel as usize]
    }
    fn row(&self, row: Row) -> f64 {
        art_split::row_value(self.m, row)
    }
    fn atom(&self, atom: Atom) -> f64 {
        match atom {
            Atom::Vertex(n, c) => self.vertex[usize::from(n & 1)][usize::from(c & 3)],
            // At full light; nothing looked up by the view is left in the parts read here.
            _ => 1.0,
        }
    }
}

impl Art<'_> {
    pub fn colours(&self, mesh: &MeshStreams, v: usize) -> [[f64; 4]; 2] {
        let open = |c: Option<&u32>| c.map_or([1.0; 4], |c| [24, 16, 8, 0].map(|s| f64::from(c >> s & 255) / 255.0));
        [open(mesh.colors.get(v)), open(mesh.colors1.get(v))]
    }

    /// Where a coordinate stands at a point: the mesh's own, through its matrix where that is a plain one.
    pub fn coordinate(&self, shape: usize, coord: u8, at: &At) -> [f64; 2] {
        let (mesh, posed) = (&self.laid.meshes[shape], &self.laid.posed[shape]);
        let Some(c) = self.m.coords.get(usize::from(coord)) else { return [0.0; 2] };
        let of = |f: &dyn Fn(usize) -> [f64; 2]| -> [f64; 2] {
            let mut out = [0.0; 2];
            for (&v, s) in at.corner.iter().zip(at.share) {
                let uv = f(v);
                out = [out[0] + uv[0] * s, out[1] + uv[1] * s];
            }
            out
        };
        let uv = match c.source {
            4..=11 if mesh.has_coord(usize::from(c.source - 4)) => of(&|v| mesh.coord(v, usize::from(c.source - 4)).map(f64::from)),
            0 => of(&|v| [posed.positions[v][0] / 1000.0, posed.positions[v][2] / 1000.0]),
            _ => [0.5; 2],
        };
        match self.m.matrices.iter().find(|x| c.matrix != NONE && u32::from(x.slot) == c.matrix && x.info & 0x3F == 0) {
            Some(x) => {
                let (s, k) = (f64::from(x.rotation)).sin_cos();
                let p = [uv[0] - f64::from(x.center[0]), uv[1] - f64::from(x.center[1])];
                let q = [p[0] * f64::from(x.scale[0]), p[1] * f64::from(x.scale[1])];
                [
                    k * q[0] - s * q[1] + f64::from(x.center[0]) + f64::from(x.translation[0]),
                    s * q[0] + k * q[1] + f64::from(x.center[1]) + f64::from(x.translation[1]),
                ]
            }
            None => uv,
        }
    }

    /// The material's colour and alpha at a point of a shape, at full light. `neutral`: every map at its mean, its colour as one grey, so
    /// what is left to vary is the paint on the mesh.
    pub fn show(&self, shape: usize, at: &At, neutral: bool) -> [f64; 4] {
        let mesh = &self.laid.meshes[shape];
        let mut vertex = [[0.0; 4]; 2];
        for (&v, s) in at.corner.iter().zip(at.share) {
            let own = self.colours(mesh, v);
            for n in 0..2 {
                for c in 0..4 {
                    vertex[n][c] += own[n][c] * s;
                }
            }
        }
        let maps = |f: Fetch| -> [f64; 4] {
            match self.laid.picture(self.m, f.map) {
                Some((p, _)) if neutral => {
                    let grey = luma([p.mean[0], p.mean[1], p.mean[2]]);
                    [grey, grey, grey, p.mean[3]]
                }
                Some((p, wrap)) => p.at(self.coordinate(shape, f.coord, at), wrap),
                None => [1.0; 4],
            }
        };
        let ramp = |map: u8| -> [f64; 4] {
            self.laid.picture(self.m, map).map_or([1.0; 4], |(p, _)| {
                let top = p.texels.iter().max_by_key(|t| u32::from(t[0]) + u32::from(t[1]) + u32::from(t[2])).copied().unwrap_or([255; 4]);
                top.map(|v| f64::from(v) / 255.0)
            })
        };
        let inputs = ArtAt { m: self.m, maps: &maps, ramp: &ramp, vertex };
        self.split.art.map(|id| self.split.full.run(id, &inputs))
    }

    /// Points spread evenly over the material's area, `count` in all, the same on every run: (shape, point), and the
    /// area in square units.
    pub fn points(&self, material: usize, count: usize) -> (Vec<(usize, At)>, f64) {
        let mut triangles: Vec<(usize, [usize; 3], f64)> = Vec::new();
        let mut area = 0.0;
        for shape in self.laid.shapes_of(material) {
            let posed = &self.laid.posed[shape];
            for t in posed.indices.chunks_exact(3) {
                let v = [0, 1, 2].map(|k: usize| t[k] as usize);
                let side = |a: usize| [0, 1, 2].map(|k: usize| posed.positions[v[a]][k] - posed.positions[v[0]][k]);
                let face = debake::cross(side(1), side(2));
                area += debake::dot(face, face).sqrt() / 2.0;
                triangles.push((shape, v, area));
            }
        }
        if !(area > 0.0) {
            return (Vec::new(), 0.0);
        }
        // Rows of a golden-ratio lattice: even over each triangle, and even from one to the next.
        let points = (0..count)
            .map(|i| {
                let along = (i as f64 + 0.5) / count as f64 * area;
                let n = triangles.partition_point(|t| t.2 < along).min(triangles.len() - 1);
                let (a, b) = (((i as f64 + 0.5) * 0.754_877_666_246_69).fract(), ((i as f64 + 0.5) * 0.569_840_290_998_05).fract());
                let (a, b) = if a + b > 1.0 { (1.0 - a, 1.0 - b) } else { (a, b) };
                (triangles[n].0, At { corner: triangles[n].1, share: [1.0 - a - b, a, b] })
            })
            .collect();
        (points, area)
    }

    fn at_vertex(v: usize) -> At {
        At { corner: [v; 3], share: [1.0, 0.0, 0.0] }
    }
}

/// What was done to a material's art.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum How {
    /// Not a surface that holds light: it glows, or it is not drawn.
    Kept,
    /// Neither a vertex colour nor a map of its own: one colour, or a tiled pattern.
    Plain,
    Vertex(debake::Cleaned),
    Map(MapState),
}

/// A material, cleaned.
pub struct CleanMaterial {
    pub how: How,
    /// The correlation of its luminance with the bind normal before and after (the worst of its meshes), and after with
    /// each tint's own level set aside.
    pub before: f64,
    pub after: f64,
    pub within: f64,
    /// Each shape's gains in stops and cavity, a vertex each; empty where nothing was painted on the mesh.
    pub shapes: Vec<(usize, Vec<f64>, Vec<f64>)>,
    /// The clean texels of a map that held light, by texture number.
    pub map: Option<(u32, Vec<[u8; 4]>)>,
    /// What those texels are over the map's own where each shape's vertices lie on it, in stops.
    pub by_map: Vec<(usize, Vec<f64>)>,
    /// One gain for the whole material, in stops: its mean albedo brought into its substance's range.
    pub level: f64,
    /// The brightest the art goes at full light where that is past white (an overbright stage), else 1.
    pub over: f64,
    /// Mean linear colour over its area as the disc has it at full light, and clean.
    pub painted: [f64; 3],
    pub albedo: [f64; 3],
    /// Whether any map or vertex colour is in it: false is one constant.
    pub varies: bool,
}

/// What takes the light painted into each shape's art out of it, in stops a vertex; empty where nothing does. A mesh's
/// vertex colour or its map held it, never both.
pub fn vertex_stops(shapes: usize, clean: &[CleanMaterial]) -> Vec<Vec<f64>> {
    let mut out = vec![Vec::new(); shapes];
    for (shape, stops) in clean.iter().flat_map(|c| c.shapes.iter().map(|s| (s.0, &s.1)).chain(c.by_map.iter().map(|s| (s.0, &s.1)))) {
        if stops.iter().any(|s| s.abs() > 1.0 / 128.0) {
            out[shape].clone_from(stops);
        }
    }
    out
}

/// Points a material's means are taken over.
const MEAN_POINTS: usize = 2048;

fn three<T: Copy>(v: [T; 4]) -> [T; 3] {
    [v[0], v[1], v[2]]
}

fn linear3(c: [f64; 3], over: f64) -> [f64; 3] {
    c.map(|v| srgb_to_linear((v / over).clamp(0.0, 1.0)))
}

/// Every material of a model cleaned. `splits` by material; `range` gives the mean albedo its substance keeps, None for a
/// material whose art is light or that is not drawn (kept as it is).
pub fn clean_model(laid: &Laid, splits: &[Option<Split>], range: &dyn Fn(usize) -> Option<[f64; 2]>) -> Vec<CleanMaterial> {
    let solid: Vec<&debake::Posed> = laid
        .ir
        .shapes
        .iter()
        .zip(&laid.posed)
        .filter(|(s, _)| {
            splits.get(s.material as usize).and_then(Option::as_ref).is_some_and(|x| matches!(x.cover, art_split::Cover::Opaque | art_split::Cover::Cutout))
        })
        .map(|(_, p)| p)
        .collect();
    // Built when the first painted mesh asks for it.
    let occluders = std::cell::OnceCell::new();
    let occluders = || occluders.get_or_init(|| debake::Occluders::new(&solid));
    laid.ir
        .materials
        .iter()
        .enumerate()
        .map(|(i, m)| {
            let mut out = CleanMaterial {
                how: How::Kept,
                before: 0.0,
                after: 0.0,
                within: 0.0,
                shapes: Vec::new(),
                map: None,
                by_map: Vec::new(),
                level: 0.0,
                over: 1.0,
                painted: [0.0; 3],
                albedo: [0.0; 3],
                varies: false,
            };
            let Some(split) = splits.get(i).and_then(Option::as_ref) else { return out };
            let art = Art { laid, m, split };
            let (points, _) = art.points(i, MEAN_POINTS);
            let mut shown: Vec<[f64; 3]> = points.iter().map(|(shape, at)| three(art.show(*shape, at, false))).collect();
            let mut tops: Vec<f64> = shown.iter().map(|c| c[0].max(c[1]).max(c[2])).collect();
            tops.sort_by(f64::total_cmp);
            out.over = tops.get(tops.len().saturating_sub(1 + tops.len() / 50)).copied().unwrap_or(1.0).max(1.0);
            let (mut has_paint, mut fetches) = (false, BTreeSet::new());
            for id in three(split.art) {
                split.full.maps(id, &mut fetches);
                split.full.walk(id, &mut |n| has_paint |= matches!(n, art_split::Node::Vertex(..)));
            }
            out.varies = has_paint || !fetches.is_empty();
            let mean = |list: &[[f64; 3]]| -> [f64; 3] {
                let n = list.len().max(1) as f64;
                [0, 1, 2].map(|c: usize| list.iter().map(|v| v[c]).sum::<f64>() / n)
            };
            let over = out.over;
            shown.iter_mut().for_each(|c| *c = linear3(*c, over));
            out.painted = mean(&shown);
            out.albedo = out.painted;
            let Some(range) = range(i) else { return out };
            // The range is of the luminance; a strong hue's own channel is held to it as well.
            let strongest = out.painted.iter().fold(0.0f64, |a, &v| a.max(v));
            let most = if strongest > 0.0 { range[1] * (luma(out.painted) / strongest).min(1.0) } else { range[1] };
            let (own, range) = (range, [range[0].min(most), most]);
            out.how = How::Plain;
            if has_paint {
                out.how = How::Vertex(debake::Cleaned::Even);
                for shape in laid.shapes_of(i) {
                    let posed = &laid.posed[shape];
                    if posed.positions.is_empty() {
                        continue;
                    }
                    let neutral: Vec<[f64; 3]> = (0..posed.positions.len()).map(|v| three(art.show(shape, &Art::at_vertex(v), true))).collect();
                    // Its own overbright.
                    let top = neutral.iter().flatten().fold(1.0f64, |a, &v| a.max(v));
                    let paint = neutral.iter().map(|&c| linear3(c, top)).collect();
                    let found = debake::unpaint(&debake::Part { posed, paint, albedo: luma(out.painted), range }, occluders());
                    out.how = out.how.max(How::Vertex(found.state));
                    out.before = out.before.max(found.before);
                    out.after = out.after.max(found.after);
                    out.within = out.within.max(found.within);
                    out.shapes.push((shape, found.stops, found.cavity));
                }
                for ((shape, at), c) in points.iter().zip(&mut shown) {
                    if let Some((_, stops, _)) = out.shapes.iter().find(|s| s.0 == *shape) {
                        let g = 2f64.powf(at.corner.iter().zip(at.share).map(|(&v, s)| stops[v] * s).sum());
                        *c = c.map(|v| v * g);
                    }
                }
            } else if let (Some(first), art_split::Cover::Opaque) = (fetches.iter().next().copied(), split.cover) {
                let one = fetches.iter().all(|f| (f.map, f.coord, f.warped) == (first.map, first.coord, false));
                if let (true, Some(k), Some((picture, wrap))) = (one, plain_coordinate(m, first.coord), laid.picture(m, first.map)) {
                    let shapes: Vec<usize> = laid.shapes_of(i).filter(|&s| laid.meshes[s].has_coord(k)).collect();
                    let open: Vec<Vec<f64>> = shapes
                        .iter()
                        .map(|&s| laid.posed[s].positions.iter().zip(&laid.posed[s].normals).enumerate().map(|(v, (&p, &n))| occluders().open(p, n, v as u32)).collect())
                        .collect();
                    let uses: Vec<MapUse> = shapes
                        .iter()
                        .zip(&open)
                        .map(|(&s, open)| MapUse {
                            posed: &laid.posed[s],
                            uv: (0..laid.posed[s].positions.len()).map(|v| laid.meshes[s].coord(v, k).map(f64::from)).collect(),
                            open,
                        })
                        .collect();
                    let found = unpaint_map(picture.width, picture.height, &picture.texels, wrap, &uses, range);
                    out.how = How::Map(found.state);
                    (out.before, out.after, out.within) = (found.before, found.after, found.after);
                    if !found.texels.is_empty() {
                        let clean = Picture::new(picture.width, picture.height, found.texels);
                        for ((shape, at), c) in points.iter().zip(&mut shown) {
                            let uv = art.coordinate(*shape, first.coord, at);
                            let (was, is) = (picture.at(uv, wrap), clean.at(uv, wrap));
                            *c = [0, 1, 2].map(|k: usize| {
                                let (was, is) = (srgb_to_linear(was[k]), srgb_to_linear(is[k]));
                                if was > 1e-4 { c[k] * is / was } else { c[k] }
                            });
                        }
                        let light = |p: &Picture, uv: [f64; 2]| luma(three(p.at(uv, wrap)).map(srgb_to_linear));
                        for (&shape, of) in shapes.iter().zip(&uses) {
                            let stops = of.uv.iter().map(|&uv| match (light(picture, uv), light(&clean, uv)) {
                                (was, is) if was > 1e-4 && is > 1e-4 => (is / was).log2().clamp(-debake::STOPS, debake::STOPS),
                                _ => 0.0,
                            });
                            out.by_map.push((shape, stops.collect()));
                        }
                        out.map = Some((m.textures[usize::from(first.map)], clean.texels));
                    }
                }
            }
            out.albedo = mean(&shown);
            let light = luma(out.albedo);
            if light > 0.0 {
                let strongest = out.albedo.iter().fold(light, |a, &v| a.max(v));
                let gain = (light.clamp(range[0], range[1]) / light).min(own[1] / strongest);
                out.level = gain.log2();
                out.albedo = out.albedo.map(|v| v * gain);
            }
            out
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::super::debake::{decode, GAIN_CAP};
    use super::super::model_ir::{CoordIr, MaterialIr, ModelIr, ShapeIr, StageIr};
    use super::super::model_write::{debake_gains, rt_gains, MESH_NORMAL};
    use super::super::texture::{cook, Format, Image};
    use super::*;
    use std::collections::HashMap;

    const SIDE: usize = 16;

    /// A 16 x 16 map whose brightness runs down its rows as a light painted from above does (the sRGB bake of
    /// debake.rs's the_lit_top_is_not_lifted: row y of a sphere's unwrapped v). `grey` false puts the lit part in
    /// a warm hue. `pattern` replaces it by a checker.
    fn map_record(pattern: bool) -> Vec<u8> {
        record_of(&|x, y| {
            if pattern {
                return if (x / 2 + y / 2) % 2 == 0 { 230 } else { 70 };
            }
            let theta = std::f64::consts::PI * (y as f64 + 0.5) / SIDE as f64;
            (255.0 * (0.35 + 0.5 * theta.cos().max(0.0))) as u8
        })
    }

    /// A grey opaque 16 x 16 record whose texel (x, y) is `value(x, y)`.
    fn record_of(value: &dyn Fn(usize, usize) -> u8) -> Vec<u8> {
        // Rgba8 on the disc: 4 x 4 blocks of 64 bytes, a texel's alpha and red first (32 bytes), then green and blue.
        let mut data = Vec::new();
        for by in 0..SIDE / 4 {
            for bx in 0..SIDE / 4 {
                for part in 0..2 {
                    for ty in 0..4 {
                        for tx in 0..4 {
                            let v = value(bx * 4 + tx, by * 4 + ty);
                            let pair = if part == 0 { [255, v] } else { [v, v] };
                            data.extend_from_slice(&pair);
                        }
                    }
                }
            }
        }
        cook(&Image { format: Format::Rgba8, width: SIDE as u32, height: SIDE as u32, levels: 1, data: &data, palette: None }).unwrap()
    }

    /// A sphere (radius 100, `rings` by `segments`) unwrapped over one tile: u round, v from pole to pole, scaled by
    /// `tiles`; its material draws the map from coordinate 0 and nothing else.
    fn map_model(tiles: f32, pattern: bool) -> (ModelIr, Vec<MeshStreams>) {
        map_model_over(tiles, tiles, pattern)
    }

    /// map_model with the map repeated `across` times round the sphere and `tiles` times from pole to pole.
    fn map_model_over(across: f32, tiles: f32, pattern: bool) -> (ModelIr, Vec<MeshStreams>) {
        let (rings, segments) = (12usize, 16usize);
        let mut ir = ModelIr::default();
        let mut material = MaterialIr { name: "Ground_m".into(), channel_count: 1, ..Default::default() };
        material.stages.push(StageIr { coord: 0, map: 0, ..Default::default() });
        material.coords.push(CoordIr { kind: 1, source: 4, matrix: NONE });
        material.textures = vec![0];
        ir.materials.push(material);
        let mut texture = super::super::model_ir::plain_texture("t".into(), SIDE as u32, SIDE as u32, 0);
        // One tile is clamped at its edges; a tiled map repeats.
        texture.wrap_s = if across > 1.5 { 1 } else { 0 };
        texture.wrap_t = if tiles > 1.5 { 1 } else { 0 };
        ir.textures.push(texture);
        ir.records.push(map_record(pattern));
        ir.shapes.push(ShapeIr { groups: Vec::new(), material: 0, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3] });
        let mut s = MeshStreams { attributes: MESH_NORMAL, coordinates: vec![true], ..Default::default() };
        for r in 0..=rings {
            let theta = std::f64::consts::PI * r as f64 / rings as f64;
            for k in 0..segments {
                let phi = 2.0 * std::f64::consts::PI * k as f64 / segments as f64;
                let n = [theta.sin() * phi.cos(), theta.cos(), theta.sin() * phi.sin()];
                s.positions.push(n.map(|x| (100.0 * x) as f32));
                s.normals.push(n.map(|x| x as f32));
                s.coords.push([across * k as f32 / segments as f32, tiles * r as f32 / rings as f32]);
            }
        }
        for r in 0..rings {
            for k in 0..segments {
                let a = (r * segments + k) as u32;
                let b = (r * segments + (k + 1) % segments) as u32;
                s.indices.extend_from_slice(&[a, a + segments as u32, b, b, a + segments as u32, b + segments as u32]);
            }
        }
        (ir, vec![s])
    }

    fn top_and_bottom(words: &[u32]) -> ([f64; 3], [f64; 3]) {
        (decode(words[0]), decode(words[words.len() - 1]))
    }

    #[test]
    fn an_unwrapped_map_baked_with_a_lit_top_is_lifted_underneath() {
        let (ir, meshes) = map_model(1.0, false);
        assert!(debakes_map(&ir.materials[0]));
        let (records, words) = rt_gains(&ir, "testmodel", &meshes).expect("the map-lit mesh takes gains");
        assert_eq!(records, vec![(0, meshes[0].positions.len() as u32)], "a gain a vertex, in the same RTGN records");
        let (top, bottom) = top_and_bottom(&words);
        assert!(bottom[1] > 1.3 && (top[1] - 1.0).abs() < 0.05, "the underside is lifted, the lit top kept: {top:?} {bottom:?}");
        assert!(bottom[1] <= GAIN_CAP + 0.05 && bottom[0] == bottom[1] && bottom[1] == bottom[2], "grey in, one gain out: {bottom:?}");
    }

    #[test]
    fn a_map_that_holds_light_makes_its_painted_material_lit() {
        // The map's light taken out on its mesh: the tracer lights it as a surface (HIT2_PAINTED_LIT). Read through a
        // texture matrix the map holds none (map_colours): it shows itself.
        use super::super::rt_measure::{rtmt, HIT2_PAINTED_LIT, RTMT_BYTES};
        let (mut ir, meshes) = map_model(1.0, false);
        let record = rtmt(&ir, "testmodel", &meshes, 0).unwrap();
        assert_eq!((record[0], record[101] & HIT2_PAINTED_LIT), (7, HIT2_PAINTED_LIT), "painted, its map de-baked: lit");
        ir.materials[0].coords[0].matrix = 0;
        let record = rtmt(&ir, "testmodel", &meshes, 0).unwrap();
        assert_eq!(record[101] & HIT2_PAINTED_LIT, 0, "its map holds no light: it shows itself");
        assert_eq!(record.len() % RTMT_BYTES, 0);
    }

    #[test]
    fn only_a_plain_coordinate_of_the_mesh_is_the_maps_unwrapping() {
        let (mut ir, meshes) = map_model(1.0, false);
        assert!(map_colours(&ir, 0, &meshes[0]).is_some());
        ir.materials[0].coords[0].matrix = 0;
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "through a texture matrix");
        ir.materials[0].coords[0].matrix = NONE;
        ir.materials[0].coords[0].kind = 2;
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "not a plain kind");
        ir.materials[0].coords[0].kind = 1;
        ir.materials[0].coords[0].source = 3;
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "generated, not the mesh's own");
        ir.materials[0].coords[0].source = 5;
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "a coordinate the mesh does not have");
    }

    #[test]
    fn a_tiled_map_is_left_alone() {
        // The same map repeated four times over the mesh: a pattern, not light painted for it.
        let (ir, meshes) = map_model(4.0, false);
        assert!(rt_gains(&ir, "testmodel", &meshes).is_none(), "tiled: no gains");
        let (ir, meshes) = map_model(1.0, false);
        assert!(rt_gains(&ir, "testmodel", &meshes).is_some(), "one tile of the same map takes them");
        // Repeated round the mesh only, its brightness still down from the top (it follows the facing): still a
        // tiled map, not light painted for the mesh.
        let (ir, meshes) = map_model_over(4.0, 1.0, false);
        assert!(map_follows_facing(&meshes[0], &meshes[0].normals.iter().map(|n| f64::from(0.3 + 0.6 * n[1].max(0.0)) / 0.6).collect::<Vec<_>>()));
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "repeated across the mesh");
        // At the edge: a tile and a twentieth over is still one.
        let (ir, meshes) = map_model(1.04, false);
        assert!(map_colours(&ir, 0, &meshes[0]).is_some());
    }

    #[test]
    fn a_map_that_does_not_follow_the_facing_is_left_alone() {
        let (ir, meshes) = map_model(1.0, true);
        assert!(map_at_vertices(&ir, 0, &meshes[0]).is_some(), "the checker is read");
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "but it is not light");
        assert!(rt_gains(&ir, "testmodel", &meshes).is_none());
    }

    #[test]
    fn a_map_with_no_normals_or_few_vertices_is_left_alone() {
        let (ir, mut meshes) = map_model(1.0, false);
        meshes[0].normals.clear();
        assert!(map_colours(&ir, 0, &meshes[0]).is_none(), "no normals: nothing to follow");
        let (_, meshes) = map_model(1.0, false);
        let ratios: Vec<f64> = meshes[0].normals.iter().map(|n| f64::from(0.3 + 0.6 * n[1].max(0.0)) / 0.6).collect();
        assert!(map_follows_facing(&meshes[0], &ratios), "the light the map holds follows the facing");
        assert!(!map_follows_facing(&meshes[0], &vec![1.0; ratios.len()]), "an even map says nothing");
        let faint: Vec<f64> = meshes[0].normals.iter().map(|n| 1.0 + 0.02 * f64::from(n[1])).collect();
        assert!(!map_follows_facing(&meshes[0], &faint), "a facing that explains all of a 2 % ripple is still no light");
        let mut few = meshes[0].clone();
        let spread: Vec<usize> = (0..FIT_LEAST).map(|i| i * 13).collect();
        few.normals = spread.iter().map(|&i| meshes[0].normals[i]).collect();
        let few_ratios: Vec<f64> = spread.iter().map(|&i| ratios[i]).collect();
        assert!(map_follows_facing(&few, &few_ratios), "{FIT_LEAST} vertices that follow the facing are enough");
        few.normals.pop();
        assert!(!map_follows_facing(&few, &few_ratios[..FIT_LEAST - 1]), "one fewer is too few to fit");
    }

    #[test]
    fn a_material_with_vertex_paint_takes_the_vertex_path_only() {
        let (mut ir, meshes) = map_model(1.0, false);
        // Its vertex colour is read as the colour (painted light): the vertex path's, with or without the map.
        ir.materials[0].channels[0].material_source = 1;
        assert!(debake::debakes(&ir.materials[0]) && !debakes_map(&ir.materials[0]));
        // Unlit, its ambient source the vertex colour, its material colour a register: debakes() holds; a map beside it
        // must not make the material a map-lit one as well.
        ir.materials[0].channels[0].material_source = 0;
        ir.materials[0].channels[0].ambient_source = 1;
        assert!(debake::debakes(&ir.materials[0]), "the vertex colour is painted light");
        assert!(!debakes_map(&ir.materials[0]), "so the map is not read as light too");
        assert!(rt_gains(&ir, "testmodel", &meshes).is_none(), "and the mesh, with no vertex colours, takes none");
    }

    #[test]
    fn a_mesh_with_vertex_paint_and_a_map_is_judged_by_its_vertex_colours_alone() {
        // Vertex colours painted flat in the shade of one side, the map holding a light from above: the gains are
        // those of the vertex colours as if the map were not there.
        let (mut ir, mut meshes) = map_model(1.0, false);
        ir.materials[0].channels[0].material_source = 1;
        meshes[0].attributes |= super::super::model_write::MESH_COLOR0;
        meshes[0].colors = meshes[0]
            .normals
            .iter()
            .map(|n| {
                let v = (255.0 * (0.30 + 0.45 * f64::from(n[0]).max(0.0))) as u32;
                v << 24 | v << 16 | v << 8 | 255
            })
            .collect();
        let with_map = rt_gains(&ir, "testmodel", &meshes).expect("the vertex colours follow the facing");
        ir.materials[0].stages.clear();
        assert_eq!(rt_gains(&ir, "testmodel", &meshes), Some(with_map), "the map changes nothing");
    }

    #[test]
    fn only_an_opaque_unlit_material_with_no_vertex_colour_is_map_lit() {
        let (ir, _) = map_model(1.0, false);
        assert!(debakes_map(&ir.materials[0]));
        let mut lit = ir.materials[0].clone();
        lit.channels[0].enable = 1;
        lit.channels[0].light_mask = 1;
        assert!(!debakes_map(&lit), "lit by the game's lights: its colour is not the map's alone");
        let mut blended = ir.materials[0].clone();
        blended.blend_type = 1;
        blended.blend_src = 4;
        blended.blend_dst = 5;
        assert!(!debakes_map(&blended), "blended");
        let mut albedo = ir.materials[0].clone();
        albedo.channels[0].material_source = 1;
        albedo.ray.vertex_colour = Some(super::super::model_ir::VertexColour::Albedo);
        assert!(!debake::debakes(&albedo) && !debakes_map(&albedo), "its vertex colour is read, so the map is not alone");
        let mut bare = ir.materials[0].clone();
        bare.stages.clear();
        assert!(!debakes_map(&bare), "no map");
        bare.stages.push(StageIr { coord: 0xFF, map: 0, ..Default::default() });
        assert!(!debakes_map(&bare), "no coordinate");
    }

    #[test]
    fn a_map_takes_the_override_and_the_twin_reference_as_a_vertex_colour_does() {
        let (ir, meshes) = map_model(1.0, false);
        let colours = map_colours(&ir, 0, &meshes[0]).unwrap();
        let mesh = |share: &debake::Strength| {
            let m = debake::Mesh { positions: &meshes[0].positions, normals: &meshes[0].normals, colors: &[], indices: &meshes[0].indices, material: 0, map: &colours };
            debake::gains_with(&[m], &|_| *share, &HashMap::new())
        };
        let (auto, used) = mesh(&debake::Strength::Auto);
        assert!(!auto[0].is_empty());
        assert!(mesh(&debake::Strength::Fixed(0.0)).0[0].is_empty(), "debake 0 keeps the map as painted");
        let full = mesh(&debake::Strength::Fixed(1.0)).0;
        assert!(full[0][full[0].len() - 1][1] >= auto[0][auto[0].len() - 1][1], "debake 1 lifts at least as far");
        // A far twin: the same sphere in fewer rings takes the main model's references and lifts as it does.
        let reference = used[&0].clone();
        assert!(reference.fit.is_some(), "the map's light has a directional fit");
        let (shared, _) = debake_gains(&ir, "testmodellow", &meshes, &HashMap::from([(0, reference)]));
        let (own, _) = debake_gains(&ir, "testmodellow", &meshes, &HashMap::new());
        assert_eq!(shared, own, "a main model's own references given back change nothing");
        assert!(!shared[0].is_empty());
    }

    #[test]
    fn an_intensity_map_counts_every_texel_in_full() {
        // I8: the alpha of a texel is its intensity, not a coverage. Two texels of 40 and 200 to a coarse cell: the
        // cell is their mean in linear light, not weighted toward the brighter one by its alpha.
        let (mut ir, meshes) = map_model(1.0, false);
        let mut data = Vec::new();
        for _tile in 0..16 {
            for _row in 0..4 {
                for x in 0..8 {
                    data.push(if x % 2 == 0 { 40u8 } else { 200 });
                }
            }
        }
        ir.records[0] = cook(&Image { format: Format::I8, width: 32, height: 16, levels: 1, data: &data, palette: None }).unwrap();
        assert_eq!(ir.records[0][28], 1, "kept as an intensity layout");
        let want = (srgb_to_linear(40.0 / 255.0) + srgb_to_linear(200.0 / 255.0)) / 2.0;
        let colours = map_at_vertices(&ir, 0, &meshes[0]).unwrap();
        assert!(colours.iter().all(|c| (c[1] - want).abs() < 0.01 * want), "{:?} for {want:.4}", colours[0]);
    }

    #[test]
    fn a_black_map_has_no_light_to_take_out() {
        let (mut ir, meshes) = map_model(1.0, false);
        ir.records[0] = record_of(&|_, _| 0);
        assert!(map_at_vertices(&ir, 0, &meshes[0]).is_none());
    }

    // ---- the map's own texels

    /// A ball unwrapped over one tile, or over `tiles` of them, and a map painted by its normal.
    fn unwrapped_ball(side: usize, tiles: f64, paint: &dyn Fn([f64; 3]) -> [f64; 3]) -> (debake::Posed, Vec<[f64; 2]>, Vec<[u8; 4]>) {
        let rings = 24usize;
        let mut p = debake::Posed { positions: Vec::new(), normals: Vec::new(), indices: Vec::new() };
        let mut uv = Vec::new();
        let at = |u: f64, v: f64| {
            let (a, b) = (std::f64::consts::PI * v, std::f64::consts::TAU * u);
            [a.sin() * b.cos(), a.cos(), a.sin() * b.sin()]
        };
        for i in 0..=rings {
            for j in 0..=2 * rings {
                let (u, v) = (j as f64 / (2 * rings) as f64, i as f64 / rings as f64);
                p.positions.push(at(u, v).map(|x| 100.0 * x));
                p.normals.push(at(u, v));
                uv.push([u * tiles, v * tiles]);
                if i < rings && j < 2 * rings {
                    let (row, k) = ((2 * rings + 1) as u32, (i * (2 * rings + 1) + j) as u32);
                    p.indices.extend([k, k + 1, k + row, k + 1, k + row + 1, k + row]);
                }
            }
        }
        let texels = (0..side * side)
            .map(|i| {
                let c = paint(at(((i % side) as f64 + 0.5) / side as f64, ((i / side) as f64 + 0.5) / side as f64));
                let c = c.map(to_srgb_byte);
                [c[0], c[1], c[2], 255]
            })
            .collect();
        (p, uv, texels)
    }

    #[test]
    fn light_painted_in_a_map_comes_out_of_its_texels() {
        let (p, uv, texels) = unwrapped_ball(64, 1.0, &|n| [0.5, 0.35, 0.2].map(|c| c * (0.2 + 0.8 * n[1].max(0.0))));
        let open = vec![1.0; p.positions.len()];
        let out = unpaint_map(64, 64, &texels, [1, 0], &[MapUse { posed: &p, uv, open: &open }], [0.02, 0.9]);
        assert_eq!(out.state, MapState::Clean, "before {} after {}", out.before, out.after);
        assert!(out.before > 0.8 && out.after < 0.1);
        let row = |t: &[[u8; 4]], y: usize| srgb_to_linear(f64::from(t[y * 64 + 10][0]) / 255.0);
        assert!(row(&texels, 4) / row(&texels, 60) > 4.0, "painted bright above");
        let ratio = row(&out.texels, 4) / row(&out.texels, 60);
        assert!((0.5..2.0).contains(&ratio), "even after: {ratio}");
        let hue = |t: [u8; 4]| srgb_to_linear(f64::from(t[0]) / 255.0) / srgb_to_linear(f64::from(t[2]) / 255.0);
        assert!((hue(out.texels[10 * 64]) / 2.5 - 1.0).abs() < 0.1, "the hue is the art's");
    }

    #[test]
    fn art_and_patterns_are_left() {
        let stripes = |n: [f64; 3]| if (n[0].atan2(n[2]) * 6.0).sin() > 0.0 { [0.6; 3] } else { [0.1; 3] };
        let (p, uv, texels) = unwrapped_ball(64, 1.0, &stripes);
        let open = vec![1.0; p.positions.len()];
        let out = unpaint_map(64, 64, &texels, [1, 0], &[MapUse { posed: &p, uv, open: &open }], [0.02, 0.9]);
        assert_eq!((out.state, out.texels.len()), (MapState::Art, 0), "{}", out.before);
        // The same lit map laid eight times over the ball: a texel lies on faces that look every way.
        let (p, uv, texels) = unwrapped_ball(64, 8.0, &|n| [0.2 + 0.6 * n[1].max(0.0); 3]);
        let out = unpaint_map(64, 64, &texels, [1, 1], &[MapUse { posed: &p, uv, open: &open }], [0.02, 0.9]);
        assert_eq!(out.state, MapState::Pattern, "{}", out.unwrapped);
    }

    /// A shape takes the stops of the one material it draws with, its vertex colour's or its map's; light too faint to
    /// show is none.
    #[test]
    fn each_shape_takes_the_stops_of_what_held_its_light() {
        let material = |shapes: Vec<(usize, Vec<f64>, Vec<f64>)>, by_map: Vec<(usize, Vec<f64>)>| CleanMaterial {
            how: How::Plain, before: 0.0, after: 0.0, within: 0.0, shapes, map: None, by_map, level: 0.0, over: 1.0,
            painted: [0.5; 3], albedo: [0.5; 3], varies: true,
        };
        let clean = [material(vec![(2, vec![0.5, -1.0], vec![1.0; 2])], Vec::new()), material(Vec::new(), vec![(0, vec![3.0]), (1, vec![0.001])])];
        assert_eq!(vertex_stops(4, &clean), [vec![3.0], vec![], vec![0.5, -1.0], vec![]]);
    }
}
