//! `switch_assets` as C calls it for the game's Import folder (`include/nebula_switch.h`).

use crate::switch_assets::{data_folder, Dump};
use std::ffi::{c_char, c_void, CStr};
use std::fs::{self, File};
use std::io::{Read, Write};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::{Path, PathBuf};

/// Given the bytes done and all there are; zero stops the conversion.
pub type NebulaSwitchProgress = unsafe extern "C" fn(context: *mut c_void, done: u64, total: u64) -> i32;

#[repr(C)]
#[derive(Default)]
pub struct NebulaSwitchReport {
    /// `size_of::<NebulaSwitchReport>()`.
    pub size: u32,
    /// Cutscenes in the dump, and those written.
    pub movies: u32,
    pub movies_written: u32,
    pub reserved: u32,
    pub pictures: u64,
    pub matched: u64,
    pub damaged: u64,
    pub files: u64,
    pub bytes: u64,
}

unsafe fn path_of(text: *const c_char) -> Option<PathBuf> {
    if text.is_null() {
        return None;
    }
    CStr::from_ptr(text).to_str().ok().filter(|t| !t.is_empty()).map(PathBuf::from)
}

unsafe fn say(words: &str, out: *mut c_char, size: u32) {
    if out.is_null() || size == 0 {
        return;
    }
    let mut end = words.len().min(size as usize - 1);
    while !words.is_char_boundary(end) {
        end -= 1;
    }
    std::ptr::copy_nonoverlapping(words.as_ptr(), out.cast::<u8>(), end);
    *out.add(end) = 0;
}

/// Whether `path` is, holds or is inside an extracted copy of the Switch version. Reads folder names only.
///
/// # Safety
/// `path` is null or a NUL-terminated string.
#[no_mangle]
pub unsafe extern "C" fn nebula_switch_find(path: *const c_char) -> i32 {
    let Some(path) = path_of(path) else { return 0 };
    catch_unwind(|| i32::from(data_folder(&path).is_some())).unwrap_or(0)
}

fn copy(from: &Path, to: &Path, moved: &mut dyn FnMut(u64) -> bool) -> anyhow::Result<u64> {
    let (mut input, mut output) = (File::open(from)?, File::create(to)?);
    let mut block = vec![0u8; 1 << 20];
    let mut all = 0;
    loop {
        let got = input.read(&mut block)?;
        if got == 0 {
            return Ok(all);
        }
        output.write_all(&block[..got])?;
        all += got as u64;
        if !moved(all) {
            anyhow::bail!("CANCELLED");
        }
    }
}

fn convert(path: &Path, folder: &Path, with_movies: bool, room: u64, report: &mut NebulaSwitchReport, progress: &mut dyn FnMut(u64, u64) -> bool) -> anyhow::Result<()> {
    let dump = Dump::open(path)?;
    let textures = dump.texture_bytes();
    let movies_bytes = if with_movies { dump.movie_bytes() } else { 0 };
    let ost_bytes = dump.ost_bytes();
    let lang_bytes = dump.extra_language_bytes();
    let msg_bytes = dump.switch_message_bytes();
    let layout_bytes = dump.switch_layout_bytes();
    let total = textures + movies_bytes + ost_bytes + lang_bytes + msg_bytes + layout_bytes;
    if total > room {
        anyhow::bail!("NO ROOM");
    }
    let made = dump.textures(&folder.join("textures"), &mut |done| progress(done, total))?;
    (report.pictures, report.matched, report.damaged) = (made.pictures, made.matched, made.damaged);
    (report.files, report.bytes) = (made.files, made.bytes);
    report.movies = dump.movies.len() as u32;
    let mut before = textures;
    if with_movies && !dump.movies.is_empty() {
        let movies = folder.join("movies");
        fs::create_dir_all(&movies)?;
        for movie in &dump.movies {
            let Some(name) = movie.file_name() else { continue };
            let size = copy(movie, &movies.join(name), &mut |done| progress(before + done, total))?;
            before += size;
            report.movies_written += 1;
            report.files += 1;
            report.bytes += size;
        }
    }
    if !dump.ost_tracks.is_empty() {
        let ost = folder.join("ost");
        fs::create_dir_all(&ost)?;
        for track in &dump.ost_tracks {
            let Some(name) = track.file_name() else { continue };
            let size = copy(track, &ost.join(name), &mut |done| progress(before + done, total))?;
            before += size;
            report.files += 1;
            report.bytes += size;
        }
    }
    if !dump.extra_language_files.is_empty() {
        let langs = folder.join("languages");
        for (rel, src) in &dump.extra_language_files {
            let dst = langs.join(rel);
            if let Some(parent) = dst.parent() {
                fs::create_dir_all(parent)?;
            }
            let size = copy(src, &dst, &mut |done| progress(before + done, total))?;
            before += size;
            report.files += 1;
            report.bytes += size;
        }
    }
    if !dump.switch_message_files.is_empty() {
        let messages = folder.join("switch_messages");
        for (rel, src) in &dump.switch_message_files {
            let dst = messages.join(rel);
            if let Some(parent) = dst.parent() {
                fs::create_dir_all(parent)?;
            }
            let size = copy(src, &dst, &mut |done| progress(before + done, total))?;
            before += size;
            report.files += 1;
            report.bytes += size;
        }
    }
    if !dump.switch_layouts.is_empty() {
        let layouts = folder.join("switch_layouts");
        fs::create_dir_all(&layouts)?;
        for layout in &dump.switch_layouts {
            let Some(name) = layout.file_name() else { continue };
            let size = copy(layout, &layouts.join(name), &mut |done| progress(before + done, total))?;
            before += size;
            report.files += 1;
            report.bytes += size;
        }
    }
    Ok(())
}

/// Writes the dump at `path` into `folder` as a mod's `textures/` and, asked for, `movies/`. Returns 1, or 0 with why in
/// `why`: "CANCELLED", "NO ROOM" (it needs more than `room` bytes), or words.
///
/// # Safety
/// The strings are NUL-terminated, `report` (its `size` set) and `why` (`why_size` bytes) are null or writable, and
/// `progress` is null or callable with `context` during the call.
#[no_mangle]
pub unsafe extern "C" fn nebula_switch_convert(
    path: *const c_char,
    folder: *const c_char,
    with_movies: i32,
    room: u64,
    progress: Option<NebulaSwitchProgress>,
    context: *mut c_void,
    report: *mut NebulaSwitchReport,
    why: *mut c_char,
    why_size: u32,
) -> i32 {
    say("", why, why_size);
    let (Some(path), Some(folder)) = (path_of(path), path_of(folder)) else {
        say("no folder was given", why, why_size);
        return 0;
    };
    let mut made = NebulaSwitchReport { size: size_of::<NebulaSwitchReport>() as u32, ..Default::default() };
    let mut tell = |done: u64, total: u64| progress.is_none_or(|f| f(context, done, total) != 0);
    let end = catch_unwind(AssertUnwindSafe(|| convert(&path, &folder, with_movies != 0, room, &mut made, &mut tell)));
    if !report.is_null() && (*report).size == made.size {
        *report = made;
    }
    match end {
        Ok(Ok(())) => 1,
        Ok(Err(error)) => {
            say(&format!("{error:#}"), why, why_size);
            0
        }
        Err(_) => {
            say("the converter stopped", why, why_size);
            0
        }
    }
}
