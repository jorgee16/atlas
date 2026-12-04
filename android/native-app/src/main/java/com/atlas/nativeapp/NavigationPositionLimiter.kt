package com.atlas.nativeapp

import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.max

/** Final presentation bound shared by frame ticks and state emissions.
 * Does not extrapolate/filter normal route movement a second time. It only
 * bridges discontinuities (first matching, route/free handoff and recovery).
 */
internal class NavigationPositionLimiter {
    private var position:Coordinate?=null
    private var lastTime=Double.NaN
    var active=false
        private set
    fun reset() { position=null;lastTime=Double.NaN;active=false }
    fun commit(target:Coordinate,now:Double,speed:Double,correctionSpeed:Double=0.0):Coordinate {
        val previous=position
        if(previous==null) {position=target;lastTime=now;active=false;return target}
        if(!now.isFinite() || now<=lastTime)return previous
        // Account for ordinary slow frames down to 4 FPS. Truncating every
        // 250ms interval to 100ms caps an 8m/s cursor at 6.64m/s forever.
        // Long suspensions still have a bounded budget; resume/start epochs
        // explicitly rebase instead of replaying their elapsed distance.
        val dt=(now-lastTime).coerceAtMost(.25)
        lastTime=now
        // A position correction is not evidence of travel. Never animate
        // toward a new road projection when there is no confirmed motion.
        // A new navigation epoch may reset the limiter explicitly.
        if (!speed.isFinite() || speed < 0.45) {
            active=false
            return previous
        }
        val distance=hypot((target.lat-previous.lat)*111320.0,
            (target.lon-previous.lon)*111320.0*cos(Math.toRadians(target.lat)))
        val ordinary=max(4.0,(speed.takeIf { it.isFinite() && it>=0.0 } ?: 0.0)*1.7+3.0)
        val budget=if(correctionSpeed.isFinite() && correctionSpeed>0.0)
            minOf(5.5,minOf(40.0,max(ordinary,correctionSpeed))*dt) else ordinary*dt
        val fraction=if(distance>budget && distance>0.0)budget/distance else 1.0
        val next=Coordinate(previous.lat+(target.lat-previous.lat)*fraction,
            previous.lon+(target.lon-previous.lon)*fraction)
        position=next
        active=distance-budget>.001
        return next
    }
}
