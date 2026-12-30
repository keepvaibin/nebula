// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** The kept arrangement of the on-screen controls, and when Recenter pointer is on screen (GitHub 149). */
class TouchLayoutsTest {
    @Test
    fun recenterPointerIsKeptWithTheOtherControls() {
        val layout = TouchLayouts.Layout()
        layout.x[TouchLayouts.ITEM_RECENTRE] = 0.25f
        layout.y[TouchLayouts.ITEM_RECENTRE] = 0.75f
        val back = TouchLayouts.read(TouchLayouts.write(layout))
        assertTrue(back.moved(TouchLayouts.ITEM_RECENTRE))
        assertEquals(0.25f, back.x[TouchLayouts.ITEM_RECENTRE], 0.0f)
        assertEquals(0.75f, back.y[TouchLayouts.ITEM_RECENTRE], 0.0f)
    }

    @Test
    fun anOlderArrangementLoadsUnchangedAndPlacesNoRecenter() {
        val old = "1.25;0,0.9,0.8;10,0.1,0.7;11,0.2,0.3"
        val layout = TouchLayouts.read(old)
        assertFalse(layout.moved(TouchLayouts.ITEM_RECENTRE))
        assertEquals(old, TouchLayouts.write(layout))
        assertFalse(TouchLayouts.read(null).moved(TouchLayouts.ITEM_RECENTRE))
    }

    @Test
    fun unplacedItShowsOnlyWithTheGyroscopeAiming() {
        assertFalse(TouchLayouts.recentreShown(false, false, true, false, false))
        assertTrue(TouchLayouts.recentreShown(true, false, true, false, false))
        assertTrue(TouchLayouts.recentreShown(true, false, true, false, true))
        assertFalse(TouchLayouts.recentreShown(true, false, false, false, false))
    }

    @Test
    fun placedItShowsInPlayAndWhileArrangingItIsAlwaysThere() {
        assertTrue(TouchLayouts.recentreShown(false, true, true, false, false))
        assertFalse(TouchLayouts.recentreShown(false, true, true, false, true))
        assertFalse(TouchLayouts.recentreShown(false, true, false, false, false))
        assertTrue(TouchLayouts.recentreShown(false, false, true, true, false))
        assertTrue(TouchLayouts.recentreShown(false, false, false, true, true))
    }
}
