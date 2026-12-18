---
title: Adding an online leaderboard
shortTitle: Online leaderboard
intro: Submit each star's clear time to an HTTP leaderboard server under a saved player name, and display the top ten times from the pause menu.
contentType: tutorials
example: online-leaderboard
---

## Introduction

In this tutorial, you will build a mod that times every star attempt, prompts the player once for a leaderboard name, submits each clear time to a configurable HTTP server, and adds a **Leaderboard** entry to the pause menu displaying the top ten fastest times and the player's rank.

The server URL is configured via a mod option, so it works with any server matching the contract in [Setting up a leaderboard server](#setting-up-a-leaderboard-server)—whether hosted on the internet, on your LAN, or on localhost.

You will learn how to:

* Import optional network services (`use optional svc.net.internet`, `use optional svc.net.local`) so your mod degrades gracefully if a player declines a permission.
* Route requests strictly between `net.local` and `net.internet` based on the server URL's host.
* Prompt once for a player name with `svc.input` and persist it across save files using `svc.save.global`.
* Render an asynchronous loading list with `kit.screen` and surface clear, localized error messages.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* Completion of [Connecting to LiveSplit](livesplit-link.md) is recommended.

## Target folder layout

When finished, your mod folder will contain these files:

```text
online-leaderboard/
  luma.json
  source/main.lum
  layers/base/merge/MessageData/messages.json   all UI and error strings in 14 game languages
  tests/board/test.json                         enters a name, submits two times, views top ten
  tests/board/server/                           companion mock leaderboard server mod
  tests/no-name/test.json                       cancels the name prompt with Esc
  tests/local-declined/test.json                verifies behavior when net.local is declined
  tests/internet-declined/test.json             verifies behavior when net.internet is declined
  tests/unresolvable/test.json                  verifies handling of an unresolvable host
  tests/server-down/test.json                   verifies handling when no server is listening
```

## Step 1: Create the mod, permissions, and server option

Scaffold the project, add LumaKit, declare both network permissions, and add the `server` URL option:

```sh
lumalink new online-leaderboard --id online-leaderboard --name "Online Leaderboard" --summary "Sends each star's time to a leaderboard server under the name you type, and shows the server's top ten from the pause menu." --author YOUR-NAME
lumalink add need lumakit online-leaderboard --version ">=1.0.0"
lumalink add permission net.internet online-leaderboard --host "*" --why "Sends your star times to the leaderboard server you choose and reads its top ten."
lumalink add permission net.local online-leaderboard --why "Reaches a leaderboard server on this computer or your local network."
lumalink add option server online-leaderboard --kind text --default "https://example.invalid/board" --max-length 256 --name "Leaderboard server"
```

Replace `YOUR-NAME` with your name or handle.

* Requesting both `net.internet` (`--host "*"`) and `net.local` lets players point the mod at either a public server or a local test server. Because `source/main.lum` imports both with `use optional`, declining either permission keeps the mod running and shows a clear explanation when that scope is needed.
* The default URL uses `.invalid` (an RFC 2606 reserved domain that never resolves), guaranteeing no accidental traffic until the player configures a real server.

> [!TIP]
> To localize the mod's name and summary for another language, run `lumalink add text LANGUAGE online-leaderboard --name NAME --summary SUMMARY`, then add `"options": { "server": { "name": "..." } }` to the same language entry in `luma.json`.

## Step 2: Add localized UI text

Create `online-leaderboard/layers/base/merge/MessageData/messages.json` (or copy the complete 14-language file from the finished mod):

```json
{
  "lines": {
    "Board.Menu": { "default": "Leaderboard", "fr": "Classement", "ja": "ランキング", "...": "..." },
    "Board.TitlePlace": { "default": "Top ten for this star. Your place: {place}", "...": "..." },
    "Board.AskName": { "default": "Type your name for the leaderboard: {name}", "...": "..." },
    "Board.LocalNotAllowed": { "default": "This mod is not allowed to reach this computer or your local network. Allow it on the mod's page in Mods.", "...": "..." }
  }
}
```

Named placeholders like `{place}` and `{name}` accept runtime values from LumaScript, such as `text "Board.TitlePlace"(place: 3)`.

## Step 3: Implement the leaderboard client in `source/main.lum`

Create `online-leaderboard/source/main.lum` with this code:

```lumascript
use optional svc.net.internet as internet
use optional svc.net.local as local
use svc.input
use svc.save.global as global
use svc.time
use kit.screen
use kit.menu
use kit.hud

// The leaderboard's address: http:// or https://, a host, an optional port and a path ("https://example.org/board").
option server: text

struct Entry { name: text, frames: u32 }
struct Top { top: list<Entry>, place: u32 = 0 }
struct Score { star: text, name: text, frames: u32 }

// The name the player typed once, kept across game files ("" until then).
var player: text = ""
// The world step the attempt's play began at; armed from a stage's start until its play begins.
var started: u64 = 0
var armed: bool = false
var playing: bool = false
var board = screen.ListScreen { id: 0 }

on start {
    if let saved = global.get("name") {
        player = saved.text() ?? ""
    }
    menu.add_pause_entry(text "Board.Menu", show_board)
}

fn step() -> u64 {
    return time.now().step
}

// The star being played: the stage's name and the star's number in it.
fn star() -> text {
    return "{MR::getCurrentStageName() ?? ""}/{MR::getCurrentScenarioNo()}"
}

// A star's time counts the world's steps from the stage's play to the star. A stage starts, or starts again after a
// miss: the attempt begins when its play does (after the opening camera and the star's start), so a skipped opening
// changes nothing. The pause menu holds the world, so its time is not counted.
hook after GameScene::startStagePlayFirst() {
    arm()
}

hook after GameScene::startStagePlayRetry() {
    arm()
}

// A galaxy with a player in it: not the file select, not the observatory.
fn arm() {
    playing = false
    armed = not MR::isStageFileSelect() and not MR::isStageAstroLocation() and MarioAccess::getPlayerActor() != none
}

hook before GameScene::exeSceneAction() {
    if armed {
        armed = false
        started = step()
        playing = true
    }
}

hook before GameScene::requestStartGameOverDemo() {
    playing = false
}

hook before GameSceneFunction::requestPowerStarGetDemo() {
    if not playing {
        log "a star got outside a timed attempt: no time to send"
        return
    }
    playing = false
    start submit(star(), (step() - started) as u32)
}

// ---- The player's name: typed once, on the platform's keyboard, over the game.

var typing: bool = false
var typed: text? = none

task ask_name() {
    typing = true
    typed = none
    let prompt = hud.text(hud.Corner.Top, text "Board.AskName"(name: ""))
    let request = input.text_request(input.TextRequest { kind: input.TEXT_NAME, max_length: 16, initial: "" },
        fn(e: input.TextEvent) {
            if e.status == none {
                typed = e.data
            }
            typing = false
        })
    guard let r = request else {
        hud.remove_text(prompt)
        typing = false
        return
    }
    while typing {
        let (so_far, caret) = input.text_peek(r)
        hud.set_text(prompt, text "Board.AskName"(name: so_far))
        wait 1 frames
    }
    hud.remove_text(prompt)
    if let t = typed {
        if t.len() > 0 {
            player = t
            global.set("name", t.bytes())
        }
    }
}

// ---- Sending a time.

task submit(on_star: text, frames: u32) {
    if player == "" {
        wait ask_name()
    }
    if player == "" {
        say(text "Board.NoName")
        return
    }
    let score = Score { star: on_star, name: player, frames: frames }
    let got = wait send("POST", "{base()}/submit", json.encode(score).bytes())
    if got.status != 200 {
        say(text "Board.NotSent"(why: why(got)))
    }
}

// Why a time was not sent, on a message screen until the player closes it (A or B), and in the mod log. A HUD line
// holds 64 characters; the message's pane holds the whole sentence.
fn say(line: text) {
    log line
    log fact "said" line
    screen.message(line)
}

// ---- The board, from the pause menu.

fn show_board() {
    if screen.alive(board) {
        return
    }
    board = screen.list(screen.List { title: text "Board.Title", rows: [text "Board.Loading"] })
    start fill_board(star())
}

task fill_board(on_star: text) {
    let got = wait send("GET", "{base()}/top?star={escape(on_star)}&name={escape(player)}", b"")
    if got.status != 200 {
        fail(why(got))
        return
    }
    guard let t = got.body.text(), let answer = json.decode<Top>(t) else {
        fail(text "Board.NotBoard"(server: server))
        return
    }
    var rows: list<text> = []
    for e in answer.top {
        if rows.len() < 10 {
            rows.push("{rows.len() + 1}. {e.name}  {time_text(e.frames)}")
        }
    }
    if rows.len() == 0 {
        rows.push(text "Board.Empty")
    }
    var title = text "Board.TitleNoPlace"
    if answer.place > 0 {
        title = text "Board.TitlePlace"(place: answer.place)
    }
    show(title, rows)
}

// The board's screen with its title and rows, unless the player closed it while the server answered.
fn show(title: text, rows: list<text>) {
    var shown = "{title}\n"
    for r in rows {
        shown = "{shown}{r}\n"
    }
    log fact "board" shown
    if screen.alive(board) {
        board = screen.list(screen.List { title: title, rows: rows })
    }
}

// What went wrong, in place of the board, until the player closes it.
fn fail(line: text) {
    log fact "board" line
    if screen.alive(board) {
        screen.message(line)
    }
}

// m:ss.cc from world steps at 60 a second.
fn time_text(frames: u32) -> text {
    let cs = frames * 100 / 60
    return "{cs / 6000}:{pad2(cs / 100 % 60)}.{pad2(cs % 100)}"
}

fn pad2(n: u32) -> text {
    if n < 10 {
        return "0{n}"
    }
    return "{n}"
}

// ---- HTTP: one request at a time, in the order asked. A server on this computer or the local network is reached
// through net.local, any other through net.internet; each needs the player's permission, and neither stands in for
// the other.

struct Reply { status: u32, body: bytes, error: text }

var busy: bool = false
var done: bool = false
var reply = Reply { status: 0, body: b"", error: "" }

// The server option without a final "/".
fn base() -> text {
    if server.ends_with("/") {
        return server.slice(0, server.len() - 1)
    }
    return server
}

task send(method: text, url: text, body: bytes) -> Reply {
    while busy {
        wait 1 frames
    }
    busy = true
    done = false
    reply = Reply { status: 0, body: b"", error: "" }
    let near = local_url(url)
    var asked = false
    if near == none {
        reply.error = "url"
    } else if near! {
        if local != none {
            let request = local.HttpRequest { method: method, url: url, headers: local_headers(body), flags: 0,
                body: body, timeout_ms: 10000 }
            asked = local.http(request, on_local) != none
        } else {
            reply.error = "local"
        }
    } else {
        if internet != none {
            let request = internet.HttpRequest { method: method, url: url, headers: internet_headers(body),
                flags: 0, body: body, timeout_ms: 10000 }
            asked = internet.http(request, on_internet) != none
        } else {
            reply.error = "internet"
        }
    }
    if asked {
        while not done {
            wait 1 frames
        }
    } else if reply.error == "" {
        reply.error = "refused"
    }
    busy = false
    return reply
}

fn local_headers(body: bytes) -> list<local.Header> {
    if body.len() == 0 {
        return []
    }
    return [local.Header { name: "Content-Type", value: "application/json" }]
}

fn internet_headers(body: bytes) -> list<internet.Header> {
    if body.len() == 0 {
        return []
    }
    return [internet.Header { name: "Content-Type", value: "application/json" }]
}

fn add_body(data: bytes) {
    for i in 0..data.len() {
        reply.body.push(data[i])
    }
}

fn on_local(e: local.Event) {
    match e {
        local.Event.Headers(socket, status, data) => { reply.status = status as u32 }
        local.Event.Data(socket, data) => add_body(data)
        local.Event.Done(socket, value) => { done = true }
        local.Event.Error(socket, status, value) => {
            reply.status = 0
            reply.error = "unreachable"
            done = true
        }
        else => return
    }
}

fn on_internet(e: internet.Event) {
    match e {
        internet.Event.Headers(socket, status, data) => { reply.status = status as u32 }
        internet.Event.Data(socket, data) => add_body(data)
        internet.Event.Done(socket, value) => { done = true }
        internet.Event.Error(socket, status, value) => {
            reply.status = 0
            reply.error = "unreachable"
            done = true
        }
        else => return
    }
}

// What went wrong, in the player's words.
fn why(r: Reply) -> text {
    if r.error == "url" {
        return text "Board.BadServer"(server: server)
    }
    if r.error == "local" {
        return text "Board.LocalNotAllowed"
    }
    if r.error == "internet" {
        return text "Board.InternetNotAllowed"
    }
    if r.error == "unreachable" or r.error == "refused" {
        return text "Board.Unreachable"(server: server)
    }
    return text "Board.Answered"(server: server, status: r.status)
}

// ---- Which reach a url needs: true for this computer or the local network (localhost, 127/8, 10/8, 172.16/12,
// 192.168/16, 169.254/16, ::1, fc00::/7, fe80::/10, and those as ::ffff: addresses), false for any other host, none
// when it is no http:// or https:// url.

fn local_url(url: text) -> bool? {
    var rest = ""
    if url.starts_with("http://") {
        rest = url.slice(7, url.len())
    } else if url.starts_with("https://") {
        rest = url.slice(8, url.len())
    } else {
        return none
    }
    var end = rest.len()
    for c in ["/", "?", "#"] {
        if let at = rest.find(c) {
            if at < end {
                end = at
            }
        }
    }
    let authority = rest.slice(0, end)
    if authority.len() == 0 or authority.find("@") != none {
        return none
    }
    if authority.starts_with("[") {
        guard let close = authority.find("]") else {
            return none
        }
        return local_v6(authority.slice(1, close).lower())
    }
    var host = authority
    if let colon = authority.find(":") {
        host = authority.slice(0, colon)
    }
    if host == "localhost" {
        return true
    }
    if let a = v4(host) {
        return local_v4(a)
    }
    return false
}

// The four numbers of a dotted IPv4 address, none for anything else.
fn v4(host: text) -> list<u32>? {
    let parts = host.split(".")
    if parts.len() != 4 {
        return none
    }
    var out: list<u32> = []
    for p in parts {
        if p.len() == 0 or p.len() > 3 {
            return none
        }
        var n: u32 = 0
        let digits = p.bytes()
        for i in 0..digits.len() {
            let b = digits[i]
            if b < 48 or b > 57 {
                return none
            }
            n = n * 10 + (b - 48) as u32
        }
        if n > 255 {
            return none
        }
        out.push(n)
    }
    return out
}

fn local_v4(a: list<u32>) -> bool {
    return a[0] == 127 or a[0] == 10 or (a[0] == 172 and a[1] >= 16 and a[1] <= 31) or (a[0] == 192 and a[1] == 168) or
        (a[0] == 169 and a[1] == 254)
}

fn local_v6(h: text) -> bool {
    if h == "::1" or h == "0:0:0:0:0:0:0:1" {
        return true
    }
    if h.starts_with("::ffff:") {
        if let a = v4(h.slice(7, h.len())) {
            return local_v4(a)
        }
        return false
    }
    guard let colon = h.find(":") else {
        return false
    }
    let first = h.slice(0, colon)
    if first.len() == 0 or first.len() > 4 {
        return false
    }
    var n: u32 = 0
    let digits = first.bytes()
    for i in 0..digits.len() {
        let b = digits[i]
        var d: u32 = 0
        if b >= 48 and b <= 57 {
            d = (b - 48) as u32
        } else if b >= 97 and b <= 102 {
            d = (b - 87) as u32
        } else {
            return false
        }
        n = n * 16 + d
    }
    return (n & 0xFE00) == 0xFC00 or (n & 0xFFC0) == 0xFE80
}

// A URL query's value: letters, digits and - . _ ~ as they are, every other byte %XX (RFC 3986).
fn escape(t: text) -> text {
    let hex = "0123456789ABCDEF".bytes()
    var out: bytes = b""
    let b = t.bytes()
    for i in 0..b.len() {
        let c = b[i]
        if unreserved(c) {
            out.push(c)
        } else {
            out.push(37)
            out.push(hex[(c >> 4) as int])
            out.push(hex[(c & 15) as int])
        }
    }
    return out.text() ?? ""
}

fn unreserved(c: u8) -> bool {
    if (c >= 48 and c <= 57) or (c >= 65 and c <= 90) or (c >= 97 and c <= 122) {
        return true
    }
    return c == 45 or c == 46 or c == 95 or c == 126
}
```

### Timing a star

`startStagePlayFirst` and `startStagePlayRetry` arm a new attempt in any playable galaxy (excluding the file select screen and Comet Observatory). On the first call to `GameScene::exeSceneAction()`, the mod snapshots `time.now().step`, which pauses automatically while the pause menu is open. When Mario triggers `requestPowerStarGetDemo`, `submit` sends `(step() - started) as u32` under `<StageName>/<ScenarioNo>` (for example, `EggStarGalaxy/1`). A game over clears `playing`.

### Asking for a name

When `player` is empty on the first star clear, `ask_name` opens the platform's text input via `input.text_request` and mirrors typed text onto a top-of-screen HUD prompt using `input.text_peek`. Pressing <kbd>Enter</kbd> saves the name globally with `svc.save.global` so it persists across all save slots. Pressing <kbd>Esc</kbd>, pressing Back on Android, or losing window focus cancels the prompt and skips submitting that run.

### Submitting times and showing the leaderboard

* If a submission fails, `say` displays the reason in a modal `screen.message` dialog (dismissed with <kbd>A</kbd> or <kbd>B</kbd>) because a single HUD text line is limited to 64 characters.
* Choosing **Leaderboard** from the pause menu opens `screen.list` immediately with a **Loading...** placeholder row while `fill_board` fetches `/top`. If the player closes the list with <kbd>B</kbd> before the server responds, `screen.alive(board)` returns `false` and the response is discarded cleanly.

### Choosing a network service

`local_url` classifies URL hosts to match Nebula's network boundaries:

* **`net.local`**: `localhost`, `127.0.0.0/8`, `10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`, `169.254.0.0/16`, `[::1]`, `[fc00::]/7`, `[fe80::]/10`, and IPv4-mapped `[::ffff:...]` equivalents.
* **`net.internet`**: All other HTTP/HTTPS hosts.

The two services never substitute for one another. If the player declines `net.local`, `local` evaluates to `none` and `send` returns `error = "local"` without attempting `net.internet`, allowing `why` to explain exactly which permission to enable on the **Mods** page.

## Setting up a leaderboard server

This mod works with any HTTP server implementing two JSON endpoints (`{server}` is the **Leaderboard server** option with any trailing `/` removed):

| Request | Request body | Expected `200 OK` response |
|---|---|---|
| `POST {server}/submit` | `{"star": "EggStarGalaxy/1", "name": "Mario", "frames": 689}` (`Content-Type: application/json`) | Any response body. |
| `GET {server}/top?star=EggStarGalaxy%2F1&name=Mario` | None | `{"top": [{"name": "Rosalina", "frames": 6}, ...], "place": 11}` |

* `frames` is elapsed gameplay time in world steps (60 steps per second).
* `top` returns the star's fastest times in ascending order (the mod displays up to 10 entries).
* `place` is the player's rank based on their best time, or `0` if they have no submitted time yet.

Any non-200 HTTP status or timeout after 10 seconds surfaces an explanatory error dialog to the player.

## Step 4: Build and validate the mod

```sh
lumalink build online-leaderboard
lumalink check online-leaderboard
```

Confirm that `lumalink check` finishes with `Errors: 0`.

## Step 5: Run the automated tests

To run every network and error path offline, the finished mod includes a mock leaderboard server mod in `tests/board/server/` listening on `127.0.0.1` on a free test port (`{"free_port": "board", "text": "http://127.0.0.1:{port}/board"}`). It comes pre-seeded with 10 times for Good Egg Galaxy Star 1 (0.10 s through 1.00 s). Internet error tests use `.invalid` domains so no test ever contacts external hosts.

| Test | Scenario verified |
|---|---|
| `tests/board` | Clears Good Egg Galaxy Star 1 at frame 600, types `Marix`, <kbd>Backspace</kbd>, `o`, <kbd>Enter</kbd> to submit as `Mario`, verifies the pause-menu leaderboard displays **Your place: 11**, and submits a second star without re-prompting. |
| `tests/no-name` | Cancels the name prompt with <kbd>Esc</kbd>, confirms nothing is posted, displays the no-name notice, and prompts again on the next star. |
| `tests/local-declined` | Denies `net.local` while allowing `net.internet`; confirms the local-permission error appears and the mock server receives no request. |
| `tests/internet-declined` | Denies `net.internet` against `https://board.invalid/board`; confirms the internet-permission error appears. |
| `tests/unresolvable` | Allows both permissions against `https://example.invalid/board`; confirms the unreachable-server error appears. |
| `tests/server-down` | Points at `http://127.0.0.1:47614/board` with no listener; confirms the unreachable-server error appears. |

Copy the `tests/` folder from the finished mod into `online-leaderboard/`, then run:

```sh
lumalink test online-leaderboard
```

Confirm that all six tests print `pass`.

## Step 6: Pack and play the mod

1. Package the mod:

   ```sh
   lumalink pack online-leaderboard
   ```

1. Drag the `.luma` file onto the Nebula window and enable **Online Leaderboard** on the **Mods** page.
1. Approve the network permission matching your server (local or internet) and enter your server URL in **Leaderboard server**.
1. Collect a star, enter your leaderboard name, and press <kbd>Enter</kbd>.
1. Pause the game with <kbd>+</kbd> and select **Leaderboard** to view the top ten times and your rank.

## Quick check

Why does `source/main.lum` import `svc.net.local` and `svc.net.internet` with `use optional` instead of plain `use`?

- **A.** `use optional` reduces binary size on Android.
- **B.** If a player declines one network permission (for example, allowing local LAN play while refusing public internet access), the mod still starts and gracefully reports which permission is missing only when a request needs it.
- **C.** LumaScript does not allow importing two network services in the same file without `optional`.

<details><summary>Check your answer</summary>

**Answer: B.** With `use optional`, a declined service evaluates to `none` at runtime instead of blocking the entire mod from loading, letting your mod work on localhost even if the player declines internet access (or vice versa).

</details>

### Try it yourself

Start the mod with `server` left at its default `https://example.invalid/board`, open the pause menu, and select **Leaderboard** to verify that the mod displays a localized unreachable-server message instead of stalling on **Loading...**.

## Next steps

* [About permissions](../concepts/permissions.md)
* [Network service](../reference/services/net.md)
* [Save service](../reference/services/save.md)
