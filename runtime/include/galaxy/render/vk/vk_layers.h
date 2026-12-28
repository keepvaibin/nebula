// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Implicit Vulkan layers of overlay and recording programs that are known to crash. The Vulkan loader puts every installed
// implicit layer into every Vulkan program. Mirillis Action!'s layer reads through a null pointer when FSR 3 frame generation
// presents on a queue of its own, and that ends the game. Nebula turns the layers of one short word list off in its own
// process before it makes the Vulkan instance. The registry and the other programs' files stay as they are.
//
// Everything but the last two functions is free of Windows, so the unit test runs it on lists of its own.

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galaxy::render::vk {

// A layer as its manifest names it.
struct LayerManifest {
    std::string name;                                          // VK_LAYER_...
    std::string library;                                       // library_path as written
    std::vector<std::pair<std::string, std::string>> disable;  // disable_environment: a variable and its value
};

// The layers of a manifest's text (one "layer", or a list of "layers"); empty when the text cannot be read.
[[nodiscard]] std::vector<LayerManifest> read_layer_manifest(std::string_view text);

// Whether the layer is one of the word list's, by its name or its library's path.
[[nodiscard]] bool known_unstable_layer(std::string_view name, std::string_view library);

// The same word list on the file name of a module that is already in the process.
[[nodiscard]] bool known_unstable_module(std::string_view path);

// VK_LOADER_LAYERS_DISABLE with `name` in it: what stood there stays, and nothing stands there twice.
[[nodiscard]] std::string with_disabled_layer(std::string_view listed, std::string_view name);

// The process's environment and the installed layers, as turn_off_unstable_layers uses them.
struct LayerHost {
    std::function<std::vector<std::string>()> manifests;                  // the texts of the switched-on layers' manifests
    std::function<bool(const std::string&, std::string&)> read;           // a variable's value; false when it is not set
    std::function<bool(const std::string&, const std::string&)> write;    // sets a variable; false when it could not
    std::function<void(const std::string&)> say;                          // one line of the log
};

// Turns every layer of the word list off for this process: by the variables of its own manifest, which every loader version
// follows, and by its name in VK_LOADER_LAYERS_DISABLE. One line for each layer. NEBULA_KEEP_VK_LAYERS=1 leaves them all on.
void turn_off_unstable_layers(const LayerHost& host);

#if defined(_WIN32)
// The same for the layers in this PC's registry. Before the Vulkan loader's first call.
void turn_off_unstable_layers() noexcept;

// The file name of a module of the word list in this process; empty when there is none.
[[nodiscard]] std::string loaded_unstable_layer() noexcept;
#endif

}  // namespace galaxy::render::vk
