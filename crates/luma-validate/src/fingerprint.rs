//! What a mod's kept report is compared by at a start (saved.rs), so a report stands only for the files it was made of.
//!
//! - `stamp`: every file's name, size and time (a `.luma`: its own size and time, and its zip directory). Cheap, and it
//!   changes with anything written; it also changes when the same files are copied to another disk.
//! - `code`: SHA-256 of everything under `code/`, read whole at every start. A library changed with its size and time
//!   put back is found here.
//! - `content`: a `.luma`'s every entry by SHA-256, taken while each is read for its checksum. CRC-32 can be forged with
//!   four bytes (M-10), so it is not what a report is kept by. It is read again only when the stamp differs: the same
//!   `.luma` copied to another place keeps its report.
//! - `around`: what the patches' own check read of the other mods (which layers their scenario tables turn on together).
//!
//! A folder (a placed mod) has no `content`: its full check reads no texture, sound or model whole, so a sum of every
//! file would cost more than the check it saves. Its stamp differing means one full check, whose report is then kept
//! (M-9).

use crate::source::Mod;
use crate::Installed;
use sha2::{Digest, Sha256};

#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) struct Fingerprint {
    stamp: Option<String>,
    code: String,
    content: Option<String>,
    around: String,
}

impl Fingerprint {
    /// The mod's, after its full check; None when a file of it could not be read, or nothing would tell it changed.
    pub fn of(m: &mut Mod, around: String) -> Option<Fingerprint> {
        let stamp = m.stamp();
        let content = if m.is_zip() { Some(m.content_sum()?) } else { None };
        let code = m.code_sum()?;
        (stamp.is_some() || content.is_some()).then_some(Fingerprint { stamp, code, content, around })
    }

    /// This one, when `m` is still the mod it was made of: with the stamp `m` has now.
    pub fn stands_for(&self, m: &mut Mod, around: &str) -> Option<Fingerprint> {
        if self.around != around {
            return None;
        }
        let stamp = m.stamp();
        if stamp.is_none() || stamp != self.stamp {
            let content = self.content.as_ref()?;
            if !m.is_zip() || m.content_sum().as_ref() != Some(content) {
                return None;
            }
        }
        (m.code_sum().as_ref() == Some(&self.code)).then(|| Fingerprint { stamp, ..self.clone() })
    }

    pub fn text(&self) -> String {
        let or = |v: &Option<String>| v.clone().unwrap_or_else(|| "-".to_string());
        format!("{}.{}.{}.{}", or(&self.stamp), self.code, or(&self.content), self.around)
    }

    pub fn read(text: &str) -> Option<Fingerprint> {
        let sum = |v: &str| (v.len() == 64 && v.bytes().all(|b| b.is_ascii_hexdigit())).then(|| v.to_string());
        let or = |v: &str| if v == "-" { Some(None) } else { sum(v).map(Some) };
        let parts: Vec<&str> = text.split('.').collect();
        let [stamp, code, content, around] = parts[..] else { return None };
        Some(Fingerprint { stamp: or(stamp)?, code: sum(code)?, content: or(content)?, around: sum(around)? })
    }
}

/// What the patch rules read of the other mods for the mod `id` (patches.rs check): the scenario cells of those that are
/// on, in the list's order, and which of them are above it.
pub(crate) fn around(id: &str, installed: &[Installed], position: Option<usize>) -> String {
    let position = position.unwrap_or(installed.len());
    let mut h = Sha256::new();
    for (i, other) in installed.iter().enumerate().filter(|(_, o)| o.on && o.id != id && !o.touches.scenarios.is_empty()) {
        h.update([u8::from(i < position)]);
        h.update((other.touches.scenarios.len() as u64).to_le_bytes());
        for cell in &other.touches.scenarios {
            h.update((cell.len() as u64).to_le_bytes());
            h.update(cell.as_bytes());
        }
    }
    h.finalize().iter().map(|b| format!("{b:02x}")).collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_fingerprint_reads_back_as_written() {
        let sum = |c: char| c.to_string().repeat(64);
        for f in [
            Fingerprint { stamp: Some(sum('a')), code: sum('b'), content: None, around: sum('c') },
            Fingerprint { stamp: None, code: sum('b'), content: Some(sum('d')), around: sum('c') },
        ] {
            assert_eq!(Fingerprint::read(&f.text()), Some(f));
        }
        for bad in ["", "-", "0123", "-.-.-.-", &format!("{0}.{0}.{0}", sum('a')), &format!("{0}.{0}.{0}.{1}", sum('a'), "a".repeat(40))] {
            assert_eq!(Fingerprint::read(bad), None, "{bad}");
        }
    }
}
