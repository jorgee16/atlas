package com.atlas.nativeapp

import android.content.res.Configuration
import android.view.View
import android.widget.LinearLayout
import android.widget.ScrollView
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class RoutePlannerPanelLayoutTest {
    @Test fun smallViewportKeepsMapAndPrimaryActionOutsideScrollableBody() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.runOnMainSync {
            for (font in listOf(1f, 1.5f)) {
                val config = Configuration(instrumentation.targetContext.resources.configuration).apply { fontScale=font }
                val ui = AtlasUi(instrumentation.targetContext.createConfigurationContext(config))
                val panel = RoutePlannerPanel(ui) { ui.dp(100) }
                val header = ui.text("Destination",18f,bold=true)
                panel.addView(header,LinearLayout.LayoutParams(-1,-2))
                panel.addScrollableBody()
                repeat(6) { i ->
                    panel.body.addView(ui.text("Alternative ${i+1} · 45 min · € 2,50"),
                        LinearLayout.LayoutParams(-1,ui.dp(68)))
                }
                val footer = ui.action("Start navigation") {}
                panel.addView(footer,LinearLayout.LayoutParams(-1,-2))
                val width=ui.dp(320)
                val available=ui.dp(480)
                panel.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),
                    View.MeasureSpec.makeMeasureSpec(available,View.MeasureSpec.AT_MOST))
                panel.layout(0,0,panel.measuredWidth,panel.measuredHeight)
                assertTrue("Map reserve lost at font=$font",panel.height<=available-ui.dp(100))
                val scroll=panel.body.parent as ScrollView
                assertTrue("Alternatives must remain scrollable",scroll.canScrollVertically(1))
                assertTrue("Pinned header",header.bottom<=scroll.top)
                assertTrue("Pinned action",scroll.bottom<=footer.top)
                assertTrue("Primary action clipped",footer.bottom<=panel.height-panel.paddingBottom)
                val footerTop=footer.top
                scroll.scrollTo(0,panel.body.height)
                assertTrue(scroll.scrollY>0)
                assertEquals(footerTop,footer.top)
            }
        }
    }
}
