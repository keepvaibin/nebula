// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! Imports of a made-up disc of models and films. What they really hold (memory.rs) is counted by the allocator, on a
//! machine that says it has little memory and many processors, and each large piece of work against what it is lent.

use super::*;
use std::alloc::{GlobalAlloc, Layout, System};
use std::cell::Cell;
use std::sync::atomic::{AtomicIsize, Ordering::SeqCst};

/// The test binary's allocator: the system's, with what is held counted, for all and for each thread.
struct Counted;

static HELD: AtomicIsize = AtomicIsize::new(0);
static MOST: AtomicIsize = AtomicIsize::new(0);

thread_local! {
    static HERE: Cell<(isize, isize)> = const { Cell::new((0, 0)) };
}

fn count(bytes: isize) {
    let now = HELD.fetch_add(bytes, SeqCst) + bytes;
    MOST.fetch_max(now, SeqCst);
    let _ = HERE.try_with(|here| {
        let now = here.get().0 + bytes;
        here.set((now, here.get().1.max(now)));
    });
}

// SAFETY: every call goes on to the system's allocator as it came; beside it only numbers are added.
unsafe impl GlobalAlloc for Counted {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        count(layout.size() as isize);
        System.alloc(layout)
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        count(layout.size() as isize);
        System.alloc_zeroed(layout)
    }
    unsafe fn dealloc(&self, at: *mut u8, layout: Layout) {
        count(-(layout.size() as isize));
        System.dealloc(at, layout);
    }
    unsafe fn realloc(&self, at: *mut u8, layout: Layout, size: usize) -> *mut u8 {
        // Both blocks are there while the bytes are carried over.
        count(size as isize);
        let new = System.realloc(at, layout, size);
        count(-(layout.size() as isize));
        new
    }
}

#[global_allocator]
static ALLOCATOR: Counted = Counted;

/// What each piece of work was lent, and the most it took.
static TOOK: std::sync::Mutex<Vec<(u64, u64)>> = std::sync::Mutex::new(Vec::new());

thread_local! {
    static BEFORE: Cell<isize> = const { Cell::new(0) };
}

/// This thread was lent memory (memory.rs borrow): what it holds is counted from here.
pub(super) fn is_lent() {
    HERE.with(|here| {
        BEFORE.set(here.get().0);
        here.set((here.get().0, here.get().0));
    });
}

pub(super) fn is_given_back(bytes: u64) {
    let took = HERE.with(|here| here.get().1 - BEFORE.get()) as u64;
    TOOK.lock().unwrap_or_else(|e| e.into_inner()).push((bytes, took));
}

const MB: u64 = 1 << 20;

// ---- A made-up disc: hills of a painted light each, as the game's planets are ----

fn put(bytes: &mut [u8], at: usize, value: u32) {
    bytes[at..at + 4].copy_from_slice(&value.to_be_bytes());
}

fn floats(values: impl IntoIterator<Item = f32>) -> Vec<u8> {
    values.into_iter().flat_map(f32::to_be_bytes).collect()
}

fn shorts(values: impl IntoIterator<Item = u16>) -> Vec<u8> {
    values.into_iter().flat_map(u16::to_be_bytes).collect()
}

/// A block of a model: its tag, `head` bytes whose words at `fields` say where the parts after them begin.
fn block(tag: &[u8; 4], count: u16, head: usize, parts: &[(usize, Vec<u8>)]) -> Vec<u8> {
    let mut out = vec![0u8; head];
    out[..4].copy_from_slice(tag);
    out[8..10].copy_from_slice(&count.to_be_bytes());
    for (field, bytes) in parts {
        out.resize(out.len().next_multiple_of(32), 0);
        let at = out.len() as u32;
        put(&mut out, *field, at);
        out.extend_from_slice(bytes);
    }
    out.resize(out.len().next_multiple_of(32), 0);
    let size = out.len() as u32;
    put(&mut out, 4, size);
    out
}

/// A table of one name.
fn name_of(name: &str) -> Vec<u8> {
    let mut out = shorts([1, 0xFFFF, 0, 8]);
    out.extend_from_slice(name.as_bytes());
    out.push(0);
    out
}

/// The hill's normal at a place of its square, which is a place of its picture as well.
fn slope(n: usize, u: f32, v: f32) -> [f32; 3] {
    let wave = 2.0 + n as f32 % 5.0;
    let d = [u, v].map(|x| -0.9 * (x * wave * std::f32::consts::TAU).cos());
    let length = (d[0] * d[0] + 1.0 + d[1] * d[1]).sqrt();
    [d[0] / length, 1.0 / length, d[1] / length]
}

/// A model of `side` by `side` squares under one picture of `texels` by `texels`, in which its light is painted.
fn hill(n: usize, side: usize, texels: usize) -> Vec<u8> {
    let across = side + 1;
    let places = || (0..across * across).map(|i| ((i % across) as f32 / side as f32, (i / across) as f32 / side as f32));
    let wave = 2.0 + n as f32 % 5.0;
    let high = |x: f32| 90.0 * (x * wave * std::f32::consts::TAU).sin() / wave;
    let positions = floats(places().flat_map(|(u, v)| [600.0 * u, high(u) + high(v), 600.0 * v]));
    let normals = floats(places().flat_map(|(u, v)| slope(n, u, v)));
    let coords = floats(places().flat_map(|(u, v)| [u, v]));
    let mut formats = vec![0u8; 4 * 16];
    for (at, (attribute, count)) in [(9, 1), (10, 0), (13, 1), (0xFF, 0)].into_iter().enumerate() {
        put(&mut formats, at * 16, attribute);
        put(&mut formats, at * 16 + 4, count);
        put(&mut formats, at * 16 + 8, 4);
    }
    let mut list = Vec::new();
    for row in 0..side {
        list.push(0x98u8);
        list.extend_from_slice(&(2 * across as u16).to_be_bytes());
        for i in 0..across {
            for corner in [row * across + i, (row + 1) * across + i] {
                list.extend(shorts([corner as u16; 3]));
            }
        }
    }
    list.resize(list.len().next_multiple_of(32), 0);
    // The material: one stage, the picture by the material's own (white) colour.
    let mut init = vec![0xFFu8; 0x14C];
    init[..5].copy_from_slice(&[1, 0xFF, 0, 0, 0]);
    for at in [0x84, 0xBC, 0xE4, 0x148] {
        init[at..at + 2].fill(0);
    }
    let stage = vec![0xFF, 15, 8, 10, 15, 0, 0, 0, 1, 0, 7, 4, 5, 7, 0, 0, 0, 1, 0, 0];
    // The picture: blocks of two neighbour values, laid as a checker, as the disc's own are dithered.
    let mut picture = Vec::new();
    for tile in 0..(texels / 8) * (texels / 8) {
        for part in 0..4 {
            let (x, y) = ((tile % (texels / 8)) * 8 + part % 2 * 4, (tile / (texels / 8)) * 8 + part / 2 * 4);
            let d = slope(n, (x as f32 + 2.0) / texels as f32, (y as f32 + 2.0) / texels as f32);
            let light = 0.35 + 0.6 * (0.5 * d[0] + 0.8 * d[1] + 0.3 * d[2]).max(0.0);
            let five = |v: f32| ((v * light * 31.0) as u16).clamp(1, 31);
            let colour = five(0.8) << 11 | five(0.9) << 6 | five(0.6);
            picture.extend(shorts([colour, colour - 0x0841]));
            picture.extend([0x11, 0x44, 0x11, 0x44]);
        }
    }
    let mut header = vec![0u8; 0x20];
    header[0] = 14;
    header[2..6].copy_from_slice(&shorts([texels as u16; 2]));
    header[0x14..0x16].copy_from_slice(&[1, 1]);
    header[0x18] = 1;
    put(&mut header, 0x1C, 0x20);
    header.extend(picture);

    let blocks = [
        block(b"INF1", 0, 0x18, &[(0x14, shorts([0x10, 0, 1, 0, 0x11, 0, 1, 0, 0x12, 0, 2, 0, 2, 0, 0, 0]))]),
        block(b"VTX1", 0, 0x40, &[(0x8, formats), (0xC, positions), (0x10, normals), (0x20, coords)]),
        block(b"EVP1", 0, 0x1C, &[]),
        block(b"DRW1", 1, 0x14, &[(0xC, vec![0]), (0x10, vec![0, 0])]),
        block(b"JNT1", 1, 0x18, &[(0xC, [vec![0, 0, 1, 0], floats([1.0; 3]), vec![0; 0x30]].concat()), (0x10, vec![0, 0]), (0x14, name_of("hill"))]),
        block(b"SHP1", 1, 0x2C, &[
            (0xC, [vec![0, 0, 0, 1], vec![0; 0x24]].concat()),
            (0x10, vec![0, 0]),
            (0x18, [9u32, 3, 10, 3, 13, 3, 0xFF, 0].iter().flat_map(|w| w.to_be_bytes()).collect()),
            (0x1C, vec![0, 0]),
            (0x24, vec![0; 8]),
            (0x28, [(list.len() as u32).to_be_bytes(), [0; 4]].concat()),
            (0x20, list),
        ]),
        block(b"MAT3", 1, 0x84, &[
            (0xC, init),
            (0x10, vec![0, 0]),
            (0x14, name_of("Hill_v")),
            (0x24, vec![1]),
            (0x34, vec![1]),
            (0x48, vec![0, 0]),
            (0x4C, vec![0, 0, 4, 0]),
            (0x58, vec![1]),
            (0x5C, stage),
            (0x70, vec![0, 1, 0, 0]),
        ]),
        block(b"TEX1", 1, 0x14, &[(0xC, header), (0x10, name_of("Hill"))]),
    ];
    let mut out = b"J3D2bdl4".to_vec();
    out.resize(0x20, 0);
    put(&mut out, 12, blocks.len() as u32);
    out.extend(blocks.concat());
    let size = out.len() as u32;
    put(&mut out, 8, size);
    out
}

/// The rows of the hills' materials: rock, whose painted light is taken out of its picture as the game's own is.
static HILLS: std::sync::Mutex<String> = std::sync::Mutex::new(String::new());

fn row_of(hill: &[u8]) -> String {
    let ir = model_ir::read_file(hill, model_ir::Source::Bdl, &mut Stats::default()).unwrap();
    let laid = debake_map::Laid::new(&ir).unwrap();
    let signature = laid.signature(&ir.materials[0], &art_split::split(&ir.materials[0]).unwrap()).0;
    format!("{signature:016x}\t\trock\t\tverified\ta made-up hill\thill\n")
}

/// The import's tables with the hills' rows for the materials', where a test made some.
pub(super) fn with_hills(mut tables: census_invariants::Tables) -> census_invariants::Tables {
    let rows = HILLS.lock().unwrap_or_else(|e| e.into_inner());
    if !rows.is_empty() {
        let text = format!("signature\tonly\tsubstance\tset\tstate\treason\tseen on\n{rows}");
        tables.materials = materials_table::Materials::parse(&text, &tables.substances).unwrap();
    }
    tables
}

/// An archive of one file.
fn archive_with(name: &str, member: &[u8]) -> Vec<u8> {
    let mut strings = b"ROOT\0".to_vec();
    strings.extend_from_slice(name.as_bytes());
    strings.push(0);
    strings.resize(strings.len().next_multiple_of(0x20), 0);
    let data = 0x60 + strings.len();
    let mut out = vec![0u8; 0x80];
    out[..4].copy_from_slice(b"RARC");
    for (at, value) in [(4, 0x20 + data + member.len()), (0xC, data), (0x10, member.len()), (0x20, 1), (0x24, 0x20), (0x28, 1), (0x2C, 0x40), (0x30, strings.len()), (0x34, 0x60)] {
        put(&mut out, at, value as u32);
    }
    out[0x40..0x44].copy_from_slice(b"ROOT");
    out[0x4B] = 1;
    put(&mut out, 0x64, 0x0100_0005);
    put(&mut out, 0x6C, member.len() as u32);
    out.extend(strings);
    out.extend_from_slice(member);
    out
}

/// A disc's system files, with the file table of `files` in ObjectData: each one's name, place and size.
fn system_of(files: &[(String, u64, u64)]) -> SystemArea {
    let mut names = b"\0ObjectData\0".to_vec();
    let mut fst = Vec::new();
    let mut node = |kind: u32, name: u32, a: u32, b: u32| [kind << 24 | name, a, b].iter().for_each(|w| fst.extend(w.to_be_bytes()));
    node(1, 0, 0, files.len() as u32 + 2);
    node(1, 1, 0, files.len() as u32 + 2);
    for (name, offset, length) in files {
        node(0, names.len() as u32, (offset >> 2) as u32, *length as u32);
        names.extend_from_slice(name.as_bytes());
        names.push(0);
    }
    fst.extend(names);
    let (dol, fst_offset, fst_size) = (dol::sample(0), 0x20000, fst.len());
    let mut bytes = vec![0u8; fst_offset + fst_size];
    bytes[..6].copy_from_slice(b"RMGE01");
    for (at, value) in [(0x420, 0x2480 >> 2), (0x424, fst_offset >> 2), (0x428, fst_size.div_ceil(4)), (0x42C, fst_size.div_ceil(4))] {
        put(&mut bytes, at, value as u32);
    }
    bytes[0x2480..0x2480 + dol.len()].copy_from_slice(&dol);
    bytes[fst_offset..].copy_from_slice(&fst);
    SystemArea { bytes, fst_offset, fst_size }
}

/// Hills of these sizes in turn (squares and texels a side), so many of them.
type Hills<'a> = (usize, &'a [(usize, usize)]);

/// The hills' archives, and their materials' rows for the import's tables.
fn archives_of((count, sizes): Hills) -> Vec<(String, Vec<u8>)> {
    let mut rows = std::collections::BTreeSet::new();
    let archives = (0..count).map(|n| {
        let (side, texels) = sizes[n % sizes.len()];
        let model = hill(n, side, texels);
        rows.insert(row_of(&model));
        (format!("Hill{n:02}.arc"), archive_with(&format!("Hill{n:02}.bdl"), &model))
    });
    let archives = archives.collect();
    *HILLS.lock().unwrap() = rows.into_iter().collect();
    archives
}

/// A file of the disc is about to be read: its name, where in it and how much. An error is the disc's.
type Reading<'a> = &'a mut dyn FnMut(&str, u64, usize) -> Result<()>;

/// A disc of `files` imported, as a disc in a file is: game.pak's hash and what was cooked.
fn import(files: Vec<(String, Vec<u8>)>, reading: Reading, progress: &mut dyn FnMut(u64, u64) -> bool) -> Result<(u64, Stats)> {
    let folder = tempfile::tempdir().unwrap();
    let mut disc = File::create(folder.path().join("disc")).unwrap();
    let (mut listed, mut at) = (Vec::new(), 0u64);
    for (name, bytes) in files {
        disc.write_all(&bytes).unwrap();
        disc.write_all(&vec![0; bytes.len().next_multiple_of(32) - bytes.len()]).unwrap();
        at += bytes.len().next_multiple_of(32) as u64;
        listed.push((name, at - bytes.len().next_multiple_of(32) as u64, bytes.len() as u64));
    }
    drop(disc);
    let system = system_of(&listed);
    let mut disc = File::open(folder.path().join("disc")).unwrap();
    let mut open = |file: &PakFile, visit: &mut dyn FnMut(&mut thp::Take) -> Result<()>| -> Result<()> {
        disc.seek(SeekFrom::Start(file.offset))?;
        let mut at = 0;
        visit(&mut |bytes| {
            reading(&file.path, at, bytes.len())?;
            at += bytes.len() as u64;
            Ok(disc.read_exact(bytes)?)
        })
    };
    let output = folder.path().join("game.pak");
    let mut stats = Stats::default();
    write_cooked_pak(&system, &mut open, &output, progress, &mut stats)?;
    Ok((texture::xxh64(&fs::read(&output).unwrap()), stats))
}

/// The most that was held while these hills were imported.
fn held_for(hills: Hills) -> u64 {
    let archives = archives_of(hills);
    let before = HELD.load(SeqCst);
    MOST.store(before, SeqCst);
    let (_, stats) = import(archives, &mut |_, _, _| Ok(()), &mut |_, _| true).unwrap();
    // The hills were cooked as the game's models are, not left out.
    assert!(stats.cooked_files >= hills.0 as u64, "{} of {} models cooked", stats.cooked_files, hills.0);
    (MOST.load(SeqCst) - before) as u64
}

/// Runs one of this binary's ignored tests by itself in a process of its own, for what is counted there is the whole
/// process's. What it printed.
fn by_itself(name: &str, set: &[(&str, &str)]) -> String {
    let ran = std::process::Command::new(std::env::current_exe().unwrap())
        .args([&format!("cook::made_disc_tests::{name}"), "--exact", "--ignored", "--nocapture", "--test-threads=1"])
        .envs(set.iter().copied())
        .output()
        .unwrap();
    let said = String::from_utf8_lossy(&ran.stdout).into_owned();
    assert!(ran.status.success() && said.contains("1 passed"), "{said}\n{}", String::from_utf8_lossy(&ran.stderr));
    said
}

/// Models of every size, and small ones under large pictures, whose work takes a hundred times what they are.
const MANY: Hills = (40, &[(130, 256), (60, 256), (110, 128), (20, 64)]);
const LARGE_PICTURES: Hills = (3, &[(20, 1024)]);

/// The least a machine is let have, and sixty-four threads: what is held stays within it, in every part of the import.
#[test]
fn an_import_keeps_to_the_machines_memory_whatever_its_processors() {
    print!("{}", by_itself("an_import_on_a_small_machine", &[(workers::VARIABLE, "64")]));
}

#[test]
#[ignore = "run by the test above in a process of its own"]
fn an_import_on_a_small_machine() {
    memory::pretend(1 << 30);
    let allowed = memory::allowed() / MB;
    let held: Vec<u64> = [MANY, LARGE_PICTURES].map(|hills| held_for(hills) / MB).into();
    println!("HELD {held:?} MB of {allowed} MB");
    assert!(held.iter().all(|&most| most <= allowed), "{held:?} MB were held, and {allowed} MB are let");
    // And no piece of work takes more than it says.
    let took = TOOK.lock().unwrap();
    let over: Vec<_> = took.iter().filter(|(lent, took)| *took > lent + lent / 8 + MB).map(|(lent, took)| (took / MB, lent / MB)).collect();
    assert!(took.len() > 60 && over.is_empty(), "{over:?}: MB taken, MB lent");
}

/// The game file is the disc's alone: its bytes do not know how many worked on it, nor how much room they had.
#[test]
fn a_game_file_is_the_same_whatever_workers_and_memory() {
    let hash = |workers: &str, memory_mb: &str| {
        let said = by_itself("an_import_says_its_game_files_hash", &[(workers::VARIABLE, workers), ("NEBULA_TEST_MEMORY_MB", memory_mb)]);
        said.lines().find_map(|l| l.split_once("HASH ")).unwrap().1.to_string()
    };
    let one = hash("1", "65536");
    for (workers, memory_mb) in [("2", "65536"), ("4", "2048"), ("16", "65536"), ("16", "1024"), ("64", "1024")] {
        assert_eq!(hash(workers, memory_mb), one, "{workers} workers and {memory_mb} MB");
    }
}

#[test]
#[ignore = "run by the test above in processes of its own"]
fn an_import_says_its_game_files_hash() {
    memory::pretend(std::env::var("NEBULA_TEST_MEMORY_MB").unwrap().parse::<u64>().unwrap() * MB);
    let mut files = archives_of((9, &[(60, 128), (90, 64), (20, 256)]));
    for (place, frames) in [(0, 400), (4, 7), (8, 1500)] {
        files.insert(place, (format!("Film{place}.thp"), thp::tests::made_film(frames, 100 * place)));
    }
    let (hash, stats) = import(files, &mut |_, _, _| Ok(()), &mut |_, _| true).unwrap();
    assert!(stats.cooked_files >= 12, "{} files cooked", stats.cooked_files);
    println!("HASH {hash:016x}");
}

/// The disc that cannot be read and the player's cancel stop a film where it is, and are said as they are; so is a store
/// that cannot be written.
#[test]
fn what_stops_a_film_is_said_as_it_is() {
    let film = || thp::tests::made_film(900, 0);
    let length = film().len() as u64;
    let files = || vec![("Film.thp".to_string(), film())];
    let why = |result: Result<(u64, Stats)>| format!("{:#}", result.err().unwrap());

    let said = why(import(files(), &mut |_, at, _| if at > length / 2 { bail!("sector 7 cannot be read") } else { Ok(()) }, &mut |_, _| true));
    assert!(said.contains("sector 7 cannot be read") && !said.contains("movie"), "{said}");

    let (far, stopped) = (Cell::new(0), Cell::new(false));
    let mut slowly = |_: &str, at: u64, _: usize| {
        if at > 4 && !stopped.get() {
            std::thread::sleep(std::time::Duration::from_millis(2));
        }
        far.set(far.get().max(at));
        Ok(())
    };
    let said = why(import(files(), &mut slowly, &mut |_, _| {
        stopped.set(far.get() > length / 20);
        !stopped.get()
    }));
    assert_eq!(said, "the import was cancelled");
    assert!(far.get() < length / 2, "read {} of {length} bytes on", far.get());

    let folder = tempfile::tempdir().unwrap();
    fs::write(folder.path().join("disc"), film()).unwrap();
    let (mut disc, mut store) = (File::open(folder.path().join("disc")).unwrap(), File::open(folder.path().join("disc")).unwrap());
    let file = PakFile { node: 0, path: "MovieData/Film.thp".into(), offset: 0, length };
    let mut open = |_: &PakFile, visit: &mut dyn FnMut(&mut thp::Take) -> Result<()>| visit(&mut |bytes| Ok(disc.read_exact(bytes)?));
    let said = format!("{:#}", place_film(&mut store, 0, &mut open, &file, &mut |_| Ok(())).unwrap_err());
    assert!(said.starts_with("MovieData/Film.thp cannot be written") && !said.contains("movie"), "{said}");
}
