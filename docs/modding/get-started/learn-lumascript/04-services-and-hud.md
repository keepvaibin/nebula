---
title: "Chapter 4: Services and the HUD"
shortTitle: 4. Services and the HUD
intro: Give your mod a control the player can rebind, read it every frame, and build a speedometer panel.
contentType: get-started
---

## What you make

A speedometer in the bottom-right corner: Mario's speed in km/h, a bar that fills as he speeds up, and his best speed. A button of the player's choice shows and hides it.

## How it works

Your code reaches the game in three ways:

```text
 your script
   │
   ├── the game's own functions     Mario::tryJump, MR::addStarPiece ...   (chapter 7)
   │
   ├── services   use svc.NAME      parts of Nebula the game never had:
   │                                your own controls, saves, sound, network ...
   │
   └── LumaKit    use kit.NAME      ready-made parts built on the other two:
                                    HUD text, panels, the player, stages ...
```

A service is part of Nebula, with a name and a version, such as `input`. LumaKit is a library mod: its modules use the game and the services for you. Start with LumaKit when it has what you need, and use a service when you need more.

Your controls are a good example. A `key` option in `luma.json` gives your mod a control of its own. Players see it on the game's **CONTROLS** page and can bind it to any button or key. The `input` service tells your code when it is pressed.

## The script

1. Make the mod, add LumaKit, and add a `key` option. Its default is the left button of the +Control Pad:

   ```shell
   lumalink new speedometer --id speedometer --name "Speedometer" --summary "Shows Mario's speed in a corner of the screen." --author YOUR-NAME
   lumalink add need lumakit speedometer
   lumalink add option toggle_panel speedometer --kind key --default dpad_left --name "Show or hide the speedometer"
   ```

   <!-- sample file: luma.json -->
   ```json luma.json
   {
     "format": "1.1",
     "id": "speedometer",
     "version": "0.1.0",
     "name": "Speedometer",
     "summary": "Shows Mario's speed in a corner of the screen.",
     "authors": [
       "YOUR-NAME"
     ],
     "game": {
       "id": "RMG",
       "regions": [
         "RMGE01",
         "RMGP01",
         "RMGJ01",
         "RMGK01"
       ]
     },
     "nebula": ">=2.0.0",
     "needs": [
       {
         "id": "lumakit",
         "version": "*"
       }
     ],
     "options": [
       {
         "default": "dpad_left",
         "key": "toggle_panel",
         "kind": "key",
         "name": "Show or hide the speedometer"
       }
     ]
   }
   ```

1. Create `speedometer/source/main.lum`:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use svc.input
   use kit.player
   use kit.ui.panel

   let TOP_SPEED: f32 = 80.0           // km/h at a full bar

   var toggle: input.Action? = none
   var meter: panel.Panel? = none
   var shown = true
   var best: f32 = 0.0

   on start {
       toggle = input.action("toggle_panel")
   }

   on player ready {
       if meter == none {
           meter = panel.open(panel.Corner.BottomRight)
           if let p = meter {
               panel.show(p, shown)
           }
       }
   }

   on frame {
       guard let a = toggle, let p = meter else { return }
       if input.read(a).pressed != 0 {
           shown = not shown
           panel.show(p, shown)
       }
   }

   on play {
       guard let p = meter, let v = player.velocity() else { return }
       // velocity is in units a step: 60 steps a second, 100 units a metre, 3.6 km/h a metre a second
       let kmh = length(v) * 60.0 / 100.0 * 3.6
       if kmh > best {
           best = kmh
       }
       panel.set_rows(p, [
           panel.title("Speed", "{kmh as i64} km/h"),
           panel.bar("", kmh / TOP_SPEED),
           panel.value("Best", "{best as i64} km/h")
       ])
   }
   ```

* `use svc.input` is the input service. `input.action("toggle_panel")` gives your `key` option's action, and `input.read(a)` its state this frame. `pressed` is 1 on the frame the button goes down.
* A `let` outside every block is a value for the whole file. By custom, such a name is in capitals.
* `panel.open` puts an empty panel in a corner. `panel.set_rows` fills it: a title row with a value, a bar from 0 to 1, and a row with a label and a value. The bar stops at full when `kmh` is past `TOP_SPEED`.
* Buttons are read in `on frame`, so a press is never missed at a high frame rate. The panel is filled in `on play`, which doesn't run in the pause menu.

## Try it

1. Run the mod with `lumalink run speedometer`, and enter a galaxy. The panel appears in the bottom-right corner.
1. Run, jump and spin. Watch the bar and the best speed.
1. Press left on the +Control Pad, or the key it is bound to on your keyboard. The panel hides. Press it again to show it.
1. Open the game's **CONTROLS** page. "Show or hide the speedometer" is there with the game's own controls. Bind it to another button and try it.

## Challenge

Colour the bar: gold while Mario goes faster than 50 km/h. `panel.bar` takes a colour as its last argument, and a colour can be written as `#RRGGBB`.

<details><summary>Show a solution</summary>

```lumascript
use kit.ui.panel

fn speed_bar(kmh: f32, top: f32) -> panel.Row {
    if kmh > 50.0 {
        return panel.bar("", kmh / top, "", #ffcc33)
    }
    return panel.bar("", kmh / top)
}
```

In `on play`, put `speed_bar(kmh, TOP_SPEED)` in place of the `panel.bar` row. A bar without a colour uses the panel's own.

</details>

## Watch out

**A comma after the last item of a list.** LumaScript separates items with commas, and the last item has none:

<!-- sample: S0001 -->
```lumascript
let ROWS = [
    1,
    2,
]
```

```text
error S0001: found `]`, expected an expression (source/main.lum:4:1)
```

Remove the last comma.

**`const`.** LumaScript has no `const`. A `let` outside every block is a value that never changes, and that is what you want.

## Next

In [Chapter 5: Tasks and waiting](05-tasks-and-waiting.md), you count down, wait 30 seconds, and count coins, without keeping track of time yourself.
