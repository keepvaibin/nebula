// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The archive formats a mod may come in, as libarchive is asked to read them: zip, 7z and RAR 4 and 5, nothing else
// (D-33). No tar, no stream filter (gzip, xz, bzip2, zstd, lz4...): a format or filter libarchive was built without
// makes it start a program of that name on the file's bytes (D-34), and every format left on is code a stranger's
// file reaches. 7z's own LZMA and zip's deflate are the codecs inside those formats, read through liblzma and zlib.
// The importer (mod_import.cpp) and its fuzz target (tools/fuzz/mod_import_fuzz.cpp) both open readers with this.
#pragma once

#include <archive.h>

#include <initializer_list>

namespace galaxy::mods {

// True when every format was switched on as asked (ARCHIVE_OK); a reader that answers anything else is not used:
// ARCHIVE_WARN means "using external program".
inline bool read_mod_archive_formats(archive* reader) {
    bool ok = true;
    for (int (*const support)(archive*) : {archive_read_support_format_zip, archive_read_support_format_7zip,
                                           archive_read_support_format_rar, archive_read_support_format_rar5}) {
        ok = ok && support(reader) == ARCHIVE_OK;
    }
    return ok;
}

}  // namespace galaxy::mods
