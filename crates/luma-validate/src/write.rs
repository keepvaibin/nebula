//! A deterministic zip writer for what Nebula makes: a `.luma` from an installed mod's folder and a `.lumas` of
//! several (CONTRACT-M1-M2 6, a profile exported as a modpack). The same files give the same bytes:
//! - entries in the order given (a mod's files by name, its luma.json first);
//! - one fixed time (1980-01-01 00:00) and no attributes;
//! - UTF-8 names (flag bit 11);
//! - no extra field but Zip64's, where a size or an offset needs one;
//! - deflated when that is smaller. A file over 64 MiB is stored, read twice: once for its CRC, once to copy.
//!
//! What `zip::Zip` reads and the container rules (L100-L107) pass.

use crate::rules::container::{name_problem, TOP};
use sha2::{Digest, Sha256};
use std::fs::{self, File};
use std::io::{self, BufWriter, Read, Write};
use std::path::{Path, PathBuf};

/// Files up to this size are read whole and deflated; larger ones are stored.
const DEFLATE_MOST: u64 = 64 << 20;
/// 1980-01-01 00:00 in DOS form.
const DOS_DATE: u16 = (1 << 5) | 1;
const DOS_TIME: u16 = 0;
const ZIP64_AT: u64 = 0xFFFF_FFFF;
/// UTF-8 names.
const FLAGS: u16 = 1 << 11;

struct Central {
    name: Vec<u8>,
    method: u16,
    crc: u32,
    packed: u64,
    size: u64,
    offset: u64,
}

/// Writes entries to `out` one after another, then the central directory on `finish`.
pub struct ZipWriter<W: Write> {
    out: W,
    at: u64,
    entries: Vec<Central>,
}

fn err(what: String) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, what)
}

impl<W: Write> ZipWriter<W> {
    pub fn new(out: W) -> Self {
        ZipWriter { out, at: 0, entries: Vec::new() }
    }

    fn put(&mut self, bytes: &[u8]) -> io::Result<()> {
        self.out.write_all(bytes)?;
        self.at += bytes.len() as u64;
        Ok(())
    }

    fn header(&mut self, name: &str, method: u16, crc: u32, packed: u64, size: u64) -> io::Result<()> {
        if name.is_empty() || name.len() > 0xFFFF || self.entries.iter().any(|e| e.name == name.as_bytes()) {
            return Err(err(format!("the entry name {name:?} is empty, too long or already written")));
        }
        let big = packed >= ZIP64_AT || size >= ZIP64_AT;
        let mut h = Vec::with_capacity(30 + name.len() + 20);
        h.extend_from_slice(&0x0403_4b50u32.to_le_bytes());
        h.extend_from_slice(&(if big { 45u16 } else { 20u16 }).to_le_bytes());
        h.extend_from_slice(&FLAGS.to_le_bytes());
        h.extend_from_slice(&method.to_le_bytes());
        h.extend_from_slice(&DOS_TIME.to_le_bytes());
        h.extend_from_slice(&DOS_DATE.to_le_bytes());
        h.extend_from_slice(&crc.to_le_bytes());
        let (p32, s32) = if big { (u32::MAX, u32::MAX) } else { (packed as u32, size as u32) };
        h.extend_from_slice(&p32.to_le_bytes());
        h.extend_from_slice(&s32.to_le_bytes());
        h.extend_from_slice(&(name.len() as u16).to_le_bytes());
        h.extend_from_slice(&(if big { 20u16 } else { 0u16 }).to_le_bytes());
        h.extend_from_slice(name.as_bytes());
        if big {
            h.extend_from_slice(&1u16.to_le_bytes());
            h.extend_from_slice(&16u16.to_le_bytes());
            h.extend_from_slice(&size.to_le_bytes());
            h.extend_from_slice(&packed.to_le_bytes());
        }
        let offset = self.at;
        self.put(&h)?;
        self.entries.push(Central { name: name.as_bytes().to_vec(), method, crc, packed, size, offset });
        Ok(())
    }

    /// An entry of these bytes, deflated when that is smaller.
    pub fn add_bytes(&mut self, name: &str, data: &[u8]) -> io::Result<()> {
        let crc = crc32fast::hash(data);
        let packed = miniz_oxide::deflate::compress_to_vec(data, 6);
        if packed.len() < data.len() {
            self.header(name, 8, crc, packed.len() as u64, data.len() as u64)?;
            self.put(&packed)
        } else {
            self.header(name, 0, crc, data.len() as u64, data.len() as u64)?;
            self.put(data)
        }
    }

    /// An entry of the file at `path`: read whole and deflated up to 64 MiB, else stored, read once for its CRC and
    /// again to copy. A file that changes in between is an error.
    pub fn add_file(&mut self, name: &str, path: &Path) -> io::Result<()> {
        self.file_entry(name, path, false)
    }

    /// An entry of the file at `path` stored as it is (a `.lumas`'s members, read in place: L901 Pack.NotStored).
    pub fn add_file_stored(&mut self, name: &str, path: &Path) -> io::Result<()> {
        self.file_entry(name, path, true)
    }

    fn file_entry(&mut self, name: &str, path: &Path, stored: bool) -> io::Result<()> {
        let size = fs::metadata(path)?.len();
        if size <= DEFLATE_MOST && !stored {
            let data = fs::read(path)?;
            if data.len() as u64 != size {
                return Err(err(format!("{} changed while it was read", path.display())));
            }
            return self.add_bytes(name, &data);
        }
        let mut crc = crc32fast::Hasher::new();
        let mut buffer = vec![0u8; 1 << 20];
        let mut read = 0u64;
        let mut file = File::open(path)?;
        loop {
            let n = file.read(&mut buffer)?;
            if n == 0 {
                break;
            }
            crc.update(&buffer[..n]);
            read += n as u64;
        }
        if read != size {
            return Err(err(format!("{} changed while it was read", path.display())));
        }
        let crc = crc.finalize();
        self.header(name, 0, crc, size, size)?;
        let mut file = File::open(path)?;
        let mut copied = 0u64;
        let mut again = crc32fast::Hasher::new();
        loop {
            let n = file.read(&mut buffer)?;
            if n == 0 {
                break;
            }
            again.update(&buffer[..n]);
            copied += n as u64;
            if copied > size {
                return Err(err(format!("{} changed while it was read", path.display())));
            }
            self.out.write_all(&buffer[..n])?;
        }
        self.at += copied;
        if copied != size || again.finalize() != crc {
            return Err(err(format!("{} changed while it was read", path.display())));
        }
        Ok(())
    }

    /// The central directory and its end (Zip64's too when a count, size or offset needs it); gives back the writer.
    pub fn finish(mut self) -> io::Result<W> {
        let start = self.at;
        let entries = std::mem::take(&mut self.entries);
        for e in &entries {
            let (big_size, big_packed, big_offset) = (e.size >= ZIP64_AT, e.packed >= ZIP64_AT, e.offset >= ZIP64_AT);
            let mut extra = Vec::new();
            if big_size {
                extra.extend_from_slice(&e.size.to_le_bytes());
            }
            if big_packed {
                extra.extend_from_slice(&e.packed.to_le_bytes());
            }
            if big_offset {
                extra.extend_from_slice(&e.offset.to_le_bytes());
            }
            let zip64 = !extra.is_empty();
            let mut h = Vec::with_capacity(46 + e.name.len() + 28);
            h.extend_from_slice(&0x0201_4b50u32.to_le_bytes());
            let version = if zip64 { 45u16 } else { 20u16 };
            h.extend_from_slice(&version.to_le_bytes());
            h.extend_from_slice(&version.to_le_bytes());
            h.extend_from_slice(&FLAGS.to_le_bytes());
            h.extend_from_slice(&e.method.to_le_bytes());
            h.extend_from_slice(&DOS_TIME.to_le_bytes());
            h.extend_from_slice(&DOS_DATE.to_le_bytes());
            h.extend_from_slice(&e.crc.to_le_bytes());
            h.extend_from_slice(&(if big_packed { u32::MAX } else { e.packed as u32 }).to_le_bytes());
            h.extend_from_slice(&(if big_size { u32::MAX } else { e.size as u32 }).to_le_bytes());
            h.extend_from_slice(&(e.name.len() as u16).to_le_bytes());
            h.extend_from_slice(&(if zip64 { extra.len() as u16 + 4 } else { 0 }).to_le_bytes());
            h.extend_from_slice(&0u16.to_le_bytes()); // comment
            h.extend_from_slice(&0u16.to_le_bytes()); // disk
            h.extend_from_slice(&0u16.to_le_bytes()); // internal attributes
            h.extend_from_slice(&0u32.to_le_bytes()); // external attributes
            h.extend_from_slice(&(if big_offset { u32::MAX } else { e.offset as u32 }).to_le_bytes());
            h.extend_from_slice(&e.name);
            if zip64 {
                h.extend_from_slice(&1u16.to_le_bytes());
                h.extend_from_slice(&(extra.len() as u16).to_le_bytes());
                h.extend_from_slice(&extra);
            }
            self.put(&h)?;
        }
        let size = self.at - start;
        let count = entries.len() as u64;
        let zip64 = count >= 0xFFFF || start >= ZIP64_AT || size >= ZIP64_AT;
        if zip64 {
            let record = self.at;
            let mut z = Vec::with_capacity(56 + 20);
            z.extend_from_slice(&0x0606_4b50u32.to_le_bytes());
            z.extend_from_slice(&44u64.to_le_bytes());
            z.extend_from_slice(&45u16.to_le_bytes());
            z.extend_from_slice(&45u16.to_le_bytes());
            z.extend_from_slice(&0u32.to_le_bytes());
            z.extend_from_slice(&0u32.to_le_bytes());
            z.extend_from_slice(&count.to_le_bytes());
            z.extend_from_slice(&count.to_le_bytes());
            z.extend_from_slice(&size.to_le_bytes());
            z.extend_from_slice(&start.to_le_bytes());
            z.extend_from_slice(&0x0706_4b50u32.to_le_bytes());
            z.extend_from_slice(&0u32.to_le_bytes());
            z.extend_from_slice(&record.to_le_bytes());
            z.extend_from_slice(&1u32.to_le_bytes());
            self.put(&z)?;
        }
        let mut end = Vec::with_capacity(22);
        end.extend_from_slice(&0x0605_4b50u32.to_le_bytes());
        end.extend_from_slice(&0u16.to_le_bytes());
        end.extend_from_slice(&0u16.to_le_bytes());
        let c16 = if count >= 0xFFFF { 0xFFFF } else { count as u16 };
        end.extend_from_slice(&c16.to_le_bytes());
        end.extend_from_slice(&c16.to_le_bytes());
        end.extend_from_slice(&(if size >= ZIP64_AT { u32::MAX } else { size as u32 }).to_le_bytes());
        end.extend_from_slice(&(if start >= ZIP64_AT { u32::MAX } else { start as u32 }).to_le_bytes());
        end.extend_from_slice(&0u16.to_le_bytes());
        self.put(&end)?;
        self.out.flush()?;
        Ok(self.out)
    }
}

/// The files of an installed mod's folder that belong in its `.luma`, as (entry name, path): luma.json first, then
/// every file under the top-level folders a `.luma` may have (luma.md 3), by name. Anything else at the top (what
/// Nebula or the system put there) and every link is left out, and the game's notes beside a layer's textures too, but
/// for the files it set aside there ([`set_aside`]); a name a `.luma` may not hold is an error.
pub fn luma_entries(folder: &Path) -> io::Result<Vec<(String, PathBuf)>> {
    let manifest = folder.join("luma.json");
    if !fs::symlink_metadata(&manifest).map(|m| m.is_file()).unwrap_or(false) {
        return Err(err(format!("{} has no luma.json", folder.display())));
    }
    let mut entries = Vec::new();
    for (top, is_folder) in TOP {
        if !is_folder {
            continue;
        }
        let at = folder.join(top);
        if fs::symlink_metadata(&at).map(|m| m.is_dir()).unwrap_or(false) {
            walk(&at, top, &mut entries)?;
        }
    }
    entries.sort_by(|a, b| a.0.as_bytes().cmp(b.0.as_bytes()));
    for (name, _) in &entries {
        if let Some(why) = name_problem(name) {
            return Err(err(format!("{name}: a .luma cannot hold this name ({why})")));
        }
    }
    entries.insert(0, ("luma.json".to_string(), manifest));
    Ok(entries)
}

fn walk(dir: &Path, prefix: &str, out: &mut Vec<(String, PathBuf)>) -> io::Result<()> {
    for entry in fs::read_dir(dir)? {
        let entry = entry?;
        let kind = entry.file_type()?;
        let Some(file_name) = entry.file_name().to_str().map(str::to_string) else {
            return Err(err(format!("{}: a name that is not UTF-8", entry.path().display())));
        };
        let name = format!("{prefix}/{file_name}");
        if kind.is_dir() && crate::is_the_games_notes(&name) {
            out.extend(set_aside(&entry.path(), prefix));
        } else if kind.is_dir() {
            walk(&entry.path(), &name, out)?;
        } else if kind.is_file() {
            out.push((name, entry.path()));
        }
    }
    Ok(())
}

/// The Dolphin files the game set aside in a placed layer's `textures/.dolphin` (`notes`) because the player's game has
/// no such texture (another region's, say): as (entry name, path), each at the place it came from under `textures`, the
/// entry name of the folder `notes` is in (empty for a pack that is no `.luma`). The folder holds them nowhere else, and
/// on another player's game they may stand for a texture. The files it did match are not given: `textures` holds them
/// under the game's names. One that `textures` holds again is not given either.
pub fn set_aside(notes: &Path, textures: &str) -> Vec<(String, PathBuf)> {
    let Some(folder) = notes.parent() else { return Vec::new() };
    let list = fs::read_to_string(notes.join("unmatched.txt")).unwrap_or_default();
    let mut names: Vec<&str> = list.lines().map(str::trim_end).filter(|l| !l.is_empty() && !l.starts_with('#')).collect();
    names.sort_unstable();
    names.dedup();
    let is_file = |p: &Path| fs::symlink_metadata(p).is_ok_and(|m| m.is_file());
    names
        .into_iter()
        .map(|relative| (if textures.is_empty() { relative.to_string() } else { format!("{textures}/{relative}") }, relative))
        .filter(|(name, _)| name_problem(name).is_none())
        .map(|(name, relative)| (name, notes.join(relative), folder.join(relative)))
        .filter(|(_, kept, again)| is_file(kept) && !again.exists())
        .map(|(name, kept, _)| (name, kept))
        .collect()
}

/// A `.luma` at `out` from an installed mod's folder (luma_entries).
pub fn luma_from_folder(folder: &Path, out: &Path) -> io::Result<()> {
    let entries = luma_entries(folder)?;
    let mut zip = ZipWriter::new(BufWriter::new(File::create(out)?));
    for (name, path) in &entries {
        zip.add_file(name, path)?;
    }
    zip.finish()?.into_inner().map_err(|e| e.into_error())?.sync_all()
}

/// The SHA-256 of a file, as lowercase hex (pack.json's `sha256`).
pub fn sha256_file(path: &Path) -> io::Result<String> {
    let mut file = File::open(path)?;
    let mut hash = Sha256::new();
    let mut buffer = vec![0u8; 1 << 20];
    loop {
        let n = file.read(&mut buffer)?;
        if n == 0 {
            break;
        }
        hash.update(&buffer[..n]);
    }
    Ok(hash.finalize().iter().map(|b| format!("{b:02x}")).collect())
}
