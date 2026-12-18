---
title: Adding a new character to talk to
shortTitle: A new character to talk to
intro: Create a custom NPC with a glTF model, materials, animation, and multilingual dialogue, and place it in Good Egg Galaxy.
contentType: tutorials
example: a-new-npc
---

## Introduction

In this tutorial, you will add a new non-player character named the Keeper just ahead of the starting point in Good Egg Galaxy. When Mario walks up to the Keeper, the game displays the standard <kbd>A</kbd> talk prompt. Pressing <kbd>A</kbd> opens a dialogue where the Keeper greets Mario by name, asks a yes-or-no question, and gives a different reply depending on the choice.

You will learn how to:

* Import a custom glTF (`.glb`) character model with its materials, texture, and idle animation.
* Add localized dialogue lines covering all 14 languages supported by the game.
* Place a custom actor in an existing stage using a non-destructive table patch.
* Register an actor type with `kit.actor` and run a multi-frame conversation with `kit.talk`.

The finished mod download includes a placeholder `Keeper.glb` model with a cloth texture and a `Wait` animation. You can swap in any `.glb` file of the same name.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A character model in glTF binary format (`.glb`), or the placeholder `Keeper.glb` from the finished mod download.

## Target folder layout

By the end of this tutorial, your mod folder will contain these files:

```text
a-new-npc/
  luma.json
  source/main.lum
  layers/base/assets/Keeper.glb                     model: meshes, materials, textures, and Wait animation
  layers/base/merge/MessageData/messages.json       dialogue lines in all 14 game languages
  layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json
  tests/talk/test.json
```

## Step 1: Create the mod and add LumaKit

1. Scaffold the mod folder and add LumaKit to its dependencies:

   ```sh
   lumalink new a-new-npc --id luma-keeper --name "The Keeper" --summary "A new character to talk to, with its own model, materials and lines." --author YOUR-NAME
   lumalink add need lumakit a-new-npc
   ```

   Replace `YOUR-NAME` with your name or handle.

1. Optionally, localize the mod's name and summary for the **Mods** page across all 14 game languages. Your finished `luma.json` looks like this:

   ```json luma.json
   {
     "format": "1.0",
     "id": "luma-keeper",
     "version": "1.0.0",
     "name": "The Keeper",
     "summary": "A new character to talk to, with its own model, materials and lines.",
     "text": {
       "UsEnglish": {"name": "The Keeper", "summary": "A new character to talk to, with its own model, materials and lines."},
       "EuEnglish": {"name": "The Keeper", "summary": "A new character to talk to, with its own model, materials and lines."},
       "UsFrench": {"name": "Le Gardien", "summary": "Un nouveau personnage à qui parler, avec son modèle, ses matériaux et ses répliques."},
       "EuFrench": {"name": "Le Gardien", "summary": "Un nouveau personnage à qui parler, avec son modèle, ses matériaux et ses répliques."},
       "UsSpanish": {"name": "El Guardián", "summary": "Un personaje nuevo con quien hablar, con su propio modelo, materiales y frases."},
       "EuSpanish": {"name": "El Guardián", "summary": "Un personaje nuevo con quien hablar, con su propio modelo, materiales y frases."},
       "EuGerman": {"name": "Der Hüter", "summary": "Eine neue Figur zum Reden, mit eigenem Modell, eigenen Materialien und Sätzen."},
       "EuItalian": {"name": "Il Custode", "summary": "Un nuovo personaggio con cui parlare, con modello, materiali e battute propri."},
       "EuDutch": {"name": "De Hoeder", "summary": "Een nieuw personage om mee te praten, met een eigen model, materialen en zinnen."},
       "UsPortuguese": {"name": "O Guardião", "summary": "Um novo personagem para conversar, com modelo, materiais e falas próprios."},
       "JpJapanese": {"name": "キーパー", "summary": "話しかけられる新しいキャラクター。モデル、マテリアル、セリフはすべて独自です。"},
       "KrKorean": {"name": "키퍼", "summary": "말을 걸 수 있는 새 캐릭터. 모델, 재질, 대사가 모두 새것입니다."},
       "CnSimpChinese": {"name": "守护者", "summary": "可以交谈的新角色，拥有自己的模型、材质和台词。"},
       "TwTradChinese": {"name": "守護者", "summary": "可以交談的新角色，擁有自己的模型、材質和台詞。"}
     },
     "authors": ["you"],
     "game": { "id": "RMG" },
     "needs": [{ "id": "lumakit", "version": ">=1.0.0" }],
     "layers": [{ "name": "base" }],
     "code": { "platforms": ["windows-x64", "linux-x64", "linux-arm64", "macos-arm64", "macos-x64", "android-arm64", "android-x64"]}
   }
   ```

## Step 2: Add the character model

Copy `Keeper.glb` to `a-new-npc/layers/base/assets/Keeper.glb`.

When LumaLink checks or packs the mod, it converts the `.glb` file's meshes, materials, textures, and animations into the formats Nebula expects. In LumaScript, you reference this asset as `model "Keeper"` and start its idle clip by name (`"Wait"`).

For details on model scale, materials, and bone naming, see [Adding models](../how-tos/adding-models.md).

## Step 3: Add localized dialogue lines

Create `a-new-npc/layers/base/merge/MessageData/messages.json`:

```json
{
  "lines": {
    "Keeper_Hello": { "default": "Welcome, [player]. Shall I keep your star bits safe?", "fr": "Bienvenue, [player]. Je garde tes fragments d'étoile ?", "es": "Bienvenido, [player]. ¿Te guardo los trozos de estrella?", "de": "Willkommen, [player]. Soll ich deine Sternenteile verwahren?", "it": "Benvenuto, [player]. Custodisco i tuoi astrini?", "nl": "Welkom, [player]. Zal ik je sterrenstukjes bewaren?", "pt": "Bem-vindo, [player]. Guardo os teus pedaços de estrela?", "ja": "ようこそ、[player]。スターピースを預かろうか？", "ko": "어서 와, [player]. 스타칩을 맡아 줄까?", "zh-Hans": "欢迎，[player]。要我替你保管星星碎片吗？", "zh-Hant": "歡迎，[player]。要我替你保管星星碎片嗎？" },
    "Keeper_Yes": { "default": "Yes", "fr": "Oui", "es": "Sí", "de": "Ja", "it": "Sì", "nl": "Ja", "pt": "Sim", "ja": "はい", "ko": "예", "zh-Hans": "好", "zh-Hant": "好" },
    "Keeper_No": { "default": "No", "fr": "Non", "es": "No", "de": "Nein", "it": "No", "nl": "Nee", "pt": "Não", "ja": "いいえ", "ko": "아니요", "zh-Hans": "不用", "zh-Hant": "不用" },
    "Keeper_Thanks": { "default": "They are safe with me.", "fr": "Ils sont en sécurité avec moi.", "es": "Conmigo están a salvo.", "de": "Bei mir sind sie sicher.", "it": "Con me sono al sicuro.", "nl": "Bij mij zijn ze veilig.", "pt": "Comigo estão seguros.", "ja": "確かに預かったよ。", "ko": "내가 잘 맡아 둘게.", "zh-Hans": "放在我这里很安全。", "zh-Hant": "放在我這裡很安全。" },
    "Keeper_Bye": { "default": "Come back any time.", "fr": "Reviens quand tu veux.", "es": "Vuelve cuando quieras.", "de": "Komm jederzeit wieder.", "it": "Torna quando vuoi.", "nl": "Kom gerust terug.", "pt": "Volta quando quiseres.", "ja": "いつでもおいで。", "ko": "언제든 다시 와.", "zh-Hans": "随时再来。", "zh-Hant": "隨時再來。" }
  }
}
```

* `"default"` provides the English string (used for both US and EU English).
* The remaining language keys (`fr`, `es`, `de`, `it`, `nl`, `pt`, `ja`, `ko`, `zh-Hans`, `zh-Hant`) cover the rest of the game's 14 locales.
* The `[player]` tag resolves dynamically to Mario or Luigi at runtime. For more formatting tags, see [Message tags](../reference/lumascript/message-tags.md).

## Step 4: Place the Keeper in Good Egg Galaxy

Create `a-new-npc/layers/base/patches/StageData/EggStarGalaxy.arc/jmp/placement/common/objinfo.json`:

```json
{
  "patch": 1,
  "key": ["l_id"],
  "add": [
    {
      "name": "luma-keeper/LumaKeeper",
      "l_id": 9412,
      "pos_x": -3439.8, "pos_y": -13081.3, "pos_z": -15575.5,
      "dir_x": 0.0, "dir_y": 0.0, "dir_z": 0.0,
      "scale_x": 1.0, "scale_y": 1.0, "scale_z": 1.0,
      "Obj_arg0": -1, "Obj_arg1": -1, "Obj_arg2": -1, "Obj_arg3": -1,
      "Obj_arg4": -1, "Obj_arg5": -1, "Obj_arg6": -1, "Obj_arg7": -1
    }
  ]
}
```

This table patch appends one row to Good Egg Galaxy's common object list a few steps ahead of Mario's spawn point. Custom actor types are always addressed as `MOD-ID/ACTOR-NAME`—here, `luma-keeper/LumaKeeper`.

For more information on stage coordinates and table patches, see [Placing objects in stages](../how-tos/placing-objects-in-stages.md).

## Step 5: Register the Keeper actor

First, register the custom actor kind so Good Egg Galaxy can spawn the Keeper with its model, animation, and collision sensor. Create `a-new-npc/source/main.lum`:

```lumascript
use kit.actor

on start {
    actor.define(actor.Kind {
        name: "LumaKeeper"                     // placed in a stage as "luma-keeper/LumaKeeper"
        look: model "Keeper"                   // its materials and textures are cooked from the glTF
        idle_action: "Wait"                    // the model's idle animation clip, looped
        sensors: [actor.Sensor.Body(70.0)]
    })
}
```

By default, an actor defined with `actor.define` has `on_ground: true` and `shadow: true`, so it automatically settles onto the planet surface beneath it, aligns upright with local gravity, and casts a shadow.

## Step 6: Add the interactive conversation

Next, wire up `kit.talk` so approaching the Keeper shows the <kbd>A</kbd> button prompt and pressing <kbd>A</kbd> runs a branching conversation.

Update `a-new-npc/source/main.lum` to the complete script:

```lumascript
use kit.actor
use kit.talk

fn chat(keeper: LiveActor) {
    start chat_task(ref(keeper))
}

task chat_task(k: ref<LiveActor>) {
    let answer = wait talk.ask(k, text "Keeper_Hello", [text "Keeper_Yes", text "Keeper_No"])
    log fact "answer" answer
    match answer {
        0 => wait talk.say(k, text "Keeper_Thanks")
        else => wait talk.say(k, text "Keeper_Bye")
    }
    log fact "talked" true
}

on start {
    actor.define(actor.Kind {
        name: "LumaKeeper"                     // placed in a stage as "luma-keeper/LumaKeeper"
        look: model "Keeper"                   // its materials and textures are cooked from the glTF
        idle_action: "Wait"                    // the model's idle animation clip, looped
        sensors: [actor.Sensor.Body(70.0)]
        on_talk: chat
    })
}
```

Here is how the dialogue flow works:

* Setting `on_talk: chat` enables the <kbd>A</kbd> talk prompt whenever Mario stands near the Keeper. Pressing <kbd>A</kbd> pauses player movement and invokes `chat`.
* `chat` launches `chat_task` with `start` because conversations span many frames and must `wait` for player input. Passing `ref(keeper)` creates a safe actor reference that remains valid across suspension points.
* `talk.ask` displays `Keeper_Hello` with the choices `Keeper_Yes` (`0`) and `Keeper_No` (`1`) and suspends until the player selects an option.
* The `match` block plays either `Keeper_Thanks` or `Keeper_Bye` via `talk.say`, waiting until the player dismisses the dialog box.
* `log fact` emits structured test assertions that `lumalink test` inspects automatically.

## Step 7: Build, test, and play the mod

Validate, compile, test, and pack your mod:

```sh
lumalink check a-new-npc
lumalink build a-new-npc
lumalink test a-new-npc
lumalink pack a-new-npc
```

* Confirm that `lumalink check` finishes with `Errors: 0`.
* `lumalink test` launches Nebula hidden with your mod and LumaKit, walks Mario up to the Keeper, presses <kbd>A</kbd> through the conversation, checks the logged `answer` and `talked` facts, and prints `pass`.
* To try the mod yourself, drag the generated `.luma` file onto the Nebula window, enable **The Keeper** on the **Mods** page, and enter Good Egg Galaxy. Walk forward until the <kbd>A</kbd> prompt appears and talk to the Keeper.

## Quick check

Why does `chat` call `start chat_task(ref(keeper))` instead of calling `talk.ask` directly inside `chat`?

- **A.** `talk.ask` can only run inside a `task` because it suspends across multiple frames while waiting for the player to pick an answer.
- **B.** `fn` functions cannot read `text` entries from `messages.json`.
- **C.** `on_talk` callbacks cannot take a `LiveActor` parameter.

<details><summary>Check your answer</summary>

**Answer: A.** Regular functions (`fn`) finish within a single frame. Dialogue calls like `talk.ask` and `talk.say` use `wait` to suspend across frames until the player responds, which requires a `task` and a `ref<LiveActor>` handle.

</details>

### Try it yourself

Add a third choice to `Keeper_Hello` in `messages.json` (for example, `Keeper_Later`), pass it in the choices list `[text "Keeper_Yes", text "Keeper_No", text "Keeper_Later"]`, and add a `1 =>` arm in `match answer` to give each option a unique reply.

## Next steps

* [Adding a new power-up](a-new-power-up.md)
* [LumaKit: actor](../reference/lumakit/actor.md)
* [LumaKit: talk](../reference/lumakit/talk.md)
