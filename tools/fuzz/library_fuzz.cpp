// N-2046, row 607: the reader of a mod's library (luma-validate's binary.rs: PE, ELF and Mach-O, and luma_mod's import
// rows) on any bytes (libFuzzer). A file from a stranger reaches it at import, before anything of it is loaded. A panic
// (it cannot cross into C, so it stops the program), a hang (-timeout) or memory past the budget (-rss_limit_mb) is a
// failure. tools/fuzz/fuzz.py builds it with the validator as a static library instrumented for coverage, and seeds it
// from the libraries of crates/luma-validate/tests/data.
#include <cstddef>
#include <cstdint>

extern "C" void luma_fuzz_library(const std::uint8_t* data, std::size_t size);

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    luma_fuzz_library(data, size);
    return 0;
}
