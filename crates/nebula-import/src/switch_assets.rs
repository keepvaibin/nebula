//! The HD pictures and cutscenes of the player's own copy of the Switch version, as a mod's files: Nebula's Import folder
//! (`switch_c.rs`) and LumaLink's `lumalink switch` share this. Nothing of either game is here: `data/switch_textures.tsv`
//! holds numbers only, each picture's 64-bit key beside the hash, size and format of the Wii texture it stands for.
//!
//! The dump's `romfs/data` has its pictures in three places: `texture_replace/<set>.hix` (an index) with `<set>.har` (the
//! PNG files one after another), and `ondemand_texture_replace/MarioGalaxy/<key>.png`. They are written under Dolphin's
//! names (`tex1_<w>x<h>[_m]_<hash>_<format>[_mip<n>].png`), which Nebula and LumaLink turn into the game's own names as
//! for any texture pack. Every size and place read from the dump is checked before it is used.

use anyhow::{anyhow, bail, Context, Result};
use std::collections::{BTreeMap, HashSet};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

const TABLE: &str = include_str!("../data/switch_textures.tsv");
/// The dump's sets, the first one that has a picture gives it. The languages' have keys of their own (each language's
/// GAME OVER is another texture), so all of them are taken and the game shows the one it plays in.
const SETS: [&str; 5] = ["MarioGalaxy", "MarioGalaxy_Sub", "MarioGalaxy_en-US", "MarioGalaxy_es-419", "MarioGalaxy_es"];
const ONDEMAND: &str = "ondemand_texture_replace/MarioGalaxy";
const MOVIES: &str = "video_replace/MarioGalaxy/MovieData";
const BASE_LANGUAGES: [&str; 11] = [
    "EuDutch",
    "EuEnglish",
    "EuFrench",
    "EuGerman",
    "EuItalian",
    "EuSpanish",
    "JpJapanese",
    "KrKorean",
    "UsEnglish",
    "UsFrench",
    "UsSpanish",
];
const EXTRA_LANGUAGES: [(&str, &str); 3] = [
    ("AsTradChinese", "TwTradChinese"),
    ("CnSimpChinese", "CnSimpChinese"),
    ("UsPortuguese", "UsPortuguese"),
];
/// Switch-exclusive UI & Storybook layout archives under `romfs/LayoutData/`.
const SWITCH_LAYOUTS: [&str; 15] = [
    "ActionGuide.arc",
    "ActionGuideItem.arc",
    "AssistNotification.arc",
    "ButtonStorybook.arc",
    "Help.arc",
    "HelpActionGuide.arc",
    "HelpActionGuideList.arc",
    "OpenSoundtrack.arc",
    "PictureBook.arc",
    "PictureBookButton.arc",
    "PictureBookButtons.arc",
    "PictureBookChapter10.arc",
    "Soundtrack.arc",
    "SoundtrackItem.arc",
    "SoundtrackMenu.arc",
];
/// Larger than any picture or index of the dump; a file past it is not one.
const PICTURE_LIMIT: u32 = 128 << 20;
const INDEX_LIMIT: u64 = 16 << 20;
/// The longest side Nebula's pack reader takes (cook/pack_texture.rs).
const SIDE_LIMIT: u32 = 16384;
const PNG: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a];

/// How a picture gives its texture's value.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Use {
    AsIs,
    Transparency,
    Brightness,
    Both,
}

#[derive(Clone, Copy, Debug)]
struct Row {
    picture: u64,
    image: u64,
    width: u32,
    height: u32,
    format: u32,
    levels: u32,
    how: Use,
}

impl Row {
    fn file(&self, level: u8) -> String {
        let mips = if self.levels > 1 { "_m" } else { "" };
        let tail = if level == 0 { String::new() } else { format!("_mip{level}") };
        format!("tex1_{}x{}{mips}_{:016x}_{}{tail}.png", self.width, self.height, self.image, self.format)
    }
}

fn rows_of(text: &str) -> Vec<Row> {
    let row = |line: &str| -> Option<Row> {
        let f: Vec<&str> = line.split('\t').collect();
        let [picture, image, width, height, format, levels, how] = f[..] else { return None };
        Some(Row {
            picture: u64::from_str_radix(picture, 16).ok()?,
            image: u64::from_str_radix(image, 16).ok()?,
            width: width.parse().ok()?,
            height: height.parse().ok()?,
            format: format.parse().ok()?,
            levels: levels.parse().ok()?,
            how: match how {
                "0" => Use::AsIs,
                "1" => Use::Transparency,
                "2" => Use::Brightness,
                "3" => Use::Both,
                _ => return None,
            },
        })
    };
    text.lines().filter(|l| !l.is_empty() && !l.starts_with('#')).filter_map(row).collect()
}

/// Where a picture's bytes are.
#[derive(Clone, Debug)]
struct Place {
    file: PathBuf,
    at: u64,
    size: u32,
}

/// A dump, found and read.
#[derive(Debug)]
pub struct Dump {
    data: PathBuf,
    /// By picture, then by level (0 the picture itself).
    pictures: BTreeMap<u64, BTreeMap<u8, Place>>,
    /// The cutscenes, by name.
    pub movies: Vec<PathBuf>,
    /// Official 2-disc soundtrack `.ast` files from `romfs/OST/` (2025 Switch release).
    pub ost_tracks: Vec<PathBuf>,
    /// Switch-exclusive language archives (`(relative_path_under_romfs, source_path)`).
    pub extra_language_files: Vec<(PathBuf, PathBuf)>,
    /// Base/Wii Switch language `MessageData/Message.arc` overlays (`(<lang>/Message.arc, source_path)`).
    pub switch_message_files: Vec<(PathBuf, PathBuf)>,
    /// Switch-exclusive layout archives (`PictureBookChapter10.arc`, Soundtrack, Assist, Action Guide).
    pub switch_layouts: Vec<PathBuf>,
}

/// What a conversion made.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Report {
    /// HD pictures in the dump, without their smaller levels.
    pub pictures: u64,
    /// Those with a texture of the Wii game, and written.
    pub matched: u64,
    /// PNG files written, smaller levels too.
    pub files: u64,
    pub bytes: u64,
    /// Pictures the table has whose file could not be read.
    pub damaged: u64,
}

/// The `data` folder of a dump at or around `path`: the romfs, the folder that holds it (also as `romfs`, one level down),
/// `data`, or a folder inside it. Only a dump of Super Mario Galaxy is one.
pub fn data_folder(path: &Path) -> Option<PathBuf> {
    let is = |data: &Path| data.join("texture_replace").join("MarioGalaxy.hix").is_file();
    let mut near = vec![path.to_path_buf(), path.join("data"), path.join("romfs").join("data")];
    // texture_replace, or ondemand_texture_replace/MarioGalaxy.
    near.extend(path.ancestors().skip(1).take(3).map(Path::to_path_buf));
    if let Some(found) = near.into_iter().find(|p| is(p)) {
        return Some(found);
    }
    let mut below: Vec<PathBuf> = fs::read_dir(path).ok()?.flatten().take(256).map(|e| e.path()).filter(|p| p.is_dir()).collect();
    below.sort();
    below.iter().flat_map(|p| [p.join("data"), p.join("romfs").join("data")]).find(|p| is(p))
}

fn word(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
}

/// A set's index: 17 bytes a picture (key, level, place, size), the places counted from the end of the .har's header.
fn read_set(folder: &Path, set: &str, out: &mut BTreeMap<u64, BTreeMap<u8, Place>>) -> Result<()> {
    let (index, bank) = (folder.join(format!("{set}.hix")), folder.join(format!("{set}.har")));
    if !index.is_file() || !bank.is_file() {
        return Ok(());
    }
    let damaged = || anyhow!("{set}.hix or {set}.har is damaged or not complete");
    if fs::metadata(&index)?.len() > INDEX_LIMIT {
        return Err(damaged());
    }
    let b = fs::read(&index).with_context(|| format!("{set}.hix"))?;
    let mut head = [0u8; 12];
    let mut file = File::open(&bank).with_context(|| format!("{set}.har"))?;
    let whole = file.metadata()?.len();
    file.read_exact(&mut head).map_err(|_| damaged())?;
    if b.len() < 8 || &b[..4] != b"HIDX" || &head[..4] != b"HARC" {
        return Err(damaged());
    }
    let count = word(&b, 4) as usize;
    if count != (b.len() - 8) / 17 || (b.len() - 8) % 17 != 0 {
        return Err(damaged());
    }
    let mut own: BTreeMap<u64, BTreeMap<u8, Place>> = BTreeMap::new();
    for e in b[8..].chunks_exact(17) {
        let key = u64::from_le_bytes(e[..8].try_into().expect("eight bytes"));
        let (level, at, size) = (e[8], 12 + u64::from(word(e, 9)), word(e, 13));
        if size > PICTURE_LIMIT || at + u64::from(size) > whole || level > 14 {
            return Err(damaged());
        }
        own.entry(key).or_default().entry(level).or_insert(Place { file: bank.clone(), at, size });
    }
    // A picture is one set's with its levels, never two sets' mixed.
    for (key, levels) in own {
        out.entry(key).or_insert(levels);
    }
    Ok(())
}

impl Dump {
    /// The dump at `path` (see `data_folder`), or why it is none.
    pub fn open(path: &Path) -> Result<Dump> {
        let Some(data) = data_folder(path) else {
            bail!("{} is not an extracted copy of Super Mario Galaxy for Switch: choose the romfs folder", path.display())
        };
        let mut pictures = BTreeMap::new();
        for set in SETS {
            read_set(&data.join("texture_replace"), set, &mut pictures)?;
        }
        // Its own sets' pictures come before these. A folder that is not there gives none.
        for entry in fs::read_dir(data.join(ONDEMAND)).into_iter().flatten().flatten() {
            let file = entry.path();
            let key = file.file_stem().and_then(|s| s.to_str()).and_then(|s| s.parse::<u64>().ok());
            let (Some(key), Some("png"), Ok(meta)) = (key, file.extension().and_then(|e| e.to_str()), entry.metadata()) else { continue };
            if meta.is_file() && meta.len() <= u64::from(PICTURE_LIMIT) {
                let place = Place { file, at: 0, size: meta.len() as u32 };
                pictures.entry(key).or_insert_with(|| BTreeMap::from([(0, place)]));
            }
        }
        let mut movies: Vec<PathBuf> = fs::read_dir(data.join(MOVIES)).into_iter().flatten().flatten().map(|e| e.path()).collect();
        movies.retain(|p| {
            let plain = |s: &str| !s.is_empty() && s.bytes().all(|c| c.is_ascii_alphanumeric());
            p.is_file() && p.extension().is_some_and(|e| e == "webm") && p.file_stem().and_then(|s| s.to_str()).is_some_and(plain)
        });
        movies.sort();
        let mut ost_tracks = Vec::new();
        let mut extra_language_files = Vec::new();
        let mut switch_message_files = Vec::new();
        let mut switch_layouts = Vec::new();
        if let Some(romfs) = data.parent() {
            for entry in fs::read_dir(romfs.join("OST")).into_iter().flatten().flatten() {
                let p = entry.path();
                let plain = |s: &str| !s.is_empty() && s.bytes().all(|c| c.is_ascii_alphanumeric() || c == b'_');
                if p.is_file() && p.extension().is_some_and(|e| e == "ast") && p.file_stem().and_then(|s| s.to_str()).is_some_and(plain) {
                    ost_tracks.push(p);
                }
            }
            ost_tracks.sort();

            for lang_pair in EXTRA_LANGUAGES {
                let (src_lang, dst_lang) = lang_pair;
                for sub in ["LayoutData", "MessageData"] {
                    let dir = romfs.join(src_lang).join(sub);
                    for entry in fs::read_dir(&dir).into_iter().flatten().flatten() {
                        let p = entry.path();
                        if p.is_file() && p.extension().is_some_and(|e| e == "arc") {
                            if let Some(name) = p.file_name() {
                                extra_language_files.push((PathBuf::from(dst_lang).join(sub).join(name), p));
                            }
                        }
                    }
                }
            }
            extra_language_files.sort_by(|a, b| a.0.cmp(&b.0));

            for lang in BASE_LANGUAGES {
                let msg = romfs.join(lang).join("MessageData").join("Message.arc");
                if msg.is_file() {
                    switch_message_files.push((PathBuf::from(lang).join("Message.arc"), msg));
                }
            }
            switch_message_files.sort_by(|a, b| a.0.cmp(&b.0));

            let layout_dir = romfs.join("LayoutData");
            for name in SWITCH_LAYOUTS {
                let p = layout_dir.join(name);
                if p.is_file() {
                    switch_layouts.push(p);
                }
            }
        }
        Ok(Dump { data, pictures, movies, ost_tracks, extra_language_files, switch_message_files, switch_layouts })
    }

    /// The `data` folder it was read from.
    pub fn data(&self) -> &Path {
        &self.data
    }

    /// The bytes `textures` reads, about what it writes.
    pub fn texture_bytes(&self) -> u64 {
        let keys: HashSet<u64> = rows_of(TABLE).iter().map(|r| r.picture).collect();
        let of = |k: &u64| self.pictures.get(k).map_or(0, |l| l.values().map(|p| u64::from(p.size)).sum::<u64>());
        keys.iter().map(of).sum()
    }

    pub fn movie_bytes(&self) -> u64 {
        self.movies.iter().filter_map(|p| fs::metadata(p).ok()).map(|m| m.len()).sum()
    }

    pub fn ost_bytes(&self) -> u64 {
        self.ost_tracks.iter().filter_map(|p| fs::metadata(p).ok()).map(|m| m.len()).sum()
    }

    pub fn extra_language_bytes(&self) -> u64 {
        self.extra_language_files.iter().filter_map(|(_, p)| fs::metadata(p).ok()).map(|m| m.len()).sum()
    }

    pub fn switch_message_bytes(&self) -> u64 {
        self.switch_message_files.iter().filter_map(|(_, p)| fs::metadata(p).ok()).map(|m| m.len()).sum()
    }

    pub fn switch_layout_bytes(&self) -> u64 {
        self.switch_layouts.iter().filter_map(|p| fs::metadata(p).ok()).map(|m| m.len()).sum()
    }

    /// Writes the matched pictures into `folder` (made when it is not there). `progress` is given the bytes read so far
    /// and answers whether to go on.
    pub fn textures(&self, folder: &Path, progress: &mut dyn FnMut(u64) -> bool) -> Result<Report> {
        self.textures_by(&rows_of(TABLE), folder, progress)
    }

    fn textures_by(&self, rows: &[Row], folder: &Path, progress: &mut dyn FnMut(u64) -> bool) -> Result<Report> {
        fs::create_dir_all(folder)?;
        let mut report = Report { pictures: self.pictures.len() as u64, ..Report::default() };
        let mut done = 0u64;
        let mut written: HashSet<u64> = HashSet::new();
        for row in rows {
            let Some(levels) = self.pictures.get(&row.picture) else { continue };
            let mut base = None;
            for (&level, place) in levels {
                done += u64::from(place.size);
                if !progress(done) {
                    bail!("CANCELLED");
                }
                // A smaller level goes with its picture, and only at the size it must have.
                let picture = picture_at(place)?;
                let Some((size, bytes)) = picture.and_then(|b| usable(&b, row.how).map(|out| (out.0, out.1.unwrap_or(b)))) else {
                    if level == 0 {
                        report.damaged += 1;
                        break;
                    }
                    continue;
                };
                match (level, base) {
                    (0, _) => base = Some(size),
                    (_, Some((w, h))) if size == ((w >> level).max(1), (h >> level).max(1)) => {}
                    _ => continue,
                }
                let name = row.file(level);
                let mut file = File::create(folder.join(&name)).with_context(|| name.clone())?;
                file.write_all(&bytes).with_context(|| name.clone())?;
                report.files += 1;
                report.bytes += bytes.len() as u64;
            }
            if base.is_some() && written.insert(row.picture) {
                report.matched += 1;
            }
        }
        Ok(report)
    }
}

/// A picture's bytes; None when the file ends early.
fn picture_at(place: &Place) -> Result<Option<Vec<u8>>> {
    let mut file = File::open(&place.file).with_context(|| place.file.display().to_string())?;
    file.seek(SeekFrom::Start(place.at))?;
    let mut bytes = vec![0u8; place.size as usize];
    match file.read_exact(&mut bytes) {
        Ok(()) => Ok(Some(bytes)),
        Err(e) if e.kind() == std::io::ErrorKind::UnexpectedEof => Ok(None),
        Err(e) => Err(e.into()),
    }
}

/// A picture's size, and its new bytes when `how` changes it; None when it is no PNG Nebula takes.
fn usable(bytes: &[u8], how: Use) -> Option<((u32, u32), Option<Vec<u8>>)> {
    if bytes.len() < 33 || bytes[..8] != PNG {
        return None;
    }
    let side = |at: usize| u32::from_be_bytes([bytes[at], bytes[at + 1], bytes[at + 2], bytes[at + 3]]);
    let size = (side(16), side(20));
    if size.0 == 0 || size.1 == 0 || size.0 > SIDE_LIMIT || size.1 > SIDE_LIMIT {
        return None;
    }
    if how == Use::AsIs {
        return Some((size, None));
    }
    let mut decoder = png::Decoder::new(bytes);
    decoder.set_transformations(png::Transformations::normalize_to_color8() | png::Transformations::ALPHA);
    let mut reader = decoder.read_info().ok()?;
    let mut pixels = vec![0u8; reader.output_buffer_size()];
    let info = reader.next_frame(&mut pixels).ok()?;
    let channels = match info.color_type {
        png::ColorType::Rgba => 4,
        png::ColorType::GrayscaleAlpha => 2,
        _ => return None,
    };
    // One value for the four channels, as the console reads an intensity texture.
    let mut out = Vec::with_capacity(size.0 as usize * size.1 as usize * 4);
    for p in pixels[..info.buffer_size()].chunks_exact(channels) {
        let alpha = u32::from(p[channels - 1]);
        let light = if channels == 4 { (u32::from(p[0]) + u32::from(p[1]) + u32::from(p[2]) + 1) / 3 } else { u32::from(p[0]) };
        let value = match how {
            Use::Transparency => alpha,
            Use::Brightness => light,
            _ => (light * alpha + 127) / 255,
        };
        out.extend_from_slice(&[value as u8; 4]);
    }
    let mut made = Vec::new();
    let mut encoder = png::Encoder::new(&mut made, size.0, size.1);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Eight);
    encoder.write_header().ok()?.write_image_data(&out).ok()?;
    Some((size, Some(made)))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn picture(w: u32, h: u32, colour: [u8; 4]) -> Vec<u8> {
        let mut out = Vec::new();
        let mut e = png::Encoder::new(&mut out, w, h);
        e.set_color(png::ColorType::Rgba);
        e.set_depth(png::BitDepth::Eight);
        e.write_header().unwrap().write_image_data(&colour.repeat((w * h) as usize)).unwrap();
        out
    }

    fn pixel(bytes: &[u8]) -> [u8; 4] {
        let mut r = png::Decoder::new(bytes).read_info().unwrap();
        let mut b = vec![0; r.output_buffer_size()];
        r.next_frame(&mut b).unwrap();
        [b[0], b[1], b[2], b[3]]
    }

    fn set(folder: &Path, name: &str, pictures: &[(u64, u8, Vec<u8>)]) {
        let (mut index, mut bank) = (b"HIDX".to_vec(), b"HARC".to_vec());
        index.extend((pictures.len() as u32).to_le_bytes());
        bank.extend((pictures.len() as u32).to_le_bytes());
        bank.extend([0; 4]);
        for (key, level, bytes) in pictures {
            index.extend(key.to_le_bytes());
            index.push(*level);
            index.extend((bank.len() as u32 - 12).to_le_bytes());
            index.extend((bytes.len() as u32).to_le_bytes());
            bank.extend(bytes);
        }
        fs::write(folder.join(format!("{name}.hix")), index).unwrap();
        fs::write(folder.join(format!("{name}.har")), bank).unwrap();
    }

    fn row(picture: u64, image: u64, format: u32, levels: u32, how: Use) -> Row {
        Row { picture, image, width: 8, height: 4, format, levels, how }
    }

    /// A made-up dump: picture 1 with a level, 2 a transparency, 3 on demand, 4 in both places, 5 with no texture.
    fn dump(root: &Path) -> PathBuf {
        let data = root.join("My copy").join("romfs").join("data");
        for f in ["texture_replace", ONDEMAND, MOVIES] {
            fs::create_dir_all(data.join(f)).unwrap();
        }
        let t = data.join("texture_replace");
        let red = [200, 0, 0, 255];
        set(&t, "MarioGalaxy", &[(1, 0, picture(16, 8, red)), (1, 1, picture(8, 4, red)), (1, 2, picture(5, 5, red)), (4, 0, picture(8, 4, red))]);
        set(&t, "MarioGalaxy_es", &[(2, 0, picture(8, 4, [0, 0, 0, 90]))]);
        for (key, colour) in [(3u64, [1, 2, 3, 255]), (4, [9, 9, 9, 255]), (5, red)] {
            fs::write(data.join(ONDEMAND).join(format!("{key}.png")), picture(8, 4, colour)).unwrap();
        }
        for f in ["PrologueA.webm", "Ending B.webm", "notes.txt"] {
            fs::write(data.join(MOVIES).join(f), b"video").unwrap();
        }
        data
    }

    #[test]
    fn every_row_of_the_table_is_read_and_names_one_texture_once() {
        let rows = rows_of(TABLE);
        assert_eq!(rows.len(), TABLE.lines().filter(|l| !l.starts_with('#')).count());
        assert!(rows.len() > 1200);
        assert_eq!(rows.iter().map(|r| r.picture).collect::<HashSet<_>>().len(), rows.len());
        assert_eq!(rows.iter().map(|r| (r.image, r.width, r.height, r.format)).collect::<HashSet<_>>().len(), rows.len());
        for r in &rows {
            assert!(matches!(r.format, 0..=6 | 14) && r.width <= 1024 && r.height <= 1024 && r.width * r.height > 0, "{r:?}");
            assert!(r.how == Use::AsIs || r.format < 2, "only an intensity texture has one value: {r:?}");
        }
    }

    #[test]
    fn a_dump_is_found_from_every_folder_a_player_may_choose() {
        let root = tempfile::tempdir().unwrap();
        let data = dump(root.path());
        let romfs = data.parent().unwrap();
        for from in [root.path(), romfs.parent().unwrap(), romfs, &data, &data.join("texture_replace"), &data.join("ondemand_texture_replace"), &data.join(ONDEMAND)] {
            assert_eq!(data_folder(from).as_deref(), Some(data.as_path()), "{}", from.display());
        }
        let other = root.path().join("other");
        fs::create_dir_all(other.join("data/texture_replace")).unwrap();
        fs::write(other.join("data/texture_replace/MarioSunshine.hix"), b"HIDX").unwrap();
        assert_eq!(data_folder(&other), None);
        assert!(Dump::open(&other).unwrap_err().to_string().contains("romfs"));
    }

    #[test]
    fn pictures_take_dolphins_names_with_their_levels_and_intensity() {
        let root = tempfile::tempdir().unwrap();
        dump(root.path());
        let dump = Dump::open(root.path()).unwrap();
        assert_eq!(dump.movies.iter().map(|m| m.file_name().unwrap().to_str().unwrap()).collect::<Vec<_>>(), ["PrologueA.webm"]);
        let out = root.path().join("out");
        let rows = [row(1, 0xa, 14, 3, Use::AsIs), row(2, 0xb, 0, 1, Use::Transparency), row(3, 0xc, 14, 1, Use::AsIs), row(4, 0xd, 5, 1, Use::AsIs), row(77, 0xe, 14, 1, Use::AsIs)];
        let report = dump.textures_by(&rows, &out, &mut |_| true).unwrap();
        assert_eq!((report.pictures, report.matched, report.files, report.damaged), (5, 4, 5, 0));
        let mut names: Vec<String> = fs::read_dir(&out).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        names.sort();
        assert_eq!(names, [
            "tex1_8x4_000000000000000b_0.png", "tex1_8x4_000000000000000c_14.png", "tex1_8x4_000000000000000d_5.png",
            "tex1_8x4_m_000000000000000a_14.png", "tex1_8x4_m_000000000000000a_14_mip1.png",
        ]);
        assert_eq!(pixel(&fs::read(out.join(&names[0])).unwrap()), [90; 4]);
        assert_eq!(pixel(&fs::read(out.join(&names[2])).unwrap()), [200, 0, 0, 255], "the sets' picture comes before the one on demand");
        for (how, want) in [(Use::Brightness, 60), (Use::Both, 30)] {
            assert_eq!(pixel(&usable(&picture(1, 1, [30, 60, 90, 128]), how).unwrap().1.unwrap()), [want; 4]);
        }
        assert!(dump.textures_by(&rows, &out, &mut |_| false).unwrap_err().to_string().contains("CANCELLED"));
    }

    #[test]
    fn a_damaged_dump_is_refused_or_its_picture_left_out() {
        let root = tempfile::tempdir().unwrap();
        let data = dump(root.path());
        let one = data.join(ONDEMAND).join("3.png");
        fs::write(&one, b"not a picture, and longer than a header of one").unwrap();
        let report = Dump::open(root.path()).unwrap().textures_by(&[row(3, 0xc, 14, 1, Use::AsIs)], &root.path().join("out"), &mut |_| true).unwrap();
        assert_eq!((report.matched, report.files, report.damaged), (0, 0, 1));
        let index = data.join("texture_replace/MarioGalaxy.hix");
        let good = fs::read(&index).unwrap();
        let mut past = good.clone();
        past[21..25].copy_from_slice(&0x0700_0000u32.to_le_bytes());
        for bad in [good[..good.len() - 1].to_vec(), b"HIDX".to_vec(), [b"NOPE", &good[4..]].concat(), past] {
            fs::write(&index, bad).unwrap();
            assert!(Dump::open(root.path()).unwrap_err().to_string().contains("damaged"));
        }
    }

    #[test]
    fn ost_tracks_and_extra_languages_are_discovered() {
        let root = tempfile::tempdir().unwrap();
        let data = dump(root.path());
        let romfs = data.parent().unwrap();
        fs::create_dir_all(romfs.join("OST")).unwrap();
        fs::write(romfs.join("OST/01_SMG_CD1_l.ast"), b"ast-left").unwrap();
        fs::write(romfs.join("OST/01_SMG_CD1_r.ast"), b"ast-right").unwrap();
        fs::write(romfs.join("OST/bad name.ast"), b"ignored").unwrap();
        fs::create_dir_all(romfs.join("UsPortuguese/MessageData")).unwrap();
        fs::write(romfs.join("UsPortuguese/MessageData/Message.arc"), b"arc-pt").unwrap();
        fs::create_dir_all(romfs.join("CnSimpChinese/LayoutData")).unwrap();
        fs::write(romfs.join("CnSimpChinese/LayoutData/Font.arc"), b"arc-zh").unwrap();

        let opened = Dump::open(root.path()).unwrap();
        assert_eq!(
            opened.ost_tracks.iter().map(|p| p.file_name().unwrap().to_str().unwrap()).collect::<Vec<_>>(),
            ["01_SMG_CD1_l.ast", "01_SMG_CD1_r.ast"]
        );
        assert_eq!(opened.ost_bytes(), 17);
        assert_eq!(opened.extra_language_files.len(), 2);
        assert_eq!(opened.extra_language_bytes(), 12);
    }

    #[test]
    fn switch_layouts_and_base_switch_messages_are_discovered() {
        assert_eq!(SWITCH_LAYOUTS.len(), 15);
        let root = tempfile::tempdir().unwrap();
        let data = dump(root.path());
        let romfs = data.parent().unwrap();
        fs::create_dir_all(romfs.join("LayoutData")).unwrap();
        for name in SWITCH_LAYOUTS {
            fs::write(romfs.join("LayoutData").join(name), b"arc").unwrap();
        }
        for lang in BASE_LANGUAGES {
            fs::create_dir_all(romfs.join(lang).join("MessageData")).unwrap();
            fs::write(romfs.join(lang).join("MessageData/Message.arc"), b"msg").unwrap();
        }
        fs::create_dir_all(romfs.join("UsPortuguese/MessageData")).unwrap();
        fs::write(romfs.join("UsPortuguese/MessageData/Message.arc"), b"pt-msg").unwrap();

        let opened = Dump::open(root.path()).unwrap();
        assert_eq!(opened.switch_layouts.len(), 15);
        assert_eq!(opened.switch_layout_bytes(), 45);
        assert_eq!(opened.switch_message_files.len(), 11);
        assert_eq!(opened.switch_message_bytes(), 33);
        assert_eq!(opened.extra_language_files.len(), 1);
    }
}
