// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.content.Context
import java.io.File

/**
 * Settings > Controllers > Reset to touch controls: the game starts with the on-screen controls next time, whatever
 * input mode it saved. For a player whose controller is gone and who cannot reach the game's own settings. It writes
 * input_mode=phone into the game's runtime_settings.ini (runtime_settings.cpp reads it at start) and keeps every other
 * line as it was.
 */
object TouchControls {
    private val INPUT_MODE = Regex("""^\s*input_mode\s*=.*$""")

    fun settingsFile(context: Context): File = File(GameFiles.data(context), "runtime_settings.ini")

    /** The file's text with input_mode=phone: the line replaced where it is (every such line), or added at the end. */
    fun withTouch(text: String): String {
        val lines = if (text.isEmpty()) mutableListOf() else text.split('\n').toMutableList()
        if (lines.isNotEmpty() && lines.last().isEmpty()) lines.removeAt(lines.size - 1)
        var found = false
        for (i in lines.indices) {
            if (INPUT_MODE.matches(lines[i].trimEnd('\r'))) {
                lines[i] = if (lines[i].endsWith('\r')) "input_mode=phone\r" else "input_mode=phone"
                found = true
            }
        }
        if (!found) lines += "input_mode=phone"
        return lines.joinToString("\n", postfix = "\n")
    }

    /** Writes the file (through a new one put in its place). False when it could not be written. */
    fun reset(file: File): Boolean = runCatching {
        val text = if (file.isFile) file.readText() else ""
        val next = File(file.path + ".new")
        next.writeText(withTouch(text))
        if (!next.renameTo(file)) {
            next.delete()
            error("not replaced")
        }
        true
    }.getOrDefault(false)
}
