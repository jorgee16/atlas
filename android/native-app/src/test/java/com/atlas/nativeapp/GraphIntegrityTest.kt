package com.atlas.nativeapp

import org.junit.Assert.*
import org.junit.Test

class GraphIntegrityTest {
    private val good="a".repeat(64)
    private val bad="b".repeat(64)
    private fun report(actual:String?=good,catalog:String?=good,binding:String?=good,remote:String?=good,remoteVersion:Int?=10)=
        GraphIntegrity.Report("Portugal","mainland",10,10,remoteVersion,null,
            GraphIntegrity.files.map { GraphIntegrity.Digest(it,actual,catalog,binding,remote) })

    @Test fun matchingHashesAreNotAClaimAboutRouteCoverage() {
        assertEquals("Installed graph, both catalogs and toll mapping match",report().summary())
        assertFalse(report().reportText().contains("Route price verified"))
    }

    @Test fun diagnosesOldGraphAndSameVersionPublicChanges() {
        assertTrue(report(actual=bad).summary().contains("differs from local catalog"))
        assertTrue(report(remote=bad).reportText().contains("Same version, different graph content"))
        assertTrue(report(binding=bad).summary().contains("Toll mapping incompatible"))
    }

    @Test fun missingEvidenceIsNotACompatibilitySuccess() {
        assertTrue(report(actual=null).summary().contains("missing files"))
        assertTrue(report(binding=null).summary().contains("unavailable"))
        assertTrue(report(remote=null,remoteVersion=null).summary().contains("public catalog not checked"))
    }

    @Test fun readsOnlyValidNamedBindingHashes() {
        val text="# atlas-toll-crossing-bindings-v1\n# graph.nodes.bin=$good\n# graph.edges.bin=invalid\n# graph.unknown.bin=$bad\nedge;from;to\n# graph.roads.bin=$bad"
        assertEquals(mapOf("nodes.bin" to good),GraphIntegrity.bindingHashes(text))
    }
}
