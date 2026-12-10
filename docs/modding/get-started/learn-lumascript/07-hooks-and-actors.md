---
title: "Chapter 7: Hooks and your own objects"
shortTitle: 7. Hooks and objects
intro: Run your code before, after or around the game's own functions, and make a Goomba of your own that moves from state to state.
contentType: get-started
---

## What you make

Two changes to the game. Every star bit Mario collects counts twice. And in every stage, a Sleepy Goomba appears near Mario: a Goomba that walks for five seconds, naps for three, and wakes up again.

## How it works

The game is made of functions, such as `Mario::tryJump` and `MR::addStarPiece`. A hook puts your code where the game calls one of them:

```text
 the game calls MR::addStarPiece(1)
        │
        ├── hook before ...   your code first; it may skip the game's function
        │
        ├── wrap ...          your code around it: change the arguments,
        │     proceed() ────► the game's own MR::addStarPiece runs here
        │
        └── hook after ...    your code last; it can read and change the result
```

A class of your own can start from one of the game's classes, such as `Kuribo` (the Goomba), and change what it does. A state machine gives it a few named states and moves between them, the way the game's own objects work.

```text
 states Nap for SleepyGoomba:   Awake ──5 s──► Asleep ──3 s──► Awake ...
```

## The script

1. Make the mod and add LumaKit:

   ```shell
   lumalink new sleepy-goombas --id sleepy-goombas --name "Sleepy Goombas" --summary "Goombas nap now and then, and star bits count twice." --author YOUR-NAME
   lumalink add need lumakit sleepy-goombas
   ```

1. Create `sleepy-goombas/source/main.lum`:

   <!-- sample file: source/main.lum -->
   ```lumascript source/main.lum
   use kit.actor
   use kit.player

   var doubled: u32 = 0

   // Each star bit Mario collects counts twice.
   wrap MR::addStarPiece(num) {
       num *= 2
       doubled += 1
       proceed()
   }

   hook before Mario::tryJump() {
       log "jump ({doubled} star bits doubled so far)"
   }

   // A Goomba that naps: placed in a stage as SleepyGoomba, or made from code.
   class SleepyGoomba : Kuribo {
       var naps: int = 0

       override fn control() {
           if is_state(Nap.Asleep) {
               return                          // asleep: the Goomba does not move
           }
           base.control()
       }
   }

   states Nap for SleepyGoomba {
       state Awake {
           wait 5 seconds
           go Asleep
       }
       state Asleep {
           enter {
               naps += 1
               log "nap {naps}"
           }
           wait 3 seconds
           go Awake
       }
       start Awake
   }

   // One SleepyGoomba a little way from Mario in each stage you enter.
   on player ready {
       guard let at = player.pos() else { return }
       if actor.spawn_game("SleepyGoomba", at + vec3(300.0, 0.0, 0.0)) == none {
           log "no SleepyGoomba here"
       }
   }
   ```

* `wrap MR::addStarPiece(num)` names the game function's argument `num`. The wrap doubles it, then `proceed()` runs the game's own function with the new value.
* `hook before Mario::tryJump()` runs before each jump. It changes nothing; it only writes to the mod log.
* `class SleepyGoomba : Kuribo` makes a new kind of object that starts as a Goomba. `var naps` is a field each Sleepy Goomba has for itself.
* `override fn control()` replaces the Goomba's `control`, which the game calls on every step to move it. `base.control()` runs the Goomba's own. While the Goomba is asleep, the override returns without it, so the Goomba stands still.
* `states Nap for SleepyGoomba` gives every Sleepy Goomba its own state machine. A state's body can wait, like a task. `enter` runs each time the machine enters the state, and `go` moves to another state.
* `actor.spawn_game` makes an object by its class name, here your own. Stages can also place it by name, like any of the game's objects.

LumaLink checks every game name you use, such as `Kuribo`, `control` and `MR::addStarPiece`, against the game when it builds. A name that doesn't exist, or a function you can't hook, stops the build and says which. For every class and its functions, see [Classes](../../reference/classes.md).

## Try it

1. Run the mod with `lumalink run sleepy-goombas`, and enter Good Egg Galaxy.
1. Find the Sleepy Goomba to the side of Mario. Watch it walk, stop, and walk again. The mod log counts its naps.
1. Collect a star bit. The star bit counter goes up by two.
1. While the game runs, change `wait 3 seconds` in `Asleep` to `wait 10 seconds`, save, and leave and enter the stage. The Goomba sleeps longer.

## Challenge

Make a Goomba that naps only when Mario comes within 1000 units of it. Use `wait until` in `Awake`, and compare `player.pos()` with the Goomba's own position, `self.mPosition`.

<details><summary>Show a solution</summary>

```lumascript
use kit.player

class DozyGoomba : Kuribo {
    override fn control() {
        if is_state(Doze.Asleep) {
            return
        }
        base.control()
    }
}

fn near_mario(at: vec3) -> bool {
    guard let mario = player.pos() else { return false }
    return length(mario - at) < 1000.0
}

states Doze for DozyGoomba {
    state Awake {
        wait until near_mario(self.mPosition)
        go Asleep
    }
    state Asleep {
        wait 3 seconds
        go Awake
    }
    start Awake
}
```

`self` is the Goomba the machine belongs to, and `mPosition` is the position field every game object has.

</details>

## Watch out

**`proceed()` twice.** A wrap runs the game's function at most once on any path:

<!-- sample: S0122 -->
```lumascript
wrap MR::addStarPiece(num) {
    proceed()
    proceed()
}
```

```text
error S0122: `proceed()` may run a second time on one path (the first is on line 2), and the game function would run twice (source/main.lum:3:5)
```

**`proceed()` in a `before` hook.** Only a `wrap` runs the game's function itself. In a `hook before`, the game runs it after your code anyway, unless you `skip` it. The build stops with S0121.

**A Goomba that never moves.** If an override forgets `base.control()`, the game's own movement never runs. That is what you want while it naps, and a surprise the rest of the time.

## Next

In [Chapter 8: Final project](08-final-project.md), you put it all together in a photo mode, with a test that checks it for you.
