// A compiled Windows resource file (.res) with a program's icon, manifest and version details, for build.rs. The linker
// takes it as it is, so no resource compiler is needed.

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    Program = 1, // VFT_APP
    Library = 2, // VFT_DLL
}

pub fn res(icon: &[u8], manifest: Option<&[u8]>, kind: Kind, description: &str, file: &str, version: &str) -> Vec<u8> {
    let mut out = Vec::new();
    resource(&mut out, 0, 0, 0, 0, &[]); // the empty entry every .res starts with
    icons(&mut out, icon);
    if let Some(manifest) = manifest {
        resource(&mut out, 24, 1, 0x0030, 0x0409, manifest); // RT_MANIFEST, a program's own
    }
    details(&mut out, kind, description, file, version);
    out
}

/// One entry: its header (type and name as numbers) and its data, each on a 4-byte boundary.
fn resource(out: &mut Vec<u8>, kind: u16, name: u16, flags: u16, language: u16, data: &[u8]) {
    out.extend_from_slice(&(data.len() as u32).to_le_bytes());
    out.extend_from_slice(&32u32.to_le_bytes());
    for v in [0xFFFF, kind, 0xFFFF, name, 0, 0, flags, language, 0, 0, 0, 0] {
        out.extend_from_slice(&v.to_le_bytes());
    }
    out.extend_from_slice(data);
    align(out);
}

/// An .ico's pictures (RT_ICON 1, 2, ...) and the group that names them (RT_GROUP_ICON 1).
fn icons(out: &mut Vec<u8>, ico: &[u8]) {
    let word = |at: usize| u32::from_le_bytes(ico[at..at + 4].try_into().unwrap()) as usize;
    let count = u16::from_le_bytes([ico[4], ico[5]]);
    let mut group = ico[..6].to_vec();
    for i in 0..count {
        let entry = 6 + 16 * i as usize;
        let (size, at) = (word(entry + 8), word(entry + 12));
        resource(out, 3, i + 1, 0x1010, 0x0409, &ico[at..at + size]);
        group.extend_from_slice(&ico[entry..entry + 12]);
        group.extend_from_slice(&(i + 1).to_le_bytes());
    }
    resource(out, 14, 1, 0x1030, 0x0409, &group);
}

fn details(out: &mut Vec<u8>, kind: Kind, description: &str, file: &str, version: &str) {
    let numbers: Vec<u32> = version.split('.').map(|p| p.parse().unwrap_or_else(|_| panic!("the version {version}"))).collect();
    let [major, minor, patch] = numbers[..] else { panic!("the version {version}") };
    let (high, low) = (major << 16 | minor, patch << 16);
    // Signature, structure version, file and product versions, flags mask and flags, VOS_NT_WINDOWS32, kind, no subtype,
    // no date.
    let fixed: Vec<u8> =
        [0xFEEF_04BD, 0x0001_0000, high, low, high, low, 0x3F, 0, 0x0004_0004, kind as u32, 0, 0, 0].iter().flat_map(|v: &u32| v.to_le_bytes()).collect();
    let strings: Vec<Vec<u8>> = [
        ("CompanyName", "keepvaibin"),
        ("FileDescription", description),
        ("FileVersion", version),
        ("LegalCopyright", "Copyright 2026 keepvaibin"),
        ("OriginalFilename", file),
        ("ProductName", "Nebula"),
        ("ProductVersion", version),
    ]
    .iter()
    .map(|(key, value)| {
        let text = wide(value);
        node(key, (text.len() / 2) as u16, 1, &text, &[])
    })
    .collect();
    let table = node("040904B0", 0, 1, &[], &strings); // US English, Unicode
    let string_info = node("StringFileInfo", 0, 1, &[], &[table]);
    let translation = node("Translation", 4, 0, &[0x09, 0x04, 0xB0, 0x04], &[]);
    let var_info = node("VarFileInfo", 0, 1, &[], &[translation]);
    let root = node("VS_VERSION_INFO", fixed.len() as u16, 0, &fixed, &[string_info, var_info]);
    resource(out, 16, 1, 0x0030, 0x0409, &root); // RT_VERSION
}

/// One node of the version details: its length, its value's length (in characters for text, bytes otherwise), its kind (1
/// text, 0 binary), its key, then its value and its children, each on a 4-byte boundary.
fn node(key: &str, value_length: u16, kind: u16, value: &[u8], children: &[Vec<u8>]) -> Vec<u8> {
    let mut out = vec![0, 0];
    out.extend_from_slice(&value_length.to_le_bytes());
    out.extend_from_slice(&kind.to_le_bytes());
    out.extend_from_slice(&wide(key));
    align(&mut out);
    out.extend_from_slice(value);
    for child in children {
        align(&mut out);
        out.extend_from_slice(child);
    }
    let length = out.len() as u16;
    out[..2].copy_from_slice(&length.to_le_bytes());
    out
}

fn align(out: &mut Vec<u8>) {
    out.resize(out.len().next_multiple_of(4), 0);
}

/// `text` as UTF-16 with its ending zero.
fn wide(text: &str) -> Vec<u8> {
    text.encode_utf16().chain([0]).flat_map(u16::to_le_bytes).collect()
}
