//! The curved Mii heads of the US disc's own parts (cook/mii_parts.rs): what each kind of shape became, and that a
//! head's parts still lie on one another as they did: the mask (the drawn face) over the face it is laid on, with no
//! more of it under the skin than the disc's own flat pieces have.
//!
//! Run: NEBULA_DISC_ISO=<US disc> cargo test --release -p nebula-import --test mii_parts_disc -- --ignored --nocapture

mod disc;

use nebula_import::cook::{self, archive, mii_parts};

type V = [f32; 3];
const KINDS: [&str; 9] = ["nose", "forehead", "face line", "hair", "cap", "beard", "nose line", "mask", "glasses"];

fn parts_file() -> Option<Vec<u8>> {
    let path = disc::disc_path()?;
    let mut partition = nebula_import::Partition::open(&path).unwrap();
    let mut found = None;
    partition
        .read_files(|system, read| {
            for f in &cook::pak_files(system.fst())? {
                if !f.path.to_ascii_lowercase().ends_with("miifacedatabase.arc") {
                    continue;
                }
                let mut bytes = read(f)?;
                if archive::is_compressed(&bytes) {
                    bytes = archive::expand(&bytes)?;
                }
                for m in archive::members(&bytes)? {
                    if mii_parts::is_source(&m.path) {
                        found = Some(if archive::is_compressed(&m.bytes) { archive::expand(&m.bytes)? } else { m.bytes });
                    }
                }
            }
            Ok(())
        })
        .unwrap();
    found
}

fn sub(a: V, b: V) -> V {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}
fn dot(a: V, b: V) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}
fn cross(a: V, b: V) -> V {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

struct Mesh {
    vertices: Vec<[f32; 8]>,
    indices: Vec<u32>,
}

impl Mesh {
    fn at(&self, i: u32) -> V {
        let v = self.vertices[i as usize];
        [v[0], v[1], v[2]]
    }
    /// How far in front of the surface (toward +z, the way the face looks) the point is, where a line along z meets it.
    fn in_front(&self, p: V) -> Option<f32> {
        let mut nearest: Option<f32> = None;
        for t in self.indices.chunks_exact(3) {
            let (a, b, c) = (self.at(t[0]), self.at(t[1]), self.at(t[2]));
            let area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
            if area.abs() < 1e-6 {
                continue;
            }
            let u = ((p[0] - a[0]) * (c[1] - a[1]) - (p[1] - a[1]) * (c[0] - a[0])) / area;
            let v = ((b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])) / area;
            if u < 0.0 || v < 0.0 || u + v > 1.0 {
                continue;
            }
            let z = a[2] + u * (b[2] - a[2]) + v * (c[2] - a[2]);
            if nearest.map_or(true, |n: f32| (p[2] - z).abs() < n.abs()) {
                nearest = Some(p[2] - z);
            }
        }
        nearest
    }
    /// Points over its triangles: their middles and corners.
    fn samples(&self) -> Vec<V> {
        let mut out = Vec::new();
        for t in self.indices.chunks_exact(3) {
            let (a, b, c) = (self.at(t[0]), self.at(t[1]), self.at(t[2]));
            for w in [[1.0 / 3.0; 3], [0.6, 0.2, 0.2], [0.2, 0.6, 0.2], [0.2, 0.2, 0.6]] {
                out.push([0, 1, 2].map(|k| w[0] * a[k] + w[1] * b[k] + w[2] * c[k]));
            }
        }
        out
    }
}

/// The largest turn between a triangle's own plane and its corners' normals, and the largest between neighbours'.
fn steepest(m: &Mesh) -> f32 {
    let mut edges: std::collections::HashMap<([u32; 3], [u32; 3]), V> = Default::default();
    let mut worst = 1.0f32;
    for t in m.indices.chunks_exact(3) {
        let p = [m.at(t[0]), m.at(t[1]), m.at(t[2])];
        let n = cross(sub(p[1], p[0]), sub(p[2], p[0]));
        let l = dot(n, n).sqrt();
        if l < 1e-6 {
            continue;
        }
        let n = [n[0] / l, n[1] / l, n[2] / l];
        for k in 0..3 {
            let (a, b) = (p[k].map(f32::to_bits), p[(k + 1) % 3].map(f32::to_bits));
            if let Some(o) = edges.insert(if a < b { (a, b) } else { (b, a) }, n) {
                worst = worst.min(dot(o, n));
            }
        }
    }
    worst.clamp(-1.0, 1.0).acos().to_degrees()
}

#[test]
#[ignore = "needs the US disc (NEBULA_DISC_ISO, default D:/NebulaWork/testimg/SMG-rebuilt.iso); run with --release"]
fn the_discs_heads_are_curved_and_their_faces_lie_on_them() {
    let Some(source) = parts_file() else { return };
    let mut failures: Vec<String> = Vec::new();
    let mut meshes: Vec<Vec<Option<(Mesh, Mesh)>>> = Vec::new();
    for (kind, name) in KINDS.iter().enumerate() {
        let (mut plain, mut curved, mut files, mut most) = (0usize, 0usize, 0, 0usize);
        let (mut turn, mut turn_after) = (0.0f32, 0.0f32);
        let mut list = Vec::new();
        for shape in mii_parts::source_shapes(&source, kind).unwrap() {
            let Some((vertices, indices)) = shape else {
                list.push(None);
                continue;
            };
            let before = Mesh { vertices, indices };
            let (vertices, indices) = mii_parts::curved(&before.vertices, &before.indices).unwrap();
            let after = Mesh { vertices, indices };
            files += 1;
            plain += before.indices.len() / 3;
            curved += after.indices.len() / 3;
            most = most.max(after.indices.len() / 3);
            turn = turn.max(steepest(&before));
            turn_after = turn_after.max(steepest(&after));
            if after.vertices.iter().flatten().any(|v| !v.is_finite()) {
                failures.push(format!("{name}: a value that is no number"));
            }
            list.push(Some((before, after)));
        }
        eprintln!("{name}: {files} files, {plain} triangles to {curved}, {most} at most in one; the sharpest edge {turn:.1} to {turn_after:.1} degrees");
        meshes.push(list);
    }
    // The mask over its face.
    let gaps = |over: &Mesh, under: &Mesh| {
        let g: Vec<f32> = over.samples().into_iter().filter_map(|p| under.in_front(p)).collect();
        (g.iter().copied().fold(f32::MAX, f32::min), g.iter().filter(|d| **d < 0.0).count())
    };
    for (i, (face, mask)) in meshes[2].iter().zip(&meshes[7]).enumerate() {
        let (Some((face0, face1)), Some((mask0, mask1))) = (face, mask) else { continue };
        let mut lifted = Mesh { vertices: mask1.vertices.clone(), indices: mask1.indices.clone() };
        mii_parts::lift(&mut lifted.vertices, &lifted.indices, &face1.vertices, &face1.indices);
        let moved = lifted.vertices.iter().zip(&mask1.vertices).map(|(a, b)| dot(sub([a[0], a[1], a[2]], [b[0], b[1], b[2]]), sub([a[0], a[1], a[2]], [b[0], b[1], b[2]])).sqrt()).fold(0.0, f32::max);
        let (b, a, l) = (gaps(mask0, face0), gaps(mask1, face1), gaps(&lifted, face1));
        eprintln!("face {i}: the mask {:.3} before the face at least as the disc has it, {:.3} curved, {:.3} lifted ({moved:.3} at most)", b.0, a.0, l.0);
        if l.1 != 0 || l.0 < 0.1 || moved > 1.0 {
            failures.push(format!("face {i}: the curved mask goes under the skin, or far from it"));
        }
    }
    // Whole heads from five sides, each hairstyle on each face: where a part shows that did not show there or beside it
    // before (a forehead through the hair, a nose line gone under the nose), and how many of the picture's points do.
    let place = |m: &Mesh, at: &[f32]| Mesh {
        vertices: m.vertices.iter().map(|v| [v[0] + at[0], v[1] + at[1], v[2] + at[2], v[3], v[4], v[5], v[6], v[7]]).collect(),
        indices: m.indices.clone(),
    };
    let places = mii_parts::face_places(&source).unwrap();
    let mut worst = (0.0f32, String::new());
    for style in 0..meshes[3].len() {
        let f = style % meshes[2].len();
        let Some(at) = places[f] else { continue };
        for view in 0..5 {
            let picture = |curved: bool| {
                let mut seen = vec![(f32::MIN, 0u8); SIDE * SIDE];
                let zero = [0.0; 3];
                let n = style % meshes[0].len();
                for (kind, file, to) in [(2, f, &zero[..]), (1, style, &at[6..9]), (3, style, &at[6..9]), (4, style, &at[6..9]), (0, n, &at[0..3]), (6, n, &at[0..3])] {
                    let Some(Some((before, after))) = meshes[kind].get(file) else { continue };
                    let colour = if kind == 1 { 3 } else { kind as u8 + 1 };  // the forehead and the face are one skin
                    draw(&place(if curved { after } else { before }, to), colour, view, &mut seen);
                }
                seen
            };
            let (before, after) = (picture(false), picture(true));
            let mut new = 0;
            for y in 0..SIDE {
                for x in 0..SIDE {
                    let id = after[y * SIDE + x].1;
                    let near = (y.saturating_sub(NEAR)..(y + NEAR + 1).min(SIDE)).any(|v| (x.saturating_sub(NEAR)..(x + NEAR + 1).min(SIDE)).any(|u| before[v * SIDE + u].1 == id));
                    new += usize::from(!near);
                }
            }
            let shown = before.iter().filter(|s| s.1 != 0).count().max(1);
            let share = new as f32 / shown as f32;
            if share > worst.0 {
                worst = (share, format!("hairstyle {style}, face {f}, side {view}"));
            }
            if share > 0.004 {
                failures.push(format!("hairstyle {style}, face {f}, side {view}: {:.2}% of the head shows a part that was not there", share * 100.0));
            }
        }
    }
    eprintln!("whole heads: at worst {:.3}% of a head shows a part that did not show there before ({})", worst.0 * 100.0, worst.1);
    assert!(failures.is_empty(), "{}", failures.join("\n"));
}

const SIDE: usize = 160;
/// A curved rim moves by a little: a part that shows within this many points of where it showed is where it was.
const NEAR: usize = 2;

/// The mesh's triangles that face the view, nearest first, into a picture of 110 units.
fn draw(m: &Mesh, id: u8, view: usize, seen: &mut [(f32, u8)]) {
    let turn = view as f32 * 45.0f32.to_radians();
    let (s, c) = turn.sin_cos();
    let scale = SIDE as f32 / 110.0;
    let to = |p: V| [(p[0] * c - p[2] * s) * scale + SIDE as f32 * 0.5, (70.0 - p[1]) * scale + 25.0, p[0] * s + p[2] * c];
    for t in m.indices.chunks_exact(3) {
        let (a, b, d) = (to(m.at(t[0])), to(m.at(t[1])), to(m.at(t[2])));
        let area = (b[0] - a[0]) * (d[1] - a[1]) - (b[1] - a[1]) * (d[0] - a[0]);
        if area.abs() < 1e-6 {
            continue;
        }
        let low = |k: usize| a[k].min(b[k]).min(d[k]).floor().max(0.0) as usize;
        let high = |k: usize| (a[k].max(b[k]).max(d[k]).ceil().max(0.0) as usize).min(SIDE - 1);
        for y in low(1)..=high(1) {
            for x in low(0)..=high(0) {
                let p = [x as f32 + 0.5, y as f32 + 0.5];
                let u = ((p[0] - a[0]) * (d[1] - a[1]) - (p[1] - a[1]) * (d[0] - a[0])) / area;
                let v = ((b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])) / area;
                if u < 0.0 || v < 0.0 || u + v > 1.0 {
                    continue;
                }
                let z = a[2] + u * (b[2] - a[2]) + v * (d[2] - a[2]);
                let at = &mut seen[y * SIDE + x];
                if z > at.0 {
                    *at = (z, id);
                }
            }
        }
    }
}
