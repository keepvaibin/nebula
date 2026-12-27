"""events_list.py <Nebula tree> [<folder>]: docs/modding/reference/events.md (reference_pages.py adds its frontmatter)

The numbers two of the game's events carry, from the game's source: NEBULA_MOD_EVENT_ACTOR_MESSAGE's message (the ACTMES
enum in Game/Util/ActorSensorUtil.hpp) and NEBULA_MOD_EVENT_PLAYER_ACTION's action (MarioStatus in
Game/Player/MarioState.hpp), with the events themselves from nebula_mod_api.h and the functions that raise each, found
in the game's source (native/petari/src: the function around each NEBULA_MOD_EVENT_<name>).
"""
import os
import pathlib
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import reference_pages  # noqa: E402


def enum_values(text, start, prefix):
    """(name, number) of an enum's members from the line holding `start`, counting as C does."""
    body = text[text.rfind("enum", 0, text.index(start) + len(start)):]
    body = body[body.index("{") + 1:body.index("};")]
    out, number, known = [], -1, {}
    for raw in body.split(","):
        item = re.sub(r"//.*|/\*.*?\*/", "", raw, flags=re.S).strip()
        if not item:
            continue
        name, _, value = item.partition("=")
        name, value = name.strip(), value.strip()
        if value:
            number = known[value] if value in known else int(value, 0)
        else:
            number += 1
        known[name] = number
        if name.startswith(prefix):
            out.append((name, number))
    return out


def events(header):
    text = header.read_text(encoding="utf-8")
    body = text[text.index("typedef enum NebulaModEvent {"):text.index("} NebulaModEvent;")]
    rows, comment = [], []
    for line in body.splitlines()[1:]:
        line = line.strip()
        if line.startswith("/*"):
            comment = [line]
        elif comment and not comment[-1].endswith("*/"):
            comment.append(line)
        elif line.startswith("NEBULA_MOD_EVENT_") and not line.startswith("NEBULA_MOD_EVENT_COUNT"):
            words = " ".join(comment).removeprefix("/*").removesuffix("*/").strip()
            rows.append((line.rstrip(",").split("=")[0].strip(), words))
    return rows


# What each event's row says to a reader (the header's comment says it to a programmer): one entry for every event of
# nebula_mod_api.h, and none for another; the tool stops on either.
WORDS = {
    'NEBULA_MOD_EVENT_FRAME': 'Every frame, across all scenes including menus.',
    'NEBULA_MOD_EVENT_STAGE_FRAME': 'Every stage frame before actors update.',
    'NEBULA_MOD_EVENT_STAGE_START': 'A stage started. `name`: stage name; `value`: mission number.',
    'NEBULA_MOD_EVENT_PLAYER_DAMAGE': 'The player lost 1 health point.',
    'NEBULA_MOD_EVENT_PLAYER_MISS': 'The player lost a life. `value`: cause (`0` = fell out of bounds).',
    'NEBULA_MOD_EVENT_POWER_UP': "The player's power-up changed. `value`: new form (`NEBULA_POWER_UP_*`).",
    'NEBULA_MOD_EVENT_COIN': 'Coins were added. `value`: delta count.',
    'NEBULA_MOD_EVENT_STAR_BIT': 'Star Bits were added. `value`: delta count.',
    'NEBULA_MOD_EVENT_STAR_GET': 'A Power Star was collected. `name`: galaxy name; `value`: star number.',
    'NEBULA_MOD_EVENT_CUTSCENE_START': 'A cutscene started. `name`: cutscene name.',
    'NEBULA_MOD_EVENT_CUTSCENE_END': 'A cutscene ended. `name`: cutscene name.',
    'NEBULA_MOD_EVENT_ACTOR_APPEAR': 'An actor appeared. `actor`: object pointer; `name`: actor name. (Costs one call per actor.)',
    'NEBULA_MOD_EVENT_ACTOR_KILL': 'An actor was killed. `actor`: object pointer; `name`: actor name. (Costs one call per actor.)',
    'NEBULA_MOD_EVENT_PLAYER_SPIN': 'The player started a spin.',
    'NEBULA_MOD_EVENT_PLAYER_JUMP': 'The player jumped off the ground.',
    'NEBULA_MOD_EVENT_PLAYER_LAND': 'The player landed on the ground.',
    'NEBULA_MOD_EVENT_PAUSE': 'Pause menu toggled. `value`: `1` (opened) or `0` (closed).',
    'NEBULA_MOD_EVENT_STAGE_END': 'The stage is unloading; actors and layouts are destroyed immediately after. `name`: stage name.',
    'NEBULA_MOD_EVENT_GAME_SAVE': 'Save data was written.',
    'NEBULA_MOD_EVENT_POWER_STAR_APPEAR': 'A Power Star spawned in the stage. `value`: star number.',
    'NEBULA_MOD_EVENT_TALK_LINE': 'A dialogue line opened in a speech balloon. `actor`: speaker; `name`: message ID (as used in `luma.json` `text`, or `null` if unnamed).',
    'NEBULA_MOD_EVENT_TALK_CHOICE': 'The player answered a yes/no prompt. `value`: `1` (yes) or `0` (no); `actor`: speaker; `name`: question message ID.',
    'NEBULA_MOD_EVENT_CUTSCENE_PART': 'A cutscene segment started. `value`: 0-based part index; `name`: part name in the time sheet.',
    'NEBULA_MOD_EVENT_CAMERA_CHANGE': 'The active camera changed. `value`: `0` (area camera or exit from last event camera) or `1` (event camera); `name`: camera ID in the stage table.',
    'NEBULA_MOD_EVENT_SOUND_START': 'A sound effect started. `value`: disc sound ID (`0xSSGGWWWW`), or `-1` for custom mod sounds; `name`: sound name. (Costs one call per sound.)',
    'NEBULA_MOD_EVENT_EFFECT_START': "An actor emitted a particle effect. `actor`: emitter; `name`: effect name in the actor's effect table.",
    'NEBULA_MOD_EVENT_SCREEN': 'A UI layout (HUD counter, menu, or message box) was shown (`value: 1`) or hidden (`value: 0`). `name`: internal layout name.',
    'NEBULA_MOD_EVENT_ACTOR_MESSAGE': 'An actor received a hit-sensor message (attack, stomp, push, grab). `actor`: receiver; `name`: receiver name; `value`: message ID (see [Messages](#messages-nebula_mod_event_actor_message)).',
    'NEBULA_MOD_EVENT_PURPLE_COIN': 'A purple coin was collected. `value`: the purple coins the stage has given now.',
    'NEBULA_MOD_EVENT_STAR_CHIP': 'A yellow or blue star chip was collected. `value`: the chips of its set collected now.',
    'NEBULA_MOD_EVENT_CHECKPOINT': 'The place the player comes back to after a death moved (a checkpoint, the middle of a level). `value`: the start number.',
    'NEBULA_MOD_EVENT_LAUNCH_STAR': 'A launch star or sling star shot the player. `actor`: the star; `name`: its name.',
    'NEBULA_MOD_EVENT_GRAND_STAR': 'A Grand Star was collected and its cutscene began. `actor`: the star.',
    'NEBULA_MOD_EVENT_HUNGRY_LUMA': 'A hungry Luma was given Star Bits. `actor`: the Luma; `value`: the Star Bits it still wants (`0`: full).',
    'NEBULA_MOD_EVENT_FILE_LOAD': 'A save file was chosen and is being loaded. `value`: its number, 1 to 6.',
    'NEBULA_MOD_EVENT_FILE_NEW': 'A new save file is being made. `value`: its number, 1 to 6.',
    'NEBULA_MOD_EVENT_PLAYER_ACTION': 'The player entered a special status (swimming, hanging, sliding, falling). `value`: status ID (see [Player actions](#player-actions-nebula_mod_event_player_action)).',
}


HEAD = re.compile(r"^(?P<indent> {0,4})(?:[\w:<>*&]+\s+)*?(?P<name>[\w:~]+)\s*\([^;{}]*\)\s*(?:const\s*)?\{\s*$")
NAMESPACE = re.compile(r"^namespace (\w+) \{")


def raisers(src):
    """Event name -> the game functions that raise it, sorted: for each NEBULA_MOD_EVENT_<name> in a .cpp (but
    the tables and checks outside any function in NebulaMods.cpp and LumaEvents.cpp), the function whose head is the nearest line above it, qualified by the
    file's namespace when it is written inside one."""
    found = {}
    for path in sorted(src.rglob("*.cpp")):
        tables = path.parent.name == "System" and path.name in ("NebulaMods.cpp", "LumaEvents.cpp")
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        for at, line in enumerate(lines):
            for event in re.findall(r"NEBULA_MOD_EVENT_(\w+)", line):
                if event == "COUNT":
                    continue
                name, space = None, None
                for back in range(at, -1, -1):
                    m = HEAD.match(lines[back])
                    if m and m.group("name") in ("if", "for", "while", "switch", "catch", "return"):
                        m = None  # a statement's block, not a function's
                    if m and name is None:
                        name, indent = m.group("name"), m.group("indent")
                        if indent == "" or "::" in name:
                            break
                        continue
                    n = NAMESPACE.match(lines[back])
                    if name is not None and n:
                        space = n.group(1)
                        break
                if name is None and tables:
                    continue  # the events' own tables and checks
                if name is None:
                    raise SystemExit(f"{path}:{at + 1}: NEBULA_MOD_EVENT_{event} in no function")
                found.setdefault(f"NEBULA_MOD_EVENT_{event}", set()).add(f"{space}::{name}" if space else name)
    return {k: sorted(v) for k, v in found.items()}


def main():
    # A self-test that starts this tool as a child process runs it under the live-state guard (tools/gate/selftest_guard.py).
    import pathlib as _pathlib
    import sys as _sys
    _gate = str(_pathlib.Path(__file__).resolve().parents[1] / "gate")
    _sys.path.insert(0, _gate)
    try:
        import selftest_guard
    finally:
        _sys.path.remove(_gate)
    selftest_guard.install_if_asked()
    tree = pathlib.Path(sys.argv[1])
    out = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else tree / "docs/modding/reference"
    src = tree / "native/petari/include/Game"
    messages = enum_values((src / "Util/ActorSensorUtil.hpp").read_text(encoding="utf-8"), "ACTMES_PLAYER_ATTACK_START", "ACTMES_")
    actions = enum_values((src / "Player/MarioState.hpp").read_text(encoding="utf-8"), "enum MarioStatus", "MarioStatus_")
    raised = raisers(tree / "native/petari/src")
    lines = [
        "* **Achievements:** In `luma.json` (`pre_standard.achievements`), an achievement's `when` clause matches an event by lowercase short name (for example, `star_get`) along with optional `name` and `value` filters.",
        '* **Event subscriptions:** Mod code can listen asynchronously via the [events service](services/events.md), receiving notifications at the start of the next frame where all API calls are safe.',
        '* **Synchronous hooks:** To intercept an event at the exact moment it occurs—such as canceling damage, altering a count, or swapping a sound—hook the function listed under **Raised in** using `hook before` or `hook after` in LumaScript (see [Hooks](lumascript/hooks.md)) or `luma.h` in C.',
        '',
        'An event with no active subscribers costs only a single load and branch.',
        "",
        '| Event | Trigger and payload | Raised in |',
        "|---|---|---|",
    ]
    named = [name for name, _ in events(tree / "native/include/nebula_mod_api.h")]
    if sorted(named) != sorted(WORDS):
        raise SystemExit("events_list.py WORDS: no words for %s; words for no event: %s"
                         % (sorted(set(named) - set(WORDS)) or "none", sorted(set(WORDS) - set(named)) or "none"))
    for name in named:
        where = ", ".join(f"`{f}`" for f in raised.get(name, []))
        if not where:
            raise SystemExit(f"{name}: raised by no function of the game's source")
        lines.append(f"| `{name}` | {WORDS[name].replace('|', '/')} | {where} |")
    lines += [
        "",
        "## Messages (NEBULA_MOD_EVENT_ACTOR_MESSAGE)",
        "",
        'Actors communicate through `HitSensor` message IDs—for example, stomping a Goomba sends `ACTMES_PLAYER_TRAMPLE`. Player attack messages fall between `ACTMES_PLAYER_ATTACK_START` and `ACTMES_PLAYER_ATTACK_END`; enemy attack messages fall between `ACTMES_ENEMY_ATTACK_START` and `ACTMES_ENEMY_ATTACK_END`.',
        "",
        "| Message | Number |",
        "|---|---|",
    ]
    lines += [f"| `{name}` | {number} (0x{number:X}) |" for name, number in messages]
    lines += [
        "",
        "## Player actions (NEBULA_MOD_EVENT_PLAYER_ACTION)",
        "",
        "These IDs correspond to Mario's dedicated status modules (standard running, jumping, landing, and spinning emit `PLAYER_JUMP`, `PLAYER_LAND`, and `PLAYER_SPIN` instead). Names sharing a number are aliases for the same status.",
        "",
        "| Action | Number |",
        "|---|---|",
    ]
    lines += [f"| `{name}` | {number} |" for name, number in actions]
    reference_pages.write_page("events", "\n".join(lines), out)
    print(f"{len(messages)} messages, {len(actions)} actions -> {out}")


main()
