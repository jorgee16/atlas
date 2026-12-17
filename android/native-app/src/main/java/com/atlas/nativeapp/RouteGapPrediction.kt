package com.atlas.nativeapp

import org.json.JSONObject
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.min

/** Visual-only prediction bounded by age, speed, distance and route endpoint. */
internal object RouteGapPrediction {
    private const val MAX_GAP_SECONDS = 60.0
    private const val MAX_GAP_METERS = 1500.0

    // Both the foreground service and the activity deliver location callbacks.
    // Network locations are not evidence that GNSS has returned in a tunnel.
    fun protectGpsAnchor(last:Fix, guidance:JSONObject, incoming:Fix):Boolean {
        if (last.provider!="gps" || incoming.provider!="network" ||
            incoming.time-last.time !in 0.0..MAX_GAP_SECONDS) return false
        return strongAnchor(last) && canFollow(guidance) &&
            NavigationResumePolicy.currentGuidance(last.time,guidance.optDouble("gpsFixTime",Double.NaN))
    }

    private fun strongAnchor(fix:Fix) = fix.motionConfirmed==true &&
        fix.accuracy in 0.0..18.0 && StationaryMapPosition.visualSpeed(fix)>=3.0 &&
        fix.provider!="network"

    private fun canFollow(g:JSONObject):Boolean =
        !g.optBoolean("offRouteConfirmed",false) &&
        g.optString("state") !in listOf("arrived","reroute","checking","changed") &&
        (g.optString("state")!="reduced" || g.has("predictedAt")) &&
        g.optDouble("offRoute",0.0) in 0.0..60.0

    fun update(route:JSONObject,g:JSONObject,fix:Fix,now:Double,walking:Boolean):JSONObject? {
        val age=now-fix.time
        if (!age.isFinite() || age<2.0 || g.optString("state")=="arrived" ||
            !NavigationResumePolicy.currentGuidance(fix.time,g.optDouble("gpsFixTime",Double.NaN))) return null
        // The service and activity clocks can fire in the same frame.
        val prior=g.optDouble("predictedAt",Double.NEGATIVE_INFINITY)
        if (now-prior<0.45) return null
        if (!walking) predict(route,g,fix,now)?.let { return it.put("gpsLost",true).put("gpsHolding",false) }
        if (g.optBoolean("gpsHolding",false)) return null
        return JSONObject(g.toString()).put("gpsLost",true).put("gpsHolding",true)
    }

    fun predict(route: JSONObject, guidance: JSONObject, fix: Fix, now: Double): JSONObject? {
        // GPS is published before its asynchronous JNI projection. A newer
        // fix must never lend its timestamp to the previous fix's route point.
        if (!NavigationResumePolicy.currentGuidance(fix.time,
                guidance.optDouble("gpsFixTime", Double.NaN))) return null
        // Prediction must never turn noisy, unconfirmed GNSS movement into
        // a virtual drive, even if a provider supplies a nonzero speed.
        if (fix.motionConfirmed == false) return null
        val age = now - fix.time
        // A sudden sustained GNSS blackout at confirmed driving speed may
        // be a tunnel. Hold the last REAL speed, and constrain virtual travel
        // strictly to the existing route. Do not simulate indefinite driving:
        // without mapped tunnel metadata, signal loss alone is not proof of
        // a tunnel and the car may have stopped inside one.
        val visualSpeed = StationaryMapPosition.visualSpeed(fix)
        val strongBlackout = strongAnchor(fix)
        val horizon = if (strongBlackout) MAX_GAP_SECONDS else 9.0
        val distanceCap = if (strongBlackout) MAX_GAP_METERS else 110.0
        if (!age.isFinite() || age < 2.0 || age > horizon ||
            !visualSpeed.isFinite() || visualSpeed < 2.0 || fix.accuracy !in 0.0..35.0 ||
            !canFollow(guidance)) return null
        if (guidance.optDouble("predictedAt", fix.time) >= now) return null
        val points = route.optJSONArray("points") ?: return null
        val total = route.optDouble("distanceMeters")
        val base = guidance.optDouble("predictionBaseAlong", guidance.optDouble("along"))
        if (points.length() < 2 || !total.isFinite() || total <= 0 || !base.isFinite()) return null
        val target = min(total - 30.0,
            base + min(distanceCap, age * min(visualSpeed, if(strongBlackout) 36.1 else 25.0)))
        val previous = guidance.optDouble("along")
        if (target <= previous) return null
        val cumulative=distances(points)
        val length=cumulative.last()
        if (!length.isFinite() || length<=0.0) return null
        val targetLength=target / total * length
        val found=cumulative.binarySearch(targetLength)
        val i=(if(found>=0) found else -found-2).coerceIn(0,points.length()-2)
        val segment=cumulative[i+1]-cumulative[i]
        val traversed=cumulative[i]
        val a=points.getJSONArray(i)
        val b=points.getJSONArray(i+1)
        val f=if(segment>0) ((targetLength-traversed)/segment).coerceIn(0.0,1.0) else 0.0
        return JSONObject(guidance.toString()).apply {
            put("lat", a.getDouble(1) + (b.getDouble(1) - a.getDouble(1)) * f)
            put("lon", a.getDouble(0) + (b.getDouble(0) - a.getDouble(0)) * f)
            put("segment", i)
            put("along", target)
            put("remaining", total - target)
            put("toManeuver", (guidance.optDouble("toManeuver",0.0) - (target - previous)).coerceAtLeast(0.0))
            put("seconds", (guidance.optDouble("seconds",0.0) - (target - previous) / visualSpeed).coerceAtLeast(0.0))
            put("state", "reduced")
            put("predictionBaseAlong", base)
            put("predictedAt", now)
            put("gpsBlackoutPrediction", strongBlackout)
            put("estimatedSpeed", (target-base)/age)
        }
    }

    // Route geometry is immutable. Reuse its cumulative lengths across gap ticks.
    private var cachedPoints=java.lang.ref.WeakReference<org.json.JSONArray>(null)
    private var cachedLengths=DoubleArray(0)
    @Synchronized private fun distances(points:org.json.JSONArray):DoubleArray {
        if (cachedPoints.get()===points && cachedLengths.size==points.length()) return cachedLengths
        val lengths = DoubleArray(points.length())
        var length = 0.0
        for (i in 0 until points.length()-1) {
            val a = points.getJSONArray(i)
            val b = points.getJSONArray(i + 1)
            val mid = Math.toRadians((a.getDouble(1) + b.getDouble(1)) / 2.0)
            val dy = (b.getDouble(1) - a.getDouble(1)) * 111320.0
            val dx = (b.getDouble(0) - a.getDouble(0)) * 111320.0 * cos(mid)
            length += hypot(dx, dy)
            lengths[i+1] = length
        }
        cachedPoints=java.lang.ref.WeakReference(points)
        cachedLengths=lengths
        return lengths
    }
}
