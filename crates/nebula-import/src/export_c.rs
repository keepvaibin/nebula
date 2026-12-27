//! A `.lumas` made by the game from installed mods (CONTRACT-M1-M2 6: the Mods page's EXPORT .LUMAS, a profile as a
//! modpack), as a C function: `include/luma_validate.h` declares it. Each member's `.luma` is made from its installed
//! folder (luma_validate::write) or taken as the file it is. pack.json is the game's head with the members' list
//! added, each with its file's SHA-256. Everything is written beside the target first and renamed in place at the
//! end, so a failed export leaves nothing.

use luma_validate::write::{luma_from_folder, sha256_file, ZipWriter};
use serde_json::{Map, Value};
use std::cell::RefCell;
use std::ffi::{c_char, CStr, CString};
use std::fs::{self, File};
use std::io::BufWriter;
use std::path::{Path, PathBuf};

/// One member to export (luma_validate.h LumaExportMember).
#[repr(C)]
pub struct LumaExportMember {
    pub size: u32,
    /// Its luma.json id and version (the pack lists them; the validator holds the file to them, L903).
    pub id: *const c_char,
    pub version: *const c_char,
    /// The installed mod's folder (folder != 0), else its `.luma` file.
    pub source: *const c_char,
    pub folder: u32,
    pub required: u32,
    pub enabled_by_default: u32,
    /// Its role in the pack, or null.
    pub role: *const c_char,
}

thread_local! {
    /// Why luma_export_pack failed last on this thread.
    static WHY: RefCell<CString> = RefCell::new(CString::default());
}

unsafe fn text(p: *const c_char) -> Option<String> {
    if p.is_null() {
        return None;
    }
    Some(CStr::from_ptr(p).to_string_lossy().into_owned())
}

struct Member {
    id: String,
    version: String,
    source: PathBuf,
    folder: bool,
    required: bool,
    enabled_by_default: bool,
    role: Option<String>,
}

/// The side file `n` of an export to `out` (`<out>.part`, `<out>.part-<n>.luma`).
fn side(out: &Path, n: Option<usize>) -> PathBuf {
    let mut name = out.file_name().map(|f| f.to_os_string()).unwrap_or_default();
    match n {
        None => name.push(".part"),
        Some(n) => name.push(format!(".part-{n}.luma")),
    }
    out.with_file_name(name)
}

/// The export itself; every side file is removed by the caller.
pub fn export_pack(out: &Path, head: &str, members: &[(String, String, PathBuf, bool, bool, bool, Option<String>)]) -> Result<(), String> {
    let members: Vec<Member> = members
        .iter()
        .map(|(id, version, source, folder, required, enabled_by_default, role)| Member {
            id: id.clone(),
            version: version.clone(),
            source: source.clone(),
            folder: *folder,
            required: *required,
            enabled_by_default: *enabled_by_default,
            role: role.clone(),
        })
        .collect();
    let mut root: Map<String, Value> = match serde_json::from_str::<Value>(head) {
        Ok(Value::Object(map)) => map,
        _ => return Err("the pack's head is not a JSON object".into()),
    };
    if root.contains_key("mods") {
        return Err("the pack's head lists mods: the export makes that list".into());
    }
    if members.is_empty() {
        return Err("no mod to export".into());
    }
    let mut seen = std::collections::BTreeSet::new();
    let mut files: Vec<(String, PathBuf)> = Vec::new();
    let mut list = Vec::new();
    for (n, member) in members.iter().enumerate() {
        if !seen.insert(member.id.clone()) {
            return Err(format!("{} is listed twice", member.id));
        }
        let file = if member.folder {
            let made = side(out, Some(n));
            luma_from_folder(&member.source, &made).map_err(|e| format!("{}: {e}", member.id))?;
            made
        } else {
            member.source.clone()
        };
        let sha = sha256_file(&file).map_err(|e| format!("{}: {e}", member.id))?;
        let entry = format!("mods/{}.luma", member.id);
        let mut item = Map::new();
        item.insert("id".into(), Value::String(member.id.clone()));
        item.insert("version".into(), Value::String(member.version.clone()));
        item.insert("file".into(), Value::String(entry.clone()));
        item.insert("sha256".into(), Value::String(sha));
        item.insert("required".into(), Value::Bool(member.required));
        item.insert("enabled_by_default".into(), Value::Bool(member.enabled_by_default || member.required));
        if let Some(role) = &member.role {
            item.insert("role".into(), Value::String(role.clone()));
        }
        list.push(Value::Object(item));
        files.push((entry, file));
    }
    root.insert("mods".into(), Value::Array(list));
    let manifest = serde_json::to_vec_pretty(&Value::Object(root)).map_err(|e| e.to_string())?;
    let part = side(out, None);
    let written = (|| -> std::io::Result<()> {
        let mut zip = ZipWriter::new(BufWriter::new(File::create(&part)?));
        zip.add_bytes("pack.json", &manifest)?;
        files.sort_by(|a, b| a.0.as_bytes().cmp(b.0.as_bytes()));
        for (entry, file) in &files {
            zip.add_file_stored(entry, file)?;
        }
        zip.finish()?.into_inner().map_err(|e| e.into_error())?.sync_all()
    })();
    written.map_err(|e| format!("{}: {e}", part.display()))?;
    crate::destination::put_in_place(&part, out).map_err(|e| format!("{}: {e}", out.display()))
}

fn clean(out: &Path, count: usize) {
    let _ = fs::remove_file(side(out, None));
    for n in 0..count {
        let _ = fs::remove_file(side(out, Some(n)));
    }
}

/// Writes a `.lumas` to `out` (UTF-8 path): pack.json from `head` (a JSON object with every key but "mods", which is
/// made here) and each member at mods/<id>.luma. 0 when written; -1 with the reason in luma_export_error.
///
/// # Safety
/// `out` and `head` are NUL-terminated strings; `members` points at `count` members, each with its `size` set.
#[no_mangle]
pub unsafe extern "C" fn luma_export_pack(out: *const c_char, head: *const c_char, members: *const LumaExportMember, count: u32) -> i32 {
    let failed = |why: String| {
        WHY.with(|w| *w.borrow_mut() = CString::new(why.replace('\0', " ")).unwrap_or_default());
        -1
    };
    let (Some(out), Some(head)) = (text(out), text(head)) else { return failed("out or head is null".into()) };
    if members.is_null() && count != 0 {
        return failed("members is null".into());
    }
    let mut list = Vec::new();
    for i in 0..count as usize {
        let m = &*members.add(i);
        if m.size as usize != std::mem::size_of::<LumaExportMember>() {
            return failed(format!("member size is {}, not sizeof(LumaExportMember) = {}", m.size, std::mem::size_of::<LumaExportMember>()));
        }
        let (Some(id), Some(version), Some(source)) = (text(m.id), text(m.version), text(m.source)) else {
            return failed(format!("member {i} has no id, version or source"));
        };
        list.push((id, version, PathBuf::from(source), m.folder != 0, m.required != 0, m.enabled_by_default != 0, text(m.role)));
    }
    let out = PathBuf::from(out);
    let result = std::panic::catch_unwind(|| export_pack(&out, &head, &list));
    clean(&out, list.len());
    match result {
        Ok(Ok(())) => 0,
        Ok(Err(why)) => failed(why),
        Err(_) => failed("the export stopped on an internal error".into()),
    }
}

/// Why luma_export_pack failed last on this thread ("" when it has not). Valid until the next call on this thread.
#[no_mangle]
pub extern "C" fn luma_export_error() -> *const c_char {
    WHY.with(|w| w.borrow().as_ptr())
}
