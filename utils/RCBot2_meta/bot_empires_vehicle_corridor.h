// SDK-free corridor stuck-reverse alignment, portal lane sampling, and macro gate hysteresis
// for driven Empires vehicles.
// All yaws are in degrees in the world XY frame (0 = +X, 90 = +Y, counter-clockwise positive).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace EmpiresVehicleCorridor
{
// 1. Angle and 2D geometry helpers (SDK-free).
constexpr float kPi = 3.14159265358979323846f;

inline float DegToRad(float deg)
{
	return deg * (kPi / 180.0f);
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

inline float YawToDeg(float dx, float dy)
{
	if (dx == 0.0f && dy == 0.0f)
		return 0.0f;
	return NormalizeYawDeg(std::atan2(dy, dx) * (180.0f / kPi));
}

inline float Dist2DXY(float ax, float ay, float bx, float by)
{
	const float dx = ax - bx;
	const float dy = ay - by;
	return std::sqrt(dx * dx + dy * dy);
}

inline float ClampFloat(float v, float lo, float hi)
{
	return (std::max)(lo, (std::min)(hi, v));
}

// 2. Shared constants.
constexpr float kPostReverseAlignSeconds = 3.5f;
constexpr float kTightPivotMinErrDeg = 15.0f;
constexpr float kDefaultPivotMinErrDeg = 50.0f;

constexpr float kMinCorridorReverseDist = 180.0f;
constexpr float kMaxCorridorReverseDist = 290.0f;
constexpr float kAlignedHeadingTolDeg = 14.0f;
constexpr float kAlignedCrossTrackTol = 55.0f;

constexpr float kSteppedOffset1 = 45.0f;
constexpr float kSteppedOffset2 = 85.0f;
constexpr float kSteppedOffset3 = 125.0f;

constexpr float kFarGoalDistThreshold = 3500.0f;
constexpr float kFarGoalDeadbandFrac = 0.18f;
constexpr float kFarGoalDeadbandMin = 500.0f;
constexpr float kFarGoalDeadbandMax = 2500.0f;

constexpr float kMacroFlipAngleDeg = 65.0f;
constexpr float kMacroFlipAnchorSep = 1600.0f;
constexpr float kMacroFlipMinSavingsDist = 2800.0f;
constexpr float kMacroFlipMinSavingsRatio = 0.22f;

// 3. Per-vehicle corridor reverse state (embedded in EmpiresVehicleBrain).
struct CorridorReverseState
{
	bool active = false;
	int attempt = 0;
	float corridorAxisDeg = 0.0f;
	float laneCenterX = 0.0f;
	float laneCenterY = 0.0f;
	float lateralOffset = 0.0f; // positive = left of corridor axis, negative = right
	float startX = 0.0f;
	float startY = 0.0f;
	float lastPillarX = 0.0f;
	float lastPillarY = 0.0f;
	float lastPillarAt = -100.0f;
	float postReverseAlignUntil = 0.0f;
};

// 4. S-curve reverse alignment and stepped lateral offset away from pillars.
inline float ComputeSteppedLateralOffset(int attempt, float awaySideSign, float maxSafeShift)
{
	if (awaySideSign == 0.0f)
		return 0.0f;
	const float sign = (awaySideSign > 0.0f) ? 1.0f : -1.0f;
	float step = kSteppedOffset1;
	if (attempt >= 3)
		step = kSteppedOffset3;
	else if (attempt == 2)
		step = kSteppedOffset2;
	const float clampedMag = ClampFloat(step, 0.0f, (std::max)(0.0f, maxSafeShift));
	return clampedMag * sign;
}

struct BeginCorridorReverseInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	float corridorAxisDeg = 0.0f;
	float laneCenterX = 0.0f;
	float laneCenterY = 0.0f;
	bool hasWallNormal = false;
	float wallNormalX = 0.0f;
	float wallNormalY = 0.0f;
	float leftClear = 1000.0f;
	float rightClear = 1000.0f;
	float halfWidth = 70.0f;
};

inline void BeginCorridorReverse(CorridorReverseState& st, const BeginCorridorReverseInput& in)
{
	const float dtSincePillar = in.now - st.lastPillarAt;
	const bool repeatNearPillar =
		(dtSincePillar >= 0.0f && dtSincePillar < 25.0f) &&
		(Dist2DXY(in.posX, in.posY, st.lastPillarX, st.lastPillarY) < 420.0f);
	if (repeatNearPillar)
		st.attempt = (st.attempt >= 1) ? (st.attempt + 1) : 1;
	else
		st.attempt = 1;

	const float axisDeg = NormalizeYawDeg(in.corridorAxisDeg);
	const float axisRad = DegToRad(axisDeg);
	const float leftX = -std::sin(axisRad);
	const float leftY = std::cos(axisRad);

	float awaySideSign = 0.0f;
	if (in.hasWallNormal)
	{
		const float nLen = std::sqrt(in.wallNormalX * in.wallNormalX + in.wallNormalY * in.wallNormalY);
		if (nLen > 1e-4f)
		{
			const float dotLeft = (in.wallNormalX * leftX + in.wallNormalY * leftY) / nLen;
			if (std::fabs(dotLeft) > 0.15f)
				awaySideSign = (dotLeft > 0.0f) ? 1.0f : -1.0f;
		}
	}

	if (awaySideSign == 0.0f)
	{
		const float rawCrossTrack =
			(in.posX - in.laneCenterX) * leftX + (in.posY - in.laneCenterY) * leftY;
		if (std::fabs(rawCrossTrack) > 1e-3f)
			awaySideSign = (rawCrossTrack > 0.0f) ? -1.0f : 1.0f;
		else
			awaySideSign = (in.leftClear >= in.rightClear) ? 1.0f : -1.0f;
	}

	const float sideClear = (awaySideSign > 0.0f) ? in.leftClear : in.rightClear;
	const float maxSafeShift = sideClear - in.halfWidth - 20.0f;

	st.active = true;
	st.corridorAxisDeg = axisDeg;
	st.laneCenterX = in.laneCenterX;
	st.laneCenterY = in.laneCenterY;
	st.lateralOffset = ComputeSteppedLateralOffset(st.attempt, awaySideSign, maxSafeShift);
	st.startX = in.posX;
	st.startY = in.posY;
	st.lastPillarX = in.posX;
	st.lastPillarY = in.posY;
	st.lastPillarAt = in.now;
}

struct CorridorReverseStepInput
{
	float posX = 0.0f;
	float posY = 0.0f;
	float headingDeg = 0.0f;
	float forwardSpeed = 0.0f;
	float maxMove = 450.0f;
	float leftClear = 1000.0f;
	float rightClear = 1000.0f;
	float halfWidth = 70.0f;
};

struct CorridorReverseStepResult
{
	float sideMove = 0.0f;
	float backedDist = 0.0f;
	float headingErrDeg = 0.0f;
	float crossTrack = 0.0f;
	bool readyToAdvance = false;
};

inline CorridorReverseStepResult StepCorridorReverse(
	const CorridorReverseState& st,
	const CorridorReverseStepInput& in)
{
	CorridorReverseStepResult out;

	const float axisDeg = NormalizeYawDeg(st.corridorAxisDeg);
	const float axisRad = DegToRad(axisDeg);
	const float leftX = -std::sin(axisRad);
	const float leftY = std::cos(axisRad);

	const float targetX = st.laneCenterX + leftX * st.lateralOffset;
	const float targetY = st.laneCenterY + leftY * st.lateralOffset;

	out.crossTrack = (in.posX - targetX) * leftX + (in.posY - targetY) * leftY;
	out.backedDist = Dist2DXY(in.posX, in.posY, st.startX, st.startY);

	const float axisOffset = NormalizeYawDeg(in.headingDeg - axisDeg);
	out.headingErrDeg = -axisOffset;

	// Two-stage S-curve steering law in reverse (v_f < 0):
	//   crossTrack_dot = -|v| * sin(axisOffset)
	//   sideMove > 0 increases headingDeg (+axisOffset, tail swings right)
	//   sideMove < 0 decreases headingDeg (-axisOffset, tail swings left)
	// Keeping the intercept envelope continuous and capped at 21.5 deg guarantees that any
	// slanted pillar impact (|axisOffset| > |interceptDeg| with same sign as crossTrack)
	// monotonically reduces |headingErrDeg| from the first reverse tick without chatter, while
	// a parallel offset (axisOffset ~= 0) smoothly builds an S-curve intercept and straightens
	// back onto corridorAxisDeg as taper -> 0.
	const float taper =
		(std::fabs(out.crossTrack) < 18.0f)
			? 0.0f
			: (out.backedDist < 110.0f
				   ? 1.0f
				   : ClampFloat(1.0f - (out.backedDist - 110.0f) / 100.0f, 0.0f, 1.0f));
	const float interceptDeg = ClampFloat(0.28f * out.crossTrack * taper, -21.5f, 21.5f);
	const float desiredAxisOffset = interceptDeg;

	const float desiredHeading = NormalizeYawDeg(axisDeg + desiredAxisOffset);
	float delta = NormalizeYawDeg(desiredHeading - in.headingDeg);

	// Extra straightening authority when already slanted into the pillar beyond the intercept
	// envelope; continuous at |axisOffset| == |interceptDeg| because delta == 0 there.
	if ((axisOffset * out.crossTrack > 0.0f) && (std::fabs(axisOffset) > std::fabs(interceptDeg)))
		delta *= 1.5f;

	float sideMove =
		(in.forwardSpeed > 30.0f) ? 0.0f : (ClampFloat(delta / 32.0f, -1.0f, 1.0f) * in.maxMove);

	// Flank protection against center pillars: in reverse, sideMove > 0 swings the rear right
	// and sideMove < 0 swings the rear left.
	const float flankCap = 0.35f * (std::max)(0.0f, in.maxMove);
	if (in.rightClear < in.halfWidth + 24.0f && sideMove > flankCap)
		sideMove = flankCap;
	if (in.leftClear < in.halfWidth + 24.0f && sideMove < -flankCap)
		sideMove = -flankCap;

	out.sideMove = sideMove;
	out.readyToAdvance =
		(out.backedDist >= kMinCorridorReverseDist &&
		 std::fabs(axisOffset) <= kAlignedHeadingTolDeg &&
		 std::fabs(out.crossTrack) <= kAlignedCrossTrackTol) ||
		(out.backedDist >= kMaxCorridorReverseDist);
	return out;
}

inline float EffectivePivotMinErrDeg(
	float basePivotMinErrDeg,
	bool postReverseAlignActive,
	bool narrowAhead,
	bool headingObstacleClose)
{
	if (postReverseAlignActive || (narrowAhead && headingObstacleClose))
		return kTightPivotMinErrDeg;
	return basePivotMinErrDeg;
}

inline bool ShouldDeferEdgeBlockOnPillarHit(
	int attempt,
	bool narrowCorridor,
	float absAxisHeadingErrDeg,
	bool hitWorldOrStaticPillar)
{
	return hitWorldOrStaticPillar &&
		   attempt <= 2 &&
		   (narrowCorridor || std::fabs(absAxisHeadingErrDeg) >= 18.0f);
}

// 5. Portal lane offset sampling for StartExitsThroughBuildings.
inline std::size_t BuildPortalLaneOffsets(float clampedOffset, float room, float outOffsets[7])
{
	if (outOffsets == nullptr)
		return 0;

	const float safeRoom = (std::max)(0.0f, room);
	const float clampedBase = ClampFloat(clampedOffset, -safeRoom, safeRoom);
	const float candidates[8] = {
		clampedBase,
		0.0f,
		ClampFloat(clampedBase + 0.45f * safeRoom, -safeRoom, safeRoom),
		ClampFloat(clampedBase - 0.45f * safeRoom, -safeRoom, safeRoom),
		ClampFloat(0.75f * safeRoom, -safeRoom, safeRoom),
		ClampFloat(-0.75f * safeRoom, -safeRoom, safeRoom),
		ClampFloat(0.95f * safeRoom, -safeRoom, safeRoom),
		ClampFloat(-0.95f * safeRoom, -safeRoom, safeRoom)
	};

	std::size_t count = 0;
	for (std::size_t i = 0; i < 8 && count < 7; ++i)
	{
		const float cand = candidates[i];
		bool duplicate = false;
		for (std::size_t j = 0; j < count; ++j)
		{
			if (std::fabs(cand - outOffsets[j]) < 16.0f)
			{
				duplicate = true;
				break;
			}
		}
		if (!duplicate)
			outOffsets[count++] = cand;
	}
	return count;
}

// 6. Macro gate / corridor hysteresis for moving distant goals (e.g. kind=cv).
inline float GoalMoveReplanThreshold(int goalKind, float originToGoalDist)
{
	if (goalKind == 4 || originToGoalDist > kFarGoalDistThreshold)
	{
		return ClampFloat(
			kFarGoalDeadbandFrac * originToGoalDist,
			kFarGoalDeadbandMin,
			kFarGoalDeadbandMax);
	}
	return kFarGoalDeadbandMin;
}

inline bool ShouldTriggerGoalMoveReplan(
	int goalKind,
	float originToGoalDist,
	float routeGoalMoveDist)
{
	return routeGoalMoveDist > GoalMoveReplanThreshold(goalKind, originToGoalDist);
}

struct CorridorHysteresisInput
{
	float originX = 0.0f;
	float originY = 0.0f;
	float oldAnchorX = 0.0f;
	float oldAnchorY = 0.0f;
	float newAnchorX = 0.0f;
	float newAnchorY = 0.0f;
	float oldRemainingLen = 0.0f;
	float newPathLen = 0.0f;
	float goalShiftDist = 0.0f;
	bool currentCorridorBlocked = false;
	bool hasCommittedCorridor = false;
};

struct CorridorHysteresisDecision
{
	bool keepCurrentCorridor = false;
	float anchorAngleDiffDeg = 0.0f;
	float anchorSeparation = 0.0f;
	float expectedSavings = 0.0f;
};

inline CorridorHysteresisDecision EvaluateCorridorHysteresis(const CorridorHysteresisInput& in)
{
	CorridorHysteresisDecision out;
	if (!in.hasCommittedCorridor)
	{
		out.keepCurrentCorridor = false;
		return out;
	}

	const float oldDx = in.oldAnchorX - in.originX;
	const float oldDy = in.oldAnchorY - in.originY;
	const float newDx = in.newAnchorX - in.originX;
	const float newDy = in.newAnchorY - in.originY;
	const float oldLen = std::sqrt(oldDx * oldDx + oldDy * oldDy);
	const float newLen = std::sqrt(newDx * newDx + newDy * newDy);
	if (oldLen > 1e-3f && newLen > 1e-3f)
	{
		const float oldYaw = YawToDeg(oldDx, oldDy);
		const float newYaw = YawToDeg(newDx, newDy);
		out.anchorAngleDiffDeg = std::fabs(NormalizeYawDeg(newYaw - oldYaw));
	}

	out.anchorSeparation = Dist2DXY(in.oldAnchorX, in.oldAnchorY, in.newAnchorX, in.newAnchorY);

	const float expectedOldTotal =
		(std::max)(0.0f, in.oldRemainingLen) + (std::max)(0.0f, in.goalShiftDist);
	out.expectedSavings = expectedOldTotal - in.newPathLen;

	if (in.currentCorridorBlocked)
	{
		out.keepCurrentCorridor = false;
		return out;
	}

	const bool isMacroFlip =
		(out.anchorAngleDiffDeg > kMacroFlipAngleDeg) ||
		(out.anchorSeparation > kMacroFlipAnchorSep);

	if (isMacroFlip)
	{
		const bool enoughDistSavings = (out.expectedSavings >= kMacroFlipMinSavingsDist);
		const bool enoughRatioSavings =
			(in.newPathLen <= (1.0f - kMacroFlipMinSavingsRatio) * expectedOldTotal);
		out.keepCurrentCorridor = !(enoughDistSavings && enoughRatioSavings);
	}
	else
	{
		out.keepCurrentCorridor = false;
	}

	return out;
}

} // namespace EmpiresVehicleCorridor
