// Priority tiers for engineer work (TODO 9.2): one ladder for build orders and side jobs instead of
// single exceptions (the former "vehicle factory before the refinery wall" rule). A higher tier (lower
// number) preempts a running job of a lower tier; equal or higher running work is not interrupted.
//   Tier 0  emergency: save the CV, BASE_ALERT, enemy APC at the base
//   Tier 1  core infrastructure: refinery, radar, vehicle factory, the first barracks, research
//   Tier 2  front stability: forward barracks, repair pad, armory, vehicle purchase/repair, damaged core
//   Tier 3  active map play: push/hold sectors, flags, enemy buildings, map ramps and bridges
//   Tier 4  comfort: walls, cameras, extra turrets, turret upgrades, spare ammo crates
// SDK-free (unit test: scripts/run_priority_tests.sh).
#ifndef BOT_EMPIRES_PRIORITY_H
#define BOT_EMPIRES_PRIORITY_H

#include <cmath>
#include <cstring>

namespace EmpiresPriority
{
enum Tier
{
	TIER_EMERGENCY = 0,
	TIER_CORE = 1,
	TIER_FRONT = 2,
	TIER_MAP = 3,
	TIER_COMFORT = 4,
	TIER_IDLE = 5 // no job: takes anything
};

inline const char* TierName(int tier)
{
	switch (tier)
	{
	case TIER_EMERGENCY: return "emergency";
	case TIER_CORE: return "core";
	case TIER_FRONT: return "front";
	case TIER_MAP: return "map";
	case TIER_COMFORT: return "comfort";
	default: return "idle";
	}
}

// Tier of building work on `className`. firstBarracks: the team has no finished barracks (else a new
// barracks is a forward barracks). damagedFinished: repair of a finished building, not construction.
inline int BuildingTier(const char* className, bool firstBarracks, bool damagedFinished)
{
	if (className == nullptr)
		return TIER_MAP;
	if (std::strncmp(className, "emp_eng_map_", 12) == 0)
		return TIER_MAP; // map ramps, bridges, barricades
	if (std::strstr(className, "turret") != nullptr || std::strstr(className, "_eng") != nullptr)
		return TIER_COMFORT; // turrets and engineer deployables (walls, cameras, small radar)
	if (std::strncmp(className, "emp_building_", 13) != 0)
		return TIER_MAP;
	const bool core = std::strstr(className, "refinery") != nullptr || std::strstr(className, "radar") != nullptr ||
		std::strstr(className, "vehiclefactory") != nullptr;
	const bool barracks = std::strstr(className, "barracks") != nullptr;
	if (damagedFinished)
		return core || barracks ? TIER_FRONT : TIER_MAP;
	if (core || (barracks && firstBarracks))
		return TIER_CORE;
	return TIER_FRONT; // forward barracks, repair pad, armory
}

// The running job of an engineer, as far as preemption is concerned.
struct Job
{
	int tier = TIER_IDLE;
	bool interruptible = true; // false: seconds from done (placement action, ammo crate, claimed repair)
};

inline bool Preempts(int incomingTier, const Job& running)
{
	return running.tier == TIER_IDLE || (running.interruptible && incomingTier < running.tier);
}

// Order of candidates for an order of `tier`: idle engineers first, then the lowest-priority job,
// distance last. Returns true when a should come before b.
inline bool BetterCandidate(const Job& a, float distanceA, const Job& b, float distanceB)
{
	if (a.tier != b.tier)
		return a.tier > b.tier;
	return distanceA < distanceB;
}

// Like a human team: the engineer next to the building drops his lower job instead of an idle one
// walking across the map (Canyon 20261129-120448: refinery 515 went to an idle engineer 9584 HU away
// while another built walls beside it). Each job step above idle costs `slackPerTier` HU of walk.
// slackPerTier <= 0 keeps BetterCandidate. Strict weak order (one score per candidate).
inline float CandidateScore(const Job& job, float distance, float slackPerTier)
{
	return distance + static_cast<float>(TIER_IDLE - job.tier) * slackPerTier;
}

inline bool BetterCandidateNear(const Job& a, float distanceA, const Job& b, float distanceB, float slackPerTier)
{
	if (slackPerTier <= 0.0f)
		return BetterCandidate(a, distanceA, b, distanceB);
	const float sa = CandidateScore(a, distanceA, slackPerTier);
	const float sb = CandidateScore(b, distanceB, slackPerTier);
	if (sa != sb)
		return sa < sb;
	return a.tier > b.tier;
}

// Escalation of an order the commander could not get accepted (R1/R2 in MATCH_FLOW.md). Tier 1/2
// orders are never given up: after kRetryTries refused tries the counter restarts after kRetryPause and
// the order may also go to the commander himself. Lower tiers are given up after kRetryTries.
constexpr int kRetryTries = 6;
constexpr float kRetryPause = 20.0f;
constexpr float kNoProgressSeconds = 30.0f; // accepted but no health gain: hand it to another engineer

inline bool NeverGiveUp(int tier)
{
	return tier <= TIER_FRONT;
}

// Wave 2: explicit human commander orders (Move=1, Attack Location=2, Attack Target=3, Guard=4,
// Cancel=0) strictly override TeamDirector, auto-building, crate/camera/turret detours,
// skirmish_pause_order and grenadier_rpg_vehicle_priority (like EngiBots).
constexpr int kOrderCancel = 0;
constexpr int kOrderMove = 1;
constexpr int kOrderAttackLocation = 2;
constexpr int kOrderAttackTarget = 3;
constexpr int kOrderGuard = 4;

constexpr float kMoveAnchorMinSeconds = 25.0f;
constexpr float kMoveAnchorMaxSeconds = 30.0f;
constexpr float kMoveAnchorRadius = 450.0f;
constexpr float kGuardLeashRadius = 500.0f;

// Wave 4: Differentiated Guard / human-follow leash by target type.
// Buildings/fixed ground keep the ~500 HU area leash, while guarding a human on foot
// ("Guard on Self") or following a human squadleader stays responsive (re-close > 240 HU,
// offset formation at 140-210 HU without blocking) and vehicles keep a safe 350-420 HU margin.
enum class GuardTargetKind
{
	BUILDING_OR_LOCATION = 0,
	HUMAN_INFANTRY = 1,
	VEHICLE = 2
};

struct GuardLeashProfile
{
	float followTriggerDist;
	float combatLeashRadius;
	float repathDist;
	float formationMinDist;
	float formationMaxDist;
	float personalSpaceMinDist;
};

inline GuardLeashProfile LeashProfileForGuardTarget(GuardTargetKind kind)
{
	switch (kind)
	{
	case GuardTargetKind::HUMAN_INFANTRY:
		return { 240.0f, 260.0f, 110.0f, 140.0f, 210.0f, 95.0f };
	case GuardTargetKind::VEHICLE:
		return { 400.0f, 420.0f, 150.0f, 350.0f, 420.0f, 260.0f };
	case GuardTargetKind::BUILDING_OR_LOCATION:
	default:
		return { kGuardLeashRadius, kGuardLeashRadius, 150.0f, 0.0f, 0.0f, 0.0f };
	}
}

// Compute a deterministic offset behind and beside a guarded/followed human or vehicle so
// bots never crowd directly in front of the player or under vehicle wheels.
inline void ComputeGuardFollowOffset(GuardTargetKind kind, int slotIndex, float& outBack, float& outSide)
{
	if (kind == GuardTargetKind::BUILDING_OR_LOCATION)
	{
		outBack = 0.0f;
		outSide = 0.0f;
		return;
	}
	const int slot = slotIndex > 0 ? ((slotIndex - 1) & 3) : 0; // 0..3
	const float sideSign = (slot % 2 == 0) ? -1.0f : 1.0f;
	const int row = slot / 2; // 0 or 1
	if (kind == GuardTargetKind::HUMAN_INFANTRY)
	{
		// Row 0: hypot(115, 115) = 162.6 HU; Row 1: hypot(155, 130) = 202.3 HU (inside 140..210 HU).
		outBack = row == 0 ? 115.0f : 155.0f;
		outSide = sideSign * (row == 0 ? 115.0f : 130.0f);
		return;
	}
	// VEHICLE: Row 0: hypot(270, 260) = 374.8 HU; Row 1: hypot(310, 280) = 417.7 HU (inside 350..420 HU).
	outBack = row == 0 ? 270.0f : 310.0f;
	outSide = sideSign * (row == 0 ? 260.0f : 280.0f);
}

inline bool IsValidActiveOrderType(int commandType)
{
	return commandType >= kOrderMove && commandType <= kOrderGuard;
}

inline bool IsStrictHumanOrder(bool strictCvar, int commandType, bool orderIsBotsOwn, bool syntheticMove = false,
	bool fromSquadLeader = false)
{
	if (!strictCvar)
		return false;
	if (syntheticMove)
		return true;
	if (!IsValidActiveOrderType(commandType))
		return false;
	// Explicit squadleader orders (CEmpPlayer::GiveSquadOrder sets +0x152d = 1) always come from
	// a human squadleader (bots never invoke GiveSquadOrder) and always take strict priority.
	if (fromSquadLeader)
		return true;
	return !orderIsBotsOwn;
}

inline bool HumanOrderSuppressesSideTasks(bool strictHumanOrder)
{
	return strictHumanOrder;
}

// Strict human Move/Guard orders must abort autonomous wreck/wall deconstruction, while
// Attack-Target / Attack-Location orders intentionally execute wall/structure/carcass
// deconstruction via getTasks() -> handleEmpiresWallDeconstruct() / tickEngibotRecycleOrder().
inline bool HumanOrderAllowsDeconstruct(bool strictHumanOrder, int commandType)
{
	if (!strictHumanOrder)
		return true;
	return commandType == kOrderAttackTarget || commandType == kOrderAttackLocation;
}

// Move-Order marches directly without stopping for ranged firefights (fires on the move instead).
// Guard/Attack orders also march directly until arriving inside the leash/anchor radius.
inline bool HumanOrderAllowsSkirmishPause(bool strictHumanOrder, int commandType, bool insideAnchorOrLeash)
{
	if (!strictHumanOrder)
		return true;
	if (commandType == kOrderMove)
		return insideAnchorOrLeash;
	if (commandType == kOrderGuard)
		return insideAnchorOrLeash;
	if (commandType == kOrderAttackLocation || commandType == kOrderAttackTarget)
		return insideAnchorOrLeash;
	return true;
}

inline bool HumanOrderAllowsRpgVehicleInterrupt(bool strictHumanOrder, int commandType, int orderTargetEnt,
	int vehicleEnt)
{
	if (!strictHumanOrder)
		return true;
	return commandType == kOrderAttackTarget && orderTargetEnt > 0 && orderTargetEnt == vehicleEnt;
}

// Guard leash: infantry never chases enemies beyond the ~500 HU leash around the guarded target/location.
inline bool ShouldGuardLeashBlockChase(bool guardActive, float botDistToAnchor, float enemyDistToAnchor,
	float leashRadius = kGuardLeashRadius)
{
	if (!guardActive)
		return false;
	return botDistToAnchor > leashRadius || enemyDistToAnchor > leashRadius;
}

// Attack-Order & Wall-Breach class discipline:
// Riflemen (1) and Scouts (0) NEVER fire bullets at buildings or walls; they screen against enemy infantry.
// Grenadiers (2) use RPG/Mortar/Mine, Engineers (3) use Seismic/Deconstruct, and vehicles use weapons.
inline bool CanClassBreakStructure(int classId, bool inVehicle)
{
	if (inVehicle)
		return true;
	return classId == 2 || classId == 3;
}

// Wave 4: Empires infantry sprint decision (CGameMovement::Sprint 0x3f1940, sv_maxspeed = 368).
// Binary conditions: IN_SPEED (0x20000), mv->m_flForwardMove != 0, absvel > 10 HU/s, water <= 2,
// FL_ONGROUND, stamina > 0.01 (start requires >= 7.5). Walking scales by 215/368, sprinting by 320/368.
constexpr float kEmpiresInfantryMaxSpeed = 368.0f;
constexpr float kSprintStartStamina = 60.0f;
constexpr float kSprintStopStamina = 25.0f;
constexpr float kSprintForcedStartStamina = 15.0f;
constexpr float kSprintForcedStopStamina = 8.0f; // safely above the 7.5 restart threshold in server_srv.so
constexpr float kSprintHumanCatchupDist = 450.0f;

struct InfantrySprintInput
{
	bool enabled = false;
	bool currentlySprinting = false;
	bool forced = false;                // e.g. Scout Stun closing on a moving vehicle
	bool coverRelocationSprint = false; // Etappe B1 (3/3): engineer sprinting to building cover under fire
	bool catchingUpToHuman = false;     // following human SL or guarding moving human player
	bool enemyInView = false;
	bool recentEnemy = false;
	bool combatBlocking = false;        // firing, aiming/iron-sighting, reloading, or ducking
	bool movingForward = false;         // forwardmove > 50 and absSpeed > 15 (or m_vVelocity > 60)
	float stamina = 0.0f;
	float goalDist = 0.0f;
	float minWalkDist = 1200.0f;
};

inline bool DecideInfantrySprint(const InfantrySprintInput& in)
{
	if (!in.enabled || !in.movingForward || in.combatBlocking)
		return false;
	if (in.enemyInView && !in.coverRelocationSprint)
		return false;
	const bool urgent = in.forced || in.coverRelocationSprint;
	const bool wantDistance = urgent ||
		(!in.recentEnemy && in.goalDist > in.minWalkDist) ||
		(!in.recentEnemy && in.catchingUpToHuman && in.goalDist > kSprintHumanCatchupDist);
	if (!wantDistance)
		return false;
	const float startAt = urgent ? kSprintForcedStartStamina : kSprintStartStamina;
	const float stopAt = urgent ? kSprintForcedStopStamina : kSprintStopStamina;
	return in.currentlySprinting ? (in.stamina > stopAt) : (in.stamina >= startAt);
}
} // namespace EmpiresPriority

#endif
