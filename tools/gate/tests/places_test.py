"""places_test.py: the places of the game copies (tools/gate/places.py), with a machine that is made up and no game.

The machine (Machine) has a card and memory; a copy takes what it needs of both some time after its start, as a game does."""
import json
import pathlib
import socket
import sys
import tempfile
import threading
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import machine  # noqa: E402
import places  # noqa: E402

GB = machine.GB


class Machine:
    def __init__(self, card=24 * GB, memory=32 * GB, fails=False):
        self.card_all, self.memory_all, self.fails = card, memory, fails
        self.now = 0.0
        self.holds = {}         # pid -> (card, memory)

    def clock(self):
        return self.now

    def card(self):
        if self.fails:
            raise OSError("no counter")
        return machine.Card("made up", self.card_all, sum(c for c, _ in self.holds.values()))

    def memory_free(self):
        return self.memory_all - sum(m for _, m in self.holds.values())

    def held(self, pids):
        return {p: self.holds.get(p, (0, 0)) for p in pids}


class Needs:
    """machine.Learned, with needs given."""

    def __init__(self, card=GB, memory=GB):
        self.pair, self.kept = (card, memory), None

    def needs(self, kind, renderer=""):
        return self.pair

    def add_needs(self, peaks):
        self.kept = peaks


def until(true, seconds=10.0):
    for _ in range(int(seconds * 200)):
        if true():
            return True
        threading.Event().wait(0.005)
    return False


class Base(unittest.TestCase):
    def make(self, box=None, needs=None, **more):
        more.setdefault("most", 64)
        p = places.Places(box or Machine(), needs or Needs(), say=lambda text: None, **more)
        self.addCleanup(p.close)
        return p

    def ask(self, p, *names, **more):
        """Each name asks for a place in a thread of its own, one after another; {name: (its Place, the thread)}."""
        out = {}
        for name in names:
            place = places.Place("d3d12", more.get("build", ""), more.get("check", "c"), name)
            before = p.arrivals
            thread = threading.Thread(target=p.take, args=(place,), daemon=True)
            thread.start()
            until(lambda: p.arrivals > before and (place.granted or place.refused or place in p.waiting))
            out[name] = (place, thread)
        return out


class Room(Base):
    def test_copies_that_have_taken_nothing_yet_are_counted(self):
        # 9 GB of memory, 2 stay free, a copy needs 2: three, though at their start the PC still has all 9 free.
        p = self.make(Machine(memory=9 * GB), Needs(GB, 2 * GB))
        self.ask(p, "a", "b", "c", "d", "e")
        self.assertEqual((len(p.running), len(p.waiting)), (3, 2))
        self.assertIn("6.0 GB of it promised", p.why)

    def test_the_card_is_counted_the_same_way(self):
        # 70% of 10 GB less what is promised must hold the next copy of 2 GB: 10, 8, 6, 4 do (2.8), 2 does not.
        p = self.make(Machine(card=10 * GB), Needs(2 * GB, 1))
        self.ask(p, *"abcdef")
        self.assertEqual(len(p.running), 4)
        self.assertIn("the card has 10.0 GB free, 8.0 GB of it promised", p.why)

    def test_the_room_follows_the_machine(self):
        box = Machine(memory=7 * GB)
        p = self.make(box, Needs(GB, 2 * GB))
        asked = self.ask(p, "a", "b", "c")
        self.assertEqual(len(p.running), 2)
        # Both run and hold less than was promised: the third has room at the next look.
        for pid, name in enumerate(("a", "b"), 1):
            asked[name][0].pid = pid
            box.holds[pid] = (GB, 2 * GB)
        p.tick()
        self.assertEqual(len(p.running), 2, "what they hold is gone from the free memory and is promised no more: the same room")
        box.memory_all = 9 * GB           # another program ended
        p.tick()
        self.assertEqual(len(p.running), 3, "looked at again, not only at the run's start")
        box.memory_all = 6 * GB
        more = self.ask(p, "d")
        p.leave(asked["a"][0])
        del box.holds[1]
        p.tick()
        self.assertFalse(more["d"][0].granted, "and it shrinks with the machine's")

    def test_never_more_than_the_processors_carry(self):
        p = self.make(most=3)
        self.ask(p, *"abcde")
        self.assertEqual((len(p.running), p.seen_most), (3, 3))
        self.assertEqual((places.most_copies(32), places.most_copies(2)), (8, 1))

    def test_readings_that_fail_set_no_limit(self):
        box = Machine(fails=True)
        box.memory_free = lambda: None
        p = self.make(box, most=5)
        self.ask(p, *"abcdef")
        self.assertEqual(len(p.running), 5)

    def test_fixed_places_ask_nothing_of_the_machine(self):
        p = self.make(Machine(card=GB, memory=GB), fixed=12)
        self.ask(p, *map(str, range(13)))
        self.assertEqual(len(p.running), 12)

    def test_a_big_copy_is_not_overtaken_for_ever(self):
        box, needs = Machine(memory=9 * GB), Needs(GB, 2 * GB)
        p = self.make(box, needs)
        small = self.ask(p, "a", "b", "c")
        needs.pair = (GB, 6 * GB)
        big = self.ask(p, "big")["big"][0]
        needs.pair = (GB, GB)
        late = self.ask(p, "late")["late"][0]
        p.leave(small["a"][0])
        self.assertFalse(big.granted or late.granted, "the small one behind it waits too")
        p.leave(small["b"][0])
        p.leave(small["c"][0])
        self.assertTrue(big.granted)
        self.assertTrue(late.granted, "what is left is just enough for it")

    def test_no_room_for_hours_is_said(self):
        box = Machine(memory=2 * GB)
        p = self.make(box)
        place, thread = self.ask(p, "a")["a"]
        p.tick()
        self.assertFalse(place.refused)
        box.now = places.NO_ROOM_SECONDS + 1
        p.tick()
        thread.join(10)
        self.assertIn("no room for one copy of the game for 4 hours", place.refused)


class Order(Base):
    def test_they_go_by_their_order(self):
        p = self.make(most=1, order=lambda place: ({"failed": 0, "long": 1, "short": 2}.get(place.test, 1),))
        got = self.ask(p, "first", "short", "long", "failed")
        went = []
        now = got["first"][0]
        for _ in range(3):
            p.leave(now)
            now = p.running[0]
            went.append(now.test)
        self.assertEqual(went, ["failed", "long", "short"])

    def test_stop(self):
        p = self.make(most=1)
        got = self.ask(p, "a", "b")
        p.stop("consent/6401 failed")
        got["b"][1].join(10)
        self.assertEqual(got["b"][0].refused, "consent/6401 failed")
        self.assertEqual(self.ask(p, "c")["c"][0].refused, "consent/6401 failed", "nor any that asks later")
        with self.assertRaisesRegex(places.Refused, "6401"):
            with p.holding("d3d12"):
                self.fail("it was given")

    def test_holding_gives_back_after_an_error(self):
        p = self.make(most=1)
        with self.assertRaises(KeyError):
            with p.holding("d3d12"):
                self.assertEqual(len(p.running), 1)
                raise KeyError("x")
        self.assertEqual(p.running, [])


class Line(Base):
    """The places over the socket, as the runner asks for them."""

    def asked(self, p, test="t", key=None):
        host, _, rest = p.address().partition(":")
        port, _, good = rest.partition("/")
        link = socket.create_connection((host, int(port)), timeout=10)
        self.addCleanup(link.close)
        f = link.makefile("rwb")
        self.addCleanup(f.close)
        f.write(json.dumps({"key": good if key is None else key, "renderer": "d3d12", "build": "", "check": "c", "test": test}).encode() + b"\n")
        f.flush()
        return link, f

    def end(self, link, f):
        f.close()
        link.close()

    def test_one_line_is_one_place(self):
        box = Machine()
        p = self.make(box, most=1, usual=lambda place: 8.5 if place.test == "one" else None)
        p.open()
        one = self.asked(p, "one")
        self.assertEqual(json.loads(one[1].readline()), {"go": True, "usual": 8.5})
        two = self.asked(p, "two")
        self.assertTrue(until(lambda: len(p.waiting) == 1))
        one[1].write(b'{"pid": 77}\n')
        one[1].flush()
        self.assertTrue(until(lambda: p.running[0].pid == 77))
        box.holds[77] = (700 << 20, 1200 << 20)
        p.tick()
        self.end(*one)
        self.assertEqual(json.loads(two[1].readline()), {"go": True, "usual": None})
        self.end(*two)
        self.assertTrue(until(lambda: not p.running))
        p.close()
        self.assertEqual(p.learned.kept, {"d3d12": (700 << 20, 1200 << 20)}, "what it held is kept for the next run")

    def test_a_runner_that_is_gone_keeps_no_place(self):
        p = self.make(most=1)
        p.open()
        one = self.asked(p, "one")
        one[1].readline()
        two = self.asked(p, "two")
        self.assertTrue(until(lambda: len(p.waiting) == 1))
        self.end(*two)
        self.assertTrue(until(lambda: not p.waiting), "nor a wait")
        self.end(*one)
        self.assertTrue(until(lambda: not p.running))

    def test_no_key_no_place(self):
        p = self.make()
        p.open()
        self.assertEqual(self.asked(p, key="guess")[1].readline(), b"")
        self.assertEqual((p.running, p.arrivals), ([], 0))

    def test_a_refusal_says_why(self):
        p = self.make()
        p.open()
        p.stop("rust failed")
        self.assertEqual(json.loads(self.asked(p)[1].readline()), {"go": False, "why": "rust failed"})


class Kept(unittest.TestCase):
    def test_needs_are_measured(self):
        with tempfile.TemporaryDirectory() as folder:
            learned = machine.Learned(pathlib.Path(folder) / "machine.json")
            self.assertEqual(learned.needs("d3d12", "d3d12"), (machine.DEFAULT_NEED, machine.MEMORY_PER_COPY))
            self.assertEqual(learned.needs("d3d12+sanitizer", "d3d12"), (machine.DEFAULT_NEED, 3 * machine.MEMORY_PER_COPY))
            learned.add({"d3d12": 900 << 20})
            learned.add_needs({"d3d12": (700 << 20, 1200 << 20), "vulkan": (0, GB)})
            learned.add_needs({"d3d12": (0, 1100 << 20)})
            self.assertEqual(learned.needs("d3d12", "d3d12"), (700 << 20, 1200 << 20), "the largest of the last runs'")
            self.assertEqual(learned.needs("vulkan", "vulkan"), (machine.DEFAULT_NEED, GB))
            learned.add({"d3d12": 800 << 20})
            self.assertEqual(learned.needs("d3d12", "d3d12"), (700 << 20, 1200 << 20), "the other reading of a run loses none")
            self.assertEqual(learned.read()["d3d12"], [900 << 20, 800 << 20])

    @unittest.skipUnless(machine.NT or pathlib.Path("/proc/self/statm").exists(), "no reading here")
    def test_this_process_holds_memory(self):
        import os
        self.assertGreater(machine.held_by({os.getpid()})[os.getpid()][1], 1 << 20)
        self.assertEqual(machine.held_by(set()), {})


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
