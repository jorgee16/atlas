package com.atlas.nativeapp

import org.junit.Assert.*
import org.junit.Test
import kotlin.math.abs

class NavigationRenderClockTest {
    private val origin=Coordinate(38.7,-9.1)
    private fun at(metres:Double)=Coordinate(origin.lat+metres/111320.0,origin.lon)
    private fun metres(point:Coordinate)=(point.lat-origin.lat)*111320.0

    @Test fun oneHertzMovementDoesNotAccumulateLagAtLowRenderRates() {
        for(fps in listOf(4,5,10,30,60)) for(speed in listOf(8.0,12.0)) {
            val renderer=NavigationRenderInterpolator().apply {
                setRoute(listOf(origin,at(4000.0)),4000.0)
                acceptGps(0.0,origin,speed,5.0,100.0,false,5.0)
            }
            val limiter=NavigationPositionLimiter()
            var previous=limiter.commit(renderer.sample(100.0)!!.position,100.0,speed)
            for(frame in 1..120*fps) {
                val elapsed=frame.toDouble()/fps
                val now=100.0+elapsed
                if(frame%fps==0)renderer.acceptGps(speed*elapsed,at(speed*elapsed),speed,5.0,now,false,5.0)
                val visible=limiter.commit(renderer.sample(now)!!.position,now,speed)
                assertTrue("No large cursor step at $fps FPS",abs(metres(visible)-metres(previous))<6.0)
                if(elapsed>=10.0)assertTrue(
                    "Growing visual lag at $fps FPS / $speed m/s: truth=${speed*elapsed}, visible=${metres(visible)}",
                    abs(speed*elapsed-metres(visible))<5.0)
                previous=visible
            }
        }
    }

    @Test fun longRenderPauseStillCannotTeleportToANewProjection() {
        val renderer=NavigationRenderInterpolator().apply {
            setRoute(listOf(origin,at(4000.0)),4000.0)
            acceptGps(0.0,origin,12.0,5.0,100.0,false)
        }
        val limiter=NavigationPositionLimiter()
        limiter.commit(renderer.sample(100.0)!!.position,100.0,12.0)
        renderer.acceptGps(121.5,at(121.5),12.0,5.0,105.0,false)
        val visible=limiter.commit(renderer.sample(105.0)!!.position,105.0,12.0)
        assertTrue("Ordinary frame recovery remains bounded",metres(visible)<6.0)
    }
}
