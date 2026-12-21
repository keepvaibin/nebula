// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/mod_consent.h"

#include "galaxy/sha256.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <cstdio>
#include <mutex>

namespace galaxy::mods {
namespace {

// An iPhone or iPad runs no mod code (its code signing refuses any library not signed with the app; mods.cpp leaves
// the code out of the plan): nothing about code is asked there.
#if defined(__APPLE__) && TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR
constexpr bool kModCodeRuns = false;
#else
constexpr bool kModCodeRuns = true;
#endif

// set_absent_permissions: the names this build cannot serve.
std::mutex g_absent_mutex;
std::vector<std::string> g_absent;

constexpr std::uint64_t kFnvBasis = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

void fnv(std::uint64_t& hash, std::string_view bytes) {
    for (const char c : bytes) {
        hash ^= static_cast<unsigned char>(c);
        hash *= kFnvPrime;
    }
    hash ^= 0u;  // the 0 byte after each part
    hash *= kFnvPrime;
}

std::string lower_ascii(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::vector<std::string> sorted_hosts(const galaxy::luma::Permission& permission) {
    std::vector<std::string> hosts;
    hosts.reserve(permission.hosts.size());
    for (const std::string& host : permission.hosts) hosts.push_back(lower_ascii(host));
    std::sort(hosts.begin(), hosts.end());
    return hosts;
}

// The stored answer for the declaration as it is now: NotAsked when none, or when it was given for another digest.
Answer answer_of(const ModInfo& mod, const galaxy::luma::Permission& permission, bool* changed) {
    const auto found = mod.permission_answers.find(permission.name);
    if (found == mod.permission_answers.end()) {
        if (changed != nullptr) *changed = false;
        return Answer::NotAsked;
    }
    const bool same = found->second.digest == permission_digest(permission, mod.root_hashes);
    if (changed != nullptr) *changed = !same;
    if (!same) return Answer::NotAsked;
    return found->second.granted ? Answer::Granted : Answer::Declined;
}

PermissionFacts facts_of(const ModInfo& mod, const galaxy::luma::Permission& permission) {
    PermissionFacts out;
    out.name = permission.name;
    out.row = "Permission." + permission.name;
    out.text_row = out.row + ".Text";
    for (const std::string& host : permission.hosts) {
        out.hosts += (out.hosts.empty() ? "" : ", ") + host;
    }
    for (const std::string& root : permission.roots) {
        out.roots += (out.roots.empty() ? "" : ", ") + root;
    }
    out.why = permission.why;
    out.answer = answer_of(mod, permission, &out.changed);
    out.required = permission.name == "native" ||
                   std::find(mod.required_permissions.begin(), mod.required_permissions.end(), permission.name) !=
                       mod.required_permissions.end();
    out.absent = permission_absent(permission.name);
    return out;
}

}  // namespace

void set_absent_permissions(std::vector<std::string> names) {
    const std::lock_guard<std::mutex> lock(g_absent_mutex);
    g_absent = std::move(names);
}

bool permission_absent(std::string_view name) {
    const std::lock_guard<std::mutex> lock(g_absent_mutex);
    return std::find(g_absent.begin(), g_absent.end(), name) != g_absent.end();
}

std::string permission_digest(const galaxy::luma::Permission& permission, const std::map<std::string, std::string>& roots) {
    const std::vector<std::string> hosts = sorted_hosts(permission);
    std::vector<std::string> files = permission.roots;
    std::sort(files.begin(), files.end());
    Sha256 hash;
    hash.part(permission.name);
    hash.number(hosts.size());
    for (const std::string& host : hosts) hash.part(host);
    hash.number(files.size());
    for (const std::string& file : files) {
        const auto content = roots.find(file);
        hash.part(file);
        hash.part(content != roots.end() ? std::string_view(content->second) : std::string_view());
    }
    return hash.hex();
}

std::string old_permission_digest(const galaxy::luma::Permission& permission) {
    const std::vector<std::string> hosts = sorted_hosts(permission);
    std::uint64_t hash = kFnvBasis;
    fnv(hash, permission.name);
    for (const std::string& host : hosts) fnv(hash, host);
    // The certificates it trusts (net.roots): a changed set is asked again. None: the digest as before roots existed.
    if (!permission.roots.empty()) {
        std::vector<std::string> roots = permission.roots;
        std::sort(roots.begin(), roots.end());
        fnv(hash, "roots");
        for (const std::string& root : roots) fnv(hash, root);
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

ModConsent consent_facts(const ModInfo& mod) {
    ModConsent out;
    out.code = kModCodeRuns && !mod.code_token.empty();
    out.code_changed = mod.code_changed;
    out.code_answer = mod.code_allowed ? Answer::Granted : (mod.code_declined ? Answer::Declined : Answer::NotAsked);
    if (mod.luma == nullptr) return out;
    // `native` first when declared (its row is the warning one), then the manifest's order.
    for (const galaxy::luma::Permission& permission : mod.luma->permissions) {
        if (permission.name == "native") out.permissions.push_back(facts_of(mod, permission));
    }
    for (const galaxy::luma::Permission& permission : mod.luma->permissions) {
        if (permission.name != "native") out.permissions.push_back(facts_of(mod, permission));
    }
    return out;
}

bool consent_needed(const ModInfo& mod) {
    if (!kModCodeRuns || mod.code_token.empty() || dev_mod(mod.id)) return false;  // a dev mod is its maker's own build
    // Not now turned the mod off (consent.md 2.3); on again means the player turned it on, which asks again (consent.md
    // 2.1 "Turned on", test 6402). Off, it waits and is not asked.
    if (mod.code_declined) return mod.enabled;
    if (!mod.code_allowed) return true;
    if (mod.luma == nullptr) return false;
    for (const galaxy::luma::Permission& permission : mod.luma->permissions) {
        // An absent one is never asked: no answer would make it work here.
        if (answer_of(mod, permission, nullptr) == Answer::NotAsked && !permission_absent(permission.name)) return true;
    }
    return false;
}

void record_code_answer(ModInfo& mod, bool granted) {
    mod.code_allowed = granted && !mod.code_token.empty();
    mod.code_declined = !granted && !mod.code_token.empty();
    mod.code_changed = false;
}

bool record_answer(ModInfo& mod, std::string_view permission, bool granted) {
    if (mod.luma != nullptr) {
        for (const galaxy::luma::Permission& declared : mod.luma->permissions) {
            if (declared.name == permission) {
                mod.permission_answers[declared.name] = {granted, permission_digest(declared, mod.root_hashes)};
                return true;
            }
        }
    }
    std::fprintf(stderr, "[mods] %s: an answer for the permission %.*s, which it does not declare (a Nebula bug)\n",
                 mod.id.c_str(), static_cast<int>(permission.size()), permission.data());
    return false;
}

std::vector<std::string> granted_permissions(const ModInfo& mod) {
    std::vector<std::string> out;
    if (mod.luma == nullptr) return out;
    const bool dev = dev_mod(mod.id);  // every permission it declares, unasked
    for (const galaxy::luma::Permission& permission : mod.luma->permissions) {
        const Answer answer = answer_of(mod, permission, nullptr);
        // An absent one the player has not declined: given without a question (set_absent_permissions); its calls
        // answer LUMA_E_ABSENT, so a mod that needs it starts and meets no device, as on a computer without one.
        if (dev || answer == Answer::Granted || (answer == Answer::NotAsked && permission_absent(permission.name))) {
            out.push_back(permission.name);
        }
    }
    if (mod.luma->trace) out.emplace_back(galaxy::luma::kTraceGrant);
    return out;
}

std::vector<std::string> declined_permissions(const ModInfo& mod) {
    std::vector<std::string> out;
    if (mod.luma == nullptr || dev_mod(mod.id)) return out;
    for (const galaxy::luma::Permission& permission : mod.luma->permissions) {
        if (answer_of(mod, permission, nullptr) == Answer::Declined) out.push_back(permission.name);
    }
    return out;
}

}  // namespace galaxy::mods
