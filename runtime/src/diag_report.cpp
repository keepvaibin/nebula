// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// diag_report.h: the report's schema, the log tail's stripping, the one HTTPS POST and the host modes.
#include "galaxy/diag_report.h"

#include "galaxy/atomic_file.h"
#include "galaxy/benchmark_stats.h"
#include "galaxy/diag_endpoint.h"
#include "galaxy/strict_json.h"
#include "galaxy/platform_paths.h"
#include "galaxy/render/render_config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <utility>

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#include <shellapi.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#include <jni.h>
#elif defined(NEBULA_UPDATE_CHECK)
#include "update/update_internal.h"
#endif

namespace galaxy::diag {
namespace {

// ---- strict JSON (strict_json.h) ----

using json::Value;

// ---- the schema: the benchmark result (benchmark.cpp write_result, benchmark_recommend.h kResultSchema) ----

using Rule = std::function<std::string(const Value&)>;
struct Field {
    const char* name;
    Rule rule;
};

Rule nullable(Rule rule) {
    return [rule](const Value& v) { return v.type == Value::Null ? std::string() : rule(v); };
}
Rule integer() {
    return [](const Value& v) {
        return v.type == Value::Number && v.integer && v.number >= 0.0 && v.number <= 9007199254740992.0
                   ? std::string()
                   : std::string("not a whole number");
    };
}
// A whole number from `least` to `most`.
Rule whole(double least, double most) {
    return [least, most](const Value& v) {
        if (v.type != Value::Number || !v.integer) return std::string("not a whole number");
        return v.number >= least && v.number <= most ? std::string() : std::string("out of its range");
    };
}
Rule number() {
    return [](const Value& v) { return v.type == Value::Number ? std::string() : std::string("not a number"); };
}
// A number from 0 to 1.
Rule share() {
    return [](const Value& v) {
        return v.type == Value::Number && v.number >= 0.0 && v.number <= 1.0 ? std::string() : std::string("not a share");
    };
}
Rule boolean() {
    return [](const Value& v) { return v.type == Value::Bool ? std::string() : std::string("not true or false"); };
}
// Printable ASCII; quotes and backslashes only where `quotes` (log lines): text_error.
Rule text(std::size_t max, bool quotes = false) {
    return [max, quotes](const Value& v) {
        if (v.type != Value::String) return std::string("not a text");
        return text_error(v.text, max, quotes);
    };
}
Rule one_of(std::initializer_list<const char*> names) {
    std::vector<std::string> allowed(names.begin(), names.end());
    return [allowed](const Value& v) {
        if (v.type == Value::String && std::find(allowed.begin(), allowed.end(), v.text) != allowed.end()) return std::string();
        return std::string("not one of the known values");
    };
}
// One of a setting's names, from the table its file and the benchmark write it from.
template <std::size_t N>
Rule named(const char* const (&names)[N]) {
    std::vector<std::string> allowed(std::begin(names), std::end(names));
    return [allowed](const Value& v) {
        if (v.type == Value::String && std::find(allowed.begin(), allowed.end(), v.text) != allowed.end()) return std::string();
        return std::string("not one of the known values");
    };
}
Rule object(std::vector<Field> fields) {
    return [fields](const Value& v) {
        if (v.type != Value::Object) return std::string("not an object");
        for (const auto& [key, item] : v.fields) {
            const auto field = std::find_if(fields.begin(), fields.end(), [&](const Field& f) { return key == f.name; });
            if (field == fields.end()) return "field \"" + key + "\" is not in the schema";
            if (std::string error = field->rule(item); !error.empty()) return key + ": " + error;
        }
        return std::string();
    };
}
Rule list(Rule item, std::size_t max) {
    return [item, max](const Value& v) {
        if (v.type != Value::Array) return std::string("not a list");
        if (v.items.size() > max) return std::string("too many entries");
        for (std::size_t i = 0; i < v.items.size(); ++i) {
            if (std::string error = item(v.items[i]); !error.empty()) return "[" + std::to_string(i) + "] " + error;
        }
        return std::string();
    };
}
// A list of `count` entries, or of none where `or_none`.
Rule exactly(std::size_t count, Rule item, bool or_none = false) {
    const Rule each = list(std::move(item), count);
    return [count, or_none, each](const Value& v) {
        if (std::string error = each(v); !error.empty()) return error;
        return v.items.size() == count || (or_none && v.items.empty()) ? std::string() : std::string("not its number of entries");
    };
}
// An object whose keys are names (pass names, probe cases): short printable keys, each value by `item`.
Rule names_to(Rule item, std::size_t max) {
    const Rule key_rule = text(48);
    return [item, max, key_rule](const Value& v) {
        if (v.type != Value::Object) return std::string("not an object");
        if (v.fields.size() > max) return std::string("too many entries");
        for (const auto& [key, value] : v.fields) {
            Value name;
            name.type = Value::String;
            name.text = key;
            if (!key_rule(name).empty()) return std::string("a name that is not a short text");
            if (std::string error = item(value); !error.empty()) return key + ": " + error;
        }
        return std::string();
    };
}

std::vector<Field> with(std::vector<Field> a, const std::vector<Field>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

const Rule& benchmark_schema() {
    static const Rule schema = [] {
        // A field a result does not have is one its version of the benchmark did not write: the reader knows nothing of it.
        const Rule n = nullable(number());
        const Rule settings = object({{"internal_height", integer()}, {"aspect_mode", integer()}, {"upscaler", integer()},
                                      {"msaa_samples", integer()}, {"aa", integer()}, {"smaa_quality", integer()},
                                      {"ambient_occlusion", boolean()}, {"ambient_occlusion_ssao", boolean()},
                                      {"enhanced_lighting", boolean()}, {"per_pixel_lighting", boolean()},
                                      {"bloom", integer()}, {"vsync_interval", integer()}, {"max_fps", n},
                                      {"frame_generation", integer()},
                                      {"display_mode", integer()},
                                      {"look", named(render::kLookNames)},
                                      {"render_scale", whole(0.0, render::kRenderScaleMax)},
                                      {"upscaler_chosen", named(render::kUpscalerNames)},
                                      {"temporal_quality", whole(0.0, 100.0)},
                                      {"spatial_quality", whole(0.0, 100.0)},
                                      {"dynamic_resolution", boolean()},
                                      {"hdr", boolean()},
                                      {"anisotropic_filtering", whole(0.0, 16.0)},
                                      {"curved_surfaces", boolean()},
                                      {"sharpness", whole(0.0, 100.0)},
                                      {"present_mode", named(render::kPresentModeNames)},
                                      {"reflex", named(render::kReflexNames)},
                                      {"rt_preset", named(render::kRtPresetNames)},
                                      {"rt_levels", exactly(render::kRtParts, whole(0.0, render::kRtPartLevels - 1u))},
                                      {"rt_denoiser", named(render::kRtDenoiserNames)}});
        // What ran (benchmark.cpp write_observed), null where no picture told.
        const Rule observed = nullable(object(
            {{"scene_size", exactly(2u, whole(1.0, 65535.0), true)},
             {"dynamic_resolution", boolean()},
             {"resolution_share", nullable(object({{"lowest", share()}, {"highest", share()}, {"average", share()}}))},
             {"msaa_samples", whole(0.0, 64.0)},
             {"upscaler", one_of({"none", "FSR 1", "FSR 3.1", "DLSS", "XeSS", "SGSR 2", "MetalFX"})},
             {"ray_tracing", boolean()},
             {"denoiser", one_of({"none", "built-in", "ray reconstruction", "metalfx denoised"})},
             {"frame_generation", boolean()},
             {"hdr", boolean()},
             {"waits_for_refresh", boolean()}}));
        const Rule simulation = named(bench::kSimulationNames);
        const Rule basis = named(bench::kLimiterBasisNames);
        const Rule spread = nullable(object({{"average", n}, {"p99", n}, {"worst", n}}));
        const Rule limiter = one_of({"gpu", "render thread", "game thread", "display", "game frames", "waiting"});
        // benchmark_stats.h: average FPS, the 10%, 1% and 0.1% lows, the frame-time percentiles and the stutters.
        const std::vector<Field> frames = {
            {"frames", integer()},
            {"seconds", n},
            {"average_fps", n},
            {"low_10_fps", n},
            {"low_1_fps", n},
            {"low_01_fps", n},
            {"frame_ms", object({{"average", n}, {"p50", n}, {"p95", n}, {"p99", n}, {"p999", n}, {"worst", n}})},
            {"stutters", integer()},
            {"game_steps", object({{"steps", integer()}, {"average_per_s", n}, {"low_1_per_s", n}, {"worst_ms", n}})},
        };
        // benchmark.h RenderPart: the render thread's time by part.
        const Rule part_name = one_of({"frame wait", "acquire", "submit", "present", "resource free", "texture create",
                                       "texture upload", "texture free", "upload wait", "ring resize", "pacing sleep",
                                       "game wait"});
        const auto parts_to = [part_name](Rule item) {
            return [part_name, item](const Value& v) {
                if (v.type != Value::Object) return std::string("not an object");
                for (const auto& [key, value] : v.fields) {
                    Value name;
                    name.type = Value::String;
                    name.text = key;
                    if (!part_name(name).empty()) return "\"" + key + "\" is not a render part";
                    if (std::string error = item(value); !error.empty()) return key + ": " + error;
                }
                return std::string();
            };
        };
        const Rule slow_frame = object({{"at_s", n}, {"ms", n}, {"gpu_ms", n}, {"render_ms", n}, {"game_ms", n},
                                        {"cause", one_of({"pipeline built", "disc read", "texture made", "gpu",
                                                          "render thread", "game thread", "waiting"})},
                                        {"render_parts", parts_to(number())}});
        // benchmark.h scene_measures_json and cold_compile_json: where the frame went, the twelve buckets
        // (render/gpu_pass_times.h FrameBucket), the compute queue, the memory, and the start's pipelines.
        const Rule measures = object({
            {"missed_pictures", integer()},
            {"missed_steps", integer()},
            {"frame_breakdown", object({{"frame_ms", n}, {"cpu_submit_ms", n}, {"gpu_active_ms", n}, {"gpu_wait_ms", n},
                                        {"present_wait_ms", n}, {"swapchain_acquire_ms", n}, {"pacing_sleep_ms", n},
                                        {"game_wait_ms", n}, {"other_calls_ms", n}, {"render_work_ms", n},
                                        {"unexplained_ms", n}, {"explained", boolean()}})},
            {"gpu_buckets_ms", nullable(object({{"async_simulation", n}, {"visibility", n}, {"top_level", n}, {"surface", n},
                                                {"world_cache", n}, {"direct_light", n}, {"paths", n}, {"water", n},
                                                {"volume", n}, {"finish", n}, {"denoise", n}, {"post", n}, {"untimed", n},
                                                {"frame", n}, {"async", n}}))},
            {"async_overlap", nullable(object({{"graphics_ms", n}, {"async_ms", n}, {"hidden_ms", n}, {"exposed_ms", n},
                                               {"frame_ms", n}, {"efficiency", n}}))},
            {"memory", object({{"dedicated_peak_mb", n}, {"transient_heap_mb", n}, {"transient_unaliased_mb", n},
                               {"transient_saved_mb", n}})},
            {"whole", boolean()},
            {"faults", list(text(160, true), 16)},
        });
        const Rule cold_compile = object({
            {"measured", boolean()}, {"pipelines", integer()}, {"cached", integer()}, {"left_out", integer()},
            {"tracer_pipelines", integer()}, {"max_pipeline_ms", n}, {"max_pipeline", text(160)},
            {"total_cold_compile_ms", n}, {"threads_ms", n}, {"most_pipeline_ms", n}, {"most_total_ms", n},
            {"pipeline_ok", boolean()}, {"total_ok", boolean()}, {"pass", boolean()},
            {"over", list(object({{"name", text(160)}, {"ms", n}}), 32)},
        });
        const Rule scene = object(with(
            {{"stage", text(64)},
             {"scenario", integer()},
             {"grand_stars", integer()},
             {"settings_held", boolean()},
             {"settings_moved", boolean()},
             {"observed", observed},
             {"output", list(integer(), 2)},
             {"output_moved", boolean()},
             {"pixels", n},
             {"load", object({{"ms", n}, {"read_mb", n}, {"pipelines", integer()}, {"textures", integer()}})},
             {"limiter", limiter},
             {"frame_limited", boolean()},
             {"limiter_basis", basis},
             {"simulation", simulation},
             {"gpu_ms", spread},
             {"gpu_passes", names_to(object({{"average", n}, {"p99", n}, {"share", n}}), 32)},
             {"cpu_ms", object({{"game", spread}, {"render", spread}, {"audio", n}})},
             {"work", object({{"draw_items", n}, {"texture_uploads", integer()}, {"texture_mb", n},
                              {"pipelines_built", integer()}, {"read_mb", n}})},
             {"render_parts", parts_to(object({{"average", n}, {"p99", n}, {"worst", n}}))},
             {"tracer_passes", names_to(object({{"average", n}, {"worst", n}}), 72)},
             {"measures", measures},
             {"gpu_memory_peak_mb", integer()},
             {"process_peak_mb", integer()},
             {"process_mb", integer()},
             {"slowest_frames", list(slow_frame, 10)}},
            frames));
        const Rule run = object({
            {"part", one_of({"yours"})},
            {"measured_with", settings},
            {"summary", object(with({{"limiter", limiter}, {"frame_limited", boolean()}, {"limiter_basis", basis},
                                     {"simulation", simulation}, {"display_limited", boolean()}}, frames))},
            {"scenes", list(scene, 16)},
        });
        const Rule probe_run = object({{"case", text(48)}, {"settings_held", boolean()}, {"pixels", n},
                                       {"gpu_ms", spread}, {"average_fps", n}, {"process_mb", integer()}});
        return object({
            {"schema", [](const Value& v) {
                 return v.type == Value::Number && v.integer && v.number == static_cast<double>(bench::kResultSchema)
                            ? std::string()
                            : std::string("not the benchmark's schema");
             }},
            {"app", object({{"version", text(48)}, {"commit", nullable(text(48))}})},
            {"created_utc", text(24)},
            {"status", one_of({"complete", "aborted", "failed"})},
            {"failure", text(96)},
            {"backend", one_of({"d3d12", "d3d11", "vulkan", "metal"})},
            {"device", object({{"gpu", text(96)}, {"vendor_id", integer()}, {"device_id", integer()},
                               {"driver_version", nullable(text(48))}, {"shared_memory", boolean()},
                               {"gpu_budget_mb", integer()}, {"cpu", text(96)}, {"logical_cores", integer()},
                               {"ram_mb", integer()}, {"os", text(96)}, {"output", list(integer(), 2)},
                               {"refresh_hz", n}})},
            {"mods_loaded", boolean()},
            {"test_mode", named(bench::kTestModeNames)},
            {"settings", settings},
            {"cold_compile", cold_compile},
            {"limits", list(text(256), 16)},
            {"runs", list(run, 2)},
            {"probe", object({{"stage", text(64)},
                              {"runs", list(probe_run, 16)},
                              {"fit", object({{"valid", boolean()}, {"fixed_ms", n}, {"ms_per_mpixel", n}})},
                              {"price_ms_per_mpixel", names_to(n, 16)}})},
            {"thermal", nullable(object({{"stage", text(64)}, {"judged", boolean()}, {"gpu_ms_first", n},
                                         {"gpu_ms_last", n}, {"slowdown", n}, {"average_fps_first", n},
                                         {"average_fps_last", n}}))},
            {"recommendation",
             nullable(object({{"budget_ms", n}, {"predicted_ms", n}, {"fits", boolean()}, {"predicted_vram_mb", integer()},
                              {"memory_fits", boolean()}, {"cpu_bound", boolean()},
                              {"cpu_thread", nullable(text(16))}, {"height_left_out", boolean()},
                              {"settings", list(object({{"key", text(32)}, {"current", integer()},
                                                        {"recommended", integer()}}),
                                                16)}}))},
            {"summary", object({{"verdict", one_of({"fits", "cpu_bound", "below_target", "none"})},
                                {"one_configuration", boolean()}, {"simulation", simulation},
                                {"frame_limited", boolean()}, {"limiter_basis", basis},
                                {"average_fps", n}, {"low_10_fps", n}, {"low_1_fps", n}, {"game_steps_per_s", n},
                                {"game_steps_low_1_per_s", n}, {"spare_percent", n},
                                {"limiter", limiter}, {"worst_stage", text(64)}})},
        });
    }();
    return schema;
}

constexpr std::size_t kLogLines = 200;
constexpr std::size_t kLogBytes = 32u * 1024u;
constexpr std::size_t kLogLineBytes = 200;

const Rule& report_schema() {
    static const Rule schema = object({
        {"report", [](const Value& v) {
             return v.type == Value::Number && v.integer && v.number == 1.0 ? std::string() : std::string("not 1");
         }},
        {"benchmark", benchmark_schema()},
        {"log", list(text(kLogLineBytes, true), kLogLines)},
    });
    return schema;
}

std::string validate(std::string_view json, const Rule& schema, std::size_t max_size) {
    if (json.size() > max_size) return "too large";
    Value root;
    if (!json::parse(json, root)) return "not strict JSON";
    if (root.type != Value::Object) return "not an object";
    return schema(root);
}

bool read_file(const std::filesystem::path& path, std::size_t max, std::string& out) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    return !file.bad() && out.size() <= max;
}

// The last `max` bytes of a file (a log can be long).
std::string read_tail(const std::filesystem::path& path, std::size_t max) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return {};
    const std::streamoff size = file.tellg();
    if (size < 0) return {};  // a size it cannot tell: no tail, never a length of -1
    const std::streamoff start = size > static_cast<std::streamoff>(max) ? size - static_cast<std::streamoff>(max) : 0;
    if (!file.seekg(start)) return {};
    std::string out(static_cast<std::size_t>(size - start), '\0');
    file.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(file.gcount()));
    return out;
}

bool write_file(const std::filesystem::path& path, const void* data, std::size_t size) {
    std::filesystem::path part = path;
    part += ".part";
    {
        std::ofstream file(part, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!file) return false;
    }
    std::error_code error;
    io::move_path(part, path, error);
    if (error) std::filesystem::remove(part, error);
    return !error;
}

std::string json_text(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// An environment variable as UTF-8 (empty when unset).
std::string environment(const char* name) {
#if defined(_WIN32)
    const std::wstring wide_name(name, name + std::strlen(name));
    const std::wstring value = windows::environment_text(wide_name.c_str());
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(size, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), size, nullptr, nullptr);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

// The names a log can hold that identify the player or the machine (strip_log_line), Nebula's own folders and the home
// folder first: a folder is taken out whole before a name inside it is.
std::vector<std::string> identifying_names() {
    std::vector<std::string> names;
    const auto add = [&names](std::string name) {
        while (!name.empty() && (name.back() == '/' || name.back() == '\\')) name.pop_back();
        if (name.size() >= 2u && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    };
    const LaunchArgs& launched = launch_args();
    for (const std::filesystem::path& folder : {launched.settings, launched.data, launched.crash_dumps, nebula_data_directory(),
                                                program_directory()}) {
        const std::u8string name = folder.u8string();
        if (name.size() >= 4u) add(std::string(name.begin(), name.end()));  // a drive alone is no name
    }
    for (const char* variable : {"USERPROFILE", "HOME"}) {
        if (const std::string home = environment(variable); home.size() >= 4u) add(home);
    }
    for (const char* variable : {"USERNAME", "USER", "LOGNAME", "COMPUTERNAME", "HOSTNAME"}) {
        add(environment(variable));
    }
    for (const char* variable : {"USERPROFILE", "HOME"}) {
        std::string path = environment(variable);
        while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
        const std::size_t slash = path.find_last_of("/\\");
        add(slash == std::string::npos ? path : path.substr(slash + 1u));
    }
#if !defined(_WIN32)
    char host[256] = {};
    if (gethostname(host, sizeof(host) - 1u) == 0) add(host);
#endif
    return names;
}

// The last run's log: logs/latest.log beside the settings on Windows, <data>/logs/game.log elsewhere.
std::filesystem::path last_log() {
#if defined(_WIN32)
    const std::filesystem::path folder =
        !launch_args().settings.empty() ? launch_args().settings : nebula_data_directory();
    if (folder.empty()) {
        return std::filesystem::path{};
    }
    return folder / "logs" / "latest.log";
#else
    const std::filesystem::path data = nebula_data_directory();
    if (data.empty()) {
        return std::filesystem::path{};
    }
    return data / "logs" / "game.log";
#endif
}

bool build_key(Key& key) { return key_from_hex(kPublicKey, key); }

// ---- the one POST, per platform ----

constexpr char kContentType[] = "application/x-nebula-report";

}  // namespace

// The report server takes a report with 204 and no body (tools/telemetry/worker/worker.mjs answer(204)). A proxy may
// make that a 200 with no body. A 200 with a body is someone else's answer: a hotel's or an airport's sign-in page (a
// captive portal) answers every request with its own HTML, so the report never left the network.
SendResult answered(long status, std::size_t bytes, long long answer_bytes) {
    if (status == 204 || (status == 200 && answer_bytes == 0)) {
        return {kOk, "sent: " + std::to_string(bytes) + " bytes", status};
    }
    if (status >= 200 && status < 300) {
        return {kNetwork,
                "not sent: the network answered in the server's place (HTTP " + std::to_string(status) +
                    (answer_bytes > 0 ? ", a page of " + std::to_string(answer_bytes) + " bytes" : std::string()) +
                    "), perhaps a sign-in page: sign in to the network, then send again",
                status};
    }
    return {kRefused, "the server refused the report (HTTP " + std::to_string(status) + ")", status};
}

namespace {

[[maybe_unused]] bool loopback_http(std::string_view url) { return url.rfind("http://127.0.0.1:", 0) == 0 || url.rfind("http://127.0.0.1/", 0) == 0; }

#if defined(_WIN32)
// WinHTTP's errors a send meets, in words; the number alone for the others.
std::string winhttp_error(DWORD error) {
    const char* said = nullptr;
    switch (error) {
    case ERROR_WINHTTP_TIMEOUT: said = "timed out"; break;
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: said = "the server's name was not found"; break;
    case ERROR_WINHTTP_CANNOT_CONNECT: said = "could not connect"; break;
    case ERROR_WINHTTP_CONNECTION_ERROR: said = "the connection was reset"; break;
    case ERROR_WINHTTP_SECURE_FAILURE: said = "no secure connection could be made"; break;
    default: break;
    }
    std::string text = "error " + std::to_string(error);
    if (said != nullptr) text += std::string(": ") + said;
    return text;
}

SendResult post(std::string_view url, const Bytes& body, bool allow_http) {
    std::wstring wide(url.begin(), url.end());
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256] = {};
    wchar_t path[1024] = {};
    parts.lpszHostName = host;
    parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(wide.c_str(), 0u, 0u, &parts)) return {kUsage, "the endpoint is not a URL"};
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !(allow_http && loopback_http(url))) return {kUsage, "the endpoint is not https"};
    struct Handle {
        HINTERNET h = nullptr;
        ~Handle() {
            if (h != nullptr) WinHttpCloseHandle(h);
        }
    } session, connection, request;
    session.h = WinHttpOpen(L"Nebula", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0u);
    if (session.h == nullptr) return {kNetwork, "no HTTPS client"};
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    WinHttpSetOption(session.h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    // Name resolution, connection, sending and the answer share the 10 seconds.
    WinHttpSetTimeouts(session.h, 2000, 3000, 2500, 2500);
    connection.h = WinHttpConnect(session.h, host, parts.nPort, 0u);
    if (connection.h == nullptr) return {kNetwork, "cannot connect (" + winhttp_error(GetLastError()) + ")"};
    request.h = WinHttpOpenRequest(connection.h, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   secure ? WINHTTP_FLAG_SECURE : 0u);
    if (request.h == nullptr) return {kNetwork, "cannot open the request"};
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
    DWORD no_cookies = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &no_cookies, sizeof(no_cookies));
    const std::wstring headers = L"Content-Type: application/x-nebula-report\r\n";
    if (!WinHttpSendRequest(request.h, headers.c_str(), static_cast<DWORD>(headers.size()),
                            const_cast<std::uint8_t*>(body.data()), static_cast<DWORD>(body.size()),
                            static_cast<DWORD>(body.size()), 0u) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return {kNetwork, "no answer (" + winhttp_error(GetLastError()) + ")"};
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        return {kNetwork, "no status in the answer"};
    }
    // The answer's body, counted (64 KiB at most read): the server's has none (answered).
    long long answer_bytes = 0;
    char sink[4096];
    for (DWORD got = 0; answer_bytes < 65536; answer_bytes += got) {
        if (!WinHttpReadData(request.h, sink, sizeof(sink), &got) || got == 0u) break;
    }
    return answered(static_cast<long>(status), body.size(), answer_bytes);
}
#elif defined(__ANDROID__)
// The platform's own HTTPS stack (java.net.HttpURLConnection) through JNI: its TLS and trust store.
SendResult post(std::string_view url, const Bytes& body, bool allow_http) {
    if (url.rfind("https://", 0) != 0 && !(allow_http && loopback_http(url))) return {kUsage, "the endpoint is not https"};
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (env == nullptr || env->PushLocalFrame(32) != 0) return {kNetwork, "no HTTPS client"};
    // Every call is checked: a pending Java exception ends the send, and no JNI call is made while one is pending. The
    // first one's description (Throwable.toString: its class and message) is the error the send reports.
    std::string problem;
    const auto failed = [env, &problem]() {
        if (!env->ExceptionCheck()) return false;
        jthrowable thrown = env->ExceptionOccurred();
        env->ExceptionClear();
        if (thrown == nullptr || !problem.empty()) return true;
        problem = "an exception";
        jclass type = env->GetObjectClass(thrown);
        const jmethodID describe = type != nullptr ? env->GetMethodID(type, "toString", "()Ljava/lang/String;") : nullptr;
        if (env->ExceptionCheck() || describe == nullptr) {
            env->ExceptionClear();
            return true;
        }
        auto said = static_cast<jstring>(env->CallObjectMethod(thrown, describe));
        if (env->ExceptionCheck() || said == nullptr) {
            env->ExceptionClear();
            return true;
        }
        if (const char* chars = env->GetStringUTFChars(said, nullptr); chars != nullptr) {
            problem.clear();
            for (const char* c = chars; *c != '\0' && problem.size() < 160u; ++c) {
                problem.push_back(*c >= ' ' && *c <= '~' ? *c : '?');
            }
            env->ReleaseStringUTFChars(said, chars);
        }
        return true;
    };
    const auto text = [&](const char* value) {
        jstring s = env->NewStringUTF(value);
        return failed() ? nullptr : s;
    };
    const auto method = [&](jclass type, const char* name, const char* signature) {
        jmethodID id = env->GetMethodID(type, name, signature);
        return failed() ? nullptr : id;
    };
    const auto call = [&](jobject object, jclass type, const char* name, const char* signature, auto... args) {
        const jmethodID id = method(type, name, signature);
        if (id == nullptr) return false;
        env->CallVoidMethod(object, id, args...);
        return !failed();
    };
    SendResult result{kNetwork, "no answer"};
    do {
        jclass url_class = env->FindClass("java/net/URL");
        if (failed() || url_class == nullptr) break;
        jclass http_class = env->FindClass("java/net/HttpURLConnection");
        if (failed() || http_class == nullptr) break;
        jclass stream_class = env->FindClass("java/io/OutputStream");
        if (failed() || stream_class == nullptr) break;
        const std::string url_text(url);
        jstring address = text(url_text.c_str());
        jstring post_method = address != nullptr ? text("POST") : nullptr;
        jstring type_key = post_method != nullptr ? text("Content-Type") : nullptr;
        jstring type_value = type_key != nullptr ? text(kContentType) : nullptr;
        jstring agent_key = type_value != nullptr ? text("User-Agent") : nullptr;
        jstring agent_value = agent_key != nullptr ? text("Nebula") : nullptr;
        if (agent_value == nullptr) break;
        const jmethodID make_url = method(url_class, "<init>", "(Ljava/lang/String;)V");
        if (make_url == nullptr) break;
        jobject url_object = env->NewObject(url_class, make_url, address);
        if (failed() || url_object == nullptr) break;
        const jmethodID open = method(url_class, "openConnection", "()Ljava/net/URLConnection;");
        if (open == nullptr) break;
        jobject connection = env->CallObjectMethod(url_object, open);
        if (failed() || connection == nullptr || !env->IsInstanceOf(connection, http_class)) break;
        constexpr const char* kSetProperty = "(Ljava/lang/String;Ljava/lang/String;)V";
        if (!call(connection, http_class, "setRequestMethod", "(Ljava/lang/String;)V", post_method) ||
            !call(connection, http_class, "setInstanceFollowRedirects", "(Z)V", JNI_FALSE) ||
            !call(connection, http_class, "setUseCaches", "(Z)V", JNI_FALSE) ||
            !call(connection, http_class, "setDoOutput", "(Z)V", JNI_TRUE) ||
            !call(connection, http_class, "setConnectTimeout", "(I)V", static_cast<jint>(5000)) ||
            !call(connection, http_class, "setReadTimeout", "(I)V", static_cast<jint>(5000)) ||
            !call(connection, http_class, "setFixedLengthStreamingMode", "(I)V", static_cast<jint>(body.size())) ||
            !call(connection, http_class, "setRequestProperty", kSetProperty, type_key, type_value) ||
            !call(connection, http_class, "setRequestProperty", kSetProperty, agent_key, agent_value)) {
            break;
        }
        jbyteArray bytes = env->NewByteArray(static_cast<jsize>(body.size()));
        if (failed() || bytes == nullptr) break;
        env->SetByteArrayRegion(bytes, 0, static_cast<jsize>(body.size()), reinterpret_cast<const jbyte*>(body.data()));
        const jmethodID output = method(http_class, "getOutputStream", "()Ljava/io/OutputStream;");
        if (output == nullptr) break;
        jobject stream = env->CallObjectMethod(connection, output);
        if (failed() || stream == nullptr) {
            result.line = "cannot connect";
            if (!problem.empty()) result.line += " (" + problem + ")";
            break;
        }
        const bool written = call(stream, stream_class, "write", "([B)V", bytes);
        const bool closed = call(stream, stream_class, "close", "()V");
        jint status = 0;
        jlong answer_bytes = -1;  // the answer's Content-Length: -1 when it gave none
        if (written && closed) {
            if (const jmethodID code = method(http_class, "getResponseCode", "()I"); code != nullptr) {
                status = env->CallIntMethod(connection, code);
                if (failed()) status = 0;
            }
            if (const jmethodID length = status > 0 ? method(http_class, "getContentLengthLong", "()J") : nullptr; length != nullptr) {
                answer_bytes = env->CallLongMethod(connection, length);
                if (failed()) answer_bytes = -1;
            }
        }
        call(connection, http_class, "disconnect", "()V");
        if (status > 0) result = answered(status, body.size(), static_cast<long long>(answer_bytes));
    } while (false);
    // Ended without an answer at some other call: why, when Java said.
    if (result.exit == kNetwork && result.line == "no answer" && !problem.empty()) result.line += " (" + problem + ")";
    env->PopLocalFrame(nullptr);
    return result;
}
#elif defined(NEBULA_UPDATE_CHECK)
// The update check's transport (update_internal.h): libcurl on Linux, NSURLSession on macOS.
SendResult post(std::string_view url, const Bytes& body, bool allow_http) {
    (void)allow_http;
    if (url.rfind("https://", 0) != 0) return {kUsage, "the endpoint is not https"};
    std::string problem;
    const int status = update::detail::platform_transport().post(std::string(url), kContentType, body, 10000, problem);
    if (status <= 0) return {kNetwork, problem.empty() ? std::string("no answer") : "no answer (" + problem + ")"};
    return answered(status, body.size(), -1);  // the transport gives no body: only the server's 204 counts
}
#else
SendResult post(std::string_view, const Bytes&, bool) { return {kNetwork, "no HTTPS client in this build"}; }
#endif

const char* open_result_text(OpenResult result) {
    switch (result) {
        case OpenResult::Ok: return "opened";
        case OpenResult::NotEnvelope: return "not a Nebula report";
        case OpenResult::OtherKey: return "sealed to another key";
        case OpenResult::Tampered: return "changed after sealing, or a forged report";
        case OpenResult::BadContent: return "its content does not decompress";
    }
    return "?";
}

int print(int code, const std::string& line) {
    std::fprintf(code == kOk ? stdout : stderr, "[diag] %s\n", line.c_str());
    std::fflush(code == kOk ? stdout : stderr);
    return code;
}

}  // namespace

std::string hex(const std::uint8_t* data, std::size_t size) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2u);
    for (std::size_t i = 0; i < size; ++i) {
        out.push_back(kDigits[data[i] >> 4u]);
        out.push_back(kDigits[data[i] & 15u]);
    }
    return out;
}

bool key_from_hex(std::string_view text, Key& key) {
    if (text.size() != 64u) return false;
    std::uint8_t any = 0;
    for (std::size_t i = 0; i < 32u; ++i) {
        unsigned byte = 0;
        for (std::size_t k = 0; k < 2u; ++k) {
            const char c = text[2u * i + k];
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (digit < 0) return false;
            byte = byte * 16u + static_cast<unsigned>(digit);
        }
        key[i] = static_cast<std::uint8_t>(byte);
        any |= key[i];
    }
    return any != 0u;
}

std::string text_error(std::string_view text, std::size_t max, bool quotes) {
    if (text.size() > max) return "text too long";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20u || byte > 0x7Eu) return "a byte outside printable ASCII in a text";
        if (!quotes && (c == '"' || c == '\\')) return "a quote in a text";
    }
    return std::string();
}

std::string schema_error(std::string_view benchmark_json) {
    return validate(benchmark_json, benchmark_schema(), kEnvelopeMax);
}

std::string report_error(std::string_view report_json) { return validate(report_json, report_schema(), kReportMax); }

std::string make_report(std::string_view benchmark_json, const std::vector<std::string>& log_lines, bool with_log) {
    while (!benchmark_json.empty() && std::isspace(static_cast<unsigned char>(benchmark_json.back()))) {
        benchmark_json.remove_suffix(1u);
    }
    while (!benchmark_json.empty() && std::isspace(static_cast<unsigned char>(benchmark_json.front()))) {
        benchmark_json.remove_prefix(1u);
    }
    std::string out = "{\"report\":1,\"benchmark\":";
    out += benchmark_json;
    if (with_log) {
        out += ",\"log\":[";
        for (std::size_t i = 0; i < log_lines.size(); ++i) {
            if (i != 0u) out += ',';
            out += json_text(log_lines[i]);
        }
        out += ']';
    }
    out += '}';
    return out;
}

namespace {

bool hex_digit(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

// An IPv6 address: groups of one to four hex digits split by ':', with "::" for a run of zero groups or all eight
// groups; its last 32 bits may be dotted (::ffff:192.0.2.1), and a zone may follow '%' (fe80::1%eth0). A time
// (12:34:56) has neither "::" nor eight groups.
bool ipv6_address(std::string_view token) {
    if (const std::size_t zone = token.find('%'); zone != std::string_view::npos) token = token.substr(0, zone);
    if (std::count(token.begin(), token.end(), ':') < 2) return false;
    std::size_t groups = 0u;
    // The dotted last 32 bits count as two groups.
    if (const std::size_t last = token.rfind(':'); std::count(token.begin() + static_cast<std::ptrdiff_t>(last), token.end(), '.') == 3) {
        const std::string_view dotted = token.substr(last + 1u);
        if (dotted.size() < 7u ||
            !std::all_of(dotted.begin(), dotted.end(), [](char c) { return c == '.' || std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
            return false;
        }
        groups = 2u;
        token = token.substr(0, last + 1u);
        if (token.size() >= 2u && token.substr(token.size() - 2u) == "::") {
            // "::ffff:" kept whole below; a single ':' before the dotted part is a separator.
        } else {
            token.remove_suffix(1u);
        }
    }
    const std::size_t gap = token.find("::");
    if (gap != std::string_view::npos && token.find("::", gap + 1u) != std::string_view::npos) return false;
    // Each side of the gap (or the whole): groups of one to four hex digits split by single colons.
    const auto side = [&groups](std::string_view part) {
        if (part.empty()) return true;
        for (std::size_t at = 0u;;) {
            const std::size_t end = std::min(part.find(':', at), part.size());
            const std::string_view group = part.substr(at, end - at);
            if (group.empty() || group.size() > 4u || !std::all_of(group.begin(), group.end(), hex_digit)) return false;
            ++groups;
            if (end == part.size()) return true;
            at = end + 1u;
        }
    };
    if (gap == std::string_view::npos) return side(token) && groups == 8u;
    return side(token.substr(0, gap)) && side(token.substr(gap + 2u)) && groups < 8u;
}

// A hardware (MAC) address: six pairs of hex digits split by one kind of separator, ':' or '-'.
bool hardware_address(std::string_view token) {
    if (token.size() != 17u || (token[2] != ':' && token[2] != '-')) return false;
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (i % 3u == 2u ? token[i] != token[2] : !hex_digit(token[i])) return false;
    }
    return true;
}

}  // namespace

// Known folders are replaced first, whole, by <path>, then user and computer names by <user>: anywhere, in any case (so a
// name with a space inside a path leaves the path one token). Then a token (a run between spaces, quotes, brackets, commas, semicolons, '=' and '|')
// becomes <path> when it holds a backslash, or a slash and any letter, or starts with '~' or a drive letter and
// colon; <email> when it holds '@' with a dot after it; <address> when it is four dot-separated numbers, an IPv6
// address or a hardware (MAC) address. Characters
// outside printable ASCII become '?' first; the line is cut at 200 bytes last.
std::string strip_log_line(std::string_view line, const std::vector<std::string>& names) {
    // A name outside ASCII (UTF-8) is matched byte for byte after the same mapping to '?'.
    const auto printable = [](std::string_view in) {
        std::string out;
        for (const char c : in) {
            out.push_back(static_cast<unsigned char>(c) >= 0x20u && static_cast<unsigned char>(c) < 0x7fu ? c : '?');
        }
        return out;
    };
    std::string text = printable(line);
    const auto compared = [](std::string in) {  // any case, either kind of slash
        in = lower(std::move(in));
        std::replace(in.begin(), in.end(), '\\', '/');
        return in;
    };
    std::string folded = compared(text);
    for (const std::string& name : names) {
        const std::string needle = compared(printable(name));
        if (needle.size() < 2u) continue;
        const char* const put = needle.find('/') != std::string::npos ? "<path>" : "<user>";
        for (std::size_t at = folded.find(needle); at != std::string::npos; at = folded.find(needle, at + 6u)) {
            text.replace(at, needle.size(), put);
            folded.replace(at, needle.size(), put);
        }
    }
    const auto delimiter = [](char c) { return c != '\0' && std::strchr(" \t\"'`()[]{},;=|", c) != nullptr; };
    // A folder's name may hold spaces, so a path's last part seen is not its end: words after a path are its own while its
    // quotes are open, or while a later word before the next absolute path still holds a separator. Such words are dropped.
    const auto absolute = [](std::string_view token) {
        return token.starts_with("<path>") || token.front() == '/' || token.front() == '\\' || token.front() == '~' || token.find("://") != std::string_view::npos ||
               (token.size() >= 2u && std::isalpha(static_cast<unsigned char>(token[0])) && token[1] == ':');
    };
    const auto path_goes_on = [&](std::size_t from) {
        for (std::size_t at = from; at < text.size();) {
            if (delimiter(text[at])) {
                if (text[at] != ' ') return false;
                ++at;
                continue;
            }
            std::size_t end = at;
            while (end < text.size() && !delimiter(text[end])) ++end;
            const std::string_view token(text.data() + at, end - at);
            if (absolute(token)) return false;
            if (token.find('\\') != std::string_view::npos) return true;
            if (token.find('/') != std::string_view::npos &&
                std::any_of(token.begin(), token.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; })) {
                return true;
            }
            at = end;
        }
        return false;
    };
    std::string out;
    std::size_t i = 0;
    char quote = '\0';       // the quote mark open now
    bool in_path = false;    // an absolute path began, and only spaces came since
    while (i < text.size()) {
        if (delimiter(text[i])) {
            if (text[i] == '"' || (quote == '\0' ? text[i] == '\'' && (i == 0u || delimiter(text[i - 1u])) : text[i] == quote)) {
                quote = quote == '\0' ? text[i] : quote == text[i] ? '\0' : quote;
                in_path = false;
            } else if (text[i] != ' ' && quote == '\0') {
                in_path = false;
            } else if (text[i] != ' ' && in_path) {
                ++i;  // a mark inside a quoted folder's name
                continue;
            }
            out.push_back(text[i++]);
            continue;
        }
        std::size_t end = i;
        while (end < text.size() && !delimiter(text[end])) ++end;
        const std::string_view token(text.data() + i, end - i);
        const bool letters = std::any_of(token.begin(), token.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; });
        const bool path = token.find('\\') != std::string_view::npos ||
                          (token.find('/') != std::string_view::npos && letters) || token.front() == '~' ||
                          (token.size() >= 2u && std::isalpha(static_cast<unsigned char>(token[0])) && token[1] == ':' &&
                           (token.size() == 2u || token[2] == '/' || token[2] == '\\'));
        const std::size_t at = token.find('@');
        const bool email = at != std::string_view::npos && token.find('.', at) != std::string_view::npos;
        const bool address = std::count(token.begin(), token.end(), '.') == 3 &&
                             std::all_of(token.begin(), token.end(), [](char c) { return c == '.' || std::isdigit(static_cast<unsigned char>(c)); });
        const bool network_address = address || ipv6_address(token) || hardware_address(token);
        if (!path && in_path && (quote != '\0' || path_goes_on(end))) {
            // One space is left between what stands around it.
            if (!out.empty() && out.back() == ' ') out.pop_back();
        } else if (path) {
            in_path = in_path || absolute(token);
            out += "<path>";
        } else {
            in_path = false;
            if (email) {
                out += "<email>";
            } else if (network_address) {
                out += "<address>";
            } else {
                out.append(token);
            }
        }
        i = end;
    }
    if (out.size() > kLogLineBytes) out.resize(kLogLineBytes);
    return out;
}

std::vector<std::string> log_tail(const std::string& text, const std::vector<std::string>& names) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string_view line(text.data() + start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1u);
        lines.push_back(line);
        start = end + 1u;
    }
    const std::size_t first = lines.size() > kLogLines ? lines.size() - kLogLines : 0u;
    std::vector<std::string> out;
    std::size_t bytes = 0;
    for (std::size_t i = first; i < lines.size(); ++i) {
        out.push_back(strip_log_line(lines[i], names));
        bytes += out.back().size() + 3u;
    }
    std::size_t drop = 0;
    while (bytes > kLogBytes && drop < out.size()) bytes -= out[drop++].size() + 3u;
    out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(drop));
    return out;
}

bool uploads_enabled() {
    Key key{};
    return std::string_view(kEndpoint).rfind("https://", 0) == 0 && build_key(key);
}

SendResult post_envelope(std::string_view url, const Bytes& body, bool allow_loopback_http) {
    if (body.empty() || body.size() > kEnvelopeMax) return {kInvalid, "the sealed report is empty or too large"};
    return post(url, body, allow_loopback_http);
}

namespace {

// The report a file makes, sealed to `key`; the error line when it cannot.
SendResult seal_file(const std::filesystem::path& file, bool with_log, const Key& key, Bytes& envelope) {
    std::string report;
    if (SendResult built = report_preview(file, with_log, report); built.exit != kOk) return built;
    envelope = seal_report(report, key);
    if (envelope.empty()) return {kInvalid, "the report could not be sealed"};
    return {kOk, std::string()};
}

std::filesystem::path sent_marker(const std::filesystem::path& file) {
    std::filesystem::path marker = file;
    marker += ".sent";
    return marker;
}

}  // namespace

SendResult report_preview(const std::filesystem::path& file, bool with_log, std::string& report) {
    report.clear();
    std::string benchmark;
    if (!read_file(file, kEnvelopeMax, benchmark)) return {kInvalid, "the benchmark result cannot be read"};
    if (std::string error = schema_error(benchmark); !error.empty()) {
        return {kInvalid, "refused: the benchmark result does not match its schema (" + error + ")"};
    }
    std::vector<std::string> lines;
    if (with_log) {
        const std::filesystem::path log = last_log();
        if (!log.empty()) lines = log_tail(read_tail(log, 256u * 1024u), identifying_names());
    }
    std::string built = make_report(benchmark, lines, with_log);
    if (std::string error = report_error(built); !error.empty()) return {kInvalid, "refused: " + error};
    report = std::move(built);
    return {kOk, std::string()};
}

SendResult send_report_file(const std::filesystem::path& file, bool with_log) {
    Key key{};
    if (!uploads_enabled() || !build_key(key)) return {kDisabled, "uploads are off in this build"};
    std::error_code error;
    if (std::filesystem::exists(sent_marker(file), error)) return {kAlreadySent, "this report was sent before"};
    Bytes envelope;
    if (SendResult sealed = seal_file(file, with_log, key, envelope); sealed.exit != kOk) return sealed;
    SendResult result = post_envelope(kEndpoint, envelope);
    if (result.exit == kOk) write_file(sent_marker(file), "", 0u);
    return result;
}

bool is_command_mode(std::string_view mode) noexcept {
    return mode == "--send-report" || mode == "--save-sealed" || mode == "--report-enabled" || mode == "--open-report" ||
           mode == "--report-keygen";
}

int run_command_line(int argc, char** argv) {
    if (argc < 2 || !is_command_mode(argv[1])) return -1;
#if defined(_WIN32)
    int wide_count = 0;
    LPWSTR* const wide = CommandLineToArgvW(GetCommandLineW(), &wide_count);
#endif
    const auto path_at = [&](int index) {
#if defined(_WIN32)
        if (wide != nullptr && index < wide_count) return std::filesystem::path(wide[index]);
#endif
        return std::filesystem::path(argv[index]);
    };
    std::filesystem::path report, sealed_out, opened, key_file, keygen;
    std::string public_key;
    bool with_log = false, enabled_query = false, preview = false, usage = (argc - 1) % 2 != 0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string_view key = argv[i];
        if (key == "--send-report") {
            report = path_at(i + 1);
        } else if (key == "--preview") {
            preview = std::strcmp(argv[i + 1], "1") == 0;
        } else if (key == "--with-log") {
            with_log = std::strcmp(argv[i + 1], "1") == 0;
        } else if (key == "--save-sealed") {
            sealed_out = path_at(i + 1);
        } else if (key == "--public-key") {
            public_key = argv[i + 1];
        } else if (key == "--report-enabled") {
            enabled_query = true;
        } else if (key == "--open-report") {
            opened = path_at(i + 1);
        } else if (key == "--key") {
            key_file = path_at(i + 1);
        } else if (key == "--report-keygen") {
            keygen = path_at(i + 1);
        } else if (key != "--data" && key != "--settings") {  // read by read_launch_args: the log's folder
            usage = true;
        }
    }
#if defined(_WIN32)
    if (wide != nullptr) LocalFree(wide);
#endif
    if (usage) {
        return print(kUsage, "usage: --send-report <benchmark.json> [--with-log 1] [--preview 1 | --save-sealed <out> [--public-key <hex>]]"
                             " | --report-enabled 1 | --open-report <file> --key <private key file>"
                             " | --report-keygen <folder>");
    }
    if (enabled_query) {
        return uploads_enabled() ? print(kOk, "uploads on") : print(kDisabled, "uploads are off in this build");
    }
    if (!keygen.empty()) {
        Key secret{};
        if (!random_bytes(secret.data(), secret.size())) return print(kWrite, "the system's random source failed");
        const std::filesystem::path file = keygen / "nebula-diag-private.key";
        const std::string text = "nebula-diag-private-key-v1\n" + hex(secret.data(), secret.size()) + "\n";
        std::error_code error;
        std::filesystem::create_directories(keygen, error);
        if (std::filesystem::exists(file, error)) return print(kWrite, "a private key is already there: not replaced");
#if defined(_WIN32)
        if (!write_file(file, text.data(), text.size())) return print(kWrite, "the private key cannot be written");
#else
        const std::string native = file.native();
        const int fd = ::open(native.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        const bool written = fd >= 0 && ::write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
        if (fd >= 0) ::close(fd);
        if (!written) return print(kWrite, "the private key cannot be written");
#endif
        const Key public_half = x25519_public(secret);
        const auto id = key_id(public_half);
        std::printf("public key: %s\nkey id: %s\n", hex(public_half.data(), 32u).c_str(), hex(id.data(), 8u).c_str());
        std::printf("runtime/include/galaxy/diag_endpoint_local.h: kPublicKey[] =\"%s\";\n", hex(public_half.data(), 32u).c_str());
        const std::u8string shown = file.u8string();
        std::printf("private key: %s\nKeep the private key offline and backed up; never commit or share it.\n",
                    reinterpret_cast<const char*>(shown.c_str()));
        std::fflush(stdout);
        return kOk;
    }
    if (!opened.empty()) {
        std::string key_text;
        Key secret{};
        if (key_file.empty() || !read_file(key_file, 4096u, key_text) ||
            key_text.rfind("nebula-diag-private-key-v1\n", 0) != 0 || !key_from_hex(key_text.substr(27u, 64u), secret)) {
            return print(kUsage, "--open-report needs --key <private key file from --report-keygen>");
        }
        std::string envelope;
        if (!read_file(opened, kEnvelopeMax, envelope)) return print(kNotOpened, "not a Nebula report (unreadable or too large)");
        std::string plain;
        const OpenResult result =
            open_report(reinterpret_cast<const std::uint8_t*>(envelope.data()), envelope.size(), secret, plain);
        if (result != OpenResult::Ok) return print(kNotOpened, open_result_text(result));
        if (std::string error = report_error(plain); !error.empty()) {
            return print(kInvalid, "opened, but its report does not match the schema (" + error + ")");
        }
        std::fwrite(plain.data(), 1u, plain.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        return kOk;
    }
    if (report.empty()) return print(kUsage, "--send-report <benchmark.json> names the benchmark result");
    if (preview) {
        std::string text;
        if (SendResult built = report_preview(report, with_log, text); built.exit != kOk) return print(built.exit, built.line);
        std::fwrite(text.data(), 1u, text.size(), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
        return kOk;
    }
    if (!sealed_out.empty()) {
        Key key{};
        if (!(public_key.empty() ? build_key(key) : key_from_hex(public_key, key))) {
            return print(kDisabled, "no public key: this build has none and --public-key is not given");
        }
        Bytes envelope;
        if (SendResult sealed = seal_file(report, with_log, key, envelope); sealed.exit != kOk) {
            return print(sealed.exit, sealed.line);
        }
        if (!write_file(sealed_out, envelope.data(), envelope.size())) return print(kWrite, "the sealed report cannot be written");
        return print(kOk, "sealed: " + std::to_string(envelope.size()) + " bytes");
    }
    if (!public_key.empty()) return print(kUsage, "--public-key is for --save-sealed only");
    const SendResult result = send_report_file(report, with_log);
    return print(result.exit, result.line);
}

}  // namespace galaxy::diag
