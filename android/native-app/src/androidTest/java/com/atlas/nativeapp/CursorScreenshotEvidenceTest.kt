package com.atlas.nativeapp

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.PointF
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.*
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class CursorScreenshotEvidenceTest {
    private fun asset(name:String)=InstrumentationRegistry.getInstrumentation().context.assets
        .open("cursor-evidence/$name").use {checkNotNull(BitmapFactory.decodeStream(it))}
    @Test fun realFailedFrameHasVisibleArrowDespiteWhitePreCaptureCenterPixel() {
        val image=asset("recenter-frame.png");val icon=asset("cursor.png")
        try {
            assertEquals(Color.WHITE,image.getPixel(57,57))
            assertNotNull("Actual arrow and white disk must be visible within their View",
                CursorScreenshotEvidence.find(image,PointF(57f,57f),icon,0.0))
        }finally{image.recycle();icon.recycle()}
    }
    @Test fun missingCursorBlueRoadAndBlueBlockCannotSatisfyArrowEvidence() {
        val icon=asset("cursor.png")
        val image=Bitmap.createBitmap(icon.width,icon.height,Bitmap.Config.ARGB_8888)
        try {
            val canvas=Canvas(image);val paint=Paint().apply {color=Color.rgb(49,94,251)}
            val center=PointF(icon.width/2f,icon.height/2f)
            image.eraseColor(Color.WHITE)
            assertNull(CursorScreenshotEvidence.find(image,center,icon,0.0))
            canvas.drawRect(center.x-6,0f,center.x+6,image.height.toFloat(),paint)
            assertNull("A blue road is not a navigation arrow",CursorScreenshotEvidence.find(image,center,icon,0.0))
            image.eraseColor(paint.color)
            assertNull("A blue rectangle has no white disk/arrow shape",CursorScreenshotEvidence.find(image,center,icon,0.0))
            image.eraseColor(Color.WHITE)
            canvas.drawBitmap(icon,-icon.width*.5f,0f,null)
            assertNull("An arrow outside the cursor View is invalid",CursorScreenshotEvidence.find(image,center,icon,0.0))
        }finally{image.recycle();icon.recycle()}
    }
}
