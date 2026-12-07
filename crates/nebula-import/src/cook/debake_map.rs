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
use super::texture;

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
}
