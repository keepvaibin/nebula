//! The importer as C functions, for an app that links it (Apple's): what the command line's `identify`
//! and `import` do, by path. A document picker's file is read where it lies; nothing is copied.

use crate::{identify_input, json_string, Partition};
use std::ffi::{c_char, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;

/// Called with the bytes read so far and the whole; returns false to stop the import.
pub type NebulaImportProgress = unsafe extern "C" fn(done: u64, total: u64, context: *mut c_void) -> bool;

/// What every function another language calls runs in (here and in jni.rs): a panic must not leave it, for there it would
/// end the app. `stopped` is what the caller is told then.
pub(crate) fn guard<T>(stopped: impl FnOnce() -> T, run: impl FnOnce() -> T) -> T {
    catch_unwind(AssertUnwindSafe(run)).unwrap_or_else(|_| stopped())
}

/// The reason given for a panic, in an answer of `identify`'s form.
pub(crate) const NOT_READ: &str = "{\"supported\":false,\"message\":\"the file could not be read\"}";
/// The same for an import.
pub(crate) const STOPPED: &str = "the import stopped unexpectedly";

/// `identify`'s answer: the game's, or why it cannot be read.
pub(crate) fn identity_json(read: impl FnOnce() -> anyhow::Result<crate::InputIdentity>) -> String {
    guard(
        || NOT_READ.to_owned(),
        || match read() {
            Ok(identity) => identity.to_json(),
            Err(error) => format!("{{\"supported\":false,\"message\":{}}}", json_string(&format!("{error:#}"))),
        },
    )
}

fn c_string(text: &str) -> *mut c_char {
    CString::new(text.replace('\0', " ")).unwrap_or_default().into_raw()
}

/// The path a C text names: its bytes as they are where paths are bytes.
pub(crate) unsafe fn path_of(text: *const c_char) -> Option<PathBuf> {
    if text.is_null() {
        return None;
    }
    let text = CStr::from_ptr(text);
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        Some(PathBuf::from(std::ffi::OsStr::from_bytes(text.to_bytes())))
    }
    #[cfg(not(unix))]
    Some(PathBuf::from(text.to_string_lossy().into_owned()))
}

/// The store version this importer writes and the game reads (cook/store.rs VERSION): a game.pak of another needs
/// setting up again.
#[no_mangle]
pub extern "C" fn nebula_import_store_version() -> u32 {
    crate::cook::store::VERSION
}

/// The game of a disc image or an extracted folder, as the command line's `identify` prints it (JSON: format, gameId,
/// title, revision, mainDolSha1, languages, supported, message); on a failure `{"supported":false,"message":…}`.
/// The text is the caller's to give back to nebula_import_free.
///
/// # Safety
/// `input` is null or a NUL-terminated path.
#[no_mangle]
pub unsafe extern "C" fn nebula_import_identify(input: *const c_char) -> *mut c_char {
    let Some(input) = path_of(input) else {
        return c_string("{\"supported\":false,\"message\":\"no file was given\"}");
    };
    c_string(&identity_json(|| identify_input(&input)))
}

/// Builds game.pak at `output` from the disc image or extracted folder `input`. Null when it succeeded, else the
/// reason, the caller's to give back to nebula_import_free. `progress` may be null.
///
/// # Safety
/// `input` and `output` are null or NUL-terminated paths; `progress`, when given, may be called with `context` on
/// this thread until the function returns.
#[no_mangle]
pub unsafe extern "C" fn nebula_import_build(
    input: *const c_char,
    output: *const c_char,
    progress: Option<NebulaImportProgress>,
    context: *mut c_void,
) -> *mut c_char {
    let (Some(input), Some(output)) = (path_of(input), path_of(output)) else {
        return c_string("no file or no destination was given");
    };
    let mut report = |done: u64, total: u64| progress.map_or(true, |progress| progress(done, total, context));
    let build = || Partition::open(&input).and_then(|mut partition| partition.write_cooked_pak(&output, &mut report));
    match guard(|| Err(anyhow::anyhow!(STOPPED)), build) {
        Ok(_) => std::ptr::null_mut(),
        Err(error) => c_string(&format!("{error:#}")),
    }
}

/// Makes nebula-fonts.pak at `output` (cook/text_fonts.rs): the fonts of Nebula's own text in its 14 languages, from the table of texts
/// `table` (localization/NebulaText.tsv) and the folder `fonts` of the four NebulaText-*.ttf. The release build calls it. Null when it
/// succeeded, else the reason, the caller's to give back to nebula_import_free.
///
/// # Safety
/// Each argument is null or a NUL-terminated path.
#[no_mangle]
pub unsafe extern "C" fn nebula_import_text_fonts(table: *const c_char, fonts: *const c_char, output: *const c_char) -> *mut c_char {
    let (Some(table), Some(fonts), Some(output)) = (path_of(table), path_of(fonts), path_of(output)) else {
        return c_string("no table, no fonts or no destination was given");
    };
    match guard(|| Err(anyhow::anyhow!(STOPPED)), || crate::cook::font_cook::text_fonts::write_text_fonts(&table, &fonts, &output)) {
        Ok(_) => std::ptr::null_mut(),
        Err(error) => c_string(&format!("{error:#}")),
    }
}

/// Gives back a text one of these functions returned.
///
/// # Safety
/// `text` is null or a pointer from one of the functions above, given back once.
#[no_mangle]
pub unsafe extern "C" fn nebula_import_free(text: *mut c_char) {
    if !text.is_null() {
        drop(CString::from_raw(text));
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_panic_is_an_answer_and_not_the_end() {
        assert_eq!(guard(|| "stopped", || panic!("planted")), "stopped");
        assert_eq!(identity_json(|| panic!("planted")), NOT_READ);
        assert_eq!(identity_json(|| Err(anyhow::anyhow!("a \"reason\""))), "{\"supported\":false,\"message\":\"a \\\"reason\\\"\"}");
    }

    /// Each function this library gives to Java and to C, by its source: what it does runs in guard() (or identity_json(),
    /// which does), or it is one of those that only give back a number or a text.
    #[test]
    fn every_exported_function_is_guarded() {
        let plain = ["nebula_import_store_version", "nebula_import_free", "Java_dev_nebula_galaxy_Importer_storeVersion"];
        let mut seen = 0;
        for source in [include_str!("c_api.rs"), include_str!("jni.rs")] {
            for function in source.split("#[no_mangle]").skip(1) {
                let Some(name) = function.split("fn ").nth(1).and_then(|f| f.split('(').next()) else { continue };
                let body = function.split("\n}").next().unwrap();
                if plain.contains(&name) || !function.trim_start().starts_with("pub") {
                    continue;
                }
                assert!(body.contains("guard(") || body.contains("identity_json("), "{name} lets a panic out");
                seen += 1;
            }
        }
        assert_eq!(seen, 8, "the exported functions that do work");
    }

    #[cfg(unix)]
    #[test]
    fn a_path_keeps_bytes_that_are_no_text() {
        use std::os::unix::ffi::OsStrExt;
        let path = unsafe { path_of(c"/tmp/\xff\xfe \xf0\x9f\x8c\x9f.iso".as_ptr()) }.unwrap();
        assert_eq!(path.as_os_str().as_bytes(), b"/tmp/\xff\xfe \xf0\x9f\x8c\x9f.iso");
    }
}
