// Split from bot_empires.cpp: build assignment, cover shelter, map-brush objective,
// commander vehicle entry/camera, debug hooks, and mortar/mine/bino/repair fixtures.
#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_goal_roam.h"
#include "bot_empires_tank_spot.h"
#include "bot_empires_barracks_execution.h"
#include "bot_empires_turret_plan.h"
#include "bot_empires_human_feel.h"
#include "bot_empires_skirmish_logic.h"
#include "bot_empires_sniper_logic.h"
#include "bot_empires_team_director.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_binary.h"
#include "bot_empires_squad_join.h"
#include "bot_empires_squad_observation.h"
#include "bot_weapons.h"
#include "in_buttons.h"
#include "bot_buttons.h"

#include "bot_getprop.h"
#include "bot_cvars.h"
#include "bot_globals.h"
#include "bot_kv.h"
#include "bot_navigator.h"
#include "bot_navmesh_api.h"
#include "bot_empires_native_placement.h"
#include "bot_profile.h"
#include "bot_schedule.h"
#include "bot_waypoint.h"
#include "bot_waypoint_locations.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"
#include "bot_local_yielding.h"
#include "bot_empires_squad_runtime.h"
#include "bot_squad_spatial_movement.h"
#include "bot_commander_move_test_fixture.h"
#include "rcbot/logging.h"

#include "dt_send.h"
#include "server_class.h"
#include "const.h"

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreorder"
#endif
#include "ientityinfo.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <cctype>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include "bot_empires_internal.h"
#include "bot_empires_threat_map.h"

extern IServerGameDLL* servergamedll;
extern IServerGameEnts* servergameents;
extern IServerTools* servertools;
void getGrenadeAngle(double v, double g, double desx, double desy,
	float* fa1, float* fa2);

extern int g_exitBlockSpawnUserId; // bot_empires_vehicle.cpp, test-only

#include "bot_empires_core_internal.h"

namespace
{
	class CCommanderEntryTraceFilter : public CTraceFilter
	{
	public:
		explicit CCommanderEntryTraceFilter(const IHandleEntity* passEntity)
			: m_passEntity(passEntity) {}
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			return entity != m_passEntity;
		}
	private:
		const IHandleEntity* m_passEntity;
	};

	// A building's vehicle-only collision proxy, non-solid volume, or trigger brush
	// (emp_coast Res_Point_1/3: emp_resource_point, TODO 5.8e; emp_mvalley dam ramp:
	// emp_eng_restrict sets FSOLID_TRIGGER without FSOLID_NOT_SOLID, causing ground probes
	// to startsolid) may surround a valid infantry work spot.
	class CBuildStandTraceFilter : public CCommanderEntryTraceFilter
	{
	public:
		using CCommanderEntryTraceFilter::CCommanderEntryTraceFilter;
		bool ShouldHitEntity(IHandleEntity* entity, int mask) override
		{
			if (!CCommanderEntryTraceFilter::ShouldHitEntity(entity, mask))
				return false;
			if (enginetrace != nullptr)
			{
				const ICollideable* col = enginetrace->GetCollideable(entity);
				if (col != nullptr &&
					(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0)
					return false;
			}
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* edict = net != nullptr ? net->GetEdict() : nullptr;
			const char* name = edict != nullptr && !edict->IsFree() ? edict->GetClassName() : nullptr;
			return name == nullptr || (std::strcmp(name, "emp_building_vehicle_physbox") != 0 &&
				std::strcmp(name, "emp_resource_point") != 0);
		}
	};

	// Matches CWeaponNFEngineerKit::PrimaryAttack shot trace (hits world, props, buildings,
	// walls, and players; skips self, vehicle clip, resource trigger, and vehicle physbox).
	class CKitAimShotFilter : public CBuildStandTraceFilter
	{
	public:
		using CBuildStandTraceFilter::CBuildStandTraceFilter;
		bool ShouldHitEntity(IHandleEntity* entity, int mask) override
		{
			if (!CBuildStandTraceFilter::ShouldHitEntity(entity, mask))
				return false;
			if (enginetrace != nullptr)
			{
				const ICollideable* collideable = enginetrace->GetCollideable(entity);
				if (collideable != nullptr &&
					collideable->GetCollisionGroup() == COLLISION_GROUP_VEHICLE_CLIP)
					return false;
			}
			return true;
		}
		TraceType_t GetTraceType() const override
		{
			return TRACE_EVERYTHING;
		}
	};

	// Etappe B3: Ground/hull trace filter for emp_eng_map_brush stand-spot probing.
	// Skips the target unbuilt hologram, any other unbuilt map brush/model, and
	// func_vehicleclip (e.g. emp_mvalley dam_ramp_*_vehicleclip), while still hitting
	// worldspawn, solid func_brush bridge abutments, solid props, and real buildings.
	class CMapBrushStandTraceFilter : public CBuildStandTraceFilter
	{
	public:
		CMapBrushStandTraceFilter(const IHandleEntity* selfEntity, const IHandleEntity* targetBrush)
			: CBuildStandTraceFilter(selfEntity), m_targetBrush(targetBrush) {}
		bool ShouldHitEntity(IHandleEntity* entity, int mask) override
		{
			if (entity == m_targetBrush)
				return false;
			if (!CBuildStandTraceFilter::ShouldHitEntity(entity, mask))
				return false;
			if (enginetrace != nullptr)
			{
				const ICollideable* collideable = enginetrace->GetCollideable(entity);
				if (collideable != nullptr &&
					collideable->GetCollisionGroup() == COLLISION_GROUP_VEHICLE_CLIP)
					return false;
			}
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* edict = net != nullptr ? net->GetEdict() : nullptr;
			const char* name = edict != nullptr && !edict->IsFree() ? edict->GetClassName() : nullptr;
			if (name != nullptr &&
				(std::strcmp(name, "emp_eng_map_brush") == 0 || std::strcmp(name, "emp_eng_map_model") == 0) &&
				!RCBotNavMesh::IsBuiltEmpiresMapObject(edict))
				return false;
			return true;
		}
	private:
		const IHandleEntity* m_targetBrush;
	};

	// The Use press only works when the eye ray actually reaches the vehicle;
	// distance to its center says nothing about that.
	bool TraceCommanderEntryUse(edict_t* actor, edict_t* vehicle,
		const Vector& eye, trace_t& hit)
	{
		hit = trace_t{};
		if (!enginetrace || !actor || !vehicle || !actor->GetUnknown() ||
			!vehicle->GetUnknown() || !eye.IsValid())
			return false;
		Vector forward = CBotGlobals::entityOrigin(vehicle) - eye;
		if (!forward.IsValid() || VectorNormalize(forward) <= 0.0f)
			return false;
		Ray_t ray;
		ray.Init(eye, eye + forward * 96.0f);
		CCommanderEntryTraceFilter filter(actor->GetUnknown());
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
		return !hit.startsolid && !hit.allsolid && hit.fraction < 1.0f &&
			hit.m_pEnt == vehicle->GetUnknown()->GetBaseEntity();
	}

	class CEmpiresEngineerShotTraceFilter : public CTraceFilter
	{
	public:
		explicit CEmpiresEngineerShotTraceFilter(const IHandleEntity* passEntity)
			: m_passEntity(passEntity)
		{
		}

		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			if (entity == m_passEntity)
				return false;

			// This filter is used only by the bounded Engineer repair diagnostic.
			// The current Empires kit uses the game-side trace collision group
			// 21, which rejects vehicle-clip proxies (group 12).  Reproduce that
			// known, public collision distinction here without calling private
			// game code.  This is not a production repair-target resolver.
			if (enginetrace != nullptr)
			{
				const ICollideable* collideable =
					enginetrace->GetCollideable(entity);
				if (collideable != nullptr &&
					collideable->GetCollisionGroup() ==
						COLLISION_GROUP_VEHICLE_CLIP)
				{
					return false;
				}
			}

			return true;
		}

		TraceType_t GetTraceType() const override
		{
			return TRACE_EVERYTHING;
		}

	private:
		const IHandleEntity* m_passEntity;
	};

	// Empires 2.39.4 scripts/weapon_emp_{nf,imp}_mortar.txt both define
	// Velocity=1800.  This is used only by the explicit one-shot aim probe;
	// normal weapon scoring remains unchanged.
	constexpr float kEmpiresMortarAimProjectileSpeed = 1800.0f;

	constexpr float kEmpiresEngineerRepairActionSeconds = 12.0f;
	// Empires' server binary contains the static sv_gravity ConVar with the
	// default string "800".  The plugin-side ConVarRef is not registered by
	// this game (as logged at startup), so use the same 800 fallback already
	// used by CBotGlobals::grenadeWillLand().
	constexpr float kEmpiresMortarAimDefaultGravity = 800.0f;
	// Keep the first production Grenadier tactic deliberately conservative:
	// close targets stay on the normal combat path, while very distant targets
	// are not claimed until a broader map/range proof exists.

	// A newly placed MG turret starts at 25/100.  The normal Engineer-kit
	// repair path advances it over time; keep this debug-only action bounded,
	// but long enough to observe the already-proven construction effect reach
	// the authoritative completion state.
	constexpr float kEmpiresEngineerBuildActionSeconds = 20.0f;

	int countEmpiresEngineerTurrets(const char* turretClass, int* highestIndex = nullptr)
	{
		if (highestIndex != nullptr)
			*highestIndex = -1;
		if (servertools == nullptr || engine == nullptr || turretClass == nullptr)
			return 0;

		int count = 0;
		for (CBaseEntity* pEntity = servertools->FirstEntity();
			pEntity != nullptr; pEntity = servertools->NextEntity(pEntity))
		{
			IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
			IServerNetworkable* pNetworkable = pUnknown != nullptr ?
				pUnknown->GetNetworkable() : nullptr;
			const char* className = pNetworkable != nullptr ?
				pNetworkable->GetClassName() : nullptr;
			edict_t* pEdict = pNetworkable != nullptr ?
				pNetworkable->GetEdict() : nullptr;
			if (className == nullptr || pEdict == nullptr || pEdict->IsFree() ||
				std::strcmp(className, turretClass) != 0)
			{
				continue;
			}

			++count;
			if (highestIndex != nullptr)
				*highestIndex = (std::max)(*highestIndex, engine->IndexOfEdict(pEdict));
		}
		return count;
	}
	// Current Empires CWeaponMortar::PrimaryAttack converts the player's
	// EyeVectors to angles and subtracts this verified launch-pitch offset
	// before creating the shell.  The helper stores the compensated player
	// view pitch, while the ballistic solver works in launch-pitch space.
	constexpr float kEmpiresMortarAimLaunchPitchOffset = 16.4f;
	constexpr float kEmpiresMortarLaunchForwardOffset = 14.0f;
	constexpr float kEmpiresMortarLaunchUpOffset = -3.0f;

	const char* empiresMortarClassName(const int team)
	{
		if (team == EMP_TEAM_NF)
			return "weapon_emp_nf_mortar";
		if (team == EMP_TEAM_BE)
			return "weapon_emp_imp_mortar";
		return nullptr;
	}

	const char* empiresMineClassName(const int team)
	{
		if (team == EMP_TEAM_NF)
			return "weapon_emp_nf_mine_grenade";
		if (team == EMP_TEAM_BE)
			return "weapon_emp_imp_mine_grenade";
		return nullptr;
	}


	const char* empiresMineProjectileClassName(const int team)
	{
		if (team == EMP_TEAM_NF)
			return "emp_nf_mine_grenade_projectile";
		if (team == EMP_TEAM_BE)
			return "emp_imp_mine_grenade_projectile";
		return nullptr;
	}

	int countEmpiresMortarShells(int* firstIndex = nullptr,
		const char** firstClassName = nullptr)
	{
		if (firstIndex != nullptr)
			*firstIndex = -1;
		if (firstClassName != nullptr)
			*firstClassName = nullptr;

		if (engine == nullptr || gpGlobals == nullptr)
			return 0;

		int count = 0;
		for (int index = gpGlobals->maxClients + 1; index <= gpGlobals->maxEntities; ++index)
		{
			edict_t* pEntity = engine->PEntityOfEntIndex(index);
			const char* className = pEntity != nullptr && !pEntity->IsFree() ?
				pEntity->GetClassName() : nullptr;
			if (className == nullptr ||
				(std::strcmp(className, "emp_shell") != 0 &&
					std::strcmp(className, "nf_mortar_shell") != 0 &&
					std::strcmp(className, "imp_mortar_shell") != 0))
			{
				continue;
			}

			if (firstIndex != nullptr && *firstIndex < 0)
				*firstIndex = index;
			if (firstClassName != nullptr && *firstClassName == nullptr)
				*firstClassName = className;
			++count;
		}

		return count;
	}

	int countEmpiresMineProjectiles(const int team, int* firstIndex = nullptr,
		const char** firstClassName = nullptr)
	{
		if (firstIndex != nullptr)
			*firstIndex = -1;
		if (firstClassName != nullptr)
			*firstClassName = nullptr;

		const char* expected = empiresMineProjectileClassName(team);
		if (expected == nullptr || engine == nullptr || gpGlobals == nullptr)
			return 0;

		int count = 0;
		for (int index = gpGlobals->maxClients + 1;
			index <= gpGlobals->maxEntities; ++index)
		{
			edict_t* pEntity = engine->PEntityOfEntIndex(index);
			const char* className = pEntity != nullptr && !pEntity->IsFree() ?
				pEntity->GetClassName() : nullptr;
			if (className == nullptr || std::strcmp(className, expected) != 0)
				continue;

			if (firstIndex != nullptr && *firstIndex < 0)
				*firstIndex = index;
			if (firstClassName != nullptr && *firstClassName == nullptr)
				*firstClassName = className;
			++count;
		}

		return count;
	}

} // namespace

// A refinery wall/radar job at work or nearly there; a far walk still yields to the dispatcher.
bool CBotEmpires::empiresDeployBusy() const
{
	if (m_deploy.item == 6 && !rcbot_empires_build_ref_walls.GetBool())
		return false;
	return m_deploy.stage >= 2 || (m_deploy.stage == 1 && (getOrigin() - m_deploy.stand).Length2D() < 800.0f);
}

// What this engineer is doing, for the priority ladder (TODO 9.2, bot_empires_priority.h). Jobs that are
// seconds from done (a placement action, an ammo crate, a claimed vehicle repair) are not interrupted.
EmpiresPriority::Job CBotEmpires::empiresEngineerJob() const
{
	using namespace EmpiresPriority;
	if (hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor())
		return Job{TIER_EMERGENCY, false};
	if (m_ammoCrate.stage != 0 || empiresVehicleRepairClaimed())
		return Job{TIER_FRONT, false};
	if (m_turretBuild.armed)
		return Job{TIER_COMFORT, false};
	if (m_buildAssign.stage != 0)
		return Job{m_buildAssign.tier, true};
	if (m_turretBuild.refinery != 0 || m_turretBuild.upgrade != 0 || m_deploy.stage != 0)
		return Job{TIER_COMFORT, true};
	return Job{};
}

bool CBotEmpires::requestEmpiresBuildAssignment(edict_t* building, int tier)
{
	if (building == nullptr || building->IsFree() || building->GetUnknown() == nullptr || engine == nullptr)
		return false;
	// One priority ladder instead of single exceptions (TODO 9.2): a higher-tier order preempts a running
	// lower-tier job (turret, wall/camera, an earlier assignment); the turret and deploy jobs yield while an
	// assignment runs and pick up again afterwards. Run 20261125-133129: the NF radar was refused 6x for a
	// refinery turret and then never built (922 s), the BE pad and armory for a refinery wall.
	if (tier < 0)
	{
		bool fullyBuilt = false;
		int hp = 0, maxHp = 0;
		const bool damagedFinished = readEmpiresEntityBoolProperty(building, "m_bFullyBuilt", fullyBuilt) && fullyBuilt &&
			readEmpiresEntityIntProperty(building, "m_iHealth", hp) && readEmpiresEntityIntProperty(building, "m_iMaxHealth", maxHp) &&
			hp < maxHp;
		tier = EmpiresPriority::BuildingTier(building->GetClassName(), false, damagedFinished);
	}
	EmpiresPriority::Job job = empiresEngineerJob();
	const int index = engine->IndexOfEdict(building);
	// The turret job handing its own placed turret to build-assign is its next step, not a preemption.
	const bool isTurretHandoff = m_buildAssign.stage == 0 && !m_turretBuild.armed &&
		m_turretBuild.building != 0 && index == m_turretBuild.building;
	if (isTurretHandoff)
		job = EmpiresPriority::Job{};
	// Wave 2: Guard-Order and Move-Anchor local on-site repairs pass TIER_EMERGENCY and are allowed
	// to run under the active human order without being blocked by the human-order lock itself.
	if (tier == EmpiresPriority::TIER_EMERGENCY && m_buildAssign.stage == 0)
		job = EmpiresPriority::Job{};
	if (m_buildAssign.stage != 0 && m_buildAssign.building.get() == building)
		return false; // already on it
	if (!EmpiresPriority::Preempts(tier, job))
		return false;
	if (!isAlive() || m_pSchedules == nullptr || commanderVehicleEntryActive() ||
		m_engRepairAction.barracks.get() != nullptr || m_vehicle.stage != EmpiresVehicleStage::NONE)
		return false;
	const bool preempting = job.tier != EmpiresPriority::TIER_IDLE;
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classPropertyName) ||
		classId != EMP_CLASS_ENGINEER)
		return false;

	std::vector<Vector> avoidSpots;
	collectEmpiresBuildingHelperSpots(index, avoidSpots);
	Vector spot = vec3_origin;
	int activeFace = -1;
	int activeSector = -1;
	if (!findEmpiresBuildStandSpot(building, spot, avoidSpots.empty() ? nullptr : &avoidSpots,
		0, 0, &activeFace, &activeSector))
		return false;

	if (preempting)
	{
		RCBOT_DIAG("[RCBOT2] priority preempt userid=%d building=%d class=%s tier=%s over=%s job=%s\n",
			engine->GetPlayerUserId(m_pEdict), index, building->GetClassName(), EmpiresPriority::TierName(tier),
			EmpiresPriority::TierName(job.tier), m_buildAssign.stage != 0 ? "build-assign" :
			(m_deploy.stage != 0 ? "deploy" : "turret"));
		if (m_buildAssign.stage != 0)
			abortEmpiresBuildAssignment("build-assign-preempted");
	}
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::BUILD_ASSIGNMENT, "build-assign", isTurretHandoff);

	// A synthetic move (Commander escort toward a resource point) owns getTasks ahead of
	// the assignment; the building is the reason for the walk, so it takes over.
	if (m_commanderMove.testActive ||
		(m_commanderMove.routeIssued && m_commanderMove.synthetic))
		clearEmpiresCommanderMoveState("build-assignment");

	m_buildAssign.building = building;
	m_buildAssign.spot = spot;
	m_buildAssign.stage = 1;
	m_buildAssign.tier = tier;
	m_buildAssign.attempts = 0;
	m_buildAssign.start = engine->Time();
	m_buildAssign.nextTry = 0.0f;
	m_buildAssign.progressAt = m_buildAssign.start;
	m_buildAssign.bestHealth = -1;
	m_buildAssign.progressPos = getOrigin();
	m_buildAssign.escalations = 0;
	m_buildAssign.requireSpot = false;
	m_buildAssign.resetSectorState();
	m_buildAssign.activeFace = activeFace;
	m_buildAssign.activeSector = activeSector;
	m_engRepairAction.lastFailIneffectiveBeam = false;
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	cancelNavigationAttempt("build-assignment-replaced");
	m_pSchedules->freeMemory();
	queueEmpiresBuildAssignRoute();
	RCBOT_DIAG("[RCBOT2] build-assign stage=approach userid=%d building=%d distance=%.1f spot=(%.0f %.0f %.0f) tier=%s\n",
		engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(building),
		EmpiresBuildingDistance2D(building, getOrigin()), spot.x, spot.y, spot.z, EmpiresPriority::TierName(tier));
	return true;
}

// The Engineer kit traces only 100 units from the eye (server binary,
// CWeaponNFEngineerKit::PrimaryAttack), so what counts is the distance to the
// building's collision surface, not to its origin.
// Etappe B1 (2/3): aims at the nearest real hittable point on the building's
// collision hull via OBB closest-point probing + MASK_SHOT blocker check
// (rejecting teammate/world/prop occlusions so hit == building).
bool CBotEmpires::findEmpiresKitAim(edict_t* building, const Vector& eye, Vector& aim, const bool keepAim,
	bool insideBarracks) const
{
	constexpr float kReach = EmpiresEngineerSurface::kKitReach;
	if (enginetrace == nullptr || building == nullptr || building->IsFree() ||
		building->GetIServerEntity() == nullptr || m_pEdict == nullptr ||
		m_pEdict->GetUnknown() == nullptr)
		return false;
	Vector center = CBotGlobals::entityOrigin(building);
	const char* const cls = building->GetClassName();
	const bool isMapBrush = cls != nullptr && std::strcmp(cls, "emp_eng_map_brush") == 0;
	const bool isMapObject = isMapBrush || (cls != nullptr && std::strcmp(cls, "emp_eng_map_model") == 0);
	ICollideable* const collide = building->GetCollideable();
	Vector mapMins = vec3_origin, mapMaxs = vec3_origin;
	bool haveMapBounds = false;
	if (isMapObject && collide != nullptr)
	{
		collide->WorldSpaceSurroundingBounds(&mapMins, &mapMaxs);
		center = (mapMins + mapMaxs) * 0.5f;
		haveMapBounds = true;
	}
	CBaseEntity* const buildingBase = building->GetUnknown() != nullptr ?
		building->GetUnknown()->GetBaseEntity() : nullptr;
	CKitAimShotFilter shotFilter(m_pEdict->GetUnknown());
	ITraceFilter* const blockerFilter = static_cast<ITraceFilter*>(&shotFilter);

	auto rayHitsBuildingUnblocked = [&](const Vector& dir, float maxDist, float& outDist) -> bool {
		Ray_t ray;
		ray.Init(eye, eye + dir * maxDist);
		trace_t hit;
		enginetrace->ClipRayToEntity(ray, MASK_SHOT, building->GetIServerEntity(), &hit);
		if (hit.startsolid || hit.fraction >= 1.0f)
			return false;
		trace_t blocker;
		enginetrace->TraceRay(ray, MASK_SHOT, blockerFilter, &blocker);
		if (blocker.startsolid && blocker.m_pEnt != buildingBase)
			return false;
		if (blocker.fraction + 0.002f < hit.fraction && blocker.m_pEnt != buildingBase)
			return false;
		outDist = hit.fraction * maxDist;
		return true;
	};

	float best = kReach;
	bool found = false;
	// Keep the aim of the last frame while it still cleanly hits the building unobstructed.
	Vector keep = aim - eye;
	if (keepAim && VectorNormalize(keep) > 1.0f)
	{
		float keepDist = kReach;
		if (rayHitsBuildingUnblocked(keep, kReach, keepDist))
			return true;
	}

	const auto probeVec = [&](Vector dir) {
		if (VectorNormalize(dir) <= 0.001f)
			return;
		float hitDist = kReach;
		if (!rayHitsBuildingUnblocked(dir, kReach, hitDist) || hitDist >= best)
			return;
		best = hitDist;
		aim = eye + dir * (best + 8.0f);
		found = true;
	};

	const auto probe = [&](float direction, float rise) {
		probeVec(Vector(std::cos(direction), std::sin(direction), rise));
	};

	// 1. Primary: probe directly toward the closest point on the building's OBB (or world AABB
	//    for emp_eng_map_brush / emp_eng_map_model) so long walls, bridge decks below eye level,
	//    and sloped dam ramps aim cleanly into the nearest hittable brush face.
	if (haveMapBounds)
	{
		const EmpiresMapBrush::Point3D closest = EmpiresMapBrush::ClosestPointOnAabb3D(
			mapMins.x, mapMins.y, mapMins.z, mapMaxs.x, mapMaxs.y, mapMaxs.z,
			eye.x, eye.y, eye.z);
		const Vector toClosest(closest.x - eye.x, closest.y - eye.y, closest.z - eye.z);
		const Vector aimTarget = toClosest.LengthSqr() > 4.0f ? toClosest : (center - eye);
		if (aimTarget.LengthSqr() > 4.0f)
		{
			probeVec(aimTarget);
			const float closestYaw = std::atan2(aimTarget.y, aimTarget.x);
			const float horiz = aimTarget.Length2D();
			const float baseRise = horiz > 4.0f ? (aimTarget.z / horiz) : (aimTarget.z < 0.0f ? -1.0f : 0.0f);
			for (const float yawOffset : {0.0f, -0.3f, 0.3f, -0.65f, 0.65f})
				for (const float riseDelta : {0.0f, -0.35f, 0.35f, -0.8f, 0.8f, -1.25f, 1.25f})
					probe(closestYaw + yawOffset, baseRise + riseDelta);
		}
	}
	else if (collide != nullptr)
	{
		const matrix3x4_t& toWorld = collide->CollisionToWorldTransform();
		Vector localEye, localClosest, worldClosest;
		VectorITransform(eye, toWorld, localEye);
		CalcClosestPointOnAABB(collide->OBBMins(), collide->OBBMaxs(), localEye, localClosest);
		VectorTransform(localClosest, toWorld, worldClosest);
		const Vector toClosest = worldClosest - eye;
		if (toClosest.LengthSqr() > 4.0f)
		{
			probeVec(toClosest);
			const float closestYaw = std::atan2(toClosest.y, toClosest.x);
			const float horiz = toClosest.Length2D();
			const float baseRise = horiz > 4.0f ? (toClosest.z / horiz) : 0.0f;
			for (const float yawOffset : {0.0f, -0.25f, 0.25f, -0.5f, 0.5f})
				for (const float riseDelta : {0.0f, -0.25f, 0.25f, -0.55f})
					probe(closestYaw + yawOffset, baseRise + riseDelta);
		}
	}

	// 2. Secondary: probe around the building center (keeps strictly closer hits if any).
	const float yaw = std::atan2(center.y - eye.y, center.x - eye.x);
	for (const float yawOffset : {0.0f, -0.35f, 0.35f, -0.7f, 0.7f})
		for (const float rise : {0.0f, -0.35f, 0.35f, -0.7f})
			probe(yaw + yawOffset, rise);

	// 3. Inside a barracks: enforce the verified interior aim contract (solid interior
	//    wall, baffle, or ceiling with hit == building within kKitReach; never fire out
	//    an open doorway into empty air).
	if (insideBarracks)
	{
		EmpiresEngineerSurface::InteriorAimRayProbe probes[48];
		std::size_t probeCount = 0;
		auto tryInteriorDir = [&](Vector dir, bool isFloor) {
			if (probeCount >= 48 || VectorNormalize(dir) <= 0.001f)
				return;
			Ray_t ray;
			ray.Init(eye, eye + dir * kReach);
			trace_t hit;
			enginetrace->ClipRayToEntity(ray, MASK_SHOT, building->GetIServerEntity(), &hit);
			if (hit.startsolid || hit.fraction >= 1.0f)
				return;
			trace_t shot;
			enginetrace->TraceRay(ray, MASK_SHOT, blockerFilter, &shot);
			// Strict interior contract: live MASK_SHOT trace MUST terminate on buildingBase
			// itself (never pass through an open doorway to hit worldspawn/empty air).
			if (shot.startsolid || shot.fraction >= 1.0f || shot.m_pEnt != buildingBase)
				return;
			const float hitDist = hit.fraction * kReach;
			EmpiresEngineerSurface::InteriorAimRayProbe& p = probes[probeCount++];
			p.hitsBuilding = true;
			p.isFloorHit = isFloor;
			p.hitDist = hitDist;
			const Vector aimPt = eye + dir * (hitDist + 8.0f);
			p.aimPos = { aimPt.x, aimPt.y, aimPt.z };
		};
		for (int i = 0; i < 8; ++i)
		{
			const float ang = yaw + i * 0.7853982f;
			const float cs = std::cos(ang);
			const float sn = std::sin(ang);
			tryInteriorDir(Vector(cs, sn, 0.0f), false);
			tryInteriorDir(Vector(cs, sn, 0.35f), false);
			tryInteriorDir(Vector(cs, sn, 0.85f), false);
			tryInteriorDir(Vector(cs, sn, -0.35f), false);
			tryInteriorDir(Vector(cs, sn, -0.85f), true);
		}
		tryInteriorDir(Vector(0.0f, 0.0f, 1.0f), false); // solid interior ceiling
		EmpiresEngineerSurface::Point3D interiorBest;
		if (EmpiresEngineerSurface::SelectBestInteriorAimRay(probes, probeCount, interiorBest))
		{
			aim = Vector(interiorBest.x, interiorBest.y, interiorBest.z);
			return true;
		}
		return found;
	}
	return found;
}

bool CBotEmpires::isPointShieldedFromThreat(const Vector& eyePos, const Vector& threatPos,
	edict_t* ignoreThreat) const
{
	if (enginetrace == nullptr || m_pEdict == nullptr || m_pEdict->GetUnknown() == nullptr)
		return false;
	if ((threatPos - eyePos).LengthSqr() < 16.0f * 16.0f)
		return false;
	class CThreatShieldFilter : public CBuildStandTraceFilter
	{
	public:
		CThreatShieldFilter(const IHandleEntity* selfEnt, const IHandleEntity* threatEnt)
			: CBuildStandTraceFilter(selfEnt), m_threat(threatEnt) {}
		bool ShouldHitEntity(IHandleEntity* entity, int mask) override
		{
			if (entity == m_threat)
				return false;
			if (!CBuildStandTraceFilter::ShouldHitEntity(entity, mask))
				return false;
			if (enginetrace != nullptr)
			{
				const ICollideable* col = enginetrace->GetCollideable(entity);
				if (col != nullptr && col->GetCollisionGroup() == COLLISION_GROUP_VEHICLE_CLIP)
					return false;
			}
			// Do not count transient players as permanent cover against enemy fire.
			IServerUnknown* unk = static_cast<IServerUnknown*>(entity);
			IServerNetworkable* net = unk != nullptr ? unk->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
			if (cls != nullptr && std::strcmp(cls, "player") == 0)
				return false;
			return true;
		}
	private:
		const IHandleEntity* m_threat;
	};
	const IHandleEntity* threatHandle = (ignoreThreat != nullptr && !ignoreThreat->IsFree() &&
		ignoreThreat->GetUnknown() != nullptr) ? ignoreThreat->GetUnknown() : nullptr;
	CThreatShieldFilter filter(m_pEdict->GetUnknown(), threatHandle);
	Ray_t ray;
	ray.Init(threatPos, eyePos);
	trace_t tr;
	enginetrace->TraceRay(ray, MASK_SHOT, &filter, &tr);
	return tr.startsolid || tr.fraction < 0.98f;
}

bool CBotEmpires::resolveEmpiresBuildingCoverShelter(edict_t* building, const Vector& threatPos,
	edict_t* threat, EmpiresEngineerSurface::ShelterResolutionResult& outResult)
{
	outResult = EmpiresEngineerSurface::ShelterResolutionResult{};
	if (enginetrace == nullptr || engine == nullptr || building == nullptr || building->IsFree() ||
		building->GetUnknown() == nullptr || m_pEdict == nullptr || m_pEdict->GetUnknown() == nullptr)
		return false;

	EmpiresEngineerSurface::BuildingObb obb;
	float baseZ = 0.0f;
	EmpiresEngineerSurface::BuildingSurfaceKind kind = EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
	if (!BuildEmpiresSurfaceObb(building, obb, baseZ, kind))
		return false;

	bool fullyBuilt = false;
	int hp = 0, maxHp = 0;
	const bool builtKnown = readEmpiresEntityBoolProperty(building, "m_bFullyBuilt", fullyBuilt);
	if (!builtKnown && readEmpiresEntityIntProperty(building, "m_iHealth", hp) &&
		readEmpiresEntityIntProperty(building, "m_iMaxHealth", maxHp) && maxHp > 0 && hp >= maxHp)
		fullyBuilt = true;

	const int buildingEnt = engine->IndexOfEdict(building);
	const int buildingTeam = CClassInterface::getTeam(building);
	const int botTeam = getTeam();
	const Vector here = getOrigin();
	const Vector eyeOffset = getEyePosition() - here;
	const Vector threatEye = threatPos + Vector(0.0f, 0.0f, 48.0f);
	const bool isMapBrush = building->GetClassName() != nullptr &&
		std::strcmp(building->GetClassName(), "emp_eng_map_brush") == 0;
	const bool isMapObject = (kind == EmpiresEngineerSurface::BuildingSurfaceKind::MapObject);
	CBaseEntity* const buildingEntity = building->GetUnknown()->GetBaseEntity();
	CBuildStandTraceFilter filter(m_pEdict->GetUnknown());
	CMapBrushStandTraceFilter mapBrushFilter(m_pEdict->GetUnknown(), building->GetUnknown());
	ITraceFilter* const traceFilter = isMapBrush ? static_cast<ITraceFilter*>(&mapBrushFilter) : &filter;
	ICollideable* const collide = building->GetCollideable();

	const auto standHullClearAt = [&](float x, float y, float groundZ) -> bool
	{
		Ray_t standRay;
		trace_t stHit;
		standRay.Init(Vector(x, y, groundZ + 2.0f), Vector(x, y, groundZ + 3.0f),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		enginetrace->TraceRay(standRay, MASK_PLAYERSOLID, traceFilter, &stHit);
		return !stHit.startsolid && !stHit.allsolid && stHit.fraction >= 1.0f;
	};

	const auto probeDoorAnchor = [&](float ax, float ay, float refZ) -> EmpiresBuildingExit::BarracksEgressAnchorProbe
	{
		EmpiresBuildingExit::BarracksEgressAnchorProbe ap;
		Ray_t downRay;
		trace_t hit;
		downRay.Init(Vector(ax, ay, refZ + 64.0f), Vector(ax, ay, refZ - 160.0f));
		enginetrace->TraceRay(downRay, MASK_PLAYERSOLID, traceFilter, &hit);
		ap.groundStartSolid = hit.startsolid || hit.allsolid;
		ap.groundHit = !ap.groundStartSolid && hit.fraction < 1.0f;
		ap.groundHitSky = hit.DidHit() && ((hit.surface.flags & SURF_SKY) != 0);
		ap.groundZ = hit.endpos.z;
		ap.normalZ = hit.plane.normal.z;
		const float checkZ = ap.groundHit ? ap.groundZ : refZ;
		ap.inWater =
			((enginetrace->GetPointContents(Vector(ax, ay, checkZ + 8.0f)) & MASK_WATER) != 0) ||
			((enginetrace->GetPointContents(Vector(ax, ay, checkZ + 24.0f)) & MASK_WATER) != 0);
		if (!ap.groundHit || ap.groundHitSky || ap.inWater)
			return ap;
		if (!standHullClearAt(ax, ay, ap.groundZ))
			return ap;
		if (RCBotNavMesh::IsLoaded())
		{
			Vector meshPt;
			if (!RCBotNavMesh::ClosestPointOnMesh(Vector(ax, ay, ap.groundZ), 128.0f, meshPt))
				return ap;
			if ((meshPt - Vector(ax, ay, ap.groundZ)).Length2D() > 16.0f &&
				!standHullClearAt(meshPt.x, meshPt.y, meshPt.z))
				return ap;
			ap.standClear = true;
			ap.hasNavMesh = true;
			ap.navAnchor = { meshPt.x, meshPt.y, meshPt.z };
			ap.navCanReachGoal = RCBotNavMesh::CanReachComponent(here, meshPt);
		}
		else
		{
			ap.standClear = true;
			ap.hasNavMesh = true;
			ap.navAnchor = { ax, ay, ap.groundZ };
			ap.navCanReachGoal = true;
		}
		return ap;
	};

	const auto traceHullLeg = [&](float x0, float y0, float z0, float x1, float y1, float z1) -> bool
	{
		const float zSweep = (std::max)(z0, z1) + 2.0f;
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(x0, y0, zSweep), Vector(x1, y1, zSweep),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, traceFilter, &hit);
		bool horizClear = !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
		if (!horizClear && !hit.startsolid && !hit.allsolid && hit.fraction > 0.0f)
		{
			// Allow stepping over a <= 18 HU doorstep/ramp lip while still rejecting walls/baffles.
			Ray_t stepRay;
			trace_t stepHit;
			stepRay.Init(Vector(x0, y0, zSweep + 16.0f), Vector(x1, y1, zSweep + 16.0f),
				Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 56.0f));
			enginetrace->TraceRay(stepRay, MASK_PLAYERSOLID, traceFilter, &stepHit);
			horizClear = !stepHit.startsolid && !stepHit.allsolid && stepHit.fraction >= 1.0f;
		}
		return horizClear;
	};

	const auto probeInteriorSpot = [&](const EmpiresEngineerSurface::Point3D& pt) -> EmpiresEngineerSurface::InteriorSpotProbe
	{
		EmpiresEngineerSurface::InteriorSpotProbe sp;
		Ray_t downRay;
		trace_t ground;
		downRay.Init(Vector(pt.x, pt.y, baseZ + 72.0f), Vector(pt.x, pt.y, baseZ - 96.0f));
		enginetrace->TraceRay(downRay, MASK_PLAYERSOLID, traceFilter, &ground);
		if (ground.startsolid || ground.allsolid || ground.fraction >= 1.0f)
			return sp;
		const bool inWater = (enginetrace->GetPointContents(ground.endpos + Vector(0.0f, 0.0f, 20.0f)) & MASK_WATER) != 0;
		if (inWater || ground.plane.normal.z < 0.72f)
			return sp;
		const float dz = ground.endpos.z - baseZ;
		if (dz < -EmpiresEngineerSurface::kMaxStandSpotDrop || dz > EmpiresEngineerSurface::kMaxStandSpotRise)
			return sp;
		sp.groundValid = true;
		sp.floorZ = ground.endpos.z;
		sp.hullClear = standHullClearAt(pt.x, pt.y, sp.floorZ);
		if (!sp.hullClear)
			return sp;
		const Vector spotEye = Vector(pt.x, pt.y, sp.floorZ) + eyeOffset;
		sp.shieldedFromThreat = isPointShieldedFromThreat(spotEye, threatEye, threat);
		if (!sp.shieldedFromThreat)
			return sp;
		Vector aim = vec3_origin;
		if (findEmpiresKitAim(building, spotEye, aim, false, true))
		{
			sp.hasSolidInteriorAim = true;
			sp.interiorAimPos = { aim.x, aim.y, aim.z };
		}
		return sp;
	};

	const auto insideFootprint = [&](const Vector& p) {
		if (isMapObject || collide == nullptr)
			return false;
		Vector local;
		VectorITransform(p, collide->CollisionToWorldTransform(), local);
		const Vector mins = collide->OBBMins(), maxs = collide->OBBMaxs();
		return local.x > mins.x - 16.0f && local.x < maxs.x + 16.0f && local.y > mins.y - 16.0f &&
			local.y < maxs.y + 16.0f && local.z > mins.z - 72.0f && local.z < maxs.z;
	};

	const float probeHeights[3] = { baseZ + 36.0f, baseZ + 68.0f, baseZ + 14.0f };
	const float wallSteps[3] = { 32.0f, 48.0f, 64.0f };
	const float depthX = (std::max)(96.0f, (std::min)((obb.maxX - obb.minX) * 0.65f, 260.0f));
	const float depthY = (std::max)(96.0f, (std::min)((obb.maxY - obb.minY) * 0.65f, 260.0f));

	const auto probeLeeward = [&](const EmpiresEngineerSurface::SurfaceCandidate& cand) -> EmpiresEngineerSurface::LeewardProbeResult
	{
		EmpiresEngineerSurface::LeewardProbeResult lr;
		const Vector outDir(cand.normalWorldX, cand.normalWorldY, 0.0f);
		const float inwardDepth = (cand.face == 0 || cand.face == 2) ? depthX : depthY;
		auto tryStand = [&](const Vector& guess) -> bool {
			Ray_t down;
			const float topZ = isMapObject ? (guess.z + 80.0f) : (std::min)(guess.z + 44.0f, baseZ + 84.0f);
			const float botZ = isMapObject ? (guess.z - 240.0f) : (baseZ - 160.0f);
			down.Init(Vector(guess.x, guess.y, topZ), Vector(guess.x, guess.y, botZ));
			trace_t ground;
			enginetrace->TraceRay(down, MASK_PLAYERSOLID, traceFilter, &ground);
			if (ground.startsolid || ground.fraction >= 1.0f || ground.m_pEnt == buildingEntity)
				return false;
			const bool inWater = (enginetrace->GetPointContents(ground.endpos + Vector(0.0f, 0.0f, 24.0f)) & MASK_WATER) != 0;
			if (!EmpiresEngineerSurface::IsStandElevationValidForSpan(kind, baseZ, obb.originZ + obb.maxZ,
					ground.endpos.z, ground.plane.normal.z, inWater))
				return false;
			if (insideFootprint(ground.endpos))
				return false;
			if (!standHullClearAt(ground.endpos.x, ground.endpos.y, ground.endpos.z))
				return false;
			Vector aim = vec3_origin;
			const Vector spotEye = ground.endpos + eyeOffset;
			if (!findEmpiresKitAim(building, spotEye, aim))
				return false;
			lr.stand.valid = true;
			lr.stand.standPos = { ground.endpos.x, ground.endpos.y, ground.endpos.z };
			lr.stand.aimPos = { aim.x, aim.y, aim.z };
			lr.stand.groundNormalZ = ground.plane.normal.z;
			lr.stand.inWater = inWater;
			lr.stand.hitsBuilding = true;
			lr.shieldedFromThreat = isPointShieldedFromThreat(spotEye, threatEye, threat);
			return true;
		};
		for (int h = 0; h < 3; ++h)
		{
			const float z = isMapObject ?
				((h == 0) ? (obb.originZ + obb.maxZ - 8.0f) : ((h == 1) ? obb.originZ : (baseZ + 36.0f))) :
				probeHeights[h];
			const Vector wallPt(cand.wallWorld.x, cand.wallWorld.y, z);
			Ray_t inward;
			inward.Init(wallPt + outDir * 96.0f, wallPt - outDir * inwardDepth);
			trace_t wall;
			enginetrace->ClipRayToEntity(inward, MASK_PLAYERSOLID, building->GetIServerEntity(), &wall);
			if (wall.startsolid || wall.fraction >= 1.0f)
				continue;
			for (int s = 0; s < 3; ++s)
			{
				if (tryStand(wall.endpos + outDir * wallSteps[s]))
					return lr;
			}
		}
		tryStand(Vector(cand.wallWorld.x + outDir.x * 26.0f, cand.wallWorld.y + outDir.y * 26.0f, baseZ + 24.0f));
		return lr;
	};

	std::vector<Vector> avoidSpots;
	collectEmpiresBuildingHelperSpots(buildingEnt, avoidSpots);
	std::vector<EmpiresEngineerSurface::Point3D> teammatePts;
	teammatePts.reserve(avoidSpots.size());
	for (const Vector& p : avoidSpots)
		teammatePts.push_back({ p.x, p.y, p.z });
	std::vector<EmpiresEngineerSurface::Point3D> badPts;
	badPts.reserve(m_buildAssign.badSpots.size());
	for (const Vector& p : m_buildAssign.badSpots)
		badPts.push_back({ p.x, p.y, p.z });

	const EmpiresBuildingExit::BarracksObb bObb =
		EmpiresEngineerSurface::ToBarracksExitObb(obb, buildingTeam, buildingEnt);
	const bool alreadyInside = (kind == EmpiresEngineerSurface::BuildingSurfaceKind::Barracks) &&
		EmpiresBuildingExit::IsInsideFriendlyBarracksObb(bObb, botTeam, here.x, here.y, here.z, 0.0f);

	EmpiresEngineerSurface::ShelterResolutionRequest req;
	req.obb = obb;
	req.kind = kind;
	req.botTeam = botTeam;
	req.buildingTeam = buildingTeam;
	req.buildingEntIndex = buildingEnt;
	req.buildingFullyBuilt = fullyBuilt;
	req.botAlreadyInsideBarracks = alreadyInside;
	req.buildingBaseZ = baseZ;
	req.approachPos = { here.x, here.y, here.z };
	req.threatPos = { threatPos.x, threatPos.y, threatPos.z };
	req.vehicleActiveInLane = HasActiveVehicleInBuildingLane(kind, obb);
	req.teammateSpots = teammatePts.empty() ? nullptr : teammatePts.data();
	req.teammateCount = teammatePts.size();
	req.badSpots = badPts.empty() ? nullptr : badPts.data();
	req.badSpotCount = badPts.size();
	req.bannedSectorMask = m_buildAssign.bannedSectorMask;
	req.tieBreakParity = engine->IndexOfEdict(m_pEdict) & 1;

	outResult = EmpiresEngineerSurface::ResolveBuildingCoverShelter(
		req, probeDoorAnchor, traceHullLeg, probeInteriorSpot, probeLeeward);
	return outResult.found;
}

bool CBotEmpires::tryStartEmpiresBuildCoverRelocation(edict_t* building, const Vector& threatPos,
	edict_t* threat, bool hurt)
{
	if (building == nullptr || building->IsFree() || engine == nullptr || m_pSchedules == nullptr || !isAlive())
		return false;
	const float now = engine->Time();
	const bool sameBuilding = m_buildAssign.stage > 0 && m_buildAssign.building.get() == building;
	if (sameBuilding && now < m_buildAssign.cover.nextEvalAt)
		return false;
	EmpiresEngineerSurface::ShelterRelocationInput reloc;
	reloc.hurt = hurt;
	reloc.holdActive = sameBuilding && now < m_buildAssign.cover.shelterHoldUntil;
	reloc.settled = sameBuilding && !m_buildAssign.cover.sprintingToShelter &&
		m_buildAssign.cover.mode != EmpiresEngineerSurface::CoverShelterKind::None &&
		(m_buildAssign.cover.shelterSpot - getOrigin()).Length2D() <= EmpiresEngineerSurface::kShelterSameSpotDist2D;
	if (EmpiresEngineerSurface::ShouldHoldShelter(reloc))
		return false;
	m_buildAssign.cover.nextEvalAt = now + 0.5f;

	EmpiresEngineerSurface::ShelterResolutionResult res;
	if (!resolveEmpiresBuildingCoverShelter(building, threatPos, threat, res))
		return false;
	reloc.shelterShielded = res.shieldedFromThreat;
	reloc.shelterDist2D = (Vector(res.shelterSpot.x, res.shelterSpot.y, res.shelterSpot.z) - getOrigin()).Length2D();
	if (!EmpiresEngineerSurface::ShouldRelocateToShelter(reloc))
	{
		if (sameBuilding)
			m_buildAssign.cover.shelterHoldUntil = now + EmpiresEngineerSurface::kCoverHysteresisSeconds;
		RCBOT_DIAG("[RCBOT2] build-assign cover-stay userid=%d building=%d reason=%s settled=%d shielded=%d dist=%.0f\n",
			engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(building), hurt ? "hurt" : "enemy-los",
			reloc.settled ? 1 : 0, reloc.shelterShielded ? 1 : 0, reloc.shelterDist2D);
		return false;
	}

	// If triggered from standalone nearby ENGINEER_REPAIR (not yet in m_buildAssign), promote cleanly
	// into BUILD_ASSIGNMENT so ownership stays single-owner with zero conflicts.
	if (m_buildAssign.stage == 0 || m_buildAssign.building.get() != building)
	{
		if (m_buildAssign.stage != 0)
			abortEmpiresBuildAssignment("build-cover-replaced");
		m_buildAssign.building = building;
		m_buildAssign.tier = EmpiresPriority::BuildingTier(building->GetClassName(), false, true);
		m_buildAssign.attempts = 0;
		m_buildAssign.start = now;
		m_buildAssign.bestHealth = -1;
		m_buildAssign.progressPos = getOrigin();
		m_buildAssign.escalations = 0;
		m_buildAssign.resetSectorState();
	}
	if (m_engSupport.taskIssued)
	{
		m_engSupport.taskIssued = false;
		m_engSupport.nearby = false;
		m_engSupport.buildingIndex = -1;
		m_engSupport.waypoint = -1;
	}
	if (isEmpiresEngineerRepairActionActive())
		failEmpiresEngineerRepairAction("relocate-to-cover");
	// Clear any competing modes (COVER / SKIRMISH / foot combat engagement) before sprinting.
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::BUILD_ASSIGNMENT, "build-cover-sprint");
	m_footCombat.engaged = false;
	wantToShoot(false);
	if (m_pButtons != nullptr)
	{
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->letGo(IN_ATTACK2);
		m_pButtons->letGo(IN_RELOAD);
		m_pButtons->letGo(IN_DUCK);
	}
	m_iButtons &= ~(IN_ATTACK | IN_ATTACK2 | IN_RELOAD | IN_DUCK);

	m_buildAssign.cover.mode = res.kind;
	m_buildAssign.cover.sprintingToShelter = true;
	m_buildAssign.cover.threatOrigin = threatPos;
	m_buildAssign.cover.threatValidUntil = now + EmpiresEngineerSurface::kCoverThreatMemorySeconds;
	m_buildAssign.cover.shelterHoldUntil = now + EmpiresEngineerSurface::kCoverHysteresisSeconds;
	m_buildAssign.cover.sprintStartedAt = now;
	m_buildAssign.cover.shelterSpot = Vector(res.shelterSpot.x, res.shelterSpot.y, res.shelterSpot.z);
	m_buildAssign.cover.shelterAim = Vector(res.shelterAim.x, res.shelterAim.y, res.shelterAim.z);
	m_buildAssign.cover.doorAnchor = Vector(res.doorAnchor.x, res.doorAnchor.y, res.doorAnchor.z);
	m_buildAssign.cover.interiorWaypointCount = res.interiorWaypointCount;
	m_buildAssign.cover.interiorWaypointIndex = 0;
	for (int i = 0; i < res.interiorWaypointCount && i < EmpiresEngineerSurface::kMaxInteriorWaypoints; ++i)
	{
		m_buildAssign.cover.interiorWaypoints[i] =
			Vector(res.interiorWaypoints[i].x, res.interiorWaypoints[i].y, res.interiorWaypoints[i].z);
	}

	const Vector here = getOrigin();
	EmpiresEngineerSurface::BuildingObb obb;
	float baseZ = 0.0f;
	EmpiresEngineerSurface::BuildingSurfaceKind kind = EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
	const bool alreadyInsideBarracks =
		res.kind == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior &&
		BuildEmpiresSurfaceObb(building, obb, baseZ, kind) &&
		EmpiresBuildingExit::IsInsideFriendlyBarracksObb(
			EmpiresEngineerSurface::ToBarracksExitObb(obb, CClassInterface::getTeam(building), engine->IndexOfEdict(building)),
			getTeam(), here.x, here.y, here.z, 0.0f);

	if (res.kind == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior)
	{
		m_buildAssign.cover.doorwayPhase = !alreadyInsideBarracks;
		m_buildAssign.spot = m_buildAssign.cover.doorwayPhase ?
			m_buildAssign.cover.doorAnchor : m_buildAssign.cover.shelterSpot;
	}
	else
	{
		m_buildAssign.cover.doorwayPhase = false;
		m_buildAssign.spot = m_buildAssign.cover.shelterSpot;
		m_buildAssign.activeFace = res.leewardFace;
		m_buildAssign.activeSector = res.leewardSector;
	}

	m_buildAssign.stage = 1;
	m_buildAssign.requireSpot = true;
	m_buildAssign.nextTry = 0.0f;
	m_buildAssign.progressAt = now;
	m_buildAssign.progressPos = here;
	m_engRepairAction.lastFailIneffectiveBeam = false;
	cancelNavigationAttempt("build-cover-sprint");
	m_pSchedules->freeMemory();
	clearNavigationAttemptCooldownForStartAnchorRetry();
	if (m_buildAssign.cover.mode == EmpiresEngineerSurface::CoverShelterKind::LeewardExterior ||
		m_buildAssign.cover.doorwayPhase)
	{
		queueEmpiresBuildAssignRoute();
	}
	RCBOT_DIAG("[RCBOT2] build-assign cover-sprint userid=%d building=%d reason=%s mode=%s door_phase=%d spot=(%.0f %.0f %.0f) door=(%.0f %.0f %.0f)\n",
		engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(building),
		hurt ? "hurt" : "enemy-los",
		res.kind == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior ? "barracks-interior" : "leeward-exterior",
		m_buildAssign.cover.doorwayPhase ? 1 : 0,
		m_buildAssign.cover.shelterSpot.x, m_buildAssign.cover.shelterSpot.y, m_buildAssign.cover.shelterSpot.z,
		m_buildAssign.cover.doorAnchor.x, m_buildAssign.cover.doorAnchor.y, m_buildAssign.cover.doorAnchor.z);
	return true;
}

void CBotEmpires::collectEmpiresBuildingHelperSpots(int buildingEnt, std::vector<Vector>& out)
{
	if (buildingEnt <= 0 || engine == nullptr || m_pEdict == nullptr || gpGlobals == nullptr)
		return;
	const int team = getTeam();
	edict_t* building = engine->PEntityOfEntIndex(buildingEnt);
	EmpiresEngineerSurface::BuildingObb obb;
	float baseZ = 0.0f;
	EmpiresEngineerSurface::BuildingSurfaceKind kind = EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
	const bool haveObb = building != nullptr && !building->IsFree() &&
		BuildEmpiresSurfaceObb(building, obb, baseZ, kind);

	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || !bot->inUse() || !bot->isAlive() || bot->getEdict() == nullptr ||
			bot->getEdict() == m_pEdict || bot->getTeam() != team)
			continue;
		CBotEmpires* other = static_cast<CBotEmpires*>(bot);
		const Vector otherOrigin = CBotGlobals::entityOrigin(other->getEdict());
		if (other->m_useBuild.target == buildingEnt)
		{
			out.push_back(other->m_useBuild.spot);
			if (other->m_useBuild.inReach || (otherOrigin - other->m_useBuild.spot).Length2D() < 220.0f)
				out.push_back(otherOrigin);
		}
		else if (other->m_buildAssign.stage > 0 && other->m_buildAssign.building.get() != nullptr &&
			engine->IndexOfEdict(other->m_buildAssign.building.get()) == buildingEnt)
		{
			out.push_back(other->m_buildAssign.spot);
			if (other->m_buildAssign.stage >= 2 || (otherOrigin - other->m_buildAssign.spot).Length2D() < 220.0f)
				out.push_back(otherOrigin);
		}
		else if (other->isEmpiresEngineerRepairActionActive() &&
			other->m_engRepairAction.buildingIndex == buildingEnt)
		{
			out.push_back(otherOrigin);
		}
		else if (other->m_engRepairAction.barracks.get() != nullptr &&
			engine->IndexOfEdict(other->m_engRepairAction.barracks.get()) == buildingEnt)
		{
			out.push_back(otherOrigin);
		}
	}

	// Also account for friendly human (or unassigned) on-foot players standing right against
	// this building's OBB surface so we never stack behind them and shoot into their back.
	if (haveObb && playerinfomanager != nullptr)
	{
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || player == m_pEdict)
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(player);
			if (info == nullptr || !info->IsConnected() || info->IsDead() ||
				info->GetTeamIndex() != team || info->IsInAVehicle())
				continue;
			const Vector po = CBotGlobals::entityOrigin(player);
			const EmpiresEngineerSurface::Point3D closest =
				EmpiresEngineerSurface::ClosestPointOnObbWorld(obb, { po.x, po.y, po.z });
			const float dx = po.x - closest.x;
			const float dy = po.y - closest.y;
			if (dx * dx + dy * dy <= 140.0f * 140.0f && std::fabs(po.z - baseZ) <= 96.0f)
				out.push_back(po);
		}
	}
}

bool CBotEmpires::findEmpiresBuildStandSpot(edict_t* building, Vector& spot,
	const std::vector<Vector>* avoidSpots, const std::uint32_t bannedSectorMask,
	const std::uint8_t bannedFaceMask, int* outFace, int* outSector) const
{
	if (outFace != nullptr)
		*outFace = -1;
	if (outSector != nullptr)
		*outSector = -1;
	if (enginetrace == nullptr || building == nullptr || building->IsFree() ||
		building->GetUnknown() == nullptr || m_pEdict == nullptr || m_pEdict->GetUnknown() == nullptr)
		return false;

	EmpiresEngineerSurface::BuildingObb obb;
	float baseZ = 0.0f;
	EmpiresEngineerSurface::BuildingSurfaceKind kind = EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
	if (!BuildEmpiresSurfaceObb(building, obb, baseZ, kind))
		return false;

	const bool isMapBrush = building->GetClassName() != nullptr &&
		std::strcmp(building->GetClassName(), "emp_eng_map_brush") == 0;
	const bool isMapObject = (kind == EmpiresEngineerSurface::BuildingSurfaceKind::MapObject);
	ICollideable* const collide = building->GetCollideable();
	const Vector here = getOrigin();
	const Vector eyeOffset = getEyePosition() - here;
	CBaseEntity* const buildingEntity = building->GetUnknown()->GetBaseEntity();
	CBuildStandTraceFilter filter(m_pEdict->GetUnknown());
	CMapBrushStandTraceFilter mapBrushFilter(m_pEdict->GetUnknown(), building->GetUnknown());
	ITraceFilter* const traceFilter = isMapBrush ? static_cast<ITraceFilter*>(&mapBrushFilter) : &filter;

	int noSurface = 0, noGround = 0, blocked = 0, noAim = 0, inside = 0, badElev = 0;
	int ngSolid = 0, ngMiss = 0, ngSelf = 0;
	const char* ngHitClass = "-";

	const auto insideFootprint = [&](const Vector& p) {
		if (isMapObject || collide == nullptr)
			return false;
		Vector local;
		VectorITransform(p, collide->CollisionToWorldTransform(), local);
		const Vector mins = collide->OBBMins(), maxs = collide->OBBMaxs();
		return local.x > mins.x - 16.0f && local.x < maxs.x + 16.0f && local.y > mins.y - 16.0f &&
			local.y < maxs.y + 16.0f && local.z > mins.z - 72.0f && local.z < maxs.z;
	};

	const auto validateStandPoint = [&](const Vector& standGuess, bool countStats,
		EmpiresEngineerSurface::StandProbeResult& outProbe) -> bool
	{
		Ray_t down;
		const float topZ = isMapObject ? (standGuess.z + 80.0f) :
			(std::min)(standGuess.z + 44.0f, baseZ + 84.0f);
		const float botZ = isMapObject ? (standGuess.z - 240.0f) : (baseZ - 160.0f);
		down.Init(Vector(standGuess.x, standGuess.y, topZ), Vector(standGuess.x, standGuess.y, botZ));
		trace_t ground;
		enginetrace->TraceRay(down, MASK_PLAYERSOLID, traceFilter, &ground);
		if (ground.startsolid || ground.fraction >= 1.0f || ground.m_pEnt == buildingEntity)
		{
			if (countStats)
			{
				++noGround;
				if (ground.startsolid)
					++ngSolid;
				else if (ground.fraction >= 1.0f)
					++ngMiss;
				else
					++ngSelf;
				if (ngHitClass[0] == '-' && ground.m_pEnt != nullptr && servergameents != nullptr)
				{
					edict_t* he = servergameents->BaseEntityToEdict(ground.m_pEnt);
					if (he != nullptr && !he->IsFree() && he->GetClassName() != nullptr)
						ngHitClass = he->GetClassName();
				}
			}
			return false;
		}
		const bool inWater = (enginetrace->GetPointContents(ground.endpos + Vector(0.0f, 0.0f, 24.0f)) & MASK_WATER) != 0;
		if (!EmpiresEngineerSurface::IsStandElevationValidForSpan(kind, baseZ, obb.originZ + obb.maxZ,
				ground.endpos.z, ground.plane.normal.z, inWater))
		{
			if (countStats)
				++badElev;
			return false;
		}
		if (insideFootprint(ground.endpos))
		{
			if (countStats)
				++inside;
			return false;
		}
		Ray_t body;
		body.Init(ground.endpos + Vector(0.0f, 0.0f, 2.0f), ground.endpos + Vector(0.0f, 0.0f, 3.0f),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		trace_t bodyHit;
		enginetrace->TraceRay(body, MASK_PLAYERSOLID, traceFilter, &bodyHit);
		if (bodyHit.startsolid || bodyHit.fraction < 1.0f)
		{
			if (countStats)
				++blocked;
			return false;
		}
		if (isMapObject && RCBotNavMesh::IsLoaded())
		{
			Vector meshPt;
			if (!RCBotNavMesh::ClosestPointOnMesh(ground.endpos, 96.0f, meshPt) ||
				std::fabs(meshPt.z - ground.endpos.z) > 64.0f ||
				!RCBotNavMesh::CanReachComponent(here, meshPt))
			{
				if (countStats)
					++blocked;
				return false;
			}
		}
		Vector aim = vec3_origin;
		if (!findEmpiresKitAim(building, ground.endpos + eyeOffset, aim))
		{
			if (countStats)
				++noAim;
			return false;
		}
		outProbe.valid = true;
		outProbe.standPos = { ground.endpos.x, ground.endpos.y, ground.endpos.z };
		outProbe.aimPos = { aim.x, aim.y, aim.z };
		outProbe.groundNormalZ = ground.plane.normal.z;
		outProbe.inWater = inWater;
		outProbe.hitsBuilding = true;
		return true;
	};

	const float probeHeights[3] = { baseZ + 36.0f, baseZ + 68.0f, baseZ + 14.0f };
	const float wallSteps[3] = { 32.0f, 48.0f, 64.0f };
	const float depthX = (std::max)(96.0f, (std::min)((obb.maxX - obb.minX) * 0.65f, 260.0f));
	const float depthY = (std::max)(96.0f, (std::min)((obb.maxY - obb.minY) * 0.65f, 260.0f));

	auto probeCandidate = [&](const EmpiresEngineerSurface::SurfaceCandidate& cand) -> EmpiresEngineerSurface::StandProbeResult
	{
		EmpiresEngineerSurface::StandProbeResult res;
		const Vector outDir(cand.normalWorldX, cand.normalWorldY, 0.0f);
		const float inwardDepth = (cand.face == 0 || cand.face == 2) ? depthX : depthY;
		bool anySurface = false;
		const int surfaceMask = isMapObject ? MASK_SHOT : MASK_PLAYERSOLID;
		for (int h = 0; h < 3; ++h)
		{
			const float z = isMapObject ?
				((h == 0) ? (obb.originZ + obb.maxZ - 8.0f) : ((h == 1) ? obb.originZ : (baseZ + 36.0f))) :
				probeHeights[h];
			const Vector wallPt(cand.wallWorld.x, cand.wallWorld.y, z);
			Ray_t inward;
			inward.Init(wallPt + outDir * 96.0f, wallPt - outDir * inwardDepth);
			trace_t wall;
			enginetrace->ClipRayToEntity(inward, surfaceMask, building->GetIServerEntity(), &wall);
			if (wall.startsolid || wall.fraction >= 1.0f)
				continue;
			anySurface = true;
			for (int s = 0; s < 3; ++s)
			{
				const Vector standGuess = wall.endpos + outDir * wallSteps[s];
				if (validateStandPoint(standGuess, h == 0 && s == 0, res))
					return res;
			}
		}
		// Fallback right outside the OBB face (handles aprons/recessed frames and bridge abutments
		// where the physical surface lies just inside the OBB boundary but still within 92 HU kit reach).
		if (isMapObject)
		{
			const Vector topEdgeStand(cand.wallWorld.x + outDir.x * 26.0f,
				cand.wallWorld.y + outDir.y * 26.0f, obb.originZ + obb.maxZ - 8.0f);
			if (validateStandPoint(topEdgeStand, !anySurface, res))
				return res;
		}
		const Vector obbEdgeStand(cand.wallWorld.x + outDir.x * 26.0f, cand.wallWorld.y + outDir.y * 26.0f, baseZ + 24.0f);
		if (validateStandPoint(obbEdgeStand, !anySurface && !isMapObject, res))
			return res;
		if (!anySurface)
			++noSurface;
		return res;
	};

	std::vector<EmpiresEngineerSurface::Point3D> teammatePts;
	if (avoidSpots != nullptr)
	{
		teammatePts.reserve(avoidSpots->size());
		for (const Vector& p : *avoidSpots)
			teammatePts.push_back({ p.x, p.y, p.z });
	}
	std::vector<EmpiresEngineerSurface::Point3D> badPts;
	badPts.reserve(m_buildAssign.badSpots.size());
	for (const Vector& p : m_buildAssign.badSpots)
		badPts.push_back({ p.x, p.y, p.z });

	EmpiresEngineerSurface::StandSpotSelectionRequest req;
	req.obb = obb;
	req.kind = kind;
	req.approachPos = { here.x, here.y, here.z };
	req.buildingBaseZ = baseZ;
	req.vehicleActiveInLane = HasActiveVehicleInBuildingLane(kind, obb);
	req.teammateSpots = teammatePts.empty() ? nullptr : teammatePts.data();
	req.teammateCount = teammatePts.size();
	req.badSpots = badPts.empty() ? nullptr : badPts.data();
	req.badSpotCount = badPts.size();
	req.bannedSectorMask = bannedSectorMask;
	req.bannedFaceMask = bannedFaceMask;
	req.tieBreakParity = engine != nullptr ? (engine->IndexOfEdict(m_pEdict) & 1) : 0;

	const EmpiresEngineerSurface::StandSpotSelectionResult sel =
		EmpiresEngineerSurface::SelectBestSurfaceStandSpot(req, probeCandidate);
	if (sel.found)
	{
		spot = Vector(sel.standPos.x, sel.standPos.y, sel.standPos.z);
		if (outFace != nullptr)
			*outFace = sel.face;
		if (outSector != nullptr)
			*outSector = sel.sector;
		return true;
	}

	// Radial fallback strictly for irregular/concave map brush/model buildables.
	if (isMapObject)
	{
		const Vector center(obb.originX, obb.originY, obb.originZ);
		const float outer = std::sqrt(obb.maxX * obb.maxX + obb.maxY * obb.maxY) + 200.0f;
		const float radialZ[3] = { obb.originZ + obb.maxZ - 8.0f, obb.originZ, baseZ + 24.0f };
		float bestDist = (std::numeric_limits<float>::max)();
		bool radialFound = false;
		for (int i = 0; i < 32; ++i)
		{
			const float angle = i * (6.28318530718f / 32.0f);
			const Vector dir(std::cos(angle), std::sin(angle), 0.0f);
			for (int h = 0; h < 3; ++h)
			{
				Ray_t inward;
				inward.Init(Vector(center.x + dir.x * outer, center.y + dir.y * outer, radialZ[h]),
					Vector(center.x, center.y, radialZ[h]));
				trace_t wall;
				enginetrace->ClipRayToEntity(inward, MASK_SHOT, building->GetIServerEntity(), &wall);
				if (wall.startsolid || wall.fraction >= 1.0f)
					continue;
				for (int s = 0; s < 3; ++s)
				{
					EmpiresEngineerSurface::StandProbeResult pr;
					if (!validateStandPoint(wall.endpos + dir * wallSteps[s], false, pr))
						continue;
					const Vector candPos(pr.standPos.x, pr.standPos.y, pr.standPos.z);
					bool bad = false;
					for (const Vector& bs : m_buildAssign.badSpots)
						if ((candPos - bs).Length2D() < 150.0f)
							bad = true;
					if (bad)
						continue;
					float score = (candPos - here).Length2D();
					if (avoidSpots != nullptr)
					{
						for (const Vector& taken : *avoidSpots)
							if ((candPos - taken).Length2D() < EmpiresEngineerSurface::kMinTeammateSpacing)
								score += 2000.0f;
					}
					if (score < bestDist)
					{
						bestDist = score;
						spot = candPos;
						radialFound = true;
					}
					break;
				}
			}
		}
		if (radialFound)
			return true;
	}

	RCBOT_DIAG("[RCBOT2] build-assign result=REJECT reason=no-standing-spot building=%d no_surface=%d no_ground=%d(solid=%d,miss=%d,self=%d,hit=%s) bad_elev=%d blocked=%d no_aim=%d inside=%d\n",
		engine->IndexOfEdict(building), noSurface, noGround, ngSolid, ngMiss, ngSelf, ngHitClass, badElev, blocked, noAim, inside);
	return false;
}

void CBotEmpires::queueEmpiresBuildAssignRoute()
{
	const Vector here = getOrigin();
	CBotSchedule* route = new CBotSchedule();
	route->addTask(new CFindPathTask(m_buildAssign.spot));
	route->addTask(new CMoveToTask(m_buildAssign.spot));
	m_pSchedules->addFront(route);
	RCBOT_DIAG("[RCBOT2] build-assign route from=(%.0f %.0f %.0f)\n", here.x, here.y, here.z);
}

// Commander "Guard unit" (m_iCommandType 4, target entity in
// m_iCommandTarget[0]; reverse-engineering/notes/commander-order-types.md).
// An Engineer guarding a damaged friendly building goes and repairs it with
// the existing build-assignment flow. The order itself stays set by the game.
// Test-only: lower a building's health so a test Guard order has work to do.
void CBotEmpires::damageEmpiresTestGuardBuilding(int entIndex)
{
	if (engine == nullptr || entIndex <= 0 || entIndex >= engine->GetEntityCount())
		return;
	edict_t* building = engine->PEntityOfEntIndex(entIndex);
	ServerClass* serverClass = building != nullptr && !building->IsFree() &&
		building->GetNetworkable() != nullptr ? building->GetNetworkable()->GetServerClass() : nullptr;
	if (serverClass == nullptr)
		return;
	CClassInterfaceValue healthValue(serverClass->m_pNetworkName, "m_iHealth", 0);
	healthValue.findOffset();
	int* health = healthValue.getIntPointer(building);
	if (health != nullptr)
	{
		*health = 100;
		RCBOT_DIAG("[RCBOT2] guard-order test damaged building %d to 100\n", entIndex);
		return;
	}
	// Vehicles / Command Vehicles expose m_iHealth via datamap rather than SendProp.
	CBaseEntity* base = building->GetUnknown() != nullptr ? building->GetUnknown()->GetBaseEntity() : nullptr;
	const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	const unsigned hpOff = map != nullptr ? UTIL_FindInDataMap(map, "m_iHealth") : 0;
	if (hpOff == 0)
		return;
	int* dmHealth = reinterpret_cast<int*>(reinterpret_cast<char*>(base) + hpOff);
	const int nextHp = (*dmHealth > 60) ? (*dmHealth - 40) : 100;
	*dmHealth = nextHp;
	building->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
	RCBOT_DIAG("[RCBOT2] guard-order test damaged vehicle %d to %d\n", entIndex, nextHp);
}

void CBotEmpires::tickEmpiresGuardOrder()
{
	constexpr int kGuardType = 4;
	if (engine == nullptr || m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsFakeClient() || !isAlive())
		return;
	const float now = engine->Time();
	if (now < m_guardOrder.nextCheck)
		return;
	m_guardOrder.nextCheck = now + (m_buildAssign.stage != 0 ? 1.0f : 3.0f);

	int commandType = -1;
	if (m_guardOrder.testTarget > 0)
		commandType = kGuardType;
	else if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", commandType) ||
		commandType != kGuardType)
	{
		m_guardOrder.loggedTarget = -1;
		return;
	}
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classPropertyName) ||
		classId != EMP_CLASS_ENGINEER)
		return;

	// m_iCommandTarget is an int[32]; element 0 sits 0x10 behind m_iCommandType.
	int targetIndex = m_guardOrder.testTarget;
	if (targetIndex <= 0)
		targetIndex = ReadEmpiresCommandTargetIndex(m_pEdict);
	edict_t* primaryTarget = (targetIndex > 0 && gpGlobals != nullptr && targetIndex < gpGlobals->maxEntities) ?
		engine->PEntityOfEntIndex(targetIndex) : nullptr;
	Vector anchor = vec3_origin;
	bool anchorValid = false;
	if (primaryTarget != nullptr && !primaryTarget->IsFree())
	{
		anchor = EmpiresBuildingWorldPos(primaryTarget);
		anchorValid = anchor.IsValid();
	}
	else if (readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", anchor) &&
		anchor.IsValid() && anchor.LengthSqr() > 1.0f)
	{
		anchorValid = true;
	}
	if (!anchorValid)
		return;

	auto isRepairableFriendlyInLeash = [&](edict_t* cand, int& outHp, int& outMax) -> bool {
		if (cand == nullptr || cand->IsFree())
			return false;
		const char* cls = cand->GetClassName();
		if (cls == nullptr)
			return false;
		const bool isBuilding = std::strncmp(cls, "emp_building", 12) == 0 &&
			std::strstr(cls, "physbox") == nullptr && std::strstr(cls, "panel") == nullptr;
		const bool isMapBuildable = std::strcmp(cls, "emp_eng_map_brush") == 0 ||
			std::strcmp(cls, "emp_eng_map_model") == 0;
		const bool isEngWall = std::strcmp(cls, "emp_eng_walls") == 0;
		if (!isBuilding && !isMapBuildable && !isEngWall)
			return false;
		const int cTeam = CClassInterface::getTeam(cand);
		if (cTeam != getTeam() && !(isMapBuildable && cTeam == 0))
			return false;
		return readEmpiresEntityIntProperty(cand, "m_iHealth", outHp) &&
			readEmpiresEntityIntProperty(cand, "m_iMaxHealth", outMax) &&
			outMax > 0 && outHp < outMax && (!isMapBuildable || outHp > 0);
	};

	const EmpiresPriority::GuardLeashProfile guardProfile =
		EmpiresPriority::LeashProfileForGuardTarget(classifyEmpiresGuardTarget(targetIndex));
	const float guardRepairLeash = guardProfile.combatLeashRadius;
	edict_t* target = nullptr;
	int health = -1, maxHealth = -1;
	if (primaryTarget != nullptr && isRepairableFriendlyInLeash(primaryTarget, health, maxHealth))
	{
		target = primaryTarget;
	}
	else if (gpGlobals != nullptr)
	{
		// Wave 2 / Wave 4: Engineers under Guard repair/build unfinished or damaged friendly structures
		// within the target-typed Guard leash (500 HU for buildings, 260 HU for human infantry, 420 HU for vehicles).
		float bestDist = guardRepairLeash + 1.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* cand = engine->PEntityOfEntIndex(i);
			int h = -1, mh = -1;
			if (!isRepairableFriendlyInLeash(cand, h, mh))
				continue;
			const float d = EmpiresBuildingDistance2D(cand, anchor);
			if (d <= guardRepairLeash && d < bestDist)
			{
				bestDist = d;
				target = cand;
				health = h;
				maxHealth = mh;
			}
		}
	}
	if (target == nullptr)
		return;
	const int chosenIndex = engine->IndexOfEdict(target);
	// The commander's guard order replaces the bot's own building job: the bot finished a turret
	// first (43 s) and looked as if it ignored the order (human test 15.11., run 20261115-130758).
	if (m_buildAssign.stage != 0)
	{
		if (m_buildAssign.building.get() == target)
			return;
		// Keep repairing if we're already repairing another valid structure inside this guard leash,
		// unless the primary guarded target itself now needs repair.
		edict_t* cur = m_buildAssign.building.get();
		if (target != primaryTarget && cur != nullptr && !cur->IsFree() &&
			EmpiresBuildingDistance2D(cur, anchor) <= guardRepairLeash)
			return;
		RCBOT_DIAG("[RCBOT2] guard-order replaces userid=%d old=%d new=%d\n", engine->GetPlayerUserId(m_pEdict),
			cur != nullptr ? engine->IndexOfEdict(cur) : -1, chosenIndex);
		abortEmpiresBuildAssignment("guard-order-replaced");
		cancelNavigationAttempt("guard-order-replaced");
		if (m_pSchedules != nullptr)
			m_pSchedules->freeMemory();
	}
	const bool started = requestEmpiresBuildAssignment(target, EmpiresPriority::TIER_EMERGENCY);
	if (m_guardOrder.loggedTarget != chosenIndex)
	{
		m_guardOrder.loggedTarget = chosenIndex;
		RCBOT_DIAG("[RCBOT2] guard-order userid=%d target=%d class=%s health=%d/%d started=%d\n",
			engine->GetPlayerUserId(m_pEdict), chosenIndex, target->GetClassName(),
			health, maxHealth, started ? 1 : 0);
	}
}

void CBotEmpires::tickEmpiresBuildAssignment()
{
	if (m_buildAssign.stage == 0 || engine == nullptr)
		return;

	const float now = engine->Time();
	const float elapsed = now - m_buildAssign.start;
	edict_t* building = m_buildAssign.building.get();
	int health = -1;
	int maxHealth = -1;
	const bool readable = building != nullptr && !building->IsFree() &&
		readEmpiresEntityIntProperty(building, "m_iHealth", health) &&
		readEmpiresEntityIntProperty(building, "m_iMaxHealth", maxHealth);
	const char* const bClass = building != nullptr && !building->IsFree() ? building->GetClassName() : nullptr;
	const bool isMapBrush = bClass != nullptr && std::strcmp(bClass, "emp_eng_map_brush") == 0;
	const bool isMapObj = EmpiresIsMapBuildableClass(bClass);

	const auto finish = [&](const char* result)
	{
		const float endDist = building != nullptr && !building->IsFree() ?
			EmpiresBuildingDistance2D(building, getOrigin()) : -1.0f;
		RCBOT_DIAG("[RCBOT2] build-assign result=%s userid=%d elapsed=%.1f attempts=%d health=%d max_health=%d distance=%.1f\n",
			result, engine->GetPlayerUserId(m_pEdict), elapsed, m_buildAssign.attempts, health, maxHealth, endDist);
		if (isMapBrush && building != nullptr && !building->IsFree())
		{
			if (std::strcmp(result, "COMPLETE") == 0)
			{
				RCBotNavMesh::NotifyMapBrushBuilt(building);
				RCBOT_DIAG("[RCBOT2] map-brush built userid=%d brush=%d hp=%d/%d\n",
					engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(building), health, maxHealth);
			}
			else if (std::strcmp(result, "FAIL_STALL") == 0 ||
				std::strcmp(result, "FAIL_THREAT") == 0 ||
				std::strcmp(result, "FAIL_ATTEMPTS") == 0 ||
				std::strcmp(result, "FAIL_TIMEOUT") == 0 ||
				std::strcmp(result, "FAIL_DISABLED") == 0)
			{
				m_buildAssign.mapBrushCooldowns.Record(engine->IndexOfEdict(building), now);
			}
		}
		if (isEmpiresEngineerRepairActionActive())
		{
			if (std::strcmp(result, "COMPLETE") == 0)
				completeEmpiresEngineerRepairAction(health, maxHealth, "build-assign-complete");
			else
				failEmpiresEngineerRepairAction("build-assign-ended");
		}
		completeEmpiresRefineryTurretHandoff(building, std::strcmp(result, "COMPLETE") == 0, health, maxHealth);
		m_buildAssign.stage = 0;
		m_buildAssign.building = nullptr;
		m_buildAssign.resetSectorState();
	};

	if (!readable)
	{
		finish("FAIL_INVALID");
		return;
	}
	if (isMapObj && health <= 0)
	{
		finish("FAIL_DISABLED");
		return;
	}
	if (!isAlive())
	{
		m_buildAssign.progressAt = now; // dead time is no stall
		return;
	}
	if (m_hurtCover.coverScheduleActive ||
		(m_pSchedules != nullptr && m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT)))
	{
		const bool buildWorkPreemptsCover = EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
			m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
			(m_buildAssign.spot - getOrigin()).Length2D());
		if (m_pSchedules != nullptr && m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT))
		{
			const bool coverExpired = m_hurtCover.meshCoverUntil > 0.0f && gpGlobals != nullptr &&
				(gpGlobals->curtime >= m_hurtCover.meshCoverUntil ||
				 (rcbot_empires_navmesh_hurt_cover.GetBool() &&
				  EmpiresSkirmishLogic::ShouldEndHurtCover(0.0f, false, 0.0f, 1.0f, buildWorkPreemptsCover)));
			if (!coverExpired)
			{
				m_buildAssign.progressAt = now; // brief hurt cover on the long walk is no stall
				return;
			}
			m_pSchedules->removeSchedule(SCHED_GOOD_HIDE_SPOT);
			cancelNavigationAttempt("cover-ended");
		}
		if (m_hurtCover.coverScheduleActive)
		{
			RCBOT_DIAG("[RCBOT2] cover end userid=%d result=alive hp=%d\n",
				engine->GetPlayerUserId(m_pEdict),
				m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : -1);
			m_hurtCover.meshCoverUntil = 0.0f;
			m_hurtCover.coverScheduleActive = false;
		}
	}
	if (health >= maxHealth)
	{
		finish("COMPLETE");
		return;
	}
	if (elapsed > 480.0f) // emergency cap; stalls end far earlier below
	{
		finish("FAIL_TIMEOUT");
		return;
	}
	// A human notices when the work does not move on (TODO 3.26): Crossroads run 20261120-201110,
	// engineer pressed against the radar for 8 min; Palmbay 205131, three repair tries from one spot
	// without a health gain. Health gain, verified contact under fire, or movement is progress;
	// an ineffective beam immediately bans this perimeter sector and rotates to another edge.
	const int buildingEnt = engine->IndexOfEdict(building);
	EmpiresEngineerSurface::BuildingObb buildingObb;
	float buildingBaseZ = 0.0f;
	EmpiresEngineerSurface::BuildingSurfaceKind buildingKind =
		EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
	const bool haveBuildingObb = BuildEmpiresSurfaceObb(building, buildingObb, buildingBaseZ, buildingKind);

	const auto rotateAfterStall = [&](const char* reasonLabel, const bool checkVehicleThreat) -> bool
	{
		const Vector here = getOrigin();
		++m_buildAssign.escalations;
		const Vector buildingAt = EmpiresBuildingWorldPos(building);
		const float vehicleHere = checkVehicleThreat ? EmpiresThreatAt(getTeam(), here, true) : 0.0f;
		const float vehicleSite = checkVehicleThreat ? EmpiresThreatAt(getTeam(), buildingAt, true) : 0.0f;
		const bool vehicleBlock = checkVehicleThreat &&
			(std::max)(vehicleHere, vehicleSite) >= EmpiresThreatMap::kVehicleBlockThreshold;
		if (haveBuildingObb)
		{
			EmpiresEngineerSurface::BanFailedSector(buildingObb, { here.x, here.y, here.z },
				m_buildAssign.bannedSectorMask, m_buildAssign.bannedFaceMask);
			EmpiresEngineerSurface::BanFailedSector(buildingObb,
				{ m_buildAssign.spot.x, m_buildAssign.spot.y, m_buildAssign.spot.z },
				m_buildAssign.bannedSectorMask, m_buildAssign.bannedFaceMask);
		}
		RCBOT_DIAG("[RCBOT2] stall-escalate who=engineer userid=%d stage=%d reason=%s building=%d health=%d/%d pos=(%.0f %.0f %.0f) spot=(%.0f %.0f %.0f) vthreat=%.1f/%.1f banned_faces=0x%x banned_sectors=0x%x\n",
			engine->GetPlayerUserId(m_pEdict), m_buildAssign.escalations,
			vehicleBlock ? "enemy-vehicle" : reasonLabel,
			buildingEnt, health, maxHealth, here.x, here.y, here.z,
			m_buildAssign.spot.x, m_buildAssign.spot.y, m_buildAssign.spot.z, vehicleHere, vehicleSite,
			unsigned(m_buildAssign.bannedFaceMask), unsigned(m_buildAssign.bannedSectorMask));
		if (vehicleBlock)
		{
			EmpiresThreatMarkVehicleBlock(getTeam(), buildingEnt,
				vehicleHere >= vehicleSite ? here : buildingAt);
			if (isEmpiresEngineerRepairActionActive())
				failEmpiresEngineerRepairAction("build-assign-enemy-vehicle");
			cancelNavigationAttempt("build-assign-enemy-vehicle");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			finish("FAIL_THREAT");
			return true;
		}
		m_buildAssign.badSpots.push_back(here);
		m_buildAssign.badSpots.push_back(m_buildAssign.spot);
		std::vector<Vector> avoidSpots;
		collectEmpiresBuildingHelperSpots(buildingEnt, avoidSpots);
		Vector spot = vec3_origin;
		int newFace = -1;
		int newSector = -1;
		if (m_buildAssign.escalations >= 4 || !findEmpiresBuildStandSpot(building, spot,
			avoidSpots.empty() ? nullptr : &avoidSpots,
			m_buildAssign.bannedSectorMask, m_buildAssign.bannedFaceMask, &newFace, &newSector))
		{
			if (isEmpiresEngineerRepairActionActive())
				failEmpiresEngineerRepairAction("build-assign-stalled");
			finish("FAIL_STALL");
			return true;
		}
		if (isEmpiresEngineerRepairActionActive())
			failEmpiresEngineerRepairAction("build-assign-new-spot");
		cancelNavigationAttempt("build-assign-new-spot");
		if (m_pSchedules != nullptr)
			m_pSchedules->freeMemory();
		m_buildAssign.spot = spot;
		m_buildAssign.activeFace = newFace;
		m_buildAssign.activeSector = newSector;
		m_buildAssign.stage = 1;
		m_buildAssign.attempts = 0;
		m_buildAssign.nextTry = 0.0f;
		m_buildAssign.requireSpot = true;
		m_buildAssign.progressPos = here;
		m_buildAssign.progressAt = now;
		clearNavigationAttemptCooldownForStartAnchorRetry();
		queueEmpiresBuildAssignRoute();
		return true;
	};

	// Etappe B1 (2/3): Immediate sector rotation after a verified ineffective-beam failure
	// (no 4x retries at the exact same dead spot like Rainbowroad NF-VF #211).
	if (!isEmpiresEngineerRepairActionActive() &&
		m_engRepairAction.state == EmpiresEngineerRepairActionState::FAILED &&
		m_engRepairAction.lastFailIneffectiveBeam &&
		m_engRepairAction.buildingIndex == buildingEnt)
	{
		m_engRepairAction.lastFailIneffectiveBeam = false;
		if (rotateAfterStall("ineffective-beam-rotate", false))
			return;
	}

	{
		const Vector here = getOrigin();
		const bool activeVerifiedRepair = isEmpiresEngineerRepairActionActive() &&
			m_engRepairAction.buildingIndex == buildingEnt && m_engRepairAction.verifiedContact;
		if (health > m_buildAssign.bestHealth || activeVerifiedRepair ||
			(here - m_buildAssign.progressPos).Length2D() > 150.0f)
		{
			m_buildAssign.bestHealth = (std::max)(m_buildAssign.bestHealth, health);
			m_buildAssign.progressPos = here;
			m_buildAssign.progressAt = now;
		}
		else if (now - m_buildAssign.progressAt > 20.0f)
		{
			const bool working = m_buildAssign.stage == 2;
			if (rotateAfterStall(working ? "no-health-gain" : "no-movement", true))
				return;
		}
	}
	// Etappe B1 (3/3): Active under-fire cover relocation sprint (Barracks interior doorway ->
	// behind baffle, or Leeward exterior backside). Runs cleanly under BUILD_ASSIGNMENT with
	// legitimized kSpeed and stops sprint cleanly on arrival before starting eng_kit repair.
	if (m_buildAssign.cover.sprintingToShelter)
	{
		const Vector here = getOrigin();
		m_buildAssign.progressAt = now;
		if (now - m_buildAssign.cover.sprintStartedAt > 10.0f)
		{
			const bool wasInterior =
				(m_buildAssign.cover.mode == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior);
			m_buildAssign.cover.sprintingToShelter = false;
			if (wasInterior)
			{
				// Interior doorway blocked dynamically: fall back to leeward exterior backside.
				m_buildAssign.cover.mode = EmpiresEngineerSurface::CoverShelterKind::None;
				EmpiresEngineerSurface::ShelterResolutionResult leeRes;
				if (haveBuildingObb)
				{
					// Resolve leeward directly via normal stand-spot fallback if interior stalled.
					std::vector<Vector> avoidSpots;
					collectEmpiresBuildingHelperSpots(buildingEnt, avoidSpots);
					Vector fallbackSpot = vec3_origin;
					if (findEmpiresBuildStandSpot(building, fallbackSpot,
						avoidSpots.empty() ? nullptr : &avoidSpots,
						m_buildAssign.bannedSectorMask, m_buildAssign.bannedFaceMask))
					{
						m_buildAssign.spot = fallbackSpot;
						m_buildAssign.requireSpot = true;
						cancelNavigationAttempt("build-cover-timeout");
						if (m_pSchedules != nullptr)
							m_pSchedules->freeMemory();
						queueEmpiresBuildAssignRoute();
					}
				}
			}
			else
			{
				m_buildAssign.cover.mode = EmpiresEngineerSurface::CoverShelterKind::None;
			}
		}
		else if (m_buildAssign.cover.mode == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior)
		{
			const bool insideNow = haveBuildingObb &&
				EmpiresBuildingExit::IsInsideFriendlyBarracksObb(
					EmpiresEngineerSurface::ToBarracksExitObb(buildingObb, CClassInterface::getTeam(building), buildingEnt),
					getTeam(), here.x, here.y, here.z, 0.0f);
			if (m_buildAssign.cover.doorwayPhase &&
				(insideNow || (m_buildAssign.cover.doorAnchor - here).Length2D() <= 68.0f))
			{
				m_buildAssign.cover.doorwayPhase = false;
				m_buildAssign.cover.interiorWaypointIndex = 0;
				m_buildAssign.spot = m_buildAssign.cover.shelterSpot;
				cancelNavigationAttempt("barracks-interior-enter");
				if (m_pSchedules != nullptr)
					m_pSchedules->freeMemory();
			}
			if (m_buildAssign.cover.doorwayPhase)
			{
				const Vector toDoor = m_buildAssign.cover.doorAnchor - here;
				if (m_pSchedules == nullptr || m_pSchedules->isEmpty())
				{
					if (toDoor.Length2D() <= 180.0f && std::fabs(toDoor.z) <= 48.0f)
						setMoveTo(m_buildAssign.cover.doorAnchor);
					else if (now >= m_buildAssign.nextTry)
					{
						m_buildAssign.nextTry = now + 1.5f;
						clearNavigationAttemptCooldownForStartAnchorRetry();
						queueEmpiresBuildAssignRoute();
					}
				}
				return;
			}
			// Past the doorway anchor: sprint directly through verified player-hull interior waypoints.
			while (m_buildAssign.cover.interiorWaypointIndex + 1 < m_buildAssign.cover.interiorWaypointCount &&
				(m_buildAssign.cover.interiorWaypoints[m_buildAssign.cover.interiorWaypointIndex] - here).Length2D() <= 48.0f)
			{
				++m_buildAssign.cover.interiorWaypointIndex;
			}
			const Vector targetWp = (m_buildAssign.cover.interiorWaypointCount > 0 &&
				m_buildAssign.cover.interiorWaypointIndex < m_buildAssign.cover.interiorWaypointCount) ?
				m_buildAssign.cover.interiorWaypoints[m_buildAssign.cover.interiorWaypointIndex] :
				m_buildAssign.cover.shelterSpot;
			const float distToShelter = (m_buildAssign.cover.shelterSpot - here).Length2D();
			Vector interiorAim = m_buildAssign.cover.shelterAim;
			if (distToShelter <= 56.0f && insideNow &&
				findEmpiresKitAim(building, getEyePosition(), interiorAim, false, true))
			{
				m_buildAssign.cover.sprintingToShelter = false;
				m_buildAssign.cover.shelterHoldUntil = now + EmpiresEngineerSurface::kCoverHysteresisSeconds;
				m_buildAssign.requireSpot = false;
				m_buildAssign.kitAim = interiorAim;
				haltEmpiresFootLocomotion("build-cover-arrived");
				RCBOT_DIAG("[RCBOT2] build-assign cover-arrived userid=%d building=%d mode=barracks-interior pos=(%.0f %.0f %.0f)\n",
					engine->GetPlayerUserId(m_pEdict), buildingEnt, here.x, here.y, here.z);
			}
			else
			{
				if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
					m_pSchedules->freeMemory();
				setMoveTo(targetWp);
				return;
			}
		}
		else
		{
			// LeewardExterior cover sprint along verified external NavMesh route.
			const Vector toShelter = m_buildAssign.cover.shelterSpot - here;
			Vector leeAim = m_buildAssign.cover.shelterAim;
			const float shelterDist = toShelter.Length2D();
			const bool shieldedHere = shelterDist <= EmpiresEngineerSurface::kShelterSameSpotDist2D &&
				isPointShieldedFromThreat(getEyePosition(),
					m_buildAssign.cover.threatOrigin + Vector(0.0f, 0.0f, 48.0f), m_pEnemy.get());
			if (EmpiresEngineerSurface::HasArrivedAtShelter(shelterDist, shieldedHere,
					now - m_buildAssign.cover.sprintStartedAt) &&
				findEmpiresKitAim(building, getEyePosition(), leeAim))
			{
				m_buildAssign.cover.sprintingToShelter = false;
				m_buildAssign.cover.shelterHoldUntil = now + EmpiresEngineerSurface::kCoverHysteresisSeconds;
				m_buildAssign.requireSpot = false;
				m_buildAssign.kitAim = leeAim;
				haltEmpiresFootLocomotion("build-cover-arrived");
				RCBOT_DIAG("[RCBOT2] build-assign cover-arrived userid=%d building=%d mode=leeward-exterior pos=(%.0f %.0f %.0f) dist=%.0f shielded=%d\n",
					engine->GetPlayerUserId(m_pEdict), buildingEnt, here.x, here.y, here.z, shelterDist, shieldedHere ? 1 : 0);
			}
			else
			{
				if (m_pSchedules == nullptr || m_pSchedules->isEmpty())
				{
					if (toShelter.Length2D() <= 200.0f && std::fabs(toShelter.z) <= 48.0f)
						setMoveTo(m_buildAssign.cover.shelterSpot);
					else if (now >= m_buildAssign.nextTry)
					{
						m_buildAssign.nextTry = now + 1.5f;
						clearNavigationAttemptCooldownForStartAnchorRetry();
						queueEmpiresBuildAssignRoute();
					}
				}
				return;
			}
		}
	}

	// Etappe B1 (3/3): Detect exposed direct enemy LOS (even before taking a fatal hit) while
	// approaching near or repairing the building, and sprint into Barracks interior / Leeward cover.
	if (now >= m_buildAssign.cover.nextEvalAt &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
		!m_pEnemy.get()->IsFree() && CBotGlobals::entityIsAlive(m_pEnemy.get()))
	{
		const Vector enemyPos = CBotGlobals::entityOrigin(m_pEnemy.get());
		const float enemyDist = (enemyPos - getOrigin()).Length2D();
		const float bldgDist = EmpiresBuildingDistance2D(building, getOrigin());
		if (enemyDist <= 2800.0f && bldgDist <= EmpiresEngineerSurface::kCoverRelocationBuildingDist)
		{
			const bool exposed = !isPointShieldedFromThreat(
				getEyePosition(), enemyPos + Vector(0.0f, 0.0f, 48.0f), m_pEnemy.get());
			if (exposed)
			{
				EmpiresEngineerSurface::CoverTriggerInput trigIn;
				trigIn.alive = true;
				trigIn.health = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : 100;
				trigIn.maxHealth = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetMaxHealth() : 100;
				trigIn.buildingAssigned = true;
				trigIn.repairActionActive = isEmpiresEngineerRepairActionActive();
				trigIn.distToBuilding2D = bldgDist;
				trigIn.tookRecentDamage = false;
				trigIn.directEnemyLos = true;
				trigIn.currentlyShielded = false;
				trigIn.alreadySprintingToCover = false;
				trigIn.hasThreatOrigin = true;
				trigIn.threatDist2D = enemyDist;
				trigIn.hasReachableShelter = true;
				if (EmpiresEngineerSurface::EvaluateBuildingCoverTrigger(trigIn).triggerRelocation &&
					tryStartEmpiresBuildCoverRelocation(building, enemyPos, m_pEnemy.get(), false))
				{
					return;
				}
			}
		}
	}

	if (isEmpiresEngineerRepairActionActive())
	{
		if (now >= m_buildAssign.nextLog)
		{
			m_buildAssign.nextLog = now + 5.0f;
			int clip = -1;
			edict_t* weapon = CClassInterface::getCurrentWeapon(m_pEdict);
			if (weapon != nullptr)
				readEmpiresEntityIntProperty(weapon, "m_iClip1", clip);
			RCBOT_DIAG("[RCBOT2] build-assign progress t=%.0f health=%d/%d clip=%d\n", elapsed, health, maxHealth, clip);
		}
		return;
	}

	const bool interiorShelterActive =
		m_buildAssign.cover.mode == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior &&
		!m_buildAssign.cover.sprintingToShelter;
	const float distance = EmpiresBuildingDistance2D(building, getOrigin());
	const Vector toSpot = m_buildAssign.spot - getOrigin();
	Vector aim = m_buildAssign.kitAim;
	// Arrived means the kit can actually reach the building from here (after a stall: from the new spot).
	if (m_buildAssign.requireSpot && toSpot.Length2D() <= 80.0f)
		m_buildAssign.requireSpot = false;
	// Not from inside the building's footprint or a VF/Pad vehicle lane either (except a verified
	// Barracks interior shelter spot where staying inside behind the baffle is intentional!).
	if (!interiorShelterActive && !m_buildAssign.requireSpot && toSpot.Length2D() > 64.0f && haveBuildingObb)
	{
		const Vector here = getOrigin();
		const EmpiresEngineerSurface::Point3D herePt{ here.x, here.y, here.z };
		const bool insideBox = buildingKind != EmpiresEngineerSurface::BuildingSurfaceKind::MapObject &&
			EmpiresEngineerSurface::IsInsideBuildingFootprint(buildingObb, herePt, 16.0f);
		const bool inVehLane = EmpiresEngineerSurface::IsInVehicleLaneExclusion(
			buildingKind, buildingObb, herePt, HasActiveVehicleInBuildingLane(buildingKind, buildingObb));
		if (insideBox || inVehLane)
		{
			m_buildAssign.requireSpot = true;
			RCBOT_DIAG("[RCBOT2] build-assign inside-footprint building=%d bot=(%.0f %.0f) spot=(%.0f %.0f) lane=%d\n",
				buildingEnt, here.x, here.y, m_buildAssign.spot.x, m_buildAssign.spot.y, inVehLane ? 1 : 0);
		}
	}
	// Local neighbor spacing guard: never stop early behind another teammate (< 86 HU) and block their beam.
	std::vector<Vector> liveHelpers;
	collectEmpiresBuildingHelperSpots(buildingEnt, liveHelpers);
	bool crowdedHere = false;
	for (const Vector& helperPos : liveHelpers)
	{
		if ((helperPos - getOrigin()).Length2D() < EmpiresEngineerSurface::kTightTeammateSpacing)
		{
			crowdedHere = true;
			break;
		}
	}
	if (!interiorShelterActive && !m_buildAssign.requireSpot && crowdedHere && toSpot.Length2D() > 48.0f)
		m_buildAssign.requireSpot = true;
	// If another teammate occupied our spot while we were already here and blocks our kit aim, shift locally.
	if (!interiorShelterActive && crowdedHere && toSpot.Length2D() <= 64.0f && !findEmpiresKitAim(building, getEyePosition(), aim))
	{
		Vector shiftedSpot = vec3_origin;
		int newFace = -1;
		int newSector = -1;
		if (findEmpiresBuildStandSpot(building, shiftedSpot, &liveHelpers,
			m_buildAssign.bannedSectorMask, m_buildAssign.bannedFaceMask, &newFace, &newSector) &&
			(shiftedSpot - m_buildAssign.spot).Length2D() > 48.0f)
		{
			m_buildAssign.spot = shiftedSpot;
			m_buildAssign.activeFace = newFace;
			m_buildAssign.activeSector = newSector;
			m_buildAssign.stage = 1;
			m_buildAssign.requireSpot = true;
			cancelNavigationAttempt("build-assign-neighbor-shift");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			queueEmpiresBuildAssignRoute();
			return;
		}
	}
	if (m_buildAssign.requireSpot || !findEmpiresKitAim(building, getEyePosition(), aim, false, interiorShelterActive))
	{
		m_buildAssign.stage = 1;
		if (m_pSchedules == nullptr || !m_pSchedules->isEmpty())
			return;
		if (toSpot.Length2D() <= 200.0f && std::fabs(toSpot.z) <= 48.0f && toSpot.Length2D() > 8.0f)
		{
			// The route task stops up to 64 short; walk the rest directly.
			setMoveTo(m_buildAssign.spot);
		}
		else if (now >= m_buildAssign.nextTry)
		{
			m_buildAssign.nextTry = now + 2.0f;
			// A stuck attempt blocks this goal for 15 s, although a fresh route
			// from where the bot now stands usually works at once (recorder,
			// 2026-11-10: ~20 s lost inside the spawn barracks).
			clearNavigationAttemptCooldownForStartAnchorRetry();
			queueEmpiresBuildAssignRoute();
		}
		return;
	}

	if (m_buildAssign.stage == 1)
	{
		haltEmpiresFootLocomotion("build-assignment-arrived");
		m_buildAssign.stage = 2;
		RCBOT_DIAG("[RCBOT2] build-assign stage=arrived elapsed=%.1f distance=%.1f health=%d/%d shelter=%d\n",
			elapsed, distance, health, maxHealth, int(m_buildAssign.cover.mode));
	}

	if (now < m_buildAssign.nextTry)
		return;
	m_buildAssign.nextTry = now + 1.0f;
	++m_buildAssign.attempts;
	if (m_buildAssign.attempts > 20)
	{
		finish("FAIL_ATTEMPTS");
		return;
	}
	const bool started = requestEmpiresEngineerRepairOnce(engine->IndexOfEdict(building), true);
	RCBOT_DIAG("[RCBOT2] build-assign stage=work attempt=%d started=%d health=%d/%d distance=%.1f\n",
		m_buildAssign.attempts, started ? 1 : 0, health, maxHealth, distance);
}

// Etappe B3: Autonomous objective emp_eng_map_brush construction (dam ramps, bridges,
// tower stairs/legs, map repair pads). Routes through BUILD_ASSIGNMENT / TIER_MAP so
// action-owner arbitration stays clean and ground-supported base gate ramps stay OptionalTactical.
bool CBotEmpires::handleEmpiresMapBrushObjective()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr ||
		!isAlive() || !isEmpiresEngineerClass() || EmpiresIsEngibot(m_pEdict) ||
		commanderDutyBlocksSideTasks() || m_buildAssign.stage != 0 ||
		hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor() ||
		ownsEmpiresSquadSpatialMovement() ||
		empiresVehicleOwnsBot() || commanderVehicleEntryActive() ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ||
		m_engRepairAction.barracks.get() != nullptr || isEmpiresEngineerRepairActionActive() ||
		m_revive.target != 0 || m_ammoCrate.stage != 0 ||
		m_deploy.stage >= 2 || m_turretBuild.armed || m_turretBuild.building != 0 ||
		(rcbot_empires_commander_refinery_wait_engineer.GetBool() && m_commanderMove.testActive) ||
		!EmpiresPriority::Preempts(EmpiresPriority::TIER_MAP, empiresEngineerJob()))
		return false;

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	const float now = engine->Time();
	if (now < m_buildAssign.mapBrushScanAt)
		return false;
	m_buildAssign.mapBrushScanAt = now + 2.0f;

	const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
	bool hasAnyMapBrush = false;
	for (const EmpiresSnapshotWall& w : snap.walls)
	{
		if (w.isMapBrush)
		{
			hasAnyMapBrush = true;
			break;
		}
	}
	if (!hasAnyMapBrush)
		return false;

	const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
	const bool baseAlertActive = board != nullptr &&
		board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT && board->alert.valid();
	if (baseAlertActive)
		return false;

	bool hasLivingCv = false;
	for (const EmpiresSnapshotVehicle& v : snap.vehicles)
	{
		if (v.team == team && v.isCV && v.alive)
		{
			hasLivingCv = true;
			break;
		}
	}
	bool hasFinishedBarracks = false;
	for (const EmpiresSnapshotBuilding& b : snap.buildings)
	{
		if (b.team == team && b.isBarracks && b.fullyBuilt && b.health > 0)
		{
			hasFinishedBarracks = true;
			break;
		}
	}

	const Vector here = getOrigin();
	EmpiresMapBrush::AutonomousSelectionContext ctx;
	ctx.botTeam = team;
	ctx.botX = here.x;
	ctx.botY = here.y;
	ctx.botZ = here.z;
	ctx.hasLivingCv = hasLivingCv;
	ctx.baseOpeningReady = !hasLivingCv || hasFinishedBarracks || gpGlobals->curtime >= 60.0f;
	ctx.baseAlertActive = baseAlertActive;

	std::vector<EmpiresMapBrush::MapBrushCandidate> candidates;
	std::vector<edict_t*> candidateEdicts;
	candidates.reserve(snap.walls.size());
	candidateEdicts.reserve(snap.walls.size());

	for (const EmpiresSnapshotWall& w : snap.walls)
	{
		if (!w.isMapBrush || w.edict == nullptr || w.edict->IsFree())
			continue;

		EmpiresMapBrush::MapBrushDescriptor desc;
		desc.entIndex = w.entIndex;
		desc.team = w.team;
		desc.health = w.health;
		desc.maxHealth = w.maxHealth;
		desc.isMapBrush = true;
		desc.fullyBuilt = w.fullyBuilt;
		desc.solid = w.solid;
		desc.notSolid = (w.solidFlags & FSOLID_NOT_SOLID) != 0;
		desc.noDraw = w.noDraw;
		desc.unbuiltBlocksNav = RCBotNavMesh::IsMapBrushUnbuiltBlocked(w.entIndex);
		desc.targetName = w.targetName;
		desc.minsX = w.worldMins.x;
		desc.minsY = w.worldMins.y;
		desc.minsZ = w.worldMins.z;
		desc.maxsX = w.worldMaxs.x;
		desc.maxsY = w.worldMaxs.y;
		desc.maxsZ = w.worldMaxs.z;

		for (const EmpiresSnapshotPoint& cp : snap.capPoints)
		{
			const float d = EmpiresMapBrush::DistanceToAabb2D(
				desc.minsX, desc.minsY, desc.maxsX, desc.maxsY, cp.origin.x, cp.origin.y);
			if (d <= EmpiresMapBrush::kCaptureObjectiveRadius)
			{
				desc.nearCapturePoint = true;
				break;
			}
		}
		for (const EmpiresSnapshotBox& gate : snap.movableGates)
		{
			if (gate.className == nullptr ||
				(std::strcmp(gate.className, "func_movelinear") != 0 &&
				 std::strcmp(gate.className, "func_door") != 0))
				continue;
			const float d = EmpiresMapBrush::DistanceToAabb2D(
				desc.minsX, desc.minsY, desc.maxsX, desc.maxsY, gate.origin.x, gate.origin.y);
			if (d <= EmpiresMapBrush::kBaseGateProximityRadius)
			{
				desc.nearBaseGate = true;
				break;
			}
		}

		const EmpiresMapBrush::MapBrushRole quickRole =
			EmpiresMapBrush::ClassifyMapBrushRole(desc, team);
		if (quickRole == EmpiresMapBrush::MapBrushRole::None ||
			quickRole == EmpiresMapBrush::MapBrushRole::OptionalTactical)
			continue;

		EmpiresMapBrush::MapBrushCandidate cand;
		cand.desc = desc;
		cand.onCooldown = m_buildAssign.mapBrushCooldowns.IsBlocked(w.entIndex, now);
		cand.enemyVehicleBlocked =
			EmpiresThreatAt(team, w.origin, true) >= EmpiresThreatMap::kVehicleBlockThreshold;
		cand.navReachable = true;

		int activeBuilders = 0;
		for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
		{
			CBot* bot = CBots::getBot(slot);
			if (bot == nullptr || bot == this || !bot->inUse() || !bot->isAlive() ||
				bot->getTeam() != team)
				continue;
			const CBotEmpires* other = static_cast<const CBotEmpires*>(bot);
			if ((other->m_buildAssign.stage > 0 &&
				 const_cast<MyEHandle&>(other->m_buildAssign.building).get() != nullptr &&
				 engine->IndexOfEdict(const_cast<MyEHandle&>(other->m_buildAssign.building).get()) == w.entIndex) ||
				(other->isEmpiresEngineerRepairActionActive() &&
				 other->m_engRepairAction.buildingIndex == w.entIndex))
			{
				++activeBuilders;
			}
		}
		cand.activeBuilders = activeBuilders;

		candidates.push_back(cand);
		candidateEdicts.push_back(w.edict);
	}

	if (candidates.empty())
		return false;

	const EmpiresMapBrush::SelectionResult sel =
		EmpiresMapBrush::SelectBestAutonomousMapBrush(ctx, candidates.data(), candidates.size());
	if (sel.chosenIndex < 0 || static_cast<std::size_t>(sel.chosenIndex) >= candidateEdicts.size())
		return false;

	const EmpiresMapBrush::MapBrushCandidate& chosen = candidates[static_cast<std::size_t>(sel.chosenIndex)];
	edict_t* const brushEdict = candidateEdicts[static_cast<std::size_t>(sel.chosenIndex)];
	if (requestEmpiresBuildAssignment(brushEdict, EmpiresPriority::TIER_MAP))
	{
		RCBOT_DIAG("[RCBOT2] map-brush assign userid=%d brush=%d name=%s role=%s hp=%d/%d dist=%.0f\n",
			engine->GetPlayerUserId(m_pEdict), chosen.desc.entIndex,
			chosen.desc.targetName != nullptr && chosen.desc.targetName[0] != '\0' ? chosen.desc.targetName : "-",
			EmpiresMapBrush::RoleName(sel.role), chosen.desc.health, chosen.desc.maxHealth, sel.dist2D);
		return true;
	}

	m_buildAssign.mapBrushCooldowns.Record(chosen.desc.entIndex, now);
	return false;
}

bool CBotEmpires::requestCommanderVehicleEntryOnce()
{
	if (m_commanderEntry.stage != 0 || !isAlive() ||
		!EmpiresIsMatchLive() ||
		engine == nullptr || gpGlobals == nullptr || helpers == nullptr ||
		m_pButtons == nullptr || m_pSchedules == nullptr ||
		isEmpiresCommanderMoveActive())
		return false;

	edict_t* target = nullptr;
	float nearest = 32768.0f * 32768.0f;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* entity = engine->PEntityOfEntIndex(i);
		if (entity == nullptr || entity->IsFree() || entity->GetUnknown() == nullptr ||
			CClassInterface::getTeam(entity) != getTeam())
			continue;
		const char* name = entity->GetClassName();
		if (name == nullptr || (std::strcmp(name, "emp_nf_commander") != 0 &&
			std::strcmp(name, "emp_imp_commander") != 0))
			continue;
		const float distance = (CBotGlobals::entityOrigin(entity) - getOrigin()).LengthSqr();
		if (distance < nearest)
		{
			nearest = distance;
			target = entity;
		}
	}
	if (target == nullptr)
	{
		RCBOT_DIAG("[RCBOT2] commander-entry result=REJECT reason=no-command-vehicle team=%d\n", getTeam());
		return false;
	}

	// The vehicle origin is inside its collision, so neither waypoints nor the
	// navmesh can route to it. Find a real standing spot beside it instead.
	const Vector center = CBotGlobals::entityOrigin(target);
	const Vector eyeOffset = getEyePosition() - getOrigin();
	Vector standSpot = vec3_origin;
	float standCost = (std::numeric_limits<float>::max)();
	for (int i = 0; i < 16; ++i)
	{
		const float angle = i * (6.28318530718f / 16.0f);
		const Vector top = center + Vector(std::cos(angle) * 136.0f, std::sin(angle) * 136.0f, 64.0f);
		Ray_t ray;
		ray.Init(top, top - Vector(0.0f, 0.0f, 256.0f));
		CCommanderEntryTraceFilter filter(m_pEdict->GetUnknown());
		trace_t ground;
		enginetrace->TraceRay(ray, MASK_SOLID, &filter, &ground);
		// Only world ground: a spot on a building (run 151900: the new VF beside the CV, z +73)
		// lies inside its detour box and the route never reaches it.
		edict_t* world = engine->PEntityOfEntIndex(0);
		if (ground.startsolid || ground.allsolid || ground.fraction >= 1.0f ||
			ground.m_pEnt == target->GetUnknown()->GetBaseEntity() ||
			(world != nullptr && world->GetUnknown() != nullptr && ground.m_pEnt != world->GetUnknown()->GetBaseEntity()))
			continue;
		trace_t use;
		if (!TraceCommanderEntryUse(m_pEdict, target, ground.endpos + eyeOffset, use))
			continue;
		const float cost = (ground.endpos - getOrigin()).LengthSqr();
		if (cost < standCost)
		{
			standCost = cost;
			standSpot = ground.endpos;
		}
	}
	if (standCost == (std::numeric_limits<float>::max)())
	{
		RCBOT_DIAG("[RCBOT2] commander-entry result=REJECT reason=no-standing-spot vehicle=%d\n",
			engine->IndexOfEdict(target));
		return false;
	}

	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COMMANDER_CV_ENTRY, "commander-entry");
	m_commanderEntry.vehicle = target;
	m_commanderEntry.userId = engine->GetPlayerUserId(m_pEdict);
	m_commanderEntry.deadline = gpGlobals->curtime + 180.0f;
	m_commanderEntry.stage = 1;
	m_commanderEntry.farUseTried = false;
	m_commanderEntry.spot = standSpot;
	cancelNavigationAttempt("commander-entry-replaced");
	m_pSchedules->freeMemory();
	m_pSchedules->addFront(new CBotGotoOriginSched(standSpot));
	RCBOT_DIAG("[RCBOT2] commander-entry stage=approach userid=%d vehicle=%d distance=%.1f spot=(%.0f %.0f %.0f)\n",
		m_commanderEntry.userId, engine->IndexOfEdict(target), std::sqrt(nearest),
		standSpot.x, standSpot.y, standSpot.z);
	return true;
}

void CBotEmpires::handleCommanderVehicleEntry()
{
	if (!commanderVehicleEntryActive())
		return;

	edict_t* vehicle = m_commanderEntry.vehicle.get();
	const bool stale = vehicle == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() ||
		engine == nullptr || engine->GetPlayerUserId(m_pEdict) != m_commanderEntry.userId ||
		!isAlive() || CClassInterface::getTeam(vehicle) != getTeam();
	if (stale || (m_commanderEntry.stage < 4 && gpGlobals->curtime > m_commanderEntry.deadline))
	{
		RCBOT_DIAG("[RCBOT2] commander-entry result=FAIL reason=%s stage=%d distance=%.1f\n",
			stale ? "stale-context" : "deadline", m_commanderEntry.stage,
			vehicle != nullptr ? (CBotGlobals::entityOrigin(vehicle) - getOrigin()).Length() : -1.0f);
		m_commanderEntry.stage = 0;
		cancelNavigationAttempt("commander-entry-failed");
		m_pSchedules->freeMemory();
		m_pButtons->letGo(IN_USE);
		stopMoving();
		return;
	}

	const auto readCommanderMode = [this](bool& commander)
	{
		EmpiresNativePlacement::ContextIdentity identity;
		return EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), identity) &&
			EmpiresNativePlacement::ReadCommanderMode(identity, commander);
	};

	const auto syncStationaryEntryAim = [&]()
	{
		const Vector targetPos = CBotGlobals::entityOrigin(vehicle);
		const Vector delta = targetPos - getEyePosition();
		if (delta.LengthSqr() >= 1.0f)
		{
			QAngle aimAngles;
			VectorAngles(delta, aimAngles);
			aimAngles.x = EmpiresActionArbitration::NormalizePitchDeg(aimAngles.x);
			aimAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(aimAngles.y);
			aimAngles.z = 0.0f;
			m_vViewAngles = aimAngles;
			setLookVector(targetPos);
			setLookAtTask(LOOK_VECTOR, 1.0f);
		}
	};

	if (m_commanderEntry.stage == 1)
	{
		const float distance = (CBotGlobals::entityOrigin(vehicle) - getOrigin()).Length();
		// The CV hull reaches past 200 from its origin: run 093847 had the commander
		// wedged against it at 263.5 for 12 minutes. A Use ray that hits the hull
		// (96 units) is in reach whatever the origin distance.
		trace_t hit{};
		// From farther than 200 only once per approach: the game may still refuse
		// (pad test 115726: stuck in stage 2 at 204.8 until the deadline).
		const bool useHits = distance <= 400.0f && (distance <= 200.0f || !m_commanderEntry.farUseTried) &&
			TraceCommanderEntryUse(m_pEdict, vehicle, getEyePosition(), hit);
		if (!useHits)
		{
			// The route task stops up to 64 short of the spot, where the Use ray
			// may miss the hull; walk the rest directly.
			const Vector toSpot = m_commanderEntry.spot - getOrigin();
			if (m_pSchedules->isEmpty())
			{
				if (toSpot.Length2D() > 8.0f && (distance <= 200.0f || toSpot.Length2D() <= 64.0f) &&
					std::fabs(toSpot.z) <= 48.0f)
					setMoveTo(m_commanderEntry.spot);
				else if (distance > 200.0f && gpGlobals->curtime >= m_commanderEntry.nextReplan)
				{
					m_commanderEntry.nextReplan = gpGlobals->curtime + 2.0f;
					m_pSchedules->addFront(new CBotGotoOriginSched(m_commanderEntry.spot));
					RCBOT_DIAG("[RCBOT2] commander-entry stage=replan distance=%.1f\n", distance);
				}
			}
			return;
		}
		haltEmpiresFootLocomotion("commander-entry-use");
		syncStationaryEntryAim();
		// Emit a single same-tick IN_USE pulse on the exact tick TraceCommanderEntryUse
		// succeeded instead of deferring via tap() to a later non-think tick after drift.
		m_pButtons->letGo(IN_USE);
		m_iButtons |= IN_USE;
		if (distance > 200.0f)
			m_commanderEntry.farUseTried = true;
		m_commanderEntry.useAt = gpGlobals->curtime;
		m_commanderEntry.stage = 2;
		RCBOT_DIAG("[RCBOT2] commander-entry stage=use distance=%.1f\n", distance);
		return;
	}

	if (m_commanderEntry.stage == 2)
	{
		haltEmpiresFootLocomotion(nullptr);
		int currentVehicle = -1;
		if (!readEmpiresWeaponHandleProperty(m_pEdict, "m_hVehicle", currentVehicle) ||
			currentVehicle != engine->IndexOfEdict(vehicle))
		{
			syncStationaryEntryAim();
			// USE did not seat the bot: walk on to the stand spot and try again.
			if (gpGlobals->curtime - m_commanderEntry.useAt > 1.5f)
			{
				m_commanderEntry.stage = 1;
				m_commanderEntry.nextReplan = 0.0f;
				RCBOT_DIAG("[RCBOT2] commander-entry stage=use-retry distance=%.1f\n",
					(CBotGlobals::entityOrigin(vehicle) - getOrigin()).Length());
			}
			return;
		}
		m_pButtons->letGo(IN_USE);
		helpers->ClientCommand(m_pEdict, "emp_change_seat 1\n");
		m_commanderEntry.stage = 3;
		RCBOT_DIAG("[RCBOT2] commander-entry stage=seat vehicle=%d\n", currentVehicle);
		// Fall through to stage 3 so a synchronous emp_change_seat 1 completes
		// on the same tick without a 1-tick stage-3/inVehicle=0 seam.
	}

	bool commander = false;
	bool commanderFlag = false;
	if (m_commanderEntry.stage == 3)
	{
		haltEmpiresFootLocomotion(nullptr);
		if (readCommanderMode(commander) && commander)
		{
			m_commanderEntry.stage = 4;
			haltEmpiresFootLocomotion(nullptr);
			RCBOT_DIAG("[RCBOT2] commander-entry result=COMPLETE userid=%d vehicle=%d team=%d commander=1 m_bCommander=%d\n",
				m_commanderEntry.userId, engine->IndexOfEdict(vehicle), getTeam(),
				CEmpiresMod::readCommanderFlag(m_pEdict, commanderFlag) ? int(commanderFlag) : -1);
		}
		return;
	}

	if (readCommanderMode(commander) && !commander)
	{
		RCBOT_DIAG("[RCBOT2] commander-entry result=LEFT_SEAT userid=%d team=%d commander=0 m_bCommander=%d\n",
			m_commanderEntry.userId, getTeam(),
			CEmpiresMod::readCommanderFlag(m_pEdict, commanderFlag) ? int(commanderFlag) : -1);
		m_commanderEntry.stage = 0;
		m_commanderCam.posValid = false;
		m_commanderCam.applyPostMove = false;
		m_commanderCam.diagLogged = false;
	}
}

void CBotEmpires::setCommanderCameraFocus(const Vector& focus, const float holdSeconds)
{
	if (!focus.IsValid())
		return;
	m_commanderCam.focus = focus;
	m_commanderCam.focusValid = true;
	m_commanderCam.focusUntil = (gpGlobals != nullptr ? gpGlobals->curtime : 0.0f) + holdSeconds;
}

// TODO 14: Keep the bot commander's player entity & RTS camera positioned above own base or active
// build site while in Commander view. CPlayerInfo::RunPlayerMove zeros Empires' extended
// CUserCmd::comm_origin (+0x4c), so CPlayerMove::FinishMove (0x7f2dc0) overwrites the entity back
// to (0,0,0) (or FullWalkMove drops Z under gravity from (0,0,0)) during RunPlayerMove. We compute
// and store the smoothed RTS camera pose here and re-apply it in debugAfterRunPlayerMove right
// after RunPlayerMove so snapshots and human clients never see the commander hovering at (0,0,0).
void CBotEmpires::updateCommanderCamera(CBotCmd& command)
{
	m_commanderCam.applyPostMove = false;
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pController == nullptr ||
		engine == nullptr || gpGlobals == nullptr)
		return;
	edict_t* vehicle = m_commanderEntry.vehicle.get();
	if (vehicle == nullptr || vehicle->IsFree())
		return;

	int seatVehicle = -1;
	const bool inAnyVehicle = readEmpiresWeaponHandleProperty(m_pEdict, "m_hVehicle", seatVehicle) && seatVehicle > 0;
	if (inAnyVehicle)
		return; // in CV driver seat or another vehicle: never move the player entity
	if (m_commanderBuild.stage == 1 || m_commanderBuild.stage == 2)
		return; // exiting seat or walking on foot to build

	bool inInterface = false;
	const bool inIfOk = readEmpiresBoolProperty(m_pEdict, "m_bInCommanderInterface", inInterface);
	bool isCmd = false;
	const bool cmdOk = CEmpiresMod::readCommanderFlag(m_pEdict, isCmd);
	const Vector liveCur = getOrigin();
	const bool atOriginOrVoid = liveCur.Length2DSqr() < 256.0f || liveCur.z < -16000.0f;
	if (!inInterface && !(cmdOk && isCmd && m_commanderEntry.stage == 4 && atOriginOrVoid))
		return;

	const float now = gpGlobals->curtime;
	Vector focus = CBotGlobals::entityOrigin(vehicle);
	if (m_commanderCam.focusValid && now <= m_commanderCam.focusUntil)
		focus = m_commanderCam.focus;
	else
	{
		m_commanderCam.focusValid = false;
		// Check for an active unfinished own building to look over, else stay over own base/CV.
		const int team = getTeam();
		float bestDist = 4500.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
				std::strncmp(e->GetClassName(), "emp_building_", 13) != 0 ||
				CClassInterface::getTeam(e) != team)
				continue;
			bool built = true;
			if (readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", built) && !built)
			{
				const Vector bPos = CBotGlobals::entityOrigin(e);
				const float d = (bPos - focus).Length2D();
				if (d < bestDist)
				{
					bestDist = d;
					focus = bPos;
				}
			}
		}
	}

	bool hasCeiling = false;
	float ceilingZ = 0.0f;
	if (enginetrace != nullptr)
	{
		CTraceFilterWorldOnly filter;
		trace_t hit;
		Ray_t ray;
		ray.Init(focus + Vector(0.0f, 0.0f, 64.0f), Vector(focus.x, focus.y, focus.z + 750.0f));
		enginetrace->TraceRay(ray, MASK_SOLID_BRUSHONLY, &filter, &hit);
		if (hit.fraction < 1.0f && !hit.startsolid)
		{
			hasCeiling = true;
			ceilingZ = hit.endpos.z;
		}
	}
	const float dt = (m_commanderCam.lastTick > 0.0f && now > m_commanderCam.lastTick) ?
		(std::min)(now - m_commanderCam.lastTick, 0.1f) : 0.015f;
	m_commanderCam.lastTick = now;

	float nx = focus.x, ny = focus.y, nz = focus.z + 650.0f;
	EmpiresHumanFeel::ComputeCommanderCameraStep(
		m_commanderCam.pos.x, m_commanderCam.pos.y, m_commanderCam.pos.z, m_commanderCam.posValid,
		focus.x, focus.y, focus.z, ceilingZ, hasCeiling, dt, nx, ny, nz);
	Vector nextPos(nx, ny, nz);

	Vector lookDir = focus - nextPos;
	if (lookDir.Length2D() < 16.0f)
		lookDir = Vector(120.0f, 0.0f, -650.0f);
	QAngle camAngles;
	VectorAngles(lookDir, camAngles);
	if (!std::isfinite(camAngles.x) || camAngles.x < 45.0f || camAngles.x > 85.0f)
		camAngles.x = 65.0f;
	if (!std::isfinite(camAngles.y))
		camAngles.y = 0.0f;
	camAngles.z = 0.0f;

	m_commanderCam.pos = nextPos;
	m_commanderCam.angles = camAngles;
	m_commanderCam.posValid = true;
	m_commanderCam.applyPostMove = inInterface && seatVehicle < 0;
	command.viewangles = camAngles;
	if (inInterface && seatVehicle < 0)
		m_pController->SetAbsOrigin(nextPos);

	if (!m_commanderCam.diagLogged)
	{
		m_commanderCam.diagLogged = true;
		RCBOT_DIAG("[RCBOT2] commander-cam init userid=%d in_if=%d(ok=%d) cmd=%d seat=%d live=(%.0f %.0f %.0f) cam=(%.0f %.0f %.0f)\n",
			engine->GetPlayerUserId(m_pEdict), inInterface ? 1 : 0, inIfOk ? 1 : 0, isCmd ? 1 : 0, seatVehicle,
			liveCur.x, liveCur.y, liveCur.z, nextPos.x, nextPos.y, nextPos.z);
	}
}

bool CBotEmpires::readEmpiresDebugIntProperty(const edict_t* pEdict,
	const char* propertyName, int& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		if (EmpiresPropCache::ReadPlayerInt(pEdict, propertyName, value))
			return true;
		return EmpiresPropCache::ReadEntityInt(pEdict, propertyName, value);
	}
	value = 0;
	if (pEdict == nullptr || pEdict->IsFree() || propertyName == nullptr)
		return false;

	// Prefer the already-validated Empires send-table lookup.  The button
	// bookkeeping fields are server-side datamap fields, so fall back to the
	// same runtime datamap resolver used by the existing probe readers.
	if (readEmpiresIntProperty(pEdict, propertyName, value))
		return true;

	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	value = *reinterpret_cast<int*>(reinterpret_cast<char*>(pEntity) + offset);
	return true;
}

bool CBotEmpires::readEmpiresDebugFloatProperty(const edict_t* pEdict,
	const char* propertyName, float& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		if (EmpiresPropCache::ReadPlayerFloat(pEdict, propertyName, value))
			return true;
		return EmpiresPropCache::ReadEntityFloat(pEdict, propertyName, value);
	}
	value = 0.0f;
	if (pEdict == nullptr || pEdict->IsFree() || propertyName == nullptr)
		return false;

	if (readEmpiresFloatProperty(pEdict, propertyName, value))
		return true;

	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	value = *reinterpret_cast<float*>(reinterpret_cast<char*>(pEntity) + offset);
	return true;
}

void CBotEmpires::debugBeforeRunPlayerMove(const CBotCmd& command)
{
	if (isEmpiresCommanderMoveActive() && logger != nullptr &&
		engine != nullptr && gpGlobals != nullptr && m_pEdict != nullptr &&
		!m_pEdict->IsFree() &&
		gpGlobals->curtime >= m_commanderMove.nextCommandDiagnosticLog)
	{
		logEmpiresCommanderMoveDiagnostic("final-before-run", &command, true);
		m_commanderMove.nextCommandDiagnosticLog =
			gpGlobals->curtime + 0.5f;
		m_commanderMove.diagnosticCommandPending = true;
		m_commanderMove.diagnosticCommandNumber =
			command.command_number;
	}

	if (isEmpiresEngineerResupplyActionActive() &&
		m_engResupplyAction.useSubmitted &&
		!m_engResupplyAction.usePreRunLogged &&
		(command.buttons & IN_USE) != 0 && logger != nullptr &&
		engine != nullptr && gpGlobals != nullptr && m_pEdict != nullptr)
	{
		const int flags = CClassInterface::getPlayerFlags(m_pEdict);
		logger->Log(LogLevel::INFO,
			"Empires engineer resupply=use-prerun index=%d userid=%d curtime=%.3f buttons=0x%x flags=0x%x on_ground=%d ducking=%d fake_client_flag=%d frozen=%d on_train=%d at_controls=%d path=normal-RunPlayerMove",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			gpGlobals->curtime, command.buttons, flags,
			(flags & FL_ONGROUND) != 0 ? 1 : 0,
			(flags & FL_DUCKING) != 0 ? 1 : 0,
			(flags & FL_FAKECLIENT) != 0 ? 1 : 0,
			(flags & FL_FROZEN) != 0 ? 1 : 0,
			(flags & FL_ONTRAIN) != 0 ? 1 : 0,
			(flags & FL_ATCONTROLS) != 0 ? 1 : 0);
		m_engResupplyAction.usePreRunLogged = true;
	}

	if (isEmpiresEngineerBuildActionActive())
	{
		if ((command.buttons & IN_ATTACK) != 0 &&
			!m_engBuildAction.attackSubmitted)
		{
			m_engBuildAction.attackSubmitted = true;
			if (logger != nullptr && engine != nullptr && gpGlobals != nullptr &&
				m_pEdict != nullptr)
			{
				logger->Log(LogLevel::INFO,
					"Empires engineer build=outgoing index=%d userid=%d curtime=%.3f buttons=0x%x target_waypoint=%d input=normal-primary-attack",
					engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
					gpGlobals->curtime, command.buttons,
					m_engBuildAction.targetWaypoint);
			}
		}
		return;
	}
}

void CBotEmpires::debugAfterRunPlayerMove(const CBotCmd& command)
{
	// TODO 14: Re-apply commander RTS camera origin immediately after RunPlayerMove because
	// CPlayerInfo::RunPlayerMove zeros CUserCmd::comm_origin (+0x4c), causing CPlayerMove::FinishMove
	// (0x7f2dc0) to reset the seated commander entity back to (0,0,0) on every tick.
	if (m_commanderCam.applyPostMove && m_commanderCam.posValid &&
		m_pController != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
	{
		// AP 6: Re-verify commander RTS view before SetAbsOrigin, and skip SetAbsAngles
		// (CBaseEntity::SetAbsAngles 0x5b49d0 emits -nan roll via MatrixInvert when parented to a CV).
		bool inIfNow = false;
		const bool inIfOkNow = readEmpiresEntityBoolProperty(m_pEdict, "m_bInCommanderInterface", inIfNow);
		if (inIfOkNow && inIfNow && EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
			m_pController->SetAbsOrigin(m_commanderCam.pos);
		m_commanderCam.applyPostMove = false;
	}

	if (m_commanderMove.diagnosticCommandPending &&
		logger != nullptr && m_pPlayerInfo != nullptr && engine != nullptr &&
		gpGlobals != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
	{
		logEmpiresCommanderMoveDiagnostic("after-run-player-move", nullptr, true);
		const CBotCmd processed = m_pPlayerInfo->GetLastUserCommand();
		logger->Log(LogLevel::INFO,
			"Empires commander-diag-processed phase=after-run-player-move owner_userid=%d submitted_command_number=%d callback_command_number=%d processed_command_number=%d processed_tick_count=%d processed_forwardmove=%.1f processed_sidemove=%.1f processed_upmove=%.1f processed_buttons=0x%x processed_view=(%.1f %.1f %.1f)",
			engine->GetPlayerUserId(m_pEdict),
			m_commanderMove.diagnosticCommandNumber,
			command.command_number, processed.command_number,
			processed.tick_count, processed.forwardmove, processed.sidemove,
			processed.upmove, processed.buttons, processed.viewangles.x,
			processed.viewangles.y, processed.viewangles.z);
		m_commanderMove.diagnosticCommandPending = false;
		m_commanderMove.diagnosticCommandNumber = -1;
	}

	// The resupply probe must use the normal E/IN_USE path.  Read back the
	// player-side button state once after RunPlayerMove so a failed ammo effect
	// can be located after command delivery, without invoking any private use
	// routine or changing game state.
	if (isEmpiresEngineerResupplyActionActive() &&
		m_engResupplyAction.useSubmitted &&
		!m_engResupplyAction.useProcessedLogged && logger != nullptr &&
		m_pPlayerInfo != nullptr && engine != nullptr && gpGlobals != nullptr &&
		m_pEdict != nullptr && !m_pEdict->IsFree())
	{
		int processedButtons = 0;
		const bool processedButtonsKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_nButtons", processedButtons);
		int buttonPressed = 0;
		const bool buttonPressedKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_afButtonPressed", buttonPressed);
		int buttonReleased = 0;
		const bool buttonReleasedKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_afButtonReleased", buttonReleased);
		const CBotCmd processed = m_pPlayerInfo->GetLastUserCommand();
		logger->Log(LogLevel::INFO,
			"Empires engineer resupply=use-processed index=%d userid=%d curtime=%.3f submitted_buttons=0x%x processed_cmd_buttons=0x%x m_nButtons_known=%d m_nButtons=0x%x pressed_known=%d pressed=0x%x released_known=%d released=0x%x path=normal-RunPlayerMove",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			gpGlobals->curtime, command.buttons, processed.buttons,
			processedButtonsKnown ? 1 : 0, processedButtons,
			buttonPressedKnown ? 1 : 0, buttonPressed,
			buttonReleasedKnown ? 1 : 0, buttonReleased);
		m_engResupplyAction.useProcessedLogged = true;
	}

	if (isEmpiresMortarActionActive() && m_mortar.aimRequested &&
		m_mortar.state == EmpiresMortarActionState::ATTACK_SUBMITTED &&
		!m_mortar.aimProcessedLogged && logger != nullptr &&
		m_pPlayerInfo != nullptr && engine != nullptr && m_pEdict != nullptr)
	{
		const CBotCmd processed = m_pPlayerInfo->GetLastUserCommand();
		logger->Log(LogLevel::INFO,
			"Empires mortar aim=command-processed index=%d userid=%d submitted_buttons=0x%x submitted_view=(%.2f %.2f %.2f) processed_buttons=0x%x processed_view=(%.2f %.2f %.2f)",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			command.buttons, command.viewangles.x, command.viewangles.y,
			command.viewangles.z, processed.buttons, processed.viewangles.x,
			processed.viewangles.y, processed.viewangles.z);
		m_mortar.aimProcessedLogged = true;
	}

	// Engineer repair remains a debug-only action.  Sample the state directly
	// after the normal public RunPlayerMove() call so the probe can distinguish
	// "command submitted" from "Empires' weapon body accepted PrimaryAttack".
	// This is telemetry only; no command or game property is changed here.
	if (isEmpiresEngineerRepairActionActive() && logger != nullptr &&
		m_pPlayerInfo != nullptr && engine != nullptr && gpGlobals != nullptr &&
		m_pEdict != nullptr && !m_pEdict->IsFree() &&
		(m_engRepairAction.frames == 1 ||
		 m_engRepairAction.frames % 30 == 0))
	{
		const edict_t* pWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
		const char* weaponName = pWeapon != nullptr && !pWeapon->IsFree() &&
			pWeapon->GetClassName() != nullptr ? pWeapon->GetClassName() : "<none>";
		int shotsFired = -1;
		const bool shotsFiredKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_iShotsFired", shotsFired);
		int processedButtons = 0;
		const bool processedButtonsKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_nButtons", processedButtons);
		int buttonPressed = 0;
		const bool buttonPressedKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_afButtonPressed", buttonPressed);
		int buttonReleased = 0;
		const bool buttonReleasedKnown = readEmpiresDebugIntProperty(
			m_pEdict, "m_afButtonReleased", buttonReleased);
		float nextAttack = 0.0f;
		const bool nextAttackKnown = readEmpiresDebugFloatProperty(
			m_pEdict, "m_flNextAttack", nextAttack);
		float nextPrimary = 0.0f;
		const bool nextPrimaryKnown = pWeapon != nullptr && !pWeapon->IsFree() &&
			readEmpiresWeaponFloatProperty(pWeapon, "m_flNextPrimaryAttack",
				nextPrimary);
		int clip1 = -1;
		const bool clip1Known = pWeapon != nullptr && !pWeapon->IsFree() &&
			readEmpiresEntityIntProperty(pWeapon, "m_iClip1", clip1);
		const CBotCmd processed = m_pPlayerInfo->GetLastUserCommand();
		logger->Log(LogLevel::INFO,
			"Empires engineer repair=post-runcmd frame=%d index=%d userid=%d curtime=%.3f submitted_buttons=0x%x processed_cmd_buttons=0x%x m_nButtons_known=%d m_nButtons=0x%x pressed_known=%d pressed=0x%x released_known=%d released=0x%x weapon=%s shots_fired_known=%d shots_fired=%d clip1_known=%d clip1=%d next_attack_known=%d next_attack=%.3f next_primary_known=%d next_primary=%.3f",
			m_engRepairAction.frames, engine->IndexOfEdict(m_pEdict),
			engine->GetPlayerUserId(m_pEdict), gpGlobals->curtime,
			command.buttons, processed.buttons, processedButtonsKnown ? 1 : 0,
			processedButtons, buttonPressedKnown ? 1 : 0, buttonPressed,
			buttonReleasedKnown ? 1 : 0, buttonReleased, weaponName,
			shotsFiredKnown ? 1 : 0, shotsFired, clip1Known ? 1 : 0, clip1,
			nextAttackKnown ? 1 : 0, nextAttack, nextPrimaryKnown ? 1 : 0,
			nextPrimary);
	}
}

bool CBotEmpires::requestEmpiresMortarFireOnce()
{
	const int team = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetTeamIndex() : -1;
	const char* mortarClassName = empiresMortarClassName(team);
	if (isEmpiresMortarActionActive() ||
		m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pButtons == nullptr || m_pWeapons == nullptr || engine == nullptr ||
		gpGlobals == nullptr || playerinfomanager == nullptr || mortarClassName == nullptr ||
		!m_pPlayerInfo->IsConnected() || m_pPlayerInfo->IsObserver() ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0 ||
		m_pPlayerInfo->GetTeamIndex() != team)
	{
		return false;
	}

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown,
		classPropertyName) || classId != EMP_CLASS_GRENADIER)
	{
		return false;
	}
	(void)classDesired;
	(void)classDesiredKnown;

	CBaseHandle* pWeaponList = CClassInterface::getWeaponList(m_pEdict);
	if (pWeaponList == nullptr)
		return false;

	edict_t* pMortar = nullptr;
	for (int slot = 0; slot < MAX_WEAPONS; ++slot)
	{
		const int weaponIndex = pWeaponList[slot].GetEntryIndex();
		if (weaponIndex <= 0)
			continue;

		edict_t* pWeapon = engine->PEntityOfEntIndex(weaponIndex);
		if (pWeapon == nullptr || pWeapon->IsFree() ||
			pWeapon->GetClassName() == nullptr ||
			std::strcmp(pWeapon->GetClassName(), mortarClassName) != 0 ||
			CClassInterface::getWeaponState(pWeapon) == WEAPON_NOT_CARRIED)
		{
			continue;
		}

		pMortar = pWeapon;
		break;
	}

	if (pMortar == nullptr)
		return false;

	m_mortar.team = team;
	m_mortar.expectedIndex = engine->IndexOfEdict(m_pEdict);
	m_mortar.expectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_mortar.expectedEdict = m_pEdict;
	m_mortar.weapon = pMortar;
	m_mortar.shellBaseline = countEmpiresMortarShells();
	m_mortar.shellIndex = -1;
	m_mortar.ammoBefore = -1;
	m_mortar.ammoAfter = -1;
	m_mortar.frames = 0;
	m_mortar.postureLogged = false;
	m_mortar.attackLogged = false;
	m_mortar.releaseLogged = false;
	m_mortar.deadline = gpGlobals->curtime + 20.0f;
	m_mortar.shellDeadline = 0.0f;
	m_mortar.aimRequested = false;
	m_mortar.aimCheckArc = false;
	m_mortar.aimTargetWaypoint = -1;
	m_mortar.aimTarget = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
	m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimComputed = false;
	m_mortar.aimViewApplied = false;
	m_mortar.aimProcessedLogged = false;
	m_mortar.aimTrajectorySamples = 0;
	m_mortar.aimLastSampleTime = 0.0f;
	m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);

	int clip1 = -1;
	int clip2 = -1;
	int ammoType1 = -1;
	int ammoType2 = -1;
	CClassInterface::getWeaponClip(pMortar, &clip1, &clip2);
	CClassInterface::getAmmoTypes(pMortar, &ammoType1, &ammoType2);
	if (ammoType1 >= 0)
		m_mortar.ammoBefore = getAmmo(static_cast<std::size_t>(ammoType1));

	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, "mortar-action");
	if (isEmpiresCommanderMoveActive() && engine != nullptr)
	{
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "mortar-action", 0.0f);
	haltEmpiresFootLocomotion("mortar-action");
	m_iButtons = 0;
	m_pButtons->letGo(IN_DUCK);
	m_pButtons->duck(true);
	selectWeaponName(mortarClassName);
	m_mortar.state = EmpiresMortarActionState::WAITING_FOR_ACTIVE;

	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires mortar action=armed team=%d class=%d class_property=%s index=%d userid=%d weapon=%s weapon_index=%d shell_baseline=%d ammo_before=%d deadline=%.3f",
			team, classId, classPropertyName != nullptr ? classPropertyName : "<unknown>",
			m_mortar.expectedIndex, m_mortar.expectedUserId,
			mortarClassName, engine->IndexOfEdict(pMortar),
			m_mortar.shellBaseline, m_mortar.ammoBefore,
			m_mortar.deadline);
	}
	return true;
}

bool CBotEmpires::requestEmpiresMortarAtEnemyOnce(edict_t* pTarget)
{
	if (hasActiveHumanCommanderOrder() || pTarget == nullptr || pTarget->IsFree() ||
		!CBotGlobals::entityIsValid(pTarget) ||
		!CBotGlobals::entityIsAlive(pTarget) ||
		!isEnemy(pTarget, false) || !isVisible(pTarget))
	{
		return false;
	}

	const float targetDistance = distanceFrom(pTarget);
	if (!std::isfinite(targetDistance) ||
		targetDistance < kEmpiresGrenadierMortarMinRange ||
		targetDistance > kEmpiresGrenadierMortarMaxRange)
	{
		return false;
	}

	const Vector targetOrigin = CBotGlobals::entityOrigin(pTarget);
	if (!requestEmpiresMortarAtPointOnce(targetOrigin))
		return false;

	if (logger != nullptr && engine != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires mortar tactic=target-snapshot owner_userid=%d target_userid=%d target_index=%d target_origin=(%.1f %.1f %.1f) distance=%.1f",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(pTarget),
			engine->IndexOfEdict(pTarget), targetOrigin.x, targetOrigin.y,
			targetOrigin.z, targetDistance);
	}
	return true;
}

// Mortar one shell at a fixed point (no sight needed: the shell flies an arc).
bool CBotEmpires::requestEmpiresMortarAtPointOnce(const Vector& targetOrigin, bool checkArc)
{
	if (!targetOrigin.IsValid() || !requestEmpiresMortarFireOnce())
		return false;

	// The normal action remains responsible for weapon selection, posture,
	// readiness, input and shell observation. This only supplies a snapshot of
	// the currently visible target to the already verified ballistic helper.
	m_mortar.aimRequested = true;
	m_mortar.aimCheckArc = checkArc;
	m_mortar.aimTargetWaypoint = -1;
	m_mortar.aimTarget = targetOrigin;
	m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
	m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimComputed = false;
	m_mortar.aimViewApplied = false;
	m_mortar.aimProcessedLogged = false;
	m_mortar.aimTrajectorySamples = 0;
	m_mortar.aimLastSampleTime = 0.0f;
	m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	return true;
}

bool CBotEmpires::requestEmpiresMineFireOnce()
{
	const int team = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetTeamIndex() : -1;
	const char* mineClassName = empiresMineClassName(team);
	if (isEmpiresMineActionActive() ||
		isEmpiresMortarActionActive() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pButtons == nullptr || engine == nullptr || gpGlobals == nullptr ||
		playerinfomanager == nullptr || mineClassName == nullptr ||
		!m_pPlayerInfo->IsConnected() || m_pPlayerInfo->IsObserver() ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0)
	{
		return false;
	}

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown,
		classPropertyName) || classId != EMP_CLASS_GRENADIER)
	{
		return false;
	}
	(void)classDesired;
	(void)classDesiredKnown;

	CBaseHandle* pWeaponList = CClassInterface::getWeaponList(m_pEdict);
	if (pWeaponList == nullptr)
		return false;

	edict_t* pMine = nullptr;
	for (int slot = 0; slot < MAX_WEAPONS; ++slot)
	{
		const int weaponIndex = pWeaponList[slot].GetEntryIndex();
		if (weaponIndex <= 0)
			continue;

		edict_t* pWeapon = engine->PEntityOfEntIndex(weaponIndex);
		if (pWeapon == nullptr || pWeapon->IsFree() ||
			pWeapon->GetClassName() == nullptr ||
			std::strcmp(pWeapon->GetClassName(), mineClassName) != 0 ||
			CClassInterface::getWeaponState(pWeapon) == WEAPON_NOT_CARRIED)
		{
			continue;
		}

		pMine = pWeapon;
		break;
	}

	if (pMine == nullptr)
		return false;

	m_mine.team = team;
	m_mine.expectedIndex = engine->IndexOfEdict(m_pEdict);
	m_mine.expectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_mine.expectedEdict = m_pEdict;
	m_mine.weapon = pMine;
	m_mine.projectileBaseline = countEmpiresMineProjectiles(team);
	m_mine.projectileIndex = -1;
	m_mine.ammoBefore = -1;
	m_mine.ammoAfter = -1;
	m_mine.frames = 0;
	m_mine.deployObservations = 0;
	m_mine.settledFrames = 0;
	m_mine.triggerTargetUserId = -1;
	m_mine.triggerTargetIndex = -1;
	m_mine.triggerTargetHealthBefore = -1;
	m_mine.triggerTargetHealthAfter = -1;
	m_mine.triggerTargetEdict = nullptr;
	m_mine.triggerMode = false;
	m_mine.triggerDelaySeconds = 0.0f;
	m_mine.triggerPositionLogged = false;
	m_mine.triggerHoldLogged = false;
	m_mine.triggerImpactLogged = false;
	m_mine.triggerNaturalDeathLogged = false;
	m_mine.attackLogged = false;
	m_mine.releaseLogged = false;
	m_mine.deployLogged = false;
	m_mine.activationLast = -1;
	m_mine.activationUnavailableLogged = false;
	m_mine.activationLogged = false;
	m_mine.deployedTime = 0.0f;
	m_mine.deadline = gpGlobals->curtime + 12.0f;
	m_mine.projectileDeadline = 0.0f;

	int ammoType1 = -1;
	int ammoType2 = -1;
	CClassInterface::getAmmoTypes(pMine, &ammoType1, &ammoType2);
	if (ammoType1 >= 0)
		m_mine.ammoBefore = getAmmo(static_cast<std::size_t>(ammoType1));

	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, "mine-action");
	if (isEmpiresCommanderMoveActive() && engine != nullptr)
	{
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "mine-action", 0.0f);
	haltEmpiresFootLocomotion("mine-action");
	m_iButtons = 0;
	m_pButtons->letGo(IN_ATTACK);
	m_pButtons->letGo(IN_ATTACK2);
	m_pButtons->letGo(IN_RELOAD);
	m_pButtons->letGo(IN_DUCK);
	selectWeaponName(mineClassName);
	m_mine.state = EmpiresMineActionState::WAITING_FOR_ACTIVE;

	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires mine action=armed team=%d class=%d class_property=%s index=%d userid=%d weapon=%s weapon_index=%d projectile_baseline=%d ammo_before=%d deadline=%.3f",
			team, classId, classPropertyName != nullptr ? classPropertyName : "<unknown>",
			m_mine.expectedIndex, m_mine.expectedUserId,
			mineClassName, engine->IndexOfEdict(pMine),
			m_mine.projectileBaseline,
			m_mine.ammoBefore, m_mine.deadline);
	}
	return true;
}

bool CBotEmpires::requestEmpiresMineTriggerOnce(const int targetUserId,
	const float triggerDelaySeconds)
{
	if (targetUserId < 0 || triggerDelaySeconds < 0.0f ||
		triggerDelaySeconds > 8.0f || m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0 ||
		engine == nullptr || playerinfomanager == nullptr)
	{
		return false;
	}

	edict_t* pTargetEdict = CBotGlobals::playerByUserId(targetUserId);
	CBot* pTargetBase = pTargetEdict != nullptr ?
		CBots::getBotPointer(pTargetEdict) : nullptr;
	CBotEmpires* pTargetBot = pTargetBase != nullptr ?
		static_cast<CBotEmpires*>(pTargetBase) : nullptr;
	IPlayerInfo* pTargetInfo = pTargetEdict != nullptr ?
		playerinfomanager->GetPlayerInfo(pTargetEdict) : nullptr;
	const int team = m_pPlayerInfo->GetTeamIndex();
	const bool targetValid = pTargetBot != nullptr &&
		pTargetEdict != m_pEdict && !pTargetEdict->IsFree() &&
		pTargetBot->getController() != nullptr && pTargetInfo != nullptr &&
		pTargetInfo->IsConnected() && !pTargetInfo->IsObserver() &&
		!pTargetInfo->IsDead() && pTargetInfo->GetHealth() > 0 &&
		pTargetInfo->GetTeamIndex() != team &&
		(team == EMP_TEAM_NF || team == EMP_TEAM_BE);
	if (!targetValid)
		return false;

	if (!requestEmpiresMineFireOnce())
		return false;

	m_mine.triggerTargetUserId = targetUserId;
	m_mine.triggerTargetIndex = engine->IndexOfEdict(pTargetEdict);
	m_mine.triggerTargetHealthBefore = pTargetInfo->GetHealth();
	m_mine.triggerTargetHealthAfter = -1;
	m_mine.triggerTargetEdict = pTargetEdict;
	m_mine.triggerMode = true;
	m_mine.triggerDelaySeconds = triggerDelaySeconds;
	m_mine.triggerPositionLogged = false;
	m_mine.triggerHoldLogged = false;
	m_mine.triggerImpactLogged = false;

	// The target is controlled only by this bounded diagnostic fixture. This
	// does not alter mine state or damage; normal Empires mine think code still
	// owns the trigger and detonation.
	pTargetBot->prepareEmpiresEnemyLosFixture();
	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires mine trigger=armed index=%d userid=%d team=%d target_index=%d target_userid=%d target_team=%d target_health_before=%d mode=debug-only automatic-deploy-then-engine-trigger target_hold_seconds=%.3f deadline=%.3f",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			team, m_mine.triggerTargetIndex, targetUserId,
			pTargetInfo->GetTeamIndex(),
			m_mine.triggerTargetHealthBefore,
			m_mine.triggerDelaySeconds,
			m_mine.deadline);
	}
	return true;
}

bool CBotEmpires::requestEmpiresScoutBinocularOnce(const int scoutUserId,
	const int targetUserId)
{
	if (scoutUserId < 0 || targetUserId < 0 || scoutUserId == targetUserId ||
		engine == nullptr || playerinfomanager == nullptr)
		return false;

	edict_t* pScoutEdict = CBotGlobals::playerByUserId(scoutUserId);
	edict_t* pTargetEdict = CBotGlobals::playerByUserId(targetUserId);
	CBot* pScoutBase = pScoutEdict != nullptr ?
		CBots::getBotPointer(pScoutEdict) : nullptr;
	CBotEmpires* pScout = pScoutBase != nullptr ?
		static_cast<CBotEmpires*>(pScoutBase) : nullptr;
	if (pScout == nullptr)
		return false;

	return pScout->requestEmpiresScoutBinocularTarget(pTargetEdict, false);
}

bool CBotEmpires::requestEmpiresScoutBinocularBuildingOnce(
	const int scoutUserId, const int buildingIndex)
{
	if (scoutUserId < 0 || buildingIndex <= 0 || engine == nullptr)
		return false;

	edict_t* pScoutEdict = CBotGlobals::playerByUserId(scoutUserId);
	edict_t* pBuildingEdict = engine->PEntityOfEntIndex(buildingIndex);
	CBot* pScoutBase = pScoutEdict != nullptr ?
		CBots::getBotPointer(pScoutEdict) : nullptr;
	CBotEmpires* pScout = pScoutBase != nullptr ?
		static_cast<CBotEmpires*>(pScoutBase) : nullptr;
	if (pScout == nullptr)
		return false;

	return pScout->requestEmpiresScoutBinocularTarget(pBuildingEdict, true);
}

bool CBotEmpires::observeEmpiresScoutSkillsOnce(const int scoutUserId)
{
	if (scoutUserId < 0 || engine == nullptr || playerinfomanager == nullptr ||
		logger == nullptr)
		return false;

	edict_t* pScoutEdict = CBotGlobals::playerByUserId(scoutUserId);
	CBot* pScoutBase = pScoutEdict != nullptr ?
		CBots::getBotPointer(pScoutEdict) : nullptr;
	CBotEmpires* pScout = pScoutBase != nullptr ?
		static_cast<CBotEmpires*>(pScoutBase) : nullptr;
	if (pScout == nullptr ||
		pScout->m_pEdict == nullptr || pScout->m_pPlayerInfo == nullptr ||
		pScout->m_pPlayerInfo->IsDead() || pScout->m_pPlayerInfo->GetHealth() <= 0)
		return false;

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	const bool classKnown = pScout->readEmpiresClass(pScout->m_pEdict,
		classId, classDesired, classDesiredKnown, classPropertyName);
	int skills[4] = {};
	bool skillKnown[4] = {};
	for (int slot = 0; slot < 4; ++slot)
	{
		char propertyName[32] = {};
		snprintf(propertyName, sizeof(propertyName), "m_iSkill%d", slot + 1);
		skillKnown[slot] = pScout->readEmpiresEntityIntProperty(
			pScout->m_pEdict, propertyName, skills[slot]);
	}

	logger->Log(LogLevel::INFO,
		"Empires scout personal-skill-observation userid=%d index=%d alive=%d team=%d class_known=%d class=%d class_property=%s skill1_known=%d skill1=%d skill2_known=%d skill2=%d skill3_known=%d skill3=%d skill4_known=%d skill4=%d source=dynamic-public-property not_squad_leader_skill_observation=1 static_scout_enhanced_senses=32 static_autospot_radius=2000 static_autospot_infantry_radius=0",
		scoutUserId, engine->IndexOfEdict(pScout->m_pEdict),
		pScout->m_pPlayerInfo->IsDead() ? 0 : 1,
		pScout->m_pPlayerInfo->GetTeamIndex(), classKnown ? 1 : 0, classId,
		classPropertyName != nullptr ? classPropertyName : "<unknown>",
		skillKnown[0] ? 1 : 0, skills[0], skillKnown[1] ? 1 : 0, skills[1],
		skillKnown[2] ? 1 : 0, skills[2], skillKnown[3] ? 1 : 0, skills[3]);
	return true;
}


bool CBotEmpires::requestEmpiresScoutBinocularTarget(edict_t* pTargetEdict,
	const bool targetBuilding)
{
	if (isEmpiresScoutBinocularActionActive() ||
		m_pEdict == nullptr ||
		m_pEdict->IsFree() || pTargetEdict == nullptr || pTargetEdict->IsFree() ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pButtons == nullptr || m_pWeapons == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || m_pPlayerInfo->IsObserver() ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0)
		return false;

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired,
		classDesiredKnown, classPropertyName) || classId != EMP_CLASS_SCOUT)
		return false;
	(void)classDesired;
	(void)classDesiredKnown;
	(void)classPropertyName;

	IPlayerInfo* pTargetInfo = !targetBuilding ?
		playerinfomanager->GetPlayerInfo(pTargetEdict) : nullptr;
	const int team = m_pPlayerInfo->GetTeamIndex();
	int targetTeam = -1;
	const bool targetTeamKnown = readEmpiresEntityIntProperty(
		pTargetEdict, "m_iTeamNum", targetTeam);
	const char* targetClassName = pTargetEdict->GetClassName();
	const bool validBuilding = targetBuilding && targetClassName != nullptr &&
		std::strncmp(targetClassName, "emp_building_", 13) == 0 &&
		targetTeamKnown && (targetTeam == EMP_TEAM_NF || targetTeam == EMP_TEAM_BE) &&
		targetTeam != team;
	const bool validPlayer = !targetBuilding && pTargetInfo != nullptr &&
		pTargetInfo->IsConnected() && !pTargetInfo->IsObserver() &&
		!pTargetInfo->IsDead() && pTargetInfo->GetHealth() > 0 &&
		pTargetEdict != m_pEdict && pTargetInfo->GetTeamIndex() != team &&
		(pTargetInfo->GetTeamIndex() == EMP_TEAM_NF ||
		 pTargetInfo->GetTeamIndex() == EMP_TEAM_BE);
	if ((!validBuilding && !validPlayer) ||
		(team != EMP_TEAM_NF && team != EMP_TEAM_BE))
		return false;

	const char* binocularClassName = empiresBinocularClassName(team);
	if (binocularClassName == nullptr)
		return false;

	CBaseHandle* pWeaponList = CClassInterface::getWeaponList(m_pEdict);
	if (pWeaponList == nullptr)
		return false;
	edict_t* pBinoculars = nullptr;
	for (int slot = 0; slot < MAX_WEAPONS; ++slot)
	{
		const int weaponIndex = pWeaponList[slot].GetEntryIndex();
		if (weaponIndex <= 0)
			continue;
		edict_t* pWeapon = engine->PEntityOfEntIndex(weaponIndex);
		if (pWeapon == nullptr || pWeapon->IsFree() ||
			pWeapon->GetClassName() == nullptr ||
			std::strcmp(pWeapon->GetClassName(), binocularClassName) != 0 ||
			CClassInterface::getWeaponState(pWeapon) == WEAPON_NOT_CARRIED)
			continue;
		pBinoculars = pWeapon;
		break;
	}
	if (pBinoculars == nullptr)
		return false;

	m_scoutBino.expectedIndex = engine->IndexOfEdict(m_pEdict);
	m_scoutBino.expectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_scoutBino.expectedEdict = m_pEdict;
	m_scoutBino.targetEdict = pTargetEdict;
	m_scoutBino.targetIndex = engine->IndexOfEdict(pTargetEdict);
	m_scoutBino.targetUserId = validPlayer ?
		pTargetInfo->GetUserID() : -1;
	m_scoutBino.targetTeam = validBuilding ? targetTeam :
		pTargetInfo->GetTeamIndex();
	m_scoutBino.targetBuilding = validBuilding;
	m_scoutBino.weapon = pBinoculars;
	m_scoutBino.frames = 0;
	m_scoutBino.deadline = gpGlobals->curtime + 12.0f;
	m_scoutBino.aimUntil = 0.0f;
	m_scoutBino.attackLogged = false;
	m_scoutBino.releaseLogged = false;
	m_scoutBino.propertyBaselineLogged = false;
	m_scoutBino.spotTransitionLogged = false;
	m_scoutBino.baselineSpotter = -1;
	m_scoutBino.baselineSpotterKnown = false;
	m_scoutBino.baselineSpotted = false;
	m_scoutBino.baselineSpottedKnown = false;
	m_scoutBino.baselineVisibilityState = -1;
	m_scoutBino.baselineVisibilityKnown = false;
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG, "scout-binoculars");
	if (isEmpiresCommanderMoveActive() && engine != nullptr)
	{
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	haltEmpiresFootLocomotion("scout-binoculars");
	m_iButtons = 0;
	m_pButtons->letGo(IN_USE);
	selectWeaponName(binocularClassName);
	m_scoutBino.state =
		EmpiresScoutBinocularActionState::WAITING_FOR_ACTIVE;

	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires scout binocular action=armed index=%d userid=%d team=%d class=%d target_index=%d target_userid=%d target_building=%d target_class=%s target_team=%d weapon=%s weapon_index=%d deadline=%.3f protocol=select-aim-primary-attack",
			m_scoutBino.expectedIndex,
			m_scoutBino.expectedUserId, team, classId,
			m_scoutBino.targetIndex,
			m_scoutBino.targetUserId,
			targetBuilding ? 1 : 0,
			targetClassName != nullptr ? targetClassName : "<none>",
			m_scoutBino.targetTeam,
			binocularClassName,
			engine->IndexOfEdict(pBinoculars),
			m_scoutBino.deadline);
	return true;
}

bool CBotEmpires::requestEmpiresMortarAimOnce(const int targetWaypoint)
{
	if (targetWaypoint < 0 || targetWaypoint >= CWaypoints::MAX_WAYPOINTS)
		return false;

	const int team = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetTeamIndex() : -1;
	if (team != EMP_TEAM_NF)
		return false;

	constexpr int kMortarAimStartWaypoint = 147;
	CWaypoint* pStart = CWaypoints::getWaypoint(kMortarAimStartWaypoint);
	CWaypoint* pTarget = CWaypoints::getWaypoint(targetWaypoint);
	if (pStart == nullptr || pTarget == nullptr || !pStart->isUsed() ||
		!pTarget->isUsed())
	{
		return false;
	}

	Vector startOrigin = pStart->getOrigin();
	const Vector targetOrigin = pTarget->getOrigin();
	const Vector separation = targetOrigin - startOrigin;
	if (!startOrigin.IsValid() || !targetOrigin.IsValid() ||
		separation.Length2DSqr() < 1.0f)
	{
		return false;
	}

	if (!requestEmpiresMortarFireOnce())
		return false;

	// Fixed actor placement is limited to this debug-only command. The mortar
	// action itself continues through the normal controller/RunPlayerMove path.
	m_pController->SetAbsOrigin(startOrigin);
	QAngle startAngles(0.0f,
		RAD2DEG(std::atan2(separation.y, separation.x)), 0.0f);
	m_pController->SetAbsAngles(startAngles);
	m_mortar.aimRequested = true;
	m_mortar.aimTargetWaypoint = targetWaypoint;
	m_mortar.aimTarget = targetOrigin;
	m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
	m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimComputed = false;
	m_mortar.aimViewApplied = false;
	m_mortar.aimProcessedLogged = false;
	m_mortar.aimTrajectorySamples = 0;
	m_mortar.aimLastSampleTime = 0.0f;
	m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);

	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires mortar aim=armed index=%d userid=%d start_waypoint=%d target_waypoint=%d start=(%.1f %.1f %.1f) target=(%.1f %.1f %.1f) separation=%.1f",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			kMortarAimStartWaypoint, targetWaypoint, startOrigin.x, startOrigin.y,
			startOrigin.z, targetOrigin.x, targetOrigin.y, targetOrigin.z,
			separation.Length());
	}
	return true;
}

bool CBotEmpires::prepareEmpiresEngineerRepairFixture(const int buildingIndex)
{
	if (servertools == nullptr)
		return false;

	CBaseEntity* pBuilding = nullptr;
	if (buildingIndex >= 0)
		pBuilding = servertools->GetBaseEntityByEntIndex(buildingIndex);
	else
		pBuilding = servertools->FindEntityByClassname(nullptr, "emp_building_nf_barracks");

	if (pBuilding == nullptr)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair fixture failed: NF Barracks entity not found index=%d",
				buildingIndex);
		return false;
	}

	if (!servertools->SetKeyValue(pBuilding, "targetname", "rcbot_engineer_fixture_barracks"))
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair fixture failed: could not assign Barracks targetname index=%d",
				buildingIndex);
		return false;
	}

	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires engineer repair fixture prepared: NF Barracks targetname=rcbot_engineer_fixture_barracks requested_index=%d",
			buildingIndex);
	return true;
}

bool CBotEmpires::damageEmpiresEngineerRepairFixture(const int damage,
	const char* buildingClass)
{
	if (servertools == nullptr || damage <= 0 || buildingClass == nullptr)
		return false;

	edict_t* pBuildingEdict = nullptr;
	for (CBaseEntity* pEntity = servertools->FirstEntity(); pEntity != nullptr;
		pEntity = servertools->NextEntity(pEntity))
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ?
			pUnknown->GetNetworkable() : nullptr;
		const char* className = pNetworkable != nullptr ?
			pNetworkable->GetClassName() : nullptr;
		// A number selects the entity index instead of a class name.
		const bool byIndex = buildingClass[0] >= '0' && buildingClass[0] <= '9';
		if (className != nullptr && (byIndex ?
			engine != nullptr && pNetworkable->GetEdict() != nullptr &&
				engine->IndexOfEdict(pNetworkable->GetEdict()) == std::atoi(buildingClass) :
			std::strcmp(className, buildingClass) == 0))
		{
			pBuildingEdict = pNetworkable->GetEdict();
			break;
		}
	}

	if (pBuildingEdict == nullptr)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair fixture damage failed: NF Barracks edict unavailable damage=%d",
				damage);
		return false;
	}

	int healthBefore = -1;
	int maxHealth = -1;
	if (!readEmpiresEntityIntProperty(pBuildingEdict, "m_iHealth", healthBefore) ||
		!readEmpiresEntityIntProperty(pBuildingEdict, "m_iMaxHealth", maxHealth))
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair fixture damage failed: dynamic health properties unavailable index=%d damage=%d",
				engine != nullptr ? engine->IndexOfEdict(pBuildingEdict) : -1, damage);
		return false;
	}

	if (healthBefore <= 0 || maxHealth <= 1)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair fixture damage failed: building_index=%d health=%d max_health=%d damage=%d",
				engine != nullptr ? engine->IndexOfEdict(pBuildingEdict) : -1,
				healthBefore, maxHealth, damage);
		return false;
	}

	const int targetHealth = (std::max)(1,
		(std::min)(maxHealth - 1, healthBefore - damage));
	if (!writeEmpiresEntityIntProperty(pBuildingEdict, "m_iHealth", targetHealth))
		return false;
	int healthAfter = -1;
	const bool readback = readEmpiresEntityIntProperty(
		pBuildingEdict, "m_iHealth", healthAfter);

	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires engineer repair fixture damage result=dynamic-property-write building_index=%d class=%s health_before=%d target_health=%d health_after=%d max_health=%d damage=%d readback=%d changed=%d",
			engine != nullptr ? engine->IndexOfEdict(pBuildingEdict) : -1,
			buildingClass, healthBefore, targetHealth, healthAfter, maxHealth, damage,
			readback ? 1 : 0, readback && healthAfter < healthBefore ? 1 : 0);
	return readback && healthAfter < healthBefore;
}

bool CBotEmpires::scanEmpiresEngineerRepairVisibility(const int buildingIndex)
{
	if (servertools == nullptr || engine == nullptr || m_pEdict == nullptr ||
		m_pEdict->IsFree() || gpGlobals == nullptr)
	{
		return false;
	}

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	const char* buildingClass = team == EMP_TEAM_NF ?
		"emp_building_nf_barracks" : "emp_building_imp_barracks";
	CBaseEntity* pBuilding = buildingIndex >= 0 ?
		servertools->GetBaseEntityByEntIndex(buildingIndex) :
		servertools->FindEntityByClassname(nullptr, buildingClass);
	if (pBuilding == nullptr)
		return false;

	IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pBuilding);
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	edict_t* pBuildingEdict = pNetworkable != nullptr ?
		pNetworkable->GetEdict() : nullptr;
	const ICollideable* pCollision = pBuildingEdict != nullptr ?
		pBuildingEdict->GetCollideable() : nullptr;
	if (pBuildingEdict == nullptr || pBuildingEdict->IsFree() ||
		pCollision == nullptr)
	{
		return false;
	}

	const Vector collisionOrigin = pCollision->GetCollisionOrigin();
	const Vector mins = pCollision->OBBMins();
	const Vector maxs = pCollision->OBBMaxs();
	const Vector center = collisionOrigin + (mins + maxs) * 0.5f;
	const Vector midX = (mins + maxs) * 0.5f;
	const Vector targetPoints[] =
	{
		center,
		collisionOrigin + Vector(mins.x, midX.y, midX.z),
		collisionOrigin + Vector(maxs.x, midX.y, midX.z),
		collisionOrigin + Vector(midX.x, mins.y, midX.z),
		collisionOrigin + Vector(midX.x, maxs.y, midX.z),
		collisionOrigin + Vector(midX.x, midX.y, mins.z),
		collisionOrigin + Vector(midX.x, midX.y, maxs.z),
		collisionOrigin + Vector(mins.x, mins.y, midX.z),
		collisionOrigin + Vector(maxs.x, maxs.y, midX.z)
	};
	const char* const targetNames[] =
	{
		"center", "min-x", "max-x", "min-y", "max-y", "bottom", "top",
		"min-corner", "max-corner"
	};

	int usedWaypoints = 0;
	int visibleWaypoints = 0;
	int firstWaypoint = -1;
	int firstTarget = -1;
	Vector firstEye;
	Vector firstPoint;
	for (int waypointId = 0; waypointId < CWaypoints::numWaypoints();
		++waypointId)
	{
		CWaypoint* pWaypoint = CWaypoints::getWaypoint(waypointId);
		if (pWaypoint == nullptr || !pWaypoint->isUsed() ||
			!pWaypoint->forTeam(team))
		{
			continue;
		}

		++usedWaypoints;
		// RCBot2 waypoint origins are feet-adjacent map anchors.  The current
		// Empires player eye is approximately 28 units above this map-space
		// origin after normal ground settling.  This is a hypothetical trace
		// only; the scan never teleports the bot or submits input.
		const Vector eye = pWaypoint->getOrigin() + Vector(0.0f, 0.0f, 28.0f);
		int visibleTarget = -1;
		for (int targetId = 0;
			targetId < static_cast<int>(sizeof(targetPoints) / sizeof(targetPoints[0]));
			++targetId)
		{
			if (CBotGlobals::isShotVisible(m_pEdict, eye,
				targetPoints[targetId], pBuildingEdict))
			{
				visibleTarget = targetId;
				break;
			}
		}

		if (visibleTarget < 0)
			continue;

		++visibleWaypoints;
		if (firstWaypoint < 0)
		{
			firstWaypoint = waypointId;
			firstTarget = visibleTarget;
			firstEye = eye;
			firstPoint = targetPoints[visibleTarget];
		}
		if (logger != nullptr)
		{
			logger->Log(LogLevel::INFO,
				"Empires engineer repair visibility scan=candidate waypoint=%d target=%s eye=(%.1f,%.1f,%.1f) target_point=(%.1f,%.1f,%.1f)",
				waypointId, targetNames[visibleTarget], eye.x, eye.y, eye.z,
				targetPoints[visibleTarget].x, targetPoints[visibleTarget].y,
				targetPoints[visibleTarget].z);
		}
	}

	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires engineer repair visibility scan=result=%s building_index=%d building_class=%s used_waypoints=%d visible_waypoints=%d first_waypoint=%d first_target=%s first_eye=(%.1f,%.1f,%.1f) first_point=(%.1f,%.1f,%.1f) input=none movement=none",
			visibleWaypoints > 0 ? "PASS" : "NO_VISIBLE_WAYPOINTS",
			engine->IndexOfEdict(pBuildingEdict), buildingClass, usedWaypoints,
			visibleWaypoints, firstWaypoint,
			firstTarget >= 0 ? targetNames[firstTarget] : "none",
			firstEye.x, firstEye.y, firstEye.z,
			firstPoint.x, firstPoint.y, firstPoint.z);
	}
	return true;
}

bool CBotEmpires::scanEmpiresEngineerRepairVisibilityAllBuildings()
{
	if (servertools == nullptr || engine == nullptr || m_pEdict == nullptr ||
		m_pEdict->IsFree() || gpGlobals == nullptr)
	{
		return false;
	}

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	// Read-only binary audit evidence identified 400 HU as the current
	// EngineerKit PrimaryAttack trace distance. This classifies candidates
	// only; it does not alter repair behavior or add a range rule.
	constexpr float kObservedEngineerTraceWindow = 400.0f;

	int usedWaypoints = 0;
	for (int waypointId = 0; waypointId < CWaypoints::numWaypoints();
		++waypointId)
	{
		CWaypoint* pWaypoint = CWaypoints::getWaypoint(waypointId);
		if (pWaypoint != nullptr && pWaypoint->isUsed() &&
			pWaypoint->forTeam(team))
		{
			++usedWaypoints;
		}
	}

	int buildings = 0;
	int buildingsWithVisibleWaypoints = 0;
	int buildingsWithinObservedTrace = 0;
	bool foundBuilding = false;

	for (CBaseEntity* pBuilding = servertools->FirstEntity();
		pBuilding != nullptr;
		pBuilding = servertools->NextEntity(pBuilding))
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pBuilding);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ?
			pUnknown->GetNetworkable() : nullptr;
		const char* className = pNetworkable != nullptr ?
			pNetworkable->GetClassName() : nullptr;
		if (!isEmpiresRepairableBuildingClass(className, team))
		{
			continue;
		}

		edict_t* pBuildingEdict = pNetworkable->GetEdict();
		const int buildingTeam = pBuildingEdict != nullptr ?
			CClassInterface::getTeam(pBuildingEdict) : 0;
		if (pBuildingEdict == nullptr || pBuildingEdict->IsFree() ||
			(buildingTeam > 0 && buildingTeam != team))
		{
			continue;
		}

		const ICollideable* pCollision = pBuildingEdict->GetCollideable();
		if (pCollision == nullptr)
			continue;

		foundBuilding = true;
		++buildings;
		const int buildingIndex = engine->IndexOfEdict(pBuildingEdict);
		const Vector collisionOrigin = pCollision->GetCollisionOrigin();
		const Vector mins = pCollision->OBBMins();
		const Vector maxs = pCollision->OBBMaxs();
		const Vector mid = (mins + maxs) * 0.5f;
		const Vector targetPoints[] =
		{
			collisionOrigin + mid,
			collisionOrigin + Vector(mid.x, mid.y, maxs.z)
		};
		const char* const targetNames[] = { "center", "top" };

		int visibleWaypoints = 0;
		int inTraceWaypoints = 0;
		int nearestWaypoint = -1;
		int nearestTarget = -1;
		float nearestDistance = 1.0e30f;
		float nearestInTraceDistance = 1.0e30f;
		for (int waypointId = 0; waypointId < CWaypoints::numWaypoints();
			++waypointId)
		{
			CWaypoint* pWaypoint = CWaypoints::getWaypoint(waypointId);
			if (pWaypoint == nullptr || !pWaypoint->isUsed() ||
				!pWaypoint->forTeam(team))
			{
				continue;
			}

			const Vector eye = pWaypoint->getOrigin() + Vector(0.0f, 0.0f, 28.0f);
			for (int targetId = 0; targetId < 2; ++targetId)
			{
				if (!CBotGlobals::isShotVisible(m_pEdict, eye,
					targetPoints[targetId], pBuildingEdict))
				{
					continue;
				}

				const float distance = (targetPoints[targetId] - eye).Length();
				++visibleWaypoints;
				if (distance < nearestDistance)
				{
					nearestDistance = distance;
					nearestWaypoint = waypointId;
					nearestTarget = targetId;
				}
				if (distance <= kObservedEngineerTraceWindow)
				{
					++inTraceWaypoints;
					nearestInTraceDistance = (std::min)(nearestInTraceDistance, distance);
				}

				if (logger != nullptr)
				{
					logger->Log(LogLevel::INFO,
						"Empires engineer repair visibility all=candidate building_index=%d building_class=%s waypoint=%d target=%s distance=%.1f in_observed_trace_window=%d eye=(%.1f,%.1f,%.1f) target_point=(%.1f,%.1f,%.1f)",
						buildingIndex, className, waypointId, targetNames[targetId],
						distance, distance <= kObservedEngineerTraceWindow ? 1 : 0,
						eye.x, eye.y, eye.z, targetPoints[targetId].x,
						targetPoints[targetId].y, targetPoints[targetId].z);
				}
			}
		}

		if (visibleWaypoints > 0)
			++buildingsWithVisibleWaypoints;
		if (inTraceWaypoints > 0)
			++buildingsWithinObservedTrace;
		if (logger != nullptr)
		{
			logger->Log(LogLevel::INFO,
				"Empires engineer repair visibility all=building building_index=%d building_class=%s visible_waypoints=%d in_observed_trace_window=%d nearest_waypoint=%d nearest_target=%s nearest_distance=%.1f nearest_in_trace_distance=%.1f",
				buildingIndex, className, visibleWaypoints, inTraceWaypoints,
				nearestWaypoint, nearestTarget >= 0 ? targetNames[nearestTarget] : "none",
				nearestDistance < 1.0e29f ? nearestDistance : -1.0f,
				nearestInTraceDistance < 1.0e29f ? nearestInTraceDistance : -1.0f);
		}
	}

	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires engineer repair visibility all=result=%s team=%d used_waypoints=%d buildings=%d buildings_with_visible_waypoints=%d buildings_within_observed_trace_window=%d input=none movement=none observed_trace_window=%.1f",
			foundBuilding ? "PASS" : "NO_TEAM_BUILDINGS", team, usedWaypoints,
			buildings, buildingsWithVisibleWaypoints, buildingsWithinObservedTrace,
			kObservedEngineerTraceWindow);
	}
	return foundBuilding;
}

bool CBotEmpires::requestEmpiresEngineerRepairOnce(const int buildingIndex,
	const bool requireFullHealth)
{
	if (isEmpiresEngineerRepairActionActive() ||
		isEmpiresMortarActionActive() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || m_pController == nullptr || m_pButtons == nullptr ||
		engine == nullptr || gpGlobals == nullptr || servertools == nullptr ||
		!m_pPlayerInfo->IsConnected() || m_pPlayerInfo->IsObserver() ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0)
	{
		return false;
	}

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown,
		classPropertyName) || classId != EMP_CLASS_ENGINEER)
	{
		return false;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	edict_t* pSelectedBuilding = nullptr;
	edict_t* pFullHealthFallback = nullptr;
	float selectedDistance = 1.0e30f;
	float fallbackDistance = 1.0e30f;

	for (CBaseEntity* pEntity = servertools->FirstEntity(); pEntity != nullptr;
		pEntity = servertools->NextEntity(pEntity))
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ?
			pUnknown->GetNetworkable() : nullptr;
		edict_t* pCandidate = pNetworkable != nullptr ?
			pNetworkable->GetEdict() : nullptr;
		const char* className = pNetworkable != nullptr ?
			pNetworkable->GetClassName() : nullptr;
		const bool mapBuildable = buildingIndex >= 0 && className != nullptr &&
			(std::strcmp(className, "emp_eng_map_brush") == 0 || std::strcmp(className, "emp_eng_map_model") == 0);
		if (pCandidate == nullptr || pCandidate->IsFree() ||
			(!isEmpiresRepairableBuildingClass(className, team) && !mapBuildable))
		{
			continue;
		}

		const int candidateIndex = engine->IndexOfEdict(pCandidate);
		if (buildingIndex >= 0 && candidateIndex != buildingIndex)
			continue;

		const int candidateTeam = CClassInterface::getTeam(pCandidate);
		if (candidateTeam > 0 && candidateTeam != team)
			continue;

		int health = -1;
		int maxHealth = -1;
		if (!readEmpiresEntityIntProperty(pCandidate, "m_iHealth", health) ||
			!readEmpiresEntityIntProperty(pCandidate, "m_iMaxHealth", maxHealth) ||
			(mapBuildable && health <= 0))
		{
			continue;
		}

		const float distance = EmpiresBuildingDistance2D(pCandidate, getOrigin());
		if (health < maxHealth && distance < selectedDistance)
		{
			pSelectedBuilding = pCandidate;
			selectedDistance = distance;
		}
		else if (pFullHealthFallback == nullptr || distance < fallbackDistance)
		{
			pFullHealthFallback = pCandidate;
			fallbackDistance = distance;
		}
	}

	if (pSelectedBuilding == nullptr)
		pSelectedBuilding = pFullHealthFallback;
	if (pSelectedBuilding == nullptr)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair rejected: no friendly building found requested_index=%d team=%d",
				buildingIndex, team);
		return false;
	}

	int healthBefore = -1;
	int maxHealth = -1;
	if (!readEmpiresEntityIntProperty(pSelectedBuilding, "m_iHealth", healthBefore) ||
		!readEmpiresEntityIntProperty(pSelectedBuilding, "m_iMaxHealth", maxHealth))
	{
		return false;
	}

	const int selectedIndex = engine->IndexOfEdict(pSelectedBuilding);
	if (healthBefore >= maxHealth)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::WARN,
				"Empires engineer repair rejected: selected building already full index=%d class=%s health=%d max_health=%d requested_index=%d",
				selectedIndex, pSelectedBuilding->GetClassName(), healthBefore,
				maxHealth, buildingIndex);
		return false;
	}

	// Standalone ENGINEER_REPAIR (not a child welding pulse of barracks repair, build
	// assignment, refinery turret, deployable build-up, or vehicle repair assist) must
	// deterministically preempt competing modes such as OBJECTIVE_ATTACK (stress24 userid=24).
	const bool repairHasParent =
		m_engRepairAction.barracks.get() != nullptr ||
		m_buildAssign.stage > 0 ||
		m_turretBuild.refinery != 0 ||
		m_turretBuild.building != 0 ||
		m_deploy.stage > 0 ||
		m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST;
	if (!repairHasParent)
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::ENGINEER_REPAIR, "engineer-repair");

	// The explicit repair proof owns the bot's input window.  Suspend the
	// already-running normal route and its generic schedules so waypoint
	// steering cannot move the Engineer away while the kit is being tested.
	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		m_pNavigator->clear();
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	m_iButtons = 0;
	stopMoving();
	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires engineer repair=owns-input normal-route-suspended building_index=%d",
			selectedIndex);

	m_engRepairAction.team = team;
	m_engRepairAction.expectedIndex = engine->IndexOfEdict(m_pEdict);
	m_engRepairAction.expectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_engRepairAction.expectedEdict = m_pEdict;
	m_engRepairAction.building = pSelectedBuilding;
	m_engRepairAction.buildingIndex = selectedIndex;
	m_engRepairAction.healthBefore = healthBefore;
	m_engRepairAction.healthLast = healthBefore;
	m_engRepairAction.maxHealth = maxHealth;
	m_engRepairAction.frames = 0;
	m_engRepairAction.deadline =
		gpGlobals->curtime + kEmpiresEngineerRepairActionSeconds;
	m_engRepairAction.requireFullHealth = requireFullHealth;
	m_engRepairAction.progressLogged = false;
	m_engRepairAction.resetContactTracking(gpGlobals->curtime);
	m_engRepairAction.state =
		EmpiresEngineerRepairActionState::WAITING_FOR_ACTIVE;

	selectWeaponName(team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" :
		"weapon_emp_imp_engineer_kit");
	lookAtEdict(pSelectedBuilding);
	setLookAtTask(LOOK_EDICT);

	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires engineer repair=armed index=%d userid=%d team=%d class=%d class_property=%s building_index=%d building_class=%s building_distance=%.1f health_before=%d max_health=%d deadline=%.3f input=normal-primary-attack",
			m_engRepairAction.expectedIndex,
			m_engRepairAction.expectedUserId, team, classId,
			classPropertyName != nullptr ? classPropertyName : "<unknown>",
			selectedIndex, pSelectedBuilding->GetClassName(),
			distanceFrom(pSelectedBuilding), healthBefore, maxHealth,
			m_engRepairAction.deadline);
	return true;
}

bool CBotEmpires::requestEmpiresEngineerBuildOnce(const int targetWaypoint,
	const Vector* targetOverride, const bool requireFullHealth, const int buildItem)
{
	if ((targetOverride == nullptr && (targetWaypoint < 0 ||
		targetWaypoint >= CWaypoints::MAX_WAYPOINTS)) ||
		(targetOverride != nullptr && !targetOverride->IsValid()) ||
		(buildItem != 1 && buildItem != 2) ||
		isEmpiresEngineerRepairActionActive() ||
		isEmpiresEngineerBuildActionActive() ||
		isEmpiresMortarActionActive() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pButtons == nullptr || engine == nullptr || gpGlobals == nullptr ||
		servertools == nullptr || !m_pPlayerInfo->IsConnected() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0)
	{
		return false;
	}

	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown,
		classPropertyName) || classId != EMP_CLASS_ENGINEER)
	{
		return false;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	CWaypoint* pTarget = targetOverride == nullptr ?
		CWaypoints::getWaypoint(targetWaypoint) : nullptr;
	if (targetOverride == nullptr &&
		(pTarget == nullptr || !pTarget->isUsed() || !pTarget->forTeam(team) ||
		!pTarget->getOrigin().IsValid()))
	{
		return false;
	}

	int baselineMaxIndex = -1;
	const char* const turretClass = buildItem == 2 ?
		"emp_building_mlturret" : "emp_building_mgturret";
	const int baselineTurrets = countEmpiresEngineerTurrets(turretClass, &baselineMaxIndex);
	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		m_pNavigator->clear();
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	m_iButtons = 0;
	stopMoving();

	m_engBuildAction.team = team;
	m_engBuildAction.item = buildItem;
	m_engBuildAction.expectedIndex = engine->IndexOfEdict(m_pEdict);
	m_engBuildAction.expectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_engBuildAction.expectedEdict = m_pEdict;
	m_engBuildAction.targetWaypoint =
		targetOverride != nullptr ? -1 : targetWaypoint;
	// Current Empires waypoint anchors are 32 units above the player-foot
	// surface on this verified fixture.  Aim at that observed ground level so
	// the kit's own placement trace evaluates the surface rather than an
	// airborne waypoint anchor.  This is confined to the debug build probe.
	m_engBuildAction.target = targetOverride != nullptr ?
		*targetOverride : pTarget->getOrigin() - Vector(0.0f, 0.0f, 32.0f);
	m_engBuildAction.baselineTurrets = baselineTurrets;
	m_engBuildAction.baselineMaxIndex = baselineMaxIndex;
	m_engBuildAction.resultIndex = -1;
	m_engBuildAction.frames = 0;
	m_engBuildAction.commandRequested = false;
	m_engBuildAction.completionCommandRequested = false;
	m_engBuildAction.attackSubmitted = false;
	m_engBuildAction.baselineLogged = false;
	m_engBuildAction.selectionLogged = false;
	m_engBuildAction.resultObservedLogged = false;
	m_engBuildAction.requireFullHealth = requireFullHealth;
	m_engBuildAction.lastTraceIndex = -2;
	m_engBuildAction.lastTraceOwner = -2;
	m_engBuildAction.lastTraceMoveParent = -2;
	m_engBuildAction.lastTraceParent = -2;
	m_engBuildAction.lastTraceInfoOwner = -2;
	m_engBuildAction.lastTraceInfoParent = -2;
	m_engBuildAction.lastTraceInfoMoveParent = -2;
	m_engBuildAction.lastTraceInfoRootMoveParent = -2;
	m_engBuildAction.lastTraceHealth = -2;
	m_engBuildAction.lastTraceMaxHealth = -2;
	m_engBuildAction.lastTraceFullyBuilt = -2;
	m_engBuildAction.deadline =
		gpGlobals->curtime + kEmpiresEngineerBuildActionSeconds;
	m_engBuildAction.state =
		EmpiresEngineerBuildActionState::WAITING_FOR_ACTIVE;

	selectWeaponName(team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" :
		"weapon_emp_imp_engineer_kit");
	if (logger != nullptr)
		logger->Log(LogLevel::INFO,
			"Empires engineer build=armed index=%d userid=%d team=%d class=%d class_property=%s target_waypoint=%d target=(%.1f %.1f %.1f) baseline_turrets=%d baseline_max_index=%d deadline=%.3f input=normal-primary-attack",
			m_engBuildAction.expectedIndex,
			m_engBuildAction.expectedUserId, team, classId,
			classPropertyName != nullptr ? classPropertyName : "<unknown>",
			targetWaypoint, m_engBuildAction.target.x,
			m_engBuildAction.target.y,
			m_engBuildAction.target.z, baselineTurrets,
			baselineMaxIndex, m_engBuildAction.deadline);
	return true;
}

