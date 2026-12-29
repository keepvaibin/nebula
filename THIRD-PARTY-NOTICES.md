# Third-party notices

Nebula is licensed as a whole under the GNU General Public License, version 3 only
(`GPL-3.0-only`); see [LICENSE](LICENSE). It includes or adapts work from the projects below.
That work remains subject to its own license, copyright notices and disclaimers, and the
upstream projects do not endorse Nebula. [Adapted code](#adapted-code) lists the Nebula files
each project contributed to.

## dav1d (BSD-2-Clause)

- Upstream: <https://code.videolan.org/videolan/dav1d>, version 1.5.1, in `third_party/dav1d` (its C sources and
  headers, its 8-bit x86-64 and aarch64 assembly and its checkasm test; built by `cmake/dav1d.cmake`). Decodes AV1
  movies. `third_party/dav1d/src/ext/x86/x86inc.asm`, which the x86-64 assembly is written with, is the x264
  project's, under the ISC license (below the BSD text).
- Changed by Nebula: two files of the checkasm test, each change marked with a `Nebula:` comment.
  `third_party/dav1d/tests/checkasm/msac.c` builds its compare mask without a shift by the window's full width
  (undefined in C), and `third_party/dav1d/tests/checkasm/refmvs.c` makes its temporal motion vectors in the range the
  decoder stores (below 4096), where the old range overflowed the C reference. The decoder itself is unchanged.

License: `third_party/dav1d/COPYING`.

> Copyright © 2018-2019, VideoLAN and dav1d authors
> All rights reserved.
>
> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are met:
>
> 1. Redistributions of source code must retain the above copyright notice, this
>    list of conditions and the following disclaimer.
>
> 2. Redistributions in binary form must reproduce the above copyright notice,
>    this list of conditions and the following disclaimer in the documentation
>    and/or other materials provided with the distribution.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
> ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
> WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
> DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE FOR
> ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
> (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
> LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
> ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
> (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
> SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

x86inc.asm (ISC):

> Copyright (C) 2005-2024 x264 project
>
> Permission to use, copy, modify, and/or distribute this software for any
> purpose with or without fee is hereby granted, provided that the above
> copyright notice and this permission notice appear in all copies.
>
> THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
> WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
> MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
> ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
> WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
> ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
> OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

## Aurora (MIT)

- Upstream: <https://github.com/encounter/aurora>
- Revisions used: `3227d76c60e1e782ca576610bce61c9e7744d8be`, `d0c931da2ed3f41d0e42736c2ab52a78c7cf1a9d`,
  `77326d45415a64c40e560cebd2cdef0a0f08d840`, `aeb38ab1fcc6a018999cd440f55b445236b736a0`,
  `1d52d36271e87d1fc2086ffb741e91df0e5351f7`

> The MIT License
>
> Copyright (c) 2022 Luke Street
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## Dusklight (CC0 1.0 Universal)

- Upstream: <https://github.com/TwilitRealm/dusklight>
- Revisions used: `40457c6adb381928e4b5fef6ed459ed291edd5e2`, `ad979d3dae092d0f5cbdaf49eabca7b4f1db4838`,
  `f8ef7d63d04f5125ab3c3d9e010f886b80c82954`, `a74d68ded7851bc577464e2ea1ab63b952bfb993`,
  `c55cc18003998e9d3a336fb538ffac958d104d1c`
- License: CC0 1.0 Universal, <https://creativecommons.org/publicdomain/zero/1.0/legalcode>

CC0 does not require attribution; this entry records the source. Dusklight's CC0 dedication
covers its contributors' own work, not its separately licensed submodules (its `extern/aurora`
submodule is Aurora, above) or the Nintendo material its decompiled sources are based on.

## Petari (CC0 1.0 Universal)

- Upstream: <https://github.com/SMGCommunity/Petari>, by SMGCommunity and its contributors
- Revision used: `86ae7a3`, with Nebula's changes, in `native/petari` (see its README)
- License: CC0 1.0 Universal, `native/petari/LICENSE`

Nebula's game core is Petari's decompilation of Super Mario Galaxy. CC0 does not require
attribution; this entry records the source and credits its authors.

## AMD FidelityFX SDK 1.1.4 (MIT)

The FSR 3 upscaler and its DX12 and Vulkan backends, built from <https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK>
(tag `v1.1.4`, downloaded and checked by SHA-256 at configure time) and linked into the game. Copyright (c)
2023-2024 Advanced Micro Devices, Inc. License: MIT, the SDK's `LICENSE.txt`.

## libarchive 3.8.11, xz 5.8.5, zlib 1.4

`third_party/archive/` holds the libraries the mod importer reads zip, 7z and rar archives with (versions, sources and
SHA-256 of the release files in `third_party/vendor.tsv`): libarchive (BSD-2-Clause,
`third_party/archive/libarchive/COPYING`), xz's liblzma (0BSD, `third_party/archive/xz/COPYING.0BSD`) and zlib (Zlib,
`third_party/archive/zlib/LICENSE`). xz's shell scripts (`src/scripts`) are not included, so its `CMakeLists.txt`
configures them only when they are built. `third_party/archive/xz/COPYING.GPLv2`, `third_party/archive/xz/COPYING.GPLv3` and
`third_party/archive/xz/COPYING.LGPLv2.1` are the terms of xz's scripts, build files and command line tools' `getopt`, as
`third_party/archive/xz/COPYING` says; Nebula builds liblzma alone and none of them. libarchive's `contrib/` is not included either: on Android its headers
include `android_lf.h`, which `cmake/android/android_lf.h` stands in for (64-bit ABIs only, where there is nothing to map).
zlib's `contrib/` holds only its `CMakeLists.txt` (every contribution there is off unless asked for) and its README.
`tests/fuzz/mod_import_fuzz/seed-*` are archives from libarchive's own test suite (`libarchive/test/*.uu`, same
license), the fuzz target's starting inputs.

## SMAA (MIT)

`third_party/smaa/` holds the unmodified `SMAA.hlsl`, `AreaTex.h` and `SearchTex.h` from
<https://github.com/iryoku/smaa>. Copyright (C) 2013 Jorge Jimenez, Jose I. Echevarria,
Belen Masia, Fernando Navarro and Diego Gutierrez. License: `third_party/smaa/LICENSE.txt`.

## AMD FidelityFX Super Resolution 1.0 (MIT)

`third_party/fidelityfx-fsr1/` holds `ffx_a.h` and `ffx_fsr1.h` from
<https://github.com/GPUOpen-Effects/FidelityFX-FSR>. Copyright (c) 2021 Advanced Micro Devices, Inc. `ffx_fsr1.h` is
unmodified. In `ffx_a.h` Nebula renamed the three half-precision cube root functions `AToThreeF1`, `AToThreeF2` and
`AToThreeF3` to `AToThreeH1`, `AToThreeH2` and `AToThreeH3`, as the file's other half-precision functions are named:
upstream gives them the names of the single-precision ones. Nothing else is changed.
License: `third_party/fidelityfx-fsr1/LICENSE.txt`.

## Snapdragon Game Super Resolution 2 (BSD 3-clause)

`runtime/src/render/sgsr2.hlsl` is adapted from the two-pass fragment shaders of
<https://github.com/SnapdragonStudios/snapdragon-gsr> (d926f07). Copyright (c) 2023-2024, Qualcomm Innovation Center,
Inc. License: `third_party/snapdragon-gsr/LICENSE.txt`.

## NVIDIA Streamline 2.14.1 headers (MIT)

`third_party/streamline/include/` holds headers from <https://github.com/NVIDIA-RTX/Streamline> (tag v2.14.1).
Copyright (c) 2022-2023 NVIDIA CORPORATION. They are unmodified but for one line: `sl_helpers_vk.h` gains
`#include <assert.h>`, for the `assert` calls it makes.
License: `third_party/streamline/LICENSE.txt`. The Streamline and DLSS binaries are not part of
Nebula: Setup or the settings download them from NVIDIA's release when the player asks for DLSS and
accepts the NVIDIA RTX SDKs license.

## Intel XeSS 3.0.2 headers (Intel Simplified Software License)

`third_party/xess/include/` holds unmodified headers of the Intel(R) Xe Super Sampling (XeSS) SDK from
<https://github.com/intel/xess> (tag v3.0.2). Copyright (C) 2025 Intel Corporation.
License: `third_party/xess/LICENSE.txt`. The XeSS library (`libxess.dll`) is not part of Nebula: the settings download it
from Intel's release when the player asks for XeSS, with Intel's license and its list of third-party programs beside it.

## NVIDIA Real-Time Denoisers (NRD) 4.18.0 (NVIDIA RTX SDKs License)

The built-in denoiser of the Ray Traced look is a plug-in, a library of its own that `tools/nrd_plugin/` builds from
<https://github.com/NVIDIA-RTX/NRD> (tag v4.18.0). This software contains source code provided by NVIDIA Corporation.
Copyright (c) 2022, NVIDIA CORPORATION. None of NRD's source, shaders or binaries is in Nebula's repository or in its
packages. The plug-in's archive lies beside Nebula's packages on its own release page, <https://github.com/keepvaibin/nebula>,
and holds NVIDIA's license (`NRD-LICENSE.txt`) and a notice (`NOTICE-NVIDIA.txt`).
It also contains MathLib (MIT, <https://github.com/NVIDIA-RTX/MathLib>), ShaderMake (MIT,
<https://github.com/NVIDIA-RTX/ShaderMake>) and, on macOS, sse2neon (MIT, <https://github.com/DLTcollab/sse2neon>); the
notice in the archive holds their licenses.

## Optional DLSS, XeSS and NRD libraries

Nebula ships no NVIDIA or Intel binary. The Streamline and DLSS libraries and Intel's `libxess.dll` are optional
plugins: Setup or the settings download them from NVIDIA's or Intel's own release only when the player asks for DLSS
or XeSS and accepts that vendor's license. They are kept in Nebula's data folder (`vendor/`), and the runtime loads
them while it runs only if they are there and carry their vendor's signature. The denoiser plug-in is downloaded from
Nebula's release when the player asks for ray tracing or leaves it chosen in Setup or `install.sh`; it is kept in
`plugins/nrd/` beside the program or in the data folder, and loaded only if its SHA-256 is the one Nebula names.
Nothing in Nebula links against any of them, and without them those options are simply not offered. Each is covered by
its vendor's license, not by Nebula's; [NOTICE](NOTICE) holds the additional permission for them.

## stb_image and stb_image_write (MIT or public domain)

`third_party/stb/` holds unmodified `stb_image.h` v2.30 and `stb_image_write.h` v1.16 from
<https://github.com/nothings/stb> (texture packs' PNG loading and texture dumps). Copyright (c) 2017 Sean Barrett,
used under the MIT alternative: `third_party/stb/LICENSE`.

## miniz 3.0.2 (MIT)

`third_party/miniz/` holds the unmodified `miniz.c` and `miniz.h` of the miniz 3.0.2 release from
<https://github.com/richgel999/miniz>, which the Windows Setup reads and writes zip files with. Copyright 2013-2014 RAD
Game Tools and Valve Software, Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC. License:
`third_party/miniz/LICENSE`.

## rcheevos 12.5.0 (MIT)

`third_party/rcheevos/` holds unmodified files of rcheevos 12.5.0 from <https://github.com/RetroAchievements/rcheevos>
(tag v12.5.0; release file and SHA-256 in `third_party/vendor.tsv`): the client, the server API and the achievement
runtime, built by `third_party/rcheevos.cmake`. Nebula uses it to evaluate RetroAchievements when a player turns that
on. Copyright (c) 2018 RetroAchievements.org. License: `third_party/rcheevos/LICENSE`.

## bcdec (MIT or Unlicense)

`third_party/bcdec/bcdec.h` from <https://github.com/iOrange/bcdec> decodes texture packs' BC1-BC5 and BC7 DDS
files. Its first line says v0.97 and its version macros 0.98; it is unchanged since it was added on 2026-10-20 and is
older than upstream's current file. Copyright (c) 2022 Sergii Kudlai, used under the MIT alternative:
`third_party/bcdec/LICENSE`.

## libwebp 1.6.0 decoder (BSD-3-Clause)

`third_party/libwebp/` holds unmodified files of libwebp 1.6.0 from <https://chromium.googlesource.com/webm/libwebp>
(tag v1.6.0; release file and SHA-256 in `third_party/vendor.tsv`): the decoder's sources as upstream's libwebpdecoder builds them (`src/dec`, the decoding parts of
`src/dsp` and `src/utils`) and the headers they include, built by `third_party/libwebp.cmake`. It reads mods' WebP
icons, banners and pictures. Copyright (c) 2010, Google Inc. License: `third_party/libwebp/COPYING`; Google's patent
grant: `third_party/libwebp/PATENTS`; authors: `third_party/libwebp/AUTHORS`.

> Copyright (c) 2010, Google Inc. All rights reserved.
>
> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are
> met:
>
>   * Redistributions of source code must retain the above copyright
>     notice, this list of conditions and the following disclaimer.
>
>   * Redistributions in binary form must reproduce the above copyright
>     notice, this list of conditions and the following disclaimer in
>     the documentation and/or other materials provided with the
>     distribution.
>
>   * Neither the name of Google nor the names of its contributors may
>     be used to endorse or promote products derived from this software
>     without specific prior written permission.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
> "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
> LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
> A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
> HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
> SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
> LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
> DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
> THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
> (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
> OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

## msdfgen's method (no code of it)

The importer turns a mod's fonts' outlines into distance fields with three channels and a fourth for the true distance
(`crates/nebula-import/src/cook/font_mtsdf.rs`). The method is Viktor Chlumsky's, published with
<https://github.com/Chlumsky/msdfgen> (MIT) and in his thesis "Shape Decomposition for Multi-channel Distance Fields"
(2015). The code is Nebula's own; nothing of msdfgen's is in it, so no licence of it applies, and the credit is given here.

## KEMAR head-related measurements (no usage restrictions)

The 3D sound's head responses (`runtime/src/audio/head_response_kemar.inc`) are made by `tools/dev/cook_head_response.py`
from "HRTF Measurements of a KEMAR Dummy-Head Microphone" by Bill Gardner and Keith Martin, MIT Media Lab Perceptual
Computing Technical Report 280, 1994 (<https://sound.media.mit.edu/resources/KEMAR.html>). The measurements are copyright
1994 by the MIT Media Laboratory, and are provided free with no restrictions on use, provided the authors are cited when the
data is used in research or commercial applications.

## DirectX Shader Compiler (NCSA and MIT; dxil.dll under Microsoft's terms)

Windows installs carry `dxc\dxc.exe`, `dxc\dxcompiler.dll` and `dxc\dxil.dll` from Microsoft's release v1.9.2609,
<https://github.com/microsoft/DirectXShaderCompiler>, unchanged, with their license files beside them. The game starts them to
build a mod's shaders on the player's PC.

## DirectX 12 Agility SDK 1.620.2 (headers MIT; runtime under Microsoft's terms)

Built with the headers of Microsoft's NuGet package Microsoft.Direct3D.D3D12 1.620.2
(<https://devblogs.microsoft.com/directx/directx12agility/>). Windows installs carry its `D3D12Core.dll` in `D3D12\`,
unchanged, with the package's license beside it; the game asks Windows to load it from there.

## Microsoft Visual C++ 2015-2022 runtime (Microsoft's terms for Distributable Code)

Windows installs carry the runtime's DLLs (`vcruntime140*.dll`, `msvcp140*.dll`, `concrt140.dll`) beside the programs,
unchanged, from the Visual Studio 2022 redistributable folder (`VC\Redist\MSVC\<version>\x64\Microsoft.VC143.CRT`) of the
compiler that built them, as Microsoft's terms for app-local deployment allow.

## BoringSSL 0.20261020.0 (Apache-2.0 and others)

`third_party/boringssl` holds the library files of BoringSSL release `0.20261020.0` from <https://github.com/google/boringssl>
(commit `d3bf4795ad5b79d646cddf2fec687da5b9b502db`, archive SHA-256 in `third_party/boringssl/NEBULA-PIN.txt`), unchanged:
the net services' TLS and the loader's mod signatures. Its tests, tools and build files are left out;
`third_party/boringssl.cmake` builds it. License: `third_party/boringssl/LICENSE` (Apache-2.0, with the OpenSSL, SSLeay,
ISC and MIT terms of the parts it names).

## OpenXR-SDK 1.1.65 headers (Apache-2.0 OR MIT)

`third_party/openxr/include/openxr` holds four headers of the Khronos Group's OpenXR SDK, release `release-1.1.65`, from
<https://github.com/KhronosGroup/OpenXR-SDK>, unchanged: the xr service's interface to the player's OpenXR runtime.
Nebula ships no OpenXR loader and no runtime. Copyright (c) 2017-2026 The Khronos Group Inc. Used under Apache-2.0, whose
text is `third_party/boringssl/LICENSE`.

## Mozilla's root certificates (MPL-2.0)

`third_party/mozilla-roots/cacert.pem` is Mozilla's list of root certificate authorities as of 2026-10-20, as curl
extracts it (<https://curl.se/ca/cacert-2026-10-20.pem>, SHA-256 `796f1389bfea13c0ed78f663b765baaff54a508e5483786bd6ece73c5e3e3cbe`),
unchanged. The net services trust these roots for TLS; the list is built into the program and changes with the game.
License: Mozilla Public License 2.0 (<https://mozilla.org/MPL/2.0/>).

## MiiPort (ISC)

`runtime/src/mii_formats.cpp` adapts the Switch's colour and glasses downgrade tables and the 3DS/Wii U and Switch Mii
record layouts from <https://github.com/Genwald/MiiPort> (revision `15a3032dd2e929c8b3686fd357b7b86032794dac`:
`include/convert_mii.h`, `scripts/hexpats/*.hexpat`).

Copyright 2021 Genwald

Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby
granted, provided that the above copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
OF THIS SOFTWARE.

## MiiJS (ISC)

`runtime/src/mii_formats.cpp` adapts the 3DS-to-Wii part tables (`data.js` backTables), the Mii Studio, Mii Creator
and DS record layouts and the Mii Studio code's obfuscation from <https://github.com/Stewared/MiiJS> (version 3.1.0),
licensed under the ISC license (copyright Stewared; the same permission notice and disclaimer as MiiPort's
above). Its conversions were checked against Nebula's byte for byte.

## nod and other Rust crates

Setup's game importer, `nebula-import.exe` (`crates/nebula-import`), reads disc images with the
`nod` crate 1.4.4 by Luke Street (<https://github.com/encounter/nod>, MIT OR Apache-2.0). `nod`
contains the Wii common keys needed to read a Wii disc partition.

`nebula-import.exe` links 68 crates (`Cargo.lock`) under MIT, Apache-2.0, BSD-2-Clause,
BSD-3-Clause, Zlib or 0BSD terms, and the C libraries zstd (BSD-3-Clause), liblzma (0BSD) and
bzip2 (bzip2 license). Their license texts are in
[docs/licenses/rust-dependencies.txt](docs/licenses/rust-dependencies.txt). The `nod` crate ships
no license file; it declares `MIT OR Apache-2.0`.

## Vulkan renderer libraries

The Vulkan renderer (`runtime/src/render/vk`, every platform but Windows' D3D12 build) links these,
unmodified, compiled from source:

- glslang 16.6.0, <https://github.com/KhronosGroup/glslang>: BSD-3-Clause for its core, with
  parts under BSD-2-Clause, MIT, Apache-2.0 and the other licenses its `LICENSE.txt` names.
- SPIRV-Tools, revision `ef96ed763b43b59b33b31b362f09a02b729fa1c9` (glslang's `known_good.json`),
  <https://github.com/KhronosGroup/SPIRV-Tools>: Apache-2.0.
- SPIRV-Headers, revision `496543121ce6419f23d6fa5d7194ba66c36212d2`,
  <https://github.com/KhronosGroup/SPIRV-Headers>: MIT. Copyright (c) 2015-2024 The Khronos Group Inc.
- Vulkan-Headers vulkan-sdk-1.4.350.1, <https://github.com/KhronosGroup/Vulkan-Headers>:
  Apache-2.0 OR MIT. Copyright 2015-2023 The Khronos Group Inc.
- volk vulkan-sdk-1.4.350.1, <https://github.com/zeux/volk>: MIT. Copyright (c) 2018-2026
  Arseny Kapoulkine.
- Vulkan Memory Allocator 3.4.0, <https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator>:
  MIT. Copyright (c) 2017-2026 Advanced Micro Devices, Inc.

Their license files ship with each build that uses them.

## SDL (Zlib)

SDL 3.4.18, <https://github.com/libsdl-org/SDL>, is the window, input and sound layer of the
SDL platforms (`platform/sdl`: Android, Linux, macOS), and its Java half is the Android app's
game activity. Copyright (C) 1997-2026 Sam Lantinga. License: Zlib, its `LICENSE.txt`.

## Android app

- AndroidX Core, Activity, Lifecycle and Jetpack Compose (UI, Foundation, Animation, Material 3,
  Material Icons), <https://developer.android.com/jetpack/androidx>: Apache-2.0. Copyright The
  Android Open Source Project.
- The Kotlin standard library and kotlinx.coroutines, <https://github.com/JetBrains/kotlin>,
  <https://github.com/Kotlin/kotlinx.coroutines>: Apache-2.0. Copyright JetBrains s.r.o. and
  Kotlin Programming Language contributors.
- `libnebula_import.so` (`crates/nebula-import`, setup from the player's disc image) links `nod`
  and 64 other crates; their license texts are in
  [docs/licenses/rust-dependencies-android.txt](docs/licenses/rust-dependencies-android.txt)
  (`tools/rust_licenses.py`), which the app shows under Open source licenses.
- libadrenotools, revision `8fae8ce254dfc1344527e05301e43f37dea2df80`, with liblinkernsbypass,
  revision `aa3975893d83ef1bc84c321ec60c65fbf1287887`, <https://github.com/bylaws/libadrenotools>:
  BSD-2-Clause. Copyright (c) 2021, Billy Laws. Unmodified, compiled from source; on arm64 it
  loads a Vulkan driver the player imports.

## Earlier MIT license

Nebula was developed under the name GalaxyRecomp. Revisions before the change to
`GPL-3.0-only` were published under this notice:

> MIT License
>
> Copyright (c) 2026 GalaxyRecomp contributors
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

## Adapted code

| Project | License | Adapted for | Nebula files |
|---|---|---|---|
| Aurora | MIT | THP movie decoding (parser, Huffman tables, IDCT) | `runtime/src/movie_video.cpp`, `runtime/include/galaxy/movie_video.h` |
| Aurora | MIT | Content-keyed texture cache | `runtime/src/render/texture_store.cpp`, `runtime/include/galaxy/render/texture_store.h` |
| Aurora | MIT | Presentation viewport, logical-to-physical viewport and scissor mapping | `runtime/include/galaxy/content_viewport.h`, `runtime/src/render/render_config.cpp`, `runtime/src/render/renderer_d3d12.cpp` |
| Dusklight | CC0 1.0 | Layout fitting and pointer focus handling | `runtime/include/galaxy/content_viewport.h`, `runtime/include/galaxy/native_input.h`, `runtime/include/galaxy/host_pointer_events.h` |
| Dusklight | CC0 1.0 | Widescreen camera and HUD scaling | `runtime/include/galaxy/display_aspect.h` |
| Petari | CC0 1.0 | Audio engine behaviour and command formats for the native audio host | `native/petari/src/Game/Sound`, `runtime/include/galaxy/native_audio_bus.h` |

GPL-2.0-or-later code is used under version 3 of the license in this GPL-3.0-only work.

Design references, with no code copied: Dolphin's native-resolution bloom graphics mod for Super Mario Galaxy
(low-resolution bloom copies) and Dolphin's scaled EFB copy filtering.

## NebulaDisplay font (website)

`website/public/fonts/NebulaDisplay.ttf` and `.woff2`, the website's lettering, are a Modified Version of
[Mochiy Pop P One](https://github.com/fontdasu/Mochiypop) by FONTDASU.
Copyright 2020 The MochiyPop Project Authors; modifications copyright 2026 keepvaibin. Licensed under the SIL
Open Font License 1.1, not the GPL: `website/public/fonts/OFL-NebulaDisplay.txt`. It uses no Reserved Font Name.
`website/scripts/build-display-font.py` builds it from the Mochiy Pop P One release.

## Nintendo content

None of the licenses above apply to Nintendo software, game code, game assets, disc images or
trademarks. Nebula is not affiliated with or endorsed by Nintendo. It distributes no Nintendo
binaries, assets, disc images or data taken from them: the game's files, and the data tables
in its `main.dol`, are read from the user's own disc. Setup installs the program and game module built
from this repository and packs the game's files from that disc on the user's computer.
