// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pictures on Apple's pasteboards, decoded by ImageIO (pasteboard_image_apple.h).
#include "pasteboard_image_apple.h"

#include <luma_system.h>

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#if !TARGET_OS_IOS
#import <AppKit/AppKit.h>
#endif

#include <algorithm>
#include <new>
#include <vector>

namespace galaxy::luma_system::pasteboard_image {
namespace {

// As luma_system.cpp's limits (the service's item 4): checked here from the picture's header, before its pixels exist.
constexpr std::uint64_t kSideMost = 8192u;
constexpr std::uint64_t kPixelsMost = 64ull << 20u;  // bytes of RGBA
constexpr std::uint64_t kEncodedMost = 80ull << 20u;  // a picture's file within 64 MiB of pixels, with its headers

bool size_allowed(std::uint64_t width, std::uint64_t height) {
    return width <= kSideMost && height <= kSideMost && width * height * 4u <= kPixelsMost;
}

// The picture drawn into 8-bit RGBA in sRGB. ImageIO's contexts take premultiplied alpha only, so the colours are
// divided by it afterwards (the services carry straight alpha).
std::int32_t rgba_of(CGImageRef picture, Image& image) noexcept {
    const std::uint64_t width = CGImageGetWidth(picture);
    const std::uint64_t height = CGImageGetHeight(picture);
    if (width == 0u || height == 0u) {
        return LUMA_E_FORMAT;
    }
    if (!size_allowed(width, height)) {
        return LUMA_E_TOO_LARGE;
    }
    try {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width * height * 4u), 0u);
        CGColorSpaceRef const space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (space == nullptr) {
            return LUMA_E_FORMAT;
        }
        CGContextRef const context = CGBitmapContextCreate(pixels.data(), static_cast<size_t>(width), static_cast<size_t>(height), 8u,
                                                           static_cast<size_t>(width) * 4u, space,
                                                           static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedLast) |
                                                               kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        if (context == nullptr) {
            return LUMA_E_FORMAT;
        }
        // Copy, not blend: the picture's own alpha lands as it is over the cleared pixels.
        CGContextSetBlendMode(context, kCGBlendModeCopy);
        CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)), picture);
        CGContextRelease(context);
        for (std::size_t i = 0; i + 3u < pixels.size(); i += 4u) {
            const std::uint32_t alpha = pixels[i + 3u];
            if (alpha != 0u && alpha != 255u) {
                for (std::size_t c = 0; c < 3u; ++c) {
                    pixels[i + c] = static_cast<std::uint8_t>(std::min<std::uint32_t>(255u, (pixels[i + c] * 255u + alpha / 2u) / alpha));
                }
            }
        }
        image.width = static_cast<std::uint32_t>(width);
        image.height = static_cast<std::uint32_t>(height);
        image.rgba = std::move(pixels);
        image.encoded.clear();
        return LUMA_OK;
    } catch (const std::bad_alloc&) {
        return LUMA_E_MEMORY;
    } catch (...) {
        return LUMA_E_FORMAT;
    }
}

}  // namespace

std::int32_t decode(const void* bytes, std::size_t length, Image& image) noexcept {
    if (bytes == nullptr || length == 0u || length > kEncodedMost) {
        return length > kEncodedMost ? LUMA_E_TOO_LARGE : LUMA_E_FORMAT;
    }
    @autoreleasepool {
        NSData* const data = [NSData dataWithBytesNoCopy:const_cast<void*>(bytes) length:length freeWhenDone:NO];
        NSDictionary* const options = @{(__bridge NSString*)kCGImageSourceShouldCache : @NO};
        CGImageSourceRef const source = CGImageSourceCreateWithData((__bridge CFDataRef)data, (__bridge CFDictionaryRef)options);
        if (source == nullptr) {
            return LUMA_E_FORMAT;
        }
        std::int32_t status = LUMA_E_FORMAT;
        if (CGImageSourceGetStatus(source) == kCGImageStatusComplete && CGImageSourceGetCount(source) > 0u) {
            // The sides from the header: a picture too large for the service is refused before a pixel is made.
            NSDictionary* const properties = (__bridge_transfer NSDictionary*)CGImageSourceCopyPropertiesAtIndex(source, 0, nullptr);
            const std::uint64_t width = [properties[(__bridge NSString*)kCGImagePropertyPixelWidth] unsignedLongLongValue];
            const std::uint64_t height = [properties[(__bridge NSString*)kCGImagePropertyPixelHeight] unsignedLongLongValue];
            if (width == 0u || height == 0u) {
                status = LUMA_E_FORMAT;
            } else if (!size_allowed(width, height)) {
                status = LUMA_E_TOO_LARGE;
            } else if (CGImageRef const picture = CGImageSourceCreateImageAtIndex(source, 0, (__bridge CFDictionaryRef)options)) {
                status = rgba_of(picture, image);
                CGImageRelease(picture);
            }
        }
        CFRelease(source);
        return status;
    }
}

#if !TARGET_OS_IOS
Grabbed grab_general() noexcept {
    @autoreleasepool {
        NSPasteboard* const pasteboard = NSPasteboard.generalPasteboard;
        for (NSPasteboardType const type in @[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ]) {
            NSData* const data = [pasteboard dataForType:type];
            if (data != nil) {
                return [data](Image& image) { return decode(data.bytes, data.length, image); };
            }
        }
        // Any other picture the pasteboard can give: NSImage's readers (JPEG, HEIC, PDF, a file's icon).
        if (![pasteboard canReadObjectForClasses:@[ NSImage.class ] options:nil]) {
            return {};
        }
        NSImage* const picture = [[pasteboard readObjectsForClasses:@[ NSImage.class ] options:nil] firstObject];
        if (picture == nil) {
            return {};
        }
        return [picture](Image& image) -> std::int32_t {
            @autoreleasepool {
                // The largest of its representations, in pixels; its sides are checked before it is drawn.
                std::uint64_t width = 0u, height = 0u;
                for (NSImageRep* const rep in picture.representations) {
                    if (rep.pixelsWide > 0 && rep.pixelsHigh > 0 &&
                        static_cast<std::uint64_t>(rep.pixelsWide) * static_cast<std::uint64_t>(rep.pixelsHigh) > width * height) {
                        width = static_cast<std::uint64_t>(rep.pixelsWide);
                        height = static_cast<std::uint64_t>(rep.pixelsHigh);
                    }
                }
                if (width == 0u || height == 0u) {
                    return LUMA_E_FORMAT;
                }
                if (!size_allowed(width, height)) {
                    return LUMA_E_TOO_LARGE;
                }
                NSRect rect = NSMakeRect(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height));
                CGImageRef const cg = [picture CGImageForProposedRect:&rect context:nil hints:nil];
                return cg != nullptr ? rgba_of(cg, image) : LUMA_E_FORMAT;
            }
        };
    }
}
#endif

}  // namespace galaxy::luma_system::pasteboard_image
