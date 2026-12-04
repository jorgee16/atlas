package com.atlas.nativeapp

import kotlin.math.*

/** Permission for a bounded VISUAL correction, never native progress or speed.
 * One accurate projection cannot establish recovery: require a second timely
 * fix with physically consistent forward motion close to the observed GPS.
 */
internal class NavigationRecoveryEvidence {
    private var previousAt=Double.NaN
    private var previousAlong=0.0
    private var previousPosition:Coordinate?=null
    private var consistentIntervals=0
    private var requiredIntervals=1
    fun reset() { previousAt=Double.NaN;previousPosition=null;consistentIntervals=0;requiredIntervals=1 }
    fun observe(along:Double,position:Coordinate,speed:Double,accuracy:Double,
                time:Double,walking:Boolean,bearingAccuracy:Double?,projectionGap:Double):Boolean {
        val reliable=along.isFinite() && time.isFinite() && speed.isFinite() &&
            speed >= (if(walking).45 else 3.0) && accuracy.isFinite() &&
            accuracy in 0.0..(if(walking)15.0 else 25.0) &&
            projectionGap.isFinite() && projectionGap in 0.0..max(22.0,accuracy*2) &&
            (bearingAccuracy==null || bearingAccuracy.isFinite() && bearingAccuracy in 0.0..25.0)
        if(!reliable) {reset();return false}
        val dt=time-previousAt
        val previous=previousPosition
        val delta=along-previousAlong
        val displacement=previous?.let { hypot((position.lat-it.lat)*111320.0,
            (position.lon-it.lon)*111320.0*cos(Math.toRadians(position.lat))) } ?: 0.0
        val consistent=previous!=null && dt in .35..2.5 &&
            delta in speed*dt*.2..(speed*dt*2.5+accuracy) &&
            displacement in speed*dt*.2..(speed*dt*2.5+accuracy)
        if(consistent)consistentIntervals++ else {
            consistentIntervals=0
            // A sudden projection jump differs from reacquiring GPS after a
            // known blackout. Do not let a second point on that wrong segment
            // make a two-fix GNSS glitch authorize fast correction.
            requiredIntervals=if(previous!=null && dt in .35..2.5)2 else 1
        }
        previousAt=time;previousAlong=along;previousPosition=position
        return consistent && consistentIntervals>=requiredIntervals
    }
}
