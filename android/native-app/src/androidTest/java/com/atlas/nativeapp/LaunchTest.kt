package com.atlas.nativeapp

import android.Manifest
import android.content.Context
import android.content.pm.ActivityInfo
import android.graphics.Bitmap
import android.location.LocationManager
import android.os.SystemClock
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.espresso.Espresso.onView
import androidx.test.espresso.action.ViewActions.click
import androidx.test.espresso.action.ViewActions.replaceText
import androidx.test.espresso.action.ViewActions.closeSoftKeyboard
import androidx.test.espresso.matcher.ViewMatchers.withHint
import androidx.test.espresso.matcher.ViewMatchers.isDescendantOfA
import androidx.test.espresso.matcher.ViewMatchers.withTagValue
import androidx.test.espresso.assertion.ViewAssertions.doesNotExist
import androidx.test.espresso.assertion.ViewAssertions.matches
import androidx.test.espresso.matcher.ViewMatchers.isDisplayed
import androidx.test.espresso.matcher.ViewMatchers.withContentDescription
import androidx.test.espresso.matcher.ViewMatchers.withText
import androidx.test.platform.app.InstrumentationRegistry
import androidx.test.rule.GrantPermissionRule
import kotlinx.coroutines.flow.MutableStateFlow
import org.json.JSONArray
import org.json.JSONObject
import org.hamcrest.Matchers.allOf
import org.hamcrest.Matchers.containsString
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File

@RunWith(AndroidJUnit4::class)
class LaunchTest {
    @get:Rule val location: GrantPermissionRule = GrantPermissionRule.grant(
        Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION
    )
    private fun capture(name: String) {
        SystemClock.sleep(800)
        val automation=InstrumentationRegistry.getInstrumentation().uiAutomation
        automation.executeShellCommand("mkdir -p /sdcard/Download/atlas-ui-preview").use { descriptor ->
            java.io.FileInputStream(descriptor.fileDescriptor).use { it.readBytes() }
        }
        automation.executeShellCommand("screencap -p /sdcard/Download/atlas-ui-preview/$name.png").use { descriptor ->
            java.io.FileInputStream(descriptor.fileDescriptor).use { it.readBytes() }
        }
    }
    @Test fun savedPinCanBeNamedAndRenamedWithoutChangingItsLocation() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val prefs = context.getSharedPreferences("atlas-native", Context.MODE_PRIVATE)
        val previous = prefs.getString("bookmarks", null)
        val point = Coordinate(40.21, -8.42)
        val model = (context.applicationContext as AtlasApplication).model
        try {
            prefs.edit().remove("bookmarks").commit()
            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                scenario.onActivity { activity ->
                    model.endNavigation()
                    val field = MainActivity::class.java.getDeclaredField("atlasMap").apply { isAccessible=true }
                    (field.get(activity) as AtlasMap).onPoint?.invoke(point)
                }
                onView(withContentDescription("Save place")).perform(click())
                onView(withHint("Place name")).perform(replaceText("  Casa  "), closeSoftKeyboard())
                onView(withText("Save")).perform(click())
                val first = model.bookmarks().single()
                assertEquals("Casa", first.getString("name"))
                onView(withContentDescription("Rename place")).perform(click())
                onView(withHint("Place name")).perform(replaceText("   "), closeSoftKeyboard())
                onView(withText("Save")).perform(click())
                onView(withText("Enter a place name")).check(matches(isDisplayed()))
                onView(withText("Cancel")).perform(click())
                onView(withHint("Place name")).check(doesNotExist())
                assertEquals("Casa", model.bookmarks().single().getString("name"))
                onView(withContentDescription("Close place")).perform(click())
                onView(withContentDescription("Open menu")).perform(click())
                onView(withText("Saved places")).perform(click())
                onView(withContentDescription("Rename")).perform(click())
                onView(withHint("Place name")).perform(replaceText("Casa da avó"), closeSoftKeyboard())
                onView(withText("Save")).perform(click())
                scenario.recreate()
                onView(allOf(withText("Casa da avó"), isDisplayed(),
                    isDescendantOfA(withTagValue(org.hamcrest.Matchers.equalTo<Any>("saved-place-row")))))
                    .check(matches(isDisplayed()))
                val renamed = model.bookmarks().single()
                assertEquals("Casa da avó", renamed.getString("name"))
                assertEquals(first.getString("id"), renamed.getString("id"))
                assertEquals(point.lat, renamed.getDouble("lat"), 0.0)
                assertEquals(point.lon, renamed.getDouble("lon"), 0.0)
            }
        } finally {
            prefs.edit().putString("bookmarks", previous).commit()
            model.refresh()
        }
    }

    @Test fun duplicatePlaceNamesAreRejectedOnSaveAndRename() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val prefs = context.getSharedPreferences("atlas-native", Context.MODE_PRIVATE)
        val previous = prefs.getString("bookmarks", null)
        val model = (context.applicationContext as AtlasApplication).model
        try {
            prefs.edit().remove("bookmarks").commit()
            ActivityScenario.launch(MainActivity::class.java).use { scenario ->
                scenario.onActivity { activity ->
                    model.endNavigation()
                    val home = JSONObject().put("id","home").put("lat",40.0).put("lon",-8.0)
                    org.junit.Assert.assertTrue(model.savePlace(home,"Casa da avó"))
                    org.junit.Assert.assertTrue(model.savePlace(home,"Casa da avó"))
                    val field = MainActivity::class.java.getDeclaredField("atlasMap").apply { isAccessible=true }
                    (field.get(activity) as AtlasMap).onPoint?.invoke(Coordinate(40.21,-8.42))
                }
                fun rejectDuplicate() {
                    onView(withHint("Place name")).perform(replaceText("  CASA  DA AVÓ  "), closeSoftKeyboard())
                    onView(withText("Save")).perform(click())
                    onView(withText("A saved place already uses this name")).check(matches(isDisplayed()))
                }
                onView(withContentDescription("Save place")).perform(click())
                rejectDuplicate()
                assertEquals("Casa da avó",model.bookmarks().single().getString("name"))
                onView(withHint("Place name")).perform(replaceText("Trabalho"), closeSoftKeyboard())
                onView(withText("A saved place already uses this name")).check(doesNotExist())
                onView(withText("Save")).perform(click())
                onView(withHint("Place name")).check(doesNotExist())
                onView(withContentDescription("Rename place")).perform(click())
                rejectDuplicate()
                onView(withText("Cancel")).perform(click())
                onView(withHint("Place name")).check(doesNotExist())
                assertEquals(listOf("Casa da avó","Trabalho"),model.bookmarks().map { it.getString("name") })
            }
        } finally {
            prefs.edit().putString("bookmarks",previous).commit()
            model.refresh()
        }
    }

    @Test fun anonymousPinsRemainNavigableButDoNotFillRecentPlaces() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val prefs = context.getSharedPreferences("atlas-native", Context.MODE_PRIVATE)
        val previous = prefs.getString("recents", null)
        val model = (context.applicationContext as AtlasApplication).model
        val pin = JSONObject().put("id","pin:test-history").put("lat",40.21).put("lon",-8.42)
        try {
            prefs.edit().putString("recents",JSONArray().put(pin.put("name","Selected pin")).toString()).commit()
            InstrumentationRegistry.getInstrumentation().runOnMainSync {
                assertEquals(0,model.recents().size)
                model.select(pin.put("name","Selected location"))
                assertEquals("pin:test-history",model.updates.value.destination?.optString("id"))
                assertEquals(0,model.recents().size)
                model.select(pin.put("name","Casa da avó"))
                model.select(pin.put("name","Map pin"))
                assertEquals("Casa da avó",model.recents().single().getString("name"))
            }
        } finally {
            prefs.edit().putString("recents",previous).commit()
            InstrumentationRegistry.getInstrumentation().runOnMainSync { model.endNavigation() }
        }
    }

    @Test fun jniMotionFilterRoundTrip() {
        NativeCore().use { core ->
            val first = core.filter(Fix(Coordinate(40.0, -8.0), 5.0, 3.0, 0.0, 1.0))
            org.junit.Assert.assertEquals(0.0, first.speed, 0.001)
            val second = core.filter(Fix(Coordinate(40.0001, -8.0), 5.0, 3.0, 0.0, 4.0))
            org.junit.Assert.assertEquals(3.0, second.speed, 0.001)
        }
    }
    @Test fun onlineMapModeIsSelectableAndPersistsThroughRecreation() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity {
                (it.application as AtlasApplication).model.mapSourceMode=MapSourcePolicy.AUTO
            }
            onView(allOf(withContentDescription(org.hamcrest.Matchers.startsWith("Map connection:")),isDisplayed())).perform(click())
            onView(withText(containsString("Online · use internet maps"))).perform(click())
            scenario.onActivity {
                assertEquals(MapSourcePolicy.ONLINE,
                    (it.application as AtlasApplication).model.mapSourceMode)
            }
            scenario.recreate()
            scenario.onActivity {
                val model=(it.application as AtlasApplication).model
                assertEquals(MapSourcePolicy.ONLINE,model.mapSourceMode)
                model.mapSourceMode=MapSourcePolicy.AUTO
            }
        }
    }

    @Test fun routePreviewCanBeDismissedByCloseAndBack() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            fun select() {
                scenario.onActivity { activity ->
                    val model=(activity.application as AtlasApplication).model
                    model.endNavigation()
                    model.select(JSONObject().put("id","cancel-test").put("name","Test destination")
                        .put("lat",38.727).put("lon",-9.134))
                }
            }
            fun assertCleared(action:String) {
                scenario.onActivity { activity ->
                    val state=(activity.application as AtlasApplication).model.updates.value
                    org.junit.Assert.assertNull("$action must clear destination",state.destination)
                    org.junit.Assert.assertNull("$action must clear route",state.route)
                    org.junit.Assert.assertNull("$action must clear manual origin",state.origin)
                    org.junit.Assert.assertTrue("$action must clear alternatives",state.routeOptions.isEmpty())
                    org.junit.Assert.assertFalse("$action must cancel pending calculation",state.busy)
                    assertEquals("Explore",state.tab)
                }
            }
            select()
            onView(withContentDescription("Cancel route")).check(matches(isDisplayed()))
            scenario.onActivity { activity ->
                val field=MainActivity::class.java.getDeclaredField("controls").apply { isAccessible=true }
                val controls=field.get(activity) as android.view.View
                if(activity.resources.configuration.orientation==android.content.res.Configuration.ORIENTATION_PORTRAIT) {
                    assertEquals("The elevated map toolbar must not intercept taps on the uncalculated route sheet",
                        android.view.View.GONE,controls.visibility)
                }
            }
            onView(withContentDescription("Cancel route")).perform(click())
            assertCleared("Close")
            select()
            onView(withContentDescription("Cancel route")).check(matches(isDisplayed()))
            androidx.test.espresso.Espresso.pressBack()
            assertCleared("Back")
        }
    }

    @Test fun startingPointCanBeSearchedAfterDestinationAndChangedOnMap() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            val start=Coordinate(39.1,-9.1)
            val pin=Coordinate(39.2,-9.2)
            scenario.onActivity { activity ->
                val model=(activity.application as AtlasApplication).model
                model.endNavigation()
                // Seed a genuine selectable recent search result without depending
                // on downloads or GPS for this UI regression.
                model.select(JSONObject().put("id","origin-regression").put("name","Origin regression place")
                    .put("lat",start.lat).put("lon",start.lon))
                model.endNavigation()
            }
            onView(withContentDescription("Navigate tab")).perform(click())
            onView(withContentDescription("Change starting point"))
                .check(androidx.test.espresso.assertion.ViewAssertions.doesNotExist())
            onView(withContentDescription("Search places")).check(matches(isDisplayed()))
            scenario.onActivity { activity ->
                val model=(activity.application as AtlasApplication).model
                model.select(JSONObject().put("id","destination-regression").put("name","Destination regression place")
                    .put("lat",39.3).put("lon",-9.3))
            }
            onView(withContentDescription("Change starting point")).perform(click())
            onView(withText("Starting point")).check(matches(isDisplayed()))
            onView(withText("Origin regression place")).perform(click())
            scenario.onActivity { activity ->
                val state=(activity.application as AtlasApplication).model.updates.value
                assertEquals(start,state.origin)
                assertEquals("Origin regression place",state.startingPointLabel())
                assertEquals("Navigation",state.tab)
                assertEquals("destination-regression",state.destination?.optString("id"))
            }
            onView(withContentDescription("Change starting point")).perform(click())
            onView(withText("Choose on the map")).perform(click())
            onView(withText("Choose your starting point")).check(matches(isDisplayed()))
            scenario.onActivity { activity ->
                val field=MainActivity::class.java.getDeclaredField("atlasMap").apply { isAccessible=true }
                val map=field.get(activity) as AtlasMap
                org.junit.Assert.assertTrue(map.selectingOrigin)
                map.onPoint?.invoke(pin)
                val state=(activity.application as AtlasApplication).model.updates.value
                assertEquals(pin,state.origin)
                assertEquals("Map pin",state.startingPointLabel())
                assertEquals("Navigation",state.tab)
                org.junit.Assert.assertFalse(map.selectingOrigin)
            }
            onView(withContentDescription("Change starting point")).perform(click())
            onView(allOf(withText("My location"),isDisplayed())).perform(click())
            scenario.onActivity { activity ->
                val model=(activity.application as AtlasApplication).model
                org.junit.Assert.assertNull(model.updates.value.origin)
                assertEquals("destination-regression",model.updates.value.destination?.optString("id"))
                model.endNavigation()
            }
        }
    }

    @Test fun settingsCategoriesExposeMapAndTollPreferences() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity { (it.application as AtlasApplication).model.endNavigation() }
            onView(withContentDescription("Open menu")).perform(click())
            onView(withText("Settings")).perform(click())
            capture("settings-categories")
            onView(withText("Map & appearance")).perform(click())
            capture("settings-map")
            onView(withText("Map appearance")).perform(click())
            onView(withText("Streets")).check(matches(isDisplayed()))
            capture("map-style-options")
            androidx.test.espresso.Espresso.pressBack()
            onView(withContentDescription("Back")).perform(click())
            onView(withText("Vehicle & tolls")).perform(click())
            capture("settings-tolls")
            onView(withText("Vehicle class")).check(matches(isDisplayed()))
        }
    }

    @Test fun nativeScreensAndRecreation() {
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            scenario.onActivity { (it.application as AtlasApplication).model.endNavigation() }
            SystemClock.sleep(3500)
            onView(withContentDescription("Search places")).check(matches(isDisplayed()))
            onView(withContentDescription(org.hamcrest.Matchers.containsString("Map appearance:")))
                .perform(click())
            onView(withText(org.hamcrest.Matchers.containsString("Hybrid · satellite with labels")))
                .check(matches(isDisplayed()))
            androidx.test.espresso.Espresso.pressBack()
            capture("01-explore")
            scenario.recreate()
            onView(withContentDescription("Search places")).check(matches(isDisplayed()))
            onView(withContentDescription("Search places")).perform(click())
            onView(withText("Find a place")).check(matches(isDisplayed()))
            capture("02-search")
            // Finish IME dismissal on the search page so the bottom tabs
            // are first exposed at their final screen coordinates.
            androidx.test.espresso.Espresso.closeSoftKeyboard()
            onView(withContentDescription("Back")).perform(click())
            onView(withContentDescription("Search places")).check(matches(isDisplayed()))
            onView(withContentDescription("Trail tab")).check(androidx.test.espresso.assertion.ViewAssertions.doesNotExist())
            onView(withContentDescription("Open menu")).perform(click())
            onView(withText("Your trips")).perform(click())
            onView(withText("Every trip starts somewhere")).check(matches(isDisplayed()))
            capture("03-trips-empty")
            scenario.onActivity { activity ->
                val model=(activity.application as AtlasApplication).model
                model.importTrip("""{"trip":{"id":"ui-city-fixture","name":"Lisbon on foot","days":{"1":[{"name":"Praça do Comércio","lat":38.7078,"lon":-9.1366,"type":"Landmark","note":"Start the day by the waterfront"},{"name":"Chiado","lat":38.7107,"lon":-9.1422,"type":"Neighbourhood","note":"A walk through the historic centre"},{"name":"Jardim da Estrela","lat":38.7134,"lon":-9.1595,"type":"Park","note":"A quiet stop in the afternoon"}],"2":[{"name":"Belém","lat":38.6975,"lon":-9.2068,"type":"Neighbourhood"}]}}}""")
                model.visited("trip:ui-city-fixture:1:0",true)
            }
            SystemClock.sleep(4800)
            capture("03-trips")
            onView(withContentDescription("Explore tab")).perform(click())
            SystemClock.sleep(450)
            capture("04-explore-return")
            scenario.onActivity { activity ->
                val pageField=MainActivity::class.java.getDeclaredField("page").apply{isAccessible=true}
                val topField=MainActivity::class.java.getDeclaredField("top").apply{isAccessible=true}
                val top=topField.get(activity) as android.view.View
                android.util.Log.e("ATLAS_UI_REVIEW","page=${pageField.get(activity)} tab=${(activity.application as AtlasApplication).model.updates.value.tab} top=${top.visibility} size=${top.width}x${top.height}")
            }
            onView(withContentDescription("Offline regions")).perform(click())
            onView(withText("AVAILABLE REGIONS")).check(matches(isDisplayed()))
            capture("04-regions")
            onView(withContentDescription("Back")).perform(click())
            SystemClock.sleep(450)
            onView(withContentDescription("Navigate tab")).perform(click())
            onView(withText("Where to?")).check(matches(isDisplayed()))
            capture("05-navigation")
            scenario.onActivity { activity ->
                (activity.getSystemService(Context.LOCATION_SERVICE) as LocationManager).removeUpdates(activity)
                val model=(activity.application as AtlasApplication).model
                model.stop()
                val field=AtlasModel::class.java.getDeclaredField("state").apply{isAccessible=true}
                @Suppress("UNCHECKED_CAST") val flow=field.get(model) as MutableStateFlow<AtlasState>
                val points=JSONArray("[[-9.1393,38.7223],[-9.137,38.725],[-9.134,38.727]]")
                val maneuvers=JSONArray().put(JSONObject().put("type","turn-right").put("instruction","Turn right onto Avenida da Liberdade").put("at",320).put("point",1))
                val route=JSONObject().put("points",points).put("maneuvers",maneuvers).put("distanceMeters",2400).put("durationSeconds",540).put("tollEuros",0)
                val destination=JSONObject().put("id","ui-fixture").put("name","Avenida da Liberdade").put("lat",38.727).put("lon",-9.134)
                flow.value=flow.value.copy(destination=destination,route=route,navigating=true,tab="Navigation",fix=null,
                    guidance=JSONObject().put("maneuver",0).put("toManeuver",320).put("remaining",2400).put("seconds",540).put("segment",0).put("lat",38.7223).put("lon",-9.1393).put("offRoute",0).put("state","normal"))
            }
            onView(withContentDescription("End navigation")).check(matches(isDisplayed()))
            capture("06-guidance")
            scenario.onActivity { it.requestedOrientation=ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE }
            scenario.onActivity { activity -> (activity.getSystemService(Context.LOCATION_SERVICE) as LocationManager).removeUpdates(activity) }
            SystemClock.sleep(1200)
            capture("07-landscape")
            scenario.onActivity { activity ->
                (activity.application as AtlasApplication).model.theme="dark"
                activity.requestedOrientation=ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
            }
            scenario.onActivity { activity -> (activity.getSystemService(Context.LOCATION_SERVICE) as LocationManager).removeUpdates(activity) }
            SystemClock.sleep(1200)
            capture("08-dark")
            scenario.onActivity { (it.application as AtlasApplication).model.endNavigation() }
        }
    }
}
