// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A mod's consent facts (docs/modding/concepts/permissions.md, facts half): its code and the permissions its luma.json declares, with
// the player's stored answers. The Mods page's question (J's screen half) reads and records through this; the start
// passes granted_permissions to luma_load_mod. A ModInfo is changed only on the thread that owns the mod list; the
// caller saves the list with save_mod_settings after recording, as the Mods page does for every setting.
#pragma once

#include "galaxy/luma.h"
#include "galaxy/mods.h"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::mods {

enum class Answer : std::uint8_t { NotAsked, Granted, Declined };

struct PermissionFacts {
    std::string name;      // "net.internet"
    std::string row;       // "Permission.net.internet": the short name's row
    std::string text_row;  // "Permission.net.internet.Text": the line's row; {hosts} to fill
    std::string hosts;     // net.internet: the hosts joined by ", "; "*" alone -> the row Permission.net.internet.Any
    std::string why;       // the mod's own line
    std::string roots;     // net.local/net.internet: the certificate files it trusts (net.roots), joined by ", "
    Answer answer = Answer::NotAsked;
    bool changed = false;   // answered before, for a declaration that differs now (asked again)
    bool required = false;  // the entry library imports its service without LUMA_OPTIONAL; `native` always
    bool absent = false;    // this build cannot serve it (set_absent_permissions): never asked, shown as not here
};

// One question per mod: its code and its permissions together.
struct ModConsent {
    bool code = false;          // it has code for this platform
    bool code_changed = false;  // answered before, for other libraries than these
    Answer code_answer = Answer::NotAsked;
    std::vector<PermissionFacts> permissions;  // in the manifest's order, `native` first when declared
};

// What an answer was given for: 64 lowercase hex digits, the SHA-256 over the name, each host lowercased (A-Z) and sorted in
// byte order, and each certificate file by its name and its content's hash (`roots`: ModInfo::root_hashes). `why` is not in it.
[[nodiscard]] std::string permission_digest(const galaxy::luma::Permission& permission, const std::map<std::string, std::string>& roots = {});
// The digest as Nebula stored it before v2 (16 digits, FNV-1a 64, without the certificates' contents): only to find that a
// stored answer stands for the same declaration; it is then stored again as permission_digest.
[[nodiscard]] std::string old_permission_digest(const galaxy::luma::Permission& permission);

// The permissions this build cannot serve: their service has no backend on this system (the microphone and the camera
// where luma_capture has none: luma_capture::absent_permissions). Such a permission is never asked, since nothing the
// player could answer would make it work: a mod gets it without a question unless the player declined it before
// (its calls only answer LUMA_E_ABSENT, as on a computer without a microphone), and the Mods page says it is not
// available here. No answer is stored for it, so a build that serves it asks. The host sets them once at its start,
// before the first scan; none by default (a test, a tool). Any thread.
void set_absent_permissions(std::vector<std::string> names);
[[nodiscard]] bool permission_absent(std::string_view name);

// The mod's code and declared permissions with their answers.
[[nodiscard]] ModConsent consent_facts(const ModInfo& mod);
// True when it has code whose answer is NotAsked for its current token, or code Granted with a declared permission
// NotAsked (changed ones included; never an absent one): the screen asks before the mod starts. Never for a mod without
// code; for code the player said Not now to, only while the mod is on (Not now turns it off; turning it on asks again).
[[nodiscard]] bool consent_needed(const ModInfo& mod);
// Records the player's answer for the mod's code (its current token).
void record_code_answer(ModInfo& mod, bool granted);
// Records the player's answer for one permission, for its declaration as shown now. False: the mod does not declare it
// (a caller bug, logged).
bool record_answer(ModInfo& mod, std::string_view permission, bool granted);
// The names to pass to luma_load_mod: Granted answers for the declarations as they are now, and the absent ones not
// declined, in the manifest's order.
[[nodiscard]] std::vector<std::string> granted_permissions(const ModInfo& mod);
// The names the player declined, for the declarations as they are now, in the manifest's order.
[[nodiscard]] std::vector<std::string> declined_permissions(const ModInfo& mod);

}  // namespace galaxy::mods
