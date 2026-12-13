//! L311 to L318: the tables of surfaces, lamps, water and skies in a layer's `merge/NebulaData/` (tables.rs reads them).

use super::{p, t, Ctx};
use crate::json::Pos;
use crate::tables::{self, Kind, Nature, Read};
use crate::zip::EntryKind;
use crate::{Arg, Store};
use std::collections::{BTreeMap, BTreeSet};

const SEP: char = '\u{1f}';
/// The most bytes of one table: the game's own largest is a third of a megabyte.
const MAX_TABLE: u64 = 8 << 20;

/// Whether `file` is one of these tables or a model L317 names: what the kept report says of it stands at a start.
pub(crate) fn is_table(file: &str) -> bool {
    let mut parts = file.splitn(4, '/');
    parts.next() == Some("layers") && parts.next().is_some() && parts.next() == Some("merge") && parts.next().is_some_and(|rest| tables::kind_of(rest).is_some())
}

pub(crate) fn check(ctx: &mut Ctx) {
    let files: Vec<(String, String, String)> = ctx
        .m
        .items
        .iter()
        .filter(|i| i.kind == EntryKind::File)
        .filter_map(|i| {
            let mut parts = i.name.splitn(4, '/');
            (parts.next()? == "layers").then_some(())?;
            parts.next()?;
            Some((i.name.clone(), parts.next()?.to_string(), parts.next()?.to_string()))
        })
        .collect();
    let mut surfaces: BTreeSet<String> = BTreeSet::new();
    let mut rows: BTreeSet<String> = BTreeSet::new();
    let store = ctx.game().and_then(|g| g.store);
    for (name, part, path) in &files {
        let Some(kind) = tables::kind_of(path).filter(|_| part == "merge") else { continue };
        let Some(read) = read(ctx, name, kind) else { continue };
        for (line, column, now) in &read.old {
            let (why, expected) = now.map_or(("Rt.Gone", ""), |now| ("Rt.Becomes", now));
            let args = vec![("why", p(why)), ("name", t(column.replace(' ', "_"))), ("expected", t(expected))];
            ctx.add(316, name, Some(Pos { line: *line, column: 1 }), None, args);
        }
        for row in &read.rows {
            rows.insert(format!("{}{SEP}{}", tables::becomes_kind(kind).path(), tables::key(kind, row)));
            let only = if kind == Kind::OldMaterials { row.text("model") } else { row.text("only") };
            if matches!(kind, Kind::Materials | Kind::OldMaterials) {
                surfaces.insert(only.split('/').next().unwrap_or("").trim_end_matches('*').to_lowercase());
            }
        }
        match kind {
            Kind::Materials => natures(ctx, name, &read, store),
            Kind::Water => bodies(ctx, name, &read, store),
            _ => {}
        }
    }
    ctx.facts.touches.rows = rows.into_iter().collect();
    // L317: a model the mod brings, of which no row of its says what it is made of.
    for (name, part, path) in &files {
        let lower = path.to_lowercase();
        let Some(stem) = lower.strip_suffix(".bdl").or_else(|| lower.strip_suffix(".bmd")).filter(|_| part == "files") else { continue };
        let stem = stem.rsplit('/').next().unwrap_or(stem);
        match store {
            None => ctx.not_checked(317, "Missing.Store"),
            Some(store) if store.path(&lower).is_some() => {} // the game's own model, whose surfaces have rows
            Some(_) if surfaces.contains(stem) => {}
            Some(_) => ctx.add(317, name, None, None, vec![("found", t(stem))]),
        }
    }
}

fn read(ctx: &mut Ctx, name: &str, kind: Kind) -> Option<Read> {
    let index = ctx.m.index_of(name)?;
    let read = match ctx.m.get(index, MAX_TABLE) {
        Ok(bytes) => tables::read_bytes(kind, &bytes),
        Err(crate::source::ReadError::OverLimit) => {
            ctx.add(311, name, None, None, vec![("why", p("Patch.TooLarge"))]);
            return None;
        }
        Err(_) => return None, // L106 or L808
    };
    match read {
        Ok(read) => Some(read),
        Err(faults) => {
            for f in faults {
                let mut args: Vec<(&'static str, Arg)> = vec![("why", p(f.why))];
                args.extend(f.args.into_iter().map(|(n, text)| (n, t(text))));
                ctx.add(f.code, name, Some(Pos { line: f.line, column: f.column.unwrap_or(1) }), None, args);
            }
            None
        }
    }
}

/// L313 against the game: a surface the game's own table says is a leaf, a wing, cloth, skin, hair, fur or food is not made
/// metal or solid glass by a mod's row.
fn natures(ctx: &mut Ctx, name: &str, read: &Read, store: Option<&dyn Store>) {
    let game = store.and_then(|s| s.text(Kind::Materials.path())).and_then(|text| tables::read(Kind::Materials, &text).ok());
    let Some(game) = game else {
        ctx.not_checked(313, "Missing.Store");
        return;
    };
    let mut soft: BTreeMap<String, String> = BTreeMap::new();
    for row in &game.rows {
        let of = row.text("substance");
        if matches!(tables::substance(of), Some((Nature::Soft, _))) {
            for by in [row.text("signature"), row.text("only")].into_iter().filter(|k| !k.is_empty()) {
                soft.insert(by.to_lowercase(), of.to_string());
            }
        }
    }
    for row in &read.rows {
        let of = row.text("substance");
        if !matches!(tables::substance(of), Some((Nature::Metal | Nature::Solid, _))) {
            continue;
        }
        let keys = [row.text("only"), row.text("signature")];
        if let Some((key, was)) = keys.iter().filter(|k| !k.is_empty()).find_map(|k| Some((*k, soft.get(&k.to_lowercase())?))) {
            let args = vec![("why", p("Rt.Nature")), ("name", t(key)), ("found", t(of)), ("expected", t(was.clone()))];
            ctx.add(313, name, Some(Pos { line: row.line, column: 1 }), None, args);
        }
    }
}

/// Where the pak holds what a stage's bodies of fluid are, as the cook writes it.
pub(crate) fn bodies_path(stage: &str) -> String {
    format!("StageData/{stage}/FluidBodies.tsv")
}

/// L314 against the game: the body is one the stage has, and it is of water.
fn bodies(ctx: &mut Ctx, name: &str, read: &Read, store: Option<&dyn Store>) {
    let Some(store) = store else {
        ctx.not_checked(314, "Missing.Store");
        return;
    };
    let mut stages: BTreeMap<String, Option<Vec<(String, String)>>> = BTreeMap::new();
    for row in &read.rows {
        let (stage, body) = (row.text("stage"), row.text("body"));
        let has = stages.entry(stage.to_string()).or_insert_with(|| Some(bodies_of(&store.text(&bodies_path(stage))?)));
        let mut add = |why, found: &str| {
            let args = vec![("why", p(why)), ("stage", t(stage)), ("found", t(found))];
            ctx.add(314, name, Some(Pos { line: row.line, column: 1 }), None, args);
        };
        match has.iter().flatten().find(|(b, _)| b.eq_ignore_ascii_case(body)) {
            None => add("Rt.NoBody", body),
            Some((_, class)) if !class.eq_ignore_ascii_case("water") => add("Rt.NotWater", class),
            Some(_) => {}
        }
    }
}

/// Each body of a stage's FluidBodies.tsv, as `Kind` or `Kind:label`, and what fluid it is.
fn bodies_of(text: &str) -> Vec<(String, String)> {
    let mut lines = text.lines().filter(|l| !l.trim().is_empty() && !l.starts_with('#')).map(|l| l.split('\t').map(str::trim).collect::<Vec<_>>());
    let Some(head) = lines.next() else { return Vec::new() };
    let at = |name: &str| head.iter().position(|h| *h == name);
    let (Some(record), Some(kind), Some(label), Some(class)) = (at("record"), at("kind"), at("label"), at("class")) else { return Vec::new() };
    let mut out = Vec::new();
    for cells in lines.filter(|c| c.get(record) == Some(&"body")) {
        let cell = |k: usize| cells.get(k).copied().unwrap_or("");
        let name = match cell(label) {
            "" | "-" => cell(kind).to_string(),
            label => format!("{}:{label}", cell(kind)),
        };
        out.push((name, cell(class).to_string()));
    }
    out
}
