package com.atlas.nativeapp

import org.junit.Assert.*
import org.junit.Test
import kotlin.math.abs

class NavigationRenderRecoveryTest {
    private val origin=Coordinate(38.7,-9.1)
    private fun at(m:Double)=Coordinate(origin.lat+m/111320.0,origin.lon)
    private fun metres(p:Coordinate)=(p.lat-origin.lat)*111320.0

    @Test fun checkingToMatchedHandoffKeepsTheVisiblePositionAndKnownGpsMotion() {
        val r=NavigationRenderInterpolator().apply {
            setRoute(listOf(at(0.0),at(4000.0)),4000.0)
            acceptGps(0.0,at(0.0),0.0,100.0,100.0,false,60.0)
        }
        r.sample(100.0)
        // Raw GPS is already moving reliably while JNI is still checking.
        for(i in 0..2)r.observeGpsMotion(at(120.0+i*8),8.0,5.0,102.0+i,false,5.0)
        assertTrue(r.continueFromVisible(at(80.0),136.0,104.0))
        r.acceptGps(136.0,at(136.0),8.0,5.0,104.0,false,5.0)
        val frame=r.sample(104.05)!!
        assertTrue("Do not rewind to the dormant route cursor",frame.along>=80.0)
        assertTrue("No jump at the handoff",frame.along<86.0)
        assertTrue("GPS motion predates the first matched guidance",r.correctionSpeed>0.0)
        r.observeGpsMotion(at(144.0),8.0,5.0,105.0,false,5.0)
        r.acceptGps(265.0,at(265.0),8.0,5.0,105.0,false,5.0,121.0)
        r.sample(105.01)
        assertEquals("Motion does not authorize a distant map projection",0.0,r.correctionSpeed,0.0)
    }

    @Test fun handoffCannotAdoptADistantOrUnrelatedRouteSegment() {
        val r=NavigationRenderInterpolator().apply {
            setRoute(listOf(at(0.0),at(4000.0)),4000.0)
            acceptGps(0.0,at(0.0),8.0,5.0,100.0,false,5.0)
        }
        r.sample(100.0)
        assertFalse(r.continueFromVisible(Coordinate(origin.lat,origin.lon+.002),100.0,101.0))
        assertFalse(r.continueFromVisible(at(500.0),100.0,101.0))
        assertEquals(0.0,r.visualAlong!!,0.01)
    }

    @Test fun irregularSlowFramesDoNotDiscardTheConfirmedRecoveryClock() {
        val r=NavigationRenderInterpolator().apply {
            setRoute(listOf(at(0.0),at(4000.0)),4000.0)
            acceptGps(112.0,at(112.0),0.0,100.0,130.0,false,60.0)
        }
        r.sample(130.0)
        // Captured emulator cadence included 0.55/0.71s frames. GPS kept
        // arriving while the native matcher checked four good moving fixes.
        for(second in 31..35)r.observeGpsMotion(at(second*8.0),8.0,5.0,100.0+second,false,5.0)
        r.continueFromVisible(at(144.0),280.0,135.0)
        r.acceptGps(280.0,at(280.0),8.0,5.0,135.0,false,5.0)
        val limiter=NavigationPositionLimiter()
        var visible=limiter.commit(r.sample(135.0)!!.position,135.0,8.0)
        limiter.framePresented(135.0)
        var now=135.0;var frame=0;var lastGps=135
        val cadence=listOf(.10,.22,.70,.18,.30)
        while(now<142.0) {
            val dt=minOf(cadence[frame++%cadence.size],142.0-now);now+=dt
            while(lastGps<now.toInt()) {
                lastGps++
                r.observeGpsMotion(at((lastGps-100)*8.0),8.0,5.0,lastGps.toDouble(),false,5.0)
                r.acceptGps((lastGps-100)*8.0,at((lastGps-100)*8.0),8.0,5.0,lastGps.toDouble(),false,5.0)
            }
            val next=limiter.commit(r.sample(now)!!.position,now,8.0,r.correctionSpeed)
            if(dt<.15)assertTrue("Fast-frame safety gate stays unchanged",abs(metres(next)-metres(visible))<6.0)
            assertTrue("Even slow recovery frames stay bounded",abs(metres(next)-metres(visible))<=15.501)
            limiter.framePresented(now)
            visible=next
        }
        assertTrue("Irregular cadence cannot replay old travel: ${336.0-metres(visible)} m",abs(336.0-metres(visible))<15.0)
    }

    @Test fun recoveryNeverCapsTheCursorBelowActualHighwaySpeed() {
        for(fps in listOf(4,10,30)) {
            val r=NavigationRenderInterpolator().apply {
                setRoute(listOf(at(0.0),at(10000.0)),10000.0,at(0.0))
                acceptGps(1000.0,at(1000.0),30.0,5.0,100.0,false,5.0)
            }
            val limiter=NavigationPositionLimiter()
            var visible=limiter.commit(r.sample(100.0)!!.position,100.0,30.0)
            for(frame in 1..10*fps) {
                val t=frame.toDouble()/fps
                if(frame%fps==0)r.acceptGps(1000+30*t,at(1000+30*t),30.0,5.0,100+t,false,5.0)
                visible=limiter.commit(r.sample(100+t)!!.position,100+t,30.0,r.correctionSpeed)
            }
            assertTrue("A recovery cap must reduce, not grow the initial 1km error at $fps FPS",1300-metres(visible)<950)
        }
    }

    @Test fun consecutiveAccurateMovingFixesRecoverWithoutLargeFrameSteps() {
        for(fps in listOf(4,5,10,30,60)) {
            val r=NavigationRenderInterpolator().apply {
                setRoute(listOf(at(0.0),at(4000.0)),4000.0)
                acceptGps(0.0,at(0.0),8.0,5.0,100.0,false,5.0)
            }
            val limiter=NavigationPositionLimiter()
            var visible=limiter.commit(r.sample(100.0)!!.position,100.0,8.0)
            // Confirmed movement ceases under weak GNSS; no visual creeping.
            for(frame in 1..16*fps) {
                val t=frame.toDouble()/fps
                if(frame%fps==0)r.acceptGps(8*t,at(8*t),0.0,100.0,100+t,false,60.0)
                val next=limiter.commit(r.sample(100+t)!!.position,100+t,0.0)
                assertEquals(visible,next)
            }
            for(frame in 1..12*fps) {
                val t=16+frame.toDouble()/fps; val now=100+t
                if(frame%fps==0)r.acceptGps(8*t,at(8*t),8.0,5.0,now,false,5.0)
                val next=limiter.commit(r.sample(now)!!.position,now,8.0,r.correctionSpeed)
                assertTrue("No recovery teleport at $fps FPS",abs(metres(next)-metres(visible))<6.0)
                if(t>=26)assertTrue("Recovery cannot keep replaying old progress at $fps FPS: ${8*t-metres(next)} m",
                    abs(8*t-metres(next))<15.0)
                visible=next
            }
        }
    }

    @Test fun oneProjectionOrStaleNoisyFixCannotEnableFastCorrection() {
        val e=NavigationRecoveryEvidence()
        assertFalse(e.observe(0.0,at(0.0),8.0,5.0,100.0,false,5.0,0.0))
        assertFalse("121m segment jump is not measured motion",e.observe(121.0,at(121.0),8.0,5.0,101.0,false,5.0,0.0))
        assertFalse("GNSS uncertainty is not recovery",e.observe(129.0,at(129.0),8.0,60.0,102.0,false,5.0,0.0))
        assertFalse(e.observe(137.0,at(137.0),8.0,5.0,103.0,false,5.0,0.0))
        assertTrue(e.observe(145.0,at(145.0),8.0,5.0,104.0,false,5.0,0.0))
        assertFalse("long blackout cannot count as consecutive evidence",e.observe(193.0,at(193.0),8.0,5.0,110.0,false,5.0,0.0))
        assertFalse("distant map match is not a GPS fix",e.observe(201.0,at(201.0),8.0,5.0,111.0,false,5.0,60.0))
        assertFalse("stationary jitter cannot enable recovery",e.observe(209.0,at(209.0),0.0,5.0,112.0,false,5.0,0.0))
    }

    @Test fun overpredictedCursorAlsoConvergesToConfirmedGpsWithoutTeleport() {
        val r=NavigationRenderInterpolator().apply {
            setRoute(listOf(at(0.0),at(4000.0)),4000.0,at(120.0))
            acceptGps(0.0,at(0.0),8.0,5.0,100.0,false,5.0)
        }
        val limiter=NavigationPositionLimiter()
        var visible=limiter.commit(r.sample(100.0)!!.position,100.0,8.0)
        for(frame in 1..240) {
            val t=frame/30.0;val now=100+t
            if(frame%30==0)r.acceptGps(8*t,at(8*t),8.0,5.0,now,false,5.0)
            val next=limiter.commit(r.sample(now)!!.position,now,8.0,r.correctionSpeed)
            assertTrue(abs(metres(next)-metres(visible))<6.0)
            visible=next
        }
        assertTrue("Current GPS wins over an old prediction",abs(metres(visible)-64.0)<15.0)
    }

    @Test fun stateEmissionsAndFramesCannotSpendTheCorrectionBudgetTwice() {
        val limiter=NavigationPositionLimiter()
        limiter.commit(origin,100.0,8.0)
        limiter.commit(at(120.0),100.05,8.0,40.0)
        limiter.commit(at(120.0),100.09,8.0,40.0)
        val visible=limiter.commit(at(120.0),100.14,8.0,40.0)
        assertTrue("<6m over the entire 140ms interval, not per callback",metres(visible)<=5.601)
    }

    @Test fun twoAccurateLookingProjectionGlitchesDoNotAuthorizeRecovery() {
        val e=NavigationRecoveryEvidence()
        assertFalse(e.observe(0.0,at(0.0),8.0,5.0,100.0,false,5.0,0.0))
        assertTrue(e.observe(8.0,at(8.0),8.0,5.0,101.0,false,5.0,0.0))
        assertFalse(e.observe(129.0,at(129.0),8.0,5.0,102.0,false,5.0,0.0))
        assertFalse("A second point on the wrong segment is still only two glitches",
            e.observe(137.0,at(137.0),8.0,5.0,103.0,false,5.0,0.0))
    }
}
