//! Opacity micromaps baked in the cook (audit 02 §11.6): OC1_4_STATE at subdivision level 4 (256 micro-triangles a
//! triangle), conservative against every lookup the ray's alpha test can make.
//!
//!  - A micro-triangle is OPAQUE (1) only when every texel a bilinear lookup anywhere inside it can read passes the
//!    material's test, at the level the ray's test reads (the first); TRANSPARENT (0) only when every one fails;
//!    else UNKNOWN-OPAQUE (3), and the ray asks the material as before.
//!  - Every texture the slot can show counts: the material's own, and each one a texture-pattern clip of the model's
//!    archive swaps it for (ArchiveSwaps); every texture of the model where the cook has no archive to ask. A state
//!    holds for all of them or it is unknown.
//!  - The test is the ray's (opacity_symbolic::ray_test), so a decided state is the answer the ray would have found. A
//!    cutout whose coordinate moves, or whose test keeps no plain end of the alphas, has none, which is all-unknown.
//!    Only meshes of one draw matrix (static structures) take one (rt_geometry.h give_micromap).
//!  - The bytes are the runtime's own (rt_backend.h MicromapInput, the layout rt_omm.hlsl writes): from 0 each
//!    triangle's 64 bytes of states, two bits a micro-triangle by the bird-curve index (VK_EXT_opacity_micromap
//!    reference), packed from each byte's lowest bit; at `triangles_at` (a multiple of 256) each triangle's descriptor
//!    (the first byte of its states u32, level u16 = 4, format u16 = 2); at `indices_at` (a multiple of 256) a u32 a
//!    triangle (its own number). A buffer made of them is given to Geometry::give_micromap as it is.

use super::card_trim::convex_hull;
use super::model_ir::*;
use super::model_write::MeshStreams;
use super::opacity_symbolic::{self, MaterialOpacity};
use super::texture;

pub const LEVEL: u32 = 4;
pub const SEGMENTS: u32 = 1 << LEVEL;
pub const MICRO: usize = 1 << (2 * LEVEL);
pub const STATE_BYTES: usize = MICRO / 4;
pub const FORMAT_FOUR_STATE: u16 = 2;
pub const TRANSPARENT: u8 = 0;
pub const OPAQUE: u8 = 1;
pub const UNKNOWN_OPAQUE: u8 = 3;
/// The largest footprint (texels at one level) a micro-triangle is judged over; past it, unknown.
pub const MOST_TEXELS: f64 = 1048576.0;

/// The VK_EXT_opacity_micromap reference: which micro-triangle of a triangle at `level` holds the point at barycentrics
/// u, v (the second and third corners' weights). rt_omm.hlsl micro_index, line for line.
pub fn micro_index(u: f32, v: f32, level: u32) -> u32 {
    let u = u.clamp(0.0, 1.0);
    let v = v.clamp(0.0, 1.0);
    let n = 1u32 << level;
    let (fu, fv) = (u * n as f32, v * n as f32);
    let (mut iu, mut iv) = (fu as u32, fv as u32);
    let (uf, vf) = (fu - iu as f32, fv - iv as f32);
    if iu >= n {
        iu = n - 1;
    }
    if iv >= n {
        iv = n - 1;
    }
    let iuv = iu + iv;
    if iuv >= n {
        iu -= iuv - n + 1;
    }
    let mut iw = !(iu + iv);
    if uf + vf >= 1.0 && iuv < n - 1 {
        iw = iw.wrapping_sub(1);
    }
    let mut b0 = !(iu ^ iw);
    b0 &= n - 1;
    let t = (iu ^ iv) & b0;
    let mut f = t;
    f ^= f >> 1;
    f ^= f >> 2;
    f ^= f >> 4;
    f ^= f >> 8;
    let mut b1 = ((f ^ iu) & !b0) | t;
    b0 = (b0 | (b0 << 8)) & 0x00ff00ff;
    b0 = (b0 | (b0 << 4)) & 0x0f0f0f0f;
    b0 = (b0 | (b0 << 2)) & 0x33333333;
    b0 = (b0 | (b0 << 1)) & 0x55555555;
    b1 = (b1 | (b1 << 8)) & 0x00ff00ff;
    b1 = (b1 | (b1 << 4)) & 0x0f0f0f0f;
    b1 = (b1 | (b1 << 2)) & 0x33333333;
    b1 = (b1 | (b1 << 1)) & 0x55555555;
    b0 | (b1 << 1)
}

/// Micro-triangle `m` of the grid, row by row from the first corner's edge (rt_omm.hlsl micro_corners): its corners'
/// barycentrics (second and third corners' weights).
pub fn micro_corners(m: u32) -> [[f64; 2]; 3] {
    let (mut row, mut left) = (0u32, m);
    while row + 1 < SEGMENTS && left >= 2 * (SEGMENTS - row) - 1 {
        left -= 2 * (SEGMENTS - row) - 1;
        row += 1;
    }
    let column = left / 2;
    let n = SEGMENTS as f64;
    let (c, r) = (column as f64, row as f64);
    if left & 1 == 0 {
        [[c / n, r / n], [(c + 1.0) / n, r / n], [c / n, (r + 1.0) / n]]
    } else {
        [[(c + 1.0) / n, r / n], [c / n, (r + 1.0) / n], [(c + 1.0) / n, (r + 1.0) / n]]
    }
}

/// One texture's alphas at the level the ray's test reads, the first (rt_common.hlsli cutout_there, SampleLevel 0; the
/// GPU's own baker, rt_omm.hlsl, reads the same), and its wrap modes. Every level down to the last was asked before: the
/// last is one texel, the map's mean, so no hole of a leaf was ever transparent throughout and few micro-triangles of a
/// small-mapped one opaque (Gusty Garden's hits took the map 265 times for each answered by a state; E2E P1-4).
#[derive(Clone)]
pub struct AlphaLevels {
    pub levels: Vec<(u32, u32, Vec<u8>)>,
    pub wrap_s: u8,
    pub wrap_t: u8,
}

pub fn alpha_levels(t: &TextureIr, record: &[u8]) -> Option<AlphaLevels> {
    Some(first_level(&texture::record_levels(record)?, t.wrap_s, t.wrap_t))
}

fn first_level(levels: &[(u32, u32, Vec<[u8; 4]>)], wrap_s: u8, wrap_t: u8) -> AlphaLevels {
    AlphaLevels { levels: levels.iter().take(1).map(|(w, h, t)| (*w, *h, t.iter().map(|c| c[3]).collect())).collect(), wrap_s, wrap_t }
}

fn wrap(i: i64, n: u32, mode: u8) -> usize {
    let n = n as i64;
    (match mode {
        0 => i.clamp(0, n - 1),
        2 => {
            let p = i.rem_euclid(2 * n);
            if p < n { p } else { 2 * n - 1 - p }
        }
        _ => i.rem_euclid(n),
    }) as usize
}

/// A micro-triangle's state over UV triangle `uv`: every texel a bilinear lookup inside its bounds can read, of
/// every texture.
pub fn micro_state(uv: [[f64; 2]; 3], textures: &[AlphaLevels], passes: &[bool; 256]) -> u8 {
    let (mut all_pass, mut all_fail) = (true, true);
    let lo = [uv[0][0].min(uv[1][0]).min(uv[2][0]), uv[0][1].min(uv[1][1]).min(uv[2][1])];
    let hi = [uv[0][0].max(uv[1][0]).max(uv[2][0]), uv[0][1].max(uv[1][1]).max(uv[2][1])];
    if !(lo[0].is_finite() && lo[1].is_finite() && hi[0].is_finite() && hi[1].is_finite()) {
        return UNKNOWN_OPAQUE;
    }
    for t in textures {
        for (w, h, alpha) in &t.levels {
            let (wf, hf) = (*w as f64, *h as f64);
            // A bilinear lookup at p reads the texels whose centres are within one texel of p (rt_omm.hlsl low/top).
            let (x0, x1) = ((lo[0] * wf - 0.5).floor() as i64, (hi[0] * wf - 0.5).floor() as i64 + 1);
            let (y0, y1) = ((lo[1] * hf - 0.5).floor() as i64, (hi[1] * hf - 0.5).floor() as i64 + 1);
            if ((x1 - x0 + 1) as f64) * ((y1 - y0 + 1) as f64) > MOST_TEXELS {
                return UNKNOWN_OPAQUE;
            }
            for y in y0..=y1 {
                let row = wrap(y, *h, t.wrap_t) * *w as usize;
                for x in x0..=x1 {
                    if passes[alpha[row + wrap(x, *w, t.wrap_s)] as usize] {
                        all_fail = false;
                    } else {
                        all_pass = false;
                    }
                    if !all_pass && !all_fail {
                        return UNKNOWN_OPAQUE;
                    }
                }
            }
        }
    }
    if all_pass {
        OPAQUE
    } else if all_fail {
        TRANSPARENT
    } else {
        UNKNOWN_OPAQUE
    }
}

/// A triangle's 64 bytes of states, its corners' coordinates `c`.
pub fn bake_triangle(c: [[f32; 2]; 3], textures: &[AlphaLevels], passes: &[bool; 256]) -> [u8; STATE_BYTES] {
    let mut out = [0u8; STATE_BYTES];
    let at = |b: [f64; 2]| -> [f64; 2] {
        let w0 = 1.0 - b[0] - b[1];
        [c[0][0] as f64 * w0 + c[1][0] as f64 * b[0] + c[2][0] as f64 * b[1], c[0][1] as f64 * w0 + c[1][1] as f64 * b[0] + c[2][1] as f64 * b[1]]
    };
    for m in 0..MICRO as u32 {
        let corners = micro_corners(m);
        let state = micro_state([at(corners[0]), at(corners[1]), at(corners[2])], textures, passes);
        let centre = [(corners[0][0] + corners[1][0] + corners[2][0]) / 3.0, (corners[0][1] + corners[1][1] + corners[2][1]) / 3.0];
        let i = micro_index(centre[0] as f32, centre[1] as f32, LEVEL) as usize;
        out[i / 4] |= state << ((i % 4) * 2);
    }
    out
}

/// A micromap in the runtime's layout (see the module's note) for `triangles` triangles of states.
pub struct Micromap {
    pub bytes: Vec<u8>,
    pub triangles: u32,
    pub triangles_at: u32,
    pub indices_at: u32,
}

pub fn layout(states: &[[u8; STATE_BYTES]]) -> Micromap {
    let n = states.len();
    let triangles_at = (n * STATE_BYTES).div_ceil(256) * 256;
    let indices_at = (triangles_at + n * 8).div_ceil(256) * 256;
    let mut bytes = vec![0u8; indices_at + n * 4];
    for (i, s) in states.iter().enumerate() {
        bytes[i * STATE_BYTES..(i + 1) * STATE_BYTES].copy_from_slice(s);
        let d = triangles_at + i * 8;
        bytes[d..d + 4].copy_from_slice(&((i * STATE_BYTES) as u32).to_le_bytes());
        bytes[d + 4..d + 6].copy_from_slice(&(LEVEL as u16).to_le_bytes());
        bytes[d + 6..d + 8].copy_from_slice(&FORMAT_FOUR_STATE.to_le_bytes());
        let x = indices_at + i * 4;
        bytes[x..x + 4].copy_from_slice(&(i as u32).to_le_bytes());
    }
    Micromap { bytes, triangles: n as u32, triangles_at: triangles_at as u32, indices_at: indices_at as u32 }
}

/// The state of micro-triangle `index` (bird-curve order) of triangle `t` in a laid-out micromap.
pub fn state_of(map: &Micromap, t: u32, index: u32) -> u8 {
    let at = t as usize * STATE_BYTES + index as usize / 4;
    (map.bytes[at] >> ((index % 4) * 2)) & 3
}

/// The textures an archive's texture-pattern clips (BTP) swap into a material's slots: by the material's name as a clip
/// is bound to a model's (lower case), the model's textures its tracks name.
pub type Swaps = std::collections::HashMap<Vec<u8>, std::collections::BTreeSet<u32>>;

thread_local! {
    static ARCHIVE_SWAPS: std::cell::RefCell<Option<std::rc::Rc<Swaps>>> = const { std::cell::RefCell::new(None) };
}

/// While it lives, the archive whose members this thread cooks: what its clips swap. The game binds a model's clips from
/// its own archive, or a character's from one that holds its clips alone (shown_maps; leaves_and_cutouts_disc.rs checks
/// the disc for a swap the states miss). A clip that cannot be read leaves nothing known, and every texture of a model
/// counts, as outside any archive.
pub struct ArchiveSwaps(Option<std::rc::Rc<Swaps>>);

impl ArchiveSwaps {
    pub fn set(members: &[super::archive::Member]) -> ArchiveSwaps {
        // An archive inside another: the outer's clips stand too.
        let outer = ARCHIVE_SWAPS.with(|s| s.borrow().clone());
        ArchiveSwaps::known(swaps_of(members, outer.as_deref()))
    }

    /// The swaps themselves (None: not known).
    pub fn known(swaps: Option<Swaps>) -> ArchiveSwaps {
        ArchiveSwaps(ARCHIVE_SWAPS.with(|s| std::mem::replace(&mut *s.borrow_mut(), swaps.map(std::rc::Rc::new))))
    }
}

impl Drop for ArchiveSwaps {
    fn drop(&mut self) {
        ARCHIVE_SWAPS.with(|s| *s.borrow_mut() = self.0.take());
    }
}

pub fn swaps_of(members: &[super::archive::Member], outer: Option<&Swaps>) -> Option<Swaps> {
    let mut swaps = outer.cloned().unwrap_or_default();
    for member in members.iter().filter(|m| m.path.to_ascii_lowercase().ends_with(".btp")) {
        let expanded = if super::archive::is_compressed(&member.bytes) { Some(super::archive::expand(&member.bytes).ok()?) } else { None };
        let clip = super::clip::read(expanded.as_ref().unwrap_or(&member.bytes)).ok()?;
        for target in &clip.targets {
            swaps.entry(target.name.to_ascii_lowercase()).or_default().extend(clip.indices.iter().copied());
        }
    }
    Some(swaps)
}

/// The textures slot `slot` of material `m` can show, of the model's `textures` (`materials` its materials): its own, those
/// its archive's clips swap in, and those no material of the model names and no clip of the archive swaps in. A model
/// carries such a map for a swap from elsewhere (the player's blinks: MarioAnime.arc's clips and the game's code), and which
/// slot takes it is not known here. All of them where no archive is being cooked. None (empty) where the slot
/// names no texture of the model.
pub fn shown_maps(m: &MaterialIr, slot: u8, materials: &[MaterialIr], textures: &[AlphaLevels]) -> Vec<AlphaLevels> {
    let Some(own) = m.textures.get(slot as usize).and_then(|t| textures.get(*t as usize)) else { return Vec::new() };
    ARCHIVE_SWAPS.with(|s| match &*s.borrow() {
        None => textures.to_vec(),
        Some(swaps) => {
            let named: std::collections::BTreeSet<u32> = materials.iter().flat_map(|m| &m.textures).chain(swaps.values().flatten()).copied().collect();
            let swapped = swaps.get(&m.name.as_bytes().to_ascii_lowercase()).into_iter().flatten().copied();
            let others = swapped.chain((0..textures.len() as u32).filter(|t| !named.contains(t)));
            std::iter::once(own).chain(others.filter_map(|t| textures.get(t as usize))).cloned().collect()
        }
    })
}

/// Every texture of the model as micromaps read it; None when one cannot be read (then none is baked).
pub fn model_textures(ir: &ModelIr, records: &[Vec<u8>]) -> Option<Vec<AlphaLevels>> {
    ir.textures.iter().map(|t| records.get(t.record).and_then(|r| alpha_levels(t, r))).collect()
}

/// A mesh's micromap over the triangles of `indices` (its plain or refined list), the coordinate the test's map reads
/// being `coord`.
pub fn bake_mesh(m: &MeshStreams, indices: &[u32], coord: usize, textures: &[AlphaLevels], passes: &[bool; 256]) -> Micromap {
    let states: Vec<[u8; STATE_BYTES]> = indices
        .chunks_exact(3)
        .map(|t| {
            let c = [m.coord(t[0] as usize, coord), m.coord(t[1] as usize, coord), m.coord(t[2] as usize, coord)];
            bake_triangle(c, textures, passes)
        })
        .collect();
    layout(&states)
}

/// The parity check (G-13): every micro-triangle sampled densely (`samples` points a side, inside it), each sample
/// looked up bilinearly at every level of every texture as the ray's test does; an OPAQUE micro-triangle must pass at
/// every sample, a TRANSPARENT one fail at every sample. Returns the micro-triangles that disagree.
pub fn parity_failures(map: &Micromap, m: &MeshStreams, indices: &[u32], coord: usize, textures: &[AlphaLevels], passes: &[bool; 256], samples: u32) -> u64 {
    let mut failures = 0u64;
    for (ti, t) in indices.chunks_exact(3).enumerate() {
        let c = [m.coord(t[0] as usize, coord), m.coord(t[1] as usize, coord), m.coord(t[2] as usize, coord)];
        for mi in 0..MICRO as u32 {
            let corners = micro_corners(mi);
            let centre = [(corners[0][0] + corners[1][0] + corners[2][0]) / 3.0, (corners[0][1] + corners[1][1] + corners[2][1]) / 3.0];
            let state = state_of(map, ti as u32, micro_index(centre[0] as f32, centre[1] as f32, LEVEL));
            if state != OPAQUE && state != TRANSPARENT {
                continue;
            }
            let mut bad = false;
            'points: for i in 0..=samples {
                for j in 0..=(samples - i) {
                    let (a, b) = (i as f64 / samples as f64, j as f64 / samples as f64);
                    let w = [1.0 - a - b, a, b];
                    let bary = [corners[0][0] * w[0] + corners[1][0] * w[1] + corners[2][0] * w[2], corners[0][1] * w[0] + corners[1][1] * w[1] + corners[2][1] * w[2]];
                    let w0 = 1.0 - bary[0] - bary[1];
                    let uv = [c[0][0] as f64 * w0 + c[1][0] as f64 * bary[0] + c[2][0] as f64 * bary[1], c[0][1] as f64 * w0 + c[1][1] as f64 * bary[0] + c[2][1] as f64 * bary[1]];
                    for tex in textures {
                        for (w, h, alpha) in &tex.levels {
                            let alpha = bilinear(alpha, *w, *h, tex.wrap_s, tex.wrap_t, uv);
                            // The test on the filtered alpha: the table holds 8-bit steps; the filtered value is
                            // judged by the step below and the step above agreeing, as the pass set is one threshold.
                            let (lo, hi) = (alpha.floor().clamp(0.0, 255.0) as usize, alpha.ceil().clamp(0.0, 255.0) as usize);
                            let pass_lo = passes[lo];
                            let pass_hi = passes[hi];
                            let pass = if pass_lo == pass_hi { Some(pass_lo) } else { None };
                            match (state, pass) {
                                (OPAQUE, Some(false)) | (TRANSPARENT, Some(true)) => {
                                    bad = true;
                                    break 'points;
                                }
                                (_, None) => {
                                    // Between two steps whose answers differ: a definite state there is wrong.
                                    bad = true;
                                    break 'points;
                                }
                                _ => {}
                            }
                        }
                    }
                }
            }
            if bad {
                failures += 1;
            }
        }
    }
    failures
}

fn bilinear(alpha: &[u8], w: u32, h: u32, wrap_s: u8, wrap_t: u8, uv: [f64; 2]) -> f64 {
    let (x, y) = (uv[0] * w as f64 - 0.5, uv[1] * h as f64 - 0.5);
    let (x0, y0) = (x.floor(), y.floor());
    let (fx, fy) = (x - x0, y - y0);
    let at = |dx: i64, dy: i64| -> f64 { alpha[wrap(y0 as i64 + dy, h, wrap_t) * w as usize + wrap(x0 as i64 + dx, w, wrap_s)] as f64 };
    let top = at(0, 0) * (1.0 - fx) + at(1, 0) * fx;
    let bottom = at(0, 1) * (1.0 - fx) + at(1, 1) * fx;
    top * (1.0 - fy) + bottom * fy
}

/// RTOM's record for one mesh: where its plain-form and refined-form micromaps lie in the section (0 size: none).
pub const RTOM_BYTES: usize = 32;

/// What the model's micromaps hold, for the census.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct OmmStats {
    pub meshes: u64,
    pub triangles: u64,
    pub opaque: u64,
    pub transparent: u64,
    pub unknown: u64,
    pub bytes: u64,
}

/// RTOM, for the tracer and optional: a record a mesh (RTOM_BYTES: plain micromap's offset in the section, its size,
/// its triangles_at, its indices_at; the refined form's the same), then the micromaps, each starting on a multiple of
/// 256 within the section. A mesh with none has a zero record. None when no mesh has one.
pub fn rtom_section(ir: &ModelIr, meshes: &[MeshStreams], opacity: &[Option<MaterialOpacity>], records: &[Vec<u8>], stats: &mut OmmStats) -> Option<Vec<u8>> {
    let mut maps: Vec<[Option<Micromap>; 2]> = Vec::with_capacity(meshes.len());
    let mut textures: Option<Option<Vec<AlphaLevels>>> = None;
    for (shape, m) in ir.shapes.iter().zip(meshes) {
        let mut forms: [Option<Micromap>; 2] = [None, None];
        let material = ir.materials.get(shape.material as usize); // none for a shape of no material
        let cutout = material.zip(opacity.get(shape.material as usize).and_then(Option::as_ref));
        if let Some((material, test)) = cutout.and_then(|(m, o)| Some((m, opacity_symbolic::ray_test(m, o)?))) {
            let coord = test.coord as usize;
            if m.single_matrix != NONE && m.has_coord(coord) {
                let tex = textures.get_or_insert_with(|| model_textures(ir, records));
                let shown = tex.as_ref().map(|t| shown_maps(material, test.slot, &ir.materials, t)).unwrap_or_default();
                if !shown.is_empty() {
                    forms[0] = Some(bake_mesh(m, &m.indices, coord, &shown, &test.passes));
                    if !m.refined_indices.is_empty() {
                        forms[1] = Some(bake_mesh(m, &m.refined_indices, coord, &shown, &test.passes));
                    }
                }
            }
        }
        maps.push(forms);
    }
    if maps.iter().all(|f| f[0].is_none()) {
        return None;
    }
    let head = (meshes.len() * RTOM_BYTES).div_ceil(256) * 256;
    let mut out = vec![0u8; head];
    for (i, forms) in maps.iter().enumerate() {
        if forms[0].is_some() {
            stats.meshes += 1;
        }
        for (k, map) in forms.iter().enumerate() {
            let Some(map) = map else { continue };
            let at = out.len().div_ceil(256) * 256;
            out.resize(at, 0);
            out.extend_from_slice(&map.bytes);
            let r = i * RTOM_BYTES + k * 16;
            for (j, v) in [at as u32, map.bytes.len() as u32, map.triangles_at, map.indices_at].iter().enumerate() {
                out[r + j * 4..r + j * 4 + 4].copy_from_slice(&v.to_le_bytes());
            }
            stats.triangles += u64::from(map.triangles);
            for t in 0..map.triangles {
                for s in 0..MICRO as u32 {
                    match state_of(map, t, s) {
                        OPAQUE => stats.opaque += 1,
                        TRANSPARENT => stats.transparent += 1,
                        _ => stats.unknown += 1,
                    }
                }
            }
        }
    }
    stats.bytes += out.len() as u64;
    Some(out)
}

/// Whether the UV triangle is degenerate (no area): its micro-triangles are all one point.
pub fn degenerate(c: [[f32; 2]; 3]) -> bool {
    convex_hull(c.iter().map(|p| [p[0] as f64, p[1] as f64]).collect()).len() < 3
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Every micro-triangle has its own index, and every index 0..256 is used once (the bird curve is a bijection).
    #[test]
    fn the_bird_curve_numbers_every_micro_triangle_once() {
        let mut seen = vec![false; MICRO];
        for m in 0..MICRO as u32 {
            let c = micro_corners(m);
            let centre = [(c[0][0] + c[1][0] + c[2][0]) / 3.0, (c[0][1] + c[1][1] + c[2][1]) / 3.0];
            let i = micro_index(centre[0] as f32, centre[1] as f32, LEVEL) as usize;
            assert!(!seen[i], "index {i} twice");
            seen[i] = true;
        }
        assert!(seen.iter().all(|&s| s));
        // The reference's first values: the corner micro-triangle at the first corner is 0.
        assert_eq!(micro_index(0.01, 0.01, LEVEL), 0);
    }

    fn ramp() -> AlphaLevels {
        // 256 wide, 4 high: alpha rises one step a texel along u (a band of 16 steps spans a micro-triangle); level 1
        // (128x2) the same ramp at two steps a texel.
        let level = |w: u32, h: u32| (w, h, (0..w * h).map(|i| (((i % w) as f64 + 0.5) / w as f64 * 255.0) as u8).collect::<Vec<u8>>());
        AlphaLevels { levels: vec![level(256, 4), level(128, 2)], wrap_s: 0, wrap_t: 0 }
    }

    fn threshold(t: u8) -> [bool; 256] {
        let mut p = [false; 256];
        for (a, x) in p.iter_mut().enumerate() {
            *x = a >= t as usize;
        }
        p
    }

    fn quad_mesh() -> MeshStreams {
        let mut m = MeshStreams { coordinates: vec![true], ..Default::default() };
        for uv in [[0.0f32, 0.0], [1.0, 0.0], [1.0, 1.0], [0.0, 1.0]] {
            m.positions.push([uv[0], uv[1], 0.0]);
            m.coords.push(uv);
        }
        m.indices = vec![0, 1, 2, 0, 2, 3];
        m
    }

    /// A slot counts its own map and those its archive's clips swap in; every map of the model where no archive is known.
    #[test]
    fn a_slot_counts_the_maps_it_can_show() {
        let map = |a: u8| AlphaLevels { levels: vec![(1, 1, vec![a])], wrap_s: 1, wrap_t: 1 };
        let maps = [map(10), map(20), map(30), map(40)];
        let mut leaf = super::super::model_ir::plain_material("Leaf_v", [255; 4], Some(1), false, Some(128), true);
        leaf.textures = vec![1];
        let mut bark = super::super::model_ir::plain_material("Bark_v", [255; 4], Some(1), false, None, true);
        bark.textures = vec![0, 2];
        let plain = bark.clone();
        let of = |m: &MaterialIr, others: &[MaterialIr]| shown_maps(m, 0, others, &maps).iter().map(|t| t.levels[0].2[0]).collect::<Vec<u8>>();
        let seen = |m: &MaterialIr| of(m, &[m.clone(), plain.clone()]);
        assert_eq!(seen(&leaf), [10, 20, 30, 40], "no archive: all of them");
        {
            let _archive = ArchiveSwaps::known(Some(Swaps::from([(b"leaf_v".to_vec(), [3u32].into())])));
            assert_eq!(seen(&leaf), [20, 40], "its own and the one swapped in");
            leaf.name = "Ground_v".into();
            assert_eq!(seen(&leaf), [20], "a material no clip names: its own");
            {
                let _still = ArchiveSwaps::known(Some(Swaps::default()));
                assert_eq!(seen(&leaf), [20, 40], "a map nothing here names is another archive's clip's to swap in");
                bark.textures = vec![0, 2, 3];
                assert_eq!(of(&leaf, &[leaf.clone(), bark.clone()]), [20], "one a material names is that material's");
            }
            {
                let _unread = ArchiveSwaps::known(None);
                assert_eq!(seen(&leaf), [10, 20, 30, 40], "a clip that cannot be read: all of them");
            }
            assert_eq!(seen(&leaf), [20], "and the archive's again after it");
            leaf.textures = vec![NONE];
            assert!(seen(&leaf).is_empty(), "a slot with no map has no states");
        }
        assert_eq!(ARCHIVE_SWAPS.with(|s| s.borrow().is_none()), true);
    }

    /// The ray's test reads the first level: a hole there is transparent though the last level, the map's mean, passes,
    /// and a leaf opaque there though it fails.
    #[test]
    fn the_states_are_the_first_levels() {
        let (w, h) = (64u32, 64u32);
        let first: Vec<[u8; 4]> = (0..w * h).map(|i| [0, 0, 0, if i % w < w / 2 { 255 } else { 0 }]).collect();
        let passes = std::array::from_fn(|a| a >= 128);
        let hole = [[0.6, 0.1], [0.9, 0.1], [0.6, 0.9]];
        let leaf = [[0.1, 0.1], [0.4, 0.1], [0.1, 0.9]];
        for mean in [255u8, 0] {
            let tex = vec![first_level(&[(w, h, first.clone()), (1, 1, vec![[0, 0, 0, mean]])], 1, 1)];
            assert!(bake_triangle(hole, &tex, &passes).iter().all(|b| *b == 0), "the hole, the last level {mean}");
            assert!(bake_triangle(leaf, &tex, &passes).iter().all(|b| *b == 0x55), "the leaf, the last level {mean}");
        }
        // Planted: with the last level counted, no hole is decided.
        let all = AlphaLevels { levels: vec![(w, h, first.iter().map(|c| c[3]).collect()), (1, 1, vec![255])], wrap_s: 1, wrap_t: 1 };
        assert!(bake_triangle(hole, &[all], &passes).iter().all(|b| *b == 0xFF));
    }

    #[test]
    fn states_are_opaque_left_of_nothing_and_transparent_right_and_pass_the_parity_check() {
        let tex = vec![ramp()];
        let passes = threshold(128);
        let m = quad_mesh();
        let map = bake_mesh(&m, &m.indices, 0, &tex, &passes);
        assert_eq!((map.triangles, map.triangles_at % 256, map.indices_at % 256), (2, 0, 0));
        let (mut opaque, mut transparent) = (0, 0);
        for t in 0..2 {
            for s in 0..MICRO as u32 {
                match state_of(&map, t, s) {
                    OPAQUE => opaque += 1,
                    TRANSPARENT => transparent += 1,
                    _ => {}
                }
            }
        }
        assert!(opaque > 100 && transparent > 100, "{opaque} opaque, {transparent} transparent");
        assert_eq!(parity_failures(&map, &m, &m.indices, 0, &tex, &passes, 8), 0);
        // The descriptor and index of triangle 1.
        let d = map.triangles_at as usize + 8;
        assert_eq!(u32::from_le_bytes(map.bytes[d..d + 4].try_into().unwrap()), 64);
        assert_eq!(u16::from_le_bytes(map.bytes[d + 4..d + 6].try_into().unwrap()), 4);
        assert_eq!(u16::from_le_bytes(map.bytes[d + 6..d + 8].try_into().unwrap()), 2);
        let x = map.indices_at as usize + 4;
        assert_eq!(u32::from_le_bytes(map.bytes[x..x + 4].try_into().unwrap()), 1);
    }

    /// The planted fault: the baker's reference raised by 16 steps marks a region the ray's test passes (alpha 136,
    /// above 128 and below 144) as transparent, and the parity check refuses it; the honest bake passes the check.
    #[test]
    fn a_reference_sixteen_steps_high_fails_the_parity_check() {
        let (w, h) = (64u32, 64u32);
        let block: Vec<u8> = (0..w * h).map(|i| if (16..48).contains(&(i % w)) { 136 } else { 0 }).collect();
        let tex = vec![AlphaLevels { levels: vec![(w, h, block)], wrap_s: 0, wrap_t: 0 }];
        let m = quad_mesh();
        let honest = bake_mesh(&m, &m.indices, 0, &tex, &threshold(128));
        assert_eq!(parity_failures(&honest, &m, &m.indices, 0, &tex, &threshold(128), 8), 0);
        let planted = bake_mesh(&m, &m.indices, 0, &tex, &threshold(128 + 16));
        let failures = parity_failures(&planted, &m, &m.indices, 0, &tex, &threshold(128), 8);
        assert!(failures > 0, "ref+16 must fail the parity check");
    }
}
