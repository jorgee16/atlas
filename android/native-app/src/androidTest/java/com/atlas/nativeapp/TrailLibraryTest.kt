package com.atlas.nativeapp

import android.os.StrictMode
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.security.MessageDigest
import java.util.Collections
import java.util.UUID
import java.util.concurrent.Executor

@RunWith(AndroidJUnit4::class)
class TrailLibraryTest {
    private val instrumentation=InstrumentationRegistry.getInstrumentation()
    private val context get()=instrumentation.targetContext
    private fun largeTrail()=Trail(UUID.randomUUID().toString(),"Large library regression",
        (0 until 100_000).map { TrailPoint(Coordinate(38.7+it*0.0000001,-9.1),
            (it%50).toDouble(),1_700_000_000_000L+it*1000L) },
        1112.0,500.0,400.0,99_999_000L,System.currentTimeMillis())
    private fun hash(file:File)=MessageDigest.getInstance("SHA-256").digest(file.readBytes()).toList()

    @Test fun legacyMetadataMigrationAndRepairPreserveAllOriginalPoints() {
        val store=TrailStore(context)
        val saved=store.save(largeTrail())
        val source=File(context.filesDir,"trails/${saved.id}.json")
        val cache=File(context.filesDir,"trails/${saved.id}.summary")
        try {
            val before=hash(source)
            cache.delete() // Existing installations have no metadata sidecar.
            val metadata=store.summaries().single { it.id==saved.id }
            assertEquals(saved.name,metadata.name)
            assertEquals(saved.distanceMeters,metadata.distanceMeters,0.0)
            assertEquals(saved.points.first().point,metadata.preview.first())
            assertEquals(saved.points.last().point,metadata.preview.last())
            assertTrue(cache.length() in 1..64*1024)
            cache.writeText("broken cache")
            assertEquals(metadata,store.summaries().single { it.id==saved.id })
            assertEquals("Metadata migration never rewrites the original",before,hash(source))
            val loaded=store.load(saved.id)
            assertEquals(100_000,loaded.points.size)
            assertEquals(saved.points[58_123],loaded.points[58_123])
            assertEquals(saved.points.last(),loaded.points.last())
            assertThrows(IllegalArgumentException::class.java) { store.load("../other") }
        } finally { store.remove(saved.id) }
        assertFalse(source.exists());assertFalse(cache.exists())
    }

    @Test fun launchAvoidsTrailIoAndLegacyThumbnailUsesSummary() {
        val store=TrailStore(context)
        val saved=store.save(largeTrail())
        File(context.filesDir,"trails/${saved.id}.summary").delete()
        val violations=Collections.synchronizedList(mutableListOf<String>())
        var oldPolicy:StrictMode.ThreadPolicy?=null
        instrumentation.runOnMainSync {
            (context.applicationContext as AtlasApplication).model.endNavigation()
            oldPolicy=StrictMode.getThreadPolicy()
            StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.Builder()
                .detectDiskReads().detectDiskWrites()
                .penaltyListener(Executor { it.run() }) { violation ->
                    if(violation.stackTrace.any { it.className.contains("TrailStore") })
                        violations.add(violation.toString())
                }.build())
        }
        try {
            // This build exposes Explore and Navigate. A legacy library must
            // stay lazy while the real activity starts and changes tabs.
            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                for(tab in listOf("Navigation","Explore")) {
                    scenario.onActivity { (it.application as AtlasApplication).model.tab(tab) }
                    instrumentation.waitForIdleSync()
                }
                assertTrue("Trail disk IO on UI thread: $violations",violations.isEmpty())
                assertFalse("Startup migrated an unopened trail",
                    File(context.filesDir,"trails/${saved.id}.summary").exists())
            }
            // Exercise the real metadata, thumbnail and full-resolution paths
            // on the instrumentation thread without relying on private UI fields.
            val metadata=store.summaries().single { it.id==saved.id }
            val thumbnail=store.thumbnail(metadata)
            try {
                // The fixture is a straight northbound track. Its centre
                // column should differ from the adjacent background for
                // most of the height, independently of the theme colours.
                val x=thumbnail.width/2
                val routeRows=(0 until thumbnail.height).count { y ->
                    thumbnail.getPixel(x,y)!=thumbnail.getPixel(x+10,y)
                }
                assertTrue("Missing vertical trail in thumbnail: $routeRows rows",
                    routeRows>thumbnail.height/2)
            } finally { thumbnail.recycle() }
            val selected=store.load(metadata.id)
            assertEquals(saved.id,selected.id)
            assertEquals(100_000,selected.points.size)
            assertTrue("Loaded trail differs from original",saved.points==selected.points)
        } finally {
            instrumentation.runOnMainSync { StrictMode.setThreadPolicy(oldPolicy!!) }
            store.remove(saved.id)
        }
    }
}
