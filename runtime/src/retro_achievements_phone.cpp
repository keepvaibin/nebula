// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_phone.h"

#include <algorithm>
#include <cstring>

namespace galaxy::retro {
namespace {

constexpr std::string_view kAad = "nebula-phone-1";

// ChaCha20-Poly1305 (RFC 8439) as retro_achievements_crypto.cpp has it; the tests run this text against it.
constexpr std::string_view kScript = R"JS("use strict";
(function () {
  function le32(b, i) { return (b[i] | b[i + 1] << 8 | b[i + 2] << 16 | b[i + 3] << 24) >>> 0; }
  function turn(v, by) { return (v << by | v >>> (32 - by)) >>> 0; }
  function quarter(x, a, b, c, d) {
    x[a] = (x[a] + x[b]) >>> 0; x[d] = turn(x[d] ^ x[a], 16);
    x[c] = (x[c] + x[d]) >>> 0; x[b] = turn(x[b] ^ x[c], 12);
    x[a] = (x[a] + x[b]) >>> 0; x[d] = turn(x[d] ^ x[a], 8);
    x[c] = (x[c] + x[d]) >>> 0; x[b] = turn(x[b] ^ x[c], 7);
  }
  function block(key, counter, nonce) {
    var start = [0x61707865, 0x3320646e, 0x79622d32, 0x6b206574], i;
    for (i = 0; i < 8; i++) start.push(le32(key, 4 * i));
    start.push(counter >>> 0);
    for (i = 0; i < 3; i++) start.push(le32(nonce, 4 * i));
    var x = start.slice();
    for (i = 0; i < 10; i++) {
      quarter(x, 0, 4, 8, 12); quarter(x, 1, 5, 9, 13); quarter(x, 2, 6, 10, 14); quarter(x, 3, 7, 11, 15);
      quarter(x, 0, 5, 10, 15); quarter(x, 1, 6, 11, 12); quarter(x, 2, 7, 8, 13); quarter(x, 3, 4, 9, 14);
    }
    var out = new Uint8Array(64);
    for (i = 0; i < 16; i++) {
      var v = (x[i] + start[i]) >>> 0;
      out[4 * i] = v; out[4 * i + 1] = v >>> 8; out[4 * i + 2] = v >>> 16; out[4 * i + 3] = v >>> 24;
    }
    return out;
  }
  function number(bytes) {
    var v = 0n;
    for (var i = bytes.length - 1; i >= 0; i--) v = v << 8n | BigInt(bytes[i]);
    return v;
  }
  function poly1305(key, message) {
    var r = number(key.subarray(0, 16)) & 0x0ffffffc0ffffffc0ffffffc0fffffffn;
    var h = 0n, p = (1n << 130n) - 5n;
    for (var at = 0; at < message.length; at += 16) {
      h = (h + number(message.subarray(at, at + 16)) + (1n << 128n)) * r % p;
    }
    h += number(key.subarray(16, 32));
    var tag = new Uint8Array(16);
    for (var i = 0; i < 16; i++) { tag[i] = Number(h & 255n); h >>= 8n; }
    return tag;
  }
  function seal(key, nonce, aad, plain) {
    var cipher = new Uint8Array(plain.length), pad, i;
    for (i = 0; i < plain.length; i++) {
      if (i % 64 === 0) pad = block(key, 1 + i / 64, nonce);
      cipher[i] = plain[i] ^ pad[i % 64];
    }
    var head = Math.ceil(aad.length / 16) * 16, body = Math.ceil(cipher.length / 16) * 16;
    var mac = new Uint8Array(head + body + 16);
    mac.set(aad, 0); mac.set(cipher, head);
    var lengths = [aad.length, cipher.length];
    for (i = 0; i < 2; i++) {
      for (var b = 0, v = lengths[i]; b < 8; b++, v = Math.floor(v / 256)) mac[head + body + 8 * i + b] = v % 256;
    }
    var out = new Uint8Array(cipher.length + 16);
    out.set(cipher, 0); out.set(poly1305(block(key, 0, nonce), mac), cipher.length);
    return out;
  }
  function fromBase64url(text) {
    var raw = atob(text.replace(/-/g, "+").replace(/_/g, "/"));
    var out = new Uint8Array(raw.length);
    for (var i = 0; i < raw.length; i++) out[i] = raw.charCodeAt(i);
    return out;
  }
  if (typeof module !== "undefined") { module.exports = { seal: seal, fromBase64url: fromBase64url }; return; }

  var form = document.getElementById("form"), said = document.getElementById("said");
  var key = null;
  try { key = fromBase64url(new URLSearchParams(location.hash.slice(1)).get("k")); } catch (e) { key = null; }
  history.replaceState(null, "", location.pathname);
  function say(id) { said.textContent = document.getElementById(id).textContent; }
  if (!key || key.length !== 32) { say("expired"); form.hidden = true; return; }
  form.addEventListener("submit", function (event) {
    event.preventDefault();
    var user = document.getElementById("user").value, password = document.getElementById("password");
    var encode = new TextEncoder();
    var nonce = crypto.getRandomValues(new Uint8Array(12));
    var sealed = seal(key, nonce, encode.encode("nebula-phone-1"), encode.encode(user + "\n" + password.value));
    var body = new Uint8Array(12 + sealed.length);
    body.set(nonce, 0); body.set(sealed, 12);
    password.value = "";
    fetch("/signin", { method: "POST", body: body, headers: { "Content-Type": "application/octet-stream" } })
      .then(function (answer) {
        if (answer.ok) { say("sent"); form.hidden = true; } else { say(answer.status === 410 ? "expired" : "failed"); }
      }, function () { say("failed"); });
  });
}());
)JS";

std::string escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

std::string page(const PhoneTexts& t) {
    std::string out = "<!doctype html><html lang=\"" + escaped(t.language) +
                      "\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                      "<title>" + escaped(t.title) + "</title><link rel=\"stylesheet\" href=\"/page.css\"></head><body><main><h1>" +
                      escaped(t.title) + "</h1><p>" + escaped(t.intro) + "</p><form id=\"form\" autocomplete=\"off\">";
    out += "<label>" + escaped(t.user) + "<input id=\"user\" maxlength=\"64\" required autocapitalize=\"none\" autocorrect=\"off\" spellcheck=\"false\"></label>";
    out += "<label>" + escaped(t.password) + "<input id=\"password\" type=\"password\" maxlength=\"128\" required></label>";
    out += "<button>" + escaped(t.button) + "</button></form><p id=\"said\" role=\"status\"></p>";
    out += "<p class=\"small\">" + escaped(t.warning) + "</p>";
    out += "<template></template><div hidden><span id=\"sent\">" + escaped(t.sent) + "</span><span id=\"failed\">" +
           escaped(t.failed) + "</span><span id=\"expired\">" + escaped(t.expired) + "</span></div>";
    out += "</main><script src=\"/page.js\"></script></body></html>";
    return out;
}

constexpr std::string_view kStyle =
    "body{font:16px system-ui,sans-serif;margin:0;background:#10131c;color:#eef}main{max-width:22em;margin:0 auto;padding:1em}"
    "label{display:block;margin:.8em 0}input,button{display:block;box-sizing:border-box;width:100%;font:inherit;padding:.6em;"
    "margin-top:.3em;border-radius:.5em;border:1px solid #567}button{background:#3a5bd9;color:#fff}.small{font-size:.85em;opacity:.8}";

std::string answer(std::string_view status, std::string_view type, std::string_view body) {
    std::string out = "HTTP/1.1 " + std::string(status) + "\r\nContent-Type: " + std::string(type) +
                      "\r\nContent-Length: " + std::to_string(body.size()) +
                      "\r\nConnection: close\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n"
                      "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n"
                      "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
                      "form-action 'none'; base-uri 'none'; frame-ancestors 'none'\r\n\r\n";
    out += body;
    return out;
}

std::string refuse(std::string_view status) { return answer(status, "text/plain; charset=utf-8", status); }

// The value of a header (`name` in lower case) in `head`; empty when absent.
std::string_view header(std::string_view head, std::string_view name) {
    for (std::size_t at = head.find("\r\n"); at != std::string_view::npos; at = head.find("\r\n", at + 2u)) {
        const std::string_view line = head.substr(at + 2u, head.find("\r\n", at + 2u) - at - 2u);
        if (line.size() <= name.size() || line[name.size()] != ':') continue;
        if (!std::equal(name.begin(), name.end(), line.begin(), [](char a, char b) {
                return a == static_cast<char>(b >= 'A' && b <= 'Z' ? b + 32 : b);
            })) {
            continue;
        }
        std::string_view value = line.substr(name.size() + 1u);
        while (!value.empty() && value.front() == ' ') value.remove_prefix(1u);
        while (!value.empty() && value.back() == ' ') value.remove_suffix(1u);
        return value;
    }
    return {};
}

}  // namespace

PhoneSignIn::PhoneSignIn(const Key& key, std::string host, PhoneTexts texts, std::uint64_t now_ms)
    : key_(key), host_(std::move(host)), texts_(std::move(texts)), until_(now_ms + kLifeMs) {}

std::string PhoneSignIn::base64url(std::string_view bytes) {
    constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    unsigned held = 0u;
    int bits = 0;
    for (const char c : bytes) {
        held = (held << 8) | static_cast<std::uint8_t>(c);
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out += kLetters[(held >> bits) & 63u];
        }
    }
    if (bits != 0) out += kLetters[(held << (6 - bits)) & 63u];
    return out;
}

std::string PhoneSignIn::url() const {
    return "http://" + host_ + "/#k=" + base64url({reinterpret_cast<const char*>(key_.data()), key_.size()});
}

bool PhoneSignIn::private_peer(std::uint32_t peer) {
    return (peer >> 24) == 10u || (peer >> 24) == 127u || (peer >> 20) == 0xac1u || (peer >> 16) == 0xc0a8u ||
           (peer >> 16) == 0xa9feu;
}

std::size_t PhoneSignIn::complete(std::string_view received) {
    const std::size_t end = received.find("\r\n\r\n");
    if (end == std::string_view::npos) return received.size() >= kRequestMost ? std::string_view::npos : 0u;
    std::size_t length = 0u;
    for (const char c : header(received.substr(0, end + 2u), "content-length")) {
        if (c < '0' || c > '9' || length > kRequestMost) return std::string_view::npos;
        length = length * 10u + static_cast<std::size_t>(c - '0');
    }
    const std::size_t whole = end + 4u + length;
    if (whole > kRequestMost) return std::string_view::npos;
    return received.size() >= whole ? whole : 0u;
}

bool PhoneSignIn::over(std::uint64_t now_ms) const {
    return used_ || tries_ >= kTries || now_ms >= until_;
}

std::optional<PhoneSignInResult> PhoneSignIn::take() {
    std::optional<PhoneSignInResult> out = std::move(result_);
    result_.reset();
    return out;
}

std::string PhoneSignIn::handle(std::uint32_t peer, std::string_view request, std::uint64_t now_ms) {
    if (!private_peer(peer)) return refuse("403 Forbidden");
    const std::size_t end = request.find("\r\n\r\n");
    if (end == std::string_view::npos || request.size() > kRequestMost) return refuse("400 Bad Request");
    const std::string_view head = request.substr(0, end + 2u);
    const std::string_view body = request.substr(end + 4u);
    const std::string_view first = head.substr(0, head.find("\r\n"));
    // Another name for this address (a page that rebinds its own to it) is refused.
    if (header(head, "host") != host_) return refuse("421 Misdirected Request");
    if (over(now_ms)) return refuse("410 Gone");
    if (first == "GET / HTTP/1.1") return answer("200 OK", "text/html; charset=utf-8", page(texts_));
    if (first == "GET /page.js HTTP/1.1") return answer("200 OK", "text/javascript; charset=utf-8", kScript);
    if (first == "GET /page.css HTTP/1.1") return answer("200 OK", "text/css; charset=utf-8", kStyle);
    if (first != "POST /signin HTTP/1.1") return refuse("404 Not Found");
    const std::string_view origin = header(head, "origin");
    if (!origin.empty() && origin != "http://" + host_) return refuse("403 Forbidden");
    ++tries_;
    if (body.size() < 12u + 16u) return refuse("400 Bad Request");
    Nonce nonce;
    std::memcpy(nonce.data(), body.data(), nonce.size());
    std::optional<std::string> plain =
        open(key_, nonce, {reinterpret_cast<const std::uint8_t*>(kAad.data()), kAad.size()}, body.substr(12u));
    if (!plain) return refuse("400 Bad Request");
    const std::size_t line = plain->find('\n');
    if (line == std::string::npos || line == 0u || line > 64u || plain->size() - line - 1u == 0u ||
        plain->size() - line - 1u > 128u) {
        wipe(*plain);
        return refuse("400 Bad Request");
    }
    used_ = true;  // one sign-in a code
    result_ = PhoneSignInResult{plain->substr(0, line), plain->substr(line + 1u)};
    wipe(*plain);
    return answer("200 OK", "text/plain; charset=utf-8", "OK");
}

}  // namespace galaxy::retro
