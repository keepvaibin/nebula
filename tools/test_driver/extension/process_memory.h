// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The memory the test run's process holds as its own, for the harness's process.memory fact (plan line
// `memory <seconds>`): what a soak run watches for growth.
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace harness {

// Bytes the process holds that no other process shares, or none where the system does not say:
//   Windows: private bytes (the commit charge, PROCESS_MEMORY_COUNTERS_EX::PrivateUsage), the driver's too;
//   Linux and Android: resident anonymous memory (/proc/self/status RssAnon);
//   Apple: the physical footprint (TASK_VM_INFO phys_footprint), what the system's memory limit counts.
std::optional<std::uint64_t> process_private_bytes();

// Bytes of video memory the process holds, or none where the system does not say. Windows: the display driver's charge
// to this process on every hardware adapter (IDXGIAdapter3::QueryVideoMemoryInfo, local and non-local segments), so
// Direct3D 12's and 11's resources and Vulkan's device memory all count, which private bytes do not see (P-376); a
// software adapter's memory is the process's own and is in private bytes already. Elsewhere none: Linux, Android and
// Apple have no per-process figure a driver keeps for every API.
std::optional<std::uint64_t> process_video_bytes();

// The committed bytes of the process's heaps, the parts of private bytes a growth is told by (P-343): `own`, the process's
// default heap, which the C runtime's allocations (the game's, the host's, the harness's) take; `other`, every other heap
// of the process (a graphics driver's own, a system library's). Private bytes less both is memory committed outside any
// heap (VirtualAlloc: a driver's pools, thread stacks, mapped copies). Elsewhere the C allocator's own count (glibc's
// mallinfo2, bionic's mallinfo, Apple's malloc zones) is `own` and `other` is 0: there no driver's heap is told apart.
// `own_allocated`: the bytes of the default heap's blocks in use (HeapSummary's allocated): committed bytes that grow while
// these stay are the heap's free space (fragmentation), not memory a structure keeps.
struct HeapBytes {
    std::uint64_t own = 0;
    std::uint64_t other = 0;
    std::uint64_t own_allocated = 0;
};
std::optional<HeapBytes> process_heap_bytes();

// The default heap's blocks in use, walked (HeapWalk, the heap locked meanwhile: seconds on a large heap, so only where a run
// asks for it), as a JSON object: "blocks" and "bytes"; "sizes", by power of two of the block's size, [count, bytes]; and
// "firsts", the 48 first words that most bytes of blocks start with and that point into a loaded module (a C++ object's
// virtual table, so its class): [module, rva in hex, count, bytes]. Windows only; elsewhere none.
std::optional<std::string> process_heap_census();

// The process's private memory outside the heaps' blocks, by what reserved it (P-343: private bytes grew where the default
// heap did not): the address space walked (VirtualQuery), each reservation's committed private bytes added up under the power
// of two of the reservation's size, as a JSON array of [log2 of the reservation's size, reservations, committed bytes]. The
// game module's arenas reserve 4 GiB each (NebulaArena.cpp cSpan: the bucket 32), thread stacks 1 MiB or the size their
// thread asked for, the heaps' segments and their large blocks other sizes. Windows only; elsewhere none.
std::optional<std::string> process_vm_census();

}  // namespace harness
