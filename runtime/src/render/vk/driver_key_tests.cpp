// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The Vulkan driver key (device_quirks_vk.h), which names the Vulkan pipeline cache file: one file per device, driver
// build and pipeline cache UUID.
#include "attachment_usage_vk.h"
#include "barriers_vk.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/vk/device_quirks_vk.h"
#include "galaxy/render/vk/gpu_fault_watch.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>

namespace {

using galaxy::render::vk::DeviceIdentity;
using galaxy::render::vk::DriverKind;
using galaxy::render::vk::DriverVersion;
using galaxy::render::vk::driver_key;
using galaxy::render::vk::quirks_for;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

DeviceIdentity identity(std::uint32_t vendor, std::uint32_t device, std::uint32_t driver, std::uint32_t uuid_seed) {
    DeviceIdentity id;
    id.vendor_id = vendor;
    id.device_id = device;
    id.raw_driver_version = driver;
    for (std::size_t i = 0u; i < id.pipeline_cache_uuid.size(); ++i) {
        id.pipeline_cache_uuid[i] = static_cast<std::uint8_t>(uuid_seed + static_cast<std::uint32_t>(i));
    }
    return id;
}

bool the_key_holds_every_part() {
    const std::string key = driver_key(identity(0x10DEu, 0x2684u, 0x1234u, 1u));
    return expect(key == "10de-00002684-00001234-0102030405060708090a0b0c0d0e0f10", "vendor, device, driver build and cache UUID");
}

bool different_devices_and_drivers_have_different_keys() {
    bool ok = true;
    std::set<std::string> keys;
    for (const std::uint32_t vendor : {0x10DEu, 0x5143u}) {
        for (const std::uint32_t device : {0x1u, 0x2u}) {
            for (const std::uint32_t driver : {10u, 11u}) {
                for (const std::uint32_t seed : {1u, 2u}) {
                    keys.insert(driver_key(identity(vendor, device, driver, seed)));
                }
            }
        }
    }
    ok &= expect(keys.size() == 16u, "each vendor, device, driver build and UUID has its own key");
    ok &= expect(driver_key(identity(1u, 2u, 3u, 4u)) == driver_key(identity(1u, 2u, 3u, 4u)), "the same device has the same key");
    return ok;
}

bool the_key_is_safe_in_a_file_name() {
    const std::string key = driver_key(identity(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xF0u));
    return expect(key.find_first_not_of("0123456789abcdef-") == std::string::npos, "lower-case hex and dashes only");
}

}  // namespace

// The workaround table (quirks_for) by driver and version: each mobile driver's, and none on desktop drivers.
bool quirks_follow_the_driver() {
    const auto with = [](DriverKind kind, std::uint32_t major, std::uint32_t minor, std::uint32_t patch) {
        DeviceIdentity id;
        id.driver = kind;
        id.driver_version = {major, minor, patch};
        return quirks_for(id);
    };
    bool ok = true;
    const auto old_adreno = with(DriverKind::QualcommProprietary, 512u, 700u, 0u);
    ok &= expect(old_adreno.clear_with_draw && old_adreno.coherent_readback && old_adreno.depth_d24 &&
                     !old_adreno.clear_by_command,
                 "Qualcomm before 512.762.12: drawn clears, coherent readback, D24S8");
    const auto new_adreno = with(DriverKind::QualcommProprietary, 512u, 762u, 12u);
    ok &= expect(!new_adreno.clear_with_draw && new_adreno.depth_d24, "Qualcomm 512.762.12: vkCmdClearAttachments again");
    const auto mali = with(DriverKind::ArmProprietary, 47u, 0u, 0u);
    ok &= expect(mali.coherent_readback && !mali.clear_with_draw && !mali.depth_d24, "ARM: coherent readback only");
    const auto powervr = with(DriverKind::ImaginationProprietary, 1u, 0u, 0u);
    ok &= expect(powervr.clear_by_command && !powervr.coherent_readback, "Imagination: clears by command");
    for (const DriverKind desktop : {DriverKind::NvidiaProprietary, DriverKind::AmdProprietary, DriverKind::IntelProprietary,
                                     DriverKind::MesaTurnip, DriverKind::SwiftShader}) {
        const auto q = with(desktop, 1u, 0u, 0u);
        ok &= expect(!q.clear_with_draw && !q.coherent_readback && !q.clear_by_command && !q.depth_d24,
                     "no workaround on another driver");
    }
    // SwiftShader reads an image array to its layout's bound at each draw (N-1075): bound tables there, and only there.
    ok &= expect(with(DriverKind::SwiftShader, 5u, 0u, 0u).bound_tables, "SwiftShader: bound tables");
    ok &= expect(galaxy::render::vk::describe(with(DriverKind::SwiftShader, 5u, 0u, 0u)).find("bound-tables") != std::string::npos,
                 "the log names the bound tables");
    for (const DriverKind other : {DriverKind::NvidiaProprietary, DriverKind::AmdProprietary, DriverKind::IntelProprietary,
                                   DriverKind::MesaTurnip, DriverKind::MesaOther, DriverKind::QualcommProprietary,
                                   DriverKind::ArmProprietary, DriverKind::MoltenVK, DriverKind::Unknown}) {
        ok &= expect(!with(other, 1u, 0u, 0u).bound_tables, "every other driver keeps the image array");
    }
    return ok;
}

// Intel's own driver on Windows is given no graphics pipeline libraries, at any version; every other driver, and Intel's on
// Linux (Mesa), keeps what it reports.
bool intel_on_windows_has_no_pipeline_libraries() {
    const auto with = [](DriverKind kind, DriverVersion version, bool windows) {
        DeviceIdentity id;
        id.driver = kind;
        id.driver_version = version;
        return quirks_for(id, windows);
    };
    bool ok = true;
    for (const DriverVersion version : {DriverVersion{101u, 5000u, 0u}, DriverVersion{101u, 9261u, 0u}, DriverVersion{102u, 0u, 0u}}) {
        ok &= expect(with(DriverKind::IntelProprietary, version, true).no_pipeline_libraries, "Intel on Windows: no pipeline libraries");
        ok &= expect(!with(DriverKind::IntelProprietary, version, false).no_pipeline_libraries, "only on Windows");
    }
    for (const DriverKind other : {DriverKind::NvidiaProprietary, DriverKind::AmdProprietary, DriverKind::MesaOther,
                                   DriverKind::MesaTurnip, DriverKind::QualcommProprietary, DriverKind::ArmProprietary,
                                   DriverKind::SwiftShader, DriverKind::MoltenVK, DriverKind::Unknown}) {
        ok &= expect(!with(other, {101u, 9261u, 0u}, true).no_pipeline_libraries && !with(other, {101u, 9261u, 0u}, false).no_pipeline_libraries,
                     "every other driver keeps its pipeline libraries, on either system");
    }
    ok &= expect(galaxy::render::vk::describe(with(DriverKind::IntelProprietary, {101u, 9261u, 0u}, true)).find("no-pipeline-libraries") !=
                     std::string::npos,
                 "the log names the workaround");
    return ok;
}

// NVIDIA's own driver outside Windows is not asked for present wait at any version, 620.85.02 (the version run both ways,
// P-344) and later included: the table says so there, and not on Windows or for any other driver.
bool nvidia_on_linux_has_no_present_wait() {
    const auto with = [](DriverKind kind, DriverVersion version, bool windows) {
        DeviceIdentity id;
        id.driver = kind;
        id.driver_version = version;
        return quirks_for(id, windows);
    };
    bool ok = true;
    for (const DriverVersion version : {DriverVersion{535u, 0u, 0u}, DriverVersion{570u, 133u, 7u}, DriverVersion{590u, 48u, 1u},
                                        DriverVersion{595u, 71u, 0u}, DriverVersion{610u, 43u, 0u}, DriverVersion{620u, 84u, 9u},
                                        DriverVersion{620u, 85u, 1u}}) {
        ok &= expect(with(DriverKind::NvidiaProprietary, version, false).no_present_wait, "NVIDIA on Linux: no present wait");
        ok &= expect(!with(DriverKind::NvidiaProprietary, version, true).no_present_wait, "NVIDIA on Windows keeps present wait");
    }
    for (const DriverVersion version : {DriverVersion{620u, 85u, 2u}, DriverVersion{620u, 90u, 0u}, DriverVersion{625u, 0u, 0u}}) {
        ok &= expect(with(DriverKind::NvidiaProprietary, version, false).no_present_wait,
                     "NVIDIA on Linux from 620.85.02 too: its present wait under X11 is no display clock");
        ok &= expect(!with(DriverKind::NvidiaProprietary, version, true).no_present_wait, "NVIDIA on Windows keeps present wait");
    }
    for (const DriverKind other : {DriverKind::AmdProprietary, DriverKind::MesaOther, DriverKind::IntelProprietary,
                                   DriverKind::QualcommProprietary, DriverKind::MoltenVK, DriverKind::SwiftShader}) {
        ok &= expect(!with(other, {590u, 0u, 0u}, false).no_present_wait && !with(other, {590u, 0u, 0u}, true).no_present_wait,
                     "every other driver keeps present wait, on either system");
    }
    ok &= expect(galaxy::render::vk::describe(with(DriverKind::NvidiaProprietary, {590u, 0u, 0u}, false)).find("no-present-wait") !=
                     std::string::npos,
                 "the log names the workaround");
    return ok;
}

// VMA is told the version both the instance and the device have (P-058): 1.1 before, whatever they were.
bool the_allocator_gets_the_version_in_use() {
    using galaxy::render::vk::allocator_api_version;
    bool ok = true;
    ok &= expect(allocator_api_version(VK_API_VERSION_1_3, VK_MAKE_API_VERSION(0, 1, 3, 280)) == VK_API_VERSION_1_3,
                 "a 1.3 instance and device: 1.3");
    ok &= expect(allocator_api_version(VK_API_VERSION_1_2, VK_MAKE_API_VERSION(0, 1, 3, 250)) == VK_API_VERSION_1_2,
                 "a 1.2 instance on a 1.3 device: 1.2");
    ok &= expect(allocator_api_version(VK_API_VERSION_1_3, VK_MAKE_API_VERSION(0, 1, 1, 128)) == VK_API_VERSION_1_1,
                 "a 1.1 device: 1.1");
    ok &= expect(allocator_api_version(VK_API_VERSION_1_3, VK_MAKE_API_VERSION(0, 1, 0, 61)) == VK_API_VERSION_1_0,
                 "a 1.0 device: 1.0");
    ok &= expect(allocator_api_version(VK_MAKE_API_VERSION(0, 1, 4, 0), VK_MAKE_API_VERSION(0, 1, 4, 309)) ==
                     VK_API_VERSION_1_3,
                 "1.4 on both: 1.3, the newest asked for");
    return ok;
}

// The scene depth's format: D24S8 on Adreno always, on Mali only where the device cannot ray trace.
bool the_depth_format_follows_the_driver_and_tracing() {
    const auto quirks = [](DriverKind kind) {
        DeviceIdentity id;
        id.driver = kind;
        return quirks_for(id);
    };
    using galaxy::render::vk::scene_depth_d24;
    bool ok = true;
    ok &= expect(scene_depth_d24(quirks(DriverKind::ArmProprietary), false), "ARM without ray tracing: D24S8");
    ok &= expect(!scene_depth_d24(quirks(DriverKind::ArmProprietary), true), "ARM that can trace: D32F");
    ok &= expect(scene_depth_d24(quirks(DriverKind::QualcommProprietary), true) &&
                     scene_depth_d24(quirks(DriverKind::QualcommProprietary), false),
                 "Adreno: D24S8 either way");
    ok &= expect(!scene_depth_d24(quirks(DriverKind::NvidiaProprietary), false), "a desktop driver: D32F");
    return ok;
}

// Only an image that lives in its passes alone may have no memory behind it.
bool only_pass_images_are_transient() {
    using galaxy::render::vk::attachment_usage;
    bool ok = true;
    ok &= expect((attachment_usage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) != 0u,
                 "a colour attachment alone is transient");
    for (const VkImageUsageFlags read : {VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_USAGE_STORAGE_BIT,
                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_USAGE_TRANSFER_DST_BIT}) {
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | read;
        ok &= expect(attachment_usage(usage) == usage, "an image read or written outside its passes keeps its memory");
    }
    return ok;
}

// Bloom level 1 on a shared-memory GPU: at most 180 lines, the glow as wide on screen; elsewhere the shape as it was.
bool bloom_level_1_is_capped_on_shared_memory() {
    namespace bloom = galaxy::render::bloom;
    bool ok = true;
    for (const unsigned height : {456u, 720u, 1080u, 1440u, 2160u}) {
        const unsigned width = height * 16u / 9u;
        const float scale = static_cast<float>(height) / 456.0f;
        const bloom::Shape desktop = bloom::shape_of(width, height, scale, bloom::level1_lines(false));
        ok &= expect(desktop.f == 4u && desktop.h1 == (height + 3u) / 4u, "a desktop GPU: a quarter, uncapped");
        const bloom::Shape shared = bloom::shape_of(width, height, scale, bloom::level1_lines(true));
        ok &= expect(shared.h1 <= 180u && shared.f >= 4u, "shared memory: level 1 at most 180 lines");
        const bloom::Widths a = bloom::widths_of(false, desktop, width, height, 1.0f, 1.0f);
        const bloom::Widths b = bloom::widths_of(false, shared, width, height, 1.0f, 1.0f);
        // The Gaussian's width in frame heights: within a tenth of the uncapped chain's.
        const float wide_a = a.y1[0] * static_cast<float>(desktop.f) / static_cast<float>(height);
        const float wide_b = b.y1[0] * static_cast<float>(shared.f) / static_cast<float>(height);
        ok &= expect(std::abs(wide_b - wide_a) <= 0.1f * wide_a, "the glow keeps its size on screen");
    }
    const bloom::Capacity capped = bloom::largest_shape(1920u, 1080u, 456.0, 8u, bloom::level1_lines(true));
    ok &= expect(capped.h1 <= 180u, "the images of every resolution step follow the cap");
    return ok;
}

// Every vkCmdBlitImage is guarded by the copy uses: synchronization2's COPY stage does not cover a blit.
bool the_copy_uses_cover_a_blit() {
    using galaxy::render::vk::scope_of;
    using galaxy::render::vk::stages_v1;
    bool ok = true;
    for (const galaxy::render::gpu::Use use : {galaxy::render::gpu::Use::CopySource, galaxy::render::gpu::Use::CopyDest}) {
        const VkPipelineStageFlags2 stages = scope_of(use, false).stages;
        ok &= expect((stages & VK_PIPELINE_STAGE_2_BLIT_BIT) != 0u, "a copy use waits for blits and they for it");
        ok &= expect((stages & VK_PIPELINE_STAGE_2_COPY_BIT) != 0u, "and copies");
        ok &= expect(stages_v1(stages, true) == VK_PIPELINE_STAGE_TRANSFER_BIT, "without synchronization2: the transfer stage");
    }
    return ok;
}

// ARM's driver runs the scene's passes inline; every other keeps the held pass.
bool arm_records_no_secondary_passes() {
    const auto quirks = [](DriverKind kind) {
        DeviceIdentity id;
        id.driver = kind;
        id.driver_version = {49u, 1u, 0u};
        return quirks_for(id);
    };
    using galaxy::render::vk::scene_pass_held;
    bool ok = true;
    ok &= expect(!scene_pass_held(quirks(DriverKind::ArmProprietary), true), "ARM: inline, never held");
    ok &= expect(galaxy::render::vk::describe(quirks(DriverKind::ArmProprietary)).find("no-secondary-passes") != std::string::npos,
                 "the log names it");
    for (const DriverKind other : {DriverKind::NvidiaProprietary, DriverKind::AmdProprietary, DriverKind::QualcommProprietary,
                                   DriverKind::MesaTurnip, DriverKind::MesaPanVK, DriverKind::SwiftShader, DriverKind::MoltenVK}) {
        ok &= expect(scene_pass_held(quirks(other), true) && !scene_pass_held(quirks(other), false), "held as the list wants");
    }
    return ok;
}

// ARM's driver alone gets robust buffer and image reads.
bool arm_reads_robustly() {
    const auto quirks = [](DriverKind kind) {
        DeviceIdentity id;
        id.driver = kind;
        id.driver_version = {49u, 1u, 0u};
        return quirks_for(id);
    };
    bool ok = expect(quirks(DriverKind::ArmProprietary).robust_buffers, "ARM: robust buffer reads");
    ok &= expect(quirks(DriverKind::ArmProprietary).robust_images, "ARM: robust image reads");
    ok &= expect(galaxy::render::vk::describe(quirks(DriverKind::ArmProprietary)).find("robust-buffers robust-images") != std::string::npos,
                 "the log names them");
    for (const DriverKind other : {DriverKind::NvidiaProprietary, DriverKind::AmdProprietary, DriverKind::IntelProprietary,
                                   DriverKind::QualcommProprietary, DriverKind::MesaTurnip, DriverKind::MesaPanVK,
                                   DriverKind::SamsungProprietary, DriverKind::MoltenVK}) {
        ok &= expect(!quirks(other).robust_buffers && !quirks(other).robust_images, "every other driver as it was");
    }
    return ok;
}

// The silent GPU fault: one line an incident, after failed reads in a row that follow a good one.
bool a_silent_gpu_fault_is_told_once() {
    using galaxy::render::vk::GpuFaultWatch;
    bool ok = true;
    GpuFaultWatch never;
    for (unsigned i = 0; i < 100u; ++i) {
        ok &= expect(!never.note(false) && !never.marks_wanted(), "a device that never gave a time says nothing");
    }
    GpuFaultWatch watch;
    for (unsigned incident = 0; incident < 2u; ++incident) {
        ok &= expect(!watch.note(true) && !watch.marks_wanted(), "a good read: nothing wanted");
        unsigned lines = 0u, marks_at = 0u, line_at = 0u;
        for (unsigned i = 1; i <= 50u; ++i) {
            if (watch.note(false)) {
                ++lines;
                line_at = i;
            }
            if (watch.marks_wanted() && marks_at == 0u) {
                marks_at = i;
            }
        }
        ok &= expect(marks_at == GpuFaultWatch::kFailures, "the marks start after five failed reads");
        ok &= expect(lines == 1u && line_at == GpuFaultWatch::kFailures + GpuFaultWatch::kMarkFrames && !watch.marks_wanted(),
                     "one line, once the marks cover a failing frame");
    }
    for (unsigned i = 0; i < 4u; ++i) {
        ok &= expect(!watch.note(false), "a short gap says nothing");
    }
    watch.note(true);
    ok &= expect(!watch.marks_wanted(), "and is forgotten");

    using galaxy::render::vk::describe_pass_marks;
    const char* const labels[] = {"poses", "clear_scene", "frame-read", "end"};
    const std::uint64_t all[] = {10u, 1u, 20u, 1u, 30u, 1u, 40u, 1u};
    const std::uint64_t cut[] = {10u, 1u, 20u, 1u, 0u, 0u, 0u, 0u};
    const std::uint64_t none[] = {0u, 0u};
    ok &= expect(describe_pass_marks(all, labels, 4u).find("every pass finished") != std::string::npos, "all written");
    ok &= expect(describe_pass_marks(cut, labels, 4u) ==
                     "pass marks 2 of 4 written: last finished poses, first unfinished clear_scene",
                 "the pass between the last written mark and the first missing one");
    ok &= expect(describe_pass_marks(none, labels, 1u).find("not the frame's first") != std::string::npos, "nothing ran");
    ok &= expect(describe_pass_marks(none, labels, 0u) == "no pass marks", "no marks");
    return ok;
}

int main() {
    bool ok = true;
    ok &= arm_records_no_secondary_passes();
    ok &= arm_reads_robustly();
    ok &= a_silent_gpu_fault_is_told_once();
    ok &= the_copy_uses_cover_a_blit();
    ok &= the_depth_format_follows_the_driver_and_tracing();
    ok &= only_pass_images_are_transient();
    ok &= bloom_level_1_is_capped_on_shared_memory();
    ok &= the_allocator_gets_the_version_in_use();
    ok &= quirks_follow_the_driver();
    ok &= intel_on_windows_has_no_pipeline_libraries();
    ok &= nvidia_on_linux_has_no_present_wait();
    ok &= the_key_holds_every_part();
    ok &= different_devices_and_drivers_have_different_keys();
    ok &= the_key_is_safe_in_a_file_name();
    if (!ok) {
        return 1;
    }
    std::cout << "vulkan driver key tests passed\n";
    return 0;
}
