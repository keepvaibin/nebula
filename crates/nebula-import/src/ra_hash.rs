// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The hash RetroAchievements knows a Wii disc by (rcheevos, rhash/hash_disc.c rc_hash_wii_disc), of the player's own
//! image, kept beside game.pak as `game.pak.rahash` for the achievements client. MD5 over the image's first 0x80 bytes,
//! the region code, and for each partition but the update one its title metadata and up to 1024 clusters of its data as
//! the disc stores them (encrypted; nod rebuilds them for the formats that keep them open).

use crate::DiscSource;
use anyhow::{bail, Result};
use nod::OpenOptions;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

const CLUSTER: u64 = 0x8000;
const CLUSTER_DATA: usize = 0x7C00;
const MOST_CLUSTERS: u64 = 1024;

pub fn wii_hash(source: &DiscSource) -> Result<String> {
    let mut disc = crate::open_disc(source, OpenOptions { rebuild_encryption: true, validate_hashes: false })?;
    hash_image(&mut disc)
}

fn at<R: Read + Seek>(disc: &mut R, offset: u64, length: usize) -> Result<Vec<u8>> {
    disc.seek(SeekFrom::Start(offset))?;
    let mut bytes = vec![0; length];
    disc.read_exact(&mut bytes)?;
    Ok(bytes)
}

fn be32(bytes: &[u8], offset: usize) -> u32 {
    u32::from_be_bytes([bytes[offset], bytes[offset + 1], bytes[offset + 2], bytes[offset + 3]])
}

fn hash_image<R: Read + Seek>(disc: &mut R) -> Result<String> {
    let mut md5 = Md5::new();
    let header = at(disc, 0, 0x80)?;
    // rc_hash hashes an open (decrypted) image another way; no release of this game is one.
    if header[0x61] != 0 {
        bail!("the image keeps its partitions open");
    }
    md5.update(&header);
    md5.update(&at(disc, 0x4E000, 4)?);
    let groups = at(disc, 0x40000, 32)?;
    let mut partitions = Vec::new();
    for group in 0..4 {
        let count = be32(&groups, group * 8);
        let table = u64::from(be32(&groups, group * 8 + 4)) << 2;
        if count > 64 {
            bail!("the partition table is not one");
        }
        for index in 0..u64::from(count) {
            let entry = at(disc, table + index * 8, 8)?;
            partitions.push((u64::from(be32(&entry, 0)) << 2, be32(&entry, 4)));
        }
    }
    if partitions.is_empty() {
        bail!("no partitions found");
    }
    for (start, kind) in partitions {
        if kind == 1 {
            continue; // the update partition
        }
        let tmd = at(disc, start + 0x2A4, 8)?;
        let tmd_size = (be32(&tmd, 0) as usize).min(CLUSTER_DATA);
        let tmd_offset = u64::from(be32(&tmd, 4)) << 2;
        md5.update(&at(disc, start + tmd_offset, tmd_size)?);
        let data = at(disc, start + 0x2B8, 8)?;
        // As rc_hash takes it: the data's offset as the partition header gives it.
        let offset = u64::from(be32(&data, 0)) << 2;
        let size = u64::from(be32(&data, 4)) << 2;
        for cluster in 0..(size / CLUSTER).min(MOST_CLUSTERS) {
            md5.update(&at(disc, offset + cluster * CLUSTER + 0x400, CLUSTER_DATA)?);
        }
    }
    Ok(md5.finish())
}

/// The sidecar of `pak`.
pub fn sidecar(pak: &Path) -> PathBuf {
    let mut name = pak.as_os_str().to_owned();
    name.push(".rahash");
    PathBuf::from(name)
}

/// RFC 1321; the hash RetroAchievements uses, not a protection.
struct Md5 {
    state: [u32; 4],
    block: [u8; 64],
    held: usize,
    length: u64,
}

impl Md5 {
    fn new() -> Self {
        Md5 { state: [0x6745_2301, 0xEFCD_AB89, 0x98BA_DCFE, 0x1032_5476], block: [0; 64], held: 0, length: 0 }
    }

    fn update(&mut self, mut bytes: &[u8]) {
        self.length = self.length.wrapping_add(bytes.len() as u64);
        while !bytes.is_empty() {
            let take = (64 - self.held).min(bytes.len());
            self.block[self.held..self.held + take].copy_from_slice(&bytes[..take]);
            self.held += take;
            bytes = &bytes[take..];
            if self.held == 64 {
                self.round();
                self.held = 0;
            }
        }
    }

    fn round(&mut self) {
        const SHIFTS: [u32; 16] = [7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21];
        let mut words = [0u32; 16];
        for (word, bytes) in words.iter_mut().zip(self.block.chunks_exact(4)) {
            *word = u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
        }
        let [mut a, mut b, mut c, mut d] = self.state;
        for i in 0..64 {
            let (mix, word) = match i / 16 {
                0 => ((b & c) | (!b & d), i),
                1 => ((d & b) | (!d & c), (5 * i + 1) % 16),
                2 => (b ^ c ^ d, (3 * i + 5) % 16),
                _ => (c ^ (b | !d), (7 * i) % 16),
            };
            // floor(abs(sin(i + 1)) * 2^32)
            let constant = (((i + 1) as f64).sin().abs() * 4_294_967_296.0) as u32;
            let sum = a.wrapping_add(mix).wrapping_add(constant).wrapping_add(words[word]);
            a = d;
            d = c;
            c = b;
            b = b.wrapping_add(sum.rotate_left(SHIFTS[(i / 16) * 4 + i % 4]));
        }
        for (held, value) in self.state.iter_mut().zip([a, b, c, d]) {
            *held = held.wrapping_add(value);
        }
    }

    fn finish(mut self) -> String {
        let bits = self.length.wrapping_mul(8);
        self.update(&[0x80]);
        while self.held != 56 {
            self.update(&[0]);
        }
        self.update(&bits.to_le_bytes());
        self.state.iter().flat_map(|word| word.to_le_bytes()).map(|byte| format!("{byte:02x}")).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    fn of(bytes: &[u8]) -> String {
        let mut md5 = Md5::new();
        md5.update(bytes);
        md5.finish()
    }

    #[test]
    fn md5_gives_the_rfc_vectors() {
        assert_eq!(of(b""), "d41d8cd98f00b204e9800998ecf8427e");
        assert_eq!(of(b"abc"), "900150983cd24fb0d6963f7d28e17f72");
        assert_eq!(of(b"12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
                   "57edf4a22be3c955ac49da2e2107b67a");
    }

    /// A made-up image with one update and one data partition: the hash is of the header, the region code, the data
    /// partition's title metadata and its clusters' data, and of nothing of the update partition's.
    #[test]
    fn the_disc_hash_takes_what_rc_hash_takes() {
        let mut image = vec![0u8; 0x70000];
        image[..6].copy_from_slice(b"RMGX01");
        image[0x4E000..0x4E004].copy_from_slice(&[0, 0, 0, 2]);
        let mut put = |offset: usize, value: u32| image[offset..offset + 4].copy_from_slice(&value.to_be_bytes());
        put(0x40000, 2);
        put(0x40004, 0x40020 >> 2);
        put(0x40020, 0x50000 >> 2);
        put(0x40024, 1);
        put(0x40028, 0x52000 >> 2);
        put(0x4002C, 0);
        put(0x502A4, 0x10); // the update partition has metadata too, which is not to be taken
        put(0x502A8, 0x400 >> 2);
        put(0x522A4, 0x40); // tmd size, offset
        put(0x522A8, 0x400 >> 2);
        put(0x522B8, 0x60000 >> 2); // data offset, size: two clusters
        put(0x522BC, 0x10000 >> 2);
        image[0x50400..0x50410].fill(5);
        image[0x52400..0x52440].fill(7);
        image[0x60000..].fill(9);
        let mut expected = image[..0x80].to_vec();
        expected.extend_from_slice(&[0, 0, 0, 2]);
        expected.extend_from_slice(&[7; 0x40]);
        expected.extend(std::iter::repeat_n(9u8, CLUSTER_DATA * 2));
        assert_eq!(hash_image(&mut Cursor::new(&image)).unwrap(), of(&expected));
        image[0x61] = 1;
        assert!(hash_image(&mut Cursor::new(&image)).is_err());
    }
}
