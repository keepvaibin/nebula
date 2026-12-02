//! The disc's layouts, layout animations and fonts through ui_layout (an ignored test: it needs the disc's files), and
//! the counted lists of a material (a test of its own).
//! NEBULA_DISC_FILES: an extracted disc's files folder.
//! cargo test -p nebula-import --lib ui_layout_disc -- --ignored --nocapture
use super::*;
use crate::cook::archive;

fn le32(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes(b[at..at + 4].try_into().unwrap())
}

fn pool_string(file: &[u8], pool: usize, at: u32) -> String {
    let s = &file[pool + at as usize..];
    String::from_utf8_lossy(&s[..s.iter().position(|&c| c == 0).unwrap()]).into_owned()
}

/// Every pane, material and group read back from the cooked bytes equals the IR, and every name is found through
/// its hash table at its first index.
fn check_layout(name: &str, ir: &UiLayoutIr, file: &[u8]) {
    assert_eq!(le32(file, 0), LAYOUT_MAGIC, "{name}");
    let pool = le32(file, 60) as usize;
    let panes = le32(file, 24) as usize;
    assert_eq!(le32(file, 20) as usize, ir.panes.len(), "{name}");
    for (i, p) in ir.panes.iter().enumerate() {
        let r = panes + PANE * i;
        assert_eq!(le32(file, r), p.parent.map_or(NONE, |q| q as u32), "{name} pane {i} parent");
        assert_eq!(pool_string(file, pool, le32(file, r + PANE_NAME)), p.name, "{name} pane {i}");
        let (count, at) = (le32(file, r + 32) as usize, le32(file, r + 36) as usize);
        assert_eq!(&file[at..at + count], &p.user_data[..], "{name} pane {i} user data");
        let end = le32(file, r + 12) as usize;
        // Each pane's subtree against its ancestors (quadratic: a layout of the disc's size).
        let small = if ir.panes.len() <= 4096 { ir.panes.len() } else { 0 };
        for (j, q) in ir.panes.iter().enumerate().take(small) {
            let mut a = q.parent;
            let mut inside = j == i;
            while let Some(x) = a {
                inside |= x == i;
                a = ir.panes[x].parent;
            }
            assert_eq!(inside, (i..end).contains(&j), "{name}: pane {j} in {i}'s subtree");
        }
        for (k, v) in p.translate.iter().chain(&p.rotate).chain(&p.scale).chain(&p.size).enumerate() {
            assert_eq!(le32(file, r + PANE_TRANSLATE + 4 * k), v.to_bits(), "{name} pane {i} transform {k}");
        }
    }
    let lookup = |slots_at: usize, table_at: usize, names: &[&str], what: &str| {
        let slots = le32(file, slots_at) as usize;
        let table = le32(file, table_at) as usize;
        let mut firsts = std::collections::HashMap::new();
        for (i, n) in names.iter().enumerate() {
            firsts.entry(*n).or_insert(i);
        }
        for (i, n) in names.iter().enumerate() {
            let first = firsts[n];
            let mut s = name_hash(n) as usize & (slots - 1);
            loop {
                let v = le32(file, table + 4 * s) as usize;
                assert_ne!(v, 0, "{name}: {what} {n} not in its table");
                if names[v - 1] == *n {
                    assert_eq!(v - 1, first, "{name}: {what} {i}");
                    break;
                }
                s = (s + 1) & (slots - 1);
            }
        }
    };
    let pane_names: Vec<&str> = ir.panes.iter().map(|p| p.name.as_str()).collect();
    let material_names: Vec<&str> = ir.materials.iter().map(|m| m.name.as_str()).collect();
    let group_names: Vec<&str> = ir.groups.iter().map(|g| g.name.as_str()).collect();
    lookup(68, 72, &pane_names, "pane");
    lookup(76, 80, &material_names, "material");
    lookup(84, 88, &group_names, "group");
    check_materials(name, ir, file, pool);
}

/// Every material's lists and forms read back from the cooked bytes equal the IR.
fn check_materials(name: &str, ir: &UiLayoutIr, file: &[u8], pool: usize) {
    let materials = le32(file, 32) as usize;
    assert_eq!(le32(file, 28) as usize, ir.materials.len(), "{name}");
    let list = |at: usize| (le32(file, at) as usize, le32(file, at + 4) as usize);
    for (i, m) in ir.materials.iter().enumerate() {
        let r = materials + MATERIAL * i;
        assert_eq!(r % 8, 0);
        assert_eq!(pool_string(file, pool, le32(file, r)), m.name, "{name} material {i}");
        for (a, reg) in m.registers.iter().enumerate() {
            for (c, v) in reg.iter().enumerate() {
                assert_eq!(le32(file, r + 12 + 16 * a + 4 * c), (f32::from(*v) / 255.0).to_bits(), "{name} material {i} register");
            }
        }
        assert_eq!(&file[r + 92..r + 95], &blend_state(m.blend), "{name} material {i} blend");
        let (count, at) = list(r + 96);
        assert_eq!(count, m.maps.len(), "{name} material {i} maps");
        for (k, map) in m.maps.iter().enumerate() {
            let b = at + MAP * k;
            assert_eq!(le32(file, b), u32::from(map.texture));
            assert_eq!(&file[b + 4..b + 8], &[map.wrap_s, map.wrap_t, map.min_filter, map.mag_filter]);
        }
        let (count, at) = list(r + 104);
        assert_eq!(count, m.srts.len(), "{name} material {i} srts");
        for (k, s) in m.srts.iter().enumerate() {
            for (j, v) in s.iter().enumerate() {
                assert_eq!(le32(file, at + 20 * k + 4 * j), v.to_bits());
            }
        }
        let (count, at) = list(r + 112);
        assert_eq!(count, m.generators.len(), "{name} material {i} generators");
        for (k, g) in m.generators.iter().enumerate() {
            assert_eq!(file[at + GENERATOR * k..at + GENERATOR * (k + 1)], generator_record(*g));
        }
        let (count, at) = list(r + 120);
        assert_eq!(count, m.indirect_srts.len(), "{name} material {i} indirect srts");
        for (k, s) in m.indirect_srts.iter().enumerate() {
            for (j, v) in s.iter().enumerate() {
                assert_eq!(le32(file, at + 20 * k + 4 * j), v.to_bits());
            }
        }
        let (count, at) = list(r + 128);
        assert_eq!(count, m.coord_map.len(), "{name} material {i} coordinate map");
        assert_eq!(&file[at..at + count], &m.coord_map[..]);
        for (j, f) in m.forms.iter().enumerate() {
            let b = r + 136 + FORM * j;
            assert_eq!(u64::from_le_bytes(file[b..b + 8].try_into().unwrap()), f.vertex);
            assert_eq!(u64::from_le_bytes(file[b + 8..b + 16].try_into().unwrap()), f.pixel);
            let (count, at) = list(b + 16);
            assert_eq!(count, f.rows.len(), "{name} material {i} form {j} rows");
            for (k, row) in f.rows.iter().enumerate() {
                assert_eq!(le32(file, at + 4 * k), *row);
            }
            let (count, at) = list(b + 24);
            assert_eq!(&file[at..at + count], &f.textures[..], "{name} material {i} form {j} textures");
            let (count, at) = list(b + 32);
            assert_eq!(&file[at..at + count], &f.inputs[..], "{name} material {i} form {j} inputs");
            assert_eq!(le32(file, b + 40) as usize, f.vertex_rows);
            assert_eq!(file[b + 44], f.flags);
        }
    }
}

/// A material with more of everything than the source's room ever held is written whole, and one with none has empty lists.
#[test]
fn material_lists_are_counted_and_whole() {
    let form = |k: u16| material_layout::LayoutForm {
        vertex: 0x1111_0000_0000_0000 | u64::from(k),
        pixel: 0x2222_0000_0000_0000 | u64::from(k),
        rows: (0..70).map(|r| u32::from(r + k)).collect(),
        vertex_rows: 30,
        textures: (0..20).collect(),
        inputs: (0..30).collect(),
        flags: 4,
    };
    let material = UiMaterial {
        name: "Mat".into(),
        registers: [[1, -2, 3, 4], [5, 6, 7, 8], [9, 10, 11, 12]],
        constants: [[1, 2, 3, 4]; 4],
        maps: (0..12)
            .map(|i| UiMap { texture: i, wrap_s: 1, wrap_t: 2, min_filter: 3, mag_filter: 1 })
            .collect(),
        srts: (0..15).map(|i| [i as f32, 1.0, 2.0, 3.0, 4.0]).collect(),
        generators: (0..12).map(|i| [i as u8, 1, 2]).collect(),
        channel: Some([1, 2]),
        material_color: None,
        indirect_srts: (0..4).map(|i| [i as f32, 5.0, 6.0, 7.0, 8.0]).collect(),
        alpha_compare: Some([1, 2, 3, 4]),
        blend: None,
        forms: (0..4).map(form).collect(),
        coord_map: (0..12).map(|i| if i % 3 == 0 { 255 } else { i }).collect(),
        has_stages: true,
    };
    let bare = UiMaterial {
        name: "Bare".into(),
        maps: vec![],
        srts: vec![],
        generators: vec![],
        indirect_srts: vec![],
        coord_map: vec![],
        ..material.clone()
    };
    let ir = UiLayoutIr { materials: vec![material, bare], textures: (0..12).map(|i| format!("t{i}.tpl")).collect(), ..Default::default() };
    let file = write_layout(&ir).unwrap();
    assert_eq!(le32(&file, 4), VERSION);
    check_materials("sample", &ir, &file, le32(&file, 60) as usize);
    let second = le32(&file, 32) as usize + MATERIAL;
    for list in 0..5 {
        assert_eq!((le32(&file, second + 96 + 8 * list), le32(&file, second + 100 + 8 * list)), (0, 0), "list {list}");
    }
}

#[test]
#[ignore]
fn ui_layout_disc() {
    let files = std::env::var("NEBULA_DISC_FILES").expect("NEBULA_DISC_FILES");
    let dir = std::path::Path::new(&files).join("LayoutData");
    let (mut layouts, mut animations, mut panes, mut materials, mut fonts) = (0, 0, 0, 0, 0);
    let mut pane_kinds = [0usize; 5];
    let mut duplicate_names = 0;
    let mut entries: Vec<_> = std::fs::read_dir(&dir).unwrap().map(|e| e.unwrap().path()).collect();
    entries.sort();
    for path in entries {
        let raw = std::fs::read(&path).unwrap();
        let bytes = if archive::is_compressed(&raw) { archive::expand(&raw).unwrap() } else { raw };
        for member in archive::members(&bytes).unwrap_or_default() {
            let name = format!("{}/{}", path.file_name().unwrap().to_string_lossy(), member.path);
            let b = &member.bytes;
            if b.starts_with(b"RLYT") {
                let ir = read_layout(b).unwrap_or_else(|e| panic!("{name}: {e:#}"));
                let file = write_layout(&ir).unwrap_or_else(|e| panic!("{name}: {e:#}"));
                check_layout(&name, &ir, &file);
                layouts += 1;
                panes += ir.panes.len();
                materials += ir.materials.len();
                for p in &ir.panes {
                    pane_kinds[match p.payload {
                        UiPayload::Pane => 0,
                        UiPayload::Picture(_) => 1,
                        UiPayload::TextBox(_) => 2,
                        UiPayload::Window(_) => 3,
                        UiPayload::Bounding => 4,
                    }] += 1;
                }
                let mut seen = std::collections::HashSet::new();
                duplicate_names += ir.panes.iter().filter(|p| !seen.insert(p.name.as_str())).count();
            } else if b.starts_with(b"RLAN") {
                let ir = read_animation(b).unwrap_or_else(|e| panic!("{name}: {e:#}"));
                let file = write_animation(&ir).unwrap();
                assert_eq!(le32(&file, 0), ANIMATION_MAGIC);
                assert_eq!(le32(&file, 24) as usize, ir.contents.len());
                assert_eq!(le32(&file, 4), VERSION);
                animations += 1;
            } else if b.starts_with(b"RFNT") {
                // TGLP: the sheets' format (GX texture format code) at +10 of the block body.
                let header = u16::from_be_bytes([b[12], b[13]]) as usize;
                let mut at = header;
                for _ in 0..u16::from_be_bytes([b[14], b[15]]) {
                    let size = u32::from_be_bytes(b[at + 4..at + 8].try_into().unwrap()) as usize;
                    if &b[at..at + 4] == b"TGLP" {
                        let g = at + 8;
                        println!(
                            "font {name}: sheets {} format {:#x} {}x{} cell {}x{}",
                            u16::from_be_bytes([b[g + 8], b[g + 9]]),
                            u16::from_be_bytes([b[g + 10], b[g + 11]]),
                            u16::from_be_bytes([b[g + 16], b[g + 17]]),
                            u16::from_be_bytes([b[g + 18], b[g + 19]]),
                            b[g],
                            b[g + 1]
                        );
                    }
                    at += size;
                }
                fonts += 1;
            }
        }
    }
    println!(
        "layouts {layouts}: panes {panes} (plain {}, pictures {}, text boxes {}, windows {}, boundings {}), \
         materials {materials}, repeated pane names {duplicate_names}; animations {animations}; fonts {fonts}",
        pane_kinds[0], pane_kinds[1], pane_kinds[2], pane_kinds[3], pane_kinds[4]
    );
    assert!(layouts > 0 && animations > 0);
}

fn plain_pane(name: &str, parent: Option<usize>) -> UiPane {
    UiPane {
        parent,
        visible: true,
        influenced_alpha: false,
        location_adjust: false,
        base_position: 4,
        alpha: 255,
        name: name.into(),
        user_data: vec![],
        translate: [0.0; 3],
        rotate: [0.0; 3],
        scale: [1.0; 2],
        size: [10.0; 2],
        payload: UiPayload::Pane,
    }
}

/// Past the console's limits: more than 65,535 panes, names alike in their first 16 characters, user data past 8 bytes.
/// Every pane's links, name and user data are whole, and each long name is found by itself.
#[test]
fn a_layout_past_the_consoles_limits_is_written_whole() {
    let mut panes = vec![plain_pane("RootPane", None)];
    for i in 1..70_000 {
        panes.push(plain_pane(&format!("P{i}"), Some(if i % 2 == 0 { i - 1 } else { 0 })));
    }
    panes[69_998].name = "SixteenCharsLongA_first".into();
    panes[69_999].name = "SixteenCharsLongA_second".into();
    panes[69_999].user_data = (1..=20).collect();
    let ir = UiLayoutIr { panes, ..Default::default() };
    let file = write_layout(&ir).unwrap();
    check_layout("big", &ir, &file);
    let at = le32(&file, 24) as usize + PANE * 69_999;
    assert_eq!(le32(&file, at), 0, "the last pane's parent");
    assert_eq!(le32(&file, at + 32), 20);
    // Pane 69,997 (odd) is the root's child whose child is 69,998: its subtree ends past that one.
    let odd = le32(&file, 24) as usize + PANE * 69_997;
    assert_eq!((le32(&file, odd + 4), le32(&file, odd + 12)), (69_998, 69_999));
}

#[test]
fn a_layout_with_an_index_past_its_lists_is_refused() {
    let picture = |material: u16| UiPicture { vertex_colors: [[255; 4]; 4], material, coords: vec![] };
    let base = || {
        let mut ir = UiLayoutIr { panes: vec![plain_pane("RootPane", None), plain_pane("Pic", Some(0))], ..Default::default() };
        ir.panes[1].payload = UiPayload::Picture(picture(0));
        ir
    };
    let refusal = |ir: &UiLayoutIr| format!("{:#}", write_layout(ir).unwrap_err());
    assert!(refusal(&base()).contains("material 0 of 0"));
    let mut ir = base();
    ir.panes[1].parent = Some(1);
    assert!(refusal(&ir).contains("not before it"));
    let mut ir = base();
    ir.panes[1].parent = None;
    assert!(refusal(&ir).contains("a second root"));
    let mut ir = base();
    ir.panes[1].payload = UiPayload::Pane;
    ir.groups.push(UiGroup { name: "G".into(), panes: vec![2] });
    assert!(refusal(&ir).contains("pane 2 of 2"));
    let mut ir = base();
    ir.panes[1].payload = UiPayload::TextBox(UiTextBox {
        buffer_bytes: 2,
        text_bytes: 0,
        material: 0,
        font: 0,
        position: 0,
        alignment: 0,
        text: vec![],
        colors: [[0; 4]; 2],
        font_size: [1.0; 2],
        char_space: 0.0,
        line_space: 0.0,
    });
    ir.materials.push(bare_material());
    assert!(refusal(&ir).contains("font 0 of 0"));
    let mut ir = base();
    let mut m = bare_material();
    m.maps.push(UiMap { texture: 3, ..Default::default() });
    ir.materials.push(m);
    assert!(refusal(&ir).contains("texture 3 of 0"));
    let mut ir = base();
    let mut m = bare_material();
    m.coord_map.push(1);
    ir.materials.push(m);
    assert!(refusal(&ir).contains("a coordinate's map 1 of 0"));
    // A window draws one, two, four or eight frames (Window::GetFrameSize): a ninth is refused.
    let window = |frames: usize| {
        let mut ir = base();
        ir.materials.push(bare_material());
        let content = picture(0);
        ir.panes[1].payload = UiPayload::Window(UiWindow { inflation: [0.0; 4], content, frames: vec![(0, 0); frames] });
        ir
    };
    write_layout(&window(8)).unwrap();
    assert!(refusal(&window(9)).contains("9 window frames"));
}

fn bare_material() -> UiMaterial {
    UiMaterial {
        name: "M".into(),
        registers: [[0; 4]; 3],
        constants: [[0; 4]; 4],
        maps: vec![],
        srts: vec![],
        generators: vec![],
        channel: None,
        material_color: None,
        indirect_srts: vec![],
        alpha_compare: None,
        blend: None,
        forms: (0..4)
            .map(|_| material_layout::LayoutForm { vertex: 0, pixel: 0, rows: vec![], vertex_rows: 0, textures: vec![], inputs: vec![], flags: 0 })
            .collect(),
        coord_map: vec![],
        has_stages: false,
    }
}

#[test]
fn a_texture_pattern_key_past_the_files_is_refused() {
    let anim = |value: u16| UiAnimationIr {
        frame_size: 10,
        looped: false,
        files: vec!["a.tpl".into(), "b.tpl".into()],
        contents: vec![UiAnimContent {
            name: "M".into(),
            material: true,
            infos: vec![UiAnimInfo { kind: *b"RLTP", targets: vec![UiTarget { id: 0, target: 0, keys: UiKeys::Step(vec![(0.0, 0), (5.0, value)]) }] }],
        }],
    };
    let file = write_animation(&anim(1)).unwrap();
    assert_eq!(le32(&file, 4), VERSION);
    assert!(format!("{:#}", write_animation(&anim(2)).unwrap_err()).contains("image 2 of 2"));
    // The game reads a target's first key: a target with none is refused.
    let mut empty = anim(1);
    empty.contents[0].infos[0].targets[0].keys = UiKeys::Step(vec![]);
    assert!(format!("{:#}", write_animation(&empty).unwrap_err()).contains("a target without a key"));
}

/// The blend as Material::Setup made it at every draw before, and each generator's 2x4 flag and matrix slot.
#[test]
fn the_blend_and_generators_are_in_the_renderers_terms() {
    assert_eq!(blend_state(None), [BLEND_ADD, FACTOR_SRC_ALPHA, FACTOR_INV_SRC_ALPHA]);
    assert_eq!(blend_state(Some([1, 2, 5, 0])), [BLEND_ADD, FACTOR_DST_COLOR, 5]);
    assert_eq!(blend_state(Some([3, 3, 1, 0])), [BLEND_SUBTRACT, FACTOR_INV_DST_COLOR, 1]);
    assert_eq!(blend_state(Some([0, 4, 5, 0])), [BLEND_REPLACE, FACTOR_SRC_ALPHA, 5]);
    assert_eq!(generator_record([1, 4, 60]), [1, NO_MATRIX, 0, 0]);
    assert_eq!(generator_record([1, 4, 36]), [1, 2, 0, 0]);
    assert_eq!(generator_record([0, 4, 30]), [0, 0, 0, 0]);
}
