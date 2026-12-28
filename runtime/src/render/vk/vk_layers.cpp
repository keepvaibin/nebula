// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Known-crashing implicit Vulkan layers, turned off in this process alone (vk_layers.h).
#include "galaxy/render/vk/vk_layers.h"

#include "galaxy/strict_json.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"

#include <psapi.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#endif

#include <algorithm>

namespace galaxy::render::vk {
namespace {

// The one list of layers that are turned off, looked for anywhere in a layer's name or library path, in either case. Each
// word names one program: "Action" alone stands in other programs' names and must not be here.
constexpr std::string_view kUnstable[] = {
    "mirillis",                                // Mirillis Action! (MirillisActionVulkanLayer.dll)
    "ow-graphics-vulkan", "overwolf", "vk_layer_ow_",  // Overwolf
    "bdcamvk", "bandicam", "vk_layer_bd_",     // Bandicam
    "medal", "fraps", "ltc_game",              // Medal, Fraps, Plays.tv
};

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), lower);
    return out;
}

// Lower case, one kind of slash, and without the name of a Windows account: that of a player called Medal says nothing of the layer.
std::string comparable_path(std::string_view path) {
    std::string out = lowered(path);
    std::replace(out.begin(), out.end(), '/', '\\');
    constexpr std::string_view users = ":\\users\\";
    if (const std::size_t at = out.find(users); at != std::string::npos) {
        const std::size_t name = at + users.size();
        const std::size_t end = out.find('\\', name);
        out.erase(name, (end == std::string::npos ? out.size() : end) - name);
    }
    return out;
}

bool listed(const std::string& text) {
    return std::any_of(std::begin(kUnstable), std::end(kUnstable),
                       [&](std::string_view word) { return text.find(word) != std::string::npos; });
}

std::string_view file_name(std::string_view path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string_view::npos ? path : path.substr(slash + 1u);
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1u);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1u);
    return text;
}

constexpr const char* kLoaderList = "VK_LOADER_LAYERS_DISABLE";
constexpr const char* kKeep = "NEBULA_KEEP_VK_LAYERS";

}  // namespace

std::vector<LayerManifest> read_layer_manifest(std::string_view text) {
    if (text.substr(0u, 3u) == "\xEF\xBB\xBF") {
        text.remove_prefix(3u);
    }
    json::Value root;
    if (!json::parse_utf8(text, root)) {
        return {};
    }
    std::vector<LayerManifest> out;
    const auto take = [&out](const json::Value& layer) {
        const json::Value* const name = layer.find("name");
        const json::Value* const library = layer.find("library_path");
        if (name == nullptr || name->type != json::Value::String || name->text.empty()) {
            return;
        }
        LayerManifest one;
        one.name = name->text;
        if (library != nullptr && library->type == json::Value::String) {
            one.library = library->text;
        }
        if (const json::Value* const off = layer.find("disable_environment"); off != nullptr) {
            for (const json::Member& variable : off->fields) {
                if (!variable.first.empty()) {
                    one.disable.emplace_back(variable.first, variable.second.text);
                }
            }
        }
        out.push_back(std::move(one));
    };
    if (const json::Value* const layer = root.find("layer"); layer != nullptr) {
        take(*layer);
    }
    if (const json::Value* const layers = root.find("layers"); layers != nullptr) {
        for (const json::Value& layer : layers->items) {
            take(layer);
        }
    }
    return out;
}

bool known_unstable_layer(std::string_view name, std::string_view library) {
    return listed(lowered(name)) || listed(comparable_path(library));
}

bool known_unstable_module(std::string_view path) { return listed(lowered(file_name(path))); }

std::string with_disabled_layer(std::string_view already, std::string_view name) {
    const std::string wanted = lowered(name);
    std::string_view rest = already;
    while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        if (lowered(trimmed(rest.substr(0u, comma))) == wanted) {
            return std::string(already);
        }
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1u);
    }
    std::string out(already);
    if (!trimmed(already).empty() && already.back() != ',') {
        out += ',';
    }
    return out.append(name);
}

void turn_off_unstable_layers(const LayerHost& host) {
    if (std::string keep; host.read(kKeep, keep) && keep == "1") {
        host.say("[vulkan] NEBULA_KEEP_VK_LAYERS=1: every implicit layer stays on, the known-unstable ones too");
        return;
    }
    for (const std::string& text : host.manifests()) {
        for (const LayerManifest& layer : read_layer_manifest(text)) {
            if (!known_unstable_layer(layer.name, layer.library)) {
                continue;
            }
            bool changed = false;
            for (const auto& [variable, value] : layer.disable) {
                // The loader asks only whether the variable holds anything, so an empty value in the manifest is written as 1.
                std::string now;
                if (!host.read(variable, now) || now.empty()) {
                    changed = host.write(variable, value.empty() ? "1" : value) || changed;
                }
            }
            std::string now;
            static_cast<void>(host.read(kLoaderList, now));
            const std::string wanted = with_disabled_layer(now, layer.name);
            changed = (wanted != now && host.write(kLoaderList, wanted)) || changed;
            // Nothing changed: a second manifest of the same layer, or a device made again in the same process.
            if (changed) {
                host.say("[vulkan] disabled known-unstable implicit layer: " + layer.name + " (" +
                         std::string(file_name(layer.library)) + ")");
            }
        }
    }
}

#if defined(_WIN32)
namespace {

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0u, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(length, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0u, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

std::string narrow(const wchar_t* text, std::size_t count) {
    const int length = WideCharToMultiByte(CP_UTF8, 0u, text, static_cast<int>(count), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(length, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0u, text, static_cast<int>(count), out.data(), length, nullptr, nullptr);
    return out;
}

// The loader reads its variables with GetEnvironmentVariable, so they are read and set there and not in the C library's copy.
bool read_variable(const std::string& name, std::string& value) {
    const std::wstring key = wide(name);
    SetLastError(ERROR_SUCCESS);
    const DWORD needed = GetEnvironmentVariableW(key.c_str(), nullptr, 0u);
    if (needed == 0u) {
        value.clear();
        return GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    }
    std::wstring text(needed, L'\0');
    text.resize(std::min<std::size_t>(GetEnvironmentVariableW(key.c_str(), text.data(), needed), needed));
    value = narrow(text.data(), text.size());
    return true;
}

bool write_variable(const std::string& name, const std::string& value) {
    return SetEnvironmentVariableW(wide(name).c_str(), wide(value).c_str()) != FALSE;
}

// The manifests of the layers that are on: a value's name is the file, and its number 0 means on. A key or a file that
// cannot be read is passed over.
void add_manifests(HKEY hive, std::vector<std::string>& out) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers", 0u, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
        return;
    }
    std::vector<wchar_t> name(32768u);
    for (DWORD index = 0u;; ++index) {
        DWORD length = static_cast<DWORD>(name.size());
        DWORD type = REG_NONE;
        DWORD off = 1u;
        DWORD bytes = sizeof(off);
        const LSTATUS status = RegEnumValueW(key, index, name.data(), &length, nullptr, &type, reinterpret_cast<BYTE*>(&off), &bytes);
        if (status == ERROR_MORE_DATA) {
            continue;  // not a number
        }
        if (status != ERROR_SUCCESS) {
            break;
        }
        if (type != REG_DWORD || bytes != sizeof(off) || off != 0u) {
            continue;
        }
        const std::filesystem::path file(std::wstring(name.data(), length));
        if (_wcsicmp(file.extension().c_str(), L".json") != 0) {
            continue;
        }
        constexpr std::uintmax_t kLargest = 1024u * 1024u;
        std::error_code failed;
        const std::uintmax_t size = std::filesystem::file_size(file, failed);
        if (failed || size == 0u || size > kLargest) {
            continue;
        }
        std::ifstream in(file, std::ios::binary);
        out.emplace_back(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    RegCloseKey(key);
}

}  // namespace

void turn_off_unstable_layers() noexcept {
    try {
        turn_off_unstable_layers(LayerHost{
            [] {
                std::vector<std::string> out;
                add_manifests(HKEY_LOCAL_MACHINE, out);
                add_manifests(HKEY_CURRENT_USER, out);
                return out;
            },
            read_variable, write_variable, [](const std::string& line) { std::fprintf(stderr, "%s\n", line.c_str()); }});
    } catch (...) {
        // Out of memory for a list of layers: Vulkan starts as it would have.
    }
}

std::string loaded_unstable_layer() noexcept {
    try {
        std::vector<HMODULE> modules(1024u);
        DWORD bytes = 0u;
        const DWORD room = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (K32EnumProcessModules(GetCurrentProcess(), modules.data(), room, &bytes) == FALSE) {
            return {};
        }
        modules.resize(std::min(bytes, room) / sizeof(HMODULE));
        std::vector<wchar_t> path(32768u);
        for (const HMODULE module : modules) {
            const DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
            const std::string file = narrow(path.data(), length);
            if (known_unstable_module(file)) {
                return std::string(file_name(file));
            }
        }
    } catch (...) {
    }
    return {};
}
#endif

}  // namespace galaxy::render::vk
