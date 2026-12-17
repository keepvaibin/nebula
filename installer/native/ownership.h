// Which files of an install folder are Setup's: what it removes is named by what it wrote (a version's install.json, the packed game's two
// files, the folder's own records), never "everything here". A file it does not know, the player's, stays, and so does the folder around it.
#pragma once

#include "common.h"

#include <vector>

namespace nebula::setup::owned {

// The record that a folder is Setup's, written before anything else goes into it: {"schema": "nebula.root.v1"}. "legacyTools" in it says
// that the compiler and the source a 1.x install downloaded were not all removed yet.
wstring Record(const InstallLayout& layout);
// Whether the folder is Setup's: it has the record, or what an earlier Setup left (a version folder with its install.json, or
// nothing but its own staging folder).
bool IsInstallRoot(const InstallLayout& layout);
// Whether an install may go here: no folder, an empty one, or Setup's own.
bool MayInstallInto(const InstallLayout& layout);
void WriteRecord(const InstallLayout& layout, bool legacyTools);
bool HasLegacyTools(const InstallLayout& layout);

// A relative path that stays in its folder: no drive, root, stream, empty part, "." or "..".
bool SafeRelative(const wstring& name);
// Removes the named files of `folder` (paths relative to it) and the folders under it they leave empty, then `folder` itself when it is
// empty. Nothing behind a junction or link inside it is touched, nor a name that is not SafeRelative. True when the folder is gone.
bool RemoveNamed(const wstring& folder, const std::vector<wstring>& names);
// A version folder: the files its install.json lists, install.json last. One without a list is left as it is.
bool RemoveVersion(const wstring& versionDir);
// A packed game's folder: game.pak, content.json and what an ended import left of them.
bool RemoveContent(const wstring& content);
// A folder Setup made in staging, by its name: <date>-<time>-<8 hex digits>, or update-<version> for a downloaded Setup.
bool IsStagingName(const wstring& name);
// The record goes once nothing but a portable copy's own data and marker is beside it, then the folder when it is empty.
void RemoveRootIfDone(const InstallLayout& layout);
// Setup's own files in the root (no folder of it), the running Setup's and the record excepted: what an uninstall removes last.
std::vector<wstring> RootFiles(const InstallLayout& layout);

}  // namespace nebula::setup::owned
