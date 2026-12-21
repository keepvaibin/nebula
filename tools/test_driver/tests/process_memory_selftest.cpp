// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// process_video_bytes against a known allocation (harness_memory_test.py builds and runs it on Windows): a 64 MB render
// target on the first hardware adapter, cleared so the driver makes it resident, must raise the figure by at least 60 MB,
// and ending the device must give most of that back. Private bytes, the figure the measures judged alone before P-376, are
// printed beside it. First, process_heap_bytes (P-343): 64 MB from malloc in 256 KB blocks raises the default heap's
// figure by at least 60 MB and not the other heaps'; 32 MB in a heap of its own raises the other heaps' by at least 30 MB
// and not the default's; each falls back when freed. Exit 0: both hold; 1: one does not; 3: no hardware adapter (the test
// says so, never passes on it). Elsewhere (Linux, built with c++) the heap half alone, against the C allocator's count:
// 64 MB in 16 MB blocks (mapped on glibc: above its mmap threshold, which a freed mapped block raises, so they go first)
// and 64 MB in 1 KB blocks (the arenas) each raise `own` and `own_allocated` by at least 60 MB, and freeing them takes
// `own_allocated` back by 60.
#include "process_memory.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#endif

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

double mb(std::uint64_t bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

#if !defined(_WIN32)
// `count` blocks of `size` bytes, every page written: true when both figures see them and the in-use one gives them back.
bool allocator_holds(std::size_t size, int count, const char* name) {
    const auto before = harness::process_heap_bytes();
    std::vector<char*> blocks;
    for (int i = 0; i < count; ++i) {
        char* block = static_cast<char*>(std::malloc(size));
        if (block == nullptr) return false;
        for (std::size_t at = 0; at < size; at += 4096) static_cast<volatile char*>(block)[at] = 1;
        blocks.push_back(block);
    }
    const auto with = harness::process_heap_bytes();
    for (char* block : blocks) std::free(block);
    const auto after = harness::process_heap_bytes();
    if (!before || !with || !after) {
        std::printf("a heap figure is missing\n");
        return false;
    }
    const double own_rise = mb(with->own) - mb(before->own);
    const double in_use_rise = mb(with->own_allocated) - mb(before->own_allocated);
    const double in_use_back = mb(with->own_allocated) - mb(after->own_allocated);
    std::printf("heap, %s: own +%.1f MB, in use +%.1f, back %.1f; other %.1f\n", name, own_rise, in_use_rise, in_use_back,
                mb(with->other));
    return own_rise >= 60.0 && in_use_rise >= 60.0 && in_use_back >= 60.0 && with->other == 0;
}
#endif

#if defined(_WIN32)
void settle(ID3D11DeviceContext* context) {
    context->Flush();
    Sleep(200);  // the driver's residency is made after the work is sent
}

// The heaps' figures against known allocations: true when each lands in its own part and goes back.
bool heaps_hold() {
    const auto before = harness::process_heap_bytes();
    std::vector<void*> blocks;
    for (int i = 0; i < 256; ++i) {
        void* block = std::malloc(256u * 1024u);  // 256 x 256 KB: 64 MB, each block written so it is committed
        if (block == nullptr) return false;
        static_cast<volatile char*>(block)[0] = 1;
        blocks.push_back(block);
    }
    const auto with_malloc = harness::process_heap_bytes();
    for (void* block : blocks) std::free(block);
    const HANDLE own_heap = HeapCreate(0, 0, 0);
    if (own_heap == nullptr) return false;
    for (int i = 0; i < 128; ++i) {
        if (HeapAlloc(own_heap, HEAP_ZERO_MEMORY, 256u * 1024u) == nullptr) return false;  // 32 MB
    }
    const auto with_heap = harness::process_heap_bytes();
    HeapDestroy(own_heap);
    const auto after = harness::process_heap_bytes();
    if (!before || !with_malloc || !with_heap || !after) {
        std::printf("a heap figure is missing\n");
        return false;
    }
    const double own_rise = mb(with_malloc->own) - mb(before->own);
    const double own_side = mb(with_malloc->other) - mb(before->other);
    const double other_rise = mb(with_heap->other) - mb(before->other);
    const double other_back = mb(with_heap->other) - mb(after->other);
    std::printf("heap: default +%.1f MB with malloc (others %+.1f); others +%.1f MB with a heap of 32 MB, back %.1f\n",
                own_rise, own_side, other_rise, other_back);
    return own_rise >= 60.0 && own_side < 8.0 && other_rise >= 30.0 && other_back >= 30.0;
}
#endif

}  // namespace

#if !defined(_WIN32)
int main() {
    const bool large = allocator_holds(std::size_t{16} << 20u, 4, "64 MB in 16 MB blocks");
    const bool small = allocator_holds(1024, 65536, "64 MB in 1 KB blocks");
    return small && large ? 0 : 1;
}
#else
int main() {
    const bool heaps = heaps_hold();
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return heaps ? 3 : 1;
    IDXGIAdapter1* hardware = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; hardware == nullptr && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            hardware = adapter;
        } else {
            adapter->Release();
        }
    }
    factory->Release();
    if (hardware == nullptr) {
        std::printf("no hardware adapter\n");
        return heaps ? 3 : 1;  // 3 (no adapter) only when the heaps held
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT made = D3D11CreateDevice(hardware, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                           nullptr, &context);
    hardware->Release();
    if (FAILED(made)) {
        std::printf("no device on the hardware adapter\n");
        return heaps ? 3 : 1;
    }
    settle(context);
    const auto video_before = harness::process_video_bytes();
    const auto private_before = harness::process_private_bytes();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 4096;
    desc.Height = 4096;  // 4096 x 4096 x 4 bytes: 64 MB
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* texture = nullptr;
    ID3D11RenderTargetView* view = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) ||
        FAILED(device->CreateRenderTargetView(texture, nullptr, &view))) {
        std::printf("the 64 MB target was not made\n");
        return 1;
    }
    const float colour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    context->ClearRenderTargetView(view, colour);
    settle(context);
    const auto video_held = harness::process_video_bytes();
    const auto private_held = harness::process_private_bytes();

    // Direct3D 11 frees a released resource when it likes; the device's end frees all of it.
    view->Release();
    texture->Release();
    context->ClearState();
    context->Flush();
    context->Release();
    device->Release();
    Sleep(300);
    const auto video_after = harness::process_video_bytes();

    if (!video_before || !video_held || !video_after || !private_before || !private_held) {
        std::printf("a figure is missing\n");
        return 1;
    }
    const double rise = mb(*video_held) - mb(*video_before);
    const double back = mb(*video_held) - mb(*video_after);
    std::printf("video %.1f -> %.1f -> %.1f MB (rise %.1f, back %.1f); private %.1f -> %.1f MB\n", mb(*video_before),
                mb(*video_held), mb(*video_after), rise, back, mb(*private_before), mb(*private_held));
    return heaps && rise >= 60.0 && back >= 48.0 ? 0 : 1;
}
#endif
