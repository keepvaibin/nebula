#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The phone sign-in, the QR code and the Linux/Android HTTPS client end to end, on this computer alone.

    python -X utf8 -I tools/retro_phone_test.py <galaxy_retro_achievements_tests program>

Needs node (the page's script runs in it with a stand-in document). The QR codes are read back with OpenCV and NumPy, and a computer
without them (GitHub's runners) says so and does the rest. A CTest test: galaxy_retro_phone_tests.
"""
import pathlib
import socket
import ssl
import subprocess
import sys
import threading

CERTS = pathlib.Path(__file__).resolve().parent.parent / "tests" / "mods" / "net" / "mods" / "net-http" / "certs"

BROWSER = r"""
const vm = require("vm");
const url = new URL(process.argv[1]);
const base = url.origin;
(async () => {
  const home = await (await fetch(base + "/")).text();
  const script = await (await fetch(base + "/page.js")).text();
  if (!home.includes('src="/page.js"')) throw new Error("the page does not load its script");
  const elements = {};
  const element = (id) => elements[id] || (elements[id] = { id, textContent: id.toUpperCase(), value: "", hidden: false,
    addEventListener(kind, run) { this["on" + kind] = run; } });
  let sent = null, cleared = false, answered;
  const done = new Promise((resolve) => { answered = resolve; });
  const said = element("said");
  Object.defineProperty(said, "textContent", { set(text) { this.text = text; answered(text); }, get() { return this.text; } });
  const context = {
    document: { getElementById: element }, location: { hash: url.hash, pathname: "/" },
    history: { replaceState() { cleared = true; } }, crypto: require("crypto").webcrypto,
    TextEncoder, URLSearchParams, Uint8Array, BigInt, Math, Number, atob,
    fetch: (path, options) => { sent = Buffer.from(options.body); return fetch(base + path, options); },
  };
  vm.runInNewContext(script, context);
  if (!cleared) throw new Error("the key stays in the address bar");
  element("user").value = "Tester";
  element("password").value = "correct horse éß";
  element("form").onsubmit({ preventDefault() {} });
  const text = await done;
  if (sent.includes("Tester") || sent.includes("correct horse")) throw new Error("sent in the clear");
  if (element("password").value !== "") throw new Error("the password stays on the page");
  console.log(text);
})().catch((error) => { console.error(error.message); process.exit(1); });
"""


def phone(program):
    server = subprocess.Popen([program, "--serve"], stdout=subprocess.PIPE, text=True, encoding="utf-8")
    try:
        url = server.stdout.readline().strip()
        assert url.startswith("http://127.0.0.1:") and "#k=" in url, url
        browser = subprocess.run(["node", "-e", BROWSER, url], capture_output=True, text=True, encoding="utf-8", timeout=60)
        assert browser.returncode == 0, browser.stderr
        assert browser.stdout.strip() == "SENT", browser.stdout
        rest = server.communicate(timeout=60)[0]
        assert server.returncode == 0 and rest.strip() == "got Tester|correct horse éß", (server.returncode, rest)
    finally:
        if server.poll() is None:
            server.kill()
    print("phone page: passed")


def qr(program):
    try:
        import cv2
        import numpy
    except ImportError as missing:
        print(f"QR code: not read back on this computer ({missing})")
        return
    detector = cv2.QRCodeDetector()
    texts = ["a", "http://192.168.1.20:51234/#k=" + "Ab1-_" * 8 + "xyz"]
    texts += ["x" * n for n in (14, 15, 26, 27, 42, 43, 62, 63, 84, 85, 106)]
    for text in texts:
        rows = subprocess.run([program, "--qr", text], capture_output=True, text=True, check=True).stdout.split()
        modules = numpy.array([[0 if c == "1" else 255 for c in row] for row in rows], dtype=numpy.uint8)
        picture = numpy.pad(modules, 4, constant_values=255).repeat(8, 0).repeat(8, 1)
        read = detector.detectAndDecode(picture)[0]
        assert read == text, (len(text), len(rows), read)
    print(f"QR code: {len(texts)} read back")


def tls(program):
    """retro_achievements_net_bssl.cpp against servers here: the right name, another name, an unknown root, cut off."""
    good = b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"
    chunked = b"HTTP/1.1 401 No\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nhel\r\n2\r\nlo\r\n0\r\n\r\n"
    cut = b"HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nhello"
    cases = [("server", good, "200 hello"), ("server", chunked, "401 hello"), ("server", cut, "0"),
             ("wrong", good, "0"), ("stranger", good, "0")]
    for name, answer, want in cases:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(CERTS / f"{name}.pem", CERTS / f"{name}.key")
        listener = socket.create_server(("127.0.0.1", 0))
        seen = []

        def serve():
            try:
                with context.wrap_socket(listener.accept()[0], server_side=True) as peer:
                    seen.append(peer.recv(4096))
                    peer.sendall(answer)
                    peer.unwrap()
            except OSError:
                pass

        thread = threading.Thread(target=serve, daemon=True)
        thread.start()
        port = listener.getsockname()[1]
        run = subprocess.run([program, "--tls", str(port), str(CERTS / "root.pem")], capture_output=True, text=True, timeout=30)
        thread.join(5)
        listener.close()
        assert run.stdout.strip() == want, (name, want, run.stdout)
        if want != "0":
            assert seen and seen[0].startswith(b"POST /dorequest.php HTTP/1.1\r\n") and b"User-Agent: Nebula/test" in seen[0], seen
        if name != "server":
            assert not seen or not seen[0], "a request left for a server that was not trusted"
    print(f"HTTPS client: {len(cases)} cases passed")


if __name__ == "__main__":
    phone(sys.argv[1])
    qr(sys.argv[1])
    tls(sys.argv[1])
