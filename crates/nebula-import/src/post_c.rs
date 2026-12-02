//! luma_post_check: a post program's text checked as the cook checks one (cook/post_shader.rs check_text: the words a
//! screen pass may not write, `#include` and the other directives, and the loops' turns, shader_loops.rs), for a program
//! a mod's code gives while the game runs (render/mod_post.cpp, through the host's mod check), which skipped them
//! (M-162).

use crate::cook::{budget, post_shader, refuse};
use std::os::raw::c_char;

/// What the check says: Ok, or the reason in English.
fn check(text: *const u8, size: u64) -> Result<(), String> {
    if text.is_null() || size == 0 {
        return Err("the program has no text".to_string());
    }
    let size = usize::try_from(size).map_err(|_| "the program's text is too large".to_string())?;
    // SAFETY: the caller gives `size` readable bytes at `text` (luma_validate.h).
    let bytes = unsafe { std::slice::from_raw_parts(text, size) };
    let code = std::str::from_utf8(bytes).map_err(|_| "the program's text is not UTF-8".to_string())?;
    let _reading = refuse::reading();
    let _budget = budget::scope(budget::MOD_FILE);
    let result = post_shader::check_text("post", code);
    refuse::take_notes();
    result.map_err(|e| match refuse::refusal_of(&e) {
        Some(finding) => luma_validate::reason(finding, "UsEnglish"),
        None => format!("{e:#}"),
    })
}

/// 0: the text passes; 1: it is refused, with its reason (English, cut to `capacity` bytes with its NUL) in `why`.
///
/// # Safety
/// `text` is null or `size` readable bytes; `why` is null or `capacity` writable bytes.
#[no_mangle]
pub unsafe extern "C" fn luma_post_check(text: *const u8, size: u64, why: *mut c_char, capacity: u32) -> i32 {
    let outcome = std::panic::catch_unwind(|| check(text, size)).unwrap_or_else(|_| Err("the check failed on a fault of its own".to_string()));
    let Err(reason) = outcome else { return 0 };
    if !why.is_null() && capacity != 0 {
        let n = reason.len().min(capacity as usize - 1);
        std::ptr::copy_nonoverlapping(reason.as_ptr(), why.cast::<u8>(), n);
        *why.add(n) = 0;
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    fn said(text: &str) -> (i32, String) {
        let mut why = [0 as c_char; 256];
        let result = unsafe { luma_post_check(text.as_ptr(), text.len() as u64, why.as_mut_ptr(), why.len() as u32) };
        let reason = unsafe { std::ffi::CStr::from_ptr(why.as_ptr()) }.to_string_lossy().into_owned();
        (result, reason)
    }

    /// The runtime's path refuses what the cook refuses: an endless loop, an `#include`, a word of the host's.
    #[test]
    fn the_runtime_check_is_the_cooks() {
        assert_eq!(said("float4 post(PostIn i) { float s = 0; for (int k = 0; k < 8; k++) s += k; return s; }"), (0, String::new()));
        let (result, reason) = said("float4 post(PostIn i) { while (true) {} return 0; }");
        assert_eq!(result, 1);
        assert!(reason.contains("line 1") && reason.contains("loop"), "{reason}");
        let (result, reason) = said("#include \"x.hlsl\"\nfloat4 post(PostIn i) { return 0; }");
        assert_eq!(result, 1);
        assert!(reason.contains("#include"), "{reason}");
        assert_eq!(said("float4 post(PostIn i) { return 0; }\ncbuffer B { float4 x; };").0, 1);
        assert_eq!(unsafe { luma_post_check(std::ptr::null(), 0, std::ptr::null_mut(), 0) }, 1);
        // A reason cut to the room given, NUL-ended.
        let mut small = [7 as c_char; 8];
        let text = "float4 post(PostIn i) { while (true) {} return 0; }";
        assert_eq!(unsafe { luma_post_check(text.as_ptr(), text.len() as u64, small.as_mut_ptr(), 8) }, 1);
        assert_eq!(small[7], 0);
    }
}
