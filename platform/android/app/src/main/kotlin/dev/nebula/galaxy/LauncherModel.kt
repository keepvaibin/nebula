// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.app.ActivityManager
import android.app.Application
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONObject

/** Saves handed to Nebula, and the file's name. */
data class SharedSaves(val uri: Uri, val name: String)

/** What the importer found in a disc image (crates/nebula-import identify). */
data class DiscIdentity(
    val supported: Boolean,
    val gameId: String,
    val title: String,
    val format: String,
    val message: String,
) {
    companion object {
        fun parse(json: String): DiscIdentity {
            val o = JSONObject(json)
            return DiscIdentity(
                supported = o.optBoolean("supported"),
                gameId = o.optString("gameId"),
                title = o.optString("title"),
                format = o.optString("format"),
                message = o.optString("message"),
            )
        }
    }
}

/** The chosen disc image: its name and size, and once read, what it is. */
data class DiscPick(val uri: Uri, val name: String, val bytes: Long, val identity: DiscIdentity? = null)

/** How the last run of the game ended, when it did not end by the player's choice. */
data class GameExit(val title: String, val message: String, val hasLog: Boolean)

enum class Screen { Welcome, Disc, Import, Home, Settings, MotionTest, About, Licenses }

class LauncherModel(application: Application) : AndroidViewModel(application) {
    private val app = application

    var install by mutableStateOf(Install.read(app))
        private set

    /** The game set up by an earlier Nebula needs setting up again (Install.outdated). */
    var outdated by mutableStateOf(Install.outdated(app))
        private set
    var screen by mutableStateOf(if (install != null) Screen.Home else Screen.Welcome)
    var disc by mutableStateOf<DiscPick?>(null)
        private set
    var gameExit by mutableStateOf<GameExit?>(null)
    var freeBytes by mutableStateOf(Storage.freeBytes(app))
        private set
    var saveBytes by mutableStateOf(0L)
        private set
    var license by mutableStateOf<License?>(null)

    /** The next run records diagnostics in its log, to share after it. */
    var recordNextRun by mutableStateOf(GameFiles.recordNextRun(application))
        private set

    /** The graphics drivers the player imported, and the one the game starts with (null: the system's). */
    var gpuDrivers by mutableStateOf(GpuDrivers.list(application))
        private set
    var gpuDriver by mutableStateOf(GpuDrivers.selected(application))
        private set

    /** A driver import under way. */
    var driverBusy by mutableStateOf(false)
        private set

    /** Why the last driver import failed, shown until the player closes it. */
    var driverError by mutableStateOf<String?>(null)

    fun selectDriver(driver: GpuDriver?) {
        GpuDrivers.select(app, driver)
        gpuDriver = GpuDrivers.selected(app)
    }

    fun removeDriver(driver: GpuDriver) {
        GpuDrivers.remove(app, driver)
        gpuDrivers = GpuDrivers.list(app)
        gpuDriver = GpuDrivers.selected(app)
    }

    /** A driver package from a file the player picked; selected once it is in. */
    fun importDriver(uri: Uri) {
        if (driverBusy) return
        driverBusy = true
        viewModelScope.launch(Dispatchers.IO) {
            Leftovers.await()
            val failure = runCatching { GpuDrivers.import(app, uri) }.exceptionOrNull()
            withContext(Dispatchers.Main) {
                driverBusy = false
                gpuDrivers = GpuDrivers.list(app)
                gpuDriver = GpuDrivers.selected(app)
                if (failure != null) driverError = failure.message ?: app.getString(R.string.FileUnreadable)
            }
        }
    }

    /** The mod import under way (its share done, 0 to 1), or null. */
    var modProgress by mutableStateOf<Float?>(null)
        private set

    /** How the last mod import ended, shown until the player closes it. */
    var modResult by mutableStateOf<ModImportResult?>(null)

    // Mods waiting for the one under way (several dropped at once), and how those before them ended.
    private val modQueue = ArrayDeque<Uri>()
    private val modResults = ArrayList<Pair<String, ModImportResult>>()

    /** A mod or texture pack from a file the player picked, in the background; the game shows it under Mods. */
    fun importMod(uri: Uri) {
        if (modProgress != null) {
            modQueue.addLast(uri)
            return
        }
        // Counted once for the files waiting behind it too (importMod calls itself for the next).
        if (modResults.isEmpty()) ImportGate.enter()
        modProgress = 0f
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        Thread {
            Leftovers.await()
            // The running game reads the mods folder and writes mods.ini: none is added under it.
            val result = if (SaveTransfer.gameRunning(app)) {
                ModImportResult(false, "", "", "", app.getString(R.string.CloseGameFirst), app.getString(R.string.GameRunning))
            } else runCatching {
                ModImport.import(app, uri) { share -> main.post { if (modProgress != null) modProgress = share } }
            }.getOrElse { ModImportResult(false, "", "", "", it.message ?: app.getString(R.string.FileUnreadable)) }
            val file = DropKind.nameAndSize(app, uri).first
            main.post {
                modProgress = null
                modResults += file to result
                val next = modQueue.removeFirstOrNull()
                if (next != null) {
                    importMod(next)
                } else {
                    modResult = if (modResults.size == 1) modResults[0].second else together(modResults)
                    modResults.clear()
                    ImportGate.leave()
                }
            }
        }.start()
    }

    // Several imports as one answer: the mods made ready, then each file that was not, with its reason.
    private fun together(results: List<Pair<String, ModImportResult>>): ModImportResult {
        val ready = results.filter { it.second.ok }.map { it.second.name }
        val failed = results.filter { !it.second.ok }.map { "${it.first}: ${it.second.message}" }
        val title = when {
            failed.isEmpty() -> app.getString(R.string.ModsReady, ready.size)
            ready.isEmpty() -> app.getString(R.string.ModsNoneReady)
            else -> app.getString(R.string.ModsSomeReady, ready.size, results.size)
        }
        val parts = ArrayList<String>()
        if (ready.isNotEmpty()) parts += app.getString(R.string.ModsReadyText, ready.joinToString(", "))
        if (failed.isNotEmpty()) parts += failed.joinToString("\n")
        return ModImportResult(failed.isEmpty(), "", "", "", parts.joinToString("\n\n"), title)
    }

    /**
     * Files dragged onto the launcher from another app, each to the importer its picker would use (DropKind): a disc
     * image to setup (the first; setup takes one), saves to Import saves (the first), Mii files to Import Miis, the
     * rest to the mod importer one after another.
     */
    fun dropped(uris: List<Uri>) {
        if (uris.isEmpty() || screen == Screen.Import) return
        viewModelScope.launch(Dispatchers.IO) {
            val kinds = uris.groupBy { runCatching { DropKind.of(app, it) }.getOrDefault(DropKind.Mod) }
            // Saves another app handed to Nebula replace the player's only after a yes (Settings > Import saves asks its own).
            val saves = kinds[DropKind.Saves]?.firstOrNull()
            val replaces = saves != null && SaveTransfer.hasSaves(app)
            val savesName = saves?.let { DropKind.nameAndSize(app, it).first }.orEmpty()
            withContext(Dispatchers.Main) {
                kinds[DropKind.Disc]?.firstOrNull()?.let {
                    choose(it)
                    return@withContext
                }
                if (install == null) {
                    transferResult = TransferResult(false, app.getString(R.string.SetUpFirstTitle), app.getString(R.string.SetUpFirstText))
                    return@withContext
                }
                if (saves != null) {
                    if (replaces) sharedSaves = SharedSaves(saves, savesName) else importSaves(saves)
                }
                kinds[DropKind.Miis]?.let { importMiis(it) }
                // An app with no mod support takes no mod.
                if (BuildConfig.MODS) kinds[DropKind.Mod]?.forEach { importMod(it) }
            }
        }
    }

    /** Saves shared to Nebula or dropped on it, waiting for the player's yes before they replace the ones there. */
    var sharedSaves by mutableStateOf<SharedSaves?>(null)

    /** A save export or import under way. */
    var saveBusy by mutableStateOf(false)
        private set

    /** How the last save or Mii move ended, shown until the player closes it. */
    var transferResult by mutableStateOf<TransferResult?>(null)

    /** A Mii import under way. */
    var miiBusy by mutableStateOf(false)
        private set

    /** The Miis the game's icon picker shows (null before the game has made its Mii file). */
    var miiCount by mutableStateOf<Int?>(null)
        private set

    fun refreshMiis() {
        viewModelScope.launch(Dispatchers.IO) {
            val count = runCatching { MiiImport.count(app) }.getOrNull()
            withContext(Dispatchers.Main) { miiCount = count }
        }
    }

    /** The Miis in the files at [uris], for the game to add at its next start. */
    fun importMiis(uris: List<Uri>) {
        if (miiBusy || uris.isEmpty()) return
        miiBusy = true
        ImportGate.enter()
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        Thread {
            val result = runCatching { MiiImport.import(app, uris) }
                .getOrElse { TransferResult(false, app.getString(R.string.MiisFailed), it.message ?: app.getString(R.string.UnknownError)) }
            main.post {
                ImportGate.leave()
                miiBusy = false
                transferResult = result
            }
        }.start()
    }

    /** Every save as one .zip at [uri] (the place the player chose). */
    /** Export saves: [choose] asks where only when there are saves to write; otherwise the player reads why not. */
    fun startExport(choose: () -> Unit) {
        if (saveBusy) return
        viewModelScope.launch(Dispatchers.IO) {
            val any = SaveTransfer.hasSaves(app)
            withContext(Dispatchers.Main) {
                if (any) choose() else transferResult = SaveTransfer.noSavesYet(app)
            }
        }
    }

    fun exportSaves(uri: Uri) = transferSaves(imports = false) { SaveTransfer.export(app, uri) }

    /** The saves in the file at [uri] in place of the game's (the saves in place are backed up first). */
    fun importSaves(uri: Uri) = transferSaves(imports = true) { SaveTransfer.import(app, uri, install?.gameId.orEmpty()) }

    /** The saves as they were before the last import. */
    fun putBackSaves() = transferSaves(imports = true) { SaveTransfer.putBack(app) }

    /** The newest copy taken before an import (Settings offers to put it back), or null. */
    var saveBackup by mutableStateOf<java.io.File?>(null)
        private set

    fun refreshSaveBackup() {
        viewModelScope.launch(Dispatchers.IO) {
            val newest = SaveTransfer.newestBackup(GameFiles.data(app))
            withContext(Dispatchers.Main) { saveBackup = newest }
        }
    }

    // A thread of its own, as the mod import's: it runs to its end though its launcher goes, and opens Play again then.
    private fun transferSaves(imports: Boolean, work: () -> TransferResult) {
        if (saveBusy) return
        saveBusy = true
        if (imports) ImportGate.enter()
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        Thread {
            var result: TransferResult? = null
            try {
                Leftovers.await()
                result = runCatching(work).getOrElse {
                    TransferResult(false, app.getString(R.string.SavesFailed), it.message ?: app.getString(R.string.UnknownError))
                }
            } finally {
                if (imports) main.post { ImportGate.leave() }
            }
            val saves = Storage.saveBytes(app)
            val newest = SaveTransfer.newestBackup(GameFiles.data(app))
            main.post {
                saveBusy = false
                saveBytes = saves
                saveBackup = newest
                transferResult = result
            }
        }.start()
    }

    fun updateRecordNextRun(value: Boolean) {
        recordNextRun = value
        GameFiles.setRecordNextRun(app, value)
    }

    val imports = Imports.state

    init {
        // An import's copy the app's end cut off, and saves it moved aside (P-096). Off the main thread: a mod's copy
        // can be gigabytes; every import waits for it.
        Leftovers.atStart(GameFiles.data(app), GameFiles.saves(app))
        if (Imports.state.value is ImportState.Running) {
            screen = Screen.Import
        } else {
            // A setup the app's end cut off left its new game, or a game with no install file: room given back.
            Storage.sweepSetup(app)
            GameSwap.takeCutOff(GameFiles.pak(app).parentFile!!)?.let { began ->
                transferResult = TransferResult(false, app.getString(R.string.SetupFailed), app.getString(whySetupEnded(began)))
            }
        }
    }

    // Why the app ended during the setup that began then, as Android recorded it (Android 11 and later).
    private fun whySetupEnded(began: Long): Int {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) return R.string.SetupStopped
        val memory = app.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(app.packageName, 0, 8)
            .firstOrNull { it.processName == app.packageName && it.timestamp >= began }?.reason == ApplicationExitInfo.REASON_LOW_MEMORY
        return if (memory) R.string.SetupNoMemory else R.string.SetupStopped
    }

    /** A newer release to offer (Updates), over the launcher until the player answers. */
    var update by mutableStateOf<Release?>(null)
        private set

    /** The update's download and hand-over under way: its share done (0 to 1), or null. */
    var updateProgress by mutableStateOf<Float?>(null)
        private set

    /** Why the last Update did not reach Android's installer, shown in the prompt. */
    var updateFailure by mutableStateOf<UpdateFailure?>(null)
        private set

    /** Android lets no app install packages until the player allows it for Nebula. */
    var updateNeedsPermission by mutableStateOf(false)
        private set

    /** The check at start (Settings, Updates); on unless the player turns it off. */
    var updatesAtStart by mutableStateOf(Updates.enabled(application))
        private set

    private val updateCanceled = java.util.concurrent.atomic.AtomicBoolean(false)

    // Not now (or Skip) answered: no other prompt in this run.
    private var updateAnswered = false

    // Handed to Android's installer, waiting on its answer (onInstallAnswered).
    private var installing: Release? = null

    init {
        // The kept answer at once, the check's when it comes; it never holds up Play (a late answer is kept and
        // offered at the next start).
        offerUpdate(Updates.pending(app))
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        Updates.begin(app) { release -> main.post { offerUpdate(release) } }
        Updates.installAnswered = { failure -> onInstallAnswered(failure) }
    }

    // The installer did not install (declined, refused, blocked, no room, failed): the prompt again, with why. The
    // release stays kept, so the next start offers it too.
    private fun onInstallAnswered(failure: UpdateFailure?) {
        val release = installing ?: return
        installing = null
        if (failure == null) return
        updateAnswered = false
        updateNeedsPermission = false
        update = release
        updateFailure = failure
    }

    override fun onCleared() {
        Updates.installAnswered = null
        super.onCleared()
    }

    private fun offerUpdate(release: Release?) {
        // Installing replaces the app and ends a game running in its process: never offered meanwhile.
        if (release == null || updateAnswered || updateProgress != null || SaveTransfer.gameRunning(app)) return
        update = release
    }

    fun updateLater() {
        updateAnswered = true
        update = null
        updateFailure = null
        updateNeedsPermission = false
    }

    fun updateSkip() {
        update?.let { Updates.skip(app, it.version) }
        updateLater()
    }

    fun updateCancel() {
        updateCanceled.set(true)
    }

    fun updateNow() {
        val release = update ?: return
        if (updateProgress != null || SaveTransfer.gameRunning(app)) return
        if (!Updates.canInstall(app)) {
            updateNeedsPermission = true
            return
        }
        updateNeedsPermission = false
        updateFailure = null
        updateCanceled.set(false)
        updateProgress = 0f
        val main = android.os.Handler(android.os.Looper.getMainLooper())
        Thread({
            var shown = -1
            val result = runCatching {
                val apk = Updates.download(app, release, { bytes ->
                    // A step per percent reaches the screen, not one per piece read.
                    val percent = if (release.apkBytes > 0L) (bytes * 100L / release.apkBytes).toInt().coerceIn(0, 100) else 0
                    if (percent != shown) {
                        shown = percent
                        main.post { if (updateProgress != null) updateProgress = percent / 100f }
                    }
                }, updateCanceled::get)
                Updates.install(app, apk)
            }
            main.post {
                updateProgress = null
                result.onSuccess {
                    // Android's installer asks the player now (UpdateInstallReceiver) and replaces the app, or answers
                    // why not (onInstallAnswered).
                    installing = release
                    updateAnswered = true
                    update = null
                }
                result.onFailure { error ->
                    if (!updateCanceled.get()) updateFailure = (error as? UpdateException)?.failure ?: UpdateFailure.Download
                }
            }
        }, "nebula-update").start()
    }

    /** The system's "install unknown apps" switch for Nebula. */
    fun openInstallPermission(context: Context) {
        context.startActivity(
            Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${app.packageName}"))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
        )
    }

    fun updateUpdatesAtStart(on: Boolean) {
        updatesAtStart = on
        Updates.setEnabled(app, on)
        if (!on && updateProgress == null) update = null
    }

    fun back(): Boolean {
        screen = when (screen) {
            Screen.Disc -> if (install != null) Screen.Settings else Screen.Welcome
            Screen.Settings -> Screen.Home
            Screen.About -> Screen.Settings
            Screen.Licenses -> Screen.About
            Screen.MotionTest -> Screen.Settings
            else -> return false
        }
        return true
    }

    /** The launcher came to the front: the game may have just ended. */
    fun resumed() {
        install = Install.read(app)
        outdated = Install.outdated(app)
        freeBytes = Storage.freeBytes(app)
        recordNextRun = GameFiles.recordNextRun(app)
        viewModelScope.launch(Dispatchers.IO) {
            val saves = Storage.saveBytes(app)
            withContext(Dispatchers.Main) { saveBytes = saves }
        }
        if (install == null && screen == Screen.Home) screen = Screen.Welcome
        // Back from the system's settings with installing allowed: the prompt offers Update again.
        if (updateNeedsPermission && Updates.canInstall(app)) updateNeedsPermission = false
        checkLastRun()
    }

    fun choose(uri: Uri) {
        val resolver = app.contentResolver
        var name = uri.lastPathSegment ?: app.getString(R.string.DiscImage)
        var bytes = -1L
        runCatching {
            resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
                if (c.moveToFirst()) {
                    name = c.getString(0) ?: name
                    if (!c.isNull(1)) bytes = c.getLong(1)
                }
            }
        }
        disc = DiscPick(uri, name, bytes)
        freeBytes = Storage.freeBytes(app)
        screen = Screen.Disc
        viewModelScope.launch(Dispatchers.IO) {
            val identity = runCatching {
                resolver.openFileDescriptor(uri, "r")!!.use { DiscIdentity.parse(Importer.identify(it.fd)) }
            }.getOrElse { DiscIdentity(false, "", "", "", app.getString(R.string.DiscUnreadable, it.message.orEmpty())) }
            withContext(Dispatchers.Main) {
                if (disc?.uri == uri) disc = disc?.copy(identity = identity)
            }
        }
    }

    // The game in place is replaced, so its room counts; an outdated one's too (it is removed before the import).
    val roomBytes: Long
        get() = freeBytes + Storage.reclaimableBytes(app)

    val enoughSpace: Boolean
        get() = roomBytes >= Storage.roomNeeded

    /** Room for one game only: setup removes the game in place before it builds the new one (said on the screen). */
    val replacesFirst: Boolean
        get() = GameSwap.room(freeBytes, Storage.reclaimableBytes(app), Storage.roomNeeded) ==
            GameSwap.Room.REPLACE_FIRST

    fun startImport() {
        if (refusedWhileGameRuns()) return
        val pick = disc ?: return
        val identity = pick.identity ?: return
        // A store the game no longer reads only takes room the new one needs.
        if (outdated) {
            Storage.removeGame(app)
            outdated = false
        }
        Imports.start(app, pick.uri, identity, pick.name)
        screen = Screen.Import
    }

    fun importDone(play: Context?) {
        Imports.acknowledge()
        install = Install.read(app)
        outdated = Install.outdated(app)
        disc = null
        screen = if (install != null) Screen.Home else Screen.Welcome
        if (play != null && install != null) launchGame(play)
    }

    fun importRetry() {
        Imports.acknowledge()
        screen = Screen.Disc
    }

    fun removeGame() {
        if (refusedWhileGameRuns()) return
        Storage.removeGame(app)
        install = null
        freeBytes = Storage.freeBytes(app)
        screen = Screen.Welcome
    }

    // The running game reads game.pak: a launcher opened beside it (Open with, Share) neither deletes nor replaces it.
    private fun refusedWhileGameRuns(): Boolean {
        if (!SaveTransfer.gameRunning(app)) return false
        transferResult = TransferResult(false, app.getString(R.string.GameRunning), app.getString(R.string.CloseGameToChange))
        return true
    }

    /** Settings > Reset to touch controls: the next start uses the on-screen controls. Never while the game runs. */
    fun resetTouchControls() {
        if (refusedWhileGameRuns()) return
        transferResult = if (TouchControls.reset(TouchControls.settingsFile(app))) {
            TransferResult(true, app.getString(R.string.TouchResetTitle), app.getString(R.string.TouchResetText))
        } else {
            TransferResult(false, app.getString(R.string.TouchResetFailed), app.getString(R.string.TouchResetFailedText))
        }
    }

    /** From the launcher's activity, so the game joins its task and ends back here. */
    fun launchGame(activity: Context): Boolean {
        // The game reads what an import is writing: it starts after.
        ImportGate.playRefusal(Imports.state.value is ImportState.Running)?.let { why ->
            transferResult = TransferResult(false, app.getString(R.string.ImportRunning), app.getString(why))
            return false
        }
        activity.startActivity(GameLaunch.intent(activity))
        return true
    }

    private fun checkLastRun() {
        // The imported graphics driver showed no frame: the system's is selected again, and the player told why.
        GpuDrivers.failedStart(app)?.let { name ->
            gpuDrivers = GpuDrivers.list(app)
            gpuDriver = GpuDrivers.selected(app)
            GameFiles.launcher(app).edit().remove(GameLaunch.LAUNCHED_AT).apply()
            gameExit = GameExit(app.getString(R.string.DriverFailed), app.getString(R.string.DriverFailedText, name), GameFiles.log(app).isFile)
            return
        }
        val prefs = GameFiles.launcher(app)
        val launchedAt = prefs.getLong(GameLaunch.LAUNCHED_AT, 0L)
        if (launchedAt == 0L) return
        prefs.edit().remove(GameLaunch.LAUNCHED_AT).apply()
        val hasLog = GameFiles.log(app).isFile
        val error = GameFiles.lastError(app)
        if (error.isFile) {
            gameExit = GameExit(app.getString(R.string.GameCouldNotContinue), error.readText().trim().ifEmpty { app.getString(R.string.UnknownError) }, hasLog)
            error.delete()
            return
        }
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) return
        val activities = app.getSystemService(ActivityManager::class.java)
        val exit = activities.getHistoricalProcessExitReasons(app.packageName, 0, 8)
            .firstOrNull { it.processName.endsWith(":game") && it.timestamp >= launchedAt } ?: return
        val message = when (exit.reason) {
            ApplicationExitInfo.REASON_CRASH, ApplicationExitInfo.REASON_CRASH_NATIVE -> app.getString(R.string.GameCrashed)
            ApplicationExitInfo.REASON_ANR -> app.getString(R.string.GameAnr)
            ApplicationExitInfo.REASON_LOW_MEMORY -> app.getString(R.string.GameLowMemory)
            else -> return
        }
        gameExit = GameExit(app.getString(R.string.GameClosed), message, hasLog)
    }

}
