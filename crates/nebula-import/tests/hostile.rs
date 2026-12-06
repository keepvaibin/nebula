//! The stored corpus of hostile files (N-2044; docs/plan/04-GATE-AND-MAIN.md section 3.2, "Bad files"): one small
//! file for each way a stranger's mod could make the cook hang, run out of memory or let the game read past what it
//! was given (the findings M-143 to M-169 of docs/audit-2026-11-17/A-findings-mods.md), each cooked as the mod check
//! cooks a mod's file (`overlay::cook_source`) and refused, within a time and the budget it runs under.
//!
//! tests/hostile/<case>/ holds the case's file and anything it reads beside it; tests/hostile/cases.tsv names each
//! case's row, its game path, its file and the refusal it gets. The files are made by the makers below
//! (`the_stored_corpus_is_the_makers` keeps them the same; NEBULA_HOSTILE_WRITE=1 writes them) and are where the
//! fuzz targets start (tools/fuzz, N-2046). The rows whose path is `import` are archives a player adds: the game's
//! importer reads them (runtime/src/mods_tests.cpp hostile_archives), not the cook.

#[path = "../../luma-validate/tests/common/mod.rs"]
mod common;

use luma_validate::budget::{self, Limits};
use luma_validate::Arg;
use nebula_import::cook::{kcl, overlay, refuse};
use std::path::{Path, PathBuf};
use std::sync::mpsc;
use std::time::{Duration, Instant};

/// The budget a case runs under: smaller than one mod file's (budget::MOD_FILE), so that the corpus stays light under
/// the sanitizers; what is proved is that the cook charges what a hostile file asks for, whatever the limit.
const LIMITS: Limits = Limits { bytes: 64 << 20, items: 1 << 20, depth: 64, steps: 1 << 24 };
/// The time a case may take, sanitizers and a busy machine included; each takes milliseconds on its own.
const MOST: Duration = Duration::from_secs(60);

fn corpus() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/hostile")
}

fn be16(v: u16) -> [u8; 2] {
    v.to_be_bytes()
}
fn be32(v: u32) -> [u8; 4] {
    v.to_be_bytes()
}
fn put_be32(f: &mut [u8], at: usize, v: u32) {
    f[at..at + 4].copy_from_slice(&v.to_be_bytes());
}
fn put_le32(f: &mut [u8], at: usize, v: u32) {
    f[at..at + 4].copy_from_slice(&v.to_le_bytes());
}

/// M-145: one accessor of 4,194,304 positions (the most an accessor may hold) with no view, so made of zeros from
/// nothing in the file, named by 64 primitives: each read is 48 MiB, 3 GiB in all from 1.5 KB. Each read is charged.
fn gltf_accessor() -> Vec<u8> {
    let primitives = vec![r#"{"attributes": {"POSITION": 0}}"#; 64].join(", ");
    format!(
        r#"{{"asset": {{"version": "2.0"}}, "scene": 0, "scenes": [{{"nodes": [0]}}], "nodes": [{{"mesh": 0}}],
 "meshes": [{{"primitives": [{primitives}]}}],
 "accessors": [{{"componentType": 5126, "count": 4194304, "type": "VEC3", "min": [0, 0, 0], "max": [0, 0, 0]}}]}}
"#
    )
    .into_bytes()
}

/// M-146: a BRSTM of 16 million blocks of 0 bytes (the stream's form as modern_audio.rs's own test writes it).
fn brstm_blocks() -> Vec<u8> {
    let mut f = vec![0u8; 0x40];
    f[..4].copy_from_slice(b"RSTM");
    f[4..6].copy_from_slice(&[0xFE, 0xFF]);
    let head = f.len();
    f.resize(head + 0x100, 0);
    f[head..head + 4].copy_from_slice(b"HEAD");
    let base = head + 8;
    put_be32(&mut f, 0x10, head as u32);
    put_be32(&mut f, base, 0x0100_0000);
    put_be32(&mut f, base + 4, 0x20);
    put_be32(&mut f, base + 0x10, 0x0100_0000);
    put_be32(&mut f, base + 0x14, 0x60);
    let info = base + 0x20;
    f[info] = 1; // PCM16
    f[info + 2] = 1; // one channel
    f[info + 4..info + 6].copy_from_slice(&32000u16.to_be_bytes());
    put_be32(&mut f, info + 0xC, 0x0100_0000);
    let data = head + 0x100 + 0x20;
    put_be32(&mut f, info + 0x10, data as u32);
    put_be32(&mut f, info + 0x14, 0x00FF_FFFF); // blocks
    put_be32(&mut f, info + 0x18, 0); // block size
    put_be32(&mut f, info + 0x1C, 1);
    put_be32(&mut f, info + 0x20, 2);
    put_be32(&mut f, info + 0x24, 1);
    put_be32(&mut f, info + 0x28, 0x20);
    let table = base + 0x60;
    f[table] = 1;
    put_be32(&mut f, table + 4, 0x0100_0000);
    put_be32(&mut f, table + 8, 0x70);
    put_be32(&mut f, base + 0x70, 0x0100_0000);
    put_be32(&mut f, base + 0x74, 0x90);
    f.resize(data, 0);
    f[data - 0x20..data - 0x1C].copy_from_slice(b"DATA");
    f.extend_from_slice(&[0u8; 0x20]);
    f
}

/// M-151: a FLAC whose STREAMINFO says 2^36 - 1 samples at 44.1 kHz (over a year), with no frame: refused from its
/// header, before any sample is made.
fn flac_long() -> Vec<u8> {
    let mut f = b"fLaC".to_vec();
    f.extend_from_slice(&[0x80, 0, 0, 34]);
    f.extend_from_slice(&be16(4096));
    f.extend_from_slice(&be16(4096));
    f.extend_from_slice(&[0; 6]);
    let packed: u64 = (44100u64 << 44) | (15u64 << 36) | 0xF_FFFF_FFFF;
    f.extend_from_slice(&packed.to_be_bytes());
    f.extend_from_slice(&[0; 16]);
    f
}

/// M-156: an audio archive whose one wave bank is number 4,294,967,280: the table that number sizes is charged first.
fn baa_wave_bank() -> Vec<u8> {
    let mut f = b"AA_<ws  ".to_vec();
    f.extend_from_slice(&be32(0xFFFF_FFF0));
    f.extend_from_slice(&be32(0));
    f.extend_from_slice(&be32(0));
    f.extend_from_slice(b">_AA");
    f
}

/// M-157: a layout animation of 200 parts, each of 255 curves, each of 255 targets, all one record of 16 keys: 2.1
/// billion keys from 7 KB.
fn brlan_shared() -> Vec<u8> {
    const CONTENTS: usize = 200;
    let contents_at = 20;
    let ca = contents_at + 4 * CONTENTS;
    let ia_rel = 24 + 4 * 255;
    let ta_rel = 8 + 4 * 255;
    let ia = ca + ia_rel;
    let ta = ia + ta_rel;
    let size = ta + 12 + 16 * 12;
    let mut b = vec![0u8; size];
    b[..4].copy_from_slice(b"pai1");
    put_be32(&mut b, 4, size as u32);
    b[8..10].copy_from_slice(&be16(60));
    b[14..16].copy_from_slice(&be16(CONTENTS as u16));
    put_be32(&mut b, 16, contents_at as u32);
    for c in 0..CONTENTS {
        put_be32(&mut b, contents_at + 4 * c, ca as u32);
    }
    b[ca..ca + 7].copy_from_slice(b"Hostile");
    b[ca + 20] = 255;
    for k in 0..255 {
        put_be32(&mut b, ca + 24 + 4 * k, ia_rel as u32);
    }
    b[ia..ia + 4].copy_from_slice(b"RLPA");
    b[ia + 4] = 255;
    for t in 0..255 {
        put_be32(&mut b, ia + 8 + 4 * t, ta_rel as u32);
    }
    b[ta + 4..ta + 6].copy_from_slice(&be16(16));
    put_be32(&mut b, ta + 8, 12);
    for k in 0..16 {
        b[ta + 12 + 12 * k..ta + 16 + 12 * k].copy_from_slice(&(k as f32).to_be_bytes());
    }
    let mut f = vec![0u8; 0x10];
    f[..4].copy_from_slice(b"RLAN");
    f[4..6].copy_from_slice(&[0xFE, 0xFF]);
    f[6..8].copy_from_slice(&be16(8));
    put_be32(&mut f, 8, (0x10 + size) as u32);
    f[0xC..0xE].copy_from_slice(&be16(0x10));
    f[0xE..0x10].copy_from_slice(&be16(1));
    f.extend_from_slice(&b);
    f
}

/// An archive (RARC) of one folder whose `entries` files are all one member, `name`: its bytes once, named by each.
fn rarc(entries: usize, name: &str, member: &[u8]) -> Vec<u8> {
    let up = |n: usize| n.div_ceil(0x20) * 0x20;
    let folders_rel = 0x20;
    let entries_rel = folders_rel + 0x10;
    let strings_rel = up(entries_rel + 0x14 * entries);
    let mut strings = b"ROOT\0".to_vec();
    let name_at = strings.len();
    strings.extend_from_slice(name.as_bytes());
    strings.push(0);
    let strings_size = up(strings.len());
    strings.resize(strings_size, 0);
    let data_rel = strings_rel + strings_size;
    let data_size = up(member.len());
    let mut f = vec![0u8; 0x20 + data_rel + data_size];
    f[..4].copy_from_slice(b"RARC");
    let total = f.len() as u32;
    put_be32(&mut f, 4, total);
    put_be32(&mut f, 8, 0x20);
    put_be32(&mut f, 0x0C, data_rel as u32);
    put_be32(&mut f, 0x10, data_size as u32);
    put_be32(&mut f, 0x14, data_size as u32);
    put_be32(&mut f, 0x20, 1);
    put_be32(&mut f, 0x24, folders_rel as u32);
    put_be32(&mut f, 0x28, entries as u32);
    put_be32(&mut f, 0x2C, entries_rel as u32);
    put_be32(&mut f, 0x30, strings_size as u32);
    put_be32(&mut f, 0x34, strings_rel as u32);
    f[0x38..0x3A].copy_from_slice(&be16(entries as u16));
    let folder = 0x20 + folders_rel;
    f[folder..folder + 4].copy_from_slice(b"ROOT");
    f[folder + 0x0A..folder + 0x0C].copy_from_slice(&be16(entries as u16));
    for e in 0..entries {
        let at = 0x20 + entries_rel + 0x14 * e;
        f[at..at + 2].copy_from_slice(&be16(e as u16));
        put_be32(&mut f, at + 4, (0x01 << 24) | name_at as u32);
        put_be32(&mut f, at + 8, 0);
        put_be32(&mut f, at + 12, member.len() as u32);
    }
    f[0x20 + strings_rel..0x20 + strings_rel + strings_size].copy_from_slice(&strings);
    f[0x20 + data_rel..0x20 + data_rel + member.len()].copy_from_slice(member);
    f
}

/// M-158: archives 8 deep, each of 16 files that are all the one below: 4 KB at the bottom, 16^8 copies (16 TiB) in
/// all. Every level charges the one budget.
fn nested_archive() -> Vec<u8> {
    let mut f = rarc(16, "m.bin", &[0x55; 4096]);
    for _ in 1..8 {
        f = rarc(16, "m.arc", &f);
    }
    f
}

/// M-168: a cooked collision model (NCOL) of one triangle whose octree's first word points 256 MB past its end: it
/// reads and writes back the same, and its octree does not lie in it.
fn ncol_octree() -> Vec<u8> {
    let triangle = kcl::Triangle { corners: [[0.0, 0.0, 0.0], [0.0, 0.0, 100.0], [100.0, 0.0, 0.0]], attribute: 0 };
    let made = kcl::from_triangles(&[triangle]).expect("one triangle cooks");
    let mut ncol = if made.starts_with(kcl::MAGIC) { made } else { kcl::Ncol::from_disc(&made).expect("a disc collision model reads").to_bytes() };
    let octree_at = u32::from_le_bytes(ncol[28..32].try_into().unwrap()) as usize;
    put_le32(&mut ncol, octree_at, 0x0FFF_FFF0);
    ncol
}

/// M-168: a cooked recording (NGST) whose one frame names a name at 1000 of a 2-byte pool.
fn ngst_name() -> Vec<u8> {
    let mut f = vec![0u8; 16 + 32];
    f[..4].copy_from_slice(b"NGST");
    put_le32(&mut f, 4, 1);
    put_le32(&mut f, 8, 48);
    put_le32(&mut f, 12, 2);
    put_le32(&mut f, 16 + 24, 1000);
    f.extend_from_slice(&[0, 0]);
    f
}

/// M-168: a texture file holding a record (the game reads in place) of 16 by 16, one level, that says it is 2 GB.
fn bti_record() -> Vec<u8> {
    let mut f = vec![0u8; 0x20 + 64 + 16 * 16 * 4];
    let r = 0x20;
    f[r..r + 8].copy_from_slice(b"NbTextur");
    put_le32(&mut f, r + 8, 4);
    put_le32(&mut f, r + 12, 0x7FFF_FFFF);
    put_le32(&mut f, r + 16, 16);
    put_le32(&mut f, r + 20, 16);
    put_le32(&mut f, r + 24, 1);
    f
}

/// M-169: a cooked table (NTBL) of one column that says it has a billion rows, in 44 bytes.
fn ntbl_rows() -> Vec<u8> {
    let mut f = vec![0u8; 44];
    f[..4].copy_from_slice(b"NTBL");
    put_le32(&mut f, 4, 0x4000_0000);
    put_le32(&mut f, 8, 1);
    put_le32(&mut f, 12, 44);
    put_le32(&mut f, 16, 44);
    f
}

/// M-152, M-162: a screen pass whose loop never ends, and one of 100,000 turns a pixel.
fn post_json() -> Vec<u8> {
    b"{}".to_vec()
}
fn post_while() -> Vec<u8> {
    b"float4 post(PostIn i)\n{\n    float4 s = 0;\n    while (true) { s += scene(i.uv); }\n    return s;\n}\n".to_vec()
}
fn post_turns() -> Vec<u8> {
    b"float4 post(PostIn i)\n{\n    float4 s = 0;\n    for (int k = 0; k < 100000; k++) s += scene(i.uv + k * 0.0001);\n    return s;\n}\n".to_vec()
}

/// The sound file beside M-151's FLAC.
fn sound_json() -> Vec<u8> {
    br#"{"kind": "effect", "file": "Long.flac"}"#.to_vec()
}

/// M-143: a zip whose 66 MiB of zeros packs into some 66 KB: past 64 MiB unpacked, an archive gives at most 200 bytes
/// for each it holds.
fn zip_ratio() -> Vec<u8> {
    common::zip(&[common::file("Ratio/riivolution/ratio.xml", b"<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"), common::deflated("Ratio/Ratio/big.bin", &vec![0u8; 66 << 20])])
}

/// M-143: a zip naming one file twice: the second would write over the first.
fn zip_twice() -> Vec<u8> {
    common::zip(&[common::file("Twice/riivolution/twice.xml", b"<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"), common::file("Twice/Twice/a.arc", b"one"), common::file("Twice/Twice/a.arc", b"two")])
}

/// M-143: a zip of File.arc and file.arc: one file on a disk that folds case (Windows, the Mac), two elsewhere.
fn zip_case() -> Vec<u8> {
    common::zip(&[common::file("Case/riivolution/case.xml", b"<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"), common::file("Case/Case/File.arc", b"one"), common::file("Case/Case/file.arc", b"two")])
}

/// A zip whose names would leave the folder it unpacks into, or name a device or a link, beside the files of a mod:
/// none of those written anywhere, the mod imported.
fn zip_escape() -> Vec<u8> {
    let mut link = common::file("Escape/Escape/link.arc", b"../../../../escape-link.txt");
    link.unix_mode = Some(0o120777);
    let mut device = common::file("Escape/Escape/device.arc", b"");
    device.unix_mode = Some(0o020666);
    common::zip(&[
        common::file("Escape/riivolution/escape.xml", b"<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"),
        common::file("Escape/Escape/a.arc", b"kept"),
        common::file("../escape-up.txt", b"x"),
        common::file("Escape/../../escape-inner.txt", b"x"),
        common::file("/escape-root.txt", b"x"),
        common::file("C:/escape-drive.txt", b"x"),
        common::file("\\\\?\\C:\\escape-long.txt", b"x"),
        common::file("Escape\\..\\..\\escape-back.txt", b"x"),
        common::file("Escape/Escape/CON", b"x"),
        common::file("Escape/Escape/nul.txt", b"x"),
        common::file("Escape/Escape/com1.arc", b"x"),
        link,
        device,
    ])
}

/// M-143: a zip cut short inside a file's data (a download that stopped): refused, nothing kept.
fn zip_cut() -> Vec<u8> {
    let mut whole = common::zip(&[
        common::file("Cut/riivolution/cut.xml", b"<wiidisc version=\"1\"><id game=\"RMG\"/></wiidisc>"),
        common::deflated("Cut/Cut/big.arc", &(0..65536u32).map(|i| (i.wrapping_mul(2654435761) >> 24) as u8).collect::<Vec<u8>>()),
    ]);
    whole.truncate(whole.len() / 2);
    whole
}

type Maker = fn() -> Vec<u8>;

/// Each case's folder and its files with their makers.
fn makers() -> Vec<(&'static str, Vec<(&'static str, Maker)>)> {
    vec![
        ("m143-zip-ratio", vec![("Ratio.zip", zip_ratio as Maker)]),
        ("m143-zip-twice", vec![("Twice.zip", zip_twice as Maker)]),
        ("m143-zip-case", vec![("Case.zip", zip_case as Maker)]),
        ("m143-zip-escape", vec![("Escape.zip", zip_escape as Maker)]),
        ("m143-zip-cut", vec![("Cut.zip", zip_cut as Maker)]),
        ("m145-gltf-accessor", vec![("Hostile.kcl.gltf", gltf_accessor as Maker)]),
        ("m146-brstm-blocks", vec![("Hostile.brstm", brstm_blocks as Maker)]),
        ("m151-flac-long", vec![("Long.sound.json", sound_json as Maker), ("Long.flac", flac_long as Maker)]),
        ("m156-baa-wave-bank", vec![("Hostile.baa", baa_wave_bank as Maker)]),
        ("m157-brlan-shared", vec![("Hostile.brlan", brlan_shared as Maker)]),
        ("m158-nested-archive", vec![("Hostile.arc", nested_archive as Maker)]),
        ("m168-ncol-octree", vec![("Hostile.kcl", ncol_octree as Maker)]),
        ("m168-ngst-name", vec![("Hostile.gst", ngst_name as Maker)]),
        ("m168-bti-record", vec![("Hostile.bti", bti_record as Maker)]),
        ("m169-ntbl-rows", vec![("Hostile.tbl", ntbl_rows as Maker)]),
        ("m152-post-while", vec![("Loop.json", post_json as Maker), ("Loop.hlsl", post_while as Maker)]),
        ("m162-post-turns", vec![("Turns.json", post_json as Maker), ("Turns.hlsl", post_turns as Maker)]),
    ]
}

/// A case of cases.tsv: its folder, row, game path, file and the refusal (a `why` phrase; `Cook.Failed: <words>`
/// for a fault the cook says in words, the words in its detail).
struct Case {
    folder: String,
    row: String,
    path: String,
    file: String,
    refusal: String,
}

fn cases() -> Vec<Case> {
    let text = std::fs::read_to_string(corpus().join("cases.tsv")).expect("tests/hostile/cases.tsv");
    text.lines()
        .filter(|l| !l.starts_with('#') && !l.trim().is_empty())
        .skip(1)
        .map(|l| {
            let f: Vec<&str> = l.trim_end_matches('\r').split('\t').collect();
            assert_eq!(f.len(), 5, "cases.tsv: {l}");
            Case { folder: f[0].into(), row: f[1].into(), path: f[2].into(), file: f[3].into(), refusal: f[4].into() }
        })
        .collect()
}

#[test]
fn the_stored_corpus_is_the_makers() {
    let write = std::env::var_os("NEBULA_HOSTILE_WRITE").is_some();
    for (folder, files) in makers() {
        for (name, make) in files {
            let path = corpus().join(folder).join(name);
            let made = make();
            if write {
                std::fs::create_dir_all(path.parent().unwrap()).unwrap();
                std::fs::write(&path, &made).unwrap();
            }
            let stored = std::fs::read(&path).unwrap_or_else(|e| panic!("{}: {e} (NEBULA_HOSTILE_WRITE=1 writes the corpus)", path.display()));
            assert!(stored == made, "{} is not what its maker makes", path.display());
        }
    }
    // Every case has its folder, and every folder its case.
    let listed: Vec<String> = cases().into_iter().map(|c| c.folder).collect();
    let made: Vec<&str> = makers().into_iter().map(|(f, _)| f).collect();
    for f in &made {
        assert!(listed.iter().any(|l| l == f), "{f} has no line in cases.tsv");
    }
    for l in &listed {
        assert!(made.contains(&l.as_str()), "cases.tsv names {l}, which no maker makes");
    }
}

/// What the cook said of a case: its phrase, the detail of a fault said in words, and how long it took.
fn cook(case: &Case) -> Result<(String, String, Duration), String> {
    let folder = corpus().join(&case.folder);
    let source = folder.join(&case.file);
    let bytes = std::fs::read(&source).map_err(|e| format!("{}: {e}", source.display()))?;
    let path = case.path.clone();
    let (send, receive) = mpsc::channel();
    std::thread::Builder::new()
        .name(case.folder.clone())
        .spawn(move || {
            let _budget = budget::scope(LIMITS);
            let start = Instant::now();
            let said = match std::panic::catch_unwind(|| overlay::cook_source(&path, &source, &bytes, None, None)) {
                Ok(Ok(made)) => Err(format!("it cooked into {made} files")),
                Ok(Err(error)) => {
                    let took = start.elapsed();
                    match refuse::refusal_of(&error) {
                        Some(finding) => {
                            let arg = |name: &str| {
                                finding.args.iter().find(|(n, _)| *n == name).map_or(String::new(), |(_, a)| match a {
                                    Arg::Phrase(p) => p.to_string(),
                                    Arg::Text(t) => t.clone(),
                                })
                            };
                            Ok((arg("why"), arg("detail"), took))
                        }
                        None => Ok(("(not a refusal)".to_string(), format!("{error:#}"), took)),
                    }
                }
                Err(_) => Err("the cook panicked".to_string()),
            };
            let _ = send.send(said);
        })
        .expect("a thread");
    receive.recv_timeout(MOST).unwrap_or_else(|_| Err(format!("it did not end within {} s", MOST.as_secs())))
}

#[test]
fn every_hostile_file_is_refused_within_its_bounds() {
    let mut wrong = Vec::new();
    for case in cases().into_iter().filter(|c| c.path != "import") {
        match cook(&case) {
            Ok((why, detail, took)) => {
                let (phrase, words) = case.refusal.split_once(": ").map_or((case.refusal.as_str(), ""), |(p, w)| (p, w));
                if why != phrase || !detail.contains(words) {
                    wrong.push(format!("{} ({}): refused as {why} {detail:?}, not {}", case.folder, case.row, case.refusal));
                } else {
                    eprintln!("{} ({}): {} in {:.1} ms", case.folder, case.row, case.refusal, took.as_secs_f64() * 1000.0);
                }
            }
            Err(why) => wrong.push(format!("{} ({}): {why}", case.folder, case.row)),
        }
    }
    assert!(wrong.is_empty(), "hostile files not refused as cases.tsv says:\n{}", wrong.join("\n"));
}
