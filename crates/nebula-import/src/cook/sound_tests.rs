//! The sound cook's tests (`sound.rs`).
use super::*;

const ALL: [Code; 51] = {
    use Code::*;
    [
        NoteOn, NoteGate, NoteOff, LastNote, ParamRaw, ParamByte, OpenTrack, CloseTrack, Call, CallIf, Return, ReturnIf, Jump,
        JumpIf, JumpTable, CallTable, LoopStart, LoopEnd, ReadPort, WritePort, CheckImport, CheckExport, ParentWritePort,
        ChildWritePort, ParentReadPort, ChildReadPort, RegLoad, Reg, RegUnary, RegTable, Tempo, BankProgram, Bank, Program,
        EnvScale, EnvSet, SimpleAdsr, BusConnect, IirCutoff, IirSet, FirSet, Wait, InterruptTable, InterruptOn, InterruptOff,
        InterruptReturn, InterruptClear, InterruptTimer, Sync, Nop, Finish,
    ]
};

fn screaming(code: Code) -> String {
    let mut s = String::from("SEQ_");
    for (i, c) in format!("{code:?}").chars().enumerate() {
        if c.is_ascii_uppercase() && i > 0 {
            s.push('_');
        }
        s.push(c.to_ascii_uppercase());
    }
    s
}

#[test]
fn codes_are_the_games() {
    let header = include_str!("../../../../native/petari/include/Game/Sound/SoundData.hpp");
    let body = &header[header.find("enum SeqCode").unwrap()..header.find("SEQ_CODES").unwrap()];
    let names: Vec<&str> = body
        .lines()
        .filter_map(|l| l.trim().strip_prefix("SEQ_"))
        .map(|l| l.split(|c: char| !(c.is_ascii_alphanumeric() || c == '_')).next().unwrap())
        .collect();
    let ours: Vec<String> = ALL.iter().map(|c| screaming(*c)[4..].to_string()).collect();
    assert_eq!(names, ours);
    for (i, c) in ALL.iter().enumerate() {
        assert_eq!(*c as usize, i);
    }
}

#[test]
fn a_program_decodes_with_its_targets_as_operations() {
    #[rustfmt::skip]
    let b = [
        0xE0, 0x00, 0x78,             // 0x00: tempo 120
        0xC1, 0x02, 0x00, 0x00, 0x14, // 0x03: open track 2 at 0x14
        0xC3, 0x00, 0x00, 0x10,       // 0x08: call 0x10
        0xF0, 0x81, 0x00,             // 0x0C: wait 128
        0xFF,                         // 0x0F: finish
        0x3C, 0x03, 0x64,             // 0x10: note on (key 60, slot 3, velocity 100)
        0xC5,                         // 0x13: return
        0x40, 0x00, 0x50, 0x00,       // 0x14: gate (key 64, velocity 80, length 0)
        0xFF,                         // 0x18: finish
    ];
    let program = decode_program(&b, &[0]).unwrap();
    let codes: Vec<Code> = program.ops.iter().map(|o| o.code).collect();
    use Code::*;
    assert_eq!(codes, vec![Tempo, OpenTrack, Call, Wait, Finish, NoteOn, Return, NoteGate, Finish]);
    assert_eq!(program.ops[1].args[..2], [2, 7]);
    assert_eq!(program.ops[2].args[0], 5);
    assert_eq!(program.ops[3].args[0], 128);
    assert_eq!(program.ops[5].args[..3], [3, 60, 100]);
    assert_eq!(program.ops[6].args[0], 7); // where a return with no call goes on: the operation at 0x14
    assert_eq!(program.ops[7].args[..4], [0, 0x40, 0x50, 0]);
    let file = program_file(&b, &[vec![0]]).unwrap();
    assert_eq!(&file[..4], b"NSEQ");
    let word = |i: usize| u32::from_le_bytes(file[4 * i..4 * i + 4].try_into().unwrap());
    assert_eq!(word(2), 9); // operations
    assert_eq!(word(6), 2); // tracks: the root and its child
    assert_eq!(word(7), 4); // note slots: slot 3
    assert_eq!(word(8), 1); // stack: one call
    assert_eq!(word(9), 0); // envelope points: none set
}

#[test]
fn the_envelope_bound_counts_through_the_ending_mode() {
    #[rustfmt::skip]
    let b = [
        0xE8, 0x00, 0x00, 0x00, 0x06, // 0x00: envelope of oscillator 0 at 0x06
        0xFF,                         // 0x05: finish
        0x00, 0x00, 0x00, 0x10, 0x7F, 0xFF, // 0x06: mode 0
        0x00, 0x01, 0x00, 0x10, 0x00, 0x00, // 0x0C: mode 1
        0x00, 0x0F, 0x00, 0x00, 0x00, 0x00, // 0x12: mode 0xF ends it
    ];
    let file = program_file(&b, &[vec![0]]).unwrap();
    assert_eq!(word(&file, 9), 3);
    // No ending mode before the program's end.
    let b = [0xE8, 0x00, 0x00, 0x00, 0x06, 0xFF, 0x00, 0x00, 0x00, 0x10, 0x7F, 0xFF];
    assert!(program_file(&b, &[vec![0]]).is_err());
}

#[test]
fn the_stack_bound_counts_nested_calls_and_loops() {
    #[rustfmt::skip]
    let b = [
        0xCB, 0x00, 0x02,             // 0x00: loop 2
        0xC3, 0x00, 0x00, 0x09,       // 0x03: call 0x09
        0xCC,                         // 0x07: loop end
        0xFF,                         // 0x08: finish
        0xCB, 0x00, 0x03,             // 0x09: loop 3
        0xC3, 0x00, 0x00, 0x12,       // 0x0C: call 0x12
        0xCC,                         // 0x10: loop end
        0xC5,                         // 0x11: return
        0xC5,                         // 0x12: return
    ];
    let file = program_file(&b, &[vec![0]]).unwrap();
    // loop, call, loop, call.
    assert_eq!(word(&file, 8), 4);
    // A call to itself nests without end.
    let b = [0xC3, 0x00, 0x00, 0x00, 0xFF];
    assert!(program_file(&b, &[vec![0]]).is_err());
}

#[test]
fn a_register_prefix_marks_its_operands() {
    // 0x91 (two operands): mask 0x40 marks the second; parameter 5 from register 2.
    let op = decode(&[0x91, 0x40, 0xB9, 0x05, 0x02], 0).unwrap();
    assert_eq!(op.code, Code::ParamRaw);
    assert_eq!(op.registers, REGISTER_FORM | 2);
    assert_eq!(op.args[..3], [5, 2, 0]);
    assert_eq!(op.end, 5);
    // Note on by key, slot, velocity: the slot moves first, its register bit with it.
    let op = decode(&[0x91, 0x80, 0xB1, 0x07, 0x01, 0x7F], 0).unwrap();
    assert_eq!(op.args[..3], [1, 7, 0x7F]);
    assert_eq!(op.registers, REGISTER_FORM | 2);
}

#[test]
fn overlapping_code_is_refused() {
    // A jump into the middle of the tempo operation's operand.
    let b = [0xE0, 0xC7, 0x00, 0x00, 0x01, 0xFF];
    assert!(decode_program(&b, &[0, 1]).is_err());
}

fn word(file: &[u8], i: usize) -> u32 {
    u32::from_le_bytes(file[4 * i..4 * i + 4].try_into().unwrap())
}

/// The game's own sound data cooks whole. NEBULA_DISC_FILES: an extracted disc's files folder; NEBULA_SOUND_ARCHIVES:
/// more SMR.szs files (mods'), separated by ';'. cargo test -p nebula-import --lib the_disc_cooks -- --ignored
/// --nocapture
#[test]
#[ignore]
fn the_disc_cooks() {
    use super::super::archive;
    let read = |path: &str| {
        let bytes = std::fs::read(path).unwrap_or_else(|e| panic!("{path}: {e}"));
        if archive::is_compressed(&bytes) { archive::expand(&bytes).unwrap() } else { bytes }
    };
    let files = std::env::var("NEBULA_DISC_FILES").expect("NEBULA_DISC_FILES");
    let mut archives = vec![format!("{files}/AudioRes/SMR.szs")];
    if let Ok(more) = std::env::var("NEBULA_SOUND_ARCHIVES") {
        archives.extend(more.split(';').filter(|s| !s.is_empty()).map(str::to_string));
    }
    for path in &archives {
        let file = archive(&read(path)).unwrap_or_else(|e| panic!("{path}: {e:#}"));
        assert_eq!(archive(&file).unwrap(), file);
        let names = sound_names(&file).unwrap();
        println!("{path}: {} sound names", names.len());
        if path.ends_with("/AudioRes/SMR.szs") && path.starts_with(&files) {
            assert_eq!(names.len(), 3487);
            assert!(names.iter().any(|n| n == "SE_PM_JUMP_M") && names.iter().any(|n| n == "SE_SY_2P_ASSIST_JUMP"));
        }
        let effects = word(&file, 9) as usize;
        let seq = &file[effects..effects + word(&file, 10) as usize];
        println!(
            "{path}: {} bytes, sections {} groups {} items {}, banks {} wave banks {}, effects: {} groups {} entries {} ops, tracks {} slots {} stack {} envelope {}",
            file.len(), word(&file, 2), word(&file, 3), word(&file, 4), word(&file, 6), word(&file, 7),
            word(seq, 4), word(seq, 5), word(seq, 2), word(seq, 6), word(seq, 7), word(seq, 8), word(seq, 9)
        );
    }
    // Each wave names the group whose waves it is among.
    for path in &archives {
        let file = archive(&read(path)).unwrap();
        let mut banks = 0;
        for at in file.windows(4).enumerate().filter(|(_, w)| *w == WAVE_BANK_MAGIC).map(|(at, _)| at) {
            let bank = &file[at..];
            let (groups, waves) = (word(bank, 3) as usize, word(bank, 4) as usize);
            let mut count = 0;
            for g in 0..groups {
                let (first, n) = (word(bank, 8 + 3 * g + 1) as usize, word(bank, 8 + 3 * g + 2) as usize);
                for w in first..first + n {
                    assert_eq!(word(bank, 8 + 3 * groups + 10 * w + 9) as usize, g);
                }
                count += n;
            }
            assert_eq!(count, waves);
            banks += 1;
        }
        println!("{path}: {banks} wave banks, each wave's group its own");
    }
    let (mut count, mut ops, mut tracks, mut slots, mut stack, mut envelope) = (0, 0, 0, 0, 0, 0);
    for member in archive::members(&read(&format!("{files}/AudioRes/Seqs/JaiSeq.arc"))).unwrap() {
        let name = format!("AudioRes/Seqs/JaiSeq.arc/{}", member.path.rsplit('/').next().unwrap());
        assert!(is_sequence_path(&name));
        let file = sequence(&member.bytes).unwrap_or_else(|e| panic!("{name}: {e:#}"));
        count += 1;
        ops += word(&file, 2);
        tracks = tracks.max(word(&file, 6));
        slots = slots.max(word(&file, 7));
        stack = stack.max(word(&file, 8));
        envelope = envelope.max(word(&file, 9));
    }
    println!("sequences {count}: {ops} ops, tracks at most {tracks}, slots at most {slots}, stack at most {stack}, envelope at most {envelope}");
    for member in archive::members(&read(&format!("{files}/AudioRes/Info/JaiMe.arc"))).unwrap() {
        if !member.path.to_ascii_lowercase().ends_with(".bme") {
            continue;
        }
        let file = me_program(&member.bytes).unwrap_or_else(|e| panic!("{}: {e:#}", member.path));
        let entries = word(&file, 2) as usize;
        let most = (0..entries).map(|i| word(&file, 5 + 3 * i)).max().unwrap_or(0);
        let stack = (0..entries).map(|i| word(&file, 6 + 3 * i)).max().unwrap_or(0);
        println!("{}: {entries} entries, {} bytes, tracks at most {most}, stack at most {stack}", member.path, word(&file, 3));
        // Every phrase's own form: its children, and room for their notes (all but ME_TALKBLN_EXCLA, which plays none).
        assert_eq!(entries, DISC_PHRASES.len());
        for (i, &children) in DISC_PHRASES.iter().enumerate() {
            assert_eq!(word(&file, 6 + 3 * i), 1 + u32::from(children), "phrase {i}");
            assert_eq!(word(&file, 7 + 3 * i), u32::from(children != 0), "phrase {i}");
        }
    }
}

#[test]
fn a_long_midi_value_reads_zero() {
    let mut r = Reader { b: &[0x81, 0x82, 0x83, 0x84, 0x05], p: 0 };
    assert_eq!(r.midi().unwrap(), 0);
    assert_eq!(r.p, 4);
}

#[test]
fn a_me_bound_counts_children_once_each() {
    // Addresses from the file's start. Entry (8): open 0 at A, open 1 at B, end. A (0x13): open 0 at B, end. B (0x19): end.
    #[rustfmt::skip]
    let bytes = [
        0, 0, 0, 1, 0, 0, 0, 8,       // one entry, at 8
        0x10, 0x00, 0x00, 0x00, 0x13, // 0x08
        0x10, 0x01, 0x00, 0x00, 0x19, // 0x0D
        0x24,                         // 0x12
        0x10, 0x00, 0x00, 0x00, 0x19, // 0x13
        0x24,                         // 0x18
        0x24,                         // 0x19
    ];
    let file = me_program(&bytes).unwrap();
    assert_eq!(&file[..4], b"NMES");
    let word = |i: usize| u32::from_le_bytes(file[4 * i..4 * i + 4].try_into().unwrap());
    assert_eq!(word(2), 1);
    assert_eq!(word(4), 0); // no level
    assert_eq!(word(5), 8); // start
    assert_eq!(word(6), 4); // itself, child 0 (A and its child), child 1
    assert_eq!(word(7), 0); // stack: no call or loop
}

#[test]
fn a_me_stack_bound_counts_calls_loops_and_children() {
    // Entry (8): loop 2, call C, loop end, open 0 at D, end. C (0x16): return. D (0x17): call C, end.
    #[rustfmt::skip]
    let bytes = [
        0, 0, 0, 1, 0, 0, 0, 8,       // one entry, at 8
        0x33, 0x00, 0x02,             // 0x08: loop 2
        0x31, 0x00, 0x00, 0x16,       // 0x0B: call C
        0x34,                         // 0x0F: loop end
        0x10, 0x00, 0x00, 0x00, 0x17, // 0x10: open 0 at D
        0x24,                         // 0x15: end
        0x32,                         // 0x16: C: return
        0x31, 0x00, 0x00, 0x16,       // 0x17: D: call C
        0x24,                         // 0x1B: end
    ];
    let file = me_program(&bytes).unwrap();
    let word = |i: usize| u32::from_le_bytes(file[4 * i..4 * i + 4].try_into().unwrap());
    assert_eq!(word(7), 2); // the entry's loop and call; D's one call
    // A call to itself nests without end.
    let bytes = [0, 0, 0, 1, 0, 0, 0, 8, 0x31, 0x00, 0x00, 0x08, 0x24];
    assert!(me_program(&bytes).is_err());
}

/// A BME of `phrases`, each the number of its child tracks: the form of the game's own (a phrase without children only
/// ends; every other opens its children and ends, and each child only calls a note's definition, then ends). The phrase
/// itself calls nothing, so its room comes from its children alone.
fn a_games_me_program(phrases: &[u8]) -> Vec<u8> {
    let mut bytes = Vec::new();
    let head = 4 + 4 * phrases.len();
    let (child, note) = (head, head + 6);
    let at24 = |to: usize| [(to >> 16) as u8, (to >> 8) as u8, to as u8];
    let mut code = vec![0x40];
    code.extend(at24(note)); // child: a note by its definition, velocity 100
    code.extend([100, 0x24]);
    code.extend([0x70, 0x86, 60, 0x71]); // the definition: key 60
    bytes.extend((phrases.len() as u32).to_be_bytes());
    for &children in phrases {
        bytes.extend(((head + code.len()) as u32).to_be_bytes());
        for c in 0..children {
            code.extend([0x10, c]);
            code.extend(at24(child));
        }
        code.push(0x24);
    }
    bytes.extend(code);
    bytes
}

/// The game walks a phrase's program itself for the room its calls need (SoundDataCheck::meStackNeed): its table of operand
/// bytes is this cook's.
#[test]
fn me_operands_are_the_games() {
    let source = include_str!("../../../../native/petari/src/Game/Sound/SoundDataCheck.cpp");
    let table = &source[source.find("cMeOperands[0xa0] = {").unwrap()..];
    let table = &table[table.find('{').unwrap() + 1..table.find('}').unwrap()];
    let theirs: Vec<usize> = table
        .lines()
        .flat_map(|l| l.split("//").next().unwrap().split(','))
        .filter_map(|v| v.trim().parse().ok())
        .collect();
    let ours: Vec<usize> = (0..0xA0u8)
        .map(|code| {
            let mut b = vec![0; 512]; // room for the note list an operand of zeros names
            b[0] = code;
            me_op(&b, 0).unwrap().end - 1
        })
        .collect();
    assert_eq!(theirs, ours);
}

/// The child tracks of the disc's 40 phrases, in the table's order (the same on all three discs); ME_TALKBLN_EXCLA has none
/// and plays nothing.
#[rustfmt::skip]
const DISC_PHRASES: [u8; 40] = [
    1, 1, 2, 1, 2, 2, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 3, 4, 1, 1, 1, 1, 1, 1,
];

/// A phrase's room is its children's need too, however little it calls itself: 2.0.0 cooked 0 for every child, so the game
/// dropped every note of every phrase.
#[test]
fn every_me_phrase_has_room_for_its_childrens_notes() {
    let file = me_program(&a_games_me_program(&DISC_PHRASES)).unwrap();
    assert_eq!(word(&file, 2), 40);
    for (i, &children) in DISC_PHRASES.iter().enumerate() {
        let (tracks, stack) = (word(&file, 6 + 3 * i), word(&file, 7 + 3 * i));
        assert_eq!(tracks, 1 + u32::from(children), "phrase {i}");
        assert_eq!(stack, u32::from(children != 0), "phrase {i}");
    }
}

/// The deepest track counts wherever it hangs, and a program opened from several places has one answer in any order.
#[test]
fn a_me_stack_bound_is_the_deepest_tracks() {
    // A (8): open 0 at B, end. B (0x0E): call C, open 0 at D, end. C (0x18): return. D (0x19): loop 2, loop 2, call C, loop
    // end twice, end.
    #[rustfmt::skip]
    let bytes = [
        0, 0, 0, 1, 0, 0, 0, 8,       // one entry, at 8
        0x10, 0x00, 0x00, 0x00, 0x0E, // 0x08: A
        0x24,                         // 0x0D
        0x31, 0x00, 0x00, 0x18,       // 0x0E: B
        0x10, 0x00, 0x00, 0x00, 0x19, // 0x12
        0x24,                         // 0x17
        0x32,                         // 0x18: C
        0x33, 0x00, 0x02,             // 0x19: D
        0x33, 0x00, 0x02,             // 0x1C
        0x31, 0x00, 0x00, 0x18,       // 0x1F
        0x34, 0x34,                   // 0x23
        0x24,                         // 0x25
    ];
    let needs = [(0x08usize, 3u32), (0x0E, 3), (0x19, 3), (0x18, 0)];
    for first in 0..needs.len() {
        let (mut memo, mut open) = (HashMap::new(), HashSet::new());
        for k in 0..needs.len() {
            let (start, need) = needs[(first + k) % needs.len()];
            assert_eq!(me_stack_bound(&bytes, start, &mut memo, &mut open).unwrap(), need, "{start:#x} from {first}");
        }
        assert!(open.is_empty());
    }
    assert_eq!(word(&me_program(&bytes).unwrap(), 7), 3);
}

/// Tracks that open one another without end are refused, by either count, and never counted as needing nothing.
#[test]
fn me_tracks_that_open_themselves_are_refused() {
    // Itself; and A opens B, B opens A.
    let own: &[u8] = &[0, 0, 0, 1, 0, 0, 0, 8, 0x10, 0x00, 0x00, 0x00, 0x08, 0x24];
    let pair: &[u8] =
        &[0, 0, 0, 1, 0, 0, 0, 8, 0x10, 0x00, 0x00, 0x00, 0x0E, 0x24, 0x10, 0x00, 0x00, 0x00, 0x08, 0x24];
    for bytes in [own, pair] {
        let counted = me_stack_bound(bytes, 8, &mut HashMap::new(), &mut HashSet::new());
        assert!(format!("{:#}", counted.unwrap_err()).contains("opens itself"));
        assert!(me_program(bytes).is_err());
    }
}

/// The names of a cooked archive: items with a name, in order, each once; an item only in the table has none.
#[test]
fn a_cooked_archives_sound_names_are_read_in_order() {
    let names = b"SE_A\0SE_B\0\0\0";
    let mut file = b"NSND".to_vec();
    for v in [ARCHIVE_VERSION, 1, 1, 4, 0, 0, 0, names.len() as u32, 0, 0, 3] {
        file.extend_from_slice(&v.to_le_bytes());
    }
    file.extend_from_slice(&[0; 32]); // a section and a group (not read)
    for (flags, name) in [(3u8, 5u32), (1, u32::MAX), (2, 0), (2, 5)] {
        let mut record = [0u8; ITEM_BYTES];
        record[1] = flags;
        record[40..44].copy_from_slice(&name.to_le_bytes());
        file.extend_from_slice(&record);
    }
    file.extend_from_slice(names);
    assert_eq!(sound_names(&file).unwrap(), ["SE_B", "SE_A"]);
    // The same archive from a mod is refused, naming the form a mod gives (M-168); the game's own is read as above.
    {
        let _from_a_mod = crate::cook::refuse::mod_cook();
        let refused = archive(&file).unwrap_err();
        assert_eq!(crate::cook::refuse::said(&refused).0, "Cook.Cooked");
        // The game's store's archive, read while the mod's file cooks (a sound effect's `replace`), still names its sounds.
        assert_eq!(sound_names(&file).unwrap(), ["SE_B", "SE_A"]);
    }
    assert_eq!(sound_names(&file).unwrap(), ["SE_B", "SE_A"]);
    // A name past the names, or an archive cut short, is an error, not a guess.
    let mut bad = file.clone();
    bad[48 + 32 + 40..48 + 32 + 44].copy_from_slice(&99u32.to_le_bytes());
    assert!(sound_names(&bad).is_err());
    assert!(sound_names(&file[..file.len() - 4]).is_err());
    assert!(sound_names(b"AA_<").is_err());
}

/// Every mix word a send can be given: the panner word, or a bus of the mixer's with two known curves as its fields (the
/// driver's bus << 8 | first << 4 | second, as the game decoded it at every update before), and every other word refused.
/// native/tests/sound_send_tests.cpp proves the game's gains from these records equal the words' for every one of them.
#[test]
fn every_mix_word_is_typed_or_refused() {
    let mut typed = 0;
    for word in 0..=0xFFFFu32 {
        let got = send_record(word);
        if word == 0xFFFF {
            assert_eq!(got.unwrap(), [0, 0, 0, 1]);
            continue;
        }
        let (bus, first, second) = (word >> 8, word >> 4 & 0xF, word & 0xF);
        let known = |c: u32| c <= 3 || (5..=7).contains(&c);
        if bus < 12 && known(first) && known(second) {
            assert_eq!(got.unwrap(), [bus, first, second, 0], "{word:#x}");
            typed += 1;
        } else {
            assert!(got.is_err(), "{word:#x}");
        }
    }
    assert_eq!(typed, 12 * 7 * 7);
}

/// A program's sends and filter coefficients as the game reads them: a send as its record, an IIR set's coefficients
/// as float bits, a FIR set's as floats after the program's bytes; each read from a register refused.
#[test]
fn a_programs_sends_and_filters_are_typed() {
    #[rustfmt::skip]
    let b = [
        0xEA, 0x02, 0x03, 0x52,                         // 0x00: send 2: bus 3, curves 5 and 2
        0xEA, 0x00, 0xFF, 0xFF,                         // 0x04: send 0: the panner
        0xEC, 0x7F, 0xFF, 0x80, 0x00, 0x40, 0x00, 0x00, 0x01, // 0x08: IIR set
        0xED, 0x00, 0x00, 0x1A,                         // 0x11: FIR set at 0x1A
        0xED, 0x00, 0x00, 0x1A,                         // 0x15: the same set again
        0xFF,                                           // 0x19: finish
        0x7F, 0xFF, 0x00, 0x00, 0x10, 0x00, 0xC0, 0x00, // 0x1A: eight coefficients
        0x00, 0x00, 0x00, 0x00, 0x3F, 0xFF, 0xFF, 0xFF,
    ];
    let file = sequence(&b).unwrap();
    let ops = word(&file, 2) as usize;
    assert_eq!(ops, 6);
    // The header's 12 words, one group bound pair, one entry, then each operation's code word and arguments.
    let op = |i: usize| -> Vec<u32> { (0..5).map(|a| word(&file, 12 + 2 + 1 + 6 * i + 1 + a)).collect() };
    assert_eq!(op(0), [2, 3, 5, 2, 0]);
    assert_eq!(op(1), [0, 0, 0, 0, 1]);
    let iir: Vec<f32> = op(2)[..4].iter().map(|v| f32::from_bits(*v)).collect();
    assert_eq!(iir, [32767.0 / 32768.0, -1.0, 0.5, 1.0 / 32768.0]);
    let data_at = 4 * (12 + 2 + 1 + 6 * ops);
    let authored = b.len();
    assert_eq!(word(&file, 3) as usize, authored.div_ceil(4) * 4 + 32);
    assert_eq!(&file[data_at..data_at + authored], &b);
    let set = op(3)[0] as usize;
    assert_eq!(set, authored.div_ceil(4) * 4);
    assert_eq!(op(4)[0] as usize, set);
    let fir: Vec<f32> = (0..8).map(|i| f32::from_le_bytes(file[data_at + set + 4 * i..][..4].try_into().unwrap())).collect();
    assert_eq!(fir, [32767.0 / 32768.0, 0.0, 0.125, -0.5, 0.0, 0.0, 16383.0 / 32768.0, -1.0 / 32768.0]);
    // 0x91, mask 0x40: the send's mix word from register 1.
    assert!(sequence(&[0x91, 0x40, 0xEA, 0x00, 0x01, 0xFF]).is_err());
    // A send to bus 12, and one with curve 4.
    assert!(sequence(&[0xEA, 0x00, 0x0C, 0x10, 0xFF]).is_err());
    assert!(sequence(&[0xEA, 0x00, 0x01, 0x40, 0xFF]).is_err());
}

/// A cooked program's operations (their five arguments) and its data.
fn cooked_ops(file: &[u8]) -> (Vec<[u32; 5]>, &[u8]) {
    let (ops, groups, entries) = (word(file, 2) as usize, word(file, 4) as usize, word(file, 5) as usize);
    let first = 12 + groups + 1 + entries;
    let args = (0..ops).map(|i| std::array::from_fn(|a| word(file, first + 6 * i + 1 + a))).collect();
    (args, &file[4 * (first + 6 * ops)..])
}

/// The value of `width` bytes at `at`, little-endian.
fn host(data: &[u8], at: usize, width: usize) -> u32 {
    data[at..at + width].iter().rev().fold(0, |v, b| v << 8 | u32::from(*b))
}

/// A cooked envelope point (SeqPoint) against its authored 6 bytes as the game read them before: the same mode and time,
/// and the level the game made of the Q15 value (over 32768 where the oscillator reached it), or a loop's point index.
fn same_point(cooked: &[u8], authored: &[u8]) {
    let mode = be(authored, 0, 2).unwrap();
    assert_eq!(host(cooked, 0, 2), mode);
    assert_eq!(host(cooked, 2, 2), be(authored, 2, 2).unwrap());
    let value = be(authored, 4, 2).unwrap() as u16 as i16;
    let level = f32::from_bits(host(cooked, 4, 4));
    if mode as u16 as i16 == 0xd {
        assert_eq!(level, f32::from(value));
    } else {
        assert_eq!(level.to_bits(), (f32::from(value) / 32768.0).to_bits());
    }
}

/// Every value a program's table operations read, in the cooked file against the authored bytes as the game read them
/// before (big-endian): each envelope point, each branch table's targets and each register table's values.
fn same_table_values(authored: &[u8], groups: &[Vec<usize>]) -> [usize; 4] {
    let roots: Vec<usize> = groups.iter().flatten().copied().collect();
    let before = decode_program(authored, &roots).unwrap();
    let file = program_file(authored, groups).unwrap();
    let (ops, data) = cooked_ops(&file);
    assert_eq!(&data[..authored.len()], authored);
    let mut seen = [0; 4];
    for (i, op) in before.ops.iter().enumerate() {
        // A level against the float the game made of the authored operand when the operation ran.
        let level = |k: usize, value: f32| {
            assert_eq!(ops[i][k], value.to_bits(), "{:?} at {:#x}", op.code, op.at);
        };
        match op.code {
            Code::ParamRaw if op.registers & 2 != 0 => assert_eq!(ops[i][1], op.args[1]),
            Code::ParamRaw => level(1, f32::from(op.args[1] as u16 as i16) / 32767.0),
            Code::ParamByte => {
                let a = op.args[1];
                let mut value = (a << 8) as i16;
                if a & 0x80 == 0 {
                    value |= (a << 1) as i16;
                }
                level(1, f32::from(value) / 32767.0);
            }
            Code::EnvScale => level(1, op.args[1] as f32 / 16383.0),
            Code::SimpleAdsr => level(3, f32::from(op.args[3] as u16 as i16) / 32768.0),
            _ => {}
        }
        if matches!(op.code, Code::ParamRaw | Code::ParamByte | Code::EnvScale | Code::SimpleAdsr) {
            seen[3] += 1;
        }
        match op.code {
            Code::EnvSet => {
                let (from, to) = (op.args[1] as usize, ops[i][1] as usize);
                assert_eq!(to % 4, 0);
                for p in 0..envelope_points(authored, op).unwrap() as usize {
                    same_point(&data[to + 8 * p..], &authored[from + 6 * p..]);
                }
                seen[0] += 1;
            }
            Code::JumpTable | Code::CallTable => {
                let (from, to, count) = (op.args[1] as usize, ops[i][1] as usize, ops[i][2] as usize);
                assert_eq!(count, before.tables[&i].len());
                assert_eq!(to % 4, 0);
                for k in 0..count {
                    let target = host(data, to + 4 * k, 4) as usize;
                    assert_eq!(before.ops[target].at, be(authored, from + 3 * k, 3).unwrap() as usize, "{:#x}", op.at);
                }
                seen[1] += 1;
            }
            Code::RegTable => {
                let (kind, from) = (op.args[0], op.args[2] as usize);
                let width = match kind {
                    0xd => 2,
                    0xe => 3,
                    0xf | 0x10 => 4,
                    _ => {
                        assert_eq!(ops[i][2], op.args[2]); // bytes stay where they were authored
                        seen[2] += 1;
                        continue;
                    }
                };
                let (to, count) = (ops[i][2] as usize, ops[i][4] as usize);
                for k in 0..count {
                    assert_eq!(host(data, to + 4 * k, 4), be(authored, from + width * k, width).unwrap(), "{:#x}", op.at);
                }
                seen[2] += 1;
            }
            _ => {}
        }
    }
    seen
}

#[test]
fn a_programs_tables_are_cooked_in_host_order() {
    // The call table returns to the finish; its table and the others stand after it.
    #[rustfmt::skip]
    let b = [
        0xE8, 0x00, 0x00, 0x00, 0x24,
        0xDC, 0x0D, 0x01, 0x00, 0x00, 0x30, 0x00,
        0xDC, 0x0E, 0x01, 0x00, 0x00, 0x30, 0x00,
        0xDC, 0x0C, 0x01, 0x00, 0x00, 0x30, 0x00,
        0xCA, 0x00, 0x00, 0x00, 0x20,                         // 0x1A: call table at 0x20
        0xFF,                                                 // 0x1F: finish
        0x00, 0x00, 0x1F, 0xFF,                               // 0x20: one entry (the finish), then a value that is none
        0x00, 0x00, 0x00, 0x10, 0x7F, 0xFF,                   // 0x24
        0x00, 0x0F, 0x01, 0x02, 0x03, 0x04,
        0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC,                   // 0x30
    ];
    assert_eq!(same_table_values(&b, &[vec![0]]), [1, 1, 3, 0]);
    let file = program_file(&b, &[vec![0]]).unwrap();
    let (ops, data) = cooked_ops(&file);
    assert_eq!(ops[1][4], 3); // three 16-bit values to the data's end
    assert_eq!(ops[2][4], 2); // two 24-bit values
    assert_eq!(host(data, ops[1][2] as usize + 8, 4), 0x9ABC);
    assert_eq!(host(data, ops[2][2] as usize + 4, 4), 0x789ABC);
    // A table address or kind read from a register, and a table with no entry, are refused.
    assert!(program_file(&[0x93, 0x20, 0xDC, 0x0D, 0x01, 0x05, 0x00, 0xFF], &[vec![0]]).is_err());
    assert!(program_file(&[0xDC, 0x0D, 0x01, 0x00, 0x00, 0x07, 0x00, 0xFF, 0x12], &[vec![0]]).is_err());
}

#[test]
fn a_port_past_a_tracks_is_refused() {
    // Read port 15, write port 15 from register 0, check import 15, parent write and read: the last port a track has.
    assert!(sequence(&[0xD0, 0x0F, 0x00, 0xD1, 0x0F, 0x00, 0xD2, 0x0F, 0xD4, 0x0F, 0x00, 0xD6, 0x0F, 0x00, 0xFF]).is_ok());
    for op in [
        &[0xD0, 0x10, 0x00][..],
        &[0xD1, 0x10, 0x00],
        &[0xD2, 0x10],
        &[0xD3, 0xFF],
        &[0xD4, 0x10, 0x00],
        &[0xD6, 0x10, 0x00],
    ] {
        assert!(sequence(&[op, &[0xFF][..]].concat()).is_err(), "{op:02x?}");
    }
    // A port read from a register (0x90 prefix, the first operand marked).
    assert!(sequence(&[0x91, 0x80, 0xD1, 0x02, 0x00, 0xFF]).is_err());
    // The child forms carry child << 4 | port.
    assert!(sequence(&[0xD5, 0xFF, 0x00, 0xD7, 0xFF, 0x00, 0xFF]).is_ok());
}

#[test]
fn an_interrupt_turned_on_is_refused() {
    assert!(sequence(&[0xF4, 0x00, 0x01, 0xFF]).is_err());
    assert!(sequence(&[0xF8, 0x00, 0x00, 0x10, 0xFF]).is_err());
    assert!(sequence(&[0xF5, 0x00, 0x01, 0xF6, 0xF7, 0xFF]).is_ok());
}

/// Every operand wider than a byte of every operation of a Me program reached from its entries, as the game reads it from
/// the cooked file (little-endian) against the authored bytes as it read them before (big-endian); how many there were.
fn same_me_values(bytes: &[u8]) -> usize {
    let file = me_program(bytes).unwrap();
    let (entries, levels) = (word(&file, 2) as usize, word(&file, 4) as usize);
    let level_at = 20 + 12 * entries;
    let data = &file[level_at + 4 * levels..];
    assert_eq!(data.len(), bytes.len());
    let mut work: Vec<usize> = (0..entries).map(|i| word(&file, 5 + 3 * i) as usize).collect();
    let mut seen = HashSet::new();
    let mut checked = 0;
    let mut wide_bytes = HashSet::new();
    while let Some(at) = work.pop() {
        if !seen.insert(at) {
            continue;
        }
        let op = me_op(bytes, at).unwrap();
        assert_eq!(data[at], bytes[at]);
        // A level operand names its float: the one the game made of the authored 16 bits when the operation ran.
        let level = match op.code {
            0x5A | 0x5D => Some((1, f32::from(be(bytes, at + 1, 2).unwrap() as u16) / 32767.0)),
            0x5B => Some((1, f32::from(be(bytes, at + 1, 2).unwrap() as u16 as i16) / 32767.0)),
            0x04 => Some((7, f32::from(be(bytes, at + 7, 2).unwrap() as u16 as i16) / 32768.0)),
            _ => None,
        };
        for &(offset, width) in me_wide(op.code) {
            match level {
                Some((o, value)) if o == offset => {
                    let index = host(data, at + offset, 2) as usize;
                    assert!(index < levels, "{:#x} at {at:#x}", op.code);
                    assert_eq!(host(&file, level_at + 4 * index, 4), value.to_bits(), "{:#x} at {at:#x}", op.code);
                }
                _ => assert_eq!(host(data, at + offset, width), be(bytes, at + offset, width).unwrap(), "{:#x} at {at:#x}", op.code),
            }
            wide_bytes.extend(at + offset..at + offset + width);
            checked += 1;
        }
        if op.goes_on {
            work.push(op.end);
        }
        work.extend(&op.targets);
        work.extend(op.open.map(|o| o.1));
    }
    // Every other byte is as authored.
    for i in 0..bytes.len() {
        if !wide_bytes.contains(&i) {
            assert_eq!(data[i], bytes[i], "{i:#x}");
        }
    }
    checked
}

#[test]
fn a_me_programs_operands_are_in_host_order() {
    #[rustfmt::skip]
    let bytes = [
        0, 0, 0, 1, 0, 0, 0, 8,                                           // one entry, at 8
        0x02, 0x01, 0x02,                                                 // 0x08: bank and program
        0x03, 0x11, 0x22,                                                 // 0x0B: release
        0x04, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, // 0x0E: ADSR
        0x28, 0x01, 0x01, 0x80,                                           // 0x19: wait
        0x33, 0x00, 0x02,                                                 // 0x1D: loop
        0x34,                                                             // 0x20: loop end
        0x5A, 0x12, 0x34, 0x5B, 0x80, 0x01, 0x5D, 0x00, 0x7F,             // 0x21
        0x81, 0x00, 0x00, 0x39,                                           // 0x2A: note list at 0x39
        0x35, 0x00, 0x00, 0x38,                                           // 0x2E: jump if clear to the end
        0x10, 0x00, 0x00, 0x00, 0x38,                                     // 0x32: open a track at the end
        0x24, 0x24,                                                       // 0x37, 0x38
        0x01, 0x00, 0x3C,                                                 // 0x39: one note
    ];
    assert_eq!(same_me_values(&bytes), 5 + 3 + 2 + 1 + 1 + 1 + 1 + 1);
    // The ADSR's sustain level, the volume, the pitch bend and the effect send: four levels, each once.
    let file = me_program(&bytes).unwrap();
    assert_eq!(word(&file, 4), 4);
    let twice = [&bytes[..0x21], &[0x5A, 0x12, 0x34, 0x5A, 0x12, 0x34, 0x5D, 0x00, 0x7F], &bytes[0x2A..]].concat();
    assert_eq!(word(&me_program(&twice).unwrap(), 4), 3);
}

#[test]
fn a_programs_levels_are_floats() {
    #[rustfmt::skip]
    let b = [
        0xB9, 0x05, 0x12, 0x34,                                     // 0x00: parameter 5 to 0x1234
        0x91, 0x40, 0xB9, 0x05, 0x02,                               // 0x04: parameter 5 from register 2
        0xB8, 0x06, 0x80,                                           // 0x09: a byte level, top bit set
        0xB8, 0x06, 0x7F,                                           // 0x0C: a byte level, its bits again below
        0xE7, 0x00, 0x40, 0x00,                                     // 0x0F: envelope 0 scaled by 0x4000
        0xE9, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x80, 0x00, 0x00, 0x05, // 0x13: ADSR, sustain level -32768
        0xFF,
    ];
    assert_eq!(same_table_values(&b, &[vec![0]]), [0, 0, 0, 6]);
    let file = program_file(&b, &[vec![0]]).unwrap();
    let (ops, _) = cooked_ops(&file);
    assert_eq!(f32::from_bits(ops[0][1]), 4660.0 / 32767.0);
    assert_eq!(ops[1][1], 2); // the register's number: its value is scaled when read
    assert_eq!(f32::from_bits(ops[2][1]), -32768.0 / 32767.0);
    assert_eq!(f32::from_bits(ops[3][1]), 32766.0 / 32767.0);
    assert_eq!(f32::from_bits(ops[4][1]), 16384.0 / 16383.0);
    assert_eq!(f32::from_bits(ops[5][3]), -1.0);
    // A byte level, an envelope's scale and an ADSR's sustain level read from a register are refused.
    assert!(sequence(&[0x91, 0x40, 0xB8, 0x06, 0x02, 0xFF]).is_err());
    assert!(sequence(&[0x91, 0x40, 0xE7, 0x00, 0x02, 0xFF]).is_err());
    assert!(sequence(&[0x94, 0x10, 0xE9, 0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x05, 0x00, 0x05, 0xFF]).is_err());
}

#[test]
fn a_banks_envelopes_are_points_with_float_levels() {
    let mut b = Vec::new();
    b.extend_from_slice(b"IBNK");
    b.extend_from_slice(&[0; 4]); // the size, below
    b.extend_from_slice(&7u32.to_be_bytes());
    b.extend_from_slice(&1u32.to_be_bytes());
    b.resize(0x20, 0);
    let chunk = |b: &mut Vec<u8>, kind: &[u8; 4], data: &[u8]| {
        b.extend_from_slice(kind);
        b.extend_from_slice(&(data.len() as u32).to_be_bytes());
        b.extend_from_slice(data);
        b.resize(b.len().div_ceil(4) * 4, 0);
    };
    #[rustfmt::skip]
    let points = [
        0x00, 0x00, 0x00, 0x10, 0x7F, 0xFF, // 0x00: to 0x7FFF
        0x00, 0x01, 0x00, 0x20, 0x40, 0x00, // 0x06: to 0x4000
        0x00, 0x0D, 0x00, 0x00, 0x00, 0x01, // 0x0C: back to point 1
        0x00, 0x00, 0x00, 0x05, 0xF0, 0x00, // 0x12: to -0x1000
        0x00, 0x0F, 0x00, 0x00, 0x00, 0x00, // 0x18: the end
    ];
    chunk(&mut b, b"ENVT", &points);
    let mut oscs = 2u32.to_be_bytes().to_vec();
    for (table, release) in [(0u32, 0x12u32), (0x12, 0x12)] {
        let mut record = [0u8; 0x1C];
        record[0xC..0x10].copy_from_slice(&table.to_be_bytes());
        record[0x10..0x14].copy_from_slice(&release.to_be_bytes());
        oscs.extend_from_slice(&record);
    }
    chunk(&mut b, b"OSCT", &oscs);
    chunk(&mut b, b"LIST", &[0; 4]);
    let size = b.len() as u32;
    b[4..8].copy_from_slice(&size.to_be_bytes());
    let file = bank_file(&b, 0, 3).unwrap();
    // Two oscillators of 24 bytes after the header, then five points of 8 bytes: each envelope once.
    assert_eq!(word(&file, 10), 40);
    let osc = |i: usize, k: usize| word(&file, 12 + 6 * i + k);
    assert_eq!([osc(0, 2), osc(0, 3), osc(1, 2), osc(1, 3)], [0, 24, 24, 24]);
    let cooked = &file[96..];
    for (p, from) in [0, 6, 12, 18, 24].into_iter().enumerate() {
        same_point(&cooked[8 * p..], &points[from..]);
    }
    assert_eq!(f32::from_bits(host(cooked, 4, 4)), 32767.0 / 32768.0);
    assert_eq!(f32::from_bits(host(cooked, 20, 4)), 1.0); // the loop's point index
    // An envelope with no end in the bank's points is refused.
    let mut open = b.clone();
    open[0x20 + 8 + 0x19] = 0x01;
    assert!(bank_file(&open, 0, 3).is_err());
}

/// What the game's look ahead from a note to its note off did: nothing it keeps, or the track moved (to the operation at
/// a byte offset) after reading its 1000 operations without finding it.
#[derive(Debug, PartialEq)]
enum Ahead {
    Stays,
    Moves(usize),
}

/// The console's look ahead over the authored bytes (RhythmSeqParser::nextNoteOff before G6.1), the registers read as 0
/// and the track's own stack empty.
fn ahead_over_bytes(b: &[u8], from: usize, slot: u32, room: usize) -> Ahead {
    let shape = |code: u8| -> (usize, u16) {
        match code {
            0xB1 => (3, 0),
            0xB2 | 0xB4 | 0xC2 | 0xC6 | 0xD2 | 0xD3 | 0xE2 | 0xE3 | 0xEB | 0xF1 => (1, 0),
            0xB3 => (4, 0x40),
            0xB8 | 0xD0 | 0xD6 | 0xD7 | 0xDB => (2, 0),
            0xB9 | 0xD8 | 0xE7 | 0xEA | 0xF8 => (2, 4),
            0xBA => (3, 0x10),
            0xBB => (3, 0x14),
            0xC1 | 0xC4 | 0xC8 | 0xE8 => (2, 8),
            0xC3 | 0xC7 | 0xED | 0xF3 => (1, 2),
            0xC9 | 0xCA => (2, 0xb),
            0xCB | 0xE0 | 0xE1 | 0xF4 | 0xF5 | 0xF9 => (1, 1),
            0xD1 | 0xD4 | 0xD5 => (2, 0xc),
            0xD9 => (3, 0x30),
            0xDA => (3, 0x10),
            0xDC => (4, 0xe0),
            0xE9 => (5, 0x155),
            0xEC => (4, 0x55),
            _ => (0, 0),
        }
    };
    let mut p = from;
    let mut calls = Vec::new();
    let mut failed = false;
    let read = |p: &mut usize, failed: &mut bool| -> u32 {
        match b.get(*p) {
            Some(v) => {
                *p += 1;
                u32::from(*v)
            }
            None => {
                *failed = true;
                0
            }
        }
    };
    for _ in 0..1000 {
        let data = read(&mut p, &mut failed);
        if data & 0x80 == 0 {
            let flags = read(&mut p, &mut failed);
            read(&mut p, &mut failed);
            if failed || flags & 7 == slot {
                return Ahead::Stays;
            }
            continue;
        }
        let (mut code, mut widths) = (data as u8, 0u16);
        match data & 0xf0 {
            0x80 => {
                if data & 7 == slot {
                    return Ahead::Stays;
                }
                if failed {
                    return Ahead::Stays;
                }
                continue;
            }
            0x90 => {
                let mut mask = read(&mut p, &mut failed) as u8;
                let mut bits = 3u16;
                for _ in 0..(data & 7) + 1 {
                    if mask & 0x80 != 0 {
                        widths |= bits;
                    }
                    mask <<= 1;
                    bits = bits.wrapping_shl(2);
                }
                code = read(&mut p, &mut failed) as u8;
            }
            _ => {}
        }
        let (count, own) = if code == 0xB0 {
            read(&mut p, &mut failed);
            (0, 0)
        } else {
            shape(code)
        };
        let mut kinds = own | widths;
        let mut args = [0u32; 8];
        for a in args.iter_mut().take(count) {
            let width = match kinds & 3 {
                0 => 1,
                1 => 2,
                2 => 3,
                _ => {
                    read(&mut p, &mut failed);
                    0
                }
            };
            for _ in 0..width {
                *a = *a << 8 | read(&mut p, &mut failed);
            }
            kinds >>= 2;
        }
        if !failed && code != 0xB0 {
            match code {
                0xC5 => match calls.pop() {
                    Some(c) => p = c,
                    None => failed = true,
                },
                0xC3 => {
                    if calls.len() < room {
                        calls.push(p);
                        p = args[0] as usize;
                    }
                }
                0xC7 => p = args[0] as usize,
                0xF0 => {
                    let mut v = read(&mut p, &mut failed);
                    let mut i = 0;
                    while v & 0x80 != 0 && i <= 2 {
                        v = read(&mut p, &mut failed);
                        i += 1;
                    }
                }
                0xFD => {
                    let mut values = 0;
                    let mut i = 0;
                    while i < 0x80 {
                        let c = read(&mut p, &mut failed);
                        if c == 0 || failed {
                            break;
                        }
                        if c == u32::from(b'\\') {
                            if read(&mut p, &mut failed) == 0 {
                                break;
                            }
                        } else if c == u32::from(b'%') {
                            i += 1;
                            if read(&mut p, &mut failed) == 0 {
                                break;
                            }
                            values += 1;
                        }
                        i += 1;
                    }
                    for _ in 0..values {
                        read(&mut p, &mut failed);
                    }
                }
                _ => {}
            }
        }
        if failed {
            return Ahead::Stays;
        }
    }
    Ahead::Moves(p)
}

/// The game's look ahead over the cooked operations (RhythmSeqParser::nextNoteOff), the same registers and stack.
fn ahead_over_ops(program: &Program, from: usize, slot: u32, room: usize) -> Ahead {
    let mut pc = from;
    let mut calls = Vec::new();
    for _ in 0..1000 {
        let Some(op) = program.ops.get(pc) else { return Ahead::Stays };
        pc += 1;
        let register_form = op.registers & REGISTER_FORM != 0;
        match op.code {
            Code::NoteOn | Code::NoteOff if !register_form && op.args[0] == slot => return Ahead::Stays,
            Code::NoteGate if op.args[0] & 7 == slot => return Ahead::Stays,
            Code::Call => {
                if calls.len() < room {
                    calls.push(pc);
                    pc = op.args[0] as usize;
                }
            }
            Code::Return => match calls.pop() {
                Some(c) => pc = c,
                None => return Ahead::Stays,
            },
            Code::Jump => pc = op.args[0] as usize,
            Code::JumpTable | Code::Finish => return Ahead::Stays,
            _ => {}
        }
    }
    program.ops.get(pc).map_or(Ahead::Stays, |op| Ahead::Moves(op.at))
}

/// The look ahead from every note of a program, the old way against the new; how many notes, and how many moved a track.
fn same_look_aheads(authored: &[u8], groups: &[Vec<usize>]) -> (usize, usize) {
    let roots: Vec<usize> = groups.iter().flatten().copied().collect();
    let program = decode_program(authored, &roots).unwrap();
    let room = word(&program_file(authored, groups).unwrap(), 8) as usize;
    let (mut notes, mut moved) = (0, 0);
    for (i, op) in program.ops.iter().enumerate() {
        if op.code != Code::NoteOn || op.registers != 0 {
            continue;
        }
        let old = ahead_over_bytes(authored, op.end, op.args[0], room);
        let new = ahead_over_ops(&program, i + 1, op.args[0], room);
        assert_eq!(new, old, "the note at {:#x}", op.at);
        notes += 1;
        moved += usize::from(matches!(old, Ahead::Moves(_)));
    }
    (notes, moved)
}

/// A note with no note off in a loop moves the track after 1000 operations, over the bytes and over the operations
/// alike; one with its note off stays.
#[test]
fn the_look_ahead_decides_the_same_over_the_operations() {
    #[rustfmt::skip]
    let b = [
        0x3C, 0x01, 0x64,             // 0x00: note on, slot 1
        0x3C, 0x02, 0x64,             // 0x03: note on, slot 2, never let go
        0xC3, 0x00, 0x00, 0x0F,       // 0x06: call 0x0F
        0x81,                         // 0x0A: note off, slot 1
        0xC7, 0x00, 0x00, 0x06,       // 0x0B: jump 0x06
        0xF0, 0x10,                   // 0x0F: wait
        0xC5,                         // 0x11: return
    ];
    assert_eq!(same_look_aheads(&b, &[vec![0]]), (2, 1));
}

/// Every value the game's own sound programs read, and every rhythm look ahead's decision, the same from the cooked
/// files as from the authored bytes. NEBULA_DISC_FILES as the_disc_cooks.
/// cargo test -p nebula-import --lib the_discs_sound_values -- --ignored --nocapture
#[test]
#[ignore]
fn the_discs_sound_values_are_the_authored_ones() {
    use super::super::archive;
    let read = |path: &str| {
        let bytes = std::fs::read(path).unwrap_or_else(|e| panic!("{path}: {e}"));
        if archive::is_compressed(&bytes) { archive::expand(&bytes).unwrap() } else { bytes }
    };
    let files = std::env::var("NEBULA_DISC_FILES").expect("NEBULA_DISC_FILES");
    let mut tables = [0usize; 4];
    let (mut notes, mut moved, mut programs) = (0, 0, 0);
    let mut check = |authored: &[u8], groups: &[Vec<usize>]| {
        for (t, n) in tables.iter_mut().zip(same_table_values(authored, groups)) {
            *t += n;
        }
        let (n, m) = same_look_aheads(authored, groups);
        notes += n;
        moved += m;
        programs += 1;
    };
    for member in archive::members(&read(&format!("{files}/AudioRes/Seqs/JaiSeq.arc"))).unwrap() {
        check(&member.bytes, &[vec![0]]);
    }
    let audio = read(&format!("{files}/AudioRes/SMR.szs"));
    let command = audio.windows(4).position(|w| w == b"bsc ").expect("no effect collection");
    let (base, end) = (be32(&audio, command + 4).unwrap() as usize, be32(&audio, command + 8).unwrap() as usize);
    let collection = &audio[base..end];
    let groups: Vec<Vec<usize>> = (0..be16(collection, 2).unwrap() as usize)
        .map(|g| {
            let table = be32(collection, 8 + 4 * g).unwrap() as usize;
            (0..be32(collection, table).unwrap() as usize).map(|w| be32(collection, table + 4 + 4 * w).unwrap() as usize).collect()
        })
        .collect();
    check(collection, &groups);
    let mut me = 0;
    for member in archive::members(&read(&format!("{files}/AudioRes/Info/JaiMe.arc"))).unwrap() {
        if member.path.to_ascii_lowercase().ends_with(".bme") {
            me += same_me_values(&member.bytes);
        }
    }
    println!(
        "{programs} programs: {} envelope, {} branch table, {} register table and {} level operations; {notes} notes looked ahead from, {moved} moving the track; {me} Me operands",
        tables[0], tables[1], tables[2], tables[3]
    );
    assert!(programs > 100 && notes > 1000 && me > 100 && tables[3] > 1000);
}

/// Each disc format code's playable flag and category: the game's old rule (the low three bits; below 4 plays; 3 music).
#[test]
fn a_waves_format_code_gives_its_flag_and_category() {
    for format in 0..=255u8 {
        let kind = format & 7;
        assert_eq!(wave_kind(format), (kind < 4, if kind == 3 { 0 } else { 2 }), "{format}");
    }
}

/// Every switch word as the named records give it, against the game's old shifts (SoundAudibleParam, AudSoundInfo,
/// StdSoundInfo::applyStream).
#[test]
fn every_switch_word_is_named() {
    for sw in 0..=0xFFFFu16 {
        let s = sound_switches(sw);
        let bit = |b: u16| sw >> b & 1 != 0;
        assert_eq!(s[0] & SWITCH_RHYTHM != 0, bit(0));
        assert_eq!(s[0] & SWITCH_FANFARE != 0, bit(8));
        assert_eq!(s[0] & SWITCH_FX_MIX != 0, bit(9));
        assert_eq!(s[0] & SWITCH_LOW_PASS != 0, bit(10));
        assert_eq!(u16::from(s[1]), (sw >> 3) & 3);
        let gap = match sw & 0x60 {
            0x20 => 1,
            0x40 => 5,
            0x60 => 10,
            _ => 0,
        };
        assert_eq!(s[2], gap);
        let a = audible_switches(sw);
        assert_eq!(a[0] & AUDIBLE_VOLUME != 0, bit(10));
        assert_eq!(a[0] & AUDIBLE_FX_MIX != 0, bit(9));
        assert_eq!(a[0] & AUDIBLE_PAN != 0, bit(7));
        assert_eq!(a[0] & AUDIBLE_DOLBY != 0, bit(6));
        assert_eq!(a[0] & AUDIBLE_DISTANCE_PRIORITY != 0, bit(11));
        assert_eq!(a[0] & AUDIBLE_FAR_DROPS != 0, bit(8));
        let doppler = f32::from_le_bytes(a[4..8].try_into().unwrap());
        assert_eq!(doppler.to_bits(), (u32::from((sw >> 12) & 0xF) as f32 * (1.0f32 / 15.0f32)).to_bits());
        let far = f32::from_le_bytes(a[8..12].try_into().unwrap());
        let dist_bit = 1u32 << ((sw >> 4) & 3);
        assert_eq!(far, if dist_bit == 8 { 0.5 } else { dist_bit as f32 });
        let mut bits = sw;
        for place in channel_places(sw) {
            assert_eq!(u16::from(place), bits & 3);
            bits >>= 2;
        }
    }
    // A sound with no table entry has every audible switch on (0xffff): StdSoundInfo's record for it.
    let all = audible_switches(0xFFFF);
    assert_eq!(all[0], 63);
    assert_eq!(f32::from_le_bytes(all[4..8].try_into().unwrap()), 15.0 * (1.0f32 / 15.0f32));
    assert_eq!(f32::from_le_bytes(all[8..12].try_into().unwrap()), 0.5);
}

/// A sequence's file and chord table are u32 in the item record (P-192), the disc's 0xffff (none) read as all ones.
#[test]
fn an_items_file_and_chord_numbers_are_whole() {
    assert_eq!(ITEM_BYTES, 44);
    assert_eq!(resource(0), 0);
    assert_eq!(resource(0xFFFE), 0xFFFE);
    assert_eq!(resource(0xFFFF), u32::MAX);
}
