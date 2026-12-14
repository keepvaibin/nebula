"""starts.py: what the gate does with single game starts: their order, what is known of each test, and when a run stops early
(audit 06, section 5.5). The places themselves are places.py's.

Units    chains(): a test that continues from another runs after it in one runner; every other test is a unit of its own. Units of
         every suite wait in one queue (Pool), so a long suite never keeps a short one waiting.
History  test-history.json in the gate's work folder (--work, gate-runs): for each check and test its seconds in the last KEPT passes and whether it passed the
         last time. It gives the order (Order) and a test's usual time, 3 times which is its limit on a first play (luma_test.py).
Main     main-results/<commit>.json beside it: how each test ended on the commits main stood on, kept when main moves. "Did it
         fail on main too" is then a look-up; only a test main has no result for is played on main's kept build.
Early stop
         A test that fails is played again at once on the same build. If it fails again, and main's result says it is new, nothing
         left to run can change the answer: no further game starts and the running programs end. A verdict that a busy machine can
         cause (TIMED) never stops a run: such a test is settled alone, as before.
"""
import heapq
import json
import os
import pathlib
import threading

KEPT = 5                    # passes whose seconds are kept
USUAL_FROM = 3              # passes before a usual time is given
MAIN_KEPT = 40              # commits of main whose results are kept
UNKNOWN_SECONDS = 10.0      # a test never timed
TIMED = ("timeout", "not-reached", "too-slow", "hung")      # verdicts a busy machine can cause


# Units ------------------------------------------------------------------------------------------------------------------------------


def suite_tests(suite_json, names=None):
    """{folder: test.json} of the suite's tests (those in `names`), in its order; {} for a test that cannot be read (its runner says so)."""
    suite_json = pathlib.Path(suite_json)
    listed = json.loads(suite_json.read_text(encoding="utf-8"))["tests"]
    out = {}
    for name in listed:
        if names is None or name in names:
            try:
                test = json.loads((suite_json.parent / name / "test.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                test = {}
            out[name] = test if isinstance(test, dict) else {}
    return out


def chains(tests):
    """The tests {folder: test.json} as units that each run in one runner: one that continues from another (by the name its test.json
    gives, else its folder's) runs after it in the same runner, which keeps a passed test's folder for the next."""
    by_name = {}
    for folder, test in tests.items():
        by_name.setdefault(test.get("name", folder), folder)
    group = {folder: folder for folder in tests}

    def root(folder):
        while group[folder] != folder:
            folder = group[folder]
        return folder

    for folder, test in tests.items():
        before = test.get("continue_from")
        before = by_name.get(before, before) if isinstance(before, str) else None
        if before in group:
            group[root(folder)] = root(before)
    units = {}
    for folder in tests:
        units.setdefault(root(folder), []).append(folder)
    return list(units.values())


# What is known of each test ---------------------------------------------------------------------------------------------------------


def read_json(path):
    try:
        data = json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}


def write_json(path, data):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name("%s.%d.tmp" % (path.name, os.getpid()))
    tmp.write_text(json.dumps(data, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    os.replace(tmp, path)


class History:
    """{check: {test: {"seconds": [...], "failed": bool}}}, one file for every run on this PC, read when it is first asked. A file that
    cannot be read is an empty history: the order is then the suite's own."""

    def __init__(self, path=None):
        self.path = path
        self.known = None
        self.lock = threading.Lock()

    @property
    def data(self):
        if self.known is None:
            self.known = read_json(self.path) if self.path else {}
        return self.known

    def row(self, check, test):
        row = self.data.get(check, {})
        row = row.get(test, {}) if isinstance(row, dict) else {}
        return row if isinstance(row, dict) else {}

    def seconds(self, check, test):
        kept = [s for s in self.row(check, test).get("seconds", ()) if isinstance(s, (int, float))]
        return sorted(kept)[len(kept) // 2] if kept else None

    def usual(self, check, test):
        """The longest of the last passes' seconds, None before USUAL_FROM of them."""
        kept = [s for s in self.row(check, test).get("seconds", ()) if isinstance(s, (int, float))]
        return max(kept) if len(kept) >= USUAL_FROM else None

    def failed(self, check, test):
        return self.row(check, test).get("failed") is True

    def cost(self, check):
        """The seconds all known tests of a check take."""
        return sum(self.seconds(check, t) or 0.0 for t in self.data.get(check, {}))

    def key(self, check, tests):
        """Where a unit stands in the queue, the smallest first: one that failed the last time, then the check that costs least, then
        the longest unit (the short ones fill the end)."""
        long = sum(self.seconds(check, t) or UNKNOWN_SECONDS for t in tests)
        return (0 if any(self.failed(check, t) for t in tests) else 1, round(self.cost(check)), -long)

    def add(self, check, played):
        """`played` {test: (seconds, passed)}: read again and written whole, so two runs on this PC keep each other's."""
        if not self.path or not played:
            return
        with self.lock:
            data = read_json(self.path)
            rows = data.setdefault(check, {})
            for test, (seconds, passed) in played.items():
                row = rows.setdefault(test, {})
                row["failed"] = not passed
                if passed and seconds:
                    row["seconds"] = (row.get("seconds", []) + [round(float(seconds), 1)])[-KEPT:]
            write_json(self.path, data)
            self.known = data


class MainResults:
    """How each test ended on a commit of main: {check: {test: [kind, message]}}; "-" is a check without tests."""

    def __init__(self, folder):
        self.folder = pathlib.Path(folder)

    def of(self, commit, check, test):
        """(kind, message), or None when main's result is not known."""
        if not commit:
            return None
        row = read_json(self.folder / (commit + ".json")).get(check, {}).get(test)
        return (row[0], row[1]) if isinstance(row, list) and len(row) == 2 else None

    def keep(self, commit, results):
        """`results` of a run of exactly this commit, added to what is known of it; the newest MAIN_KEPT commits stay."""
        path = self.folder / (commit + ".json")
        data = read_json(path)
        for check, tests in results.items():
            data.setdefault(check, {}).update({t: list(r) for t, r in tests.items()})
        write_json(path, data)
        for old in sorted(self.folder.glob("*.json"), key=lambda f: f.stat().st_mtime)[:-MAIN_KEPT]:
            old.unlink(missing_ok=True)


# The queue of units -----------------------------------------------------------------------------------------------------------------


class Pool:
    """The units of every suite of a run in one queue, `size` runners at a time. A runner takes its game's place itself (places.py), so a
    few more runners than places keep the next start ready."""

    def __init__(self, size):
        self.size = max(1, int(size))
        self.cond = threading.Condition()
        self.queue, self.count, self.workers, self.idle = [], 0, 0, 0

    def run(self, jobs):
        """Runs the jobs [(key, function)] and returns their results in the same order. The first exception is raised once all ended."""
        done = [None] * len(jobs)
        left = [len(jobs)]
        with self.cond:
            for i, (key, fn) in enumerate(jobs):
                self.count += 1
                heapq.heappush(self.queue, (key, self.count, i, fn, done, left))
            for _ in range(min(len(jobs) - self.idle, self.size - self.workers)):
                self.workers += 1
                threading.Thread(target=self.work, name="starts", daemon=True).start()
            self.cond.notify_all()
            while left[0]:
                self.cond.wait()
        for result in done:
            if isinstance(result, BaseException):
                raise result
        return done

    def work(self):
        while True:
            with self.cond:
                if not self.queue:
                    self.workers -= 1
                    return
                _, _, i, fn, done, left = heapq.heappop(self.queue)
            try:
                result = fn()
            except Exception as error:  # noqa: BLE001 - raised again in the thread that asked (run)
                result = error
            with self.cond:
                done[i] = result
                left[0] -= 1
                self.cond.notify_all()


# The early stop ---------------------------------------------------------------------------------------------------------------------


class EarlyStop:
    """Ends a run at its first certain new failure. `main_says(check, test)` -> (kind, message) or None, and is asked only for a test
    that failed twice; `stop(why)` ends what runs. `on` False: nothing is stopped (the long and final runs, --all-failures)."""

    def __init__(self, on, stop, main_says=None, say=print):
        self.on, self.stop, self.main_says, self.say = on, stop, main_says or (lambda check, test: None), say
        self.lock = threading.Lock()
        self.found = None           # (check, test, message) of the failure the run stopped at
        self.why = ""

    @property
    def stopped(self):
        return self.found is not None

    def certain(self, check, test, message):
        """A failure that nothing can take back: it was played twice, or it is a check that runs the same every time."""
        if not self.on or self.stopped:
            return False
        try:
            main = self.main_says(check, test)
        except Exception as error:  # noqa: BLE001 - what main did is not known: the failure stands as it is found
            self.say("gate.py: main's result of %s %s was not had: %s: %s" % (check, test, type(error).__name__, error))
            main = None
        if main is not None and main[0] not in ("pass", "unknown") and main[1].splitlines()[:1] == message.splitlines()[:1]:
            self.say("gate.py: %s %s fails the same way on main: the run goes on" % (check, test))
            return False
        with self.lock:
            if self.stopped:
                return False
            self.found = (check, test, message)
            self.why = "the run stops: %s%s failed (%s), which is new; nothing left to run can change the answer" % (
                check, "" if test == "-" else " " + test, (message.splitlines() or [""])[0][:200])
        self.say("gate.py: " + self.why)
        self.stop(self.why)
        return True
