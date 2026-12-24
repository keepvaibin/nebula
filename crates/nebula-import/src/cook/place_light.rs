// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Light a material lays over its colour by the thing's place in the world, by no coordinate of its mesh: the heat of the lava about the
//! foot of Melty Molten's rocks, floors and floating stones and of the Star Reactor's steps, a ramp from black to a hot yellow by the
//! height over the lava, and the bright edge that sweeps up Gateway's steps as they appear. It is no colour of the thing (Art leaves it
//! out). A record holds it as its light: the ramp is its emission's map, whose coordinate says PLACE, and the draw's own rows lay it
//! (rt_measure.rs byte 118, rt_glue.cpp rt_coordinates, rt_shade.hlsli rt_place_light).

use super::art_split::{self, Fetch};
use super::debake;
use super::debake_map::{Art, Picture};
use super::limits::NONE;
use super::model_ir::{MaterialIr, ModelIr};
use super::model_write::MeshStreams;

/// What a map word's coordinate says for a map laid by the place (surface_record.h, rt_map_places.h kRtMapByPlace).
pub const PLACE: u8 = 7;

/// The light where the ramp is white and the material adds it whole, cd/m2: a little under the lava's own (300, materials.tsv), so that a
/// rock's foot is as hot as what it stands in. At 75 Melty Molten's rocks had a pale rim and no heat.
pub const PLACE_CD: f32 = 280.0;

/// How far a ramp's texels may stand from their line's mean, and how dark its dark end is and how bright its bright one.
const RAMP_ACROSS: f64 = 0.15;
const RAMP_DARK: f64 = 0.02;
const RAMP_BRIGHT: f64 = 0.3;

const TEXEL: u8 = 8;
/// GX_CC_TEXA and GX_CA_TEXA: a stage's colour or alpha input that is its map's alpha.
const TEXEL_ALPHA: u8 = 9;
const ALPHA_TEXEL: u8 = 4;

/// Whether a picture is a ramp: every line of it one colour, from black at one end to light at the other.
pub fn ramp_of(w: usize, h: usize, texels: &[[u8; 4]]) -> bool {
    if w == 0 || h < 2 || texels.len() < w * h {
        return false;
    }
    let mut ends = [0.0f64; 2];
    let mut most = 0.0f64;
    for (y, line) in texels.chunks_exact(w).take(h).enumerate() {
        let mean = [0, 1, 2].map(|k: usize| line.iter().map(|t| f64::from(t[k])).sum::<f64>() / (w as f64 * 255.0));
        if line.iter().any(|t| (0..3).any(|k| (f64::from(t[k]) / 255.0 - mean[k]).abs() > RAMP_ACROSS)) {
            return false;
        }
        let bright = mean[0].max(mean[1]).max(mean[2]);
        most = most.max(bright);
        if y == 0 {
            ends[0] = bright;
        }
        if y + 1 == h {
            ends[1] = bright;
        }
    }
    let (dark, light) = (ends[0].min(ends[1]), ends[0].max(ends[1]));
    dark <= RAMP_DARK && light >= RAMP_BRIGHT && light >= most - RAMP_DARK
}

/// The map a material reads by the place in the world, and its coordinate: the first stage's that takes such a map's colour, where the
/// coordinate lays no other map. By the world's place as a projection from the draw's own rows (programs.rs coord_source).
pub fn placed(m: &MaterialIr) -> Option<(u8, u8)> {
    let stages = &m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())];
    let by_place = |coord: u8| {
        m.coords.get(usize::from(coord)).is_some_and(|c| {
            let mode = m.matrices.iter().find(|x| c.matrix != NONE && u32::from(x.slot) == c.matrix).map_or(0, |x| x.info & 0x3f);
            c.source == 0 && c.kind == 0 && super::programs::world_mode(mode) && !m.on_billboard
        })
    };
    let s = stages.iter().find(|s| s.map < 8 && s.color_in.contains(&TEXEL) && by_place(s.coord))?;
    stages.iter().all(|o| o.coord != s.coord || o.map == s.map || o.map > 7).then_some((s.map, s.coord))
}

/// A material whose every picture lies on a thing by the thing's place, through a flat projection the game holds still
/// (Hurry-Scurry's boards and their checks): the coordinate, and the two rows that make it from the model's own place. The
/// cook writes it into the mesh's first coordinate, which no map of such a material reads (`lay`), and the record reads its
/// picture by that. None for one thrown from a point, whose third row moves with the place: a sky's, a mirror's.
pub fn laid(m: &MaterialIr) -> Option<(u8, [[f32; 4]; 2])> {
    /// The game's mode of a thrown map, its turn and scale about the centre (no Maya bit).
    const PROJMAP: u8 = 8;
    let stages = &m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())];
    let mut reads = stages.iter().filter(|s| s.map < 8 && (s.color_in.contains(&TEXEL) || s.color_in.contains(&TEXEL_ALPHA) || s.alpha_in.contains(&ALPHA_TEXEL)));
    let coord = reads.next()?.coord;
    if m.on_billboard || !reads.all(|s| s.coord == coord) {
        return None;
    }
    let c = m.coords.get(usize::from(coord)).filter(|c| c.source == 0 && c.matrix != NONE)?;
    let x = m.matrices.iter().find(|x| u32::from(x.slot) == c.matrix && x.info == PROJMAP)?;
    let [up, down, third, _] = x.effect;
    let w = third[3];
    if third[..3] != [0.0; 3] || w == 0.0 {
        return None;
    }
    // [-1, 1] to texture space, v flipped (MaterialSources.cpp CoordMatrix::make), then textureMtx's turn and scale.
    let (sin, cos) = x.rotation.sin_cos();
    let mut rows = [[0.0f32; 4]; 2];
    for k in 0..4 {
        let shift = if k == 3 { [x.center[0], x.center[1]] } else { [0.0; 2] };
        let (a, b) = (0.5 * (up[k] + third[k]) / w - shift[0], 0.5 * (third[k] - down[k]) / w - shift[1]);
        rows[0][k] = x.scale[0] * (cos * a - sin * b);
        rows[1][k] = x.scale[1] * (sin * a + cos * b);
    }
    rows[0][3] += x.center[0] + x.translation[0];
    rows[1][3] += x.center[1] + x.translation[1];
    Some((coord, rows))
}

/// Writes the first coordinate of every mesh whose material lies by the place (`laid`), from its bind pose.
pub fn lay(ir: &ModelIr, meshes: &mut [MeshStreams], draw_matrices: &[(u8, u32)]) {
    let joints = debake::rest_joints(ir);
    for (mesh, shape) in meshes.iter_mut().zip(&ir.shapes) {
        let Some((_, rows)) = ir.materials.get(shape.material as usize).and_then(laid) else { continue };
        let matrix = |v: usize| {
            let n = mesh.matrices.get(v).copied().unwrap_or(mesh.single_matrix);
            draw_matrices.get(n as usize).copied().unwrap_or((1, 0))
        };
        let posed = debake::pose(&mesh.positions, &[], &mesh.indices, &joints, &matrix);
        if mesh.coordinates.is_empty() {
            mesh.coordinates.push(false);
            mesh.coords = vec![[0.0; 2]; posed.positions.len()];
        }
        mesh.coordinates[0] = true;
        let room = mesh.coordinates.len();
        for (v, p) in posed.positions.iter().enumerate() {
            mesh.coords[v * room] = rows.map(|r| (0..3).map(|k| f64::from(r[k]) * p[k]).sum::<f64>() as f32 + r[3]);
        }
    }
}

/// How much of a map a material adds to its colour, a channel each, where it only adds it: the same whatever its other maps and its
/// corners are. None where they weigh it (a pattern, a mask) or it adds none.
fn added(art: &Art, map: u8, coord: u8) -> Option<[f64; 3]> {
    const STEP: f64 = 1.0 / 64.0; // small: no stage between is cut off at white
    const APART: f64 = 0.02;
    let at = |ramp: f64, others: f64| {
        let maps = |f: Fetch| if f.map == map && f.coord == coord { [ramp; 4] } else { [others; 4] };
        art.sample(&maps, [[others; 4]; 2]).1
    };
    let of = |others: f64| {
        let (without, with) = (at(0.0, others), at(STEP, others));
        [0, 1, 2].map(|k: usize| (with[k] - without[k]) / STEP)
    };
    let (dark, light) = (of(0.0), of(0.25));
    let most = dark[0].max(dark[1]).max(dark[2]);
    ((0..3).all(|k| (dark[k] - light[k]).abs() <= APART && dark[k] > -APART) && most > APART).then_some(dark)
}

/// Whether a map read at `f` is light laid by the place and no colour of the thing (debake_map.rs reads it as black): one only added by
/// the stage that reads it, or a ramp that is only added whatever the stages between do to it.
pub fn is_no_colour(art: &Art, picture: &Picture, f: Fetch) -> bool {
    art_split::is_light_by_the_place(art.m, f.map, f.coord)
        || (art.m.coords.get(usize::from(f.coord)).is_some_and(|c| c.source == 0) && picture.ramp && added(art, f.map, f.coord).is_some())
}

/// A material's light by the place: the ramp's map and how much of it is added, a channel each, 0 to 1.
pub fn of(art: &Art) -> Option<(u8, [f64; 3])> {
    let (map, coord) = placed(art.m)?;
    art.laid.picture(art.m, map).filter(|(p, _)| p.ramp)?;
    added(art, map, coord).map(|w| (map, w.map(|v| v.clamp(0.0, 1.0))))
}

#[cfg(test)]
mod tests {
    use super::super::model_ir::{ChannelIr, CoordIr, CoordMatrixIr, ModelIr, ShapeIr, StageIr, TextureIr};
    use super::super::{hit_record, materials_table, pbr_pack};
    use super::*;
    use std::collections::BTreeMap;

    const BY_PLACE: u8 = 8; // the mode whose rows take the world's place

    fn stage(map: u8, coord: u8, color_in: [u8; 4]) -> StageIr {
        let alpha_in = [7, 7, 7, if map == 0 { 4 } else { 0 }];
        StageIr { map, coord, channel: 4, color_in, color_clamp: 1, alpha_in, alpha_clamp: 1, color_constant: 0x0C, alpha_constant: 0x1C, ..Default::default() }
    }
    /// A lit picture by the mesh's first coordinate, then `last` with map 1 through coordinate 1: a projection of `mode` from `source`.
    fn stone(last: [u8; 4], source: u8, mode: u8) -> MaterialIr {
        let matrix = CoordMatrixIr { slot: 0, projection: 0, info: mode, center: [0.0; 3], scale: [1.0; 2], rotation: 0.0, translation: [0.0; 2], effect: [[0.0; 4]; 4] };
        MaterialIr {
            pixel_stage_count: 2,
            stages: vec![stage(0, 0, [15, 8, 10, 15]), stage(1, 1, last)],
            channel_count: 1,
            channels: [ChannelIr { enable: 1, light_mask: 1, ..Default::default() }, ChannelIr::default(), ChannelIr::default(), ChannelIr::default()],
            material_color: [[255; 4]; 2],
            constants: [[204, 102, 51, 255]; 4],
            coords: vec![CoordIr { kind: 1, source: 4, matrix: NONE }, CoordIr { kind: 0, source, matrix: 0 }],
            matrices: vec![matrix],
            textures: vec![0, 1],
            swaps: [[0, 1, 2, 3]; 4],
            alpha_comp0: 7,
            alpha_comp1: 7,
            ..Default::default()
        }
    }
    /// 4 wide, 16 high, each line one colour: black at the top, a hot yellow at the bottom.
    fn ramp() -> Picture {
        Picture::new(4, 16, (0..64usize).map(|n| [(n / 4 * 17) as u8, (n / 4 * 12) as u8, 0, 255]).collect())
    }
    fn stripes() -> Picture {
        Picture::new(4, 16, (0..64usize).map(|n| if n % 2 == 0 { [0, 0, 0, 255] } else { [255, 200, 0, 255] }).collect())
    }
    fn light(m: MaterialIr, second: Picture) -> Option<(u8, [f64; 3])> {
        let texture = TextureIr { name: "Any".into(), wrap_s: 1, wrap_t: 0, levels: 1, format: 0, width: 4, height: 16, mipmap: 0, anisotropy: 0, min_filter: 1, mag_filter: 1, min_lod: 0.0, max_lod: 0.0, lod_bias: 0.0, record: 0 };
        let ir = ModelIr { textures: vec![texture.clone(), texture], materials: vec![m], ..Default::default() };
        let laid = super::super::debake_map::Laid { ir: &ir, pictures: vec![Some(stripes()), Some(second)], meshes: Vec::new(), posed: Vec::new() };
        let m = &ir.materials[0];
        let split = art_split::split(m).unwrap();
        of(&Art { laid: &laid, m, split: &split })
    }

    /// The heat about a rock: a constant's share of a ramp by the place added to its colour, or mixed over it, is its light, with that
    /// share. What lays a pattern, what multiplies, what the mesh or the look lays, and a picture that is no ramp, are none.
    #[test]
    fn a_ramp_by_the_place_is_the_things_light() {
        let share = [204.0 / 255.0, 102.0 / 255.0, 51.0 / 255.0];
        for last in [[15, 8, 14, 0], [15, 14, 8, 0], [0, 8, 14, 15]] {
            let (map, weight) = light(stone(last, 0, BY_PLACE), ramp()).unwrap_or_else(|| panic!("{last:?} is light"));
            assert_eq!(map, 1);
            assert!((0..3).all(|k| (weight[k] - share[k]).abs() < 0.02), "{last:?}: {weight:?}");
        }
        assert_eq!(light(stone([15, 0, 8, 15], 0, BY_PLACE), ramp()), None, "it multiplies the colour: a pattern");
        assert_eq!(light(stone([15, 8, 14, 0], 0, BY_PLACE), stripes()), None, "no ramp");
        assert_eq!(light(stone([15, 8, 14, 0], 4, BY_PLACE), ramp()), None, "laid by the mesh");
        assert_eq!(light(stone([15, 8, 14, 0], 1, 7), ramp()), None, "a painted reflection");
        assert_eq!(light(stone([15, 8, 14, 0], 0, 7), ramp()), None, "by the eye");
        // A coordinate that lays the colour's own map too can carry no rows of the ramp's own.
        let mut shared = stone([15, 8, 14, 0], 0, BY_PLACE);
        shared.stages[0].coord = 1;
        assert_eq!(light(shared, ramp()), None);
    }

    /// Hurry-Scurry's board: its one picture, the checks, by the place through the game's own projection (collapseplane.bdl).
    fn board() -> MaterialIr {
        let effect = [[0.0, 0.0, -0.02, 0.0], [-0.02, 0.0, 0.0, -0.0137], [0.0, 0.0, 0.0, 1.0], [0.0, 0.0, 0.0, 1.0]];
        let matrix = CoordMatrixIr { slot: 0, projection: 0, info: BY_PLACE, center: [0.5; 3], scale: [0.5; 2], rotation: 0.0, translation: [0.0; 2], effect };
        MaterialIr { pixel_stage_count: 1, stages: vec![stage(1, 0, [15, 0, 8, 15])], coords: vec![CoordIr { kind: 0, source: 0, matrix: 0 }], matrices: vec![matrix], ..Default::default() }
    }

    /// A picture laid by the place is written into the mesh's first coordinate: a known corner gets the coordinate the game's
    /// projection gives it there, and the rows are the board's alone, none for what is thrown from a point or read another way.
    #[test]
    fn a_picture_by_the_place_lies_on_the_mesh() {
        let ir = ModelIr { materials: vec![board()], shapes: vec![ShapeIr { material: 0, ..Default::default() }], ..Default::default() };
        let mut meshes = [MeshStreams { positions: vec![[200.0, 0.0, 200.0], [0.0; 3]], coordinates: vec![true], coords: vec![[9.0; 2]; 2], ..Default::default() }];
        lay(&ir, &mut meshes, &[]);
        for (v, wanted) in [(0, [-0.5, 1.503425]), (1, [0.5, 0.503425])] {
            let got = meshes[0].coord(v, 0);
            assert!((0..2).all(|k| (got[k] - wanted[k]).abs() < 1e-5), "corner {v}: {got:?}, wanted {wanted:?}");
        }
        let mut sky = board();
        sky.matrices[0].effect[2] = [-0.002, -1.0, -0.002, 500.0];
        assert_eq!(laid(&sky), None, "thrown from a point");
        let mut reflection = board();
        reflection.matrices[0].info = 7;
        assert_eq!(laid(&reflection), None, "by the eye");
        let mut two = board();
        two.pixel_stage_count = 2;
        two.stages.push(stage(0, 1, [15, 0, 8, 15]));
        two.coords.push(CoordIr { kind: 1, source: 4, matrix: NONE });
        assert_eq!(laid(&two), None, "another picture needs the mesh's coordinate");
    }

    #[test]
    fn a_ramp_is_lines_of_one_colour_from_black_to_light() {
        let is_ramp = |p: &Picture| p.ramp;
        assert!(is_ramp(&ramp()));
        let turned = Picture::new(4, 16, ramp().texels.iter().rev().copied().collect());
        assert!(is_ramp(&turned), "whichever end is dark");
        assert!(!is_ramp(&stripes()));
        assert!(!is_ramp(&Picture::new(4, 4, vec![[255; 4]; 16])), "one colour");
        let grey = Picture::new(4, 16, ramp().texels.iter().map(|t| t.map(|v| v / 2 + 90)).collect());
        assert!(!is_ramp(&grey), "no dark end: it would light the whole thing");
    }

    /// The art asks at every point it is read at, a finished picture some hundred thousand times: the answer is the picture's, and its
    /// texels are not read again for it. Read again each time, one game file did not end in forty minutes (Trial-fourteen, 12-22).
    #[test]
    fn a_ramp_is_found_once() {
        let mut picture = ramp();
        picture.texels = Vec::new();
        let texture = TextureIr { name: "Any".into(), wrap_s: 1, wrap_t: 0, levels: 1, format: 0, width: 4, height: 16, mipmap: 0, anisotropy: 0, min_filter: 1, mag_filter: 1, min_lod: 0.0, max_lod: 0.0, lod_bias: 0.0, record: 0 };
        let ir = ModelIr { textures: vec![texture.clone(), texture], materials: vec![stone([15, 8, 14, 0], 0, BY_PLACE)], ..Default::default() };
        let laid = super::super::debake_map::Laid { ir: &ir, pictures: vec![Some(stripes()), Some(ramp())], meshes: Vec::new(), posed: Vec::new() };
        let m = &ir.materials[0];
        let split = art_split::split(m).unwrap();
        assert!(is_no_colour(&Art { laid: &laid, m, split: &split }, &picture, Fetch { map: 1, coord: 1, warped: false, channel: 4 }));
    }

    /// The game's materials whose record's pictures lie by a later coordinate of the mesh (jumbodeathsandplanet's ridges, the pie
    /// fortresses' grass; Mario's face as one mod draws it).
    const LATER: &str = "dorayakifortressplanet/GrassMaskMat_v 1
jumbodeathsandplanet/JumboDeathSandMat_v 1
piefortress/GrassMaskMat_v 1
piefortresslow/GrassMaskMat_v 1
sunshinemario/_mat_head 2
sunshinemario/_mat_head(3) 2
sunshinemario/_mat_head(4) 2
sunshinemario/_mat_head(5) 1
sunshinemario/_mat_head(6) 1";
    /// Those with a light by the place, by model.
    const PLACED: &str = "floaterotakingfloatera 2, heavensdoorappearstepa 2, lavadomedplanet 3, lavadomedplanetmiddle 2, lavafloatingstepa 2, \
        lavafloatingstepb 2, lavafloatingstepc 2, lavafloatingstepd 3, lavahomefloaterb 3, lavahomeseesaw 4, lavarotateplanet 3, lavarotateplanetmiddle 2, \
        lavastepa 1, lavastepalow 1, lavastepb 1, lavastepblow 1, lavastepc 1, lavastepclow 1";

    /// Every material of the game's models (NEBULA_MODELS) by where its record's pictures lie: the lists above, no others; and what the
    /// tracer takes for granted of them: all of a record's pictures on one coordinate of the mesh, its colour's moved by the rows of a
    /// coordinate that reads that very map from it, and no cutout, whose holes are read by the mesh's first, on a later one.
    #[test]
    #[ignore = "NEBULA_MODELS names the models' folder"]
    fn the_games_records_by_coordinate() {
        let folder = std::env::var_os("NEBULA_MODELS").expect("NEBULA_MODELS");
        let mut files: Vec<_> = std::fs::read_dir(folder).unwrap().map(|f| f.unwrap().path()).filter(|p| p.extension().is_some_and(|e| e == "bdl" || e == "bmd")).collect();
        files.sort();
        let tables = super::super::census_invariants::shipped().unwrap();
        #[derive(Default)]
        struct Told {
            later: BTreeMap<String, u32>,
            placed: BTreeMap<String, (String, [f32; 3])>,
            /// Read through another coordinate than their stages' first colour is: how many, and which are cutouts.
            by_another: (usize, Vec<String>),
            broken: Vec<String>,
        }
        let (next, told) = (std::sync::atomic::AtomicUsize::new(0), std::sync::Mutex::new(Told::default()));
        let set = |slot: u32| (slot & materials_table::NO_TEXTURE != materials_table::NO_TEXTURE && slot >> 23 & 3 != 3 && slot >> 25 & 3 != 3).then_some(slot >> 20 & 7);
        std::thread::scope(|scope| {
            for _ in 0..std::thread::available_parallelism().map_or(4, |n| n.get()) {
                scope.spawn(|| while let Some(file) = files.get(next.fetch_add(1, std::sync::atomic::Ordering::Relaxed)) {
                    let model = file.file_stem().unwrap().to_str().unwrap().to_ascii_lowercase();
                    let Some(ir) = hit_record::twins_read(&std::fs::read(file).unwrap()) else { continue };
                    let laid = super::super::debake_map::Laid::new(&ir).unwrap();
                    let Ok(made) = pbr_pack::tests::surfaces_of(&model, &laid, &tables) else { continue };
                    for (material, s, base) in made {
                        let m = &ir.materials[material];
                        let name = format!("{model}/{}", m.name);
                        let by_place = set(s.texture[3]) == Some(u32::from(PLACE));
                        let on: std::collections::BTreeSet<u32> = s.texture[..3].iter().chain(s.texture[3..].iter().filter(|_| !by_place)).filter_map(|&t| set(t)).collect();
                        let mut told = told.lock().unwrap();
                        if on.len() > 1 {
                            told.broken.push(format!("{name}: on {on:?}"));
                        }
                        if by_place {
                            // The renderer gives a hot body by its name one light for all its emission (rt_material.hlsli kRtItemHot).
                            if hit_record::lava_or_sun(&model, &m.name.to_ascii_lowercase()) {
                                told.broken.push(format!("{name}: lit by the place and hot by its name"));
                            }
                            let map = m.textures[usize::from(placed(m).unwrap().0)] as usize;
                            told.placed.insert(name.clone(), (ir.textures[map].name.clone(), s.emission));
                        }
                        // A liquid's and a lava's picture is laid by what it is.
                        let Some(n) = set(s.texture[0]).filter(|_| s.thick.is_none()) else { continue };
                        if n != 0 {
                            told.later.insert(name.clone(), n);
                            if s.cover == 1 {
                                told.broken.push(format!("{name}: a cutout on {n}"));
                            }
                        }
                        let by = if s.read_by != 0 { s.read_by } else { base };
                        // A picture laid by the place is the mesh's first coordinate, and no row of a draw moves it.
                        if by == 0 && n == 0 && super::laid(m).is_some() {
                            continue;
                        }
                        let map = (s.texture[0] & materials_table::NO_TEXTURE) as u8;
                        let reads = |x: &StageIr| x.map == map && x.coord + 1 == by;
                        let from_it = by != 0 && m.coords.get(usize::from(by - 1)).is_some_and(|c| u32::from(c.source) == n + 4);
                        let bends = m.warp_orders.first().is_some_and(|o| (o[0] + 1, o[1]) == (by, map));
                        if !from_it || !(bends || m.stages[..(m.pixel_stage_count as usize).min(m.stages.len())].iter().any(reads)) {
                            told.broken.push(format!("{name}: map {map} moved by coordinate {by}, which does not read it"));
                        }
                        if s.read_by != 0 {
                            told.by_another.0 += 1;
                            if s.cover == 1 {
                                told.by_another.1.push(name);
                            }
                        }
                    }
                });
            }
        });
        let told = told.into_inner().unwrap();
        let later: Vec<String> = told.later.iter().map(|(name, n)| format!("{name} {n}")).collect();
        let mut models = BTreeMap::<&str, usize>::new();
        told.placed.keys().for_each(|name| *models.entry(name.split('/').next().unwrap()).or_default() += 1);
        let placed_in = models.iter().map(|(model, n)| format!("{model} {n}")).collect::<Vec<_>>().join(", ");
        println!("LATER\n{}\nPLACED {placed_in}\n{}", later.join("\n"), told.placed.iter().map(|(name, l)| format!("{name} {} {:.0?}", l.0, l.1)).collect::<Vec<_>>().join("\n"));
        println!("BY ANOTHER {}, cutouts {:?}", told.by_another.0, told.by_another.1);
        assert!(told.broken.is_empty(), "{:#?}", told.broken);
        assert_eq!((later.join("\n").as_str(), placed_in.as_str()), (LATER, PLACED));
        assert!(told.by_another.0 > 60, "the saucers' brushed rims, the volcano's columns and their like");
    }
}
