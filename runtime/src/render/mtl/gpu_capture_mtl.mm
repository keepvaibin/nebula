// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One frame written as a GPU trace (gpu_capture_mtl.h): MTLCaptureManager with an MTLCaptureDescriptor whose destination is a
// trace document and whose object is the renderer's queue, started before the frame's first command buffer is made and
// stopped after its last is committed (macOS 10.15 and iOS 13 have all of it: below every deployment target).
#include "galaxy/render/mtl/gpu_capture_mtl.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <cstdio>
#include <cstdlib>

namespace galaxy::render::mtl {

GpuCapture::GpuCapture() noexcept {
    const char* const frame = std::getenv("NEBULA_MTL_CAPTURE_FRAME");
    if (frame == nullptr || frame[0] == '\0') {
        return;
    }
    char* end = nullptr;
    const unsigned long long n = std::strtoull(frame, &end, 10);
    if (end == frame || *end != '\0') {
        std::fprintf(stderr, "[metal] capture: NEBULA_MTL_CAPTURE_FRAME=%s is not a frame number\n", frame);
        return;
    }
    frame_ = n;
    const char* const path = std::getenv("NEBULA_MTL_CAPTURE_PATH");
    path_ = path != nullptr && path[0] != '\0' ? std::string(path) : "nebula-frame-" + std::to_string(n) + ".gputrace";
    wanted_ = true;
}

void GpuCapture::frame_begins(Object queue, std::uint64_t frame) noexcept {
    if (!wanted_ || running_ || done_ || frame != frame_ || queue == nullptr) {
        return;
    }
    done_ = true;  // one try: a refused start is said once
    @autoreleasepool {
        MTLCaptureManager* const manager = [MTLCaptureManager sharedCaptureManager];
        if (![manager supportsDestination:MTLCaptureDestinationGPUTraceDocument]) {
            std::fprintf(stderr, "[metal] capture refused: no trace documents here (run with MTL_CAPTURE_ENABLED=1)\n");
            return;
        }
        NSURL* const url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path_.c_str()]];
        // A trace of the same name is not written over: Metal refuses an existing document.
        [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
        MTLCaptureDescriptor* const descriptor = [MTLCaptureDescriptor new];
        descriptor.captureObject = (__bridge id<MTLCommandQueue>)queue;
        descriptor.destination = MTLCaptureDestinationGPUTraceDocument;
        descriptor.outputURL = url;
        NSError* error = nil;
        if (![manager startCaptureWithDescriptor:descriptor error:&error]) {
            std::fprintf(stderr, "[metal] capture refused: %s\n",
                         error != nil ? error.localizedDescription.UTF8String : "no reason given");
            return;
        }
        running_ = true;
        std::fprintf(stderr, "[metal] capture of frame %llu started\n", static_cast<unsigned long long>(frame_));
    }
}

void GpuCapture::frame_ends() noexcept {
    if (!running_) {
        return;
    }
    running_ = false;
    @autoreleasepool {
        [[MTLCaptureManager sharedCaptureManager] stopCapture];
    }
    std::fprintf(stderr, "[metal] capture written %s\n", path_.c_str());
}

}  // namespace galaxy::render::mtl
