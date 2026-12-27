// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
//! The pictures made last, for the files that carry the same ones.
//!
//! The disc's models hold 6681 pictures, and 2995 different ones: a planet's grass is in every planet that has it. Making a
//! picture (its levels, its blocks, its form without dither) is a third of an import's work, so what was made is kept as
//! long as there is room for it, those asked for last. One that was let go is made again, the same: how much room there is
//! says how long an import takes and nothing about what comes out of it.

use super::undither::Clean;
use anyhow::Result;
use std::collections::HashMap;
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};

/// The room outside an import: a mod's model asks for its own pictures a few times each.
const LEAST: u64 = 16 << 20;

/// What a picture is known by: the hash of all that it is made from, and what was made.
#[derive(Clone, Copy, PartialEq, Eq, Hash, Debug)]
pub(super) enum Key {
    /// The record of a disc's image (texture.rs `cook`).
    Cooked(u64),
    /// What a surface's signature knows it by (texture.rs `surface_hash`).
    Surface(u64),
    /// A record's picture without its dither, and which ways it is repeated (undither.rs).
    Clean(u64, [bool; 2]),
}

#[derive(Clone)]
pub(super) enum Made {
    Cooked(Arc<Vec<u8>>),
    Surface(u64),
    /// None: it has no dither.
    Clean(Option<Arc<Clean>>),
}

impl Made {
    fn bytes(&self) -> u64 {
        let held = match self {
            Made::Cooked(record) => record.capacity(),
            Made::Surface(_) => 0,
            Made::Clean(clean) => clean.as_ref().map_or(0, |c| c.record.capacity() + c.picture.texels.capacity() * 4),
        };
        (held + std::mem::size_of::<(Key, Entry)>()) as u64
    }
}

struct Entry {
    /// When it was asked for last.
    asked: u64,
    bytes: u64,
    made: Made,
}

struct Known {
    /// How much may be held; None outside an import.
    room: Option<u64>,
    held: HashMap<Key, Entry>,
    bytes: u64,
    asked: u64,
}

impl Known {
    fn new(room: Option<u64>) -> Known {
        Known { room, held: HashMap::new(), bytes: 0, asked: 0 }
    }

    fn get(&mut self, key: &Key) -> Option<Made> {
        self.asked += 1;
        let entry = self.held.get_mut(key)?;
        entry.asked = self.asked;
        Some(entry.made.clone())
    }

    fn put(&mut self, key: Key, made: Made) {
        let bytes = made.bytes();
        self.bytes += bytes;
        self.bytes -= self.held.insert(key, Entry { asked: self.asked, bytes, made }).map_or(0, |was| was.bytes);
        while self.bytes > self.room.unwrap_or(LEAST) {
            let Some(oldest) = self.held.iter().min_by_key(|(_, entry)| entry.asked).map(|(key, _)| *key) else { break };
            self.bytes -= self.held.remove(&oldest).map_or(0, |entry| entry.bytes);
        }
    }
}

static KNOWN: Mutex<Option<Known>> = Mutex::new(None);

fn known() -> MutexGuard<'static, Option<Known>> {
    KNOWN.lock().unwrap_or_else(PoisonError::into_inner)
}

/// An import begins: so much room it has for its pictures.
pub(super) fn begin(room: u64) {
    *known() = Some(Known::new(Some(room)));
}

/// Lets the pictures go: the files are read.
pub(super) fn forget() {
    *known() = None;
}

/// Whether an import is on: a mod's textures are each asked for once, so nothing is kept of them.
pub(super) fn importing() -> bool {
    known().as_ref().is_some_and(|k| k.room.is_some())
}

/// What `make` gives, or gave when it was asked for last. A fault is not kept.
pub(super) fn of(key: Key, make: impl FnOnce() -> Result<Made>) -> Result<Made> {
    if let Some(found) = known().get_or_insert_with(|| Known::new(None)).get(&key) {
        return Ok(found);
    }
    // Not under the lock: two threads may both make it, and get the same.
    let made = make()?;
    known().get_or_insert_with(|| Known::new(None)).put(key, made.clone());
    Ok(made)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::cook::debake_map::Picture;

    /// However many pictures are asked for, no more are held than there is room for, and what was asked for last is among
    /// them.
    #[test]
    fn the_pictures_held_are_bounded() {
        let clean = |hash: u64, side: usize| Made::Clean(Some(Arc::new(Clean { record: vec![0; side * side], hash, picture: Picture::new(side, side, vec![[hash as u8; 4]; side * side]) })));
        let hash = |made: Option<Made>| match made.expect("the last is held") {
            Made::Clean(clean) => clean.map(|c| c.hash),
            Made::Cooked(record) => Some(record.len() as u64),
            Made::Surface(hash) => Some(hash),
        };
        for room in [None, Some(LEAST / 3), Some(3 * LEAST)] {
            let mut known = Known::new(room);
            let most = room.unwrap_or(LEAST);
            let first = Key::Clean(0, [true; 2]);
            known.put(first, clean(0, 64));
            for n in 1..2400u64 {
                let side = [64, 128, 256][n as usize % 3];
                let (key, made, is) = match n % 6 {
                    5 => (Key::Surface(n), Made::Surface(n), Some(n)),
                    0 => (Key::Clean(n, [false; 2]), Made::Clean(None), None),
                    1 | 2 => (Key::Cooked(n), Made::Cooked(Arc::new(vec![0; side * side])), Some((side * side) as u64)),
                    _ => (Key::Clean(n, [false; 2]), clean(n, side), Some(n)),
                };
                known.put(key, made);
                assert!(known.bytes <= most, "{} bytes held of {most}", known.bytes);
                assert_eq!(known.bytes, known.held.values().map(|e| e.bytes).sum::<u64>());
                assert_eq!(hash(known.get(&key)), is);
                assert_eq!(hash(known.get(&first)), Some(0), "asked for again and again, it stays");
            }
            assert!(known.get(&Key::Cooked(1)).is_none() && known.held.len() > 20);
            // One that is larger than the store by itself is not held, and holds nothing up.
            known.put(Key::Clean(9999, [false; 2]), clean(9999, 4096));
            assert!(known.bytes <= most);
        }
    }
}
