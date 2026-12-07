// SPDX-License-Identifier: GPL-3.0-only
// The host's address services for the tests that build Game/Render/FrameList.cpp, whose pages of up to 1 MB come from
// addresses reserved through them (P-343): reserved, committed on use and decommitted as the host does, with the counts
// frame_list_tests reads. One test program each, so the counts are this program's. Pages are committed from the record
// workers outside the frame pages' lock (the host's services keep no state), so the counts take a lock of their own.
#pragma once

#include <nebula_game_api.h>

#include <stdint.h>

#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h names near and far as macros (16-bit pointers); the tests use them as names.
#undef near
#undef far
#else
#include <sys/mman.h>
#endif

namespace frame_pages_host {
    inline uint32_t sReserveCalls;
    inline unsigned char* sReserved;
    inline uint64_t sReservedBytes;
    inline uint64_t sCommitted;      // committed now
    inline unsigned char* sHighest;  // the end of the highest range ever committed
    inline std::mutex sCountsHeld;   // over sCommitted and sHighest

    inline void* reserve(void*, uint64_t size) {
#ifdef _WIN32
        void* const p = VirtualAlloc(nullptr, static_cast< SIZE_T >(size), MEM_RESERVE, PAGE_NOACCESS);
#else
        void* p = mmap(nullptr, static_cast< size_t >(size), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) {
            p = nullptr;
        }
#endif
        sReserveCalls++;
        sReserved = static_cast< unsigned char* >(p);
        sReservedBytes = size;
        return p;
    }

    inline int commit(void*, void* start, uint64_t size) {
#ifdef _WIN32
        const bool ok = VirtualAlloc(start, static_cast< SIZE_T >(size), MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
        const bool ok = mprotect(start, static_cast< size_t >(size), PROT_READ | PROT_WRITE) == 0;
#endif
        if (ok) {
            const std::lock_guard< std::mutex > held(sCountsHeld);
            sCommitted += size;
            unsigned char* const pEnd = static_cast< unsigned char* >(start) + size;
            sHighest = pEnd > sHighest ? pEnd : sHighest;
        }
        return ok ? 1 : 0;
    }

    inline void decommit(void*, void* start, uint64_t size) {
#ifdef _WIN32
        VirtualFree(start, static_cast< SIZE_T >(size), MEM_DECOMMIT);
#else
        madvise(start, static_cast< size_t >(size), MADV_DONTNEED);
        mprotect(start, static_cast< size_t >(size), PROT_NONE);
#endif
        const std::lock_guard< std::mutex > held(sCountsHeld);
        sCommitted -= size;
    }

    // Whether p lies in the span the pages were reserved in.
    inline bool inSpan(const void* p) {
        const unsigned char* const b = static_cast< const unsigned char* >(p);
        return sReserved != nullptr && b >= sReserved && b < sReserved + sReservedBytes;
    }

    inline void install(NebulaHostServices& rHost) {
        rHost.memory_reserve = reserve;
        rHost.memory_commit = commit;
        rHost.memory_decommit = decommit;
    }
}  // namespace frame_pages_host
