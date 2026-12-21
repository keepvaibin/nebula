// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Runs the pasteboard picture path of luma_system_apple.mm (pasteboard_image_apple.mm) outside the game:
//
//   pasteboard_image_check file <path>   decode a picture file as the service would
//   pasteboard_image_check clipboard     read the general pasteboard as the clipboard service does
//
// Prints the status, the size and the first pixel (R G B A, straight alpha). Built by hand:
//   clang++ -std=c++20 -fobjc-arc -I runtime/include -I native/include -I platform/apple platform/apple/tools/pasteboard_image_check.mm
//       platform/apple/pasteboard_image_apple.mm -framework AppKit -framework ImageIO -framework CoreGraphics -o <out>
#include "pasteboard_image_apple.h"

#import <Foundation/Foundation.h>

#include <cstdio>
#include <cstring>

int main(int argc, char** argv) {
    using namespace galaxy::luma_system;
    @autoreleasepool {
        Image image;
        std::int32_t status = LUMA_E_NOT_FOUND;
        if (argc == 3 && std::strcmp(argv[1], "file") == 0) {
            NSData* const data = [NSData dataWithContentsOfFile:@(argv[2])];
            if (data == nil) {
                std::printf("cannot read %s\n", argv[2]);
                return 2;
            }
            status = pasteboard_image::decode(data.bytes, data.length, image);
        } else if (argc == 2 && std::strcmp(argv[1], "clipboard") == 0) {
            const pasteboard_image::Grabbed grabbed = pasteboard_image::grab_general();
            status = grabbed ? grabbed(image) : LUMA_E_NOT_FOUND;
        } else {
            std::printf("usage: file <path> | clipboard\n");
            return 2;
        }
        if (status == LUMA_OK) {
            std::printf("status=%d size=%ux%u bytes=%zu first=%u %u %u %u\n", status, image.width, image.height, image.rgba.size(),
                        image.rgba[0], image.rgba[1], image.rgba[2], image.rgba[3]);
        } else {
            std::printf("status=%d\n", status);
        }
        return status == LUMA_OK ? 0 : 1;
    }
}
