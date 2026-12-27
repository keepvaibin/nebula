//! The cook as C calls for the game's run time (docs/modding/reference/services/assets.md): the `assets` service
//! gives one file as the disc has it and takes back what the store would hold for it, as `cook::cook_entry` makes it at
//! install. Resolved by name from nebula_import (Windows, Linux, Android) or linked weakly (Apple).
//!
//! One file at a time under the importer's cook lock (cook::COOK_LOCK, which the store's and the mods' cooks hold too),
//! so the cook's shared lists (the pipeline list, the texture names) are never met half-written; the validator and the
//! table patch calls share nothing with it. A file whose models or particles draw with a program the game was not
//! built with is refused with words: that program comes only with an install (pipeline_list::unshipped). A modern
//! source (assets 1.2) hands such programs' texts back instead, as items under "%shader/" (their headers and flags.tsv
//! with them), and the game builds them before the files are provided.

use crate::cook::{self, pipeline_list, refuse, Stats};
use std::ffi::{c_char, CStr, CString};
use std::ptr;

/// One file cooked, or the words why not.
pub struct LumaCooked {
    error: Option<CString>,
    /// In the store's order: path inside ("" the file itself), bytes (None: a folder).
    items: Vec<(CString, Option<Vec<u8>>)>,
}

impl LumaCooked {
    fn failed(words: &str) -> LumaCooked {
        LumaCooked { error: Some(cstring(words)), items: Vec::new() }
    }
}

fn cstring(text: &str) -> CString {
    CString::new(text.replace('\0', " ")).unwrap_or_default()
}

/// The words an error says: a refusal in the player's first language's words (English), else the cooker's chain.
fn words_of(error: &anyhow::Error) -> String {
    match refuse::refusal_of(error) {
        Some(finding) => std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| luma_validate::reason(finding, "UsEnglish")))
            .unwrap_or_else(|_| format!("{error:#}")),
        None => format!("{error:#}"),
    }
}

unsafe fn cook_one(name: *const c_char, bytes: *const u8, size: u64) -> LumaCooked {
    if name.is_null() {
        return LumaCooked::failed("the file has no name");
    }
    let Ok(name) = CStr::from_ptr(name).to_str() else {
        return LumaCooked::failed("the file's name is not UTF-8");
    };
    if name.is_empty() {
        return LumaCooked::failed("the file has no name");
    }
    let Ok(length) = usize::try_from(size) else {
        return LumaCooked::failed(&format!("{name}: {size} bytes is more than this machine can hold"));
    };
    if bytes.is_null() && length > 0 {
        return LumaCooked::failed(&format!("{name}: no bytes given for {size}"));
    }
    let data = if length == 0 { Vec::new() } else { std::slice::from_raw_parts(bytes, length).to_vec() };

    let _cook = cook::COOK_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut stats = Stats::default();
    let reading = refuse::reading();
    let _budget = cook::budget::scope(cook::budget::MOD_FILE);
    let _from_a_mod = refuse::mod_cook();
    let modern = cook::overlay::runtime_source(name);
    let mut texts = Default::default();
    let result = if modern {
        let noted = Noted::begin();
        let result = cook::overlay::cook_runtime(name, data, &mut stats);
        texts = noted.take();
        result
    } else {
        cook::cook_entry(name, data, &mut stats)
    };
    let added = std::mem::take(&mut stats.pipelines).into_records();
    // What the cook noted for an install's report is not this call's.
    refuse::take_facts();
    refuse::take_notes();
    drop(reading);
    let mut items = match result {
        Ok(items) => items,
        Err(error) => return LumaCooked::failed(&words_of(&error)),
    };
    if let Some((vertex, pixel)) = pipeline_list::unshipped(&added).first().filter(|_| !modern) {
        return LumaCooked::failed(&format!(
            "{name} draws with a program the game was not built with ({vertex:016x}, {pixel:016x}); it comes only with an install of the mod"
        ));
    }
    items.sort_by_key(|i| i.order);
    let mut out: Vec<(CString, Option<Vec<u8>>)> = items.into_iter().map(|i| (cstring(&i.path), i.bytes)).collect();
    out.extend(shader_items(&texts).into_iter().map(|(path, bytes)| (cstring(&path), Some(bytes))));
    LumaCooked { error: None, items: out }
}

/// The program texts one cook writes (programs::MOD_TEXTS), noted while it runs; the caller holds cook::COOK_LOCK.
struct Noted;

impl Noted {
    fn begin() -> Noted {
        *cook::programs::MOD_TEXTS.lock().unwrap_or_else(|e| e.into_inner()) = Some(Default::default());
        Noted
    }

    fn take(&self) -> std::collections::BTreeMap<String, String> {
        cook::programs::MOD_TEXTS.lock().unwrap_or_else(|e| e.into_inner()).take().unwrap_or_default()
    }
}

impl Drop for Noted {
    fn drop(&mut self) {
        *cook::programs::MOD_TEXTS.lock().unwrap_or_else(|e| e.into_inner()) = None;
    }
}

/// What the game needs to build the programs of `texts` it was not built with: each text, the headers and flags.tsv, as
/// "%shader/<file>". Nothing when it has them all.
fn shader_items(texts: &std::collections::BTreeMap<String, String>) -> Vec<(String, Vec<u8>)> {
    let missing: Vec<(&String, &String)> = texts.iter().filter(|(name, _)| !pipeline_list::shipped(name)).collect();
    if missing.is_empty() {
        return Vec::new();
    }
    let mut out = Vec::new();
    let mut flags = String::new();
    for (name, text) in missing {
        let pixel = name.starts_with('p');
        let coords = if pixel { 0 } else { cook::programs::text_coords(text) };
        flags.push_str(&format!("{}\t{}\t{coords}\n", name.trim_end_matches(".hlsl"), cook::programs::text_flags(pixel, text)));
        out.push((format!("%shader/{name}"), text.clone().into_bytes()));
    }
    out.extend(cook::programs::HEADERS.iter().map(|(name, text)| (format!("%shader/{name}"), text.as_bytes().to_vec())));
    out.push(("%shader/flags.tsv".to_string(), flags.into_bytes()));
    out
}

/// One file as the disc has it (compressed or not, an archive or one file), cooked as the store holds it. `name` is
/// its path as the mod gave it ("ObjectData/Kuribo.arc"). Never null but for want of memory.
///
/// # Safety
/// `name` is null or a NUL-ended string; `bytes` is null or `size` readable bytes. Both are read before the call
/// returns and not kept.
#[no_mangle]
pub unsafe extern "C" fn luma_cook_entry(name: *const c_char, bytes: *const u8, size: u64) -> *mut LumaCooked {
    let cooked = std::panic::catch_unwind(|| cook_one(name, bytes, size)).unwrap_or_else(|_| LumaCooked::failed("the cooker stopped on a fault of its own"));
    Box::into_raw(Box::new(cooked))
}

/// Null: it cooked. Else the cooker's words (English UTF-8, NUL-ended), valid until luma_cooked_free.
///
/// # Safety
/// `cooked` is null or from luma_cook_entry and not freed.
#[no_mangle]
pub unsafe extern "C" fn luma_cooked_error(cooked: *const LumaCooked) -> *const c_char {
    match cooked.as_ref() {
        None => ptr::null(),
        Some(c) => c.error.as_ref().map_or(ptr::null(), |e| e.as_ptr()),
    }
}

/// Its items in the store's order; 0 when it did not cook.
///
/// # Safety
/// As luma_cooked_error.
#[no_mangle]
pub unsafe extern "C" fn luma_cooked_count(cooked: *const LumaCooked) -> u32 {
    cooked.as_ref().map_or(0, |c| u32::try_from(c.items.len()).unwrap_or(u32::MAX))
}

/// Item `index`: `*path` its path inside ("" the file itself, or an empty archive), `*folder` 1 for a folder (bytes
/// null, `*size` 0), else its bytes and `*size`. Null with `*path` "" and `*size` 0 for an index past the count. Each
/// out pointer may be null. Valid until luma_cooked_free.
///
/// # Safety
/// As luma_cooked_error; each non-null out pointer is writable.
#[no_mangle]
pub unsafe extern "C" fn luma_cooked_item(cooked: *const LumaCooked, index: u32, path: *mut *const c_char, size: *mut u64, folder: *mut u32) -> *const u8 {
    static EMPTY: &CStr = c"";
    let item = cooked.as_ref().and_then(|c| c.items.get(index as usize));
    let (name, bytes) = match item {
        Some((name, bytes)) => (name.as_c_str(), bytes.as_deref()),
        None => (EMPTY, None),
    };
    if !path.is_null() {
        *path = name.as_ptr();
    }
    if !size.is_null() {
        *size = bytes.map_or(0, |b| b.len() as u64);
    }
    if !folder.is_null() {
        *folder = u32::from(item.is_some() && bytes.is_none());
    }
    bytes.map_or(ptr::null(), |b| if b.is_empty() { ptr::NonNull::<u8>::dangling().as_ptr().cast_const() } else { b.as_ptr() })
}

/// # Safety
/// `cooked` is null or from luma_cook_entry, freed once.
#[no_mangle]
pub unsafe extern "C" fn luma_cooked_free(cooked: *mut LumaCooked) {
    if !cooked.is_null() {
        drop(Box::from_raw(cooked));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe fn items(c: *const LumaCooked) -> Vec<(String, Option<usize>)> {
        (0..luma_cooked_count(c))
            .map(|i| {
                let (mut path, mut size, mut folder) = (ptr::null(), 0u64, 0u32);
                let bytes = luma_cooked_item(c, i, &mut path, &mut size, &mut folder);
                assert_eq!(bytes.is_null(), folder == 1);
                (CStr::from_ptr(path).to_string_lossy().into_owned(), (folder == 0).then_some(size as usize))
            })
            .collect()
    }

    #[test]
    fn a_file_cooks_as_the_store_holds_it_and_a_bad_one_says_why() {
        unsafe {
            // A file no reader takes is held as it is.
            let c = luma_cook_entry(c"Data/notes.bin".as_ptr(), b"abc".as_ptr(), 3);
            assert!(luma_cooked_error(c).is_null());
            assert_eq!(items(c), vec![(String::new(), Some(3))]);
            luma_cooked_free(c);

            // A compressed file whose data ends early: refused with words.
            let yaz0 = b"Yaz0\0\0\0\x10\0\0\0\0\0\0\0\0";
            let c = luma_cook_entry(c"ObjectData/Broken.arc".as_ptr(), yaz0.as_ptr(), yaz0.len() as u64);
            assert!(!luma_cooked_error(c).is_null());
            assert_eq!(luma_cooked_count(c), 0);
            luma_cooked_free(c);

            let c = luma_cook_entry(ptr::null(), ptr::null(), 0);
            assert_eq!(CStr::from_ptr(luma_cooked_error(c)).to_str().unwrap(), "the file has no name");
            let (mut path, mut size, mut folder) = (ptr::null(), 7u64, 7u32);
            assert!(luma_cooked_item(c, 0, &mut path, &mut size, &mut folder).is_null());
            assert_eq!((CStr::from_ptr(path).to_bytes(), size, folder), (&b""[..], 0, 0));
            luma_cooked_free(c);
            luma_cooked_free(ptr::null_mut());
        }
    }

    // A modern source's programs the game lacks go back as "%shader/" items; its own are not sent.
    #[test]
    fn shader_items_for_what_the_game_lacks_only() {
        let table = include_str!("../../../runtime/src/render/programs/table.tsv");
        let have = table.lines().find_map(|l| l.strip_prefix("v\t")).and_then(|l| l.split('\t').next()).unwrap();
        let mut texts = std::collections::BTreeMap::new();
        texts.insert(format!("v{have}.hlsl"), "// shipped".to_string());
        assert!(super::shader_items(&texts).is_empty());
        texts.insert("p0123456789abcdef.hlsl".to_string(), "// new".to_string());
        let out = super::shader_items(&texts);
        let names: Vec<&str> = out.iter().map(|(n, _)| n.as_str()).collect();
        assert!(names.contains(&"%shader/p0123456789abcdef.hlsl") && names.contains(&"%shader/flags.tsv"));
        assert!(!names.iter().any(|n| n.ends_with(&format!("v{have}.hlsl"))));
        let flags = &out.iter().find(|(n, _)| n == "%shader/flags.tsv").unwrap().1;
        assert!(flags.starts_with(b"p0123456789abcdef\t"));
    }
}
