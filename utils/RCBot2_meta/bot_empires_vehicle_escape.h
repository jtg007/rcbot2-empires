// SDK-free bounded local curved escape search & open-trail waypoint backtracking (TODO 48 Stage 4).
// Triggered ONLY on vehicle stuck/bottleneck escalation (stuckReverses >= 2 or K-Turn stall),
// adding 0 ms overhead during normal driving. Embedded in EmpiresVehicleBrain (EscapeState).
#ifndef BOT_EMPIRES_VEHICLE_ESCAPE_H
#define BOT_EMPIRES_VEHICLE_ESCAPE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace EmpiresVehicleEscape
{

constexpr int kTrailCapacity = 8;
constexpr float kTrailMinSpacingHU = 220.0f;
constexpr float kTrailMinRecordSpeed = 140.0f;

constexpr float kEscapeMinClearanceHU = 110.0f;
constexpr float kEscapeLegMaxSeconds = 1.85f;
constexpr float kEscapeTotalMaxSeconds = 3.80f;
constexpr float kEscapeStallWindowSec = 0.85f;
constexpr float kEscapeStallMinMoveHU = 22.0f;
constexpr float kEscapeTargetGainHU = 190.0f;
constexpr float kEscapeCooldownSec = 4.0f;
constexpr float kEscapeMaxSpeed = 230.0f;

struct TrailPoint
{
	float x = 0.0f;
	float y = 0.0f;
	float headingDeg = 0.0f;
	bool valid = false;
};

struct EscapeTrail
{
	TrailPoint ring[kTrailCapacity];
	int head = 0;  // next write slot
	int count = 0; // 0..kTrailCapacity

	void Clear()
	{
		head = 0;
		count = 0;
		for (int i = 0; i < kTrailCapacity; ++i)
			ring[i] = TrailPoint();
	}

	void RecordIfMoved(const float x, const float y, const float headingDeg, const float speed,
		const bool headingSafe)
	{
		if (!headingSafe || speed < kTrailMinRecordSpeed)
			return;
		if (count > 0)
		{
			const int lastIdx = (head + kTrailCapacity - 1) % kTrailCapacity;
			const float dx = x - ring[lastIdx].x;
			const float dy = y - ring[lastIdx].y;
			if (dx * dx + dy * dy < kTrailMinSpacingHU * kTrailMinSpacingHU)
				return;
		}
		ring[head].x = x;
		ring[head].y = y;
		ring[head].headingDeg = headingDeg;
		ring[head].valid = true;
		head = (head + 1) % kTrailCapacity;
		if (count < kTrailCapacity)
			++count;
	}

	// Pick the newest recorded open-road breadcrumb that is meaningfully back out of the pocket
	// (200..900 HU away from the current stuck position).
	bool PickBacktrackPoint(const float curX, const float curY, float& outX, float& outY) const
	{
		for (int age = 0; age < count; ++age)
		{
			const int idx = (head + kTrailCapacity - 1 - age) % kTrailCapacity;
			if (!ring[idx].valid)
				continue;
			const float dx = ring[idx].x - curX;
			const float dy = ring[idx].y - curY;
			const float dist = std::sqrt(dx * dx + dy * dy);
			if (dist >= 180.0f && dist <= 950.0f)
			{
				outX = ring[idx].x;
				outY = ring[idx].y;
				return true;
			}
		}
		return false;
	}
};

struct EscapeLegSpec
{
	float forwardDir = -1.0f;   // +1 forward, -1 reverse
	float turnRateSign = 0.0f;  // +1 nose left (+dYaw), -1 nose right (-dYaw), 0 straight
	float clearHU = 0.0f;       // measured curved arc clearance along this leg
	float endX = 0.0f;
	float endY = 0.0f;
	float endHeadingDeg = 0.0f;
	// Optional 2nd-step continuation clearance from (endX, endY, endHeadingDeg) toward open road.
	float followForwardClearHU = 0.0f;
	float followTurnSign = 0.0f;
	bool hasFollowLeg = false;
};

struct EscapePlanChoice
{
	bool valid = false;
	int bestIndex = -1;
	float bestScore = -1.0e9f;
	EscapeLegSpec chosen;
};

inline float NormalizeDeg(float deg)
{
	while (deg > 180.0f)
		deg -= 360.0f;
	while (deg <= -180.0f)
		deg += 360.0f;
	return deg;
}

inline EscapePlanChoice SelectBestEscapePlan(const float originX, const float originY,
	const float routeYawDeg, const bool hasBacktrack, const float backtrackX, const float backtrackY,
	const EscapeLegSpec* candidates, const int count)
{
	EscapePlanChoice out;
	if (candidates == nullptr || count <= 0)
		return out;
	const float origBackDist = hasBacktrack
		? std::hypot(backtrackX - originX, backtrackY - originY)
		: 0.0f;
	for (int i = 0; i < count; ++i)
	{
		const EscapeLegSpec& c = candidates[i];
		if (c.clearHU < kEscapeMinClearanceHU)
			continue;
		const float moved = std::hypot(c.endX - originX, c.endY - originY);
		if (moved < 60.0f)
			continue;
		// Score: open clearance + 2nd-step follow-through room + backtrack escape gain + alignment toward route.
		float score = (std::min)(c.clearHU, 340.0f) * 1.0f;
		if (c.hasFollowLeg && c.followForwardClearHU >= kEscapeMinClearanceHU)
			score += (std::min)(c.followForwardClearHU, 320.0f) * 0.85f;
		if (hasBacktrack)
		{
			const float endBackDist = std::hypot(backtrackX - c.endX, backtrackY - c.endY);
			const float closerToBacktrack = origBackDist - endBackDist;
			score += (std::max)(-120.0f, (std::min)(260.0f, closerToBacktrack)) * 0.90f;
		}
		const float endErr = std::fabs(NormalizeDeg(routeYawDeg - c.endHeadingDeg));
		score += (180.0f - endErr) * 0.55f;
		// Slight preference for reversing out of a nose-in pocket when scores tie.
		if (c.forwardDir < 0.0f)
			score += 20.0f;

		if (score > out.bestScore)
		{
			out.valid = true;
			out.bestIndex = i;
			out.bestScore = score;
			out.chosen = c;
		}
	}
	return out;
}

enum class EscapeEndReason : std::uint8_t
{
	NONE = 0,
	COMPLETED = 1,
	BLOCKED = 2,
	STALLED = 3,
	TIME_LIMIT = 4,
	CANCELLED = 5
};

inline const char* EscapeEndReasonName(const EscapeEndReason r)
{
	switch (r)
	{
	case EscapeEndReason::COMPLETED:  return "completed";
	case EscapeEndReason::BLOCKED:    return "blocked";
	case EscapeEndReason::STALLED:    return "stalled";
	case EscapeEndReason::TIME_LIMIT: return "time_limit";
	case EscapeEndReason::CANCELLED:  return "cancelled";
	default:                          return "none";
	}
}

struct EscapeState
{
	bool active = false;
	int stepIndex = 0; // 0 = first curved leg, 1 = optional 2nd follow-through leg
	EscapeLegSpec plan;
	float startedAt = 0.0f;
	float stepStartedAt = 0.0f;
	float stepStartX = 0.0f;
	float stepStartY = 0.0f;
	float progressAt = 0.0f;
	float progressX = 0.0f;
	float progressY = 0.0f;
	float cooldownUntil = 0.0f;
	EscapeTrail trail;

	void Cancel()
	{
		active = false;
		stepIndex = 0;
	}

	void ResetAll()
	{
		Cancel();
		cooldownUntil = 0.0f;
		trail.Clear();
	}
};

struct EscapeStepInput
{
	float now = 0.0f;
	float posX = 0.0f;
	float posY = 0.0f;
	float forwardSpeed = 0.0f;
	float maxMove = 368.0f;
	bool allowed = true;
	bool activeDirSafe = true;
	float activeArcClearHU = 300.0f;
};

struct EscapeStepResult
{
	bool keepActive = false;
	bool switchedToFollow = false;
	EscapeEndReason endReason = EscapeEndReason::NONE;
	float forwardMove = 0.0f;
	float sideMove = 0.0f;
};

inline void ComputeEscapeCmd(const float forwardDir, const float turnRateSign,
	const float forwardSpeed, const float maxMove, float& outFwd, float& outSide)
{
	if (forwardDir < 0.0f)
	{
		outFwd = (forwardSpeed < -kEscapeMaxSpeed) ? 0.0f : -maxMove;
		outSide = (forwardSpeed > 30.0f) ? 0.0f : (turnRateSign * maxMove);
	}
	else
	{
		outFwd = (forwardSpeed > kEscapeMaxSpeed) ? 0.0f : (maxMove * 0.85f);
		outSide = (forwardSpeed < -30.0f) ? 0.0f : (-turnRateSign * maxMove);
	}
}

inline void StartEscape(EscapeState& st, const EscapeLegSpec& chosen,
	const float now, const float posX, const float posY)
{
	st.active = true;
	st.stepIndex = 0;
	st.plan = chosen;
	st.startedAt = now;
	st.stepStartedAt = now;
	st.stepStartX = posX;
	st.stepStartY = posY;
	st.progressAt = now;
	st.progressX = posX;
	st.progressY = posY;
}

inline EscapeStepResult StepEscape(EscapeState& st, const EscapeStepInput& in)
{
	EscapeStepResult res;
	if (!st.active)
		return res;
	if (!in.allowed)
	{
		st.Cancel();
		res.endReason = EscapeEndReason::CANCELLED;
		return res;
	}
	if (in.now < st.startedAt || (in.now - st.startedAt) >= kEscapeTotalMaxSeconds)
	{
		st.Cancel();
		st.cooldownUntil = in.now + kEscapeCooldownSec;
		res.endReason = EscapeEndReason::TIME_LIMIT;
		return res;
	}
	const float curFwdDir = (st.stepIndex == 0) ? st.plan.forwardDir : 1.0f;
	const float curTurnSign = (st.stepIndex == 0) ? st.plan.turnRateSign : st.plan.followTurnSign;

	if (!in.activeDirSafe || in.activeArcClearHU < 45.0f)
	{
		if (st.stepIndex == 0 && st.plan.hasFollowLeg &&
			st.plan.followForwardClearHU >= kEscapeMinClearanceHU)
		{
			st.stepIndex = 1;
			st.stepStartedAt = in.now;
			st.stepStartX = in.posX;
			st.stepStartY = in.posY;
			st.progressAt = in.now;
			st.progressX = in.posX;
			st.progressY = in.posY;
			res.switchedToFollow = true;
			res.keepActive = true;
			ComputeEscapeCmd(1.0f, st.plan.followTurnSign, in.forwardSpeed, in.maxMove,
				res.forwardMove, res.sideMove);
			return res;
		}
		st.Cancel();
		st.cooldownUntil = in.now + kEscapeCooldownSec;
		res.endReason = EscapeEndReason::BLOCKED;
		return res;
	}

	const float progDist = std::hypot(in.posX - st.progressX, in.posY - st.progressY);
	if (progDist >= kEscapeStallMinMoveHU)
	{
		st.progressAt = in.now;
		st.progressX = in.posX;
		st.progressY = in.posY;
	}
	else if ((in.now - st.progressAt) >= kEscapeStallWindowSec)
	{
		st.Cancel();
		st.cooldownUntil = in.now + kEscapeCooldownSec;
		res.endReason = EscapeEndReason::STALLED;
		return res;
	}

	const float stepMoved = std::hypot(in.posX - st.stepStartX, in.posY - st.stepStartY);
	const float stepElapsed = in.now - st.stepStartedAt;
	if (stepMoved >= kEscapeTargetGainHU || stepElapsed >= kEscapeLegMaxSeconds)
	{
		if (st.stepIndex == 0 && st.plan.hasFollowLeg &&
			st.plan.followForwardClearHU >= kEscapeMinClearanceHU)
		{
			st.stepIndex = 1;
			st.stepStartedAt = in.now;
			st.stepStartX = in.posX;
			st.stepStartY = in.posY;
			st.progressAt = in.now;
			st.progressX = in.posX;
			st.progressY = in.posY;
			res.switchedToFollow = true;
			res.keepActive = true;
			ComputeEscapeCmd(1.0f, st.plan.followTurnSign, in.forwardSpeed, in.maxMove,
				res.forwardMove, res.sideMove);
			return res;
		}
		st.Cancel();
		st.cooldownUntil = in.now + kEscapeCooldownSec;
		res.endReason = EscapeEndReason::COMPLETED;
		return res;
	}

	res.keepActive = true;
	ComputeEscapeCmd(curFwdDir, curTurnSign, in.forwardSpeed, in.maxMove,
		res.forwardMove, res.sideMove);
	return res;
}

} // namespace EmpiresVehicleEscape

#endif // BOT_EMPIRES_VEHICLE_ESCAPE_H
