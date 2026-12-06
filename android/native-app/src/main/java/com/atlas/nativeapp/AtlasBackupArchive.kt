package com.atlas.nativeapp

import android.content.Context
import android.graphics.BitmapFactory
import android.util.AtomicFile
import org.json.JSONArray
import org.json.JSONObject
import java.io.*
import java.security.MessageDigest
import java.util.UUID
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

/** Streaming, versioned user backup. Offline map packages and disposable Trail
 * summaries are not user data. Originals/cover bytes are retained verbatim.
 * Restore validates everything before a journaled directory swap + prefs commit.
 */
internal class AtlasBackupArchive(private val context:Context,private val store:TrailStore) {
    companion object {
        const val TRANSACTION_KEY="backup-restore-transaction"
        private const val MAX_TOTAL=2L*1024*1024*1024
        private const val MAX_TRAILS=1000
        private const val JOURNAL=".atlas-backup-transaction"
        private fun syncDirectory(file:File) {
            val fd=android.system.Os.open(file.path,android.system.OsConstants.O_RDONLY,0)
            try {android.system.Os.fsync(fd)}finally{android.system.Os.close(fd)}
        }
        private fun id(value:String)=value.matches(Regex("[0-9a-f-]{36}"))
        private fun digest(file:File)=file.inputStream().use { input ->
            val md=MessageDigest.getInstance("SHA-256");val bytes=ByteArray(65536)
            while(true){val n=input.read(bytes);if(n<0)break;md.update(bytes,0,n)}
            md.digest().joinToString(""){"%02x".format(it)}
        }
        /** Called under the Trail library write lock before opening its root.
         * The marker is part of the same atomic SharedPreferences commit as
         * the restored settings. Incomplete restores roll back on next launch.
         */
        internal fun recover(context:Context) {
            val journal=AtomicFile(File(context.filesDir,JOURNAL))
            if(!journal.baseFile.exists() && !File(context.filesDir,"$JOURNAL.bak").exists())return
            val text=journal.openRead().use { readLimited(it,4096).toString(Charsets.UTF_8) }
            val token=JSONObject(text).getString("transaction");require(id(token))
            val root=File(context.filesDir,"trails")
            val old=File(context.filesDir,".atlas-rollback-$token")
            val merged=File(context.filesDir,".atlas-merged-$token")
            val committed=context.getSharedPreferences("atlas-native",0).getString(TRANSACTION_KEY,null)==token
            if(!committed && old.exists()) {
                if(root.exists()) {
                    check(!merged.exists() || merged.deleteRecursively())
                    check(root.renameTo(merged)){"Could not roll back restored trails"}
                }
                check(old.renameTo(root)){"Could not recover previous trails"}
            } else if(committed) {
                check(root.isDirectory){"Restored trail library is missing; recovery files were preserved"}
            }
            // Only remove backups after the authoritative root is in place.
            if((!old.exists() || old.deleteRecursively()) &&
                (!merged.exists() || merged.deleteRecursively())) {journal.delete();syncDirectory(context.filesDir)}
        }
        private fun readLimited(input:InputStream,limit:Long):ByteArray {
            val output=ByteArrayOutputStream();copyLimited(input,output,limit);return output.toByteArray()
        }
        private fun copyLimited(input:InputStream,output:OutputStream,limit:Long):Long {
            val bytes=ByteArray(65536);var count=0L
            while(true) {val n=input.read(bytes);if(n<0)break
                count+=n;require(count<=limit){"Backup exceeds the supported size"};output.write(bytes,0,n)}
            return count
        }
        private fun limit(path:String):Long = when {
            path=="user.json" -> 10L*1024*1024
            path=="manifest.json" -> 1024L*1024
            path.matches(Regex("trails/[0-9a-f-]{36}\\.json")) -> 32L*1024*1024
            path.matches(Regex("trails/[0-9a-f-]{36}\\.jpg")) -> 8L*1024*1024
            else -> throw IllegalArgumentException("Unexpected file in Atlas backup")
        }
    }
    fun write(userJson:String,output:OutputStream)=write({userJson},output)
    fun write(userJson:()->String,output:OutputStream) = store.snapshot { root ->
        val entries=JSONArray();var total=0L
        ZipOutputStream(BufferedOutputStream(output)).use { zip ->
            fun add(path:String,input:InputStream) {
                zip.putNextEntry(ZipEntry(path))
                val md=MessageDigest.getInstance("SHA-256")
                val size=input.use { stream -> java.security.DigestInputStream(stream,md).use {
                    copyLimited(it,zip,minOf(limit(path),MAX_TOTAL-total)) } }
                total+=size;zip.closeEntry()
                entries.put(JSONObject().put("path",path).put("bytes",size)
                    .put("sha256",md.digest().joinToString(""){"%02x".format(it)}))
            }
            add("user.json",userJson().byteInputStream())
            val originals=root.listFiles().orEmpty().filter {it.extension=="json"}.sortedBy {it.name}
            require(originals.size<=MAX_TRAILS){"Too many trails for one backup"}
            for(file in originals) {
                require(id(file.nameWithoutExtension) && file.length() in 1..limit("trails/${file.name}"))
                validateTrail(file)
                add("trails/${file.name}",file.inputStream())
                val cover=File(root,"${file.nameWithoutExtension}.jpg")
                if(cover.exists()){validateCover(cover);add("trails/${cover.name}",cover.inputStream())}
            }
            zip.putNextEntry(ZipEntry("manifest.json"))
            zip.write(JSONObject().put("format","atlas-native-archive").put("schemaVersion",1)
                .put("files",entries).toString().toByteArray(Charsets.UTF_8))
            zip.closeEntry()
        }
    }
    private fun validateTrail(file:File) {
        val t=store.deserialize(file.readText())
        require(t.id==file.nameWithoutExtension && t.name.length in 1..120)
        require(listOf(t.distanceMeters,t.ascentMeters,t.descentMeters).all {it.isFinite()&&it>=0})
        require(t.durationMillis==null || t.durationMillis>=0)
        require(t.points.all {it.elevation==null || it.elevation.isFinite()})
    }
    private fun validateCover(file:File) {
        require(file.length() in 1..8L*1024*1024)
        val options=BitmapFactory.Options().apply {inJustDecodeBounds=true}
        BitmapFactory.decodeFile(file.path,options)
        require(options.outMimeType=="image/jpeg" && options.outWidth in 1..4096 && options.outHeight in 1..4096) {
            "Invalid trail cover in backup"
        }
    }
    /** All callbacks run on IO. Never wait for main while owning the library
     * lock: a new Activity may need to open the same TrailStore on main.
     */
    fun restore(input:InputStream,validate:(String)->Unit,commit:(String,String?)->Unit):Int {
        val stage=File(context.cacheDir,"atlas-restore-${UUID.randomUUID()}")
        check(stage.mkdirs())
        try {
            val buffered=input.buffered();buffered.mark(4)
            val zip=buffered.read()==0x50 && buffered.read()==0x4b;buffered.reset()
            if(!zip) {
                val json=buffered.use {readLimited(it,10L*1024*1024).toString(Charsets.UTF_8)}
                validate(json);commit(json,null);return 0
            }
            var total=0L;val actual=mutableMapOf<String,Pair<Long,String>>()
            ZipInputStream(buffered).use { archive ->
                while(true) {
                    val entry=archive.nextEntry ?: break
                    val path=entry.name
                    require(!entry.isDirectory && path !in actual && actual.size<MAX_TRAILS*2+2)
                    val cap=limit(path)
                    val file=File(stage,path);check(file.parentFile!!.isDirectory || file.parentFile!!.mkdirs())
                    require(context.cacheDir.usableSpace>minOf(cap,MAX_TOTAL-total)+1024*1024){"Not enough space to restore backup"}
                    val md=MessageDigest.getInstance("SHA-256")
                    val size=file.outputStream().use { out ->
                        copyLimited(java.security.DigestInputStream(archive,md),out,minOf(cap,MAX_TOTAL-total))
                    }
                    total+=size;archive.closeEntry()
                    actual[path]=size to md.digest().joinToString(""){"%02x".format(it)}
                }
            }
            val manifest=JSONObject(File(stage,"manifest.json").readText())
            require(manifest.optString("format")=="atlas-native-archive" && manifest.optInt("schemaVersion")==1)
            val listed=manifest.getJSONArray("files");val names=mutableSetOf<String>()
            for(i in 0 until listed.length()) {
                val item=listed.getJSONObject(i);val path=item.getString("path")
                require(path!="manifest.json" && names.add(path))
                val observed=actual[path] ?: error("Backup is missing a file")
                require(observed.first==item.getLong("bytes") && observed.second==item.getString("sha256")) {"Backup integrity check failed"}
            }
            require(names==actual.keys-"manifest.json" && "user.json" in names)
            val originals=File(stage,"trails").listFiles().orEmpty().filter {it.extension=="json"}
            require(originals.size<=MAX_TRAILS)
            for(file in originals)validateTrail(file)
            for(cover in File(stage,"trails").listFiles().orEmpty().filter {it.extension=="jpg"}) {
                require(File(stage,"trails/${cover.nameWithoutExtension}.json").isFile)
                validateCover(cover)
            }
            val json=File(stage,"user.json").readText();validate(json)
            if(originals.isEmpty()){commit(json,null);return 0}
            return store.transaction { root ->
                recover(context)
                val token=UUID.randomUUID().toString()
                val merged=File(context.filesDir,".atlas-merged-$token")
                val old=File(context.filesDir,".atlas-rollback-$token")
                val journal=AtomicFile(File(context.filesDir,JOURNAL))
                try {
                    val existingBytes=root.walkTopDown().filter {it.isFile}.sumOf {it.length()}
                    require(context.filesDir.usableSpace>existingBytes+total+1024*1024){"Not enough space to merge backup"}
                    check(root.copyRecursively(merged,false))
                    var added=0
                    for(source in originals.sortedBy {it.name}) {
                        val sourceId=source.nameWithoutExtension
                        val sourceCover=File(source.parentFile,"$sourceId.jpg")
                        val bytes=source.readBytes();val original=JSONObject(bytes.toString(Charsets.UTF_8))
                        var targetId=sourceId;var content=bytes;var attempt=0
                        while(true) {
                            val target=File(merged,"$targetId.json");val cover=File(merged,"$targetId.jpg")
                            val same=!target.exists() || target.readBytes().contentEquals(content)
                            val sameCover=!cover.exists() || !sourceCover.exists() || digest(cover)==digest(sourceCover)
                            if(same && sameCover) {
                                if(!target.exists()){target.writeBytes(content);added++}
                                if(sourceCover.exists() && !cover.exists())sourceCover.copyTo(cover)
                                break
                            }
                            require(attempt++<MAX_TRAILS){"Too many conflicting trails"}
                            // Stable IDs make repeated imports idempotent and
                            // preserve both versions/photos instead of overwriting.
                            targetId=UUID.nameUUIDFromBytes((sourceId+digest(source)+
                                (if(sourceCover.exists())digest(sourceCover) else "")+attempt).toByteArray()).toString()
                            content=JSONObject(original.toString()).put("id",targetId).toString().toByteArray()
                        }
                    }
                    // Copy/validate first, then make the new tree durable before
                    // committing its name or removing any rollback originals.
                    for(file in merged.walkBottomUp()) {
                        if(file.isFile)RandomAccessFile(file,"rw").use {it.fd.sync()}
                        else if(file.isDirectory)syncDirectory(file)
                    }
                    val stream=journal.startWrite()
                    try {stream.write(JSONObject().put("transaction",token).toString().toByteArray());journal.finishWrite(stream)}
                    catch(t:Throwable){journal.failWrite(stream);throw t}
                    syncDirectory(context.filesDir)
                    check(root.renameTo(old)){"Could not stage previous trails"}
                    check(merged.renameTo(root)){"Could not activate restored trails"}
                    syncDirectory(context.filesDir)
                    commit(json,token)
                    require(context.getSharedPreferences("atlas-native",0).getString(TRANSACTION_KEY,null)==token) {"Backup settings were not committed"}
                    recover(context)
                    added
                } catch(t:Throwable) {
                    runCatching {recover(context)}.onFailure { t.addSuppressed(it) }
                    throw t
                } finally {if(!journal.baseFile.exists())merged.deleteRecursively()}
            }
        } finally { stage.deleteRecursively() }
    }
}
