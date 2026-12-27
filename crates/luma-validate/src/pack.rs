//! The check of a `.lumas` modpack (CONTRACT-M1-M2 6): its container, `pack.json`, every bundled `.luma` (each
//! checked whole, as the game checks a mod it imports), their checksums, and what the members do to each other
//! (needs, conflicts, load cycles, the files they both replace, the permissions they ask for together). It reads,
//! never writes, never touches the network and never panics on any input.

use crate::json::{self, Value};
use crate::rules::manifest::{self, Facts, M};
use crate::rules::{p, seg, t, Ctx};
use crate::semver::{Range, Version};
use crate::source::{Backing, Mod, ReadError};
use crate::zip::{Bytes, FileBytes, Method, Window};
use crate::{Finding, Game, Input, Installed, Level, Report, Source, Tier};
use std::collections::{BTreeMap, BTreeSet};

/// The highest `pack.json` format this validator reads.
pub const FORMAT: (u32, u32) = (1, 0);
/// The most members a pack has.
pub const MAX_MEMBERS: usize = 64;
const FILE: &str = "pack.json";
const KEYS: [&str; 22] = [
    "format", "id", "version", "name", "summary", "description", "authors", "credits", "license", "categories",
    "tags", "links", "icon", "banner", "pictures", "nebula", "game", "saves", "mods", "options", "text", "library",
];
const REQUIRED: [&str; 8] = ["format", "id", "version", "name", "summary", "authors", "game", "mods"];
const MEMBER_KEYS: [&str; 9] = ["id", "version", "file", "external", "sha256", "required", "enabled_by_default", "role", "note"];

/// One member of a pack, as pack.json lists it, with its own check when it is bundled.
#[derive(Clone, Debug)]
pub struct Member {
    pub id: String,
    pub version: String,
    /// The bundled `.luma` (`mods/<name>.luma`); None for an external member.
    pub file: Option<String>,
    /// An external member's address.
    pub url: Option<String>,
    /// The SHA-256 pack.json gives, lowercase hex.
    pub sha256: String,
    pub required: bool,
    pub enabled_by_default: bool,
    pub role: Option<String>,
    pub note: Option<String>,
    /// The member's own check (bundled members whose bytes could be read).
    pub report: Option<Report>,
}

#[derive(Clone, Debug)]
pub struct PackReport {
    /// Every finding, the pack's and its members' (a member's `file` is `mods/<name>.luma!<entry>`), sorted.
    pub findings: Vec<Finding>,
    pub id: Option<String>,
    pub version: Option<Version>,
    pub name: Option<String>,
    /// `"saves": "own"`: the pack plays from its own save folder.
    pub saves_own: bool,
    /// In pack order: the top first, the highest priority.
    pub members: Vec<Member>,
    /// The highest tier of its bundled members.
    pub tier: Tier,
    /// The member option values pack.json sets: member id, then option key and value as text (as the Mods page
    /// keeps a player's).
    pub options: BTreeMap<String, BTreeMap<String, String>>,
}

impl PackReport {
    pub fn errors(&self) -> usize {
        self.findings.iter().filter(|f| f.level == Level::Error).count()
    }
    pub fn passed(&self) -> bool {
        self.errors() == 0
    }
}

pub struct PackInput<'a> {
    /// The `.lumas` file or bytes, or an installed pack's folder (`mods/packs/<id>/`).
    pub source: Source<'a>,
    pub game: Option<&'a Game<'a>>,
    /// The player's other installed mods (not the pack's members).
    pub installed: &'a [Installed],
    pub platforms: &'a [&'a str],
}

/// What a member's own luma.json says, read before its full check (to give the others their list).
#[derive(Default, Clone)]
struct Head {
    id: Option<String>,
    version: Option<String>,
    needs: Vec<String>,
    conflicts: Vec<String>,
    after: Vec<String>,
    before: Vec<String>,
    permissions: Vec<String>,
    /// Each option: key, kind, and for a check of pack.json's values its manifest object.
    options: Vec<(String, String, Value)>,
}

fn head_of(bytes: &[u8]) -> Head {
    let Ok(root) = json::parse(bytes) else { return Head::default() };
    let s = |v: Option<&Value>| v.and_then(Value::as_str).map(str::to_string);
    let ids = |v: Option<&Value>, key: Option<&str>| -> Vec<String> {
        v.map(|list| list.items().iter().filter_map(|x| match key { Some(k) => x.get(k).and_then(Value::as_str), None => x.as_str() }.map(str::to_string)).collect()).unwrap_or_default()
    };
    let load = root.get("load");
    Head {
        id: s(root.get("id")),
        version: s(root.get("version")),
        needs: ids(root.get("needs"), Some("id")),
        conflicts: ids(root.get("conflicts"), Some("id")),
        after: ids(load.and_then(|l| l.get("after")), None),
        before: ids(load.and_then(|l| l.get("before")), None),
        permissions: ids(root.get("permissions"), Some("name")),
        options: root
            .get("options")
            .map(|o| {
                o.items()
                    .iter()
                    .filter_map(|x| Some((x.get("key")?.as_str()?.to_string(), x.get("kind")?.as_str()?.to_string(), x.clone())))
                    .collect()
            })
            .unwrap_or_default(),
    }
}

/// Where a member's bytes are, to open them again for its own check.
enum Place<'a> {
    /// Stored at [start, start + len) of the pack file.
    InFile(&'a std::path::Path, u64, u64),
    InBytes(&'a [u8]),
    /// An installed pack's folder: the member is its own file.
    OnDisk(std::path::PathBuf),
}

fn sha256_of(bytes: &mut dyn Bytes) -> Option<String> {
    use sha2::{Digest, Sha256};
    let mut h = Sha256::new();
    let mut at = 0u64;
    let mut buf = vec![0u8; 1 << 20];
    while at < bytes.len() {
        let n = ((bytes.len() - at) as usize).min(buf.len());
        if !bytes.read_at(at, &mut buf[..n]) {
            return None;
        }
        h.update(&buf[..n]);
        at += n as u64;
    }
    Some(h.finalize().iter().map(|b| format!("{b:02x}")).collect())
}

fn hex64(s: &str) -> bool {
    s.len() == 64 && s.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

/// Checks a `.lumas`. Never panics.
pub fn validate_pack(input: &PackInput) -> PackReport {
    let source = match &input.source {
        Source::File(path) => Source::File(path),
        Source::Bytes(data, name) => Source::Bytes(data, name),
        Source::Folder(path) => Source::Folder(path),
    };
    let outer = Input { source, game: input.game, installed: input.installed, platforms: input.platforms, options: None, position: None };
    let mut report = PackReport { findings: Vec::new(), id: None, version: None, name: None, saves_own: false, members: Vec::new(), tier: Tier::Assets, options: BTreeMap::new() };
    let m = match Mod::open(&outer.source) {
        Ok(m) => m,
        Err((shown, error)) => {
            report.findings = crate::rules::not_opened(shown, error).findings;
            return report;
        }
    };
    let shown = m.shown.clone();
    // The pack's own files have their budget; each member's check has its own (rules::run_opened).
    let _budget = crate::budget::scope(crate::budget::MOD_FILE);
    let mut ctx = Ctx { pack: true, input: &outer, m, mod_id: None, findings: Vec::new(), said: 0, not_checked: BTreeMap::new(), manifest: None, facts: Facts::default(), start: false };
    crate::rules::container::check(&mut ctx);

    // L900: pack.json, the first entry of a zip.
    let Some(index) = ctx.m.index_of(FILE) else {
        ctx.add(900, &shown, None, None, vec![("why", p("Pack.NoManifest"))]);
        return finish(report, ctx);
    };
    if ctx.m.is_zip() && index != 0 {
        ctx.add(900, &shown, None, None, vec![("why", p("Pack.ManifestNotFirst"))]);
    }
    let bytes = match ctx.m.get(index, manifest::MAX_MANIFEST) {
        Ok(b) => b,
        Err(ReadError::OverLimit) => {
            ctx.add(201, FILE, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Json.TooLarge"))]);
            return finish(report, ctx);
        }
        Err(ReadError::Broken) => {
            ctx.add(201, FILE, Some(json::Pos { line: 1, column: 1 }), None, vec![("found", p("Json.Unreadable"))]);
            return finish(report, ctx);
        }
        Err(ReadError::Budget) => return finish(report, ctx), // L808
    };
    let root = match json::parse_charged(&bytes) {
        Ok(v) => v,
        Err(e) => {
            ctx.add(201, FILE, Some(e.pos), None, vec![("found", p(e.what)), ("detail", t(e.detail))]);
            return finish(report, ctx);
        }
    };
    if let Some(id) = root.get("id").and_then(Value::as_str).filter(|id| manifest::id_ok(id)) {
        ctx.mod_id = Some(id.to_string());
        report.id = Some(id.to_string());
    }
    report.version = root.get("version").and_then(Value::as_str).and_then(Version::parse);
    report.name = root.get("name").and_then(Value::as_str).map(str::to_string);
    let mut m = M { ctx: &mut ctx, file: FILE };
    if !root.is_object() {
        m.wrong(&root, "", FILE, "Expect.Object");
        return finish(report, ctx);
    }
    m.keys(&root, "", &KEYS);
    m.required(&root, "", &REQUIRED);
    head_keys(&mut m, &root);
    report.saves_own = root.get("saves").and_then(Value::as_str) == Some("own");
    let mut facts = Facts { format_minor: 1, ..Facts::default() };
    manifest::game(&mut m, &root, &mut facts);
    manifest::presentation(&mut m, &root);
    manifest::media(&mut m, &root, &facts);

    // The members as pack.json lists them.
    let mut members: Vec<(Member, Option<Place>, String)> = Vec::new();
    if let Some(list) = root.get("mods").and_then(|v| m.array(v, "/mods", "mods", 1, MAX_MEMBERS)) {
        for (i, x) in list.iter().enumerate() {
            let ptr = format!("/mods/{i}");
            let Some(obj) = m.object(x, &ptr, "mods") else { continue };
            m.keys(obj, &ptr, &MEMBER_KEYS);
            m.required(obj, &ptr, &["id", "version"]);
            let id = obj.get("id").and_then(|v| m.id(v, &format!("{ptr}/id"), "mods/id")).map(str::to_string);
            let version = obj.get("version").and_then(|v| {
                let s = m.string(v, &format!("{ptr}/version"), "mods/version")?;
                if Version::parse(s).is_none() {
                    m.wrong(v, &format!("{ptr}/version"), "mods/version", "Expect.Version");
                    return None;
                }
                Some(s.to_string())
            });
            let flag = |m: &mut M, key: &str, default: bool| match obj.get(key) {
                Some(v) => v.as_bool().unwrap_or_else(|| {
                    m.wrong(v, &format!("{ptr}/{key}"), &format!("mods/{key}"), "Expect.Bool");
                    default
                }),
                None => default,
            };
            let required = flag(&mut m, "required", true);
            let enabled = flag(&mut m, "enabled_by_default", true);
            if required && !enabled {
                m.at(204, obj, &ptr, vec![("key", t("mods/enabled_by_default")), ("found", t("false")), ("expected", p("Expect.RequiredIsOn"))]);
            }
            let role = obj.get("role").and_then(|v| m.line(v, &format!("{ptr}/role"), "mods/role", 1, 32)).map(str::to_string);
            let note = obj.get("note").and_then(|v| m.line(v, &format!("{ptr}/note"), "mods/note", 1, 200)).map(str::to_string);
            let (file, external) = (obj.get("file"), obj.get("external"));
            if file.is_some() == external.is_some() {
                m.at(204, obj, &ptr, vec![("key", t("mods")), ("found", p("Found.ThisText")), ("expected", p("Expect.FileOrExternal"))]);
            }
            let (Some(id), Some(version)) = (id, version) else { continue };
            if members.iter().any(|(x, _, _)| x.id == id) {
                m.at(912, obj, &ptr, vec![("found", t(id.clone()))]);
                continue;
            }
            let mut member = Member { id, version, file: None, url: None, sha256: String::new(), required, enabled_by_default: enabled, role, note, report: None };
            let mut place = None;
            if let Some(ext) = external {
                let ep = format!("{ptr}/external");
                if let Some(e) = m.object(ext, &ep, "mods/external") {
                    m.keys(e, &ep, &["url", "sha256"]);
                    m.required(e, &ep, &["url", "sha256"]);
                    if let Some(u) = e.get("url").and_then(|u| m.string(u, &format!("{ep}/url"), "external/url")) {
                        if !manifest::url_ok(u) {
                            m.at(910, e, &ep, vec![("found", t(member.id.clone())), ("why", p("Pack.ExternalUrl"))]);
                        }
                        member.url = Some(u.to_string());
                    }
                    if let Some(s) = e.get("sha256").and_then(|s| m.string(s, &format!("{ep}/sha256"), "external/sha256")) {
                        if !hex64(s) {
                            m.at(910, e, &ep, vec![("found", t(member.id.clone())), ("why", p("Pack.ExternalSha"))]);
                        }
                        member.sha256 = s.to_string();
                    }
                }
            } else if let Some(f) = file {
                let fp = format!("{ptr}/file");
                let Some(name) = m.string(f, &fp, "mods/file").map(str::to_string) else { continue };
                let wanted = obj.get("sha256").and_then(|s| m.string(s, &format!("{ptr}/sha256"), "mods/sha256")).map(str::to_string);
                match &wanted {
                    Some(s) if !hex64(s) => m.wrong(obj.get("sha256").unwrap_or(obj), &format!("{ptr}/sha256"), "mods/sha256", "Expect.Sha256"),
                    None => m.at(203, obj, &ptr, vec![("key", t(format!("mods/{i}/sha256")))]),
                    _ => {}
                }
                member.file = Some(name.clone());
                member.sha256 = wanted.clone().unwrap_or_default();
                let fail = |m: &mut M, why: &'static str| m.at(901, f, &fp, vec![("entry", t(name.clone())), ("why", p(why))]);
                let rest = name.strip_prefix("mods/").unwrap_or("");
                if rest.is_empty() || rest.contains('/') || !rest.to_ascii_lowercase().ends_with(".luma") || rest.len() <= 5 {
                    fail(&mut m, "Pack.MemberPath");
                } else if let Some(at) = m.ctx.m.index_of(&name) {
                    place = member_place(&mut m, at, &name, &outer, &fail);
                    if let (Some(pl), Some(want)) = (&place, &wanted) {
                        let got = with_bytes(pl, |b| sha256_of(b)).flatten();
                        match got {
                            Some(got) if &got != want && hex64(want) => m.at(902, f, &fp, vec![("entry", t(name.clone())), ("expected", t(want.clone())), ("found", t(got))]),
                            None => fail(&mut m, "Pack.MemberUnreadable"),
                            _ => {}
                        }
                    }
                } else {
                    fail(&mut m, "Pack.MemberMissing");
                }
            }
            members.push((member, place, ptr));
        }
    }
    // L901: an entry under mods/ no member names.
    let named: BTreeSet<String> = members.iter().filter_map(|(x, _, _)| x.file.clone()).collect();
    for item in ctx.m.items.clone() {
        if item.kind == crate::zip::EntryKind::File && item.name.starts_with("mods/") && !named.contains(&item.name) {
            ctx.add(901, &item.name, None, None, vec![("entry", t(item.name.clone())), ("why", p("Pack.Unnamed"))]);
        }
    }

    // Each bundled member's luma.json, read first: the others' list for its own check.
    let heads: Vec<Head> = members.iter().map(|(_, place, _)| place.as_ref().and_then(|pl| with_bytes(pl, read_head).flatten()).unwrap_or_default()).collect();
    for ((member, _, ptr), head) in members.iter().zip(&heads) {
        let at = json::Pos { line: 1, column: 1 };
        if member.file.is_none() || head.id.is_none() {
            continue;
        }
        if head.id.as_deref() != Some(member.id.as_str()) {
            ctx.add(903, FILE, Some(at), Some(ptr), vec![("entry", t(member.file.clone().unwrap_or_default())), ("key", t("id")), ("expected", t(member.id.clone())), ("found", t(head.id.clone().unwrap_or_default()))]);
        }
        if head.version.as_deref() != Some(member.version.as_str()) {
            ctx.add(903, FILE, Some(at), Some(ptr), vec![("entry", t(member.file.clone().unwrap_or_default())), ("key", t("version")), ("expected", t(member.version.clone())), ("found", t(head.version.clone().unwrap_or_default()))]);
        }
    }
    // Each member as the others see it, in the pack's order (None: a version that does not read, L902 already).
    let mut as_installed: Vec<Option<Installed>> = members
        .iter()
        .zip(&heads)
        .map(|((x, _, _), h)| {
            Some(Installed {
                id: x.id.clone(),
                version: Version::parse(&x.version)?,
                on: x.enabled_by_default,
                file: x.file.clone().or_else(|| x.url.clone()).unwrap_or_default(),
                conflicts: h.conflicts.clone(),
                needs: h.needs.clone(),
                touches: Default::default(),
            })
        })
        .collect();
    let member_ids: BTreeSet<String> = members.iter().map(|(x, _, _)| x.id.clone()).collect();
    // A member's check among the others: the pack's other members in its order, then the player's other mods (a member
    // stands for an installed mod of its id). `position` is how many are above it: the members before it.
    let check_member = |k: usize, member: &Member, place: &Place, given: &[Option<Installed>]| -> Option<Report> {
        let mut others: Vec<Installed> = given.iter().enumerate().filter(|(j, _)| *j != k).filter_map(|(_, o)| o.clone()).filter(|o| o.id != member.id).collect();
        let above = given[..k].iter().flatten().filter(|o| o.id != member.id).count();
        others.extend(input.installed.iter().filter(|o| !member_ids.contains(&o.id)).cloned());
        let name = member.file.clone().unwrap_or_default();
        let member_input = Input { source: Source::Bytes(&[], &name), game: input.game, installed: &others, platforms: input.platforms, options: None, position: Some(above) };
        with_mod(place, &name, |m| crate::rules::run_opened(&member_input, m, None))
    };
    // Twice, as the game checks an installed mod against the others' kept reports: first each alone for what it changes
    // and gives (its report's touches: a library's exports, schemas and runtime layout), then each among the others
    // with theirs filled, so a member's imports bind against a member's exports (L505) and their overlaps are named.
    let first: Vec<Option<Report>> = members.iter().enumerate().map(|(k, (member, place, _))| place.as_ref().and_then(|pl| check_member(k, member, pl, &as_installed))).collect();
    let mut filled = false;
    for (seen, them) in first.iter().zip(as_installed.iter_mut()) {
        if let (Some(r), Some(them)) = (seen, them) {
            if r.touches != Default::default() {
                them.touches = r.touches.clone();
                filled = true;
            }
        }
    }
    let mut reports: Vec<Option<Report>> = if filled {
        members.iter().enumerate().map(|(k, (member, place, _))| place.as_ref().and_then(|pl| check_member(k, member, pl, &as_installed))).collect()
    } else {
        first
    };
    for (k, (member, _, ptr)) in members.iter_mut().enumerate() {
        let Some(mut r) = reports[k].take() else { continue };
        let name = member.file.clone().unwrap_or_default();
        r.findings.sort();
        r.findings.dedup();
        let errors = r.errors();
        if errors > 0 {
            ctx.add(904, FILE, None, Some(ptr), vec![("entry", t(name.clone())), ("count", t(errors.to_string()))]);
        }
        for f in &r.findings {
            // A conflict between two members is the pack's own (L907), and so is a file two members replace (L908):
            // each said once there.
            // (By the other mod it names: the winner may be a member against one of the player's mods.)
            if (f.code == 801 || f.code == 305) && f.args.iter().any(|(k, a)| *k == "other" && matches!(a, crate::Arg::Text(x) if member_ids.contains(x))) {
                continue;
            }
            // Which of two mods' changes is used (L305, L404) matters once the member is on: a member off by default
            // says it when the player turns it on, at the start's check (MODQA-033).
            if crate::overlap_note(f.code) && !member.enabled_by_default {
                continue;
            }
            let mut g = f.clone();
            g.file = format!("{name}!{}", f.file);
            ctx.findings.push(g);
        }
        report.tier = report.tier.max(r.tier);
        member.report = Some(r);
    }

    let on: Vec<usize> = (0..members.len()).filter(|&i| members[i].0.enabled_by_default).collect();
    // L905: a cycle of load order among the members.
    let mut edges: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for ((x, _, _), h) in members.iter().zip(&heads) {
        for a in &h.after {
            edges.entry(x.id.clone()).or_default().insert(a.clone());
        }
        for b in &h.before {
            edges.entry(b.clone()).or_default().insert(x.id.clone());
        }
    }
    if let Some(cycle) = find_cycle(&edges, &member_ids) {
        ctx.add(905, FILE, None, Some("/mods"), vec![("chain", t(cycle.join(" → ")))]);
    }
    // L906: an enabled member needs a member the pack leaves off; L907: two enabled members conflict.
    for &i in &on {
        let (x, _, ptr) = &members[i];
        for need in &heads[i].needs {
            if let Some((other, _, _)) = members.iter().find(|(o, _, _)| &o.id == need) {
                if !other.enabled_by_default {
                    ctx.add(906, FILE, None, Some(ptr), vec![("found", t(x.id.clone())), ("other", t(other.id.clone()))]);
                }
            }
        }
        for &j in &on {
            let other = &members[j].0;
            if i < j && (heads[i].conflicts.contains(&other.id) || heads[j].conflicts.contains(&x.id)) {
                ctx.add(907, FILE, None, Some(ptr), vec![("found", t(x.id.clone())), ("other", t(other.id.clone()))]);
            }
        }
    }
    // L908 (a Note): files two enabled members replace; the one higher in the pack wins.
    let mut by_path: BTreeMap<String, Vec<String>> = BTreeMap::new();
    for &i in &on {
        if let Some(r) = &members[i].0.report {
            for path in &r.touches.replaces {
                by_path.entry(path.clone()).or_default().push(members[i].0.id.clone());
            }
        }
    }
    for (path, ids) in by_path.into_iter().filter(|(_, ids)| ids.len() > 1) {
        ctx.add(908, FILE, None, Some("/mods"), vec![("found", t(path)), ("winner", t(ids[0].clone())), ("other", t(ids[1..].join(", ")))]);
    }
    // L909: option values the pack sets for its members.
    if let Some(v) = root.get("options") {
        let mut m = M { ctx: &mut ctx, file: FILE };
        if let Some(obj) = m.object(v, "/options", "options") {
            for member in obj.members() {
                let mp = format!("/options/{}", seg(&member.key));
                let Some(k) = members.iter().position(|(x, _, _)| x.id == member.key) else {
                    m.at(909, &member.value, &mp, vec![("found", t(member.key.clone())), ("why", p("Pack.OptionsNoMember"))]);
                    continue;
                };
                let Some(values) = m.object(&member.value, &mp, &member.key) else { continue };
                let mut kept = BTreeMap::new();
                for value in values.members() {
                    let vp = format!("{mp}/{}", seg(&value.key));
                    let Some((_, kind, option)) = heads[k].options.iter().find(|(key, _, _)| *key == value.key) else {
                        if members[k].1.is_some() {
                            m.at(909, &value.value, &vp, vec![("found", t(format!("{}/{}", member.key, value.key))), ("why", p("Pack.OptionsNoOption"))]);
                        }
                        continue;
                    };
                    match option_value(kind, option, &value.value) {
                        Some(text) => {
                            kept.insert(value.key.clone(), text);
                        }
                        None => m.at(909, &value.value, &vp, vec![("found", t(format!("{}/{}", member.key, value.key))), ("why", p("Pack.OptionsValue"))]),
                    }
                }
                report.options.insert(member.key.clone(), kept);
            }
        }
    }
    // L911 (Notes): the permissions the enabled members ask for, all together.
    let mut asked: BTreeMap<String, Vec<String>> = BTreeMap::new();
    for &i in &on {
        for perm in &heads[i].permissions {
            asked.entry(perm.clone()).or_default().push(members[i].0.id.clone());
        }
    }
    for (perm, ids) in asked {
        ctx.add(911, FILE, None, Some("/mods"), vec![("permission", t(perm)), ("found", t(ids.join(", ")))]);
    }
    report.members = members.into_iter().map(|(x, _, _)| x).collect();
    finish(report, ctx)
}

/// The keys pack.json shares with luma.json, checked as luma.json checks them.
fn head_keys(m: &mut M, root: &Value) {
    if let Some(v) = root.get("format") {
        if let Some(s) = m.string(v, "/format", "format") {
            let parsed = s.split_once('.').and_then(|(a, b)| Some((a.parse::<u32>().ok()?, b.parse::<u32>().ok()?)));
            match parsed {
                Some(f) if f > FORMAT => m.at(205, v, "/format", vec![("found", t(s)), ("expected", t(format!("{}.{}", FORMAT.0, FORMAT.1)))]),
                Some((1, _)) => {}
                _ => m.wrong(v, "/format", "format", "Expect.Format"),
            }
        }
    }
    if let Some(v) = root.get("id") {
        if let Some(s) = m.string(v, "/id", "id") {
            if !manifest::id_ok(s) {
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
    if let Some(v) = root.get("license") {
        if let Some(s) = m.string(v, "/license", "license") {
            if !manifest::spdx_ok(s) {
                m.wrong(v, "/license", "license", "Expect.Spdx");
            }
        }
    }
    if let Some(v) = root.get("links") {
        if let Some(obj) = m.object(v, "/links", "links") {
            m.keys(obj, "/links", &["home", "source", "issues", "donate", "discord"]);
            for member in obj.members() {
                let ptr = format!("/links/{}", seg(&member.key));
                if let Some(s) = m.string(&member.value, &ptr, &member.key) {
                    if !manifest::url_ok(s) {
                        m.wrong(&member.value, &ptr, &member.key, "Expect.Https");
                    }
                }
            }
        }
    }
    if let Some(v) = root.get("nebula") {
        if let Some(range) = m.range(v, "/nebula", "nebula") {
            if let Some(game) = m.ctx.game() {
                if !range.holds(&game.nebula) {
                    let above = range.floor().map_or(true, |floor| floor <= game.nebula);
                    let code = if above { 809 } else { 803 };
                    m.at(code, v, "/nebula", vec![("expected", t(v.as_str().unwrap_or(""))), ("found", t(game.nebula.to_string()))]);
                }
            }
        }
    }
    if let Some(v) = root.get("saves") {
        if !matches!(v.as_str(), Some("own" | "shared")) {
            m.wrong(v, "/saves", "saves", "Expect.SavesMode");
        }
    }
    if let Some(v) = root.get("library") {
        if v.as_bool().is_none() {
            m.wrong(v, "/library", "library", "Expect.Bool");
        }
    }
    if let Some(v) = root.get("text") {
        // A pack's own text per language: name, summary and description, as a mod's.
        if let Some(obj) = m.object(v, "/text", "text") {
            for member in obj.members() {
                let ptr = format!("/text/{}", seg(&member.key));
                if !crate::LANGUAGES.contains(&member.key.as_str()) {
                    m.ctx.add(214, FILE, Some(member.key_pos), Some(&ptr), vec![("found", t(member.key.clone()))]);
                }
                if let Some(lang) = m.object(&member.value, &ptr, &member.key) {
                    m.keys(lang, &ptr, &["name", "summary", "description"]);
                    if let Some(x) = lang.get("name") {
                        m.line(x, &format!("{ptr}/name"), "text/name", 1, 64);
                    }
                    if let Some(x) = lang.get("summary") {
                        m.line(x, &format!("{ptr}/summary"), "text/summary", 1, 200);
                    }
                }
            }
        }
    }
}

/// An option value pack.json sets, as the Mods page keeps it (text), or None when the option refuses it.
fn option_value(kind: &str, option: &Value, value: &Value) -> Option<String> {
    match kind {
        "toggle" => value.as_bool().map(|b| if b { "1" } else { "0" }.to_string()),
        "choice" => {
            let s = value.as_str()?;
            option.get("values")?.items().iter().any(|v| v.as_str() == Some(s)).then(|| s.to_string())
        }
        "number" => {
            let n = value.as_f64()?;
            let (min, max) = (option.get("min")?.as_f64()?, option.get("max")?.as_f64()?);
            if !(min..=max).contains(&n) {
                return None;
            }
            if let Some(step) = option.get("step").and_then(Value::as_f64).filter(|s| *s > 0.0) {
                let steps = (n - min) / step;
                if (steps - steps.round()).abs() > 1e-9 * steps.abs().max(1.0) {
                    return None;
                }
            }
            match value.kind {
                json::Kind::Number(_, ref text) => Some(text.clone()),
                _ => None,
            }
        }
        "text" => {
            let s = value.as_str()?;
            let max = option.get("max_length").and_then(Value::as_i64).unwrap_or(256) as usize;
            (s.chars().count() <= max && !s.chars().any(char::is_control)).then(|| s.to_string())
        }
        "key" => {
            let s = value.as_str()?;
            manifest::key_default(s).ok().map(|_| s.to_string())
        }
        // Format 1.2: a colour is kept in capitals, a Mii by its ID. A button has no value.
        "color" | "mii" => crate::options::value_of_json(option, value),
        _ => None,
    }
}

/// A cycle in "a loads after b" among the members, as its ids in order, the first again at the end.
fn find_cycle(edges: &BTreeMap<String, BTreeSet<String>>, ids: &BTreeSet<String>) -> Option<Vec<String>> {
    fn walk(at: &str, edges: &BTreeMap<String, BTreeSet<String>>, ids: &BTreeSet<String>, path: &mut Vec<String>, done: &mut BTreeSet<String>) -> Option<Vec<String>> {
        if let Some(start) = path.iter().position(|p| p == at) {
            let mut cycle = path[start..].to_vec();
            cycle.push(at.to_string());
            return Some(cycle);
        }
        if done.contains(at) {
            return None;
        }
        path.push(at.to_string());
        for next in edges.get(at).into_iter().flatten().filter(|n| ids.contains(*n)) {
            if let Some(c) = walk(next, edges, ids, path, done) {
                return Some(c);
            }
        }
        path.pop();
        done.insert(at.to_string());
        None
    }
    let mut done = BTreeSet::new();
    for id in ids {
        if let Some(c) = walk(id, edges, ids, &mut Vec::new(), &mut done) {
            return Some(c);
        }
    }
    None
}

/// Where member entry `at` (named `name`) can be read again: stored bytes of the pack, or its own file.
fn member_place<'a>(m: &mut M<'_, '_, 'a>, at: usize, name: &str, outer: &Input<'a>, fail: &dyn Fn(&mut M, &'static str)) -> Option<Place<'a>> {
    match &m.ctx.m.backing {
        Backing::Folder(root) => Some(Place::OnDisk(root.join(name.replace('/', std::path::MAIN_SEPARATOR_STR)))),
        Backing::Zip { entries, .. } => {
            let e = &entries[at];
            if e.method != Some(Method::Stored) || e.encrypted {
                fail(m, "Pack.NotStored");
                return None;
            }
            let start = e.data_at?;
            match &outer.source {
                Source::File(path) => Some(Place::InFile(path, start, e.unpacked)),
                Source::Bytes(data, _) => {
                    let end = start.checked_add(e.unpacked)?;
                    let (s, en) = (usize::try_from(start).ok()?, usize::try_from(end).ok()?);
                    data.get(s..en).map(Place::InBytes)
                }
                Source::Folder(_) => None,
            }
        }
    }
}

/// Runs `f` on the member's bytes.
fn with_bytes<T>(place: &Place, f: impl FnOnce(&mut dyn Bytes) -> T) -> Option<T> {
    match place {
        Place::InFile(path, start, len) => {
            let file = FileBytes::open(path).ok()?;
            let mut w = Window { inner: file, start: *start, len: *len };
            Some(f(&mut w))
        }
        Place::InBytes(data) => {
            let mut d: &[u8] = data;
            Some(f(&mut d))
        }
        Place::OnDisk(path) => {
            let mut file = FileBytes::open(path).ok()?;
            Some(f(&mut file))
        }
    }
}

/// Opens the member as a mod and runs `f` on it.
fn with_mod<'a, T>(place: &Place<'a>, name: &str, f: impl FnOnce(Mod<'a>) -> T) -> Option<T> {
    let bytes: Box<dyn Bytes + 'a> = match place {
        Place::InFile(path, start, len) => Box::new(Window { inner: FileBytes::open(path).ok()?, start: *start, len: *len }),
        Place::InBytes(data) => Box::new(*data),
        Place::OnDisk(path) => Box::new(FileBytes::open(path).ok()?),
    };
    let m = Mod::from_zip(name.to_string(), bytes).ok()?;
    Some(f(m))
}

/// A member's luma.json, read alone.
fn read_head(bytes: &mut dyn Bytes) -> Option<Head> {
    let entries = crate::zip::read_directory(bytes).ok()?;
    let e = entries.iter().find(|e| e.name.as_deref() == Some("luma.json"))?;
    match crate::zip::unpack(bytes, e, true, manifest::MAX_MANIFEST) {
        crate::zip::Unpacked::Done { bytes: Some(data), .. } => Some(head_of(&data)),
        _ => None,
    }
}

fn finish(mut report: PackReport, mut ctx: Ctx) -> PackReport {
    for (name, o) in std::mem::take(&mut ctx.m.over) {
        ctx.over(&name, None, None, o);
    }
    let id = ctx.mod_id.clone();
    let mut findings = ctx.findings;
    for f in &mut findings {
        if f.mod_id.is_none() {
            f.mod_id = id.clone();
        }
    }
    findings.sort();
    findings.dedup();
    report.findings = findings;
    report
}

/// Whether a range string reads (for LumaLink's builder, before it writes pack.json).
pub fn range_ok(text: &str) -> bool {
    Range::parse(text).is_some()
}
