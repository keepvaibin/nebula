# Owner decisions and hardware owed

One table of what the ledger (docs/plan/ledger.tsv) cannot close on this PC, its tablet and Icarus. Everything else on
Windows, Android and Linux is the agents' to finish (Track A of docs/plan/06-TRACKS.md); the Apple rows are Track B there.
Hardware lines are kept in docs/plan/native/hardware-owed.tsv, decisions in docs/plan/native/decisions.tsv; this page
reads them together. Ray tracing is Agent A's (rt/integrated) and is not listed here.

Kept 12-05. The step board (docs/plan/native/steps.tsv): 167 of 173 landed; open G2.9 (the default rate's tablet run),
G10.10 (pacing on every device), G10.14b (two refreshes at 60 Hz after a stage load), G10.16 (its Metal part, Track B),
Z.2 and Z.3 (held to the very end).

## The owner's answers of 12-05

| Rows | What was waiting | The owner's answer |
| --- | --- | --- |
| M-026, M-036, M-117, M-174, N-2043, N-2045, N-1041 | The mod suites in the gate (tools/gate/scope.tsv `mods = off` since 11-20) | On again at the main gate (Track A) |
| N-1040, N-1042, N-1043, N-1044, N-1049, N-1052, N-1063, N-1069, N-1070, P-338 | Changes to the gate itself (tools/gate) | Agent B may edit tools/gate, only to close these rows; D:/NebulaWork/tools/fast_pipeline.py stays as it is |
| P-191, P-243 | Game rules that follow the screen's shape | The answers of 11-19 are the rule for the remaining actors |
| N-1017 | A visible run switching to borderless full screen | One visible run allowed |
| P-049, P-057 | DLSS made off the render thread | Kept as owed to the SDK: no Streamline or DLSS download now |
| (the gate's room) | D: at 98% | Done by the owner: the stores of versions 40 to 59 removed (v60 and v61 kept), about 518 GB free |
| Hardware rows below | Hardware not here | Kept apart, as listed below |
| Z.2, Z.3 | The end check; the two builds installed and run | Held to the very end: after Track A is at 100%, Track B and ray tracing are done. Z.3 uses dev.nebula.galaxy.test on the tablet; installing dev.nebula.galaxy, release, tag and upload are the owner's |

## Decisions the owner still holds

| Rows | What is waiting | Why the agents cannot act | The owner's choice |
| --- | --- | --- | --- |
| P-368 | The three program hooks the tracer filled (ENV_FETCH, AMBIENT_TERM, the fog curve) | rt/integrated keeps them as main does; removing them regenerates every program text, which the ray tracing merge also does, so it is done once, right after that merge | Approve the rt/integrated merge (B5); P-368 follows it |

## Hardware not here

| Rows | Needs | What is owed |
| --- | --- | --- |
| G10.10 (device part) | A low-end Android phone (about 4 GB, Mali), a variable-refresh PC display | The pacing matrix run on each |
| M-031 (Linux game run), M-012 (Linux), P-344, P-366 | A Linux desktop with a graphics card (an NVIDIA one for P-344) | tests/mods/aftercrash there; the microphone and camera backends; the present-wait quirk bounded by driver; FSR 3 on a real Linux driver |
| M-006 | A Windows on ARM64 machine | The game and the game module's guard built and run there |
| M-063 | A mouse plugged into the tablet | A click on the picture keeps the mouse hold on Android |
| P-363 | A 75 or 82 Hz display, a variable-refresh display, an Android device at a rate that is not a multiple of 60 | The frame pacing measured on each |
| P-027 | An HDR display (Windows HDR on) | The HDR 2-D layer's draws counted with HDR output; the hidden test window never switches HDR on |

The Apple rows (G10.16's Metal part, P-030's Metal part, P-031, P-035, P-302, M-074, M-031 macOS, M-012 macOS and iOS,
M-090 macOS, M-091 iOS) are Track B in docs/plan/06-TRACKS.md, run by the owner on a Mac.
