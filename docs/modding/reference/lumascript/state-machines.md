---
title: State machines
shortTitle: State machines
intro: Declarative state machines modeled on game nerves for custom actors and tasks in LumaScript.
contentType: reference
---

## About state machines

A state machine runs one active state at a time and transitions explicitly between states, mirroring how game actors use nerves.

```lumascript
states Phases for GoldBall {               // one machine per GoldBall object, stored with its fields
    state Fly {
        enter { if holds("stage") { MR::startAction(self, "Fly") } }
        update { if MR::isBindedWall(self) { go Burst } }
    }
    state Burst {
        enter { effect "Burst"; sound "Pop" }
        wait 30 frames                        // a state's body may wait like a task
        kill
    }
    start Fly
}
```

Under the hood, a `states` block compiles to the same state-machine code as a task: `go` transitions to the start of the target state, and `enter`, `update`, and `exit` blocks run at the corresponding lifecycle points. On a derived class, the state machine advances automatically inside `control` by default. LumaKit's `actor` module uses the same mechanism; built-in game nerves are accessed through normal function calls and hooks rather than `states`.

## Further reading

* [LumaScript reference](index.md)
