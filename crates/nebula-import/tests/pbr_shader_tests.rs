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

/// The lines that may name one: none.
const WAITING: &[(&str, &str, usize)] = &[];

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

/// The module's switches that choose between anything. dxc writes a function's early return as a switch on a constant with a
/// default and no case (three words: OpSwitch, an OpConstant, the default's label), which chooses nothing: that form alone is
/// left out. A switch with a case, or on anything but an OpConstant, counts.
fn switches(words: &[u32]) -> usize {
    let mut each = Vec::new();
    let mut at = 5;
    while at < words.len() {
        let size = (words[at] >> 16).max(1) as usize;
        each.push(&words[at..(at + size).min(words.len())]);
        at += size;
    }
    // OpConstant: its type, its id, its value.
    let constants: std::collections::BTreeSet<u32> = each.iter().filter(|op| op[0] & 0xFFFF == 43 && op.len() >= 4).map(|op| op[2]).collect();
    each.iter().filter(|op| op[0] & 0xFFFF == 251 && !(op.len() == 3 && constants.contains(&op[1]))).count()
}

#[test]
fn an_early_returns_switch_is_the_only_one_left_out() {
    // A module of one constant (id 7), one load (id 9) and the switch asked about.
    let with = |switch: &[u32]| -> usize {
        let mut words = vec![0x0723_0203, 0x0001_0500, 0, 20, 0, 4 << 16 | 43, 6, 7, 0, 4 << 16 | 61, 6, 9, 8];
        words.extend((!switch.is_empty()).then_some((switch.len() as u32 + 1) << 16 | 251));
        words.extend(switch);
        words.push(1 << 16 | 253); // OpReturn: what follows is still read
        switches(&words)
    };
    assert_eq!(with(&[]), 0);
    assert_eq!(with(&[7, 11]), 0, "a constant and a default: an early return");
    assert_eq!(with(&[9, 11]), 1, "planted: on a loaded value, a default alone");
    assert_eq!(with(&[7, 11, 3, 12]), 1, "planted: on a constant, with a case");
    assert_eq!(with(&[9, 11, 3, 12, 9, 13, 27, 14]), 1, "planted: the record's kind");
    assert_eq!(with(&[8, 11]), 1, "planted: on an id that is no constant");
}

/// One entry both ways: DXIL bytes, SPIR-V bytes, the counts of its instructions, OpLoad and OpSwitch (`switches`), whether it
/// asks for ray queries, and its registers.
#[derive(Debug, Clone, PartialEq)]
struct Made {
    dxil: usize,
    spirv: usize,
    instructions: usize,
    loads: usize,
    switches: usize,
    traces: bool,
    binds: String,
}

/// The casters of the shadow maps are drawn; everything else is computed (compile_pbr_shaders.py KINDS).
fn kind(entry: &str) -> &'static str {
    match entry {
        "corner" => "vs_6_6",
        "holes" => "ps_6_6",
        _ => "cs_6_6",
    }
}

fn compile(dxc: &Path, folder: &Path, file: &Path, entry: &str) -> Result<Made, String> {
    let out = tempfile::tempdir().unwrap();
    let run = |name: &str, more: &[&str]| -> Result<Vec<u8>, String> {
        let to = out.path().join(name);
        let said = Command::new(dxc)
            .current_dir(folder)
            .args(["-nologo", "-T", kind(entry), "-E", entry, "-O3", "-WX", "-HV", "2021", "-Qstrip_debug", "-I"])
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
    let mut made = Made { dxil: dxil.len(), spirv: spirv.len(), instructions: 0, loads: 0, switches: switches(&words), traces: false, binds: String::new() };
    let (mut sets, mut numbers) = (std::collections::BTreeMap::new(), std::collections::BTreeMap::new());
    let mut at = 5;
    while at < words.len() {
        made.instructions += 1;
        made.loads += usize::from(words[at] & 0xFFFF == 61);
        // OpCapability RayQueryKHR; OpDecorate's DescriptorSet and Binding.
        made.traces |= words[at] & 0xFFFF == 17 && words[at + 1] == 4472;
        if words[at] & 0xFFFF == 71 && matches!(words[at + 2], 33 | 34) {
            if words[at + 2] == 34 { &mut sets } else { &mut numbers }.insert(words[at + 1], words[at + 3]);
        }
        at += (words[at] >> 16).max(1) as usize;
    }
    made.binds = registers(&numbers.iter().map(|(id, &number)| (sets.get(id).copied().unwrap_or(0), number)).collect());
    Ok(made)
}

/// The registers a program binds, as sky_post_gpu.h gpu_bind_lines has them: those of the scene's own (b0, t1, t21 to t29, s0
/// beside any texture of space 1) are one word.
fn registers(all: &std::collections::BTreeSet<(u32, u32)>) -> String {
    let scene = all.iter().any(|&(set, _)| set == 1) || [1, 4, 6].iter().all(|&n| all.contains(&(0, n))) || all.contains(&(0, 21));
    let own = |number: u32| scene && matches!(number, 1 | 21..=29 | 100 | 300);
    let mut binds = Vec::new();
    for (kind, first, order) in [("b", 300, 0), ("t", 0, 1), ("u", 200, 2), ("s", 100, 3)] {
        let these = all.iter().filter(|&&(set, n)| set == 0 && n / 100 * 100 == first && !own(n));
        binds.extend(these.map(|&(_, n)| (order, n - first, format!("{kind}{}", n - first))));
    }
    binds.sort();
    let mut out: Vec<String> = binds.into_iter().map(|b| b.2).collect();
    out.extend(scene.then(|| "scene".to_string()));
    out.join(" ")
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
        (&pbr, "casters.hlsl", "corner"),
        (&pbr, "casters.hlsl", "holes"),
        (&pbr, "csm_shadows.hlsl", "main"),
        (&pbr, "csm_shadows.hlsl", "even"),
        (&pbr, "local_shadows.hlsl", "main"),
        (&pbr, "bent_gtao.hlsl", "main"),
        (&pbr, "bent_gtao.hlsl", "settle"),
        (&pbr, "probe_gather.hlsl", "main"),
        (&pbr, "ssr_trace.hlsl", "pyramid_first"),
        (&pbr, "ssr_trace.hlsl", "pyramid"),
        (&pbr, "ssr_trace.hlsl", "main"),
        (&pbr, "ssr_trace.hlsl", "keep"),
        (&pbr, "enhanced_shade.hlsl", "surface"),
        (&pbr, "enhanced_shade.hlsl", "main"),
        (&pbr, "enhanced_shade.hlsl", "whole"),
        (&pbr, "hdr_lens.hlsl", "field"),
        (&pbr, "hdr_lens.hlsl", "haze"),
        (&pbr, "hdr_lens.hlsl", "halve"),
        (&pbr, "hdr_lens.hlsl", "focus"),
        (&pbr, "hdr_lens.hlsl", "sweep"),
        (&pbr, "surface_decals.hlsl", "main"),
    ];
    // Every entry the folder's files declare is in the list above.
    for (file, text) in texts().iter().filter(|(f, _)| f.starts_with("pbr/") && f.ends_with(".hlsl")) {
        let listed = entries.iter().filter(|e| e.0 == pbr && format!("pbr/{}", e.1) == *file && kind(e.2) == "cs_6_6").count();
        assert_eq!(text.matches("[numthreads(").count(), listed, "{file}: each of its entries is compiled");
    }
    let mut bound = std::collections::BTreeMap::new();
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
        } else {
            assert!(!made.traces, "{file} {entry}: a picture with no ray asks for no ray tracing");
            bound.insert(format!("{file} {entry}"), made.binds);
        }
    }

    // What each program binds is what the GPU's list gives it (sky_post_gpu.h), register for register.
    let golden = std::fs::read_to_string(shaders().join("../src/render/pbr/gpu_binds_golden.txt")).unwrap();
    let wrong = |golden: &str| -> Vec<String> {
        let lines = golden.lines().filter(|l| !l.is_empty() && !l.starts_with('#'));
        lines.filter(|l| !bound.iter().any(|(program, binds)| format!("{program} {binds}") == **l)).map(str::to_string).collect()
    };
    assert_eq!(wrong(&golden), Vec::<String>::new(), "the programs bind {bound:#?}");
    assert_eq!(golden.lines().filter(|l| l.contains(".hlsl ")).count(), bound.len() - 2, "all but the two of surface_eval.hlsl are in the list");
    assert_eq!(wrong(&golden.replace("settle b0 t0 t1 t2 t3", "settle b0 t0 t1 t2")).len(), 1, "planted: a register the list leaves out is seen");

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
