// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import java.io.File
import java.util.Properties

/**
 * Setup's files in the game folder (files/game): the game in place (game.pak and its record, install.properties), the
 * new game built beside it (game.pak.new) and its record written just before the swap (install.properties.new). The
 * game in place goes only once the new one is whole, so a failed, cancelled or cut-off setup leaves the game that was
 * there with its record. Also the room and leftovers of the launcher's mod imports (ModImport).
 */
object GameSwap {
    const val PAK = "game.pak"
    const val INSTALL = "install.properties"
    const val NEW = "game.pak.new"
    const val INSTALL_NEW = "install.properties.new"
    /** The disc's RetroAchievements hash, which the importer writes beside the pak it builds; it moves with its pak. */
    const val HASH = "$PAK.rahash"
    const val NEW_HASH = "$NEW.rahash"
    /** The importer's file while it builds game.pak.new (nebula-import's write_pak: ".<name>.importing", renamed when whole). */
    const val IMPORTING = ".$NEW.importing"
    /** There while a setup runs. One left behind says the app was ended during it (Android, the player, the battery). */
    const val RUNNING = "setup.running"

    /** A setup starts: [RUNNING] holds when, in milliseconds of the clock. */
    fun begin(folder: File, now: Long) {
        runCatching { File(folder, RUNNING).writeText(now.toString()) }
    }

    /** A setup ended by itself: done, failed or cancelled. */
    fun end(folder: File) {
        File(folder, RUNNING).delete()
    }

    /** When the setup began that the app's end cut off, once (the next call has none); null without one. Not while a setup runs. */
    fun takeCutOff(folder: File): Long? {
        val mark = File(folder, RUNNING)
        if (!mark.isFile) return null
        val began = runCatching { mark.readText().trim().toLong() }.getOrDefault(0L)
        mark.delete()
        return began
    }

    /** Why a setup did not finish. */
    enum class Unfinished { STOPPED_BY_ANDROID, CANCELLED, NO_SPACE, FAILED }

    /** Android's stop (ImportService.onTimeout) cancels as the player does, so it is asked first; [error]: the importer's words. */
    fun unfinished(error: String, stoppedBySystem: Boolean, cancelled: Boolean): Unfinished = when {
        stoppedBySystem -> Unfinished.STOPPED_BY_ANDROID
        cancelled -> Unfinished.CANCELLED
        isNoSpace(error) -> Unfinished.NO_SPACE
        else -> Unfinished.FAILED
    }

    /** How a setup makes room. */
    enum class Room {
        /** The new game is built beside the one in place, which stays until the new one is whole. */
        BESIDE,
        /** Room for one game only: the one in place goes first (the launcher says so before it starts). */
        REPLACE_FIRST,
        /** Not enough room even without the game in place. */
        NONE,
    }

    /** [free]: the device's free bytes; [inPlace]: the bytes the game in place and setup's leftovers take. */
    fun room(free: Long, inPlace: Long, needed: Long): Room = when {
        free >= needed -> Room.BESIDE
        free + inPlace >= needed -> Room.REPLACE_FIRST
        else -> Room.NONE
    }

    /** The bytes setup may take back: the game in place and any leftover of a setup that was cut off. */
    fun reclaimable(folder: File): Long =
        listOf(PAK, NEW, IMPORTING, INSTALL, INSTALL_NEW).sumOf { name -> File(folder, name).let { if (it.isFile) it.length() else 0L } }

    /**
     * What a setup that was cut off (the app ended, the device turned off) left. A swap cut after the pak's rename (no
     * game.pak.new, and a new record naming game.pak's size) is finished: the record takes its place. A new game never
     * swapped in goes, with its record, and so does the importer's file of one cut while it was built; so does a game.pak
     * with no record (a first setup that never finished). Not while a setup runs. Returns the bytes freed.
     */
    fun sweep(folder: File): Long {
        var freed = 0L
        val new = File(folder, NEW)
        val pak = File(folder, PAK)
        val record = File(folder, INSTALL_NEW)
        if (record.isFile) {
            val swapped = !new.exists() && pak.isFile && recordBytes(record) == pak.length()
            if (swapped) moveHash(folder)
            if (!swapped || !replaceFile(record, File(folder, INSTALL))) record.delete()
        }
        File(folder, NEW_HASH).delete()
        for (left in listOf(new, File(folder, IMPORTING))) {
            if (left.isFile) {
                val bytes = left.length()
                if (left.delete()) freed += bytes
            }
        }
        if (pak.isFile && !File(folder, INSTALL).isFile) {
            val bytes = pak.length()
            if (pak.delete()) freed += bytes
            File(folder, HASH).delete()
        }
        return freed
    }

    /** The game in place removed: install.properties first, so a removal cut off leaves no install naming a missing pak. */
    fun removeInPlace(folder: File) {
        File(folder, INSTALL).delete()
        File(folder, PAK).delete()
        File(folder, HASH).delete()
    }

    /**
     * The new game, whole, takes the place of the old. [writeRecord] writes its record to install.properties.new (naming
     * the new pak's size, as Install.store does), then game.pak.new is renamed over game.pak (one rename: the old file
     * goes with it), then the record over install.properties. A failed pak rename leaves the game in place with its own
     * record; a failed record rename, or a cut between the two, leaves the new record beside a pak of its size, which
     * the next sweep puts in place. False when a rename failed.
     */
    fun commit(folder: File, writeRecord: (File) -> Unit): Boolean {
        val record = File(folder, INSTALL_NEW)
        writeRecord(record)
        // A new game without a hash takes the earlier one's away too: an empty one moves over it, also after a cut.
        val hash = File(folder, NEW_HASH)
        if (!hash.exists() && File(folder, HASH).exists()) hash.writeText("")
        if (!replaceFile(File(folder, NEW), File(folder, PAK))) {
            record.delete()
            hash.delete()
            return false
        }
        moveHash(folder)
        return replaceFile(record, File(folder, INSTALL))
    }

    /** The new pak is in place: its hash follows it. */
    private fun moveHash(folder: File) {
        val hash = File(folder, NEW_HASH)
        if (hash.length() > 0L) replaceFile(hash, File(folder, HASH))
        else if (hash.delete()) File(folder, HASH).delete()
    }

    /** The pak's size a record names (its "bytes"); -1 when it names none or cannot be read. */
    fun recordBytes(record: File): Long = runCatching {
        Properties().apply { record.inputStream().use { load(it) } }.getProperty("bytes")?.toLong() ?: -1L
    }.getOrDefault(-1L)

    /** A setup that failed or was cancelled: its new game goes, the game in place stays. */
    fun abandon(folder: File) {
        File(folder, NEW).delete()
        File(folder, NEW_HASH).delete()
        File(folder, IMPORTING).delete()
    }

    /** The launcher's copy of a file a mod import reads, in the app's files folder: "<this><n>". */
    const val MOD_INCOMING = ".mod-incoming-"

    /** Room a mod import keeps free beside the file twice over (its copy, then the mod unpacked). */
    const val MOD_MARGIN_BYTES = 64L * 1024 * 1024

    /** The copy folders of mod imports in [data] (each import removes its own; one the app's end cut off stays). */
    fun modIncoming(data: File): List<File> =
        data.listFiles { file -> file.isDirectory && file.name.startsWith(MOD_INCOMING) }?.toList() ?: emptyList()

    /** A build's error from a full device (ENOSPC: "No space left on device (os error 28)" from the importer). */
    fun isNoSpace(error: String): Boolean =
        error.contains("os error 28") || error.contains("ENOSPC") || error.contains("No space left", ignoreCase = true)

    /** A copy's failure from a full device: ENOSPC in its message or any cause's (the write's ErrnoException). */
    @JvmStatic
    fun isNoSpace(error: Throwable): Boolean = generateSequence(error) { it.cause }.take(16).any { isNoSpace(it.message.orEmpty()) }
}
