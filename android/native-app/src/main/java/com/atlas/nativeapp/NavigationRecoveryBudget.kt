package com.atlas.nativeapp

import kotlin.math.*

/** Shared elapsed-time budget, not speed/progress in the navigation model.
 * Slow verified-recovery frames must not discard time; ordinary frames and
 * long suspensions keep their existing conservative clock.
 */
internal object NavigationRecoveryBudget {
    fun correcting(rate:Double)=rate.isFinite() && rate>0.0
    fun elapsed(seconds:Double,rate:Double)=seconds.coerceIn(0.0,if(correcting(rate)).5 else .25)
    fun metres(speed:Double,rate:Double,dt:Double):Double {
        val physical=speed.takeIf { it.isFinite() && it>=0.0 } ?: 0.0
        val ordinary=max(4.0,physical*1.7+3.0)
        if(!correcting(rate))return ordinary*dt
        val ceiling=physical+32.0
        return min(frameCap(physical,dt,dt),min(ceiling,max(ordinary,rate))*dt)
    }

    fun frameCap(physical:Double,dt:Double,visibleDt:Double):Double {
        // Preserve the <6m fast-frame bound at the replay's 8m/s. Permit
        // only the additional elapsed time above 250ms on slower frames.
        // A cap must also never make the cursor slower than real highway motion.
        // 10cm margin below the existing 6m gate. Long-frame correction is
        // capped separately; genuine highway travel must still be possible.
        return max(physical*dt*1.2,min(15.5,5.9+(physical+32.0)*max(0.0,visibleDt-.25)))
    }
}
