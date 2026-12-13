//! nebula-fonts.pak: the fonts of Nebula's own text, "Nebula Text" (assets/fonts/nebula-text, SIL Open Font License 1.1), as the
//! version 4 fonts the game reads (font_cook::outline_font). It is a store of its own beside the program, so no game has to be
//! imported again for it, and the fonts stay a separate file under their own licence.
//!
//!   NebulaText/<set>.nfnt       what the set's languages show: every character of their columns of localization/NebulaText.tsv (English
//!                               where a cell is empty), the languages' own names and the signs beside texts. One set is loaded.
//!   NebulaText/<set>.kern       its pair kerning, where the font has any
//!   NebulaText/<region>-wide.nfnt   the region's other characters, for the names and texts of mods and players; loaded when one is needed
//!
//! A character is drawn differently in China, Taiwan, Japan and Korea, so each set comes from its own region's font. A character of the
//! table its font has no glyph for stops the cook, and is named.

use super::{kern_table, kerning, outline_font};
use crate::cook::store::{self, Placed};
use crate::destination::Destination;
use anyhow::{bail, Context, Result};
use std::collections::BTreeSet;
use std::fs::{self, File};
use std::io::{Seek, Write};
use std::path::Path;
use ttf_parser::{Face, GlyphId};

/// A set of languages that share one font file: its name, its region's font (NebulaText-<region>.ttf) and its columns of the table.
pub struct Set {
    pub name: &'static str,
    pub region: &'static str,
    pub columns: &'static [&'static str],
}

pub const SETS: [Set; 5] = [
    Set {
        name: "latin",
        region: "JP",
        columns: &["UsEnglish", "EuEnglish", "UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian", "EuDutch", "UsPortuguese"],
    },
    Set { name: "jp", region: "JP", columns: &["JpJapanese"] },
    Set { name: "kr", region: "KR", columns: &["KrKorean"] },
    Set { name: "cn", region: "CN", columns: &["CnSimpChinese"] },
    Set { name: "tw", region: "TW", columns: &["TwTradChinese"] },
];

/// The languages' own names: the language row shows them all whatever the language is.
pub const NAMES: &str = "English Français Español Deutsch Italiano Nederlands Português 日本語 한국어 简体中文 繁體中文";
/// Signs the menus draw beside their texts: in a set where its font has them.
const SIGNS: &str = "…–—‘’“”«»‹›•·×÷°±−≤≥←→↑↓■□▲△▼▽◀▶◆◇○●★☆♪✓✗";
/// No disc's: the store's readers ask for six characters.
const ID: &[u8; 8] = b"NEBULA\0\0";

/// The characters `set` must draw, from the table's text.
pub fn characters(table: &str, set: &Set) -> Result<BTreeSet<char>> {
    let mut rows = table.lines().filter(|line| !line.trim().is_empty()).map(|line| line.split('\t').collect::<Vec<_>>());
    let header = rows.next().context("the table of texts is empty")?;
    let column = |name: &str| header.iter().position(|cell| *cell == name).with_context(|| format!("the table of texts has no column {name}"));
    let english = column("UsEnglish")?;
    let columns = set.columns.iter().map(|name| column(name)).collect::<Result<Vec<_>>>()?;
    let mut out: BTreeSet<char> = NAMES.chars().chain(' '..='~').collect();
    for row in rows {
        for &at in &columns {
            let cell = row.get(at).copied().filter(|cell| !cell.is_empty()).or_else(|| row.get(english).copied()).unwrap_or_default();
            out.extend(cell.replace("\\n", "").chars().filter(|c| *c >= ' '));
        }
    }
    Ok(out)
}

/// Every file of the pak: (its path, its bytes). `font` gives a region's TrueType file.
pub fn text_fonts(table: &str, font: &dyn Fn(&str) -> Result<Vec<u8>>) -> Result<Vec<(String, Vec<u8>)>> {
    let mut out = Vec::new();
    let mut regions: Vec<&str> = SETS.iter().map(|set| set.region).collect();
    regions.dedup();
    for region in regions {
        let bytes = font(region)?;
        let face = Face::parse(&bytes, 0).map_err(|error| anyhow::anyhow!("the font of {region} cannot be read: {error}"))?;
        // What the region's sets leave: theirs is drawn already.
        let mut rest: BTreeSet<u32> = BTreeSet::new();
        for table in face.tables().cmap.iter().flat_map(|cmap| cmap.subtables).filter(|table| table.is_unicode()) {
            table.codepoints(|code| {
                rest.insert(code);
            });
        }
        let glyphs = |codes: &mut dyn Iterator<Item = u32>| -> Vec<(u32, GlyphId)> {
            codes.filter_map(|code| Some((code, char::from_u32(code).and_then(|c| face.glyph_index(c))?))).collect()
        };
        let mut drawn = BTreeSet::new();
        for set in SETS.iter().filter(|set| set.region == region) {
            let needed = characters(table, set)?;
            let lacking: String = needed.iter().filter(|c| face.glyph_index(**c).is_none()).take(40).collect();
            if !lacking.is_empty() {
                bail!("NebulaText-{region}.ttf has no glyph for {lacking} (the set {}): make the fonts again", set.name);
            }
            let codes: BTreeSet<u32> = needed.into_iter().chain(SIGNS.chars()).map(u32::from).collect();
            let codes = glyphs(&mut codes.into_iter());
            out.push((format!("NebulaText/{}.nfnt", set.name), outline_font(&face, &codes)?));
            let pairs = kerning(&face, &codes, f64::from(super::font_mtsdf::EM) / f64::from(face.units_per_em().max(1)));
            if !pairs.is_empty() {
                out.push((format!("NebulaText/{}.kern", set.name), kern_table(&pairs)?));
            }
            drawn.extend(codes.iter().map(|(code, _)| *code));
        }
        let wide = glyphs(&mut rest.difference(&drawn).copied());
        if !wide.is_empty() {
            out.push((format!("NebulaText/{}-wide.nfnt", region.to_ascii_lowercase()), outline_font(&face, &wide)?));
        }
    }
    Ok(out)
}

/// Writes nebula-fonts.pak at `output` from the table of texts and the folder of the four fonts; its size. The file before it stays until
/// the new one is whole.
pub fn write_text_fonts(table: &Path, folder: &Path, output: &Path) -> Result<u64> {
    let text = fs::read_to_string(table).with_context(|| format!("{} cannot be read", table.display()))?;
    let files = text_fonts(&text, &|region| {
        let path = folder.join(format!("NebulaText-{region}.ttf"));
        fs::read(&path).with_context(|| format!("{} cannot be read", path.display()))
    })?;
    let bytes: u64 = files.iter().map(|(_, bytes)| bytes.len() as u64).sum();
    Destination::claim(output, bytes + (1 << 20))?.write(|temporary| {
        let mut pak = File::options().read(true).write(true).create(true).truncate(true).open(temporary)?;
        pak.write_all(&vec![0u8; store::HEADER as usize])?;
        let mut placed = Vec::with_capacity(files.len());
        for (path, bytes) in &files {
            let end = pak.stream_position()?;
            let position = end.next_multiple_of(ALIGN);
            pak.write_all(&vec![0u8; (position - end) as usize])?;
            pak.write_all(bytes)?;
            placed.push(Placed { path: path.clone(), position, size: bytes.len() as u64, folder: false });
        }
        let end = pak.stream_position()?.next_multiple_of(ALIGN);
        let size = store::write_index(&mut pak, end, &placed, ID)?;
        pak.sync_all()?;
        Ok(size)
    })
}

/// Where a file starts, as the cook of a disc places one.
const ALIGN: u64 = 32;

#[cfg(test)]
#[path = "text_fonts_tests.rs"]
mod tests;
