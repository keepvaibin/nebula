//! Corner tint: the form of a surface's record for an art whose corner colour is not a factor of its colour (a mask that
//! says which of two sands stands where, where the ridges show, where the lines of a grid are). The record reads one map,
//! or none, by a gain alone, and each corner carries the colour the art's stages put there, a linear number a channel,
//! in the words that take painted light out of the corners (model_write.rs rt_gains, rt_shade.hlsli rt_paint_at).

use super::super::art_split::{self};
use super::super::debake::{self, luma, srgb_to_linear, V3};
use super::super::debake_map::{Art, At};
use super::super::materials_table::{self, encoded, ArtColour, SurfaceRecord, ART_MOST};
use std::collections::BTreeMap;

/// Where in each triangle a corner's colour is found, and where how far off it is: never the same points.
const FOUND_AT: [[f64; 3]; 4] = [[0.8, 0.1, 0.1], [0.1, 0.8, 0.1], [0.1, 0.1, 0.8], [0.34, 0.33, 0.33]];
const JUDGED_AT: [[f64; 3]; 4] = [[0.55, 0.3, 0.15], [0.15, 0.55, 0.3], [0.3, 0.15, 0.55], [0.45, 0.45, 0.1]];
/// Rounds that sharpen the corners' colours from their first means.
const ROUNDS: usize = 4;

/// What a record and its corners hold of a material's art.
pub struct Tint {
    /// The record's gain: with no base and no vertex colour.
    pub art: ArtColour,
    /// The place in `choices` of the map the record reads.
    pub choice: usize,
    /// As Fit::off, at points the corners were not found from.
    pub off: f64,
    /// Each of the material's shapes: a colour a vertex, linear, as the game file holds it.
    pub shapes: Vec<(usize, Vec<V3>)>,
}

/// A point of a triangle: its corners' places among the joined ones, its shares of them, how much of the area it stands
/// for, and what the art shows there.
struct Point {
    shape: usize,
    at: At,
    place: [usize; 3],
    weight: f64,
    target: V3,
}

/// The corners of a material's triangles, those at one place with one normal joined (no seam between them), and the
/// points the colours are found and judged at. `level`, `over`: CleanMaterial's.
fn points(art: &Art, material: usize, level: f64, over: f64) -> (Vec<Point>, Vec<Point>, BTreeMap<(usize, usize), usize>, usize) {
    let mut joined: BTreeMap<[i64; 6], usize> = BTreeMap::new();
    let mut places = BTreeMap::new();
    let (mut found, mut judged) = (Vec::new(), Vec::new());
    for shape in art.laid.shapes_of(material) {
        let posed = &art.laid.posed[shape];
        for t in posed.indices.chunks_exact(3) {
            let corner = [0, 1, 2].map(|k: usize| t[k] as usize);
            let place = corner.map(|v| {
                let (p, n) = (posed.positions[v], posed.normals[v]);
                let key = [p[0], p[1], p[2], n[0], n[1], n[2]];
                let key = key.map(|x| (x * 1024.0).round() as i64);
                let next = joined.len();
                let place = *joined.entry(key).or_insert(next);
                places.insert((shape, v), place);
                place
            });
            let side = |a: usize| [0, 1, 2].map(|k: usize| posed.positions[corner[a]][k] - posed.positions[corner[0]][k]);
            let face = debake::cross(side(1), side(2));
            let weight = (debake::dot(face, face).sqrt() / 8.0).max(1e-9);
            for (shares, into) in [(&FOUND_AT, &mut found), (&JUDGED_AT, &mut judged)] {
                for &share in shares {
                    let at = At { corner, share };
                    let (held, open) = art.shown_with(shape, &at, false, None);
                    let own = art_split::hue_kept([held[0], held[1], held[2]], open);
                    let target = own.map(|v| srgb_to_linear((v / over).clamp(0.0, 1.0)) * level.exp2());
                    into.push(Point { shape, at, place, weight, target });
                }
            }
        }
    }
    let count = joined.len();
    (found, judged, places, count)
}

/// The gain alone, as the record's words hold it.
fn held(gain: V3) -> ArtColour {
    let art = ArtColour { gain: gain.map(|g| g as f32), ..ArtColour::MAP };
    SurfaceRecord::pack(&materials_table::Surface { art, ..materials_table::Surface::default() }).unpack().art
}

/// The record and the corners' colours nearest to the art of a lit surface: the record reading one of `choices`, each a
/// (map, coordinate) of the art or None for no map. A map is chosen over none only where it brings more of the art in than
/// `worth`. None where the material has no triangle.
pub fn fit(art: &Art, material: usize, level: f64, over: f64, choices: &[Option<(u8, u8)>], worth: f64) -> Option<Tint> {
    let (found, judged, places, count) = points(art, material, level, over);
    if found.is_empty() {
        return None;
    }
    let mut best: Option<(f64, Tint)> = None;
    for (choice, map) in choices.iter().enumerate() {
        let picture = map.and_then(|(map, coord)| art.laid.picture(art.m, map).map(|p| (p, coord)));
        let texel = |p: &Point| -> V3 {
            picture.map_or([1.0; 3], |((picture, wrap), coord)| {
                let c = picture.at(art.coordinate(p.shape, coord, &p.at), wrap);
                [c[0], c[1], c[2]]
            })
        };
        let texels: Vec<V3> = found.iter().map(texel).collect();
        let most = texels.iter().fold([1e-3f64; 3], |a, t| [0, 1, 2].map(|k: usize| a[k].max(t[k])));
        // The corners' colours by a gain of 1 first: the gain takes their 0.9 quantile, the corners what is left.
        let mut tint = vec![[1.0f64; 3]; count];
        let first = means(&found, &texels.iter().map(|t| t.map(srgb_to_linear)).collect::<Vec<_>>(), count);
        let gain = [0, 1, 2].map(|k: usize| {
            let values: Vec<f64> = first.iter().map(|f| f.0[k]).collect();
            let weights: Vec<f64> = first.iter().map(|f| f.1[k]).collect();
            let q = debake::quantile_of(&values, &weights, 0.9);
            // As encoded light; no texel pushed past white, where the record would turn its hue.
            let gain = if q <= 1.0 { encoded(q) } else { q.powf(1.0 / 2.2) };
            gain.min(1.0 / most[k]).clamp(0.02, f64::from(ART_MOST))
        });
        let own = held(gain);
        let read: Vec<V3> = texels.iter().map(|&t| own.at(t, [1.0; 3])).collect();
        for (place, (mean, weight)) in means(&found, &read, count).into_iter().enumerate() {
            for k in 0..3 {
                if weight[k] > 0.0 {
                    tint[place][k] = mean[k].clamp(0.0, 16.0);
                }
            }
        }
        for _ in 0..ROUNDS {
            let (mut up, mut down) = (vec![[0.0f64; 3]; count], vec![[0.0f64; 3]; count]);
            for (p, d) in found.iter().zip(&read) {
                for k in 0..3 {
                    let now: f64 = (0..3).map(|c| p.at.share[c] * tint[p.place[c]][k]).sum();
                    let short = p.target[k] - d[k] * now;
                    for c in 0..3 {
                        let by = p.at.share[c] * p.weight;
                        up[p.place[c]][k] += by * d[k] * short;
                        down[p.place[c]][k] += by * d[k] * d[k];
                    }
                }
            }
            for place in 0..count {
                for k in 0..3 {
                    if down[place][k] > 1e-12 {
                        tint[place][k] = (tint[place][k] + up[place][k] / down[place][k]).clamp(0.0, 16.0);
                    }
                }
            }
        }
        let tint: Vec<V3> = tint.into_iter().map(|t| debake::decode(debake::encode(t))).collect();
        let (mut apart, mut whole) = (0.0, 0.0);
        for p in &judged {
            let d = own.at(texel(p), [1.0; 3]);
            let gap = [0, 1, 2].map(|k: usize| (p.target[k] - d[k] * (0..3).map(|c| p.at.share[c] * tint[p.place[c]][k]).sum::<f64>()).abs());
            apart += p.weight * luma(gap);
            whole += p.weight * luma(p.target);
        }
        let off = apart / whole.max(1e-9);
        let cost = off + if map.is_some() { worth } else { 0.0 };
        if !matches!(&best, Some(b) if b.0 <= cost) {
            let shapes = art
                .laid
                .shapes_of(material)
                .map(|shape| {
                    let n = art.laid.meshes[shape].positions.len();
                    (shape, (0..n).map(|v| places.get(&(shape, v)).map_or([1.0; 3], |&place| tint[place])).collect())
                })
                .collect();
            best = Some((cost, Tint { art: own, choice, off, shapes }));
        }
    }
    best.map(|b| b.1)
}

/// At each joined corner, the mean of what the art shows over what the record reads there (`read`, a point of `found`
/// each), and the weight it stands on.
fn means(found: &[Point], read: &[V3], count: usize) -> Vec<(V3, V3)> {
    let (mut up, mut down) = (vec![[0.0f64; 3]; count], vec![[0.0f64; 3]; count]);
    for (p, d) in found.iter().zip(read) {
        for c in 0..3 {
            let by = p.at.share[c] * p.weight;
            for k in 0..3 {
                up[p.place[c]][k] += by * p.target[k];
                down[p.place[c]][k] += by * d[k];
            }
        }
    }
    up.into_iter()
        .zip(down)
        .map(|(u, d)| ([0, 1, 2].map(|k: usize| if d[k] > 1e-9 { u[k] / d[k] } else { 0.0 }), [0, 1, 2].map(|k: usize| if d[k] > 1e-9 { d[k] } else { 0.0 })))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::super::super::model_ir::{ArraysIr, Corner, GroupIr, MaterialIr, ModelIr, ShapeIr, StageIr, ATTR_COLOR0, ATTR_NORMAL};
    use super::super::super::debake_map::Laid;
    use super::*;

    /// A square whose corner colour is a mask: red says sand or not (stage 0 reads it as .rrra), green says ridge or not
    /// (stage 1 reads it as .ggga). Its left corners are (0, 255, 255), its right ones (255, 0, 255).
    fn masked() -> ModelIr {
        let swaps = [[0, 1, 2, 3], [0, 0, 0, 3], [1, 1, 1, 3], [0, 1, 2, 3]];
        let mut m = MaterialIr { name: "Sand_v".into(), pixel_stage_count: 2, swaps, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        // 15: nothing, 10: the corner's colour, 0: the stage before, 14: the constant.
        let stage = |raster_swap, color_constant, color_in| StageIr { map: 0xFF, coord: 0xFF, channel: 4, color_in, alpha_in: [7, 7, 7, 7], color_clamp: 1, alpha_clamp: 1, raster_swap, color_constant, ..Default::default() };
        // Stage 0: the sand's colour by the corner's red. Stage 1: that, and a quarter of white by the corner's green.
        m.stages = vec![stage(1, 0x0C, [15, 14, 10, 15]), stage(2, 6, [15, 14, 10, 0])];
        m.constants = [[255, 191, 64, 255]; 4];
        let mut arrays = ArraysIr::default();
        let mut group = GroupIr { attributes: ATTR_NORMAL | ATTR_COLOR0, ..Default::default() };
        for (n, (x, y)) in [(0.0f32, 0.0f32), (1.0, 0.0), (0.0, 1.0), (1.0, 1.0)].into_iter().enumerate() {
            arrays.positions.push([x * 100.0, 0.0, y * 100.0]);
            arrays.normals.push([0.0, 1.0, 0.0]);
            arrays.colors[0].push(if x == 0.0 { 0x00FF_FFFF } else { 0xFF00_FFFF });
            group.corners.push(Corner { position: n as u32, normal: n as u32, tangent: 0, binormal: 0, color: [n as u32, 0], coord: Vec::new(), matrix: 0, texture_matrix: Vec::new() });
        }
        group.indices = vec![0, 2, 1, 1, 2, 3];
        let mut ir = ModelIr { arrays, draw_matrices: vec![(0, 0)], ..Default::default() };
        ir.materials.push(m);
        ir.shapes.push(ShapeIr { groups: vec![group], material: 0, ..Default::default() });
        ir
    }

    #[test]
    fn a_mask_of_corner_colours_is_read_through_its_swap_tables() {
        let ir = masked();
        let laid = Laid::new(&ir).unwrap();
        let split = art_split::split(&ir.materials[0]).unwrap();
        let art = Art { laid: &laid, m: &ir.materials[0], split: &split };
        let made = fit(&art, 0, 0.0, 1.0, &[None], 0.005).unwrap();
        // The corners are joined by a straight line of light where the art is one of encoded values: near, not equal.
        let corner = |v: usize| {
            let (read, t) = (made.art.at([1.0; 3], [1.0; 3]), made.shapes[0].1[v]);
            [0, 1, 2].map(|k: usize| read[k] * t[k])
        };
        // Left: the ridge's quarter of white alone, a grey. Right: the sand alone.
        let at = |x: f64| laid.posed[0].positions.iter().position(|p| p[0] == x && p[2] == 0.0).unwrap();
        let (left, right) = (corner(at(0.0)), corner(at(100.0)));
        let sand = [255.0f64, 191.0, 64.0].map(|v| srgb_to_linear(v / 255.0));
        let ridge = srgb_to_linear(0.25);
        assert!(made.off < 0.3, "off {:.3}", made.off);
        for k in 0..3 {
            assert!((right[k] - sand[k]).abs() < 0.2, "the sand's corner is sand, channel {k}: {right:?} {sand:?}");
            assert!((left[k] - ridge).abs() < 0.16, "the ridge's corner is the ridge's grey, channel {k}: {left:?} {ridge}");
        }
    }
}
