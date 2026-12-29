// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The archive formats a mod may come in, as libarchive is asked to read them: zip, 7z and RAR 4 and 5, nothing else
// (D-33). No tar, no stream filter (gzip, xz, bzip2, zstd, lz4...): a format or filter libarchive was built without
// makes it start a program of that name on the file's bytes (D-34), and every format left on is code a stranger's
// file reaches. 7z's own LZMA and zip's deflate are the codecs inside those formats, read through liblzma and zlib.
// The importer (mod_import.cpp) and its fuzz target (tools/fuzz/mod_import_fuzz.cpp) both open readers with this.
#pragma once

#include <archive.h>

#include <string_view>

namespace galaxy::mods {

// Switches on the one format the file's first bytes name: a zip when they name none of the others. Never two at once: libarchive
// then looks for a zip's end first, and a .rar that keeps a .luma as it is (WinRAR does not pack a zip again) ends like that zip.
// It would be read as the .luma alone, and what else the .rar holds would never be seen.
// True when the format was switched on as asked (ARCHIVE_OK); a reader that answers anything else is not used:
// ARCHIVE_WARN means "using external program".
inline bool read_mod_archive_formats(archive* reader, std::string_view start) {
    using namespace std::string_view_literals;
    if (start.starts_with("Rar!\x1A\x07\x00"sv)) return archive_read_support_format_rar(reader) == ARCHIVE_OK;
    if (start.starts_with("Rar!\x1A\x07\x01\x00"sv)) return archive_read_support_format_rar5(reader) == ARCHIVE_OK;
    if (start.starts_with("7z\xBC\xAF\x27\x1C"sv)) return archive_read_support_format_7zip(reader) == ARCHIVE_OK;
    return archive_read_support_format_zip(reader) == ARCHIVE_OK;
}

}  // namespace galaxy::mods
