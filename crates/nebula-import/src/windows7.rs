//! Windows 7 SP1 for the importer's library and program (tools/check_win7_imports.py).
//!
//! Rust's standard library imports two things Windows 7 lacks: the WaitOnAddress family
//! (api-ms-win-core-synch-l1-2-0.dll, Windows 8) for its locks, and ProcessPrng (bcryptprimitives.dll, Windows 8) for
//! its hash keys. build.rs delay-loads both libraries, so they are looked up at their first call instead of when the
//! program loads. Where Windows has them nothing here runs: the delay-load helper calls `__pfnDliFailureHook2` only when
//! a library or function is missing, and then this file hands it Windows 7's equivalents:
//!
//! - WaitOnAddress / WakeByAddressSingle / WakeByAddressAll: a table of slim reader/writer locks and condition variables
//!   (Windows Vista), keyed by the address. A waiter compares the value under its slot's lock and sleeps on the slot's
//!   condition variable, which gives the lock up in the same call; a waker takes the lock before it wakes, so a wake
//!   after the value changed is never lost. Both wakes wake the slot's every waiter: WaitOnAddress allows a waiter to
//!   return without a wake, and every caller compares again.
//! - ProcessPrng: RtlGenRandom (advapi32's SystemFunction036, Windows XP), the system's own generator.

use core::cell::UnsafeCell;
use core::ffi::c_void;

type Bool = i32;

#[repr(C)]
struct SrwLock(*mut c_void);
#[repr(C)]
struct ConditionVariable(*mut c_void);

#[link(name = "kernel32")]
extern "system" {
    fn AcquireSRWLockExclusive(lock: *mut SrwLock);
    fn ReleaseSRWLockExclusive(lock: *mut SrwLock);
    fn SleepConditionVariableSRW(variable: *mut ConditionVariable, lock: *mut SrwLock, milliseconds: u32, flags: u32) -> Bool;
    fn WakeAllConditionVariable(variable: *mut ConditionVariable);
    fn GetModuleHandleW(name: *const u16) -> *mut c_void;
}

#[link(name = "advapi32")]
extern "system" {
    #[link_name = "SystemFunction036"]
    fn RtlGenRandom(buffer: *mut c_void, length: u32) -> u8;
}

struct Slot {
    lock: UnsafeCell<SrwLock>,
    variable: UnsafeCell<ConditionVariable>,
}

// SRWLOCK_INIT and CONDITION_VARIABLE_INIT are both zero; the system synchronizes every use.
unsafe impl Sync for Slot {}

const SLOTS: usize = 64;
#[allow(clippy::declare_interior_mutable_const)]
const EMPTY: Slot = Slot {
    lock: UnsafeCell::new(SrwLock(core::ptr::null_mut())),
    variable: UnsafeCell::new(ConditionVariable(core::ptr::null_mut())),
};
static TABLE: [Slot; SLOTS] = [EMPTY; SLOTS];

fn slot(address: *const c_void) -> &'static Slot {
    let at = address as usize;
    &TABLE[((at >> 3) ^ (at >> 9)) % SLOTS]
}

/// Whether the `size` bytes at `address` still equal those at `compare` (WaitOnAddress takes 1, 2, 4 or 8).
unsafe fn unchanged(address: *const c_void, compare: *const c_void, size: usize) -> bool {
    match size {
        1 => core::ptr::read_volatile(address as *const u8) == core::ptr::read_unaligned(compare as *const u8),
        2 => core::ptr::read_volatile(address as *const u16) == core::ptr::read_unaligned(compare as *const u16),
        4 => core::ptr::read_volatile(address as *const u32) == core::ptr::read_unaligned(compare as *const u32),
        8 => core::ptr::read_volatile(address as *const u64) == core::ptr::read_unaligned(compare as *const u64),
        _ => false,
    }
}

/// WaitOnAddress on Windows 7: TRUE when woken or the value differs, FALSE with ERROR_TIMEOUT when the time ran out.
///
/// # Safety
/// As WaitOnAddress: `address` and `compare` point to `size` readable bytes (1, 2, 4 or 8), `address` aligned to them.
pub unsafe extern "system" fn wait_on_address(
    address: *const c_void,
    compare: *const c_void,
    size: usize,
    milliseconds: u32,
) -> Bool {
    let slot = slot(address);
    AcquireSRWLockExclusive(slot.lock.get());
    let woken = if unchanged(address, compare, size) {
        SleepConditionVariableSRW(slot.variable.get(), slot.lock.get(), milliseconds, 0)
    } else {
        1
    };
    ReleaseSRWLockExclusive(slot.lock.get());
    woken
}

/// WakeByAddressAll on Windows 7.
///
/// # Safety
/// None beyond WakeByAddressAll's: `address` is only hashed to a slot, never read.
pub unsafe extern "system" fn wake_by_address_all(address: *const c_void) {
    let slot = slot(address);
    AcquireSRWLockExclusive(slot.lock.get());
    WakeAllConditionVariable(slot.variable.get());
    ReleaseSRWLockExclusive(slot.lock.get());
}

/// WakeByAddressSingle on Windows 7: every waiter on the slot (see the file's comment).
///
/// # Safety
/// As wake_by_address_all.
pub unsafe extern "system" fn wake_by_address_single(address: *const c_void) {
    wake_by_address_all(address);
}

/// ProcessPrng on Windows 7. ProcessPrng always succeeds; a generator that fails ends the process rather than hand back
/// bytes that are not random.
///
/// # Safety
/// As ProcessPrng: `data` points to `length` writable bytes.
pub unsafe extern "system" fn process_prng(data: *mut u8, length: usize) -> Bool {
    let mut done = 0usize;
    while done < length {
        let part = (length - done).min(u32::MAX as usize);
        if RtlGenRandom(data.add(done).cast(), part as u32) == 0 {
            std::process::abort();
        }
        done += part;
    }
    1
}

/// delayimp.h's DelayLoadProc: a function asked for by name or by ordinal.
#[repr(C)]
pub struct DelayLoadProc {
    pub by_name: Bool,
    pub name: *const u8,
}

/// delayimp.h's DelayLoadInfo.
#[repr(C)]
pub struct DelayLoadInfo {
    pub size: u32,
    pub descriptor: *const c_void,
    pub function_slot: *mut *const c_void,
    pub library: *const u8,
    pub function: DelayLoadProc,
    pub module: *mut c_void,
    pub found: *const c_void,
    pub last_error: u32,
}

/// delayimp.h's dliFailLoadLib and dliFailGetProc.
pub const FAILED_LIBRARY: u32 = 3;
pub const FAILED_FUNCTION: u32 = 4;

const SYNCH: &[u8] = b"api-ms-win-core-synch-l1-2-0.dll";
const PRNG: &[u8] = b"bcryptprimitives.dll";

unsafe fn c_text<'a>(text: *const u8) -> &'a [u8] {
    if text.is_null() {
        return &[];
    }
    core::ffi::CStr::from_ptr(text.cast()).to_bytes()
}

/// The Windows 7 function standing in for `function` of `library`, if this file has one.
pub fn stand_in(library: &[u8], function: &[u8]) -> Option<*const c_void> {
    if library.eq_ignore_ascii_case(SYNCH) {
        match function {
            b"WaitOnAddress" => Some(wait_on_address as *const c_void),
            b"WakeByAddressSingle" => Some(wake_by_address_single as *const c_void),
            b"WakeByAddressAll" => Some(wake_by_address_all as *const c_void),
            _ => None,
        }
    } else if library.eq_ignore_ascii_case(PRNG) && function == b"ProcessPrng" {
        Some(process_prng as *const c_void)
    } else {
        None
    }
}

/// The delay-load helper's failure hook. A missing library of the two is answered with kernel32 (loaded in every
/// process), so the helper goes on to look each function up there and, not finding it, asks again for the function;
/// that is answered with its stand-in. Anything else stays a failure (null: the helper raises its exception, as with no
/// hook).
///
/// # Safety
/// As a delayimp.h failure hook: `info` is null or points to the helper's DelayLoadInfo, whose library name, and
/// function name when asked by name, are NUL-ended.
pub unsafe extern "system" fn delay_load_failed(notice: u32, info: *mut DelayLoadInfo) -> *const c_void {
    if info.is_null() {
        return core::ptr::null();
    }
    let info = &*info;
    let library = c_text(info.library);
    match notice {
        FAILED_LIBRARY if library.eq_ignore_ascii_case(SYNCH) || library.eq_ignore_ascii_case(PRNG) => {
            const KERNEL32: [u16; 13] = [
                b'k' as u16, b'e' as u16, b'r' as u16, b'n' as u16, b'e' as u16, b'l' as u16, b'3' as u16, b'2' as u16,
                b'.' as u16, b'd' as u16, b'l' as u16, b'l' as u16, 0,
            ];
            GetModuleHandleW(KERNEL32.as_ptr()) as *const c_void
        }
        FAILED_FUNCTION if info.function.by_name != 0 => {
            stand_in(library, c_text(info.function.name)).unwrap_or(core::ptr::null())
        }
        _ => core::ptr::null(),
    }
}

/// The hook delayimp.lib's helper reads (delayimp.h); its own default is none.
#[no_mangle]
#[used]
#[allow(non_upper_case_globals)]
pub static __pfnDliFailureHook2: unsafe extern "system" fn(u32, *mut DelayLoadInfo) -> *const c_void = delay_load_failed;

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU32, Ordering};
    use std::sync::Arc;

    #[test]
    fn wait_returns_at_once_when_the_value_differs() {
        let value = 7u32;
        let other = 8u32;
        let woken = unsafe { wait_on_address((&value as *const u32).cast(), (&other as *const u32).cast(), 4, u32::MAX) };
        assert_eq!(woken, 1);
    }

    #[test]
    fn wait_times_out_when_nobody_wakes() {
        // Another test's wake on the same slot may end a wait early, as WaitOnAddress allows: wait again then.
        let value = 7u64;
        let timed_out = (0..1000).any(|_| unsafe {
            wait_on_address((&value as *const u64).cast(), (&value as *const u64).cast(), 8, 20) == 0
        });
        assert!(timed_out);
    }

    #[test]
    fn a_change_and_a_wake_end_the_wait() {
        // The first rounds store and wake once the waiter has had time to fall asleep (a wake that wakes nobody fails
        // them); the rest race the store against the waiter's compare (a wake between its compare and its sleep would be
        // lost and the round would fail).
        for round in 0..220 {
            let flag = Arc::new(AtomicU32::new(0));
            let ready = Arc::new(AtomicU32::new(0));
            let woke_at = Arc::new(std::sync::OnceLock::<std::time::Instant>::new());
            let waiter = {
                let flag = flag.clone();
                let ready = ready.clone();
                let woke_at = woke_at.clone();
                std::thread::spawn(move || {
                    let zero = 0u32;
                    ready.store(1, Ordering::Release);
                    while flag.load(Ordering::Acquire) == 0 {
                        // A lost wake runs the five seconds out after the waker is long done. On a full processor the
                        // waker itself may come that late: then nothing was lost, and the wait goes on.
                        let woken = unsafe { wait_on_address(flag.as_ptr().cast(), (&zero as *const u32).cast(), 4, 5_000) };
                        let done_for = woke_at.get().map_or(std::time::Duration::ZERO, |at| at.elapsed());
                        assert!(woken == 1 || done_for < std::time::Duration::from_secs(4), "the wake was lost");
                    }
                })
            };
            if round < 20 {
                while ready.load(Ordering::Acquire) == 0 {
                    std::thread::yield_now();
                }
                std::thread::sleep(std::time::Duration::from_millis(3));
            }
            flag.store(1, Ordering::Release);
            unsafe { wake_by_address_single(flag.as_ptr().cast()) };
            woke_at.set(std::time::Instant::now()).unwrap();
            waiter.join().unwrap();
        }
    }

    #[test]
    fn the_generator_fills_the_buffer() {
        let mut bytes = [0u8; 4096];
        assert_eq!(unsafe { process_prng(bytes.as_mut_ptr(), bytes.len()) }, 1);
        assert!(bytes.iter().filter(|&&b| b != 0).count() > 3000);
    }

    #[test]
    fn the_hook_answers_only_its_own_functions() {
        let ask = |notice: u32, library: &[u8], function: &[u8]| {
            let info = DelayLoadInfo {
                size: core::mem::size_of::<DelayLoadInfo>() as u32,
                descriptor: core::ptr::null(),
                function_slot: core::ptr::null_mut(),
                library: library.as_ptr(),
                function: DelayLoadProc { by_name: 1, name: function.as_ptr() },
                module: core::ptr::null_mut(),
                found: core::ptr::null(),
                last_error: 0,
            };
            let hook = __pfnDliFailureHook2;
            unsafe { hook(notice, &info as *const DelayLoadInfo as *mut DelayLoadInfo) }
        };
        assert!(!ask(FAILED_LIBRARY, b"API-MS-WIN-CORE-SYNCH-L1-2-0.dll\0", b"\0").is_null());
        assert!(!ask(FAILED_LIBRARY, b"bcryptprimitives.dll\0", b"\0").is_null());
        assert!(ask(FAILED_LIBRARY, b"mfplat.dll\0", b"\0").is_null());
        assert_eq!(ask(FAILED_FUNCTION, b"api-ms-win-core-synch-l1-2-0.dll\0", b"WaitOnAddress\0"), wait_on_address as *const c_void);
        assert_eq!(ask(FAILED_FUNCTION, b"bcryptprimitives.dll\0", b"ProcessPrng\0"), process_prng as *const c_void);
        assert!(ask(FAILED_FUNCTION, b"bcryptprimitives.dll\0", b"BCryptGenRandom\0").is_null());
        assert!(ask(FAILED_FUNCTION, b"kernel32.dll\0", b"WaitOnAddress\0").is_null());
    }
}
