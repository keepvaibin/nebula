"""hosts.py: a job on another machine: how it is started, found again by its token, and ended.

A connection that ends says nothing of the job it started. Each remote job carries its run's token in its environment and its command line, so
`state` can ask the machine itself: `running`, `gone`, or `unknown` when it does not answer. Only `gone` lets a lock go.
"""
import base64
import json
import os
import shlex
import socket
import subprocess

SSH = "C:/Windows/System32/OpenSSH/ssh.exe"
OPTIONS = ("-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=10", "-o", "ServerAliveCountMax=3")
# The machines by name and how each is driven. Who logs in where is this PC's own, never the repository's: each
# address is the name itself (an ssh alias of ~/.ssh/config) unless the local file (NEBULA_FLEET_HOSTS, or
# ~/.nebula-fleet/hosts.json: {"macos": {"address": "user@name", "also": ["fixed address", ...]}, ...}) gives one.
# The Mac's name is found by multicast, which fails now and then: its fixed addresses ("also") come after it, held to
# the same host key.
HOSTS = {
    "linux": {"address": "linux", "shell": "sh"},
    "macos": {"address": "macos", "shell": "sh", "before": 'export PATH="/opt/homebrew/bin:$HOME/.cargo/bin:$PATH"; '},
    "icarus": {"address": "icarus", "shell": "powershell", "options": ("-o", "ProxyJump=none")},
}


def _local(path=None):
    """The local file's addresses over HOSTS' names; a missing file leaves the names, a broken one is an error."""
    path = path or os.environ.get("NEBULA_FLEET_HOSTS") or os.path.join(os.path.expanduser("~"), ".nebula-fleet", "hosts.json")
    if not os.path.isfile(path):
        return
    with open(path, encoding="utf-8") as f:
        mine = json.load(f)
    for host, spec in mine.items():
        if host not in HOSTS or not isinstance(spec, dict) or not isinstance(spec.get("address", ""), str):
            raise ValueError("%s: %r is no host of hosts.py, or its address is no text" % (path, host))
        if "address" in spec:
            HOSTS[host]["address"] = spec["address"]
        if "also" in spec:
            HOSTS[host]["also"] = tuple(spec["also"])


_local()
HOSTS["ipad"] = HOSTS["macos"]


_found = {}


def address(host, connect=socket.create_connection):
    """(user@address, extra options): the first of the machine's addresses that answers, the first one when none does."""
    spec = HOSTS[host]
    if not spec.get("also"):
        return spec["address"], ()
    if host not in _found:
        user, _, name = spec["address"].rpartition("@")
        for at in (name, *spec["also"]):
            try:
                connect((at, 22), timeout=2.0).close()
            except OSError:
                continue
            _found[host] = ((user + "@" if user else "") + at, () if at == name else ("-o", "HostKeyAlias=" + name.lower()))
            break
        else:
            return spec["address"], ()
    return _found[host]


def ssh(host, remote):
    at, extra = address(host)
    return [SSH, *OPTIONS, *HOSTS[host].get("options", ()), *extra, at, remote]


def powershell(script):
    text = "$ProgressPreference='SilentlyContinue'\n" + script
    return "powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -OutputFormat Text -EncodedCommand " + \
        base64.b64encode(text.encode("utf-16-le")).decode("ascii")


def command(host, token, what):
    """The ssh command that runs the shell text `what` there under the run's token."""
    spec = HOSTS[host]
    if spec["shell"] == "powershell":
        # PowerShell ends with 0 after a program that is not there or a command that failed: each of these is an end with 1 here.
        script = ("$env:NEBULA_FLEET_TOKEN='%s'\n$ErrorActionPreference='Stop'\ntry {\n%s\n} catch "
                  "{ [Console]::Error.WriteLine($_); exit 1 }\nif ($null -ne $LASTEXITCODE) { exit $LASTEXITCODE }\nexit 0" % (token, what))
        inner = base64.b64encode(("$ProgressPreference='SilentlyContinue'\n" + script).encode("utf-16-le")).decode("ascii")
        return ssh(host, "cmd /d /c \"set NEBULA_FLEET_TOKEN=%s&& powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass "
                         "-OutputFormat Text -EncodedCommand %s\"" % (token, inner))
    inner = "export NEBULA_FLEET_TOKEN=%s; %s%s\nexit $?" % (token, spec.get("before", ""), what)
    return ssh(host, "bash -lc " + shlex.quote(inner))


# The token reaches these scripts in two halves, so that the script that looks does not find itself.
_FIND_SH = r"""a=%s; b=%s; t="$a$b"
if [ -d /proc/self ]; then p=$(grep -lsF "NEBULA_FLEET_TOKEN=$t" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3)
else p=$(ps -axEww -o pid=,command= | grep -F "NEBULA_FLEET_TOKEN=$t" | grep -v grep | awk '{print $1}'); fi
p="$p $(pgrep -f "$t")"; out=""
for i in $p; do [ "$i" != "$$" ] && kill -0 "$i" 2>/dev/null && out="$out $i"; done
"""
_FIND_PS = r"""$t='%s'+'%s'
$all=Get-CimInstance Win32_Process
$at=@($all | Where-Object { $_.CommandLine -and $_.CommandLine.Contains($t) -and $_.ProcessId -ne $PID })
$out=@(); while($at.Count){ $out+=$at; $ids=$at.ProcessId; $at=@($all | Where-Object { $ids -contains $_.ParentProcessId -and $out.ProcessId -notcontains $_.ProcessId }) }
"""


def _ask(host, token, tail_sh, tail_ps, run, timeout):
    half = len(token) // 2
    if HOSTS[host]["shell"] == "powershell":
        args = ssh(host, powershell(_FIND_PS % (token[:half], token[half:]) + tail_ps))
        given = None
    else:
        args = ssh(host, "bash -s")
        given = _FIND_SH % (token[:half], token[half:]) + tail_sh
    try:
        # As bytes: text would reach a Unix shell with Windows line ends.
        r = run(args, input=given and given.encode(), capture_output=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return None
    return r.stdout.decode("utf-8", errors="replace") if r.returncode == 0 else None


def state(host, token, run=subprocess.run, timeout=None):
    # Windows lists its processes slowly while it compiles with every core: 40 s was not always enough on Icarus.
    timeout = timeout or (100 if HOSTS[host]["shell"] == "powershell" else 30)
    out = _ask(host, token, 'echo "FLEET:$(echo $out | wc -w)"\n', '"FLEET:$($out.Count)"\n', run, timeout)
    for line in (out or "").splitlines():
        if line.startswith("FLEET:") and line[6:].strip().isdigit():
            return "running" if int(line[6:]) else "gone"
    return "unknown"


def end(host, token, run=subprocess.run, timeout=60):
    """Ends the run's own processes there, then asks again."""
    _ask(host, token, 'for i in $out; do kill -TERM $i; done; sleep 2; for i in $out; do kill -KILL $i 2>/dev/null; done; echo done\n',
         '$out | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }; "done"\n', run, timeout)
    return state(host, token, run)
