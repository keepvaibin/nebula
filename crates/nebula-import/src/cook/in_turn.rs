//! A disc's files read one after another, worked on side by side and taken back in their order, within a bound of memory.
//!
//! What counts against the bound is all that is held for them: the bytes read, what the work on them needs, and what is
//! made of them and waits for its turn (a small archive's store files are fifteen times its size). A file is read while its
//! share fits in what is left of the room, or when nothing at all is held: so whatever a file's size and however little the
//! room, the one that is to be taken next is always read, and nothing waits for ever.

use super::workers;
use anyhow::Result;
use std::collections::BTreeMap;

/// A file that was read.
pub(super) enum Read<J> {
    /// It is worked on, and so many bytes are held for it until it is done.
    Work(J, u64),
    /// There is nothing to work on: it is made when its turn comes (a film, a file that is left out).
    Later,
}

/// The files, to the one who has them worked on. All of this runs on the caller's thread.
pub(super) trait Files {
    type Job: Send;
    type Done: Send;
    /// The bytes that will be held for a file, as far as they are known before it is read.
    fn share(&self, index: usize) -> u64;
    fn read(&mut self, index: usize) -> Result<Read<Self::Job>>;
    /// The bytes held for a file that is done.
    fn held(&self, done: &Self::Done) -> u64;
    /// A file is done, in whatever order; None: asked again while none is. An error ends it all.
    fn tell(&mut self, done: Option<usize>) -> Result<()>;
    /// A file's turn: what was made of it, or None for one that was left for later.
    fn take(&mut self, index: usize, done: Option<Self::Done>) -> Result<()>;
}

/// A file read and not yet taken.
enum Held<D> {
    InWork(u64),
    Done(u64, D),
    Later,
}

/// The files read and not yet taken, and what is held for them all.
struct Line<D> {
    files: BTreeMap<usize, Held<D>>,
    bytes: u64,
    in_work: usize,
}

impl<D> Line<D> {
    fn done(&mut self, index: usize, bytes: u64, done: D) {
        if let Some(Held::InWork(share)) = self.files.insert(index, Held::Done(bytes, done)) {
            self.bytes = self.bytes - share + bytes;
            self.in_work -= 1;
        }
    }
}

/// `count` files read, worked on by the workers and taken, each in its turn. `room`: the bytes that may be held for them.
pub(super) fn run<F: Files>(count: usize, room: u64, files: &mut F, work: impl Fn(F::Job) -> F::Done + Sync) -> Result<()> {
    let workers = workers::count();
    workers::run(
        |(index, job)| (index, work(job)),
        |jobs, worked| {
            let mut line = Line { files: BTreeMap::new(), bytes: 0, in_work: 0 };
            let mut next_read = 0;
            // The first to be dropped, however this ends: the workers stop before what is ready is given up.
            let jobs = jobs;
            for next_take in 0..count {
                loop {
                    while let Ok((index, done)) = worked.try_recv() {
                        line.done(index, files.held(&done), done);
                        files.tell(Some(index))?;
                    }
                    // As many as the workers have, and as many again for them to go on with: read sooner than that, a file
                    // is only held for longer. What is ready is taken first, unless a worker would wait. Before one that
                    // is made only now, which takes this thread for seconds, all that there is room for.
                    let (ready, most) = match line.files.get(&next_take) {
                        Some(Held::Done(..)) => (true, workers),
                        Some(Held::Later) => (true, usize::MAX),
                        _ => (false, workers * 2),
                    };
                    let wanted = line.in_work < most;
                    if next_read < count && wanted && (line.bytes == 0 || line.bytes + files.share(next_read) <= room) {
                        let read = match files.read(next_read)? {
                            Read::Work(job, bytes) => {
                                line.bytes += bytes;
                                line.in_work += 1;
                                jobs.give((next_read, job))?;
                                Held::InWork(bytes)
                            }
                            Read::Later => Held::Later,
                        };
                        line.files.insert(next_read, read);
                        next_read += 1;
                        continue;
                    }
                    if ready {
                        break;
                    }
                    let (index, done) = workers::next(worked, &mut || files.tell(None))?;
                    line.done(index, files.held(&done), done);
                    files.tell(Some(index))?;
                }
                match line.files.remove(&next_take) {
                    Some(Held::Done(bytes, done)) => {
                        files.take(next_take, Some(done))?;
                        line.bytes -= bytes;
                    }
                    _ => files.take(next_take, None)?,
                }
            }
            Ok(())
        },
    )
}

/// What an archive whose members are looked through holds: its bytes, those expanded and a copy of its members. `bytes`:
/// the file, once it was read; before, its size stands for them (the disc's archives expand to some three times it).
pub(super) fn walk_share(length: u64, bytes: Option<&[u8]>) -> u64 {
    length + 2 * expanded(length, bytes)
}

/// A file's size expanded, or what it is likely to be where it was not read.
pub(super) fn expanded(length: u64, bytes: Option<&[u8]>) -> u64 {
    match bytes {
        Some(bytes) if super::archive::is_compressed(bytes) => u64::from(u32::from_be_bytes(bytes[4..8].try_into().unwrap())),
        Some(_) => length,
        None => length * 3,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicU64, Ordering};

    /// Files of made-up sizes, each cooked to fifteen times its own, and all that is held for them.
    struct Made<'a> {
        sizes: &'a [u64],
        live: &'a AtomicU64,
        most: &'a AtomicU64,
        taken: Vec<(usize, u64)>,
        asked: u32,
    }

    const GROWS: u64 = 15;

    impl Made<'_> {
        fn hold(&self, bytes: u64) {
            let now = self.live.fetch_add(bytes, Ordering::SeqCst) + bytes;
            self.most.fetch_max(now, Ordering::SeqCst);
        }
    }

    impl Files for Made<'_> {
        type Job = u64;
        type Done = u64;
        fn share(&self, index: usize) -> u64 {
            self.sizes[index] * (1 + GROWS)
        }
        fn read(&mut self, index: usize) -> Result<Read<u64>> {
            if self.sizes[index] == 0 {
                return Ok(Read::Later);
            }
            self.hold(self.sizes[index]);
            Ok(Read::Work(self.sizes[index], self.share(index)))
        }
        fn held(&self, done: &u64) -> u64 {
            *done
        }
        fn tell(&mut self, done: Option<usize>) -> Result<()> {
            self.asked = if done.is_some() { 0 } else { self.asked + 1 };
            anyhow::ensure!(self.asked < 100, "no file was done for ten seconds: it waits for ever");
            Ok(())
        }
        fn take(&mut self, index: usize, done: Option<u64>) -> Result<()> {
            self.live.fetch_sub(done.unwrap_or(0), Ordering::SeqCst);
            self.taken.push((index, done.unwrap_or(0)));
            Ok(())
        }
    }

    /// The most bytes held at once for `sizes` in `room`, every file taken in its turn.
    fn most_held(sizes: &[u64], room: u64) -> u64 {
        let (live, most) = (AtomicU64::new(0), AtomicU64::new(0));
        let mut files = Made { sizes, live: &live, most: &most, taken: Vec::new(), asked: 0 };
        run(sizes.len(), room, &mut files, |size| {
            // The cooked bytes beside the file's own, as a cook holds them; the large ones and some small ones are slow.
            let now = live.fetch_add(size * GROWS, Ordering::SeqCst) + size * GROWS;
            most.fetch_max(now, Ordering::SeqCst);
            std::thread::sleep(std::time::Duration::from_micros(if size % 7 == 0 { 3_000 } else { 100 }));
            live.fetch_sub(size, Ordering::SeqCst);
            size * GROWS
        })
        .unwrap();
        assert_eq!(files.taken, sizes.iter().map(|s| s * GROWS).enumerate().collect::<Vec<_>>(), "each in its turn");
        assert_eq!(live.load(Ordering::SeqCst), 0);
        most.into_inner()
    }

    /// Whatever the files' sizes and however little the room: what is held stays within it, or is one file's alone.
    #[test]
    fn what_is_held_stays_within_the_room() {
        // A few hundred small files, a file of nothing to work on here and there, and some that are larger than the room.
        let sizes: Vec<u64> = (0..400u64).map(|n| if n % 41 == 40 { 0 } else { 1 + n * 7919 % 900 }).collect();
        let alone = 900 * (1 + GROWS);
        for room in [200_000, 40_000, alone, 1_000, 1] {
            let most = most_held(&sizes, room);
            assert!(most <= room.max(alone), "{most} bytes held in a room of {room}");
        }
        // The large one comes when much is held, and first of all.
        for at in [0, 57, 399] {
            let mut sizes = sizes.clone();
            sizes[at] = 90_000;
            let most = most_held(&sizes, 100_000);
            assert!(most <= 90_000 * (1 + GROWS), "{most} bytes held beside the largest file");
        }
    }

    #[test]
    fn a_file_that_fails_ends_it_all_at_its_turn() {
        struct Fails(Vec<usize>);
        impl Files for Fails {
            type Job = usize;
            type Done = Result<usize>;
            fn share(&self, _: usize) -> u64 {
                1
            }
            fn read(&mut self, index: usize) -> Result<Read<usize>> {
                Ok(Read::Work(index, 1))
            }
            fn held(&self, _: &Result<usize>) -> u64 {
                1
            }
            fn tell(&mut self, _: Option<usize>) -> Result<()> {
                Ok(())
            }
            fn take(&mut self, index: usize, done: Option<Result<usize>>) -> Result<()> {
                assert_eq!(done.expect("worked on")?, index);
                self.0.push(index);
                Ok(())
            }
        }
        let mut files = Fails(Vec::new());
        let why = run(60, 1 << 20, &mut files, |index| if index == 30 { anyhow::bail!("not a file of the game") } else { Ok(index) }).unwrap_err();
        assert_eq!((why.to_string().as_str(), files.0), ("not a file of the game", (0..30).collect::<Vec<_>>()));
    }
}
