# The memory RetroAchievements reads

A RetroAchievements set is a list of rules over the console's memory. `runtime/src/retro_achievements_memory.cpp` makes the parts of that memory from the native game's state, big endian, at the addresses rcheevos uses for the Wii (0x00000000 is MEM1 0x80000000, 0x10000000 is MEM2 0x90000000). Nebula holds no rule of its own: rcheevos evaluates the server's set against this image.

## The path of a value

1. `NebulaRetroAchievements.cpp` in the game module fills `NebulaRetroState` (`native/include/nebula_game_api.h`) once a step while the client wants it. `in_play` is 0 on the title screen, while loading and on a scene's first step, and `file_generation` changes when another save file is in memory.
2. `MemoryImage` lays the state out as the console's objects. A pointer in the image is a made-up address of another object in it, so that a rule's pointer chain works.
3. An address that no row declares reads as 0 bytes. rcheevos then turns the achievement off, and it is not counted as trackable.

## Roots

The one static address is 0x806A1228, where the American release's main.dol keeps its GameSystem (`main` at 0x803994D0 stores it at -0x3A78(r13), r13 = 0x806A4CA0). The other releases have no root yet, so only the disc id is mapped for them. The object offsets are those of the decompilation's headers for the console's program.

## Completing the table

After a sign-in the log lists the fixed addresses the set asks for, those that are not mapped, and the mapped and unmapped addresses reached through pointer chains. One run gives the list of what is missing. To add a value:

1. Find the object and offset the address belongs to, in the decompilation.
2. Add the value to `NebulaRetroState` (and raise `NEBULA_GAME_API_VERSION`), fill it in the game module, and add a row to `kRows`.
3. Add a case to `retro_achievements_tests.cpp`.

Declare only what the decompilation settles. A wrong value can unlock an achievement that was not earned, and an unmapped one only leaves it off.
