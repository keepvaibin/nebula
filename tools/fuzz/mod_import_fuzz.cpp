// D-33: the mod importer's archive reader on any bytes (libFuzzer + AddressSanitizer): libarchive with exactly the formats the
// importer opens (galaxy/mod_archive_formats.h: zip, 7z, RAR 4 and 5), every entry's header and data read to the end as
// extract_archive reads them. A lying archive must end in an error, never a read outside its bytes, a hang or a crash.
// Built by fuzz.py against zlib, liblzma and libarchive from third_party/archive, themselves built with coverage counters and
// AddressSanitizer (fuzz.py archive_libraries), so libFuzzer is guided through libarchive's readers.
#include "galaxy/mod_archive_formats.h"

#include <archive.h>
#include <archive_entry.h>

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    archive* const reader = archive_read_new();
    if (reader == nullptr) return 0;
    if (galaxy::mods::read_mod_archive_formats(reader, {reinterpret_cast<const char*>(data), size < 8u ? size : 8u}) && archive_read_open_memory(reader, data, size) == ARCHIVE_OK) {
        archive_entry* entry = nullptr;
        static char buffer[1 << 16];
        // Bounded as an import is: a little archive that claims a great many entries or bytes is still read only so far.
        for (int entries = 0; entries < 4096 && archive_read_next_header(reader, &entry) == ARCHIVE_OK; ++entries) {
            (void)archive_entry_pathname_utf8(entry);
            (void)archive_entry_pathname_w(entry);
            (void)archive_entry_size(entry);
            (void)archive_entry_filetype(entry);
            (void)archive_entry_symlink(entry);
            (void)archive_entry_hardlink(entry);
            std::size_t total = 0;
            for (la_ssize_t got; (got = archive_read_data(reader, buffer, sizeof(buffer))) > 0 && total < (std::size_t(256) << 20);) {
                total += static_cast<std::size_t>(got);
            }
        }
    }
    archive_read_free(reader);
    return 0;
}
