"""places.py: one queue of single game starts (audit 06, section 5.5), in the gate's process.

A game copy takes a place just before it starts and gives it back when it has ended. The programs that start games are other processes
(tools/lumacore/luma_test.py, one per unit of tests), so they ask over a socket of this computer: LUMA_TEST_PLACES holds
`127.0.0.1:<port>/<key>`. One connection is one place. It is given back by closing the connection, so a runner that dies gives its
place back too: nothing can keep one for ever.

  the runner says  {"key", "renderer", "build", "check", "test"}      one line
  the gate says    {"go": true, "usual": seconds or null}             when there is room (it may take long), or
                   {"go": false, "why": text}                         when no more games are started (a new failure is certain; no room for hours)
  the mod tests say {"key", "failed": {"check", "test", "message"}}   a test failed twice (mod_tests.py --play-again): `failed` is asked
  the runner says  {"pid": n}                                         once the game runs: what it holds is then read, not guessed

Room     is worked out at every request and again every LOOK_SECONDS (5 s), from the free memory of the graphics card and of the PC now,
         less what the copies that run will still take: for each, what a copy of its kind was measured to need less what it holds
         already. A start has room when its own need fits into CARD_SHARE (70%) of what is left, and KEEP_FREE of the PC's memory
         stays free after it. At most `most` copies run (the processors' share: a game uses several threads).
Need     of a copy is measured: the largest use of the last 20 runs' copies of its renderer and build (machine.Learned), never a fixed
         2 GB (a copy of 12-11 took 0.7 GB of the card while 2 GB of memory a copy let only 4 run).
Order    of those that wait: a test that failed the last time first, then the checks that cost least, then the longest test.
"""
import json
import os
import secrets
import socket
import threading
import time

import machine

LOOK_SECONDS = 5.0
KEEP_FREE = 2 * machine.GB            # of the PC's memory, after a start
ENV = "LUMA_TEST_PLACES"
THREADS_PER_COPY = 4
NO_ROOM_SECONDS = machine.WAIT_LIMIT_SECONDS      # no copy runs and none has room: after this the waiting are told no


def most_copies(processors=None):
    """The most game copies at once, whatever the memory says: one for every THREADS_PER_COPY of the processors' threads."""
    return max(1, (processors or os.cpu_count() or 4) // THREADS_PER_COPY)


class Place:
    """One game copy's place, or its wait for one."""

    def __init__(self, renderer="", build="", check="", test="", order=()):
        self.renderer, self.build, self.check, self.test, self.order = renderer, build, check, test, order
        self.pid = None
        self.card_need = self.memory_need = 0
        self.card_now = self.memory_now = 0         # what it holds (read every LOOK_SECONDS)
        self.card_most = self.memory_most = 0
        self.granted = False
        self.refused = ""
        self.began = None

    def kind(self):
        """The key of what such a copy needs: the renderer, and the build where it is not the plain one (the sanitizer's takes more)."""
        return self.renderer + ("+" + self.build if self.build else "")

    def to_come(self):
        """(card, memory) this copy has not taken yet but will."""
        return max(0, self.card_need - self.card_now), max(0, self.memory_need - self.memory_now)


class Places:
    """The places. `probes` reads the machine: card() -> machine.Card (OSError: no reading), memory_free() -> bytes or None,
    held({pid}) -> {pid: (card bytes, memory bytes)}, clock(). `learned` says what a copy needs (machine.Learned). `fixed`: that many
    places whatever the machine says (the stress lane)."""

    def __init__(self, probes, learned, most=None, fixed=None, order=None, usual=None, failed=None, say=print):
        self.probes, self.learned, self.fixed, self.say = probes, learned, fixed, say
        self.most = max(1, int(fixed or most or most_copies()))
        self.order = order or (lambda place: ())            # the key a place waits by (starts.Order)
        self.usual = usual or (lambda place: None)          # a test's usual seconds
        self.failed = failed or (lambda check, test, message: None)      # a test that failed twice (starts.EarlyStop.certain)
        self.cond = threading.Condition()
        self.waiting, self.running = [], []
        self.stopped = ""
        self.seen_most = 0
        self.arrivals = 0
        self.waited_since = None         # since when nothing runs and nothing has room
        self.why = ""                    # why the first of those that wait has no room
        self.peaks = {}                  # {kind: (card, memory)} of this run's copies
        self.busy_seconds, self.last_tick = 0.0, None
        self.server = self.key = None
        self.threads = []
        self.ended = threading.Event()

    # Room ---------------------------------------------------------------------------------------------------------------------------

    def look(self):
        """(free bytes of the card, of the PC's memory) now; None where it cannot be read (it then sets no limit)."""
        try:
            card = self.probes.card().free
        except OSError:
            card = None
        return card, self.probes.memory_free()

    def room_for(self, place, free):
        """"" when `place` has room now, else why not."""
        if len(self.running) >= self.most:
            return "%d cop%s run, the most at once" % (len(self.running), "y" if len(self.running) == 1 else "ies")
        if self.fixed:
            return ""
        card, memory = free
        card_to_come = sum(p.to_come()[0] for p in self.running)
        memory_to_come = sum(p.to_come()[1] for p in self.running)
        if card is not None and (card - card_to_come) * machine.CARD_SHARE // 100 < place.card_need:
            return "the card has %s free, %s of it promised to copies that start, and a copy needs %s" % (
                machine.gb(card), machine.gb(card_to_come), machine.gb(place.card_need))
        if memory is not None and memory - memory_to_come - place.memory_need < KEEP_FREE:
            return "the PC has %s of memory free, %s of it promised to copies that start, and a copy needs %s (%s stays free)" % (
                machine.gb(memory), machine.gb(memory_to_come), machine.gb(place.memory_need), machine.gb(KEEP_FREE))
        return ""

    def give_out(self):
        """Gives places to those that wait, in their order, while there is room. With `cond` held. The first that has no room ends the
        turn: a smaller one behind it never overtakes it, so none waits for ever."""
        if self.stopped:
            for place in self.waiting:
                place.refused = self.stopped
            self.waiting = []
            self.cond.notify_all()
            return
        free = None
        self.why = ""
        while self.waiting:
            first = min(self.waiting, key=lambda p: p.order)
            if free is None:
                free = self.look()
            self.why = self.room_for(first, free)
            if self.why:
                break
            self.waiting.remove(first)
            first.granted, first.began = True, self.probes.clock()
            self.running.append(first)
            self.seen_most = max(self.seen_most, len(self.running))
            self.cond.notify_all()
        if self.why and not self.running:
            now = self.probes.clock()
            self.waited_since = now if self.waited_since is None else self.waited_since
            if now - self.waited_since >= NO_ROOM_SECONDS:
                for place in self.waiting:
                    place.refused = "no room for one copy of the game for %.0f hours: %s" % (NO_ROOM_SECONDS / 3600, self.why)
                self.waiting = []
                self.cond.notify_all()
        else:
            self.waited_since = None

    def take(self, place):
        """Waits until `place` is given or refused. True when the game may start."""
        place.card_need, place.memory_need = self.learned.needs(place.kind(), place.renderer)
        with self.cond:
            self.arrivals += 1
            place.order = (*self.order(place), self.arrivals)
            self.waiting.append(place)
            self.give_out()
            while not (place.granted or place.refused):
                self.cond.wait()
        return place.granted

    def leave(self, place):
        """Gives the place back (or takes the wait back)."""
        with self.cond:
            if place in self.waiting:
                self.waiting.remove(place)
            if place in self.running:
                self.running.remove(place)
                card, memory = self.peaks.get(place.kind(), (0, 0))
                self.peaks[place.kind()] = (max(card, place.card_most), max(memory, place.memory_most))
            place.granted = False
            self.give_out()

    def holding(self, renderer="", build="", check="", test=""):
        """`with places.holding("d3d12"):` round a program this process starts itself (the start checks)."""
        places, place = self, Place(renderer, build, check, test)

        class Hold:
            def __enter__(self):
                if not places.take(place):
                    raise Refused(place.refused)
                return place

            def __exit__(self, *exc):
                places.leave(place)
        return Hold()

    def stop(self, why):
        """No game is started from now on: those that wait, and any that ask later, are told `why`."""
        with self.cond:
            self.stopped = self.stopped or why
            self.give_out()

    def tick(self):
        """One look every LOOK_SECONDS: what each copy holds now, and the places that follow from it."""
        with self.cond:
            pids = {p.pid for p in self.running if p.pid}
            now = self.probes.clock()
            if self.last_tick is not None:
                self.busy_seconds += (now - self.last_tick) * len(self.running)
            self.last_tick = now
        held = self.probes.held(pids) if pids else {}
        with self.cond:
            for p in self.running:
                # A copy that handed over to a new process is not read any more: what it needs stays promised whole.
                p.card_now, p.memory_now = held.get(p.pid, (0, 0))
                p.card_most, p.memory_most = max(p.card_most, p.card_now), max(p.memory_most, p.memory_now)
            self.give_out()

    # The socket ---------------------------------------------------------------------------------------------------------------------

    def open(self):
        """Starts to answer runners; returns what LUMA_TEST_PLACES is to hold."""
        self.key = secrets.token_hex(16)
        self.server = socket.create_server(("127.0.0.1", 0), backlog=64)
        for target in (self.accept, self.look_again):
            thread = threading.Thread(target=target, name="places", daemon=True)
            thread.start()
            self.threads.append(thread)
        return self.address()

    def address(self):
        return "" if self.server is None else "127.0.0.1:%d/%s" % (self.server.getsockname()[1], self.key)

    def close(self):
        """Ends the answers; what it learned of the copies' needs is kept (machine.Learned.add_needs)."""
        self.ended.set()
        self.stop("the gate's run is over")
        if self.server is not None:
            self.server.close()
        try:
            self.learned.add_needs(self.peaks)
        except Exception as error:  # noqa: BLE001 - a record of use must never fail a run
            self.say("gate.py: tool: what a game copy needs was not kept: %s: %s" % (type(error).__name__, error))

    def look_again(self):
        while not self.ended.wait(LOOK_SECONDS):
            try:
                self.tick()
            except Exception as error:  # noqa: BLE001 - a reading that fails must not end the queue
                self.say("gate.py: tool: the places were not worked out again: %s: %s" % (type(error).__name__, error))

    def accept(self):
        while not self.ended.is_set():
            try:
                link, _ = self.server.accept()
            except OSError:
                return
            threading.Thread(target=self.serve, args=(link,), name="place", daemon=True).start()

    def serve(self, link):
        """One connection: one place from its request to its end."""
        place = None
        try:
            with link, link.makefile("rwb") as f:
                asked = json.loads(f.readline(65536) or b"{}")
                if not secrets.compare_digest(str(asked.get("key", "")), self.key):
                    return
                told = asked.get("failed")
                if isinstance(told, dict):
                    self.failed(*(str(told.get(k, "")) for k in ("check", "test", "message")))
                    f.write(b"{}\n")        # answered once it is known whether the run goes on
                    return
                place = Place(*(str(asked.get(k, "")) for k in ("renderer", "build", "check", "test")))
                watcher = threading.Event()
                # While it waits, a runner that ends (or is ended) closes the line: its wait goes with it.
                threading.Thread(target=self.gone, args=(link, place, watcher), daemon=True).start()
                given = self.take(place)
                watcher.set()
                f.write(json.dumps({"go": True, "usual": self.usual(place)} if given else {"go": False, "why": place.refused or "gone"}).encode() + b"\n")
                f.flush()
                if not given:
                    return
                for line in iter(lambda: f.readline(4096), b""):
                    said = json.loads(line)
                    if isinstance(said.get("pid"), int):
                        with self.cond:
                            place.pid = said["pid"]
        except (OSError, ValueError):
            pass            # the runner is gone, or it was none: its place is given back below
        finally:
            if place is not None:
                self.leave(place)

    def gone(self, link, place, over):
        """Ends the wait of a runner that closed its line."""
        while not over.wait(1.0):
            try:
                link.setblocking(False)
                left = link.recv(1, socket.MSG_PEEK) == b""
            except (BlockingIOError, InterruptedError):
                left = False
            except OSError:
                left = True
            finally:
                try:
                    link.setblocking(True)
                except OSError:
                    pass
            if left:
                with self.cond:
                    if not place.granted:
                        place.refused = "the runner is gone"
                        if place in self.waiting:
                            self.waiting.remove(place)
                        self.cond.notify_all()
                return


class Refused(RuntimeError):
    """No game is started: the run stops early, or there is no room (the text says which)."""


class MachineProbes:
    """The real readings (machine.py's)."""

    def __init__(self):
        self.clock = time.monotonic
        self.reader = None

    def card(self):
        return machine.read_card()

    def memory_free(self):
        return machine.memory_free()

    def held(self, pids):
        return machine.held_by(pids)
