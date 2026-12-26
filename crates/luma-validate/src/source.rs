//! One view of a mod's entries, from a `.luma` (file or bytes) or a folder laid out the same way.

use crate::budget::{self, Over, Resource};
use crate::zip::{self, Bytes, EntryKind, FileBytes, Halted, Unpacked};
use sha2::{Digest, Sha256};
use std::collections::{BTreeMap, HashMap, VecDeque};
use std::io::Read;
use std::path::{Path, PathBuf};
use std::rc::Rc;

#[derive(Clone, Debug)]
pub(crate) struct Item {
    /// The name, `/`-separated; for a name that is not UTF-8, its lossy form (and `utf8` is false).
    pub name: String,
    pub utf8: bool,
    pub kind: EntryKind,
    /// The size it states (a zip) or has (a folder).
    pub size: u64,
    /// When a folder's file was last written (nanoseconds since 1970); None in a zip, or when the system does not say.
    pub time: Option<u128>,
}

pub(crate) enum Backing<'a> {
    Zip { bytes: Box<dyn Bytes + 'a>, entries: Vec<zip::Entry> },
    Folder(PathBuf),
}

/// The entries several rules read, held between them: at most this many bytes in all, the oldest given back first.
/// A larger entry is read again by each rule that reads it, one at a time.
const HELD_MOST: u64 = 64 << 20;
/// The largest entry held between rules.
const HELD_EACH: u64 = 16 << 20;

#[derive(Default)]
struct Held {
    by_item: HashMap<usize, Rc<Vec<u8>>>,
    order: VecDeque<usize>,
    bytes: u64,
}

impl Held {
    fn put(&mut self, index: usize, data: Rc<Vec<u8>>) {
        let size = data.len() as u64;
        if size > HELD_EACH || self.by_item.contains_key(&index) {
            return;
        }
        while self.bytes + size > HELD_MOST {
            let Some(oldest) = self.order.pop_front() else { break };
            if let Some(gone) = self.by_item.remove(&oldest) {
                self.bytes -= gone.len() as u64;
            }
        }
        self.bytes += size;
        self.order.push_back(index);
        self.by_item.insert(index, data);
    }
}

pub(crate) struct Mod<'a> {
    /// The name to show for the mod before its id is known: the file or folder name.
    pub shown: String,
    pub items: Vec<Item>,
    pub backing: Backing<'a>,
    /// Each file's place in `items`, by name (the first of two of one name, L103).
    places: HashMap<String, usize>,
    held: Held,
    /// SHA-256 of each entry's data, once it was read through.
    sums: Vec<Option<[u8; 32]>>,
    /// The `.luma` file's own size and time, when it is a file on disk.
    file_time: Option<(u64, u128)>,
    /// What a read passed its budget at, by entry name: L808, said once the rules have run.
    pub over: BTreeMap<String, Over>,
}

/// Why a mod could not be opened at all.
pub(crate) enum OpenError {
    /// The container's problem (L100, L101, L105).
    Zip(zip::Problem),
    /// The file or folder cannot be read: the phrase says why, the text is the path it happened at.
    Unreadable(&'static str, String),
}

fn written_at(meta: &std::fs::Metadata) -> Option<u128> {
    meta.modified().ok()?.duration_since(std::time::UNIX_EPOCH).ok().map(|t| t.as_nanos())
}

/// An entry's sum: its data as far as it was read, and how the reading ended. A damaged entry has one too, so the
/// report that names it stands as long as it is the same damaged entry.
fn end_sum(mut sum: Sha256, came_to: &Result<Unpacked, Halted>) -> [u8; 32] {
    let end: u8 = match came_to {
        Ok(Unpacked::Done { crc_ok: true, .. }) => 0,
        Ok(Unpacked::Done { .. }) => 1,
        Ok(Unpacked::OverLimit) => 2,
        _ => 3,
    };
    sum.update([end]);
    sum.finalize().into()
}

fn hex(sum: &[u8]) -> String {
    sum.iter().map(|b| format!("{b:02x}")).collect()
}

impl<'a> Mod<'a> {
    pub fn open(source: &crate::Source<'a>) -> Result<Mod<'a>, (String, OpenError)> {
        match source {
            crate::Source::File(path) => {
                let shown = path.file_name().map_or_else(|| path.display().to_string(), |n| n.to_string_lossy().into_owned());
                let failed = |e: std::io::Error| (shown.clone(), OpenError::Unreadable(io_phrase(&e, "Open.File"), path.display().to_string()));
                let bytes = FileBytes::open(path).map_err(failed)?;
                // Of the file opened, not of what stands at the path by now.
                let time = bytes.written().map(|t| (bytes.len(), t));
                let mut m = Self::from_zip(shown.clone(), Box::new(bytes))?;
                m.file_time = time;
                Ok(m)
            }
            crate::Source::Bytes(data, name) => {
                Self::from_zip(name.to_string(), Box::new(*data))
            }
            crate::Source::Folder(path) => {
                let shown = path.file_name().map_or_else(|| path.display().to_string(), |n| n.to_string_lossy().into_owned());
                let mut items = Vec::new();
                walk(path, "", &mut items, 0).map_err(|(why, at)| (shown.clone(), OpenError::Unreadable(why, at)))?;
                items.sort_by(|a, b| a.name.cmp(&b.name));
                Ok(Self::of(shown, items, Backing::Folder(path.to_path_buf())))
            }
        }
    }

    pub fn from_zip(shown: String, mut bytes: Box<dyn Bytes + 'a>) -> Result<Mod<'a>, (String, OpenError)> {
        let entries = zip::read_directory(bytes.as_mut()).map_err(|p| (shown.clone(), OpenError::Zip(p)))?;
        let items = entries
            .iter()
            .map(|e| {
                let name = match &e.name {
                    Some(n) => n.trim_end_matches('/').to_string(),
                    None => String::from_utf8_lossy(&e.raw_name).trim_end_matches('/').to_string(),
                };
                Item { name, utf8: e.name.is_some(), kind: e.kind.clone(), size: e.unpacked, time: None }
            })
            .collect();
        Ok(Self::of(shown, items, Backing::Zip { bytes, entries }))
    }

    fn of(shown: String, items: Vec<Item>, backing: Backing<'a>) -> Mod<'a> {
        let mut places = HashMap::new();
        for (i, item) in items.iter().enumerate().filter(|(_, item)| item.kind == EntryKind::File) {
            places.entry(item.name.clone()).or_insert(i);
        }
        let sums = vec![None; items.len()];
        Mod { shown, items, backing, places, held: Held::default(), sums, file_time: None, over: BTreeMap::new() }
    }

    pub fn is_zip(&self) -> bool {
        matches!(self.backing, Backing::Zip { .. })
    }

    /// What tells, without reading any entry's data, that nothing was written since: a `.luma` file's size and time and
    /// its zip directory; a folder's every file with its size and time. None where the system gives no time (bytes in
    /// memory have none).
    pub fn stamp(&self) -> Option<String> {
        let mut h = Sha256::new();
        let name = |h: &mut Sha256, name: &[u8]| {
            h.update((name.len() as u64).to_le_bytes());
            h.update(name);
        };
        match &self.backing {
            Backing::Zip { entries, .. } => {
                let (size, time) = self.file_time?;
                h.update(b"luma");
                h.update(size.to_le_bytes());
                h.update(time.to_le_bytes());
                for e in entries {
                    name(&mut h, &e.raw_name);
                    h.update(e.method_found.to_le_bytes());
                    h.update([u8::from(e.encrypted)]);
                    h.update(e.crc.to_le_bytes());
                    h.update(e.packed.to_le_bytes());
                    h.update(e.unpacked.to_le_bytes());
                    h.update(e.data_at.unwrap_or(u64::MAX).to_le_bytes());
                }
            }
            Backing::Folder(_) => {
                h.update(b"folder");
                for i in &self.items {
                    name(&mut h, i.name.as_bytes());
                    h.update([i.utf8 as u8, i.kind.clone() as u8]);
                    // A folder's own size and time say nothing its files do not.
                    if i.kind != EntryKind::Folder {
                        h.update(i.size.to_le_bytes());
                        h.update(i.time?.to_le_bytes());
                    }
                }
            }
        }
        Some(hex(&h.finalize()))
    }

    /// SHA-256 over the names and the data of the entries under `code/`: what the game runs, read whole at every check
    /// and every start. None when a folder's file cannot be read.
    pub fn code_sum(&mut self) -> Option<String> {
        self.sum_of(|i| i.name.starts_with("code/"))
    }

    /// SHA-256 over every entry's name and data.
    pub fn content_sum(&mut self) -> Option<String> {
        self.sum_of(|_| true)
    }

    fn sum_of(&mut self, which: impl Fn(&Item) -> bool) -> Option<String> {
        let mut h = Sha256::new();
        for i in 0..self.items.len() {
            if !which(&self.items[i]) {
                continue;
            }
            h.update((self.items[i].name.len() as u64).to_le_bytes());
            h.update(self.items[i].name.as_bytes());
            h.update([self.items[i].utf8 as u8, self.items[i].kind.clone() as u8]);
            if self.items[i].kind == EntryKind::File {
                if self.sums[i].is_none() {
                    self.sums[i] = Some(self.data_sum(i)?);
                }
                h.update(self.sums[i]?);
            }
        }
        Some(hex(&h.finalize()))
    }

    /// Entry `index`'s data sum, read now; None when a folder's file cannot be read.
    fn data_sum(&mut self, index: usize) -> Option<[u8; 32]> {
        let mut sum = Sha256::new();
        let mut take = |chunk: &[u8]| {
            sum.update(chunk);
            true
        };
        match &mut self.backing {
            Backing::Zip { bytes, entries } => {
                let size = self.items[index].size;
                // Past its limit it is refused by its stated size (L105), never read.
                let most = super::rules::container::most_of(&self.items[index].name);
                let came_to = if size > most { Ok(Unpacked::OverLimit) } else { zip::unpack_each(bytes.as_mut(), &entries[index], size, &mut take) };
                Some(end_sum(sum, &came_to))
            }
            Backing::Folder(_) => match self.each(index, &mut take) {
                Ok(()) => Some(sum.finalize().into()),
                Err(_) => None,
            },
        }
    }

    /// Notes an entry's data sum, taken while its data was read for its checksum, and how that reading ended.
    pub fn set_sum(&mut self, index: usize, sum: Sha256, came_to: &Result<Unpacked, Halted>) {
        self.sums[index] = Some(end_sum(sum, came_to));
    }

    /// Gives `each` entry `index`'s data in order, a chunk at a time, until it answers false. Nothing is held.
    pub fn each(&mut self, index: usize, each: &mut dyn FnMut(&[u8]) -> bool) -> Result<(), ReadError> {
        let most = super::rules::container::most_of(&self.items[index].name);
        if self.items[index].size > most {
            return Err(ReadError::OverLimit);
        }
        let stated = self.items[index].size;
        match &mut self.backing {
            Backing::Zip { bytes, entries } => match zip::unpack_each(bytes.as_mut(), &entries[index], stated, each) {
                Ok(Unpacked::Done { size, crc_ok: true, .. }) if size == stated => Ok(()),
                Err(Halted::Stopped) => Ok(()),
                Ok(Unpacked::OverLimit) => Err(ReadError::OverLimit),
                _ => Err(ReadError::Broken),
            },
            Backing::Folder(root) => {
                let mut file = open_inside(root, &self.items[index].name).ok_or(ReadError::Broken)?;
                let mut chunk = vec![0u8; 1 << 16];
                let mut read = 0u64;
                loop {
                    let n = file.read(&mut chunk).map_err(|_| ReadError::Broken)?;
                    if n == 0 {
                        return Ok(());
                    }
                    // A file that grows while it is read is read no further than its limit.
                    read += n as u64;
                    if read > most {
                        return Err(ReadError::OverLimit);
                    }
                    if !each(&chunk[..n]) {
                        return Ok(());
                    }
                }
            }
        }
    }

    /// Entry `index` in full, at most `limit` bytes; its bytes are charged to this thread's budget before any room is
    /// taken for them. What is small is held for the next rule that reads it.
    pub fn get(&mut self, index: usize, limit: u64) -> Result<Rc<Vec<u8>>, ReadError> {
        let size = self.items[index].size;
        if size > limit {
            return Err(ReadError::OverLimit);
        }
        if let Some(data) = self.held.by_item.get(&index) {
            return Ok(Rc::clone(data));
        }
        self.charge(index, size)?;
        let item = &self.items[index];
        let data = match &mut self.backing {
            Backing::Zip { bytes, entries } => match zip::unpack_kept(bytes.as_mut(), &entries[index], size) {
                Ok(Unpacked::Done { bytes: Some(data), .. }) => data,
                // More than it states: the container said so (L106).
                Ok(Unpacked::OverLimit) => return Err(ReadError::Broken),
                Err(Halted::NoRoom) => return Err(self.no_room(index, size)),
                _ => return Err(ReadError::Broken),
            },
            Backing::Folder(root) => {
                let file = open_inside(root, &item.name).ok_or(ReadError::Broken)?;
                let mut data = Vec::new();
                if usize::try_from(size).map_or(true, |size| data.try_reserve_exact(size + 1).is_err()) {
                    return Err(self.no_room(index, size));
                }
                // One byte past its size says it grew since it was listed: not the file that was counted.
                file.take(size + 1).read_to_end(&mut data).map_err(|_| ReadError::Broken)?;
                if data.len() as u64 > size {
                    return Err(ReadError::Broken);
                }
                data
            }
        };
        let data = Rc::new(data);
        self.held.put(index, Rc::clone(&data));
        Ok(data)
    }

    /// Holds entry `index`'s data, read while its checksum was counted.
    pub fn hold(&mut self, index: usize, data: Vec<u8>) {
        self.held.put(index, Rc::new(data));
    }

    /// Whether entry `index` would be held for the rules that read it.
    pub fn holds(&self, index: usize) -> bool {
        self.items[index].size <= HELD_EACH
    }

    /// Charges `size` bytes for entry `index`; past the budget the entry is noted for L808.
    pub fn charge(&mut self, index: usize, size: u64) -> Result<(), ReadError> {
        budget::bytes(size).map_err(|o| self.passed(index, o))
    }

    fn no_room(&mut self, index: usize, size: u64) -> ReadError {
        self.passed(index, Over { resource: Resource::Bytes, limit: size })
    }

    fn passed(&mut self, index: usize, o: Over) -> ReadError {
        self.over.entry(self.items[index].name.clone()).or_insert(o);
        ReadError::Budget
    }

    pub fn index_of(&self, name: &str) -> Option<usize> {
        self.places.get(name).copied()
    }
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) enum ReadError {
    OverLimit,
    Broken,
    /// Past the check's budget, or more than this device has room for: L808 names the entry (`Mod::over`).
    Budget,
}

fn open_inside(root: &Path, name: &str) -> Option<std::fs::File> {
    std::fs::File::open(root.join(name.replace('/', std::path::MAIN_SEPARATOR_STR))).ok()
}

/// The phrase for an I/O error: the two a modder can act on by name, else the general one given.
fn io_phrase(e: &std::io::Error, general: &'static str) -> &'static str {
    match e.kind() {
        std::io::ErrorKind::NotFound => "Open.NotFound",
        std::io::ErrorKind::PermissionDenied => "Open.Denied",
        _ => general,
    }
}

/// Whether an entry of a placed mod's folder is the game's own folder of notes, `layers/<layer>/textures/.dolphin`, or
/// lies in it. The game keeps there the Dolphin files (`tex1_...`) it gave its own names, which it matched them with and
/// which it has no texture for (galaxy::textures::convert_dolphin_pack). It is no part of the mod: a folder's check
/// passes over it, and a `.luma` made from the folder leaves it out (write::luma_entries). In a `.luma` nobody but the
/// mod's maker can have put it there: L306.
pub fn is_the_games_notes(name: &str) -> bool {
    let mut parts = name.split('/');
    parts.next() == Some("layers") && parts.next().is_some() && parts.next() == Some("textures") && parts.next() == Some(".dolphin")
}

/// Lists a folder: files, folders, and links (never followed), without the game's own notes. Depth is bounded so a loop
/// of junctions cannot hang. An error is the phrase saying why and the path it happened at.
fn walk(root: &Path, prefix: &str, items: &mut Vec<Item>, depth: u32) -> Result<(), (&'static str, String)> {
    if depth > 64 {
        return Err(("Open.TooDeep", prefix.to_string()));
    }
    let dir = if prefix.is_empty() { root.to_path_buf() } else { root.join(prefix) };
    let entries = std::fs::read_dir(&dir).map_err(|e| (io_phrase(&e, "Open.Folder"), dir.display().to_string()))?;
    for entry in entries {
        let entry = entry.map_err(|e| (io_phrase(&e, "Open.Folder"), dir.display().to_string()))?;
        let os_name = entry.file_name();
        let (part, utf8) = match os_name.to_str() {
            Some(s) => (s.to_string(), true),
            None => (os_name.to_string_lossy().into_owned(), false),
        };
        let name = if prefix.is_empty() { part.clone() } else { format!("{prefix}/{part}") };
        let meta = std::fs::symlink_metadata(entry.path()).map_err(|e| (io_phrase(&e, "Open.Folder"), entry.path().display().to_string()))?;
        let ft = meta.file_type();
        let kind = if ft.is_symlink() || is_reparse_point(&meta) {
            EntryKind::Link
        } else if ft.is_dir() {
            EntryKind::Folder
        } else if ft.is_file() {
            EntryKind::File
        } else {
            EntryKind::Device
        };
        if kind == EntryKind::Folder && is_the_games_notes(&name) {
            continue;
        }
        items.push(Item { name: name.clone(), utf8, kind: kind.clone(), size: meta.len(), time: written_at(&meta) });
        if kind == EntryKind::Folder {
            walk(root, &name, items, depth + 1)?;
        }
    }
    Ok(())
}

#[cfg(windows)]
fn is_reparse_point(meta: &std::fs::Metadata) -> bool {
    use std::os::windows::fs::MetadataExt;
    meta.file_attributes() & 0x400 != 0
}

#[cfg(not(windows))]
fn is_reparse_point(_: &std::fs::Metadata) -> bool {
    false
}
