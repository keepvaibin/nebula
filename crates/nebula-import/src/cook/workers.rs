//! The one place that decides how many threads an import uses and how they run.
//!
//! How many: what the player says (`--workers N`, else NEBULA_IMPORT_WORKERS), else every processor but one, so the
//! computer stays usable. How they run: each thread the importer starts steps back below normal priority by itself
//! (never the process, never the caller's thread: the importer also runs inside the game and LumaLink).
//!
//! Many files are worked on at once (`run`): one thread reads them, gives them out and takes what comes back, the
//! workers do the work. When the first one ends, by its last file, the player's cancel, an error or a panic, each worker
//! finishes the file it has and starts no other, whatever is still in line (up to 256 MB of the disc is).

use anyhow::{anyhow, bail, Result};
use std::cell::Cell;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::mpsc::{channel, Receiver, RecvTimeoutError, Sender};
use std::sync::{Mutex, OnceLock};
use std::time::Duration;

/// How long a wait for a worker goes on before the import's progress is asked again.
const ASK_EVERY: Duration = Duration::from_millis(100);

/// The most workers a player can ask for.
pub const MOST: usize = 64;

/// The player's own number in the environment.
pub const VARIABLE: &str = "NEBULA_IMPORT_WORKERS";

/// `--workers`, for the whole program; 0: not said.
static OPTION: AtomicUsize = AtomicUsize::new(0);

thread_local! {
    /// This thread is one of the workers: what it starts in turn runs on it, or each worker would start as many again.
    static WORKER: Cell<bool> = const { Cell::new(false) };
}

/// A player's number: a whole number from 1 to MOST.
pub fn parse(text: &str) -> Option<usize> {
    text.trim().parse().ok().filter(|n| (1..=MOST).contains(n))
}

/// What `--workers` says, over the environment and the default.
pub fn set_option(count: usize) {
    OPTION.store(count.clamp(1, MOST), Ordering::SeqCst);
}

/// The workers of a machine whose player says nothing: every processor but one, 16 at most. A phone or tablet with
/// little memory has fewer, for each worker holds a file's cooking. Memory that cannot be read: as a desktop.
fn default_count(processors: usize, memory: Option<u64>, phone: bool) -> usize {
    const GB: u64 = 1 << 30;
    let free_one = processors.saturating_sub(1).clamp(1, 16);
    match memory {
        Some(bytes) if phone && bytes < 3 * GB => free_one.min(2),
        Some(bytes) if phone && bytes < 4 * GB => free_one.min(3),
        Some(bytes) if phone && bytes < 6 * GB => free_one.min(4),
        _ => free_one,
    }
}

/// The count, and the import log's line about it.
fn resolve(option: Option<usize>, environment: Option<&str>, default: usize) -> (usize, String) {
    let line = |count: usize, from: &str| format!("Import workers: {count} ({from})");
    match (option, environment.filter(|text| !text.trim().is_empty())) {
        (Some(n), _) => (n, line(n, "--workers")),
        (None, Some(text)) => match parse(text) {
            Some(n) => (n, line(n, VARIABLE)),
            None => (default, line(default, &format!("default; {VARIABLE} is {text:?}, not a whole number from 1 to {MOST}"))),
        },
        (None, None) => (default, line(default, "default")),
    }
}

fn resolved() -> (usize, String) {
    let option = Some(OPTION.load(Ordering::SeqCst)).filter(|&n| n != 0);
    let environment = std::env::var_os(VARIABLE).map(|text| text.to_string_lossy().into_owned());
    // Asked once, so every part of one import has the same number.
    static DEFAULT: OnceLock<usize> = OnceLock::new();
    let default = *DEFAULT.get_or_init(|| default_count(processors(), machine_memory(), cfg!(any(target_os = "android", target_os = "ios"))));
    resolve(option, environment.as_deref(), default)
}

/// How many workers an import starts.
pub(super) fn count() -> usize {
    resolved().0
}

/// The line an import's log gets: how many workers, and who said so.
pub fn said() -> String {
    resolved().1
}

/// How many threads to start from this one: none further from a worker.
fn here() -> usize {
    if WORKER.get() {
        1
    } else {
        count()
    }
}

/// The processors this program may use. Windows' count does not see an affinity set on the program, so it is asked too.
fn processors() -> usize {
    let all = std::thread::available_parallelism().map_or(1, |n| n.get());
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetProcessAffinityMask};
        let (mut ours, mut system) = (0usize, 0usize);
        // SAFETY: the process's own handle and two places for the answer.
        if unsafe { GetProcessAffinityMask(GetCurrentProcess(), &mut ours, &mut system) } != 0 && ours != 0 {
            return all.min(ours.count_ones() as usize);
        }
    }
    all
}

/// The machine's memory in bytes; None where it cannot be read.
pub fn machine_memory() -> Option<u64> {
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
        // SAFETY: a plain record of numbers, its size set as the call asks.
        let mut status: MEMORYSTATUSEX = unsafe { std::mem::zeroed() };
        status.dwLength = std::mem::size_of::<MEMORYSTATUSEX>() as u32;
        // SAFETY: the record above.
        (unsafe { GlobalMemoryStatusEx(&mut status) } != 0).then_some(status.ullTotalPhys)
    }
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        meminfo_total(&std::fs::read_to_string("/proc/meminfo").ok()?)
    }
    #[cfg(target_vendor = "apple")]
    {
        extern "C" {
            fn sysctlbyname(name: *const std::ffi::c_char, old: *mut std::ffi::c_void, old_size: *mut usize, new: *mut std::ffi::c_void, new_size: usize) -> std::ffi::c_int;
        }
        let (mut bytes, mut size) = (0u64, std::mem::size_of::<u64>());
        // SAFETY: a NUL-ended name, a place of the size said, nothing set.
        let read = unsafe { sysctlbyname(c"hw.memsize".as_ptr(), (&mut bytes as *mut u64).cast(), &mut size, std::ptr::null_mut(), 0) };
        (read == 0 && bytes != 0).then_some(bytes)
    }
    #[cfg(not(any(windows, target_os = "linux", target_os = "android", target_vendor = "apple")))]
    {
        None
    }
}

/// /proc/meminfo's "MemTotal:  16318412 kB".
#[cfg(any(target_os = "linux", target_os = "android", test))]
fn meminfo_total(text: &str) -> Option<u64> {
    let kilobytes: u64 = text.lines().find_map(|line| line.strip_prefix("MemTotal:"))?.split_whitespace().next()?.parse().ok()?;
    kilobytes.checked_mul(1024)
}

/// Marks this thread as a worker and lowers its own priority, so what the player does meanwhile comes first. A system
/// that refuses is left as it is.
fn step_back() {
    WORKER.set(true);
    #[cfg(windows)]
    {
        use windows_sys::Win32::System::Threading::{GetCurrentThread, SetThreadPriority, THREAD_PRIORITY_BELOW_NORMAL};
        // SAFETY: the calling thread's own handle.
        unsafe { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) };
    }
    // Linux and Android: the nice value is each thread's own, and 0 names the calling thread. Android's background group
    // is not asked for: it would starve the import.
    #[cfg(any(target_os = "linux", target_os = "android"))]
    {
        extern "C" {
            fn getpriority(which: std::ffi::c_int, who: u32) -> std::ffi::c_int;
            fn setpriority(which: std::ffi::c_int, who: u32, value: std::ffi::c_int) -> std::ffi::c_int;
        }
        const PRIO_PROCESS: std::ffi::c_int = 0;
        // SAFETY: two calls on the calling thread; nothing is pointed at.
        unsafe {
            if getpriority(PRIO_PROCESS, 0) < 5 {
                setpriority(PRIO_PROCESS, 0, 5);
            }
        }
    }
    // macOS and iOS: utility, not background, which would slow the disk as well.
    #[cfg(target_vendor = "apple")]
    {
        extern "C" {
            fn pthread_set_qos_class_self_np(class: u32, relative: std::ffi::c_int) -> std::ffi::c_int;
        }
        const QOS_CLASS_UTILITY: u32 = 0x11;
        // SAFETY: the calling thread's own class.
        unsafe { pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0) };
    }
}

/// The importer's one place that starts threads: `threads` of them, each a worker running what `hand` gives it, while
/// `lead` runs on the caller's thread. `hand` is dropped before `lead` starts. Returns when all have ended; a worker's
/// panic goes on in the caller.
pub(super) fn crew<W: FnOnce() + Send, R>(threads: usize, mut hand: impl FnMut() -> W, lead: impl FnOnce() -> R) -> R {
    std::thread::scope(|scope| {
        let workers: Vec<_> = (0..threads)
            .map(|_| {
                let work = hand();
                scope.spawn(move || {
                    step_back();
                    work()
                })
            })
            .collect();
        drop(hand);
        let led = lead();
        for worker in workers {
            if let Err(panic) = worker.join() {
                std::panic::resume_unwind(panic);
            }
        }
        led
    })
}

/// As many threads as `crew` needs where each takes its own work: the number for this thread, `most` at most.
pub(super) fn threads(most: usize) -> usize {
    here().min(most)
}

/// `work` with rayon's threads, which a library uses, as workers: as many, stepped back.
pub(crate) fn pool<R: Send>(work: impl FnOnce() -> R + Send) -> R {
    match rayon::ThreadPoolBuilder::new().num_threads(here()).start_handler(|_| step_back()).build() {
        Ok(pool) => pool.install(work),
        // No thread can be started at all: the work still gets its try.
        Err(_) => work(),
    }
}

/// A program the import starts (a shader compiler): below normal on Windows; elsewhere it takes its starter's priority.
pub(super) fn command(program: &std::path::Path) -> std::process::Command {
    #[allow(unused_mut)]
    let mut command = std::process::Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(windows_sys::Win32::System::Threading::BELOW_NORMAL_PRIORITY_CLASS);
    }
    command
}

/// `work` of every item, in their order, side by side. On a worker it is done on that thread.
pub(super) fn map<T: Send, R: Send>(items: impl IntoIterator<Item = T>, work: impl Fn(T) -> R + Sync) -> Vec<R> {
    let items: Vec<T> = items.into_iter().collect();
    if WORKER.get() {
        return items.into_iter().map(work).collect();
    }
    let threads = threads(items.len());
    let jobs = Mutex::new(items.into_iter().enumerate());
    let done = Mutex::new(Vec::new());
    let (jobs, done_by, work) = (&jobs, &done, &work);
    crew(
        threads,
        || {
            move || loop {
                let next = jobs.lock().unwrap_or_else(|e| e.into_inner()).next();
                let Some((at, item)) = next else { return };
                let one = work(item);
                done_by.lock().unwrap_or_else(|e| e.into_inner()).push((at, one));
            }
        },
        || (),
    );
    let mut done = done.into_inner().unwrap_or_else(|e| e.into_inner());
    done.sort_unstable_by_key(|one| one.0);
    done.into_iter().map(|one| one.1).collect()
}

/// Gives out the jobs, in the order they are done in. Dropped, it ends the work: no job still in line is started.
pub(super) struct Jobs<'a, J> {
    line: Sender<J>,
    ended: &'a AtomicBool,
}

impl<J> Jobs<'_, J> {
    pub(super) fn give(&self, job: J) -> Result<()> {
        self.line.send(job).map_err(|_| anyhow!("the cook's workers stopped"))
    }
}

impl<J> Drop for Jobs<'_, J> {
    fn drop(&mut self) {
        self.ended.store(true, Ordering::SeqCst);
    }
}

/// Runs `lead` on this thread with the jobs' line and what the workers are done with, and `work` on the workers. Returns
/// when `lead` has ended and each worker has finished the job it had.
pub(super) fn run<J: Send, D: Send>(work: impl Fn(J) -> D + Sync, lead: impl FnOnce(Jobs<J>, &Receiver<D>) -> Result<()>) -> Result<()> {
    let (job_tx, job_rx) = channel::<J>();
    let (done_tx, done_rx) = channel::<D>();
    let job_rx = Mutex::new(job_rx);
    let ended = AtomicBool::new(false);
    let (job_rx, ended, work) = (&job_rx, &ended, &work);
    crew(
        here(),
        move || {
            let done_tx = done_tx.clone();
            move || loop {
                let job = job_rx.lock().unwrap_or_else(|e| e.into_inner()).recv();
                let Ok(job) = job else { break };
                // What was in line when the work ended is still received: it is let go here.
                if ended.load(Ordering::SeqCst) || done_tx.send(work(job)).is_err() {
                    break;
                }
            }
        },
        || lead(Jobs { line: job_tx, ended }, &done_rx),
    )
}

/// The next job a worker is done with. `ask` is called every ASK_EVERY while none is, so the player's cancel is heard while
/// files are worked on. Asked only when one is done, it was heard late: that worker had already taken another file.
pub(super) fn next<D>(done: &Receiver<D>, ask: &mut dyn FnMut() -> Result<()>) -> Result<D> {
    loop {
        match done.recv_timeout(ASK_EVERY) {
            Ok(one) => return Ok(one),
            Err(RecvTimeoutError::Timeout) => ask()?,
            Err(RecvTimeoutError::Disconnected) => bail!("the cook's workers stopped"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Condvar;

    /// What the system says this thread's priority is: (below normal, as the test's own thread is).
    fn priority() -> i32 {
        #[cfg(windows)]
        {
            use windows_sys::Win32::System::Threading::{GetCurrentThread, GetThreadPriority};
            // SAFETY: the calling thread's own handle.
            unsafe { GetThreadPriority(GetCurrentThread()) }
        }
        #[cfg(any(target_os = "linux", target_os = "android"))]
        {
            extern "C" {
                fn getpriority(which: std::ffi::c_int, who: u32) -> std::ffi::c_int;
            }
            // SAFETY: a number about the calling thread.
            unsafe { getpriority(0, 0) }
        }
        #[cfg(target_vendor = "apple")]
        {
            extern "C" {
                fn qos_class_self() -> u32;
            }
            // SAFETY: a number about the calling thread.
            unsafe { qos_class_self() as i32 }
        }
    }

    /// `seen` is a worker's priority where the test's thread is at `lead`.
    fn stepped_back(seen: i32, lead: i32) -> bool {
        if cfg!(windows) {
            seen == -1 // THREAD_PRIORITY_BELOW_NORMAL
        } else if cfg!(target_vendor = "apple") {
            seen == 0x11 // QOS_CLASS_UTILITY
        } else {
            seen == lead.max(5)
        }
    }

    #[test]
    fn every_worker_runs_below_normal_and_the_leading_thread_does_not() {
        let lead = priority();
        let (seen, leads) = (Mutex::new(Vec::new()), Mutex::new(Vec::new()));
        let note = |_: usize| seen.lock().unwrap().push(priority());
        run(note, |jobs, done| {
            (0..50).try_for_each(|n| jobs.give(n))?;
            leads.lock().unwrap().push(priority());
            (0..50).try_for_each(|_| next(done, &mut || Ok(())))
        })
        .unwrap();
        map(0..50, note);
        crew(2, || || note(0), || leads.lock().unwrap().push(priority()));
        let seen = seen.into_inner().unwrap();
        assert_eq!(seen.len(), 102);
        assert!(seen.iter().all(|&p| stepped_back(p, lead)), "a worker at {seen:?}, the lead at {lead}");
        assert_eq!(leads.into_inner().unwrap(), [lead, lead], "the thread that reads and writes keeps its priority");
        assert_eq!(priority(), lead);
    }

    #[test]
    fn a_worker_starts_no_further_workers() {
        let own = || std::thread::current().id();
        let kept = map(0..8, |_| {
            let worker = own();
            assert_eq!(threads(64), 1);
            map(0..8, |_| own()).into_iter().all(|inner| inner == worker)
        });
        assert_eq!(kept, [true; 8]);
    }

    #[test]
    fn map_answers_in_the_items_order_and_passes_a_panic_on() {
        assert_eq!(map(0..500, |n: usize| n * 2), (0..500).map(|n| n * 2).collect::<Vec<_>>());
        assert!(map(0..0, |n: usize| n).is_empty());
        let panic = std::panic::catch_unwind(|| map(0..4, |n: usize| assert_ne!(n, 2, "planted")));
        assert!(panic.unwrap_err().downcast::<String>().unwrap().contains("planted"));
    }

    #[test]
    fn a_free_processor_is_left_and_a_small_phone_has_fewer_workers() {
        const GB: u64 = 1 << 30;
        for (processors, memory, phone, workers) in [
            (1, None, false, 1),
            (2, Some(8 * GB), false, 1),
            (4, Some(2 * GB), false, 3), // a desktop is not held by its memory
            (8, None, false, 7),
            (16, Some(64 * GB), false, 15),
            (32, Some(64 * GB), false, 16),
            (128, None, false, 16),
            (8, Some(2 * GB), true, 2),
            (8, Some(3 * GB), true, 3),
            (8, Some(4 * GB), true, 4),
            (8, Some(6 * GB), true, 7),
            (8, Some(12 * GB), true, 7),
            (8, None, true, 7),
            (2, Some(2 * GB), true, 1),
            (3, Some(3 * GB), true, 2),
        ] {
            assert_eq!(default_count(processors, memory, phone), workers, "{processors} processors, {memory:?} bytes, phone {phone}");
        }
    }

    #[test]
    fn the_option_wins_over_the_environment_and_a_wrong_value_never_stops_an_import() {
        let is = |option, environment, count: usize, line: &str| assert_eq!(resolve(option, environment, 7), (count, line.to_string()));
        is(None, None, 7, "Import workers: 7 (default)");
        is(None, Some(""), 7, "Import workers: 7 (default)");
        is(None, Some("3"), 3, "Import workers: 3 (NEBULA_IMPORT_WORKERS)");
        is(Some(5), Some("3"), 5, "Import workers: 5 (--workers)");
        is(Some(5), Some("many"), 5, "Import workers: 5 (--workers)");
        is(None, Some("64"), 64, "Import workers: 64 (NEBULA_IMPORT_WORKERS)");
        for wrong in ["0", "65", "-1", "2.5", "many"] {
            is(None, Some(wrong), 7, &format!("Import workers: 7 (default; NEBULA_IMPORT_WORKERS is {wrong:?}, not a whole number from 1 to 64)"));
        }
        assert_eq!((parse("1"), parse(" 64 "), parse("0"), parse("65"), parse("")), (Some(1), Some(64), None, None, None));
    }

    #[test]
    fn the_machine_says_what_memory_it_has() {
        assert!(machine_memory().expect("this system says what memory it has") > 1 << 28);
        assert_eq!(meminfo_total("MemFree: 5 kB\nMemTotal:       16318412 kB\n"), Some(16318412 * 1024));
        assert_eq!(meminfo_total("MemFree: 5 kB\n"), None);
        assert!(processors() >= 1);
    }

    /// Every worker has a job in hand and 200 more are in line when `lead` ends as `end` says: how many were started.
    fn started_when_it_ends(end: fn() -> Result<()>) -> (usize, std::thread::Result<Result<()>>) {
        let (started, open, opened) = (AtomicUsize::new(0), Mutex::new(false), Condvar::new());
        let work = |_: usize| {
            started.fetch_add(1, Ordering::SeqCst);
            drop(opened.wait_while(open.lock().unwrap(), |open| !*open).unwrap());
        };
        // Lets the jobs in hand finish, once the work has ended: declared before the jobs' line, so dropped after it.
        struct Opens<'a>(&'a Mutex<bool>, &'a Condvar);
        impl Drop for Opens<'_> {
            fn drop(&mut self) {
                *self.0.lock().unwrap() = true;
                self.1.notify_all();
            }
        }
        let ended = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            run(work, |jobs, _| {
                let _opens = Opens(&open, &opened);
                let jobs = jobs;
                (0..count() + 200).try_for_each(|n| jobs.give(n))?;
                while started.load(Ordering::SeqCst) < count() {
                    std::thread::yield_now();
                }
                end()
            })
        }));
        (started.load(Ordering::SeqCst), ended)
    }

    #[test]
    fn nothing_in_line_is_started_after_a_cancel_an_error_or_a_panic() {
        let (started, ended) = started_when_it_ends(|| bail!("the import was cancelled"));
        assert_eq!(ended.unwrap().unwrap_err().to_string(), "the import was cancelled");
        assert_eq!(started, count(), "a cancel: each worker finishes the job it has and starts no other");
        let (started, ended) = started_when_it_ends(|| std::panic::resume_unwind(Box::new("planted")));
        assert_eq!(*ended.unwrap_err().downcast::<&str>().unwrap(), "planted");
        assert_eq!(started, count(), "a panic: the same");
    }

    #[test]
    fn every_job_is_done_when_nothing_stops_it() {
        let mut got = Vec::new();
        run(|n: usize| n * 2, |jobs, done| {
            (0..500).try_for_each(|n| jobs.give(n))?;
            (0..500).try_for_each(|_| next(done, &mut || Ok(())).map(|n| got.push(n)))
        })
        .unwrap();
        got.sort_unstable();
        assert_eq!(got, (0..500).map(|n| n * 2).collect::<Vec<_>>());
    }

    #[test]
    fn a_librarys_threads_are_workers_too() {
        let lead = priority();
        let (count_there, seen) = pool(|| (rayon::current_num_threads(), rayon::broadcast(|_| (priority(), threads(64)))));
        assert_eq!(count_there, count());
        assert!(seen.iter().all(|&(p, more)| stepped_back(p, lead) && more == 1), "{seen:?}");
    }

    #[cfg(windows)]
    #[test]
    fn a_compiler_it_starts_runs_below_normal() {
        use std::os::windows::io::AsRawHandle;
        use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetPriorityClass, SetPriorityClass, BELOW_NORMAL_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS};
        // A test run that is itself below normal hands that on by itself: at the normal class only the flag does it.
        // SAFETY: the process's own handle.
        let own = unsafe { GetPriorityClass(GetCurrentProcess()) };
        // SAFETY: as above.
        unsafe { SetPriorityClass(GetCurrentProcess(), NORMAL_PRIORITY_CLASS) };
        let mut child = command(std::path::Path::new("cmd")).args(["/d", "/c", "exit"]).spawn().unwrap();
        // SAFETY: as above.
        unsafe { SetPriorityClass(GetCurrentProcess(), own) };
        // SAFETY: the child's handle, open while `child` is.
        let class = unsafe { GetPriorityClass(child.as_raw_handle()) };
        child.wait().unwrap();
        assert_eq!(class, BELOW_NORMAL_PRIORITY_CLASS);
    }

    /// What starts threads or programs, or says how many there could be. Only this file does.
    const STARTERS: [&str; 13] = [
        // How many there could be, and pools.
        "available_parallelism", "num_cpus", "rayon::", "par_iter", "Disc::new",
        // Threads and child programs, by the standard library or the system.
        ".spawn(", "Command::new", "process::Command", "process::{", "CreateThread", "CreateProcess", "pthread_create", "posix_spawn",
    ];
    /// What of `thread::` starts nothing.
    const HARMLESS: [&str; 6] = ["sleep", "current", "yield_now", "Result", "panicking", "ThreadId"];
    /// The places outside this file that may have one, each with how many and why.
    const NAMED: [(&str, &str, usize, &str); 1] = [("nebula-import/src/lib.rs", "Disc::new", 1, "a compressed image's hashes run on `pool`")];

    /// A source's lines as they are built into a program: no comments and no test modules.
    fn built(source: &str) -> Vec<(usize, &str)> {
        let mut lines = source.lines().enumerate().map(|(n, line)| (n + 1, line.trim_end()));
        let mut out = Vec::new();
        while let Some((n, line)) = lines.next() {
            if line.trim_start().starts_with("//") {
                continue;
            }
            out.push((n, line));
            if line != "#[cfg(test)]" {
                continue;
            }
            let Some((n, next)) = lines.next() else { break };
            let item = next.trim_start_matches("pub(crate) ").trim_start_matches("pub(super) ");
            if !item.starts_with("mod ") {
                out.push((n, next));
            } else if next.ends_with('{') {
                lines.by_ref().find(|(_, line)| *line == "}");
            }
        }
        out
    }

    /// Where `source` (the file `name`) would start threads or programs of its own.
    fn faults(name: &str, source: &str) -> Vec<String> {
        let (mut found, mut named) = (Vec::new(), [0usize; NAMED.len()]);
        for (n, line) in built(source) {
            let mut hits: Vec<&str> = STARTERS.iter().copied().filter(|starter| line.contains(starter)).collect();
            let starts = line.split("thread::").skip(1).any(|after| !HARMLESS.iter().any(|word| after.starts_with(word)));
            if starts || line.contains("thread as ") {
                hits.push("thread::");
            }
            for hit in hits {
                match NAMED.iter().position(|one| name.ends_with(one.0) && one.1 == hit) {
                    Some(at) if named[at] < NAMED[at].2 => named[at] += 1,
                    _ => found.push(format!("{name}:{n}: {}", line.trim())),
                }
            }
        }
        found
    }

    #[test]
    fn nothing_else_starts_threads_of_its_own() {
        fn walk(folder: &std::path::Path, out: &mut Vec<String>, files: &mut usize) {
            for entry in std::fs::read_dir(folder).unwrap() {
                let path = entry.unwrap().path();
                let name = path.to_string_lossy().replace('\\', "/");
                if path.is_dir() {
                    walk(&path, out, files);
                } else if name.ends_with(".rs") && !name.ends_with("_tests.rs") && !name.ends_with("/tests.rs") && !name.ends_with("/cook/workers.rs") {
                    *files += 1;
                    out.extend(faults(&name, &std::fs::read_to_string(&path).unwrap()));
                }
            }
        }
        let (mut found, mut files) = (Vec::new(), 0);
        let here = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
        // The importer and the checker linked into it.
        walk(&here.join("src"), &mut found, &mut files);
        walk(&here.join("../luma-validate/src"), &mut found, &mut files);
        assert!(files > 100, "{files} sources read");
        assert!(found.is_empty(), "start threads and programs through cook/workers.rs (map, run, crew, pool, command):\n{}", found.join("\n"));
    }

    #[test]
    fn the_guard_catches_a_new_pool_and_leaves_tests_alone() {
        let count = |source: &str| faults("crates/nebula-import/src/cook/new.rs", source).len();
        for planted in [
            "fn f() { std::thread::spawn(g); }",
            "use std::thread::{self, scope};",
            "    thread::scope(|s| s.spawn(g));",
            "use std::thread as t;",
            "    let n = std::thread::available_parallelism();",
            "    std::thread::Builder::new()",
            "    items.par_iter().for_each(g);",
            "    std::process::Command::new(dxc)",
            "    Disc::new_stream_with_options(a, b)",
            "use std::process::Command as Run;",
            "use std::process::{Command, Stdio};",
            "    unsafe { CreateProcessW(a, b) };",
            "    unsafe { pthread_create(a, b, c, d) };",
            "#[cfg(test)]\nmod tests {\n    fn t() {}\n}\nfn f() { std::thread::spawn(g); }",
            "#[cfg(test)]\nfn only_in_tests() {}\nfn f() { rayon::join(a, b); }",
        ] {
            assert!(count(planted) > 0, "{planted}");
        }
        for fine in [
            "    std::thread::sleep(a); // as std::thread::current() is",
            "// std::thread::spawn(g)",
            "#[cfg(test)]\nmod tests {\n    fn t() { std::thread::spawn(g); }\n}\n",
            "#[cfg(test)]\nmod disc_tests;\nfn f() {}",
        ] {
            assert_eq!(count(fine), 0, "{fine}");
        }
        assert_eq!(faults("crates/nebula-import/src/lib.rs", "Disc::new(a)\nDisc::new(b)").len(), 1, "a named place is one place");
    }
}
