//! Android's interface (dev.nebula.galaxy.Importer). The disc image arrives as file descriptors from the system's
//! file picker, so the app needs no storage permission.

#![allow(non_snake_case)]

use crate::c_api::{guard, identity_json, path_of, STOPPED};
use crate::{identify_disc, DiscSource, Partition};
use anyhow::{bail, Result};
use jni_sys::{jboolean, jclass, jint, jintArray, jlong, jobject, jobjectArray, jsize, jstring, jvalue, JNIEnv, JNI_FALSE};
use std::fs::File;
use std::path::PathBuf;

/// The game's process on Android: a plan of mods' files into their store (cook/overlay.rs). 0 when it is made; what
/// was left out or went wrong goes to the log.
#[no_mangle]
pub unsafe extern "C" fn nebula_cook_overlay(plan: *const std::ffi::c_char, output: *const std::ffi::c_char) -> i32 {
    let (Some(plan), Some(output)) = (path_of(plan), path_of(output)) else { return 1 };
    eprintln!("{}", crate::cook::workers::said());
    guard(
        || 1,
        || match crate::cook::overlay::cook_plan(&plan, &output) {
            Ok((_, failed)) => {
                for (path, reason) in &failed {
                    eprintln!("mods: left out {path}: {reason}");
                }
                0
            }
            Err(error) => {
                eprintln!("mods: {error:#}");
                1
            }
        },
    )
}

/// What a picked image is called where its name was not given.
const PICKED: &str = "the disc image";

/// The image of the picker's descriptors, each with its document's name. They are duplicated: Java closes its own.
fn disc_from_fds(picked: &[(jint, String)]) -> Result<DiscSource> {
    let files = picked.iter().map(|(fd, name)| Ok((name.clone(), file_of(*fd, name)?))).collect::<Result<_>>()?;
    DiscSource::of_files(files)
}

#[cfg(unix)]
fn file_of(fd: jint, name: &str) -> Result<File> {
    use anyhow::Context;
    use std::os::fd::BorrowedFd;
    if fd < 0 {
        bail!("{name} could not be opened");
    }
    // SAFETY: Java keeps the descriptor open for the call this runs in.
    let own = unsafe { BorrowedFd::borrow_raw(fd) }.try_clone_to_owned();
    Ok(File::from(own.with_context(|| format!("{name} could not be opened"))?))
}

#[cfg(not(unix))]
fn file_of(_: jint, name: &str) -> Result<File> {
    bail!("{name} could not be opened: file descriptors are an Android interface")
}

/// A Java text: UTF-16 both ways, for JNI's own UTF-8 is a changed one that writes an emoji as no other program reads it.
unsafe fn new_string(env: *mut JNIEnv, text: &str) -> jstring {
    let units: Vec<u16> = text.encode_utf16().collect();
    ((**env).v1_1.NewString)(env, units.as_ptr(), units.len() as jsize)
}

unsafe fn rust_string(env: *mut JNIEnv, text: jstring) -> Option<String> {
    if text.is_null() {
        return None;
    }
    let length = ((**env).v1_1.GetStringLength)(env, text);
    let units = ((**env).v1_1.GetStringChars)(env, text, std::ptr::null_mut());
    if units.is_null() {
        return None;
    }
    let value = String::from_utf16_lossy(std::slice::from_raw_parts(units, length as usize));
    ((**env).v1_1.ReleaseStringChars)(env, text, units);
    Some(value)
}

/// An image's picked files: `fds` and the documents' names beside them.
unsafe fn picked(env: *mut JNIEnv, fds: jintArray, names: jobjectArray) -> Result<Vec<(jint, String)>> {
    if fds.is_null() || names.is_null() {
        bail!("no file was given");
    }
    let count = ((**env).v1_1.GetArrayLength)(env, fds);
    if count != ((**env).v1_1.GetArrayLength)(env, names) {
        bail!("not every file has a name");
    }
    let mut descriptors = vec![0 as jint; count as usize];
    ((**env).v1_1.GetIntArrayRegion)(env, fds, 0, count, descriptors.as_mut_ptr());
    let mut out = Vec::with_capacity(descriptors.len());
    for (at, fd) in descriptors.into_iter().enumerate() {
        let name = ((**env).v1_1.GetObjectArrayElement)(env, names, at as jsize);
        out.push((fd, rust_string(env, name).unwrap_or_else(|| PICKED.to_owned())));
        ((**env).v1_1.DeleteLocalRef)(env, name);
    }
    Ok(out)
}

/// The store version this importer writes and the game reads (cook/store.rs VERSION): a game.pak of another needs
/// setting up again.
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_storeVersion(_: *mut JNIEnv, _: jclass) -> jint {
    crate::cook::store::VERSION as jint
}

/// The free room an import needs, in bytes (ROOM_NEEDED).
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_roomNeeded(_: *mut JNIEnv, _: jclass) -> jlong {
    crate::ROOM_NEEDED as jlong
}

/// What the image is, in InputIdentity::to_json's form; on a failure, supported false and the reason.
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_identify(env: *mut JNIEnv, _: jclass, fd: jint) -> jstring {
    new_string(env, &identity_json(|| identify_disc(&disc_from_fds(&[(fd, PICKED.to_owned())])?)))
}

/// The same of an image kept in parts: each picked file's descriptor and its document's name, in any order.
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_identifyParts(env: *mut JNIEnv, _: jclass, fds: jintArray, names: jobjectArray) -> jstring {
    new_string(env, &identity_json(|| identify_disc(&disc_from_fds(&picked(env, fds, names)?)?)))
}

/// Builds game.pak at `output`; null when it succeeded, else the reason. `progress.update(done, total)` returns false
/// to cancel.
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_build(
    env: *mut JNIEnv,
    _: jclass,
    fd: jint,
    output: jstring,
    progress: jobject,
) -> jstring {
    let failed = guard(|| Some(STOPPED.to_owned()), || build(env, || Ok(vec![(fd, PICKED.to_owned())]), output, progress));
    failed.map_or(std::ptr::null_mut(), |reason| new_string(env, &reason))
}

/// The same from an image kept in parts, as identifyParts takes them.
#[no_mangle]
pub unsafe extern "system" fn Java_dev_nebula_galaxy_Importer_buildParts(
    env: *mut JNIEnv,
    _: jclass,
    fds: jintArray,
    names: jobjectArray,
    output: jstring,
    progress: jobject,
) -> jstring {
    let failed = guard(|| Some(STOPPED.to_owned()), || build(env, || picked(env, fds, names), output, progress));
    failed.map_or(std::ptr::null_mut(), |reason| new_string(env, &reason))
}

/// The import itself: why it failed, or None.
unsafe fn build(env: *mut JNIEnv, files: impl FnOnce() -> Result<Vec<(jint, String)>>, output: jstring, progress: jobject) -> Option<String> {
    let Some(output) = rust_string(env, output) else { return Some("no destination was given".to_owned()) };
    let callback = if progress.is_null() {
        std::ptr::null_mut()
    } else {
        let class = ((**env).v1_1.GetObjectClass)(env, progress);
        let method = ((**env).v1_1.GetMethodID)(env, class, c"update".as_ptr(), c"(JJ)Z".as_ptr());
        ((**env).v1_1.DeleteLocalRef)(env, class);
        method
    };
    let mut report = |done: u64, total: u64| -> bool {
        if callback.is_null() {
            return true;
        }
        let arguments = [jvalue { j: done as jlong }, jvalue { j: total as jlong }];
        let keep: jboolean = ((**env).v1_1.CallBooleanMethodA)(env, progress, callback, arguments.as_ptr());
        if ((**env).v1_2.ExceptionCheck)(env) != JNI_FALSE {
            ((**env).v1_1.ExceptionClear)(env);
            return false;
        }
        keep != JNI_FALSE
    };
    eprintln!("{}", crate::cook::workers::said());
    files()
        .and_then(|files| disc_from_fds(&files))
        .and_then(Partition::from_disc)
        .and_then(|mut partition| partition.write_cooked_pak(&PathBuf::from(output), &mut report))
        .err()
        .map(|error| format!("{error:#}"))
}
