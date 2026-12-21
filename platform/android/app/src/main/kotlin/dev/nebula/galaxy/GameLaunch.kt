// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.content.Context
import android.content.Intent

/**
 * Starting the game, from Play (LauncherModel.launchGame) and from a restart (RestartActivity): the start time the
 * launcher's last-run check reads, and the selected graphics driver's arguments with its "starting" mark written again.
 */
object GameLaunch {
    const val LAUNCHED_AT = "launchedAt"

    /** `from`: a start to repeat, whose extras it keeps (a test run's, a profiling run's); null for Play's. */
    fun intent(context: Context, from: Intent? = null): Intent {
        GameFiles.launcher(context).edit().putLong(LAUNCHED_AT, System.currentTimeMillis()).commit()
        return (if (from != null) Intent(from) else Intent())
            .setClass(context, GameActivity::class.java)
            .setFlags(0)
            .putStringArrayListExtra(GpuDrivers.EXTRA, ArrayList(GpuDrivers.launchArguments(context)))
    }
}
