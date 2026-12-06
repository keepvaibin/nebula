# The two tracks to Nebula 100%

Set by the owner on 12-05. Every open step of docs/plan/native/steps.tsv and every open row of docs/plan/ledger.tsv is in
exactly one place below. Ray tracing (Agent A, rt/integrated) is in neither track. Z.2 and Z.3 wait until Track A is at
100%, Track B and ray tracing are done, and the owner asks for them.

## Track A - Nebula 100% (Windows, Linux, Android)

Finished by the agents on this PC, its tablet (R52WA0FXE5J, only dev.nebula.galaxy.test) and Icarus. When every line here
is closed, the agent stops and reports Track A ready.

| Group | Steps and rows | What closes it |
| --- | --- | --- |
| Pacing on the tablet and PC | G2.9, G10.10 (PC and tablet part), G10.14b | Their cards' runs with the tablet lock |
| Mods in the gate (owner 12-05: on) | M-026, M-036, M-117, M-174, N-2043, N-2045, N-1041 | tools/gate/scope.tsv `mods` on; the planned checks built; a recorded run of the tree |
| The gate's own tools (owner 12-05: allowed for these rows) | N-1040, N-1042, N-1043, N-1044, N-1049, N-1052, N-1063, N-1069, N-1070, P-338 | Changes to tools/gate, each with a test that fails before |
| GitHub and release checks | P-023, N-1045, N-1075 | An unsigned dry run; the push workflow's time; the emulator's start check |
| Game rules by the screen's shape (owner 12-05: the 11-19 answers are the rule) | P-191, P-243 | The remaining actors under the 11-19 rules |
| Engine, data path and loads | M-114, P-151, P-155, P-157, P-194, P-304, P-343, P-371, P-387, N-1077, N-1083 | Each row's own proof |
| Linux packaging | P-353, P-354 | A one-file Linux build; a windowed installer |
| Visible full-screen switch (owner 12-05: one run allowed) | N-1017 (already fixed by unit tests) | One visible borderless run over the owner's display |

Rows split between the tracks: P-030 (Vulkan's part done 12-05; Metal's part is Track B) and M-012 (Windows and Android
backends done; macOS and iOS in Track B, Linux under hardware not here).

## Track B - Nebula 100% (macOS / iOS)

Run by the owner in a separate session on an Apple silicon Mac with Xcode. Apart from Track A: none of these blocks it.

| Rows | What is owed |
| --- | --- |
| G10.16 (Metal part) | Metal's depth and stencil store (proof 10) and Metal's pictures (proof 1's Mac part) |
| P-030 (Metal part) | Metal's frame waits in renderer_mtl_draw.mm, the MetalFX upscaler replaced |
| P-031 | The Metal scene pass's stores (depth, stencil, multisampled colour) measured and cut |
| P-035 | The released Mac app run on Apple silicon |
| P-302 | Metal's AA self-test wait and the bloom's composite pipelines |
| M-074 | draw.native on macOS and iOS |
| M-031 (macOS) | The fatal handler with mods on, run on a Mac |
| M-012 (macOS, iOS) | The microphone and camera backends |
| M-090 (macOS) | A clipboard picture decoded by the system's codec, not stb_image |
| M-091 (iOS) | system.display filled by an iOS host |

## Apart from both tracks

| Kind | Rows | Why |
| --- | --- | --- |
| Hardware not here | G10.10 (low-end Mali phone, variable-refresh display), M-006, M-012 (Linux), M-031 (Linux game run), M-063, P-027, P-344, P-363, P-366 | docs/plan/05-OWNER-TABLE.md "Hardware not here"; kept as the owner decided 12-05 |
| SDK not installed | P-049, P-057 | DLSS (Streamline) is not on this PC; the owner keeps it so (12-05) |
| After the ray tracing merge | P-368 | Done once, right after the rt/integrated merge (B5) |
| The end | Z.2, Z.3 | Held to the very end (owner 12-05); Z.3 uses dev.nebula.galaxy.test on the tablet; installing dev.nebula.galaxy, release, tag and upload are the owner's |
