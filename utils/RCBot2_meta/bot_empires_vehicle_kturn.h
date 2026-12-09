// SDK-free bidirectional 3-point K-Turn & rolling-turn contract for driven Empires vehicles (P0-b #80).
// Embedded in EmpiresVehicleBrain (KTurnState) and unit-tested standalone (bot_empires_vehicle_kturn_test.cpp).
// All yaws are in degrees in the world XY frame (0 = +X, 90 = +Y, counter-clockwise positive).
//
// Verified steering sign convention (server_srv.so + live logs):
//   err = NormalizeYawDeg(desiredYaw - headingDeg)
//     err > 0 => target is LEFT  (CCW), need heading to INCREASE (+dYaw)
//     err < 0 => target is RIGHT (CW),  need heading to DECREASE (-dYaw)
//   Forward (v_f > 0, fwd > 0): side < 0 turns nose LEFT (+dYaw), side > 0 turns nose RIGHT (-dYaw)
//   Reverse (v_f < 0, fwd < 0): side > 0 turns nose LEFT (+dYaw), side < 0 turns nose RIGHT (-dYaw)
//   Neutral turn (fwd == 0):    side < 0 pivots LEFT (+dYaw),     side > 0 pivots RIGHT (-dYaw)
#ifndef BOT_EMPIRES_VEHICLE_KTURN_H
#define BOT_EMPIRES_VEHICLE_KTURN_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace EmpiresVehicleKTurn
{

// ---------------------------------------------------------------------------
// 1. Tunable contract constants
// ---------------------------------------------------------------------------
constexpr float kMinLegClearanceHU       = 135.0f; // preferred longitudinal space to open a leg
constexpr float kEmergencyMinClearanceHU = 60.0f;  // minimum safe shuffle room (> kLegSwitchStopClearHU + 15)
constexpr float kLegSwitchStopClearHU    = 40.0f;  // imminent wall stop threshold during an active leg
constexpr float kExitFrontMinClearHU     = 100.0f; // forward clearance required to finish aligned

constexpr float kMinLegHoldSeconds       = 1.15f;  // minimum gear hold hysteresis (prevents 33 Hz chatter)
constexpr float kMaxLegHoldSeconds       = 2.50f;  // max leg duration before alternating gear
constexpr float kLegStallWindowSeconds   = 0.90f;  // stall detection window within one leg
constexpr float kMaxTotalSeconds         = 11.00f; // hard wall-clock ceiling for one K-Turn attempt
constexpr int   kMaxLegs                 = 5;      // enough legs to finish 150+ deg turn even if leg 1 snags

constexpr float kLegProgressSwitchDistHU = 240.0f; // distance moved after min-hold to switch gear
constexpr float kLegErrSwitchDeg         = 45.0f;  // heading gain after min-hold to switch gear
constexpr float kLegStallMinMoveHU       = 18.0f;
constexpr float kLegStallMinTurnDeg      = 6.0f;
constexpr float kAlignedExitErrDeg       = 38.0f;  // free forward-drive threshold

constexpr float kReverseMaxSpeed         = 240.0f;
constexpr float kForwardMaxSpeed         = 220.0f;
constexpr float kForwardArcThrottleFrac  = 0.90f;
constexpr float kGearBrakeSteerSpeed     = 30.0f;  // hold side=0 while braking across zero velocity

constexpr float kCooldownAfterAlignedSec = 1.0f;
constexpr float kCooldownAfterAbortSec   = 3.0f;

// Smoother rolling turn vs stand-pivot thresholds for neutral-turn chassis.
constexpr float kRollingArcMaxErrDeg     = 85.0f;
constexpr float kRollingArcMinFrontClear = 320.0f;
constexpr float kProactiveKTurnMinErrDeg = 70.0f;

// ---------------------------------------------------------------------------
// 2. SDK-free math helpers
// ---------------------------------------------------------------------------
inline float ClampFloat(const float v, const float lo, const float hi)
{
	return (std::max)(lo, (std::min)(hi, v));
}

inline float NormalizeYawDeg(float deg)
{
	if (!std::isfinite(deg))
		return 0.0f;
	deg = std::fmod(deg, 360.0f);
	if (deg > 180.0f)
		deg -= 360.0f;
	else if (deg <= -180.0f)
		deg += 360.0f;
	return deg;
}

inline float Dist2DXY(const float ax, const float ay, const float bx, const float by)
{
	const float dx = bx - ax;
	const float dy = by - ay;
	return std::sqrt(dx * dx + dy * dy);
}

// ---------------------------------------------------------------------------
// 3. State & enumerations (embedded in EmpiresVehicleBrain)
// ---------------------------------------------------------------------------
enum class Leg : std::uint8_t
{
	NONE = 0,
	REVERSE_ARC = 1,
	FORWARD_ARC = 2
};

inline const char* LegName(const Leg leg)
{
	switch (leg)
	{
	case Leg::REVERSE_ARC: return "reverse";
	case Leg::FORWARD_ARC: return "forward";
	default:               return "none";
	}
}

enum class EndReason : std::uint8_t
{
	NONE = 0,
	ALIGNED = 1,
	MAX_LEGS = 2,
	BOXED_IN = 3,
	TIME_LIMIT = 4,
	CANCELLED = 5
};

inline const char* EndReasonName(const EndReason reason)
{
	switch (reason)
	{
	case EndReason::ALIGNED:    return "aligned";
	case EndReason::MAX_LEGS:   return "max_legs";
	case EndReason::BOXED_IN:   return "boxed_in";
	case EndReason::TIME_LIMIT: return "time_limit";
	case EndReason::CANCELLED:  return "cancelled";
	default:                    return "none";
	}
}

struct KTurnState
{
	bool active = false;
	Leg leg = Leg::NONE;
	int legCount = 0;
	float turnSign = 0.0f; // +1 = turn nose LEFT (+dYaw), -1 = turn nose RIGHT (-dYaw)
	float startedAt = 0.0f;
	float legStartedAt = 0.0f;
	float legStartX = 0.0f;
	float legStartY = 0.0f;
	float legStartAbsErr = 0.0f;
	float progressAt = 0.0f;
	float progressX = 0.0f;
	float progressY = 0.0f;
	float progressAbsErr = 0.0f;
	float cooldownUntil = 0.0f;

	void Cancel()
	{
		active = false;
		leg = Leg::NONE;
		legCount = 0;
		turnSign = 0.0f;
	}
};

// ---------------------------------------------------------------------------
// 4. Leg command computation (strictly coupled forward + counter-steer sign)
// ---------------------------------------------------------------------------
inline void ComputeLegCommand(const Leg leg, const float turnSign, const float forwardSpeed,
	const float maxMove, float& outForwardMove, float& outSideMove)
{
	const float dirSign = (turnSign >= 0.0f) ? 1.0f : -1.0f;
	if (leg == Leg::REVERSE_ARC)
	{
		outForwardMove = (forwardSpeed < -kReverseMaxSpeed) ? 0.0f : -maxMove;
		// While braking down from forward motion (> 30 HU/s), hold wheels straight so the nose
		// does not briefly swing the wrong way before reverse motion starts.
		outSideMove = (forwardSpeed > kGearBrakeSteerSpeed) ? 0.0f : (dirSign * maxMove);
	}
	else if (leg == Leg::FORWARD_ARC)
	{
		outForwardMove = (forwardSpeed > kForwardMaxSpeed) ? 0.0f : (maxMove * kForwardArcThrottleFrac);
		outSideMove = (forwardSpeed < -kGearBrakeSteerSpeed) ? 0.0f : (-dirSign * maxMove);
	}
	else
	{
		outForwardMove = 0.0f;
		outSideMove = 0.0f;
	}
}

// ---------------------------------------------------------------------------
// 5. K-Turn startup (rear-wall aware, prefers reverse-first when rear is open)
// ---------------------------------------------------------------------------
struct KTurnStartInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	float errDeg = 0.0f;
	float forwardSpeed = 0.0f;
	float maxMove = 368.0f;
	bool frontSafe = true;
	bool rearSafe = true;
	float frontClearHU = 0.0f;
	float rearClearHU = 0.0f;
	// TODO 48 (Stage 2): Optional curved turning-arc clearances (>= 0 when probed).
	// When supplied, StartKTurn evaluates the actual curved turning circle for both
	// turn directions (nose LEFT vs nose RIGHT) instead of relying solely on straight rays.
	float revLeftArcHU = -1.0f;
	float revRightArcHU = -1.0f;
	float fwdLeftArcHU = -1.0f;
	float fwdRightArcHU = -1.0f;
};

struct KTurnStartResult
{
	bool started = false;
	Leg initialLeg = Leg::NONE;
	float forwardMove = 0.0f;
	float sideMove = 0.0f;
	bool allowHandbrake = false;
};

inline KTurnStartResult StartKTurn(KTurnState& st, const KTurnStartInput& in)
{
	KTurnStartResult res;
	const float normErr = NormalizeYawDeg(in.errDeg);
	const float absErr = std::fabs(normErr);
	float chosenTurnSign = (normErr >= 0.0f) ? 1.0f : -1.0f;

	const auto effRearFor = [&](const float sign) -> float {
		const float arc = (sign >= 0.0f) ? in.revLeftArcHU : in.revRightArcHU;
		return (arc >= 0.0f) ? (std::min)(in.rearClearHU, arc) : in.rearClearHU;
	};
	const auto effFrontFor = [&](const float sign) -> float {
		const float arc = (sign >= 0.0f) ? in.fwdLeftArcHU : in.fwdRightArcHU;
		return (arc >= 0.0f) ? (std::min)(in.frontClearHU, arc) : in.frontClearHU;
	};

	// When curved-arc clearances are provided, pick the turn direction whose actual circular arc
	// fits cleanly if the preferred side is blocked or near a 180-deg turnaround (|err| >= 115 deg).
	if (in.revLeftArcHU >= 0.0f || in.revRightArcHU >= 0.0f ||
		in.fwdLeftArcHU >= 0.0f || in.fwdRightArcHU >= 0.0f)
	{
		const float prefBest = (std::max)(
			in.rearSafe ? effRearFor(chosenTurnSign) : 0.0f,
			in.frontSafe ? effFrontFor(chosenTurnSign) : 0.0f);
		const float oppSign = -chosenTurnSign;
		const float oppBest = (std::max)(
			in.rearSafe ? effRearFor(oppSign) : 0.0f,
			in.frontSafe ? effFrontFor(oppSign) : 0.0f);
		if ((prefBest < kMinLegClearanceHU && oppBest > prefBest + 25.0f) ||
			(absErr >= 115.0f && oppBest > prefBest + 80.0f))
		{
			chosenTurnSign = oppSign;
		}
	}

	const float rearEff = effRearFor(chosenTurnSign);
	const float frontEff = effFrontFor(chosenTurnSign);
	const bool rearPreferred = in.rearSafe && rearEff >= kMinLegClearanceHU;
	const bool frontPreferred = in.frontSafe && frontEff >= kMinLegClearanceHU;
	const bool rearEmergency = in.rearSafe && rearEff >= kEmergencyMinClearanceHU;
	const bool frontEmergency = in.frontSafe && frontEff >= kEmergencyMinClearanceHU;

	Leg picked = Leg::NONE;
	if (rearPreferred)
		picked = Leg::REVERSE_ARC;
	else if (frontPreferred)
		picked = Leg::FORWARD_ARC;
	else if (rearEmergency || frontEmergency)
	{
		if (rearEmergency && (!frontEmergency || rearEff >= frontEff))
			picked = Leg::REVERSE_ARC;
		else
			picked = Leg::FORWARD_ARC;
	}
	else
	{
		st.Cancel();
		st.cooldownUntil = in.now + kCooldownAfterAbortSec;
		return res;
	}

	st.active = true;
	st.leg = picked;
	st.legCount = 1;
	st.turnSign = chosenTurnSign;
	st.startedAt = in.now;
	st.legStartedAt = in.now;
	st.legStartX = in.posX;
	st.legStartY = in.posY;
	st.legStartAbsErr = absErr;
	st.progressAt = in.now;
	st.progressX = in.posX;
	st.progressY = in.posY;
	st.progressAbsErr = st.legStartAbsErr;

	res.started = true;
	res.initialLeg = picked;
	res.allowHandbrake = false;
	ComputeLegCommand(picked, st.turnSign, in.forwardSpeed, in.maxMove, res.forwardMove, res.sideMove);
	return res;
}

// ---------------------------------------------------------------------------
// 6. Per-tick K-Turn controller (with hysteresis & bounded escalation)
// ---------------------------------------------------------------------------
struct KTurnStepInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	float errDeg = 0.0f;
	float forwardSpeed = 0.0f;
	float maxMove = 368.0f;
	bool allowed = true; // false on retreat, holdBrake, padInside, arrived, commanderCV, etc.
	bool frontSafe = true;
	bool rearSafe = true;
	float frontClearHU = 0.0f;
	float rearClearHU = 0.0f;
	// TODO 48 (Stage 2): Optional curved-arc clearances for the current leg & opposite leg (< 0 = unused).
	float activeArcClearHU = -1.0f;
	float oppArcClearHU = -1.0f;
};

struct KTurnStepResult
{
	bool keepActive = false;
	bool switchedLeg = false;
	bool escalateToStuck = false;
	bool allowHandbrake = false;
	Leg activeLeg = Leg::NONE;
	EndReason endReason = EndReason::NONE;
	float forwardMove = 0.0f;
	float sideMove = 0.0f;
};

inline KTurnStepResult StepKTurn(KTurnState& st, const KTurnStepInput& in)
{
	KTurnStepResult res;
	if (!st.active)
		return res;

	if (!in.allowed)
	{
		st.Cancel();
		res.endReason = EndReason::CANCELLED;
		return res;
	}

	const float normErr = NormalizeYawDeg(in.errDeg);
	const float absErr = std::fabs(normErr);

	// Clean exit once nose points into the forward-drivable cone with safe room ahead.
	if (absErr <= kAlignedExitErrDeg && in.frontSafe && in.frontClearHU >= kExitFrontMinClearHU)
	{
		st.Cancel();
		st.cooldownUntil = in.now + kCooldownAfterAlignedSec;
		res.endReason = EndReason::ALIGNED;
		return res;
	}

	// Hard wall-clock timeout guard.
	if (in.now < st.startedAt || (in.now - st.startedAt) >= kMaxTotalSeconds)
	{
		st.Cancel();
		st.cooldownUntil = in.now + kCooldownAfterAbortSec;
		res.endReason = EndReason::TIME_LIMIT;
		res.escalateToStuck = true;
		return res;
	}

	// Keep turn direction stable near +-180 deg; only refresh sign well away from the wrap seam.
	if (absErr < 135.0f && absErr > 12.0f)
		st.turnSign = (normErr >= 0.0f) ? 1.0f : -1.0f;

	// Track per-leg movement & heading progress for stall detection.
	const float sinceProgressDist = Dist2DXY(st.progressX, st.progressY, in.posX, in.posY);
	const float sinceProgressTurn = st.progressAbsErr - absErr;
	if (sinceProgressDist >= kLegStallMinMoveHU || sinceProgressTurn >= kLegStallMinTurnDeg)
	{
		st.progressAt = in.now;
		st.progressX = in.posX;
		st.progressY = in.posY;
		st.progressAbsErr = absErr;
	}
	else if (absErr < st.progressAbsErr)
	{
		st.progressAbsErr = absErr;
	}

	const bool curReverse = (st.leg == Leg::REVERSE_ARC);
	const bool curDirSafe = curReverse ? in.rearSafe : in.frontSafe;
	const float curRawClear = curReverse ? in.rearClearHU : in.frontClearHU;
	const float curDirClear = (in.activeArcClearHU >= 0.0f) ? (std::min)(curRawClear, in.activeArcClearHU) : curRawClear;
	const bool oppDirSafe = curReverse ? in.frontSafe : in.rearSafe;
	const float oppRawClear = curReverse ? in.frontClearHU : in.rearClearHU;
	const float oppDirClear = (in.oppArcClearHU >= 0.0f) ? (std::min)(oppRawClear, in.oppArcClearHU) : oppRawClear;

	const float legElapsed = (in.now >= st.legStartedAt) ? (in.now - st.legStartedAt) : 0.0f;
	const float legMoved = Dist2DXY(st.legStartX, st.legStartY, in.posX, in.posY);
	const float legErrGain = st.legStartAbsErr - absErr;

	const bool hitEndStop = !curDirSafe || curDirClear < kLegSwitchStopClearHU;
	const bool legStalled = (in.now - st.progressAt) >= kLegStallWindowSeconds;
	// If wide-open room remains in the current direction (>= 160 HU), let a smooth arc keep turning
	// up to kMaxLegHoldSeconds (or ALIGNED) instead of cutting it short at 1.15 s.
	const bool normalLegComplete =
		(legElapsed >= kMaxLegHoldSeconds) ||
		(legElapsed >= kMinLegHoldSeconds && curDirClear < 160.0f &&
		 (legMoved >= kLegProgressSwitchDistHU || legErrGain >= kLegErrSwitchDeg));

	if (hitEndStop || legStalled || normalLegComplete)
	{
		const bool oppViable = oppDirSafe && oppDirClear >= kEmergencyMinClearanceHU;
		if (st.legCount >= kMaxLegs)
		{
			st.Cancel();
			st.cooldownUntil = in.now + kCooldownAfterAbortSec;
			res.endReason = EndReason::MAX_LEGS;
			res.escalateToStuck = true;
			return res;
		}
		if (oppViable)
		{
			st.leg = curReverse ? Leg::FORWARD_ARC : Leg::REVERSE_ARC;
			++st.legCount;
			st.legStartedAt = in.now;
			st.legStartX = in.posX;
			st.legStartY = in.posY;
			st.legStartAbsErr = absErr;
			st.progressAt = in.now;
			st.progressX = in.posX;
			st.progressY = in.posY;
			st.progressAbsErr = absErr;
			res.switchedLeg = true;
		}
		else if (!hitEndStop && !legStalled && curDirSafe && curDirClear >= kExitFrontMinClearHU)
		{
			// Opposite side is walled off (e.g. facing a dead wall), but current direction still has
			// clean space and is making progress: continue turning in the current gear for one more leg.
			++st.legCount;
			st.legStartedAt = in.now;
			st.legStartX = in.posX;
			st.legStartY = in.posY;
			st.legStartAbsErr = absErr;
			st.progressAt = in.now;
			st.progressX = in.posX;
			st.progressY = in.posY;
			st.progressAbsErr = absErr;
		}
		else
		{
			st.Cancel();
			st.cooldownUntil = in.now + kCooldownAfterAbortSec;
			res.endReason = EndReason::BOXED_IN;
			res.escalateToStuck = true;
			return res;
		}
	}

	res.keepActive = true;
	res.activeLeg = st.leg;
	res.allowHandbrake = false;
	ComputeLegCommand(st.leg, st.turnSign, in.forwardSpeed, in.maxMove, res.forwardMove, res.sideMove);
	return res;
}

// ---------------------------------------------------------------------------
// 7. Rolling-Arc vs. Stand-Pivot vs. Proactive K-Turn Arbitration
//    Replaces rigid stop-and-pivot at |err| > 50 deg on open roads with smooth
//    speed-regulated rolling arcs, reserving neutral turns for tight spaces with
//    swing clearance and launching K-Turns proactively when flanks are cramped.
// ---------------------------------------------------------------------------
enum class TurnMode : std::uint8_t
{
	ROLLING_DRIVE = 0,
	ROLLING_ARC = 1,
	STAND_PIVOT = 2,
	START_KTURN = 3
};

struct TurnModeInput
{
	bool pivots = false;
	bool retreating = false;
	bool padInside = false;
	bool commanderCV = false;
	bool postReverseAlignActive = false;
	bool atPassage = false;
	bool headingObstacleClose = false;
	bool headingSafe = true;
	bool rearSafe = true;
	bool kTurnCooldownReady = true;
	float absErrDeg = 0.0f;
	float tightPivotMinErrDeg = 50.0f;
	float vehicleWidth = 200.0f;
	float frontClearHU = 420.0f;
	float rearClearHU = 420.0f;
	float leftClearHU = 420.0f;
	float rightClearHU = 420.0f;
};

inline TurnMode EvaluateTurnMode(const TurnModeInput& in)
{
	if (!in.pivots || in.absErrDeg <= in.tightPivotMinErrDeg)
		return TurnMode::ROLLING_DRIVE;

	const float minSide = (std::min)(in.leftClearHU, in.rightClearHU);
	const float totalSide = in.leftClearHU + in.rightClearHU;

	// Smoother rolling turn: when plenty of open arc space exists ahead and flanks are not
	// cramped, carve through 50..85 deg bends with moderated forward throttle instead of
	// braking to a dead stop for a robotic neutral turn.
	if (!in.postReverseAlignActive && !in.atPassage && !in.headingObstacleClose &&
		!in.padInside && in.headingSafe &&
		in.absErrDeg <= kRollingArcMaxErrDeg &&
		in.frontClearHU >= kRollingArcMinFrontClear &&
		minSide >= in.vehicleWidth * 0.55f)
	{
		return TurnMode::ROLLING_ARC;
	}

	// Proactive K-Turn for non-retreating tanks facing a sharp turn in a cramped corridor/alley
	// where the hull corners cannot swing cleanly in a stationary neutral turn.
	const bool flanksCrampedForPivot =
		(minSide < in.vehicleWidth * 0.58f) || (totalSide < in.vehicleWidth * 1.65f);
	const bool hasLongitudinalRoom =
		(in.rearSafe && in.rearClearHU >= kMinLegClearanceHU) ||
		(in.headingSafe && in.frontClearHU >= kMinLegClearanceHU);
	if (!in.retreating && !in.padInside && !in.commanderCV &&
		!in.postReverseAlignActive && in.kTurnCooldownReady &&
		in.absErrDeg >= kProactiveKTurnMinErrDeg &&
		flanksCrampedForPivot && hasLongitudinalRoom)
	{
		return TurnMode::START_KTURN;
	}

	return TurnMode::STAND_PIVOT;
}

inline float ComputeRollingArcThrottle(const float absErrDeg, const float forwardSpeed, const float maxMove)
{
	// Linearly reduce target arc speed from 260 HU/s at 50 deg down to 145 HU/s at 85 deg.
	const float t = ClampFloat((absErrDeg - 50.0f) / 35.0f, 0.0f, 1.0f);
	const float targetSpeed = 260.0f - t * 115.0f;
	if (forwardSpeed > targetSpeed + 45.0f)
		return -maxMove * 0.45f;
	if (forwardSpeed > targetSpeed)
		return maxMove * 0.25f;
	return maxMove * (0.70f - t * 0.20f);
}

// ---------------------------------------------------------------------------
// 8. Finalize Vehicle-Clip Clamp Arbitration (fixes #80/#67 total freeze)
//    Never clobber active neutral-turn pivots or K-Turns/reverses away from a clip.
// ---------------------------------------------------------------------------
inline bool ShouldClampVehicleClip(const bool clipBlockedRoute, const bool hasRoute,
	const bool clipAheadHeading, const bool clipBehindHeading,
	const bool kTurnActive, const bool activeReverse, const bool activeNeutralTurn,
	const float forwardMove)
{
	if (activeNeutralTurn)
		return false;
	if (kTurnActive || activeReverse)
	{
		if (forwardMove > 0.0f)
			return clipAheadHeading;
		if (forwardMove < 0.0f)
			return clipBehindHeading;
		return false;
	}
	if (forwardMove <= 0.0f)
		return false;
	return clipAheadHeading || (clipBlockedRoute && !hasRoute);
}

} // namespace EmpiresVehicleKTurn

#endif // BOT_EMPIRES_VEHICLE_KTURN_H
