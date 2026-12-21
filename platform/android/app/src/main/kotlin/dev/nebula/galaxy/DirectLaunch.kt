// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.ImageDecoder
import android.graphics.Rect
import android.graphics.drawable.Icon
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.MediaStore

/**
 * A Home screen shortcut that starts the game itself (Settings > Add to Home screen): the player names it and may give
 * it a picture of their own. Its tap opens DirectLaunchActivity, which hands on to the launcher with ACTION.
 */
object DirectLaunch {
    const val ACTION = "dev.nebula.galaxy.DIRECT_LAUNCH"

    // Adaptive icons are 108 dp with the middle 72 dp always shown: a square picture of 432 px is 4 px a dp.
    private const val ICON_PX = 432

    fun supported(context: Context): Boolean =
        context.getSystemService(ShortcutManager::class.java)?.isRequestPinShortcutSupported == true

    /** The picture at [uri] cut to its middle square, at the icon's size; null when it cannot be read. */
    fun squarePicture(context: Context, uri: Uri): Bitmap? = runCatching {
        val source: Bitmap = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, uri)) { decoder, info, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                val side = minOf(info.size.width, info.size.height)
                if (side > ICON_PX * 2) decoder.setTargetSampleSize(side / (ICON_PX * 2))
            }
        } else {
            @Suppress("DEPRECATION")
            MediaStore.Images.Media.getBitmap(context.contentResolver, uri)
        }
        val side = minOf(source.width, source.height)
        val from = Rect((source.width - side) / 2, (source.height - side) / 2, (source.width + side) / 2, (source.height + side) / 2)
        val square = Bitmap.createBitmap(ICON_PX, ICON_PX, Bitmap.Config.ARGB_8888)
        Canvas(square).drawBitmap(source, from, Rect(0, 0, ICON_PX, ICON_PX), null)
        square
    }.getOrNull()

    /** Asks the Home screen to add the shortcut; each one its own (a new id), so several may live side by side. */
    fun pin(context: Context, name: String, picture: Bitmap?): Boolean {
        val shortcuts = context.getSystemService(ShortcutManager::class.java) ?: return false
        val label = name.trim().ifEmpty { context.getString(R.string.app_name) }
        val icon = if (picture != null) Icon.createWithAdaptiveBitmap(picture) else Icon.createWithResource(context, R.mipmap.ic_launcher)
        val info = ShortcutInfo.Builder(context, "direct-" + System.currentTimeMillis())
            .setShortLabel(label)
            .setLongLabel(label)
            .setIcon(icon)
            .setIntent(Intent(context, DirectLaunchActivity::class.java).setAction(ACTION))
            .build()
        return runCatching { shortcuts.requestPinShortcut(info, null) }.getOrDefault(false)
    }
}

/**
 * The shortcut's tap. Android starts a shortcut's activity clearing its task, so this one lives in a task of its own
 * (the manifest's taskAffinity): a game already running is brought back as it was, never ended. Otherwise the launcher
 * starts with DirectLaunch.ACTION, which starts the game when it is set up and shows setup when it is not.
 */
class DirectLaunchActivity : Activity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val next = if (SaveTransfer.gameRunning(this)) {
            packageManager.getLaunchIntentForPackage(packageName)?.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        } else {
            Intent(this, LauncherActivity::class.java).setAction(DirectLaunch.ACTION)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
        }
        if (next != null) startActivity(next)
        finish()
    }
}
