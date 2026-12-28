// A mod's native call as the renderer makes it (native_call_pass.h): what the barriers round it name and in which order;
// the same on a device of its own, Direct3D 12's software one with its debug layer, in both barrier models, with a mod
// that changes the target's state and gives it back; what Vulkan's commands are given (no device: the barrier call is this
// test's); and the shapes the tracer draws in the mod's place, in each picture one of the two (core/traced_shapes.h).

#define VOLK_IMPLEMENTATION
#include "galaxy/render/vk/vk_context.h"
#include "render/core/traced_shapes.h"
#include "render/native_call_d3d12.h"
#include "render/vk/native_call_vk.h"

#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace galaxy::render;
using Microsoft::WRL::ComPtr;

int s_failed = 0;

void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what.c_str());
        ++s_failed;
    }
}

// ---- The order, by itself.

struct Told {
    std::string log;
    void wait_all() { log += "wait "; }
    void change(NativeTarget target, gpu::Use from, gpu::Use to) {
        log += target == NativeTarget::Colour ? "colour" : "depth";
        log += "(" + std::to_string(static_cast<int>(from)) + ">" + std::to_string(static_cast<int>(to)) + ") ";
    }
    void issue() { log += "issue "; }
    void give(bool depth) { log += depth ? "give both " : "give "; }
    void take(bool depth) { log += depth ? "take both " : "take "; }
};

void order() {
    const auto change = [](const char* name, gpu::Use from, gpu::Use to) {
        return std::string(name) + "(" + std::to_string(static_cast<int>(from)) + ">" + std::to_string(static_cast<int>(to)) + ") ";
    };
    Told with;
    native_call_pass(with, true, [&] { with.log += "call "; });
    expect(with.log == "wait " + change("colour", kRestColour, kContractColour) + change("depth", kRestDepth, kContractDepth) + "issue give both call take both wait " +
                           change("depth", kContractDepth, kRestDepth) + change("colour", kContractColour, kRestColour) + "issue ",
           "in the scene: all waited for and both targets handed over, then taken back: " + with.log);
    Told without;
    native_call_pass(without, false, [&] { without.log += "call "; });
    expect(without.log.find("depth") == std::string::npos && without.log.find("issue give call take wait ") != std::string::npos,
           "over the picture shown there is no depth to hand over: " + without.log);
}

// ---- Direct3D 12.

void device(bool enhanced) {
    const std::string model = enhanced ? "enhanced barriers: " : "state barriers: ";
    ComPtr<ID3D12Debug> debug;
    const bool watched = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
    if (watched) {
        debug->EnableDebugLayer();
    }
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> made;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&made)))) {
        expect(false, model + "a software device");
        return;
    }
    ComPtr<ID3D12Device10> newest;
    if (enhanced) {
        D3D12_FEATURE_DATA_D3D12_OPTIONS12 options{};
        if (FAILED(made.As(&newest)) || FAILED(made->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options, sizeof(options))) ||
            !options.EnhancedBarriersSupported) {
            std::printf("not run: the software device of this Windows has no enhanced barriers\n");
            return;
        }
        BarrierPath::device = newest.Get();
    }
    ComPtr<ID3D12InfoQueue> said;
    if (watched) {
        (void)made.As(&said);
    }
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> colours, depths;
    ComPtr<ID3D12Fence> fence;
    const D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT, 0, D3D12_COMMAND_QUEUE_FLAG_NONE, 0};
    const D3D12_DESCRIPTOR_HEAP_DESC colour_heap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    const D3D12_DESCRIPTOR_HEAP_DESC depth_heap{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    bool ok = SUCCEEDED(made->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) &&
              SUCCEEDED(made->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
              SUCCEEDED(made->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))) &&
              SUCCEEDED(made->CreateDescriptorHeap(&colour_heap, IID_PPV_ARGS(&colours))) &&
              SUCCEEDED(made->CreateDescriptorHeap(&depth_heap, IID_PPV_ARGS(&depths))) &&
              SUCCEEDED(made->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    expect(ok, model + "a queue and a list");
    if (!ok) {
        BarrierPath::device = nullptr;
        return;
    }
    constexpr UINT kSize = 64u;
    D3D12_HEAP_PROPERTIES own{}, read{};
    own.Type = D3D12_HEAP_TYPE_DEFAULT;
    read.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = kSize;
    desc.Height = kSize;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE clear{};
    clear.Format = desc.Format;
    clear.Color[2] = 1.0f;
    clear.Color[3] = 1.0f;
    ComPtr<ID3D12Resource> colour, depth, back;
    ok = SUCCEEDED(create_texture(made.Get(), &own, D3D12_HEAP_FLAG_NONE, &desc, kRestColour, &clear, IID_PPV_ARGS(&colour)));
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE far_away{};
    far_away.Format = desc.Format;
    ok = ok && SUCCEEDED(create_texture(made.Get(), &own, D3D12_HEAP_FLAG_NONE, &desc, kRestDepth, &far_away, IID_PPV_ARGS(&depth)));
    D3D12_RESOURCE_DESC bytes{};
    bytes.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bytes.Width = std::uint64_t{D3D12_TEXTURE_DATA_PITCH_ALIGNMENT} * kSize;
    bytes.Height = 1;
    bytes.DepthOrArraySize = 1;
    bytes.MipLevels = 1;
    bytes.SampleDesc.Count = 1;
    bytes.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ok = ok && SUCCEEDED(made->CreateCommittedResource(&read, D3D12_HEAP_FLAG_NONE, &bytes, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&back)));
    expect(ok, model + "a target, a depth and a buffer to read");
    if (!ok) {
        BarrierPath::device = nullptr;
        return;
    }
    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = colours->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = depths->GetCPUDescriptorHandleForHeapStart();
    made->CreateRenderTargetView(colour.Get(), nullptr, rtv);
    made->CreateDepthStencilView(depth.Get(), nullptr, dsv);
    const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f}, green[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    list->ClearRenderTargetView(rtv, blue, 0, nullptr);
    NativeCallD3D12 barriers{list.Get(), colour.Get(), depth.Get()};
    bool called = false;
    native_call_pass(barriers, true, [&] {
        // The mod: it draws, takes each target to another state and back by state barriers, as the contract lets it.
        called = true;
        list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0.0f, 0, 0, nullptr);
        list->ClearRenderTargetView(rtv, green, 0, nullptr);
        D3D12_RESOURCE_BARRIER turn{};
        turn.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        turn.Transition.pResource = colour.Get();
        turn.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        turn.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        turn.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &turn);
        std::swap(turn.Transition.StateBefore, turn.Transition.StateAfter);
        list->ResourceBarrier(1, &turn);
        turn.Transition.pResource = depth.Get();
        turn.Transition.StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        turn.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        list->ResourceBarrier(1, &turn);
        std::swap(turn.Transition.StateBefore, turn.Transition.StateAfter);
        list->ResourceBarrier(1, &turn);
    });
    // The host goes on: the target as it rests becomes its copy's source.
    BarriersD3D12 after{list.Get()};
    after.texture(colour.Get(), kRestColour, gpu::Use::CopySource);
    after.issue();
    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
    from.pResource = colour.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    to.pResource = back.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT};
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    ok = SUCCEEDED(list->Close());
    if (ok) {
        ID3D12CommandList* const lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        ok = SUCCEEDED(queue->Signal(fence.Get(), 1)) && SUCCEEDED(fence->SetEventOnCompletion(1, nullptr));
    }
    expect(ok && called && made->GetDeviceRemovedReason() == S_OK, model + "the list is recorded and drawn");
    void* mapped = nullptr;
    if (ok && SUCCEEDED(back->Map(0, nullptr, &mapped))) {
        const auto* const pixel = static_cast<const unsigned char*>(mapped);
        expect(pixel[0] == 0 && pixel[1] == 255 && pixel[2] == 0, model + "what the mod drew over the host's is in the picture");
        back->Unmap(0, nullptr);
    }
    if (said) {
        for (UINT64 i = 0; i < said->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            (void)said->GetMessage(i, nullptr, &size);
            std::vector<unsigned char> room(size);
            auto* const message = reinterpret_cast<D3D12_MESSAGE*>(room.data());
            if (SUCCEEDED(said->GetMessage(i, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING &&
                message->ID != D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE) {  // a slower clear, not a wrong one
                expect(false, model + "the debug layer says: " + message->pDescription);
            }
        }
    } else {
        std::printf("not checked: the debug layer is not installed here\n");
    }
    BarrierPath::device = nullptr;
}

// ---- Vulkan: the barriers as the command buffer is given them.

struct Given {
    std::vector<VkMemoryBarrier2> memory;
    std::vector<VkImageMemoryBarrier2> images;
};
std::vector<Given> s_given;

VKAPI_ATTR void VKAPI_CALL take(VkCommandBuffer, const VkDependencyInfo* info) {
    Given given;
    given.memory.assign(info->pMemoryBarriers, info->pMemoryBarriers + info->memoryBarrierCount);
    given.images.assign(info->pImageMemoryBarriers, info->pImageMemoryBarriers + info->imageMemoryBarrierCount);
    s_given.push_back(std::move(given));
}

void vulkan() {
    const auto colour = reinterpret_cast<VkImage>(std::uintptr_t{0x10});
    const auto depth = reinterpret_cast<VkImage>(std::uintptr_t{0x20});
    NativeCallVk barriers{nullptr, &take, colour, depth, VK_IMAGE_ASPECT_DEPTH_BIT};
    std::size_t before = 0;
    native_call_pass(barriers, true, [&] { before = s_given.size(); });
    expect(before == 1u && s_given.size() == 2u, "Vulkan: one barrier before the call and one after");
    for (const Given& given : s_given) {
        const bool all = given.memory.size() == 1u && given.memory[0].srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT &&
                         given.memory[0].dstStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT &&
                         given.memory[0].srcAccessMask == VK_ACCESS_2_MEMORY_WRITE_BIT &&
                         given.memory[0].dstAccessMask == (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        expect(all, "Vulkan: every write before it is finished and visible to everything after it");
        expect(given.images.empty(), "Vulkan: no layout changes while the targets rest as the contract wants them");
    }
    // A target that rested otherwise would change its layout on the way in and back on the way out.
    s_given.clear();
    barriers.change(NativeTarget::Colour, gpu::Use::PixelRead, kContractColour);
    barriers.change(NativeTarget::Depth, gpu::Use::DepthRead, kContractDepth);
    barriers.issue();
    expect(s_given.size() == 1u && s_given[0].images.size() == 2u && s_given[0].images[0].image == colour &&
               s_given[0].images[0].oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
               s_given[0].images[0].newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
               s_given[0].images[1].newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL &&
               s_given[0].images[1].subresourceRange.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT,
           "Vulkan: a changed use is a changed layout");
}

// ---- The shapes the tracer draws.

void shapes() {
    NebulaFrameItem shape{}, world{};
    shape.flags = NEBULA_ITEM_TRACED | NEBULA_ITEM_ONE_MATRIX | NEBULA_ITEM_INDEXED;
    world.flags = NEBULA_ITEM_ONE_MATRIX | NEBULA_ITEM_INDEXED | NEBULA_CATEGORY_SKY << NEBULA_ITEM_CATEGORY_SHIFT;
    expect(core::traced_shape(shape) && !core::traced_shape(world), "a mod's shape is known by its item");
    expect(core::item_in_picture(shape, true) && !core::item_in_picture(shape, false), "the host draws it where the tracer lights the picture alone");
    expect(core::item_in_picture(world, true) && core::item_in_picture(world, false), "and everything else in both");
    NebulaFrameItem far_item = world;
    far_item.flags |= NEBULA_ITEM_FAR;
    expect(!core::item_in_picture(far_item, false, true) && core::item_in_picture(far_item, false, false) &&
               core::item_in_picture(far_item, true, true) && core::item_in_picture(world, false, true),
           "at the console's draw distance a far item is left out, never traced and never another item");
}

}  // namespace

int main() {
    order();
    vulkan();
    shapes();
    device(false);
    device(true);
    if (s_failed == 0) {
        std::printf("native call pass tests passed\n");
    }
    return s_failed == 0 ? 0 : 1;
}
