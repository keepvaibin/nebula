//! One budget for what a mod's files may make the validator and the importer's cook spend: bytes taken, items read,
//! nesting depth, and steps, the measure of time (counted, never timed, so every device refuses the same input). A mod's
//! check, and a cook of one of its files, runs under one budget set for its thread: archives inside archives charge
//! their parent's (M-158), and an overrun refuses the file (an error said in the player's language), never ends the
//! process. Before it, each reader had its own limit or none (M-143, M-145, M-146, M-151, M-156, M-157, M-159, M-160,
//! M-167, M-169).
//!
//! The charges are what a reader takes, summed, never given back: an input that reads one record many times pays for
//! each read. The limits sit far above anything the game's own files or a mod made with the tools spend (the whole
//! disc's cook runs under them), and below what a phone or a tablet can give one file.

use std::cell::Cell;
use std::fmt;

/// What a budget counts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Resource {
    /// Memory taken for what is read or made.
    Bytes,
    /// Records read: vertices, keys, rows, samples' blocks, members.
    Items,
    /// Levels of nesting: archives in archives, schemas in schemas.
    Depth,
    /// Work: a loop's turns, a match's comparisons, a schema's nodes checked.
    Steps,
}

impl Resource {
    /// The phrase that names it (`Validator.Budget.*` in localization/NebulaText.tsv).
    pub fn phrase(self) -> &'static str {
        match self {
            Resource::Bytes => "Budget.Bytes",
            Resource::Items => "Budget.Items",
            Resource::Depth => "Budget.Depth",
            Resource::Steps => "Budget.Steps",
        }
    }
}

/// How much one budget allows of each.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Limits {
    pub bytes: u64,
    pub items: u64,
    pub depth: u32,
    pub steps: u64,
}

/// One mod file's cook, or one mod's check: 2 GiB, 64 Mi records, 64 levels, 2^30 steps (seconds on a phone).
#[cfg(not(nebula_fuzz))]
pub const MOD_FILE: Limits = Limits { bytes: 2 << 30, items: 1 << 26, depth: 64, steps: 1 << 30 };

/// A fuzz build (tools/fuzz/fuzz.py builds the library with --cfg nebula_fuzz) has a sixteenth of the bytes and records
/// and a sixty-fourth of the steps: a file that spends the whole budget is refused within libFuzzer's memory and time
/// for one input, under AddressSanitizer and coverage counters. The real limits are held by tests/hostile.rs.
#[cfg(nebula_fuzz)]
pub const MOD_FILE: Limits = Limits { bytes: 128 << 20, items: 1 << 22, depth: 64, steps: 1 << 24 };

/// What one library's own names may take, read without loading it (binary.rs): its sections may share one table of names many times over
/// (C-42), so each name costs each time it is read. The largest library the tools make spends about a hundredth.
pub const LIBRARY_NAMES: Limits = Limits { bytes: 64 << 20, items: 1 << 20, depth: 64, steps: 1 << 28 };

/// A budget overrun: what ran out, and the limit it had.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Over {
    pub resource: Resource,
    pub limit: u64,
}

impl fmt::Display for Over {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let what = match self.resource {
            Resource::Bytes => "bytes",
            Resource::Items => "records",
            Resource::Depth => "levels of nesting",
            Resource::Steps => "steps",
        };
        write!(f, "past the {} {what} one mod file may use", self.limit)
    }
}

impl std::error::Error for Over {}

/// What has been spent against the limits.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Budget {
    limits: Limits,
    bytes: u64,
    items: u64,
    depth: u32,
    steps: u64,
}

impl Budget {
    pub const fn new(limits: Limits) -> Budget {
        Budget { limits, bytes: 0, items: 0, depth: 0, steps: 0 }
    }

    pub fn limits(&self) -> Limits {
        self.limits
    }

    /// Takes `n` bytes; an overrun stays one (the counts never fall).
    pub fn bytes(&mut self, n: u64) -> Result<(), Over> {
        self.bytes = self.bytes.saturating_add(n);
        if self.bytes > self.limits.bytes { Err(Over { resource: Resource::Bytes, limit: self.limits.bytes }) } else { Ok(()) }
    }

    pub fn items(&mut self, n: u64) -> Result<(), Over> {
        self.items = self.items.saturating_add(n);
        if self.items > self.limits.items { Err(Over { resource: Resource::Items, limit: self.limits.items }) } else { Ok(()) }
    }

    pub fn steps(&mut self, n: u64) -> Result<(), Over> {
        self.steps = self.steps.saturating_add(n);
        if self.steps > self.limits.steps { Err(Over { resource: Resource::Steps, limit: self.limits.steps }) } else { Ok(()) }
    }

    /// What has run out, when something has (the counts never fall).
    pub fn over(&self) -> Option<Over> {
        [(Resource::Bytes, self.bytes, self.limits.bytes), (Resource::Items, self.items, self.limits.items), (Resource::Steps, self.steps, self.limits.steps)]
            .into_iter()
            .find(|(_, spent, limit)| spent > limit)
            .map(|(resource, _, limit)| Over { resource, limit })
    }

    /// One level deeper; `leave` comes back up.
    pub fn enter(&mut self) -> Result<(), Over> {
        if self.depth >= self.limits.depth {
            return Err(Over { resource: Resource::Depth, limit: u64::from(self.limits.depth) });
        }
        self.depth += 1;
        Ok(())
    }

    pub fn leave(&mut self) {
        self.depth = self.depth.saturating_sub(1);
    }
}

thread_local! {
    // A thread with no scope of its own still has the limits of one mod file: nothing a mod gives runs unbudgeted.
    static CURRENT: Cell<Budget> = const { Cell::new(Budget::new(MOD_FILE)) };
}

/// A fresh budget for this thread's work until the result is dropped; the one before it comes back then.
#[must_use]
pub struct Scope(Budget);

pub fn scope(limits: Limits) -> Scope {
    Scope(CURRENT.with(|c| c.replace(Budget::new(limits))))
}

impl Drop for Scope {
    fn drop(&mut self) {
        CURRENT.with(|c| c.set(self.0));
    }
}

fn charge(f: impl FnOnce(&mut Budget) -> Result<(), Over>) -> Result<(), Over> {
    CURRENT.with(|c| {
        let mut b = c.get();
        let result = f(&mut b);
        c.set(b);
        result
    })
}

/// Takes `n` bytes of this thread's budget.
pub fn bytes(n: u64) -> Result<(), Over> {
    charge(|b| b.bytes(n))
}

/// Takes `n` records of this thread's budget.
pub fn items(n: u64) -> Result<(), Over> {
    charge(|b| b.items(n))
}

/// Takes `n` steps of this thread's budget.
pub fn steps(n: u64) -> Result<(), Over> {
    charge(|b| b.steps(n))
}

/// One level deeper in this thread's budget, until the result is dropped.
pub fn enter() -> Result<Level, Over> {
    charge(Budget::enter).map(|()| Level(()))
}

#[must_use]
pub struct Level(());

impl Drop for Level {
    fn drop(&mut self) {
        CURRENT.with(|c| {
            let mut b = c.get();
            b.leave();
            c.set(b);
        });
    }
}

/// This thread's budget as spent so far.
pub fn spent() -> Budget {
    CURRENT.with(Cell::get)
}

/// What of this thread's budget has run out, for a reader whose functions answer only that they stopped.
pub fn over() -> Option<Over> {
    spent().over()
}

/// The bytes of this thread's budget spent so far.
pub fn spent_bytes() -> u64 {
    spent().bytes
}

/// `*` any run of bytes, `?` one byte, every other byte itself: the one match of a patch selector's `glob`, for the
/// validator and the cook alike (M-167). It loops, never recursing, and comes back to the last `*` only, so a pattern of
/// p bytes against a word of w takes at most p × w comparisons, each a step of this thread's budget.
pub fn glob(pattern: &[u8], word: &[u8]) -> Result<bool, Over> {
    let (mut p, mut w) = (0usize, 0usize);
    // The last `*` met, and where in the word its run stopped: on a mismatch the run takes one more byte.
    let mut star: Option<(usize, usize)> = None;
    let mut turns = 0u64;
    let result = loop {
        turns += 1;
        if turns >= 4096 {
            steps(turns)?;
            turns = 0;
        }
        if w < word.len() {
            match pattern.get(p) {
                Some(b'*') => {
                    star = Some((p, w));
                    p += 1;
                    continue;
                }
                Some(&c) if c == b'?' || c == word[w] => {
                    p += 1;
                    w += 1;
                    continue;
                }
                _ => {}
            }
            match star {
                Some((sp, sw)) => {
                    p = sp + 1;
                    w = sw + 1;
                    star = Some((sp, sw + 1));
                }
                None => break false,
            }
        } else {
            // The word is used up: what is left of the pattern must be stars.
            break pattern[p.min(pattern.len())..].iter().all(|&c| c == b'*');
        }
    };
    steps(turns)?;
    Ok(result)
}

#[cfg(test)]
mod tests {
    use super::*;

    /// The recursive form both crates had: the reference the loop must agree with.
    fn reference(pattern: &[u8], word: &[u8]) -> bool {
        match pattern.split_first() {
            None => word.is_empty(),
            Some((b'*', rest)) => (0..=word.len()).any(|skip| reference(rest, &word[skip..])),
            Some((b'?', rest)) => !word.is_empty() && reference(rest, &word[1..]),
            Some((c, rest)) => word.first() == Some(c) && reference(rest, &word[1..]),
        }
    }

    #[test]
    fn glob_agrees_with_the_recursive_form() {
        let _scope = scope(MOD_FILE);
        let alphabet = *b"ab*?";
        let mut patterns = vec![Vec::new()];
        for _ in 0..5 {
            let longer: Vec<Vec<u8>> = patterns.iter().flat_map(|p| alphabet.iter().map(move |c| [p.as_slice(), &[*c]].concat())).collect();
            patterns.extend(longer);
            patterns.sort();
            patterns.dedup();
        }
        let words: Vec<Vec<u8>> = (0..64u32).flat_map(|n| (0..=6u32).map(move |len| (0..len).map(|i| if n >> i & 1 == 1 { b'b' } else { b'a' }).collect())).collect();
        let mut compared = 0;
        for p in &patterns {
            for w in &words {
                assert_eq!(glob(p, w).unwrap(), reference(p, w), "{:?} {:?}", String::from_utf8_lossy(p), String::from_utf8_lossy(w));
                compared += 1;
            }
        }
        assert!(compared > 100_000, "{compared}");
        assert!(glob(b"Kuribo*", b"KuriboBig").unwrap() && !glob(b"Kuribo?", b"KuriboBig").unwrap());
    }

    /// M-167's inputs: 20,000 stars do not overflow the stack, and the backtracking pattern ends in p × w steps.
    #[test]
    fn glob_ends_on_the_hostile_patterns() {
        let _scope = scope(MOD_FILE);
        let stars = vec![b'*'; 20_000];
        assert!(glob(&stars, b"anything").unwrap());
        let mut stars_then_b = stars.clone();
        stars_then_b.push(b'b');
        assert!(!glob(&stars_then_b, &[b'a'; 60]).unwrap());
        let pattern = b"*a*a*a*a*a*a*a*a*a*a*a*a*a*a*a*b";
        assert!(!glob(pattern, &[b'a'; 60]).unwrap());
        assert!(spent().steps < 2 * 20_001 * 61 + 33 * 61 + 64, "{:?}", spent());
    }

    /// A pattern and word whose comparisons pass the steps are refused, not run: after its one star the pattern matches
    /// 500 bytes before it fails, from each of the word's 1000 places (half a million comparisons). Stars alone are cheap.
    #[test]
    fn glob_refuses_past_its_steps() {
        let _scope = scope(Limits { steps: 10_000, ..MOD_FILE });
        let word = vec![b'a'; 1000];
        let mut pattern = vec![b'*'];
        pattern.extend_from_slice(&[b'a'; 500]);
        pattern.push(b'b');
        assert_eq!(glob(&pattern, &word), Err(Over { resource: Resource::Steps, limit: 10_000 }));
        let _again = scope(Limits { steps: 10_000, ..MOD_FILE });
        let mut stars = vec![b'*'; 50];
        stars.push(b'b');
        assert_eq!(glob(&stars, &word), Ok(false));
    }

    #[test]
    fn scopes_charge_their_thread_and_give_the_earlier_back() {
        let _outer = scope(Limits { bytes: 100, ..MOD_FILE });
        bytes(60).unwrap();
        {
            let _inner = scope(Limits { bytes: 10, ..MOD_FILE });
            assert_eq!(bytes(11), Err(Over { resource: Resource::Bytes, limit: 10 }));
        }
        assert_eq!(spent().bytes, 60);
        assert!(bytes(40).is_ok());
        assert_eq!(bytes(1), Err(Over { resource: Resource::Bytes, limit: 100 }));
        // An overrun stays one.
        assert!(bytes(0).is_err());
        let _depth = scope(Limits { depth: 2, ..MOD_FILE });
        let a = enter().unwrap();
        let b = enter().unwrap();
        assert!(enter().is_err());
        drop(b);
        let c = enter().unwrap();
        drop((a, c));
        assert_eq!(spent().depth, 0);
    }
}
