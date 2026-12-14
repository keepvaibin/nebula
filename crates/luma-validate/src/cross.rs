//! Which installed mods each mod's check against the others reads (M-103), so that a start checks again only the mods
//! a change can concern, each against those alone, and the work grows with what the mods share, not with the square of
//! their number.
//!
//! The rules that read another installed mod (rules/mods.rs, code.rs, kit.rs, manifest.rs, patches.rs) read:
//! - a mod of the same id (L802), of an id this one conflicts with (L801), of an id its takes_over names (L213), and
//!   any mod that declares a conflict with this one (L801);
//! - the mods its needs name (L800, a library's schemas, a needed mod's exports and layout), and theirs in turn: a
//!   cycle of needs back to this mod (L800);
//! - a mod replacing a path, setting a cell, replacing a function or adding a key it does too, or removing a row it
//!   adds, or adding one it removes (L305, L404, L805); for a cell, also one that changes its column in every row, or
//!   its table whole;
//! - every mod giving the galaxies' scenario tables cells (patches.rs: they order which layers are on together).
//!
//! A mod's on or off and its place in the list are not read here: they belong to the check's key (the host's). The
//! relevant mods keep their order, and the check's `position` counts the relevant ones above it; the rules count only
//! the mods they see, so the check answers as it does against the whole list.

use crate::rules::{cell_parts, whole_of, EVERY};
use crate::{Saved, Touches};
use std::collections::{HashMap, HashSet, VecDeque};

/// What one installed mod's kept report tells the plan.
#[derive(Clone, Debug, Default)]
pub struct Facts {
    pub id: String,
    pub conflicts: Vec<String>,
    pub needs: Vec<String>,
    pub takes_over: Vec<String>,
    pub touches: Touches,
}

impl Facts {
    /// A kept report's facts; None when it names no mod (its luma.json gave no id: it was refused).
    pub fn of(saved: &Saved) -> Option<Facts> {
        let a = saved.about.as_ref()?;
        Some(Facts { id: a.id.clone(), conflicts: a.conflicts.clone(), needs: a.needs.clone(), takes_over: a.takes_over.clone(), touches: saved.touches.clone() })
    }
}

// The kinds of thing two mods can share, as the index keys them.
const REPLACES: u8 = 0;
const CELLS: u8 = 1;
const FUNCTIONS: u8 = 2;
const ADDS: u8 = 3;
const REMOVES: u8 = 4;
const LINKS: u8 = 5;
/// A column a mod changes in some rows, and one it changes in every row (a selector checked without the game's rows).
const COLUMN: u8 = 6;
const EVERY_ROW: u8 = 7;
/// A table a mod changes cells of, and one it replaces whole.
const CELLS_OF: u8 = 8;
const WHOLE: u8 = 9;
const ROWS: u8 = 10;

/// What else a mod's cells and whole tables share with another's (rules/mods.rs CellsOf): each as the kind it is
/// recorded under, the kinds it meets, and the table and column.
fn wider(t: &Touches) -> impl Iterator<Item = (u8, &'static [u8], &str, &str)> {
    let of_cells = t.cells.iter().filter_map(|c| cell_parts(c)).flat_map(|(table, row, column)| {
        let every = row == EVERY;
        [
            (if every { EVERY_ROW } else { COLUMN }, if every { &[COLUMN, EVERY_ROW][..] } else { &[EVERY_ROW][..] }, table, column),
            (CELLS_OF, &[WHOLE][..], table, ""),
        ]
    });
    of_cells.chain(t.adds.iter().filter_map(|a| whole_of(a)).map(|table| (WHOLE, &[CELLS_OF][..], table, "")))
}

/// For each mod of `mods` (in list order; None: a kept report that does not read or names no mod), the indexes of the
/// others its check reads, lowest first. A mod of None reads every other (it is checked as before); a None is read by
/// every mod (the check refuses an unreadable report itself, and leaves a mod with no id out).
pub fn plan(mods: &[Option<Facts>]) -> Vec<Vec<u32>> {
    let count = mods.len();
    let mut by_id: HashMap<&str, Vec<u32>> = HashMap::new();
    let mut conflicted_by: HashMap<&str, Vec<u32>> = HashMap::new();
    let mut touched: HashMap<(u8, &str, &str), Vec<u32>> = HashMap::new();
    let mut scenarios: Vec<u32> = Vec::new();
    let mut unknown: Vec<u32> = Vec::new();
    for (j, m) in mods.iter().enumerate() {
        let j = j as u32;
        let Some(m) = m else {
            unknown.push(j);
            continue;
        };
        by_id.entry(m.id.as_str()).or_default().push(j);
        for c in &m.conflicts {
            conflicted_by.entry(c.as_str()).or_default().push(j);
        }
        let t = &m.touches;
        for (kind, list) in [(REPLACES, &t.replaces), (CELLS, &t.cells), (FUNCTIONS, &t.functions), (ADDS, &t.adds), (REMOVES, &t.removes), (LINKS, &t.links), (ROWS, &t.rows)] {
            for key in list {
                let at = touched.entry((kind, key.as_str(), "")).or_default();
                if at.last() != Some(&j) {
                    at.push(j);
                }
            }
        }
        for (kind, _, table, column) in wider(t) {
            let at = touched.entry((kind, table, column)).or_default();
            if at.last() != Some(&j) {
                at.push(j);
            }
        }
        if !t.scenarios.is_empty() {
            scenarios.push(j);
        }
    }
    let none: Vec<u32> = Vec::new();
    let mut mark = vec![u32::MAX; count];
    let mut out = Vec::with_capacity(count);
    for (i, m) in mods.iter().enumerate() {
        let me = i as u32;
        let Some(m) = m else {
            out.push((0..count as u32).filter(|&j| j != me).collect());
            continue;
        };
        let mut read: Vec<u32> = Vec::new();
        let mut add = |list: &Vec<u32>, read: &mut Vec<u32>| {
            for &j in list {
                if j != me && mark[j as usize] != me {
                    mark[j as usize] = me;
                    read.push(j);
                }
            }
        };
        let ids = |id: &str| by_id.get(id).unwrap_or(&none);
        add(ids(&m.id), &mut read);
        add(conflicted_by.get(m.id.as_str()).unwrap_or(&none), &mut read);
        for id in m.conflicts.iter().chain(&m.takes_over) {
            add(ids(id), &mut read);
        }
        // Its needs, and theirs, through every mod of a needed id.
        let mut seen: HashSet<&str> = HashSet::new();
        let mut queue: VecDeque<&str> = m.needs.iter().map(String::as_str).collect();
        while let Some(id) = queue.pop_front() {
            if !seen.insert(id) {
                continue;
            }
            for &j in ids(id) {
                if let Some(other) = &mods[j as usize] {
                    queue.extend(other.needs.iter().map(String::as_str));
                }
            }
            add(ids(id), &mut read);
        }
        let t = &m.touches;
        let shared = [
            (REPLACES, &t.replaces, REPLACES),
            (CELLS, &t.cells, CELLS),
            (FUNCTIONS, &t.functions, FUNCTIONS),
            (ADDS, &t.adds, ADDS),
            (ADDS, &t.adds, REMOVES),
            (REMOVES, &t.removes, ADDS),
            (LINKS, &t.links, LINKS),
            (ROWS, &t.rows, ROWS),
        ];
        for (_, list, theirs) in shared {
            for key in list {
                add(touched.get(&(theirs, key.as_str(), "")).unwrap_or(&none), &mut read);
            }
        }
        for (_, meets, table, column) in wider(t) {
            for &kind in meets {
                add(touched.get(&(kind, table, column)).unwrap_or(&none), &mut read);
            }
        }
        add(&scenarios, &mut read);
        add(&unknown, &mut read);
        read.sort_unstable();
        out.push(read);
    }
    out
}
