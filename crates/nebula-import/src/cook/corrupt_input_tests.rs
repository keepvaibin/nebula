//! Truncated, damaged and hostile files never panic the importer (INST-06): every reader of disc and mod bytes answers
//! a damaged file with an error. Each reader gets every truncation of a seed and seeds with bytes changed at random
//! (a fixed sequence, so a failure repeats), and a panic fails the test with the reader and the input's size.
//! Seeds: the mod examples' archives in the repository (their members as they are) and minimal headers of each format.

use super::{archive, model_ir, native_data, particle_json, particles, texture, Stats};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::Path;

struct Noise(u64);

impl Noise {
    fn next(&mut self) -> u64 {
        // xorshift64*
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        self.0.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }
}

type Reader = fn(&[u8]);

fn readers() -> Vec<(&'static str, Reader)> {
    vec![
        ("archive::expand", |b| drop(archive::expand(b))),
        ("archive::members", |b| drop(archive::members(b))),
        ("model_ir::read_file(bmd)", |b| drop(model_ir::read_file(b, model_ir::Source::Bmd, &mut Stats::default()))),
        ("model_ir::read_file(bdl)", |b| drop(model_ir::read_file(b, model_ir::Source::Bdl, &mut Stats::default()))),
        ("model_ir::read_shapes_only(bdl)", |b| drop(model_ir::read_shapes_only(b, model_ir::Source::Bdl))),
        ("model_ir::read_file(table)", |b| drop(model_ir::read_file(b, model_ir::Source::Table, &mut Stats::default()))),
        ("particles::read_jpc", |b| drop(particles::read_jpc(b, &mut Stats::default()))),
        ("particles::read_nptc", |b| drop(particles::read_nptc(b))),
        ("native_data::jpc_host", |b| drop(native_data::jpc_host(b))),
        ("native_data::bti_host", |b| drop(native_data::bti_host(b))),
        ("native_data::verify_nbti", |b| drop(native_data::verify_nbti(b))),
        ("native_data::font_native", |b| drop(native_data::font_native(b))),
        ("native_data::bas", |b| drop(native_data::bas(b))),
        ("native_data::cit", |b| drop(native_data::cit(b))),
        ("native_data::rhythm", |b| drop(native_data::rhythm(b, "brs"))),
        ("native_data::speaker", |b| drop(native_data::speaker(b, "bcsv"))),
        ("particle_json::names_index", |b| drop(particle_json::names_index(b))),
        ("texture::verify_record", |b| drop(texture::verify_record(b))),
        ("texture::authored_levels", |b| {
            let _ = texture::is_record(b) && texture::authored_levels(b);
        }),
        ("cook::pak_files", |b| drop(super::pak_files(b))),
        ("store_view::view_of_bytes", |b| drop(crate::store_view::view_of_bytes("game.pak", b))),
    ]
}

fn header(magic: &[u8], size: usize) -> Vec<u8> {
    let mut out = magic.to_vec();
    out.resize(size, 0);
    out
}

/// Minimal headers of every format, so the damaged inputs reach past each reader's first check.
fn format_seeds() -> Vec<Vec<u8>> {
    let mut seeds = Vec::new();
    // J3D: a model with each block tag, block sizes that point everywhere.
    for kind in [&b"J3D2bmd3"[..], b"J3D2bdl4", b"J3D2bmt3"] {
        let mut b = kind.to_vec();
        b.extend_from_slice(&0x400u32.to_be_bytes());
        b.extend_from_slice(&9u32.to_be_bytes());
        b.resize(0x20, 0);
        for tag in [b"INF1", b"VTX1", b"EVP1", b"DRW1", b"JNT1", b"SHP1", b"MAT3", b"TEX1", b"MDL3"] {
            b.extend_from_slice(tag);
            b.extend_from_slice(&0x40u32.to_be_bytes());
            b.resize(b.len() + 0x38, 0x01);
        }
        seeds.push(b);
    }
    // Particles (JPA 2-10 and its little-endian twin), with each block kind.
    for magic in [&b"JPAC2-10"[..], b"JPAc2-10"] {
        let mut b = header(magic, 0x10);
        b[8] = 0;
        b[9] = 1;
        b[0xB] = 1;
        for tag in [b"BEM1", b"FLD1", b"BSP1", b"ESP1", b"SSP1", b"ETX1", b"KFA1", b"TDB1", b"TEX1"] {
            b.extend_from_slice(tag);
            b.extend_from_slice(&0x30u32.to_be_bytes());
            b.resize(b.len() + 0x28, 0x02);
        }
        seeds.push(b);
    }
    seeds.push(header(&native_data_magic(particles::MAGIC), 0x80));
    seeds.push(header(b"NBTI", 0x80));
    seeds.push(header(b"RFNT", 0x80));
    seeds.push({
        let mut b = header(b"RFNT", 0x10);
        for tag in [b"FINF", b"TGLP", b"CWDH", b"CMAP"] {
            b.extend_from_slice(tag);
            b.extend_from_slice(&0x20u32.to_be_bytes());
            b.resize(b.len() + 0x18, 0x03);
        }
        b
    });
    seeds.push(header(native_data::BAS_MAGIC, 0x40));
    seeds.push(header(b"RARC", 0x80));
    seeds.push({
        let mut b = b"Yaz0".to_vec();
        b.extend_from_slice(&0x1000u32.to_be_bytes());
        b.resize(0x40, 0xFF);
        b
    });
    seeds.push(header(b"NEBULAPK", 0x100));
    seeds.push(vec![0u8; 0x100]);
    seeds.push(vec![0xFFu8; 0x100]);
    seeds
}

fn native_data_magic(word: u32) -> [u8; 4] {
    word.to_le_bytes()
}

/// The repository's mod example archives and the members inside them (models, animations, layouts) as they are.
fn file_seeds() -> Vec<Vec<u8>> {
    let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
    let mut seeds = Vec::new();
    for rel in [
        "tests/mods/anim/mods/ga-blink/layers/base/files/ObjectData/Kuribo.arc",
        "docs/modding/examples/a-new-galaxy/layers/base/files/StageData/OrbKingGalaxy.arc",
        "tests/hostile/m158-nested-archive/Hostile.arc",
        "tests/hostile/m168-bti-record/Hostile.bti",
    ] {
        let Ok(bytes) = std::fs::read(root.join(rel)) else { continue };
        let plain = if archive::is_compressed(&bytes) { archive::expand(&bytes).unwrap_or_default() } else { bytes.clone() };
        if let Ok(members) = archive::members(&plain) {
            seeds.extend(members.into_iter().take(16).map(|m| m.bytes));
        }
        seeds.push(bytes);
    }
    seeds
}

fn panics(reader: Reader, input: &[u8]) -> bool {
    catch_unwind(AssertUnwindSafe(|| reader(input))).is_err()
}

#[test]
fn damaged_files_answer_errors_never_panics() {
    let quiet = std::panic::take_hook();
    std::panic::set_hook(Box::new(|_| {}));
    let mut seeds = format_seeds();
    seeds.extend(file_seeds());
    let mut noise = Noise(0x9E37_79B9_7F4A_7C15);
    let mut found = Vec::new();
    for (name, reader) in readers() {
        for seed in &seeds {
            // Every truncation of the first 512 bytes, then every 61st length to the end.
            let mut cuts: Vec<usize> = (0..seed.len().min(512)).collect();
            cuts.extend((512..seed.len()).step_by(61));
            for cut in cuts {
                if panics(reader, &seed[..cut]) {
                    found.push(format!("{name}: {} of {} bytes", cut, seed.len()));
                    break;
                }
            }
            // Bytes changed at random: 24 inputs a seed, 1 to 8 bytes each.
            for _ in 0..24 {
                let mut damaged = seed.clone();
                if damaged.is_empty() {
                    break;
                }
                for _ in 0..1 + noise.next() % 8 {
                    let at = (noise.next() as usize) % damaged.len();
                    damaged[at] = noise.next() as u8;
                }
                if panics(reader, &damaged) {
                    found.push(format!("{name}: a {}-byte input with changed bytes", damaged.len()));
                    break;
                }
            }
        }
    }
    std::panic::set_hook(quiet);
    found.dedup();
    assert!(found.is_empty(), "readers that panicked on a damaged file:\n{}", found.join("\n"));
}
