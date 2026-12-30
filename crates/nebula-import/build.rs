// Windows (MSVC): the two libraries Rust's standard library imports that Windows 7 lacks are delay-loaded, and
// src/windows7.rs stands in for them there. nebula-import.exe and nebula_import.dll get their file details (the version is
// Nebula's own, of the root CMakeLists.txt), Nebula's icon and, the program, a manifest that runs it as the user who
// started it. Every build has them, not only a release's.
use std::path::{Path, PathBuf};

#[path = "file_details.rs"]
mod file_details;

fn main() {
    let os = std::env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let env = std::env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=file_details.rs");
    if os == "windows" && env == "msvc" {
        for library in ["api-ms-win-core-synch-l1-2-0.dll", "bcryptprimitives.dll"] {
            println!("cargo:rustc-link-arg=/DELAYLOAD:{library}");
        }
        println!("cargo:rustc-link-lib=delayimp");
        details();
    }
}

fn details() {
    let root = Path::new(&std::env::var("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let read = |file: PathBuf| {
        println!("cargo:rerun-if-changed={}", file.display());
        std::fs::read(&file).unwrap_or_else(|e| panic!("{}: {e}", file.display()))
    };
    let project = String::from_utf8(read(root.join("CMakeLists.txt"))).unwrap();
    let version = project
        .lines()
        .find_map(|line| line.strip_prefix("project(Nebula VERSION "))
        .and_then(|rest| rest.split([' ', ')']).next())
        .expect("CMakeLists.txt: project(Nebula VERSION <version> ...)");
    let icon = read(root.join("installer/assets/nebula.ico"));
    let manifest = read(root.join("crates/nebula-import/nebula-import.manifest"));
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    for (file, description, kind, manifest, target) in [
        ("nebula-import.exe", "Nebula game importer", file_details::Kind::Program, Some(&manifest), "bin=nebula-import"),
        ("nebula_import.dll", "Nebula game importer library", file_details::Kind::Library, None, "cdylib"),
    ] {
        let res = out.join(format!("{file}.res"));
        let bytes = file_details::res(&icon, manifest.map(Vec::as_slice), kind, description, file, version);
        std::fs::write(&res, bytes).unwrap();
        println!("cargo:rustc-link-arg-{target}={}", res.display());
    }
}
