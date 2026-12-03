//! Frequency-split partial de-baking (RT-ZERO-CIRCLE-SPEC 3.5): how much of the light the game painted into a vertex
//! colour the tracer takes back out, so that its own sun, sky and bounce light do not light the surface a second time.
//!
//! A painted colour holds three things at once: the old directional sun and sky (bright tops, dark undersides), broad
//! cast shade (under arches, in caves) and the artist's own detail and hue (crevices, moss against dirt). Each is
//! taken out by its own share, never all of it:
//!
//! 1. Directional: L = c0 + c . n fitted over a material's points (area-weighted, used when it explains at least
//!    FIT_R2 of the variance). Its lift (L_ref / L_dir)^DIR_SHARE takes out about 85 % of it.
//! 2. Macro: what is left, averaged over the points of its region within MACRO_RADIUS game units, is broad shade. It is lifted
//!    (L_target / L_macro)^MACRO_SHARE toward L_target = max(the region's REFERENCE percentile, the material's
//!    times MODEL_SHARE, MIN_SHADED): about 65 % of it goes, and a region baked dark as a whole (a cave wall, a
//!    planet's underside) is lifted toward the material's lit colour and not left to be shaded twice.
//! 3. Detail: the ratio of a point to its smoothed neighbourhood is kept to DETAIL_KEEP of its contrast (in log
//!    terms), under DETAIL_FLOOR only floored: crevices and edges stay.
//!
//! The hue that follows the directional light (a blue shade on undersides) moves CHROMA of the way to the lit hue;
//! a hue that does not follow the facing (moss against dirt) is left. The gain lifts only, at most GAIN_CAP (a
//! signed log2 byte holds it in GAIN_STEPS steps an octave, about 1.1 % each), and never past what makes a colour
//! channel clip. A colour under NEAR_BLACK is painted black and keeps its gain of 1. A material's `debake` in
//! data/rt_materials.tsv overrides the shares: 0 keeps every colour as painted, 1 lifts to the target in full.
//!
//! The light that is judged is a vertex colour's, or, for a surface lit by its map (debake_map.rs), the map's colour
//! at the vertices: the same split, the same gains. The gain is the tracer's to multiply the albedo by whichever the
//! source: a vertex colour's, or, for a map-lit material, the map's.

use std::collections::HashMap;

/// The largest gain, and the steps of the log2 byte: 2^(127/63) = 4.04 holds it.
pub const GAIN_CAP: f64 = 4.0;
pub const GAIN_STEPS: f64 = 63.0;
const DIR_SHARE: f64 = 0.85;
const MACRO_SHARE: f64 = 0.65;
const DETAIL_KEEP: f64 = 0.85;
const DETAIL_FLOOR: f64 = 0.12;
const CHROMA: f64 = 0.35;
/// The least lit colour a shaded, not black, region is lifted toward (linear; about 0.50 in sRGB).
const MIN_SHADED: f64 = 0.22;
const MODEL_SHARE: f64 = 0.85;
/// The share of a region's area under its reference.
const REFERENCE: f64 = 0.9;
const FIT_R2: f64 = 0.30;
/// How far the macro average reaches, in game units (a distance in the model, not a count of mesh rings, so that a
/// planet's coarse twin averages over the same ground as the planet). The test spheres have radius 100 and their
/// rings lie 12 to 26 units apart, where the old three rings reached about 60 to 80: 150 reaches a little
/// further, the broad shade of a planet's face and not its crevices (the test crevices are 50 units apart).
const MACRO_RADIUS: f64 = 150.0;
/// The least luminance a lift divides by (linear): deeper shade takes the cap at most.
const LIFT_FLOOR: f64 = 0.05;
/// 8 / 255 in sRGB, in linear light.
const NEAR_BLACK: f64 = 8.0 / 255.0 / 12.92;

/// A material's share of de-baking: the default shares, or `debake` from data/rt_materials.tsv (0 to 1).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Strength {
    Auto,
    Fixed(f64),
}

impl Strength {
    /// The exponents of the directional and the macro lift.
    fn shares(self) -> (f64, f64) {
        match self {
            Strength::Auto => (DIR_SHARE, MACRO_SHARE),
            Strength::Fixed(s) => {
                let s = s.clamp(0.0, 1.0);
                ((s * DIR_SHARE / MACRO_SHARE).min(1.0), s)
            }
        }
    }
}

/// A mesh as the cooker holds it: a triangle list over its vertices, colours 0xRRGGBBAA in sRGB, normals or none.
/// A mesh lit by its map (debake_map.rs) gives that map's colour at each vertex (linear) in `map` instead, and its
/// `colors` are not read.
pub struct Mesh<'a> {
    pub positions: &'a [[f32; 3]],
    pub normals: &'a [[f32; 3]],
    pub colors: &'a [u32],
    pub indices: &'a [u32],
    pub material: u32,
    pub map: &'a [[f64; 3]],
}

impl Mesh<'_> {
    /// The colour whose light is judged at vertex `v` (linear), and how many vertices hold one.
    pub fn painted(&self, v: usize) -> [f64; 3] {
        if self.map.is_empty() {
            linear(self.colors[v])
        } else {
            self.map[v]
        }
    }

    fn painted_count(&self) -> usize {
        if self.map.is_empty() {
            self.colors.len()
        } else {
            self.map.len()
        }
    }
}

pub(super) fn srgb_to_linear(v: f64) -> f64 {
    if v <= 0.04045 {
        v / 12.92
    } else {
        ((v + 0.055) / 1.055).powf(2.4)
    }
}

/// A vertex colour in linear light.
pub fn linear(c: u32) -> [f64; 3] {
    [c >> 24, (c >> 16) & 255, (c >> 8) & 255].map(|x| srgb_to_linear(f64::from(x) / 255.0))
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

/// The area-weighted q quantile of (value, weight) pairs.
fn quantile(mut pairs: Vec<(f64, f64)>, q: f64) -> f64 {
    pairs.retain(|p| p.1 > 0.0 && p.0.is_finite());
    if pairs.is_empty() {
        return 0.0;
    }
    pairs.sort_by(|a, b| a.0.total_cmp(&b.0));
    let total: f64 = pairs.iter().map(|p| p.1).sum();
    let mut acc = 0.0;
    for &(v, w) in &pairs {
        acc += w;
        if acc >= q * total {
            return v;
        }
    }
    pairs[pairs.len() - 1].0
}

/// The least squares solution of four normal equations (partial pivoting; a whisker on the diagonal keeps a flat
/// mesh solvable).
pub(super) fn solve4(mut a: [[f64; 4]; 4], mut b: [f64; 4]) -> Option<[f64; 4]> {
    for (i, row) in a.iter_mut().enumerate() {
        row[i] += 1e-9;
    }
    for col in 0..4 {
        let pivot = (col..4).max_by(|&x, &y| a[x][col].abs().total_cmp(&a[y][col].abs()))?;
        if a[pivot][col].abs() < 1e-12 {
            return None;
        }
        a.swap(col, pivot);
        b.swap(col, pivot);
        for row in col + 1..4 {
            let f = a[row][col] / a[col][col];
            for k in col..4 {
                a[row][k] -= f * a[col][k];
            }
            b[row] -= f * b[col];
        }
    }
    let mut x = [0.0; 4];
    for row in (0..4).rev() {
        let s: f64 = (row + 1..4).map(|k| a[row][k] * x[k]).sum();
        x[row] = (b[row] - s) / a[row][row];
    }
    Some(x)
}

/// A welded point: the vertices of one material at one position.
#[derive(Default, Clone)]
struct Point {
    area: f64,
    normal: [f64; 3],
    colour: [f64; 3],
    position: [f64; 3],
    vertices: f64,
}

/// A material's directional fit: its coefficients (L = c0 + c . n), the reference light it lifts toward, and the
/// slope of each hue channel on the fit (None: the hue does not follow the facing).
#[derive(Clone, Debug, PartialEq)]
pub struct Fit {
    pub coefficients: [f64; 4],
    pub reference: f64,
    pub slope: Option<[f64; 3]>,
}

/// What a material is judged against: its directional fit (None: the light does not follow the facing, or too few
/// points) and the material reference of its smoothed light. A model computes these for its own materials; its
/// level-of-detail twin (the same planet at another distance) takes its main model's, so that the two lift a
/// material to the same light and switching between them never pops its brightness.
#[derive(Clone, Debug, PartialEq)]
pub struct Reference {
    pub fit: Option<Fit>,
    pub shade: f64,
}

/// The gain of every vertex of every mesh (linear, a factor a channel), or an empty list for a mesh that keeps its
/// colours. `strength` gives a material's share.
pub fn gains(meshes: &[Mesh], strength: &dyn Fn(u32) -> Strength) -> Vec<Vec<[f64; 3]>> {
    gains_with(meshes, strength, &HashMap::new()).0
}

/// `gains`, with the references of the materials in `shared` (by material number) taken from outside instead of
/// computed from these meshes (a twin's main model's), and the references of every material the meshes draw as
/// they were used. The region references stay the meshes' own.
pub fn gains_with(
    meshes: &[Mesh],
    strength: &dyn Fn(u32) -> Strength,
    shared: &HashMap<u32, Reference>,
) -> (Vec<Vec<[f64; 3]>>, HashMap<u32, Reference>) {
    let (gains, used, _) = gains_inner(meshes, strength, shared, false);
    (gains, used)
}

/// What `gains_inner` was asked to report besides the gains (the audit, debake_audit.rs): each vertex's gain before the
/// clip guard (`unguarded`: what the split asked for, capped at GAIN_CAP; 1 for a vertex that keeps its colour) and each
/// material's R2 of the directional fit, whether it passed FIT_R2 or not (where the material has normals and points).
#[derive(Default)]
pub struct Diagnostics {
    pub unguarded: Vec<Vec<f64>>,
    pub fit_r2: HashMap<u32, f64>,
}

/// `gains_with`, and with `diagnose` the Diagnostics too (empty otherwise).
pub fn gains_inner(
    meshes: &[Mesh],
    strength: &dyn Fn(u32) -> Strength,
    shared: &HashMap<u32, Reference>,
    diagnose: bool,
) -> (Vec<Vec<[f64; 3]>>, HashMap<u32, Reference>, Diagnostics) {
    let mut points: Vec<Point> = Vec::new();
    let mut point_material: Vec<u32> = Vec::new();
    let mut welded: HashMap<(u32, [u32; 3]), usize> = HashMap::new();
    let mut point_of: Vec<Vec<usize>> = Vec::with_capacity(meshes.len());
    for m in meshes {
        let usable = !m.positions.is_empty() && m.painted_count() == m.positions.len() && strength(m.material) != Strength::Fixed(0.0);
        if !usable {
            point_of.push(Vec::new());
            continue;
        }
        let ids: Vec<usize> = m
            .positions
            .iter()
            .enumerate()
            .map(|(v, p)| {
                let id = *welded.entry((m.material, p.map(f32::to_bits))).or_insert_with(|| {
                    points.push(Point { position: p.map(f64::from), ..Point::default() });
                    point_material.push(m.material);
                    points.len() - 1
                });
                let c = m.painted(v);
                let pt = &mut points[id];
                for k in 0..3 {
                    pt.colour[k] += c[k];
                    if let Some(n) = m.normals.get(v) {
                        pt.normal[k] += f64::from(n[k]);
                    }
                }
                pt.vertices += 1.0;
                id
            })
            .collect();
        point_of.push(ids);
    }
    let n = points.len();
    let mut neighbours: Vec<Vec<usize>> = vec![Vec::new(); n];
    for (m, ids) in meshes.iter().zip(&point_of) {
        if ids.is_empty() {
            continue;
        }
        for t in m.indices.chunks_exact(3) {
            let Some(&[a, b, c]) = t.iter().map(|&i| ids.get(i as usize).copied()).collect::<Option<Vec<_>>>().as_deref() else {
                continue;
            };
            let [pa, pb, pc] = [t[0], t[1], t[2]].map(|i| m.positions[i as usize].map(f64::from));
            let u = [pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]];
            let w = [pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]];
            let cross = [u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]];
            let area = 0.5 * (cross[0] * cross[0] + cross[1] * cross[1] + cross[2] * cross[2]).sqrt();
            for (x, y, z) in [(a, b, c), (b, c, a), (c, a, b)] {
                points[x].area += area / 3.0;
                for o in [y, z] {
                    if o != x && !neighbours[x].contains(&o) {
                        neighbours[x].push(o);
                    }
                }
            }
        }
    }
    for p in &mut points {
        let v = p.vertices.max(1.0);
        p.colour = p.colour.map(|c| c / v);
        let len = (p.normal[0] * p.normal[0] + p.normal[1] * p.normal[1] + p.normal[2] * p.normal[2]).sqrt();
        p.normal = if len > 1e-9 { p.normal.map(|x| x / len) } else { [0.0; 3] };
        if p.area <= 0.0 {
            p.area = 1e-9;
        }
    }
    let light: Vec<f64> = points.iter().map(|p| luma(p.colour)).collect();

    // Regions: points joined by triangles, within a material.
    let mut region = vec![usize::MAX; n];
    let mut regions = 0;
    for start in 0..n {
        if region[start] != usize::MAX {
            continue;
        }
        let mut stack = vec![start];
        region[start] = regions;
        while let Some(p) = stack.pop() {
            for &o in &neighbours[p] {
                if region[o] == usize::MAX {
                    region[o] = regions;
                    stack.push(o);
                }
            }
        }
        regions += 1;
    }

    let mut materials: Vec<u32> = point_material.clone();
    materials.sort_unstable();
    materials.dedup();
    let mut dir_lift = vec![1.0f64; n];
    // The directional fit taken out whole: what the macro and detail parts are judged on, so that the 15 % of the
    // directional light that stays is not lifted again as shade.
    let mut dir_whole = vec![1.0f64; n];
    let mut dir_fit = vec![f64::NAN; n];
    let mut dir_ref: HashMap<u32, f64> = HashMap::new();
    let mut dir_coefficients: HashMap<u32, [f64; 4]> = HashMap::new();
    for &mat in &materials {
        let ids: Vec<usize> = (0..n).filter(|&p| point_material[p] == mat && light[p] >= NEAR_BLACK).collect();
        let (dir_share, _) = strength(mat).shares();
        let has_normals = ids.iter().all(|&p| points[p].normal != [0.0; 3]);
        if !has_normals {
            continue;
        }
        let (c, reference) = match shared.get(&mat) {
            Some(Reference { fit: Some(f), .. }) => (f.coefficients, f.reference),
            Some(_) => continue,
            None => match own_fit(&points, &ids, &light) {
                Some(own) => own,
                None => continue,
            },
        };
        let fit = |p: usize| c[0] + c[1] * points[p].normal[0] + c[2] * points[p].normal[1] + c[3] * points[p].normal[2];
        dir_coefficients.insert(mat, c);
        dir_ref.insert(mat, reference);
        for &p in &ids {
            dir_fit[p] = fit(p);
            // Where the straight fit runs near zero (the far undersides) the whole lift is held to the cap, so that a
            // dark underside is not judged brighter than the lit top.
            dir_whole[p] = (reference / fit(p).max(LIFT_FLOOR)).clamp(1.0, GAIN_CAP);
            dir_lift[p] = dir_whole[p].powf(dir_share);
        }
    }

    // Macro: the light without its directional part, averaged (area-weighted) over the points of the same region
    // within MACRO_RADIUS.
    let remainder: Vec<f64> = (0..n).map(|p| light[p] * dir_whole[p]).collect();
    let smooth = macro_average(&points, &region, &remainder);
    let mut region_ref = vec![0.0f64; regions];
    let mut by_region: Vec<Vec<(f64, f64)>> = vec![Vec::new(); regions];
    let mut by_material: HashMap<u32, Vec<(f64, f64)>> = HashMap::new();
    for p in 0..n {
        if light[p] >= NEAR_BLACK {
            by_region[region[p]].push((smooth[p], points[p].area));
            by_material.entry(point_material[p]).or_default().push((smooth[p], points[p].area));
        }
    }
    for (r, pairs) in by_region.into_iter().enumerate() {
        region_ref[r] = quantile(pairs, REFERENCE);
    }
    let mut material_ref: HashMap<u32, f64> = by_material.into_iter().map(|(m, pairs)| (m, quantile(pairs, REFERENCE))).collect();
    for (&mat, r) in shared {
        if materials.contains(&mat) {
            material_ref.insert(mat, r.shade);
        }
    }

    // Hue that follows the directional fit: each chroma channel's regression on L_dir, by material.
    let mut slopes: HashMap<u32, [f64; 3]> = HashMap::new();
    for (&mat, _) in &dir_ref {
        if let Some(Reference { fit: Some(f), .. }) = shared.get(&mat) {
            if let Some(slope) = f.slope {
                slopes.insert(mat, slope);
            }
            continue;
        }
        let ids: Vec<usize> = (0..n).filter(|&p| point_material[p] == mat && dir_fit[p].is_finite() && light[p] > 1e-4).collect();
        let (mut sw, mut sx, mut sxx) = (0.0, 0.0, 0.0);
        let (mut sy, mut sxy) = ([0.0; 3], [0.0; 3]);
        for &p in &ids {
            let w = points[p].area;
            let x = dir_fit[p];
            sw += w;
            sx += w * x;
            sxx += w * x * x;
            for k in 0..3 {
                let hue = points[p].colour[k] / light[p];
                sy[k] += w * hue;
                sxy[k] += w * x * hue;
            }
        }
        let spread = sxx / sw - (sx / sw).powi(2);
        if spread > 1e-8 {
            slopes.insert(mat, [0, 1, 2].map(|k| (sxy[k] / sw - (sx / sw) * (sy[k] / sw)) / spread));
        }
    }

    // A point's gain, and what it was before the clip guard.
    let point_both: Vec<([f64; 3], f64)> = (0..n)
        .map(|p| {
            let mat = point_material[p];
            let reference = region_ref[region[p]];
            // A region painted black as a whole (an outline, a pit) keeps its colours, its few lighter points too.
            if reference < NEAR_BLACK {
                return ([1.0; 3], 1.0);
            }
            let (_, macro_share) = strength(mat).shares();
            let target = reference.max(material_ref.get(&mat).copied().unwrap_or(0.0) * MODEL_SHARE).max(MIN_SHADED);
            let macro_lift = (target / smooth[p].max(LIFT_FLOOR)).powf(macro_share).max(1.0);
            let detail = remainder[p] / smooth[p].max(1e-6);
            let detail_lift = if detail > 0.0 { detail.max(DETAIL_FLOOR).powf(DETAIL_KEEP) / detail } else { 1.0 };
            let colour = points[p].colour;
            let brightest = colour.iter().copied().fold(0.0f64, f64::max);
            let clip = if brightest > 0.0 { 1.0 / brightest } else { GAIN_CAP };
            let asked = (dir_lift[p] * macro_lift * detail_lift).min(GAIN_CAP).max(1.0);
            let g = asked.min(clip).max(1.0);
            let mut gain = [g; 3];
            if let (Some(slope), Some(&dref)) = (slopes.get(&mat), dir_ref.get(&mat)) {
                if dir_fit[p].is_finite() && light[p] > 1e-4 {
                    let hue = colour.map(|c| c / light[p]);
                    let moved: [f64; 3] = [0, 1, 2].map(|k| (hue[k] + CHROMA * slope[k] * (dref - dir_fit[p])).max(0.0));
                    let moved_l = luma(moved);
                    if moved_l > 1e-6 {
                        for k in 0..3 {
                            if hue[k] > 1e-4 {
                                gain[k] = g * (moved[k] / moved_l) / hue[k];
                            }
                        }
                    }
                    // No channel past 1 after the hue's move either: the whole gain scales down together.
                    let most = (0..3).map(|k| colour[k] * gain[k]).fold(0.0f64, f64::max);
                    if most > 1.0 {
                        gain = gain.map(|x| x / most);
                    }
                }
            }
            (gain.map(|x| x.min(GAIN_CAP)), asked)
        })
        .collect();
    let point_gain: Vec<[f64; 3]> = point_both.iter().map(|b| b.0).collect();

    let out = meshes
        .iter()
        .zip(&point_of)
        .map(|(m, ids)| {
            if ids.is_empty() {
                return Vec::new();
            }
            let out: Vec<[f64; 3]> = ids
                .iter()
                .enumerate()
                .map(|(v, &p)| if luma(m.painted(v)) < NEAR_BLACK { [1.0; 3] } else { point_gain[p] })
                .collect();
            if out.iter().all(|g| encode(*g) == 0) {
                Vec::new()
            } else {
                out
            }
        })
        .collect();
    let used: HashMap<u32, Reference> = materials
        .iter()
        .map(|&mat| {
            let fit = dir_ref.get(&mat).zip(dir_coefficients.get(&mat)).map(|(&reference, &coefficients)| Fit {
                coefficients,
                reference,
                slope: slopes.get(&mat).copied(),
            });
            (mat, Reference { fit, shade: material_ref.get(&mat).copied().unwrap_or(0.0) })
        })
        .collect();
    let mut diagnostics = Diagnostics::default();
    if diagnose {
        diagnostics.unguarded = meshes
            .iter()
            .zip(&point_of)
            .map(|(m, ids)| ids.iter().enumerate().map(|(v, &p)| if luma(m.painted(v)) < NEAR_BLACK { 1.0 } else { point_both[p].1 }).collect())
            .collect();
        for &mat in &materials {
            let ids: Vec<usize> = (0..n).filter(|&p| point_material[p] == mat && light[p] >= NEAR_BLACK).collect();
            if ids.iter().all(|&p| points[p].normal != [0.0; 3]) {
                if let Some((_, r2)) = fit_core(&points, &ids, &light) {
                    diagnostics.fit_r2.insert(mat, r2);
                }
            }
        }
    }
    (out, used, diagnostics)
}

/// The area-weighted average of `values` over the points of a point's region within MACRO_RADIUS of it (itself
/// included). A grid of MACRO_RADIUS cells finds the candidates; each is visited in the order of its cell
/// offsets and then its index, so the sums, and with them the gains, do not depend on hash order.
fn macro_average(points: &[Point], region: &[usize], values: &[f64]) -> Vec<f64> {
    let cell = |p: &Point| p.position.map(|x| (x / MACRO_RADIUS).floor() as i64);
    let mut grid: HashMap<[i64; 3], Vec<usize>> = HashMap::new();
    for (i, p) in points.iter().enumerate() {
        grid.entry(cell(p)).or_default().push(i);
    }
    let reach = MACRO_RADIUS * MACRO_RADIUS;
    (0..points.len())
        .map(|p| {
            let c = cell(&points[p]);
            let (mut sum, mut weight) = (0.0, 0.0);
            for dx in -1..=1 {
                for dy in -1..=1 {
                    for dz in -1..=1 {
                        let Some(ids) = grid.get(&[c[0] + dx, c[1] + dy, c[2] + dz]) else { continue };
                        for &o in ids {
                            let d: f64 = (0..3).map(|k| (points[o].position[k] - points[p].position[k]).powi(2)).sum();
                            if region[o] == region[p] && d <= reach {
                                sum += values[o] * points[o].area;
                                weight += points[o].area;
                            }
                        }
                    }
                }
            }
            sum / weight
        })
        .collect()
}

/// A material's own directional fit over `ids` (its lit points): the coefficients and the reference light, or None
/// when there are too few points, the matrix is singular or the fit explains under FIT_R2 of the variance.
fn own_fit(points: &[Point], ids: &[usize], light: &[f64]) -> Option<([f64; 4], f64)> {
    let (c, r2) = fit_core(points, ids, light)?;
    if r2 < FIT_R2 {
        return None;
    }
    let fit = |p: usize| c[0] + c[1] * points[p].normal[0] + c[2] * points[p].normal[1] + c[3] * points[p].normal[2];
    Some((c, quantile(ids.iter().map(|&p| (fit(p), points[p].area)).collect(), REFERENCE)))
}

/// The least squares directional fit over `ids` and the share of the variance it explains (0 for a flat light), or
/// None when there are too few points or the matrix is singular.
fn fit_core(points: &[Point], ids: &[usize], light: &[f64]) -> Option<([f64; 4], f64)> {
    if ids.len() < 8 {
        return None;
    }
    let mut a = [[0.0; 4]; 4];
    let mut b = [0.0; 4];
    let (mut sw, mut sl) = (0.0, 0.0);
    for &p in ids {
        let x = [1.0, points[p].normal[0], points[p].normal[1], points[p].normal[2]];
        let w = points[p].area;
        for i in 0..4 {
            for j in 0..4 {
                a[i][j] += w * x[i] * x[j];
            }
            b[i] += w * x[i] * light[p];
        }
        sw += w;
        sl += w * light[p];
    }
    let c = solve4(a, b)?;
    let mean = sl / sw;
    let fit = |p: usize| c[0] + c[1] * points[p].normal[0] + c[2] * points[p].normal[1] + c[3] * points[p].normal[2];
    let (mut total, mut residual) = (0.0, 0.0);
    for &p in ids {
        total += points[p].area * (light[p] - mean).powi(2);
        residual += points[p].area * (light[p] - fit(p)).powi(2);
    }
    Some((c, if total <= 1e-12 { 0.0 } else { 1.0 - residual / total }))
}

/// Whether a material's vertex colour holds painted light: the mesh's first colour is the colour channel's material
/// (or ambient) source, and the material is not added to what is behind it (a glow's colour is its light, not shade).
/// A vertex colour its `ray` calls albedo (`vertex_colour: albedo`) is the surface's own colour: nothing to de-light.
pub fn debakes(m: &super::model_ir::MaterialIr) -> bool {
    let additive = m.blend_type == 1 && m.blend_dst == 1;
    let channel = &m.channels[0];
    !m.ray.vertex_albedo() && m.channel_count > 0 && !additive && (channel.material_source == 1 || channel.ambient_source == 1)
}

/// data/rt_materials.tsv's `debake` column (a pack's RtMaterials.tsv has it too): rows of model stem, material name (a
/// trailing * matches names that begin so; names match whatever their case, as the class columns do) and a share from 0
/// to 1 or `auto`. An empty cell gives no row; `auto` is a row that gives the default split, so a pack's row can set a
/// material the shipped table fixes back to auto. In one table the first row that matches a material gives its share
/// (pack_tables.rs puts the packs' tables over the shipped one).
pub struct Overrides(Vec<(String, String, Strength)>);

impl Overrides {
    pub fn parse(text: &str) -> anyhow::Result<Overrides> {
        Self::parse_in(text, "rt_materials.tsv", true)
    }

    /// parse, the table's file named as `label` in what it refuses. `column_required` false: a table without a `debake`
    /// column (a pack's, which may class its materials alone) has no row.
    pub fn parse_in(text: &str, label: &str, column_required: bool) -> anyhow::Result<Overrides> {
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
                let share_at = position("debake");
                if share_at.is_none() && column_required {
                    anyhow::bail!("{label}: no debake column");
                }
                columns = Some((position("model").unwrap_or(0), position("material").unwrap_or(1), share_at));
                continue;
            };
            let Some(at) = share_at else { continue };
            let cell = cells.get(at).copied().unwrap_or("").trim();
            if cell.is_empty() {
                continue;
            }
            let strength = if cell.eq_ignore_ascii_case("auto") {
                Strength::Auto
            } else {
                let share: f64 = cell.parse().map_err(|_| anyhow::anyhow!("{label} line {}: debake {cell:?} is not a number or auto", number + 1))?;
                if !(0.0..=1.0).contains(&share) {
                    anyhow::bail!("{label} line {}: debake {share} is not between 0 and 1", number + 1);
                }
                Strength::Fixed(share)
            };
            let (Some(model), Some(material)) = (cells.get(model_at), cells.get(material_at)) else { continue };
            rows.push((model.trim().to_ascii_lowercase(), material.trim().to_ascii_lowercase(), strength));
        }
        Ok(Overrides(rows))
    }

    /// The shipped table's.
    pub fn shipped() -> &'static Overrides {
        static TABLE: std::sync::OnceLock<Overrides> = std::sync::OnceLock::new();
        TABLE.get_or_init(|| Overrides::parse(include_str!("../../data/rt_materials.tsv")).expect("data/rt_materials.tsv"))
    }

    /// The share of the first row of this table that matches the material, None: it has none.
    pub fn row(&self, stem: &str, material: &str) -> Option<Strength> {
        let (stem, material) = (stem.to_ascii_lowercase(), material.to_ascii_lowercase());
        self.0
            .iter()
            .find(|(model, name, _)| {
                *model == stem && name.strip_suffix('*').map_or(*name == material, |prefix| material.starts_with(prefix))
            })
            .map(|row| row.2)
    }

    pub fn strength(&self, stem: &str, material: &str) -> Strength {
        self.row(stem, material).unwrap_or(Strength::Auto)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn to_srgb_byte(v: f64) -> u32 {
        let v = v.clamp(0.0, 1.0);
        let s = if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 };
        (s * 255.0).round() as u32
    }

    fn colour(c: [f64; 3]) -> u32 {
        (to_srgb_byte(c[0]) << 24) | (to_srgb_byte(c[1]) << 16) | (to_srgb_byte(c[2]) << 8) | 255
    }

    struct Owned {
        positions: Vec<[f32; 3]>,
        normals: Vec<[f32; 3]>,
        colors: Vec<u32>,
        indices: Vec<u32>,
        material: u32,
    }

    impl Owned {
        fn mesh(&self) -> Mesh<'_> {
            Mesh { positions: &self.positions, normals: &self.normals, colors: &self.colors, indices: &self.indices, material: self.material, map: &[] }
        }
    }

    /// A UV sphere of radius 100 at `centre`, its colour a function of the vertex's normal and its (ring, segment).
    fn sphere(rings: usize, segments: usize, centre: [f32; 3], material: u32, paint: &dyn Fn([f64; 3], usize, usize) -> [f64; 3]) -> Owned {
        let mut o = Owned { positions: vec![], normals: vec![], colors: vec![], indices: vec![], material };
        for r in 0..=rings {
            let theta = std::f64::consts::PI * r as f64 / rings as f64;
            for s in 0..segments {
                let phi = 2.0 * std::f64::consts::PI * s as f64 / segments as f64;
                let n = [theta.sin() * phi.cos(), theta.cos(), theta.sin() * phi.sin()];
                o.positions.push([centre[0] + 100.0 * n[0] as f32, centre[1] + 100.0 * n[1] as f32, centre[2] + 100.0 * n[2] as f32]);
                o.normals.push(n.map(|x| x as f32));
                o.colors.push(colour(paint(n, r, s)));
            }
        }
        for r in 0..rings {
            for s in 0..segments {
                let a = (r * segments + s) as u32;
                let b = (r * segments + (s + 1) % segments) as u32;
                let c = a + segments as u32;
                let d = b + segments as u32;
                o.indices.extend_from_slice(&[a, c, b, b, c, d]);
            }
        }
        o
    }

    /// A flat grid of `n` x `n` points, spacing 10, facing up.
    fn grid(n: usize, origin: [f32; 3], material: u32, paint: &dyn Fn(usize, usize) -> [f64; 3]) -> Owned {
        let mut o = Owned { positions: vec![], normals: vec![], colors: vec![], indices: vec![], material };
        for y in 0..n {
            for x in 0..n {
                o.positions.push([origin[0] + 10.0 * x as f32, origin[1], origin[2] + 10.0 * y as f32]);
                o.normals.push([0.0, 1.0, 0.0]);
                o.colors.push(colour(paint(x, y)));
            }
        }
        for y in 0..n - 1 {
            for x in 0..n - 1 {
                let a = (y * n + x) as u32;
                let b = a + 1;
                let c = a + n as u32;
                let d = c + 1;
                o.indices.extend_from_slice(&[a, c, b, b, c, d]);
            }
        }
        o
    }

    fn lit(o: &Owned, gains: &[[f64; 3]]) -> Vec<[f64; 3]> {
        o.colors.iter().enumerate().map(|(v, &c)| {
            let g = gains.get(v).map(|g| decode(encode(*g))).unwrap_or([1.0; 3]);
            let l = linear(c);
            [l[0] * g[0], l[1] * g[1], l[2] * g[2]]
        }).collect()
    }

    /// The directional part's size: the slope of luminance against n . up (least squares over the vertices).
    fn facing_slope(o: &Owned, colours: &[[f64; 3]]) -> f64 {
        let xs: Vec<f64> = o.normals.iter().map(|n| f64::from(n[1])).collect();
        let ys: Vec<f64> = colours.iter().map(|&c| luma(c)).collect();
        let mx = xs.iter().sum::<f64>() / xs.len() as f64;
        let my = ys.iter().sum::<f64>() / ys.len() as f64;
        let sxy: f64 = xs.iter().zip(&ys).map(|(x, y)| (x - mx) * (y - my)).sum();
        let sxx: f64 = xs.iter().map(|x| (x - mx).powi(2)).sum();
        sxy / sxx / my
    }

    fn baked_sun(n: [f64; 3]) -> f64 {
        0.30 + 0.45 * n[1].max(0.0) // the old directional light: bright tops, dark undersides
    }

    /// A dark piece and a bright piece of one material (two regions): the dark one is lifted toward the material's
    /// light. A twin that has the dark piece alone takes the material reference of the two from its main model, and
    /// lifts it as the main model does; judged alone it would lift it to the least shaded light only.
    #[test]
    fn a_shared_material_reference_lifts_a_region_to_the_main_models_light() {
        let flat = |level: f64| move |_: [f64; 3], _: usize, _: usize| [level; 3];
        let dark = sphere(8, 12, [0.0; 3], 1, &flat(0.08));
        let bright = sphere(8, 12, [500.0, 0.0, 0.0], 1, &flat(0.6));
        let (main, used) = gains_with(&[dark.mesh(), bright.mesh()], &|_| Strength::Auto, &HashMap::new());
        let reference = used[&1].clone();
        assert!(reference.fit.is_none(), "flat paint follows no facing");
        assert!(reference.shade > 0.5, "the material's light is the bright piece's: {}", reference.shade);
        let twin = sphere(5, 6, [0.0; 3], 1, &flat(0.08));
        let own = gains(&[twin.mesh()], &|_| Strength::Auto);
        let (shared, twin_used) = gains_with(&[twin.mesh()], &|_| Strength::Auto, &HashMap::from([(1, reference.clone())]));
        let step = |g: &[[f64; 3]]| (g[1][1].log2() * GAIN_STEPS).round() as i32;
        let (want, got, alone) = (step(&main[0]), step(&shared[0]), step(&own[0]));
        assert!((want - got).abs() <= 1, "the twin's dark piece is lifted as the main model's: {want} and {got}");
        assert!(alone < want - 5, "judged alone it is lifted less: {alone} against {want}");
        assert_eq!(twin_used[&1], reference, "the references used are the main model's");
    }

    /// A shared reference without a fit takes the directional lift out: the twin's light is not fitted again.
    #[test]
    fn a_shared_reference_without_a_fit_leaves_the_facing_alone() {
        let paint = |n: [f64; 3], _: usize, _: usize| [baked_sun(n); 3];
        let o = sphere(12, 16, [0.0; 3], 1, &paint);
        let (own, used) = gains_with(&[o.mesh()], &|_| Strength::Auto, &HashMap::new());
        let fit = used[&1].fit.clone().expect("the baked sun has a fit");
        assert!(fit.reference > 0.0 && fit.coefficients[2] > 0.0, "lit from above: {fit:?}");
        let none = Reference { fit: None, shade: used[&1].shade };
        let (without, _) = gains_with(&[o.mesh()], &|_| Strength::Auto, &HashMap::from([(1, none)]));
        let again = HashMap::from([(1, used[&1].clone())]);
        let (same, _) = gains_with(&[o.mesh()], &|_| Strength::Auto, &again);
        assert_eq!(same, own, "its own references given back change nothing");
        assert_ne!(without, own, "no shared fit, no directional lift");
    }

    /// One region 400 units wide, dark on its left half and bright on its right: the broad shade is judged within
    /// MACRO_RADIUS of a point, so the dark half is lifted toward the bright half's light; averaged over the whole
    /// region (or no distance at all) it would be taken for the region's own light and left. The gains do not
    /// change from one run to the next.
    #[test]
    fn the_macro_average_reaches_a_distance() {
        let half = |x: usize, _: usize| if x < 20 { [0.1; 3] } else { [0.6; 3] };
        let o = grid(41, [0.0; 3], 1, &half);
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let dark_end = g[0][20 * 41][1]; // x = 0, in the middle of the dark half
        let bright_end = g[0][20 * 41 + 40][1];
        assert!(dark_end > 2.0, "the dark half is lifted toward the bright one's light: {dark_end:.3}");
        assert!(bright_end < 1.05, "the bright half is not: {bright_end:.3}");
        assert_eq!(gains(&[o.mesh()], &|_| Strength::Auto), g, "the same every time");
    }

    #[test]
    fn the_baked_sun_mostly_goes() {
        let o = sphere(16, 24, [0.0; 3], 1, &|n, _, _| [0.9, 0.85, 0.7].map(|c| c * baked_sun(n)));
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let before = facing_slope(&o, &lit(&o, &[]));
        let after = facing_slope(&o, &lit(&o, &g[0]));
        assert!(before > 0.5, "the test sphere is lit by the facing ({before})");
        assert!(after.abs() < 0.35 * before, "the facing's light is mostly taken out: {before:.3} to {after:.3}");
        assert!(after > 0.0, "and not all of it, nor turned over: {after:.3}");
    }

    #[test]
    fn the_lit_top_is_not_lifted() {
        // A strong bake (the top 6 times the underside, as the game's sRGB bytes give it): the lit top keeps its colour.
        let o = sphere(12, 16, [0.0; 3], 1, &|n, _, _| {
            let srgb = 0.35 + 0.5 * n[1].max(0.0);
            [srgb_to_linear(srgb); 3]
        });
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let top = g[0][0][1];
        let bottom = g[0][g[0].len() - 1][1];
        assert!(top < 1.05, "the brightest points are not lifted ({top:.3})");
        assert!(bottom > 2.0, "the underside is ({bottom:.3})");
    }

    #[test]
    fn detail_is_kept_not_washed_out() {
        // Crevices: every third ring and segment 40 % darker, over the baked sun.
        let crevice = |r: usize, s: usize| if r % 3 == 0 || s % 3 == 0 { 0.6 } else { 1.0 };
        let o = sphere(18, 24, [0.0; 3], 1, &|n, r, s| [0.8, 0.75, 0.6].map(|c| c * baked_sun(n) * crevice(r, s)));
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let out = lit(&o, &g[0]);
        // Next to each other on one ring, a crevice and its neighbour: their contrast in log terms, before and after.
        let (mut kept, mut count) = (0.0, 0);
        for r in 4..14 {
            if r % 3 == 0 {
                continue;
            }
            for s in (0..24).filter(|s| s % 3 == 0) {
                let v = r * 24 + s;
                let w = r * 24 + (s + 1) % 24;
                let before = (luma(linear(o.colors[w])) / luma(linear(o.colors[v]))).ln();
                let after = (luma(out[w]) / luma(out[v])).ln();
                kept += after / before;
                count += 1;
            }
        }
        let kept = kept / count as f64;
        assert!(kept >= 0.75, "at least 75 % of the crevices' contrast stays ({kept:.3})");
    }

    #[test]
    fn nothing_clips() {
        let o = sphere(16, 24, [0.0; 3], 1, &|n, r, _| if r == 3 { [1.0, 0.98, 0.4] } else { [0.95, 0.9, 0.5].map(|c| c * baked_sun(n)) });
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let out = lit(&o, &g[0]);
        let most = out.iter().flat_map(|c| c.iter().copied()).fold(0.0f64, f64::max);
        assert!(most <= 1.0 + 0.012, "no channel lifted past 1 (the gain's byte is 1.1 % a step): {most:.4}");
        assert!(g[0].iter().all(|x| x.iter().all(|&v| v <= GAIN_CAP)), "no gain past the cap");
    }

    #[test]
    fn a_saturated_colour_does_not_clip() {
        // Flat planes (no directional fit): a lit white plane and a saturated red one in shade, lifted toward the white.
        let white = grid(10, [0.0; 3], 1, &|_, _| [0.8, 0.8, 0.8]);
        let red = grid(10, [1000.0, 0.0, 0.0], 1, &|_, _| [0.9, 0.12, 0.08]);
        let g = gains(&[white.mesh(), red.mesh()], &|_| Strength::Auto);
        let out = lit(&red, &g[1]);
        assert!(out.iter().all(|c| c[0] <= 1.0 + 0.012), "the red channel is not lifted past 1: {:.3}", out[50][0]);
        assert!(out[50][0] > 0.9 * 1.05, "and is lifted as far as it may go: {:.3}", out[50][0]);
    }

    #[test]
    fn a_dark_island_is_lifted_part_way() {
        // One material: a lit plane and, apart from it, a plane baked dark as a whole (a cave wall).
        let lit_plane = grid(12, [0.0, 0.0, 0.0], 1, &|_, _| [0.6, 0.62, 0.55]);
        let cave = grid(12, [1000.0, 0.0, 0.0], 1, &|_, _| [0.15, 0.16, 0.13]);
        let g = gains(&[lit_plane.mesh(), cave.mesh()], &|_| Strength::Auto);
        let out = lit(&cave, &g[1]);
        let l = luma(out[60]);
        assert!(l >= MIN_SHADED, "the dark island is lifted to at least {MIN_SHADED} ({l:.3})");
        assert!(l < 0.6 * MODEL_SHARE, "and not all the way to the lit plane ({l:.3})");
        assert!(g[0].is_empty(), "the lit plane keeps its colours");
    }

    #[test]
    fn black_stays_black_and_hue_stays() {
        // A flat plane: black paint in one corner, a green to brown change of hue at one luminance elsewhere.
        let o = grid(16, [0.0; 3], 1, &|x, y| {
            if x < 3 && y < 3 {
                [0.0, 0.0, 0.0]
            } else {
                let t = x as f64 / 15.0;
                let green = [0.20, 0.45, 0.10];
                let brown = [0.50, 0.33, 0.15];
                let c = [0, 1, 2].map(|k| green[k] * (1.0 - t) + brown[k] * t);
                let l = luma(c);
                c.map(|v| v * 0.4 / l)
            }
        });
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let out = lit(&o, if g[0].is_empty() { &[] } else { &g[0] });
        assert!(luma(out[0]) < NEAR_BLACK, "black paint stays black");
        for v in [40usize, 120, 200] {
            let before = linear(o.colors[v]);
            let a = [0, 1, 2].map(|k| before[k] / luma(before));
            let b = [0, 1, 2].map(|k| out[v][k] / luma(out[v]));
            assert!((0..3).all(|k| (a[k] - b[k]).abs() < 0.03), "the painted hue stays at vertex {v}: {a:?} {b:?}");
        }
    }

    #[test]
    fn black_paint_keeps_its_gain() {
        // A black outline whose few points are a little lighter than black, beside a lit plane of the same material:
        // the near-black vertices and the outline's region keep a gain of 1.
        let lit_plane = grid(10, [0.0; 3], 1, &|_, _| [0.7, 0.7, 0.7]);
        let outline = grid(10, [1000.0, 0.0, 0.0], 1, &|x, _| if x == 9 { [0.004; 3] } else { [0.0015; 3] });
        let g = gains(&[lit_plane.mesh(), outline.mesh()], &|_| Strength::Auto);
        assert!(g[1].is_empty() || g[1].iter().all(|x| encode(*x) == 0), "the outline keeps its paint: {:?}", g[1].iter().map(|x| x[1]).fold(0.0f64, f64::max));
        let welded = grid(10, [2000.0, 0.0, 0.0], 1, &|x, y| if x < 2 && y < 2 { [0.0015; 3] } else { [0.12; 3] });
        let g = gains(&[lit_plane.mesh(), welded.mesh()], &|_| Strength::Auto);
        assert!(encode(g[1][0]) == 0 && encode(g[1][11]) == 0, "a near-black vertex in a shaded region keeps a gain of 1");
        assert!(g[1][55][1] > 1.5, "while the shade beside it is lifted ({:.3})", g[1][55][1]);
    }

    #[test]
    fn the_shade_hue_moves_a_third_of_the_way() {
        // Undersides painted dark and blue, tops warm: the hue that follows the facing.
        let o = sphere(16, 24, [0.0; 3], 1, &|n, _, _| {
            let t = n[1].max(0.0);
            let hue = [0.95 * t + 0.55 * (1.0 - t), 0.9 * t + 0.75 * (1.0 - t), 0.6 * t + 1.25 * (1.0 - t)];
            hue.map(|c| c * baked_sun(n) * 0.8)
        });
        let g = gains(&[o.mesh()], &|_| Strength::Auto);
        let out = lit(&o, &g[0]);
        let share = |c: [f64; 3]| c[2] / (c[0] + c[1] + c[2]);
        let top = share(linear(o.colors[24 + 3]));
        let v = 13 * 24 + 5; // well under the equator
        let (before, after) = (share(linear(o.colors[v])), share(out[v]));
        let moved = (before - after) / (before - top);
        assert!((0.2..=0.5).contains(&moved), "the underside's blue moves about a third of the way to the top's ({moved:.3})");
    }

    #[test]
    fn the_cap_holds_in_deep_shade() {
        let lit_plane = grid(10, [0.0; 3], 1, &|_, _| [0.9, 0.9, 0.9]);
        let deep = grid(10, [1000.0, 0.0, 0.0], 1, &|_, _| [0.012, 0.012, 0.012]);
        let g = gains(&[lit_plane.mesh(), deep.mesh()], &|_| Strength::Auto);
        let most = g[1].iter().map(|x| x[1]).fold(0.0f64, f64::max);
        assert!((GAIN_CAP - 0.05..=GAIN_CAP).contains(&most), "deep shade takes the cap, no more ({most:.3})");
        let code = decode(encode([GAIN_CAP; 3]))[0];
        assert!((code - GAIN_CAP).abs() / GAIN_CAP < 0.012, "the cap is held by the byte ({code:.4})");
    }

    #[test]
    fn the_override_keeps_or_lifts() {
        let lit_plane = grid(10, [0.0; 3], 1, &|_, _| [0.7, 0.7, 0.7]);
        let shade = grid(10, [1000.0, 0.0, 0.0], 1, &|x, y| if (x + y) % 4 == 0 { [0.14; 3] } else { [0.2; 3] });
        let meshes = [lit_plane.mesh(), shade.mesh()];
        let kept = gains(&meshes, &|_| Strength::Fixed(0.0));
        assert!(kept.iter().all(Vec::is_empty), "debake 0 keeps every colour as painted");
        let auto = gains(&meshes, &|_| Strength::Auto)[1][51][1];
        let full = gains(&meshes, &|_| Strength::Fixed(1.0))[1][51][1];
        assert!(full > auto * 1.2, "debake 1 lifts more than the default ({auto:.3} to {full:.3})");
        let target = 0.7 * MODEL_SHARE;
        let lifted = lit(&shade, &gains(&meshes, &|_| Strength::Fixed(1.0))[1]);
        let mean = lifted.iter().map(|&c| luma(c)).sum::<f64>() / lifted.len() as f64;
        assert!((mean - target).abs() / target < 0.06, "debake 1 lifts the shade's mean to the target in full ({mean:.3} for {target:.3})");
    }

    #[test]
    fn the_table_gives_a_material_its_share() {
        let t = Overrides::parse("# note
model	material	class	debake
Cave	Wall_v		1
cave	Decal*		0
cave	Rock	metal
").unwrap();
        assert_eq!(t.strength("cave", "Wall_v"), Strength::Fixed(1.0));
        assert_eq!(t.strength("CAVE", "DecalLeaf"), Strength::Fixed(0.0), "a trailing * matches the names that begin so");
        assert_eq!(t.strength("cave", "Rock"), Strength::Auto, "an empty or missing cell is auto");
        assert_eq!(t.strength("other", "Wall_v"), Strength::Auto);
        assert!(Overrides::parse("model	material	debake
a	b	1.5
").is_err(), "a share past 1 is refused");
        assert!(Overrides::parse("model	material	debake
a	b	some
").is_err(), "a share that is not a number is refused");
        assert!(Overrides::parse("model	material
").is_err(), "a table without the column is refused");
        let _ = Overrides::shipped();
    }

    #[test]
    fn the_gain_byte_round_trips() {
        for g in [1.0, 1.013, 1.5, 2.0, 3.3, 4.0] {
            let back = decode(encode([g, g * 0.9, g.min(1.0)]));
            assert!((back[0] - g).abs() / g < 0.006, "{g} to {:?}", back);
        }
        assert_eq!(encode([1.0; 3]), 0, "a gain of 1 is the word 0");
    }
}
