// N-2046 (M-143 to M-169): a mod's file as the game cooks it (nebula-import's luma_cook_entry, the importer's
// cook_entry: archives, layouts, tables, collision, recordings, textures, sound archives and streams) and a post
// program's text as the game checks it (luma_post_check), on any bytes (libFuzzer). The first byte picks the file's
// name, so its kind; the rest is the file. A cook that panics gives one fixed sentence as its whole error (cook_c.rs,
// post_c.rs; compared whole, since a refusal can quote the file's own bytes): that is a crash here, as are a hang (-timeout) and memory past the budget (-rss_limit_mb). tools/fuzz/fuzz.py builds it with
// the importer as a static library instrumented for coverage, and seeds it from tests/hostile.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
struct LumaCooked;
LumaCooked* luma_cook_entry(const char* name, const std::uint8_t* bytes, std::uint64_t size);
const char* luma_cooked_error(const LumaCooked* cooked);
void luma_cooked_free(LumaCooked* cooked);
std::int32_t luma_post_check(const std::uint8_t* text, std::uint64_t size, char* why, std::uint32_t capacity);
}

namespace {

// fuzz.py writes each seed with the index of its kind's name first: keep the two lists in the same order.
constexpr const char* kNames[] = {
    "ObjectData/Fuzz.arc",      "LayoutData/Fuzz.brlan",    "LayoutData/Fuzz.brlyt", "SystemData/Fuzz.tbl",
    "StageData/Fuzz.kcl",       "ReplayData/Fuzz.gst",      "ObjectData/Fuzz.bti",   "AudioRes/Fuzz.baa",
    "AudioRes/Stream/Fuzz.ast", "ObjectData/Fuzz.bcsv",     "ObjectData/Fuzz.bmd",   "ObjectData/Fuzz.bck",
    "post",
};
constexpr std::size_t kKinds = sizeof(kNames) / sizeof(kNames[0]);

// What the two entries give, whole, for a panic they caught.
constexpr const char kCookPanicked[] = "the cooker stopped on a fault of its own";
constexpr const char kCheckPanicked[] = "the check failed on a fault of its own";

[[noreturn]] void fault(const char* name, const char* what) {
    std::fprintf(stderr, "cook_fuzz: %s: %s\n", name, what);
    std::abort();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0u) {
        return 0;
    }
    const char* const name = kNames[data[0] % kKinds];
    const std::uint8_t* const bytes = data + 1;
    const std::size_t length = size - 1u;
    if (std::strcmp(name, "post") == 0) {
        char why[512];
        why[0] = '\0';
        const std::int32_t result = luma_post_check(bytes, length, why, sizeof(why));
        if (result != 0 && result != 1) {
            fault(name, "luma_post_check gave neither 0 nor 1");
        }
        if (std::strcmp(why, kCheckPanicked) == 0) {
            fault(name, why);
        }
        return 0;
    }
    LumaCooked* const cooked = luma_cook_entry(name, bytes, length);
    if (cooked == nullptr) {
        fault(name, "luma_cook_entry gave null");
    }
    const char* const error = luma_cooked_error(cooked);
    if (error != nullptr && std::strcmp(error, kCookPanicked) == 0) {
        fault(name, error);
    }
    luma_cooked_free(cooked);
    return 0;
}
