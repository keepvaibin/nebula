// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

/** Reset to touch controls (TouchControls): input_mode=phone, every other setting as it was. */
class TouchControlsTest {
    @Test
    fun theInputModeLineIsReplaced() {
        assertEquals("menu_text_size=130\ninput_mode=phone\ncontrols_version=2\n",
            TouchControls.withTouch("menu_text_size=130\ninput_mode=controller\ncontrols_version=2\n"))
        assertEquals("input_mode=phone\n", TouchControls.withTouch("input_mode = wii_remote"))
        assertEquals("a=1\r\ninput_mode=phone\r\n", TouchControls.withTouch("a=1\r\ninput_mode=keyboard_mouse\r\n"))
    }

    @Test
    fun aFileWithoutOneGetsIt() {
        assertEquals("input_mode=phone\n", TouchControls.withTouch(""))
        assertEquals("vsync=1\ninput_mode=phone\n", TouchControls.withTouch("vsync=1\n"))
        // A setting whose name only contains the words is not the input mode.
        assertEquals("old_input_mode=controller\ninput_mode=phone\n", TouchControls.withTouch("old_input_mode=controller\n"))
    }

    @Test
    fun theFileIsWritten() {
        val folder = Files.createTempDirectory("touch").toFile()
        val file = File(folder, "runtime_settings.ini")
        assertTrue(TouchControls.reset(file))
        assertEquals("input_mode=phone\n", file.readText())
        file.writeText("input_mode=controller\nmenu_text_size=130\n")
        assertTrue(TouchControls.reset(file))
        assertEquals("input_mode=phone\nmenu_text_size=130\n", file.readText())
        assertTrue(!File(folder, "runtime_settings.ini.new").exists())
        folder.deleteRecursively()
    }
}
