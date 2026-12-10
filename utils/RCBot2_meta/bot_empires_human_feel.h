// SDK-free helpers for human-like gameplay feel (TODO 8.3, 8.5, 8.6):
//  - 8.3: waiting briefly while a human heals a bot on foot, repairs a bot vehicle,
//         or approaches an own multi-seat vehicle to board.
//  - 8.5: deterministic bot personalities derived from the fixed bot name (light weights
//         on existing decisions so the same name plays consistently across rounds).
//  - 8.6: throttled tactical callouts (heavy armor, hot zone, medic request).
// Unit test: scripts/run_human_feel_tests.sh (bot_empires_human_feel_test.cpp).
#ifndef BOT_EMPIRES_HUMAN_FEEL_H
#define BOT_EMPIRES_HUMAN_FEEL_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace EmpiresHumanFeel
{
// =============================================================================
// 8.3 Buddy reflexes toward humans
// =============================================================================

constexpr float kHumanHealWaitDist = 240.0f;
constexpr float kHumanHealLookDist = 200.0f;
constexpr float kHumanHealReleaseDist = 280.0f;
constexpr float kHumanHealLookDot = 0.70f;
constexpr float kHumanHealMaxSeconds = 6.0f;
constexpr float kHumanHealIdleSeconds = 2.5f;
constexpr float kHumanHealCooldown = 12.0f;

struct HumanHealWaitInput
{
	bool enabled = true;
	bool valid = false;          // alive, on foot, not busy, no visible enemy
	int health = 100;
	int maxHealth = 100;
	bool humanPresent = false;   // living human teammate (engineer) in release range
	int humanUserId = -1;
	float humanDist = 1.0e9f;
	bool humanHoldingKit = false;
	float humanLookDot = -1.0f;  // dot(humanForward, dir(human->bot))
};

enum class BuddyWaitEvent
{
	NONE = 0,
	STARTED,
	ENDED_DONE,
	ENDED_LEFT,
	ENDED_TIMEOUT,
	ENDED_INTERRUPTED
};

struct HumanHealWaitState
{
	bool active = false;
	int humanUserId = -1;
	float startedAt = 0.0f;
	float lastActivityAt = 0.0f;
	float cooldownUntil = 0.0f;
	int lastHealth = 0;

	void reset()
	{
		active = false;
		humanUserId = -1;
		startedAt = 0.0f;
		lastActivityAt = 0.0f;
		lastHealth = 0;
	}

	BuddyWaitEvent update(float now, const HumanHealWaitInput& in)
	{
		const int prevHp = lastHealth;
		lastHealth = in.health > 0 ? in.health : 0;
		const bool hpRose = prevHp > 0 && in.health > prevHp;
		const bool fullEnough = in.maxHealth > 0 && in.health * 100 >= in.maxHealth * 95;
		const bool kitAimed = in.humanPresent && in.humanHoldingKit &&
			in.humanDist <= kHumanHealLookDist && in.humanLookDot >= kHumanHealLookDot;
		const bool activeHeal = in.humanPresent && in.humanDist <= kHumanHealWaitDist && hpRose;

		if (active)
		{
			if (!in.enabled || !in.valid)
			{
				reset();
				return BuddyWaitEvent::ENDED_INTERRUPTED;
			}
			if (fullEnough)
			{
				reset();
				cooldownUntil = now + 4.0f;
				return BuddyWaitEvent::ENDED_DONE;
			}
			if (!in.humanPresent || in.humanDist > kHumanHealReleaseDist)
			{
				reset();
				cooldownUntil = now + 5.0f;
				return BuddyWaitEvent::ENDED_LEFT;
			}
			if (hpRose || kitAimed)
			{
				lastActivityAt = now;
				humanUserId = in.humanUserId;
			}
			if (now - startedAt >= kHumanHealMaxSeconds || now - lastActivityAt >= kHumanHealIdleSeconds)
			{
				reset();
				cooldownUntil = now + kHumanHealCooldown;
				return BuddyWaitEvent::ENDED_TIMEOUT;
			}
			return BuddyWaitEvent::NONE;
		}

		if (!in.enabled || !in.valid || fullEnough || now < cooldownUntil)
			return BuddyWaitEvent::NONE;
		const bool hurtEnough = in.maxHealth > 0 && in.health * 100 < in.maxHealth * 90;
		if (activeHeal || (hurtEnough && kitAimed))
		{
			active = true;
			humanUserId = in.humanUserId;
			startedAt = now;
			lastActivityAt = now;
			return BuddyWaitEvent::STARTED;
		}
		return BuddyWaitEvent::NONE;
	}
};

constexpr float kHumanRepairHoldDist = 260.0f;
constexpr float kHumanRepairReleaseDist = 340.0f;
constexpr float kHumanRepairLookDot = 0.65f;
constexpr float kHumanRepairMaxSeconds = 8.0f;
constexpr float kHumanRepairIdleSeconds = 2.5f;
constexpr float kHumanRepairCooldown = 15.0f;

struct HumanVehicleRepairInput
{
	bool enabled = true;
	bool valid = false;          // seated driver, no active combat target, not retreating/commander/lawliet
	float hullFrac = 1.0f;
	float worstArmorFrac = 1.0f;
	float totalHealth = 0.0f;    // hull + sum(armor sides)
	bool humanPresent = false;
	int humanUserId = -1;
	float humanDist = 1.0e9f;
	bool humanHoldingKit = false;
	float humanLookDot = -1.0f;
};

struct HumanVehicleRepairHoldState
{
	bool active = false;
	int humanUserId = -1;
	float startedAt = 0.0f;
	float lastActivityAt = 0.0f;
	float cooldownUntil = 0.0f;
	float lastTotalHealth = -1.0f;

	void reset()
	{
		active = false;
		humanUserId = -1;
		startedAt = 0.0f;
		lastActivityAt = 0.0f;
		lastTotalHealth = -1.0f;
	}

	BuddyWaitEvent update(float now, const HumanVehicleRepairInput& in)
	{
		const float prevTotal = lastTotalHealth;
		lastTotalHealth = in.totalHealth;
		const bool repaired = prevTotal >= 0.0f && in.totalHealth > prevTotal + 0.5f;
		const bool fullEnough = in.hullFrac >= 0.96f && in.worstArmorFrac >= 0.95f;
		const bool damaged = in.hullFrac < 0.95f || in.worstArmorFrac < 0.90f;
		const bool kitAimed = in.humanPresent && in.humanHoldingKit &&
			in.humanDist <= kHumanRepairHoldDist && in.humanLookDot >= kHumanRepairLookDot;

		if (active)
		{
			if (!in.enabled || !in.valid)
			{
				reset();
				return BuddyWaitEvent::ENDED_INTERRUPTED;
			}
			if (fullEnough)
			{
				reset();
				cooldownUntil = now + 5.0f;
				return BuddyWaitEvent::ENDED_DONE;
			}
			if (!in.humanPresent || in.humanDist > kHumanRepairReleaseDist)
			{
				reset();
				cooldownUntil = now + 6.0f;
				return BuddyWaitEvent::ENDED_LEFT;
			}
			if (repaired || kitAimed)
			{
				lastActivityAt = now;
				humanUserId = in.humanUserId;
			}
			if (now - startedAt >= kHumanRepairMaxSeconds || now - lastActivityAt >= kHumanRepairIdleSeconds)
			{
				reset();
				cooldownUntil = now + kHumanRepairCooldown;
				return BuddyWaitEvent::ENDED_TIMEOUT;
			}
			return BuddyWaitEvent::NONE;
		}

		if (!in.enabled || !in.valid || !damaged || now < cooldownUntil)
			return BuddyWaitEvent::NONE;
		if ((in.humanPresent && in.humanDist <= kHumanRepairHoldDist && repaired) || kitAimed)
		{
			active = true;
			humanUserId = in.humanUserId;
			startedAt = now;
			lastActivityAt = now;
			return BuddyWaitEvent::STARTED;
		}
		return BuddyWaitEvent::NONE;
	}
};

constexpr float kHumanPickupMinDist = 80.0f;
constexpr float kHumanPickupMaxDist = 420.0f;
constexpr float kHumanPickupReleaseDist = 520.0f;
constexpr float kHumanPickupApproachSpeed = 40.0f;
constexpr float kHumanPickupLookDot = 0.60f;
constexpr float kHumanPickupMaxSeconds = 5.0f;
constexpr float kHumanPickupCooldown = 20.0f;

struct HumanPickupInput
{
	bool enabled = true;
	bool valid = false;          // multi-seat own vehicle with free passenger seat, not CV/retreat/combat/lawliet
	bool humanPresent = false;   // living human teammate on foot nearby
	int humanUserId = -1;
	bool humanBoarded = false;   // tracked human entered a vehicle
	float humanDist = 1.0e9f;
	float humanApproachSpeed = 0.0f; // velocity projected toward vehicle (>0 closing in)
	float humanLookDot = -1.0f;      // dot(humanForward, dir(human->vehicle))
};

struct HumanPickupWaitState
{
	bool active = false;
	int humanUserId = -1;
	float startedAt = 0.0f;
	int cooldownUserId = -1;
	float cooldownUntil = 0.0f;

	void reset()
	{
		active = false;
		humanUserId = -1;
		startedAt = 0.0f;
	}

	BuddyWaitEvent update(float now, const HumanPickupInput& in)
	{
		if (active)
		{
			if (!in.enabled || !in.valid)
			{
				reset();
				return BuddyWaitEvent::ENDED_INTERRUPTED;
			}
			if (in.humanBoarded)
			{
				const int uid = humanUserId;
				reset();
				cooldownUserId = uid;
				cooldownUntil = now + 8.0f;
				return BuddyWaitEvent::ENDED_DONE;
			}
			if (!in.humanPresent || in.humanDist > kHumanPickupReleaseDist)
			{
				const int uid = humanUserId;
				reset();
				cooldownUserId = uid;
				cooldownUntil = now + kHumanPickupCooldown;
				return BuddyWaitEvent::ENDED_LEFT;
			}
			if (now - startedAt >= kHumanPickupMaxSeconds)
			{
				const int uid = humanUserId;
				reset();
				cooldownUserId = uid;
				cooldownUntil = now + kHumanPickupCooldown;
				return BuddyWaitEvent::ENDED_TIMEOUT;
			}
			return BuddyWaitEvent::NONE;
		}

		if (!in.enabled || !in.valid || !in.humanPresent || in.humanUserId <= 0)
			return BuddyWaitEvent::NONE;
		if (in.humanUserId == cooldownUserId && now < cooldownUntil)
			return BuddyWaitEvent::NONE;
		const bool inBand = in.humanDist >= kHumanPickupMinDist && in.humanDist <= kHumanPickupMaxDist;
		const bool wantsRide = in.humanApproachSpeed >= kHumanPickupApproachSpeed ||
			(in.humanDist <= 280.0f && in.humanLookDot >= kHumanPickupLookDot);
		if (inBand && wantsRide)
		{
			active = true;
			humanUserId = in.humanUserId;
			startedAt = now;
			return BuddyWaitEvent::STARTED;
		}
		return BuddyWaitEvent::NONE;
	}
};

// =============================================================================
// 8.5 Deterministic bot personalities (light weights on existing decisions)
// =============================================================================

enum class Personality : int
{
	FRONTLINER = 0, // presses into fights, slightly tighter skirmish range
	FLANKER = 1,    // prefers side flanks, sabotage and aggressive side-steps
	HUNTER = 2,     // favors vehicle purchases and anti-armor duels
	BUILDER = 3     // cautious under fire, prioritizes base/repair/defense
};

inline const char* PersonalityName(Personality p)
{
	switch (p)
	{
	case Personality::FLANKER: return "flanker";
	case Personality::HUNTER: return "hunter";
	case Personality::BUILDER: return "builder";
	default: return "frontliner";
	}
}

// Strip optional leading tag like "[AI] " so the same surname/initial hashes identically
// regardless of rcbot_empires_bot_name_tag.
inline std::uint32_t HashBotName(const char* name)
{
	if (name == nullptr)
		return 0u;
	const char* p = name;
	while (*p == ' ' || *p == '\t')
		++p;
	if (*p == '[')
	{
		const char* close = std::strchr(p, ']');
		if (close != nullptr)
		{
			p = close + 1;
			while (*p == ' ' || *p == '\t')
				++p;
		}
	}
	std::uint32_t h = 2166136261u;
	for (; *p != '\0'; ++p)
	{
		const unsigned char c = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(*p)));
		h ^= c;
		h *= 16777619u;
	}
	return h;
}

inline Personality PersonalityFromName(const char* name)
{
	return static_cast<Personality>(HashBotName(name) % 4u);
}

struct PersonalityWeights
{
	float skirmishBandScale = 1.0f;     // scales near/far engagement band
	float hurtCoverScale = 1.0f;        // scales hurt-cover trigger (<1 = takes cover earlier)
	float sideSwapChance = 0.30f;       // strafe side swap probability
	float vehicleBuyDelayScale = 1.0f;  // <1 = checks vehicle purchase slightly earlier
	float repairGoalBias = 1.0f;        // <1 = prefers repair/defend goals (lower distance score)
	float sabotageGoalBias = 1.0f;      // <1 = prefers enemy buildings/resources
};

inline PersonalityWeights WeightsFor(Personality p, bool enabled)
{
	PersonalityWeights w;
	if (!enabled)
		return w;
	switch (p)
	{
	case Personality::FRONTLINER:
		w.skirmishBandScale = 0.90f;
		w.hurtCoverScale = 1.12f;
		w.sideSwapChance = 0.28f;
		w.vehicleBuyDelayScale = 1.05f;
		w.repairGoalBias = 1.05f;
		w.sabotageGoalBias = 0.95f;
		break;
	case Personality::FLANKER:
		w.skirmishBandScale = 0.95f;
		w.hurtCoverScale = 1.00f;
		w.sideSwapChance = 0.42f;
		w.vehicleBuyDelayScale = 1.15f;
		w.repairGoalBias = 1.10f;
		w.sabotageGoalBias = 0.78f;
		break;
	case Personality::HUNTER:
		w.skirmishBandScale = 1.05f;
		w.hurtCoverScale = 1.05f;
		w.sideSwapChance = 0.30f;
		w.vehicleBuyDelayScale = 0.75f;
		w.repairGoalBias = 1.00f;
		w.sabotageGoalBias = 0.92f;
		break;
	case Personality::BUILDER:
		w.skirmishBandScale = 1.12f;
		w.hurtCoverScale = 0.85f;
		w.sideSwapChance = 0.25f;
		w.vehicleBuyDelayScale = 1.20f;
		w.repairGoalBias = 0.78f;
		w.sabotageGoalBias = 1.10f;
		break;
	}
	return w;
}

// =============================================================================
// Wave 4b: Weighted per-bot combat-tank purchase affinity & anti-spam cooldown
// =============================================================================

constexpr float kVehicleBuyRollCooldownMin = 45.0f;
constexpr float kVehicleBuyRollCooldownMax = 60.0f;

inline float VehicleBuyBaseAffinity(Personality p, bool personalitiesEnabled = true)
{
	if (!personalitiesEnabled)
		return 0.50f;
	switch (p)
	{
	case Personality::HUNTER:     return 0.80f;
	case Personality::FRONTLINER: return 0.50f;
	case Personality::FLANKER:    return 0.25f;
	case Personality::BUILDER:    return 0.20f;
	default:                      return 0.50f;
	}
}

// Scales personality tank affinity dynamically by buyWeight (rcbot_empires_vehicle_buy_weight)
// and team resources: lower when funds are tight (<= 700 res), baseline around 1400 res, and
// ramping strongly toward 1.0 above 2200 res (reaching 1.0 by 3000 res) to prevent hoarding.
inline float ComputeVehicleBuyChance(Personality p, float buyWeight, float teamPool,
	bool personalitiesEnabled = true)
{
	if (buyWeight <= 0.0f)
		return 0.0f;
	float base = VehicleBuyBaseAffinity(p, personalitiesEnabled) * buyWeight;
	if (base < 0.0f)
		base = 0.0f;
	if (base > 1.0f)
		base = 1.0f;

	if (teamPool < 0.0f)
		return base;
	if (teamPool <= 700.0f)
		return base * 0.65f;
	if (teamPool < 1400.0f)
	{
		const float t = (teamPool - 700.0f) / 700.0f;
		return base * (0.65f + 0.35f * t);
	}
	const float at2200 = base + (0.90f - base) * 0.45f;
	if (teamPool <= 2200.0f)
	{
		const float t = (teamPool - 1400.0f) / 800.0f;
		return base + (at2200 - base) * t;
	}
	const float t = teamPool >= 3000.0f ? 1.0f : (teamPool - 2200.0f) / 800.0f;
	const float out = at2200 + (1.0f - at2200) * t;
	return out > 1.0f ? 1.0f : out;
}

struct VehicleBuyRollResult
{
	bool allowed = true;
	bool bypassed = false;       // true for 1st Spawn-APC, explicit test forcing, or 0 team vehicles bought
	bool onCooldown = false;     // true when suppressed by an active skip_infantry cooldown
	bool rolledSkip = false;     // true on a fresh negative roll (caller logs and stores nextCooldownUntil)
	float chance = 1.0f;
	float nextCooldownUntil = 0.0f;
};

// Pure per-bot buy-roll evaluator preventing 10-Hz re-rolling via a 45..60 s cooldown on negative rolls.
// roll01 in [0, 1): uniform sample; cooldownUnit01 in [0, 1]: interpolates 45..60 s cooldown.
inline VehicleBuyRollResult EvaluateVehicleBuyRoll(float now, float currentCooldownUntil,
	Personality personality, float buyWeight, float teamPool,
	bool needFirstApc, bool explicitTestForcing, int teamVehiclesBought,
	float roll01, float cooldownUnit01, bool personalitiesEnabled = true)
{
	VehicleBuyRollResult out;
	out.nextCooldownUntil = currentCooldownUntil;
	if (needFirstApc || explicitTestForcing || teamVehiclesBought <= 0)
	{
		out.allowed = true;
		out.bypassed = true;
		out.chance = 1.0f;
		return out;
	}
	out.chance = ComputeVehicleBuyChance(personality, buyWeight, teamPool, personalitiesEnabled);
	if (now < currentCooldownUntil)
	{
		out.allowed = false;
		out.onCooldown = true;
		return out;
	}
	if (roll01 < out.chance)
	{
		out.allowed = true;
		return out;
	}
	out.allowed = false;
	out.rolledSkip = true;
	const float u = cooldownUnit01 < 0.0f ? 0.0f : (cooldownUnit01 > 1.0f ? 1.0f : cooldownUnit01);
	out.nextCooldownUntil = now + kVehicleBuyRollCooldownMin +
		u * (kVehicleBuyRollCooldownMax - kVehicleBuyRollCooldownMin);
	return out;
}

// =============================================================================
// 8.6 Throttled tactical team callouts (no chat spam)
// =============================================================================

enum class CalloutKind : int
{
	HEAVY_ARMOR = 0,
	HOT_ZONE = 1,
	NEED_MEDIC = 2,
	NEED_AMMO = 3,
	COUNT = 4
};

struct TacticalCalloutGate
{
	float teamNextAt = 0.0f;
	float kindNextAt[static_cast<int>(CalloutKind::COUNT)] = { 0.0f, 0.0f, 0.0f, 0.0f };

	void reset()
	{
		teamNextAt = 0.0f;
		for (float& t : kindNextAt)
			t = 0.0f;
	}

	bool tryConsume(float now, CalloutKind kind, float teamGapSeconds = 45.0f, float kindGapSeconds = 90.0f)
	{
		const int idx = static_cast<int>(kind);
		if (idx < 0 || idx >= static_cast<int>(CalloutKind::COUNT))
			return false;
		if (now < teamNextAt || now < kindNextAt[idx])
			return false;
		teamNextAt = now + teamGapSeconds;
		kindNextAt[idx] = now + kindGapSeconds;
		return true;
	}
};

// =============================================================================
// INFANTRY_PLAN Step 1: Group push gather point (wait briefly for trailing buddy)
// =============================================================================

constexpr float kGroupPushGoalMinDist = 900.0f;
constexpr float kGroupPushGoalMaxDist = 2200.0f;
constexpr float kGroupPushBuddyMinGap = 320.0f;
constexpr float kGroupPushBuddyMaxGap = 1200.0f;
constexpr float kGroupPushBuddyJoinDist = 260.0f;
constexpr float kGroupPushMaxWaitSeconds = 4.5f;
constexpr float kGroupPushCooldownSeconds = 25.0f;

struct GroupPushInput
{
	bool enabled = true;
	bool valid = false;          // alive ROLE_PUSH on foot, no enemy in sight, no urgent job
	float goalDist = 0.0f;       // 2D distance from bot to push goal
	bool trailingBuddy = false;  // living teammate on same push goal farther from goal than us
	int buddyUserId = -1;
	float buddyDist = 1.0e9f;    // 2D distance between bot and buddy
	// rcbot_empires_squad_cohesion (user 29.11.: squads drifted apart over the whole map, Canyon 15v15):
	// wait on the whole way, for buddies up to 3000 behind, up to 12 s, then 12 s cooldown.
	bool cohesion = false;
};
constexpr float kSquadCohesionMaxGap = 3000.0f;
constexpr float kSquadCohesionJoinDist = 500.0f;
constexpr float kSquadCohesionMaxWait = 12.0f;
constexpr float kSquadCohesionCooldown = 12.0f;

struct GroupPushWaitState
{
	bool active = false;
	int buddyUserId = -1;
	float startedAt = 0.0f;
	float cooldownUntil = 0.0f;

	void reset()
	{
		active = false;
		buddyUserId = -1;
		startedAt = 0.0f;
	}

	BuddyWaitEvent update(float now, const GroupPushInput& in)
	{
		if (active)
		{
			if (!in.enabled || !in.valid)
			{
				reset();
				cooldownUntil = now + 8.0f;
				return BuddyWaitEvent::ENDED_INTERRUPTED;
			}
			const float cooldown = in.cohesion ? kSquadCohesionCooldown : kGroupPushCooldownSeconds;
			if (!in.trailingBuddy || in.buddyDist <= (in.cohesion ? kSquadCohesionJoinDist : kGroupPushBuddyJoinDist))
			{
				reset();
				cooldownUntil = now + cooldown;
				return BuddyWaitEvent::ENDED_DONE;
			}
			if (now - startedAt >= (in.cohesion ? kSquadCohesionMaxWait : kGroupPushMaxWaitSeconds))
			{
				reset();
				cooldownUntil = now + cooldown;
				return BuddyWaitEvent::ENDED_TIMEOUT;
			}
			return BuddyWaitEvent::NONE;
		}

		if (!in.enabled || !in.valid || now < cooldownUntil)
			return BuddyWaitEvent::NONE;
		if (in.goalDist < kGroupPushGoalMinDist || (!in.cohesion && in.goalDist > kGroupPushGoalMaxDist))
			return BuddyWaitEvent::NONE;
		const float minGap = in.cohesion ? kSquadCohesionJoinDist + 200.0f : kGroupPushBuddyMinGap;
		const float maxGap = in.cohesion ? kSquadCohesionMaxGap : kGroupPushBuddyMaxGap;
		if (in.trailingBuddy && in.buddyDist >= minGap && in.buddyDist <= maxGap)
		{
			active = true;
			buddyUserId = in.buddyUserId;
			startedAt = now;
			return BuddyWaitEvent::STARTED;
		}
		return BuddyWaitEvent::NONE;
	}
};

// =============================================================================
// 5.31 / 5.25: Road mine placement eligibility for grenadiers on foot
// =============================================================================

constexpr int kMaxLiveMines = 8;
constexpr float kRoadMineMinSpacing = 280.0f;
constexpr float kRoadMineOwnBuildingClear = 320.0f;

inline bool RoadMinePlacementAllowed(bool enabled, int liveOwnMines, float nearestOwnMineDist,
	float nearestOwnBuildingDist, bool onHotFrontLane)
{
	if (!enabled || !onHotFrontLane)
		return false;
	if (liveOwnMines >= kMaxLiveMines)
		return false;
	if (nearestOwnMineDist < kRoadMineMinSpacing)
		return false;
	if (nearestOwnBuildingDist < kRoadMineOwnBuildingClear)
		return false;
	return true;
}

// =============================================================================
// Wave 6: Smart vehicle handover to human passengers
// =============================================================================

constexpr float kHumanVehicleAutoHandoverSeconds = 5.0f;
constexpr float kHumanVehicleHandoverIgnoreSeconds = 30.0f;

// 2-seat combat tanks where seat 2 has no weapon (NF Light 2, NF Med 3, NF Heavy 5,
// BE Med 11, BE Heavy 13). Excludes Jeeps (0/8), APCs (1/9), and 4-seat BE AFV (10)
// where humans routinely ride as passengers/spawners.
inline bool IsUnarmedSecondSeatTankChassis(int chassis)
{
	return chassis == 2 || chassis == 3 || chassis == 5 || chassis == 11 || chassis == 13;
}

inline bool ShouldHandoverVehicleToHuman(bool enabled, bool isCommanderCV, int chassis,
	float humanInSeatSeconds, bool explicitChatRequest)
{
	if (!enabled || isCommanderCV)
		return false;
	if (explicitChatRequest)
		return true;
	return IsUnarmedSecondSeatTankChassis(chassis) &&
		humanInSeatSeconds >= kHumanVehicleAutoHandoverSeconds;
}

// =============================================================================
// Etappe C2: Empires chat sector-prefix stripping, tick debouncing &
//            epoch-guarded Commander kick-vote tracker
// =============================================================================

// Strips leading quotes/whitespace and optional Empires map-sector coordinate
// prefixes such as "(A4) ", "(C3): ", "(B12) ", "(D-4) ", or "[A4] " while
// leaving non-sector parenthetical text like "(hello)" untouched.
inline const char* StripLeadingSectorPrefix(const char* rawText)
{
	if (rawText == nullptr)
		return "";
	const char* p = rawText;
	while (*p == ' ' || *p == '\t' || *p == '"' || *p == '\'')
		++p;
	for (int pass = 0; pass < 2; ++pass)
	{
		const char open = *p;
		const char close = open == '(' ? ')' : (open == '[' ? ']' : '\0');
		if (close == '\0')
			break;
		const char* q = p + 1;
		while (*q == ' ' || *q == '\t')
			++q;
		int letters = 0;
		while (letters < 2 && ((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z')))
		{
			++q;
			++letters;
		}
		if (letters == 0)
			break;
		if (*q == '-' || *q == ' ')
			++q;
		int digits = 0;
		while (digits < 2 && (*q >= '0' && *q <= '9'))
		{
			++q;
			++digits;
		}
		if (digits == 0)
			break;
		while (*q == ' ' || *q == '\t')
			++q;
		if (*q != close)
			break;
		++q; // consume ')' or ']'
		while (*q == ' ' || *q == '\t')
			++q;
		if ((*q == ':' || *q == '-') &&
			(q[1] == ' ' || q[1] == '\t' || q[1] == '\0' || q[1] == '"' || q[1] == '\''))
		{
			++q;
			while (*q == ' ' || *q == '\t')
				++q;
		}
		p = q;
	}
	return p;
}

inline std::string NormalizeChatCommand(const char* rawText)
{
	std::string s;
	if (rawText == nullptr)
		return s;
	const char* p = StripLeadingSectorPrefix(rawText);
	while (*p != '\0')
	{
		s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
		++p;
	}
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' ||
		s.back() == '\n' || s.back() == '"' || s.back() == '\''))
	{
		s.pop_back();
	}
	return s;
}

inline std::uint32_t HashNormalizedChat(const char* normalizedText)
{
	std::uint32_t h = 2166136261u;
	if (normalizedText == nullptr)
		return h;
	for (const char* p = normalizedText; *p != '\0'; ++p)
	{
		h ^= static_cast<unsigned char>(*p);
		h *= 16777619u;
	}
	return h;
}

constexpr float kChatDispatchDebounceSeconds = 0.15f;

// Deduplicates identical normalized chat dispatches from the same sender
// within the same server tick or minimal forwarding window (e.g. SquadControl
// forwarding say_team -> say_squad). Fixed-capacity ring buffer, zero heap
// allocations, resilient to map-change clock/tick rollbacks.
struct ChatDispatchDebouncer
{
	static constexpr int kCapacity = 16;
	struct Entry
	{
		int senderUserId = -1;
		std::uint32_t textHash = 0u;
		int tick = -1;
		float time = -1000.0f;
		bool used = false;
	};
	Entry entries[kCapacity];
	int nextSlot = 0;

	void reset()
	{
		for (int i = 0; i < kCapacity; ++i)
			entries[i] = Entry{};
		nextSlot = 0;
	}

	bool shouldAccept(int senderUserId, const char* normalizedText, int tick, float now,
		float windowSeconds = kChatDispatchDebounceSeconds)
	{
		if (senderUserId <= 0 || normalizedText == nullptr || normalizedText[0] == '\0')
			return false;
		const std::uint32_t hash = HashNormalizedChat(normalizedText);
		for (int i = 0; i < kCapacity; ++i)
		{
			Entry& e = entries[i];
			if (!e.used || e.senderUserId != senderUserId || e.textHash != hash)
				continue;
			const bool sameTick = (tick >= 0 && e.tick == tick);
			const bool withinWindow = (now >= e.time && (now - e.time) <= windowSeconds);
			if (sameTick || withinWindow)
				return false;
			e.tick = tick;
			e.time = now;
			return true;
		}
		entries[nextSlot] = { senderUserId, hash, tick, now, true };
		nextSlot = (nextSlot + 1) % kCapacity;
		return true;
	}
};

constexpr float kCommKickVoteWindowSeconds = 30.0f;
constexpr float kCommKickBotFollowSeconds = 10.0f;
constexpr float kCommKickHoldoffSeconds = 90.0f;

// Couples recorded human emp_kick_commander votes and bot vote-follow waves to
// an explicit Commander seat epoch (active commander userId + seat changes).
// Whenever the current commander leaves the CV or another player takes the
// seat, all prior kick votes and in-flight bot follow-votes expire at once.
struct CommanderKickVoteTracker
{
	static constexpr int kMaxVoters = 16;

	int commanderUserId = 0;
	std::uint64_t seatEpoch = 0;
	int voterUserIds[kMaxVoters] = {};
	float voterTimes[kMaxVoters] = {};
	int count = 0;
	float holdoffUntil = 0.0f;
	float botVoteUntil = 0.0f;
	std::uint64_t botVoteSeatEpoch = 0;
	int botVoteCommanderUserId = 0;
	std::uint64_t voteToken = 0;

	void reset()
	{
		commanderUserId = 0;
		seatEpoch = 0;
		for (int i = 0; i < kMaxVoters; ++i)
		{
			voterUserIds[i] = 0;
			voterTimes[i] = 0.0f;
		}
		count = 0;
		holdoffUntil = 0.0f;
		botVoteUntil = 0.0f;
		botVoteSeatEpoch = 0;
		botVoteCommanderUserId = 0;
		voteToken = 0;
	}

	bool syncCommander(int currentCommanderUserId, float now)
	{
		const int normUid = currentCommanderUserId > 0 ? currentCommanderUserId : 0;
		if (holdoffUntil > now + 120.0f)
			holdoffUntil = 0.0f;
		if (botVoteUntil > now + 60.0f)
			botVoteUntil = 0.0f;
		if (normUid == commanderUserId)
			return false;
		commanderUserId = normUid;
		++seatEpoch;
		count = 0;
		botVoteUntil = 0.0f;
		botVoteSeatEpoch = 0;
		botVoteCommanderUserId = 0;
		return true;
	}

	bool recordHumanVote(int voterUserId, int currentCommanderUserId, int eligibleHumans, float now)
	{
		syncCommander(currentCommanderUserId, now);
		if (voterUserId <= 0 || commanderUserId <= 0)
			return false;

		int writeIdx = 0;
		bool alreadyVoted = false;
		for (int i = 0; i < count; ++i)
		{
			if (voterTimes[i] <= now && now - voterTimes[i] <= kCommKickVoteWindowSeconds)
			{
				if (voterUserIds[i] == voterUserId)
					alreadyVoted = true;
				voterUserIds[writeIdx] = voterUserIds[i];
				voterTimes[writeIdx] = voterTimes[i];
				++writeIdx;
			}
		}
		count = writeIdx;
		if (alreadyVoted)
			return false;
		if (count < kMaxVoters)
		{
			voterUserIds[count] = voterUserId;
			voterTimes[count] = now;
			++count;
		}
		if (botVoteSeatEpoch == seatEpoch && (now < botVoteUntil || now < holdoffUntil))
			return false;
		const int denom = eligibleHumans > 1 ? eligibleHumans : 1;
		if (count >= 1 && count * 2 >= denom)
		{
			holdoffUntil = now + kCommKickHoldoffSeconds;
			botVoteUntil = now + kCommKickBotFollowSeconds;
			botVoteSeatEpoch = seatEpoch;
			botVoteCommanderUserId = commanderUserId;
			++voteToken;
			return true;
		}
		return false;
	}

	bool shouldBotFollowVote(std::uint64_t& botLastVoteToken, int currentCommanderUserId, float now)
	{
		syncCommander(currentCommanderUserId, now);
		if (commanderUserId <= 0 || voteToken == 0)
			return false;
		if (now >= botVoteUntil)
			return false;
		if (botVoteSeatEpoch != seatEpoch || botVoteCommanderUserId != commanderUserId)
			return false;
		if (botLastVoteToken == voteToken)
			return false;
		botLastVoteToken = voteToken;
		return true;
	}

	bool isHoldoffActive(float now)
	{
		if (holdoffUntil > now + 120.0f)
			holdoffUntil = 0.0f;
		return now < holdoffUntil;
	}
};

inline bool IsVehicleHandoverChatCommand(const char* rawText)
{
	const std::string s = NormalizeChatCommand(rawText);
	return s == "drive" || s == "!drive" || s == "/drive" ||
		s == "mine" || s == "out" || s == "get out" ||
		s == "exit" || s == "let me drive" || s == "swap";
}

// =============================================================================
// TODO 11 / 3.11: Human vehicle horn boarding (squad first, then team) & ride-along
// =============================================================================

constexpr float kHornBoardMaxDist = 1400.0f;
constexpr float kHornBoardAbortDist = 1850.0f;
constexpr float kHornBoardAssignSeconds = 18.0f;
constexpr float kHornRideGraceSeconds = 3.0f;
constexpr float kHornRideCombatMaxSpeed = 220.0f;
constexpr float kHornRideHotspotMaxSpeed = 140.0f;
constexpr float kHornRideParkedMaxSpeed = 45.0f;
constexpr float kHornRideParkedSeconds = 8.0f;
constexpr float kHornRideFrontMinCvDist = 2500.0f;

// Verified against Empires 2.39 scripts_000.vpk (vehicle_nf_*.txt / vehicle_imp_*.txt).
// Returns total seats including driver seat 0; returns 0 for CVs (14..16) or invalid IDs.
inline int ChassisTotalSeats(int chassis)
{
	static constexpr int kSeats[14] = {
		4, // 0: NF Jeep
		8, // 1: NF APC
		2, // 2: NF Light Tank
		2, // 3: NF Medium Tank
		1, // 4: NF Artillery
		2, // 5: NF Heavy Tank
		0, // 6: unused
		0, // 7: unused
		2, // 8: BE Jeep
		8, // 9: BE APC
		4, // 10: BE AFV
		2, // 11: BE Medium Tank
		1, // 12: BE Artillery
		2  // 13: BE Heavy Tank
	};
	if (chassis < 0 || chassis >= 14)
		return 0;
	return kSeats[chassis];
}

struct HornBoardCandidate
{
	int botIndex = -1;
	int userId = -1;
	bool sameSquad = false;
	float dist2d = 1.0e9f;
};

// Pick up to `freeSeats` bots within kHornBoardMaxDist: squadmates strictly first,
// then closest teammates. Writes chosen candidate indices (into `candidates`) to `outOrder`.
inline int SelectHornBoarders(const HornBoardCandidate* candidates, int count, int freeSeats,
	int* outOrder, int maxOut, float maxDist = kHornBoardMaxDist)
{
	if (candidates == nullptr || count <= 0 || freeSeats <= 0 || outOrder == nullptr || maxOut <= 0)
		return 0;
	const int cap = (std::min)(freeSeats, maxOut);
	int eligible[64];
	int n = 0;
	for (int i = 0; i < count && n < 64; ++i)
	{
		if (candidates[i].botIndex <= 0 || candidates[i].dist2d > maxDist || candidates[i].dist2d < 0.0f)
			continue;
		eligible[n++] = i;
	}
	std::sort(eligible, eligible + n, [candidates](int a, int b) {
		const HornBoardCandidate& ca = candidates[a];
		const HornBoardCandidate& cb = candidates[b];
		if (ca.sameSquad != cb.sameSquad)
			return ca.sameSquad && !cb.sameSquad;
		if (std::fabs(ca.dist2d - cb.dist2d) > 1.0f)
			return ca.dist2d < cb.dist2d;
		return ca.userId < cb.userId;
	});
	const int picked = (std::min)(n, cap);
	for (int i = 0; i < picked; ++i)
		outOrder[i] = eligible[i];
	return picked;
}

struct RideAlongDisembarkInput
{
	bool driverPresent = false;
	bool vehicleDying = false;
	float seatedSeconds = 0.0f;
	float speed = -1.0f;            // < 0 when not yet sampled
	float stationarySeconds = 0.0f; // time vehicle stayed below kHornRideParkedMaxSpeed
	float distFromOwnCv = 0.0f;
	bool enemyNear = false;         // visible/fresh enemy within ~950 HU
	bool nearHotspot = false;       // contested/enemy flag (<900 HU) or enemy building (<1200 HU)
};

// Returns non-null reason string when a horn ride-along passenger should exit; nullptr to keep riding.
inline const char* RideAlongDisembarkReason(const RideAlongDisembarkInput& in)
{
	if (in.vehicleDying)
		return "dying";
	if (!in.driverPresent)
		return "no-driver";
	if (in.seatedSeconds < kHornRideGraceSeconds)
		return nullptr;
	if (in.enemyNear && (in.speed < 0.0f || in.speed < kHornRideCombatMaxSpeed))
		return "combat";
	if (in.nearHotspot && in.speed >= 0.0f && in.speed < kHornRideHotspotMaxSpeed)
		return "hotspot";
	if (in.distFromOwnCv > kHornRideFrontMinCvDist &&
		in.speed >= 0.0f && in.speed < kHornRideParkedMaxSpeed &&
		in.stationarySeconds >= kHornRideParkedSeconds)
		return "parked-front";
	return nullptr;
}

// =============================================================================
// TODO 3.11 / 3.11a: Squad ride-along boarding & brief driver pickup wait
// =============================================================================

constexpr float kSquadRideMaxDist = 750.0f;
constexpr float kSquadRideRainbowMaxDist = 1100.0f;
constexpr float kSquadRideMaxVehicleSpeed = 260.0f;
constexpr float kSquadRideMinGoalDist = 1800.0f;
constexpr float kSquadRideCooldownSeconds = 25.0f;
constexpr float kSquadRideMaxSeatedSeconds = 45.0f;
constexpr float kSquadPickupMaxDist = 850.0f;
constexpr float kSquadPickupMaxWaitSeconds = 5.0f;
constexpr float kSquadPickupCooldownSeconds = 20.0f;

// =============================================================================
// TODO 75 (Wave 3B): Team-wide lane carpooling for free infantry near passing
// friendly multi-seat vehicles heading in the same direction (dot >= 0.70,
// own objective > 2000 HU, brief max 3 s driver pickup brake).
// =============================================================================

constexpr float kLaneCarpoolMaxDist = 700.0f;
constexpr float kLaneCarpoolAbortDist = 950.0f;
constexpr float kLaneCarpoolMaxVehicleSpeed = 680.0f;
constexpr float kLaneCarpoolMinGoalDist = 2000.0f;
constexpr float kLaneCarpoolMinDirectionDot = 0.70f;
constexpr float kLaneCarpoolMinVehGoalDist = 1200.0f;
constexpr float kLaneCarpoolPickupMaxWaitSeconds = 3.0f;
constexpr float kLaneCarpoolPickupCooldownSeconds = 18.0f;
constexpr float kLaneCarpoolCooldownSeconds = 20.0f;
constexpr float kLaneCarpoolNearGoalDisembarkDist = 850.0f;
constexpr float kLaneCarpoolDivergeExtraDist = 450.0f;

inline float ComputeDirectionDot2D(float ax, float ay, float bx, float by, bool& validOut)
{
	validOut = false;
	const float lenA = std::sqrt(ax * ax + ay * ay);
	const float lenB = std::sqrt(bx * bx + by * by);
	if (!(lenA >= 1.0f) || !(lenB >= 1.0f))
		return 0.0f;
	validOut = true;
	const float dot = (ax * bx + ay * by) / (lenA * lenB);
	return dot < -1.0f ? -1.0f : (dot > 1.0f ? 1.0f : dot);
}

struct LaneCarpoolInput
{
	bool enabled = true;
	bool sameTeam = true;
	int chassis = -1;
	bool driverPresent = false;
	bool vehicleRetreating = false;
	bool vehicleInCombat = false;
	bool vehicleParkedFront = false;
	int freeSeats = 0;
	float dist2d = 1.0e9f;
	float vehicleSpeed = 0.0f;
	bool botBusy = false;
	bool enemyVisible = false;
	bool hasGoal = false;
	float goalDist = 0.0f;
	bool hasVehicleDir = false;
	float directionDot = -1.0f;
	float vehicleGoalDist = 1.0e9f;
};

inline bool ShouldBoardFriendlyLaneVehicle(const LaneCarpoolInput& in)
{
	if (!in.enabled || !in.sameTeam || !in.driverPresent || in.freeSeats <= 0 ||
		in.vehicleRetreating || in.vehicleInCombat || in.vehicleParkedFront ||
		in.botBusy || in.enemyVisible)
		return false;
	if (ChassisTotalSeats(in.chassis) < 2)
		return false;
	if (in.dist2d < 0.0f || in.dist2d > kLaneCarpoolMaxDist)
		return false;
	if (in.vehicleSpeed < 0.0f || in.vehicleSpeed > kLaneCarpoolMaxVehicleSpeed)
		return false;
	if (!in.hasGoal || in.goalDist <= kLaneCarpoolMinGoalDist)
		return false;
	if (!in.hasVehicleDir || in.directionDot < kLaneCarpoolMinDirectionDot)
		return false;
	if (in.vehicleGoalDist < kLaneCarpoolMinVehGoalDist)
		return false;
	return true;
}

inline const char* LaneCarpoolDisembarkReason(float distToGoal, float minDistToGoalSeen,
	float seatedSeconds, float vehHeadingDotToGoal, float vehSpeed)
{
	if (seatedSeconds < kHornRideGraceSeconds)
		return nullptr;
	if (distToGoal >= 0.0f && distToGoal <= kLaneCarpoolNearGoalDisembarkDist)
		return "near-goal";
	if (minDistToGoalSeen < 1.0e8f && distToGoal > minDistToGoalSeen + kLaneCarpoolDivergeExtraDist)
		return "diverged";
	if (seatedSeconds >= 5.0f && vehSpeed >= 120.0f && vehHeadingDotToGoal < 0.0f)
		return "diverged";
	return nullptr;
}

struct SquadRideAlongInput
{
	bool enabled = true;
	bool sameSquad = false;
	bool rainbowroadEarlyJeep = false;
	int chassis = -1;
	bool driverPresent = false;
	int freeSeats = 0;
	float dist2d = 1.0e9f;
	float vehicleSpeed = 0.0f;
	bool botBusy = false;
	bool enemyVisible = false;
	bool hasGoal = false;
	float goalDist = 1.0e9f;
};

inline bool ShouldBoardSquadVehicle(const SquadRideAlongInput& in)
{
	if (!in.enabled || !in.driverPresent || in.freeSeats <= 0 || in.botBusy || in.enemyVisible)
		return false;
	if (!in.sameSquad && !in.rainbowroadEarlyJeep)
		return false;
	if (ChassisTotalSeats(in.chassis) < 2)
		return false;
	const float maxDist = in.rainbowroadEarlyJeep ? kSquadRideRainbowMaxDist : kSquadRideMaxDist;
	if (in.dist2d < 0.0f || in.dist2d > maxDist)
		return false;
	if (in.vehicleSpeed > kSquadRideMaxVehicleSpeed)
		return false;
	if (in.hasGoal && in.goalDist < kSquadRideMinGoalDist)
		return false;
	return true;
}

struct SquadPickupWaitState
{
	bool active = false;
	int passengerUserId = -1;
	float since = 0.0f;
	float cooldownUntil = 0.0f;

	void reset()
	{
		active = false;
		passengerUserId = -1;
		since = 0.0f;
	}

	BuddyWaitEvent update(float now, bool enabled, bool valid, bool approaching, int uid, float dist,
		float maxWaitSeconds = kSquadPickupMaxWaitSeconds,
		float cooldownSeconds = kSquadPickupCooldownSeconds)
	{
		if (!enabled || !valid)
		{
			if (!active)
				return BuddyWaitEvent::NONE;
			reset();
			return BuddyWaitEvent::ENDED_INTERRUPTED;
		}
		if (active)
		{
			if (!approaching || dist > kSquadPickupMaxDist)
			{
				reset();
				return BuddyWaitEvent::ENDED_DONE;
			}
			const float waitCap = maxWaitSeconds > 0.0f ? maxWaitSeconds : kSquadPickupMaxWaitSeconds;
			if (now - since >= waitCap)
			{
				reset();
				cooldownUntil = now + (cooldownSeconds > 0.0f ? cooldownSeconds : kSquadPickupCooldownSeconds);
				return BuddyWaitEvent::ENDED_TIMEOUT;
			}
			return BuddyWaitEvent::NONE;
		}
		if (now < cooldownUntil || !approaching || uid <= 0 || dist > kSquadPickupMaxDist)
			return BuddyWaitEvent::NONE;
		active = true;
		passengerUserId = uid;
		since = now;
		return BuddyWaitEvent::STARTED;
	}
};

// =============================================================================
// TODO 14: Bot commander RTS camera position stepper (off map origin (0,0,0))
// =============================================================================

inline void ComputeCommanderCameraStep(float curX, float curY, float curZ, bool hasCur,
	float focusX, float focusY, float focusZ, float ceilingZ, bool hasCeiling, float dt,
	float& outX, float& outY, float& outZ)
{
	float camZ = focusZ + 650.0f;
	if (hasCeiling)
		camZ = (std::min)(camZ, ceilingZ - 64.0f);
	if (camZ < focusZ + 220.0f)
		camZ = focusZ + 220.0f;

	const float clampedDt = (std::max)(0.005f, (std::min)(dt, 0.1f));
	const bool badCur = !hasCur || (curX * curX + curY * curY < 256.0f) || curZ < -16000.0f;
	if (badCur)
	{
		outX = focusX;
		outY = focusY;
		outZ = camZ;
		return;
	}
	const float dx = focusX - curX;
	const float dy = focusY - curY;
	const float dz = camZ - curZ;
	const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
	if (dist > 4500.0f || std::fabs(dz) > 250.0f || dist <= 1.0f)
	{
		outX = focusX;
		outY = focusY;
		outZ = camZ;
		return;
	}
	const float maxStep = 1100.0f * clampedDt;
	if (dist <= maxStep)
	{
		outX = focusX;
		outY = focusY;
		outZ = camZ;
		return;
	}
	const float scale = maxStep / dist;
	outX = curX + dx * scale;
	outY = curY + dy * scale;
	outZ = curZ + dz * scale;
}

} // namespace EmpiresHumanFeel

#endif // BOT_EMPIRES_HUMAN_FEEL_H
