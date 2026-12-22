// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.file.Files
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

/** Play during an import, a second start of the app beside a running one, and a save that is not whole. */
class ImportGateTest {
    private fun file(parent: File, path: String, text: String): File =
        File(parent, path).also { it.parentFile!!.mkdirs(); it.writeText(text) }

    @Test
    fun playWaitsForEveryImport() {
        assertNull(ImportGate.playRefusal(discImport = false))
        assertNotNull("the disc's import", ImportGate.playRefusal(discImport = true))
        ImportGate.enter()
        ImportGate.enter()
        assertNotNull("a save import", ImportGate.playRefusal(discImport = false))
        ImportGate.leave()
        assertNotNull("a second import still runs", ImportGate.playRefusal(discImport = false))
        ImportGate.leave()
        assertNull(ImportGate.playRefusal(discImport = false))
    }

    // Open with, Share and a Home screen shortcut start a second launcher in the same process, which starts as the
    // first did: the running import's copies are its own.
    @Test
    fun aSecondStartLeavesARunningImportAlone() {
        val data = Files.createTempDirectory("second-start").toFile()
        val saves = File(data, "saves")
        file(saves, "RMGE/Nebula.sav", "current")
        val old = file(data, ".mod-incoming-1/pack.zip", "left by an app that was ended")
        Leftovers.atStart(data, saves)
        Leftovers.await()
        assertTrue("the first start clears what was left", !old.exists())

        val mod = file(data, ".mod-incoming-2/pack.zip", "being copied")
        val staged = file(data, ".save-incoming-3/saves/RMGE/Nebula.sav", "staged")
        val aside = file(data, ".saves-replaced-4/RMGE/Nebula.sav", "moved aside")
        Leftovers.atStart(data, saves)
        Thread.sleep(1500)
        for (kept in listOf(mod, staged, aside)) assertTrue(kept.path, kept.exists())
    }

    // Nebula.sav: "NBSV", the version, the CRC-32 of all after the header, the file count; a row of a 16-byte name and
    // a size per file; the files (SaveDataHandler.cpp).
    private fun nebulaSave(version: Int = 5): ByteArray {
        val body = ByteBuffer.allocate(20 + 8).order(ByteOrder.LITTLE_ENDIAN)
        body.put("mario1".toByteArray().copyOf(16)).putInt(8).put("starbits".toByteArray())
        val crc = CRC32().apply { update(body.array()) }.value
        return ByteBuffer.allocate(16 + body.capacity()).order(ByteOrder.LITTLE_ENDIAN)
            .put("NBSV".toByteArray()).putInt(version).putInt(crc.toInt()).putInt(1).put(body.array()).array()
    }

    @Test
    fun aWholeSaveIsTaken() {
        assertNull(SaveTransfer.saveProblem("Nebula.sav", nebulaSave()))
        assertNull(SaveTransfer.saveProblem("Nebula.sav.1", nebulaSave(version = 4)))
    }

    @Test
    fun aDamagedSaveIsRefused() {
        val good = nebulaSave()
        val flipped = good.copyOf().also { it[it.size - 1] = (it.last().toInt() xor 1).toByte() }
        assertNotNull("a changed byte", SaveTransfer.saveProblem("Nebula.sav", flipped))
        assertNotNull("cut off", SaveTransfer.saveProblem("Nebula.sav", good.copyOf(good.size - 5)))
        assertNotNull("only its tag", SaveTransfer.saveProblem("Nebula.sav", good.copyOf(16)))
        // A table that names more than the file holds, with a check that fits the bytes.
        val long = good.copyOf()
        ByteBuffer.wrap(long).order(ByteOrder.LITTLE_ENDIAN).putInt(32, 4096)
        val crc = CRC32().apply { update(long, 16, long.size - 16) }.value
        ByteBuffer.wrap(long).order(ByteOrder.LITTLE_ENDIAN).putInt(8, crc.toInt())
        assertNotNull("a file past the end", SaveTransfer.saveProblem("Nebula.sav", long))
        assertNotNull("a later format", SaveTransfer.saveProblem("Nebula.sav", nebulaSave(version = 6)))
        assertEquals(R.string.NotNebulaSave, SaveTransfer.saveProblem("Nebula.sav", "not a save".toByteArray()))
    }

    // The way back: the newest copy taken before an import takes the saves' place, and those are copied first.
    @Test
    fun theSavesFromBeforeTheImportComeBack() {
        val data = Files.createTempDirectory("put-back").toFile()
        val saves = File(data, "saves")
        file(saves, "RMGE/Nebula.sav", "imported")
        val backups = File(data, "save-backups")
        zipOf(File(backups, "Saves before import 2026-12-20 100000-000.zip"), "older")
        zipOf(File(backups, "Saves before import 2026-12-21 100000-000.zip"), "before the import")
        assertNotNull(SaveTransfer.restoreNewest(data, saves) { "failed $it" })
        assertEquals("before the import", File(saves, "RMGE/Nebula.sav").readText())
        val copies = backups.listFiles()!!.filter { it.name.endsWith(".zip") }.sortedBy { it.name }
        assertEquals("the saves that were in place are copied", 3, copies.size)
        ZipInputStream(copies.last().inputStream()).use { zip ->
            assertEquals("RMGE/Nebula.sav", zip.nextEntry?.name)
            assertEquals("imported", zip.readBytes().decodeToString())
        }
    }

    @Test
    fun noCopyNoChange() {
        val data = Files.createTempDirectory("put-back-none").toFile()
        val save = file(data, "saves/RMGE/Nebula.sav", "current")
        assertNull(SaveTransfer.restoreNewest(data, File(data, "saves")) { "failed $it" })
        assertEquals("current", save.readText())
    }

    private fun zipOf(zip: File, save: String) {
        zip.parentFile!!.mkdirs()
        ZipOutputStream(zip.outputStream()).use {
            it.putNextEntry(ZipEntry("RMGE/Nebula.sav"))
            it.write(save.toByteArray())
        }
    }
}
