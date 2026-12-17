//! Whole disc images of this file's own making, read as a player's are: one file or in parts, ISO or WBFS, with hash tables
//! that are right or not. They hold no byte of any game: their main.dol is one known in the tests only (`RELEASE`), under an
//! id no release has, as a renamed copy's is.

use super::*;
use std::collections::BTreeMap;

const DISC_ID: &str = "RMGT01";
/// The release these discs play as: `dol()`'s SHA-1 stands in for the real one's.
pub(crate) const RELEASE: Release = Release { game_id: RMGE01_GAME_ID, dol_sha1: &["a34111b0b43f3804a636b9485f649098da00e432"], region: "the tests" };

const SECTOR: usize = 0x8000;
const DATA: usize = 0x7C00;
const PARTITION: usize = 0x50000;
const FIRST_DATA_SECTOR: usize = (PARTITION + 0x20000) / SECTOR;
const SECTORS: usize = 64; // one group of the hash tables: 2 MiB
const FILES: [(&str, u32, u32); 2] = [("LayoutData/FileSelect.arc", 0x44000, 70_000), ("small.bin", 0x60000, 9)];

fn file(path: &str) -> Vec<u8> {
    let (_, offset, length) = FILES.iter().find(|f| f.0 == path).unwrap();
    (0..*length).map(|i| (i.wrapping_mul(31) ^ (i >> 8) ^ offset) as u8).collect()
}

/// A main.dol with the blocks the cook takes from it (cook/dol.rs), as in lib.rs's table_partition.
fn dol() -> Vec<u8> {
    crate::cook::dol::sample(0)
}

/// The game partition's data, as the game reads it.
fn partition_data() -> Vec<u8> {
    let mut data = vec![0u8; SECTORS * DATA];
    let mut put = |at: usize, bytes: &[u8]| data[at..at + bytes.len()].copy_from_slice(bytes);
    let mut fst = Vec::new();
    let nodes: [(u8, &str, u32, u32); 3] =
        [(1, "LayoutData", 0, 3), (0, "FileSelect.arc", FILES[0].1 >> 2, FILES[0].2), (0, "small.bin", FILES[1].1 >> 2, FILES[1].2)];
    let mut names = vec![0u8];
    for (kind, name, offset, length) in std::iter::once((1, "", 0, 4)).chain(nodes) {
        let at = if name.is_empty() { 0 } else { names.len() as u32 };
        fst.extend_from_slice(&(u32::from(kind) << 24 | at).to_be_bytes());
        fst.extend_from_slice(&offset.to_be_bytes());
        fst.extend_from_slice(&length.to_be_bytes());
        if !name.is_empty() {
            names.extend_from_slice(name.as_bytes());
            names.push(0);
        }
    }
    fst.extend_from_slice(&names);
    fst.resize(fst.len().next_multiple_of(4), 0);
    let mut boot = disc_header();
    boot.resize(BOOT_BIN_SIZE, 0);
    for (at, word) in [(0x420, 0x2480u32 >> 2), (0x424, 0x20000 >> 2), (0x428, fst.len() as u32 >> 2), (0x42c, fst.len() as u32 >> 2)] {
        boot[at..at + 4].copy_from_slice(&word.to_be_bytes());
    }
    put(0, &boot);
    put(0x2480, &dol());
    put(0x20000, &fst);
    for (path, offset, _) in FILES {
        put(offset as usize, &file(path));
    }
    data
}

fn disc_header() -> Vec<u8> {
    let mut header = vec![0u8; 0x400];
    header[..6].copy_from_slice(DISC_ID.as_bytes());
    header[0x18..0x1C].copy_from_slice(&0x5D1C_9EA3u32.to_be_bytes());
    header[0x20..0x20 + 11].copy_from_slice(b"A test game");
    header
}

/// AES-128 (FIPS 197), one way: what a disc's sectors and title key are stored under.
struct Aes([[u8; 16]; 11]);

impl Aes {
    fn double(x: u8) -> u8 {
        (x << 1) ^ if x & 0x80 != 0 { 0x1B } else { 0 }
    }

    /// The substitution of each byte: its inverse in the field, then the affine map.
    fn table() -> &'static [u8; 256] {
        static TABLE: std::sync::OnceLock<[u8; 256]> = std::sync::OnceLock::new();
        TABLE.get_or_init(|| {
            let mut table = [0x63u8; 256];
            let (mut p, mut q) = (1u8, 1u8);
            loop {
                p ^= Self::double(p);
                q ^= q << 1;
                q ^= q << 2;
                q ^= q << 4;
                q ^= if q & 0x80 != 0 { 0x09 } else { 0 };
                table[p as usize] = q ^ q.rotate_left(1) ^ q.rotate_left(2) ^ q.rotate_left(3) ^ q.rotate_left(4) ^ 0x63;
                if p == 1 {
                    return table;
                }
            }
        })
    }

    fn new(key: [u8; 16]) -> Self {
        let table = Self::table();
        let mut keys = [key; 11];
        let mut constant = 1u8;
        for round in 1..11 {
            let before = keys[round - 1];
            let turned = [13, 14, 15, 12].map(|i| table[before[i] as usize]);
            for i in 0..16 {
                let left = if i < 4 { turned[i] ^ if i == 0 { constant } else { 0 } } else { keys[round][i - 4] };
                keys[round][i] = before[i] ^ left;
            }
            constant = Self::double(constant);
        }
        Aes(keys)
    }

    fn block(&self, block: &mut [u8; 16]) {
        let table = Self::table();
        let add = |block: &mut [u8; 16], key: &[u8; 16]| block.iter_mut().zip(key).for_each(|(b, k)| *b ^= k);
        add(block, &self.0[0]);
        for round in 1..11 {
            let from = *block;
            for i in 0..16 {
                block[i] = table[from[(i + 4 * (i % 4)) % 16] as usize];
            }
            if round < 10 {
                for column in block.chunks_exact_mut(4) {
                    let all = column.iter().fold(0, |a, b| a ^ b);
                    let first = column[0];
                    for i in 0..4 {
                        let next = if i == 3 { first } else { column[i + 1] };
                        column[i] ^= all ^ Self::double(column[i] ^ next);
                    }
                }
            }
            add(block, &self.0[round]);
        }
    }

    fn chain(&self, mut before: [u8; 16], bytes: &mut [u8]) {
        for block in bytes.chunks_exact_mut(16) {
            let block: &mut [u8; 16] = block.try_into().unwrap();
            block.iter_mut().zip(before).for_each(|(b, v)| *b ^= v);
            self.block(block);
            before = *block;
        }
    }
}

fn sha1(bytes: &[u8]) -> [u8; 20] {
    Sha1::digest(bytes).into()
}

/// What is wrong with a disc's hash tables.
#[derive(Clone, Copy, PartialEq)]
enum Wrong {
    Nothing,
    /// The byte of the partition's data at this place was changed after the tables were made.
    Byte(usize),
    /// The last table is another disc's: no sector matches.
    LastTable,
    /// The same byte changed, and the title metadata names another last table, as a tool leaves it that writes files into a disc.
    Repacked(usize),
}

/// A whole disc image of `data`.
fn iso_of(mut data: Vec<u8>, wrong: Wrong) -> Vec<u8> {
    const KEY: [u8; 16] = *b"the tests' disc!";
    const RETAIL: [u8; 16] = [0xeb, 0xe4, 0x2a, 0x22, 0x5e, 0x85, 0x93, 0xe4, 0x48, 0xd9, 0xc5, 0x45, 0x73, 0x81, 0xaa, 0xf7];
    let mut iso = vec![0u8; (FIRST_DATA_SECTOR + SECTORS) * SECTOR];
    let mut put = |at: usize, bytes: &[u8]| iso[at..at + bytes.len()].copy_from_slice(bytes);
    put(0, &disc_header());
    for (at, word) in [(0x40000, 1), (0x40004, 0x40020 >> 2), (0x40020, PARTITION as u32 >> 2), (0x40024, 0)] {
        put(at, &u32::to_be_bytes(word));
    }
    // The ticket, then where the rest of the partition lies.
    put(PARTITION, &0x0001_0001u32.to_be_bytes());
    put(PARTITION + 0x140, b"Root-CA00000001-XS00000003");
    let mut title_key = KEY;
    Aes::new(RETAIL).chain([0; 16], &mut title_key);
    put(PARTITION + 0x1BF, &title_key);
    let size = SECTORS * SECTOR;
    for (i, word) in [0x208, 0x2C0 >> 2, 4, 0x4E0 >> 2, 0x8000 >> 2, 0x20000 >> 2, size >> 2].into_iter().enumerate() {
        put(PARTITION + 0x2A4 + i * 4, &(word as u32).to_be_bytes());
    }
    put(PARTITION + 0x2C0, &TMD_SIGNATURE_TYPE.to_be_bytes());
    put(PARTITION + 0x2C0 + TMD_CONTENT_COUNT_OFFSET, &1u16.to_be_bytes());
    put(PARTITION + 0x2C0 + TMD_CONTENT_RECORD_OFFSET + 6, &3u16.to_be_bytes());
    put(PARTITION + 0x2C0 + TMD_CONTENT_RECORD_OFFSET + 8, &(size as u64).to_be_bytes());
    // Four levels: each kilobyte of a sector, eight sectors, eight of those, and the last table of all.
    let firsts: Vec<[u8; 0x26C]> = data
        .chunks_exact(DATA)
        .map(|sector| {
            let mut table = [0u8; 0x26C];
            sector.chunks_exact(0x400).zip(table.chunks_exact_mut(20)).for_each(|(part, to)| to.copy_from_slice(&sha1(part)));
            table
        })
        .collect();
    let seconds: Vec<Vec<u8>> = firsts.chunks(8).map(|eight| eight.iter().flat_map(|t| sha1(t)).collect()).collect();
    let third: Vec<u8> = seconds.iter().flat_map(|t| sha1(t)).collect();
    let mut last = vec![0u8; 0x18000];
    last[..20].copy_from_slice(&sha1(if wrong == Wrong::LastTable { b"another disc" } else { &third }));
    put(PARTITION + 0x8000, &last);
    let named = if matches!(wrong, Wrong::Repacked(_)) { sha1(b"the disc before") } else { sha1(&last) };
    put(PARTITION + 0x2C0 + TMD_CONTENT_HASH.start, &named);
    if let Wrong::Byte(at) | Wrong::Repacked(at) = wrong {
        data[at] ^= 0xFF;
    }
    let aes = Aes::new(KEY);
    for (i, sector) in data.chunks_exact_mut(DATA).enumerate() {
        let mut hashes = [0u8; 0x400];
        hashes[..0x26C].copy_from_slice(&firsts[i]);
        hashes[0x280..0x320].copy_from_slice(&seconds[i / 8]);
        hashes[0x340..0x3E0].copy_from_slice(&third);
        aes.chain([0; 16], &mut hashes);
        aes.chain(hashes[0x3D0..0x3E0].try_into().unwrap(), sector);
        let at = (FIRST_DATA_SECTOR + i) * SECTOR;
        put(at, &hashes);
        put(at + 0x400, sector);
    }
    iso
}

/// The same disc as WBFS keeps it: its 2 MiB blocks behind a header and their map, in another order.
fn wbfs_of(iso: &[u8]) -> Vec<u8> {
    const BLOCK: usize = 2 << 20;
    let blocks = iso.len().div_ceil(BLOCK);
    let mut out = vec![0u8; (blocks + 1) * BLOCK];
    out[..4].copy_from_slice(b"WBFS");
    let sectors = (out.len() / 512) as u32;
    out[4..8].copy_from_slice(&sectors.to_be_bytes());
    (out[8], out[9], out[12]) = (9, 21, 1);
    out[512..512 + 0x100].copy_from_slice(&iso[..0x100]);
    for (i, block) in iso.chunks(BLOCK).enumerate() {
        let place = blocks - i;
        out[512 + 0x100 + i * 2..][..2].copy_from_slice(&(place as u16).to_be_bytes());
        out[place * BLOCK..][..block.len()].copy_from_slice(block);
    }
    out
}

/// `image` in parts cut at `cuts`, in a folder of its own; the first part's path.
fn written(folder: &Path, names: &[&str], image: &[u8], cuts: &[usize]) -> PathBuf {
    let ends = cuts.iter().copied().chain([image.len()]);
    let starts = std::iter::once(0).chain(cuts.iter().copied());
    for ((name, start), end) in names.iter().zip(starts).zip(ends) {
        fs::write(folder.join(name), &image[start..end]).unwrap();
    }
    folder.join(names[0])
}

/// The game's files in a cooked game.pak.
fn files_of(pak: &Path) -> BTreeMap<&'static str, Vec<u8>> {
    FILES.iter().map(|(path, _, _)| (*path, cook::store::read_file(pak, path).unwrap())).collect()
}

fn own_files() -> BTreeMap<&'static str, Vec<u8>> {
    FILES.iter().map(|(path, _, _)| (*path, file(path))).collect()
}

#[test]
fn the_tests_game_is_its_own_release() {
    assert_eq!(sha1_hex(&dol()), RELEASE.dol_sha1[0]);
    // FIPS 197's example.
    let mut block: [u8; 16] = std::array::from_fn(|i| (i * 0x11) as u8);
    Aes::new(std::array::from_fn(|i| i as u8)).block(&mut block);
    assert_eq!(block, [0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30, 0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a]);
}

#[test]
fn an_image_in_parts_imports_as_the_whole_one_does() {
    let iso = iso_of(partition_data(), Wrong::Nothing);
    let wbfs = wbfs_of(&iso);
    // Cut in the disc's header (which WBFS keeps in its second block here), and in the middle of a file.
    let in_a_file = (FIRST_DATA_SECTOR + 0x48000 / DATA) * SECTOR + 1234;
    let images: [(&[&str], &[u8], &[usize]); 5] = [
        (&["game.iso"], &iso, &[]),
        (&["game.iso", "game.iso.1", "game.iso.2"], &iso, &[0x21, in_a_file]),
        (&["game.part0.iso", "game.part1.iso"], &iso, &[in_a_file]),
        (&["game.wbfs"], &wbfs, &[]),
        (&["game.wbfs", "game.wbf1", "game.wbf2"], &wbfs, &[(2 << 20) + 0x33, wbfs.len() - 0x8001]),
    ];
    for (names, image, cuts) in images {
        let folder = tempfile::tempdir().unwrap();
        let path = written(folder.path(), names, image, cuts);
        for name in names {
            let identity = identify_input(&folder.path().join(name)).unwrap();
            assert!(identity.supported && identity.game_id == DISC_ID && identity.title == "A test game", "{name}: {}", identity.message);
        }
        let output = folder.path().join("game.pak");
        Partition::open(&path).unwrap().write_cooked_pak(&output, &mut |_, _| true).unwrap();
        assert_eq!(files_of(&output), own_files(), "{names:?}");
        if names.len() > 1 {
            fs::remove_file(folder.path().join(names[names.len() - 1])).unwrap();
            let failed = Partition::open(&path).and_then(|mut p| p.write_cooked_pak(&output, &mut |_, _| true));
            let reason = format!("{:#}", failed.map(|_| ()).unwrap_err());
            assert!(reason.contains(names[names.len() - 1]), "{reason}");
            assert_eq!(files_of(&output), own_files(), "the game before it stays");
        }
    }
}

/// D-2: what a disc is comes from one place, whichever setup asks: a program that is no release's is refused by both.
#[test]
fn a_disc_is_the_same_to_every_setup() {
    let folder = tempfile::tempdir().unwrap();
    let mut changed = partition_data();
    changed[0x2480 + 0x200] ^= 1;
    for (data, supported) in [(partition_data(), true), (changed, false)] {
        let path = written(folder.path(), &["game.iso"], &iso_of(data, Wrong::Nothing), &[]);
        let by_path = identify_input(&path).unwrap();
        let picked = DiscSource::of_files(vec![("from the picker".into(), File::open(&path).unwrap())]).unwrap();
        assert_eq!(identify_disc(&picked).unwrap().to_json(), by_path.to_json());
        assert_eq!(by_path.supported, supported, "{}", by_path.message);
        assert_eq!(Partition::open(&path).is_ok(), supported);
    }
}

/// D-5: a re-packed copy imports as it is, from the start and once; a damaged one is refused with the file's name.
#[test]
fn a_repacked_copy_is_read_without_its_tables_and_a_damaged_one_names_the_file() {
    let in_a_file = FILES[0].1 as usize + 40_000;
    let mut changed = own_files();
    changed.get_mut("LayoutData/FileSelect.arc").unwrap()[40_000] ^= 0xFF;
    for (wrong, expected) in [
        (Wrong::Nothing, Some(own_files())),
        (Wrong::LastTable, Some(own_files())),
        (Wrong::Repacked(in_a_file), Some(changed)),
        (Wrong::Byte(in_a_file), None),
    ] {
        let folder = tempfile::tempdir().unwrap();
        let path = written(folder.path(), &["game.iso"], &iso_of(partition_data(), wrong), &[]);
        assert!(identify_input(&path).unwrap().supported);
        let output = folder.path().join("game.pak");
        let mut starts = 0;
        let mut progress = |done: u64, _: u64| {
            starts += u32::from(done == 0);
            true
        };
        let mut partition = Partition::open(&path).unwrap();
        let plain = partition.write_pak(&output, &mut progress);
        if let Some(expected) = &expected {
            plain.unwrap();
            let pak = fs::read(&output).unwrap();
            for (name, offset, length) in FILES {
                assert_eq!(pak[offset as usize..][..length as usize], expected[name], "{name}");
            }
            partition.write_cooked_pak(&output, &mut progress).unwrap();
            assert_eq!(&files_of(&output), expected);
            assert_eq!(starts, 2, "each of the two started once");
        } else {
            for failed in [plain.map(|_| ()), partition.write_cooked_pak(&output, &mut progress).map(|_| ())] {
                let reason = format!("{:#}", failed.unwrap_err());
                assert!(reason.starts_with("LayoutData/FileSelect.arc is damaged in this disc image"), "{reason}");
            }
            assert!(!output.exists());
        }
    }
}

/// D-4: the fault is known by its kind. An error that only speaks of a hash is not one, nor is a read that failed otherwise.
#[test]
fn a_hash_mismatch_is_known_by_its_kind() {
    let io = |kind, text: &'static str| io::Error::new(kind, text);
    let from_nod = nod::Error::Io("Reading main.dol".into(), io(io::ErrorKind::InvalidData, "a block differs"));
    assert!(is_hash_mismatch(&anyhow::Error::new(from_nod).context("the game partition cannot be read")));
    assert!(is_hash_mismatch(&anyhow::Error::new(io(io::ErrorKind::InvalidData, "x")).context("a.arc cannot be read from the disc")));
    assert!(!is_hash_mismatch(&anyhow!("the import's hash of the file is wrong")));
    assert!(!is_hash_mismatch(&anyhow::Error::new(io(io::ErrorKind::UnexpectedEof, "Invalid H0 hash!"))));
}

/// The player's discs, named in NEBULA_TEST_DISCS (a `;` between them): each opens, and what its hash tables are is said.
#[test]
#[ignore = "needs a disc"]
fn a_dumped_disc_opens() {
    for path in std::env::var("NEBULA_TEST_DISCS").expect("NEBULA_TEST_DISCS").split(';') {
        let source = DiscSource::open(Path::new(path)).unwrap();
        let own = match Partition::from_disc_checked(&source, true) {
            Ok(partition) => partition.is_some(),
            Err(error) => {
                assert!(is_hash_mismatch(&error), "{path}: {error:#}");
                false
            }
        };
        println!("{path}: {} Its hash tables are its own: {own}.", identify_disc(&source).unwrap().message);
        Partition::from_disc(source).unwrap();
    }
}

/// The American release's blocks of main.dol, where Petari's symbols have them and byte for byte as long:
/// NEBULA_DISC_ISO=<US disc> cargo test --release -p nebula-import american -- --ignored
#[test]
#[ignore = "needs a disc"]
fn the_american_discs_blocks_are_petaris() {
    let path = std::env::var("NEBULA_DISC_ISO").expect("NEBULA_DISC_ISO names the American disc");
    let mut partition = Partition::open(Path::new(&path)).unwrap();
    assert_eq!(cooked_size(partition.file_bytes()), ROOM_NEEDED, "{} bytes of files", partition.file_bytes());
    partition
        .read_files(|system, _| {
            let found = cook::dol::blocks(cook::system_dol(system)?)?;
            let places: Vec<(u32, usize)> = found.iter().map(|b| (b.1, b.2.len())).collect();
            assert_eq!(places, [(0x8053_C620, 0x1E0), (0x8053_C800, 0xD20), (0x8053_DFE0, 0x9AC0)]);
            Ok(())
        })
        .unwrap();
}
