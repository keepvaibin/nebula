// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Several settings files written as one: after a full disk, a read-only file or a kill at any moment, the next start reads
// every file as it was before, or every file as it was to become.
//
//   1. settings.commit names them ("=<file>", or "-<file>" for one to go) under the line "staging", and every text goes to
//      "<file>.new" beside its file and to the disk;
//   2. settings.commit, replaced whole or not at all, loses that line: from here on they are the settings;
//   3. each .new takes its file's place, and each one to go goes;
//   4. settings.commit goes.
//
// A start (and every later save) first finishes a commit it finds (finish_commit); one killed in step 1 is taken away.

#include "galaxy/atomic_file.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iterator>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace galaxy::settings {

struct StagedFile {
    std::filesystem::path file;
    std::string text;
    bool gone = false;  // the file is to go: a request taken back
};

enum class Committed {
    Yes,
    No,     // nothing changed: every file is as it was
    Later,  // they are the settings, and a file another program holds takes its text at the next save or start
};

inline constexpr const char* kJournalName = "settings.commit";

// One writer at a time among the threads of this process.
inline std::mutex& files_mutex() {
    static std::mutex mutex;
    return mutex;
}

namespace detail {

// The journal's first line while the files it names are still being written: they are not the settings yet.
inline constexpr const char* kStaging = "staging";

inline std::filesystem::path staged_name(const std::filesystem::path& file) {
    std::filesystem::path name = file;
    name += ".new";
    return name;
}

inline std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

inline std::filesystem::path from_utf8(const std::string& text) {
    return {std::u8string(text.begin(), text.end())};
}

// `staged` in `file`'s place; a moment's hold by another program (a virus scanner) is waited out.
inline bool take_place(const std::filesystem::path& staged, const std::filesystem::path& file) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        std::error_code error;
        std::filesystem::rename(staged, file, error);
        if (!error) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// True when `file` is not there any more.
inline bool goes(const std::filesystem::path& file) {
    std::error_code error;
    std::filesystem::remove(file, error);
    return !std::filesystem::exists(file, error) && !error;
}

inline bool read_only(const std::filesystem::path& file) {
    std::error_code error;
    const std::filesystem::file_status status = std::filesystem::status(file, error);
    return !error && std::filesystem::exists(status) &&
           (status.permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none;
}

}  // namespace detail

// Finishes the commit `folder`'s journal names, or takes away what one killed before it held had written.
// False when a file still cannot be replaced: its .new and the journal stay for the next time.
inline bool finish_commit_locked(const std::filesystem::path& folder) {
    if (folder.empty()) return true;
    const std::filesystem::path journal = folder / kJournalName;
    std::error_code error;
    std::string text;
    const io::ReadResult read = io::read_file(journal, text);
    if (read == io::ReadResult::Missing) return true;
    if (read != io::ReadResult::Found) return false;  // held: not an empty journal, which would be removed
    struct Listed {
        std::filesystem::path file;
        bool gone;
    };
    std::vector<Listed> listed;
    bool staging = false;
    {
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            staging = staging || line == detail::kStaging;
            if (line.size() < 2u || (line[0] != '=' && line[0] != '-')) continue;
            const std::filesystem::path named = detail::from_utf8(line.substr(1u));
            listed.push_back({named.is_absolute() ? named : folder / named, line[0] == '-'});
        }
    }
    if (staging) {
        for (const auto& [file, gone] : listed) std::filesystem::remove(detail::staged_name(file), error);
        return detail::goes(journal);
    }
    bool done = true;
    for (const auto& [file, gone] : listed) {
        if (gone) {
            done = detail::goes(file) && done;
            continue;
        }
        const std::filesystem::path staged = detail::staged_name(file);
        if (std::filesystem::exists(staged, error)) done = detail::take_place(staged, file) && done;
    }
    if (done) std::filesystem::remove(journal, error);
    return done;
}

inline bool finish_commit(const std::filesystem::path& folder) {
    const std::lock_guard<std::mutex> lock(files_mutex());
    return finish_commit_locked(folder);
}

// Writes `files` as one, the journal in `folder`. `before_step` (tests): asked before each step with its number; false
// stops there as a kill would, with nothing tidied up.
inline Committed commit_files(const std::filesystem::path& folder, std::span<const StagedFile> files,
                              const std::function<bool(std::size_t)>& before_step = {}) {
    if (files.empty()) return Committed::Yes;
    const std::lock_guard<std::mutex> lock(files_mutex());
    if (!finish_commit_locked(folder)) return Committed::No;
    std::size_t step = 0u;
    const auto killed = [&] { return before_step && !before_step(step++); };
    const auto give_up = [&] {
        std::error_code error;
        for (const StagedFile& staged : files) std::filesystem::remove(detail::staged_name(staged.file), error);
        std::filesystem::remove(folder / kJournalName, error);
        return Committed::No;
    };
    std::string list;
    for (const StagedFile& staged : files) {
        const std::filesystem::path beside = staged.file.lexically_relative(folder);
        const bool inside = !beside.empty() && *beside.begin() != "..";
        list += (staged.gone ? '-' : '=') + detail::utf8(inside ? beside : staged.file) + '\n';
    }
    if (killed()) return Committed::No;
    if (!io::write_file_atomically(folder / kJournalName, std::string(detail::kStaging) + '\n' + list)) return give_up();
    for (const StagedFile& staged : files) {
        if (killed()) return Committed::No;
        if (detail::read_only(staged.file) || io::writes_held(staged.file) ||
            (!staged.gone && !io::write_file_atomically(detail::staged_name(staged.file), staged.text))) {
            return give_up();
        }
    }
    if (killed()) return Committed::No;
    if (!io::write_file_atomically(folder / kJournalName, list)) return give_up();
    bool done = true;
    for (const StagedFile& staged : files) {
        if (killed()) return Committed::Later;
        done = (staged.gone ? detail::goes(staged.file) : detail::take_place(detail::staged_name(staged.file), staged.file)) && done;
    }
    if (killed()) return Committed::Later;
    if (!done) return Committed::Later;
    std::error_code error;
    std::filesystem::remove(folder / kJournalName, error);
    return Committed::Yes;
}

}  // namespace galaxy::settings
