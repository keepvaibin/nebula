// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import android.content.ClipData
import android.content.Context
import android.content.Intent
import androidx.core.content.FileProvider
import java.io.File

/** One of the app's own files (res/xml/shared_files.xml) for another app, picked in the system's share sheet. */
internal object ShareFile {
    /**
     * The share sheet for [file]. The sheet reads the file too, for its preview, and Android hands a permission on only
     * for the addresses in an intent's data and clip, not in its extras: with the address in EXTRA_STREAM alone the
     * sheet was refused (SecurityException: Permission Denial). createChooser copies the clip and the flag to itself.
     */
    fun sheet(context: Context, file: File, type: String, subject: String, title: String): Intent {
        val uri = FileProvider.getUriForFile(context, "${context.packageName}.files", file)
        val send = Intent(Intent.ACTION_SEND)
            .setType(type)
            .putExtra(Intent.EXTRA_STREAM, uri)
            .putExtra(Intent.EXTRA_SUBJECT, subject)
            .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        send.clipData = ClipData.newRawUri(null, uri)
        return Intent.createChooser(send, title)
    }
}
