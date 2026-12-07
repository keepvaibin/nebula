/* Counting builds only (CMakeLists.txt NEBULA_COVERAGE, or the profile's training build): the module's counts of what it
   ran are written when the host asks. The profile runtime writes them at the module's exit, which never runs: the host
   ends its process without running any library's detach (native/host/host_main.cpp finish_and_exit). Where they go:
   LLVM_PROFILE_FILE; where it names nothing (an Android app has no environment of its own), `folder`/game-%m-%p.profraw,
   the folder the host gives (its settings folder's counts/, which a test run's folder brings back), as tools/gate/pgo.py
   names them. */
int __llvm_profile_write_file(void);
void __llvm_profile_set_filename(const char* name);
char* getenv(const char* name);

#if defined(_WIN32)
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
int nebula_game_write_counts(const char* folder) {
    static const char kName[] = "/game-%m-%p.profraw";
    char path[1024];
    unsigned at = 0;
    if (folder != 0 && folder[0] != 0 && getenv("LLVM_PROFILE_FILE") == 0) {
        while (folder[at] != 0 && at < sizeof(path) - sizeof(kName)) {
            path[at] = folder[at];
            at++;
        }
        if (folder[at] == 0) {
            for (unsigned i = 0; i < sizeof(kName); i++) path[at + i] = kName[i];
            __llvm_profile_set_filename(path);
        }
    }
    return __llvm_profile_write_file();
}
