"""The findings and the coverage as one JSON file: what each probe attacks, what it said of the base and what it says now, and each finding with its probes.

    inventory.py --findings FINDINGS.md --verdicts findings.tsv --base BASE.json --now NOW.json --out INVENTORY.json

BASE and NOW are two `prove.py --json` files. A finding is mended when each probe it names is right in NOW. One that no probe can decide has its state, with
the reason, in findings.tsv (`id  state  seen_on  note`), which also overrules: a finding whose probes are right only because its program is gone, say."""
import argparse
import collections
import csv
import json
import pathlib
import re
import sys

WRONG = ("FALSE SUCCESS", "FALSE FAILURE", "MOVED")


def named(text, ids):
    """The probes a finding's text names in `...`: whole, without their first word (`look.no-result`), or a group (`gate.results.*`)."""
    out = set()
    for start in re.findall(r"--only ([a-z][\w.-]*[\w-])", text):
        out |= {i for i in ids if i.startswith(start)}
    for word in re.findall(r"`([a-z][\w.*-]+)`", text):
        if word.endswith("*"):
            out |= {i for i in ids if i.startswith(word[:-1])}
        else:
            out |= {i for i in ids if i == word or (("." in word) and i.endswith("." + word))}
    return sorted(out)


def findings_of(text, ids):
    """{id: {owner, class, title, probes}}: a finding starts at its own `A4-NN, class: title`; one that goes back to an earlier one adds its probes."""
    owner, at, out = "", None, collections.OrderedDict()
    for line in text.splitlines():
        if line.startswith("## "):
            at = None
        if re.match(r"##+ (?:\w+, )?[Tt]o ", line):
            owner = " and ".join(dict.fromkeys(re.findall(r"Agent \d", line))) or owner
        m = re.match(r"(?:### |\*\*)A4-(\d+)(?:, (defect|gap|policy)([^:]*)|, the [^:*]*)?(?::|$|, proven\**) ?(.*)", line)
        if m:
            at = "A4-%02d" % int(m.group(1))
            if at not in out:
                title = re.split(r"\*\*", m.group(4))[0].strip()
                out[at] = {"id": at, "to": owner, "class": m.group(2) or "note", "title": title or line.strip("#* "), "probes": set()}
        elif line.startswith(("**Two ", "**Please", "**Mended", "**24 of", "Still open")):
            at = None
        if at:
            out[at]["probes"] |= set(named(line, ids))
    return out


def inventory(text, verdicts, base, now):
    before, after = ({r["id"]: r for r in d["results"]} for d in (base, now))
    found = findings_of(text, list(after))
    unknown = sorted(set(verdicts) - set(found))
    if unknown:
        raise SystemExit("findings.tsv names what FINDINGS.md does not have: %s" % ", ".join(unknown))
    for key, row in found.items():
        row["probes"] = sorted(row["probes"])
        wrong = [p for p in row["probes"] if after[p]["outcome"] in WRONG]
        said = verdicts.get(key)
        if not row["probes"] and not said:
            raise SystemExit("%s has no probe and no line in findings.tsv: nothing says whether it is mended" % key)
        row["state"] = said["state"] if said else "open" if wrong else "mended"
        row["still_wrong"], row["seen_on"], row["note"] = wrong, (said or {}).get("seen_on", ""), (said or {}).get("note", "")
    of = collections.defaultdict(list)
    for row in found.values():
        for p in row["probes"]:
            of[p].append(row["id"])
    probes = [{"id": i, "area": i.split(".")[0], "control": r["kind"], "attacks": r["method"], "what": r["what"], "base": before.get(i, {}).get("outcome", "NOT RUN"),
               "now": r["outcome"], "now_says": r["detail"][:200], "findings": of.get(i, [])} for i, r in after.items()]
    areas = {}
    for p in probes:
        a = areas.setdefault(p["area"], {"probes": 0, "base": collections.Counter(), "now": collections.Counter()})
        a["probes"] += 1
        a["base"][p["base"]] += 1
        a["now"][p["now"]] += 1
    return {"schema": "nebula-verification-inventory/1", "base": {k: base[k] for k in ("commit", "dirty", "counts")}, "now": {k: now[k] for k in ("commit", "dirty", "counts")},
            "areas": areas, "findings": list(found.values()), "probes": probes}


def scrubbed(text):
    """Without the folder of this computer's user, in either kind of slash and also where the words were cut in the middle of it."""
    return re.sub(r"(?i)[a-z]:[\\/]+users(?:[\\/]+[^\\/\"'\s]*){0,4}", "TEMP", text)


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    for name in ("findings", "verdicts", "base", "now", "out"):
        p.add_argument("--" + name, required=True)
    a = p.parse_args()
    read = lambda f: pathlib.Path(f).read_text(encoding="utf-8")
    verdicts = {r["id"]: r for r in csv.DictReader(read(a.verdicts).splitlines(), delimiter="\t")}
    made = inventory(read(a.findings), verdicts, json.loads(read(a.base)), json.loads(read(a.now)))
    # Nothing of this computer's user is written: a probe's words may hold its folder.
    text = scrubbed(json.dumps(made, indent=1))
    pathlib.Path(a.out).write_text(text + "\n", encoding="utf-8", newline="\n")
    states = collections.Counter("%s %s" % (f["class"], f["state"]) for f in made["findings"])
    print("%d findings (%s), %d probes" % (len(made["findings"]), ", ".join("%d %s" % (n, k) for k, n in sorted(states.items())), len(made["probes"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
