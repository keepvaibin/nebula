#pragma once

// A mod's native call as a pass of the frame (draw.native; luma_draw_native.h's render contract 1): the host's targets go
// from the use they rest in to the contract's, and everything the host recorded is finished before anything the mod
// records; then the same the other way. The contract does not say what work a mod records, so each side waits for all of
// it: that costs a wait for the GPU, in frames a mod draws in and no others. Each backend names its barriers in `Commands`
// (native_call_d3d12.h, vk/native_call_vk.h); Direct3D 11 and Metal order their resources themselves and need none.

#include "galaxy/render/gpu_use.h"

#include <utility>

namespace galaxy::render {

enum class NativeTarget : std::uint8_t { Colour, Depth };

// The uses of contract 1 at a call.
inline constexpr gpu::Use kContractColour = gpu::Use::ColorWrite;
inline constexpr gpu::Use kContractDepth = gpu::Use::DepthWrite;

// The uses the host's scene targets rest in between its passes.
inline constexpr gpu::Use kRestColour = gpu::Use::ColorWrite;
inline constexpr gpu::Use kRestDepth = gpu::Use::DepthWrite;

// `Commands`: wait_all(), every write recorded before it finished and visible to everything after it; change(target, from,
// to), a target's change of use; issue(), what was recorded since the last issue goes to the GPU; give(depth) and
// take(depth), the targets from the host's kind of barrier to the one the contract names, and back. `call` records the mod's.
template <class Commands, class Call>
void native_call_pass(Commands& commands, bool depth, Call&& call) {
    commands.wait_all();
    commands.change(NativeTarget::Colour, kRestColour, kContractColour);
    if (depth) {
        commands.change(NativeTarget::Depth, kRestDepth, kContractDepth);
    }
    commands.issue();
    commands.give(depth);
    std::forward<Call>(call)();
    commands.take(depth);
    commands.wait_all();
    if (depth) {
        commands.change(NativeTarget::Depth, kContractDepth, kRestDepth);
    }
    commands.change(NativeTarget::Colour, kContractColour, kRestColour);
    commands.issue();
}

}  // namespace galaxy::render
