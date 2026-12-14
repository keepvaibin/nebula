// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_mtl.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>
#include <tuple>

namespace galaxy::pbr {
namespace {

MTLPixelFormat format_of(GpuFormat format) {
    switch (format) {
        case GpuFormat::R8: return MTLPixelFormatR8Unorm;
        case GpuFormat::Rg8: return MTLPixelFormatRG8Unorm;
        case GpuFormat::R16: return MTLPixelFormatR16Unorm;
        case GpuFormat::R32f: return MTLPixelFormatR32Float;
        case GpuFormat::R32ui: return MTLPixelFormatR32Uint;
        case GpuFormat::D16: return MTLPixelFormatDepth16Unorm;
        case GpuFormat::D32: return MTLPixelFormatDepth32Float;
        case GpuFormat::Rgba8: return MTLPixelFormatRGBA8Unorm;
        case GpuFormat::Rg11b10f: return MTLPixelFormatRG11B10Float;
        case GpuFormat::Rgb9e5: return MTLPixelFormatRGB9E5Float;
        case GpuFormat::Rg32f: return MTLPixelFormatRG32Float;
        case GpuFormat::Rgba16f: return MTLPixelFormatRGBA16Float;
        case GpuFormat::Buffer: break;
    }
    return MTLPixelFormatInvalid;
}
bool depth(GpuFormat format) { return format == GpuFormat::D16 || format == GpuFormat::D32; }

// As sky_post_vk.cpp: a scene's samplers are the wrapping one, the clamping one and the one that compares; the others'
// are the last two.
std::uint32_t sampler_of(bool scene, std::uint32_t number) {
    constexpr GpuSampler kScene[3] = {GpuSampler::LinearWrap, GpuSampler::LinearClamp, GpuSampler::NoNearer};
    constexpr GpuSampler kPlain[3] = {GpuSampler::LinearClamp, GpuSampler::NoNearer, GpuSampler::NoNearer};
    return static_cast<std::uint32_t>(scene ? kScene[std::min(number, 2u)] : kPlain[std::min(number, 2u)]);
}

// The scene's registers, as compile_pbr_shaders.py places them first: b0, t1, t21 to t29, the textures of space 1 (one
// buffer of handles) and s0.
struct Want {
    char reg_class;
    std::uint32_t reg, space;
    char kind;
};
std::vector<Want> scene_wants() {
    std::vector<Want> out{{'b', 0, 0, 'b'}, {'t', 1, 0, 'b'}};
    for (std::uint32_t n = 21; n < 30; ++n) {
        out.push_back({'t', n, 0, 'b'});
    }
    out.push_back({'t', 0, 1, 'b'});
    out.push_back({'s', 0, 0, 's'});
    return out;
}
bool scene_register(char reg_class, std::uint32_t reg, std::uint32_t space) {
    return (reg_class == 'b' && reg == 0 && space == 0) || (reg_class == 't' && space == 1 && reg == 0) ||
           (reg_class == 't' && space == 0 && (reg == 1 || (reg >= 21 && reg < 30))) || (reg_class == 's' && reg == 0 && space == 0);
}
// What the list binds of a program, where Metal has it.
std::vector<Want> wants_of(const GpuProgram& p, bool casters) {
    std::vector<Want> out = p.scene ? scene_wants() : std::vector<Want>{};
    for (const GpuRegister& r : gpu_registers(p)) {
        switch (r.use) {
            case GpuUse::Constants: out.push_back({'b', r.number, 0, 'b'}); break;
            case GpuUse::Read: out.push_back({'t', r.number, 0, r.buffer ? 'b' : 't'}); break;
            case GpuUse::Write: out.push_back({'u', r.number, 0, r.buffer ? 'b' : 't'}); break;
            case GpuUse::Sampler: out.push_back({'s', r.number, 0, 's'}); break;
        }
    }
    if (casters) {
        out.push_back({'b', 2, 0, 'b'});  // the draw's constants (GpuCasterDraw)
    }
    return out;
}
// Empty: the program's table binds exactly what the list does, each in the kind of argument it is, no two at one place.
std::string table_fault(const GpuProgram& p, std::span<const PbrMslBinding> table, bool casters) {
    const std::vector<Want> wants = wants_of(p, casters);
    const auto name = [](char c, std::uint32_t reg, std::uint32_t space) {
        return std::string(1, c) + std::to_string(reg) + (space == 0 ? "" : " (space" + std::to_string(space) + ")");
    };
    for (const Want& w : wants) {
        const auto at = std::find_if(table.begin(), table.end(), [&](const PbrMslBinding& b) { return b.reg_class == w.reg_class && b.reg == w.reg && b.space == w.space; });
        if (at == table.end()) {
            return name(w.reg_class, w.reg, w.space) + " has no place in its MSL's table";
        }
        if (at->kind != w.kind) {
            return name(w.reg_class, w.reg, w.space) + " is a " + (at->kind == 'b' ? "buffer" : at->kind == 't' ? "texture" : "sampler") + " in its MSL's table";
        }
    }
    for (const PbrMslBinding& b : table) {
        if (std::none_of(wants.begin(), wants.end(), [&](const Want& w) { return b.reg_class == w.reg_class && b.reg == w.reg && b.space == w.space; })) {
            return name(b.reg_class, b.reg, b.space) + " is bound by its MSL but not by the list";
        }
        if (std::count_if(table.begin(), table.end(), [&](const PbrMslBinding& o) { return o.kind == b.kind && o.index == b.index; }) != 1) {
            return "two registers share Metal's " + std::string(1, b.kind) + std::to_string(b.index);
        }
    }
    return {};
}

// A square of a depth map to 1: a triangle over the viewport at the far plane, the depth written whatever was there.
constexpr const char* kClearSquare = R"(#include <metal_stdlib>
using namespace metal;
struct ClearOut { float4 position [[position]]; };
vertex ClearOut clear_square(uint n [[vertex_id]]) {
    const float2 p = float2(float((n << 1) & 2u), float(n & 2u));
    ClearOut o;
    o.position = float4(p * 2.0 - 1.0, 1.0, 1.0);
    return o;
}
)";

id<MTLFunction> function_of(id<MTLDevice> device, std::string_view text, NSString* name, std::string& why, const std::string& label) API_AVAILABLE(macos(14.0), ios(17.0)) {
    NSString* source = [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
    MTLCompileOptions* options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion3_1;
    NSError* error = nil;
    id<MTLLibrary> library = source != nil ? [device newLibraryWithSource:source options:options error:&error] : nil;
    id<MTLFunction> function = library != nil ? [library newFunctionWithName:name] : nil;
    if (function == nil) {
        why = label + ": its MSL does not compile" + (error != nil ? std::string(": ") + error.localizedDescription.UTF8String : std::string());
    }
    return function;
}

}  // namespace

bool SkyPostMtl::start(id<MTLDevice> device, const ShaderMsl& shaders, std::string& why, bool encoders) {
    const auto refused = [&](const std::string& what) {
        why = what;
        programs_.clear();
        device_ = nil;
        return false;
    };
    if (device == nil) {
        return refused("no Metal device");
    }
    if (!([device supportsFamily:MTLGPUFamilyApple7] || [device supportsFamily:MTLGPUFamilyMac2]) || device.argumentBuffersSupport != MTLArgumentBuffersTier2) {
        return refused("this GPU has no argument buffers of tier 2 (the scene's textures are one table of their handles)");
    }
    if (@available(macOS 14.0, iOS 17.0, *)) {
        device_ = device;
        encoders_ = encoders;
        for (std::uint32_t n = 0; n < 3; ++n) {
            const auto kind = static_cast<GpuSampler>(n);
            MTLSamplerDescriptor* s = [MTLSamplerDescriptor new];
            s.minFilter = s.magFilter = MTLSamplerMinMagFilterLinear;
            s.mipFilter = kind == GpuSampler::NoNearer ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
            s.sAddressMode = s.tAddressMode = s.rAddressMode = kind == GpuSampler::LinearWrap ? MTLSamplerAddressModeRepeat : MTLSamplerAddressModeClampToEdge;
            s.compareFunction = kind == GpuSampler::NoNearer ? MTLCompareFunctionLessEqual : MTLCompareFunctionNever;
            samplers_[n] = [device newSamplerStateWithDescriptor:s];
            if (samplers_[n] == nil) {
                return refused("the passes' samplers were refused");
            }
        }
        for (const GpuProgram& p : gpu_programs()) {
            const std::string name = std::string(p.file) + " " + p.entry;
            const std::optional<PbrMsl> msl = shaders(p.file, p.entry);
            if (!msl) {
                return refused(name + " is not in this build");
            }
            if (const std::string fault = table_fault(p, msl->bindings, false); !fault.empty()) {
                return refused(name + ": " + fault);
            }
            id<MTLFunction> function = function_of(device, msl->text, @"main0", why, name);
            if (function == nil) {
                return refused(why);
            }
            MTLComputePipelineDescriptor* d = [MTLComputePipelineDescriptor new];
            d.computeFunction = function;
            d.label = [NSString stringWithUTF8String:name.c_str()];
            NSError* error = nil;
            Program& made = programs_[{p.file, p.entry}];
            made.pipeline = [device newComputePipelineStateWithDescriptor:d options:MTLPipelineOptionNone reflection:nil error:&error];
            made.threads = MTLSizeMake(msl->threads[0], msl->threads[1], msl->threads[2]);
            made.bindings.assign(msl->bindings.begin(), msl->bindings.end());
            const std::uint64_t group = std::uint64_t{msl->threads[0]} * msl->threads[1] * msl->threads[2];
            if (made.pipeline == nil) {
                return refused(name + " was refused" + (error != nil ? std::string(": ") + error.localizedDescription.UTF8String : std::string()));
            }
            if (group == 0 || group > made.pipeline.maxTotalThreadsPerThreadgroup) {
                return refused(name + ": its threadgroup is larger than the pipeline takes");
            }
        }
        if (!start_casters(shaders, why)) {
            return refused(why);
        }
        return true;
    }
    return refused("the passes' MSL 3.1 needs macOS 14 or iOS 17");
}

bool SkyPostMtl::start_casters(const ShaderMsl& shaders, std::string& why) {
    if (@available(macOS 14.0, iOS 17.0, *)) {
        const std::span<const GpuProgram, 2> programs = gpu_caster_programs();
        id<MTLFunction> functions[2] = {};
        for (std::uint32_t n = 0; n < 2; ++n) {
            const std::string name = std::string(programs[n].file) + " " + programs[n].entry;
            const std::optional<PbrMsl> msl = shaders(programs[n].file, programs[n].entry);
            if (!msl) {
                why = name + " is not in this build";
                return false;
            }
            if (const std::string fault = table_fault(programs[n], msl->bindings, true); !fault.empty()) {
                why = name + ": " + fault;
                return false;
            }
            if (n == 0) {
                cast_bindings_.assign(msl->bindings.begin(), msl->bindings.end());
            } else if (!std::equal(cast_bindings_.begin(), cast_bindings_.end(), msl->bindings.begin(), msl->bindings.end(), [](const PbrMslBinding& a, const PbrMslBinding& b) {
                           return std::tie(a.reg_class, a.reg, a.space, a.kind, a.index) == std::tie(b.reg_class, b.reg, b.space, b.kind, b.index);
                       })) {
                why = name + ": its table differs from the vertex program's";
                return false;
            }
            functions[n] = function_of(device_, msl->text, @"main0", why, name);
            if (functions[n] == nil) {
                return false;
            }
        }
        id<MTLFunction> clear = function_of(device_, kClearSquare, @"clear_square", why, "the maps' clear");
        if (clear == nil) {
            return false;
        }
        for (std::uint32_t n = 0; n < 6; ++n) {
            const bool d16 = n % 2 == 1;
            MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = n < 2 ? clear : functions[0];
            d.fragmentFunction = n >= 4 ? functions[1] : nil;
            d.depthAttachmentPixelFormat = d16 ? MTLPixelFormatDepth16Unorm : MTLPixelFormatDepth32Float;
            d.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
            d.label = n < 2 ? @"sky and post: a map's square cleared" : @"sky and post: casters";
            NSError* error = nil;
            id<MTLRenderPipelineState> made = [device_ newRenderPipelineStateWithDescriptor:d error:&error];
            if (made == nil) {
                why = std::string(n < 2 ? "the maps' clear" : "casters.hlsl") + " was refused" + (error != nil ? std::string(": ") + error.localizedDescription.UTF8String : std::string());
                return false;
            }
            (n < 2 ? clears_[n] : casters_[d16 ? 1 : 0][n >= 4 ? 1 : 0]) = made;
        }
        MTLDepthStencilDescriptor* ds = [MTLDepthStencilDescriptor new];
        ds.depthWriteEnabled = YES;
        ds.depthCompareFunction = MTLCompareFunctionLess;
        nearer_ = [device_ newDepthStencilStateWithDescriptor:ds];
        ds.depthCompareFunction = MTLCompareFunctionAlways;
        always_ = [device_ newDepthStencilStateWithDescriptor:ds];
        if (nearer_ == nil || always_ == nil) {
            why = "the maps' depth states were refused";
            return false;
        }
        return true;
    }
    why = "the passes' MSL 3.1 needs macOS 14 or iOS 17";
    return false;
}

void SkyPostMtl::drop(Made& made, MtlHost& host) {
    MtlHost::Gone gone;
    for (auto& [levels, view] : made.views) {
        gone.views.push_back(view);
    }
    made.views.clear();
    gone.texture = made.texture;
    gone.buffer = made.buffer;
    made.texture = nil;
    made.buffer = nil;
    host.release(std::move(gone));
}

void SkyPostMtl::forget(MtlHost& host) {
    end_encoder();
    for (auto& [image, made] : made_) {
        drop(made, host);
    }
    made_.clear();
    plan_ = nullptr;
}

void SkyPostMtl::stop(MtlHost& host) {
    if (device_ == nil) {
        return;
    }
    forget(host);
    programs_.clear();
    for (auto& kind : casters_) {
        kind[0] = kind[1] = nil;
    }
    clears_[0] = clears_[1] = nil;
    nearer_ = always_ = nil;
    for (__strong id<MTLSamplerState>& s : samplers_) {
        s = nil;
    }
    cast_bindings_.clear();
    device_ = nil;
}

id<MTLTexture> SkyPostMtl::image(GpuImage image) const {
    const auto at = made_.find(image);
    return at == made_.end() ? nil : at->second.texture;
}
id<MTLBuffer> SkyPostMtl::buffer(GpuImage image) const {
    const auto at = made_.find(image);
    return at == made_.end() ? nil : at->second.buffer;
}

bool SkyPostMtl::make(const GpuTarget& t, MtlHost& host, Made& out) {
    out.target = t;
    if (t.shape == GpuShape::Buffer) {
        out.buffer = host.make(t.width, gpu_image_name(t.image));
        return out.buffer != nil;
    }
    MTLTextureDescriptor* d = [MTLTextureDescriptor new];
    switch (t.shape) {
        case GpuShape::Cube:
            d.textureType = t.layers > 6 ? MTLTextureTypeCubeArray : MTLTextureTypeCube;
            d.arrayLength = std::max(t.layers / 6, 1u);
            break;
        case GpuShape::Array:
            d.textureType = MTLTextureType2DArray;
            d.arrayLength = t.layers;
            break;
        case GpuShape::Plane:
        case GpuShape::Buffer: d.textureType = MTLTextureType2D; break;
    }
    d.pixelFormat = format_of(t.format);
    d.width = t.width;
    d.height = t.height;
    d.mipmapLevelCount = t.levels;
    d.storageMode = MTLStorageModePrivate;
    d.usage = MTLTextureUsageShaderRead;
    if (depth(t.format)) {
        d.usage |= MTLTextureUsageRenderTarget;
    } else if (t.format != GpuFormat::Rgb9e5) {
        d.usage |= MTLTextureUsageShaderWrite;
    }
    out.texture = host.make(d, gpu_image_name(t.image));
    return out.texture != nil;
}

// `levels` 0: from `level` on. A written view is one level, every layer (a cube's faces as an array, as a program writes
// them).
id<MTLTexture> SkyPostMtl::view_of(Made& made, std::uint32_t level, std::uint32_t levels, bool write) {
    const GpuTarget& t = made.target;
    const std::uint32_t many = write ? 1 : levels == 0 ? t.levels - level : levels;
    __strong id<MTLTexture>& view = made.views[{level, many | (write ? kWritten : 0u)}];
    if (view == nil) {
        MTLTextureType type = MTLTextureType2D;
        if (t.shape == GpuShape::Array || (write && t.shape == GpuShape::Cube)) {
            type = MTLTextureType2DArray;
        } else if (t.shape == GpuShape::Cube) {
            type = t.layers > 6 ? MTLTextureTypeCubeArray : MTLTextureTypeCube;
        }
        view = [made.texture newTextureViewWithPixelFormat:made.texture.pixelFormat
                                               textureType:type
                                                    levels:NSMakeRange(level, many)
                                                    slices:NSMakeRange(0, t.shape == GpuShape::Plane ? 1 : t.layers)];
    }
    return view;
}

id<MTLComputeCommandEncoder> SkyPostMtl::compute_encoder(id<MTLCommandBuffer> commands, MtlHost&) {
    if (encoder_ == nil) {
        encoder_ = [commands computeCommandEncoderWithDispatchType:MTLDispatchTypeSerial];
        encoder_.label = @"sky and post";
        resident_ = dispatched_ = false;
    }
    return encoder_;
}

void SkyPostMtl::end_encoder() {
    if (encoder_ != nil) {
        [encoder_ endEncoding];
        encoder_ = nil;
    }
    resident_ = dispatched_ = false;
}

bool SkyPostMtl::fill(id<MTLCommandBuffer> commands, const GpuFill& f, MtlHost& host) {
    const Made& to = made_.at(f.image);
    const MtlHost::Room room = host.upload(f.bytes.size(), 16);
    if (room.cpu == nullptr) {
        return false;
    }
    std::memcpy(room.cpu, f.bytes.data(), f.bytes.size());
    end_encoder();
    id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
    blit.label = @"sky and post: fill";
    if (to.buffer != nil) {
        [blit copyFromBuffer:room.buffer sourceOffset:room.offset toBuffer:to.buffer destinationOffset:0 size:f.bytes.size()];
    } else {
        const std::uint32_t width = std::max(to.target.width >> f.level, 1u), height = std::max(to.target.height >> f.level, 1u);
        [blit copyFromBuffer:room.buffer
                   sourceOffset:room.offset
              sourceBytesPerRow:f.row
            sourceBytesPerImage:std::size_t{f.row} * height
                     sourceSize:MTLSizeMake(width, height, 1)
                      toTexture:to.texture
               destinationSlice:f.layer
               destinationLevel:f.level
              destinationOrigin:MTLOriginMake(0, 0, 0)];
    }
    [blit endEncoding];
    return true;
}

bool SkyPostMtl::compute(id<MTLCommandBuffer> commands, const GpuPass& p, MtlHost& host, std::string& why) {
    const Program& program = programs_.at({p.file, p.entry});
    const std::string name = std::string(p.file) + " " + p.entry;
    id<MTLComputeCommandEncoder> encoder = compute_encoder(commands, host);
    if (dispatched_ && !p.changes.empty()) {
        // A change of use: what the passes before wrote is whole for this one, in memory Metal does not track too.
        [encoder memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];
    }
    MtlHost::Scene scene;
    if (p.scene) {
        scene = host.scene();
        if (!resident_ && scene.compute_resident) {
            scene.compute_resident(encoder);
        }
        resident_ = true;
    }
    [encoder setComputePipelineState:program.pipeline];
    std::uint32_t bound = 0;
    for (const PbrMslBinding& b : program.bindings) {
        const auto set_buffer = [&](id<MTLBuffer> buffer, std::uint64_t offset) { [encoder setBuffer:buffer offset:offset atIndex:b.index]; };
        if (b.kind == 's') {
            [encoder setSamplerState:samplers_[sampler_of(p.scene, b.reg)] atIndex:b.index];
            continue;
        }
        if (p.scene && scene_register(b.reg_class, b.reg, b.space)) {
            if (b.space == 1) {
                set_buffer(scene.textures.buffer, scene.textures.offset);
            } else if (b.reg_class == 'b') {
                set_buffer(scene.frame.buffer, scene.frame.offset);
            } else if (b.reg == 1) {
                set_buffer(scene.items.buffer, scene.items.offset);
            } else {
                const MtlHost::Buffer& mesh = scene.meshes[b.reg - 21];
                mesh.buffer != nil ? set_buffer(mesh.buffer, mesh.offset) : set_buffer(scene.items.buffer, scene.items.offset);
            }
            continue;
        }
        const GpuUse use = b.reg_class == 'b' ? GpuUse::Constants : b.reg_class == 'u' ? GpuUse::Write : GpuUse::Read;
        const auto bind = std::find_if(p.binds.begin(), p.binds.end(), [&](const GpuBind& g) { return g.use == use && g.number == b.reg; });
        if (bind == p.binds.end()) {
            why = name + " is given nothing for " + std::string(1, b.reg_class) + std::to_string(b.reg);
            return false;
        }
        ++bound;
        if (use == GpuUse::Constants) {
            set_buffer(constants_.buffer, constants_.offset + bind->at);
            continue;
        }
        const auto own = made_.find(bind->image);
        const bool write = use == GpuUse::Write;
        if (own != made_.end() && own->second.buffer != nil) {
            if (b.kind != 'b') {
                why = name + ": the " + gpu_image_name(bind->image) + " is a buffer at a texture's place";
                return false;
            }
            set_buffer(own->second.buffer, 0);
            continue;
        }
        if (b.kind != 't') {
            why = name + ": the " + gpu_image_name(bind->image) + " is an image at a buffer's place";
            return false;
        }
        id<MTLTexture> texture = own != made_.end() ? view_of(own->second, bind->level, bind->levels, write) : host.image(bind->image);
        if (texture == nil) {
            why = name + ": no " + gpu_image_name(bind->image);
            return false;
        }
        [encoder setTexture:texture atIndex:b.index];
    }
    const auto counted = static_cast<std::uint32_t>(std::count_if(p.binds.begin(), p.binds.end(), [](const GpuBind& g) { return g.use != GpuUse::Sampler; }));
    if (bound != counted) {
        why = name + ": the list binds " + std::to_string(counted) + " registers, its MSL's table " + std::to_string(bound) + " of them";
        return false;
    }
    [encoder dispatchThreadgroups:MTLSizeMake(p.groups[0], p.groups[1], p.groups[2]) threadsPerThreadgroup:program.threads];
    dispatched_ = true;
    return true;
}

bool SkyPostMtl::shadows(id<MTLCommandBuffer> commands, const Made& map, std::uint32_t slice, std::uint32_t x, std::uint32_t y, std::uint32_t side,
                         const float4 (&clip)[4], MtlHost& host) {
    end_encoder();
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.depthAttachment.texture = map.texture;
    pass.depthAttachment.slice = slice;
    // What was drawn before stays: a lamp's map is one square of an atlas, and is cleared by itself.
    pass.depthAttachment.loadAction = MTLLoadActionLoad;
    pass.depthAttachment.storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    if (encoder == nil) {
        return false;
    }
    encoder.label = @"sky and post: a shadow map";
    const bool d16 = map.target.format == GpuFormat::D16;
    // Up is up as the rows have it, as on Direct3D: Metal's clip space is the same.
    const MTLViewport port{static_cast<double>(x), static_cast<double>(y), static_cast<double>(side), static_cast<double>(side), 0.0, 1.0};
    [encoder setViewport:port];
    [encoder setScissorRect:MTLScissorRect{x, y, side, side}];
    [encoder setDepthClipMode:MTLDepthClipModeClamp];  // what stands nearer the light than the map is held at its edge
    [encoder setCullMode:MTLCullModeNone];
    [encoder setRenderPipelineState:clears_[d16 ? 1 : 0]];
    [encoder setDepthStencilState:always_];
    [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];

    const MtlHost::Scene scene = host.scene();
    if (scene.render_resident) {
        scene.render_resident(encoder);
    }
    // The draw's constants as the program's buffer has them: a whole row of sixteen bytes after the item.
    struct alignas(16) Draw {
        GpuCasterDraw draw;
    } draw{{{clip[0], clip[1], clip[2], clip[3]}, 0}};
    static_assert(sizeof(Draw) == 80);
    std::uint32_t draw_at = 0;
    for (const PbrMslBinding& b : cast_bindings_) {
        const auto both = [&](id<MTLBuffer> buffer, std::uint64_t offset) {
            [encoder setVertexBuffer:buffer offset:offset atIndex:b.index];
            [encoder setFragmentBuffer:buffer offset:offset atIndex:b.index];
        };
        if (b.kind == 's') {
            [encoder setVertexSamplerState:samplers_[sampler_of(true, b.reg)] atIndex:b.index];
            [encoder setFragmentSamplerState:samplers_[sampler_of(true, b.reg)] atIndex:b.index];
        } else if (b.space == 1) {
            both(scene.textures.buffer, scene.textures.offset);
        } else if (b.reg_class == 'b' && b.reg == 0) {
            both(scene.frame.buffer, scene.frame.offset);
        } else if (b.reg_class == 'b') {
            draw_at = b.index;  // b2
        } else if (b.reg == 1) {
            both(scene.items.buffer, scene.items.offset);
        } else {
            const MtlHost::Buffer& mesh = scene.meshes[b.reg - 21];
            mesh.buffer != nil ? both(mesh.buffer, mesh.offset) : both(scene.items.buffer, scene.items.offset);
        }
    }
    [encoder setDepthStencilState:nearer_];
    id<MTLRenderPipelineState> bound = nil;
    for (const GpuCaster& c : host.casters()) {
        if (c.triangles == 0 || !gpu_caster_in(clip, c)) {
            continue;
        }
        id<MTLRenderPipelineState> pipeline = casters_[d16 ? 1 : 0][c.holes ? 1 : 0];
        if (pipeline != bound) {
            [encoder setRenderPipelineState:bound = pipeline];
        }
        draw.draw.item = c.item;
        [encoder setVertexBytes:&draw length:sizeof draw atIndex:draw_at];
        [encoder setFragmentBytes:&draw length:sizeof draw atIndex:draw_at];
        [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:std::size_t{c.triangles} * 3];
    }
    [encoder endEncoding];
    return true;
}

bool SkyPostMtl::begin(const GpuPlan& plan, MtlHost& host, std::string& why) {
    plan_ = nullptr;
    end_encoder();
    for (auto at = made_.begin(); at != made_.end();) {
        const bool stays = std::find(plan.targets.begin(), plan.targets.end(), at->second.target) != plan.targets.end() &&
                           std::find(plan.fresh.begin(), plan.fresh.end(), at->first) == plan.fresh.end();
        if (!stays) {
            drop(at->second, host);
        }
        at = stays ? std::next(at) : made_.erase(at);
    }
    for (const GpuTarget& t : plan.targets) {
        if (!made_.contains(t.image) && !make(t, host, made_[t.image])) {
            why = std::string("no memory for the ") + gpu_image_name(t.image);
            drop(made_[t.image], host);
            made_.erase(t.image);
            return false;
        }
    }
    constants_ = host.upload(plan.constants.size(), 256);
    if (constants_.cpu == nullptr) {
        why = "no memory for the passes' constants";
        return false;
    }
    std::memcpy(constants_.cpu, plan.constants.data(), plan.constants.size());
    plan_ = &plan;
    at_ = 0;
    return true;
}

bool SkyPostMtl::next(id<MTLCommandBuffer> commands, MtlHost& host, const GpuPass*& step, std::string& why) {
    step = nullptr;
    if (plan_ == nullptr) {
        why = "no list was begun";
        return false;
    }
    const GpuPlan& plan = *plan_;
    const auto failed = [&](const std::string& what) {
        end_encoder();
        why = what;
        plan_ = nullptr;
        return false;
    };
    while (at_ < plan.passes.size()) {
        const GpuPass& p = plan.passes[at_++];
        if (p.work == GpuWork::Renderer) {
            end_encoder();
            step = &p;
            return true;
        }
        if (encoders_) {
            end_encoder();
        }
        host.mark(commands, p.part, false);
        switch (p.work) {
            case GpuWork::Fill:
                if (!fill(commands, plan.fills[p.index], host)) {
                    return failed(std::string("no memory to fill the ") + gpu_image_name(p.image));
                }
                break;
            case GpuWork::Clear: {
                end_encoder();
                id<MTLBuffer> to = made_.at(p.image).buffer;
                id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
                blit.label = @"sky and post: clear";
                [blit fillBuffer:to range:NSMakeRange(0, to.length) value:0];
                [blit endEncoding];
                break;
            }
            case GpuWork::SunMap:
            case GpuWork::LampFace: {
                const bool sun = p.work == GpuWork::SunMap;
                const Made& m = made_.at(p.image);
                std::uint32_t x = 0, y = 0, side = m.target.width, slice = 0;
                if (sun) {
                    slice = plan.enhanced.sun[p.index].map;
                } else {
                    const LampDraw& d = plan.enhanced.faces[p.index];
                    x = d.x, y = d.y, side = d.side;
                }
                if (!shadows(commands, m, slice, x, y, side, sun ? plan.enhanced.sun[p.index].clip : plan.enhanced.faces[p.index].clip, host)) {
                    return failed("no encoder for a shadow map");
                }
                break;
            }
            case GpuWork::Renderer: break;
            case GpuWork::Compute:
                if (!compute(commands, p, host, why)) {
                    return failed(why);
                }
                break;
        }
        if (encoders_) {
            end_encoder();
        }
        host.mark(commands, p.part, true);
    }
    end_encoder();
    plan_ = nullptr;
    return true;
}

}  // namespace galaxy::pbr
