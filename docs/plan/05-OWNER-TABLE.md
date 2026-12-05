# Owner decisions and hardware owed

One table of what the ledger (docs/plan/ledger.tsv) cannot close on this PC, its tablet and Icarus. Everything else on
Windows, Android and Linux is the agents' to finish. Each line names the rows it holds, what is waiting and who acts.
Hardware lines are kept in docs/plan/native/hardware-owed.tsv, decisions in docs/plan/native/decisions.tsv; this page
reads them together. Ray tracing is Agent A's (rt/integrated) and is not listed here.

Kept 12-05. The step board (docs/plan/native/steps.tsv on main 6b1828bf27): 167 of 173 landed; open G2.9 (the default rate's tablet run), G10.10 (pacing on every device), G10.14b (two refreshes at 60 Hz after a stage load), G10.16 (another agent's), Z.2 and Z.3 (last, after every other step).

## Decisions the owner holds

| Rows | What is waiting | Why the agents cannot act | The owner's choice |
| --- | --- | --- | --- |
| M-026, M-036, M-117, M-174, N-2043, N-2045, N-1041 | The mod suites in the gate (tools/gate/scope.tsv `mods = off`) | The owner turned them off on 11-20; the tests themselves pass when run by hand (Agent D 12-03; M-087's 3620 here) | Turn the mod suites on in the gate, at the quick or main gate |
| N-1040, N-1042, N-1043, N-1044, N-1049, N-1052, N-1063, N-1069, N-1070, P-338 | Changes to the gate itself (tools/gate: pictures.py, band.py, gate.py's lanes and lock, the coverage and measure jobs) | Agent B's brief forbids edits to tools/gate and to fast_pipeline.py | Name the agent that may change tools/gate, or allow it for these rows |
| P-191, P-243 | Game rules that follow the screen's shape (the run volumes, the frustum rules) | Gameplay changes wait for the owner (11-13) | The answers already given 11-19 to be confirmed as the rule for the remaining actors |
| N-1017 | A run that switches a visible window to borderless full screen | Test windows stay hidden (the owner's rule); the switch is proved by unit tests and window-resize | Allow one visible run over the owner's display |
| P-049, P-057 | DLSS made off the render thread | DLSS is not installed on this PC (`[streamline] not installed`); installing it is a download | Allow the Streamline and DLSS download, or leave the rows to a tester with it |
| Z.2 | The end check's first check, "every row of the plan is closed" | The rows in "Hardware not here" below cannot be closed on this PC, its tablet or Icarus; the owner's order of 12-05 detaches them (and ray tracing) from the 173 steps | Z.2 is run with those rows listed as detached, not closed |
| Z.3 | The two builds installed and run: "the apk is installed over the tablet's game" | Agent B's brief allows only the test package (dev.nebula.galaxy.test) on the tablet, never the player's game (dev.nebula.galaxy); no release, tag or upload is the agents' | Install the final apk over the player's game yourself, or let the test package stand in for it; release, tag and upload after |
| (the gate's room) | D: at 98% (84 GB free after Agent B removed its own unused run folders on 12-05; a main run needs 80 GB, and the land of 6f97adc31 was refused at 70 GB) | 439 GB of D:/NebulaWork/build/game-data are stores of versions 40 to 59, which no branch reads (main is at 61, rt/integrated at 60); gamedata.py removes only stores unused for 14 days, so none of them goes yet | Allow removing the stores of versions below 60 (they are made again from the discs if ever asked for), or free room elsewhere |
| P-368 | The three program hooks the tracer filled (ENV_FETCH, AMBIENT_TERM, the fog curve) | rt/integrated keeps them as main does; removing them regenerates every program text, which the ray tracing merge also does, so it is done once, right after that merge | Approve the rt/integrated merge (B5); P-368 follows it |

## Hardware not here

| Rows | Needs | What is owed |
| --- | --- | --- |
| G10.10 (device part) | A low-end Android phone (about 4 GB, Mali), a variable-refresh PC display | The pacing matrix run on each |
| G10.16 (Metal part), M-074, P-030 (Metal part), P-031, P-035, P-302 | A Mac with Apple silicon, an iPhone | Metal's depth and stencil store and pictures; draw.native on Metal; Metal's frame waits (renderer_mtl_draw.mm, the MetalFX upscaler replaced; Vulkan's part is done); the scene pass's stores measured; the released app on Apple silicon; Metal's AA wait and bloom pipelines |
| M-031 (macOS), M-012 (macOS, iOS) | A Mac, an iPhone | The fatal handler with mods on; the microphone and camera backends |
| M-031 (Linux game run), M-012 (Linux), P-344, P-366 | A Linux desktop with a graphics card (an NVIDIA one for P-344) | tests/mods/aftercrash there; the microphone and camera backends; the present-wait quirk bounded by driver; FSR 3 on a real Linux driver |
| M-006 | A Windows on ARM64 machine | The game and the game module's guard built and run there |
| M-063 | A mouse plugged into the tablet | A click on the picture keeps the mouse hold on Android |
| P-363 | A 75 or 82 Hz display, a variable-refresh display, an Android device at a rate that is not a multiple of 60 | The frame pacing measured on each |
| P-027 | An HDR display (Windows HDR on) | The HDR 2-D layer's draws counted with HDR output; the hidden test window never switches HDR on |
