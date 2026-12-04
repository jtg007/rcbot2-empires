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

inline bool IsVehicleHandoverChatCommand(const char* rawText)
{
	if (rawText == nullptr)
		return false;
	std::string s(rawText);
	while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '"'))
		s.erase(s.begin());
	while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '"' || s.back() == '\r' || s.back() == '\n'))
		s.pop_back();
	for (char& ch : s)
		if (ch >= 'A' && ch <= 'Z')
			ch = static_cast<char>(ch - 'A' + 'a');
	return s == "drive" || s == "!drive" || s == "/drive" ||
		s == "mine" || s == "out" || s == "get out" ||
		s == "exit" || s == "let me drive" || s == "swap";
}

} // namespace EmpiresHumanFeel

#endif // BOT_EMPIRES_HUMAN_FEEL_H
