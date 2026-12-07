package com.atlas.nativeapp

internal object MapVisualStyle {
    const val STREETS="streets"
    const val STREETS_LIGHT="streets_light"
    const val STREETS_DARK="streets_dark"
    const val OUTDOOR="outdoor"
    const val SATELLITE="satellite"
    const val HYBRID="hybrid"
    fun valid(value:String)=value==STREETS || value==STREETS_LIGHT || value==STREETS_DARK || value==OUTDOOR || value==SATELLITE || value==HYBRID
    fun usesImagery(style:String,sourceMode:String)=
        isImagery(style) && sourceMode!=MapSourcePolicy.OFFLINE
    fun isImagery(style:String)=style==SATELLITE || style==HYBRID
    fun mapDark(style:String,themeDark:Boolean)=when(style){
        STREETS_LIGHT -> false
        STREETS_DARK -> true
        else -> themeDark
    }
}
