#include "ownership.h"

#include <algorithm>
#include <set>

namespace nebula::setup::owned {
namespace {
const wchar_t* const kSchema = L"nebula.root.v1";
const wchar_t* const kInstallJson = L"install.json";

bool Hex(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); }
bool Digit(wchar_t c) { return c >= L'0' && c <= L'9'; }

// Every folder of `name` under `folder` is a real one: a junction put in the way would lead the removal out of the install. `folder` itself
// may be a link: a player who has the packed game on another drive made it, and the files named are still Setup's.
bool RealParents(const wstring& folder, const wstring& name) {
    wstring at = folder;
    const std::vector<wstring> parts = Split(name, L'\\');
    for (size_t i = 0; i + 1 < parts.size(); i++) {
        at = PathCombine(at, parts[i]);
        if (!DirExists(at) || IsReparsePoint(at)) return false;
    }
    return true;
}

std::optional<Json> Read(const wstring& path) {
    try {
        if (!FileExists(path)) return std::nullopt;
        return LoadJson(path);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
}  // namespace

wstring Record(const InstallLayout& layout) { return PathCombine(layout.root, L"nebula-setup.json"); }

bool IsInstallRoot(const InstallLayout& layout) {
    if (!DirExists(layout.root)) return false;
    if (const auto record = Read(Record(layout)); record && JStr(&*record, L"schema") == std::optional<wstring>(kSchema)) return true;
    // An install of an earlier Setup: a version folder with its record, also when current.json cannot be read (a repair mends that).
    for (const wstring& dir : DirExists(layout.Versions()) ? ListDirs(layout.Versions(), false) : std::vector<wstring>())
        if (const auto install = Read(PathCombine(dir, kInstallJson)); install && JStr(&*install, L"version")) return true;
    // A first install of an earlier Setup that was ended half way: its staging folder and nothing else.
    const std::vector<wstring> entries = ListEntries(layout.root);
    if (entries.size() != 1 || !IEquals(FileName(entries[0]), FileName(layout.Staging())) || !DirExists(layout.Staging())) return false;
    const std::vector<wstring> work = ListEntries(layout.Staging());
    return std::all_of(work.begin(), work.end(), [](const wstring& path) { return DirExists(path) && IsStagingName(FileName(path)); });
}

bool MayInstallInto(const InstallLayout& layout) {
    return !DirExists(layout.root) ? !FileExists(layout.root) : IsDirectoryEmpty(layout.root) || IsInstallRoot(layout);
}

void WriteRecord(const InstallLayout& layout, bool legacyTools) {
    Json record = Json::Object();
    record.Set(L"schema", Json::Str(kSchema));
    record.Set(L"legacyTools", Json::Bool(legacyTools));
    SaveJson(Record(layout), record);
}

bool HasLegacyTools(const InstallLayout& layout) {
    const auto record = Read(Record(layout));
    return record && JBool(&*record, L"legacyTools");
}

bool SafeRelative(const wstring& name) {
    if (name.empty() || name.find_first_of(L":/") != wstring::npos) return false;
    const std::vector<wstring> parts = Split(name, L'\\');
    return std::none_of(parts.begin(), parts.end(), [](const wstring& part) {
        // "..", "...", ".. " and "name." are other names to Windows than they read.
        return part.empty() || TrimEnd(part, L". ") != part;
    });
}

bool RemoveNamed(const wstring& folder, const std::vector<wstring>& names) {
    if (!DirExists(folder)) return true;
    std::set<wstring> parents;
    for (const wstring& raw : names) {
        const wstring name = Slashes(raw);
        if (!SafeRelative(name) || !RealParents(folder, name)) continue;
        const wstring file = PathCombine(folder, name);
        if (FileExists(file)) DeleteFileOrThrow(file);
        for (wstring parent = DirName(name); !parent.empty() && parent != L"."; parent = DirName(parent)) parents.insert(parent);
    }
    // The deepest first: a folder is longer than the one it is in.
    std::vector<wstring> order(parents.begin(), parents.end());
    std::sort(order.begin(), order.end(), [](const wstring& a, const wstring& b) { return a.size() > b.size(); });
    for (const wstring& name : order) {
        const wstring path = PathCombine(folder, name);
        if (DirExists(path) && !IsReparsePoint(path) && IsDirectoryEmpty(path)) RemoveEmptyDirectory(path);
    }
    if (!IsDirectoryEmpty(folder)) return false;
    RemoveEmptyDirectory(folder);
    return true;
}

bool RemoveVersion(const wstring& versionDir) {
    if (!DirExists(versionDir)) return true;
    const wstring list = PathCombine(versionDir, kInstallJson);
    const auto install = Read(list);
    const Json* const files = install ? install->Find(L"files") : nullptr;
    if (files == nullptr) return false;
    std::vector<wstring> names;
    for (const auto& [name, hash] : files->members) names.push_back(name);
    RemoveNamed(versionDir, names);
    // The list goes last: a removal a held file ended is taken up again from it.
    return RemoveNamed(versionDir, {kInstallJson});
}

bool RemoveContent(const wstring& content) {
    return RemoveNamed(content, {L".game.pak.importing", L".game.pak.importing.lock", L"game.pak", L"game.pak.rahash", L"content.json"});
}

bool IsStagingName(const wstring& name) {
    if (StartsWith(name, L"update-")) return true;
    const std::vector<wstring> parts = Split(name, L'-');
    return parts.size() == 3 && parts[0].size() == 8 && parts[1].size() == 6 && parts[2].size() == 8 &&
           std::all_of(parts[0].begin(), parts[0].end(), Digit) && std::all_of(parts[1].begin(), parts[1].end(), Digit) &&
           std::all_of(parts[2].begin(), parts[2].end(), Hex);
}

void RemoveRootIfDone(const InstallLayout& layout) {
    if (!DirExists(layout.root)) return;
    const bool portable = paths::IsPortableRoot(layout.root);
    for (const wstring& entry : ListEntries(layout.root)) {
        const wstring name = FileName(entry);
        const bool portableOwn = portable && (IEquals(name, paths::kPortableMarker) || IEquals(name, FileName(paths::PortableData(layout.root))));
        if (!portableOwn && !IEquals(name, FileName(Record(layout)))) return;
    }
    if (FileExists(Record(layout))) DeleteFileOrThrow(Record(layout));
    if (IsDirectoryEmpty(layout.root)) RemoveEmptyDirectory(layout.root);
}

std::vector<wstring> RootFiles(const InstallLayout& layout) {
    const wstring self = FullPath(ModulePath());
    const wstring names[] = {FileName(layout.Current()), L"game-source.json", FileName(Record(layout))};
    std::vector<wstring> files;
    for (const wstring& path : ListFiles(layout.root, false)) {
        const wstring name = FileName(path);
        // A record is written beside itself first (WriteAllTextAtomic): an ended write leaves that file.
        const bool record = std::any_of(std::begin(names), std::end(names), [&](const wstring& n) {
            return (IEquals(name, n) && !IEquals(n, names[2])) || StartsWith(name, n + L".tmp-", true);
        });
        const bool program = IEquals(path, layout.Starter()) || IEquals(path, layout.Starter() + L".new") || IEquals(path, layout.SetupCopy());
        if ((record || program) && !IEquals(FullPath(path), self)) files.push_back(path);
    }
    return files;
}

}  // namespace nebula::setup::owned
