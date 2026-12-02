//! The cook's charges against its thread's budget (luma_validate::budget, the validator's own): a cook of one file runs
//! under one budget (`scope`), archives inside it charge the same (M-158), and an overrun is the file's refusal,
//! Cook.Budget, said in the player's language, never an allocation that ends the process.

use luma_validate::budget::{self, Over};
use std::path::Path;

pub use luma_validate::budget::{scope, Limits, Scope, MOD_FILE};

/// An overrun as the file's refusal (L804, Cook.Budget naming what ran out).
pub fn over(o: Over) -> anyhow::Error {
    super::refuse::refuse_with("Cook.Budget", vec![("what", luma_validate::Arg::Phrase(o.resource.phrase())), ("max", luma_validate::Arg::Text(o.limit.to_string()))])
}

/// Takes `n` bytes before they are allocated.
pub fn bytes(n: u64) -> anyhow::Result<()> {
    budget::bytes(n).map_err(over)
}

/// Takes `n` records before they are read.
pub fn items(n: u64) -> anyhow::Result<()> {
    budget::items(n).map_err(over)
}

/// Takes `n` steps of work before it is done.
pub fn steps(n: u64) -> anyhow::Result<()> {
    budget::steps(n).map_err(over)
}

/// A mod's file read whole, its size charged first: one past the budget is refused before a byte is read (M-143).
pub fn read(path: &Path) -> anyhow::Result<Vec<u8>> {
    use anyhow::Context;
    let size = std::fs::metadata(path).with_context(|| format!("{} cannot be read", path.display()))?.len();
    bytes(size)?;
    std::fs::read(path).with_context(|| format!("{} cannot be read", path.display()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_overrun_is_the_files_refusal_and_a_read_past_it_reads_nothing() {
        let _reading = super::super::refuse::reading();
        let dir = std::env::temp_dir().join(format!("nebula-budget-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("big.bin");
        std::fs::write(&file, vec![7u8; 4096]).unwrap();
        {
            let _scope = scope(Limits { bytes: 4095, ..MOD_FILE });
            let error = read(&file).unwrap_err();
            let finding = super::super::refuse::refusal_of(&error).expect("a refusal");
            assert_eq!(finding.code, 804);
            assert!(finding.args.iter().any(|(k, a)| *k == "why" && *a == luma_validate::Arg::Phrase("Cook.Budget")));
            assert!(finding.args.iter().any(|(k, a)| *k == "what" && *a == luma_validate::Arg::Phrase("Budget.Bytes")));
            let text = luma_validate::reason(finding, "UsEnglish");
            assert!(text.contains("memory") && text.contains("4095") && !text.contains('{'), "{text}");
        }
        let _scope = scope(Limits { bytes: 4096, ..MOD_FILE });
        assert_eq!(read(&file).unwrap().len(), 4096);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
