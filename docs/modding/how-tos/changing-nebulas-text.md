---
title: Changing Nebula's text and graphics
shortTitle: Change Nebula's text
intro: Translate or customize Nebula's added UI strings—including the settings menu, HOME Menu, and achievement screens—and override their layouts and textures.
contentType: how-tos
---

## About Nebula's UI elements

Nebula adds several interface elements on top of Super Mario Galaxy: the **Quit** button, quit and cutscene-skip prompts, achievement pop-ups, the achievement board, the Observatory's Achievement Luma, the HOME Menu, and the settings overlay.

Nebula builds these screens using the game's native layouts, fonts, and textures, pulling localized text from a central string table (`localization/NebulaText.tsv`). Mods can override individual strings, switch built-in languages, or supply full translations for languages the original game did not support.

## UI elements, text IDs, and assets

| Element | Text IDs | Game layouts and art |
| --- | --- | --- |
| **Quit** button on file select | `Quit` | `LayoutData/FileSelect.arc` (**Start** button style) |
| Quit confirmation prompt | `QuitQuestion` | `LayoutData/SysInfoWindow.arc` (**Yes** and **No** buttons) |
| Cutscene-skip prompt | `SkipCutsceneQuestion` | `LayoutData/SysInfoWindow.arc` |
| Achievement pop-up | `AchievementGet`; `Achievement.ID` (or `Achievement.ID.Luigi` on a Luigi file when defined); `AchievementsUnlocked` for 3+ simultaneous unlocks (`{n}` is the count) | `LayoutData/InformationWindow.arc` (window `InfoWinC`, text `ConfirmC`, picture-font icons `ConfirmU`). See [Achievement icons](#achievement-icons). |
| Achievement board | `BoardTitle`, `TabAll`, `TabStory`, `TabChallenges`, `TabExtras`, `TabStats`, `FilterAll`, `FilterUnlocked`, `FilterLocked`, `BoardCount`, `BoardPercent`, `BoardEmptyUnlocked`, `BoardEmptyLocked`, `Achievement.ID`, `AchievementHint.ID` (shown once unlocked), `AchievementLocked`, `StatsFile`, `StatsAllTime`, `Stat` IDs, `PlayTime`, `DateFormat`, `DigitGroup`, `HintTabs`, `HintMove`, `BoardBack` | `LayoutData/InformationWindow.arc` (text), `SysInfoWindowMini.arc` (windows), `BackButton.arc` (buttons), `MapGalaxyBg.arc` (galaxy map background without frame) |
| Observatory Achievement Luma | `LumaGreeting`, followed by `LumaBoard` on the next page | `LayoutData/TalkBalloonEvent.arc` |
| HOME Menu | `HomeMenuTitle`, `HomeMenuReturn`, `HomeMenuReset`, `Quit`; prompts `ResetQuestion` or `QuitQuestion` plus `UnsavedLost`, answered with `HomeMenuNo` and `HomeMenuYes` | Settings menu prompt window and buttons |
| Settings menu | `SettingsTitle`, `SettingsApply`, `SettingsBack`, `SettingsHint` IDs, `Key` IDs, `Settings` IDs (footer text, prompts, and answers), `SettingsJoin` IDs, and `S.TEXT` per page/row | `LayoutData/SysInfoWindow.arc` (dimmer and window), `InformationWindow.arc` (text), `SysInfoWindowMini.arc` (highlight), `BackButton.arc` (buttons), `PauseMenu.arc` (**Settings** button) |

### Settings menu string keys

Settings pages and rows are keyed from their uppercase English labels: prefix with `S.`, replace spaces with `_`, and replace numbers with `#`. Translations reference those numeric placeholders in order as `{0}`, `{1}`, and so on:

```text
S.DISPLAY_MODE = Anzeigemodus
S.#_FPS = {0} FPS
S.#X_#X# = {0}× · {1}×{2}
```

If a composite label has no dedicated entry, Nebula translates its components recursively and reassembles them:

* Text before and inside a trailing `(...)`.
* Individual sentences.
* Text before and after `: `.
* Individual list items (for example, `8X (OFF WITH MSAA)` splits into `S.#X` and `S.OFF_WITH_MSAA`).

Nebula joins translated segments using `SettingsJoinAside`, `SettingsJoinSentence`, `SettingsJoinLabel`, and `SettingsJoinList` (for example, `{0} ({1})`, or `{0}。{1}` in Japanese). Proper names—such as monitors, GPUs, controllers, or mods—display verbatim unless an exact entry exists (such as `S.Keyboard_and_mouse`).

## Languages

Nebula keys built-in translations by game language folder. Nebula v2 supports verified Wii disc languages across US, PAL, JP, and KR releases (Korean `RMGK01` is currently experimental). The first twelve folders correspond to Wii/original releases; `UsPortuguese` and `TwTradChinese` originate from the Nintendo Switch release and have no Wii disc folder.

| Folder | Language |
| --- | --- |
| `UsEnglish` | English (United States) |
| `EuEnglish` | English (United Kingdom) |
| `UsFrench` | French (Canada) |
| `EuFrench` | French (Europe) |
| `UsSpanish` | Spanish (Latin America) |
| `EuSpanish` | Spanish (Europe) |
| `EuGerman` | German |
| `EuItalian` | Italian |
| `EuDutch` | Dutch |
| `JpJapanese` | Japanese |
| `KrKorean` | Korean |
| `CnSimpChinese` | Chinese (Simplified) |
| `UsPortuguese` | Portuguese (Brazil) |
| `TwTradChinese` | Chinese (Traditional) |

Missing entries fall back to the same language in the alternate region (for example, between `UsFrench` and `EuFrench`), then to `UsEnglish`.

## Overriding Nebula text

1. Create a UTF-8 file named `NebulaText.txt` inside the active language's `MessageData` directory beside `Message.arc` (for example, `/UsEnglish/MessageData/NebulaText.txt`).
1. Add one `ID = TEXT` override per line:

   ```text
   # Lines that start with # are comments.
   AchievementGet = Achievement unlocked!
   Quit = Leave the game
   SkipCutsceneQuestion = Skip this scene?
   Achievement.first_star = Your First Power Star
   ```

1. Launch Nebula. Nebula loads `NebulaText.txt` once when it first renders UI text and logs `game: NebulaText: ...` with the active folder and entry count.

Any ID omitted from `NebulaText.txt` retains Nebula's built-in text.

### Formatting and line-wrapping rules

* Use `\n` for explicit line breaks and `\\` for a literal backslash.
* Confirmation prompts and pop-ups preserve your explicit line breaks, so wrap long lines manually.
* Achievement board descriptions and Achievement Luma dialogue auto-wrap to fit their layout box using the box's active font for balanced line widths. Nebula avoids breaking before French spacing preceding `!`, `?`, `:`, `;`, or `»`, or after `«`. Japanese and Chinese wrap between characters without stranding closing punctuation or small kana at line starts.

### Dynamic tokens

| Token | Expansion |
| --- | --- |
| `{galaxy:INTERNAL-NAME}` | Localized galaxy name from the game's message table (for example, `{galaxy:HeavensDoorGalaxy}` expands to Gateway Galaxy). Use the folder names from `StageData`. |
| `{message:ID}` | Plain text of any built-in game message with formatting tags stripped (for example, `{message:Layout_MapGrandGalaxyOne}` through `{message:Layout_MapGrandGalaxySix}` for the six domes, or `{message:CometName_Red}` for Speedy Comet). |
| `{player}` | Active character name (`Mario`, or `Luigi` on a Luigi save file). |

### Switching the base built-in language

Include `language = FOLDER` (using any folder from [Languages](#languages)) to inherit Nebula's built-in translation for all unspecified IDs. For example, a German translation mod replacing files under `UsEnglish` needs only:

```text
language = EuGerman
```

## Packaging text overrides in a mod

Place `NebulaText.txt` under your mod's `files/` directory matching the target language path:

```text
My Translation/
  files/
    UsEnglish/
      MessageData/
        NebulaText.txt
```

Import the folder (or a ZIP archive of it) via **MODS** in the settings menu.

If a mod provides text for languages other than the active disc language, players can select it with the mod's **Text** option on the **MODS** page. Nebula switches both game text and the mod's matching `NebulaText.txt` accordingly.

### Shipping `NebulaText.txt` in a Riivolution patch

Set `create="true"` because the retail disc contains no `NebulaText.txt`:

```xml
<wiidisc version="1">
  <id game="RMG" />
  <options>
    <section name="Translation">
      <option name="Nebula text">
        <choice name="On"><patch id="nebulatext" /></choice>
      </option>
    </section>
  </options>
  <patch id="nebulatext">
    <file disc="/UsEnglish/MessageData/NebulaText.txt"
          external="/MyTranslation/NebulaText.txt" create="true" />
  </patch>
</wiidisc>
```

## Translating into an unsupported language

Translation mods for languages absent from the retail disc replace an existing language folder—typically `UsEnglish/MessageData/Message.arc`—and optionally replace `LayoutData/Font.arc` to add missing glyphs:

1. Translate game strings inside `Message.arc` (and update `Font.arc` if additional characters are required).
1. Place a complete `NebulaText.txt` beside `Message.arc` covering every ID from the first column of `localization/NebulaText.tsv` so no UI elements fall back to English.

## Customizing Nebula's graphics

Because Nebula renders its UI using native layouts and textures, texture packs and layout replacements apply automatically:

1. In the settings menu, open **GRAPHICS** and enable **DUMP TEXTURES** (**ON**).
1. Navigate to the screen containing the element you want to reskin (such as file select for **Quit**, or gameplay for achievement pop-ups). Nebula dumps every displayed texture using its texture-pack filename.
1. On the **GRAPHICS** page, select **OPEN** on the **TEXTURE DUMPS FOLDER** row. The pop-up window uses the information window frame texture, and icons come from the picture-font sheets.
1. Edit the exported PNG while preserving its filename, and place it in your mod's `textures/` directory.

You can also replace entire layout archives (such as `files/LayoutData/InformationWindow.arc`). Keep the required pane names intact (`InfoWindowCenter`, `InfoWinC`, `ConfirmC`, and `ConfirmU`) so Nebula's achievement pop-up can bind to them.

### Achievement icons

Every achievement displays either a game texture or a character from the picture font. Replacing the underlying texture or font sheet updates the achievement icon automatically; if a texture is missing, Nebula falls back to the Power Star icon.

| Icon | Asset source | Achievements |
| --- | --- | --- |
| Terrace, Fountain, Kitchen, Bedroom, Engine Room, and Garden domes | `LayoutData/MapDomeIcon.arc` (`mymapdome1.tpl`–`mymapdome6.tpl`) | Welcome Aboard, Mega Takedown, Reactor Overload, Sink the Fleet, Anti-Matter? I Barely Know Her!, and Too Hot to Handle |
| Luigi's face | `LayoutData/MiiIcon.arc` (`mymiiluigi.tpl`) | Found You, Luigi! (Another... Me?), Super Luigi Galaxy, and Green Means Go |
| Mario's face | `LayoutData/MiiIcon.arc` (`mymiimario.tpl`) | Light-Years Ahead |
| Peach's face | `LayoutData/MiiIcon.arc` (`mymiipeach.tpl`) | The Universe Reborn |
| Storybook front cover | `ObjectData/PictureBookTexture.arc` (right half of `PictureBookCoverFront.bti`) | The Mother of Stars |
| Power Star | Picture font `7` | A Star Is Born and Halfway There |
| Crown | Picture font `P` | Super Mario Galaxy, and the multi-unlock pop-up |
| Rainbow star | Picture font `W` | Grand Finale |
| Shooting star | Picture font `e` | Comet Chaser, One-Hit Wonder, Beat the Clock, and Wish Upon A Star |
| Purple coin | Picture font `N` | Purple Reign |
| Question mark | Picture font `Z` | Hidden Treasures |
| Green Star | Picture font `O` | Going Green |
| Silver Star | Picture font `J` | Trial Run |
| Hungry Luma | Picture font `c` | All You Can Eat and Snack Time |
| Star Bit | Picture font `;` | Star Bit Tycoon and Pocketful of Star Bits |
| 1-Up Mushroom | Picture font `a` | 1UP Hoarder |
| Mario's head | Picture font `B` | Life of the Party |
| Coin | Picture font `A` | Coin-noisseur |
| Grand Star | Picture font `K` | One-Life Wonder |
| Life Mushroom | Picture font `b` | Cosmic Immortal |
| Red Star | Picture font `S` | All Aboard Air Mario! |

## Contributing a built-in translation to Nebula

1. Edit `localization/NebulaText.tsv` (UTF-8, tab-separated: an ID column followed by one column per language folder). Empty cells inherit fallback behavior described in [Languages](#languages).
1. Match each official release's terminology for Power Stars, Lumas, comets, and Rosalina, and preserve `{galaxy:...}` tokens for galaxy names.
1. Regenerate the compiled C++ string table:

   ```shell
   python tools/nebula_text.py
   ```

1. Verify the generated table is in sync by running `python tools/nebula_text.py --check` (exits non-zero if out of date).

The `galaxy_native_settings_overlay_tests` test suite iterates every row and value across all settings pages and fails if any string is missing from the table.
