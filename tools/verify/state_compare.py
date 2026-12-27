"""svc.state's proof: in one run of a state test, the steps played after a restore are the steps played after the
capture, bit for bit (the step hash of every live actor, `hash on`).

    python -I tools/verify/state_compare.py <run's facts or log file> [--steps N]

Reads the facts state.capture, state.restore and hash.step in their order. For each restore, the N hashes after it must
equal the N hashes after the capture of the same state. Exits 1 and names the first step that differs.
"""
import argparse
import json
import re
import sys

FACT = re.compile(r'"(state\.capture|state\.restore|hash\.step)"|\b(state\.capture|state\.restore|hash\.step)\b')


def facts(path):
    """(name, value) for the three facts, in the file's order: JSON lines {"fact","value"} or log lines `name {json}`."""
    out = []
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            found = FACT.search(line)
            if not found:
                continue
            name = found.group(1) or found.group(2)
            value = None
            try:
                entry = json.loads(line)
                value = entry.get("value", entry.get("is"))
            except ValueError:
                at = line.find("{", found.end())
                if at >= 0:
                    try:
                        value = json.JSONDecoder().raw_decode(line[at:])[0]
                    except ValueError:
                        pass
            if isinstance(value, dict):
                out.append((name, value))
    return out


def compare(entries, steps):
    captured = {}  # state -> index of its capture
    rounds = []
    for i, (name, value) in enumerate(entries):
        if name == "state.capture" and value.get("why") == 0:
            captured[value["state"]] = i
        elif name == "state.restore" and value.get("why") == 0:
            if value["state"] not in captured:
                return "a restore of a state never captured", 0
            rounds.append((captured[value["state"]], i))
    if not rounds:
        return "no restore in the run", 0

    def after(start, count):
        hashes = []
        for name, value in entries[start + 1:]:
            if name == "hash.step":
                hashes.append((value["h"], value["actors"]))
                if len(hashes) == count:
                    break
            elif name == "state.restore":
                break
        return hashes

    compared = 0
    for number, (capture, restore) in enumerate(rounds, 1):
        first = after(capture, steps)
        again = after(restore, steps)
        length = min(len(first), len(again))
        if length < steps:
            return "round %d: only %d of %d steps to compare" % (number, length, steps), compared
        for step, (a, b) in enumerate(zip(first, again), 1):
            if a != b:
                return "round %d, step %d after: captured run %s (%s actors), restored run %s (%s actors)" % (
                    number, step, a[0], a[1], b[0], b[1]), compared
        compared += length
    return None, compared


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("file")
    parser.add_argument("--steps", type=int, default=120)
    args = parser.parse_args()
    entries = facts(args.file)
    said, compared = compare(entries, args.steps)
    if said:
        print("DIFFERENT: " + said)
        return 1
    print("ALIKE: %d steps after restores equal the steps after their capture" % compared)
    return 0


if __name__ == "__main__":
    sys.exit(main())
