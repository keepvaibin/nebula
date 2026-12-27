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

/// No panic's words while it lives. The hook is the process's: one test at a time, or one's failure is told to nobody.
struct Quiet(Option<PanicHook>, #[allow(dead_code)] std::sync::MutexGuard<'static, ()>);
type PanicHook = Box<dyn Fn(&std::panic::PanicHookInfo<'_>) + Sync + Send>;

impl Quiet {
    fn begin() -> Quiet {
        static ONE: std::sync::Mutex<()> = std::sync::Mutex::new(());
        let one = ONE.lock().unwrap_or_else(|e| e.into_inner());
        let before = std::panic::take_hook();
        std::panic::set_hook(Box::new(|_| {}));
        Quiet(Some(before), one)
    }
}

impl Drop for Quiet {
    fn drop(&mut self) {
        if let Some(before) = self.0.take() {
            std::panic::set_hook(before);
        }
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
    let quiet = Quiet::begin();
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
    drop(quiet);
    found.dedup();
    assert!(found.is_empty(), "readers that panicked on a damaged file:\n{}", found.join("\n"));
}

/// A coloured triangle as a .glb that holds its data and its picture.
fn glb() -> Vec<u8> {
    let mut data = Vec::new();
    for v in [0.0f32, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 1.0] {
        data.extend_from_slice(&v.to_le_bytes());
    }
    for v in [0u16, 1, 2, 0] {
        data.extend_from_slice(&v.to_le_bytes());
    }
    let png = super::effects::tests::png();
    let at = data.len();
    data.extend_from_slice(&png);
    data.resize(data.len().next_multiple_of(4), 0);
    let mut json = format!(
        r#"{{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],"materials":[{{"name":"m","pbrMetallicRoughness":{{"baseColorTexture":{{"index":0}}}}}}],"textures":[{{"source":0}}],"images":[{{"bufferView":3,"mimeType":"image/png"}}],"meshes":[{{"primitives":[{{"attributes":{{"POSITION":0,"TEXCOORD_0":1}},"indices":2,"material":0}}]}}],"accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}},{{"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}},{{"bufferView":2,"componentType":5123,"count":3,"type":"SCALAR"}}],"bufferViews":[{{"buffer":0,"byteLength":36}},{{"buffer":0,"byteOffset":36,"byteLength":24}},{{"buffer":0,"byteOffset":60,"byteLength":6}},{{"buffer":0,"byteOffset":{at},"byteLength":{}}}],"buffers":[{{"byteLength":{}}}]}}"#,
        png.len(),
        data.len()
    )
    .into_bytes();
    json.resize(json.len().next_multiple_of(4), b' ');
    let mut out = b"glTF".to_vec();
    for word in [2, 28 + json.len() as u32 + data.len() as u32, json.len() as u32] {
        out.extend_from_slice(&word.to_le_bytes());
    }
    out.extend_from_slice(b"JSON");
    out.extend_from_slice(&json);
    out.extend_from_slice(&(data.len() as u32).to_le_bytes());
    out.extend_from_slice(b"BIN\0");
    out.extend_from_slice(&data);
    out
}

/// 400 samples of 16-bit sound with a loop.
fn wav() -> Vec<u8> {
    let mut out = b"RIFF\0\0\0\0WAVEfmt ".to_vec();
    out.extend_from_slice(&16u32.to_le_bytes());
    out.extend_from_slice(&[1, 0, 1, 0]);
    out.extend_from_slice(&32000u32.to_le_bytes());
    out.extend_from_slice(&64000u32.to_le_bytes());
    out.extend_from_slice(&[2, 0, 16, 0]);
    out.extend_from_slice(b"smpl");
    out.extend_from_slice(&60u32.to_le_bytes());
    let loops = out.len();
    out.resize(loops + 60, 0);
    out[loops + 28] = 1;
    out[loops + 44] = 40;
    out[loops + 48] = 200;
    out.extend_from_slice(b"data");
    out.extend_from_slice(&800u32.to_le_bytes());
    out.extend((0..400i32).flat_map(|i| (((i * 700) % 16000 - 8000) as i16).to_le_bytes()));
    let size = out.len() as u32 - 8;
    out[4..8].copy_from_slice(&size.to_le_bytes());
    out
}

/// What a mod cooks while the game runs (`assets.cook`, assets 1.2): the same, for each kind of source and place.
#[test]
fn a_damaged_source_cooked_while_playing_answers_an_error() {
    let sources = [
        ("ObjectData/Shown.glb", glb()),
        ("ObjectData/Shown.png", super::effects::tests::png()),
        ("Sounds/Tone.wav", wav()),
        ("AudioRes/Stream/Tone.wav", wav()),
    ];
    let _cook = super::COOK_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    // As cook_c::cook_one holds them.
    let _reading = super::refuse::reading();
    let _from_a_mod = super::refuse::mod_cook();
    let cook = |name: &str, bytes: &[u8]| {
        let _budget = super::budget::scope(super::budget::MOD_FILE);
        let result = super::overlay::cook_runtime(name, bytes.to_vec(), &mut Stats::default());
        super::refuse::take_facts();
        super::refuse::take_notes();
        result
    };
    for (name, bytes) in &sources {
        assert!(cook(name, bytes).is_ok(), "{name}: the whole file cooks: {:?}", cook(name, bytes).err());
    }
    let quiet = Quiet::begin();
    let mut noise = Noise(0x2F0C_1D5B_93A7_E681);
    let mut found = Vec::new();
    for (name, bytes) in &sources {
        let bad = |input: &[u8]| catch_unwind(AssertUnwindSafe(|| drop(cook(name, input)))).is_err();
        found.extend((0..bytes.len()).step_by(3).find(|&cut| bad(&bytes[..cut])).map(|cut| format!("{name}: cut at {cut}")));
        for round in 0..3000 {
            let mut damaged = bytes.clone();
            for _ in 0..1 + noise.next() % 6 {
                let at = (noise.next() as usize) % damaged.len();
                damaged[at] = [0, 0xFF, 0x7F, 0x80, b'9', noise.next() as u8][(noise.next() % 6) as usize];
            }
            if bad(&damaged) {
                found.push(format!("{name}: round {round}"));
                break;
            }
        }
    }
    drop(quiet);
    assert!(found.is_empty(), "sources that made the cooker panic:\n{}", found.join("\n"));
}
