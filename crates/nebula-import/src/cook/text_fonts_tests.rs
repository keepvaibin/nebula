use super::*;
use crate::cook::font_cook::read_font;
use crate::cook::font_cook::tests::plain_glyph_font;

const HEAD: &str = "id\tUsEnglish\tEuEnglish\tUsFrench\tEuFrench\tUsSpanish\tEuSpanish\tEuGerman\tEuItalian\tEuDutch\tJpJapanese\tUsPortuguese\tKrKorean\tCnSimpChinese\tTwTradChinese";

fn table(rows: &[(&str, &str, &str, &str)]) -> String {
    let mut text = HEAD.to_owned() + "\r\n";
    for (id, english, korean, german) in rows {
        text += &format!("{id}\t{english}\t\t\t\t\t\t{german}\t\t\t\t\t{korean}\t\t\r\n");
    }
    text
}

/// A font with one drawn glyph for each of the characters.
fn font_with(characters: impl IntoIterator<Item = char>) -> Vec<u8> {
    plain_glyph_font(&characters.into_iter().map(u32::from).collect::<BTreeSet<u32>>().into_iter().collect::<Vec<_>>())
}

#[test]
fn a_set_holds_its_languages_characters_and_every_languages_name() {
    let text = table(&[("A.One", "Give it\\nup", "포기", "Größe"), ("A.Two", "Zebra", "", "")]);
    let latin = characters(&text, &SETS[0]).unwrap();
    assert!("ößZebra語ñ한".chars().all(|c| latin.contains(&c)) && !latin.contains(&'포') && !latin.contains(&'\n'));
    let korean = characters(&text, &SETS[2]).unwrap();
    assert!("포기Zebra語한".chars().all(|c| korean.contains(&c)), "English where a cell is empty");
    assert!(!korean.contains(&'ß'));
    assert!(characters("id\tUsEnglish\r\n", &SETS[2]).unwrap_err().to_string().contains("KrKorean"));
}

#[test]
fn every_column_of_the_table_is_in_one_set() {
    let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../localization/NebulaText.tsv");
    let text = fs::read_to_string(path).unwrap();
    let mut columns: Vec<&str> = text.lines().next().unwrap().split('\t').skip(1).collect();
    let mut drawn: Vec<&str> = SETS.iter().flat_map(|set| set.columns).copied().collect();
    columns.sort_unstable();
    drawn.sort_unstable();
    assert_eq!(drawn, columns);
}

#[test]
fn the_pak_holds_each_sets_font_and_the_rest_of_its_region() {
    let text = table(&[("A.One", "Up", "포기", "Größe")]);
    let all: Vec<char> = NAMES.chars().chain(' '..='~').chain("Größe포기★".chars()).collect();
    let font = |region: &str| Ok(font_with(all.iter().copied().chain(if region == "KR" { "뷁쀍" } else { "" }.chars())));
    let files = text_fonts(&text, &font).unwrap();
    assert_eq!(files, text_fonts(&text, &font).unwrap(), "two cooks of the same fonts are the same files");
    let names: Vec<&str> = files.iter().map(|(name, _)| name.as_str()).collect();
    assert_eq!(
        names,
        [
            "NebulaText/latin.nfnt", "NebulaText/jp.nfnt", "NebulaText/jp-wide.nfnt", "NebulaText/kr.nfnt", "NebulaText/kr-wide.nfnt",
            "NebulaText/cn.nfnt", "NebulaText/cn-wide.nfnt", "NebulaText/tw.nfnt", "NebulaText/tw-wide.nfnt",
        ]
    );
    let codes = |name: &str| -> String {
        let font = read_font(&files.iter().find(|(path, _)| path == name).unwrap().1).unwrap();
        assert_eq!(font.version, crate::cook::font_cook::OUTLINE_VERSION);
        font.codes.keys().filter_map(|c| char::from_u32(*c)).collect()
    };
    assert!(codes("NebulaText/latin.nfnt").contains('ß') && codes("NebulaText/latin.nfnt").contains('★'));
    assert_eq!(codes("NebulaText/kr-wide.nfnt"), "ßö뷁쀍", "what the set draws is not drawn twice");
    assert!(codes("NebulaText/kr.nfnt").contains('포'));
}

#[test]
fn a_font_without_a_character_of_its_table_stops_the_cook() {
    let text = table(&[("A.One", "Up", "포기", "")]);
    let font = |_: &str| Ok(font_with(NAMES.chars().chain(' '..='~').chain("포".chars())));
    let why = text_fonts(&text, &font).unwrap_err().to_string();
    assert!(why.contains("NebulaText-KR.ttf has no glyph for 기 (the set kr)"), "{why}");
}

#[test]
fn the_pak_is_a_store_and_replaces_the_one_before_it_only_when_whole() {
    let dir = std::env::temp_dir().join(format!("nebula_text_fonts_{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).unwrap();
    let (texts, pak) = (dir.join("texts.tsv"), dir.join("nebula-fonts.pak"));
    fs::write(&texts, table(&[("A.One", "Up", "포기", "Größe")])).unwrap();
    for region in ["JP", "KR", "CN", "TW"] {
        fs::write(dir.join(format!("NebulaText-{region}.ttf")), font_with(NAMES.chars().chain(' '..='~').chain("öß포기".chars()))).unwrap();
    }
    let size = write_text_fonts(&texts, &dir, &pak).unwrap();
    assert_eq!(size, fs::metadata(&pak).unwrap().len());
    let before = fs::read(&pak).unwrap();
    read_font(&store::read_file(&pak, "NebulaText/kr.nfnt").unwrap()).unwrap();
    // A font that is gone: an error that names it, and the pak as it was.
    fs::remove_file(dir.join("NebulaText-TW.ttf")).unwrap();
    let why = format!("{:#}", write_text_fonts(&texts, &dir, &pak).unwrap_err());
    assert!(why.contains("NebulaText-TW.ttf cannot be read"), "{why}");
    assert_eq!(fs::read(&pak).unwrap(), before);
    assert_eq!(fs::read_dir(&dir).unwrap().filter(|f| f.as_ref().unwrap().file_name().to_string_lossy().ends_with(".importing")).count(), 0);
    fs::remove_dir_all(&dir).unwrap();
}

/// The fonts of the tree: NEBULA_TEXT_FONTS names their folder (assets/fonts/nebula-text), NEBULA_TEXT_PAK where the pak goes.
#[test]
#[ignore = "cooks the four whole fonts; needs NEBULA_TEXT_FONTS and NEBULA_TEXT_PAK"]
fn the_trees_fonts_hold_every_text() {
    let texts = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../localization/NebulaText.tsv");
    let pak = std::path::PathBuf::from(std::env::var_os("NEBULA_TEXT_PAK").unwrap());
    let size = write_text_fonts(&texts, Path::new(&std::env::var_os("NEBULA_TEXT_FONTS").unwrap()), &pak).unwrap();
    println!("{}: {size} bytes", pak.display());
    store::visit_folder(&pak, "NebulaText", &mut |name, bytes| {
        if let Ok(font) = read_font(&bytes) {
            println!("{name}: {} characters, {} sheets, {} bytes", font.codes.len(), font.sheet_count, bytes.len());
        } else {
            println!("{name}: {} bytes", bytes.len());
        }
    })
    .unwrap();
}
