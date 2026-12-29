// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

/**
 * Setup's files (GameSwap) on the JVM: setting up again keeps the game in place until the new one is whole (P-094),
 * and a cut-off setup's leftovers are found and given back (P-095).
 */
class GameSwapTest {
    private fun folder(): File = Files.createTempDirectory("gameswap").toFile()

    private fun installed(folder: File, text: String) {
        File(folder, GameSwap.PAK).writeText(text)
        File(folder, GameSwap.INSTALL).writeText(record(text))
    }

    // A record as Install.store writes it: the game and its pak's size.
    private fun record(text: String) = "gameId=$text\nbytes=${text.length}\n"

    @Test
    fun roomForBothBuildsBeside() {
        assertEquals(GameSwap.Room.BESIDE, GameSwap.room(free = 10, inPlace = 4, needed = 5))
        assertEquals(GameSwap.Room.REPLACE_FIRST, GameSwap.room(free = 3, inPlace = 4, needed = 5))
        assertEquals(GameSwap.Room.NONE, GameSwap.room(free = 0, inPlace = 4, needed = 5))
    }

    @Test
    fun aFailedSetupKeepsTheGameInPlace() {
        val folder = folder()
        installed(folder, "old")
        File(folder, GameSwap.NEW).writeText("half a new game")
        GameSwap.abandon(folder)
        assertEquals("old", File(folder, GameSwap.PAK).readText())
        assertTrue(File(folder, GameSwap.INSTALL).isFile)
        assertFalse(File(folder, GameSwap.NEW).exists())
        folder.deleteRecursively()
    }

    @Test
    fun aWholeNewGameTakesThePlace() {
        val folder = folder()
        installed(folder, "old")
        File(folder, GameSwap.NEW).writeText("new")
        var recordSeesPak = ""
        assertTrue(GameSwap.commit(folder) { file ->
            recordSeesPak = File(folder, GameSwap.PAK).readText()
            file.writeText(record("new"))
        })
        // The record is written while the game in place and its record are still whole.
        assertEquals("old", recordSeesPak)
        assertEquals("new", File(folder, GameSwap.PAK).readText())
        assertEquals(record("new"), File(folder, GameSwap.INSTALL).readText())
        assertFalse(File(folder, GameSwap.NEW).exists())
        assertFalse(File(folder, GameSwap.INSTALL_NEW).exists())
        folder.deleteRecursively()
    }

    @Test
    fun aPakThatCannotBeReplacedKeepsTheGameInPlaceWithItsRecord() {
        val folder = folder()
        // game.pak a folder with a file in it: the rename over it fails.
        File(folder, GameSwap.PAK).mkdirs()
        File(folder, "${GameSwap.PAK}/in-use").writeText("x")
        File(folder, GameSwap.INSTALL).writeText(record("old"))
        File(folder, GameSwap.NEW).writeText("new")
        assertFalse(GameSwap.commit(folder) { file -> file.writeText(record("new")) })
        assertEquals(record("old"), File(folder, GameSwap.INSTALL).readText())
        assertFalse(File(folder, GameSwap.INSTALL_NEW).exists())
        folder.deleteRecursively()
    }

    @Test
    fun aSwapCutAfterThePaksRenameIsFinishedByTheNextSweep() {
        val folder = folder()
        installed(folder, "old")
        File(folder, GameSwap.INSTALL_NEW).writeText(record("newer"))
        File(folder, GameSwap.PAK).writeText("newer")  // game.pak.new renamed over it, then the app ended
        assertEquals(0L, GameSwap.sweep(folder))
        assertEquals("newer", File(folder, GameSwap.PAK).readText())
        assertEquals(record("newer"), File(folder, GameSwap.INSTALL).readText())
        assertFalse(File(folder, GameSwap.INSTALL_NEW).exists())
        folder.deleteRecursively()
    }

    @Test
    fun aSwapCutBeforeThePaksRenameKeepsTheGameInPlace() {
        val folder = folder()
        installed(folder, "old")
        File(folder, GameSwap.NEW).writeText("old")  // a new pak of the same size, not yet swapped in
        File(folder, GameSwap.INSTALL_NEW).writeText(record("old").replace("gameId=old", "gameId=other"))
        assertEquals(3L, GameSwap.sweep(folder))
        assertEquals("old", File(folder, GameSwap.PAK).readText())
        assertEquals(record("old"), File(folder, GameSwap.INSTALL).readText())
        assertFalse(File(folder, GameSwap.INSTALL_NEW).exists())
        assertFalse(File(folder, GameSwap.NEW).exists())
        folder.deleteRecursively()
    }

    @Test
    fun aCutOffSetupIsSweptAndItsRoomCounts() {
        val folder = folder()
        installed(folder, "old")
        File(folder, GameSwap.NEW).writeText("half")
        assertEquals(3L + record("old").length + 4L, GameSwap.reclaimable(folder))
        assertEquals(4L, GameSwap.sweep(folder))
        assertEquals("old", File(folder, GameSwap.PAK).readText())

        // A setup cut while the importer built the new game: its file (not yet game.pak.new) counts and goes too.
        File(folder, GameSwap.IMPORTING).writeText("a fifth")
        assertEquals(3L + record("old").length + 7L, GameSwap.reclaimable(folder))
        assertEquals(7L, GameSwap.sweep(folder))
        assertFalse(File(folder, GameSwap.IMPORTING).exists())
        assertEquals(".game.pak.new.importing", GameSwap.IMPORTING)

        // A first setup cut off: a game.pak with no install file.
        File(folder, GameSwap.INSTALL).delete()
        assertEquals(3L, GameSwap.sweep(folder))
        assertFalse(File(folder, GameSwap.PAK).exists())
        folder.deleteRecursively()
    }

    @Test
    fun theDiscsHashMovesAndGoesWithItsPak() {
        val folder = folder()
        val hash = File(folder, GameSwap.HASH)
        val newHash = File(folder, GameSwap.NEW_HASH)
        assertEquals("game.pak.new.rahash", GameSwap.NEW_HASH)
        installed(folder, "old")
        hash.writeText("old hash")

        // A failed setup: the game in place keeps its hash.
        File(folder, GameSwap.NEW).writeText("half")
        newHash.writeText("new hash")
        GameSwap.abandon(folder)
        assertFalse(newHash.exists())
        assertEquals("old hash", hash.readText())

        // A whole new game brings its own.
        File(folder, GameSwap.NEW).writeText("new")
        newHash.writeText("new hash")
        assertTrue(GameSwap.commit(folder) { file -> file.writeText(record("new")) })
        assertEquals("new hash", hash.readText())
        assertFalse(newHash.exists())

        // One without a hash does not keep the earlier one's.
        File(folder, GameSwap.NEW).writeText("third")
        assertTrue(GameSwap.commit(folder) { file -> file.writeText(record("third")) })
        assertFalse(hash.exists())
        assertFalse(newHash.exists())

        // Cut between the pak's rename and the hash's: the next sweep finishes both.
        hash.writeText("stale")
        newHash.writeText("cut hash")
        File(folder, GameSwap.PAK).writeText("cut")
        File(folder, GameSwap.INSTALL_NEW).writeText(record("cut"))
        GameSwap.sweep(folder)
        assertEquals("cut hash", hash.readText())
        assertFalse(newHash.exists())

        GameSwap.removeInPlace(folder)
        assertFalse(hash.exists())
        folder.deleteRecursively()
    }

    @Test
    fun aModImportsLeftoverCopiesAreFound() {
        val data = folder()
        File(data, "${GameSwap.MOD_INCOMING}123").mkdirs()
        File(data, "${GameSwap.MOD_INCOMING}123/pack.zip").writeText("half")
        File(data, "saves").mkdirs()
        File(data, "${GameSwap.MOD_INCOMING}file").writeText("not a folder")
        assertEquals(listOf("${GameSwap.MOD_INCOMING}123"), GameSwap.modIncoming(data).map { it.name })
        data.deleteRecursively()
    }

    @Test
    fun aFullDeviceIsKnown() {
        assertTrue(GameSwap.isNoSpace("game.pak cannot be written: No space left on device (os error 28)"))
        assertTrue(GameSwap.isNoSpace("write failed: ENOSPC (No space left on device)"))
        assertFalse(GameSwap.isNoSpace("the disc image is not a Wii disc"))
    }

    /** A picked document's copy that failed (P-342): a full device is known by ENOSPC in the failure or its causes. */
    @Test
    fun aCopyFailedForWantOfRoomIsKnown() {
        val write = java.io.IOException("write failed: ENOSPC (No space left on device)")
        assertTrue(GameSwap.isNoSpace(write))
        assertTrue(GameSwap.isNoSpace(java.io.IOException("the copy failed", write)))
        assertTrue(GameSwap.isNoSpace(RuntimeException(java.io.IOException(null, write))))
        assertFalse(GameSwap.isNoSpace(java.io.FileNotFoundException("open failed: EACCES (Permission denied)")))
        assertFalse(GameSwap.isNoSpace(java.io.IOException(null, null)))
    }

    // Android ends an app for its memory or to save the battery: the next start says so, once.
    @Test
    fun aSetupCutOffByTheAppsEndIsToldOnce() {
        val folder = folder()
        installed(folder, "old")
        assertEquals("no setup ran", null, GameSwap.takeCutOff(folder))
        GameSwap.begin(folder, 1234L)
        File(folder, GameSwap.IMPORTING).writeText("a fifth")
        // The app ended here. The next start gives the room back, then asks.
        assertEquals(7L, GameSwap.sweep(folder))
        assertEquals(1234L, GameSwap.takeCutOff(folder))
        assertEquals("told once", null, GameSwap.takeCutOff(folder))
        assertEquals("the game in place stays", "old", File(folder, GameSwap.PAK).readText())
        // One that ended by itself has nothing to tell.
        GameSwap.begin(folder, 5678L)
        GameSwap.end(folder)
        assertEquals(null, GameSwap.takeCutOff(folder))
        // A mark cut while it was written still says that a setup was cut off.
        File(folder, GameSwap.RUNNING).writeText("")
        assertEquals(0L, GameSwap.takeCutOff(folder))
        folder.deleteRecursively()
    }

    @Test
    fun aSetupAndroidStoppedIsNotCalledCancelled() {
        fun why(error: String, stopped: Boolean, cancelled: Boolean) = GameSwap.unfinished(error, stopped, cancelled)
        assertEquals(GameSwap.Unfinished.STOPPED_BY_ANDROID, why("the import was cancelled", stopped = true, cancelled = true))
        assertEquals(GameSwap.Unfinished.CANCELLED, why("the import was cancelled", stopped = false, cancelled = true))
        assertEquals(GameSwap.Unfinished.NO_SPACE, why("No space left on device (os error 28)", stopped = false, cancelled = false))
        assertEquals(GameSwap.Unfinished.FAILED, why("a damaged file", stopped = false, cancelled = false))
    }
}
