package com.atlas.nativeapp

import android.os.StrictMode
import android.view.View
import android.view.ViewGroup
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

    @Test fun libraryOpenThumbnailAndSelectionDoNotReadTrailFilesOnMainThread() {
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
        fun find(view:View,label:String):View? {
            if(view.contentDescription==label)return view
            if(view is ViewGroup) for(i in 0 until view.childCount)
                find(view.getChildAt(i),label)?.let { return it }
            return null
        }
        try {
            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                scenario.onActivity { (it.application as AtlasApplication).model.tab("Trail") }
                var card:View?=null
                val until=android.os.SystemClock.elapsedRealtime()+20_000
                while(card==null && android.os.SystemClock.elapsedRealtime()<until) {
                    scenario.onActivity { card=find(it.window.decorView,"Preview trail ${saved.name}") }
                    Thread.sleep(100)
                }
                assertNotNull("Large legacy trail must appear asynchronously",card)
                scenario.onActivity { card!!.performClick() }
                var selected:Trail?=null
                val selectionDeadline=android.os.SystemClock.elapsedRealtime()+20_000
                while(selected==null && android.os.SystemClock.elapsedRealtime()<selectionDeadline) {
                    scenario.onActivity { activity ->
                        selected=MainActivity::class.java.getDeclaredField("selectedTrail")
                            .apply { isAccessible=true }.get(activity) as Trail?
                    }
                    Thread.sleep(100)
                }
                assertNotNull("Selecting metadata must load the full original trail",selected)
                assertEquals(100_000,selected!!.points.size)
                var thumbnailReady=false
                val thumbnailDeadline=android.os.SystemClock.elapsedRealtime()+10_000
                while(!thumbnailReady && android.os.SystemClock.elapsedRealtime()<thumbnailDeadline) {
                    scenario.onActivity { activity ->
                        val current=find(activity.window.decorView,"Preview trail ${saved.name}")
                        thumbnailReady=current?.let {
                            (find(it,"Trail photo or route thumbnail") as? android.widget.ImageView)?.drawable!=null
                        } ?: false
                    }
                    Thread.sleep(100)
                }
                assertTrue("Attached trail thumbnail must finish loading",thumbnailReady)
                assertTrue("Trail disk IO on UI thread: $violations",violations.isEmpty())
            }
        } finally {
            instrumentation.runOnMainSync { StrictMode.setThreadPolicy(oldPolicy!!) }
            store.remove(saved.id)
        }
    }
}
