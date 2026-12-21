// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's side of LumaCore's file services (docs/modding/reference/services/fs.md): the providers of `fs` and `fs.exchange`, the
// folders they use, and what save.game's offer, mods.install and the Mods page's REMOVED MODS line read of them.
#pragma once

#include <luma_service_provider.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::luma_fs {

// The two providers, in catalog order, for luma_services::provide_all (game thread, once, before the first mod).
// `log` says what goes wrong outside any mod's call (a worker that cannot start).
[[nodiscard]] std::span<const LumaServiceProvider* const> providers(void (*log)(const char*)) noexcept;

// Any thread. A mod's data folder (<Nebula's data folder>/mod-data/<id>) and the Exchange folder
// (<Nebula's data folder>/Exchange); empty when the platform gives no data folder or `id` is outside the id rule.
[[nodiscard]] std::filesystem::path data_folder(std::string_view id);
[[nodiscard]] std::filesystem::path exchange_folder();

// Any thread. `path` keeps the path rule (services/fs.md); "" only when `empty_ok`.
[[nodiscard]] bool path_in_rule(std::string_view path, bool empty_ok) noexcept;

// Any thread; it touches the disk (a few metadata reads), so on the game thread only for a request the player
// answers on a screen that pauses the game: mods.install and save.game's offer, which take a file the mod names in
// its data folder at the call. The file at `path` (in the rule) in id's data folder: LUMA_OK and its place in *out;
// LUMA_E_NOT_FOUND (none, or a folder); LUMA_E_DENIED (through a link or junction).
[[nodiscard]] std::int32_t find_data_file(std::string_view id, std::string_view path, std::filesystem::path* out);

// Any thread, off the game thread. The bytes of the files in id's data folder (0 when there is none), for the Mods
// page's REMOVED MODS line; whether it has one; the ids that have one (folder names in the id rule).
[[nodiscard]] std::uint64_t data_bytes(std::string_view id);
[[nodiscard]] bool has_data_folder(std::string_view id);
void data_ids(std::vector<std::string>& out);

// What one mod's files may take of the Exchange folder, so one mod cannot fill it for every other (M-27).
inline constexpr std::uint64_t kExchangeShare = 256ull << 20u;

struct ExchangeUse {
    std::string id;
    std::uint64_t bytes = 0;
};
// Any thread, off the game thread (it walks the folder). Each mod that has files in the Exchange folder, the most first; the
// files the player put there are no mod's.
void exchange_use(std::vector<ExchangeUse>& out);

// Any thread: the player's FORGET. id's data folder is removed on the fs worker, after every request queued before. When the
// folder is a link, the folder it leads to is emptied only if Nebula made it; any other stays whole, the link alone goes,
// and the Mods page's log says which folder was left.
void forget_data(std::string_view id);

// Any thread, before the process ends (the host's finish), when no mod runs: waits until the worker has done every
// request queued (a write a mod made in its last frame), so a mod's file is not lost at the end. It gives up only when
// no request is done for `stall_ms` (a disk that stopped), and says so in the log. The requests left undone.
std::size_t finish(unsigned stall_ms) noexcept;

}  // namespace galaxy::luma_fs
