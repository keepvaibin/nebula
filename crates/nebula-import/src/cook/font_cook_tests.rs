use super::*;
use crate::cook::refuse::{said, said_notes};

/// A glyph of a test font: its advance and its contours (on-curve points, font units).
struct TestGlyph {
    advance: u16,
    contours: Vec<Vec<(i16, i16)>>,
}

fn be16(out: &mut Vec<u8>, v: u16) {
    out.extend_from_slice(&v.to_be_bytes());
}

fn be32(out: &mut Vec<u8>, v: u32) {
    out.extend_from_slice(&v.to_be_bytes());
}

/// A TrueType font of 1000 units an em (ascender 800, descender -200, gap 0): `glyphs` (glyph 0 is .notdef), `map`
/// (code, glyph), and kern-table pairs (left glyph, right glyph, value).
fn test_font(glyphs: &[TestGlyph], map: &[(u32, u16)], kern: &[(u16, u16, i16)]) -> Vec<u8> {
    let n = glyphs.len() as u16;
    let mut glyf = Vec::new();
    let mut loca = Vec::new();
    for g in glyphs {
        be32(&mut loca, glyf.len() as u32);
        if g.contours.is_empty() {
            continue;
        }
        let points: Vec<(i16, i16)> = g.contours.iter().flatten().copied().collect();
        let (x0, x1) = (points.iter().map(|p| p.0).min().unwrap(), points.iter().map(|p| p.0).max().unwrap());
        let (y0, y1) = (points.iter().map(|p| p.1).min().unwrap(), points.iter().map(|p| p.1).max().unwrap());
        be16(&mut glyf, g.contours.len() as u16);
        for v in [x0, y0, x1, y1] {
            be16(&mut glyf, v as u16);
        }
        let mut end = 0;
        for c in &g.contours {
            end += c.len();
            be16(&mut glyf, (end - 1) as u16);
        }
        be16(&mut glyf, 0); // no instructions
        glyf.extend(std::iter::repeat_n(1u8, points.len())); // on curve, long deltas
        let (mut px, mut py) = (0i16, 0i16);
        for p in &points {
            be16(&mut glyf, (p.0 - px) as u16);
            px = p.0;
        }
        for p in &points {
            be16(&mut glyf, (p.1 - py) as u16);
            py = p.1;
        }
        glyf.resize(glyf.len().next_multiple_of(4), 0);
    }
    be32(&mut loca, glyf.len() as u32);

    let mut head = Vec::new();
    for v in [0x0001_0000u32, 0x0001_0000, 0, 0x5F0F_3CF5] {
        be32(&mut head, v);
    }
    be16(&mut head, 0); // flags
    be16(&mut head, 1000); // units an em
    head.extend_from_slice(&[0; 16]); // created, modified
    for v in [0i16, -200, 1000, 800] {
        be16(&mut head, v as u16);
    }
    for v in [0u16, 8, 2, 1, 0] {
        be16(&mut head, v); // mac style, lowest ppem, direction, long offsets, glyph data format
    }

    let mut hhea = Vec::new();
    be32(&mut hhea, 0x0001_0000);
    for v in [800i16, -200, 0] {
        be16(&mut hhea, v as u16);
    }
    be16(&mut hhea, glyphs.iter().map(|g| g.advance).max().unwrap_or(0));
    hhea.extend_from_slice(&[0; 22]);
    be16(&mut hhea, n);

    let mut maxp = Vec::new();
    be32(&mut maxp, 0x0000_5000);
    be16(&mut maxp, n);

    let mut hmtx = Vec::new();
    for g in glyphs {
        be16(&mut hmtx, g.advance);
        be16(&mut hmtx, 0);
    }

    let mut cmap = Vec::new();
    for v in [0u16, 1, 0, 4] {
        be16(&mut cmap, v); // version, one table: Unicode, full repertoire
    }
    be32(&mut cmap, 12);
    be16(&mut cmap, 12);
    be16(&mut cmap, 0);
    be32(&mut cmap, 16 + 12 * map.len() as u32);
    be32(&mut cmap, 0);
    be32(&mut cmap, map.len() as u32);
    let mut sorted = map.to_vec();
    sorted.sort_unstable();
    for (code, glyph) in sorted {
        for v in [code, code, u32::from(glyph)] {
            be32(&mut cmap, v);
        }
    }

    let mut tables: Vec<(&[u8; 4], Vec<u8>)> = vec![(b"cmap", cmap), (b"glyf", glyf), (b"head", head), (b"hhea", hhea), (b"hmtx", hmtx), (b"loca", loca), (b"maxp", maxp)];
    if !kern.is_empty() {
        let mut k = Vec::new();
        be16(&mut k, 0);
        be16(&mut k, 1);
        be16(&mut k, 0);
        be16(&mut k, (14 + 6 * kern.len()) as u16);
        be16(&mut k, 1); // horizontal, format 0
        be16(&mut k, kern.len() as u16);
        k.extend_from_slice(&[0; 6]);
        let mut pairs = kern.to_vec();
        pairs.sort_unstable();
        for (l, r, v) in pairs {
            be16(&mut k, l);
            be16(&mut k, r);
            be16(&mut k, v as u16);
        }
        tables.push((b"kern", k));
    }
    tables.sort_by_key(|t| *t.0);
    let mut out = Vec::new();
    be32(&mut out, 0x0001_0000);
    be16(&mut out, tables.len() as u16);
    out.extend_from_slice(&[0; 6]);
    let mut at = 12 + 16 * tables.len();
    let mut body = Vec::new();
    for (tag, data) in &tables {
        out.extend_from_slice(*tag);
        be32(&mut out, 0);
        be32(&mut out, at as u32);
        be32(&mut out, data.len() as u32);
        body.extend_from_slice(data);
        body.resize(body.len().next_multiple_of(4), 0);
        at = 12 + 16 * tables.len() + body.len();
    }
    out.extend_from_slice(&body);
    out
}

/// .notdef, a square "A" (100-500 x 0-700), a triangle "V" and a space; "A" before "V" kerns by -80.
pub(crate) fn plain_font() -> Vec<u8> {
    let glyphs = [
        TestGlyph { advance: 500, contours: vec![] },
        TestGlyph { advance: 600, contours: vec![vec![(100, 0), (100, 700), (500, 700), (500, 0)]] },
        TestGlyph { advance: 600, contours: vec![vec![(50, 700), (550, 700), (300, 0)]] },
        TestGlyph { advance: 250, contours: vec![] },
    ];
    test_font(&glyphs, &[(0x41, 1), (0x56, 2), (0x20, 3)], &[(1, 2, -80)])
}

fn cook_with(json: &str, font: Vec<u8>) -> Result<(Made, FontFacts)> {
    let file = move |name: &str| (name == "Title.ttf").then(|| font.clone());
    cook(json.as_bytes(), "Luma/my.mod/fonts/Title.font.json", &file)
}

/// The NTBL of a table given as JSON.
fn table(json: Value) -> Vec<u8> {
    crate::cook::table::TableIr::from_json(json.to_string().as_bytes()).unwrap().to_ntbl()
}

#[test]
fn a_fonts_glyphs_become_the_games_font_form() {
    let (files, facts) = cook_with(r#"{"file":"Title.ttf","size":40}"#, plain_font()).unwrap();
    let names: Vec<(&str, bool)> = files.iter().map(|(p, _, done)| (p.as_str(), *done)).collect();
    assert_eq!(names, [("Luma/my.mod/fonts/Title.brfnt", true), ("Luma/my.mod/fonts/Title.kern", true), ("Luma/my.mod/fonts/Title.fallback", true)]);
    assert_eq!(facts, FontFacts { glyphs: 3, sheets: 1, kern: 1, size: 40, missing: 0, fallback: "MessageFont26".into() });

    // The game's font layout, with distance sheets as the store makes the game's.
    let n = &files[0].1;
    let le16 = |at: usize| u16::from_le_bytes([n[at], n[at + 1]]);
    let le32 = |at: usize| u32::from_le_bytes(n[at..at + 4].try_into().unwrap()) as usize;
    assert_eq!(&n[0..4], b"NFNT");
    // 40 pixels an em: ascent 32, descent 8, line 40; as wide as high; a distance font.
    assert_eq!((le16(0x10), le16(0x12), le16(0x14), le16(0x16), n[0xE]), (40, 40, 40, 32, crate::cook::distance::RANGE as u8));
    // Cells: the widest ink (the triangle, 20 px) and the margin; the tallest (28 px) above the baseline and none below.
    assert_eq!((le16(0x18), le16(0x1A), le16(0x1C)), (24, 32, 30));
    assert_eq!(le32(0x3C), 3);

    // Codes in order: space 0, A 1, V 2; "A" sits 4 px right of the cursor less the margin, 16 + 4 wide, 24 on.
    let glyphs_at = le32(0x4C);
    let widths = |glyph: usize| {
        let at = glyphs_at + 12 * glyph + 6;
        (le16(at) as i16, le16(at + 2), le16(at + 4) as i16)
    };
    assert_eq!((widths(1), widths(0)), ((2, 20, 24), (0, 0, 10)));

    // The square's middle is ink, the cell's corner is not.
    let source = plain_font();
    let face = Face::parse(&source, 0).unwrap();
    let codes: Vec<(u32, GlyphId)> = [0x20, 0x41, 0x56].iter().map(|&c| (c, face.glyph_index(char::from_u32(c).unwrap()).unwrap())).collect();
    let m = Metrics::of(&face, &codes, 40).unwrap();
    let l = SheetLayout::of(m.cell_width, m.cell_height, codes.len());
    assert_eq!(l.width, le16(0x2E) as usize);
    let sheets = draw(&face, &codes, &m, &l);
    let pixel = |x: usize, y: usize| sheets[0][y * l.width + x];
    let (cell_x, cell_y) = (1 + 25, 1); // the second cell
    assert_eq!(pixel(cell_x + 10, cell_y + 16), 255);
    assert_eq!(pixel(cell_x, cell_y), 0);
    // Its edges fall on pixel edges: 2 px of margin, then full ink.
    assert_eq!((pixel(cell_x + 1, cell_y + 16), pixel(cell_x + 2, cell_y + 16)), (0, 255));

    // -80 units at 40 px an em: -3.2, as whole pixels -3.
    let kern = serde_json::json!({ "columns": { "left": "int", "right": "int", "x": "int" }, "rows": [{ "left": 65, "right": 86, "x": -3 }] });
    assert_eq!(files[1].1, table(kern));
    assert_eq!(files[2].1, b"MessageFont26
");
}

#[test]
fn characters_the_font_lacks_are_noted_and_left_to_the_fallback() {
    // The test takes what the cook notes (refuse::reading).
    let _reading = crate::cook::refuse::reading();
    said_notes();
    let json = r#"{"file":"Title.ttf","glyphs":{"chars":"AЖ","ranges":[["U+0400","U+0401"]]},"fallback":"MenuFont64"}"#;
    let (files, facts) = cook_with(json, plain_font()).unwrap();
    assert_eq!((facts.missing, facts.fallback.as_str()), (3, "MenuFont64"));
    let notes = said_notes();
    assert_eq!(notes.len(), 1);
    assert_eq!(notes[0].0, "Cook.Font.Missing");
    assert!(notes[0].1.contains(&("chars", "U+0400 U+0401 U+0416".into())), "{:?}", notes[0].1);
    assert_eq!(files[2].1, b"MenuFont64
");
}

#[test]
fn every_character_the_font_maps_with_all() {
    let glyphs: Vec<TestGlyph> = (0..4).map(|i| TestGlyph { advance: 500, contours: if i == 0 { vec![] } else { vec![vec![(0, 0), (0, 500), (400, 500)]] } }).collect();
    let font = test_font(&glyphs, &[(0x41, 1), (0x4E00, 2), (0xAC00, 3)], &[]);
    let (_, facts) = cook_with(r#"{"file":"Title.ttf","glyphs":{"all":true}}"#, font.clone()).unwrap();
    assert_eq!(facts.glyphs, 3);
    let (_, facts) = cook_with(r#"{"file":"Title.ttf"}"#, font).unwrap();
    assert_eq!(facts.glyphs, 1);
}

#[test]
fn a_font_too_large_for_the_games_form_says_the_largest_size() {
    // Ink 12000 units wide is 1152 px at 96: its cell (and margins) is past a sheet's 1024 px with its gap pixels; 84
    // is the most (1008 px of ink).
    let glyphs = [TestGlyph { advance: 500, contours: vec![] }, TestGlyph { advance: 500, contours: vec![vec![(0, 0), (0, 500), (12000, 500)]] }];
    let error = cook_with(r#"{"file":"Title.ttf","size":96}"#, test_font(&glyphs, &[(0x41, 1)], &[])).unwrap_err();
    let (why, args) = said(&error);
    assert_eq!(why, "Cook.Font.TooLarge");
    assert!(args.contains(&("most", "84".into())), "{args:?}");
}

#[test]
fn a_font_source_is_refused_with_where_and_why() {
    let cases = [
        (r#"{"file":"Title.ttf","colour":1}"#, "Cook.Effect.UnknownPart"),
        (r#"{"size":40}"#, "Cook.Effect.Missing"),
        (r#"{"file":"../Title.ttf"}"#, "Cook.Effect.FilePath"),
        (r#"{"file":"Other.ttf"}"#, "Cook.Effect.FileMissing"),
        (r#"{"file":"Title.ttf","size":200}"#, "Cook.Effect.Range"),
        (r#"{"file":"Title.ttf","fallback":"Arial"}"#, "Cook.Effect.Choice"),
        (r#"{"file":"Title.ttf","glyphs":{"ranges":[["U+0041","U+0030"]]}}"#, "Cook.Font.RangeOrder"),
        (r#"{"file":"Title.ttf","glyphs":{"ranges":[["A","Z"]]}}"#, "Cook.Font.Code"),
        (r#"{"file":"Title.ttf","glyphs":{"ranges":[["U+110000","U+110001"]]}}"#, "Cook.Font.Code"),
        (r#"{"file":"Title.ttf","glyphs":{"ranges":[[65536,1114112]]}}"#, "Cook.Effect.Range"),
    ];
    for (json, why) in cases {
        let error = cook_with(json, plain_font()).unwrap_err();
        assert_eq!(said(&error).0, why, "{json}");
    }
    let error = cook_with(r#"{"file":"Title.ttf"}"#, b"not a font".to_vec()).unwrap_err();
    assert_eq!(said(&error).0, "Cook.Font.Unreadable");
    // A font that maps none of the characters asked for, nor Latin.
    let glyphs = [TestGlyph { advance: 500, contours: vec![] }, TestGlyph { advance: 500, contours: vec![vec![(0, 0), (0, 500), (400, 500)]] }];
    let error = cook_with(r#"{"file":"Title.ttf"}"#, test_font(&glyphs, &[(0x4E00, 1)], &[])).unwrap_err();
    assert_eq!(said(&error).0, "Cook.Font.NoGlyph");
}

/// The test font of native/tests/font_code_points_tests.cpp: "A", a character past U+FFFF (U+1F600) and a space.
fn code_points_font() -> Vec<u8> {
    let glyphs = [
        TestGlyph { advance: 500, contours: vec![] },
        TestGlyph { advance: 600, contours: vec![vec![(100, 0), (100, 700), (500, 700), (500, 0)]] },
        TestGlyph { advance: 900, contours: vec![vec![(50, 0), (50, 800), (850, 800), (850, 0)]] },
        TestGlyph { advance: 250, contours: vec![] },
    ];
    test_font(&glyphs, &[(0x41, 1), (0x1F600, 2), (0x20, 3)], &[])
}

#[test]
fn a_character_past_u_ffff_has_its_glyph() {
    let (files, facts) = cook_with(r#"{"file":"Title.ttf","size":8,"glyphs":{"chars":"😀"}}"#, code_points_font()).unwrap();
    assert_eq!((facts.glyphs, facts.missing), (3, 0));
    let n = &files[0].1;
    let le32 = |at: usize| u32::from_le_bytes(n[at..at + 4].try_into().unwrap());
    // Codes in order: space 0, A 1, U+1F600 2; two ranges (the space and "A" are too far apart for one), then U+1F600's.
    let (ranges, entries) = (le32(0x44) as usize, le32(0x48) as usize);
    assert_eq!(le32(0x40), 3);
    assert_eq!([le32(ranges + 24), le32(ranges + 28)], [0x1F600, 0x1F600]);
    assert_eq!(le32(entries + 4 * le32(ranges + 32) as usize), 2);
    // With "all", the font's every code, U+1F600 with them.
    let (_, facts) = cook_with(r#"{"file":"Title.ttf","glyphs":{"all":true}}"#, code_points_font()).unwrap();
    assert_eq!(facts.glyphs, 3);
}

/// The game reads this font in native/tests/font_code_points_tests.cpp, as that test includes its bytes
/// (font_code_points_fixture.inc). When they differ, the test prints the file as it must be.
#[test]
fn the_game_reads_the_font_the_cook_writes() {
    let (files, _) = cook_with(r#"{"file":"Title.ttf","size":8,"glyphs":{"chars":"😀"}}"#, code_points_font()).unwrap();
    let mut text = String::from("// The cook's NFNT of crates/nebula-import cook/font_cook_tests.rs code_points_font at size 8 (the test\n// the_game_reads_the_font_the_cook_writes prints it when it differs).\n");
    for line in files[0].1.chunks(16) {
        let words: Vec<String> = line.iter().map(|b| format!("0x{b:02x},")).collect();
        text.push_str(&words.join(" "));
        text.push('\n');
    }
    let file = include_str!("../../../../native/tests/font_code_points_fixture.inc").replace('\r', "");
    if file != text {
        println!("{text}");
    }
    assert!(file == text, "native/tests/font_code_points_fixture.inc is not the cook's: the test printed it as it must be");
}

#[test]
fn a_fonts_files_are_its_assets() {
    assert!(is_asset_source("Luma/my.mod/fonts/Title.TTF") && is_asset_source("/Luma/m/a.otf"));
    assert!(!is_asset_source("LayoutData/Font/a.ttf") && !is_asset_source("Luma/m/a.font.json"));
    assert!(is_font_source("luma/m/a.font.json") && !is_font_source("luma/m/a.json"));
}

#[test]
fn coverage_is_exact_on_pixel_edges_and_halves_a_split_pixel() {
    // A square from x 1 to 2.5, y 0 to 2: pixel 1 full, pixel 2 half.
    let lines = [[1.0, 0.0, 1.0, 2.0], [1.0, 2.0, 2.5, 2.0], [2.5, 2.0, 2.5, 0.0], [2.5, 0.0, 1.0, 0.0]];
    let c = coverage(&lines, 4, 2);
    assert_eq!(&c[0..4], &[0.0, 1.0, 0.5, 0.0]);
}

/// The outline font of some codes of a test font.
fn outlines_of(font: &[u8], codes: &str) -> Result<FontFile> {
    let face = Face::parse(font, 0).unwrap();
    let mut codes: Vec<(u32, GlyphId)> = codes.chars().map(|c| (c as u32, face.glyph_index(c).unwrap())).collect();
    codes.sort_unstable();
    let bytes = outline_font(&face, &codes)?;
    assert_eq!(bytes, outline_font(&face, &codes)?, "two cooks of one font differ");
    let font = read_font(&bytes)?;
    assert_eq!((font.version, font.sheet_kind, u32::from(font.field_range)), (OUTLINE_VERSION, SHEET_FIELDS, font_mtsdf::RANGE));
    Ok(font)
}

#[test]
fn an_outline_fonts_glyphs_say_where_they_are_drawn_from_and_to() {
    let font = outlines_of(&plain_font(), " AV").unwrap();
    assert_eq!((font.height, font.ascent, font.linefeed, font.sheet_count, font.sheet_size), (48, 38, 48, 1, (1024, 1024)));
    let glyph = |c: char| font.glyphs[font.codes[&(c as u32)] as usize];
    // "A": ink 100 to 500 and 0 to 700 units of 1000, at 48 texels an em.
    let a = glyph('A');
    let near = |found: &[f32], wanted: &[f32]| found.iter().zip(wanted).all(|(a, b)| (a - b).abs() < 1e-3);
    assert!(near(&[a.advance], &[28.8]) && near(&a.bearing, &[4.8, 33.6]), "{a:?}");
    // The quad is the ink and at least the spread on every side, its texels as many as it is large.
    let ink = [4.8, 33.6, 24.0, 0.0];
    let spread = [ink[0] - a.plane[0], a.plane[1] - ink[1], a.plane[2] - ink[2], ink[3] - a.plane[3]];
    assert!(spread.iter().all(|s| (3.0 - 1e-3..3.6).contains(s)), "{spread:?}");
    let (across, down) = (a.atlas[2] - a.atlas[0], a.atlas[3] - a.atlas[1]);
    assert!(near(&[a.plane[2] - a.plane[0], a.plane[1] - a.plane[3]], &[f32::from(across), f32::from(down)]), "{a:?}");
    // A space moves the pen and draws nothing.
    assert_eq!(glyph(' '), GlyphRecord { advance: 12.0, ..GlyphRecord::default() });
    // No two glyphs, with a gap texel around each, share a texel of a sheet.
    let v = glyph('V');
    assert!(a.atlas[2] + 2 <= v.atlas[0] || v.atlas[2] + 2 <= a.atlas[0] || a.atlas[3] + 2 <= v.atlas[1], "{a:?} {v:?}");

    // The sheet is a record of four channels with one level, and the letter's texels are its field's.
    crate::cook::texture::verify_record(&font.sheets).unwrap();
    let (width, height, texels) = crate::cook::texture::record_level0(&font.sheets).unwrap();
    assert_eq!((width, height, crate::cook::texture::record_level_count(&font.sheets)), (1024, 1024, 1));
    let source = plain_font();
    let face = Face::parse(&source, 0).unwrap();
    let field = Field::of(Shape::of(&face, face.glyph_index('A').unwrap()).unwrap());
    for y in 0..field.height {
        let at = (a.atlas[1] as usize + y) * 1024 + a.atlas[0] as usize;
        assert_eq!(texels[at..at + field.width], field.texels[y * field.width..(y + 1) * field.width]);
        assert_eq!((texels[at - 1], texels[at + field.width]), ([0; 4], [0; 4]), "the gap beside row {y}");
    }
}

#[test]
fn a_glyph_past_a_cell_takes_as_many_as_it_needs() {
    let glyphs = [
        TestGlyph { advance: 500, contours: vec![] },
        TestGlyph { advance: 1000, contours: vec![vec![(0, 0), (0, 900), (900, 900), (900, 0)]] },
        TestGlyph { advance: 3000, contours: vec![vec![(0, 0), (0, 200), (2900, 200), (2900, 0)]] },
    ];
    let map: Vec<(u32, u16)> = (0x41..0x41 + 330).map(|code| (code, if code == 0x42 { 2 } else { 1 })).collect();
    let font = test_font(&glyphs, &map, &[]);
    let text: String = map.iter().map(|&(code, _)| char::from_u32(code).unwrap()).collect();
    let read = outlines_of(&font, &text).unwrap();
    // 18 x 18 cells a sheet; the wide one (139 texels and its spread) takes three.
    assert_eq!((read.glyphs.len(), read.sheet_count), (330, 2));
    let mut taken = std::collections::BTreeSet::new();
    for g in &read.glyphs {
        for y in g.atlas[1] - 1..=g.atlas[3] {
            assert!(taken.insert((g.sheet, g.atlas[0], y)) && taken.insert((g.sheet, g.atlas[2] - 1, y)), "{g:?} lies on another");
        }
    }
    // One wider than a sheet is refused.
    let glyphs = [TestGlyph { advance: 500, contours: vec![] }, TestGlyph { advance: 500, contours: vec![vec![(0, 0), (0, 200), (25000, 200), (25000, 0)]] }];
    let error = outlines_of(&test_font(&glyphs, &[(0x41, 1)], &[]), "A").unwrap_err();
    assert!(error.to_string().contains("larger than a sheet"), "{error}");
}

#[test]
fn a_font_of_version_3_still_reads_and_a_broken_one_does_not() {
    let (files, _) = cook_with(r#"{"file":"Title.ttf","size":40}"#, plain_font()).unwrap();
    let old = read_font(&files[0].1).unwrap();
    assert_eq!((old.version, old.sheet_kind, old.height, old.ascent, old.codes.len()), (3, crate::cook::native_data::SHEET_INTENSITY, 40, 32, 3));
    // "A" of the version 3 test above: its cell 2 right of the pen, 20 wide and 32 high, its baseline row 30.
    let a = old.glyphs[old.codes[&0x41] as usize];
    assert_eq!((a.advance, a.plane, a.atlas), (24.0, [2.0, 30.0, 22.0, -2.0], [26, 1, 46, 33]));

    let source = plain_font();
    let face = Face::parse(&source, 0).unwrap();
    let codes = [(0x41, face.glyph_index('A').unwrap()), (0x56, face.glyph_index('V').unwrap())];
    let good = outline_font(&face, &codes).unwrap();
    read_font(&good).unwrap();
    let changed = |at: usize, v: &[u8]| {
        let mut bytes = good.clone();
        bytes[at..at + v.len()].copy_from_slice(v);
        read_font(&bytes)
    };
    let glyphs = u32::from_le_bytes(good[0x4C..0x50].try_into().unwrap()) as usize;
    let entries = u32::from_le_bytes(good[0x48..0x4C].try_into().unwrap()) as usize;
    for (what, broken) in [
        ("a version to come", changed(4, &5u32.to_le_bytes())),
        ("version 3 with sheets of fields", changed(4, &3u32.to_le_bytes())),
        ("more glyphs than the file", changed(0x3C, &u32::MAX.to_le_bytes())),
        ("sheets past the end", changed(0x50, &0xFFFF_FF00u32.to_le_bytes())),
        ("a quad past its sheet", changed(glyphs + 34, &1025u16.to_le_bytes())),
        ("a glyph on no sheet", changed(glyphs + 28, &1u16.to_le_bytes())),
        ("an advance that is no number", changed(glyphs, &f32::NAN.to_le_bytes())),
        ("a code whose glyph is none of the font's", changed(entries, &7u32.to_le_bytes())),
        ("a file cut short", read_font(&good[..good.len() - 64])),
        ("no font", read_font(b"RFNT")),
    ] {
        assert!(broken.is_err(), "{what} was read");
    }
}

/// C-48: ranges that name the same characters many times are one range; what is left is charged.
#[test]
fn repeated_ranges_are_merged_before_they_are_written_out() {
    let asked = |text: &str| asked_codes(Some(&serde_json::from_str(text).unwrap()));
    let (codes, all) = asked(r#"{"chars": "bac\nb", "ranges": [["U+0061", "U+0063"], ["U+0062", "U+0065"], ["U+0041", "U+0041"]]}"#).unwrap();
    assert_eq!((codes, all), (vec![0x41, 0x61, 0x62, 0x63, 0x64, 0x65], false));
    let whole = vec![r#"["U+0020", "U+10FFFF"]"#; 2_000].join(",");
    let began = std::time::Instant::now();
    let _small = crate::cook::budget::scope(crate::cook::budget::Limits { items: 1_150_000, ..crate::cook::budget::MOD_FILE });
    let (codes, _) = asked(&format!(r#"{{"ranges": [{whole}]}}"#)).unwrap();
    assert_eq!(codes.len(), 0x11_0000 - 0x20 - 0x800 - 33);
    assert!(began.elapsed().as_secs() < 5, "{:?}", began.elapsed());
    assert!(asked(r#"{"ranges": [["U+0020", "U+FFFF"], ["U+0020", "U+FFFF"]]}"#).is_err(), "the characters written out are charged");
}
