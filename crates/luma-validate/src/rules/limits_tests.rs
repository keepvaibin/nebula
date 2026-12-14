//! The budget's overruns, each with a budget small enough to reach: what a rule reads is charged before it is taken, and
//! past it the mod is refused (L808) with the file named.

use super::*;
use crate::budget::{scope, Limits, MOD_FILE};
use crate::{ColumnType, Game, Source, Store, Table};

struct One;
impl Store for One {
    fn path(&self, lower: &str) -> Option<String> {
        (lower == "stage/table.bcsv").then(|| lower.to_string())
    }
    fn table(&self, _: &str) -> Option<Table> {
        Some(Table {
            key: vec!["name".into()],
            columns: vec![("name".into(), ColumnType::Text), ("count".into(), ColumnType::Float)],
            rows: Some((0..1000).map(|i| format!("R{i}")).collect()),
            cells: Some((0..1000).map(|i| vec![format!("R{i}"), i.to_string()]).collect()),
            ..Default::default()
        })
    }
    fn may_be_new(&self, _: &str) -> bool {
        false
    }
}

struct Folder(std::path::PathBuf);
impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// The patch rules on a mod of one patch, under `limits`: the findings, and how many cells were recorded.
fn patched(test: &str, patch: &str, limits: Limits) -> (Vec<Finding>, usize) {
    let at = Folder(std::env::temp_dir().join(format!("luma-validate-limits-{}-{test}", std::process::id())));
    let _ = std::fs::remove_dir_all(&at.0);
    let folder = at.0.join("layers/base/patches/stage");
    std::fs::create_dir_all(&folder).unwrap();
    std::fs::write(folder.join("table.bcsv.json"), patch).unwrap();
    let store = One;
    let game = Game { nebula: crate::semver::Version::parse("2.0.0").unwrap(), region: None, extra_languages: &[], names: None, device_features: None, store: Some(&store) };
    let input = Input { source: Source::Folder(&at.0), game: Some(&game), installed: &[], platforms: &[], options: None, position: None };
    let m = Mod::open(&input.source).map_err(|(_, _)| "opens").unwrap();
    let mut ctx = Ctx { input: &input, m, mod_id: None, findings: Vec::new(), said: 0, not_checked: BTreeMap::new(), manifest: None, facts: Default::default(), start: false, pack: false };
    let _scope = scope(limits);
    patches::check(&mut ctx);
    for (name, o) in std::mem::take(&mut ctx.m.over) {
        ctx.over(&name, None, None, o);
    }
    (ctx.findings, ctx.facts.touches.cells.len())
}

const FILE: &str = "layers/base/patches/stage/table.bcsv.json";

fn selectors(count: usize) -> String {
    let one = r#"{"match": {"name": {"prefix": "R"}}, "values": {"count": 1}}"#;
    format!(r#"{{"patch": 1, "key": ["name"], "select": [{}]}}"#, vec![one; count].join(","))
}

/// Every row a selector is tried on is a step (M-4).
#[test]
fn rows_tried_are_steps() {
    let (findings, cells) = patched("steps", &selectors(10), Limits { steps: 10_100, ..MOD_FILE });
    assert!(findings.is_empty() && cells == 10_000, "{findings:?}, {cells}");
    let (findings, cells) = patched("steps", &selectors(10), Limits { steps: 9_900, ..MOD_FILE });
    assert_eq!(findings.iter().map(|f| (f.code, f.file.as_str(), f.args[0].1.clone())).collect::<Vec<_>>(), [(808, FILE, p("Budget.Steps"))]);
    assert_eq!(cells, 9_000, "the selector past the budget is not run");
}

/// Every byte held is charged before it is taken: the file's own, its values', and what its selectors record (M-3).
#[test]
fn bytes_held_are_charged() {
    let patch = selectors(10);
    let over = |limit: u64| patched("bytes", &patch, Limits { bytes: limit, ..MOD_FILE }).0;
    // The file itself does not fit: it is not read.
    let found = over(patch.len() as u64 - 1);
    assert_eq!(found.iter().map(|f| (f.code, f.file.as_str(), f.args[0].1.clone())).collect::<Vec<_>>(), [(808, FILE, p("Budget.Bytes"))]);
    // The file fits, its values do not.
    let found = over(patch.len() as u64 + 100);
    assert_eq!(found.iter().map(|f| (f.code, f.file.as_str(), f.args[0].1.clone())).collect::<Vec<_>>(), [(400, FILE, p("Json.TooMuch"))]);
    // Its values fit, what it records does not.
    let found = over(400_000);
    assert_eq!(found.iter().map(|f| (f.code, f.file.as_str(), f.args[0].1.clone())).collect::<Vec<_>>(), [(808, FILE, p("Budget.Bytes"))]);
    assert!(over(MOD_FILE.bytes).is_empty());
}

/// A file made of faults gives 10,000 findings and the one that says there are more, not one a fault.
#[test]
fn findings_have_a_most() {
    let bad = r#"{"where": {"name": "none"}, "values": {"count": 1}}"#;
    let patch = format!(r#"{{"patch": 1, "key": ["name"], "set": [{}]}}"#, vec![bad; MAX_FINDINGS + 500].join(","));
    let (findings, _) = patched("findings", &patch, MOD_FILE);
    assert_eq!(findings.len(), MAX_FINDINGS + 1);
    assert!(findings[..MAX_FINDINGS].iter().all(|f| f.code == 402));
    assert_eq!((findings[MAX_FINDINGS].code, findings[MAX_FINDINGS].args[0].1.clone()), (808, p("Budget.Items")));
}
