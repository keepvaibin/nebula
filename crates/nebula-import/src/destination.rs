//! Where an import writes: room for it first, one import at a time, and the file before it kept until the new one is whole.

use anyhow::{bail, Context, Result};
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

/// A file an import is to write, held against every other import until this goes.
pub(crate) struct Destination<'a> {
    output: &'a Path,
    temporary: PathBuf,
    _held: Held,
}

impl<'a> Destination<'a> {
    /// Takes `output` for one import of at most `bytes`: refused when another import is writing it or its drive has too
    /// little room. The file it takes the place of stays until the import ends, so its room does not count.
    pub(crate) fn claim(output: &'a Path, bytes: u64) -> Result<Self> {
        let parent = output.parent().filter(|parent| !parent.as_os_str().is_empty()).unwrap_or(Path::new("."));
        fs::create_dir_all(parent).with_context(|| format!("{} cannot be created", parent.display()))?;
        let mut name = std::ffi::OsString::from(".");
        name.push(output.file_name().context("the destination has no file name")?);
        name.push(".importing");
        let temporary = output.with_file_name(&name);
        name.push(".lock");
        let held = Held::take(&output.with_file_name(&name))?;
        let _ = fs::remove_file(&temporary); // an import that was ended half way
        enough_room(parent, free_bytes(parent), bytes)?;
        Ok(Destination { output, temporary, _held: held })
    }

    /// Runs `write` on the temporary file and puts it in the output's place when it succeeded; it is gone when not.
    pub(crate) fn write<T>(&self, write: impl FnOnce(&Path) -> Result<T>) -> Result<T> {
        let written = write(&self.temporary).and_then(|value| {
            put_in_place(&self.temporary, self.output).with_context(|| format!("{} cannot be replaced", self.output.display()))?;
            flush_folder_of(self.output);
            Ok(value)
        });
        if written.is_err() {
            let _ = fs::remove_file(&self.temporary);
        }
        written
    }
}

/// How long a file that another program has open is waited for.
const PATIENCE: Duration = Duration::from_secs(if cfg!(test) { 3 } else { 10 });

/// Moves a finished file to its place. Windows refuses that while another program has one of the two open, and a virus scanner opens a
/// file as soon as it is written: the move is tried again until `PATIENCE` is over. Every other error is said at once.
pub(crate) fn put_in_place(from: &Path, to: &Path) -> std::io::Result<()> {
    let (mut pause, mut left) = (Duration::from_millis(20), PATIENCE);
    loop {
        match fs::rename(from, to) {
            Err(error) if is_held(&error) && !left.is_zero() && !to.is_dir() => {
                let now = pause.min(left);
                std::thread::sleep(now);
                left -= now;
                pause = (pause * 2).min(Duration::from_millis(500));
            }
            done => return done,
        }
    }
}

/// Whether the system says that another has the file: access denied, sharing violation, lock violation.
fn is_held(error: &std::io::Error) -> bool {
    cfg!(windows) && matches!(error.raw_os_error(), Some(5 | 32 | 33))
}

/// Flushes the folder that `file` was put in by a rename: without it a machine that loses power can come back without the new name,
/// though the file was flushed. Windows has the rename in its journal and no such call. A drive that cannot keeps the file as it is.
pub(crate) fn flush_folder_of(file: &Path) {
    #[cfg(unix)]
    if let Ok(folder) = File::open(file.parent().filter(|p| !p.as_os_str().is_empty()).unwrap_or(Path::new("."))) {
        let _ = folder.sync_all();
    }
    #[cfg(not(unix))]
    let _ = file;
}

/// Refuses an import of `needed` bytes with `free` left; a drive that does not say has its writes say it.
fn enough_room(folder: &Path, free: Option<u64>, needed: u64) -> Result<()> {
    match free {
        Some(free) if free < needed => bail!(
            "there is too little room at {}: the game needs {} MB and {} MB are free",
            folder.display(),
            needed.div_ceil(1_000_000),
            free / 1_000_000
        ),
        _ => Ok(()),
    }
}

/// The bytes this user may still write on the drive `folder` is on.
#[cfg(windows)]
fn free_bytes(folder: &Path) -> Option<u64> {
    use std::os::windows::ffi::OsStrExt;
    #[link(name = "kernel32")]
    extern "system" {
        fn GetDiskFreeSpaceExW(folder: *const u16, available: *mut u64, total: *mut u64, free: *mut u64) -> i32;
    }
    let wide: Vec<u16> = folder.as_os_str().encode_wide().chain([0]).collect();
    let mut available = 0u64;
    // SAFETY: `wide` ends in a NUL and the call writes one u64; the others may be null.
    let answered = unsafe { GetDiskFreeSpaceExW(wide.as_ptr(), &mut available, std::ptr::null_mut(), std::ptr::null_mut()) };
    (answered != 0).then_some(available)
}

#[cfg(unix)]
fn free_bytes(folder: &Path) -> Option<u64> {
    use std::ffi::{c_char, c_int, c_ulong, CString};
    use std::os::unix::ffi::OsStrExt;
    // POSIX's struct statvfs, as glibc, musl, bionic (64 and 32 bits) and Apple's lay out its first five fields; the rest is
    // room for what follows them.
    #[cfg(target_vendor = "apple")]
    type Blocks = std::ffi::c_uint;
    #[cfg(not(target_vendor = "apple"))]
    type Blocks = c_ulong;
    #[repr(C)]
    struct StatVfs {
        block_size: c_ulong,
        fragment_size: c_ulong,
        blocks: Blocks,
        free: Blocks,
        available: Blocks,
        rest: [u64; 24],
    }
    extern "C" {
        fn statvfs(path: *const c_char, out: *mut StatVfs) -> c_int;
    }
    let path = CString::new(folder.as_os_str().as_bytes()).ok()?;
    let mut out = StatVfs { block_size: 0, fragment_size: 0, blocks: 0, free: 0, available: 0, rest: [0; 24] };
    // SAFETY: `path` ends in a NUL and `out` is larger than the system's structure.
    if unsafe { statvfs(path.as_ptr(), &mut out) } != 0 {
        return None;
    }
    #[allow(clippy::unnecessary_cast)]
    (out.available as u64).checked_mul(out.fragment_size as u64)
}

/// A lock file with this process's number, held by the system: it is let go however the process ends.
struct Held {
    #[cfg_attr(windows, allow(dead_code))]
    path: PathBuf,
    _file: File,
}

impl Held {
    fn take(path: &Path) -> Result<Self> {
        // A holder that just ended takes its file away: looked at again, a few times.
        for _ in 0..20 {
            if let Some(mut file) = Self::lock(path)? {
                file.set_len(0)?;
                write!(file, "{}", std::process::id())?;
                file.flush()?;
                return Ok(Held { path: path.to_path_buf(), _file: file });
            }
            std::thread::sleep(std::time::Duration::from_millis(10));
        }
        let mut number = String::new();
        let _ = File::open(path).and_then(|mut file| file.read_to_string(&mut number));
        let who = if number.is_empty() { "another program".to_owned() } else { format!("process {number}") };
        bail!("another import is writing here ({who}). Let it end, then try again")
    }

    /// The file, locked; None while another holds it.
    #[cfg(windows)]
    fn lock(path: &Path) -> Result<Option<File>> {
        use std::os::windows::fs::OpenOptionsExt;
        const GENERIC_READ_WRITE: u32 = 0xC000_0000;
        const DELETE: u32 = 0x0001_0000;
        const FILE_SHARE_READ_DELETE: u32 = 1 | 4;
        const FILE_FLAG_DELETE_ON_CLOSE: u32 = 0x0400_0000;
        const HELD_OR_GOING: [i32; 3] = [5, 32, 303]; // access denied, sharing violation, delete pending
        let opened = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .access_mode(GENERIC_READ_WRITE | DELETE)
            .share_mode(FILE_SHARE_READ_DELETE) // none may write it: one holder
            .custom_flags(FILE_FLAG_DELETE_ON_CLOSE)
            .open(path);
        match opened {
            Ok(file) => Ok(Some(file)),
            // A folder that refuses every file says so here too, as its own error rather than as a holder's.
            Err(error) if error.raw_os_error().is_some_and(|code| HELD_OR_GOING.contains(&code)) && path.exists() => Ok(None),
            Err(error) if error.raw_os_error() == Some(303) => Ok(None),
            Err(error) => Err(error).with_context(|| format!("{} cannot be created", path.display())),
        }
    }

    #[cfg(unix)]
    fn lock(path: &Path) -> Result<Option<File>> {
        use std::ffi::c_int;
        use std::os::fd::AsRawFd;
        use std::os::unix::fs::MetadataExt;
        extern "C" {
            fn flock(fd: c_int, operation: c_int) -> c_int;
        }
        const LOCK_EX_NB: c_int = 2 | 4;
        let file = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .truncate(false)
            .open(path)
            .with_context(|| format!("{} cannot be created", path.display()))?;
        // SAFETY: the descriptor is open for the call.
        if unsafe { flock(file.as_raw_fd(), LOCK_EX_NB) } != 0 {
            let error = std::io::Error::last_os_error();
            if error.kind() == std::io::ErrorKind::WouldBlock {
                return Ok(None);
            }
            return Err(error).with_context(|| format!("{} cannot be locked", path.display()));
        }
        // The holder before took its file away between this open and this lock: that lock holds nothing.
        let here = file.metadata()?;
        Ok(fs::metadata(path).is_ok_and(|there| there.ino() == here.ino() && there.dev() == here.dev()).then_some(file))
    }
}

#[cfg(unix)]
impl Drop for Held {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.path); // while it is still locked
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn left(folder: &Path) -> Vec<String> {
        let mut names: Vec<String> = fs::read_dir(folder).unwrap().map(|e| e.unwrap().file_name().into_string().unwrap()).collect();
        names.sort();
        names
    }

    /// C-01: the room stated is the room the importer holds the drive to, and a release fits in it.
    #[test]
    fn the_room_stated_is_the_room_asked_for() {
        // The North American disc's files (disc_tests.rs reads them) and half as many again are asked the stated room.
        assert_eq!(crate::cooked_size(3_300_000_000), crate::ROOM_NEEDED);
        assert!(crate::ROOM_NEEDED > crate::COOKED_GAME && crate::cooked_size(9_000_000_000) > 9_000_000_000);
        let here = Path::new(".");
        assert!(enough_room(here, Some(crate::ROOM_NEEDED + (1 << 20)), crate::ROOM_NEEDED).is_ok());
        assert!(enough_room(here, Some(crate::ROOM_NEEDED - (64 << 20)), crate::ROOM_NEEDED).is_err());
    }

    #[test]
    fn a_second_import_to_one_place_is_refused_until_the_first_ends() {
        let folder = tempfile::tempdir().unwrap();
        let output = folder.path().join("game.pak");
        let first = Destination::claim(&output, 1).unwrap();
        let error = Destination::claim(&output, 1).map(|_| ()).unwrap_err().to_string();
        assert!(error.contains("another import is writing here") && error.contains(&std::process::id().to_string()), "{error}");
        // Another place is nobody's.
        Destination::claim(&folder.path().join("other.pak"), 1).unwrap();
        first.write(|path| Ok(fs::write(path, b"first")?)).unwrap();
        drop(first);
        assert_eq!(left(folder.path()), ["game.pak"], "the lock goes with its import");
        // One that was ended half way leaves its files; the next import takes over.
        fs::write(folder.path().join(".game.pak.importing"), b"half").unwrap();
        fs::write(folder.path().join(".game.pak.importing.lock"), b"999999").unwrap();
        let next = Destination::claim(&output, 1).unwrap();
        next.write(|path| {
            assert!(!path.exists());
            Ok(fs::write(path, b"second")?)
        })
        .unwrap();
        drop(next);
        assert_eq!(fs::read(&output).unwrap(), b"second");
        assert_eq!(left(folder.path()), ["game.pak"]);
    }

    /// `path`, opened so that no other program can open, move or replace it.
    #[cfg(windows)]
    fn hold(path: &Path) -> File {
        use std::os::windows::fs::OpenOptionsExt;
        OpenOptions::new().read(true).share_mode(0).open(path).unwrap()
    }

    /// A virus scanner has the new file, or a backup the old one, for a moment just as the import ends.
    #[cfg(windows)]
    #[test]
    fn a_file_that_is_held_for_a_moment_is_waited_for() {
        let folder = tempfile::tempdir().unwrap();
        let output = folder.path().join("game.pak");
        fs::write(&output, b"known good").unwrap();
        let claimed = Destination::claim(&output, 1).unwrap();
        for of_the_new in [true, false] {
            let bytes = vec![u8::from(of_the_new); 100_000];
            let holder = claimed
                .write(|path| {
                    fs::write(path, &bytes)?;
                    let held = hold(if of_the_new { path } else { &output });
                    Ok(std::thread::spawn(move || {
                        std::thread::sleep(Duration::from_millis(300));
                        drop(held);
                    }))
                })
                .unwrap();
            holder.join().unwrap();
            assert!(fs::read(&output).unwrap() == bytes);
        }
    }

    #[cfg(windows)]
    #[test]
    fn a_file_that_stays_held_is_named_and_the_one_before_it_kept() {
        let folder = tempfile::tempdir().unwrap();
        let output = folder.path().join("game.pak");
        fs::write(&output, b"known good").unwrap();
        let held = hold(&output);
        let began = std::time::Instant::now();
        let claimed = Destination::claim(&output, 1).unwrap();
        let error = claimed.write(|path| Ok(fs::write(path, b"new")?)).unwrap_err();
        assert!(began.elapsed() >= PATIENCE);
        assert_eq!(error.to_string(), format!("{} cannot be replaced", output.display()));
        assert_eq!(error.root_cause().downcast_ref::<std::io::Error>().and_then(std::io::Error::raw_os_error), Some(5));
        drop((held, claimed));
        assert_eq!(fs::read(&output).unwrap(), b"known good");
        assert_eq!(left(folder.path()), ["game.pak"]);
        // What no waiting mends is said at once.
        let began = std::time::Instant::now();
        assert!(put_in_place(&folder.path().join("none"), &output).is_err());
        assert!(put_in_place(&output, folder.path()).is_err());
        assert!(began.elapsed() < PATIENCE);
    }

    /// Every finished file goes to its place through `put_in_place`: a plain rename gives up at the first refusal.
    #[test]
    fn nothing_else_moves_files() {
        fn walk(folder: &Path, files: &mut usize, found: &mut Vec<PathBuf>) {
            for entry in fs::read_dir(folder).unwrap() {
                let path = entry.unwrap().path();
                if path.is_dir() {
                    walk(&path, files, found);
                } else if path.extension().is_some_and(|e| e == "rs") && !path.ends_with("destination.rs") {
                    *files += 1;
                    let source = fs::read_to_string(&path).unwrap();
                    found.extend(["rename(", "fs::rename", "MoveFile", "ReplaceFile"].iter().any(|call| source.contains(call)).then_some(path));
                }
            }
        }
        let here = Path::new(env!("CARGO_MANIFEST_DIR"));
        let (mut files, mut found) = (0, Vec::new());
        walk(&here.join("src"), &mut files, &mut found);
        walk(&here.join("../luma-validate/src"), &mut files, &mut found);
        assert!(files > 100 && found.is_empty(), "move files by destination.rs `put_in_place`: {found:?} of {files}");
    }

    #[test]
    fn many_at_once_write_one_after_another_or_not_at_all() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        let folder = tempfile::tempdir().unwrap();
        let output = folder.path().join("game.pak");
        let inside = AtomicUsize::new(0);
        let wrote: usize = std::thread::scope(|scope| {
            let import = || {
                let mut wrote = 0;
                for _ in 0..20 {
                    let Ok(claimed) = Destination::claim(&output, 1) else { continue };
                    assert_eq!(inside.fetch_add(1, Ordering::SeqCst), 0, "two hold one place");
                    claimed.write(|path| Ok(fs::write(path, b"whole")?)).unwrap();
                    inside.fetch_sub(1, Ordering::SeqCst);
                    wrote += 1;
                }
                wrote
            };
            let threads: Vec<_> = (0..8).map(|_| scope.spawn(import)).collect();
            threads.into_iter().map(|thread| thread.join().unwrap()).sum()
        });
        assert!(wrote > 0);
        assert_eq!(left(folder.path()), ["game.pak"]);
    }

    #[test]
    fn too_little_room_is_said_before_anything_is_written() {
        let folder = tempfile::tempdir().unwrap();
        assert!(free_bytes(folder.path()).expect("this drive says what is free") > 0);
        let output = folder.path().join("game.pak");
        fs::write(&output, b"known good").unwrap();
        let error = Destination::claim(&output, u64::MAX).map(|_| ()).unwrap_err().to_string();
        assert!(error.contains("too little room"), "{error}");
        assert_eq!(fs::read(&output).unwrap(), b"known good");
        assert_eq!(left(folder.path()), ["game.pak"]);
        assert!(enough_room(folder.path(), Some(10), 10).is_ok() && enough_room(folder.path(), None, u64::MAX).is_ok());
        assert_eq!(
            enough_room(Path::new("x"), Some(2_500_000_000), 4_100_000_001).unwrap_err().to_string(),
            "there is too little room at x: the game needs 4101 MB and 2500 MB are free"
        );
    }
}
