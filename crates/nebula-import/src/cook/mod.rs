//! The cooker: the game's files converted once, at import or on update, into what the native game reads.
//! Compressed files and archives are expanded, and every texture is a texture record (texture.rs, formats.rs). The
//! result is written as game.pak again: the partition's system files at their places, the file table with the cooked
//! files' new places and sizes, the files after it.

pub mod archive;
pub mod audio_data;
pub mod budget;
pub mod celestial;
pub mod census_invariants;
pub mod materials_table;
pub mod art_split;
mod art_tape;
pub mod beside;
pub mod block_forms;
pub mod debake;
pub mod debake_map;
pub mod distance;
pub mod dol;
pub mod ghost;
pub mod glow_face;
pub mod gltf;
pub mod modern_audio;
pub mod formats;
pub mod flac;
pub mod fluid_bodies;
pub mod fluid_pack;
pub mod fur;
pub mod material;
pub mod hit_record;
pub mod material_marks;
pub mod kcl;
pub mod lava_picture;
pub mod layout_anim;
pub mod layout_json;
pub mod layout_patch;
pub mod post_shader;
pub mod camera;
pub mod message;
pub mod message_merge;
pub mod mii_parts;
pub mod merge;
pub mod clip;
pub mod constant_rows;
#[cfg(test)]
mod corrupt_input_tests;
#[cfg(feature = "proof-tools")]
mod proof_tests;
#[cfg(feature = "proof-tools")]
pub use proof_tests::{clip_census, model_census};
pub mod programs;
pub mod curves;
pub mod mesh_order;
pub mod model_ir;
pub mod limits;
pub mod model_write;
pub mod card_trim;
pub mod omm_bake;
pub mod opacity_symbolic;
pub mod pn_aen;
pub mod thin_geom;
pub mod rt_data;
pub mod rt_census;
pub mod rt_marks;
pub mod rt_measure;
pub mod pipeline_list;
pub mod native_data;
pub mod effects;
pub mod overlay;
pub mod overlay_patches;
pub mod pack_tables;
pub mod pack_texture;
pub mod particle_json;
pub mod particles;
pub mod pbr_pack;
pub mod place_light;
pub mod placement_args;
pub mod clip_events;
pub mod font_cook;
pub mod ui_layout;
pub mod shader_loops;
pub mod sky_hdr;
pub mod sound;
pub mod movie_cook;
pub mod sound_effect;
pub mod sound_sequence;
pub mod sound_stream;
pub mod store;
pub mod table;
pub mod table_keys;
pub mod patch;
pub mod refuse;
pub mod surface_shader;
pub mod table_columns;
pub mod texture;
pub mod thp;
pub mod undither;
mod in_turn;
mod known;
pub mod memory;
#[cfg(test)]
mod made_disc_tests;
pub mod workers;

use anyhow::{bail, Context, Result};
use std::collections::{BTreeMap, BTreeSet};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::Path;

/// What a cook did: images by disc format, files rewritten, bytes in and out.
#[derive(Default, Debug)]
pub struct Stats {
    pub images: BTreeMap<String, u64>,
    pub cooked_files: u64,
    pub expanded_files: u64,
    pub bytes_in: u64,
    pub bytes_out: u64,
    /// Disc files and archive members the store leaves out: only a console or the game's tools read them.
    pub left_out: Vec<LeftOut>,
    /// The pipelines the files cooked draw with (NebulaData/Pipelines.bin).
    pub pipelines: pipeline_list::Pipelines,
    /// The disc's collision models cooked and proved (kcl::proof), and the octree leaves the proof walked.
    pub collision_models: u64,
    pub octree_leaves: u64,
    /// What the files cooked put in the surfaces' section (place_surfaces).
    pub gathered: pbr_pack::Gathered,
    /// Why the store has no surfaces' section (place_surfaces); None: it has one, or nothing asked for it.
    pub surfaces: Option<String>,
    /// Stage files the disc does not carry (a trimmed or damaged copy): their places have no water or sky.
    pub lacking: BTreeSet<String>,
}

impl Stats {
    fn note(&mut self, image: &texture::Image) {
        *self.images.entry(format!("{:?}", image.format)).or_default() += 1;
    }

    /// Adds another cook's counts (a file cooked on a thread of its own).
    fn merge(&mut self, other: Stats) {
        for (format, count) in other.images {
            *self.images.entry(format).or_default() += count;
        }
        self.cooked_files += other.cooked_files;
        self.expanded_files += other.expanded_files;
        self.bytes_in += other.bytes_in;
        self.bytes_out += other.bytes_out;
        self.left_out.extend(other.left_out);
        self.pipelines.merge(other.pipelines);
        self.collision_models += other.collision_models;
        self.octree_leaves += other.octree_leaves;
        self.gathered.merge(other.gathered);
        self.surfaces = self.surfaces.take().or(other.surfaces);
        self.lacking.extend(other.lacking);
    }

    pub fn summary(&self) -> String {
        let images: Vec<String> = self.images.iter().map(|(k, v)| format!("{k} {v}")).collect();
        #[allow(unused_mut)]
        let mut summary = format!(
            "{} files cooked, {} expanded, {} left out, {} -> {} bytes; images: {}; collision models proved: {}, octree \
             leaves agreeing: {}",
            self.cooked_files,
            self.expanded_files,
            self.left_out.len(),
            self.bytes_in,
            self.bytes_out,
            images.join(", "),
            self.collision_models,
            self.octree_leaves
        );
        #[cfg(feature = "proof-tools")]
        summary.push_str(&format!(
            "; tables proved: {}, reads agreeing: {}",
            table::proof::TABLES.load(std::sync::atomic::Ordering::Relaxed),
            table::proof::READS.load(std::sync::atomic::Ordering::Relaxed)
        ));
        #[cfg(feature = "proof-tools")]
        summary.push_str(&format!(
            "; camera clips proved: {}, reads agreeing: {}",
            camera::proof::CLIPS.load(std::sync::atomic::Ordering::Relaxed),
            camera::proof::READS.load(std::sync::atomic::Ordering::Relaxed)
        ));
        #[cfg(feature = "proof-tools")]
        summary.push_str(&format!(
            "; message files proved: {}, reads agreeing: {}",
            message::proof::FILES.load(std::sync::atomic::Ordering::Relaxed),
            message::proof::READS.load(std::sync::atomic::Ordering::Relaxed)
        ));
        if let Some(why) = &self.surfaces {
            summary.push_str(&format!("; no surfaces' section: {why}"));
        }
        summary
    }
}

fn extension(name: &str) -> String {
    name.rsplit_once('.').map_or(String::new(), |(_, e)| e.to_ascii_lowercase())
}

/// A name the stages' placement tables take: no extension, or a numeric one (commonpathpointinfo.2).
fn placement_table_name(name: &str) -> bool {
    let file = name.rsplit('/').next().unwrap_or(name);
    match file.rsplit_once('.') {
        None => true,
        Some((_, ext)) => !ext.is_empty() && ext.bytes().all(|b| b.is_ascii_digit()),
    }
}

/// Whether the cooker reads a file of this name (the others are copied as they are).
pub fn cooks(name: &str) -> bool {
    matches!(extension(name).as_str(), "arc" | "szs" | "gst" | "bti" | "bmd" | "bdl" | "bmt" | "cit" | "bas" | "brs" | "bme" | "bct" | "csw" | "bck" | "bca" | "btk" | "brk" | "bpk" | "bpa" | "btp" | "bva" | "blk" | "bla" | "bxk" | "bxa" | "tpl" | "brfnt" | "jpc" | "bcsv" | "tbl" | "pa" | "bcam" | "banmt" | "canm" | "thp" | "ast")
        || fur::is_fur_text(name)
}

/// Each file of the player's disc as imported: path, size and XXH64 of its bytes, and main.dol's as `sys/main.dol`. A
/// whole-disc mod is read against it, so only what the mod changed is taken, with no second copy of the game.
pub const DISC_FILES_PATH: &str = "NebulaData/DiscFiles.tsv";

/// The disc record's text: a line per file, `path<TAB>size<TAB>hash` (16 hex digits), in disc order.
pub fn disc_files_table(rows: &[(String, u64, u64)]) -> Vec<u8> {
    let mut text = String::with_capacity(rows.len() * 64);
    for (path, size, hash) in rows {
        text.push_str(&format!("{path}\t{size}\t{hash:016x}\n"));
    }
    text.into_bytes()
}

/// The disc record by lower-case path: (size, hash).
pub fn read_disc_files(text: &str) -> std::collections::HashMap<String, (u64, u64)> {
    text.lines()
        .filter_map(|line| {
            let mut parts = line.split('\t');
            let (path, size, hash) = (parts.next()?, parts.next()?.parse().ok()?, u64::from_str_radix(parts.next()?, 16).ok()?);
            Some((path.to_ascii_lowercase(), (size, hash)))
        })
        .collect()
}

/// A disc file only a console reads: the channel banner, the HOME menu (its module, its library's files and each
/// language's layout), the module list, and the save data's banner and icon for the console's data manager.
pub fn console_only(path: &str) -> bool {
    path == "opening.bnr"
        || path.starts_with("ModuleData/")
        || path.starts_with("HomeButton2/")
        || path.ends_with("/LayoutData/HomeButton.arc")
        || path == "ObjectData/SaveIconBanner.arc"
}

/// A file the store leaves out, and why (a phrase of the validator's text, `Validator.<why>`).
#[derive(Debug, Clone, PartialEq, Eq, PartialOrd, Ord)]
pub struct LeftOut {
    pub path: String,
    pub why: &'static str,
}

/// Why a disc file is left out (`console_only`).
pub const CONSOLE_ONLY: &str = "Cook.LeftOut.Console";
/// Why an archive member is left out (`tool_leftover`).
pub const TOOL_LEFTOVER: &str = "Cook.LeftOut.Tool";

/// An archive member left behind by the tools that made the game; no code opens one.
fn tool_leftover(file: &str) -> bool {
    matches!(extension(file).as_str(), "ini" | "prj" | "xnim" | "dvw" | "dvmat" | "dck" | "dtp" | "backup" | "csv#")
        || file.eq_ignore_ascii_case("collisionversion")
        || file.eq_ignore_ascii_case("debugmoveinfo")
}

/// What a source file (or a part of one) becomes in the store: bytes at a path below it, or a folder with no files.
pub struct StoreItem {
    pub path: String,
    /// Where it comes in the store's bytes against the others of its source file.
    pub order: usize,
    pub bytes: Option<Vec<u8>>,
}

/// Archives inside archives past this are refused (the game's own go one level down): each level can expand again.
const ARCHIVE_DEPTH_MAX: usize = 8;

/// One source file as the store holds it: itself cooked, or, an archive, a folder of its members cooked, side by side.
pub fn cook_entry(name: &str, bytes: Vec<u8>, stats: &mut Stats) -> Result<Vec<StoreItem>> {
    cook_entry_at(name, bytes, 0, stats)
}

fn cook_entry_at(name: &str, bytes: Vec<u8>, depth: usize, stats: &mut Stats) -> Result<Vec<StoreItem>> {
    let mut bytes = bytes;
    if archive::is_compressed(&bytes) {
        bytes = archive::expand(&bytes).with_context(|| format!("{name} cannot be expanded"))?;
        stats.expanded_files += 1;
    }
    if !archive::is_archive(&bytes) {
        let cooked = cook_bytes(name, &bytes, stats)?.unwrap_or(bytes);
        return Ok(vec![StoreItem { path: String::new(), order: 0, bytes: Some(cooked) }]);
    }
    if depth >= ARCHIVE_DEPTH_MAX {
        bail!("{name}: archives inside archives more than {ARCHIVE_DEPTH_MAX} deep");
    }
    let mut items = Vec::new();
    let members = archive::members(&bytes).with_context(|| format!("{name}: archive"))?;
    // What its texture-pattern clips swap, for its models' cutout states.
    let _swaps = omm_bake::ArchiveSwaps::set(&members);
    drop(bytes);
    for member in members {
        let file = member.path.rsplit('/').next().unwrap_or(&member.path);
        if tool_leftover(file) {
            stats.left_out.push(LeftOut { path: format!("{name}/{file}"), why: TOOL_LEFTOVER });
            continue;
        }
        for item in cook_entry_at(&format!("{name}/{file}"), member.bytes, depth + 1, stats)? {
            // The Mii parts file holds the native parts under their own name.
            let member_path = if mii_parts::is_source(file) {
                match member.path.rsplit_once('/') {
                    Some((folder, _)) => format!("{folder}/{}", mii_parts::NAME),
                    None => mii_parts::NAME.to_string(),
                }
            } else {
                member.path.clone()
            };
            let path = if item.path.is_empty() { member_path } else { format!("{member_path}/{}", item.path) };
            items.push(StoreItem { path, order: member.offset, bytes: item.bytes });
        }
    }
    if items.is_empty() {
        items.push(StoreItem { path: String::new(), order: 0, bytes: None });
    }
    stats.cooked_files += 1;
    Ok(items)
}

/// Writes a source file's items at `at` in their order, each on a boundary; their places, in the items' own order.
fn place(pak: &mut File, at: &mut u64, path: &str, items: Vec<StoreItem>, stats: &mut Stats) -> Result<Vec<store::Placed>> {
    let mut by_order: Vec<usize> = (0..items.len()).collect();
    by_order.sort_by_key(|i| items[*i].order);
    let mut places = vec![(0u64, 0u64); items.len()];
    for i in by_order {
        if let Some(bytes) = &items[i].bytes {
            pak.seek(SeekFrom::Start(*at))?;
            pak.write_all(bytes).with_context(|| format!("{path}/{} cannot be written", items[i].path))?;
            places[i] = (*at, bytes.len() as u64);
            stats.bytes_out += bytes.len() as u64;
            *at = (*at + bytes.len() as u64).div_ceil(ALIGN) * ALIGN;
        }
    }
    Ok(items
        .iter()
        .zip(places)
        .map(|(item, (position, size))| store::Placed {
            path: if item.path.is_empty() { path.to_string() } else { format!("{path}/{}", item.path) },
            position,
            size,
            folder: item.bytes.is_none(),
        })
        .collect())
}

/// The tables the surfaces' section is made by, while a disc's store is being cooked (write_cooked_pak).
static SURFACE_TABLES: std::sync::RwLock<Option<std::sync::Arc<census_invariants::Tables>>> = std::sync::RwLock::new(None);

fn surface_tables() -> Option<std::sync::Arc<census_invariants::Tables>> {
    SURFACE_TABLES.read().unwrap_or_else(|e| e.into_inner()).clone()
}

/// The endings of the models, motions, particles, layouts, fonts and messages that cook_file knows by their first bytes.
pub const MUST_READ: [&str; 18] = ["bdl", "bmd", "bck", "bca", "btk", "bpk", "btp", "blk", "brk", "bva", "jpc", "tpl", "brlyt", "brlan", "brfnt", "bmg", "thp", "ast"];

/// One file cooked: Some(new bytes), or None when it stays as it is. An archive is not one file (cook_entry).
pub fn cook_file(name: &str, bytes: Vec<u8>, stats: &mut Stats) -> Result<Option<Vec<u8>>> {
    let mut changed = false;
    let mut bytes = bytes;
    if archive::is_compressed(&bytes) {
        bytes = archive::expand(&bytes).with_context(|| format!("{name} cannot be expanded"))?;
        stats.expanded_files += 1;
        changed = true;
    }
    if archive::is_archive(&bytes) {
        bail!("{name} is an archive");
    }
    Ok(cook_bytes(name, &bytes, stats)?.or(changed.then_some(bytes)))
}

/// `cook_file` of one that is expanded already.
fn cook_bytes(name: &str, bytes: &[u8], stats: &mut Stats) -> Result<Option<Vec<u8>>> {
    if let Some(tables) = surface_tables() {
        stats.gathered.file(name, bytes, &tables);
    }
    // A texture's name starts with its file's stem; the names table keeps the file too (texture::name_record).
    let _naming = texture::NamingFile::set(name);
    let stem = name.rsplit('/').next().unwrap_or(name);
    let stem = stem.split('.').next().unwrap_or(stem);
    let cooked = if native_data::is_model_file(bytes) {
        let source = model_ir::Source::of(bytes);
        let mut ir = model_ir::read_file(bytes, source, stats).with_context(|| format!("{name}: model"))?;
        let hash = texture::xxh64(bytes);
        ir.surfaces = pbr_pack::model_key(&census_invariants::stem(name), hash);
        ir.falls = fluid_bodies::fall_shapes(&census_invariants::stem(name), &ir);
        // A material table draws on others' meshes, by its draws' own words.
        if let Some(tables) = surface_tables().filter(|_| source != model_ir::Source::Table) {
            if let Some((stops, wraps)) = stats.gathered.model(name, hash, &ir, &tables, &programs::written_or_unknown()) {
                ir.stops = stops.into();
                ir.wraps = wraps;
            }
        }
        Some(model_write::write(&ir, stem, &programs::written_or_unknown(), &mut stats.pipelines).with_context(|| format!("{name}: native model"))?)
    } else if native_data::is_animation_file(bytes) {
        Some(clip::write(&clip::read(bytes).with_context(|| format!("{name}: animation"))?))
    } else if bytes.starts_with(b"JPAC2-10") {
        let mut ir = particles::read_jpc(bytes, stats).with_context(|| format!("{name}: particles"))?;
        particles::name_textures(&mut ir, stem);
        stats.pipelines.add_particles(&ir);
        Some(particles::write(&ir))
    } else if bytes.starts_with(&[0x00, 0x20, 0xAF, 0x30]) || bytes.starts_with(&[0x30, 0xAF, 0x20, 0x00]) {
        Some(formats::tpl(bytes, stem, stats).with_context(|| format!("{name}: layout textures"))?)
    } else if bytes.starts_with(b"RLYT") || bytes.starts_with(b"TYLR") {
        let ir = ui_layout::read_layout(bytes).with_context(|| format!("{name}: layout"))?;
        Some(ui_layout::write_layout(&ir).with_context(|| format!("{name}: cooked layout"))?)
    } else if bytes.starts_with(b"RLAN") || bytes.starts_with(b"NALR") {
        let ir = ui_layout::read_animation(bytes).with_context(|| format!("{name}: layout animation"))?;
        Some(ui_layout::write_animation(&ir).with_context(|| format!("{name}: cooked layout animation"))?)
    } else if bytes.starts_with(b"STRM") && extension(name) == "ast" {
        Some(audio_data::ast(bytes).with_context(|| format!("{name}: stream"))?)
    } else if bytes.starts_with(b"THP\0") {
        Some(thp::movie(bytes).with_context(|| format!("{name}: movie"))?)
    } else if bytes.starts_with(b"AA_<") || bytes.starts_with(b"NSND") {
        Some(sound::archive(bytes).with_context(|| format!("{name}: audio archive"))?)
    } else if sound::is_sequence_path(name) {
        Some(sound::sequence(bytes).with_context(|| format!("{name}: sequence"))?)
    } else if extension(name) == "bme" {
        Some(sound::me_program(bytes).with_context(|| format!("{name}: ME program"))?)
    } else if bytes.starts_with(b"MESGbmg1") || bytes.starts_with(b"GSEM1gmb") {
        Some(message::cook(bytes).with_context(|| format!("{name}: messages"))?)
    } else if matches!(extension(name).as_str(), "bcsv" | "tbl" | "pa" | "bcam" | "banmt") {
        table::cook(bytes, true).with_context(|| format!("{name}: table"))?
    } else if placement_table_name(name) && table::is_bcsv(bytes) {
        table::cook(bytes, false).with_context(|| format!("{name}: placement table"))?
    } else if extension(name) == "gst" {
        Some(ghost::cook(bytes).with_context(|| format!("{name}: ghost"))?)
    } else if extension(name) == "canm" {
        Some(camera::cook(bytes).with_context(|| format!("{name}: camera animation"))?)
    } else if extension(name) == "bas" {
        Some(native_data::bas(bytes).with_context(|| format!("{name}: sound animation"))?)
    } else if extension(name) == "cit" {
        Some(native_data::cit(bytes).with_context(|| format!("{name}: chord table"))?)
    } else if extension(name) == "brs" || (extension(name) == "bmt" && !bytes.starts_with(b"J3D")) {
        Some(native_data::rhythm(bytes, &extension(name)).with_context(|| format!("{name}: rhythm library file"))?)
    } else if matches!(extension(name).as_str(), "bct" | "csw") {
        Some(native_data::speaker(bytes, &extension(name)).with_context(|| format!("{name}: speaker file"))?)
    } else if extension(name) == "kcl" {
        Some(kcl::cook(bytes, stats).with_context(|| format!("{name}: collision"))?)
    } else if fur::is_fur_text(name) {
        Some(fur::cook(bytes).with_context(|| format!("{name}: fur"))?)
    } else if bytes.starts_with(b"RFNT") || bytes.starts_with(b"TNFR") {
        // Its sheets are drawn anew, larger.
        let _work = memory::borrow(bytes.len() as u64 * 48);
        let textured = formats::font(bytes, stem, stats).with_context(|| format!("{name}: font"))?;
        Some(native_data::font_native(&textured).with_context(|| format!("{name}: font (native layout)"))?)
    } else if mii_parts::is_source(name) {
        Some(mii_parts::cook(bytes, stats).with_context(|| format!("{name}: Mii parts"))?)
    } else if extension(name) == "bti" {
        // A texture file whose image is a record already keeps it; every one's header turns host order.
        let textured = if texture::is_record(bytes.get(0x20..).unwrap_or(&[])) {
            // A record a mod gives in its texture file is read in place by the game: it lies whole (M-168).
            texture::verify_record(&bytes[0x20..]).with_context(|| format!("{name}: texture record"))?;
            bytes.to_vec()
        } else {
            formats::bti(bytes, stem, stats).with_context(|| format!("{name}: texture"))?
        };
        Some(native_data::bti_host(&textured).with_context(|| format!("{name}: texture (host order)"))?)
    } else {
        // The game reads these kinds in the cook's form alone and ends at any other: a mod's file of such a name with other bytes is refused here (C-08).
        let ending = extension(name);
        if refuse::from_a_mod() && MUST_READ.contains(&ending.as_str()) {
            return Err(refuse::refuse("Cook.NotItsKind", &[("file", name.to_string()), ("ending", ending)]));
        }
        None
    };
    if cooked.is_some() {
        stats.cooked_files += 1;
    }
    Ok(cooked)
}

/// A file of the partition's file table: its node's index, path, place and size.
pub struct PakFile {
    pub node: usize,
    pub path: String,
    pub offset: u64,
    pub length: u64,
}

/// The partition's file table's files, by node.
pub fn pak_files(fst: &[u8]) -> Result<Vec<PakFile>> {
    let count = u32::from_be_bytes(fst.get(8..12).context("an empty file table")?.try_into().unwrap()) as usize;
    let names = count * 12;
    if names > fst.len() {
        bail!("the file table is shorter than its node count");
    }
    let name = |n: usize| -> Result<String> {
        let at = names + (u32::from_be_bytes(fst[n * 12..n * 12 + 4].try_into().unwrap()) & 0x00FF_FFFF) as usize;
        let end = fst.get(at..).context("a file name past the table")?.iter().position(|b| *b == 0).context("a file name")?;
        Ok(String::from_utf8_lossy(&fst[at..at + end]).into_owned())
    };
    let mut files = Vec::new();
    let mut folders: Vec<(String, usize)> = Vec::new();
    for n in 1..count {
        while folders.last().is_some_and(|(_, end)| n >= *end) {
            folders.pop();
        }
        let word = |o: usize| u32::from_be_bytes(fst[n * 12 + o..n * 12 + o + 4].try_into().unwrap());
        let label = name(n)?;
        if fst[n * 12] != 0 {
            folders.push((label, word(8) as usize));
        } else {
            let mut path: String = folders.iter().map(|(f, _)| format!("{f}/")).collect();
            path.push_str(&label);
            files.push(PakFile { node: n, path, offset: (word(4) as u64) << 2, length: word(8) as u64 });
        }
    }
    Ok(files)
}

/// The system area of a game partition: boot.bin, bi2.bin, the apploader, main.dol and the file table at their
/// offsets, up to `end` (the file table's reserve included).
pub struct SystemArea {
    pub bytes: Vec<u8>,
    pub fst_offset: usize,
    pub fst_size: usize,
}

impl SystemArea {
    pub fn fst(&self) -> &[u8] {
        &self.bytes[self.fst_offset..self.fst_offset + self.fst_size]
    }
}

fn be32(bytes: &[u8], at: usize) -> u32 {
    u32::from_be_bytes(bytes[at..at + 4].try_into().unwrap())
}

const ALIGN: u64 = 32;

/// Held by every cook that fills the shared lists (pipeline_list, texture::NAMES): the store's, the mods' store and the
/// run time's one file (cook_c), so none meets another's half-written.
pub static COOK_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

/// Ray tracing's tables, checked by their parser first: each stage's numbers (its water's clearness, above and under
/// the surface, too) and the particle effects' light (rt_data.rs). A pack's rows are laid over them (overlay.rs).
fn place_rt_tables(pak: &mut File, at: &mut u64, stats: &mut Stats) -> Result<Vec<store::Placed>> {
    let mut placed = Vec::new();
    for table in [rt_data::Table::Stages, rt_data::Table::Effects] {
        let item = StoreItem { path: String::new(), order: 0, bytes: Some(table.shipped_bytes()?) };
        placed.extend(place(pak, at, table.path(), vec![item], stats)?);
    }
    Ok(placed)
}

/// The largest side of a sky's face the cook draws: a quarter of the art's (sky_hdr.rs SIDE_MOST) on a computer, an eighth
/// on any phone or tablet (an iPhone or an iPad as an Android one, C-04). The stages' records take their suns and each
/// sky's mean light from it (pbr_pack.rs). Its texels are not stored: no renderer reads a sky's cube (A-002, C-02).
const SKY_SIDE: usize = if cfg!(any(target_os = "android", target_os = "ios")) { sky_hdr::SIDE_MOST / 8 } else { sky_hdr::SIDE_MOST / 4 };

/// The surfaces', the stages' and the skies' section (pbr_pack.rs). A sky's texels are stored nowhere: no renderer reads
/// them (A-002, C-02); the traced picture takes a sky's mean light from the section. A disc whose surfaces the tables do not all name
/// (another region's) has none, and why is told: the renderer then goes by each draw's own words.
///
/// `tell` takes the share done by now, and says whether the player lets it go on.
fn place_surfaces(pak: &mut File, at: &mut u64, tell: &mut dyn FnMut(f64) -> bool, stats: &mut Stats) -> Result<Vec<store::Placed>> {
    let tables = census_invariants::shipped()?;
    let mut gathered = std::mem::take(&mut stats.gathered);
    let item = |bytes: Vec<u8>| vec![StoreItem { path: String::new(), order: 0, bytes: Some(bytes) }];
    let start = *at;
    // Told through the skies' preparation and each sky's steps: the minutes they take move the bar.
    let mut told = |share: f64| -> Result<()> { if tell(share) { Ok(()) } else { Err(anyhow::Error::new(Cancelled)) } };
    // The finished colour pictures the section's records name (pbr_pack.rs Gathered::finish): placed with it or not at all.
    let pictures = gathered.take_pictures();
    match gathered.cook_told(&tables, SKY_SIDE, &mut |_| Ok(()), &mut told) {
        Ok((pack, _)) => {
            let mut placed = place(pak, at, pbr_pack::PATH, item(pack.to_bytes()), stats)?;
            for (hash, record) in pictures {
                placed.extend(place(pak, at, &pbr_pack::picture_path(hash), item(record), stats)?);
            }
            Ok(placed)
        }
        // A stop, or a disk that does not take it, ends the import.
        Err(why) if why.is::<Cancelled>() || why.chain().any(|e| e.is::<std::io::Error>()) => Err(why),
        Err(why) => {
            // What was placed is given up: the next file goes over it.
            *at = start;
            stats.surfaces = Some(format!("{why:#}"));
            Ok(Vec::new())
        }
    }
}

/// The player stopped the import.
#[derive(Debug)]
struct Cancelled;
impl std::fmt::Display for Cancelled {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("the import was cancelled")
    }
}
impl std::error::Error for Cancelled {}

/// The import's parts on its progress bar by the time each takes, in thousandths: the first reading of the models, the
/// files, the stages' water; the skies take the rest. From timed imports of 2026-12-26, with 4 threads and with 16. A
/// phone's skies are smaller and its blocks take longer.
fn parts(form: block_forms::BlockForm) -> [u64; 3] {
    match form {
        block_forms::BlockForm::Astc => [35, 870, 25],
        _ => [40, 740, 25],
    }
}

/// What a file's cook is worth on the bar, in bytes: a film or a sound is all but written as it is, in about 1/60 of
/// the time a byte of a model archive takes (the same timed imports).
fn work(file: &PakFile) -> u64 {
    match extension(&file.path).as_str() {
        "thp" | "ast" | "aw" => file.length / 60,
        _ => file.length,
    }
}

/// Where each part of the import ends on the progress bar, whose length is `total`.
struct Bar {
    first: u64,
    files: u64,
    water: u64,
    total: u64,
    work: u64,
}

impl Bar {
    fn of(files: &[PakFile]) -> Self {
        // Of the files' size, so that a bar shown in bytes (Android's) stays near the disc's own.
        let bytes: u64 = files.iter().map(|f| f.length).sum();
        let total = bytes + bytes / 8 + bytes / 2;
        let part = |thousandths: u64| (u128::from(total) * u128::from(thousandths) / 1000) as u64;
        let [first, cooked, water] = parts(block_forms::device_form()).map(part);
        let cooked = first + cooked;
        Self { first, files: cooked, water: cooked + water, total, work: files.iter().map(work).sum::<u64>().max(1) }
    }

    /// Where the bar stands with `done` of the files' work done.
    fn in_files(&self, done: u64) -> u64 {
        self.first + (u128::from(done.min(self.work)) * u128::from(self.files - self.first) / u128::from(self.work)) as u64
    }
}

/// Opens a file and hands its bytes, in turn, to the one that asked for it.
pub type Open<'a> = dyn FnMut(&PakFile, &mut dyn FnMut(&mut thp::Take) -> Result<()>) -> Result<()> + 'a;

/// All of a file's bytes.
pub fn whole(open: &mut Open, file: &PakFile) -> Result<Vec<u8>> {
    let mut bytes = vec![0u8; file.length as usize];
    open(file, &mut |take| take(&mut bytes))?;
    Ok(bytes)
}

/// What a file's cook gives: its items and the hash of its own bytes, or why it has none.
type Cooked = (Result<(Vec<StoreItem>, u64)>, Stats);

/// The disc's files as write_cooked_pak has them cooked: read in disc order, and each written in its turn, so game.pak is
/// the same, byte for byte, as one cooked a file at a time.
struct DiscCook<'a, 'b> {
    order: &'a [&'a PakFile],
    open: &'a mut Open<'b>,
    pak: &'a mut File,
    at: &'a mut u64,
    stats: &'a mut Stats,
    /// Tells the bar of work done; an error once the player stops the import.
    count: &'a mut dyn FnMut(u64) -> Result<()>,
    /// What the store holds, each with its source file's node.
    placed: Vec<(usize, store::Placed)>,
    /// The disc's files: path, size and hash.
    rows: Vec<(String, u64, u64)>,
}

impl in_turn::Files for DiscCook<'_, '_> {
    type Job = (usize, Vec<u8>);
    type Done = Cooked;

    fn share(&self, index: usize) -> u64 {
        // A film is held a frame at a time (place_film).
        if extension(&self.order[index].path) == "thp" { 0 } else { memory_share(self.order[index], None) }
    }

    fn read(&mut self, index: usize) -> Result<in_turn::Read<Self::Job>> {
        let file = self.order[index];
        if console_only(&file.path) {
            (self.count)(work(file))?;
            return Ok(in_turn::Read::Later);
        }
        if is_film(self.open, file)? {
            return Ok(in_turn::Read::Later);
        }
        let bytes = whole(self.open, file)?;
        let share = memory_share(file, Some(&bytes));
        Ok(in_turn::Read::Work((index, bytes), share))
    }

    fn held(&self, (result, _): &Cooked) -> u64 {
        result.as_ref().map_or(0, |(items, _)| items.iter().filter_map(|i| i.bytes.as_ref()).map(|b| b.capacity() as u64).sum())
    }

    fn tell(&mut self, done: Option<usize>) -> Result<()> {
        (self.count)(done.map_or(0, |index| work(self.order[index])))
    }

    fn take(&mut self, index: usize, done: Option<Cooked>) -> Result<()> {
        let file = self.order[index];
        let (placed, hash) = match done {
            Some((result, stats)) => {
                self.stats.merge(stats);
                let (items, hash) = result?;
                (place(self.pak, self.at, &file.path, items, self.stats)?, hash)
            }
            None if console_only(&file.path) => {
                self.stats.left_out.push(LeftOut { path: file.path.clone(), why: CONSOLE_ONLY });
                return Ok(());
            }
            None => {
                let (size, hash) = place_film(self.pak, *self.at, self.open, file, self.count)?;
                self.stats.bytes_in += file.length;
                self.stats.bytes_out += size;
                self.stats.cooked_files += 1;
                let film = store::Placed { path: file.path.clone(), position: *self.at, size, folder: false };
                *self.at = (*self.at + size).div_ceil(ALIGN) * ALIGN;
                (vec![film], hash)
            }
        };
        self.rows.push((file.path.clone(), file.length, hash));
        self.placed.extend(placed.into_iter().map(|p| (file.node, p)));
        Ok(())
    }
}

/// The bytes held for a file while it is cooked: its own, those expanded, and what its cook makes of them, the large work
/// aside (memory::borrow). `bytes`: the file, once it was read.
fn memory_share(file: &PakFile, bytes: Option<&[u8]>) -> u64 {
    match extension(&file.path).as_str() {
        // A sound and what is made of it: a stream of its size, a wave archive of up to four times that.
        "ast" => 2 * file.length,
        "aw" => 5 * file.length,
        // A model as its cook has it: a large planet holds twenty times its size, a small model a few megabytes.
        _ => (4 << 20) + file.length + 14 * in_turn::expanded(file.length, bytes),
    }
}

/// Whether a file is a film (thp.rs): it is written as it is read, for the disc's are up to 412 MB.
fn is_film(open: &mut Open, file: &PakFile) -> Result<bool> {
    let mut start = [0u8; 4];
    if extension(&file.path) != "thp" || file.length < start.len() as u64 {
        return Ok(false);
    }
    open(file, &mut |take| take(&mut start))?;
    Ok(start == *thp::MAGIC_THP)
}

/// How long a film goes on before the bar moves and the player's cancel is asked for.
const FILM_TOLD: std::time::Duration = std::time::Duration::from_millis(100);

/// A film's bytes as they are read: their hash, and the bar.
struct FilmRead<'a> {
    file: &'a PakFile,
    hash: texture::Xxh64,
    told: u64,
    asked: std::time::Instant,
    count: &'a mut dyn FnMut(u64) -> Result<()>,
}

impl FilmRead<'_> {
    fn next(&mut self, take: &mut thp::Take, bytes: &mut [u8]) -> Result<()> {
        take(bytes)?;
        self.hash.add(bytes);
        if self.asked.elapsed() >= FILM_TOLD || self.hash.length() == self.file.length {
            self.asked = std::time::Instant::now();
            let done = (u128::from(work(self.file)) * u128::from(self.hash.length()) / u128::from(self.file.length)) as u64;
            (self.count)(done - self.told)?;
            self.told = done;
        }
        Ok(())
    }
}

/// A film cooked and written at `at` a frame at a time, as it is read: its size in the store and its own bytes' hash.
fn place_film(pak: &mut File, at: u64, open: &mut Open, file: &PakFile, count: &mut dyn FnMut(u64) -> Result<()>) -> Result<(u64, u64)> {
    let mut read = FilmRead { file, hash: texture::Xxh64::default(), told: 0, asked: std::time::Instant::now(), count };
    let mut size = 0;
    // A read or a write that fails and the player's cancel are said as they are: they are not the film's fault.
    let broken = std::cell::Cell::new(None);
    let keep = |result: Result<()>| {
        result.map_err(|why| {
            broken.set(Some(why));
            anyhow::anyhow!("the film's bytes stopped")
        })
    };
    let made = open(file, &mut |take| {
        let mut put = |place: usize, bytes: &[u8]| {
            let written = pak.seek(SeekFrom::Start(at + place as u64)).and_then(|_| pak.write_all(bytes));
            keep(written.with_context(|| format!("{} cannot be written", file.path)))
        };
        size = thp::stream(file.length as usize, &mut |bytes| keep(read.next(take, bytes)), &mut put).with_context(|| format!("{}: movie", file.path))?;
        // What lies past the last frame counts for the hash alone.
        let mut rest = vec![0u8; 1 << 16];
        while read.hash.length() < file.length {
            let part = (file.length - read.hash.length()).min(rest.len() as u64) as usize;
            keep(read.next(take, &mut rest[..part]))?;
        }
        Ok(())
    });
    match broken.take() {
        Some(why) => Err(why),
        None => made.map(|()| (size as u64, read.hash.finish())),
    }
}

/// Writes a cooked game.pak at `output` from a system area and a reader of the files' bytes. `progress(done, total)`
/// reports the files' bytes read and returns false to stop; it is asked while files are worked on too, with nothing more done.
pub fn write_cooked_pak(
    system: &SystemArea,
    open: &mut Open,
    output: &Path,
    progress: &mut dyn FnMut(u64, u64) -> bool,
    stats: &mut Stats,
) -> Result<u64> {
    let _cook = COOK_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let files = pak_files(system.fst())?;
    // A disc without some of the stages' files is made all the same, without those stages' water and sky (row 588).
    let lacked = fluid_pack::embed::lacked_stages(&files, &fluid_bodies::stage_names());
    let bar = Bar::of(&files);
    let total = bar.total;
    if !progress(0, total) {
        bail!("the import was cancelled");
    }
    // Never 0 again: that is the start.
    let room = memory::files();
    programs::prepare_written_files(&files, room, &mut |file| whole(open, file), &mut |share| progress(((share * bar.first as f64) as u64).max(1), total))?;
    // This cook's list, from none: each file's is merged into it as the file is written.
    stats.pipelines = pipeline_list::Pipelines::default();
    // Every named texture's row, for NebulaData/TextureNames.tsv; collecting ends with this cook, however it ends.
    struct Collecting;
    impl Drop for Collecting {
        fn drop(&mut self) {
            *texture::NAMES.lock().unwrap_or_else(|e| e.into_inner()) = None;
            hit_record::twins_clear();
            known::forget();
            *SURFACE_TABLES.write().unwrap_or_else(|e| e.into_inner()) = None;
        }
    }
    let _collecting = Collecting;
    known::begin(memory::pictures());
    let tables = census_invariants::shipped()?;
    #[cfg(test)]
    let tables = made_disc_tests::with_hills(tables);
    *SURFACE_TABLES.write().unwrap_or_else(|e| e.into_inner()) = Some(std::sync::Arc::new(tables));
    stats.gathered = pbr_pack::Gathered::default();
    stats.gathered.lack(lacked.iter().map(|(stage, _)| stage.to_string()));
    stats.lacking = lacked.into_iter().map(|(_, file)| file).collect();
    *texture::NAMES.lock().unwrap_or_else(|e| e.into_inner()) = Some(Vec::new());
    let mut pak = store::create(output).with_context(|| format!("{} cannot be created", output.display()))?;
    pak.write_all(&[0u8; store::HEADER as usize])?;
    let mut at = store::HEADER.div_ceil(ALIGN) * ALIGN;
    // The files' work done, counted as each file is cooked, in whatever order: one slow file does not hold the bar.
    let mut done = 0u64;
    let mut count = |more: u64| {
        done += more;
        if progress(bar.in_files(done), total) { Ok(()) } else { Err(anyhow::Error::new(Cancelled)) }
    };
    // AW files have no header: the audio archive's wave systems say where their waves lie.
    let mut waves = std::collections::BTreeMap::new();
    for file in files.iter().filter(|f| f.path.ends_with("AudioRes/SMR.szs")) {
        waves = audio_data::wave_layout(&whole(open, file)?).context("the audio archive's wave systems")?;
    }
    // In disc order, so a reader of the source reads forwards.
    let mut order: Vec<&PakFile> = files.iter().collect();
    order.sort_by_key(|f| f.offset);
    // The files are read here, one after another, and cooked on every core at once; each is written in its turn,
    // so game.pak is the same, byte for byte, as one cooked a file at a time.
    let waves = &waves;
    let cook_one = move |path: &str, bytes: Vec<u8>, stats: &mut Stats| -> Result<(Vec<StoreItem>, u64)> {
        let hash = texture::xxh64(&bytes);
        stats.bytes_in += bytes.len() as u64;
        // Whatever its name, a compressed file is expanded here: the game has no decompressor.
        let items = if cooks(path) || archive::is_compressed(&bytes) {
            cook_entry(path, bytes, stats)?
        } else if let Some(places) = waves.get(&audio_data::wave_archive_key(path)) {
            stats.cooked_files += 1;
            let cooked = audio_data::wave_archive(&bytes, places).with_context(|| format!("{path}: wave archive"))?;
            vec![StoreItem { path: String::new(), order: 0, bytes: Some(cooked) }]
        } else {
            vec![StoreItem { path: String::new(), order: 0, bytes: Some(bytes) }]
        };
        Ok((items, hash))
    };
    let cook_job = |(index, bytes): (usize, Vec<u8>)| {
        let path = &order[index].path;
        let mut stats = Stats::default();
        let _budget = budget::scope(budget::MOD_FILE);
        let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| cook_one(path, bytes, &mut stats)))
            .unwrap_or_else(|_| Err(anyhow::anyhow!("{path} could not be cooked")));
        (result, stats)
    };
    let mut cook = DiscCook { order: &order, open, pak: &mut pak, at: &mut at, stats, count: &mut count, placed: Vec::with_capacity(files.len()), rows: Vec::with_capacity(files.len() + 1) };
    in_turn::run(order.len(), room, &mut cook, cook_job)?;
    known::forget();
    let DiscCook { mut placed, rows: mut disc_rows, .. } = cook;
    // A folder lists its files in the file table's order, whatever order their bytes are in.
    placed.sort_by_key(|(node, _)| *node);
    let mut placed: Vec<store::Placed> = placed.into_iter().map(|(_, file)| file).collect();
    // The tables main.dol holds, as files of their own folder.
    let dol = system_dol(system)?;
    disc_rows.push(("sys/main.dol".to_string(), dol.len() as u64, texture::xxh64(dol)));
    let item = StoreItem { path: String::new(), order: 0, bytes: Some(disc_files_table(&disc_rows)) };
    placed.extend(place(&mut pak, &mut at, DISC_FILES_PATH, vec![item], stats)?);
    let extra = dol::tables(dol, stats)?;
    for (name, items) in extra {
        placed.extend(place(&mut pak, &mut at, &format!("{}/{name}", dol::FOLDER), items, stats)?);
    }
    // Where the disc's waves lie: a cooked archive no longer says, and mods' wave archives need it (overlay.rs).
    let layout = audio_data::layout_text(&waves).into_bytes();
    let item = StoreItem { path: String::new(), order: 0, bytes: Some(layout) };
    placed.extend(place(&mut pak, &mut at, overlay::WAVE_LAYOUT, vec![item], stats)?);
    let item = StoreItem { path: String::new(), order: 0, bytes: Some(stats.pipelines.checked_bytes()?) };
    placed.extend(place(&mut pak, &mut at, pipeline_list::PATH, vec![item], stats)?);
    // The textures' names: what mod import turns a Dolphin pack's files into, and what the dump names files by.
    let mut rows = texture::NAMES.lock().unwrap_or_else(|e| e.into_inner()).take().unwrap_or_default();
    let item = StoreItem { path: String::new(), order: 0, bytes: Some(texture::names_table(&mut rows)) };
    placed.extend(place(&mut pak, &mut at, texture::NAMES_PATH, vec![item], stats)?);
    placed.extend(place_rt_tables(&mut pak, &mut at, stats)?);
    // The stages' fluids, some seconds on one thread: stopped between stages when the player stops the import (C-03).
    placed.extend(fluid_pack::embed::place_fluid_paks_told(&mut pak, &mut at, &files, &mut |file| whole(open, file), stats, &mut |share| {
        progress(bar.files + (share.clamp(0.0, 1.0) * (bar.water - bar.files) as f64) as u64, total)
    })?);
    let mut tell = |share: f64| progress(bar.water + (share.clamp(0.0, 1.0) * (total - bar.water) as f64) as u64, total);
    placed.extend(place_surfaces(&mut pak, &mut at, &mut tell, stats)?);
    if !progress(total, total) {
        bail!("the import was cancelled");
    }
    // Nebula's placeholder model, the object archive a mod's missing class draws (docs/modding/reference/lumascript/references.md
    // section 4).
    let item = StoreItem { path: PLACEHOLDER_MODEL.to_string(), order: 0, bytes: Some(placeholder_model()?) };
    placed.extend(place(&mut pak, &mut at, PLACEHOLDER_ARCHIVE, vec![item], stats)?);
    // And its chime, which a mod's sound name no file has plays (references.md sections 4 and 5.1).
    let item = StoreItem { path: String::new(), order: 0, bytes: Some(placeholder_sound()?) };
    placed.extend(place(&mut pak, &mut at, PLACEHOLDER_SOUND, vec![item], stats)?);
    let at = store::write_index(&mut pak, at, &placed, system.bytes[..8].try_into().unwrap())?;
    pak.set_len(at)?;
    pak.sync_all().context("game.pak cannot be flushed to storage")?;
    Ok(at)
}

/// Nebula's placeholder archive in the store (references.md section 4): the game draws its model for a mod's missing
/// class (LumaRefs.cpp), and the start check (3.13, mod_start_check.cpp) turns mods off when a store lacks it.
pub const PLACEHOLDER_ARCHIVE: &str = "ObjectData/NebulaPlaceholder.arc";
/// The model in it, as the game's model manager finds an archive's model by the archive's name.
pub const PLACEHOLDER_MODEL: &str = "NebulaPlaceholder.bmd";

/// Nebula's placeholder sound in the store (references.md section 4, `nebula:placeholder/sound`): the audio service
/// plays it for a mod's sound name no file has (runtime/src/luma_audio.cpp kPlaceholderSound), and the start check
/// turns mods off when a store lacks it.
pub const PLACEHOLDER_SOUND: &str = "NebulaData/PlaceholderSound.nsfx";

/// The placeholder's chime as the mixer plays a mod's effect (NSFX), from data/placeholder/sound.wav (make_placeholder.py
/// writes it: 120 ms, two soft notes), cooked as a mod's `.sound.json` naming it is, carried in the importer so every
/// import cooks the same bytes.
pub fn placeholder_sound() -> Result<Vec<u8>> {
    let wav = include_bytes!("../../../../data/placeholder/sound.wav");
    let file = |name: &str| (name == "sound.wav").then(|| wav.to_vec());
    let none = |_: &str| None;
    let around = sound_effect::Around { file: &file, game_sound: &none, game_stream: &none, game_sequence: &none };
    let (nsfx, _) = sound_effect::cook(br#"{"kind": "effect", "file": "sound.wav"}"#, &around).context("the placeholder's sound")?;
    Ok(nsfx)
}

/// The placeholder model's file name without its extension: the stem its forms are cooked under.
pub const PLACEHOLDER_STEM: &str = "NebulaPlaceholder";

/// The placeholder's cooked model, from data/placeholder/model.gltf and its face.png (make_placeholder.py writes both),
/// carried in the importer so every import cooks the same bytes.
pub fn placeholder_model() -> Result<Vec<u8>> {
    let (model, _) = gltf::to_files(&placeholder_source()?, None, PLACEHOLDER_STEM).context("the placeholder's model")?;
    Ok(model)
}

/// The placeholder's model as the cook reads it: its program texts go in the game's program set (programs::write_set).
pub fn placeholder_ir() -> Result<model_ir::ModelIr> {
    Ok(gltf::to_ir(&placeholder_source()?, None).context("the placeholder's model")?.0)
}

/// data/placeholder/model.gltf with face.png inside it.
fn placeholder_source() -> Result<Vec<u8>> {
    let mut source: serde_json::Value =
        serde_json::from_slice(include_bytes!("../../../../data/placeholder/model.gltf")).context("the placeholder's model.gltf")?;
    let face = include_bytes!("../../../../data/placeholder/face.png");
    for image in source["images"].as_array_mut().context("the placeholder's model.gltf has no images")? {
        if image["uri"] != "face.png" {
            bail!("the placeholder's model.gltf names an image other than face.png");
        }
        image["uri"] = serde_json::Value::String(format!("data:image/png;base64,{}", gltf::base64_text(face)));
    }
    Ok(serde_json::to_vec(&source)?)
}

/// main.dol in a system area (its header's sections give its length).
pub(crate) fn system_dol(system: &SystemArea) -> Result<&[u8]> {
    let start = (be32(&system.bytes, 0x420) as usize) << 2;
    let header = system.bytes.get(start..start + 0x100).context("main.dol lies past the system area")?;
    let mut end = 0x100usize;
    for s in 0..18 {
        let (offset, size) = (be32(header, s * 4) as usize, be32(header, 0x90 + s * 4) as usize);
        if size != 0 {
            end = end.max(offset + size);
        }
    }
    system.bytes.get(start..start + end).context("main.dol runs past the system area")
}

/// The system area of an existing game.pak (the content format before cooking).
pub fn pak_system_area(pak: &mut File) -> Result<SystemArea> {
    let mut boot = vec![0u8; 0x440];
    pak.seek(SeekFrom::Start(0))?;
    pak.read_exact(&mut boot).context("game.pak is too short for a game partition")?;
    let dol = (be32(&boot, 0x420) as usize) << 2;
    let fst_offset = (be32(&boot, 0x424) as usize) << 2;
    let fst_size = (be32(&boot, 0x428) as usize) << 2;
    let fst_max = (be32(&boot, 0x42C) as usize) << 2;
    if dol == 0 || fst_offset == 0 || fst_max < fst_size {
        bail!("game.pak's boot header does not describe a game partition");
    }
    let mut dol_header = vec![0u8; 0x100];
    pak.seek(SeekFrom::Start(dol as u64))?;
    pak.read_exact(&mut dol_header)?;
    let mut dol_end = dol + 0x100;
    for s in 0..18 {
        let (offset, size) = (be32(&dol_header, s * 4) as usize, be32(&dol_header, 0x90 + s * 4) as usize);
        if size != 0 {
            dol_end = dol_end.max(dol + offset + size);
        }
    }
    // The boot header's words stay readable in the area; its numbers are compared to the file before any is allocated.
    let end = (fst_offset + fst_max).max(dol_end).max(boot.len());
    if end as u64 > pak.metadata()?.len() {
        bail!("game.pak ends inside its system files");
    }
    let mut bytes = vec![0u8; end];
    pak.seek(SeekFrom::Start(0))?;
    pak.read_exact(&mut bytes).context("game.pak ends inside its system files")?;
    Ok(SystemArea { bytes, fst_offset, fst_size })
}

/// Cooks the content folder `input` (a game.pak from before cooking, and the files beside it) into `output`.
pub fn cook_content(input: &Path, output: &Path, progress: &mut dyn FnMut(u64, u64) -> bool) -> Result<Stats> {
    if output.exists() {
        bail!("{} already exists", output.display());
    }
    let source = input.join("game.pak");
    let mut pak = File::open(&source).with_context(|| format!("{} cannot be opened", source.display()))?;
    let system = pak_system_area(&mut pak)?;
    fs::create_dir_all(output).with_context(|| format!("{} cannot be created", output.display()))?;
    let mut stats = Stats::default();
    let source_len = pak.metadata()?.len();
    let result = (|| {
        let target = output.join("game.pak");
        let mut open = |file: &PakFile, visit: &mut dyn FnMut(&mut thp::Take) -> Result<()>| -> Result<()> {
            if file.offset + file.length > source_len {
                bail!("{} lies past game.pak's end", file.path);
            }
            pak.seek(SeekFrom::Start(file.offset))?;
            visit(&mut |bytes| pak.read_exact(bytes).with_context(|| format!("{} cannot be read from game.pak", file.path)))
        };
        write_cooked_pak(&system, &mut open, &target, progress, &mut stats).map(|_| ())
    })();
    if let Err(error) = result {
        let _ = fs::remove_dir_all(output);
        return Err(error);
    }
    Ok(stats)
}

#[cfg(test)]
mod bar_tests {
    use super::{work, Bar, PakFile};

    #[test]
    fn the_bar_only_grows_and_ends_at_the_total() {
        let file = |path: &str, length: u64| PakFile { node: 0, path: path.to_string(), offset: 0, length };
        // A film and a sound far larger than the models, as on the disc.
        let files = [file("MovieData/A.thp", 1 << 30), file("ObjectData/B.arc", 14 << 20), file("AudioRes/C.ast", 200 << 20),
                     file("ObjectData/D.arc", 19 << 20), file("Music/E.aw", 1 << 20), file("opening.bnr", 6 << 10)];
        assert_eq!(work(&files[1]), files[1].length);
        assert!(work(&files[0]) < files[0].length / 50 && work(&files[0]) > 0);
        let bar = Bar::of(&files);
        let bytes: u64 = files.iter().map(|f| f.length).sum();
        assert_eq!(bar.total, bytes + bytes / 8 + bytes / 2);
        assert!(0 < bar.first && bar.first < bar.files && bar.files < bar.water && bar.water < bar.total);
        let (mut done, mut at) = (0, bar.in_files(0));
        assert_eq!(at, bar.first);
        for f in &files {
            done += work(f);
            assert!(bar.in_files(done) >= at, "{}", f.path);
            at = bar.in_files(done);
        }
        assert_eq!(at, bar.files);
        // The models, a thirtieth of the disc here, take most of the files' part: not the films that are only copied.
        assert!(bar.in_files(work(&files[1]) + work(&files[3])) - bar.first > (bar.files - bar.first) / 2);
    }
}

#[cfg(test)]
mod disc_record_tests {
    #[test]
    fn the_placeholder_sound_cooks_from_nebulas_data() {
        let nsfx = super::placeholder_sound().unwrap();
        assert_eq!(&nsfx[..4], super::sound_effect::MAGIC);
        let word = |at: usize| u32::from_le_bytes(nsfx[at..at + 4].try_into().unwrap());
        // 48 kHz mono, 120 ms (5760 frames), no loop: one chime, then it ends.
        assert_eq!((word(8), word(12), word(16), word(20), word(24)), (48_000, 1, 5_760, u32::MAX, 0));
        // The same bytes each time: every import cooks the same placeholder.
        assert_eq!(nsfx, super::placeholder_sound().unwrap());
    }

    /// A disc whose stages and skies the tables do not name (another region's) is packed without the surfaces' section,
    /// and says why; what was placed for it is given up.
    #[test]
    fn a_disc_the_tables_do_not_know_has_no_surfaces() {
        let path = std::env::temp_dir().join(format!("nebula-surfaces-{}.pak", std::process::id()));
        let mut pak = std::fs::File::create(&path).unwrap();
        let (mut at, mut stats) = (4096, super::Stats::default());
        let placed = super::place_surfaces(&mut pak, &mut at, &mut |_| true, &mut stats).unwrap();
        assert!(placed.is_empty() && at == 4096, "nothing placed, nothing kept");
        assert!(stats.surfaces.as_ref().is_some_and(|why| !why.is_empty()) && stats.summary().contains("no surfaces' section"));
        drop(pak);
        std::fs::remove_file(path).unwrap();
    }

    #[test]
    fn the_placeholder_model_cooks_from_nebulas_data() {
        assert_eq!([&b"Man"[..], b"Ma", b"M", b""].map(super::gltf::base64_text), ["TWFu", "TWE=", "TQ==", ""]);
        let model = super::placeholder_model().unwrap();
        assert!(model.len() > 1024, "{} bytes", model.len());
        // The same bytes each time: every import cooks the same placeholder.
        assert_eq!(model, super::placeholder_model().unwrap());
    }

    #[test]
    fn the_disc_record_reads_back_by_path() {
        let rows = vec![("StageData/A.arc".to_string(), 12u64, 0x0123_4567_89ab_cdefu64), ("sys/main.dol".to_string(), 4, 7)];
        let text = String::from_utf8(super::disc_files_table(&rows)).unwrap();
        let read = super::read_disc_files(&text);
        assert_eq!(read.len(), 2);
        assert_eq!(read["stagedata/a.arc"], (12, 0x0123_4567_89ab_cdef));
        assert_eq!(read["sys/main.dol"], (4, 7));
    }

    #[test]
    fn switch_romfs_picture_book_archives_cook_end_to_end() {
        let romfs = std::path::Path::new(r"C:\Users\User\Downloads\Super Mario Galaxy (XCI)\romfs\LayoutData");
        if !romfs.exists() {
            return;
        }
        for name in ["PictureBook.arc", "PictureBookButtons.arc", "PictureBookButton.arc", "PictureBookChapter10.arc"] {
            let path = romfs.join(name);
            let bytes = std::fs::read(&path).unwrap();
            let mut stats = super::Stats::default();
            let items = super::cook_entry(&format!("LayoutData/{name}"), bytes, &mut stats).unwrap();
            assert!(!items.is_empty(), "{name} cooked to empty");
            let nlyt_count = items.iter().filter(|i| i.bytes.as_deref().is_some_and(|b| b.starts_with(b"NLYT"))).count();
            assert!(nlyt_count >= 1, "{name} missing NLYT output");
            if name == "PictureBookChapter10.arc" {
                let ntpl_count = items.iter().filter(|i| i.bytes.as_deref().is_some_and(|b| b.starts_with(b"NTPL"))).count();
                assert_eq!(ntpl_count, 9, "PictureBookChapter10.arc should yield 9 NTPL textures");
            }
        }
    }
}
