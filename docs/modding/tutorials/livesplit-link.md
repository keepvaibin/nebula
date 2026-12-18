---
title: Connecting to LiveSplit
shortTitle: LiveSplit link
intro: Drive the LiveSplit speedrun timer directly from Nebula over a local TCP socket or Windows named pipe with automatic load removal and reconnection.
contentType: tutorials
example: livesplit-link
---

## Introduction

In this tutorial, you will build a speedrun autosplitter mod that controls [LiveSplit](https://livesplit.org/) running on the same computer:

* Selecting a save file starts the timer and initializes game time.
* Collecting any Power Star or Grand Star triggers a split.
* Loading screens automatically pause and resume LiveSplit's game time.
* Starting the credits triggers the final split.
* Returning to the title screen resets the timer.

You will learn how to:

* Request the `net.local` permission and open local TCP or Windows named-pipe connections (`svc.net.local`).
* Queue outgoing commands and reconnect automatically if LiveSplit starts after the game or restarts mid-session.
* Detect loading transitions with `time.now().state` and hook key game progression functions.
* Test a local-socket mod without running LiveSplit by pairing it with a mock TCP listener mod.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* [LiveSplit](https://livesplit.org/) installed to try the finished mod live (not required to run automated tests).

## Step 1: Create the mod, permission, and port option

Scaffold the project, add the `net.local` permission, and expose LiveSplit's TCP port as a numeric option:

```sh
lumalink new livesplit-link --id livesplit-link --name "LiveSplit Link" --summary "Starts, splits and resets LiveSplit, and pauses its game time while the game loads." --author YOUR-NAME
lumalink add permission net.local livesplit-link --why "Talks to LiveSplit's server on this computer."
lumalink add option port livesplit-link --kind number --default 16834 --name "LiveSplit server port"
```

Replace `YOUR-NAME` with your name or handle.

* `net.local` grants loopback and LAN socket access; Nebula displays the `--why` message when asking the player to approve it.
* `port` defaults to `16834`, LiveSplit's default TCP server port. You can also restrict its range in `luma.json` with `"min"`, `"max"`, and `"step"`.

> [!TIP]
> To enable LiveSplit's TCP server, right-click the LiveSplit window and select **Control** > **Start TCP Server**. On Windows, this mod also tries LiveSplit's built-in named pipe (`LiveSplit`), which works without starting the TCP server manually.

## Step 2: Implement the LiveSplit client in `source/main.lum`

`livesplit-link/source/main.lum` handles four responsibilities:

1. **Alternating TCP / named-pipe connection (`connect`, `heard`, `lost`, `retry`)**: Tries TCP on `127.0.0.1:<port>` first, falls back to the `LiveSplit` IPC pipe on error, and retries every 5 seconds (`5_000_000_000` ns) using `time.monotonic_ns()`.
2. **Buffered command sender (`say`)**: Sends `<command>\r\n` immediately when connected, or queues up to 32 commands in `waiting` and flushes them as soon as a connection succeeds.
3. **Automatic load removal (`on frame`)**: Compares `time.now().state == time.State.Loading` frame to frame and sends `pausegametime` or `unpausegametime` on transitions.
4. **Autosplitter hooks**: Starts/resets the run on file load, splits on Power Stars, Grand Stars, and credits, and resets on return to the title screen.

Create `livesplit-link/source/main.lum` with this code:

```lumascript
use svc.net.local as local
use svc.time

option port: int

var link: local.Request? = none
var connected = false
var waiting: list<text> = []
var running = false
var loading = false
var by_pipe = false

// LiveSplit's server: TCP on the option's port, or on Windows its named pipe "LiveSplit". Each failed try goes on to
// the other one.
fn connect() {
    connected = false
    if by_pipe {
        link = local.ipc_connect("LiveSplit", heard)
    } else {
        link = local.tcp_connect("127.0.0.1", port as u16, heard)
    }
    if link == none {
        lost()
    }
}

fn heard(e: local.Event) {
    match e {
        local.Event.Connected(socket, data) => {
            connected = true
            if by_pipe {
                log "connected to LiveSplit's pipe"
            } else {
                log "connected to LiveSplit on port {port}"
            }
            let lines = waiting
            waiting = []
            for line in lines {
                say(line)
            }
        }
        local.Event.Error(socket, status, value) => lost()
        local.Event.Closed(socket, status, value, data) => lost()
        else => return
    }
}

fn lost() {
    link = none
    connected = false
    by_pipe = not by_pipe
    if by_pipe {
        connect()
        return
    }
    log "no LiveSplit server on port {port} or pipe; trying again in 5 seconds"
    start retry()
}

task retry() {
    let again = time.monotonic_ns() + 5_000_000_000
    wait until time.monotonic_ns() >= again
    if link == none {
        connect()
    }
}

// One command of LiveSplit's server, kept until the link is up.
fn say(command: text) {
    if connected {
        if let l = link {
            local.send(l, "{command}\r\n".bytes())
            return
        }
    }
    if waiting.len() < 32 {
        waiting.push(command)
    }
}

fn begin() {
    if running {
        say("reset")
    }
    say("starttimer")
    say("initgametime")
    if loading {
        say("pausegametime")
    }
    running = true
}

on start {
    connect()
}

on option port {
    if let l = link {
        local.close(l)
    }
    link = none
    by_pipe = false
    connect()
}

// Game time stops while the game loads a scene.
on frame {
    let now_loading = time.now().state == time.State.Loading
    if now_loading != loading {
        loading = now_loading
        if running {
            if loading {
                say("pausegametime")
            } else {
                say("unpausegametime")
            }
        }
    }
}

// A file chosen on the file select starts the run.
hook after GameSequenceFunction::startGameDataLoadSequence(file, first) {
    begin()
}

hook before GameSceneFunction::requestPowerStarGetDemo() {
    if running {
        say("split")
    }
}

hook before GameSceneFunction::requestGrandStarGetDemo() {
    if running {
        say("split")
    }
}

// The last split: the credits start.
hook before GameSceneFunction::requestStaffRoll() {
    if running {
        say("split")
        running = false
    }
}

// Back to the title screen: the run is over.
hook before MR::requestChangeSceneTitle() {
    if running {
        say("reset")
        running = false
    }
}
```

Here is how the game hooks map to LiveSplit server commands:

| Game hook / event | LiveSplit command sent |
|---|---|
| `GameSequenceFunction::startGameDataLoadSequence` | `reset` (if already running), `starttimer`, `initgametime`, plus `pausegametime` if currently loading |
| `time.State.Loading` begins / ends | `pausegametime` / `unpausegametime` |
| `GameSceneFunction::requestPowerStarGetDemo` | `split` |
| `GameSceneFunction::requestGrandStarGetDemo` | `split` |
| `GameSceneFunction::requestStaffRoll` | `split` (and marks run ended) |
| `MR::requestChangeSceneTitle` | `reset` (and marks run ended) |

Changing **LiveSplit server port** on the **Mods** page triggers `on option port`, which closes the active connection and reconnects immediately on the new port.

## Step 3: Build and validate the mod

```sh
lumalink build livesplit-link
lumalink check livesplit-link
```

Confirm that `lumalink check` finishes with `Errors: 0` and lists `net.local` under the mod's requested permissions.

## Step 4: Run the automated tests

To test the mod without requiring LiveSplit to be installed, the finished mod includes a lightweight mock-server mod in `tests/run/server/` that opens a TCP listener on its `port` option and logs every received byte sequence as the fact `said`:

```lumascript
use svc.net.local as local

option port: int

var listener: local.Request? = none
var said: text = ""

on start {
    listener = local.tcp_listen(port as u16, 0, fn(e: local.Event) {
        match e {
            local.Event.Accepted(socket) => log fact "accepted" true
            local.Event.Data(socket, data) => {
                said = "{said}{data.text() ?? "?"}"
                log fact "said" said
            }
            else => return
        }
    })
    log fact "listening" listener != none
}
```

Each test assigns both mods a unique free port via `{"port": {"free_port": "livesplit"}}`, preventing port collisions when tests run in parallel:

| Test | What it verifies |
|---|---|
| `tests/run` | Creates a save file, enters Good Egg Galaxy, and triggers the Power Star cutscene. Passes when the listener receives `starttimer`, `initgametime`, load pause/unpause pairs, and `split` in order. |
| `tests/reset` | Runs the same sequence and then returns to the title screen. Passes when the final received command is `reset`. |

Copy the `tests/` folder from the finished mod into `livesplit-link/`, then run:

```sh
lumalink test livesplit-link
```

Confirm that both tests print `pass`.

## Step 5: Pack and connect to LiveSplit

1. Package the mod:

   ```sh
   lumalink pack livesplit-link
   ```

1. Drag the `.luma` file onto the Nebula window, enable **LiveSplit Link** on the **Mods** page, and approve the local network permission prompt.
1. Start LiveSplit and enable its TCP server (**Control** > **Start TCP Server**), or leave it open on Windows to connect via its named pipe.
1. Select a save file in Nebula and verify that LiveSplit starts, pauses game time during loading screens, and splits when you collect a star.

## Quick check

What happens if you launch Nebula before opening LiveSplit?

- **A.** The mod crashes on startup and must be re-enabled after LiveSplit opens.
- **B.** `lost()` alternates between TCP and the named pipe, waits 5 seconds via `retry()`, and keeps retrying until LiveSplit responds—then flushes up to 32 queued commands.
- **C.** You must manually edit **LiveSplit server port** on the **Mods** page to trigger a connection.

<details><summary>Check your answer</summary>

**Answer: B.** `lost()` falls back between TCP and the Windows named pipe and schedules a 5-second `retry()` task. Any commands generated before connection are buffered in `waiting` (up to 32 entries) and sent as soon as `local.Event.Connected` fires.

</details>

### Try it yourself

Open the mod log while LiveSplit is closed to watch the 5-second retry messages, then start LiveSplit's TCP server and watch `connected to LiveSplit on port 16834` appear automatically.

## Next steps

* [Adding an online leaderboard](online-leaderboard.md)
* [About permissions](../concepts/permissions.md)
* [Network service](../reference/services/net.md)
