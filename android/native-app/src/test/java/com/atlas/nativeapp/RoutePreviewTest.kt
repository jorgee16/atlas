package com.atlas.nativeapp

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class RoutePreviewTest {
    @Test fun gpsLossFollowsRouteWithoutCreatingRealMovementOrArrival() {
        val route=JSONObject("""{"distanceMeters":3000,"points":[[-8,40],[-8,40.01],[-7.98,40.01]]}""")
        val g=JSONObject("""{"gpsFixTime":100,"along":50,"state":"normal","offRoute":3,"toManeuver":500,"seconds":180}""")
        val fix=Fix(Coordinate(40.0,-8.0),5.0,20.0,0.0,100.0,motionConfirmed=true,provider="gps")
        val gap=RouteGapPrediction.update(route,g,fix,110.0,false)!!
        assertEquals(250.0,gap.getDouble("along"),0.01)
        assertEquals(100.0,gap.getDouble("gpsFixTime"),0.0)
        assertTrue(gap.getBoolean("gpsLost"))
        assertTrue(RouteGapPrediction.protectGpsAnchor(fix,gap,fix.copy(provider="network",time=111.0)))
        assertFalse(RouteGapPrediction.protectGpsAnchor(fix,gap,fix.copy(time=111.0)))
        val later=RouteGapPrediction.update(route,gap,fix,159.0,false)!!
        assertEquals(1230.0,later.getDouble("along"),0.01)
        assertEquals(1,later.getInt("segment"))
        assertTrue(RouteGapPrediction.update(route,later,fix,161.0,false)!!.getBoolean("gpsHolding"))
        assertTrue(RouteGapPrediction.update(route,g,fix.copy(motionConfirmed=false),110.0,false)!!.getBoolean("gpsHolding"))
        assertTrue(RouteGapPrediction.update(route,g,fix,110.0,true)!!.getBoolean("gpsHolding"))
        assertEquals(50.0,g.getDouble("along"),0.0)
        val near=JSONObject(g.toString()).put("along",2950)
        assertEquals(2970.0,RouteGapPrediction.update(route,near,fix,110.0,false)!!.getDouble("along"),0.0)
        assertNull(RouteGapPrediction.predict(route,g.put("state","checking"),fix,110.0))
        assertNull(RouteGapPrediction.predict(route,g.put("state","reroute"),fix,110.0))
    }

    private fun route(paid: Boolean, seconds: Double, meters: Double, vararg edges: Int) =
        JSONObject().put("hasTolls",paid).put("durationSeconds",seconds)
            .put("distanceMeters",meters).put("edgeIndexes",JSONArray(edges.toList()))

    @Test fun estimatedPriceExplainsGraphMismatchOrUnreviewedEdges() {
        val input=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollPricing","estimate").put("tollAmount",1.48)
            .put("tollPricingReason","graph_hash")
        assertTrue(RouteChoices.previewTollDetails(input).contains("graph_hash"))
        assertEquals("estimated",RouteChoices.previewPrice(input).status)
        input.put("tollPricingReason","unreviewed_edge")
            .put("tollUnreviewedEdges",3).put("firstUnreviewedTollEdge",1234)
        assertTrue(RouteChoices.tollDiagnostic(input).contains("Unreviewed graph edges: 3"))
        assertTrue(RouteChoices.tollDiagnostic(input).contains("First unreviewed edge: 1234"))
    }

    @Test fun contradictoryEstimateIsHiddenWithoutChangingTheNativeQuote() {
        val input=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollPricing","estimate").put("tollAmount",1.48)
            .put("tollPricingReason","unreviewed_edge")
            .put("confirmedFixedTollCurrency","EUR")
            .put("confirmedFixedTollFractionDigits",2)
            .put("confirmedFixedTollCharges",JSONArray()
                .put(JSONObject().put("road","A5").put("name","Carcavelos PV")
                    .put("pricing","exact").put("amount",1.60))
                .put(JSONObject().put("road","A9").put("pricing","estimate").put("amount",2.0)))
        assertEquals("€ 1,60",RouteChoices.confirmedSubtotal(input))
        val crossing=RouteChoices.confirmedFixedDetails(input).single()
        assertEquals("Carcavelos PV",crossing.name)
        assertEquals("€ 1,60",crossing.price.value)
        assertEquals("Confirmed",crossing.price.status)
        assertEquals(1.48,input.getDouble("tollAmount"),0.0001)
        assertEquals("—",RouteChoices.previewPrice(input).value)
        assertTrue(RouteChoices.previewTollDetails(input).contains("lower than the confirmed charges"))
        assertFalse(RouteChoices.verifiedFree(input))
        assertTrue(RouteChoices.tollDetails(input).isEmpty())
    }

    @Test fun partialChargesNeverReplaceAnUnavailableTotal() {
        val route=JSONObject().put("hasTolls",true).put("tollPricing","unavailable")
            .put("confirmedFixedTollCurrency","EUR")
            .put("confirmedFixedTollCharges",JSONArray().apply {
                for (value in listOf(1.60,0.30,-1.0))
                    put(JSONObject().put("road","A5").put("pricing","exact").put("amount",value))
            })
        assertEquals("€ 1,90",RouteChoices.confirmedSubtotal(route))
        assertEquals("—",RouteChoices.previewPrice(route).value)
        route.put("tollPricing","exact").put("tollAmount",1.90)
        assertNull(RouteChoices.confirmedSubtotal(route))
    }

    @Test fun ticketAndFixedEvidenceStaySeparateFromTheTripPrice() {
        val ticket=JSONObject().put("road","A1").put("entryName","Pombal").put("exitName","Estarreja")
            .put("pricing","exact").put("amount",4.25)
        val input=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollPricing","estimate").put("tollAmount",8.0)
            .put("confirmedTicketCurrency","EUR").put("confirmedTicketCharges",JSONArray().put(ticket))
        assertEquals("Pombal → Estarreja",RouteChoices.confirmedTicketDetails(input).single().name)
        assertEquals("€ 4,25",RouteChoices.confirmedSubtotal(input))
        input.put("confirmedFixedTollCurrency","EUR").put("confirmedFixedTollCharges",JSONArray()
            .put(JSONObject().put("road","A5").put("pricing","exact").put("amount",1.60)))
        assertEquals("€ 5,85",RouteChoices.confirmedSubtotal(input))
        assertEquals("≈ € 8,00",RouteChoices.previewPrice(input).value)
        input.put("tollAmount",5.5).put("tollRoads",JSONArray().put(JSONObject()
            .put("road","A1").put("amount",5.5).put("pricing","estimate")))
        assertEquals("—",RouteChoices.previewPrice(input).value)
        assertTrue(RouteChoices.tollDetails(input).isEmpty())
        input.put("confirmedTicketCurrency","GBP")
        assertNull(RouteChoices.confirmedSubtotal(input))
        input.put("confirmedTicketCurrency","EUR").put("confirmedTicketFractionDigits",0)
        assertNull(RouteChoices.confirmedSubtotal(input))
        ticket.remove("exitName")
        assertTrue(RouteChoices.confirmedTicketDetails(input).isEmpty())
        ticket.put("exitName","Estarreja").put("pricing","estimate")
        assertTrue(RouteChoices.confirmedTicketDetails(input).isEmpty())
    }

    @Test fun comparisonsNeverClaimSavingsFromEstimatedOrMissingPrices() {
        val fast=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollPricing","exact").put("tollAmount",5.0)
        val slower=route(true,900.0,12000.0,2).put("tollCurrency","EUR")
            .put("tollPricing","estimate").put("tollAmount",2.0)
        assertEquals("+5 min",RouteChoices.comparison(slower,fast))
        slower.put("tollPricing","exact")
        assertTrue(RouteChoices.comparison(slower,fast).contains("Save"))
        slower.put("tollCurrency","GBP")
        assertEquals("+5 min",RouteChoices.comparison(slower,fast))
        assertEquals("",RouteChoices.comparison(fast,fast))
    }
    @Test fun entryAndExitLabelsRequireBothExplicitVerifiedNames() {
        val fare=JSONObject().put("road","A3").put("entryName","Maia")
            .put("exitName","Braga Sul").put("amount",3.85).put("pricing","exact")
        val input=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollRoads",JSONArray().put(fare))
        val detail=RouteChoices.tollDetails(input).single()
        assertEquals("Maia",detail.entry)
        assertEquals("Braga Sul",detail.exit)
        assertEquals("Confirmed",detail.price.status)
        fare.put("pricing","estimate")
        assertNull(RouteChoices.tollDetails(input).single().entry)
        fare.put("pricing","exact").remove("exitName")
        assertNull(RouteChoices.tollDetails(input).single().entry)
    }
    @Test fun mixedTollEvidenceIsDisplayedEvenWhenTotalIsUnavailable() {
        val input=route(true,600.0,10000.0,1).put("tollCurrency","EUR")
            .put("tollPricing","unavailable").put("tollRoads",JSONArray()
                .put(JSONObject().put("road","A1").put("pricing","exact").put("amount",3.0))
                .put(JSONObject().put("road","A8").put("pricing","estimate").put("amount",2.0))
                .put(JSONObject().put("road","A9").put("pricing","unavailable")))
        val details=RouteChoices.previewTollDetails(input)
        assertTrue(details.contains("Toll price unavailable"))
        assertTrue(details.contains("A1 · € 3,00 · Confirmed"))
        assertTrue(details.contains("A8 · ≈ € 2,00 · Estimated"))
        assertTrue(details.contains("A9 · Price unavailable"))
    }
    @Test fun slowerFreeRouteIsNotRejectedAsAnExcessivePaidDetour() {
        val paid=route(true,2520.0,64400.0,1,2,3)
        val free=route(false,5280.0,73700.0,1,4,5)
        assertTrue(RouteChoices.acceptAlternative(free,listOf(paid),2520.0,64400.0))
        assertFalse(RouteChoices.acceptAlternative(
            route(true,10000.0,90000.0,6,7,8),listOf(paid),2520.0,64400.0))
    }

    @Test fun avoidingAShortTollBridgeStillCountsAsARealFreeAlternative() {
        val paid=route(true,600.0,10000.0,1,2,3,4,5,6,7,8,9,10)
        val free=route(false,900.0,11000.0,1,2,3,4,5,6,7,8,9,11)
        assertTrue(RouteChoices.acceptAlternative(free,listOf(paid),600.0,10000.0))
        assertTrue(RouteChoices.acceptAlternative(paid,listOf(free),900.0,11000.0))
        assertFalse(RouteChoices.acceptAlternative(paid,listOf(paid),600.0,10000.0))
        assertFalse(RouteChoices.acceptAlternative(
            route(false,600.0,11000.0,11).put("durationSeconds",JSONObject.NULL),listOf(paid),600.0,10000.0))
    }

    @Test fun paidPaidFreeOrderingPreservesNativeRouteKeysAndObjects() {
        val free=route(false,5280.0,73700.0,1).put("key",0)
        val first=route(true,2520.0,64400.0,2).put("key",1)
        val second=route(true,2700.0,66000.0,3).put("key",2)
        val shown=RouteChoices.previewOptions(listOf(free,first,second))
        assertEquals(listOf(first,second,free),shown)
        assertSame(free,shown.last())
        assertEquals(0,shown.last().getInt("key"))
        assertEquals(listOf(free),RouteChoices.previewOptions(listOf(free)))
    }

    @Test fun previewPricesArePlainAndNeverTurnUnknownIntoZero() {
        val paid=route(true,2520.0,64400.0,1).put("tollPricing","estimate")
            .put("tollAmount",5.8).put("tollCurrency","EUR")
            .put("tollPricingConfidence","low")
        assertTrue(RouteChoices.previewTollLabel(paid).startsWith("≈ "))
        assertTrue(RouteChoices.previewTollLabel(paid).contains("5,80"))
        assertTrue(RouteChoices.previewTollLabel(paid).endsWith("estimated"))
        assertTrue(RouteChoices.previewTollDetails(paid).contains("Low-confidence"))
        assertFalse(RouteChoices.previewTollLabel(paid).contains("confidence"))
        paid.put("tollPricing","exact")
        assertTrue(RouteChoices.previewTollLabel(paid).endsWith("· confirmed"))
        paid.put("tollAmount",JSONObject.NULL)
        assertEquals("Toll price unavailable",RouteChoices.previewTollLabel(paid))
        val unverified=route(false,600.0,10000.0,1)
        assertEquals("",RouteChoices.previewTollLabel(unverified))
        assertEquals("Recommended",RouteChoices.optionLabel(unverified,0))
        assertFalse(RouteChoices.verifiedFree(unverified))
        val partial=JSONObject(unverified.toString()).put("tolledMeters",100)
        assertEquals("Toll price unavailable",RouteChoices.previewTollLabel(partial))
        val crossing=JSONObject(unverified.toString()).put("confirmedFixedTollCharges",JSONArray().put(JSONObject()))
        assertTrue(RouteChoices.showTollInfo(crossing))
        assertFalse(RouteChoices.previewTollLabel(unverified).contains("0,00"))
        unverified.put("tollFreeVerified",true).put("tollCurrency","EUR")
        assertEquals("No tolls · € 0,00",RouteChoices.previewTollLabel(unverified))
    }

    @Test fun compactPriceStatesPreserveFinancialEvidenceAndOriginalRoute() {
        val original=route(true,900.0,14000.0,1,2).put("tollCurrency","EUR")
        for (pricing in listOf("exact","estimate","unavailable")) {
            for (amount in listOf(JSONObject.NULL,-1.0,0.0,1.6)) {
                val input=JSONObject(original.toString()).put("tollPricing",pricing).put("tollAmount",amount)
                val before=input.toString()
                val presentation=RouteChoices.previewPrice(input)
                assertEquals("Presentation must not rewrite navigation or financial evidence",before,input.toString())
                if (amount==1.6 && pricing!="unavailable") {
                    assertTrue(presentation.value.contains("1,60"))
                    assertEquals(if(pricing=="exact")"confirmed" else "estimated",presentation.status)
                } else if (amount==0.0 && pricing=="exact") {
                    assertEquals("No tolls",presentation.status)
                } else {
                    assertEquals("Unconfirmed zero must not look free","—",presentation.value)
                    assertEquals("Price unavailable",presentation.status)
                }
            }
        }
        val yen=JSONObject(original.toString()).put("tollCurrency","JPY").put("tollFractionDigits",0)
            .put("tollPricing","exact").put("tollAmount",250)
        assertTrue(RouteChoices.previewPrice(yen).value.contains("250"))
        assertFalse(RouteChoices.previewPrice(yen).value.contains("€"))
    }
}
