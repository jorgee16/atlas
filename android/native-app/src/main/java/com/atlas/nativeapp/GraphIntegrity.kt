package com.atlas.nativeapp

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.File
import java.security.MessageDigest

internal object GraphIntegrity {
    val files=listOf("nodes.bin","edges.bin","geometry.bin","roads.bin","strings.bin","restrictions.bin","spatial-index.bin")
    data class Digest(val name:String,val actual:String?,val catalog:String?,val binding:String?,val publicCatalog:String?)
    data class Report(val region:String,val partition:String,val installed:Int,val available:Int,val publicVersion:Int?,
        val publicError:String?,val digests:List<Digest>) {
        fun summary():String = when {
            digests.any { it.actual==null } -> "Installed graph missing files"
            digests.any { it.catalog==null } -> "Local catalog has incomplete graph checksums"
            digests.any { it.actual!=it.catalog } -> "Installed graph differs from local catalog"
            digests.any { it.binding!=null && it.actual!=it.binding } -> "Toll mapping incompatible with installed graph"
            digests.any { it.binding==null } -> "Toll mapping unavailable for this graph"
            publicVersion==null -> "Local graph and toll mapping match; public catalog not checked"
            digests.any { it.publicCatalog==null } -> "Public catalog graph checksums unavailable"
            digests.any { it.actual!=it.publicCatalog } -> "Installed graph differs from public catalog"
            else -> "Installed graph, both catalogs and toll mapping match"
        }
        fun reportText():String=buildString {
            appendLine(summary())
            appendLine("Region: $region · $partition")
            appendLine("Installed version: $installed")
            appendLine("Local catalog version: $available")
            appendLine("Public catalog version: ${publicVersion ?: "Unavailable"}")
            publicError?.let { appendLine("Public catalog: $it") }
            if(publicVersion==installed && digests.any { it.publicCatalog!=null && it.actual!=it.publicCatalog })
                appendLine("Same version, different graph content")
            for(d in digests) {
                appendLine()
                appendLine(d.name)
                appendLine("Installed: ${d.actual ?: "Missing"}")
                appendLine("Local catalog: ${d.catalog ?: "Unavailable"}")
                appendLine("Public catalog: ${d.publicCatalog ?: "Unavailable"}")
                appendLine("Toll mapping: ${d.binding ?: "Unavailable"}")
            }
        }
    }

    private val hashPattern=Regex("[0-9a-f]{64}")
    internal fun bindingHashes(text:String):Map<String,String> = text.lineSequence()
        .takeWhile { it.startsWith("#") }
        .mapNotNull { line ->
            val key=line.substringBefore('=').removePrefix("# graph.")
            val value=line.substringAfter('=',"").trim().lowercase()
            if(key in files && hashPattern.matches(value)) key to value else null
        }.toMap()

    private fun catalogHashes(region:Region?,nodesPath:String):Map<String,String> {
        val folder=nodesPath.substringBeforeLast('/')+"/"
        return region?.files.orEmpty().filter { it.optString("url").substringBeforeLast('/')+"/"==folder }
            .associate { it.getString("url").substringAfterLast('/') to it.getString("sha256").lowercase() }
    }

    private suspend fun sha(file:File):String? {
        if(!file.isFile || file.length()==0L)return null
        val digest=MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer=ByteArray(128*1024)
            while(true) {
                currentCoroutineContext().ensureActive()
                val count=input.read(buffer)
                if(count<0)break
                digest.update(buffer,0,count)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it.toInt() and 255) }
    }

    suspend fun inspect(context:Context,store:RegionStore,region:Region,partition:org.json.JSONObject):Report =
        withContext(Dispatchers.IO) {
            val installed=store.installedVersion(region) ?: error("Download this region first")
            val nodes=partition.getString("nodes")
            val directory=store.asset(region,nodes).parentFile!!
            val local=catalogHashes(region,nodes)
            var remote:Region?=null
            var publicError:String?=null
            try {
                remote=store.inspectPublicCatalog().firstOrNull { it.id==region.id }
                if(remote==null)publicError="Region not present in public catalog"
            } catch(e:kotlinx.coroutines.CancellationException) { throw e }
              catch(e:Exception) { publicError=e.message ?: "Connection failed" }
            // Match partition by name, not merely by a version or region label.
            val remoteRouting=remote?.assets?.optJSONObject("routing")
            val remotePartition=remoteRouting?.let { routing ->
                routing.optJSONArray("partitions")?.objects()?.firstOrNull {
                    it.optString("nodes").substringBeforeLast('/').substringAfterLast('/')==directory.name
                } ?: routing.takeIf { it.has("nodes") }
            }
            val publicHashes=remotePartition?.let { catalogHashes(remote,it.getString("nodes")) }.orEmpty()
            val country=region.json.getString("country")
            val expected=if(TollTableAssets.safeCountry(country)&&directory.name.matches(Regex("[a-z0-9-]{1,64}")))
                try {
                    context.assets.open("toll-bindings/$country/${directory.name}.csv").bufferedReader().use {
                        bindingHashes(it.readText())
                    }
                } catch(_:java.io.IOException) { emptyMap() }
                else emptyMap()
            val checks=files.map { name -> Digest(name,sha(File(directory,name)),local[name],expected[name],publicHashes[name]) }
            check(store.installedVersion(region)==installed) { "Region changed during verification; run again" }
            Report(region.name,directory.name,installed,region.version,remote?.version,publicError,checks)
        }
}
