// SDK-free reverse-retreat & retreat-park lifecycle logic for Empires vehicles.
// Designed to be embedded in EmpiresVehicleBrain (ReverseRetreatState) and
// unit-tested standalone (bot_empires_vehicle_retreat_test.cpp).
#ifndef BOT_EMPIRES_VEHICLE_RETREAT_H
#define BOT_EMPIRES_VEHICLE_RETREAT_H

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace EmpiresVehicleRetreat
{

// ---------------------------------------------------------------------------
// 1. Tunable constants
// ---------------------------------------------------------------------------
constexpr float kReverseRetreatMaxSpeed = 280.0f;
constexpr float kReverseRetreatMaxSeconds = 9.0f;
constexpr float kReverseRetreatMinBreakoutDist = 260.0f;
constexpr float kReverseRetreatStallWindow = 2.2f;
constexpr float kReverseRetreatStallMinMove = 55.0f;
constexpr float kReverseRetreatCooldown = 6.0f;
constexpr float kReverseSteerFullLockDeg = 38.0f;
constexpr float kForwardBrakeBeforeSteerSpeed = 35.0f;

// Separates passive Composite/Regen armor trickle (~1.5..6.0 HP/s) cleanly from
// active Engineer wrench or Repair Pad healing (>= 25 HP/s).
constexpr float kPassiveArmorRegenCeilingPerSec = 12.0f;
constexpr float kRepairRateWindowMinSeconds = 0.25f;
constexpr float kRepairRateFastDetectMinDt = 0.05f;
constexpr float kRepairRateFastDetectMinGain = 2.5f;
constexpr float kHullRepairMinGain = 0.5f;

constexpr float kRetreatParkNoRepairTimeout = 20.0f;
constexpr float kRetreatParkClaimedNoRepairTimeout = 30.0f;
constexpr float kRetreatParkActiveSilence = 8.0f;
constexpr float kRetreatParkHardCeilingSeconds = 45.0f;
constexpr float kRetreatTotalNoActiveRepairTimeout = 120.0f;
constexpr float kRetreatParkReentryLockRadius = 350.0f;
constexpr float kRetreatParkReentryCooldown = 15.0f;
constexpr int kMaxRetreatParks = 3;

// ---------------------------------------------------------------------------
// 2. SDK-free angle & geometry helpers
// ---------------------------------------------------------------------------
inline float ClampFloat(float v, float lo, float hi)
{
	return (std::max)(lo, (std::min)(hi, v));
}

inline float NormalizeYawDeg(float deg)
{
	if (!std::isfinite(deg))
		return 0.0f;
	float y = std::fmod(deg, 360.0f);
	if (y > 180.0f)
		y -= 360.0f;
	else if (y <= -180.0f)
		y += 360.0f;
	return y;
}

inline float YawToDeg(float fromX, float fromY, float toX, float toY)
{
	const float dx = toX - fromX;
	const float dy = toY - fromY;
	if (dx * dx + dy * dy < 1e-6f)
		return 0.0f;
	constexpr float kRadToDeg = 57.2957795130823208768f;
	return NormalizeYawDeg(std::atan2(dy, dx) * kRadToDeg);
}

inline float Dist2DXY(float ax, float ay, float bx, float by)
{
	const float dx = bx - ax;
	const float dy = by - ay;
	return std::sqrt(dx * dx + dy * dy);
}

// ---------------------------------------------------------------------------
// 3. Per-vehicle reverse-retreat & park lifecycle state
// ---------------------------------------------------------------------------
struct ReverseRetreatState
{
	bool active = false;
	float startedAt = 0.0f;
	float until = 0.0f;
	float cooldownUntil = 0.0f;
	float startX = 0.0f;
	float startY = 0.0f;
	float progressX = 0.0f;
	float progressY = 0.0f;
	float progressAt = 0.0f;
	float lastHullHealth = -1.0f;
	float lastTotalHealth = -1.0f;
	float lastSampleAt = 0.0f;
	float lastActiveRepairAt = 0.0f;
	float lastParkExitX = 0.0f;
	float lastParkExitY = 0.0f;
	float lastParkExitAt = -100.0f;
	int corridorPivotBlocks = 0;

	void ResetForRetreatStart(float now, float hullHealth, float totalHealth)
	{
		active = false;
		startedAt = 0.0f;
		until = 0.0f;
		cooldownUntil = 0.0f;
		startX = 0.0f;
		startY = 0.0f;
		progressX = 0.0f;
		progressY = 0.0f;
		progressAt = 0.0f;
		lastHullHealth = hullHealth;
		lastTotalHealth = totalHealth;
		lastSampleAt = now;
		lastActiveRepairAt = now;
		corridorPivotBlocks = 0;
		if (now < lastParkExitAt)
		{
			lastParkExitX = 0.0f;
			lastParkExitY = 0.0f;
			lastParkExitAt = -100.0f;
		}
	}

	void RecordParkExit(float x, float y, float now)
	{
		lastParkExitX = x;
		lastParkExitY = y;
		lastParkExitAt = now;
	}
};

// ---------------------------------------------------------------------------
// 4. Geometry / clearance predicates
// ---------------------------------------------------------------------------
inline bool IsInTightGateOrCorridor(bool atPassageNow, bool ctxNarrow, float distToGate,
                                    float vehicleWidth, float leftClear, float rightClear,
                                    bool inFactoryBay)
{
	return inFactoryBay || atPassageNow || (ctxNarrow && distToGate < 560.0f) ||
	       ((std::min)(leftClear, rightClear) < vehicleWidth * 0.62f) ||
	       (leftClear + rightClear < (std::max)(vehicleWidth * 1.95f, 400.0f));
}

inline bool HasTurnRadiusClearance(float vehicleWidth, float chassisMinTurnRadius,
                                   float leftClear, float rightClear, bool inTightGate)
{
	return !inTightGate && leftClear >= vehicleWidth * 0.80f &&
	       rightClear >= vehicleWidth * 0.80f &&
	       (leftClear + rightClear) >=
	           (std::max)(vehicleWidth * 2.15f, chassisMinTurnRadius * 1.35f);
}

// ---------------------------------------------------------------------------
// 5. Reverse-retreat trigger, startup & per-tick controller
// ---------------------------------------------------------------------------
inline bool ShouldStartReverseRetreat(const ReverseRetreatState& st, float now, bool retreating,
                                      bool commanderCV, bool padInside, bool parkValid,
                                      bool pivotStalled, bool inTightCorridor,
                                      float routeYawErrDeg, bool rearSafe, bool rearLineClear)
{
	if (st.active || now < st.cooldownUntil || !retreating || commanderCV || padInside ||
	    parkValid || !rearSafe || !rearLineClear)
	{
		return false;
	}
	const float absYawErr = std::fabs(NormalizeYawDeg(routeYawErrDeg));
	return (pivotStalled && absYawErr >= 75.0f) || (inTightCorridor && absYawErr >= 100.0f);
}

inline void StartReverseRetreat(ReverseRetreatState& st, float now, float posX, float posY,
                                bool fromPivotBlocked)
{
	st.active = true;
	st.startedAt = now;
	st.until = now + kReverseRetreatMaxSeconds;
	st.startX = posX;
	st.startY = posY;
	st.progressX = posX;
	st.progressY = posY;
	st.progressAt = now;
	if (fromPivotBlocked)
		++st.corridorPivotBlocks;
}

enum class ReverseEndReason
{
	NONE,
	CLEAR_TO_TURN,
	THREAT_OVER,
	REAR_BLOCKED,
	STALLED,
	TIME_LIMIT
};

inline const char* ReverseEndReasonName(ReverseEndReason reason)
{
	switch (reason)
	{
	case ReverseEndReason::NONE:          return "none";
	case ReverseEndReason::CLEAR_TO_TURN: return "clear_to_turn";
	case ReverseEndReason::THREAT_OVER:   return "threat_over";
	case ReverseEndReason::REAR_BLOCKED:  return "rear_blocked";
	case ReverseEndReason::STALLED:       return "stalled";
	case ReverseEndReason::TIME_LIMIT:    return "time_limit";
	}
	return "unknown";
}

struct ReverseRetreatStepInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	float headingDeg = 0.0f;
	float forwardSpeed = 0.0f;
	float maxMove = 450.0f;
	float rearTargetX = 0.0f;
	float rearTargetY = 0.0f;
	float routeYawErrDeg = 0.0f;
	float vehicleWidth = 200.0f;
	float chassisMinTurnRadius = 300.0f;
	float leftClear = 0.0f;
	float rightClear = 0.0f;
	bool inTightGate = false;
	bool retreating = false;
	bool arrivedAtGoal = false;
	bool rearSafe = false;
	bool rearLineClear = false;
};

struct ReverseRetreatStepResult
{
	bool keepActive = false;
	float forwardMove = 0.0f;
	float sideMove = 0.0f;
	float backedDist = 0.0f;
	ReverseEndReason endReason = ReverseEndReason::NONE;
	bool escalate = false;
};

inline ReverseRetreatStepResult StepReverseRetreat(ReverseRetreatState& st,
                                                   const ReverseRetreatStepInput& in)
{
	ReverseRetreatStepResult res;
	if (!st.active)
		return res;

	const float backedDist = Dist2DXY(st.startX, st.startY, in.posX, in.posY);
	res.backedDist = backedDist;

	if (!in.retreating || in.arrivedAtGoal)
	{
		st.active = false;
		res.keepActive = false;
		res.endReason = ReverseEndReason::THREAT_OVER;
		return res;
	}

	if (!in.rearSafe || !in.rearLineClear)
	{
		st.active = false;
		st.cooldownUntil = in.now + kReverseRetreatCooldown;
		res.keepActive = false;
		res.endReason = ReverseEndReason::REAR_BLOCKED;
		res.escalate = true;
		return res;
	}

	const float absRouteYawErr = std::fabs(NormalizeYawDeg(in.routeYawErrDeg));
	if ((backedDist >= kReverseRetreatMinBreakoutDist &&
	     HasTurnRadiusClearance(in.vehicleWidth, in.chassisMinTurnRadius, in.leftClear,
	                            in.rightClear, in.inTightGate)) ||
	    absRouteYawErr < 60.0f)
	{
		st.active = false;
		st.corridorPivotBlocks = 0;
		res.keepActive = false;
		res.endReason = ReverseEndReason::CLEAR_TO_TURN;
		return res;
	}

	if (in.now >= st.until)
	{
		st.active = false;
		st.cooldownUntil = in.now + kReverseRetreatCooldown;
		res.keepActive = false;
		res.endReason = ReverseEndReason::TIME_LIMIT;
		res.escalate = true;
		return res;
	}

	if (Dist2DXY(st.progressX, st.progressY, in.posX, in.posY) >= kReverseRetreatStallMinMove)
	{
		st.progressX = in.posX;
		st.progressY = in.posY;
		st.progressAt = in.now;
	}
	else if ((in.now - st.progressAt) >= kReverseRetreatStallWindow)
	{
		st.active = false;
		st.cooldownUntil = in.now + kReverseRetreatCooldown;
		res.keepActive = false;
		res.endReason = ReverseEndReason::STALLED;
		res.escalate = true;
		return res;
	}

	res.keepActive = true;
	res.endReason = ReverseEndReason::NONE;
	res.forwardMove = (in.forwardSpeed < -kReverseRetreatMaxSpeed) ? 0.0f : -in.maxMove;

	float rearErr = 0.0f;
	if (Dist2DXY(in.posX, in.posY, in.rearTargetX, in.rearTargetY) > 1e-3f)
	{
		const float rearHeading = NormalizeYawDeg(in.headingDeg + 180.0f);
		rearErr = NormalizeYawDeg(
		    YawToDeg(in.posX, in.posY, in.rearTargetX, in.rearTargetY) - rearHeading);
	}
	res.sideMove = (in.forwardSpeed > kForwardBrakeBeforeSteerSpeed)
	                   ? 0.0f
	                   : ClampFloat(rearErr / kReverseSteerFullLockDeg, -0.85f, 0.85f) *
	                         in.maxMove;
	return res;
}

// ---------------------------------------------------------------------------
// 6. Active-repair detection (immune to passive Composite/Regen armor trickle)
// ---------------------------------------------------------------------------
inline bool UpdateActiveRepairTimestamp(ReverseRetreatState& st, float now, float hullHealth,
                                        float totalHealth, bool padDamageCooldownGrace)
{
	// First sample or clock reset: initialize baseline cleanly.
	if (st.lastSampleAt <= 0.0f || st.lastHullHealth < 0.0f || st.lastTotalHealth < 0.0f ||
	    now < st.lastSampleAt)
	{
		st.lastHullHealth = hullHealth;
		st.lastTotalHealth = totalHealth;
		st.lastSampleAt = now;
		st.lastActiveRepairAt = now;
		return true;
	}

	bool activeRepair = false;

	// Always check hull gains even at sub-tick intervals (passive armor regen
	// never repairs hull). Keep lastHullHealth anchored on small positive drifts
	// so cumulative hull repair crosses kHullRepairMinGain; lower immediately on damage.
	if (hullHealth > st.lastHullHealth + kHullRepairMinGain)
	{
		activeRepair = true;
		st.lastHullHealth = hullHealth;
	}
	else if (hullHealth < st.lastHullHealth)
	{
		st.lastHullHealth = hullHealth;
	}

	if (padDamageCooldownGrace)
	{
		activeRepair = true;
		st.lastTotalHealth = totalHealth;
		st.lastSampleAt = now;
	}
	else if (totalHealth < st.lastTotalHealth)
	{
		// Vehicle took damage: re-anchor the rate window so subsequent repair
		// is measured from the damaged baseline rather than masked by the drop.
		st.lastTotalHealth = totalHealth;
		st.lastSampleAt = now;
	}
	else
	{
		const float dt = now - st.lastSampleAt;
		const float deltaTotal = totalHealth - st.lastTotalHealth;
		if (dt >= kRepairRateWindowMinSeconds)
		{
			if ((deltaTotal / dt) > kPassiveArmorRegenCeilingPerSec)
				activeRepair = true;
			st.lastTotalHealth = totalHealth;
			st.lastSampleAt = now;
		}
		else if (dt > kRepairRateFastDetectMinDt && deltaTotal >= kRepairRateFastDetectMinGain &&
		         (deltaTotal / dt) > kPassiveArmorRegenCeilingPerSec)
		{
			// Fast detection for strong active repair (>= 2.5 HP in > 50 ms)
			// while still immune to quantized +1..2 HP passive armor regen ticks.
			activeRepair = true;
			st.lastTotalHealth = totalHealth;
			st.lastSampleAt = now;
		}
	}

	if (activeRepair)
	{
		st.lastActiveRepairAt = now;
		st.lastTotalHealth = totalHealth;
		st.lastSampleAt = now;
	}
	return activeRepair;
}

// ---------------------------------------------------------------------------
// 7. Retreat-park entry, hold lifecycle & handbrake arbitration
// ---------------------------------------------------------------------------
enum class RetreatParkEntryAction
{
	ALLOW_PARK,
	START_REVERSE_RETREAT,
	ABORT_RETREAT
};

struct RetreatParkEntryInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	int parkCount = 0;
	bool inTightCorridor = false;
	bool rearSafe = false;
	bool rearLineClear = false;
	bool pivotStalled = false;
};

inline RetreatParkEntryAction EvaluateRetreatParkEntry(const ReverseRetreatState& st,
                                                       const RetreatParkEntryInput& in)
{
	// No parking inside tight gate/corridor throats: either reverse out or abort.
	if (in.inTightCorridor)
	{
		if (st.corridorPivotBlocks < 2 && in.rearSafe && in.rearLineClear &&
		    in.now >= st.cooldownUntil)
		{
			return RetreatParkEntryAction::START_REVERSE_RETREAT;
		}
		return RetreatParkEntryAction::ABORT_RETREAT;
	}

	const float sinceParkExit = in.now - st.lastParkExitAt;
	const bool inReentryLock =
	    (st.lastParkExitAt > -50.0f) && (sinceParkExit >= 0.0f) &&
	    (sinceParkExit < kRetreatParkReentryCooldown) &&
	    (Dist2DXY(in.posX, in.posY, st.lastParkExitX, st.lastParkExitY) <
	     kRetreatParkReentryLockRadius);

	if (in.parkCount >= kMaxRetreatParks || inReentryLock || st.corridorPivotBlocks >= 2)
	{
		return RetreatParkEntryAction::ABORT_RETREAT;
	}

	return RetreatParkEntryAction::ALLOW_PARK;
}

enum class RetreatParkHoldAction
{
	HOLD,
	PARK_RETRY,
	ABORT_RETREAT
};

inline RetreatParkHoldAction EvaluateRetreatParkHold(float now, float parkSince,
                                                     float lastActiveRepairAt, int parkCount,
                                                     bool engineerClaimActive,
                                                     bool insidePadAura,
                                                     bool padDamageCooldownGrace)
{
	if (insidePadAura && padDamageCooldownGrace)
		return RetreatParkHoldAction::HOLD;

	const float parkElapsed = now - parkSince;
	const float sinceActive = now - lastActiveRepairAt;

	// Hard wall-clock ceiling per retreat-park outside a repair pad aura,
	// even if an engineer claim or brief repair occurred.
	if (!insidePadAura && parkElapsed >= kRetreatParkHardCeilingSeconds)
	{
		return (parkCount >= kMaxRetreatParks) ? RetreatParkHoldAction::ABORT_RETREAT
		                                       : RetreatParkHoldAction::PARK_RETRY;
	}

	const float noRepairLimit =
	    engineerClaimActive ? kRetreatParkClaimedNoRepairTimeout : kRetreatParkNoRepairTimeout;
	if (parkElapsed > noRepairLimit && sinceActive > kRetreatParkActiveSilence)
	{
		return (parkCount >= kMaxRetreatParks) ? RetreatParkHoldAction::ABORT_RETREAT
		                                       : RetreatParkHoldAction::PARK_RETRY;
	}

	return RetreatParkHoldAction::HOLD;
}

inline bool ShouldApplyRetreatHandbrake(bool retreating, bool parkValid, bool ammoWaiting,
                                        bool arrivedAtRepairGoal, bool retreatReversing,
                                        float forwardMove, float sideMove, float forwardSpeed)
{
	return retreating && !retreatReversing &&
	       (parkValid || ammoWaiting || arrivedAtRepairGoal) && forwardMove == 0.0f &&
	       std::fabs(sideMove) < 1.0f && std::fabs(forwardSpeed) < 120.0f;
}

} // namespace EmpiresVehicleRetreat

#endif // BOT_EMPIRES_VEHICLE_RETREAT_H
