// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import androidx.annotation.StringRes
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue

/**
 * The imports under way, as the whole process sees them: the game reads what they write, so Play waits for them, in
 * this launcher and in any other one a second start of the app made beside it (Open with, Share, a shortcut).
 */
object ImportGate {
    private var count by mutableIntStateOf(0)

    /** An import is writing: Play is closed. Read while composing, the screen follows it. */
    val busy: Boolean get() = count > 0

    /** Why the game may not start now, as the text that says it; null when it may. [discImport]: the disc's import runs. */
    @StringRes
    fun playRefusal(discImport: Boolean): Int? = if (busy || discImport) R.string.PlayAfterImport else null

    @Synchronized
    fun enter() {
        count++
    }

    @Synchronized
    fun leave() {
        count--
    }
}
