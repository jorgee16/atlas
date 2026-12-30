package com.atlas.nativeapp

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.os.Bundle
import android.os.SystemClock
import android.view.Choreographer
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.ImageView
import org.json.JSONArray
import org.json.JSONObject
import org.maplibre.android.MapLibre
import org.maplibre.android.gestures.MoveGestureDetector
import org.maplibre.android.gestures.RotateGestureDetector
import org.maplibre.android.gestures.ShoveGestureDetector
import org.maplibre.android.gestures.StandardScaleGestureDetector
import org.maplibre.android.annotations.IconFactory
import org.maplibre.android.annotations.Marker
import org.maplibre.android.annotations.MarkerOptions
import org.maplibre.android.camera.CameraPosition
import org.maplibre.android.camera.CameraUpdateFactory
import org.maplibre.android.geometry.LatLng
import org.maplibre.android.geometry.LatLngBounds
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.MapView
import org.maplibre.android.maps.Style
import kotlin.math.abs
import kotlin.math.min

@Suppress("DEPRECATION")
class AtlasMap(private val context: Context, private val regions: RegionStore, val dark: Boolean) {
    val view: MapView
    private var map: MapLibreMap? = null
    var onPan: (() -> Unit)? = null
    var selectingOrigin = false
    var onPoint: ((Coordinate) -> Unit)? = null
    var onPlace: ((JSONObject) -> Unit)? = null
    var onRoute: ((JSONObject) -> Unit)? = null
    private val cameraState = NavigationCameraState()
    var follow: Boolean
        get() = cameraState.mode == NavigationCameraState.Mode.FOLLOWING
        set(value) { requestCamera(if(value) NavigationCameraState.Mode.FOLLOWING else NavigationCameraState.Mode.FREE) }
    var headingUp = true
    /** Applied before each render; source switching does not alter active routes. */
    var sourceMode: String = MapSourcePolicy.AUTO
        set(value) {
            require(MapSourcePolicy.isValid(value))
            if (field != value) {
                field = value
                onlineFailed = false
            }
        }
    var visualStyle: String=MapVisualStyle.STREETS
        set(value){
            require(MapVisualStyle.valid(value))
            if(field!=value){field=value;onlineFailed=false}
        }
    val activeVisualStyle:String
        get()=if(styleLoading)"loading"
            else if(loadedSource==MapSourcePolicy.ONLINE &&
                MapVisualStyle.usesImagery(visualStyle,sourceMode) && !onlineFailed)
                    visualStyle else if(MapVisualStyle.isImagery(visualStyle)) MapVisualStyle.STREETS else visualStyle
    var onMapSourceChanged: (() -> Unit)? = null
    internal var overviewInsets: (() -> IntArray)? = null
    internal var followBottomOcclusion: (() -> Int)? = null
    private var settledFollowBottomOcclusion=0
    private var chromeLayoutGeneration = 0L
    internal fun onChromeLayout() {
        // Navigation guidance is rebuilt at each GPS tick. Its Android views
        // briefly pass through intermediate sizes before settling. Fitting
        // Overview against those transient insets re-centers the camera as
        // the moving cursor updates, even when the final UI bounds are equal.
        // Only refit AFTER all layout passes have settled, and only if the
        // requested padding actually differs from the installed padding.
        val generation=++chromeLayoutGeneration
        view.postDelayed({
            if(generation!=chromeLayoutGeneration)return@postDelayed
            settledFollowBottomOcclusion=followBottomOcclusion?.invoke() ?: 0
            if(cameraState.mode==NavigationCameraState.Mode.FREE || styleLoading)return@postDelayed
            val expected=if(cameraState.mode==NavigationCameraState.Mode.FOLLOWING)
                current?.let { followPadding(it).toList() } ?: return@postDelayed
                else overviewInsets?.invoke()?.map { it.toDouble() } ?: return@postDelayed
            val actual=map?.cameraPosition?.padding ?: return@postDelayed
            if(expected.size!=4 || actual.size!=4)return@postDelayed
            if(expected.indices.all { abs(expected[it]-actual[it])<1.0 })return@postDelayed
            cameraState.viewportChanged()
            applyCameraMode()
        }, 180L)
    }
    private var loadedSource = "loading"
    val activeMapSource: String get() = if (styleLoading) "loading" else loadedSource
    val centerPoint: Coordinate get() = map?.cameraPosition?.target?.let { Coordinate(it.latitude,it.longitude) }
        ?: current?.fix?.point ?: Coordinate(38.7223,-9.1393)
    private var restoreCamera = false
    private var styleKey = ""
    private var styleLoading = false
    private var styleGeneration = 0L
    private var onlineFailed = false
    private var current: AtlasState? = null
    private var route: JSONObject? = null
    private var options: List<JSONObject>? = null
    private var destination: JSONObject? = null
    private var displayedOrigin: Coordinate? = null
    private var pickedPlace: JSONObject? = null
    private var shownPick: JSONObject? = null
    private var shownFinish: LatLng? = null
    private var markerTab: String? = null
    private var nearby: List<JSONObject>? = null
    // A screen-space Android view avoids the legacy annotation texture path,
    // which renders custom cursor bitmaps as white silhouettes on software GPUs.
    // Geometry still comes from MapLibre projection, including camera padding/tilt.
    private val cursorBitmap by lazy { createPositionBitmap() }
    private val positionCursor = ImageView(context).apply {
        visibility = View.GONE
        isClickable = false
        contentDescription = "Your location"
    }
    private var positionCoordinate: Coordinate? = null
    private var gestureDepth = 0
    /** The debug accuracy circle is a screen overlay, never a fake road/POI. */
    var diagnosticsEnabled: Boolean = false
        set(value) {
            if (field != value) {
                field = value
                gpsAccuracyOverlay.visibility = if(value) View.VISIBLE else View.GONE
                gpsAccuracyOverlay.invalidate()
            }
        }
    private val gpsAccuracyOverlay = object : View(context) {
        private val inner = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color=Color.argb(42,42,139,255);style=Paint.Style.FILL
        }
        private val rim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color=Color.argb(220,63,163,255);style=Paint.Style.STROKE
            strokeWidth=2.2f*resources.displayMetrics.density
        }
        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            if(!diagnosticsEnabled) return
            val gps=current?.fix ?: return
            val pos=gps.point
            val east=GpsAccuracyCircleGeometry.eastLongitude(
                pos.lat,pos.lon,gps.accuracy) ?: return
            val projection=map?.projection ?: return
            val center=projection.toScreenLocation(LatLng(pos.lat,pos.lon))
            val edge=projection.toScreenLocation(LatLng(pos.lat,east))
            val radius=kotlin.math.hypot(center.x-edge.x,center.y-edge.y)
            if(!radius.isFinite()||radius<=0f) return
            canvas.drawCircle(center.x,center.y,radius,inner)
            canvas.drawCircle(center.x,center.y,radius,rim)
        }
    }
    private val markers = mutableListOf<Marker>()
    private val places = mutableMapOf<Long, JSONObject>()
    private val routeLayers = mutableListOf<RouteLineRenderer>()
    private var activeRouteLayer: RouteLineRenderer? = null
    private val visualRoutes = java.util.IdentityHashMap<JSONObject, Pair<Boolean, RouteVisualSmoothing.Prepared>>()
    private var geometry = emptyList<LatLng>()
    private var lastSegment = -1
    private var lastFixTime = -1.0
    private var lastCameraMoveMs = 0L
    private var lastCompassMoveMs = 0L
    private var deviceHeading: Double? = null
    private val headingStabilizer = MotionHeadingStabilizer()
    private val stationaryPosition = StationaryMapPosition()
    private val renderInterpolator = NavigationRenderInterpolator()
    private val choreographer by lazy { Choreographer.getInstance() }
    private var frameScheduled = false
    private var framesEnabled = false
    // While the Activity is stopped NavigationService keeps receiving fixes.
    // Never animate the stale on-screen cursor over the distance travelled away.
    private var backgroundPausedAt = Double.NaN
    private var resumeSyncPending = false
    // After a foreground catch-up, do not draw further dead-reckoning
    // predictions based on the SAME fix. Wait for a genuinely newer GPS fix.
    // Otherwise the stopped foreground observer replays a 9-second tunnel
    // prediction even if no new location has actually been measured.
    private var resumeAnchorFixTime = Double.NaN
    private var lastRenderedFrameAt = 0.0
    private var lastRenderedMarker: Coordinate? = null
    private var lastTrustedGuidanceAt = Double.NEGATIVE_INFINITY
    private var interpolatedRoute: JSONObject? = null
    private var cameraRoute: JSONObject? = null
    private var wasNavigating = false
    private var routeRendering = false
    private var initialRoadMatchAccepted = false
    // A genuinely newer, accurate GPS fix may establish the initial visual
    // reference once. This must not be reused when GNSS recovers mid-trip.
    private var navigationStartAt = Double.NaN
    private var navigationStartFixTime = Double.NaN
    private var initialGpsAlignmentPending = false
    private val offRoutePresentation = NavigationOffRoutePresentation()
    private var lastCameraCue: JSONObject? = null
    private var lastCameraFraming: NavigationCameraFraming.Target? = null
    private var roundaboutVisualUntil = Double.NEGATIVE_INFINITY
    private var tunnelRecoveryPending = false
    private var lastRecoveryObservedFix = Double.NEGATIVE_INFINITY
    private val freePosition = NavigationPositionInterpolator()
    private val presentedPosition = NavigationPositionLimiter()
    /** Installed only by instrumented debug replay; no JSON work in production frames. */
    internal var onDebugFrame: ((JSONObject) -> Unit)? = null
    private var debugFrameCount = 0L
    private var lastMarkerAngle = Double.NaN
    private var cameraRouteTangent: Double? = null
    private var cameraHeadingSource = "gps"
    private var cameraHeadingTarget = Double.NaN
    // Switching heading-up/north-up is a short, explicit camera transition.
    // Keep one frame-clock owner; do not start MapLibre animations in parallel.
    private var compassChangedAt = Double.NEGATIVE_INFINITY
    private val navigationFrame = Choreographer.FrameCallback { _ ->
        frameScheduled = false
        if (!framesEnabled || styleLoading || resumeSyncPending) return@FrameCallback
        val s = current ?: return@FrameCallback
        if (!s.navigating || s.fix == null || map == null) return@FrameCallback
        // Choreographer's frame clock may exclude deep sleep, while GPS fix
        // timestamps include it. Use the same elapsed-realtime clock for both.
        val time = SystemClock.elapsedRealtimeNanos() / 1e9
        // Throttle expensive MapLibre annotation updates to ~30 FPS.
        if (time - lastRenderedFrameAt < 0.032) {
            scheduleNavigationFrame()
            return@FrameCallback
        }
        val deltaTime = (time - lastRenderedFrameAt).coerceIn(0.0,0.1)
        lastRenderedFrameAt = time
        // A scheduled route frame must never overwrite a newer off-route fix.
        val routeFrame = if (routeRendering) renderInterpolator.sample(time) else null
        val roundaboutActive = roundaboutViewActive(s,time)
        val freeFrame = if (routeFrame == null) freePosition.sample(time) else null
        val desiredPosition = routeFrame?.position ?: freeFrame?.first ?: lastRenderedMarker
            ?: return@FrameCallback
        val visibleTarget = NavigationCursorPresentation.choose(
            lastRenderedMarker,desiredPosition,s.fix,false)
        val position=presentedPosition.commit(visibleTarget,time,
            StationaryMapPosition.visualSpeed(s.fix),routeFrame?.let { renderInterpolator.correctionSpeed } ?: 0.0)
        val markerActive = (routeFrame?.active ?: freeFrame?.second ?: false) || presentedPosition.active
        val last = lastRenderedMarker
        if (last == null || distanceMeters(last,position) > 0.001) {
            setPosition(position)
            lastRenderedMarker=position
        }
        val ready = map ?: return@FrameCallback
        val travelBearing=travelHeading(s,s.fix)
        val speed=StationaryMapPosition.visualSpeed(s.fix)
        val guidance=s.guidance
        val tangent=if(follow && headingUp && !s.walking && routeFrame!=null)
            renderInterpolator.visualBearingAt(
                position,routeFrame.along,if(speed>12.0)10.0 else 4.0)
            else null
        val trustedTangent=NavigationCameraBehavior.trustedRouteBearing(
            tangent,travelBearing,s.fix.providerBearing,s.fix.bearingAccuracy,
            speed,s.fix.accuracy,time-s.fix.time,s.fix.motionConfirmed,
            guidance!=null && NavigationResumePolicy.currentHeadingGuidance(
                time,s.fix.time,guidance.optDouble("gpsFixTime",Double.NaN)),
            guidance?.optString("state") ?: "",
            guidance?.optDouble("offRoute",Double.POSITIVE_INFINITY)
                ?: Double.POSITIVE_INFINITY,
            s.busy || offRoutePresentation.active)
        cameraRouteTangent=tangent
        cameraHeadingSource=if(trustedTangent!=null)"route" else "gps"
        val desiredHeading=if(!headingUp)0.0 else trustedTangent?:travelBearing
        cameraHeadingTarget=desiredHeading
        var followingAngle = ready.cameraPosition.bearing
        if (follow && !cameraState.pending) {
            val camera = ready.cameraPosition
            val turnRate=NavigationCameraBehavior.rotationRate(
                time-compassChangedAt,
                AtlasHeading.signedDelta(camera.bearing,desiredHeading),
                speed,roundaboutActive)
            val angle = AtlasHeading.normalize(camera.bearing+
                NavigationCameraBehavior.rotationDelta(
                    AtlasHeading.signedDelta(camera.bearing,desiredHeading),
                    turnRate,deltaTime))
            followingAngle = angle
            val framing = visualFraming(s,roundaboutActive)
            val cameraEasing = 1-kotlin.math.exp(-1.6*deltaTime)
            val zoom = camera.zoom+(framing.zoom-camera.zoom)*cameraEasing
            val tilt = camera.tilt+(framing.tilt-camera.tilt)*cameraEasing
            val center = camera.target ?: LatLng(position.lat,position.lon)
            val centerCoordinate = Coordinate(center.latitude,center.longitude)
            val centerEase = 1-kotlin.math.exp(-6.0*deltaTime)
            val cameraPos = Coordinate(
                center.latitude+(position.lat-center.latitude)*centerEase,
                center.longitude+(position.lon-center.longitude)*centerEase
            )
            // Compare against the final target, just as the frame scheduler
            // does. Comparing only the eased step leaves a dead zone where
            // frames run forever without moving the camera to its target.
            if (NavigationCameraBehavior.cameraNeedsUpdate(
                    distanceMeters(centerCoordinate,position),
                    AtlasHeading.signedDelta(camera.bearing,desiredHeading),
                    camera.zoom-framing.zoom,camera.tilt-framing.tilt)) {
                ready.moveCamera(CameraUpdateFactory.newCameraPosition(
                    CameraPosition.Builder().target(LatLng(cameraPos.lat,cameraPos.lon))
                        .bearing(angle).zoom(zoom).tilt(tilt).padding(followPadding(s)).build()
                ))
            }
        }
        // One render clock owns both the map's rotation and the cursor icon.
        // In heading-up guided follow, the arrow stays forward on the screen.
        val cursor = NavigationCameraBehavior.cursorAngle(
            true,follow,headingUp,travelBearing,followingAngle)
        updatePositionIcon(cursor)
        val camera = ready.cameraPosition
        val error = camera.target?.let {
            distanceMeters(Coordinate(it.latitude,it.longitude),position)
        } ?: Double.POSITIVE_INFINITY
        val expected=desiredHeading
        val framing = visualFraming(s,roundaboutActive)
        presentedPosition.framePresented(SystemClock.elapsedRealtimeNanos()/1e9)
        debugFrameCount++
        onDebugFrame?.invoke(debugSnapshot())
        if (NavigationCameraBehavior.shouldContinueFrame(follow,markerActive,
                error,AtlasHeading.signedDelta(camera.bearing,expected),
                camera.zoom-framing.zoom,camera.tilt-framing.tilt))
            scheduleNavigationFrame()
    }
    private fun updatePositionIcon(degrees: Double) {
        // Camera bearings may fluctuate while finger-dragging/zooming. Keep
        // the arrow orientation fixed during the gesture; its geographic
        // position still follows the MapLibre projection.
        if (gestureDepth>0 || positionCoordinate == null || !degrees.isFinite()) return
        if (!lastMarkerAngle.isFinite() ||
            AtlasHeading.angleDifference(lastMarkerAngle,degrees) > 1.2) {
            lastMarkerAngle = degrees
            positionCursor.rotation = degrees.toFloat()
        }
    }
    private fun releaseFollowForGesture() {
        if (cameraState.mode == NavigationCameraState.Mode.FREE) return
        requestCamera(NavigationCameraState.Mode.FREE)
        // The panel must not resize while the finger is still dragging.
    }
    private fun beginUserGesture() {
        gestureDepth++
        releaseFollowForGesture()
    }
    private fun endUserGesture() {
        gestureDepth=(gestureDepth-1).coerceAtLeast(0)
        if(gestureDepth>0)return
        val fix=current?.fix
        val ready=map
        if(fix!=null&&ready!=null)
            updatePositionIcon(NavigationCameraBehavior.cursorAngle(
                current?.navigating==true,follow,headingUp,
                travelHeading(current!!,fix),ready.cameraPosition.bearing))
        // All bottom-sheet changes happen after the gesture, never mid-pan.
        view.post { onPan?.invoke() }
    }
    private fun requestCamera(mode: NavigationCameraState.Mode) {
        cameraState.request(mode)
        map?.cancelTransitions()
        applyCameraMode()
    }
    private fun followPadding(s: AtlasState): DoubleArray =
        NavigationFollowFraming.padding(view.width,view.height,
            s.navigating,headingUp,view.width > view.height,
            settledFollowBottomOcclusion.toDouble(),
            44.0*context.resources.displayMetrics.density)

    /**
     * Orientation is a VIEWPORT change, never a fresh GPS epoch.
     * Keep the same render interpolator, stationary anchor, last visible
     * coordinate and native guidance. Only camera padding is reapplied.
     */
    internal fun onViewportConfigurationChanged() {
        view.post {
            settledFollowBottomOcclusion=followBottomOcclusion?.invoke() ?: 0
            cameraState.viewportChanged()
            applyCameraMode()
            updatePositionPlacement()
            if(current?.navigating==true) scheduleNavigationFrame()
        }
    }

    /** Only current JNI guidance may set a new camera target. Never use a
     * predicted/stale fix to trigger a dramatic zoom during rerouting or GPS loss.
     * Holding the previous target also avoids zoom pulsing at 1 Hz.
     */
    private fun desiredFraming(s: AtlasState): NavigationCameraFraming.Target {
        if (!s.navigating) return NavigationCameraFraming.Target(15.0, 0.0)
        if (s.walking) return NavigationCameraFraming.target(true, 0.0, null)
        val guidance = s.guidance
        val fix = s.fix
        if (guidance != null && fix != null && guidance !== lastCameraCue &&
            guidance.optString("state") !in listOf("checking","reroute","changed","reduced","arrived") &&
            NavigationResumePolicy.currentGuidance(
                fix.time,guidance.optDouble("gpsFixTime",Double.NaN))) {
            val i = guidance.optInt("maneuver",-1)
            val cues = s.route?.optJSONArray("maneuvers")
            val currentCue = if (i>=0) cues?.optJSONObject(i) else null
            val nextAfterDepart = if (currentCue?.optString("type")=="depart") {
                val at = cues?.optJSONObject(i+1)?.optDouble("at",Double.NaN)
                val along = guidance.optDouble("along",Double.NaN)
                if (at != null && at.isFinite() && along.isFinite()) at-along else null
            } else null
            val distance = if (currentCue != null)
                NavigationCameraFraming.upcomingDistance(
                    currentCue.optString("type"),
                    guidance.optDouble("toManeuver",Double.NaN),nextAfterDepart)
                else null
            lastCameraFraming=NavigationCameraFraming.target(false,
                StationaryMapPosition.visualSpeed(fix),distance)
            lastCameraCue=guidance
        }
        return lastCameraFraming ?: NavigationCameraFraming.target(false,
            StationaryMapPosition.visualSpeed(fix ?: return NavigationCameraFraming.Target(17.4,57.0)),null)
    }

    private fun roundaboutViewActive(s: AtlasState, now: Double): Boolean {
        if (!s.navigating || s.walking || !follow || !headingUp || s.fix==null ||
            s.guidance==null || s.route==null) return false
        val guidance=s.guidance
        val next=s.route.optJSONArray("maneuvers")
            ?.optJSONObject(guidance.optInt("maneuver",-1))
        val distance=guidance.optDouble("toManeuver",Double.POSITIVE_INFINITY)
        val fixAge=now-s.fix.time
        if(next?.optString("type")=="roundabout" && distance in 0.0..140.0 &&
            fixAge in 0.0..4.0 &&
            guidance.optDouble("offRoute",Double.POSITIVE_INFINITY)<
                maxOf(22.0,s.fix.accuracy*1.5) &&
            guidance.optString("state") !in listOf("checking","reroute","changed")) {
            roundaboutVisualUntil=now+10.0
        }
        return now<roundaboutVisualUntil &&
            guidance.optString("state") !in listOf("reroute","changed")
    }
    private fun visualFraming(s: AtlasState, roundabout: Boolean): NavigationCameraFraming.Target {
        val ordinary=desiredFraming(s)
        if(!roundabout)return ordinary
        val distance=s.guidance?.optDouble("toManeuver",0.0) ?: 0.0
        return NavigationCameraFraming.roundaboutTarget(
            ordinary,if(distance in 0.0..140.0)distance else 0.0,
            s.fix?.let(StationaryMapPosition::visualSpeed) ?: 0.0)
    }

    private fun overviewPoints(): List<LatLng> {
        if(geometry.size<2)return emptyList()
        val s=current
        if(s?.navigating!=true)return geometry
        val g=s.guidance
        val confirmed=g?.optDouble("predictionBaseAlong",g.optDouble("along",Double.NaN))
            ?: Double.NaN
        // Gap prediction can place the displayed cursor hundreds of metres
        // ahead. It must not remove unconfirmed road from detached Overview:
        // GPS recovery would then put that road behind the fitted UI bounds.
        val segment=s.route?.let { preparedRoute(it,s.walking).originalSegmentAtProgress(
            confirmed,it.optDouble("distanceMeters",Double.NaN)) } ?: 0
        val cursor=lastRenderedMarker?.let { LatLng(it.lat,it.lon) }
        return listOf(cursor ?: geometry[segment])+geometry.drop(segment)
    }
    private fun applyCameraMode() {
        if(!cameraState.pending || styleLoading || view.width==0 || view.height==0)return
        val ready=map ?: return
        if(ready.style==null)return
        val request=cameraState.revision
        val s=current ?: return
        when(cameraState.mode) {
            NavigationCameraState.Mode.FOLLOWING -> {
                val fix=s.fix ?: return
                val target=lastRenderedMarker ?: fix.point
                // Reframe immediately, but let the navigation frame clock own yaw.
                // A new route or HUD inset can arrive while the car is stopped.
                val bearing=NavigationCameraBehavior.framingBearing(
                    s.navigating,headingUp,ready.cameraPosition.bearing,travelHeading(s,fix))
                val framing = desiredFraming(s)
                ready.cancelTransitions()
                ready.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition.Builder()
                    .target(LatLng(target.lat,target.lon)).zoom(framing.zoom).bearing(bearing)
                    .tilt(framing.tilt)
                    .padding(followPadding(s)).build()))
                lastFixTime=fix.time
                updatePositionIcon(NavigationCameraBehavior.cursorAngle(s.navigating,true,headingUp,
                    travelHeading(s,fix),bearing))
                cameraState.applied(request)
                if(s.navigating)scheduleNavigationFrame()
            }
            NavigationCameraState.Mode.OVERVIEW -> {
                val points=overviewPoints()
                if(points.size<2)return
                ready.cancelTransitions()
                // Padding is part of every transaction, never MapLibre's deprecated
                // cached setPadding. Normalize before measuring the route bounds.
                ready.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition.Builder(ready.cameraPosition)
                    .bearing(0.0).tilt(0.0).padding(0.0,0.0,0.0,0.0).build()))
                val d=context.resources.displayMetrics.density
                val insets=overviewInsets?.invoke() ?: intArrayOf((40*d).toInt(),(220*d).toInt(),(80*d).toInt(),(280*d).toInt())
                // Bounds calculation and its camera must share the same
                // insets. Clearing fitted padding shifts the whole route by
                // half the top/bottom difference, underneath the UI panels.
                val fitted=ready.getCameraForLatLngBounds(LatLngBounds.Builder().includes(points).build(),insets,0.0,0.0)
                    ?: return
                // The fitted route touched the clipping boundary exactly. The
                // route-progress cursor continues moving for several frames
                // after Overview is pressed, so even ~1 m of correction made
                // its first point disappear behind the guidance/bottom panels.
                // Reserve a density-aware visual margin without changing the
                // actual UI padding or causing continuous camera refits.
                val safetyZoom=OverviewCameraFit.zoomOut(
                    view.width,view.height,insets,d)
                ready.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition.Builder(fitted)
                    .zoom((fitted.zoom-safetyZoom).coerceAtLeast(ready.minZoomLevel))
                    .bearing(0.0).tilt(0.0).padding(insets.map { it.toDouble() }.toDoubleArray()).build()))
                cameraState.applied(request)
            }
            NavigationCameraState.Mode.FREE -> cameraState.applied(request)
        }
        updatePositionPlacement()
    }
    @SuppressLint("ClickableViewAccessibility") // Observer only: MapView retains touch/click handling.
    private fun observeDoubleTap() {
        val taps = GestureDetector(context,object: GestureDetector.SimpleOnGestureListener() {
            override fun onDoubleTap(event: MotionEvent): Boolean {
                releaseFollowForGesture()
                view.post { onPan?.invoke() }
                return false
            }
        })
        view.setOnTouchListener { _,event -> taps.onTouchEvent(event);false }
    }
    private fun setPosition(point: Coordinate) {
        positionCoordinate = point
        updatePositionPlacement()
    }
    private fun updatePositionPlacement() {
        val coordinate = positionCoordinate ?: return
        val ready = map ?: return
        if (styleLoading) return
        val screen = ready.projection.toScreenLocation(LatLng(coordinate.lat,coordinate.lon))
        val size = positionCursor.layoutParams.width
        positionCursor.translationX = screen.x-size*.5f
        positionCursor.translationY = screen.y-size*.5f
        positionCursor.visibility = View.VISIBLE
        if(view.indexOfChild(positionCursor)!=view.childCount-1)positionCursor.bringToFront()
    }
    private fun clearPosition() {
        positionCoordinate = null
        positionCursor.visibility = View.GONE
    }
    private fun distanceMeters(a: Coordinate,b: Coordinate): Double {
        val mid=Math.toRadians((a.lat+b.lat)/2)
        return kotlin.math.hypot((a.lat-b.lat)*111_320.0,
            (a.lon-b.lon)*111_320.0*kotlin.math.cos(mid))
    }
    private fun scheduleNavigationFrame() {
        if (!framesEnabled || frameScheduled || styleLoading) return
        frameScheduled=true
        choreographer.postFrameCallback(navigationFrame)
    }
    private fun stopNavigationFrames() {
        frameScheduled=false
        choreographer.removeFrameCallback(navigationFrame)
    }
    init {
        MapLibre.getInstance(context)
        view = MapView(context)
        observeDoubleTap()
        view.addOnLayoutChangeListener { _,l,t,r,b,ol,ot,or,ob ->
            if(r-l!=or-ol || b-t!=ob-ot) { cameraState.viewportChanged();applyCameraMode() }
        }
        val cursorSize = (44*context.resources.displayMetrics.density).toInt()
        positionCursor.setImageBitmap(cursorBitmap)
        view.addView(gpsAccuracyOverlay,FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,FrameLayout.LayoutParams.MATCH_PARENT))
        gpsAccuracyOverlay.isClickable=false
        gpsAccuracyOverlay.visibility=View.GONE
        view.addView(positionCursor,FrameLayout.LayoutParams(cursorSize,cursorSize,Gravity.TOP or Gravity.START))
        view.getMapAsync { ready ->
            map = ready
            ready.uiSettings.isCompassEnabled = false
            ready.uiSettings.isLogoEnabled = false
            ready.uiSettings.isAttributionEnabled = false
            ready.addOnMapLongClickListener { p ->
                if(current?.navigating==true) return@addOnMapLongClickListener false
                onPoint?.invoke(Coordinate(p.latitude,p.longitude))
                true
            }
            ready.addOnMapClickListener { p ->
                if(selectingOrigin){
                    onPoint?.invoke(Coordinate(p.latitude,p.longitude))
                    return@addOnMapClickListener true
                }
                val state = current
                if (state?.navigating == true) return@addOnMapClickListener false
                if ((state?.routeOptions?.size ?: 0) > 1) {
                    val projection = ready.projection
                    val touch = projection.toScreenLocation(p)
                    var nearest: JSONObject? = null; var best = 24 * context.resources.displayMetrics.density
                    for (choice in state!!.routeOptions) {
                        val points = choice.getJSONArray("points")
                        var previous: android.graphics.PointF? = null
                        val indices=(0 until points.length() step maxOf(1,points.length()/1500)).toMutableList()
                        if(points.length()>0 && indices.lastOrNull()!=points.length()-1)indices.add(points.length()-1)
                        for (i in indices) {
                            val a=points.getJSONArray(i)
                            val pixel=projection.toScreenLocation(LatLng(a.getDouble(1),a.getDouble(0)))
                            val before=previous
                            if(before!=null){
                                val dx=pixel.x-before.x;val dy=pixel.y-before.y;val length=dx*dx+dy*dy
                                val fraction=if(length>0)((touch.x-before.x)*dx+(touch.y-before.y)*dy)/length else 0f
                                val t=fraction.coerceIn(0f,1f)
                                val distance=kotlin.math.hypot(touch.x-before.x-t*dx,touch.y-before.y-t*dy)
                                if(distance<best){nearest=choice;best=distance}
                            }
                            previous=pixel
                        }
                    }
                    nearest?.let { onRoute?.invoke(it); return@addOnMapClickListener true }
                }
                // A tap on an active route preview must not replace its itinerary.
                if (state?.destination != null) return@addOnMapClickListener false
                onPoint?.invoke(Coordinate(p.latitude,p.longitude))
                true
            }
            ready.setOnMarkerClickListener { marker: Marker ->
                places[marker.id]?.let {
                    if(current?.navigating!=true && (selectingOrigin || it !== destination)) onPlace?.invoke(it)
                }
                true
            }
            ready.addOnCameraIdleListener {
                updatePositionPlacement()
                gpsAccuracyOverlay.invalidate()
                loadStyle(current?.takeIf { it.navigating }?.fix?.point ?: centerPoint)
                // The marker bitmap is screen-oriented. After a camera bearing
                // animation, re-express its angle in the *new* map reference.
                // Otherwise the marker keeps the bearing of the previous frame.
                val state = current
                if (!styleLoading && state != null) {
                    state.fix?.let { fix ->
                        updatePositionIcon(NavigationCameraBehavior.cursorAngle(
                            state.navigating,follow,headingUp,travelHeading(state,fix),ready.cameraPosition.bearing))
                    }
                }
            }
            // Compass/gesture animations can continue after GPS prediction has
            // stopped. Re-express a screen-oriented cursor against the actual
            // camera even when no navigation frame is currently scheduled.
            ready.addOnCameraMoveListener {
                updatePositionPlacement()
                gpsAccuracyOverlay.invalidate()
                val state=current
                if (!styleLoading && state != null && (!follow || !headingUp)) {
                    state.fix?.let { fix ->
                        updatePositionIcon(NavigationCameraBehavior.cursorAngle(
                            state.navigating,follow,headingUp,travelHeading(state,fix),ready.cameraPosition.bearing))
                    }
                }
            }
            // CameraChangeDispatcher coalesces started/idle notifications while
            // our navigation camera is moving. A gesture can therefore lose its
            // REASON_API_GESTURE to the next render frame. Yield synchronously
            // at the recognized gesture boundary instead of waiting for that event.
            ready.addOnMoveListener(object: MapLibreMap.OnMoveListener {
                override fun onMoveBegin(detector: MoveGestureDetector) = beginUserGesture()
                override fun onMove(detector: MoveGestureDetector) {}
                override fun onMoveEnd(detector: MoveGestureDetector) = endUserGesture()
            })
            ready.addOnScaleListener(object: MapLibreMap.OnScaleListener {
                override fun onScaleBegin(detector: StandardScaleGestureDetector) = beginUserGesture()
                override fun onScale(detector: StandardScaleGestureDetector) {}
                override fun onScaleEnd(detector: StandardScaleGestureDetector) = endUserGesture()
            })
            ready.addOnRotateListener(object: MapLibreMap.OnRotateListener {
                override fun onRotateBegin(detector: RotateGestureDetector) = beginUserGesture()
                override fun onRotate(detector: RotateGestureDetector) {}
                override fun onRotateEnd(detector: RotateGestureDetector) = endUserGesture()
            })
            ready.addOnShoveListener(object: MapLibreMap.OnShoveListener {
                override fun onShoveBegin(detector: ShoveGestureDetector) = beginUserGesture()
                override fun onShove(detector: ShoveGestureDetector) {}
                override fun onShoveEnd(detector: ShoveGestureDetector) = endUserGesture()
            })
            // Do not consume queued camera-start reasons: a stale gesture event
            // arriving after Recenter must not switch FOLLOWING back to FREE.
            if (!restoreCamera) ready.cameraPosition = CameraPosition.Builder().target(LatLng(38.7223, -9.1393)).zoom(13.0).build()
            loadStyle(Coordinate(38.7223, -9.1393))
        }
        view.addOnDidFailLoadingMapListener {
            if (!onlineFailed && styleKey.startsWith("online:")) {
                onlineFailed = true
                styleKey = ""
                loadStyle(current?.fix?.point ?: centerPoint)
            }
        }
    }
    /** Return true if a new style is loading; rendering must wait for its callback. */
    private fun loadStyle(at: Coordinate): Boolean {
        val imagery=MapVisualStyle.usesImagery(visualStyle,sourceMode)
        val file=if(sourceMode==MapSourcePolicy.ONLINE || imagery)null else regions.map(at)
        val selection=if(imagery)MapSourcePolicy.ONLINE
            else MapSourcePolicy.resolve(sourceMode,file!=null)
        val navigating=current?.navigating==true
        val mapDark=MapVisualStyle.mapDark(visualStyle,dark)
        val outdoor=visualStyle==MapVisualStyle.OUTDOOR
        val key="$selection:$sourceMode:$visualStyle:${file?.absolutePath ?: ""}:$dark:$navigating:$onlineFailed"
        if (key == styleKey) return styleLoading
        styleKey = key
        val generation=++styleGeneration
        styleLoading = true
        cameraState.viewportChanged()
        map?.cancelTransitions()
        stopNavigationFrames()
        // Styling does not reset route progress, the stationary anchor or the
        // visible/predicted point. Only annotations are rebuilt below.
        // Annotation objects survive style switches in the legacy MapLibre API.
        // Remove them from the map, not just from our Kotlin references.
        clearRouteLayers()
        map?.clear()
        clearRouteLayers(); markers.clear(); places.clear()
        clearPosition()
        lastMarkerAngle = Double.NaN
        activeRouteLayer = null; geometry = emptyList()
        route = null; destination = null; displayedOrigin=null; markerTab=null; options = null; nearby = null
        val builder = when {
            selection == MapSourcePolicy.OFFLINE -> Style.Builder().fromJson(
                AtlasCartography.offlineStyle("pmtiles://file://" + file!!.absolutePath, mapDark, navigating, outdoor))
            selection == MapSourcePolicy.UNAVAILABLE -> Style.Builder().fromJson(
                """{"version":8,"sources":{},"layers":[{"id":"atlas-no-offline-map","type":"background","paint":{"background-color":"${if (mapDark) "#1D2B38" else "#F0F2EF"}"}}]}""")
            imagery && !onlineFailed -> Style.Builder().fromJson(
                AtlasCartography.satelliteStyle(visualStyle==MapVisualStyle.HYBRID))
            !onlineFailed -> Style.Builder().fromUri(AtlasCartography.onlineUri(mapDark, navigating))
            else -> Style.Builder().fromJson("""{"version":8,
                "sources":{"osm":{"type":"raster",
                "tiles":["https://tile.openstreetmap.org/{z}/{x}/{y}.png"],
                "tileSize":256,"attribution":"© OpenStreetMap contributors"}},
                "layers":[{"id":"osm","type":"raster","source":"osm",
                "paint":{"raster-saturation":-0.35,"raster-contrast":0.05}}]}""")
        }
        map?.setStyle(builder) { style ->
            if (generation!=styleGeneration || key!=styleKey) return@setStyle
            if (selection == MapSourcePolicy.ONLINE && !onlineFailed && !imagery) {
                AtlasCartography.enhanceOnline(style, mapDark, navigating, outdoor)
            }
            // A render may have happened while style loading; purge any
            // transient annotations before restoring exactly one live cursor.
            map?.clear()
            clearRouteLayers(); markers.clear(); places.clear()
            activeRouteLayer = null; geometry = emptyList()
            lastSegment = -1; clearPosition()
            lastMarkerAngle = Double.NaN
            route = null; destination = null; displayedOrigin=null; markerTab=null; options = null; nearby = null
            styleLoading = false
            loadedSource = selection
            current?.let { render(it) }
            applyCameraMode()
            onMapSourceChanged?.invoke()
        }
        return true
    }

    fun center(point: Coordinate, zoom: Double = 15.0) {
        requestCamera(NavigationCameraState.Mode.FREE)
        map?.moveCamera(CameraUpdateFactory.newLatLngZoom(LatLng(point.lat,point.lon),zoom))
    }
    fun recenter() = requestCamera(NavigationCameraState.Mode.FOLLOWING)

    /** The phone azimuth is used when exploring or when GPS cannot infer travel. */
    fun setDeviceHeading(heading: Double) {
        if (!heading.isFinite()) return
        val clean = AtlasHeading.normalize(heading)
        val previous = deviceHeading
        deviceHeading = if (previous == null) clean else
            AtlasHeading.normalize(previous +
                AtlasHeading.signedDelta(previous, clean) * 0.18)
        val state = current ?: return
        // Never let the phone compass override a confirmed GPS course
        // during driving, even if the user is only exploring the map.
        // The same conflict used to make the camera and arrow disagree
        // several times per second between 1 Hz GPS fixes.
        if (state.navigating) return
        val fix = state.fix ?: return
        val freshGps = SystemClock.elapsedRealtimeNanos() / 1e9 - fix.time in 0.0..5.0
        if (freshGps && headingStabilizer.ownsMovingHeading(fix)) return
        if (!headingUp || !follow) return
        val ready = map ?: return
        val target = deviceHeading ?: return
        val now = SystemClock.elapsedRealtime()
        if (now - lastCompassMoveMs < 550L ||
            AtlasHeading.angleDifference(ready.cameraPosition.bearing, target) < 9.0) return
        lastCompassMoveMs = now
        ready.animateCamera(CameraUpdateFactory.bearingTo(target), 450)
        updatePositionIcon(0.0)
    }

    private fun travelHeading(s: AtlasState, fix: Fix): Double {
        val guidance = s.guidance
        val distance = guidance?.optDouble("offRoute",Double.POSITIVE_INFINITY)
            ?: Double.POSITIVE_INFINITY
        val guidanceFixTime = guidance?.optDouble("gpsFixTime", Double.NaN) ?: Double.NaN
        val now = SystemClock.elapsedRealtimeNanos() / 1e9
        val onRoute = s.navigating && guidance != null &&
            NavigationResumePolicy.currentHeadingGuidance(now, fix.time, guidanceFixTime) &&
            distance.isFinite() && distance < maxOf(30.0, fix.accuracy * 1.5) &&
            guidance.optString("state") !in listOf("checking","reroute","changed") &&
            !offRoutePresentation.active
        val routeBearing = if (onRoute) guidance
            ?.optDouble("bearing")?.takeIf { it.isFinite() && it >= 0.0 } else null
        return headingStabilizer.resolve(fix,deviceHeading,s.navigating,routeBearing,onRoute)
    }

    fun compass() {
        headingUp = !headingUp
        val s=current
        compassChangedAt=if (s?.navigating==true &&
            cameraState.mode==NavigationCameraState.Mode.FOLLOWING)
            SystemClock.elapsedRealtimeNanos()/1e9 else Double.NEGATIVE_INFINITY
        when(cameraState.mode) {
            NavigationCameraState.Mode.FOLLOWING -> {
                if (s?.navigating == true && !cameraState.pending) {
                    // Do not start a second camera transaction when changing
                    // heading-up/north-up during driving. The 30 FPS navigation
                    // clock owns rotation AND cursor presentation. An immediate
                    // moveCamera here fought that clock and made the arrow shake.
                    scheduleNavigationFrame()
                } else {
                    requestCamera(NavigationCameraState.Mode.FOLLOWING)
                }
            }
            NavigationCameraState.Mode.OVERVIEW -> requestCamera(NavigationCameraState.Mode.OVERVIEW)
            NavigationCameraState.Mode.FREE -> {
                val ready=map ?: return
                val bearing=if(headingUp && s?.fix!=null)travelHeading(s,s.fix) else 0.0
                ready.cancelTransitions()
                ready.moveCamera(CameraUpdateFactory.newCameraPosition(CameraPosition.Builder(ready.cameraPosition)
                    .bearing(bearing).build()))
                s?.fix?.let { updatePositionIcon(NavigationCameraBehavior.cursorAngle(s.navigating,false,
                    headingUp,travelHeading(s,it),bearing)) }
            }
        }
    }
    fun endNavigation() {
        map?.cancelTransitions()
        stopNavigationFrames()
        renderInterpolator.reset()
        interpolatedRoute=null
        stationaryPosition.reset()
        freePosition.reset()
        presentedPosition.reset()
        cameraState.request(NavigationCameraState.Mode.FOLLOWING)
        current=current?.copy(navigating=false)
        applyCameraMode()
    }
    fun overview() = requestCamera(NavigationCameraState.Mode.OVERVIEW)
    fun render(s: AtlasState, pick: JSONObject? = pickedPlace) {
        pickedPlace = pick.takeUnless { s.navigating }
        current = s
        if(diagnosticsEnabled)gpsAccuracyOverlay.invalidate()
        if (!s.navigating) {
            resumeSyncPending = false
            resumeAnchorFixTime = Double.NaN
            initialGpsAlignmentPending = false
            offRoutePresentation.reset()
            navigationStartAt = Double.NaN
            navigationStartFixTime = Double.NaN
        }
        // Entering guidance from a preview is a NEW visual epoch. Reusing the
        // preview cursor/route smoothing anchor makes the car replay the
        // movement accumulated while the user was looking at the preview.
        val navigationStarting = s.navigating && !wasNavigating
        if (navigationStarting) {
            navigationStartAt = SystemClock.elapsedRealtimeNanos() / 1e9
            navigationStartFixTime = s.fix?.time ?: Double.NaN
            initialGpsAlignmentPending = true
            offRoutePresentation.reset()
            headingStabilizer.reset()
            stationaryPosition.reset()
            freePosition.reset()
            presentedPosition.reset()
            renderInterpolator.reset()
            interpolatedRoute=null
            routeRendering=false
            initialRoadMatchAccepted=false
            lastCameraCue=null
            lastCameraFraming=null
            roundaboutVisualUntil=Double.NEGATIVE_INFINITY
            tunnelRecoveryPending=false
            lastRecoveryObservedFix=Double.NEGATIVE_INFINITY
            lastTrustedGuidanceAt=Double.NEGATIVE_INFINITY
            lastRenderedMarker=null
            lastRenderedFrameAt=0.0
            cameraState.viewportChanged()
        }
        if (!s.navigating) {
            stopNavigationFrames()
            renderInterpolator.reset()
            interpolatedRoute=null
            routeRendering=false
            initialRoadMatchAccepted=false
            lastCameraCue=null
            lastCameraFraming=null
            lastTrustedGuidanceAt=Double.NEGATIVE_INFINITY
            freePosition.reset()
            presentedPosition.reset()
            if(wasNavigating) { stationaryPosition.reset();lastRenderedMarker=null }
        }
        wasNavigating=s.navigating
        val ready = map ?: return
        if (ready.style == null) return
        val anchor = if(s.navigating && s.fix!=null)s.fix.point else centerPoint
        // Do not draw route annotations into the old style while the new
        // exploration/navigation style is being installed asynchronously.
        if (loadStyle(anchor)) return
        if (navigationStarting && geometry.size >= 2 && s.route != null) {
            // A preview route can already be drawn, so route===route will
            // not trigger the normal route-change setup below.
            renderInterpolator.setRoute(
                geometry.map { Coordinate(it.latitude,it.longitude) },
                s.route.optDouble("distanceMeters",0.0))
            interpolatedRoute=s.route
        }
        if (s.route !== route || s.routeOptions !== options) {
            val previousVisible = lastRenderedMarker
            val previousCameraRoute=cameraRoute
            val newCameraRoute=s.route!==cameraRoute
            cameraRoute=s.route
            clearRouteLayers(); lastSegment = -1
            val retained = s.routeOptions + listOfNotNull(s.route)
            visualRoutes.keys.removeAll { key -> retained.none { it === key } }
            route = s.route; options = s.routeOptions
            for (choice in s.routeOptions.filter { it !== s.route }) {
                val visual = preparedRoute(choice, s.walking)
                if (visual.points.size >= 2) routeLayers.add(RouteLineRenderer(ready.style!!,
                    "atlas-route-alt-${routeLayers.size}", visual, true, dark))
            }
            geometry = s.route?.let { points(it.getJSONArray("points")) } ?: emptyList()
            if (s.navigating && geometry.size >= 2 && s.route !== interpolatedRoute) {
                interpolatedRoute=s.route
                renderInterpolator.setRoute(geometry.map { Coordinate(it.latitude,it.longitude) },
                    s.route!!.optDouble("distanceMeters",0.0),previousVisible)
                // Do not flash/reset a visible cursor during a reroute.
                lastRenderedMarker=previousVisible
            }
            if (geometry.size >= 2) {
                // One immutable visual source; original geometry still drives JNI/camera/cursor.
                val visual = preparedRoute(s.route!!, s.walking)
                activeRouteLayer = RouteLineRenderer(ready.style!!, "atlas-route-active", visual, false, dark)
                    .also { routeLayers.add(it) }
                if (!s.navigating && newCameraRoute && (!restoreCamera || previousCameraRoute!=null)) overview()
                else if(cameraState.mode==NavigationCameraState.Mode.OVERVIEW)cameraState.viewportChanged()
            }
        }
        val finish=geometry.lastOrNull()?.takeIf { geometry.size >= 2 && s.destination != null }
        if (pickedPlace !== shownPick || finish != shownFinish ||
            s.destination !== destination || s.exploreResults !== nearby ||
            s.origin != displayedOrigin || s.tab != markerTab) {
            markers.forEach { ready.removeMarker(it) }; markers.clear(); places.clear()
            destination = s.destination; nearby = s.exploreResults; displayedOrigin=s.origin; markerTab=s.tab
            val list = if (s.tab == "Explore") s.exploreResults.take(40) else emptyList()
            shownPick=pickedPlace
            shownFinish=finish
            for (place in list) if(place !== pickedPlace && place !== s.destination) addPlace(place, false)
            s.destination?.let { addPlace(it, true,finish) }
            pickedPlace?.takeUnless { it === s.destination }?.let { addPlace(it,true) }
            s.origin?.let { point ->
                markers.add(ready.addMarker(MarkerOptions().position(LatLng(point.lat,point.lon))
                    .title(s.startingPointLabel()).icon(pinIcon(true,true))))
            }
        }
        if (s.navigating && s.guidance != null && geometry.size > 1) {
            val segment = s.guidance.optInt("segment").coerceIn(0, geometry.size - 2)
            // Update at every accepted progress fix, not only on segment
            // changes: otherwise travelled/remaining lines appear frozen.
            val snapped = s.guidance.coordinate().let { LatLng(it.lat, it.lon) }
            activeRouteLayer?.progress(segment, snapped)
            lastSegment = segment
        }
        s.fix?.let { fix ->
            val nowSeconds = SystemClock.elapsedRealtimeNanos() / 1e9
            val catchingUp = resumeSyncPending &&
                NavigationResumePolicy.consecutiveResumeFix(
                    nowSeconds,fix,s.previousFix)
            if (resumeSyncPending && !catchingUp) {
                // The Activity may return before the LocationService has a
                // trustworthy fresh fix. Freeze the last visual position;
                // never replay stale/interpolated movement while waiting.
                return
            }
            if (catchingUp) {
                resumeAnchorFixTime = fix.time
                // Normal visual smoothing is correct for 1 Hz fixes, but not
                // for minutes of movement accumulated while drawing was paused.
                // Recreate ONLY the visual interpolation clock/anchors. Neither
                // C++ guidance nor the user's chosen camera mode is modified.
                stationaryPosition.reset()
                freePosition.reset()
                presentedPosition.reset()
                lastRenderedMarker = null
                lastRenderedFrameAt = nowSeconds
                lastTrustedGuidanceAt = Double.NEGATIVE_INFINITY
                renderInterpolator.reset()
                if (geometry.size >= 2 && s.route != null) {
                    renderInterpolator.setRoute(
                        geometry.map { Coordinate(it.latitude, it.longitude) },
                        s.route.optDouble("distanceMeters", 0.0))
                    interpolatedRoute = s.route
                } else {
                    interpolatedRoute = null
                }
                routeRendering = false
                lastFixTime = -1.0
            }
            // The Activity can observe the newest GPS fix before the JNI
            // projection for that fix arrives. Do not snap to old guidance.
            // StateFlow publishes a new fix BEFORE its JNI map-matching result.
            // Old guidance is not the projection of the current GPS position.
            // Reduced (gap-predicted) guidance is likewise not a confirmed
            // position to which we may snap on foreground resume.
            // The first REAL fix after returning to foreground starts a new
            // visual epoch. Do not join the old and new points with a straight
            // interpolated shortcut. JNI guidance may follow asynchronously.
            val newFixAfterResume = NavigationResumePolicy.newFixAfterResume(
                resumeAnchorFixTime, fix.time)
            // A recent, paired GPS fix was already snapped into the correct
            // visual epoch. Do not reset again on the next ordinary 1 Hz fix.
            // A significantly stale background anchor is the exception: when
            // the first NEW real fix finally arrives it must catch up at once.
            val mustRebaseAfterStaleAnchor = newFixAfterResume &&
                nowSeconds - resumeAnchorFixTime > 3.0
            if (newFixAfterResume) resumeAnchorFixTime = Double.NaN
            if (mustRebaseAfterStaleAnchor) {
                stationaryPosition.reset()
                freePosition.reset()
                presentedPosition.reset()
                renderInterpolator.reset()
                if (geometry.size >= 2 && s.route != null) {
                    renderInterpolator.setRoute(
                        geometry.map { Coordinate(it.latitude, it.longitude) },
                        s.route.optDouble("distanceMeters", 0.0))
                    interpolatedRoute = s.route
                } else {
                    interpolatedRoute = null
                }
                lastRenderedMarker = null
                lastRenderedFrameAt = nowSeconds
                lastTrustedGuidanceAt = Double.NEGATIVE_INFINITY
                routeRendering = false
                if (follow) cameraState.viewportChanged()
            }
            if(fix.time>lastRecoveryObservedFix) {
                if(TunnelRecoveryPolicy.isBlackoutReturn(s.previousFix,fix))
                    tunnelRecoveryPending=true
                lastRecoveryObservedFix=fix.time
            }
            val guidanceCurrent = NavigationResumePolicy.currentGuidance(
                fix.time, s.guidance?.optDouble("gpsFixTime", Double.NaN) ?: Double.NaN)
            val isPredictedGuidance = s.guidance?.optDouble(
                "predictedAt", Double.NaN)?.isFinite() == true
            val suppressedPrediction = NavigationResumePolicy.suppressOldFixPrediction(
                resumeAnchorFixTime, fix.time, isPredictedGuidance)
            val guidanceUsable = guidanceCurrent &&
                !suppressedPrediction && (!catchingUp || !isPredictedGuidance)
            // Real GPS motion is observable while JNI is still checking the
            // match. Confirm that evidence once per fix, independently of
            // whether a route projection can already be rendered.
            renderInterpolator.observeGpsMotion(fix.point,StationaryMapPosition.visualSpeed(fix),
                fix.accuracy,fix.time,s.walking,fix.bearingAccuracy)
            val wasOffRoute = offRoutePresentation.active
            val enteredOffRoute = offRoutePresentation.observe(
                s.navigating,fix,guidanceUsable && !isPredictedGuidance,
                s.guidance?.optBoolean("offRouteConfirmed",false)==true,
                s.guidance?.optDouble("offRoute",Double.POSITIVE_INFINITY)
                    ?: Double.POSITIVE_INFINITY,
                s.guidance?.optString("state") ?: "")
            val rejoinedRoute = wasOffRoute && !offRoutePresentation.active
            if (enteredOffRoute || rejoinedRoute) {
                // Switch the map-matching reference, not the physical cursor.
                // During 1 Hz driving a confirmed off-road fix can be ~8 m
                // ahead of the last rendered frame. Hard resetting both
                // presentation anchors here caused an 8m/100ms teleport in
                // the real Portugal reroute replay. Only stationary/new visual
                // epochs may rebase without interpolation.
                val previousVisible=lastRenderedMarker
                val animateHandoff=NavigationOffRoutePresentation.animateHandoff(
                    fix,previousVisible,s.walking)
                stationaryPosition.reset()
                freePosition.reset()
                if (animateHandoff) {
                    // Seed unprojected interpolation from what was actually on
                    // screen, not the newly received GPS fix.
                    freePosition.accept(fix.point,fix.time,fix.accuracy,
                        nowSeconds,previousVisible)
                } else {
                    presentedPosition.reset()
                    lastRenderedMarker=null
                }
                routeRendering=false
                lastTrustedGuidanceAt=Double.NEGATIVE_INFINITY
                renderInterpolator.reset()
                if (geometry.size>=2 && s.route!=null) {
                    renderInterpolator.setRoute(
                        geometry.map { Coordinate(it.latitude,it.longitude) },
                        s.route.optDouble("distanceMeters",0.0),
                        if (animateHandoff) previousVisible else null)
                    interpolatedRoute=s.route
                }
                if(follow)cameraState.viewportChanged()
            }
            // GPS and JNI guidance are distinct coordinates. A recent fix
            // can start the route even with poor indoor accuracy; it must not
            // automatically teleport the displayed position to the road.
            val eligibleMatch = guidanceUsable && s.navigating && !s.busy &&
                !offRoutePresentation.active &&
                geometry.size >= 2 && s.guidance != null &&
                s.guidance.optString("state") !in listOf("checking","reroute","changed","arrived") &&
                s.guidance.optDouble("offRoute",Double.POSITIVE_INFINITY) < 60.0
            val matchVisible = eligibleMatch &&
                (!catchingUp || NavigationResumePolicy.useRouteOnResume(
                    fix,s.guidance!!.optString("state"))) &&
                (initialRoadMatchAccepted || NavigationInitialMatchPolicy.canAdopt(
                    fix, s.guidance!!.optDouble("offRoute",Double.POSITIVE_INFINITY), s.walking))
            if (matchVisible) initialRoadMatchAccepted = true
            val candidate = if (matchVisible) s.guidance!!.coordinate()
                else if (offRoutePresentation.active && fix.accuracy>35.0)
                    lastRenderedMarker ?: fix.point
                else fix.point
            // Until the first trustworthy visual match, keep the original GPS
            // location separate from the routable route origin.
            val display = stationaryPosition.select(candidate, fix, s.navigating, s.walking)
            val trusted = matchVisible
            // A new route projection is not measured travel. Mid-drive GNSS
            // recovery must never reset the final visual position limiter.
            // Explicit start/foreground epochs above own any legitimate rebase.
            if (trusted) lastTrustedGuidanceAt = s.guidance!!
                .optDouble("predictedAt",s.guidance.optDouble("gpsFixTime",fix.time))
            val hold = !offRoutePresentation.active &&
                NavigationCameraBehavior.useHeldRouteFix(s.navigating,
                trusted,nowSeconds-lastTrustedGuidanceAt)
            val smooth = trusted || hold
            val wasRouteRendering = routeRendering
            routeRendering = smooth
            if (s.navigating && !smooth) {
                freePosition.accept(display,fix.time,fix.accuracy,nowSeconds,
                    if (wasRouteRendering) lastRenderedMarker else null)
            }
            if (trusted) {
                val guidance=s.guidance!!
                val along=guidance.optDouble("along",Double.NaN)
                val predictedAt=guidance.optDouble("predictedAt",Double.NaN)
                if(!wasRouteRendering && !isPredictedGuidance &&
                    StationaryMapPosition.visualSpeed(fix)>=(if(s.walking).45 else 1.2))
                    lastRenderedMarker?.let { renderInterpolator.continueFromVisible(it,along,nowSeconds) }
                if (predictedAt.isFinite()) {
                    renderInterpolator.acceptGapPrediction(along,predictedAt,fix.accuracy,s.walking)
                } else {
                    renderInterpolator.acceptGps(along,display,StationaryMapPosition.visualSpeed(fix),fix.accuracy,fix.time,s.walking,fix.bearingAccuracy,
                        distanceMeters(fix.point,display))
                    if (catchingUp && along.isFinite()) {
                        // The Activity was suspended while navigation advanced.
                        // Anchor the route renderer to the latest JNI-confirmed
                        // along-distance, not its old interpolated progress.
                        renderInterpolator.synchronizeConfirmedGps(
                            along,guidance.coordinate(),fix.time)
                    }
                }
            }
            // During checking/rerouting retain the last filtered position
            // briefly instead of dropping into raw GPS every second.
            // After the hold expires, raw fixes can show a real deviation.
            // Do not hard-snap the on-screen cursor for ordinary JNI updates.
            // The complete driving replay recorded 121m/108m/102m jumps when
            // valid GPS projections arrived after a "reduced" guidance frame.
            // Resetting the final limiter here also rotated the camera by 120
            // degrees in a single frame. This was NOT a foreground resync.
            //
            // Foreground resume and preview->Start already have their own
            // explicit, one-shot resynchronization epochs above. While active,
            // preserve the route-constrained interpolator and final per-frame
            // distance budget, even if a GPS projection changes segments.
            var desiredDisplayed = if(smooth) renderInterpolator.sample(nowSeconds)?.position
                ?: lastRenderedMarker ?: display else if(s.navigating)
                    freePosition.sample(nowSeconds)?.first ?: display else display
            // A start-of-route mock/real position can legitimately receive a
            // newer, highly accurate fix near the routed start, even while
            // stationary. Distinguish this one-time initialization from
            // a mid-drive recovery after weak GNSS; only the former may rebase
            // the visual coordinate reference without interpolating travel.
            val initialAlignment = trusted && initialGpsAlignmentPending &&
                NavigationInitialMatchPolicy.canRebaseOnStart(
                    nowSeconds,navigationStartAt,navigationStartFixTime,
                    fix,s.guidance!!.optDouble("offRoute",Double.POSITIVE_INFINITY),
                    distanceMeters(fix.point,s.guidance.coordinate()))
            if (initialAlignment) {
                val guidance = s.guidance!!
                val coordinate = guidance.coordinate()
                val along = guidance.optDouble("along",Double.NaN)
                if (along.isFinite()) {
                    renderInterpolator.synchronizeConfirmedGps(
                        along,coordinate,fix.time)
                }
                stationaryPosition.rebase(coordinate,fix,s.walking)
                freePosition.reset()
                presentedPosition.reset()
                desiredDisplayed = coordinate
                initialGpsAlignmentPending = false
            }
            if (trusted && tunnelRecoveryPending &&
                TunnelRecoveryPolicy.confirmedConsecutiveFixes(
                    s.previousFix,fix,s.guidance)) {
                // acceptGps above has already installed the confirmed target.
                // Recovery while active is not a new visual epoch: retain
                // route-constrained interpolation and the final frame budget.
                // Resetting them here teleported the cursor when JNI arrived
                // after two fresh fixes (69.6 m in the full Portugal replay).
                // Explicit foreground/start synchronization remains separate.
                tunnelRecoveryPending=false
            }
            if(trusted && !wasRouteRendering && !initialAlignment &&
                StationaryMapPosition.visualSpeed(fix)<(if(s.walking).45 else 1.2)) {
                // Initial road matching may snap an unprojected fix to a nearby
                // footpath. Both stationary filters must then use the same
                // coordinate reference; raw-origin anchors caused later creep.
                stationaryPosition.rebase(desiredDisplayed,fix,s.walking)
                renderInterpolator.holdStationary(desiredDisplayed)
                // Keep presentedPosition's previous on-screen anchor.
                // A matched road coordinate alone must not reset it.
            }
            val positionTarget = NavigationCursorPresentation.choose(
                lastRenderedMarker,desiredDisplayed,fix,
                catchingUp || mustRebaseAfterStaleAnchor || initialAlignment ||
                    navigationStarting || enteredOffRoute || rejoinedRoute)
            val displayed=if(s.navigating)presentedPosition.commit(positionTarget,nowSeconds,
                StationaryMapPosition.visualSpeed(fix),if(smooth)renderInterpolator.correctionSpeed else 0.0) else desiredDisplayed
            val heading = travelHeading(s, fix)
            val position = LatLng(displayed.lat, displayed.lon)
            val markerAngle = NavigationCameraBehavior.cursorAngle(
                s.navigating,follow,headingUp,heading,ready.cameraPosition.bearing)
            setPosition(displayed)
            updatePositionIcon(markerAngle)
            lastRenderedMarker=displayed
            if (catchingUp) {
                resumeSyncPending = false
                // A following camera must jump to the same current position as
                // the cursor. FREE and OVERVIEW keep their deliberate framing.
                if (follow) cameraState.viewportChanged()
            }
            if (s.navigating) {
                // The camera keeps rotating and moving independently of 1Hz fixes.
                scheduleNavigationFrame()
            }
            val displayTime = s.guidance?.optDouble("predictedAt", fix.time) ?: fix.time
            if (displayTime != lastFixTime && follow && !s.navigating) {
                lastFixTime = displayTime
                val now = SystemClock.elapsedRealtime()
                val camera = ready.cameraPosition
                val cameraTarget = camera.target ?: position
                val latitudeMeters = (position.latitude - cameraTarget.latitude) * 111_320.0
                val longitudeMeters = (position.longitude - cameraTarget.longitude) *
                    111_320.0 * kotlin.math.cos(Math.toRadians(position.latitude))
                val shiftMeters = kotlin.math.hypot(latitudeMeters, longitudeMeters)
                val targetBearing = if (headingUp) heading else 0.0
                val bearingChange = AtlasHeading.angleDifference(camera.bearing, targetBearing)
                val zoom = if (!s.navigating) 15.0 else if (s.walking) 18.0 else
                    (18.0 - ((fix.speed * 3.6 - 40) / 85).coerceIn(0.0, .8))
                val needsCamera = shiftMeters > (if (s.navigating) 5.0 else 10.0) ||
                    bearingChange > 6.0 || abs(camera.zoom - zoom) > 0.15 ||
                    abs(camera.tilt - if (s.navigating && !s.walking) 42.0 else 0.0) > 2.0
                // GPS is typically sampled every second. Avoid cancelling an ongoing
                // camera animation for jitter or duplicate fixes.
                if (needsCamera && now - lastCameraMoveMs >= 850L) {
                    lastCameraMoveMs = now
                    ready.animateCamera(CameraUpdateFactory.newCameraPosition(
                        CameraPosition.Builder().target(position).zoom(zoom)
                            .bearing(targetBearing)
                            .tilt(0.0).padding(0.0,0.0,0.0,0.0).build()
                    ), 700)
                }
            }
        }
        applyCameraMode()
    }
    internal fun debugCursorBitmap(): Bitmap? = if(positionCoordinate!=null)cursorBitmap else null
    internal fun debugCursorScreenCenter(): android.graphics.PointF? {
        if(positionCursor.visibility!=View.VISIBLE)return null
        val location=IntArray(2)
        view.getLocationOnScreen(location)
        return android.graphics.PointF(location[0]+positionCursor.translationX+positionCursor.width*.5f,
            location[1]+positionCursor.translationY+positionCursor.height*.5f)
    }
    internal fun debugSnapshot(): JSONObject {
        val camera = map?.cameraPosition
        val s = current
        val f = s?.fix
        val g = s?.guidance
        return JSONObject().apply {
            put("time",SystemClock.elapsedRealtimeNanos()/1e9)
            put("frames",debugFrameCount)
            put("fixTime",f?.time); put("accuracy",f?.accuracy)
            put("gpsLat",f?.point?.lat);put("gpsLon",f?.point?.lon)
            put("fixAgeSeconds",f?.let { SystemClock.elapsedRealtimeNanos()/1e9-it.time })
            put("guidanceFixTime",g?.optDouble("gpsFixTime")?.takeIf { it.isFinite() })
            put("matchedLat",g?.optDouble("lat")?.takeIf { it.isFinite() })
            put("matchedLon",g?.optDouble("lon")?.takeIf { it.isFinite() })
            put("confirmedAlong",g?.optDouble("predictionBaseAlong",g.optDouble("along"))?.takeIf { it.isFinite() })
            put("resumeSyncPending",resumeSyncPending)
            put("resumeAnchorFixTime",resumeAnchorFixTime.takeIf { it.isFinite() })
            put("bearingAccuracy",f?.bearingAccuracy); put("speed",f?.speed)
            put("rawSpeed",f?.providerSpeed); put("busy",s?.busy)
            put("rawBearing",f?.providerBearing); put("filteredBearing",f?.bearing)
            put("cameraHeadingSource",cameraHeadingSource)
            put("cameraRouteTangent",cameraRouteTangent)
            put("cameraHeadingTarget",cameraHeadingTarget.takeIf { it.isFinite() })
            put("travelBearing",if(s!=null && f!=null)travelHeading(s,f) else null)
            put("guidance",g?.optString("state")); put("along",g?.optDouble("along"))
            put("offRoute",g?.optDouble("offRoute")); put("segment",g?.optInt("segment"))
            put("predictedAt",g?.optDouble("predictedAt")?.takeIf { it.isFinite() })
            put("routeRendering",routeRendering); put("follow",follow); put("headingUp",headingUp)
            put("visualCorrectionSpeed",renderInterpolator.correctionSpeed)
            put("routeVisualAlong",renderInterpolator.visualAlong)
            put("gpsMotionConfirmed",f?.motionConfirmed)
            put("followBottomOcclusion",settledFollowBottomOcclusion)
            put("cameraMode",cameraState.mode.name);put("cameraPending",cameraState.pending)
            put("cameraRevision",cameraState.revision);put("mapTilt",camera?.tilt)
            put("cameraPadding",camera?.padding?.let { JSONArray(it.toList()) })
            put("viewportWidth",view.width);put("viewportHeight",view.height)
            if(cameraState.mode==NavigationCameraState.Mode.OVERVIEW) {
                val pixels=overviewPoints().mapNotNull { map?.projection?.toScreenLocation(it) }
                put("remainingPointCount",pixels.size)
                put("remainingOutsideViewport",pixels.count { it.x<0 || it.y<0 || it.x>view.width || it.y>view.height })
                val padding=camera?.padding ?: doubleArrayOf(0.0,0.0,0.0,0.0)
                put("remainingOutsideFraming",pixels.count {
                    it.x<padding[0]-2 || it.y<padding[1]-2 ||
                        it.x>view.width-padding[2]+2 || it.y>view.height-padding[3]+2
                })
            }
            put("styleLoading",styleLoading); put("mapBearing",camera?.bearing)
            put("mapSource",activeMapSource);put("mapVisualStyle",activeVisualStyle)
            put("mapZoom",camera?.zoom)
            put("zoomGesturesEnabled",map?.uiSettings?.isZoomGesturesEnabled)
            put("minZoom",map?.minZoomLevel)
            put("maxZoom",map?.maxZoomLevel)
            put("cameraLat",camera?.target?.latitude); put("cameraLon",camera?.target?.longitude)
            put("renderLat",lastRenderedMarker?.lat); put("renderLon",lastRenderedMarker?.lon)
            put("visualGpsGapMeters",if(lastRenderedMarker!=null && f!=null)
                distanceMeters(lastRenderedMarker!!,f.point) else null)
            put("visualMatchedGapMeters",if(lastRenderedMarker!=null && f!=null && g!=null &&
                NavigationResumePolicy.currentGuidance(f.time,
                    g.optDouble("gpsFixTime", Double.NaN)))
                distanceMeters(lastRenderedMarker!!,g.coordinate()) else null)
            put("cursorBearing",lastMarkerAngle.takeIf { it.isFinite() })
            put("cursorVisible",positionCursor.visibility==View.VISIBLE)
            put("cursorScreenX",debugCursorScreenCenter()?.x)
            put("cursorScreenY",debugCursorScreenCenter()?.y)
        }
    }
    private fun clearRouteLayers() {
        routeLayers.forEach { it.remove() }
        routeLayers.clear()
        activeRouteLayer = null
    }

    private fun preparedRoute(value: JSONObject, walking: Boolean): RouteVisualSmoothing.Prepared {
        visualRoutes[value]?.takeIf { it.first == walking }?.let { return it.second }
        val raw = points(value.getJSONArray("points"))
        val maneuvers = value.optJSONArray("maneuvers") ?: JSONArray()
        val protected = (0 until maneuvers.length()).mapNotNull {
            maneuvers.optJSONObject(it)?.optInt("point", -1)?.takeIf { index -> index in raw.indices }
        }.toMutableSet()
        value.optJSONArray("visualProtectedPoints")?.let { anchors ->
            for (i in 0 until anchors.length()) anchors.optInt(i, -1)
                .takeIf { it in raw.indices }?.let { protected.add(it) }
        }
        return RouteVisualSmoothing.prepare(raw, protected, walking).also {
            visualRoutes[value] = walking to it
        }
    }

    private fun points(array: JSONArray): List<LatLng> = (0 until array.length()).map { array.getJSONArray(it).let { p -> LatLng(p.getDouble(1), p.getDouble(0)) } }
    private fun addPlace(place: JSONObject, selected: Boolean, finish: LatLng? = null) {
        val p = place.coordinate()
        val icon=when {
            finish!=null -> finishIcon
            selected -> pickedIcon
            else -> pinIcon(false)
        }
        val marker = map!!.addMarker(MarkerOptions().position(finish ?: LatLng(p.lat,p.lon))
            .title(place.optString("name")).icon(icon))
        markers.add(marker); places[marker.id] = place
    }
    private val pickedIcon by lazy { endpointIcon(false) }
    private val finishIcon by lazy { endpointIcon(true) }

    // MapLibre centres bitmap annotations. Keep the tip or pole foot at the
    // bitmap centre so the geographic anchor stays fixed at every zoom.
    private fun endpointIcon(finish:Boolean): org.maplibre.android.annotations.Icon {
        val size=(84 * context.resources.displayMetrics.density).toInt()
        val bitmap=Bitmap.createBitmap(size,size,Bitmap.Config.ARGB_8888)
        val canvas=Canvas(bitmap)
        canvas.scale(size/84f,size/84f)
        canvas.translate(42f,42f)
        val brush=Paint(Paint.ANTI_ALIAS_FLAG)
        val ink=Color.rgb(21,35,57)
        brush.color=Color.argb(65,0,0,0)
        canvas.drawOval(-7f,-2f,7f,3f,brush)
        if(finish) {
            brush.color=Color.WHITE
            canvas.drawRoundRect(-3f,-38f,3f,2f,3f,3f,brush)
            canvas.drawRoundRect(-2f,-37f,28f,-17f,2f,2f,brush)
            brush.color=ink
            canvas.drawRoundRect(-1.5f,-37f,1.5f,1f,1.5f,1.5f,brush)
            for(row in 0..2) for(col in 0..3) if((row+col)%2==0) {
                val x=2f+col*6f
                val y=-35f+row*5.5f
                canvas.drawRect(x,y,x+6f,y+5.5f,brush)
            }
        } else {
            val shape=Path().apply {
                moveTo(0f,0f)
                cubicTo(-4f,-6f,-15f,-15f,-15f,-23f)
                cubicTo(-15f,-43f,15f,-43f,15f,-23f)
                cubicTo(15f,-15f,4f,-6f,0f,0f)
                close()
            }
            brush.color=Color.WHITE
            brush.style=Paint.Style.STROKE
            brush.strokeWidth=4f
            brush.strokeJoin=Paint.Join.ROUND
            canvas.drawPath(shape,brush)
            brush.style=Paint.Style.FILL
            brush.color=Color.rgb(226,57,72)
            canvas.drawPath(shape,brush)
            brush.color=Color.WHITE
            canvas.drawCircle(0f,-23f,5.5f,brush)
        }
        return IconFactory.getInstance(context).fromBitmap(bitmap)
    }
    private fun pinIcon(selected: Boolean,origin:Boolean=false): org.maplibre.android.annotations.Icon {
        val density = context.resources.displayMetrics.density
        val size = ((if (selected) 38 else 24) * density).toInt()
        val bitmap = Bitmap.createBitmap(size,size,Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap); val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.color = Color.WHITE; canvas.drawCircle(size/2f,size/2f,size*.46f,paint)
        paint.color = if(origin)Color.rgb(24,141,100) else Color.rgb(49,94,251)
        canvas.drawCircle(size/2f,size/2f,size*.34f,paint)
        paint.color = Color.WHITE; canvas.drawCircle(size/2f,size/2f,size*.11f,paint)
        return IconFactory.getInstance(context).fromBitmap(bitmap)
    }
    private fun createPositionBitmap(): Bitmap {
        val size = (44 * context.resources.displayMetrics.density).toInt()
        val bitmap = Bitmap.createBitmap(size,size,Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap); val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        paint.color = Color.argb(36,49,94,251); canvas.drawCircle(size/2f,size/2f,size*.49f,paint)
        paint.color = Color.WHITE; canvas.drawCircle(size/2f,size/2f,size*.34f,paint)
        paint.color = Color.rgb(49,94,251)
        val path=Path().apply { moveTo(size*.5f,size*.22f); lineTo(size*.72f,size*.72f); lineTo(size*.5f,size*.61f); lineTo(size*.28f,size*.72f); close() }
        canvas.drawPath(path,paint)
        return bitmap
    }
    fun onCreate(bundle: Bundle?) {
        restoreCamera = bundle != null
        val restored=bundle?.getString("atlas.cameraMode")?.let { name ->
            NavigationCameraState.Mode.values().find { it.name==name }
        } ?: if(bundle?.getBoolean("atlas.follow",true)!=false) NavigationCameraState.Mode.FOLLOWING
            else NavigationCameraState.Mode.FREE
        cameraState.request(restored)
        headingUp = bundle?.getBoolean("atlas.headingUp",true) ?: true
        view.onCreate(bundle)
    }
    fun onStart() = view.onStart()
    fun onResume() {
        view.onResume()
        val now = SystemClock.elapsedRealtimeNanos() / 1e9
        resumeSyncPending = NavigationResumePolicy.shouldSynchronize(
            backgroundPausedAt, now, current?.navigating == true)
        backgroundPausedAt = Double.NaN
        framesEnabled=true
        if (!resumeSyncPending) scheduleNavigationFrame()
        // MainActivity immediately renders the latest StateFlow state after
        // this callback; render() completes the pending one-shot resync.
    }
    fun onPause() {
        gestureDepth=0
        backgroundPausedAt = SystemClock.elapsedRealtimeNanos() / 1e9
        // The STARTED collector can render new state before onResume runs.
        // Prevent it from blending background and foreground timestamps.
        resumeSyncPending = current?.navigating == true
        framesEnabled=false
        stopNavigationFrames()
        view.onPause()
    }
    fun onStop() {
        framesEnabled=false
        stopNavigationFrames()
        view.onStop()
    }
    fun onDestroy() {
        framesEnabled=false
        stopNavigationFrames()
        renderInterpolator.reset()
        view.onDestroy()
    }
    fun onLowMemory() = view.onLowMemory()
    fun onSaveInstanceState(bundle: Bundle) {
        bundle.putString("atlas.cameraMode",cameraState.mode.name)
        bundle.putBoolean("atlas.follow",follow)
        bundle.putBoolean("atlas.headingUp",headingUp)
        view.onSaveInstanceState(bundle)
    }
}
