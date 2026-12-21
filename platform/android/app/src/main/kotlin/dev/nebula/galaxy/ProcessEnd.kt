// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

/** Waiting for a process to end: `alive` is asked every POLL_MS, up to TIMEOUT_MS. */
object ProcessEnd {
    const val POLL_MS = 20L
    const val TIMEOUT_MS = 5_000L

    /** True when the process ended in time (or there was none to wait for). */
    fun waitFor(
        pid: Int,
        alive: (Int) -> Boolean,
        now: () -> Long = System::currentTimeMillis,
        sleep: (Long) -> Unit = Thread::sleep,
    ): Boolean {
        if (pid <= 0) return true
        val end = now() + TIMEOUT_MS
        while (alive(pid)) {
            if (now() >= end) return false
            sleep(POLL_MS)
        }
        return true
    }
}
