package com.atlas.nativeapp

import org.json.JSONObject
import org.maplibre.android.maps.Style
import org.maplibre.android.style.expressions.Expression
import org.maplibre.android.style.layers.BackgroundLayer
import org.maplibre.android.style.layers.FillLayer
import org.maplibre.android.style.layers.LineLayer
import org.maplibre.android.style.layers.PropertyFactory
import org.maplibre.android.style.layers.SymbolLayer
import org.maplibre.android.style.sources.VectorSource

/**
 * Hybrid Atlas cartography: uncluttered during turn-by-turn guidance and
 * building/POI detail while exploring. Rendering stays in MapLibre Native.
 */
internal object AtlasCartography {

    /** Third-party Esri imagery is online-only; do not repackage offline. */
    private const val IMAGE_URL = "https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}"
    private const val LABEL_URL = "https://server.arcgisonline.com/ArcGIS/rest/services/Reference/World_Boundaries_and_Places/MapServer/tile/{z}/{y}/{x}"
    const val SATELLITE_CREDIT = "© Esri, Maxar, Earthstar Geographics, GIS User Community and imagery contributors"

    fun satelliteStyle(hybrid:Boolean):String {
        val labels=if(hybrid) """,
          "satellite-references":{"type":"raster","tiles":[${JSONObject.quote(LABEL_URL)}],
            "tileSize":256,"maxzoom":19,"attribution":"© Esri and contributors"}
        """.trimIndent() else ""
        val labelsLayer=if(hybrid) """,
          {"id":"satellite-reference-layer","type":"raster","source":"satellite-references",
            "paint":{"raster-opacity":1}}
        """.trimIndent() else ""
        return """
        {
          "version":8,
          "sources":{
            "satellite-imagery":{"type":"raster","tiles":[${JSONObject.quote(IMAGE_URL)}],
              "tileSize":256,"maxzoom":19,"attribution":${JSONObject.quote(SATELLITE_CREDIT)}}
            $labels
          },
          "layers":[
            {"id":"satellite-background","type":"background",
             "paint":{"background-color":"#1F2B35"}},
            {"id":"satellite-raster","type":"raster","source":"satellite-imagery",
              "paint":{"raster-opacity":1}}
            $labelsLayer
          ]
        }
        """.trimIndent()
    }

    fun onlineUri(dark: Boolean, navigating: Boolean): String =
        "https://tiles.openfreemap.org/styles/" +
            (if (dark) "dark" else if (navigating) "positron" else "liberty")

    /**
     * The shipped Tilemaker/OpenMapTiles package exposes name:latin, while
     * online tiles can expose name. Accept both without modifying either pack.
     * Labels require glyph PBFs;
     * package glyphs locally before promising a fully offline labelled map.
     */
    fun offlineStyle(pmtilesUrl: String, dark: Boolean, navigating: Boolean, outdoor: Boolean = false): String {
        val base = if (dark) "#1D2B38" else "#F0F2EF"
        val water = if (dark) "#24485E" else "#A7D7E7"
        val park = if (outdoor && !navigating) { if(dark) "#365442" else "#C6DDBA" }
            else if (dark) "#2B473A" else "#D7EAD1"
        val building = if (dark) "#364958" else "#DFE4E3"
        val outline = if (dark) "#63788A" else "#BAC7CD"
        val roadCasing = if (dark) "#344555" else "#D5DADD"
        val road = if (dark) "#B8CBDF" else "#FFFFFF"
        val names = if (dark) "#F9FCFF" else "#344453"
        val halo = if (dark) "#0B1926" else "#FFFFFF"
        // Dark navigation must keep town/city labels visible. Only POIs
        // become optional so the route stays uncluttered.
        val placeLabels = """
            ,{"id":"atlas-place-labels","type":"symbol","source":"atlas","source-layer":"place",
              "minzoom":${if(navigating) 9 else 5},"layout":{"text-field":["coalesce",["get","name"],["get","name:latin"],["get","name:en"]],"text-font":["Noto Sans Regular"],
              "text-size":${if(dark) 13 else 12},"text-max-width":9},
              "paint":{"text-color":"$names","text-halo-color":"$halo","text-halo-width":${if(dark) 2.0 else 1.2}}}
        """.trimIndent()
        val poiLabels = if(navigating) "" else """
            ,{"id":"atlas-poi-labels","type":"symbol","source":"atlas","source-layer":"poi",
              "minzoom":16,"layout":{"text-field":["coalesce",["get","name"],["get","name:latin"],["get","name:en"]],"text-font":["Noto Sans Regular"],
              "text-size":10,"text-max-width":7},
              "paint":{"text-color":"$names","text-halo-color":"$halo","text-halo-width":${if(dark) 1.8 else 1}}}
        """.trimIndent()
        val parks = if (navigating) "" else """
            ,{"id":"atlas-parks","type":"fill","source":"atlas","source-layer":"landuse",
              "filter":["in",["get","class"],["literal",["park","forest","grass","wood"]]],
              "paint":{"fill-color":"$park","fill-opacity":0.7}}
        """.trimIndent()
        val trails = if(!outdoor || navigating) "" else """
            ,{"id":"atlas-outdoor-paths","type":"line","source":"atlas","source-layer":"transportation",
              "minzoom":12,"filter":["==",["get","class"],"path"],
              "paint":{"line-color":"${if(dark) "#A0C6A0" else "#537A52"}",
              "line-width":["interpolate",["linear"],["zoom"],12,1,16,2,19,3],
              "line-dasharray":[2,1.5]}}
        """.trimIndent()
        return """
        {
          "version":8,
          "glyphs":"https://tiles.openfreemap.org/fonts/{fontstack}/{range}.pbf",
          "sources":{"atlas":{"type":"vector","url":${JSONObject.quote(pmtilesUrl)}}},
          "layers":[
            {"id":"atlas-background","type":"background","paint":{"background-color":"$base"}},
            {"id":"atlas-landcover","type":"fill","source":"atlas","source-layer":"landcover",
              "paint":{"fill-color":"$park","fill-opacity":0.65}}
            $parks,
            {"id":"atlas-water","type":"fill","source":"atlas","source-layer":"water",
              "paint":{"fill-color":"$water"}},
            {"id":"atlas-buildings","type":"fill","source":"atlas","source-layer":"building",
              "minzoom":13,
              "paint":{"fill-color":"$building","fill-outline-color":"$outline"}},
            {"id":"atlas-road-casing","type":"line","source":"atlas","source-layer":"transportation",
              "paint":{"line-color":"$roadCasing",
              "line-width":["interpolate",["linear"],["zoom"],8,1.5,14,3.8,18,8]}},
            {"id":"atlas-road-surface","type":"line","source":"atlas","source-layer":"transportation",
              "paint":{"line-color":"$road",
              "line-width":["interpolate",["linear"],["zoom"],8,0.8,14,2.5,18,6]}}
            $trails,
            {"id":"atlas-road-labels","type":"symbol","source":"atlas","source-layer":"transportation_name",
              "minzoom":13,"layout":{"symbol-placement":"line","text-field":["coalesce",["get","name"],["get","name:latin"],["get","name:en"]],
              "text-font":["Noto Sans Regular"],"text-size":${if(dark) 12 else 11}},
              "paint":{"text-color":"$names","text-halo-color":"$halo","text-halo-width":${if(dark) 2.1 else 1.25}}}
            $placeLabels
            $poiLabels
          ]
        }
        """.trimIndent()
    }

    /** Add a legible building footprint below streets/labels from the vector source. */
    fun enhanceOnline(style: Style, dark: Boolean, navigating: Boolean, outdoor: Boolean = false) {
        val source = style.getSource("openmaptiles")
            ?: style.getSource("openfreemap")
            ?: style.sources.filterIsInstance<VectorSource>().firstOrNull()
            ?: return

        if (dark) {
            for (layer in style.layers) {
                val id = layer.id.lowercase()
                when (layer) {
                    is BackgroundLayer -> layer.setProperties(
                        PropertyFactory.backgroundColor(if (navigating) "#1B2B3A" else "#1E2D3C"))
                    is FillLayer -> when {
                        id.contains("park") || id.contains("forest") || id.contains("wood") ->
                            layer.setProperties(PropertyFactory.fillColor("#2C493B"))
                        id.contains("water") ->
                            layer.setProperties(PropertyFactory.fillColor("#24485E"))
                        id.contains("building") ->
                            layer.setProperties(PropertyFactory.fillColor("#314452"),
                                PropertyFactory.fillOutlineColor("#586C7F"))
                    }
                    is LineLayer -> if (id.contains("road") || id.contains("highway") ||
                        id.contains("street") || id.contains("transport") ||
                        id.contains("motorway") || id.contains("trunk")) {
                        val major = id.contains("motorway") || id.contains("trunk") ||
                            id.contains("primary") || id.contains("major")
                        val casing = id.contains("casing") || id.contains("outline")
                        layer.setProperties(PropertyFactory.lineColor(when {
                            casing -> if (major) "#526677" else "#394A59"
                            major -> "#C3D5E2"
                            else -> if(navigating) "#93A9BB" else "#9BAEC0"
                        }))
                    }
                    // Preserve a readable hierarchy rather than making all
                    // labels bright white on the dark streets map.
                    is SymbolLayer -> {
                        val primary=id.contains("motorway") || id.contains("trunk") ||
                            id.contains("city") || id.contains("town") ||
                            id.contains("place") || id.contains("primary")
                        val minor=id.contains("poi") || id.contains("housenumber")
                        layer.setProperties(
                            PropertyFactory.textColor(
                                if(primary) "#F5FAFE" else if(minor) "#AFC3D3" else "#DCE7F1"),
                            PropertyFactory.textHaloColor("#172635"),
                            PropertyFactory.textHaloWidth(if(primary) 1.85f else 1.45f))
                    }
                }
            }
        }

        // OpenFreeMap's dark style is sparser than Liberty. Recover street-level
        // POI names from the SAME vector tiles instead of sending map searches
        // to an online service or brightening every unrelated text label.
        // This opt-in layer is exploration-only and does not affect routing.
        if (dark && !navigating && style.getLayer("atlas-night-poi-names") == null) {
            val poi = SymbolLayer("atlas-night-poi-names",source.id)
                .withSourceLayer("poi")
                .withProperties(
                    PropertyFactory.textField(Expression.coalesce(Expression.get("name"),
                        Expression.get("name:latin"),Expression.get("name:en"))),
                    // Match the existing OpenFreeMap glyph endpoint. The SDK's
                    // default Open Sans/Arial stack is unavailable there (404).
                    PropertyFactory.textFont(arrayOf("Noto Sans Regular")),
                    PropertyFactory.textSize(10.5f),
                    PropertyFactory.textColor("#C2D3E0"),
                    PropertyFactory.textHaloColor("#172635"),
                    PropertyFactory.textHaloWidth(1.4f))
            poi.setMinZoom(16.0f)
            style.addLayer(poi)
        }

        if(outdoor && !navigating) {
            for(layer in style.layers.filterIsInstance<FillLayer>()) {
                val id=layer.id.lowercase()
                if(id.contains("park") || id.contains("forest") || id.contains("wood"))
                    layer.setProperties(PropertyFactory.fillColor(if(dark) "#365442" else "#C6DDBA"))
            }
            if(style.getLayer("atlas-outdoor-paths")==null) {
                val paths=LineLayer("atlas-outdoor-paths",source.id)
                    .withSourceLayer("transportation")
                    .withFilter(Expression.eq(Expression.get("class"),Expression.literal("path")))
                    .withProperties(PropertyFactory.lineColor(if(dark) "#A0C6A0" else "#537A52"),
                        PropertyFactory.lineWidth(2.2f),
                        PropertyFactory.lineDasharray(arrayOf(2f,1.5f)))
                paths.setMinZoom(12f)
                val before=style.layers.firstOrNull { it is SymbolLayer }?.id
                if(before!=null) style.addLayerBelow(paths,before) else style.addLayer(paths)
            }
        }

        if (style.getLayer("atlas-building-footprints") == null) {
            val buildings = FillLayer("atlas-building-footprints", source.id)
                .withSourceLayer("building")
                .withProperties(
                    PropertyFactory.fillColor(
                        if (dark) (if (navigating) "#334556" else "#3D5161")
                        else (if (navigating) "#E0E5E7" else "#DBE2E1")),
                    PropertyFactory.fillOutlineColor(if (dark) "#617B8F" else "#B7C3CA"),
                    PropertyFactory.fillOpacity(if (navigating) 0.8f else 0.95f)
                )
            buildings.setMinZoom(13.0f)
            // Road strokes and labels must remain above the building polygons.
            val before = style.layers.firstOrNull {
                it is LineLayer && (it.id.contains("road", true) ||
                    it.id.contains("highway", true) || it.id.contains("transport", true))
            }?.id ?: style.layers.firstOrNull { it is SymbolLayer }?.id
            if (before != null) style.addLayerBelow(buildings, before)
            else style.addLayer(buildings)
        }
    }
}

