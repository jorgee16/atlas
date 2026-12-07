package com.atlas.nativeapp

import androidx.test.ext.junit.runners.AndroidJUnit4
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class AtlasCartographyTest {
    @Test fun differentStylesForNavigationAndExploration() {
        assertTrue(AtlasCartography.onlineUri(false, false).endsWith("/liberty"))
        assertTrue(AtlasCartography.onlineUri(false, true).endsWith("/positron"))
        assertTrue(AtlasCartography.onlineUri(true, true).endsWith("/dark"))
    }

    @Test fun offlineStylesIncludeBuildingsRoadsAndNames() {
        for (dark in listOf(true, false)) {
            val explore = JSONObject(AtlasCartography.offlineStyle(
                "pmtiles://file:///tmp/atlas.pmtiles", dark, false))
            val nav = JSONObject(AtlasCartography.offlineStyle(
                "pmtiles://file:///tmp/atlas.pmtiles", dark, true))
            val exploreIds = explore.getJSONArray("layers").let {
                (0 until it.length()).map { i -> it.getJSONObject(i).getString("id") }
            }
            val navIds = nav.getJSONArray("layers").let {
                (0 until it.length()).map { i -> it.getJSONObject(i).getString("id") }
            }
            assertTrue(exploreIds.contains("atlas-buildings"))
            assertTrue(exploreIds.contains("atlas-road-labels"))
            assertTrue(exploreIds.contains("atlas-poi-labels"))
            assertTrue(exploreIds.contains("atlas-parks"))
            assertTrue(navIds.contains("atlas-buildings"))
            assertTrue(navIds.contains("atlas-road-labels"))
            assertTrue(navIds.contains("atlas-place-labels"))
            assertFalse(navIds.contains("atlas-poi-labels"))
            assertFalse(navIds.contains("atlas-parks"))
            assertEquals("pmtiles://file:///tmp/atlas.pmtiles",
                explore.getJSONObject("sources").getJSONObject("atlas").getString("url"))
        }
    }

    @Test fun outdoorPathsUseRealTransportationLayerAndStayOutOfDrivingView() {
        for(dark in listOf(false,true)) {
            val url="pmtiles://file:///tmp/atlas.pmtiles"
            val outdoor=JSONObject(AtlasCartography.offlineStyle(url,dark,false,true))
            val layers=outdoor.getJSONArray("layers")
            val path=(0 until layers.length()).map { layers.getJSONObject(it) }
                .first { it.getString("id")=="atlas-outdoor-paths" }
            assertEquals("transportation",path.getString("source-layer"))
            assertTrue(path.getJSONArray("filter").toString().contains("path"))
            val driving=AtlasCartography.offlineStyle(url,dark,true,true)
            assertFalse(driving.contains("atlas-outdoor-paths"))
        }
        assertTrue(MapVisualStyle.valid(MapVisualStyle.OUTDOOR))
        assertFalse(MapVisualStyle.usesImagery(MapVisualStyle.OUTDOOR,MapSourcePolicy.ONLINE))
    }

    @Test fun satelliteAndHybridHaveRasterLayersAndAttribution() {
        val satellite=JSONObject(AtlasCartography.satelliteStyle(false))
        val hybrid=JSONObject(AtlasCartography.satelliteStyle(true))
        val source=satellite.getJSONObject("sources").getJSONObject("satellite-imagery")
        assertEquals("raster",source.getString("type"))
        assertEquals(256,source.getInt("tileSize"))
        assertTrue(source.getJSONArray("tiles").getString(0).startsWith("https://"))
        assertTrue(source.getString("attribution").contains("Esri"))
        assertFalse(satellite.getJSONObject("sources").has("satellite-references"))
        assertTrue(hybrid.getJSONObject("sources").has("satellite-references"))
        assertEquals(2,satellite.getJSONArray("layers").length())
        assertEquals(3,hybrid.getJSONArray("layers").length())
    }

    @Test fun darkMapLabelsRemainHighContrastInNavigation() {
        val style=JSONObject(AtlasCartography.offlineStyle(
            "pmtiles://file:///tmp/atlas.pmtiles",true,true))
        val layers=style.getJSONArray("layers")
        for(id in listOf("atlas-road-labels","atlas-place-labels")) {
            val layer=(0 until layers.length()).map { layers.getJSONObject(it) }
                .first { it.getString("id")==id }
            val paint=layer.getJSONObject("paint")
            assertEquals("#F9FCFF",paint.getString("text-color"))
            assertTrue(paint.getDouble("text-halo-width")>=2.0)
        }
    }

    @Test fun darkStyleUsesReadableNonBlackPalette() {
        val style = JSONObject(AtlasCartography.offlineStyle("pmtiles://file:///tmp/atlas.pmtiles", true, true))
        val background = style.getJSONArray("layers").getJSONObject(0)
            .getJSONObject("paint").getString("background-color")
        assertEquals("#1D2B38", background)
    }
}
