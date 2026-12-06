package com.atlas.nativeapp

import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.PointF
import kotlin.math.*

/** Screenshot and View properties are delivered by different frame pipelines.
 * Require the actual opaque arrow AND white disk, within its own View bounds,
 * rather than sampling one pre-capture pixel that can land in the arrow's notch.
 * Does not move, pause, redraw or replace the application's cursor.
 */
internal object CursorScreenshotEvidence {
    private fun kind(color:Int):Int = when {
        Color.blue(color)>180 && Color.red(color)<120 && Color.green(color)<170 -> 1
        Color.red(color)>230 && Color.green(color)>230 && Color.blue(color)>230 -> 2
        else -> 0
    }
    fun find(screenshot:Bitmap,center:PointF,icon:Bitmap,bearing:Double):PointF? {
        data class Sample(val x:Double,val y:Double,val color:Int)
        val samples=mutableListOf<Sample>()
        val angle=Math.toRadians(bearing);val c=cos(angle);val s=sin(angle)
        val side=icon.width;val half=side/2.0
        // The opaque disk radius is .34 of the actual asset. Ignore its AA
        // edge and every color boundary; samples are stable under subpixels.
        for(y in 3 until side-3 step 4)for(x in 3 until side-3 step 4) {
            if(hypot(x-half,y-half)>side*.32)continue
            val color=kind(icon.getPixel(x,y))
            if(color==0 || Color.alpha(icon.getPixel(x,y))!=255)continue
            if((-2..2).any { dy -> (-2..2).any { dx ->kind(icon.getPixel(x+dx,y+dy))!=color } })continue
            val dx=x-half;val dy=y-half
            samples.add(Sample(dx*c-dy*s,dx*s+dy*c,color))
        }
        require(samples.count {it.color==1}>10 && samples.count {it.color==2}>10)
        // A whole opaque disk must remain within the expected View, not an
        // arbitrary screen-wide search that could mistake a blue route for it.
        val margin=floor(side*(.5-.34)).toInt()
        for(dy in -margin..margin)for(dx in -margin..margin) {
            val cx=center.x+dx;val cy=center.y+dy
            val matches=samples.count {
                val x=(cx+it.x).roundToInt();val y=(cy+it.y).roundToInt()
                x in 0 until screenshot.width && y in 0 until screenshot.height &&
                    kind(screenshot.getPixel(x,y))==it.color
            }
            if(matches>=ceil(samples.size*.98).toInt())return PointF(cx,cy)
        }
        return null
    }
}
