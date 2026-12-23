//! The finished colour picture of a surface: its art with every layer of it and its painted light taken out, made once
//! by the importer and laid in the coordinate the tracer reads a record's maps by (rt_shade.hlsli rt_moved: the mesh's
//! first coordinate through the colour map's matrix, rt_measure.rs base_coordinate). A record holds one map times a
//! gain and a base; where the art mixes layers, or the cleaned texels are the ones to show, this picture is that map.

use super::super::art_split::{self, Fetch, Node, Split};
use super::super::debake::{luma, srgb_to_linear};
use super::super::debake_map::{Art, At, Laid, Picture};
use super::super::limits::NONE;
use super::super::model_ir::MaterialIr;
use std::collections::{BTreeMap, BTreeSet};

/// The longest side of a made picture.
pub const MOST: u32 = 1024;

/// The most tiles of the first coordinate a still picture (`art=still`) spans a way, and its longest side.
pub const MOST_TILES: u32 = 8;
const MOST_STILL: u32 = 2048;

/// Vertex alphas no further apart than this are one number, which plan.draw takes at its mean.
const ALPHA_ONE: f64 = 0.03;

/// A layer whose period is within this share of a whole number of the picture's is laid at the whole number. A floor's
/// checker at 1.96 tiles of its marble (Good Egg's round room) was no picture at all, and the checker was lost.
const NEAR_WHOLE: f64 = 0.03;
/// The same for a still picture's layer (art=still): a wall's arrows the file scales by 1.1 over its bricks are laid at 1,
/// a tenth larger. At 0.03 they fit only in eight tiles both ways, and the wall kept no bricks.
const STILL_NEAR: f64 = 0.11;

/// The whole number of steps `step` stands within NEAR_WHOLE of, a way of one (`by` 1) or of two (a mirrored texture).
fn near_whole(step: f64, by: f64) -> Option<f64> {
    within(step, by, NEAR_WHOLE)
}

fn within(step: f64, by: f64, share: f64) -> Option<f64> {
    let whole = (step / by).round();
    ((step / by - whole).abs() <= share * whole.abs().max(1e-3)).then_some(whole * by)
}

/// A record's map entry whose picture is in the game file's own surface section and not among the model's: the second
/// hash of the entry, with the material's map numbers that went in as its low byte.
pub const MADE_MARK: u64 = 0x4D41_4445_5049_4300;

/// Why a material has no finished picture.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Why {
    /// Its art draws no picture of the mesh.
    NoPicture,
    /// A layer's coordinate is bent by another map each frame.
    Warped,
    /// A picture laid by something that is not a mesh coordinate (the normal, the place).
    NotTheMesh,
    /// A layer on another set of mesh coordinates than the first, which is the one the tracer reads.
    OtherSet,
    /// A projective matrix, or one that cannot be undone.
    Matrix,
    /// A coordinate shared by maps of other sizes, which the console scales (programs.rs sample_coord).
    Shared,
    /// The art mixes its layers by a number a vertex: no one picture holds it.
    VertexBlend,
    /// Its layers move against each other.
    Moving,
    /// A layer does not repeat where the mesh runs past the picture.
    Repeat,
    /// A row of the tables gives the surface its colour (pbr_pack.rs finish).
    RowColour,
    /// `art=still`: a layer is not the first coordinate's times a ratio p/q with q at most MOST_TILES, a way each by
    /// itself and one way only past 1.
    Ratio,
}

/// A coordinate's matrix as `q -> [a q.x + b q.y + c, d q.x + e q.y + f]`.
type Affine = [[f64; 3]; 2];

const SAME: Affine = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0]];

fn apply(t: &Affine, q: [f64; 2]) -> [f64; 2] {
    [t[0][0] * q[0] + t[0][1] * q[1] + t[0][2], t[1][0] * q[0] + t[1][1] * q[1] + t[1][2]]
}

fn after(outer: &Affine, inner: &Affine) -> Affine {
    std::array::from_fn(|r| {
        let o = outer[r];
        [o[0] * inner[0][0] + o[1] * inner[1][0], o[0] * inner[0][1] + o[1] * inner[1][1], o[0] * inner[0][2] + o[1] * inner[1][2] + o[2]]
    })
}

fn inverse(t: &Affine) -> Option<Affine> {
    let d = t[0][0] * t[1][1] - t[0][1] * t[1][0];
    if d.abs() < 1e-9 || !d.is_finite() {
        return None;
    }
    let (a, b, c, e) = (t[1][1] / d, -t[0][1] / d, -t[1][0] / d, t[0][0] / d);
    Some([[a, b, -(a * t[0][2] + b * t[1][2])], [c, e, -(c * t[0][2] + e * t[1][2])]])
}

/// Coordinate `coord`'s matrix (debake_map.rs Art::coordinate's), None for one that is not a plain turn, scale and move.
fn matrix_of(m: &MaterialIr, coord: u8) -> Option<Affine> {
    let c = m.coords.get(usize::from(coord))?;
    if c.matrix == NONE {
        return Some(SAME);
    }
    let Some(x) = m.matrices.iter().find(|x| u32::from(x.slot) == c.matrix) else { return Some(SAME) };
    if x.info & 0x3F != 0 {
        return None;
    }
    let (s, k) = f64::from(x.rotation).sin_cos();
    let (cx, cy) = (f64::from(x.center[0]), f64::from(x.center[1]));
    let (sx, sy) = (f64::from(x.scale[0]), f64::from(x.scale[1]));
    let linear = [[k * sx, -s * sy], [s * sx, k * sy]];
    let offset = |r: usize, own: f64, moved: f32| own + f64::from(moved) - linear[r][0] * cx - linear[r][1] * cy;
    Some([[linear[0][0], linear[0][1], offset(0, cx, x.translation[0])], [linear[1][0], linear[1][1], offset(1, cy, x.translation[1])]])
}

/// What a material's animations move: matrix numbers its texture matrices' clips write, map numbers its pattern clips
/// swap the texture of.
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct Moves {
    pub matrices: u16,
    pub maps: u16,
    /// The material's row says `art=still`: its layers are laid where the file has them, what moves them dropped, and
    /// the picture spans as many tiles of the first coordinate as they need to repeat.
    pub still: bool,
}

/// A layer of a picture: a map read, and where on its texture a place of the picture lies.
struct Layer {
    map: u8,
    coord: u8,
    to: Affine,
}

/// How a material's picture is laid.
pub struct Plan {
    layers: Vec<Layer>,
    /// The picture's coordinate from the mesh's first.
    base: Affine,
    /// The picture's wrap a way: 1 repeat, 0 clamp.
    pub wrap: [u8; 2],
    pub size: [u32; 2],
    /// The material's map numbers that go in.
    pub sources: u8,
    /// The tiles of the first coordinate the picture spans, across and down: 1 but for a still picture.
    pub tiles: [u32; 2],
    /// A still picture: its layers are laid where it has them, not where the game draws them at any one moment.
    pub still: bool,
}

/// The maps a material's colour reads, and its alpha where its cover reads that.
fn fetches(split: &Split) -> BTreeSet<Fetch> {
    let mut maps = BTreeSet::new();
    let channels = if split.cover.reads_alpha() { 4 } else { 3 };
    split.art[..channels].iter().for_each(|&id| split.full.maps(id, &mut maps));
    maps
}

fn varies(laid: &Laid, m: &MaterialIr, map: u8) -> bool {
    laid.picture(m, map).is_some_and(|(p, _)| p.varies() || p.texels.iter().any(|t| t[3].abs_diff(p.texels[0][3]) > 2))
}

/// `base_coord`: rt_measure.rs base_coordinate, from 1; 0 the mesh's own.
pub fn plan(laid: &Laid, material: usize, split: &Split, base_coord: u8, moves: Moves) -> Result<Plan, Why> {
    let m = &laid.ir.materials[material];
    let drawn: Vec<Fetch> = fetches(split).into_iter().filter(|f| varies(laid, m, f.map)).collect();
    if drawn.is_empty() {
        return Err(Why::NoPicture);
    }
    if drawn.iter().any(|f| f.warped) {
        return Err(Why::Warped);
    }
    // A mix by a vertex's alpha is no one picture only where that alpha differs across the mesh: Good Egg's marble
    // floor reads one that is 1 everywhere, and was left without its checker.
    let mut blends = [false; 2];
    for &id in &split.art[..3] {
        split.full.walk(id, &mut |n| {
            if let Node::Vertex(c, 3) = *n {
                blends[usize::from(c).min(1)] = true;
            }
        });
    }
    let art = Art { laid, m, split };
    let varying = |n: usize| {
        let (mut low, mut high) = (f64::MAX, f64::MIN);
        for s in laid.shapes_of(material) {
            for &v in &laid.posed[s].indices {
                let a = art.colours(&laid.meshes[s], v as usize)[n][3];
                (low, high) = (low.min(a), high.max(a));
            }
        }
        high - low > ALPHA_ONE
    };
    if (0..2).any(|n| blends[n] && varying(n)) {
        return Err(Why::VertexBlend);
    }
    let base = match base_coord {
        0 => SAME,
        c => matrix_of(m, c - 1).ok_or(Why::Matrix)?,
    };
    let mut base = base;
    let from_base = inverse(&base).ok_or(Why::Matrix)?;
    let mut layers = Vec::new();
    let mut sources = 0u8;
    let mut read: BTreeSet<(u8, u8)> = drawn.iter().map(|f| (f.map, f.coord)).collect();
    for &(map, coord) in &read {
        let c = m.coords.get(usize::from(coord)).ok_or(Why::NotTheMesh)?;
        match c.source {
            4 => {}
            5..=11 => return Err(Why::OtherSet),
            _ => return Err(Why::NotTheMesh),
        }
        let own = matrix_of(m, coord).ok_or(Why::Matrix)?;
        layers.push(Layer { map, coord, to: after(&own, &from_base) });
        sources |= 1u8.checked_shl(u32::from(map)).unwrap_or(0);
    }
    // A still picture: each layer's step over the picture is a ratio p/q of the first coordinate's, so q tiles of it
    // hold every layer a whole number of times. Bricks once and arrows at 0.8 of a tile: five tiles down.
    let mut tiles = [1u32; 2];
    if moves.still {
        for a in 0..2 {
            if layers.iter().any(|l| l.to[1 - a][a].abs() > 1e-3) {
                return Err(Why::Ratio);
            }
            let whole = |q: u32| layers.iter().all(|l| within(l.to[a][a] * f64::from(q), 1.0, if q == 1 { STILL_NEAR } else { NEAR_WHOLE }).is_some_and(|n| n != 0.0));
            tiles[a] = (1..=MOST_TILES).find(|&q| whole(q)).ok_or(Why::Ratio)?;
        }
        // The record says one way's tiles (slot).
        if tiles[0] > 1 && tiles[1] > 1 {
            return Err(Why::Ratio);
        }
        for a in 0..2 {
            let q = f64::from(tiles[a]);
            base[a] = base[a].map(|v| v / q);
            layers.iter_mut().for_each(|l| (0..2).for_each(|k| l.to[k][a] *= q));
        }
    }
    // A coordinate the console scales by one map's size and reads in another's: the made picture is laid without that.
    let mut sizes = BTreeMap::<u8, BTreeSet<(usize, usize)>>::new();
    let stages = (m.pixel_stage_count as usize).min(m.stages.len());
    for stage in &m.stages[..stages] {
        if let Some((p, _)) = (stage.map != 0xFF).then(|| laid.picture(m, stage.map)).flatten() {
            sizes.entry(stage.coord).or_default().insert((p.width, p.height));
        }
    }
    read.extend(base_coord.checked_sub(1).map(|c| (0, c)));
    if read.iter().any(|(_, coord)| sizes.get(coord).is_some_and(|s| s.len() > 1)) {
        return Err(Why::Shared);
    }
    // Layers that move together may move: the whole picture goes with the colour map's matrix.
    // A coordinate with no matrix in the file gets the one of its own number from a clip that writes it.
    let writes = |matrix: u32| matrix < 16 && moves.matrices >> matrix & 1 != 0;
    let place = |coord: u8| match m.coords.get(usize::from(coord)) {
        Some(c) if c.matrix != NONE => (c.source, c.matrix),
        Some(c) if writes(u32::from(coord)) => (c.source, u32::from(coord)),
        Some(c) => (c.source, NONE),
        None => (0xFF, NONE),
    };
    let moved = |coord: u8| writes(place(coord).1);
    let swapped = layers.iter().any(|l| l.map < 16 && moves.maps >> l.map & 1 != 0);
    let with_base = |coord: u8| base_coord != 0 && place(coord) == place(base_coord - 1);
    if !moves.still && (swapped || layers.iter().any(|l| moved(l.coord) && !with_base(l.coord)) || (base_coord != 0 && moved(base_coord - 1) && !layers.iter().all(|l| with_base(l.coord)))) {
        return Err(Why::Moving);
    }
    // Where the mesh runs, in the picture's coordinate.
    let (mut low, mut high) = ([f64::MAX; 2], [f64::MIN; 2]);
    for s in laid.shapes_of(material) {
        let mesh = &laid.meshes[s];
        if !mesh.has_coord(0) {
            return Err(Why::NotTheMesh);
        }
        for &v in &laid.posed[s].indices {
            let q = apply(&base, mesh.coord(v as usize, 0).map(f64::from));
            for a in 0..2 {
                (low[a], high[a]) = (low[a].min(q[a]), high[a].max(q[a]));
            }
        }
    }
    let mut wrap = [0u8; 2];
    let mut size = [4u32; 2];
    for a in 0..2 {
        // The step each layer takes along this way of the picture where it repeats with it.
        let steps: Option<Vec<[f64; 2]>> = layers
            .iter()
            .map(|l| {
                let (_, own) = laid.picture(m, l.map)?;
                let step = |k: usize| match own[k] {
                    1 => within(l.to[k][a], 1.0, if moves.still { STILL_NEAR } else { NEAR_WHOLE }),
                    2 => within(l.to[k][a], 2.0, if moves.still { STILL_NEAR } else { NEAR_WHOLE }),
                    _ => (l.to[k][a].abs() < 1e-9).then_some(0.0),
                };
                Some([step(0)?, step(1)?])
            })
            .collect();
        wrap[a] = if let Some(steps) = steps {
            // Laid at the whole number about the mesh's middle, where the two ways of laying it differ least.
            let middle = 0.5 * (low[a] + high[a]);
            for (l, step) in layers.iter_mut().zip(steps) {
                for k in 0..2 {
                    l.to[k][2] += (l.to[k][a] - step[k]) * middle;
                    l.to[k][a] = step[k];
                }
            }
            1
        } else if low[a] >= -1.0 / 64.0 && high[a] <= 1.0 + 1.0 / 64.0 {
            0
        } else {
            return Err(Why::Repeat);
        };
        for l in &layers {
            let Some((p, _)) = laid.picture(m, l.map) else { continue };
            let texels = (l.to[0][a] * p.width as f64).hypot(l.to[1][a] * p.height as f64);
            let most = if moves.still { MOST_STILL } else { MOST };
            size[a] = size[a].max((texels.ceil().clamp(1.0, f64::from(most)) as u32).next_power_of_two().min(most));
        }
    }
    Ok(Plan { layers, base, wrap, size, sources, tiles, still: moves.still })
}

/// A texture read between its four nearest texels, wrapped as it is (0 clamp, 1 repeat, 2 mirror).
fn between(p: &Picture, uv: [f64; 2], wrap: [u8; 2]) -> [f64; 4] {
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
    let x = (uv[0] * p.width as f64 - 0.5).clamp(-1e9, 1e9);
    let y = (uv[1] * p.height as f64 - 0.5).clamp(-1e9, 1e9);
    let (x0, y0) = (x.floor(), y.floor());
    let (fx, fy) = (x - x0, y - y0);
    let mut out = [0.0; 4];
    for (dy, wy) in [(0, 1.0 - fy), (1, fy)] {
        for (dx, wx) in [(0, 1.0 - fx), (1, fx)] {
            let weight = wx * wy;
            if weight <= 1e-9 {
                continue;
            }
            let at = place(y0 as i64 + dy, p.height, wrap[1]) * p.width + place(x0 as i64 + dx, p.width, wrap[0]);
            let t = p.texels.get(at).copied().unwrap_or([255; 4]);
            (0..4).for_each(|c| out[c] += f64::from(t[c]) / 255.0 * weight);
        }
    }
    out
}

impl Plan {
    /// The record's word for the picture, its map number left 0. A way spanning several tiles of the coordinate says
    /// wrap 3, and the coordinate's bits how many, less one (rt_shade.hlsli rt_map reads it over that many).
    pub fn slot(&self) -> u32 {
        let (mut wrap, mut tiles) = (self.wrap, 1);
        for a in 0..2 {
            if self.tiles[a] > 1 {
                (wrap[a], tiles) = (3, self.tiles[a]);
            }
        }
        super::super::materials_table::texture_slot(0, (tiles - 1) as u8, wrap)
    }

    /// Where on the picture a point of a shape lies.
    pub fn place(&self, laid: &Laid, shape: usize, at: &At) -> [f64; 2] {
        let mesh = &laid.meshes[shape];
        let mut uv = [0.0; 2];
        for (&v, share) in at.corner.iter().zip(at.share) {
            let own = mesh.coord(v, 0);
            uv = [uv[0] + f64::from(own[0]) * share, uv[1] + f64::from(own[1]) * share];
        }
        apply(&self.base, uv)
    }

    /// The art at a mesh point as the picture holds it: each layer read where the picture laid it, with the point's own
    /// vertex colours. A still picture's record is fitted to this: held to the art as drawn, whose layers it moved, the
    /// fit matched arrows against bricks and flattened the wall.
    pub fn seen(&self, art: &Art, shape: usize, at: &At, swap: Option<(u32, &Picture)>) -> ([f64; 4], [f64; 3]) {
        let mut vertex = [[0.0; 4]; 2];
        for (&v, share) in at.corner.iter().zip(at.share) {
            let own = art.colours(&art.laid.meshes[shape], v);
            for n in 0..2 {
                for c in 0..4 {
                    vertex[n][c] += own[n][c] * share;
                }
            }
        }
        // Where the picture holds the point: a repeating picture's one tile.
        let mut q = self.place(art.laid, shape, at);
        for a in 0..2 {
            q[a] = if self.wrap[a] == 1 { q[a].rem_euclid(1.0) } else { q[a].clamp(0.0, 1.0) };
        }
        let maps = |f: Fetch| -> [f64; 4] {
            let Some((own, wrap)) = art.laid.picture(art.m, f.map) else { return [1.0; 4] };
            let own = swap.filter(|s| art.m.textures.get(usize::from(f.map)) == Some(&s.0)).map_or(own, |s| s.1);
            match self.layers.iter().find(|l| (l.map, l.coord) == (f.map, f.coord)) {
                Some(l) => between(own, apply(&l.to, q), wrap),
                None => own.mean,
            }
        };
        art.sample(&maps, vertex)
    }

    /// The picture: the art's colour over `over` (CleanMaterial's), with its hue kept where the surface is lit; the
    /// vertex colours white, so that a record still takes the mesh's own, their alpha its mean. `swap`: a texture whose
    /// painted light was taken out (Art::shown_with). `cut`: the map the record's alpha came from before the picture,
    /// which its cover and its cooked cut-outs were decided by; None: the art's own alpha.
    pub fn draw(&self, art: &Art, material: usize, over: f64, lit: bool, swap: Option<(u32, &Picture)>, cut: Option<u8>) -> Vec<[u8; 4]> {
        let (points, _) = art.points(material, 64);
        let mut vertex = [[1.0f64; 4]; 2];
        for (n, v) in vertex.iter_mut().enumerate() {
            let sum: f64 = points.iter().map(|(s, at)| at.corner.iter().zip(at.share).map(|(&c, w)| art.colours(&art.laid.meshes[*s], c)[n][3] * w).sum::<f64>()).sum();
            v[3] = if points.is_empty() { 1.0 } else { sum / points.len() as f64 };
        }
        // Its layers without their dither (undither.rs); a cleaned one's texels are the drawn ones times its paint's gain, so
        // what the dither gave each is out of them by the same share.
        let clean: BTreeMap<u8, Picture> = self
            .layers
            .iter()
            .filter_map(|l| {
                let (own, _) = art.laid.picture(art.m, l.map)?;
                let clean = art.laid.undithered(art.m, l.map)?;
                let texels = match swap.filter(|s| art.m.textures.get(usize::from(l.map)) == Some(&s.0)) {
                    Some((_, swap)) => {
                        let share = |t: &[u8; 4], c: &[u8; 4], d: &[u8; 4], k: usize| {
                            if d[k] == 0 { t[k] } else { (f32::from(t[k]) * f32::from(c[k]) / f32::from(d[k])).round().min(255.0) as u8 }
                        };
                        swap.texels.iter().zip(&clean.picture.texels).zip(&own.texels).map(|((t, c), d)| [share(t, c, d, 0), share(t, c, d, 1), share(t, c, d, 2), t[3]]).collect()
                    }
                    None => clean.picture.texels.clone(),
                };
                Some((l.map, Picture::new(own.width, own.height, texels)))
            })
            .collect();
        let [w, h] = self.size.map(|v| v as usize);
        let mut out = Vec::with_capacity(w * h);
        for y in 0..h {
            for x in 0..w {
                let q = [(x as f64 + 0.5) / w as f64, (y as f64 + 0.5) / h as f64];
                let maps = |f: Fetch| -> [f64; 4] {
                    let Some((own, wrap)) = art.laid.picture(art.m, f.map) else { return [1.0; 4] };
                    let own = swap.filter(|s| art.m.textures.get(usize::from(f.map)) == Some(&s.0)).map_or(own, |s| s.1);
                    let own = clean.get(&f.map).unwrap_or(own);
                    match self.layers.iter().find(|l| (l.map, l.coord) == (f.map, f.coord)) {
                        Some(l) => between(own, apply(&l.to, q), wrap),
                        // A map that is one colour (or read for the light alone): the same wherever it is read.
                        None => own.mean,
                    }
                };
                let (held, open) = art.sample(&maps, vertex);
                let rgb = [held[0], held[1], held[2]];
                let rgb = if lit { art_split::hue_kept(rgb, open) } else { rgb };
                let byte = |v: f64| (v.clamp(0.0, 1.0) * 255.0).round() as u8;
                let alpha = self.layers.iter().find(|l| Some(l.map) == cut).map_or(held[3], |l| maps(Fetch { map: l.map, coord: l.coord, warped: false, channel: 3 })[3]);
                out.push([byte(rgb[0] / over), byte(rgb[1] / over), byte(rgb[2] / over), byte(alpha)]);
            }
        }
        out
    }
}

/// How far the cleaned texels are from the drawn ones over a material's surface: the mean difference in linear light over
/// the drawn mean.
pub fn cleaned_apart(art: &Art, material: usize, swap: (u32, &Picture)) -> f64 {
    let (points, _) = art.points(material, 1024);
    let (mut apart, mut whole) = (0.0, 0.0);
    for (shape, at) in &points {
        let light = |v: [f64; 4]| [v[0], v[1], v[2]].map(|c| srgb_to_linear(c.clamp(0.0, 1.0)));
        let (was, is) = (light(art.shown(*shape, at, false).0), light(art.shown_with(*shape, at, false, Some(swap)).0));
        apart += luma(std::array::from_fn(|k| (was[k] - is[k]).abs()));
        whole += luma(was);
    }
    apart / whole.max(1e-9)
}

#[cfg(test)]
mod tests {
    use super::super::super::art_split;
    use super::super::super::model_ir::{plain_texture, ArraysIr, CoordIr, CoordMatrixIr, Corner, GroupIr, ModelIr, ShapeIr, StageIr, ATTR_COLOR0, ATTR_NORMAL};
    use super::super::super::texture::{cook, Format, Image};
    use super::super::{colour_of, colour_over, held_stops, FinishedMap, Made};
    use super::*;

    const SIDE: usize = 8;

    /// An RGBA8 texture of grey texels, `value` of each.
    fn grey(value: &dyn Fn(usize, usize) -> u8) -> Vec<u8> {
        // Rgba8 on the disc: 4 x 4 blocks of 64 bytes, a texel's alpha and red first (32 bytes), then green and blue.
        let mut data = Vec::new();
        for by in 0..SIDE / 4 {
            for bx in 0..SIDE / 4 {
                for part in 0..2 {
                    for (tx, ty) in (0..16).map(|n| (n % 4, n / 4)) {
                        let v = value(bx * 4 + tx, by * 4 + ty);
                        data.extend_from_slice(&if part == 0 { [255, v] } else { [v, v] });
                    }
                }
            }
        }
        cook(&Image { format: Format::Rgba8, width: SIDE as u32, height: SIDE as u32, levels: 1, data: &data, palette: None }).unwrap()
    }

    /// A square over `across` tiles of its first coordinate whose art is two pictures: map 0 (brighter to the right) by
    /// the mesh's coordinate, times map 1 (brighter downward) by the same coordinate through `scale`.
    fn square(across: f32, scale: f32) -> ModelIr {
        let mut m = MaterialIr { name: "Wall_v".into(), textures: vec![0, 1], pixel_stage_count: 2, swaps: [[0, 1, 2, 3]; 4], alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        let stage = |map, coord, color_in| StageIr { map, coord, channel: 0xFF, color_in, alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, ..Default::default() };
        m.stages = vec![stage(0, 0, [15, 15, 15, 8]), stage(1, 1, [15, 8, 0, 15])];
        m.coords = vec![CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 1, source: 4, matrix: 0 }];
        m.matrices = vec![CoordMatrixIr { slot: 0, projection: 0, info: 0, center: [0.0; 3], scale: [scale; 2], rotation: 0.0, translation: [0.0; 2], effect: [[0.0; 4]; 4] }];
        let mut arrays = ArraysIr { coords: vec![Vec::new()], ..Default::default() };
        let mut group = GroupIr { attributes: ATTR_NORMAL, coordinates: vec![true], use_table: vec![0], ..Default::default() };
        for (n, (x, y)) in [(0.0f32, 0.0f32), (1.0, 0.0), (0.0, 1.0), (1.0, 1.0)].into_iter().enumerate() {
            arrays.positions.push([x * 100.0, 0.0, y * 100.0]);
            arrays.normals.push([0.0, 1.0, 0.0]);
            // Inside the tile: at its edge a picture that repeats mixes its two sides.
            arrays.coords[0].push([(0.125 + 0.75 * x) * across, (0.125 + 0.75 * y) * across]);
            arrays.colors[0].push(u32::MAX);
            group.corners.push(Corner { position: n as u32, normal: n as u32, tangent: 0, binormal: 0, color: [n as u32, 0], coord: vec![n as u32], matrix: 0, texture_matrix: Vec::new() });
        }
        group.indices = vec![0, 2, 1, 1, 2, 3];
        let mut ir = ModelIr { arrays, draw_matrices: vec![(0, 0)], ..Default::default() };
        ir.materials.push(m);
        for name in ["across", "down"] {
            let mut texture = plain_texture(name.into(), SIDE as u32, SIDE as u32, 0);
            (texture.wrap_s, texture.wrap_t) = (1, 1);
            ir.textures.push(texture);
        }
        ir.textures[1].record = 1;
        ir.records.push(grey(&|x, _| 64 + 24 * x as u8));
        ir.records.push(grey(&|_, y| 64 + 24 * y as u8));
        ir.shapes.push(ShapeIr { groups: vec![group], material: 0, ..Default::default() });
        ir
    }

    /// The record of a finished picture holds the art that one of its two maps leaves out.
    #[test]
    fn two_layers_are_one_picture_and_the_record_holds_it() {
        let ir = square(1.0, 2.0);
        let laid = Laid::new(&ir).unwrap();
        let split = art_split::split(&ir.materials[0]).unwrap();
        let art = Art { laid: &laid, m: &ir.materials[0], split: &split };
        let plan = plan(&laid, 0, &split, 0, Moves::default()).unwrap();
        assert_eq!((plan.size, plan.wrap, plan.sources), ([16, 16], [1, 1], 3), "the second map twice over the repeat both share");
        let texels = plan.draw(&art, 0, 1.0, true, None, None);
        let at = |x: usize, y: usize| i32::from(texels[y * 16 + x][0]);
        assert!(at(12, 3) > at(3, 3) + 40, "the first map brightens to the right: {} {}", at(3, 3), at(12, 3));
        assert!(at(5, 6) > at(5, 1) + 30 && (at(5, 6) - at(5, 14)).abs() <= 2, "the second brightens downward, twice over: {} {} {}", at(5, 1), at(5, 6), at(5, 14));
        let picture = Picture::new(16, 16, texels);
        let plain = colour_of(&art, 0, 0.0, 1.0, true, true, true);
        let source = FinishedMap { plan: &plan, picture: &picture, swap: None };
        let made = colour_over(&art, &[], 0, 0.0, 1.0, true, true, true, Some(&source));
        assert!(plain.fit.off > 0.2 && made.fit.off < 0.25 * plain.fit.off && made.fit.map, "one map of the two is off {:.3}, the picture {:.3}", plain.fit.off, made.fit.off);
    }

    #[test]
    fn what_no_one_picture_holds_is_left() {
        let why = |ir: &ModelIr, moves: Moves| {
            let laid = Laid::new(ir).unwrap();
            let split = art_split::split(&ir.materials[0]).unwrap();
            plan(&laid, 0, &split, 0, moves).err()
        };
        assert_eq!(why(&square(3.0, 1.5), Moves::default()), Some(Why::Repeat), "one and a half tiles a tile, past the picture");
        assert_eq!(why(&square(3.0, 1.97), Moves::default()), None, "near enough two tiles a tile: laid at two");
        assert_eq!(why(&square(1.0, 1.5), Moves::default()), None, "the same within one tile: the picture stops at its edges");
        assert_eq!(why(&square(1.0, 2.0), Moves { matrices: 1, maps: 0, still: false }), Some(Why::Moving), "one layer scrolls over the other");
        assert_eq!(why(&square(1.0, 2.0), Moves { matrices: 0, maps: 2, still: false }), Some(Why::Moving), "a layer's texture is swapped");
        let mut own = square(1.0, 2.0);
        (own.materials[0].coords[1].matrix, own.materials[0].matrices[0].slot) = (1, 1);
        assert_eq!(why(&own, Moves::default()), None);
        assert_eq!(why(&own, Moves { matrices: 1, maps: 0, still: false }), Some(Why::Moving), "a clip gives the first layer's coordinate a matrix");
        let mut second = square(1.0, 2.0);
        second.materials[0].coords[1].source = 5;
        assert_eq!(why(&second, Moves::default()), Some(Why::OtherSet));
        // Times the vertex's alpha: one number over the mesh is no hindrance, a painted blend is.
        let mut mixed = square(1.0, 2.0);
        mixed.shapes[0].groups[0].attributes |= ATTR_COLOR0;
        let m = &mut mixed.materials[0];
        (m.channel_count, m.channels[1].material_source, m.pixel_stage_count) = (1, 1, 3);
        m.stages.push(StageIr { map: 0xFF, coord: 0xFF, channel: 4, color_in: [15, 0, 11, 15], alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        assert_eq!(why(&mixed, Moves::default()), None, "one alpha at every corner");
        mixed.arrays.colors[0][0] = 0xFFFF_FF40;
        assert_eq!(why(&mixed, Moves::default()), Some(Why::VertexBlend));
    }

    /// A still picture holds a layer that scrolls at 0.8 of the other's step: five tiles down hold both, four times
    /// and five.
    #[test]
    fn a_still_picture_spans_the_tiles_its_layers_need() {
        let mut ir = square(4.0, 1.0);
        ir.materials[0].matrices[0].scale = [1.0, 0.8];
        let laid = Laid::new(&ir).unwrap();
        let split = art_split::split(&ir.materials[0]).unwrap();
        let art = Art { laid: &laid, m: &ir.materials[0], split: &split };
        let scrolls = Moves { matrices: 1, maps: 0, still: false };
        assert!(plan(&laid, 0, &split, 0, scrolls).is_err(), "without the row's key no one picture holds it");
        let plan = plan(&laid, 0, &split, 0, Moves { matrices: 1, maps: 0, still: true }).unwrap();
        assert_eq!((plan.tiles, plan.size, plan.wrap), ([1, 5], [8, 64], [1, 1]));
        assert_eq!(plan.slot(), super::super::super::materials_table::texture_slot(0, 4, [1, 3]));
        let texels = plan.draw(&art, 0, 1.0, true, None, None);
        let at = |x: usize, y: usize| i32::from(texels[y * 8 + x][0]);
        // Across: the first map, once. Down: the second, four times over the picture's five tiles.
        assert!(at(6, 13) > at(1, 13) + 40, "the first map brightens to the right: {} {}", at(1, 13), at(6, 13));
        assert!(at(5, 13) > at(5, 2) + 30, "the second brightens downward: {} {}", at(5, 2), at(5, 13));
        assert!((at(5, 13) - at(5, 29)).abs() <= 2 && (at(5, 2) - at(5, 50)).abs() <= 2, "four times over: {} {}", at(5, 13), at(5, 29));
        // A tenth over (Dark Matter Plant's green wall, arrows 1.1 by 1.1 over its bricks) is laid at one tile.
        ir.materials[0].matrices[0].scale = [1.1, 1.1];
        let laid = Laid::new(&ir).unwrap();
        let art = art_split::split(&ir.materials[0]).unwrap();
        let near = super::plan(&laid, 0, &art, 0, Moves { matrices: 1, maps: 0, still: true }).unwrap();
        assert_eq!((near.tiles, near.wrap), ([1, 1], [1, 1]));
        // Its record is the picture's: fitted to the art as drawn, a tenth off, the fit would answer the shift.
        let mut near = near;
        near.size = [64, 64];
        let drawn = Art { laid: &laid, m: &ir.materials[0], split: &art };
        let picture = Picture::new(64, 64, near.draw(&drawn, 0, 1.0, true, None, None));
        let off = |plan: &Plan| {
            let made = FinishedMap { plan, picture: &picture, swap: None };
            colour_over(&drawn, &[], 0, 0.0, 1.0, true, true, true, Some(&made)).fit.off
        };
        let still = off(&near);
        near.still = false;
        let moved = off(&near);
        assert!(still < 0.05 && moved > 3.0 * still, "the record holds the still picture: off by {still}, {moved} as drawn");
    }

    /// Paint in a map that the finished picture already lacks is not taken out again at the corners.
    #[test]
    fn a_maps_paint_gains_stand_only_where_the_map_is_read() {
        let ir = square(1.0, 2.0);
        let made = |texture: u32, vertex: bool| {
            let mut surface = super::super::super::materials_table::Surface::default();
            surface.texture[0] = texture;
            surface.art.vertex_on_map = vertex;
            vec![Made { material: 0, signature: 0, surface, maps: [None; 4], height: None, fit: super::super::Fit { off: 0.0, map: true, vertex }, painted: false, shines: false }]
        };
        let kept = |made: &[Made], done: &[u32]| {
            let mut stops = vec![vec![1.0; 4]];
            held_stops(&ir, made, &done.iter().copied().collect(), &[], &mut stops);
            !stops[0].is_empty()
        };
        assert!(kept(&made(0, false), &[]), "paint in a map, taken out at the corners whatever the record's vertex colour");
        assert!(!kept(&made(0, false), &[0]), "paint already out of the finished picture");
        assert!(!kept(&made(super::super::super::materials_table::NO_TEXTURE, false), &[]), "a flat colour holds no map's paint");
        let mut metal = made(0, false);
        metal[0].surface.f0_from_art = true;
        assert!(!kept(&metal, &[]), "a metal's picture is its reflectance");
    }
}
