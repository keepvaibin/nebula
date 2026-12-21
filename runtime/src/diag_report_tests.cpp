// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/benchmark.h"
#include "galaxy/diag_report.h"
#include "galaxy/diag_endpoint.h"

#include <openssl/hpke.h>
#include <zlib.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif

namespace {
namespace diag = galaxy::diag;

void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}

diag::Bytes bytes(std::string_view hex) {
    diag::Bytes out;
    for (std::size_t i = 0; i + 1u < hex.size(); i += 2u) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(std::string(hex.substr(i, 2u)), nullptr, 16)));
    }
    return out;
}
diag::Key key(std::string_view hex) {
    diag::Key k{};
    check(diag::key_from_hex(hex, k), "a key's hex");
    return k;
}
std::string hex_of(const diag::Bytes& b) { return diag::hex(b.data(), b.size()); }
template <std::size_t N>
std::string hex_of(const std::array<std::uint8_t, N>& b) {
    return diag::hex(b.data(), N);
}

// A result as benchmark.cpp writes it (schema 4, from a real run; 4 added the recommendation's predicted_vram_mb and memory_fits, worked out from the run's figures): tools/telemetry/testdata/benchmark.json, which the
// telemetry tool's tests read too. Read by main before the tests run.
std::string kBenchmark;

std::string read_fixture(const char* path = NEBULA_BENCHMARK_FIXTURE) {
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    check(!text.empty(), "a benchmark fixture is readable");
    return text;
}

std::string replaced(std::string_view text, std::string_view from, std::string_view to) {
    std::string out(text);
    const std::size_t at = out.find(from);
    check(at != std::string::npos, "the sample holds the text a test changes");
    out.replace(at, from.size(), to);
    return out;
}

// RFC 7748 6.1 for the public key; RFC 9180 A.2.1 for the HPKE suite the envelope uses (BoringSSL's, from the
// sender's fixed ephemeral key).
void hpke_vector() {
    const diag::Key alice = key("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    check(hex_of(diag::x25519_public(alice)) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a",
          "X25519 public key, RFC 7748 6.1");
    const diag::Key sk_r = key("8057991eef8f1f1af18f4a9491d16a1ce333f695d4db8e38da75975c4478e0fb");
    const diag::Key pk_r = diag::x25519_public(sk_r);
    check(hex_of(pk_r) == "4310ee97d88cc1f088a5576c77ab0cf5c3ac797f3d95139c6c84b5429c59662a", "A.2.1 pkRm");
    const diag::Key sk_e = key("f4ec9b33b792c372c1d2c2063507b684ef925b8c75a42dbcbf57d63ccd381600");
    const diag::Bytes info = bytes("4f6465206f6e2061204772656369616e2055726e");
    const diag::Bytes pt = bytes("4265617574792069732074727574682c20747275746820626561757479"), aad = bytes("436f756e742d30");
    bssl::ScopedEVP_HPKE_CTX sender;
    std::uint8_t enc[EVP_HPKE_MAX_ENC_LENGTH];
    std::size_t enc_size = 0;
    check(EVP_HPKE_CTX_setup_sender_with_seed_for_testing(sender.get(), enc, &enc_size, sizeof(enc),
                                                          EVP_hpke_x25519_hkdf_sha256(), EVP_hpke_hkdf_sha256(),
                                                          EVP_hpke_chacha20_poly1305(), pk_r.data(), pk_r.size(),
                                                          info.data(), info.size(), sk_e.data(), sk_e.size()) == 1 &&
              hex_of(diag::Bytes(enc, enc + enc_size)) == "1afa08d3dec047a643885163f1180476fa7ddb54c6a8029ea33f95796bf2ac4a",
          "A.2.1 enc");
    diag::Bytes ct(pt.size() + EVP_HPKE_CTX_max_overhead(sender.get()));
    std::size_t ct_size = 0;
    check(EVP_HPKE_CTX_seal(sender.get(), ct.data(), &ct_size, ct.size(), pt.data(), pt.size(), aad.data(), aad.size()) == 1,
          "A.2.1 seal");
    ct.resize(ct_size);
    check(hex_of(ct) == "1c5250d8034ec2b784ba2cfd69dbdb8af406cfe3ff938e131f0def8c8b60b4db21993c62ce81883d2dd1b51a28",
          "A.2.1 sequence 0 ciphertext");
}

// The envelope's bytes as diag_report.h gives them, made by hand: open_report opens it, and a hand-made recipient
// opens what seal_report writes. Reports sealed before and after a change of library open the same way.
void envelope_format() {
    const diag::Key sk_r = key("8057991eef8f1f1af18f4a9491d16a1ce333f695d4db8e38da75975c4478e0fb");
    const diag::Key pk_r = diag::x25519_public(sk_r);
    const diag::Key sk_e = key("f4ec9b33b792c372c1d2c2063507b684ef925b8c75a42dbcbf57d63ccd381600");
    const std::string report = "a report, sealed by hand";
    uLongf packed_size = compressBound(static_cast<uLong>(report.size()));
    diag::Bytes packed(packed_size);
    check(compress2(packed.data(), &packed_size, reinterpret_cast<const Bytef*>(report.data()),
                    static_cast<uLong>(report.size()), Z_BEST_COMPRESSION) == Z_OK,
          "zlib");
    packed.resize(packed_size);
    const auto info = reinterpret_cast<const std::uint8_t*>(diag::kHpkeInfo.data());
    bssl::ScopedEVP_HPKE_CTX sender;
    std::uint8_t enc[EVP_HPKE_MAX_ENC_LENGTH];
    std::size_t enc_size = 0;
    check(EVP_HPKE_CTX_setup_sender_with_seed_for_testing(sender.get(), enc, &enc_size, sizeof(enc),
                                                          EVP_hpke_x25519_hkdf_sha256(), EVP_hpke_hkdf_sha256(),
                                                          EVP_hpke_chacha20_poly1305(), pk_r.data(), pk_r.size(), info,
                                                          diag::kHpkeInfo.size(), sk_e.data(), sk_e.size()) == 1 &&
              enc_size == 32u,
          "a hand-made sender");
    diag::Bytes envelope = {'N', 'B', 'D', 'R', 1, 1, 0, 0};
    const auto id = diag::key_id(pk_r);
    envelope.insert(envelope.end(), id.begin(), id.end());
    envelope.insert(envelope.end(), enc, enc + 32);
    check(envelope.size() == diag::kEnvelopeHeader, "the header's size");
    diag::Bytes sealed(packed.size() + EVP_HPKE_CTX_max_overhead(sender.get()));
    std::size_t sealed_size = 0;
    check(EVP_HPKE_CTX_seal(sender.get(), sealed.data(), &sealed_size, sealed.size(), packed.data(), packed.size(),
                            envelope.data(), envelope.size()) == 1,
          "a hand-made seal");
    envelope.insert(envelope.end(), sealed.begin(), sealed.begin() + static_cast<std::ptrdiff_t>(sealed_size));
    std::string opened;
    check(diag::open_report(envelope.data(), envelope.size(), sk_r, opened) == diag::OpenResult::Ok && opened == report,
          "open_report opens an envelope made from the format");

    const diag::Bytes written = diag::seal_report(report, pk_r);
    check(written.size() > diag::kEnvelopeHeader + 16u, "seal_report");
    bssl::ScopedEVP_HPKE_KEY recipient_key;
    bssl::ScopedEVP_HPKE_CTX recipient;
    diag::Bytes plain(written.size());
    std::size_t plain_size = 0;
    check(EVP_HPKE_KEY_init(recipient_key.get(), EVP_hpke_x25519_hkdf_sha256(), sk_r.data(), sk_r.size()) == 1 &&
              EVP_HPKE_CTX_setup_recipient(recipient.get(), recipient_key.get(), EVP_hpke_hkdf_sha256(),
                                           EVP_hpke_chacha20_poly1305(), written.data() + 16, 32u, info,
                                           diag::kHpkeInfo.size()) == 1 &&
              EVP_HPKE_CTX_open(recipient.get(), plain.data(), &plain_size, plain.size(),
                                written.data() + diag::kEnvelopeHeader, written.size() - diag::kEnvelopeHeader,
                                written.data(), diag::kEnvelopeHeader) == 1,
          "a hand-made recipient opens what seal_report writes");
    uLongf inflated_size = static_cast<uLongf>(report.size());
    std::string inflated(report.size(), '\0');
    check(uncompress(reinterpret_cast<Bytef*>(inflated.data()), &inflated_size, plain.data(),
                     static_cast<uLong>(plain_size)) == Z_OK &&
              inflated == report,
          "its content is the report");
}

void envelope() {
    diag::Key secret{};
    check(diag::random_bytes(secret.data(), secret.size()), "the random source");
    const diag::Key public_key = diag::x25519_public(secret);
    const std::string report = diag::make_report(kBenchmark, {"line one", "line \"two\""}, true);
    check(diag::report_error(report).empty(), "the report wrapper passes its schema");
    const diag::Bytes sealed = diag::seal_report(report, public_key);
    check(sealed.size() > diag::kEnvelopeHeader + 16u && std::memcmp(sealed.data(), "NBDR\x01\x01\0\0", 8u) == 0,
          "the header: magic, version 1, zlib, reserved");
    const auto id = diag::key_id(public_key);
    check(std::memcmp(sealed.data() + 8, id.data(), 8u) == 0, "the key id");
    check(sealed.size() < report.size(), "the report is compressed");
    std::string opened;
    check(diag::open_report(sealed.data(), sealed.size(), secret, opened) == diag::OpenResult::Ok && opened == report,
          "seal then open round trip");
    check(diag::seal_report(report, public_key) != sealed, "every seal has its own ephemeral key");
    // Every header byte, every 7th byte of the ciphertext and the whole tag.
    for (std::size_t i = 0; i < sealed.size(); i += i < diag::kEnvelopeHeader || i + 16u >= sealed.size() ? 1u : 7u) {
        diag::Bytes bent = sealed;
        bent[i] ^= 0x40u;
        const diag::OpenResult result = diag::open_report(bent.data(), bent.size(), secret, opened);
        check(result != diag::OpenResult::Ok && opened.empty(), "every changed byte is refused");
    }
    check(diag::open_report(sealed.data(), sealed.size() - 1u, secret, opened) == diag::OpenResult::Tampered,
          "a truncated report is refused");
    check(diag::open_report(sealed.data(), 20u, secret, opened) == diag::OpenResult::NotEnvelope, "a short file is not a report");
    diag::Key other{};
    check(diag::random_bytes(other.data(), other.size()), "the random source");
    check(diag::open_report(sealed.data(), sealed.size(), other, opened) == diag::OpenResult::OtherKey, "a wrong key");
    diag::Bytes forged_id = sealed;
    std::memcpy(forged_id.data() + 8, diag::key_id(diag::x25519_public(other)).data(), 8u);
    check(diag::open_report(forged_id.data(), forged_id.size(), other, opened) == diag::OpenResult::Tampered,
          "a wrong key behind a forged key id still fails the tag");
    check(diag::seal_report(std::string(diag::kReportMax + 1u, ' '), public_key).empty(), "an oversized report is refused");
}

void schema() {
    check(diag::schema_error(kBenchmark).empty(), "the benchmark's own result passes");
    // ST13: a text field's rule on its decoded bytes: printable ASCII only, quotes only in log lines, its size.
    check(diag::text_error("CosmosGardenGalaxy 1.5 ms", 48, false).empty(), "printable ASCII passes");
    check(!diag::text_error(std::string_view("a\x07" "b", 3), 48, false).empty(), "a control byte in a text is refused");
    check(!diag::text_error(std::string_view("a\0b", 3), 48, true).empty(), "a NUL in a text is refused");
    check(!diag::text_error("caf\xC3\xA9", 48, true).empty(), "UTF-8 outside ASCII in a text is refused");
    check(!diag::text_error("\x7F", 48, true).empty(), "DEL in a text is refused");
    check(!diag::text_error("say \"x\"", 48, false).empty() && diag::text_error("say \"x\"", 48, true).empty(),
          "a quote only in a log line");
    check(!diag::text_error(std::string(49, 'a'), 48, false).empty() && diag::text_error(std::string(48, 'a'), 48, false).empty(),
          "a text past its size is refused");
    check(!diag::schema_error(replaced(kBenchmark, "\"mods_loaded\":false", "\"mods_loaded\":false,\"user\":\"x\"")).empty(),
          "an unknown field is refused");
    check(!diag::schema_error(replaced(kBenchmark, "\"stage\":\"CosmosGardenGalaxy\"", "\"stage\":\"CosmosGardenGalaxy\",\"path\":\"C:/x\"")).empty(),
          "an unknown field deep inside is refused");
    // The render thread's time by part (benchmark.h RenderPart), on a slow frame and on a stage: the run's result has
    // both, and passes (above).
    const std::string slow_part = "\"cause\":\"waiting\",\"render_parts\":{";
    check(diag::schema_error(replaced(kBenchmark, slow_part, slow_part + "\"texture create\":21.5,")).empty(),
          "a slow frame's further render part passes");
    check(!diag::schema_error(replaced(kBenchmark, slow_part, slow_part + "\"C:/x\":1,")).empty(),
          "a render part that is not one is refused");
    check(!diag::schema_error(replaced(kBenchmark, slow_part, slow_part + "\"texture create\":\"x\",")).empty(),
          "a render part's time that is no number is refused");
    // What the benchmark writes beside its frame statistics (benchmark.h scene_measures_json, cold_compile_json), as it
    // writes it: the schema takes every field of it, and no field it does not know.
    const std::string measures = [] {
        namespace bench = galaxy::bench;
        double parts[bench::kRenderParts] = {0.1, 0.1, 0.1, 0.1};
        galaxy::render::FrameTable table;
        table.ran.fill(true);
        galaxy::render::AsyncOverlap overlap;
        bench::SceneMeasures m;
        m.breakdown = bench::frame_breakdown(5.0, parts, 4.6, 4.0);
        m.table = &table;
        m.overlap = &overlap;
        m.faults.push_back("no bucket takes the pass \"mystery\"");
        return "\"tracer_passes\":{\"surface\":{\"average\":0.2,\"worst\":0.3}},\"measures\":" + bench::scene_measures_json(m) + ",";
    }();
    const std::string compiled = "\"cold_compile\":" +
                                 galaxy::bench::cold_compile_json(galaxy::bench::cold_compile(
                                     {{"transmit", galaxy::bench::PipelineSet::Tracer, 0, 3'000'000'000, false}})) + ",";
    const std::string peak = "\"gpu_memory_peak_mb\":", limits = "\"limits\":[";
    const std::string measured = diag::schema_error(replaced(kBenchmark, peak, measures + peak));
    check(measured.empty(), ("the scene's measures are in the schema: " + measured).c_str());
    const std::string cold = diag::schema_error(replaced(kBenchmark, limits, compiled + limits));
    check(cold.empty(), ("the cold compile is in the schema: " + cold).c_str());
    check(!diag::schema_error(replaced(kBenchmark, peak, replaced(measures, "\"whole\":", "\"path\":\"C:/x\",\"whole\":") + peak)).empty(),
          "a field beside the measures is refused");
    const std::string stage_part = "\"render_parts\":{\"frame wait\":{";
    check(!diag::schema_error(replaced(kBenchmark, stage_part, stage_part + "\"name\":\"x\",")).empty(),
          "an unknown field in a stage's render part is refused");
    check(!diag::schema_error(replaced(kBenchmark, stage_part, "\"render_parts\":{\"C:/x\":{\"average\":0.1},\"frame wait\":{"))
               .empty(),
          "a stage's render part that is not one is refused");
    check(!diag::schema_error(replaced(kBenchmark, "\"schema\":4", "\"schema\":1")).empty(), "another schema version");
    check(!diag::schema_error(replaced(kBenchmark, "\"logical_cores\":32", "\"logical_cores\":\"32\"")).empty(), "a wrong type");
    check(!diag::schema_error(replaced(kBenchmark, "\"logical_cores\":32", "\"logical_cores\":32.5")).empty(), "a fraction");
    check(!diag::schema_error(replaced(kBenchmark, "\"status\":\"complete\"", "\"status\":\"other\"")).empty(),
          "an unknown status");
    check(!diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"" + std::string(97u, 'a') + "\"")).empty(),
          "a text over its size");
    check(!diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"\\u00e9\"")).empty(),
          "a character outside printable ASCII");
    // A text holds printable ASCII only, whatever the JSON allows: a control character (escaped) or raw UTF-8.
    check(!diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"a\\u0007b\"")).empty(),
          "an escaped control character in a text");
    check(!diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"a\tb\"")).empty() &&
              !diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"a\\tb\"")).empty(),
          "a tab in a text");
    check(!diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"caf\xc3\xa9\"")).empty(),
          "raw UTF-8 in a text");
    check(diag::schema_error(replaced(kBenchmark, "\"failure\":\"\"", "\"failure\":\"device lost ~ (DXGI_ERROR_DEVICE_REMOVED)\"")).empty(),
          "printable ASCII passes");
    check(!diag::schema_error(replaced(kBenchmark, "\"mods_loaded\":false", "\"mods_loaded\":false,\"mods_loaded\":true")).empty(),
          "a duplicate key");
    check(!diag::schema_error(std::string(kBenchmark) + "x").empty(), "trailing bytes");
    check(!diag::schema_error("[1]").empty() && !diag::schema_error("").empty() && !diag::schema_error("{").empty(),
          "not an object");
    check(!diag::schema_error(std::string(64u, '[') + std::string(64u, ']')).empty(), "too deep");
    check(!diag::report_error(diag::make_report(kBenchmark, {std::string(201u, 'a')}, true)).empty(), "a log line over 200");
    check(diag::report_error(diag::make_report(kBenchmark, {}, false)).find("log") == std::string::npos &&
              diag::report_error(diag::make_report(kBenchmark, {}, false)).empty(),
          "a report without a log");
}

// A result of the menu's run as played, with what it says beside the older fields: each field by its own type, and one
// that is not written (an older result's) no fault.
void played_schema() {
    const std::string played = read_fixture(NEBULA_BENCHMARK_PLAYED_FIXTURE);
    const std::string error = diag::schema_error(played);
    check(error.empty(), ("a run as played passes: " + error).c_str());
    const auto refused = [&](std::string_view from, std::string_view to, const char* what) {
        check(!diag::schema_error(replaced(played, from, to)).empty(), what);
    };
    const auto taken = [&](std::string_view from, std::string_view to, const char* what) {
        check(diag::schema_error(replaced(played, from, to)).empty(), what);
    };
    refused("\"test_mode\":\"as_played\"", "\"test_mode\":\"fast\"", "a test mode that is none");
    refused("\"look\":\"ray_traced\"", "\"look\":2", "a look as a number");
    refused("\"look\":\"ray_traced\"", "\"look\":\"C:/x\"", "a look that is none");
    refused("\"render_scale\":100", "\"render_scale\":100000", "a render scale past the most");
    refused("\"render_scale\":100", "\"render_scale\":66.5", "a render scale that is no whole number");
    refused("\"upscaler_chosen\":\"dlss\"", "\"upscaler_chosen\":\"DLSS\"", "an upscaler by another name");
    refused("\"rt_levels\":[3,2,1,4,0,2]", "\"rt_levels\":[3,2,1,4,0]", "five ray tracing levels");
    refused("\"rt_levels\":[3,2,1,4,0,2]", "\"rt_levels\":[3,2,1,4,0,5]", "a level past Ultra");
    refused("\"rt_levels\":[3,2,1,4,0,2]", "\"rt_levels\":[3,2,1,4,0,2,2]", "seven levels");
    refused("\"present_mode\":\"vsync\"", "\"present_mode\":true", "a present mode that is no name");
    refused("\"scene_size\":[1280,720]", "\"scene_size\":[1280]", "half a size");
    refused("\"scene_size\":[1280,720]", "\"scene_size\":[1280,720,1]", "a size of three");
    taken("\"scene_size\":[1280,720]", "\"scene_size\":[]", "no size told");
    refused("\"lowest\":0.75", "\"lowest\":1.5", "a share over the whole");
    refused("\"denoiser\":\"ray reconstruction\"", "\"denoiser\":\"DLSS\"", "a denoiser that is none");
    taken("\"denoiser\":\"ray reconstruction\"", "\"denoiser\":\"metalfx denoised\"", "MetalFX's denoiser by its name");
    refused("\"upscaler\":\"DLSS\"", "\"upscaler\":\"dlss\"", "what upscaled by another name");
    refused("\"limiter_basis\":\"measured\"", "\"limiter_basis\":\"sure\"", "a basis that is none");
    refused("\"simulation\":\"holds\"", "\"simulation\":false", "the simulation as a flag");
    refused("\"frame_limited\":true", "\"frame_limited\":1", "a flag as a number");
    refused("\"one_configuration\":true", "\"one_configuration\":\"yes\"", "a flag as a text");
    refused("\"max_fps\":60", "\"max_fps\":\"60\"", "a limit as a text");
    taken("\"max_fps\":60", "\"max_fps\":null", "an unlimited frame rate");
    refused("\"waits_for_refresh\":true", "\"waits_for_refresh\":true,\"user\":\"x\"", "a field beside what ran");
    taken("\"one_configuration\":true,", "", "a field an older result has not");
    // What a run writes when none of it was told: no picture, no scene drawn.
    const std::size_t at = played.find("\"observed\":{");
    std::size_t end = at, depth = 0u;
    do {
        ++end;
        if (played[end] == '{') ++depth;
        if (played[end] == '}') --depth;
    } while (depth != 0u || played[end] != '}');
    std::string none = played;
    none.replace(at, end + 1u - at, "\"observed\":null");
    check(diag::schema_error(none).empty(), "nothing observed");
}

// What an answer means: only the server's own (204, or 200 with no body) is a sent report.
void answers() {
    check(diag::answered(204, 10u, 0).exit == diag::kOk && diag::answered(204, 10u, -1).exit == diag::kOk, "a 204 is sent");
    check(diag::answered(200, 10u, 0).exit == diag::kOk, "a 200 with no body is sent");
    check(diag::answered(200, 10u, 1834).exit == diag::kNetwork, "a 200 with a page is not sent (a captive portal)");
    check(diag::answered(200, 10u, -1).exit == diag::kNetwork, "a 200 whose body is not known is not sent");
    check(diag::answered(201, 10u, 0).exit == diag::kNetwork, "another 2xx is not sent");
    check(diag::answered(429, 10u, 0).exit == diag::kRefused, "a refusal");
}

void stripping() {
    const std::vector<std::string> names = {"Alice Smith", "ALICE-PC"};
    // release-check: allow (made-up user paths, which the report strips)
    check(diag::strip_log_line("[host:] pak C:\\Users\\Alice Smith\\Games\\game.pak loaded", names) ==
              "[host:] pak <path> loaded",
          "a Windows path with the user name in it");
    // release-check: allow
    check(diag::strip_log_line("open /home/alice/.local/share/Nebula/logs/game.log", {}) == "open <path>",
          "a POSIX path");
    check(diag::strip_log_line("cache=\"D:/Nebula Data/cache\" ok", {}) == "cache=\"<path> <path>\" ok",
          "a quoted path with a space");
    check(diag::strip_log_line("machine ALICE-pc ready, user alice smith", names) == "machine <user> ready, user <user>",
          "names in any case");
    check(diag::strip_log_line("mail alice@example.com from 192.168.1.20", {}) == "mail <email> from <address>",
          "e-mail and IPv4 addresses");
    check(diag::strip_log_line("[benchmark] 3/13 BattleShipGalaxy probe", {}) == "[benchmark] 3/13 BattleShipGalaxy probe",
          "progress counts stay");
    // IPv6: with "::", all eight groups, a dotted tail, a zone, in brackets with a port; hardware (MAC) addresses.
    check(diag::strip_log_line("peer 2001:db8::8a2e:370:7334 up", {}) == "peer <address> up", "an IPv6 address with ::");
    check(diag::strip_log_line("peer 2001:0db8:85a3:0000:0000:8a2e:0370:7334", {}) == "peer <address>",
          "an IPv6 address in full");
    check(diag::strip_log_line("from ::ffff:192.0.2.128 and fe80::1%eth0 and ::1", {}) ==
              "from <address> and <address> and <address>",
          "an IPv4-mapped IPv6 address, a zone and loopback");
    check(diag::strip_log_line("url [2001:db8::1]:8443", {}) == "url [<address>]:8443", "an IPv6 address in brackets");
    check(diag::strip_log_line("nic 3C:52:82:4A:1B:EF and a4-5e-60-e1-2b-3c", {}) == "nic <address> and <address>",  // release-check: allow
          "MAC addresses with colons and with hyphens");
    check(diag::strip_log_line("at 21:17:03 step 12:34:56.789 ns galaxy::render a::b::c 1:2:3:4:5:6:7", {}) ==
              "at 21:17:03 step 12:34:56.789 ns galaxy::render a::b::c 1:2:3:4:5:6:7",
          "times, C++ names and short colon runs stay");
    check(diag::strip_log_line("id 3C:52:82:4A:1B and 3C:52-82:4A:1B:EF", {}) == "id 3C:52:82:4A:1B and 3C:52-82:4A:1B:EF",
          "five pairs, or mixed separators, are no MAC address");
    check(diag::strip_log_line("~/x and \\\\server\\share and file:///c", {}) == "<path> and <path> and <path>",
          "home, UNC and file URLs");
    // Folder names with spaces in them: no word of one is left.
    // release-check: allow
    check(diag::strip_log_line("mod: D:\\Photos of Alice Smith and Bob\\mods\\a.luma not found", {}) == "mod: <path> <path> not found",
          "a Windows folder of many words");
    check(diag::strip_log_line("open /media/usb/Alice Smith passport scans/x.iso failed", {}) == "open <path> <path> failed",
          "a POSIX folder of many words");
    check(diag::strip_log_line("folder \"D:\\Alice's Old Games\" is read-only", {}) == "folder \"<path>\" is read-only",
          "a quoted folder whose last name has many words");
    // release-check: allow
    check(diag::strip_log_line("data in c:/users/alice smith/My Old Games and ready", {"C:\\Users\\Alice Smith\\My Old Games", "Alice Smith"}) ==
              "data in <path> and ready",
          "a known folder, whole, with either slash and in any case");
    check(diag::strip_log_line("from C:\\a b to C:\\c d\\e in 3 s", {}) == "from <path> b to <path> <path> in 3 s",
          "two paths in a line stay two");
    check(diag::strip_log_line(std::string("a\x01\xc3\xa9z"), {}) == "a???z", "non-printable bytes");
    check(diag::strip_log_line(std::string(300u, 'x'), {}).size() == 200u, "the line is cut at 200 bytes");
    std::string log;
    for (int i = 0; i < 300; ++i) log += "line " + std::to_string(i) + " C:\\private\\" + std::to_string(i) + "\r\n";
    const std::vector<std::string> tail = diag::log_tail(log, {});
    check(tail.size() == 200u && tail.front() == "line 100 <path>" && tail.back() == "line 299 <path>",
          "the last 200 lines, stripped");
}

#if defined(_WIN32)
// One loopback HTTP exchange: the request is captured, the answer is `status` with `answer_body`.
struct LoopbackServer {
    SOCKET listener = INVALID_SOCKET;
    unsigned short port = 0;
    std::string request;
    std::thread thread;

    explicit LoopbackServer(int status, std::string answer_body = {}) {
        WSADATA data{};
        check(WSAStartup(MAKEWORD(2, 2), &data) == 0, "winsock");
        listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        check(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && listen(listener, 1) == 0,
              "a loopback listener");
        int size = sizeof(address);
        getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
        port = ntohs(address.sin_port);
        thread = std::thread([this, status, answer_body] {
            const SOCKET client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) return;
            char buffer[4096];
            std::size_t want = std::string::npos;
            for (;;) {
                const int got = recv(client, buffer, sizeof(buffer), 0);
                if (got <= 0) break;
                request.append(buffer, static_cast<std::size_t>(got));
                const std::size_t end = request.find("\r\n\r\n");
                if (end != std::string::npos && want == std::string::npos) {
                    const std::size_t length = request.find("Content-Length: ");
                    want = end + 4u + (length == std::string::npos ? 0u : std::stoul(request.substr(length + 16u)));
                }
                if (want != std::string::npos && request.size() >= want) break;
            }
            const std::string answer = "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Length: " +
                                       std::to_string(answer_body.size()) + "\r\nConnection: close\r\n\r\n" + answer_body;
            send(client, answer.data(), static_cast<int>(answer.size()), 0);
            closesocket(client);
        });
    }
    ~LoopbackServer() {
        closesocket(listener);
        if (thread.joinable()) thread.join();
        WSACleanup();
    }
};

void posting() {
    const diag::Bytes body = {'N', 'B', 'D', 'R', 1, 1, 0, 0, 9, 9};
    {
        LoopbackServer server(204);
        const std::string url = "http://127.0.0.1:" + std::to_string(server.port) + "/v1/report";
        const diag::SendResult result = diag::post_envelope(url, body, true);
        server.thread.join();
        check(result.exit == diag::kOk, "a 204 is a sent report");
        check(server.request.rfind("POST /v1/report HTTP/1.1\r\n", 0) == 0, "one POST to the path");
        check(server.request.find("Content-Type: application/x-nebula-report\r\n") != std::string::npos, "the content type");
        check(server.request.find("Cookie") == std::string::npos, "no cookie");
        check(server.request.size() >= body.size() &&
                  server.request.compare(server.request.size() - body.size(), body.size(),
                                         reinterpret_cast<const char*>(body.data()), body.size()) == 0,
              "the body is the envelope, unchanged");
    }
    {
        LoopbackServer server(429);
        const diag::SendResult result =
            diag::post_envelope("http://127.0.0.1:" + std::to_string(server.port) + "/v1/report", body, true);
        server.thread.join();
        check(result.exit == diag::kRefused && result.line.find("429") != std::string::npos, "a refusal shows its status");
    }
    {
        LoopbackServer server(204);
        const diag::SendResult result =
            diag::post_envelope("http://127.0.0.1:" + std::to_string(server.port) + "/v1/report", body, false);
        check(result.exit == diag::kUsage, "plain http is refused outside the tests");
    }
    {
        // A captive portal: every request answered 200 with its own sign-in page. Not sent.
        LoopbackServer server(200, "<html><head><title>Sign in to Hotel Wi-Fi</title></head><body>...</body></html>");
        const diag::SendResult result =
            diag::post_envelope("http://127.0.0.1:" + std::to_string(server.port) + "/v1/report", body, true);
        server.thread.join();
        check(result.exit == diag::kNetwork && result.status == 200 && result.line.find("sign-in page") != std::string::npos,
              "a 200 with a page (a captive portal) is not a sent report");
    }
    {
        // A proxy that made the server's 204 a 200 with no body: sent.
        LoopbackServer server(200);
        const diag::SendResult result =
            diag::post_envelope("http://127.0.0.1:" + std::to_string(server.port) + "/v1/report", body, true);
        server.thread.join();
        check(result.exit == diag::kOk, "a 200 with no body is a sent report");
    }
    {
        LoopbackServer server(202, "queued");
        const diag::SendResult result =
            diag::post_envelope("http://127.0.0.1:" + std::to_string(server.port) + "/v1/report", body, true);
        server.thread.join();
        check(result.exit == diag::kNetwork, "another 2xx is not the server's answer");
    }
    check(diag::post_envelope("http://example.invalid/v1/report", body, true).exit == diag::kUsage,
          "plain http to anything but loopback is refused");
    check(diag::post_envelope("https://127.0.0.1:1/v1/report", {}, true).exit == diag::kInvalid, "an empty body");
}
#endif

}  // namespace

int main() {
    try {
        kBenchmark = read_fixture();
        hpke_vector();
        envelope_format();
        envelope();
        schema();
        played_schema();
        answers();
        stripping();
#if defined(_WIN32)
        posting();
#endif
        {
            const std::filesystem::path file = std::filesystem::temp_directory_path() / "diag_report_tests_benchmark.json";
            { std::ofstream(file, std::ios::binary) << kBenchmark; }
            std::string preview;
            check(diag::report_preview(file, false, preview).exit == diag::kOk &&
                      preview == diag::make_report(kBenchmark, {}, false),
                  "the preview is the report that would be sealed");
            { std::ofstream(file, std::ios::binary) << replaced(kBenchmark, "\"schema\":4", "\"schema\":4,\"x\":1"); }
            check(diag::report_preview(file, false, preview).exit == diag::kInvalid && preview.empty(),
                  "a refused result has no preview");
            std::filesystem::remove(file);
        }
        // The sources name no endpoint; a developer's build names one in diag_endpoint_local.h (git ignores it).
        if (std::string_view(diag::kEndpoint).empty()) {
            check(!diag::uploads_enabled(), "the sources name no endpoint: uploads are off");
            check(diag::send_report_file("missing.json", false).exit == diag::kDisabled,
                  "--send-report refuses without one");
        } else {
            check(diag::uploads_enabled(), "a named https endpoint with a valid key turns uploads on");
            check(diag::send_report_file("missing.json", false).exit != diag::kOk, "a missing file is not sent");
        }
    } catch (const std::exception& failure) {
        std::cerr << "diag_report: " << failure.what() << '\n';
        return 1;
    }
    std::cout << "diag_report: all checks passed\n";
    return 0;
}
