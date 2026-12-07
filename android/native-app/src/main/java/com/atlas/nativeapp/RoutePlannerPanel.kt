package com.atlas.nativeapp

import android.view.View
import android.widget.LinearLayout
import android.widget.ScrollView

/**
 * A map sheet, not a full-screen page. Only the middle content scrolls;
 * destination/close and the primary action remain outside the scroll view.
 * The parent supplies the actual available height after system/bottom insets.
 */
internal class RoutePlannerPanel(
    ui: AtlasUi,
    private val mapReserve: () -> Int
) : LinearLayout(ui.context) {
    val body = ui.column()
    private val viewport = ScrollView(ui.context).apply {
        isFillViewport = false
        isVerticalScrollBarEnabled = true
        clipToPadding = false
        addView(body, android.widget.FrameLayout.LayoutParams(-1, -2))
    }

    init {
        orientation = VERTICAL
        setPadding(ui.dp(18), ui.dp(18), ui.dp(18), ui.dp(18))
        background = ui.shape()
        elevation = ui.dp(5).toFloat()
        clipToOutline = true
        tag = "bounded-route-planner"
    }

    fun addScrollableBody() {
        addView(viewport, LayoutParams(-1, -2))
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        if (viewport.parent !== this) {
            super.onMeasure(widthMeasureSpec, heightMeasureSpec)
            return
        }
        // Measure natural content first, even if an earlier pass constrained it.
        viewport.layoutParams.height = LayoutParams.WRAP_CONTENT
        super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED))
        if (MeasureSpec.getMode(heightMeasureSpec) == MeasureSpec.UNSPECIFIED) return

        val available = (MeasureSpec.getSize(heightMeasureSpec) - mapReserve()).coerceAtLeast(0)
        val fixedHeight = measuredHeight - viewport.measuredHeight
        val bodyHeight = (available - fixedHeight).coerceIn(0, viewport.measuredHeight)
        viewport.layoutParams.height = bodyHeight
        super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(available, MeasureSpec.AT_MOST))
    }
}
