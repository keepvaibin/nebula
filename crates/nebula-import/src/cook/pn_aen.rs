//! Watertight curved surfaces (audit 02 §2.2-§2.4, §11.1): a model's triangles refined once, in the cook, as one
//! surface. It replaces curves.rs's per-vertex `sampled()` decision and its per-group tolerance.
//!
//!  - **Bind space.** Every corner is taken to bind (model) space before anything is welded or measured: a rigid draw
//!    matrix's corner by its joint's bind matrix (`joint_bind · p`, from the model's inverse binds where it has one, else
//!    from the joint walk the game makes, Model.cpp Skeleton), an envelope's corner as it is. Places are positions equal
//!    by value in that space, so two joints' local points that happen to share numbers are never welded (CS-08).
//!  - **One tolerance a model.** τ = max(0.4, extent / 800) over the whole model's bind-space extent, never a group's.
//!    Falling water alone (ModelIr::falls) takes 1 / 400 of its triangle's longest side where that is finer: Beach Bowl's
//!    hangs in a model 44,000 units tall, and by that model's 55 its lip was three flat rows. The strands and the view
//!    through it broke at each. An edge takes the finest of its faces', so two that share it still bend it as one.
//!  - **Per-edge decisions (I-5).** An edge is decided once, from its own data in canonical order (lower place first),
//!    and every face holding it reads that decision:
//!     - smooth (two faces whose corner normals agree within 2° at both ends; faces within 62°; both ends' averaged
//!       normals within 35° of both faces): a PN cubic from the averaged (AEN) normals, each end leaning only as far as
//!       the surface there turns (below);
//!     - a feature (an open boundary, split normals, three or more faces): along its crease curve where each end sits on
//!       a gentle, evenly sampled crease backed by a curved surface (today's crease tests: turn 0.5° to 62°, lengths
//!       within 2.5×, a smoothed normal of the surface in the crease's plane within 10° of the circle's), the end straight
//!       otherwise (a corner or a dart end);
//!     - straight where any face holding it cannot be refined (no normals, a tangent frame, a matrix the model lacks).
//!  - **A lean needs a surface that turns.** A normal averaged equally over a plank's long flat top and the narrow border
//!    that rounds its end leans by half their turn, and a cubic across the whole length of the plank takes that for the
//!    curve of one large arc: the plank arches. So an end's lean toward the edge is measured against the lean of its
//!    faces' own normal weighted by their areas, which a round surface's even faces give as well and a plank's border
//!    does not. Faces whose lengths are within 2.5× of each other (the crease's own limit) keep the whole lean, past 4×
//!    none is left, and between the two it goes evenly. An end on a crease has faces on one side alone, so the lean its
//!    far end kept speaks for it too.
//!  - **Levels.** An edge's bow is the cubic's largest distance from its chord over 16 points; its level the least L with
//!    bow / 4^L ≤ τ, capped at L_max = 5 (32 segments). An edge whose bow is within τ is straight.
//!  - **Fold guard.** A refined face whose patch normal turns more than 60° from its shading normal anywhere it is
//!    sampled (N_s · N_g ≤ 0.5) has its bent edges made straight, for every face holding them, until none folds.
//!  - **Watertight by index (I-2).** Edge points are made once per edge, keyed (lower place, upper place, k), and every
//!    face holding the edge uses those points; a face's interior is a conforming pattern (an inner grid at the face's
//!    largest level, a zipper strip to each edge at its own level), so no T-junction opens between faces, groups,
//!    shapes or materials. An attribute seam (UV, colour) is the same point with its own attributes: its position,
//!    normal and matrix bit-identical, which the cook asserts.
//!  - **Weights.** A refined vertex's joint weights are its corners' blended (barycentric), the four largest kept and
//!    made to sum to one in sixteen-bit steps. Where every corner it blends shares one draw matrix it keeps that matrix
//!    (a rigid one's point taken back to its joint's space); otherwise it gets an envelope of its own (DMTX flag 1,
//!    ENVL/MIXS entries) and stays in bind space.

use super::model_ir::*;
use anyhow::{bail, Result};
use std::collections::HashMap;

pub const TAU_FLOOR: f64 = 0.4;
pub const TAU_OF_EXTENT: f64 = 1.0 / 800.0;
/// Falling water's, of its triangle's longest side: no piece of a bend turns more than about four degrees.
pub const TAU_OF_FALL: f64 = 1.0 / 400.0;
pub const MOST_LEVELS: u32 = 5;
pub const BOW_SAMPLES: u32 = 16;
/// N_s · N_g at or below this folds.
pub const FOLD_DOT: f64 = 0.5;
/// The area-weighted lean over the normal's own, for faces 2.5 and 4 times as long as their neighbours (each 2 / (1 + r)):
/// from the first up a lean is kept whole, from the second down none of it.
pub const LEAN_WHOLE: f64 = 2.0 / 3.5;
pub const LEAN_NONE: f64 = 2.0 / 5.0;

type D3 = [f64; 3];
/// A 3x4 row-major affine matrix (the game's Mtx).
pub type M34 = [[f64; 4]; 3];

const IDENTITY: M34 = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0]];

fn cos_deg(d: f64) -> f64 {
    d.to_radians().cos()
}
fn add(a: D3, b: D3) -> D3 {
    [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
}
fn sub(a: D3, b: D3) -> D3 {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn mul(a: D3, s: f64) -> D3 {
    [a[0] * s, a[1] * s, a[2] * s]
}
fn dot(a: D3, b: D3) -> f64 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: D3, b: D3) -> D3 {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}
fn length(a: D3) -> f64 {
    dot(a, a).sqrt()
}
fn normalized(a: D3) -> D3 {
    let l = length(a);
    if l > 0.0 && l.is_finite() { mul(a, 1.0 / l) } else { [0.0; 3] }
}
fn widen(v: [f32; 3]) -> D3 {
    [v[0] as f64, v[1] as f64, v[2] as f64]
}
fn narrow(v: D3) -> [f32; 3] {
    [v[0] as f32, v[1] as f32, v[2] as f32]
}

fn mat_mul(a: &M34, b: &M34) -> M34 {
    let mut m = [[0.0; 4]; 3];
    for r in 0..3 {
        for c in 0..4 {
            m[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c] + if c == 3 { a[r][3] } else { 0.0 };
        }
    }
    m
}
fn apply(m: &M34, p: D3) -> D3 {
    [
        m[0][0] * p[0] + m[0][1] * p[1] + m[0][2] * p[2] + m[0][3],
        m[1][0] * p[0] + m[1][1] * p[1] + m[1][2] * p[2] + m[1][3],
        m[2][0] * p[0] + m[2][1] * p[1] + m[2][2] * p[2] + m[2][3],
    ]
}
/// A normal through m: the inverse transpose of its linear part, renormalised.
/// A direction of a surface (a tangent) moved by `m`'s turn and scale, unit.
fn apply_direction(m: &M34, v: D3) -> D3 {
    normalized([
        m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
        m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
        m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2],
    ])
}

/// A vertex's two tangent directions (its NBT's second and third vectors, in their order) made square to its normal
/// and to each other, the first kept nearest its own way and the pair's handedness kept: Gram-Schmidt. Zero where the
/// vertex has none, or one lies along the normal.
fn square_frame(n: D3, frame: [D3; 2]) -> [D3; 2] {
    let first = normalized(sub(frame[0], mul(n, dot(n, frame[0]))));
    let second = normalized(sub(sub(frame[1], mul(n, dot(n, frame[1]))), mul(first, dot(first, frame[1]))));
    if first == [0.0; 3] || second == [0.0; 3] { [[0.0; 3]; 2] } else { [first, second] }
}

fn apply_normal(inverse: &M34, n: D3) -> D3 {
    normalized([
        inverse[0][0] * n[0] + inverse[1][0] * n[1] + inverse[2][0] * n[2],
        inverse[0][1] * n[0] + inverse[1][1] * n[1] + inverse[2][1] * n[2],
        inverse[0][2] * n[0] + inverse[1][2] * n[1] + inverse[2][2] * n[2],
    ])
}
fn mat_inverse(m: &M34) -> Option<M34> {
    let (a, b, c) = (m[0], m[1], m[2]);
    let det = a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0]);
    if !(det.abs() > 1e-30) || !det.is_finite() {
        return None;
    }
    let i = 1.0 / det;
    let mut r = [[0.0; 4]; 3];
    r[0][0] = (b[1] * c[2] - b[2] * c[1]) * i;
    r[0][1] = (a[2] * c[1] - a[1] * c[2]) * i;
    r[0][2] = (a[1] * b[2] - a[2] * b[1]) * i;
    r[1][0] = (b[2] * c[0] - b[0] * c[2]) * i;
    r[1][1] = (a[0] * c[2] - a[2] * c[0]) * i;
    r[1][2] = (a[2] * b[0] - a[0] * b[2]) * i;
    r[2][0] = (b[0] * c[1] - b[1] * c[0]) * i;
    r[2][1] = (a[1] * c[0] - a[0] * c[1]) * i;
    r[2][2] = (a[0] * b[1] - a[1] * b[0]) * i;
    for row in 0..3 {
        r[row][3] = -(r[row][0] * m[0][3] + r[row][1] * m[1][3] + r[row][2] * m[2][3]);
    }
    Some(r)
}
fn from_rows(f: &[f32; 12]) -> M34 {
    let mut m = [[0.0; 4]; 3];
    for r in 0..3 {
        for c in 0..4 {
            m[r][c] = f[r * 4 + c] as f64;
        }
    }
    m
}
fn to_rows(m: &M34) -> [f32; 12] {
    let mut f = [0.0f32; 12];
    for r in 0..3 {
        for c in 0..4 {
            f[r * 4 + c] = m[r][c] as f32;
        }
    }
    f
}

/// Skeleton::translateRotateMtx (Transform.cpp): R = Rz Ry Rx, the translation in the last column.
fn translate_rotate(rotation: [f32; 3], t: D3) -> M34 {
    let (sx, cx) = (rotation[0] as f64).sin_cos();
    let (sy, cy) = (rotation[1] as f64).sin_cos();
    let (sz, cz) = (rotation[2] as f64).sin_cos();
    [
        [cz * cy, sx * cz * sy - cx * sz, cx * cz * sy + sx * sz, t[0]],
        [sz * cy, sx * sz * sy + cx * cz, cx * sz * sy - sx * cz, t[1]],
        [-sy, cy * sx, cy * cx, t[2]],
    ]
}
/// NebulaMtxApplyScale: m times a scale (its columns scaled, the translation kept).
fn scale_columns(m: &M34, s: D3) -> M34 {
    let mut r = *m;
    for row in r.iter_mut() {
        for c in 0..3 {
            row[c] *= s[c];
        }
    }
    r
}

/// Each joint's bind (rest) matrix, model space from joint space, and its inverse; from the model's inverse binds where
/// it has a usable one for the joint, else from the joint walk at rest (Model.cpp Skeleton::calcBasic / calcSoftimage /
/// calcMaya with the base the identity and the model's scale 1).
#[derive(Clone, Debug)]
pub struct BindSpace {
    pub world: Vec<M34>,
    pub inverse: Vec<M34>,
    /// Whether joint j's matrices came from the model's own inverse bind.
    pub from_inverse_bind: Vec<bool>,
    /// The joint walk's own matrix for each joint (for the check against the model's inverse binds).
    pub walked: Vec<M34>,
}

pub fn bind_space(ir: &ModelIr) -> BindSpace {
    let n = ir.joints.len();
    let mut walked = vec![IDENTITY; n];
    // Depth first from the parentless joints in file order: children, then the younger sibling.
    struct State {
        current: M34,
        current_scale: D3,
        parent_scale: D3,
    }
    let mut stack: Vec<(u32, State)> = Vec::new();
    for (i, j) in ir.joints.iter().enumerate().rev() {
        if j.parent == NONE {
            stack.push((i as u32, State { current: IDENTITY, current_scale: [1.0; 3], parent_scale: [1.0; 3] }));
        }
    }
    let mut seen = vec![false; n];
    while let Some((j, s)) = stack.pop() {
        let Some(joint) = ir.joints.get(j as usize) else { continue };
        if std::mem::replace(&mut seen[j as usize], true) {
            continue;
        }
        let scale = widen(joint.scale);
        let t = widen(joint.translation);
        let (current, current_scale, parent_scale, world) = match ir.scale_mode {
            1 => {
                // Softimage: the translation by the scale so far, the matrix unscaled; the joint's matrix scaled by the
                // whole scale with the unscaled translation.
                let anm = translate_rotate(joint.rotation, [t[0] * s.current_scale[0], t[1] * s.current_scale[1], t[2] * s.current_scale[2]]);
                let current = mat_mul(&s.current, &anm);
                let cs = [s.current_scale[0] * scale[0], s.current_scale[1] * scale[1], s.current_scale[2] * scale[2]];
                let mut world = scale_columns(&current, cs);
                for r in 0..3 {
                    world[r][3] = current[r][3];
                }
                (current, cs, s.parent_scale, world)
            }
            2 => {
                // Maya: scale compensation takes the parent's scale back off the joint's rotation rows.
                let mut anm = scale_columns(&translate_rotate(joint.rotation, t), scale);
                if joint.scale_compensate == 1 {
                    for r in 0..3 {
                        let inv = 1.0 / s.parent_scale[r];
                        for c in 0..3 {
                            anm[r][c] *= inv;
                        }
                    }
                }
                let current = mat_mul(&s.current, &anm);
                (current, s.current_scale, scale, current)
            }
            _ => {
                let anm = scale_columns(&translate_rotate(joint.rotation, t), scale);
                let current = mat_mul(&s.current, &anm);
                let cs = [s.current_scale[0] * scale[0], s.current_scale[1] * scale[1], s.current_scale[2] * scale[2]];
                (current, cs, s.parent_scale, current)
            }
        };
        walked[j as usize] = world;
        if joint.younger != NONE {
            stack.push((joint.younger, State { current: s.current, current_scale: s.current_scale, parent_scale: s.parent_scale }));
        }
        if joint.child != NONE {
            stack.push((joint.child, State { current, current_scale, parent_scale }));
        }
    }
    let mut world = walked.clone();
    let mut inverse: Vec<M34> = walked.iter().map(|m| mat_inverse(m).unwrap_or(IDENTITY)).collect();
    let mut from_inverse_bind = vec![false; n];
    for j in 0..n {
        if let Some(ib) = ir.inverse_binds.get(j) {
            let m = from_rows(ib);
            if ib.iter().any(|&v| v != 0.0) && ib.iter().all(|v| v.is_finite()) {
                if let Some(w) = mat_inverse(&m) {
                    world[j] = w;
                    inverse[j] = m;
                    from_inverse_bind[j] = true;
                }
            }
        }
    }
    BindSpace { world, inverse, from_inverse_bind, walked }
}

/// A vertex position of draw matrix `dm` taken to bind space (a rigid matrix's by its joint's bind matrix; an
/// envelope's is there already).
pub fn point_to_bind(b: &BindSpace, draw: &[(u8, u32)], dm: u32, p: [f32; 3]) -> [f64; 3] {
    match draw.get(dm as usize) {
        Some(&(0, j)) if (j as usize) < b.world.len() => apply(&b.world[j as usize], widen(p)),
        _ => widen(p),
    }
}

/// A normal of draw matrix `dm` taken to bind space.
pub fn normal_to_bind(b: &BindSpace, draw: &[(u8, u32)], dm: u32, n: [f32; 3]) -> [f64; 3] {
    match draw.get(dm as usize) {
        Some(&(0, j)) if (j as usize) < b.inverse.len() => apply_normal(&b.inverse[j as usize], widen(n)),
        _ => normalized(widen(n)),
    }
}

/// A direction in bind space taken to draw matrix `dm`'s space (a tangent: by the inverse of the joint's linear part).
pub fn vector_from_bind(b: &BindSpace, draw: &[(u8, u32)], dm: u32, v: [f64; 3]) -> [f64; 3] {
    match draw.get(dm as usize) {
        Some(&(0, j)) if (j as usize) < b.inverse.len() => {
            let m = &b.inverse[j as usize];
            normalized([
                m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
                m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
                m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2],
            ])
        }
        _ => normalized(v),
    }
}

/// A vertex's joint weights: (joint, weight), joints ascending.
pub type Weights = Vec<(u32, f64)>;

/// A draw matrix's weights: a rigid one its joint at 1, an envelope its own.
pub fn draw_matrix_weights(ir_draw: &[(u8, u32)], envelopes: &[Vec<(u32, f32)>], dm: u32) -> Option<Weights> {
    let &(flag, index) = ir_draw.get(dm as usize)?;
    if flag == 0 {
        return Some(vec![(index, 1.0)]);
    }
    let e = envelopes.get(index as usize)?;
    let mut w: Weights = Vec::with_capacity(e.len());
    for &(j, v) in e {
        match w.iter_mut().find(|x| x.0 == j) {
            Some(x) => x.1 += v as f64,
            None => w.push((j, v as f64)),
        }
    }
    w.sort_by_key(|x| x.0);
    Some(w)
}

/// The four largest weights (ties to the lower joint), in sixteen-bit steps summing to 65535 exactly (largest
/// remainder), joints and weights; unused slots joint 0 weight 0. A rigid vertex is (j, 0, 0, 0 | 65535, 0, 0, 0).
pub fn top4(w: &[(u32, f64)]) -> ([u16; 4], [u16; 4]) {
    let mut sorted: Vec<(u32, f64)> = w.iter().copied().filter(|x| x.1 > 0.0).collect();
    sorted.sort_by(|a, b| b.1.partial_cmp(&a.1).unwrap_or(std::cmp::Ordering::Equal).then(a.0.cmp(&b.0)));
    sorted.truncate(4);
    let total: f64 = sorted.iter().map(|x| x.1).sum();
    let mut joints = [0u16; 4];
    let mut weights = [0u16; 4];
    if sorted.is_empty() || !(total > 0.0) {
        weights[0] = 65535;
        return (joints, weights);
    }
    let exact: Vec<f64> = sorted.iter().map(|x| x.1 / total * 65535.0).collect();
    let mut floors: Vec<u32> = exact.iter().map(|v| v.floor() as u32).collect();
    let mut left = 65535u32 - floors.iter().sum::<u32>();
    let mut order: Vec<usize> = (0..sorted.len()).collect();
    order.sort_by(|&a, &b| (exact[b] - exact[b].floor()).partial_cmp(&(exact[a] - exact[a].floor())).unwrap_or(std::cmp::Ordering::Equal).then(a.cmp(&b)));
    for &i in order.iter().cycle() {
        if left == 0 {
            break;
        }
        floors[i] += 1;
        left -= 1;
    }
    for (k, (j, _)) in sorted.iter().enumerate() {
        joints[k] = *j as u16;
        weights[k] = floors[k] as u16;
    }
    (joints, weights)
}

/// The weights a top4 result stands for, as f32 envelope weights (joint, weight), zero weights left out.
fn top4_envelope(t: &([u16; 4], [u16; 4])) -> Vec<(u32, f32)> {
    (0..4).filter(|&k| t.1[k] != 0).map(|k| (u32::from(t.0[k]), t.1[k] as f32 / 65535.0)).collect()
}

fn blend(parts: &[(&Weights, f64)]) -> Weights {
    let mut out: Weights = Vec::new();
    for (w, f) in parts {
        if *f == 0.0 {
            continue;
        }
        for &(j, v) in w.iter() {
            match out.iter_mut().find(|x| x.0 == j) {
                Some(x) => x.1 += v * f,
                None => out.push((j, v * f)),
            }
        }
    }
    out.sort_by_key(|x| x.0);
    out
}

/// A reference into a shape's refined triangles: one of its groups' own corners, or a vertex refinement added.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
pub enum RefIndex {
    Corner { group: u32, corner: u32 },
    Added(u32),
}

/// A vertex refinement added to a shape, in its draw matrix's space.
#[derive(Clone, Debug, PartialEq)]
pub struct AddedVertex {
    pub position: [f32; 3],
    pub normal: [f32; 3],
    /// Its tangent and binormal in its group's NBT order (model_write::corner_normal's second and third), square to its
    /// normal: its corners' mixed by the same weights as its coordinates, moved as its normal is, then squared. Zero
    /// where its group carries no NBT.
    pub frame: [[f32; 3]; 2],
    pub uv: Vec<[f32; 2]>,
    pub color0: u32,
    pub color1: u32,
    /// The model's draw matrix (DMTX index), possibly one refinement appended.
    pub matrix: u32,
}

/// A shape's refined triangles.
#[derive(Clone, Debug, Default)]
pub struct ShapeRefine {
    pub indices: Vec<RefIndex>,
    pub added: Vec<AddedVertex>,
    /// The largest bow of an edge of the shape refinement rounds (model units, bind space).
    pub bow: f32,
}

/// What an edge is to the refiner (census classes).
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash, PartialOrd, Ord)]
pub enum EdgeClass {
    /// A face holding it cannot be refined.
    Locked,
    Boundary,
    Feature,
    NonManifold,
    /// Smooth, both ends plausible: a PN cubic.
    Smooth,
    /// Smooth by its normals, refused by the per-edge angle test: straight.
    SmoothRejected,
    /// Its two ends at one place (a zero-length edge).
    Degenerate,
    /// Part of a T-junction the source already has: straight.
    Junction,
}

/// Counts over a model's refinement.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct RefineStats {
    pub plain_triangles: u64,
    pub refined_triangles: u64,
    pub places: u64,
    pub edges: u64,
    pub by_class: Vec<(EdgeClass, u64)>,
    pub bent_smooth: u64,
    pub bent_crease: u64,
    pub folded_faces: u64,
    pub demoted_edges: u64,
    pub most_bow: f64,
    /// Smooth edges whose ends' normals lean further than the surface there turns (a plank's rounded end).
    pub leans_cut: u64,
    pub capped_edges: u64,
    /// CS-01: edges whose faces' emitted segments disagree (a crack or T-junction).
    pub cs01: u64,
    /// CS-05: smooth bending edges made from one end's normal alone.
    pub cs05: u64,
    /// CS-08: places welding corners whose bind-space positions differ.
    pub cs08: u64,
    /// Attribute splits: edge points emitted more than once with their own attributes.
    pub attribute_splits: u64,
    pub new_envelopes: u64,
    /// Edges kept straight because a T-junction of the source lies on them.
    pub junction_edges: u64,
    /// Joints whose walked bind matrix disagrees with the model's inverse bind by more than 1e-3 (relative).
    pub bind_disagreements: u64,
}

/// A model's refinement: each shape's (None where nothing of it bends), and the draw tables with what it appended.
#[derive(Clone, Debug, Default)]
pub struct ModelRefine {
    pub shapes: Vec<Option<ShapeRefine>>,
    pub draw_matrices: Vec<(u8, u32)>,
    pub envelopes: Vec<Vec<(u32, f32)>>,
    pub inverse_binds: Vec<[f32; 12]>,
    pub tau: f64,
    pub stats: RefineStats,
    /// Each shape's triangles as places (welded in bind space), every triangle of every group, for thin_geom.
    pub triangle_places: Vec<Vec<[u32; 3]>>,
}

/// How places are made (the planted CS-08 fault welds raw positions, whatever space they are in).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Weld {
    BindSpace,
    /// For the planted-fault test only: positions as stored, each in its own matrix's space.
    RawPositions,
}

/// How the tolerance is taken (the planted G-05 fault takes it per group, as curves.rs did).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Tolerance {
    Model,
    /// For the planted-fault test only.
    PerGroup,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Options {
    pub weld: Weld,
    pub tolerance: Tolerance,
    pub fold_guard: bool,
    /// Off (a planted fault): every smooth edge takes its normals' whole lean, and a plank with rounded ends arches.
    pub lean_needs_turn: bool,
}

impl Default for Options {
    fn default() -> Self {
        Options { weld: Weld::BindSpace, tolerance: Tolerance::Model, fold_guard: true, lean_needs_turn: true }
    }
}

struct Face {
    shape: u32,
    group: u32,
    corner: [u32; 3],
    place: [u32; 3],
    pos: [D3; 3],
    nrm: [D3; 3],
    /// Each corner's tangent and binormal (NBT groups), in the same space as `nrm`; zero where its group has none.
    frame: [[D3; 2]; 3],
    weights: [Weights; 3],
    dm: [u32; 3],
    /// Unit facet normal oriented to agree with the corner normals (zero when degenerate).
    facet: D3,
    /// +1 when the winding's cross product agrees with the corner normals, -1 when it opposes them.
    side: f64,
    refinable: bool,
    tau: f64,
}

#[derive(Clone, Copy)]
enum Curve {
    Straight,
    /// The canonical (a to b) cubic's inner control points.
    Cubic(D3, D3),
}

struct Edge {
    a: u32,
    b: u32,
    /// (face, side k: the face's corner k to k + 1)
    faces: Vec<(u32, u8)>,
    class: EdgeClass,
    curve: Curve,
    level: u32,
    bow: f64,
    /// AEN normals at a and b (smooth edges).
    aen: Option<(D3, D3)>,
    /// The share of each end's lean its surface bears out (1: all of it).
    lean: [f64; 2],
    crease: bool,
    tau: f64,
}

fn key2(a: u32, b: u32) -> (u32, u32) {
    (a.min(b), a.max(b))
}

fn cubic(p0: D3, p1: D3, p2: D3, p3: D3, t: f64) -> D3 {
    let s = 1.0 - t;
    let w = [s * s * s, 3.0 * s * s * t, 3.0 * s * t * t, t * t * t];
    [
        w[0] * p0[0] + w[1] * p1[0] + w[2] * p2[0] + w[3] * p3[0],
        w[0] * p0[1] + w[1] * p1[1] + w[2] * p2[1] + w[3] * p3[1],
        w[0] * p0[2] + w[1] * p1[2] + w[2] * p2[2] + w[3] * p3[2],
    ]
}

/// The cubic's largest distance from its chord, over BOW_SAMPLES points.
fn bow_of(p0: D3, p1: D3, p2: D3, p3: D3) -> f64 {
    let e = sub(p3, p0);
    let l = length(e);
    if !(l > 0.0) {
        return 0.0;
    }
    let dir = mul(e, 1.0 / l);
    let mut most = 0.0f64;
    for k in 1..BOW_SAMPLES {
        let p = cubic(p0, p1, p2, p3, k as f64 / BOW_SAMPLES as f64);
        let r = sub(p, p0);
        let along = dot(r, dir);
        most = most.max(length(sub(r, mul(dir, along))));
    }
    most
}

/// The share of a lean (a sine toward the chord) that `turns`, the lean its faces' areas give, bears out.
fn lean_share(lean: f64, turns: f64) -> f64 {
    if lean == 0.0 { 1.0 } else { ((turns / lean - LEAN_NONE) / (LEAN_WHOLE - LEAN_NONE)).clamp(0.0, 1.0) }
}

fn level_of(bow: f64, tau: f64) -> u32 {
    let mut level = 0;
    let mut n2 = 1.0f64;
    while n2 * tau < bow && level < MOST_LEVELS {
        level += 1;
        n2 *= 4.0;
    }
    level
}

/// The PN mid-edge normal (Vlachos 2001 §3.2) for normals na, nb at a, b.
fn mid_normal(a: D3, b: D3, na: D3, nb: D3) -> D3 {
    let e = sub(b, a);
    let ee = dot(e, e);
    let v = if ee > 0.0 { 2.0 * dot(e, add(na, nb)) / ee } else { 0.0 };
    let m = normalized(sub(add(na, nb), mul(e, v)));
    if m == [0.0; 3] { normalized(add(na, nb)) } else { m }
}

fn quad_normal(n0: D3, nm: D3, n1: D3, t: f64) -> D3 {
    let s = 1.0 - t;
    normalized(add(add(mul(n0, s * s), mul(nm, 2.0 * s * t)), mul(n1, t * t)))
}

fn bits3(p: D3) -> [u32; 3] {
    [((p[0] as f32) + 0.0).to_bits(), ((p[1] as f32) + 0.0).to_bits(), ((p[2] as f32) + 0.0).to_bits()]
}

fn mix_colour(c: &[u32], w: &[f64]) -> u32 {
    let mut out = 0u32;
    for shift in (0..32).step_by(8) {
        let mut v = 0.0f64;
        for (k, &x) in c.iter().enumerate() {
            v += ((x >> shift) & 0xFF) as f64 * w[k];
        }
        out |= ((v + 0.5).floor().clamp(0.0, 255.0) as u32) << shift;
    }
    out
}

/// A group's corner attributes as the refiner mixes them.
struct CornerAttr {
    uv: Vec<[f32; 2]>,
    color0: u32,
    color1: u32,
}

fn corner_attr(a: &ArraysIr, g: &GroupIr, c: &Corner) -> CornerAttr {
    let attr = g.attributes;
    CornerAttr {
        uv: g.coordinates.iter().enumerate().map(|(k, &present)| if present { a.coord(k, c.coord_at(k)) } else { [0.0; 2] }).collect(),
        color0: if attr & ATTR_COLOR0 != 0 { a.colors[0].get(c.color[0] as usize).copied().unwrap_or(0) } else { 0 },
        color1: if attr & (ATTR_COLOR0 << 1) != 0 { a.colors[1].get(c.color[1] as usize).copied().unwrap_or(0) } else { 0 },
    }
}

/// The table each group of a shape resolves its corners' matrix numbers through (model_write::flatten's rule: an
/// entry of NONE keeps the previous group's).
pub fn group_tables(shape: &ShapeIr) -> Vec<Vec<u32>> {
    let mut table: Vec<u32> = Vec::new();
    let mut out = Vec::with_capacity(shape.groups.len());
    for group in &shape.groups {
        if table.len() < group.use_table.len() {
            table.resize(group.use_table.len(), NONE);
        }
        for (k, &entry) in group.use_table.iter().enumerate() {
            if entry != NONE {
                table[k] = entry;
            }
        }
        out.push(table.clone());
    }
    out
}

pub fn resolved_matrix(table: &[u32], attr: u64, c: &Corner) -> u32 {
    let local = if attr & ATTR_MATRIX != 0 { c.matrix as usize } else { 0 };
    *table.get(local).unwrap_or(&0)
}

/// The model's refinement (Options::default() for the cook).
pub fn refine_model(ir: &ModelIr) -> Result<ModelRefine> {
    refine_model_with(ir, Options::default())
}

pub fn refine_model_with(ir: &ModelIr, options: Options) -> Result<ModelRefine> {
    let a = &ir.arrays;
    let count = ir.shapes.iter().flat_map(|s| &s.groups).map(|g| g.indices.len() / 3).sum::<usize>();
    let _work = super::memory::borrow((count * (std::mem::size_of::<Face>() + 2 * std::mem::size_of::<Edge>() + 1600)) as u64);
    let binds = bind_space(ir);
    let mut out = ModelRefine {
        shapes: vec![None; ir.shapes.len()],
        draw_matrices: ir.draw_matrices.clone(),
        envelopes: ir.envelopes.clone(),
        inverse_binds: ir.inverse_binds.clone(),
        ..ModelRefine::default()
    };
    for j in 0..ir.joints.len() {
        if binds.from_inverse_bind[j] {
            let (w, k) = (&binds.world[j], &binds.walked[j]);
            let scale = (0..3).map(|r| (0..4).map(|c| w[r][c].abs()).fold(0.0, f64::max)).fold(1.0, f64::max);
            let apart = (0..3).map(|r| (0..4).map(|c| (w[r][c] - k[r][c]).abs()).fold(0.0, f64::max)).fold(0.0, f64::max);
            if apart > 1e-3 * scale {
                out.stats.bind_disagreements += 1;
            }
        }
    }
    // Corners to bind space; faces; places welded by value.
    let mut place_of: HashMap<[u32; 3], u32> = HashMap::new();
    let mut place_pos: Vec<D3> = Vec::new();
    // For CS-08: each place's bind positions as first welded.
    let mut place_bind: Vec<D3> = Vec::new();
    let mut faces: Vec<Face> = Vec::with_capacity(count);
    let mut shape_faces: Vec<Vec<u32>> = vec![Vec::new(); ir.shapes.len()];
    out.triangle_places = vec![Vec::new(); ir.shapes.len()];
    let normals_present = !a.normals.is_empty() || !a.nbt.is_empty();
    for (si, shape) in ir.shapes.iter().enumerate() {
        let tables = group_tables(shape);
        for (gi, group) in shape.groups.iter().enumerate() {
            let attr = group.attributes;
            // A group with an NBT is refined as one with normals alone: its tangent and binormal follow its new points
            // (AddedVertex::frame). Pipes, planets and the bumped ground of Good Egg and Beach Bowl were left flat.
            let can_refine_group = normals_present && attr & ATTR_NORMAL != 0;
            for tri in group.indices.chunks_exact(3) {
                let mut f = Face {
                    shape: si as u32,
                    group: gi as u32,
                    corner: [tri[0], tri[1], tri[2]],
                    place: [0; 3],
                    pos: [[0.0; 3]; 3],
                    nrm: [[0.0; 3]; 3],
                    frame: [[[0.0; 3]; 2]; 3],
                    weights: [Vec::new(), Vec::new(), Vec::new()],
                    dm: [0; 3],
                    facet: [0.0; 3],
                    side: 1.0,
                    refinable: can_refine_group,
                    tau: 0.0,
                };
                for k in 0..3 {
                    let Some(c) = group.corners.get(tri[k] as usize) else { bail!("a triangle names corner {} of {}", tri[k], group.corners.len()) };
                    let raw = widen(a.positions.get(c.position as usize).copied().unwrap_or([0.0; 3]));
                    let full = super::model_write::corner_normal(a, attr, c);
                    let n = widen(full[0]);
                    let raw_frame = if attr & ATTR_NBT != 0 { [widen(full[1]), widen(full[2])] } else { [[0.0; 3]; 2] };
                    let dm = resolved_matrix(&tables[gi], attr, c);
                    f.dm[k] = dm;
                    let (p, nb, w) = match ir.draw_matrices.get(dm as usize) {
                        Some(&(0, j)) if (j as usize) < binds.world.len() => {
                            f.frame[k] = raw_frame.map(|v| apply_direction(&binds.world[j as usize], v));
                            (apply(&binds.world[j as usize], raw), apply_normal(&binds.inverse[j as usize], n), vec![(j, 1.0)])
                        }
                        Some(&(0, _)) => {
                            f.refinable = false;
                            (raw, normalized(n), Vec::new())
                        }
                        Some(_) => match draw_matrix_weights(&ir.draw_matrices, &ir.envelopes, dm) {
                            Some(w) if w.iter().all(|x| (x.0 as usize) < binds.world.len()) => (raw, normalized(n), w),
                            _ => {
                                f.refinable = false;
                                (raw, normalized(n), Vec::new())
                            }
                        },
                        None if ir.draw_matrices.is_empty() && ir.joints.len() <= 1 => {
                            // A model without draw matrices (a glTF scene's plain mesh): model space is bind space.
                            (raw, normalized(n), vec![(0, 1.0)])
                        }
                        None => {
                            f.refinable = false;
                            (raw, normalized(n), Vec::new())
                        }
                    };
                    let key = match options.weld {
                        Weld::BindSpace => bits3(p),
                        Weld::RawPositions => bits3(raw),
                    };
                    let next = place_pos.len() as u32;
                    let id = *place_of.entry(key).or_insert(next);
                    if id == next {
                        place_pos.push(match options.weld {
                            Weld::BindSpace => p,
                            Weld::RawPositions => raw,
                        });
                        place_bind.push(p);
                    } else if length(sub(place_bind[id as usize], p)) > 1e-4 * (1.0 + length(p)) {
                        // A weld of two points that are apart in bind space (only a raw-position weld makes one).
                        out.stats.cs08 += 1;
                    }
                    f.place[k] = id;
                    f.pos[k] = p;
                    f.nrm[k] = nb;
                    if !matches!(ir.draw_matrices.get(dm as usize), Some(&(0, j)) if (j as usize) < binds.world.len()) {
                        f.frame[k] = raw_frame.map(normalized);  // in the space its normal stays in
                    }
                    f.weights[k] = w;
                    if nb == [0.0; 3] {
                        f.refinable = false;
                    }
                }
                out.triangle_places[si].push(f.place);
                let cr = cross(sub(f.pos[1], f.pos[0]), sub(f.pos[2], f.pos[0]));
                let nsum = add(add(f.nrm[0], f.nrm[1]), f.nrm[2]);
                f.side = if dot(cr, nsum) < 0.0 { -1.0 } else { 1.0 };
                f.facet = normalized(mul(cr, f.side));
                if f.facet == [0.0; 3] || f.place[0] == f.place[1] || f.place[1] == f.place[2] || f.place[2] == f.place[0] {
                    f.refinable = false;
                }
                shape_faces[si].push(faces.len() as u32);
                faces.push(f);
            }
        }
    }
    out.stats.plain_triangles = faces.len() as u64;
    out.stats.places = place_pos.len() as u64;
    if faces.is_empty() {
        return Ok(out);
    }
    // One tolerance for the model (or, planted, for each group).
    let (mut low, mut high) = ([f64::MAX; 3], [f64::MIN; 3]);
    for p in &place_pos {
        for k in 0..3 {
            low[k] = low[k].min(p[k]);
            high[k] = high[k].max(p[k]);
        }
    }
    let extent = (0..3).map(|k| high[k] - low[k]).fold(0.0, f64::max);
    out.tau = TAU_FLOOR.max(TAU_OF_EXTENT * extent);
    match options.tolerance {
        Tolerance::Model => {
            for f in faces.iter_mut() {
                let side = (0..3).map(|k| length(sub(f.pos[k], f.pos[(k + 1) % 3]))).fold(0.0, f64::max);
                let falls = ir.falls.get(f.shape as usize) == Some(&true);
                f.tau = if falls { out.tau.min(TAU_FLOOR.max(TAU_OF_FALL * side)) } else { out.tau };
            }
        }
        Tolerance::PerGroup => {
            let mut group_extent: HashMap<(u32, u32), ([f64; 3], [f64; 3])> = HashMap::new();
            for f in &faces {
                let e = group_extent.entry((f.shape, f.group)).or_insert(([f64::MAX; 3], [f64::MIN; 3]));
                for p in &f.pos {
                    for k in 0..3 {
                        e.0[k] = e.0[k].min(p[k]);
                        e.1[k] = e.1[k].max(p[k]);
                    }
                }
            }
            for f in faces.iter_mut() {
                let (l, h) = group_extent[&(f.shape, f.group)];
                f.tau = TAU_FLOOR.max(TAU_OF_EXTENT * (0..3).map(|k| h[k] - l[k]).fold(0.0, f64::max));
            }
        }
    }
    // Edges, in the order faces first name them.
    let mut edge_of: HashMap<(u32, u32), u32> = HashMap::new();
    // A closed surface has three sides for every two triangles.
    let mut edges: Vec<Edge> = Vec::with_capacity(count + count / 2 + 16);
    for (fi, f) in faces.iter().enumerate() {
        for k in 0..3 {
            let (p, q) = (f.place[k], f.place[(k + 1) % 3]);
            let key = key2(p, q);
            let next = edges.len() as u32;
            let e = *edge_of.entry(key).or_insert(next);
            if e == next {
                edges.push(Edge { a: key.0, b: key.1, faces: Vec::new(), class: EdgeClass::Locked, curve: Curve::Straight, level: 0, bow: 0.0, aen: None, lean: [1.0; 2], crease: false, tau: f.tau });
            }
            edges[e as usize].faces.push((fi as u32, k as u8));
            edges[e as usize].tau = edges[e as usize].tau.min(f.tau);
        }
    }
    if options.tolerance == Tolerance::PerGroup {
        // The planted fault: a curve wherever any group's tolerance could want one; each face then sets its own sides'
        // levels by its own group's tolerance (side_level), as curves.rs did.
        for e in edges.iter_mut() {
            e.tau = TAU_FLOOR;
        }
    }
    out.stats.edges = edges.len() as u64;
    // The source's own T-junctions (a place on another edge's span, both on the open boundary): those edges stay
    // straight, or the place would be left behind as the edge bends (a crack).
    let junction_locked = junction_edges(&place_pos, &edges.iter().map(|e| (e.a, e.b, e.faces.len())).collect::<Vec<_>>(), extent);
    out.stats.junction_edges = junction_locked.iter().filter(|&&x| x).count() as u64;
    // A face's normal at a place.
    let normal_at = |f: &Face, place: u32| -> D3 { f.nrm[f.place.iter().position(|&x| x == place).unwrap()] };
    let agree = cos_deg(2.0);
    let normal_to_face = cos_deg(35.0);
    let face_to_face = cos_deg(62.0);
    for (ei, e) in edges.iter_mut().enumerate() {
        if e.a == e.b {
            e.class = EdgeClass::Degenerate;
            continue;
        }
        if e.faces.iter().any(|&(f, _)| !faces[f as usize].refinable) {
            e.class = EdgeClass::Locked;
            continue;
        }
        if junction_locked[ei] {
            e.class = EdgeClass::Junction;
            continue;
        }
        let distinct: Vec<u32> = {
            let mut v: Vec<u32> = e.faces.iter().map(|x| x.0).collect();
            v.dedup();
            v
        };
        e.class = match distinct.len() {
            1 => EdgeClass::Boundary,
            2 => {
                let (f1, f2) = (&faces[distinct[0] as usize], &faces[distinct[1] as usize]);
                let (a1, a2, b1, b2) = (normal_at(f1, e.a), normal_at(f2, e.a), normal_at(f1, e.b), normal_at(f2, e.b));
                if dot(a1, a2) >= agree && dot(b1, b2) >= agree {
                    let (na, nb) = (normalized(add(a1, a2)), normalized(add(b1, b2)));
                    let plausible = dot(f1.facet, f2.facet) >= face_to_face
                        && [f1.facet, f2.facet].iter().all(|&fc| dot(na, fc) >= normal_to_face && dot(nb, fc) >= normal_to_face);
                    if plausible {
                        e.aen = Some((na, nb));
                        EdgeClass::Smooth
                    } else {
                        EdgeClass::SmoothRejected
                    }
                } else {
                    EdgeClass::Feature
                }
            }
            _ => EdgeClass::NonManifold,
        };
    }
    // Crease ends: a place with exactly two feature edges (boundary, feature, non-manifold, locked) whose crease turns
    // gently and evenly and is backed by a smoothed normal of a face there.
    let mut feature_ends: Vec<Vec<u32>> = vec![Vec::new(); place_pos.len()];
    for (ei, e) in edges.iter().enumerate() {
        if matches!(e.class, EdgeClass::Boundary | EdgeClass::Feature | EdgeClass::NonManifold | EdgeClass::Locked | EdgeClass::Junction) {
            feature_ends[e.a as usize].push(ei as u32);
            feature_ends[e.b as usize].push(ei as u32);
        }
    }
    let mut faces_at: Vec<Vec<u32>> = vec![Vec::new(); place_pos.len()];
    for (fi, f) in faces.iter().enumerate() {
        for &p in &f.place {
            if faces_at[p as usize].last() != Some(&(fi as u32)) {
                faces_at[p as usize].push(fi as u32);
            }
        }
    }
    let straight = cos_deg(0.5);
    let turn = cos_deg(62.0);
    let smoothed = cos_deg(2.0);
    let backed_cos = cos_deg(10.0);
    // tangent[place] = Some((neighbour 0, tangent toward it), (neighbour 1, tangent toward it))
    let mut crease_tangent: Vec<Option<[(u32, D3); 2]>> = vec![None; place_pos.len()];
    for q in 0..place_pos.len() {
        let ends = &feature_ends[q];
        if ends.len() != 2 {
            continue;
        }
        let other = |ei: u32| -> u32 {
            let e = &edges[ei as usize];
            if e.a == q as u32 { e.b } else { e.a }
        };
        let (n0, n1) = (other(ends[0]), other(ends[1]));
        if n0 == n1 {
            continue;
        }
        let (pa, pq, pb) = (place_pos[n0 as usize], place_pos[q], place_pos[n1 as usize]);
        let (u, v) = (sub(pq, pa), sub(pb, pq));
        let (lu, lv) = (length(u), length(v));
        if !(lu > 0.0 && lv > 0.0) {
            continue;
        }
        let c = dot(u, v) / (lu * lv);
        if !(c <= straight && c >= turn && lu.max(lv) <= 2.5 * lu.min(lv)) {
            continue;
        }
        let (ea, eb) = (sub(pa, pq), sub(pb, pq));
        let w = cross(ea, eb);
        let ww = dot(w, w);
        if !(ww > 0.0) {
            continue;
        }
        // The circle through pa, pq, pb: its centre from pq, its plane's normal.
        let centre = mul(add(mul(cross(w, ea), dot(eb, eb)), mul(cross(eb, w), dot(ea, ea))), 0.5 / ww);
        let radial = normalized(centre);
        let plane = normalized(w);
        // Backed: a face at q whose corner normal is smoothed (off its facet by more than 2 degrees) lies, in the crease's
        // plane, along the circle's radius.
        let backed = faces_at[q].iter().any(|&fi| {
            let f = &faces[fi as usize];
            let n = normal_at(f, q as u32);
            if dot(n, f.facet) > smoothed {
                return false;
            }
            let in_plane = sub(n, mul(plane, dot(n, plane)));
            let l = length(in_plane);
            l >= 0.5 && dot(in_plane, radial).abs() >= backed_cos * l
        });
        if !backed {
            continue;
        }
        // The tangent at pq, perpendicular to the radius in the plane, pointing toward each neighbour.
        let t = normalized(cross(plane, radial));
        let toward = |p: D3| if dot(t, sub(p, pq)) >= 0.0 { t } else { mul(t, -1.0) };
        crease_tangent[q] = Some([(n0, toward(pa)), (n1, toward(pb))]);
    }
    // How much of each smooth edge's lean its surface bears out.
    if options.lean_needs_turn {
        for e in edges.iter_mut().filter(|e| e.class == EdgeClass::Smooth) {
            let (na, nb) = e.aen.unwrap();
            let chord = normalized(sub(place_pos[e.b as usize], place_pos[e.a as usize]));
            let ends = [(e.a, na, mul(chord, -1.0)), (e.b, nb, chord)];  // each end's way out of the edge
            let lean = ends.map(|(_, n, out)| dot(n, out));
            let turns = ends.map(|(q, n, out)| {
                let mut sum = [0.0; 3];
                for f in faces_at[q as usize].iter().map(|&fi| &faces[fi as usize]) {
                    if dot(normal_at(f, q), n) >= agree {
                        sum = add(sum, mul(f.facet, length(cross(sub(f.pos[1], f.pos[0]), sub(f.pos[2], f.pos[0])))));
                    }
                }
                dot(normalized(sum), out)
            });
            let own = [0, 1].map(|k| lean_share(lean[k], turns[k]));
            e.lean = [0, 1].map(|k| {
                let on_crease = !feature_ends[ends[k].0 as usize].is_empty();
                if on_crease { own[k].max(lean_share(lean[k], lean[1 - k] * own[1 - k])) } else { own[k] }
            });
        }
    }
    // Each edge's curve, bow and level.
    for e in edges.iter_mut() {
        let (pa, pb) = (place_pos[e.a as usize], place_pos[e.b as usize]);
        let chord = sub(pb, pa);
        let l = length(chord);
        let control = match e.class {
            EdgeClass::Smooth => {
                let (na, nb) = e.aen.unwrap();
                let wab = dot(chord, na) * e.lean[0];
                let wba = dot(mul(chord, -1.0), nb) * e.lean[1];
                Some((mul(sub(add(mul(pa, 2.0), pb), mul(na, wab)), 1.0 / 3.0), mul(sub(add(mul(pb, 2.0), pa), mul(nb, wba)), 1.0 / 3.0)))
            }
            EdgeClass::Boundary | EdgeClass::Feature | EdgeClass::NonManifold => {
                let end = |at: u32, far: u32, p: D3, q: D3| -> Option<D3> {
                    let t = crease_tangent[at as usize]?;
                    let tangent = t.iter().find(|x| x.0 == far)?.1;
                    // A cubic arc: control distance (4/3) tan(alpha / 2) R, R = L / (2 sin alpha), alpha the tangent's
                    // angle from the chord.
                    let chord = sub(q, p);
                    let cosine = (dot(tangent, chord) / l).clamp(-1.0, 1.0);
                    let alpha = cosine.acos();
                    let k = if alpha < 1e-6 { l / 3.0 } else { (4.0 / 3.0) * (alpha * 0.5).tan() * l / (2.0 * alpha.sin()) };
                    Some(add(p, mul(tangent, k)))
                };
                let (ca, cb) = (end(e.a, e.b, pa, pb), end(e.b, e.a, pb, pa));
                if ca.is_none() && cb.is_none() {
                    None
                } else {
                    e.crease = true;
                    Some((ca.unwrap_or(add(pa, mul(chord, 1.0 / 3.0))), cb.unwrap_or(add(pb, mul(chord, -1.0 / 3.0)))))
                }
            }
            _ => None,
        };
        if let Some((p1, p2)) = control {
            let bow = bow_of(pa, p1, p2, pb);
            if bow > e.tau && l > 0.0 {
                e.curve = Curve::Cubic(p1, p2);
                e.bow = bow;
                e.level = level_of(bow, e.tau);
                if e.level == MOST_LEVELS && bow / 4f64.powi(MOST_LEVELS as i32) > e.tau {
                    out.stats.capped_edges += 1;
                }
            } else {
                e.crease = false;
            }
        }
        if e.class == EdgeClass::Smooth && e.level > 0 {
            if let Some((na, nb)) = e.aen {
                if na == [0.0; 3] || nb == [0.0; 3] {
                    out.stats.cs05 += 1;
                }
            }
        }
    }
    // A face's patch: corners, the six edge control points (face order), the centre.
    let face_edges: Vec<[u32; 3]> = faces.iter().map(|f| [0, 1, 2].map(|k| edge_of[&key2(f.place[k], f.place[(k + 1) % 3])])).collect();
    // The level face fi takes on its side k: the edge's own (one decision for every face), or under the planted
    // per-group tolerance the face's own group's.
    let side_level = |fi: usize, k: usize, edges: &[Edge]| -> u32 {
        let e = &edges[face_edges[fi][k] as usize];
        match (e.curve, options.tolerance) {
            (Curve::Straight, _) => 0,
            (_, Tolerance::Model) => e.level,
            (_, Tolerance::PerGroup) => {
                let tau = faces[fi].tau;
                if e.bow > tau { level_of(e.bow, tau) } else { 0 }
            }
        }
    };
    let patch_of = |fi: usize, edges: &[Edge]| -> Patch {
        let f = &faces[fi];
        let mut ctrl = [[0.0; 3]; 6];
        let mut mids = [[0.0; 3]; 3];
        for k in 0..3 {
            let e = &edges[face_edges[fi][k] as usize];
            let (p, q) = (f.pos[k], f.pos[(k + 1) % 3]);
            let forward = f.place[k] == e.a;
            let (c1, c2) = match e.curve {
                Curve::Cubic(x, y) if side_level(fi, k, edges) > 0 => {
                    if forward { (x, y) } else { (y, x) }
                }
                _ => (add(p, mul(sub(q, p), 1.0 / 3.0)), add(p, mul(sub(q, p), 2.0 / 3.0))),
            };
            ctrl[2 * k] = c1;
            ctrl[2 * k + 1] = c2;
            mids[k] = match (e.class, e.aen) {
                (EdgeClass::Smooth, Some((na, nb))) => {
                    let (np, nq) = if forward { (na, nb) } else { (nb, na) };
                    mid_normal(p, q, np, nq)
                }
                _ => mid_normal(p, q, f.nrm[k], f.nrm[(k + 1) % 3]),
            };
        }
        let e_avg = mul(ctrl.iter().fold([0.0; 3], |s, &c| add(s, c)), 1.0 / 6.0);
        let v_avg = mul(add(add(f.pos[0], f.pos[1]), f.pos[2]), 1.0 / 3.0);
        let centre = add(e_avg, mul(sub(e_avg, v_avg), 0.5));
        Patch { p: f.pos, ctrl, centre, n: f.nrm, mids, side: f.side }
    };
    let face_level = |fi: usize, edges: &[Edge]| -> u32 { (0..3).map(|k| 1u32 << side_level(fi, k, edges)).max().unwrap() };
    // The fold guard.
    if options.fold_guard {
        let mut work: Vec<u32> = (0..faces.len() as u32).filter(|&f| faces[f as usize].refinable && face_level(f as usize, &edges) > 1).collect();
        let mut queued = vec![false; faces.len()];
        for &f in &work {
            queued[f as usize] = true;
        }
        let mut cursor = 0;
        while cursor < work.len() {
            let fi = work[cursor] as usize;
            cursor += 1;
            queued[fi] = false;
            let n = face_level(fi, &edges);
            if n <= 1 {
                continue;
            }
            let patch = patch_of(fi, &edges);
            if !patch.folds(n) {
                continue;
            }
            out.stats.folded_faces += 1;
            for k in 0..3 {
                let ei = face_edges[fi][k] as usize;
                if side_level(fi, k, &edges) > 0 {
                    edges[ei].level = 0;
                    edges[ei].curve = Curve::Straight;
                    edges[ei].crease = false;
                    out.stats.demoted_edges += 1;
                    for &(of, _) in &edges[ei].faces {
                        if of as usize != fi && !queued[of as usize] && face_level(of as usize, &edges) > 1 {
                            queued[of as usize] = true;
                            work.push(of);
                        }
                    }
                }
            }
        }
    }
    // Census counts.
    let mut by_class: HashMap<EdgeClass, u64> = HashMap::new();
    for e in &edges {
        *by_class.entry(e.class).or_insert(0) += 1;
        out.stats.leans_cut += u64::from(e.lean != [1.0; 2]);
        if e.level > 0 {
            if e.crease {
                out.stats.bent_crease += 1;
            } else {
                out.stats.bent_smooth += 1;
            }
            out.stats.most_bow = out.stats.most_bow.max(e.bow);
        }
    }
    let mut classes: Vec<(EdgeClass, u64)> = by_class.into_iter().collect();
    classes.sort();
    out.stats.by_class = classes;
    if (0..faces.len()).all(|fi| face_level(fi, &edges) <= 1) {
        out.stats.refined_triangles = out.stats.plain_triangles;
        return Ok(out);
    }
    // Edge points, once per edge (and level: one level an edge but under the planted per-group tolerance), keyed
    // (edge, level), each run of points k = 1 .. 2^level - 1: (bind position, normal where the edge is smooth).
    let mut points: Vec<(D3, Option<D3>)> = Vec::new();
    let mut first_point: HashMap<(u32, u32), u32> = HashMap::new();
    for fi in 0..faces.len() {
        for k in 0..3 {
            let level = side_level(fi, k, &edges);
            let ei = face_edges[fi][k];
            if level == 0 || first_point.contains_key(&(ei, level)) {
                continue;
            }
            first_point.insert((ei, level), points.len() as u32);
            let e = &edges[ei as usize];
            let n = 1u32 << level;
            let (pa, pb) = (place_pos[e.a as usize], place_pos[e.b as usize]);
            let Curve::Cubic(p1, p2) = e.curve else { unreachable!() };
            let mid = e.aen.map(|(na, nb)| (na, mid_normal(pa, pb, na, nb), nb));
            for j in 1..n {
                let t = j as f64 / n as f64;
                let normal = if e.class == EdgeClass::Smooth { mid.map(|(na, nm, nb)| quad_normal(na, nm, nb, t)) } else { None };
                points.push((cubic(pa, p1, p2, pb, t), normal));
            }
        }
    }
    // What each emitted edge point was, model-wide: (position bits, normal bits, matrix) for the bit-identity assertion.
    let mut emitted: HashMap<u32, ([u32; 3], Option<[u32; 3]>, u32)> = HashMap::new();
    let mut envelope_of: HashMap<Vec<(u32, u32)>, u32> = HashMap::new();
    for (i, e) in out.envelopes.iter().enumerate() {
        envelope_of.entry(e.iter().map(|&(j, w)| (j, w.to_bits())).collect()).or_insert(i as u32);
    }
    let mut dm_of: HashMap<(u8, u32), u32> = HashMap::new();
    for (i, &d) in out.draw_matrices.iter().enumerate() {
        dm_of.entry(d).or_insert(i as u32);
    }
    let mut refined_triangles = 0u64;
    // CS-01: for every edge, each holding face's emitted segments, compared.
    let mut segments: HashMap<u32, Vec<Vec<(u64, u64)>>> = HashMap::new();
    for (si, shape) in ir.shapes.iter().enumerate() {
        let any = shape_faces[si].iter().any(|&f| face_level(f as usize, &edges) > 1);
        if !any {
            refined_triangles += shape_faces[si].len() as u64;
            continue;
        }
        let mut s = ShapeRefine::default();
        let mut added_of: HashMap<Vec<u32>, u32> = HashMap::new();
        let attrs: Vec<Vec<CornerAttr>> = shape.groups.iter().map(|g| g.corners.iter().map(|c| corner_attr(a, g, c)).collect()).collect();
        for &fi in &shape_faces[si] {
            let fi = fi as usize;
            let f = &faces[fi];
            let n_face = face_level(fi, &edges);
            let corner_ref = |k: usize| RefIndex::Corner { group: f.group, corner: f.corner[k] };
            if n_face <= 1 {
                s.indices.extend_from_slice(&[corner_ref(0), corner_ref(1), corner_ref(2)]);
                refined_triangles += 1;
                for k in 0..3 {
                    let ei = face_edges[fi][k];
                    segments.entry(ei).or_default().push(vec![seg_key(Pt::Place(f.place[k]), Pt::Place(f.place[(k + 1) % 3]))]);
                }
                continue;
            }
            for k in 0..3 {
                s.bow = s.bow.max(edges[face_edges[fi][k] as usize].bow as f32);
            }
            let patch = patch_of(fi, &edges);
            let ca = &attrs[f.group as usize];
            let cattr = [&ca[f.corner[0] as usize], &ca[f.corner[1] as usize], &ca[f.corner[2] as usize]];
            // The vertex for a point of the face's pattern at barycentric w (integers over n_face).
            let mut vertex = |w: [u32; 3], s: &mut ShapeRefine, out: &mut ModelRefine, emitted: &mut HashMap<u32, ([u32; 3], Option<[u32; 3]>, u32)>| -> Result<(RefIndex, Pt)> {
                let nf = n_face as f64;
                // A corner.
                for k in 0..3 {
                    if w[k] == n_face {
                        return Ok((corner_ref(k), Pt::Place(f.place[k])));
                    }
                }
                let bary = [w[0] as f64 / nf, w[1] as f64 / nf, w[2] as f64 / nf];
                // On an edge: corner k to k + 1 where the third weight is zero.
                let on_edge = (0..3).find(|&k| w[(k + 2) % 3] == 0);
                let (pos, normal, weights, dms, point): (D3, D3, Weights, Vec<u32>, Pt);
                let uvw: [f64; 3];
                if let Some(k) = on_edge {
                    let ei = face_edges[fi][k] as usize;
                    let e = &edges[ei];
                    let level = side_level(fi, k, &edges);
                    let n_edge = 1u32 << level;
                    // The parameter along the face's side from corner k, in the edge's own steps.
                    let along = w[(k + 1) % 3] as u64 * n_edge as u64;
                    if along % n_face as u64 != 0 {
                        bail!("a pattern point between an edge's own points");
                    }
                    let j = (along / n_face as u64) as u32;
                    let forward = f.place[k] == e.a;
                    let kc = if forward { j } else { n_edge - j };
                    let id = first_point[&(ei as u32, level)] + kc - 1;
                    let (p, edge_normal) = points[id as usize];
                    pos = p;
                    let t = kc as f64 / n_edge as f64;
                    // The edge's canonical face decides its points' weights and matrix: the same for every face.
                    let (cf, _) = e.faces[0];
                    let canon = &faces[cf as usize];
                    let ia = canon.place.iter().position(|&x| x == e.a).unwrap();
                    let ib = canon.place.iter().position(|&x| x == e.b).unwrap();
                    weights = blend(&[(&canon.weights[ia], 1.0 - t), (&canon.weights[ib], t)]);
                    dms = if t == 0.0 { vec![canon.dm[ia]] } else if t == 1.0 { vec![canon.dm[ib]] } else { vec![canon.dm[ia], canon.dm[ib]] };
                    normal = edge_normal.unwrap_or_else(|| patch.normal_at(bary));
                    point = Pt::Edge(id);
                    // Attributes along the edge in canonical order: from a to b.
                    let (fa, fb) = if forward { (k, (k + 1) % 3) } else { ((k + 1) % 3, k) };
                    let mut u = [0.0; 3];
                    u[fa] = 1.0 - t;
                    u[fb] = t;
                    uvw = u;
                } else {
                    pos = patch.position(bary);
                    normal = patch.normal_at(bary);
                    weights = blend(&[(&f.weights[0], bary[0]), (&f.weights[1], bary[1]), (&f.weights[2], bary[2])]);
                    dms = f.dm.to_vec();
                    point = Pt::Inner(fi as u32, w[1], w[2]);
                    uvw = bary;
                }
                let mixed = [0, 1].map(|s: usize| (0..3).fold([0.0; 3], |sum, k| add(sum, mul(f.frame[k][s], uvw[k]))));
                let (position, normal_out, frame, matrix) = place_vertex(pos, normal, mixed, &weights, &dms, &binds, ir, out, &mut envelope_of, &mut dm_of)?;
                if let Pt::Edge(id) = point {
                    let geometry = (bits3(widen(position)), on_edge.and_then(|k| (edges[face_edges[fi][k] as usize].class == EdgeClass::Smooth).then(|| bits3(widen(normal_out)))), matrix);
                    match emitted.get(&id) {
                        Some(g) if *g != geometry => bail!("an edge point emitted twice with different geometry (point {id}): the surface would crack"),
                        Some(_) => out.stats.attribute_splits += 1,
                        None => {
                            emitted.insert(id, geometry);
                        }
                    }
                }
                let uv: Vec<[f32; 2]> = (0..cattr[0].uv.len())
                    .map(|c| {
                        let mut v = [0.0f64; 2];
                        for k in 0..3 {
                            let x = cattr[k].uv.get(c).copied().unwrap_or([0.0; 2]);
                            v[0] += x[0] as f64 * uvw[k];
                            v[1] += x[1] as f64 * uvw[k];
                        }
                        [v[0] as f32, v[1] as f32]
                    })
                    .collect();
                let color0 = mix_colour(&[cattr[0].color0, cattr[1].color0, cattr[2].color0], &uvw);
                let color1 = mix_colour(&[cattr[0].color1, cattr[1].color1, cattr[2].color1], &uvw);
                let added = AddedVertex { position, normal: normal_out, frame, uv, color0, color1, matrix };
                let mut key: Vec<u32> = Vec::with_capacity(15 + added.uv.len() * 2);
                key.extend(added.position.iter().map(|v| v.to_bits()));
                key.extend(added.normal.iter().map(|v| v.to_bits()));
                key.extend(added.frame.iter().flatten().map(|v| v.to_bits()));
                for t in &added.uv {
                    key.push(t[0].to_bits());
                    key.push(t[1].to_bits());
                }
                key.extend_from_slice(&[added.color0, added.color1, added.matrix]);
                let next = s.added.len() as u32;
                let id = *added_of.entry(key).or_insert(next);
                if id == next {
                    s.added.push(added);
                }
                Ok((RefIndex::Added(id), point))
            };
            let n_side = [0, 1, 2].map(|k| 1u32 << side_level(fi, k, &edges));
            let tris = face_pattern(n_face, n_side);
            let mut cache: HashMap<[u32; 3], (RefIndex, Pt)> = HashMap::new();
            let mut side_segments: [Vec<(u64, u64)>; 3] = [Vec::new(), Vec::new(), Vec::new()];
            for tri in &tris {
                let mut r = [RefIndex::Added(0); 3];
                let mut pts = [Pt::Place(0); 3];
                for (v, w) in tri.iter().enumerate() {
                    let got = match cache.get(w) {
                        Some(&x) => x,
                        None => {
                            let x = vertex(*w, &mut s, &mut out, &mut emitted)?;
                            cache.insert(*w, x);
                            x
                        }
                    };
                    r[v] = got.0;
                    pts[v] = got.1;
                }
                s.indices.extend_from_slice(&r);
                refined_triangles += 1;
                // Segments on the face's sides (both ends on side k: the third weight zero).
                for v in 0..3 {
                    let (w0, w1) = (tri[v], tri[(v + 1) % 3]);
                    for k in 0..3 {
                        if w0[(k + 2) % 3] == 0 && w1[(k + 2) % 3] == 0 {
                            side_segments[k].push(seg_key(pts[v], pts[(v + 1) % 3]));
                        }
                    }
                }
            }
            for k in 0..3 {
                segments.entry(face_edges[fi][k]).or_default().push(std::mem::take(&mut side_segments[k]));
            }
        }
        out.shapes[si] = Some(s);
    }
    out.stats.refined_triangles = refined_triangles;
    for (_, sides) in segments.iter_mut() {
        for s in sides.iter_mut() {
            s.sort_unstable();
        }
        if sides.windows(2).any(|w| w[0] != w[1]) {
            out.stats.cs01 += 1;
        }
    }
    out.stats.new_envelopes = (out.envelopes.len() - ir.envelopes.len()) as u64;
    Ok(out)
}

/// The edges of a source T-junction: an open-boundary edge (one face) whose span holds a place that ends other
/// open-boundary edges (within 1e-5 of the edge's length plus 1e-7 of the model's extent of its line, strictly inside
/// its ends), and those places' own open-boundary edges. `edges`: (a, b, faces holding it).
fn junction_edges(places: &[D3], edges: &[(u32, u32, usize)], extent: f64) -> Vec<bool> {
    let mut locked = vec![false; edges.len()];
    let boundary: Vec<usize> = (0..edges.len()).filter(|&e| edges[e].2 == 1 && edges[e].0 != edges[e].1).collect();
    if boundary.len() < 3 {
        return locked;
    }
    // The places that end an open-boundary edge, and their open-boundary edges.
    let mut ends: HashMap<u32, Vec<usize>> = HashMap::new();
    for &e in &boundary {
        ends.entry(edges[e].0).or_default().push(e);
        ends.entry(edges[e].1).or_default().push(e);
    }
    let mut candidates: Vec<u32> = ends.keys().copied().collect();
    candidates.sort_unstable();
    // A grid over the candidates, cells the median boundary edge's length.
    let mut lengths: Vec<f64> = boundary.iter().map(|&e| length(sub(places[edges[e].1 as usize], places[edges[e].0 as usize]))).collect();
    lengths.sort_by(|a, b| a.partial_cmp(b).unwrap_or(std::cmp::Ordering::Equal));
    let cell = lengths[lengths.len() / 2].max(extent * 1e-6).max(1e-9);
    let at = |p: D3| -> [i64; 3] { [(p[0] / cell).floor() as i64, (p[1] / cell).floor() as i64, (p[2] / cell).floor() as i64] };
    let mut grid: HashMap<[i64; 3], Vec<u32>> = HashMap::new();
    for &q in &candidates {
        grid.entry(at(places[q as usize])).or_default().push(q);
    }
    for &e in &boundary {
        let (a, b) = (edges[e].0, edges[e].1);
        let (pa, pb) = (places[a as usize], places[b as usize]);
        let d = sub(pb, pa);
        let ll = dot(d, d);
        if !(ll > 0.0) {
            continue;
        }
        let eps = 1e-5 * ll.sqrt() + 1e-7 * extent;
        let (lo, hi) = (at([pa[0].min(pb[0]) - eps, pa[1].min(pb[1]) - eps, pa[2].min(pb[2]) - eps]), at([pa[0].max(pb[0]) + eps, pa[1].max(pb[1]) + eps, pa[2].max(pb[2]) + eps]));
        let cells = ((hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1)) as usize;
        let test = |q: u32, locked: &mut Vec<bool>| {
            if q == a || q == b {
                return;
            }
            let r = sub(places[q as usize], pa);
            let t = dot(r, d) / ll;
            if !(t > 0.0 && t < 1.0) {
                return;
            }
            if length(sub(r, mul(d, t))) <= eps {
                locked[e] = true;
                for &o in &ends[&q] {
                    locked[o] = true;
                }
            }
        };
        if cells <= 4 * candidates.len().max(64) {
            for x in lo[0]..=hi[0] {
                for y in lo[1]..=hi[1] {
                    for z in lo[2]..=hi[2] {
                        if let Some(list) = grid.get(&[x, y, z]) {
                            for &q in list {
                                test(q, &mut locked);
                            }
                        }
                    }
                }
            }
        } else {
            for &q in &candidates {
                test(q, &mut locked);
            }
        }
    }
    locked
}

/// G-05 on a refinement, geometrically and independent of how it was made: every triangle, plain and refined, in bind
/// space, its vertices welded by position. A triangle soup's open boundary is its oriented edges that do not cancel
/// (each unordered edge's count one way less its count the other). A refinement is watertight when its open boundary is
/// exactly the plain one subdivided: each plain open edge A to B (with its multiplicity) walks from A to B along refined
/// open segments through points no plain triangle has, and no refined open segment is left over. A crack or T-junction
/// between two faces always leaves open segments where the plain surface has none, so it is counted. Returns (refined
/// open segments no plain open edge explains, plain open edges whose chain is missing).
pub fn watertight_violations(ir: &ModelIr, r: &ModelRefine) -> (u64, u64) {
    let w = watertight_report(ir, r);
    (w.unexplained.len() as u64, w.missing.len() as u64)
}

/// What watertight_violations counts, case by case: (from, to, multiplicity), bind space.
pub struct WatertightReport {
    pub unexplained: Vec<(D3, D3, i32)>,
    pub missing: Vec<(D3, D3, i32)>,
}

pub fn watertight_report(ir: &ModelIr, r: &ModelRefine) -> WatertightReport {
    let binds = bind_space(ir);
    let a = &ir.arrays;
    let to_bind = |p: [f32; 3], dm: u32| -> D3 {
        match r.draw_matrices.get(dm as usize) {
            Some(&(0, j)) if (j as usize) < binds.world.len() => apply(&binds.world[j as usize], widen(p)),
            _ => widen(p),
        }
    };
    let mut plain: Vec<[D3; 3]> = Vec::new();
    let mut refined: Vec<[D3; 3]> = Vec::new();
    for (si, shape) in ir.shapes.iter().enumerate() {
        let tables = group_tables(shape);
        let corner_bind = |g: u32, c: u32| -> D3 {
            let group = &shape.groups[g as usize];
            let corner = &group.corners[c as usize];
            let dm = resolved_matrix(&tables[g as usize], group.attributes, corner);
            to_bind(a.positions.get(corner.position as usize).copied().unwrap_or([0.0; 3]), dm)
        };
        let mut shape_plain = Vec::new();
        for (gi, group) in shape.groups.iter().enumerate() {
            for t in group.indices.chunks_exact(3) {
                shape_plain.push([corner_bind(gi as u32, t[0]), corner_bind(gi as u32, t[1]), corner_bind(gi as u32, t[2])]);
            }
        }
        match r.shapes.get(si).and_then(Option::as_ref) {
            Some(s) => {
                let at = |x: &RefIndex| -> D3 {
                    match *x {
                        RefIndex::Corner { group, corner } => corner_bind(group, corner),
                        RefIndex::Added(i) => {
                            let v = &s.added[i as usize];
                            to_bind(v.position, v.matrix)
                        }
                    }
                };
                for t in s.indices.chunks_exact(3) {
                    refined.push([at(&t[0]), at(&t[1]), at(&t[2])]);
                }
            }
            None => refined.extend_from_slice(&shape_plain),
        }
        plain.extend(shape_plain);
    }
    let mut ids: HashMap<[u32; 3], u32> = HashMap::new();
    let mut pos: Vec<D3> = Vec::new();
    let mut id = |p: D3| -> u32 {
        let next = pos.len() as u32;
        let v = *ids.entry(bits3(p)).or_insert(next);
        if v == next {
            pos.push(p);
        }
        v
    };
    // Net oriented count of each unordered edge: + for lower to upper.
    let open_of = |tris: &[[D3; 3]], id: &mut dyn FnMut(D3) -> u32| -> (HashMap<(u32, u32), i32>, Vec<u32>) {
        let mut net: HashMap<(u32, u32), i32> = HashMap::new();
        let mut used = Vec::new();
        for t in tris {
            let v = [id(t[0]), id(t[1]), id(t[2])];
            used.extend_from_slice(&v);
            if v[0] == v[1] || v[1] == v[2] || v[2] == v[0] {
                continue;
            }
            for k in 0..3 {
                let (p, q) = (v[k], v[(k + 1) % 3]);
                *net.entry((p.min(q), p.max(q))).or_insert(0) += if p < q { 1 } else { -1 };
            }
        }
        net.retain(|_, n| *n != 0);
        (net, used)
    };
    let (plain_open, plain_used) = open_of(&plain, &mut id);
    let (mut refined_open, _) = open_of(&refined, &mut id);
    let mut is_place = vec![false; pos.len()];
    for v in plain_used {
        is_place[v as usize] = true;
    }
    // Refined open segments by their start (as directed by their net sign), for the walks.
    let mut from: HashMap<u32, Vec<u32>> = HashMap::new();
    for &(p, q) in refined_open.keys() {
        from.entry(p).or_default().push(q);
        from.entry(q).or_default().push(p);
    }
    for list in from.values_mut() {
        list.sort_unstable();
    }
    let directed = |open: &HashMap<(u32, u32), i32>, p: u32, q: u32| -> i32 {
        let n = open.get(&(p.min(q), p.max(q))).copied().unwrap_or(0);
        if p < q { n } else { -n }
    };
    let mut missing = Vec::new();
    let mut plain_edges: Vec<(&(u32, u32), &i32)> = plain_open.iter().collect();
    plain_edges.sort_unstable();
    for (&(lo, hi), &n) in plain_edges {
        let (start, end, m) = if n > 0 { (lo, hi, n) } else { (hi, lo, -n) };
        // Depth first from start through points no plain triangle has, each segment carrying at least m one way.
        let mut path: Vec<u32> = vec![start];
        let mut choice: Vec<usize> = vec![0];
        let mut found = false;
        while let Some(&at) = path.last() {
            let k = *choice.last().unwrap();
            let next = from.get(&at).and_then(|l| l.get(k)).copied();
            match next {
                None => {
                    path.pop();
                    choice.pop();
                }
                Some(q) => {
                    *choice.last_mut().unwrap() += 1;
                    if directed(&refined_open, at, q) < m || path.contains(&q) || path.len() > 64 {
                        continue;
                    }
                    if q == end {
                        path.push(q);
                        found = true;
                        break;
                    }
                    if !is_place[q as usize] {
                        path.push(q);
                        choice.push(0);
                    }
                }
            }
        }
        if !found {
            missing.push((pos[start as usize], pos[end as usize], m));
            continue;
        }
        for w in path.windows(2) {
            let (p, q) = (w[0], w[1]);
            let e = refined_open.get_mut(&(p.min(q), p.max(q))).unwrap();
            *e -= if p < q { m } else { -m };
        }
    }
    let mut unexplained: Vec<(D3, D3, i32)> = refined_open
        .iter()
        .filter(|(_, &n)| n != 0)
        .map(|(&(p, q), &n)| if n > 0 { (pos[p as usize], pos[q as usize], n) } else { (pos[q as usize], pos[p as usize], -n) })
        .collect();
    unexplained.sort_by(|x, y| x.partial_cmp(y).unwrap_or(std::cmp::Ordering::Equal));
    missing.sort_by(|x, y| x.partial_cmp(y).unwrap_or(std::cmp::Ordering::Equal));
    WatertightReport { unexplained, missing }
}

/// A point of the refined surface by identity: a place, an edge point, or a face's own interior point.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Hash)]
enum Pt {
    Place(u32),
    Edge(u32),
    Inner(u32, u32, u32),
}

fn pt_key(p: Pt) -> u64 {
    match p {
        Pt::Place(x) => u64::from(x),
        Pt::Edge(x) => (1u64 << 62) | u64::from(x),
        Pt::Inner(f, a, b) => (2u64 << 62) | (u64::from(f) << 12) | (u64::from(a) << 6) | u64::from(b),
    }
}

fn seg_key(a: Pt, b: Pt) -> (u64, u64) {
    let (x, y) = (pt_key(a), pt_key(b));
    (x.min(y), x.max(y))
}

/// A refined vertex in its draw matrix's space: the matrix every blended corner shares where they share one (a rigid
/// one's point taken back to its joint), else an envelope of its own (appended to the model's tables) in bind space.
#[allow(clippy::too_many_arguments)]
fn place_vertex(
    pos: D3,
    normal: D3,
    frame: [D3; 2],
    weights: &Weights,
    dms: &[u32],
    binds: &BindSpace,
    ir: &ModelIr,
    out: &mut ModelRefine,
    envelope_of: &mut HashMap<Vec<(u32, u32)>, u32>,
    dm_of: &mut HashMap<(u8, u32), u32>,
) -> Result<([f32; 3], [f32; 3], [[f32; 3]; 2], u32)> {
    // Its tangent and binormal moved as its normal is, then squared to the normal it ends with.
    let squared = |n: D3, frame: [D3; 2]| square_frame(n, frame).map(narrow);
    if dms.iter().all(|&d| d == dms[0]) {
        let d = dms[0];
        match ir.draw_matrices.get(d as usize) {
            Some(&(0, j)) => {
                let j = j as usize;
                let local = apply(&binds.inverse[j], pos);
                let n = apply_normal(&binds.world[j], normal);
                return Ok((narrow(local), narrow(n), squared(n, frame.map(|v| apply_direction(&binds.inverse[j], v))), d));
            }
            Some(_) => return Ok((narrow(pos), narrow(normalized(normal)), squared(normalized(normal), frame), d)),
            None if ir.draw_matrices.is_empty() => return Ok((narrow(pos), narrow(normalized(normal)), squared(normalized(normal), frame), d)),
            None => bail!("a refined vertex of draw matrix {d} the model lacks"),
        }
    }
    let t4 = top4(weights);
    let envelope = top4_envelope(&t4);
    if envelope.len() == 1 && envelope[0].1 == 1.0 {
        // One joint after all (the others' weight rounded away): its rigid draw matrix if the model has one.
        let j = envelope[0].0;
        if let Some(&d) = dm_of.get(&(0, j)) {
            let local = apply(&binds.inverse[j as usize], pos);
            let n = apply_normal(&binds.world[j as usize], normal);
            return Ok((narrow(local), narrow(n), squared(n, frame.map(|v| apply_direction(&binds.inverse[j as usize], v))), d));
        }
    }
    let key: Vec<(u32, u32)> = envelope.iter().map(|&(j, w)| (j, w.to_bits())).collect();
    let e = match envelope_of.get(&key) {
        Some(&e) => e,
        None => {
            out.envelopes.push(envelope.clone());
            let e = out.envelopes.len() as u32 - 1;
            envelope_of.insert(key, e);
            e
        }
    };
    // A model with envelopes has an inverse bind for every joint (compose.h: three rows a joint; nebula_model.h refuses a
    // model with envelopes and fewer inverse binds than joints). A model the disc had rigid alone has none until its
    // first blended vertex here: every joint's from the bind walk then, not only those up to the highest one named.
    while out.inverse_binds.len() < binds.inverse.len() {
        let at = out.inverse_binds.len();
        out.inverse_binds.push(to_rows(&binds.inverse[at]));
    }
    for &(j, _) in &envelope {
        let j = j as usize;
        if out.inverse_binds[j].iter().all(|&v| v == 0.0) {
            out.inverse_binds[j] = to_rows(&binds.inverse[j]);
        }
    }
    let d = match dm_of.get(&(1, e)) {
        Some(&d) => d,
        None => {
            out.draw_matrices.push((1, e));
            let d = out.draw_matrices.len() as u32 - 1;
            dm_of.insert((1, e), d);
            d
        }
    };
    Ok((narrow(pos), narrow(normalized(normal)), squared(normalized(normal), frame), d))
}

/// A face's cubic patch (PN, Vlachos 2001) and its quadratic normal field.
struct Patch {
    p: [D3; 3],
    /// Edge control points: side k (corner k to k + 1) at 2k (near corner k) and 2k + 1 (near corner k + 1).
    ctrl: [D3; 6],
    centre: D3,
    n: [D3; 3],
    mids: [D3; 3],
    side: f64,
}

impl Patch {
    fn position(&self, w: [f64; 3]) -> D3 {
        let (u, v, t) = (w[0], w[1], w[2]);
        // b300 p0, b030 p1, b003 p2; b210 ctrl0, b120 ctrl1 (side 0); b021 ctrl2, b012 ctrl3 (side 1); b102 ctrl4,
        // b201 ctrl5 (side 2); b111 the centre.
        let terms: [(f64, D3); 10] = [
            (u * u * u, self.p[0]),
            (v * v * v, self.p[1]),
            (t * t * t, self.p[2]),
            (3.0 * u * u * v, self.ctrl[0]),
            (3.0 * u * v * v, self.ctrl[1]),
            (3.0 * v * v * t, self.ctrl[2]),
            (3.0 * v * t * t, self.ctrl[3]),
            (3.0 * t * t * u, self.ctrl[4]),
            (3.0 * t * u * u, self.ctrl[5]),
            (6.0 * u * v * t, self.centre),
        ];
        terms.iter().fold([0.0; 3], |s, &(f, p)| add(s, mul(p, f)))
    }

    fn normal_at(&self, w: [f64; 3]) -> D3 {
        let (u, v, t) = (w[0], w[1], w[2]);
        normalized(add(
            add(add(mul(self.n[0], u * u), mul(self.n[1], v * v)), mul(self.n[2], t * t)),
            add(add(mul(self.mids[0], 2.0 * u * v), mul(self.mids[1], 2.0 * v * t)), mul(self.mids[2], 2.0 * t * u)),
        ))
    }

    /// The patch's own normal (oriented as the face's shading normals).
    fn geometric_normal(&self, w: [f64; 3]) -> D3 {
        let h = 1e-5;
        let ds = sub(self.position([w[0] - h, w[1] + h, w[2]]), self.position([w[0] + h, w[1] - h, w[2]]));
        let dt = sub(self.position([w[0] - h, w[1], w[2] + h]), self.position([w[0] + h, w[1], w[2] - h]));
        normalized(mul(cross(ds, dt), self.side))
    }

    /// Whether the patch folds at any point of a level-n pattern but its corners: N_s · N_g at or below FOLD_DOT.
    fn folds(&self, n: u32) -> bool {
        for i in 0..=n {
            for j in 0..=(n - i) {
                let k = n - i - j;
                if i == n || j == n || k == n {
                    continue;
                }
                let w = [i as f64 / n as f64, j as f64 / n as f64, k as f64 / n as f64];
                let g = self.geometric_normal(w);
                if g == [0.0; 3] || dot(self.normal_at(w), g) <= FOLD_DOT {
                    return true;
                }
            }
        }
        false
    }
}

/// A face's refined triangles, as integer barycentric points over `n` (the face's largest side), conforming to each
/// side's own segment count `side[k]` (corner k to k + 1; each a power of two, at most n). The source winding is kept:
/// every triangle turns the way (corner 0, 1, 2) does. No T-junction: side k's points are exactly its own n / side[k]
/// steps, and the inner grid meets each side through a zipper strip.
pub fn face_pattern(n: u32, side: [u32; 3]) -> Vec<[[u32; 3]; 3]> {
    // Barycentric of the point at parameter (j / m) along side k (from corner k), scaled to n.
    let on_side = |k: usize, j: u32, m: u32| -> [u32; 3] {
        let mut w = [0u32; 3];
        let t = j * (n / m);
        w[k] = n - t;
        w[(k + 1) % 3] = t;
        w
    };
    let mut out = Vec::new();
    if n == 1 {
        out.push([[1, 0, 0], [0, 1, 0], [0, 0, 1]]);
        return out;
    }
    if n == 2 {
        // Each side split or not: a fan of the polygon, its diagonals between non-collinear points.
        let c = [[2, 0, 0], [0, 2, 0], [0, 0, 2]];
        let m = [[1, 1, 0], [0, 1, 1], [1, 0, 1]];
        let split = [side[0] == 2, side[1] == 2, side[2] == 2];
        match (split[0], split[1], split[2]) {
            (true, true, true) => {
                out.push([c[0], m[0], m[2]]);
                out.push([m[0], c[1], m[1]]);
                out.push([m[2], m[1], c[2]]);
                out.push([m[0], m[1], m[2]]);
            }
            _ => {
                // One or two sides split: rotate so the first split side is side s, then fan.
                let count = split.iter().filter(|&&x| x).count();
                if count == 1 {
                    let s = split.iter().position(|&x| x).unwrap();
                    let (a, b, o) = (c[s], c[(s + 1) % 3], c[(s + 2) % 3]);
                    out.push([a, m[s], o]);
                    out.push([m[s], b, o]);
                } else {
                    // Two sides split: the unsplit side u; the corner opposite it is shared by the two split sides.
                    let u = split.iter().position(|&x| !x).unwrap();
                    let (s1, s2) = ((u + 1) % 3, (u + 2) % 3);
                    // Corners: c[u] .. c[u+1] (side u), c[u+1] .. c[u+2] (side s1, split at m[s1]), c[u+2] .. c[u] (side s2,
                    // split at m[s2]).
                    let (p0, p1, p2) = (c[u], c[(u + 1) % 3], c[(u + 2) % 3]);
                    out.push([m[s1], p2, m[s2]]);
                    out.push([p0, p1, m[s1]]);
                    out.push([p0, m[s1], m[s2]]);
                }
            }
        }
        return out;
    }
    // n >= 3: the inner grid (every weight at least 1), then a strip from each side to the inner grid's side.
    let k_inner = n - 3; // the inner triangle's side, in steps
    let g = |a: u32, b: u32| -> [u32; 3] { [n - a - b, a, b] }; // a toward corner 1, b toward corner 2
    for a in 1..n {
        for b in 1..n {
            if a + b + 1 <= n - 1 {
                out.push([g(a, b), g(a + 1, b), g(a, b + 1)]);
            }
            if a + b + 2 <= n - 1 {
                out.push([g(a + 1, b), g(a + 1, b + 1), g(a, b + 1)]);
            }
        }
    }
    // The inner side along side k, from near corner k to near corner k + 1: k_inner + 1 points.
    let inner = |k: usize, m: u32| -> [u32; 3] {
        match k {
            0 => g(1 + m, 1),
            1 => g(n - 2 - m, 1 + m),
            _ => g(1, n - 2 - m),
        }
    };
    for k in 0..3 {
        let m_out = side[k];
        let (mut j, mut m) = (0u32, 0u32);
        // Zip by parameter along the side: outer point j at j / m_out, inner point m at (m + 1) / n.
        while j < m_out || m < k_inner {
            let advance_outer = if j == m_out {
                false
            } else if m == k_inner {
                true
            } else {
                // Compare the next outer point's parameter with the next inner one's: (j + 1) / m_out vs (m + 2) / n.
                (j + 1) as u64 * n as u64 <= (m + 2) as u64 * m_out as u64
            };
            if advance_outer {
                out.push([on_side(k, j, m_out), on_side(k, j + 1, m_out), inner(k, m)]);
                j += 1;
            } else {
                out.push([on_side(k, j, m_out), inner(k, m + 1), inner(k, m)]);
                m += 1;
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn signed_area(t: &[[u32; 3]; 3]) -> i64 {
        // In the (w1, w2) plane.
        let (ax, ay) = (t[0][1] as i64, t[0][2] as i64);
        let (bx, by) = (t[1][1] as i64, t[1][2] as i64);
        let (cx, cy) = (t[2][1] as i64, t[2][2] as i64);
        (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
    }

    /// Every pattern covers its face exactly once (areas sum), keeps the winding, and conforms to each side's count.
    #[test]
    fn face_patterns_conform_to_any_three_levels() {
        for l in 0..=MOST_LEVELS {
            let n = 1u32 << l;
            let mut sides = Vec::new();
            for a in 0..=l {
                for b in 0..=l {
                    for c in 0..=l {
                        if a.max(b).max(c) == l {
                            sides.push([1u32 << a, 1u32 << b, 1u32 << c]);
                        }
                    }
                }
            }
            for side in sides {
                let tris = face_pattern(n, side);
                let total: i64 = tris.iter().map(signed_area).sum();
                assert_eq!(total, (n as i64) * (n as i64), "area n={n} {side:?}");
                for t in &tris {
                    assert!(signed_area(t) > 0, "winding or degenerate n={n} {side:?} {t:?}");
                    for w in t {
                        assert_eq!(w.iter().sum::<u32>(), n);
                    }
                }
                // Edges inside the face are held twice (once each way); edges on side k are exactly its segments.
                let mut count: HashMap<([u32; 3], [u32; 3]), i32> = HashMap::new();
                for t in &tris {
                    for v in 0..3 {
                        *count.entry((t[v], t[(v + 1) % 3])).or_insert(0) += 1;
                    }
                }
                for (&(p, q), &c) in &count {
                    let back = count.get(&(q, p)).copied().unwrap_or(0);
                    let on_side = (0..3).find(|&k| p[(k + 2) % 3] == 0 && q[(k + 2) % 3] == 0);
                    match on_side {
                        Some(k) => {
                            assert_eq!(c, 1, "side edge used once");
                            let step = n / side[k];
                            let (tp, tq) = (p[(k + 1) % 3], q[(k + 1) % 3]);
                            assert_eq!(tp % step, 0, "a side point off the side's own steps (T-junction) n={n} {side:?}");
                            assert_eq!(tq.abs_diff(tp), step, "a side segment of the wrong length n={n} {side:?}");
                        }
                        None => assert_eq!((c, back), (1, 1), "inner edge held once each way n={n} {side:?}"),
                    }
                }
            }
        }
    }

    #[test]
    fn the_pattern_counts_match_the_census_formula() {
        for (n, side, expect) in [(1u32, [1, 1, 1], 1usize), (2, [2, 1, 1], 2), (2, [2, 2, 1], 3), (2, [2, 2, 2], 4), (4, [4, 1, 1], 6 + 3 + 1), (8, [8, 8, 8], 64)] {
            let tris = face_pattern(n, side);
            let sum: u32 = side.iter().sum();
            let census = if n <= 2 { (sum - 2) as usize } else { let k = (n - 3) as usize; sum as usize + 3 * k + k * k };
            assert_eq!(tris.len(), census, "n={n} {side:?}");
            assert_eq!(tris.len(), expect, "n={n} {side:?}");
        }
    }

    #[test]
    fn top4_keeps_the_largest_and_sums_exactly() {
        let w = vec![(1, 0.1), (2, 0.4), (3, 0.05), (4, 0.3), (5, 0.15)];
        let (j, q) = top4(&w);
        assert_eq!(j, [2, 4, 5, 1]);
        assert_eq!(q.iter().map(|&x| x as u32).sum::<u32>(), 65535);
        let (j, q) = top4(&[(7, 1.0)]);
        assert_eq!((j, q), ([7, 0, 0, 0], [65535, 0, 0, 0]), "rigid");
    }

    #[test]
    fn the_cubic_bow_and_level_follow_tau() {
        // A quarter circle of radius 100 from PN normals: control points (100, 33.3) and (33.3, 100), so the middle of the
        // cubic is (62.5, 62.5) and its bow 12.5 sqrt 2 (the circle's own is 29.3: PN control points sit at a third).
        let (a, b) = ([100.0, 0.0, 0.0], [0.0, 100.0, 0.0]);
        let (na, nb) = ([1.0, 0.0, 0.0], [0.0, 1.0, 0.0]);
        let chord = sub(b, a);
        let p1 = mul(sub(add(mul(a, 2.0), b), mul(na, dot(chord, na))), 1.0 / 3.0);
        let p2 = mul(sub(add(mul(b, 2.0), a), mul(nb, dot(mul(chord, -1.0), nb))), 1.0 / 3.0);
        let bow = bow_of(a, p1, p2, b);
        assert!((bow - 12.5 * 2f64.sqrt()).abs() < 1e-9, "{bow}");
        assert_eq!(level_of(bow, 0.4), 3, "17.7 / 0.4 = 44, within 4^3");
        assert_eq!(level_of(bow, 0.01), 5, "1768 past 4^5: capped");
        assert_eq!(level_of(bow, 30.0), 0);
        assert_eq!(level_of(bow, bow / 3.9), 1);
        assert_eq!(level_of(bow, bow / 4.1), 2);
    }

    /// An icosphere of radius `r` subdivided `steps` times, its triangles split into two groups of one shape: those
    /// whose centre has y above `cap` (a small cap) in group 1, the rest in group 0. Normals are the sphere's.
    fn two_group_sphere(r: f32, steps: u32, cap: f32) -> ModelIr {
        let t = (1.0 + 5f32.sqrt()) / 2.0;
        let mut v: Vec<[f32; 3]> = vec![
            [-1.0, t, 0.0], [1.0, t, 0.0], [-1.0, -t, 0.0], [1.0, -t, 0.0], [0.0, -1.0, t], [0.0, 1.0, t],
            [0.0, -1.0, -t], [0.0, 1.0, -t], [t, 0.0, -1.0], [t, 0.0, 1.0], [-t, 0.0, -1.0], [-t, 0.0, 1.0],
        ];
        let mut f: Vec<[u32; 3]> = vec![
            [0, 11, 5], [0, 5, 1], [0, 1, 7], [0, 7, 10], [0, 10, 11], [1, 5, 9], [5, 11, 4], [11, 10, 2], [10, 7, 6], [7, 1, 8],
            [3, 9, 4], [3, 4, 2], [3, 2, 6], [3, 6, 8], [3, 8, 9], [4, 9, 5], [2, 4, 11], [6, 2, 10], [8, 6, 7], [9, 8, 1],
        ];
        let unit = |p: [f32; 3]| {
            let l = (p[0] * p[0] + p[1] * p[1] + p[2] * p[2]).sqrt();
            [p[0] / l, p[1] / l, p[2] / l]
        };
        for p in v.iter_mut() {
            *p = unit(*p);
        }
        for _ in 0..steps {
            let mut mid: HashMap<(u32, u32), u32> = HashMap::new();
            let mut next = Vec::new();
            for tri in &f {
                let mut m = [0u32; 3];
                for k in 0..3 {
                    let (a, b) = (tri[k].min(tri[(k + 1) % 3]), tri[k].max(tri[(k + 1) % 3]));
                    m[k] = *mid.entry((a, b)).or_insert_with(|| {
                        let (pa, pb) = (v[a as usize], v[b as usize]);
                        v.push(unit([(pa[0] + pb[0]) / 2.0, (pa[1] + pb[1]) / 2.0, (pa[2] + pb[2]) / 2.0]));
                        v.len() as u32 - 1
                    });
                }
                next.extend_from_slice(&[[tri[0], m[0], m[2]], [tri[1], m[1], m[0]], [tri[2], m[2], m[1]], [m[0], m[1], m[2]]]);
            }
            f = next;
        }
        let mut ir = ModelIr::default();
        ir.arrays.positions = v.iter().map(|p| [p[0] * r, p[1] * r, p[2] * r]).collect();
        ir.arrays.normals = v.clone();
        let mut groups = vec![GroupIr { attributes: ATTR_NORMAL, ..GroupIr::default() }, GroupIr { attributes: ATTR_NORMAL, ..GroupIr::default() }];
        for tri in &f {
            let cy = (v[tri[0] as usize][1] + v[tri[1] as usize][1] + v[tri[2] as usize][1]) / 3.0;
            let g = &mut groups[usize::from(cy > cap)];
            for &i in tri {
                g.indices.push(g.corners.len() as u32);
                g.corners.push(Corner { position: i, normal: i, ..Corner::default() });
            }
        }
        ir.shapes.push(ShapeIr { groups, ..ShapeIr::default() });
        ir
    }

    /// A plank 800 long and 100 wide, its top flat, a border 12 wide at 30 degrees round it and sides under that; each
    /// corner's normal is its facets' plain mean, as a model's author has it.
    fn plank() -> ModelIr {
        let ring = |x: f32, y: f32, z: f32| [[-x, -y, z], [x, -y, z], [x, y, z], [-x, y, z]];
        let positions: Vec<[f32; 3]> = [ring(400.0, 50.0, 0.0), ring(412.0, 62.0, -7.0), ring(412.0, 62.0, -40.0)].concat();
        let mut quads = vec![[0u32, 1, 2, 3]];
        for low in [0u32, 4] {
            quads.extend((0..4).map(|k| [low + k, low + 4 + k, low + 4 + (k + 1) % 4, low + (k + 1) % 4]));
        }
        let at = |i: u32| widen(positions[i as usize]);
        let mut normals = vec![[0.0; 3]; positions.len()];
        for q in &quads {
            let n = normalized(cross(sub(at(q[1]), at(q[0])), sub(at(q[3]), at(q[0]))));
            q.iter().for_each(|&i| normals[i as usize] = add(normals[i as usize], n));
        }
        let mut ir = ModelIr::default();
        ir.arrays.normals = normals.into_iter().map(|n| narrow(normalized(n))).collect();
        let mut g = GroupIr { attributes: ATTR_NORMAL, ..GroupIr::default() };
        for i in quads.iter().flat_map(|q| [q[0], q[1], q[2], q[0], q[2], q[3]]) {
            g.indices.push(g.corners.len() as u32);
            g.corners.push(Corner { position: i, normal: i, ..Corner::default() });
        }
        ir.arrays.positions = positions;
        ir.shapes.push(ShapeIr { groups: vec![g], ..ShapeIr::default() });
        ir
    }

    /// Good Egg's rail: a plank whose ends are rounded by a narrow border stays flat. Its top corners' normals lean
    /// outward, and the planted whole lean arches it. A round surface's evenly sized faces bear their normals out: the
    /// sphere is refined the same with the rule and without it.
    #[test]
    fn a_plank_with_rounded_ends_stays_flat_and_a_sphere_stays_round() {
        let top = |r: &ModelRefine| r.shapes[0].iter().flat_map(|s| &s.added).map(|a| a.position[2]).fold(f32::MIN, f32::max);
        let ir = plank();
        let r = refine_model(&ir).unwrap();
        assert!(top(&r) <= 0.0, "the plank's top rises by {}", top(&r));
        assert!(r.stats.leans_cut > 0 && watertight_violations(&ir, &r) == (0, 0), "{:?}", r.stats);
        let whole = Options { lean_needs_turn: false, ..Options::default() };
        let planted = refine_model_with(&ir, whole).unwrap();
        assert!(top(&planted) > 20.0, "the whole lean must arch it: {}", top(&planted));
        for steps in 0..4 {
            let sphere = two_group_sphere(1000.0, steps, 0.93);
            let (r, all) = (refine_model(&sphere).unwrap(), refine_model_with(&sphere, whole).unwrap());
            assert!(r.stats.leans_cut == 0 && r.stats == all.stats, "{steps}: {:?}\n{:?}", r.stats, all.stats);
        }
        for (r, l) in [(1.0, 1.0), (2.4, 1.0), (4.1, 0.0)] {
            assert_eq!(lean_share(0.3, 0.3 * 2.0 / (1.0 + r)), l, "faces {r} times as long");
        }
        assert!(lean_share(0.3, -0.3) == 0.0 && lean_share(0.0, 0.2) == 1.0);
        let half = lean_share(0.3, 0.3 * (LEAN_WHOLE + LEAN_NONE) / 2.0);
        assert!((half - 0.5).abs() < 1e-9, "{half}");
    }

    /// G-05: one tolerance a model keeps a sphere whose small cap is its own group watertight; the planted per-group
    /// tolerance (the cap's own extent setting its edges' levels, curves.rs's rule) cracks it along the cap's rim, and
    /// both the by-construction count (CS-01) and the geometric boundary check see it.
    #[test]
    fn a_per_group_tolerance_cracks_the_surface_and_one_tolerance_does_not() {
        let ir = two_group_sphere(1000.0, 3, 0.93);
        let r = refine_model(&ir).unwrap();
        assert!(r.stats.refined_triangles > r.stats.plain_triangles, "the sphere bends");
        assert_eq!((r.stats.cs01, r.stats.cs05, r.stats.cs08), (0, 0, 0));
        assert_eq!(watertight_violations(&ir, &r), (0, 0));
        let planted = refine_model_with(&ir, Options { tolerance: Tolerance::PerGroup, ..Options::default() }).unwrap();
        assert!(planted.stats.cs01 > 0, "the planted per-group tolerance must crack the cap's rim: {:?}", planted.stats);
        let (unexplained, _) = watertight_violations(&ir, &planted);
        assert!(unexplained > 0, "and the geometric check must see the crack");
    }

    /// Falling water is refined by its own size in a model of any height, and where it meets the rest no crack opens.
    #[test]
    fn a_fall_is_round_in_a_model_of_any_height() {
        let mut ir = two_group_sphere(1000.0, 3, 0.93);
        let far = ir.arrays.positions.len() as u32;
        ir.arrays.positions.extend([[0.0, -90000.0, 0.0], [1.0, -90000.0, 0.0], [0.0, -90000.0, 1.0]]);
        let mut below = ir.shapes[0].clone();
        below.groups.truncate(1);
        below.groups[0].corners.truncate(3);
        below.groups[0].indices = vec![0, 1, 2];
        for (k, c) in below.groups[0].corners.iter_mut().enumerate() {
            c.position = far + k as u32;
        }
        ir.shapes.push(below);
        let flat = refine_model(&ir).unwrap();
        assert_eq!(flat.stats.refined_triangles, flat.stats.plain_triangles, "by the tall model's tolerance nothing bends");
        ir.falls = vec![true];
        let r = refine_model(&ir).unwrap();
        assert!(r.stats.refined_triangles > 3 * r.stats.plain_triangles, "{:?}", r.stats);
        assert_eq!((r.stats.cs01, r.stats.cs05, r.stats.cs08), (0, 0, 0));
        assert_eq!(watertight_violations(&ir, &r), (0, 0));
    }

    /// CS-08: two joints' triangles whose local positions are equal but lie apart in bind space are never welded; the
    /// planted raw-position weld welds them.
    #[test]
    fn places_weld_in_bind_space_not_by_local_numbers() {
        let mut ir = ModelIr::default();
        ir.joints = vec![
            JointIr { name: "a".into(), scale: [1.0; 3], parent: NONE, child: NONE, younger: 1, ..JointIr::default() },
            JointIr { name: "b".into(), scale: [1.0; 3], translation: [100.0, 0.0, 0.0], parent: NONE, child: NONE, younger: NONE, ..JointIr::default() },
        ];
        ir.draw_matrices = vec![(0, 0), (0, 1)];
        ir.arrays.positions = vec![[0.0, 0.0, 0.0], [10.0, 0.0, 0.0], [0.0, 10.0, 0.0]];
        ir.arrays.normals = vec![[0.0, 0.0, 1.0]];
        let mut g = GroupIr { attributes: ATTR_NORMAL | ATTR_MATRIX, use_table: vec![0, 1], ..GroupIr::default() };
        for m in 0..2u32 {
            for p in 0..3u32 {
                g.indices.push(g.corners.len() as u32);
                g.corners.push(Corner { position: p, normal: 0, matrix: m, ..Corner::default() });
            }
        }
        ir.shapes.push(ShapeIr { groups: vec![g], ..ShapeIr::default() });
        let r = refine_model(&ir).unwrap();
        assert_eq!((r.stats.places, r.stats.cs08), (6, 0), "six places in bind space");
        let planted = refine_model_with(&ir, Options { weld: Weld::RawPositions, ..Options::default() }).unwrap();
        assert!(planted.stats.cs08 > 0 && planted.stats.places == 3, "{:?}", planted.stats);
    }

    /// A group with an NBT (a tangent frame for its bump or normal map) curves as one with normals alone, and every point
    /// the refinement adds carries a tangent and binormal square to its normal and to each other, of its corners'
    /// handedness, near its corners' own where it stands near them (E2E P1-5: such groups were left flat).
    #[test]
    fn a_group_with_a_tangent_frame_curves_and_its_frame_follows() {
        let mut ir = two_group_sphere(1000.0, 2, 2.0);
        let v = ir.arrays.normals.clone();
        let frame_of = |n: [f32; 3]| -> [f32; 9] {
            let n64 = widen(n);
            let t = normalized(cross([0.0, 1.0, 0.0], n64));
            let t = if t == [0.0; 3] { [1.0, 0.0, 0.0] } else { t };
            let b = cross(n64, t);
            [n[0], n[1], n[2], b[0] as f32, b[1] as f32, b[2] as f32, t[0] as f32, t[1] as f32, t[2] as f32]
        };
        ir.arrays.nbt = v.iter().map(|&n| frame_of(n)).collect();
        for g in &mut ir.shapes[0].groups {
            g.attributes = ATTR_NORMAL | ATTR_NBT;
        }
        let r = refine_model(&ir).unwrap();
        assert!(r.stats.refined_triangles > r.stats.plain_triangles, "the NBT sphere bends: {:?}", r.stats);
        assert_eq!((r.stats.cs01, r.stats.cs05, r.stats.cs08), (0, 0, 0));
        assert_eq!(watertight_violations(&ir, &r), (0, 0));
        let shape = r.shapes[0].as_ref().unwrap();
        assert!(!shape.added.is_empty());
        for a in &shape.added {
            let (n, [s1, s2]) = (widen(a.normal), a.frame.map(widen));
            assert!((length(s1) - 1.0).abs() < 1e-5 && (length(s2) - 1.0).abs() < 1e-5, "{a:?}");
            assert!(dot(n, s1).abs() < 1e-5 && dot(n, s2).abs() < 1e-5 && dot(s1, s2).abs() < 1e-5, "square: {a:?}");
            // The corners' frames are [n, b, t] with b = n x t: dot(n x b, t) is -1 for each, and so for every point.
            assert!(dot(cross(n, s1), s2) < -0.99, "handedness: {a:?}");
            // On the sphere the frame the corners would have at the point, within the angle of a face; away from the
            // poles, where the test's own field (about the y axis) turns faster than a face is wide.
            let want = frame_of(narrow(normalized(widen(a.position))));
            assert!(n[1].abs() > 0.9 || dot(s1, [want[3] as f64, want[4] as f64, want[5] as f64]) > 0.95, "near its corners' own: {a:?}");
        }
        // A group without one: its points carry none.
        let plain = refine_model(&two_group_sphere(1000.0, 2, 2.0)).unwrap();
        assert!(plain.shapes[0].as_ref().unwrap().added.iter().all(|a| a.frame == [[0.0; 3]; 2]));
        // The mesh the cook writes takes the frames: tangents for the added points, not zeros.
        let mesh = super::super::model_write::flatten(&ir.arrays, &ir.shapes[0], Some(shape)).unwrap();
        let first = mesh.base_vertices as usize;
        assert!(mesh.tangents[first..].iter().all(|t| t[0] != [0.0; 3] && t[1] != [0.0; 3]));
    }

    /// G-09 at the refiner: the same model twice gives the same refinement, vertex for vertex.
    #[test]
    fn refinement_is_deterministic() {
        let ir = two_group_sphere(500.0, 2, 0.5);
        let (a, b) = (refine_model(&ir).unwrap(), refine_model(&ir).unwrap());
        assert_eq!(a.shapes[0].as_ref().unwrap().indices, b.shapes[0].as_ref().unwrap().indices);
        assert_eq!(a.shapes[0].as_ref().unwrap().added, b.shapes[0].as_ref().unwrap().added);
        assert_eq!(a.stats, b.stats);
    }

    /// Skeleton::translateRotateMtx is Rz Ry Rx: checked against the product of the three axis rotations at general
    /// angles (a right angle about one axis alone hides a swapped row).
    #[test]
    fn translate_rotate_is_rz_ry_rx() {
        let mut3 = |a: [[f64; 3]; 3], b: [[f64; 3]; 3]| {
            let mut m = [[0.0; 3]; 3];
            for r in 0..3 {
                for c in 0..3 {
                    m[r][c] = (0..3).map(|k| a[r][k] * b[k][c]).sum();
                }
            }
            m
        };
        for rot in [[0.0f32, 0.0, 0.0], [0.3, -1.1, 2.0], [-2.5, 0.7, -0.4], [1.0, 1.0, 1.0]] {
            let (sx, cx) = (rot[0] as f64).sin_cos();
            let (sy, cy) = (rot[1] as f64).sin_cos();
            let (sz, cz) = (rot[2] as f64).sin_cos();
            let rx = [[1.0, 0.0, 0.0], [0.0, cx, -sx], [0.0, sx, cx]];
            let ry = [[cy, 0.0, sy], [0.0, 1.0, 0.0], [-sy, 0.0, cy]];
            let rz = [[cz, -sz, 0.0], [sz, cz, 0.0], [0.0, 0.0, 1.0]];
            let want = mut3(mut3(rz, ry), rx);
            let got = translate_rotate(rot, [1.0, 2.0, 3.0]);
            for r in 0..3 {
                for c in 0..3 {
                    assert!((got[r][c] - want[r][c]).abs() < 1e-12, "{rot:?} row {r} column {c}");
                }
                assert_eq!(got[r][3], [1.0, 2.0, 3.0][r]);
            }
        }
    }

    #[test]
    fn the_bind_walk_composes_translate_rotate_scale_in_the_games_order() {
        let mut ir = ModelIr::default();
        ir.joints = vec![
            JointIr { name: "root".into(), scale: [1.0; 3], rotation: [0.0, 0.0, std::f32::consts::FRAC_PI_2], translation: [10.0, 0.0, 0.0], parent: NONE, child: 1, younger: NONE, ..JointIr::default() },
            JointIr { name: "arm".into(), scale: [2.0, 2.0, 2.0], rotation: [0.0; 3], translation: [5.0, 0.0, 0.0], parent: 0, child: NONE, younger: NONE, ..JointIr::default() },
        ];
        let b = bind_space(&ir);
        // The arm's origin: root turns +x into +y, so (10, 0, 0) + R (5, 0, 0) = (10, 5, 0).
        let o = apply(&b.world[1], [0.0; 3]);
        assert!((o[0] - 10.0).abs() < 1e-5 && (o[1] - 5.0).abs() < 1e-5, "{o:?}");
        // The arm's scale applies to its own points: (1, 0, 0) local is 2 along the root's +y from its origin.
        let p = apply(&b.world[1], [1.0, 0.0, 0.0]);
        assert!((p[1] - 7.0).abs() < 1e-5, "{p:?}");
        // An inverse bind given for joint 1 wins over the walk.
        let mut ib = [0.0f32; 12];
        ib[0] = 1.0;
        ib[5] = 1.0;
        ib[10] = 1.0;
        ib[3] = -3.0;
        ir.inverse_binds = vec![[0.0; 12], ib];
        let b = bind_space(&ir);
        assert!(b.from_inverse_bind[1] && !b.from_inverse_bind[0]);
        assert!((apply(&b.world[1], [0.0; 3])[0] - 3.0).abs() < 1e-9);
    }
}
