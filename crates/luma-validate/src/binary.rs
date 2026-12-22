//! Reads a mod's library without loading it (luma.md 6): its format and machine, its exports, what it imports
//! from where, and the words of its data with the loader's fixups applied, so `luma_mod` and the import list it
//! points at can be read as the game's loader will see them. PE (Windows), ELF (Linux, Android), Mach-O (macOS, iOS).
//! Every read is bounds-checked; a malformed file gives a phrase, never a panic.

use crate::budget;
use std::collections::{HashMap, HashSet};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Format {
    Pe,
    Elf,
    MachO,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Machine {
    X64,
    Arm64,
    Other(u32),
}

/// One thing the library takes from outside it.
#[derive(Clone, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct Import {
    /// The library it names (a DLL, a DT_NEEDED, a Mach-O dylib); empty when the format does not say (an ELF
    /// symbol is found in any library loaded).
    pub library: String,
    /// The symbol; `#<n>` for a Windows import by ordinal.
    pub symbol: String,
}

pub struct Library<'d> {
    pub format: Format,
    pub machine: Machine,
    /// A shared library (DLL, ET_DYN, MH_DYLIB), not a program or object.
    pub shared: bool,
    pub exports: HashMap<String, u64>,
    pub imports: Vec<Import>,
    /// `imports`, to find one given twice.
    imported: HashSet<Import>,
    /// Every library it names (with or without symbols).
    pub needed: Vec<String>,
    /// What the system's loader would run in it when it loads, before LumaCore's `begin`
    /// (docs/modding/reference/lumascript/compiled-form.md): a PE entry point or TLS callbacks, ELF DT_INIT, DT_INIT_ARRAY or
    /// DT_PREINIT_ARRAY, a Mach-O init section or LC_ROUTINES_64. Each named as the format names it.
    pub runs_at_load: Vec<String>,
    /// What the system would run when it closes the library, after LumaCore has freed the mod's memory:
    /// ELF DT_FINI or DT_FINI_ARRAY, a Mach-O term section. A PE's entry point and TLS callbacks run at
    /// both and are in `runs_at_load`.
    pub runs_at_close: Vec<String>,
    /// Mach-O: the system it is built for, as LC_BUILD_VERSION's platform numbers it (1 macOS, 2 iOS, 7 the iOS
    /// simulator...; LC_VERSION_MIN_MACOSX gives 1, LC_VERSION_MIN_IPHONEOS 2, LC_VERSION_MIN_TVOS 3,
    /// LC_VERSION_MIN_WATCHOS 4); None when it says none.
    pub apple_platform: Option<u32>,
    /// Mach-O: LC_ENCRYPTION_INFO or LC_ENCRYPTION_INFO_64 with a non-zero cryptid (the store's encryption).
    pub encrypted: bool,
    data: &'d [u8],
    /// Address ranges to file offsets: (address, size in file, file offset).
    maps: Vec<(u64, u64, u64)>,
    /// Pointer values the loader writes at an address (relocations), when they differ from what is in the file.
    fixups: HashMap<u64, u64>,
    /// How a Mach-O chained-fixup pointer is decoded (None: the word is the address).
    chained: Option<u16>,
    /// The address the library is linked at (PE ImageBase, Mach-O __TEXT vmaddr); ELF is linked at 0.
    base: u64,
    is_64: bool,
}

// Every offset, size and count read from the file goes through these: a sum or product past usize, or a range past
// the file's end, is None, which the reader gives as the library not reading (its format's phrase, L502).

/// `base + off`.
fn ad(base: usize, off: usize) -> Option<usize> {
    base.checked_add(off)
}
/// The `i`th record of `step` bytes from `base`.
fn nth(base: usize, i: usize, step: usize) -> Option<usize> {
    base.checked_add(i.checked_mul(step)?)
}
/// A value of the file as a place or a count in memory.
fn us(v: u64) -> Option<usize> {
    usize::try_from(v).ok()
}
/// `len` bytes at `at + off`.
fn bytes_at(d: &[u8], at: usize, off: usize, len: usize) -> Option<&[u8]> {
    let start = ad(at, off)?;
    d.get(start..ad(start, len)?)
}
fn u8_at(d: &[u8], at: usize, off: usize) -> Option<u8> {
    d.get(ad(at, off)?).copied()
}
fn u16_at(d: &[u8], at: usize, off: usize) -> Option<u16> {
    Some(u16::from_le_bytes(bytes_at(d, at, off, 2)?.try_into().ok()?))
}
fn u32_at(d: &[u8], at: usize, off: usize) -> Option<u32> {
    Some(u32::from_le_bytes(bytes_at(d, at, off, 4)?.try_into().ok()?))
}
fn u64_at(d: &[u8], at: usize, off: usize) -> Option<u64> {
    Some(u64::from_le_bytes(bytes_at(d, at, off, 8)?.try_into().ok()?))
}
/// A 32-bit field as a place or count.
fn u32z(d: &[u8], at: usize, off: usize) -> Option<usize> {
    us(u64::from(u32_at(d, at, off)?))
}
/// A 16-bit field as a place or count.
fn u16z(d: &[u8], at: usize, off: usize) -> Option<usize> {
    us(u64::from(u16_at(d, at, off)?))
}
/// A 64-bit field as a place or count.
fn u64z(d: &[u8], at: usize, off: usize) -> Option<usize> {
    us(u64_at(d, at, off)?)
}
fn cstr(d: &[u8], at: usize, max: usize) -> Option<String> {
    let rest = d.get(at..)?;
    let end = rest.iter().take(max).position(|&b| b == 0)?;
    String::from_utf8(rest[..end].to_vec()).ok()
}

/// One name taken from the file, of budget::LIBRARY_NAMES.
fn charge(name: &str) -> Option<()> {
    budget::items(1).ok()?;
    budget::bytes(name.len() as u64 + 48).ok()
}

/// What `why` (of `read` or `mod_info`) ran out of, when it is that the library asks for more than one may.
pub fn too_much(why: &str) -> Option<budget::Over> {
    let limits = budget::LIBRARY_NAMES;
    [(budget::Resource::Bytes, limits.bytes), (budget::Resource::Items, limits.items), (budget::Resource::Steps, limits.steps)]
        .into_iter()
        .find(|(resource, _)| resource.phrase() == why)
        .map(|(resource, limit)| budget::Over { resource, limit })
}

/// Reads a library, or says why it cannot (a phrase; `too_much` for one that asks for more than one may).
pub fn read(data: &[u8]) -> Result<Library<'_>, &'static str> {
    let _names = budget::scope(budget::LIBRARY_NAMES);
    let read = read_format(data);
    budget::over().map_or(read, |o| Err(o.resource.phrase()))
}

fn read_format(data: &[u8]) -> Result<Library<'_>, &'static str> {
    if data.starts_with(b"MZ") {
        read_pe(data).ok_or("Lib.BadPe")
    } else if data.starts_with(b"\x7fELF") {
        read_elf(data).ok_or("Lib.BadElf")
    } else if data.starts_with(&[0xcf, 0xfa, 0xed, 0xfe]) {
        read_macho(data).ok_or("Lib.BadMachO")
    } else if data.starts_with(&[0xca, 0xfe, 0xba, 0xbe]) || data.starts_with(&[0xbe, 0xba, 0xfe, 0xca]) {
        Err("Lib.Universal")
    } else if data.starts_with(&[0xce, 0xfa, 0xed, 0xfe]) {
        Err("Lib.ThirtyTwoBit")
    } else {
        Err("Lib.NotALibrary")
    }
}

impl Library<'_> {
    fn import(&mut self, library: String, symbol: String) -> Option<()> {
        budget::bytes(library.len() as u64).ok()?;
        charge(&symbol)?;
        let import = Import { library, symbol };
        if !self.imported.contains(&import) {
            self.imported.insert(import.clone());
            self.imports.push(import);
        }
        Some(())
    }

    fn export(&mut self, name: String, address: u64) -> Option<()> {
        charge(&name)?;
        self.exports.insert(name, address);
        Some(())
    }

    fn need(&mut self, library: String) -> Option<()> {
        charge(&library)?;
        self.needed.push(library);
        Some(())
    }

    fn offset_of(&self, address: u64, len: u64) -> Option<usize> {
        self.maps
            .iter()
            .find(|&&(start, size, _)| address >= start && address.checked_add(len).is_some_and(|end| end <= start.saturating_add(size)))
            .and_then(|&(start, _, off)| us(off.checked_add(address - start)?))
    }
    pub fn u32_at_address(&self, address: u64) -> Option<u32> {
        u32_at(self.data, self.offset_of(address, 4)?, 0)
    }
    /// A pointer stored at `address`, as the loader leaves it, as an address of this library (base subtracted).
    pub fn pointer_at(&self, address: u64) -> Option<u64> {
        if !self.is_64 {
            return None;
        }
        if let Some(&v) = self.fixups.get(&address) {
            return Some(v);
        }
        let raw = u64_at(self.data, self.offset_of(address, 8)?, 0)?;
        if raw == 0 {
            return Some(0); // a null pointer has no fixup and is not moved by the base
        }
        match self.chained {
            // DYLD_CHAINED_PTR_64 (2) and _64_OFFSET (6): a rebase keeps its target in the low 36 bits and its top
            // byte in bits 36..44; bit 63 set is a bind (an import), never a pointer into the library.
            Some(format @ (2 | 6)) => {
                if raw >> 63 != 0 {
                    return None;
                }
                let target = (raw & 0xf_ffff_ffff) | ((raw >> 36) & 0xff) << 56;
                Some(if format == 6 { target } else { target.wrapping_sub(self.base) })
            }
            Some(_) => None,
            None => Some(raw.wrapping_sub(self.base)),
        }
    }
    /// A NUL-terminated UTF-8 string at `address`, at most `max` bytes.
    pub fn string_at(&self, address: u64, max: usize) -> Option<String> {
        let off = self.offset_of(address, 1)?;
        cstr(self.data, off, max)
    }
}

fn read_pe(d: &[u8]) -> Option<Library<'_>> {
    let pe = u32z(d, 0x3c, 0)?;
    if bytes_at(d, pe, 0, 4)? != b"PE\0\0" {
        return None;
    }
    let coff = ad(pe, 4)?;
    let machine = match u16_at(d, coff, 0)? {
        0x8664 => Machine::X64,
        0xaa64 => Machine::Arm64,
        m => Machine::Other(m as u32),
    };
    let sections = u16z(d, coff, 2)?;
    let opt_size = u16z(d, coff, 16)?;
    let characteristics = u16_at(d, coff, 18)?;
    let opt = ad(coff, 20)?;
    let is_64 = u16_at(d, opt, 0)? == 0x20b;
    let (base, dirs) = if is_64 { (u64_at(d, opt, 24)?, ad(opt, 112)?) } else { (u64::from(u32_at(d, opt, 28)?), ad(opt, 96)?) };
    let dir_count = u32z(d, opt, if is_64 { 108 } else { 92 })?;
    let dir = |i: usize| -> Option<(u32, u32)> {
        if i >= dir_count {
            return Some((0, 0));
        }
        let at = nth(dirs, i, 8)?;
        Some((u32_at(d, at, 0)?, u32_at(d, at, 4)?))
    };
    let table = ad(opt, opt_size)?;
    let mut maps = Vec::new();
    // The executable sections' address ranges: where the unwind tables may say code is.
    let mut code = Vec::new();
    // Where the section before ends.
    let mut mapped = 0u64;
    for s in 0..sections {
        let h = nth(table, s, 40)?;
        let vsize = u64::from(u32_at(d, h, 8)?);
        let va = u64::from(u32_at(d, h, 12)?);
        let raw_size = u64::from(u32_at(d, h, 16)?);
        let raw_at = u64::from(u32_at(d, h, 20)?);
        // The system reads a section's bytes from the start of their 512 byte sector, and lays sections one after another
        // (the PE format: PointerToRawData is a multiple of FileAlignment; VirtualAddresses ascend). Another layout is one
        // this reader would not read as the system does.
        if (raw_size != 0 && raw_at % 512 != 0) || va < mapped {
            return None;
        }
        mapped = va.checked_add(vsize)?;
        maps.push((va, raw_size.min(vsize.max(raw_size)), raw_at));
        if u32_at(d, h, 36)? & 0x2000_0000 != 0 {
            code.push((va, va.checked_add(vsize)?));
        }
    }
    let mut lib = Library {
        format: Format::Pe,
        machine,
        shared: characteristics & 0x2000 != 0,
        exports: HashMap::new(),
        imports: Vec::new(),
        imported: HashSet::new(),
        needed: Vec::new(),
        runs_at_load: Vec::new(),
        runs_at_close: Vec::new(),
        apple_platform: None,
        encrypted: false,
        data: d,
        maps,
        fixups: HashMap::new(),
        chained: None,
        base,
        is_64,
    };
    if u32_at(d, opt, 16)? != 0 {
        lib.runs_at_load.push("AddressOfEntryPoint".to_string());
    }
    let (exceptions, exceptions_size) = dir(3)?;
    exceptions_hold(&lib, u64::from(u32_at(d, opt, 56)?), &code, u64::from(exceptions), u64::from(exceptions_size))?;
    // TLS: the data alone runs nothing; the callbacks run at load and close. IMAGE_TLS_DIRECTORY holds
    // AddressOfCallBacks, an address (ImageBase added) at +24 (PE32+) or +12 (PE32), of an array that ends with a null.
    let (tls, _) = dir(9)?;
    if tls != 0 {
        let width: usize = if is_64 { 8 } else { 4 };
        let word = |at: usize, off: usize| if is_64 { u64_at(d, at, off) } else { u32_at(d, at, off).map(u64::from) };
        let callbacks = word(lib.offset_of(u64::from(tls), 4 * width as u64)?, 3 * width)?;
        if callbacks != 0 {
            let first = word(lib.offset_of(callbacks.checked_sub(base)?, width as u64)?, 0)?;
            if first != 0 {
                lib.runs_at_load.push("TLS callbacks (IMAGE_TLS_DIRECTORY.AddressOfCallBacks)".to_string());
            }
        }
    }
    let off = |lib: &Library, rva: u64, len: u64| lib.offset_of(rva, len);
    // Exports.
    let (export_rva, export_size) = dir(0)?;
    if export_rva != 0 && export_size != 0 {
        let e = off(&lib, u64::from(export_rva), 40)?;
        let functions = u64::from(u32_at(d, e, 28)?);
        let name_count = u32z(d, e, 24)?;
        let names = u64::from(u32_at(d, e, 32)?);
        let ordinals = u64::from(u32_at(d, e, 36)?);
        for i in 0..name_count {
            let i64_ = i as u64;
            let name_rva = u32_at(d, off(&lib, names.checked_add(i64_.checked_mul(4)?)?, 4)?, 0)?;
            let name = cstr(d, off(&lib, u64::from(name_rva), 1)?, 4096)?;
            let ordinal = u64::from(u16_at(d, off(&lib, ordinals.checked_add(i64_.checked_mul(2)?)?, 2)?, 0)?);
            let rva = u32_at(d, off(&lib, functions.checked_add(ordinal.checked_mul(4)?)?, 4)?, 0)?;
            lib.export(name, u64::from(rva))?;
        }
    }
    // Imports (directory 1) and delay imports (13): each library's name and its functions by name or ordinal.
    for (index, entry_size, name_field, thunk_field) in [(1usize, 20u64, 12usize, 0usize), (13, 32, 4, 16)] {
        let (rva, _) = dir(index)?;
        if rva == 0 {
            continue;
        }
        // To each table's end, however far: every entry costs of the library's budget, and one past the file ends the read.
        for n in 0u64.. {
            let at = off(&lib, u64::from(rva).checked_add(n.checked_mul(entry_size)?)?, entry_size)?;
            if bytes_at(d, at, 0, entry_size as usize)?.iter().all(|&b| b == 0) {
                break;
            }
            let library = cstr(d, off(&lib, u64::from(u32_at(d, at, name_field)?), 1)?, 512)?;
            let mut thunks = u32_at(d, at, thunk_field)?;
            if thunks == 0 && index == 1 {
                thunks = u32_at(d, at, 16)?;
            }
            lib.need(library.clone())?;
            let width: u64 = if is_64 { 8 } else { 4 };
            for k in 0u64.. {
                let t_at = off(&lib, u64::from(thunks).checked_add(k.checked_mul(width)?)?, width)?;
                let value = if is_64 { u64_at(d, t_at, 0)? } else { u64::from(u32_at(d, t_at, 0)?) };
                if value == 0 {
                    break;
                }
                let by_ordinal = if is_64 { value >> 63 != 0 } else { value >> 31 != 0 };
                let symbol = if by_ordinal {
                    format!("#{}", value & 0xffff)
                } else {
                    cstr(d, off(&lib, (value & 0x7fff_ffff).checked_add(2)?, 1)?, 4096)?
                };
                lib.import(library.clone(), symbol)?;
            }
        }
    }
    Some(lib)
}

// ---- Windows unwind tables (N-2037) ----
//
// The system's unwinder reads a library's exception directory (.pdata) and the unwind data it names whenever it walks
// the library's frames: the guard's walk in its fault handler (RtlLookupFunctionEntry, RtlVirtualUnwind), a C++
// throw, a crash dump. It trusts them: an entry or its data outside the image is read where it says, and a chain of
// entries that loops is followed for ever. So a table that does not hold makes the file a damaged one (None): the
// library is refused before anything loads it. Forms: x64 RUNTIME_FUNCTION and UNWIND_INFO; arm64 entries with
// .xdata or packed unwind data (the Windows ABI documents).

/// Chained x64 unwind data the unwinder follows, at most: the compilers chain one or two deep.
const UNWIND_CHAIN_MOST: u32 = 32;

/// `[begin, end)` lies in one executable section.
fn in_code(code: &[(u64, u64)], begin: u64, end: u64) -> bool {
    begin < end && code.iter().any(|&(s, e)| begin >= s && end <= e)
}

/// The exception directory at `rva` (`size` bytes): every entry in code, sorted and apart (the unwinder searches it by
/// halves), and the unwind data each names in the image and in a known form. `image` is SizeOfImage.
fn exceptions_hold(lib: &Library, image: u64, code: &[(u64, u64)], rva: u64, size: u64) -> Option<()> {
    if rva == 0 && size == 0 {
        return Some(());
    }
    let step: u64 = match lib.machine {
        Machine::X64 => 12,
        Machine::Arm64 => 8,
        Machine::Other(_) => return Some(()), // refused as another machine (L502)
    };
    if size == 0 || size % step != 0 || rva % 4 != 0 || rva.checked_add(size)? > image {
        return None;
    }
    let at = lib.offset_of(rva, size)?;
    let d = lib.data;
    let mut last_end = 0u64;
    for i in 0..us(size / step)? {
        let e = nth(at, i, us(step)?)?;
        let begin = u64::from(u32_at(d, e, 0)?);
        let end = match lib.machine {
            Machine::X64 => {
                x64_unwind_holds(lib, image, code, u64::from(u32_at(d, e, 8)?), 0)?;
                u64::from(u32_at(d, e, 4)?)
            }
            _ => begin.checked_add(arm64_unwind_length(lib, image, code, u32_at(d, e, 4)?)?)?,
        };
        if begin < last_end || !in_code(code, begin, end) {
            return None;
        }
        last_end = end;
    }
    Some(())
}

/// An x64 UNWIND_INFO at `info`: version 1 or 2, its codes each of a known operation and whole, then the handler's
/// address (in code) or the chained RUNTIME_FUNCTION (whose own data holds, `depth` deep), all in the image.
fn x64_unwind_holds(lib: &Library, image: u64, code: &[(u64, u64)], info: u64, depth: u32) -> Option<()> {
    if depth > UNWIND_CHAIN_MOST || info % 4 != 0 {
        return None;
    }
    let d = lib.data;
    let head = lib.offset_of(info, 4)?;
    let version = u8_at(d, head, 0)? & 7;
    let flags = u8_at(d, head, 0)? >> 3;
    let count = u64::from(u8_at(d, head, 2)?);
    // UNW_FLAG_EHANDLER 1, UHANDLER 2, CHAININFO 4; a chain has no handler.
    if !(version == 1 || version == 2) || flags & !7 != 0 || (flags & 4 != 0 && flags & 3 != 0) {
        return None;
    }
    let codes_len = 2 * (count + (count & 1)); // the codes take an even number of 2-byte slots
    let tail_len: u64 = if flags & 4 != 0 {
        12
    } else if flags & 3 != 0 {
        4
    } else {
        0
    };
    if info.checked_add(4 + codes_len + tail_len)? > image {
        return None;
    }
    let body = lib.offset_of(info, 4 + codes_len + tail_len)?;
    // Each code's slots: its operation in the low half of its second byte, OpInfo in the high half.
    let mut k = 0u64;
    while k < count {
        let op = u8_at(d, body, us(4 + 2 * k + 1)?)?;
        k += match (op & 0xf, op >> 4) {
            (0 | 2 | 3 | 10, _) => 1,   // PUSH_NONVOL, ALLOC_SMALL, SET_FPREG, PUSH_MACHFRAME
            (1, 0) => 2,                // ALLOC_LARGE, the size / 8 in the next slot
            (1, 1) => 3,                // ALLOC_LARGE, the size in the next two
            (4 | 8, _) => 2,            // SAVE_NONVOL, SAVE_XMM128
            (5 | 9, _) => 3,            // their _FAR forms
            (6, _) if version == 2 => 2, // EPILOG
            _ => return None,
        };
    }
    if k != count {
        return None; // the last code runs past the count
    }
    let tail_at = us(4 + codes_len)?;
    if flags & 4 != 0 {
        let begin = u64::from(u32_at(d, body, tail_at)?);
        let end = u64::from(u32_at(d, body, ad(tail_at, 4)?)?);
        if !in_code(code, begin, end) {
            return None;
        }
        return x64_unwind_holds(lib, image, code, u64::from(u32_at(d, body, ad(tail_at, 8)?)?), depth + 1);
    }
    if flags & 3 != 0 {
        let handler = u64::from(u32_at(d, body, tail_at)?);
        if !in_code(code, handler, handler.checked_add(1)?) {
            return None;
        }
    }
    Some(())
}

/// The length in bytes of the function an arm64 entry's second word describes: packed (flag 1 or 2), or its .xdata
/// record (flag 0: the record's address) whose header, epilog scopes, codes and handler address lie in the image.
fn arm64_unwind_length(lib: &Library, image: u64, code: &[(u64, u64)], word: u32) -> Option<u64> {
    match word & 3 {
        1 | 2 => return Some(u64::from((word >> 2) & 0x7ff) * 4),
        3 => return None, // reserved
        _ => {}
    }
    let d = lib.data;
    let xdata = u64::from(word);
    let first = u32_at(d, lib.offset_of(xdata, 4)?, 0)?;
    if (first >> 18) & 3 != 0 {
        return None; // Vers: only 0 is defined
    }
    let length = u64::from(first & 0x3_ffff) * 4;
    let has_handler = (first >> 20) & 1 != 0;
    let single = (first >> 21) & 1 != 0; // E: one epilog, its first code's index in the epilog count field
    let mut epilogs = u64::from((first >> 22) & 0x1f);
    let mut words = u64::from(first >> 27);
    let mut size = 4u64;
    if epilogs == 0 && words == 0 {
        let second = u32_at(d, lib.offset_of(xdata.checked_add(4)?, 4)?, 0)?;
        epilogs = u64::from(second & 0xffff);
        words = u64::from((second >> 16) & 0xff);
        size = 8;
    }
    let scopes = if single { 0 } else { epilogs };
    let codes_bytes = words * 4;
    let all = size + scopes * 4 + codes_bytes + if has_handler { 4 } else { 0 };
    if xdata.checked_add(all)? > image {
        return None;
    }
    let body = lib.offset_of(xdata, all)?;
    // Where each epilog's codes start: an index into the codes.
    if single {
        if codes_bytes > 0 && epilogs >= codes_bytes {
            return None;
        }
    } else {
        for i in 0..scopes {
            let scope = u32_at(d, body, us(size + i * 4)?)?;
            if u64::from(scope >> 22) >= codes_bytes {
                return None;
            }
        }
    }
    if has_handler {
        let handler = u64::from(u32_at(d, body, us(size + scopes * 4 + codes_bytes)?)?);
        if !in_code(code, handler, handler.checked_add(1)?) {
            return None;
        }
    }
    Some(length)
}

fn read_elf(d: &[u8]) -> Option<Library<'_>> {
    if d.get(4)? != &2 || d.get(5)? != &1 {
        return None; // only 64-bit little-endian
    }
    let kind = u16_at(d, 16, 0)?;
    let machine = match u16_at(d, 18, 0)? {
        62 => Machine::X64,
        183 => Machine::Arm64,
        m => Machine::Other(m as u32),
    };
    let ph_at = u64z(d, 32, 0)?;
    let sh_at = u64z(d, 40, 0)?;
    let ph_size = u16z(d, 54, 0)?;
    let ph_count = u16z(d, 56, 0)?;
    let sh_size = u16z(d, 58, 0)?;
    let sh_count = u16z(d, 60, 0)?;
    let mut maps = Vec::new();
    let mut dynamic = None;
    // The loaded segment before: its address, where it ends in memory, and its file offset.
    let mut before: Option<(u64, u64, u64)> = None;
    for i in 0..ph_count {
        let h = nth(ph_at, i, ph_size)?;
        let kind = u32_at(d, h, 0)?;
        let offset = u64_at(d, h, 8)?;
        let vaddr = u64_at(d, h, 16)?;
        let filesz = u64_at(d, h, 32)?;
        if kind == 1 {
            let memsz = u64_at(d, h, 40)?;
            // In ascending order, none over another, and a page two share holds the same bytes of the file for both: the
            // loader maps the later one over the earlier.
            if filesz > memsz
                || before.is_some_and(|(at, end, from)| vaddr < end || (vaddr & !0xfff) < end && offset.wrapping_sub(vaddr) != from.wrapping_sub(at))
            {
                return None;
            }
            before = Some((vaddr, vaddr.checked_add(memsz)?, offset));
            maps.push((vaddr, filesz, offset));
        } else if kind == 2 {
            if dynamic.is_some() {
                return None;
            }
            dynamic = Some((us(offset)?, vaddr));
        }
    }
    let mut lib = Library {
        format: Format::Elf,
        machine,
        shared: kind == 3,
        exports: HashMap::new(),
        imports: Vec::new(),
        imported: HashSet::new(),
        needed: Vec::new(),
        runs_at_load: Vec::new(),
        runs_at_close: Vec::new(),
        apple_platform: None,
        encrypted: false,
        data: d,
        maps,
        fixups: HashMap::new(),
        chained: None,
        base: 0,
        is_64: true,
    };
    // The loader reads the dynamic table at its address, to DT_NULL, whatever size and file offset the header gives.
    let Some((dyn_at, dyn_address)) = dynamic else { return Some(lib) };
    if lib.offset_of(dyn_address, 16)? != dyn_at {
        return None;
    }
    let mut tags: HashMap<u64, u64> = HashMap::new();
    let mut needed_offsets = Vec::new();
    for i in 0u64.. {
        let at = lib.offset_of(dyn_address.checked_add(i.checked_mul(16)?)?, 16)?;
        let tag = u64_at(d, at, 0)?;
        let value = u64_at(d, at, 8)?;
        if tag == 0 {
            break;
        }
        if tag == 1 {
            needed_offsets.push(value);
        } else {
            tags.insert(tag, value);
        }
    }
    if tags.contains_key(&12) {
        lib.runs_at_load.push("DT_INIT".to_string());
    }
    for (array, size, name) in [(25u64, 27u64, "DT_INIT_ARRAY"), (32, 33, "DT_PREINIT_ARRAY")] {
        if tags.contains_key(&array) && tags.get(&size).copied().unwrap_or(1) != 0 {
            lib.runs_at_load.push(name.to_string());
        }
    }
    if tags.contains_key(&13) {
        lib.runs_at_close.push("DT_FINI".to_string());
    }
    if tags.contains_key(&26) && tags.get(&28).copied().unwrap_or(1) != 0 {
        lib.runs_at_close.push("DT_FINI_ARRAY".to_string());
    }
    let strtab = lib.offset_of(*tags.get(&5)?, 1)?;
    let strsz = us(*tags.get(&10).unwrap_or(&0))?;
    let string = |o: u64| -> Option<String> {
        let o = us(o)?;
        if strsz != 0 && o >= strsz {
            return None;
        }
        cstr(d, ad(strtab, o)?, 4096)
    };
    for o in needed_offsets {
        lib.need(string(o)?)?;
    }
    // The dynamic symbols: the count from the section headers (.dynsym), else from DT_HASH. The loader takes neither: it
    // takes the symbols the relocations name, which are read below whatever is counted (a mod is linked with
    // --hash-style=gnu, so a file without section headers counts none).
    let symtab = tags.get(&6).copied();
    let mut count = 0usize;
    for i in 0..sh_count {
        let h = nth(sh_at, i, sh_size)?;
        if u32_at(d, h, 4)? == 11 {
            let size = u64z(d, h, 32)?;
            let entsize = u64z(d, h, 56)?.max(1);
            count = size / entsize;
        }
    }
    if count == 0 {
        if let Some(&hash) = tags.get(&4) {
            count = u32z(d, lib.offset_of(hash, 8)?, 4)?;
        }
    }
    // The `i`th symbol: its name, value, section and binding and visibility bytes.
    let symbol = |lib: &Library, i: usize| -> Option<(String, u64, u16, u8, u8)> {
        let s = lib.offset_of(symtab?.checked_add((i as u64).checked_mul(24)?)?, 24)?;
        let name = string(u64::from(u32_at(d, s, 0)?))?;
        Some((name, u64_at(d, s, 8)?, u16_at(d, s, 6)?, u8_at(d, s, 4)? >> 4, u8_at(d, s, 5)? & 3))
    };
    if symtab.is_some() {
        for i in 0..count {
            let (name, value, shndx, bind, visibility) = symbol(&lib, i)?;
            charge(&name)?;
            if name.is_empty() || !(bind == 1 || bind == 2) {
                continue;
            }
            if shndx == 0 {
                lib.import(String::new(), name)?;
            } else if visibility == 0 || visibility == 3 {
                lib.export(name, value)?;
            }
        }
    }
    // Relocations: what 64-bit x86 and ARM loaders apply is RELA (DT_RELA and the PLT's DT_JMPREL) and RELR. DT_REL and
    // Android's packed tables (0x6000000f to 0x60000012) are not read here, so a library with one is not taken.
    if [17, 18, 0x6000_000f, 0x6000_0010, 0x6000_0011, 0x6000_0012].iter().any(|tag| tags.contains_key(tag))
        || tags.get(&20).is_some_and(|&kind| kind != 7)
        || tags.get(&9).is_some_and(|&size| size != 24)
    {
        return None;
    }
    let relative = if machine == Machine::Arm64 { 1027 } else { 8 };
    let absolute = if machine == Machine::Arm64 { [257u32, 1025] } else { [1u32, 6] };
    for (at_tag, size_tag) in [(7u64, 8u64), (23, 2)] {
        let (Some(&at), Some(&size)) = (tags.get(&at_tag), tags.get(&size_tag)) else { continue };
        if size % 24 != 0 {
            return None;
        }
        if size == 0 {
            continue;
        }
        let start = lib.offset_of(at, size)?;
        for i in 0..us(size)? / 24 {
            let r = nth(start, i, 24)?;
            let offset = u64_at(d, r, 0)?;
            let info = u64_at(d, r, 8)?;
            let addend = u64_at(d, r, 16)?;
            let (kind, sym) = ((info & 0xffff_ffff) as u32, us(info >> 32)?);
            if kind == relative {
                lib.fixups.insert(offset, addend);
            } else if sym != 0 {
                // A relocation that names a symbol past the count shows the count false.
                if count != 0 && sym >= count {
                    return None;
                }
                let (name, value, shndx, bind, _) = symbol(&lib, sym)?;
                if shndx == 0 {
                    if bind != 0 && !name.is_empty() {
                        lib.import(String::new(), name)?;
                    }
                } else if absolute.contains(&kind) {
                    lib.fixups.insert(offset, value.wrapping_add(addend));
                }
            }
        }
    }
    if let (Some(&at), Some(&size)) = (tags.get(&36), tags.get(&35)) {
        {
            let start = lib.offset_of(at, size)?;
            let mut next = 0u64;
            for i in 0..us(size)? / 8 {
                let entry = u64_at(d, nth(start, i, 8)?, 0)?;
                if entry & 1 == 0 {
                    // An address: the word there is relocated by the base (0 here), so its value stays.
                    if let Some(v) = lib.offset_of(entry, 8).and_then(|o| u64_at(d, o, 0)) {
                        lib.fixups.insert(entry, v);
                    }
                    next = entry.checked_add(8)?;
                } else {
                    let mut bits = entry >> 1;
                    let mut where_ = next;
                    while bits != 0 {
                        if bits & 1 != 0 {
                            if let Some(v) = lib.offset_of(where_, 8).and_then(|o| u64_at(d, o, 0)) {
                                lib.fixups.insert(where_, v);
                            }
                        }
                        bits >>= 1;
                        where_ = where_.checked_add(8)?;
                    }
                    next = next.checked_add(63 * 8)?;
                }
            }
        }
    }
    Some(lib)
}

/// The Mach-O load commands that load a library: LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB, LC_REEXPORT_DYLIB,
/// LC_LAZY_LOAD_DYLIB and LC_LOAD_UPWARD_DYLIB.
const MACHO_LOADS: [u32; 5] = [0xc, 0x8000_0018, 0x8000_001f, 0x20, 0x8000_0023];

#[derive(Clone, Copy, PartialEq, Eq)]
enum BindTable {
    Bind,
    /// Weak definitions coalesced by name across every image: no library ordinal; a symbol flagged as this library's
    /// own strong definition binds nothing.
    Weak,
    /// Entries end with BIND_OPCODE_DONE each.
    Lazy,
}

/// The symbols an LC_DYLD_INFO bind table binds, each with the library ordinal it is bound from (the bind opcodes of
/// mach-o/loader.h). None: an opcode or a number that does not read.
fn bind_symbols(table: &[u8], kind: BindTable) -> Option<Vec<(i64, String)>> {
    fn uleb(table: &[u8], i: &mut usize) -> Option<u64> {
        let mut value = 0u64;
        let mut shift = 0u32;
        loop {
            let byte = *table.get(*i)?;
            *i = ad(*i, 1)?;
            if shift >= 64 {
                return None;
            }
            value |= u64::from(byte & 0x7f) << shift;
            if byte & 0x80 == 0 {
                return Some(value);
            }
            shift += 7;
        }
    }
    let mut out = Vec::new();
    let mut i = 0usize;
    let mut ordinal = 0i64;
    let mut symbol = String::new();
    let mut own = false;
    while i < table.len() {
        let byte = table[i];
        i = ad(i, 1)?;
        let imm = byte & 0x0f;
        let mut bind = false;
        match byte & 0xf0 {
            0x00 if kind == BindTable::Lazy => {}
            0x00 => break,
            0x10 => ordinal = i64::from(imm),
            0x20 => ordinal = i64::try_from(uleb(table, &mut i)?).ok()?,
            // BIND_OPCODE_SET_DYLIB_SPECIAL_IMM: 0 itself, else the immediate sign-extended (-1 the main program, -2
            // a flat lookup, -3 a weak lookup).
            0x30 => ordinal = if imm == 0 { 0 } else { i64::from(imm) - 0x10 },
            0x40 => {
                own = imm & 0x8 != 0; // BIND_SYMBOL_FLAGS_NON_WEAK_DEFINITION
                let rest = table.get(i..)?;
                let end = rest.iter().position(|&b| b == 0)?;
                symbol = String::from_utf8(rest[..end].to_vec()).ok()?;
                i = ad(i, ad(end, 1)?)?;
            }
            0x50 => {}
            0x60 | 0x70 | 0x80 => {
                uleb(table, &mut i)?; // an addend (SLEB, read as its bytes), a segment offset, an address step
            }
            0x90 | 0xb0 => bind = true,
            0xa0 => {
                uleb(table, &mut i)?;
                bind = true;
            }
            0xc0 => {
                uleb(table, &mut i)?;
                uleb(table, &mut i)?;
                bind = true;
            }
            // BIND_OPCODE_THREADED: SET_BIND_ORDINAL_TABLE_SIZE_ULEB (0), APPLY (1).
            0xd0 => match imm {
                0 => {
                    uleb(table, &mut i)?;
                }
                1 => {}
                _ => return None,
            },
            _ => return None,
        }
        if bind && !symbol.is_empty() && !(kind == BindTable::Weak && own) {
            out.push((if kind == BindTable::Weak { -3 } else { ordinal }, symbol.clone()));
        }
    }
    Some(out)
}

/// A symbol a Mach-O binds, from the library its ordinal names (1 the first library loaded); 0 is the library itself
/// and binds nothing from outside; a special ordinal, or one past the libraries loaded (as the symbol table's are
/// read), names no library.
fn macho_import(lib: &mut Library, ordinal: i64, symbol: String) -> Option<()> {
    let library = match ordinal {
        0 => return Some(()),
        o if o < 0 => String::new(),
        o => lib.needed.get(us(o.unsigned_abs())?.checked_sub(1)?).cloned().unwrap_or_default(),
    };
    let symbol = symbol.strip_prefix('_').map(str::to_string).unwrap_or(symbol);
    lib.import(library, symbol)
}

fn read_macho(d: &[u8]) -> Option<Library<'_>> {
    let cpu = u32_at(d, 4, 0)?;
    let machine = match cpu {
        0x0100_0007 => Machine::X64,
        0x0100_000c => Machine::Arm64,
        m => Machine::Other(m),
    };
    let filetype = u32_at(d, 12, 0)?;
    let ncmds = u32z(d, 16, 0)?;
    // Where the commands end (sizeofcmds).
    let commands_end = ad(32, u32z(d, 20, 0)?)?;
    let mut lib = Library {
        format: Format::MachO,
        machine,
        shared: filetype == 6,
        exports: HashMap::new(),
        imports: Vec::new(),
        imported: HashSet::new(),
        needed: Vec::new(),
        runs_at_load: Vec::new(),
        runs_at_close: Vec::new(),
        apple_platform: None,
        encrypted: false,
        data: d,
        maps: Vec::new(),
        fixups: HashMap::new(),
        chained: None,
        base: 0,
        is_64: true,
    };
    let mut at = 32usize;
    let mut symtab = None;
    let mut chained_at = None;
    let mut bind_tables = Vec::new();
    // The tables a file gives once: LC_SYMTAB, LC_DYSYMTAB, LC_DYLD_INFO(_ONLY), LC_DYLD_CHAINED_FIXUPS.
    let mut given = [false; 4];
    for _ in 0..ncmds {
        let cmd = u32_at(d, at, 0)?;
        let size = u32z(d, at, 4)?;
        if size < 8 {
            return None;
        }
        // A command reaching past the file, or past the commands' size, is not a readable library.
        bytes_at(d, at, 0, size)?;
        if ad(at, size)? > commands_end {
            return None;
        }
        let table = match cmd {
            0x2 => Some(0),
            0xb => Some(1),
            0x22 | 0x8000_0022 => Some(2),
            0x8000_0034 => Some(3),
            _ => None,
        };
        if table.is_some_and(|t| std::mem::replace(&mut given[t], true)) || given[2] && given[3] {
            return None;
        }
        match cmd {
            0x19 => {
                let segname = bytes_at(d, at, 8, 16)?;
                let name = String::from_utf8_lossy(segname).trim_end_matches('\0').to_string();
                let vmaddr = u64_at(d, at, 24)?;
                let fileoff = u64_at(d, at, 40)?;
                let filesize = u64_at(d, at, 48)?;
                if name == "__TEXT" {
                    lib.base = vmaddr;
                }
                lib.maps.push((vmaddr, filesize, fileoff));
                // The sections are inside the command: more than its size holds is not a readable library.
                let nsects = u32z(d, at, 64)?;
                if nsects.checked_mul(80)?.checked_add(72)? > size {
                    return None;
                }
                for s in 0..nsects {
                    let h = nth(ad(at, 72)?, s, 80)?;
                    let size = u64_at(d, h, 40)?;
                    let kind = u32_at(d, h, 64)? & 0xff;
                    let list = match kind {
                        0x9 | 0x16 => &mut lib.runs_at_load,
                        0xa => &mut lib.runs_at_close,
                        _ => continue,
                    };
                    if size != 0 {
                        let sect = String::from_utf8_lossy(bytes_at(d, h, 0, 16)?).trim_end_matches('\0').to_string();
                        list.push(format!("{name},{sect}"));
                    }
                }
            }
            0x1a => lib.runs_at_load.push("LC_ROUTINES_64".to_string()),
            0x32 => lib.apple_platform = Some(u32_at(d, at, 8)?),
            0x24 => lib.apple_platform = lib.apple_platform.or(Some(1)),
            0x25 => lib.apple_platform = lib.apple_platform.or(Some(2)),
            0x2f => lib.apple_platform = lib.apple_platform.or(Some(3)),
            0x30 => lib.apple_platform = lib.apple_platform.or(Some(4)),
            0x21 | 0x2c => lib.encrypted |= u32_at(d, at, 16)? != 0,
            0x2 => symtab = Some((u32z(d, at, 8)?, u32z(d, at, 12)?, u32z(d, at, 16)?)),
            c if MACHO_LOADS.contains(&c) => {
                let name_off = u32z(d, at, 8)?;
                lib.need(cstr(d, ad(at, name_off)?, 1024)?)?;
            }
            // LC_DYLD_INFO and LC_DYLD_INFO_ONLY: the bind, weak bind and lazy bind tables (offset and size at +16,
            // +24, +32), read once every library the ordinals name is known.
            0x22 | 0x8000_0022 => {
                for (field, kind) in [(16usize, BindTable::Bind), (24, BindTable::Weak), (32, BindTable::Lazy)] {
                    let size = u32z(d, at, ad(field, 4)?)?;
                    if size != 0 {
                        bind_tables.push((bytes_at(d, u32z(d, at, field)?, 0, size)?, kind));
                    }
                }
            }
            0x8000_0034 => chained_at = Some(u32z(d, at, 8)?),
            // External relocations (nextrel, at +68) are the old way to take things from outside, which this reader does
            // not read; ld64 writes none beside the tables above.
            0xb if u32_at(d, at, 68)? != 0 => return None,
            _ => {}
        }
        at = ad(at, size)?;
    }
    // Addresses are read relative to the base, like the other formats.
    for m in &mut lib.maps {
        m.0 = m.0.wrapping_sub(lib.base);
    }
    // What the loader binds from another library: each bind table's symbols, and the chained fixups' imports. The
    // symbol table lists them too when it is whole; these are what dyld reads.
    for (table, kind) in bind_tables {
        for (ordinal, symbol) in bind_symbols(table, kind)? {
            macho_import(&mut lib, ordinal, symbol)?;
        }
    }
    if let Some(off) = chained_at {
        // dyld_chained_fixups_header: starts_offset +4, imports_offset +8, symbols_offset +12, imports_count +16,
        // imports_format +20 (1 DYLD_CHAINED_IMPORT, 2 _ADDEND, 3 _ADDEND64), symbols_format +24 (0: plain names).
        let imports_at = ad(off, u32z(d, off, 8)?)?;
        let names_at = ad(off, u32z(d, off, 12)?)?;
        let count = u32z(d, off, 16)?;
        let format = u32_at(d, off, 20)?;
        if count != 0 && u32_at(d, off, 24)? != 0 {
            return None; // compressed names
        }
        for i in 0..count {
            // The library ordinal (8 or 16 bits; the top three values are the special ordinals -3..-1) and the
            // name's offset.
            let (ordinal, name_off) = match format {
                1 | 2 => {
                    let v = u32_at(d, nth(imports_at, i, if format == 1 { 4 } else { 8 })?, 0)?;
                    let o = v & 0xff;
                    (if o >= 0xfd { i64::from(o) - 0x100 } else { i64::from(o) }, us(u64::from(v >> 9))?)
                }
                3 => {
                    let v = u64_at(d, nth(imports_at, i, 16)?, 0)?;
                    let o = v & 0xffff;
                    (if o >= 0xfffd { o as i64 - 0x1_0000 } else { o as i64 }, us(v >> 32)?)
                }
                _ => return None,
            };
            let symbol = cstr(d, ad(names_at, name_off)?, 4096)?;
            macho_import(&mut lib, ordinal, symbol)?;
        }
        // dyld_chained_starts_in_image: seg_count, then offsets to each dyld_chained_starts_in_segment, whose
        // pointer_format is at +6. One format is used by all segments of an arm64 or x86-64 library.
        let starts = ad(off, u32z(d, off, 4)?)?;
        let segs = u32z(d, starts, 0)?;
        for s in 0..segs {
            let seg_off = u32z(d, nth(ad(starts, 4)?, s, 4)?, 0)?;
            if seg_off != 0 {
                lib.chained = Some(u16_at(d, ad(starts, seg_off)?, 6)?);
                break;
            }
        }
    }
    if let Some((symoff, nsyms, stroff)) = symtab {
        for i in 0..nsyms {
            let s = nth(symoff, i, 16)?;
            let strx = u32z(d, s, 0)?;
            let n_type = u8_at(d, s, 4)?;
            let n_desc = u16_at(d, s, 6)?;
            let value = u64_at(d, s, 8)?;
            if n_type & 0xe0 != 0 || n_type & 0x01 == 0 {
                continue; // debugging symbols and locals
            }
            let name = cstr(d, ad(stroff, strx)?, 4096)?;
            let name = name.strip_prefix('_').map(str::to_string).unwrap_or(name);
            match n_type & 0x0e {
                0x0e => {
                    lib.export(name, value.wrapping_sub(lib.base))?;
                }
                0x00 => {
                    let ordinal = usize::from(n_desc >> 8);
                    let library = match ordinal {
                        1..=0xfd => lib.needed.get(ordinal - 1).cloned().unwrap_or_default(),
                        _ => String::new(),
                    };
                    lib.import(library, name)?;
                }
                _ => {}
            }
        }
    }
    Some(lib)
}

/// `luma_mod` as the loader reads it (luma.h, 64-bit layout): LumaModInfo and each LumaImport.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ModInfo {
    pub size: u32,
    pub api: u32,
    pub imports: Vec<ImportRow>,
    /// A library mod's functions for the mods that need it (LumaExport rows), in the library's order; none when its
    /// `size` does not reach `export_count` or `exports` is null, as the kernel reads them.
    pub exports: Vec<ExportRow>,
    /// The LumaScript runtime layout the mod was built with; 0 when it has none or its `size` does not cover the
    /// field (a LumaModInfo older than it), as the kernel reads it.
    pub runtime_layout: u32,
}

/// One LumaExport: a name and its signature (None: a null signature, which no import matches).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ExportRow {
    pub name: String,
    pub signature: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ImportRow {
    pub kind: u32,
    pub flags: u32,
    pub name: String,
    pub signature: Option<String>,
    pub hook_kind: u32,
}

pub const MOD_INFO_SIZE: u32 = 40;
const IMPORT_SIZE: u64 = 56;
/// LumaModInfo's `exports` and `export_count` (64-bit layout), and the size that reaches past the count.
const EXPORTS_AT: u64 = 56;
const EXPORT_COUNT_AT: u64 = 64;
const EXPORTS_END: u32 = 68;
const EXPORT_SIZE: u64 = 24;
/// LumaModInfo's `runtime_layout` (64-bit layout, the last field) and the size that covers it.
const RUNTIME_LAYOUT_AT: u64 = 88;
const RUNTIME_LAYOUT_END: u32 = 92;
pub const MAX_IMPORTS: u32 = 65_536;

/// Reads `luma_mod`; Err is a phrase saying what in it cannot be read. An address past the 64-bit range is a field that
/// cannot be read.
pub fn mod_info(lib: &Library, at: u64) -> Result<ModInfo, &'static str> {
    let _names = budget::scope(budget::LIBRARY_NAMES);
    let read = mod_info_rows(lib, at);
    budget::over().map_or(read, |o| Err(o.resource.phrase()))
}

fn mod_info_rows(lib: &Library, at: u64) -> Result<ModInfo, &'static str> {
    let field = |base: u64, off: u64, why: &'static str| base.checked_add(off).ok_or(why);
    let info = "Lib.InfoUnreadable";
    let size = lib.u32_at_address(at).ok_or(info)?;
    let api = lib.u32_at_address(field(at, 4, info)?).ok_or(info)?;
    if size < MOD_INFO_SIZE {
        return Err("Lib.InfoTooSmall");
    }
    let count = lib.u32_at_address(field(at, 16, info)?).ok_or(info)?;
    if count > MAX_IMPORTS {
        return Err("Lib.TooManyImports");
    }
    let mut imports = Vec::new();
    if count > 0 {
        let bad = "Lib.ImportsUnreadable";
        let list = lib.pointer_at(field(at, 8, info)?).ok_or(bad)?;
        for i in 0..u64::from(count) {
            let row = field(list, i * IMPORT_SIZE, bad)?;
            let kind = lib.u32_at_address(row).ok_or(bad)?;
            let flags = lib.u32_at_address(field(row, 4, bad)?).ok_or(bad)?;
            let name_at = lib.pointer_at(field(row, 8, bad)?).ok_or(bad)?;
            let name = lib.string_at(name_at, 1024).ok_or(bad)?;
            charge(&name).ok_or(bad)?;
            // A null signature is a word of zero that no fixup touches.
            let signature = match lib.pointer_at(field(row, 16, bad)?) {
                Some(0) | None => None,
                Some(p) => Some(lib.string_at(p, 1024).ok_or(bad)?),
            };
            charge(signature.as_deref().unwrap_or("")).ok_or(bad)?;
            let hook_kind = lib.u32_at_address(field(row, 40, bad)?).ok_or(bad)?;
            imports.push(ImportRow { kind, flags, name, signature, hook_kind });
        }
    }
    // A library mod's exports (compiled-form.md), as the kernel's modExport reads them: a row with a null name is
    // skipped.
    let mut exports = Vec::new();
    if size >= EXPORTS_END {
        let list = lib.pointer_at(field(at, EXPORTS_AT, info)?).ok_or(info)?;
        let count = lib.u32_at_address(field(at, EXPORT_COUNT_AT, info)?).ok_or(info)?;
        if list != 0 {
            for i in 0..u64::from(count) {
                let row = field(list, i * EXPORT_SIZE, info)?;
                budget::items(1).map_err(|_| info)?;
                let name = match lib.pointer_at(row).ok_or(info)? {
                    0 => continue,
                    p => lib.string_at(p, 1024).ok_or(info)?,
                };
                let signature = match lib.pointer_at(field(row, 8, info)?) {
                    Some(0) | None => None,
                    Some(p) => Some(lib.string_at(p, 1024).ok_or(info)?),
                };
                charge(&name).ok_or(info)?;
                charge(signature.as_deref().unwrap_or("")).ok_or(info)?;
                exports.push(ExportRow { name, signature });
            }
        }
    }
    let runtime_layout = if size >= RUNTIME_LAYOUT_END { lib.u32_at_address(field(at, RUNTIME_LAYOUT_AT, info)?).ok_or(info)? } else { 0 };
    Ok(ModInfo { size, api, imports, exports, runtime_layout })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn w16(d: &mut [u8], at: usize, v: u16) {
        d[at..at + 2].copy_from_slice(&v.to_le_bytes());
    }
    fn w32(d: &mut [u8], at: usize, v: u32) {
        d[at..at + 4].copy_from_slice(&v.to_le_bytes());
    }
    fn w64(d: &mut [u8], at: usize, v: u64) {
        d[at..at + 8].copy_from_slice(&v.to_le_bytes());
    }

    /// A Windows library that names `libs` libraries whose `names` functions are one table, all of one name of `length` letters.
    fn pe(libs: usize, names: usize, length: usize) -> Vec<u8> {
        let desc = 0x1000;
        let thunks = desc + (libs + 1) * 20;
        let name = (thunks + (names + 1) * 8 + 1) & !1;
        let size = name - 0x1000 + length + 3;
        let mut d = vec![0u8; 0x400 + size];
        d[..2].copy_from_slice(b"MZ");
        w32(&mut d, 0x3c, 0x80);
        d[0x80..0x84].copy_from_slice(b"PE\0\0");
        w16(&mut d, 0x84, 0x8664);
        w16(&mut d, 0x86, 1);
        w16(&mut d, 0x94, 240);
        w16(&mut d, 0x96, 0x2022);
        let opt = 0x98;
        w16(&mut d, opt, 0x20b);
        w64(&mut d, opt + 24, 0x1_8000_0000);
        w32(&mut d, opt + 56, (0x1000 + size) as u32);
        w32(&mut d, opt + 108, 16);
        w32(&mut d, opt + 112 + 8, desc as u32);
        w32(&mut d, opt + 112 + 12, 40);
        let s = opt + 240;
        w32(&mut d, s + 8, size as u32);
        w32(&mut d, s + 12, 0x1000);
        w32(&mut d, s + 16, size as u32);
        w32(&mut d, s + 20, 0x400);
        let file = |rva: usize| rva - 0x1000 + 0x400;
        for i in 0..libs {
            w32(&mut d, file(desc + i * 20), thunks as u32);
            w32(&mut d, file(desc + i * 20 + 12), (name + 2) as u32);
            w32(&mut d, file(desc + i * 20 + 16), thunks as u32);
        }
        for i in 0..names {
            w64(&mut d, file(thunks + i * 8), name as u64);
        }
        d[file(name + 2)..][..length].fill(b'a');
        d
    }

    /// A Mach-O whose bind table gives `names` different symbols.
    fn macho(names: usize) -> Vec<u8> {
        let mut table = vec![0x3eu8];
        for i in 0..names {
            table.push(0x40);
            table.extend(format!("s{i:x}").bytes());
            table.extend([0, 0x90]);
        }
        let mut d = vec![0u8; 32 + 48];
        w32(&mut d, 0, 0xfeed_facf);
        w32(&mut d, 4, 0x0100_000c);
        w32(&mut d, 12, 6);
        w32(&mut d, 16, 1);
        w32(&mut d, 20, 48);
        w32(&mut d, 32, 0x8000_0022);
        w32(&mut d, 36, 48);
        w32(&mut d, 48, 80);
        w32(&mut d, 52, table.len() as u32);
        d.extend(table);
        d
    }

    fn refused(d: &[u8]) -> bool {
        matches!(read(d), Err("Lib.BadPe" | "Lib.BadElf" | "Lib.BadMachO"))
    }
    fn takes(d: &[u8], symbol: &str) -> bool {
        read(d).is_ok_and(|l| l.imports.iter().any(|i| i.symbol == symbol))
    }

    /// Row 607: a Windows import table is read to its end, however long; a section the system would read from another
    /// place than the file says is no library.
    #[test]
    fn a_windows_table_is_read_whole() {
        let mut wrong = Vec::new();
        // The 4097th library.
        let mut d = pe(4097, 1, 5);
        let (desc, more) = (0x400, d.len());
        d.extend(b"evil.dll\0\0\0\0\0\0\0\0");
        let grown = (d.len() - 0x400) as u32;
        w32(&mut d, 0x188 + 8, grown);
        w32(&mut d, 0x188 + 16, grown);
        w32(&mut d, desc + 4096 * 20 + 12, (more - 0x400 + 0x1000) as u32);
        wrong.extend((!(read(&d).unwrap().needed.iter().any(|n| n == "evil.dll"))).then_some("the 4097th library is read"));
        // The 65537th function of one library.
        let mut d = pe(1, 65_537, 5);
        let more = d.len();
        d.extend(b"\0\0CreateProcessW\0\0\0\0");
        let grown = (d.len() - 0x400) as u32;
        w32(&mut d, 0x188 + 8, grown);
        w32(&mut d, 0x188 + 16, grown);
        w64(&mut d, 0x400 + 2 * 20 + 65_536 * 8, (more - 0x400 + 0x1000) as u64);
        wrong.extend((!(takes(&d, "CreateProcessW"))).then_some("the 65537th function is read"));
        // A table with no end inside the file.
        let mut d = pe(2, 1, 5);
        let near_the_end = (0x1000 + d.len() - 0x400 - 12) as u32;
        w32(&mut d, 0x98 + 112 + 8, near_the_end);
        wrong.extend((!(refused(&d))).then_some("a table that runs off the file"));
        // A section whose bytes start between two sectors: Windows reads them from the sector's start.
        let mut d = pe(1, 1, 5);
        d.insert(0x400, 0);
        w32(&mut d, 0x188 + 20, 0x401);
        wrong.extend((!(refused(&d))).then_some("a section off its sector"));
        // Two sections over the same addresses.
        let mut d = pe(1, 1, 5);
        let first: Vec<u8> = d[0x188..0x188 + 40].to_vec();
        d[0x188 + 40..0x188 + 80].copy_from_slice(&first);
        w16(&mut d, 0x86, 2);
        wrong.extend((!(refused(&d))).then_some("two sections over the same addresses"));
        assert!(wrong.is_empty(), "not so: {wrong:#?}");
    }

    /// A Linux library whose one relocation takes `system` from outside: the dynamic table at 0x300, two symbols at
    /// 0x220, the relocation at 0x280, a section header that counts the symbols.
    fn elf() -> Vec<u8> {
        let mut d = vec![0u8; 0x500];
        d[..6].copy_from_slice(&[0x7f, b'E', b'L', b'F', 2, 1]);
        w16(&mut d, 16, 3);
        w16(&mut d, 18, 62);
        w64(&mut d, 32, 64);
        w64(&mut d, 40, 0x400);
        w16(&mut d, 54, 56);
        w16(&mut d, 56, 2);
        w16(&mut d, 58, 64);
        w16(&mut d, 60, 2);
        segment(&mut d, 0, 1, 0, 0, 0x500);
        segment(&mut d, 1, 2, 0x300, 0x300, 6 * 16);
        d[0x200..0x208].copy_from_slice(b"\0system\0");
        w32(&mut d, 0x220 + 24, 1);
        d[0x220 + 24 + 4] = 0x12; // a global function, defined nowhere in the file
        w64(&mut d, 0x280, 0x3f0);
        w64(&mut d, 0x288, (1 << 32) | 6);
        for (i, (tag, value)) in [(5u64, 0x200u64), (10, 8), (6, 0x220), (7, 0x280), (8, 24), (0, 0)].into_iter().enumerate() {
            w64(&mut d, 0x300 + i * 16, tag);
            w64(&mut d, 0x308 + i * 16, value);
        }
        w32(&mut d, 0x440 + 4, 11);
        w64(&mut d, 0x440 + 32, 48);
        w64(&mut d, 0x440 + 56, 24);
        d
    }
    /// The `i`th program header.
    fn segment(d: &mut [u8], i: usize, kind: u32, offset: u64, vaddr: u64, size: u64) {
        let h = 64 + i * 56;
        w32(d, h, kind);
        w64(d, h + 8, offset);
        w64(d, h + 16, vaddr);
        w64(d, h + 32, size);
        w64(d, h + 40, size);
    }
    /// The dynamic table with one more entry before its end.
    fn elf_with(tag: u64, value: u64) -> Vec<u8> {
        let mut d = elf();
        w64(&mut d, 0x300 + 5 * 16, tag);
        w64(&mut d, 0x308 + 5 * 16, value);
        segment(&mut d, 1, 2, 0x300, 0x300, 7 * 16);
        d
    }

    /// Row 607: what the Linux or Android loader would bind is read from what it reads (the relocations, the dynamic
    /// table to its end), not from counts and sizes the file gives for others; a file whose tables do not agree is refused.
    #[test]
    fn a_linux_table_is_what_the_loader_reads() {
        let mut wrong = Vec::new();
        wrong.extend((!takes(&elf(), "system")).then_some("a plain file is read"));
        // A section header that counts fewer symbols than the relocations name.
        let mut d = elf();
        w64(&mut d, 0x440 + 32, 24);
        wrong.extend((!(refused(&d))).then_some("a false symbol count"));
        // No section headers and no DT_HASH (a mod is linked with --hash-style=gnu): nothing counts the symbols.
        let mut d = elf();
        w16(&mut d, 60, 0);
        wrong.extend((!(takes(&d, "system"))).then_some("no symbol count"));
        // A segment size that ends the dynamic table early; the loader reads on to DT_NULL.
        let mut d = elf();
        segment(&mut d, 1, 2, 0x300, 0x300, 2 * 16);
        wrong.extend((!(takes(&d, "system"))).then_some("a short dynamic table"));
        // The dynamic table the file offset shows is not the one at the address.
        let mut d = elf();
        for (i, (tag, value)) in [(5u64, 0x200u64), (10, 8), (0, 0)].into_iter().enumerate() {
            w64(&mut d, 0x380 + i * 16, tag);
            w64(&mut d, 0x388 + i * 16, value);
        }
        segment(&mut d, 1, 2, 0x380, 0x300, 3 * 16);
        wrong.extend((!(refused(&d))).then_some("a decoy dynamic table"));
        // A second loaded segment over the first: the loader takes the later one.
        let mut d = elf();
        w16(&mut d, 56, 3);
        segment(&mut d, 2, 1, 0x380, 0x280, 0x80);
        wrong.extend((!(refused(&d))).then_some("segments over each other"));
        // Relocations outside the file, of an odd size, or of forms this reader does not read.
        let mut d = elf();
        w64(&mut d, 0x308 + 3 * 16, 0x10_0000);
        wrong.extend((!(refused(&d))).then_some("relocations outside the file"));
        let mut d = elf();
        w64(&mut d, 0x308 + 4 * 16, 25);
        wrong.extend((!(refused(&d))).then_some("a relocation table of an odd size"));
        wrong.extend((!(refused(&elf_with(17, 0x280)))).then_some("DT_REL"));
        wrong.extend((!(refused(&elf_with(0x6000_0011, 0x280)))).then_some("Android's packed relocations"));
        wrong.extend((!(refused(&elf_with(20, 17)))).then_some("a PLT of DT_REL"));
        assert!(wrong.is_empty(), "not so: {wrong:#?}");
    }

    /// A Mach-O library of these load commands (each its number and its bytes after cmd and cmdsize).
    fn macho_of(commands: &[(u32, Vec<u8>)]) -> Vec<u8> {
        let mut d = vec![0u8; 32];
        w32(&mut d, 0, 0xfeed_facf);
        w32(&mut d, 4, 0x0100_000c);
        w32(&mut d, 12, 6);
        w32(&mut d, 16, commands.len() as u32);
        for (cmd, rest) in commands {
            d.extend(cmd.to_le_bytes());
            d.extend((rest.len() as u32 + 8).to_le_bytes());
            d.extend(rest);
        }
        let size = d.len() as u32 - 32;
        w32(&mut d, 20, size);
        d
    }

    /// Row 607: a Mach-O that gives a table twice, has commands outside the size it gives them, or takes things by the
    /// old relocations this reader does not read, is refused.
    #[test]
    fn a_mach_o_table_is_given_once_and_read() {
        let mut wrong = Vec::new();
        let symtab = (0x2u32, vec![0u8; 16]);
        let info = (0x8000_0022u32, vec![0u8; 40]);
        let relocations = |n: u32| {
            let mut rest = vec![0u8; 72];
            rest[60..64].copy_from_slice(&n.to_le_bytes());
            (0xbu32, rest)
        };
        wrong.extend((!(read(&macho_of(&[symtab.clone(), info.clone(), relocations(0)])).is_ok())).then_some("a plain file is read"));
        wrong.extend((!(refused(&macho_of(&[symtab.clone(), symtab.clone()])))).then_some("two symbol tables"));
        wrong.extend((!(refused(&macho_of(&[info.clone(), info.clone()])))).then_some("two bind tables"));
        // Chained fixups that bind nothing (an empty header after the commands), beside bind tables.
        let mut d = macho_of(&[info.clone(), (0x8000_0034, vec![0u8; 8])]);
        let header = d.len() as u32;
        d.extend([0u8; 32]);
        w32(&mut d, 32 + 48 + 8, header);
        wrong.extend((!(refused(&d))).then_some("bind tables and chained fixups"));
        wrong.extend((!(refused(&macho_of(&[symtab.clone(), relocations(1)])))).then_some("classic relocations"));
        let mut d = macho_of(&[symtab, info]);
        w32(&mut d, 20, 24);
        wrong.extend((!(refused(&d))).then_some("a command past the commands' size"));
        assert!(wrong.is_empty(), "not so: {wrong:#?}");
    }

    /// C-42: names read again and again from one table cost each time, and an import is looked for, not searched for.
    #[test]
    fn a_small_library_cannot_ask_for_much() {
        let began = std::time::Instant::now();
        let file = pe(2, 3, 20);
        let small = read(&file).unwrap();
        assert_eq!((small.needed.len(), small.imports.len()), (2, 1));
        let over = too_much(read(&pe(8, 60_000, 500)).err().unwrap()).unwrap();
        assert_eq!(over, budget::Over { resource: budget::Resource::Bytes, limit: budget::LIBRARY_NAMES.bytes });
        let over = too_much(read(&pe(40, 60_000, 1)).err().unwrap()).unwrap();
        assert_eq!(over.resource, budget::Resource::Items);
        assert_eq!(read(&macho(40_000)).unwrap().imports.len(), 40_000);
        assert!(too_much("Lib.BadPe").is_none());
        assert!(budget::over().is_none(), "the reader's budget is its own");
        assert!(began.elapsed().as_secs() < 10, "{:?}", began.elapsed());
    }
}
