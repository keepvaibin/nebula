---
title: Message tags
shortTitle: Message tags
intro: Bracketed formatting tags for delays, pagination, icons, text scaling, colors, and player names in game messages.
contentType: reference
---

## About message tags

Game dialogue and UI strings support inline control tags for timing delays, page breaks, icon glyphs, font sizing, text colors, and dynamic player names. In mod message files and LumaScript strings, tags are written in square brackets; the asset cooker, C mod API, and LumaScript all share this single tag table.

Tag names are case-insensitive. Numeric parameters accept decimal values or hexadecimal values prefixed with `0x`.

| Written | Group | Tag | Largest number | Effect |
|---|---|---|---|---|
| `[wait n]` | 1 | 0 | 65535 | Pauses text display for `n` frames. |
| `[page]` | 1 | 1 |  | Ends the current text box; remaining text appears on the next button press. |
| `[middle]` | 1 | 2 |  | Vertically centers text within the text box. |
| `[center]` | 1 | 3 |  | Horizontally centers the current line. |
| `[sound NAME]` | 2 | 0 | 124 characters | Plays system sound `NAME` when text rendering reaches this point. |
| `[icon n]` | 3 | n | 65535 | Renders glyph `n` from the game's icon font (buttons, stars, coins). |
| `[small]` | 4 | 0 |  | Scales subsequent text to 75% of normal size. |
| `[normal]` | 4 | 1 |  | Restores subsequent text to 100% (default) size. |
| `[large]` | 4 | 2 |  | Scales subsequent text to 150% of normal size. |
| `[player]` | 5 | 0 |  | Inserts the active player's name (Mario or Luigi). |
| `[player_name n]` | 5 | 0 | 255 | Inserts player name entry `n` (`System_PlayerName0n` for Mario, `1n` for Luigi). |
| `[number t i]` | 6 | t | 65535 | Inserts numeric format argument `i`; tag `t` values `5` through `9` zero-pad to 2–6 digits. |
| `[string t i]` | 7 | t | 65535 | Inserts string format argument `i`. |
| `[race_time]` | 9 | 5 |  | Inserts the elapsed time of the current race. |
| `[best_time n]` | 9 | n | 65535 | Inserts the best recorded time for race `n`. |
| `[font NAME]` | 10 | 0 | 124 characters | Switches subsequent text to game font `NAME`. |
| `[color n]` | 255 | 0 | 255 | Switches subsequent text to game color index `n`; `0` restores the default text color. |

- Escape a literal `[` as `[[`. In LumaScript string values, unrecognized bracket sequences remain literal text; in mod message JSON files, the asset cooker rejects unrecognized tags and reports the line, column, and offending token.
- Use `[tag G T u...]` to emit an arbitrary raw tag with group `G`, tag ID `T`, and raw parameter units `u...`.
- `lumalink extract` converts binary game tags back into these bracketed names, falling back to `[tag G T u...]` for unnamed tags.

## Further reading

* [LumaScript reference](index.md)
