"""pinned_downloads_test.py: what the builds fetch is pinned and checked (D-10).

python -X utf8 -I tools/gate/tests/pinned_downloads_test.py

- Every action a workflow or composite action uses (.github/workflows, .github/actions) is named by a 40-hex commit,
  not a tag or branch that can be moved.
- Every curl download is followed in its step by a SHA-256 check of the file it wrote (shasum -a 256 -c, sha256sum -c,
  or Get-FileHash), and every digest it is checked against is 64 hex digits; a git clone by tag checks the commit. Every
  tools/pinned_download.sh is given a *_SHA256 of the workflow's env, and every tools/fetch_commit.sh a commit the tree names.
- The workflows agree on LLVM_VERSION, its four LLVM_SHA256_* digests and RUST_TOOLCHAIN (an exact version), and every
  dtolnay/rust-toolchain step installs RUST_TOOLCHAIN. Those that name the DirectX Shader Compiler agree on it and its digest.
  tools/llvm_toolchain.py has a digest of what it keeps of that LLVM for each of the three systems.
- What a job finds in GitHub's cache is held against its pin as a download is (pinned_tools_test.py runs the scripts).
- tools/fetch_build_deps.sh pins a tree digest for each fetch and MoltenVK's archive SHA-256; its tree_digest agrees with
  the one computed here; run with a stand-in curl on a folder that lacks one dependency, it keeps an archive that unpacks
  to the pinned digest and refuses one that does not (nothing kept, no work folder left). With NEBULA_DOWNLOADS it keeps the
  archive, takes it from there without a download, and throws away one there that is not the pinned content.
Each rule is also run on a planted text or archive that breaks it, which it must refuse.
"""
import hashlib
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
FETCH = TREE / "tools" / "fetch_build_deps.sh"
SHA = re.compile(r"^[0-9a-f]{64}$")
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def workflow_texts():
    files = sorted((TREE / ".github" / "workflows").glob("*.yml")) + sorted((TREE / ".github" / "actions").glob("*/action.yml"))
    return {str(p.relative_to(TREE)).replace("\\", "/"): p.read_text(encoding="utf-8").replace("\r\n", "\n") for p in files}


def unpinned_actions(text):
    bad = []
    for m in re.finditer(r"^\s*(?:- )?uses: (\S+)", text, re.M):
        ref = m.group(1)
        if ref.startswith("./"):
            continue
        if not re.fullmatch(r"[\w.-]+/[\w.-]+(?:/[\w./-]+)?@[0-9a-f]{40}", ref):
            bad.append(ref)
    return bad


def unchecked_downloads(text):
    """Each curl -o FILE (bash) or curl.exe -o FILE (pwsh) with no SHA-256 check of FILE in the next eight lines."""
    lines = text.split("\n")
    bad = []
    for i, line in enumerate(lines):
        m = re.search(r"\bcurl(?:\.exe)? [^\n]*-o (\"[^\"]+\"|\S+)", line)
        if not m:
            continue
        name = m.group(1).strip('"').replace("$RUNNER_TEMP/", "").split("/")[-1]
        after = "\n".join(lines[i + 1:i + 9])
        checked = [l for l in after.split("\n") if re.search(r"shasum -a 256 -c|sha256sum -c|Get-FileHash", l) and name in l]
        if not checked:
            bad.append("%d: %s" % (i + 1, name))
    return bad


def bad_digests(text):
    return ["%s=%s" % (k, v) for k, v in re.findall(r"^\s*([A-Z0-9_]*SHA256[A-Z0-9_]*): *'?([^'\s]*)'?", text, re.M) if not SHA.match(v)]


def clones_unchecked(text):
    """A git clone by tag (-b) with no commit check after it."""
    lines = text.split("\n")
    return [str(i + 1) for i, line in enumerate(lines) if re.search(r"git clone [^\n]*-b ", line)
            and not re.search(r"rev-parse HEAD\) -ne \$env:\w+_COMMIT", "\n".join(lines[i + 1:i + 4]))]


def unpinned_scripts(text):
    """A pinned_download.sh or fetch_commit.sh whose digest or commit is not one the tree names."""
    joined = re.sub(r"\\\n\s*", " ", text)
    bad = [m.group(0)[:90] for m in re.finditer(r"sh tools/pinned_download\.sh [^\n]*", joined)
           if not re.search(r'pinned_download\.sh\s+"https://[^"]+"\s+"\$([A-Z_]+_SHA256)" ', m.group(0))]
    return bad + [m.group(0)[:90] for m in re.finditer(r"sh tools/fetch_commit\.sh [^\n]*", joined)
                  if not re.search(r'fetch_commit\.sh https://\S+\s+"\$\(tr -d \'\\r\\n\' < [^)]*(?:lumalink|nebula)\.commit"?\)" ', m.group(0))]


def stalling_downloads(text):
    """Each curl download of a script that does not try every error again, give up a connection that does not come and end a
    transfer that stalls."""
    joined = re.sub(r"\\\n\s*", " ", re.sub(r",\n\s*", ", ", text))
    bad = []
    for line in joined.split("\n"):
        words = " ".join(re.findall(r"[\w./$-]+", line))
        if line.lstrip().startswith("#") or not re.search(r"(?:^|\s)curl -fsSL(?:\s|$)", words) or "--max-time" in words:
            continue
        if not all(part in words for part in ("--retry-all-errors", "--connect-timeout", "--speed-limit", "--speed-time")):
            bad.append(line.strip()[:90])
    return bad


tools = sorted((TREE / "tools").glob("*.sh")) + sorted((TREE / "tools").glob("*.py"))
for path in tools:
    bad = stalling_downloads(path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n"))
    check(not bad, "%s: a download that can stall or fail on one error: %s" % (path.name, bad))
for planted in ('curl -fsSL --retry 3 "$1" -o "$work/a.tar.gz"', 'subprocess.run(["curl", "-fsSL", "--retry", "3", "-o", archive, URL], check=True)',
                'curl -fsSL --retry 3 --retry-all-errors --connect-timeout 30 -o x "$url"'):
    check(stalling_downloads(planted), "planted: %s is refused" % planted)


def env_value(text, name):
    m = re.search(r"^  %s: '?([^'\s]+)'?" % name, text, re.M)
    return m.group(1) if m else None


texts = workflow_texts()
for name, text in texts.items():
    check(not unpinned_actions(text), "%s: actions not pinned by commit: %s" % (name, unpinned_actions(text)))
    check(not unchecked_downloads(text), "%s: downloads with no SHA-256 check: %s" % (name, unchecked_downloads(text)))
    check(not bad_digests(text), "%s: digests that are not SHA-256: %s" % (name, bad_digests(text)))
    check(not clones_unchecked(text), "%s: clones by tag with no commit check at lines %s" % (name, clones_unchecked(text)))
    check(not unpinned_scripts(text), "%s: fetches with no pin: %s" % (name, unpinned_scripts(text)))
    for m in re.finditer(r"uses: dtolnay/rust-toolchain@\S+[^\n]*\n((?:\s+[^\n]*\n){1,3})", text):
        check("toolchain: ${{ env.RUST_TOOLCHAIN }}" in m.group(1), "%s: a rust-toolchain step without RUST_TOOLCHAIN" % name)
    if "rustup target add" in text:
        check('rustup toolchain install "$RUST_TOOLCHAIN"' in text, "%s: the runner's rustup takes no pinned toolchain" % name)
workflows = {n: t for n, t in texts.items() if n.startswith(".github/workflows/")}
for var in ("LLVM_VERSION", "LLVM_SHA256_WINDOWS", "LLVM_SHA256_LINUX", "LLVM_SHA256_MACOS", "LLVM_SHA256_SOURCE", "RUST_TOOLCHAIN"):
    values = {n: env_value(t, var) for n, t in workflows.items() if "LLVM_VERSION" in t}
    check(len(set(values.values())) == 1 and None not in values.values(), "the workflows agree on %s: %s" % (var, values))
for var in ("DXC_RELEASE", "DXC_ARCHIVE", "DXC_SHA256"):
    values = {n: env_value(t, var) for n, t in workflows.items() if "DXC_" in t}
    check(len(values) > 1 and len(set(values.values())) == 1 and None not in values.values(), "the workflows agree on %s: %s" % (var, values))
for var in ("NASM_VERSION", "NASM_SHA256"):
    values = {n: env_value(t, var) for n, t in workflows.items() if "actions/nasm" in t}
    check(len(values) > 1 and len(set(values.values())) == 1 and None not in values.values(), "the workflows agree on %s: %s" % (var, values))
check(re.fullmatch(r"\d+\.\d+\.\d+", env_value(workflows[".github/workflows/release.yml"], "RUST_TOOLCHAIN") or "") is not None,
      "RUST_TOOLCHAIN is an exact version")
sys.path.insert(0, str(TREE / "tools"))
import llvm_toolchain  # noqa: E402
LLVM = env_value(workflows[".github/workflows/release.yml"], "LLVM_VERSION")
check(all(SHA.match(llvm_toolchain.PINS.get((LLVM, system), "")) for system in ("windows", "linux", "macos")),
      "tools/llvm_toolchain.py has LLVM %s's three digests" % LLVM)
for name, text in workflows.items():
    if "uses: ./.github/actions/llvm" in text:
        check(all(env_value(text, "LLVM_SHA256_" + system) for system in ("WINDOWS", "LINUX", "MACOS")), "%s names the archives' SHA-256" % name)

# The rules refuse planted texts.
release = workflows[".github/workflows/release.yml"]
check(unpinned_actions(release.replace("actions/checkout@3d3c42e5aac5ba805825da76410c181273ba90b1", "actions/checkout@v7", 1)),
      "planted: an action by tag is refused")
dropped = re.sub(r"\n\s*echo \"\$LLVM_SHA256_SOURCE  \$RUNNER_TEMP/llvm-project\.tar\.xz\" \| shasum -a 256 -c -", "", release, count=1)
check(unpinned_scripts(release.replace('"$APPIMAGETOOL_SHA256" "$RUNNER_TEMP/appimagetool"', '"$(curl -s https://x.test/sum)" "$RUNNER_TEMP/appimagetool"', 1)),
      "planted: a fetch with a digest from the network is refused")
check(unpinned_scripts(release.replace('"$(tr -d \'\\r\\n\' < tools/lumacore/lumalink.commit)"', "main", 1)), "planted: a repository fetched by its branch is refused")
check(dropped != release and unchecked_downloads(dropped), "planted: an LLVM download with its check taken away is refused")
check(bad_digests(release.replace("LLVM_SHA256_LINUX: c5ac", "LLVM_SHA256_LINUX: zz", 1)), "planted: a digest that is not SHA-256 is refused")
action = texts[".github/actions/start-check-windows/action.yml"]
check(clones_unchecked(re.sub(r"\n[^\n]*rev-parse HEAD[^\n]*", "", action)), "planted: a clone by tag without its commit check is refused")

# tools/fetch_build_deps.sh
script = FETCH.read_text(encoding="utf-8")
calls = re.findall(r'^\s*fetch "\$github/(?:[^\n]*\\\n)*[^\n]*', script, re.M)
check(len(calls) == 10, "fetch_build_deps.sh has its 10 fetches: %d" % len(calls))
for call in calls:
    check(re.search(r"\b[0-9a-f]{64}\s*$", call) is not None, "a fetch with no pinned digest: %s" % call[:90])
check(re.search(r"^MOLTENVK_SHA256=[0-9a-f]{64}$", script, re.M) is not None, "MoltenVK's archive is pinned")


def tree_digest(folder):
    """The digest fetch_build_deps.sh computes, from its rule: SHA-256 of the sorted '<sha256> ./<path>' lines."""
    lines = []
    for path in sorted(folder.rglob("*")):
        rel = "./" + path.relative_to(folder).as_posix()
        if path.is_symlink():
            lines.append("link %s %s" % (rel, os.readlink(path)))
        elif path.is_file():
            lines.append("%s %s" % (hashlib.sha256(path.read_bytes()).hexdigest(), rel))
    data = "".join(line + "\n" for line in sorted(lines, key=lambda s: s.encode())).encode()
    return hashlib.sha256(data).hexdigest()


def bash():
    for candidate in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(candidate).is_file():
            return candidate
    return shutil.which("bash")


def tarball(files):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w:gz") as archive:
        for name, body in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(body)
            archive.addfile(info, io.BytesIO(body))
    return data.getvalue()


VOLK = "volk-vulkan-sdk-1.4.350.1"
with tempfile.TemporaryDirectory() as root:
    root = pathlib.Path(root)
    sample = root / "sample"
    (sample / "src" / "deep").mkdir(parents=True)
    (sample / "README.md").write_bytes(b"volk\n")
    (sample / "src" / "deep" / "volk.h").write_bytes(b"#pragma once\r\nint x;\n")
    (sample / "a b.txt").write_bytes(b"spaced name\n")
    done = subprocess.run([bash(), str(FETCH), "--digest", str(sample)], capture_output=True, text=True)
    check(done.returncode == 0 and done.stdout.strip() == tree_digest(sample),
          "fetch_build_deps.sh --digest is the rule's digest: %r %r" % (done.stdout.strip(), tree_digest(sample)))
    good = tarball({VOLK + "/README.md": b"volk\n", VOLK + "/src/deep/volk.h": b"#pragma once\r\nint x;\n", VOLK + "/a b.txt": b"spaced name\n"})
    planted = tarball({VOLK + "/README.md": b"volk\n", VOLK + "/src/deep/volk.h": b"#pragma once\r\nint y;\n", VOLK + "/a b.txt": b"spaced name\n"})
    pin = re.search(r'"volk-\$VULKAN_SDK" "volk-\$VULKAN_SDK" \\\n\s*([0-9a-f]{64})', script)
    check(pin is not None, "volk's pin is found")
    copy = root / "fetch_build_deps.sh"
    copy.write_text(script.replace(pin.group(1), tree_digest(sample)) if pin else script, encoding="utf-8", newline="\n")
    # A folder name of its own: the guard below must never take the real curl (a download) for the stand-in.
    bin_dir = root / ("stand-in-curl-" + os.urandom(6).hex())
    bin_dir.mkdir()
    (bin_dir / "curl").write_text('#!/bin/sh\nwhile [ $# -gt 0 ]; do [ "$1" = -o ] && { cp "$ARCHIVE" "$2"; exit 0; }; shift; done; exit 1\n',
                                  encoding="utf-8", newline="\n")
    (bin_dir / "curl").chmod(0o755)
    # (the archive the network gives, whether the run goes well, the archive NEBULA_DOWNLOADS holds before)
    keeps = root / "downloads"
    pinned = keeps / (tree_digest(sample) + ".tar.gz")
    for case, body, keep, held in (("matching", good, True, None), ("planted", planted, False, None), ("kept", b"no network", True, good),
                                   ("kept and planted", good, True, planted), ("kept and broken", good, True, b"half an archive"),
                                   ("both planted", planted, False, planted)):
        shutil.rmtree(keeps, ignore_errors=True)
        keeps.mkdir()
        if held is not None:
            pinned.write_bytes(held)
        deps = root / ("deps-" + case)
        for folder in ("SDL3-3.4.18", "Vulkan-Headers-vulkan-sdk-1.4.350.1", "VulkanMemoryAllocator-v3.4.0", "glslang-src",
                       "glslang-src/External/spirv-tools", "glslang-src/External/spirv-tools/external/spirv-headers"):
            (deps / folder).mkdir(parents=True, exist_ok=True)
            (deps / folder / "kept.txt").write_bytes(b"there already\n")
        archive = root / (case + ".tar.gz")
        archive.write_bytes(body)
        # Git Bash puts its own folders (with a curl) first at its start: the stand-in is put first in the script itself.
        env = dict(os.environ, ARCHIVE=archive.as_posix(), STAND_IN=str(bin_dir), NEBULA_DOWNLOADS=keeps.as_posix())
        guard = ('PATH="$(cygpath -u "$STAND_IN" 2>/dev/null || echo "$STAND_IN"):$PATH"; '
                 'case "$(command -v curl)" in */%s/curl) ;; *) echo "the stand-in curl is not the one found"; exit 99 ;; esac; ' % bin_dir.name)
        done = subprocess.run([bash(), "-c", guard + 'sh "$0" "$1"', copy.as_posix(), deps.as_posix()], env=env, capture_output=True, text=True)
        left = [p.name for p in deps.iterdir() if p.name.startswith(".fetch")]
        if keep:
            check(done.returncode == 0 and (deps / VOLK / "src" / "deep" / "volk.h").is_file() and not left,
                  "%s: an archive of the pinned digest is kept: %d %s" % (case, done.returncode, (done.stdout + done.stderr)[-300:]))
            check(pinned.is_file() and pinned.read_bytes() == good, "%s: NEBULA_DOWNLOADS holds the pinned archive after it" % case)
            check(("fetching" in done.stdout) == (held != good), "%s: fetched only when the kept one is not right: %s" % (case, done.stdout[-200:]))
        else:
            check(done.returncode == 1 and not (deps / VOLK).exists() and not left and "not the pinned" in done.stderr,
                  "%s: an archive of another digest is refused, nothing kept: %d %s %s" % (case, done.returncode, left, done.stderr[-300:]))
            check(not pinned.exists(), "%s: NEBULA_DOWNLOADS holds no archive of another digest" % case)

if failures:
    print("pinned_downloads_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("pinned_downloads_test.py: pass (11 planted faults refused)")
