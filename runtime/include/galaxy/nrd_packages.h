// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plug-in's archives (tools/nrd_plugin), written by its pack.py: where each lies, its size and SHA-256, and those
// of the files in it. The game (vendor_download.cpp) and Nebula Setup read it; neither takes a file that differs.
#pragma once

#include <cstdint>

namespace galaxy {

struct NrdFile {
    const char* name;
    const char* sha256;
    std::uint64_t size;
    std::uint64_t packed;  // its bytes in the archive
};
struct NrdPackage {
    const char* url;
    const char* sha256;
    std::uint64_t size;
    NrdFile files[3];  // the library, NVIDIA's licence, our notice
};

inline constexpr NrdPackage kNrdWin64 = {
    "https://github.com/keepvaibin/nebula/releases/download/v2.0.0/nebula-nrd-win64.zip",
    "c29f0beba035f7114d6a28fa50a4b76bf66bb6a7037d8f33ad5e8167feb7c153", 849393u,
    {{"nebula_nrd.dll", "895e7f330d65150a8bd7ee39f88c3eae9f7b1293590f7d4b22aa21eb2d5184e1", 1901056u, 839197u},
     {"NRD-LICENSE.txt", "0f74d24da3082b666de48eea9ec7ff835657575a71576281e383901f3d7c08c2", 24319u, 8931u},
     {"NOTICE-NVIDIA.txt", "ac53615995cba69b7531cbd59ae3921e01861da89cb00c130d41bc009a36e8a3", 2673u, 923u}}};
inline constexpr NrdPackage kNrdLinux64 = {
    "https://github.com/keepvaibin/nebula/releases/download/v2.0.0/nebula-nrd-linux64.zip",
    "82190188d8504c8496fed37c60ab65626ca33b76834d74a444430aaaf346a48e", 471570u,
    {{"libnebula_nrd.so", "fb2d17d94cc44f66779c7850c2828b556f9793c1d75bc83e51aa23f53cd3e0d1", 1465424u, 461370u},
     {"NRD-LICENSE.txt", "0f74d24da3082b666de48eea9ec7ff835657575a71576281e383901f3d7c08c2", 24319u, 8931u},
     {"NOTICE-NVIDIA.txt", "ac53615995cba69b7531cbd59ae3921e01861da89cb00c130d41bc009a36e8a3", 2673u, 923u}}};
inline constexpr NrdPackage kNrdMacos = {
    "https://github.com/keepvaibin/nebula/releases/download/v2.0.0/nebula-nrd-macos.zip",
    "4a82844259992fe370129c866f7ab30f2d6cba0921d78c494f28181102a74a5f", 733882u,
    {{"libnebula_nrd.dylib", "0394fb229b131eb72c514ee4fb040c80c7cea12dd9555a50dc9c27d0b06cefb1", 1565488u, 723568u},
     {"NRD-LICENSE.txt", "0f74d24da3082b666de48eea9ec7ff835657575a71576281e383901f3d7c08c2", 24319u, 8931u},
     {"NOTICE-NVIDIA.txt", "1c4d6573f369383c9f8c2d2e30b5c615ffb2b4af34f63f988544e3ac11f91479", 3775u, 1031u}}};

}  // namespace galaxy
