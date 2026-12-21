// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The guard's word scan (luma_guard.cpp, why_not_words), as a function of its inputs alone so a test can give it a
// stack of its own making (luma_guard_words_tests.cpp).
//
// A fault in a mod with no unwind data (and, on POSIX, every fault) is resumed only when no frame of the game or the
// host lies between it and the mod's boundary. Without unwind data the frames cannot be followed, so the words on the
// stack are read: a word into the game's or the host's code below a word into the mod's code means the mod called the
// game, which called the mod again. A word a returned call left in a mod's frame counts too: the scan errs toward not
// resuming.
//
// The scan covers the mod's frames only: from the fault's stack pointer up to the lowest of luma_guard_call's own words
// (`call_bytes` below the boundary's stack pointer, LUMA_GUARD_CALL_BYTES). Those words are the kernel's: its saved
// registers (one holds the mod's function address on some paths of the game's own code) and the return address into
// the game's guard::run. Read as the mod's, they made a fault in a mod's service event never resumable (M-027).
#pragma once

#include <cstdint>

namespace galaxy::luma_guard {

struct CodeSpan {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    [[nodiscard]] constexpr bool has(std::uintptr_t at) const noexcept { return at >= begin && at < end; }
};

enum class Words { ModOnly, GameBetween, Unreadable };

// `sp`: the fault's stack pointer; `boundary`: the stack pointer luma_guard_call saved (regs[LUMA_GUARD_SP]); `lr`: the
// faulting thread's link register (0 where return addresses are on the stack); `call_return`: luma_guard_call's own
// return address, which is skipped; `mod`: the mod's code; `game`, `host`: the game module's and the executable's.
[[nodiscard]] inline Words scan_words(std::uintptr_t sp, std::uintptr_t boundary, std::uintptr_t call_bytes, std::uintptr_t lr,
                                      std::uintptr_t call_return, CodeSpan mod, CodeSpan game, CodeSpan host) noexcept {
    if (boundary < call_bytes) return Words::Unreadable;
    const std::uintptr_t top = boundary - call_bytes;
    bool game_seen = false;
    const auto look = [&](std::uintptr_t value) {
        if (value == call_return) return false;
        if (game.has(value) || host.has(value)) {
            game_seen = true;
        } else if (game_seen && mod.has(value)) {
            return true;
        }
        return false;
    };
    if (lr != 0 && look(lr)) return Words::GameBetween;
    for (std::uintptr_t at = sp & ~std::uintptr_t{7}; at < top; at += sizeof(std::uintptr_t)) {
        if (look(*reinterpret_cast<const std::uintptr_t*>(at))) return Words::GameBetween;
    }
    return Words::ModOnly;
}

// The frame records' verdict, where every mod keeps them (aarch64: LumaLink builds each mod with frame pointers, and the
// ABI's x29 points at the record, x30 saved beside it). The word scan reads words left by calls that returned: on aarch64
// a call the mod made into the game leaves the game's return addresses below its own saved x30 into the mod, in the frame
// a later callee reuses, and such a fault was never resumed (12-07: guard/1645-callback-direct on the tablet, the mod's
// callback called plainly in its after hook). The records are the real chain: a mod function the game's code called keeps
// that return address in its record, or in the link register while it is a leaf, so a frame of the game between the
// fault and the boundary is always seen.
// `sp`, `fp`, `lr`: the fault's registers; `boundary`: the stack pointer luma_guard_call saved; `call_return`: its
// return address, the boundary's end of the chain; `is_mod`: whether an address is in a mod's code. ModOnly: every frame
// up to luma_guard_call's return is a mod's; GameBetween; OtherBetween: a return into code that is neither the game's,
// the host's nor a mod's; Unreadable (the caller reads the words instead): a record outside [sp, boundary), not aligned,
// or one that does not move up the stack.
enum class Records { ModOnly, GameBetween, OtherBetween, Unreadable };

template <typename IsMod>
[[nodiscard]] Records walk_records(std::uintptr_t sp, std::uintptr_t fp, std::uintptr_t boundary, std::uintptr_t lr,
                                   std::uintptr_t call_return, CodeSpan game, CodeSpan host, IsMod is_mod) noexcept {
    const auto judge = [&](std::uintptr_t at) {
        if (game.has(at) || host.has(at)) return Records::GameBetween;
        return is_mod(at) ? Records::ModOnly : Records::OtherBetween;
    };
    if (lr == call_return) return Records::ModOnly;  // a function luma_guard_call called, that has called nothing yet
    if (lr != 0) {
        const Records said = judge(lr);
        if (said != Records::ModOnly) return said;
    }
    if (boundary < 16u) return Records::Unreadable;
    std::uintptr_t record = fp;
    for (unsigned n = 0; n < 4096u; ++n) {
        if (record < sp || record > boundary - 16u || (record & 7u) != 0u) return Records::Unreadable;
        const auto* const pair = reinterpret_cast<const std::uintptr_t*>(record);
        if (pair[1] == call_return) return Records::ModOnly;
        const Records said = judge(pair[1]);
        if (said != Records::ModOnly) return said;
        if (pair[0] <= record) return Records::Unreadable;
        record = pair[0];
    }
    return Records::Unreadable;
}

}  // namespace galaxy::luma_guard
