//! Many files worked on at once: one thread reads them, gives them out and takes what comes back, a worker on every core
//! does the work. When the first one ends, by its last file, the player's cancel, an error or a panic, each worker
//! finishes the file it has and starts no other, whatever is still in line (up to 256 MB of the disc is).

use anyhow::{anyhow, bail, Result};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{channel, Receiver, RecvTimeoutError, Sender};
use std::sync::Mutex;
use std::time::Duration;

/// How long a wait for a worker goes on before the import's progress is asked again.
const ASK_EVERY: Duration = Duration::from_millis(100);

/// How many files are worked on at once.
pub(super) fn count() -> usize {
    std::thread::available_parallelism().map_or(1, |n| n.get()).clamp(1, 16)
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

/// Runs `lead` on this thread with the jobs' line and what the workers are done with, and `work` on every core. Returns
/// when `lead` has ended and each worker has finished the job it had.
pub(super) fn run<J: Send, D: Send>(work: impl Fn(J) -> D + Sync, lead: impl FnOnce(Jobs<J>, &Receiver<D>) -> Result<()>) -> Result<()> {
    let (job_tx, job_rx) = channel::<J>();
    let (done_tx, done_rx) = channel::<D>();
    let job_rx = Mutex::new(job_rx);
    let ended = AtomicBool::new(false);
    let (job_rx, ended, work) = (&job_rx, &ended, &work);
    std::thread::scope(|scope| {
        for _ in 0..count() {
            let done_tx = done_tx.clone();
            scope.spawn(move || loop {
                let job = job_rx.lock().unwrap_or_else(|e| e.into_inner()).recv();
                let Ok(job) = job else { break };
                // What was in line when the work ended is still received: it is let go here.
                if ended.load(Ordering::SeqCst) || done_tx.send(work(job)).is_err() {
                    break;
                }
            });
        }
        drop(done_tx);
        lead(Jobs { line: job_tx, ended }, &done_rx)
    })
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
    use std::sync::atomic::AtomicUsize;
    use std::sync::Condvar;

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
}
