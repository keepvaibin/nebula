//! A map's painted light. Some of the game's surfaces carry their light in a map and not in a vertex colour: a planet's
//! own texture, unwrapped over the mesh, painted with a bright top and a dark underside. It comes out of the map's
//! texels, by the same fit as a vertex colour's (debake.rs), and every material of a model is cleaned here (`clean_model`).

use super::debake::{self, luma, srgb_to_linear};
use super::hit_record;
use super::limits::NONE;
use super::model_ir::{MaterialIr, ModelIr};
use super::model_write::MeshStreams;
use super::art_split::{self, Atom, Fetch, Inputs, Row, Split};
use super::texture;
use std::collections::{BTreeMap, BTreeSet};

/// Whether the stages read the corner colour one channel at a time, each as a whole colour (a swap table such as rrra):
/// the channel is a mask the art places (which sand stands where, how dark a pit goes), not light painted over the
/// surface, and nothing is taken out of it. Dusty Dune's pits were lifted six times over and lost their dark middle.
pub fn corner_mask(m: &MaterialIr) -> bool {
    let reads = m.stages.iter().take(m.pixel_stage_count as usize).filter(|s| matches!(s.channel, 4 | 5) && s.color_in.contains(&10));
    let mut any = false;
    for s in reads {
        let table = m.swaps[usize::from(s.raster_swap) & 3];
        if table[0] != table[1] || table[1] != table[2] {
            return false;
        }
        any = true;
    }
    any
}

/// Whether a material's meshes may hold painted light in their first map alone: no colour channel's rgb lit, opaque
/// (what is added to the picture behind it is a glow, and a glow's colour is its light), its vertex colour unread (and
/// not one that is painted light), and a stage with a map and a coordinate.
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

// ---- A map's own light, taken out of its texels --------------------------------------------------------------------
//
// The other half of debake.rs's split: a surface the game draws with no light holds it in its map. The mesh's
// bind normals are laid into the map through its unwrapping; where the islands of the map each face one way, the same
// fit that cleans a vertex colour cleans the texels, and what comes out is an albedo map, not a gain: filters, mips and
// a texture pack read one clean picture. A map whose texels lie on faces that look different ways is a pattern, and
// its light cannot have been painted for one of them: it is left as it is.

/// The fewest places of a map its light is fitted to.
const FIT_LEAST: usize = 16;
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
    /// What it holds: its size and texels, whatever file or name it came from, and whatever form a device's GPU samples it
    /// in (texture::surface_hash).
    pub hash: u64,
    /// Whether it is a ramp (place_light.rs ramp_of), found once: the art asks at every point it is read at.
    pub ramp: bool,
}

impl Picture {
    pub fn new(width: usize, height: usize, texels: Vec<[u8; 4]>) -> Picture {
        let mut sum = [0.0f64; 4];
        for t in &texels {
            for (s, &v) in sum.iter_mut().zip(t) {
                *s += f64::from(v) / 255.0;
            }
        }
        let n = texels.len().max(1) as f64;
        let ramp = super::place_light::ramp_of(width, height, &texels);
        Picture { width, height, mean: sum.map(|s| s / n), hash: texture::texels_hash(width as u32, height as u32, &texels), ramp, texels }
    }
    /// Whether it is a picture: one colour throughout is none (a dummy the game binds where a stage wants a map).
    pub fn varies(&self) -> bool {
        let (mut low, mut high) = ([255u8; 3], [0u8; 3]);
        for t in &self.texels {
            for k in 0..3 {
                (low[k], high[k]) = (low[k].min(t[k]), high[k].max(t[k]));
            }
        }
        (0..3).any(|k| high[k] > low[k].saturating_add(2))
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
            .map(|t| {
                let (w, h, texels) = texture::record_level0(ir.records.get(t.record)?)?;
                let own = Picture::new(w as usize, h as usize, texels);
                Some(Picture { hash: ir.record_hashes.get(t.record).copied().unwrap_or(own.hash), ..own })
            })
            .collect();
        let mut meshes = ir.shapes.iter().map(|s| super::model_write::flatten(&ir.arrays, s, None)).collect::<anyhow::Result<Vec<_>>>()?;
        super::place_light::lay(ir, &mut meshes, &ir.draw_matrices);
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

    /// A material's picture without its dither (undither.rs); None where it has none.
    pub fn undithered(&self, m: &MaterialIr, map: u8) -> Option<std::sync::Arc<super::undither::Clean>> {
        let t = self.ir.textures.get(*m.textures.get(usize::from(map))? as usize)?;
        super::undither::of(self.ir.records.get(t.record)?, [t.wrap_s, t.wrap_t])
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
            0 if super::place_light::laid(self.m).is_some_and(|l| l.0 == coord) && mesh.has_coord(0) => of(&|v| mesh.coord(v, 0).map(f64::from)),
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
        self.shown(shape, at, neutral).0
    }

    /// The colour of a thing that is lit: `show`'s brightness, its hue from before the console's clamp (hue_kept).
    pub fn surface(&self, shape: usize, at: &At, neutral: bool) -> [f64; 3] {
        let (held, open) = self.shown(shape, at, neutral);
        art_split::hue_kept(three(held), open)
    }

    /// `show`, and its colour before the last clamp.
    pub fn shown(&self, shape: usize, at: &At, neutral: bool) -> ([f64; 4], [f64; 3]) {
        self.shown_with(shape, at, neutral, None)
    }

    /// `shown` with one texture's texels changed (a map with its painted light taken out): `swap` is its number in the
    /// model and the texels in its place.
    pub fn shown_with(&self, shape: usize, at: &At, neutral: bool, swap: Option<(u32, &Picture)>) -> ([f64; 4], [f64; 3]) {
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
                Some((p, _)) if super::place_light::is_no_colour(self, p, f) => [0.0, 0.0, 0.0, p.mean[3]],
                Some((p, _)) if neutral => {
                    let grey = luma([p.mean[0], p.mean[1], p.mean[2]]);
                    [grey, grey, grey, p.mean[3]]
                }
                Some((p, wrap)) => {
                    let p = swap.filter(|s| self.m.textures.get(usize::from(f.map)) == Some(&s.0)).map_or(p, |s| s.1);
                    p.at(self.coordinate(shape, f.coord, at), wrap)
                }
                None => [1.0; 4],
            }
        };
        self.sample(&maps, vertex)
    }

    /// The art with each map read as `maps` gives it and `vertex` for the two vertex colours: `shown`'s two colours.
    pub fn sample(&self, maps: &dyn Fn(Fetch) -> [f64; 4], vertex: [[f64; 4]; 2]) -> ([f64; 4], [f64; 3]) {
        let ramp = |map: u8| -> [f64; 4] {
            self.laid.picture(self.m, map).map_or([1.0; 4], |(p, _)| {
                let top = p.texels.iter().max_by_key(|t| u32::from(t[0]) + u32::from(t[1]) + u32::from(t[2])).copied().unwrap_or([255; 4]);
                top.map(|v| f64::from(v) / 255.0)
            })
        };
        let inputs = ArtAt { m: self.m, maps, ramp: &ramp, vertex };
        let taken = self.split.taken(&inputs);
        let (mut held, mut open) = (self.split.art.map(|id| self.split.full.run(id, &inputs)), three(self.split.art).map(|id| self.split.full.run_open(id, &inputs)));
        for c in 0..3 {
            if taken[c] != 0.0 {
                (held[c], open[c]) = ((held[c] + taken[c]).max(0.0), (open[c] + taken[c]).max(0.0));
            }
        }
        (held, open)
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
    /// The stops taken back from every corner's gain where its level took the maps past white (level_held).
    pub held: f64,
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

/// `vertex_stops` of a model the surfaces' tables do not know (a mod's): every material whose vertex colour or map may be
/// painted light cleaned as the game's are, its mean albedo held to no substance's range.
pub fn own_stops(ir: &ModelIr) -> Vec<Vec<f64>> {
    let may = |m: &MaterialIr| debake::debakes(m) || (ir.pbr.is_empty() && debakes_map(m));
    let none = || vec![Vec::new(); ir.shapes.len()];
    if !ir.materials.iter().any(may) {
        return none();
    }
    let Ok(laid) = Laid::new(ir) else { return none() };
    let splits: Vec<Option<Split>> = ir.materials.iter().map(|m| art_split::split(m).ok()).collect();
    vertex_stops(ir.shapes.len(), &clean_model(&laid, &splits, &|i| may(&ir.materials[i]).then_some([0.02, 0.9])))
}

/// Points a material's means are taken over.
const MEAN_POINTS: usize = 2048;
/// No channel of a debaked albedo over this (substances.tsv: no surface sends back more than 0.90 of any colour).
const ALBEDO_CHANNEL_MOST: f64 = 0.90;
/// The share of a material's drawn area that a lift may carry past ALBEDO_CHANNEL_MOST: a level chosen by the mean of a
/// dark material lifted its small bright parts far past white (quicksand2dplanet/lambert6_v by 8.75).
const PAST_SHARE: f64 = 0.02;

fn three<T: Copy>(v: [T; 4]) -> [T; 3] {
    [v[0], v[1], v[2]]
}

fn linear3(c: [f64; 3], over: f64) -> [f64; 3] {
    c.map(|v| srgb_to_linear((v / over).clamp(0.0, 1.0)))
}

/// What the last `clean_model` on this thread gave each material: its cleaned map's texels (by texture number), its
/// level and how far past white it goes. The finished pictures (pbr_pack.rs Gathered::model) are made from them right
/// after the surfaces are, without cleaning every map a second time.
pub type Kept = Vec<(Option<(u32, Vec<[u8; 4]>)>, f64, f64)>;

thread_local! {
    static KEPT: std::cell::RefCell<Kept> = const { std::cell::RefCell::new(Vec::new()) };
}

pub fn kept() -> Kept {
    KEPT.with(|k| std::mem::take(&mut *k.borrow_mut()))
}

/// A material's level as a gain, held where it lifts: no more than takes the brightest PAST_SHARE of its area past
/// ALBEDO_CHANNEL_MOST. A gain that darkens, and a material whose bright parts are there already, are left.
fn lift_held(gain: f64, shown: &[[f64; 3]]) -> f64 {
    let bright = bright_of(shown);
    if gain <= 1.0 || bright <= 0.0 { gain } else { gain.min((ALBEDO_CHANNEL_MOST / bright).max(1.0)) }
}

/// What the brightest PAST_SHARE of the points reach, their strongest channel.
fn bright_of(shown: &[[f64; 3]]) -> f64 {
    let mut tops: Vec<f64> = shown.iter().map(|c| c[0].max(c[1]).max(c[2])).collect();
    tops.sort_by(f64::total_cmp);
    tops.get(((tops.len() as f64 * (1.0 - PAST_SHARE)) as usize).min(tops.len().saturating_sub(1))).copied().unwrap_or(0.0)
}

/// The corners' gains carry a level as well as the light taken out: debake::level lifts every corner of a material that
/// is darker than its substance keeps, by the mean of its paint, which sees the maps as one grey. Where that lift takes
/// the bright parts of its maps past white, it is taken back that far: the part every corner is lifted by (the least of
/// the gains), never the light's own removal. Returns the stops taken back.
fn level_held(shapes: &mut [(usize, Vec<f64>, Vec<f64>)], shown: &mut [[f64; 3]]) -> f64 {
    let least = shapes.iter().flat_map(|s| s.1.iter().copied()).fold(debake::STOPS, f64::min);
    let back = (bright_of(shown) / ALBEDO_CHANNEL_MOST).log2().min(least);
    if back.is_nan() || back <= 0.0 {
        return 0.0;
    }
    shapes.iter_mut().for_each(|s| s.1.iter_mut().for_each(|g| *g -= back));
    let gain = 2f64.powf(-back);
    shown.iter_mut().for_each(|c| *c = c.map(|v| v * gain));
    back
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
    let cleaned: Vec<CleanMaterial> = laid.ir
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
                held: 0.0,
                over: 1.0,
                painted: [0.0; 3],
                albedo: [0.0; 3],
                varies: false,
            };
            let Some(split) = splits.get(i).and_then(Option::as_ref) else { return out };
            let art = Art { laid, m, split };
            let (points, _) = art.points(i, MEAN_POINTS);
            let lit = range(i);
            // Art that is light keeps the console's white-hot clamp; a surface keeps its hue.
            let at_point = |shape: usize, at: &At, neutral: bool| if lit.is_some() { art.surface(shape, at, neutral) } else { three(art.show(shape, at, neutral)) };
            let mut shown: Vec<[f64; 3]> = points.iter().map(|(shape, at)| at_point(*shape, at, false)).collect();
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
            let Some(range) = lit else { return out };
            // The range is of the luminance alone, the colour scaled whole (its hue and saturation kept), no channel over
            // ALBEDO_CHANNEL_MOST. Its strongest channel held to the luminance's top as well held a saturated colour's
            // luminance well under a grey one's of the same range: Beach Bowl's and Honeyhive's grass, sand and wood dull
            // beside the game's (owner 12-17).
            out.how = How::Plain;
            if has_paint && corner_mask(m) {
                out.how = How::Vertex(debake::Cleaned::Even);
            } else if has_paint {
                out.how = How::Vertex(debake::Cleaned::Even);
                for shape in laid.shapes_of(i) {
                    let posed = &laid.posed[shape];
                    if posed.positions.is_empty() {
                        continue;
                    }
                    let neutral: Vec<[f64; 3]> = (0..posed.positions.len()).map(|v| at_point(shape, &Art::at_vertex(v), true)).collect();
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
                out.held = level_held(&mut out.shapes, &mut shown);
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
                let gain = lift_held((light.clamp(range[0], range[1]) / light).min(ALBEDO_CHANNEL_MOST / strongest), &shown);
                out.level = gain.log2();
                out.albedo = out.albedo.map(|v| v * gain);
            }
            out
        })
        .collect();
    KEPT.with(|k| *k.borrow_mut() = cleaned.iter().map(|c| (c.map.clone(), c.level, c.over)).collect());
    cleaned
}

#[cfg(test)]
mod tests {
    use super::super::model_ir::{ArraysIr, CoordIr, Corner, GroupIr, MaterialIr, ModelIr, ShapeIr, StageIr, ATTR_COLOR0, ATTR_NORMAL};
    use super::super::texture::{cook, Format, Image};
    use super::*;

    const SIDE: usize = 64;

    /// A grey opaque record of SIDE a side whose texel (x, y) is `value(x, y)`.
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

    /// A ball of radius 100 as a model has it, unwrapped over one tile (u round, v from pole to pole) that its material
    /// draws and nothing else. `paint`: a vertex colour by the normal, which the material then reads as its light.
    fn ball(rings: usize, segments: usize, map: &dyn Fn(f64) -> f64, paint: Option<&dyn Fn([f64; 3]) -> f64>) -> ModelIr {
        let byte = |v: f64| (255.0 * v).round() as u8;
        let mut m = MaterialIr { name: "Ground_m".into(), channel_count: 1, textures: vec![0], pixel_stage_count: 1, swaps: [[0, 1, 2, 3]; 4], alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        m.channels[0].material_source = u8::from(paint.is_some());
        let last = StageIr { coord: 0, map: 0, channel: if paint.is_some() { 4 } else { 0xFF }, ..Default::default() };
        m.stages.push(StageIr { color_in: if paint.is_some() { [15, 8, 10, 15] } else { [15, 15, 15, 8] }, alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, ..last });
        m.coords.push(CoordIr { kind: 1, source: 4, matrix: NONE });
        let mut arrays = ArraysIr { coords: vec![Vec::new()], ..Default::default() };
        let mut group = GroupIr { attributes: ATTR_NORMAL | if paint.is_some() { ATTR_COLOR0 } else { 0 }, coordinates: vec![true], use_table: vec![0], ..Default::default() };
        for r in 0..=rings {
            let theta = std::f64::consts::PI * r as f64 / rings as f64;
            for k in 0..=segments {
                let phi = 2.0 * std::f64::consts::PI * k as f64 / segments as f64;
                let n = [theta.sin() * phi.cos(), theta.cos(), theta.sin() * phi.sin()];
                let at = arrays.positions.len() as u32;
                arrays.positions.push(n.map(|x| (100.0 * x) as f32));
                arrays.normals.push(n.map(|x| x as f32));
                arrays.coords[0].push([k as f32 / segments as f32, r as f32 / rings as f32]);
                let v = u32::from(byte(paint.map_or(1.0, |p| p(n))));
                arrays.colors[0].push(v << 24 | v << 16 | v << 8 | 255);
                group.corners.push(Corner { position: at, normal: at, tangent: 0, binormal: 0, color: [at, 0], coord: vec![at], matrix: 0, texture_matrix: Vec::new() });
            }
        }
        let wide = segments + 1;
        for r in 0..rings {
            for k in 0..segments {
                let (a, b) = ((r * wide + k) as u32, (r * wide + k + 1) as u32);
                group.indices.extend_from_slice(&[a, a + wide as u32, b, b, a + wide as u32, b + wide as u32]);
            }
        }
        let mut ir = ModelIr { arrays, draw_matrices: vec![(0, 0)], ..Default::default() };
        ir.materials.push(m);
        let mut texture = super::super::model_ir::plain_texture("t".into(), SIDE as u32, SIDE as u32, 0);
        (texture.wrap_s, texture.wrap_t) = (0, 0);
        ir.textures.push(texture);
        ir.records.push(record_of(&|_, y| byte(map((std::f64::consts::PI * (y as f64 + 0.5) / SIDE as f64).cos()))));
        ir.shapes.push(ShapeIr { groups: vec![group], material: 0, ..Default::default() });
        ir
    }

    /// The light of a painted sun from above, in the disc's own encoding.
    fn sun(up: f64) -> f64 {
        0.35 + 0.5 * up.max(0.0)
    }

    /// A ball's stops at the height `up` (1 its top, -1 its bottom), of the vertex nearest it.
    fn at(ir: &ModelIr, stops: &[Vec<f64>], up: f64) -> f64 {
        let mesh = super::super::model_write::flatten(&ir.arrays, &ir.shapes[0], None).unwrap();
        assert_eq!((stops.len(), stops[0].len()), (1, mesh.positions.len()), "a gain a vertex");
        let off = |v: &usize| (f64::from(mesh.normals[*v][1]) - up).abs();
        stops[0][(0..mesh.positions.len()).min_by(|a, b| off(a).total_cmp(&off(b))).unwrap()]
    }

    /// What a mod's model is cooked with: its paint's light taken out whole, whether the mesh or its map held it, and
    /// nothing taken where the model says its colour is its own.
    #[test]
    fn a_model_no_table_knows_is_cleaned_as_the_games_are() {
        // The sun is 2.8 stops from the top to the underside.
        for ir in [ball(12, 16, &|_| 0.7, Some(&|n| sun(n[1]))), ball(12, 16, &sun, None)] {
            let stops = own_stops(&ir);
            let clean = |up: f64| srgb_to_linear(sun(up)) * 2f64.powf(at(&ir, &stops, up));
            let (top, side, bottom) = (clean(1.0), clean(0.0), clean(-1.0));
            assert!((bottom / top).log2().abs() < 0.7 && (side / top).log2().abs() < 0.7, "{top} {side} {bottom}");
            assert!(at(&ir, &stops, -1.0) - at(&ir, &stops, 1.0) > 1.5, "the underside is lifted over the top");
        }
        let mut own = ball(12, 16, &|_| 0.7, Some(&|n| sun(n[1])));
        own.materials[0].ray.vertex_colour = Some(super::super::model_ir::VertexColour::Albedo);
        assert!(own_stops(&own)[0].is_empty(), "its vertex colour is its own");
        assert!(own_stops(&ball(12, 16, &|_| 0.7, None))[0].is_empty(), "an even map holds no light");
    }

    /// A planet and its far twin, half the rings and three quarters of the segments, are cleaned each by itself to the
    /// same surface: a switch from one to the other is no step in its brightness.
    #[test]
    fn a_far_twin_comes_out_as_its_main_model_does() {
        let [near, far] = [(16, 16), (8, 12)].map(|(rings, segments)| ball(rings, segments, &|_| 0.7, Some(&|n| sun(0.8 * n[1] + 0.5 * n[0] + 0.33 * n[2]))));
        let (near_stops, far_stops) = (own_stops(&near), own_stops(&far));
        for up in [1.0, 0.0, -1.0] {
            let (a, b) = (at(&near, &near_stops, up), at(&far, &far_stops, up));
            assert!((a - b).abs() < 0.12, "{up}: {a} and {b} stops");
        }
    }

    #[test]
    fn only_an_opaque_unlit_material_with_no_vertex_colour_is_map_lit() {
        let ir = ball(12, 16, &sun, None);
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
    fn a_dark_materials_small_bright_parts_are_not_lifted_past_white() {
        // Nine tenths near black, one tenth bright: by the mean alone the whole would be lifted eight times.
        let shown: Vec<[f64; 3]> = (0..100).map(|i| if i < 90 { [0.01; 3] } else { [0.3, 0.2, 0.1] }).collect();
        assert!((lift_held(8.0, &shown) - 3.0).abs() < 1e-9, "the bright tenth stops at white");
        // A speck under the share takes nothing from the rest, a gain that darkens stays, and so does a part already there.
        let speck: Vec<[f64; 3]> = (0..100).map(|i| if i < 99 { [0.1; 3] } else { [1.0; 3] }).collect();
        assert_eq!(lift_held(4.0, &speck), 4.0);
        assert_eq!(lift_held(0.5, &shown), 0.5);
        assert_eq!(lift_held(2.0, &[[1.0; 3]]), 1.0, "never darker for it");
        assert_eq!(lift_held(2.0, &[]), 2.0);
    }

    #[test]
    fn a_corner_level_that_takes_the_maps_past_white_is_taken_back() {
        // Every corner lifted three stops by the level, the lit half one more by the light taken out.
        let gains = vec![(0, vec![3.0, 4.0], Vec::new())];
        let mut shapes = gains.clone();
        let mut shown = vec![[3.6, 1.0, 0.5]; 4];
        assert_eq!(level_held(&mut shapes, &mut shown), 2.0, "back to white");
        assert_eq!((shapes[0].1.clone(), shown[0][0]), (vec![1.0, 2.0], 0.9), "the light's removal stays");
        let mut far = vec![[30.0; 3]; 4];
        assert_eq!(level_held(&mut gains.clone(), &mut far), 3.0, "no further than the level itself");
        assert_eq!(level_held(&mut gains.clone(), &mut vec![[0.5; 3]]), 0.0);
        assert_eq!(level_held(&mut [(0, vec![-1.0, 2.0], Vec::new())], &mut vec![[2.0; 3]]), 0.0, "a level that darkens is left");
    }

    /// Every material of the game's models (NEBULA_MODELS) whose level the hold takes down, the farthest first.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn which_levels_the_hold_takes_down() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        let tables = super::super::census_invariants::shipped().unwrap();
        let (next, told, lifted) = (std::sync::atomic::AtomicUsize::new(0), std::sync::Mutex::new(Vec::new()), std::sync::atomic::AtomicUsize::new(0));
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
                scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
                    let Some(ir) = super::super::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                    let laid = Laid::new(&ir).unwrap();
                    let splits: Vec<Option<Split>> = ir.materials.iter().map(|m| super::super::art_split::split(m).ok()).collect();
                    let range = |i: usize| {
                        let signature = laid.signature(&ir.materials[i], splits[i].as_ref()?).0;
                        let row = tables.materials.row(signature, &model, &ir.materials[i].name)?;
                        super::super::census_invariants::albedo_range(tables.substances.get(&row.substance)?)
                    };
                    for (i, c) in clean_model(&laid, &splits, &range).iter().enumerate() {
                        let Some(range) = range(i) else { continue };
                        if c.held > 0.07 {
                            told.lock().unwrap().push((c.held.exp2(), format!("{model}/{}\tcorner level x{:.2} taken back\talbedo {:.3}", ir.materials[i].name, c.held.exp2(), luma(c.albedo))));
                        }
                        let mean = c.albedo.map(|v| v / c.level.exp2());
                        let light = luma(mean);
                        if light <= 0.0 {
                            continue;
                        }
                        let was = (light.clamp(range[0], range[1]) / light).min(ALBEDO_CHANNEL_MOST / mean.iter().fold(light, |a, &v| a.max(v)));
                        lifted.fetch_add(usize::from(was > 1.0), std::sync::atomic::Ordering::Relaxed);
                        if was > c.level.exp2() * 1.05 {
                            told.lock().unwrap().push((was / c.level.exp2(), format!("{model}/{}\tlift x{was:.2} -> x{:.2}\talbedo {light:.3} -> {:.3}", ir.materials[i].name, c.level.exp2(), luma(c.albedo))));
                        }
                    }
                });
            }
        });
        let mut told = told.into_inner().unwrap();
        told.sort_by(|a, b| b.0.total_cmp(&a.0).then_with(|| a.1.cmp(&b.1)));
        let past = |by: f64| told.iter().filter(|t| t.0 > by).count();
        println!("{} lifted, {} held by more than 1.05 ({} by more than 1.5, {} by more than 2, {} by more than 4)", lifted.into_inner(), told.len(), past(1.5), past(2.0), past(4.0));
        for t in &told {
            println!("MOVE\t{}", t.1);
        }
    }

    /// Dusty Dune's sand reads its corner colour as red alone (how dark the pit goes) and as green alone (which sand):
    /// a mask. A colour read whole may be painted light.
    #[test]
    fn a_corner_colour_read_one_channel_at_a_time_is_a_mask() {
        use super::super::model_ir::StageIr;
        let mut m = MaterialIr { swaps: [[0, 0, 0, 3], [1, 1, 1, 3], [0, 1, 2, 3], [0, 1, 2, 3]], pixel_stage_count: 2, ..Default::default() };
        let stage = |raster_swap| StageIr { channel: 4, color_in: [14, 10, 8, 15], raster_swap, ..Default::default() };
        m.stages = vec![stage(0), stage(1)];
        assert!(corner_mask(&m));
        m.stages[1].raster_swap = 2;
        assert!(!corner_mask(&m), "one stage takes the colour whole");
        m.stages = vec![StageIr { channel: 4, color_in: [15, 8, 12, 15], ..Default::default() }];
        assert!(!corner_mask(&m), "no stage reads the colour");
    }

    /// Every material of the game's models (NEBULA_MODELS) whose corner colour is a mask, and what the clean-up of painted
    /// light had lifted its corners by.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn which_corner_colours_are_masks() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        for file in files {
            let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
            let Some(ir) = super::super::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
            for m in ir.materials.iter().filter(|m| corner_mask(m) && debake::debakes(m)) {
                println!("MASK\t{model}/{}", m.name);
            }
        }
    }

    /// Every material of the game's models (NEBULA_MODELS) with corner paint whose darkest side (of the six, by the
    /// triangles' area) stays under half of its brightest after the clean-up, and why: the share of that side painted
    /// pure black (no gain lifts it), a mask, a side the shape closes in, another colour, the clean-up's own verdict.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn which_sides_stay_dark() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        let tables = super::super::census_invariants::shipped().unwrap();
        let (next, painted) = (std::sync::atomic::AtomicUsize::new(0), std::sync::atomic::AtomicUsize::new(0));
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
                scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
                    let Some(ir) = super::super::hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                    let laid = Laid::new(&ir).unwrap();
                    let splits: Vec<Option<Split>> = ir.materials.iter().map(|m| super::super::art_split::split(m).ok()).collect();
                    let range = |i: usize| {
                        let signature = laid.signature(&ir.materials[i], splits[i].as_ref()?).0;
                        let row = tables.materials.row(signature, &model, &ir.materials[i].name)?;
                        super::super::census_invariants::albedo_range(tables.substances.get(&row.substance)?)
                    };
                    for (i, c) in clean_model(&laid, &splits, &range).iter().enumerate() {
                        let (How::Vertex(state), Some(split)) = (c.how, splits[i].as_ref()) else { continue };
                        if range(i).is_none() {
                            continue;
                        }
                        let m = &ir.materials[i];
                        let art = Art { laid: &laid, m, split };
                        // A side's area, its light before and after, its black share, its openness, its colour.
                        let mut side = [[0.0f64; 9]; 6];
                        for shape in laid.shapes_of(i) {
                            let posed = &laid.posed[shape];
                            if posed.positions.is_empty() {
                                continue;
                            }
                            let neutral: Vec<[f64; 3]> = (0..posed.positions.len()).map(|v| art.surface(shape, &Art::at_vertex(v), true)).collect();
                            let top = neutral.iter().flatten().fold(1.0f64, |a, &v| a.max(v));
                            let found = c.shapes.iter().find(|s| s.0 == shape);
                            for t in posed.indices.chunks_exact(3) {
                                let [p0, p1, p2] = [0, 1, 2].map(|k: usize| posed.positions[t[k] as usize]);
                                let e = [0, 1, 2].map(|k: usize| p1[k] - p0[k]);
                                let f = [0, 1, 2].map(|k: usize| p2[k] - p0[k]);
                                let face = debake::cross(e, f);
                                let area = debake::dot(face, face).sqrt() / 2.0;
                                let n = [0, 1, 2].map(|k: usize| t.iter().map(|&v| posed.normals[v as usize][k]).sum::<f64>());
                                let axis = (0..3).max_by(|&a, &b| n[a].abs().total_cmp(&n[b].abs())).unwrap();
                                let at = &mut side[2 * axis + usize::from(n[axis] < 0.0)];
                                for &v in t {
                                    let v = v as usize;
                                    let w = area / 3.0;
                                    let raw = linear3(neutral[v], top);
                                    let gain = found.map_or(1.0, |s| 2f64.powf(s.1[v]));
                                    at[0] += w;
                                    at[1] += w * luma(raw);
                                    at[2] += w * luma(raw.map(|x| (x * gain).min(1.0)));
                                    at[3] += w * f64::from(u8::from(luma(raw) < 1.0 / 512.0));
                                    at[4] += w * found.and_then(|s| s.2.get(v).copied()).unwrap_or(1.0);
                                    (0..3).for_each(|k| at[5 + k] += w * raw[k]);
                                }
                            }
                        }
                        let total: f64 = side.iter().map(|s| s[0]).sum();
                        let have: Vec<usize> = (0..6).filter(|&k| side[k][0] > 0.04 * total).collect();
                        if have.len() < 2 {
                            continue;
                        }
                        painted.fetch_add(1, std::sync::atomic::Ordering::Relaxed);
                        let of = |k: usize, at: usize| side[k][at] / side[k][0];
                        let ends = |at: usize| {
                            let dark = have.iter().copied().min_by(|&a, &b| of(a, at).total_cmp(&of(b, at))).unwrap();
                            let light = have.iter().copied().max_by(|&a, &b| of(a, at).total_cmp(&of(b, at))).unwrap();
                            (dark, light, of(dark, at) / of(light, at).max(1e-9))
                        };
                        let ((_, _, before), (dark, light, after)) = (ends(1), ends(2));
                        if after >= 0.5 {
                            continue;
                        }
                        let hue = |k: usize| {
                            let sum: f64 = (5..8).map(|at| of(k, at)).sum::<f64>().max(1e-9);
                            [of(k, 5) / sum, of(k, 6) / sum]
                        };
                        let apart = (hue(dark)[0] - hue(light)[0]).hypot(hue(dark)[1] - hue(light)[1]);
                        println!(
                            "DARK\t{model}/{}\t{after:.2}\t{before:.2}\t{}\t{:.0}\tblack {:.2}\tmask {}\topen {:.2}\thue {apart:.2}\t{state:?}",
                            m.name,
                            ["+x", "-x", "+y", "-y", "+z", "-z"][dark],
                            total,
                            of(dark, 3),
                            u8::from(corner_mask(m)),
                            of(dark, 4) / of(light, 4).max(1e-9),
                        );
                    }
                });
            }
        });
        println!("PAINTED\t{}", painted.into_inner());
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
            how: How::Plain, before: 0.0, after: 0.0, within: 0.0, shapes, map: None, by_map, level: 0.0, held: 0.0, over: 1.0,
            painted: [0.5; 3], albedo: [0.5; 3], varies: true,
        };
        let clean = [material(vec![(2, vec![0.5, -1.0], vec![1.0; 2])], Vec::new()), material(Vec::new(), vec![(0, vec![3.0]), (1, vec![0.001])])];
        assert_eq!(vertex_stops(4, &clean), [vec![3.0], vec![], vec![0.5, -1.0], vec![]]);
    }
}
