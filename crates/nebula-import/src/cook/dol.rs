//! The data the game keeps in its executable rather than in disc files, cooked into files of the cooked disc's
//! NebulaData folder: the story-progress and galaxy-information tables (BCSV) and the error-message archive as main.dol
//! holds them (the archive cooked like any other). The game reads them as files (Game/System/NebulaDiscTables.cpp).
//!
//! Each is found by what it is, not by where it lies: the Korean release keeps them elsewhere than the other three, and its
//! two revisions are two executables. A table is known by its columns; the archive is the one main.dol holds.

use super::{cook_entry, Stats, StoreItem};
use anyhow::{bail, Result};

/// The folder the files go in, at the disc's root.
pub const FOLDER: &str = "NebulaData";

/// The columns of the two tables (table::column_hash), in no order.
const STORY_COLUMNS: [u32; 2] = [0x0033_7a8b, 0xc454_c22d];
const GALAXY_COLUMNS: [u32; 7] =
    [0x0033_7a8b, 0x7991_f36f, 0x4f75_307f, 0x4f75_3080, 0x4f75_3081, 0x3839_d72f, 0x78ee_b1fd];
/// Every block starts and ends on a load address of whole 32 bytes.
const ALIGN: usize = 0x20;
const SECTIONS: usize = 18;
const HEADER: usize = 0x100;

fn be32(bytes: &[u8], at: usize) -> Option<u32> {
    Some(u32::from_be_bytes(bytes.get(at..at.checked_add(4)?)?.try_into().ok()?))
}

/// main.dol's sections: where each loads, and its bytes.
fn sections(dol: &[u8]) -> Vec<(u32, &[u8])> {
    if dol.len() < HEADER {
        return Vec::new();
    }
    (0..SECTIONS)
        .filter_map(|s| {
            let word = |table: usize| be32(dol, table + s * 4);
            let (offset, base, length) = (word(0)? as usize, word(0x48)?, word(0x90)? as usize);
            (length != 0).then(|| dol.get(offset..offset.checked_add(length)?)).flatten().map(|bytes| (base, bytes))
        })
        .collect()
}

/// The length of the BCSV at the start of `bytes` that has exactly these columns, its words included and padded to
/// `ALIGN`; None when there is none.
fn bcsv_length(bytes: &[u8], columns: &[u32]) -> Option<usize> {
    let (rows, fields) = (be32(bytes, 0)? as usize, be32(bytes, 4)? as usize);
    let (data, stride) = (be32(bytes, 8)? as usize, be32(bytes, 12)? as usize);
    if fields != columns.len() || data != 16 + 12 * fields || rows == 0 || rows > 0xFFFF || stride == 0 || stride > 0x1000 {
        return None;
    }
    let mut hashes: Vec<u32> = (0..fields).map(|f| be32(bytes, 16 + 12 * f)).collect::<Option<_>>()?;
    let mut wanted = columns.to_vec();
    hashes.sort_unstable();
    wanted.sort_unstable();
    if hashes != wanted {
        return None;
    }
    let words = data + rows * stride;
    let mut end = words;
    for f in 0..fields {
        let info = be32(bytes, 16 + 12 * f + 8)?;
        if info & 0xFF != 6 {
            continue; // not a word
        }
        for row in 0..rows {
            let at = words + be32(bytes, data + row * stride + (info >> 16) as usize)? as usize;
            end = end.max(at + bytes.get(at..)?.iter().position(|&b| b == 0)? + 1);
        }
    }
    let end = end.next_multiple_of(ALIGN);
    (end <= bytes.len()).then_some(end)
}

/// The length of the archive at the start of `bytes`; None when there is none.
fn archive_length(bytes: &[u8]) -> Option<usize> {
    let length = be32(bytes, 4)? as usize;
    (bytes.starts_with(b"RARC") && be32(bytes, 8)? == 0x20 && length > 0x40 && length <= bytes.len()).then_some(length)
}

/// The one block of main.dol `length` knows: its load address and its bytes.
fn one<'a>(sections: &[(u32, &'a [u8])], name: &str, length: impl Fn(&[u8]) -> Option<usize>) -> Result<(u32, &'a [u8])> {
    let mut found = Vec::new();
    for &(base, bytes) in sections {
        let first = (base as usize).next_multiple_of(ALIGN) - base as usize;
        for at in (first..bytes.len()).step_by(ALIGN) {
            if let Some(size) = length(&bytes[at..]) {
                found.push((base + at as u32, &bytes[at..at + size]));
            }
        }
    }
    match found[..] {
        [block] => Ok(block),
        [] => bail!("main.dol holds no {name}"),
        _ => bail!("main.dol holds {} blocks that could be {name}", found.len()),
    }
}

/// The three blocks of main.dol: each file's name, its load address and its bytes.
pub(crate) fn blocks(dol: &[u8]) -> Result<[(&'static str, u32, &[u8]); 3]> {
    let sections = sections(dol);
    let (story, galaxy, archive) = ("StoryProgressTable.bcsv", "GalaxyInfoTable.bcsv", "ErrorMessageArchive.arc");
    let a = one(&sections, story, |bytes| bcsv_length(bytes, &STORY_COLUMNS))?;
    let b = one(&sections, galaxy, |bytes| bcsv_length(bytes, &GALAXY_COLUMNS))?;
    let c = one(&sections, archive, archive_length)?;
    Ok([(story, a.0, a.1), (galaxy, b.0, b.1), (archive, c.0, c.1)])
}

/// The NebulaData files of a release's main.dol, cooked.
pub fn tables(dol: &[u8], stats: &mut Stats) -> Result<Vec<(String, Vec<StoreItem>)>> {
    let mut files = Vec::new();
    for (name, _, bytes) in blocks(dol)? {
        files.push((name.to_string(), cook_entry(&format!("{FOLDER}/{name}"), bytes.to_vec(), stats)?));
    }
    Ok(files)
}

/// A main.dol for the tests, of no game's bytes: one data section at 0x8053_A000 with the two tables (one row each) and an
/// archive with nothing in it, the tables `shift` bytes after where the American release has them.
#[cfg(test)]
pub(crate) fn sample(shift: usize) -> Vec<u8> {
    const BASE: usize = 0x8053_A000;
    const SIZE: usize = 0xE000;
    let mut dol = vec![0u8; HEADER + SIZE];
    for (table, value) in [(0, HEADER), (0x48, BASE), (0x90, SIZE)] {
        dol[table + 7 * 4..table + 7 * 4 + 4].copy_from_slice(&(value as u32).to_be_bytes());
    }
    let mut put = |address: usize, words: &[u32]| {
        let at = HEADER + address + shift - BASE;
        for (i, word) in words.iter().enumerate() {
            dol[at + i * 4..at + i * 4 + 4].copy_from_slice(&word.to_be_bytes());
        }
    };
    for (address, columns) in [(0x8053_C620, &STORY_COLUMNS[..]), (0x8053_C800, &GALAXY_COLUMNS[..])] {
        // Every column the same 32-bit word of the row but the first, which is text: "" (the words start with a NUL).
        let mut table = vec![1, columns.len() as u32, 16 + 12 * columns.len() as u32, 8];
        for (i, &hash) in columns.iter().enumerate() {
            table.extend([hash, 0xFFFF_FFFF, if i == 0 { 0x0000_0006 } else { 0x0004_0000 }]);
        }
        put(address, &table);
    }
    // The archive's header, one folder of no files called "" and its name's room.
    put(0x8053_DFE0, &[u32::from_be_bytes(*b"RARC"), 0x60, 0x20, 0x40, 0, 0, 0, 0]);
    put(0x8053_E000, &[1, 0x20, 0, 0x30, 0x10, 0x30, 0, 0, u32::from_be_bytes(*b"ROOT"), 0, 0, 0]);
    dol
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_blocks_are_found_wherever_the_release_has_them() {
        for shift in [0, 0x1600] {
            let dol = sample(shift);
            let found = blocks(&dol).unwrap();
            let at: Vec<usize> = found.iter().map(|b| b.1 as usize - shift).collect();
            assert_eq!(at, [0x8053_C620, 0x8053_C800, 0x8053_DFE0], "{shift:#x}");
            // The story table: 16 + 2 x 12 + one row of 8 + one NUL, to whole 32 bytes.
            assert_eq!(found.iter().map(|b| b.2.len()).collect::<Vec<_>>(), [0x40, 0x80, 0x60]);
            assert_eq!(tables(&dol, &mut Stats::default()).unwrap()[0].0, "StoryProgressTable.bcsv");
        }
    }

    #[test]
    fn a_main_dol_without_them_or_with_two_is_refused() {
        let error = |dol: &[u8]| blocks(dol).unwrap_err().to_string();
        assert_eq!(error(b"short"), "main.dol holds no StoryProgressTable.bcsv");
        let mut other = sample(0);
        let galaxy = HEADER + 0x8053_C800 - 0x8053_A000;
        other[galaxy + 16 + 12] ^= 1; // its second column's name
        assert_eq!(error(&other), "main.dol holds no GalaxyInfoTable.bcsv");
        let mut two = sample(0);
        let story = HEADER + 0x8053_C620 - 0x8053_A000;
        two.copy_within(story..story + 0x40, HEADER);
        assert_eq!(error(&two), "main.dol holds 2 blocks that could be StoryProgressTable.bcsv");
        // A section past the file's end and a row's word past its section: nothing read there.
        let mut cut = sample(0);
        cut.truncate(0x200);
        assert_eq!(error(&cut), "main.dol holds no StoryProgressTable.bcsv");
        let mut far = sample(0);
        far[story + 16 + 24..story + 16 + 28].copy_from_slice(&0xFFFF_0000u32.to_be_bytes());
        assert_eq!(error(&far), "main.dol holds no StoryProgressTable.bcsv");
    }
}
