// Offline unit tests for bot_empires_vehicle_context_steer.h (rcbot_empires_vehicle_context_steer).
#include "bot_empires_vehicle_context_steer.h"

#include <cstdio>

namespace
{
using namespace EmpiresContextSteer;

int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

bool Near(float a, float b, float eps = 1.0f)
{
	return std::fabs(Normalize(a - b)) <= eps;
}

void Fill(float (&d)[kSlots], float v)
{
	for (float& x : d)
		x = v;
}

void TestSlots()
{
	Expect(Near(SlotOffset(0), 0.0f), "slot 0 is straight ahead");
	Expect(Near(SlotOffset(4), 90.0f), "slot 4 is left");
	Expect(Near(SlotOffset(12), -90.0f), "slot 12 is right");
	Expect(Near(SlotYaw(170.0f, 1), -167.5f), "slot yaw wraps");
}

void TestOpenFieldKeepsDesired()
{
	float d[kSlots];
	Fill(d, 0.0f);
	const Result r = Choose(0.0f, 37.0f, d, 0.0f, false, 0.0f);
	Expect(r.slot == -1 && Near(r.yaw, 37.0f, 0.01f) && !r.blocked, "free route direction is returned unchanged");
}

void TestAvoidsBlockedDesired()
{
	float d[kSlots];
	Fill(d, 0.0f);
	// Wall ahead and to the right: slots 0, 15, 14, 13 blocked; desired -30 (right).
	d[0] = d[15] = d[14] = d[13] = 1.0f;
	const Result r = Choose(0.0f, -30.0f, d, 1.0f, false, 0.0f);
	Expect(r.slot == 1, "takes the nearest free slot left of the wall");
	Expect(!r.blocked, "not blocked while a forward slot is free");
}

void TestPrefersLessDanger()
{
	float d[kSlots];
	Fill(d, 0.0f);
	d[0] = 0.7f; // grazing straight ahead
	const Result r = Choose(0.0f, 0.0f, d, 0.7f, false, 0.0f);
	Expect(r.slot == 1 || r.slot == 15, "a little off the scraping line beats the scraping line");
}

void TestAllForwardBlocked()
{
	float d[kSlots];
	Fill(d, 1.0f);
	d[8] = 0.0f; // only straight back is free
	const Result r = Choose(0.0f, 10.0f, d, 1.0f, false, 0.0f);
	Expect(r.blocked && r.slot == -1 && Near(r.yaw, 10.0f, 0.01f), "all forward slots blocked hands over to reversing");
}

void TestSmoothing()
{
	float d[kSlots];
	Fill(d, 0.0f);
	d[0] = 1.0f; // symmetric choice between slot 1 and slot 15
	const Result left = Choose(0.0f, 0.0f, d, 1.0f, true, 30.0f);
	const Result right = Choose(0.0f, 0.0f, d, 1.0f, true, -30.0f);
	Expect(left.slot == 1 && right.slot == 15, "ties follow the previous choice");
}

void TestEntryAim()
{
	// Passage at the origin, driven south (-90). From north-east the aim swings onto the axis line.
	const float far = EntryAim(300.0f, 600.0f, 0.0f, 0.0f, -90.0f, 300.0f);
	Expect(far < -120.0f && far > -175.0f, "off-axis approach aims west of the passage line first");
	// On the axis line it drives straight through.
	const float on = EntryAim(0.0f, 400.0f, 0.0f, 0.0f, -90.0f, 300.0f);
	Expect(Near(on, -90.0f), "on the axis line straight through");
	// Beside the axis the merge angle is flat (atan(lateral / lead)).
	const float merge = EntryAim(100.0f, 600.0f, 0.0f, 0.0f, -90.0f, 300.0f);
	Expect(Near(merge, -90.0f - 18.4f, 1.0f), "100 off the axis merges at about 18 degrees");
	// Past the passage it keeps following the axis.
	const float past = EntryAim(100.0f, -50.0f, 0.0f, 0.0f, -90.0f, 300.0f);
	Expect(std::fabs(Normalize(past + 90.0f)) < 45.0f, "past the passage still along the axis");
}

void TestPassageAimHandoff()
{
	const float first = BlendPassageAim(-79.0f, -103.0f, 977.0f);
	const float second = BlendPassageAim(-80.0f, -104.0f, 819.0f);
	Expect(first < -79.0f && second > -104.0f && std::fabs(second - first) < 10.0f,
		"Coast approach begins alignment early and avoids the 25-degree target jump");
	Expect(Near(BlendPassageAim(170.0f, -170.0f, 850.0f), 180.0f),
		"blend takes the short turn across the yaw boundary");
	Expect(Near(BlendPassageAim(20.0f, 55.0f, 0.0f), 20.0f) &&
		Near(BlendPassageAim(20.0f, 55.0f, 250.0f), 55.0f),
		"alignment reaches full weight on approach and blends back to the route at the anchor");
}

void TestPolylineCurveSpeed()
{
	const TurnProfile apc = ProfileForChassis(1);
	const TurnProfile heavy = ProfileForChassis(5);
	const TurnProfile light = ProfileForChassis(2);

	// Straight route: no cap.
	const Point2D straight[] = {{300, 0}, {700, 0}, {1200, 0}, {1800, 0}};
	Expect(PolylineCurveSpeed({0, 0}, straight, 4, 0, apc) == 0.0f, "straight route has no speed cap");

	// Gentle bend (~14 deg): no cap.
	const Point2D gentle[] = {{500, 0}, {1000, 125}, {1500, 250}};
	Expect(PolylineCurveSpeed({0, 0}, gentle, 3, 0, apc) == 0.0f, "gentle bend stays uncapped");

	// Sharp 90-degree turn 400 HU ahead: caps APC below cruising speed (~620) and Heavy lower than Light.
	const Point2D turn90[] = {{400, 0}, {400, 600}, {400, 1200}};
	const float apc90 = PolylineCurveSpeed({0, 0}, turn90, 3, 0, apc);
	const float heavy90 = PolylineCurveSpeed({0, 0}, turn90, 3, 0, heavy);
	const float light90 = PolylineCurveSpeed({0, 0}, turn90, 3, 0, light);
	Expect(apc90 > 200.0f && apc90 < 520.0f, "90-degree corner 400 HU ahead slows APC");
	Expect(heavy90 < apc90 && apc90 < light90, "heavier chassis gets lower curve cap");

	// 110-degree bend split across 4 short navmesh segments (~27 deg each), apex ~430 HU ahead:
	// old per-segment cosine<0.90 missed this completely; arc-length Menger curvature slows the APC.
	const Point2D splitBend[] = {
		{150, 0}, {280, 50}, {370, 160}, {390, 300}, {360, 500}, {330, 900},
	};
	const float splitCap = PolylineCurveSpeed({0, 0}, splitBend, 6, 0, apc);
	Expect(splitCap > 180.0f && splitCap < 480.0f, "multi-segment 110-degree bend slows APC");

	// Farther turn allows higher current speed than a close turn.
	const Point2D far90[] = {{1100, 0}, {1100, 600}, {1100, 1200}};
	const float farCap = PolylineCurveSpeed({0, 0}, far90, 3, 0, apc);
	Expect(farCap > apc90 + 150.0f, "distant corner allows higher speed until braking zone");

	// Wave 4: Navmesh portal zigzag (+/-55 HU) along a straight road must NOT throttle cruising speed!
	const Point2D zigzagStraight[] = {
		{150, 55}, {300, -50}, {450, 55}, {600, -45}, {900, 20}, {1300, 0}, {1800, 0}
	};
	Expect(PolylineCurveSpeed({0, 0}, zigzagStraight, 7, 0, apc) == 0.0f,
		"navmesh portal zigzag within half-lane stays at full cruising speed");
	Expect(PolylineCurveSpeed({0, 0}, zigzagStraight, 7, 0, heavy) == 0.0f,
		"heavy tank ignores small navmesh zigzag on straight road");
}

void TestPassageApproachSpeed()
{
	const TurnProfile apc = ProfileForChassis(1);
	// Aligned on the gate axis with reasonable clearance: no slowdown.
	Expect(PassageApproachSpeed(0.0f, -500.0f, 90.0f, 0.0f, 0.0f, 90.0f, 200.0f, apc) == 0.0f,
		"aligned driver passes wide enough gate without cap");
	// Approaching 45 deg off-axis 400 HU before the gate: brakes toward entry speed.
	const float offCap = PassageApproachSpeed(-300.0f, -300.0f, 20.0f, 0.0f, 0.0f, 90.0f, 200.0f, apc);
	Expect(offCap > 180.0f && offCap < 420.0f, "off-axis approach slows down before gate");
	// Much closer off-axis slows down even more.
	const float closeCap = PassageApproachSpeed(-150.0f, -150.0f, 20.0f, 0.0f, 0.0f, 90.0f, 200.0f, apc);
	Expect(closeCap < offCap && closeCap <= 220.0f, "close off-axis approach reaches low entry speed");
	// Already past the gate: no cap.
	Expect(PassageApproachSpeed(0.0f, 80.0f, 45.0f, 0.0f, 0.0f, 90.0f, 100.0f, apc) == 0.0f,
		"past the gate releases the cap");
	// Very tight gap (< 120 free) caps modestly even when aligned.
	const float tightCap = PassageApproachSpeed(0.0f, -250.0f, 90.0f, 0.0f, 0.0f, 90.0f, 40.0f, apc);
	Expect(tightCap > 250.0f && tightCap < 420.0f, "very tight passage moderates speed");

	// Chassis brake decel grading: heavy brakes earlier than light at the same approach distance.
	const TurnProfile light = ProfileForChassis(2);
	const TurnProfile heavy = ProfileForChassis(5);
	const float lightPass = PassageApproachSpeed(-300.0f, -500.0f, 20.0f, 0.0f, 0.0f, 90.0f, 200.0f, light, light.brakeDecel);
	const float heavyPass = PassageApproachSpeed(-300.0f, -500.0f, 20.0f, 0.0f, 0.0f, 90.0f, 200.0f, heavy, heavy.brakeDecel);
	Expect(heavyPass < lightPass - 30.0f, "heavy chassis gets lower passage approach cap than light");
}

void TestTwoStageBrakingAndHeadingCap()
{
	const TurnProfile jeep = ProfileForChassis(0);
	const TurnProfile heavy = ProfileForChassis(5);

	// Heading-error cap: small error = no cap; heavy is capped lower than jeep at 45 deg.
	Expect(HeadingErrorSpeedCap(30.0f, heavy) == 0.0f, "small heading error has no cap");
	const float jeep45 = HeadingErrorSpeedCap(45.0f, jeep);
	const float heavy45 = HeadingErrorSpeedCap(45.0f, heavy);
	Expect(jeep45 > 450.0f && heavy45 < 320.0f && heavy45 < jeep45, "heading-error cap scales by chassis agility");

	// Two-stage braking on open road around curveSpeed = 400 (coastBand = 50):
	// Below cap (300): throttles smoothly (> 0).
	const float accel = RegulateCurveThrottle(1.0f, 300.0f, 400.0f, false);
	Expect(accel > 0.7f && accel <= 1.0f, "accelerates smoothly well below curve cap");
	// Stage 1: slightly over cap (+40 <= 50): coasts (exact 0.0), no brake stab!
	Expect(RegulateCurveThrottle(1.0f, 440.0f, 400.0f, false) == 0.0f, "stage 1 coasts smoothly within open coast band");
	// Stage 2: moderately over cap (+80 > 50): gentle proportional brake (lighter than old -0.6).
	const float gentleBrake = RegulateCurveThrottle(1.0f, 480.0f, 400.0f, false);
	Expect(gentleBrake < -0.29f && gentleBrake > -0.50f, "stage 2 starts with gentle proportional brake");
	// Stage 2: far over cap (+300): strong braking up to -0.85.
	const float hardBrake = RegulateCurveThrottle(1.0f, 700.0f, 400.0f, false);
	Expect(hardBrake <= -0.80f && hardBrake >= -0.86f, "stage 2 ramps up to strong braking on large overspeed");

	// Tight passage / precise gate approach (coastBand = 18): coasts only very near cap, brakes early!
	Expect(RegulateCurveThrottle(1.0f, 415.0f, 400.0f, true) == 0.0f, "tight passage coasts within 18 HU/s");
	const float tightBrake = RegulateCurveThrottle(1.0f, 425.0f, 400.0f, true);
	Expect(tightBrake < -0.29f && tightBrake > -0.40f, "tight passage actively brakes at +25 HU/s where open road coasts");

	{
		PivotWatch w;
		Expect(!w.update(true, 170.0f, 10.0f), "pivot watch starts");
		Expect(!w.update(true, 172.0f, 12.0f), "pivot 2 s: wait");
		Expect(w.update(true, -188.0f, 12.6f), "pivot 2 degrees in 2.6 s: stalled");
		Expect(!w.update(true, 172.0f, 13.0f), "pivot reported once");
		Expect(!w.update(true, -175.0f, 15.6f), "pivot turned 13 degrees over the 180 seam: fine");
		Expect(!w.update(false, -175.0f, 30.0f) && !w.update(true, -175.0f, 31.0f), "pivot end resets");
		BackTurnWatch b;
		b.start(0, 0, 10); b.start(20, 0, 13);
		Expect(b.alignedDegrees() == 45.0f && !b.stalled(), "two back-turns: normal (45 deg)");
		b.start(0, 10, 16);
		Expect(b.alignedDegrees() == 25.0f && !b.stalled(), "third back-turn: turn further");
		b.start(0, 0, 19); b.start(0, 0, 22);
		Expect(b.stalled(), "fifth back-turn: stuck");
		b.start(500, 0, 25);
		Expect(b.count == 1, "elsewhere: starts over");
		Expect(ChooseFreeMove(1, true, true, true) == FreeMove::PUSH, "first stuck: keep the throttle down");
		Expect(ChooseFreeMove(2, true, true, true) == FreeMove::REVERSE, "second stuck: back up");
		Expect(ChooseFreeMove(1, false, true, true) == FreeMove::REVERSE, "vehicle or building ahead: back up");
		Expect(ChooseFreeMove(2, true, true, false) == FreeMove::PUSH, "nothing behind: push");
		Expect(ChooseFreeMove(1, true, false, false) == FreeMove::NONE, "edges both ways: stay");
	}
	// Safety check for stuck detection (slowSince): near-standstill (< 80 u/s) NEVER coasts or brakes!
	Expect(RegulateCurveThrottle(1.0f, 0.0f, 160.0f, false) == 1.0f, "standstill keeps full throttle for slowSince");
	Expect(RegulateCurveThrottle(0.5f, 35.0f, 160.0f, true) == 0.5f, "stuck speed (< 40) never drops throttle to 0 even at tight passage");
	Expect(RegulateCurveThrottle(1.0f, 79.0f, 160.0f, true) == 1.0f, "below 80 u/s never coasts");
}

void TestRepairPadApproachAndRampClimb()
{
	// Pad at (0, 0), open entrance at (500, 0) along +X axis.
	Expect(!PadEntryAligned(500.0f, 180.0f, 0.0f, 0.0f, 500.0f, 0.0f),
		"off-axis approach 180 HU beside ramp entry does not flip padInside early");
	Expect(PadEntryAligned(500.0f, 70.0f, 0.0f, 0.0f, 500.0f, 0.0f),
		"aligned approach within 110 HU lateral enters pad cleanly");
	Expect(PadEntryAligned(550.0f, 50.0f, 0.0f, 0.0f, 500.0f, 0.0f),
		"close entry point (< 130 HU) enters pad");
	Expect(!PadEntryAligned(500.0f, 110.0f, 0.0f, 0.0f, 500.0f, 0.0f),
		"110 HU lateral within 130 HU of entry stays unaligned");
	Expect(!PadEntryAligned(500.0f, 60.0f, 0.0f, 0.0f, 500.0f, 0.0f, 90.0f, 500.0f, true),
		"high-speed perpendicular pass across entry does not flip padInside early");
	Expect(PadEntryAligned(500.0f, 60.0f, 0.0f, 0.0f, 500.0f, 0.0f, 170.0f, 400.0f, true),
		"high-speed aligned approach toward pad flips padInside");
	Expect(PadEntryAligned(500.0f, 60.0f, 0.0f, 0.0f, 500.0f, 0.0f, 90.0f, 40.0f, true),
		"slow/stopped vehicle at entry may flip padInside and pivot on open ground");
	// Regression guard for 95..140 HU deadzone (Crossroads 182822: origin (818,-12418) vs entry (681,-12403)):
	// kPadEntryArriveRadiusHU must stay < 95 HU so any slowed tank inside arrive is guaranteed PadEntryAligned.
	Expect(kPadEntryArriveRadiusHU < 95.0f, "kPadEntryArriveRadiusHU strictly inside 95 HU lateral capture box");
	for (int deg = -180; deg < 180; deg += 45)
	{
		Expect(PadEntryAligned(681.0f + 60.0f, -12403.0f, 688.0f, -11212.0f, 681.0f, -12403.0f,
			static_cast<float>(deg), 40.0f, true),
			"any slowed tank inside kPadEntryArriveRadiusHU flips padInside=true without deadlocking");
	}
	Expect(!PadInsideStillAligned(600.0f, 180.0f),
		"overshoot > 150 HU lateral before ramp resets padInside");
	Expect(PadInsideStillAligned(1284.0f, 150.0f) && PadInsideStillAligned(764.0f, 160.0f),
		"long run-up: 150 HU off the axis is corrected on the way in");
	Expect(!PadInsideStillAligned(1284.0f, 300.0f), "far off the axis still starts over");

	// BE Heavy (260 HU/s^2): full speed with room, slow enough to stop when a tree stands close.
	Expect(ObstacleApproachSpeed(650.0f, 260.0f) > 600.0f, "no brake while there is room to stop");
	Expect(ObstacleApproachSpeed(212.0f, 260.0f) < 380.0f, "brakes hard 212 HU before a tree");
	Expect(ObstacleApproachSpeed(20.0f, 260.0f) == kObstacleCrawlSpeed, "crawls at the obstacle, never stops dead");
	Expect(PadInsideStillAligned(300.0f, 180.0f),
		"inside ramp range does not reset padInside");
	Expect(PadCenterlineLookahead(5.0f) == 260.0f,
		"centered vehicle uses smooth 260 HU centerline lookahead");
	Expect(PadCenterlineLookahead(60.0f) < 180.0f && PadCenterlineLookahead(95.0f) == 120.0f,
		"off-axis vehicle tightens centerline lookahead to merge before ramp");

	// Ramp climb throttle: Medium/Heavy tank slow on ramp gets >= 0.85 climbing torque (never stalls at 0.3).
	const float rampClimb = PadClimbThrottle(240.0f, 25.0f, 0.5f);
	Expect(rampClimb >= 0.84f, "slow Medium Tank on pad ramp gets strong climbing throttle");
	// Too fast while still off-axis before ramp slows down to center cleanly.
	Expect(PadClimbThrottle(550.0f, 160.0f, 0.8f, 65.0f) < 0.0f,
		"off-axis tank approaching ramp above 145 u/s brakes to straighten out");
	// Too fast near platform brakes gently.
	const float rampOverspeed = PadClimbThrottle(170.0f, 220.0f, 0.8f);
	Expect(rampOverspeed < 0.0f, "overspeed near pad platform brakes");
	// On platform center: stop dead.
	Expect(PadClimbThrottle(80.0f, 20.0f, 0.5f) == 0.0f, "on pad center at low speed holds throttle at 0");
	Expect(PadClimbThrottle(80.0f, 120.0f, 0.5f) < 0.0f, "rolling fast across pad center actively brakes");
}

void TestTightPassageFilterAndCruiseBoost()
{
	// Wave 4: Single roadside tree 150 HU to the left with open space on the right is NOT a tight passage.
	// APC width 140 (halfWidth 70), sideRayLen = 370.
	Expect(!IsTightPassage(150.0f, 370.0f, 370.0f, 140.0f),
		"lone roadside tree 150 HU beside an open lane does not trigger tight passage");
	Expect(!IsTightPassage(370.0f, 180.0f, 370.0f, 180.0f),
		"lone prop 180 HU beside a heavy tank with open opposite side stays uncapped");
	// Genuine Crossroads gate (pillars on BOTH sides, total width 300 < 180+260) IS a tight passage.
	Expect(IsTightPassage(140.0f, 160.0f, 390.0f, 180.0f),
		"two-sided gate opening triggers tight passage safety");
	// Single obstacle grazing right beside the hull (< halfWidth + 55) still triggers protection.
	Expect(IsTightPassage(110.0f, 370.0f, 370.0f, 140.0f),
		"obstacle grazing within halfWidth+55 triggers tight passage protection");
	// Wide valley with walls 280 HU on each side (total 560 > 140+260=400) is NOT tight.
	Expect(!IsTightPassage(280.0f, 280.0f, 370.0f, 140.0f),
		"wide 560 HU corridor stays uncapped");

	// Wave 4: Straight-line cruise boost gate.
	CruiseBoostInput b;
	b.enabled = true;
	b.onRoute = true;
	b.headingSafe = true;
	b.absHeadingErrDeg = 4.0f;
	b.throttleFraction = 1.0f;
	b.forwardSpeed = 280.0f;
	b.curveSpeedCap = 0.0f;
	b.remainingRouteDist = 1400.0f;
	Expect(ShouldCruiseBoost(b), "clear aligned long straight activates cruise boost");
	b.atPassage = true;
	Expect(!ShouldCruiseBoost(b), "approaching tight passage disables boost");
	b.atPassage = false;
	b.curveSpeedCap = 450.0f;
	Expect(!ShouldCruiseBoost(b), "upcoming curve cap disables boost");
	b.curveSpeedCap = 0.0f;
	b.friendlyAhead = true;
	Expect(!ShouldCruiseBoost(b), "friendly vehicle ahead disables boost");
	b.friendlyAhead = false;
	b.isCommanderCV = true;
	Expect(!ShouldCruiseBoost(b), "commander CV does not cruise boost");
	b.isCommanderCV = false;
	b.absHeadingErrDeg = 18.0f;
	Expect(!ShouldCruiseBoost(b), "misaligned heading disables boost");
}

void TestStrictVehicleNarrowRampBlocking()
{
	VehicleNavStepCheck step;
	// Mid-route narrow ramp area is hard-blocked on Pass 1.
	step.areaNarrow = true;
	step.fromAreaNarrow = false;
	step.distToStart2D = 2000.0f;
	step.distToGoal2D = 2000.0f;
	step.climbInclineTan = 0.15f;
	Expect(ShouldHardBlockVehicleStep(step), "TODO45-1 mid-route narrow ramp area is hard-blocked");

	// Wide open road / vehicle gate passes cleanly.
	step.areaNarrow = false;
	Expect(!ShouldHardBlockVehicleStep(step), "TODO45-2 wide road / gate area passes");

	// Steep wall climb (> 33 deg) is hard-blocked even on a wide area.
	step.climbInclineTan = 0.72f;
	Expect(ShouldHardBlockVehicleStep(step), "TODO45-3 steep >33 deg climb is hard-blocked");

	// Near start or goal keeps tight factory/pad exits passable.
	step.areaNarrow = true;
	step.climbInclineTan = 0.10f;
	step.distToStart2D = 250.0f;
	Expect(!ShouldHardBlockVehicleStep(step), "TODO45-4 narrow area near start stays passable");
	step.distToStart2D = 2000.0f;
	step.distToGoal2D = 250.0f;
	Expect(!ShouldHardBlockVehicleStep(step), "TODO45-5 narrow area near goal stays passable");

	// Exiting a narrow area back onto wide ground is always permitted.
	step.distToGoal2D = 2000.0f;
	step.fromAreaNarrow = true;
	step.areaNarrow = false;
	Expect(!ShouldHardBlockVehicleStep(step), "TODO45-6 exiting narrow area to wide ground passes");
}

void TestSmoothSteeringPushFreeAndBackTurnHysteresis()
{
	// TODO 44: pushUseful blocked on vertical walls (normal_z < 0.5) and solid buildings/physboxes.
	Expect(!IsPushFreeUseful(true, false, false, true, 0.05f, false, false),
		"TODO44-1 vertical world/prop wall blocks push-free");
	Expect(!IsPushFreeUseful(true, false, false, true, 0.90f, false, true),
		"TODO44-2 solid building/physbox blocks push-free");
	Expect(!IsPushFreeUseful(true, false, false, false, 1.0f, true, false),
		"TODO44-3 vehicle ahead blocks push-free");
	Expect(IsPushFreeUseful(true, false, false, true, 0.80f, false, false),
		"TODO44-4 gentle slope allows push-free");
	Expect(IsPushFreeUseful(true, false, false, false, 1.0f, false, false),
		"TODO44-5 open ahead allows push-free");

	// TODO 44: back-turn exit hysteresis rejects 1-tick sawing flickers while respecting rear safety.
	bool aligned = false;
	Expect(!BackTurnShouldFinish(0.05f, 4.0f, 22.0f, 45.0f, true, true, 3.0f, &aligned) && !aligned,
		"TODO44-6 1-tick edge flicker does not terminate back-turn immediately");
	Expect(BackTurnShouldFinish(0.60f, 60.0f, 35.0f, 45.0f, true, true, 3.0f, &aligned) && aligned,
		"TODO44-7 committed back-turn finishes cleanly once aligned (<45 deg)");
	Expect(BackTurnShouldFinish(0.05f, 0.0f, 90.0f, 45.0f, false, false, 3.0f, &aligned) && !aligned,
		"TODO44-8 unsafe rear always aborts back-turn immediately");

	// TODO 44: speed-adaptive smooth steering curve.
	Expect(SmoothSteerInput(1.5f, 400.0f, false) == 0.0f, "TODO44-9 small heading error inside deadband yields 0");
	const float slowSteer = std::fabs(SmoothSteerInput(15.0f, 150.0f, false));
	const float fastSteer = std::fabs(SmoothSteerInput(15.0f, 600.0f, false));
	Expect(fastSteer > 0.0f && fastSteer < slowSteer, "TODO44-10 high speed softens small steering corrections");
	Expect(SmoothSteerInput(60.0f, 400.0f, false) == -1.0f && SmoothSteerInput(-60.0f, 400.0f, false) == 1.0f,
		"TODO44-11 large error reaches full lock");

	// TODO 44: continuous sub-slot interpolation shifts smoothly between safe adjacent slots.
	float d[kSlots];
	Fill(d, 0.0f);
	d[0] = 0.50f; // mild danger straight ahead (< 0.65, so both neighbors of slot 1 are safe)
	d[15] = 0.55f;
	const Result interp = Choose(0.0f, 10.0f, d, 0.50f, false, 0.0f);
	Expect(interp.slot == 1 && !Near(interp.yaw, SlotYaw(0.0f, 1), 0.1f),
		"TODO44-12 Choose interpolates continuously off exact 22.5-deg slot center when neighbors are safe");

	// Edge handbrake holds CV/vehicle on cliff slope when !headingSafe even if rearSafe is true
	// (e.g. during cvBackNext cooldown on Palmbay), and releases during active reverse back-turn.
	Expect(ShouldHoldEdgeHandbrake(true, false, true, true, false, false, 0.0f, 25.0f),
		"EDGE-1 holds handbrake when creeping downhill toward cliff during cooldown");
	Expect(ShouldHoldEdgeHandbrake(true, false, true, true, false, false, -200.0f, 10.0f),
		"EDGE-2 holds handbrake when braking at cliff edge");
	Expect(!ShouldHoldEdgeHandbrake(true, false, true, true, false, true, -368.0f, -20.0f),
		"EDGE-3 releases handbrake during active back-turn reverse");
	Expect(!ShouldHoldEdgeHandbrake(true, true, true, true, false, false, 0.0f, 25.0f),
		"EDGE-4 does not hold handbrake when heading is safe");
	Expect(ShouldHoldEdgeHandbrake(false, false, false, false, false, false, 0.0f, 10.0f),
		"EDGE-5 keeps legacy no-rearSafe hold even when edgeHandbrake cvar is off");
	Expect(!ShouldHoldEdgeHandbrake(true, false, true, true, false, true, -368.0f, 0.0f),
		"EDGE-6 releases handbrake during stuck-reverse from standstill at a wall when rear is safe");
	Expect(ShouldHoldEdgeHandbrake(true, false, false, true, false, true, -368.0f, 0.0f),
		"EDGE-7 keeps handbrake when activeReverse has unsafe rear");
	Expect(!ShouldHoldEdgeHandbrake(true, false, true, true, false, false, 0.0f, 0.0f, true),
		"EDGE-8 releases handbrake during stationary neutral turn when ground found (#80)");
	Expect(ShouldHoldEdgeHandbrake(true, false, true, true, false, false, 0.0f, 25.0f, true),
		"EDGE-9 keeps handbrake when creeping downhill (>12 HU/s) even if activeNeutralTurn is set");
	Expect(!ShouldHoldEdgeHandbrake(true, false, false, true, false, false, 0.0f, 0.0f, true),
		"EDGE-10 lets stationary grounded neutral turn pivot away even when !rearSafe (pure rotation)");
	Expect(ShouldHoldEdgeHandbrake(true, false, false, false, false, false, 0.0f, 0.0f, true),
		"EDGE-11 keeps handbrake when ungrounded (!found) even if activeNeutralTurn is set");

	// AP 5 (3.16b): Unidirectional moving-leader gate queue yield.
	Expect(ShouldYieldAtGateQueue(true, 320.0f, 0.94f, 0.85f, 120.0f, 1.0f),
		"GATE-4 yields behind moving same-direction leader in tight passage");
	Expect(!ShouldYieldAtGateQueue(true, 320.0f, 0.94f, -0.80f, 120.0f, 1.0f),
		"GATE-5 never yields mutually to head-on opposing vehicle");
	Expect(!ShouldYieldAtGateQueue(true, 320.0f, 0.94f, 0.85f, 10.0f, 1.0f),
		"GATE-6 never waits behind stationary/empty vehicle");
	Expect(!ShouldYieldAtGateQueue(true, 320.0f, 0.94f, 0.85f, 120.0f, 6.5f),
		"GATE-7 hard 6 s yield cap prevents deadlock");
}

void TestCurvedArcsPurePursuitAndThrottleCrawl()
{
	// TODO 48 Stage 2: Curved arc geometry signs (forward & reverse).
	CurvedArcPoint pts[4];
	Expect(SampleCurvedArc(0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 300.0f, 60.0f, 4, pts, 4) == 4,
		"TODO48-1 forward-left arc produces 4 samples");
	Expect(pts[3].x > 180.0f && pts[3].y > 50.0f && pts[3].headingDeg > 35.0f,
		"TODO48-2 forward-left curves into +X/+Y with +dYaw");

	Expect(SampleCurvedArc(0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 300.0f, 60.0f, 4, pts, 4) == 4,
		"TODO48-3 reverse nose-left arc produces 4 samples");
	Expect(pts[3].x < -180.0f && pts[3].y < -50.0f && pts[3].headingDeg > 35.0f,
		"TODO48-4 reverse nose-left swings tail into -X/-Y (right) while turning nose +dYaw");

	Expect(SampleCurvedArc(0.0f, 0.0f, 0.0f, -1.0f, -1.0f, 300.0f, 60.0f, 4, pts, 4) == 4,
		"TODO48-5 reverse nose-right arc produces 4 samples");
	Expect(pts[3].x < -180.0f && pts[3].y > 50.0f && pts[3].headingDeg < -35.0f,
		"TODO48-6 reverse nose-right swings tail into -X/+Y (left) while turning nose -dYaw");

	Expect(SampleCurvedArc(0.0f, 0.0f, 45.0f, 1.0f, 0.0f, 300.0f, 60.0f, 4, pts, 4) == 4 &&
		Near(pts[3].headingDeg, 45.0f, 0.1f),
		"TODO48-7 straight arc preserves heading");

	// Safe reverse steering around roadside boulders (emp_coast u27 regression).
	Expect(Near(SelectSafeReverseSteer(0.85f, 200.0f, 200.0f, 200.0f), 0.85f, 0.01f),
		"TODO48-8 keeps desired reverse steer when arc is clear");
	Expect(SelectSafeReverseSteer(0.85f, 30.0f, 210.0f, 120.0f) == 0.0f,
		"TODO48-9 switches to straight reverse when desired curved rear arc hits boulder");
	Expect(SelectSafeReverseSteer(0.85f, 30.0f, 40.0f, 220.0f) < -0.5f,
		"TODO48-10 switches to opposite open curved rear arc when desired & straight are blocked");

	// TODO 48 Stage 3: Pure-Pursuit continuous lookahead on a 90-degree bend & gate clamp.
	const Point2D bend[3] = {{300.0f, 0.0f}, {300.0f, 400.0f}, {300.0f, 900.0f}};
	Point2D pp;
	Expect(ComputePurePursuitTarget({0.0f, 0.0f}, bend, 3, 0, 2, 400.0f, pp),
		"TODO48-11 pure pursuit finds intersection on 90-deg bend");
	Expect(Near(pp.x, 300.0f, 2.0f) && pp.y > 240.0f && pp.y < 290.0f,
		"TODO48-12 pure pursuit smoothly leads around corner at exact lookahead circle (x=300, y~265)");
	Point2D clamped;
	Expect(ComputePurePursuitTarget({0.0f, 0.0f}, bend, 3, 0, 0, 250.0f, clamped) &&
		Near(clamped.y, 0.0f, 1.0f) && Near(clamped.x, 250.0f, 2.0f),
		"TODO48-13 stopIdx clamps lookahead before tight gate anchor");

	// TODO 48 Stage 3 + TODO 55: Hardened throttle-vs-actual-speed slope-crawl watch (2.6 s, < 55 HU/s, < 45 deg).
	ThrottleCrawlWatch cw;
	Expect(!cw.update(true, 1.0f, 0.0f, 0.0f, 0.0f, 10.0f), "TODO48-14 crawl watch starts");
	Expect(!cw.update(true, 1.0f, 20.0f, 0.0f, 2.0f, 11.9f), "TODO48-15 1.9 s does not false-trigger on slow climb");
	Expect(cw.update(true, 1.0f, 35.0f, 5.0f, 4.0f, 12.7f),
		"TODO48-16 crawling 35 HU in 2.7 s under full throttle triggers crawl stall");
	Expect(!cw.update(true, 1.0f, 35.0f, 5.0f, 4.0f, 13.0f), "TODO48-17 fires once per window");
	Expect(!cw.update(true, 1.0f, 120.0f, 5.0f, 4.0f, 15.8f), "TODO48-18 healthy forward motion resets watch");
	Expect(!cw.update(true, 1.0f, 125.0f, 5.0f, 30.0f, 18.6f), "TODO48-19 active turning >= 18 deg resets watch");

	// TODO 55: ShouldArmThrottleCrawlWatch skips healthy climbs, turning, near-arrival, and combat.
	Expect(ShouldArmThrottleCrawlWatch(true, false, false, false, false, false, false, false,
		false, false, false, false, false, false, 400.0f, 450.0f, 30.0f, 15.0f, false),
		"TODO55-1 arms on aligned slow crawl (< 55 HU/s, < 45 deg)");
	Expect(!ShouldArmThrottleCrawlWatch(true, false, false, false, false, false, false, false,
		false, false, false, false, false, false, 400.0f, 450.0f, 70.0f, 15.0f, false),
		"TODO55-2 does NOT arm on normal 70 HU/s uphill climb");
	Expect(!ShouldArmThrottleCrawlWatch(true, false, false, false, false, false, false, false,
		false, false, false, false, false, false, 400.0f, 450.0f, 30.0f, 60.0f, false),
		"TODO55-3 does NOT arm while executing wide 60 deg turn");
	Expect(!ShouldArmThrottleCrawlWatch(true, false, false, false, false, false, false, false,
		false, false, false, false, false, false, 400.0f, 450.0f, 30.0f, 15.0f, true),
		"TODO55-4 does NOT arm near destination arrival");
	Expect(!ShouldArmThrottleCrawlWatch(true, false, false, false, false, false, false, false,
		false, false, false, false, false, true, 400.0f, 450.0f, 30.0f, 15.0f, false),
		"TODO55-5 does NOT arm during active combat target");
}
} // namespace

int main()
{
	TestSlots();
	TestOpenFieldKeepsDesired();
	TestAvoidsBlockedDesired();
	TestPrefersLessDanger();
	TestAllForwardBlocked();
	TestSmoothing();
	TestEntryAim();
	TestPassageAimHandoff();
	TestPolylineCurveSpeed();
	TestPassageApproachSpeed();
	TestTwoStageBrakingAndHeadingCap();
	TestRepairPadApproachAndRampClimb();
	TestTightPassageFilterAndCruiseBoost();
	TestStrictVehicleNarrowRampBlocking();
	TestSmoothSteeringPushFreeAndBackTurnHysteresis();
	TestCurvedArcsPurePursuitAndThrottleCrawl();
	if (g_failures != 0)
		return 1;
	std::printf("context steer tests passed\n");
	return 0;
}
