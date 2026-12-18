//! The fluid pak, NFLD v1 (cook/fluid_pack.rs, audit 03 §4): its golden file, the bytes the engine's loader
//! (runtime/src/render/water/water_pak.cpp) is tested on, byte for byte; determinism; the canonical form; and every
//! hostile or broken file it must refuse, each fault planted on a good file and refused by the real reader.
//!
//! The golden file is runtime/src/render/water/water_pak_golden.inc (the C++ test includes it as a byte array). To
//! remake it after a deliberate format change: NEBULA_NFLD_BLESS=1 cargo test -p nebula-import --test fluid_pack_tests.

use nebula_import::cook::fluid_bodies::{BodyKind, FluidClass, DEPTH_DEEP, MOBILE_DEPTH_BYTES};
use nebula_import::cook::fluid_pack::*;
use std::path::PathBuf;

fn golden_path() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../runtime/src/render/water/water_pak_golden.inc")
}

fn spectrum(share: f32) -> PackWaves {
    PackWaves {
        wind_speed: WAVE_WIND_SPEED,
        fetch: WAVE_FETCH,
        direction: 0.0,
        peak_enhancement: WAVE_PEAK_ENHANCEMENT,
        spread: WAVE_SPREAD,
        choppiness: WAVE_CHOPPINESS * share,
        tiles: WAVE_TILES,
    }
}

const X: [f32; 3] = [1.0, 0.0, 0.0];
const Y: [f32; 3] = [0.0, 1.0, 0.0];
const Z: [f32; 3] = [0.0, 0.0, 1.0];

/// A 10 x 7 field with every kind of texel: dry (0), shallow, deep, and no bed (0xFFFF), and its coarse level.
fn golden_field() -> PackField {
    let (w, h) = (10u32, 7u32);
    let fine: Vec<u16> = (0..w * h)
        .map(|i| {
            let (x, y) = (i % w, i / w);
            if x == 0 {
                0
            } else if x == 9 && y > 3 {
                DEPTH_DEEP
            } else {
                (x * 400 + y * 37) as u16
            }
        })
        .collect();
    let (cw, ch) = (w.div_ceil(8), h.div_ceil(8));
    let mut coarse = vec![0u16; (cw * ch) as usize];
    for y in 0..h {
        for x in 0..w {
            let c = ((y / 8) * cw + x / 8) as usize;
            coarse[c] = coarse[c].max(fine[(y * w + x) as usize]);
        }
    }
    PackField { body: 0, width: w, height: h, coarse_width: cw, coarse_height: ch, coarse_factor: 8, texel: 25.0, origin: [-125.0, 0.0, -87.5], axis_u: X, axis_v: Z, up: Y, fine, coarse }
}

/// The golden stage: a bowl (water, an IceStep host, its depth field), a closed ring along a three-point rail, and a
/// fall with its ribbon. water_tests.cpp's test_pak_golden checks every value below as the C++ loader reads it.
fn golden() -> FluidPack {
    let sigma_a = [0.2224 / 100.0, 0.0565 / 100.0, 0.0092 / 100.0];
    let sigma_s = [0.010 / 100.0, 0.012 / 100.0, 0.015 / 100.0];
    let bowl = PackBody {
        kind: BodyKind::Bowl,
        class: FluidClass::Water,
        flags: BODY_ICESTEP | BODY_PHYSICS_OWNER,
        field: 0,
        origin: [0.0, 0.0, 0.0],
        axes: [X, Y, Z],
        size: [125.0, 0.0, 125.0],
        waves: 1.0,
        area: 49087.5,
        triangles: 0,
        ior: 1.333,
        sigma_a,
        sigma_s,
        g: 0.9,
        spectrum: spectrum(1.0),
        icestep_radius: ICESTEP_RADIUS,
        physics_count: 1,
        l_id: 7,
        zone_hash: zone_hash("GoldenGalaxy"),
        layer: 0,
        rail_first: 0,
        rail_count: 0,
        fall: NO_FALL,
    };
    let ring = PackBody {
        kind: BodyKind::Ring,
        flags: BODY_PHYSICS_OWNER | BODY_RAIL | BODY_RAIL_CLOSED,
        field: NO_FIELD,
        origin: [500.0, 200.0, -300.0],
        size: [1200.0, 0.0, 0.0],
        waves: 0.5,
        area: 0.0,
        spectrum: spectrum(0.5),
        icestep_radius: 0.0,
        l_id: 8,
        zone_hash: zone_hash("GoldenZone"),
        layer: 1,
        rail_first: 0,
        rail_count: 3,
        ..bowl.clone()
    };
    let fall = PackBody {
        kind: BodyKind::Fall,
        flags: BODY_FALL,
        field: NO_FIELD,
        origin: [0.0, 1700.0, 900.0],
        size: [200.0, 650.0, 10.0],
        waves: 0.0,
        area: 260000.0,
        triangles: 96,
        spectrum: spectrum(0.0),
        icestep_radius: 0.0,
        physics_count: 0,
        l_id: -1,
        zone_hash: zone_hash("GoldenZone"),
        layer: 31,
        fall: PackFall { lip: [[-200.0, 2350.0, 900.0], [200.0, 2350.0, 900.0]], drop: 1300.0, width: 400.0, v0: 120.0, scroll: [0.0, -0.0125], aeration_length: FALL_AERATION_LENGTH, down: [0.0, -1.0, 0.0] },
        ..bowl.clone()
    };
    let rail = |x: f32, a0: i32| PackRailPoint { points: [[x, 200.0, 0.0], [x - 50.0, 200.0, 0.0], [x + 50.0, 200.0, 0.0]], args: [a0, 12, -1, -1, -1, -1, -1, -1] };
    FluidPack {
        stage: "GoldenGalaxy".into(),
        tier: Tier::Desktop,
        clarity: 2200.0,
        bodies: vec![bowl, ring, fall],
        rails: vec![rail(0.0, 1200), rail(1000.0, 1100), rail(2000.0, 1000)],
        fields: vec![golden_field()],
    }
}

fn hex_inc(bytes: &[u8]) -> String {
    let mut s = String::from("// SPDX-License-Identifier: GPL-3.0-only\n// NFLD v2 golden file, made by crates/nebula-import/tests/fluid_pack_tests.rs (NEBULA_NFLD_BLESS=1); do not edit.\n");
    for line in bytes.chunks(16) {
        let cells: Vec<String> = line.iter().map(|b| format!("0x{b:02x},")).collect();
        s.push_str(&cells.join(" "));
        s.push('\n');
    }
    s
}

fn parse_inc(text: &str) -> Vec<u8> {
    text.lines()
        .filter(|l| !l.starts_with("//"))
        .flat_map(|l| l.split(',').map(str::trim).filter(|c| !c.is_empty()).map(|c| u8::from_str_radix(c.trim_start_matches("0x"), 16).unwrap()).collect::<Vec<_>>())
        .collect()
}

/// A file's size and checksum set again after a planted change, so the reader's deeper checks meet it.
fn reseal(mut b: Vec<u8>) -> Vec<u8> {
    let n = b.len() as u32;
    b[16..20].copy_from_slice(&n.to_le_bytes());
    let crc = pack_crc(&b);
    b[56..60].copy_from_slice(&crc.to_le_bytes());
    b
}

fn put_u32(b: &mut [u8], at: usize, v: u32) {
    b[at..at + 4].copy_from_slice(&v.to_le_bytes());
}

// ---------------------------------------------------------------------------------------------------------------
// The golden file: the Rust writer's bytes are the file's, and the C++ loader is tested on that file.

#[test]
fn the_golden_file_is_the_writers_bytes() {
    let bytes = write(&golden()).unwrap();
    let path = golden_path();
    if std::env::var_os("NEBULA_NFLD_BLESS").is_some() {
        std::fs::write(&path, hex_inc(&bytes)).unwrap();
    }
    let text = std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e} (bless it with NEBULA_NFLD_BLESS=1)", path.display()));
    let file = parse_inc(&text);
    assert_eq!(file.len(), bytes.len(), "the golden file's size");
    if let Some(at) = file.iter().zip(&bytes).position(|(a, b)| a != b) {
        panic!("the golden file differs from the writer at byte {at}: {:#04x} against {:#04x}", file[at], bytes[at]);
    }
    assert_eq!(read(&file).unwrap(), golden());
}

#[test]
fn the_golden_header_is_where_the_format_puts_it() {
    let b = write(&golden()).unwrap();
    let u = |at: usize| u32::from_le_bytes(b[at..at + 4].try_into().unwrap());
    assert_eq!(&b[..4], b"NFLD");
    assert_eq!(u(4), 2, "version");
    assert_eq!(u(8), 0, "desktop");
    assert_eq!(u(12), 96);
    assert_eq!(u(16) as usize, b.len());
    assert_eq!((u(20), u(24), u(28)), (3, 3, 1), "bodies, rail points, fields");
    assert_eq!(f32::from_bits(u(32)), 2200.0);
    assert_eq!(u(36), 2 * (70 + 2), "the depth texels' bytes");
    assert_eq!((u(40), u(44), u(48), u(52)), (96, 96 + 3 * 256, 96 + 3 * 256 + 3 * 80, 96 + 3 * 256 + 3 * 80 + 96));
    assert_eq!(u(56), pack_crc(&b));
    assert_eq!(&b[64..76], b"GoldenGalaxy");
    assert!(b[76..96].iter().all(|&x| x == 0));
    for at in [40usize, 44, 48, 52] {
        assert_eq!(u(at) % 16, 0, "every section on a 16-byte boundary");
    }
    assert_eq!(b.len() % 16, 0);
    // The fall's ribbon at its record's place (body 2, offset 176): lip[0].x and the aeration length.
    let fall = 96 + 2 * 256;
    assert_eq!(f32::from_bits(u(fall + 176)), -200.0);
    assert_eq!(f32::from_bits(u(fall + 220)), FALL_AERATION_LENGTH);
    assert_eq!(u(fall), kind_code(BodyKind::Fall));
}

// ---------------------------------------------------------------------------------------------------------------
// Determinism and the canonical form.

#[test]
fn the_writer_is_deterministic_and_the_reader_canonical() {
    let a = write(&golden()).unwrap();
    for _ in 0..8 {
        assert_eq!(write(&golden()).unwrap(), a);
    }
    assert_eq!(write(&read(&a).unwrap()).unwrap(), a, "write(read(bytes)) is the bytes");
    let mut mobile = golden();
    mobile.tier = Tier::Mobile;
    let m = write(&mobile).unwrap();
    assert_eq!(u32::from_le_bytes(m[8..12].try_into().unwrap()), FLAG_MOBILE);
    assert_eq!(read(&m).unwrap().tier, Tier::Mobile);
}

// ---------------------------------------------------------------------------------------------------------------
// Hostile and broken files, each planted on the golden file.

#[test]
fn every_truncation_is_refused() {
    let b = write(&golden()).unwrap();
    for n in 0..b.len() {
        assert!(read(&b[..n]).is_err(), "a file cut to {n} bytes was read");
    }
    // Cut inside the depth texels with its size and checksum set again: the field's texels run past the file.
    let cut = reseal(b[..b.len() - 32].to_vec());
    assert!(matches!(read(&cut), Err(PackError::BadField { .. }) | Err(PackError::BadLayout(_))), "{:?}", read(&cut));
    // One byte past the end, resealed: bytes after the last run.
    let mut long = b.clone();
    long.push(0);
    assert_eq!(read(&reseal(long)), Err(PackError::BadLayout("bytes after the last field's texels")));
}

#[test]
fn every_flipped_byte_is_refused() {
    let b = write(&golden()).unwrap();
    for at in 0..b.len() {
        let mut bad = b.clone();
        bad[at] ^= 0x5A;
        assert!(read(&bad).is_err(), "a flip at byte {at} was read");
    }
}

#[test]
fn the_header_faults_are_named() {
    let b = write(&golden()).unwrap();
    let mut m = b.clone();
    m[0] = b'X';
    assert_eq!(read(&m), Err(PackError::BadMagic));
    let mut v = b.clone();
    put_u32(&mut v, 4, 1);
    assert_eq!(read(&v), Err(PackError::BadVersion(1)), "v1, its bodies without the scenario key");
    let mut h = b.clone();
    put_u32(&mut h, 12, 64);
    assert_eq!(read(&h), Err(PackError::BadHeaderSize(64)));
    let mut c = b.clone();
    let last = c.len() - 20;
    c[last] ^= 1;
    assert!(matches!(read(&c), Err(PackError::BadChecksum { .. })));
    let mut f = b.clone();
    put_u32(&mut f, 8, 4);
    assert_eq!(read(&reseal(f)), Err(PackError::BadFlags(4)));
    let mut name = b.clone();
    name[64..96].fill(b'A');
    assert_eq!(read(&reseal(name)), Err(PackError::BadName));
    let mut empty = b.clone();
    empty[64..96].fill(0);
    assert_eq!(read(&reseal(empty)), Err(PackError::BadName));
    let mut reserved = b.clone();
    reserved[61] = 1;
    assert_eq!(read(&reseal(reserved)), Err(PackError::BadPadding(61)));
}

#[test]
fn the_layout_faults_are_refused() {
    let b = write(&golden()).unwrap();
    // A body count that would run the records past the file (and one that overflows).
    for count in [4u32, 0x0100_0000, u32::MAX] {
        let mut n = b.clone();
        put_u32(&mut n, 20, count);
        assert!(matches!(read(&reseal(n)), Err(PackError::BadLayout(_))), "{count}");
    }
    // A section moved.
    let mut o = b.clone();
    put_u32(&mut o, 44, 96 + 3 * 256 + 16);
    assert!(matches!(read(&reseal(o)), Err(PackError::BadLayout(_))));
    // The header's depth bytes not the fields'.
    let mut d = b.clone();
    put_u32(&mut d, 36, 2);
    assert!(matches!(read(&reseal(d)), Err(PackError::BadLayout(_))));
    // A non-zero byte in a rail point's padding and in a field's padding.
    let rail_pad = 96 + 3 * 256 + 70;
    let mut r = b.clone();
    r[rail_pad] = 1;
    assert_eq!(read(&reseal(r)), Err(PackError::BadPadding(rail_pad)));
    let field_pad = 96 + 3 * 256 + 3 * 80 + 90;
    let mut fp = b.clone();
    fp[field_pad] = 1;
    assert_eq!(read(&reseal(fp)), Err(PackError::BadPadding(field_pad)));
}

#[test]
fn the_record_faults_are_refused() {
    let b = write(&golden()).unwrap();
    let body = |i: usize| 96 + i * 256;
    let field = 96 + 3 * 256 + 3 * 80;
    let plant = |at: usize, v: u32| {
        let mut x = b.clone();
        put_u32(&mut x, at, v);
        read(&reseal(x))
    };
    assert!(matches!(plant(body(0), 99), Err(PackError::BadBody { index: 0, what: "an unknown kind" })));
    assert!(matches!(plant(body(1) + 4, 6), Err(PackError::BadBody { index: 1, what: "an unknown class" })));
    assert!(matches!(plant(body(0) + 8, 1 << 9), Err(PackError::BadBody { index: 0, what: "unknown flags" })));
    assert!(matches!(plant(body(0) + 12, 5), Err(PackError::BadBody { index: 0, .. })), "a field past the fields");
    assert!(matches!(plant(body(1) + 124, 4), Err(PackError::BadBody { index: 1, .. })), "a rail past the points");
    assert!(matches!(plant(body(0) + 44, 0.5f32.to_bits()), Err(PackError::BadBody { index: 0, what: "an index under 1" })));
    assert!(matches!(plant(body(0) + 96, f32::NAN.to_bits()), Err(PackError::NonFinite(_))));
    assert!(matches!(plant(body(0) + 96, (-1.0f32).to_bits()), Err(PackError::BadBody { index: 0, .. })), "a negative absorption");
    assert!(matches!(plant(body(2) + 188, 0), Err(PackError::BadBody { index: 2, .. })), "a fall of no drop");
    assert!(matches!(plant(body(2) + 8, 0), Err(PackError::BadBody { index: 2, .. })), "a fall without its ribbon flag");
    assert!(matches!(plant(body(0) + 152, 0), Err(PackError::BadBody { index: 0, .. })), "an IceStep host of no radius");
    assert!(matches!(plant(body(2) + 228, 0), Err(PackError::BadBody { index: 2, what: "a fall's way down that is not unit" })));
    assert_eq!(plant(body(1) + 244, 1), Err(PackError::BadPadding(body(1) + 244)), "a body record's padding");
    assert!(matches!(plant(body(1) + 240, 32), Err(PackError::BadBody { index: 1, what: "a layer past LayerAE" })), "a layer past LayerAE");
    assert!(matches!(plant(body(0) + 32, 2.0f32.to_bits()), Err(PackError::BadBody { index: 0, what: "an axis that is not unit" })));
    // The field: its body, a coarse texel that is not its block's deepest, its quantum, its size.
    assert!(matches!(plant(field, 1), Err(PackError::BadField { index: 0, .. }) | Err(PackError::BadBody { .. })));
    let coarse_at = u32::from_le_bytes(b[field + 84..field + 88].try_into().unwrap()) as usize;
    let mut c = b.clone();
    c[coarse_at] ^= 1;
    assert!(matches!(read(&reseal(c)), Err(PackError::BadField { index: 0, what: "a coarse texel that is not its block's deepest" })));
    assert!(matches!(plant(field + 28, 0.5f32.to_bits()), Err(PackError::BadField { index: 0, .. })));
    assert!(matches!(plant(field + 4, 11), Err(PackError::BadField { index: 0, .. })), "a width its texels do not fill");
    assert!(matches!(plant(field + 4, u32::MAX), Err(PackError::BadField { index: 0, .. })), "a width that overflows");
}

#[test]
fn the_writer_refuses_what_the_reader_would() {
    let mut p = golden();
    p.stage = "A stage name of far more than thirty-one bytes".into();
    assert_eq!(write(&p), Err(PackError::BadName));
    let mut p = golden();
    p.bodies[0].sigma_s[1] = f32::INFINITY;
    assert!(matches!(write(&p), Err(PackError::NonFinite(_))));
    let mut p = golden();
    p.fields[0].coarse[0] = 1;
    assert!(matches!(write(&p), Err(PackError::BadField { .. })));
    let mut p = golden();
    p.bodies[1].field = 0;
    assert!(matches!(write(&p), Err(PackError::BadBody { index: 1, .. })));
    // The mobile tier's budget: a field of 2 MiB and more of texels is refused on mobile, packed on desktop.
    let mut p = golden();
    let (w, h) = (1024u32, 1024u32);
    let f = &mut p.fields[0];
    f.width = w;
    f.height = h;
    f.fine = vec![400; (w * h) as usize];
    f.coarse_width = w / 8;
    f.coarse_height = h / 8;
    f.coarse = vec![400; ((w / 8) * (h / 8)) as usize];
    assert!(write(&p).is_ok(), "desktop");
    p.tier = Tier::Mobile;
    let bytes = 2 * ((w * h) as usize + ((w / 8) * (h / 8)) as usize);
    assert!(bytes > MOBILE_DEPTH_BYTES);
    assert_eq!(write(&p), Err(PackError::OverBudget { bytes, budget: MOBILE_DEPTH_BYTES }));
}

// ---- The stages' packs in the game's store (cook/fluid_embed.rs, W3 pillar 4).

use nebula_import::cook::fluid_pack::embed::{self as fluid_embed, Embedded};
use nebula_import::cook::{store, Stats};

/// The golden stage's two packs, as the cook embeds a stage's.
fn embedded_golden() -> Vec<Embedded> {
    let desktop = golden();
    let mut mobile = golden();
    mobile.tier = Tier::Mobile;
    vec![
        Embedded { path: fluid_embed::stage_pak_path(&desktop.stage, Tier::Desktop), tier: Tier::Desktop, bytes: write(&desktop).unwrap() },
        Embedded { path: fluid_embed::stage_pak_path(&mobile.stage, Tier::Mobile), tier: Tier::Mobile, bytes: write(&mobile).unwrap() },
    ]
}

/// A store holding `paks` and their manifest, its placed files changed by `alter` before the index is written; its
/// path in `dir`.
fn store_with(dir: &std::path::Path, paks: Vec<Embedded>, alter: impl FnOnce(&mut Vec<store::Placed>)) -> anyhow::Result<std::path::PathBuf> {
    let path = dir.join("game.pak");
    // Made as the cook makes the store (cook::write_cooked_pak), so the read back below is the cook's.
    let mut pak = store::create(&path)?;
    let mut at = store::HEADER;
    let mut stats = Stats::default();
    let mut placed = fluid_embed::place_packs(&mut pak, &mut at, paks, &mut stats)?;
    alter(&mut placed);
    let end = store::write_index(&mut pak, at, &placed, b"RMGP01\0\0")?;
    pak.set_len(end)?;
    Ok(path)
}

#[test]
fn the_stage_packs_are_embedded_and_verified_by_sha256() {
    let dir = tempfile::tempdir().unwrap();
    let path = store_with(dir.path(), embedded_golden(), |_| {}).unwrap();
    assert_eq!(fluid_embed::verify_store(&path).unwrap(), 2, "both tiers verified against the manifest");
    let manifest = String::from_utf8(store::read_file(&path, fluid_embed::MANIFEST).unwrap()).unwrap();
    let rows = fluid_embed::parse_manifest(manifest.as_bytes()).unwrap();
    for (row, want) in rows.iter().zip(embedded_golden()) {
        assert_eq!(row.path, want.path);
        assert_eq!(row.bytes, want.bytes.len() as u64);
        assert_eq!(row.sha256, fluid_embed::sha256(&want.bytes));
        // The store gives back the writer's bytes, which the reader takes as the golden stage.
        let stored = store::read_file(&path, &row.path).unwrap();
        assert_eq!(stored, want.bytes);
        assert_eq!(read(&stored).unwrap().tier, want.tier);
    }
}

#[test]
fn the_embedding_is_deterministic() {
    let a = tempfile::tempdir().unwrap();
    let b = tempfile::tempdir().unwrap();
    let pa = store_with(a.path(), embedded_golden(), |_| {}).unwrap();
    let pb = store_with(b.path(), embedded_golden(), |_| {}).unwrap();
    assert_eq!(std::fs::read(&pa).unwrap(), std::fs::read(&pb).unwrap(), "the same packs give the same store, byte for byte");
    assert_eq!(fluid_embed::manifest(&embedded_golden()), fluid_embed::manifest(&embedded_golden()));
}

#[test]
fn a_truncated_pack_in_the_store_is_refused() {
    let dir = tempfile::tempdir().unwrap();
    // The index says the desktop pack is 16 bytes shorter than it was written: a truncated file in the store.
    let path = store_with(dir.path(), embedded_golden(), |placed| {
        let p = placed.iter_mut().find(|p| p.path.ends_with("/Fluid.nfld")).unwrap();
        p.size -= 16;
    })
    .unwrap();
    let why = format!("{:#}", fluid_embed::verify_store(&path).unwrap_err());
    assert!(why.contains("truncated"), "{why}");
}

#[test]
fn a_flipped_byte_or_a_swapped_tier_is_refused() {
    let paks = embedded_golden();
    let rows = fluid_embed::parse_manifest(&fluid_embed::manifest(&paks)).unwrap();
    // A flipped byte keeps the length: the digest refuses it.
    let mut flipped = paks[0].bytes.clone();
    flipped[200] ^= 0x10;
    let why = format!("{:#}", fluid_embed::verify_pack(&rows[0], &flipped).unwrap_err());
    assert!(why.contains("SHA-256"), "{why}");
    // The mobile pack under the desktop name, with a manifest row that matches its bytes: the tier check refuses it.
    let swapped = fluid_embed::ManifestRow { path: rows[0].path.clone(), bytes: paks[1].bytes.len() as u64, sha256: fluid_embed::sha256(&paks[1].bytes) };
    let why = format!("{:#}", fluid_embed::verify_pack(&swapped, &paks[1].bytes).unwrap_err());
    assert!(why.contains("other tier"), "{why}");
    // The right bytes pass.
    fluid_embed::verify_pack(&rows[0], &paks[0].bytes).unwrap();
    fluid_embed::verify_pack(&rows[1], &paks[1].bytes).unwrap();
}

/// The scenario key's parts (agreed with Agent 1, 12-17): FNV-1a 32 of the zone's name, ASCII lower-cased; the layer
/// folders' indices; each body keeps both through the pack.
#[test]
fn bodies_carry_their_scenario_key() {
    assert_eq!(zone_hash(""), 2_166_136_261);
    assert_eq!(zone_hash("a"), 0xe40c_292c);
    assert_eq!(zone_hash("HeavenlyBeachGalaxy"), zone_hash("heavenlybeachgalaxy"));
    assert_ne!(zone_hash("HeavenlyBeachGalaxy"), zone_hash("HeavenlyBeachGalaxz"));
    let index: Vec<Option<u8>> = ["common", "LayerA", "layerp", "layerz", "layeraa", "LayerAE", "layeraf", "layer", "layerab1", "other"]
        .iter()
        .map(|l| layer_index(l))
        .collect();
    assert_eq!(index, [Some(0), Some(1), Some(16), Some(26), Some(27), Some(31), None, None, None, None]);
    let back = read(&write(&golden()).unwrap()).unwrap();
    let keys: Vec<(u32, u8)> = back.bodies.iter().map(|b| (b.zone_hash, b.layer)).collect();
    assert_eq!(keys, [(zone_hash("goldengalaxy"), 0), (zone_hash("goldenzone"), 1), (zone_hash("goldenzone"), 31)]);
}
