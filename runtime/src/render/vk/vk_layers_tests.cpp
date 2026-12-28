// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The known-crashing implicit Vulkan layers (galaxy/render/vk/vk_layers.h): which layers are turned off and which stay, the
// two ways each is turned off, and what stands in the environment afterwards. The layers and the environment are the test's
// own: nothing is read from this PC's registry.
#include "galaxy/render/vk/vk_layers.h"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace galaxy::render::vk;

int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++failures;
    }
}

// A process of the test's own: its environment, the layers installed on its PC, and its log.
struct Process {
    std::map<std::string, std::string> variables;
    std::vector<std::string> manifests;
    std::vector<std::string> log;
    unsigned scans = 0u;

    void start() {
        turn_off_unstable_layers(LayerHost{
            [this] {
                ++scans;
                return manifests;
            },
            [this](const std::string& name, std::string& value) {
                const auto found = variables.find(name);
                value = found == variables.end() ? std::string() : found->second;
                return found != variables.end();
            },
            [this](const std::string& name, const std::string& value) {
                variables[name] = value;
                return true;
            },
            [this](const std::string& line) { log.push_back(line); }});
    }
    std::string value(const std::string& name) const {
        const auto found = variables.find(name);
        return found == variables.end() ? "(not set)" : found->second;
    }
};

std::string manifest(const std::string& name, const std::string& library, const std::string& variable, const std::string& value = "1") {
    return R"({"file_format_version": "1.1.2", "layer": {"name": ")" + name + R"(", "type": "GLOBAL", "library_path": ")" + library +
           R"(", "api_version": "1.3.0", "implementation_version": "1", "description": "a layer", "functions": )" +
           R"({"vkGetInstanceProcAddr": "GetInstanceProcAddr"}, "disable_environment": {")" + variable + R"(": ")" + value + R"("}}})";
}

void manifests_are_read() {
    const std::vector<LayerManifest> one = read_layer_manifest("\xEF\xBB\xBF" + manifest("VK_LAYER_MIRILLIS_X", ".\\\\Mirillis.dll", "OFF_X"));
    check(one.size() == 1u && one[0].name == "VK_LAYER_MIRILLIS_X" && one[0].library == ".\\Mirillis.dll" && one[0].disable.size() == 1u &&
              one[0].disable[0].first == "OFF_X" && one[0].disable[0].second == "1",
          "a manifest with one layer gives its name, its library and its variable");
    const std::vector<LayerManifest> two = read_layer_manifest(
        R"({"file_format_version": "1.0.1", "layers": [{"name": "VK_LAYER_A", "library_path": "a.dll", "disable_environment": {"A": "", "B": "2"}},)"
        R"({"name": "VK_LAYER_B", "library_path": "b.dll"}]})");
    check(two.size() == 2u && two[0].name == "VK_LAYER_A" && two[0].disable.size() == 2u && two[1].name == "VK_LAYER_B" && two[1].disable.empty(),
          "a manifest with a list of layers gives each of them");
    for (const char* broken : {"", "{", "[]", "\"layer\"", "{\"layer\": 3}", "{\"layer\": {\"name\": 7}}", "{\"layers\": {\"name\": \"x\"}}",
                               "{\"layer\": {\"library_path\": \"MirillisActionVulkanLayer.dll\"}}"}) {
        check(read_layer_manifest(broken).empty(), std::string("a manifest without a layer is passed over: ") + broken);
    }
}

void the_word_list() {
    const struct {
        const char* name;
        const char* library;
    } off[] = {
        {"VK_LAYER_MIRILLIS_action", "C:\\Program Files (x86)\\Mirillis\\Action!\\MirillisActionVulkanLayer.dll"},
        {"VK_LAYER_capture", ".\\mirillisactionvulkanlayer.dll"},
        {"VK_LAYER_OW_OVERLAY", ".\\ow-vulkan-overlay64.dll"},
        {"VK_LAYER_OW_OBS_HOOK", ".\\ow-graphics-hook64.dll"},
        {"VK_LAYER_capture", ".\\OW-Graphics-Vulkan64.dll"},
        {"VK_LAYER_capture", "C:/Program Files (x86)/Overwolf/0.200/layer.dll"},
        {"VK_LAYER_bandicam_helper", "C:\\ProgramData\\BandicamLayer\\layer.dll"},
        {"VK_LAYER_capture", "bdcamvk64.dll"},
        {"VK_LAYER_BD_capture", "capture.dll"},
        {"VK_LAYER_capture", "C:\\Users" "\\someone\\AppData\\Local\\Medal\\recorder\\layer.dll"},
        {"VK_LAYER_FRAPS", "layer.dll"},
        {"VK_LAYER_capture", ".\\ltc_game64.dll"},
    };
    for (const auto& layer : off) {
        check(known_unstable_layer(layer.name, layer.library), std::string("turned off: ") + layer.name + " " + layer.library);
    }
    const struct {
        const char* name;
        const char* library;
    } stay[] = {
        {"VK_LAYER_VALVE_steam_overlay", "C:\\Program Files (x86)\\Steam\\SteamOverlayVulkanLayer64.dll"},
        {"VK_LAYER_VALVE_steam_fossilize", ".\\VkLayer_steam_fossilize64.dll"},
        {"VK_LAYER_OBS_HOOK", "C:\\ProgramData\\obs-studio-hook\\graphics-hook64.dll"},
        {"VK_LAYER_WEOBS_HOOK", ".\\we-graphics-hook64.dll"},
        {"VK_LAYER_RENDERDOC_Capture", "C:\\Program Files\\RenderDoc\\renderdoc.dll"},
        {"VK_LAYER_KHRONOS_validation", ".\\VkLayer_khronos_validation.dll"},
        {"VK_LAYER_KHRONOS_synchronization2", ".\\VkLayer_khronos_synchronization2.dll"},
        {"VK_LAYER_MANGOHUD_overlay_x86_64", "/usr/lib/mangohud/libMangoHud.so"},
        {"VK_LAYER_RTSS", "C:\\Program Files (x86)\\RivaTuner Statistics Server\\Vulkan\\RTSSVkLayer64.dll"},
        {"VK_LAYER_NV_optimus", ".\\nvoglv64.dll"},
        {"VK_LAYER_NV_present", ".\\nvoglv64.dll"},
        {"VK_LAYER_AMD_switchable_graphics", ".\\amdvlk64.dll"},
        {"VK_LAYER_EOS_Overlay", ".\\EOSOVH-Win64-Shipping.dll"},
        {"VK_LAYER_action_replay", "C:\\Games\\Action\\actionlayer.dll"},
        {"VK_LAYER_OBS_HOOK", "C:\\Users" "\\Medalist\\obs\\graphics-hook64.dll"},
        {"VK_LAYER_OBS_HOOK", "C:/Users" "/fraps/graphics-hook64.dll"},
    };
    for (const auto& layer : stay) {
        check(!known_unstable_layer(layer.name, layer.library), std::string("stays: ") + layer.name + " " + layer.library);
    }
    check(known_unstable_module("C:\\Program Files (x86)\\Mirillis\\Action!\\MirillisActionVulkanLayer.dll") &&
              known_unstable_module("C:\\ProgramData\\BandiCam\\BDCAMVK64.DLL"),
          "a loaded module is known by its file name");
    check(!known_unstable_module("C:\\Games\\Overwolf\\NebulaVk.exe") && !known_unstable_module("C:\\Windows\\System32\\vulkan-1.dll") &&
              !known_unstable_module("C:\\Program Files (x86)\\Steam\\GameOverlayRenderer64.dll") &&
              !known_unstable_module("D:\\Medal\\graphics-hook64.dll"),
          "a loaded module's folder says nothing");
}

void the_loader_list() {
    check(with_disabled_layer("", "VK_LAYER_A") == "VK_LAYER_A", "an empty list holds the layer alone");
    check(with_disabled_layer("VK_LAYER_USER,*steam*", "VK_LAYER_A") == "VK_LAYER_USER,*steam*,VK_LAYER_A", "the player's own entries stay, first");
    check(with_disabled_layer("VK_LAYER_USER,", "VK_LAYER_A") == "VK_LAYER_USER,VK_LAYER_A", "a comma at the end is not doubled");
    check(with_disabled_layer("VK_LAYER_A", "VK_LAYER_A") == "VK_LAYER_A" && with_disabled_layer("x, vk_layer_a ,y", "VK_LAYER_A") == "x, vk_layer_a ,y",
          "a layer that is in the list is not added again");
    check(with_disabled_layer("VK_LAYER_AB", "VK_LAYER_A") == "VK_LAYER_AB,VK_LAYER_A", "a longer name is another layer");
}

void both_ways() {
    Process process;
    process.variables["VK_LOADER_LAYERS_DISABLE"] = "VK_LAYER_USER";
    process.manifests = {
        manifest("VK_LAYER_OBS_HOOK", ".\\\\graphics-hook64.dll", "DISABLE_VULKAN_OBS_CAPTURE"),
        "not a manifest",
        manifest("VK_LAYER_MIRILLIS_action", "C:\\\\Action\\\\MirillisActionVulkanLayer.dll", "DISABLE_MIRILLIS_LAYER", ""),
        manifest("VK_LAYER_bandicam_helper", ".\\\\bdcamvk64.dll", "DISABLE_BANDICAM_LAYER", "yes"),
        manifest("VK_LAYER_bandicam_helper", ".\\\\bdcamvk64.dll", "DISABLE_BANDICAM_LAYER", "yes"),
    };
    process.start();
    check(process.value("DISABLE_MIRILLIS_LAYER") == "1", "the layer's own variable is set, with 1 for an empty value: " + process.value("DISABLE_MIRILLIS_LAYER"));
    check(process.value("DISABLE_BANDICAM_LAYER") == "yes", "the layer's own variable has the manifest's value");
    check(process.value("VK_LOADER_LAYERS_DISABLE") == "VK_LAYER_USER,VK_LAYER_MIRILLIS_action,VK_LAYER_bandicam_helper",
          "the loader's list has each name once after the player's: " + process.value("VK_LOADER_LAYERS_DISABLE"));
    check(process.variables.count("DISABLE_VULKAN_OBS_CAPTURE") == 0u, "OBS's layer is left alone");
    check(process.log == std::vector<std::string>{
                             "[vulkan] disabled known-unstable implicit layer: VK_LAYER_MIRILLIS_action (MirillisActionVulkanLayer.dll)",
                             "[vulkan] disabled known-unstable implicit layer: VK_LAYER_bandicam_helper (bdcamvk64.dll)"},
          "one line for each layer");
    process.start();
    check(process.log.size() == 2u, "a device made again in the same process says nothing twice");
}

void nothing_to_do() {
    Process clean;
    clean.manifests = {manifest("VK_LAYER_VALVE_steam_overlay", ".\\\\SteamOverlayVulkanLayer64.dll", "DISABLE_VK_LAYER_VALVE_steam_overlay_1")};
    clean.start();
    check(clean.variables.empty() && clean.log.empty() && clean.scans == 1u, "a PC without such a layer: no variable and no line");

    Process kept;
    kept.variables["NEBULA_KEEP_VK_LAYERS"] = "1";
    kept.manifests = {manifest("VK_LAYER_MIRILLIS_action", "MirillisActionVulkanLayer.dll", "DISABLE_MIRILLIS_LAYER")};
    kept.start();
    check(kept.variables.size() == 1u && kept.scans == 0u, "NEBULA_KEEP_VK_LAYERS=1 leaves every layer as it is");
    check(kept.log.size() == 1u && kept.log[0].find("NEBULA_KEEP_VK_LAYERS=1") != std::string::npos, "and says so in one line");
    kept.variables["NEBULA_KEEP_VK_LAYERS"] = "0";
    kept.start();
    check(kept.value("DISABLE_MIRILLIS_LAYER") == "1", "any other value keeps nothing");
}

}  // namespace

int main() {
    manifests_are_read();
    the_word_list();
    the_loader_list();
    both_ways();
    nothing_to_do();
#if defined(_WIN32)
    check(loaded_unstable_layer().empty(), "this test has no such module loaded");
#endif
    if (failures == 0) std::puts("vulkan layers: ok");
    return failures == 0 ? 0 : 1;
}
