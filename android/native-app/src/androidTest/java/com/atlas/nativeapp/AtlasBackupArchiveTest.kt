package com.atlas.nativeapp

import android.content.Context
import android.content.ContextWrapper
import android.content.SharedPreferences
import android.graphics.Bitmap
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith
import java.io.ByteArrayOutputStream
import java.io.File
import java.security.MessageDigest
import java.util.UUID
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

@RunWith(AndroidJUnit4::class)
class AtlasBackupArchiveTest {
    private class Library:AutoCloseable {
        private val base=InstrumentationRegistry.getInstrumentation().targetContext
        private val token=UUID.randomUUID().toString()
        val directory=File(base.cacheDir,"backup-test-$token").apply {mkdirs()}
        val context=object:ContextWrapper(base) {
            override fun getFilesDir()=File(directory,"files").apply {mkdirs()}
            override fun getCacheDir()=File(directory,"cache").apply {mkdirs()}
            override fun getSharedPreferences(name:String,mode:Int):SharedPreferences=
                base.getSharedPreferences("backup-test-$token-$name",mode)
        }
        val store=TrailStore(context)
        val archive=AtlasBackupArchive(context,store)
        val prefs=context.getSharedPreferences("atlas-native",0)
        val user="""{"format":"atlas-native-backup","schemaVersion":1,"theme":"dark"}"""
        fun validate(text:String) {require(JSONObject(text).getString("format")=="atlas-native-backup")}
        fun commit(text:String,transaction:String?) {
            val edit=prefs.edit().putString("imported",text)
            transaction?.let {edit.putString(AtlasBackupArchive.TRANSACTION_KEY,it)}
            check(edit.commit())
        }
        fun export()=ByteArrayOutputStream().also {archive.write(user,it)}.toByteArray()
        fun restore(bytes:ByteArray)=archive.restore(bytes.inputStream(),::validate,::commit)
        override fun close(){prefs.edit().clear().commit();directory.deleteRecursively()}
    }
    private fun trail(count:Int=2,id:String=UUID.randomUUID().toString(),name:String="Original")=
        Trail(id,name,(0 until count).map {TrailPoint(Coordinate(38.7+it*0.0000001,-9.1),
            (it%50).toDouble(),1_700_000_000_000L+it*1000L)},1112.0,500.0,400.0,
            (count-1)*1000L,1_700_000_000_000L)
    private fun cover(library:Library,id:String,color:Int) {
        val bitmap=Bitmap.createBitmap(32,32,Bitmap.Config.ARGB_8888)
        try {bitmap.eraseColor(color)
            File(library.context.filesDir,"trails/$id.jpg").outputStream().use {
                check(bitmap.compress(Bitmap.CompressFormat.JPEG,85,it))
            }
        }finally{bitmap.recycle()}
    }
    private fun snapshot(library:Library)=File(library.context.filesDir,"trails").walkTopDown()
        .filter {it.isFile && it.extension in listOf("json","jpg")}.associate {it.name to
            MessageDigest.getInstance("SHA-256").digest(it.readBytes()).toList()}
    private fun entries(bytes:ByteArray):LinkedHashMap<String,ByteArray> {
        val files=linkedMapOf<String,ByteArray>()
        ZipInputStream(bytes.inputStream()).use {zip -> while(true) {
            val entry=zip.nextEntry?:break;files[entry.name]=zip.readBytes();zip.closeEntry()
        }}
        return files
    }
    private fun zip(files:Map<String,ByteArray>)=ByteArrayOutputStream().also {out ->
        ZipOutputStream(out).use {zip -> files.forEach {(name,bytes) ->
            zip.putNextEntry(ZipEntry(name));zip.write(bytes);zip.closeEntry()
        }}
    }.toByteArray()

    @Test fun fullTrackAndOriginalCoverRoundTripAndRepeatedRestoreIsIdempotent() {
        Library().use {source -> Library().use {destination ->
            val original=source.store.save(trail(100_000));cover(source,original.id,0xff00ff00.toInt())
            val expected=snapshot(source);val backup=source.export()
            assertEquals(1,destination.restore(backup))
            assertEquals(expected,snapshot(destination))
            val actual=destination.store.load(original.id)
            assertEquals(original,actual)
            assertEquals(100_000,actual.points.size)
            assertEquals(source.user,destination.prefs.getString("imported",null))
            assertEquals(0,destination.restore(backup))
            assertEquals(expected,snapshot(destination))
            assertEquals(1,destination.store.summaries().size)
        }}
    }
    @Test fun conflictingTracksAndCoversAreBothRetainedWithoutGrowingOnRepeat() {
        Library().use {source -> Library().use {destination ->
            val original=source.store.save(trail());cover(source,original.id,0xff00ff00.toInt())
            destination.store.save(original.copy(name="Edited locally"));cover(destination,original.id,0xffff0000.toInt())
            val before=snapshot(destination);val backup=source.export()
            assertEquals(1,destination.restore(backup));val restored=snapshot(destination)
            before.forEach {(name,hash) ->assertEquals(hash,restored[name])}
            assertEquals(setOf("Original","Edited locally"),destination.store.all().map {it.name}.toSet())
            assertEquals(2,restored.keys.count {it.endsWith(".jpg")})
            assertEquals(0,destination.restore(backup));assertEquals(restored,snapshot(destination))
        }}
    }
    @Test fun sameTrackWithDifferentPhotographsPreservesBoth() {
        Library().use {source -> Library().use {destination ->
            val original=source.store.save(trail());destination.store.save(original)
            cover(source,original.id,0xff00ff00.toInt());cover(destination,original.id,0xffff0000.toInt())
            val backup=source.export();assertEquals(1,destination.restore(backup))
            assertEquals(2,destination.store.all().size)
            assertEquals(0,destination.restore(backup))
        }}
    }
    @Test fun damagedUntrustedOrInvalidBackupCannotChangeExistingFilesOrPreferences() {
        Library().use {source -> Library().use {destination ->
            val original=source.store.save(trail());destination.store.save(trail())
            destination.prefs.edit().putString("imported","keep").commit()
            val before=snapshot(destination);val backup=source.export()
            val corrupt=entries(backup).apply {this["trails/${original.id}.json"]="{}".toByteArray()}
            val traversal=entries(backup).apply {this["../escaped"]="bad".toByteArray()}
            val missing=entries(backup).apply {remove("user.json")}
            val unknown=entries(backup).apply {this["manifest.json"]=JSONObject(String(getValue("manifest.json")))
                .put("schemaVersion",99).toString().toByteArray()}
            for(candidate in listOf(zip(corrupt),zip(traversal),zip(missing),zip(unknown),backup.copyOf(20))) {
                assertThrows(Exception::class.java){destination.restore(candidate)}
                assertEquals(before,snapshot(destination))
                assertEquals("keep",destination.prefs.getString("imported",null))
                assertFalse(File(destination.context.cacheDir,"escaped").exists())
            }
            assertThrows(IllegalArgumentException::class.java) {
                destination.archive.restore(backup.inputStream(),{throw IllegalArgumentException("invalid settings")},destination::commit)
            }
            assertEquals(before,snapshot(destination))
        }}
    }
    @Test fun failedPreferenceCommitRollsBackOriginalLibrary() {
        Library().use {source -> Library().use {destination ->
            source.store.save(trail());destination.store.save(trail())
            val before=snapshot(destination)
            assertThrows(IllegalStateException::class.java) {
                destination.archive.restore(source.export().inputStream(),destination::validate) {_,_ ->
                    throw IllegalStateException("simulated preference write failure")
                }
            }
            assertEquals(before,snapshot(destination))
            assertFalse(File(destination.context.filesDir,".atlas-backup-transaction").exists())
            assertEquals(before,snapshot(destination.also {TrailStore(it.context)}))
        }}
    }
    @Test fun processDeathRecoveryRestoresOldTreeUnlessPreferencesCommitted() {
        // Simulate each durable filesystem boundary, then reopen the real store.
        for(boundary in 0..2)for(committed in listOf(false,true)) {
            if(committed && boundary<2)continue
            Library().use {library ->
                val original=library.store.save(trail());val before=snapshot(library)
                val token=UUID.randomUUID().toString();val root=File(library.context.filesDir,"trails")
                val old=File(library.context.filesDir,".atlas-rollback-$token")
                val merged=File(library.context.filesDir,".atlas-merged-$token")
                root.copyRecursively(merged)
                File(merged,"${original.id}.json").writeText(library.store.serialize(original.copy(name="Restored")))
                File(library.context.filesDir,".atlas-backup-transaction").writeText(
                    JSONObject().put("transaction",token).toString())
                if(boundary>=1)assertTrue(root.renameTo(old))
                if(boundary>=2)assertTrue(merged.renameTo(root))
                if(committed)library.prefs.edit().putString(AtlasBackupArchive.TRANSACTION_KEY,token).commit()
                val reopened=TrailStore(library.context)
                if(committed)assertEquals("Restored",reopened.load(original.id).name)
                else assertEquals(before,snapshot(library))
                assertFalse(old.exists());assertFalse(merged.exists())
                assertFalse(File(library.context.filesDir,".atlas-backup-transaction").exists())
            }
        }
    }
    @Test fun legacyJsonBackupStillImportsAndDoesNotTouchTrails() {
        Library().use {library ->
            library.store.save(trail());val before=snapshot(library)
            assertEquals(0,library.restore(library.user.toByteArray()))
            assertEquals(before,snapshot(library));assertEquals(library.user,library.prefs.getString("imported",null))
        }
    }
}
