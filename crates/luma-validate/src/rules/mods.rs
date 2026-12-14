//! L800-L803, L805, L305, L404: the mod against the game's release and the other installed mods.

use super::patches::{cell_parts, whole_of, EVERY, SEP};
use super::{p, t, Ctx};
use crate::semver::Range;
use crate::{Arg, Touches};
use std::collections::HashSet;

/// The most L404 notes one pair of mods gives; what is past them is counted in one more.
const MAX_CLASHES: usize = 200;

/// One pair's L404 notes: the first `MAX_CLASHES`, and how many there were.
struct Clashes<'a> {
    other: &'a str,
    winner: &'a str,
    count: usize,
    /// The first one past the notes, where the count is said.
    past: Option<(String, String)>,
}

impl Clashes<'_> {
    fn add(&mut self, ctx: &mut Ctx, table: &str, row: &str, what: &'static str, column: Option<&str>) {
        self.count += 1;
        if self.count > MAX_CLASHES {
            if self.past.is_none() {
                self.past = Some((table.to_string(), row.replace(SEP, ", ")));
            }
            return;
        }
        let mut args: Vec<(&'static str, Arg)> =
            vec![("other", t(self.other)), ("target", t(table)), ("row", t(row.replace(SEP, ", "))), ("what", p(what))];
        args.extend(column.map(|c| ("column", t(c))));
        args.push(("winner", t(self.winner)));
        ctx.add(404, "luma.json", None, None, args);
    }
    fn end(self, ctx: &mut Ctx) {
        let Some((table, row)) = self.past else { return };
        let more = self.count - MAX_CLASHES;
        ctx.add(404, "luma.json", None, None, vec![
            ("other", t(self.other)), ("target", t(table)), ("row", t(row)), ("what", p("Clash.More")), ("count", t(more.to_string())), ("winner", t(self.winner)),
        ]);
    }
}

/// A mod's recorded cells as another's are looked up in them: each cell; the columns it gives every row of a table
/// (a selector checked without the game's rows); the tables it replaces whole.
struct CellsOf<'a> {
    cells: HashSet<&'a str>,
    columns: HashSet<(&'a str, &'a str)>,
    tables: HashSet<&'a str>,
}

impl<'a> CellsOf<'a> {
    fn of(t: &'a Touches) -> CellsOf<'a> {
        CellsOf {
            cells: t.cells.iter().map(String::as_str).collect(),
            columns: t.cells.iter().filter_map(|c| cell_parts(c)).filter(|(_, row, _)| *row == EVERY).map(|(table, _, column)| (table, column)).collect(),
            tables: t.adds.iter().filter_map(|a| whole_of(a)).collect(),
        }
    }
    /// Whether this mod changes the cell `(table, row, column)` too, recorded as `cell`.
    fn changes(&self, cell: &str, (table, _, column): (&str, &str, &str)) -> bool {
        self.cells.contains(cell) || self.columns.contains(&(table, column)) || self.tables.contains(table)
    }
}

fn set(list: &[String]) -> HashSet<&str> {
    list.iter().map(String::as_str).collect()
}

pub(crate) fn check(ctx: &mut Ctx) {
    let own = ctx.mod_id.clone().unwrap_or_default();
    let root = ctx.manifest.clone();
    let root = root.as_ref();
    let shown_file = ctx.m.shown.clone();

    // L803: the Nebula release this mod needs.
    if let Some((range, v)) = root.and_then(|r| r.get("nebula")).and_then(|v| v.as_str().and_then(Range::parse).map(|r| (r, v))) {
        match ctx.game() {
            Some(game) if !range.holds(&game.nebula) => {
                let (pos, found) = (v.pos, game.nebula.to_string());
                // Past the range's top (the game is newer than the mod says it was built for): L809, a Note; the
                // game runs a pure asset pack and asks before the rest (Compatibility Mode, CONTRACT-M1-M2 4).
                // Below its start: L803.
                let above = range.floor().map_or(true, |floor| floor <= game.nebula);
                let code = if above { 809 } else { 803 };
                ctx.add(code, "luma.json", Some(pos), Some("/nebula"), vec![("expected", t(v.as_str().unwrap_or(""))), ("found", t(found))]);
            }
            Some(_) => {}
            None => ctx.not_checked(803, "Missing.Game"),
        }
    }

    let installed = ctx.input.installed;
    // L802: another installed mod with this id.
    // An update of an installed mod is not this: the game leaves the mod it replaces out of `installed`.
    for other in installed.iter().filter(|o| o.id == own && o.file != shown_file) {
        ctx.add(802, "luma.json", None, None, vec![("found", t(own.clone())), ("other", t(other.file.clone()))]);
    }
    // L800: each need installed, on, and of a version in range.
    for (id, range) in ctx.facts.needs.clone() {
        let found = match installed.iter().find(|o| o.id == id) {
            None => Some(p("Need.Missing")),
            Some(o) if !o.on => Some(p("Need.Off")),
            Some(o) if range.as_ref().is_some_and(|r| !r.holds(&o.version)) => {
                let need = root.and_then(|r| r.get("needs")).map(|n| n.items().to_vec()).unwrap_or_default();
                let wanted = need.iter().find(|x| x.get("id").and_then(|i| i.as_str()) == Some(id.as_str())).and_then(|x| x.get("version")).and_then(|v| v.as_str()).unwrap_or("").to_string();
                ctx.add(800, "luma.json", None, None, vec![("other", t(id.clone())), ("expected", t(wanted)), ("found", p("Need.Version")), ("version", t(o.version.to_string()))]);
                None
            }
            Some(_) => None,
        };
        if let Some(found) = found {
            let need = root.and_then(|r| r.get("needs")).map(|n| n.items().to_vec()).unwrap_or_default();
            let wanted = need.iter().find(|x| x.get("id").and_then(|i| i.as_str()) == Some(id.as_str())).and_then(|x| x.get("version")).and_then(|v| v.as_str()).unwrap_or("").to_string();
            ctx.add(800, "luma.json", None, None, vec![("other", t(id.clone())), ("expected", t(wanted)), ("found", found)]);
        }
    }
    // L800: a cycle of needs through this mod, among the mods that are on. The game starts a needed mod before the mods
    // that need it, so in a cycle none can start first; the host refuses each mod in one with this finding
    // (compiled-form.md).
    if let Some(chain) = need_cycle(&own, &ctx.facts.needs.iter().map(|(id, _)| id.clone()).collect::<Vec<_>>(), installed) {
        ctx.add(800, "luma.json", None, None, vec![("other", t(chain[1].clone())), ("expected", t("")), ("found", p("Need.Cycle")), ("chain", t(chain.join(" -> ")))]);
    }
    // L801: a conflict, declared by this mod or by the other.
    let conflicts: Vec<(String, String)> = root
        .and_then(|r| r.get("conflicts"))
        .map(|c| c.items().iter().filter_map(|x| Some((x.get("id")?.as_str()?.to_string(), x.get("why")?.as_str()?.to_string()))).collect())
        .unwrap_or_default();
    for other in installed.iter().filter(|o| o.on && o.id != own) {
        if let Some((_, why)) = conflicts.iter().find(|(id, _)| *id == other.id) {
            ctx.add(801, "luma.json", None, None, vec![("other", t(other.id.clone())), ("why", t(why.clone()))]);
        } else if other.conflicts.contains(&own) {
            ctx.add(801, "luma.json", None, None, vec![("other", t(other.id.clone())), ("why", p("Conflict.Theirs"))]);
        }
    }
    // L305 and L404 (Notes): the same file replaced, or the same cell changed, by another mod that is on. The mod higher
    // in the list wins, for everything: installed mods are given in list order, the top first, and
    // `position` says how many are above this one.
    let position = ctx.input.position.unwrap_or(installed.len());
    let touches = ctx.facts.touches.clone();
    let own_cells = CellsOf::of(&touches);
    for (i, other) in installed.iter().enumerate().filter(|(_, o)| o.on && o.id != own) {
        let winner = if i < position { other.id.clone() } else { own.clone() };
        let theirs = &other.touches;
        let replaced = set(&theirs.replaces);
        for path in touches.replaces.iter().filter(|p| replaced.contains(p.as_str())) {
            ctx.add(305, "luma.json", None, None, vec![("other", t(other.id.clone())), ("found", t(path.clone())), ("winner", t(winner.clone()))]);
        }
        // L318: one row of a table of surfaces, lamps, water or skies given by both, the first MAX_CLASHES by name.
        let their_rows = set(&theirs.rows);
        for row in touches.rows.iter().filter(|r| their_rows.contains(r.as_str())).take(MAX_CLASHES) {
            let (table, row) = row.split_once(SEP).unwrap_or((row.as_str(), ""));
            let row = row.trim_start_matches(SEP).replace(SEP, " ");
            ctx.add(318, "luma.json", None, None, vec![("other", t(other.id.clone())), ("target", t(table)), ("row", t(row)), ("winner", t(winner.clone()))]);
        }
        let mut clashes = Clashes { other: &other.id, winner: &winner, count: 0, past: None };
        // One cell changed by both; then what only one of them names by its row, the other changing every row's column
        // (a selector) or the whole table (`rows`).
        let their_cells = CellsOf::of(theirs);
        for (cell, parts) in touches.cells.iter().filter_map(|c| Some((c, cell_parts(c)?))) {
            if their_cells.changes(cell, parts) {
                clashes.add(ctx, parts.0, parts.1, "Clash.Column", Some(parts.2));
            }
        }
        if !own_cells.columns.is_empty() || !own_cells.tables.is_empty() {
            for (cell, parts) in theirs.cells.iter().filter_map(|c| Some((c, cell_parts(c)?))) {
                // Already said above when this mod names the cell, or every row of its column, itself.
                let said = own_cells.cells.contains(cell.as_str()) || (parts.1 == EVERY && own_cells.columns.contains(&(parts.0, parts.2)));
                if !said && own_cells.changes(cell, parts) {
                    clashes.add(ctx, parts.0, parts.1, "Clash.Column", Some(parts.2));
                }
            }
        }
        // L805: a function this mod replaces that a mod above it in the list replaces already; the game binds from the
        // top down, holds the higher mod's replacement and refuses this one, so this mod is off.
        if i < position {
            let bound = set(&theirs.functions);
            for f in touches.functions.iter().filter(|f| bound.contains(f.as_str())) {
                let (name, sig) = f.split_once(SEP).unwrap_or((f.as_str(), ""));
                let file = ctx.input.platforms.first().and_then(|p| super::code::entry_path(p)).unwrap_or_else(|| "luma.json".to_string());
                ctx.add(805, &file, None, None, vec![("other", t(other.id.clone())), ("found", t(name)), ("sig", t(sig))]);
            }
        }
        // Two mods adding one key: to one table, or (table-keys.md 13) to one zone's link group in any layers. The
        // higher mod's row stays (the applier's conflict fact). Rows added by place (`+n`) are not keys.
        let (added, removed, linked) = (set(&theirs.adds), set(&theirs.removes), set(&theirs.links));
        let same_table = touches.adds.iter().filter(|r| added.contains(r.as_str())).filter(|r| {
            let mut parts = r.split(SEP);
            let (table, first) = (parts.next().unwrap_or(""), parts.next().unwrap_or(""));
            !first.starts_with('+') && crate::link_group(table).is_none()
        });
        let crossed = touches.adds.iter().filter(|r| removed.contains(r.as_str())).chain(touches.removes.iter().filter(|r| added.contains(r.as_str())));
        for record in same_table.chain(touches.links.iter().filter(|k| linked.contains(k.as_str()))).chain(crossed) {
            let (table, row) = record.split_once(SEP).unwrap_or((record.as_str(), ""));
            clashes.add(ctx, table, row, "Clash.Row", None);
        }
        clashes.end(ctx);
    }
}

/// The shortest cycle of needs from `own` back to itself through the installed mods that are on, as the ids in order with
/// `own` first and last (`a -> b -> a`); None when there is none. Breadth first, each mod's needs in its own order, so
/// the same list always gives the same cycle.
fn need_cycle(own: &str, own_needs: &[String], installed: &[crate::Installed]) -> Option<Vec<String>> {
    use std::collections::{BTreeMap, VecDeque};
    let needs_of = |id: &str| installed.iter().find(|o| o.on && o.id == id && o.id != own).map(|o| o.needs.as_slice());
    // Each id reached, with the id it was reached from (`own` for its own needs).
    let mut from: BTreeMap<String, String> = BTreeMap::new();
    let mut queue: VecDeque<String> = VecDeque::new();
    for n in own_needs {
        if n != own && needs_of(n).is_some() && !from.contains_key(n) {
            from.insert(n.clone(), own.to_string());
            queue.push_back(n.clone());
        }
    }
    while let Some(id) = queue.pop_front() {
        for n in needs_of(&id).unwrap_or(&[]) {
            if n == own {
                let mut chain = vec![own.to_string(), id.clone()];
                let mut at = id.clone();
                while let Some(prev) = from.get(&at).filter(|p| p.as_str() != own) {
                    chain.insert(1, prev.clone());
                    at = prev.clone();
                }
                chain.push(own.to_string());
                return Some(chain);
            }
            if needs_of(n).is_some() && !from.contains_key(n) {
                from.insert(n.clone(), id.clone());
                queue.push_back(n.clone());
            }
        }
    }
    None
}
