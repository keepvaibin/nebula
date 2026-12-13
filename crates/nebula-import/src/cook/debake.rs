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
                // C-13: a table row's own key, `name` or `prefix*`, as a person wrote it for that material.
                *model == stem && name.strip_suffix('*').map_or(*name == material, |prefix| material.starts_with(prefix))
            })
            .map(|row| row.2)
    }

    pub fn strength(&self, stem: &str, material: &str) -> Strength {
        self.row(stem, material).unwrap_or(Strength::Auto)
    }
}

// ---- The whole split, in the bind pose, for every model ------------------------------------------------------------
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
// The gain (2^stops, STOPS either way) is S and A taken out; `cavity` is A itself, for detail finer than the pictures'
// own occlusion, and multiplies no direct light. A part passes when what is left does not follow the normal any more
// (CORRELATION); the rest are listed.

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
        let mut out = Occluders { nodes: Vec::with_capacity(faces.len()), triangles: Vec::new(), radius: 0.0 };
        if !faces.is_empty() {
            out.build(&mut faces[..], 0);
            out.triangles = faces.into_iter().map(|f| f.0).collect();
            let d = sub(out.nodes[0].high, out.nodes[0].low);
            out.radius = 0.5 * dot(d, d).sqrt();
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

    /// The nearest hit within `reach`.
    fn nearest(&self, from: V3, to: V3, reach: f64) -> Option<f64> {
        let inverse = to.map(|d| 1.0 / if d.abs() < 1e-12 { 1e-12f64.copysign(d) } else { d });
        let mut best = reach;
        let mut hit = false;
        // The tree halves at each step: 64 levels hold more triangles than a model can have.
        let mut stack = [0u32; 66];
        let mut top = usize::from(!self.nodes.is_empty());
        while top > 0 {
            top -= 1;
            let k = stack[top] as usize;
            let node = &self.nodes[k];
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
                stack[top] = k as u32 + 1;
                stack[top + 1] = node.at;
                top += 2;
                continue;
            }
            for &[a, e, f] in &self.triangles[node.at as usize..(node.at + node.count) as usize] {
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
                    (best, hit) = (t, true);
                }
            }
        }
        hit.then_some(best)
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
        let mut blocked = 0.0;
        for i in 0..RAYS {
            // Cosine-weighted, on a golden spiral turned by the vertex.
            let r2 = (i as f64 + 0.5) / RAYS as f64;
            let angle = std::f64::consts::TAU * (i as f64 * 0.618_033_988_749_895 + turn).fract();
            let (s, c) = angle.sin_cos();
            let (r, z) = (r2.sqrt(), (1.0 - r2).sqrt());
            let to = [0, 1, 2].map(|k: usize| t[k] * r * c + b[k] * r * s + normal[k] * z);
            if let Some(d) = self.nearest(from, to, reach) {
                let left = 1.0 - d / reach;
                blocked += left * left;
            }
        }
        1.0 - blocked / RAYS as f64
    }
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
    pub cavity: Vec<f64>,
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

/// Least squares of `y` over rows of `x`, weighted; the columns from `free` on carry a ridge, so a term the part's
/// shape cannot tell from another (a ball's height and its normal) shares the work and neither runs away.
pub fn least_squares(x: &[Vec<f64>], y: &[f64], w: &[f64], free: usize) -> Option<Vec<f64>> {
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
    let rows: Vec<Vec<f64>> = normals.iter().map(|n| vec![1.0, n[0], n[1], n[2]]).collect();
    let Some(c) = least_squares(&rows, value, &w, 1) else { return 0.0 };
    let explained: f64 = rows.iter().zip(&w).map(|(r, w)| w * (c[0] + c[1] * r[1] + c[2] * r[2] + c[3] * r[3] - mean).powi(2)).sum();
    (explained / spread).clamp(0.0, 1.0).sqrt()
}

pub fn quantile_of(values: &[f64], weight: &[f64], q: f64) -> f64 {
    quantile(values.iter().copied().zip(weight.iter().copied()).collect(), q)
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

/// A part's painted light and occlusion taken out.
pub fn unpaint(part: &Part, occluders: &Occluders) -> Unpainted {
    let n = part.posed.positions.len();
    let normals = &part.posed.normals;
    let weight = vertex_areas(part.posed);
    // Each vertex's own openness; vertices at one place with one normal share it.
    let mut known: HashMap<[i64; 6], f64> = HashMap::new();
    let cell = 1e4 / occluders.radius.max(1e-9);
    let cavity: Vec<f64> = (0..n)
        .map(|v| {
            let (p, d) = (part.posed.positions[v], normals[v]);
            let key = [p[0] * cell, p[1] * cell, p[2] * cell, d[0] * 64.0, d[1] * 64.0, d[2] * 64.0].map(|x| x.round() as i64);
            *known.entry(key).or_insert_with(|| occluders.open(p, d, v as u32))
        })
        .collect();
    let (bottom, top) = part.posed.positions.iter().fold((f64::MAX, f64::MIN), |(l, h), p| (l.min(p[1]), h.max(p[1])));
    let rise = (top - bottom).max(1e-9);
    let height: Vec<f64> = part.posed.positions.iter().map(|p| (p[1] - bottom) / rise - 0.5).collect();
    let (mut out, painted) =
        light_in(&Samples { paint: &part.paint, normals, height: &height, open: &cavity, weight: &weight, places: known.len(), flat: true });
    let light: Vec<f64> = part.paint.iter().map(|&c| luma(c)).collect();
    level(&mut out, part.albedo, part.range, &light, &weight, &painted);
    out.cavity = cavity;
    out
}

/// Points of a surface with paint on them: a mesh's vertices, or a map's texels where they lie on the mesh
/// (debake_map.rs). Each list is a point each.
pub struct Samples<'a> {
    pub paint: &'a [V3],
    pub normals: &'a [V3],
    /// Minus a half at the bottom, a half at the top.
    pub height: &'a [f64],
    /// The model's own openness there (Occluders::open).
    pub open: &'a [f64],
    /// Shares of the area: their sum is 1.
    pub weight: &'a [f64],
    /// How many of the points stand apart.
    pub places: usize,
    /// Where nothing smooth explains the paint, all its brightness may go (Cleaned::Flat): a mesh's paint, never a
    /// map, whose brightness is its drawing.
    pub flat: bool,
}

/// The light painted over a surface, in stops about its own mean (with its sign: lit is positive), and what the paint
/// is like without it. `stops` and `cavity` are left empty.
pub fn light_in(samples: &Samples) -> (Unpainted, Vec<f64>) {
    let &Samples { paint, normals, height, open, weight, places, flat } = samples;
    let n = paint.len();
    let light: Vec<f64> = paint.iter().map(|&c| luma(c)).collect();
    let (low, high) = (quantile_of(&light, weight, 0.02).max(PAINT_LEAST), quantile_of(&light, weight, 0.98).max(PAINT_LEAST));
    let spread = (high / low).log2();
    let before = facing_correlation(normals, &light, weight);
    let mut out = Unpainted { stops: Vec::new(), cavity: Vec::new(), state: Cleaned::Even, before, after: before, within: before, occlusion: 0.0, tints: 1, spread };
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
    let rows: Vec<Vec<f64>> = (0..n)
        .map(|v| {
            let mut row = vec![0.0; count];
            row[tint[v]] = 1.0;
            row.extend_from_slice(&harmonics(normals[v])[..directions]);
            if with_height {
                row.push(height[v]);
                row.push(open[v].max(0.05).log2());
            }
            row
        })
        .collect();
    // Robust (Huber): a painted mark or a black seam is the artist's, and does not bend the light's fit.
    let mut w = weight.to_vec();
    let mut terms: Option<Vec<f64>> = None;
    for _ in 0..12 {
        let Some(mut c) = least_squares(&rows, &log, &w, count) else { break };
        if with_height && c[c.len() - 1] < 0.0 {
            // Paint that brightens where the model closes in is not occlusion: fit without it.
            let last = c.len() - 1;
            let without: Vec<Vec<f64>> = rows.iter().map(|r| r[..last].to_vec()).collect();
            if let Some(d) = least_squares(&without, &log, &w, count) {
                c = d;
            }
            c.resize(last + 1, 0.0);
            c[last] = 0.0;
        }
        let off: Vec<f64> = rows.iter().zip(&log).map(|(r, y)| (y - r.iter().zip(&c).map(|(a, b)| a * b).sum::<f64>()).abs()).collect();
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
    let mut painted: Vec<f64> = rows.iter().map(|r| r[count..].iter().zip(&terms[count..]).map(|(a, b)| a * b).sum()).collect();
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
        let plain: Vec<Vec<f64>> = rows.iter().map(|r| r[..count + directions].to_vec()).collect();
        let Some(c) = least_squares(&plain, &now, weight, count) else { break };
        for (p, row) in painted.iter_mut().zip(&plain) {
            let lift: f64 = 1.0 + row[count..].iter().zip(&c[count..]).map(|(a, b)| a * b).sum::<f64>();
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
        let plain: Vec<Vec<f64>> =
            normals.iter().map(|&d| std::iter::once(1.0).chain(harmonics(d)[..directions].iter().copied()).collect()).collect();
        let mut one = painted.clone();
        for _ in 0..24 {
            let now = left(&one);
            let mean: f64 = now.iter().zip(weight).map(|(v, w)| v * w).sum::<f64>().max(1e-12);
            let now: Vec<f64> = now.iter().map(|v| v / mean).collect();
            if facing_correlation(normals, &now, weight) < 0.25 * CORRELATION {
                break;
            }
            let Some(c) = least_squares(&plain, &now, weight, 1) else { break };
            for (p, row) in one.iter_mut().zip(&plain) {
                let lift: f64 = row.iter().zip(&c).map(|(a, b)| a * b).sum::<f64>();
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
    let after = mean(&|v| (lit - painted[v]).clamp(-STOPS, STOPS));
    let now = albedo * after / before;
    // No surface is brighter than the brightest its paint shows, nor outside its substance's range.
    let most = albedo * quantile_of(light, weight, 0.98).max(before) / before;
    let shift = if now > 0.0 { (now.min(most).clamp(range[0], range[1]) / now).log2() } else { 0.0 };
    out.stops = painted.iter().map(|p| (lit - p + shift).clamp(-STOPS, STOPS)).collect();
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
        assert!(out.cavity[middle] < 0.3, "and its occlusion kept apart");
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
