//! The gate on the shaders that read the cooked surface records (runtime/shaders/pbr and the tracer's rt_surface.hlsl):
//! nothing of the first tracer's material reader is left in their text, each compiles for D3D12 and for Vulkan without a
//! warning, and the tracer's main pass is small and has no switch. Each check is shown a fault it must refuse.

// The crate brings the linker's library for DLLs that load late, which tempfile's own need on Windows.
use nebula_import as _;
use std::path::{Path, PathBuf};
use std::process::Command;

fn shaders() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../../runtime/shaders")
}

// ---- What the text may not name ----

/// The material interpreter's words and the painted floors of the first tracer.
const GONE: &[&str] = &["ENV_FETCH", "AMBIENT_TERM", "rt_bare_metal_floor_painted", "CHARACTER_DEBAKE_MOST", "model_deforms"];

/// The lines that still name one, in passes that are not moved to the records yet, and the one function that stands in
/// for them: file, name, lines. The list only shortens. A line more or a line fewer fails the test, so a pass that
/// moves takes its row with it.
const WAITING: &[(&str, &str, usize)] = &[
    ("rt/rt_environment.hlsli", "rt_bare_metal_floor_painted", 1),
    ("rt/rt_reference.hlsl", "rt_bare_metal_floor_painted", 2),
    ("rt/rt_reflect.hlsl", "rt_bare_metal_floor_painted", 2),
];

fn texts() -> Vec<(String, String)> {
    let mut out = Vec::new();
    for folder in ["pbr", "rt"] {
        for entry in std::fs::read_dir(shaders().join(folder)).unwrap() {
            let path = entry.unwrap().path();
            if path.extension().map_or(false, |e| e == "hlsl" || e == "hlsli") {
                out.push((format!("{folder}/{}", path.file_name().unwrap().to_string_lossy()), std::fs::read_to_string(&path).unwrap()));
            }
        }
    }
    out.sort();
    out
}

fn named(texts: &[(String, String)]) -> Vec<(String, &'static str, usize)> {
    let mut out = Vec::new();
    for (file, text) in texts {
        for &word in GONE {
            let lines = text.lines().filter(|l| l.contains(word)).count();
            if lines > 0 {
                out.push((file.clone(), word, lines));
            }
        }
    }
    out
}

fn as_the_list(found: &[(String, &'static str, usize)]) -> bool {
    found.len() == WAITING.len() && found.iter().zip(WAITING).all(|(a, b)| (a.0.as_str(), a.1, a.2) == *b)
}

#[test]
fn the_first_tracers_material_reader_is_gone() {
    let clean = texts();
    assert!(clean.len() > 60, "both folders are read: {} files", clean.len());
    let found = named(&clean);
    assert!(as_the_list(&found), "{found:#?}\nis not the list of what waits");
    // Planted: each name in each file that has moved.
    let moved: Vec<usize> = (0..clean.len()).filter(|&n| clean[n].0.starts_with("pbr/") || MOVED.contains(&clean[n].0.as_str())).collect();
    assert_eq!(moved.iter().filter(|&&n| clean[n].0.starts_with("rt/")).count(), MOVED.len());
    for n in moved {
        for word in GONE {
            let mut planted = clean.clone();
            planted[n].1.push_str(&format!("    c += {word}(at);\n"));
            assert!(!as_the_list(&named(&planted)), "planted: {word} in {} is refused", planted[n].0);
        }
    }
}

/// The tracer's files that read the records.
const MOVED: &[&str] = &["rt/rt_ambient.hlsli", "rt/rt_environment.hlsli", "rt/rt_shade.hlsli", "rt/rt_sky.hlsli", "rt/rt_surface.hlsl", "rt/rt_tone.hlsli", "rt/shade_core.hlsli"];

// ---- What the compiler makes of it ----

/// PBR_DXC, or the dxc on the path or of a Windows SDK that writes SPIR-V too.
fn dxc() -> Option<PathBuf> {
    let works = |p: &Path| {
        let said = Command::new(p).arg("-help").output().ok()?;
        String::from_utf8_lossy(&said.stdout).contains("-spirv").then(|| p.to_path_buf())
    };
    if let Some(named) = std::env::var_os("PBR_DXC") {
        let named = PathBuf::from(named);
        return Some(works(&named).unwrap_or_else(|| panic!("PBR_DXC ({}) is no dxc that writes SPIR-V", named.display())));
    }
    works(Path::new("dxc"))
}

/// One entry both ways: DXIL bytes, SPIR-V bytes, and the counts of its instructions, OpLoad and OpSwitch.
#[derive(Debug, Clone, Copy, PartialEq)]
struct Made {
    dxil: usize,
    spirv: usize,
    instructions: usize,
    loads: usize,
    switches: usize,
}

fn compile(dxc: &Path, folder: &Path, file: &Path, entry: &str) -> Result<Made, String> {
    let out = tempfile::tempdir().unwrap();
    let run = |name: &str, more: &[&str]| -> Result<Vec<u8>, String> {
        let to = out.path().join(name);
        let said = Command::new(dxc)
            .current_dir(folder)
            .args(["-nologo", "-T", "cs_6_6", "-E", entry, "-O3", "-WX", "-HV", "2021", "-Qstrip_debug", "-I"])
            .arg(folder)
            .args(more)
            .arg(file)
            .arg("-Fo")
            .arg(&to)
            .output()
            .unwrap();
        let text = format!("{}{}", String::from_utf8_lossy(&said.stdout), String::from_utf8_lossy(&said.stderr));
        if !said.status.success() || !text.trim().is_empty() {
            return Err(format!("{} {entry}, {name}: {text}", file.display()));
        }
        Ok(std::fs::read(&to).unwrap())
    };
    let dxil = run("dxil", &[])?;
    #[rustfmt::skip]
    let spirv = run("spirv", &["-spirv", "-fspv-entrypoint-name=main", "-fspv-target-env=vulkan1.2", "-fvk-t-shift", "0", "all", "-fvk-s-shift", "100", "all",
        "-fvk-u-shift", "200", "all", "-fvk-b-shift", "300", "all", "-DNEBULA_VULKAN=1"])?;
    let words: Vec<u32> = spirv.chunks_exact(4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]])).collect();
    let mut made = Made { dxil: dxil.len(), spirv: spirv.len(), instructions: 0, loads: 0, switches: 0 };
    let mut at = 5;
    while at < words.len() {
        made.instructions += 1;
        made.loads += usize::from(words[at] & 0xFFFF == 61);
        made.switches += usize::from(words[at] & 0xFFFF == 251);
        at += (words[at] >> 16).max(1) as usize;
    }
    Ok(made)
}

/// The main pass: at most 64 KB of DXIL, and no switch on a material's kind.
const SURFACE_MOST: usize = 64 * 1024;
fn judge(m: &Made) -> Result<(), String> {
    if m.dxil > SURFACE_MOST {
        return Err(format!("{} bytes of DXIL, more than {SURFACE_MOST}", m.dxil));
    }
    if m.switches > 0 {
        return Err(format!("{} OpSwitch", m.switches));
    }
    Ok(())
}

#[test]
fn the_shaders_compile_both_ways_and_the_main_pass_is_small() {
    let Some(dxc) = dxc() else {
        println!("NOT RUN: no dxc that writes SPIR-V on the path; name one with PBR_DXC");
        return;
    };
    let (pbr, rt) = (shaders().join("pbr"), shaders().join("rt"));
    let entries: &[(&Path, &str, &str)] = &[
        (&rt, "rt_surface.hlsl", "main"),
        (&pbr, "celestial_sky.hlsl", "main"),
        (&pbr, "celestial_sky.hlsl", "picture"),
        (&pbr, "sky_stars.hlsl", "main"),
        (&pbr, "sky_stars.hlsl", "picture"),
        (&pbr, "karis_bloom.hlsl", "down"),
        (&pbr, "karis_bloom.hlsl", "up"),
        (&pbr, "karis_bloom.hlsl", "mix"),
        (&pbr, "surface_eval.hlsl", "surface"),
        (&pbr, "surface_eval.hlsl", "display"),
        (&pbr, "hdr_exposure.hlsl", "histogram"),
        (&pbr, "hdr_exposure.hlsl", "settle"),
        (&pbr, "hdr_post_composite.hlsl", "tone"),
        (&pbr, "hdr_post_composite.hlsl", "finish"),
        (&pbr, "rcas_sharpen.hlsl", "main"),
    ];
    // Every entry the folder's files declare is in the list above.
    for (file, text) in texts().iter().filter(|(f, _)| f.starts_with("pbr/") && f.ends_with(".hlsl")) {
        let listed = entries.iter().filter(|e| e.0 == pbr && format!("pbr/{}", e.1) == *file).count();
        assert_eq!(text.matches("[numthreads(").count(), listed, "{file}: each of its entries is compiled");
    }
    println!("{:<40} {:>9} {:>9} {:>8} {:>7} {:>9}", "entry", "DXIL", "SPIR-V", "instr", "OpLoad", "OpSwitch");
    let made: Vec<Result<Made, String>> = std::thread::scope(|all| {
        let dxc = &dxc;
        let each: Vec<_> = entries.iter().map(|&(folder, file, entry)| all.spawn(move || compile(dxc, folder, &folder.join(file), entry))).collect();
        each.into_iter().map(|t| t.join().unwrap()).collect()
    });
    for ((_, file, entry), made) in entries.iter().zip(made) {
        let made = made.unwrap_or_else(|e| panic!("{e}"));
        println!("{:<40} {:>9} {:>9} {:>8} {:>7} {:>9}", format!("{file} {entry}"), made.dxil, made.spirv, made.instructions, made.loads, made.switches);
        if *file == "rt_surface.hlsl" {
            judge(&made).unwrap();
        }
    }

    // Planted: a switch on the record's kind in the main pass, a warning, and a table that swells it past its size.
    let temp = tempfile::tempdir().unwrap();
    let plant = |name: &str, text: &str| {
        let path = temp.path().join(name);
        std::fs::write(&path, text).unwrap();
        compile(&dxc, &rt, &path, "main")
    };
    let text = std::fs::read_to_string(rt.join("rt_surface.hlsl")).unwrap().replace("\r\n", "\n");
    let head = text.rfind("[numthreads(").unwrap();
    let body = head + text[head..].find("{\n").unwrap() + 2;
    let with = |above: &str, inside: &str| format!("{}{above}{}{inside}{}", &text[..head], &text[head..body], &text[body..]);
    let above = "RWByteAddressBuffer g_planted : register(u60, space9);\n";
    let switch = "    switch (g_planted.Load(0)) {\n    case 3: g_planted.Store(4, 7); break;\n    case 9: g_planted.InterlockedAdd(8, 5); break;\n    case 27: g_planted.Store(12, 1); break;\n    default: break;\n    }\n";
    let long: String = (0..1600).map(|n| format!("    g_planted.Store(g_planted.Load({}) ^ {}, {});\n", n * 8, n * 77 + 1, n * 31)).collect();
    let wide = "    const float3 planted = float4(1.0f, 2.0f, 3.0f, 4.0f);\n";
    let texts = [("whole.hlsl", with("", "")), ("switch.hlsl", with(above, switch)), ("long.hlsl", with(above, &long)), ("warning.hlsl", with("", wide))];
    let found: Vec<Result<(), String>> = std::thread::scope(|all| {
        let each: Vec<_> = texts.iter().map(|(name, text)| all.spawn(|| plant(name, text).and_then(|m| judge(&m)))).collect();
        each.into_iter().map(|t| t.join().unwrap()).collect()
    });
    assert_eq!(found[0], Ok(()), "the copy alone passes");
    for (n, says) in [(1, "OpSwitch"), (2, "bytes of DXIL"), (3, "implicit truncation")] {
        assert!(found[n].as_ref().is_err_and(|e| e.contains(says)), "planted: {} is refused: {:?}", texts[n].0, found[n]);
    }
    println!("planted: a switch, a pass past 64 KB and a warning refused");
}
