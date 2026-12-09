// Offline unit tests for bot_empires_vehicle_kturn.h (P0-b #80 bidirectional 3-point K-Turn & rolling turns).
#include "bot_empires_vehicle_kturn.h"

#include <cmath>
#include <cstdio>

namespace
{
using namespace EmpiresVehicleKTurn;

int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

// Minimal Ackermann/tracked-arc kinematics matching Empires server_srv.so sign convention:
//   v_f > 0 (forward): side < 0 turns nose LEFT (+dYaw), side > 0 turns nose RIGHT (-dYaw)
//   v_f < 0 (reverse): side > 0 turns nose LEFT (+dYaw), side < 0 turns nose RIGHT (-dYaw)
struct SimTank
{
	float x = 0.0f;
	float y = 0.0f;
	float headingDeg = 0.0f;
	float vForward = 0.0f;

	void Step(const float dt, const float fwdCmd, const float sideCmd, const float maxMove)
	{
		const float throttle = ClampFloat(fwdCmd / maxMove, -1.0f, 1.0f);
		const float steer = ClampFloat(sideCmd / maxMove, -1.0f, 1.0f);
		// Simple first-order longitudinal response with realistic tank acceleration/drag.
		const float targetV = throttle * 220.0f;
		const float accel = 260.0f;
		const float dv = ClampFloat(targetV - vForward, -accel * dt, accel * dt);
		vForward += dv;

		// Ackermann curvature: yawRate = -(vForward / R) * steer
		//   vForward > 0, steer < 0 => yawRate > 0 (LEFT / +dYaw)
		//   vForward < 0, steer < 0 => yawRate < 0 (RIGHT / -dYaw)
		//   vForward < 0, steer > 0 => yawRate > 0 (LEFT / +dYaw)
		constexpr float kTurnRadiusHU = 260.0f;
		const float yawRateRad = -(vForward / kTurnRadiusHU) * steer;
		const float yawRateDeg = yawRateRad * (180.0f / 3.14159265f);
		headingDeg = NormalizeYawDeg(headingDeg + yawRateDeg * dt);

		const float rad = headingDeg * (3.14159265f / 180.0f);
		x += std::cos(rad) * vForward * dt;
		y += std::sin(rad) * vForward * dt;
	}
};

// Regression #80: veh=545 in A1 (-6307, -10483, -277), err = -118 deg, !retreating, pivot-blocked.
// Must NEVER emit (fwd=0, side=0), must start REVERSE_ARC with counter-steer sign, no handbrake,
// and monotonically reduce |err| until exiting cleanly below kAlignedExitErrDeg.
void TestRegression80Negative118AndSymmetricPositive()
{
	const float kMaxMove = 368.0f;
	const float testErrs[2] = { -118.0f, 118.0f };
	for (int s = 0; s < 2; ++s)
	{
		const float initErr = testErrs[s];
		const float desiredYaw = NormalizeYawDeg(initErr);

		KTurnState st;
		SimTank tank;
		tank.headingDeg = 0.0f;
		tank.vForward = 0.0f;

		KTurnStartInput sIn;
		sIn.now = 10.0f;
		sIn.posX = tank.x;
		sIn.posY = tank.y;
		sIn.errDeg = NormalizeYawDeg(desiredYaw - tank.headingDeg);
		sIn.forwardSpeed = tank.vForward;
		sIn.maxMove = kMaxMove;
		sIn.frontSafe = true;
		sIn.rearSafe = true;
		sIn.frontClearHU = 35.0f;  // wall directly ahead
		sIn.rearClearHU = 320.0f;  // open street behind

		const KTurnStartResult sr = StartKTurn(st, sIn);
		Expect(sr.started, "KTURN-1: #80 pivot-blocked starts K-Turn");
		Expect(sr.initialLeg == Leg::REVERSE_ARC, "KTURN-2: prefers REVERSE_ARC when rear is clear");
		Expect(sr.forwardMove < -100.0f, "KTURN-3: guarantees non-zero reverse throttle (never fwd=0, side=0)");
		Expect(!sr.allowHandbrake, "KTURN-4: handbrake forbidden during K-Turn");
		if (initErr < 0.0f)
			Expect(sr.sideMove < -100.0f, "KTURN-5a: err=-118 in reverse uses side < 0 to swing nose RIGHT (-dYaw)");
		else
			Expect(sr.sideMove > 100.0f, "KTURN-5b: err=+118 in reverse uses side > 0 to swing nose LEFT (+dYaw)");

		// Simulate 33 Hz ticks until ALIGNED exit.
		float prevAbsErr = std::fabs(initErr);
		bool exitedAligned = false;
		bool everZeroZero = false;
		bool everMonotonicViolation = false;
		float now = 10.0f;
		const float dt = 1.0f / 33.0f;

		tank.Step(dt, sr.forwardMove, sr.sideMove, kMaxMove);
		for (int tick = 1; tick <= 220; ++tick)
		{
			now += dt;
			const float curErr = NormalizeYawDeg(desiredYaw - tank.headingDeg);
			const float curAbsErr = std::fabs(curErr);
			if (curAbsErr > prevAbsErr + 0.05f)
				everMonotonicViolation = true;
			prevAbsErr = curAbsErr;

			// As the nose swings off the front wall, forward clearance opens up.
			const float openedFront = (curAbsErr < 80.0f) ? 260.0f : 35.0f;
			KTurnStepInput stepIn;
			stepIn.now = now;
			stepIn.posX = tank.x;
			stepIn.posY = tank.y;
			stepIn.errDeg = curErr;
			stepIn.forwardSpeed = tank.vForward;
			stepIn.maxMove = kMaxMove;
			stepIn.allowed = true;
			stepIn.frontSafe = true;
			stepIn.rearSafe = true;
			stepIn.frontClearHU = openedFront;
			stepIn.rearClearHU = 260.0f;

			const KTurnStepResult step = StepKTurn(st, stepIn);
			if (!step.keepActive)
			{
				exitedAligned = (step.endReason == EndReason::ALIGNED) && !step.escalateToStuck;
				break;
			}
			Expect(!step.allowHandbrake, "KTURN-6: never requests handbrake while active");
			if (step.forwardMove == 0.0f && step.sideMove == 0.0f)
				everZeroZero = true;
			tank.Step(dt, step.forwardMove, step.sideMove, kMaxMove);
		}
		Expect(!everZeroZero, "KTURN-7: never emits standstill (fwd=0, side=0) during active K-Turn");
		Expect(!everMonotonicViolation, "KTURN-8: |err| decreases monotonically under coupled reverse counter-steer");
		Expect(exitedAligned, "KTURN-9: exits cleanly with EndReason::ALIGNED once |err| <= 38 deg");
		Expect(std::fabs(NormalizeYawDeg(desiredYaw - tank.headingDeg)) <= kAlignedExitErrDeg,
			"KTURN-10: final heading error is inside forward-drivable cone");
	}
}

// Rear-wall protection & full 3-point alternation:
// When rear is blocked (< 40 HU) and front is open, start with FORWARD_ARC (never blindly ram rear wall),
// hold past min hysteresis, then switch cleanly to REVERSE_ARC once space behind opens up.
void TestRearWallProtectionAndThreePointAlternation()
{
	const float kMaxMove = 368.0f;
	KTurnState st;
	SimTank tank;
	tank.headingDeg = 0.0f;
	tank.vForward = 0.0f;
	const float desiredYaw = -125.0f;

	KTurnStartInput sIn;
	sIn.now = 20.0f;
	sIn.posX = tank.x;
	sIn.posY = tank.y;
	sIn.errDeg = desiredYaw;
	sIn.forwardSpeed = 0.0f;
	sIn.maxMove = kMaxMove;
	sIn.frontSafe = true;
	sIn.rearSafe = true;
	sIn.frontClearHU = 240.0f;
	sIn.rearClearHU = 20.0f; // wall directly behind the rear bumper

	const KTurnStartResult sr = StartKTurn(st, sIn);
	Expect(sr.started && sr.initialLeg == Leg::FORWARD_ARC,
		"KTURN-11: rear blocked + front clear starts with FORWARD_ARC (rear-wall protection)");
	Expect(sr.forwardMove > 100.0f && sr.sideMove > 100.0f,
		"KTURN-12: FORWARD_ARC for err=-125 drives forward with right lock (side > 0)");

	// Also verify !rearSafe forces FORWARD_ARC even if rearClearHU is nominally large (cliff behind).
	KTurnState cliffSt;
	sIn.rearSafe = false;
	sIn.rearClearHU = 400.0f;
	const KTurnStartResult cliffRes = StartKTurn(cliffSt, sIn);
	Expect(cliffRes.started && cliffRes.initialLeg == Leg::FORWARD_ARC,
		"KTURN-13: unsafe cliff behind forces FORWARD_ARC");

	// Simulate the 3-point turn: forward pull-up creates rear room, then hits front end-stop / hysteresis
	// and switches to REVERSE_ARC to complete alignment.
	float now = 20.0f;
	const float dt = 1.0f / 33.0f;
	float frontClear = 240.0f;
	float rearClear = 20.0f;
	int legSwitches = 0;
	bool sawReverseLeg = false;
	bool exitedAligned = false;

	tank.Step(dt, sr.forwardMove, sr.sideMove, kMaxMove);
	for (int tick = 1; tick <= 260; ++tick)
	{
		now += dt;
		const float movedForward = tank.vForward * dt;
		frontClear = ClampFloat(frontClear - movedForward, 10.0f, 360.0f);
		rearClear = ClampFloat(rearClear + movedForward, 10.0f, 360.0f);

		const float curErr = NormalizeYawDeg(desiredYaw - tank.headingDeg);
		KTurnStepInput stepIn;
		stepIn.now = now;
		stepIn.posX = tank.x;
		stepIn.posY = tank.y;
		stepIn.errDeg = curErr;
		stepIn.forwardSpeed = tank.vForward;
		stepIn.maxMove = kMaxMove;
		stepIn.allowed = true;
		stepIn.frontSafe = true;
		stepIn.rearSafe = true;
		stepIn.frontClearHU = (std::fabs(curErr) <= kAlignedExitErrDeg) ? (std::max)(frontClear, 150.0f) : frontClear;
		stepIn.rearClearHU = rearClear;

		const KTurnStepResult step = StepKTurn(st, stepIn);
		if (!step.keepActive)
		{
			exitedAligned = (step.endReason == EndReason::ALIGNED);
			break;
		}
		if (step.switchedLeg)
		{
			++legSwitches;
			if (step.activeLeg == Leg::REVERSE_ARC)
				sawReverseLeg = true;
		}
		tank.Step(dt, step.forwardMove, step.sideMove, kMaxMove);
	}
	Expect(legSwitches >= 1 && sawReverseLeg,
		"KTURN-14: after forward pull-up opens rear room, switches cleanly into REVERSE_ARC");
	Expect(exitedAligned,
		"KTURN-15: 3-point forward->reverse alternation completes alignment cleanly");
}

// Hysteresis & zero-crossing steering guard:
// No 33-Hz forward/reverse gear chatter before kMinLegHoldSeconds while clearance is open,
// and steer holds side=0 while braking down from > 30 HU/s forward speed into a reverse leg.
void TestHysteresisAntiChatterAndZeroCrossingGuard()
{
	const float kMaxMove = 368.0f;
	KTurnState st;
	KTurnStartInput sIn;
	sIn.now = 50.0f;
	sIn.posX = 0.0f;
	sIn.posY = 0.0f;
	sIn.errDeg = -110.0f;
	sIn.forwardSpeed = 120.0f; // still rolling forward when K-Turn begins!
	sIn.maxMove = kMaxMove;
	sIn.frontSafe = true;
	sIn.rearSafe = true;
	sIn.frontClearHU = 200.0f;
	sIn.rearClearHU = 260.0f;

	const KTurnStartResult sr = StartKTurn(st, sIn);
	Expect(sr.started && sr.initialLeg == Leg::REVERSE_ARC, "KTURN-16: starts reverse leg while rolling forward");
	Expect(sr.forwardMove < 0.0f && sr.sideMove == 0.0f,
		"KTURN-17: holds side=0 while braking from >30 HU/s forward speed so nose does not swing wrong way");

	// Step for 1.0 s (below kMinLegHoldSeconds = 1.15 s) with large progress (>200 HU moved, >40 deg gained):
	// must NOT switch gear early while clearance stays open.
	bool earlySwitch = false;
	for (int i = 1; i <= 30; ++i)
	{
		KTurnStepInput stepIn;
		stepIn.now = 50.0f + i * (1.0f / 33.0f);
		stepIn.posX = -static_cast<float>(i) * 7.0f;
		stepIn.posY = 0.0f;
		stepIn.errDeg = -110.0f + static_cast<float>(i) * 1.5f; // -110 -> -65
		stepIn.forwardSpeed = -90.0f;
		stepIn.maxMove = kMaxMove;
		stepIn.allowed = true;
		stepIn.frontSafe = true;
		stepIn.rearSafe = true;
		stepIn.frontClearHU = 220.0f;
		stepIn.rearClearHU = 180.0f;
		const KTurnStepResult step = StepKTurn(st, stepIn);
		if (step.switchedLeg || step.activeLeg != Leg::REVERSE_ARC)
			earlySwitch = true;
		// Once moving backward (forwardSpeed = -90 <= 30), reverse steer must be engaged!
		Expect(step.sideMove < -100.0f, "KTURN-18: reverse steer engages once forward speed crosses <= 30 HU/s");
	}
	Expect(!earlySwitch, "KTURN-19: hysteresis prevents gear chatter before kMinLegHoldSeconds");

	// Past kMinLegHoldSeconds (1.20 s) while wide-open room (>= 160 HU) still remains behind:
	// keeps sweeping smoothly in REVERSE_ARC rather than cutting the turn short prematurely.
	KTurnStepInput openHoldIn;
	openHoldIn.now = 51.20f;
	openHoldIn.posX = -250.0f;
	openHoldIn.posY = 0.0f;
	openHoldIn.errDeg = -60.0f;
	openHoldIn.forwardSpeed = -90.0f;
	openHoldIn.maxMove = kMaxMove;
	openHoldIn.allowed = true;
	openHoldIn.frontSafe = true;
	openHoldIn.rearSafe = true;
	openHoldIn.frontClearHU = 220.0f;
	openHoldIn.rearClearHU = 220.0f;
	const KTurnStepResult openHold = StepKTurn(st, openHoldIn);
	Expect(openHold.keepActive && !openHold.switchedLeg && openHold.activeLeg == Leg::REVERSE_ARC,
		"KTURN-20a: keeps sweeping smoothly when >=160 HU room remains behind before kMaxLegHoldSeconds");

	// Once rear room narrows (< 160 HU) after min hold with sufficient progress: switches cleanly ONCE to FORWARD_ARC.
	KTurnStepInput switchIn = openHoldIn;
	switchIn.now = 51.30f;
	switchIn.rearClearHU = 120.0f;
	const KTurnStepResult sw = StepKTurn(st, switchIn);
	Expect(sw.keepActive && sw.switchedLeg && sw.activeLeg == Leg::FORWARD_ARC,
		"KTURN-20b: switches to FORWARD_ARC once min hold + progress met and rear narrows");
	Expect(sw.forwardMove > 0.0f && sw.sideMove == 0.0f,
		"KTURN-21: holds side=0 while braking out of -90 HU/s reverse into forward leg");
}

// Bounded escalation: boxed-in alley or hitting kMaxLegs escalates cleanly to stuck recovery.
void TestBoundedEscalationAndEmergencyMargin()
{
	const float kMaxMove = 368.0f;
	KTurnState boxed;
	KTurnStartInput bIn;
	bIn.now = 100.0f;
	bIn.errDeg = -115.0f;
	bIn.frontSafe = true;
	bIn.rearSafe = true;
	bIn.frontClearHU = 30.0f;
	bIn.rearClearHU = 25.0f;
	const KTurnStartResult br = StartKTurn(boxed, bIn);
	Expect(!br.started && !boxed.active && boxed.cooldownUntil > 100.0f,
		"KTURN-22: completely boxed-in alley refuses start and sets cooldown");

	// Verify emergency-clearance invariant: starting at exactly kEmergencyMinClearanceHU does NOT
	// immediately trigger hitEndStop on the next tick.
	KTurnState emSt;
	bIn.rearClearHU = kEmergencyMinClearanceHU;
	bIn.frontClearHU = kEmergencyMinClearanceHU;
	const KTurnStartResult emStart = StartKTurn(emSt, bIn);
	Expect(emStart.started && emStart.initialLeg == Leg::REVERSE_ARC,
		"KTURN-23: emergency clearance starts reverse leg");
	KTurnStepInput emStepIn;
	emStepIn.now = 100.03f;
	emStepIn.errDeg = -115.0f;
	emStepIn.forwardSpeed = -10.0f;
	emStepIn.maxMove = kMaxMove;
	emStepIn.frontClearHU = kEmergencyMinClearanceHU;
	emStepIn.rearClearHU = kEmergencyMinClearanceHU;
	const KTurnStepResult emStep = StepKTurn(emSt, emStepIn);
	Expect(emStep.keepActive && !emStep.switchedLeg && emStep.activeLeg == Leg::REVERSE_ARC,
		"KTURN-24: emergency clearance does NOT instant-flip on tick 2 (kEmergencyMinClearanceHU > kLegSwitchStopClearHU)");

	// Simulate completely stalled legs (pos and err unchanging) until MAX_LEGS escalation.
	KTurnState stallSt;
	bIn.now = 200.0f;
	bIn.frontClearHU = 200.0f;
	bIn.rearClearHU = 200.0f;
	Expect(StartKTurn(stallSt, bIn).started, "KTURN-25: starts K-Turn for stall escalation test");
	bool escalated = false;
	EndReason reason = EndReason::NONE;
	for (int i = 1; i <= 50; ++i)
	{
		KTurnStepInput si;
		si.now = 200.0f + i * 0.25f;
		si.posX = 0.0f;
		si.posY = 0.0f;
		si.errDeg = -115.0f;
		si.forwardSpeed = 0.0f;
		si.maxMove = kMaxMove;
		si.frontClearHU = 200.0f;
		si.rearClearHU = 200.0f;
		const KTurnStepResult sr = StepKTurn(stallSt, si);
		if (!sr.keepActive)
		{
			escalated = sr.escalateToStuck;
			reason = sr.endReason;
			break;
		}
	}
	Expect(escalated && reason == EndReason::MAX_LEGS && !stallSt.active,
		"KTURN-26: stalled legs alternate up to kMaxLegs and escalate cleanly to stuck recovery");
}

// Smoother rolling turn vs stand-pivot vs proactive K-Turn arbitration, plus vehicle-clip clamp safety.
void TestTurnModeArbitrationAndClipClamp()
{
	TurnModeInput in;
	in.pivots = true;
	in.retreating = false;
	in.padInside = false;
	in.commanderCV = false;
	in.postReverseAlignActive = false;
	in.atPassage = false;
	in.headingObstacleClose = false;
	in.headingSafe = true;
	in.rearSafe = true;
	in.kTurnCooldownReady = true;
	in.absErrDeg = 65.0f;
	in.tightPivotMinErrDeg = 50.0f;
	in.vehicleWidth = 200.0f;
	in.frontClearHU = 400.0f;
	in.rearClearHU = 350.0f;
	in.leftClearHU = 300.0f;
	in.rightClearHU = 300.0f;

	Expect(EvaluateTurnMode(in) == TurnMode::ROLLING_ARC,
		"KTURN-27: 65 deg bend with open arc room ahead uses smooth ROLLING_ARC instead of dead stop");
	const float arcFwd = ComputeRollingArcThrottle(65.0f, 120.0f, 368.0f);
	Expect(arcFwd > 150.0f, "KTURN-28: ROLLING_ARC keeps smooth forward throttle when below target arc speed");
	const float arcBrake = ComputeRollingArcThrottle(80.0f, 320.0f, 368.0f);
	Expect(arcBrake < 0.0f, "KTURN-29: ROLLING_ARC gently slows down if entering sharp bend too fast");

	// Tight gate / post-reverse alignment must keep STAND_PIVOT (protects dev_gate precision).
	TurnModeInput gateIn = in;
	gateIn.atPassage = true;
	Expect(EvaluateTurnMode(gateIn) == TurnMode::STAND_PIVOT,
		"KTURN-30: tight passage keeps STAND_PIVOT rather than wide rolling arc");
	gateIn.atPassage = false;
	gateIn.postReverseAlignActive = true;
	Expect(EvaluateTurnMode(gateIn) == TurnMode::STAND_PIVOT,
		"KTURN-31: post-reverse alignment keeps STAND_PIVOT");

	// Cramped alley with sharp 95 deg turn launches proactive START_KTURN.
	TurnModeInput alleyIn = in;
	alleyIn.absErrDeg = 95.0f;
	alleyIn.frontClearHU = 90.0f;
	alleyIn.rearClearHU = 260.0f;
	alleyIn.leftClearHU = 70.0f;
	alleyIn.rightClearHU = 90.0f;
	Expect(EvaluateTurnMode(alleyIn) == TurnMode::START_KTURN,
		"KTURN-32: cramped flanks + 95 deg error + rear room launches proactive START_KTURN");
	alleyIn.retreating = true;
	Expect(EvaluateTurnMode(alleyIn) == TurnMode::STAND_PIVOT,
		"KTURN-33: retreating vehicle leaves corridor reverse-retreat contract untouched");

	// Open courtyard with 120 deg turn and wide flanks still allows clean STAND_PIVOT.
	TurnModeInput plazaIn = in;
	plazaIn.absErrDeg = 120.0f;
	Expect(EvaluateTurnMode(plazaIn) == TurnMode::STAND_PIVOT,
		"KTURN-34: wide open courtyard uses fast STAND_PIVOT for >85 deg turn");

	// Vehicle-clip finalize clamp arbitration (prevents #80/#67 freeze while keeping clip safety).
	Expect(!ShouldClampVehicleClip(true, false, false, false, false, false, true, 0.0f),
		"KTURN-35: active neutral turn is NEVER frozen by clipBlockedRoute");
	Expect(!ShouldClampVehicleClip(true, true, true, false, true, true, false, -368.0f),
		"KTURN-36: K-Turn reversing away from clip ahead is NOT frozen");
	Expect(ShouldClampVehicleClip(false, true, false, true, true, true, false, -368.0f),
		"KTURN-37: K-Turn reversing directly into a clip behind IS clamped");
	Expect(ShouldClampVehicleClip(false, true, true, false, false, false, false, 368.0f),
		"KTURN-38: normal forward drive directly into clipAheadHeading IS clamped");
	Expect(!ShouldClampVehicleClip(true, true, false, false, false, false, false, 368.0f),
		"KTURN-39: valid kept route (hasRoute=true) without clipAheadHeading is NOT frozen");
	Expect(ShouldClampVehicleClip(true, false, false, false, false, false, false, 368.0f),
		"KTURN-40: clipBlockedRoute with empty route still clamps forward drive");
}

void TestCurvedArcSelectionAndBumperSwitch()
{
	// TODO 48 Stage 2 (u32 cliff-edge regression): err = -149 deg wants right turn (-1),
	// but revRightArcHU is cliff-blocked (30 HU) while revLeftArcHU has 280 HU -> flip turnSign to +1!
	KTurnState st;
	KTurnStartInput sIn;
	sIn.now = 50.0f;
	sIn.posX = 1060.0f;
	sIn.posY = 1098.0f;
	sIn.errDeg = -149.0f;
	sIn.frontSafe = true;
	sIn.rearSafe = true;
	sIn.frontClearHU = 145.0f;
	sIn.rearClearHU = 420.0f;
	sIn.revLeftArcHU = 280.0f;
	sIn.revRightArcHU = 30.0f;
	sIn.fwdLeftArcHU = 140.0f;
	sIn.fwdRightArcHU = 40.0f;
	const KTurnStartResult sRes = StartKTurn(st, sIn);
	Expect(sRes.started && sRes.initialLeg == Leg::REVERSE_ARC && st.turnSign > 0.0f,
		"KTURN-41: curved-arc start flips turnSign away from blocked cliff arc into open 280-HU reverse arc");

	// During active leg, straight rearClearHU is wide open (400 HU) yet active curved arc drops to 25 HU
	// (outer bumper about to hit roadside boulder) -> switches cleanly to FORWARD_ARC!
	KTurnStepInput kIn;
	kIn.now = 50.4f;
	kIn.posX = 1020.0f;
	kIn.posY = 1090.0f;
	kIn.errDeg = -120.0f;
	kIn.forwardSpeed = -120.0f;
	kIn.frontSafe = true;
	kIn.rearSafe = true;
	kIn.frontClearHU = 240.0f;
	kIn.rearClearHU = 400.0f;
	kIn.activeArcClearHU = 25.0f;
	kIn.oppArcClearHU = 210.0f;
	const KTurnStepResult kRes = StepKTurn(st, kIn);
	Expect(kRes.keepActive && kRes.switchedLeg && kRes.activeLeg == Leg::FORWARD_ARC,
		"KTURN-42: curved outer-bumper block triggers immediate leg switch before rock collision");
}
} // namespace

int main()
{
	TestRegression80Negative118AndSymmetricPositive();
	TestRearWallProtectionAndThreePointAlternation();
	TestHysteresisAntiChatterAndZeroCrossingGuard();
	TestBoundedEscalationAndEmergencyMargin();
	TestTurnModeArbitrationAndClipClamp();
	TestCurvedArcSelectionAndBumperSwitch();
	if (g_failures != 0)
		return 1;
	std::printf("vehicle kturn tests passed\n");
	return 0;
}
