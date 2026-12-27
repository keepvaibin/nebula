// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! How much memory an import holds at once: by the machine's memory, and never by the number of its processors.
//!
//! An import holds four things: what it keeps to its end (the animations' table, the finished pictures), the pictures that
//! many files carry (`pictures`, known.rs), the files that are read, worked on and in line for their turn (`files`, which
//! in_turn.rs keeps to), and what the work on a file needs beside it, which can be a hundred times the file's size
//! (`borrow`). The last three have a share each; a worker whose work needs more than is left of it waits until another gives
//! its part back.

use std::cell::Cell;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Condvar, Mutex, MutexGuard};

const MB: u64 = 1 << 20;

/// What an import keeps to its end and what its threads take whatever they work on.
const KEPT: u64 = 96 * MB;

/// A machine's memory that stands for the real one; 0: none does.
static PRETENDED: AtomicU64 = AtomicU64::new(0);

/// Has the import believe the machine has so much memory (the tests' phone).
pub fn pretend(memory: u64) {
    PRETENDED.store(memory, Ordering::SeqCst);
}

/// All an import may hold on a machine with so much memory: an eighth of it. Under 320 MB there is not enough to work
/// with, and over 1280 MB makes it no faster; a phone, whose other apps want theirs, gains a twentieth from more than
/// 512 MB. A machine that does not say what it has is taken for one of 4 GB.
fn allowed_on(memory: Option<u64>, phone: bool) -> u64 {
    (memory.unwrap_or(4096 * MB) / 8).clamp(320 * MB, if phone { 512 * MB } else { 1280 * MB })
}

pub fn allowed() -> u64 {
    let memory = match PRETENDED.load(Ordering::SeqCst) {
        0 => super::workers::machine_memory(),
        memory => Some(memory),
    };
    allowed_on(memory, cfg!(any(target_os = "android", target_os = "ios")))
}

/// The share of the pictures made last.
pub(super) fn pictures() -> u64 {
    allowed() / 8
}

fn rest() -> u64 {
    allowed() - KEPT - pictures()
}

/// The share of the files in work and in line.
pub(super) fn files() -> u64 {
    rest() * 3 / 5
}

/// The share of what the work on them needs.
fn work() -> u64 {
    rest() * 2 / 5
}

/// Memory that is lent out in parts.
struct Lender {
    lent: Mutex<u64>,
    given_back: Condvar,
}

/// A part of it, given back when it is dropped.
pub(super) struct Lent<'a> {
    of: &'a Lender,
    bytes: u64,
    /// Whether it is its thread's first, of the one lender there is outside the tests.
    first: bool,
}

static WORK: Lender = Lender::new();

thread_local! {
    /// Whether this thread has a part of the work's share.
    static HAS: Cell<bool> = const { Cell::new(false) };
}

/// Waits until the work's share has `bytes` left, or nobody has any of it: so a piece of work larger than the whole share
/// is done as well, by itself. For work that takes far more than the bytes it is done on; what little the rest takes is in
/// the file's own share (in_turn.rs). A thread that has a part gets no other: two that each wait for the other's would
/// wait for ever.
pub(super) fn borrow(bytes: u64) -> Lent<'static> {
    let first = !HAS.with(|has| has.replace(true));
    let lent = WORK.lend(if first { bytes } else { 0 }, work(), first);
    #[cfg(test)]
    if first {
        super::made_disc_tests::is_lent();
    }
    lent
}

impl Lender {
    const fn new() -> Self {
        Lender { lent: Mutex::new(0), given_back: Condvar::new() }
    }

    fn lent(&self) -> MutexGuard<'_, u64> {
        self.lent.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn lend(&self, bytes: u64, share: u64, first: bool) -> Lent<'_> {
        let mut lent = self.lent();
        while bytes != 0 && *lent != 0 && *lent + bytes > share {
            #[cfg(not(test))]
            {
                lent = self.given_back.wait(lent).unwrap_or_else(|e| e.into_inner());
            }
            // No test's work holds its part for so long: one that waits longer waits for ever, and fails.
            #[cfg(test)]
            {
                let (now, waited) = self.given_back.wait_timeout(lent, std::time::Duration::from_secs(600)).unwrap_or_else(|e| e.into_inner());
                lent = now;
                assert!(!waited.timed_out(), "{bytes} bytes are never lent: {} of {share} are out", *lent);
            }
        }
        *lent += bytes;
        Lent { of: self, bytes, first }
    }
}

impl Drop for Lent<'_> {
    fn drop(&mut self) {
        *self.of.lent() -= self.bytes;
        self.of.given_back.notify_all();
        if self.first {
            #[cfg(test)]
            super::made_disc_tests::is_given_back(self.bytes);
            HAS.with(|has| has.set(false));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A phone of 4 GB says it has some 3.7 of them, and an import there stays under half a gigabyte.
    #[test]
    fn what_is_allowed_goes_by_the_machines_memory() {
        let machines = [Some(1900), Some(3700), Some(5600), Some(8192), Some(65536), None].map(|memory| memory.map(|mb| mb * MB));
        assert_eq!(machines.map(|memory| allowed_on(memory, false) / MB), [320, 462, 700, 1024, 1280, 512]);
        assert_eq!(machines.map(|memory| allowed_on(memory, true) / MB), [320, 462, 512, 512, 512, 512]);
    }

    #[test]
    fn no_more_is_lent_than_there_is_but_to_one_alone() {
        const SHARE: u64 = 1000;
        let lender = Lender::new();
        let (held, over) = (AtomicU64::new(0), AtomicU64::new(0));
        std::thread::scope(|scope| {
            for thread in 0..12u64 {
                let (lender, held, over) = (&lender, &held, &over);
                scope.spawn(move || {
                    for n in 0..200u64 {
                        // Some are larger than all there is.
                        let bytes = 1 + (thread * 7919 + n * 104_729) % 1300;
                        let part = lender.lend(bytes, SHARE, false);
                        let now = held.fetch_add(bytes, Ordering::SeqCst) + bytes;
                        if now > SHARE.max(bytes) {
                            over.fetch_add(1, Ordering::SeqCst);
                        }
                        std::thread::yield_now();
                        held.fetch_sub(bytes, Ordering::SeqCst);
                        drop(part);
                    }
                });
            }
        });
        assert_eq!((over.into_inner(), *lender.lent()), (0, 0));
    }

    /// Two that have a part and ask for one again go on: neither waits for the other.
    #[test]
    fn who_has_a_part_does_not_wait_for_another() {
        let all = work();
        let both = std::sync::Barrier::new(2);
        std::thread::scope(|scope| {
            for _ in 0..2 {
                scope.spawn(|| {
                    let _part = borrow(all / 2);
                    both.wait();
                    let _again = borrow(all / 2);
                });
            }
        });
        let _whole = borrow(all);
        assert!(HAS.with(Cell::get));
    }
}
