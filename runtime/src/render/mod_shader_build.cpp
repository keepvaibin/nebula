// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Programs a mod needs and didn't bring, or brought for an earlier Nebula: built here from the texts the cooker wrote, in the file
// format of mod_shaders.h. Each graphics interface compiles a stage its own way (compile_mod_shader_stage). What is built is
// kept as it goes and checked again at every call, so a build that was stopped or a file that is damaged mends itself.
#include "galaxy/atomic_file.h"
#include "galaxy/cpu_count.h"
#include "galaxy/path_text.h"
#include "galaxy/render/compile_within.h"
#include "galaxy/render/mod_shaders.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#endif

namespace galaxy::render {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kHeaderBytes = 56u;
constexpr std::size_t kEntryBytes = 32u;

struct Variant {
    std::uint8_t number;
    bool vertex;
    bool only_with_discard;
    std::vector<const char*> defines;
};

// compile_programs.py's forms of a generated program, the ones drawn most first.
const std::vector<Variant>& variants() {
    static const std::vector<Variant> list = {
        {kProgramBase, true, false, {}},
        {kProgramReactive, false, false, {"NATIVE_REACTIVE"}},
        {kProgramLayer, false, false, {"NATIVE_REACTIVE", "NATIVE_LAYER"}},
        {kProgramMotion, true, false, {"NATIVE_MOTION"}},
        {kProgramSample, false, true, {"NATIVE_SAMPLE"}},
        {kProgramVis, true, false, {"NATIVE_MOTION", "NATIVE_VIS"}},
    };
    return list;
}

// A pixel program's visibility input (build_programs.py vis_inputs): NATIVE_VIS_INPUT declared before program.hlsli and
// VARYINGS_VIS after the VARYINGS_MOTION line of its one Varyings, line endings as the text has them. A text that has
// it, or one it cannot be placed in, is kept as it is: its vis form then writes no item (the tracer finds those pixels
// by nothing, as it would a draw it holds none for).
std::string with_vis_inputs(const std::string& text) {
    constexpr std::string_view kDefine = "#define NATIVE_VIS_INPUT 1";
    const std::size_t npos = std::string::npos;
    const std::size_t include = text.find("#include \"program.hlsli\"");
    const std::size_t varyings = text.find("struct Varyings {");
    if (text.find(kDefine) != npos || include == npos || varyings == npos || include > varyings ||
        text.find("struct Varyings {", varyings + 1u) != npos) {
        return text;
    }
    const std::size_t close = text.find("};", varyings);
    const std::size_t motion = text.find("VARYINGS_MOTION", varyings);
    if (close == npos || motion == npos || motion > close) {
        return text;
    }
    const std::size_t line_begin = text.rfind('\n', motion) + 1u;  // npos + 1: the text's start
    const std::size_t line_end = text.find('\n', motion);
    if (line_end == npos || text.find_first_not_of(" \t", line_begin) != motion) {
        return text;
    }
    const std::string nl = line_end > 0u && text[line_end - 1u] == '\r' ? "\r\n" : "\n";
    std::string out = text;
    out.insert(line_end + 1u, text.substr(line_begin, motion - line_begin) + "VARYINGS_VIS" + nl);
    out.insert(include, std::string(kDefine) + nl);
    return out;
}

std::string read_all(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

using Program = std::pair<std::uint64_t, bool>;  // id, pixel
using StageKey = std::pair<Program, unsigned>;   // and the stored variant

struct Stage {
    std::uint64_t id;
    std::uint8_t variant;
    bool pixel;
    std::vector<std::uint8_t> bytes;
};

std::string file_of(const std::vector<Stage>& stages) {
    std::string out(kHeaderBytes + stages.size() * kEntryBytes, '\0');
    std::memcpy(out.data(), "NBSHADER", 8);
    const std::uint32_t version = 3u;
    const auto count = static_cast<std::uint32_t>(stages.size());
    std::memcpy(out.data() + 8, &version, 4);
    std::memcpy(out.data() + 12, &count, 4);
    std::memcpy(out.data() + 16, program_interface(), 40);
    for (std::size_t i = 0u; i < stages.size(); ++i) {
        const Stage& stage = stages[i];
        out.resize((out.size() + 7u) & ~std::size_t{7});
        const std::uint64_t offset = out.size();
        const std::uint64_t size = stage.bytes.size();
        out.append(reinterpret_cast<const char*>(stage.bytes.data()), stage.bytes.size());
        char* entry = out.data() + kHeaderBytes + i * kEntryBytes;
        std::memcpy(entry, &stage.id, 8);
        entry[8] = static_cast<char>(stage.variant);
        entry[9] = stage.pixel ? 1 : 0;
        std::memcpy(entry + 16, &offset, 8);
        std::memcpy(entry + 24, &size, 8);
    }
    return out;
}

// Written once, whole: to a temporary file beside it, then renamed over, so a crash or a full disk never leaves a
// half-written file for the next start to read.
bool write_whole(const fs::path& file, const std::string& bytes) {
    fs::path temporary = file;
    temporary += ".tmp";
    bool written = false;
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        written = static_cast<bool>(out);
    }
    std::error_code error;
    if (written) {
        io::move_path(temporary, file, error);
    }
    if (!written || error) {
        fs::remove(temporary, error);
        return false;
    }
    return true;
}

// What a failure was, and so when its program is compiled again.
enum class Failure : char {
    refused = 'e',  // the compiler refused the text at a place in it: not until the text, the compiler or the build changes
    slow = 't',     // it took longer than the limit: at kModShaderTries calls
    other = 'o',    // memory, the disk, a compiler that would not start: at every call
};
struct Failed {
    Failure why = Failure::other;
    unsigned tries = 0u;
    std::string words;
    [[nodiscard]] bool again() const noexcept {
        return why == Failure::other || (why == Failure::slow && tries < kModShaderTries);
    }
};

// `output`'s record: the key of what compiled it, then the programs that failed.
//   nebula-mod-shaders 1 / <key> / <p|v> <id> <e|t|o> <tries> <words>, one a line.
std::map<Program, Failed> read_record(const fs::path& file, const std::string& key, bool& same_key) {
    std::map<Program, Failed> failed;
    std::istringstream in(read_all(file));
    std::string line;
    same_key = std::getline(in, line) && line == "nebula-mod-shaders 1" && std::getline(in, line) && line == key;
    while (same_key && std::getline(in, line)) {
        std::istringstream words(line);
        char stage = 0;
        char why = 0;
        std::uint64_t id = 0u;
        Failed entry;
        if (words >> stage >> std::hex >> id >> std::dec >> why >> entry.tries && (stage == 'p' || stage == 'v') &&
            (why == 'e' || why == 't' || why == 'o')) {
            entry.why = static_cast<Failure>(why);
            std::getline(words >> std::ws, entry.words);
            failed[{id, stage == 'p'}] = std::move(entry);
        }
    }
    return failed;
}

std::string record_of(const std::string& key, const std::map<Program, Failed>& failed) {
    std::ostringstream out;
    out << "nebula-mod-shaders 1\n" << key << '\n';
    for (const auto& [program, entry] : failed) {
        char id[17];
        std::snprintf(id, sizeof(id), "%016llx", static_cast<unsigned long long>(program.first));
        out << (program.second ? 'p' : 'v') << ' ' << id << ' ' << static_cast<char>(entry.why) << ' ' << entry.tries << ' '
            << entry.words << '\n';
    }
    return out.str();
}

// One form of one program still to compile.
struct Form {
    std::uint8_t stored;
    bool bound;
    const std::vector<const char*>* defines;
};
struct Job {
    Program program;
    std::string text;
    std::vector<Form> forms;
};
struct Plan {
    std::vector<Job> jobs;
    std::vector<Stage> kept;  // of `output`: the stages of programs still wanted
    std::map<Program, Failed> failed;
    std::string key;
    bool stale = false;  // `output` holds something the plan leaves out
};

Plan plan_build(const fs::path& sources, const std::vector<fs::path>& brought, const fs::path& output,
                const ModShaderOptions& options) {
    Plan plan;
    plan.key = std::string(program_interface(), 40) + " " + std::to_string(mod_shader_compiler_revision()) + " " +
               program_file_name() + " " + options.build;
    std::replace(plan.key.begin(), plan.key.end(), '\n', ' ');
    fs::path record = output;
    record += ".record";
    bool same_key = false;
    std::map<Program, Failed> remembered = read_record(record, plan.key, same_key);
    // What a converted mod's own file holds, by the forms this device draws with.
    std::set<StageKey> given;
    for (const fs::path& file : brought) {
        std::vector<ModShaderEntry> entries;
        if (read_mod_shaders(read_all(file), entries) == ModShadersResult::Loaded) {
            for (const ModShaderEntry& entry : entries) {
                given.insert({{entry.id, entry.pixel}, entry.variant});
            }
        }
    }
    // What an earlier call built.
    std::map<StageKey, Stage> have;
    std::error_code error;
    const bool output_there = fs::is_regular_file(output, error);
    if (same_key && output_there) {
        const std::string bytes = read_all(output);
        std::vector<ModShaderEntry> entries;
        if (read_mod_shaders(bytes, entries) == ModShadersResult::Loaded) {
            for (const ModShaderEntry& entry : entries) {
                const auto* at = reinterpret_cast<const std::uint8_t*>(bytes.data()) + entry.offset;
                have[{{entry.id, entry.pixel}, entry.variant}] = {entry.id, entry.variant, entry.pixel, {at, at + entry.size}};
            }
        } else {
            plan.stale = true;
        }
    } else {
        plan.stale = output_there;
    }
    std::set<Program> wanted;
    // increment(ec) ends the list when the folder goes away mid-walk; the range-for form throws there.
    for (auto it = fs::directory_iterator(sources, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const fs::directory_entry& entry = *it;
        const std::string name = galaxy::path_text(entry.path().filename());
        if (name.size() != 22u || (name[0] != 'v' && name[0] != 'p') || !name.ends_with(".hlsl")) {
            continue;
        }
        const std::uint64_t id = std::strtoull(name.substr(1, 16).c_str(), nullptr, 16);
        const bool pixel = name[0] == 'p';
        const bool bound = pixel && options.forms.bound_pixels;
        const unsigned offset = bound ? kProgramBoundOffset : 0u;
        const Program program{id, pixel};
        if (given.count({program, kProgramBase + offset}) != 0u || program_bytes(id, kProgramBase, pixel).size != 0u) {
            continue;
        }
        wanted.insert(program);
        Job job{program, pixel ? with_vis_inputs(read_all(entry.path())) : read_all(entry.path()), {}};
        const bool discards = job.text.find("discard") != std::string::npos;
        for (const Variant& variant : variants()) {
            if ((!pixel && !variant.vertex) || (variant.only_with_discard && !discards) ||
                (variant.number == kProgramVis && !options.forms.vis) ||
                (variant.number != kProgramBase && variant.number != kProgramSample && variant.number != kProgramVis &&
                 !options.forms.temporal)) {
                continue;
            }
            const auto stored = static_cast<std::uint8_t>(variant.number + offset);
            if (have.count({program, stored}) == 0u) {
                job.forms.push_back({stored, bound, &variant.defines});
            }
        }
        const auto failed = remembered.find(program);
        if (failed != remembered.end() && !job.forms.empty()) {
            plan.failed.insert(*failed);
            if (!failed->second.again()) {
                continue;
            }
        }
        if (!job.forms.empty()) {
            plan.jobs.push_back(std::move(job));
        }
    }
    for (auto& [key, stage] : have) {
        if (wanted.count(key.first) != 0u) {
            plan.kept.push_back(std::move(stage));
        } else {
            plan.stale = true;
        }
    }
    return plan;
}

// The memory the system says a new allocation can have now; 0 when it is not told.
std::uint64_t available_memory() noexcept {
#if defined(_WIN32)
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) != 0 ? status.ullAvailPhys : 0u;
#elif defined(__APPLE__)
#if TARGET_OS_IPHONE
    return os_proc_available_memory();
#else
    std::uint64_t all = 0u;
    std::size_t size = sizeof(all);
    return sysctlbyname("hw.memsize", &all, &size, nullptr, 0) == 0 ? all / 2u : 0u;
#endif
#else
    std::ifstream in("/proc/meminfo");
    std::string name;
    std::uint64_t kib = 0u;
    while (in >> name >> kib) {
        if (name == "MemAvailable:") {
            return kib * 1024u;
        }
        in.ignore(64, '\n');
    }
    return 0u;
#endif
}

}  // namespace

ModShaderForms mod_shader_forms() noexcept {
    ModShaderForms forms;
    forms.bound_pixels = program_bound_tables();
#if defined(NEBULA_GPU_D3D11)
    forms.temporal = false;  // no temporal upscaler (RendererD3D11::temporal_mode) and no ray tracing
    forms.vis = false;
#elif defined(__ANDROID__)
    forms.vis = false;  // no ray tracing (rt_active.h)
#endif
    return forms;
}

unsigned missing_mod_shader_stages(const std::filesystem::path& sources, const std::vector<std::filesystem::path>& brought,
                                   const std::filesystem::path& output, const ModShaderOptions& options) {
    std::size_t stages = 0u;
    for (const Job& job : plan_build(sources, brought, output, options).jobs) {
        stages += job.forms.size();
    }
    return static_cast<unsigned>(stages);
}

ModShaderBuild build_missing_mod_shaders(const std::filesystem::path& sources, const std::vector<std::filesystem::path>& brought,
                                         const std::filesystem::path& output, const std::function<void(unsigned, unsigned)>& progress,
                                         const ModShaderOptions& options) {
    ModShaderBuild result;
    Plan plan = plan_build(sources, brought, output, options);
    std::vector<Job>& jobs = plan.jobs;
    result.wanted = static_cast<unsigned>(jobs.size());
    fs::path record = output;
    record += ".record";
    std::mutex lock;
    std::vector<Stage> stages = std::move(plan.kept);
    std::map<Program, Failed>& failed = plan.failed;
    std::atomic<std::size_t> next{0u};
    std::atomic<unsigned> done{0u};
    bool unsaved = plan.stale;
    bool new_stages = false;
    auto saved_at = std::chrono::steady_clock::now();
    // Under `lock`. The record is written first: its key says what the file beside it was compiled by.
    const auto save = [&]() {
        std::error_code error;
        const bool recorded = write_whole(record, record_of(plan.key, failed));
        bool written = recorded;
        if (stages.empty()) {
            fs::remove(output, error);
        } else {
            written = recorded && write_whole(output, file_of(stages));
        }
        if (written) {
            unsaved = false;
            result.added = result.added || new_stages;
        }
        saved_at = std::chrono::steady_clock::now();
        return written;
    };
    if (plan.stale) {
        std::error_code error;
        fs::remove(output, error);  // before its record names another key
    }
    const unsigned asked = options.workers != 0u ? options.workers
                                                 : mod_compile_workers(logical_cores(), available_memory(), kModCompilePhone);
    const auto threads = static_cast<unsigned>(std::min<std::size_t>(asked, jobs.size()));
    const auto work = [&]() {
        for (std::size_t at = next.fetch_add(1u); at < jobs.size(); at = next.fetch_add(1u)) {
            const Job& job = jobs[at];
            std::vector<Stage> made;
            Failed why;
            bool good = true;
            for (const Form& form : job.forms) {
                std::string problem;
                bool slow = false;
                std::vector<std::uint8_t> bytes = compile_within(
                    [text = job.text, sources, pixel = job.program.second, defines = *form.defines,
                     bound = form.bound](std::string& words) {
                        return compile_mod_shader_stage(text, sources, pixel, defines, words, bound);
                    },
                    problem, options.limit, &slow);
                if (!bytes.empty()) {
                    made.push_back({job.program.first, form.stored, job.program.second, std::move(bytes)});
                    continue;
                }
                std::string said = first_compile_error(problem);
                const Failure kind = slow ? Failure::slow : said != problem ? Failure::refused : Failure::other;
                if (good) {
                    std::replace(said.begin(), said.end(), '\n', ' ');
                    std::replace(said.begin(), said.end(), '\r', ' ');
                    why = {kind, 0u, said.substr(0u, 400u)};
                    good = false;
                }
                if (slow) {
                    break;  // each further form would take the limit again
                }
            }
            const std::lock_guard<std::mutex> guard(lock);
            new_stages = new_stages || !made.empty();
            result.stages += static_cast<unsigned>(made.size());
            unsaved = unsaved || !made.empty();
            stages.insert(stages.end(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
            if (good) {
                failed.erase(job.program);
                ++result.built;
            } else {
                const auto before = failed.find(job.program);
                why.tries = (before != failed.end() && before->second.why == why.why ? before->second.tries : 0u) + 1u;
                failed[job.program] = std::move(why);
                unsaved = true;
            }
            // Kept as it goes: a phone may end a game that compiles for long.
            if (unsaved && std::chrono::steady_clock::now() - saved_at >= std::chrono::seconds(2)) {
                (void)save();
            }
            const unsigned count = done.fetch_add(1u) + 1u;
            if (progress) {
                progress(count, static_cast<unsigned>(jobs.size()));
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1u; t < threads; ++t) {
        try {
            pool.emplace_back(work);
        } catch (const std::exception&) {
            break;  // the threads there are do it
        }
    }
    work();
    for (std::thread& thread : pool) {
        thread.join();
    }
    bool written = true;
    if (unsaved) {
        written = save();
    }
    result.failed = static_cast<unsigned>(failed.size());
    for (const auto& [program, entry] : failed) {
        result.again += entry.again() ? 1u : 0u;
        if (result.problem.empty()) {
            result.problem = entry.words;
        }
    }
    if (!written) {
        result.problem = "the built shaders could not be written";
        result.again = std::max(result.again, 1u);
        result.failed = std::max(result.failed, 1u);
    }
    return result;
}

}  // namespace galaxy::render
