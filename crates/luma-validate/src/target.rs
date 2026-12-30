//! What a Nebula install tells LumaLink about itself (CONTRACT-M1-M2 2): `luma/target.json`, which LumaLink matches
//! an installed Nebula by, and `luma/capabilities.json`, what that Nebula serves (formats, regions, services and
//! renderer features). Both are written by the build from the self-description it ships beside them, so they say
//! what this build's game module serves and nothing else.

use crate::names::Services;
use crate::semver::Version;
use std::collections::BTreeSet;
use std::fmt::Write;

/// target.json's form.
pub const TARGET_SCHEMA: u32 = 2;
/// capabilities.json's form.
pub const CAPABILITIES_SCHEMA: u32 = 1;

/// The hot-reload kinds a Dev Mode Nebula serves (CONTRACT-M1-M2 8.3), as `reload_kinds` says them: LumaLink asks only
/// for these; a request of another kind is answered not ok. The game's own list is dev_session.h kReloadKindsServed:
/// keep the two alike.
pub const RELOAD_KINDS: [&str; 6] = ["code", "textures", "shaders", "tables", "messages", "manifest"];

/// The platforms this Nebula runs a mod's code on (capabilities.json `platforms`): every one of luma.md 6's but
/// windows-arm64 (Windows on ARM runs the x64 game, so a mod's x64 code; M-006) and ios-arm64 (no mods there yet).
/// LumaLink builds for these by default and checks a mod against them, so L507 notes only a platform a player can
/// meet.
pub const MOD_PLATFORMS: [&str; 7] = ["windows-x64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"];

/// What both files are made from.
pub struct TargetInput<'a> {
    /// This Nebula's version.
    pub nebula: &'a Version,
    /// The store's form (galaxy/store_version.inc) and its additive revision (galaxy/store_minor.inc).
    pub store: (u32, u32),
    /// LumaKit's version shipped in `luma/mods`, when one is.
    pub lumakit: Option<&'a str>,
    /// The services catalog the game module gives (luma_services.json).
    pub services: &'a Services,
    /// The renderer features this build may have (luma_renderer.json, or the self-description's `renderer`); None
    /// when the build describes none (capabilities.json then says null, and L806 is the game's check alone).
    pub renderer_features: Option<&'a BTreeSet<String>>,
    /// The LumaCore version (`LUMA_API`, the self-description's `module.luma_api`).
    pub api: u32,
    /// Whether this build takes `--dev-mode` (the desktop builds).
    pub dev_mode: bool,
}

fn quoted(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('"');
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            c if (c as u32) < 0x20 => {
                let _ = write!(out, "\\u{:04x}", c as u32);
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// The highest service minor, as LumaCore's version line `1.<n>` (contract 2.1 `lumacore_api`).
pub fn lumacore_api(services: &Services, api: u32) -> String {
    let minor = services.rows.iter().filter(|s| u32::from(s.major) == api).map(|s| s.minor).max().unwrap_or(0);
    format!("{api}.{minor}")
}

/// `luma/target.json`: keys in the contract's order, LF, a final newline.
pub fn target_json(input: &TargetInput) -> String {
    let v = input.nebula;
    // The id is the line's (every release a mod of it runs on), so LumaLink keeps the game files imported for it when a
    // later release of the line comes; the name is the release's.
    let mut out = String::new();
    out.push_str("{\n");
    let _ = writeln!(out, "  \"schema\": {TARGET_SCHEMA},");
    let _ = writeln!(out, "  \"id\": {},", quoted(&format!("nebula-{}.0", v.major)));
    let _ = writeln!(out, "  \"display_name\": {},", quoted(&format!("Nebula {}.{}", v.major, v.minor)));
    let _ = writeln!(out, "  \"nebula_range\": {},", quoted(&format!(">={}.0.0 <{}.0.0", v.major, v.major + 1)));
    let _ = writeln!(out, "  \"min_nebula\": {},", quoted(&format!("{}.0.0", v.major)));
    let _ = writeln!(out, "  \"bundled_nebula\": {},", quoted(&v.to_string()));
    let _ = writeln!(out, "  \"store_schema\": {{ \"major\": {}, \"minor\": {} }},", input.store.0, input.store.1);
    let _ = writeln!(out, "  \"lumacore_api\": {},", quoted(&lumacore_api(input.services, input.api)));
    match input.lumakit {
        Some(k) => {
            let _ = writeln!(out, "  \"lumakit_version\": {},", quoted(k));
        }
        None => out.push_str("  \"lumakit_version\": null,\n"),
    }
    out.push_str("  \"sdk_dir\": \"sdk\",\n");
    out.push_str("  \"names_dir\": \".\",\n");
    out.push_str("  \"capabilities_file\": \"capabilities.json\"\n");
    out.push_str("}\n");
    out
}

/// `luma/capabilities.json`: keys in the contract's order, services by name (each name's highest major), LF.
pub fn capabilities_json(input: &TargetInput) -> String {
    let mut out = String::new();
    out.push_str("{\n");
    let _ = writeln!(out, "  \"schema\": {CAPABILITIES_SCHEMA},");
    let _ = writeln!(out, "  \"nebula\": {},", quoted(&input.nebula.to_string()));
    let _ = writeln!(out, "  \"store_schema\": {{ \"major\": {}, \"minor\": {} }},", input.store.0, input.store.1);
    let _ = writeln!(out, "  \"luma_api\": {},", input.api);
    let _ = writeln!(out, "  \"luma_format\": \"{}.{}\",", crate::FORMAT.0, crate::FORMAT.1);
    let _ = writeln!(out, "  \"pack_format\": \"{}.{}\",", crate::pack::FORMAT.0, crate::pack::FORMAT.1);
    let _ = writeln!(out, "  \"validator\": \"{}.{}\",", crate::VERSION.0, crate::VERSION.1);
    let regions: Vec<String> = crate::REGIONS.iter().map(|r| quoted(r)).collect();
    let _ = writeln!(out, "  \"regions\": [{}],", regions.join(", "));
    let platforms: Vec<String> = MOD_PLATFORMS.iter().map(|p| quoted(p)).collect();
    let _ = writeln!(out, "  \"platforms\": [{}],", platforms.join(", "));
    // The catalog is by name then major; a name's last row is its highest major.
    let mut services: Vec<(&str, u16, u16, Option<&str>)> = Vec::new();
    for s in &input.services.rows {
        match services.last_mut() {
            Some(last) if last.0 == s.name => *last = (&s.name, s.major, s.minor, s.permission.as_deref()),
            _ => services.push((&s.name, s.major, s.minor, s.permission.as_deref())),
        }
    }
    out.push_str("  \"services\": {");
    for (i, (name, major, minor, _)) in services.iter().enumerate() {
        let _ = write!(out, "{}\n    {}: \"{major}.{minor}\"", if i == 0 { "" } else { "," }, quoted(name));
    }
    out.push_str(if services.is_empty() { "},\n" } else { "\n  },\n" });
    out.push_str("  \"permissions\": {");
    let with: Vec<_> = services.iter().filter_map(|(n, _, _, p)| p.map(|p| (n, p))).collect();
    for (i, (name, permission)) in with.iter().enumerate() {
        let _ = write!(out, "{}\n    {}: {}", if i == 0 { "" } else { "," }, quoted(name), quoted(permission));
    }
    out.push_str(if with.is_empty() { "},\n" } else { "\n  },\n" });
    match input.renderer_features {
        Some(list) => {
            let features: Vec<String> = list.iter().map(|f| quoted(f)).collect();
            let _ = writeln!(out, "  \"renderer_features\": [{}],", features.join(", "));
        }
        None => out.push_str("  \"renderer_features\": null,
"),
    }
    let categories: Vec<String> = crate::rules::manifest::CATEGORIES.iter().map(|c| quoted(c)).collect();
    let _ = writeln!(out, "  \"categories\": [{}],", categories.join(", "));
    let _ = writeln!(out, "  \"dev_mode\": {},", input.dev_mode);
    // Hot reload is Dev Mode's: a build without it reloads nothing.
    let kinds: Vec<String> = if input.dev_mode { RELOAD_KINDS.iter().map(|k| quoted(k)).collect() } else { Vec::new() };
    let _ = writeln!(out, "  \"reload_kinds\": [{}]", kinds.join(", "));
    out.push_str("}\n");
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn services() -> Services {
        Services::from_json(
            br#"{"services": [
                {"name": "input", "major": 1, "minor": 5, "permission": null},
                {"name": "mods", "major": 1, "minor": 2, "permission": null},
                {"name": "net", "major": 1, "minor": 0, "permission": "net"},
                {"name": "system", "major": 1, "minor": 2, "permission": null},
                {"name": "ui", "major": 1, "minor": 4, "permission": null}
            ]}"#,
        )
        .unwrap()
    }

    #[test]
    fn both_files_read_back_with_what_they_were_made_of() {
        let s = services();
        let features: BTreeSet<String> = ["mesh_shaders", "wave_ops"].iter().map(|f| f.to_string()).collect();
        let nebula = Version::parse("2.0.1").unwrap();
        let input = TargetInput { nebula: &nebula, store: (61, 0), lumakit: Some("1.0.0"), services: &s, renderer_features: Some(&features), api: 1, dev_mode: true };
        let t = target_json(&input);
        let root = crate::json::parse(t.as_bytes()).unwrap();
        assert_eq!(root.get("id").and_then(|v| v.as_str()), Some("nebula-2.0"));
        assert_eq!(root.get("nebula_range").and_then(|v| v.as_str()), Some(">=2.0.0 <3.0.0"));
        assert_eq!(root.get("bundled_nebula").and_then(|v| v.as_str()), Some("2.0.1"));
        assert_eq!(root.get("lumacore_api").and_then(|v| v.as_str()), Some("1.5"));
        assert_eq!(root.get("store_schema").and_then(|v| v.get("major")).and_then(|v| v.as_i64()), Some(61));
        let keys: Vec<&str> = root.members().iter().map(|m| m.key.as_str()).collect();
        assert_eq!(
            keys,
            ["schema", "id", "display_name", "nebula_range", "min_nebula", "bundled_nebula", "store_schema", "lumacore_api", "lumakit_version", "sdk_dir", "names_dir", "capabilities_file"]
        );
        let c = capabilities_json(&input);
        let root = crate::json::parse(c.as_bytes()).unwrap();
        assert_eq!(root.get("luma_format").and_then(|v| v.as_str()), Some("1.2"));
        assert_eq!(root.get("pack_format").and_then(|v| v.as_str()), Some("1.0"));
        assert_eq!(root.get("regions").map(|v| v.items().len()), Some(4));
        let platforms: Vec<&str> = root.get("platforms").map(|v| v.items().iter().filter_map(|p| p.as_str()).collect()).unwrap_or_default();
        assert_eq!(platforms, MOD_PLATFORMS);
        assert!(MOD_PLATFORMS.iter().all(|p| crate::PLATFORMS.contains(p)) && !platforms.contains(&"windows-arm64") && !platforms.contains(&"ios-arm64"));
        let svc = root.get("services").unwrap();
        assert_eq!(svc.get("ui").and_then(|v| v.as_str()), Some("1.4"));
        assert_eq!(svc.get("net").and_then(|v| v.as_str()), Some("1.0"));
        assert_eq!(root.get("permissions").and_then(|v| v.get("net")).and_then(|v| v.as_str()), Some("net"));
        assert_eq!(root.get("renderer_features").map(|v| v.items().len()), Some(2));
        assert_eq!(root.get("dev_mode").and_then(|v| v.as_bool()), Some(true));
        let kinds: Vec<&str> = root.get("reload_kinds").map(|v| v.items().iter().filter_map(|k| k.as_str()).collect()).unwrap_or_default();
        assert_eq!(kinds, RELOAD_KINDS);
        assert!(!c.contains('\r') && c.ends_with("}\n"));
    }

    #[test]
    fn empty_lists_are_still_json() {
        let s = Services::default();
        let nebula = Version::parse("3.1.0").unwrap();
        let input = TargetInput { nebula: &nebula, store: (1, 0), lumakit: None, services: &s, renderer_features: None, api: 1, dev_mode: false };
        let t = crate::json::parse(target_json(&input).as_bytes()).unwrap();
        assert_eq!(t.get("nebula_range").and_then(|v| v.as_str()), Some(">=3.0.0 <4.0.0"));
        assert_eq!((t.get("id").and_then(|v| v.as_str()), t.get("display_name").and_then(|v| v.as_str())), (Some("nebula-3.0"), Some("Nebula 3.1")));
        assert_eq!(t.get("lumacore_api").and_then(|v| v.as_str()), Some("1.0"));
        let c = crate::json::parse(capabilities_json(&input).as_bytes()).unwrap();
        assert!(c.get("renderer_features").is_some_and(|v| !v.is_array()));
        assert_eq!(c.get("reload_kinds").map(|v| v.items().len()), Some(0));
    }
}
