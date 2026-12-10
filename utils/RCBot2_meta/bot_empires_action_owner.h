// Central action ownership, capabilities, button masking, and conflict/clobber diagnostics
// for CBotEmpires (Etappe 2: active ownership/capability arbitration + smoke-detector diagnostics).
// SDK-free (unit test: scripts/run_action_owner_tests.sh).
#ifndef BOT_EMPIRES_ACTION_OWNER_H
#define BOT_EMPIRES_ACTION_OWNER_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Standard Source Engine IN_* button bits (mirrors hl2sdk in_buttons.h; verified via
// static_assert in bot_empires.cpp).
namespace EmpiresActionButtons
{
constexpr unsigned kAttack    = (1u << 0);
constexpr unsigned kJump      = (1u << 1);
constexpr unsigned kDuck      = (1u << 2);
constexpr unsigned kForward   = (1u << 3);
constexpr unsigned kBack      = (1u << 4);
constexpr unsigned kUse       = (1u << 5);
constexpr unsigned kMoveLeft  = (1u << 9);
constexpr unsigned kMoveRight = (1u << 10);
constexpr unsigned kAttack2   = (1u << 11);
constexpr unsigned kReload    = (1u << 13);
constexpr unsigned kSpeed     = (1u << 17);
constexpr unsigned kWalk      = (1u << 18);
constexpr unsigned kZoom      = (1u << 19);

constexpr unsigned kLadderMove = kForward | kBack | kMoveLeft | kMoveRight;
constexpr unsigned kFootMove   = kLadderMove | kJump | kDuck | kSpeed | kWalk;
constexpr unsigned kFootFire   = kAttack | kAttack2 | kReload | kZoom;
constexpr unsigned kAllTracked = kFootMove | kFootFire | kUse;
} // namespace EmpiresActionButtons

enum class EmpiresActionOwner : unsigned
{
	NONE = 0,
	PREGAME_FREEZE = 1,
	VEHICLE = 2,
	COMMANDER_CV_ENTRY = 3,
	LAWLIET_RUSH = 4,
	BARRACKS_REPAIR = 5,
	MORTAR_OR_GUIDED_RPG = 6,
	BUILD_ASSIGNMENT = 7,
	ENGINEER_REPAIR = 8,
	DEPLOYABLE_PLACE = 9,
	AMMO_CRATE_PLACE = 10,
	HEAL_REVIVE = 11,
	WRECK_DECONSTRUCT = 12,
	TURRET_REFINERY = 13,
	OBJECTIVE_ATTACK = 14,
	SQUAD_SPATIAL_MOVE = 15,
	COMMANDER_MOVE = 16,
	COVER = 17,
	SKIRMISH_COMBAT = 18,
	MEDIC_SEEK_WAIT = 19,
	COUNT = 20
};

struct EmpiresActionCapabilities
{
	bool ownsMovement = false;
	bool allowsFootWeapons = true;
	bool requiresPrecisionPitch = false;
	unsigned allowedButtonsMask = EmpiresActionButtons::kAllTracked;
	unsigned blockedButtonsMask = 0u;
	int priorityRank = 100; // lower number = higher priority
	bool preserveKitOnWalk = false; // keep engineer kit equipped on short in-progress kit steps (e.g. wall chain)
};

namespace EmpiresActionArbitration
{
inline constexpr std::uint32_t OwnerBit(EmpiresActionOwner owner)
{
	const unsigned idx = static_cast<unsigned>(owner);
	return (idx > 0u && idx < static_cast<unsigned>(EmpiresActionOwner::COUNT)) ? (1u << idx) : 0u;
}

inline const char* OwnerName(EmpiresActionOwner owner)
{
	switch (owner)
	{
	case EmpiresActionOwner::NONE:                 return "none";
	case EmpiresActionOwner::PREGAME_FREEZE:       return "pregame_freeze";
	case EmpiresActionOwner::VEHICLE:              return "vehicle";
	case EmpiresActionOwner::COMMANDER_CV_ENTRY:   return "commander_cv_entry";
	case EmpiresActionOwner::LAWLIET_RUSH:         return "lawliet_rush";
	case EmpiresActionOwner::BARRACKS_REPAIR:      return "barracks_repair";
	case EmpiresActionOwner::MORTAR_OR_GUIDED_RPG: return "mortar_or_guided_rpg";
	case EmpiresActionOwner::BUILD_ASSIGNMENT:     return "build_assignment";
	case EmpiresActionOwner::ENGINEER_REPAIR:      return "engineer_repair";
	case EmpiresActionOwner::DEPLOYABLE_PLACE:     return "deployable_place";
	case EmpiresActionOwner::AMMO_CRATE_PLACE:     return "ammo_crate_place";
	case EmpiresActionOwner::HEAL_REVIVE:          return "heal_revive";
	case EmpiresActionOwner::WRECK_DECONSTRUCT:    return "wreck_deconstruct";
	case EmpiresActionOwner::TURRET_REFINERY:      return "turret_refinery";
	case EmpiresActionOwner::OBJECTIVE_ATTACK:     return "objective_attack";
	case EmpiresActionOwner::SQUAD_SPATIAL_MOVE:   return "squad_spatial_move";
	case EmpiresActionOwner::COMMANDER_MOVE:       return "commander_move";
	case EmpiresActionOwner::COVER:                return "cover";
	case EmpiresActionOwner::SKIRMISH_COMBAT:      return "skirmish_combat";
	case EmpiresActionOwner::MEDIC_SEEK_WAIT:      return "medic_seek_wait";
	default:                                       return "unknown";
	}
}

// Static baseline capability profile per exclusive mode.
inline EmpiresActionCapabilities CapabilitiesFor(EmpiresActionOwner owner)
{
	using namespace EmpiresActionButtons;
	switch (owner)
	{
	case EmpiresActionOwner::PREGAME_FREEZE:
		return { true, false, false, 0u, kAllTracked, 0 };
	case EmpiresActionOwner::VEHICLE:
		return { true, false, false, kAllTracked, 0u, 10 };
	case EmpiresActionOwner::COMMANDER_CV_ENTRY:
		return { true, false, false, kUse | kDuck, kFootFire | kJump | kForward | kBack, 15 };
	case EmpiresActionOwner::LAWLIET_RUSH:
		return { true, false, false, kAllTracked, 0u, 20 };
	case EmpiresActionOwner::BARRACKS_REPAIR:
		return { true, false, true, kAttack | kDuck, kAttack2 | kReload | kZoom | kSpeed | kWalk | kJump, 25 };
	case EmpiresActionOwner::MORTAR_OR_GUIDED_RPG:
		return { true, false, true, kAttack | kDuck | kReload, kLadderMove | kJump | kUse | kSpeed | kWalk | kAttack2, 30 };
	case EmpiresActionOwner::BUILD_ASSIGNMENT:
		return { true, false, true, kFootMove | kAttack | kAttack2 | kUse, kReload | kZoom, 35 };
	case EmpiresActionOwner::ENGINEER_REPAIR:
		return { true, false, true, kFootMove | kAttack | kAttack2, kReload | kZoom, 40 };
	case EmpiresActionOwner::DEPLOYABLE_PLACE:
		return { true, false, true, kFootMove | kAttack | kAttack2, kReload | kZoom, 45 };
	case EmpiresActionOwner::AMMO_CRATE_PLACE:
		return { true, false, true, kFootMove | kAttack | kAttack2 | kUse, kReload | kZoom, 50 };
	case EmpiresActionOwner::HEAL_REVIVE:
		return { true, false, true, kFootMove | kAttack | kAttack2, kReload | kZoom, 55 };
	case EmpiresActionOwner::WRECK_DECONSTRUCT:
		return { true, false, true, kFootMove | kAttack | kAttack2, kReload | kZoom, 60 };
	case EmpiresActionOwner::TURRET_REFINERY:
		return { true, false, true, kFootMove | kAttack | kAttack2, kReload | kZoom, 65 };
	case EmpiresActionOwner::OBJECTIVE_ATTACK:
		return { true, false, true, kFootMove | kAttack | kAttack2 | kUse, kZoom, 70 };
	case EmpiresActionOwner::SQUAD_SPATIAL_MOVE:
		return { true, true, false, kAllTracked, 0u, 72 };
	case EmpiresActionOwner::COMMANDER_MOVE:
		return { true, true, false, kJump | kDuck | kSpeed | kFootFire | kUse, kWalk, 75 };
	case EmpiresActionOwner::COVER:
		return { true, true, false, kAllTracked, 0u, 80 };
	case EmpiresActionOwner::SKIRMISH_COMBAT:
		return { true, true, false, kAllTracked, 0u, 85 };
	case EmpiresActionOwner::MEDIC_SEEK_WAIT:
		return { true, true, false, kAllTracked, 0u, 90 };
	case EmpiresActionOwner::NONE:
	default:
		return { false, true, false, kAllTracked, 0u, 100 };
	}
}

// Compact read-only snapshot of CBotEmpires state for one tick.
struct StateSnapshot
{
	bool alive = true;
	bool pregameFreeze = false;
	bool onLadder = false;
	bool inVehicle = false;
	bool enemyVisible = false;
	bool combatEngaged = false;
	bool orderMoveFireEnabled = true;

	// Vehicle / Commander / Lawliet
	bool vehicleOwnsBot = false;
	bool vehicleCommanderCV = false;
	bool vehicleWalking = false; // GOTO_FACTORY / APPROACH / WAIT_SPAWN on foot
	bool vehicleRepairAssist = false;
	int commanderEntryStage = 0; // 0 none, 1 approach, 2 use, 3 wait, 4 seated
	bool lawlietActive = false;

	// Engineer & special actions
	bool barracksRepairActive = false;
	int buildAssignStage = 0; // 0 none, 1 walking, >= 2 working on-site
	bool buildAssignCoverSprint = false; // Etappe B1 (3/3): sprinting into barracks interior / leeward cover
	bool engineerRepairActionActive = false;
	int deployStage = 0; // 0 none, 1 walking, >= 2 placing
	bool deployWallChainActive = false; // walls (item 6) walking to next chain point with start point stored in kit
	bool engineerBuildActionActive = false;
	int ammoCrateStage = 0; // 0 none, 1-2 approach, >= 3 placing
	bool engineerResupplyActionActive = false;
	bool reviveActive = false;
	bool reviveKitWork = false; // standing beside ragdoll deploying/firing engineer kit
	bool healActive = false;
	bool healAttacking = false;
	bool wreckClearAttacking = false;
	bool deconstructAttacking = false;
	bool turretRefineryActive = false;
	bool turretRefineryPlacingOrUpgrading = false; // build armed, turret finish wait, or upgrade aim

	// Heavy / special weapons & building attack
	bool mortarActionActive = false;
	bool turretRocketActive = false;
	bool rpgGuideActive = false;
	bool infantryGrenadeActive = false;
	bool mineActionActive = false;
	bool scoutBinocularActive = false;
	int buildingActionMode = 0; // 1 sticky/stun, 2 sabotage, 3 stun-approach

	// Tactical foot modes
	bool squadSpatialMoveActive = false;
	bool commanderMoveActive = false;
	bool coverScheduleActive = false;
	int skirmishPhase = 0;
	bool healPatientWaiting = false;
	bool seekMedicActive = false;
	bool seekMedicArrived = false;
	bool useBuildActive = false;
};

struct EvaluationResult
{
	EmpiresActionOwner owner = EmpiresActionOwner::NONE;
	EmpiresActionOwner secondaryOwner = EmpiresActionOwner::NONE;
	EmpiresActionCapabilities capabilities;
	std::uint32_t activeMask = 0u;
	int activeCount = 0;
	bool hasConflict = false;
	bool footCombatOverlayActive = false;
};

// 66-Hz aim/trigger weapon overlays executed in beforePlayerCommand() (guided RPG flight,
// Rifleman HE grenade lob) that ride cleanly on top of foot movement/combat modes
// (commander_move, cover, skirmish) without competing for locomotion ownership.
inline bool HasFootCombatOverlay(const StateSnapshot& snap)
{
	return snap.rpgGuideActive || snap.infantryGrenadeActive;
}

// Stationary special-weapon state machines (mortar, turret/vehicle RPG lock, mine,
// scout binoculars) own locomotion and cannot coexist with foot movement/cover modes.
inline bool HasStationarySpecialWeapon(const StateSnapshot& snap)
{
	return snap.mortarActionActive || snap.turretRocketActive ||
		snap.mineActionActive || snap.scoutBinocularActive;
}

// Exclusive foot-movement/combat modes on top of which 66-Hz weapon overlays
// (guided RPG flight, Rifleman HE grenade lob) ride cleanly without conflict.
inline bool AllowsFootCombatOverlay(EmpiresActionOwner owner)
{
	return owner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG ||
		owner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE ||
		owner == EmpiresActionOwner::COMMANDER_MOVE ||
		owner == EmpiresActionOwner::COVER ||
		owner == EmpiresActionOwner::SKIRMISH_COMBAT ||
		owner == EmpiresActionOwner::MEDIC_SEEK_WAIT;
}

inline bool IsSeatedOrFrozen(EmpiresActionOwner owner, const StateSnapshot& snap)
{
	return owner == EmpiresActionOwner::PREGAME_FREEZE ||
		(owner == EmpiresActionOwner::VEHICLE && snap.inVehicle) ||
		(owner == EmpiresActionOwner::COMMANDER_CV_ENTRY && snap.commanderEntryStage >= 2);
}

// Refine static capabilities with dynamic sub-stage & ladder safety context.
inline EmpiresActionCapabilities EffectiveCapabilities(EmpiresActionOwner owner, const StateSnapshot& snap)
{
	using namespace EmpiresActionButtons;
	EmpiresActionCapabilities caps = CapabilitiesFor(owner);

	switch (owner)
	{
	case EmpiresActionOwner::COMMANDER_MOVE:
		if (!snap.orderMoveFireEnabled)
		{
			caps.allowsFootWeapons = false;
			caps.allowedButtonsMask &= ~kFootFire;
			caps.blockedButtonsMask |= kFootFire;
		}
		break;
	case EmpiresActionOwner::COMMANDER_CV_ENTRY:
		if (snap.commanderEntryStage == 1)
		{
			// Stage 1 walks to the CV on foot; jump and movement are needed.
			caps.allowedButtonsMask |= kFootMove | kUse;
			caps.blockedButtonsMask &= ~(kJump | kForward | kBack);
		}
		break;
	case EmpiresActionOwner::BUILD_ASSIGNMENT:
		if (snap.buildAssignCoverSprint && snap.buildAssignStage == 1 && !snap.engineerRepairActionActive)
		{
			// Etappe B1 (3/3): Under-fire cover relocation sprint to a verified barracks interior
			// or leeward building backside. Legitimizes kSpeed and suppresses foot weapons so
			// IN_SPEED runs cleanly with 0 owner-conflicts and 0 cmd-clobbers.
			caps.allowsFootWeapons = false;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask = kFootMove | kUse;
			caps.blockedButtonsMask = kFootFire | kZoom;
		}
		else if (snap.buildAssignStage == 1 && !snap.engineerRepairActionActive)
		{
			// Walking to the build site: holster kit, return fire normally, no close pitch lock.
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
		}
		else if (snap.buildAssignStage >= 2 && snap.engineerRepairActionActive)
		{
			// Stationary on-site/sheltered kit repair: sprint ends cleanly once arrived.
			caps.allowedButtonsMask &= ~kSpeed;
			caps.blockedButtonsMask |= kSpeed;
		}
		break;
	case EmpiresActionOwner::DEPLOYABLE_PLACE:
		if (snap.deployStage == 1 && !snap.engineerBuildActionActive)
		{
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
			if (snap.deployWallChainActive)
				caps.preserveKitOnWalk = true;
		}
		break;
	case EmpiresActionOwner::AMMO_CRATE_PLACE:
		if (snap.ammoCrateStage == 1 && !snap.engineerResupplyActionActive)
		{
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
		}
		else if (snap.ammoCrateStage >= 2 && snap.ammoCrateStage <= 4 && !snap.engineerResupplyActionActive)
		{
			// Stationary kit selection, ground aim, and placement: hold kit (allowsFootWeapons=false)
			// and suppress sprint so IN_SPEED never clobbers placement ticks.
			caps.allowedButtonsMask &= ~kSpeed;
			caps.blockedButtonsMask |= kSpeed;
		}
		else if (snap.ammoCrateStage == 5 && !snap.engineerResupplyActionActive)
		{
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
		}
		break;
	case EmpiresActionOwner::HEAL_REVIVE:
		caps.preserveKitOnWalk = true;
		if (!snap.healAttacking && !snap.reviveKitWork)
		{
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
		}
		else if (snap.reviveKitWork)
		{
			// Standing beside the ragdoll deploying/firing the engineer kit:
			// keep the kit selected (allowsFootWeapons=false) and suppress sprint cleanly.
			caps.allowedButtonsMask &= ~kSpeed;
			caps.blockedButtonsMask |= kSpeed;
		}
		break;
	case EmpiresActionOwner::TURRET_REFINERY:
		if (!snap.turretRefineryPlacingOrUpgrading &&
			!snap.engineerBuildActionActive && !snap.engineerRepairActionActive)
		{
			// Walking to a refinery before placing: holster kit and fight normally on foot.
			caps.allowsFootWeapons = true;
			caps.requiresPrecisionPitch = false;
			caps.allowedButtonsMask |= kFootFire;
			caps.blockedButtonsMask &= ~kFootFire;
		}
		break;
	case EmpiresActionOwner::VEHICLE:
		if (!snap.inVehicle && snap.vehicleRepairAssist)
			caps.requiresPrecisionPitch = true;
		else if (!snap.inVehicle && snap.vehicleWalking)
			caps.allowsFootWeapons = true;
		break;
	case EmpiresActionOwner::MEDIC_SEEK_WAIT:
		if (snap.healPatientWaiting || snap.seekMedicArrived)
		{
			// Holding position for a nearby medic: keep firearms/self-defense active, suppress sprint.
			caps.allowedButtonsMask &= ~kSpeed;
			caps.blockedButtonsMask |= kSpeed;
		}
		break;
	default:
		break;
	}

	// Ladder safety: on a ladder, CGameMovement::LadderMove climbs from IN_FORWARD/BACK/MOVELEFT/MOVERIGHT
	// only. Never silently strip ladder buttons for any active foot mode.
	const bool seatedOrFrozen = IsSeatedOrFrozen(owner, snap);
	// 66-Hz foot-combat overlays (guided RPG, Rifleman HE grenade lob) claim vertical pitch
	// authority and primary fire in beforePlayerCommand() while yielding generic 33-Hz foot
	// weapon handling so handleWeapons()/handleEmpiresFootCombat() cannot steal the weapon or
	// release IN_ATTACK mid-throw/mid-flight.
	if (snap.alive && HasFootCombatOverlay(snap) && !seatedOrFrozen)
	{
		caps.allowsFootWeapons = false;
		caps.requiresPrecisionPitch = true;
		caps.allowedButtonsMask |= kAttack;
		caps.blockedButtonsMask &= ~kAttack;
	}
	if (snap.onLadder && !seatedOrFrozen)
	{
		caps.allowedButtonsMask |= kLadderMove;
		caps.blockedButtonsMask &= ~kLadderMove;
	}

	return caps;
}

// Pure evaluation: determines the winning owner and checks for multi-owner conflicts.
// Intentional parent-child tool chains (e.g. BARRACKS_REPAIR/BUILD_ASSIGNMENT/TURRET_REFINERY
// driving the low-level engineer repair/build pulse, or Commander driving the CV) are collapsed
// into their parent owner so only genuine competing modes trigger conflicts.
inline EvaluationResult Evaluate(const StateSnapshot& snap)
{
	EvaluationResult res;
	if (!snap.alive)
	{
		res.owner = EmpiresActionOwner::NONE;
		res.capabilities = EffectiveCapabilities(res.owner, snap);
		return res;
	}

	if (snap.pregameFreeze)
	{
		res.owner = EmpiresActionOwner::PREGAME_FREEZE;
		res.activeMask = OwnerBit(EmpiresActionOwner::PREGAME_FREEZE);
		res.activeCount = 1;
		res.capabilities = EffectiveCapabilities(res.owner, snap);
		return res;
	}

	std::uint32_t mask = 0u;

	if (snap.vehicleOwnsBot)
		mask |= OwnerBit(EmpiresActionOwner::VEHICLE);

	// When the seated commander drives the CV (m_vehicle.commanderCV), m_iCommanderEntryStage
	// intentionally stays at 4 while m_vehicle drives. Treat that as unified VEHICLE ownership.
	if (snap.commanderEntryStage > 0 && !(snap.vehicleOwnsBot && snap.vehicleCommanderCV))
		mask |= OwnerBit(EmpiresActionOwner::COMMANDER_CV_ENTRY);

	if (snap.lawlietActive)
		mask |= OwnerBit(EmpiresActionOwner::LAWLIET_RUSH);

	if (snap.barracksRepairActive)
		mask |= OwnerBit(EmpiresActionOwner::BARRACKS_REPAIR);

	// Guided RPG flight (m_flRpgGuideUntil) and Rifleman HE grenade lob (m_infantryGrenade)
	// are 66-Hz aim/trigger overlays applied in beforePlayerCommand() that ride cleanly on
	// top of foot movement modes (squad_spatial_move, commander_move, cover, skirmish,
	// medic_seek_wait) when no stationary special-weapon state machine is active.
	const bool stationarySpecialWeapon = HasStationarySpecialWeapon(snap);
	const bool footMoveOverlayOk = snap.squadSpatialMoveActive || snap.commanderMoveActive ||
		snap.coverScheduleActive || snap.skirmishPhase != 0 ||
		snap.healPatientWaiting || snap.seekMedicActive;
	const bool specialWeaponActive = stationarySpecialWeapon ||
		(HasFootCombatOverlay(snap) && !footMoveOverlayOk);
	if (specialWeaponActive)
		mask |= OwnerBit(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG);

	// Long-walk hurt cover (stage 1, > 450 HU from build site, not sprinting to building shelter)
	// intentionally pauses tickEmpiresBuildAssignment() while SCHED_GOOD_HIDE_SPOT runs; on-site
	// build work (stage >= 2) and active cover-sprint relocation must never overlap with cover.
	if (snap.buildAssignStage > 0 &&
		!(snap.buildAssignStage == 1 && !snap.buildAssignCoverSprint && snap.coverScheduleActive))
		mask |= OwnerBit(EmpiresActionOwner::BUILD_ASSIGNMENT);

	if (snap.turretRefineryActive)
		mask |= OwnerBit(EmpiresActionOwner::TURRET_REFINERY);

	// Standalone engineer repair action: only counts as its own owner when not driven as the
	// child welding pulse of barracks repair, build assignment, turret build, deployable build-up,
	// or vehicle repair assist.
	const bool repairHasParent = snap.barracksRepairActive || snap.buildAssignStage > 0 ||
		snap.turretRefineryActive || snap.deployStage > 0 || snap.vehicleRepairAssist;
	if (snap.engineerRepairActionActive && !repairHasParent)
		mask |= OwnerBit(EmpiresActionOwner::ENGINEER_REPAIR);

	// Deployable placement: turret refinery intentionally uses requestEmpiresEngineerBuildOnce().
	const bool standaloneBuildAction = snap.engineerBuildActionActive && !snap.turretRefineryActive;
	if (snap.deployStage > 0 || standaloneBuildAction)
		mask |= OwnerBit(EmpiresActionOwner::DEPLOYABLE_PLACE);

	if (snap.ammoCrateStage > 0 || snap.engineerResupplyActionActive)
		mask |= OwnerBit(EmpiresActionOwner::AMMO_CRATE_PLACE);

	if (snap.reviveActive || snap.healActive || snap.healAttacking)
		mask |= OwnerBit(EmpiresActionOwner::HEAL_REVIVE);

	if (snap.wreckClearAttacking || snap.deconstructAttacking)
		mask |= OwnerBit(EmpiresActionOwner::WRECK_DECONSTRUCT);

	if (snap.buildingActionMode != 0)
		mask |= OwnerBit(EmpiresActionOwner::OBJECTIVE_ATTACK);

	if (snap.squadSpatialMoveActive)
		mask |= OwnerBit(EmpiresActionOwner::SQUAD_SPATIAL_MOVE);

	if (snap.commanderMoveActive)
		mask |= OwnerBit(EmpiresActionOwner::COMMANDER_MOVE);

	if (snap.coverScheduleActive)
		mask |= OwnerBit(EmpiresActionOwner::COVER);

	if (snap.skirmishPhase != 0)
		mask |= OwnerBit(EmpiresActionOwner::SKIRMISH_COMBAT);

	// seekMedicActive intentionally stays open while healPatientWaiting holds the arrived
	// patient until HP >= 85%; unify both sub-stages under MEDIC_SEEK_WAIT.
	if (snap.healPatientWaiting || snap.seekMedicActive)
		mask |= OwnerBit(EmpiresActionOwner::MEDIC_SEEK_WAIT);

	res.activeMask = mask;

	// Deterministically select primary & secondary owners by priorityRank (lower = higher priority).
	int bestRank = 1000;
	int secondRank = 1000;
	for (unsigned idx = 1u; idx < static_cast<unsigned>(EmpiresActionOwner::COUNT); ++idx)
	{
		if ((mask & (1u << idx)) == 0u)
			continue;
		++res.activeCount;
		const EmpiresActionOwner candidate = static_cast<EmpiresActionOwner>(idx);
		const int rank = CapabilitiesFor(candidate).priorityRank;
		if (rank < bestRank)
		{
			res.secondaryOwner = res.owner;
			secondRank = bestRank;
			res.owner = candidate;
			bestRank = rank;
		}
		else if (rank < secondRank)
		{
			res.secondaryOwner = candidate;
			secondRank = rank;
		}
	}

	res.hasConflict = res.activeCount >= 2;
	res.footCombatOverlayActive = HasFootCombatOverlay(snap) && !IsSeatedOrFrozen(res.owner, snap);
	res.capabilities = EffectiveCapabilities(res.owner, snap);
	return res;
}

inline void FormatOwnerMask(std::uint32_t mask, char* out, std::size_t outSize)
{
	if (out == nullptr || outSize == 0u)
		return;
	out[0] = '\0';
	std::size_t pos = 0u;
	for (unsigned idx = 1u; idx < static_cast<unsigned>(EmpiresActionOwner::COUNT); ++idx)
	{
		if ((mask & (1u << idx)) == 0u)
			continue;
		const char* name = OwnerName(static_cast<EmpiresActionOwner>(idx));
		const int written = snprintf(out + pos, outSize - pos, "%s%s", pos > 0u ? "+" : "", name);
		if (written <= 0)
			break;
		if (static_cast<std::size_t>(written) >= outSize - pos)
		{
			pos = outSize - 1u;
			break;
		}
		pos += static_cast<std::size_t>(written);
	}
	if (pos == 0u)
		snprintf(out, outSize, "none");
}

struct CmdSnapshot
{
	unsigned buttons = 0u;
	float forwardmove = 0.0f;
	float sidemove = 0.0f;
	float upmove = 0.0f;
	float pitch = 0.0f;
	float yaw = 0.0f;
};

struct CmdClobberResult
{
	bool detected = false;
	unsigned strippedButtons = 0u;
	unsigned unexpectedStrippedButtons = 0u;
	bool attackStrippedWithEnemy = false;
	bool ladderStripped = false;
	bool moveZeroed = false;
	bool moveRewritten = false;
	bool viewOverridden = false;
	const char* reason = "none";
	std::uint32_t signature = 0u;
};

inline float AngleDeltaDeg(float a, float b)
{
	float d = std::fmod(a - b + 180.0f, 360.0f);
	if (d < 0.0f)
		d += 360.0f;
	return std::fabs(d - 180.0f);
}

// Normalize arbitrary angle into [-180, 180] and guard non-finite values.
inline float NormalizeAngleSignedDeg(float angle)
{
	if (!std::isfinite(angle))
		return 0.0f;
	float a = std::fmod(angle + 180.0f, 360.0f);
	if (a < 0.0f)
		a += 360.0f;
	return a - 180.0f;
}

// Convert Source VectorAngles [0, 360) pitch (e.g. 355.3 deg) into standard clamped [-89, 89].
inline float NormalizePitchDeg(float pitch)
{
	float p = NormalizeAngleSignedDeg(pitch);
	if (p > 89.0f)
		p = 89.0f;
	else if (p < -89.0f)
		p = -89.0f;
	return p;
}

// Apply EffectiveCapabilities button masks at the outgoing command boundary while preserving
// ladder climb buttons (CGameMovement::LadderMove requires IN_FORWARD/BACK/MOVELEFT/MOVERIGHT).
inline unsigned ApplyCapabilityButtons(unsigned buttons, const EmpiresActionCapabilities& caps,
	bool onLadder, float forwardmove, float sidemove)
{
	using namespace EmpiresActionButtons;
	const unsigned blocked = (caps.blockedButtonsMask | (~caps.allowedButtonsMask & kAllTracked)) & kAllTracked;
	unsigned out = buttons & ~blocked;
	if (onLadder && (caps.allowedButtonsMask & kLadderMove) == kLadderMove)
	{
		if (forwardmove > 0.0f)
			out |= kForward;
		else if (forwardmove < 0.0f)
			out |= kBack;
		if (sidemove > 0.0f)
			out |= kMoveRight;
		else if (sidemove < 0.0f)
			out |= kMoveLeft;
	}
	return out;
}

// Unified outgoing foot-sprint gate: releases IN_SPEED when disallowed by capabilities, during
// combat/fire/reload/duck/non-forward motion, or during the 0.15 s stuck-sprint re-press window.
inline unsigned ApplyFootSprintButton(unsigned buttons, const EmpiresActionCapabilities& caps,
	bool inVehicle, bool sprinting, bool sprintReleaseHoldoff, bool combatEngaged, float forwardmove)
{
	using namespace EmpiresActionButtons;
	if (inVehicle)
		return buttons;
	if ((caps.allowedButtonsMask & kSpeed) == 0u)
		return buttons & ~kSpeed;
	const bool sprintConflict = combatEngaged || forwardmove <= 1.0f ||
		(buttons & (kAttack | kAttack2 | kReload | kDuck)) != 0u;
	if (sprintConflict || !sprinting || sprintReleaseHoldoff)
		return buttons & ~kSpeed;
	return buttons | kSpeed;
}

// Single source of truth for preemption decisions shared by ClearCompetingEngineerModes()
// (unit-tested snapshot model) and CBotEmpires::releaseCompetingEmpiresEngineerModes().
struct PreemptionPlan
{
	bool clearDeployStage = false;
	bool clearEngineerBuildAction = false;
	bool clearTurretRefinery = false;
	bool clearAmmoCrate = false;
	bool clearHealRevive = false;
	bool clearWreckDeconstruct = false;
	bool clearBuildAssignment = false;
	bool clearBuildCoverSprint = false;
	bool clearEngineerRepairAction = false;
	bool clearObjectiveAttack = false;
	bool clearSquadSpatialMove = false;
	bool clearCommanderMove = false;
	bool clearMedicSeekWait = false;
	bool clearFootCombatOverlays = false;
	bool clearStationarySpecialWeapons = false;
	bool clearSkirmish = false;
	bool clearCover = false;
	bool clearBarracksRepair = false;
	bool clearUseBuild = false;
};

inline PreemptionPlan ComputePreemptionPlan(EmpiresActionOwner newOwner,
	bool vehicleRepairAssist, bool preserveTurretHandoff = false)
{
	PreemptionPlan p;
	p.clearDeployStage = (newOwner != EmpiresActionOwner::DEPLOYABLE_PLACE);
	p.clearEngineerBuildAction = p.clearDeployStage &&
		(newOwner != EmpiresActionOwner::TURRET_REFINERY);
	p.clearTurretRefinery = (newOwner != EmpiresActionOwner::TURRET_REFINERY) &&
		!preserveTurretHandoff;
	p.clearAmmoCrate = (newOwner != EmpiresActionOwner::AMMO_CRATE_PLACE);
	p.clearHealRevive = (newOwner != EmpiresActionOwner::HEAL_REVIVE);
	p.clearWreckDeconstruct = (newOwner != EmpiresActionOwner::WRECK_DECONSTRUCT);
	p.clearBuildAssignment =
		newOwner == EmpiresActionOwner::VEHICLE ||
		newOwner == EmpiresActionOwner::COMMANDER_CV_ENTRY ||
		newOwner == EmpiresActionOwner::LAWLIET_RUSH ||
		newOwner == EmpiresActionOwner::BARRACKS_REPAIR;
	// TODO 69: When low-HP COVER (< 20 HP) takes over during a paused stage-1 build walk,
	// clear buildAssignCoverSprint so BUILD_ASSIGNMENT yields cleanly to COVER without conflict.
	p.clearBuildCoverSprint = p.clearBuildAssignment || newOwner == EmpiresActionOwner::COVER;
	const bool keepsRepairPulse =
		newOwner == EmpiresActionOwner::ENGINEER_REPAIR ||
		newOwner == EmpiresActionOwner::BUILD_ASSIGNMENT ||
		newOwner == EmpiresActionOwner::BARRACKS_REPAIR ||
		newOwner == EmpiresActionOwner::TURRET_REFINERY ||
		newOwner == EmpiresActionOwner::DEPLOYABLE_PLACE ||
		(newOwner == EmpiresActionOwner::VEHICLE && vehicleRepairAssist);
	p.clearEngineerRepairAction = !keepsRepairPulse;
	p.clearObjectiveAttack = (newOwner != EmpiresActionOwner::OBJECTIVE_ATTACK);
	p.clearSquadSpatialMove = (newOwner != EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
	p.clearCommanderMove = (newOwner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE ||
		newOwner == EmpiresActionOwner::AMMO_CRATE_PLACE ||
		newOwner == EmpiresActionOwner::HEAL_REVIVE);
	p.clearMedicSeekWait = (newOwner != EmpiresActionOwner::MEDIC_SEEK_WAIT);
	// Separate 66-Hz foot-combat overlays (guided RPG flight, Rifleman HE lob) from
	// stationary special-weapon state machines (mortar, mine, turret/vehicle RPG, binoculars):
	// foot movement/cover modes preserve active 66-Hz overlays while deterministically
	// preempting stationary special weapons.
	p.clearFootCombatOverlays = !AllowsFootCombatOverlay(newOwner);
	p.clearStationarySpecialWeapons =
		newOwner == EmpiresActionOwner::VEHICLE ||
		newOwner == EmpiresActionOwner::COMMANDER_CV_ENTRY ||
		newOwner == EmpiresActionOwner::LAWLIET_RUSH ||
		newOwner == EmpiresActionOwner::BARRACKS_REPAIR ||
		newOwner == EmpiresActionOwner::COMMANDER_MOVE ||
		newOwner == EmpiresActionOwner::COVER ||
		newOwner == EmpiresActionOwner::NONE;
	p.clearSkirmish =
		newOwner == EmpiresActionOwner::VEHICLE ||
		newOwner == EmpiresActionOwner::COMMANDER_CV_ENTRY ||
		newOwner == EmpiresActionOwner::LAWLIET_RUSH ||
		newOwner == EmpiresActionOwner::BARRACKS_REPAIR ||
		newOwner == EmpiresActionOwner::MORTAR_OR_GUIDED_RPG ||
		newOwner == EmpiresActionOwner::BUILD_ASSIGNMENT ||
		newOwner == EmpiresActionOwner::ENGINEER_REPAIR ||
		newOwner == EmpiresActionOwner::DEPLOYABLE_PLACE ||
		newOwner == EmpiresActionOwner::AMMO_CRATE_PLACE ||
		newOwner == EmpiresActionOwner::HEAL_REVIVE ||
		newOwner == EmpiresActionOwner::WRECK_DECONSTRUCT ||
		newOwner == EmpiresActionOwner::TURRET_REFINERY ||
		newOwner == EmpiresActionOwner::OBJECTIVE_ATTACK ||
		newOwner == EmpiresActionOwner::SQUAD_SPATIAL_MOVE ||
		newOwner == EmpiresActionOwner::COVER ||
		newOwner == EmpiresActionOwner::MEDIC_SEEK_WAIT ||
		newOwner == EmpiresActionOwner::NONE;
	p.clearCover = (newOwner != EmpiresActionOwner::COVER);
	p.clearBarracksRepair = p.clearCover &&
		(newOwner == EmpiresActionOwner::VEHICLE ||
		 newOwner == EmpiresActionOwner::COMMANDER_CV_ENTRY ||
		 newOwner == EmpiresActionOwner::LAWLIET_RUSH ||
		 newOwner == EmpiresActionOwner::NONE);
	p.clearUseBuild = true;
	return p;
}

// Pure model of central engineer preemption (shares ComputePreemptionPlan with
// CBotEmpires::releaseCompetingEmpiresEngineerModes): whenever an exclusive owner takes
// control, all competing submodes are deterministically cleared so at most one owner remains active.
inline void ClearCompetingEngineerModes(StateSnapshot& snap, EmpiresActionOwner newOwner,
	bool preserveTurretHandoff = false)
{
	const PreemptionPlan p = ComputePreemptionPlan(
		newOwner, snap.vehicleRepairAssist, preserveTurretHandoff);
	if (p.clearDeployStage)
		snap.deployStage = 0;
	if (p.clearEngineerBuildAction)
		snap.engineerBuildActionActive = false;
	if (p.clearTurretRefinery)
	{
		snap.turretRefineryActive = false;
		snap.turretRefineryPlacingOrUpgrading = false;
	}
	if (p.clearAmmoCrate)
	{
		snap.ammoCrateStage = 0;
		snap.engineerResupplyActionActive = false;
	}
	if (p.clearHealRevive)
	{
		snap.reviveActive = false;
		snap.reviveKitWork = false;
		snap.healActive = false;
		snap.healAttacking = false;
	}
	if (p.clearWreckDeconstruct)
	{
		snap.wreckClearAttacking = false;
		snap.deconstructAttacking = false;
	}
	if (p.clearBuildAssignment)
	{
		snap.buildAssignStage = 0;
		snap.buildAssignCoverSprint = false;
	}
	else if (p.clearBuildCoverSprint)
	{
		snap.buildAssignCoverSprint = false;
	}
	if (p.clearEngineerRepairAction)
		snap.engineerRepairActionActive = false;
	if (p.clearObjectiveAttack)
		snap.buildingActionMode = 0;
	if (p.clearSquadSpatialMove)
		snap.squadSpatialMoveActive = false;
	if (p.clearCommanderMove)
		snap.commanderMoveActive = false;
	if (p.clearMedicSeekWait)
	{
		snap.healPatientWaiting = false;
		snap.seekMedicActive = false;
		snap.seekMedicArrived = false;
	}
	if (p.clearFootCombatOverlays)
	{
		snap.rpgGuideActive = false;
		snap.infantryGrenadeActive = false;
	}
	if (p.clearStationarySpecialWeapons)
	{
		snap.mortarActionActive = false;
		snap.turretRocketActive = false;
		snap.mineActionActive = false;
		snap.scoutBinocularActive = false;
	}
	if (p.clearSkirmish)
		snap.skirmishPhase = 0;
	if (p.clearCover)
		snap.coverScheduleActive = false;
	if (p.clearBarracksRepair)
		snap.barracksRepairActive = false;
	if (p.clearUseBuild)
		snap.useBuildActive = false;
}

// True when life state, enemy sight, a 66-Hz foot-combat overlay, or any higher-priority
// exclusive owner forbids starting or continuing passive patient heal-waiting / seek-medic.
inline bool BlocksMedicSeekWait(const StateSnapshot& snap)
{
	if (!snap.alive || snap.pregameFreeze || snap.inVehicle || snap.enemyVisible ||
		HasFootCombatOverlay(snap))
		return true;
	StateSnapshot probe = snap;
	probe.healPatientWaiting = false;
	probe.seekMedicActive = false;
	probe.seekMedicArrived = false;
	return Evaluate(probe).owner != EmpiresActionOwner::NONE;
}

// True when life state, seated vehicle state, or an un-preemptable higher-priority duty
// (VEHICLE, COMMANDER_CV_ENTRY, LAWLIET_RUSH, BARRACKS_REPAIR, stationary special weapon,
// BUILD_ASSIGNMENT) blocks SQUAD_SPATIAL_MOVE from taking ownership of a squad member.
inline bool BlocksSquadSpatialMove(const StateSnapshot& snap)
{
	if (!snap.alive || snap.pregameFreeze || snap.inVehicle)
		return true;
	StateSnapshot probe = snap;
	probe.squadSpatialMoveActive = false;
	ClearCompetingEngineerModes(probe, EmpiresActionOwner::SQUAD_SPATIAL_MOVE);
	if (AllowsFootCombatOverlay(EmpiresActionOwner::SQUAD_SPATIAL_MOVE))
	{
		probe.rpgGuideActive = false;
		probe.infantryGrenadeActive = false;
	}
	return Evaluate(probe).owner != EmpiresActionOwner::NONE;
}

// Compare outgoing CBotCmd before vs after alterOutgoingUserCmd() to detect unexpected button
// stripping (especially IN_ATTACK / ladder buttons) and movement/view clobbers.
inline CmdClobberResult EvaluateCmdClobber(const EvaluationResult& eval, const StateSnapshot& snap,
	const CmdSnapshot& before, const CmdSnapshot& after)
{
	using namespace EmpiresActionButtons;
	CmdClobberResult res;
	if (!snap.alive ||
		eval.owner == EmpiresActionOwner::PREGAME_FREEZE)
		return res;

	const unsigned stripped = before.buttons & ~after.buttons;
	res.strippedButtons = stripped;

	const bool hadMove = std::fabs(before.forwardmove) > 1.0f || std::fabs(before.sidemove) > 1.0f;
	const bool nowZeroMove = std::fabs(after.forwardmove) <= 1.0f && std::fabs(after.sidemove) <= 1.0f;
	res.moveZeroed = hadMove && nowZeroMove;
	res.moveRewritten = !res.moveZeroed &&
		(std::fabs(before.forwardmove - after.forwardmove) > 5.0f ||
		 std::fabs(before.sidemove - after.sidemove) > 5.0f);
	res.viewOverridden =
		AngleDeltaDeg(before.pitch, after.pitch) > 1.5f ||
		AngleDeltaDeg(before.yaw, after.yaw) > 1.5f;

	// Seated vehicle drivers and seated commander RTS cameras intentionally synthesize their
	// entire command in alterOutgoingUserCmd(). Only flag if foot-layer combat/posture buttons
	// leaked into the incoming command and had to be discarded.
	const bool seatedVehicleOrCv =
		(eval.owner == EmpiresActionOwner::VEHICLE && snap.inVehicle) ||
		(eval.owner == EmpiresActionOwner::COMMANDER_CV_ENTRY && snap.commanderEntryStage == 4);
	if (seatedVehicleOrCv)
	{
		const unsigned footLeak = stripped & (kAttack | kAttack2 | kReload | kDuck | kJump);
		if (footLeak != 0u)
		{
			res.detected = true;
			res.unexpectedStrippedButtons = footLeak;
			res.attackStrippedWithEnemy = ((footLeak & kAttack) != 0u) && (snap.enemyVisible || snap.combatEngaged);
			res.reason = "seated-foot-btn-leak";
			res.signature = (static_cast<std::uint32_t>(eval.owner) << 24) ^ footLeak ^ 0x10000000u;
		}
		return res;
	}

	// Foot / approach / special-action paths:
	// 1) Ladder protection: stripping ladder climb buttons on a ladder freezes the bot.
	res.ladderStripped = snap.onLadder && ((stripped & kLadderMove) != 0u);

	// 2) IN_ATTACK stripped while an enemy is visible/engaged, owner allows foot weapons,
	//    or a 66-Hz foot-combat overlay (guided RPG / HE grenade lob) owns primary fire.
	const bool attackStripped = (stripped & kAttack) != 0u;
	res.attackStrippedWithEnemy = attackStripped &&
		(snap.enemyVisible || snap.combatEngaged || eval.capabilities.allowsFootWeapons ||
		 eval.footCombatOverlayActive);

	// 3) Unexpected stripping of allowed non-sprint action buttons.
	// Routine sprint release (IN_SPEED dropped on combat/duck/slow move) and off-ladder WASD
	// bit cleanup are excluded so only real clobbers surface.
	const unsigned importantMask = kAttack | kAttack2 | kReload | kUse | kJump | kDuck |
		(snap.onLadder ? kLadderMove : 0u);
	res.unexpectedStrippedButtons = stripped & eval.capabilities.allowedButtonsMask & importantMask;
	if (res.attackStrippedWithEnemy)
		res.unexpectedStrippedButtons |= kAttack;
	if (res.ladderStripped)
		res.unexpectedStrippedButtons |= (stripped & kLadderMove);

	if (res.ladderStripped)
	{
		res.detected = true;
		res.reason = "ladder-btn-stripped";
	}
	else if (res.attackStrippedWithEnemy)
	{
		res.detected = true;
		res.reason = "attack-stripped";
	}
	else if (res.unexpectedStrippedButtons != 0u)
	{
		res.detected = true;
		res.reason = "allowed-btn-stripped";
	}
	else if (res.moveZeroed)
	{
		res.detected = true;
		res.reason = "move-zeroed";
	}
	else if (res.moveRewritten)
	{
		res.detected = true;
		res.reason = "move-rewritten";
	}
	else if (res.viewOverridden)
	{
		res.detected = true;
		res.reason = "view-overridden";
	}

	if (res.detected)
	{
		std::uint32_t flags = 0u;
		if (res.ladderStripped) flags |= 1u << 0;
		if (res.attackStrippedWithEnemy) flags |= 1u << 1;
		if (res.moveZeroed) flags |= 1u << 2;
		if (res.moveRewritten) flags |= 1u << 3;
		if (res.viewOverridden) flags |= 1u << 4;
		res.signature = (static_cast<std::uint32_t>(eval.owner) << 24) ^
			(flags << 18) ^ (res.unexpectedStrippedButtons & 0x3ffffu);
	}
	return res;
}

// Per-bot sub-struct for shadow-mode diagnostic rate limiting (no loose flags on CBotEmpires).
struct ShadowDiagState
{
	float nextConflictLogAt = 0.0f;
	std::uint32_t lastConflictMask = 0u;
	unsigned conflictTotal = 0u;
	unsigned conflictSuppressed = 0u;

	float nextClobberLogAt = 0.0f;
	std::uint32_t lastClobberSig = 0u;
	unsigned clobberTotal = 0u;
	unsigned clobberSuppressed = 0u;
};

constexpr float kDiagMinIntervalSec = 1.0f;
constexpr float kDiagRepeatIntervalSec = 5.0f;

inline bool ShouldEmitConflictDiag(ShadowDiagState& st, float now, std::uint32_t mask, unsigned& outSuppressed)
{
	++st.conflictTotal;
	const bool changed = (mask != st.lastConflictMask);
	const bool allow = (st.nextConflictLogAt <= 0.0f) ||
		(now >= st.nextConflictLogAt) ||
		(changed && now >= st.nextConflictLogAt - (kDiagRepeatIntervalSec - kDiagMinIntervalSec));
	if (!allow)
	{
		++st.conflictSuppressed;
		return false;
	}
	outSuppressed = st.conflictSuppressed;
	st.conflictSuppressed = 0u;
	st.lastConflictMask = mask;
	st.nextConflictLogAt = now + kDiagRepeatIntervalSec;
	return true;
}

inline bool ShouldEmitClobberDiag(ShadowDiagState& st, float now, std::uint32_t sig, unsigned& outSuppressed)
{
	++st.clobberTotal;
	const bool changed = (sig != st.lastClobberSig);
	const bool allow = (st.nextClobberLogAt <= 0.0f) ||
		(now >= st.nextClobberLogAt) ||
		(changed && now >= st.nextClobberLogAt - (kDiagRepeatIntervalSec - kDiagMinIntervalSec));
	if (!allow)
	{
		++st.clobberSuppressed;
		return false;
	}
	outSuppressed = st.clobberSuppressed;
	st.clobberSuppressed = 0u;
	st.lastClobberSig = sig;
	st.nextClobberLogAt = now + kDiagRepeatIntervalSec;
	return true;
}
} // namespace EmpiresActionArbitration

#endif // BOT_EMPIRES_ACTION_OWNER_H
