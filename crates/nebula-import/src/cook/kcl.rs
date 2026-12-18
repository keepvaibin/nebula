//! Collision models (NCOL): a disc's KCL, or a model from a mod's triangles, in the one form the game reads
//! (KCollisionServer::setData). Indices are 32-bit: no limit of 65,536 points or prisms.
//!
//! Layout, little-endian:
//! - header (80 bytes): "NCOL", positions_at, positions, normals_at, normals, prisms_at, prisms, octree_at, lists_at, lists
//!   (words), thickness, the octree's low corner (3 floats), the x/y/z masks, the block width shift, the x and xy shifts;
//! - positions and normals: 3 floats each;
//! - prisms (28 bytes): height, then the position, face normal, three edge normals and attribute row (u32 each). Entry
//!   0 is zeros: lists name prisms from 1, a 0 ends a list;
//! - octree: u32 words. A word below 2^31 is the offset in words, from its block's first word, of a block of eight; a word
//!   with the top bit set is the index in the lists of a list's first word, which is not read (a list runs from the
//!   word after it to a 0).
//! - lists: u32 prism numbers.
//!
//! A prism is a triangle by one corner, its face normal, the outward normals of its three edges and its height from the
//! first corner to the far edge.

use anyhow::{bail, Context, Result};
use std::collections::{BTreeMap, BTreeSet};

pub const MAGIC: &[u8; 4] = b"NCOL";
const HEADER: usize = 80;

pub struct Triangle {
    pub corners: [[f32; 3]; 3],
    pub attribute: u16,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Prism {
    pub height: f32,
    pub position: u32,
    pub normal: u32,
    pub edges: [u32; 3],
    pub attribute: u32,
}

/// A collision model between its sources and NCOL. `prisms` are the real ones (the file's entries 1..).
#[derive(Debug, Default, PartialEq)]
pub struct Ncol {
    pub positions: Vec<[f32; 3]>,
    pub normals: Vec<[f32; 3]>,
    pub prisms: Vec<Prism>,
    pub octree: Vec<u32>,
    pub lists: Vec<u32>,
    pub thickness: f32,
    pub low: [f32; 3],
    pub masks: [u32; 3],
    pub shift: u32,
    pub x_shift: u32,
    pub xy_shift: u32,
}

fn be32(bytes: &[u8], at: usize) -> Result<u32> {
    let b = bytes.get(at..at + 4).context("past the collision file's end")?;
    Ok(u32::from_be_bytes([b[0], b[1], b[2], b[3]]))
}

fn be16(bytes: &[u8], at: usize) -> Result<u32> {
    let b = bytes.get(at..at + 2).context("past the collision file's end")?;
    Ok(u32::from(u16::from_be_bytes([b[0], b[1]])))
}

fn bef(bytes: &[u8], at: usize) -> Result<f32> {
    Ok(f32::from_bits(be32(bytes, at)?))
}

fn le32(bytes: &[u8], at: usize) -> Result<u32> {
    let b = bytes.get(at..at + 4).context("past the collision file's end")?;
    Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}

/// The disc's octree walked (blocks and lists once each; a word may point at a block or list another reaches too).
struct DiscOctree {
    /// Block offset (bytes from the octree's start) -> its words' count.
    blocks: BTreeMap<usize, usize>,
    /// List offsets: each list's first unit, which is not read.
    lists: BTreeSet<usize>,
}

impl DiscOctree {
    fn walk(&mut self, bytes: &[u8], base: usize, block: usize, count: usize, depth: u32) -> Result<()> {
        if depth > 64 {
            bail!("an octree deeper than 64 levels at {block:#x}");
        }
        if self.blocks.insert(block, count).is_some() {
            return Ok(());
        }
        for i in 0..count {
            let word = be32(bytes, base + block + i * 4)?;
            if word & 0x8000_0000 == 0 {
                self.walk(bytes, base, block + word as usize, 8, depth + 1)?;
            } else {
                self.lists.insert(block + (word & 0x7FFF_FFFF) as usize);
            }
        }
        Ok(())
    }
}

impl Ncol {
    /// A disc's collision file (big-endian KCL).
    pub fn from_disc(bytes: &[u8]) -> Result<Ncol> {
        if bytes.len() < 0x38 {
            bail!("not a collision file");
        }
        let positions_at = be32(bytes, 0)? as usize;
        let normals_at = be32(bytes, 4)? as usize;
        let prisms_at = be32(bytes, 8)? as usize;
        let octree_at = be32(bytes, 0xC)? as usize;
        if !(positions_at <= normals_at && normals_at <= prisms_at + 0x10 && prisms_at + 0x10 <= octree_at && octree_at <= bytes.len()) {
            bail!("a collision file whose parts are out of order ({positions_at:#x} {normals_at:#x} {prisms_at:#x} {octree_at:#x})");
        }
        let vectors = |from: usize, to: usize| -> Result<Vec<[f32; 3]>> {
            (0..(to - from) / 12).map(|i| Ok([bef(bytes, from + i * 12)?, bef(bytes, from + i * 12 + 4)?, bef(bytes, from + i * 12 + 8)?])).collect()
        };
        // Prism 0 is not read: its 16 bytes are the normals' end.
        let positions = vectors(positions_at, normals_at)?;
        let normals = vectors(normals_at, prisms_at + 0x10)?;
        let mut prisms = Vec::with_capacity((octree_at - prisms_at - 0x10) / 0x10);
        let mut at = prisms_at + 0x10;
        while at + 0x10 <= octree_at {
            prisms.push(Prism {
                height: bef(bytes, at)?,
                position: be16(bytes, at + 4)?,
                normal: be16(bytes, at + 6)?,
                edges: [be16(bytes, at + 8)?, be16(bytes, at + 10)?, be16(bytes, at + 12)?],
                attribute: be16(bytes, at + 14)?,
            });
            at += 0x10;
        }
        let masks = [be32(bytes, 0x20)?, be32(bytes, 0x24)?, be32(bytes, 0x28)?];
        let shift = be32(bytes, 0x2C)?;
        let (x_shift, xy_shift) = (be32(bytes, 0x30)?, be32(bytes, 0x34)?);
        let roots = roots(masks, shift, x_shift, xy_shift);
        let mut disc = DiscOctree { blocks: BTreeMap::new(), lists: BTreeSet::new() };
        disc.walk(bytes, octree_at, 0, roots, 0)?;

        // Every walked word keeps its order: a block's children lie after it, so offsets stay above 0.
        let mut place: BTreeMap<usize, usize> = BTreeMap::new();
        for (&block, &count) in &disc.blocks {
            for i in 0..count {
                place.insert(block + i * 4, 0);
            }
        }
        for (rank, slot) in place.values_mut().enumerate() {
            *slot = rank;
        }
        let mut lists = Vec::new();
        let mut list_at: BTreeMap<usize, u32> = BTreeMap::new();
        for &list in &disc.lists {
            list_at.insert(list, lists.len() as u32);
            lists.push(0);
            let mut unit = list + 2;
            loop {
                let prism = be16(bytes, octree_at + unit)?;
                lists.push(prism);
                if prism == 0 {
                    break;
                }
                if prism as usize > prisms.len() {
                    bail!("an octree list names prism {prism} of {}", prisms.len());
                }
                unit += 2;
            }
        }
        let mut octree = vec![0u32; place.len()];
        for (&block, &count) in &disc.blocks {
            for i in 0..count {
                let word = be32(bytes, octree_at + block + i * 4)?;
                octree[place[&(block + i * 4)]] = if word & 0x8000_0000 == 0 {
                    (place[&(block + word as usize)] - place[&block]) as u32
                } else {
                    0x8000_0000 | list_at[&(block + (word & 0x7FFF_FFFF) as usize)]
                };
            }
        }
        Ok(Ncol {
            positions,
            normals,
            prisms,
            octree,
            lists,
            thickness: bef(bytes, 0x10)?,
            low: [bef(bytes, 0x14)?, bef(bytes, 0x18)?, bef(bytes, 0x1C)?],
            masks,
            shift,
            x_shift,
            xy_shift,
        })
    }

    pub fn to_bytes(&self) -> Vec<u8> {
        let positions_at = HEADER;
        let normals_at = positions_at + 12 * self.positions.len();
        let prisms_at = normals_at + 12 * self.normals.len();
        let octree_at = prisms_at + 28 * (self.prisms.len() + 1);
        let lists_at = octree_at + 4 * self.octree.len();
        let mut out = Vec::with_capacity(lists_at + 4 * self.lists.len() + 32);
        out.extend_from_slice(MAGIC);
        for word in [
            positions_at,
            self.positions.len(),
            normals_at,
            self.normals.len(),
            prisms_at,
            self.prisms.len(),
            octree_at,
            lists_at,
            self.lists.len(),
        ] {
            out.extend_from_slice(&(word as u32).to_le_bytes());
        }
        for word in [self.thickness.to_bits(), self.low[0].to_bits(), self.low[1].to_bits(), self.low[2].to_bits()] {
            out.extend_from_slice(&word.to_le_bytes());
        }
        for word in [self.masks[0], self.masks[1], self.masks[2], self.shift, self.x_shift, self.xy_shift] {
            out.extend_from_slice(&word.to_le_bytes());
        }
        for v in self.positions.iter().chain(&self.normals) {
            for c in v {
                out.extend_from_slice(&c.to_le_bytes());
            }
        }
        for prism in std::iter::once(&Prism::default()).chain(&self.prisms) {
            out.extend_from_slice(&prism.height.to_le_bytes());
            for word in [prism.position, prism.normal, prism.edges[0], prism.edges[1], prism.edges[2], prism.attribute] {
                out.extend_from_slice(&word.to_le_bytes());
            }
        }
        for word in self.octree.iter().chain(&self.lists) {
            out.extend_from_slice(&word.to_le_bytes());
        }
        while out.len() % 32 != 0 {
            out.push(0);
        }
        out
    }

    /// A cooked model, read back (tests and proofs).
    pub fn from_ncol(bytes: &[u8]) -> Result<Ncol> {
        if !bytes.starts_with(MAGIC) {
            bail!("not a cooked collision model");
        }
        let w = |i: usize| le32(bytes, 4 * i);
        let f = |i: usize| -> Result<f32> { Ok(f32::from_bits(w(i)?)) };
        let vectors = |at: usize, count: usize| -> Result<Vec<[f32; 3]>> {
            (0..count)
                .map(|i| {
                    let v = |k: usize| -> Result<f32> { Ok(f32::from_bits(le32(bytes, at + i * 12 + k * 4)?)) };
                    Ok([v(0)?, v(1)?, v(2)?])
                })
                .collect()
        };
        let words = |at: usize, count: usize| -> Result<Vec<u32>> { (0..count).map(|i| le32(bytes, at + 4 * i)).collect() };
        let (prisms_at, prism_count, octree_at, lists_at) = (w(5)? as usize, w(6)? as usize, w(7)? as usize, w(8)? as usize);
        if lists_at < octree_at {
            bail!("a cooked collision model whose lists come before its octree");
        }
        let prisms = (1..=prism_count)
            .map(|p| {
                let at = prisms_at + 28 * p;
                Ok(Prism {
                    height: f32::from_bits(le32(bytes, at)?),
                    position: le32(bytes, at + 4)?,
                    normal: le32(bytes, at + 8)?,
                    edges: [le32(bytes, at + 12)?, le32(bytes, at + 16)?, le32(bytes, at + 20)?],
                    attribute: le32(bytes, at + 24)?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        Ok(Ncol {
            positions: vectors(w(1)? as usize, w(2)? as usize)?,
            normals: vectors(w(3)? as usize, w(4)? as usize)?,
            prisms,
            octree: words(octree_at, (lists_at - octree_at) / 4)?,
            lists: words(lists_at, w(9)? as usize)?,
            thickness: f(10)?,
            low: [f(11)?, f(12)?, f(13)?],
            masks: [w(14)?, w(15)?, w(16)?],
            shift: w(17)?,
            x_shift: w(18)?,
            xy_shift: w(19)?,
        })
    }
}

/// The root blocks' words: one when both shifts are -1 (a model the game moves), else a block a cell of the masks.
fn roots(masks: [u32; 3], shift: u32, x_shift: u32, xy_shift: u32) -> usize {
    if x_shift as i32 == -1 && xy_shift as i32 == -1 {
        return 1;
    }
    side(masks[0], shift).saturating_mul(side(masks[1], shift)).saturating_mul(side(masks[2], shift))
}

/// The cells along one axis: a coordinate the game takes has no bit of the mask (KCollision.cpp), so it is at most
/// !mask, and its cell at most !mask >> shift.
fn side(mask: u32, shift: u32) -> usize {
    (!mask).checked_shr(shift).unwrap_or(0) as usize + 1
}

impl Ncol {
    /// Everything the game reads of the model in place lies in it (M-168), as KCollisionServer::searchBlock and the
    /// checks after it walk it: the root slot of any coordinate inside the masks, each child block and every word of it,
    /// no deeper than the block shift goes, each list to its 0, each prism's vectors.
    pub fn verify(&self) -> Result<()> {
        let (vectors, normals, prisms) = (self.positions.len() as u64, self.normals.len() as u64, self.prisms.len() as u64);
        for (i, p) in self.prisms.iter().enumerate() {
            if u64::from(p.position) >= vectors || u64::from(p.normal) >= normals || p.edges.iter().any(|e| u64::from(*e) >= normals) {
                bail!("prism {} names a vector the model does not have", i + 1);
            }
        }
        if self.shift >= 32 {
            bail!("a block shift of {}", self.shift);
        }
        let roots = roots(self.masks, self.shift, self.x_shift, self.xy_shift);
        if roots > self.octree.len() {
            bail!("{roots} root blocks, {} octree words", self.octree.len());
        }
        if !(self.x_shift as i32 == -1 && self.xy_shift as i32 == -1) {
            // searchBlock's slot: (z << xy_shift) | (y << x_shift) | x, at most their sum.
            if self.x_shift >= 32 || self.xy_shift >= 32 {
                bail!("block shifts of {} and {}", self.x_shift, self.xy_shift);
            }
            let most = |mask: u32| side(mask, self.shift) as u64 - 1;
            let slot = (most(self.masks[2]) << self.xy_shift) + (most(self.masks[1]) << self.x_shift) + most(self.masks[0]);
            if slot >= roots as u64 {
                bail!("a root slot of {slot} past {roots} root blocks");
            }
        }
        // Each block once at the deepest level it is met at; each list once.
        let mut deepest: Vec<Option<u32>> = vec![None; self.octree.len()];
        let mut lists = vec![false; self.lists.len()];
        let mut stack = vec![(0usize, roots, 0u32)];
        while let Some((block, count, depth)) = stack.pop() {
            super::budget::steps(count as u64)?;
            for i in 0..count {
                let word = self.octree[block + i];
                if word & 0x8000_0000 == 0 {
                    let child = block + word as usize;
                    if word == 0 || child + 8 > self.octree.len() {
                        bail!("octree word {} names a block past the octree", block + i);
                    }
                    // Each level down takes one off the block shift, which a coordinate is shifted by.
                    if depth + 1 > self.shift {
                        bail!("an octree deeper than its block shift ({})", self.shift);
                    }
                    if deepest[child].map_or(true, |d| d < depth + 1) {
                        deepest[child] = Some(depth + 1);
                        stack.push((child, 8, depth + 1));
                    }
                } else {
                    let list = (word & 0x7FFF_FFFF) as usize;
                    if list >= self.lists.len() {
                        bail!("octree word {} names a list past the lists", block + i);
                    }
                    if std::mem::replace(&mut lists[list], true) {
                        continue;
                    }
                    let rest = &self.lists[list + 1..];
                    let end = rest.iter().position(|p| *p == 0).with_context(|| format!("list {list} without its end"))?;
                    if let Some(p) = rest[..end].iter().find(|p| u64::from(**p) > prisms) {
                        bail!("list {list} names prism {p} of {prisms}");
                    }
                }
            }
        }
        Ok(())
    }
}

/// A collision file cooked: a disc's KCL to NCOL, proved to reach the same prisms from every place (proof::walks_agree,
/// counted in `stats`); a cooked one (a mod's) only when it reads whole, writes back to the same bytes and everything
/// the game reads lies in it (M-168).
pub fn cook(bytes: &[u8], stats: &mut super::Stats) -> Result<Vec<u8>> {
    if bytes.starts_with(MAGIC) {
        let ncol = Ncol::from_ncol(bytes)?;
        if ncol.to_bytes() != bytes {
            bail!("a cooked collision model of another layout");
        }
        ncol.verify()?;
        return Ok(bytes.to_vec());
    }
    let ncol = Ncol::from_disc(bytes)?.to_bytes();
    stats.octree_leaves += proof::walks_agree(bytes, &ncol)?;
    stats.collision_models += 1;
    Ok(ncol)
}

/// `nebula-import collision-proof DISC`: every collision model of a disc image (the archives' KCL files) cooked and
/// proved as an import does, without writing anything: (models, octree leaves). The gate runs it on each disc.
pub fn prove_disc(input: &std::path::Path) -> Result<(u64, u64)> {
    let mut stats = super::Stats::default();
    super::programs::walk_files(input, &mut |name, bytes| {
        if name.to_ascii_lowercase().ends_with(".kcl") {
            cook(&bytes, &mut stats).with_context(|| format!("{name}: collision"))?;
        }
        Ok(())
    })?;
    if stats.collision_models == 0 {
        bail!("{}: no collision model found", input.display());
    }
    Ok((stats.collision_models, stats.octree_leaves))
}

fn sub(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
}

fn cross(a: [f32; 3], b: [f32; 3]) -> [f32; 3] {
    [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
}

fn dot(a: [f32; 3], b: [f32; 3]) -> f32 {
    a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
}

fn unit(a: [f32; 3]) -> Option<[f32; 3]> {
    let length = dot(a, a).sqrt();
    (length > 1e-6).then(|| [a[0] / length, a[1] / length, a[2] / length])
}

/// A table of unique vectors.
#[derive(Default)]
struct Pool {
    items: Vec<[f32; 3]>,
    seen: BTreeMap<[u32; 3], u32>,
}

impl Pool {
    fn add(&mut self, v: [f32; 3]) -> u32 {
        let key = [v[0].to_bits(), v[1].to_bits(), v[2].to_bits()];
        if let Some(found) = self.seen.get(&key) {
            return *found;
        }
        let index = self.items.len() as u32;
        self.items.push(v);
        self.seen.insert(key, index);
        index
    }
}

/// The block of the octree a point falls in, and what's in it.
enum Node {
    Leaf(Vec<u32>),
    Split(Box<[Node; 8]>),
}

// A block splits while it holds more than this, is wider than the smallest and its parts would hold less than it does.
const MOST_IN_BLOCK: usize = 24;
const SMALLEST_SHIFT: u32 = 4;
// The model's box is two to this many blocks along its longest side, whatever its shape: a flat floor's are as wide as it needs, not as
// thin as it is.
const ROOT_BITS: u32 = 2;
// The octree stops splitting here (words, its nodes' and its lists' together): what it holds then stays in wider blocks.
const MOST_OCTREE: usize = 4 << 20;
// A block's parts list its triangles at most this many times over, else it stays whole: past it its triangles run through
// it together (fins round one edge, a fan's spine), every smaller block along them would list them all again, and the
// lists grew as the triangles times the edge's length in smallest blocks (4000 fins on a 65536-unit edge: 1.66 GB).
const MOST_SPREAD: usize = 3;

struct Shape {
    corners: [[f32; 3]; 3],
    normal: [f32; 3],
    low: [f32; 3],
    high: [f32; 3],
}

fn touches(shape: &Shape, low: [f32; 3], width: f32, margin: f32) -> bool {
    for axis in 0..3 {
        if shape.high[axis] < low[axis] - margin || shape.low[axis] > low[axis] + width + margin {
            return false;
        }
    }
    // The box against the triangle's plane: its centre's distance, against how far its corners reach along the normal.
    let half = width * 0.5;
    let centre = [low[0] + half, low[1] + half, low[2] + half];
    let reach = half * (shape.normal[0].abs() + shape.normal[1].abs() + shape.normal[2].abs());
    dot(sub(centre, shape.corners[0]), shape.normal).abs() <= reach + margin
}

fn held_by(shapes: &[Shape], from: &[u32], low: [f32; 3], width: f32, margin: f32) -> Vec<u32> {
    from.iter().copied().filter(|p| touches(&shapes[*p as usize - 1], low, width, margin)).collect()
}

// Every leaf's list (its prisms and two bounds) is charged to `words` as it is made, so the octree's whole size is the
// budget's at most and past it only the lists of blocks begun before it ran out: their parts' at most MOST_SPREAD times
// their own, a block's each level down, whatever the triangles' shape.
fn leaf(inside: Vec<u32>, words: &mut usize) -> Node {
    *words += inside.len() + 2;
    Node::Leaf(inside)
}

fn build(shapes: &[Shape], inside: Vec<u32>, low: [f32; 3], shift: u32, margin: f32, words: &mut usize) -> Node {
    if inside.len() <= MOST_IN_BLOCK || shift <= SMALLEST_SHIFT || *words + inside.len() + 2 >= MOST_OCTREE {
        return leaf(inside, words);
    }
    let width = (1u32 << (shift - 1)) as f32;
    let at = |index: usize| {
        [
            low[0] + if index & 1 != 0 { width } else { 0.0 },
            low[1] + if index & 2 != 0 { width } else { 0.0 },
            low[2] + if index & 4 != 0 { width } else { 0.0 },
        ]
    };
    let held: [Vec<u32>; 8] = std::array::from_fn(|index| held_by(shapes, &inside, at(index), width, margin));
    // Triangles closer together than the margin reach every part alike: more blocks would find no fewer of them.
    if held.iter().all(|part| part.is_empty() || part.len() == inside.len()) && held.iter().filter(|part| !part.is_empty()).count() > 4 {
        return leaf(inside, words);
    }
    // Spread past MOST_SPREAD stops it only where the split also leaves one part with three quarters of the block or more
    // (Agent 1's review of 75854376d2): triangles round one edge or spine are in every part along it, so the split finds
    // no fewer of them; a mod's flat terrain whose mid-size triangles straddle the middle planes is spread as much but
    // its parts each hold far fewer, and it splits as it did. Stock stages keep the disc's own octree (Ncol::from_disc)
    // and never come here.
    let largest = held.iter().map(Vec::len).max().unwrap_or(0);
    if held.iter().map(Vec::len).sum::<usize>() > MOST_SPREAD * inside.len() && largest * 4 >= inside.len() * 3 {
        return leaf(inside, words);
    }
    *words += 8;
    let mut index = 0;
    Node::Split(Box::new(held.map(|part| {
        let node = build(shapes, part, at(index), shift - 1, margin, words);
        index += 1;
        node
    })))
}

/// A node's word, its blocks after the octree's end and its list after the lists'.
fn put_node(octree: &mut Vec<u32>, lists: &mut Vec<u32>, node: &Node, block: usize, slot: usize) {
    octree[slot] = match node {
        Node::Leaf(list) => {
            let at = lists.len() as u32;
            lists.push(0);
            lists.extend_from_slice(list);
            lists.push(0);
            at | 0x8000_0000
        }
        Node::Split(children) => {
            let at = octree.len();
            octree.resize(at + 8, 0);
            for (i, child) in children.iter().enumerate() {
                put_node(octree, lists, child, at, at + i);
            }
            (at - block) as u32
        }
    };
}

fn bits_for(extent: f32) -> u32 {
    let mut bits = 1;
    while ((1u64 << bits) as f32) < extent {
        bits += 1;
    }
    bits
}

/// How far behind a face the player still counts as hitting it.
const THICKNESS: f32 = 40.0;

/// A mod's collision model from its triangles.
pub fn from_triangles(triangles: &[Triangle]) -> Result<Vec<u8>> {
    let mut positions = Pool::default();
    let mut normals = Pool::default();
    let mut prisms: Vec<Prism> = Vec::new();
    let mut shapes: Vec<Shape> = Vec::new();
    for triangle in triangles {
        let [a, b, c] = triangle.corners;
        let Some(face) = unit(cross(sub(b, a), sub(c, a))) else {
            continue; // no area
        };
        // Outward from each edge: a to c, a to b, b to c.
        let (Some(edge1), Some(edge2), Some(edge3)) = (unit(cross(face, sub(c, a))), unit(cross(sub(b, a), face)), unit(cross(sub(c, b), face))) else {
            continue;
        };
        let height = dot(sub(b, a), edge3);
        if height <= 0.0 {
            continue;
        }
        prisms.push(Prism {
            height,
            position: positions.add(a),
            normal: normals.add(face),
            edges: [normals.add(edge1), normals.add(edge2), normals.add(edge3)],
            attribute: u32::from(triangle.attribute),
        });
        let low = [a[0].min(b[0]).min(c[0]), a[1].min(b[1]).min(c[1]), a[2].min(b[2]).min(c[2])];
        let high = [a[0].max(b[0]).max(c[0]), a[1].max(b[1]).max(c[1]), a[2].max(b[2]).max(c[2])];
        shapes.push(Shape { corners: triangle.corners, normal: face, low, high });
    }
    if prisms.is_empty() {
        return Err(super::refuse::refuse("Cook.Model.NoTriangles", &[]));
    }

    let mut low = [f32::MAX; 3];
    let mut high = [f32::MIN; 3];
    for shape in &shapes {
        for axis in 0..3 {
            low[axis] = low[axis].min(shape.low[axis]);
            high[axis] = high[axis].max(shape.high[axis]);
        }
    }
    let margin = THICKNESS;
    let origin = [(low[0] - margin * 2.0).floor(), (low[1] - margin * 2.0).floor(), (low[2] - margin * 2.0).floor()];
    let mut bits = [
        bits_for(high[0] + margin * 2.0 - origin[0] + 1.0),
        bits_for(high[1] + margin * 2.0 - origin[1] + 1.0),
        bits_for(high[2] + margin * 2.0 - origin[2] + 1.0),
    ];
    let shift = bits[0].max(bits[1]).max(bits[2]).saturating_sub(ROOT_BITS).max(SMALLEST_SHIFT);
    // The box is as tall as a block at least: a low room of it stays empty.
    bits = bits.map(|b| b.max(shift));
    let side = |axis: usize| 1usize << bits[axis].saturating_sub(shift);
    let every: Vec<u32> = (1..=prisms.len() as u32).collect();

    let roots = side(0) * side(1) * side(2);
    let mut octree = vec![0u32; roots];
    let mut lists = Vec::new();
    let mut slot = 0;
    let mut words = roots;
    for z in 0..side(2) {
        for y in 0..side(1) {
            for x in 0..side(0) {
                let width = (1u32 << shift) as f32;
                let at = [origin[0] + x as f32 * width, origin[1] + y as f32 * width, origin[2] + z as f32 * width];
                let node = build(&shapes, held_by(&shapes, &every, at, width, margin), at, shift, margin, &mut words);
                put_node(&mut octree, &mut lists, &node, 0, slot);
                slot += 1;
            }
        }
    }
    let mask = |bit_count: u32| !((1u32 << bit_count) - 1);
    Ok(Ncol {
        positions: positions.items,
        normals: normals.items,
        prisms,
        octree,
        lists,
        thickness: THICKNESS,
        low: origin,
        masks: [mask(bits[0]), mask(bits[1]), mask(bits[2])],
        shift,
        x_shift: bits[0].saturating_sub(shift),
        xy_shift: bits[0].saturating_sub(shift) + bits[1].saturating_sub(shift),
    }
    .to_bytes())
}

/// A walk of the octree from a root slot down a path of child slots: the prism numbers of the list it reaches.
fn ncol_list(ncol: &Ncol, root: usize, path: &[usize]) -> Option<Vec<u32>> {
    let mut block = 0usize;
    let mut word = *ncol.octree.get(root)?;
    for &child in path {
        if word & 0x8000_0000 != 0 {
            return None;
        }
        block += word as usize;
        word = *ncol.octree.get(block + child)?;
    }
    if word & 0x8000_0000 == 0 {
        return None;
    }
    let start = (word & 0x7FFF_FFFF) as usize + 1;
    let end = start + ncol.lists.get(start..)?.iter().position(|p| *p == 0)?;
    Some(ncol.lists[start..end].to_vec())
}

/// The disc's octree compared with the cooked one: every root and every path down reaches the same prisms, and the
/// arrays and scalars read the same. Every import runs it: the cook stops on a difference.
pub mod proof {
    use super::*;

    fn disc_list(bytes: &[u8], base: usize, root: usize, path: &[usize]) -> Result<Option<Vec<u32>>> {
        let mut block = 0usize;
        let mut word = be32(bytes, base + root * 4)?;
        for &child in path {
            if word & 0x8000_0000 != 0 {
                return Ok(None);
            }
            block += word as usize;
            word = be32(bytes, base + block + child * 4)?;
        }
        if word & 0x8000_0000 == 0 {
            return Ok(None);
        }
        let mut at = base + block + (word & 0x7FFF_FFFF) as usize + 2;
        let mut out = Vec::new();
        loop {
            let prism = be16(bytes, at)?;
            if prism == 0 {
                return Ok(Some(out));
            }
            out.push(prism);
            at += 2;
        }
    }

    fn descend(bytes: &[u8], base: usize, ncol: &Ncol, root: usize, path: &mut Vec<usize>, leaves: &mut u64) -> Result<()> {
        let old = disc_list(bytes, base, root, path)?;
        let new = ncol_list(ncol, root, path);
        if old != new {
            bail!("octree root {root} path {path:?}: KCL reaches {old:?}, NCOL {new:?}");
        }
        if old.is_some() {
            *leaves += 1;
            return Ok(());
        }
        if path.len() > 64 {
            bail!("octree deeper than 64 levels");
        }
        for child in 0..8 {
            path.push(child);
            descend(bytes, base, ncol, root, path, leaves)?;
            path.pop();
        }
        Ok(())
    }

    /// The leaves both octrees reach, the same; an error at the first place they differ.
    pub fn walks_agree(bytes: &[u8], cooked: &[u8]) -> Result<u64> {
        let ncol = Ncol::from_ncol(cooked)?;
        let disc = Ncol::from_disc(bytes)?;
        // By bytes: floats compared by their bits.
        if ncol.to_bytes() != cooked || disc.to_bytes() != cooked {
            bail!("NCOL reads back other than it was written");
        }
        let base = be32(bytes, 0xC)? as usize;
        let roots = ncol.octree.len().min(if ncol.x_shift as i32 == -1 && ncol.xy_shift as i32 == -1 {
            1
        } else {
            let side = |mask: u32| -> usize { (!mask).checked_shr(ncol.shift).unwrap_or(0) as usize + 1 };
            side(ncol.masks[0]) * side(ncol.masks[1]) * side(ncol.masks[2])
        });
        let mut leaves = 0;
        for root in 0..roots {
            descend(bytes, base, &ncol, root, &mut Vec::new(), &mut leaves)?;
        }
        Ok(leaves)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Agent 1's probe (12-17): n fins round one long edge, a "book". Every block along the edge held all n, split to the
    /// smallest and listed all n in each: 4000 fins on a 65536-unit edge wrote 1.66 GB. Bounded now, and every fin is
    /// still found from beside it.
    #[test]
    fn fins_round_one_edge_cost_what_their_triangles_do() {
        for (count, edge) in [(500usize, 8192.0f32), (4000, 65536.0)] {
            let fins: Vec<Triangle> = (0..count)
                .map(|i| {
                    let turn = std::f32::consts::TAU * i as f32 / count as f32;
                    let reach = edge * 0.25;
                    Triangle { corners: [[0.0, 0.0, 0.0], [edge, 0.0, 0.0], [edge * 0.5, reach * turn.cos(), reach * turn.sin()]], attribute: 0 }
                })
                .collect();
            let started = std::time::Instant::now();
            let file = from_triangles(&fins).unwrap();
            let seconds = started.elapsed().as_secs_f32();
            eprintln!("{count} fins, edge {edge}: {} bytes in {seconds:.2} s", file.len());
            assert!(file.len() <= 4 * (MOST_OCTREE + 64 * count) + (1 << 20), "{count} fins: {} bytes", file.len());
            let ncol = Ncol::from_ncol(&file).unwrap();
            for i in (0..count).step_by(count / 50) {
                let turn = std::f32::consts::TAU * i as f32 / count as f32;
                let out = edge * 0.12;
                let side = [-turn.sin() * 10.0, turn.cos() * 10.0];
                let point = [edge * 0.5, out * turn.cos() + side[0], out * turn.sin() + side[1]];
                let list = reached(&ncol, point).unwrap_or_default();
                assert!(list.contains(&(i as u32 + 1)), "fin {i} of {count} not listed beside it");
            }
        }
    }

    /// Agent 1's review (12-17): flat terrain whose mid-size triangles straddle a block's middle planes is spread past
    /// MOST_SPREAD too, but each part holds far fewer of them, so it splits on: no point's list is long. Triangles 300
    /// units across over a 6000-unit floor on the model's middle plane (every triangle in both halves up and down).
    #[test]
    fn flat_terrain_across_the_middle_planes_still_splits() {
        let (cells, size) = (20usize, 300.0f32);
        let mut floor = Vec::new();
        for i in 0..cells {
            for j in 0..cells {
                let (x, z) = (i as f32 * size + 7.0, j as f32 * size + 11.0);
                floor.push(Triangle { corners: [[x, 0.0, z], [x, 0.0, z + size], [x + size, 0.0, z]], attribute: 0 });
                floor.push(Triangle { corners: [[x + size, 0.0, z], [x, 0.0, z + size], [x + size, 0.0, z + size]], attribute: 0 });
            }
        }
        let ncol = Ncol::from_ncol(&from_triangles(&floor).unwrap()).unwrap();
        let mut longest = 0usize;
        for i in 0..cells {
            for j in 0..cells {
                let point = [i as f32 * size + 120.0, 30.0, j as f32 * size + 130.0];
                longest = longest.max(reached(&ncol, point).unwrap_or_default().len());
            }
        }
        eprintln!("flat terrain: longest list {longest} of {} triangles", floor.len());
        assert!(longest <= 48, "a point of flat terrain reaches {longest} triangles");
    }

    #[test]
    fn a_square_makes_a_model_the_game_can_walk() {
        let triangles = [
            Triangle { corners: [[0.0, 0.0, 0.0], [0.0, 0.0, 1000.0], [1000.0, 0.0, 0.0]], attribute: 0 },
            Triangle { corners: [[1000.0, 0.0, 0.0], [0.0, 0.0, 1000.0], [1000.0, 0.0, 1000.0]], attribute: 0 },
        ];
        let file = from_triangles(&triangles).unwrap();
        assert!(file.starts_with(MAGIC));
        let ncol = Ncol::from_ncol(&file).unwrap();
        assert_eq!(ncol.prisms.len(), 2);
        // A point above the middle: the walk reaches a list holding both.
        let (x, y, z) = (500u32 + 80, 80u32, 500u32 + 80);
        assert_eq!((x & ncol.masks[0], y & ncol.masks[1], z & ncol.masks[2]), (0, 0, 0));
        let root = (((z >> ncol.shift) << ncol.xy_shift) | ((y >> ncol.shift) << ncol.x_shift) | (x >> ncol.shift)) as usize;
        let mut path = Vec::new();
        let mut level = ncol.shift;
        while ncol_list(&ncol, root, &path).is_none() {
            level -= 1;
            path.push((((z >> level) & 1) << 2 | ((y >> level) & 1) << 1 | ((x >> level) & 1)) as usize);
        }
        let list = ncol_list(&ncol, root, &path).unwrap();
        assert!(list.contains(&1) || list.contains(&2));
    }

    /// The list a point of the world reaches, as the game's walk does: none outside the model's box.
    fn reached(ncol: &Ncol, point: [f32; 3]) -> Option<Vec<u32>> {
        let at: [i64; 3] = std::array::from_fn(|axis| (point[axis] - ncol.low[axis]).floor() as i64);
        if at.iter().zip(ncol.masks).any(|(v, mask)| *v < 0 || *v > i64::from(u32::MAX) || *v as u32 & mask != 0) {
            return None;
        }
        let [x, y, z] = at.map(|v| v as u32);
        let root = (((z >> ncol.shift) << ncol.xy_shift) | ((y >> ncol.shift) << ncol.x_shift) | (x >> ncol.shift)) as usize;
        let (mut path, mut level) = (Vec::new(), ncol.shift);
        loop {
            if let Some(list) = ncol_list(ncol, root, &path) {
                return Some(list);
            }
            level -= 1;
            path.push((((z >> level) & 1) << 2 | ((y >> level) & 1) << 1 | ((x >> level) & 1)) as usize);
        }
    }

    /// A rolling floor `side` units across of 2048 triangles, `rise` units high.
    fn floor(side: f32, rise: f32) -> Vec<Triangle> {
        let step = side / 32.0;
        let corner = |i: u32, j: u32| [i as f32 * step, rise * ((i * 7 + j * 13) % 5) as f32 / 4.0, j as f32 * step];
        (0..32)
            .flat_map(|i| (0..32).map(move |j| (i, j)))
            .flat_map(|(i, j)| {
                [[corner(i, j), corner(i, j + 1), corner(i + 1, j)], [corner(i + 1, j), corner(i, j + 1), corner(i + 1, j + 1)]]
                    .map(|corners| Triangle { corners, attribute: 0 })
            })
            .collect()
    }

    /// C-46: a ground costs what its triangles do, not its area, and every point near a triangle reaches it.
    #[test]
    fn a_wide_flat_ground_is_no_dearer_than_a_small_one() {
        let sizes: Vec<usize> = [5_000.0, 20_000.0, 320_000.0].into_iter().map(|side| from_triangles(&floor(side, 0.0)).unwrap().len()).collect();
        assert!(sizes.iter().all(|s| *s < 2 << 20), "{sizes:?}");
        assert!(sizes[2] < sizes[1] * 2, "{sizes:?}");
        for (side, rise) in [(320_000.0, 0.0), (320_000.0, 900.0), (8_000.0, 2_000.0), (600.0, 10.0)] {
            let triangles = floor(side, rise);
            let ncol = Ncol::from_ncol(&from_triangles(&triangles).unwrap()).unwrap();
            let shapes: Vec<Shape> = triangles
                .iter()
                .map(|t| {
                    let [a, b, c] = t.corners;
                    Shape {
                        corners: t.corners,
                        normal: unit(cross(sub(b, a), sub(c, a))).unwrap(),
                        low: std::array::from_fn(|n| a[n].min(b[n]).min(c[n])),
                        high: std::array::from_fn(|n| a[n].max(b[n]).max(c[n])),
                    }
                })
                .collect();
            let mut seed = 1u32;
            let mut next = || {
                seed = seed.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
                (seed >> 8) as f32 / 16_777_216.0
            };
            let mut near = 0;
            for _ in 0..10_000 {
                let point = [next() * side, next() * (rise + 78.0) - 39.0, next() * side];
                let list = reached(&ncol, point).expect("inside the model's box");
                for (n, shape) in shapes.iter().enumerate() {
                    if touches(shape, point, 0.0, THICKNESS - 1.0) {
                        near += 1;
                        assert!(list.contains(&(n as u32 + 1)), "{side} {rise}: {point:?} misses triangle {n}");
                    }
                }
            }
            assert!(near > 1_000, "{side} {rise}: {near}");
        }
    }

    /// Triangles piled closer than the margin split into no blocks that find no fewer of them.
    #[test]
    fn a_dense_heap_of_triangles_stays_small() {
        let heap: Vec<Triangle> = (0..4_000)
            .map(|n| {
                let (x, y, z) = ((n % 16) as f32, (n / 256) as f32, (n / 16 % 16) as f32);
                Triangle { corners: [[x, y, z], [x, y, z + 1.0], [x + 1.0, y, z]], attribute: 0 }
            })
            .collect();
        let file = from_triangles(&heap).unwrap();
        assert!(Ncol::from_ncol(&file).unwrap().octree.len() < 4096);
        assert!(file.len() < 4 << 20, "{}", file.len());
    }

    /// A disc KCL: two positions, normals, one prism, one root leaf list naming it.
    fn disc() -> Vec<u8> {
        let mut out = vec![0u8; 0x3C];
        let floats = |out: &mut Vec<u8>, v: &[f32]| v.iter().for_each(|f| out.extend_from_slice(&f.to_bits().to_be_bytes()));
        let positions_at = out.len();
        floats(&mut out, &[0.0, 0.0, 0.0, 1.0, 2.0, 3.0]);
        let normals_at = out.len();
        floats(&mut out, &[0.0, 1.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, -1.0, 0.0, 0.0]);
        let prisms_at = out.len() - 0x10;
        floats(&mut out, &[50.0]);
        for unit in [1u16, 0, 1, 2, 3, 7] {
            out.extend_from_slice(&unit.to_be_bytes());
        }
        let octree_at = out.len();
        // The root leaf: its list's unread first unit at byte 6, then prism 1 and the end.
        out.extend_from_slice(&0x8000_0006u32.to_be_bytes());
        for unit in [0xFFFFu16, 0, 1, 0] {
            out.extend_from_slice(&unit.to_be_bytes());
        }
        for (at, word) in [(0usize, positions_at as u32), (4, normals_at as u32), (8, prisms_at as u32), (0xC, octree_at as u32)] {
            out[at..at + 4].copy_from_slice(&word.to_be_bytes());
        }
        out[0x10..0x14].copy_from_slice(&40.0f32.to_bits().to_be_bytes());
        for at in [0x30, 0x34] {
            out[at..at + 4].copy_from_slice(&u32::MAX.to_be_bytes());
        }
        out
    }

    #[test]
    fn a_disc_model_cooks_to_32_bits() {
        let ncol = Ncol::from_disc(&disc()).unwrap();
        assert_eq!(ncol.positions, [[0.0, 0.0, 0.0], [1.0, 2.0, 3.0]]);
        assert_eq!(ncol.normals.len(), 4);
        assert_eq!(ncol.prisms, [Prism { height: 50.0, position: 1, normal: 0, edges: [1, 2, 3], attribute: 7 }]);
        assert_eq!(ncol.octree, [0x8000_0000]);
        assert_eq!(ncol.lists, [0, 1, 0]);
        assert_eq!(ncol_list(&ncol, 0, &[]), Some(vec![1]));
        let mut stats = super::super::Stats::default();
        let cooked = cook(&disc(), &mut stats).unwrap();
        assert_eq!(Ncol::from_ncol(&cooked).unwrap(), ncol);
        assert_eq!(cook(&cooked, &mut stats).unwrap(), cooked);
    }

    /// P-169: every import proves its collision models, not only a proof-tools build.
    #[test]
    fn an_import_proves_every_collision_model() {
        let mut stats = super::super::Stats::default();
        cook(&disc(), &mut stats).unwrap();
        cook(&disc(), &mut stats).unwrap();
        assert_eq!((stats.collision_models, stats.octree_leaves), (2, 2));
        assert!(stats.summary().contains("collision models proved: 2, octree leaves agreeing: 2"));
    }

    #[test]
    fn a_cooked_model_that_reaches_other_prisms_is_refused() {
        let mut ncol = Ncol::from_disc(&disc()).unwrap();
        ncol.lists = vec![0, 2, 0];
        assert!(proof::walks_agree(&disc(), &ncol.to_bytes()).is_err());
        let good = Ncol::from_disc(&disc()).unwrap().to_bytes();
        assert_eq!(proof::walks_agree(&disc(), &good).unwrap(), 1);
    }
}
