// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * The share sheet reads the file it offers, so it needs the read permission as the app picked in it does. Android hands
 * one on for an intent's clip, not for its extras: ShareFile sets both, and nothing else in the app shares a file.
 */
class ShareFileTest {
    private val sources = File("src/main").walkTopDown()
        .filter { it.isFile && (it.name.endsWith(".kt") || it.name.endsWith(".java")) }.toList()

    private fun filesWith(pattern: String) = sources.filter { Regex(pattern).containsMatchIn(it.readText()) }.map { it.name }.toSet()

    @Test
    fun aFileIsSharedInOnePlaceOnly() {
        assertTrue("the app's sources are found from ${File(".").absolutePath}", sources.any { it.name == "LauncherActivity.kt" })
        assertEquals("the share sheet", setOf("ShareFile.kt"), filesWith("""createChooser\("""))
        assertEquals("a file sent to another app", setOf("ShareFile.kt"), filesWith("""putExtra\(\s*(android\.content\.)?Intent\.EXTRA_STREAM"""))
        // The clipboard gives the permission itself, to the app that pastes.
        assertEquals("an address of the app's own files", setOf("ShareFile.kt", "ClipboardBridge.java"), filesWith("""getUriForFile\("""))
    }

    @Test
    fun theSharedFileIsReadableByTheSheet() {
        val share = sources.single { it.name == "ShareFile.kt" }.readText()
        assertTrue("its address in the clip", Regex("""clipData = ClipData\.new(Raw)?Uri\([^)]*uri\)""").containsMatchIn(share))
        assertTrue("with the read permission", share.contains(".addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)"))
        val set = share.indexOf("clipData = ")
        assertTrue("before the sheet is made of it", set in 0 until share.indexOf("return Intent.createChooser("))
    }
}
