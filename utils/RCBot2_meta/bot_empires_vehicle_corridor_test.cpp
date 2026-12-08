// Offline unit tests for EmpiresVehicleCorridor (SDK-free, C++17).
#include "bot_empires_vehicle_corridor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace EmpiresVehicleCorridor;

namespace
{
int gFailures = 0;

void Check(bool cond, const char* expr, int line)
{
	if (!cond)
	{
		std::printf("FAIL [line %d]: %s\n", line, expr);
		++gFailures;
	}
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

struct SimResult
{
	int ticks = 0;
	bool readyToAdvance = false;
	bool strictlyMonotonicHeading = true;
	float maxHeadingIncrease = 0.0f;
	float initialAbsHeadingErr = 0.0f;
	float finalAbsHeadingErr = 0.0f;
	float initialAbsCrossTrack = 0.0f;
	float finalAbsCrossTrack = 0.0f;
	float finalBackedDist = 0.0f;
};

// 2D reverse bicycle/tank kinematic simulator matching Empires reverse steering:
// v_f = -speed < 0, sideMove > 0 increases headingDeg (+yaw), sideMove < 0 decreases headingDeg.
SimResult SimulateReverseCorridor(
	const CorridorReverseState& st,
	float startHeadingDeg,
	float reverseSpeed,
	float turnRadius,
	float dt,
	int maxTicks)
{
	SimResult sim;
	float x = st.startX;
	float y = st.startY;
	float heading = NormalizeYawDeg(startHeadingDeg);
	const float maxMove = 450.0f;
	const float maxYawRateDegPerSec = (reverseSpeed / turnRadius) * (180.0f / kPi);

	CorridorReverseStepInput in;
	in.posX = x;
	in.posY = y;
	in.headingDeg = heading;
	in.forwardSpeed = -reverseSpeed;
	in.maxMove = maxMove;
	in.leftClear = 300.0f;
	in.rightClear = 300.0f;
	in.halfWidth = 70.0f;

	CorridorReverseStepResult step = StepCorridorReverse(st, in);
	float prevAbsErr = std::fabs(step.headingErrDeg);
	sim.initialAbsHeadingErr = prevAbsErr;
	sim.initialAbsCrossTrack = std::fabs(step.crossTrack);

	for (int i = 0; i < maxTicks; ++i)
	{
		in.posX = x;
		in.posY = y;
		in.headingDeg = heading;
		step = StepCorridorReverse(st, in);

		const float hRad = DegToRad(heading);
		x += -reverseSpeed * std::cos(hRad) * dt;
		y += -reverseSpeed * std::sin(hRad) * dt;
		const float steerFrac = ClampFloat(step.sideMove / maxMove, -1.0f, 1.0f);
		heading = NormalizeYawDeg(heading + steerFrac * maxYawRateDegPerSec * dt);

		in.posX = x;
		in.posY = y;
		in.headingDeg = heading;
		const CorridorReverseStepResult after = StepCorridorReverse(st, in);
		const float curAbsErr = std::fabs(after.headingErrDeg);

		if (curAbsErr > prevAbsErr + 1e-4f)
		{
			sim.strictlyMonotonicHeading = false;
			sim.maxHeadingIncrease = (std::max)(sim.maxHeadingIncrease, curAbsErr - prevAbsErr);
		}
		else if (prevAbsErr > 1.0f && curAbsErr >= prevAbsErr - 1e-5f)
		{
			// Must actively decrease while heading error is still non-trivial.
			sim.strictlyMonotonicHeading = false;
		}
		prevAbsErr = curAbsErr;
		sim.ticks = i + 1;
		sim.finalAbsHeadingErr = curAbsErr;
		sim.finalAbsCrossTrack = std::fabs(after.crossTrack);
		sim.finalBackedDist = after.backedDist;
		sim.readyToAdvance = after.readyToAdvance;

		if (after.readyToAdvance)
			break;
	}
	return sim;
}

void Test1_SlantedPillarReverseAndSteppedOffsets()
{
	std::printf("Running Test 1: Slanted pillar reverse kinematics, stepped offsets & guards...\n");

	// Subcase 1A: axis = 180 deg, heading = 157 deg -> axisOffset = -23 deg (angled into pillar).
	{
		CorridorReverseState st;
		BeginCorridorReverseInput begin;
		begin.now = 10.0f;
		begin.corridorAxisDeg = 180.0f; // axisDir = (-1, 0), axisLeft = (0, -1)
		begin.laneCenterX = 0.0f;
		begin.laneCenterY = 0.0f;
		// Vehicle drifted to +Y (right of 180 deg axis, raw crossTrack = -80 HU), hitting pillar whose normal points -Y (+axisLeft).
		begin.posX = 0.0f;
		begin.posY = 80.0f;
		begin.hasWallNormal = true;
		begin.wallNormalX = 0.0f;
		begin.wallNormalY = -1.0f;
		begin.leftClear = 260.0f;
		begin.rightClear = 90.0f;
		begin.halfWidth = 70.0f;
		BeginCorridorReverse(st, begin);

		CHECK(st.active);
		CHECK(st.attempt == 1);
		CHECK(std::fabs(st.lateralOffset - kSteppedOffset1) < 1e-3f);

		const SimResult sim = SimulateReverseCorridor(st, 157.0f, 160.0f, 280.0f, 0.05f, 120);
		CHECK(sim.readyToAdvance);
		CHECK(sim.strictlyMonotonicHeading);
		CHECK(sim.finalAbsHeadingErr <= kAlignedHeadingTolDeg);
		CHECK(sim.finalAbsCrossTrack < sim.initialAbsCrossTrack);
		CHECK(sim.finalAbsCrossTrack <= kAlignedCrossTrackTol);
		std::printf(
			"  1A (axis=180, h=157, ao=-23): ticks=%d bd=%.1f err=%.2f->%.2f ct=%.1f->%.1f mono=%d\n",
			sim.ticks, sim.finalBackedDist, sim.initialAbsHeadingErr, sim.finalAbsHeadingErr,
			sim.initialAbsCrossTrack, sim.finalAbsCrossTrack, sim.strictlyMonotonicHeading ? 1 : 0);
	}

	// Subcase 1B: axis = 0 deg, heading = +37 deg at left pillar (raw crossTrack = +80 HU, wall normal -Y).
	SimResult leftMirror;
	{
		CorridorReverseState st;
		BeginCorridorReverseInput begin;
		begin.now = 20.0f;
		begin.corridorAxisDeg = 0.0f; // axisDir = (+1, 0), axisLeft = (0, +1)
		begin.laneCenterX = 0.0f;
		begin.laneCenterY = 0.0f;
		begin.posX = 0.0f;
		begin.posY = 80.0f;
		begin.hasWallNormal = true;
		begin.wallNormalX = 0.0f;
		begin.wallNormalY = -1.0f; // away to the right (-axisLeft)
		begin.leftClear = 90.0f;
		begin.rightClear = 260.0f;
		begin.halfWidth = 70.0f;
		BeginCorridorReverse(st, begin);

		CHECK(st.attempt == 1);
		CHECK(std::fabs(st.lateralOffset - (-kSteppedOffset1)) < 1e-3f);

		leftMirror = SimulateReverseCorridor(st, 37.0f, 160.0f, 280.0f, 0.05f, 120);
		CHECK(leftMirror.readyToAdvance);
		CHECK(leftMirror.strictlyMonotonicHeading);
		CHECK(leftMirror.finalAbsHeadingErr <= kAlignedHeadingTolDeg);
		CHECK(leftMirror.finalAbsCrossTrack < leftMirror.initialAbsCrossTrack);
		CHECK(leftMirror.finalAbsCrossTrack <= kAlignedCrossTrackTol);
		std::printf(
			"  1B (axis=0, h=+37 left): ticks=%d bd=%.1f err=%.2f->%.2f ct=%.1f->%.1f mono=%d\n",
			leftMirror.ticks, leftMirror.finalBackedDist, leftMirror.initialAbsHeadingErr,
			leftMirror.finalAbsHeadingErr, leftMirror.initialAbsCrossTrack,
			leftMirror.finalAbsCrossTrack, leftMirror.strictlyMonotonicHeading ? 1 : 0);
	}

	// Subcase 1C: mirror-symmetric right pillar hit (axis = 0 deg, heading = -37 deg, raw crossTrack = -80 HU).
	{
		CorridorReverseState st;
		BeginCorridorReverseInput begin;
		begin.now = 30.0f;
		begin.corridorAxisDeg = 0.0f;
		begin.laneCenterX = 0.0f;
		begin.laneCenterY = 0.0f;
		begin.posX = 0.0f;
		begin.posY = -80.0f;
		begin.hasWallNormal = true;
		begin.wallNormalX = 0.0f;
		begin.wallNormalY = 1.0f; // away to the left (+axisLeft)
		begin.leftClear = 260.0f;
		begin.rightClear = 90.0f;
		begin.halfWidth = 70.0f;
		BeginCorridorReverse(st, begin);

		CHECK(st.attempt == 1);
		CHECK(std::fabs(st.lateralOffset - kSteppedOffset1) < 1e-3f);

		const SimResult rightMirror = SimulateReverseCorridor(st, -37.0f, 160.0f, 280.0f, 0.05f, 120);
		CHECK(rightMirror.readyToAdvance);
		CHECK(rightMirror.strictlyMonotonicHeading);
		CHECK(rightMirror.finalAbsHeadingErr <= kAlignedHeadingTolDeg);
		CHECK(rightMirror.finalAbsCrossTrack < rightMirror.initialAbsCrossTrack);
		CHECK(rightMirror.ticks == leftMirror.ticks);
		CHECK(std::fabs(rightMirror.finalAbsHeadingErr - leftMirror.finalAbsHeadingErr) < 1e-3f);
		CHECK(std::fabs(rightMirror.finalAbsCrossTrack - leftMirror.finalAbsCrossTrack) < 1e-3f);
		std::printf(
			"  1C (axis=0, h=-37 right): ticks=%d bd=%.1f err=%.2f->%.2f ct=%.1f->%.1f mono=%d\n",
			rightMirror.ticks, rightMirror.finalBackedDist, rightMirror.initialAbsHeadingErr,
			rightMirror.finalAbsHeadingErr, rightMirror.initialAbsCrossTrack,
			rightMirror.finalAbsCrossTrack, rightMirror.strictlyMonotonicHeading ? 1 : 0);
	}

	// Stepped lateral offset progression 45 -> 85 -> 125 HU across attempts 1, 2, 3 near same pillar.
	{
		CorridorReverseState st;
		BeginCorridorReverseInput begin;
		begin.corridorAxisDeg = 0.0f;
		begin.laneCenterX = 0.0f;
		begin.laneCenterY = 0.0f;
		begin.posX = 100.0f;
		begin.posY = 85.0f;
		begin.hasWallNormal = false; // also verify fallback via -sign(crossTrack)
		begin.leftClear = 100.0f;
		begin.rightClear = 300.0f; // maxSafeShift = 300 - 70 - 20 = 210 >= 125
		begin.halfWidth = 70.0f;

		begin.now = 100.0f;
		BeginCorridorReverse(st, begin);
		CHECK(st.attempt == 1);
		CHECK(std::fabs(st.lateralOffset - (-45.0f)) < 1e-3f);

		begin.now = 108.0f;
		begin.posX = 120.0f;
		BeginCorridorReverse(st, begin);
		CHECK(st.attempt == 2);
		CHECK(std::fabs(st.lateralOffset - (-85.0f)) < 1e-3f);

		begin.now = 116.0f;
		begin.posX = 110.0f;
		BeginCorridorReverse(st, begin);
		CHECK(st.attempt == 3);
		CHECK(std::fabs(st.lateralOffset - (-125.0f)) < 1e-3f);

		// Tight clearance clamps lateral offset safely.
		CHECK(std::fabs(ComputeSteppedLateralOffset(3, 1.0f, 60.0f) - 60.0f) < 1e-3f);
		CHECK(std::fabs(ComputeSteppedLateralOffset(3, -1.0f, -10.0f) - 0.0f) < 1e-3f);

		// Farther away or after 25s resets attempt to 1.
		begin.now = 145.0f;
		BeginCorridorReverse(st, begin);
		CHECK(st.attempt == 1);
		CHECK(std::fabs(st.lateralOffset - (-45.0f)) < 1e-3f);
	}

	// EffectivePivotMinErrDeg & ShouldDeferEdgeBlockOnPillarHit.
	CHECK(std::fabs(EffectivePivotMinErrDeg(kDefaultPivotMinErrDeg, true, false, false) - 15.0f) < 1e-3f);
	CHECK(std::fabs(EffectivePivotMinErrDeg(kDefaultPivotMinErrDeg, false, true, true) - 15.0f) < 1e-3f);
	CHECK(std::fabs(EffectivePivotMinErrDeg(kDefaultPivotMinErrDeg, false, true, false) - 50.0f) < 1e-3f);
	CHECK(std::fabs(EffectivePivotMinErrDeg(kDefaultPivotMinErrDeg, false, false, true) - 50.0f) < 1e-3f);

	CHECK(ShouldDeferEdgeBlockOnPillarHit(1, true, 5.0f, true));
	CHECK(ShouldDeferEdgeBlockOnPillarHit(2, false, 23.0f, true));
	CHECK(!ShouldDeferEdgeBlockOnPillarHit(3, true, 37.0f, true));
	CHECK(!ShouldDeferEdgeBlockOnPillarHit(1, true, 37.0f, false));
	CHECK(!ShouldDeferEdgeBlockOnPillarHit(1, false, 10.0f, true));

	// Flank protection and forward-speed guard in StepCorridorReverse.
	{
		CorridorReverseState st;
		st.active = true;
		st.corridorAxisDeg = 0.0f;
		st.laneCenterX = 0.0f;
		st.laneCenterY = 0.0f;
		st.startX = 0.0f;
		st.startY = 0.0f;

		CorridorReverseStepInput in;
		in.posX = 0.0f;
		in.posY = 0.0f;
		in.headingDeg = -35.0f; // wants positive sideMove (tail swings right)
		in.forwardSpeed = -120.0f;
		in.maxMove = 450.0f;
		in.leftClear = 250.0f;
		in.rightClear = 80.0f; // < halfWidth(70) + 24 = 94
		in.halfWidth = 70.0f;
		const CorridorReverseStepResult rRightTight = StepCorridorReverse(st, in);
		CHECK(rRightTight.sideMove > 0.0f);
		CHECK(std::fabs(rRightTight.sideMove - 0.35f * 450.0f) < 1e-2f);

		in.headingDeg = 35.0f; // wants negative sideMove (tail swings left)
		in.leftClear = 80.0f;
		in.rightClear = 250.0f;
		const CorridorReverseStepResult rLeftTight = StepCorridorReverse(st, in);
		CHECK(rLeftTight.sideMove < 0.0f);
		CHECK(std::fabs(rLeftTight.sideMove - (-0.35f * 450.0f)) < 1e-2f);

		in.forwardSpeed = 60.0f; // still rolling forward > 30 HU/s
		const CorridorReverseStepResult rRollingFwd = StepCorridorReverse(st, in);
		CHECK(rRollingFwd.sideMove == 0.0f);
	}
}

void Test2_ParallelOffsetSCurve()
{
	std::printf("Running Test 2: Parallel offset S-curve reverse (axis=0, heading=0, ct=+95)...\n");

	CorridorReverseState st;
	st.active = true;
	st.attempt = 1;
	st.corridorAxisDeg = 0.0f;
	st.laneCenterX = 0.0f;
	st.laneCenterY = 0.0f;
	st.lateralOffset = 0.0f;
	st.startX = 0.0f;
	st.startY = 95.0f;

	const SimResult sim = SimulateReverseCorridor(st, 0.0f, 160.0f, 280.0f, 0.05f, 140);
	CHECK(sim.readyToAdvance);
	CHECK(sim.finalAbsCrossTrack < sim.initialAbsCrossTrack - 35.0f);
	CHECK(sim.finalAbsCrossTrack <= kAlignedCrossTrackTol);
	CHECK(sim.finalAbsHeadingErr <= 10.0f);
	std::printf(
		"  T2 (+95): ticks=%d bd=%.1f finalErr=%.2f deg ct=%.1f->%.1f\n",
		sim.ticks, sim.finalBackedDist, sim.finalAbsHeadingErr,
		sim.initialAbsCrossTrack, sim.finalAbsCrossTrack);

	// Mirror check at -95 HU.
	st.startY = -95.0f;
	const SimResult simNeg = SimulateReverseCorridor(st, 0.0f, 160.0f, 280.0f, 0.05f, 140);
	CHECK(simNeg.readyToAdvance);
	CHECK(std::fabs(simNeg.finalAbsCrossTrack - sim.finalAbsCrossTrack) < 1e-3f);
	CHECK(std::fabs(simNeg.finalAbsHeadingErr - sim.finalAbsHeadingErr) < 1e-3f);
}

void Test3_MacroGateHysteresis()
{
	std::printf("Running Test 3: kind=cv macro gate hysteresis (BE East vs West gate)...\n");

	const int kGoalKindCV = 4;
	const float cvDist = 30500.0f;

	// Replan deadband scales up to kFarGoalDeadbandMax (2500 HU) at 30,500 HU.
	CHECK(std::fabs(GoalMoveReplanThreshold(kGoalKindCV, cvDist) - kFarGoalDeadbandMax) < 1e-3f);
	CHECK(!ShouldTriggerGoalMoveReplan(kGoalKindCV, cvDist, 500.0f));
	CHECK(!ShouldTriggerGoalMoveReplan(kGoalKindCV, cvDist, 750.0f));
	CHECK(!ShouldTriggerGoalMoveReplan(kGoalKindCV, cvDist, 2500.0f));
	CHECK(ShouldTriggerGoalMoveReplan(kGoalKindCV, cvDist, 2600.0f));

	// Close non-CV goal keeps the 500 HU deadband.
	CHECK(std::fabs(GoalMoveReplanThreshold(3, 1800.0f) - kFarGoalDeadbandMin) < 1e-3f);
	CHECK(!ShouldTriggerGoalMoveReplan(3, 1800.0f, 450.0f));
	CHECK(ShouldTriggerGoalMoveReplan(3, 1800.0f, 550.0f));

	// BE base (0, 8000), East gate (+4150, 4900), West gate (-4200, 5200).
	CorridorHysteresisInput in;
	in.originX = 0.0f;
	in.originY = 8000.0f;
	in.oldAnchorX = 4150.0f;
	in.oldAnchorY = 4900.0f;
	in.newAnchorX = -4200.0f;
	in.newAnchorY = 5200.0f;
	in.oldRemainingLen = 30500.0f;
	in.goalShiftDist = 500.0f;
	in.newPathLen = 30600.0f; // 400 HU shorter than oldRemainingLen + goalShiftDist (31000)
	in.currentCorridorBlocked = false;
	in.hasCommittedCorridor = true;

	const CorridorHysteresisDecision d500 = EvaluateCorridorHysteresis(in);
	CHECK(d500.anchorAngleDiffDeg > kMacroFlipAngleDeg);
	CHECK(d500.anchorSeparation > kMacroFlipAnchorSep);
	CHECK(std::fabs(d500.expectedSavings - 400.0f) < 1e-2f);
	CHECK(d500.keepCurrentCorridor);

	// 750 HU CV shift, West gate still only 400 HU shorter -> keep East gate.
	in.goalShiftDist = 750.0f;
	in.newPathLen = 30850.0f;
	const CorridorHysteresisDecision d750 = EvaluateCorridorHysteresis(in);
	CHECK(d750.keepCurrentCorridor);

	// Current corridor blocked -> switch immediately.
	in.currentCorridorBlocked = true;
	const CorridorHysteresisDecision dBlocked = EvaluateCorridorHysteresis(in);
	CHECK(!dBlocked.keepCurrentCorridor);

	// Genuine large path advantage (>= 7500 HU and >= 25%) -> switch immediately.
	in.currentCorridorBlocked = false;
	in.oldRemainingLen = 30000.0f;
	in.goalShiftDist = 0.0f;
	in.newPathLen = 22000.0f; // 8000 HU savings (26.7%)
	const CorridorHysteresisDecision dBigSavings = EvaluateCorridorHysteresis(in);
	CHECK(dBigSavings.expectedSavings >= 7500.0f);
	CHECK(!dBigSavings.keepCurrentCorridor);

	// Minor tweak within the same corridor (no macro flip) -> allowed.
	in.newAnchorX = 4250.0f;
	in.newAnchorY = 4850.0f;
	in.newPathLen = 29900.0f;
	const CorridorHysteresisDecision dSameGate = EvaluateCorridorHysteresis(in);
	CHECK(dSameGate.anchorAngleDiffDeg <= kMacroFlipAngleDeg);
	CHECK(dSameGate.anchorSeparation <= kMacroFlipAnchorSep);
	CHECK(!dSameGate.keepCurrentCorridor);

	std::printf(
		"  Hysteresis: angle=%.1f deg sep=%.1f HU keep(400)=%d keep(blocked)=%d keep(8000)=%d\n",
		d500.anchorAngleDiffDeg, d500.anchorSeparation,
		d500.keepCurrentCorridor ? 1 : 0,
		dBlocked.keepCurrentCorridor ? 1 : 0,
		dBigSavings.keepCurrentCorridor ? 1 : 0);
}

void Test4_PortalLaneOffsets()
{
	std::printf("Running Test 4: Portal lane offset sampling & obstacle bypass...\n");

	float offsets[7] = {};
	const float room = 200.0f;
	const std::size_t count = BuildPortalLaneOffsets(10.0f, room, offsets);
	CHECK(count >= 5 && count <= 7);
	CHECK(std::fabs(offsets[0] - 10.0f) < 1e-3f);

	// Every offset must be clamped to [-room, +room] and pairwise unique within >= 16 HU.
	for (std::size_t i = 0; i < count; ++i)
	{
		CHECK(offsets[i] >= -room - 1e-3f && offsets[i] <= room + 1e-3f);
		for (std::size_t j = i + 1; j < count; ++j)
		{
			CHECK(std::fabs(offsets[i] - offsets[j]) >= 16.0f - 1e-3f);
		}
	}

	// Simulate a centered obstacle blocking [-70, +70] (including the direct clampedOffset = +10).
	bool foundFreeLane = false;
	float chosenFreeOffset = 0.0f;
	for (std::size_t i = 0; i < count; ++i)
	{
		if (std::fabs(offsets[i]) > 70.0f)
		{
			foundFreeLane = true;
			chosenFreeOffset = offsets[i];
			break;
		}
	}
	CHECK(foundFreeLane);

	// Clamping when base offset exceeds room and deduplication on narrow portals.
	float narrowOffsets[7] = {};
	const std::size_t narrowCount = BuildPortalLaneOffsets(500.0f, 30.0f, narrowOffsets);
	CHECK(narrowCount >= 2 && narrowCount <= 7);
	CHECK(std::fabs(narrowOffsets[0] - 30.0f) < 1e-3f);
	for (std::size_t i = 0; i < narrowCount; ++i)
		CHECK(narrowOffsets[i] >= -30.0f - 1e-3f && narrowOffsets[i] <= 30.0f + 1e-3f);

	// Zero room yields a single 0.0 offset.
	float zeroOffsets[7] = {};
	CHECK(BuildPortalLaneOffsets(50.0f, 0.0f, zeroOffsets) == 1);
	CHECK(zeroOffsets[0] == 0.0f);

	std::printf(
		"  Portal offsets (room=%.0f): count=%zu firstClear=%.1f narrowCount=%zu\n",
		room, count, chosenFreeOffset, narrowCount);
}

} // namespace

int main()
{
	Test1_SlantedPillarReverseAndSteppedOffsets();
	Test2_ParallelOffsetSCurve();
	Test3_MacroGateHysteresis();
	Test4_PortalLaneOffsets();

	if (gFailures != 0)
	{
		std::printf("FAILED: %d check(s) failed.\n", gFailures);
		return 1;
	}
	std::printf("ALL 4 TESTS PASSED.\n");
	return 0;
}
