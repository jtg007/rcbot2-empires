// Offline unit tests for bot_empires_vehicle_retreat.h (SDK-free, C++17).
#include "bot_empires_vehicle_retreat.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace EmpiresVehicleRetreat;

namespace
{

int g_failures = 0;

void Check(bool cond, const char* expr, int line)
{
	if (!cond)
	{
		std::printf("FAIL [line %d]: %s\n", line, expr);
		++g_failures;
	}
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

bool Near(float a, float b, float eps = 1e-3f)
{
	return std::fabs(a - b) <= eps;
}

// ---------------------------------------------------------------------------
// Test 1: BE-East-Gate scenario (userid=8 veh=697, width=211, gate_free=97,
// heading=41 deg, retreat waypoint 128 deg behind):
// - Handbrake must stay OFF during neutral-turn pivot (side=-368).
// - pivot-blocked in tight corridor NEVER allows park -> starts reverse retreat.
// - Reverse steering has correct sign and holds sideMove=0 while forwardSpeed>35.
// - Ends cleanly with CLEAR_TO_TURN once breakout distance & turn radius are free.
// ---------------------------------------------------------------------------
void TestBeEastGateReverseRetreat()
{
	const float vehicleWidth = 211.0f;
	const float chassisMinTurnRadius = 310.0f;
	const float gateFreeTotal = 97.0f;
	const float leftClearGate = gateFreeTotal * 0.5f;
	const float rightClearGate = gateFreeTotal * 0.5f;
	const float headingDeg = 41.0f;
	const float routeYawErrDeg = 128.0f; // retreat waypoint 128 deg behind nose

	const bool inTight = IsInTightGateOrCorridor(
	    /*atPassageNow=*/true, /*ctxNarrow=*/true, /*distToGate=*/45.0f, vehicleWidth,
	    leftClearGate, rightClearGate, /*inFactoryBay=*/false);
	CHECK(inTight);
	CHECK(!HasTurnRadiusClearance(vehicleWidth, chassisMinTurnRadius, leftClearGate,
	                              rightClearGate, inTight));

	// During neutral-turn pivot (sideMove=-368), handbrake must NOT engage.
	CHECK(!ShouldApplyRetreatHandbrake(
	    /*retreating=*/true, /*parkValid=*/false, /*ammoWaiting=*/false,
	    /*arrivedAtRepairGoal=*/false, /*retreatReversing=*/false,
	    /*forwardMove=*/0.0f, /*sideMove=*/-368.0f, /*forwardSpeed=*/5.0f));
	CHECK(!ShouldApplyRetreatHandbrake(
	    /*retreating=*/true, /*parkValid=*/true, /*ammoWaiting=*/false,
	    /*arrivedAtRepairGoal=*/true, /*retreatReversing=*/false,
	    /*forwardMove=*/0.0f, /*sideMove=*/-368.0f, /*forwardSpeed=*/0.0f));

	ReverseRetreatState st;
	st.ResetForRetreatStart(100.0f, 87.0f, 180.0f);

	// pivot-blocked in the tight BE east gate must NEVER allow retreat-park.
	RetreatParkEntryInput parkIn;
	parkIn.now = 101.0f;
	parkIn.posX = 1000.0f;
	parkIn.posY = 2000.0f;
	parkIn.parkCount = 0;
	parkIn.inTightCorridor = inTight;
	parkIn.rearSafe = true;
	parkIn.rearLineClear = true;
	parkIn.pivotStalled = true;
	CHECK(EvaluateRetreatParkEntry(st, parkIn) == RetreatParkEntryAction::START_REVERSE_RETREAT);

	// Trigger check confirms reverse retreat should start.
	CHECK(ShouldStartReverseRetreat(st, 101.0f, /*retreating=*/true, /*commanderCV=*/false,
	                                /*padInside=*/false, /*parkValid=*/false,
	                                /*pivotStalled=*/true, inTight, routeYawErrDeg,
	                                /*rearSafe=*/true, /*rearLineClear=*/true));

	// Start reverse retreat from pivot-blocked state.
	StartReverseRetreat(st, 101.0f, 1000.0f, 2000.0f, /*fromPivotBlocked=*/true);
	CHECK(st.active);
	CHECK(st.corridorPivotBlocks == 1);
	CHECK(Near(st.until, 101.0f + kReverseRetreatMaxSeconds));

	// Rear heading for nose=41 deg is 221 deg == -139 deg.
	const float rearHeadingRad = NormalizeYawDeg(headingDeg + 180.0f) * 3.14159265f / 180.0f;

	// Step A: Vehicle still rolling forward (> 35 HU/s) -> brake first, sideMove MUST be 0.
	{
		ReverseRetreatStepInput step;
		step.now = 101.1f;
		step.posX = 1000.0f;
		step.posY = 2000.0f;
		step.headingDeg = headingDeg;
		step.forwardSpeed = 65.0f; // > kForwardBrakeBeforeSteerSpeed (35)
		step.maxMove = 450.0f;
		// Rear target offset +20 deg CCW from rearHeading (-119 deg).
		const float targetRad = NormalizeYawDeg(headingDeg + 180.0f + 20.0f) * 3.14159265f / 180.0f;
		step.rearTargetX = step.posX + std::cos(targetRad) * 400.0f;
		step.rearTargetY = step.posY + std::sin(targetRad) * 400.0f;
		step.routeYawErrDeg = routeYawErrDeg;
		step.vehicleWidth = vehicleWidth;
		step.chassisMinTurnRadius = chassisMinTurnRadius;
		step.leftClear = leftClearGate;
		step.rightClear = rightClearGate;
		step.inTightGate = true;
		step.retreating = true;
		step.arrivedAtGoal = false;
		step.rearSafe = true;
		step.rearLineClear = true;

		const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
		CHECK(r.keepActive);
		CHECK(r.endReason == ReverseEndReason::NONE);
		CHECK(Near(r.forwardMove, -450.0f));
		CHECK(Near(r.sideMove, 0.0f));
	}

	// Step B: Slowed down (forwardSpeed <= 35) -> reverse steering engages with correct sign.
	{
		ReverseRetreatStepInput step;
		step.now = 101.5f;
		step.posX = 1000.0f + std::cos(rearHeadingRad) * 70.0f;
		step.posY = 2000.0f + std::sin(rearHeadingRad) * 70.0f;
		step.headingDeg = headingDeg;
		step.forwardSpeed = -120.0f;
		step.maxMove = 450.0f;
		step.routeYawErrDeg = routeYawErrDeg;
		step.vehicleWidth = vehicleWidth;
		step.chassisMinTurnRadius = chassisMinTurnRadius;
		step.leftClear = leftClearGate;
		step.rightClear = rightClearGate;
		step.inTightGate = true;
		step.retreating = true;
		step.rearSafe = true;
		step.rearLineClear = true;

		// Positive rearErr (+19 deg -> half of 38 deg full lock) => positive sideMove.
		const float posErrRad = NormalizeYawDeg(headingDeg + 180.0f + 19.0f) * 3.14159265f / 180.0f;
		step.rearTargetX = step.posX + std::cos(posErrRad) * 400.0f;
		step.rearTargetY = step.posY + std::sin(posErrRad) * 400.0f;
		const ReverseRetreatStepResult rPos = StepReverseRetreat(st, step);
		CHECK(rPos.keepActive);
		CHECK(Near(rPos.forwardMove, -450.0f));
		CHECK(rPos.sideMove > 0.0f);
		CHECK(Near(rPos.sideMove, 0.5f * 450.0f, 1.0f));

		// Negative rearErr (-60 deg, clamped to -0.85) => negative sideMove.
		const float negErrRad = NormalizeYawDeg(headingDeg + 180.0f - 60.0f) * 3.14159265f / 180.0f;
		step.rearTargetX = step.posX + std::cos(negErrRad) * 400.0f;
		step.rearTargetY = step.posY + std::sin(negErrRad) * 400.0f;
		const ReverseRetreatStepResult rNeg = StepReverseRetreat(st, step);
		CHECK(rNeg.keepActive);
		CHECK(rNeg.sideMove < 0.0f);
		CHECK(Near(rNeg.sideMove, -0.85f * 450.0f, 1.0f));

		// Speed cap: faster backward than -280 HU/s -> forwardMove coasts to 0.
		step.forwardSpeed = -310.0f;
		const ReverseRetreatStepResult rCap = StepReverseRetreat(st, step);
		CHECK(rCap.keepActive);
		CHECK(Near(rCap.forwardMove, 0.0f));
	}

	// Step C: Backed out 280 HU (>= 260 HU), but still inside tight gate -> keep reversing.
	{
		ReverseRetreatStepInput step;
		step.now = 102.6f;
		step.posX = 1000.0f + std::cos(rearHeadingRad) * 280.0f;
		step.posY = 2000.0f + std::sin(rearHeadingRad) * 280.0f;
		step.headingDeg = headingDeg;
		step.forwardSpeed = -180.0f;
		step.maxMove = 450.0f;
		step.rearTargetX = step.posX + std::cos(rearHeadingRad) * 400.0f;
		step.rearTargetY = step.posY + std::sin(rearHeadingRad) * 400.0f;
		step.routeYawErrDeg = 120.0f;
		step.vehicleWidth = vehicleWidth;
		step.chassisMinTurnRadius = chassisMinTurnRadius;
		step.leftClear = leftClearGate;
		step.rightClear = rightClearGate;
		step.inTightGate = true;
		step.retreating = true;
		step.rearSafe = true;
		step.rearLineClear = true;

		const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
		CHECK(r.keepActive);
		CHECK(r.backedDist >= kReverseRetreatMinBreakoutDist);
	}

	// Step D: Cleared gate into open courtyard -> HasTurnRadiusClearance == true -> CLEAR_TO_TURN.
	{
		ReverseRetreatStepInput step;
		step.now = 103.2f;
		step.posX = 1000.0f + std::cos(rearHeadingRad) * 340.0f;
		step.posY = 2000.0f + std::sin(rearHeadingRad) * 340.0f;
		step.headingDeg = headingDeg;
		step.forwardSpeed = -160.0f;
		step.maxMove = 450.0f;
		step.rearTargetX = step.posX + std::cos(rearHeadingRad) * 400.0f;
		step.rearTargetY = step.posY + std::sin(rearHeadingRad) * 400.0f;
		step.routeYawErrDeg = 115.0f;
		step.vehicleWidth = vehicleWidth;
		step.chassisMinTurnRadius = chassisMinTurnRadius;
		step.leftClear = 260.0f;
		step.rightClear = 260.0f;
		step.inTightGate = false;
		step.retreating = true;
		step.rearSafe = true;
		step.rearLineClear = true;

		CHECK(HasTurnRadiusClearance(vehicleWidth, chassisMinTurnRadius, step.leftClear,
		                             step.rightClear, step.inTightGate));
		const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
		CHECK(!r.keepActive);
		CHECK(r.endReason == ReverseEndReason::CLEAR_TO_TURN);
		CHECK(!r.escalate);
		CHECK(!st.active);
		CHECK(st.corridorPivotBlocks == 0); // reset once cleared
	}
}

// ---------------------------------------------------------------------------
// Test 2: Passive Composite Armor Regen at 33 Hz (+6.0 HP/s, constant hull 87/250)
// + Engineer claim from 8000 HU vs. real Engineer healing (+30 HP/s / hull gain)
// + Park hold timeouts (20 s unclaimed, 30 s claimed, 45 s hard ceiling).
// ---------------------------------------------------------------------------
void TestPassiveRegenAndParkHoldTimeouts()
{
	// 2a. Continuous +6.0 HP/s composite armor regen at 33 Hz (dt = 0.03 s), hull constant 87.
	{
		ReverseRetreatState st;
		const float startTime = 200.0f;
		st.ResetForRetreatStart(startTime, 87.0f, 150.0f);

		float now = startTime;
		float total = 150.0f;
		const float dt = 0.03f;
		int falsePositives = 0;
		for (int i = 0; i < 1500; ++i) // 45 seconds at ~33.3 Hz
		{
			now += dt;
			total += 6.0f * dt; // +6.0 HP/s passive regen
			if (UpdateActiveRepairTimestamp(st, now, 87.0f, total, false))
				++falsePositives;
		}
		CHECK(falsePositives == 0);
		CHECK(Near(st.lastActiveRepairAt, startTime));

		// Park hold without engineer claim: holds at 19.9s, exits after 20s.
		CHECK(EvaluateRetreatParkHold(startTime + 19.9f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/false,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::HOLD);
		CHECK(EvaluateRetreatParkHold(startTime + 20.1f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/false,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::PARK_RETRY);
		CHECK(EvaluateRetreatParkHold(startTime + 20.1f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/kMaxRetreatParks, /*engineerClaimActive=*/false,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::ABORT_RETREAT);

		// Park hold WITH distant engineer claim (e.g. 8000 HU away): holds at 29.9s,
		// exits after 30s — NEVER stalls for 192.3s!
		CHECK(EvaluateRetreatParkHold(startTime + 29.9f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::HOLD);
		CHECK(EvaluateRetreatParkHold(startTime + 30.1f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::PARK_RETRY);
		CHECK(EvaluateRetreatParkHold(startTime + 30.1f, startTime, st.lastActiveRepairAt,
		                              /*parkCount=*/kMaxRetreatParks, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::ABORT_RETREAT);
	}

	// 2b. Quantized integer passive regen (+1 HP every 0.18 s == 5.56 HP/s) at 33 Hz.
	{
		ReverseRetreatState st;
		const float startTime = 300.0f;
		st.ResetForRetreatStart(startTime, 87.0f, 150.0f);

		float now = startTime;
		float total = 150.0f;
		int falsePositives = 0;
		for (int i = 1; i <= 600; ++i) // 18 seconds
		{
			now += 0.03f;
			if (i % 6 == 0) // +1 HP every 0.18s
				total += 1.0f;
			if (UpdateActiveRepairTimestamp(st, now, 87.0f, total, false))
				++falsePositives;
		}
		CHECK(falsePositives == 0);
		CHECK(Near(st.lastActiveRepairAt, startTime));
	}

	// 2c. Hard wall-clock ceiling at 45 s outside pad aura, even with active repair & claim.
	{
		const float parkSince = 400.0f;
		const float recentRepairAt = parkSince + 43.0f; // active repair only 2s ago
		CHECK(EvaluateRetreatParkHold(parkSince + 44.9f, parkSince, recentRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::HOLD);
		CHECK(EvaluateRetreatParkHold(parkSince + 45.0f, parkSince, recentRepairAt,
		                              /*parkCount=*/1, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::PARK_RETRY);
		CHECK(EvaluateRetreatParkHold(parkSince + 45.0f, parkSince, recentRepairAt,
		                              /*parkCount=*/kMaxRetreatParks, /*engineerClaimActive=*/true,
		                              /*insidePadAura=*/false, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::ABORT_RETREAT);

		// Inside pad aura with active repair or damage-cooldown grace: stays HOLD past 45s.
		CHECK(EvaluateRetreatParkHold(parkSince + 55.0f, parkSince, parkSince + 54.0f,
		                              /*parkCount=*/1, /*engineerClaimActive=*/false,
		                              /*insidePadAura=*/true, /*padDamageCooldownGrace=*/false) ==
		      RetreatParkHoldAction::HOLD);
		CHECK(EvaluateRetreatParkHold(parkSince + 55.0f, parkSince, parkSince,
		                              /*parkCount=*/3, /*engineerClaimActive=*/false,
		                              /*insidePadAura=*/true, /*padDamageCooldownGrace=*/true) ==
		      RetreatParkHoldAction::HOLD);
	}

	// 2d. Real Engineer repair at 33 Hz: armor-only +30 HP/s AND hull increase both detected!
	{
		ReverseRetreatState st;
		const float startTime = 500.0f;
		st.ResetForRetreatStart(startTime, 87.0f, 150.0f);

		float now = startTime;
		float total = 150.0f;
		bool detectedArmorRepair = false;
		for (int i = 0; i < 12; ++i) // 0.36 s window
		{
			now += 0.03f;
			total += 30.0f * 0.03f; // +30 HP/s armor repair, hull constant
			if (UpdateActiveRepairTimestamp(st, now, 87.0f, total, false))
				detectedArmorRepair = true;
		}
		CHECK(detectedArmorRepair);
		CHECK(st.lastActiveRepairAt > startTime);

		// Single-tick hull repair (+1.0 HP on a 0.03s tick) detected immediately.
		const float prevRepairAt = st.lastActiveRepairAt;
		now += 0.03f;
		total += 1.0f;
		CHECK(UpdateActiveRepairTimestamp(st, now, 88.0f, total, false));
		CHECK(Near(st.lastActiveRepairAt, now));
		CHECK(st.lastActiveRepairAt > prevRepairAt);
	}
}

// ---------------------------------------------------------------------------
// Test 3: Deterministic anti-pingpong
// - Repeated pivot-blocked without clearing -> ABORT_RETREAT (no pivot <-> park loop).
// - Re-entering park after park-retry at same spot -> ABORT_RETREAT.
// - Exceeding kMaxRetreatParks -> ABORT_RETREAT.
// ---------------------------------------------------------------------------
void TestAntiPingpong()
{
	// 3a. Repeated pivot-blocked in tight corridor without clearing turn radius.
	{
		ReverseRetreatState st;
		st.ResetForRetreatStart(600.0f, 90.0f, 160.0f);

		RetreatParkEntryInput in;
		in.now = 601.0f;
		in.posX = 500.0f;
		in.posY = 500.0f;
		in.parkCount = 0;
		in.inTightCorridor = true;
		in.rearSafe = true;
		in.rearLineClear = true;
		in.pivotStalled = true;

		// 1st pivot-blocked -> START_REVERSE_RETREAT.
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::START_REVERSE_RETREAT);
		StartReverseRetreat(st, in.now, in.posX, in.posY, /*fromPivotBlocked=*/true);
		CHECK(st.corridorPivotBlocks == 1);

		// Reverse retreat gets blocked from behind -> ends with REAR_BLOCKED + cooldown.
		ReverseRetreatStepInput step;
		step.now = 602.0f;
		step.posX = 500.0f;
		step.posY = 500.0f;
		step.retreating = true;
		step.rearSafe = false;
		step.rearLineClear = true;
		const ReverseRetreatStepResult r1 = StepReverseRetreat(st, step);
		CHECK(!r1.keepActive);
		CHECK(r1.endReason == ReverseEndReason::REAR_BLOCKED);
		CHECK(r1.escalate);
		CHECK(st.corridorPivotBlocks == 1);

		// During cooldown in tight corridor -> ABORT_RETREAT (never ALLOW_PARK).
		in.now = 604.0f;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ABORT_RETREAT);

		// After cooldown expires -> 2nd pivot-blocked -> START_REVERSE_RETREAT.
		in.now = 608.5f;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::START_REVERSE_RETREAT);
		StartReverseRetreat(st, in.now, in.posX, in.posY, /*fromPivotBlocked=*/true);
		CHECK(st.corridorPivotBlocks == 2);

		// Reverse retreat stalls (moved < 55 HU for >= 2.2 s) -> STALLED + cooldown.
		step.now = 610.8f;
		step.posX = 510.0f;
		step.posY = 500.0f;
		step.rearSafe = true;
		step.rearLineClear = true;
		step.routeYawErrDeg = 130.0f;
		const ReverseRetreatStepResult r2 = StepReverseRetreat(st, step);
		CHECK(!r2.keepActive);
		CHECK(r2.endReason == ReverseEndReason::STALLED);
		CHECK(r2.escalate);
		CHECK(st.corridorPivotBlocks == 2);

		// 3rd attempt even after cooldown expires: ABORT_RETREAT both in & out of corridor!
		in.now = 620.0f;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ABORT_RETREAT);
		in.inTightCorridor = false;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ABORT_RETREAT);
	}

	// 3b. Park-exit reentry lock & max park count cap.
	{
		ReverseRetreatState st;
		st.ResetForRetreatStart(700.0f, 100.0f, 180.0f);

		RetreatParkEntryInput in;
		in.now = 705.0f;
		in.posX = 1200.0f;
		in.posY = 2400.0f;
		in.parkCount = 1;
		in.inTightCorridor = false;
		in.rearSafe = true;
		in.rearLineClear = true;

		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ALLOW_PARK);

		// Vehicle exits park on park-retry at (1200, 2400) at t=725.
		st.RecordParkExit(1200.0f, 2400.0f, 725.0f);

		// Trying to park again nearby (< 350 HU) within 15 s -> ABORT_RETREAT.
		in.now = 730.0f;
		in.posX = 1320.0f;
		in.posY = 2500.0f; // dist ~156 HU < 350 HU
		in.parkCount = 2;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ABORT_RETREAT);

		// Moving far enough away (>= 350 HU) allows parking at the new spot.
		in.posX = 1650.0f; // dist ~461 HU >= 350 HU
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ALLOW_PARK);

		// Same spot allowed again only after cooldown (>= 15 s) while parkCount < 3.
		in.posX = 1220.0f;
		in.posY = 2410.0f;
		in.now = 740.5f;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ALLOW_PARK);

		// Reaching kMaxRetreatParks (3) always aborts retreat regardless of position/time.
		in.parkCount = kMaxRetreatParks;
		in.posX = 3000.0f;
		in.now = 800.0f;
		CHECK(EvaluateRetreatParkEntry(st, in) == RetreatParkEntryAction::ABORT_RETREAT);
	}
}

// ---------------------------------------------------------------------------
// Test 4: ShouldApplyRetreatHandbrake
// Permits handbrake ONLY during genuine standstill in park/pad/ammo-wait;
// NEVER during reverse-retreat, steering/pivoting, throttle, or approach.
// ---------------------------------------------------------------------------
void TestRetreatHandbrakeRules()
{
	// Genuine standstill in park / ammo-wait / repair-goal arrival -> TRUE.
	CHECK(ShouldApplyRetreatHandbrake(true, true, false, false, false, 0.0f, 0.0f, 0.0f));
	CHECK(ShouldApplyRetreatHandbrake(true, false, true, false, false, 0.0f, 0.5f, 40.0f));
	CHECK(ShouldApplyRetreatHandbrake(true, false, false, true, false, 0.0f, -0.5f, -80.0f));

	// Not retreating -> FALSE.
	CHECK(!ShouldApplyRetreatHandbrake(false, true, false, false, false, 0.0f, 0.0f, 0.0f));

	// Actively reverse-retreating -> FALSE even at zero speed.
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, true, 0.0f, 0.0f, 0.0f));

	// Steering / neutral-turn pivot (|sideMove| >= 1.0) -> FALSE.
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, false, 0.0f, 1.0f, 0.0f));
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, false, 0.0f, -368.0f, 0.0f));

	// Driving throttle (forwardMove != 0) -> FALSE.
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, false, 450.0f, 0.0f, 0.0f));
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, false, -450.0f, 0.0f, 0.0f));

	// Still moving fast on approach (|forwardSpeed| >= 120) -> FALSE.
	CHECK(!ShouldApplyRetreatHandbrake(true, false, false, true, false, 0.0f, 0.0f, 120.0f));
	CHECK(!ShouldApplyRetreatHandbrake(true, true, false, false, false, 0.0f, 0.0f, -150.0f));

	// En route (none of parkValid / ammoWaiting / arrivedAtRepairGoal) -> FALSE.
	CHECK(!ShouldApplyRetreatHandbrake(true, false, false, false, false, 0.0f, 0.0f, 0.0f));
}

// ---------------------------------------------------------------------------
// Bonus: Reverse-retreat TIME_LIMIT, THREAT_OVER, and early yaw-clear (< 60 deg)
// ---------------------------------------------------------------------------
void TestReverseRetreatExtraEndConditions()
{
	// TIME_LIMIT
	{
		ReverseRetreatState st;
		st.ResetForRetreatStart(900.0f, 100.0f, 150.0f);
		StartReverseRetreat(st, 900.0f, 0.0f, 0.0f, false);

		ReverseRetreatStepInput step;
		step.retreating = true;
		step.rearSafe = true;
		step.rearLineClear = true;
		step.routeYawErrDeg = 140.0f;
		step.inTightGate = true;
		// Keep moving smoothly so stall does not trigger before 9.0 s.
		for (int i = 1; i <= 8; ++i)
		{
			step.now = 900.0f + static_cast<float>(i);
			step.posX = -60.0f * static_cast<float>(i);
			const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
			CHECK(r.keepActive);
		}
		step.now = 900.0f + kReverseRetreatMaxSeconds;
		step.posX = -540.0f;
		const ReverseRetreatStepResult rEnd = StepReverseRetreat(st, step);
		CHECK(!rEnd.keepActive);
		CHECK(rEnd.endReason == ReverseEndReason::TIME_LIMIT);
		CHECK(rEnd.escalate);
		CHECK(Near(st.cooldownUntil, step.now + kReverseRetreatCooldown));
	}

	// THREAT_OVER (retreating becomes false)
	{
		ReverseRetreatState st;
		st.ResetForRetreatStart(950.0f, 100.0f, 150.0f);
		StartReverseRetreat(st, 950.0f, 0.0f, 0.0f, false);

		ReverseRetreatStepInput step;
		step.now = 951.0f;
		step.retreating = false;
		const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
		CHECK(!r.keepActive);
		CHECK(r.endReason == ReverseEndReason::THREAT_OVER);
		CHECK(!r.escalate);
	}

	// Early CLEAR_TO_TURN when |routeYawErrDeg| < 60 deg
	{
		ReverseRetreatState st;
		st.ResetForRetreatStart(960.0f, 100.0f, 150.0f);
		StartReverseRetreat(st, 960.0f, 0.0f, 0.0f, true);
		CHECK(st.corridorPivotBlocks == 1);

		ReverseRetreatStepInput step;
		step.now = 960.5f;
		step.retreating = true;
		step.rearSafe = true;
		step.rearLineClear = true;
		step.routeYawErrDeg = -55.0f; // |err| < 60 deg
		const ReverseRetreatStepResult r = StepReverseRetreat(st, step);
		CHECK(!r.keepActive);
		CHECK(r.endReason == ReverseEndReason::CLEAR_TO_TURN);
		CHECK(!r.escalate);
		CHECK(st.corridorPivotBlocks == 0);
	}
}

} // namespace

int main()
{
	TestBeEastGateReverseRetreat();
	TestPassiveRegenAndParkHoldTimeouts();
	TestAntiPingpong();
	TestRetreatHandbrakeRules();
	TestReverseRetreatExtraEndConditions();

	if (g_failures != 0)
	{
		std::printf("bot_empires_vehicle_retreat_test: %d FAILURE(S)\n", g_failures);
		return EXIT_FAILURE;
	}
	std::printf("bot_empires_vehicle_retreat_test: ALL PASS\n");
	return EXIT_SUCCESS;
}
