// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import kotlinx.coroutines.delay
import kotlin.math.PI
import kotlin.math.sin
import kotlin.random.Random

private class Star(val x: Float, val y: Float, val size: Float, val phase: Float, val speed: Float, val tint: Color)

// The sky's pictures a second while it moves: a star drifts a few pixels a second, so more frames would show nothing new.
private const val SKY_HZ = 20L
// The glows' slowest period, seconds; the others are its half and third.
private const val GLOW_PERIOD_S = 120.0
// A star's drift across the sky, widths a second at speed 1 (a star crosses in 480 s / speed).
private const val DRIFT_PER_S = 0.25 / 120.0
private const val TWO_PI = 2.0 * PI

/**
 * The launcher's sky: two slow nebula glows and a few hundred twinkling stars drifting past. It is drawn SKY_HZ times a
 * second from the frame clock while `moving`, and holds still otherwise (setup's screen, a dialog). Every star and glow
 * keeps its own period on the running seconds, so nothing jumps when a cycle comes round.
 */
@Composable
fun Starfield(modifier: Modifier = Modifier, moving: Boolean = true) {
    val stars = remember {
        val random = Random(20261018)
        val tints = listOf(Color.White, Color(0xFFE6E0FF), Color(0xFFD6E6FF), Color(0xFFFFF1D6))
        List(220) {
            Star(
                x = random.nextFloat(),
                y = random.nextFloat(),
                size = 0.6f + random.nextFloat() * random.nextFloat() * 2.2f,
                phase = random.nextFloat() * 2f * PI.toFloat(),
                speed = 0.4f + random.nextFloat() * 1.4f,
                tint = tints[random.nextInt(tints.size)],
            )
        }
    }
    var seconds by remember { mutableDoubleStateOf(0.0) }
    LaunchedEffect(moving) {
        if (!moving) {
            return@LaunchedEffect
        }
        var last = withFrameNanos { it }
        while (true) {
            delay(1000L / SKY_HZ)
            val now = withFrameNanos { it }
            seconds += (now - last) / 1e9
            last = now
        }
    }
    Canvas(modifier.fillMaxSize()) {
        val s = seconds
        drawRect(Brush.verticalGradient(listOf(Night.SkyHigh, Night.Sky, Night.Sky)))
        val t = (TWO_PI * ((s / GLOW_PERIOD_S) % 1.0)).toFloat()
        val glowA = Offset(size.width * (0.72f + 0.05f * sin(t)), size.height * (0.22f + 0.04f * sin(t * 2f)))
        drawCircle(
            Brush.radialGradient(listOf(Color(0x552B1F66), Color(0x00000000)), glowA, size.maxDimension * 0.55f),
            radius = size.maxDimension * 0.55f,
            center = glowA,
        )
        val glowB = Offset(size.width * (0.18f + 0.04f * sin(t * 3f)), size.height * (0.78f + 0.03f * sin(t)))
        drawCircle(
            Brush.radialGradient(listOf(Color(0x3315406B), Color(0x00000000)), glowB, size.maxDimension * 0.5f),
            radius = size.maxDimension * 0.5f,
            center = glowB,
        )
        for (star in stars) {
            // Each drifts left at its own pace (nearer stars faster) and wraps round; it twinkles at a radian a second
            // times its pace.
            val drift = (s * star.speed * DRIFT_PER_S) % 1.0
            val x = (((star.x - drift) % 1.0 + 1.0) % 1.0).toFloat()
            val twinkle = ((s * star.speed) % TWO_PI).toFloat()
            val alpha = 0.35f + 0.65f * (0.5f + 0.5f * sin(star.phase + twinkle))
            drawCircle(star.tint.copy(alpha = alpha), radius = star.size * density, center = Offset(x * size.width, star.y * size.height))
        }
    }
}
