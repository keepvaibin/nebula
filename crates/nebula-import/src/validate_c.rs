//! The validator as C functions, for the game (docs/modding/reference/validator-rules.md): `include/luma_validate.h`
//! declares them. The game calls `luma_validate` with no kept report at import (every rule) and with the mod's kept
//! report at each start (the rules that read the whole `.luma` are taken from it when it is for the same `.luma` and
//! the same game). The findings and their text are those of `luma_validate::validate`, field for field.

use luma_validate::{message, message_of, phrase, reason_of, recheck, Game, Input, Installed, Level, Names, Report, Saved, Source, Store, Table};
use std::cell::RefCell;
use std::collections::BTreeMap;
use std::ffi::{c_char, c_void, CStr, CString};
use std::path::PathBuf;

/// Called by a store's `folder` once for each name directly in the folder (the game's case; non-zero: a folder).
pub type LumaFolderSink = unsafe extern "C" fn(sink_context: *mut c_void, name: *const c_char, is_folder: u32);

#[repr(C)]
pub struct LumaGameStore {
    /// `size_of::<LumaGameStore>()`.
    pub size: u32,
    pub context: *mut c_void,
    /// The game's own case of a lowercase path, NUL-terminated in `out` when it fits; returns its length in bytes (0:
    /// the game has no such path).
    pub path: Option<unsafe extern "C" fn(context: *mut c_void, lower: *const c_char, out: *mut c_char, out_size: u32) -> u32>,
    /// The file at `path` when it is a table: its cooked bytes (NTBL) and its path in the store (null: `path`);
    /// 0 when it is no table. Valid until the next call on this store.
    pub table: Option<
        unsafe extern "C" fn(context: *mut c_void, path: *const c_char, bytes: *mut *const u8, bytes_size: *mut u64, store_path: *mut *const c_char) -> u32,
    >,
    /// The names directly in the folder at `lower`, each through `sink`; how many, or -1 when the path is no folder.
    pub folder: Option<unsafe extern "C" fn(context: *mut c_void, lower: *const c_char, sink: LumaFolderSink, sink_context: *mut c_void) -> i32>,
}

#[repr(C)]
pub struct LumaInstalledMod {
    /// Its file name, to name it in messages.
    pub file: *const c_char,
    pub on: u32,
    /// Its kept report (luma_report_kept).
    pub kept: *const u8,
    pub kept_size: u64,
}

#[repr(C)]
pub struct LumaOption {
    pub key: *const c_char,
    pub value: *const c_char,
}

#[repr(C)]
pub struct LumaValidateInput {
    pub size: u32,
    pub path: *const c_char,
    pub platform: *const c_char,
    pub nebula: *const c_char,
    pub region: *const c_char,
    pub languages: *const *const c_char,
    pub language_count: u32,
    pub names: *const c_char,
    pub names_size: u64,
    pub luma_api: u32,
    /// The game's services catalog (JSON with a `services` key, services/registry.md 9); null: kind 5 is not checked.
    pub services: *const c_char,
    pub services_size: u64,
    pub store: *const LumaGameStore,
    pub store_key: *const c_char,
    pub installed: *const LumaInstalledMod,
    pub installed_count: u32,
    pub position: u32,
    pub options: *const LumaOption,
    pub option_count: u32,
    pub kept: *const u8,
    pub kept_size: u64,
    /// The game's luma_types.json; null: kinds 1, 2 and 7 are not checked.
    pub types: *const c_char,
    pub types_size: u64,
    /// The renderer's feature names (JSON with a `renderer` key, luma.md revision 4); null: L806 is not checked.
    pub renderer: *const c_char,
    pub renderer_size: u64,
    /// The features this device's graphics have (start-check.md 3); null: L806 is not checked.
    pub device_features: *const *const c_char,
    pub device_feature_count: u32,
    /// The game's placement facts (smg_game.luma-placement.json, read for its `factory`); null: every placement's
    /// class but a planet's is left to the check after the mods' start. Needs `names`.
    pub placement: *const c_char,
    pub placement_size: u64,
}

#[repr(C)]
pub struct LumaFinding {
    pub code: u32,
    /// 0 an error (the mod is refused or off), 1 a note.
    pub level: u32,
    pub mod_id: *const c_char,
    pub file: *const c_char,
    /// 0 when the finding has no line or column.
    pub line: u32,
    pub column: u32,
    pub pointer: *const c_char,
    pub text: *const c_char,
}

/// Called by `luma_table_rows` once for each row's key.
pub type LumaTableRowSink = unsafe extern "C" fn(context: *mut c_void, key: *const c_char);

/// The keys of the rows a mod's table sets (luma_validate.h), by the validator's reader of it.
///
/// # Safety
/// `path` is NUL-terminated text and `bytes` `size` bytes, both valid during the call.
#[no_mangle]
pub unsafe extern "C" fn luma_table_rows(path: *const c_char, bytes: *const u8, size: u64, sink: Option<LumaTableRowSink>, context: *mut c_void) -> i32 {
    let Some(path) = text(path) else { return -1 };
    let bytes = if size == 0 { &[][..] } else if bytes.is_null() { return -1 } else { std::slice::from_raw_parts(bytes, size as usize) };
    let Some(keys) = luma_validate::tables::row_keys(&path, bytes) else { return -1 };
    let mut given = 0;
    for key in keys {
        let Ok(key) = CString::new(key) else { continue };
        if let Some(sink) = sink {
            sink(context, key.as_ptr());
        }
        given += 1;
    }
    given
}

/// What `luma_validate` returns.
pub struct LumaReport {
    /// None when the input was not valid.
    report: Option<Report>,
    kept: Vec<u8>,
    strings: Vec<[Option<CString>; 3]>,
    id: Option<CString>,
    version: Option<CString>,
    /// Touches.services: each platform and the name of a service its entry library requires, in import order.
    required: Vec<(String, CString)>,
    /// Touches.after_start: class, file and line, one per placement (references.md 3).
    after_start: Vec<(CString, CString, u32)>,
    /// Made by luma_report_read_kept: no rule ran (luma_report_state 2).
    from_kept: bool,
    /// The check could not finish (luma_report_state -2): the report holds one L807 Error and nothing is kept.
    failed: bool,
    shown: RefCell<Option<(CString, LumaFinding)>>,
    shown_not_checked: RefCell<Option<CString>>,
    /// Why the input was not valid (for the developer's log, in English).
    invalid: Option<CString>,
    /// luma_validate_pack's: the pack's own facts and its members (luma_pack_*).
    pack: Option<Box<PackFacts>>,
}

/// A pack's facts as the C side reads them (luma_validate_pack).
struct PackFacts {
    name: Option<CString>,
    saves_own: bool,
    /// id, version, file, url, sha256, role, note; required, enabled_by_default; the member's own check ran and passed.
    members: Vec<([Option<CString>; 7], bool, bool, i32)>,
    /// member id, option key, value as text.
    options: Vec<[CString; 3]>,
}

/// One member of a pack, as luma_pack_member_at gives it (luma_validate.h LumaPackMember).
#[repr(C)]
pub struct LumaPackMember {
    pub size: u32,
    pub id: *const c_char,
    pub version: *const c_char,
    pub file: *const c_char,
    pub url: *const c_char,
    pub sha256: *const c_char,
    pub role: *const c_char,
    pub note: *const c_char,
    pub required: u32,
    pub enabled_by_default: u32,
    pub checked: i32,
}

thread_local! {
    /// The text luma_validate_message and luma_validate_reason gave last on this thread.
    static SAID: RefCell<CString> = RefCell::new(CString::default());
}

/// The parameters a caller gives by name: an entry whose name or value is null is left out (the template then shows
/// `{name}`, so it is seen).
unsafe fn given(names: *const *const c_char, values: *const *const c_char, count: u32) -> Vec<(String, String)> {
    let names = list(names, count);
    let values = list(values, count);
    names.iter().zip(values).filter_map(|(n, v)| Some((text(*n)?, text(*v)?))).collect()
}

unsafe fn say(code: u16, names: *const *const c_char, values: *const *const c_char, count: u32, language: *const c_char,
              how: fn(u16, &[(&str, &str)], &str) -> String) -> *const c_char {
    let args = given(names, values, count);
    let args: Vec<(&str, &str)> = args.iter().map(|(n, v)| (n.as_str(), v.as_str())).collect();
    let language = text(language).unwrap_or_default();
    // As luma_validate: no panic crosses into C (audits/3.11.md, 09:12 note). None is known; the id stays visible.
    let said = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| how(code, &args, &language))).unwrap_or_else(|_| format!("{{L{code}}}"));
    let said = c(&said);
    SAID.with(|s| {
        *s.borrow_mut() = said;
        s.borrow().as_ptr()
    })
}

/// Rule `code`'s message with its parameters (`names[i]` = `values[i]`; a value `T:<text>` or plain is a literal,
/// `P:<id>` a phrase; the place as `mod`, `file`, `line`, `column`) in `language`. Valid until the next call of this
/// or luma_validate_reason on the same thread.
///
/// # Safety
/// `names` and `values` are null or hold `count` pointers, each null or NUL-terminated; `language` null or NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn luma_validate_message(code: u16, names: *const *const c_char, values: *const *const c_char, count: u32,
                                               language: *const c_char) -> *const c_char {
    say(code, names, values, count, language, message_of)
}

/// Why, without where: the `why` or `found` phrase filled with the parameters (else the whole message), as a screen
/// that names the mod and the file itself says it (the Mods screen). As luma_validate_message otherwise.
///
/// # Safety
/// As luma_validate_message.
#[no_mangle]
pub unsafe extern "C" fn luma_validate_reason(code: u16, names: *const *const c_char, values: *const *const c_char, count: u32,
                                              language: *const c_char) -> *const c_char {
    say(code, names, values, count, language, reason_of)
}

unsafe fn text(p: *const c_char) -> Option<String> {
    if p.is_null() {
        return None;
    }
    Some(CStr::from_ptr(p).to_string_lossy().into_owned())
}

unsafe fn list<'a, T>(p: *const T, n: u32) -> &'a [T] {
    if p.is_null() || n == 0 {
        &[]
    } else {
        std::slice::from_raw_parts(p, n as usize)
    }
}

fn c(s: &str) -> CString {
    CString::new(s.replace('\0', " ")).unwrap_or_default()
}

struct CStore(*const LumaGameStore);

impl Store for CStore {
    fn path(&self, lower: &str) -> Option<String> {
        let store = unsafe { &*self.0 };
        let f = store.path?;
        let lower = c(lower);
        let mut out = vec![0u8; 1024];
        loop {
            let n = unsafe { f(store.context, lower.as_ptr(), out.as_mut_ptr().cast(), out.len() as u32) } as usize;
            if n == 0 {
                return None;
            }
            if n < out.len() {
                return Some(String::from_utf8_lossy(&out[..n]).into_owned());
            }
            if n >= 1 << 20 {
                return None;
            }
            out = vec![0u8; n + 1];
        }
    }
    fn table(&self, path: &str) -> Option<Table> {
        // As the pak store does (store_view): the cooked table read by the cooker's own reader, its view built by the
        // same code; bytes that do not read as a table are no table (the patch rules then name the file as one
        // without rows).
        let store = unsafe { &*self.0 };
        let f = store.table?;
        let asked = c(path);
        let (mut bytes, mut size, mut store_path) = (std::ptr::null::<u8>(), 0u64, std::ptr::null::<c_char>());
        if unsafe { f(store.context, asked.as_ptr(), &mut bytes, &mut size, &mut store_path) } == 0 || bytes.is_null() {
            return None;
        }
        let bytes = unsafe { std::slice::from_raw_parts(bytes, usize::try_from(size).ok()?) };
        let ir = crate::cook::table::TableIr::from_ntbl(bytes).ok()?;
        let at = unsafe { text(store_path) }.unwrap_or_else(|| path.to_string());
        Some(crate::store_view::table_view(&crate::cook::store::store_path(at.trim_start_matches('/')), &ir))
    }
    fn read_table(&self, path: &str, bytes: &[u8]) -> Option<Table> {
        // Read here, as LumaLink's pak store reads it: the game's store gives only its own tables.
        crate::store_view::view_of_bytes(path, bytes)
    }
    // The kinds the game finds by name are this library's own list, as LumaLink's PakStore reads it.
    fn may_be_new(&self, path: &str) -> bool {
        crate::store_view::may_be_new(path)
    }
    fn folder(&self, lower: &str) -> Option<Vec<(String, bool)>> {
        unsafe extern "C" fn sink(context: *mut c_void, name: *const c_char, is_folder: u32) {
            let names = &mut *context.cast::<Vec<(String, bool)>>();
            if let Some(name) = text(name).filter(|n| !n.is_empty()) {
                names.push((name, is_folder != 0));
            }
        }
        let store = unsafe { &*self.0 };
        let f = store.folder?;
        let lower = c(lower);
        let mut names: Vec<(String, bool)> = Vec::new();
        let n = unsafe { f(store.context, lower.as_ptr(), sink, (&mut names as *mut Vec<(String, bool)>).cast()) };
        if n < 0 {
            return None;
        }
        // One entry per name, whatever order or repeats the store gave.
        names.sort();
        names.dedup_by(|a, b| a.0 == b.0 && {
            b.1 |= a.1;
            true
        });
        Some(names)
    }
}

/// The validator's view of a C store, for tests of the C interface.
#[doc(hidden)]
pub fn store_for_tests(store: &LumaGameStore) -> impl Store + '_ {
    CStore(store)
}

fn hex_sha1(bytes: &[u8]) -> String {
    use sha1::{Digest, Sha1};
    Sha1::digest(bytes).iter().map(|b| format!("{b:02x}")).collect()
}

fn invalid(why: &str) -> *mut LumaReport {
    Box::into_raw(Box::new(LumaReport {
        report: None,
        kept: Vec::new(),
        strings: Vec::new(),
        id: None,
        version: None,
        required: Vec::new(),
        after_start: Vec::new(),
        from_kept: false,
        failed: false,
        shown: RefCell::new(None),
        shown_not_checked: RefCell::new(None),
        invalid: Some(c(why)),
        pack: None,
    }))
}

/// A mod the check could not finish (M-144, M-150, M-161): its one L807 Error, state -2, nothing kept, so the game
/// refuses it at import and at the start with the reason in the player's words; `detail` (English) is for the
/// developer's log, through luma_report_invalid.
fn failed(path: &std::path::Path, why: luma_validate::NotCheckedWhy, detail: &str) -> LumaReport {
    let name = path.file_name().map_or_else(|| path.to_string_lossy().into_owned(), |n| n.to_string_lossy().into_owned());
    let report = luma_validate::not_checked(&name, why);
    let strings = report.findings.iter().map(|f| [f.mod_id.as_deref().map(c), Some(c(&f.file)), f.pointer.as_deref().map(c)]).collect();
    LumaReport {
        report: Some(report),
        kept: Vec::new(),
        strings,
        id: None,
        version: None,
        required: Vec::new(),
        after_start: Vec::new(),
        from_kept: false,
        failed: true,
        shown: RefCell::new(None),
        shown_not_checked: RefCell::new(None),
        invalid: Some(c(detail)),
        pack: None,
    }
}

unsafe fn run(input: &LumaValidateInput, pack: bool) -> Result<LumaReport, String> {
    let path = PathBuf::from(text(input.path).ok_or("path is null")?);
    let platform = text(input.platform).ok_or("platform is null")?;
    if !luma_validate::PLATFORMS.contains(&platform.as_str()) {
        return Err(format!("platform \"{platform}\" is not one of luma-format's"));
    }
    let nebula_text = text(input.nebula).ok_or("nebula is null")?;
    let nebula = luma_validate::semver::Version::parse(&nebula_text).ok_or_else(|| format!("nebula \"{nebula_text}\" is not a version"))?;
    let region = text(input.region);
    let languages: Vec<String> = list(input.languages, input.language_count).iter().filter_map(|&l| text(l)).collect();
    let names_text = (!input.names.is_null()).then(|| {
        let bytes = std::slice::from_raw_parts(input.names.cast::<u8>(), input.names_size as usize);
        String::from_utf8_lossy(bytes).into_owned()
    });
    let types_bytes = (!input.types.is_null()).then(|| std::slice::from_raw_parts(input.types.cast::<u8>(), input.types_size as usize));
    if types_bytes.is_some() && names_text.is_none() {
        return Err("types given without names".to_string());
    }
    let services_bytes = (!input.services.is_null()).then(|| std::slice::from_raw_parts(input.services.cast::<u8>(), input.services_size as usize));
    if services_bytes.is_some() && names_text.is_none() {
        return Err("services given without names".to_string());
    }
    let renderer_bytes = (!input.renderer.is_null()).then(|| std::slice::from_raw_parts(input.renderer.cast::<u8>(), input.renderer_size as usize));
    if renderer_bytes.is_some() && names_text.is_none() {
        return Err("renderer given without names".to_string());
    }
    let placement_bytes = (!input.placement.is_null()).then(|| std::slice::from_raw_parts(input.placement.cast::<u8>(), input.placement_size as usize));
    if placement_bytes.is_some() && names_text.is_none() {
        return Err("placement given without names".to_string());
    }
    // Each device feature is a name; one that is not, or a null in the list, is the caller's fault.
    let device_features: Option<Vec<String>> = if input.device_features.is_null() {
        None
    } else {
        let mut out = Vec::new();
        for (i, &f) in list(input.device_features, input.device_feature_count).iter().enumerate() {
            let name = text(f).ok_or_else(|| format!("device_features[{i}] is null"))?;
            if !luma_validate::names::feature_name_ok(&name) {
                return Err(format!("device_features[{i}] \"{name}\" is not a feature name"));
            }
            out.push(name);
        }
        out.sort();
        out.dedup();
        Some(out)
    };
    // The game's description of itself is the install's: one that does not read refuses the mod (L807), and it is never
    // checked again without it (M-161), which would leave the rules on its code and placements unchecked.
    let names = match &names_text {
        Some(t) => {
            let read = || -> Result<Names, String> {
                let mut n = Names { api: input.luma_api, ..Names::default() };
                n.add_rows(t).map_err(|line| format!("names line {line}: not name, signature, kind, line"))?;
                n.types = types_bytes.map(luma_validate::names::Types::from_json).transpose().map_err(|e| format!("types: {e}"))?;
                n.services = services_bytes.map(luma_validate::names::Services::from_json).transpose().map_err(|e| format!("services: {e}"))?;
                n.renderer_features = renderer_bytes.map(luma_validate::names::renderer_features_from_json).transpose().map_err(|e| format!("renderer: {e}"))?;
                n.factory = placement_bytes.map(luma_validate::names::factory_from_json).transpose().map_err(|e| format!("placement: {e}"))?;
                Ok(n)
            };
            match read() {
                Ok(n) => Some(n),
                Err(why) => {
                    return Ok(failed(&path, luma_validate::NotCheckedWhy::SelfDescription, &format!("the game's self-description does not read: {why}")));
                }
            }
        }
        None => None,
    };
    if let Some(s) = input.store.as_ref() {
        if s.size as usize != std::mem::size_of::<LumaGameStore>() {
            return Err(format!("store: size is {}, sizeof(LumaGameStore) is {} (luma_validate.h of another revision)", s.size, std::mem::size_of::<LumaGameStore>()));
        }
        if s.path.is_none() || s.table.is_none() || s.folder.is_none() {
            return Err("store: path, table and folder are each needed".to_string());
        }
    }
    let store = (!input.store.is_null()).then(|| CStore(input.store));
    let store_key = text(input.store_key).unwrap_or_default();
    // What identifies the game for a kept report: a change in any of it checks every rule again. The device's
    // features are not in it: L806 is a manifest rule, run at every start, and a laptop that switches GPUs
    // keeps its kept reports.
    let game_key = format!(
        "nebula {nebula}; region {}; platform {platform}; languages {}; api {}; names {}; types {}; services {}; renderer {}; placement {}; store {}",
        region.as_deref().unwrap_or("-"),
        languages.join(","),
        input.luma_api,
        names_text.as_deref().map_or_else(|| "-".to_string(), |t| hex_sha1(t.as_bytes())),
        types_bytes.map_or_else(|| "-".to_string(), hex_sha1),
        services_bytes.map_or_else(|| "-".to_string(), hex_sha1),
        renderer_bytes.map_or_else(|| "-".to_string(), hex_sha1),
        placement_bytes.map_or_else(|| "-".to_string(), hex_sha1),
        if store.is_some() { store_key.as_str() } else { "-" },
    );
    // Every other mod is given by its kept report; one that does not read is the caller's fault, never skipped.
    // `position` counts the caller's list: a mod left out above this one is not counted (M-103).
    let mut installed: Vec<Installed> = Vec::new();
    let mut left_out_above = 0usize;
    for (i, m) in list(input.installed, input.installed_count).iter().enumerate() {
        let file = text(m.file).ok_or_else(|| format!("installed[{i}]: file is null"))?;
        let saved = (!m.kept.is_null())
            .then(|| std::slice::from_raw_parts(m.kept, m.kept_size as usize))
            .and_then(Saved::parse)
            .ok_or_else(|| format!("installed[{i}] {file}: its kept report does not read; check it first"))?;
        match saved.installed(&file, m.on != 0) {
            Some(mod_) => installed.push(mod_),
            // A mod whose luma.json gives no id was refused; it can only be off.
            None if m.on == 0 => left_out_above += usize::from(input.position != u32::MAX && (i as u64) < u64::from(input.position)),
            None => return Err(format!("installed[{i}] {file}: on, but its kept report has no id (it was refused)")),
        }
    }
    let options: Option<BTreeMap<String, String>> =
        (!input.options.is_null()).then(|| list(input.options, input.option_count).iter().filter_map(|o| Some((text(o.key)?, text(o.value)?))).collect());
    let kept = (!input.kept.is_null()).then(|| std::slice::from_raw_parts(input.kept, input.kept_size as usize)).and_then(Saved::parse);

    let game = Game {
        nebula,
        region: region.as_deref(),
        extra_languages: &languages,
        names: names.as_ref(),
        device_features: device_features.as_deref(),
        store: store.as_ref().map(|s| s as &dyn Store),
    };
    let platforms = [platform.as_str()];
    let position = (input.position != u32::MAX).then(|| input.position as usize - left_out_above);
    // A placed mod is a folder laid out as the .luma is (luma.md 1). Its kept report stands for it while its files are
    // those the report names (source.rs: size and time, then the hash; code is always hashed).
    let source = if path.is_dir() { Source::Folder(&path) } else { Source::File(&path) };
    if pack {
        let checked = luma_validate::pack::validate_pack(&luma_validate::pack::PackInput { source, game: Some(&game), installed: &installed, platforms: &platforms });
        return Ok(pack_report(checked));
    }
    let report = recheck(
        &Input { source, game: Some(&game), installed: &installed, platforms: &platforms, options: options.as_ref(), position },
        kept.as_ref(),
        &game_key,
    );
    let kept = Saved::from_report(&report, &game_key).to_bytes();
    let strings = report
        .findings
        .iter()
        .map(|f| [f.mod_id.as_deref().map(c), Some(c(&f.file)), f.pointer.as_deref().map(c)])
        .collect();
    let (id, version, required, after_start) = from_touches(report.about.as_ref(), &report.touches);
    Ok(LumaReport { report: Some(report), kept, strings, id, version, required, after_start, from_kept: false, failed: false, shown: RefCell::new(None), shown_not_checked: RefCell::new(None), invalid: None, pack: None })
}

/// A pack's report as a LumaReport: its findings (the pack's and its members'), the pack's id and version, its tier,
/// and the facts luma_pack_* read. Nothing is kept: a pack is checked in full each time.
fn pack_report(p: luma_validate::pack::PackReport) -> LumaReport {
    let opt = |s: &Option<String>| s.as_deref().map(c);
    let members = p
        .members
        .iter()
        .map(|m| {
            let checked = m.report.as_ref().map_or(-1, |r| i32::from(r.passed()));
            (
                [Some(c(&m.id)), Some(c(&m.version)), opt(&m.file), opt(&m.url), Some(c(&m.sha256)), opt(&m.role), opt(&m.note)],
                m.required,
                m.enabled_by_default,
                checked,
            )
        })
        .collect();
    let options = p
        .options
        .iter()
        .flat_map(|(member, values)| values.iter().map(move |(key, value)| [c(member), c(key), c(value)]))
        .collect();
    let facts = PackFacts { name: opt(&p.name), saves_own: p.saves_own, members, options };
    let about = match (&p.id, &p.version) {
        (Some(id), Some(version)) => Some(luma_validate::About { id: id.clone(), version: version.clone(), conflicts: Vec::new(), needs: Vec::new(), takes_over: Vec::new() }),
        _ => None,
    };
    let report = Report {
        findings: p.findings,
        not_checked: Vec::new(),
        touches: luma_validate::Touches::default(),
        validator: luma_validate::VERSION,
        format: luma_validate::FORMAT,
        about,
        fingerprint: None,
        full: true,
        tier: p.tier,
    };
    let strings = report.findings.iter().map(|f| [f.mod_id.as_deref().map(c), Some(c(&f.file)), f.pointer.as_deref().map(c)]).collect();
    let (id, version, required, after_start) = from_touches(report.about.as_ref(), &report.touches);
    LumaReport {
        report: Some(report),
        kept: Vec::new(),
        strings,
        id,
        version,
        required,
        after_start,
        from_kept: false,
        failed: false,
        shown: RefCell::new(None),
        shown_not_checked: RefCell::new(None),
        invalid: None,
        pack: Some(Box::new(facts)),
    }
}

type Facts = (Option<CString>, Option<CString>, Vec<(String, CString)>, Vec<(CString, CString, u32)>);

/// What the accessors read beside the findings: id, version, the required services and the after-start rows, from a
/// report or a kept report. A touch row not in its form is left out (the validator writes them all).
fn from_touches(about: Option<&luma_validate::About>, touches: &luma_validate::Touches) -> Facts {
    let id = about.map(|a| c(&a.id));
    let version = about.map(|a| c(&a.version.to_string()));
    let required = touches
        .services
        .iter()
        .filter_map(|v| {
            let mut parts = v.split('\u{1f}');
            Some((parts.next()?.to_string(), c(parts.next()?)))
        })
        .collect();
    let after_start = touches
        .after_start
        .iter()
        .filter_map(|v| {
            let mut parts = v.split('\u{1f}');
            let (class, file, line) = (parts.next()?, parts.next()?, parts.next()?.parse().ok()?);
            Some((c(class), c(file), line))
        })
        .collect();
    (id, version, required, after_start)
}

/// A mod's kept report read as it is, no rule run (start-check.md: the scan's required permissions, before the
/// start's check): id, version, required services and after-start rows answer on it; count 0, kept null. Kept bytes
/// that do not read (another form, cut short, changed: the end line's SHA-1) give state -1 and why. Never null; give
/// it back to luma_report_free.
///
/// # Safety
/// `kept` is null or valid for `kept_size` bytes during the call.
#[no_mangle]
pub unsafe extern "C" fn luma_report_read_kept(kept: *const u8, kept_size: u64) -> *mut LumaReport {
    if kept.is_null() {
        return invalid("kept is null");
    }
    let bytes = std::slice::from_raw_parts(kept, kept_size as usize);
    match std::panic::catch_unwind(|| Saved::parse(bytes)) {
        Ok(Some(saved)) => {
            let (id, version, required, after_start) = from_touches(saved.about.as_ref(), &saved.touches);
            Box::into_raw(Box::new(LumaReport {
                report: None,
                kept: Vec::new(),
                strings: Vec::new(),
                id,
                version,
                required,
                after_start,
                from_kept: true,
                failed: false,
                shown: RefCell::new(None),
                shown_not_checked: RefCell::new(None),
                invalid: None,
                pack: None,
            }))
        }
        Ok(None) => invalid("the kept report does not read (made by another validator form, cut short, or changed); check the mod in full"),
        Err(payload) => invalid(&format!("the validator failed (a bug): {}", panic_text(payload.as_ref()))),
    }
}

/// After-start row `index` (0 first): 1 with the class, file and line, 0 past the last (the outputs untouched). On a
/// report from luma_validate or luma_report_read_kept; the strings are valid until luma_report_free.
///
/// # Safety
/// As luma_report_state; each output is null or writable.
#[no_mangle]
pub unsafe extern "C" fn luma_report_after_start(report: *const LumaReport, index: u32, class_name: *mut *const c_char, file: *mut *const c_char, line: *mut u32) -> u32 {
    let Some((class, f, l)) = report.as_ref().and_then(|r| r.after_start.get(index as usize)) else { return 0 };
    if let Some(out) = class_name.as_mut() {
        *out = class.as_ptr();
    }
    if let Some(out) = file.as_mut() {
        *out = f.as_ptr();
    }
    if let Some(out) = line.as_mut() {
        *out = *l;
    }
    1
}

/// Which installed mods each mod's check against the others reads (luma_validate::cross, M-103).
pub struct LumaCross {
    reads: Vec<Vec<u32>>,
}

/// The plan for the mods `installed[0..count]` (in list order; `on` is not read): each kept report read once. Null
/// when `installed` is null with a count, or the plan failed (a bug): the caller then checks each mod against every
/// other, as without a plan. Give it back to luma_cross_free.
///
/// # Safety
/// `installed` is null or valid for `count` entries, each `kept` null or valid for its `kept_size` bytes.
#[no_mangle]
pub unsafe extern "C" fn luma_cross_plan(installed: *const LumaInstalledMod, count: u32) -> *mut LumaCross {
    if installed.is_null() && count != 0 {
        return std::ptr::null_mut();
    }
    let mods = list(installed, count);
    let planned = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let facts: Vec<Option<luma_validate::cross::Facts>> = mods
            .iter()
            .map(|m| {
                (!m.kept.is_null())
                    .then(|| std::slice::from_raw_parts(m.kept, m.kept_size as usize))
                    .and_then(Saved::parse)
                    .and_then(|s| luma_validate::cross::Facts::of(&s))
            })
            .collect();
        luma_validate::cross::plan(&facts)
    }));
    match planned {
        Ok(reads) => Box::into_raw(Box::new(LumaCross { reads })),
        Err(_) => std::ptr::null_mut(),
    }
}

/// The indexes (into the plan's list, lowest first) of the mods mod `index`'s check reads, their number in `*count`;
/// null with 0 past the last mod or for a null plan.
///
/// # Safety
/// `cross` is null or from luma_cross_plan, not yet freed; `count` is null or writable. Valid until luma_cross_free.
#[no_mangle]
pub unsafe extern "C" fn luma_cross_of(cross: *const LumaCross, index: u32, count: *mut u32) -> *const u32 {
    let reads = cross.as_ref().and_then(|c| c.reads.get(index as usize));
    if let Some(out) = count.as_mut() {
        *out = reads.map_or(0, |r| r.len() as u32);
    }
    reads.map_or(std::ptr::null(), |r| r.as_ptr())
}

/// # Safety
/// `cross` is null or from luma_cross_plan, not yet freed.
#[no_mangle]
pub unsafe extern "C" fn luma_cross_free(cross: *mut LumaCross) {
    if !cross.is_null() {
        drop(Box::from_raw(cross));
    }
}

/// Validates the mod at `input->path` against the running game. Never null; give it back to luma_report_free.
///
/// # Safety
/// `input` is null or points at a LumaValidateInput whose pointers are null or valid for the counts and sizes given,
/// and whose store's functions may be called on this thread until this returns.
#[no_mangle]
pub unsafe extern "C" fn luma_validate(input: *const LumaValidateInput) -> *mut LumaReport {
    if input.is_null() {
        return invalid("input is null");
    }
    if (*input).size as usize != std::mem::size_of::<LumaValidateInput>() {
        return invalid(&format!("input size is {}, not sizeof(LumaValidateInput) = {}", (*input).size, std::mem::size_of::<LumaValidateInput>()));
    }
    let input = &*input;
    let path = PathBuf::from(text(input.path).unwrap_or_default());
    answer(std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| run(input, false))), &path)
}

/// Checks the `.lumas` (or installed pack folder) at `input->path` against the running game, as luma_validate checks
/// a mod: the pack's rules (L900 to L912) and each bundled member's own check. `kept`, `options` and `position` are
/// not read. Never null; read with luma_report_* and luma_pack_*, give back to luma_report_free.
///
/// # Safety
/// As luma_validate.
#[no_mangle]
pub unsafe extern "C" fn luma_validate_pack(input: *const LumaValidateInput) -> *mut LumaReport {
    if input.is_null() {
        return invalid("input is null");
    }
    if (*input).size as usize != std::mem::size_of::<LumaValidateInput>() {
        return invalid(&format!("input size is {}, not sizeof(LumaValidateInput) = {}", (*input).size, std::mem::size_of::<LumaValidateInput>()));
    }
    let input = &*input;
    let path = PathBuf::from(text(input.path).unwrap_or_default());
    answer(std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| run(input, true))), &path)
}

fn pack_of(report: *const LumaReport) -> Option<&'static PackFacts> {
    // SAFETY: the caller's contract (a live report from luma_validate_pack) makes the borrow valid until it is freed.
    unsafe { report.as_ref().and_then(|r| r.pack.as_deref()).map(|p| &*(p as *const PackFacts)) }
}

/// The pack's members in pack order; 0 for a report not of luma_validate_pack, or a pack.json that did not read.
///
/// # Safety
/// `report` is null or from luma_validate_pack, not yet freed.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_member_count(report: *const LumaReport) -> u32 {
    pack_of(report).map_or(0, |p| p.members.len() as u32)
}

/// Member `index` into `*out` (its `size` set by the caller): 0, or -1 for a null out, a size below the struct's, an
/// index past the count. Its texts live as long as the report.
///
/// # Safety
/// As luma_pack_member_count; `out` is null or points at a LumaPackMember.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_member_at(report: *const LumaReport, index: u32, out: *mut LumaPackMember) -> i32 {
    let (Some(p), Some(out)) = (pack_of(report), out.as_mut()) else { return -1 };
    if (out.size as usize) < std::mem::size_of::<LumaPackMember>() {
        return -1;
    }
    let Some((texts, required, enabled, checked)) = p.members.get(index as usize) else { return -1 };
    let at = |i: usize| texts[i].as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
    out.id = at(0);
    out.version = at(1);
    out.file = at(2);
    out.url = at(3);
    out.sha256 = at(4);
    out.role = at(5);
    out.note = at(6);
    out.required = u32::from(*required);
    out.enabled_by_default = u32::from(*enabled);
    out.checked = *checked;
    0
}

/// The pack's name (null: none read), and 1 when it plays from its own saves (`"saves": "own"`).
///
/// # Safety
/// As luma_pack_member_count.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_name(report: *const LumaReport) -> *const c_char {
    pack_of(report).and_then(|p| p.name.as_ref()).map_or(std::ptr::null(), |n| n.as_ptr())
}

/// # Safety
/// As luma_pack_member_count.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_saves_own(report: *const LumaReport) -> u32 {
    pack_of(report).map_or(0, |p| u32::from(p.saves_own))
}

/// The option values pack.json sets for its members: how many.
///
/// # Safety
/// As luma_pack_member_count.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_option_count(report: *const LumaReport) -> u32 {
    pack_of(report).map_or(0, |p| p.options.len() as u32)
}

/// Option value `index`: the member's id, the option's key and its value as text; 0, or -1 past the count or for a
/// null out pointer.
///
/// # Safety
/// As luma_pack_member_count; each out pointer is null or writable.
#[no_mangle]
pub unsafe extern "C" fn luma_pack_option_at(
    report: *const LumaReport,
    index: u32,
    member: *mut *const c_char,
    key: *mut *const c_char,
    value: *mut *const c_char,
) -> i32 {
    let Some(p) = pack_of(report) else { return -1 };
    let Some(o) = p.options.get(index as usize) else { return -1 };
    let (Some(m), Some(k), Some(v)) = (member.as_mut(), key.as_mut(), value.as_mut()) else { return -1 };
    *m = o[0].as_ptr();
    *k = o[1].as_ptr();
    *v = o[2].as_ptr();
    0
}

/// The check's outcome as the C side gets it: a fault of the check's own (a panic) refuses the mod (L807, state -2),
/// never taken unchecked (M-144, M-150).
fn answer(outcome: std::thread::Result<Result<LumaReport, String>>, path: &std::path::Path) -> *mut LumaReport {
    match outcome {
        Ok(Ok(r)) => Box::into_raw(Box::new(r)),
        Ok(Err(why)) => invalid(&why),
        Err(payload) => {
            let detail = format!("the validator failed (a bug): {}", panic_text(payload.as_ref()));
            Box::into_raw(Box::new(failed(path, luma_validate::NotCheckedWhy::Failed, &detail)))
        }
    }
}

/// A panic's message, for the log: the store's functions are C and cannot unwind into Rust, so a panic caught at
/// this boundary is the Rust side's own bug (3.1 V-2).
pub(crate) fn panic_text(payload: &(dyn std::any::Any + Send)) -> String {
    if let Some(text) = payload.downcast_ref::<&str>() {
        (*text).to_string()
    } else if let Some(text) = payload.downcast_ref::<String>() {
        text.clone()
    } else {
        "no message".to_string()
    }
}

#[cfg(test)]
mod panic_tests {
    /// A fault of the check's own refuses the mod (M-144, M-150): state -2, one L807 Error naming the mod's file,
    /// nothing kept, the panic's text for the log; in every language the reason is said, never the panic's words.
    #[test]
    fn a_panic_refuses_the_mod() {
        let outcome = std::panic::catch_unwind(|| -> Result<super::LumaReport, String> { panic!("index 7 past 3") });
        let r = super::answer(outcome, std::path::Path::new("mods/ab.cd"));
        unsafe {
            assert_eq!(super::luma_report_state(r), -2);
            assert_eq!((super::luma_report_count(r), super::luma_report_errors(r)), (1, 1));
            let mut size = 7u64;
            assert!(super::luma_report_kept(r, &mut size).is_null() || size == 0);
            let why = std::ffi::CStr::from_ptr(super::luma_report_invalid(r)).to_string_lossy().into_owned();
            assert!(why.contains("index 7 past 3"), "{why}");
            for language in ["UsEnglish", "EuGerman", "JpJapanese"] {
                let name = std::ffi::CString::new(language).unwrap();
                let f = &*super::luma_report_at(r, 0, name.as_ptr());
                assert_eq!((f.code, f.level), (807, 0));
                let text = std::ffi::CStr::from_ptr(f.text).to_string_lossy().into_owned();
                assert!(text.starts_with("ab.cd") && !text.contains("index 7") && !text.contains('{'), "{language}: {text}");
            }
            super::luma_report_free(r);
        }
    }

    #[test]
    fn a_panic_names_its_message() {
        let a = std::panic::catch_unwind(|| panic!("index 7 past 3")).unwrap_err();
        assert_eq!(super::panic_text(a.as_ref()), "index 7 past 3");
        let n = 7;
        let b = std::panic::catch_unwind(|| panic!("index {n} past 3")).unwrap_err();
        assert_eq!(super::panic_text(b.as_ref()), "index 7 past 3");
        let c = std::panic::catch_unwind(|| std::panic::panic_any(5u8)).unwrap_err();
        assert_eq!(super::panic_text(c.as_ref()), "no message");
    }
}

/// Why the input was not valid (luma_report_state -1) or the check could not finish (-2), in English for the
/// developer's log; null otherwise.
///
/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_invalid(report: *const LumaReport) -> *const c_char {
    report.as_ref().and_then(|r| r.invalid.as_ref()).map_or(std::ptr::null(), |c| c.as_ptr())
}

/// 0: every rule ran; 1: a start's check (the whole-file rules from the kept report); 2: a kept report read by
/// luma_report_read_kept (no rule ran); -1: the input was not valid (luma_report_invalid says why); -2: the check
/// could not finish: its one finding, an L807 Error, refuses the mod (luma_report_invalid says why, in English).
///
/// # Safety
/// `report` is null or from luma_validate or luma_report_read_kept, not yet freed.
#[no_mangle]
pub unsafe extern "C" fn luma_report_state(report: *const LumaReport) -> i32 {
    let Some(r) = report.as_ref() else { return -1 };
    if r.failed {
        return -2;
    }
    match r.report.as_ref() {
        Some(rep) if rep.full => 0,
        Some(_) => 1,
        None if r.from_kept => 2,
        None => -1,
    }
}

/// How many findings; luma_report_errors counts those that refuse the mod or leave it off.
///
/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_count(report: *const LumaReport) -> u32 {
    report.as_ref().and_then(|r| r.report.as_ref()).map_or(0, |r| r.findings.len() as u32)
}

/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_errors(report: *const LumaReport) -> u32 {
    report.as_ref().and_then(|r| r.report.as_ref()).map_or(0, |r| r.errors() as u32)
}

/// Finding `index` with its text in `language` (a name of the game's: "UsEnglish", "EuGerman"...; null or unknown is
/// UsEnglish). Null past the last. Valid until the next luma_report_at on this report, or its free.
///
/// # Safety
/// As luma_report_state; `language` is null or NUL-terminated.
#[no_mangle]
pub unsafe extern "C" fn luma_report_at(report: *const LumaReport, index: u32, language: *const c_char) -> *const LumaFinding {
    let Some(r) = report.as_ref() else { return std::ptr::null() };
    let Some(rep) = r.report.as_ref() else { return std::ptr::null() };
    let Some(f) = rep.findings.get(index as usize) else { return std::ptr::null() };
    let language = text(language).unwrap_or_default();
    let s = &r.strings[index as usize];
    let ptr = |x: &Option<CString>| x.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
    let body = c(&message(f, &language));
    let finding = LumaFinding {
        code: f.code as u32,
        level: if f.level == Level::Error { 0 } else { 1 },
        mod_id: ptr(&s[0]),
        file: ptr(&s[1]),
        line: f.line.unwrap_or(0),
        column: f.column.unwrap_or(0),
        pointer: ptr(&s[2]),
        text: body.as_ptr(),
    };
    let mut shown = r.shown.borrow_mut();
    *shown = Some((body, finding));
    shown.as_ref().map_or(std::ptr::null(), |(_, f)| f as *const LumaFinding)
}

/// How many rules could not be checked for want of an input; each with luma_report_not_checked_at.
///
/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_not_checked_count(report: *const LumaReport) -> u32 {
    report.as_ref().and_then(|r| r.report.as_ref()).map_or(0, |r| r.not_checked.len() as u32)
}

/// The rule's code in `*code` and what was missing as text in `language`. Null past the last. Valid until the next
/// call of this function on this report, or its free.
///
/// # Safety
/// As luma_report_at; `code` is null or writable.
#[no_mangle]
pub unsafe extern "C" fn luma_report_not_checked_at(report: *const LumaReport, index: u32, language: *const c_char, code: *mut u32) -> *const c_char {
    let Some(r) = report.as_ref() else { return std::ptr::null() };
    let Some(n) = r.report.as_ref().and_then(|rep| rep.not_checked.get(index as usize)) else { return std::ptr::null() };
    if let Some(code) = code.as_mut() {
        *code = n.code as u32;
    }
    let mut shown = r.shown_not_checked.borrow_mut();
    *shown = Some(c(&phrase(n.because, &text(language).unwrap_or_default())));
    shown.as_ref().map_or(std::ptr::null(), |s| s.as_ptr())
}

/// The bytes the game keeps beside the mod and gives back as `kept` (its own check at each start) and in the other
/// mods' `installed`. Valid until luma_report_free.
///
/// # Safety
/// As luma_report_state; `size` is null or writable.
#[no_mangle]
pub unsafe extern "C" fn luma_report_kept(report: *const LumaReport, size: *mut u64) -> *const u8 {
    let r = report.as_ref().filter(|r| r.report.is_some());
    if let Some(size) = size.as_mut() {
        *size = r.map_or(0, |r| r.kept.len() as u64);
    }
    r.map_or(std::ptr::null(), |r| r.kept.as_ptr())
}

/// The mod's id and version from its luma.json; null when it does not give them well formed.
///
/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_id(report: *const LumaReport) -> *const c_char {
    report.as_ref().and_then(|r| r.id.as_ref()).map_or(std::ptr::null(), |c| c.as_ptr())
}

/// The name of the service number `index` that the entry library for `platform` imports without LUMA_OPTIONAL
/// (kind 5), in import order, each once; null past the last, or for a platform the mod has no code for. The same from
/// a start's check that took the kept report (consent.md 1.3: the host maps each to its permission by name).
///
/// # Safety
/// As luma_report_state; `platform` is null or a NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn luma_report_required_service(report: *const LumaReport, platform: *const c_char, index: u32) -> *const c_char {
    let (Some(r), Some(platform)) = (report.as_ref(), text(platform)) else { return std::ptr::null() };
    r.required.iter().filter(|(p, _)| *p == platform).nth(index as usize).map_or(std::ptr::null(), |(_, name)| name.as_ptr())
}

/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_version(report: *const LumaReport) -> *const c_char {
    report.as_ref().and_then(|r| r.version.as_ref()).map_or(std::ptr::null(), |c| c.as_ptr())
}

/// How far the mod reaches (CONTRACT-M1-M2 4): 0 assets only, 1 data and stages, 2 code that imports services and
/// other mods' functions only, 3 code that imports the game's own. -1 with no report (an input that was not valid, a
/// failed check, a kept report read alone).
///
/// # Safety
/// As luma_report_state.
#[no_mangle]
pub unsafe extern "C" fn luma_report_tier(report: *const LumaReport) -> i32 {
    match report.as_ref() {
        Some(r) if !r.failed => r.report.as_ref().map_or(-1, |rep| rep.tier.number() as i32),
        _ => -1,
    }
}

/// # Safety
/// `report` is null or from luma_validate, given back once.
#[no_mangle]
pub unsafe extern "C" fn luma_report_free(report: *mut LumaReport) {
    if !report.is_null() {
        drop(Box::from_raw(report));
    }
}
