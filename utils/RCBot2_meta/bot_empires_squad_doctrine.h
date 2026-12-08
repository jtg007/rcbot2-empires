// Pure-C++, SDK-free, allocation-free contract for Etappe C3:
// Dynamic profile-free squad doctrine & combat-vehicle staggering.
//
// Derives complementary roles deterministically from squad membership, class, chassis, and a
// stable bot seed (no external .ini profile files, no loose flags on CBotEmpires):
//   1. Infantry combat roles (BREACHER vs OVERWATCH) with guaranteed mixed roles in 2..5 squads.
//   2. Engineer task weighting (SQUAD_MEDIC_PIONEER vs LANE_BUILDER_PIONEER) with a hard
//      single-engineer, Home-Bootstrap (MATCH_FLOW R1-R5), and human-request/order guarantee.
//   3. Combat-vehicle staggering (VANGUARD_BRAWLER vs STANDOFF_GUNNER) within tight safety bounds
//      (standoff ~+-15%, push-spread flank preference, staggered retreat thresholds).
//
// Controlled via rcbot_empires_squad_doctrine (0 = exact neutral 1.0 baseline).
// Unit test: scripts/run_squad_doctrine_tests.sh (bot_empires_squad_doctrine_test.cpp).
#ifndef BOT_EMPIRES_SQUAD_DOCTRINE_H
#define BOT_EMPIRES_SQUAD_DOCTRINE_H

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace EmpiresSquadDoctrine
{
// Empires class IDs (matching EMP_CLASS_* in bot_empires.h).
constexpr int kClassScout = 0;
constexpr int kClassRifleman = 1;
constexpr int kClassGrenadier = 2;
constexpr int kClassEngineer = 3;

// Stack bounds (allocation-free).
constexpr int kMaxSquadMembers = 8;
constexpr int kMaxTeamEngineers = 16;

// Hard safety clamps for combat-vehicle staggering.
constexpr float kMinStandoffRangeScale = 0.85f;
constexpr float kMaxStandoffRangeScale = 1.15f;
constexpr float kMinRetreatHullDelta = -0.06f;
constexpr float kMaxRetreatHullDelta = 0.06f;
constexpr float kMinRetreatArmorDelta = -0.04f;
constexpr float kMaxRetreatArmorDelta = 0.04f;

// Hard safety clamp for combined personality * squad-doctrine skirmish band scale.
constexpr float kMinCombinedBandScale = 0.75f;
constexpr float kMaxCombinedBandScale = 1.30f;

// Overwatch tactical spacing corridor (200..300 HU).
constexpr float kOverwatchDepthMinHu = 220.0f;
constexpr float kOverwatchDepthMaxHu = 280.0f;
constexpr float kOverwatchLateralMinHu = 210.0f;
constexpr float kOverwatchLateralMaxHu = 290.0f;
constexpr float kSquadStackingDistHu = 190.0f;

// Soft multi-engineer build weighting (applied ONLY when >= 2 candidates, non-bootstrap, non-human).
constexpr float kSquadPioneerBuildPenaltyHu = 750.0f;
constexpr float kLaneBuilderBuildBonusHu = -250.0f;

// Soft squad-pioneer support preference (always strictly below human call/priority bonuses).
constexpr float kSquadPioneerReviveRangeBonusHu = 200.0f;
constexpr float kSquadPioneerReviveScoreBonusHu = -350.0f;
constexpr float kSquadPioneerHealRangeBonusHu = 200.0f;
constexpr float kSquadPioneerHealScoreBonus = -250.0f;
constexpr float kSquadPioneerProactiveAmmoBonus = 45.0f;

// =============================================================================
// Deterministic seed helpers
// =============================================================================

inline std::uint32_t MixSeed(std::uint32_t a, std::uint32_t b)
{
	std::uint32_t x = a ^ (b * 0x9e3779b9u + 0x7f4a7c15u);
	x ^= x >> 16;
	x *= 0x85ebca6bu;
	x ^= x >> 13;
	x *= 0xc2b2ae35u;
	x ^= x >> 16;
	return x;
}

// Strips optional leading "[TAG] " prefix (matching EmpiresHumanFeel::HashBotName) and computes a
// stable FNV-1a seed; falls back to hashing fallbackId when the name is null/empty.
inline std::uint32_t HashSeed(const char* name, int fallbackId = 0)
{
	const char* p = name;
	if (p != nullptr)
	{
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
	}
	if (p == nullptr || *p == '\0')
		return MixSeed(static_cast<std::uint32_t>(fallbackId), 0x517cc1b7u);

	std::uint32_t h = 2166136261u;
	for (; *p != '\0'; ++p)
	{
		const unsigned char c = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(*p)));
		h ^= c;
		h *= 16777619u;
	}
	return h;
}

// Uniform deterministic float in [0.0f, 1.0f].
inline float UnitFromSeed(std::uint32_t seed)
{
	return static_cast<float>(seed & 0xFFFFu) / 65535.0f;
}

inline float ClampFloat(float v, float lo, float hi)
{
	return (std::max)(lo, (std::min)(hi, v));
}

// =============================================================================
// 1. Infantry combat roles (BREACHER vs OVERWATCH)
// =============================================================================

enum class InfantryRole : int
{
	NEUTRAL = 0,
	BREACHER = 1,
	OVERWATCH = 2
};

inline const char* InfantryRoleName(InfantryRole role)
{
	switch (role)
	{
	case InfantryRole::BREACHER: return "breacher";
	case InfantryRole::OVERWATCH: return "overwatch";
	default: return "neutral";
	}
}

struct SquadMemberDesc
{
	int memberId = 0;         // stable player userId or entity index (> 0)
	int classId = -1;         // 0=Scout, 1=Rifleman, 2=Grenadier, 3=Engineer
	std::uint32_t seed = 0u;  // stable bot seed
	bool isLeader = false;
};

struct InfantryDoctrineProfile
{
	InfantryRole role = InfantryRole::NEUTRAL;
	float bandScale = 1.0f;                    // ~0.85 BREACHER, ~1.15 OVERWATCH, 1.0 NEUTRAL
	float aheadAdvanceMult = 1.50f;            // replaces nearDist * 1.5f when ahead (1.25 vs 1.75)
	float baseAdvanceFarMult = 0.80f;          // replaces farDist * 0.8f when even (0.72 vs 0.88)
	float hurtCoverHpThreshold = 0.35f;        // skirmish survival cover trigger (0.28 vs 0.45)
	float hurtWindowScale = 1.0f;              // scales maxHealth in AddHurtDamageEx (1.12 vs 0.85)
	float reloadCoverDelayCloseDist = 0.0f;    // BREACHER delays close healthy reload hide (260 HU)
	float earlyReloadCoverHpThreshold = 0.0f;  // OVERWATCH early low-clip cover when damaged (0.65)
	float coverWaitMaxSeconds = 3.5f;          // max reload/survival cover hold (2.6 vs 3.5)
	float depthOffsetHu = 0.0f;                // OVERWATCH tactical depth spacing (220..280 HU)
	float lateralOffsetHu = 0.0f;              // lateral firing-arc spacing (120..160 vs 210..290 HU)
	int preferredSideSign = 0;                 // -1 left, +1 right, 0 neutral
	int squadRank = 0;
	int squadSize = 1;
};

inline int ClassBreacherPriority(int classId)
{
	switch (classId)
	{
	case kClassRifleman:  return 0;
	case kClassScout:     return 1;
	case kClassGrenadier: return 2;
	case kClassEngineer:  return 3;
	default:              return 2;
	}
}

inline bool IsFrontAssaultClass(int classId)
{
	return classId == kClassRifleman || classId == kClassScout;
}

inline InfantryDoctrineProfile EvaluateInfantryDoctrine(
	bool enabled, int squadId, int selfMemberId, int selfClassId, std::uint32_t selfSeed,
	const SquadMemberDesc* squadMembers, int memberCount)
{
	InfantryDoctrineProfile out;
	if (!enabled)
		return out;

	SquadMemberDesc roster[kMaxSquadMembers];
	int count = 0;
	bool selfIncluded = false;
	if (squadMembers != nullptr && memberCount > 0)
	{
		for (int i = 0; i < memberCount && count < kMaxSquadMembers; ++i)
		{
			if (squadMembers[i].memberId <= 0)
				continue;
			bool dup = false;
			for (int j = 0; j < count; ++j)
			{
				if (roster[j].memberId == squadMembers[i].memberId)
				{
					dup = true;
					break;
				}
			}
			if (dup)
				continue;
			roster[count++] = squadMembers[i];
			if (squadMembers[i].memberId == selfMemberId)
				selfIncluded = true;
		}
	}
	if (!selfIncluded && selfMemberId > 0 && count < kMaxSquadMembers)
	{
		SquadMemberDesc selfDesc;
		selfDesc.memberId = selfMemberId;
		selfDesc.classId = selfClassId;
		selfDesc.seed = selfSeed;
		roster[count++] = selfDesc;
	}
	if (count <= 0)
	{
		SquadMemberDesc selfDesc;
		selfDesc.memberId = selfMemberId > 0 ? selfMemberId : 1;
		selfDesc.classId = selfClassId;
		selfDesc.seed = selfSeed;
		roster[count++] = selfDesc;
	}

	const std::uint32_t sqSalt = static_cast<std::uint32_t>(squadId > 0 ? squadId : 1);
	// Deterministic insertion sort on the stack (count <= 8).
	for (int i = 1; i < count; ++i)
	{
		const SquadMemberDesc key = roster[i];
		const int keyPrio = ClassBreacherPriority(key.classId);
		const std::uint32_t keyHash = MixSeed(key.seed, sqSalt);
		int j = i - 1;
		while (j >= 0)
		{
			const int curPrio = ClassBreacherPriority(roster[j].classId);
			const std::uint32_t curHash = MixSeed(roster[j].seed, sqSalt);
			const bool keyBefore =
				(keyPrio < curPrio) ||
				(keyPrio == curPrio && keyHash < curHash) ||
				(keyPrio == curPrio && keyHash == curHash && key.memberId < roster[j].memberId);
			if (!keyBefore)
				break;
			roster[j + 1] = roster[j];
			--j;
		}
		roster[j + 1] = key;
	}

	int selfRank = 0;
	int frontCount = 0;
	for (int i = 0; i < count; ++i)
	{
		if (IsFrontAssaultClass(roster[i].classId))
			++frontCount;
		if (roster[i].memberId == selfMemberId)
			selfRank = i;
	}

	out.squadRank = selfRank;
	out.squadSize = count;

	bool isBreacher = false;
	int roleRank = 0;
	if (count >= 2)
	{
		// Guarantee complementary mix in every 2..5 squad:
		//   size 2 -> 1 Breacher, 1 Overwatch
		//   size 3 -> 1..2 Breachers, 2..1 Overwatch
		//   size 4 -> 1..2 Breachers, 3..2 Overwatch
		//   size 5 -> 1..3 Breachers, 4..2 Overwatch
		const int maxBreachers = (count + 1) / 2;
		const int breacherCount = (std::max)(1, (std::min)(maxBreachers, frontCount));
		isBreacher = selfRank < breacherCount;
		roleRank = isBreacher ? selfRank : (selfRank - breacherCount);
	}
	else
	{
		const std::uint32_t soloRoll = MixSeed(selfSeed, static_cast<std::uint32_t>(selfClassId + 17));
		if (IsFrontAssaultClass(selfClassId))
			isBreacher = (soloRoll & 1u) == 0u;
		else
			isBreacher = (soloRoll % 4u) == 0u;
		roleRank = static_cast<int>((soloRoll >> 2) & 1u);
	}

	const int squadFlip = (squadId > 0 && (squadId & 1) != 0) ? -1 : 1;
	out.preferredSideSign = ((roleRank & 1) == 0 ? 1 : -1) * squadFlip;

	if (isBreacher)
	{
		out.role = InfantryRole::BREACHER;
		out.bandScale = 0.85f;
		out.aheadAdvanceMult = 1.25f;
		out.baseAdvanceFarMult = 0.72f;
		out.hurtCoverHpThreshold = 0.28f;
		out.hurtWindowScale = 1.12f;
		out.reloadCoverDelayCloseDist = 260.0f;
		out.earlyReloadCoverHpThreshold = 0.0f;
		out.coverWaitMaxSeconds = 2.6f;
		out.depthOffsetHu = 0.0f;
		out.lateralOffsetHu = 120.0f + 40.0f * UnitFromSeed(MixSeed(selfSeed, 0x33u));
	}
	else
	{
		out.role = InfantryRole::OVERWATCH;
		out.bandScale = 1.15f;
		out.aheadAdvanceMult = 1.75f;
		out.baseAdvanceFarMult = 0.88f;
		out.hurtCoverHpThreshold = 0.45f;
		out.hurtWindowScale = 0.85f;
		out.reloadCoverDelayCloseDist = 0.0f;
		out.earlyReloadCoverHpThreshold = 0.65f;
		out.coverWaitMaxSeconds = 3.5f;
		out.depthOffsetHu = kOverwatchDepthMinHu +
			(kOverwatchDepthMaxHu - kOverwatchDepthMinHu) * UnitFromSeed(MixSeed(selfSeed, 0x11u));
		out.lateralOffsetHu = kOverwatchLateralMinHu +
			(kOverwatchLateralMaxHu - kOverwatchLateralMinHu) * UnitFromSeed(MixSeed(selfSeed, 0x22u));
	}
	return out;
}

inline float ClampCombinedBandScale(float personalityScale, float doctrineScale)
{
	if (doctrineScale == 1.0f)
		return personalityScale;
	return ClampFloat(personalityScale * doctrineScale, kMinCombinedBandScale, kMaxCombinedBandScale);
}

// Computes staggered 2D squad follow offset around a leader facing (fwdX, fwdY).
// Breachers step abreast/slightly forward-flank; Overwatch holds 200..300 HU depth/lateral offset.
inline void ComputeSquadFollowOffset(const InfantryDoctrineProfile& doc,
	float fwdX, float fwdY, float& outOffsetX, float& outOffsetY)
{
	float len = std::sqrt(fwdX * fwdX + fwdY * fwdY);
	float fx = 1.0f;
	float fy = 0.0f;
	if (len > 0.001f)
	{
		fx = fwdX / len;
		fy = fwdY / len;
	}
	const float rx = -fy;
	const float ry = fx;
	const float sideSign = doc.preferredSideSign != 0 ? static_cast<float>(doc.preferredSideSign) : 1.0f;
	if (doc.role == InfantryRole::BREACHER)
	{
		const float forward = 45.0f;
		const float lateral = sideSign * doc.lateralOffsetHu;
		outOffsetX = fx * forward + rx * lateral;
		outOffsetY = fy * forward + ry * lateral;
		return;
	}
	if (doc.role == InfantryRole::OVERWATCH)
	{
		const float back = doc.depthOffsetHu * 0.78f;
		const float lateral = sideSign * doc.lateralOffsetHu * 0.80f;
		outOffsetX = -fx * back + rx * lateral;
		outOffsetY = -fy * back + ry * lateral;
		return;
	}
	outOffsetX = 0.0f;
	outOffsetY = 0.0f;
}

// =============================================================================
// 2. Engineer task specialization with hard single-engineer & bootstrap guarantee
// =============================================================================

enum class EngineerRole : int
{
	NEUTRAL = 0,
	SQUAD_MEDIC_PIONEER = 1,
	LANE_BUILDER_PIONEER = 2
};

inline const char* EngineerRoleName(EngineerRole role)
{
	switch (role)
	{
	case EngineerRole::SQUAD_MEDIC_PIONEER: return "squad-medic-pioneer";
	case EngineerRole::LANE_BUILDER_PIONEER: return "lane-builder-pioneer";
	default: return "neutral";
	}
}

struct EngineerCandidateDesc
{
	int memberId = 0;          // stable player userId (> 0)
	int squadId = 0;           // > 0 when in a squad
	bool hasSquadmates = false; // >= 1 living non-CV teammate in same squad
	bool nearSquadmates = false; // >= 1 living teammate in same squad within ~900 HU on foot
	std::uint32_t seed = 0u;
};

struct EngineerDoctrineProfile
{
	EngineerRole role = EngineerRole::NEUTRAL;
	float buildDistanceAdjustHu = 0.0f;     // soft distance bias (0.0 when single/bootstrap/human)
	float reviveRangeBonusHu = 0.0f;        // same-squad revive search bonus
	float reviveSquadScoreBonusHu = 0.0f;   // same-squad revive score preference (negative = better)
	float healRangeBonusHu = 0.0f;          // same-squad heal search bonus
	float healSquadScoreBonus = 0.0f;       // same-squad heal score preference (negative = better)
	float proactiveAmmoSquadBonus = 0.0f;   // same-squad proactive ammo score bonus (positive = better)
};

// Home-Bootstrap (MATCH_FLOW.md R1-R5): while any initial core home building is missing,
// engineer specialization NEVER penalizes or delays build assignments.
inline bool IsHomeBootstrapActive(bool hasFinishedBarracks, int finishedRefineries,
	bool hasFinishedRadar, bool hasFinishedVf)
{
	return !hasFinishedBarracks || finishedRefineries < 1 || !hasFinishedRadar || !hasFinishedVf;
}

inline EngineerRole EvaluateEngineerRole(bool enabled, int selfMemberId,
	const EngineerCandidateDesc* freeTeamEngineers, int freeCount)
{
	// Hard single-engineer guarantee: with <= 1 free foot bot engineer, always NEUTRAL.
	if (!enabled || selfMemberId <= 0 || freeTeamEngineers == nullptr || freeCount <= 1)
		return EngineerRole::NEUTRAL;

	EngineerCandidateDesc list[kMaxTeamEngineers];
	int count = 0;
	bool selfFound = false;
	for (int i = 0; i < freeCount && count < kMaxTeamEngineers; ++i)
	{
		if (freeTeamEngineers[i].memberId <= 0)
			continue;
		bool dup = false;
		for (int j = 0; j < count; ++j)
		{
			if (list[j].memberId == freeTeamEngineers[i].memberId)
			{
				dup = true;
				break;
			}
		}
		if (dup)
			continue;
		list[count++] = freeTeamEngineers[i];
		if (freeTeamEngineers[i].memberId == selfMemberId)
			selfFound = true;
	}
	if (!selfFound || count <= 1)
		return EngineerRole::NEUTRAL;

	// At least half (rounded up, always >= 1) of free engineers remain LANE_BUILDER_PIONEER.
	const int maxSquadPioneers = count / 2;

	// Eligible squad-attached engineers sorted deterministically: nearSquadmates first, then seed/id.
	EngineerCandidateDesc eligible[kMaxTeamEngineers];
	int eligCount = 0;
	for (int i = 0; i < count; ++i)
	{
		if (list[i].squadId > 0 && list[i].hasSquadmates)
			eligible[eligCount++] = list[i];
	}
	for (int i = 1; i < eligCount; ++i)
	{
		const EngineerCandidateDesc key = eligible[i];
		const std::uint32_t keyHash = MixSeed(key.seed, static_cast<std::uint32_t>(key.squadId));
		int j = i - 1;
		while (j >= 0)
		{
			const std::uint32_t curHash = MixSeed(eligible[j].seed, static_cast<std::uint32_t>(eligible[j].squadId));
			const bool keyBefore =
				(key.nearSquadmates && !eligible[j].nearSquadmates) ||
				(key.nearSquadmates == eligible[j].nearSquadmates && keyHash < curHash) ||
				(key.nearSquadmates == eligible[j].nearSquadmates && keyHash == curHash &&
				 key.memberId < eligible[j].memberId);
			if (!keyBefore)
				break;
			eligible[j + 1] = eligible[j];
			--j;
		}
		eligible[j + 1] = key;
	}

	int usedSquads[kMaxTeamEngineers];
	int usedSquadCount = 0;
	int pickedCount = 0;
	for (int i = 0; i < eligCount && pickedCount < maxSquadPioneers; ++i)
	{
		bool squadCovered = false;
		for (int s = 0; s < usedSquadCount; ++s)
		{
			if (usedSquads[s] == eligible[i].squadId)
			{
				squadCovered = true;
				break;
			}
		}
		if (squadCovered)
			continue;
		usedSquads[usedSquadCount++] = eligible[i].squadId;
		++pickedCount;
		if (eligible[i].memberId == selfMemberId)
			return EngineerRole::SQUAD_MEDIC_PIONEER;
	}
	return EngineerRole::LANE_BUILDER_PIONEER;
}

inline EngineerDoctrineProfile EvaluateEngineerDoctrine(
	bool enabled, int selfMemberId,
	const EngineerCandidateDesc* freeTeamEngineers, int freeCount,
	int buildCandidateCount, bool isBootstrap, bool isHumanRequestOrOrder)
{
	EngineerDoctrineProfile out;
	if (!enabled || freeCount <= 1)
		return out;

	out.role = EvaluateEngineerRole(enabled, selfMemberId, freeTeamEngineers, freeCount);
	if (out.role == EngineerRole::NEUTRAL)
		return out;

	// Hard protection: single candidate, Home-Bootstrap, or explicit human request/order -> 0 penalty!
	if (buildCandidateCount > 1 && !isBootstrap && !isHumanRequestOrOrder)
	{
		if (out.role == EngineerRole::SQUAD_MEDIC_PIONEER)
			out.buildDistanceAdjustHu = kSquadPioneerBuildPenaltyHu;
		else if (out.role == EngineerRole::LANE_BUILDER_PIONEER)
			out.buildDistanceAdjustHu = kLaneBuilderBuildBonusHu;
	}

	if (out.role == EngineerRole::SQUAD_MEDIC_PIONEER)
	{
		out.reviveRangeBonusHu = kSquadPioneerReviveRangeBonusHu;
		out.reviveSquadScoreBonusHu = kSquadPioneerReviveScoreBonusHu;
		out.healRangeBonusHu = kSquadPioneerHealRangeBonusHu;
		out.healSquadScoreBonus = kSquadPioneerHealScoreBonus;
		out.proactiveAmmoSquadBonus = kSquadPioneerProactiveAmmoBonus;
	}
	return out;
}

inline float AdjustedBuildDistance(float rawDistance, float adjustmentHu)
{
	return (std::max)(0.0f, rawDistance + adjustmentHu);
}

// =============================================================================
// 3. Combat-vehicle staggering (VANGUARD_BRAWLER vs STANDOFF_GUNNER)
// =============================================================================

enum class VehicleRole : int
{
	NEUTRAL = 0,
	VANGUARD_BRAWLER = 1,
	STANDOFF_GUNNER = 2
};

inline const char* VehicleRoleName(VehicleRole role)
{
	switch (role)
	{
	case VehicleRole::VANGUARD_BRAWLER: return "vanguard-brawler";
	case VehicleRole::STANDOFF_GUNNER: return "standoff-gunner";
	default: return "neutral";
	}
}

// Only true combat tank/artillery chassis participate in combat staggering.
// Jeeps (0/8), APCs (1/9), and CVs (6/7/14/15) remain strictly NEUTRAL.
inline bool IsCombatTankChassis(int chassis)
{
	return chassis == 2 || chassis == 10 || // NF Light / BE AFV
		chassis == 3 || chassis == 11 ||    // Medium
		chassis == 4 || chassis == 12 ||    // Artillery
		chassis == 5 || chassis == 13;      // Heavy
}

inline bool IsLightTankChassis(int chassis)
{
	return chassis == 2 || chassis == 10;
}

inline bool IsArtilleryTankChassis(int chassis)
{
	return chassis == 4 || chassis == 12;
}

struct VehicleDoctrineProfile
{
	VehicleRole role = VehicleRole::NEUTRAL;
	float standoffRangeScale = 1.0f;   // clamped to [0.85, 1.15]
	int preferredFlankSign = 0;        // -1 left, +1 right, 0 neutral
	bool preferFlankAngles = false;    // prefer non-zero flank angles in push-spread
	float retreatHullDelta = 0.0f;     // clamped to [-0.06, +0.06]
	float retreatArmorDelta = 0.0f;    // clamped to [-0.04, +0.04]
};

inline VehicleDoctrineProfile EvaluateVehicleDoctrine(bool enabled, int chassis, std::uint32_t driverSeed)
{
	VehicleDoctrineProfile out;
	if (!enabled || !IsCombatTankChassis(chassis))
		return out;

	const std::uint32_t cSalt = static_cast<std::uint32_t>(chassis) * 0x9e3779b9u;
	const float u0 = UnitFromSeed(MixSeed(driverSeed, cSalt ^ 0xA1u));
	const float u1 = UnitFromSeed(MixSeed(driverSeed, cSalt ^ 0xB2u));
	out.preferredFlankSign = ((MixSeed(driverSeed, cSalt ^ 0xC3u) & 1u) != 0u) ? 1 : -1;

	if (IsArtilleryTankChassis(chassis))
	{
		out.role = VehicleRole::STANDOFF_GUNNER;
		out.preferFlankAngles = true;
		out.standoffRangeScale = 1.11f + 0.04f * u0;
		out.retreatHullDelta = 0.03f + 0.03f * u1;
		out.retreatArmorDelta = 0.02f + 0.02f * u1;
	}
	else if (IsLightTankChassis(chassis))
	{
		// Light / AFV strongly prefers flank/standoff (75% STANDOFF_GUNNER, 25% VANGUARD_BRAWLER).
		const bool standoff = (MixSeed(driverSeed, cSalt ^ 0xD4u) % 4u) != 0u;
		out.preferFlankAngles = true;
		if (standoff)
		{
			out.role = VehicleRole::STANDOFF_GUNNER;
			out.standoffRangeScale = 1.07f + 0.08f * u0;
			out.retreatHullDelta = 0.025f + 0.035f * u1;
			out.retreatArmorDelta = 0.015f + 0.025f * u1;
		}
		else
		{
			out.role = VehicleRole::VANGUARD_BRAWLER;
			out.standoffRangeScale = 0.89f + 0.06f * u0;
			out.retreatHullDelta = -0.025f + 0.025f * u1;
			out.retreatArmorDelta = -0.015f + 0.015f * u1;
		}
	}
	else
	{
		// Medium / Heavy mixed evenly across VANGUARD_BRAWLER and STANDOFF_GUNNER.
		const bool vanguard = (MixSeed(driverSeed, cSalt ^ 0xE5u) & 1u) == 0u;
		if (vanguard)
		{
			out.role = VehicleRole::VANGUARD_BRAWLER;
			out.preferFlankAngles = false;
			out.standoffRangeScale = 0.85f + 0.09f * u0;
			out.retreatHullDelta = -0.06f + 0.04f * u1;
			out.retreatArmorDelta = -0.04f + 0.03f * u1;
		}
		else
		{
			out.role = VehicleRole::STANDOFF_GUNNER;
			out.preferFlankAngles = true;
			out.standoffRangeScale = 1.06f + 0.09f * u0;
			out.retreatHullDelta = 0.02f + 0.04f * u1;
			out.retreatArmorDelta = 0.01f + 0.03f * u1;
		}
	}

	out.standoffRangeScale = ClampFloat(out.standoffRangeScale, kMinStandoffRangeScale, kMaxStandoffRangeScale);
	out.retreatHullDelta = ClampFloat(out.retreatHullDelta, kMinRetreatHullDelta, kMaxRetreatHullDelta);
	out.retreatArmorDelta = ClampFloat(out.retreatArmorDelta, kMinRetreatArmorDelta, kMaxRetreatArmorDelta);
	return out;
}

// Builds the 7-angle push-spread search order (preserving all 7 candidate angles so valid slots
// are never missed). Neutral doctrine returns the exact legacy startAngleIndex rotation.
inline void FillPushSpreadAngles(const VehicleDoctrineProfile& doc, int startAngleIndex, float outAngles[7])
{
	static const float kLegacyAngles[7] = { 0.0f, 35.0f, -35.0f, 70.0f, -70.0f, 105.0f, -105.0f };
	if (doc.role == VehicleRole::NEUTRAL || doc.preferredFlankSign == 0)
	{
		const int base = startAngleIndex >= 0 ? (startAngleIndex % 7) : 0;
		for (int k = 0; k < 7; ++k)
			outAngles[k] = kLegacyAngles[(base + k) % 7];
		return;
	}
	const float s = static_cast<float>(doc.preferredFlankSign);
	if (doc.preferFlankAngles)
	{
		outAngles[0] = 35.0f * s;
		outAngles[1] = 70.0f * s;
		outAngles[2] = -35.0f * s;
		outAngles[3] = 0.0f;
		outAngles[4] = 105.0f * s;
		outAngles[5] = -70.0f * s;
		outAngles[6] = -105.0f * s;
	}
	else
	{
		outAngles[0] = 0.0f;
		outAngles[1] = 35.0f * s;
		outAngles[2] = -35.0f * s;
		outAngles[3] = 70.0f * s;
		outAngles[4] = -70.0f * s;
		outAngles[5] = 105.0f * s;
		outAngles[6] = -105.0f * s;
	}
}

inline float ScalePushHoldRange(float baseRange, float minBuildingDist, const VehicleDoctrineProfile& doc)
{
	if (doc.role == VehicleRole::NEUTRAL)
		return baseRange;
	return ClampFloat(baseRange * doc.standoffRangeScale, minBuildingDist, 1950.0f);
}

} // namespace EmpiresSquadDoctrine

#endif // BOT_EMPIRES_SQUAD_DOCTRINE_H
