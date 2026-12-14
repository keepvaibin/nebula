# Judges for the v2 overhaul

Programs that look at pictures of the game and say, with a number and a place, whether a known defect is in them; and one
program that takes all the pictures and the speed measurements and writes one report.

| File | What it is |
|---|---|
| `judge_geometry.py` | dark facets, raster polygons in the traced picture, speckle, card edges, corners on round outlines |
| `judge_water.py` | squares, straight seams, chrome streaks, a waterfall's flow, waves near and far, water outside its vessel, clarity, texture blocks |
| `judge_lighting_pbr.py` | the sun's direction, highlights burnt to white, painted highlights, unlit things, colour that does not belong, light above the reference, the white furnace, fireflies, bloom that pulses, banding |
| `judge_motion_temporal.py` | shimmer, Star Bits in lockstep, the way into first person, sharpness, history at a camera cut |
| `picture_error.py` | PSNR, SSIM, FLIP and the error in light against a reference |
| `contact_sheets.py` | 3840 x 2160 sheets: the three looks beside the reference, and before beside after |
| `scenes.py` | the 16 scenes and 5 sequences: where the camera stands, what is photographed when, which checks hold |
| `verify_report.py` | the limits of the benchmark and the cold compile, and the report |
| `run_overhaul_gpu_verify.py` | the whole run |
| `calibration.py`, `synthetic.py` | what each check must refuse and must accept |
| `test_judges.py`, `test_gpu_verify.py`, `mutation_check.py` | the tests, and the test of the tests |

They need Python 3.12 with numpy and Pillow, and pytest for the tests. Nothing is random without a fixed seed, and the same
pictures give the same figures.

## Running them

```
python -m pytest tools/verify/v2_judges                     the tests
python tools/verify/v2_judges/run_overhaul_gpu_verify.py --dry-run
python tools/verify/v2_judges/run_overhaul_gpu_verify.py --bin FOLDER --out FOLDER
python tools/verify/v2_judges/mutation_check.py             changes the programs one line at a time: every change must be noticed
python tools/verify/v2_judges/calibration.py --markdown     the tables below
```

`--dry-run` starts no game. It checks every program, argument, setting, stage, class and test a live run would use, runs every
judge on made pictures, plants faults that must be told, makes the contact sheets and a report, and judges the calibration
pictures. It takes about two minutes.

A live run cooks `game.pak` with the importer in `--bin`, measures the cold compiles, runs the benchmark in six configurations
on Direct3D 12 and Vulkan, takes the pictures, judges them and writes `overhaul-gpu-verify-report.md` and `.json` into `--out`.
It waits for the machine's gate lock first and frees it however it ends. Stopped and started again with the same `--out`, it
goes on where it was; pictures of another build are taken again. `--scenes`, `--looks` and `--renderers` run a part, and the
report then says it is a part.

Cold compiles need `--diagnostics rt-cold-pipelines`. A live run refuses to start without it, because the other way to a
cold start would be to empty the driver's cache.

## Reading a result

`FAIL water.squares: 0.195 ... (<= 0.07)` names the check, the value, the limit and the place in the picture. A check whose picture
or region is missing has no number and fails; nothing is skipped in silence.

## What the judges cannot say

- **The limits are from these pictures.** Each limit lies between the owner's pictures of a defect and pictures of the same kind of
  place without it. A clean case must be at least 1.25 times inside its limit and a faulty one 1.2 times outside (the white furnace and
  `water.waves_cover`, which are shares of one, have limits of their own for a clean case: `CLEAR` in `calibration.py`).
  `water.seam` has the least room on real pictures (1.2 times outside), then `lighting.baked_highlight` (1.3) and
  `lighting.unlit` (1.4).
- **Seven checks have never met a picture of the game**, only made ones: `lighting.furnace_most`, `lighting.furnace_least` (which
  read the renderer's own table), `lighting.overshoot`, `motion.after_cut`, `water.containment`, `water.waves_far` and
  `water.waves_cover`. Twelve others have passed real pictures or logs but never refused one: `lighting.banding`,
  `lighting.bloom_pulse`, the five `motion.entry_` checks, `motion.twinkle`, `motion.shot_id`, `motion.history_reset`,
  `water.blocks` and `water.clarity`. Three have refused real pictures, with no clean one to set beside them: `geometry.card`,
  `lighting.baked_highlight` and `lighting.unlit`. When one of these fails in a live run, look at the place it names before
  believing it.
- **The game's pictures are not in the repository.** `NEBULA_V2_ISSUES` and `NEBULA_V2_EVIDENCE` say where they are. Without them the
  tests skip those rows; with `NEBULA_V2_PICTURES=required` a missing picture is a failure.
- **`lighting.sun_fixed` reads the log**, and the game writes the sun's line again only when the sun turned by 10 degrees or has another
  source. One line over the camera's steps therefore passes; a turn of less than 10 degrees is left to `lighting.sun_views`. It
  fails on m19: there the sun keeps its height over the player's ground, or follows the brightest part of the sky.
- **Facets in the traced picture are judged against the Original look's**, taken at the same frame: an edge the original art has too is not a
  defect. A model whose own mesh is wrong in both looks passes.
- **Two cameras were worked out from the disc's models**, not seen in the game yet: the round planet of 100450 and the bridge of 100535.
  On the first live run look at scenes 6 and 12 before trusting their figures.
- **A camera cut is one the game makes**: a test's camera cuts where it is first shown and where the game's own comes back, never
  where a held camera jumps. So the other shot of every scene is the game's own camera.
- **First person and Melty Molten use the game's own camera**, so their pictures move if the game's camera does.
- **The benchmark limits are those of one machine**, an RTX 5090 at 3840 x 2160 (Contract 5 of the overhaul). Contract 5 names no limit for DLSS
  Performance with the built-in denoiser; it is held to the one for DLSS Quality.

## Calibration

Values as measured; the margin is how many times the value is inside or outside its limit.

### The owner's pictures

| Case | Shows | Check | Value | Limit | Verdict | Margin |
|---|---|---|---|---|---|---|
| 100007 water.squares | turquoise squares at the rim | `water.squares` | 0.169 | ≤ 0.07 | FAIL | 2.4x |
| 100014 water.squares | squares on the bed | `water.squares` | 0.195 | ≤ 0.07 | FAIL | 2.8x |
| 100014 geometry.facets | dark triangles on the sand | `geometry.facets` | 0.231 | ≤ 0.04 | FAIL | 5.8x |
| 100033 water.seam | a straight line between pale and deep water | `water.seam` | 0.171 | ≤ 0.14 | FAIL | 1.2x |
| 100134 geometry.facets | flat panels under water | `geometry.facets` | 0.175 | ≤ 0.04 | FAIL | 4.4x |
| 100226 water.squares | world cells on the sea bed | `water.squares` | 0.155 | ≤ 0.07 | FAIL | 2.2x |
| 100329 geometry.facets | black diamonds on the wooden rim | `geometry.facets` | 1.34 | ≤ 0.04 | FAIL | 33.5x |
| 100346 geometry.card | the lower butterfly's card | `geometry.card` | 0.481 | ≤ 0.08 | FAIL | 6.0x |
| 100346 geometry.card, the upper one | the upper butterfly's card | `geometry.card` | 0.661 | ≤ 0.08 | FAIL | 8.3x |
| 100358 geometry.facets | white quads on the stone | `geometry.facets` | 0.292 | ≤ 0.04 | FAIL | 7.3x |
| 100358 geometry.facets, the grass | neon polygons on the grass | `geometry.facets` | 0.136 | ≤ 0.04 | FAIL | 3.4x |
| 100405 geometry.speckle | grain along the pipe's shadow | `geometry.speckle` | 0.0424 | ≤ 0.02 | FAIL | 2.1x |
| 100450 geometry.outline | flat sides on a round planet | `geometry.outline` | 0.00174 | ≤ 0.0012 | FAIL | 1.5x |
| 100535 and 100544 lighting.sun_views | the castle bridge under two suns | `lighting.sun_views` | 0.598 | ≤ 0.25 | FAIL | 2.4x |
| 100741 lighting.foreign | the left wing is a solid lens | `lighting.foreign` | 0.466 | ≤ 0.1 | FAIL | 4.7x |
| 100741 lighting.foreign, the right wing | the right wing is a solid lens | `lighting.foreign` | 0.4 | ≤ 0.1 | FAIL | 4.0x |
| 100828 water.streaks | chrome ribs over the waterfall | `water.streaks` | 0.224 | ≤ 0.085 | FAIL | 2.6x |
| 100928 motion.sharpness | the swoop's blur over the whole picture | `motion.sharpness` | 0.136 | ≥ 0.45 | FAIL | 3.3x |
| 101118 lighting.hot_spots | highlights burnt to white | `lighting.hot_spots` | 0.038 | ≤ 0.015 | FAIL | 2.5x |
| 101118 geometry.facets | hexagons at the saucer's rim | `geometry.facets` | 0.0801 | ≤ 0.04 | FAIL | 2.0x |
| 101133 lighting.hot_spots | highlights burnt to white | `lighting.hot_spots` | 0.05 | ≤ 0.015 | FAIL | 3.3x |
| 101133 and 101139 lighting.sun_views | the same saucer under two suns | `lighting.sun_views` | 0.477 | ≤ 0.25 | FAIL | 1.9x |
| 101205 geometry.facets | black polygons at the saucer's rim | `geometry.facets` | 0.604 | ≤ 0.04 | FAIL | 15.1x |
| 101357 lighting.baked_highlight | a painted highlight on the Star Bit | `lighting.baked_highlight` | 0.0532 | ≤ 0.04 | FAIL | 1.3x |
| 101357 lighting.unlit | a fern at full light in the shade | `lighting.unlit` | 2.86 | ≤ 2 | FAIL | 1.4x |
| 101410 geometry.speckle | dark dots on the leaves | `geometry.speckle` | 0.134 | ≤ 0.02 | FAIL | 6.7x |

### Audit evidence and captures

| Case | Shows | Check | Value | Limit | Verdict | Margin |
|---|---|---|---|---|---|---|
| rim, one level | the wooden rim as it must be | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| rim, two levels | black diamonds | `geometry.facets` | 1.49 | ≤ 0.04 | FAIL | 37.3x |
| rim, two levels, with a reference | black diamonds | `geometry.facets` | 1.51 | ≤ 0.04 | FAIL | 37.8x |
| rim's outline, one level | a round rim | `geometry.outline` | 0.000822 | ≤ 0.0012 | pass | 1.5x |
| rim's outline, two levels | corners on the rim | `geometry.outline` | 0.00237 | ≤ 0.0012 | FAIL | 2.0x |
| rim's source, one level | all of the rim is traced | `geometry.fallback` | 0 | ≤ 0.002 | pass | ∞ |
| rim's source, two levels | a quarter of it is the raster's | `geometry.fallback` | 0.24 | ≤ 0.002 | FAIL | 120.2x |
| slab, one level | the stone as it must be | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| slab, two levels | white quads | `geometry.facets` | 0.866 | ≤ 0.04 | FAIL | 21.6x |
| slab's source, one level | all of the stone is traced | `geometry.fallback` | 0 | ≤ 0.002 | pass | ∞ |
| slab's source, two levels | the raster's quads | `geometry.fallback` | 0.156 | ≤ 0.002 | FAIL | 77.8x |
| saucer, one level | the saucer as it must be | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| saucer, two levels | black polygons | `geometry.facets` | 0.17 | ≤ 0.04 | FAIL | 4.2x |
| saucer's source, one level | all of the rim is traced | `geometry.fallback` | 0 | ≤ 0.002 | pass | ∞ |
| saucer's source, two levels | the raster's polygons | `geometry.fallback` | 0.00493 | ≤ 0.002 | FAIL | 2.5x |
| saucer from above | a clean rim | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| leaf, ray tracing off | no dots | `geometry.speckle` | 0.00192 | ≤ 0.02 | pass | 10.4x |
| leaf, ray tracing on | dark dots | `geometry.speckle` | 0.114 | ≤ 0.02 | FAIL | 5.7x |
| pipe, ray tracing off | no grain | `geometry.speckle` | 0.00907 | ≤ 0.02 | pass | 2.2x |
| pipe, path traced | no grain | `geometry.speckle` | 0.00888 | ≤ 0.02 | pass | 2.3x |
| rim's water | squares at the rim | `water.squares` | 0.115 | ≤ 0.07 | FAIL | 1.6x |
| deep water, ray traced | waves and no squares | `water.squares` | 0 | ≤ 0.07 | pass | ∞ |
| deep water, ray tracing off | waves and no squares | `water.squares` | 0.0106 | ≤ 0.07 | pass | 6.6x |
| sun on the beach | it stands while the camera steps | `lighting.sun_fixed` | 0 | ≤ 0.5 | pass | ∞ |
| sun in Gusty Garden | it stands while the camera steps | `lighting.sun_fixed` | 0 | ≤ 0.5 | pass | ∞ |
| sun over Good Egg | it turns where Mario is put down | `lighting.sun_fixed` | 16 | ≤ 0.5 | FAIL | 32.0x |
| sun over Battlerock | it walks across the sky | `lighting.sun_fixed` | 29.5 | ≤ 0.5 | FAIL | 59.1x |
| cache cells on the bed | the world cache's cells | `water.squares` | 0.13 | ≤ 0.07 | FAIL | 1.9x |
| the bed without the cache | no cells | `water.squares` | 0 | ≤ 0.07 | pass | ∞ |
| open sea | no line across it | `water.seam` | 0.0708 | ≤ 0.14 | pass | 2.0x |
| open sea, path traced | no line across it | `water.seam` | 0.0833 | ≤ 0.14 | pass | 1.7x |
| shallow water | no line across it | `water.seam` | 0.0229 | ≤ 0.14 | pass | 6.1x |
| waterfall, ray tracing on | chrome ribs | `water.streaks` | 0.124 | ≤ 0.085 | FAIL | 1.5x |
| waterfall, ray tracing off | soft water | `water.streaks` | 0.052 | ≤ 0.085 | pass | 1.6x |
| waterfall over 3 frames, ray tracing on | the mirror stands still | `water.fall_still` | 0.945 | ≤ 0.75 | FAIL | 1.3x |
| waterfall over 3 frames, ray tracing on | the mirror stands still | `water.fall_flow` | 0 | ≥ 2 | FAIL | ∞ |
| waterfall over 3 frames, ray tracing off | 48 lines a frame | `water.fall_still` | 0.521 | ≤ 0.75 | pass | 1.4x |
| waterfall over 3 frames, ray tracing off | 48 lines a frame | `water.fall_flow` | 48 | ≥ 2 | pass | 24.0x |
| waterfall over 12 frames, ray tracing on | the mirror stands still | `water.fall_still` | 0.819 | ≤ 0.5 | FAIL | 1.6x |
| waterfall over 12 frames, ray tracing on | the mirror stands still | `water.fall_flow` | 0 | ≥ 2 | FAIL | ∞ |
| waterfall over 12 frames, ray tracing off | 48 lines a frame | `water.fall_still` | 0.222 | ≤ 0.5 | pass | 2.2x |
| waterfall over 12 frames, ray tracing off | 48 lines a frame | `water.fall_flow` | 48 | ≥ 2 | pass | 24.0x |
| under water | the bed against the path tracer's | `water.clarity` | 0.942 | ≥ 0.6 | pass | 1.6x |
| under water, blocks | no grid | `water.blocks` | 1.03 | ≤ 1.35 | pass | 1.3x |
| saucers' sun | one sun over a camera's move | `lighting.sun_views` | 0.0265 | ≤ 0.25 | pass | 9.4x |
| Observatory's sun | one sun over a camera's move | `lighting.sun_views` | 0.0152 | ≤ 0.25 | pass | 16.4x |
| saucers' highlights | no lobe burnt to white | `lighting.hot_spots` | 0.00622 | ≤ 0.015 | pass | 2.4x |
| saucers' highlights, path traced | no lobe burnt to white | `lighting.hot_spots` | 0.00659 | ≤ 0.015 | pass | 2.3x |
| a bee's body | only the scene's colours | `lighting.foreign` | 0 | ≤ 0.1 | pass | ∞ |
| night sky, Observatory | no bands | `lighting.banding` | 0.00047 | ≤ 0.1 | pass | 212.6x |
| night sky, saucers | no bands | `lighting.banding` | 9.03e-05 | ≤ 0.1 | pass | 1107.1x |
| pipe over 4 frames, path traced | it stands still | `motion.shimmer` | 0.00203 | ≤ 0.02 | pass | 9.8x |
| pipe over 4 frames, not filtered | it boils | `motion.shimmer` | 0.096 | ≤ 0.02 | FAIL | 4.8x |
| saucers over 4 frames, not filtered | single bright samples | `lighting.fireflies` | 115 | ≤ 20 | FAIL | 5.7x |
| pipe's fireflies, path traced | none | `lighting.fireflies` | 0.804 | ≤ 20 | pass | 24.9x |
| pipe's bloom, path traced | a steady glow | `lighting.bloom_pulse` | 0.000106 | ≤ 0.05 | pass | 473.8x |
| the way into first person | smooth, inward, sharp | `motion.entry_stretch` | 0.00187 | ≤ 0.03 | pass | 16.0x |
| the way into first person | smooth, inward, sharp | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| the way into first person | smooth, inward, sharp | `motion.entry_closes` | 0.714 | ≥ 0.1 | pass | 7.1x |
| the way into first person | smooth, inward, sharp | `motion.entry_jump` | 1.01 | ≤ 4 | pass | 4.0x |
| the way into first person | smooth, inward, sharp | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| the way into first person | smooth, inward, sharp | `motion.sharpness` | 1.19 | ≥ 0.45 | pass | 2.6x |
| two Star Bits | each with its own phase | `motion.twinkle` | 0.0238 | ≤ 0.5 | pass | 21.0x |

### Planted faults

| Case | Shows | Check | Value | Limit | Verdict | Margin |
|---|---|---|---|---|---|---|
| curved rim, clean | clean | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| curved rim, planted | dark diamonds | `geometry.facets` | 1.83 | ≤ 0.04 | FAIL | 45.8x |
| grass, clean | clean | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| grass, planted | neon diamonds | `geometry.facets` | 1.84 | ≤ 0.04 | FAIL | 45.9x |
| grass against a reference, clean | clean | `geometry.facets` | 0 | ≤ 0.04 | pass | ∞ |
| grass against a reference, planted | neon diamonds | `geometry.facets` | 1.84 | ≤ 0.04 | FAIL | 45.9x |
| traced source, clean | clean | `geometry.fallback` | 0 | ≤ 0.002 | pass | ∞ |
| traced source, planted | one raster diamond | `geometry.fallback` | 0.00754 | ≤ 0.002 | FAIL | 3.8x |
| leaf, clean | clean | `geometry.speckle` | 0 | ≤ 0.02 | pass | ∞ |
| leaf, planted | front and back mixed | `geometry.speckle` | 0.106 | ≤ 0.02 | FAIL | 5.3x |
| butterfly, clean | clean | `geometry.card` | 0 | ≤ 0.08 | pass | ∞ |
| butterfly, planted | its card | `geometry.card` | 1.24 | ≤ 0.08 | FAIL | 15.5x |
| planet, clean | clean | `geometry.outline` | 0.000371 | ≤ 0.0012 | pass | 3.2x |
| planet, planted | 24 sides | `geometry.outline` | 0.00249 | ≤ 0.0012 | FAIL | 2.1x |
| sea, squares, clean | clean | `water.squares` | 0 | ≤ 0.07 | pass | ∞ |
| sea, squares, planted | a coarse texture | `water.squares` | 0.467 | ≤ 0.07 | FAIL | 6.7x |
| sea, seam, clean | clean | `water.seam` | 0 | ≤ 0.14 | pass | ∞ |
| sea, seam, planted | two bodies of water | `water.seam` | 0.417 | ≤ 0.14 | FAIL | 3.0x |
| sea, grid, clean | clean | `water.blocks` | 1.01 | ≤ 1.35 | pass | 1.3x |
| sea, grid, planted | an 8 pixel grid | `water.blocks` | 342 | ≤ 1.35 | FAIL | 253.7x |
| waves, a ring, clean | clean | `water.waves_far` | 0.0599 | ≥ 0.012 | pass | 5.0x |
| waves, a ring, clean | clean | `water.waves_cover` | 1 | ≥ 0.9 | pass | 1.1x |
| waves, a ring, planted | waves about Mario alone | `water.waves_far` | 0.0002 | ≥ 0.012 | FAIL | 59.9x |
| waves, a ring, planted | waves about Mario alone | `water.waves_cover` | 0.00106 | ≥ 0.9 | FAIL | 846.0x |
| waves, none, clean | clean | `water.waves_far` | 0.0599 | ≥ 0.012 | pass | 5.0x |
| waves, none, clean | clean | `water.waves_cover` | 1 | ≥ 0.9 | pass | 1.1x |
| waves, none, planted | still water | `water.waves_far` | 0 | ≥ 0.012 | FAIL | ∞ |
| waves, none, planted | still water | `water.waves_cover` | 0 | ≥ 0.9 | FAIL | ∞ |
| bowl, clean | clean | `water.containment` | 0 | ≤ 0.01 | pass | ∞ |
| bowl, planted | water past the rim | `water.containment` | 0.326 | ≤ 0.01 | FAIL | 32.6x |
| sea bed, clean | clean | `water.clarity` | 1 | ≥ 0.6 | pass | 1.7x |
| sea bed, planted | murk and blur | `water.clarity` | 0.188 | ≥ 0.6 | FAIL | 3.2x |
| fall over 3 frames, clean | clean | `water.fall_still` | -0.00662 | ≤ 0.75 | pass | ∞ |
| fall over 3 frames, clean | clean | `water.fall_flow` | 28 | ≥ 2 | pass | 14.0x |
| fall over 3 frames, planted | a mirror that stands still | `water.fall_still` | 0.96 | ≤ 0.75 | FAIL | 1.3x |
| fall over 3 frames, planted | a mirror that stands still | `water.fall_flow` | 0 | ≥ 2 | FAIL | ∞ |
| fall over 12 frames, clean | clean | `water.fall_still` | -0.000435 | ≤ 0.5 | pass | ∞ |
| fall over 12 frames, clean | clean | `water.fall_flow` | 28 | ≥ 2 | pass | 14.0x |
| fall over 12 frames, planted | a mirror that stands still | `water.fall_still` | 0.96 | ≤ 0.5 | FAIL | 1.9x |
| fall over 12 frames, planted | a mirror that stands still | `water.fall_flow` | 0 | ≥ 2 | FAIL | ∞ |
| fall's ribs, clean | clean | `water.streaks` | 0.0274 | ≤ 0.085 | pass | 3.1x |
| fall's ribs, planted | chrome ribs | `water.streaks` | 0.33 | ≤ 0.085 | FAIL | 3.9x |
| sun in the log, clean | clean | `lighting.sun_fixed` | 0 | ≤ 0.5 | pass | ∞ |
| sun in the log, planted | it goes with the camera | `lighting.sun_fixed` | 4.9 | ≤ 0.5 | FAIL | 9.8x |
| sun over a turn, clean | clean | `lighting.sun_fixed` | 0 | ≤ 0.5 | pass | ∞ |
| sun over a turn, planted | a second sun in one view | `lighting.sun_fixed` | 20.4 | ≤ 0.5 | FAIL | 40.8x |
| stone in two views, clean | clean | `lighting.sun_views` | 0.00842 | ≤ 0.25 | pass | 29.7x |
| stone in two views, planted | lit from the other side | `lighting.sun_views` | 0.767 | ≤ 0.25 | FAIL | 3.1x |
| ball's lobe, clean | clean | `lighting.hot_spots` | 0 | ≤ 0.015 | pass | ∞ |
| ball's lobe, planted | burnt to white | `lighting.hot_spots` | 0.023 | ≤ 0.015 | FAIL | 1.5x |
| ball's paint, clean | clean | `lighting.baked_highlight` | 0 | ≤ 0.04 | pass | ∞ |
| ball's paint, planted | a painted highlight | `lighting.baked_highlight` | 0.077 | ≤ 0.04 | FAIL | 1.9x |
| ball against a reference, clean | clean | `lighting.overshoot` | 0 | ≤ 0.004 | pass | ∞ |
| ball against a reference, planted | a lobe too many | `lighting.overshoot` | 0.045 | ≤ 0.004 | FAIL | 11.3x |
| fern, clean | clean | `lighting.unlit` | 1.05 | ≤ 2 | pass | 1.9x |
| fern, planted | art at full light | `lighting.unlit` | 7.89 | ≤ 2 | FAIL | 3.9x |
| wing, clean | clean | `lighting.foreign` | 0 | ≤ 0.1 | pass | ∞ |
| wing, planted | a room that is not there | `lighting.foreign` | 0.585 | ≤ 0.1 | FAIL | 5.8x |
| furnace, light lost, clean | clean | `lighting.furnace_most` | 1 | ≤ 1.02 | pass | 1.0x |
| furnace, light lost, clean | clean | `lighting.furnace_least` | 0.999 | ≥ 0.95 | pass | 1.1x |
| furnace, light lost, planted | one scatter alone | `lighting.furnace_least` | 0.317 | ≥ 0.95 | FAIL | 3.0x |
| furnace, light gained, clean | clean | `lighting.furnace_most` | 1 | ≤ 1.02 | pass | 1.0x |
| furnace, light gained, clean | clean | `lighting.furnace_least` | 0.999 | ≥ 0.95 | pass | 1.1x |
| furnace, light gained, planted | a lobe twice | `lighting.furnace_most` | 1.25 | ≤ 1.02 | FAIL | 1.2x |
| lamp's samples, clean | clean | `lighting.fireflies` | 0 | ≤ 20 | pass | ∞ |
| lamp's samples, planted | bright samples shown | `lighting.fireflies` | 287 | ≤ 20 | FAIL | 14.4x |
| lamp's bloom, clean | clean | `lighting.bloom_pulse` | 0.00137 | ≤ 0.05 | pass | 36.4x |
| lamp's bloom, planted | a plain average | `lighting.bloom_pulse` | 0.229 | ≤ 0.05 | FAIL | 4.6x |
| night sky, clean | clean | `lighting.banding` | 0 | ≤ 0.1 | pass | ∞ |
| night sky, planted | rounded without noise | `lighting.banding` | 0.803 | ≤ 0.1 | FAIL | 8.0x |
| pipe's shade, clean | clean | `motion.shimmer` | 2.1e-05 | ≤ 0.02 | pass | 952.8x |
| pipe's shade, planted | new noise each frame | `motion.shimmer` | 0.0909 | ≤ 0.02 | FAIL | 4.5x |
| Star Bits, clean | clean | `motion.twinkle` | -0.198 | ≤ 0.5 | pass | ∞ |
| Star Bits, planted | one counter for all | `motion.twinkle` | 1 | ≤ 0.5 | FAIL | 2.0x |
| swoop, stretched, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, stretched, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, stretched, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, stretched, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, stretched, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, stretched, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, stretched, planted | one step wider than tall | `motion.entry_stretch` | 0.076 | ≤ 0.03 | FAIL | 2.5x |
| swoop, a jump, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, a jump, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, a jump, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, a jump, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, a jump, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, a jump, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, a jump, planted | one step eight times the others | `motion.entry_jump` | 7.26 | ≤ 4 | FAIL | 1.8x |
| swoop, back out, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, back out, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, back out, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, back out, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, back out, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, back out, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, back out, planted | one step outward | `motion.entry_back` | 0.0297 | ≤ 0.01 | FAIL | 3.0x |
| swoop, smeared, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, smeared, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, smeared, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, smeared, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, smeared, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, smeared, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, smeared, planted | six pictures in one | `motion.sharpness` | 0.169 | ≥ 0.45 | FAIL | 2.7x |
| swoop, one picture blurred, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, one picture blurred, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, one picture blurred, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, one picture blurred, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, one picture blurred, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, one picture blurred, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, one picture blurred, planted | one picture of twelve | `motion.sharpness` | 0.112 | ≥ 0.45 | FAIL | 4.0x |
| swoop, no way in, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, no way in, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, no way in, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, no way in, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, no way in, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, no way in, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, no way in, planted | the view never closes in | `motion.entry_closes` | 2.44e-15 | ≥ 0.1 | FAIL | 40941814794277.2x |
| swoop, lost, clean | clean | `motion.entry_stretch` | 0.000112 | ≤ 0.03 | pass | 268.9x |
| swoop, lost, clean | clean | `motion.entry_back` | -0 | ≤ 0.01 | pass | ∞ |
| swoop, lost, clean | clean | `motion.entry_closes` | 0.224 | ≥ 0.1 | pass | 2.2x |
| swoop, lost, clean | clean | `motion.entry_jump` | 1 | ≤ 4 | pass | 4.0x |
| swoop, lost, clean | clean | `motion.entry_lost` | 0 | ≤ 0.2 | pass | ∞ |
| swoop, lost, clean | clean | `motion.sharpness` | 0.733 | ≥ 0.45 | pass | 1.6x |
| swoop, lost, planted | pictures of another place | `motion.entry_lost` | 0.364 | ≤ 0.2 | FAIL | 1.8x |
| shots, history kept, clean | clean | `motion.shot_id` | 0 | ≤ 0 | pass | ∞ |
| shots, history kept, clean | clean | `motion.history_reset` | 0 | ≤ 0 | pass | ∞ |
| shots, history kept, planted | over a cut | `motion.history_reset` | 1 | ≤ 0 | FAIL | ∞ |
| shots, history lost, clean | clean | `motion.shot_id` | 0 | ≤ 0 | pass | ∞ |
| shots, history lost, clean | clean | `motion.history_reset` | 0 | ≤ 0 | pass | ∞ |
| shots, history lost, planted | with no cut | `motion.history_reset` | 1 | ≤ 0 | FAIL | ∞ |
| shots, two ids a cut, clean | clean | `motion.shot_id` | 0 | ≤ 0 | pass | ∞ |
| shots, two ids a cut, clean | clean | `motion.history_reset` | 0 | ≤ 0 | pass | ∞ |
| shots, two ids a cut, planted | the id goes up twice | `motion.shot_id` | 1 | ≤ 0 | FAIL | ∞ |
| shots, no id for a cut, clean | clean | `motion.shot_id` | 0 | ≤ 0 | pass | ∞ |
| shots, no id for a cut, clean | clean | `motion.history_reset` | 0 | ≤ 0 | pass | ∞ |
| shots, no id for a cut, planted | the id stays | `motion.shot_id` | 1 | ≤ 0 | FAIL | ∞ |
| cut, clean | clean | `motion.after_cut` | -5.07e-05 | ≤ 0.02 | pass | ∞ |
| cut, planted | a tenth of the old shot | `motion.after_cut` | 0.0958 | ≤ 0.02 | FAIL | 4.8x |
