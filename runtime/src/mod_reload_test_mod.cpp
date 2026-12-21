// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The smallest library the host takes for a LumaCore mod (mod_reload_tests.cpp): the symbol it looks for and nothing else. The
// test's stand-in for the game module never reads what it points at.
#if defined(_WIN32)
#define MOD_EXPORT extern "C" __declspec(dllexport)
#else
#define MOD_EXPORT extern "C" __attribute__((visibility("default")))
#endif

MOD_EXPORT const int luma_mod[4];
MOD_EXPORT const int luma_mod[4] = {0, 0, 0, 0};
