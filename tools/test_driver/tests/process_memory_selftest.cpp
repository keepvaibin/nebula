// SPDX-License-Identifier: GPL-3.0-only
// process_video_bytes against a known allocation (harness_memory_test.py builds and runs it on Windows): a 64 MB render
// target on the first hardware adapter, cleared so the driver makes it resident, must raise the figure by at least 60 MB,
// and ending the device must give most of that back. Private bytes, the figure the measures judged alone before P-376, are
// printed beside it. Exit 0: it holds; 1: it does not; 3: no hardware adapter (the test says so, never passes on it).
#include "process_memory.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_4.h>

#include <cstdio>

namespace {

double mb(std::uint64_t bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

void settle(ID3D11DeviceContext* context) {
    context->Flush();
    Sleep(200);  // the driver's residency is made after the work is sent
}

}  // namespace

int main() {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return 3;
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
        return 3;
    }
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT made = D3D11CreateDevice(hardware, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                           nullptr, &context);
    hardware->Release();
    if (FAILED(made)) {
        std::printf("no device on the hardware adapter\n");
        return 3;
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
    return rise >= 60.0 && back >= 48.0 ? 0 : 1;
}
