//! ModelIr to the flat block native/include/nebula_model.h describes.

use super::constant_rows;
use super::mesh_order;
use super::model_ir::*;
use super::pn_aen;
use super::pipeline_list;
use super::programs::{self, Written};
use anyhow::{bail, Context, Result};
use std::collections::HashMap;

pub const MAGIC: u32 = 0x4C44_4D4E;
pub const VERSION: u32 = 14;
/// The header's room in words: magic, version, size, flags, the section count and the table's place, then zero.
pub const HEADER_WORDS: usize = 28;
/// NebulaModelSection.flags: a reader that does not know the section refuses the file.
pub const SECTION_REQUIRED: u32 = 1;
pub const SECTION_BYTES: usize = 24;
pub const JOINT_BYTES: usize = 96;
pub const MESH_BYTES: usize = 100;
pub const MESH_COORD_BYTES: usize = 4;
pub const MATL_BYTES: usize = 64;
/// MSRC: a material's sources (NebulaModelSources).
pub const SOURCES_BYTES: usize = 252;
/// COOR: a coordinate (NebulaModelCoordinate).
pub const COORDINATE_BYTES: usize = 8;
pub const SLOT_BYTES: usize = 8;
pub const FORM_BYTES: usize = 80;
pub const TEXTURE_BYTES: usize = 20;
pub const SAMPLER_BYTES: usize = 20;
pub const COORD_MATRIX_BYTES: usize = 104;

pub const MESH_NORMAL: u32 = 1 << 0;
pub const MESH_COLOR0: u32 = 1 << 1;
pub const MESH_COLOR1: u32 = 1 << 2;
pub const MESH_TANGENTS: u32 = 1 << 3;
/// NebulaModelMeshCoord.stream for a coordinate the mesh has none of.
pub const MESH_NO_COORD: u8 = 0xFF;
/// NebulaModelSlot.uses
pub const SLOT_USES_MAP: u8 = 1 << 0;
pub const SLOT_USES_COORD: u8 = 1 << 1;
pub const SLOT_NO_MAP: u16 = 0xFFFF;

/// A texture's sampler as the renderer takes it (nebula_model.h NebulaModelSampler, FRAME-MODEL 2.10), decoded from
/// the disc's codes: wrap codes as they are (0 clamp, 1 repeat, 2 mirror); minification codes 1, 3 and 5 linear;
/// 0 and 1 the first level only, 2 and 3 the nearest level, 4 and 5 between levels; magnification linear but for 0.
pub fn sampler_bytes(t: &TextureIr) -> [u8; SAMPLER_BYTES] {
    let mut s = [0u8; SAMPLER_BYTES];
    s[0] = t.wrap_s;
    s[1] = t.wrap_t;
    s[2] = u8::from(matches!(t.min_filter, 1 | 3 | 5));
    s[3] = u8::from(t.mag_filter != 0);
    s[4] = match t.min_filter {
        0 | 1 => 0,
        2 | 3 => 1,
        _ => 2,
    };
    s[5] = t.anisotropy;
    s[8..12].copy_from_slice(&t.min_lod.to_le_bytes());
    s[12..16].copy_from_slice(&t.max_lod.to_le_bytes());
    s[16..20].copy_from_slice(&t.lod_bias.to_le_bytes());
    s
}

/// NebulaModelFormEntry.kind (nebula_model.h NEBULA_FORM_KIND_*, FRAME-MODEL 2.9): what a form is to the passes.
pub const FORM_KIND_OPAQUE: u8 = 0;
pub const FORM_KIND_ALPHA_TESTED: u8 = 1;
pub const FORM_KIND_BLENDED: u8 = 2;

/// A form's kind: blended when its material is translucent (MATL's flag, 12's `mode & 3` is 0), alpha-tested when its
/// programs test alpha and it is not blended, else opaque. No kind is water: no rule from a material's own data tells
/// water from the other translucent materials (FRAME-MODEL 2.9).
pub fn form_kind(translucent: bool, alpha_test: bool) -> u8 {
    if translucent {
        FORM_KIND_BLENDED
    } else if alpha_test {
        FORM_KIND_ALPHA_TESTED
    } else {
        FORM_KIND_OPAQUE
    }
}

/// A pipeline's fixed state as one word (nebula_model.h NEBULA_STATE_*).
pub fn pipeline_state(m: &MaterialIr) -> u32 {
    let (op, src, dst) = (u32::from(m.blend_type), u32::from(m.blend_src), u32::from(m.blend_dst));
    let blend = op | if op == 1 { src << 2 | dst << 6 } else { 0 };
    let test = m.depth_test != 0;
    let depth = if test { 1 << 10 | u32::from(m.depth_func) << 11 } else { 0 } | if m.depth_write != 0 { 1 << 14 } else { 0 };
    blend | depth | u32::from(m.cull) << 15 | 1 << 17 | 1 << 19
}

pub fn name_hash(text: &str) -> u32 {
    let mut h = 0x811C_9DC5u32;
    for c in text.chars() {
        h = (h ^ (c as u32 & 0xFF)).wrapping_mul(0x0100_0193);
    }
    h
}

/// NEBULA_COORD_INPUT_*: what a coordinate is made from, named. The console's generator codes are this function's input.
pub const COORD_INPUT_POSITION: u8 = 0;
pub const COORD_INPUT_NORMAL: u8 = 1;
pub const COORD_INPUT_TANGENT: u8 = 2;
pub const COORD_INPUT_BINORMAL: u8 = 3;
pub const COORD_INPUT_COLOR: u8 = 4;
pub const COORD_INPUT_UV0: u8 = 16;
/// An input no program reads (a generator no stage names that the cook could not turn into one of the above).
pub const COORD_INPUT_NONE: u8 = 0xFF;

/// A coordinate's input by name from the console's generator: a colour generator (type 10, or source 32 and 33) is the
/// vertex colour; sources 0 to 3 are the position, the normal, the tangent and the binormal; 4 to 19 a mesh coordinate.
pub fn coord_input(c: &CoordIr) -> u8 {
    if c.kind == 10 {
        return COORD_INPUT_COLOR;
    }
    match c.source {
        0 => COORD_INPUT_POSITION,
        1 => COORD_INPUT_NORMAL,
        2 => COORD_INPUT_TANGENT,
        3 => COORD_INPUT_BINORMAL,
        4..=19 => COORD_INPUT_UV0 + (c.source - 4),
        32 | 33 => COORD_INPUT_COLOR,
        _ => COORD_INPUT_NONE,
    }
}

/// How many rows a coordinate has: three for a projection (the console's type 0), else two.
pub fn coord_rows(c: &CoordIr) -> u8 {
    if c.kind == 0 {
        3
    } else {
        2
    }
}

/// A cooked matrix's mode (NEBULA_COORD_MODE_*) and SRT order (NEBULA_COORD_ORDER_*: 0 basic, 1 Maya), from the console's one
/// byte: the mode in bits 0 to 5, the order in bit 7.
pub fn matrix_mode(info: u8) -> u8 {
    info & 0x3F
}
pub fn matrix_order(info: u8) -> u8 {
    (info >> 7) & 1
}

/// A material's slots: slot n is map n, coordinate n and matrix n. Its texture, the map its coordinate's scale comes from,
/// and whether its stages and warp orders read the map and the coordinate (255 names neither).
pub fn material_slots(m: &MaterialIr) -> Vec<(u32, u16, u8)> {
    let mut count = m.textures.len().max(m.coords.len()).max(m.coordinate_maps.len());
    for stage in &m.stages {
        for n in [stage.coord, stage.map] {
            if n != 255 {
                count = count.max(usize::from(n) + 1);
            }
        }
    }
    for order in &m.warp_orders {
        if order[0] != 255 {
            count = count.max(usize::from(order[0]) + 1);
        }
    }
    for t in &m.matrices {
        count = count.max(usize::from(t.slot) + 1);
    }
    if let Some((slot, _)) = m.normal_map {
        count = count.max(usize::from(slot) + 1);
    }
    for slot in pbr_slots(m) {
        count = count.max(usize::from(slot) + 1);
    }
    let mut out: Vec<(u32, u16, u8)> = (0..count)
        .map(|n| {
            let map = m.coordinate_maps.get(n).copied().unwrap_or(255);
            (m.textures.get(n).copied().unwrap_or(NONE), if map == 255 { SLOT_NO_MAP } else { u16::from(map) }, 0)
        })
        .collect();
    for stage in &m.stages {
        if stage.coord != 255 {
            out[usize::from(stage.coord)].2 |= SLOT_USES_COORD;
        }
        if stage.map != 255 {
            out[usize::from(stage.map)].2 |= SLOT_USES_MAP;
        }
    }
    // A normal map is read in the lit form's pixel stage, through its own slot (MaterialIr normal_map).
    if let Some((slot, _)) = m.normal_map {
        out[usize::from(slot)].2 |= SLOT_USES_COORD | SLOT_USES_MAP;
    }
    // So are a glTF material's metal-roughness and occlusion maps (MaterialIr pbr).
    for slot in pbr_slots(m) {
        out[usize::from(slot)].2 |= SLOT_USES_COORD | SLOT_USES_MAP;
    }
    for order in &m.warp_orders {
        if order[0] != 255 {
            out[usize::from(order[0])].2 |= SLOT_USES_COORD;
        }
    }
    out
}

/// The slots a glTF material's lit template samples (MaterialIr pbr): its metal-roughness map and its occlusion map.
pub fn pbr_slots(m: &MaterialIr) -> Vec<u8> {
    let Some(p) = m.pbr else { return Vec::new() };
    let mut out: Vec<u8> = p.metal_rough.into_iter().chain(p.occlusion.map(|(slot, _)| slot)).collect();
    out.dedup();
    out
}

/// A mesh's streams, every corner of the shape's groups once.
#[derive(Default, Clone)]
pub struct MeshStreams {
    pub attributes: u32,
    /// Which coordinate numbers it has; `coords` holds as many per vertex (zeros where it has none).
    pub coordinates: Vec<bool>,
    pub positions: Vec<[f32; 3]>,
    pub normals: Vec<[f32; 3]>,
    pub colors: Vec<u32>,
    pub coords: Vec<[f32; 2]>,
    pub colors1: Vec<u32>,
    pub tangents: Vec<[[f32; 3]; 2]>,
    pub matrices: Vec<u32>,
    pub indices: Vec<u32>,
    pub single_matrix: u32,
    /// The plain mesh's vertices; those past it are refinement's.
    pub base_vertices: u32,
    pub refined_indices: Vec<u32>,
    /// The largest bow of a plain edge the refined triangles round (pn_aen), model units; 0 with none.
    pub refined_bow: f32,
}

impl MeshStreams {
    pub fn has_coord(&self, k: usize) -> bool {
        self.coordinates.get(k).copied().unwrap_or(false)
    }
    /// Vertex i's coordinate k.
    pub fn coord(&self, i: usize, k: usize) -> [f32; 2] {
        self.coords[i * self.coordinates.len() + k]
    }
    fn push_coords(&mut self, uv: &[[f32; 2]]) {
        for k in 0..self.coordinates.len() {
            self.coords.push(uv.get(k).copied().unwrap_or([0.0; 2]));
        }
    }
}

#[derive(PartialEq, Eq, Hash)]
struct CornerKey {
    position: u32,
    normal: u32,
    tangent: u32,
    binormal: u32,
    color: [u32; 2],
    coord: Vec<u32>,
    matrix: u32,
    nbt: bool,
}

pub fn corner_normal(a: &ArraysIr, attr: u64, c: &Corner) -> [[f32; 3]; 3] {
    let at3 = |i: u32| a.normals.get(i as usize).copied().unwrap_or([0.0; 3]);
    if attr & ATTR_NBT != 0 {
        if attr & ATTR_NBT_THREE != 0 {
            return [at3(c.normal), at3(c.tangent), at3(c.binormal)];
        }
        let n = a.nbt.get(c.normal as usize).copied().unwrap_or([0.0; 9]);
        return [[n[0], n[1], n[2]], [n[3], n[4], n[5]], [n[6], n[7], n[8]]];
    }
    if attr & ATTR_NORMAL != 0 {
        return [at3(c.normal), [0.0; 3], [0.0; 3]];
    }
    [[0.0; 3]; 3]
}

/// A shape's groups as one mesh. Each corner's matrix resolves through its group's table, an entry of NEBULA_NONE32 keeping
/// the previous group's. With `refined` (the shape's part of the model's watertight surface, pn_aen) the refined
/// triangles follow: they name the plain mesh's vertices where they use a corner, and the refinement's own vertices,
/// appended after the plain mesh, where they use a point it made.
pub fn flatten(a: &ArraysIr, shape: &ShapeIr, refined: Option<&pn_aen::ShapeRefine>) -> Result<MeshStreams> {
    let mut out = MeshStreams::default();
    out.coordinates = vec![false; shape.groups.iter().map(|g| g.coordinates.len()).max().unwrap_or(0)];
    for group in &shape.groups {
        for (k, &present) in group.coordinates.iter().enumerate() {
            out.coordinates[k] |= present;
        }
    }
    // Only coordinates some group carries take room.
    while out.coordinates.last() == Some(&false) {
        out.coordinates.pop();
    }
    let room = out.coordinates.len();
    let mut seen: HashMap<CornerKey, u32> = HashMap::new();
    let tables = pn_aen::group_tables(shape);
    let mut mesh_of: Vec<Vec<u32>> = Vec::with_capacity(shape.groups.len());
    for (group, table) in shape.groups.iter().zip(&tables) {
        let attr = group.attributes;
        if attr & ATTR_NORMAL != 0 {
            out.attributes |= MESH_NORMAL;
        }
        if attr & ATTR_NBT != 0 {
            out.attributes |= MESH_TANGENTS;
        }
        for k in 0..2 {
            if attr & (ATTR_COLOR0 << k) != 0 {
                out.attributes |= MESH_COLOR0 << k;
            }
        }
        let mut of = vec![u32::MAX; group.corners.len()];
        for &i in &group.indices {
            let c = &group.corners[i as usize];
            let resolved = pn_aen::resolved_matrix(table, attr, c);
            let mut key = CornerKey {
                position: c.position,
                normal: 0,
                tangent: 0,
                binormal: 0,
                color: [0; 2],
                coord: (0..room).map(|k| if group.has_coord(k) { c.coord_at(k) } else { 0 }).collect(),
                matrix: resolved,
                nbt: attr & ATTR_NBT != 0,
            };
            if attr & ATTR_NORMAL != 0 {
                key.normal = c.normal;
                key.tangent = c.tangent;
                key.binormal = c.binormal;
            }
            for k in 0..2 {
                if attr & (ATTR_COLOR0 << k) != 0 {
                    key.color[k] = c.color[k];
                }
            }
            let next = out.positions.len() as u32;
            let index = *seen.entry(key).or_insert(next);
            if index == next {
                out.positions.push(a.positions.get(c.position as usize).copied().unwrap_or([0.0; 3]));
                let n = corner_normal(a, attr, c);
                out.normals.push(n[0]);
                out.tangents.push([n[1], n[2]]);
                out.colors.push(if attr & ATTR_COLOR0 != 0 { a.colors[0].get(c.color[0] as usize).copied().unwrap_or(0) } else { 0 });
                out.colors1.push(if attr & (ATTR_COLOR0 << 1) != 0 { a.colors[1].get(c.color[1] as usize).copied().unwrap_or(0) } else { 0 });
                for k in 0..room {
                    out.coords.push(if group.has_coord(k) { a.coord(k, c.coord_at(k)) } else { [0.0; 2] });
                }
                out.matrices.push(resolved);
            }
            of[i as usize] = index;
            out.indices.push(index);
        }
        mesh_of.push(of);
    }
    out.base_vertices = out.positions.len() as u32;
    if let Some(r) = refined.filter(|r| !r.indices.is_empty()) {
        let at = out.base_vertices;
        for v in &r.added {
            out.positions.push(v.position);
            out.normals.push(v.normal);
            out.tangents.push([[0.0; 3]; 2]);
            out.colors.push(v.color0);
            out.colors1.push(v.color1);
            out.push_coords(&v.uv);
            out.matrices.push(v.matrix);
        }
        for x in &r.indices {
            out.refined_indices.push(match *x {
                pn_aen::RefIndex::Corner { group, corner } => {
                    let i = mesh_of.get(group as usize).and_then(|of| of.get(corner as usize)).copied().unwrap_or(u32::MAX);
                    if i == u32::MAX {
                        bail!("a refined triangle names corner {corner} of group {group}, which no plain triangle uses");
                    }
                    i
                }
                pn_aen::RefIndex::Added(i) => at + i,
            });
        }
        out.refined_bow = r.bow;
    }
    let first = out.matrices.first().copied().unwrap_or(0);
    out.single_matrix = if out.matrices.iter().all(|&m| m == first) { first } else { NONE };
    Ok(out)
}

/// A model's meshes as the cook writes them, and the draw tables they name: the model's own, with the envelopes,
/// draw matrices and inverse binds its refined vertices that blend joints added after them (pn_aen).
pub struct ModelMeshes {
    pub meshes: Vec<MeshStreams>,
    pub draw_matrices: Vec<(u8, u32)>,
    pub envelopes: Vec<Vec<(u32, f32)>>,
    pub inverse_binds: Vec<[f32; 12]>,
    pub refine: pn_aen::ModelRefine,
}

/// The model's watertight surface (pn_aen::refine_model), then each shape as one mesh with it.
pub fn model_meshes(ir: &ModelIr) -> Result<ModelMeshes> {
    let refine = pn_aen::refine_model(ir)?;
    let meshes = ir.shapes.iter().enumerate().map(|(i, s)| flatten(&ir.arrays, s, refine.shapes.get(i).and_then(Option::as_ref))).collect::<Result<Vec<_>>>()?;
    Ok(ModelMeshes { meshes, draw_matrices: refine.draw_matrices.clone(), envelopes: refine.envelopes.clone(), inverse_binds: refine.inverse_binds.clone(), refine })
}

struct Blob(Vec<u8>);

impl Blob {
    fn align(&mut self, n: usize) {
        while self.0.len() % n != 0 {
            self.0.push(0);
        }
    }
    fn at(&self) -> u32 {
        self.0.len() as u32
    }
    fn u8(&mut self, v: u8) {
        self.0.push(v);
    }
    fn u16(&mut self, v: u16) {
        self.0.extend_from_slice(&v.to_le_bytes());
    }
    fn u32(&mut self, v: u32) {
        self.0.extend_from_slice(&v.to_le_bytes());
    }
    fn f32(&mut self, v: f32) {
        self.0.extend_from_slice(&v.to_le_bytes());
    }
    fn fs(&mut self, v: &[f32]) {
        for &x in v {
            self.f32(x);
        }
    }
    fn patch32(&mut self, at: usize, v: u32) {
        self.0[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
}

/// Which mesh corners the program reads comes with the generator; here a mesh holds what its source held.
pub(super) fn mesh_bounds(positions: &[[f32; 3]]) -> ([f32; 3], [f32; 3]) {
    if positions.is_empty() {
        return ([0.0; 3], [0.0; 3]);
    }
    let (mut min, mut max) = ([f32::MAX; 3], [f32::MIN; 3]);
    for p in positions {
        for k in 0..3 {
            min[k] = min[k].min(p[k]);
            max[k] = max[k].max(p[k]);
        }
    }
    (min, max)
}

pub fn write(ir: &ModelIr, stem: &str, written: &Written, pipelines: &mut pipeline_list::Pipelines) -> Result<Vec<u8>> {
    write_model(ir, stem, written, pipelines, true)
}

/// write; `tracer` false leaves out the sections only the tracer reads (RTMT), as a test's reference for the raster's own.
fn write_model(ir: &ModelIr, stem: &str, written: &Written, pipelines: &mut pipeline_list::Pipelines, tracer: bool) -> Result<Vec<u8>> {
    // The game binds a clip's tracks by these hashes (Clip::bind, ModelData::findMaterial): two names a clip could
    // tell apart must not share one, or the tracks land on the wrong joint or material with nothing said.
    for (kind, names) in [
        ("joint", ir.joints.iter().map(|j| j.name.as_str()).collect::<Vec<_>>()),
        ("material", ir.materials.iter().map(|m| m.name.as_str()).collect::<Vec<_>>()),
    ] {
        let mut seen: HashMap<u32, &str> = HashMap::new();
        for name in names {
            match seen.insert(name_hash(name), name) {
                Some(other) if other != name => {
                    bail!("{stem}: the {kind}s \"{other}\" and \"{name}\" share a name hash: a clip bound to one would drive the other")
                }
                _ => {}
            }
        }
    }
    let ModelMeshes { meshes: mut flat, draw_matrices, envelopes, inverse_binds, refine } = model_meshes(ir)?;
    // What each material's alpha is (opacity_symbolic), the cutouts' coverage kept through their maps' generated levels,
    // then each card trimmed to the texels that can pass (card_trim): all before a mesh's record is written.
    let opacity = super::opacity_symbolic::classify_model(ir, &flat);
    let mut records = ir.records.clone();
    cutout_coverage(ir, &opacity, &mut records)?;
    let (bent, _trim) = super::card_trim::trim_and_bend(ir, &mut flat, &opacity, &records);
    let mut b = Blob(vec![0u8; HEADER_WORDS * 4]);
    let mut strings: Vec<(usize, String)> = Vec::new();
    // Joints.
    let joints_at = b.at();
    let mut first_mesh = 0u32;
    for j in &ir.joints {
        b.fs(&j.scale);
        for r in j.rotation {
            b.f32(r);
        }
        b.u32(j.parent);
        b.fs(&j.translation);
        b.f32(j.radius);
        b.fs(&j.min);
        b.fs(&j.max);
        b.u32(j.child);
        b.u32(j.younger);
        b.u32(first_mesh);
        b.u32(j.meshes.len() as u32);
        first_mesh += j.meshes.len() as u32;
        b.u8(j.kind);
        b.u8(j.scale_compensate);
        b.u8(j.billboard);
        b.u8(0);
        strings.push((b.0.len(), j.name.clone()));
        b.u32(0);
        b.u32(name_hash(&j.name));
    }
    // The walk: depth first through children, each joint left once its children are done, then its younger.
    let steps_at = b.at();
    let mut steps = 0u32;
    if !ir.joints.is_empty() {
        // Roots are the parentless joints linked as they came.
        let mut stack: Vec<(u32, bool)> = Vec::new();
        for (i, j) in ir.joints.iter().enumerate().rev() {
            if j.parent == NONE {
                stack.push((i as u32, false));
            }
        }
        while let Some((j, leaving)) = stack.pop() {
            let joint = &ir.joints[j as usize];
            if leaving {
                b.u32(j);
                b.u32(1);
                steps += 1;
                if joint.younger != NONE {
                    stack.push((joint.younger, false));
                }
            } else {
                b.u32(j);
                b.u32(0);
                steps += 1;
                stack.push((j, true));
                if joint.child != NONE {
                    stack.push((joint.child, false));
                }
            }
        }
    }
    let joint_meshes_at = b.at();
    for j in &ir.joints {
        for &m in &j.meshes {
            b.u32(m);
        }
    }
    b.align(4);
    let draw_matrices_at = b.at();
    for &(flag, index) in &draw_matrices {
        b.u32(u32::from(flag));
        b.u32(index);
    }
    let envelopes_at = b.at();
    let mut first_mix = 0u32;
    for e in &envelopes {
        b.u32(first_mix);
        b.u32(e.len() as u32);
        first_mix += e.len() as u32;
    }
    let mixes_at = b.at();
    for e in &envelopes {
        for &(joint, weight) in e {
            b.u32(u32::from(joint));
            b.f32(weight);
        }
    }
    b.align(16);
    let inverse_binds_at = b.at();
    for m in &inverse_binds {
        b.fs(m);
    }
    let important_at = b.at();
    for &i in &ir.important {
        b.u32(i);
    }
    b.align(4);
    // Meshes: records now, streams after the materials, offsets patched.
    let meshes_at = b.at();
    let mut mesh_slots = Vec::with_capacity(ir.shapes.len());
    let mut meshes = Vec::with_capacity(ir.shapes.len());
    for (shape, mut streams) in ir.shapes.iter().zip(flat.drain(..)) {
        // Opaque meshes in the vertex cache's order; what blends keeps its order, which shows.
        // Fur keeps its order too: the last corner to name a position gives that position's growth.
        if ir.materials.get(shape.material as usize).is_some_and(|m| !m.name.contains("Fur") && m.blend_type == 0 && m.depth_test != 0 && m.depth_write != 0) {
            let vertices = streams.positions.len() as u32;
            mesh_order::cache_order(&mut streams.indices, vertices);
            mesh_order::cache_order(&mut streams.refined_indices, vertices);
        }
        mesh_slots.push(b.0.len());
        let (min, max) = mesh_bounds(&streams.positions);
        b.fs(&min);
        b.fs(&max);
        b.f32(shape.radius);
        b.u32(streams.base_vertices);
        b.u32(streams.indices.len() as u32);
        for _ in 0..5 {
            b.u32(0);
        }
        b.u32(streams.attributes);
        b.u32(further_stride(&streams));
        b.u32(streams.single_matrix);
        b.u32(shape.material);
        b.u8(if streams.positions.len() > 0xFFFF { 4 } else { 2 });
        b.u8(if shape.matrix_type == 1 || shape.matrix_type == 2 { shape.matrix_type } else { 0 });
        b.u16(0);
        b.u32(streams.positions.len() as u32);
        b.u32(streams.refined_indices.len() as u32);
        b.u32(0);
        b.f32(if streams.refined_indices.is_empty() { 0.0 } else { streams.refined_bow });
        b.u32(streams.coordinates.len() as u32);
        b.u32(0);
        meshes.push(streams);
    }
    // Each mesh's coordinates by number: coordinate 0 in stream 1, the others packed in stream 3 in ascending order.
    // Their place counts from the mesh's record, so a mesh record alone gives its layout.
    b.align(4);
    for (streams, &slot) in meshes.iter().zip(&mesh_slots) {
        b.patch32(slot + 96, b.at() - slot as u32);
        let mut further = 0u32;
        for k in 0..streams.coordinates.len() {
            let (stream, offset) = if !streams.has_coord(k) {
                (MESH_NO_COORD, 0)
            } else if k == 0 {
                (1, 16)
            } else {
                further += 8;
                (3, further - 8)
            };
            b.u8(stream);
            b.u8(0);
            b.u16(offset as u16);
        }
    }
    // Materials (FRAME-MODEL 2.9): each section's entries gathered, then the sections one after another. A record names
    // its parts by index and count in their section; names stay offsets of the block.
    let mut matl = Blob(Vec::new());
    let mut sources = Blob(Vec::new());
    let mut form_entries = Blob(Vec::new());
    let mut slot_entries = Blob(Vec::new());
    let mut coord_entries = Blob(Vec::new());
    let mut matrix_entries = Blob(Vec::new());
    let mut block_entries = Blob(Vec::new());
    let mut source_entries = Blob(Vec::new());
    let mut map_entries = Blob(Vec::new());
    let mut input_entries = Blob(Vec::new());
    let mut matl_names = Vec::with_capacity(ir.materials.len());
    let mut material_forms: Vec<Vec<(u64, u64, Vec<u8>)>> = vec![Vec::new(); ir.materials.len()];
    let count = |blob: &Blob, stride: usize| (blob.0.len() / stride) as u32;
    for (index, m) in ir.materials.iter().enumerate() {
        // MSRC: what the game starts the material's sources from, in floats.
        let sources_index = count(&sources, SOURCES_BYTES);
        sources.u32(u32::from(m.has_ambient) | u32::from(m.has_stage_colors) << 1 | u32::from(m.has_indirect) << 2 | u32::from(m.has_fog) << 3);
        for c in m.material_color.iter().chain(m.ambient_color.iter()) {
            for &v in c {
                sources.f32(f32::from(v) / 255.0);
            }
        }
        for r in &m.registers {
            for &v in r {
                sources.f32(f32::from(v) / 255.0);
            }
        }
        for c in &m.constants {
            for &v in c {
                sources.f32(f32::from(v) / 255.0);
            }
        }
        // The fog: a material without one holds zeros, as its rows do.
        let f = &m.fog;
        let fog = m.has_fog;
        sources.0.extend_from_slice(&[if fog { f.kind & 7 } else { 0 }, u8::from(fog && f.kind & 8 != 0), 0, 0]);
        sources.fs(&if fog { [f.start, f.end, f.near, f.far] } else { [0.0; 4] });
        sources.fs(&if fog { f.color.map(|v| f32::from(v) / 255.0) } else { [0.0; 4] });
        sources.u32(count(&coord_entries, COORDINATE_BYTES));
        sources.u32(m.coords.len() as u32);
        sources.u32(count(&matrix_entries, COORD_MATRIX_BYTES));
        sources.u32(m.matrices.len() as u32);
        sources.u32(m.warps.len() as u32);
        for c in &m.coords {
            coord_entries.0.extend_from_slice(&[coord_input(c), coord_rows(c), 0, 0]);
            coord_entries.u32(c.matrix);
        }
        for t in &m.matrices {
            matrix_entries.u32(u32::from(t.slot));
            matrix_entries.0.extend_from_slice(&[matrix_mode(t.info), matrix_order(t.info), t.projection, 0]);
            matrix_entries.fs(&t.center);
            matrix_entries.fs(&t.scale);
            matrix_entries.f32(t.rotation);
            matrix_entries.fs(&t.translation);
            for row in &t.effect {
                matrix_entries.fs(row);
            }
        }
        let first_slot = count(&slot_entries, SLOT_BYTES);
        let material_slot_list = material_slots(m);
        for &(texture, scale_map, uses) in &material_slot_list {
            slot_entries.u32(texture);
            slot_entries.u16(scale_map);
            slot_entries.u8(uses);
            slot_entries.u8(0);
        }
        // Its forms: the programs, their rows, map numbers and inputs.
        let skinned = programs::mesh_skinned(ir, m);
        let registers = written.registers(m);
        let forms = programs::forms_of(programs::passes_of(stem, ir), m, index)?;
        let first_form = count(&form_entries, FORM_BYTES);
        let translucent = m.mode & 3 == 0;
        for form in &forms {
            let mut t = programs::generate(m, *form, skinned, &registers)?;
            programs::finish_text(&m.name, *form, &mut t);
            let (vertex, pixel) = (programs::text_hash(&t.vertex), programs::text_hash(&t.pixel));
            material_forms[index].push((vertex, pixel, t.inputs.iter().map(programs::input_code).collect()));
            form_entries.0.extend_from_slice(&vertex.to_le_bytes());
            form_entries.0.extend_from_slice(&pixel.to_le_bytes());
            form_entries.u32(index as u32);
            form_entries.u32(count(&block_entries, 16));
            form_entries.u32(t.vertex_rows.len() as u32);
            form_entries.u32(count(&block_entries, 16) + t.vertex_rows.len() as u32);
            form_entries.u32(t.pixel_rows.len() as u32);
            // CBLK and CROW: each row's final floats and its source, the form's vertex rows then its pixel rows (FRAME-MODEL
            // 2.11). The cook's own row ids (programs.rs) end here.
            for &r in t.vertex_rows.iter().chain(&t.pixel_rows) {
                let (value, source) = constant_rows::row(m, &material_slot_list, &ir.textures, form.pass, form.fog_linear, r);
                block_entries.fs(&value);
                source_entries.0.extend_from_slice(&source.bytes());
            }
            form_entries.u32(map_entries.0.len() as u32);
            form_entries.u32(t.textures.len() as u32);
            map_entries.0.extend_from_slice(&t.textures);
            form_entries.u32(input_entries.0.len() as u32);
            form_entries.u32(t.inputs.len() as u32);
            for input in &t.inputs {
                input_entries.0.push(programs::input_code(input));
            }
            let flags = u8::from(form.normal_coord) | u8::from(form.lit) << 1 | u8::from(t.alpha_test) << 2 | u8::from(form.fog_linear) << 3;
            form_entries.0.extend_from_slice(&[form.replace, flags, form.pass, 0]);
            // Added at FORM's end (FRAME-MODEL 2.9): the kind; the program described (R3.9).
            let d = programs::describe(m, *form)?;
            let glow = d.glow.and_then(|row| t.pixel_rows.iter().position(|&r| r == row)).map_or(0xFF, |n| n as u8);
            form_entries.0.extend_from_slice(&[form_kind(translucent, t.alpha_test), d.alpha_mode, d.base_slot, glow]);
            form_entries.0.extend_from_slice(&d.alpha_cutoff.to_le_bytes());
            form_entries.0.extend_from_slice(&d.coord_from);
            form_entries.0.extend_from_slice(&d.coord_kind);
        }
        // MATL.
        matl_names.push((matl.0.len(), m.name.clone()));
        matl.u32(0);
        matl.u32(name_hash(&m.name));
        matl.u32(u32::from(m.same_as));
        matl.u32(m.mesh);
        matl.u32(m.joint);
        matl.u32(u32::from(translucent) | u32::from(m.has_scale != 0) << 1 | u32::from(m.on_billboard) << 2);
        matl.u32(pipeline_state(m));
        let mut light_masks = [0u8; 4];
        for (mask, c) in light_masks.iter_mut().zip(&m.channels) {
            *mask = if c.enable != 0 { c.light_mask } else { 0 };
        }
        matl.0.extend_from_slice(&light_masks);
        matl.u32(sources_index);
        matl.u32(first_slot);
        matl.u32(material_slot_list.len() as u32);
        matl.u32(first_form);
        matl.u32(forms.len() as u32);
        matl.fs(&m.normal_scale);
    }
    // FORM starts with two u64 program hashes: 8-aligned in the file, which the store places 32-aligned (cook ALIGN).
    let materials_at = b.at();
    b.0.extend_from_slice(&matl.0);
    for (offset, name) in matl_names {
        strings.push((materials_at as usize + offset, name));
    }
    let sources_at = b.at();
    b.0.extend_from_slice(&sources.0);
    b.align(8);
    let forms_at = b.at();
    b.0.extend_from_slice(&form_entries.0);
    let slots_at = b.at();
    b.0.extend_from_slice(&slot_entries.0);
    let coords_at = b.at();
    b.0.extend_from_slice(&coord_entries.0);
    let coord_matrices_at = b.at();
    b.0.extend_from_slice(&matrix_entries.0);
    let maps_at = b.at();
    b.0.extend_from_slice(&map_entries.0);
    let inputs_at = b.at();
    b.0.extend_from_slice(&input_entries.0);
    b.align(4);
    let blocks_at = b.at();
    b.0.extend_from_slice(&block_entries.0);
    let source_rows_at = b.at();
    b.0.extend_from_slice(&source_entries.0);
    let material_sections = [
        Section::records(*b"MATL", materials_at, count(&matl, MATL_BYTES), MATL_BYTES as u32),
        Section::records(*b"MSRC", sources_at, count(&sources, SOURCES_BYTES), SOURCES_BYTES as u32),
        Section::records(*b"FORM", forms_at, count(&form_entries, FORM_BYTES), FORM_BYTES as u32),
        Section::records(*b"SLOT", slots_at, count(&slot_entries, SLOT_BYTES), SLOT_BYTES as u32),
        Section::records(*b"COOR", coords_at, count(&coord_entries, COORDINATE_BYTES), COORDINATE_BYTES as u32),
        Section::records(*b"CMTX", coord_matrices_at, count(&matrix_entries, COORD_MATRIX_BYTES), COORD_MATRIX_BYTES as u32),
        Section::bytes(*b"FTEX", maps_at, map_entries.0.len() as u32),
        Section::bytes(*b"FINP", inputs_at, input_entries.0.len() as u32),
        Section::records(*b"CBLK", blocks_at, count(&block_entries, 16), 16),
        Section::records(*b"CROW", source_rows_at, count(&source_entries, 8), 8),
    ];
    b.align(4);
    let textures_at = b.at();
    // Each texture names its sampler, one of the model's distinct samplers in SAMP (FRAME-MODEL 2.10).
    let mut samplers: Vec<[u8; SAMPLER_BYTES]> = Vec::new();
    let mut texture_slots = Vec::with_capacity(ir.textures.len());
    for t in &ir.textures {
        let sampler = sampler_bytes(t);
        let index = match samplers.iter().position(|s| *s == sampler) {
            Some(index) => index,
            None => {
                samplers.push(sampler);
                samplers.len() - 1
            }
        };
        texture_slots.push(b.0.len());
        strings.push((b.0.len(), t.name.clone()));
        b.u32(0);
        b.u32(0);
        b.u32(t.width);
        b.u32(t.height);
        b.u32(index as u32);
    }
    let samplers_at = b.at();
    for sampler in &samplers {
        b.0.extend_from_slice(sampler);
    }
    // Names.
    let names_at = b.at();
    let mut placed: HashMap<String, u32> = HashMap::new();
    for (slot, text) in &strings {
        let at = match placed.get(text) {
            Some(&at) => at,
            None => {
                let at = b.at();
                b.0.extend(text.chars().map(|c| c as u32 as u8));
                b.u8(0);
                placed.insert(text.clone(), at);
                at
            }
        };
        b.patch32(*slot, at);
    }
    let names_size = b.at() - names_at;
    for (shape, streams) in ir.shapes.iter().zip(&meshes) {
        let Some(forms) = material_forms.get(shape.material as usize) else {
            continue;
        };
        let state = pipeline_state(&ir.materials[shape.material as usize]);
        for (vertex, pixel, inputs) in forms {
            pipelines.add_form(*vertex, *pixel, state, inputs, streams);
        }
    }
    // Geometry, each stream on a 32-byte boundary.
    b.align(32);
    let geometry_at = b.at();
    for (streams, &slot) in meshes.iter().zip(&mesh_slots) {
        b.align(32);
        let positions_at = b.at();
        for p in &streams.positions {
            b.fs(p);
        }
        b.align(32);
        let attributes_at = b.at();
        for i in 0..streams.positions.len() {
            b.fs(&streams.normals[i]);
            b.u32(streams.colors[i].swap_bytes());
            b.fs(&if streams.has_coord(0) { streams.coord(i, 0) } else { [0.0; 2] });
        }
        let mut matrices_at = 0;
        if streams.single_matrix == NONE {
            b.align(32);
            matrices_at = b.at();
            for &m in &streams.matrices {
                b.u32(m);
            }
        }
        let mut further_at = 0;
        if further_stride(streams) != 0 {
            b.align(32);
            further_at = b.at();
            for i in 0..streams.positions.len() {
                for k in 1..streams.coordinates.len() {
                    if streams.has_coord(k) {
                        b.fs(&streams.coord(i, k));
                    }
                }
                if streams.attributes & MESH_COLOR1 != 0 {
                    b.u32(streams.colors1[i].swap_bytes());
                }
                if streams.attributes & MESH_TANGENTS != 0 {
                    b.fs(&streams.tangents[i][0]);
                    b.fs(&streams.tangents[i][1]);
                }
            }
        }
        b.align(32);
        let indices_at = b.at();
        let wide = streams.positions.len() > 0xFFFF;
        let write_indices = |b: &mut Blob, indices: &[u32]| {
            for &i in indices {
                if wide {
                    b.u32(i);
                } else {
                    b.u16(i as u16);
                }
            }
        };
        write_indices(&mut b, &streams.indices);
        let mut refined_at = 0;
        if !streams.refined_indices.is_empty() {
            b.align(32);
            refined_at = b.at();
            write_indices(&mut b, &streams.refined_indices);
        }
        b.patch32(slot + 84, refined_at);
        let fields = slot + 36;
        b.patch32(fields, positions_at);
        b.patch32(fields + 4, attributes_at);
        b.patch32(fields + 8, matrices_at);
        b.patch32(fields + 12, further_at);
        b.patch32(fields + 16, indices_at);
    }
    b.align(32);
    let geometry_size = b.at() - geometry_at;
    let images_at = b.at();
    // Texture records.
    // Each named for the first texture of the model that shows it, `<model stem>/<texture>` (texture::name_record).
    let mut record_at = Vec::with_capacity(records.len());
    for (i, r) in records.iter().enumerate() {
        b.align(32);
        record_at.push(b.at());
        let start = b.0.len();
        b.0.extend_from_slice(r);
        if let (Some(&palette), Some(t)) = (ir.record_palettes.get(i), ir.textures.iter().find(|t| t.record == i)) {
            super::texture::name_record(&mut b.0[start..], &format!("{stem}/{}", t.name), palette);
        }
    }
    for (t, &slot) in ir.textures.iter().zip(&texture_slots) {
        let at = record_at[t.record];
        b.patch32(slot + 4, at);
    }
    b.align(32);
    let images_size = b.at() - images_at;
    // The model's scalars, then the section table, after 12's arrays (FRAME-MODEL 2.8): every array lies where 12
    // put it.
    let scalars_at = b.at();
    b.u32(u32::from(ir.full_weight_count));
    b.u32(ir.source_vertex_count);
    let count = |n: usize| n as u32;
    let mut table: Vec<Section> = vec![
        Section::records(*b"MODL", scalars_at, 1, 8),
        Section::records(*b"JNTS", joints_at, count(ir.joints.len()), JOINT_BYTES as u32),
        Section::records(*b"STEP", steps_at, steps, 8),
        Section::records(*b"JMSH", joint_meshes_at, first_mesh, 4),
        Section::records(*b"DMTX", draw_matrices_at, count(draw_matrices.len()), 8),
        Section::records(*b"ENVL", envelopes_at, count(envelopes.len()), 8),
        Section::records(*b"MIXS", mixes_at, first_mix, 8),
        Section::records(*b"IBND", inverse_binds_at, count(inverse_binds.len()), 48),
        Section::records(*b"IMPT", important_at, count(ir.important.len()), 4),
        // A mesh's coordinate table and a material's parts lie inside their section's span.
        Section::span(*b"MESH", meshes_at, materials_at - meshes_at, count(ir.shapes.len()), MESH_BYTES as u32),
        Section::records(*b"TEXR", textures_at, count(ir.textures.len()), TEXTURE_BYTES as u32),
        Section::bytes(*b"NAME", names_at, names_size),
        Section::bytes(*b"GEOM", geometry_at, geometry_size),
        Section::bytes(*b"TIMG", images_at, images_size),
    ];
    table.extend(material_sections);
    table.push(Section::records(*b"SAMP", samplers_at, samplers.len() as u32, SAMPLER_BYTES as u32));
    // RTGN, for the tracer alone and optional (a reader that does not know it skips it): each mesh's first gain and
    // count (0: none), then a u32 a vertex (debake::encode), the light painted into its vertex colour taken out. For a
    // map-lit material (debake_map.rs) the gain is of the light painted into its map, and the tracer multiplies the
    // map's albedo by it all the same.
    if let Some((records, words)) = rt_gains(ir, stem, &meshes) {
        b.align(4);
        let at = b.at();
        for (first, count) in &records {
            b.u32(*first);
            b.u32(*count);
        }
        for w in &words {
            b.u32(*w);
        }
        table.push(Section { name: *b"RTGN", flags: 0, at, size: b.at() - at, count: records.len() as u32, stride: RTGN_BYTES as u32 });
    }
    // The cook's optional sections (flags 0: a reader that does not know one skips it), each 4-aligned, before RTMT.
    for (name, bytes, count, stride) in cook_sections(ir, &meshes, &opacity, &refine, &bent, &draw_matrices, &records) {
        b.align(4);
        let at = b.at();
        b.0.extend_from_slice(&bytes);
        table.push(Section { name, flags: 0, at, size: b.at() - at, count, stride });
    }
    // RTMT, for the tracer alone and optional (Section flags 0: a reader that does not know it skips it): what a ray
    // reads of each material, a record a material and then the stage copies they point at (rt_measure.rs). Written
    // after every raster section, so the bytes before it are the model's own; none for a model with no materials.
    let at = (b.at() + 3) & !3;
    if let Some(section) = tracer.then(|| super::rt_measure::rtmt(ir, stem, &meshes, at)).flatten() {
        b.align(4);
        b.0.extend_from_slice(&section);
        table.push(Section { name: *b"RTMT", flags: 0, at, size: b.at() - at, count: ir.materials.len() as u32, stride: super::rt_measure::RTMT_BYTES as u32 });
    }
    let sections_at = b.at();
    for section in &table {
        b.u32(u32::from_le_bytes(section.name));
        b.u32(section.flags);
        b.u32(section.at);
        b.u32(section.size);
        b.u32(section.count);
        b.u32(section.stride);
    }
    let size = b.at();
    let mut flags = u32::from(ir.scale_mode);
    if ir.has_billboard {
        flags |= 1 << 4;
    }
    if ir.materials_only {
        flags |= 1 << 5;
    }
    let mut header = [0u32; HEADER_WORDS];
    header[..6].copy_from_slice(&[MAGIC, VERSION, size, flags, table.len() as u32, sections_at]);
    for (i, &v) in header.iter().enumerate() {
        b.patch32(i * 4, v);
    }
    Ok(b.0)
}

/// RTGN: a mesh's record, its first gain word and their count.
pub const RTGN_BYTES: usize = 8;

/// The de-baking gains of a model's meshes (debake.rs) as RTGN's records and words, or None when no mesh takes one.
pub(super) fn rt_gains(ir: &ModelIr, stem: &str, meshes: &[MeshStreams]) -> Option<(Vec<(u32, u32)>, Vec<u32>)> {
    // A far twin (`<stem>low`, `middle`, `break`) lifts the materials its main model also has to the main model's
    // references (cook/hit_record.rs twins, read before the cook), so that the two never differ in brightness.
    let shared = super::hit_record::twin_debake(stem).map(|main| shared_by_material(ir, &main)).unwrap_or_default();
    rt_gains_with(ir, stem, meshes, &shared)
}

/// A main model's references (by lower-case material name) as the model's materials (by number) take them: the
/// materials of the same name; a material the main model lacks has none and keeps its own.
fn shared_by_material(ir: &ModelIr, main: &HashMap<String, super::debake::Reference>) -> HashMap<u32, super::debake::Reference> {
    ir.materials
        .iter()
        .enumerate()
        .filter_map(|(i, m)| main.get(&m.name.to_ascii_lowercase()).map(|r| (i as u32, r.clone())))
        .collect()
}

/// The references a model used, by material number, as `debake_references` gives them: by lower-case name, the
/// first material of a name taking it.
fn references_by_name(ir: &ModelIr, used: HashMap<u32, super::debake::Reference>) -> HashMap<String, super::debake::Reference> {
    let mut by_name = HashMap::new();
    for (material, reference) in used.into_iter().collect::<std::collections::BTreeMap<_, _>>() {
        if let Some(m) = ir.materials.get(material as usize) {
            by_name.entry(m.name.to_ascii_lowercase()).or_insert(reference);
        }
    }
    by_name
}

/// What a model's materials are judged against in de-baking (debake.rs Reference), by lower-case material name: the
/// references its far twins take. A material its meshes do not de-bake has none.
pub fn debake_references(ir: &ModelIr, stem: &str) -> HashMap<String, super::debake::Reference> {
    let Ok(ModelMeshes { meshes, .. }) = model_meshes(ir) else {
        return HashMap::new();
    };
    let (_, used) = debake_gains(ir, stem, &meshes, &HashMap::new());
    references_by_name(ir, used)
}

/// rt_gains with the references of the materials in `shared` (by material number) given.
fn rt_gains_with(
    ir: &ModelIr,
    stem: &str,
    meshes: &[MeshStreams],
    shared: &HashMap<u32, super::debake::Reference>,
) -> Option<(Vec<(u32, u32)>, Vec<u32>)> {
    let (gains, _) = debake_gains_in(ir, stem, meshes, shared, true);
    if gains.iter().all(Vec::is_empty) {
        return None;
    }
    let mut records = Vec::with_capacity(gains.len());
    let mut words = Vec::new();
    for g in &gains {
        records.push((words.len() as u32, g.len() as u32));
        words.extend(g.iter().map(|&x| super::debake::encode(x)));
    }
    Some((records, words))
}

/// debake::gains_with over a model's meshes: the gains of every vertex, and the references used. A mesh is judged by
/// its vertex colour where its material's is painted light (debake::debakes), else by its map's colour at the vertices
/// where its material is map-lit and the map holds light (debake_map.rs): never both.
pub(super) fn debake_gains(
    ir: &ModelIr,
    stem: &str,
    meshes: &[MeshStreams],
    shared: &HashMap<u32, super::debake::Reference>,
) -> (Vec<Vec<[f64; 3]>>, HashMap<u32, super::debake::Reference>) {
    debake_gains_in(ir, stem, meshes, shared, false)
}

/// Whether a shape deforms: a corner of it is drawn through a weighted draw matrix (an envelope of joints, DRW1 flag 1),
/// as a character's skin is. A mesh that bends and turns with its joints holds no light baked from a fixed sun: its
/// vertex colours are the artist's own (Mario's skin, its cheeks and the shade under his nose painted in), and de-baked
/// as light they were lifted toward white (his face chalk white under every light, 12-06).
fn shape_deforms(ir: &ModelIr, shape: &ShapeIr) -> bool {
    shape.groups.iter().any(|g| {
        g.use_table.iter().any(|&m| m != 0xFFFF && ir.draw_matrices.get(m as usize).is_some_and(|d| d.0 == 1))
    })
}

/// Whether the de-baking takes a material's light out of its map on some mesh of the model (debake_gains_in's map
/// path: the material may hold light in its map, the override does not keep it as painted, the model is not jointed,
/// and a mesh's map holds light, debake_map::map_colours). A material that may but whose map holds none on every mesh
/// (Bowser's Star Reactor's fire bar cores, a fire map on a card) keeps its colour as what it shows.
pub(super) fn map_debaked(ir: &ModelIr, stem: &str, meshes: &[MeshStreams], material: usize) -> bool {
    let Some(m) = ir.materials.get(material) else {
        return false;
    };
    super::debake_map::debakes_map(m)
        && super::pack_tables::debake_strength(stem, &m.name) != super::debake::Strength::Fixed(0.0)
        && !model_deforms(ir)
        && ir
            .shapes
            .iter()
            .zip(meshes)
            .any(|(shape, s)| shape.material as usize == material && super::debake_map::map_colours(ir, material, s).is_some())
}

/// Whether a model is jointed as a character is: a shape of it deforms (shape_deforms). Its rigid parts move and turn
/// with its joints as its skin does (Mario's head on its one joint, his face's peach the vertex colour its lit channel
/// takes as material and ambient), so none of them holds light baked from a fixed sun either.
fn model_deforms(ir: &ModelIr) -> bool {
    ir.shapes.iter().any(|shape| shape_deforms(ir, shape))
}

/// debake_gains; `written`: these are the gains a model's file gets, which a de-baking audit running
/// (debake_audit.rs) reports (the references a far twin takes are not written). A shape that deforms
/// (shape_deforms) keeps its colours as painted.
fn debake_gains_in(
    ir: &ModelIr,
    stem: &str,
    meshes: &[MeshStreams],
    shared: &HashMap<u32, super::debake::Reference>,
    written: bool,
) -> (Vec<Vec<[f64; 3]>>, HashMap<u32, super::debake::Reference>) {
    let none: [[f32; 3]; 0] = [];
    let strength = |material: u32| {
        ir.materials.get(material as usize).map_or(super::debake::Strength::Auto, |m| super::pack_tables::debake_strength(stem, &m.name))
    };
    let jointed = model_deforms(ir);
    // The map's colours at the vertices of each mesh its material lights by its map (nothing where the override keeps
    // the colours as painted: no map is read for it).
    let maps: Vec<Vec<[f64; 3]>> = ir
        .shapes
        .iter()
        .zip(meshes)
        .map(|(shape, s)| {
            let material = ir.materials.get(shape.material as usize);
            let by_map = material.is_some_and(super::debake_map::debakes_map)
                && strength(shape.material) != super::debake::Strength::Fixed(0.0)
                && !jointed;
            if by_map { super::debake_map::map_colours(ir, shape.material as usize, s).unwrap_or_default() } else { Vec::new() }
        })
        .collect();
    // The vertex colours judged as their material's program shows them (hit_record::vertex_shown, past 1 only): the
    // light a vertex colour holds is the vertex colour by what its stages multiply it by. Judged bare, a dim colour a
    // program shows four times over read as deep shade and was lifted toward the lit level and past white once shown
    // (Dark Room's stone traced white, its grain gone, e52); the clip guard (debake.rs) holds the shown colour under 1.
    // The map path judges the map's own colour.
    let shown: Vec<Vec<u32>> = ir
        .shapes
        .iter()
        .zip(meshes)
        .zip(&maps)
        .map(|((shape, s), map)| {
            let factor = ir.materials.get(shape.material as usize).map_or(1.0, super::hit_record::vertex_shown);
            if !map.is_empty() || factor <= 1.0 {
                return Vec::new();
            }
            s.colors
                .iter()
                .map(|&c| {
                    let up = |shift: u32| ((((c >> shift) & 255) as f32 * factor).round().min(255.0) as u32) << shift;
                    up(24) | up(16) | up(8) | (c & 255)
                })
                .collect()
        })
        .collect();
    let inputs: Vec<super::debake::Mesh> = ir
        .shapes
        .iter()
        .zip(meshes)
        .zip(&maps)
        .zip(&shown)
        .map(|(((shape, s), map), shown)| {
            let taken = !map.is_empty()
                || (s.attributes & MESH_COLOR0 != 0
                    && ir.materials.get(shape.material as usize).is_some_and(super::debake::debakes)
                    && !jointed);
            super::debake::Mesh {
                positions: if taken { &s.positions } else { &none },
                normals: if s.attributes & MESH_NORMAL != 0 { &s.normals } else { &none },
                colors: if shown.is_empty() { &s.colors } else { shown },
                indices: &s.indices,
                material: shape.material,
                map,
            }
        })
        .collect();
    if written && super::debake_audit::active() {
        let (gains, used, diagnostics) = super::debake::gains_inner(&inputs, &strength, shared, true);
        super::debake_audit::note(ir, stem, &inputs, &gains, &diagnostics, &used, &strength);
        return (gains, used);
    }
    super::debake::gains_with(&inputs, &strength, shared)
}

/// Coverage-preserving generated levels (texture::preserve_cutout_coverage) for every record all of whose users
/// agree: a record's users are the slots of the drawn materials that name a texture of it, and each must be a cutout
/// decided by that slot's map alone with one and the same pass table. Returns how many records changed.
pub fn cutout_coverage(ir: &ModelIr, opacity: &[Option<super::opacity_symbolic::MaterialOpacity>], records: &mut [Vec<u8>]) -> Result<u32> {
    // Per record: None no user yet; Some(None) users disagree; Some(Some(test)) all agree on test.
    let mut agreed: Vec<Option<Option<([bool; 256], bool)>>> = vec![None; records.len()];
    for (mi, m) in ir.materials.iter().enumerate() {
        let Some(o) = opacity.get(mi).and_then(Option::as_ref) else { continue };
        for (slot, &tex) in m.textures.iter().enumerate() {
            let Some(t) = ir.textures.get(tex as usize) else { continue };
            if t.record >= records.len() {
                continue;
            }
            let want = o
                .texel
                .as_ref()
                .filter(|x| x.slot as usize == slot && x.threshold.is_some() && o.test == super::opacity_symbolic::AlphaTest::Cutout)
                .map(|x| {
                    let mut passes = [false; 256];
                    for (a, p) in passes.iter_mut().enumerate() {
                        *p = x.passes(a as f32 / 255.0);
                    }
                    (passes, x.rising)
                });
            agreed[t.record] = match (agreed[t.record], want) {
                (None, w) => Some(w),
                (Some(Some(a)), Some(w)) if a == w => Some(Some(a)),
                _ => Some(None),
            };
        }
    }
    let mut changed = 0;
    for (r, a) in agreed.iter().enumerate() {
        if let Some(Some((passes, rising))) = a {
            if super::texture::preserve_cutout_coverage(&mut records[r], passes, *rising)? {
                changed += 1;
            }
        }
    }
    Ok(changed)
}

/// SKN4: a record a mesh (its first vertex's place among the section's vertices, its vertex count; 0, 0 for a mesh of
/// one matrix), then 16 bytes a vertex: four joints u16, four weights unorm16 summing to 65535 (pn_aen::top4; a
/// rigid vertex (j, 0, 0, 0 | 65535, 0, 0, 0)).
pub const SKN4_RECORD_BYTES: u32 = 8;
/// TANG: a record a refined mesh (first, count; 0, 0 for others), then 8 bytes a vertex: the MikkTSpace tangent of the
/// final refined triangles (snorm16 x, y, z in the vertex's own space) and its sign (snorm16 w, +-32767).
pub const TANG_RECORD_BYTES: u32 = 8;
/// BNRM: a record a mesh (first, count; 0, 0 for a mesh with no clumped card), then 8 bytes a vertex: the shading
/// normal Enhanced and RT read (card_trim bent normals; the authored normal elsewhere), snorm16 x, y, z, 0.
pub const BNRM_RECORD_BYTES: u32 = 8;

fn snorm16(v: f64) -> [u8; 2] {
    ((v.clamp(-1.0, 1.0) * 32767.0).round() as i16).to_le_bytes()
}

/// A section of per-mesh records (first, count) and then each mesh's per-vertex items, or None when no mesh has any.
fn per_vertex_section(items: Vec<Option<Vec<u8>>>, item_bytes: usize) -> Option<(Vec<u8>, u32)> {
    if items.iter().all(Option::is_none) {
        return None;
    }
    let mut out = Vec::new();
    let mut first = 0u32;
    for it in &items {
        let count = it.as_ref().map_or(0, |v| (v.len() / item_bytes) as u32);
        out.extend_from_slice(&if count == 0 { 0 } else { first }.to_le_bytes());
        out.extend_from_slice(&count.to_le_bytes());
        first += count;
    }
    for it in items.into_iter().flatten() {
        out.extend_from_slice(&it);
    }
    Some((out, first))
}

struct TangentFaces<'a> {
    indices: &'a [u32],
    positions: &'a [[f64; 3]],
    normals: &'a [[f64; 3]],
    coords: &'a [[f32; 2]],
    out: Vec<[f32; 4]>,
}

impl mikktspace::Geometry for TangentFaces<'_> {
    fn num_faces(&self) -> usize {
        self.indices.len() / 3
    }
    fn num_vertices_of_face(&self, _face: usize) -> usize {
        3
    }
    fn position(&self, face: usize, vert: usize) -> [f32; 3] {
        let p = self.positions[self.indices[face * 3 + vert] as usize];
        [p[0] as f32, p[1] as f32, p[2] as f32]
    }
    fn normal(&self, face: usize, vert: usize) -> [f32; 3] {
        let n = self.normals[self.indices[face * 3 + vert] as usize];
        [n[0] as f32, n[1] as f32, n[2] as f32]
    }
    fn tex_coord(&self, face: usize, vert: usize) -> [f32; 2] {
        self.coords[self.indices[face * 3 + vert] as usize]
    }
    fn set_tangent_encoded(&mut self, tangent: [f32; 4], face: usize, vert: usize) {
        self.out[face * 3 + vert] = tangent;
    }
}

/// A refined mesh's MikkTSpace tangents over its refined triangles, in bind space and then each vertex's own: by
/// vertex (MikkTSpace gives a corner's; corners of one vertex agree but where it splits a vertex, and there their sum
/// is taken, Gram-Schmidt against the normal, the sign the majority's).
pub fn mesh_tangents(m: &MeshStreams, binds: &pn_aen::BindSpace, draw: &[(u8, u32)]) -> Option<Vec<[f32; 4]>> {
    if m.refined_indices.is_empty() || m.attributes & MESH_NORMAL == 0 || !m.has_coord(0) {
        return None;
    }
    let positions: Vec<[f64; 3]> = (0..m.positions.len()).map(|i| pn_aen::point_to_bind(binds, draw, m.matrices[i], m.positions[i])).collect();
    let normals: Vec<[f64; 3]> = (0..m.normals.len()).map(|i| pn_aen::normal_to_bind(binds, draw, m.matrices[i], m.normals[i])).collect();
    let coords: Vec<[f32; 2]> = (0..m.positions.len()).map(|i| m.coord(i, 0)).collect();
    let mut faces = TangentFaces { indices: &m.refined_indices, positions: &positions, normals: &normals, coords: &coords, out: vec![[1.0, 0.0, 0.0, 1.0]; m.refined_indices.len()] };
    if !mikktspace::generate_tangents(&mut faces) {
        return None;
    }
    let mut sum = vec![[0.0f64; 4]; m.positions.len()];
    for (k, &v) in m.refined_indices.iter().enumerate() {
        let t = faces.out[k];
        let s = &mut sum[v as usize];
        s[0] += t[0] as f64;
        s[1] += t[1] as f64;
        s[2] += t[2] as f64;
        s[3] += t[3] as f64;
    }
    Some(
        (0..m.positions.len())
            .map(|i| {
                let n = normals[i];
                let s = sum[i];
                let along = s[0] * n[0] + s[1] * n[1] + s[2] * n[2];
                let t = [s[0] - n[0] * along, s[1] - n[1] * along, s[2] - n[2] * along];
                let local = pn_aen::vector_from_bind(binds, draw, m.matrices[i], t);
                [local[0] as f32, local[1] as f32, local[2] as f32, if s[3] < 0.0 { -1.0 } else { 1.0 }]
            })
            .collect(),
    )
}

/// The cook's optional sections, in order: OPAC (opacity_symbolic), THIN (thin_geom), SKN4, TANG, BNRM and RTOM
/// (omm_bake). Each (name, bytes, record count, record stride).
#[allow(clippy::too_many_arguments)]
fn cook_sections(
    ir: &ModelIr,
    meshes: &[MeshStreams],
    opacity: &[Option<super::opacity_symbolic::MaterialOpacity>],
    refine: &pn_aen::ModelRefine,
    bent: &[Option<Vec<[f32; 3]>>],
    draw: &[(u8, u32)],
    records: &[Vec<u8>],
) -> Vec<([u8; 4], Vec<u8>, u32, u32)> {
    let mut out = Vec::new();
    if !ir.materials.is_empty() {
        out.push((*b"OPAC", super::opacity_symbolic::opac_section(opacity), ir.materials.len() as u32, super::opacity_symbolic::OPAC_BYTES as u32));
        let cull: Vec<u8> = ir.materials.iter().map(|m| m.cull).collect();
        let triangles: Vec<(u32, [u32; 3])> = refine.triangle_places.iter().zip(&ir.shapes).flat_map(|(t, s)| t.iter().map(move |p| (s.material, *p))).collect();
        let thin = super::thin_geom::classify(ir.materials.len(), &cull, &triangles);
        out.push((*b"THIN", super::thin_geom::thin_section(&thin), ir.materials.len() as u32, 1));
    }
    let skin: Vec<Option<Vec<u8>>> = meshes
        .iter()
        .map(|m| {
            (m.single_matrix == NONE).then(|| {
                let mut v = Vec::with_capacity(m.matrices.len() * 16);
                for &dm in &m.matrices {
                    let w = pn_aen::draw_matrix_weights(draw, &refine.envelopes, dm).unwrap_or_default();
                    let (j, q) = pn_aen::top4(&w);
                    for x in j.iter().chain(q.iter()) {
                        v.extend_from_slice(&x.to_le_bytes());
                    }
                }
                v
            })
        })
        .collect();
    if let Some((bytes, _)) = per_vertex_section(skin, 16) {
        out.push((*b"SKN4", bytes, meshes.len() as u32, SKN4_RECORD_BYTES));
    }
    let binds = pn_aen::bind_space(ir);
    let tangents: Vec<Option<Vec<u8>>> = meshes
        .iter()
        .map(|m| {
            mesh_tangents(m, &binds, draw).map(|t| {
                t.iter().flat_map(|x| [snorm16(x[0] as f64), snorm16(x[1] as f64), snorm16(x[2] as f64), snorm16(x[3] as f64)].concat()).collect()
            })
        })
        .collect();
    if let Some((bytes, _)) = per_vertex_section(tangents, 8) {
        out.push((*b"TANG", bytes, meshes.len() as u32, TANG_RECORD_BYTES));
    }
    let normals: Vec<Option<Vec<u8>>> =
        bent.iter().map(|b| b.as_ref().map(|n| n.iter().flat_map(|x| [snorm16(x[0] as f64), snorm16(x[1] as f64), snorm16(x[2] as f64), [0, 0]].concat()).collect())).collect();
    if let Some((bytes, _)) = per_vertex_section(normals, 8) {
        out.push((*b"BNRM", bytes, meshes.len() as u32, BNRM_RECORD_BYTES));
    }
    let mut omm = super::omm_bake::OmmStats::default();
    if let Some(bytes) = super::omm_bake::rtom_section(ir, meshes, opacity, records, &mut omm) {
        out.push((*b"RTOM", bytes, meshes.len() as u32, super::omm_bake::RTOM_BYTES as u32));
    }
    out
}

/// One entry of a model's section table (nebula_model.h NebulaModelSection).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Section {
    pub name: [u8; 4],
    pub flags: u32,
    pub at: u32,
    pub size: u32,
    pub count: u32,
    pub stride: u32,
}

impl Section {
    fn records(name: [u8; 4], at: u32, count: u32, stride: u32) -> Section {
        Section { name, flags: SECTION_REQUIRED, at, size: count * stride, count, stride }
    }
    fn span(name: [u8; 4], at: u32, size: u32, count: u32, stride: u32) -> Section {
        Section { name, flags: SECTION_REQUIRED, at, size, count, stride }
    }
    fn bytes(name: [u8; 4], at: u32, size: u32) -> Section {
        Section { name, flags: SECTION_REQUIRED, at, size, count: size, stride: 1 }
    }
}

/// A cooked model's section table: this version's, each section inside the block. Errors name what is wrong.
pub fn sections(bytes: &[u8]) -> Result<Vec<Section>> {
    let word = |at: usize| -> Result<u32> {
        let four = bytes.get(at..at + 4).context("a model's word past its end")?;
        Ok(u32::from_le_bytes([four[0], four[1], four[2], four[3]]))
    };
    if word(0)? != MAGIC {
        bail!("not a cooked model");
    }
    if word(4)? != VERSION {
        bail!("a cooked model of version {}, not {VERSION}", word(4)?);
    }
    let size = (word(8)? as usize).min(bytes.len());
    let (count, table) = (word(16)? as usize, word(20)? as usize);
    if count > size.saturating_sub(table) / SECTION_BYTES {
        bail!("a model's section table past its end");
    }
    (0..count)
        .map(|i| {
            let e = table + i * SECTION_BYTES;
            let section = Section {
                name: word(e)?.to_le_bytes(),
                flags: word(e + 4)?,
                at: word(e + 8)?,
                size: word(e + 12)?,
                count: word(e + 16)?,
                stride: word(e + 20)?,
            };
            if section.at as usize > size || section.size as usize > size - section.at as usize {
                bail!("a model's section {} past its end", String::from_utf8_lossy(&section.name));
            }
            Ok(section)
        })
        .collect()
}

/// The section named `name` in `list`.
pub fn section<'a>(list: &'a [Section], name: &[u8; 4]) -> Result<&'a Section> {
    list.iter().find(|s| &s.name == name).with_context(|| format!("a cooked model without its section {}", String::from_utf8_lossy(name)))
}

/// A cooked model's names, in its order: what a mod's model made like it, or in its place, is matched by.
#[derive(Debug, Default, PartialEq, Eq)]
pub struct ModelNames {
    pub joints: Vec<String>,
    pub materials: Vec<String>,
    pub textures: Vec<String>,
}

/// The names `write` placed in a cooked model: each record's name word is the offset of its text (a byte a character).
pub fn names(bytes: &[u8]) -> Result<ModelNames> {
    let word = |at: usize| -> Result<u32> {
        let four = bytes.get(at..at + 4).context("a model's word past its end")?;
        Ok(u32::from_le_bytes([four[0], four[1], four[2], four[3]]))
    };
    let table = sections(bytes)?;
    let list = |count: usize, at: usize, stride: usize, name_word: usize| -> Result<Vec<String>> {
        (0..count)
            .map(|i| {
                let text = word(at + i * stride + name_word)? as usize;
                let rest = bytes.get(text..).context("a name past the model's end")?;
                let end = rest.iter().position(|&c| c == 0).context("a name with no end")?;
                Ok(rest[..end].iter().map(|&c| char::from(c)).collect())
            })
            .collect()
    };
    let place = |name: &[u8; 4]| -> Result<(usize, usize, usize)> {
        let s = section(&table, name)?;
        Ok((s.count as usize, s.at as usize, s.stride as usize))
    };
    let ((joints, joints_at, joint_stride), (materials, materials_at, material_stride), (textures, textures_at, texture_stride)) =
        (place(b"JNTS")?, place(b"MATL")?, place(b"TEXR")?);
    Ok(ModelNames {
        joints: list(joints, joints_at, joint_stride, JOINT_BYTES - 8)?,
        materials: list(materials, materials_at, material_stride, 0)?,
        textures: list(textures, textures_at, texture_stride, 0)?,
    })
}

pub fn further_stride(s: &MeshStreams) -> u32 {
    let mut stride = 0u32;
    for k in 1..s.coordinates.len() {
        if s.has_coord(k) {
            stride += 8;
        }
    }
    if s.attributes & MESH_COLOR1 != 0 {
        stride += 4;
    }
    if s.attributes & MESH_TANGENTS != 0 {
        stride += 24;
    }
    stride
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Two meshes on a sphere's halves: a vertex-painted material lit from above and an unpainted one.
    fn painted_model() -> (ModelIr, Vec<MeshStreams>) {
        let (mut ir, meshes) = lod_model(&["Ground_v"], 12, 16);
        ir.materials.push(MaterialIr { name: "Plain".into(), channel_count: 1, ..Default::default() });
        let mut s = meshes[0].clone();
        s.colors.clear();
        ir.shapes.push(ShapeIr { groups: Vec::new(), material: 1, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3] });
        let v = (255.0 * 0.35) as u32;
        s.colors = vec![v << 24 | v << 16 | v << 8 | 255; s.positions.len()];
        (ir, vec![meshes[0].clone(), s])
    }

    /// A planet at one level of detail: a sphere a painted material (lit from above) in `rings` by `segments` quads,
    /// one mesh for each name, lit on its top half only (the sRGB bake of debake.rs's the_lit_top_is_not_lifted).
    fn lod_model(names: &[&str], rings: usize, segments: usize) -> (ModelIr, Vec<MeshStreams>) {
        let mut ir = ModelIr::default();
        let mut meshes = Vec::new();
        for (material, name) in names.iter().enumerate() {
            let mut painted = MaterialIr { name: (*name).into(), channel_count: 1, ..Default::default() };
            painted.channels[0].material_source = 1;
            ir.materials.push(painted);
            let material = material as u32;
            ir.shapes.push(ShapeIr { groups: Vec::new(), material, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3] });
            let mut s = MeshStreams { attributes: MESH_NORMAL | MESH_COLOR0, ..Default::default() };
            for r in 0..=rings {
                let theta = std::f64::consts::PI * r as f64 / rings as f64;
                for k in 0..segments {
                    let phi = 2.0 * std::f64::consts::PI * k as f64 / segments as f64;
                    let n = [theta.sin() * phi.cos(), theta.cos(), theta.sin() * phi.sin()];
                    s.positions.push(n.map(|x| (100.0 * x) as f32));
                    s.normals.push(n.map(|x| x as f32));
                    let v = (255.0 * (0.35 + 0.5 * n[1].max(0.0))) as u32;
                    s.colors.push(v << 24 | v << 16 | v << 8 | 255);
                }
            }
            for r in 0..rings {
                for k in 0..segments {
                    let a = (r * segments + k) as u32;
                    let b = (r * segments + (k + 1) % segments) as u32;
                    s.indices.extend_from_slice(&[a, a + segments as u32, b, b, a + segments as u32, b + segments as u32]);
                }
            }
            meshes.push(s);
        }
        (ir, meshes)
    }

    #[test]
    fn rtgn_holds_the_painted_meshes_gains_alone() {
        let (ir, meshes) = painted_model();
        let (records, words) = rt_gains(&ir, "testmodel", &meshes).expect("the painted mesh takes gains");
        assert_eq!(records.len(), 2, "a record a mesh");
        assert_eq!(records[0], (0, meshes[0].positions.len() as u32), "the painted mesh: a gain a vertex");
        assert_eq!(records[1].1, 0, "the unpainted material takes none");
        assert_eq!(words.len(), meshes[0].positions.len());
        let bottom = super::super::debake::decode(words[words.len() - 1]);
        let top = super::super::debake::decode(words[0]);
        assert!(bottom[1] > 1.3 && (top[1] - 1.0).abs() < 0.05, "the underside is lifted, the top kept: {top:?} {bottom:?}");
        let mut plain = ir;
        plain.materials[0].channels[0].material_source = 0;
        assert!(rt_gains(&plain, "testmodel", &meshes).is_none(), "no painted material, no RTGN");
    }

    /// A deforming mesh (drawn through a weighted draw matrix: a character's skin) keeps its painted colours: no lift;
    /// the same mesh drawn through a joint's own matrix is de-baked as before.
    #[test]
    fn a_deforming_mesh_keeps_its_painted_colours() {
        let (mut ir, meshes) = lod_model(&["Face_v"], 12, 16);
        ir.draw_matrices = vec![(0, 0), (1, 0)];
        let group = |m: u32| GroupIr { attributes: 0, coordinates: Vec::new(), corners: Vec::new(), indices: Vec::new(), use_table: vec![0xFFFF, m], places: 0 };
        ir.shapes[0].groups = vec![group(0)];
        let rigid = debake_gains(&ir, "testmodel", &meshes, &HashMap::new()).0;
        assert!(rigid[0].last().is_some_and(|g| g[1] > 1.3), "a rigid painted mesh is lifted underneath");
        ir.shapes[0].groups = vec![group(0), group(1)];
        let skin = debake_gains(&ir, "testmodel", &meshes, &HashMap::new()).0;
        assert!(skin[0].iter().all(|g| g.iter().all(|&x| (x - 1.0).abs() < 1e-9)), "a deforming mesh takes no gain: {:?}", skin[0].last());
    }

    /// A rigid part of a jointed model (a head on its one joint beside a skinned body) keeps its painted colours too.
    #[test]
    fn a_rigid_part_of_a_jointed_model_keeps_its_painted_colours() {
        let (mut ir, meshes) = lod_model(&["Face_v", "Body_v"], 12, 16);
        ir.draw_matrices = vec![(0, 0), (1, 0)];
        let group = |m: u32| GroupIr { attributes: 0, coordinates: Vec::new(), corners: Vec::new(), indices: Vec::new(), use_table: vec![0xFFFF, m], places: 0 };
        ir.shapes[0].groups = vec![group(0)];
        ir.shapes[1].groups = vec![group(0)];
        let rigid = debake_gains(&ir, "testmodel", &meshes, &HashMap::new()).0;
        assert!(rigid[0].last().is_some_and(|g| g[1] > 1.3), "a rigid model's painted part is lifted underneath");
        ir.shapes[1].groups = vec![group(1)];
        let jointed = debake_gains(&ir, "testmodel", &meshes, &HashMap::new()).0;
        assert!(jointed[0].iter().all(|g| g.iter().all(|&x| (x - 1.0).abs() < 1e-9)), "the rigid head takes no gain: {:?}", jointed[0].last());
    }

    /// The gain the bottom of the sphere of `lod_model(&[name], 12, 16)` is written with for the model `stem` (1: it has none,
    /// its colours stay as painted).
    fn bottom_gain(stem: &str, name: &str) -> f64 {
        let (ir, meshes) = lod_model(&[name], 12, 16);
        let (gains, _) = debake_gains(&ir, stem, &meshes, &HashMap::new());
        gains[0].last().map_or(1.0, |gain| gain[1])
    }

    /// A pack's `debake` share stands over the shipped table's for a game material (and gives its own model's material
    /// one); a row of the pack with an empty `debake` leaves the shipped share; the later layer's share stands.
    #[test]
    fn a_packs_debake_row_decides_over_the_shipped_row_and_a_later_layer_over_an_earlier() {
        use super::super::pack_tables::{test_scope, Kind::Materials};
        let head = "model\tmaterial\tclass\tdebake\n";
        // The shipped row keeps astrobasec's floorline_v as painted (debake 0); the default lifts a painted underside.
        let (kept, lifted) = (bottom_gain("astrobasec", "floorline_v"), bottom_gain("packmodel", "Ground_v"));
        assert!((kept - 1.0).abs() < 1e-9 && lifted > 1.3, "{kept} {lifted}");
        {
            let _pack = test_scope(&[(Materials, &format!("{head}astrobasec\tfloorline_v\t\t1\n"))]);
            assert!(bottom_gain("astrobasec", "floorline_v") > lifted, "the pack's 1 lifts what the shipped 0 kept");
            assert!((bottom_gain("astrobasec", "otherline_v") - lifted).abs() < 1e-9, "another material of the model: the default");
        }
        {
            let _pack = test_scope(&[(Materials, &format!("{head}astrobasec\tfloorline_v\tgloss\t\n"))]);
            assert!((bottom_gain("astrobasec", "floorline_v") - kept).abs() < 1e-9, "an empty debake cell leaves the shipped share");
        }
        {
            // Its own model's material: the default lifts it, the pack's 0 keeps it as painted.
            let _pack = test_scope(&[(Materials, &format!("{head}PackModel\tGround_*\t\t0\n"))]);
            assert!((bottom_gain("packmodel", "Ground_v") - 1.0).abs() < 1e-9);
            assert!((bottom_gain("othermodel", "Ground_v") - lifted).abs() < 1e-9, "another model: the default");
        }
        assert!((bottom_gain("packmodel", "Ground_v") - lifted).abs() < 1e-9, "the pack's rows go with its scope");
        let (zero, one) = (format!("{head}packmodel\tGround_v\t\t0\n"), format!("{head}packmodel\tGround_v\t\t1\n"));
        let low = |layers: [&str; 2]| {
            let _pack = test_scope(&[(Materials, layers[0]), (Materials, layers[1])]);
            bottom_gain("packmodel", "Ground_v")
        };
        assert!(low([&zero, &one]) > lifted, "the later 1 stands over the earlier 0");
        assert!((low([&one, &zero]) - 1.0).abs() < 1e-9, "the later 0 stands over the earlier 1");
    }

    /// A de-baking audit running (debake_audit.rs) reports the gains a model is written with, one row for its
    /// painted material, and not the references a far twin's main model gives (those are no gains of a file).
    #[test]
    fn an_audit_reports_the_written_gains_alone() {
        let (ir, meshes) = lod_model(&["Ground_v"], 12, 16);
        super::super::debake_audit::start();
        let (references, _) = debake_gains(&ir, "auditreferences", &meshes, &HashMap::new());
        assert!(!references[0].is_empty());
        rt_gains(&ir, "auditwritten", &meshes).expect("gains");
        let rows = super::super::debake_audit::take();
        let mine: Vec<_> = rows.iter().filter(|r| r.stem.starts_with("audit")).collect();
        assert_eq!(mine.len(), 1, "{mine:?}");
        assert_eq!((mine[0].stem.as_str(), mine[0].material.as_str(), mine[0].source, mine[0].vertices), ("auditwritten", "Ground_v", "vertex", meshes[0].positions.len()));
        assert!(mine[0].lifted > 0.3 && mine[0].fit_held && mine[0].r2.is_some_and(|r| r > 0.5), "{:?}", mine[0]);
        assert!(!super::super::debake_audit::active(), "taking the rows ends the collection");
    }

    /// The gain bytes (log2 steps, signed) of the vertex of ring `ring` and segment 0, for the first mesh.
    fn ring_steps(words: &[u32], rings: usize, segments: usize, ring: usize) -> [i32; 3] {
        assert!(ring <= rings);
        let w = words[ring * segments];
        [0, 1, 2].map(|k| i32::from(((w >> (8 * k)) & 255) as u8 as i8))
    }

    /// A planet's far twin takes its main model's references (debake.rs Reference) by material name: the gains at
    /// the top, the equator and the bottom then agree within one byte step (1/63 octave), with the lit-top-only
    /// paint of a real planet (a kink at the equator); judged by its own references the twin's equator is 7 steps
    /// off. The twin has half the main model's rings and a quarter fewer segments; the macro average reaches a
    /// fixed distance (debake.rs MACRO_RADIUS), so the mesh density does not move it. A twin of a third of the
    /// rings or fewer samples the sphere's poles too coarsely to agree to a step (4 rings: 4 steps at the bottom).
    #[test]
    fn a_far_twin_lifts_a_material_to_its_main_models_light() {
        let (main_ir, main_meshes) = lod_model(&["Ground_v"], 12, 16);
        let (twin_ir, twin_meshes) = lod_model(&["Ground_v"], 8, 12);
        let (main_words, main_refs) = {
            let (gains, used) = debake_gains(&main_ir, "testmodel", &main_meshes, &HashMap::new());
            let words: Vec<u32> = gains[0].iter().map(|&g| super::super::debake::encode(g)).collect();
            (words, references_by_name(&main_ir, used))
        };
        assert!(main_refs["ground_v"].fit.is_some(), "the lit-from-above sphere has a directional fit");
        let shared = shared_by_material(&twin_ir, &main_refs);
        assert_eq!(shared.len(), 1, "the material of the same name");
        let (_, twin_shared) = rt_gains_with(&twin_ir, "testmodellow", &twin_meshes, &shared).expect("gains");
        let (_, twin_own) = rt_gains_with(&twin_ir, "testmodellow", &twin_meshes, &HashMap::new()).expect("gains");
        let mut shared_worst = 0;
        let mut own_worst = 0;
        for (main_ring, twin_ring) in [(0, 0), (6, 4), (12, 8)] {
            let want = ring_steps(&main_words, 12, 16, main_ring);
            let got = ring_steps(&twin_shared, 8, 12, twin_ring);
            let own = ring_steps(&twin_own, 8, 12, twin_ring);
            for k in 0..3 {
                shared_worst = shared_worst.max((want[k] - got[k]).abs());
                own_worst = own_worst.max((want[k] - own[k]).abs());
            }
        }
        assert!(shared_worst <= 1, "top, equator, bottom within a byte step with the shared references: {shared_worst}");
        assert!(own_worst > 1, "the sharing matters: without it the twin differs by {own_worst} steps");
    }

    /// A twin's material the main model lacks keeps its own references, and the one it shares takes the main's.
    #[test]
    fn a_twin_material_the_main_model_lacks_keeps_its_own() {
        let (main_ir, main_meshes) = lod_model(&["Ground_v"], 12, 16);
        let (twin_ir, twin_meshes) = lod_model(&["Ground_v", "Rock_v"], 8, 12);
        let main_refs = references_by_name(&main_ir, debake_gains(&main_ir, "testmodel", &main_meshes, &HashMap::new()).1);
        let shared = shared_by_material(&twin_ir, &main_refs);
        assert_eq!(shared.keys().copied().collect::<Vec<_>>(), vec![0], "only Ground_v is shared");
        let (with, used) = debake_gains(&twin_ir, "testmodellow", &twin_meshes, &shared);
        let (own, own_used) = debake_gains(&twin_ir, "testmodellow", &twin_meshes, &HashMap::new());
        assert_eq!(with[1], own[1], "Rock_v, absent from the main model, is judged by the twin itself");
        assert_eq!(used[&1], own_used[&1]);
        assert_ne!(with[0], own[0], "Ground_v takes the main model's");
        assert_eq!(used[&0], main_refs["ground_v"], "and uses its references whole");
    }

    /// One triangle drawn with material 0 (`material` NONE: a model with none), and the materials given.
    fn triangle_model(materials: Vec<MaterialIr>) -> ModelIr {
        let mut ir = ModelIr::default();
        ir.arrays.positions = vec![[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]];
        ir.source_vertex_count = 3;
        ir.full_weight_count = 2;
        let corners = (0..3).map(|n| Corner { position: n, normal: 0, tangent: 0, binormal: 0, color: [0; 2], coord: Vec::new(), matrix: 0, texture_matrix: Vec::new() }).collect();
        let material = if materials.is_empty() { NONE } else { 0 };
        ir.shapes.push(ShapeIr {
            groups: vec![GroupIr { attributes: 0, coordinates: Vec::new(), corners, indices: vec![0, 1, 2], use_table: vec![0], places: 3 }],
            material, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3],
        });
        ir.materials = materials;
        ir
    }

    /// Two materials: one painted from its vertex colour (de-baked), one unlit with a stage and a plain colour.
    fn two_materials() -> Vec<MaterialIr> {
        let mut ground = MaterialIr { name: "Ground_v".into(), channel_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        ground.channels[0].material_source = 1;
        let mut plain = MaterialIr { name: "Plain".into(), channel_count: 1, pixel_stage_count: 1, depth_write: 1, cull: 2, alpha_comp0: 7, alpha_comp1: 7, ..Default::default() };
        plain.stages.push(StageIr { coord: 0xFF, map: 0xFF, channel: 0, color_in: [15, 15, 15, 10], alpha_in: [7, 7, 7, 5], color_clamp: 1, alpha_clamp: 1, ..Default::default() });
        plain.material_color = [[255; 4]; 2];
        plain.swaps = [[0, 1, 2, 3]; 4];
        vec![ground, plain]
    }

    /// RTMT is the model's last section, optional (flags 0), a record a material and then their stage copies; a model
    /// with no material has none.
    #[test]
    fn rtmt_holds_a_record_a_material_and_none_without_materials() {
        let ir = triangle_model(two_materials());
        let bytes = write(&ir, "rtmt", &Written::unknown(), &mut Default::default()).unwrap();
        let table = sections(&bytes).unwrap();
        let rtmt = table.last().unwrap();
        assert_eq!(&rtmt.name, b"RTMT");
        assert_eq!((rtmt.flags, rtmt.count, rtmt.stride), (0, 2, super::super::rt_measure::RTMT_BYTES as u32), "optional: a reader that does not know it skips it");
        assert!(table.iter().filter(|s| &s.name != b"RTMT").all(|s| s.at + s.size <= rtmt.at), "after every other section");
        // Two records, then the second material's colour program: its head and one stage.
        let (records, stage) = (
            2 * super::super::rt_measure::RTMT_BYTES,
            super::super::rt_measure::RTMT_PROGRAM_HEAD_BYTES + super::super::rt_measure::RTMT_STAGE_BYTES,
        );
        assert_eq!(rtmt.size as usize, records + stage);
        let word = |at: usize| u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap());
        let record = |i: usize| rtmt.at as usize + i * super::super::rt_measure::RTMT_BYTES;
        assert_eq!((bytes[record(0)], bytes[record(0) + 1], word(record(0) + 48)), (7, 0, 0), "painted, no stages");
        assert_eq!((bytes[record(1)], bytes[record(1) + 1], word(record(1) + 48)), (7, 1, rtmt.at + records as u32), "one stage, its program after the records");
        let none = write(&triangle_model(Vec::new()), "rtmt", &Written::unknown(), &mut Default::default()).unwrap();
        assert!(sections(&none).unwrap().iter().all(|s| &s.name != b"RTMT"), "no materials, no RTMT");
    }

    /// The model's raster sections are the bytes they were without RTMT: same places, same contents.
    #[test]
    fn rtmt_leaves_every_raster_byte_where_it_was() {
        let ir = triangle_model(two_materials());
        let with = write(&ir, "rtmt", &Written::unknown(), &mut Default::default()).unwrap();
        let without = write_model(&ir, "rtmt", &Written::unknown(), &mut Default::default(), false).unwrap();
        let (with_table, without_table) = (sections(&with).unwrap(), sections(&without).unwrap());
        assert_eq!(with_table.len(), without_table.len() + 1);
        for s in &without_table {
            let t = section(&with_table, &s.name).unwrap();
            assert_eq!((t.flags, t.at, t.size, t.count, t.stride), (s.flags, s.at, s.size, s.count, s.stride), "{}", String::from_utf8_lossy(&s.name));
            assert_eq!(with[s.at as usize..(s.at + s.size) as usize], without[s.at as usize..(s.at + s.size) as usize], "{}", String::from_utf8_lossy(&s.name));
        }
        // Everything before RTMT, the padding between the sections too.
        let rtmt = section(&with_table, b"RTMT").unwrap();
        let end = without_table.iter().map(|s| s.at + s.size).max().unwrap();
        assert_eq!(rtmt.at, (end + 3) & !3);
        assert_eq!(with[HEADER_WORDS * 4..end as usize], without[HEADER_WORDS * 4..end as usize]);
    }

    /// A painted material whose vertex colour de-bakes is lit by the tracer (record flags 2); one that does not de-bake
    /// keeps its paint as the light, and a lit material is no painted one.
    #[test]
    fn a_painted_material_that_debakes_is_painted_lit() {
        use super::super::rt_measure::{rtmt, HIT2_PAINTED_LIT, RTMT_BYTES};
        let (mut ir, meshes) = painted_model();
        // Material 0 paints from its vertex colour (de-bakes), material 1 is a plain unlit colour (does not).
        let flag = |ir: &ModelIr, i: usize| rtmt(ir, "testmodel", &meshes, 0).unwrap()[i * RTMT_BYTES + 101];
        assert_eq!(rtmt(&ir, "testmodel", &meshes, 0).unwrap()[0], 7, "painted: not lit, opaque");
        assert_eq!((flag(&ir, 0), flag(&ir, 1)), (HIT2_PAINTED_LIT, 0));
        // Material 1 given a map stage (debake_map::debakes_map: its light may be painted in its map) whose map holds
        // no light on any mesh (none readable here): not de-baked, so it shows itself (a fire bar's core went black,
        // relit with the sun behind it in space).
        let mapped = &mut ir;
        if mapped.materials[1].stages.is_empty() {
            mapped.materials[1].stages.push(Default::default());
        }
        mapped.materials[1].stages[0].map = 0;
        mapped.materials[1].stages[0].coord = 0;
        assert!(super::super::debake_map::debakes_map(&mapped.materials[1]));
        assert_eq!(rtmt(&mapped, "testmodel", &meshes, 0).unwrap()[RTMT_BYTES], 7, "a mapped unlit colour is still painted");
        assert_eq!(flag(&mapped, 1), 0, "a map that holds no light is not de-baked: it shows itself");
        // Lit by the game's lights, its colour the vertex's: de-baked but a lit class, not Painted.
        ir.materials[0].channels[0].enable = 1;
        ir.materials[0].channels[0].light_mask = 1;
        assert_ne!(rtmt(&ir, "testmodel", &meshes, 0).unwrap()[0], 7);
        assert_eq!(flag(&ir, 0) & HIT2_PAINTED_LIT, 0, "only a painted class is painted lit");
    }

    #[test]
    fn a_sampler_is_the_decode_of_the_disc_codes() {
        let mut t = TextureIr {
            name: String::new(), format: 0, width: 1, height: 1, wrap_s: 2, wrap_t: 1, mipmap: 1, anisotropy: 2,
            min_filter: 0, mag_filter: 0, min_lod: -1.5, max_lod: 10.0, levels: 1, lod_bias: 0.25, record: 0,
        };
        // (minification code, linear, mip mode) for the six codes, by Material.cpp's rule before 2.10.
        for (code, linear, mip) in [(0u8, 0u8, 0u8), (1, 1, 0), (2, 0, 1), (3, 1, 1), (4, 0, 2), (5, 1, 2)] {
            t.min_filter = code;
            for mag in [0u8, 1] {
                t.mag_filter = mag;
                let s = sampler_bytes(&t);
                assert_eq!(&s[..8], &[2, 1, linear, u8::from(mag != 0), mip, 2, 0, 0], "code {code}, mag {mag}");
                assert_eq!(f32::from_le_bytes(s[8..12].try_into().unwrap()), -1.5);
                assert_eq!(f32::from_le_bytes(s[12..16].try_into().unwrap()), 10.0);
                assert_eq!(f32::from_le_bytes(s[16..20].try_into().unwrap()), 0.25);
            }
        }
    }

    #[test]
    fn the_section_table_names_every_array_where_12_put_it() {
        let mut ir = ModelIr::default();
        ir.arrays.positions = vec![[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0]];
        ir.source_vertex_count = 3;
        ir.full_weight_count = 2;
        let corners = (0..3).map(|n| Corner { position: n, normal: 0, tangent: 0, binormal: 0, color: [0; 2], coord: Vec::new(), matrix: 0, texture_matrix: Vec::new() }).collect();
        ir.shapes.push(ShapeIr {
            groups: vec![GroupIr { attributes: 0, coordinates: Vec::new(), corners, indices: vec![0, 1, 2], use_table: vec![0], places: 3 }],
            material: NONE, matrix_type: 0, radius: 0.0, min: [0.0; 3], max: [0.0; 3],
        });
        let bytes = write(&ir, "sections", &Written::unknown(), &mut Default::default()).unwrap();
        let word = |at: usize| u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap());
        assert_eq!((word(0), word(4), word(8) as usize), (MAGIC, VERSION, bytes.len()));
        assert!((6..HEADER_WORDS).all(|k| word(k * 4) == 0), "the header's room past the table's place is zero");
        let table = sections(&bytes).unwrap();
        let names: Vec<&[u8; 4]> = table.iter().map(|s| &s.name).collect();
        assert_eq!(names, [b"MODL", b"JNTS", b"STEP", b"JMSH", b"DMTX", b"ENVL", b"MIXS", b"IBND", b"IMPT", b"MESH", b"TEXR", b"NAME", b"GEOM", b"TIMG",
            b"MATL", b"MSRC", b"FORM", b"SLOT", b"COOR", b"CMTX", b"FTEX", b"FINP", b"CBLK", b"CROW", b"SAMP"]);
        assert!(table.iter().all(|s| s.flags == SECTION_REQUIRED && u64::from(s.count) * u64::from(s.stride) <= u64::from(s.size)));
        // The arrays in file order, each after the one before, all past the header; the scalars after the images.
        let mut placed: Vec<Section> = table[1..].to_vec();
        placed.sort_by_key(|s| (s.at, s.size));
        for pair in placed.windows(2) {
            assert!(pair[0].at + pair[0].size <= pair[1].at, "{:?} then {:?}", pair[0], pair[1]);
        }
        assert!(table[1].at as usize >= HEADER_WORDS * 4);
        let modl = section(&table, b"MODL").unwrap();
        let images = section(&table, b"TIMG").unwrap();
        assert_eq!(modl.at, images.at + images.size);
        assert_eq!((word(modl.at as usize), word(modl.at as usize + 4)), (2, 3));
        assert_eq!(section(&table, b"MESH").unwrap().count, 1);
        assert_eq!(section(&table, b"JNTS").unwrap().count, 0);
        let geom = section(&table, b"GEOM").unwrap();
        assert!(geom.size > 0 && geom.at % 32 == 0);
        // A reader refuses another version and a table past the end.
        let mut other = bytes.clone();
        other[4..8].copy_from_slice(&12u32.to_le_bytes());
        assert!(sections(&other).unwrap_err().to_string().contains("version 12"));
        let mut past = bytes.clone();
        past[16..20].copy_from_slice(&1000u32.to_le_bytes());
        assert!(sections(&past).is_err());
        assert!(section(&table, b"NONE").is_err(), "a name the table lacks is refused");
    }

    #[test]
    fn mesh_index_width_changes_above_65535_and_wide_matrix_ids_survive() {
        for count in [65535usize, 65536] {
            let mut ir = ModelIr::default();
            ir.arrays.positions = (0..count).map(|n| [n as f32, 0.0, 0.0]).collect();
            ir.source_vertex_count = count as u32;
            let corners = (0..count).map(|n| Corner { position: n as u32, normal: 0, tangent: 0, binormal: 0, color: [0;2], coord: Vec::new(), matrix: 0, texture_matrix: Vec::new() }).collect();
            ir.shapes.push(ShapeIr {
                groups: vec![GroupIr { attributes: 0, coordinates: Vec::new(), corners, indices: (0..(count as u32 + (3-count as u32%3)%3)).map(|i| i % count as u32).collect(), use_table: vec![70000], places: count as u32 }],
                material: NONE, matrix_type: 0, radius: 0.0, min: [0.0;3], max: [0.0;3]
            });
            let bytes = write(&ir, "wide", &Written::unknown(), &mut Default::default()).unwrap();
            let word = |at| u32::from_le_bytes(bytes[at..at+4].try_into().unwrap());
            let table = sections(&bytes).unwrap();
            let mesh = section(&table, b"MESH").unwrap().at as usize;
            assert_eq!(bytes[mesh + 72], if count > 65535 {4} else {2});
            assert_eq!(word(mesh + 64), 70000);
            let indices = word(mesh + 52) as usize;
            if count > 65535 { assert_eq!((0..word(mesh+32) as usize).map(|i| word(indices+i*4)).max(), Some((count-1) as u32)); }
        }
    }
}

#[cfg(test)]
#[path = "form_kind_tests.rs"]
mod form_kind_tests;
