// Shared, SDK-free contract for vehicle push-hold arrival, handbrake, no-LoS escalation,
// and multi-tank push-spread slot ownership (Etappe A3 2/2, playtest 20261207 Befund 2).
// Used identically by bot_empires_vehicle_drive.cpp and bot_empires_vehicle_combat.cpp so
// a dead radius corridor between holdBrake and escalation is mathematically impossible.
#ifndef BOT_EMPIRES_VEHICLE_PUSH_CONTRACT_H
#define BOT_EMPIRES_VEHICLE_PUSH_CONTRACT_H

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace EmpiresVehiclePushContract
{
// Single source of truth for goal arrival & hold-brake radii.
// goalKind == 2 (front support) and goalKind == 3 (pushHold) share kStandArriveRadius (250 HU)
// so a tank approaching a verified pushHold slot without a live target drives all the way into
// its firing position instead of braking 500-600 HU short behind cover.
constexpr float kStandArriveRadius = 250.0f;
constexpr float kDefaultGoalArriveRadius = 600.0f;

// No-LoS escalation contract at a push stand.
constexpr float kPushHoldEscalateSeconds = 8.0f;
constexpr int kPushHoldMaxFailsBeforeGiveUp = 2;
constexpr float kPushHoldGiveUpSeconds = 60.0f;
constexpr float kPushHoldBadSpotRadius = 300.0f; // > kStandArriveRadius so escalated spots move genuinely out
constexpr float kPushHoldMaxDt = 1.0f;

// Multi-tank push-spread & wait-spot ownership contract.
constexpr float kPushHoldClaimSpacing = 500.0f;
constexpr float kPushHoldVehicleSpacing = 420.0f;
constexpr float kWaitSpotHoldSeconds = 3.0f;
constexpr float kPushSpreadMinHoldSeconds = 4.0f; // minimum hold hysteresis against 0.5 s ping-pong
constexpr float kPushHoldCrowdedStallRadius = 600.0f;
constexpr float kPushHoldCrowdedSlowSpeed = 50.0f;
constexpr int kMaxWaitSpotClaims = 64;

inline float Dist2DXY(float ax, float ay, float bx, float by)
{
	const float dx = ax - bx;
	const float dy = ay - by;
	return std::sqrt(dx * dx + dy * dy);
}

// Unified arrival / hold-brake radius for strategic vehicle goals.
// goalKind: 0=defend, 1=hunt, 2=front support, 3=push (building), 4=CV.
inline float StrategicGoalArriveRadius(int goalKind, bool pushHoldKnown)
{
	if (goalKind == 2)
		return kStandArriveRadius;
	if (goalKind == 3)
		return pushHoldKnown ? kStandArriveRadius : kDefaultGoalArriveRadius;
	return kDefaultGoalArriveRadius;
}

struct PushHoldStateInput
{
	int goalKind = -1;
	bool goalValid = false;
	bool pushHoldKnown = false;
	bool holdBrakeEnabled = true;
	bool escalateEnabled = true;
	bool hasTarget = false;
	bool hasPushTargetLoS = false;
	bool commanderCV = false;
	bool retreating = false;
	bool padInside = false;
	bool lawlietHold = false;
	bool billNye = false;
	bool applyManeuver = false;
	bool crowdedFallback = false;
	bool forceHoldWithTarget = false; // e.g. rotatable-turret tank holding inside a capture brush while firing
	float speed = 0.0f;
	float distToHoldGoal = 0.0f;
	float holdArriveOverride = -1.0f; // < 0 uses StrategicGoalArriveRadius(goalKind, pushHoldKnown)
};

struct PushHoldStateResult
{
	float arriveRadius = 0.0f;
	bool approachingHold = false;
	bool holdBrake = false;
	bool countNoLoSEscalation = false;
};

// Shared decision function for BOTH vehicle_drive (approachingHold / holdBrake) and
// vehicle_combat (no-LoS escalation). Guarantees that for goalKind == 3 without LoS,
// every distance at which holdBrake engages ALSO advances no-LoS escalation.
inline PushHoldStateResult EvaluatePushHoldState(const PushHoldStateInput& in)
{
	PushHoldStateResult out;
	out.arriveRadius = in.holdArriveOverride >= 0.0f
		? in.holdArriveOverride
		: StrategicGoalArriveRadius(in.goalKind, in.pushHoldKnown);
	out.approachingHold = in.holdBrakeEnabled && out.arriveRadius > 0.0f &&
		(!in.hasTarget || in.forceHoldWithTarget) && !in.commanderCV && !in.retreating && !in.padInside &&
		!in.lawlietHold && !in.billNye && !in.applyManeuver;
	out.holdBrake = out.approachingHold && in.distToHoldGoal < out.arriveRadius;

	const bool pushEligible = in.escalateEnabled && in.goalKind == 3 && in.goalValid &&
		!in.hasTarget && !in.hasPushTargetLoS && !in.commanderCV && !in.retreating &&
		!in.padInside && !in.lawlietHold && !in.billNye;
	const bool arrivedAtPushSlot = in.distToHoldGoal < out.arriveRadius;
	const bool stalledInCrowdedQueue = in.crowdedFallback &&
		in.distToHoldGoal < kPushHoldCrowdedStallRadius &&
		in.speed < kPushHoldCrowdedSlowSpeed;
	out.countNoLoSEscalation = pushEligible && (out.holdBrake || arrivedAtPushSlot || stalledInCrowdedQueue);
	return out;
}

// Deterministic search plan for push-hold slots. After a no-LoS failure (fails >= 1),
// rotates deterministically closer to the building and into a new angular sight sector.
struct PushHoldSearchPlan
{
	float ranges[4] = { 1000.0f, 1350.0f, 800.0f, 1700.0f };
	int rangeCount = 4;
	float minBuildingDist = 700.0f;
	int startAngleIndex = 0;   // index into 7-angle spread table
	int startLateralIndex = 0; // index into 3-lateral legacy table
};

inline PushHoldSearchPlan BuildPushHoldSearchPlan(int userId, int fails)
{
	PushHoldSearchPlan plan;
	const int safeUid = userId > 0 ? userId : 0;
	const int safeFails = fails > 0 ? fails : 0;
	if (safeFails == 0)
	{
		plan.ranges[0] = 1000.0f;
		plan.ranges[1] = 1350.0f;
		plan.ranges[2] = 800.0f;
		plan.ranges[3] = 1700.0f;
		plan.rangeCount = 4;
		plan.minBuildingDist = 700.0f;
		plan.startAngleIndex = safeUid % 7;
		plan.startLateralIndex = safeUid % 3;
	}
	else
	{
		plan.ranges[0] = 750.0f;
		plan.ranges[1] = 900.0f;
		plan.ranges[2] = 1150.0f;
		plan.ranges[3] = 650.0f;
		plan.rangeCount = 4;
		plan.minBuildingDist = 550.0f;
		plan.startAngleIndex = (safeUid + safeFails * 2) % 7;
		plan.startLateralIndex = (safeUid + safeFails) % 3;
	}
	return plan;
}

struct PushSlotClaim
{
	int team = 0;
	int vehicle = 0;
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float until = 0.0f;
	float claimedAt = -1.0f;
	bool holding = false;
	bool crowdedFallback = false;
};

// Strict total order for overlapping team slot claims (antisymmetric & transitive for distinct vehicles):
//   1. Primary slot owner beats crowded fallback
//   2. Arrived/holding vehicle beats approaching vehicle
//   3. Earlier claim beats later claim
//   4. Lower vehicle entity index breaks ties deterministically
inline bool ClaimHasPriorityOver(const PushSlotClaim& a, const PushSlotClaim& b)
{
	if (a.crowdedFallback != b.crowdedFallback)
		return !a.crowdedFallback;
	if (a.holding != b.holding)
		return a.holding;
	if (a.claimedAt != b.claimedAt)
		return a.claimedAt < b.claimedAt;
	return a.vehicle < b.vehicle;
}

inline bool ShouldYieldForPushSpread(bool outranked, float now, float spreadCooldownUntil)
{
	return outranked && now >= spreadCooldownUntil;
}

inline bool ShouldRetryCrowdedFallback(bool crowdedFallback, float now, float spreadCooldownUntil)
{
	return crowdedFallback && now >= spreadCooldownUntil;
}

// Team-wide wait-spot / push-hold claim registry with deterministic priority arbitration.
// Primary holders claim their slot; crowded-fallback followers do NOT register blocking claims so
// they can never evict the primary holder and cause mutual 0.5 s ping-pong.
struct PushSlotRegistry
{
	PushSlotClaim claims[kMaxWaitSpotClaims]{};

	void Clear()
	{
		for (int i = 0; i < kMaxWaitSpotClaims; ++i)
			claims[i] = PushSlotClaim();
	}

	void Release(int vehicle)
	{
		if (vehicle <= 0)
			return;
		for (int i = 0; i < kMaxWaitSpotClaims; ++i)
		{
			if (claims[i].vehicle == vehicle)
				claims[i] = PushSlotClaim();
		}
	}

	void Claim(int team, int vehicle, float x, float y, float z, float now,
		bool holding = false, bool crowdedFallback = false, float* outClaimedAt = nullptr)
	{
		if (vehicle <= 0)
			return;
		if (crowdedFallback)
		{
			Release(vehicle);
			return;
		}
		PushSlotClaim* slot = nullptr;
		for (int i = 0; i < kMaxWaitSpotClaims; ++i)
		{
			if (claims[i].vehicle == vehicle)
			{
				slot = &claims[i];
				break;
			}
		}
		if (slot == nullptr)
		{
			for (int i = 0; i < kMaxWaitSpotClaims; ++i)
			{
				if (claims[i].vehicle <= 0 || claims[i].until <= now || claims[i].until > now + 60.0f)
				{
					slot = &claims[i];
					break;
				}
			}
		}
		if (slot == nullptr)
			return;
		const bool sameActiveSpot = slot->vehicle == vehicle && slot->team == team &&
			slot->until > now && slot->until <= now + 60.0f &&
			Dist2DXY(slot->x, slot->y, x, y) <= 50.0f;
		if (!sameActiveSpot || slot->claimedAt < 0.0f || slot->claimedAt > now)
			slot->claimedAt = now;
		slot->team = team;
		slot->vehicle = vehicle;
		slot->x = x;
		slot->y = y;
		slot->z = z;
		slot->until = now + kWaitSpotHoldSeconds;
		slot->holding = holding;
		slot->crowdedFallback = false;
		if (outClaimedAt != nullptr)
			*outClaimedAt = slot->claimedAt;
	}

	bool IsTakenForNewCandidate(int team, int vehicle, float x, float y, float now,
		float spacing = kPushHoldClaimSpacing) const
	{
		for (int i = 0; i < kMaxWaitSpotClaims; ++i)
		{
			const PushSlotClaim& c = claims[i];
			if (c.vehicle > 0 && c.team == team && c.vehicle != vehicle &&
				c.until > now && c.until <= now + 60.0f &&
				Dist2DXY(c.x, c.y, x, y) < spacing)
				return true;
		}
		return false;
	}

	bool HasHigherPriorityConflict(int team, int vehicle, float x, float y,
		bool holding, bool crowdedFallback, float claimedAt, float now,
		float spacing = kPushHoldClaimSpacing) const
	{
		PushSlotClaim self;
		self.team = team;
		self.vehicle = vehicle;
		self.x = x;
		self.y = y;
		self.claimedAt = claimedAt >= 0.0f ? claimedAt : now;
		self.holding = holding;
		self.crowdedFallback = crowdedFallback;

		for (int i = 0; i < kMaxWaitSpotClaims; ++i)
		{
			const PushSlotClaim& c = claims[i];
			if (c.vehicle > 0 && c.team == team && c.vehicle != vehicle &&
				c.until > now && c.until <= now + 60.0f &&
				Dist2DXY(c.x, c.y, x, y) < spacing &&
				ClaimHasPriorityOver(c, self))
				return true;
		}
		return false;
	}
};

// Thematic per-vehicle push-hold runtime state embedded inside EmpiresVehicleBrain (no loose flags on CBotEmpires).
struct PushHoldEscalationState
{
	float noLoSSeconds = 0.0f;
	float lastTickAt = -1.0f;
	float spreadCooldownUntil = 0.0f;
	float claimedAt = -1.0f;
	bool crowdedFallback = false;

	void ResetForNewBuilding()
	{
		noLoSSeconds = 0.0f;
		lastTickAt = -1.0f;
		spreadCooldownUntil = 0.0f;
		claimedAt = -1.0f;
		crowdedFallback = false;
	}

	void ResetOnClearShot()
	{
		noLoSSeconds = 0.0f;
		lastTickAt = -1.0f;
	}

	void ResetOnGoalLeft()
	{
		noLoSSeconds = 0.0f;
		lastTickAt = -1.0f;
		crowdedFallback = false;
	}

	// Updates spread/crowded metadata for the SAME building while deliberately preserving
	// noLoSSeconds so crowding/re-spreading never resets no-LoS escalation progress to 0.
	void RecordSpreadOrFallback(float now, bool isCrowded, bool spotChanged, bool applyCooldown)
	{
		crowdedFallback = isCrowded;
		if (spotChanged || claimedAt < 0.0f || claimedAt > now)
			claimedAt = now;
		if (applyCooldown || isCrowded)
			spreadCooldownUntil = now + kPushSpreadMinHoldSeconds;
	}

	// Advances no-LoS escalation progress when countEscalation is true; pauses otherwise
	// (without clearing accumulated progress on brief jostling or crowded re-spreads).
	// Returns 0 = none, 1 = stage 1 (pick closer / new sight sector), 2 = stage 2 (give-up-building).
	int AdvanceNoLoS(float now, bool countEscalation, int& ioFails)
	{
		if (!countEscalation)
		{
			lastTickAt = now;
			return 0;
		}
		if (lastTickAt >= 0.0f && now > lastTickAt)
		{
			const float dt = (std::min)(now - lastTickAt, kPushHoldMaxDt);
			noLoSSeconds += dt;
		}
		lastTickAt = now;
		if (noLoSSeconds >= kPushHoldEscalateSeconds)
		{
			noLoSSeconds = 0.0f;
			crowdedFallback = false;
			spreadCooldownUntil = 0.0f;
			++ioFails;
			return ioFails >= kPushHoldMaxFailsBeforeGiveUp ? 2 : 1;
		}
		return 0;
	}
};

} // namespace EmpiresVehiclePushContract

#endif // BOT_EMPIRES_VEHICLE_PUSH_CONTRACT_H
