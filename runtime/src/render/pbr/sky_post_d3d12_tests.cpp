// SPDX-License-Identifier: GPL-3.0-only
// The GPU's list walked on Direct3D 12 with the game's own programs, on Windows' software device (no graphics card, no
// window): the picture of a small scene against what looks from the same pixels say of it (gpu_scene.h), with the API's
// own checks on where this Windows has them. A build has this test where its shader step ran (pbr_sources.cmake).
// GALAXY_PBR_SEAT: the same, with the views, the uploads and the releases through the renderer's own rings
// (sky_post_seat_d3d12.h), as the game has them.
#include "gpu_scene.h"
#include "pbr_tests.h"

#include "galaxy/render/pbr/pbr_shaders.h"
#include "galaxy/render/pbr/sky_post_d3d12.h"
#if defined(GALAXY_PBR_SEAT)
#include "galaxy/render/gpu_upload_ring.h"
#include "galaxy/render/pbr/sky_post_seat_d3d12.h"
#include "galaxy/render/renderer_d3d12.h"
#endif

#include <d3d12sdklayers.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string_view>

using namespace galaxy::pbr;
using namespace pbr_tests;
using Microsoft::WRL::ComPtr;

namespace {

constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, kArt = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

void must(HRESULT r, const char* what) {
    if (FAILED(r)) {
        std::printf("FAILED: %s (0x%08lx)\n", what, static_cast<unsigned long>(r));
        std::exit(1);
    }
}

#if defined(GALAXY_PBR_SEAT)
class Walker {
public:
    bool start(ID3D12Device* device, const ShaderBytes& shaders, std::string& why) {
        device_ = device;
        // Small on purpose: a frame's views fill the ring's first segment, and it grows in the middle of a list.
        views_.initialize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, kFrames, 16, 16);
        views_.on_frames_grown([](void* me) { ++static_cast<Walker*>(me)->grown_, static_cast<Walker*>(me)->texture(); }, this);
        uploads_.initialize(device, "sky and post test", std::size_t{64} << 10, kFrames, 0, true);
        seat_.emplace(SkyPostSeatD3D12::Renderer{device, &views_, &uploads_, [this](ComPtr<ID3D12Resource> r) { host_->release(std::move(r)); }});
        return seat_->start(shaders, why);
    }
    bool begin(const GpuPlan& plan, D3D12Host& host, std::string& why) {
        host_ = &host;
        views_.begin_frame(++frame_ % kFrames), uploads_.begin_frame(frame_ % kFrames);
        texture();
        const D3D12Host::Scene from = host.scene();
        scene_ = {};
        scene_.tables.constants.at = from.frame;
        scene_.tables.buffers[0].at = from.items;
        for (std::size_t n = 0; n < from.meshes.size(); ++n) {
            scene_.tables.mesh[n].at = from.meshes[n];
        }
        scene_.casters = host.casters();
        for (const GpuImage i : {GpuImage::Depth, GpuImage::Visibility, GpuImage::Motion, GpuImage::Interface, GpuImage::Upscaled, GpuImage::Output}) {
            const D3D12Image theirs = host.image(i);
            scene_.image(i) = {theirs.resource, static_cast<std::uint32_t>(theirs.format)};
        }
        return seat_->begin(plan, scene_, why);
    }
    bool next(ID3D12GraphicsCommandList* list, D3D12Host&, const GpuPass*& step, std::string& why) {
        views_.forget_bound();   // a step of the test's had its own heap bound
        const bool whole = seat_->next(list, step, why);
        if (step == nullptr) {
            views_.flush();
            for (auto& old : views_.take_replaced()) {
                host_->release(std::move(old));
            }
        }
        return whole;
    }
    ID3D12Resource* image(GpuImage image) const { return seat_->made(image); }
    void forget(D3D12Host& host) { host_ = &host, seat_->forget(); }
    int grown() const { return grown_; }

private:
    static constexpr unsigned kFrames = 2;
    void texture() { device_->CreateShaderResourceView(host_->image(GpuImage::None).resource, nullptr, views_.texture_cpu(0)); }
    ID3D12Device* device_ = nullptr;
    D3D12Host* host_ = nullptr;
    unsigned frame_ = 0;
    int grown_ = 0;
    galaxy::render::DescriptorRing views_;
    galaxy::render::UploadRing uploads_;
    std::optional<SkyPostSeatD3D12> seat_;
    SkyPostScene scene_;
};
#else
using Walker = SkyPostD3D12;
#endif

class TestHost final : public D3D12Host {
public:
    bool start() {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
        }
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> software;
        must(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "DXGI");
        must(factory->EnumWarpAdapter(IID_PPV_ARGS(&software)), "Windows' software device");
        must(D3D12CreateDevice(software.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)), "a device of feature level 12.0");
        D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_6};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof model)) || model.HighestShaderModel < D3D_SHADER_MODEL_6_6) {
            return false;
        }
        device.As(&said);
        if (said != nullptr) {
            // A clear of a lamp's square, and images that start from zeros the list writes itself, are meant.
            D3D12_MESSAGE_SEVERITY kinds[] = {D3D12_MESSAGE_SEVERITY_INFO};
            D3D12_INFO_QUEUE_FILTER filter{};
            filter.DenyList.NumSeverities = 1;
            filter.DenyList.pSeverityList = kinds;
            said->PushStorageFilter(&filter);
        }
        D3D12_COMMAND_QUEUE_DESC q{};
        must(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)), "a queue");
        must(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&memory)), "a list's memory");
        must(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, memory.Get(), nullptr, IID_PPV_ARGS(&list)), "a list");
        must(list->Close(), "a list");
        must(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "a fence");
        D3D12_DESCRIPTOR_HEAP_DESC h{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kViews, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        must(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&heap)), "a heap of views");
        h.NumDescriptors = 1, h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        must(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&hidden)), "a view for a clear");
        room = buffer(kRoom, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        must(room->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "the upload memory");

        const auto mine = [&](GpuImage image, DXGI_FORMAT format, D3D12_RESOURCE_STATES state) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            d.Width = GpuScene::width, d.Height = GpuScene::height;
            d.DepthOrArraySize = d.MipLevels = 1;
            d.Format = format;
            d.SampleDesc.Count = 1;
            d.Flags = state == kWrite ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
            const D3D12_HEAP_PROPERTIES p{D3D12_HEAP_TYPE_DEFAULT, {}, {}, 0, 0};
            must(device->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&images[image])), gpu_image_name(image));
        };
        mine(GpuImage::Depth, DXGI_FORMAT_R32_FLOAT, kRead);
        mine(GpuImage::Visibility, DXGI_FORMAT_R32G32_UINT, kRead);
        mine(GpuImage::Motion, DXGI_FORMAT_R32G32_FLOAT, kRead);
        mine(GpuImage::Interface, DXGI_FORMAT_R8G8B8A8_UNORM, kRead);
        mine(GpuImage::Upscaled, DXGI_FORMAT_R16G16B16A16_FLOAT, kRead);
        mine(GpuImage::Output, DXGI_FORMAT_R8G8B8A8_UNORM, kWrite);
        mine(GpuImage::None, DXGI_FORMAT_R8G8B8A8_UNORM, kArt);   // the scene's texture

        step_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        std::string why;
        if (!walker.start(device.Get(), pbr_shader_dxil, why)) {
            std::printf("FAILED: the passes do not start: %s\n", why.c_str());
            (void)messages(nullptr);
            std::exit(1);
        }
        return true;
    }

    Shown walk(const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) {
        Shown out;
        plan = &p, scene_ = &s, picture = &pic, view = &v, shown = &out;
        used = 0, next = 1;   // the first view is the scene's one texture's
        must(memory->Reset(), "a list's memory");
        must(list->Reset(memory.Get(), nullptr), "a list");
        ID3D12DescriptorHeap* heaps[] = {heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        device->CreateShaderResourceView(images[GpuImage::None].Get(), nullptr, heap->GetCPUDescriptorHandleForHeapStart());
        if (s.cut_out) {
            fill(GpuImage::None, s.art().data(), 4);
        }
        casters_ = s.casters(v);
        const auto frame = s.frame_words(), items = s.items(), meshes = s.meshes(v);
        tables.frame = put(frame.data(), frame.size()).gpu;
        tables.items = put(items.data(), items.size()).gpu;
        tables.meshes.fill(put(meshes.data(), meshes.size()).gpu);
        tables.textures = heap->GetGPUDescriptorHandleForHeapStart();

        std::string why;
        // The renderer's own steps come between the list's stretches.
        bool walked = walker.begin(p, *this, why);
        const GpuPass* now = nullptr;
        std::size_t steps = 0;
        while (walked && (walked = walker.next(list.Get(), *this, now, why)) && now != nullptr) {
            step(*now);
            ++steps;
        }
        expect(walked && steps == static_cast<std::size_t>(std::count_if(p.passes.begin(), p.passes.end(), [](const GpuPass& n) { return n.work == GpuWork::Renderer; })), "the list is walked: " + why);
        expect(!walker.next(list.Get(), *this, now, why), "and is then over");
        const Back picture_back = read_back(images[GpuImage::Output].Get(), kWrite);
        must(list->Close(), "the list is sound");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        wait();
        if (light_back.resource != nullptr) {
            out.light.width = GpuScene::width, out.light.height = GpuScene::height;
            out.light.texels = halves(light_back);
        }
        if (about_back.resource != nullptr) {
            out.about = halves(about_back);
        }
        out.output.resize(std::size_t{GpuScene::width} * GpuScene::height);
        rows(picture_back, [&](std::uint32_t y, const std::byte* row) { std::memcpy(out.output.data() + std::size_t{y} * GpuScene::width, row, std::size_t{GpuScene::width} * 4); });
        light_back = about_back = {};
        out.faults = messages(&out.fault);
        kept.clear();
        return out;
    }
    void forget() { walker.forget(*this), kept.clear(); }

    // ---- What the walker asks for.
    Views views(std::uint32_t count) override {
        expect(next + count <= kViews, "the views of a frame fit");
        Views o{heap->GetCPUDescriptorHandleForHeapStart(), heap->GetGPUDescriptorHandleForHeapStart()};
        o.cpu.ptr += SIZE_T{next} * step_, o.gpu.ptr += UINT64{next} * step_;
        next += count;
        return o;
    }
    Room upload(std::size_t bytes, std::size_t align) override {
        used = (used + align - 1) / align * align;
        if (used + bytes > kRoom) {
            return {};
        }
        const Room o{mapped + used, room.Get(), used, room->GetGPUVirtualAddress() + used};
        used += bytes;
        return o;
    }
    void release(ComPtr<IUnknown> object) override { kept.push_back(std::move(object)); }
    D3D12Image image(GpuImage image) override {
        ID3D12Resource* r = images.at(image).Get();
        return {r, r->GetDesc().Format};
    }
    Scene scene() override { return tables; }
    void step(const GpuPass& pass) {
        switch (pass.step) {
            case RendererStep::Visibility:
                fill(GpuImage::Depth, picture->depth.data(), 4);
                fill(GpuImage::Visibility, picture->visibility.data(), 8);
                fill(GpuImage::Motion, picture->motion.data(), 8);
                fill(GpuImage::Interface, picture->interface_.data(), 4);
                break;
            case RendererStep::Trace: {
                about_back = read_back(walker.image(GpuImage::SkyPicture), kRead);
                // The tracer's stand-in: one light over the whole picture.
                ID3D12DescriptorHeap* heaps[] = {heap.Get()};
                list->SetDescriptorHeaps(1, heaps);
                const Views seen = views(1);
                const D3D12_UNORDERED_ACCESS_VIEW_DESC d{DXGI_FORMAT_R16G16B16A16_FLOAT, D3D12_UAV_DIMENSION_TEXTURE2D, {}};
                ID3D12Resource* lit = walker.image(GpuImage::Lit);
                device->CreateUnorderedAccessView(lit, nullptr, &d, seen.cpu);
                device->CreateUnorderedAccessView(lit, nullptr, &d, hidden->GetCPUDescriptorHandleForHeapStart());
                const float grey[4] = {4.0f, 4.0f, 4.0f, 1.0f};
                list->ClearUnorderedAccessViewFloat(seen.gpu, hidden->GetCPUDescriptorHandleForHeapStart(), lit, grey, 0, nullptr);
                break;
            }
            case RendererStep::Upscale: {
                ID3D12Resource* from = walker.image(plan->light);
                light_back = read_back(from, kRead);
                move(from, kRead, D3D12_RESOURCE_STATE_COPY_SOURCE);
                move(images[GpuImage::Upscaled].Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
                list->CopyResource(images[GpuImage::Upscaled].Get(), from);
                move(images[GpuImage::Upscaled].Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
                move(from, D3D12_RESOURCE_STATE_COPY_SOURCE, kRead);
                break;
            }
            case RendererStep::Air:
            case RendererStep::Mods:
            case RendererStep::Show: break;
        }
    }
    std::span<const GpuCaster> casters() override { return casters_; }

    bool checks() const { return said != nullptr; }
    Walker walker;

private:
    static constexpr UINT kViews = 8192;
    static constexpr std::size_t kRoom = std::size_t{64} << 20;
    struct Back {
        ComPtr<ID3D12Resource> resource;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot{};
    };

    ComPtr<ID3D12Resource> buffer(std::uint64_t bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const D3D12_HEAP_PROPERTIES p{type, {}, {}, 0, 0};
        ComPtr<ID3D12Resource> out;
        must(device->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&out)), "a buffer");
        return out;
    }
    Room put(const void* from, std::size_t bytes) {
        const Room r = upload(bytes, 256);
        std::memcpy(r.cpu, from, bytes);
        return r;
    }
    void move(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    }
    void fill(GpuImage image, const void* from, std::uint32_t texel) {
        ID3D12Resource* to = images.at(image).Get();
        const D3D12_RESOURCE_DESC d = to->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot{};
        UINT64 all = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &foot, nullptr, nullptr, &all);
        const Room r = upload(static_cast<std::size_t>(all), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        for (std::size_t y = 0; y < GpuScene::height; ++y) {
            std::memcpy(r.cpu + y * foot.Footprint.RowPitch, static_cast<const std::byte*>(from) + y * GpuScene::width * texel, std::size_t{GpuScene::width} * texel);
        }
        foot.Offset = r.offset;
        D3D12_TEXTURE_COPY_LOCATION a{r.resource, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}}, b{to, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}};
        a.PlacedFootprint = foot;
        const D3D12_RESOURCE_STATES use = image == GpuImage::None ? kArt : kRead;
        move(to, use, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyTextureRegion(&b, 0, 0, 0, &a, nullptr);
        move(to, D3D12_RESOURCE_STATE_COPY_DEST, use);
    }
    Back read_back(ID3D12Resource* from, D3D12_RESOURCE_STATES state) {
        Back o;
        const D3D12_RESOURCE_DESC d = from->GetDesc();
        UINT64 all = 0;
        device->GetCopyableFootprints(&d, 0, 1, 0, &o.foot, nullptr, nullptr, &all);
        o.resource = buffer(all, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION a{from, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {}}, b{o.resource.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {}};
        b.PlacedFootprint = o.foot;
        move(from, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyTextureRegion(&b, 0, 0, 0, &a, nullptr);
        move(from, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
        return o;
    }
    template <class Row>
    void rows(const Back& b, Row&& row) {
        std::byte* at = nullptr;
        must(b.resource->Map(0, nullptr, reinterpret_cast<void**>(&at)), "a picture read back");
        for (UINT y = 0; y < b.foot.Footprint.Height; ++y) {
            row(y, at + std::size_t{y} * b.foot.Footprint.RowPitch);
        }
        const D3D12_RANGE none{0, 0};
        b.resource->Unmap(0, &none);
    }
    std::vector<float> halves(const Back& b) {
        std::vector<float> out;
        rows(b, [&](std::uint32_t, const std::byte* row) {
            for (UINT n = 0; n < b.foot.Footprint.Width * 4; ++n) {
                std::uint16_t h;
                std::memcpy(&h, row + std::size_t{n} * 2, 2);
                out.push_back(half_value(h));
            }
        });
        return out;
    }
    void wait() {
        must(queue->Signal(fence.Get(), ++value), "a signal");
        if (fence->GetCompletedValue() < value) {
            const HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            must(fence->SetEventOnCompletion(value, e), "a wait");
            WaitForSingleObject(e, INFINITE);
            CloseHandle(e);
        }
        must(device->GetDeviceRemovedReason(), "the device is whole");
    }
    std::uint32_t messages(std::string* first) {
        if (said == nullptr) {
            return 0;
        }
        const UINT64 count = said->GetNumStoredMessages();
        for (UINT64 n = 0; n < count && n < 3; ++n) {
            SIZE_T size = 0;
            said->GetMessage(n, nullptr, &size);
            std::vector<std::byte> bytes(size);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
            said->GetMessage(n, m, &size);
            if (first == nullptr) {
                std::printf("  %s\n", m->pDescription);
            } else if (n == 0) {
                *first = m->pDescription;
            }
        }
        said->ClearStoredMessages();
        return static_cast<std::uint32_t>(count);
    }

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue> said;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> memory;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 value = 0;
    ComPtr<ID3D12DescriptorHeap> heap, hidden;
    ComPtr<ID3D12Resource> room;
    std::byte* mapped = nullptr;
    std::size_t used = 0;
    UINT next = 1, step_ = 0;
    std::map<GpuImage, ComPtr<ID3D12Resource>> images;
    std::vector<ComPtr<IUnknown>> kept;

    const GpuPlan* plan = nullptr;
    const GpuScene* scene_ = nullptr;
    const GpuScene::Picture* picture = nullptr;
    const EnhancedView* view = nullptr;
    Shown* shown = nullptr;
    Scene tables{};
    std::vector<GpuCaster> casters_;
    Back light_back, about_back;
};

}  // namespace

// The folder of the importer's golden files, and another for the pictures.
int main(int argc, char** argv) {
    GpuScene::folder = argc > 1 ? argv[1] : ".";
    TestHost host;
    if (!host.start()) {
        std::printf("NOT RUN: this Windows' software device has no shader model 6.6\n");
        return 77;  // nothing was judged: skipped, never passed
    }
    std::printf("Direct3D 12 on the software device, the API's own checks %s\n", host.checks() ? "on" : "not installed");
    const WalkGpu walk = [&](const GpuPlan& p, const GpuScene& s, const GpuScene::Picture& pic, const EnhancedView& v) { return host.walk(p, s, pic, v); };
    the_picture("d3d12", walk, [&] { host.forget(); }, argc > 2 ? argv[2] : "");
    the_planted_list("d3d12", walk, [&] { host.forget(); }, host.checks());
#if defined(GALAXY_PBR_SEAT)
    expect(host.walker.grown() > 0, "the descriptor ring grew in the middle of a list: " + std::to_string(host.walker.grown()));
#endif
    return result();
}
