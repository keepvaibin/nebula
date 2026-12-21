// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.app.Activity
import android.app.ActivityManager
import android.content.Intent
import android.os.Bundle
import android.util.Log
import androidx.core.content.IntentCompat

/**
 * The game's restart (GameActivity.restartGame), in the launcher's process. The game asks for it and ends its own
 * process; this waits until that process is gone (the native game runs once per process), then starts the game again in
 * this task as Play does (GameLaunch): the launcher stays underneath, the last-run check watches the new run, and a
 * selected graphics driver's start is marked again (P-020, P-099).
 */
class RestartActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val pid = intent.getIntExtra(EXTRA_PID, 0)
        val game = IntentCompat.getParcelableExtra(intent, EXTRA_GAME, Intent::class.java)
        val activities = getSystemService(ActivityManager::class.java)
        Thread({
            val ended = ProcessEnd.waitFor(pid, { p -> activities.runningAppProcesses.orEmpty().any { it.pid == p } })
            if (!ended) {
                Log.w("Nebula", "the game's process $pid had not ended after ${ProcessEnd.TIMEOUT_MS} ms; starting anyway")
            }
            runOnUiThread {
                if (!isDestroyed) {
                    startActivity(GameLaunch.intent(this, game))
                    finish()
                    @Suppress("DEPRECATION")
                    overridePendingTransition(0, 0)
                }
            }
        }, "Nebula Restart").start()
    }

    companion object {
        const val EXTRA_PID = "nebula.restart.pid"
        const val EXTRA_GAME = "nebula.restart.game"
    }
}
