// One game per folder (one_game.h), with real processes: a second start while one runs, the files it hands over, a killed game, a game that
// does not answer, and one that ends while the second waits.
#include "galaxy/one_game.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
namespace one = galaxy::one_game;
using namespace std::chrono_literals;

int g_failures = 0;

void expect(bool right, const char* what) {
    if (!right) {
        std::printf("FAIL %s\n", what);
        g_failures++;
    }
}

// A game in a process of its own: takes the folder, says so on the pipe, then looks for what is asked as a game's window does and writes
// each path it got to `got`. `looks` false: a game whose window does not answer.
pid_t game(const fs::path& folder, const fs::path& got, bool looks, std::chrono::milliseconds lives) {
    int ready[2];
    if (pipe(ready) != 0) return -1;
    const pid_t id = fork();
    if (id == 0) {
        const bool first = one::take(folder, {}, 0ms) == one::Start::kFirst;
        const char said = first ? '1' : '0';
        (void)!write(ready[1], &said, 1);
        const auto until = std::chrono::steady_clock::now() + lives;
        while (std::chrono::steady_clock::now() < until) {
            if (looks) {
                if (const auto opened = one::asked()) {
                    std::FILE* const out = std::fopen(got.c_str(), "ab");
                    std::fprintf(out, "%zu", opened->size());
                    for (const fs::path& path : *opened) std::fprintf(out, "|%s", path.c_str());
                    std::fprintf(out, "\n");
                    std::fclose(out);
                }
            }
            std::this_thread::sleep_for(5ms);
        }
        _exit(0);
    }
    char said = '0';
    (void)!read(ready[0], &said, 1);
    close(ready[0]);
    close(ready[1]);
    expect(said == '1', "the first start has the folder");
    return id;
}

// A second start in a process of its own: what take said.
int second(const fs::path& folder, const std::vector<fs::path>& opened, std::chrono::milliseconds wait) {
    const pid_t id = fork();
    if (id == 0) _exit(static_cast<int>(one::take(folder, opened, wait)));
    int status = 0;
    waitpid(id, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::string text_of(const fs::path& path) {
    std::string out;
    if (std::FILE* const in = std::fopen(path.c_str(), "rb")) {
        char bytes[4096];
        out.assign(bytes, std::fread(bytes, 1, sizeof(bytes), in));
        std::fclose(in);
    }
    return out;
}

void end(pid_t id) {
    kill(id, SIGKILL);
    waitpid(id, nullptr, 0);
}

}  // namespace

int main() {
    char name[] = "/tmp/nebula-one-game-XXXXXX";
    if (mkdtemp(name) == nullptr) return 2;
    const fs::path folder = fs::path(name) / "settings \xC3\xA9";
    const fs::path got = fs::path(name) / "got";
    constexpr int kFirst = static_cast<int>(one::Start::kFirst);
    constexpr int kHanded = static_cast<int>(one::Start::kHanded);
    constexpr int kNotTaken = static_cast<int>(one::Start::kNotTaken);

    pid_t running = game(folder, got, true, 60s);
    expect(second(folder, {"/mods/one.luma", "nebula://install/x", "a b\n.luma"}, 5s) == kHanded, "a second start hands over and ends");
    expect(text_of(got) == "3|/mods/one.luma|nebula://install/x|" + (fs::current_path() / "a b\n.luma").string() + "\n",
           "the running game gets the files, whole paths, and a link as it is");
    fs::remove(got);
    expect(second(folder, {}, 5s) == kHanded && text_of(got) == "0\n", "a start with nothing to open brings the game forward");
    expect(second(fs::path(name) / "other", {}, 0ms) == kFirst, "another folder's game starts");
    end(running);
    expect(second(folder, {}, 0ms) == kFirst, "a killed game keeps no one out");

    running = game(folder, got, false, 60s);
    expect(second(folder, {"/mods/two.luma"}, 300ms) == kNotTaken, "a game that does not answer: the second start gives up, and does not play");
    expect(!fs::exists(folder / ".open"), "and leaves nothing for a later game to open");
    end(running);

    running = game(folder, got, false, 400ms);
    expect(second(folder, {"/mods/three.luma"}, 10s) == kFirst, "a game that ends meanwhile: the second start plays");
    waitpid(running, nullptr, 0);

    std::error_code error;
    fs::remove_all(name, error);
    if (g_failures == 0) std::printf("one game: all right\n");
    return g_failures == 0 ? 0 : 1;
}
