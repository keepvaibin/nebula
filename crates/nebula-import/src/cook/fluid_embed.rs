//! Each stage's fluid paks in the game's store (audit 03 §5.1; W3 pillar 4): the desktop pack `Fluid.nfld` and the mobile
//! pack `FluidMobile.nfld` (fluid_pack.rs, NFLD v2) of every stage the fluid cook knows (fluid_bodies.rs stage_names),
//! under `NebulaData/Fluid/<stage>/`, and a manifest `NebulaData/Fluid/Fluid.sha256` naming each file with its length
//! and its SHA-256 (FIPS 180-4), in the stages' order and the tiers' (desktop, mobile).
//!
//! Deterministic. The fluid cook and the pack writer are (fluid_pack.rs: no map order, no time, no host state), the
//! stages go in stage_names' order and the manifest is plain text with one row a file, so the same disc gives the same
//! bytes and the same digests on every machine and every run.
//!
//! Verified. What is placed is read back from the store as it lies on disk and refused unless its length and SHA-256 are
//! the manifest's and it reads as an NFLD pack of its tier (fluid_pack::read: the CRC, the canonical form, the budgets):
//! a short write, a truncated pack, a pack of the other tier under a tier's name, a manifest row that names no file, all
//! stop the import with what went wrong. `verify_store` runs the same checks on a finished store.
//!
//! The module is `cook::fluid_pack::embed` (fluid_pack.rs declares it: the packs' writer into the store);
//! `cook::write_cooked_pak` calls `place_fluid_paks` after the RT tables.
//!
//! The engine loads a stage's pack from the store by `stage_pak_path` (runtime/src/render/water/water_gpu_pass.cpp
//! WaterGpuPass::load_stage, water_pak.cpp load_water_pak).

use crate::cook::fluid_bodies::{self, StageFluids};
use crate::cook::fluid_pack::{self, Tier};
use crate::cook::store;
use anyhow::{bail, Context, Result};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};

/// The folder of the stages' packs in the store.
pub const FOLDER: &str = "NebulaData/Fluid";
/// The manifest: `<path>\t<bytes>\t<sha256 hex>` a row, after a header row.
pub const MANIFEST: &str = "NebulaData/Fluid/Fluid.sha256";
/// The manifest's first row.
pub const MANIFEST_HEADER: &str = "path\tbytes\tsha256";

/// The file a tier's pack has in a stage's folder.
pub fn tier_file(tier: Tier) -> &'static str {
    match tier {
        Tier::Desktop => "Fluid.nfld",
        Tier::Mobile => "FluidMobile.nfld",
    }
}

/// A stage's pack's path in the store.
pub fn stage_pak_path(stage: &str, tier: Tier) -> String {
    format!("{FOLDER}/{stage}/{}", tier_file(tier))
}

// ---- SHA-256 (FIPS 180-4 §6.2), the importer's own: no crate is added for one digest.

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];
const H0: [u32; 8] = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];

fn compress(h: &mut [u32; 8], block: &[u8]) {
    let mut w = [0u32; 64];
    for (i, word) in block.chunks_exact(4).enumerate() {
        w[i] = u32::from_be_bytes(word.try_into().unwrap());
    }
    for i in 16..64 {
        let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
        let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
    }
    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = *h;
    for i in 0..64 {
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let ch = (e & f) ^ (!e & g);
        let t1 = hh.wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let maj = (a & b) ^ (a & c) ^ (b & c);
        let t2 = s0.wrapping_add(maj);
        hh = g;
        g = f;
        f = e;
        e = d.wrapping_add(t1);
        d = c;
        c = b;
        b = a;
        a = t1.wrapping_add(t2);
    }
    for (x, y) in h.iter_mut().zip([a, b, c, d, e, f, g, hh]) {
        *x = x.wrapping_add(y);
    }
}

/// The SHA-256 of `bytes`.
pub fn sha256(bytes: &[u8]) -> [u8; 32] {
    let mut h = H0;
    let mut blocks = bytes.chunks_exact(64);
    for block in &mut blocks {
        compress(&mut h, block);
    }
    // The tail: the rest, 0x80, zeros to 56 of 64, the message's length in bits (big-endian u64).
    let rest = blocks.remainder();
    let mut tail = [0u8; 128];
    tail[..rest.len()].copy_from_slice(rest);
    tail[rest.len()] = 0x80;
    let end = if rest.len() < 56 { 64 } else { 128 };
    tail[end - 8..end].copy_from_slice(&((bytes.len() as u64).wrapping_mul(8)).to_be_bytes());
    for block in tail[..end].chunks_exact(64) {
        compress(&mut h, block);
    }
    let mut out = [0u8; 32];
    for (i, word) in h.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
    out
}

/// A digest as 64 lowercase hex digits.
pub fn hex(digest: &[u8; 32]) -> String {
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

// ---- The packs and their manifest.

/// One pack to embed: its store path, its tier and its bytes.
pub struct Embedded {
    pub path: String,
    pub tier: Tier,
    pub bytes: Vec<u8>,
}

impl Embedded {
    pub fn sha256(&self) -> [u8; 32] {
        sha256(&self.bytes)
    }
}

/// One of a stage's two packs.
fn stage_pak(f: &StageFluids, tier: Tier) -> Result<Embedded> {
    let bytes = fluid_pack::from_stage(f, tier)
        .and_then(|p| fluid_pack::write(&p))
        .map_err(|e| anyhow::anyhow!("{e}"))
        .with_context(|| format!("{}: {}", f.stage, tier_file(tier)))?;
    Ok(Embedded { path: stage_pak_path(&f.stage, tier), tier, bytes })
}

/// The manifest's text for `paks`, in their order.
pub fn manifest(paks: &[Embedded]) -> Vec<u8> {
    let rows: String = paks.iter().map(manifest_row).collect();
    format!("{MANIFEST_HEADER}\n{rows}").into_bytes()
}

fn manifest_row(p: &Embedded) -> String {
    format!("{}\t{}\t{}\n", p.path, p.bytes.len(), hex(&p.sha256()))
}

/// One manifest row.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ManifestRow {
    pub path: String,
    pub bytes: u64,
    pub sha256: [u8; 32],
}

/// The manifest's rows; refuses a header other than MANIFEST_HEADER, a row of other than three fields, a length that is
/// not a number, a digest that is not 64 hex digits, a path outside FOLDER or not a pack's, and a path twice.
pub fn parse_manifest(text: &[u8]) -> Result<Vec<ManifestRow>> {
    let text = std::str::from_utf8(text).context("the fluid manifest is not text")?;
    let mut lines = text.lines();
    if lines.next() != Some(MANIFEST_HEADER) {
        bail!("the fluid manifest's first row is not `{MANIFEST_HEADER}`");
    }
    let mut rows: Vec<ManifestRow> = Vec::new();
    for (n, line) in lines.enumerate() {
        let fields: Vec<&str> = line.split('\t').collect();
        if fields.len() != 3 {
            bail!("fluid manifest row {}: {} fields, not 3", n + 2, fields.len());
        }
        let path = fields[0];
        let pack_name = path.ends_with(&format!("/{}", tier_file(Tier::Desktop))) || path.ends_with(&format!("/{}", tier_file(Tier::Mobile)));
        if !path.starts_with(&format!("{FOLDER}/")) || !pack_name {
            bail!("fluid manifest row {}: {path} is not a stage's pack", n + 2);
        }
        let bytes: u64 = fields[1].parse().with_context(|| format!("fluid manifest row {}: length {}", n + 2, fields[1]))?;
        let digest = fields[2];
        if digest.len() != 64 || !digest.bytes().all(|c| c.is_ascii_digit() || (b'a'..=b'f').contains(&c)) {
            bail!("fluid manifest row {}: {digest} is not a SHA-256", n + 2);
        }
        let mut sha = [0u8; 32];
        for (i, s) in sha.iter_mut().enumerate() {
            *s = u8::from_str_radix(&digest[i * 2..i * 2 + 2], 16).unwrap();
        }
        if rows.iter().any(|r| r.path == path) {
            bail!("fluid manifest row {}: {path} is listed twice", n + 2);
        }
        rows.push(ManifestRow { path: path.to_string(), bytes, sha256: sha });
    }
    Ok(rows)
}

/// Whether `bytes` are the pack `row` names: its length, its SHA-256, and a valid NFLD pack of the tier its name says.
pub fn verify_pack(row: &ManifestRow, bytes: &[u8]) -> Result<()> {
    if bytes.len() as u64 != row.bytes {
        bail!("{}: {} bytes in the store, {} in the manifest (a truncated or a short-written pack)", row.path, bytes.len(), row.bytes);
    }
    if sha256(bytes) != row.sha256 {
        bail!("{}: its SHA-256 {} is not the manifest's {}", row.path, hex(&sha256(bytes)), hex(&row.sha256));
    }
    let pack = fluid_pack::read(bytes).map_err(|e| anyhow::anyhow!("{}: {e}", row.path))?;
    let mobile = row.path.ends_with(&format!("/{}", tier_file(Tier::Mobile)));
    if (pack.tier == Tier::Mobile) != mobile {
        bail!("{}: a pack of the other tier", row.path);
    }
    Ok(())
}

/// Reads `size` bytes at `position` of an open store.
fn read_back(pak: &mut File, position: u64, size: u64) -> Result<Vec<u8>> {
    let mut bytes = vec![0u8; size as usize];
    pak.seek(SeekFrom::Start(position))?;
    pak.read_exact(&mut bytes).context("a fluid pack cannot be read back from the store")?;
    Ok(bytes)
}

/// Places every stage's packs and the manifest in the store being written (write_cooked_pak), then reads each pack back
/// from the file and verifies it against the manifest. The stages are cooked from the disc's own files (`files`, `read`)
/// as `fluid_bodies::cook_disc` cooks them.
pub fn place_fluid_paks(
    pak: &mut File,
    at: &mut u64,
    files: &[crate::cook::PakFile],
    read: &mut dyn FnMut(&crate::cook::PakFile) -> Result<Vec<u8>>,
    stats: &mut crate::cook::Stats,
) -> Result<Vec<store::Placed>> {
    place_fluid_paks_told(pak, at, files, read, stats, &mut |_| true)
}

/// `place_fluid_paks`, telling `tell(share)` the share of the stages cooked (0 to 1) before each stage and after the
/// last (fluid_bodies::cook_all_told); false from it stops the cook.
pub fn place_fluid_paks_told(
    pak: &mut File,
    at: &mut u64,
    files: &[crate::cook::PakFile],
    read: &mut dyn FnMut(&crate::cook::PakFile) -> Result<Vec<u8>>,
    stats: &mut crate::cook::Stats,
    tell: &mut dyn FnMut(f64) -> bool,
) -> Result<Vec<store::Placed>> {
    let registry = fluid_bodies::Registry::shipped()?;
    let stages = stages_on_disc(files, &fluid_bodies::stage_names());
    if stages.is_empty() {
        // A partition with no stages (no game's disc: the cook's own tests' tables): the manifest alone, of no packs.
        return place_packs(pak, at, Vec::new(), stats);
    }
    let mut packs = Packs::new(pak, at, stats);
    let census = {
        let mut source = fluid_bodies::DiscSource::new(files, read);
        let mut told = |done: usize, total: usize| tell(done as f64 / total.max(1) as f64);
        // Each stage's two are written as it is cooked, desktop then mobile, and let go.
        let mut take = |stage: StageFluids| [Tier::Desktop, Tier::Mobile].into_iter().try_for_each(|tier| packs.put(stage_pak(&stage, tier)?));
        fluid_bodies::cook_each_told(&mut source, &registry, &stages, &mut told, &mut take).context("the stages' fluids")?
    };
    packs.stats.lacking.extend(census.lacking.iter().cloned());
    packs.finish()
}

/// The files of a disc's file table, by their paths in lower case.
fn on_disc(files: &[crate::cook::PakFile]) -> std::collections::HashSet<String> {
    files.iter().map(|f| f.path.trim_start_matches('/').to_ascii_lowercase()).collect()
}

/// The stages whose water the cook writes: those of the list whose map the disc carries (StageData/<stage>.arc). A
/// partition with no stage at all (no game's disc: the cook's own tests' tables) has none.
pub fn stages_on_disc<'s>(files: &[crate::cook::PakFile], stages: &[&'s str]) -> Vec<&'s str> {
    let there = on_disc(files);
    stages.iter().copied().filter(|s| there.contains(&format!("stagedata/{}.arc", s.to_ascii_lowercase()))).collect()
}

/// The stages of the list whose map or scenario the disc lacks, each with a file it lacks: a trimmed or damaged copy,
/// which is made into a game file all the same and told what it lacks (row 588). Nothing of a partition with no stage.
pub fn lacked_stages<'s>(files: &[crate::cook::PakFile], stages: &[&'s str]) -> Vec<(&'s str, String)> {
    let there = on_disc(files);
    let has = |path: &str| there.contains(&path.to_ascii_lowercase());
    if stages_on_disc(files, stages).is_empty() {
        return Vec::new();
    }
    let mut lacked = Vec::new();
    for &stage in stages {
        let map = format!("StageData/{stage}.arc");
        if !has(&map) {
            lacked.push((stage, map));
        }
        let scenario = format!("StageData/{stage}/{stage}Scenario.arc");
        if !has(&scenario) && !has(&format!("StageData/{stage}Scenario.arc")) {
            lacked.push((stage, scenario));
        }
    }
    lacked
}

/// Places packs already written and their manifest, then reads each pack back from the file and verifies it against
/// the manifest (the tests' entry: packs of a hand-made stage).
pub fn place_packs(pak: &mut File, at: &mut u64, paks: Vec<Embedded>, stats: &mut crate::cook::Stats) -> Result<Vec<store::Placed>> {
    let mut packs = Packs::new(pak, at, stats);
    paks.into_iter().try_for_each(|p| packs.put(p))?;
    packs.finish()
}

/// The packs being placed in a store, one after another, and their manifest after them.
struct Packs<'a> {
    pak: &'a mut File,
    at: &'a mut u64,
    stats: &'a mut crate::cook::Stats,
    listed: String,
    placed: Vec<store::Placed>,
}

impl<'a> Packs<'a> {
    fn new(pak: &'a mut File, at: &'a mut u64, stats: &'a mut crate::cook::Stats) -> Self {
        Packs { pak, at, stats, listed: format!("{MANIFEST_HEADER}\n"), placed: Vec::new() }
    }

    fn place(&mut self, path: &str, bytes: Vec<u8>) -> Result<()> {
        let item = crate::cook::StoreItem { path: String::new(), order: 0, bytes: Some(bytes) };
        self.placed.extend(crate::cook::place(self.pak, self.at, path, vec![item], self.stats)?);
        Ok(())
    }

    fn put(&mut self, p: Embedded) -> Result<()> {
        self.listed.push_str(&manifest_row(&p));
        self.place(&p.path, p.bytes)
    }

    /// Places the manifest and verifies every pack against it, read back from the file.
    fn finish(mut self) -> Result<Vec<store::Placed>> {
        let listed = std::mem::take(&mut self.listed).into_bytes();
        let rows = parse_manifest(&listed)?;
        self.place(MANIFEST, listed)?;
        for row in &rows {
            let file = self.placed.iter().find(|f| f.path == row.path).with_context(|| format!("{} was not placed", row.path))?;
            let bytes = read_back(self.pak, file.position, file.size)?;
            verify_pack(row, &bytes)?;
        }
        Ok(self.placed)
    }
}

/// Verifies a finished store's fluid packs against its manifest; the number of packs verified.
pub fn verify_store(pak_path: &std::path::Path) -> Result<usize> {
    let rows = parse_manifest(&store::read_file(pak_path, MANIFEST)?)?;
    for row in &rows {
        verify_pack(row, &store::read_file(pak_path, &row.path)?)?;
    }
    Ok(rows.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    // FIPS 180-4's examples (NIST CSRC, "SHA256.pdf") and the empty message.
    #[test]
    fn sha256_gives_the_standards_digests() {
        assert_eq!(hex(&sha256(b"")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert_eq!(hex(&sha256(b"abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(
            hex(&sha256(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"
        );
        // A million 'a': the long message, past many blocks.
        assert_eq!(hex(&sha256(&vec![b'a'; 1_000_000])), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        // 55, 56 and 64 bytes: the tail's three cases.
        assert_eq!(hex(&sha256(&[b'x'; 55])).len(), 64);
        assert_ne!(sha256(&[b'x'; 55]), sha256(&[b'x'; 56]));
        assert_ne!(sha256(&[b'x'; 56]), sha256(&[b'x'; 64]));
    }

    #[test]
    fn a_disc_lacking_stage_files_is_told_which_and_cooks_the_rest() {
        let file = |path: &str| crate::cook::PakFile { node: 0, path: path.to_string(), offset: 0, length: 0 };
        let stages = ["AstroDome", "BeachBowlGalaxy"];
        let none = [file("LayoutData/FileSelect.arc"), file("small.szs")];
        assert!(stages_on_disc(&none, &stages).is_empty() && lacked_stages(&none, &stages).is_empty(), "a partition with no stages");
        let all = [
            file("/StageData/AstroDome.arc"),
            file("StageData/AstroDome/AstroDomeScenario.arc"),
            file("StageData/beachbowlgalaxy.arc"),
            file("StageData/BeachBowlGalaxyScenario.arc"),
        ];
        assert_eq!(stages_on_disc(&all, &stages), stages.to_vec(), "every stage, by the disc's paths in any case");
        assert!(lacked_stages(&all, &stages).is_empty());
        // Planted: one stage gone whole, then only a scenario.
        let some = [file("StageData/AstroDome.arc"), file("StageData/AstroDome/AstroDomeScenario.arc")];
        assert_eq!(stages_on_disc(&some, &stages), ["AstroDome"]);
        let lacked: Vec<String> = lacked_stages(&some, &stages).into_iter().map(|(_, f)| f).collect();
        assert_eq!(lacked, ["StageData/BeachBowlGalaxy.arc", "StageData/BeachBowlGalaxy/BeachBowlGalaxyScenario.arc"]);
        assert_eq!(lacked_stages(&all[..3], &stages), [("BeachBowlGalaxy", "StageData/BeachBowlGalaxy/BeachBowlGalaxyScenario.arc".to_string())]);
    }
}
