"""starts_test.py: the order of the game starts, what is known of each test, and the early stop (tools/gate/starts.py), without the game."""
import json
import pathlib
import sys
import tempfile
import threading
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import starts  # noqa: E402


class Units(unittest.TestCase):
    def test_a_test_goes_with_the_one_it_continues(self):
        tests = {"a": {}, "save": {"name": "saving"}, "b": {}, "again": {"continue_from": "saving"}, "third": {"continue_from": "again"},
                 "lost": {"continue_from": "not here"}}
        self.assertEqual(starts.chains(tests), [["a"], ["save", "again", "third"], ["b"], ["lost"]])

    def test_the_engine_suite(self):
        suite = HERE.parents[2] / "tests" / "engine" / "suite.json"
        units = starts.chains(starts.suite_tests(suite))
        listed = json.loads(suite.read_text(encoding="utf-8"))["tests"]
        self.assertEqual(sorted(t for u in units for t in u), sorted(listed), "every test once")
        self.assertIn(["save-files", "save-files-again"], units)
        self.assertIn(["rt-on-in-play-cold", "rt-on-in-play-again", "rt-toggled-in-play"], units)
        self.assertEqual(len(units), len(listed) - 4)
        self.assertEqual(list(starts.suite_tests(suite, ["boot", "save-newer"])), ["boot", "save-newer"])


class Known(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.path = pathlib.Path(self.folder.name) / "native" / "test-history.json"

    def test_order(self):
        h = starts.History(self.path)
        h.add("dear", {"x": (100, True), "y": (50, True)})
        h.add("cheap", {"p": (5, True), "q": (20, True), "r": (9, True)})
        h.add("dear", {"y": (50, False)})
        units = [("dear", ["x"]), ("cheap", ["p"]), ("cheap", ["q"]), ("cheap", ["new"]), ("dear", ["y"])]
        order = sorted(units, key=lambda u: h.key(*u))
        self.assertEqual([u[1][0] for u in order], ["y", "q", "new", "p", "x"],
                         "what failed last time, then the cheaper check, then its longest")
        self.assertEqual(h.key("cheap", ["p", "q"])[2], -25.0, "a unit is as long as its tests")

    def test_usual_time(self):
        h = starts.History(self.path)
        for seconds in (8, 12):
            h.add("c", {"t": (seconds, True)})
        self.assertIsNone(h.usual("c", "t"), "two passes are not yet a usual time")
        h.add("c", {"t": (180, False)})
        self.assertIsNone(h.usual("c", "t"), "a failure's seconds are none")
        h.add("c", {"t": (9, True)})
        self.assertEqual(starts.History(self.path).usual("c", "t"), 12, "the longest of them, read back")
        for _ in range(5):
            h.add("c", {"t": (7, True)})
        self.assertEqual(h.usual("c", "t"), 7, "the last five only")

    def test_two_runs_keep_each_others(self):
        a, b = starts.History(self.path), starts.History(self.path)
        a.add("c", {"one": (1, True)})
        b.add("c", {"two": (2, False)})
        now = starts.History(self.path)
        self.assertEqual((now.seconds("c", "one"), now.failed("c", "two")), (1, True))

    def test_a_broken_file_is_no_history(self):
        self.path.parent.mkdir(parents=True)
        for text in ("{", "[]", '{"c": 3}', '{"c": {"t": 3}}'):
            self.path.write_text(text, encoding="utf-8")
            h = starts.History(self.path)
            self.assertEqual((h.usual("c", "t"), h.failed("c", "t")), (None, False), text)

    def test_mains_results(self):
        m = starts.MainResults(pathlib.Path(self.folder.name) / "main")
        self.assertIsNone(m.of("abc", "c", "t"))
        m.keep("abc", {"c": {"t": ("pass", ""), "u": ("fail", "dark")}})
        m.keep("abc", {"d": {"-": ("fail", "3 failed")}})
        self.assertEqual((m.of("abc", "c", "u"), m.of("abc", "c", "t"), m.of("abc", "d", "-")), (("fail", "dark"), ("pass", ""), ("fail", "3 failed")))
        self.assertIsNone(m.of("abd", "c", "t"), "another commit's is not this one's")
        self.assertIsNone(m.of("", "c", "t"))


class Queue(unittest.TestCase):
    def test_one_queue_for_two_suites(self):
        pool, lock, order, gate = starts.Pool(1), threading.Lock(), [], threading.Event()

        def job(name, wait=False):
            def fn():
                if wait:
                    gate.wait(10)
                with lock:
                    order.append(name)
                return name
            return fn
        out = {}
        first = threading.Thread(target=lambda: out.update(a=pool.run([((0,), job("a0", True)), ((5,), job("a5")), ((3,), job("a3"))])))
        first.start()
        while pool.queue and len(pool.queue) > 2 or not pool.workers:
            threading.Event().wait(0.001)
        second = threading.Thread(target=lambda: out.update(b=pool.run([((4,), job("b4")), ((1,), job("b1"))])))
        second.start()
        while len(pool.queue) < 4:
            threading.Event().wait(0.001)
        gate.set()
        first.join(10)
        second.join(10)
        self.assertEqual(order, ["a0", "b1", "a3", "b4", "a5"], "by their keys, whichever suite they are of")
        self.assertEqual(out, {"a": ["a0", "a5", "a3"], "b": ["b4", "b1"]}, "each suite has its own, in its order")

    def test_never_more_than_its_size_and_an_error_is_raised(self):
        pool, lock, state = starts.Pool(3), threading.Lock(), {"now": 0, "most": 0}

        def fn():
            with lock:
                state["now"] += 1
                state["most"] = max(state["most"], state["now"])
            threading.Event().wait(0.01)
            with lock:
                state["now"] -= 1
        pool.run([((0,), fn)] * 20)
        self.assertEqual(state["most"], 3)
        ended = []

        def bad():
            raise OSError("no room")
        with self.assertRaisesRegex(OSError, "no room"):
            pool.run([((0,), bad), ((1,), lambda: ended.append(1))])
        self.assertEqual(ended, [1], "the others are run all the same")
        self.assertEqual(pool.run([]), [])


class Early(unittest.TestCase):
    def stop_with(self, on=True, main=None):
        ended, said = [], []

        def says(check, test):
            if isinstance(main, Exception):
                raise main
            return main
        return starts.EarlyStop(on, ended.append, says, said.append), ended, said

    def test_a_new_failure_stops_the_run_once(self):
        for main in (("pass", ""), None, ("fail", "another reason"), OSError("no build")):
            early, ended, _ = self.stop_with(main=main)
            self.assertTrue(early.certain("mods/d3d12", "consent/6401", "the menu was not left\nmore"), main)
            self.assertFalse(early.certain("rust", "-", "2 failed"), "the first one is the run's")
            self.assertEqual(len(ended), 1)
            self.assertIn("consent/6401 failed (the menu was not left), which is new", ended[0])
            self.assertEqual(early.found[:2], ("mods/d3d12", "consent/6401"))

    def test_mains_own_failure_does_not(self):
        early, ended, said = self.stop_with(main=("fail", "the menu was not left"))
        self.assertFalse(early.certain("mods/d3d12", "consent/6401", "the menu was not left\nmore"))
        self.assertEqual((ended, early.stopped), ([], False))
        self.assertIn("the same way on main", said[0])

    def test_off(self):
        early, ended, _ = self.stop_with(on=False)
        self.assertFalse(early.certain("rust", "-", "x"))
        self.assertEqual(ended, [])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
