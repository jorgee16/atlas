package com.atlas.nativeapp

import android.Manifest
import android.content.Context
import android.location.Criteria
import android.location.Location
import android.location.LocationManager
import android.os.SystemClock
import android.util.Log
import android.view.InputDevice
import android.view.MotionEvent
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.rule.GrantPermissionRule
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File
import java.util.Collections
import kotlin.math.*

/** Real Portugal graph -> C++ routing -> Android Location -> Service -> JNI -> MapLibre/UI.
 * No StateFlow replacement and no injected guidance/route. Only GPS is mocked.
 */
@RunWith(AndroidJUnit4::class)
class NavigationGpsReplayTest {
    @get:Rule val permissions = GrantPermissionRule.grant(
        Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION)
    private val instrumentation=InstrumentationRegistry.getInstrumentation()
    private val context get()=instrumentation.targetContext
    private val locations get()=context.getSystemService(Context.LOCATION_SERVICE) as LocationManager
    private val evidenceDirectory get()=InstrumentationRegistry.getArguments().getString("evidenceDirectory","atlas-gps-replay")!!
    private val output get()=File(context.getExternalFilesDir(null),"gps-replay").apply { mkdirs() }
    private val frames=Collections.synchronizedList(mutableListOf<String>())
    private val fixes=Collections.synchronizedList(mutableListOf<String>())
    private val events=Collections.synchronizedList(mutableListOf<String>())
    private var stateObserver:Job?=null
    private var model: AtlasModel?=null
    @Volatile private var phase="setup"
    private var lastLogged=0.0
    private var enforceTrajectory=false
    private var previousFrame:JSONObject?=null
    @Volatile private var trajectoryFailure:String?=null
    private val headingTruth=ReplayTruthTimeline()

    /** ActivityScenario.onActivity() waits for global idle when called off
     * main. Navigation deliberately draws continuously, so that wait can
     * stop the GPS-producing test thread for tens of seconds. Enter main
     * first, retaining Scenario's lifecycle checks/lock without global idle.
     * Screenshots separately await three presented frames with a 5s bound.
     */
    private fun onMain(s:ActivityScenario<MainActivity>,action:(MainActivity)->Unit) {
        if(android.os.Looper.myLooper()==android.os.Looper.getMainLooper())
            s.onActivity { action(it) }
        else instrumentation.runOnMainSync { s.onActivity { action(it) } }
    }
    private fun map(activity: MainActivity): AtlasMap {
        val field=MainActivity::class.java.getDeclaredField("atlasMap").apply{isAccessible=true}
        return field.get(activity) as AtlasMap
    }
    private fun attach(s: ActivityScenario<MainActivity>) {
        onMain(s) { a ->
            model=(a.application as AtlasApplication).model
            stateObserver?.cancel()
            stateObserver=a.lifecycleScope.launch {
                model!!.updates.collect { state ->
                    if(state.navigating && state.busy) {
                        val before=state.fix?.time
                        map(a).recenter()
                        val evidence=map(a).debugSnapshot().put("event","recenter-during-reroute")
                        assertTrue(evidence.getBoolean("follow"))
                        assertEquals(before,model!!.updates.value.fix?.time)
                        events.add(evidence.toString())
                    }
                }
            }
            map(a).onDebugFrame={ frame ->
                frame.put("phase",phase)
                val now=frame.getDouble("time")
                headingTruth.forFix(frame.optDouble("fixTime",Double.NaN))?.let {
                    frame.put("truthHeading",it.heading).put("truthFixTime",it.fixTime)
                        .put("truthStableFor",now-it.stableSince)
                }
                frames.add(frame.toString())
                val before=previousFrame
                previousFrame=frame
                // Planning deliberately injects a different absolute GNSS
                // coordinate (the first routed graph point can be 38 m from
                // the mock origin). This is test setup relocation, not 1 Hz
                // driving motion. Its presentation is checked explicitly by
                // plan(); the continuous trajectory gate starts at replay.
                val simulatedRelocation = phase == "drive-plan" || phase == "walk-plan"
                if(enforceTrajectory && !simulatedRelocation && trajectoryFailure==null && before!=null &&
                    now-before.getDouble("time") in 0.000001..0.149999 &&
                    before.has("renderLat") && frame.has("renderLat")) {
                    val step=distance(Coordinate(before.getDouble("renderLat"),before.getDouble("renderLon")),
                        Coordinate(frame.getDouble("renderLat"),frame.getDouble("renderLon")))
                    if(step>=6.0) {
                        val failure=JSONObject().put("meters",step).put("before",before).put("after",frame)
                        trajectoryFailure=failure.toString()
                        File(output,"trajectory-failure.json").writeText(failure.toString(2))
                        Log.e("ATLAS_GPS_REPLAY","ATLAS_TRAJECTORY_FAILURE $failure")
                    }
                }
                // Match the final analyzer, but fail before replaying the
                // remaining legs after a confirmed camera reversal.
                if(enforceTrajectory && trajectoryFailure==null) {
                    ReplayHeadingGate.violation(frame)?.let { failure ->
                        trajectoryFailure=failure.toString()
                        File(output,"trajectory-failure.json").writeText(failure.toString(2))
                        Log.e("ATLAS_GPS_REPLAY","ATLAS_HEADING_TRUTH_FAILURE $failure")
                    }
                }
                if(now-lastLogged>=1.0) { Log.i("ATLAS_GPS_REPLAY",frame.toString());lastLogged=now }
            }
        }
    }
    private fun snapshot(s: ActivityScenario<MainActivity>): JSONObject {
        var result=JSONObject()
        onMain(s) { result=map(it).debugSnapshot() }
        return result
    }
    private fun actualLifecycle(s:ActivityScenario<MainActivity>):Lifecycle.State {
        // Scenario.getState also calls getCurrentActivityState/waitForIdleSync.
        // Read the real Lifecycle on main, as for the other Scenario actions.
        var state=Lifecycle.State.INITIALIZED
        onMain(s) { state=it.lifecycle.currentState }
        return state
    }
    private fun await(message:String, seconds:Int=30, condition:()->Boolean) {
        val until=SystemClock.elapsedRealtime()+seconds*1000
        while(SystemClock.elapsedRealtime()<until) {
            assertNull("Trajectory gate failed: $trajectoryFailure",trajectoryFailure)
            if(condition())return
            SystemClock.sleep(100)
        }
        fail("$message; state=${model?.updates?.value?.status}")
    }
    private fun fix(point:Coordinate,speed:Double,heading:Double,accuracy:Double=5.0,bearingAccuracy:Double=5.0,truthHeading:Double=heading):Double {
        assertNull("Trajectory gate failed: $trajectoryFailure",trajectoryFailure)
        val l=Location(LocationManager.GPS_PROVIDER).apply {
            latitude=point.lat; longitude=point.lon; this.accuracy=accuracy.toFloat()
            this.speed=speed.toFloat(); bearing=heading.toFloat()
            bearingAccuracyDegrees=bearingAccuracy.toFloat()
            time=System.currentTimeMillis(); elapsedRealtimeNanos=SystemClock.elapsedRealtimeNanos()
            altitude=0.0
        }
        val fixTime=l.elapsedRealtimeNanos/1e9
        headingTruth.record(fixTime,truthHeading)
        locations.setTestProviderLocation(LocationManager.GPS_PROVIDER,l)
        fixes.add(JSONObject().put("time",l.elapsedRealtimeNanos/1e9).put("lat",point.lat)
            .put("lon",point.lon).put("speed",speed).put("accuracy",accuracy)
            .put("heading",heading).put("truthHeading",truthHeading).put("bearingAccuracy",bearingAccuracy).put("phase",phase).toString())
        return fixTime
    }
    private fun confirmedStartFix(point:Coordinate,guidance:Boolean=false,requireStop:Boolean=false) {
        // Android can drop the first mock fix during Activity/Service handoff.
        // Confirm delivery and JNI pairing rather than sleeping and sampling
        // a baseline that still belongs to the previous position/travel mode.
        repeat(6) {
            val sent=fix(point,0.0,0.0)
            val until=SystemClock.elapsedRealtime()+2200
            while(SystemClock.elapsedRealtime()<until) {
                val state=model!!.updates.value
                val actual=state.fix
                if(actual!=null && actual.time>=sent && distance(actual.point,point)<.2 &&
                    (!requireStop || (actual.motionConfirmed==false && actual.speed==0.0 && actual.providerSpeed==0.0)) &&
                    (!guidance || state.guidance?.optDouble("gpsFixTime",-1.0)==actual.time))return
                SystemClock.sleep(100)
            }
        }
        fail("Android GPS/JNI did not acknowledge the route-start fix")
    }
    private fun distance(a:Coordinate,b:Coordinate)=hypot((a.lat-b.lat)*111320.0,
        (a.lon-b.lon)*111320.0*cos(Math.toRadians((a.lat+b.lat)/2)))
    private fun bearing(a:Coordinate,b:Coordinate)=AtlasHeading.normalize(Math.toDegrees(atan2(
        (b.lon-a.lon)*cos(Math.toRadians((a.lat+b.lat)/2)),b.lat-a.lat)))
    private fun points(route:JSONObject):List<Coordinate> {
        val p=route.getJSONArray("points")
        return (0 until p.length()).map { i -> val a=p.getJSONArray(i);Coordinate(a.getDouble(1),a.getDouble(0)) }
    }
    private fun at(p:List<Coordinate>,meters:Double):Coordinate {
        var left=meters
        for(i in 1 until p.size) {
            val len=distance(p[i-1],p[i])
            if(left<=len) { val f=if(len>0)left/len else 0.0
                return Coordinate(p[i-1].lat+(p[i].lat-p[i-1].lat)*f,p[i-1].lon+(p[i].lon-p[i-1].lon)*f) }
            left-=len
        }
        return p.last()
    }
    private fun capture(s: ActivityScenario<MainActivity>,name:String) {
        val began=SystemClock.elapsedRealtimeNanos()/1e9
        // Assertions execute before capture. Give Android/MapLibre a frame to
        // present a just-installed style before collecting visual evidence.
        if(name.startsWith("camera-"))SystemClock.sleep(750)
        // Camera commands are synchronous, but their View/Surface composition is
        // presented on subsequent frames. Observe real drawing frames before
        // sampling the cursor pixel; no additional GPS fix is required.
        val presented=java.util.concurrent.CountDownLatch(1)
        onMain(s) { a ->
            val view=a.window.decorView
            view.postOnAnimation {
                view.postOnAnimation {
                    view.postOnAnimation { presented.countDown() }
                }
            }
        }
        assertTrue("Android must present camera frames before capture: $name",
            presented.await(5,java.util.concurrent.TimeUnit.SECONDS))
        // The three presented frames above are the bounded synchronization.
        // Waiting for global idle while navigation keeps drawing can stall
        // this GPS-producing thread for tens of seconds, creating fake gaps.
        var cursor:android.graphics.PointF?=null
        var icon:android.graphics.Bitmap?=null
        var cursorBearing=0.0
        onMain(s) {
            cursor=map(it).debugCursorScreenCenter()
            icon=map(it).debugCursorBitmap()
            cursorBearing=map(it).debugSnapshot().optDouble("cursorBearing",0.0)
        }
        val screenshot=instrumentation.uiAutomation.takeScreenshot()
        // Retain the exact failing frame and state when a visual assertion fails.
        File(output,"$name.png").outputStream().use {
            assertTrue(screenshot.compress(android.graphics.Bitmap.CompressFormat.PNG,100,it))
        }
        File(output,"$name.json").writeText(snapshot(s).toString(2))
        if(name in listOf("drive-recenter","walking-compass-recenter")) {
            val c=checkNotNull(CursorScreenshotEvidence.find(screenshot,
                checkNotNull(cursor) { "Rendered cursor must be visible" },checkNotNull(icon),cursorBearing)) {
                "Screenshot must contain the cursor arrow AND white disk within the actual cursor View: $name"
            }
            val x=c.x.toInt().coerceIn(0,screenshot.width-1)
            val y=c.y.toInt().coerceIn(0,screenshot.height-1)
            val color=screenshot.getPixel(x,y)
            assertTrue("Cursor must contain its blue arrow in the actual screenshot: $name ($x,$y)=$color",
                android.graphics.Color.blue(color)>180 && android.graphics.Color.red(color)<120 &&
                    android.graphics.Color.green(color)<170)
        }
        if(name=="manual-zoom")onMain(s) { a ->
            map(a).debugCursorBitmap()?.let { bitmap ->
                File(output,"cursor-bitmap.png").outputStream().use {
                    bitmap.compress(android.graphics.Bitmap.CompressFormat.PNG,100,it)
                }
            }
        }
        events.add(JSONObject().put("event","capture-timing").put("name",name)
            .put("seconds",SystemClock.elapsedRealtimeNanos()/1e9-began).toString())
    }
    private fun pan(s:ActivityScenario<MainActivity>) {
        val before=snapshot(s)
        capture(s,"pan-before")
        var x=0f;var y=0f;var width=0f
        onMain(s) { width=it.window.decorView.width.toFloat();x=width*.30f;y=it.window.decorView.height*.45f }
        val down=SystemClock.uptimeMillis()
        for(i in 0..12) {
            val action=when(i){0->MotionEvent.ACTION_DOWN;12->MotionEvent.ACTION_UP;else->MotionEvent.ACTION_MOVE}
            val e=MotionEvent.obtain(down,SystemClock.uptimeMillis(),action,x+i*width*.025f,y,0)
            e.source=InputDevice.SOURCE_TOUCHSCREEN
            assertTrue("Android must accept pan event $action",instrumentation.uiAutomation.injectInputEvent(e,false));e.recycle();SystemClock.sleep(16)
        }
        SystemClock.sleep(400)
        capture(s,"pan-after")
        await("gesture must disable follow",5){!snapshot(s).optBoolean("follow",true)}
        val after=snapshot(s)
        assertTrue("pan must actually move the MapLibre camera",distance(
            Coordinate(before.getDouble("cameraLat"),before.getDouble("cameraLon")),
            Coordinate(after.getDouble("cameraLat"),after.getDouble("cameraLon")))>2.0)
    }
    private fun manualZoom(s:ActivityScenario<MainActivity>) {
        val before=snapshot(s).getDouble("mapZoom")
        var x=0f;var y=0f;var width=0f
        onMain(s) { width=it.window.decorView.width.toFloat();x=width*.5f;y=it.window.decorView.height*.45f }
        capture(s,"zoom-before")
        val scaleMoves=java.util.concurrent.atomic.AtomicInteger()
        var ready:org.maplibre.android.maps.MapLibreMap?=null
        val listener=object:org.maplibre.android.maps.MapLibreMap.OnScaleListener {
            override fun onScaleBegin(detector:org.maplibre.android.gestures.StandardScaleGestureDetector) {
                events.add(JSONObject().put("event","pinch-scale").put("phase","begin").toString())
            }
            override fun onScale(detector:org.maplibre.android.gestures.StandardScaleGestureDetector) {
                scaleMoves.incrementAndGet()
                events.add(JSONObject().put("event","pinch-scale").put("phase","move").toString())
            }
            override fun onScaleEnd(detector:org.maplibre.android.gestures.StandardScaleGestureDetector) { }
        }
        onMain(s) { a ->
            ready=AtlasMap::class.java.getDeclaredField("map").apply { isAccessible=true }
                .get(map(a)) as org.maplibre.android.maps.MapLibreMap
            ready!!.addOnScaleListener(listener)
        }
        val down=SystemClock.uptimeMillis()
        var sample=0
        fun send(action:Int,span:Float,count:Int=2) {
            // Replay recorded 60Hz input timestamps. Binder/emulator delivery
            // lag must not turn a valid pinch into a below-threshold gesture.
            // Never submit an event from the future; retain dispatch lag in
            // evidence rather than encoding it as the user's finger speed.
            val eventAt=down+sample++*16L
            val remaining=eventAt-SystemClock.uptimeMillis()
            if(remaining>0)SystemClock.sleep(remaining)
            val properties=Array(count) { i -> MotionEvent.PointerProperties().apply {
                id=i;toolType=MotionEvent.TOOL_TYPE_FINGER
            } }
            val coordinates=Array(count) { i -> MotionEvent.PointerCoords().apply {
                this.x=x+(if(i==0)-span else span);this.y=y;pressure=1f;size=1f
            } }
            val event=MotionEvent.obtain(down,eventAt,action,count,
                properties,coordinates,0,0,1f,1f,0,0,InputDevice.SOURCE_TOUCHSCREEN,0)
            events.add(JSONObject().put("event","pinch-input").put("action",action)
                .put("sampleUptimeMs",eventAt).put("dispatchLagMs",SystemClock.uptimeMillis()-eventAt)
                .put("pointerCount",count).put("span",span).toString())
            // Acknowledge each event so overloaded input dispatch cannot
            // coalesce every MOVE into one scale-begin with no scale update.
            assertTrue("Android must accept pinch event $action",instrumentation.uiAutomation.injectInputEvent(event,true));event.recycle()
        }
        try {
        send(MotionEvent.ACTION_DOWN,width*.28f,1)
        send(MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT),width*.28f)
        // MapLibre rejects scales below 0.6dp/ms. Synchronous injection
        // plus slow sleeps made the old synthetic pinch fall below that gate.
        for(i in 1..8)send(MotionEvent.ACTION_MOVE,width*(.28f-.20f*i/8))
        send(MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT),width*.08f)
        send(MotionEvent.ACTION_UP,width*.08f,1)
        } finally { onMain(s) { ready!!.removeOnScaleListener(listener) } }
        assertTrue("MapLibre must actually process pinch scale updates",scaleMoves.get()>0)
        SystemClock.sleep(500)
        capture(s,"manual-zoom")
        val after=snapshot(s).getDouble("mapZoom")
        assertTrue("manual pinch must actually zoom MapLibre: $before -> $after",after<before-.2)
        assertFalse("manual zoom must not restore follow",snapshot(s).getBoolean("follow"))
    }
    private fun recenter(s:ActivityScenario<MainActivity>,name:String) {
        val previousFix=model!!.updates.value.fix!!.time
        onMain(s) { a ->
            fun find(v:android.view.View):android.view.View? {
                if(v.contentDescription=="Recenter on my location")return v
                if(v is android.view.ViewGroup) for(i in 0 until v.childCount) {
                    val child=find(v.getChildAt(i));if(child!=null)return child
                }
                return null
            }
            val control=find(a.window.decorView)
            assertNotNull("Recenter control must remain available",control)
            assertTrue(control!!.performClick())
        }
        // A recreated Activity can expose its controls before getMapAsync /
        // style loading completes. Recenter queues one request in that case.
        // Await that transaction, never another GPS fix or a second tap.
        await("recenter camera transaction must be applied",15) {
            val frame=snapshot(s)
            frame.optString("cameraMode")=="FOLLOWING" &&
                !frame.optBoolean("cameraPending",true) &&
                !frame.optBoolean("styleLoading",true) &&
                frame.has("cameraLat") && frame.has("renderLat")
        }
        val d=snapshot(s)
        assertTrue("recenter must restore follow immediately",d.getBoolean("follow"))
        assertEquals("recenter cannot require a new fix",previousFix,model!!.updates.value.fix!!.time,1e-6)
        val center=Coordinate(d.getDouble("cameraLat"),d.getDouble("cameraLon"))
        val cursor=Coordinate(d.getDouble("renderLat"),d.getDouble("renderLon"))
        assertTrue("recenter must use rendered position: $d",distance(center,cursor)<5.0)
        capture(s,name)
    }
    // The driving origin is 27.55 m away from the first pedestrian node.
    // Start on the footpath so setup never simulates a jump at zero speed.
    private fun planWalk(s:ActivityScenario<MainActivity>) =
        plan(s,Coordinate(38.721736908,-9.14709186554),Coordinate(38.7224,-9.1475),true)

    private fun plan(s: ActivityScenario<MainActivity>,from:Coordinate,to:Coordinate,walking:Boolean):JSONObject {
        val began=SystemClock.elapsedRealtimeNanos()/1e9
        phase=if(walking)"walk-plan" else "drive-plan"
        onMain(s) { model!!.endNavigation();model!!.voice=false;model!!.mode(if(walking)"walk" else "drive") }
        // The native filter retains motion for four seconds after a moving fix.
        // Confirm a stop at the old position before relocating the mock provider.
        model!!.updates.value.fix?.takeIf { it.motionConfirmed==true || it.speed>0.0 }?.let {
            confirmedStartFix(it.point,requireStop=true)
        }
        confirmedStartFix(from,requireStop=true)
        onMain(s) {
            model!!.select(JSONObject().put("id","replay-destination").put("name","GPS replay destination")
                .put("lat",to.lat).put("lon",to.lon))
            model!!.calculate(true)
        }
        await("native Portugal route must calculate",90){model!!.updates.value.navigating&&!model!!.updates.value.busy}
        val route=model!!.updates.value.route!!
        assertTrue("route must contain native graph edges",route.getJSONArray("edgeIndexes").length()>0)
        File(output,if(walking)"walk-route.json" else "drive-route.json").writeText(route.toString(2))
        val start=points(route).first()
        if(walking)assertTrue("Walking fixture is off the path by ${distance(from,start)} m",
            distance(from,start)<1.0)
        confirmedStartFix(start,true)
        await("MapLibre must finish loading",45){!snapshot(s).optBoolean("styleLoading",true)}
        var lastFrame=JSONObject()
        try {
            await("route-start fix must be presented before replay",25) {
                lastFrame=snapshot(s)
                lastFrame.has("renderLat") && lastFrame.has("renderLon") &&
                    distance(Coordinate(lastFrame.getDouble("renderLat"),lastFrame.getDouble("renderLon")),start)<.05
            }
        } catch (failure:AssertionError) {
            throw AssertionError("${failure.message} walking=$walking start=$start frame=$lastFrame",failure)
        }
        onMain(s) { map(it).recenter() }
        events.add(JSONObject().put("event","plan-setup-timing").put("walking",walking)
            .put("seconds",SystemClock.elapsedRealtimeNanos()/1e9-began).toString())
        return route
    }
    private fun replay(s:ActivityScenario<MainActivity>,route:JSONObject,speed:Double,tests:Boolean,allowArrival:Boolean=true,startAlong:Double=0.0) {
        val p=points(route)
        val length=(1 until p.size).sumOf { distance(p[it-1],p[it]) }
        var along=startAlong;var tick=0;var checkingRecentered=false
        while(along<length && tick<360 && model!!.updates.value.navigating) {
            val truth=at(p,along)
            var heading=bearing(truth,at(p,(along+3).coerceAtMost(length)))
            val accuracy=if(tests) listOf(5.0,20.0,35.0,60.0,100.0)[(tick/8)%5] else 5.0
            val trueHeading=heading
            val bad=tests && tick in 12..13
            if(bad)heading=AtlasHeading.normalize(heading+180)
            phase=if(tests)"drive-accuracy-$accuracy" else if(speed<3)"walking" else "reroute-replay"
            // Deterministic horizontal noise, recorded alongside the exact truth.
            val jitter=if(tests)sin(tick*1.7)*min(accuracy*.12,5.0) else 0.0
            val measured=Coordinate(truth.lat+jitter/111320.0,truth.lon)
            fix(measured,speed,heading,accuracy,if(bad)5.0 else if(accuracy>=60)60.0 else 8.0,truthHeading=trueHeading)
            SystemClock.sleep(1020)
            if(bad) assertTrue("two inverted GNSS fixes must not reverse the camera",
                AtlasHeading.angleDifference(trueHeading,snapshot(s).getDouble("mapBearing"))<100.0)
            if(!tests && !checkingRecentered && model!!.updates.value.guidance?.optString("state")=="checking") {
                phase="checking-recenter";recenter(s,"checking-recenter");checkingRecentered=true
            }
            if(tests && tick==5) { pan(s);recenter(s,"pan-recenter");manualZoom(s);SystemClock.sleep(400)
                assertFalse(snapshot(s).getBoolean("follow"));recenter(s,"drive-recenter") }
            if(tests && tick==10) { onMain(s) { map(it).compass() };SystemClock.sleep(600)
                assertTrue(AtlasHeading.angleDifference(0.0,snapshot(s).getDouble("mapBearing"))<1.0)
                recenter(s,"north-up-recenter");onMain(s) { map(it).compass() } }
            if(tests && tick in listOf(18,42,55)) {
                val gap=when(tick){18->2;42->5;else->9}
                phase="gps-gap-$gap";capture(s,"gap-$gap-start")
                SystemClock.sleep(gap*1000L)
                recenter(s,"gap-$gap-recenter")
                along+=speed*gap
            }
            if(tests && tick==25) {
                phase="background";s.moveToState(Lifecycle.State.CREATED)
                val t=model!!.updates.value.fix!!.time
                fix(at(p,along+speed),speed,heading);SystemClock.sleep(1200)
                assertTrue("NavigationService must accept background GPS",model!!.updates.value.fix!!.time>t)
                assertNotNull("service must preserve bearing accuracy",model!!.updates.value.fix!!.bearingAccuracy)
                s.moveToState(Lifecycle.State.RESUMED);attach(s);capture(s,"background-return")
            }
            if(tests && tick==30) {
                onMain(s) { map(it).compass() };SystemClock.sleep(500)
                pan(s);s.recreate();attach(s)
                await("recreated MapLibre must load",45){!snapshot(s).optBoolean("styleLoading",true)}
                assertFalse("pan must survive Activity recreation",snapshot(s).getBoolean("follow"))
                assertFalse("north-up must survive Activity recreation",snapshot(s).getBoolean("headingUp"))
                recenter(s,"recreated-recenter");onMain(s) { map(it).compass() }
            }
            if(tick%15==0)capture(s,"${if(tests)"drive" else if(speed<3)"walk" else "deviation"}-$tick")
            along+=speed;tick++
        }
        assertTrue("replay must traverse the whole calculated route",along>=length || model!!.updates.value.arrived)
        if(allowArrival) {
            repeat(7){fix(p.last(),0.0,0.0);SystemClock.sleep(1050)}
            await("native guidance must confirm arrival",15){model!!.updates.value.arrived}
        }
    }
    /** Independent monotonic 1Hz producer: captures, layout and lifecycle work
     * cannot pause the vehicle or create artificial signal blackouts. Existing
     * single-tap/no-new-fix recenter tests remain separate and unchanged.
     */
    private fun continuousRecoveryStudy(s:ActivityScenario<MainActivity>,route:JSONObject) {
        val path=points(route)
        val began=SystemClock.elapsedRealtimeNanos()/1e9
        val stop=java.util.concurrent.atomic.AtomicBoolean(false)
        val failure=java.util.concurrent.atomic.AtomicReference<Throwable?>(null)
        val delivered=Collections.synchronizedList(mutableListOf<Pair<Int,Double>>())
        val producer=Thread({
            try {
                for(tick in 0..180) {
                    while(!stop.get() && SystemClock.elapsedRealtimeNanos()/1e9<began+tick)
                        SystemClock.sleep(10)
                    if(stop.get())break
                    val now=SystemClock.elapsedRealtimeNanos()/1e9
                    phase=when(tick) {
                        in 15..30 -> "independent-weak-gps"
                        in 60..68 -> "independent-gps-gap-9"
                        else -> "independent-recovery"
                    }
                    if(tick in 60..68)continue
                    val along=8.0*(now-began)
                    val point=at(path,along)
                    val quality=when(tick) { in 15..22 -> 60.0;in 23..30 -> 100.0;else -> 5.0 }
                    val bearing=bearing(point,at(path,along+3))
                    val sent=fix(point,8.0,bearing,quality,if(quality>35)60.0 else 5.0)
                    delivered.add(tick to sent)
                }
                if(!stop.get())throw AssertionError("Independent recovery control exceeded 180 seconds")
            } catch(t:Throwable) { failure.set(t) }
        },"Atlas-independent-GPS")
        producer.start()
        try {
            for(second in listOf(10,25,42,58,75,90)) {
                while(SystemClock.elapsedRealtimeNanos()/1e9<began+second) {
                    failure.get()?.let { throw it }
                    assertNull("Trajectory gate failed: $trajectoryFailure",trajectoryFailure)
                    SystemClock.sleep(50)
                }
                if(second==42 || second==90) {
                    val state=snapshot(s)
                    assertTrue("Fresh accurate GPS must recover within 11 seconds: $state",
                        state.optDouble("accuracy",100.0)<=5.0 &&
                        state.optDouble("fixAgeSeconds",100.0)<2.5 &&
                        state.optDouble("visualGpsGapMeters",1000.0)<15.0)
                }
                assertCursorClearsHud(s,"independent-$second")
                capture(s,"independent-$second")
                if(second==42) {
                    // Scenario.moveToState calls waitForIdleSync BEFORE the
                    // lifecycle action. A moving map can hold it for a minute.
                    // Real Android Home/launch exercises onPause/onStop/onResume
                    // without stopping the independent GPS producer for idle.
                    instrumentation.uiAutomation.executeShellCommand("input keyevent KEYCODE_HOME")
                        .let { android.os.ParcelFileDescriptor.AutoCloseInputStream(it).use { stream -> stream.readBytes() } }
                    await("Home must stop the actual Activity",10) { actualLifecycle(s)==Lifecycle.State.CREATED }
                    SystemClock.sleep(2100)
                    instrumentation.uiAutomation.executeShellCommand(
                        "am start -n com.atlas.nativeapp/.MainActivity --activity-reorder-to-front")
                        .let { android.os.ParcelFileDescriptor.AutoCloseInputStream(it).use { stream -> stream.readBytes() } }
                    await("Returning from Home must resume the same Activity",10) { actualLifecycle(s)==Lifecycle.State.RESUMED }
                    attach(s)
                }
            }
        } finally {
            stop.set(true);producer.join(3000)
            assertFalse("GPS producer must terminate before another navigation epoch",producer.isAlive)
        }
        failure.get()?.let { throw it }
        val samples=synchronized(delivered){delivered.toList()}
        val intervals=samples.zipWithNext().filter { (a,b) -> b.first-a.first==1 }
            .map { (a,b) -> b.second-a.second }
        assertTrue("Capture/lifecycle must not starve independent 1Hz GPS: $intervals",
            intervals.isNotEmpty() && intervals.max()<2.0)
        File(output,"independent-recovery-summary.json").writeText(JSONObject()
            .put("fixes",samples.size).put("maxContinuousDeliveryIntervalSeconds",intervals.max())
            .put("scope","Independent monotonic GPS through Android Location, service, JNI and MapLibre; real Portugal route")
            .toString(2))
    }
    private fun assertCursorClearsHud(s:ActivityScenario<MainActivity>,name:String) {
        onMain(s) { a ->
            val bottom=MainActivity::class.java.getDeclaredField("bottom").apply { isAccessible=true }.get(a) as android.view.View
            val rect=android.graphics.Rect()
            assertTrue("Navigation HUD must be measured",bottom.getGlobalVisibleRect(rect))
            val cursor=checkNotNull(map(a).debugCursorScreenCenter())
            val radius=22*a.resources.displayMetrics.density
            assertTrue("Complete cursor must clear bottom HUD: $name, cursor=$cursor, HUD=$rect",
                cursor.y+radius+2<=rect.top)
        }
    }
    private fun verifyStationaryWalker(s:ActivityScenario<MainActivity>,walk:JSONObject) {
        val start=points(walk).first()
        phase="walking-stop"
        val stopped=snapshot(s)
        capture(s,"camera-walking-stop-before")
        repeat(5){fix(Coordinate(start.lat+sin(it*1.3)*.000025,start.lon),0.0,180.0,20.0,60.0);SystemClock.sleep(1020)}
        val still=snapshot(s)
        capture(s,"camera-walking-stop-after")
        val drift=distance(Coordinate(stopped.getDouble("renderLat"),stopped.getDouble("renderLon")),
            Coordinate(still.getDouble("renderLat"),still.getDouble("renderLon")))
        events.add(JSONObject().put("event","stationary-walking").put("driftMeters",drift).toString())
        assertTrue("stationary pedestrian jitter must not creep: $drift m; before=$stopped; after=$still",drift<1.0)
        capture(s,"walking-stop")
    }
    /** Actual UI touch; a GPS update can arrive between DOWN and UP. */
    private fun tap(s:ActivityScenario<MainActivity>,label:String,during:()->Unit={}) {
        var x=0f;var y=0f
        await("Visible laid-out touch target: $label",5) {
            var found=false
            onMain(s) { a ->
                fun find(v:android.view.View):android.view.View? {
                    val matches=v.contentDescription==label ||
                        v is android.widget.TextView && v.text.toString()==label
                    val rect=android.graphics.Rect()
                    if(matches && v.isShown && v.isEnabled && v.isClickable &&
                        v.width>0 && v.height>0 && v.getGlobalVisibleRect(rect) && !rect.isEmpty)
                        return v
                    if(v is android.view.ViewGroup)for(i in 0 until v.childCount)
                        find(v.getChildAt(i))?.let{return it}
                    return null
                }
                find(a.window.decorView)?.let { target ->
                    val rect=android.graphics.Rect()
                    if(target.getGlobalVisibleRect(rect) && !rect.isEmpty) {
                        x=rect.exactCenterX();y=rect.exactCenterY();found=true
                        events.add(JSONObject().put("event","tap-input").put("label",label)
                            .put("x",x).put("y",y).put("target",target.javaClass.simpleName).toString())
                    }
                }
            }
            found
        }
        val down=SystemClock.uptimeMillis()
        fun send(action:Int) {
            val event=MotionEvent.obtain(down,SystemClock.uptimeMillis(),action,x,y,0)
            event.source=InputDevice.SOURCE_TOUCHSCREEN
            assertTrue(instrumentation.uiAutomation.injectInputEvent(event,true));event.recycle()
        }
        // uiAutomation injectInputEvent(..., true) acknowledges dispatch.
        // Never waitForIdleSync between DOWN and UP: busy map frames make the
        // "short tap" last beyond Android's long-press timeout, invoking the
        // GPS button's long-click (open diagnostics page) instead of toggle.
        send(MotionEvent.ACTION_DOWN)
        during();SystemClock.sleep(90)
        send(MotionEvent.ACTION_UP)
        instrumentation.runOnMainSync { }
    }
    private fun assertMode(s:ActivityScenario<MainActivity>,mode:String) {
        try {
            await("camera must apply $mode after a single action",15) {
                val f=snapshot(s);f.optString("cameraMode")==mode && !f.optBoolean("cameraPending",true) && !f.optBoolean("styleLoading",true)
            }
        } catch(failure:AssertionError) {
            capture(s,"camera-failed-$mode")
            throw AssertionError("${failure.message}; camera=${snapshot(s)}",failure)
        }
        val f=snapshot(s)
        assertEquals(mode=="FOLLOWING",f.getBoolean("follow"))
        if(mode=="OVERVIEW") {
            assertTrue("remaining route must be measured",f.getInt("remainingPointCount")>=2)
            assertEquals("remaining route must fit the viewport",0,f.getInt("remainingOutsideViewport"))
            assertEquals("remaining route must clear guidance and bottom controls",0,f.getInt("remainingOutsideFraming"))
            assertTrue(AtlasHeading.angleDifference(0.0,f.getDouble("mapBearing"))<.1)
            assertEquals(0.0,f.getDouble("mapTilt"),.1)
        }
        if(mode=="FOLLOWING") {
            if(model!!.updates.value.walking) {
                assertEquals(18.0,f.getDouble("mapZoom"),.1)
                assertEquals(0.0,f.getDouble("mapTilt"),.2)
            } else {
                assertTrue("car follow zoom must stay within adaptive limits",
                    f.getDouble("mapZoom") in 15.9..18.8)
                assertTrue("car follow pitch must show more road than old fixed 42 degrees",
                    f.getDouble("mapTilt") in 48.0..60.5)
            }
            val p=f.getJSONArray("cameraPadding")
            val anchor=(f.getDouble("viewportHeight")+p.getDouble(1)-p.getDouble(3))/2.0
            assertTrue("follow must preserve the preferred look-ahead envelope",
                anchor<=f.getDouble("viewportHeight")*.73+1.0)
            assertCursorClearsHud(s,"camera-$mode")
        }
        events.add(JSONObject(f.toString()).put("event","camera-$mode").toString())
    }
    private fun assertSameCamera(a:JSONObject,b:JSONObject) {
        assertTrue("GPS must not move a detached camera",distance(
            Coordinate(a.getDouble("cameraLat"),a.getDouble("cameraLon")),
            Coordinate(b.getDouble("cameraLat"),b.getDouble("cameraLon")))<.2)
        assertEquals(a.getDouble("mapZoom"),b.getDouble("mapZoom"),.001)
        assertTrue(AtlasHeading.angleDifference(a.getDouble("mapBearing"),b.getDouble("mapBearing"))<.1)
    }
    private fun delayedPreviewStart(s: ActivityScenario<MainActivity>) {
        phase="delayed-preview-start"
        val origin=Coordinate(38.7215,-9.147)
        val destination=Coordinate(38.728,-9.152)
        onMain(s) {
            model!!.endNavigation()
            model!!.mode("drive")
        }
        confirmedStartFix(origin)
        onMain(s) {
            model!!.select(JSONObject().put("id","delayed-preview-destination")
                .put("name","Delayed preview destination")
                .put("lat",destination.lat).put("lon",destination.lon))
            model!!.calculate()
        }
        await("preview must finish planning",45) {
            model!!.updates.value.route != null && !model!!.updates.value.busy
        }
        val originalRoute=model!!.updates.value.route
        val path=points(originalRoute!!)
        // The user drove while the preview was open, before pressing Start.
        val latestPoint=at(path,90.0)
        fix(latestPoint,8.0,bearing(latestPoint,at(path,100.0)))
        await("preview must receive a fresh moving GPS fix",10) {
            model!!.updates.value.fix?.let {
                distance(it.point,latestPoint)<5.0
            } == true
        }
        onMain(s) { model!!.start() }
        await("Start must replan from the GPS position, not the preview origin",60) {
            model!!.updates.value.navigating && !model!!.updates.value.busy
        }
        assertTrue("old preview route must be invalidated",
            model!!.updates.value.route !== originalRoute)
        await("new navigation starts with its current GPS cursor",10) {
            val f=snapshot(s)
            f.optString("cameraMode")=="FOLLOWING" &&
                f.has("renderLat") && f.has("renderLon") &&
                distance(Coordinate(f.getDouble("renderLat"),f.getDouble("renderLon")),
                    latestPoint)<30.0
        }
        capture(s,"delayed-preview-start-gps")
        onMain(s) { model!!.endNavigation();map(it).endNavigation() }
    }

    /** Reproduce indoor GNSS wandering 50+ metres while a car is parked.
     * The Android GPS mock explicitly does NOT supply Location.speed, so the
     * real JNI MotionFilter must decide if displacement is physical motion.
     */
    private fun verifyParkedCarWithBadGps(s:ActivityScenario<MainActivity>,route:JSONObject) {
        phase="parked-car-indoor-drift"
        val origin=points(route).first()
        val original=snapshot(s)
        val stable=Coordinate(original.getDouble("renderLat"),original.getDouble("renderLon"))
        val initialProgress=model!!.updates.value.guidance?.optDouble("along",0.0) ?: 0.0
        // GPS listeners register with minTime=1000ms. A mock point injected
        // immediately after route setup may be legitimately throttled by
        // Android before the app's own location pipeline sees it.
        SystemClock.sleep(1200)
        repeat(12) { index ->
            val point=Coordinate(origin.lat+(index+1)*5.0/111320.0,origin.lon)
            val location=Location(LocationManager.GPS_PROVIDER).apply {
                latitude=point.lat;longitude=point.lon
                accuracy=75f
                // Do not assign speed or bearing: Android must preserve the
                // absence of provider-speed telemetry (hasSpeed()==false).
                time=System.currentTimeMillis()
                elapsedRealtimeNanos=SystemClock.elapsedRealtimeNanos()
            }
            val sent=location.elapsedRealtimeNanos/1e9
            locations.setTestProviderLocation(LocationManager.GPS_PROVIDER,location)
            await("Android must receive parked low-accuracy GPS",3) {
                (model!!.updates.value.fix?.time ?: 0.0)>=sent
            }
            SystemClock.sleep(1020)
            val state=model!!.updates.value
            assertEquals("poor GPS must never establish real driving motion",false,
                state.fix?.motionConfirmed)
            val snap=snapshot(s)
            val rendered=Coordinate(snap.getDouble("renderLat"),snap.getDouble("renderLon"))
            assertTrue("parked GNSS drift moved the cursor: ${distance(stable,rendered)}m",
                distance(stable,rendered)<1.0)
            val along=state.guidance?.optDouble("along",initialProgress) ?: initialProgress
            assertTrue("parked GPS must not advance native route progress",
                kotlin.math.abs(along-initialProgress)<1.0)
        }
        capture(s,"parked-car-indoor-no-phantom-travel")
    }
    /**
     * A real screen rotation while parked must NEVER be interpreted as a
     * new navigation-start epoch, GNSS movement or accepted road projection.
     * Check Android View identity, rendered coordinate and real GPS fix time.
     */
    private fun parkedRotationSmoke(s:ActivityScenario<MainActivity>) {
        phase="parked-rotation"
        fun control(a: MainActivity,label: String): android.view.View {
            val field=MainActivity::class.java.getDeclaredField("controls")
                .apply{isAccessible=true}
            val bar=field.get(a) as android.view.ViewGroup
            return (0 until bar.childCount).map{bar.getChildAt(it)}
                .firstOrNull{it.contentDescription==label}
                ?: error("Control not mounted in the toolbar: $label")
        }
        var persistentDiagnostics: android.view.View?=null
        onMain(s) {
            persistentDiagnostics=control(it,"Show GPS diagnostics")
        }
        val before=snapshot(s)
        val anchor=Coordinate(before.getDouble("renderLat"),before.getDouble("renderLon"))
        val gpsTime=before.getDouble("fixTime")
        var originalActivity: MainActivity?=null
        var previousOrientation=android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
        onMain(s) { a ->
            originalActivity=a
            previousOrientation=a.requestedOrientation
            a.requestedOrientation=android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
        }
        await("landscape viewport should reflow without Activity restart",20) {
            val f=snapshot(s);f.getInt("viewportWidth")>f.getInt("viewportHeight")
        }
        onMain(s) { a ->
            assertSame("screen rotation must not replace the Activity or JNI visual anchor",
                originalActivity,a)
            assertSame("orientation must not detach navigation controls",
                persistentDiagnostics,control(a,"Show GPS diagnostics"))
        }
        SystemClock.sleep(500)
        val sideways=snapshot(s)
        assertEquals("orientation cannot manufacture a new GPS fix",gpsTime,
            sideways.getDouble("fixTime"),0.0)
        assertTrue("landscape must preserve the stationary measured cursor",
            distance(anchor,Coordinate(sideways.getDouble("renderLat"),
                sideways.getDouble("renderLon")))<1.0)
        val pad=sideways.getJSONArray("cameraPadding")
        assertEquals(sideways.getInt("viewportWidth")*.18,pad.getDouble(0),2.0)
        assertEquals(sideways.getInt("viewportHeight")*.38,pad.getDouble(1),2.0)
        assertEquals(0.0,pad.getDouble(3),1.0)
        val cursorY=sideways.getDouble("cursorScreenY")
        val viewportH=sideways.getInt("viewportHeight").toDouble()
        assertTrue("heading-up landscape cursor should be lower, showing the road ahead",
            cursorY in viewportH*.62..viewportH*.76)
        onMain(s) { a ->
            val bottomField=MainActivity::class.java.getDeclaredField("bottom")
                .apply{isAccessible=true}
            val guidanceField=MainActivity::class.java.getDeclaredField("guidance")
                .apply{isAccessible=true}
            val bottom=bottomField.get(a) as android.view.View
            val guidance=guidanceField.get(a) as android.view.View
            assertTrue("HUD must be visible in landscape",bottom.visibility==android.view.View.VISIBLE)
            assertTrue("guidance and HUD must not overlap",
                guidance.bottom + 8*a.resources.displayMetrics.density < bottom.top)
            val cursor=map(a).debugCursorScreenCenter()!!
            val root=android.graphics.PointF(cursor.x,cursor.y)
            val pos=IntArray(2);bottom.getLocationOnScreen(pos)
            assertFalse("cursor cannot be covered by landscape HUD",
                root.x in pos[0].toFloat()..(pos[0]+bottom.width).toFloat() &&
                root.y in pos[1].toFloat()..(pos[1]+bottom.height).toFloat())
        }
        capture(s,"parked-landscape-no-reprojection")
        // Regression: Overview for a long north/south route in a short/wide
        // viewport must fit the full route in the map area RIGHT of the HUD.
        // The landscape HUD is left-aligned, NOT a bottom-sheet overlay.
        onMain(s) { map(it).overview() }
        await("landscape Overview refits after orientation",12) {
            val frame=snapshot(s)
            frame.optString("cameraMode")=="OVERVIEW" &&
                !frame.optBoolean("cameraPending",true)
        }
        val overview=snapshot(s)
        val overviewInsets=overview.getJSONArray("cameraPadding")
        val overviewHeight=overview.getInt("viewportHeight")
        val usable=overviewHeight-overviewInsets.getDouble(1)-
            overviewInsets.getDouble(3)
        assertTrue("Overview must use most of the landscape map height, not "+
            "reserve portrait bottom-sheet space: $overview",
            usable>=overviewHeight*0.64)
        assertEquals("all remaining route points must be inside Overview",
            0,overview.getInt("remainingOutsideFraming"))
        capture(s,"landscape-overview-full-height")
        onMain(s) { map(it).recenter() }
        onMain(s) {
            it.requestedOrientation=android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
        }
        await("portrait viewport restored",20) {
            val f=snapshot(s);f.getInt("viewportHeight")>f.getInt("viewportWidth")
        }
        SystemClock.sleep(500)
        val portrait=snapshot(s)
        assertEquals(gpsTime,portrait.getDouble("fixTime"),0.0)
        assertTrue("returning to portrait cannot create movement",
            distance(anchor,Coordinate(portrait.getDouble("renderLat"),
                portrait.getDouble("renderLon")))<1.0)
        capture(s,"parked-portrait-no-reprojection")
        // Changing Activity.requestedOrientation was ONLY a test gesture.
        // Restore the user's original orientation policy before doing any
        // touch-injection tests; leaving portrait permanently locked can
        // change Android input-coordinate transformation on the emulator.
        onMain(s) { it.requestedOrientation=previousOrientation }
        await("restore original portrait orientation policy",20) {
            val f=snapshot(s);f.getInt("viewportHeight")>f.getInt("viewportWidth")
        }
        onMain(s) { a ->
            assertEquals("orientation policy must be restored after gesture",
                previousOrientation,a.requestedOrientation)
            assertSame("restoring orientation must retain Activity",
                originalActivity,a)
        }
        // Exercise a REAL injected touch, not View.performClick. The control
        // itself must survive rotation and have a visible on-screen hit rect.
        onMain(s) { a ->
            val target=control(a,"Show GPS diagnostics")
            assertSame("the control must survive the full orientation round-trip",
                persistentDiagnostics,target)
            val rect=android.graphics.Rect()
            assertTrue("GPS button has no visible touch target",
                target.isShown && target.isEnabled && target.getGlobalVisibleRect(rect))
            assertTrue("GPS button must have a tappable target",rect.width()>0&&rect.height()>0)
        }
        tap(s,"Show GPS diagnostics")
        await("GPS overlay becomes visible after a real screen tap",5) {
            model!!.diagnosticsEnabled
        }
        tap(s,"Hide GPS diagnostics")
        await("GPS overlay can be hidden with a real screen tap",5) {
            !model!!.diagnosticsEnabled
        }
    }

    /**
     * Dedicated camera diagnosis using the REAL Portugal C++ routing graph.
     * Unlike cameraSmoke (largely straight line and stale GPS during UI
     * gestures), keep injecting fresh 1Hz GPS through both the roundabout
     * around 455m and a separate 37-degree bend around 810m.
     *
     * This intentionally DOES NOT modify heading filters or camera behaviour.
     * Frame-level telemetry is analyzed externally to compare target-heading
     * age, the actual map rotation, and the route tangent at displayed progress.
     */
    private fun curveHeadingStudy(s:ActivityScenario<MainActivity>,route:JSONObject) {
        val p=points(route)
        val length=(1 until p.size).sumOf { distance(p[it-1],p[it]) }
        assertTrue("Portugal camera test route must include curved section",length>=980.0)
        File(output,"curve-route.json").writeText(route.toString(2))
        val speed=12.0
        var travelled=0.0
        var ticks=0
        phase="curve-replay"
        while (travelled<=936.0 && ticks<85 && model!!.updates.value.navigating) {
            val loc=at(p,travelled)
            val before=at(p,(travelled-3.0).coerceAtLeast(0.0))
            val after=at(p,(travelled+6.0).coerceAtMost(length))
            val trueHeading=bearing(before,after)
            fix(loc,speed,trueHeading,5.0,5.0,truthHeading=trueHeading)
            SystemClock.sleep(1020)
            travelled+=speed
            ticks++
        }
        assertTrue("fresh 1Hz curved-road replay must cover the second bend, not only the straight",
            ticks>=78)
        assertTrue("curve study must not silently finish navigation",
            model!!.updates.value.navigating)
        val lastFrame=snapshot(s)
        assertTrue("camera must stay in heading-up follow during study",
            lastFrame.optBoolean("follow") && lastFrame.optBoolean("headingUp"))
        File(output,"curve-study-end.json").writeText(lastFrame.toString(2))
    }

    private fun cameraSmoke(s:ActivityScenario<MainActivity>,route:JSONObject) {
        phase="camera-smoke"
        val path=points(route)
        var along=0.0
        fun movingFix(accuracy:Double=5.0) {
            along+=8.0;val p=at(path,along)
            fix(p,8.0,bearing(p,at(path,along+3)),accuracy,8.0)
        }
        repeat(3){movingFix();SystemClock.sleep(1020)}
        // Navigation summary controls must remain the same Android View across
        // live GPS updates; otherwise an in-flight real touch can disappear.
        var overviewControl: android.view.View? = null
        fun visibleOverview(a: MainActivity): android.view.View? {
            fun search(v: android.view.View): android.view.View? {
                if(v.contentDescription == "Overview")return v
                if(v is android.view.ViewGroup)for(i in 0 until v.childCount)
                    search(v.getChildAt(i))?.let{return it}
                return null
            }
            return search(a.window.decorView)
        }
        onMain(s) { overviewControl=checkNotNull(visibleOverview(it)) }
        repeat(2){movingFix();SystemClock.sleep(1020)}
        onMain(s) { a ->
            assertSame("GPS updates must not detach or replace Overview control",
                overviewControl, visibleOverview(a))
            assertTrue("Overview must be clickable",overviewControl!!.isClickable)
        }
        tap(s,"Overview") { movingFix();SystemClock.sleep(250) }
        assertMode(s,"OVERVIEW");capture(s,"camera-overview-first-tap")
        // The old fit initially passed, then a cursor correction escaped the
        // exact-fit boundary ~250 ms later. Check the settled frame too.
        SystemClock.sleep(650)
        assertEquals("Overview must retain room for cursor corrections",0,
            snapshot(s).getInt("remainingOutsideFraming"))
        val overview=snapshot(s)
        repeat(3){movingFix();SystemClock.sleep(1020)}
        assertSameCamera(overview,snapshot(s))
        assertEquals("Overview framing must survive GPS updates",0,
            snapshot(s).getInt("remainingOutsideFraming"))
        val before=snapshot(s).getDouble("fixTime")
        tap(s,"Recenter on my location")
        assertMode(s,"FOLLOWING")
        assertEquals(before,snapshot(s).getDouble("fixTime"),0.0)
        capture(s,"camera-recenter-no-new-fix")
        repeat(3) {
            tap(s,"Overview");assertMode(s,"OVERVIEW")
            tap(s,"Recenter on my location");assertMode(s,"FOLLOWING")
        }
        // Navigation diagnostics must be reachable while normal controls/menu
        // are hidden; switching telemetry must not restart active guidance.
        val activeBefore=model!!.updates.value.route
        tap(s,"Show GPS diagnostics")
        assertTrue("GPS overlay toggle stays available during live navigation",
            model!!.diagnosticsEnabled)
        assertTrue(model!!.updates.value.navigating)
        assertSame(activeBefore,model!!.updates.value.route)
        tap(s,"Hide GPS diagnostics")
        assertFalse(model!!.diagnosticsEnabled)
        // Compass changes must leave the camera at its current angle on
        // the first render. The navigation clock then eases the new bearing.
        onMain(s) { a ->
            val before=map(a).debugSnapshot().getDouble("mapBearing")
            if (map(a).headingUp) {
                map(a).compass()
                val after=map(a).debugSnapshot().getDouble("mapBearing")
                assertTrue("compass toggle caused an instantaneous camera snap",
                    AtlasHeading.angleDifference(before,after)<1.0)
            }
        }
        SystemClock.sleep(1800)
        assertTrue("north-up should settle under the single navigation clock",
            AtlasHeading.angleDifference(0.0,snapshot(s).getDouble("mapBearing"))<4.0)
        onMain(s) { map(it).compass() }
        fun style(source:String,visual:String,next:(MainActivity)->Unit) {
            onMain(s) { a ->
                model!!.mapSourceMode=source;model!!.mapVisualStyle=visual
                map(a).sourceMode=source;map(a).visualStyle=visual
                map(a).render(model!!.updates.value)
                next(a)
            }
            await("style/source reload must complete",45){!snapshot(s).optBoolean("styleLoading",true)}
        }
        tap(s,"Overview");assertMode(s,"OVERVIEW")
        style(MapSourcePolicy.ONLINE,MapVisualStyle.SATELLITE) { }
        assertMode(s,"OVERVIEW");capture(s,"camera-overview-satellite")
        tap(s,"Recenter on my location");assertMode(s,"FOLLOWING")
        // Request Overview while a new style is being installed.
        style(MapSourcePolicy.ONLINE,MapVisualStyle.HYBRID) { map(it).overview() }
        assertMode(s,"OVERVIEW");capture(s,"camera-overview-during-hybrid-load")
        // Latest request wins even when two earlier requests were pending.
        style(MapSourcePolicy.OFFLINE,MapVisualStyle.STREETS) {
            map(it).overview();map(it).recenter();map(it).overview();map(it).recenter()
        }
        assertMode(s,"FOLLOWING");capture(s,"camera-recenter-during-offline-load")
        pan(s);assertMode(s,"FREE")
        val free=snapshot(s)
        repeat(3){movingFix(35.0);SystemClock.sleep(1020)}
        assertSameCamera(free,snapshot(s))
        style(MapSourcePolicy.ONLINE,MapVisualStyle.HYBRID) { }
        assertMode(s,"FREE");assertSameCamera(free,snapshot(s))
        style(MapSourcePolicy.OFFLINE,MapVisualStyle.STREETS) { map(it).recenter() }
        assertMode(s,"FOLLOWING")
        manualZoom(s);assertMode(s,"FREE")
        tap(s,"Recenter on my location");assertMode(s,"FOLLOWING")
        movingFix(60.0);SystemClock.sleep(1020)
        tap(s,"Overview");assertMode(s,"OVERVIEW")
        tap(s,"Recenter on my location");assertMode(s,"FOLLOWING")
        capture(s,"camera-degraded-recenter")
        // A real background Service keeps updating GPS while the Activity's
        // Choreographer is paused. On return we must show the LATEST fix,
        // never replay the accumulated distance through interpolation.
        phase="background-foreground-catchup"
        val oldCursor=snapshot(s)
        val backgroundStartFix=checkNotNull(model!!.updates.value.fix)
        s.moveToState(Lifecycle.State.CREATED)
        repeat(7) {
            movingFix()
            SystemClock.sleep(1020)
        }
        val latest=model!!.updates.value.fix!!
        // A predicted/map-matched cursor may be ahead of the last real fix.
        // Validate background service delivery using real GPS observations,
        // not by subtracting a visual prediction from a raw position.
        val backgroundDistance=distance(backgroundStartFix.point,latest.point)
        assertTrue("background service must deliver consecutive real fixes: " +
            "delta=${backgroundDistance}m start=${backgroundStartFix.time} latest=${latest.time}",
            latest.time>backgroundStartFix.time+3.0 && backgroundDistance>35.0)
        await("background JNI guidance must catch up",10) {
            model!!.updates.value.guidance?.optDouble("gpsFixTime",-1.0)==latest.time
        }
        s.moveToState(Lifecycle.State.RESUMED);attach(s)
        // The foreground camera and marker must immediately catch up to the
        // LAST CONFIRMED GPS fix. Do not compare them with mutable guidance:
        // RouteGapPrediction keeps advancing that estimated position when the
        // replay intentionally stops delivering real GPS fixes.
        val lastConfirmedFix = latest.point
        val tolerance = max(12.0, latest.accuracy * 1.5)
        try {
            await("resume must snap to the latest confirmed GPS fix, not replay older frames",3) {
                val frame=snapshot(s)
                frame.optString("cameraMode")=="FOLLOWING" &&
                    frame.optDouble("fixTime",Double.NaN)==latest.time &&
                    frame.has("renderLat") && frame.has("renderLon") &&
                    frame.has("cameraLat") && frame.has("cameraLon") &&
                    distance(Coordinate(frame.getDouble("renderLat"),frame.getDouble("renderLon")),
                        lastConfirmedFix)<tolerance &&
                    distance(Coordinate(frame.getDouble("cameraLat"),frame.getDouble("cameraLon")),
                        lastConfirmedFix)<tolerance
            }
        } catch(failure:AssertionError) {
            capture(s,"camera-background-catchup-failed")
            throw AssertionError("${failure.message}; expectedFix=${lastConfirmedFix}; camera=${snapshot(s)}",failure)
        }
        capture(s,"camera-background-caught-up")
        // When GPS stops after returning to the Activity, RouteGapPrediction
        // may keep emitting reduced guidance for its tunnel horizon. That
        // must NOT drag the foreground cursor away from its last fix.
        phase="background-foreground-prediction-suppression"
        SystemClock.sleep(10_100)
        val held=snapshot(s)
        assertTrue("old GPS prediction must not advance the resumed cursor",distance(
            Coordinate(held.getDouble("renderLat"),held.getDouble("renderLon")),
            lastConfirmedFix)<15.0)
        // A genuinely NEW fix releases the hold and jumps to that location;
        // it must not draw the diagonal path between old and new positions.
        // Exercise the existing short-horizon policy explicitly. Accuracy 5m
        // plus confirmed motion selects the separate 60s/1500m strong-blackout
        // policy, so a 9s assertion on that fixture was timing-dependent.
        // Keep the 9s/110m bounds below unchanged; production GPS is unchanged.
        movingFix(20.0)
        // Observe the FIRST real rendered frame for the new fix, before JNI
        // pairing or screenshots introduce unrelated latency. On the previous
        // emulator run the cursor was 0.11 m from this GPS fix at 0.08 s;
        // waiting for JNI first meant our 5-second assertion ran only AFTER
        // the legitimate 8 m/s tunnel predictor had already advanced >20 m.
        // The old held cursor is ~8 m behind this next fix, so a 3 m gate
        // still detects a stale foreground position and any path replay.
        await("first rendered frame of the new foreground GPS fix must catch up immediately",5) {
            val observed = synchronized(frames) { frames.takeLast(180).toList() }
            observed.any { value ->
                val frame=JSONObject(value)
                val fixAge=frame.optDouble("fixAgeSeconds",Double.POSITIVE_INFINITY)
                val renderLat=frame.optDouble("renderLat",Double.NaN)
                val renderLon=frame.optDouble("renderLon",Double.NaN)
                frame.optDouble("fixTime",Double.NaN)>latest.time &&
                    fixAge in 0.0..1.0 &&
                    renderLat.isFinite() && renderLon.isFinite() &&
                    !frame.optDouble("predictedAt",Double.NaN).isFinite() &&
                    distance(Coordinate(renderLat,renderLon),
                        Coordinate(frame.getDouble("gpsLat"),frame.getDouble("gpsLon")))<3.0
            }
        }
        await("GPS processing resumes after foreground hold",10) {
            val current=model!!.updates.value.fix
            current != null && current.time>latest.time &&
                model!!.updates.value.guidance?.optDouble("gpsFixTime",-1.0)==current.time
        }
        val reacquired=model!!.updates.value.fix!!
        assertTrue("foreground fixture must exercise the weak-signal 9s branch",reacquired.accuracy>18.0)
        capture(s,"camera-foreground-new-fix")
        // The assertion ABOVE validated that a newly confirmed fix was shown
        // immediately. capture() can take several seconds for screenshot/Surface
        // composition. During that gap, the intentional route-constrained
        // tunnel predictor may advance up to nine seconds along the route.
        // Do not mistake that forward dead-reckoning for old background frames:
        // verify the prediction is bounded by the ACTUAL age of the fix, and
        // that the FOLLOWING camera remains attached to the rendered cursor.
        val settled=snapshot(s)
        val cursor=Coordinate(settled.getDouble("renderLat"),settled.getDouble("renderLon"))
        val camera=Coordinate(settled.getDouble("cameraLat"),settled.getDouble("cameraLon"))
        val fixAge=(settled.getDouble("time")-reacquired.time).coerceAtLeast(0.0)
        val observedAdvance=distance(cursor,reacquired.point)
        val predicted=settled.optString("guidance")=="reduced" &&
            settled.optDouble("predictedAt",Double.NaN).isFinite()
        val allowed=if(predicted) {
            // RouteGapPrediction is capped at 9 seconds, 110m and 25m/s.
            min(110.0,fixAge.coerceAtMost(9.0)*reacquired.speed.coerceIn(0.0,25.0))+15.0
        } else 20.0
        assertTrue("resumed cursor exceeds bounded prediction: gap=$observedAdvance allowed=$allowed; frame=$settled",
            observedAdvance <= allowed)
        assertTrue("FOLLOWING camera must stay with live cursor after replay: frame=$settled",
            distance(camera,cursor)<15.0)
        tap(s,"Overview");s.recreate();attach(s)
        assertMode(s,"OVERVIEW");capture(s,"camera-overview-recreated")
        tap(s,"Recenter on my location");assertMode(s,"FOLLOWING")
    }
    private fun exportEvidence() {
        if(android.os.Build.VERSION.SDK_INT<29) {
            throw IllegalStateException("GPS replay export requires API 29+ (CI uses 35)")
        }
        val resolver=context.contentResolver
        for(file in output.listFiles().orEmpty().filter { it.isFile }) {
            val values=android.content.ContentValues().apply {
                put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME,file.name)
                put(android.provider.MediaStore.MediaColumns.MIME_TYPE,
                    if(file.extension=="png")"image/png" else "application/octet-stream")
                put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH,"Download/$evidenceDirectory/metrics")
                put(android.provider.MediaStore.MediaColumns.IS_PENDING,1)
            }
            val uri=checkNotNull(resolver.insert(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI,values))
            checkNotNull(resolver.openOutputStream(uri)).use { target ->
                file.inputStream().use { it.copyTo(target) }
            }
            values.clear();values.put(android.provider.MediaStore.MediaColumns.IS_PENDING,0)
            check(resolver.update(uri,values,null,null)==1)
        }
    }
    /** Controlled MapLibre comparison of camera targets on the real offline
     * A5 map. This is a visual policy check, not a 10 km GPS/routing replay.
     * Navigation has ended, so FREE mode owns these comparison frames.
     */
    private fun cruiseCameraVisualReview(s: ActivityScenario<MainActivity>) {
        val cruise=NavigationCameraFraming.target(false,110.0/3.6,10_000.0)
        val exit=NavigationCameraFraming.target(false,110.0/3.6,150.0)
        val before=NavigationCameraFraming.Target(16.007142857,60.0)
        val previousCruise=NavigationCameraFraming.Target(15.2,cruise.tilt)
        val intermediate=NavigationCameraFraming.Target(14.8,cruise.tilt)
        for((name,target) in listOf("before" to before,"reference-15-2" to previousCruise,"intermediate-14-8" to intermediate,"after" to cruise,"exit" to exit)) {
            val rendered=java.util.concurrent.CountDownLatch(1)
            val listener=org.maplibre.android.maps.MapView.OnDidFinishRenderingFrameListener { _,_,_ ->
                rendered.countDown()
            }
            onMain(s) { activity ->
                val atlas=map(activity)
                atlas.view.addOnDidFinishRenderingFrameListener(listener)
                atlas.follow=false
                val field=AtlasMap::class.java.getDeclaredField("map").apply { isAccessible=true }
                val ready=field.get(atlas) as org.maplibre.android.maps.MapLibreMap
                ready.moveCamera(org.maplibre.android.camera.CameraUpdateFactory.newCameraPosition(
                    org.maplibre.android.camera.CameraPosition.Builder()
                        .target(org.maplibre.android.geometry.LatLng(38.70788,-9.33178))
                        .zoom(target.zoom).tilt(target.tilt).bearing(94.0)
                        .padding(0.0,0.0,0.0,0.0).build()))
            }
            try {
                assertTrue("MapLibre must render a frame for the actual cruise view: $name",
                    rendered.await(25,java.util.concurrent.TimeUnit.SECONDS))
                await("Offline map tiles must be visible before comparison: $name",20) {
                    var visible=false
                    onMain(s) { a ->
                        val atlas=map(a)
                        val field=AtlasMap::class.java.getDeclaredField("map").apply{isAccessible=true}
                        val native=field.get(atlas) as org.maplibre.android.maps.MapLibreMap
                        visible=native.queryRenderedFeatures(android.graphics.RectF(
                            0f,0f,atlas.view.width.toFloat(),atlas.view.height.toFloat())).isNotEmpty()
                    }
                    visible
                }
            } finally { onMain(s) { map(it).view.removeOnDidFinishRenderingFrameListener(listener) } }
            val actual=snapshot(s)
            assertEquals(target.zoom,actual.getDouble("mapZoom"),0.02)
            assertEquals(target.tilt,actual.getDouble("mapTilt"),0.05)
            assertEquals("FREE",actual.getString("cameraMode"))
            capture(s,"camera-cruise-$name")
        }
    }
    @Test fun artifactExportProbe() {
        output.listFiles()?.forEach { it.delete() }
        File(output,"export-probe.txt").writeText("ATLAS_EXPORT_PROBE")
        exportEvidence()
    }
    /** Real installed Portugal graph, production JNI pricing, then the actual
     * route preview. The fixture contains graph-node endpoints, not fake routes. */
    @Test fun a5MainlineTollsThroughJniAndMapLibrePreview() {
        output.listFiles()?.forEach { it.delete() }
        val cases=listOf("a5-mainline-cases.csv","a28-mainline-cases.csv","a16-mainline-cases.csv","a1-ticket-cases.csv","a1-network-cases.csv","issue-2-approach-cases.csv","a5-access-cases.csv","a9-network-cases.csv","ascendi-national-fixed-cases.csv","a41-mainline-cases.csv").flatMap { name ->
            instrumentation.context.assets.open("tolls/$name")
                .bufferedReader().use { it.readLines() }.drop(1).filter { it.isNotBlank() }
                .map { it.split(';').also { row -> require(row.size==8) } }
        }
        assertTrue("All original cases and 234 A1 station/network scenarios are required",cases.size>=560)
        val appModel=(context.applicationContext as AtlasApplication).model
        val results=JSONArray()
        val unavailableResults=JSONArray()
        var previewCase:List<String>?=null
        val oldClass=appModel.vehicleClass
        val oldSource=appModel.mapSourceMode
        try {
            verifyIkeaLouresRoutingPricingParity()
            verifyElvasTerminalAccessQuote()
            NativeCore().use { core ->
                val directory=appModel.regions.graph(Coordinate(38.7215,-9.147),Coordinate(38.728,-9.152))
                assertTrue("Real Portugal graph must be installed",File(directory,"nodes.bin").isFile)
                core.graph(directory.path)
                core.tariffs("Portugal",TollTableAssets.read(context,"Portugal"))
                val fixedCsv=TollTableAssets.repository(context,TollCatalogKind.FIXED_CROSSING).load("Portugal")!!.csv
                core.fixedTariffs("Portugal",fixedCsv)
                core.entryExitTariffs("Portugal",TollTableAssets.repository(context,TollCatalogKind.ENTRY_EXIT).load("Portugal")!!.csv)
                for(row in cases) {
                    val caseBegan=SystemClock.elapsedRealtime()
                    Log.i("ATLAS_GPS_REPLAY","ATLAS_TOLL_CASE_START id=${row[0]} timeMs=$caseBegan")
                    core.tollBindings("Portugal",directory.path,null)
                    val from=Coordinate(row[1].toDouble(),row[2].toDouble())
                    val to=Coordinate(row[3].toDouble(),row[4].toDouble())
                    val before=JSONObject(core.route(from,to,false,false,0.0,row[5].toInt()))
                    val input=TollBindingAssets.loadForRoute(context,"Portugal",directory,before)
                    if(row==cases.first() && input!=null) {
                        val changed=input.actualHashes.copyOf()
                        changed[0]=if(changed[0]=="0".repeat(64))"1".repeat(64) else "0".repeat(64)
                        assertFalse("Another graph identity must be rejected by JNI",
                            core.tollBindings("Portugal",directory.path,input.copy(actualHashes=changed)))
                        assertNotEquals("exact",JSONObject(core.priceCurrentRoute()).getString("tollPricing"))
                        assertFalse("Another routing country must not reuse the Portuguese proof",
                            core.tollBindings("Elsewhere",directory.path,input))
                    }
                    val accepted=core.tollBindings("Portugal",directory.path,input)
                    val after=if(accepted)JSONObject(core.priceCurrentRoute()) else before
                    for(field in listOf("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds","visualProtectedPoints"))
                        assertEquals("Pricing must preserve authoritative navigation: ${row[0]} / $field",
                            before.opt(field)?.toString(),after.opt(field)?.toString())
                    if(row[6]=="exact") {
                        assertTrue("Real route requires graph-bound crossing evidence: ${row[0]}",accepted)
                        assertEquals(row[0],"exact",after.getString("tollPricing"))
                        assertEquals(row[0],row[7].toDouble(),after.getDouble("tollAmount"),1e-9)
                        if(row[0].startsWith("a41-")) {
                            val parts = row[0].split('-')
                            val stations = when {
                                parts[1] == "gate" -> listOf(parts[2].toInt())
                                parts[2] == "east" -> (3..9).toList()
                                else -> (9 downTo 3).toList()
                            }
                            val charges = after.getJSONArray("tollRoads")
                            val ids = (0 until charges.length()).map { charges.getJSONObject(it).getString("chargeId") }
                            assertEquals(stations.map { "ascendi:grande-porto:${it.toString().padStart(2,'0')}" }, ids)
                            assertEquals(row[7].toDouble() == 0.0, after.getBoolean("tollFreeVerified"))
                        } else if(row[0].startsWith("a5-oeiras-ii-")) {
                            val free = row[7].toDouble() == 0.0
                            val charges = after.getJSONArray("tollRoads")
                            assertEquals(free, after.getBoolean("tollFreeVerified"))
                            assertEquals(if(free) 0 else 1, charges.length())
                            if(!free) assertEquals("brisa:0505", charges.getJSONObject(0).getString("chargeId"))
                        } else if(row[7].toDouble()>0) {
                            val charges=after.getJSONArray("tollRoads")
                            if(row[0].startsWith("a28-")) {
                                assertEquals(if(row[0].startsWith("a28-both-"))2 else 1,charges.length())
                                for(i in 0 until charges.length())
                                    assertTrue(charges.getJSONObject(i).getString("chargeId").startsWith("vialivre:a28:"))
                            } else if(row[0].startsWith("a9-") || row[0].startsWith("a16-a9-")) {
                                assertTrue("The real A9 itinerary must contain its reviewed network charge",
                                    (0 until charges.length()).any { charges.getJSONObject(it).getString("chargeId").startsWith("pt-a9-linear:") })
                                assertTrue("A9 labels must describe the road, not a provider identifier",
                                    (0 until charges.length()).any { charges.getJSONObject(it).optString("road")=="A9 / CREL" })
                                if(row[0].startsWith("a16-a9-"))
                                    assertEquals("The separate Idanha facility is charged exactly once",1,
                                        (0 until charges.length()).count { charges.getJSONObject(it).getString("chargeId")=="ascendi:grande-lisboa:01" })
                            } else if(row[0].startsWith("a29-corridor-")) {
                                assertEquals(4,charges.length())
                                assertTrue("The full A29 trip must connect all four facilities",after.getDouble("distanceMeters")>39000)
                                val ids=if(row[0].contains("-south-"))listOf(7,6,5,4) else listOf(4,5,6,7)
                                ids.forEachIndexed { i,id -> assertEquals("ascendi:costa-de-prata:0$id",charges.getJSONObject(i).getString("chargeId")) }
                            } else if(row[0].startsWith("national-ascendi-")) {
                                assertEquals(1,charges.length())
                                val parts=row[0].removePrefix("national-").substringBefore("-edge-").split('-')
                                val expected="ascendi:${parts.drop(1).dropLast(1).joinToString("-")}:${parts.last()}"
                                assertEquals("The graph route must cross its reviewed national facility",expected,
                                    charges.getJSONObject(0).getString("chargeId"))
                            } else if(row[0].startsWith("a16-")) {
                                assertEquals(1,charges.length())
                                assertTrue(charges.getJSONObject(0).getString("chargeId").startsWith("ascendi:grande-lisboa:"))
                                if(row[0].startsWith("a16-unflagged-")) {
                                    assertFalse("The graph fixture must reproduce the stale untolled flag",before.getBoolean("hasTolls"))
                                    assertEquals(0.0,before.getDouble("tolledMeters"),1e-9)
                                    assertTrue("A proven paid crossing cannot be presented as free",after.getBoolean("hasTolls"))
                                    assertEquals("ascendi:grande-lisboa:03",charges.getJSONObject(0).getString("chargeId"))
                                }
                            } else if(row[0].startsWith("a5-oeiras-i-") || row[0].startsWith("a5-carcavelos-i-")) {
                                assertEquals(1,charges.length())
                                assertEquals(if(row[0].startsWith("a5-oeiras-i-"))"brisa:0504" else "brisa:0502",
                                    charges.getJSONObject(0).getString("chargeId"))
                            } else if(row[0].startsWith("a1-")) {
                                val parts=row[0].split('-')
                                val network=row[0].startsWith("a1-network-")
                                val entry=if(network) parts[2] else "0117"
                                val exit=if(network) parts[3] else "0122"
                                // Match the two ordered journeys in verify-real-toll-matrix.py.
                                val expected=if(entry=="0118" && exit in setOf("0134","0112","0113","0114","0115","0116","0117"))
                                    listOf("brisa-published:0118:0119","brisa-published:0119:$exit")
                                else listOf("brisa-published:$entry:$exit")
                                val ids=(0 until charges.length()).map { charges.getJSONObject(it).getString("chargeId") }
                                assertEquals(row[0],expected,ids)
                                for(i in 0 until charges.length()) {
                                    val charge=charges.getJSONObject(i)
                                    assertTrue(row[0],charge.getString("entryName").isNotBlank())
                                    assertTrue(row[0],charge.getString("exitName").isNotBlank())
                                    assertEquals(row[0],charge.getString("entryName")+" → "+charge.getString("exitName"),charge.getString("name"))
                                }
                                assertTrue(after.getBoolean("tollFreeVerified").not())
                            } else {
                                assertEquals("One physical plaza, independent of lane",1,charges.length())
                                assertEquals("brisa:0501",charges.getJSONObject(0).getString("chargeId"))
                                assertEquals("Carcavelos PV",charges.getJSONObject(0).getString("name"))
                                if(row[5]=="1" && (previewCase==null || row[0]=="ikea-loures-2645-575-south-class-1"))previewCase=row
                            }
                        }
                    } else if(row[6]=="none") {
                        // This Boolean validates the graph evidence, not a
                        // charge. Valid reviewed free geometry must load too.
                        assertTrue("Reviewed free traversal evidence must validate",accepted)
                        assertEquals("none",after.getString("tollPricing"))
                        assertEquals(0.0,after.getDouble("tollAmount"),1e-9)
                        assertEquals(0.0,after.getDouble("tolledMeters"),1e-9)
                        assertFalse("Valid evidence must not invent a toll",after.getBoolean("hasTolls"))
                    } else {
                        assertTrue("The graph proof loads independently of route completeness",accepted)
                        assertNotEquals("exact",after.getString("tollPricing"))
                        assertNotEquals("complete",after.getString("tollEvidenceStatus"))
                        if(row[6]=="incomplete") {
                            assertEquals("unreviewed_edge",after.getString("tollPricingReason"))
                            assertTrue("Known A1 source gaps cannot be shown as a free trip",
                                after.isNull("tollAmount") || after.getDouble("tollAmount")>0)
                        }
                        if(row[0].startsWith("a16-a9-missing-") || row[0].startsWith("a9-start-inside-")) {
                            assertEquals("unavailable",after.getString("tollPricing"))
                            assertTrue("An unobserved physical entry must not become zero or a partial price",after.isNull("tollAmount"))
                            assertEquals(if(row[0].startsWith("a16-a9-"))"missing_access_crossing" else "missing_mapping",
                                after.getString("tollPricingReason"))
                        }
                    }
                    if(row==cases.first() && input!=null) {
                        // Rejecting evidence after a successful quote must also
                        // invalidate cached/saved confirmations, not only the
                        // initial unpriced route tested above.
                        core.remember(3)
                        val badHashes=input.actualHashes.copyOf()
                        badHashes[0]=if(badHashes[0]=="0".repeat(64))"1".repeat(64) else "0".repeat(64)
                        assertFalse(core.tollBindings("Portugal",directory.path,input.copy(actualHashes=badHashes)))
                        fun rejectedQuote() {
                            val rejected=JSONObject(core.priceCurrentRoute())
                            assertNotEquals("Rejected graph cannot retain exact pricing","exact",rejected.getString("tollPricing"))
                            assertTrue("Rejected graph cannot retain a monetary total",rejected.isNull("tollAmount"))
                            assertEquals("graph_hash",rejected.getString("tollPricingReason"))
                            for(field in listOf("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds","visualProtectedPoints"))
                                assertEquals("Invalidating financial evidence changed navigation: $field",
                                    after.opt(field)?.toString(),rejected.opt(field)?.toString())
                        }
                        rejectedQuote();core.activate(3);rejectedQuote()
                        assertTrue(core.tollBindings("Portugal",directory.path,input))
                        val restored=JSONObject(core.priceCurrentRoute())
                        assertEquals("exact",restored.getString("tollPricing"))
                        assertEquals(after.getDouble("tollAmount"),restored.getDouble("tollAmount"),1e-9)
                    }
                    val caseMillis=SystemClock.elapsedRealtime()-caseBegan
                    Log.i("ATLAS_GPS_REPLAY","ATLAS_TOLL_CASE_END id=${row[0]} elapsedMs=$caseMillis pricing=${after.optString("tollPricing")}")
                    results.put(JSONObject().put("id",row[0]).put("elapsedMs",caseMillis)
                        .put("before",before).put("after",after))
                    // Bound checkpoint I/O as station-pair coverage grows;
                    // the complete array is always written after the loop.
                    if(results.length()%25==0)
                        File(output,"a5-native-quotes.json").writeText(results.toString(2))
                    if(row[0]=="a16-unflagged-ranholas-class-1") {
                        fun unavailableCase(id:String,csv:ByteArray,vehicle:Int) {
                            core.tollBindings("Portugal",directory.path,null)
                            core.fixedTariffs("Portugal",csv)
                            val raw=JSONObject(core.route(from,to,false,false,0.0,vehicle))
                            val evidence=TollBindingAssets.loadForRoute(context,"Portugal",directory,raw)
                            assertTrue("Known collection evidence must load despite the stale untolled flag",
                                core.tollBindings("Portugal",directory.path,evidence))
                            val unknown=JSONObject(core.priceCurrentRoute())
                            for(field in listOf("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds","visualProtectedPoints"))
                                assertEquals("Unknown pricing must preserve navigation: $id / $field",
                                    raw.opt(field)?.toString(),unknown.opt(field)?.toString())
                            assertTrue("Missing prices cannot hide a known collection point",unknown.getBoolean("hasTolls"))
                            assertEquals("unavailable",unknown.getString("tollPricing"))
                            assertTrue("Unknown amount must be null, not zero",unknown.isNull("tollAmount"))
                            unavailableResults.put(JSONObject().put("id",id).put("before",raw).put("after",unknown))
                            File(output,"unavailable-crossing-quotes.json").writeText(unavailableResults.toString(2))
                        }
                        val missing=fixedCsv.toString(Charsets.UTF_8).lineSequence()
                            .filterNot { it.startsWith("ascendi:grande-lisboa:03;") }
                            .joinToString("\n").toByteArray(Charsets.UTF_8)
                        unavailableCase("ranholas-missing-tariff",missing,1)
                        unavailableCase("ranholas-unsupported-class",fixedCsv,99)
                        core.fixedTariffs("Portugal",fixedCsv)
                    }
                }
            }
            File(output,"a5-native-quotes.json").writeText(results.toString(2))
            val row=checkNotNull(previewCase)
            ActivityScenario.launch(MainActivity::class.java).use { s ->
                attach(s)
                verifyRealRoutePlanner(s,appModel,row)
                val a1=cases.first { it[0]=="a1-coimbra-norte-fatima-class-1" }
                onMain(s) {
                    appModel.origin(Coordinate(a1[1].toDouble(),a1[2].toDouble()))
                    appModel.select(JSONObject().put("id","a1-ticket-proof").put("name","Fátima")
                        .put("lat",a1[3].toDouble()).put("lon",a1[4].toDouble()))
                    appModel.calculate(false)
                }
                await("Actual A1 ticket preview must finish",90) {
                    !appModel.updates.value.busy && appModel.updates.value.route?.optString("tollPricing")=="exact"
                }
                assertEquals(7.65,appModel.updates.value.route!!.getDouble("tollAmount"),1e-9)
                await("MapLibre must finish the A1 preview",45){!snapshot(s).optBoolean("styleLoading",true)}
                instrumentation.runOnMainSync { }
                File(output,"issue-2-a1-preview.json").writeText(appModel.updates.value.route!!.toString(2))
                capture(s,"issue-2-a1-ticket-preview")
                for((access,expected) in listOf("oeiras" to 0.40,"carcavelos" to 0.70)) {
                    val accessCase=cases.first { it[0]=="a5-$access-i-full-ikea-class-1" }
                    onMain(s) {
                        appModel.origin(Coordinate(accessCase[1].toDouble(),accessCase[2].toDouble()))
                        appModel.select(JSONObject().put("id","access-proof-$access").put("name","IKEA Loures")
                            .put("lat",accessCase[3].toDouble()).put("lon",accessCase[4].toDouble()))
                        appModel.calculate(false)
                    }
                    await("Actual $access access preview must finish",90) {
                        !appModel.updates.value.busy && appModel.updates.value.route?.optString("tollPricing")=="exact"
                    }
                    val accessRoute=appModel.updates.value.route!!
                    assertEquals(expected,accessRoute.getDouble("tollAmount"),1e-9)
                    assertTrue("The confirmed access must include the actual IKEA trip",accessRoute.getDouble("distanceMeters")>20000)
                    await("MapLibre must finish the access preview",45){!snapshot(s).optBoolean("styleLoading",true)}
                    instrumentation.runOnMainSync { }
                    File(output,"issue-2-$access-route.json").writeText(accessRoute.toString(2))
                    capture(s,"issue-2-$access-preview")
                }
                for((caseId,expected,destinationName) in listOf(
                    Triple("a16-a9-sacotes-ikea-class-1",2.80,"IKEA Loures"),
                    Triple("a9-queluz-pv-alverca-class-1",3.75,"Alverca"),
                    // This entire 89 km trip was incomplete before the
                    // graph-era Coimbra connector was independently recovered.
                    Triple("a1-network-0134-0117-class-1",8.25,"Coimbra Norte"))) {
                    val checked=cases.first { it[0]==caseId }
                    onMain(s) {
                        appModel.origin(Coordinate(checked[1].toDouble(),checked[2].toDouble()))
                        appModel.select(JSONObject().put("id",caseId).put("name",destinationName)
                            .put("lat",checked[3].toDouble()).put("lon",checked[4].toDouble()))
                        appModel.calculate(false)
                    }
                    await("Actual reviewed network preview must finish",90) {
                        !appModel.updates.value.busy && appModel.updates.value.route?.optString("tollPricing")=="exact"
                    }
                    val checkedRoute=appModel.updates.value.route!!
                    assertEquals(caseId,expected,checkedRoute.getDouble("tollAmount"),1e-9)
                    await("MapLibre must finish the reviewed network preview",45){!snapshot(s).optBoolean("styleLoading",true)}
                    instrumentation.runOnMainSync { }
                    val name=when {
                        caseId.startsWith("a1-network-") -> "issue-2-a1-historical"
                        destinationName=="Alverca" -> "issue-2-a9-alverca"
                        else -> "issue-2-a16-a9"
                    }
                    File(output,"$name-route.json").writeText(checkedRoute.toString(2))
                    capture(s,"$name-preview")
                }
            }
        } finally {
            instrumentation.runOnMainSync {
                stateObserver?.cancel();appModel.endNavigation();appModel.origin(null)
                appModel.vehicleClass=oldClass;appModel.mapSourceMode=oldSource
            }
            exportEvidence()
        }
    }
    /** Same real-graph planner assertion as the full toll matrix, without the 560-case loop. */
    @Test fun realRoutePlannerFocused() {
        output.listFiles()?.forEach { it.delete() }
        val appModel=(context.applicationContext as AtlasApplication).model
        val row=instrumentation.context.assets.open("tolls/a5-mainline-cases.csv")
            .bufferedReader().use { reader -> reader.readLines().first {
                it.startsWith("ikea-loures-2645-575-south-class-1;")
            }.split(';') }
        val oldClass=appModel.vehicleClass
        val oldSource=appModel.mapSourceMode
        try {
            ActivityScenario.launch(MainActivity::class.java).use { s ->
                attach(s)
                verifyRealRoutePlanner(s,appModel,row)
            }
            verifyElvasTerminalAccessQuote()
        } finally {
            instrumentation.runOnMainSync {
                stateObserver?.cancel();appModel.endNavigation();appModel.origin(null)
                appModel.vehicleClass=oldClass;appModel.mapSourceMode=oldSource
            }
            exportEvidence()
        }
    }

    /** Public road geometry from the graph audit, not a recorded user GPS fix. */
    private fun verifyElvasTerminalAccessQuote() {
        val appModel=(context.applicationContext as AtlasApplication).model
        val from=Coordinate(38.72248077392578,-9.412611961364746)
        val to=Coordinate(38.81741,-9.14814)
        val directory=appModel.regions.graph(from,to)
        NativeCore().use { core ->
            core.graph(directory.path)
            core.tariffs("Portugal",TollTableAssets.read(context,"Portugal"))
            core.fixedTariffs("Portugal",TollTableAssets.repository(context,TollCatalogKind.FIXED_CROSSING).load("Portugal")!!.csv)
            core.entryExitTariffs("Portugal",TollTableAssets.repository(context,TollCatalogKind.ENTRY_EXIT).load("Portugal")!!.csv)
            core.tollBindings("Portugal",directory.path,null)
            val before=JSONObject(core.route(from,to,false,false,0.0,1))
            val proof=TollBindingAssets.loadForRoute(context,"Portugal",directory,before)
            assertTrue("Real Elvas graph-bound mapping must load",core.tollBindings("Portugal",directory.path,proof))
            val after=JSONObject(core.priceCurrentRoute())
            File(output,"elvas-terminal-route-proof.json").writeText(JSONObject().put("before",before).put("after",after).toString(2))
            val edges=after.getJSONArray("edgeIndexes")
            assertTrue("Public fixture must traverse the reported directed edge",
                (0 until edges.length()).any { edges.getInt(it)==373662 })
            assertEquals("exact",after.optString("tollPricing"))
            assertEquals(0,after.getInt("tollUnreviewedEdges"))
            assertEquals(1.60,after.getDouble("tollAmount"),1e-9)
            val charges=after.getJSONArray("tollRoads")
            assertEquals(1,charges.length())
            assertEquals("brisa:0501",charges.getJSONObject(0).getString("chargeId"))
            for(field in listOf("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds"))
                assertEquals("Coverage must not alter navigation: $field",before.get(field).toString(),after.get(field).toString())
        }
    }

    private fun verifyRealRoutePlanner(s:ActivityScenario<MainActivity>,appModel:AtlasModel,row:List<String>) {
        onMain(s) {
            appModel.endNavigation();appModel.mode("drive");appModel.vehicleClass=1
            appModel.mapSourceMode=MapSourcePolicy.OFFLINE
            appModel.origin(Coordinate(row[1].toDouble(),row[2].toDouble()))
            appModel.select(JSONObject().put("id","toll-proof-destination").put("name","IKEA Loures")
                .put("lat",row[3].toDouble()).put("lon",row[4].toDouble()))
            appModel.calculate(false)
        }
        await("Actual A5 route preview must finish",90) {
            !appModel.updates.value.busy && appModel.updates.value.route?.optString("tollPricing")=="exact"
        }
        val route=appModel.updates.value.route!!
        assertEquals(1.60,route.getDouble("tollAmount"),1e-9)
        assertTrue("The preview must include the complete postal-code approach, not only a plaza crossing",
            route.getDouble("distanceMeters")>30000)
        assertFalse("This validates a route preview, not a GPS trip",appModel.updates.value.navigating)
        await("MapLibre must finish loading the route preview",45){!snapshot(s).optBoolean("styleLoading",true)}
        instrumentation.runOnMainSync { }
        onMain(s) { a ->
            fun expand(v:android.view.View):Boolean {
                if(v.isShown && v.contentDescription=="Expand route") { v.performClick(); return true }
                if(v is android.view.ViewGroup)for(i in 0 until v.childCount)if(expand(v.getChildAt(i)))return true
                return false
            }
            expand(a.window.decorView)
        }
        instrumentation.runOnMainSync { }
        var visibleText=""
        onMain(s) { a ->
            val allViews=mutableListOf<android.view.View>()
            fun collect(v:android.view.View) {
                allViews.add(v)
                if(v is android.view.ViewGroup)for(i in 0 until v.childCount)collect(v.getChildAt(i))
            }
            collect(a.window.decorView)
            val price=allViews.filterIsInstance<android.widget.TextView>()
                .first { it.text.toString()=="€ 1,60" }
            assertTrue("The same price card must retain its confirmation",
                allViews.any { it.tag=="route-option" && it.contentDescription?.contains("€ 1,60 · confirmed")==true })
            val planner=allViews.first { it.tag=="bounded-route-planner" }
            val plannerBounds=android.graphics.Rect()
            assertTrue(planner.getGlobalVisibleRect(plannerBounds))
            val windowBounds=android.graphics.Rect().also { a.window.decorView.getWindowVisibleDisplayFrame(it) }
            assertTrue("Expanded route comparison must preserve visible map above the planner",
                plannerBounds.top-windowBounds.top >= (48*a.resources.displayMetrics.density).toInt())
            val priceBounds=android.graphics.Rect()
            assertTrue("Confirmed price must be visible",price.getGlobalVisibleRect(priceBounds))
            val start=allViews.first { it.contentDescription=="View route" }
            val startBounds=android.graphics.Rect()
            assertTrue("Primary action must remain visible outside the scrolling options",start.getGlobalVisibleRect(startBounds))
            assertEquals("Primary action must not be clipped",start.height,startBounds.height())
            val mapActions=setOf("Recenter on my location","Full map","Switch to heading up","Switch to north up")
            allViews.filter { it.contentDescription?.toString() in mapActions ||
                it.contentDescription?.toString()?.startsWith("Map appearance:")==true }.forEach { control ->
                val bounds=android.graphics.Rect()
                if(control.isShown && control.getGlobalVisibleRect(bounds))assertFalse("Map action covers the route price",
                    android.graphics.Rect.intersects(priceBounds,bounds))
            }
            fun text(v:android.view.View):String = when(v) {
                is android.widget.TextView -> v.text.toString()
                is android.view.ViewGroup -> (0 until v.childCount).joinToString("\n") { text(v.getChildAt(it)) }
                else -> ""
            }
            visibleText=text(a.window.decorView)
        }
        assertTrue("Route preview must identify confirmed pricing: $visibleText",visibleText.contains("confirmed"))
        assertTrue("Expanded preview must expose the paid alternative",visibleText.contains("Alternative"))
        val options=RouteChoices.previewOptions(appModel.updates.value.routeOptions)
        val avoidance=options.single { !it.optBoolean("hasTolls") }
        val expectedLabel=if(RouteChoices.verifiedFree(avoidance)) "No tolls" else "Option 3"
        assertTrue("Expanded preview must expose the third route without inventing a zero fare",
            options.size==3 && options.last()===avoidance && visibleText.contains(expectedLabel))
        assertFalse(visibleText.contains("Avoid tolls"))
        File(output,"a5-preview-text.txt").writeText(visibleText)
        File(output,"a5-preview-route.json").writeText(route.toString(2))
        capture(s,"a5-exact-route-preview")
        capture(s,"ikea-loures-exact-route-preview")
        File(output,"issue-2-ui-options.json").writeText(JSONArray(appModel.updates.value.routeOptions).toString(2))
        assertTrue("The actual A16/IC19/A9 alternative must be confirmed",appModel.updates.value.routeOptions.any { option ->
            option.optString("tollPricing")=="exact" && abs(option.optDouble("tollAmount")-3.0)<1e-9 &&
                option.optJSONArray("tollRoads")?.let { roads -> (0 until roads.length()).any {
                    roads.getJSONObject(it).optString("chargeId")=="pt-a9-linear:queluz:loures" } }==true
        })
        var openedDetails=false
        onMain(s) { a ->
            fun open(v:android.view.View):Boolean {
                if(v is android.widget.TextView && v.isShown && v.text.toString()=="Toll details") {
                    v.performClick();return true
                }
                if(v is android.view.ViewGroup)for(i in 0 until v.childCount)if(open(v.getChildAt(i)))return true
                return false
            }
            openedDetails=open(a.window.decorView)
        }
        assertTrue("Published fare details must be accessible",openedDetails)
        instrumentation.runOnMainSync { }
        capture(s,"issue-2-confirmed-toll-details")
        androidx.test.espresso.Espresso.pressBack()
    }
    /** OSM way 151733489 centre; reproducible origins, not the user's actual fix.
     * https://www.openstreetmap.org/way/151733489
     * Uses the real Portugal graph; adding tariffs must not alter connectivity,
     * route geometry, legal maneuvers, ETA or distance. */
    private fun verifyIkeaLouresRoutingPricingParity() {
        val ikea=Coordinate(38.81741,-9.14814)
        val origins=listOf(
            "Lisbon" to Coordinate(38.7215,-9.147),
            "Torres Vedras" to Coordinate(39.0911,-9.2586),
            "Caldas da Rainha" to Coordinate(39.403,-9.137))
        val appModel=(context.applicationContext as AtlasApplication).model
        val report=JSONArray()
        NativeCore().use { core ->
            for ((name,from) in origins) {
                core.graph(appModel.regions.graph(from,ikea).path)
                for (avoid in listOf(false,true)) {
                    Log.i("ATLAS_GPS_REPLAY","ATLAS_IKEA_ROUTING_START from=$name avoid=$avoid")
                    core.tariffs("Portugal",null)
                    val baseline=JSONObject(core.route(from,ikea,false,avoid,0.0,1))
                    core.tariffs("Portugal",TollTableAssets.read(context,"Portugal"))
                    core.fixedTariffs("Portugal",TollTableAssets.repository(context,TollCatalogKind.FIXED_CROSSING).load("Portugal")?.csv)
                    core.entryExitTariffs("Portugal",TollTableAssets.repository(context,TollCatalogKind.ENTRY_EXIT).load("Portugal")?.csv)
                    val priced=JSONObject(core.route(from,ikea,false,avoid,0.0,1))
                    for(field in listOf("points","edgeIndexes","maneuvers","distanceMeters","durationSeconds","visualProtectedPoints"))
                        assertEquals("Tariffs changed routing: $name, avoid=$avoid, $field",
                            baseline.opt(field)?.toString(),priced.opt(field)?.toString())
                    assertTrue(priced.getDouble("distanceMeters")>0)
                    report.put(JSONObject().put("from",name).put("avoidTolls",avoid)
                        .put("baseline",baseline).put("priced",priced))
                    Log.i("ATLAS_GPS_REPLAY","ATLAS_IKEA_ROUTING_PARITY from=$name avoid=$avoid meters=${priced.getDouble("distanceMeters")} seconds=${priced.getDouble("durationSeconds")}")
                }
            }
        }
        File(output,"ikea-loures-routing-parity.json").writeText(report.toString(2))
    }
    @Test fun cameraModesAndStationaryWalkingThroughAndroidLocation() = runReplay(true)
    @Test fun portugalTripThroughAndroidLocationServiceJniAndMapLibre() = runReplay(false)
    @Test
    @Suppress("DEPRECATION")
    fun motorwayExitFramingInActiveFollow() {
        output.listFiles()?.forEach { it.delete() }
        locations.addTestProvider(LocationManager.GPS_PROVIDER,false,false,false,false,true,true,true,
            Criteria.POWER_LOW,Criteria.ACCURACY_FINE)
        locations.setTestProviderEnabled(LocationManager.GPS_PROVIDER,true)
        try {
            ActivityScenario.launch(MainActivity::class.java).use { s ->
                attach(s)
                onMain(s) { model!!.mapSourceMode=MapSourcePolicy.OFFLINE }
                val destination=Coordinate(38.956,-8.991)
                val speeds=110.0/3.6
                for ((name,start) in listOf(
                    "10-km" to Coordinate(38.8985953,-9.0457342),
                    // Start at the A1 graph vertex. The former origin was
                    // already 12.62 m along this edge, so replaying from zero
                    // demanded a backwards jump while stopped.
                    "near-exit" to Coordinate(38.9667205811,-8.98400592804)
                )) {
                    val route=plan(s,start,destination,false)
                    val maneuvers=route.getJSONArray("maneuvers")
                    val exit=maneuvers.getJSONObject(1)
                    assertEquals("slight-right",exit.getString("type"))
                    val distance=exit.getDouble("at")
                    assertTrue("Unexpected distance to A1 exit: $distance",
                        if(name=="10-km")distance in 9800.0..10300.0 else distance in 450.0..750.0)
                    File(output,"a1-$name-route.json").writeText(route.toString(2))
                    phase="motorway-$name"
                    val path=points(route)
                    val running=java.util.concurrent.atomic.AtomicBoolean(true)
                    val failure=java.util.concurrent.atomic.AtomicReference<Throwable>()
                    val producer=Thread({
                        try {
                            var along=0.0
                            while(running.get() && along<450.0) {
                                along+=speeds
                                val p=at(path,along)
                                fix(p,speeds,bearing(p,at(path,along+3)))
                                SystemClock.sleep(1050)
                            }
                        } catch(t:Throwable) {failure.set(t)}
                    },"Atlas motorway GPS").apply {start()}
                    try {
                        await("Active FOLLOWING view with rendered A1 route ($name)",12) {
                            val d=snapshot(s)
                            d.optString("cameraMode")=="FOLLOWING" && d.optBoolean("headingUp") &&
                                d.optBoolean("routeRendering") && d.optBoolean("cursorVisible") &&
                                d.optDouble("speed",0.0)>26 && d.optDouble("fixAgeSeconds",99.0)<1.9 &&
                                (if(name=="10-km") d.optDouble("mapTilt",90.0) in 22.0..30.0 && d.optDouble("mapZoom",20.0) in 14.35..14.65
                                 else d.optDouble("mapTilt",0.0)>46 && d.optDouble("mapZoom",0.0)>17)
                        }
                        assertCursorClearsHud(s,"motorway-$name")
                        val rendered=java.util.concurrent.CountDownLatch(1)
                        val listener=org.maplibre.android.maps.MapView.OnDidFinishRenderingFrameListener { _,_,_ ->
                            rendered.countDown()
                        }
                        onMain(s) { map(it).view.addOnDidFinishRenderingFrameListener(listener) }
                        try {
                            assertTrue("A real MapLibre frame must be rendered before capture",
                                rendered.await(5,java.util.concurrent.TimeUnit.SECONDS))
                        } finally {
                            onMain(s) { map(it).view.removeOnDidFinishRenderingFrameListener(listener) }
                        }
                        capture(s,"a1-follow-$name")
                        val captured=snapshot(s)
                        assertEquals("FOLLOWING",captured.getString("cameraMode"))
                        assertTrue(captured.getBoolean("routeRendering"))
                        File(output,"a1-$name-evidence.json").writeText(captured
                            .put("nativeExitDistanceAtStartMeters",distance).toString(2))
                    } finally { running.set(false);producer.join(2000) }
                    failure.get()?.let {throw it}
                }
            }
        } finally {
            instrumentation.runOnMainSync { stateObserver?.cancel();model?.endNavigation() }
            locations.removeTestProvider(LocationManager.GPS_PROVIDER)
            File(output,"fixes.ndjson").writeText(synchronized(fixes){fixes.joinToString("\n")})
            exportEvidence()
        }
    }
    /** A controlled routing-queue stall, not a route-performance benchmark.
     * Real Android Location -> Service -> model -> JNI motion must still run.
     * The host JNI test separately holds the actual native graph lock.
     */
    private fun gpsAcquisitionDuringRoutingContention() {
        phase="routing-contention"
        val active=checkNotNull(model)
        val position=checkNotNull(active.updates.value.fix).point
        val worker=AtlasModel::class.java.getDeclaredField("worker").apply {isAccessible=true}
            .get(active) as kotlinx.coroutines.CoroutineDispatcher
        val entered=java.util.concurrent.CountDownLatch(1)
        val release=java.util.concurrent.CountDownLatch(1)
        val stalled=kotlinx.coroutines.CoroutineScope(worker).launch {
            entered.countDown()
            check(release.await(15,java.util.concurrent.TimeUnit.SECONDS))
        }
        val accepted=JSONArray()
        var latest=0.0
        try {
            assertTrue(entered.await(3,java.util.concurrent.TimeUnit.SECONDS))
            repeat(4) {
                SystemClock.sleep(1050)
                latest=fix(position,0.0,0.0)
                await("GPS must publish while routing worker is occupied",2) {
                    (active.updates.value.fix?.time?:0.0)>=latest
                }
                val latency=SystemClock.elapsedRealtime()/1000.0-latest
                accepted.put(JSONObject().put("fixTime",latest).put("publishedLatencySeconds",latency))
                assertFalse("Routing stall must still be held",stalled.isCompleted)
            }
        } finally {release.countDown()}
        await("Guidance must resume from latest filtered GPS, not replay queued fixes",5) {
            (active.updates.value.guidance?.optDouble("gpsFixTime",0.0)?:0.0)>=latest
        }
        File(output,"routing-contention.json").writeText(JSONObject()
            .put("kind","controlled-routing-worker-stall")
            .put("fixes",accepted).put("finalGuidanceFixTime",active.updates.value.guidance!!.getDouble("gpsFixTime"))
            .toString(2))
    }
    @Suppress("DEPRECATION")
    private fun runReplay(cameraOnly:Boolean) {
        enforceTrajectory=!cameraOnly
        previousFrame=null;trajectoryFailure=null
        output.listFiles()?.forEach{it.delete()}
        // run-as-installed package contains hash-verified routing only, not a
        // fake graph or a claim to have tested the full offline map package.
        val region=(context.applicationContext as AtlasApplication).model.regions.regions.first{it.id=="portugal"}
        assertTrue("real Portugal routing package is required",(context.applicationContext as AtlasApplication)
            .model.regions.graph(Coordinate(38.7215,-9.147),Coordinate(38.728,-9.152)).resolve("nodes.bin").isFile)
        locations.addTestProvider(LocationManager.GPS_PROVIDER,false,false,false,false,true,true,true,
            Criteria.POWER_LOW,Criteria.ACCURACY_FINE)
        locations.setTestProviderEnabled(LocationManager.GPS_PROVIDER,true)
        try {
            ActivityScenario.launch(MainActivity::class.java).use { s ->
                attach(s)
                onMain(s) { model!!.mapSourceMode=MapSourcePolicy.OFFLINE }
                if(cameraOnly) delayedPreviewStart(s)
                var drive=plan(s,Coordinate(38.7215,-9.147),Coordinate(38.728,-9.152),false)
                assertTrue("Portugal drive must include a roundabout",drive.getJSONArray("maneuvers").objects()
                    .any{it.optString("type")=="roundabout"})
                gpsAcquisitionDuringRoutingContention()
                if(cameraOnly) {
                    verifyParkedCarWithBadGps(s,drive)
                    parkedRotationSmoke(s)
                    cameraSmoke(s,drive)
                    // Re-plan from the SAME known start before curve telemetry:
                    // cameraSmoke performed pan/zoom, background resume and GPS gaps.
                    val freshCurveRoute=plan(s,Coordinate(38.7215,-9.147),
                        Coordinate(38.728,-9.152),false)
                    curveHeadingStudy(s,freshCurveRoute)
                    onMain(s) { model!!.endNavigation() }
                    cruiseCameraVisualReview(s)
                    val walk=planWalk(s)
                    verifyStationaryWalker(s,walk)
                    repeat(5) { i ->
                        val p=points(walk);val point=at(p,(i+1)*1.5)
                        fix(point,1.5,bearing(point,at(p,(i+1)*1.5+3)))
                        SystemClock.sleep(1020)
                    }
                    capture(s,"camera-walking-resumed")
                    assertTrue("walking must resume after stationary filtering",snapshot(s).getDouble("along")>1.0)
                    onMain(s) { map(it).onDebugFrame=null;model!!.endNavigation() }
                    return@use
                }
                continuousRecoveryStudy(s,drive)
                drive=plan(s,Coordinate(38.7215,-9.147),Coordinate(38.728,-9.152),false)
                replay(s,drive,8.0,true)
                capture(s,"drive-arrived")
                // Deliberate deviation follows a second real C++ route, not a
                // teleport to force reroute. The destination in Atlas is unchanged.
                val original=plan(s,Coordinate(38.7215,-9.147),Coordinate(38.728,-9.152),false)
                val detour=NativeCore().use { core ->
                    core.graph(model!!.regions.graph(Coordinate(38.7215,-9.147),Coordinate(38.7207,-9.155)).path)
                    JSONObject(core.route(Coordinate(38.7215,-9.147),Coordinate(38.7207,-9.155),false,false,0.0,1))
                }
                phase="deliberate-deviation"
                replay(s,detour,8.0,false,false)
                await("sustained deviation must cause native rerouting",30){
                    model!!.updates.value.route!==original && !model!!.updates.value.busy }
                assertTrue("recenter must also be exercised during the busy reroute state",
                    events.any { JSONObject(it).optString("event")=="recenter-during-reroute" })
                recenter(s,"reroute-recenter")
                File(output,"rerouted-route.json").writeText(model!!.updates.value.route!!.toString(2))
                val resumed=model!!.updates.value.route!!
                val path=points(resumed)
                val pathLength=(1 until path.size).sumOf { distance(path[it-1],path[it]) }
                replay(s,resumed,8.0,false,startAlong=(model!!.updates.value.guidance?.optDouble("along",0.0)
                    ?: 0.0)/resumed.getDouble("distanceMeters")*pathLength)
                // A short real walking route, with stops and bearing noise.
                val walk=planWalk(s)
                verifyStationaryWalker(s,walk)
                pan(s)
                onMain(s) { if(map(it).headingUp)map(it).compass() }
                SystemClock.sleep(650)
                val north=snapshot(s)
                assertTrue("north-up compass must complete without a new GPS fix",
                    AtlasHeading.angleDifference(0.0,north.getDouble("mapBearing"))<1.0)
                assertTrue("manual/compass animation must keep the stationary cursor aligned",
                    AtlasHeading.angleDifference(north.getDouble("cursorBearing"),
                        AtlasHeading.normalize(north.getDouble("travelBearing")-north.getDouble("mapBearing")))<1.5)
                recenter(s,"walking-compass-recenter")
                onMain(s) { if(!map(it).headingUp)map(it).compass() }
                replay(s,walk,1.5,false)
                capture(s,"walk-arrived")
                onMain(s) { map(it).onDebugFrame=null;model!!.endNavigation() }
            }
        } finally {
            instrumentation.runOnMainSync { stateObserver?.cancel();model?.endNavigation() }
            locations.removeTestProvider(LocationManager.GPS_PROVIDER)
            File(output,"frames.ndjson").writeText(synchronized(frames){frames.joinToString("\n")})
            File(output,"fixes.ndjson").writeText(synchronized(fixes){fixes.joinToString("\n")})
            File(output,"events.ndjson").writeText(events.joinToString("\n"))
            // Public MediaStore downloads survive AGP's APK uninstall. Preserve
            // the functional test's original exception if evidence export fails.
            runCatching { exportEvidence() }.onFailure {
                Log.e("ATLAS_GPS_REPLAY","Evidence export failed",it)
            }
            Log.i("ATLAS_GPS_REPLAY","evidence=${output.path} frames=${frames.size} fixes=${fixes.size}")
        }
    }
}
