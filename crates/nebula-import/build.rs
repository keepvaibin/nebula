// Windows (MSVC): the two libraries Rust's standard library imports that Windows 7 lacks are delay-loaded, and
// src/windows7.rs stands in for them there.
fn main() {
    let os = std::env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let env = std::env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
    if os == "windows" && env == "msvc" {
        for library in ["api-ms-win-core-synch-l1-2-0.dll", "bcryptprimitives.dll"] {
            println!("cargo:rustc-link-arg=/DELAYLOAD:{library}");
        }
        println!("cargo:rustc-link-lib=delayimp");
    }
    println!("cargo:rerun-if-changed=build.rs");
}
