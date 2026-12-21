// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy.ui

import android.graphics.Bitmap
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.AddToHomeScreen
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import dev.nebula.galaxy.DirectLaunch
import dev.nebula.galaxy.R
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** Settings > Add to Home screen: a picture (Nebula's by default) and a name, then the Home screen's own question. */
@Composable
fun ShortcutDialog(onClose: () -> Unit) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val defaultName = stringResource(R.string.app_name)
    var name by remember { mutableStateOf(defaultName) }
    var picture by remember { mutableStateOf<Bitmap?>(null) }
    var unreadable by remember { mutableStateOf(false) }
    var failed by remember { mutableStateOf(false) }
    val pick = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) scope.launch {
            val square = withContext(Dispatchers.IO) { DirectLaunch.squarePicture(context, uri) }
            unreadable = square == null
            if (square != null) picture = square
        }
    }
    AlertDialog(
        onDismissRequest = onClose,
        icon = { Icon(Icons.Rounded.AddToHomeScreen, contentDescription = null) },
        title = { Text(stringResource(R.string.AddShortcut)) },
        text = {
            Column(horizontalAlignment = Alignment.CenterHorizontally, modifier = Modifier.fillMaxWidth()) {
                // The icon as a Home screen shows it: rounded, the picture's middle square.
                Box(
                    Modifier.size(96.dp).clip(RoundedCornerShape(26.dp)).background(Night.SkyHigh),
                    contentAlignment = Alignment.Center,
                ) {
                    val chosen = picture
                    if (chosen != null) {
                        Image(chosen.asImageBitmap(), contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.size(96.dp))
                    } else {
                        Image(painterResource(R.drawable.nebula_mark), contentDescription = null, modifier = Modifier.size(72.dp))
                    }
                }
                Gap(8.dp)
                Row(horizontalArrangement = Arrangement.Center) {
                    TextButton(onClick = { pick.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }) {
                        Icon(Icons.Rounded.Image, contentDescription = null, modifier = Modifier.size(18.dp))
                        Text("  " + stringResource(R.string.ShortcutPicture))
                    }
                    if (picture != null) {
                        TextButton(onClick = { picture = null; unreadable = false }) {
                            Icon(Icons.Rounded.Refresh, contentDescription = null, modifier = Modifier.size(18.dp))
                            Text("  " + stringResource(R.string.ShortcutDefault))
                        }
                    }
                }
                if (unreadable) Text(stringResource(R.string.FileUnreadable), color = Night.Error, style = MaterialTheme.typography.bodySmall)
                Gap(8.dp)
                OutlinedTextField(
                    value = name,
                    onValueChange = { name = it.take(40) },
                    label = { Text(stringResource(R.string.ShortcutName)) },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
                    modifier = Modifier.fillMaxWidth(),
                )
                if (failed) {
                    Gap(8.dp)
                    Text(stringResource(R.string.ShortcutFailed), color = Night.Error, style = MaterialTheme.typography.bodySmall)
                }
            }
        },
        confirmButton = {
            TextButton(onClick = {
                if (DirectLaunch.pin(context, name.ifBlank { defaultName }, picture)) onClose() else failed = true
            }) { Text(stringResource(R.string.ShortcutAdd)) }
        },
        dismissButton = { TextButton(onClick = onClose) { Text(stringResource(R.string.Cancel)) } },
    )
}
