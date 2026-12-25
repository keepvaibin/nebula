// Nebula Setup's work: the payload it carries, install, repair and update, shortcuts, rollback and uninstall, and
// updates from GitHub.
#pragma once

#include "../../runtime/include/galaxy/nrd_packages.h"
#include "archive.h"

namespace nebula::setup {

// The files build-native-setup.ps1 packs into Nebula-Setup.exe (one zip, the PAYLOAD resource): app/... is a version
// folder as installed (the game, its modules, nebula-import, the compilers mods use, luma/), start/Nebula.exe the
// install root's Nebula.exe.
namespace payload {
bool Has(const wstring& name);
// Extracts one entry; NotFound when the package does not carry it.
void Extract(const wstring& name, const wstring& path);
// Extracts every entry under `prefix` (ending in '/') into `folder`; the count of files.
size_t ExtractTree(const wstring& prefix, const wstring& folder, const CancelToken& cancel);
}  // namespace payload

enum class InstallMode { Install, Repair, Update };

// MAJOR.MINOR.PATCH[-beta.N]; a release sorts after its betas.
int CompareVersions(const wstring& a, const wstring& b);
bool IsBetaVersion(const wstring& version);
// A package newer than the installed version updates it; the same or an older one repairs it.
InstallMode ForPackage(const std::optional<wstring>& installedVersion, const wstring& packageVersion);

struct InstallRequest {
    InstallMode Mode = InstallMode::Install;
    std::optional<wstring> GameInput;  // ISO, RVZ or other image, or an extracted folder; none keeps the packed game
    wstring InstallRoot;
    // The player said yes to an older Nebula over a newer one.
    bool Older = false;
    bool DesktopShortcut = false;
    // A portable copy: everything (saves and settings too) in InstallRoot, nothing registered with Windows.
    bool Portable = false;
    // The ray tracing denoiser (NVIDIA NRD) goes in beside the program, downloaded where no folder here has it: the player saw its
    // licence notice. Without this, an install that has one keeps it, and no other gets it.
    bool Denoiser = false;
};

class Progress {
public:
    virtual ~Progress() = default;
    // Overall fraction 0..1, the current step, the step's fraction (negative: unknown).
    virtual void Report(double overall, const wstring& step, double stepFraction) = 0;
    virtual void Log(const wstring& line) = 0;
    // Shows the message and waits; true to check again, false to give up.
    virtual bool AskToClose(const wstring& message) = 0;
};

// The installed version (current.json), when its folder holds a readable install.json.
struct InstalledInfo {
    wstring Version;
    std::optional<wstring> Previous;
    static std::optional<InstalledInfo> Read(const InstallLayout& layout);
};

// Nebula's programs that may run from an install: the game's four builds, the 1.x and 2.0 beta programs.
const std::vector<wstring>& RunningPrograms();

class InstallEngine {
public:
    // Bump when nebula-import's content folder changes shape. 1: the raw files (cooked from on update); 2 to 6: later
    // shapes of the store, which need the disc again.
    static constexpr long long kContentFormatVersion = 6;
    static constexpr long long kCookableContentFormatVersion = 1;
    // The free room an install needs on its drive, over what is there: this version's programs and, when the game is packed, one
    // more game.pak (build::kRoomNeeded, measured: nothing else is written). The packed game it replaces stays until the switch.
    static long long RequiredFreeBytes(bool packs);
    // Whether an install asked for this way packs the game: one is chosen, or none that is there opens with this version.
    static bool PacksTheGame(const InstallLayout& layout, const std::optional<wstring>& gameInput);

    InstallEngine(InstallRequest request, Progress& progress, CancelToken& cancel);
    ~InstallEngine();
    void Run();

    wstring LogPath;
    std::optional<wstring> InstalledVersionDir;

    static std::vector<wstring> CheckRequirements(const wstring& installRoot, bool packs);
    // The version the folder holds: current.json's, or with that unreadable the newest complete version folder's.
    static std::optional<wstring> InstalledVersion(const InstallLayout& layout);
    // That version when it is newer than this package's: Run refuses it unless the request says Older.
    static std::optional<wstring> NewerInstalled(const InstallLayout& layout);
    // The packed game an install keeps is intact, kept aside, can be cooked from or packed again from where it came
    // from, so an update or repair needs no game.
    static bool RetainedGameValid(const InstallLayout& layout);
    // A content folder's format; -1 without its marker or its game.pak.
    static long long ContentFormatOf(const wstring& content);
    // Which packed game a folder holds or a version reads. A version opens only its own store's version, so the format alone does not say
    // whether the two go together; a store of 0 is a content without one (format 1), or a version that does not say.
    struct ContentId {
        long long format = -1;
        unsigned store = 0;
        bool operator==(const ContentId&) const = default;
        bool Known() const { return format == kCookableContentFormatVersion || (format > 0 && store != 0); }
    };
    static ContentId CurrentContent();    // what this Setup's version reads
    static ContentId ContentIdOf(const wstring& content);
    // What a version folder reads, from its install.json; a version of an earlier Setup is asked through its own nebula_import.dll.
    static ContentId VersionReads(const wstring& versionDir);
    // The kept packed game that is `id`; none when there is none.
    static std::optional<wstring> KeptContent(const InstallLayout& layout, const ContentId& id);
    // A version folder of the recompiled game (1.x): its runtime or its recompiled modules.
    static bool HoldsRecompiledGame(const wstring& versionDir);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The ray tracing denoiser's plug-in in a version folder: plugins\nrd, where the game looks first (galaxy/nrd_library.h).
namespace denoiser {
// What it is and where it lies (galaxy/nrd_packages.h).
const galaxy::NrdPackage& Package();
// A test's own archive in its place; null: the real one.
void UseForTest(const galaxy::NrdPackage* package);
// Whether a folder has the library, of this version or another.
bool Holds(const wstring& folder);
// Puts its three files into `app`: from the first of `folders` that holds them whole, else, with `download`, from the archive.
// Nothing but a cancel ends the install here: without a connection, or with an archive that does not match its size and
// SHA-256, the folder stays without them and `log` says why. True when they are in place.
bool Put(const wstring& app, const std::vector<wstring>& folders, bool download, const CancelToken& cancel,
         const std::function<void(const wstring&)>& log);
}  // namespace denoiser

// Start menu shortcuts, file and link associations, the Add/Remove Programs entry, rollback and uninstall.
namespace integration {
// Shortcuts and registry entries for `version` (a portable copy: none). Shortcuts that could not be written are
// returned, not thrown: Nebula runs without them.
std::vector<wstring> Register(const InstallLayout& layout, const wstring& version, bool desktop);
// Switches back to the kept previous version, with the game files it reads; returns it. A refusal changes nothing.
// The previous version back in place; the shortcuts that could not be written again, each "<file>: <error>", in
// `failures` (the restore stands without them).
// `copy` gets the folder the saves and settings were copied to before going back (empty: there was nothing to copy).
wstring Rollback(const InstallLayout& layout, std::vector<wstring>* failures = nullptr, wstring* copy = nullptr);
// Removes the Start menu's and the desktop's shortcuts that lead into `root`; any other file there stays.
void RemoveShortcuts(const wstring& startMenu, const wstring& desktopLink, const wstring& root);
// Removes the program; saves, settings and caches stay unless asked.
void Uninstall(const InstallLayout& layout, bool removeUserData);
// The temporary copy's part of an uninstall: once Setup (process `setupProcess`) has ended, its copy in the install
// folder and the emptied folder go.
void FinishUninstall(DWORD setupProcess, const wstring& root);
void RequireClosed(const wstring& root);
}  // namespace integration

// Updates through the GitHub releases of the Nebula repository; a downloaded Setup runs only when its RSA-SHA256
// signature verifies against the release key built into this Setup and the version inside it is the release's.
struct ReleaseInfo {
    wstring Version, Tag, Notes, SetupUrl, SignatureUrl;
    long long SetupSize = 0;
    bool Prerelease = false;
};
namespace updater {
std::optional<ReleaseInfo> FindNewer();
// Downloads and checks the release's Setup into `directory`; its path. `onBytes` gets the bytes so far.
wstring Download(const ReleaseInfo& release, const wstring& directory, const std::function<void(long long)>& onBytes,
                 const CancelToken& cancel);
// Release notes as GitHub holds them (Markdown) as plain text, cut at a line end before `limit` characters.
wstring PlainNotes(const wstring& markdown, size_t limit);
}  // namespace updater

}  // namespace nebula::setup
