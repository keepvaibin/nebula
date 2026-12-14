//! The rules, by block of codes. Each block reports every finding it can; none stops at the first.

mod after_start;
mod code;
pub(crate) mod container;
mod kit;
mod layers;
pub(crate) mod manifest;
mod mods;
mod patches;
pub(crate) mod tables;

pub use layers::{cooked_source, mergeable, IGNORED_TABLES, SOURCE_ENDINGS, WHERE};
pub use manifest::save_problem;
pub(crate) use patches::{cell_parts, whole_of, EVERY};

use crate::fingerprint::{around, Fingerprint};
use crate::json::{self, Pos};
use crate::source::{Mod, OpenError};
use crate::saved::{kept_at_start, Saved, NOT_CHECKED_AT_START};
use crate::{level_of, About, Arg, Finding, Input, NotChecked, Report};
use std::collections::BTreeMap;

pub(crate) struct Ctx<'i, 'a> {
    /// A `.lumas`'s own check (pack.rs): its top level is pack.json, media/ and mods/.
    pub pack: bool,
    pub input: &'i Input<'a>,
    pub m: Mod<'a>,
    pub mod_id: Option<String>,
    pub findings: Vec<Finding>,
    /// How many findings were given, the overlap notes aside (MAX_FINDINGS).
    pub said: usize,
    pub not_checked: BTreeMap<(u16, &'static str), u32>,
    /// `luma.json`, when it is JSON (its rules may still have found errors in it).
    pub manifest: Option<json::Value>,
    /// What the other blocks need from the manifest.
    pub facts: manifest::Facts,
    /// A start's check: the rules that read every entry's data do not run (their findings come from the kept report).
    pub start: bool,
}

/// The most findings one check gives beside the overlap notes (L305 and L404, which have their own): a file made of
/// faults would otherwise make a report larger than itself.
const MAX_FINDINGS: usize = 10_000;

pub(crate) fn t(text: impl Into<String>) -> Arg {
    Arg::Text(text.into())
}
pub(crate) fn p(id: &'static str) -> Arg {
    Arg::Phrase(id)
}

fn over_args(o: crate::budget::Over) -> Vec<(&'static str, Arg)> {
    vec![("what", p(o.resource.phrase())), ("max", t(o.limit.to_string()))]
}

impl<'i, 'a> Ctx<'i, 'a> {
    /// Adds a finding of `code` in `file`, at `at` (JSON line and column) and `pointer` when given.
    pub fn add(&mut self, code: u16, file: &str, at: Option<Pos>, pointer: Option<&str>, args: Vec<(&'static str, Arg)>) {
        if !crate::overlap_note(code) {
            if self.said == MAX_FINDINGS {
                self.said += 1;
                let most = crate::budget::Over { resource: crate::budget::Resource::Items, limit: MAX_FINDINGS as u64 };
                let file = self.m.shown.clone();
                self.push(808, &file, None, None, over_args(most));
            }
            if self.said > MAX_FINDINGS {
                return;
            }
            self.said += 1;
        }
        self.push(code, file, at, pointer, args);
    }

    fn push(&mut self, code: u16, file: &str, at: Option<Pos>, pointer: Option<&str>, args: Vec<(&'static str, Arg)>) {
        self.findings.push(Finding {
            code,
            level: level_of(code),
            mod_id: self.mod_id.clone(),
            file: file.to_string(),
            line: at.map(|p| p.line),
            column: at.map(|p| p.column),
            pointer: pointer.map(str::to_string),
            args,
        });
    }
    /// L808: what `file` asks for passes one check's budget, at a place in it when given.
    pub fn over(&mut self, file: &str, at: Option<Pos>, pointer: Option<&str>, o: crate::budget::Over) {
        self.add(808, file, at, pointer, over_args(o));
    }
    /// A rule not checked at one place because `because` (a phrase) is absent.
    pub fn not_checked(&mut self, code: u16, because: &'static str) {
        *self.not_checked.entry((code, because)).or_insert(0) += 1;
    }
    /// The game, borrowed from the input (not from the context, so findings can be added while it is held).
    pub fn game(&self) -> Option<&'a crate::Game<'a>> {
        self.input.game
    }
}

/// The report of a mod that could not be opened (L100, L101, L105), as `run` gives it.
pub(crate) fn not_opened(shown: String, error: OpenError) -> Report {
    let (code, args) = match error {
        OpenError::Zip(crate::zip::Problem::NotZip(why)) => (100, vec![("found", p(why))]),
        OpenError::Zip(crate::zip::Problem::MultiDisk) => (101, vec![("entry", t(shown.clone())), ("found", p("Zip.MultiDisk"))]),
        OpenError::Zip(crate::zip::Problem::TooManyEntries(n)) => (
            105,
            vec![("what", p("Limit.Entries")), ("found", t(n.to_string())), ("expected", t(crate::zip::MAX_ENTRIES.to_string()))],
        ),
        OpenError::Unreadable(why, detail) => (100, vec![("found", p(why)), ("detail", t(detail))]),
    };
    Report {
        findings: vec![Finding { code, level: level_of(code), mod_id: None, file: shown, line: None, column: None, pointer: None, args }],
        not_checked: Vec::new(),
        touches: Default::default(),
        validator: crate::VERSION,
        format: crate::FORMAT,
        about: None,
        fingerprint: None,
        full: true,
        tier: crate::Tier::Assets,
    }
}

pub(crate) fn run(input: &Input, start: Option<(&Saved, &str)>) -> Report {
    match Mod::open(&input.source) {
        Ok(m) => run_opened(input, m, start),
        Err((shown, error)) => not_opened(shown, error),
    }
}

/// Every rule on a mod already opened (a `.luma` inside a `.lumas` is opened from its stored bytes).
pub(crate) fn run_opened<'a>(input: &Input<'a>, mut m: Mod<'a>, start: Option<(&Saved, &str)>) -> Report {
    // One budget for the whole check (budget.rs): a selector or a schema that would run for hours is L808 instead.
    let _budget = crate::budget::scope(crate::budget::MOD_FILE);
    let mut report = Report {
        findings: Vec::new(),
        not_checked: Vec::new(),
        touches: Default::default(),
        validator: crate::VERSION,
        format: crate::FORMAT,
        about: None,
        fingerprint: None,
        full: true,
        tier: crate::Tier::Assets,
    };
    // A kept report is used only for the same files, checked by this validator against the same game and the same of
    // the other mods' scenario tables.
    let standing = start.filter(|(s, game)| s.validator == crate::VERSION && s.game == *game).and_then(|(s, _)| {
        let id = s.about.as_ref().map_or("", |a| a.id.as_str());
        let kept = Fingerprint::read(s.fingerprint.as_deref()?)?;
        Some((s, kept.stands_for(&mut m, &around(id, input.installed, input.position))?))
    });
    let (saved, kept_print) = standing.map_or((None, None), |(s, f)| (Some(s), Some(f)));
    let mut ctx = Ctx { input, m, mod_id: None, findings: Vec::new(), said: 0, not_checked: BTreeMap::new(), manifest: None, facts: Default::default(), start: saved.is_some(), pack: false };
    container::check(&mut ctx);
    manifest::check(&mut ctx);
    if ctx.manifest.is_some() {
        layers::check(&mut ctx);
        if saved.is_none() {
            patches::check(&mut ctx);
            tables::check(&mut ctx);
        }
        code::check(&mut ctx);
        kit::check(&mut ctx);
        if let Some(s) = saved {
            ctx.facts.touches = s.touches.clone();
        }
        mods::check(&mut ctx);
    }
    if let Some(s) = saved {
        ctx.findings.extend(s.findings.iter().filter(|f| kept_at_start(f)).cloned());
        for n in s.not_checked.iter().filter(|n| NOT_CHECKED_AT_START.contains(&n.code)) {
            *ctx.not_checked.entry((n.code, n.because)).or_insert(0) += n.places;
        }
    }
    // What a read stopped at the budget for: each entry once.
    for (name, o) in std::mem::take(&mut ctx.m.over) {
        ctx.over(&name, None, None, o);
    }
    let around_it = around(ctx.mod_id.as_deref().unwrap_or(""), input.installed, input.position);
    report.fingerprint = kept_print.or_else(|| Fingerprint::of(&mut ctx.m, around_it)).map(|f| f.text());
    report.full = saved.is_none();
    report.tier = tier(&ctx);
    report.about = about(&ctx);
    // Findings made before the id was known (container rules) carry it too once it is.
    if let Some(id) = &ctx.mod_id {
        for f in &mut ctx.findings {
            if f.mod_id.is_none() && f.code >= 107 {
                f.mod_id = Some(id.clone());
            }
        }
    }
    report.touches = std::mem::take(&mut ctx.facts.touches);
    report.findings = ctx.findings;
    report.not_checked = ctx.not_checked.into_iter().map(|((code, because), places)| NotChecked { code, because, places }).collect();
    report
}

/// The game folders whose files are pure assets (CONTRACT-M1-M2 4), in lowercase; a language folder may come first
/// (`usenglish/layoutdata/...`).
const ASSET_FOLDERS: [&str; 7] = ["audiores", "moviedata", "objectdata", "particledata", "layoutdata", "messagedata", "fontdata"];

/// Whether the mod brings only assets: no code, no library data, no table patches or merges, no previous-engine rows,
/// and every whole file it places is under an asset folder of the game. Read from the entry names and luma.json alone,
/// so it is known before the code is read.
pub(crate) fn assets_only(ctx: &Ctx) -> bool {
    if ctx.manifest.as_ref().is_some_and(|r| r.get("pre_standard").is_some() || r.get("code").is_some()) {
        return false;
    }
    ctx.m.items.iter().filter(|i| i.kind == crate::zip::EntryKind::File).all(|i| {
        let name = i.name.as_str();
        if name.starts_with("code/") || name.starts_with("kit/") {
            return false;
        }
        let parts: Vec<&str> = name.splitn(4, '/').collect();
        if parts.len() != 4 || parts[0] != "layers" {
            return true;
        }
        match parts[2] {
            "textures" | "assets" => true,
            "files" => {
                let lower = parts[3].to_lowercase();
                let mut folders = lower.split('/');
                let first = folders.next().unwrap_or("");
                let top = if crate::LANGUAGES.iter().any(|l| l.eq_ignore_ascii_case(first)) { folders.next().unwrap_or("") } else { first };
                // A table inside an asset folder is data all the same.
                ASSET_FOLDERS.contains(&top) && !lower.ends_with(".bcsv") && !lower.ends_with(".bcsv.json")
            }
            _ => false,
        }
    })
}

/// How far the mod reaches (CONTRACT-M1-M2 4).
fn tier(ctx: &Ctx) -> crate::Tier {
    if ctx.facts.native_imports {
        crate::Tier::Native
    } else if ctx.facts.entries_read > 0 || ctx.m.items.iter().any(|i| i.name.starts_with("code/") && !i.name.contains(".kit/")) {
        crate::Tier::Services
    } else if ctx.manifest.is_none() || assets_only(ctx) {
        crate::Tier::Assets
    } else {
        crate::Tier::Data
    }
}

/// The mod's id, version, conflicts, needs and takes_over ids, when luma.json gives them well formed.
fn about(ctx: &Ctx) -> Option<About> {
    let root = ctx.manifest.as_ref()?;
    let id = ctx.mod_id.clone()?;
    let version = crate::semver::Version::parse(root.get("version")?.as_str()?)?;
    let conflicts = root
        .get("conflicts")
        .map(|c| c.items().iter().filter_map(|x| Some(x.get("id")?.as_str()?.to_string())).collect())
        .unwrap_or_default();
    let needs = root
        .get("needs")
        .map(|c| c.items().iter().filter_map(|x| Some(x.get("id")?.as_str()?.to_string())).collect())
        .unwrap_or_default();
    let takes_over = root
        .get("takes_over")
        .map(|c| c.items().iter().filter_map(|x| Some(x.as_str()?.to_string())).collect())
        .unwrap_or_default();
    Some(About { id, version, conflicts, needs, takes_over })
}

/// A JSON pointer segment, escaped (RFC 6901).
pub(crate) fn seg(key: &str) -> String {
    key.replace('~', "~0").replace('/', "~1")
}

#[cfg(test)]
#[path = "limits_tests.rs"]
mod limits_tests;
