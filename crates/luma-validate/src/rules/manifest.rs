//! L200-L219 and L806: `luma.json` (luma.md 4), `media/` (3, 4) and `saves/` (6.1).

use super::{p, seg, t, Ctx};
use crate::json::{self, Kind, Value};
use crate::options;
use crate::semver::{Range, Version};
use crate::source::ReadError;
use crate::zip::EntryKind;
use crate::{Arg, LANGUAGES, PLATFORMS, REGIONS};
use std::collections::BTreeSet;

const FILE: &str = "luma.json";
pub const MAX_MANIFEST: u64 = 1 << 20;
/// The most of one picture's file: 4096 x 4096 pixels (media_problem) stored plain.
const MAX_PICTURE_BYTES: u64 = 64 << 20;
const TOP_KEYS: [&str; 33] = [
    "format", "id", "version", "name", "summary", "text", "authors", "license", "links", "icon", "pictures", "game",
    "library", "nebula", "needs", "conflicts", "load", "takes_over", "options", "permissions", "renderer", "layers",
    "code", "saves", "kit", "build", "pre_standard", "description", "banner", "credits", "categories", "tags",
    "save_mode",
];
/// The keys format 1.1 adds at the top (CONTRACT-M1-M2 3): with "format": "1.0" each is L222, but `description`,
/// which 1.0 reads as the previous engine's name of `summary` (L220).
const KEYS_1_1: [&str; 6] = ["description", "banner", "credits", "categories", "tags", "save_mode"];
/// The closed list of `categories` (CONTRACT-M1-M2 3), as the Mods screen's filter chips name them.
pub const CATEGORIES: [&str; 10] =
    ["Gameplay", "Stages", "Graphics", "Textures", "Audio", "UI", "Characters", "Quality of Life", "Library", "Dev Tools"];

/// The previous engine's keys a package may still carry under `pre_standard`: each L221, a Note, never an error. The
/// rows a layer has (`stages`, `text`...) may also be at the top, as the previous engine read them.
const PRE_STANDARD_ROWS: [&str; 13] = [
    "galaxies", "scenario", "stages", "story", "music", "event_flags", "open_conditions", "hungry_luma",
    "change_area", "star_bits", "text", "comet_schedule", "map_position",
];
const PRE_STANDARD_TOP: [&str; 2] = ["achievements", "save"];
const PRE_STANDARD_LAYER: [&str; 13] = [
    "object_changes", "comet_time_limits", "player_constants", "tunables", "sound_effects", "player_animations",
    "object_classes", "forms", "objects", "scripts", "switches", "materials", "when",
];
const PRE_STANDARD_WHEN: [&str; 4] = ["mods", "version", "not", "any"];

fn listed(list: &[&str], key: &str) -> bool {
    list.contains(&key)
}

/// What the one form writes for a key of the previous engine's form at `ptr` (L220), `layer` the layer's name there.
fn old_key(ptr: &str, key: &str, layer: Option<&str>) -> Option<String> {
    let depth = ptr.matches('/').count();
    let under_layer = |rest: &str| format!("pre_standard.layers.{}.{rest}", layer.unwrap_or("<layer>"));
    let new = match (ptr, key) {
        ("", "plugins") => "code (code/<platform>/mod.<ending>)".to_string(),
        ("", "description") => "summary".to_string(),
        ("", "homepage") => "links.home".to_string(),
        ("", "load_after") => "load.after".to_string(),
        ("", "load_before") => "load.before".to_string(),
        ("", "regions" | "versions") => "game.regions".to_string(),
        ("", "requires") => "renderer.features".to_string(),
        ("", k) if listed(&PRE_STANDARD_TOP, k) || listed(&PRE_STANDARD_ROWS, k) => format!("pre_standard.{k}"),
        (p, "path") if p.starts_with("/layers/") && depth == 2 => "name (layers/<name>/)".to_string(),
        (p, k) if p.starts_with("/layers/") && depth == 2 && (listed(&PRE_STANDARD_LAYER, k) || listed(&PRE_STANDARD_ROWS, k)) => {
            under_layer(k)
        }
        (p, k) if p.starts_with("/layers/") && p.ends_with("/when") && depth == 3 && PRE_STANDARD_WHEN.contains(&k) => under_layer(&format!("when.{k}")),
        (p, "id") if p.starts_with("/options/") && depth == 2 => "key".to_string(),
        (p, "choices") if p.starts_with("/options/") && depth == 2 => "kind \"choice\", values, value_names".to_string(),
        (p, "range") if p.starts_with("/options/") && depth == 2 => "kind \"number\", min, max, step".to_string(),
        (p, "below") if p.starts_with("/conflicts/") && depth == 2 => "why".to_string(),
        _ => return None,
    };
    Some(new)
}
const REQUIRED: [&str; 7] = ["format", "id", "version", "name", "summary", "authors", "game"];
/// The keys format 1.2 adds to an option.
const OPTION_KEYS_1_2: [&str; 10] =
    ["section", "help", "enabled_when", "visible_when", "disabled_reason", "display", "unit", "value_images", "preview", "alpha"];

/// The game's controls by the names its input bindings use (`runtime/src/input_bindings.cpp` kTargetIds, compared as
/// `parse_game_input` does, without case): what a key option's default binds (key options
/// are input actions).
const GAME_CONTROLS: [&str; 25] = [
    "a", "b", "one", "two", "plus", "minus", "home", "dpad_up", "dpad_down", "dpad_left", "dpad_right", "stick_up",
    "stick_down", "stick_left", "stick_right", "c", "z", "shake", "nunchuk_shake", "pointer_up", "pointer_down",
    "pointer_left", "pointer_right", "pointer_recenter", "jump_back",
];
pub const MAX_OPTIONS: usize = 64;
/// The most characters of an option section's title.
pub const MAX_SECTION: usize = 48;
/// The most pictures: 8 in format 1.0, 12 in 1.1.
pub const MAX_PICTURES: usize = 12;
const MAX_PICTURES_1_0: usize = 8;

/// The keyboard keys a key option's default may name as `key:<name>` (format 1.1), as the host's bindings name them.
pub const DESKTOP_KEYS: [&str; 46] = [
    "space", "lshift", "rshift", "lctrl", "rctrl", "lalt", "ralt", "tab", "grave", "enter", "backspace", "escape",
    "bracket_left", "bracket_right", "period", "comma", "minus", "equals", "slash", "backslash", "semicolon",
    "apostrophe", "up", "down", "left", "right", "home", "end", "page_up", "page_down", "insert", "delete", "kp_0",
    "kp_1", "kp_2", "kp_3", "kp_4", "kp_5", "kp_6", "kp_7", "kp_8", "kp_9", "kp_plus", "kp_minus", "kp_enter",
    "kp_period",
];
/// The mouse buttons a key option's default may name as `mouse:<name>`.
pub const MOUSE_BUTTONS: [&str; 5] = ["left", "right", "middle", "x1", "x2"];

/// Whether `name` (after `key:`) is a keyboard key: one of DESKTOP_KEYS, `f1` to `f12`, a letter or a digit.
pub fn desktop_key_ok(name: &str) -> bool {
    let one = |c: u8| name.len() == 1 && name.as_bytes()[0] == c;
    DESKTOP_KEYS.contains(&name)
        || name.strip_prefix('f').and_then(|n| n.parse::<u32>().ok()).is_some_and(|n| (1..=12).contains(&n) && !name.starts_with("f0"))
        || (name.len() == 1 && (b'a'..=b'z').any(one))
        || (name.len() == 1 && (b'0'..=b'9').any(one))
}

/// What a key option's default binds (CONTRACT-M1-M2 3): a game control, a chord of 2 or 3 of them joined by `+`,
/// `key:<key>`, `mouse:<button>`. Ok(true) when it needs format 1.1 (anything but one game control), Err with why.
pub fn key_default(text: &str) -> Result<bool, &'static str> {
    let control = |s: &str| GAME_CONTROLS.iter().any(|c| c.eq_ignore_ascii_case(s));
    if control(text) {
        return Ok(false);
    }
    if let Some(k) = text.strip_prefix("key:") {
        return if desktop_key_ok(k) { Ok(true) } else { Err("Option.KeyDefaultUnknown") };
    }
    if let Some(b) = text.strip_prefix("mouse:") {
        return if MOUSE_BUTTONS.contains(&b) { Ok(true) } else { Err("Option.KeyDefaultUnknown") };
    }
    let parts: Vec<&str> = text.split('+').collect();
    if (2..=3).contains(&parts.len()) && parts.iter().all(|p| control(p)) {
        let mut seen: Vec<String> = parts.iter().map(|p| p.to_ascii_lowercase()).collect();
        seen.sort();
        seen.dedup();
        return if seen.len() == parts.len() { Ok(true) } else { Err("Option.KeyChordTwice") };
    }
    Err("Option.KeyDefaultUnknown")
}

/// A tag: 1 to 24 of a-z, 0-9 and `-`, not starting or ending with `-`.
pub fn tag_ok(tag: &str) -> bool {
    (1..=24).contains(&tag.len())
        && tag.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-')
        && !tag.starts_with('-')
        && !tag.ends_with('-')
}

/// An id: 3 to 64 of lowercase letters, digits, `-` and `.`, starting with a letter, without `..` (luma.md 4),
/// whose part before the first `.` is no name Windows keeps (con, prn, aux, nul, com1-9, lpt1-9: a folder of that
/// name cannot be made there; the host's valid_id refuses the same).
pub fn id_ok(id: &str) -> bool {
    (3..=64).contains(&id.len())
        && id.starts_with(|c: char| c.is_ascii_lowercase())
        && id.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-' || b == b'.')
        && !id.contains("..")
        && !id.ends_with('.')
        && !windows_keeps(id.split('.').next().unwrap_or(id))
}

/// A device name Windows keeps in every folder, in any case.
fn windows_keeps(part: &str) -> bool {
    let part = part.to_ascii_lowercase();
    match part.as_bytes() {
        b"con" | b"prn" | b"aux" | b"nul" => true,
        [b'c', b'o', b'm', d] | [b'l', b'p', b't', d] => (b'1'..=b'9').contains(d),
        _ => false,
    }
}

/// An option or layer key: as an id's characters, 1 to 64 long.
pub fn key_ok(key: &str) -> bool {
    (1..=64).contains(&key.len())
        && key.starts_with(|c: char| c.is_ascii_lowercase())
        && key.bytes().all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'-' || b == b'.' || b == b'_')
}

/// One line of text players read: no line breaks or other control characters, `min..=max` characters.
pub(crate) fn line_ok(s: &str, min: usize, max: usize) -> bool {
    let n = s.chars().count();
    (min..=max).contains(&n) && !s.chars().any(|c| c.is_control()) && s.trim() == s
}

/// A host name, `*.` and a domain, or an IP address, with an optional `:port`.
pub fn host_ok(host: &str) -> bool {
    let (name, port) = match host.rsplit_once(':') {
        Some((n, port)) if !n.contains(':') => (n, Some(port)),
        _ => (host, None),
    };
    if let Some(port) = port {
        if port.parse::<u16>().map_or(true, |p| p == 0) || port.starts_with('0') {
            return false;
        }
    }
    let name = name.strip_prefix("*.").unwrap_or(name);
    !name.is_empty()
        && name.len() <= 253
        && name.split('.').all(|l| {
            !l.is_empty() && l.len() <= 63 && !l.starts_with('-') && !l.ends_with('-') && l.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
        })
}

/// An `https` URL with a host and nothing a browser would refuse.
pub(crate) fn url_ok(url: &str) -> bool {
    let Some(rest) = url.strip_prefix("https://") else { return false };
    let host = rest.split(['/', '?', '#']).next().unwrap_or("");
    url.len() <= 2048 && !url.chars().any(|c| c.is_control() || c == ' ') && host_ok(host) && host.contains('.')
}

/// An SPDX license expression's syntax: ids and `LicenseRef-`s joined by AND, OR and WITH, with parentheses.
pub fn spdx_ok(expr: &str) -> bool {
    let spaced = expr.replace('(', " ( ").replace(')', " ) ");
    let words: Vec<&str> = spaced.split_whitespace().collect();
    let mut depth = 0i32;
    let mut want_term = true;
    let mut after_with = false;
    for w in &words {
        match *w {
            "(" if want_term => depth += 1,
            ")" if !want_term => {
                depth -= 1;
                if depth < 0 {
                    return false;
                }
            }
            "AND" | "OR" if !want_term => want_term = true,
            "WITH" if !want_term && !after_with => {
                want_term = true;
                after_with = true;
                continue;
            }
            term if want_term => {
                let term = term.strip_suffix('+').unwrap_or(term);
                if term.is_empty() || !term.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'.') {
                    return false;
                }
                want_term = false;
            }
            _ => return false,
        }
        after_with = false;
    }
    !words.is_empty() && !want_term && depth == 0
}

pub(crate) struct M<'c, 'i, 'a> {
    pub ctx: &'c mut Ctx<'i, 'a>,
    /// The JSON file the findings are in: luma.json, or a modpack's pack.json.
    pub file: &'static str,
}

impl M<'_, '_, '_> {
    pub(crate) fn at(&mut self, code: u16, v: &Value, ptr: &str, args: Vec<(&'static str, Arg)>) {
        self.ctx.add(code, self.file, Some(v.pos), Some(ptr), args);
    }
    pub(crate) fn wrong(&mut self, v: &Value, ptr: &str, key: &str, expected: &'static str) {
        let found = match &v.kind {
            Kind::String(s) if s.chars().count() <= 40 => t(format!("\"{s}\"")),
            Kind::Number(_, text) => t(text.clone()),
            _ => p(v.type_phrase()),
        };
        self.at(204, v, ptr, vec![("key", t(key)), ("found", found), ("expected", p(expected))]);
    }
    /// L202 for every key not in `allowed`.
    pub(crate) fn keys(&mut self, obj: &Value, ptr: &str, allowed: &[&str]) {
        self.keys_in(obj, ptr, allowed, None);
    }
    /// L202 for a key not allowed; L220 when it is the previous engine's, naming what to write (`layer`: the layer's
    /// name, for a layer's keys).
    fn keys_in(&mut self, obj: &Value, ptr: &str, allowed: &[&str], layer: Option<&str>) {
        for m in obj.members() {
            if !allowed.contains(&m.key.as_str()) {
                let at = format!("{ptr}/{}", seg(&m.key));
                match old_key(ptr, &m.key, layer) {
                    Some(new) if self.file == FILE => self.ctx.add(220, FILE, Some(m.key_pos), Some(&at), vec![("key", t(m.key.clone())), ("expected", t(new))]),
                    _ => self.ctx.add(202, self.file, Some(m.key_pos), Some(&at), vec![("key", t(m.key.clone()))]),
                }
            }
        }
    }
    /// L222 when the manifest says format 1.0 and uses what 1.1 adds (`key` as shown).
    fn needs_1_1(&mut self, minor: u32, v: &Value, ptr: &str, key: &str) -> bool {
        self.needs(1, minor, v, ptr, key)
    }
    /// L222 when the manifest's format 1.`minor` is older than the 1.`wanted` that adds what it uses.
    fn needs(&mut self, wanted: u32, minor: u32, v: &Value, ptr: &str, key: &str) -> bool {
        if minor >= wanted {
            return true;
        }
        self.at(222, v, ptr, vec![("key", t(key)), ("version", t(format!("1.{wanted}")))]);
        false
    }
    /// L221 (a Note) at a key of `pre_standard`, `shown` its dotted name.
    fn pre_standard_note(&mut self, m: &crate::json::Member, at: &str, shown: String) {
        self.ctx.add(221, FILE, Some(m.key_pos), Some(at), vec![("key", t(shown))]);
    }
    /// L203 for every key of `required` not there; `shown` is how the object is named (`options/2`).
    pub(crate) fn required(&mut self, obj: &Value, ptr: &str, required: &[&str]) {
        for key in required {
            if obj.get(key).is_none() {
                let shown = if ptr.is_empty() { key.to_string() } else { format!("{}/{key}", &ptr[1..]) };
                self.at(203, obj, ptr, vec![("key", t(shown))]);
            }
        }
    }
    pub(crate) fn object<'v>(&mut self, v: &'v Value, ptr: &str, key: &str) -> Option<&'v Value> {
        if v.is_object() {
            Some(v)
        } else {
            self.wrong(v, ptr, key, "Expect.Object");
            None
        }
    }
    pub(crate) fn array<'v>(&mut self, v: &'v Value, ptr: &str, key: &str, min: usize, max: usize) -> Option<&'v [Value]> {
        if !v.is_array() {
            self.wrong(v, ptr, key, "Expect.Array");
            return None;
        }
        let n = v.items().len();
        if n < min || n > max {
            self.at(204, v, ptr, vec![("key", t(key)), ("found", p("Found.Items")), ("count", t(n.to_string())), ("expected", p("Expect.Count")), ("min", t(min.to_string())), ("max", t(max.to_string()))]);
        }
        Some(v.items())
    }
    pub(crate) fn string<'v>(&mut self, v: &'v Value, ptr: &str, key: &str) -> Option<&'v str> {
        match v.as_str() {
            Some(s) => Some(s),
            None => {
                self.wrong(v, ptr, key, "Expect.String");
                None
            }
        }
    }
    /// A one-line string of `min..=max` characters.
    pub(crate) fn line<'v>(&mut self, v: &'v Value, ptr: &str, key: &str, min: usize, max: usize) -> Option<&'v str> {
        let s = self.string(v, ptr, key)?;
        if !line_ok(s, min, max) {
            self.at(204, v, ptr, vec![("key", t(key)), ("found", p("Found.ThisText")), ("expected", p("Expect.Line")), ("min", t(min.to_string())), ("max", t(max.to_string()))]);
            return None;
        }
        Some(s)
    }
    pub(crate) fn id<'v>(&mut self, v: &'v Value, ptr: &str, key: &str) -> Option<&'v str> {
        let s = self.string(v, ptr, key)?;
        if !id_ok(s) {
            self.wrong(v, ptr, key, "Expect.Id");
            return None;
        }
        Some(s)
    }
    pub(crate) fn range(&mut self, v: &Value, ptr: &str, key: &str) -> Option<Range> {
        let s = self.string(v, ptr, key)?;
        let r = Range::parse(s);
        if r.is_none() {
            self.wrong(v, ptr, key, "Expect.Range");
        }
        r
    }
    /// Strings from a fixed list, each once, at least one.
    fn choices<'v>(&mut self, v: &'v Value, ptr: &str, key: &str, allowed: &[&str], expected: &'static str) -> Vec<&'v str> {
        let mut out = Vec::new();
        let Some(items) = self.array(v, ptr, key, 1, 64) else { return out };
        for (i, item) in items.iter().enumerate() {
            let ip = format!("{ptr}/{i}");
            let Some(s) = self.string(item, &ip, key) else { continue };
            if !allowed.contains(&s) {
                self.wrong(item, &ip, key, expected);
            } else if out.contains(&s) {
                self.at(204, item, &ip, vec![("key", t(key)), ("found", t(format!("\"{s}\""))), ("expected", p("Expect.Once"))]);
            } else {
                out.push(s);
            }
        }
        out
    }
}

/// A link group table's path in the game's case and its rows' keys (Facts::group_rows).
pub(crate) type GroupRows = (String, std::rc::Rc<std::collections::HashSet<String>>);

/// What the other blocks need from the manifest, read once here.
#[derive(Default, Debug)]
pub(crate) struct Facts {
    /// The format's minor: 0 for "1.0", 1 for "1.1", 2 for "1.2" (and when `format` does not read, 2: no L222 on top
    /// of its own).
    pub format_minor: u32,
    pub regions: Vec<String>,
    pub layers: Vec<(String, json::Pos, String)>,
    pub options: Vec<OptionFacts>,
    pub permissions: BTreeSet<String>,
    /// Each permission of the closed list asked for, once, with where (for L218, said after the code is read).
    pub permission_at: Vec<(String, json::Pos, String)>,
    /// The permissions the entry libraries' imports show in use: a service's (kind 5, optional or not;
    /// names::service_permission) and a needed library's function's (kind 6, as its interface file names it:
    /// `Touches::export_permissions`); and how many entry libraries' imports were read (L218, said by the code block).
    pub services_imported: BTreeSet<String>,
    pub entries_read: usize,
    /// `nebula`: the releases the mod is for; None: any (or a range that does not read, which is said there).
    pub nebula: Option<Range>,
    pub needs: Vec<(String, Option<Range>)>,
    pub code_platforms: Vec<String>,
    pub has_code_key: bool,
    /// An entry library imports something of the game's own (a function, hook, type, field, global, class number or
    /// virtual call: import kinds other than 5 and 6), which makes the mod Tier 3.
    pub native_imports: bool,
    pub touches: crate::Touches,
    /// A key this mod adds to a link group (group and key, joined by U+001F), and the tables (store paths, in the game's
    /// case) it adds it to.
    pub link_targets: std::collections::BTreeMap<String, Vec<String>>,
    /// The cells the galaxies' scenario tables get (table-keys T-4), lowest first: the installed mods' below this one,
    /// this one's (its patches and its new galaxies' own tables), then those above it (the higher wins).
    pub scenario_cells: Vec<crate::ScenarioCell>,
    /// A zone's layer sets (lowercase zone), once read; None inside when the store could not give them.
    pub layer_sets: std::collections::BTreeMap<String, Option<Vec<crate::LayerSet>>>,
    /// A link group table's path in the game's case and its rows' keys, once read (by the path in lowercase): a group
    /// has 17 tables and every row added to one asks them all. None: the game has no such file.
    pub group_rows: std::collections::HashMap<String, Option<GroupRows>>,
}

#[derive(Debug, Clone)]
pub(crate) struct OptionFacts {
    pub key: String,
    pub kind: String,
    pub values: Vec<String>,
    /// A colour option that takes #RRGGBBAA.
    pub alpha: bool,
}

pub(crate) fn check(ctx: &mut Ctx) {
    let shown = ctx.m.shown.clone();
    let Some(index) = ctx.m.index_of(FILE) else {
        ctx.add(200, &shown, None, None, vec![]);
        return;
    };
    let bytes = match ctx.m.get(index, MAX_MANIFEST) {
        Ok(b) => b,
        Err(ReadError::OverLimit) => {
            ctx.add(201, FILE, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Json.TooLarge"))]);
            return;
        }
        // A zip entry that cannot be unpacked is L106 already; a folder's file that cannot be read is said here.
        Err(ReadError::Broken) => {
            if !ctx.m.is_zip() {
                ctx.add(201, FILE, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Json.Unreadable"))]);
            }
            return;
        }
        Err(ReadError::Budget) => return, // L808
    };
    let root = match json::parse_charged(&bytes) {
        Ok(v) => v,
        Err(e) => {
            ctx.add(201, FILE, Some(e.pos), None, vec![("found", p(e.what)), ("detail", t(e.detail))]);
            return;
        }
    };
    if let Some(id) = root.get("id").and_then(Value::as_str).filter(|id| id_ok(id)) {
        ctx.mod_id = Some(id.to_string());
    }
    let mut m = M { ctx, file: FILE };
    if !root.is_object() {
        m.wrong(&root, "", "luma.json", "Expect.Object");
        return;
    }
    let mut facts = Facts { format_minor: format_minor(&root), ..Facts::default() };
    m.keys(&root, "", &TOP_KEYS);
    if facts.format_minor < 1 {
        for member in root.members() {
            if !KEYS_1_1.contains(&member.key.as_str()) {
                continue;
            }
            let at = format!("/{}", seg(&member.key));
            if member.key == "description" {
                m.ctx.add(220, FILE, Some(member.key_pos), Some(&at), vec![("key", t(member.key.clone())), ("expected", t("summary"))]);
            } else {
                m.ctx.add(222, FILE, Some(member.key_pos), Some(&at), vec![("key", t(member.key.clone())), ("version", t("1.1"))]);
            }
        }
    }
    m.required(&root, "", &REQUIRED);
    pre_standard(&mut m, &root);

    if let Some(v) = root.get("format") {
        if let Some(s) = m.string(v, "/format", "format") {
            let parsed = s.split_once('.').and_then(|(a, b)| {
                let ok = |x: &str| !x.is_empty() && x.bytes().all(|c| c.is_ascii_digit()) && (x == "0" || !x.starts_with('0'));
                (ok(a) && ok(b)).then(|| (a.parse::<u32>().ok(), b.parse::<u32>().ok()))
            });
            match parsed {
                Some((Some(major), Some(minor))) => {
                    if (major, minor) > crate::FORMAT {
                        let expected = format!("{}.{}", crate::FORMAT.0, crate::FORMAT.1);
                        m.at(205, v, "/format", vec![("found", t(s)), ("expected", t(expected))]);
                    } else if major < crate::FORMAT.0 {
                        m.wrong(v, "/format", "format", "Expect.Format");
                    }
                }
                _ => m.wrong(v, "/format", "format", "Expect.Format"),
            }
        }
    }
    if let Some(v) = root.get("id") {
        if let Some(s) = m.string(v, "/id", "id") {
            if !id_ok(s) {
                m.at(206, v, "/id", vec![("found", t(s))]);
            }
        }
    }
    if let Some(v) = root.get("version") {
        if let Some(s) = m.string(v, "/version", "version") {
            if Version::parse(s).is_none() {
                m.wrong(v, "/version", "version", "Expect.Version");
            }
        }
    }
    if let Some(v) = root.get("name") {
        m.line(v, "/name", "name", 1, 64);
    }
    if let Some(v) = root.get("summary") {
        m.line(v, "/summary", "summary", 1, 200);
    }
    if let Some(v) = root.get("authors") {
        if let Some(items) = m.array(v, "/authors", "authors", 1, 16) {
            for (i, a) in items.iter().enumerate() {
                m.line(a, &format!("/authors/{i}"), "authors", 1, 64);
            }
        }
    }
    if let Some(v) = root.get("library") {
        if v.as_bool().is_none() {
            m.wrong(v, "/library", "library", "Expect.Bool");
        }
    }
    if let Some(v) = root.get("license") {
        if let Some(s) = m.string(v, "/license", "license") {
            if !spdx_ok(s) {
                m.wrong(v, "/license", "license", "Expect.Spdx");
            }
        }
    }
    if let Some(v) = root.get("links") {
        if let Some(obj) = m.object(v, "/links", "links") {
            m.keys(obj, "/links", &["home", "source", "issues", "donate", "discord"]);
            for member in obj.members() {
                let ptr = format!("/links/{}", seg(&member.key));
                if matches!(member.key.as_str(), "donate" | "discord") {
                    m.needs_1_1(facts.format_minor, &member.value, &ptr, &format!("links/{}", member.key));
                }
                if let Some(s) = m.string(&member.value, &ptr, &member.key) {
                    if !url_ok(s) {
                        m.wrong(&member.value, &ptr, &member.key, "Expect.Https");
                    }
                }
            }
        }
    }
    game(&mut m, &root, &mut facts);
    if let Some(v) = root.get("nebula") {
        facts.nebula = m.range(v, "/nebula", "nebula");
    }
    references(&mut m, &root, &mut facts);
    options(&mut m, &root, &mut facts);
    text(&mut m, &root, &facts);
    permissions(&mut m, &root, &mut facts);
    renderer(&mut m, &root);
    layers(&mut m, &root, &mut facts);
    code_key(&mut m, &root, &mut facts);
    presentation(&mut m, &root);
    media(&mut m, &root, &facts);
    saves(&mut m, &root, &facts);
    // 1.1: where the mod's game is saved (the runtime's SaveMode): the player's, its own, or its own started from the
    // player's.
    if let Some(v) = root.get("save_mode") {
        if let Some(s) = m.string(v, "/save_mode", "save_mode") {
            if !["shared", "own", "copy"].contains(&s) {
                m.wrong(v, "/save_mode", "save_mode", "Expect.SaveMode");
            }
        }
    }
    if let Some(v) = root.get("kit") {
        if let Some(obj) = m.object(v, "/kit", "kit") {
            for member in obj.members() {
                let ptr = format!("/kit/{}", seg(&member.key));
                if !member.key.split('.').all(key_ok) || !member.key.contains('.') {
                    m.wrong(&member.value, &ptr, &member.key, "Expect.ModuleId");
                }
                if member.value.as_i64().map_or(true, |n| !(1..=1_000_000).contains(&n)) {
                    m.wrong(&member.value, &ptr, &member.key, "Expect.SchemaVersion");
                }
            }
        }
    }
    if let Some(v) = root.get("build") {
        if let Some(obj) = m.object(v, "/build", "build") {
            m.keys(obj, "/build", &["lumalink", "self"]);
            m.required(obj, "/build", &["lumalink", "self"]);
            for key in ["lumalink", "self"] {
                if let Some(x) = obj.get(key) {
                    m.line(x, &format!("/build/{key}"), key, 1, 128);
                }
            }
        }
    }
    m.ctx.manifest = Some(root);
    m.ctx.facts = facts;
}

/// The format's minor as luma.json gives it: 0 for "1.0", 1 for "1.1", and 2 for "1.2" and when it does not read
/// (its own finding says so; no L222 is added for a format that is not there).
fn format_minor(root: &Value) -> u32 {
    match root.get("format").and_then(Value::as_str) {
        Some("1.0") => 0,
        Some("1.1") => 1,
        _ => 2,
    }
}

pub(crate) fn game(m: &mut M, root: &Value, facts: &mut Facts) {
    let Some(v) = root.get("game") else { return };
    let Some(obj) = m.object(v, "/game", "game") else { return };
    m.keys(obj, "/game", &["id", "regions"]);
    m.required(obj, "/game", &["id"]);
    if let Some(id) = obj.get("id") {
        if let Some(s) = m.string(id, "/game/id", "game/id") {
            if s != "RMG" {
                let found = match s.get(..3) {
                    Some("SB4") | Some("SB5") => p("Game.Galaxy2"),
                    _ => t(s),
                };
                m.at(207, id, "/game/id", vec![("found", found)]);
            }
        }
    }
    facts.regions = REGIONS.iter().map(|s| s.to_string()).collect();
    if let Some(regions) = obj.get("regions") {
        let chosen = m.choices(regions, "/game/regions", "game/regions", &REGIONS, "Expect.Region");
        facts.regions = chosen.iter().map(|s| s.to_string()).collect();
    }
    if let Some(region) = m.ctx.game().and_then(|g| g.region) {
        if !facts.regions.iter().any(|r| r == region) {
            let expected = facts.regions.join(", ");
            m.at(208, v, "/game", vec![("expected", t(expected)), ("found", t(region))]);
        }
    }
}

fn references(m: &mut M, root: &Value, facts: &mut Facts) {
    let own = m.ctx.mod_id.clone().unwrap_or_default();
    if let Some(v) = root.get("needs") {
        if let Some(items) = m.array(v, "/needs", "needs", 0, 64) {
            for (i, need) in items.iter().enumerate() {
                let ptr = format!("/needs/{i}");
                let Some(obj) = m.object(need, &ptr, "needs") else { continue };
                m.keys(obj, &ptr, &["id", "version"]);
                m.required(obj, &ptr, &["id"]);
                let id = obj.get("id").and_then(|x| m.id(x, &format!("{ptr}/id"), "needs/id")).map(str::to_string);
                let range = obj.get("version").and_then(|x| m.range(x, &format!("{ptr}/version"), "needs/version"));
                if let Some(id) = id {
                    if id == own {
                        m.wrong(obj.get("id").unwrap_or(obj), &format!("{ptr}/id"), "needs/id", "Expect.NotSelf");
                    } else {
                        facts.needs.push((id, range));
                    }
                }
            }
        }
    }
    if let Some(v) = root.get("conflicts") {
        if let Some(items) = m.array(v, "/conflicts", "conflicts", 0, 64) {
            for (i, c) in items.iter().enumerate() {
                let ptr = format!("/conflicts/{i}");
                let Some(obj) = m.object(c, &ptr, "conflicts") else { continue };
                m.keys(obj, &ptr, &["id", "why"]);
                m.required(obj, &ptr, &["id", "why"]);
                if let Some(x) = obj.get("id") {
                    if m.id(x, &format!("{ptr}/id"), "conflicts/id") == Some(own.as_str()) {
                        m.wrong(x, &format!("{ptr}/id"), "conflicts/id", "Expect.NotSelf");
                    }
                }
                if let Some(x) = obj.get("why") {
                    m.line(x, &format!("{ptr}/why"), "conflicts/why", 1, 200);
                }
            }
        }
    }
    if let Some(v) = root.get("load") {
        if let Some(obj) = m.object(v, "/load", "load") {
            m.keys(obj, "/load", &["after", "before"]);
            let mut lists: [Vec<String>; 2] = [Vec::new(), Vec::new()];
            for (n, key) in ["after", "before"].iter().enumerate() {
                let Some(list) = obj.get(key) else { continue };
                let ptr = format!("/load/{key}");
                let Some(items) = m.array(list, &ptr, &format!("load/{key}"), 0, 64) else { continue };
                for (i, x) in items.iter().enumerate() {
                    if let Some(id) = m.id(x, &format!("{ptr}/{i}"), &format!("load/{key}")) {
                        if id == own {
                            m.at(212, x, &format!("{ptr}/{i}"), vec![("found", t(format!("{own} → {own}")))]);
                        }
                        lists[n].push(id.to_string());
                    }
                }
            }
            for id in &lists[0] {
                if lists[1].contains(id) {
                    m.at(212, obj, "/load", vec![("found", t(format!("{own} → {id} → {own}")))]);
                }
            }
        }
    }
    if let Some(v) = root.get("takes_over") {
        if let Some(items) = m.array(v, "/takes_over", "takes_over", 0, 16) {
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/takes_over/{i}");
                let Some(id) = m.id(x, &ptr, "takes_over") else { continue };
                if id == own {
                    m.at(213, x, &ptr, vec![("found", t(id)), ("why", p("TakesOver.Self"))]);
                } else if m.ctx.input.installed.iter().any(|o| o.id == id && o.on) {
                    m.at(213, x, &ptr, vec![("found", t(id)), ("why", p("TakesOver.On"))]);
                }
            }
        }
    }
}

fn options(m: &mut M, root: &Value, facts: &mut Facts) {
    option_list(m, root, facts);
    option_links(m, root, facts);
}

fn option_list(m: &mut M, root: &Value, facts: &mut Facts) {
    let facts_minor = facts.format_minor;
    let Some(v) = root.get("options") else { return };
    let Some(items) = m.array(v, "/options", "options", 0, MAX_OPTIONS) else { return };
    for (i, o) in items.iter().enumerate() {
        let ptr = format!("/options/{i}");
        let Some(obj) = m.object(o, &ptr, "options") else { continue };
        let kind = obj.get("kind").and_then(Value::as_str).unwrap_or("");
        let by_kind: &[&str] = match kind {
            "choice" => &["values", "value_names"],
            "number" => &["min", "max", "step"],
            "text" => &["max_length"],
            _ => &[],
        };
        let optional: &[&str] = match kind {
            "choice" => &["value_images", "preview"],
            "number" => &["display", "unit"],
            "color" => &["alpha"],
            _ => &[],
        };
        // Every kind but a button, which has no value, has a default: a text option's within max_length, a key
        // option's a control the game names.
        let mut required = vec!["key", "kind", "name"];
        if kind != "button" {
            required.push("default");
        }
        required.extend_from_slice(by_kind);
        let allowed: Vec<&str> = required
            .iter()
            .chain(optional)
            .chain(&["section", "help", "enabled_when", "visible_when", "disabled_reason"])
            .copied()
            .collect();
        m.keys(obj, &ptr, &allowed);
        m.required(obj, &ptr, &required);
        for member in obj.members() {
            let key = member.key.as_str();
            if OPTION_KEYS_1_2.contains(&key) && allowed.contains(&key) {
                m.needs(2, facts_minor, &member.value, &format!("{ptr}/{key}"), &format!("options/{key}"));
            }
        }
        let key = obj.get("key").and_then(|k| {
            let s = m.string(k, &format!("{ptr}/key"), "options/key")?;
            if key_ok(s) {
                Some(s.to_string())
            } else {
                m.wrong(k, &format!("{ptr}/key"), "options/key", "Expect.Key");
                None
            }
        });
        let shown = key.clone().unwrap_or_else(|| i.to_string());
        if let Some(k) = &key {
            if facts.options.iter().any(|o| &o.key == k) {
                m.at(210, obj, &ptr, vec![("key", t(k.clone())), ("why", p("Option.Twice"))]);
            }
        }
        if let Some(x) = obj.get("kind") {
            if let Some(s) = m.string(x, &format!("{ptr}/kind"), "options/kind") {
                if !options::KINDS.contains(&s) {
                    m.wrong(x, &format!("{ptr}/kind"), "options/kind", "Expect.OptionKind");
                } else if options::KINDS_1_2.contains(&s) {
                    m.needs(2, facts_minor, x, &format!("{ptr}/kind"), "options/kind");
                }
            }
        }
        if let Some(x) = obj.get("name") {
            m.line(x, &format!("{ptr}/name"), "options/name", 1, 64);
        }
        for (key, most) in [("section", MAX_SECTION), ("help", 200), ("disabled_reason", 160)] {
            if let Some(x) = obj.get(key) {
                m.line(x, &format!("{ptr}/{key}"), &format!("options/{key}"), 1, most);
            }
        }
        if let Some(x) = obj.get("disabled_reason") {
            if obj.get("enabled_when").is_none() {
                m.at(210, x, &format!("{ptr}/disabled_reason"), vec![("key", t(shown.clone())), ("why", p("Option.ReasonNoRule"))]);
            }
        }
        let default = obj.get("default");
        let mut alpha = false;
        let mut values = Vec::new();
        match kind {
            "choice" => {
                if let Some(x) = obj.get("values") {
                    if let Some(list) = m.array(x, &format!("{ptr}/values"), "options/values", 1, 64) {
                        for (j, val) in list.iter().enumerate() {
                            let vp = format!("{ptr}/values/{j}");
                            let Some(s) = m.string(val, &vp, "options/values") else { continue };
                            if !key_ok(s) {
                                m.wrong(val, &vp, "options/values", "Expect.Key");
                            } else if values.iter().any(|v: &String| v == s) {
                                m.at(210, val, &vp, vec![("key", t(shown.clone())), ("why", p("Option.ValueTwice")), ("value", t(s))]);
                            } else {
                                values.push(s.to_string());
                            }
                        }
                    }
                }
                if let Some(x) = obj.get("value_names") {
                    let np = format!("{ptr}/value_names");
                    if let Some(names) = m.object(x, &np, "options/value_names") {
                        for member in names.members() {
                            let mp = format!("{np}/{}", seg(&member.key));
                            if !values.contains(&member.key) {
                                m.ctx.add(210, FILE, Some(member.key_pos), Some(&mp), vec![("key", t(shown.clone())), ("why", p("Option.NameOfNoValue")), ("value", t(member.key.clone()))]);
                            }
                            m.line(&member.value, &mp, "options/value_names", 1, 64);
                        }
                        for value in &values {
                            if names.get(value).is_none() {
                                m.at(210, x, &np, vec![("key", t(shown.clone())), ("why", p("Option.ValueUnnamed")), ("value", t(value.clone()))]);
                            }
                        }
                    }
                }
                if let Some(d) = default {
                    if let Some(s) = m.string(d, &format!("{ptr}/default"), "options/default") {
                        if !values.is_empty() && !values.iter().any(|v| v == s) {
                            m.at(210, d, &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p("Option.DefaultNotAValue")), ("value", t(s))]);
                        }
                    }
                }
                if let Some(x) = obj.get("value_images") {
                    let ip = format!("{ptr}/value_images");
                    if let Some(images) = m.object(x, &ip, "options/value_images") {
                        for member in images.members() {
                            let mp = format!("{ip}/{}", seg(&member.key));
                            if !values.contains(&member.key) {
                                m.ctx.add(210, FILE, Some(member.key_pos), Some(&mp), vec![("key", t(shown.clone())), ("why", p("Option.ImageOfNoValue")), ("value", t(member.key.clone()))]);
                            }
                            // The picture itself: media().
                            m.string(&member.value, &mp, "options/value_images");
                        }
                    }
                }
                if let Some(x) = obj.get("preview") {
                    let pp = format!("{ptr}/preview");
                    if let Some(preview) = m.object(x, &pp, "options/preview") {
                        m.keys(preview, &pp, &["kind", "mii_option"]);
                        m.required(preview, &pp, &["kind", "mii_option"]);
                        if let Some(k) = preview.get("kind") {
                            if k.as_str() != Some("mii_body") {
                                m.wrong(k, &format!("{pp}/kind"), "options/preview/kind", "Expect.Preview");
                            }
                        }
                    }
                }
            }
            "number" => {
                let num = |m: &mut M, key: &str| -> Option<f64> {
                    let x = obj.get(key)?;
                    match x.as_f64() {
                        Some(n) => Some(n),
                        None => {
                            m.wrong(x, &format!("{ptr}/{key}"), &format!("options/{key}"), "Expect.Number");
                            None
                        }
                    }
                };
                let (min, max, step, d) = (num(m, "min"), num(m, "max"), num(m, "step"), num(m, "default"));
                if let (Some(min), Some(max)) = (min, max) {
                    if min >= max {
                        m.at(210, obj, &ptr, vec![("key", t(shown.clone())), ("why", p("Option.MinNotBelowMax"))]);
                    }
                    if let Some(d) = d {
                        if d < min || d > max {
                            m.at(210, obj.get("default").unwrap_or(obj), &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p("Option.DefaultOutside"))]);
                        } else if let Some(step) = step.filter(|s| *s > 0.0) {
                            let steps = (d - min) / step;
                            if (steps - steps.round()).abs() > 1e-9 * steps.abs().max(1.0) {
                                m.at(210, obj.get("default").unwrap_or(obj), &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p("Option.DefaultOffStep"))]);
                            }
                        }
                    }
                }
                if let Some(step) = step {
                    if step <= 0.0 {
                        m.at(210, obj.get("step").unwrap_or(obj), &format!("{ptr}/step"), vec![("key", t(shown.clone())), ("why", p("Option.StepNotPositive"))]);
                    }
                }
                if let Some(x) = obj.get("display") {
                    if x.as_str() != Some("slider") {
                        m.wrong(x, &format!("{ptr}/display"), "options/display", "Expect.Display");
                    }
                }
                if let Some(x) = obj.get("unit") {
                    m.line(x, &format!("{ptr}/unit"), "options/unit", 1, 8);
                }
            }
            "color" => {
                if let Some(x) = obj.get("alpha") {
                    match x.as_bool() {
                        Some(on) => alpha = on,
                        None => m.wrong(x, &format!("{ptr}/alpha"), "options/alpha", "Expect.Bool"),
                    }
                }
                if let Some(d) = default {
                    if let Some(s) = m.string(d, &format!("{ptr}/default"), "options/default") {
                        if options::color_value(s, alpha).is_none() {
                            let why = if alpha { "Option.DefaultColorAlpha" } else { "Option.DefaultColor" };
                            m.at(210, d, &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p(why))]);
                        }
                    }
                }
            }
            "mii" => {
                if let Some(d) = default {
                    if m.string(d, &format!("{ptr}/default"), "options/default").is_some_and(|s| !s.is_empty()) {
                        m.at(210, d, &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p("Option.DefaultMii"))]);
                    }
                }
            }
            "toggle" => {
                if let Some(d) = default {
                    if d.as_bool().is_none() {
                        m.wrong(d, &format!("{ptr}/default"), "options/default", "Expect.Bool");
                    }
                }
            }
            "text" => {
                let max = obj.get("max_length").and_then(|x| match x.as_i64() {
                    Some(n) if (1..=256).contains(&n) => Some(n as usize),
                    _ => {
                        m.wrong(x, &format!("{ptr}/max_length"), "options/max_length", "Expect.MaxLength");
                        None
                    }
                });
                if let (Some(d), Some(max)) = (default, max) {
                    if let Some(s) = m.string(d, &format!("{ptr}/default"), "options/default") {
                        // Code points, and one line: no newline or other control character (spaces are the mod's).
                        if s.chars().count() > max || s.chars().any(char::is_control) {
                            m.at(210, d, &format!("{ptr}/default"), vec![("key", t(shown.clone())), ("why", p("Option.DefaultTooLong"))]);
                        }
                    }
                }
            }
            "key" => {
                if let Some(d) = default {
                    let dp = format!("{ptr}/default");
                    // One binding, or (1.1) one for the keyboard and mouse and one for a pad.
                    let mut each: Vec<(&Value, String, &str)> = Vec::new();
                    match &d.kind {
                        Kind::Object(_) => {
                            if m.needs_1_1(facts_minor, d, &dp, "options/default") {
                                m.keys(d, &dp, &["keyboard", "pad"]);
                                if d.get("keyboard").is_none() && d.get("pad").is_none() {
                                    m.at(210, d, &dp, vec![("key", t(shown.clone())), ("why", p("Option.KeyDefaultEmpty"))]);
                                }
                                for device in ["keyboard", "pad"] {
                                    if let Some(x) = d.get(device) {
                                        each.push((x, format!("{dp}/{device}"), device));
                                    }
                                }
                            }
                        }
                        _ => each.push((d, dp.clone(), "")),
                    }
                    for (x, xp, device) in each {
                        let Some(s) = m.string(x, &xp, "options/default") else { continue };
                        let on_keyboard = s.starts_with("key:") || s.starts_with("mouse:");
                        let fits = match device {
                            "keyboard" => on_keyboard,
                            "pad" => !on_keyboard,
                            _ => true,
                        };
                        match key_default(s) {
                            Ok(_) if !fits => m.at(210, x, &xp, vec![("key", t(shown.clone())), ("why", p("Option.KeyDefaultDevice")), ("value", t(s))]),
                            Ok(true) => {
                                m.needs_1_1(facts_minor, x, &xp, "options/default");
                            }
                            Ok(false) => {}
                            Err(why) => m.at(210, x, &xp, vec![("key", t(shown.clone())), ("why", p(why)), ("value", t(s))]),
                        }
                    }
                }
            }
            _ => {}
        }
        if let Some(k) = key {
            facts.options.push(OptionFacts { key: k, kind: kind.to_string(), values, alpha });
        }
    }
}

/// What one option says of another, once all are read: the rules of `enabled_when` and `visible_when` (and no circle of
/// them), and a preview's Mii option.
fn option_links(m: &mut M, root: &Value, facts: &Facts) {
    let Some(items) = root.get("options").filter(|v| v.is_array()).map(Value::items) else { return };
    let mut uses: std::collections::BTreeMap<&str, Vec<(String, json::Pos, String)>> = std::collections::BTreeMap::new();
    for (i, obj) in items.iter().enumerate().take(MAX_OPTIONS) {
        if !obj.is_object() {
            continue;
        }
        let ptr = format!("/options/{i}");
        let own = obj.get("key").and_then(Value::as_str).unwrap_or("");
        let shown = if own.is_empty() { i.to_string() } else { own.to_string() };
        for key in ["enabled_when", "visible_when"] {
            let Some(x) = obj.get(key) else { continue };
            let mut named = Vec::new();
            rule(m, facts, x, &format!("{ptr}/{key}"), &shown, 1, &mut named);
            for (other, pos, at) in named {
                if other == own {
                    m.ctx.add(210, FILE, Some(pos), Some(&at), vec![("key", t(shown.clone())), ("why", p("Option.RuleSelf"))]);
                } else {
                    uses.entry(own).or_default().push((other, pos, at));
                }
            }
        }
        if let Some(x) = obj.get("preview").and_then(|v| v.get("mii_option")) {
            let at = format!("{ptr}/preview/mii_option");
            if let Some(name) = m.string(x, &at, "options/preview/mii_option") {
                if !facts.options.iter().any(|o| o.key == name && o.kind == "mii") {
                    m.at(210, x, &at, vec![("key", t(shown.clone())), ("why", p("Option.PreviewMii")), ("value", t(name))]);
                }
            }
        }
    }
    // A circle: an option whose rules lead back to it. Said once, at the first of its options.
    let mut said: BTreeSet<&str> = BTreeSet::new();
    for (&start, _) in &uses {
        if said.contains(start) {
            continue;
        }
        let mut seen: BTreeSet<&str> = BTreeSet::new();
        let mut todo: Vec<&str> = vec![start];
        while let Some(at) = todo.pop() {
            for (other, _, _) in uses.get(at).into_iter().flatten() {
                if seen.insert(other.as_str()) {
                    todo.push(other.as_str());
                }
            }
        }
        if !seen.contains(start) {
            continue;
        }
        said.extend(seen);
        let (other, pos, at) = &uses[start][0];
        m.ctx.add(210, FILE, Some(*pos), Some(at), vec![("key", t(start)), ("why", p("Option.RuleCircle")), ("value", t(other.clone()))]);
    }
}

/// One rule of `shown`'s `enabled_when` or `visible_when`, at depth `depth`; `named` collects the options it names.
fn rule(m: &mut M, facts: &Facts, v: &Value, ptr: &str, shown: &str, depth: usize, named: &mut Vec<(String, json::Pos, String)>) {
    let bad = |m: &mut M, v: &Value, ptr: &str| m.at(210, v, ptr, vec![("key", t(shown)), ("why", p("Option.RuleShape"))]);
    if !v.is_object() || depth > options::MAX_RULE_DEPTH {
        bad(m, v, ptr);
        return;
    }
    for group in ["all", "any"] {
        if let Some(list) = v.get(group) {
            let at = format!("{ptr}/{group}");
            if v.members().len() != 1 || !list.is_array() || list.items().is_empty() || list.items().len() > options::MAX_RULES {
                bad(m, v, ptr);
                return;
            }
            for (i, item) in list.items().iter().enumerate() {
                rule(m, facts, item, &format!("{at}/{i}"), shown, depth + 1, named);
            }
            return;
        }
    }
    m.keys(v, ptr, &["option", "equals", "not_equals", "not_empty", "in"]);
    let comparisons: Vec<&str> = options::COMPARISONS.iter().copied().filter(|c| v.get(c).is_some()).collect();
    let (Some(name), [comparison]) = (v.get("option"), comparisons.as_slice()) else {
        bad(m, v, ptr);
        return;
    };
    let at = format!("{ptr}/option");
    let Some(name_text) = m.string(name, &at, "options/enabled_when/option") else { return };
    named.push((name_text.to_string(), name.pos, at.clone()));
    let Some(other) = facts.options.iter().find(|o| o.key == name_text) else {
        m.at(210, name, &at, vec![("key", t(shown)), ("why", p("Option.RuleNoOption")), ("value", t(name_text))]);
        return;
    };
    if other.kind == "button" || other.kind == "key" {
        m.at(210, name, &at, vec![("key", t(shown)), ("why", p("Option.RuleNoValue")), ("value", t(name_text))]);
        return;
    }
    let Some(x) = v.get(comparison) else { return };
    let at = format!("{ptr}/{comparison}");
    let fits = |w: &Value| match other.kind.as_str() {
        "toggle" => w.as_bool().is_some(),
        "number" => w.as_f64().is_some(),
        "choice" => w.as_str().is_some_and(|s| other.values.iter().any(|v| v == s)),
        "text" => w.as_str().is_some(),
        "color" => w.as_str().is_some_and(|s| options::color_value(s, other.alpha).is_some()),
        "mii" => w.as_str().is_some_and(|s| options::mii_value(s).is_some()),
        // A kind that is wrong is said at it.
        _ => true,
    };
    let ok = match *comparison {
        "not_empty" => x.as_bool() == Some(true) && matches!(other.kind.as_str(), "text" | "mii"),
        "in" => x.is_array() && !x.items().is_empty() && x.items().len() <= 64 && x.items().iter().all(fits),
        _ => fits(x),
    };
    if !ok {
        m.at(210, x, &at, vec![("key", t(shown)), ("why", p("Option.RuleValue")), ("value", t(name_text))]);
    }
}

fn text(m: &mut M, root: &Value, facts: &Facts) {
    let Some(v) = root.get("text") else { return };
    let Some(obj) = m.object(v, "/text", "text") else { return };
    let extra: Vec<String> = m.ctx.game().map(|g| g.extra_languages.to_vec()).unwrap_or_default();
    // The permissions the mod asks for, by name as `permissions` writes them (its rules say each fault there).
    let asked: Vec<&str> = root
        .get("permissions")
        .filter(|v| v.is_array())
        .map(|v| v.items().iter().filter_map(|x| x.get("name").and_then(|n| n.as_str())).collect())
        .unwrap_or_default();
    for member in obj.members() {
        let ptr = format!("/text/{}", seg(&member.key));
        if !LANGUAGES.contains(&member.key.as_str()) && !extra.contains(&member.key) {
            m.ctx.add(214, FILE, Some(member.key_pos), Some(&ptr), vec![("found", t(member.key.clone()))]);
        }
        let Some(lang) = m.object(&member.value, &ptr, &member.key) else { continue };
        m.keys(lang, &ptr, &["name", "summary", "options", "permissions", "description", "sections"]);
        // 1.2: a section's title in this language, keyed by the title `section` writes.
        if let Some(x) = lang.get("sections") {
            let sp = format!("{ptr}/sections");
            if m.needs(2, facts.format_minor, x, &sp, "text/sections") {
                if let Some(titles) = m.object(x, &sp, "text/sections") {
                    let used: Vec<&str> = root
                        .get("options")
                        .map(|v| v.items().iter().filter_map(|o| o.get("section").and_then(Value::as_str)).collect())
                        .unwrap_or_default();
                    for title in titles.members() {
                        let tp = format!("{sp}/{}", seg(&title.key));
                        if !used.contains(&title.key.as_str()) {
                            m.ctx.add(202, FILE, Some(title.key_pos), Some(&tp), vec![("key", t(title.key.clone()))]);
                        }
                        m.line(&title.value, &tp, "text/sections", 1, MAX_SECTION);
                    }
                }
            }
        }
        if let Some(x) = lang.get("description") {
            m.needs_1_1(facts.format_minor, x, &format!("{ptr}/description"), "text/description");
        }
        if let Some(x) = lang.get("name") {
            m.line(x, &format!("{ptr}/name"), "text/name", 1, 64);
        }
        if let Some(x) = lang.get("summary") {
            m.line(x, &format!("{ptr}/summary"), "text/summary", 1, 200);
        }
        // Each permission's `why` in this language, keyed by the permission's name: its own object, so a permission
        // and an option of one name never meet. A reason for a permission the mod does not ask is an unknown key.
        if let Some(why) = lang.get("permissions") {
            let wp = format!("{ptr}/permissions");
            if let Some(why) = m.object(why, &wp, "text/permissions") {
                let names: Vec<String> = why.members().iter().map(|w| w.key.clone()).collect();
                m.keys(why, &wp, &names.iter().map(String::as_str).filter(|n| asked.contains(n)).collect::<Vec<_>>());
                for w in why.members() {
                    m.line(&w.value, &format!("{wp}/{}", seg(&w.key)), "text/permissions", 1, 200);
                }
            }
        }
        let Some(opts) = lang.get("options") else { continue };
        let op = format!("{ptr}/options");
        let Some(opts) = m.object(opts, &op, "text/options") else { continue };
        for o in opts.members() {
            let p2 = format!("{op}/{}", seg(&o.key));
            let Some(known) = facts.options.iter().find(|f| f.key == o.key) else {
                m.ctx.add(210, FILE, Some(o.key_pos), Some(&p2), vec![("key", t(o.key.clone())), ("why", p("Option.TextOfNoOption"))]);
                continue;
            };
            let Some(entry) = m.object(&o.value, &p2, &o.key) else { continue };
            m.keys(entry, &p2, &["name", "value_names", "help", "disabled_reason"]);
            for (key, most) in [("help", 200), ("disabled_reason", 160)] {
                if let Some(x) = entry.get(key) {
                    let at = format!("{p2}/{key}");
                    if m.needs(2, facts.format_minor, x, &at, &format!("text/options/{key}")) {
                        m.line(x, &at, &format!("text/options/{key}"), 1, most);
                    }
                }
            }
            if let Some(x) = entry.get("name") {
                m.line(x, &format!("{p2}/name"), "text/options/name", 1, 64);
            }
            if let Some(x) = entry.get("value_names") {
                let np = format!("{p2}/value_names");
                if let Some(names) = m.object(x, &np, "value_names") {
                    for n in names.members() {
                        if !known.values.contains(&n.key) {
                            m.ctx.add(210, FILE, Some(n.key_pos), Some(&format!("{np}/{}", seg(&n.key))), vec![("key", t(o.key.clone())), ("why", p("Option.NameOfNoValue")), ("value", t(n.key.clone()))]);
                        }
                        m.line(&n.value, &format!("{np}/{}", seg(&n.key)), "value_names", 1, 64);
                    }
                }
            }
        }
    }
}

pub use crate::names::PERMISSIONS;

/// The most hosts `net.internet` may list (services/registry.md 5.1).
pub const MAX_HOSTS: usize = 32;
/// The most TLS roots a net permission may add, and the most bytes of each file (services/net.md 7).
pub const MAX_ROOTS: usize = 8;
pub const MAX_ROOT_BYTES: u64 = 64 << 10;

/// A host `net.internet` may reach (services/registry.md 5.1): `*` alone, a name (`api.example.org`), a name
/// under a domain (`*.example.org`), or an IPv4 address in dotted digits. No port, no IPv6 literal. Letters of either
/// case: the host lowercases them (consent.md 1.2).
pub fn permission_host_ok(host: &str) -> bool {
    if host == "*" {
        return true;
    }
    if ipv4_ok(host) {
        return true;
    }
    let (wild, name) = match host.strip_prefix("*.") {
        Some(rest) => (true, rest),
        None => (false, host),
    };
    let labels: Vec<&str> = name.split('.').collect();
    let label_ok = |l: &str| l.len() <= 63 && !l.is_empty() && !l.starts_with('-') && !l.ends_with('-') && l.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-');
    // A last label of digits only is an address, not a name: `1.2.3` is neither, and `*.` takes a domain, not an address.
    !name.is_empty()
        && name.len() <= 253
        && labels.iter().all(|l| label_ok(l))
        && !labels.last().is_some_and(|l| l.bytes().all(|b| b.is_ascii_digit()))
        && (!wild || !ipv4_ok(name))
}

/// Four decimal numbers from 0 to 255 joined by `.`, without leading zeros (`010` reads as octal in some resolvers).
fn ipv4_ok(s: &str) -> bool {
    let parts: Vec<&str> = s.split('.').collect();
    parts.len() == 4
        && parts.iter().all(|x| !x.is_empty() && x.len() <= 3 && x.bytes().all(|b| b.is_ascii_digit()) && (x.len() == 1 || !x.starts_with('0')) && x.parse::<u16>().is_ok_and(|n| n <= 255))
}

fn permissions(m: &mut M, root: &Value, facts: &mut Facts) {
    let Some(v) = root.get("permissions") else { return };
    let Some(items) = m.array(v, "/permissions", "permissions", 0, PERMISSIONS.len()) else { return };
    for (i, x) in items.iter().enumerate() {
        let ptr = format!("/permissions/{i}");
        let Some(obj) = m.object(x, &ptr, "permissions") else { continue };
        m.keys(obj, &ptr, &["name", "why", "hosts", "roots"]);
        m.required(obj, &ptr, &["name"]);
        let Some(name) = obj.get("name").and_then(|n| m.string(n, &format!("{ptr}/name"), "permissions/name")).map(str::to_string) else {
            continue;
        };
        if facts.permissions.contains(&name) {
            m.at(211, obj, &ptr, vec![("key", t(name.clone())), ("why", p("Perm.Twice"))]);
        }
        // The closed list; the `net` of revision 1 became two permissions (revision 3). A `test.` name is a test
        // service's (services/registry.md 14), which only a test run provides: a Note, L219.
        let test = name.starts_with("test.") && crate::names::service_name_ok(&name);
        let known = test || PERMISSIONS.contains(&name.as_str());
        if name == "net" {
            m.at(211, obj, &ptr, vec![("key", t(name.clone())), ("why", p("Perm.NetSplit"))]);
        } else if test {
            m.at(219, obj, &ptr, vec![("key", t(name.clone()))]);
        } else if !known {
            m.at(211, obj, &ptr, vec![("key", t(name.clone())), ("why", p("Perm.Unknown"))]);
        }
        match obj.get("why") {
            None => m.at(211, obj, &ptr, vec![("key", t(name.clone())), ("why", p("Perm.NoWhy"))]),
            Some(w) => {
                m.line(w, &format!("{ptr}/why"), "permissions/why", 1, 200);
            }
        }
        match (name.as_str(), obj.get("hosts")) {
            ("net.internet", None) => m.at(211, obj, &ptr, vec![("key", t(name.clone())), ("why", p("Perm.NetHosts"))]),
            ("net.internet", Some(h)) => {
                let hp = format!("{ptr}/hosts");
                if !h.is_array() {
                    m.wrong(h, &hp, "permissions/hosts", "Expect.Array");
                // None: every server is asked for in play (net.internet's request_host, net 1.5).
                } else if h.items().len() > MAX_HOSTS {
                    m.at(211, h, &hp, vec![("key", t(name.clone())), ("why", p("Perm.HostCount"))]);
                }
                let mut seen: Vec<String> = Vec::new();
                for (j, host) in h.items().iter().enumerate() {
                    let at = format!("{hp}/{j}");
                    let Some(s) = m.string(host, &at, "permissions/hosts") else { continue };
                    if !permission_host_ok(s) {
                        m.wrong(host, &at, "permissions/hosts", "Expect.Host");
                        continue;
                    }
                    let lower = s.to_ascii_lowercase();
                    if seen.contains(&lower) {
                        m.at(211, host, &at, vec![("key", t(name.clone())), ("why", p("Perm.HostTwice"))]);
                    } else {
                        seen.push(lower);
                    }
                }
            }
            // A revision-1 `net` had hosts: NetSplit says it already.
            (_, Some(_)) if name == "net" => {}
            (_, Some(h)) => m.at(211, h, &format!("{ptr}/hosts"), vec![("key", t(name.clone())), ("why", p("Perm.HostsOnlyNet"))]),
            _ => {}
        }
        if let Some(r) = obj.get("roots") {
            roots(m, &name, r, &format!("{ptr}/roots"));
        }
        if known && !facts.permissions.contains(&name) {
            facts.permission_at.push((name.clone(), obj.pos, ptr.clone()));
        }
        facts.permissions.insert(name);
    }
}

/// A net permission's `roots` (services/net.md 7): 1 to MAX_ROOTS files of the package under `certs/`, each once, each
/// at most MAX_ROOT_BYTES and holding a PEM certificate: the TLS roots the mod adds for its own hosts. Only on
/// `net.local` and `net.internet`. Every fault is L211, the file named.
fn roots(m: &mut M, name: &str, r: &Value, rp: &str) {
    let fail = |m: &mut M, v: &Value, at: &str, why: &'static str, entry: &str| {
        m.at(211, v, at, vec![("key", t(name.to_string())), ("why", p(why)), ("entry", t(entry.to_string()))]);
    };
    if !matches!(name, "net.local" | "net.internet") {
        fail(m, r, rp, "Perm.RootsOnlyNet", "");
        return;
    }
    if !r.is_array() {
        m.wrong(r, rp, "permissions/roots", "Expect.Array");
        return;
    }
    if r.items().is_empty() || r.items().len() > MAX_ROOTS {
        fail(m, r, rp, "Perm.RootCount", "");
    }
    let mut seen: Vec<&str> = Vec::new();
    for (j, x) in r.items().iter().enumerate() {
        let at = format!("{rp}/{j}");
        let Some(path) = m.string(x, &at, "permissions/roots") else { continue };
        let inside = path.strip_prefix("certs/").is_some_and(|rest| !rest.is_empty())
            && super::container::name_problem(path).is_none()
            && path.split('/').all(|part| !part.is_empty() && part != "." && part != "..");
        if !inside {
            fail(m, x, &at, "Perm.RootPath", path);
            continue;
        }
        if seen.contains(&path) {
            fail(m, x, &at, "Perm.RootTwice", path);
            continue;
        }
        seen.push(path);
        let Some(index) = m.ctx.m.index_of(path) else {
            fail(m, x, &at, "Perm.RootMissing", path);
            continue;
        };
        if m.ctx.m.items[index].size > MAX_ROOT_BYTES {
            fail(m, x, &at, "Perm.RootSize", path);
            continue;
        }
        // Each certificate of the file read as the game's TLS reads it when the mod first connects.
        match m.ctx.m.get(index, MAX_ROOT_BYTES) {
            Ok(data) => {
                if let Err(why) = crate::certificate::roots_problem(&data) {
                    fail(m, x, &at, why, path);
                }
            }
            Err(_) => fail(m, x, &at, "Perm.RootNotPem", path),
        }
    }
}

/// `renderer` (luma.md revision 4): `trace`, whether the mod's draw.native shapes may be given to the tracer (true or
/// false), and `{"features": [...]}`, the renderer features the mod cannot do without, 1 to 64
/// names, each once. With the game's list (the self-description's `renderer.features`) a name not on it is L204; with
/// it and this device's features (start-check.md 3), a feature the device lacks is L806 and the mod is off. Without the
/// list L806 is not checked; without the device's features (LumaLink) it is not checked either: the game checks it
/// at every start.
fn renderer(m: &mut M, root: &Value) {
    let Some(v) = root.get("renderer") else { return };
    let Some(obj) = m.object(v, "/renderer", "renderer") else { return };
    m.keys(obj, "/renderer", &["features", "trace"]);
    if let Some(trace) = obj.get("trace") {
        if trace.as_bool().is_none() {
            m.wrong(trace, "/renderer/trace", "renderer/trace", "Expect.Bool");
        }
    } else {
        m.required(obj, "/renderer", &["features"]); // one of the two, or the key says nothing
    }
    let Some(list) = obj.get("features") else { return };
    let Some(items) = m.array(list, "/renderer/features", "renderer/features", 1, crate::names::MAX_FEATURES) else { return };
    let known = m.ctx.game().and_then(|g| g.names).and_then(|n| n.renderer_features.clone());
    let device: Option<Vec<String>> = m.ctx.game().and_then(|g| g.device_features).map(<[String]>::to_vec);
    let mut seen: BTreeSet<&str> = BTreeSet::new();
    let mut wanted: Vec<(&Value, String, &str)> = Vec::new();
    for (i, item) in items.iter().enumerate() {
        let ip = format!("/renderer/features/{i}");
        let Some(s) = m.string(item, &ip, "renderer/features") else { continue };
        if !crate::names::feature_name_ok(s) {
            m.wrong(item, &ip, "renderer/features", "Expect.FeatureName");
        } else if !seen.insert(s) {
            m.at(204, item, &ip, vec![("key", t("renderer/features")), ("found", t(format!("\"{s}\""))), ("expected", p("Expect.Once"))]);
        } else if known.as_ref().is_some_and(|k| !k.contains(s)) {
            m.wrong(item, &ip, "renderer/features", "Expect.Feature");
        } else {
            wanted.push((item, ip, s));
        }
    }
    if wanted.is_empty() {
        return;
    }
    match (&known, &device) {
        (None, _) => m.ctx.not_checked(806, "Missing.RendererFeatures"),
        (Some(_), None) => m.ctx.not_checked(806, "Missing.Device"),
        (Some(_), Some(have)) => {
            for (item, ip, s) in wanted {
                if !have.iter().any(|h| h == s) {
                    m.at(806, item, &ip, vec![("feature", t(s))]);
                }
            }
        }
    }
}

/// `pre_standard`: the previous engine's keys, read by the game for now. Each key it carries is the Note L221 (a later
/// game does not read it); a key the previous engine never had is L202.
fn pre_standard(m: &mut M, root: &Value) {
    let Some(v) = root.get("pre_standard") else { return };
    let Some(obj) = m.object(v, "/pre_standard", "pre_standard") else { return };
    for member in obj.members() {
        let at = format!("/pre_standard/{}", seg(&member.key));
        if member.key == "layers" {
            let Some(layers) = m.object(&member.value, &at, "pre_standard/layers") else { continue };
            for layer in layers.members() {
                let lp = format!("{at}/{}", seg(&layer.key));
                let Some(keys) = m.object(&layer.value, &lp, "pre_standard/layers") else { continue };
                for key in keys.members() {
                    let kp = format!("{lp}/{}", seg(&key.key));
                    let shown = format!("pre_standard.layers.{}.{}", layer.key, key.key);
                    let known = listed(&PRE_STANDARD_LAYER, &key.key) || listed(&PRE_STANDARD_ROWS, &key.key);
                    match known {
                        true if key.key == "when" => {
                            let Some(when) = m.object(&key.value, &kp, "pre_standard/when") else { continue };
                            for w in when.members() {
                                let wp = format!("{kp}/{}", seg(&w.key));
                                if PRE_STANDARD_WHEN.contains(&w.key.as_str()) {
                                    m.pre_standard_note(w, &wp, format!("{shown}.{}", w.key));
                                } else {
                                    m.ctx.add(202, FILE, Some(w.key_pos), Some(&wp), vec![("key", t(w.key.clone()))]);
                                }
                            }
                        }
                        true => m.pre_standard_note(key, &kp, shown),
                        false => m.ctx.add(202, FILE, Some(key.key_pos), Some(&kp), vec![("key", t(key.key.clone()))]),
                    }
                }
            }
            continue;
        }
        if listed(&PRE_STANDARD_TOP, &member.key) || listed(&PRE_STANDARD_ROWS, &member.key) {
            m.pre_standard_note(member, &at, format!("pre_standard.{}", member.key));
        } else {
            m.ctx.add(202, FILE, Some(member.key_pos), Some(&at), vec![("key", t(member.key.clone()))]);
        }
    }
}

fn layers(m: &mut M, root: &Value, facts: &mut Facts) {
    let Some(v) = root.get("layers") else {
        // Default: one layer "base" when layers/base exists (luma.md 4).
        if m.ctx.m.items.iter().any(|i| i.name.starts_with("layers/base/") || i.name == "layers/base") {
            facts.layers.push(("base".into(), root.pos, String::new()));
        }
        return;
    };
    let Some(items) = m.array(v, "/layers", "layers", 0, 64) else { return };
    for (i, x) in items.iter().enumerate() {
        let ptr = format!("/layers/{i}");
        let Some(obj) = m.object(x, &ptr, "layers") else { continue };
        let named = obj.get("name").and_then(Value::as_str).map(str::to_string);
        m.keys_in(obj, &ptr, &["name", "when"], named.as_deref());
        m.required(obj, &ptr, &["name"]);
        let Some(name) = obj.get("name").and_then(|n| {
            let s = m.string(n, &format!("{ptr}/name"), "layers/name")?;
            if key_ok(s) {
                Some(s.to_string())
            } else {
                m.wrong(n, &format!("{ptr}/name"), "layers/name", "Expect.Key");
                None
            }
        }) else {
            continue;
        };
        if facts.layers.iter().any(|(l, _, _)| *l == name) {
            m.at(300, obj, &ptr, vec![("layer", t(name.clone())), ("why", p("Layer.Twice"))]);
            continue;
        }
        facts.layers.push((name.clone(), obj.pos, ptr.clone()));
        let Some(when) = obj.get("when") else { continue };
        let wp = format!("{ptr}/when");
        let Some(when) = m.object(when, &wp, "when") else { continue };
        m.keys_in(when, &wp, &["option", "region", "language", "platform", "code", "nebula"], Some(&name));
        if let Some(x) = when.get("nebula") {
            let np = format!("{wp}/nebula");
            if m.needs_1_1(facts.format_minor, x, &np, "when/nebula") {
                m.range(x, &np, "when/nebula");
            }
        }
        if when.members().is_empty() {
            m.at(301, when, &wp, vec![("layer", t(name.clone())), ("why", p("Layer.EmptyWhen"))]);
        }
        if let Some(o) = when.get("option") {
            let op = format!("{wp}/option");
            if let Some(o) = m.object(o, &op, "when/option") {
                for member in o.members() {
                    let mp = format!("{op}/{}", seg(&member.key));
                    let Some(option) = facts.options.iter().find(|f| f.key == member.key).cloned() else {
                        m.ctx.add(301, FILE, Some(member.key_pos), Some(&mp), vec![("layer", t(name.clone())), ("why", p("Layer.NoSuchOption")), ("value", t(member.key.clone()))]);
                        continue;
                    };
                    // The mod reads its text, key, color, mii and button options itself (services/mods.md); they choose no
                    // layer.
                    if matches!(option.kind.as_str(), "text" | "key" | "color" | "mii" | "button") {
                        m.ctx.add(301, FILE, Some(member.key_pos), Some(&mp), vec![("layer", t(name.clone())), ("why", p("Layer.OptionNotChoosing")), ("value", t(member.key.clone()))]);
                        continue;
                    }
                    let wanted: Vec<&Value> = match &member.value.kind {
                        Kind::Array(list) => list.iter().collect(),
                        _ => vec![&member.value],
                    };
                    if wanted.is_empty() {
                        m.at(301, &member.value, &mp, vec![("layer", t(name.clone())), ("why", p("Layer.EmptyList"))]);
                    }
                    for w in wanted {
                        let ok = match option.kind.as_str() {
                            "choice" => w.as_str().is_some_and(|s| option.values.iter().any(|v| v == s)),
                            "toggle" => w.as_bool().is_some(),
                            "number" => w.as_f64().is_some(),
                            _ => false,
                        };
                        if !ok {
                            m.at(301, w, &mp, vec![("layer", t(name.clone())), ("why", p("Layer.ValueNever")), ("value", t(member.key.clone()))]);
                        }
                    }
                }
            }
        }
        for (key, list, expected) in [("region", &REGIONS[..], "Expect.Region"), ("platform", &PLATFORMS[..], "Expect.Platform")] {
            if let Some(x) = when.get(key) {
                let chosen = m.choices(x, &format!("{wp}/{key}"), &format!("when/{key}"), list, expected);
                if key == "region" {
                    for r in chosen {
                        if !facts.regions.iter().any(|f| f == r) {
                            m.at(301, x, &format!("{wp}/{key}"), vec![("layer", t(name.clone())), ("why", p("Layer.RegionNotOfMod")), ("value", t(r))]);
                        }
                    }
                }
            }
        }
        if let Some(x) = when.get("language") {
            let extra: Vec<String> = m.ctx.game().map(|g| g.extra_languages.to_vec()).unwrap_or_default();
            let all: Vec<&str> = LANGUAGES.iter().copied().chain(extra.iter().map(String::as_str)).collect();
            m.choices(x, &format!("{wp}/language"), "when/language", &all, "Expect.Language");
        }
        if let Some(x) = when.get("code") {
            if x.as_bool() != Some(true) {
                m.wrong(x, &format!("{wp}/code"), "when/code", "Expect.True");
            }
        }
    }
}

fn code_key(m: &mut M, root: &Value, facts: &mut Facts) {
    let Some(v) = root.get("code") else { return };
    facts.has_code_key = true;
    let Some(obj) = m.object(v, "/code", "code") else { return };
    m.keys(obj, "/code", &["platforms", "libraries"]);
    m.required(obj, "/code", &["platforms"]);
    if let Some(x) = obj.get("platforms") {
        facts.code_platforms = m.choices(x, "/code/platforms", "code/platforms", &PLATFORMS, "Expect.Platform").iter().map(|s| s.to_string()).collect();
    }
    if let Some(x) = obj.get("libraries") {
        if let Some(libs) = m.object(x, "/code/libraries", "code/libraries") {
            for member in libs.members() {
                let lp = format!("/code/libraries/{}", seg(&member.key));
                if !facts.code_platforms.contains(&member.key) {
                    m.ctx.add(204, FILE, Some(member.key_pos), Some(&lp), vec![("key", t(member.key.clone())), ("found", t(member.key.clone())), ("expected", p("Expect.ListedPlatform"))]);
                }
                if let Some(list) = m.array(&member.value, &lp, &member.key, 1, 16) {
                    for (j, f) in list.iter().enumerate() {
                        let fp = format!("{lp}/{j}");
                        if let Some(s) = m.string(f, &fp, "code/libraries") {
                            if s.contains('/') || s.starts_with("mod.") || super::container::name_problem(s).is_some() {
                                m.wrong(f, &fp, "code/libraries", "Expect.LibraryName");
                            }
                        }
                    }
                }
            }
        }
    }
}

/// L204 for `credits`, `categories` and `tags` (format 1.1; L222 with 1.0, said by the key check).
pub(crate) fn presentation(m: &mut M, root: &Value) {
    if let Some(v) = root.get("credits") {
        if let Some(items) = m.array(v, "/credits", "credits", 1, 32) {
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/credits/{i}");
                let Some(obj) = m.object(x, &ptr, "credits") else { continue };
                m.keys(obj, &ptr, &["name", "role"]);
                m.required(obj, &ptr, &["name", "role"]);
                for key in ["name", "role"] {
                    if let Some(s) = obj.get(key) {
                        m.line(s, &format!("{ptr}/{key}"), &format!("credits/{key}"), 1, 64);
                    }
                }
            }
        }
    }
    if let Some(v) = root.get("categories") {
        if let Some(items) = m.array(v, "/categories", "categories", 1, 3) {
            let mut seen: Vec<&str> = Vec::new();
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/categories/{i}");
                let Some(s) = m.string(x, &ptr, "categories") else { continue };
                if !CATEGORIES.contains(&s) {
                    m.wrong(x, &ptr, "categories", "Expect.Category");
                } else if seen.contains(&s) {
                    m.at(204, x, &ptr, vec![("key", t("categories")), ("found", t(format!("\"{s}\""))), ("expected", p("Expect.Once"))]);
                } else {
                    seen.push(s);
                }
            }
        }
    }
    if let Some(v) = root.get("tags") {
        if let Some(items) = m.array(v, "/tags", "tags", 1, 8) {
            let mut seen: Vec<&str> = Vec::new();
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/tags/{i}");
                let Some(s) = m.string(x, &ptr, "tags") else { continue };
                if !tag_ok(s) {
                    m.wrong(x, &ptr, "tags", "Expect.Tag");
                } else if seen.contains(&s) {
                    m.at(204, x, &ptr, vec![("key", t("tags")), ("found", t(format!("\"{s}\""))), ("expected", p("Expect.Once"))]);
                } else {
                    seen.push(s);
                }
            }
        }
    }
}

/// What a media entry is for, which sets the kinds and sizes it may have.
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum MediaUse {
    Icon,
    Banner,
    Picture,
    /// A picture a description shows (`![caption](media/...)`).
    Inline,
}

/// Why a picture's bytes do not fit their use, as a phrase, or None when they do (`minor`: the format's minor; 1.0's
/// icon is a PNG only).
pub fn media_problem(data: &[u8], what: MediaUse, minor: u32) -> Option<&'static str> {
    let Some((kind, w, h)) = image_size(data) else {
        return Some(if what == MediaUse::Icon && minor < 1 { "Media.NotPng" } else { "Media.NotPicture" });
    };
    // The game shows a WebP's still picture only; an animated one can't be read there.
    if kind == "webp" && webp_animated(data) {
        return Some("Media.Animated");
    }
    // A file cut short, or whose parts run past its end, can't be read by the game (MODQA-011).
    if !picture_whole(kind, data) {
        return Some("Media.Unreadable");
    }
    match what {
        MediaUse::Icon if minor < 1 && kind != "png" => Some("Media.NotPng"),
        MediaUse::Icon if w != h || !(64..=1024).contains(&w) => Some("Media.IconSize"),
        MediaUse::Banner if !(16..=2048).contains(&w) || !(16..=1024).contains(&h) => Some("Media.BannerSize"),
        MediaUse::Picture | MediaUse::Inline if w == 0 || h == 0 || w > 4096 || h > 4096 => Some("Media.PictureSize"),
        _ => None,
    }
}

/// What keeps a mod's picture from being shown, if anything: read alone, within its own budget, and dropped (a page
/// of pictures is never held together).
fn picture(m: &mut M, index: usize, what: MediaUse, minor: u32) -> Option<&'static str> {
    let _picture = crate::budget::scope(crate::budget::MOD_FILE);
    match m.ctx.m.get(index, MAX_PICTURE_BYTES) {
        Ok(data) => media_problem(&data, what, minor),
        Err(_) => Some("Media.Unreadable"),
    }
}

/// A description: Nebula Rich Text inline, or the path of a `media/*.md` file. The pictures it shows are named media.
fn description(m: &mut M, v: &Value, ptr: &str, key: &str, named: &mut std::collections::HashSet<String>, minor: u32) {
    let Some(s) = m.string(v, ptr, key) else { return };
    let is_file = s.starts_with("media/") && s.ends_with(".md") && !s.contains('\n');
    let (text, file) = if is_file {
        named.insert(s.to_string());
        let fail = |m: &mut M, why: &'static str| m.at(209, v, ptr, vec![("key", t(key)), ("entry", t(s)), ("why", p(why))]);
        if s.matches('/').count() != 1 {
            fail(m, "Media.NotInMedia");
            return;
        }
        let Some(index) = m.ctx.m.index_of(s) else {
            fail(m, "Media.Missing");
            return;
        };
        let data = match m.ctx.m.get(index, crate::rich::MAX_TEXT as u64) {
            Ok(d) => d,
            Err(_) => {
                fail(m, "Media.DescriptionTooLarge");
                return;
            }
        };
        match std::str::from_utf8(&data) {
            Ok(text) => (text.to_string(), Some(s.to_string())),
            Err(_) => {
                fail(m, "Media.NotUtf8");
                return;
            }
        }
    } else {
        if s.len() > crate::rich::MAX_INLINE {
            m.at(204, v, ptr, vec![("key", t(key)), ("found", p("Found.ThisText")), ("expected", p("Expect.Line")), ("min", t("1")), ("max", t(crate::rich::MAX_INLINE.to_string()))]);
            return;
        }
        (s.to_string(), None)
    };
    let doc = crate::rich::parse(&text);
    for problem in &doc.problems {
        let args = vec![("key", t(key)), ("row", t(problem.line.to_string())), ("why", p(problem.why)), ("found", t(problem.found.clone()))];
        match &file {
            Some(f) => m.ctx.add(223, f, Some(json::Pos { line: problem.line, column: problem.column }), None, args),
            None => m.at(223, v, ptr, args),
        }
    }
    for (path, line) in doc.pictures() {
        if !crate::rich::picture_path_ok(path) {
            continue;
        }
        named.insert(path.to_string());
        let fail = |m: &mut M, why: &'static str| {
            let args = vec![("key", t(key)), ("entry", t(path)), ("why", p(why))];
            match &file {
                Some(f) => m.ctx.add(209, f, Some(json::Pos { line, column: 1 }), None, args),
                None => m.at(209, v, ptr, args),
            }
        };
        let Some(index) = m.ctx.m.index_of(path) else {
            fail(m, "Media.Missing");
            continue;
        };
        if let Some(why) = picture(m, index, MediaUse::Inline, minor) {
            fail(m, why);
        }
    }
}

pub(crate) fn media(m: &mut M, root: &Value, facts: &Facts) {
    let minor = facts.format_minor;
    let mut named: std::collections::HashSet<String> = std::collections::HashSet::new();
    let mut entries: Vec<(String, &Value, String, MediaUse)> = Vec::new();
    if let Some(v) = root.get("icon") {
        if let Some(s) = m.string(v, "/icon", "icon") {
            entries.push((s.to_string(), v, "/icon".into(), MediaUse::Icon));
        }
    }
    if let Some(v) = root.get("banner") {
        if let Some(s) = m.string(v, "/banner", "banner") {
            entries.push((s.to_string(), v, "/banner".into(), MediaUse::Banner));
        }
    }
    if let Some(v) = root.get("pictures") {
        let most = if minor >= 1 { MAX_PICTURES } else { MAX_PICTURES_1_0 };
        if let Some(items) = m.array(v, "/pictures", "pictures", 0, most) {
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/pictures/{i}");
                // A path, or (1.1) {path, caption}.
                let path = if x.is_object() {
                    if !m.needs_1_1(minor, x, &ptr, "pictures") {
                        continue;
                    }
                    m.keys(x, &ptr, &["path", "caption"]);
                    m.required(x, &ptr, &["path"]);
                    if let Some(c) = x.get("caption") {
                        m.line(c, &format!("{ptr}/caption"), "pictures/caption", 1, 120);
                    }
                    let Some(pv) = x.get("path") else { continue };
                    m.string(pv, &format!("{ptr}/path"), "pictures/path").map(|s| (s, pv, format!("{ptr}/path")))
                } else {
                    m.string(x, &ptr, "pictures").map(|s| (s, x, ptr.clone()))
                };
                if let Some((s, pv, pp)) = path {
                    entries.push((s.to_string(), pv, pp, MediaUse::Picture));
                }
            }
        }
    }
    // 1.2: a choice's pictures, one a value.
    if minor >= 2 {
        for (i, option) in root.get("options").filter(|v| v.is_array()).map(Value::items).unwrap_or_default().iter().enumerate().take(MAX_OPTIONS) {
            let Some(images) = option.get("value_images").filter(|v| v.is_object()) else { continue };
            for member in images.members() {
                if let Some(s) = member.value.as_str() {
                    entries.push((s.to_string(), &member.value, format!("/options/{i}/value_images/{}", seg(&member.key)), MediaUse::Picture));
                }
            }
        }
    }
    for (path, v, ptr, what) in entries {
        let key = match what {
            MediaUse::Icon => "icon",
            MediaUse::Banner => "banner",
            _ if ptr.starts_with("/options/") => "options/value_images",
            _ => "pictures",
        };
        named.insert(path.clone());
        let fail = |m: &mut M, why: &'static str| m.at(209, v, &ptr, vec![("key", t(key)), ("entry", t(path.clone())), ("why", p(why))]);
        if !path.starts_with("media/") || path.matches('/').count() != 1 {
            fail(m, "Media.NotInMedia");
            continue;
        }
        let Some(index) = m.ctx.m.index_of(&path) else {
            fail(m, "Media.Missing");
            continue;
        };
        if let Some(why) = picture(m, index, what, minor) {
            fail(m, why);
        }
    }
    if let Some(v) = root.get("description") {
        if minor >= 1 {
            description(m, v, "/description", "description", &mut named, minor);
        }
    }
    if let Some(text) = root.get("text").filter(|v| v.is_object()) {
        for member in text.members() {
            if let Some(v) = member.value.get("description").filter(|_| minor >= 1) {
                let ptr = format!("/text/{}/description", seg(&member.key));
                description(m, v, &ptr, "text/description", &mut named, minor);
            }
        }
    }
    for item in m.ctx.m.items.clone() {
        if item.kind == EntryKind::File && item.name.starts_with("media/") && !named.contains(&item.name) {
            m.ctx.add(215, &item.name, None, None, vec![("entry", t(item.name.clone()))]);
        }
    }
}

/// Whether a WebP is animated: an extended one (VP8X) with its animation flag.
fn webp_animated(data: &[u8]) -> bool {
    data.len() >= 21 && &data[12..16] == b"VP8X" && data[20] & 0x02 != 0
}

/// Whether a picture's parts are all there, walked as the game's decoders read them (not decoded): a PNG's chunks to
/// IEND, with its pixels (IDAT); a JPEG's segments to its scan (SOS), then the end of the picture (EOI) after it; a
/// WebP's chunks to the end its RIFF header gives, with its pixels (VP8 or VP8L). A picture cut short fails (MODQA-011:
/// a WebP cut to a third passed, and the player's ABOUT page could not show it).
pub fn picture_whole(kind: &str, data: &[u8]) -> bool {
    let be32 = |at: usize| data.get(at..at + 4).map(|b| u32::from_be_bytes([b[0], b[1], b[2], b[3]]) as usize);
    let le32 = |at: usize| data.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
    match kind {
        "png" => {
            let (mut at, mut pixels) = (8usize, false);
            while let Some(length) = be32(at) {
                let Some(end) = at.checked_add(12).and_then(|e| e.checked_add(length)).filter(|e| *e <= data.len()) else { return false };
                match &data[at + 4..at + 8] {
                    b"IDAT" => pixels = true,
                    b"IEND" => return pixels,
                    _ => {}
                }
                at = end;
            }
            false
        }
        "jpeg" => {
            let mut at = 2usize;
            while at + 4 <= data.len() {
                if data[at] != 0xff {
                    return false;
                }
                let marker = data[at + 1];
                if marker == 0xff {
                    at += 1;
                    continue;
                }
                let length = u16::from_be_bytes([data[at + 2], data[at + 3]]) as usize;
                if length < 2 || at + 2 + length > data.len() {
                    return false;
                }
                at += 2 + length;
                if marker == 0xda {
                    return data[at..].windows(2).any(|w| w == [0xff, 0xd9]);
                }
            }
            false
        }
        "webp" => {
            let Some(end) = le32(4).and_then(|size| size.checked_add(8)).filter(|e| *e <= data.len() && *e >= 12) else { return false };
            let (mut at, mut pixels) = (12usize, false);
            while at < end {
                let Some(length) = le32(at + 4) else { return false };
                let Some(next) = at.checked_add(8).and_then(|n| n.checked_add(length + (length & 1))).filter(|n| *n <= end) else { return false };
                if matches!(&data[at..at + 4], b"VP8 " | b"VP8L") && length > 0 {
                    pixels = true;
                }
                at = next;
            }
            pixels
        }
        _ => false,
    }
}

/// The kind and size of a PNG, JPEG or WebP from its header (no decoding).
pub fn image_size(data: &[u8]) -> Option<(&'static str, u32, u32)> {
    if data.len() >= 30 && &data[0..4] == b"RIFF" && &data[8..12] == b"WEBP" {
        let chunk = &data[12..16];
        let body = &data[20..];
        return match chunk {
            // Lossy: a key frame's start code, then 14-bit width and height.
            b"VP8 " if body.len() >= 10 && body[3..6] == [0x9d, 0x01, 0x2a] => {
                let w = u16::from_le_bytes([body[6], body[7]]) as u32 & 0x3fff;
                let h = u16::from_le_bytes([body[8], body[9]]) as u32 & 0x3fff;
                Some(("webp", w, h))
            }
            // Lossless: the signature byte, then 14 bits each of width - 1 and height - 1.
            b"VP8L" if body.len() >= 5 && body[0] == 0x2f => {
                let bits = u32::from_le_bytes([body[1], body[2], body[3], body[4]]);
                Some(("webp", (bits & 0x3fff) + 1, ((bits >> 14) & 0x3fff) + 1))
            }
            // Extended: 24-bit canvas width - 1 and height - 1.
            b"VP8X" if body.len() >= 10 => {
                let w = u32::from_le_bytes([body[4], body[5], body[6], 0]) + 1;
                let h = u32::from_le_bytes([body[7], body[8], body[9], 0]) + 1;
                Some(("webp", w, h))
            }
            _ => None,
        };
    }
    if data.len() >= 24 && data.starts_with(b"\x89PNG\r\n\x1a\n") && &data[12..16] == b"IHDR" {
        let w = u32::from_be_bytes(data[16..20].try_into().ok()?);
        let h = u32::from_be_bytes(data[20..24].try_into().ok()?);
        return Some(("png", w, h));
    }
    if data.starts_with(&[0xff, 0xd8]) {
        let mut at = 2usize;
        while at + 4 <= data.len() {
            if data[at] != 0xff {
                return None;
            }
            let marker = data[at + 1];
            if marker == 0xff {
                at += 1;
                continue;
            }
            let len = u16::from_be_bytes([data[at + 2], data[at + 3]]) as usize;
            // SOF0..SOF15 except DHT (C4), JPG (C8) and DAC (CC).
            if (0xc0..=0xcf).contains(&marker) && !matches!(marker, 0xc4 | 0xc8 | 0xcc) {
                let s = data.get(at + 5..at + 9)?;
                let h = u16::from_be_bytes([s[0], s[1]]) as u32;
                let w = u16::from_be_bytes([s[2], s[3]]) as u32;
                return Some(("jpeg", w, h));
            }
            if len < 2 {
                return None;
            }
            at += 2 + len;
        }
    }
    None
}

fn saves(m: &mut M, root: &Value, facts: &Facts) {
    let mut named: Vec<String> = Vec::new();
    if let Some(v) = root.get("saves") {
        if let Some(items) = m.array(v, "/saves", "saves", 0, 16) {
            for (i, x) in items.iter().enumerate() {
                let ptr = format!("/saves/{i}");
                let Some(obj) = m.object(x, &ptr, "saves") else { continue };
                m.keys(obj, &ptr, &["region", "file", "why"]);
                m.required(obj, &ptr, &["region", "file", "why"]);
                if let Some(w) = obj.get("why") {
                    m.line(w, &format!("{ptr}/why"), "saves/why", 1, 200);
                }
                let region = obj.get("region").and_then(|r| m.string(r, &format!("{ptr}/region"), "saves/region")).map(str::to_string);
                let Some(file) = obj.get("file").and_then(|f| m.string(f, &format!("{ptr}/file"), "saves/file")).map(str::to_string) else { continue };
                named.push(file.clone());
                let fail = |m: &mut M, why: &'static str| m.at(216, obj, &ptr, vec![("entry", t(file.clone())), ("why", p(why))]);
                let Some(region) = region else { continue };
                if !REGIONS.contains(&region.as_str()) {
                    fail(m, "Save.UnknownRegion");
                    continue;
                }
                if !facts.regions.contains(&region) {
                    fail(m, "Save.RegionNotOfMod");
                }
                if !file.starts_with(&format!("saves/{region}/")) || file.matches('/').count() != 2 {
                    fail(m, "Save.NotInItsFolder");
                    continue;
                }
                let Some(index) = m.ctx.m.index_of(&file) else {
                    fail(m, "Save.Missing");
                    continue;
                };
                match m.ctx.m.get(index, 4 << 20) {
                    Ok(data) => {
                        if let Some(why) = save_problem(&data) {
                            fail(m, why);
                        }
                    }
                    Err(_) => fail(m, "Save.Unreadable"),
                }
            }
        }
    }
    for item in m.ctx.m.items.clone() {
        if item.kind == EntryKind::File && item.name.starts_with("saves/") && !named.contains(&item.name) {
            m.ctx.add(217, &item.name, None, None, vec![("entry", t(item.name.clone()))]);
        }
    }
}

/// Why bytes are not a save the game reads, as a phrase, or None when they are. A faithful port of the game's own
/// check (`native/petari/include/Game/System/SaveFileFormat.hpp`, `NebulaSaveFormat::validate`), so a save this
/// accepts is one the game's import accepts; the two are tested with the same files (validator.md section 7). A save
/// file holds no region, so its region is the folder it is in.
pub fn save_problem(data: &[u8]) -> Option<&'static str> {
    let read16 = |at: usize, big: bool| -> u16 {
        let (a, b) = (data[at], data[at + 1]);
        if big { u16::from_be_bytes([a, b]) } else { u16::from_le_bytes([a, b]) }
    };
    let read32 = |at: usize, big: bool| -> u32 {
        if big {
            (read16(at, true) as u32) << 16 | read16(at + 2, true) as u32
        } else {
            (read16(at + 2, false) as u32) << 16 | read16(at, false) as u32
        }
    };
    if data.len() == 111_360 {
        return Some("Save.Encrypted");
    }
    if data.len() < 16 {
        return Some("Save.Short");
    }
    let little = read32(4, false);
    let big = read32(4, true) == 2;
    if !big && little != 2 && little != 3 {
        return Some("Save.Version");
    }
    let entries = read32(8, big);
    let size = read32(12, big);
    if !(16..=u32::MAX - 31).contains(&size) || ((size as usize + 31) & !31usize) != data.len() {
        return Some("Save.Length");
    }
    if entries == 0 || entries >= 24 || entries > (size - 16) / 16 {
        return Some("Save.Table");
    }
    let table_end = 16 + entries * 16;
    for i in 0..entries {
        let entry = 16 + i as usize * 16;
        let mut name_bytes = 0;
        while name_bytes < 12 && data[entry + name_bytes] != 0 {
            let c = data[entry + name_bytes];
            name_bytes += 1;
            if !(32..=126).contains(&c) || c == b'/' || c == b'\\' || c == b':' {
                return Some("Save.Table");
            }
        }
        if name_bytes == 0 || name_bytes == 12 {
            return Some("Save.Table");
        }
        let start = read32(entry + 12, big);
        let end = if i + 1 < entries { read32(entry + 28, big) } else { size };
        if start < table_end || start > end || end > size || end - start < 4 {
            return Some("Save.Table");
        }
        let file = start as usize;
        if data[file] != 1 {
            return Some("Save.Chunk");
        }
        let mut position = 4usize;
        for _ in 0..data[file + 1] {
            let remaining = (end - start) as usize - position;
            if remaining < 12 {
                return Some("Save.Chunk");
            }
            let chunk = read32(file + position + 8, big) as usize;
            if chunk < 12 || chunk > remaining {
                return Some("Save.Chunk");
            }
            position += chunk;
        }
    }
    let mut sum = 0u32;
    let mut inverse = 0u32;
    let body = &data[4..size as usize];
    for i in (0..body.len().saturating_sub(1)).step_by(2) {
        let word = if big { u16::from_be_bytes([body[i], body[i + 1]]) } else { u16::from_le_bytes([body[i], body[i + 1]]) };
        sum = sum.wrapping_add(word as u32);
        inverse = inverse.wrapping_add((!word) as u32);
    }
    if read32(0, big) != ((sum & 0xffff) << 16 | (inverse & 0xffff)) {
        return Some("Save.Checksum");
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn small_checks() {
        assert!(id_ok("gold-flower") && id_ok("a.b-c") && !id_ok("ab") && !id_ok("Gold") && !id_ok("1abc") && !id_ok("a..b") && !id_ok("abc."));
        // Windows' device names, alone or before the first dot; the same letters inside a longer part are fine.
        for kept in ["con", "prn", "aux", "nul", "com1", "com9", "lpt1", "lpt9", "con.mod", "nul.x.y", "lpt3.gold"] {
            assert!(!id_ok(kept), "{kept}");
        }
        for fine in ["com0", "lpt0", "com10", "console", "con-mod", "mod.con", "auxiliary", "nul2"] {
            assert!(id_ok(fine), "{fine}");
        }
        assert!(host_ok("api.example.org") && host_ok("*.example.org") && host_ok("127.0.0.1:8080") && !host_ok("a b") && !host_ok("x:0") && !host_ok("-a.org"));
        assert!(["*", "api.example.org", "API.Example.org", "*.example.org", "localhost", "10.0.0.1", "255.255.255.255", "0.0.0.0"].iter().all(|h| permission_host_ok(h)));
        assert!(!["", "*.", "**", "*.*.org", "a.org:80", "10.0.0.1:80", "::1", "[::1]", "1.2.3", "256.0.0.1", "01.2.3.4", "*.10.0.0.1", "-a.org", "a b", "a..org", "a.org."]
            .iter()
            .any(|h| permission_host_ok(h)));
        assert!(url_ok("https://example.org/x?y") && !url_ok("http://example.org") && !url_ok("https://localhost"));
        assert!(spdx_ok("GPL-3.0-only") && spdx_ok("MIT OR (Apache-2.0 AND BSD-3-Clause)") && spdx_ok("GPL-2.0-or-later WITH Classpath-exception-2.0"));
        assert!(spdx_ok("LicenseRef-Mine") && !spdx_ok("MIT OR") && !spdx_ok("(MIT") && !spdx_ok("") && !spdx_ok("MIT AND AND BSD"));
    }

    #[test]
    fn images() {
        let mut png = b"\x89PNG\r\n\x1a\n\0\0\0\rIHDR".to_vec();
        png.extend_from_slice(&256u32.to_be_bytes());
        png.extend_from_slice(&128u32.to_be_bytes());
        assert_eq!(image_size(&png), Some(("png", 256, 128)));
        let jpeg = [0xff, 0xd8, 0xff, 0xe0, 0, 4, 0, 0, 0xff, 0xc0, 0, 11, 8, 0, 100, 0, 200, 3];
        assert_eq!(image_size(&jpeg), Some(("jpeg", 200, 100)));
    }

    /// GAME_CONTROLS is the input bindings' kTargetIds, in order (luma.md revision 5).
    #[test]
    fn the_controls_are_the_input_bindings_own() {
        let path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../runtime/src/input_bindings.cpp");
        let source = std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
        let start = source.find("kTargetIds{").expect("kTargetIds in input_bindings.cpp");
        let list = &source[start..start + source[start..].find("};").unwrap()];
        let ids: Vec<&str> = list.split('"').skip(1).step_by(2).collect();
        assert_eq!(ids, GAME_CONTROLS);
    }
}
