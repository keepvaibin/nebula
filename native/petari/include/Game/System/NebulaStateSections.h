/* Which section a game source's writable globals go to, for the world snapshot (svc.state, NebulaState.cpp). Force-included
   by native/CMakeLists.txt, with NEBULA_STATE_SECTION set to:
   1  the world's own globals: a snapshot keeps them and a restore puts every byte back;
   2  the renderer's and Nebula's own globals: a restore puts back only the words that point into the game's arenas (a
      list's head, a shape made at its first use), never a counter or a host handle.
   A source with neither (the mods' kernel, the sound engine, the arenas) is never touched. */
#if defined(__clang__) && defined(NEBULA_STATE_SECTION)
#if defined(__APPLE__)
#if NEBULA_STATE_SECTION == 1
#pragma clang section bss = "__DATA,nsworldz" data = "__DATA,nsworldd"
#else
#pragma clang section bss = "__DATA,nsrefsz" data = "__DATA,nsrefsd"
#endif
#else
#if NEBULA_STATE_SECTION == 1
#pragma clang section bss = "nsworldz" data = "nsworldd"
#else
#pragma clang section bss = "nsrefsz" data = "nsrefsd"
#endif
#endif
/* A variable of a world file that only a mod writes (no record of the write to lay again): a restore leaves it. */
#if defined(__APPLE__)
#define NEBULA_STATE_STAYS __attribute__((section("__DATA,nsrefsd")))
#else
#define NEBULA_STATE_STAYS __attribute__((section("nsrefsd")))
#endif
#endif
