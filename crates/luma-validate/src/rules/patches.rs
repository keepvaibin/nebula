//! L400-L407: patches by key and by selector (luma.md 5.1).

use super::{p, seg, t, Ctx};
use crate::json::{self, Kind, Value};
use crate::{budget, column_hash, same_column, Arg, ColumnType, Table};
use std::collections::{HashMap, HashSet};
use std::rc::Rc;

pub const MAX_PATCH: u64 = 64 << 20;
const KEYS: [&str; 7] = ["patch", "key", "set", "add", "remove", "select", "rows"];
/// The key of a table whose rows are named by place (docs/modding/reference/table-keys.md).
const PLACE: &str = "#";
const MATCH_KINDS: [&str; 3] = ["equals", "prefix", "glob"];
/// The separator of key values in a row id (`Table::rows`, `Touches`).
pub const SEP: char = '\u{1f}';
/// In a cell's record (`Touches::cells`), the row of every row: what a selector gives a column when the game's rows are
/// not known. In a record of added rows (`Touches::adds`), the whole table (`rows`).
pub const EVERY: &str = "*";

/// A recorded cell's table, row and column.
pub fn cell_parts(cell: &str) -> Option<(&str, &str, &str)> {
    let (table, rest) = cell.split_once(SEP)?;
    let (row, column) = rest.rsplit_once(SEP)?;
    Some((table, row, column))
}

/// The table a record of added rows replaces whole, when it is one.
pub fn whole_of(added: &str) -> Option<&str> {
    added.split_once(SEP).filter(|(_, row)| *row == EVERY).map(|(table, _)| table)
}

/// A table's columns by name and by hash (`same_column`), each the first of its name: every cell of a patch asks.
struct Columns {
    by_name: HashMap<String, usize>,
    by_hash: HashMap<u32, usize>,
}

impl Columns {
    fn of(table: &Table) -> Columns {
        let (mut by_name, mut by_hash) = (HashMap::new(), HashMap::new());
        for (i, (name, _)) in table.columns.iter().enumerate() {
            by_name.entry(name.clone()).or_insert(i);
            if let Some(hash) = hash_of(name) {
                by_hash.entry(hash).or_insert(i);
            }
        }
        Columns { by_name, by_hash }
    }
    fn place(&self, name: &str) -> Option<usize> {
        let by_hash = hash_of(name).and_then(|h| self.by_hash.get(&h).copied());
        match (self.by_name.get(name).copied(), by_hash) {
            (Some(a), Some(b)) => Some(a.min(b)),
            (a, b) => a.or(b),
        }
    }
}

/// A column name's hash, or the one it is written as (`0x` and 8 hex digits).
fn hash_of(name: &str) -> Option<u32> {
    match name.strip_prefix("0x").filter(|h| h.len() == 8) {
        Some(hex) => u32::from_str_radix(hex, 16).ok(),
        None => Some(column_hash(name)),
    }
}

/// The bytes of a whole table a mod brings (`layers/<l>/files/...`), read by the rules that look into it; None when it
/// cannot be read (L106, L808) or is past what one table may be (L105, said here).
pub(crate) fn whole_table(ctx: &mut Ctx, name: &str) -> Option<Rc<Vec<u8>>> {
    let index = ctx.m.index_of(name)?;
    match ctx.m.get(index, MAX_PATCH) {
        Ok(bytes) => Some(bytes),
        Err(crate::source::ReadError::OverLimit) => {
            let (file, size) = (ctx.m.shown.clone(), ctx.m.items[index].size);
            ctx.add(105, &file, None, None, vec![
                ("what", p("Limit.FileSize")), ("entry", t(name)), ("found", t(size.to_string())), ("expected", t(MAX_PATCH.to_string())),
            ]);
            None
        }
        Err(_) => None,
    }
}

struct P<'c, 'i, 'a> {
    ctx: &'c mut Ctx<'i, 'a>,
    file: String,
}

impl P<'_, '_, '_> {
    fn at(&mut self, code: u16, v: &Value, ptr: &str, args: Vec<(&'static str, Arg)>) {
        let file = self.file.clone();
        self.ctx.add(code, &file, Some(v.pos), Some(ptr), args);
    }
    fn over(&mut self, v: &Value, ptr: &str, o: budget::Over) {
        let file = self.file.clone();
        self.ctx.over(&file, Some(v.pos), Some(ptr), o);
    }
    fn bad(&mut self, v: &Value, ptr: &str, why: &'static str, detail: impl Into<String>) {
        self.at(400, v, ptr, vec![("found", p(why)), ("detail", t(detail))]);
    }
}

/// A cell's value as text for row ids: strings as they are, numbers as written, a word given as
/// `{ "bytes": "<hex>" }` as its text when that is UTF-8 and `{bytes:<hex>}` when not (table-keys.md 5).
fn cell_text(v: &Value) -> Option<String> {
    match &v.kind {
        Kind::String(s) => Some(s.clone()),
        Kind::Number(_, text) => Some(text.clone()),
        Kind::Bool(b) => Some(if *b { "1".into() } else { "0".into() }),
        Kind::Object(_) => {
            let bytes = word_bytes(v)?;
            Some(match String::from_utf8(bytes) {
                Ok(text) => text,
                Err(e) => format!("{{bytes:{}}}", e.as_bytes().iter().map(|b| format!("{b:02x}")).collect::<String>()),
            })
        }
        _ => None,
    }
}

/// The bytes of `{ "bytes": "<hex>" }`: an even number of hex digits, nothing else in the object.
fn word_bytes(v: &Value) -> Option<Vec<u8>> {
    let members = v.members();
    if members.len() != 1 || members[0].key != "bytes" {
        return None;
    }
    let hex = members[0].value.as_str()?;
    if hex.len() % 2 != 0 || !hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return None;
    }
    (0..hex.len()).step_by(2).map(|i| u8::from_str_radix(&hex[i..i + 2], 16).ok()).collect()
}

/// Whether a value is the byte form (well made or not), to say so rather than call it the wrong kind.
fn is_byte_form(v: &Value) -> bool {
    v.is_object() && v.members().iter().any(|m| m.key == "bytes")
}

fn fits(v: &Value, column: ColumnType) -> bool {
    match column {
        ColumnType::Int { min, max } => v.as_i64().is_some_and(|n| n >= min && n <= max),
        ColumnType::Float => v.as_f64().is_some(),
        ColumnType::Text => v.as_str().is_some() || word_bytes(v).is_some(),
    }
}

pub(crate) fn check(ctx: &mut Ctx) {
    let names: Vec<String> = ctx
        .m
        .items
        .iter()
        .filter(|i| i.kind == crate::zip::EntryKind::File)
        .map(|i| i.name.clone())
        .filter(|n| n.split('/').nth(2) == Some("patches") && n.starts_with("layers/"))
        .collect();
    let mut parsed: Vec<(String, String, Value)> = Vec::new();
    for name in names {
        let target = name.splitn(4, '/').nth(3).unwrap_or("").to_string();
        let Some(target) = target.strip_suffix(".json").map(str::to_string) else {
            ctx.add(400, &name, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Patch.NotJson")), ("detail", t(""))]);
            continue;
        };
        let Some(index) = ctx.m.index_of(&name) else { continue };
        let bytes = match ctx.m.get(index, MAX_PATCH) {
            Ok(b) => b,
            Err(crate::source::ReadError::OverLimit) => {
                ctx.add(400, &name, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Patch.TooLarge")), ("detail", t(""))]);
                continue;
            }
            Err(_) => continue, // L106 or L808
        };
        let root = match json::parse_charged(&bytes) {
            Ok(v) => v,
            Err(e) => {
                ctx.add(400, &name, Some(e.pos), None, vec![("found", p(e.what)), ("detail", t(e.detail))]);
                continue;
            }
        };
        parsed.push((name, target, root));
    }
    // The scenario tables' cells first: they say which layers are on together (table-keys T-4).
    let mut own: Vec<crate::ScenarioCell> = Vec::new();
    if let Some(store) = ctx.game().and_then(|g| g.store) {
        own = new_scenario_tables(ctx, store);
        for (_, target, root) in &parsed {
            // A game galaxy's table, or another mod's new galaxy's (`@<id>/StageData/<g>Scenario/ScenarioData.bcsv`,
            // its source form too), which the cook's rule lets any mod patch from anywhere in the list.
            let galaxy = match target.strip_prefix('@') {
                Some(rest) => rest.split_once('/').and_then(|(_, path)| {
                    let lower = path.to_lowercase();
                    crate::scenario_table_galaxy(lower.strip_suffix(".json").unwrap_or(&lower))
                }),
                None => store.path(&target.to_lowercase()).and_then(|p| crate::scenario_table_galaxy(&p)),
            };
            let Some(galaxy) = galaxy else { continue };
            own.extend(scenario_cells(&galaxy, root));
        }
    }
    ctx.facts.touches.scenarios = own.iter().map(crate::ScenarioCell::kept).collect();
    // With the installed mods' that are on, lowest first: those below it, then this one, then those above it.
    // `position` says how many of all the installed are above; of those on, the ones among them (a mod off above it
    // moves nothing, M-103). The cook's rule orders them.
    let mod_id = ctx.mod_id.clone().unwrap_or_default();
    let all = ctx.input.installed;
    let above = ctx.input.position.unwrap_or(all.len()).min(all.len());
    let on = |m: &&crate::Installed| m.on && m.id != mod_id;
    let installed: Vec<&crate::Installed> = all.iter().filter(on).collect();
    let position = all[..above].iter().filter(on).count();
    let theirs = |m: &&crate::Installed| m.touches.scenarios.iter().filter_map(|c| crate::ScenarioCell::from_kept(c)).collect::<Vec<_>>();
    let mut lists: Vec<Vec<crate::ScenarioCell>> = installed[position..].iter().rev().map(theirs).collect();
    lists.push(own);
    lists.extend(installed[..position].iter().rev().map(theirs));
    ctx.facts.scenario_cells = crate::scenario_order(lists);
    // The placements of classes only code can make, from whole tables and from patches (references.md 3), with the
    // planets as this mod's files and patches leave the planet table.
    let planets = super::after_start::mod_planets(ctx, &parsed);
    let known = super::after_start::Known::of(ctx, &planets);
    super::after_start::whole_tables(ctx, &known);
    for (name, target, root) in parsed {
        super::after_start::patch(ctx, &known, &name, &target, &root);
        let mut pc = P { ctx, file: name };
        one(&mut pc, &root, &target);
    }
}

/// A new galaxy's own scenario table, brought whole (`files/StageData/<galaxy>Scenario/ScenarioData.bcsv`, or its source
/// form with `.json`; luma.md 5, `stagedata/**` may be new): every row's whole-number cells. A table at a path the
/// game has is L303's, not read here.
fn new_scenario_tables(ctx: &mut Ctx, store: &dyn crate::Store) -> Vec<crate::ScenarioCell> {
    let mut out = Vec::new();
    let names: Vec<String> = ctx.m.items.iter().filter(|i| i.kind == crate::zip::EntryKind::File).map(|i| i.name.clone()).collect();
    for name in names {
        let parts: Vec<&str> = name.splitn(4, '/').collect();
        if parts.len() != 4 || parts[0] != "layers" || parts[2] != "files" {
            continue;
        }
        let path = parts[3].strip_suffix(".json").unwrap_or(parts[3]).to_string();
        let lower = path.to_lowercase();
        let Some(galaxy) = crate::scenario_table_galaxy(&lower) else { continue };
        if store.path(&lower).is_some() {
            continue;
        }
        let Some(bytes) = whole_table(ctx, &name) else { continue };
        let Some(table) = store.read_table(&path, &bytes) else {
            ctx.not_checked(402, "Missing.NewScenarios");
            continue;
        };
        let (Some(rows), Some(number)) = (table.cells.as_ref(), table.columns.iter().position(|(c, _)| same_column(c, "ScenarioNo"))) else {
            ctx.not_checked(402, "Missing.NewScenarios");
            continue;
        };
        for row in rows {
            let Some(scenario) = row.get(number) else { continue };
            for (i, (column, _)) in table.columns.iter().enumerate().filter(|(i, _)| *i != number) {
                if let Some(value) = row.get(i).and_then(|v| v.parse::<i64>().ok()) {
                    out.push(crate::ScenarioCell { galaxy: galaxy.clone(), scenario: scenario.clone(), column: column.clone(), value, whole: true });
                }
            }
        }
    }
    out
}

/// The cells a patch of a galaxy's scenario table gives (`set` and `add`, by `ScenarioNo`), each a whole number.
fn scenario_cells(galaxy: &str, root: &Value) -> Vec<crate::ScenarioCell> {
    let mut out = Vec::new();
    let mut push = |scenario: Option<String>, values: &Value| {
        let Some(scenario) = scenario else { return };
        for m in values.members() {
            if same_column(&m.key, "ScenarioNo") {
                continue;
            }
            if let Some(value) = m.value.as_i64() {
                out.push(crate::ScenarioCell { galaxy: galaxy.to_string(), scenario: scenario.clone(), column: m.key.clone(), value, whole: false });
            }
        }
    };
    let number = |v: &Value| v.members().iter().find(|m| same_column(&m.key, "ScenarioNo")).and_then(|m| cell_text(&m.value));
    for entry in root.get("set").map(|s| s.items()).unwrap_or_default() {
        if let (Some(w), Some(values)) = (entry.get("where"), entry.get("values")) {
            push(number(w), values);
        }
    }
    for row in root.get("add").map(|a| a.items()).unwrap_or_default() {
        push(number(row), row);
    }
    out
}

/// A zone's layer sets, read once (the store path `own` names the zone in the game's case).
fn layer_sets(pc: &mut P, own: &str) -> Option<Vec<crate::LayerSet>> {
    let zone = own.split('/').nth(1)?.to_string();
    let key = zone.to_lowercase();
    if let Some(known) = pc.ctx.facts.layer_sets.get(&key) {
        return known.clone();
    }
    // Each zone looks at every mod's scenario cells once.
    if let Err(o) = budget::steps(pc.ctx.facts.scenario_cells.len() as u64) {
        let file = pc.file.clone();
        pc.ctx.over(&file, None, None, o);
        return None;
    }
    let sets = pc.ctx.game().and_then(|g| g.store).and_then(|s| crate::zone_layer_sets(s, &zone, &pc.ctx.facts.scenario_cells));
    pc.ctx.facts.layer_sets.insert(key, sets.clone());
    sets
}

/// A key added to a table of a link group (table-keys.md 13) must be new to the tables the game finds it among: for
/// `l_id` (placement, mapparts, childobj) every layer of the zone; for start and generalpos common and the layers
/// some scenario turns on together with this one. Both in the game and in this mod's own files. Recorded as touches,
/// for two mods adding one key (L404): the group with `*` for `l_id`; for start and generalpos the table's layer (all
/// 17 for common) and each scenario that turns it on (`@<galaxy>#<ScenarioNo>`), so two adds overlap exactly when
/// the game would meet both.
fn link_add(pc: &mut P, row: &Value, rp: &str, target: &str, id: &str) {
    let store = pc.ctx.game().and_then(|g| g.store);
    let own = store.and_then(|s| s.path(&target.to_lowercase())).unwrap_or_else(|| target.to_string());
    let Some(group) = crate::link_group(&own) else { return };
    let layer = crate::link_layer(&own).unwrap_or(0);
    // None: the whole group (l_id). Some(None): by scenario, but the store gave no scenario tables.
    let reach: Option<Option<Vec<crate::LayerSet>>> = crate::link_by_scenario(&own).then(|| layer_sets(pc, &own));
    if matches!(reach, Some(None)) {
        pc.ctx.not_checked(402, "Missing.Scenarios");
    }
    let together = |other: usize| crate::layers_meet(reach.is_some(), layer, other, reach.as_ref().and_then(|s| s.as_deref()));
    let mut there: Option<String> = None;
    if let Some(store) = store {
        for other in crate::link_paths(&own) {
            if !together(crate::link_layer(&other).unwrap_or(0)) {
                continue;
            }
            let read = || {
                let path = store.path(&other)?;
                let rows = store.table(&path).and_then(|tb| tb.rows).unwrap_or_default();
                Some((path, Rc::new(rows)))
            };
            if let Some((game_path, rows)) = pc.ctx.facts.group_rows.entry(other.clone()).or_insert_with(read) {
                if rows.contains(id) {
                    there = Some(game_path.clone());
                    break;
                }
            }
        }
    }
    let key = format!("{group}{SEP}{id}");
    if there.is_none() {
        there = pc.ctx.facts.link_targets.get(&key).and_then(|ts| ts.iter().find(|t| !t.eq_ignore_ascii_case(&own) && together(crate::link_layer(t).unwrap_or(0))).cloned());
    }
    let targets = pc.ctx.facts.link_targets.entry(key.clone()).or_default();
    if !targets.iter().any(|t| t.eq_ignore_ascii_case(&own)) {
        targets.push(own.clone());
    }
    if let Some(there) = there {
        pc.at(402, row, rp, vec![("why", p("Patch.KeyInGroup")), ("row", t(id.replace(SEP, ", "))), ("where", t(there))]);
    }
    let in_layer = |l: &str| format!("{}{SEP}{id}", group.replacen("/*/", &format!("/{l}/"), 1));
    let links = &mut pc.ctx.facts.touches.links;
    match &reach {
        None => links.push(key),
        Some(sets) => {
            if layer == 0 {
                links.extend(crate::LINK_LAYERS.iter().map(|l| in_layer(l)));
            } else {
                links.push(in_layer(crate::LINK_LAYERS[layer]));
                for s in sets.iter().flatten().filter(|s| s.layers >> layer & 1 == 1) {
                    links.push(in_layer(&format!("@{}#{}", s.galaxy, s.scenario)));
                }
            }
            if sets.is_none() {
                links.push(key);
            }
        }
    }
}

/// A patch of a game layout by pane name (docs/modding/how-tos/adding-screens-and-fonts.md): `{"patch": 1, "panes": {"<pane>":
/// {...}}}`. Its panes and their fields are checked by the cook against the layout the game start patches
/// (overlay_patches), which names a patch that cannot apply in the store's left-out file; here the file's form and that
/// the game has the layout.
fn layout(pc: &mut P, root: &Value, target: &str) {
    for m in root.members() {
        if m.key != "patch" && m.key != "panes" {
            let file = pc.file.clone();
            pc.ctx.add(400, &file, Some(m.key_pos), Some(&format!("/{}", seg(&m.key))), vec![("found", p("Patch.UnknownKey")), ("detail", t(m.key.clone()))]);
        }
    }
    match root.get("patch") {
        None => pc.bad(root, "", "Patch.NoVersion", ""),
        Some(v) if v.as_i64() != Some(1) => pc.bad(v, "/patch", "Patch.Version", cell_text(v).unwrap_or_default()),
        _ => {}
    }
    match root.get("panes") {
        None => pc.bad(root, "", "Patch.NoPanes", ""),
        Some(v) if !v.is_object() => pc.bad(v, "/panes", "Patch.PanesShape", ""),
        _ => {}
    }
    if let Some(store) = pc.ctx.game().and_then(|g| g.store) {
        if store.path(&target.to_lowercase()).is_none() {
            let file = pc.file.clone();
            pc.ctx.add(302, &file, None, None, vec![("found", t(target))]);
        }
    }
}

fn one(pc: &mut P, root: &Value, target: &str) {
    if !root.is_object() {
        pc.bad(root, "", "Patch.NotObject", "");
        return;
    }
    if !target.starts_with('@') && target.to_ascii_lowercase().ends_with(".brlyt") {
        layout(pc, root, target);
        return;
    }
    for m in root.members() {
        if !KEYS.contains(&m.key.as_str()) {
            let file = pc.file.clone();
            pc.ctx.add(400, &file, Some(m.key_pos), Some(&format!("/{}", seg(&m.key))), vec![("found", p("Patch.UnknownKey")), ("detail", t(m.key.clone()))]);
        }
    }
    match root.get("patch") {
        None => pc.bad(root, "", "Patch.NoVersion", ""),
        Some(v) if v.as_i64() != Some(1) => pc.bad(v, "/patch", "Patch.Version", cell_text(v).unwrap_or_default()),
        _ => {}
    }
    let mut key: Vec<String> = Vec::new();
    match root.get("key") {
        None => pc.bad(root, "", "Patch.NoKey", ""),
        Some(v) => {
            let ok = v.is_array() && (1..=8).contains(&v.items().len()) && v.items().iter().all(|k| k.as_str().is_some_and(|s| !s.is_empty()));
            if ok {
                key = v.items().iter().filter_map(|k| k.as_str().map(str::to_string)).collect();
            } else {
                pc.bad(v, "/key", "Patch.KeyShape", "");
            }
        }
    }

    // Another mod's file: `patches/@<id>/<mod path>.json`; the mod must be a need.
    if let Some(rest) = target.strip_prefix('@') {
        let other = rest.split('/').next().unwrap_or("");
        if !pc.ctx.facts.needs.iter().any(|(id, _)| id == other) {
            let file = pc.file.clone();
            pc.ctx.add(405, &file, None, None, vec![("target", t(rest.split_once('/').map_or("", |x| x.1))), ("other", t(other))]);
        }
    }
    let table: Option<Table> = if target.starts_with('@') {
        // Another mod's file: its rows are that mod's, known at load (3.11), not at import.
        pc.ctx.not_checked(401, "Missing.OtherModRows");
        None
    } else {
        match pc.ctx.game().and_then(|g| g.store) {
            None => {
                for code in [401, 402, 403, 406] {
                    pc.ctx.not_checked(code, "Missing.Store");
                }
                None
            }
            Some(store) => match store.path(&target.to_lowercase()) {
                None => {
                    let file = pc.file.clone();
                    pc.ctx.add(302, &file, None, None, vec![("found", t(target))]);
                    return;
                }
                Some(game_path) => match store.table(&game_path) {
                    None => {
                        pc.bad(root, "", "Patch.NoRows", game_path);
                        return;
                    }
                    Some(table) => {
                        if !key.is_empty() && key != table.key {
                            if let Some(v) = root.get("key") {
                                pc.at(401, v, "/key", vec![("target", t(game_path)), ("expected", t(table.key.join(", "))), ("found", t(key.join(", ")))]);
                            }
                        }
                        Some(table)
                    }
                },
            },
        }
    };
    // A table matched without case compares keys folded to lowercase, and records them so (two mods setting one row
    // in different case then overlap, as they do in the game).
    let case_insensitive = table.as_ref().is_some_and(|tb| tb.case_insensitive);
    let folded: Option<HashSet<String>> = if case_insensitive {
        table.as_ref().and_then(|tb| tb.rows.as_ref()).map(|r| r.iter().map(|s| s.to_lowercase()).collect())
    } else {
        None
    };
    let rows = if case_insensitive { folded.as_ref() } else { table.as_ref().and_then(|tb| tb.rows.as_ref()) };
    if table.is_some() && rows.is_none() {
        pc.ctx.not_checked(402, "Missing.Rows");
    }
    let places = table.as_ref().map(Columns::of);
    let column = |name: &str| places.as_ref().and_then(|c| c.place(name)).and_then(|i| table.as_ref().map(|tb| tb.columns[i].1));
    let by_place = key == [PLACE];
    let repeated = |id: &str| table.as_ref().and_then(|tb| tb.repeated.get(id).copied());
    let row_id = |obj: &Value| -> Option<String> {
        let mut parts = Vec::new();
        for k in &key {
            parts.push(cell_text(obj.get(k)?)?);
        }
        let id = parts.join(&SEP.to_string());
        Some(if case_insensitive { id.to_lowercase() } else { id })
    };

    // Touches compare paths in lower case; messages show the path as the mod writes it.
    let target_shown = target.to_lowercase();
    // Values against the column types (L403), every column named existing.
    // A stage's placement row may give its object's arguments by name, an object (docs/modding/how-tos/placing-objects-in-stages.md
    // section 1): the cook turns them into Obj_arg0-7 from the game's placement facts and refuses a name the object
    // lacks (L804).
    let placement = target.to_ascii_lowercase().contains("/jmp/");
    let check_value = |pc: &mut P, m: &json::Member, vp: &str| {
        if table.is_none() {
            return;
        }
        if placement && m.key == "args" {
            if !m.value.is_object() {
                pc.bad(&m.value, vp, "Patch.ArgsShape", "");
            }
            return;
        }
        {
            let vp = vp.to_string();
            match column(&m.key) {
                None => pc.at(403, &m.value, &vp, vec![("why", p("Patch.NoSuchColumn")), ("column", t(m.key.clone())), ("target", t(target.to_string()))]),
                Some(_) if is_byte_form(&m.value) && word_bytes(&m.value).is_none() => {
                    pc.at(403, &m.value, &vp, vec![("why", p("Patch.BytesShape")), ("column", t(m.key.clone()))]);
                }
                Some(ty) if !fits(&m.value, ty) => {
                    let found = match &m.value.kind {
                        crate::json::Kind::String(s) => t(format!("\"{s}\"")),
                        _ => cell_text(&m.value).map(t).unwrap_or_else(|| p(m.value.type_phrase())),
                    };
                    let mut args = vec![("why", p("Patch.ValueType")), ("column", t(m.key.clone())), ("found", found)];
                    match ty {
                        ColumnType::Int { min, max } => {
                            args.push(("expected", p("Column.Int")));
                            args.push(("min", t(min.to_string())));
                            args.push(("max", t(max.to_string())));
                        }
                        ColumnType::Float => args.push(("expected", p("Column.Float"))),
                        ColumnType::Text => args.push(("expected", p("Column.Text"))),
                    }
                    pc.at(403, &m.value, &vp, args);
                }
                Some(_) => {}
            }
        }
    };
    let check_values = |pc: &mut P, values: &Value, ptr: &str| {
        for m in values.members() {
            check_value(pc, m, &format!("{ptr}/{}", seg(&m.key)));
        }
    };
    // A key's values: `#` a place (0 or more), others as their column holds them; without the game, a value that
    // names no row (an array, null, a malformed "bytes") is still wrong. False when one is wrong (it is named).
    let check_key = |pc: &mut P, obj: &Value, ptr: &str| -> bool {
        let mut ok = true;
        for m in obj.members() {
            let vp = format!("{ptr}/{}", seg(&m.key));
            if m.key == PLACE {
                if !m.value.as_i64().is_some_and(|n| n >= 0) {
                    pc.at(403, &m.value, &vp, vec![("why", p("Patch.KeyValue")), ("column", t(m.key.clone()))]);
                    ok = false;
                }
            } else if is_byte_form(&m.value) && word_bytes(&m.value).is_none() {
                pc.at(403, &m.value, &vp, vec![("why", p("Patch.BytesShape")), ("column", t(m.key.clone()))]);
                ok = false;
            } else if cell_text(&m.value).is_none() {
                pc.at(403, &m.value, &vp, vec![("why", p("Patch.KeyValue")), ("column", t(m.key.clone()))]);
                ok = false;
            } else if column(&m.key).is_some_and(|ty| !fits(&m.value, ty)) || (table.is_some() && column(&m.key).is_none()) {
                check_value(pc, m, &vp);
                ok = false;
            }
        }
        ok
    };

    if let Some(set) = root.get("set") {
        if !set.is_array() {
            pc.bad(set, "/set", "Patch.NotArray", "set");
        }
        for (i, entry) in set.items().iter().enumerate() {
            let ep = format!("/set/{i}");
            let (Some(w), Some(values)) = (entry.get("where"), entry.get("values")) else {
                pc.bad(entry, &ep, "Patch.SetShape", "");
                continue;
            };
            if entry.members().len() != 2 || !w.is_object() || !values.is_object() || values.members().is_empty() {
                pc.bad(entry, &ep, "Patch.SetShape", "");
                continue;
            }
            let names: Vec<&str> = w.members().iter().map(|m| m.key.as_str()).collect();
            if names != key.iter().map(String::as_str).collect::<Vec<_>>() {
                pc.bad(w, &format!("{ep}/where"), "Patch.WhereNotKey", key.join(", "));
                continue;
            }
            if !check_key(pc, w, &format!("{ep}/where")) {
                check_values(pc, values, &format!("{ep}/values"));
                continue;
            }
            let id = row_id(w);
            if let (Some(rows), Some(id)) = (rows, &id) {
                if !rows.contains(id) {
                    let why = if by_place { "Patch.PlaceNotFound" } else { "Patch.RowNotFound" };
                    pc.at(402, w, &format!("{ep}/where"), vec![("why", p(why)), ("row", t(id.replace(SEP, ", "))), ("count", t(rows.len().to_string()))]);
                } else if let Some(n) = repeated(id) {
                    pc.at(402, w, &format!("{ep}/where"), vec![("why", p("Patch.KeyRepeated")), ("row", t(id.replace(SEP, ", "))), ("count", t(n.to_string()))]);
                }
            }
            check_values(pc, values, &format!("{ep}/values"));
            if let Some(id) = id {
                for m in values.members() {
                    pc.ctx.facts.touches.cells.push(format!("{target_shown}{SEP}{id}{SEP}{}", m.key));
                }
            }
        }
    }
    if let Some(add) = root.get("add") {
        if !add.is_array() {
            pc.bad(add, "/add", "Patch.NotArray", "add");
        }
        let mut added = std::collections::HashSet::new();
        for (i, row) in add.items().iter().enumerate() {
            let rp = format!("/add/{i}");
            if !row.is_object() {
                pc.bad(row, &rp, "Patch.RowShape", "");
                continue;
            }
            if by_place {
                // A row added to a table named by place goes at the end (table-keys.md 3): it has no key to give.
                check_values(pc, row, &rp);
                pc.ctx.facts.touches.adds.push(format!("{target_shown}{SEP}+{i}"));
                continue;
            }
            if key.iter().any(|k| row.get(k).is_none()) {
                pc.bad(row, &rp, "Patch.AddNoKey", key.join(", "));
                continue;
            }
            let key_only = Value { pos: row.pos, kind: json::Kind::Object(row.members().iter().filter(|m| key.contains(&m.key)).cloned().collect()) };
            if !check_key(pc, &key_only, &rp) {
                continue;
            }
            let Some(id) = row_id(row) else { continue };
            // The game's row, or one of this patch.
            if !added.insert(id.clone()) || rows.is_some_and(|rows| rows.contains(&id)) {
                pc.at(402, row, &rp, vec![("why", p("Patch.RowExists")), ("row", t(id.replace(SEP, ", ")))]);
            } else {
                link_add(pc, row, &rp, target, &id);
            }
            check_values(pc, row, &rp);
            pc.ctx.facts.touches.adds.push(format!("{target_shown}{SEP}{id}"));
        }
    }
    if let Some(remove) = root.get("remove") {
        if !remove.is_array() {
            pc.bad(remove, "/remove", "Patch.NotArray", "remove");
        }
        for (i, row) in remove.items().iter().enumerate() {
            let rp = format!("/remove/{i}");
            if by_place {
                pc.at(402, row, &rp, vec![("why", p("Patch.RemoveByPlace")), ("row", t("")), ("count", t(""))]);
                continue;
            }
            let names: Vec<&str> = row.members().iter().map(|m| m.key.as_str()).collect();
            if names != key.iter().map(String::as_str).collect::<Vec<_>>() {
                pc.bad(row, &rp, "Patch.WhereNotKey", key.join(", "));
                continue;
            }
            if !check_key(pc, row, &rp) {
                continue;
            }
            let Some(id) = row_id(row) else { continue };
            if rows.is_some_and(|rows| !rows.contains(&id)) {
                pc.at(402, row, &rp, vec![("why", p("Patch.RowNotFound")), ("row", t(id.replace(SEP, ", ")))]);
            } else if let Some(n) = repeated(&id) {
                pc.at(402, row, &rp, vec![("why", p("Patch.KeyRepeated")), ("row", t(id.replace(SEP, ", "))), ("count", t(n.to_string()))]);
            }
            pc.ctx.facts.touches.removes.push(format!("{target_shown}{SEP}{id}"));
        }
    }
    if let Some(whole) = root.get("rows") {
        if !whole.is_array() {
            pc.bad(whole, "/rows", "Patch.NotArray", "rows");
        } else if table.is_some() && !by_place {
            pc.at(402, whole, "/rows", vec![("why", p("Patch.RowsNotByPlace")), ("row", t("")), ("count", t(""))]);
        }
        for (i, row) in whole.items().iter().enumerate() {
            let rp = format!("/rows/{i}");
            if !row.is_object() {
                pc.bad(row, &rp, "Patch.RowShape", "");
                continue;
            }
            check_values(pc, row, &rp);
        }
        pc.ctx.facts.touches.adds.push(format!("{target_shown}{SEP}{EVERY}"));
    }
    if let Some(select) = root.get("select") {
        if !select.is_array() {
            pc.bad(select, "/select", "Patch.NotArray", "select");
        }
        for (i, entry) in select.items().iter().enumerate() {
            let ep = format!("/select/{i}");
            let (Some(m), Some(values)) = (entry.get("match"), entry.get("values")) else {
                pc.bad(entry, &ep, "Patch.SelectShape", "");
                continue;
            };
            if entry.members().len() != 2 || !m.is_object() || m.members().is_empty() || !values.is_object() || values.members().is_empty() {
                pc.bad(entry, &ep, "Patch.SelectShape", "");
                continue;
            }
            for c in m.members() {
                let cp = format!("{ep}/match/{}", seg(&c.key));
                let one = c.value.members();
                let shape_ok = one.len() == 1 && cell_text(&one[0].value).is_some();
                if !shape_ok || !MATCH_KINDS.contains(&one[0].key.as_str()) {
                    pc.at(406, &c.value, &cp, vec![("why", p("Select.MatchKind")), ("column", t(c.key.clone()))]);
                } else if one[0].key == "glob" && one[0].value.as_str().is_none() {
                    pc.at(406, &c.value, &cp, vec![("why", p("Select.GlobNotText")), ("column", t(c.key.clone()))]);
                }
                if table.is_some() && column(&c.key).is_none() {
                    pc.at(406, &c.value, &cp, vec![("why", p("Select.NoSuchColumn")), ("column", t(c.key.clone()))]);
                }
            }
            check_values(pc, values, &format!("{ep}/values"));
        }
        selected(pc, root, select, target, &target_shown, table.as_ref(), places.as_ref());
    }
}

/// How one column of a selector is matched, its number (an `equals` compares numbers too) read once.
struct Test<'v> {
    at: usize,
    kind: &'v str,
    text: String,
    number: Option<f64>,
}

impl Test<'_> {
    fn hits(&self, row: &[String]) -> Result<bool, budget::Over> {
        let cell = row.get(self.at).map(String::as_str).unwrap_or("");
        Ok(match self.kind {
            "equals" => cell == self.text || self.number.zip(cell.parse::<f64>().ok()).is_some_and(|(a, b)| (a - b).abs() < 1e-4),
            "prefix" => cell.starts_with(&self.text),
            // The applier's one match (budget::glob, M-167): it compares bytes, a selector being UTF-8.
            _ => budget::glob(self.text.as_bytes(), cell.as_bytes())?,
        })
    }
}

/// What each selector matches of the game's rows (and of the rows this patch adds). One that matches nothing is L407
/// now; at load the applier counts again over every mod's changes (3.11, its Selected fact). Each row it matches is
/// recorded with the columns it changes, as a `set` of that row is, so another mod changing the same cell is named
/// (L404, M-11). Without the game's values it waits for the load, and every row of its columns is recorded.
fn selected(pc: &mut P, root: &Value, select: &Value, target: &str, target_shown: &str, table: Option<&Table>, places: Option<&Columns>) {
    let cells = table.and_then(|tb| tb.cells.as_ref().map(|c| (tb, c))).zip(places);
    let Some(((tb, game_rows), places)) = cells else {
        if select.items().iter().any(|entry| entry.get("match").is_some()) {
            pc.ctx.not_checked(407, "Missing.Load");
        }
        for entry in select.items().iter().filter(|entry| entry.get("match").is_some()) {
            for m in entry.get("values").map(|v| v.members()).unwrap_or_default() {
                pc.ctx.facts.touches.cells.push(format!("{target_shown}{SEP}{EVERY}{SEP}{}", m.key));
            }
        }
        return;
    };
    let added: &[Value] = root.get("add").map(|a| a.items()).unwrap_or_default();
    // The rows this patch adds, as the game's are: made once for every selector. Each is a step a column and a step
    // a value it gives.
    let mut added_rows: Vec<Vec<String>> = Vec::with_capacity(added.len());
    for row in added {
        if let Err(o) = budget::steps((tb.columns.len() + row.members().len()) as u64).and_then(|()| budget::bytes((tb.columns.len() * std::mem::size_of::<String>()) as u64)) {
            pc.over(root, "/add", o);
            return;
        }
        let mut made = vec![String::new(); tb.columns.len()];
        // The first value that names a column is its (a later one of another spelling is the same column twice).
        for m in row.members().iter().rev() {
            if let (Some(at), Some(text)) = (places.place(&m.key), cell_text(&m.value)) {
                made[at] = text;
            }
        }
        added_rows.push(made);
    }
    // A game row's id, as a `set` names it: its place, or its key's values.
    let key_at: Vec<Option<usize>> = tb.key.iter().map(|k| places.place(k)).collect();
    let id_of = |place: usize, row: &[String]| -> Option<String> {
        if tb.key == [PLACE] {
            return Some(place.to_string());
        }
        let parts: Option<Vec<&str>> = key_at.iter().map(|at| row.get((*at)?).map(String::as_str)).collect();
        let id = parts?.join(&SEP.to_string());
        Some(if tb.case_insensitive { id.to_lowercase() } else { id })
    };
    for (i, entry) in select.items().iter().enumerate() {
        let Some(m) = entry.get("match") else { continue };
        let mp = format!("/select/{i}/match");
        let mut tests: Vec<Test> = Vec::new();
        for c in m.members() {
            let (Some(at), [only]) = (places.place(&c.key), c.value.members()) else { continue };
            let Some(text) = cell_text(&only.value) else { continue };
            tests.push(Test { at, kind: &only.key, number: text.parse().ok(), text });
        }
        if tests.len() != m.members().len() {
            continue; // L406 named it
        }
        let columns: Vec<&str> = entry.get("values").map(|v| v.members()).unwrap_or_default().iter().map(|m| m.key.as_str()).collect();
        // A step a row and test, charged before any is looked at: the applier would meet the same at every start.
        let rows = (game_rows.len() + added_rows.len()) as u64;
        if let Err(o) = budget::steps(rows.saturating_mul(tests.len().max(1) as u64)) {
            pc.over(m, &mp, o);
            return;
        }
        let mut found = false;
        for (place, row) in game_rows.iter().chain(&added_rows).enumerate() {
            let mut hit = true;
            for test in &tests {
                match test.hits(row) {
                    Ok(true) => {}
                    Ok(false) => hit = false,
                    Err(o) => {
                        pc.over(m, &mp, o);
                        return;
                    }
                }
                if !hit {
                    break;
                }
            }
            found |= hit;
            // A row this patch adds is recorded as added.
            if !hit || place >= game_rows.len() {
                continue;
            }
            let Some(id) = id_of(place, row) else { continue };
            for column in &columns {
                let cell = format!("{target_shown}{SEP}{id}{SEP}{column}");
                if let Err(o) = budget::bytes((cell.len() + std::mem::size_of::<String>()) as u64) {
                    pc.over(m, &mp, o);
                    return;
                }
                pc.ctx.facts.touches.cells.push(cell);
            }
        }
        if !found {
            pc.at(407, m, &mp, vec![("target", t(target.to_string()))]);
        }
    }
}
