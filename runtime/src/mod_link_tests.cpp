// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// One-click install links (galaxy/mod_link.h): any page or program can send one, so only the exact forms are taken.
#include "galaxy/mod_link.h"
#include "damaged_bytes.h"

#include <cstdio>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what.c_str());
        ++failures;
    }
}
}  // namespace

int main() {
    using namespace galaxy::mod_link;
    const std::string free_cam = "https://github.com/keepvaibin/NebulaFreeCam/releases/download/v1.0.0/nebula-free-cam-1.0.0.luma";
    const auto taken = [](const std::string& given, const std::string& url, const std::string& host, const std::string& file) {
        const auto link = parse(given);
        check(link && link->url == url && link->host == host && link->file == file, "taken: " + given);
        check(link && parse(canonical(*link)) && parse(canonical(*link))->url == url, "and again as it is handed on: " + given);
    };
    taken("nebula:https://gamebanana.com/mmdl/1234567", "https://gamebanana.com/mmdl/1234567", "gamebanana.com", "mmdl/1234567");
    taken("nebula:https://gamebanana.com/mmdl/1234567,Mod,54321", "https://gamebanana.com/mmdl/1234567", "gamebanana.com", "mmdl/1234567");
    taken("NEBULA:HTTPS://GameBanana.com/mmdl/9", "https://gamebanana.com/mmdl/9", "gamebanana.com", "mmdl/9");
    taken("nebula:" + free_cam, free_cam, "github.com", "nebula-free-cam-1.0.0.luma");

    const std::string bad[] = {
        "", "nebula:", "nebula://", "https://gamebanana.com/mmdl/1", "nebula://https://gamebanana.com/mmdl/1", "other:https://gamebanana.com/mmdl/1",
        // not https
        "nebula:http://gamebanana.com/mmdl/1", "nebula:ftp://gamebanana.com/mmdl/1", "nebula:file:///C:/mod.luma", "nebula:gamebanana.com/mmdl/1",
        "nebula:http://github.com/keepvaibin/a/releases/download/v1/a.luma",
        // another host that looks like one
        "nebula:https://gamebanana.com.evil.example/mmdl/1", "nebula:https://evilgamebanana.com/mmdl/1", "nebula:https://gamebanana.co/mmdl/1",
        "nebula:https://www.gamebanana.com/mmdl/1", "nebula:https://files.gamebanana.com/mmdl/1", "nebula:https://gamebanana.com" "@evil.example/mmdl/1",
        "nebula:https://user:pass" "@gamebanana.com/mmdl/1", "nebula:https://gamebanana.com:8443/mmdl/1", "nebula:https://gamebanana.com./mmdl/1",
        "nebula:https://gamebanana.com\\@evil.example/mmdl/1", "nebula:https://g\xD0\xB0mebanana.com/mmdl/1", "nebula:https://evil.example/https://gamebanana.com/mmdl/1",
        "nebula:https://127.0.0.1/mmdl/1", "nebula:https:///gamebanana.com/mmdl/1", "nebula:https:gamebanana.com/mmdl/1",
        // another path
        "nebula:https://gamebanana.com/dl/1", "nebula:https://gamebanana.com/mmdl", "nebula:https://gamebanana.com/mmdl/", "nebula:https://gamebanana.com/mmdl/0",
        "nebula:https://gamebanana.com/mmdl/1/", "nebula:https://gamebanana.com/mmdl/a", "nebula:https://gamebanana.com/mmdl/-1",
        "nebula:https://gamebanana.com/mmdl/1234567890123", "nebula:https://gamebanana.com/mmdl/../dl/1", "nebula:https://gamebanana.com/mmdl/1/../../x",
        "nebula:https://gamebanana.com/mmdl/%31", "nebula:https://gamebanana.com//mmdl/1", "nebula:https://gamebanana.com/mmdl/1?x=1",
        "nebula:https://gamebanana.com/mmdl/1#x", "nebula:https://gamebanana.com/mmdl/1 2", "nebula:https://gamebanana.com/mmdl/1\n", "nebula: https://gamebanana.com/mmdl/1",
        // type and item
        "nebula:https://gamebanana.com/mmdl/1,", "nebula:https://gamebanana.com/mmdl/1,Mod", "nebula:https://gamebanana.com/mmdl/1,Mod,",
        "nebula:https://gamebanana.com/mmdl/1,,2", "nebula:https://gamebanana.com/mmdl/1,Mod,x", "nebula:https://gamebanana.com/mmdl/1,Mod,2,zip",
        "nebula:https://gamebanana.com/mmdl/1,Mo d,2", "nebula:https://gamebanana.com/mmdl/1,https://evil.example,2",
        // UNC and local paths
        "nebula:\\\\evil\\share\\a.luma", "nebula://evil/share/a.luma", "nebula:C:\\a.luma", "nebula:/etc/passwd", "nebula:../a.luma",
        // GitHub: another account, not a release, not a .luma, a path that climbs
        "nebula:https://github.com/someone/a/releases/download/v1/a.luma", "nebula:https://github.com/keepvaibin2/a/releases/download/v1/a.luma",
        "nebula:https://github.com/keepvaibin/a/raw/main/a.luma", "nebula:https://github.com/keepvaibin/a/releases/latest/a.luma",
        "nebula:https://github.com/keepvaibin/a/releases/download/v1/a.zip", "nebula:https://github.com/keepvaibin/a/releases/download/v1/a.luma.exe",
        "nebula:https://github.com/keepvaibin/a/releases/download/v1/.luma", "nebula:https://github.com/keepvaibin/../someone/releases/download/v1/a.luma",
        "nebula:https://github.com/keepvaibin/a/releases/download/../a.luma", "nebula:https://github.com/keepvaibin/a/releases/download/v1/x/a.luma",
        "nebula:https://github.com/keepvaibin/a/releases/download/v1/a%2F..%2Fb.luma", "nebula:https://github.com/keepvaibin/a/releases/download/v1/a.luma?x",
        "nebula:https://raw.githubusercontent.com/keepvaibin/a/releases/download/v1/a.luma"};
    for (const std::string& one : bad) check(!parse(one), "refused: " + one);
    check(!parse(std::string("nebula:https://gamebanana.com/mmdl/1\0", 37)), "refused: a NUL");
    check(!parse("nebula:https://gamebanana.com/mmdl/" + std::string(1000, '1')), "refused: a long one");

    check(names_a_web_address("nebula:https://evil.example/x") && names_a_web_address("nebula://http://evil.example") &&
              names_a_web_address("Nebula:HTTP://x") && !names_a_web_address("nebula://join?room=7") && !names_a_web_address("nebula:kit.hats") &&
              !names_a_web_address("C:/mods/a.luma"),
          "a web address is told from a mod's own link");

    const Link banana = *parse("nebula:https://gamebanana.com/mmdl/1");
    const Link github = *parse("nebula:" + free_cam);
    for (const char* to : {"https://files.gamebanana.com/mods/a.zip", "https://gamebanana.com/dl/1", "https://FILES.GameBanana.com/a.zip?x=1"}) {
        check(follows(banana, to) && !follows(github, to), std::string("GameBanana's servers: ") + to);
    }
    for (const char* to : {"https://release-assets.githubusercontent.com/a?b=c", "https://objects.githubusercontent.com/a", "https://github.com/x/y"}) {
        check(follows(github, to) && !follows(banana, to), std::string("GitHub's servers: ") + to);
    }
    for (const char* to : {"", "http://files.gamebanana.com/a.zip", "https://gamebanana.com.evil.example/a.zip", "https://evilgamebanana.com/a.zip",
                           "https://files.gamebanana.com" "@evil.example/a.zip", "https://files.gamebanana.com:444/a.zip", "https://files.gamebanana.com",
                           "https://evil.example?.gamebanana.com/a.zip", "https://evil.example\\.gamebanana.com/a.zip", "https://evil.example#.gamebanana.com/",
                           "/mods/a.zip", "//files.gamebanana.com/a.zip", "file://files.gamebanana.com/a.zip", "https:///a.zip", "https://.gamebanana.com",
                           "https://raw.githubusercontent.com/a", "https://xgithub.com/a"}) {
        check(!follows(banana, to) && !follows(github, to), std::string("no redirect to: ") + to);
    }

    check(file_name("https://files.gamebanana.com/mods/cool_mod.zip?a=b/c.rar#d") == "cool_mod.zip", "a file's name in its address");
    check(file_name("https://x/Cool%20Mod%20(1).7Z") == "Cool Mod (1).7Z", "a name with %XX");
    check(file_name("https://x/a%2F..%2F..%5Cb.zip") == "a_.._.._b.zip" && file_name("https://x/..%00.zip") == "_.zip", "nothing that leaves a folder");
    for (const char* none : {"https://x/setup.exe", "https://x/a.zip.exe", "https://x/", "https://x/.zip", "https://x/page.html", "https://x/a.lumas"}) {
        check(file_name(none).empty(), std::string("no mod's file: ") + none);
    }
    check(file_name("https://x/" + std::string(400, 'a') + ".zip").size() == 120u && mod_file(file_name("https://x/" + std::string(400, 'a') + ".zip")),
          "a long name is cut before its ending");

    // Whatever arrives, what is taken is one of the two addresses, begins as it must and holds nothing else.
    galaxy::tests::Damage damage(90210u);
    const std::string good[] = {"nebula:https://gamebanana.com/mmdl/1234567,Mod,54321", "nebula:" + free_cam};
    bool safe = true;
    for (int i = 0; i < 200000; ++i) {
        const auto link = parse(damage.of(good));
        if (!link) continue;
        safe = safe && (link->url.rfind("https://gamebanana.com/mmdl/", 0) == 0 || link->url.rfind("https://github.com/keepvaibin/", 0) == 0) &&
               link->url.find_first_of(" \\\"'%?#@<>|") == std::string::npos && link->url.find("..") == std::string::npos;
    }
    check(safe, "200,000 damaged links");
    if (failures == 0) std::puts("mod_link_tests: pass");
    return failures == 0 ? 0 : 1;
}
