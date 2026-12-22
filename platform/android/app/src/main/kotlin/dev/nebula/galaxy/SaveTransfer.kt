// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.app.ActivityManager
import android.content.Context
import androidx.annotation.StringRes
import android.net.Uri
import android.provider.DocumentsContract
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

/** How a save or Mii move ended: its title and what the player reads. */
data class TransferResult(val ok: Boolean, val title: String, val message: String)

/**
 * The game's saves (GameFiles.saves: each release's save folder, the Mii database, the Wii save layout) to and from
 * one .zip the player keeps; and single save files from elsewhere: Nebula.sav (Nebula on another device) or
 * GameData.bin (a Wii, Dolphin or the Switch release), checked as the game checks them (SaveFileFormat.hpp).
 * The saves in place are zipped into save-backups/ before anything replaces them.
 */
object SaveTransfer {
    private const val MAX_FILE_BYTES = 16L shl 20
    private const val MAX_TOTAL_BYTES = 64L shl 20
    private const val BACKUPS_KEPT = 5
    private const val BACKUP_NAME = "Saves before import "
    private const val NEBULA_SAVE_FORMAT = 5L    // SaveDataHandler.cpp cVersion
    private val SAVE_NAMES = Regex("^(Nebula\\.sav|GameData\\.bin)(\\.[0-9]+|\\.v2)?$")

    fun gameRunning(context: Context): Boolean =
        context.getSystemService(ActivityManager::class.java).runningAppProcesses.orEmpty()
            .any { it.processName.endsWith(":game") }

    /** There is a save to export. */
    fun hasSaves(context: Context): Boolean = saveFiles(GameFiles.saves(context)).any { SAVE_NAMES.matches(it.second.name) }

    fun noSavesYet(context: Context) =
        TransferResult(false, context.getString(R.string.NoSavesYet), context.getString(R.string.PlayFirst))

    /**
     * Every save file as one .zip at [uri], the document the player just created, with the achievements and stats
     * (P-119); removed again when not written.
     */
    fun export(context: Context, uri: Uri): TransferResult {
        val saves = saveFiles(GameFiles.saves(context))
        if (saves.none { SAVE_NAMES.matches(it.second.name) }) {
            discard(context, uri)
            return noSavesYet(context)
        }
        val files = saves + progressFiles(GameFiles.data(context))
        try {
            val output = context.contentResolver.openOutputStream(uri, "wt") ?: throw IOException(context.getString(R.string.FileUnwritable))
            output.use { zip(files, it) }
        } catch (e: Exception) {
            discard(context, uri)
            throw e
        }
        return TransferResult(
            true, context.getString(R.string.SavesExported),
            context.getString(R.string.SavesExportedText, files.size, formatBytes(files.sumOf { it.second.length() })),
        )
    }

    /**
     * The file at [uri] ([size] bytes, -1 not known) holds saves Import saves takes: a .zip with a Nebula.sav or
     * GameData.bin in the save folder's layout, or one of them alone.
     */
    fun holdsSaves(context: Context, uri: Uri, size: Long): Boolean {
        if (size > MAX_TOTAL_BYTES) return false
        return runCatching {
            val bytes = context.contentResolver.openInputStream(uri)?.use { readAtMost(it, MAX_TOTAL_BYTES) } ?: return false
            if (isZip(bytes)) {
                unzipSaves(context, bytes).any { SAVE_NAMES.matches(it.first.substringAfterLast('/')) }
            } else {
                singleFileName(bytes) != null
            }
        }.getOrDefault(false)
    }

    private fun isZip(bytes: ByteArray) = bytes.size >= 4 && bytes[0] == 'P'.code.toByte() && bytes[1] == 'K'.code.toByte() &&
        bytes[2] == 3.toByte() && bytes[3] == 4.toByte()

    /** The newest copy of the saves taken before an import, or null: what Put back earlier saves goes back to. */
    fun newestBackup(data: File): File? =
        File(data, "save-backups").listFiles { f -> f.isFile && f.name.startsWith(BACKUP_NAME) && f.name.endsWith(".zip") }
            ?.maxByOrNull { it.name }

    /** The saves as [newestBackup] holds them, the whole folder; the saves in place are backed up first. */
    @Synchronized
    fun putBack(context: Context): TransferResult {
        if (gameRunning(context)) {
            return TransferResult(false, context.getString(R.string.GameRunning), context.getString(R.string.CloseGameFirst))
        }
        val taken = restoreNewest(GameFiles.data(context), GameFiles.saves(context), context::getString) ?: return noSavesYet(context)
        val date = java.text.DateFormat.getDateTimeInstance().format(taken)
        return TransferResult(true, context.getString(R.string.SavesPutBack), context.getString(R.string.SavesPutBackText, date))
    }

    /** [putBack]'s files: when the copy put back was taken, null when there is none. [text] says what failed. */
    internal fun restoreNewest(data: File, saves: File, text: (Int) -> String): Date? {
        val backup = newestBackup(data) ?: return null
        val incoming = File(data, "${Leftovers.SAVE_INCOMING}${System.nanoTime()}")
        try {
            // Read before the saves in place are backed up: that keeps only the newest copies.
            val entries = unzipAll(backup.readBytes(), text)
            val staged = File(incoming, "saves")
            write(staged, entries)
            val taken = Date(backup.lastModified())
            backUp(data, saves, text)
            replaceSaves(saves, staged, text)
            return taken
        } finally {
            incoming.deleteRecursively()
        }
    }

    private fun write(folder: File, entries: List<Pair<String, ByteArray>>) {
        folder.mkdirs()
        for ((path, content) in entries) {
            val file = File(folder, path)
            file.parentFile?.mkdirs()
            file.writeBytes(content)
        }
    }

    /** Replaces the saves with those in the file at [uri] (a .zip, Nebula.sav or GameData.bin). One at a time in the process. */
    @Synchronized
    fun import(context: Context, uri: Uri, gameId: String): TransferResult {
        if (gameRunning(context)) {
            return TransferResult(false, context.getString(R.string.GameRunning), context.getString(R.string.CloseGameFirst))
        }
        val data = GameFiles.data(context)
        val incoming = File(data, "${Leftovers.SAVE_INCOMING}${System.nanoTime()}")
        try {
            val input = context.contentResolver.openInputStream(uri) ?: throw IOException(context.getString(R.string.FileUnopenable))
            val bytes = input.use { readAtMost(it, MAX_TOTAL_BYTES) }
                ?: return TransferResult(false, context.getString(R.string.NotASave), context.getString(R.string.FileTooLarge))
            val release = gameId.take(4).ifEmpty { "RMGE" }
            val files: List<Pair<String, ByteArray>> = if (isZip(bytes)) {
                unzipSaves(context, bytes)
            } else {
                when (singleFileName(bytes)) {
                    "Nebula.sav" -> listOf("$release/Nebula.sav" to bytes)
                    "GameData.bin" -> listOf("title/00010000/${hexTitle(release)}/data/GameData.bin" to bytes)
                    else -> return TransferResult(false, context.getString(R.string.NotASave), context.getString(singleFileProblem(bytes)))
                }
            }
            val progress = files.filter { it.first in PROGRESS }
            val saves = files.filter { SAVE_NAMES.matches(it.first.substringAfterLast('/')) }
            if (saves.isEmpty()) {
                return TransferResult(false, context.getString(R.string.NoSavesInFile), context.getString(R.string.NoSavesInFileText))
            }
            // Each save is checked as the game checks it before anything in place changes.
            for ((path, content) in saves) {
                val name = path.substringAfterLast('/')
                val problem = saveProblem(name, content) ?: continue
                return TransferResult(false, context.getString(R.string.SaveDamaged), context.getString(problem, name))
            }
            val miis = files.firstOrNull { it.first == MII_LIBRARY }
            if (miis != null && !String(miis.second, Charsets.UTF_8).startsWith(MII_LIBRARY_FORMAT)) {
                return TransferResult(false, context.getString(R.string.SaveDamaged), context.getString(R.string.NotMiiLibrary, MII_LIBRARY))
            }
            val staged = File(incoming, "saves")
            stage(GameFiles.saves(context), staged, files.filter { it.first !in PROGRESS })
            val backedUp = backUp(GameFiles.data(context), GameFiles.saves(context), context::getString)
            val placed = saves.joinToString(", ") { it.first.substringAfterLast('/') }
            replaceSaves(GameFiles.saves(context), staged, context::getString)
            handOver(data, progress)
            return TransferResult(
                true, context.getString(R.string.SavesImported),
                context.getString(if (miis != null) R.string.SavesAndMiisInPlace else R.string.SavesInPlace, placed) +
                    if (backedUp) " " + context.getString(R.string.SavesBackedUp) else "",
            )
        } finally {
            incoming.deleteRecursively()
        }
    }

    /** What is wrong with the save file [name] holding [content], as the text that says it; null when the game reads it. */
    @StringRes
    internal fun saveProblem(name: String, content: ByteArray): Int? =
        if (name.startsWith("Nebula.sav")) nebulaSaveProblem(content) else validGameData(content)

    // Nebula.sav as the game checks it before it reads one (SaveDataHandler.cpp readNative), little-endian: "NBSV", the
    // format (4 or 5), the CRC-32 of all after the 16-byte header, the file count; a 20-byte row per file, its size the
    // last four; the files after the table.
    @StringRes
    private fun nebulaSaveProblem(d: ByteArray): Int? {
        if (singleFileName(d) != "Nebula.sav") return R.string.NotNebulaSave
        val header = java.nio.ByteBuffer.wrap(d).order(java.nio.ByteOrder.LITTLE_ENDIAN)
        fun u32(at: Int) = header.getInt(at).toLong() and 0xFFFFFFFFL
        val version = u32(4)
        if (version > NEBULA_SAVE_FORMAT) return R.string.NebulaSaveNewer
        val count = u32(12)
        val check = java.util.zip.CRC32().apply { update(d, 16, d.size - 16) }.value
        if (version < 4 || count > (d.size - 16) / 20 || check != u32(8)) return R.string.NebulaSaveDamaged
        var place = 16 + count * 20
        for (i in 0 until count.toInt()) {
            val size = u32(16 + i * 20 + 16)
            if (size > d.size - place) return R.string.NebulaSaveDamaged
            place += size
        }
        return null
    }

    // Save files under the save folder (not tmp/), by their path inside it.
    /** Removes a document the player created for an export that did not happen. */
    private fun discard(context: Context, uri: Uri) {
        runCatching { DocumentsContract.deleteDocument(context.contentResolver, uri) }
    }

    private fun saveFiles(root: File): List<Pair<String, File>> =
        root.walkTopDown().filter { it.isFile }
            .map { it.relativeTo(root).invariantSeparatorsPath to it }
            .filter { !it.first.startsWith("tmp/") }
            .toList()

    private fun zip(files: List<Pair<String, File>>, to: java.io.OutputStream) {
        ZipOutputStream(to).use { out ->
            for ((path, file) in files) {
                out.putNextEntry(ZipEntry(path).apply { time = file.lastModified() })
                file.inputStream().use { it.copyTo(out) }
                out.closeEntry()
            }
        }
    }

    /** The whole stream, or null past [limit] bytes. */
    internal fun readAtMost(input: java.io.InputStream, limit: Long): ByteArray? {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(1 shl 16)
        while (true) {
            val read = input.read(buffer)
            if (read < 0) return out.toByteArray()
            if (out.size() + read > limit) return null
            out.write(buffer, 0, read)
        }
    }

    // The saves in place, copied to [staged], with [files] over them. Each imported save file replaces its group in its
    // folder (Nebula.sav and its .1/.2, or GameData.bin and its copies); a GameData.bin in a release's Wii folder also
    // retires that release's Nebula.sav unless one comes with it: the game reads Nebula.sav only, and the :game
    // process's start converts a console save once, into Nebula.sav, only while none is beside it (the host's
    // left_console_save, nebula_save_import.h). The console file stays as it was. The rest stays.
    private fun stage(saveFolder: File, staged: File, files: List<Pair<String, ByteArray>>) {
        if (saveFolder.isDirectory) saveFolder.copyRecursively(staged, overwrite = true) else staged.mkdirs()
        val wiiData = Regex("^title/00010000/([0-9a-f]{8})/data/GameData\\.bin")
        val nativeReleases = files.map { it.first }.filter { it.substringAfterLast('/').startsWith("Nebula.sav") }
            .map { it.substringBefore('/') }.toSet()
        for ((path, _) in files) {
            val name = path.substringAfterLast('/')
            if (!SAVE_NAMES.matches(name)) continue
            val group = if (name.startsWith("Nebula.sav")) "Nebula.sav" else "GameData.bin"
            File(staged, path).parentFile?.listFiles()?.filter { it.name.startsWith(group) }?.forEach { it.delete() }
            wiiData.find(path)?.let { match ->
                val release = match.groupValues[1].chunked(2).map { it.toInt(16).toChar() }.joinToString("")
                if (release !in nativeReleases) {
                    File(staged, release).listFiles()?.filter { it.name.startsWith("Nebula.sav") }?.forEach { it.delete() }
                }
            }
        }
        write(staged, files)
    }

    // The .zip's files under the save folder's own top folders, with one shared outer folder (a zipped "saves", or "nand" from earlier builds) taken
    // off. Paths that leave the folder, and sizes past any save's, refuse the whole file.
    private fun unzipSaves(context: Context, bytes: ByteArray): List<Pair<String, ByteArray>> {
        return savePaths(unzipAll(bytes, context::getString))
    }

    private fun unzipAll(bytes: ByteArray, text: (Int) -> String): List<Pair<String, ByteArray>> {
        val entries = ArrayList<Pair<String, ByteArray>>()
        var total = 0L
        ZipInputStream(bytes.inputStream()).use { zip ->
            while (true) {
                val entry = zip.nextEntry ?: break
                if (entry.isDirectory) continue
                val path = entry.name.replace('\\', '/').trimStart('/')
                if (path.split('/').any { it == ".." || it.isEmpty() }) throw IOException(text(R.string.ZipOutside))
                val content = readAtMost(zip, MAX_FILE_BYTES) ?: throw IOException(text(R.string.ZipTooLarge))
                total += content.size
                if (total > MAX_TOTAL_BYTES) throw IOException(text(R.string.ZipTooLarge))
                entries += path to content
            }
        }
        return entries
    }

    /**
     * A .zip's entries by their path in the save folder: a Nebula saves archive's (nebula-saves.json, its files under
     * saves/, as Nebula on a computer exports) or a zipped save folder's; the Mii library and the achievements and stats
     * at its top. Everything else is left out.
     */
    internal fun savePaths(entries: List<Pair<String, ByteArray>>): List<Pair<String, ByteArray>> {
        val archive = entries.any { it.first.equals(ARCHIVE_MANIFEST, ignoreCase = true) }
        val inside = if (archive) {
            entries.filter { it.first.startsWith("saves/", ignoreCase = true) }.map { it.first.substring(6) to it.second }
        } else {
            entries
        }
        val first = inside.map { it.first.substringBefore('/', "") }.distinct()
        val strip = first.size == 1 && first[0].isNotEmpty() && !isSaveTopFolder(first[0]) && inside.all { it.first.contains('/') }
        return inside.map { (path, content) -> (if (strip) path.substringAfter('/') else path) to content }
            .filter { it.first == MII_LIBRARY || it.first in PROGRESS || isSaveTopFolder(it.first.substringBefore('/', "")) }
    }

    // The achievements and stats files the game keeps in its data folder (achievements.cpp, stats.cpp), by their name
    // in an export (save_transfer.cpp kAchievementsPath, kStatsPath).
    private val PROGRESS = mapOf("nebula-achievements.ini" to "achievements.ini", "nebula-stats.ini" to "stats.ini")
    private const val ARCHIVE_MANIFEST = "nebula-saves.json"

    internal fun progressFiles(dataDir: File): List<Pair<String, File>> =
        PROGRESS.mapNotNull { (name, file) -> File(dataDir, file).takeIf { it.isFile && it.length() > 0 }?.let { name to it } }

    /**
     * An import's achievements and stats, for the game's process: each beside its file as <file>.import, which the game
     * merges at its next start (achievements.cpp, stats.cpp: the earlier unlock, the larger count) and removes. One not
     * yet merged keeps its lines ahead of the new ones; the file is replaced by a rename, never left half written.
     */
    internal fun handOver(dataDir: File, progress: List<Pair<String, ByteArray>>) {
        for ((name, content) in progress) {
            val file = File(dataDir, (PROGRESS[name] ?: continue) + ".import")
            val earlier = if (file.isFile) file.readBytes() else ByteArray(0)
            val joined = if (earlier.isEmpty() || earlier.last() == '\n'.code.toByte()) earlier + content
                         else earlier + '\n'.code.toByte() + content
            val writing = File(dataDir, ".${file.name}.writing")
            writing.writeBytes(joined)
            if (!replaceFile(writing, file)) {
                writing.delete()
                throw IOException("${file.name} could not be written")
            }
        }
    }

    // The Mii library the game's icon picker reads (host_main.cpp mii_library_path), at the save folder's top, and its
    // first line (mii_import.cpp kLibraryFormat).
    private const val MII_LIBRARY = "nebula-miis.txt"
    private const val MII_LIBRARY_FORMAT = "nebula-mii-library 1"

    // The save folder's own top folders: a release's (RMGE, RMGP, RMGJ, ...), the Wii layout's, the Mii database's.
    private fun isSaveTopFolder(name: String) = name == "title" || name == "shared2" || Regex("^[A-Z0-9]{4}$").matches(name)

    private fun singleFileName(bytes: ByteArray): String? = when {
        bytes.size >= 16 && bytes[0] == 'N'.code.toByte() && bytes[1] == 'B'.code.toByte() &&
            bytes[2] == 'S'.code.toByte() && bytes[3] == 'V'.code.toByte() -> "Nebula.sav"
        validGameData(bytes) == null -> "GameData.bin"
        else -> null
    }

    @StringRes
    private fun singleFileProblem(bytes: ByteArray): Int = validGameData(bytes) ?: R.string.ChooseSaveFile

    private fun hexTitle(release: String) = release.toByteArray(Charsets.US_ASCII).joinToString("") { "%02x".format(it.toInt() and 0xFF) }

    // SaveFileFormat.hpp's validate (Wii's big-endian version 2, the Switch release's little-endian 2, Nebula's 3):
    // null when the game will read it, else the text saying what is wrong.
    @StringRes
    private fun validGameData(d: ByteArray): Int? {
        if (d.size == 111360) return R.string.WiiSdExport
        if (d.size < 16) return R.string.ChooseSaveFile
        fun u16(at: Int, big: Boolean) = if (big) (d[at].toInt() and 0xFF) shl 8 or (d[at + 1].toInt() and 0xFF)
            else (d[at + 1].toInt() and 0xFF) shl 8 or (d[at].toInt() and 0xFF)
        fun u32(at: Int, big: Boolean): Long = if (big) (u16(at, true).toLong() shl 16) or u16(at + 2, true).toLong()
            else (u16(at + 2, false).toLong() shl 16) or u16(at, false).toLong()
        val big = u32(4, true) == 2L
        val little = u32(4, false)
        if (!big && little != 2L && little != 3L) return R.string.ChooseSaveFile
        val entries = u32(8, big)
        val size = u32(12, big)
        if (size < 16 || ((size + 31) and 31L.inv()) != d.size.toLong()) return R.string.GameDataShort
        if (entries == 0L || entries >= 24 || entries > (size - 16) / 16) return R.string.GameDataTable
        val tableEnd = 16 + entries * 16
        for (i in 0 until entries.toInt()) {
            val entry = 16 + i * 16
            var nameBytes = 0
            while (nameBytes < 12 && d[entry + nameBytes].toInt() != 0) {
                val c = d[entry + nameBytes].toInt() and 0xFF
                if (c < 32 || c > 126 || c == '/'.code || c == '\\'.code || c == ':'.code) return R.string.GameDataTable
                nameBytes++
            }
            if (nameBytes == 0 || nameBytes == 12) return R.string.GameDataTable
            val start = u32(entry + 12, big)
            val end = if (i + 1 < entries) u32(entry + 28, big) else size
            if (start < tableEnd || start > end || end > size || end - start < 4) return R.string.GameDataTable
            if (d[start.toInt()].toInt() != 1) return R.string.GameDataDamaged
            var position = 4L
            for (chunk in 0 until (d[start.toInt() + 1].toInt() and 0xFF)) {
                val remaining = end - start - position
                if (remaining < 12) return R.string.GameDataDamaged
                val chunkSize = u32((start + position + 8).toInt(), big)
                if (chunkSize < 12 || chunkSize > remaining) return R.string.GameDataDamaged
                position += chunkSize
            }
        }
        var sum = 0L
        var inverse = 0L
        var i = 4
        while (i + 1 < size) {
            val word = u16(i, big)
            sum += word
            inverse += word.inv() and 0xFFFF
            i += 2
        }
        val checksum = ((sum and 0xFFFF) shl 16) or (inverse and 0xFFFF)
        return if (u32(0, big) == checksum) null else R.string.GameDataChecksum
    }

    // The saves in place as save-backups/Saves before import <time>.zip; the newest five are kept. False: none to keep.
    private fun backUp(data: File, saves: File, text: (Int) -> String): Boolean {
        val files = saveFiles(saves)
        if (files.isEmpty()) return false
        val folder = File(data, "save-backups")
        folder.mkdirs()
        // To the millisecond: two in one second are two files, and the names sort by age.
        val stamp = SimpleDateFormat("yyyy-MM-dd HHmmss-SSS", Locale.ROOT).format(Date())
        val backup = File(folder, "$BACKUP_NAME$stamp.zip")
        val writing = File(folder, ".${backup.name}${Leftovers.WRITING}")
        writing.outputStream().use { zip(files, it) }
        if (!writing.renameTo(backup)) throw IOException(text(R.string.BackupFailed))
        folder.listFiles { f -> f.name.startsWith(BACKUP_NAME) }.orEmpty()
            .sortedByDescending { it.name }.drop(BACKUPS_KEPT).forEach { it.delete() }
        return true
    }

    // The staged folder becomes the save folder: renames, so a failure leaves the old saves whole.
    private fun replaceSaves(saveFolder: File, staged: File, text: (Int) -> String) {
        val old = File(saveFolder.parentFile, "${Leftovers.SAVES_REPLACED}${System.nanoTime()}")
        if (saveFolder.exists() && !saveFolder.renameTo(old)) throw IOException(text(R.string.SaveFolderFailed))
        if (!staged.renameTo(saveFolder)) {
            old.renameTo(saveFolder)
            throw IOException(text(R.string.SaveFolderFailed))
        }
        old.deleteRecursively()
    }
}
