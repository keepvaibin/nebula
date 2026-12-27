// svc.xr's host side (xr_bridge.h) against the tests' stand-in runtime, on a software Direct3D device: which runtime a
// test run may reach, the session and its frames, what a sample holds, haptics, the pictures handed over, a lost headset,
// a stop and a second start. Never the computer's own OpenXR runtime.

#include "galaxy/render/xr_bridge.h"
#include "nebula_game_api.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
    int failures = 0;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition);   \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

    bool near_to(float a, float b) {
        return std::fabs(a - b) < 0.002f;
    }

    using Count = int (*)(const char*);
    Count said_count = nullptr;

    // The stand-in's lines holding `part` (it stays loaded here, whatever the bridge frees).
    int said(const char* part) {
        return said_count != nullptr ? said_count(part) : -1;
    }

    void set(const wchar_t* name, const wchar_t* value) {
        SetEnvironmentVariableW(name, value);
    }

    int finished = 0;  // the waits the bridge asked for (Graphics::finish)

    // ---- The two devices ----

    struct Device11 {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;

        bool make() {
            return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0u, nullptr, 0u, D3D11_SDK_VERSION,
                                               &device, nullptr, &context));
        }
        galaxy::xr::Graphics graphics() const {
            galaxy::xr::Graphics g;
            g.api = galaxy::xr::Api::D3D11;
            g.device = device.Get();
            g.finish = [](void*) { ++finished; };
            return g;
        }
        void clear(void* image, const float* colour) {
            D3D11_RENDER_TARGET_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            ComPtr<ID3D11RenderTargetView> view;
            CHECK(SUCCEEDED(device->CreateRenderTargetView(static_cast<ID3D11Texture2D*>(image), &desc, &view)));
            if (view != nullptr) {
                context->ClearRenderTargetView(view.Get(), colour);
                context->Flush();
            }
        }
    };

    struct Device12 {
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12Fence> fence;
        ComPtr<ID3D12DescriptorHeap> heap;
        UINT64 value = 0;

        bool make() {
            ComPtr<IDXGIFactory4> factory;
            ComPtr<IDXGIAdapter> adapter;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) ||
                FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
                return false;
            }
            DXGI_ADAPTER_DESC desc{};
            adapter->GetDesc(&desc);
            set(L"NEBULA_XR_FAKE_LUID", std::to_wstring(desc.AdapterLuid.LowPart).c_str());
            D3D12_COMMAND_QUEUE_DESC q{};
            D3D12_DESCRIPTOR_HEAP_DESC h{};
            h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            h.NumDescriptors = 1u;
            return SUCCEEDED(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue))) &&
                SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
                SUCCEEDED(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                                    IID_PPV_ARGS(&list))) &&
                SUCCEEDED(list->Close()) && SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))) &&
                SUCCEEDED(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap)));
        }
        void wait() {
            queue->Signal(fence.Get(), ++value);
            while (fence->GetCompletedValue() < value) {
                Sleep(1);
            }
        }
        galaxy::xr::Graphics graphics() {
            galaxy::xr::Graphics g;
            g.api = galaxy::xr::Api::D3D12;
            g.device = device.Get();
            g.queue = queue.Get();
            g.finish = [](void* self) {
                ++finished;
                static_cast<Device12*>(self)->wait();
            };
            g.renderer = this;
            return g;
        }
        void clear(void* image, const float* colour) {
            D3D12_RENDER_TARGET_VIEW_DESC desc{};
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            const D3D12_CPU_DESCRIPTOR_HANDLE view = heap->GetCPUDescriptorHandleForHeapStart();
            device->CreateRenderTargetView(static_cast<ID3D12Resource*>(image), &desc, view);
            allocator->Reset();
            list->Reset(allocator.Get(), nullptr);
            list->ClearRenderTargetView(view, colour, 0u, nullptr);
            list->Close();
            ID3D12CommandList* lists[] = {list.Get()};
            queue->ExecuteCommandLists(1u, lists);
            wait();
        }
    };

    const float kRed[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    const float kGreen[4] = {0.0f, 1.0f, 0.0f, 1.0f};

    // One game frame: both eyes of the newest sample copied, the frame handed over; false: the session is gone.
    template <typename Device>
    bool frame(Device& device, NebulaXrSample& sample, std::uint32_t size = 64u) {
        if (!galaxy::xr::sample(sample)) {
            return false;
        }
        for (std::uint32_t eye = 0; eye < 2u; ++eye) {
            void* image = galaxy::xr::eye_image(device.graphics(), eye, sample.ready != 0u ? sample.serial : 0u, size, size);
            if (image != nullptr) {
                device.clear(image, eye == 0u ? kRed : kGreen);
            }
        }
        galaxy::xr::frame_done();
        return true;
    }

    // The pixel in the middle of a picture the stand-in wrote, as 0xRRGGBB.
    long middle_of(const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (bytes.size() < 54u + 64u * 64u * 3u) {
            return -1;
        }
        const std::size_t at = 54u + 32u * 64u * 3u + 32u * 3u;
        return (bytes[at + 2u] << 16) | (bytes[at + 1u] << 8) | bytes[at];
    }

    template <typename Device>
    void run(const char* name, const std::filesystem::path& out) {
        std::fprintf(stderr, "---- %s\n", name);
        Device device;
        CHECK(device.make());
        if (device.device == nullptr) {
            return;
        }
        std::error_code error;
        std::filesystem::create_directories(out, error);
        set(L"NEBULA_XR_FAKE_OUT", out.c_str());
        const int violations = said("violation");
        const int sessions = said("session destroyed");
        const int instances = said("instance destroyed");

        // No device yet, and a headset on another card: no session, with the player's notice.
        galaxy::xr::release_graphics();
        CHECK(galaxy::xr::start() == -1);
        CHECK(galaxy::xr::notice() == "Xr.NoFeature");
        galaxy::xr::set_device(device.graphics());
        set(L"GALAXY_TEST_XR_FAKE", L"other-card");
        CHECK(galaxy::xr::start() == -1);
        CHECK(galaxy::xr::notice() == "Xr.OtherCard");
        set(L"GALAXY_TEST_XR_FAKE", nullptr);
        CHECK(said("instance destroyed") == instances + 2);
        const int before = said("instance destroyed");

        CHECK(galaxy::xr::start() == 0);
        CHECK(galaxy::xr::start() == 0);
        NebulaXrSample sample{};
        CHECK(galaxy::xr::sample(sample));
        CHECK(sample.ready == 0u);
        for (int i = 0; i < 20; ++i) {
            CHECK(frame(device, sample));
        }
        CHECK(sample.ready == 1u);
        CHECK(sample.serial >= 10u);
        // The eyes 64 mm apart, each wider outwards.
        CHECK(near_to(sample.eyes[1].position[0] - sample.eyes[0].position[0], 0.064f));
        CHECK(near_to(sample.eyes[0].fov[0], 50.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.eyes[0].fov[1], 40.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.eyes[1].fov[0], 40.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.eyes[1].fov[1], 50.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.eyes[0].fov[2], 42.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.eyes[0].fov[3], 48.0f * 3.14159265f / 180.0f));
        CHECK(near_to(sample.head_orientation[3], 1.0f));
        // The hands and what they hold.
        CHECK(sample.hands[0].tracked == 1u && sample.hands[1].tracked == 1u);
        CHECK(near_to(sample.hands[0].position[0], -0.25f) && near_to(sample.hands[1].position[0], 0.25f));
        CHECK(near_to(sample.hands[0].stick[1], 1.0f) && near_to(sample.hands[1].stick[0], -1.0f));
        CHECK(near_to(sample.hands[0].trigger, 0.5f) && near_to(sample.hands[1].trigger, 1.0f));
        CHECK(near_to(sample.hands[0].grip, 0.0f) && near_to(sample.hands[1].grip, 1.0f));
        CHECK(sample.hands[0].buttons == 1u && sample.hands[1].buttons == 8u);

        const int pulses = said("haptic hand, percent 0 50");
        galaxy::xr::haptic(0u, 0.5f, 0.1f);
        CHECK(frame(device, sample));
        CHECK(said("haptic hand, percent 0 50") == pulses + 1);

        // Frame 100's pictures are what was copied; from frame 150 the head is turned 30 degrees.
        for (int i = 0; i < 200; ++i) {
            CHECK(frame(device, sample));
        }
        CHECK(near_to(sample.head_orientation[1], std::sin(15.0f * 3.14159265f / 180.0f)));
        CHECK(middle_of(out / "xr-eye-100-0.bmp") == 0xFF0000);
        CHECK(middle_of(out / "xr-eye-100-1.bmp") == 0x00FF00);

        // The headset taken away: the session is over, stop takes it down, and a second start works.
        galaxy::xr::haptic(1u, 1.0f, 5.0f);
        bool gone = false;
        for (int i = 0; i < 10 && !gone; ++i) {
            gone = !frame(device, sample);
        }
        CHECK(gone);
        CHECK(galaxy::xr::start() == -1);
        // The graphics card is through with the runtime's images before they go: at a session's end, and at another size.
        int waits = finished;
        galaxy::xr::stop();
        galaxy::xr::frame_done();
        CHECK(said("session destroyed") == sessions + 1);
        CHECK(finished == waits + 1);
        CHECK(said("instance destroyed") == before + 1);
        CHECK(galaxy::xr::start() == 0);
        for (int i = 0; i < 10; ++i) {
            CHECK(frame(device, sample));
        }
        CHECK(sample.ready == 1u);
        waits = finished;
        CHECK(frame(device, sample, 32u));
        CHECK(finished == waits + 2);
        CHECK(frame(device, sample, 32u));
        CHECK(finished == waits + 2);
        // A stop with no frame in between still ends at the next one.
        galaxy::xr::stop();
        CHECK(galaxy::xr::eye_image(device.graphics(), 0u, 1u, 64u, 64u) == nullptr);
        galaxy::xr::frame_done();
        CHECK(said("session destroyed") == sessions + 2);
        CHECK(said("instance destroyed") == before + 2);
        CHECK(!galaxy::xr::sample(sample));

        // The renderer's device going takes the session with it.
        CHECK(galaxy::xr::start() == 0);
        CHECK(frame(device, sample));
        waits = finished;
        galaxy::xr::release_graphics();
        CHECK(said("session destroyed") == sessions + 3);
        CHECK(finished == waits + 1);
        CHECK(!galaxy::xr::sample(sample));
        galaxy::xr::stop();
        galaxy::xr::frame_done();
        CHECK(said("instance destroyed") == before + 3);
        CHECK(galaxy::xr::start() == -1);  // the device is forgotten with its release
        CHECK(said("violation") == violations);
    }
}  // namespace

int main() {
    // A test run with no runtime of its own named reaches none: never the computer's.
    set(L"XR_RUNTIME_JSON", nullptr);
    set(L"LUMA_HARNESS_PLAN", L"test");
    if (galaxy::xr::present()) {
        std::fprintf(stderr, "FAIL: a test run found the computer's own OpenXR runtime\n");
        return 1;  // before anything could load it
    }
    CHECK(galaxy::xr::start() == -1);

    const std::filesystem::path library = XR_TEST_RUNTIME_DLL;
    const HMODULE kept = LoadLibraryW(library.c_str());
    CHECK(kept != nullptr);
    if (kept == nullptr) {
        return 1;
    }
    said_count = reinterpret_cast<Count>(reinterpret_cast<void*>(GetProcAddress(kept, "nebula_xr_fake_count")));
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("nebula_xr_bridge_tests_" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder);
    const std::filesystem::path manifest = folder / "runtime.json";
    {
        std::ofstream file(manifest, std::ios::binary);
        const auto utf8 = library.generic_u8string();
        file << "{\"file_format_version\":\"1.0.0\",\"runtime\":{\"library_path\":\""
             << std::string(utf8.begin(), utf8.end()) << "\"}}";
    }
    // A manifest that is not one is no runtime.
    galaxy::xr::set_test_runtime((folder / "missing.json").string());
    CHECK(!galaxy::xr::present() && galaxy::xr::start() == -1);
    galaxy::xr::set_test_runtime(manifest.string());
    CHECK(galaxy::xr::present());

    run<Device11>("Direct3D 11", folder / "d3d11");
    run<Device12>("Direct3D 12", folder / "d3d12");

    std::error_code error;
    std::filesystem::remove_all(folder, error);
    std::fprintf(stderr, failures == 0 ? "PASS\n" : "%d failures\n", failures);
    return failures == 0 ? 0 : 1;
}
