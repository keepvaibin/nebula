//! L218's map from an imported service to the permission it shows in use, against the SDK headers (native/include),
//! where each permission is a `LUMA_<X>_PERMISSION` define beside its service's `LUMA_<X>_NAME`, or under it
//! (`LUMA_INSPECT_PROGRESS_PERMISSION` is a permission of `LUMA_INSPECT_NAME`, inspect). A mod that imports the service
//! uses the permission. Before, inspect.progress was missed, and a mod asking for it was told it asked for nothing
//! (MODQA-024).

use luma_validate::names::{service_permission, PERMISSIONS};
use std::collections::BTreeMap;

fn defines() -> Vec<(String, String)> {
    let folder = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native/include");
    let mut out = Vec::new();
    for entry in std::fs::read_dir(&folder).expect("native/include") {
        let path = entry.unwrap().path();
        let name = path.file_name().unwrap().to_string_lossy().to_string();
        if !(name.starts_with("luma") && name.ends_with(".h")) {
            continue;
        }
        for line in std::fs::read_to_string(&path).unwrap().lines() {
            let mut words = line.split_whitespace();
            if words.next() != Some("#define") {
                continue;
            }
            let (Some(key), Some(value)) = (words.next(), words.next()) else { continue };
            if key.starts_with("LUMA_") && value.len() > 2 && value.starts_with('"') && value.ends_with('"') {
                out.push((key.to_string(), value[1..value.len() - 1].to_string()));
            }
        }
    }
    out
}

#[test]
fn each_permission_in_the_headers_is_shown_by_its_service_s_import() {
    let all = defines();
    let names: BTreeMap<&str, &str> = all
        .iter()
        .filter_map(|(k, v)| k.strip_suffix("_NAME").map(|stem| (&stem[5..], v.as_str())))
        .collect();
    let mut seen = 0;
    for (key, permission) in all.iter().filter(|(k, _)| k.ends_with("_PERMISSION")) {
        let stem = &key[5..key.len() - "_PERMISSION".len()];
        // The service: the longest NAME stem that is the permission's stem or a whole-word start of it.
        let service = names
            .iter()
            .filter(|(s, _)| stem == **s || stem.starts_with(&format!("{s}_")))
            .max_by_key(|(s, _)| s.len())
            .map(|(_, v)| *v)
            .unwrap_or_else(|| panic!("{key}: no LUMA_..._NAME it belongs to"));
        assert!(PERMISSIONS.contains(&permission.as_str()), "{key} = {permission}: not a permission a mod may ask for");
        assert_eq!(service_permission(service), permission, "importing {service} uses {permission} ({key})");
        seen += 1;
    }
    assert!(seen >= 11, "only {seen} permission defines read: the headers moved?");
}
