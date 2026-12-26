//! What a hostile mod may cost: memory while it is checked (M-3), work (M-4), and whether a report can be made to stand
//! for files it was not made of (M-9, M-10). And that two mods changing one cell are always named (M-11).

use luma_validate::semver::Version;
use luma_validate::{cross, message, recheck, validate, Arg, ColumnType, Game, Input, Installed, Report, Saved, Source, Store, Table, Touches};
use std::alloc::{GlobalAlloc, Layout, System};
use std::collections::HashSet;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};
use std::sync::Mutex;

mod common;
use common::*;

// ---------------------------------------------------------------- how much memory a check holds

struct Counted;
static HELD: AtomicUsize = AtomicUsize::new(0);
static MOST: AtomicUsize = AtomicUsize::new(0);

unsafe impl GlobalAlloc for Counted {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        let at = System.alloc(layout);
        if !at.is_null() {
            MOST.fetch_max(HELD.fetch_add(layout.size(), Relaxed) + layout.size(), Relaxed);
        }
        at
    }
    unsafe fn dealloc(&self, at: *mut u8, layout: Layout) {
        System.dealloc(at, layout);
        HELD.fetch_sub(layout.size(), Relaxed);
    }
}

#[global_allocator]
static MEMORY: Counted = Counted;

/// One test at a time: the count is the whole process's.
static ALONE: Mutex<()> = Mutex::new(());

/// The most bytes `work` held above what was held before it, and its result.
fn most_held<T>(work: impl FnOnce() -> T) -> (usize, T) {
    let before = HELD.load(Relaxed);
    MOST.store(before, Relaxed);
    let result = work();
    (MOST.load(Relaxed) - before, result)
}

const MIB: usize = 1 << 20;

// ---------------------------------------------------------------- the game

const TABLE: &str = "Stage/Table.bcsv";
const POINTS: &str = "Stage/Points.bcsv";

struct Tables;

impl Store for Tables {
    fn path(&self, lower: &str) -> Option<String> {
        [TABLE, POINTS].iter().find(|p| p.to_lowercase() == lower).map(|p| p.to_string())
    }
    fn table(&self, path: &str) -> Option<Table> {
        let cells = |rows: &[&[&str]]| Some(rows.iter().map(|r| r.iter().map(|c| c.to_string()).collect()).collect());
        match path {
            TABLE => Some(Table {
                key: vec!["name".into()],
                columns: vec![("name".into(), ColumnType::Text), ("count".into(), ColumnType::Int { min: 0, max: 1_000_000 }), ("speed".into(), ColumnType::Float)],
                rows: Some(HashSet::from(["Alpha".to_string(), "Beta".into(), "Bravo".into()])),
                cells: cells(&[&["Alpha", "1", "0.5"], &["Beta", "2", "1"], &["Bravo", "3", "1"]]),
                ..Default::default()
            }),
            POINTS => Some(Table {
                key: vec!["#".into()],
                columns: vec![("x".into(), ColumnType::Float), ("y".into(), ColumnType::Float)],
                rows: Some(HashSet::from(["0".to_string(), "1".into()])),
                cells: cells(&[&["0", "5"], &["1", "6"]]),
                ..Default::default()
            }),
            _ => None,
        }
    }
    fn may_be_new(&self, _: &str) -> bool {
        false
    }
}

fn game(store: &Tables) -> Game<'_> {
    Game { nebula: Version::parse("2.0.0").unwrap(), region: Some("RMGE01"), extra_languages: &[], device_features: None, names: None, store: Some(store) }
}

fn installed(id: &str, touches: Touches) -> Installed {
    Installed { id: id.into(), version: Version::parse("1.0.0").unwrap(), on: true, file: format!("{id}.luma"), conflicts: Vec::new(), needs: Vec::new(), touches }
}

fn check_with(bytes: &[u8], game: Option<&Game>, others: &[Installed]) -> Report {
    validate(&Input { source: Source::Bytes(bytes, "test.luma"), game, installed: others, platforms: &["windows-x64"], options: None, position: None })
}

fn codes(r: &Report) -> Vec<u16> {
    r.findings.iter().map(|f| f.code).collect()
}

const LAYER: (&str, &str) = ("layers", r#"[{"name": "base"}]"#);

// ---------------------------------------------------------------- M-3: memory

/// Each kind of file has its own most, said from the size it states, before any of it is unpacked: the entries here hold
/// a few bytes and state one more than they may be.
#[test]
fn each_kind_of_file_has_its_most_said_before_it_is_unpacked() {
    let _alone = ALONE.lock().unwrap_or_else(|e| e.into_inner());
    for (name, most) in [
        ("code/windows-x64/test.mod.dll", 256 * MIB),
        ("layers/base/files/ObjectData/Kuribo.arc/Kuribo.gltf", 256 * MIB),
        ("layers/base/files/ObjectData/Kuribo.arc/KURIBO.GLB", 256 * MIB),
        ("saves/RMGE01/one.bin", 16 * MIB),
        ("kit/shop/items.json", 4 * MIB),
    ] {
        let of = |size: usize| {
            let mut e = deflated(name, b"a few bytes");
            e.size = Some(size as u64);
            let bytes = luma(&[LAYER], &[e]);
            most_held(|| check_with(&bytes, None, &[]))
        };
        let (held, over) = of(most + 1);
        let said: Vec<&luma_validate::Finding> = over.findings.iter().filter(|f| f.code == 105).collect();
        assert_eq!(said.len(), 1, "{name}: {:?}", codes(&over));
        assert!(said[0].args.contains(&("expected", Arg::Text(most.to_string()))), "{name}: {:?}", said[0]);
        assert!(!codes(&over).contains(&106), "{name} was unpacked: {:?}", codes(&over));
        assert!(held < 4 * MIB, "{name}: {held} bytes held");
        // At its most it is looked at (here it lies about its size), and the size alone takes no room.
        let (held, at) = of(most);
        assert!(!codes(&at).contains(&105) && codes(&at).contains(&106), "{name}: {:?}", codes(&at));
        assert!(held < 4 * MIB, "{name}: {held} bytes held for a size it only states");
    }
}

/// 192 MiB of pictures in an archive of 200 KB: each is read past its checksum a piece at a time, and held never.
#[test]
fn media_is_never_held() {
    let _alone = ALONE.lock().unwrap_or_else(|e| e.into_inner());
    let zeros = vec![0u8; 8 * MIB];
    let one = deflated("media/a.png", &zeros);
    let entries: Vec<E> = (0..24).map(|i| E { name: format!("media/{i}.png"), ..one.clone() }).collect();
    let bytes = luma(&[], &entries);
    drop((zeros, entries, one));
    assert!(bytes.len() < MIB, "{}", bytes.len());
    let (held, report) = most_held(|| check_with(&bytes, None, &[]));
    assert_eq!(codes(&report).iter().filter(|&&c| c == 215).count(), 24, "{:?}", codes(&report));
    assert!(held < 8 * MIB, "{held} bytes held");
}

/// What several rules read is held between them up to 64 MiB, whatever the mod brings.
#[test]
fn files_the_rules_read_are_held_up_to_a_limit() {
    let _alone = ALONE.lock().unwrap_or_else(|e| e.into_inner());
    let zeros = vec![0u8; 12 * MIB];
    let one = deflated("x", &zeros);
    let entries: Vec<E> = (0..12).map(|i| E { name: format!("code/windows-x64/{i}.dll"), ..one.clone() }).collect();
    let bytes = luma(&[], &entries);
    drop((zeros, entries, one));
    let (held, _) = most_held(|| check_with(&bytes, None, &[]));
    assert!(held < 100 * MIB, "{held} bytes held");
}

// ---------------------------------------------------------------- M-4: work

/// Two mods of 50,000 cells each, every one shared: named in a moment, in 200 notes and one that counts the rest.
#[test]
fn two_mods_sharing_fifty_thousand_cells_are_compared_at_once() {
    let _alone = ALONE.lock().unwrap_or_else(|e| e.into_inner());
    const CELLS: usize = 50_000;
    let rows: Vec<String> = (0..CELLS).map(|i| format!(r#"{{"where": {{"name": "R{i}"}}, "values": {{"count": 1}}}}"#)).collect();
    let patch = format!(r#"{{"patch": 1, "key": ["name"], "set": [{}]}}"#, rows.join(","));
    let bytes = luma(&[LAYER], &[deflated("layers/base/patches/stage/table.bcsv.json", patch.as_bytes())]);
    let alone = check_with(&bytes, None, &[]);
    assert_eq!(alone.touches.cells.len(), CELLS);
    let mut touches = alone.touches.clone();
    touches.replaces = (0..CELLS).map(|i| format!("objectdata/{i}.arc")).collect();
    let other = [installed("other.mod", touches)];
    let began = std::time::Instant::now();
    let report = check_with(&bytes, None, &other);
    let took = began.elapsed();
    let notes: Vec<_> = report.findings.iter().filter(|f| f.code == 404).collect();
    assert_eq!(notes.len(), 201);
    let count = notes.iter().find(|f| f.args.contains(&("count", Arg::Text((CELLS - 200).to_string())))).expect("one note counts the rest");
    assert!(message(count, "UsEnglish").contains("this and 49800 more changes"), "{}", message(count, "UsEnglish"));
    assert!(notes.iter().all(|f| unfilled(f).is_none()));
    // Compared one by one it is 2.5 billion texts: minutes. Compared by sets it is well under this, unoptimised too.
    assert!(took.as_secs() < 20, "{took:?}");
}

// ---------------------------------------------------------------- M-11: every clash is named

const NAMED: &str = "layers/base/patches/stage/table.bcsv.json";
const PLACED: &str = "layers/base/patches/stage/points.bcsv.json";

/// What the mod of one patch changes, checked with the game's tables or without.
fn touched(name: &str, patch: &str, with_game: bool) -> Touches {
    let store = Tables;
    let game = game(&store);
    let report = check_with(&luma(&[LAYER], &[file(name, patch.as_bytes())]), with_game.then_some(&game), &[]);
    assert!(report.findings.iter().all(|f| f.level == luma_validate::Level::Note), "{patch}: {:?}", report.findings);
    report.touches
}

#[test]
fn a_selector_s_rows_are_recorded_as_the_cells_they_are() {
    let sep = |parts: &[&str]| parts.join("\u{1f}");
    let select = r#"{"patch": 1, "key": ["name"], "select": [{"match": {"name": {"prefix": "B"}}, "values": {"count": 5, "speed": 2}}]}"#;
    let table = "stage/table.bcsv";
    let want = [sep(&[table, "Beta", "count"]), sep(&[table, "Beta", "speed"]), sep(&[table, "Bravo", "count"]), sep(&[table, "Bravo", "speed"])];
    assert_eq!(touched(NAMED, select, true).cells, want);
    // Without the game's rows: every row of its columns.
    assert_eq!(touched(NAMED, select, false).cells, [sep(&[table, "*", "count"]), sep(&[table, "*", "speed"])]);
    let by_place = r##"{"patch": 1, "key": ["#"], "select": [{"match": {"x": {"equals": 1}}, "values": {"y": 2}}]}"##;
    assert_eq!(touched(PLACED, by_place, true).cells, [sep(&["stage/points.bcsv", "1", "y"])]);
}

/// Each way of changing a cell against each other way: named in either order, and by the plan of which mods are
/// compared at all (cross.rs), and not named where the cells differ.
#[test]
fn two_mods_changing_one_cell_are_named_however_each_says_it() {
    let store = Tables;
    let game = game(&store);
    let set = |row: &str, column: &str| format!(r#"{{"patch": 1, "key": ["name"], "set": [{{"where": {{"name": "{row}"}}, "values": {{"{column}": 4}}}}]}}"#);
    let select = |prefix: &str, column: &str| format!(r#"{{"patch": 1, "key": ["name"], "select": [{{"match": {{"name": {{"prefix": "{prefix}"}}}}, "values": {{"{column}": 5}}}}]}}"#);
    let place = |row: u32, column: &str| format!(r##"{{"patch": 1, "key": ["#"], "set": [{{"where": {{"#": {row}}}, "values": {{"{column}": 4}}}}]}}"##);
    let rows = r##"{"patch": 1, "key": ["#"], "rows": [{"x": 1, "y": 2}]}"##.to_string();
    // The file, the two patches, whether the game's tables are at hand, and how many cells clash.
    let cases: Vec<(&str, String, String, bool, usize)> = vec![
        (NAMED, set("Beta", "count"), set("Beta", "count"), true, 1),
        (NAMED, select("B", "count"), set("Beta", "count"), true, 1),
        (NAMED, select("B", "count"), select("Br", "count"), true, 1),
        (NAMED, select("B", "count"), set("Alpha", "count"), true, 0),
        (NAMED, select("B", "count"), set("Beta", "speed"), true, 0),
        (NAMED, select("B", "count"), set("Beta", "count"), false, 1),
        (NAMED, select("B", "count"), select("A", "count"), false, 1),
        (NAMED, select("B", "count"), set("Beta", "speed"), false, 0),
        (PLACED, rows.clone(), place(1, "y"), true, 1),
        (PLACED, rows.clone(), place(0, "x"), false, 1),
        (PLACED, rows, r##"{"patch": 1, "key": ["#"], "select": [{"match": {"x": {"prefix": ""}}, "values": {"y": 2}}]}"##.into(), true, 2),
    ];
    for (name, a, b, with_game, want) in &cases {
        for (mine, theirs) in [(a, b), (b, a)] {
            let their_touches = touched(name, theirs, *with_game);
            let other = [installed("other.mod", their_touches.clone())];
            let report = check_with(&luma(&[LAYER], &[file(name, mine.as_bytes())]), with_game.then_some(&game), &other);
            let notes: Vec<String> = report.findings.iter().filter(|f| f.code == 404).map(|f| message(f, "UsEnglish")).collect();
            assert_eq!(notes.len(), *want, "{mine}\nand {theirs}: {notes:?}");
            assert!(notes.iter().all(|n| n.contains("the column")), "{notes:?}");
            let facts = |id: &str, touches: &Touches| Some(cross::Facts { id: id.into(), touches: touches.clone(), ..Default::default() });
            let plan = cross::plan(&[facts("test.mod", &report.touches), facts("other.mod", &their_touches), facts("third.mod", &Touches::default())]);
            let reads = if *want > 0 { vec![vec![1], vec![0], vec![]] } else { vec![vec![]; 3] };
            assert_eq!(plan, reads, "{mine}\nand {theirs}");
        }
    }
}

// ---------------------------------------------------------------- M-9 and M-10: what a kept report stands for

/// A folder of its own, taken away at the end.
struct Folder(PathBuf);

impl Folder {
    fn new(name: &str) -> Folder {
        let at = std::env::temp_dir().join(format!("luma-validate-{}-{name}", std::process::id()));
        let _ = std::fs::remove_dir_all(&at);
        std::fs::create_dir_all(&at).unwrap();
        Folder(at)
    }
    fn write(&self, name: &str, data: &[u8]) -> PathBuf {
        let at = self.0.join(name);
        std::fs::create_dir_all(at.parent().unwrap()).unwrap();
        std::fs::write(&at, data).unwrap();
        at
    }
}

impl Drop for Folder {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

/// Writes `data` over `at` and puts the file's time back, as one who hides a change would.
fn write_unseen(at: &Path, data: &[u8]) {
    let time = std::fs::metadata(at).unwrap().modified().unwrap();
    std::fs::write(at, data).unwrap();
    std::fs::File::options().write(true).open(at).unwrap().set_modified(time).unwrap();
    assert_eq!(std::fs::metadata(at).unwrap().modified().unwrap(), time);
}

/// The check at a start, from the kept report `saved` as it is written and read back.
fn start(source: Source, saved: &Report, others: &[Installed], game: Option<&Game>) -> Report {
    let kept = Saved::parse(&Saved::from_report(saved, "game").to_bytes()).unwrap();
    recheck(&Input { source, game, installed: others, platforms: &["windows-x64"], options: None, position: None }, Some(&kept), "game")
}

#[test]
fn a_placed_mod_keeps_its_report_until_a_file_changes() {
    let store = Tables;
    let game = game(&store);
    let at = Folder::new("placed");
    at.write("luma.json", &manifest(&[LAYER]));
    let bad = |name: &str| format!(r#"{{"patch": 1, "key": ["name"], "set": [{{"where": {{"name": "{name}"}}, "values": {{"count": 3}}}}]}}"#);
    let patch = at.write(NAMED, bad("Gamma").as_bytes());
    let library = at.write("code/windows-x64/test.mod.dll", &[7; 64]);
    let check = |saved: Option<&Report>, others: &[Installed]| match saved {
        Some(saved) => start(Source::Folder(&at.0), saved, others, Some(&game)),
        None => validate(&Input { source: Source::Folder(&at.0), game: Some(&game), installed: others, platforms: &["windows-x64"], options: None, position: None }),
    };
    let full = check(None, &[]);
    assert!(full.full && codes(&full).contains(&402), "{:?}", codes(&full));
    let again = check(Some(&full), &[]);
    assert!(!again.full, "nothing changed, and every rule ran");
    assert_eq!((&again.findings, &again.touches, &again.not_checked), (&full.findings, &full.touches, &full.not_checked));
    // The report of a start stands at the next one.
    assert!(!check(Some(&again), &[]).full);

    // A patch changed, its size the same: its time says so.
    std::thread::sleep(std::time::Duration::from_millis(20));
    std::fs::write(&patch, bad("Alpha")).unwrap();
    let changed = check(Some(&full), &[]);
    assert!(changed.full && !codes(&changed).contains(&402), "{:?}", codes(&changed));
    // A file more.
    at.write("media/more.png", b"x");
    let more = check(Some(&changed), &[]);
    assert!(more.full && codes(&more).contains(&215));
    // The library changed with its size and time put back: it is read at every start.
    write_unseen(&library, &[8; 64]);
    assert!(check(Some(&more), &[]).full, "a library changed unseen");
    // What another mod makes of the galaxies' layers was read too.
    let now = check(None, &[]);
    let scenarios = Touches { scenarios: vec!["moongalaxy\u{1f}1\u{1f}Zone\u{1f}10\u{1f}whole".into()], ..Default::default() };
    assert!(check(Some(&now), &[installed("other.mod", scenarios)]).full, "another mod's scenario cells");
    assert!(!check(Some(&now), &[installed("other.mod", Touches::default())]).full);
}

/// The user's item 5 of 2.0.1: the game converts a placed mod's Dolphin textures and keeps its notes in
/// `layers/<layer>/textures/.dolphin/`. They were said to be illegal files of the mod (L306) at every start.
#[test]
fn the_games_notes_beside_a_placed_mods_textures_say_nothing() {
    let at = Folder::new("notes");
    at.write("luma.json", &manifest(&[LAYER]));
    at.write("layers/base/textures/kuribo/KuriboBody.png", b"the converted one");
    let check = |saved: Option<&Report>| match saved {
        Some(saved) => start(Source::Folder(&at.0), saved, &[], None),
        None => validate(&Input { source: Source::Folder(&at.0), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None }),
    };
    let before = check(None);
    assert!(before.findings.is_empty(), "{:?}", before.findings);
    let theirs = "tex1_8x8_00000000000000ff_14.png";
    let notes = [
        ("names", b"0123456789abcdef\n".to_vec()),
        ("unmatched.txt", format!("# none of the game's\nRMGP01/{theirs}\n").into_bytes()),
        ("RMGE01/tex1_8x8_000000000000000a_14.png", b"the converted one".to_vec()),
        (&format!("RMGP01/{theirs}"), b"another region's".to_vec()),
    ];
    for (name, data) in &notes {
        at.write(&format!("layers/base/textures/.dolphin/{name}"), data);
    }
    let with = check(None);
    assert!(with.findings.is_empty(), "{:?}", with.findings);
    // The notes are no change of the mod: its report stands, and still does when the game writes them anew.
    assert_eq!(with.fingerprint, before.fingerprint);
    assert!(!check(Some(&before)).full, "the notes made the mod another one");
    at.write("layers/base/textures/.dolphin/names", b"fedcba9876543210, longer\n");
    assert!(!check(Some(&before)).full, "the notes written anew made the mod another one");

    // A .luma made from the folder has none of them, but the file set aside at its own place: on a game of that region
    // it stands for a texture.
    let out = Folder::new("notes-made");
    let made = out.0.join("made.luma");
    luma_validate::write::luma_from_folder(&at.0, &made).unwrap();
    let names: Vec<String> = luma_validate::write::luma_entries(&at.0).unwrap().into_iter().map(|(n, _)| n).collect();
    assert_eq!(names, ["luma.json", &format!("layers/base/textures/RMGP01/{theirs}"), "layers/base/textures/kuribo/KuriboBody.png"]);
    let packed = validate(&Input { source: Source::File(&made), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None });
    assert!(packed.findings.is_empty(), "{:?}", packed.findings);
    // A pack that is no .luma has its notes at its top.
    let aside = luma_validate::write::set_aside(&at.0.join("layers/base/textures/.dolphin"), "");
    assert_eq!(aside.iter().map(|(n, _)| n.as_str()).collect::<Vec<_>>(), [format!("RMGP01/{theirs}")]);

    // In a .luma they are the maker's, and refused, each by its name; so is such a folder anywhere else in a mod.
    let mut entries: Vec<E> = notes.iter().map(|(name, data)| file(&format!("layers/base/textures/.dolphin/{name}"), data)).collect();
    entries.push(file("layers/base/textures/kuribo/KuriboBody.png", b"x"));
    let packed = check_with(&luma(&[LAYER], &entries), None, &[]);
    let said: Vec<(u16, &str)> = packed.findings.iter().map(|f| (f.code, f.file.as_str())).collect();
    assert_eq!(said, [(306, "layers/base/textures/.dolphin/names"), (306, "layers/base/textures/.dolphin/unmatched.txt")]);
    at.write("layers/base/.dolphin/names", b"x");
    let elsewhere = check(None);
    assert!(!elsewhere.findings.is_empty() && elsewhere.findings.iter().all(|f| f.code == 306 && f.file.starts_with("layers/base/.dolphin")), "{:?}", elsewhere.findings);
}

/// Four bytes that bring the CRC-32 of `data` followed by them to `want`.
fn forge(data: &[u8], want: u32) -> [u8; 4] {
    let table: Vec<u32> = (0..256u32).map(|n| (0..8).fold(n, |c, _| if c & 1 == 1 { 0xedb8_8320 ^ (c >> 1) } else { c >> 1 })).collect();
    // Backwards from the wanted end: which table entries four steps must have used.
    let mut entries = [0usize; 4];
    let mut crc = !want;
    for slot in entries.iter_mut().rev() {
        *slot = table.iter().position(|t| t >> 24 == crc >> 24).unwrap();
        crc = (crc ^ table[*slot]) << 8;
    }
    let mut crc = !crc32fast::hash(data);
    entries.map(|e| {
        let byte = (crc ^ e as u32) as u8;
        crc = table[e] ^ (crc >> 8);
        byte
    })
}

#[test]
fn a_file_made_to_have_the_same_checksum_does_not_keep_the_report() {
    let of = |picture: &[u8]| luma(&[], &[file("media/a.png", picture)]);
    let good = of(b"the picture that was checked, and more");
    let mut other = b"another picture, of the same size ".to_vec();
    let last = forge(&other, crc32fast::hash(b"the picture that was checked, and more"));
    other.extend_from_slice(&last);
    let forged = of(&other);
    assert!(good.len() == forged.len() && good != forged);
    assert_eq!(crc32fast::hash(&other), crc32fast::hash(b"the picture that was checked, and more"));

    // The bytes in memory, and a file put in the first one's place with its time.
    let full = check_with(&good, None, &[]);
    assert!(!start(Source::Bytes(&good, "test.luma"), &full, &[], None).full);
    assert!(start(Source::Bytes(&forged, "test.luma"), &full, &[], None).full, "a forged checksum kept the report");
    let at = Folder::new("forged");
    let path = at.write("test.luma", &good);
    let full = validate(&Input { source: Source::File(&path), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None });
    assert!(!start(Source::File(&path), &full, &[], None).full);
    // The same file copied elsewhere, with another time: its every entry is read once more, and the report stands.
    let copy = at.write("copy/test.luma", &good);
    std::fs::File::options().write(true).open(&copy).unwrap().set_modified(std::time::UNIX_EPOCH + std::time::Duration::from_secs(1_000_000_000)).unwrap();
    assert!(!start(Source::File(&copy), &full, &[], None).full);
    // (A time of its own: Windows' clock steps so coarsely that this write can carry the first file's.)
    std::fs::write(&copy, &forged).unwrap();
    std::fs::File::options().write(true).open(&copy).unwrap().set_modified(std::time::UNIX_EPOCH + std::time::Duration::from_secs(1_000_000_001)).unwrap();
    assert!(start(Source::File(&copy), &full, &[], None).full, "another file kept the report");
    // Code is read at every start, whatever the file's time says.
    let code = |b: u8| luma(&[], &[file("code/windows-x64/test.mod.dll", &[b; 64])]);
    let mut same_crc = code(7);
    let full_path = at.write("code.luma", &same_crc);
    let full = validate(&Input { source: Source::File(&full_path), game: None, installed: &[], platforms: &["windows-x64"], options: None, position: None });
    let place = same_crc.windows(64).position(|w| w == [7; 64]).unwrap();
    same_crc[place] = 9;
    write_unseen(&full_path, &same_crc);
    assert!(start(Source::File(&full_path), &full, &[], None).full, "a library changed unseen");
}

// ---------------------------------------------------------------- M-7: the archives made to harm, as .luma files

/// The importer checks a .luma as the player gives it, so what its unpacking would hide is refused here: the corpus of
/// `tests/hostile`, each refused for its own fault.
#[test]
fn the_hostile_archives_are_refused_as_mods() {
    let corpus = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/hostile");
    for (file, want) in [
        ("m143-zip-ratio/Ratio.zip", vec![107, 200]),
        ("m143-zip-twice/Twice.zip", vec![103, 200]),
        ("m143-zip-case/Case.zip", vec![103, 200]),
        ("m143-zip-escape/Escape.zip", vec![102, 104, 200]),
        ("m143-zip-cut/Cut.zip", vec![100]),
    ] {
        let bytes = std::fs::read(corpus.join(file)).unwrap();
        let report = check_with(&bytes, None, &[]);
        assert!(report.findings.iter().any(|f| f.level == luma_validate::Level::Error), "{file}");
        let said = codes(&report);
        assert!(want.iter().all(|c| said.contains(c)), "{file}: {said:?}");
    }
}
