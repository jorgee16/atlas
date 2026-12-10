package com.atlas.nativeapp

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class MapSourcePolicyTest {
    @Test fun explicitStreetStylesStayVectorAndOverrideOnlyMapLighting() {
        for(style in listOf(MapVisualStyle.STREETS_LIGHT,MapVisualStyle.STREETS_DARK)) {
            assertTrue(MapVisualStyle.valid(style))
            assertFalse(MapVisualStyle.usesImagery(style,MapSourcePolicy.ONLINE))
            assertFalse(MapVisualStyle.usesImagery(style,MapSourcePolicy.OFFLINE))
        }
        assertFalse(MapVisualStyle.mapDark(MapVisualStyle.STREETS_LIGHT,true))
        assertTrue(MapVisualStyle.mapDark(MapVisualStyle.STREETS_DARK,false))
        assertTrue(MapVisualStyle.mapDark(MapVisualStyle.STREETS,true))
        assertFalse(MapVisualStyle.mapDark(MapVisualStyle.STREETS,false))
    }
    @Test fun autoPrefersOfflineWhenInstalled() {
        assertEquals(MapSourcePolicy.OFFLINE, MapSourcePolicy.resolve("auto", true))
        assertEquals(MapSourcePolicy.ONLINE, MapSourcePolicy.resolve("auto", false))
    }
    @Test fun onlineOverridesDownloadedMap() {
        assertEquals(MapSourcePolicy.ONLINE, MapSourcePolicy.resolve("online", true))
        assertEquals(MapSourcePolicy.ONLINE, MapSourcePolicy.resolve("online", false))
    }
    @Test fun offlineNeverFallsBackToNetwork() {
        assertEquals(MapSourcePolicy.OFFLINE, MapSourcePolicy.resolve("offline", true))
        assertEquals(MapSourcePolicy.UNAVAILABLE, MapSourcePolicy.resolve("offline", false))
    }
    @Test fun rejectsUnknownPreferences() {
        assertTrue(MapSourcePolicy.isValid("auto"))
        assertFalse(MapSourcePolicy.isValid("connected"))
        try {
            MapSourcePolicy.resolve("connected", true)
            throw AssertionError("Unknown preference must be rejected")
        } catch (_: IllegalArgumentException) {
            // Expected.
        }
    }
}
