"""owner_play.py: starts Nebula for a person to play, with this PC's graphics card reserved for that session until the game ends.

    python -X utf8 -I tools/fleet/owner_play.py [--plan D:/NebulaWork/plan] [--wait 120] [--] PROGRAM [ARGUMENTS...]
    python -X utf8 -I tools/fleet/owner_play.py --adopt PID          reserves the card for a game that is already running, until it ends

The reservation (tools/gate/interactive.py, D:/NebulaWork/plan/owner-gpu.lock) is made before the game starts and renewed every few
seconds while the game runs; it goes when the game ends. While it holds:
  - no scheduled `gpu` lease is granted (tools/fleet/leases.py) and gate.py takes no gate lock; their places in the queues are kept;
  - a scheduled job that already holds the card is suspended (fleet.py, the harness), never ended, and goes on after the session;
  - the CPU, the build machine and the other devices go on.
Before the game starts, the launcher waits (--wait seconds, default 15) for the scheduled jobs that hold the card to stand still: a
game started beside a running tracer test would share the card. Each one that still holds it after that is named, and the game starts
anyway: the session is the owner's, and nothing here ends another program.

The game is started as it would be by a double-click: its own window, its own sound, in the foreground. This launcher never changes
display, sound or HDR settings. It is a tool for the owner's own play; scheduled tests never use it.
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
for folder in (HERE, HERE.parent / "gate"):
    if (folder / "lockholder.py").is_file() and str(folder) not in sys.path:
        sys.path.insert(0, str(folder))
import interactive  # noqa: E402
import lockholder  # noqa: E402

WAIT = 15.0          # scheduled jobs stand still within about two seconds of the reservation (fleet.py, the harness)


def stamp():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def clear(lock):
    """Removes the reservation folder and its files: whether it is gone."""
    for item in list(lock.iterdir()) if lock.is_dir() else ():
        try:
            item.unlink()
        except OSError:
            pass
    try:
        lock.rmdir()
    except FileNotFoundError:
        pass
    except OSError:
        return False
    return True


class Reservation:
    """The owner's reservation, made by this process: take() before the game starts, renew() while it runs, drop() at its end."""

    def __init__(self, plan, program, clock=time.time):
        self.plan, self.program, self.clock = pathlib.Path(plan), str(program), clock
        self.lock = interactive.reservation_path(plan)
        self.facts = None

    def take(self):
        """Makes the reservation; when another live one holds the folder, refuses (None and why) without touching it. A reservation of
        a launcher that is gone, or not renewed for interactive.STALE seconds, is replaced."""
        for _ in range(3):
            try:
                self.lock.mkdir(parents=False)
            except FileExistsError:
                why = interactive.reservation(self.plan)
                if why:
                    return why
                old = interactive.read_reservation(self.plan)
                clear(self.lock)
                print("owner_play: an old reservation whose launcher has ended was replaced (%s)" % json.dumps(old), flush=True)
                continue
            me = os.getpid()
            self.facts = {"launcher_pid": me, "launcher_since": lockholder.process_started(me), "program": self.program,
                          "game_pid": None, "taken": stamp(), "renewed": self.clock()}
            interactive.write_reservation(self.plan, self.facts)
            (self.lock / "holder.txt").write_text("owner session %s %s\n" % (self.program, lockholder.named()), encoding="utf-8")
            return ""
        return "the reservation folder could not be made"

    def renew(self, game_pid=None):
        if game_pid is not None:
            self.facts["game_pid"] = game_pid
        self.facts["renewed"] = self.clock()
        interactive.write_reservation(self.plan, self.facts)

    def drop(self):
        """Removes the reservation when it is still this launcher's."""
        facts = interactive.read_reservation(self.plan)
        if facts is None or facts.get("launcher_pid") != os.getpid():
            return
        if not clear(self.lock):
            print("owner_play: the reservation could not be removed; it holds nothing once it is not renewed", flush=True)


def scheduled_holders(plan):
    """The holders of the scheduled card locks that run and are not standing still: [(lock name, line)]."""
    import yielding
    out = []
    for name in ("gate.lock", "measure.lock"):
        lock = pathlib.Path(plan) / name
        if not lock.is_dir():
            continue
        text = lockholder.line(lock)
        pid = lockholder.parse(text)[0]
        if pid is None or not interactive.process_alive(pid):
            continue
        running = [p for p in yielding.tree_pids([pid]) if not yielding.suspended(p)]
        games = [p for p in running if interactive.is_game(p, "")]
        if games:
            out.append((name, text))
    return out


def wait_for_standstill(plan, seconds, sleep=time.sleep, clock=time.monotonic, holders=scheduled_holders):
    end = clock() + seconds
    while True:
        busy = holders(plan)
        if not busy:
            return []
        if clock() >= end:
            return busy
        sleep(1.0)


def hold(reservation, game_alive, game_pid, every=interactive.RENEW, sleep=time.sleep):
    """Renews the reservation every `every` seconds while the game runs. Returns when it has ended."""
    while game_alive():
        reservation.renew(game_pid)
        sleep(every)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--plan", default=interactive.PLAN)
    p.add_argument("--wait", type=float, default=WAIT, help="seconds to wait for scheduled card jobs to stand still before the start")
    p.add_argument("--adopt", type=int, help="the process id of a game already running: reserve the card until it ends")
    p.add_argument("command", nargs=argparse.REMAINDER)
    args = p.parse_args(argv)
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if bool(command) == bool(args.adopt):
        p.error("give a program to start, or --adopt PID")
    program = command[0] if command else "pid %d" % args.adopt
    reservation = Reservation(args.plan, program)
    why = reservation.take()
    if why:
        print("owner_play: the card is already reserved: %s" % why, file=sys.stderr, flush=True)
        return 2
    try:
        busy = wait_for_standstill(args.plan, args.wait)
        for name, text in busy:
            print("owner_play: %s is still held by a running job that has not stood still: %s" % (name, text), flush=True)
        if args.adopt:
            started = lockholder.process_started(args.adopt)
            if not interactive.process_alive(args.adopt):
                print("owner_play: no process %d" % args.adopt, file=sys.stderr, flush=True)
                return 2

            def alive():
                return interactive.process_alive(args.adopt) and lockholder.process_started(args.adopt) in (None, started)
            reservation.renew(args.adopt)
            print("owner_play: the card is reserved for pid %d until it ends" % args.adopt, flush=True)
            hold(reservation, alive, args.adopt)
            return 0
        game = subprocess.Popen(command, cwd=str(pathlib.Path(command[0]).resolve().parent) if pathlib.Path(command[0]).is_file() else None)
        reservation.renew(game.pid)
        print("owner_play: started %s (pid %d); the card is reserved until it ends" % (program, game.pid), flush=True)
        hold(reservation, lambda: game.poll() is None, game.pid)
        return game.returncode or 0
    finally:
        reservation.drop()


if __name__ == "__main__":
    sys.exit(main())
