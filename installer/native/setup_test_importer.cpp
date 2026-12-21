// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The importer of setup_engine_tests' packages: as nebula-import.exe, it names every folder a game and makes a game.pak of the store version
// it was built with; as nebula_import.dll, it says that version.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if defined(NEBULA_TEST_LIBRARY)
extern "C" __declspec(dllexport) std::uint32_t nebula_import_store_version() { return NEBULA_TEST_STORE; }
#else
int wmain(int count, wchar_t** arguments) {
    const std::wstring command = count > 1 ? arguments[1] : L"";
    if (command == L"identify") {
        std::puts("{\"supported\":true,\"message\":\"ok\"}");
        return 0;
    }
    if (command != L"import" || count < 5) return 2;
    const std::filesystem::path content = arguments[4];
    std::filesystem::create_directories(content);
    std::vector<char> pak(std::size_t{2} << 20, 'Z');
    const std::uint32_t store = NEBULA_TEST_STORE;
    std::memcpy(pak.data(), "NBSTORE\0", 8);
    std::memcpy(pak.data() + 8, &store, sizeof(store));
    std::ofstream(content / "game.pak", std::ios::binary).write(pak.data(), static_cast<std::streamsize>(pak.size()));
    std::puts("PROGRESS 1 1");
    return 0;
}
#endif
