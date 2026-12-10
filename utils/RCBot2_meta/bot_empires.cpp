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

	bool EmpiresIsMapBuildableClass(const char* className)
	{
		return className != nullptr &&
			(std::strcmp(className, "emp_eng_map_brush") == 0 ||
			 std::strcmp(className, "emp_eng_map_model") == 0);
	}

	// All emp_eng_map_brush brush entities in Empires maps have entityOrigin == (0,0,0);
	// their true world location exists only in WorldSpaceSurroundingBounds.
	Vector EmpiresBuildingWorldPos(edict_t* building)
	{
		if (building == nullptr || building->IsFree())
			return vec3_origin;
		if (EmpiresIsMapBuildableClass(building->GetClassName()))
		{
			ICollideable* col = building->GetCollideable();
			if (col != nullptr)
			{
				Vector bmins, bmaxs;
				col->WorldSpaceSurroundingBounds(&bmins, &bmaxs);
				return (bmins + bmaxs) * 0.5f;
			}
		}
		return CBotGlobals::entityOrigin(building);
	}

	// For map brushes/models (e.g. 2720-HU emp_slaughtered Bridge), returns 2D distance
	// to the brush AABB rather than its center or (0,0,0) entity origin.
	float EmpiresBuildingDistance2D(edict_t* building, const Vector& from)
	{
		if (building == nullptr || building->IsFree())
			return 1.0e9f;
		if (EmpiresIsMapBuildableClass(building->GetClassName()))
		{
			ICollideable* col = building->GetCollideable();
			if (col != nullptr)
			{
				Vector bmins, bmaxs;
				col->WorldSpaceSurroundingBounds(&bmins, &bmaxs);
				return EmpiresMapBrush::DistanceToAabb2D(
					bmins.x, bmins.y, bmaxs.x, bmaxs.y, from.x, from.y);
			}
		}
		return (CBotGlobals::entityOrigin(building) - from).Length2D();
	}

	bool BuildEmpiresSurfaceObb(edict_t* building, EmpiresEngineerSurface::BuildingObb& outObb,
		float& outBaseZ, EmpiresEngineerSurface::BuildingSurfaceKind& outKind)
	{
		if (building == nullptr || building->IsFree())
			return false;
		outKind = EmpiresEngineerSurface::ClassifyBuildingSurfaceKind(building->GetClassName());
		ICollideable* collide = building->GetCollideable();
		const Vector origin = CBotGlobals::entityOrigin(building);
		outBaseZ = origin.z;
		if (collide == nullptr)
		{
			outObb.originX = origin.x;
			outObb.originY = origin.y;
			outObb.originZ = origin.z;
			outObb.yawDeg = 0.0f;
			outObb.minX = -64.0f;
			outObb.minY = -64.0f;
			outObb.minZ = 0.0f;
			outObb.maxX = 64.0f;
			outObb.maxY = 64.0f;
			outObb.maxZ = 96.0f;
			return true;
		}
		if (outKind == EmpiresEngineerSurface::BuildingSurfaceKind::MapObject)
		{
			Vector bmins, bmaxs;
			collide->WorldSpaceSurroundingBounds(&bmins, &bmaxs);
			const Vector center = (bmins + bmaxs) * 0.5f;
			outObb.originX = center.x;
			outObb.originY = center.y;
			outObb.originZ = center.z;
			outObb.yawDeg = 0.0f;
			outObb.minX = bmins.x - center.x;
			outObb.minY = bmins.y - center.y;
			outObb.minZ = bmins.z - center.z;
			outObb.maxX = bmaxs.x - center.x;
			outObb.maxY = bmaxs.y - center.y;
			outObb.maxZ = bmaxs.z - center.z;
			outBaseZ = bmins.z;
			return true;
		}
		const Vector colOrigin = collide->GetCollisionOrigin();
		const QAngle colAngles = collide->GetCollisionAngles();
		const Vector mins = collide->OBBMins();
		const Vector maxs = collide->OBBMaxs();
		outObb.originX = colOrigin.x;
		outObb.originY = colOrigin.y;
		outObb.originZ = colOrigin.z;
		outObb.yawDeg = colAngles.y;
		outObb.minX = mins.x;
		outObb.minY = mins.y;
		outObb.minZ = mins.z;
		outObb.maxX = maxs.x;
		outObb.maxY = maxs.y;
		outObb.maxZ = maxs.z;
		outBaseZ = colOrigin.z;
		return true;
	}

	bool HasActiveVehicleInBuildingLane(EmpiresEngineerSurface::BuildingSurfaceKind kind,
		const EmpiresEngineerSurface::BuildingObb& obb)
	{
		if (kind != EmpiresEngineerSurface::BuildingSurfaceKind::VehicleFactory &&
			kind != EmpiresEngineerSurface::BuildingSurfaceKind::RepairPad)
			return false;
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotVehicle& veh : snap.vehicles)
		{
			if (!veh.alive)
				continue;
			const EmpiresEngineerSurface::Point3D l = EmpiresEngineerSurface::WorldToLocal(
				obb, { veh.origin.x, veh.origin.y, veh.origin.z });
			if (kind == EmpiresEngineerSurface::BuildingSurfaceKind::VehicleFactory)
			{
				if (l.x >= obb.minX - 100.0f && l.x <= obb.maxX + 750.0f &&
					std::fabs(l.y) <= 360.0f)
					return true;
			}
			else
			{
				if (std::fabs(l.x) <= 360.0f &&
					l.y >= obb.minY - 650.0f && l.y <= obb.maxY + 650.0f)
					return true;
			}
		}
		return false;
	}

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
	// CEmpPlayer::Command_emp_unit_order maps Commander MOVE to type 1.
	constexpr int kEmpiresCommanderMoveType = 1;
	constexpr float kEmpiresCommanderMoveTargetChangeRadius = 16.0f;
	constexpr float kEmpiresWorldPositionAnchorSearchRange = 1024.0f;
	constexpr RCBotOrder::IssuerId kEmpiresCommanderIssuerId = 1;
	RCBotEmpiresSquadRuntime::Adapter g_empireSquadRuntimeShadow;
	RCBotSquadOrder::SquadIdentityTracker g_empireSquadMoveIdentityTracker;
	RCBotSquadOrder::SquadMoveRecipient g_empireSquadMoveRecipient;
	RCBotOrder::OrderId g_nextEmpiresSquadMoveOrderId = 900000;
	RCBotOrder::Generation g_nextEmpiresSquadMoveOrderGeneration = 0;
	std::uint64_t g_nextEmpiresSquadSpatialRequestToken = 1;

	void RecordEmpiresSquadSpatialMoveEvent(CBot* bot, const char* event,
		const RCBotSquadOrder::NavigationIntentRequest& request,
		const std::uint64_t navigationIntentId = 0,
		const std::uint64_t navigationAttemptId = 0,
		const char* provider = nullptr, const char* terminal = nullptr,
		const char* outcome = nullptr)
	{
		if (bot == nullptr || event == nullptr)
			return;
		char detail[768];
		snprintf(detail, sizeof(detail),
			"parent_order_id=%llu parent_generation=%llu child_order_id=%llu child_generation=%llu squad_generation=%llu decision_revision=%llu formation_generation=%llu member_id=%llu slot_id=%llu claim_key=%u:%llu:%llu navigation_intent_id=%llu navigation_attempt_id=%llu provider=%s terminal=%s child_outcome=%s target=(%.1f %.1f %.1f)",
			static_cast<unsigned long long>(request.parentOrder.orderId),
			static_cast<unsigned long long>(request.parentOrder.generation),
			static_cast<unsigned long long>(request.childExecution.orderId),
			static_cast<unsigned long long>(request.childExecution.generation),
			static_cast<unsigned long long>(request.squadGeneration),
			static_cast<unsigned long long>(request.decisionRevision),
			static_cast<unsigned long long>(request.formationGeneration),
			static_cast<unsigned long long>(request.memberId),
			static_cast<unsigned long long>(request.slotId),
			static_cast<unsigned>(request.claimResourceKind),
			static_cast<unsigned long long>(request.claimResourceId),
			static_cast<unsigned long long>(request.claimResourceGeneration),
			static_cast<unsigned long long>(navigationIntentId),
			static_cast<unsigned long long>(navigationAttemptId),
			provider != nullptr ? provider : "none",
			terminal != nullptr ? terminal : "none",
			outcome != nullptr ? outcome : "none", request.target.x,
			request.target.y, request.target.z);
		EmpiresAnalysis::RecordBotEvent(bot, event, nullptr, detail);
	}

	bool StartEmpiresSquadSpatialNavigation(void*,
		const RCBotSquadOrder::NavigationIntentRequest& request,
		std::uint64_t* requestToken)
	{
		if (requestToken == nullptr || engine == nullptr || gpGlobals == nullptr)
			return false;
		for (int index = 1; index <= gpGlobals->maxClients; ++index)
		{
			edict_t* player = engine->PEntityOfEntIndex(index);
			if (player == nullptr || player->IsFree() ||
				engine->GetPlayerUserId(player) !=
					static_cast<int>(request.memberId))
				continue;
			CBot* base = CBots::getBotPointer(player);
			if (base == nullptr)
				return false;
			CBotEmpires* bot = static_cast<CBotEmpires*>(base);
			if (g_nextEmpiresSquadSpatialRequestToken == 0)
				++g_nextEmpiresSquadSpatialRequestToken;
			std::uint64_t token =
				g_nextEmpiresSquadSpatialRequestToken++;
			if (!bot->requestEmpiresSquadSpatialNavigation(request, &token))
				return false;
			*requestToken = token;
			RecordEmpiresSquadSpatialMoveEvent(bot,
				"SQUAD_SPATIAL_MOVE_REQUESTED", request);
			return true;
		}
		return false;
	}

	void CancelEmpiresSquadSpatialNavigation(void*,
		const RCBotSquadOrder::NavigationIntentRequest& request,
		const std::uint64_t requestToken)
	{
		if (engine == nullptr || gpGlobals == nullptr)
			return;
		for (int index = 1; index <= gpGlobals->maxClients; ++index)
		{
			edict_t* player = engine->PEntityOfEntIndex(index);
			if (player == nullptr || player->IsFree() ||
				engine->GetPlayerUserId(player) !=
					static_cast<int>(request.memberId))
				continue;
			CBot* base = CBots::getBotPointer(player);
			if (base == nullptr)
				return;
			CBotEmpires* bot = static_cast<CBotEmpires*>(base);
			bot->cancelEmpiresSquadSpatialNavigation(request, requestToken);
			RecordEmpiresSquadSpatialMoveEvent(bot,
				"SQUAD_SPATIAL_MOVE_CANCELLED", request,
				requestToken);
			return;
		}
	}

	void RecordEmpiresSquadRuntimeTelemetry(void* const context,
		const RCBotEmpiresSquadRuntime::Telemetry& telemetry)
	{
		CBot* bot = static_cast<CBot*>(context);
		if (bot != nullptr)
			EmpiresAnalysis::RecordSquadShadowEvent(bot, telemetry);
	}

	void RecordCommanderMoveShadowTelemetry(void* const context,
		const RCBotOrderTelemetry::TelemetryEvent& event)
	{
		CBotEmpires* bot = static_cast<CBotEmpires*>(context);
		if (bot != nullptr)
			EmpiresAnalysis::RecordOrderProtocolEvent(bot, event);
	}

	RCBotOrder::DetailReason CommanderMoveAbortReason(const char* reason)
	{
		if (reason != nullptr &&
			(std::strcmp(reason, "bot-died") == 0 ||
				std::strcmp(reason, "bot-dead") == 0 ||
				std::strcmp(reason, "spawn-reset") == 0 ||
				std::strcmp(reason, "respawn") == 0 ||
				std::strcmp(reason, "map-change") == 0 ||
				std::strcmp(reason, "lifecycle-cleanup") == 0 ||
				std::strcmp(reason, "lifecycle-invalidated") == 0 ||
				std::strcmp(reason, "team-changed") == 0))
			return RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE;
		return RCBotOrder::DetailReason::CANCELLED;
	}

	RCBotOrderTelemetry::NavigationProvider CommanderNavigationProvider(
		const RCBotNavigation::Provider provider)
	{
		switch (provider)
		{
		case RCBotNavigation::Provider::WAYPOINT:
			return RCBotOrderTelemetry::NavigationProvider::WAYPOINT;
		case RCBotNavigation::Provider::NAVMESH:
			return RCBotOrderTelemetry::NavigationProvider::NAVMESH;
		case RCBotNavigation::Provider::LOCAL_EXPLORER:
			return RCBotOrderTelemetry::NavigationProvider::LOCAL_EXPLORER;
		case RCBotNavigation::Provider::UNKNOWN:
		case RCBotNavigation::Provider::BUILDING_RELATIVE:
			return RCBotOrderTelemetry::NavigationProvider::UNKNOWN;
		}
		return RCBotOrderTelemetry::NavigationProvider::UNKNOWN;
	}

	RCBotOrderTelemetry::NavigationTerminalResult CommanderNavigationResult(
		const RCBotNavigation::Result result)
	{
		switch (result)
		{
		case RCBotNavigation::Result::COMPLETE:
			return RCBotOrderTelemetry::NavigationTerminalResult::COMPLETE;
		case RCBotNavigation::Result::CANCELLED:
			return RCBotOrderTelemetry::NavigationTerminalResult::CANCELLED;
		case RCBotNavigation::Result::PATH_FAILED:
			return RCBotOrderTelemetry::NavigationTerminalResult::PATH_FAILED;
		case RCBotNavigation::Result::PATH_STUCK:
			return RCBotOrderTelemetry::NavigationTerminalResult::PATH_STUCK;
		case RCBotNavigation::Result::UNREACHABLE:
			return RCBotOrderTelemetry::NavigationTerminalResult::UNREACHABLE;
		case RCBotNavigation::Result::NONE:
			return RCBotOrderTelemetry::NavigationTerminalResult::NONE;
		}
		return RCBotOrderTelemetry::NavigationTerminalResult::NONE;
	}

	RCBotOrderTelemetry::RuntimeContext CommanderNavigationContext(
		const RCBotNavigation::NavigationIntent& intent,
		const RCBotNavigation::Result result = RCBotNavigation::Result::NONE)
	{
		RCBotOrderTelemetry::RuntimeContext context;
		context.hasNavigationIntentId = intent.id != 0;
		context.navigationIntentId = intent.id;
		context.hasNavigationAttemptId = intent.attemptId != 0;
		context.navigationAttemptId = intent.attemptId;
		context.hasProvider = intent.provider != RCBotNavigation::Provider::UNKNOWN;
		context.provider = CommanderNavigationProvider(intent.provider);
		context.hasNavigationTerminalResult = result != RCBotNavigation::Result::NONE;
		context.navigationTerminalResult = CommanderNavigationResult(result);
		return context;
	}

	constexpr float kEmpiresEngineerRepairActionSeconds = 12.0f;
	// Empires' server binary contains the static sv_gravity ConVar with the
	// default string "800".  The plugin-side ConVarRef is not registered by
	// this game (as logged at startup), so use the same 800 fallback already
	// used by CBotGlobals::grenadeWillLand().
	constexpr float kEmpiresMortarAimDefaultGravity = 800.0f;
	// Keep the first production Grenadier tactic deliberately conservative:
	// close targets stay on the normal combat path, while very distant targets
	// are not claimed until a broader map/range proof exists.
	constexpr float kEmpiresGrenadierMortarMinRange = 900.0f;
	constexpr float kEmpiresGrenadierMortarMaxRange = 3000.0f;
	constexpr float kEmpiresGrenadierMortarCooldown = 30.0f;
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
	bool readEmpiresEntityVectorProperty(edict_t* pEdict, const char* propertyName,
		Vector& value)
	{
		if (rcbot_empires_world_snapshot_cache.GetBool())
			return EmpiresPropCache::ReadEntityVector(pEdict, propertyName, value);
		if (pEdict == nullptr || propertyName == nullptr ||
			pEdict->GetUnknown() == nullptr ||
			pEdict->GetNetworkable() == nullptr)
		{
			return false;
		}

		CBaseEntity* pEntity = pEdict->GetUnknown()->GetBaseEntity();
		ServerClass* pServerClass = pEdict->GetNetworkable()->GetServerClass();
		unsigned offset = 0;
		if (pEntity == nullptr || pServerClass == nullptr ||
			!UTIL_FindSendPropInfo(pServerClass, propertyName, &offset) ||
			offset == 0)
		{
			return false;
		}

		const float* components = reinterpret_cast<const float*>(
			reinterpret_cast<const char*>(pEntity) + offset);
		value = Vector(components[0], components[1], components[2]);
		return value.IsValid();
	}

	bool readConfiguredEmpiresSpawnId(const int team, int& spawnId)
	{
		spawnId = -1;
		if (filesystem == nullptr || gpGlobals == nullptr ||
			(team != EMP_TEAM_NF && team != EMP_TEAM_BE))
		{
			return false;
		}

		const char* mapName = gpGlobals->mapname.ToCStr();
		if (mapName == nullptr || mapName[0] == '\0')
		{
			return false;
		}

		char filename[512] = {};
		CBotGlobals::buildFileName(filename, "emp_map_spawnpoints", BOT_CONFIG_FOLDER, "ini");
		std::fstream spawnFile(filename, std::fstream::in);
		if (!spawnFile)
		{
			return false;
		}

		CRCBotKeyValueList spawnConfig;
		spawnConfig.parseFile(spawnFile);

		char key[128] = {};
		snprintf(key, sizeof(key), "%s_%s", mapName,
			team == EMP_TEAM_NF ? "nf" : "be");
		int configuredId = -1;
		if (!spawnConfig.getInt(key, &configuredId) || configuredId < 0)
		{
			return false;
		}

		spawnId = configuredId;
		return true;
	}

	struct EmpiresLoadoutSpec
	{
		int team;
		int classId;
		int sidearm;
		int primary;
		int grenade;
		int equipment;
	};

	// Current Empires 2.39.4 command tuples (scripts/emp_classes.txt + emp_weapons.txt,
	// 1-indexed), applied in the verified order: changeclass, changesidearm, changeprimary,
	// changegrenade, changeequipment. Variant 0 per (team, class) is the original baseline;
	// additional variants give class diversity (TODO 5.25) including Rifleman stickies (3.23)
	// and Scout sniper/shotgun roles.
	constexpr EmpiresLoadoutSpec kEmpiresNormalLoadouts[] =
	{
		// NF Scout: SMG2+StickyStun, RangedRifle+Concussive, SMG2+StickyStun (no SMG3 for bots)
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 1, 4, 17, 20 },
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 1, 7, 13, 20 },
		{ EMP_TEAM_NF, EMP_CLASS_SCOUT, 2, 4, 17, 20 },
		// NF Rifleman: Rifle+HE, 50cal+Sticky, HMG+Sticky
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 1, 6, 12, 21 },
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 1, 8, 16, 21 },
		{ EMP_TEAM_NF, EMP_CLASS_RIFLEMAN, 2, 9, 16, 21 },
		// NF Grenadier: 9mm/Buckshot + RPG + Mine + Detector
		{ EMP_TEAM_NF, EMP_CLASS_GRENADIER, 1, 10, 18, 22 },
		{ EMP_TEAM_NF, EMP_CLASS_GRENADIER, 2, 10, 18, 22 },
		// NF Engineer: SMG1, SMG2, SMG2 (no SMG3 for bots or EngiBots)
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 1, 3, 14, 19 },
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 1, 4, 14, 19 },
		{ EMP_TEAM_NF, EMP_CLASS_ENGINEER, 2, 4, 14, 19 },
		// BE Scout: SMG2+StickyStun, RangedRifle+Concussion, Shotgun+StickyStun
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 23, 26, 38, 41 },
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 23, 29, 34, 41 },
		{ EMP_TEAM_BE, EMP_CLASS_SCOUT, 46, 45, 38, 41 },
		// BE Rifleman: Rifle+HE, Carbine+Sticky, HMG+Sticky
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 23, 28, 33, 42 },
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 23, 27, 37, 42 },
		{ EMP_TEAM_BE, EMP_CLASS_RIFLEMAN, 46, 30, 37, 42 },
		// BE Grenadier: 9mm/MachinePistol + RPG + Mine + Detector
		{ EMP_TEAM_BE, EMP_CLASS_GRENADIER, 23, 31, 39, 43 },
		{ EMP_TEAM_BE, EMP_CLASS_GRENADIER, 46, 31, 39, 43 },
		// BE Engineer: SMG1, SMG2, Shotgun
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 23, 25, 35, 40 },
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 23, 26, 35, 40 },
		{ EMP_TEAM_BE, EMP_CLASS_ENGINEER, 46, 45, 35, 40 }
	};

	const EmpiresLoadoutSpec* findEmpiresNormalLoadout(const int team, const int classId, const int variantSeed = 0)
	{
		const EmpiresLoadoutSpec* matches[4] = {};
		int count = 0;
		for (const EmpiresLoadoutSpec& loadout : kEmpiresNormalLoadouts)
		{
			if (loadout.team == team && loadout.classId == classId && count < 4)
				matches[count++] = &loadout;
		}
		if (count == 0)
			return nullptr;
		const int idx = variantSeed >= 0 ? (variantSeed % count) : 0;
		// Light machine guns only on request; the variant keeps its sticky grenades with the team's rifle.
		if (!rcbot_empires_lmg.GetBool() && (matches[idx]->primary == 9 || matches[idx]->primary == 30))
		{
			static EmpiresLoadoutSpec s_rifle;
			s_rifle = *matches[idx];
			s_rifle.primary = team == EMP_TEAM_NF ? 6 : 28;
			return &s_rifle;
		}
		return matches[idx];
	}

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

	const char* empiresBinocularClassName(const int team)
	{
		if (team == EMP_TEAM_NF)
			return "weapon_emp_nf_binoculars";
		if (team == EMP_TEAM_BE)
			return "weapon_emp_imp_binoculars";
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

	bool equalsIgnoreCase(const char* value, const char* expected)
	{
		if (value == nullptr || expected == nullptr)
			return false;

		while (*value != '\0' && *expected != '\0')
		{
			if (std::tolower(static_cast<unsigned char>(*value)) !=
				std::tolower(static_cast<unsigned char>(*expected)))
			{
				return false;
			}
			++value;
			++expected;
		}

		return *value == '\0' && *expected == '\0';
	}

	bool parseSpawnPointId(const char* value, int& spawnId)
	{
		if (value == nullptr || *value == '\0')
			return false;

		int parsed = 0;
		for (const char* cursor = value; *cursor != '\0'; ++cursor)
		{
			if (*cursor < '0' || *cursor > '9')
				return false;
			parsed = parsed * 10 + (*cursor - '0');
			if (parsed < 0)
				return false;
		}

		spawnId = parsed;
		return true;
	}

	const char* normalSpawnStateName(const EmpiresNormalSpawnState state)
	{
		switch (state)
		{
		case EmpiresNormalSpawnState::IDLE:
			return "IDLE";
		case EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED:
			return "SPAWNPOINT_REQUESTED";
		case EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE:
			return "WAITING_FOR_RESPAWNABLE";
		case EmpiresNormalSpawnState::ATTACK_FRAME_1:
			return "ATTACK_FRAME_1";
		case EmpiresNormalSpawnState::ATTACK_FRAME_2:
			return "ATTACK_FRAME_2";
		case EmpiresNormalSpawnState::RELEASE_FRAME:
			return "RELEASE_FRAME";
		case EmpiresNormalSpawnState::OBSERVING_RESULT:
			return "OBSERVING_RESULT";
		case EmpiresNormalSpawnState::COMPLETE:
			return "COMPLETE";
		case EmpiresNormalSpawnState::FAILED:
			return "FAILED";
		}

		return "UNKNOWN";
	}


// Production squad coordination is intentionally bounded to one shared
// waypoint goal per team/squad.  The game-owned membership tuple remains the
// authority; this state only coordinates normal fake clients after that tuple
// has been observed.  It is reset with the map lifecycle and never touches
// Commander or squad-power properties.
struct EmpiresSquadGoalState
{
	bool active = false;
	int team = -1;
	int squad = -1;
	int leaderUserId = -1;
	int waypoint = -1;
	Vector origin = vec3_origin;
	int generation = 0;
};

EmpiresSquadGoalState g_empireSquadGoals[2][64];

int empSquadTeamSlot(const int team)
{
	if (team == EMP_TEAM_NF)
		return 0;
	if (team == EMP_TEAM_BE)
		return 1;
	return -1;
}

EmpiresSquadGoalState* empSquadGoalState(const int team, const int squad)
{
	const int teamSlot = empSquadTeamSlot(team);
	if (teamSlot < 0 || squad <= 0 || squad >= 64)
		return nullptr;
	return &g_empireSquadGoals[teamSlot][squad];
}

void clearEmpiresSquadGoals()
{
	for (int teamSlot = 0; teamSlot < 2; ++teamSlot)
	{
		for (int squad = 0; squad < 64; ++squad)
			g_empireSquadGoals[teamSlot][squad] = EmpiresSquadGoalState();
	}
}

}

CBotEmpires::CBotEmpires()
{
	// Empires sv_maxspeed is 368 (server_srv.so 0x979309), not 320; CGameMovement::Sprint (0x3f1940)
	// scales forwardmove by 215/sv_maxspeed (walk) and 320/sv_maxspeed (sprint). Sending 320 capped
	// bots to 187 HU/s walking and 278 HU/s sprinting instead of human 215 / 320 HU/s.
	m_fIdealMoveSpeed = EmpiresPriority::kEmpiresInfantryMaxSpeed;
	m_commanderMove.shadow.SetTelemetrySink(
		RecordCommanderMoveShadowTelemetry, this);
	for (int i = 0; i < RCBOT_MAXPLAYERS; ++i)
		m_playerObs.state[i] =
			static_cast<int>(EmpiresPlayerObservation::UNKNOWN);
}

std::string CBotEmpires::getEmpiresCombatCorrelation(
	const edict_t* target)
{
	RCBotEmpiresCombatTelemetry::Correlation correlation;
	correlation.curtime = gpGlobals != nullptr ? gpGlobals->curtime : 0.0;
	correlation.lifeGeneration = getRecoveryLifeGeneration();
	correlation.captureGeneration = m_capture.objectiveGeneration;
	correlation.captureAttempt = m_capture.routeAttemptGeneration;
	correlation.ownerUserId = engine != nullptr && m_pEdict != nullptr ?
		engine->GetPlayerUserId(m_pEdict) : -1;
	correlation.ownerTeam = getTeam();
	correlation.capturePoint = m_capture.approachPoint;
	if (target != nullptr && engine != nullptr)
	{
		correlation.targetIndex = engine->IndexOfEdict(target);
		correlation.targetUserId = engine->GetPlayerUserId(target);
		IPlayerInfo* targetInfo = playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(const_cast<edict_t*>(target)) :
			nullptr;
		correlation.targetTeam = targetInfo != nullptr ?
			targetInfo->GetTeamIndex() : -1;
	}
	return RCBotEmpiresCombatTelemetry::FormatCorrelation(correlation);
}

void CBotEmpires::setup()
{
	CBot::setup();
	m_fIdealMoveSpeed = EmpiresPriority::kEmpiresInfantryMaxSpeed;
	m_turretThreat.hitBy = nullptr;
	m_turretThreat.fireTarget = nullptr;
	m_turretAttack.rocketUntil = 0.0f;
	m_turretAttack.rocketApproach = false;
	m_turretAttack.rocketIsThreat = false;
	m_rpg = EmpiresRpgState();
	m_buildingAttack.next = 0.0f;
	m_buildingAttack.target = nullptr;
	m_buildingAttack.mode = 0;
	m_buildingAttack.until = 0.0f;
	m_buildingAttack.readyAt = 0.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_seismic.active = false;
	m_seismic.running = false;
	m_seismic.holdUntil = 0.0f;
	m_seismic.burstTarget = 0;
	m_seismic.burstThrows = 0;
	m_seismic.skipUntil = 0.0f;
	m_seismic.trackProjectile = 0;
	m_seismic.trackStart = 0.0f;
	m_seismic.trackResultAt = 0.0f;
	m_buildingAttack.thrown = false;
	m_hurtCover.lastHealth = 0;
	resetEmpiresSkirmishState(false);
	m_commanderMove.shadow.Reset();
	m_commanderMove.shadow.SetTelemetrySink(
		RecordCommanderMoveShadowTelemetry, this);

	// The engine can reuse the same edict address after a fake client is
	// kicked.  setup() is called for every normal createBotFromEdict() call,
	// so clear the Empires normal-start lifecycle state before the new bot
	// enters suppressBotThink()/startGame().
	resetNormalStartState();
	m_normalStart.teamEdict = nullptr;
	m_normalStart.lifecycleUserId = -1;
	m_normalStart.startGameEntryLogged = false;
	m_normalStart.thinkObserverEntryLogged = false;
	m_normalStart.deathEventPending = false;
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.relevanceIgnoreLogTime = 0.0f;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;
	m_squad.observed = -1;
	m_squad.positionObserved = -1;
	m_squad.leaderObserved = false;
	m_squad.leaderKnownObserved = false;
	m_squad.nextActionTime = 0.0f;
	m_squad.joinAttempts = 0;
	m_squadSpatial.childActive = false;
	m_heal.patientHeld = false;
	m_humanHealWait.reset();
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
	m_squadSpatial.parentOrder = RCBotOrder::OrderKey();
	m_squadSpatial.childExecution = RCBotOrder::OrderKey();
	m_squadSpatial.memberId = 0;
	m_squadSpatial.requestToken = 0;
	m_squadSpatial.navigationIntentId = 0;
	m_squadSpatial.slotId = 0;
	m_squadSpatial.generation = 0;
	m_squadSpatial.decisionRevision = 0;
	m_squadSpatial.formationGeneration = 0;
	m_squadSpatial.claimKind = 0;
	m_squadSpatial.claimId = 0;
	m_squadSpatial.claimGeneration = 0;
	m_squadSpatial.target = vec3_origin;
	m_recovery.tracker.Reset();
	m_recovery.policy.Reset();
	m_capture.objectiveGeneration = 0;
	m_capture.routeAttemptGeneration = 0;
	m_recovery.capturePoint = -1;
	m_recovery.captureProgress = -1;
	m_recovery.lastTeam = -1;
	m_recovery.squadTeam = -1;
	m_recovery.squad = -1;
	m_recovery.squadGeneration = -1;
	m_recovery.squadWaypoint = -1;
	resetEmpiresSquadGoalState();
	m_footCombat.engaged = false;
	m_footCombat.fireLineTarget = nullptr;
	m_footCombat.fireLineCheckedAt = -1.0f;
	m_footCombat.fireLineMask = 0u;
	m_footCombat.fireLineVerdict = 0;
	m_footCombat.fireLineBlockedSince = -1.0f;
	m_footCombat.fireLineLogAt = 0.0f;
	m_hurtCover.meshCoverUntil = 0;
	m_hurtCover.coverScheduleActive = false;
	m_capture.approachIssued = false;
	m_capture.holdIssued = false;
	m_engSupport.taskIssued = false;
	m_engSupport.nearby = false;
	m_engSupport.resupplyTaskIssued = false;
	m_capture.approachPoint = -1;
	m_capture.routeWaypoint = -1;
	m_capture.approachRetries = 0;
	m_capture.routeAttemptGeneration = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
	m_capture.rejectedPoint = -1;
	m_engSupport.buildingIndex = -1;
	m_engSupport.waypoint = -1;
	m_engSupport.rejectedBuildingIndex = -1;
	m_engSupport.rejectedWaypoint = -1;
	m_engSupport.resupplyWaypoint = -1;
	m_capture.approachOrigin = vec3_origin;
	m_capture.approachStartOrigin = vec3_origin;
	m_engSupport.waypointOrigin = vec3_origin;
	m_engSupport.resupplyWaypointOrigin = vec3_origin;
	m_capture.nextApproachTime = 0.0f;
	m_capture.nextApproachProgressLogTime = 0.0f;
	m_capture.holdDeadline = 0.0f;
	m_capture.rejectedUntil = 0.0f;
	m_engSupport.nextTime = 0.0f;
	m_engSupport.unbuiltAssistNext = 0.0f;
	m_engSupport.rejectedUntil = 0.0f;
	m_engSupport.nextResupplyTime = 0.0f;
	m_mine.nextLastKnownTime = 0.0f;
	m_mortar.nextVisibleTime = 0.0f;
	m_footCombat.reactionUntil = 0.0f;
	m_footCombat.lastEnemyReported = false;
	m_mortar.state = EmpiresMortarActionState::IDLE;
	m_mortar.team = -1;
	m_mortar.expectedIndex = -1;
	m_mortar.expectedUserId = -1;
	m_mortar.expectedEdict = nullptr;
	m_mortar.weapon = nullptr;
	m_mortar.shellBaseline = 0;
	m_mortar.shellIndex = -1;
	m_mortar.ammoBefore = -1;
	m_mortar.ammoAfter = -1;
	m_mortar.frames = 0;
	m_mortar.postureLogged = false;
	m_mortar.attackLogged = false;
	m_mortar.releaseLogged = false;
	m_mortar.deadline = 0.0f;
	m_mortar.shellDeadline = 0.0f;
	m_engRepairAction.state = EmpiresEngineerRepairActionState::IDLE;
	m_engRepairAction.barracks = nullptr;
	m_engRepairAction.barracksScanAt = 0.0f;
	m_engRepairAction.barracksHoldUntil = 0.0f;
	m_engRepairAction.team = -1;
	m_engRepairAction.expectedIndex = -1;
	m_engRepairAction.expectedUserId = -1;
	m_engRepairAction.expectedEdict = nullptr;
	m_engRepairAction.building = nullptr;
	m_engRepairAction.buildingIndex = -1;
	m_engRepairAction.healthBefore = -1;
	m_engRepairAction.healthLast = -1;
	m_engRepairAction.maxHealth = -1;
	m_engRepairAction.frames = 0;
	m_engRepairAction.deadline = 0.0f;
	m_engRepairAction.requireFullHealth = false;
	m_engRepairAction.progressLogged = false;
	m_engRepairAction.resetContactTracking(0.0f);
	m_engBuildAction.state = EmpiresEngineerBuildActionState::IDLE;
	m_engBuildAction.team = -1;
	m_engBuildAction.item = 1;
	m_engBuildAction.expectedIndex = -1;
	m_engBuildAction.expectedUserId = -1;
	m_engBuildAction.expectedEdict = nullptr;
	m_engBuildAction.targetWaypoint = -1;
	m_engBuildAction.baselineTurrets = 0;
	m_engBuildAction.baselineMaxIndex = -1;
	m_engBuildAction.resultIndex = -1;
	m_engBuildAction.frames = 0;
	m_engBuildAction.commandRequested = false;
	m_engBuildAction.completionCommandRequested = false;
	m_engBuildAction.attackSubmitted = false;
	m_engBuildAction.baselineLogged = false;
	m_engBuildAction.selectionLogged = false;
	m_engBuildAction.resultObservedLogged = false;
	m_engBuildAction.requireFullHealth = false;
	m_engBuildAction.target = vec3_origin;
	m_engBuildAction.deadline = 0.0f;
	m_commanderMove.testActive = false;
	m_commanderMove.testTarget = vec3_origin;
	m_commanderMove.routeIssued = false;
	m_commanderMove.finished = false;
	m_commanderMove.temporarilyPaused = false;
	m_commanderMove.failed = false;
	m_commanderMove.target = vec3_origin;
	m_commanderMove.navigationIntentId = 0;
	m_commanderMove.generation = 0;
	m_commanderMove.previousTarget = vec3_origin;
	m_commanderMove.nextDiagnosticLog = 0.0f;
	m_commanderMove.nextCommandDiagnosticLog = 0.0f;
	m_commanderMove.diagnosticCommandPending = false;
	m_commanderMove.diagnosticCommandNumber = -1;
	m_mine.state = EmpiresMineActionState::IDLE;
	m_mine.team = -1;
	m_mine.expectedIndex = -1;
	m_mine.expectedUserId = -1;
	m_mine.expectedEdict = nullptr;
	m_mine.weapon = nullptr;
	m_mine.projectileBaseline = 0;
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
	m_mine.deadline = 0.0f;
	m_mine.projectileDeadline = 0.0f;
	m_scoutBino.state =
		EmpiresScoutBinocularActionState::IDLE;
	m_scoutBino.expectedIndex = -1;
	m_scoutBino.expectedUserId = -1;
	m_scoutBino.expectedEdict = nullptr;
	m_scoutBino.targetEdict = nullptr;
	m_scoutBino.targetIndex = -1;
	m_scoutBino.targetUserId = -1;
	m_scoutBino.targetTeam = -1;
	m_scoutBino.targetBuilding = false;
	m_scoutBino.weapon = nullptr;
	m_scoutBino.frames = 0;
	m_scoutBino.deadline = 0.0f;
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
	m_mortar.aimRequested = false;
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
}

// Fast cached read of CBaseEntity::m_lifeState (char, 0 = LIFE_ALIVE). A player killed inside a
// vehicle can briefly report !IsDead() and GetHealth() > 0 while life_state != 0 (TODO 6, playtest 160813).
bool EmpiresPlayerLifeStateDead(const edict_t* pEdict)
{
	edict_t* e = const_cast<edict_t*>(pEdict);
	if (e == nullptr || e->IsFree() || e->GetUnknown() == nullptr || e->GetNetworkable() == nullptr)
		return false;
	CBaseEntity* base = e->GetUnknown()->GetBaseEntity();
	ServerClass* cls = e->GetNetworkable()->GetServerClass();
	if (base == nullptr || cls == nullptr)
		return false;
	static const ServerClass* cachedClass = nullptr;
	static unsigned cachedOffset = 0;
	if (cls != cachedClass)
	{
		cachedOffset = 0;
		if (!UTIL_FindSendPropInfo(cls, "m_lifeState", &cachedOffset))
			cachedOffset = 0;
		cachedClass = cls;
	}
	if (cachedOffset == 0)
		return false;
	const unsigned char lifeState = *reinterpret_cast<const unsigned char*>(
		reinterpret_cast<const char*>(base) + cachedOffset);
	return lifeState != LIFE_ALIVE;
}

int CBotEmpires::classifyEmpiresPlayer(edict_t* pEdict) const
{
	if (pEdict == nullptr || pEdict->IsFree())
		return static_cast<int>(EmpiresPlayerObservation::EMPTY);

	if (gpGlobals == nullptr || playerinfomanager == nullptr)
		return static_cast<int>(EmpiresPlayerObservation::UNKNOWN);

	const int index = ENTINDEX(pEdict);
	if (index <= 0 || index > gpGlobals->maxClients ||
		!CBotGlobals::entityIsValid(pEdict))
		return static_cast<int>(EmpiresPlayerObservation::UNKNOWN);

	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pEdict);
	if (pInfo == nullptr || !pInfo->IsConnected() || !pInfo->IsPlayer() ||
		pInfo->IsHLTV())
		return static_cast<int>(EmpiresPlayerObservation::EMPTY);

	if (pEdict == m_pEdict)
		return static_cast<int>(EmpiresPlayerObservation::SELF);

	const int team = pInfo->GetTeamIndex();
	if (pInfo->IsObserver() || team == 1)
		return static_cast<int>(EmpiresPlayerObservation::SPECTATOR);
	if (team == 0)
		return static_cast<int>(EmpiresPlayerObservation::UNASSIGNED);
	if (pInfo->IsDead() || pInfo->GetHealth() <= 0 || EmpiresPlayerLifeStateDead(pEdict))
		return static_cast<int>(EmpiresPlayerObservation::DEAD);

	const int ownTeam = m_pPlayerInfo != nullptr ?
		m_pPlayerInfo->GetTeamIndex() : -1;
	if (ownTeam != EMP_TEAM_NF && ownTeam != EMP_TEAM_BE)
		return static_cast<int>(EmpiresPlayerObservation::UNKNOWN);

	if (team == ownTeam)
		return static_cast<int>(EmpiresPlayerObservation::FRIENDLY);
	if ((team == EMP_TEAM_NF || team == EMP_TEAM_BE) &&
		(team != ownTeam))
		return static_cast<int>(EmpiresPlayerObservation::ENEMY);

	return static_cast<int>(EmpiresPlayerObservation::UNKNOWN);
}

// Shots of teammates are not a noise to turn to: every engineer holds attack while building, so
// two engineers kept turning each other away from the building (expert 15.11.: LOOK_NOISE in 58 %
// of repair frames, barracks 28 s -> 17 s without it). Also why bots in general turned so often.
bool CBotEmpires::wantToListenToPlayerAttack(edict_t* pPlayer, int)
{
	return pPlayer != nullptr && CClassInterface::getTeam(pPlayer) != getTeam();
}

// Footsteps of enemies only (teammates walk around all the time). Empires players run at most ~186
// (canyon recorder), so the generic 250 threshold never fired; and unlike the generic rule a teammate
// in sight does not deafen the bot. Short test 20261128-213004: two riflemen 130 apart, back to back,
// 30 s without contact.
bool CBotEmpires::hearsFootsteps(edict_t* pPlayer, const float fVelocity)
{
	const float minSpeed = rcbot_empires_footstep_speed.GetFloat();
	if (minSpeed <= 0.0f)
		return CBot::hearsFootsteps(pPlayer, fVelocity);
	return pPlayer != nullptr && fVelocity > minSpeed && CClassInterface::getTeam(pPlayer) != getTeam() &&
		!isVisible(pPlayer);
}

bool CBotEmpires::isEnemy(edict_t* pEdict, const bool bCheckWeapons)
{
	// Empires has two playable teams. The old donor also rejected self and
	// non-player/dead entities before its team comparison. Keep that behavior,
	// but obtain all state from current SDK2013 IPlayerInfo instead of old
	// class-name, offset, signature or GameRules assumptions.
	if (classifyEmpiresPlayer(pEdict) != static_cast<int>(EmpiresPlayerObservation::ENEMY))
		return false;
	// Target choice and firing (bCheckWeapons, CBot::findEnemy/handleWeapons): a bot on foot takes no
	// enemy beyond its weapons' reach. On emp_canyon (fog at 12240) bots held targets 6000-18000 away
	// 23 % of their lives, dropped their task, looked at that target and missed enemies beside them
	// (human test 20261128-211331). Other checks (team intel, approach orders) pass false.
	if (bCheckWeapons && pEdict != m_pEdict)
	{
		const float maxDist = rcbot_empires_enemy_max_dist.GetFloat();
		if (maxDist > 0.0f)
		{
			const bool current = pEdict == m_pEnemy.get() || pEdict == m_pOldEnemy.get();
			float limit = current ? maxDist * 1.2f : maxDist;
			if (rcbot_empires_human_tank_spot_priority.GetBool() &&
				getDesiredClass() == EMP_CLASS_GRENADIER && engine != nullptr)
			{
				const int vehIdx = EmpiresVehiclePlayerVehicle(this, pEdict);
				if (vehIdx > 0)
				{
					edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
					if (veh != nullptr && !veh->IsFree() && EmpiresIsVehicleHumanSpotted(getTeam(), veh))
						limit = (std::max)(limit, EmpiresTankSpot::kGrenadierEngageRange);
				}
			}
			if ((CBotGlobals::entityOrigin(pEdict) - getOrigin()).LengthSqr() > limit * limit &&
				EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
				return false;
		}
	}
	// A seated commander's player position is the top-down camera: enemy bots aimed into the sky
	// at it (human test 15.11.). The CV itself stays a target.
	bool commander = false;
	if (CEmpiresMod::readCommanderFlag(pEdict, commander) && commander)
		return false;
	// Rifles and SMGs do nothing to a vehicle: only the Grenadier fights its crew (human test
	// 15.11.: enemy infantry fired at tanks). Scout stun and Rifleman sticky grenades have their own
	// target choice (handleEmpiresGrenadeVehicle).
	if (m_pEdict != pEdict && EmpiresVehiclePlayerVehicle(this, pEdict) >= 0)
	{
		int classId = -1;
		bool desired = false, desiredKnown = false;
		const char* prop = nullptr;
		if (!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) || classId != EMP_CLASS_GRENADIER)
			return false;
	}
	return true;
}

float CBotEmpires::getEnemyFactor(edict_t* pEnemy)
{
	// Keep distance as the primary factor, then add small, observable priorities
	// that are available through the public SDK2013 API.  CFindEnemyFunc still
	// performs the actual selection over the existing visible set; this method
	// only makes the role-specific preference explicit.
	float factor = CBot::getEnemyFactor(pEnemy);
	if (pEnemy == nullptr || playerinfomanager == nullptr)
		return factor;

	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pEnemy);
	if (pInfo == nullptr || !pInfo->IsConnected() || !pInfo->IsPlayer())
		return factor + 100000.0f;

	if (!pInfo->IsFakeClient())
		factor -= 128.0f;

	// Keep the current target unless another is clearly better: enemies firing in bursts flipped
	// the -512 "pressing attack" bonus every few frames, and each switch restarted the reaction delay.
	// combat_v2 1/3: the keep bonus counts only while the current target is visible (a hidden one competes
	// with its plain factor). CBot::findEnemy
	// seeds the choice with the current target even when hidden, so a hidden target 1000 away
	// (factor 400) kept the bot off a visible, quiet enemy at 500 (bot_empires_combat_aim.h).
	factor += EmpiresCombatAim::CurrentTargetAdjust(pEnemy == m_pOldEnemy.get(), isVisible(pEnemy),
		rcbot_empires_target_keep.GetFloat(), EmpiresCombatAim::TargetFixEnabled(rcbot_empires_combat_v2.GetInt()));

	const bool enemyPressingAttack =
		(pInfo->GetLastUserCommand().buttons & IN_ATTACK) != 0;
	if (getDesiredClass() == EMP_CLASS_SCOUT)
	{
		// A Scout's first useful role distinction is reconnaissance: among
		// otherwise comparable visible players, prefer the quieter target so the
		// public spot command can report a flanker or observer instead of merely
		// duplicating the shared combat urgency.  The existing distance and
		// real-player terms remain in force, and an actively firing enemy is
		// still a valid target when it is materially closer.
		factor += enemyPressingAttack ? 256.0f : -256.0f;
	}
	else if (enemyPressingAttack)
	{
		factor -= 512.0f;
	}

	const int vehIdx = EmpiresVehiclePlayerVehicle(this, pEnemy);
	if (vehIdx > 0 && engine != nullptr)
	{
		edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
		int chassis = -1;
		if (veh != nullptr && !veh->IsFree() && readEmpiresEntityIntProperty(veh, "m_iChassis", chassis) &&
			(chassis == 1 || chassis == 9))
		{
			factor -= 2000.0f;
		}
		if (veh != nullptr && !veh->IsFree() && rcbot_empires_human_tank_spot_priority.GetBool() &&
			getDesiredClass() == EMP_CLASS_GRENADIER && EmpiresIsVehicleHumanSpotted(getTeam(), veh))
		{
			bool hasCloseInf = false;
			float closeInfDist = 1.0e9f;
			const int myTeam = getTeam();
			const int enemyTeam = (myTeam == EMP_TEAM_NF) ? EMP_TEAM_BE : EMP_TEAM_NF;
			const Vector origin = getOrigin();
			for (const EmpiresSnapshotPlayer& sp : GetEmpiresWorldSnapshot().players)
			{
				if (!sp.alive || sp.team != enemyTeam || sp.edict == nullptr || sp.edict->IsFree())
					continue;
				if (EmpiresVehiclePlayerVehicle(this, sp.edict) >= 0)
					continue;
				const float d = (sp.origin - origin).Length2D();
				if (d < EmpiresTankSpot::kCloseThreatSelfDefenseDist && d < closeInfDist && isVisible(sp.edict))
				{
					hasCloseInf = true;
					closeInfDist = d;
				}
			}
			factor += EmpiresTankSpot::SpottedVehicleEnemyFactorBonus(true, true, hasCloseInf, closeInfDist);
		}
	}

	return factor;
}

void CBotEmpires::enemyFound(edict_t* pEnemy)
{
	// A switch in a running fight (an enemy seen within 1.5 s) only needs a re-aim, not the
	// surprise of a first sighting (human test 26.11.: a bot in a group hardly fired).
	const bool inFight = engine != nullptr && m_fLastSeeEnemy > 0.0f && m_pLastEnemy.get() != nullptr &&
		!m_footCombat.lastEnemyReported && engine->Time() - m_fLastSeeEnemy < 1.5f;
	CBot::enemyFound(pEnemy);
	m_footCombat.lastEnemyReported = false;
	// A hurt look locks the view for seconds; once the shooter is in sight, the fight takes the view.
	if (m_iLookTask == LOOK_HURT_ORIGIN && rcbot_empires_hurt_look.GetBool())
		m_fLookSetTime = 0.0f;
	m_footCombat.reactionUntil = engine != nullptr ?
		engine->Time() + ((inFight && rcbot_empires_target_switch_reaction.GetBool()) ?
			randomFloat(0.05f, 0.15f) : randomFloat(0.20f, 0.55f)) : 0.0f;
	EmpiresTeamIntelReportSight(this, pEnemy); // 3.20: a bot's own sight is fair team knowledge

	// combat_v2 A/B: count switches away from a hidden, living current target (both modes log it).
	edict_t* previous = m_pOldEnemy.get();
	if (engine != nullptr && pEnemy != nullptr && previous != nullptr && previous != pEnemy &&
		CBotGlobals::entityIsValid(previous) && CBotGlobals::entityIsAlive(previous) && !isVisible(previous))
	{
		RCBOT_DIAG("[RCBOT2] target-switch from=hidden userid=%d old=%d new=%d new_dist=%.0f old_dist=%.0f combat_v2=%d\n",
			engine->GetPlayerUserId(m_pEdict), engine->GetPlayerUserId(previous), engine->GetPlayerUserId(pEnemy),
			distanceFrom(pEnemy), distanceFrom(previous), rcbot_empires_combat_v2.GetInt());
	}

	if (logger == nullptr || pEnemy == nullptr || playerinfomanager == nullptr)
		return;

	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pEnemy);
	const CBotCmd lastCommand = pInfo != nullptr ?
		pInfo->GetLastUserCommand() : CBotCmd();
	const bool scoutReconPriority =
		getDesiredClass() == EMP_CLASS_SCOUT && pInfo != nullptr &&
		(lastCommand.buttons & IN_ATTACK) == 0;
	logger->Log(LogLevel::INFO,
		"Empires gameplay target=selected index=%d userid=%d team=%d fake=%d distance=%.1f attacking=%d scout_recon_priority=%d policy=%s reaction=%.2f",
		engine->IndexOfEdict(pEnemy), engine->GetPlayerUserId(pEnemy),
		pInfo != nullptr ? pInfo->GetTeamIndex() : -1,
		pInfo != nullptr && pInfo->IsFakeClient() ? 1 : 0,
		distanceFrom(pEnemy), (lastCommand.buttons & IN_ATTACK) != 0 ? 1 : 0,
		scoutReconPriority ? 1 : 0,
		getDesiredClass() == EMP_CLASS_SCOUT ?
			(scoutReconPriority ? "scout-quiet-target" : "scout-combat-target") :
			"shared-combat-priority",
		(std::max)(0.0f, m_footCombat.reactionUntil - engine->Time()));

	// A bot only sees its own visibility set.  Share this one verified sighting
	// with active Empires teammates through the existing last-enemy memory so a
	// teammate can approach the known position without inventing a second
	// perception or navigation system.
	const int sourceIndex = engine->IndexOfEdict(m_pEdict);
	const int sourceTeam = getTeam();
	for (std::size_t i = 0; i < static_cast<std::size_t>(RCBOT_MAXPLAYERS); ++i)
	{
		CBot* pCandidate = CBots::get(i);
		if (pCandidate == nullptr || pCandidate == this || !pCandidate->inUse() ||
			pCandidate->getEdict() == nullptr)
			continue;

		CBotEmpires* pTeammate = static_cast<CBotEmpires*>(pCandidate);
		if (pTeammate->getTeam() == sourceTeam)
			pTeammate->receiveEmpiresSpottedEnemy(pEnemy, sourceIndex);
	}
}

void CBotEmpires::receiveEmpiresSpottedEnemy(edict_t* pEnemy, const int sourceIndex)
{
	if (pEnemy == nullptr || pEnemy == m_pEdict || m_pPlayerInfo == nullptr ||
		m_hurtCover.coverScheduleActive ||
		m_footCombat.lastEnemySearchActive ||
		commanderDutyBlocksSideTasks() || m_buildAssign.stage > 0 ||
		m_turretBuild.refinery != 0 || m_turretBuild.building != 0 ||
		m_deploy.stage > 0 || m_ammoCrate.stage > 0 ||
		m_revive.target != 0 || m_heal.target != 0 ||
		(m_pEnemy != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY)))
		return;

	if (!CBotGlobals::entityIsAlive(pEnemy) || !isEnemy(pEnemy, false))
		return;

	// Only follow teammate spots that are actually nearby; a spot 9000 HU across the map
	// would pull engineers/defenders off their job (coast 20261128-154057: NF commander #10).
	if ((CBotGlobals::entityOrigin(pEnemy) - getOrigin()).Length2D() > 2000.0f)
		return;

	setLastEnemy(pEnemy);
	m_footCombat.lastEnemyReported = true;
	m_bLookedForEnemyLast = false;
	logger->Log(LogLevel::INFO,
		"Empires gameplay team-alert=accepted source_index=%d target_index=%d target_userid=%d target_team=%d response=last-known-approach",
		sourceIndex,
		engine != nullptr ? engine->IndexOfEdict(pEnemy) : -1,
		engine != nullptr ? engine->GetPlayerUserId(pEnemy) : -1,
		playerinfomanager != nullptr && playerinfomanager->GetPlayerInfo(pEnemy) != nullptr ?
		playerinfomanager->GetPlayerInfo(pEnemy)->GetTeamIndex() : -1);
}

void CBotEmpires::maybeSpotEmpiresEnemy()
{
	// Scout spotting is deliberately a small role action layered on the
	// existing Empires quick-command -> last-enemy-memory path. It does not
	// alter perception, target selection, combat, or navigation.
	if (getDesiredClass() != EMP_CLASS_SCOUT || m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || helpers == nullptr || engine == nullptr)
		return;

	edict_t* pEnemy = m_pEnemy.get();
	if (pEnemy == nullptr || !hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
		!CBotGlobals::entityIsValid(pEnemy) ||
		!CBotGlobals::entityIsAlive(pEnemy) || !isEnemy(pEnemy, false) ||
		!isVisible(pEnemy))
		return;

	const float now = engine->Time();
	if (m_footCombat.lastSpotTarget.get() == pEnemy && now < m_footCombat.nextSpotTime)
		return;

	// Spot only what matters, like a human: not every enemy in sight. Cheap checks
	// first; one spot per team every 20 s; nothing already spotted; and only an
	// enemy in a vehicle or one close to our flags or buildings.
	static float s_nextTeamSpot[4] = {};
	const int team = getTeam();
	if (team < 0 || team >= 4 || now < s_nextTeamSpot[team])
		return;
	// Players have no m_bSpotted; their spot state is m_VisibilityState (3 = spotted, set by
	// CEmpPlayer::SetSpotted; binocular test 20261123: 0 -> 3).
	int visibilityState = 0;
	if (readEmpiresEntityIntProperty(pEnemy, "m_VisibilityState", visibilityState) && visibilityState == 3)
		return;
	const Vector enemyOrigin = CBotGlobals::entityOrigin(pEnemy);
	constexpr float kSpotNearOwn = 1500.0f;
	const char* reason = nullptr;
	int vehicle = -1;
	// Weapon-handle read returns the entity index; 4095 or less than 1 means on foot.
	if (readEmpiresWeaponHandleProperty(pEnemy, "m_hVehicle", vehicle) && vehicle > 0 && vehicle < 4095)
		reason = "vehicle";
	const CBotMod* pMod = CBotGlobals::getCurrentMod();
	if (reason == nullptr && pMod != nullptr && pMod->getBotType() == BOTTYPE_EMPIRES)
	{
		for (const CEmpiresMod::CapturePointObservation& point :
			static_cast<const CEmpiresMod*>(pMod)->getCapturePoints())
		{
			if (point.originKnown && point.teamOwnerKnown && point.teamOwner == team &&
				(point.origin - enemyOrigin).Length() < kSpotNearOwn)
			{
				reason = "near-own-flag";
				break;
			}
		}
	}
	if (reason == nullptr && gpGlobals != nullptr)
	{
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities && reason == nullptr; ++index)
		{
			edict_t* pBuilding = INDEXENT(index);
			if (pBuilding == nullptr || pBuilding->IsFree() ||
				!isEmpiresRepairableBuildingClass(pBuilding->GetClassName(), team))
				continue;
			const int buildingTeam = CClassInterface::getTeam(pBuilding);
			if (buildingTeam > 0 && buildingTeam != team)
				continue;
			if ((CBotGlobals::entityOrigin(pBuilding) - enemyOrigin).Length() < kSpotNearOwn)
				reason = "near-own-building";
		}
	}
	if (reason == nullptr)
		return;
	s_nextTeamSpot[team] = now + 20.0f;

	// The existing command handler resolves the target from the source's last
	// user-command view. Keep normal look scheduling intact and issue only the
	// public Empires quick command; no enemy-memory fields are injected here.
	setLookAtTask(LOOK_ENEMY);
	helpers->ClientCommand(m_pEdict, "emp_menu_quickcmd 2 0\n");
	m_footCombat.lastSpotTarget = pEnemy;
	m_footCombat.nextSpotTime = now + 10.0f;
	EmpiresAnalysis::RecordBotEvent(this, "SCOUT_SPOT", pEnemy,
		"existing-quick-command;cooldown=10.0");

	logger->Log(LogLevel::INFO,
		"Empires gameplay scout-spot=requested source_index=%d source_userid=%d target_index=%d target_userid=%d reason=%s command=emp_menu_quickcmd 2 0 cooldown=10.0 team_cooldown=20.0",
		engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
		engine->IndexOfEdict(pEnemy), engine->GetPlayerUserId(pEnemy), reason);
}

void CBotEmpires::observeEmpiresPlayerConditions()
{
	if (gpGlobals == nullptr || playerinfomanager == nullptr || engine == nullptr)
		return;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pEdict = INDEXENT(index);
		IPlayerInfo* pInfo = nullptr;
		if (pEdict != nullptr && !pEdict->IsFree())
			pInfo = playerinfomanager->GetPlayerInfo(pEdict);

		const int observation = classifyEmpiresPlayer(pEdict);
		const int userId = pInfo != nullptr && pInfo->IsConnected() ?
			pInfo->GetUserID() : -1;
		const bool identityChanged =
			m_playerObs.edict[index] != pEdict ||
			m_playerObs.userId[index] != userId;
		const int previousObservation = m_playerObs.state[index];
		const bool wasObserved = previousObservation !=
			static_cast<int>(EmpiresPlayerObservation::UNKNOWN);
		const bool shouldLog =
			(observation != static_cast<int>(EmpiresPlayerObservation::EMPTY) &&
				observation != static_cast<int>(EmpiresPlayerObservation::UNKNOWN) &&
				(!wasObserved || observation != previousObservation || identityChanged)) ||
			(wasObserved && observation != previousObservation);

		if (shouldLog)
		{
			const bool hasPlayerInfo = pInfo != nullptr && pInfo->IsConnected() &&
				pInfo->IsPlayer() && !pInfo->IsHLTV();
			const int team = hasPlayerInfo ? pInfo->GetTeamIndex() : -1;
			const int health = hasPlayerInfo ? pInfo->GetHealth() : -1;
			const bool dead = hasPlayerInfo ? pInfo->IsDead() : true;
			const bool observer = hasPlayerInfo ? pInfo->IsObserver() : false;
			const char* name = hasPlayerInfo && pInfo->GetName() != nullptr ?
				pInfo->GetName() : "<none>";
			const bool enemy = isEnemy(pEdict, false);
			const bool visible = pEdict != nullptr && pEdict != m_pEdict &&
				m_pVisibles != nullptr && isVisible(pEdict);

			logger->Log(LogLevel::INFO,
				"Empires conditions player index=%d userid=%d name=\"%s\" team=%d state=%s is_enemy=%d alive=%d health=%d observer=%d fake=%d visible=%d",
				index, userId, name, team,
				empiresPlayerObservationName(observation), enemy ? 1 : 0,
				(hasPlayerInfo && !dead && health > 0) ? 1 : 0, health,
				observer ? 1 : 0,
				(hasPlayerInfo && pInfo->IsFakeClient()) ? 1 : 0,
				visible ? 1 : 0);
		}

		m_playerObs.state[index] = observation;
		m_playerObs.edict[index] = pEdict;
		m_playerObs.userId[index] = userId;
	}
}

void CBotEmpires::updateConditions()
{
	// Preserve the generic RCBot2 condition machinery. It clears stale/dead
	// enemies and updates visibility conditions after findEnemy() has used this
	// class's isEnemy() filter.
	const bool wasEnemyObscured = m_footCombat.lastEnemyObscured;
	CBot::updateConditions();

	// getTasks() runs before findEnemy() in the generic Think loop.  A normal
	// Engineer resupply action can therefore still own IN_USE for one complete
	// frame when the new visible enemy is acquired.  Release that normal input
	// action here, after the authoritative visibility update, so combat can take
	// over on the next Think instead of waiting for the resupply timeout.
	const bool validVisibleEnemyForResupplyInterrupt =
		m_pEnemy != nullptr &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		CBotGlobals::entityIsValid(m_pEnemy) &&
		CBotGlobals::entityIsAlive(m_pEnemy) &&
		isEnemy(m_pEnemy, false) && isVisible(m_pEnemy);
	if (validVisibleEnemyForResupplyInterrupt)
		interruptEmpiresEngineerResupplyForCombat("enemy-acquired");

	// CBot::think calls getTasks() before findEnemy() and updateConditions().
	// On the first lost-LOS frame findEnemy() has already cleared m_pEnemy, so
	// the generic obscured-enemy branch cannot record the target.  The active
	// Empires approach target is still represented by m_pOldEnemy; feed that
	// already-acquired target through the existing generic last-enemy storage.
	edict_t* pPreviouslyVisibleEnemy = m_pOldEnemy.get();
	if (m_pEnemy == nullptr && m_footCombat.approachTaskIssued &&
		pPreviouslyVisibleEnemy != nullptr &&
		!isVisible(pPreviouslyVisibleEnemy) &&
		CBotGlobals::entityIsValid(pPreviouslyVisibleEnemy) &&
		CBotGlobals::entityIsAlive(pPreviouslyVisibleEnemy) &&
		isEnemy(pPreviouslyVisibleEnemy, false))
	{
		if (m_pLastEnemy != pPreviouslyVisibleEnemy || m_fLastSeeEnemy <= 0.0f)
		{
			setLastEnemy(pPreviouslyVisibleEnemy);
			m_footCombat.lastEnemyReported = false;
		}

		removeCondition(CONDITION_SEE_CUR_ENEMY);
		removeCondition(CONDITION_SEE_ENEMY_HEAD);
		updateCondition(CONDITION_ENEMY_OBSCURED);
	}

	observeEmpiresPlayerConditions();

	// Keep the normal generic condition set aligned with the Empires-specific
	// resupply selector.  The selector still owns the route/action decision;
	// this only exposes the already-proven out-of-ammo fact to existing RCBot2
	// scheduling/diagnostic consumers.
	if (isEmpiresEngineerResupplyNeeded())
		updateCondition(CONDITION_NEED_AMMO);
	else
		removeCondition(CONDITION_NEED_AMMO);

	const bool enemyObscured =
		hasSomeConditions(CONDITION_ENEMY_OBSCURED) &&
		m_pLastEnemy != nullptr &&
		m_fLastSeeEnemy > 0.0f &&
		CBotGlobals::entityIsValid(m_pLastEnemy) &&
		CBotGlobals::entityIsAlive(m_pLastEnemy) &&
		isEnemy(m_pLastEnemy, false);

	if (!wasEnemyObscured && enemyObscured)
	{
		logger->Log(LogLevel::INFO,
			"Empires gameplay threat=enemy los=lost last_known_recorded=1 target_index=%d target_userid=%d last_known=(%.1f %.1f %.1f)",
			engine != nullptr ? engine->IndexOfEdict(m_pLastEnemy) : -1,
			engine != nullptr ? engine->GetPlayerUserId(m_pLastEnemy) : -1,
			m_vLastSeeEnemy.x, m_vLastSeeEnemy.y, m_vLastSeeEnemy.z);
	}
	else if (wasEnemyObscured && !enemyObscured &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY))
	{
		logger->Log(LogLevel::INFO,
			"Empires gameplay threat=enemy reacquired=1 los=visible");
	}

	m_footCombat.lastEnemyObscured = enemyObscured;
}

CBotEmpires::~CBotEmpires()
{
}

// 3.25b diagnostic: why a hit did not start a hurt cover (at most every 3 s per bot).
void CBotEmpires::logEmpiresHurtCoverSkip(const char* reason, int healthNow)
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || gpGlobals->curtime < m_hurtCover.hurtSkipLogAt)
		return;
	m_hurtCover.hurtSkipLogAt = gpGlobals->curtime + 3.0f;
	RCBOT_DIAG("[RCBOT2] cover skip userid=%d reason=%s hp=%d window=%.0f\n", engine->GetPlayerUserId(m_pEdict), reason,
		healthNow, m_hurtCover.hurtWindow.damage);
}

// 3.25b: Empires sends no player_hurt, so a health drop seen in modThink is fed into hurt() here.
void CBotEmpires::pollEmpiresHurt(int health, bool worldDamage, const Vector* damageOrigin)
{
	EmpiresSkirmishLogic::PolledHurtInput in;
	in.enabled = rcbot_empires_health_poll_hurt.GetBool();
	in.alive = m_pPlayerInfo != nullptr && !m_pPlayerInfo->IsDead();
	in.inVehicle = empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0;
	in.worldDamage = worldDamage;
	in.lastHealth = m_hurtCover.lastHealth;
	in.health = health;
	in.maxHealth = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetMaxHealth() : 100;
	edict_t* enemy = m_pEnemy.get();
	if (enemy != nullptr && engine != nullptr && m_fLastSeeEnemy > 0.0f && CBotGlobals::entityIsAlive(enemy))
		in.enemySeenAgo = (std::max)(0.0f, static_cast<float>(engine->Time()) - m_fLastSeeEnemy);
	in.buildAssigned = (m_buildAssign.stage == 1 && m_buildAssign.cover.sprintingToShelter && health >= 20) ||
		EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
			m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
			(m_buildAssign.spot - getOrigin()).Length2D());
	const EmpiresSkirmishLogic::PolledHurtDecision d = EmpiresSkirmishLogic::DecidePolledHurt(in);
	if (!d.fire)
		return;
	if (gpGlobals != nullptr)
		m_skirmish.lastPolledHurtAt = gpGlobals->curtime;
	++m_hurtCover.polledHurtHits;
	m_hurtCover.polledHurtDamageSum += d.damage;
	if (gpGlobals != nullptr && engine != nullptr && gpGlobals->curtime >= m_hurtCover.polledHurtLogAt)
	{
		m_hurtCover.polledHurtLogAt = gpGlobals->curtime + 2.0f;
		RCBOT_DIAG("[RCBOT2] hurt-poll userid=%d hits=%d dmg=%d hp=%d attacker=%d origin=%d build=%d\n",
			engine->GetPlayerUserId(m_pEdict), m_hurtCover.polledHurtHits, m_hurtCover.polledHurtDamageSum, health,
			d.passAttacker ? 1 : 0, damageOrigin != nullptr ? 1 : 0, in.buildAssigned ? 1 : 0);
		m_hurtCover.polledHurtHits = 0;
		m_hurtCover.polledHurtDamageSum = 0;
	}
	m_hurtCover.polledHurt = true;
	m_hurtCover.polledHurtInterruptEngineer = d.interruptEngineer;
	m_hurtCover.polledHurtDamage = d.damage;
	m_hurtCover.polledHurtOriginValid = damageOrigin != nullptr;
	if (damageOrigin != nullptr)
		m_hurtCover.polledHurtOrigin = *damageOrigin;
	// CBot::hurt keeps its bookkeeping from m_iPrevHealth; it is the health of the last think as well.
	m_iPrevHealth = m_hurtCover.lastHealth;
	(void)hurt(d.passAttacker ? enemy : nullptr, health, !d.allowCover);
	m_hurtCover.polledHurt = false;
	m_hurtCover.polledHurtInterruptEngineer = false;
	m_hurtCover.polledHurtDamage = 0;
	m_hurtCover.polledHurtOriginValid = false;
}

namespace
{
constexpr float kAvoidVehicleCoverMax = 12.0f; // behind cover from an enemy vehicle (bot_empires_anti_vehicle.cpp)
}

bool CBotEmpires::hurt(edict_t* pAttacker, const int iHealthNow,
	const bool bDontHide)
{
	if (m_engRepairAction.barracks.get() != nullptr)
	{
		const float dmgDist = m_hurtCover.polledHurtOriginValid ? m_hurtCover.polledHurtOrigin.DistTo(getOrigin()) : 1.0e9f;
		if (!EmpiresSkirmishLogic::ShouldBreakBarracksRepairUnderFire(iHealthNow, m_hurtCover.polledHurtOriginValid, dmgDist))
			return CBot::hurt(pAttacker, iHealthNow, true);
		RCBOT_DIAG("[RCBOT2] barracks-repair interrupt userid=%d reason=hurt-under-fire hp=%d dist=%.0f\n",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, iHealthNow,
			m_hurtCover.polledHurtOriginValid ? dmgDist : -1.0f);
		m_engRepairAction.barracks = nullptr;
		m_engRepairAction.barracksHoldUntil = 0.0f;
		if (isEmpiresEngineerRepairActionActive())
			failEmpiresEngineerRepairAction("barracks-hurt-under-fire");
	}

	// Etappe B1 (3/3): Under-fire building cover relocation for an on-foot Engineer
	// building/repairing a friendly structure. If a verified Barracks interior or Leeward
	// exterior shelter is reachable at the target building, relocate via legitimized sprint
	// within BUILD_ASSIGNMENT instead of being torn away by generic COVER.
	if (engine != nullptr && !empiresVehicleOwnsBot() &&
		m_commanderEntry.stage == 0 && m_commanderBuild.stage == 0 &&
		isEmpiresEngineerClass())
	{
		edict_t* coverBuilding = m_buildAssign.stage > 0 ? m_buildAssign.building.get() : nullptr;
		if (coverBuilding == nullptr && isEmpiresEngineerRepairActionActive() &&
			m_engRepairAction.building != nullptr)
		{
			coverBuilding = const_cast<edict_t*>(m_engRepairAction.building);
		}
		if (coverBuilding != nullptr && !coverBuilding->IsFree() &&
			CClassInterface::getTeam(coverBuilding) == getTeam())
		{
			Vector threatPos = vec3_origin;
			bool haveThreat = false;
			if (pAttacker != nullptr && !pAttacker->IsFree() && CClassInterface::getTeam(pAttacker) != getTeam())
			{
				threatPos = CBotGlobals::entityOrigin(pAttacker);
				haveThreat = true;
			}
			else if (m_hurtCover.polledHurt && m_hurtCover.polledHurtOriginValid &&
				m_hurtCover.polledHurtOrigin.DistToSqr(getOrigin()) > 64.0f * 64.0f)
			{
				threatPos = m_hurtCover.polledHurtOrigin;
				haveThreat = true;
			}
			else if (m_pEnemy.get() != nullptr && !m_pEnemy.get()->IsFree() &&
				CBotGlobals::entityIsAlive(m_pEnemy.get()))
			{
				threatPos = CBotGlobals::entityOrigin(m_pEnemy.get());
				haveThreat = true;
			}
			const float now = engine->Time();
			const float distToBldg = EmpiresBuildingDistance2D(coverBuilding, getOrigin());
			const float threatDist = haveThreat ? (threatPos - getOrigin()).Length2D() : 1.0e9f;
			const bool sprintingNow = (m_buildAssign.stage == 1 && m_buildAssign.cover.sprintingToShelter);
			const bool inShelterNow = (m_buildAssign.stage > 0 &&
				m_buildAssign.building.get() == coverBuilding &&
				m_buildAssign.cover.mode != EmpiresEngineerSurface::CoverShelterKind::None &&
				!m_buildAssign.cover.sprintingToShelter);
			const bool shieldedHere = inShelterNow && haveThreat &&
				isPointShieldedFromThreat(getEyePosition(), threatPos + Vector(0.0f, 0.0f, 48.0f), pAttacker);

			EmpiresEngineerSurface::CoverTriggerInput trigIn;
			trigIn.alive = isAlive();
			trigIn.health = iHealthNow;
			trigIn.maxHealth = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetMaxHealth() : 100;
			trigIn.buildingAssigned = (m_buildAssign.stage > 0);
			trigIn.repairActionActive = isEmpiresEngineerRepairActionActive();
			trigIn.distToBuilding2D = distToBldg;
			trigIn.tookRecentDamage = true;
			trigIn.directEnemyLos = haveThreat && !shieldedHere;
			trigIn.currentlyShielded = shieldedHere;
			trigIn.alreadySprintingToCover = sprintingNow;
			trigIn.hasThreatOrigin = haveThreat;
			trigIn.threatDist2D = threatDist;
			trigIn.hasReachableShelter = true; // verified below if triggerRelocation fires

			const EmpiresEngineerSurface::CoverTriggerDecision trig =
				EmpiresEngineerSurface::EvaluateBuildingCoverTrigger(trigIn);
			if (sprintingNow && trig.suppressGenericCover)
			{
				if (haveThreat)
				{
					m_buildAssign.cover.threatOrigin = threatPos;
					m_buildAssign.cover.threatValidUntil = now + EmpiresEngineerSurface::kCoverThreatMemorySeconds;
				}
				(void)CBot::hurt(pAttacker, iHealthNow, true);
				return false;
			}
			if (shieldedHere && trig.suppressGenericCover)
			{
				m_buildAssign.cover.threatOrigin = threatPos;
				m_buildAssign.cover.threatValidUntil = now + EmpiresEngineerSurface::kCoverThreatMemorySeconds;
				m_buildAssign.cover.shelterHoldUntil = (std::max)(
					m_buildAssign.cover.shelterHoldUntil,
					now + EmpiresEngineerSurface::kCoverHysteresisSeconds);
				(void)CBot::hurt(pAttacker, iHealthNow, true);
				return false;
			}
			if (trig.triggerRelocation && haveThreat &&
				tryStartEmpiresBuildCoverRelocation(coverBuilding, threatPos, "hurt"))
			{
				(void)CBot::hurt(pAttacker, iHealthNow, true);
				return false;
			}
		}
	}

	// Human test 26.11. / Wave 2: immediately react on EVERY real damage tick (>= 1 HP loss):
	// set hurt_look toward the shooter vector, release any unprotected on-site build/repair lock,
	// and if the shooter is beyond enemy_max_dist, trigger immediate navmesh cover instead of
	// ignoring long-range fire. The 35% HP window stays responsible for full cover retreat in range.
	bool forceLongRangeCover = false;
	if (m_hurtCover.polledHurt && engine != nullptr && !empiresVehicleOwnsBot() &&
		m_commanderEntry.stage == 0 && m_commanderBuild.stage == 0)
	{
		// Release unprotected local build/repair locks when taking real enemy fire in the open
		// (m_hEmpiresBarracksRepair inside a barracks already returned above).
		if (isEmpiresEngineerRepairActionActive())
			failEmpiresEngineerRepairAction("hurt-under-fire");
		if (m_engSupport.taskIssued)
			interruptEmpiresEngineerSupportForCombat("hurt-under-fire");
		if (m_deploy.stage >= 2 && (!m_deploy.av || iHealthNow < 45)) // the wall is the cover
		{
			RCBOT_DIAG("[RCBOT2] deploy interrupt userid=%d reason=hurt-under-fire hp=%d\n",
				engine->GetPlayerUserId(m_pEdict), iHealthNow);
			m_deploy.stage = 0;
			m_deploy.built = 0;
		}
		if (m_wallDeconstruct.target.get() != nullptr)
		{
			RCBOT_DIAG("[RCBOT2] wall-breach deconstruct-abort userid=%d reason=hurt-under-fire hp=%d\n",
				engine->GetPlayerUserId(m_pEdict), iHealthNow);
			m_wallDeconstruct.target = nullptr;
			m_wallDeconstruct.attacking = false;
		}
		// User feedback 04.12.: switch off calculator/kit immediately when taking enemy fire.
		holsterEmpiresEngineerKitIfNeeded("hurt-under-fire", false, true);
		if (m_hurtCover.polledHurtOriginValid && rcbot_empires_hurt_look.GetBool())
		{
			const bool seeCurEnemy = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
			const float curEnemyDist = seeCurEnemy ? distanceFrom(m_pEnemy.get()) : 0.0f;
			const float dmgDist = m_hurtCover.polledHurtOrigin.DistTo(getOrigin());
			const bool lookingAway = m_iLookTask == LOOK_VECTOR || m_iLookTask == LOOK_BUILD ||
				m_iLookTask == LOOK_WAYPOINT || m_iLookTask == LOOK_AROUND;
			const bool unseenLook = !seeCurEnemy || lookingAway;
			const bool switchFar = seeCurEnemy && EmpiresSkirmishLogic::ShouldHurtSwitchFarTarget(
				rcbot_empires_hurt_switch_far.GetBool(), true, true, curEnemyDist, true, dmgDist);
			forceLongRangeCover = EmpiresSkirmishLogic::ShouldForceLongRangeHurtCover(
				true, dmgDist, rcbot_empires_enemy_max_dist.GetFloat());
			if (unseenLook || switchFar)
			{
				if (switchFar)
				{
					m_pEnemy = nullptr;
					m_pOldEnemy = nullptr;
					removeCondition(CONDITION_SEE_CUR_ENEMY);
					if (m_skirmish.active)
						endEmpiresSkirmish("hurt-switch-far");
					RCBOT_DIAG("[RCBOT2] hurt-switch-far userid=%d old_dist=%.0f dmg_dist=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), curEnemyDist, dmgDist);
				}
				m_vHurtOrigin = m_hurtCover.polledHurtOrigin + Vector(0, 0, 48);
				m_fLookSetTime = 0.0f;
				const float hurtHoldSec = randomFloat(1.0f, 1.5f);
				setLookAtTask(LOOK_HURT_ORIGIN, hurtHoldSec);
				m_fLookSetTime = engine->Time() + hurtHoldSec;
				if (gpGlobals != nullptr && gpGlobals->curtime >= m_hurtCover.hurtLookLogAt)
				{
					m_hurtCover.hurtLookLogAt = gpGlobals->curtime + 2.0f;
					RCBOT_DIAG("[RCBOT2] hurt-look userid=%d origin=(%.0f %.0f %.0f) dist=%.0f long_range=%d\n",
						engine->GetPlayerUserId(m_pEdict), m_hurtCover.polledHurtOrigin.x, m_hurtCover.polledHurtOrigin.y, m_hurtCover.polledHurtOrigin.z,
						dmgDist, forceLongRangeCover ? 1 : 0);
				}
			}
		}
	}
	// A Commander MOVE is authoritative even when damage would normally make
	// the generic bot schedule a hide task.  Keep the normal damage bookkeeping
	// but suppress the autonomous cover interruption until the order completes.
	// 3.25b: a director sector order (push/hold/defense from our own bot commander) does not stop the
	// short navmesh hurt cover; the order pauses and re-plans afterwards. Build, revive, vehicle and
	// commander work still suppress it.
	const bool buildBlocksHurt = (m_buildAssign.stage == 1 && m_buildAssign.cover.sprintingToShelter && iHealthNow >= 20) ||
		EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
			m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
			(m_buildAssign.spot - getOrigin()).Length2D());
	const bool sectorOrderCover = isEmpiresCommanderMoveActive() && rcbot_empires_navmesh_hurt_cover.GetBool() &&
		RCBotNavMesh::IsLoaded() && engine != nullptr && m_pEdict != nullptr &&
		EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict)) &&
		!buildBlocksHurt && m_revive.target == 0;
	if ((isEmpiresCommanderMoveActive() && !sectorOrderCover) ||
		buildBlocksHurt ||
		m_engRepairAction.barracks.get() != nullptr ||
		m_revive.target != 0 ||
		m_heal.target != 0 ||
		empiresVehicleOwnsBot() ||
		m_commanderEntry.stage != 0 ||
		m_commanderBuild.stage != 0 ||
		(engine != nullptr && m_pEdict != nullptr &&
		 EmpiresLawlietIsCrew(getTeam(), engine->IndexOfEdict(m_pEdict))))
	{
		logEmpiresHurtCoverSkip(isEmpiresCommanderMoveActive() ? "order" : empiresVehicleOwnsBot() ? "vehicle" : "commander-or-crew",
			iHealthNow);
		(void)CBot::hurt(pAttacker, iHealthNow, true);
		return false;
	}

	// Sector-order bots did not get here before 3.25b: keep everything but the hurt cover as it was.
	// Polled hits (3.25b) ran the turret check in modThink already, with the damage origin.
	if (!sectorOrderCover && !m_hurtCover.polledHurt)
		noteEmpiresTurretThreat(pAttacker);
	// In a skirmish the bot takes cover itself and keeps shooting (bot_empires_skirmish.cpp); the
	// generic hide schedule walked away with the fire held. Exception: if skirmish is pinned in place
	// without any valid step or cover (coast 20261128-230321: no-step + cover skip at 36 HP), allow
	// navmesh hurt cover to pull the bot out of fire.
	const bool skirmishPinned = m_skirmish.phase == 2 && m_skirmish.steps == 0 && m_skirmish.covers == 0;
	if (m_skirmish.active && !skirmishPinned && rcbot_empires_fight_cover.GetBool() && gpGlobals != nullptr &&
		gpGlobals->curtime - m_skirmish.tick < 0.5f)
	{
		logEmpiresHurtCoverSkip("skirmish", iHealthNow);
		(void)CBot::hurt(pAttacker, iHealthNow, true);
		if (!m_hurtCover.polledHurt || m_hurtCover.polledHurtInterruptEngineer)
			interruptEmpiresEngineerSupportForCombat("damage-interrupt");
		return false;
	}
	// 3.25: with a navmesh the legacy CGotoHideSpotSched (4-7 s wait, fire held, waypoint hide spots)
	// is not used; a short navmesh cover or none at all.
	const bool navmeshHurtCover = EmpiresSkirmishLogic::DecideHurtCoverAction(
		rcbot_empires_navmesh_hurt_cover.GetBool(), RCBotNavMesh::IsLoaded(), false,
		rcbot_empires_fight_cover.GetBool(), true) == EmpiresSkirmishLogic::HURT_COVER_USE_NAVMESH;
	bool hideScheduled = false;
	CBotSchedule* pHideSchedule = nullptr;
	if (navmeshHurtCover)
	{
		// 3.25b: own trigger (35 % of max health in 2 s, 9 s cooldown) instead of CBot::hurt's
		// 70 HP in 0.5 s; CBot::hurt only keeps its bookkeeping here and never adds the legacy hide.
		const float damage = static_cast<float>(m_hurtCover.polledHurt ? m_hurtCover.polledHurtDamage : (std::max)(0, m_iPrevHealth - iHealthNow));
		(void)CBot::hurt(pAttacker, iHealthNow, true);
		if (!m_hurtCover.polledHurt || m_hurtCover.polledHurtInterruptEngineer)
			interruptEmpiresEngineerSupportForCombat("damage-interrupt");
		const float maxHealth = m_pPlayerInfo != nullptr ? static_cast<float>(m_pPlayerInfo->GetMaxHealth()) : 100.0f;
		const EmpiresHumanFeel::PersonalityWeights pw = getEmpiresPersonalityWeights();
		const float doctrineHurtScale = getEmpiresInfantryDoctrine().hurtWindowScale;
		const bool longRangeCoverNow = m_antiVehicle.avoidCover || (forceLongRangeCover && gpGlobals != nullptr &&
			gpGlobals->curtime >= m_hurtCover.hurtWindow.cooldownUntil);
		if (longRangeCoverNow)
		{
			m_hurtCover.hurtWindow.cooldownUntil = gpGlobals->curtime + EmpiresSkirmishLogic::kHurtCoverCooldown;
			m_hurtCover.hurtWindow.start = -1.0f;
			m_hurtCover.hurtWindow.damage = 0.0f;
		}
		const bool seeCurEnemyNow = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
			CBotGlobals::entityIsAlive(m_pEnemy.get());
		const bool unseenWithOrigin = !seeCurEnemyNow && m_hurtCover.polledHurt && m_hurtCover.polledHurtOriginValid &&
			m_hurtCover.polledHurtOrigin.DistToSqr(getOrigin()) > 64.0f * 64.0f;
		const bool windowCoverNow = !bDontHide && gpGlobals != nullptr &&
			EmpiresSkirmishLogic::AddHurtDamageEx(m_hurtCover.hurtWindow, gpGlobals->curtime, damage,
				maxHealth * pw.hurtCoverScale * doctrineHurtScale, unseenWithOrigin);
		if (m_pSchedules == nullptr || gpGlobals == nullptr || (!longRangeCoverNow && !windowCoverNow))
		{
			logEmpiresHurtCoverSkip(gpGlobals != nullptr && gpGlobals->curtime < m_hurtCover.hurtWindow.cooldownUntil ? "cooldown" : "window",
				iHealthNow);
			return false;
		}
		hideScheduled = true;
	}
	else
	{
		hideScheduled = CBot::hurt(pAttacker, iHealthNow, bDontHide);
		// Engineer support is interruptible by real damage. Release the kit and
		// route immediately; the next normal think cycle can reacquire the attacker
		// and use the ordinary combat path.
		if (!m_hurtCover.polledHurt || m_hurtCover.polledHurtInterruptEngineer)
			interruptEmpiresEngineerSupportForCombat("damage-interrupt");
		if (!hideScheduled || bDontHide || m_pSchedules == nullptr)
			return hideScheduled;

		pHideSchedule = m_pSchedules->getCurrentSchedule();
		if (pHideSchedule == nullptr || !pHideSchedule->isID(SCHED_GOOD_HIDE_SPOT))
		{
			logger->Log(LogLevel::WARN,
				"Empires gameplay cover=not-extended reason=hide-schedule-not-current");
			return hideScheduled;
		}
	}

	// Replace only the damage interruption. The objective underneath can resume after the wait.
	m_hurtCover.meshCoverUntil = 0;
	bool meshCover = false;
	int rejectMesh = 0, rejectVisible = 0, rejectPath = 0;
	float threatDistance = -1.0f;
	// rcbot_empires_threat_map: < 0 when off; then the cover choice is unchanged.
	const float mapThreatHere = EmpiresThreatAt(getTeam(), getOrigin());
	float mapThreatSpot = -1.0f;
	bool threatRetreat = false;
	// 3.25b: an unseen shooter (polled hit, no attacker) still has a damage origin to hide from.
	const bool threatFromDamageOrigin = pAttacker == nullptr && m_hurtCover.polledHurt && m_hurtCover.polledHurtOriginValid &&
		m_hurtCover.polledHurtOrigin.DistToSqr(getOrigin()) > 64.0f * 64.0f;
	if ((pAttacker && CClassInterface::getTeam(pAttacker) != getTeam()) || threatFromDamageOrigin)
	{
		const Vector origin = getOrigin();
		const Vector threat = (pAttacker != nullptr ? CBotGlobals::entityOrigin(pAttacker) : m_hurtCover.polledHurtOrigin) +
			Vector(0, 0, 48);
		Vector away = origin - threat;
		away.z = 0;
		threatDistance = away.Length2D();
		if (away.Length2D() > 1)
		{
			away.NormalizeInPlace();
			const Vector side(-away.y, away.x, 0);
			const CBotWeapon* weapon = getCurrentWeapon();
			float score = 1.0e9f;
			Vector cover;
			// 3.25b: same fan as the skirmish cover (sideways first, then diagonal, then straight
			// back); straight back alone stayed in the line of fire (contact test 200641: all 6 of the
			// old 96/240 x -160/0/160 spots visible from the shooter, 3 of 3 hurt covers).
			const Vector dirs[] = { side, -side, (away + side) * 0.7071f, (away - side) * 0.7071f, away };
			// Threat map: visible spots that would still lower the team-known threat (retreat fallback).
			struct RetreatSpot { Vector at; float threat; };
			RetreatSpot retreats[8];
			int retreatCount = 0;
			const auto noteRetreat = [&](const Vector& at)
			{
				if (mapThreatHere < 0.0f || retreatCount >= 8)
					return;
				const float t = EmpiresThreatAt(getTeam(), at);
				if (EmpiresThreatMap::RetreatWorthIt(mapThreatHere, t))
					retreats[retreatCount++] = { at, t };
			};
			for (float range : {140.0f, 220.0f, 300.0f, 400.0f})
			{
				for (const Vector& dir : dirs)
				{
					Vector spot;
					if (!RCBotNavMesh::ClosestPointOnMesh(origin + dir * range, 96, spot))
					{
						++rejectMesh;
						continue;
					}
					if (CBotGlobals::isVisible(pAttacker, threat, spot + Vector(0, 0, 48)))
					{
						++rejectVisible;
						if (range >= 300.0f)
							noteRetreat(spot);
						continue;
					}
					RCBotNavMesh::Path path;
					if (RCBotNavMesh::BuildPath(origin, spot, path) != RCBotNavMesh::PathResult::SUCCESS ||
						path.length > 500)
					{
						++rejectPath;
						continue;
					}
					const float spotThreat = mapThreatHere >= 0.0f ? EmpiresThreatAt(getTeam(), spot) : -1.0f;
					const float cost = path.length + (weapon && weapon->getWeaponInfo() && !weapon->primaryInRange((threat - spot).Length()) ? 250 : 0) +
						EmpiresThreatMap::CoverThreatCost(spotThreat);
					if (cost < score)
					{
						score = cost;
						cover = spot;
						meshCover = true;
						mapThreatSpot = spotThreat;
					}
				}
			}
			// No hidden spot: with the threat map, back off along the fan to a clearly lower team-known
			// threat instead of standing in the open (human test 26.11.: bots at 3-17 % stood on the field).
			if (!meshCover && mapThreatHere >= 0.0f)
			{
				for (const Vector& dir : { away, (away + side) * 0.7071f, (away - side) * 0.7071f })
				{
					Vector spot;
					if (RCBotNavMesh::ClosestPointOnMesh(origin + dir * 700.0f, 96, spot))
						noteRetreat(spot);
				}
				for (int a = 1; a < retreatCount; ++a)
				{
					const RetreatSpot key = retreats[a];
					int b = a - 1;
					while (b >= 0 && key.threat < retreats[b].threat)
					{
						retreats[b + 1] = retreats[b];
						--b;
					}
					retreats[b + 1] = key;
				}
				for (int r = 0; r < retreatCount && r < 3 && !meshCover; ++r)
				{
					RCBotNavMesh::Path path;
					if (RCBotNavMesh::BuildPath(origin, retreats[r].at, path) != RCBotNavMesh::PathResult::SUCCESS ||
						path.length > 900)
					{
						++rejectPath;
						continue;
					}
					cover = retreats[r].at;
					mapThreatSpot = retreats[r].threat;
					meshCover = true;
					threatRetreat = true;
				}
			}
			if (meshCover)
			{
				releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COVER, "hurt-cover");
				const bool ownOrSyntheticOrder = m_commanderMove.synthetic ||
					(engine != nullptr && m_pEdict != nullptr &&
						EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict)));
				if (isEmpiresCommanderMoveActive() && rcbot_empires_navmesh_hurt_cover.GetBool() &&
					RCBotNavMesh::IsLoaded() && engine != nullptr && m_pEdict != nullptr &&
					ownOrSyntheticOrder)
				{
					// Pause the sector/escort order for the cover (including one just unpaused by endEmpiresSkirmish):
					// its route would steer the bot straight back. Mark temporarilyPaused so cancelling nav does not
					// emit a bogus commander-move FAIL or wipe synthetic testActive; the retry path resumes cleanly.
					const float coverSeconds = m_antiVehicle.avoidCover ? kAvoidVehicleCoverMax : EmpiresSkirmishLogic::kHurtCoverMaxDuration;
					m_commanderMove.temporarilyPaused = true;
					cancelNavigationAttempt("hurt-cover");
					m_commanderMove.temporarilyPaused = false;
					m_commanderMove.failed = true;
					m_commanderMove.stuck = true;
					m_commanderMove.retries = (std::max)(0, m_commanderMove.retries - 1);
					m_commanderMove.retryAt = static_cast<float>(engine->Time()) + coverSeconds;
					m_commanderMove.orderRearmAt = static_cast<float>(engine->Time()) + coverSeconds;
					RCBOT_DIAG("[RCBOT2] cover sector-pause userid=%d resume_in=%.0f\n", engine->GetPlayerUserId(m_pEdict),
						coverSeconds);
				}
				else if (isEmpiresCommanderMoveActive())
				{
					// A strict non-sector order resumed after skirmish ended: do not overlap with cover.
					return false;
				}
				if (m_navGoal.active)
					endEmpiresNavmeshGoal("drop", "hurt-cover", 0.0f);
				m_pSchedules->removeSchedule(SCHED_GOOD_HIDE_SPOT);
				m_hurtCover.meshCoverUntil = gpGlobals->curtime +
					(m_antiVehicle.avoidCover ? kAvoidVehicleCoverMax :
						navmeshHurtCover ? EmpiresSkirmishLogic::kHurtCoverMaxDuration : 12.0f);
				auto* task = new CFindPathTask(cover);
				pHideSchedule = new CBotSchedule(task);
				task->setNavigationPolicy(RCBotNavigation::NavigationPolicy::NAVMESH_ONLY);
				m_pSchedules->addFront(pHideSchedule);
				pHideSchedule->setID(SCHED_GOOD_HIDE_SPOT);
			}
		}
	}
	if (navmeshHurtCover && !meshCover)
	{
		// No navmesh cover nearby: no legacy hide route either; keep the current task and fight.
		m_pSchedules->removeSchedule(SCHED_GOOD_HIDE_SPOT);
		RCBOT_DIAG("[RCBOT2] cover none userid=%d reason=%s dist=%.0f reject_mesh=%d reject_visible=%d reject_path=%d hp=%d map_threat=%.1f\n",
			engine->GetPlayerUserId(m_pEdict), pAttacker != nullptr || threatFromDamageOrigin ? "no-navmesh-cover" : "no-attacker",
			threatDistance, rejectMesh, rejectVisible, rejectPath, iHealthNow, mapThreatHere);
		return false;
	}
	const float waitSeconds = m_antiVehicle.avoidCover ? randomFloat(4.0f, 7.0f) : navmeshHurtCover ?
		randomFloat(EmpiresSkirmishLogic::kHurtCoverWaitMin, EmpiresSkirmishLogic::kHurtCoverWaitMax) :
		randomFloat(4.0f, 7.0f);
	if (!meshCover)
		releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COVER, "hurt-cover");
	pHideSchedule->addTask(new CBotWaitTask(waitSeconds));
	m_hurtCover.coverScheduleActive = true;
	RCBOT_DIAG("[RCBOT2] cover start userid=%d wait=%.1f route=%s threat=%s polled=%d hp=%d map_threat=%.1f>%.1f\n",
		engine->GetPlayerUserId(m_pEdict), waitSeconds,
		threatRetreat ? "threat-retreat" : (meshCover ? "navmesh" : "existing-CGotoHideSpotSched"),
		pAttacker != nullptr ? "attacker" : threatFromDamageOrigin ? "damage-origin" : "none", m_hurtCover.polledHurt ? 1 : 0,
		iHealthNow, mapThreatHere, mapThreatSpot);
	return hideScheduled;
}

void CBotEmpires::handleWeapons()
{
	observeEmpiresActionOwnerShadow("handleWeapons");
	watchdogEmpiresEngineerBuildAction("handleWeapons");

	if (m_engRepairAction.barracks.get() != nullptr)
	{
		if (isEmpiresEngineerRepairActionActive())
			handleEmpiresEngineerRepairAction();
		return;
	}

	// Commander movement owns the bot's objective and input boundary.  Do not
	// let combat, support or diagnostic action handlers replace it.
	if (isEmpiresCommanderMoveActive())
	{
		logEmpiresCommanderMoveDiagnostic("handleWeapons-commander", nullptr, false);
		// On foot the order keeps the route, but a visible enemy is still shot while walking
		// when EffectiveCapabilities allows foot weapons (rcbot_empires_order_move_fire).
		const EmpiresActionArbitration::EvaluationResult moveEval = evaluateEmpiresActionOwner();
		if (moveEval.capabilities.allowsFootWeapons && EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
		{
			holsterEmpiresEngineerKitIfNeeded("move-order", false, false);
			if (m_buildingAttack.mode == 0 && (gpGlobals == nullptr || gpGlobals->curtime >= m_seismic.holdUntil) &&
				m_infantryGrenade.throwUntil <= 0.0f)
				holsterEmpiresGrenadeIfHeld("move-order");
			handleEmpiresFootCombat();
		}
		return;
	}

	// The bounded vehicle proof owns movement and interaction input after the
	// route reaches the vehicle. Do not let generic combat select a weapon or
	// overwrite the drive/entry/exit command window.
	tickEmpiresGuardOrder();
	tickEmpiresBuildAssignment();

	if (commanderVehicleEntryActive())
	{
		handleCommanderVehicleEntry();
		return;
	}

	// Grenadier actions own the weapon until the shot has been observed.
	if (m_turretAttack.rocketUntil > 0.0f)
	{
		tickEmpiresTurretRocket();
		return;
	}
	if (isEmpiresMortarActionActive())
	{
		handleEmpiresMortarAction();
		return;
	}

	// The binocular proof is explicit and one-shot.  It must not participate
	// in generic weapon scoring or allow the ordinary combat handler to replace
	// its selected weapon or attack pulse.
	if (isEmpiresScoutBinocularActionActive())
	{
		handleEmpiresScoutBinocularAction();
		return;
	}

	// Mine firing is available either through the explicit bounded diagnostic
	// command or the narrow last-known-area Grenadier action. Recognition stays
	// outside generic weapon scoring; both callers use this same state machine.
	if (isEmpiresMineActionActive())
	{
		handleEmpiresMineAction();
		return;
	}

	// Engineer repair owns the input while a normal support pulse is active.
	// Nearby support is selected by getTasks(); explicit repair commands use the
	// same normal kit action for bounded diagnostics.
	if (isEmpiresEngineerRepairActionActive())
	{
		handleEmpiresEngineerRepairAction();
		return;
	}

	// Engineer resupply is currently an explicit bounded proof only. It owns
	// the input while it selects a normal weapon and uses a real team crate.
	if (isEmpiresEngineerResupplyActionActive())
	{
		handleEmpiresEngineerResupplyAction();
		return;
	}

	// Engineer construction is currently a bounded diagnostic only. It owns
	// the normal kit/input path while a real building result is observed.
	if (isEmpiresEngineerBuildActionActive())
	{
		handleEmpiresEngineerBuildAction();
		return;
	}

	// Central ownership/capability check replaces duplicated mode flag chains: active kit work,
	// deployable/crate placement, building attacks, Lawliet rush, seated/stationary vehicle phases,
	// and guided RPG/mortar suppress generic foot weapons so they cannot steal weapon selection or
	// release IN_ATTACK, while walking phases and permitted modes keep fighting normally.
	const EmpiresActionArbitration::EvaluationResult actionEval = evaluateEmpiresActionOwner();
	if (!actionEval.capabilities.allowsFootWeapons)
		return;

	// User feedback 04.12.: while walking between engineer tasks (no active kit welding/placing),
	// holster the calculator/kit back to an owned firearm so the bot is combat-ready immediately.
	// Active wall chains and heal/revive walks preserve the kit unless an enemy is visible or hurt
	// (prevents CWeaponNFEngineerKit::Holster from clearing kit+0x5c4 mid-wall-chain).
	const bool activeKitWork = actionEval.capabilities.preserveKitOnWalk;
	holsterEmpiresEngineerKitIfNeeded("walk", activeKitWork, false);
	if (m_buildingAttack.mode == 0 && (gpGlobals == nullptr || gpGlobals->curtime >= m_seismic.holdUntil) &&
		m_infantryGrenade.throwUntil <= 0.0f)
		holsterEmpiresGrenadeIfHeld("walk");

	const bool coverScheduleActive =
		m_hurtCover.coverScheduleActive &&
		m_pSchedules != nullptr &&
		m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT);
	bool holdFire = coverScheduleActive;
	bool coverEnemyVisible = false;
	if (coverScheduleActive)
	{
		edict_t* coverEnemy = m_pEnemy.get();
		coverEnemyVisible = coverEnemy != nullptr && !coverEnemy->IsFree() && isVisible(coverEnemy);
	}
	if (coverScheduleActive && rcbot_empires_navmesh_hurt_cover.GetBool())
	{
		// 3.25: under navmesh cover keep shooting a visible attacker unless reloading.
		const CBotWeapon* coverWeapon = getCurrentWeapon();
		const bool reloading = coverWeapon != nullptr && coverWeapon->clipEmptyWithReserve(this);
		holdFire = EmpiresSkirmishLogic::ShouldHoldFireInCover(true, true, coverEnemyVisible, reloading);
	}
	if (holdFire)
	{
		if ((m_footCombat.engaged || (m_iButtons & IN_ATTACK) != 0) && gpGlobals != nullptr &&
			gpGlobals->curtime >= m_hurtCover.coverHoldLogAt)
		{
			m_hurtCover.coverHoldLogAt = gpGlobals->curtime + 2.0f;
			RCBOT_DIAG("[RCBOT2] cover holding-fire userid=%d enemy_visible=%d\n", engine->GetPlayerUserId(m_pEdict),
				coverEnemyVisible ? 1 : 0);
		}

		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_iButtons &= ~IN_ATTACK;
		wantToShoot(false);
		return;
	}

	handleEmpiresFootCombat();
}

// Aim and fire at the current visible enemy without touching movement: the active task keeps
// walking (run and gun). Also used while a commander move order owns the route.
bool CBotEmpires::holsterEmpiresEngineerKitIfNeeded(const char* reason, const bool activeKitWork, const bool forceCombat)
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || !isAlive() || !isEmpiresEngineerClass() ||
		EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	const edict_t* curWep = CClassInterface::getCurrentWeapon(m_pEdict);
	const char* kit = team == EMP_TEAM_NF ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
	const bool holdingKit = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
		std::strcmp(curWep->GetClassName(), kit) == 0;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const bool enemyVisible = forceCombat || (hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
		CBotGlobals::entityIsAlive(m_pEnemy.get()));
	const bool recentlyHurt = forceCombat || (m_skirmish.lastPolledHurtAt > 0.0f && now >= m_skirmish.lastPolledHurtAt &&
		now - m_skirmish.lastPolledHurtAt < 3.0f);
	if (!EmpiresSkirmishLogic::ShouldHolsterEngineerKit(
		rcbot_empires_engineer_holster_kit.GetBool(), true, holdingKit, activeKitWork, enemyVisible, recentlyHurt))
		return false;
	static const char* const kNfGuns[] = {
		"weapon_emp_nf_smg2", "weapon_emp_nf_smg1", "weapon_emp_nf_smg3",
		"weapon_emp_nf_shotgun", "weapon_emp_nf_shot_pistol", "weapon_emp_nf_pistol"
	};
	static const char* const kBeGuns[] = {
		"weapon_emp_imp_smg2", "weapon_emp_imp_smg1", "weapon_emp_imp_shotgun",
		"weapon_emp_imp_machinepistol", "weapon_emp_imp_pistol2", "weapon_emp_imp_pistol1"
	};
	const char* const* guns = team == EMP_TEAM_NF ? kNfGuns : kBeGuns;
	for (int i = 0; i < 6; ++i)
	{
		if (CWeapons::findWeapon(m_pEdict, guns[i]) != nullptr)
		{
			selectWeaponName(guns[i]);
			RCBOT_DIAG("[RCBOT2] engineer holster-kit userid=%d reason=%s weapon=%s\n",
				engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
				reason != nullptr ? reason : "walk", guns[i]);
			return true;
		}
	}
	return false;
}

void CBotEmpires::handleEmpiresFootCombat()
{
	if (EmpiresActionArbitration::HasFootCombatOverlay(captureEmpiresActionOwnerSnapshot()))
		return;

	edict_t* pEnemy = m_pEnemy.get();
	const bool validTarget =
		pEnemy != nullptr &&
		!hasSomeConditions(CONDITION_ENEMY_DEAD) &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		CBotGlobals::entityIsValid(pEnemy) &&
		CBotGlobals::entityIsAlive(pEnemy) &&
		isEnemy(pEnemy, false) &&
		isVisible(pEnemy) &&
		m_pWeapons != nullptr;

	if (!validTarget)
	{
		relaxEmpiresSniperScope();
		if (m_footCombat.engaged || (m_iButtons & IN_ATTACK) != 0)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay combat=cleared reason=target-invalid-dead-out-of-sight-or-range");
		}

		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);

		m_iButtons &= ~IN_ATTACK;
		m_footCombat.engaged = false;
		m_footCombat.fireLineBlockedSince = -1.0f;
		return;
	}

	// Switch off calculator/kit immediately on enemy sight (do not wait for reaction or aim alignment).
	holsterEmpiresEngineerKitIfNeeded("combat-sight", false, true);

	CBotWeapon* pWeapon = getBestWeapon(pEnemy);
	if (pWeapon == nullptr)
	{
		// Do not fall back to generic primaryAttack() when the target is not
		// covered by an Empires weapon definition.  The active approach task
		// keeps moving through the normal input path until a valid weapon is
		// available or the target is lost.
		if (m_footCombat.engaged)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay combat=cleared reason=no-compatible-weapon-in-range movement_continues=1");
		}

		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);

		m_iButtons &= ~IN_ATTACK;
		m_footCombat.engaged = false;
		wantToShoot(false);
		setLookAtTask(LOOK_ENEMY);
		return;
	}

	if (engine != nullptr && engine->Time() < m_footCombat.reactionUntil)
	{
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_iButtons &= ~IN_ATTACK;
		wantToShoot(false);
		setLookAtTask(LOOK_ENEMY);
		return;
	}

	if (!m_footCombat.engaged)
	{
		logger->Log(LogLevel::INFO,
			"Empires gameplay combat=engaged target_index=%d target_userid=%d distance=%.1f weapon=%s weapon_max_range=%.1f movement_continues=1 input=generic_handleWeapons",
			engine != nullptr ? engine->IndexOfEdict(pEnemy) : -1,
			engine != nullptr ? engine->GetPlayerUserId(pEnemy) : -1,
			distanceFrom(pEnemy),
			pWeapon->getWeaponInfo() != nullptr ? pWeapon->getWeaponInfo()->getWeaponName() : "unknown",
			pWeapon->getPrimaryMaxRange());
		m_footCombat.engaged = true;
	}

	if (rcbot_empires_sniper_aim.GetBool() && pWeapon->getWeaponInfo() != nullptr &&
		pWeapon->getWeaponInfo()->isScoped() && !empiresSniperReady(pEnemy, pWeapon))
	{
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_iButtons &= ~IN_ATTACK;
		wantToShoot(false);
		setLookAtTask(LOOK_ENEMY);
		return;
	}

	if (!empiresCombatFireReady(pEnemy, pWeapon))
	{
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_iButtons &= ~IN_ATTACK;
		wantToShoot(false);
		setLookAtTask(LOOK_ENEMY);
		return;
	}

	int fireVerdictInt = static_cast<int>(EmpiresFireLine::FireLineVerdict::CLEAR);
	if (!empiresHasClearFireLine(pEnemy, pWeapon, &fireVerdictInt))
	{
		const EmpiresFireLine::FireLineVerdict verdict =
			static_cast<EmpiresFireLine::FireLineVerdict>(fireVerdictInt);
		if (engine != nullptr && m_footCombat.fireLineBlockedSince < 0.0f)
			m_footCombat.fireLineBlockedSince = engine->Time();
		if (gpGlobals != nullptr && engine != nullptr && gpGlobals->curtime >= m_footCombat.fireLineLogAt)
		{
			m_footCombat.fireLineLogAt = gpGlobals->curtime + 4.0f;
			RCBOT_DIAG("[RCBOT2] fire-hold userid=%d reason=%s dist=%.0f target=%d\n",
				engine->GetPlayerUserId(m_pEdict),
				EmpiresFireLine::VerdictReason(verdict),
				distanceFrom(pEnemy),
				engine->GetPlayerUserId(pEnemy));
		}
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_ATTACK);
		m_iButtons &= ~IN_ATTACK;
		wantToShoot(false);
		setLookAtTask(LOOK_ENEMY);
		return;
	}
	m_footCombat.fireLineBlockedSince = -1.0f;

	wantToShoot(true);
	CBot::handleWeapons();
}

// Human test 26.11.: scout snipers fired every cycle without the scope, fast and inaccurate. Weapon
// scripts (scout_rifle / imp_rifle3): CycleTime 1.28, spread standing 0.08 (+0.04 per shot, max 0.3),
// ducking 0.04 (max 0.1), iron sights (secondary attack = CEmpWeaponBase::ToggleIronSights, state
// m_bInIronSights) halve spread and kick. Like a player: scope in from 700 units, crouch, let the
// aim settle, one shot, wait for kick and spread to come back. Not a perfect shooter: the aim stays
// the normal bot aim; only the timing changes.
bool CBotEmpires::empiresSniperReady(edict_t* pEnemy, CBotWeapon* pWeapon)
{
	if (engine == nullptr || pEnemy == nullptr || pWeapon == nullptr || m_pButtons == nullptr)
		return true;
	const float now = engine->Time();
	const float curTime = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const float dist = distanceFrom(pEnemy);
	const int enemyIndex = engine->IndexOfEdict(pEnemy);
	m_sniper.lastAim = now;
	if (enemyIndex != m_sniper.target)
	{
		m_sniper.target = enemyIndex;
		m_sniper.settleUntil = now + randomFloat(0.6f, 1.1f);
		m_sniper.shots = 0;
		m_sniper.toggleFails = 0;
		m_sniper.toggleAt = 0.0f;
	}

	edict_t* weaponEdict = pWeapon->getWeaponEntity();
	edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const bool weaponActive = weaponEdict != nullptr && !weaponEdict->IsFree() && activeWeapon == weaponEdict;

	bool scoped = false;
	const bool stateKnown = weaponEdict != nullptr && !weaponEdict->IsFree() &&
		readEmpiresEntityBoolProperty(weaponEdict, "m_bInIronSights", scoped);
	bool inReload = false;
	if (weaponEdict != nullptr && !weaponEdict->IsFree())
		readEmpiresEntityBoolProperty(weaponEdict, "m_bInReload", inReload);

	float playerNextAttack = 0.0f;
	if (m_pEdict != nullptr && !m_pEdict->IsFree())
		readEmpiresFloatProperty(m_pEdict, "m_flNextAttack", playerNextAttack);

	float nextSec = 0.0f;
	float nextPri = 0.0f;
	if (weaponEdict != nullptr && !weaponEdict->IsFree())
	{
		readEmpiresWeaponFloatProperty(weaponEdict, "m_flNextSecondaryAttack", nextSec);
		readEmpiresWeaponFloatProperty(weaponEdict, "m_flNextPrimaryAttack", nextPri);
	}

	const bool sprinting = m_sprint.active ||
		(m_iButtons & IN_SPEED) != 0 || m_pButtons->holdingButton(IN_SPEED);

	EmpiresSniperLogic::ScopeInput in;
	in.now = now;
	in.curTime = curTime;
	in.dist = dist;
	in.weaponActive = weaponActive;
	in.stateKnown = stateKnown;
	in.scoped = scoped;
	in.inReload = inReload;
	in.sprinting = sprinting;
	in.playerNextAttack = playerNextAttack;
	in.weaponNextPrimary = nextPri;
	in.weaponNextSecondary = nextSec;
	in.settleUntil = m_sniper.settleUntil;
	in.nextShot = m_sniper.nextShot;
	in.toggleAt = m_sniper.toggleAt;
	in.toggleFailResetAt = m_sniper.toggleFailResetAt;
	in.toggleFails = m_sniper.toggleFails;
	in.toggleExpect = m_sniper.toggleExpect;

	const EmpiresSniperLogic::ScopeDecision decision = EmpiresSniperLogic::EvaluateScope(in);
	m_sniper.toggleFails = decision.nextToggleFails;
	m_sniper.toggleExpect = decision.nextToggleExpect;
	m_sniper.toggleAt = decision.nextToggleAt;
	m_sniper.toggleFailResetAt = decision.nextToggleFailResetAt;

	if (decision.cancelSprint)
	{
		m_sprint.active = false;
		m_pButtons->letGo(IN_SPEED);
		m_iButtons &= ~IN_SPEED;
	}
	if (decision.duck)
		m_pButtons->duck(0.3f);

	switch (decision.action)
	{
		case EmpiresSniperLogic::Action::SelectWeapon:
		{
			const int wIdx = pWeapon->getWeaponIndex() > 0 ? pWeapon->getWeaponIndex() :
				(weaponEdict != nullptr && !weaponEdict->IsFree() ? engine->IndexOfEdict(weaponEdict) : 0);
			if (wIdx > 0)
				selectWeapon(wIdx);
			else if (pWeapon->getWeaponInfo() != nullptr)
				selectWeaponName(pWeapon->getWeaponInfo()->getWeaponName());
			return false;
		}
		case EmpiresSniperLogic::Action::WaitWeaponBusy:
		case EmpiresSniperLogic::Action::WaitScopeSettle:
			return false;
		case EmpiresSniperLogic::Action::TapToggleScope:
			m_pButtons->tap(IN_ATTACK2);
			m_sniper.settleUntil = (std::max)(m_sniper.settleUntil, now + randomFloat(0.5f, 0.8f));
			return false;
		case EmpiresSniperLogic::Action::ReadyToFire:
			break;
	}

	m_sniper.nextShot = now + 1.28f + randomFloat(0.4f, 0.9f);
	m_sniper.toggleAt = 0.0f; // firing un-scopes the bolt-action rifle; next scope-in is a fresh attempt
	++m_sniper.shots;
	if (gpGlobals != nullptr && gpGlobals->curtime >= m_sniper.logAt)
	{
		m_sniper.logAt = gpGlobals->curtime + 5.0f;
		RCBOT_DIAG("[RCBOT2] sniper shot userid=%d target=%d dist=%.0f scoped=%d state_known=%d shots=%d toggle_fails=%d\n",
			engine->GetPlayerUserId(m_pEdict), enemyIndex, dist, scoped ? 1 : 0, stateKnown ? 1 : 0, m_sniper.shots,
			m_sniper.toggleFails);
	}
	return true;
}

// Leave the scope cleanly after the last aimed shot so first-person spectators never see a stuck zoom.
bool CBotEmpires::isEmpiresZoomActive(bool* outWeaponIronSights) const
{
	if (outWeaponIronSights != nullptr)
		*outWeaponIronSights = false;
	if (m_pEdict == nullptr || m_pEdict->IsFree())
		return false;

	bool ironSights = false;
	if (edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
		activeWeapon != nullptr && !activeWeapon->IsFree())
	{
		if (readEmpiresEntityBoolProperty(activeWeapon, "m_bInIronSights", ironSights) && ironSights)
		{
			if (outWeaponIronSights != nullptr)
				*outWeaponIronSights = true;
			return true;
		}
	}

	bool inZoom = false;
	if (readEmpiresBoolProperty(m_pEdict, "m_bInZoom", inZoom) && inZoom)
		return true;

	int fov = 0;
	int defaultFov = 90;
	if (readEmpiresIntProperty(m_pEdict, "m_iDefaultFOV", defaultFov) && defaultFov <= 0)
		defaultFov = 90;
	if (readEmpiresIntProperty(m_pEdict, "m_iFOV", fov) && fov > 0 && fov < defaultFov)
		return true;

	return false;
}

void CBotEmpires::resetEmpiresZoomIfNeeded(const char* reason, const bool forceImmediate)
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr)
		return;

	bool ironSights = false;
	if (!isEmpiresZoomActive(&ironSights))
	{
		m_sniper.lastAim = 0.0f;
		m_sniper.target = -1;
		m_sniper.toggleFails = 0;
		m_sniper.toggleFailResetAt = 0.0f;
		return;
	}

	const float now = engine->Time();
	edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	if (ironSights && m_pButtons != nullptr && activeWeapon != nullptr && !activeWeapon->IsFree())
	{
		float nextSec = 0.0f, nextPri = 0.0f;
		const float curTime = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
		const bool weaponBusy = gpGlobals != nullptr &&
			((readEmpiresWeaponFloatProperty(activeWeapon, "m_flNextSecondaryAttack", nextSec) && curTime < nextSec) ||
			 (readEmpiresWeaponFloatProperty(activeWeapon, "m_flNextPrimaryAttack", nextPri) && curTime < nextPri));
		if (!weaponBusy && now >= m_sniper.zoomResetNextTap)
		{
			m_pButtons->tap(IN_ATTACK2);
			m_sniper.zoomResetNextTap = now + 0.35f;
			m_sniper.toggleAt = now + 0.35f;
		}
	}

	// If forcing reset (e.g. weapon switch via rcbot_empires_select_owned_weapon) or if player FOV/m_bInZoom
	// is stuck zoomed without active weapon iron sights, clear the netprops directly so spectators never stick.
	if (forceImmediate || !ironSights)
	{
		CBaseEntity* base = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
		const ServerClass* sc = m_pEdict->GetNetworkable() != nullptr ? m_pEdict->GetNetworkable()->GetServerClass() : nullptr;
		if (base != nullptr && sc != nullptr)
		{
			bool changed = false;
			unsigned offset = 0;
			if (UTIL_FindSendPropInfo(sc, "m_iFOV", &offset) && offset != 0)
			{
				int* pFov = reinterpret_cast<int*>(reinterpret_cast<char*>(base) + offset);
				int defaultFov = 90;
				readEmpiresIntProperty(m_pEdict, "m_iDefaultFOV", defaultFov);
				if (defaultFov <= 0)
					defaultFov = 90;
				if (*pFov > 0 && *pFov < defaultFov)
				{
					*pFov = 0;
					changed = true;
				}
			}
			offset = 0;
			if (UTIL_FindSendPropInfo(sc, "m_bInZoom", &offset) && offset != 0)
			{
				char* pZoom = reinterpret_cast<char*>(base) + offset;
				if (*pZoom != 0)
				{
					*pZoom = 0;
					changed = true;
				}
			}
			if (changed)
			{
				m_pEdict->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
				RCBOT_DIAG("[RCBOT2] zoom-reset userid=%d reason=%s force=%d\n",
					engine->GetPlayerUserId(m_pEdict), reason != nullptr ? reason : "unknown", forceImmediate ? 1 : 0);
			}
		}
		if (forceImmediate && activeWeapon != nullptr && !activeWeapon->IsFree() &&
			activeWeapon->GetUnknown() != nullptr && activeWeapon->GetNetworkable() != nullptr)
		{
			CBaseEntity* wBase = activeWeapon->GetUnknown()->GetBaseEntity();
			const ServerClass* wSc = activeWeapon->GetNetworkable()->GetServerClass();
			unsigned wOff = 0;
			if (wBase != nullptr && wSc != nullptr && UTIL_FindSendPropInfo(wSc, "m_bInIronSights", &wOff) && wOff != 0)
			{
				char* pIron = reinterpret_cast<char*>(wBase) + wOff;
				if (*pIron != 0)
				{
					*pIron = 0;
					activeWeapon->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
				}
			}
		}
	}
}

void CBotEmpires::onEmpiresWeaponSelect(const char* weaponName) const
{
	(void)weaponName;
	// Drop any active zoom right before rcbot_empires_select_owned_weapon switches weaponselect.
	const_cast<CBotEmpires*>(this)->resetEmpiresZoomIfNeeded("pre-weapon-select", true);
}

void CBotEmpires::tickEmpiresZoomSafety()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		m_pPlayerInfo->IsDead() || engine == nullptr)
		return;

	edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const int curWeaponIndex = activeWeapon != nullptr && !activeWeapon->IsFree() ?
		engine->IndexOfEdict(activeWeapon) : -1;
	if (m_sniper.lastWeaponIndex >= 0 && curWeaponIndex != m_sniper.lastWeaponIndex)
	{
		m_sniper.lastWeaponIndex = curWeaponIndex;
		resetEmpiresZoomIfNeeded("post-weapon-switch", true);
		return;
	}
	m_sniper.lastWeaponIndex = curWeaponIndex;

	if (!isEmpiresZoomActive())
		return;

	const CBotWeapon* curBotWeapon = getCurrentWeapon();
	const bool isScopedWeapon = curBotWeapon != nullptr && curBotWeapon->getWeaponInfo() != nullptr &&
		curBotWeapon->getWeaponInfo()->isScoped();
	if (!isScopedWeapon)
	{
		resetEmpiresZoomIfNeeded("non-scoped-weapon", true);
		return;
	}

	const bool nonCombatTask = m_buildAssign.stage != 0 || m_revive.target != 0 || m_deploy.stage != 0 ||
		m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_ammoCrate.stage != 0 ||
		m_useBuild.target != 0 || commanderDutyBlocksSideTasks() || empiresVehicleOwnsBot() ||
		m_iLookTask == LOOK_BUILD;
	const bool lookIsWaypoint =
		m_iLookTask == LOOK_WAYPOINT || m_iLookTask == LOOK_WAYPOINT_NEXT_ONLY;
	edict_t* enemy = m_pEnemy.get();
	const bool seeEnemy = enemy != nullptr && !enemy->IsFree() && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	const float enemyDist = seeEnemy ? distanceFrom(enemy) : 0.0f;
	if (EmpiresSniperLogic::ShouldSafetyUnscope(
			nonCombatTask, lookIsWaypoint, seeEnemy, enemyDist, engine->Time(), m_sniper.lastAim))
	{
		const char* why = nonCombatTask ? "walk-or-build-task" :
			(!seeEnemy ? "lost-target" : (enemyDist < EmpiresSniperLogic::kScopeKeepDist ? "below-min-dist" : "walk-or-build-task"));
		resetEmpiresZoomIfNeeded(why, false);
	}
}

void CBotEmpires::relaxEmpiresSniperScope()
{
	if (engine == nullptr || m_pButtons == nullptr)
		return;
	if (m_sniper.lastAim > 0.0f && engine->Time() - m_sniper.lastAim < 1.5f)
		return;
	resetEmpiresZoomIfNeeded("relax", false);
}

bool CBotEmpires::isEmpiresScoutBinocularActionActive() const
{
	return m_scoutBino.state !=
		EmpiresScoutBinocularActionState::IDLE &&
		m_scoutBino.state !=
		EmpiresScoutBinocularActionState::COMPLETE &&
		m_scoutBino.state !=
		EmpiresScoutBinocularActionState::FAILED;
}

void CBotEmpires::failEmpiresScoutBinocularAction(const char* reason)
{
	if (!isEmpiresScoutBinocularActionActive())
		return;

	if (m_pButtons != nullptr)
	{
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->letGo(IN_ATTACK2);
		m_pButtons->letGo(IN_USE);
		m_pButtons->letGo(IN_FORWARD);
		m_pButtons->letGo(IN_BACK);
		m_pButtons->letGo(IN_MOVELEFT);
		m_pButtons->letGo(IN_MOVERIGHT);
	}
	m_iButtons = 0;
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	setLookAtTask(LOOK_NONE);
	if (logger != nullptr)
	{
		logger->Log(LogLevel::WARN,
			"Empires scout binocular action=result=FAIL index=%d userid=%d target_index=%d target_userid=%d frames=%d reason=%s",
			engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1,
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			m_scoutBino.targetIndex,
			m_scoutBino.targetUserId,
			m_scoutBino.frames,
			reason != nullptr ? reason : "unspecified");
	}
	m_scoutBino.state =
		EmpiresScoutBinocularActionState::FAILED;
}

void CBotEmpires::handleEmpiresScoutBinocularAction()
{
	if (!isEmpiresScoutBinocularActionActive())
		return;

	if (engine == nullptr || gpGlobals == nullptr || m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		m_pController == nullptr || m_pButtons == nullptr)
	{
		failEmpiresScoutBinocularAction("runtime-prerequisite-invalid");
		return;
	}

	++m_scoutBino.frames;
	const float now = gpGlobals->curtime;
	const int index = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (index != m_scoutBino.expectedIndex ||
		userId != m_scoutBino.expectedUserId ||
		m_pEdict != m_scoutBino.expectedEdict)
	{
		failEmpiresScoutBinocularAction("client-identity-changed");
		return;
	}

	edict_t* pTarget = const_cast<edict_t*>(
		m_scoutBino.targetEdict);
	const bool targetBuilding = m_scoutBino.targetBuilding;
	IPlayerInfo* pTargetInfo = !targetBuilding && pTarget != nullptr &&
		playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(pTarget) : nullptr;
	if (m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0 ||
		(m_pPlayerInfo->GetTeamIndex() != EMP_TEAM_NF &&
		 m_pPlayerInfo->GetTeamIndex() != EMP_TEAM_BE))
	{
		failEmpiresScoutBinocularAction("scout-no-longer-alive-or-team-changed");
		return;
	}
	const char* targetClassName = pTarget != nullptr && !pTarget->IsFree() ?
		pTarget->GetClassName() : nullptr;
	int targetTeam = -1;
	const bool targetTeamKnown = pTarget != nullptr &&
		readEmpiresEntityIntProperty(pTarget, "m_iTeamNum", targetTeam);
	const bool targetIdentityValid = targetBuilding ?
		(pTarget != nullptr && !pTarget->IsFree() && targetClassName != nullptr &&
		 std::strncmp(targetClassName, "emp_building_", 13) == 0 &&
		 targetTeamKnown && targetTeam == m_scoutBino.targetTeam) :
		(pTarget != nullptr && !pTarget->IsFree() && pTargetInfo != nullptr &&
		 pTargetInfo->IsConnected() && !pTargetInfo->IsDead() &&
		 pTargetInfo->GetHealth() > 0 &&
		 pTargetInfo->GetUserID() == m_scoutBino.targetUserId);
	if (!targetIdentityValid || engine->IndexOfEdict(pTarget) !=
		m_scoutBino.targetIndex)
	{
		failEmpiresScoutBinocularAction("target-identity-or-alive-state-invalid");
		return;
	}

	const char* expectedClassName = empiresBinocularClassName(
		m_pPlayerInfo->GetTeamIndex());
	const edict_t* pCurrentWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const bool binocularsActive = pCurrentWeapon != nullptr &&
		!pCurrentWeapon->IsFree() && pCurrentWeapon->GetClassName() != nullptr &&
		expectedClassName != nullptr &&
		std::strcmp(pCurrentWeapon->GetClassName(), expectedClassName) == 0;

	// The debug action owns no movement or unrelated buttons.  The view is
	// still driven through the normal LOOK_EDICT/doLook path below.
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	m_iButtons &= ~(IN_ATTACK | IN_ATTACK2 | IN_RELOAD | IN_FORWARD | IN_BACK |
		IN_MOVELEFT | IN_MOVERIGHT | IN_JUMP | IN_USE | IN_SPEED | IN_WALK);

	if (m_scoutBino.state ==
		EmpiresScoutBinocularActionState::WAITING_FOR_ACTIVE)
	{
		if (!binocularsActive)
		{
			selectWeaponName(expectedClassName);
			if (now >= m_scoutBino.deadline)
				failEmpiresScoutBinocularAction("binocular-selection-timeout");
			return;
		}

		m_scoutBino.weapon = pCurrentWeapon;
		m_scoutBino.state =
			EmpiresScoutBinocularActionState::AIMING;
		m_scoutBino.aimUntil = now + 0.50f;
		if (logger != nullptr)
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=selected index=%d userid=%d target_index=%d target_userid=%d active_weapon=%s weapon_index=%d aim_path=normal_LOOK_EDICT",
				index, userId, m_scoutBino.targetIndex,
				m_scoutBino.targetUserId,
				pCurrentWeapon->GetClassName(),
				engine->IndexOfEdict(const_cast<edict_t*>(pCurrentWeapon)));
		return;
	}

	if (!binocularsActive)
	{
		failEmpiresScoutBinocularAction("binoculars-no-longer-active");
		return;
	}

	lookAtEdict(pTarget);
	setLookAtTask(LOOK_EDICT);

	if (!m_scoutBino.propertyBaselineLogged)
	{
		bool spotted = false;
		const bool spottedKnown = readEmpiresEntityBoolProperty(
			pTarget, "m_bSpotted", spotted);
		int spotter = -1;
		const bool spotterKnown = readEmpiresWeaponHandleProperty(
			pTarget, "m_hSpotter", spotter);
		int visibilityState = -1;
		const bool visibilityKnown = readEmpiresEntityIntProperty(
			pTarget, "m_VisibilityState", visibilityState);
		m_scoutBino.baselineSpottedKnown = spottedKnown;
		m_scoutBino.baselineSpotted = spotted;
		m_scoutBino.baselineSpotterKnown = spotterKnown;
		m_scoutBino.baselineSpotter = spotter;
		m_scoutBino.baselineVisibilityKnown = visibilityKnown;
		m_scoutBino.baselineVisibilityState = visibilityState;
		m_scoutBino.propertyBaselineLogged = true;
		if (logger != nullptr)
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=spot-state-baseline target_index=%d target_userid=%d target_building=%d target_class=%s target_team=%d m_bSpotted_known=%d m_bSpotted=%d m_hSpotter_known=%d m_hSpotter=%d m_VisibilityState_known=%d m_VisibilityState=%d observation=dynamic-only",
				m_scoutBino.targetIndex,
				m_scoutBino.targetUserId,
				targetBuilding ? 1 : 0,
				targetClassName != nullptr ? targetClassName : "<none>",
				targetTeam,
				spottedKnown ? 1 : 0, spotted ? 1 : 0,
				spotterKnown ? 1 : 0, spotter,
				visibilityKnown ? 1 : 0, visibilityState);
	}

	if (m_scoutBino.state ==
		EmpiresScoutBinocularActionState::AIMING)
	{
		if (now < m_scoutBino.aimUntil)
			return;

		if (logger != nullptr)
		{
			const bool geometryVisible = CBotGlobals::isVisible(
				m_pEdict, getEyePosition(), pTarget);
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=ready index=%d userid=%d target_index=%d target_userid=%d curtime=%.3f geometry_visible=%d view_angles=(%.2f %.2f %.2f)",
				index, userId, m_scoutBino.targetIndex,
				m_scoutBino.targetUserId, now,
				geometryVisible ? 1 : 0, m_vViewAngles.x, m_vViewAngles.y,
				m_vViewAngles.z);
		}
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->tap(IN_ATTACK);
		m_scoutBino.state =
			EmpiresScoutBinocularActionState::ATTACK_SUBMITTED;
		m_scoutBino.deadline = now + 3.0f;
		return;
	}

	if (m_scoutBino.state ==
		EmpiresScoutBinocularActionState::ATTACK_SUBMITTED)
	{
		m_iButtons &= ~IN_ATTACK;
		m_pButtons->letGo(IN_ATTACK);
		m_scoutBino.state =
			EmpiresScoutBinocularActionState::OBSERVING_RESULT;
		if (logger != nullptr)
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=attack-release index=%d userid=%d target_index=%d target_userid=%d curtime=%.3f",
				index, userId, m_scoutBino.targetIndex,
				m_scoutBino.targetUserId, now);
		return;
	}

	if (m_scoutBino.state ==
		EmpiresScoutBinocularActionState::OBSERVING_RESULT)
	{
		bool spotted = false;
		const bool spottedKnown = readEmpiresEntityBoolProperty(
			pTarget, "m_bSpotted", spotted);
		int spotter = -1;
		const bool spotterKnown = readEmpiresWeaponHandleProperty(
			pTarget, "m_hSpotter", spotter);
		const bool spottedTransition = spottedKnown && spotted &&
			(!m_scoutBino.baselineSpottedKnown ||
				!m_scoutBino.baselineSpotted);
		const bool spotterTransition = spotterKnown && spotter >= 0 &&
			(!m_scoutBino.baselineSpotterKnown ||
				m_scoutBino.baselineSpotter != spotter);
		int visibilityState = -1;
		const bool visibilityKnown = readEmpiresEntityIntProperty(
			pTarget, "m_VisibilityState", visibilityState);
		const bool visibilityTransition = visibilityKnown &&
			m_scoutBino.baselineVisibilityKnown &&
			visibilityState != m_scoutBino.baselineVisibilityState;
		if ((visibilityTransition || spottedTransition || spotterTransition) &&
			!m_scoutBino.spotTransitionLogged)
		{
			m_scoutBino.spotTransitionLogged = true;
			if (logger != nullptr)
				logger->Log(LogLevel::INFO,
					"Empires scout binocular action=result=PASS target_index=%d target_userid=%d target_building=%d target_class=%s target_team=%d spot_transition=1 transition_source=%s m_bSpotted_known=%d m_bSpotted=%d m_hSpotter_known=%d m_hSpotter=%d m_VisibilityState_known=%d m_VisibilityState_baseline=%d m_VisibilityState=%d",
					m_scoutBino.targetIndex,
					m_scoutBino.targetUserId,
					targetBuilding ? 1 : 0,
					targetClassName != nullptr ? targetClassName : "<none>",
					targetTeam,
					visibilityTransition ? "m_VisibilityState" :
						(spottedTransition ? "m_bSpotted" : "m_hSpotter"),
					spottedKnown ? 1 : 0, spotted ? 1 : 0,
					spotterKnown ? 1 : 0, spotter,
					visibilityKnown ? 1 : 0,
					m_scoutBino.baselineVisibilityState,
					visibilityState);
			m_iButtons = 0;
			m_fForwardSpeed = 0.0f;
			m_fSideSpeed = 0.0f;
			m_fUpSpeed = 0.0f;
			m_pButtons->letGo(IN_ATTACK);
			m_scoutBino.state =
				EmpiresScoutBinocularActionState::COMPLETE;
			return;
		}

		// One frame of IN_ATTACK can land while the freshly drawn binoculars are still locked
		// (next-attack time after deploy); tap again every 0.3 s until the spot shows or the
		// deadline passes.
		if (now - m_scoutBino.aimUntil >= 0.3f)
		{
			m_scoutBino.aimUntil = now;
			m_pButtons->letGo(IN_ATTACK);
			m_pButtons->tap(IN_ATTACK);
		}
		if (now >= m_scoutBino.deadline)
		{
			failEmpiresScoutBinocularAction(
				(m_scoutBino.baselineSpottedKnown ||
				 m_scoutBino.baselineSpotterKnown ||
				 m_scoutBino.baselineVisibilityKnown) ?
				"no-dynamic-spot-transition" :
				"input-processed-effect-unknown-no-public-property");
		}
	}
}

bool CBotEmpires::readEmpiresEntityIntProperty(const edict_t* pEdict,
	const char* propertyName, int& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadEntityInt(pEdict, propertyName, value);
	value = 0;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass != nullptr && pClass->m_pTable != nullptr)
	{
		SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
		unsigned offset = 0;
		if (pProp != nullptr && pProp->GetType() == DPT_Int &&
			pProp->GetNumElements() == 1 &&
			UTIL_FindSendPropInfo(pClass, propertyName, &offset) && offset != 0)
		{
			CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
				propertyName, 0);
			propertyValue.findOffset();
			int* pValue = propertyValue.getIntPointer(pCurrentEdict);
			if (pValue != nullptr)
			{
				value = *pValue;
				return true;
			}
		}
	}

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

bool CBotEmpires::readEmpiresEntityBoolProperty(const edict_t* pEdict,
	const char* propertyName, bool& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadEntityBool(pEdict, propertyName, value);
	value = false;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass != nullptr && pClass->m_pTable != nullptr)
	{
		SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
		unsigned offset = 0;
		if (pProp != nullptr && pProp->GetType() == DPT_Int &&
			pProp->GetNumElements() == 1 &&
			UTIL_FindSendPropInfo(pClass, propertyName, &offset) && offset != 0)
		{
			CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
				propertyName, 0);
			propertyValue.findOffset();
			bool* pValue = propertyValue.getBoolPointer(pCurrentEdict);
			if (pValue != nullptr)
			{
				value = *pValue;
				return true;
			}
		}
	}

	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	value = *reinterpret_cast<bool*>(reinterpret_cast<char*>(pEntity) + offset);
	return true;
}

bool CBotEmpires::writeEmpiresEntityIntProperty(const edict_t* pEdict,
	const char* propertyName, const int value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::WriteEntityInt(pEdict, propertyName, value);
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass != nullptr && pClass->m_pTable != nullptr)
	{
		SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
		unsigned offset = 0;
		if (pProp != nullptr && pProp->GetType() == DPT_Int &&
			pProp->GetNumElements() == 1 &&
			UTIL_FindSendPropInfo(pClass, propertyName, &offset) && offset != 0)
		{
			CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
				propertyName, 0);
			propertyValue.findOffset();
			int* pValue = propertyValue.getIntPointer(pCurrentEdict);
			if (pValue != nullptr)
			{
				*pValue = value;
				return true;
			}
		}
	}

	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	*reinterpret_cast<int*>(reinterpret_cast<char*>(pEntity) + offset) = value;
	return true;
}


void CBotEmpires::killed(edict_t* pVictim, char* weapon)
{
	CBot::killed(pVictim, weapon);
	if (EmpiresAnalysis::IsActive())
		EmpiresAnalysis::RecordBotEvent(this, "KILL", pVictim, weapon);
}

void EmpiresWallWalkTick(CBotEmpires* bot); // bot_empires_deployables.cpp

void CBotEmpires::requestEmpiresClassSwitch(int classId, int field, int quota, int players)
{
	if (engine == nullptr || m_pEdict == nullptr)
		return;
	const int from = m_iDesiredClass;
	m_classSwitch.pendingClass = classId;
	m_classSwitch.pending = true;
	const bool dead = m_pPlayerInfo != nullptr && (m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0);
	RCBOT_DIAG("[RCBOT2] class-switch request userid=%d team=%d from=%d to=%d field=%d quota=%d players=%d dead=%d\n",
		engine->GetPlayerUserId(m_pEdict), getTeam(), from, classId, field, quota, players, dead ? 1 : 0);
	if (dead)
		sendEmpiresClassSwitch();
}

// The join path's verified command order (changeclass, clear old class skills, then the four loadout
// commands); sent while dead so the class applies at the next spawn. CEmpPlayer::ChangeEquipment
// calls ValidateLoadout(true) (0x65a5f0), which rejects the whole class switch and reverts
// m_iDesiredClass when wanted skills (+0x1200..+0x120c) still hold skills of the previous class
// (coast 20261128-154057: 4 bots rejected, trapped alive in normal spawn).
void CBotEmpires::sendEmpiresClassSwitch()
{
	if (!m_classSwitch.pending || helpers == nullptr || engine == nullptr || m_pEdict == nullptr)
		return;
	m_classSwitch.pending = false;
	m_classSwitch.respawn = true;
	if (m_classSwitch.pendingClass >= EMP_CLASS_SCOUT && m_classSwitch.pendingClass <= EMP_CLASS_ENGINEER)
		m_iDesiredClass = m_classSwitch.pendingClass;
	m_classSwitch.pendingClass = -1;
	const int team = getTeam();
	char command[40];
	snprintf(command, sizeof(command), "changeclass %d\n", m_iDesiredClass);
	helpers->ClientCommand(m_pEdict, command);
	for (int slot = 1; slot <= 4; ++slot)
	{
		snprintf(command, sizeof(command), "changeskill %d 0\n", slot);
		helpers->ClientCommand(m_pEdict, command);
		m_skills.sent[slot - 1] = 0;
	}
	m_skills.check = 0.0f;
	const EmpiresLoadoutSpec* loadout =
		findEmpiresNormalLoadout(team, m_iDesiredClass, (std::max)(0, engine->IndexOfEdict(m_pEdict) - 1));
	if (loadout != nullptr)
	{
		snprintf(command, sizeof(command), "changesidearm %d\n", loadout->sidearm);
		helpers->ClientCommand(m_pEdict, command);
		snprintf(command, sizeof(command), "changeprimary %d\n", loadout->primary);
		helpers->ClientCommand(m_pEdict, command);
		snprintf(command, sizeof(command), "changegrenade %d\n", loadout->grenade);
		helpers->ClientCommand(m_pEdict, command);
		snprintf(command, sizeof(command), "changeequipment %d\n", loadout->equipment);
		helpers->ClientCommand(m_pEdict, command);
	}
	RCBOT_DIAG("[RCBOT2] class-switch sent userid=%d team=%d class=%d loadout=%d\n", engine->GetPlayerUserId(m_pEdict),
		team, m_iDesiredClass, loadout != nullptr ? 1 : 0);
}

void CBotEmpires::died(edict_t* pKiller, const char* pszWeapon)
{
	m_engRepairAction.barracks = nullptr;
	m_engRepairAction.barracksScanAt = 0.0f;
	m_engRepairAction.barracksHoldUntil = 0.0f;
	m_classSwitch.respawn = false;
	sendEmpiresClassSwitch();
	// Cover outcome for the hurt-cover A/B (rcbot_empires_threat_map): died while still in cover.
	if (m_hurtCover.coverScheduleActive && engine != nullptr && m_pEdict != nullptr)
		RCBOT_DIAG("[RCBOT2] cover end userid=%d result=died\n", engine->GetPlayerUserId(m_pEdict));
	// Hot zones (TODO 8.1): only real kills on foot; kill-spawn / void suicides are the bot's own "kill".
	if (engine != nullptr && m_pEdict != nullptr)
	{
		const int client = engine->IndexOfEdict(m_pEdict);
		const bool testKill = EmpiresTestKillZoneTake(client);
		const bool realKill = pKiller != nullptr && pKiller != m_pEdict && engine->IndexOfEdict(pKiller) > 0;
		if ((testKill || realKill) && EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
		{
			const Vector at = getOrigin();
			EmpiresTeamDirectorRecordDeath(getTeam(), at.x, at.y, at.z, engine->GetPlayerUserId(m_pEdict),
				testKill ? "test-zone" : (pszWeapon != nullptr ? pszWeapon : "?"));
		}
		else if (realKill && m_vehicle.stage == EmpiresVehicleStage::DRIVING &&
			!m_vehicle.commanderCV && m_vehicle.vehicleIndex > 0)
		{
			const Vector at = m_vehicle.lastSampleTime > 0.0f ? m_vehicle.lastVehicleOrigin : getOrigin();
			EmpiresTeamDirectorRecordVehicleLoss(getTeam(), at.x, at.y, at.z, m_vehicle.vehicleIndex,
				pszWeapon != nullptr ? pszWeapon : "?");
		}
	}
	if (engine != nullptr && m_pEdict != nullptr)
		EmpiresLawlietOnBotReset(engine->IndexOfEdict(m_pEdict));
	if (m_doorButton.button >= 0 && engine != nullptr && m_pEdict != nullptr)
	{
		EmpiresReleaseDoorButtonClaim(engine->GetPlayerUserId(m_pEdict));
		m_doorButton.button = -1;
		m_doorButton.moving = false;
	}
	if (m_heal.target != 0)
		endEmpiresHeal("died", 0.0f);
	if (m_useBuild.target != 0)
		endEmpiresUseBuild("died", 0.0f);
	endEmpiresSkirmish("died");
	endEmpiresJoinFight("died");
	endEmpiresShaken("died");
	m_shaken.until = 0.0f;
	abortEmpiresAmmoCrate("died");
	m_turretAttack.rocketUntil = 0.0f;
	m_turretAttack.rocketApproach = false;
	m_turretAttack.rocketIsThreat = false;
	m_rpg = EmpiresRpgState();
	m_buildingAttack.next = 0.0f;
	m_buildingAttack.target = nullptr;
	m_buildingAttack.mode = 0;
	m_buildingAttack.until = 0.0f;
	m_buildingAttack.readyAt = 0.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_seismic.active = false;
	m_seismic.running = false;
	m_seismic.holdUntil = 0.0f;
	m_seismic.burstTarget = 0;
	m_seismic.burstThrows = 0;
	m_seismic.skipUntil = 0.0f;
	m_seismic.trackProjectile = 0;
	m_seismic.trackStart = 0.0f;
	m_seismic.trackResultAt = 0.0f;
	m_buildingAttack.thrown = false;
	m_voidWatch.nextCheck = 0.0f;
	m_voidWatch.since = -1.0f;
	m_voidWatch.killed = false;
	m_hurtCover.lastHealth = 0;
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "died", 0.0f);
	m_navGoal.holdUntil = 0.0f;
	m_navGoal.resumeEntity = -1;
	m_navGoal.resumeType = -1;
	m_navGoal.resumeUntil = 0.0f;

	// The debug mine-trigger fixture positions the expected opposing bot on
	// the deployed mine.  Empires can apply the blast to the target and the
	// placer in the same simulation step, so the placer may die before its
	// next Think() can observe the removed projectile.  Record only this
	// identity-checked natural death; no damage, entity state or kill result is
	// injected by the fixture.
	const bool mineDeathWeapon = pszWeapon != nullptr &&
		std::strstr(pszWeapon, "mine") != nullptr;
	if (mineDeathWeapon && pKiller != nullptr && m_pEdict != nullptr &&
		engine != nullptr && pKiller != m_pEdict)
	{
		CBot* pKillerBase = CBots::getBotPointer(pKiller);
		CBotEmpires* pMinePlacer = pKillerBase != nullptr &&
			pKillerBase != this ? static_cast<CBotEmpires*>(pKillerBase) : nullptr;
		const bool expectedTargetDeath = pMinePlacer != nullptr &&
			pMinePlacer->m_mine.state ==
				EmpiresMineActionState::OBSERVING_TRIGGER &&
			pMinePlacer->m_mine.triggerMode &&
			pMinePlacer->m_mine.triggerTargetEdict == m_pEdict &&
			pMinePlacer->m_mine.expectedEdict == pKiller &&
			engine->IndexOfEdict(m_pEdict) ==
				pMinePlacer->m_mine.triggerTargetIndex &&
			engine->GetPlayerUserId(m_pEdict) ==
				pMinePlacer->m_mine.triggerTargetUserId;
		if (expectedTargetDeath)
		{
			pMinePlacer->m_mine.triggerNaturalDeathLogged = true;
			if (!pMinePlacer->m_mine.triggerImpactLogged)
			{
				pMinePlacer->m_mine.triggerImpactLogged = true;
				int healthAfter = -1;
				if (playerinfomanager != nullptr)
				{
					IPlayerInfo* pVictimInfo =
						playerinfomanager->GetPlayerInfo(m_pEdict);
					if (pVictimInfo != nullptr)
						healthAfter = pVictimInfo->GetHealth();
				}
				pMinePlacer->m_mine.triggerTargetHealthAfter = healthAfter;
				if (logger != nullptr)
					logger->Log(LogLevel::INFO,
						"Empires mine trigger=target-affected index=%d userid=%d target_index=%d target_userid=%d health_before=%d health_after=%d target_dead=1 reason=death-callback",
						engine->IndexOfEdict(pMinePlacer->m_pEdict),
						engine->GetPlayerUserId(pMinePlacer->m_pEdict),
						pMinePlacer->m_mine.triggerTargetIndex,
						pMinePlacer->m_mine.triggerTargetUserId,
						pMinePlacer->m_mine.triggerTargetHealthBefore,
						healthAfter);
			}
		}
	}

	if (isEmpiresEngineerRepairActionActive())
		failEmpiresEngineerRepairAction("bot-died-before-action-complete");

	if (isEmpiresEngineerResupplyActionActive())
		failEmpiresEngineerResupplyAction("bot-died-before-action-complete");

	if (isEmpiresMortarActionActive())
		failEmpiresMortarAction("bot-died-before-action-complete");

	if (isEmpiresScoutBinocularActionActive())
		failEmpiresScoutBinocularAction("bot-died-before-action-complete");

	const bool keepMineTriggerObservation = isEmpiresMineActionActive() &&
		m_mine.triggerMode &&
		m_mine.triggerNaturalDeathLogged;
	if (isEmpiresMineActionActive() && !keepMineTriggerObservation)
		failEmpiresMineAction("bot-died-before-action-complete");

	if (m_commanderMove.routeIssued || m_commanderMove.testActive)
		clearEmpiresCommanderMoveState("bot-died");
	if (m_squad.goalTaskIssued)
	{
		EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
			"reason=bot-died;shared-goal-retained-for-survivors");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=recovery reason=bot-died owner_userid=%d generation=%d shared_goal_retained=1",
			engine != nullptr && m_pEdict != nullptr ?
				engine->GetPlayerUserId(m_pEdict) : -1,
			m_squad.goalGeneration);
	}
	resetEmpiresSquadGoalState();
	endEmpiresRecoveryEpisode("DEATH");
	m_commanderEntry.stage = 0;
	m_commanderBuild.stage = 0; // the seat choice waits for the resumed build-assign
	// Clear transient engineer side-modes on death so stale deploy/turret/crate/heal/revive
	// state never survives across respawn and collides with a resumed build-assign.
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::NONE, "died");
	if (m_buildAssign.stage > 0)
	{
		m_buildAssign.stage = 1; // resumes from the walk after respawn
		m_buildAssign.cover.reset();
		RCBOT_DIAG("[RCBOT2] build-assign event=died resuming-after-respawn\n");
	}
	CBot::died(pKiller, pszWeapon);
	if (EmpiresAnalysis::IsActive())
		EmpiresAnalysis::RecordBotEvent(this, "BOT_DEATH", pKiller, pszWeapon);
	if (m_pButtons != nullptr)
		m_pButtons->letGo(IN_ATTACK);
	m_iButtons &= ~IN_ATTACK;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;
	m_footCombat.engaged = false;
	m_footCombat.fireLineTarget = nullptr;
	m_footCombat.fireLineCheckedAt = -1.0f;
	m_footCombat.fireLineMask = 0u;
	m_footCombat.fireLineVerdict = 0;
	m_footCombat.fireLineBlockedSince = -1.0f;
	m_footCombat.fireLineLogAt = 0.0f;
	m_hurtCover.meshCoverUntil = 0;
	m_hurtCover.coverScheduleActive = false;
	m_capture.approachIssued = false;
	m_capture.holdIssued = false;
	m_engSupport.taskIssued = false;
	m_engSupport.nearby = false;
	m_engSupport.resupplyTaskIssued = false;
	m_capture.approachPoint = -1;
	m_capture.routeWaypoint = -1;
	m_capture.approachRetries = 0;
	m_capture.routeAttemptGeneration = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
	m_capture.rejectedPoint = -1;
	m_engSupport.buildingIndex = -1;
	m_engSupport.waypoint = -1;
	m_engSupport.rejectedBuildingIndex = -1;
	m_engSupport.rejectedWaypoint = -1;
	m_engSupport.resupplyWaypoint = -1;
	m_capture.approachOrigin = vec3_origin;
	m_capture.approachStartOrigin = vec3_origin;
	m_engSupport.waypointOrigin = vec3_origin;
	m_engSupport.resupplyWaypointOrigin = vec3_origin;
	m_capture.nextApproachTime = 0.0f;
	m_capture.nextApproachProgressLogTime = 0.0f;
	m_capture.holdDeadline = 0.0f;
	m_capture.rejectedUntil = 0.0f;
	m_engSupport.nextTime = 0.0f;
	m_engSupport.unbuiltAssistNext = 0.0f;
	m_engSupport.rejectedUntil = 0.0f;
	m_engSupport.nextResupplyTime = 0.0f;
	m_mine.nextLastKnownTime = 0.0f;
	m_mortar.nextVisibleTime = 0.0f;
	m_footCombat.reactionUntil = 0.0f;
	m_footCombat.lastEnemyReported = false;
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.relevanceIgnoreLogTime = 0.0f;
	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		m_pNavigator->clear();

	// A player_death during the initial team/class/spawn sequence is not a
	// respawn of an already-running bot. Only mark a normal, spawned bot for
	// the repeatable normal respawn preparation path.
	if (m_normalStart.spawnState != EmpiresNormalSpawnState::COMPLETE ||
		m_normalStart.deathEventPending)
		return;

	m_normalStart.deathEventPending = true;
	m_revive.deathTime = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	logger->Log(LogLevel::INFO,
		"Empires normal lifecycle=death-event-pending index=%d userid=%d",
		engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1,
		engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1);
}

void CBotEmpires::prepareEmpiresEnemyLosFixture()
{
	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		static_cast<CWaypointNavigator*>(m_pNavigator)->clear();

	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	m_iButtons = 0;
	stopMoving();

	// The fixture owns the actor's temporary placement. Clear movement/task
	// bookkeeping that could overwrite that placement while leaving enemy
	// handles and last-known-enemy fields untouched.
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_hurtCover.meshCoverUntil = 0;
	m_hurtCover.coverScheduleActive = false;
	m_capture.approachIssued = false;
	m_capture.holdIssued = false;
	m_capture.approachPoint = -1;
	m_capture.routeWaypoint = -1;
	m_capture.approachRetries = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
	m_capture.rejectedPoint = -1;
	m_capture.approachOrigin = vec3_origin;
	m_capture.approachStartOrigin = vec3_origin;
	m_capture.nextApproachTime = 0.0f;
	m_capture.nextApproachProgressLogTime = 0.0f;
	m_capture.holdDeadline = 0.0f;
	m_capture.rejectedUntil = 0.0f;
}

static_assert(EmpiresActionButtons::kAttack    == IN_ATTACK,    "IN_ATTACK mismatch");
static_assert(EmpiresActionButtons::kJump      == IN_JUMP,      "IN_JUMP mismatch");
static_assert(EmpiresActionButtons::kDuck      == IN_DUCK,      "IN_DUCK mismatch");
static_assert(EmpiresActionButtons::kForward   == IN_FORWARD,   "IN_FORWARD mismatch");
static_assert(EmpiresActionButtons::kBack      == IN_BACK,      "IN_BACK mismatch");
static_assert(EmpiresActionButtons::kUse       == IN_USE,       "IN_USE mismatch");
static_assert(EmpiresActionButtons::kMoveLeft  == IN_MOVELEFT,  "IN_MOVELEFT mismatch");
static_assert(EmpiresActionButtons::kMoveRight == IN_MOVERIGHT, "IN_MOVERIGHT mismatch");
static_assert(EmpiresActionButtons::kAttack2   == IN_ATTACK2,   "IN_ATTACK2 mismatch");
static_assert(EmpiresActionButtons::kReload    == IN_RELOAD,    "IN_RELOAD mismatch");
static_assert(EmpiresActionButtons::kSpeed     == IN_SPEED,     "IN_SPEED mismatch");
static_assert(EmpiresActionButtons::kWalk      == IN_WALK,      "IN_WALK mismatch");
static_assert(EmpiresActionButtons::kZoom      == IN_ZOOM,      "IN_ZOOM mismatch");

EmpiresActionArbitration::StateSnapshot CBotEmpires::captureEmpiresActionOwnerSnapshot()
{
	EmpiresActionArbitration::StateSnapshot s;
	s.alive = m_pEdict != nullptr && !m_pEdict->IsFree() && m_pPlayerInfo != nullptr && !m_pPlayerInfo->IsDead();
	s.pregameFreeze = EmpiresIsPreGameCountdown();
	s.onLadder = s.alive && CClassInterface::isMoveType(m_pEdict, MOVETYPE_LADDER);
	s.inVehicle = s.alive && (m_pPlayerInfo->IsInAVehicle() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0);
	s.enemyVisible = s.alive && m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	s.combatEngaged = m_footCombat.engaged;
	s.orderMoveFireEnabled = rcbot_empires_order_move_fire.GetBool();

	s.vehicleOwnsBot = empiresVehicleOwnsBot();
	s.vehicleCommanderCV = m_vehicle.commanderCV;
	s.vehicleWalking = m_vehicle.stage == EmpiresVehicleStage::GOTO_FACTORY ||
		m_vehicle.stage == EmpiresVehicleStage::APPROACH ||
		m_vehicle.stage == EmpiresVehicleStage::WAIT_SPAWN;
	s.vehicleRepairAssist = m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST;
	s.commanderEntryStage = m_commanderEntry.stage;
	s.lawlietActive = lawlietBlocksWeapons();

	s.barracksRepairActive = m_engRepairAction.barracks.get() != nullptr;
	s.buildAssignStage = m_buildAssign.stage;
	s.buildAssignCoverSprint = (m_buildAssign.stage == 1 && m_buildAssign.cover.sprintingToShelter);
	s.engineerRepairActionActive = isEmpiresEngineerRepairActionActive();
	s.deployStage = m_deploy.stage;
	s.deployWallChainActive = (m_deploy.stage == 1 && m_deploy.item == 6 && !m_deploy.firstPoint && m_deploy.segment > 0);
	s.engineerBuildActionActive = isEmpiresEngineerBuildActionActive();
	s.ammoCrateStage = m_ammoCrate.stage;
	s.engineerResupplyActionActive = isEmpiresEngineerResupplyActionActive();
	s.reviveActive = m_revive.target != 0;
	s.reviveKitWork = m_revive.target != 0 && m_revive.kitWork;
	s.healActive = m_heal.target != 0;
	s.healAttacking = m_heal.attacking;
	s.wreckClearAttacking = m_wreckClear.attacking;
	s.deconstructAttacking = m_wallDeconstruct.attacking;
	s.turretRefineryActive = m_turretBuild.refinery != 0 || m_turretBuild.building != 0 ||
		m_turretBuild.armed || m_turretBuild.upgrade != 0;
	s.turretRefineryPlacingOrUpgrading = m_turretBuild.armed || m_turretBuild.building != 0 ||
		m_turretBuild.upgrade != 0;

	s.mortarActionActive = isEmpiresMortarActionActive();
	s.turretRocketActive = m_turretAttack.rocketUntil > 0.0f;
	s.rpgGuideActive = m_rpg.guideUntil > 0.0f &&
		(gpGlobals == nullptr || gpGlobals->curtime < m_rpg.guideUntil);
	s.infantryGrenadeActive = m_infantryGrenade.throwUntil > 0.0f &&
		m_infantryGrenade.weaponName != nullptr &&
		(gpGlobals == nullptr || gpGlobals->curtime < m_infantryGrenade.throwUntil);
	s.mineActionActive = isEmpiresMineActionActive();
	s.scoutBinocularActive = isEmpiresScoutBinocularActionActive();
	s.buildingActionMode = m_buildingAttack.mode;

	s.squadSpatialMoveActive = s.alive && ownsEmpiresSquadSpatialMovement();
	s.commanderMoveActive = isEmpiresCommanderMoveActive();
	s.coverScheduleActive = m_hurtCover.coverScheduleActive || m_turretThreat.retreating;
	s.skirmishPhase = m_skirmish.phase;
	s.healPatientWaiting = s.alive && isEmpiresHealPatientWaiting();
	s.seekMedicActive = s.alive && empiresSeekMedicActive();
	s.seekMedicArrived = s.seekMedicActive && m_seekMedic.nearSince > 0.0f;
	return s;
}

EmpiresActionArbitration::EvaluationResult CBotEmpires::evaluateEmpiresActionOwner()
{
	return EmpiresActionArbitration::Evaluate(captureEmpiresActionOwnerSnapshot());
}

void CBotEmpires::haltEmpiresFootLocomotion(const char* reason)
{
	if (reason != nullptr && reason[0] != '\0')
		cancelNavigationAttempt(reason);
	if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
		m_pSchedules->freeMemory();
	const int savedMovePri = m_iMoveLookPriority;
	setMoveLookPriority(MOVELOOK_OVERRIDE);
	stopMoving();
	setMoveLookPriority(savedMovePri);
	// Zero same-tick locomotion velocities and sprint state computed by doMove()/doButtons()
	// earlier in CBot::think() so stationary phases do not rely on alterOutgoingUserCmd clobbering.
	m_fForwardSpeed = 0.0f;
	m_fSideSpeed = 0.0f;
	m_fUpSpeed = 0.0f;
	m_sprint.active = false;
	if (m_pButtons != nullptr)
	{
		m_pButtons->letGo(IN_SPEED);
		m_pButtons->letGo(IN_JUMP);
		m_pButtons->letGo(IN_ATTACK);
		m_pButtons->letGo(IN_ATTACK2);
		m_pButtons->letGo(IN_RELOAD);
	}
	m_iButtons &= ~(IN_SPEED | IN_JUMP | IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT |
		IN_ATTACK | IN_ATTACK2 | IN_RELOAD);
	wantToShoot(false);
}

void CBotEmpires::abortEmpiresBuildAssignment(const char* reason)
{
	if (m_buildAssign.stage == 0)
		return;
	edict_t* building = m_buildAssign.building.get();
	int health = -1;
	int maxHealth = -1;
	if (building != nullptr && !building->IsFree())
	{
		readEmpiresEntityIntProperty(building, "m_iHealth", health);
		readEmpiresEntityIntProperty(building, "m_iMaxHealth", maxHealth);
	}
	RCBOT_DIAG("[RCBOT2] build-assign result=PREEMPTED userid=%d building=%d tier=%s reason=%s\n",
		engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		building != nullptr && engine != nullptr ? engine->IndexOfEdict(building) : -1,
		EmpiresPriority::TierName(m_buildAssign.tier),
		(reason != nullptr && reason[0] != '\0') ? reason : "preempted");
	if (isEmpiresEngineerRepairActionActive())
		failEmpiresEngineerRepairAction(reason != nullptr ? reason : "build-assign-preempted");
	completeEmpiresRefineryTurretHandoff(building, false, health, maxHealth);
	m_buildAssign.stage = 0;
	m_buildAssign.building = nullptr;
	m_buildAssign.resetSectorState();
}

void CBotEmpires::releaseCompetingEmpiresEngineerModes(const EmpiresActionOwner newOwner, const char* reason,
	const bool preserveTurretHandoff)
{
	const char* why = (reason != nullptr && reason[0] != '\0') ? reason : "preempted";
	const EmpiresActionArbitration::PreemptionPlan p =
		EmpiresActionArbitration::ComputePreemptionPlan(
			newOwner, m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST, preserveTurretHandoff);
	if (p.clearDeployStage)
		abortEmpiresDeployablePlace(why);
	if (p.clearTurretRefinery)
		abortEmpiresRefineryTurret(why);
	if (p.clearAmmoCrate)
		abortEmpiresAmmoCrate(why);
	if (p.clearHealRevive)
	{
		abortEmpiresRevive(why);
		if (m_heal.target != 0 || m_heal.attacking)
			endEmpiresHeal(why, 0.0f);
	}
	if (p.clearWreckDeconstruct)
		abortEmpiresWreckAndWallDeconstruct(why);
	if (p.clearBuildAssignment && m_buildAssign.stage != 0)
		abortEmpiresBuildAssignment(why);
	else if (p.clearBuildCoverSprint)
		m_buildAssign.cover.sprintingToShelter = false;
	if (p.clearEngineerRepairAction && isEmpiresEngineerRepairActionActive())
		failEmpiresEngineerRepairAction(why);
	if (p.clearObjectiveAttack && m_buildingAttack.mode != 0)
		abortEmpiresBuildingAction(why);
	if (p.clearSquadSpatialMove)
		abortEmpiresSquadSpatialMovement(why);
	if (p.clearCommanderMove)
		clearEmpiresCommanderMoveState(why);
	if (p.clearMedicSeekWait)
		abortEmpiresMedicSeekWait(why);
	if (p.clearFootCombatOverlays)
	{
		m_rpg.guideUntil = 0.0f;
		m_rpg.guideTarget = nullptr;
		m_infantryGrenade.throwUntil = 0.0f;
		m_infantryGrenade.releaseAt = 0.0f;
		m_infantryGrenade.weaponName = nullptr;
	}
	if (p.clearStationarySpecialWeapons)
	{
		m_turretAttack.rocketUntil = 0.0f;
		m_rpg.vehicleActive = false;
		m_rpg.spottedTargetEnt = 0;
		m_rpg.spottedTargetSerial = 0;
		m_rpg.spottedAdvanceUntil = 0.0f;
		m_turretAttack.rocketTarget = nullptr;
		if (isEmpiresMortarActionActive())
			failEmpiresMortarAction(why);
		const bool keepMineTriggerObservation =
			newOwner == EmpiresActionOwner::NONE &&
			m_mine.triggerMode && m_mine.triggerNaturalDeathLogged;
		if (isEmpiresMineActionActive() && !keepMineTriggerObservation)
			failEmpiresMineAction(why);
		if (isEmpiresScoutBinocularActionActive())
			failEmpiresScoutBinocularAction(why);
	}
	if (p.clearSkirmish && (m_skirmish.active || m_skirmish.phase != 0))
		endEmpiresSkirmish(why);
	if (p.clearCover)
	{
		m_hurtCover.coverScheduleActive = false;
		m_hurtCover.meshCoverUntil = 0.0f;
		m_turretThreat.retreating = false;
		m_turretThreat.retreatPending = false;
		m_turretThreat.retreatIsLosCover = false;
		if (m_pSchedules != nullptr)
			m_pSchedules->removeSchedule(SCHED_GOOD_HIDE_SPOT);
	}
	if (p.clearBarracksRepair)
	{
		m_engRepairAction.barracks = nullptr;
		m_engRepairAction.barracksHoldUntil = 0.0f;
	}
	if (p.clearUseBuild && m_useBuild.target != 0)
		endEmpiresUseBuild(why, 0.0f);
}

void CBotEmpires::observeEmpiresActionOwnerShadow(const char* phase,
	const EmpiresActionArbitration::StateSnapshot& snap,
	const EmpiresActionArbitration::EvaluationResult& eval)
{
	if (!rcbot_empires_debug_log.GetBool() || engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree())
		return;
	if (!snap.alive || !eval.hasConflict)
		return;
	unsigned suppressed = 0u;
	if (!EmpiresActionArbitration::ShouldEmitConflictDiag(m_actionOwnerDiag, engine->Time(), eval.activeMask, suppressed))
		return;
	char activeBuf[192] = {};
	EmpiresActionArbitration::FormatOwnerMask(eval.activeMask, activeBuf, sizeof(activeBuf));
	RCBOT_DIAG("[RCBOT_DIAG] owner-conflict userid=%d phase=%s winner=%s second=%s count=%d active=%s suppressed=%u\n",
		engine->GetPlayerUserId(m_pEdict), phase != nullptr ? phase : "unknown",
		EmpiresActionArbitration::OwnerName(eval.owner),
		EmpiresActionArbitration::OwnerName(eval.secondaryOwner),
		eval.activeCount, activeBuf, suppressed);
}

void CBotEmpires::observeEmpiresActionOwnerShadow(const char* phase)
{
	if (!rcbot_empires_debug_log.GetBool() || engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree())
		return;
	const EmpiresActionArbitration::StateSnapshot snap = captureEmpiresActionOwnerSnapshot();
	if (!snap.alive)
		return;
	observeEmpiresActionOwnerShadow(phase, snap, EmpiresActionArbitration::Evaluate(snap));
}

void CBotEmpires::alterOutgoingUserCmd(CBotCmd& command)
{
	// Shadow-mode smoke detector (read-only): evaluates multi-owner conflicts at entry and
	// compares command before vs after all early-return paths via RAII scope guard.
	struct ActionOwnerClobberGuard
	{
		CBotEmpires* bot = nullptr;
		const CBotCmd* cmd = nullptr;
		EmpiresActionArbitration::StateSnapshot snap;
		EmpiresActionArbitration::EvaluationResult eval;
		EmpiresActionArbitration::CmdSnapshot before;
		bool active = false;

		~ActionOwnerClobberGuard()
		{
			if (!active || bot == nullptr || cmd == nullptr || engine == nullptr ||
				bot->m_pEdict == nullptr || bot->m_pEdict->IsFree())
				return;
			EmpiresActionArbitration::CmdSnapshot after;
			after.buttons = static_cast<unsigned>(cmd->buttons);
			after.forwardmove = cmd->forwardmove;
			after.sidemove = cmd->sidemove;
			after.upmove = cmd->upmove;
			after.pitch = cmd->viewangles.x;
			after.yaw = cmd->viewangles.y;

			const EmpiresActionArbitration::CmdClobberResult clobber =
				EmpiresActionArbitration::EvaluateCmdClobber(eval, snap, before, after);
			if (!clobber.detected)
				return;
			unsigned suppressed = 0u;
			if (!EmpiresActionArbitration::ShouldEmitClobberDiag(
				bot->m_actionOwnerDiag, engine->Time(), clobber.signature, suppressed))
				return;
			RCBOT_DIAG(
				"[RCBOT_DIAG] cmd-clobber userid=%d owner=%s reason=%s before_btn=0x%x after_btn=0x%x stripped=0x%x "
				"move=(%.0f,%.0f)->(%.0f,%.0f) view=(%.1f,%.1f)->(%.1f,%.1f) enemy=%d ladder=%d conflict=%d suppressed=%u\n",
				engine->GetPlayerUserId(bot->m_pEdict),
				EmpiresActionArbitration::OwnerName(eval.owner),
				clobber.reason,
				before.buttons, after.buttons, clobber.unexpectedStrippedButtons,
				before.forwardmove, before.sidemove, after.forwardmove, after.sidemove,
				before.pitch, before.yaw, after.pitch, after.yaw,
				snap.enemyVisible ? 1 : 0, snap.onLadder ? 1 : 0,
				eval.hasConflict ? 1 : 0, suppressed);
		}
	} clobberGuard;

	const EmpiresActionArbitration::StateSnapshot actionSnap = captureEmpiresActionOwnerSnapshot();
	const EmpiresActionArbitration::EvaluationResult actionEval = EmpiresActionArbitration::Evaluate(actionSnap);

	if (rcbot_empires_debug_log.GetBool() && engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
	{
		clobberGuard.bot = this;
		clobberGuard.cmd = &command;
		clobberGuard.snap = actionSnap;
		clobberGuard.eval = actionEval;
		clobberGuard.before.buttons = static_cast<unsigned>(command.buttons);
		clobberGuard.before.forwardmove = command.forwardmove;
		clobberGuard.before.sidemove = command.sidemove;
		clobberGuard.before.upmove = command.upmove;
		clobberGuard.before.pitch = command.viewangles.x;
		clobberGuard.before.yaw = command.viewangles.y;
		clobberGuard.active = clobberGuard.snap.alive;
		observeEmpiresActionOwnerShadow("outgoing", clobberGuard.snap, clobberGuard.eval);
	}

	m_commanderCam.applyPostMove = false;
	trackEmpiresWalkView(command);
	// Diagnostic: count jump presses that reach the game (user 29.11.: "bots jump around all the time").
	struct JumpCount { int presses = 0; bool last = false; float logAt = 0.0f; bool duckLast = false; int duck[6] = {}; };
	static JumpCount s_jumps[RCBOT_MAXPLAYERS];
	if (m_pEdict != nullptr && engine != nullptr)
	{
		const int idx = engine->IndexOfEdict(m_pEdict);
		if (idx > 0 && idx < RCBOT_MAXPLAYERS)
		{
			JumpCount& jc = s_jumps[idx];
			const bool down = (command.buttons & IN_JUMP) != 0;
			if (down && !jc.last)
				++jc.presses;
			jc.last = down;
			const bool duckDown = (command.buttons & IN_DUCK) != 0;
			if (duckDown && !jc.duckLast)
			{
				// 0 group-push wait, 1 scout hide/cover, 2 skirmish, 3 think-stuck, 4 enemy other, 5 other
				int src = 5;
				const bool inCover = m_skirmish.phase == 4 || (gpGlobals != nullptr && gpGlobals->curtime < m_hurtCover.meshCoverUntil);
				if (m_groupPushWait.active) src = 0;
				else if (inCover) src = 1;
				else if (m_skirmish.phase != 0) src = 2;
				else if (m_bThinkStuck) src = 3;
				else if (m_pEnemy.get() != nullptr) src = 4;
				++jc.duck[src];
			}
			jc.duckLast = duckDown;
			if (engine->Time() >= jc.logAt)
			{
				if (jc.presses > 0)
					RCBOT_DIAG("[RCBOT2] jump-count userid=%d presses=%d window=30\n", engine->GetPlayerUserId(m_pEdict), jc.presses);
				int ducks = 0;
				for (int k = 0; k < 6; ++k) ducks += jc.duck[k];
				if (ducks > 0)
					RCBOT_DIAG("[RCBOT2] duck-count userid=%d groupwait=%d cover=%d skirmish=%d stuck=%d enemy=%d other=%d window=30\n",
						engine->GetPlayerUserId(m_pEdict), jc.duck[0], jc.duck[1], jc.duck[2], jc.duck[3], jc.duck[4], jc.duck[5]);
				for (int k = 0; k < 6; ++k) jc.duck[k] = 0;
				jc.presses = 0;
				jc.logAt = engine->Time() + 30.0f;
			}
		}
	}

	// A bot inside (or entering/leaving) a vehicle owns the whole command.
	if (applyEmpiresVehicleCommand(command))
		return;
	if (applyEmpiresLawlietCommand(command))
		return;

	if (m_engRepairAction.barracks.get() != nullptr)
	{
		const bool waiting = m_engRepairAction.barracksHoldUntil > 0.0f;
		if (waiting)
			command.forwardmove = command.sidemove = command.upmove = 0.0f;
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder,
			command.forwardmove, command.sidemove));
		if (waiting)
			command.buttons &= ~IN_ATTACK;
		else
			command.buttons &= ~IN_DUCK;
		return;
	}

	const bool sprintReleaseHoldoff = gpGlobals != nullptr && gpGlobals->curtime < m_sprint.releaseUntil;

	// This is the final command boundary. Use EffectiveCapabilities (allowed/blocked masks with
	// move-fire and ladder climb protection) instead of scattered ad-hoc bitmasks.
	if (isEmpiresCommanderMoveActive())
	{
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder,
			command.forwardmove, command.sidemove));
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyFootSprintButton(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.inVehicle,
			m_sprint.active, sprintReleaseHoldoff, m_footCombat.engaged, command.forwardmove));
		if (logger != nullptr && engine != nullptr && gpGlobals != nullptr &&
			m_pEdict != nullptr && !m_pEdict->IsFree() &&
			gpGlobals->curtime >= m_commanderMove.nextCommandDiagnosticLog)
		{
			logEmpiresCommanderMoveDiagnostic("alter-outgoing-final",
				&command, true);
			m_commanderMove.nextCommandDiagnosticLog =
				gpGlobals->curtime + 0.5f;
			m_commanderMove.diagnosticCommandPending = true;
			m_commanderMove.diagnosticCommandNumber =
				command.command_number;
		}
		return;
	}

	// Release IN_SPEED immediately on any foot command that fires, aims, reloads, ducks,
	// or does not move forward, and keep IN_SPEED asserted cleanly while tickEmpiresSprint is active.
	command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyFootSprintButton(
		static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.inVehicle,
		m_sprint.active, sprintReleaseHoldoff, m_footCombat.engaged, command.forwardmove));

	// Everything after the walk (stage 1) belongs to the entry itself.
	if (commanderVehicleEntryActive() && m_commanderEntry.stage != 1)
	{
		command.forwardmove = command.sidemove = command.upmove = 0.0f;
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder,
			command.forwardmove, command.sidemove));
		edict_t* vehicle = m_commanderEntry.vehicle.get();
		if (m_commanderEntry.stage == 4)
		{
			updateCommanderCamera(command);
		}
		else if (m_commanderEntry.stage == 2 && vehicle != nullptr && !actionSnap.inVehicle)
		{
			const Vector delta = CBotGlobals::entityOrigin(vehicle) - getEyePosition();
			if (delta.LengthSqr() >= 1.0f)
			{
				QAngle aimAngles;
				VectorAngles(delta, aimAngles);
				aimAngles.x = EmpiresActionArbitration::NormalizePitchDeg(aimAngles.x);
				aimAngles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(aimAngles.y);
				aimAngles.z = 0.0f;
				command.viewangles = aimAngles;
			}
		}
		return;
	}

	// Pre-game / commander vote countdown gate: bots that are already alive during wait/freeze
	// must not move, shoot, or act outside regular freeze rules.
	if (actionEval.owner == EmpiresActionOwner::PREGAME_FREEZE)
	{
		command.forwardmove = command.sidemove = command.upmove = 0.0f;
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, false, 0.0f, 0.0f));
		return;
	}

	// The resupply action is a bounded fixture only.  Its interaction target
	// is selected by the normal E trace below; this merely makes the view input
	// deterministic so the command delivered through RunPlayerMove points at
	// the same current-team crate that the fixture placed the bot beside.
	if (isEmpiresEngineerResupplyActionActive() && m_pEdict != nullptr)
	{
		// The bounded resupply fixture owns no movement.  Enforce that ownership
		// at the final command boundary as well as in the action handler, because
		// the normal Think path may have prepared a stale movement command before
		// the fixture was armed.  This is inactive outside the explicit fixture.
		command.forwardmove = 0.0f;
		command.sidemove = 0.0f;
		command.upmove = 0.0f;
		command.buttons &= ~(IN_FORWARD | IN_BACK | IN_MOVELEFT |
			IN_MOVERIGHT);

		const Vector eye = getEyePosition();
		VectorAngles((m_engResupplyAction.sourceOrigin +
			Vector(0.0f, 0.0f, 24.0f)) - eye, command.viewangles);
		if (m_engResupplyAction.useSubmitted &&
			(command.buttons & IN_USE) != 0 &&
			!m_engResupplyAction.useInputLogged)
		{
			if (logger != nullptr)
				logger->Log(LogLevel::INFO,
					"Empires engineer resupply=use-input outgoing index=%d userid=%d source_index=%d buttons=0x%x view=(%.2f %.2f) path=normal-RunPlayerMove",
					engine != nullptr ? engine->IndexOfEdict(m_pEdict) : -1,
					engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
					m_engResupplyAction.sourceIndex, command.buttons,
					command.viewangles.x, command.viewangles.y);
			m_engResupplyAction.useInputLogged = true;
		}
	}

	if (m_turretAttack.rocketUntil > 0.0f)
	{
		command.forwardmove = command.sidemove = command.upmove = 0.0f;
		// TODO 65: When live beam-rider guidance (m_rpg.guideUntil) is steering a fired rocket,
		// beforePlayerCommand() already placed the live target angles in command.viewangles;
		// never overwrite them back to launch-time m_turretAttack.rocketAim.
		if (m_rpg.guideUntil <= 0.0f)
		{
			command.viewangles.x = EmpiresActionArbitration::NormalizePitchDeg(m_turretAttack.rocketAim.x);
			command.viewangles.y = EmpiresActionArbitration::NormalizeAngleSignedDeg(m_turretAttack.rocketAim.y);
			command.viewangles.z = 0.0f;
		}
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder, 0.0f, 0.0f));
		return;
	}

	// Aimed mortar actions hold the calculated view and keep the bot still
	// until the normal weapon command has been processed.
	if (isEmpiresMortarActionActive() && m_pEdict != nullptr &&
		engine != nullptr)
	{
		if (m_mortar.aimRequested && m_mortar.aimComputed)
		{
			command.viewangles = m_mortar.aimAngles;
			// The aim-once fixture owns no movement.  Keep the actor at the
			// measured launch position while the normal mortar state machine waits
			// for posture, loading and attack timers.
			command.forwardmove = 0.0f;
			command.sidemove = 0.0f;
			command.upmove = 0.0f;
			command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
				static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder, 0.0f, 0.0f));
			if (logger != nullptr && !m_mortar.aimViewApplied)
			{
				logger->Log(LogLevel::INFO,
					"Empires mortar aim=view-applied index=%d userid=%d angles=(%.2f %.2f %.2f) path=normal-RunPlayerMove",
					engine->IndexOfEdict(m_pEdict),
					engine->GetPlayerUserId(m_pEdict),
					m_mortar.aimAngles.x,
					m_mortar.aimAngles.y,
					m_mortar.aimAngles.z);
				m_mortar.aimViewApplied = true;
			}
		}

		if (logger == nullptr)
			return;

		const edict_t* pWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
		const char* weaponName = pWeapon != nullptr && !pWeapon->IsFree() &&
			pWeapon->GetClassName() != nullptr ? pWeapon->GetClassName() : "<none>";
		if (m_mortar.state == EmpiresMortarActionState::ATTACK_SUBMITTED &&
			(command.buttons & IN_ATTACK) != 0 &&
			!m_mortar.attackLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires mortar action=attack-input index=%d userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				weaponName, command.buttons);
			m_mortar.attackLogged = true;
		}
		else if (m_mortar.state == EmpiresMortarActionState::OBSERVING_RESULT &&
			(command.buttons & IN_ATTACK) == 0 &&
			!m_mortar.releaseLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires mortar action=attack-release index=%d userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				weaponName, command.buttons);
			m_mortar.releaseLogged = true;
		}
		return;
	}

	if (isEmpiresMineActionActive() && m_pEdict != nullptr &&
		engine != nullptr)
	{
		command.forwardmove = 0.0f;
		command.sidemove = 0.0f;
		command.upmove = 0.0f;
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder, 0.0f, 0.0f));

		const edict_t* pWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
		const char* weaponName = pWeapon != nullptr && !pWeapon->IsFree() &&
			pWeapon->GetClassName() != nullptr ? pWeapon->GetClassName() : "<none>";
		if (logger != nullptr &&
			m_mine.state == EmpiresMineActionState::ATTACK_SUBMITTED &&
			(command.buttons & IN_ATTACK) != 0 && !m_mine.attackLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires mine action=attack-input index=%d userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				weaponName, command.buttons);
			m_mine.attackLogged = true;
		}
		else if (logger != nullptr &&
			m_mine.state == EmpiresMineActionState::OBSERVING_RESULT &&
			(command.buttons & IN_ATTACK) == 0 &&
			!m_mine.releaseLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires mine action=attack-release index=%d userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				weaponName, command.buttons);
			m_mine.releaseLogged = true;
		}
		return;
	}

	if (isEmpiresScoutBinocularActionActive() && m_pEdict != nullptr &&
		engine != nullptr)
	{
		command.forwardmove = 0.0f;
		command.sidemove = 0.0f;
		command.upmove = 0.0f;
		command.buttons = static_cast<int>(EmpiresActionArbitration::ApplyCapabilityButtons(
			static_cast<unsigned>(command.buttons), actionEval.capabilities, actionSnap.onLadder, 0.0f, 0.0f));

		const edict_t* pWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
		const char* weaponName = pWeapon != nullptr && !pWeapon->IsFree() &&
			pWeapon->GetClassName() != nullptr ? pWeapon->GetClassName() : "<none>";
		if (logger != nullptr &&
			m_scoutBino.state ==
				EmpiresScoutBinocularActionState::ATTACK_SUBMITTED &&
			(command.buttons & IN_ATTACK) != 0 &&
			!m_scoutBino.attackLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=attack-input index=%d userid=%d target_index=%d target_userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				m_scoutBino.targetIndex,
				m_scoutBino.targetUserId, weaponName,
				command.buttons);
			m_scoutBino.attackLogged = true;
		}
		else if (logger != nullptr &&
			m_scoutBino.state ==
				EmpiresScoutBinocularActionState::OBSERVING_RESULT &&
			(command.buttons & IN_ATTACK) == 0 &&
			!m_scoutBino.releaseLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires scout binocular action=attack-release index=%d userid=%d target_index=%d target_userid=%d weapon=%s buttons=0x%x path=normal-RunPlayerMove",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				m_scoutBino.targetIndex,
				m_scoutBino.targetUserId, weaponName,
				command.buttons);
			m_scoutBino.releaseLogged = true;
		}
		return;
	}
}

// m_iCommandTarget is an int[32] 0x10 behind m_iCommandType (+0x1458 / +0x1468,
// reverse-engineering/notes/commander-order-types.md). UTIL_FindSendPropInfo gave an offset
// that did not hit it (guard target read failed in run 20261115-112314); use the pointer
// that the working m_iCommandType reader uses.
static int ReadEmpiresCommandTargetIndex(edict_t* pEdict)
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadCommandTargetIndex(pEdict);
	if (pEdict == nullptr || pEdict->IsFree())
		return -1;
	CClassInterfaceValue typeValue("CEmpPlayer", "m_iCommandType", 0);
	typeValue.findOffset();
	const int* type = typeValue.getIntPointer(pEdict);
	return type != nullptr ? type[4] : -1;
}

bool CBotEmpires::readEmpiresCommanderMove(Vector& target, bool& synthetic,
	bool& expired, int& commandType) const
{
	target = vec3_origin;
	synthetic = false;
	expired = false;
	commandType = -1;

	if (m_commanderMove.testActive)
	{
		target = m_commanderMove.testTarget;
		synthetic = true;
		commandType = kEmpiresCommanderMoveType;
		return target.IsValid();
	}

	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsFakeClient() || engine == nullptr)
		return false;

	if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", commandType) ||
		commandType < kEmpiresCommanderMoveType || commandType > 4)
		return false;
	if (commandType == 3 || commandType == 4)
	{
		// Attack target / guard unit: go to the target's current position.
		// m_iCommandTarget is an int[32]; element 0 sits 0x10 behind m_iCommandType.
		const int targetIndex = ReadEmpiresCommandTargetIndex(m_pEdict);
		edict_t* targetEdict = targetIndex > 0 && gpGlobals != nullptr && targetIndex < gpGlobals->maxEntities ?
			engine->PEntityOfEntIndex(targetIndex) : nullptr;
		if (targetEdict == nullptr || targetEdict->IsFree() || targetEdict == m_pEdict)
		{
			if (commandType == 4 && readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", target) &&
				target.IsValid() && target.LengthSqr() > 1.0f)
			{
				m_commanderMove.orderTargetEnt = 0;
			}
			else
				return false;
		}
		else
		{
			// Guard-drives-empty-tank: if vehicle brain already claimed this guarded vehicle,
			// let vehicle driving own the bot instead of walking on foot.
			if (commandType == 4 && rcbot_empires_guard_drive_empty_tank.GetBool() &&
				m_vehicle.stage != EmpiresVehicleStage::NONE &&
				m_vehicle.vehicleIndex == targetIndex)
				return false;

			// An Engineer guarding a friendly building repairs it (tickEmpiresGuardOrder) once in
			// the 500 HU guard leash or actively building; outside the leash, walk into the leash first.
			// An Engineer actively repairing a guarded vehicle/CV stays in REPAIR_ASSIST until full.
			int classId = -1;
			bool classDesired = false;
			bool classDesiredKnown = false;
			const char* classPropertyName = nullptr;
			const bool classRead = readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classPropertyName);
			if (commandType == 4 && targetEdict->GetClassName() != nullptr &&
				CClassInterface::getTeam(targetEdict) == CClassInterface::getTeam(m_pEdict) &&
				classRead && classId == EMP_CLASS_ENGINEER)
			{
				if (std::strncmp(targetEdict->GetClassName(), "emp_building", 12) == 0 &&
					(m_buildAssign.stage != 0 ||
						(CBotGlobals::entityOrigin(targetEdict) - getOrigin()).Length2D() <= EmpiresPriority::kGuardLeashRadius))
					return false;
				if (m_vehicle.stage == EmpiresVehicleStage::REPAIR_ASSIST && m_vehicle.vehicleIndex == targetIndex)
					return false;
			}
			const EmpiresPriority::GuardTargetKind guardKind = (commandType == 4)
				? classifyEmpiresGuardTarget(targetIndex)
				: EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
			const EmpiresPriority::GuardLeashProfile guardProfile =
				EmpiresPriority::LeashProfileForGuardTarget(guardKind);
			target = (commandType == 4 && guardKind != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION)
				? computeEmpiresGuardFollowSpot(targetEdict, guardKind)
				: CBotGlobals::entityOrigin(targetEdict);
			// Attack-Target standoff for non-Engineer infantry attacking enemy vehicles/buildings/walls:
			// never walk onto the entity center (prevents RPG/sticky self-kill humping).
			if (commandType == 3 && (!classRead || classId != EMP_CLASS_ENGINEER) &&
				targetEdict->GetClassName() != nullptr)
			{
				const char* tcls = targetEdict->GetClassName();
				const bool isStructOrVeh =
					std::strncmp(tcls, "emp_building", 12) == 0 ||
					std::strcmp(tcls, "emp_eng_walls") == 0 ||
					std::strncmp(tcls, "emp_nf_", 7) == 0 ||
					std::strncmp(tcls, "emp_imp_", 8) == 0 ||
					std::strncmp(tcls, "emp_vehicle", 11) == 0;
				if (isStructOrVeh)
				{
					const float standoff = (classRead && classId == EMP_CLASS_GRENADIER) ? 650.0f : 450.0f;
					Vector toMe = getOrigin() - target;
					toMe.z = 0.0f;
					const float d2d = toMe.Length2D();
					if (d2d > 1.0f)
						toMe /= d2d;
					else
						toMe = Vector(1.0f, 0.0f, 0.0f);
					target = target + toMe * standoff;
				}
			}
			if (!target.IsValid())
				return false;
			// A moving target: keep the current route until it moved repathDist away (Guard tracks dynamically).
			const float repathDist = (commandType == 4 && rcbot_empires_human_order_strict.GetBool())
				? guardProfile.repathDist : 250.0f;
			if (m_commanderMove.routeIssued && m_commanderMove.orderType == commandType &&
				m_commanderMove.orderTargetEnt == targetIndex &&
				(target - m_commanderMove.target).LengthSqr() < repathDist * repathDist)
				target = m_commanderMove.target;
			m_commanderMove.orderTargetEnt = targetIndex;
		}
	}
	else if (!readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", target) ||
		!target.IsValid())
	{
		return false;
	}

	float cancelTime = 0.0f;
	if (readEmpiresFloatProperty(m_pEdict, "m_flOrderCancelTime", cancelTime) &&
		cancelTime > 0.0f && cancelTime <= engine->Time())
		expired = true;

	return true;
}

void CBotEmpires::onNavigationIntentStarted(
	const RCBotNavigation::NavigationIntent& intent)
{
	if (m_squadSpatial.childActive &&
		intent.goalId == static_cast<int>(
			m_squadSpatial.childExecution.orderId) &&
		intent.goalOrigin.x == m_squadSpatial.target.x &&
		intent.goalOrigin.y == m_squadSpatial.target.y &&
		intent.goalOrigin.z == m_squadSpatial.target.z)
	{
		if (g_empireSquadMoveRecipient.ObserveNavigationStarted(
			m_squadSpatial.parentOrder,
			m_squadSpatial.childExecution,
			m_squadSpatial.memberId,
			m_squadSpatial.requestToken, intent.id))
		{
			m_squadSpatial.navigationIntentId = intent.id;
			RCBotSquadOrder::NavigationIntentRequest request;
			request.parentOrder = m_squadSpatial.parentOrder;
			request.childExecution = m_squadSpatial.childExecution;
			request.memberId = m_squadSpatial.memberId;
			request.target = { m_squadSpatial.target.x,
				m_squadSpatial.target.y,
				m_squadSpatial.target.z };
			request.slotId = m_squadSpatial.slotId;
			request.squadGeneration = m_squadSpatial.generation;
			request.decisionRevision = m_squadSpatial.decisionRevision;
			request.formationGeneration =
				m_squadSpatial.formationGeneration;
			request.claimResourceKind = m_squadSpatial.claimKind;
			request.claimResourceId = m_squadSpatial.claimId;
			request.claimResourceGeneration =
				m_squadSpatial.claimGeneration;
			RecordEmpiresSquadSpatialMoveEvent(this,
				"SQUAD_SPATIAL_MOVE_STARTED", request, intent.id);
		}
		return;
	}
	if (!m_commanderMove.shadow.HasActiveOrder() ||
		!m_commanderMove.routeIssued)
		return;

	const RCBotOrder::OrderKey order = m_commanderMove.shadow.ActiveKey();
	if (intent.goalId != static_cast<int>(order.orderId) ||
		intent.goalOrigin != m_commanderMove.target)
		return;

	m_commanderMove.navigationIntentId = intent.id;
	const double now = engine != nullptr ? engine->Time() : 0.0;
	m_commanderMove.shadow.ObservePlanning(now,
		CommanderNavigationContext(intent));
}

void CBotEmpires::onNavigationAttemptStarted(
	const RCBotNavigation::NavigationIntent& intent)
{
	if (m_squadSpatial.childActive &&
		intent.id == m_squadSpatial.navigationIntentId)
	{
		RCBotSquadOrder::NavigationIntentRequest request;
		request.parentOrder = m_squadSpatial.parentOrder;
		request.childExecution = m_squadSpatial.childExecution;
		request.memberId = m_squadSpatial.memberId;
		request.target = { m_squadSpatial.target.x,
			m_squadSpatial.target.y,
			m_squadSpatial.target.z };
		request.slotId = m_squadSpatial.slotId;
		request.squadGeneration = m_squadSpatial.generation;
		request.decisionRevision = m_squadSpatial.decisionRevision;
		request.formationGeneration = m_squadSpatial.formationGeneration;
		request.claimResourceKind = m_squadSpatial.claimKind;
		request.claimResourceId = m_squadSpatial.claimId;
		request.claimResourceGeneration =
			m_squadSpatial.claimGeneration;
		RecordEmpiresSquadSpatialMoveEvent(this,
			"SQUAD_SPATIAL_MOVE_ATTEMPT", request, intent.id,
			intent.attemptId, RCBotOrderTelemetry::NavigationProviderName(
				CommanderNavigationProvider(intent.provider)));
		return;
	}
	if (!m_commanderMove.shadow.HasActiveOrder() ||
		intent.id != m_commanderMove.navigationIntentId)
		return;

	const RCBotOrder::OrderKey order = m_commanderMove.shadow.ActiveKey();
	if (intent.goalId != static_cast<int>(order.orderId) ||
		intent.goalOrigin != m_commanderMove.target)
		return;

	const double now = engine != nullptr ? engine->Time() : 0.0;
	m_commanderMove.shadow.ObserveMovementStarted(now,
		CommanderNavigationContext(intent));
	if (logger != nullptr && engine != nullptr && m_pEdict != nullptr &&
		!m_pEdict->IsFree())
	{
		logger->Log(LogLevel::INFO,
			"Empires commander-move=movement-started owner_userid=%d order_id=%llu generation=%llu navigation_intent_id=%llu navigation_attempt_id=%llu provider=%s",
			engine->GetPlayerUserId(m_pEdict),
			static_cast<unsigned long long>(order.orderId),
			static_cast<unsigned long long>(order.generation),
			static_cast<unsigned long long>(intent.id),
			static_cast<unsigned long long>(intent.attemptId),
			RCBotOrderTelemetry::NavigationProviderName(
				CommanderNavigationProvider(intent.provider)));
	}
}

void CBotEmpires::onNavigationIntentTerminal(
	const RCBotNavigation::NavigationIntent& intent,
	const RCBotNavigation::Result result, const char* reason)
{
	if (m_squadSpatial.childActive &&
		intent.id == m_squadSpatial.navigationIntentId &&
		intent.goalId == static_cast<int>(
			m_squadSpatial.childExecution.orderId) &&
		intent.goalOrigin.x == m_squadSpatial.target.x &&
		intent.goalOrigin.y == m_squadSpatial.target.y &&
		intent.goalOrigin.z == m_squadSpatial.target.z)
	{
		RCBotSquadOrder::NavigationIntentRequest request;
		request.parentOrder = m_squadSpatial.parentOrder;
		request.childExecution = m_squadSpatial.childExecution;
		request.memberId = m_squadSpatial.memberId;
		request.target = { m_squadSpatial.target.x,
			m_squadSpatial.target.y,
			m_squadSpatial.target.z };
		request.slotId = m_squadSpatial.slotId;
		request.squadGeneration = m_squadSpatial.generation;
		request.decisionRevision = m_squadSpatial.decisionRevision;
		request.formationGeneration = m_squadSpatial.formationGeneration;
		request.claimResourceKind = m_squadSpatial.claimKind;
		request.claimResourceId = m_squadSpatial.claimId;
		request.claimResourceGeneration =
			m_squadSpatial.claimGeneration;
		const auto terminal = CommanderNavigationResult(result);
		const char* outcome = "ABORTED";
		switch (terminal)
		{
		case RCBotOrderTelemetry::NavigationTerminalResult::COMPLETE:
			outcome = "COMPLETE";
			break;
		case RCBotOrderTelemetry::NavigationTerminalResult::PATH_STUCK:
			outcome = "STUCK";
			break;
		case RCBotOrderTelemetry::NavigationTerminalResult::UNREACHABLE:
			outcome = "UNREACHABLE";
			break;
		case RCBotOrderTelemetry::NavigationTerminalResult::PATH_FAILED:
			outcome = "BLOCKED";
			break;
		case RCBotOrderTelemetry::NavigationTerminalResult::CANCELLED:
		case RCBotOrderTelemetry::NavigationTerminalResult::NONE:
			break;
		}
		(void)g_empireSquadMoveRecipient.ObserveNavigationTerminal(
			request.parentOrder, request.childExecution, request.memberId,
			intent.id, terminal, engine != nullptr ? engine->Time() : 0.0);
		RecordEmpiresSquadSpatialMoveEvent(this,
			"SQUAD_SPATIAL_MOVE_TERMINAL", request, intent.id,
			intent.attemptId, RCBotOrderTelemetry::NavigationProviderName(
				CommanderNavigationProvider(intent.provider)),
			RCBotOrderTelemetry::NavigationTerminalResultName(terminal), outcome);
		m_squadSpatial.childActive = false;
	m_heal.patientHeld = false;
	m_humanHealWait.reset();
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
		m_squadSpatial.navigationIntentId = 0;
		m_squadSpatial.requestToken = 0;
		return;
	}
	if ((m_skirmish.pausedOrder || m_commanderMove.temporarilyPaused ||
		m_engRepairAction.barracks.get() != nullptr) &&
		result == RCBotNavigation::Result::CANCELLED)
		return;
	if (!m_commanderMove.shadow.HasActiveOrder() ||
		intent.id != m_commanderMove.navigationIntentId)
		return;

	const RCBotOrder::OrderKey order = m_commanderMove.shadow.ActiveKey();
	if (intent.goalId != static_cast<int>(order.orderId) ||
		intent.goalOrigin != m_commanderMove.target)
		return;

	const double now = engine != nullptr ? engine->Time() : 0.0;
	const RCBotOrderTelemetry::RuntimeContext context =
		CommanderNavigationContext(intent, result);
	bool terminalApplied = false;
	if (result == RCBotNavigation::Result::CANCELLED &&
		CommanderMoveAbortReason(reason) ==
			RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE)
	{
		terminalApplied = m_commanderMove.shadow.ObserveAbort(
			RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE, now, context);
	}
	else
	{
		terminalApplied = m_commanderMove.shadow.ObserveNavigationTerminal(context, now);
	}
	if (!terminalApplied)
		return;

	// The game ends a MOVE only within 100 units of m_vCommandLocation
	// (PostThink, squared threshold 10000 at 0x957f98); log how far off the bot is.
	RCBOT_DIAG("[RCBOT2] commander-move result=%s reason=%s retries=%d dist=%.0f dist2d=%.0f\n",
		result == RCBotNavigation::Result::COMPLETE ? "COMPLETE" : "FAIL",
		reason != nullptr ? reason : "-", m_commanderMove.retries,
		(getOrigin() - m_commanderMove.target).Length(),
		(getOrigin() - m_commanderMove.target).Length2D());
	if (result == RCBotNavigation::Result::COMPLETE)
	{
		m_commanderMove.finished = true;
		m_commanderMove.failed = false;
		EmpiresAnalysis::RecordCommanderEvent(this,
			"COMMANDER_ORDER_COMPLETED", m_commanderMove.target,
			"navigation-complete");
		// Wave 2: after arriving at a human Move-Order (type 1), anchor in the area for 25-30 s
		// (engineers build/repair locally, infantry secure) before the Director resumes from here.
		if (m_commanderMove.orderType == kEmpiresCommanderMoveType && !m_commanderMove.synthetic &&
			rcbot_empires_human_order_strict.GetBool() && gpGlobals != nullptr)
		{
			const float holdSecs = randomFloat(EmpiresPriority::kMoveAnchorMinSeconds,
				EmpiresPriority::kMoveAnchorMaxSeconds);
			m_moveAnchor.active = true;
			m_moveAnchor.pos = m_commanderMove.target;
			m_moveAnchor.until = gpGlobals->curtime + holdSecs;
			m_moveAnchor.scanAt = 0.0f;
			m_commanderMove.shadow.BeginMoveAnchorHold(now, holdSecs,
				{ m_commanderMove.target.x, m_commanderMove.target.y, m_commanderMove.target.z });
			RCBOT_DIAG("[RCBOT2] commander-move anchor-start userid=%d secs=%.1f at=(%.0f %.0f %.0f)\n",
				engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, holdSecs,
				m_moveAnchor.pos.x, m_moveAnchor.pos.y, m_moveAnchor.pos.z);
		}
	}
	else
	{
		m_commanderMove.failed = true;
		// Only a route that got stuck is worth another try; an unreachable
		// goal fails the same way from anywhere.
		m_commanderMove.stuck = result == RCBotNavigation::Result::PATH_STUCK;
	}
	if (m_commanderMove.testActive)
		m_commanderMove.testActive = false;
}

void CBotEmpires::clearEmpiresCommanderMoveState(const char* reason)
{
	if (!m_commanderMove.routeIssued && !m_commanderMove.testActive)
		return;
	logEmpiresCommanderMoveDiagnostic("state-clear-before-cleanup", nullptr, true);
	if (!m_commanderMove.finished && !m_commanderMove.failed)
	{
		const Vector& target = m_commanderMove.routeIssued ?
			m_commanderMove.target : m_commanderMove.testTarget;
		if (target.IsValid())
			EmpiresAnalysis::RecordCommanderEvent(this,
				"COMMANDER_ORDER_CANCELLED", target, reason);
	}
	if (hasActiveNavigationIntent())
		cancelNavigationAttempt(reason != nullptr ? reason : "commander-cleared");
	if (m_commanderMove.shadow.HasActiveOrder())
	{
		const double now = engine != nullptr ? engine->Time() : 0.0;
		m_commanderMove.shadow.ObserveAbort(
			CommanderMoveAbortReason(reason), now);
	}

	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
	{
		m_pNavigator->clear();
		m_pNavigator->clearCurrentPoint();
	}

	if (logger != nullptr && engine != nullptr && m_pEdict != nullptr &&
		!m_pEdict->IsFree())
	{
		logger->Log(LogLevel::INFO,
			"Empires commander-move=cleared owner_userid=%d reason=%s",
			engine->GetPlayerUserId(m_pEdict), reason != nullptr ? reason : "unknown");
	}

	m_commanderMove.testActive = false;
	m_commanderMove.testTarget = vec3_origin;
	m_commanderMove.routeIssued = false;
	m_commanderMove.finished = false;
	m_commanderMove.temporarilyPaused = false;
	m_commanderMove.failed = false;
	m_commanderMove.target = vec3_origin;
	m_commanderMove.generation = 0;
	m_commanderMove.navigationIntentId = 0;
	m_commanderMove.previousTarget = vec3_origin;
	m_commanderMove.nextDiagnosticLog = 0.0f;
	m_commanderMove.nextCommandDiagnosticLog = 0.0f;
	m_commanderMove.diagnosticCommandPending = false;
	m_commanderMove.diagnosticCommandNumber = -1;
	clearEmpiresMoveAnchor(reason);
	logEmpiresCommanderMoveDiagnostic("state-clear-after-cleanup", nullptr, true);
}

bool CBotEmpires::requestEmpiresCommanderMoveTest(const Vector& target)
{
	if (m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr || m_pController == nullptr ||
		engine == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsFakeClient() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || !target.IsValid())
	{
		return false;
	}

	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	m_commanderMove.testActive = true;
	m_commanderMove.testTarget = target;
	return true;
}

bool CBotEmpires::requestEmpiresSquadMoveTestFixture(const int team,
	const int squadId, const Vector& target)
{
	if (m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		(team != EMP_TEAM_NF && team != EMP_TEAM_BE) || squadId <= 0 ||
		squadId > static_cast<int>(
			RCBotEmpiresSquadRuntime::Adapter::kMaxSquadsPerTeam) ||
		!target.IsValid() || m_pPlayerInfo->GetTeamIndex() != team)
	{
		return false;
	}

	int ownSquad = -1;
	int ownPosition = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", ownSquad) ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", ownPosition) ||
		ownSquad != squadId || ownPosition != 0)
	{
		return false;
	}

	std::vector<RCBotOrder::RecipientId> memberIds;
	std::vector<int> memberPositions;
	int leaderCount = 0;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr && !pPlayer->IsFree() ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pInfo == nullptr || !pInfo->IsConnected() ||
			pInfo->GetTeamIndex() != team)
		{
			continue;
		}

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad))
			return false;
		if (observedSquad != squadId)
			continue;

		int position = -1;
		if (!pInfo->IsFakeClient() || pInfo->IsObserver() || pInfo->IsDead() ||
			pInfo->GetHealth() <= 0 ||
			!readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", position) ||
			position < 0)
		{
			return false;
		}

		CBot* memberBot = CBots::getBotPointer(pPlayer);
		const int userId = engine->GetPlayerUserId(pPlayer);
		if (memberBot == nullptr || userId <= 0 || pInfo->IsInAVehicle())
			return false;
		CBotEmpires* empMember = static_cast<CBotEmpires*>(memberBot);
		if (EmpiresActionArbitration::BlocksSquadSpatialMove(
			empMember->captureEmpiresActionOwnerSnapshot()))
			return false;

		memberIds.push_back(static_cast<RCBotOrder::RecipientId>(userId));
		memberPositions.push_back(position);
		if (position == 0)
		{
			++leaderCount;
			if (memberBot != this)
				return false;
		}
	}

	if (memberIds.size() < 2 || memberIds.size() > 64 || leaderCount != 1)
		return false;
	std::sort(memberPositions.begin(), memberPositions.end());
	if (std::adjacent_find(memberPositions.begin(), memberPositions.end()) !=
		memberPositions.end())
	{
		return false;
	}

	const double now = engine->Time();
	if (!std::isfinite(now))
		return false;
	RCBotCommanderMoveTestFixture::Request request;
	request.mode = RCBotCommanderMoveTestFixture::Mode::SQUAD;
	request.team = team;
	request.squadId = static_cast<RCBotOrder::RecipientId>(squadId);
	request.target = { target.x, target.y, target.z };
	g_empireSquadMoveRecipient.SetNavigationSinks(
		StartEmpiresSquadSpatialNavigation,
		CancelEmpiresSquadSpatialNavigation);
	g_empireSquadMoveRecipient.SetTelemetrySink(
		RecordCommanderMoveShadowTelemetry, this);
	RCBotSquadOrder::SquadMembershipObservation membership;
	const RCBotOrder::OrderId orderId =
		++g_nextEmpiresSquadMoveOrderId;
	const RCBotOrder::Generation orderGeneration =
		++g_nextEmpiresSquadMoveOrderGeneration;
	if (!RCBotCommanderMoveTestFixture::IssueSquadMove(request, memberIds,
		g_empireSquadMoveIdentityTracker, g_empireSquadMoveRecipient,
		orderId, orderGeneration, kEmpiresCommanderIssuerId, now, now + 300.0,
		&membership))
	{
		return false;
	}

	// Preempt competing foot/side modes across all participating squad members immediately
	// so the undispatched parent->child window never overlaps with skirmish, cover, move, or medic-wait.
	for (const RCBotOrder::RecipientId memberId : membership.members)
	{
		edict_t* memberEdict = CBotGlobals::playerByUserId(static_cast<int>(memberId));
		CBot* memberBot = memberEdict != nullptr ? CBots::getBotPointer(memberEdict) : nullptr;
		if (memberBot != nullptr)
		{
			static_cast<CBotEmpires*>(memberBot)->releaseCompetingEmpiresEngineerModes(
				EmpiresActionOwner::SQUAD_SPATIAL_MOVE, "squad-spatial");
		}
	}

	const RCBotOrder::OrderRecord parent =
		g_empireSquadMoveRecipient.ParentSnapshot();
	std::string memberList;
	for (const RCBotOrder::RecipientId memberId : membership.members)
	{
		if (!memberList.empty())
			memberList += ",";
		memberList += std::to_string(memberId);
	}
	const int leaderUserId = engine->GetPlayerUserId(m_pEdict);
	if (logger != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires commander squad move test issued team=%d squad_id=%d squad_recipient_id=%llu squad_generation=%llu parent_order_id=%llu parent_generation=%llu leader_userid=%d member_userids=%s target=(%.1f %.1f %.1f) navigation_sink=normal-auto-spatial-slots",
			team, squadId,
			static_cast<unsigned long long>(membership.recipient.id),
			static_cast<unsigned long long>(membership.recipient.generation),
			static_cast<unsigned long long>(parent.orderId),
			static_cast<unsigned long long>(parent.generation), leaderUserId,
			memberList.c_str(), target.x, target.y, target.z);
	}
	return true;
}

bool CBotEmpires::requestEmpiresRecoveryCaptureAcceptance(const char* phase)
{
	if (phase == nullptr ||
		(std::strcmp(phase, "prepare") != 0 &&
			std::strcmp(phase, "progress") != 0 &&
			std::strcmp(phase, "select") != 0) ||
		m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsFakeClient() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || m_pSchedules == nullptr ||
		engine == nullptr || gpGlobals == nullptr)
	{
		return false;
	}

	CBotMod* pCurrentMod = CBotGlobals::getCurrentMod();
	if (pCurrentMod == nullptr || pCurrentMod->getBotType() != BOTTYPE_EMPIRES)
		return false;
	const CEmpiresMod* pEmpiresMod = static_cast<const CEmpiresMod*>(pCurrentMod);
	if (pEmpiresMod->getCapturePoints().empty())
		return false;

	const auto clearCaptureAttempt = [this]()
	{
		if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
		m_capture.approachIssued = false;
		m_capture.holdIssued = false;
		m_capture.approachPoint = -1;
		m_capture.routeWaypoint = -1;
		m_capture.approachRetries = 0;
		m_capture.interruptionLatch.reset();
		clearEmpiresStartAnchorRecovery();
		m_capture.routeIssuedTime = -1.0f;
		m_capture.holdDeadline = 0.0f;
		m_capture.nextApproachTime = 0.0f;
		m_capture.nextApproachProgressLogTime = 0.0f;
		m_capture.rejectedPoint = -1;
		m_capture.rejectedUntil = 0.0f;
	};

	if (std::strcmp(phase, "select") == 0)
	{
		clearCaptureAttempt();
		const bool selected = requestEmpiresCaptureApproach();
		logger->Log(LogLevel::INFO,
			"Empires recovery acceptance capture=selector phase=select bot_userid=%d active=%d selected=%d subject=%d result=%s",
			engine->GetPlayerUserId(m_pEdict), eta_recovery_active.GetBool() ? 1 : 0,
			selected ? 1 : 0, m_capture.approachPoint,
			selected ? "CAPTURE_SELECTED" : "NO_CAPTURE_CANDIDATE");
		return true;
	}

	// Start from a fresh practical goal, then use the real selector to create
	// the CAPTURE episode and its identity.  The only forced input below is a
	// test-only invocation of the already-integrated domain terminal/progress
	// observation hook; no suppression bit or counter is written here.
	clearCaptureAttempt();
	endEmpiresRecoveryEpisode("TEST_FIXTURE_RESET");
	clearCaptureAttempt();
	if (!requestEmpiresCaptureApproach())
		return false;

	const RCBotRecovery::RecoveryEpisodeIdentity selectedIdentity =
		getRecoveryEpisodeIdentity();
	if (!selectedIdentity.IsActive() ||
		selectedIdentity.domain != RCBotRecovery::Domain::CAPTURE)
	{
		return false;
	}
	const std::string subject = selectedIdentity.subjectId;
	const std::uint64_t domainGeneration = selectedIdentity.domainGeneration;
	const std::uint64_t episodeId = selectedIdentity.episodeId;
	const std::uint64_t lifeGeneration = selectedIdentity.lifeGeneration;
	const int selectedPoint = m_capture.approachPoint;
	clearCaptureAttempt();

	observeEmpiresRecoveryDomainExhausted(
		"acceptance-capture-domain-exhausted-1");
	ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::CAPTURE,
		subject.c_str(), domainGeneration,
		"acceptance-capture-same-practical-goal-reuse");
	if (std::strcmp(phase, "progress") == 0)
	{
		observeEmpiresRecoveryProgress(
			"acceptance-meaningful-capture-progress");
		ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::CAPTURE,
			subject.c_str(), domainGeneration,
			"acceptance-capture-post-progress-reuse");
	}
	observeEmpiresRecoveryDomainExhausted(
		"acceptance-capture-domain-exhausted-2");
	logger->Log(LogLevel::INFO,
		"Empires recovery acceptance capture=prepared phase=%s bot_userid=%d active=%d subject=%s point=%d episode_id=%llu life_generation=%llu domain_generation=%llu",
		phase, engine->GetPlayerUserId(m_pEdict), eta_recovery_active.GetBool() ? 1 : 0,
		subject.c_str(), selectedPoint,
		static_cast<unsigned long long>(episodeId),
		static_cast<unsigned long long>(lifeGeneration),
		static_cast<unsigned long long>(domainGeneration));
	return true;
}

bool CBotEmpires::requestEmpiresRecoverySquadAcceptance()
{
	if (m_pEdict == nullptr ||
		m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsFakeClient() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || m_pSchedules == nullptr ||
		engine == nullptr || gpGlobals == nullptr)
	{
		return false;
	}

	CBotMod* pCurrentMod = CBotGlobals::getCurrentMod();
	if (pCurrentMod == nullptr || pCurrentMod->getBotType() != BOTTYPE_EMPIRES)
		return false;

	const auto clearSquadAttempt = [this]()
	{
		if (m_pSchedules != nullptr && !m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
	};

	// Reuse the normal shared-goal creation path if this leader has not yet
	// observed one.  The two failures below then enter handleEmpiresSquadGoal
	// itself, including the existing retry threshold and shadow hook.
	clearSquadAttempt();
	if (!hasActiveEmpiresSquadRecoveryGoal() && !handleEmpiresSquadGoal())
		return false;

	clearSquadAttempt();
	m_squad.goalRecoveryAttempts = 2;
	const bool firstFailureReturned = !handleEmpiresSquadGoal();
	if (!firstFailureReturned || !hasActiveEmpiresSquadRecoveryGoal())
		return false;

	// The first failure resets only local route bookkeeping. Re-entering the
	// same shared goal emits REUSE; the second forced route terminal then uses
	// the existing domain exhaustion hook and emits shadow-only telemetry.
	clearSquadAttempt();
	if (!handleEmpiresSquadGoal())
		return false;
	clearSquadAttempt();
	m_squad.goalRecoveryAttempts = 2;
	const bool secondFailureReturned = !handleEmpiresSquadGoal();
	const bool sharedGoalActive = hasActiveEmpiresSquadRecoveryGoal();
	logger->Log(LogLevel::INFO,
		"Empires recovery acceptance squad=fixture bot_userid=%d first_failure=%d second_failure=%d shared_goal_active=%d active=%d",
		engine->GetPlayerUserId(m_pEdict), firstFailureReturned ? 1 : 0,
		secondFailureReturned ? 1 : 0, sharedGoalActive ? 1 : 0,
		eta_recovery_active.GetBool() ? 1 : 0);
	return secondFailureReturned && sharedGoalActive;
}

bool CBotEmpires::requestEmpiresSquadSpatialNavigation(
	const RCBotSquadOrder::NavigationIntentRequest& request,
	std::uint64_t* requestToken)
{
	if (requestToken == nullptr || m_squadSpatial.childActive ||
		m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsDead() || m_pPlayerInfo->IsInAVehicle() ||
		m_pPlayerInfo->GetHealth() <= 0 ||
		engine == nullptr || engine->GetPlayerUserId(m_pEdict) !=
			static_cast<int>(request.memberId) ||
		request.parentOrder.orderId == 0 || request.parentOrder.generation == 0 ||
		request.childExecution.orderId == 0 ||
		request.childExecution.generation == 0 || request.slotId == 0 ||
		request.squadGeneration == 0 || request.decisionRevision == 0 ||
		request.formationGeneration == 0 ||
		!std::isfinite(request.target.x) || !std::isfinite(request.target.y) ||
		!std::isfinite(request.target.z) ||
		EmpiresActionArbitration::BlocksSquadSpatialMove(captureEmpiresActionOwnerSnapshot()))
	{
		return false;
	}
	const Vector target(request.target.x, request.target.y, request.target.z);
	if (!target.IsValid())
		return false;
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::SQUAD_SPATIAL_MOVE, "squad-spatial");
	if (!requestNavigation(target,
		RCBotNavigation::NavigationPolicy::AUTO,
		static_cast<int>(request.childExecution.orderId)))
	{
		return false;
	}
	m_squadSpatial.childActive = true;
	m_squadSpatial.parentOrder = request.parentOrder;
	m_squadSpatial.childExecution = request.childExecution;
	m_squadSpatial.memberId = request.memberId;
	m_squadSpatial.requestToken = *requestToken;
	m_squadSpatial.navigationIntentId = 0;
	m_squadSpatial.slotId = request.slotId;
	m_squadSpatial.generation = request.squadGeneration;
	m_squadSpatial.decisionRevision = request.decisionRevision;
	m_squadSpatial.formationGeneration = request.formationGeneration;
	m_squadSpatial.claimKind = request.claimResourceKind;
	m_squadSpatial.claimId = request.claimResourceId;
	m_squadSpatial.claimGeneration =
		request.claimResourceGeneration;
	m_squadSpatial.target = target;
	return true;
}

void CBotEmpires::cancelEmpiresSquadSpatialNavigation(
	const RCBotSquadOrder::NavigationIntentRequest& request,
	const std::uint64_t requestToken)
{
	if (!m_squadSpatial.childActive ||
		m_squadSpatial.parentOrder.orderId != request.parentOrder.orderId ||
		m_squadSpatial.parentOrder.generation !=
			request.parentOrder.generation ||
		m_squadSpatial.childExecution.orderId !=
			request.childExecution.orderId ||
		m_squadSpatial.childExecution.generation !=
			request.childExecution.generation ||
		m_squadSpatial.memberId != request.memberId ||
		(m_squadSpatial.requestToken != requestToken &&
			m_squadSpatial.navigationIntentId != requestToken))
	{
		return;
	}
	const std::uint64_t intentId = m_squadSpatial.navigationIntentId;
	m_squadSpatial.childActive = false;
	m_heal.patientHeld = false;
	m_humanHealWait.reset();
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
	m_squadSpatial.navigationIntentId = 0;
	m_squadSpatial.requestToken = 0;
	if (intentId != 0 && hasActiveNavigationIntent() &&
		m_navigationIntent.id == intentId)
		cancelNavigationAttempt("squad-spatial-replaced");
	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
}

void CBotEmpires::abortEmpiresSquadSpatialMovement(const char* reason)
{
	const double now = engine != nullptr ? engine->Time() : 0.0;
	if (m_squadSpatial.childActive)
	{
		const RCBotOrder::OrderKey parentOrder = m_squadSpatial.parentOrder;
		const RCBotOrder::RecipientId memberId = m_squadSpatial.memberId;
		const std::uint64_t intentId = m_squadSpatial.navigationIntentId;
		if (g_empireSquadMoveRecipient.HasActiveParent())
		{
			const RCBotOrder::OrderRecord parent = g_empireSquadMoveRecipient.ParentSnapshot();
			(void)g_empireSquadMoveRecipient.ObserveMemberLifecycle(
				parentOrder, parent.recipient, memberId,
				RCBotOrder::DetailReason::CANCELLED, now);
		}
		if (m_squadSpatial.childActive)
		{
			m_squadSpatial.childActive = false;
			m_squadSpatial.navigationIntentId = 0;
			m_squadSpatial.requestToken = 0;
			if (intentId != 0 && hasActiveNavigationIntent() && m_navigationIntent.id == intentId)
				cancelNavigationAttempt(reason != nullptr ? reason : "squad-spatial-preempted");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
		}
		return;
	}
	if (!g_empireSquadMoveRecipient.ChildrenDispatched() && ownsEmpiresSquadSpatialMovement())
	{
		(void)g_empireSquadMoveRecipient.CancelActiveParent(
			RCBotOrder::DetailReason::CANCELLED, now);
	}
}

bool CBotEmpires::ownsEmpiresSquadSpatialMovement() const
{
	if (engine == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !g_empireSquadMoveRecipient.HasActiveParent())
		return false;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (userId <= 0)
		return false;
	int squad = -1;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) ||
		squad <= 0)
		return false;
	const RCBotOrder::RecipientId scopedId =
		RCBotCommanderMoveTestFixture::TeamScopedSquadId(team,
			static_cast<RCBotOrder::RecipientId>(squad));
	const RCBotOrder::OrderRecord parent =
		g_empireSquadMoveRecipient.ParentSnapshot();
	RCBotSquadOrder::SquadMembershipObservation currentIdentity;
	const bool identityMatches =
		g_empireSquadMoveIdentityTracker.Current(scopedId, currentIdentity) &&
		currentIdentity.recipient == parent.recipient;
	return RCBotSquadMovement::ShouldSuppressLegacyMovement(
		parent.valid && parent.recipient.kind ==
			RCBotOrder::RecipientKind::SQUAD && parent.recipient.id == scopedId &&
			identityMatches,
		g_empireSquadMoveRecipient.HasActiveMovementForMember(
			static_cast<RCBotOrder::RecipientId>(userId)));
}

bool CBotEmpires::isEmpiresCommanderMoveActive() const
{
	// A failed NavMesh route releases the bot back to normal AI. The last target
	// remains recorded so the same Commander order is not retried every frame;
	// a changed target starts a fresh generation.
	return m_commanderMove.routeIssued &&
		!m_commanderMove.finished &&
		!m_commanderMove.failed &&
		!m_skirmish.pausedOrder;
}

bool CBotEmpires::isNearUncapturedEmpiresFlag(const float maxDist2D) const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || maxDist2D <= 0.0f)
		return false;
	if (m_navGoal.active && m_navGoal.arrivedAtCapture)
		return true;
	const int team = CClassInterface::getTeam(m_pEdict);
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	const CEmpiresMod* pMod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
	if (pMod == nullptr)
		return false;
	const Vector origin = CBotGlobals::entityOrigin(m_pEdict);
	for (const CEmpiresMod::CapturePointObservation& pt : pMod->getCapturePoints())
	{
		if (!pt.originKnown || pt.entityIndex <= 0)
			continue;
		if (pt.teamOwnerKnown && pt.teamOwner == team)
			continue;
		const bool capKnown = team == EMP_TEAM_NF ? pt.nfCappableKnown : pt.beCappableKnown;
		const int capVal = team == EMP_TEAM_NF ? pt.nfCappable : pt.beCappable;
		if (capKnown && capVal == 0)
			continue;
		const Vector anchor = pt.groundApproachKnown ? pt.groundApproachOrigin : pt.origin;
		if ((origin - anchor).Length2D() < maxDist2D && std::fabs(origin.z - anchor.z) < 260.0f)
			return true;
	}
	return false;
}

void CBotEmpires::logEmpiresCommanderMoveDiagnostic(const char* phase,
	const CBotCmd* outgoing, const bool force)
{
	if (logger == nullptr || engine == nullptr || gpGlobals == nullptr ||
		m_pEdict == nullptr || m_pEdict->IsFree())
		return;

	const float now = engine->Time();
	if (!force && now < m_commanderMove.nextDiagnosticLog)
		return;
	if (!force)
		m_commanderMove.nextDiagnosticLog = now + 0.5f;

	const CBotSchedule* schedule = nullptr;
	CBotTask* task = nullptr;
	const bool scheduleEmpty = m_pSchedules == nullptr ||
		m_pSchedules->isEmpty();
	if (!scheduleEmpty)
	{
		schedule = m_pSchedules->getCurrentSchedule();
		task = m_pSchedules->getCurrentTask();
	}
	char taskText[256] = {};
	if (task != nullptr)
		task->debugString(taskText, sizeof(taskText));

	const bool navHasNext = m_pNavigator != nullptr &&
		m_pNavigator->hasNextPoint();
	const int navWaypoint = navHasNext ?
		m_pNavigator->getCurrentWaypointID() : -1;
	const int navGoalId = navHasNext ?
		m_pNavigator->getCurrentGoalID() : -1;
	const int navRouteSize = m_pNavigator != nullptr ?
		m_pNavigator->getRouteSize() : -1;
	const Vector navNext = navHasNext && m_pNavigator != nullptr ?
		m_pNavigator->getNextPoint() : vec3_origin;
	const Vector navPrevious = m_pNavigator != nullptr ?
		m_pNavigator->getPreviousPoint() : vec3_origin;
	const Vector navGoalOrigin = m_pNavigator != nullptr ?
		m_pNavigator->getGoalOrigin() : vec3_origin;
	Vector velocity = vec3_origin;
	const bool velocityKnown = m_pEdict != nullptr &&
		CClassInterface::getVelocity(m_pEdict, &velocity);
	const Vector origin = getOrigin();

	logger->Log(LogLevel::INFO,
		"Empires commander-diag phase=%s curtime=%.3f owner_userid=%d generation=%d route_issued=%d test_active=%d finished=%d failed=%d target=(%.1f %.1f %.1f) previous_order_target=(%.1f %.1f %.1f) origin=(%.1f %.1f %.1f) schedule_empty=%d schedule=%s task=%s nav_has_next=%d nav_waypoint=%d nav_goal_id=%d nav_route_size=%d nav_next=(%.1f %.1f %.1f) nav_previous=(%.1f %.1f %.1f) nav_goal=(%.1f %.1f %.1f) move_to_valid=%d move_to=(%.1f %.1f %.1f) move_priority=%d move_look_priority=%d desired_move=(%.1f %.1f %.1f) buttons=0x%x view=(%.1f %.1f %.1f) velocity_known=%d velocity=(%.1f %.1f %.1f)",
		phase != nullptr ? phase : "unknown", now,
		engine->GetPlayerUserId(m_pEdict), m_commanderMove.generation,
		m_commanderMove.routeIssued ? 1 : 0,
		m_commanderMove.testActive ? 1 : 0,
		m_commanderMove.finished ? 1 : 0,
		m_commanderMove.failed ? 1 : 0,
		m_commanderMove.target.x, m_commanderMove.target.y,
		m_commanderMove.target.z,
		m_commanderMove.previousTarget.x,
		m_commanderMove.previousTarget.y,
		m_commanderMove.previousTarget.z,
		origin.x, origin.y, origin.z,
		scheduleEmpty ? 1 : 0,
		schedule != nullptr && schedule->getIDString() != nullptr ?
			schedule->getIDString() : "none",
		taskText[0] != 0 ? taskText : "none",
		navHasNext ? 1 : 0, navWaypoint, navGoalId, navRouteSize,
		navNext.x, navNext.y, navNext.z,
		navPrevious.x, navPrevious.y, navPrevious.z,
		navGoalOrigin.x, navGoalOrigin.y, navGoalOrigin.z,
		m_bMoveToIsValid ? 1 : 0, m_vMoveTo.x, m_vMoveTo.y, m_vMoveTo.z,
		m_iMovePriority, m_iMoveLookPriority,
		m_fForwardSpeed, m_fSideSpeed, m_fUpSpeed, m_iButtons,
		m_vViewAngles.x, m_vViewAngles.y, m_vViewAngles.z,
		velocityKnown ? 1 : 0, velocity.x, velocity.y, velocity.z);

	if (outgoing != nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires commander-diag-cmd phase=%s owner_userid=%d command_number=%d tick_count=%d final_forwardmove=%.1f final_sidemove=%.1f final_upmove=%.1f final_buttons=0x%x final_view=(%.1f %.1f %.1f) alter_owner=%s",
			phase != nullptr ? phase : "unknown",
			engine->GetPlayerUserId(m_pEdict), outgoing->command_number,
			outgoing->tick_count, outgoing->forwardmove, outgoing->sidemove,
			outgoing->upmove, outgoing->buttons, outgoing->viewangles.x,
			outgoing->viewangles.y, outgoing->viewangles.z,
			isEmpiresCommanderMoveActive() ? "commander-navigation" : "none");
	}
}

bool CBotEmpires::handleEmpiresCommanderMoveProviderNeutral()
{
	const double now = engine != nullptr ? engine->Time() : 0.0;
	if (m_commanderMove.shadow.HasActiveOrder() &&
		m_commanderMove.shadow.Update(now))
	{
		m_commanderMove.failed = true;
		if (m_commanderMove.target.IsValid())
			EmpiresAnalysis::RecordCommanderEvent(this,
				"COMMANDER_ORDER_CANCELLED", m_commanderMove.target,
				"deadline-expired");
		// The order deadline is independent of NavigationAttempt timeout.  Once
		// the order is terminal, release the still-active navigation owner but do
		// not create a retry or a replacement order.
		if (hasActiveNavigationIntent())
			cancelNavigationAttempt("commander-order-deadline");
		return false;
	}

	Vector target;
	bool synthetic = false;
	bool expired = false;
	int commandType = -1;

	// One stuck attempt (3 s without progress) used to drop the order for
	// good. While the same order stands, plan again from where the bot is.
	const EmpiresActionOwner currentOwnerBeforeOrder = evaluateEmpiresActionOwner().owner;
	const bool otherOwnerActiveBeforeOrder = currentOwnerBeforeOrder != EmpiresActionOwner::NONE &&
		currentOwnerBeforeOrder != EmpiresActionOwner::COMMANDER_MOVE;
	const bool specialActionOrCoverBlocksOrder = isEmpiresMortarActionActive() ||
		m_turretAttack.rocketUntil > 0.0f || isEmpiresScoutBinocularActionActive() ||
		isEmpiresMineActionActive() || m_hurtCover.coverScheduleActive || otherOwnerActiveBeforeOrder;
	if (m_commanderMove.routeIssued && m_commanderMove.failed &&
		m_commanderMove.stuck && m_commanderMove.retries < 10 && engine != nullptr &&
		engine->Time() >= m_commanderMove.retryAt && isAlive() && !specialActionOrCoverBlocksOrder)
	{
		const bool read = readEmpiresCommanderMove(target, synthetic, expired, commandType);
		const bool sameOrder = read ? !expired &&
			(target - m_commanderMove.target).LengthSqr() <=
				kEmpiresCommanderMoveTargetChangeRadius * kEmpiresCommanderMoveTargetChangeRadius :
			m_commanderMove.synthetic;
		if (sameOrder)
		{
			++m_commanderMove.retries;
			m_commanderMove.retryAt = engine->Time() + 2.0f;
			clearNavigationAttemptCooldownForStartAnchorRetry();
			m_commanderMove.routeIssued = false;
			m_commanderMove.retrying = true;
			if (m_commanderMove.synthetic)
			{
				m_commanderMove.testActive = true;
				m_commanderMove.testTarget = m_commanderMove.target;
			}
			RCBOT_DIAG("[RCBOT2] commander-move retry=%d from=(%.0f %.0f %.0f)\n",
				m_commanderMove.retries, getOrigin().x, getOrigin().y, getOrigin().z);
		}
	}

	const bool orderRead = readEmpiresCommanderMove(target, synthetic, expired, commandType);
	{
		int seenType = -1;
		if (m_pEdict != nullptr && readEmpiresIntProperty(m_pEdict, "m_iCommandType", seenType) &&
			seenType != m_commanderMove.orderSeenType)
		{
			m_commanderMove.orderSeenType = seenType;
			RCBOT_DIAG("[RCBOT2] commander-order seen type=%d read=%d target=(%.0f %.0f %.0f) issued=%d finished=%d failed=%d active_type=%d\n",
				seenType, orderRead ? 1 : 0, target.x, target.y, target.z, m_commanderMove.routeIssued ? 1 : 0,
				m_commanderMove.finished ? 1 : 0, m_commanderMove.failed ? 1 : 0, m_commanderMove.orderType);
		}
	}
	if (!orderRead)
	{
		// m_iCommandType left MOVE. The game ends a MOVE itself only within 100 of the
		// location (PostThink 0x669561, squared 10000); farther away 0 is an abort
		// (emp_unit_order 0, "Negative", team change) and 2/3/4 a new order (TODO 3.19).
		int liveType = -1;
		if (m_pEdict != nullptr && readEmpiresIntProperty(m_pEdict, "m_iCommandType", liveType) &&
			liveType == 0 && m_moveAnchor.active &&
			(getOrigin() - m_moveAnchor.pos).Length2D() > EmpiresPriority::kMoveAnchorRadius + 150.0f)
		{
			clearEmpiresMoveAnchor("native-cancel");
		}
		if (m_commanderMove.routeIssued && !m_commanderMove.finished &&
			!m_commanderMove.failed && !m_commanderMove.testActive && isAlive() &&
			m_pEdict != nullptr && readEmpiresIntProperty(m_pEdict, "m_iCommandType", liveType) &&
			liveType != m_commanderMove.orderType)
		{
			const float distToTarget = (getOrigin() - m_commanderMove.target).Length();
			if (m_commanderMove.orderType == kEmpiresCommanderMoveType && liveType == 0 && distToTarget <= 120.0f)
			{
				// Game auto-cleared Move on arrival (<= 100 HU): start 25-30 s Move anchor hold.
				m_commanderMove.finished = true;
				m_commanderMove.failed = false;
				if (hasActiveNavigationIntent())
					cancelNavigationAttempt("commander-move-native-arrived");
				if (rcbot_empires_human_order_strict.GetBool() && gpGlobals != nullptr)
				{
					const float holdSecs = randomFloat(EmpiresPriority::kMoveAnchorMinSeconds,
						EmpiresPriority::kMoveAnchorMaxSeconds);
					m_moveAnchor.active = true;
					m_moveAnchor.pos = m_commanderMove.target;
					m_moveAnchor.until = gpGlobals->curtime + holdSecs;
					m_moveAnchor.scanAt = 0.0f;
					m_commanderMove.shadow.BeginMoveAnchorHold(now, holdSecs,
						{ m_commanderMove.target.x, m_commanderMove.target.y, m_commanderMove.target.z });
					RCBOT_DIAG("[RCBOT2] commander-move anchor-start userid=%d secs=%.1f at=(%.0f %.0f %.0f) native_arrived=1\n",
						engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, holdSecs,
						m_moveAnchor.pos.x, m_moveAnchor.pos.y, m_moveAnchor.pos.z);
				}
				return false;
			}
			if (m_commanderMove.orderType != kEmpiresCommanderMoveType || distToTarget > 110.0f)
			{
				m_commanderMove.failed = true;
				clearEmpiresMoveAnchor(liveType == 0 ? "native-order-cleared" : "native-order-replaced");
				m_commanderMove.shadow.ObserveAbort(liveType == 0 ?
					RCBotOrder::DetailReason::CANCELLED : RCBotOrder::DetailReason::REPLACED, now);
				EmpiresAnalysis::RecordCommanderEvent(this, "COMMANDER_ORDER_CANCELLED",
					m_commanderMove.target, liveType == 0 ? "native-order-cleared" : "native-order-replaced");
				RCBOT_DIAG("[RCBOT2] commander-move result=CANCELLED type=%d dist=%.0f\n", liveType, distToTarget);
				if (hasActiveNavigationIntent())
					cancelNavigationAttempt("commander-order-cancelled");
				return false;
			}
		}
		// A cleared public sendprop is not a cancellation. Keep the active order
		// alive until the provider-neutral navigation path reports a result.
		if (!m_commanderMove.routeIssued ||
			m_commanderMove.finished || m_commanderMove.failed)
			return false;
		target = m_commanderMove.target;
		synthetic = m_commanderMove.testActive;
	}

	if (engine != nullptr)
	{
		// Keep the generic legacy stuck sentinel from competing with the active
		// NavigationAttempt. Provider progress and failure remain authoritative.
		m_bFailNextMove = false;
		m_fLastWaypointVisible = engine->Time();
	}

	// Attack location / attack target / guard stay set until the commander changes them (the
	// game ends only MOVE by distance). Once the route is done, the bot does its normal work
	// there; if that takes it too far from the order, it goes back (leash).
	if (orderRead && !synthetic && commandType >= 2 && commandType <= 4 && commandType == m_commanderMove.orderType &&
		m_commanderMove.routeIssued && (m_commanderMove.finished || m_commanderMove.failed) &&
		engine != nullptr && engine->Time() >= m_commanderMove.orderRearmAt && isAlive() && !specialActionOrCoverBlocksOrder)
	{
		const EmpiresPriority::GuardTargetKind guardKind = (commandType == 4)
			? classifyEmpiresGuardTarget(m_commanderMove.orderTargetEnt)
			: EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
		const EmpiresPriority::GuardLeashProfile guardProfile =
			EmpiresPriority::LeashProfileForGuardTarget(guardKind);
		const int selfIdx = m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : 0;
		const bool ownDirectorOrder = selfIdx > 0 && !EmpiresOrderIsFromSquadLeader(m_pEdict) &&
			EmpiresCommanderOrderIsOurs(getTeam(), selfIdx);
		int directorRole = EmpiresTeamDirector::ROLE_NONE;
		if (ownDirectorOrder)
		{
			const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(getTeam());
			if (board != nullptr && selfIdx < EmpiresTeamDirector::kMaxClients)
				directorRole = board->role[selfIdx];
		}
		const bool combatNow = m_footCombat.engaged ||
			(m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY));
		const float leash = EmpiresTeamDirector::SectorOrderLeashRadius(
			commandType, ownDirectorOrder, directorRole, combatNow, guardProfile.followTriggerDist);
		// After a failed route wait 30 s and keep the navigation cooldown (unreachable target, navmesh
		// trap: no restart every 5 s, expert review 15.11.).
		const bool failed = m_commanderMove.failed;
		const float completeRearmDelay = (commandType == 4 && guardKind == EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY)
			? 1.0f : (commandType == 4 ? 2.0f : (ownDirectorOrder && commandType == 2 ? 10.0f : 5.0f));
		m_commanderMove.orderRearmAt = engine->Time() + (failed ? 30.0f : completeRearmDelay);
		// Measure leash against the actual guarded entity origin (not only the stale offset spot)
		// so bots re-close promptly as soon as a guarded human player moves > 240 HU away.
		Vector leashOrigin = target;
		if (commandType == 4 && m_commanderMove.orderTargetEnt > 0 && gpGlobals != nullptr &&
			m_commanderMove.orderTargetEnt < gpGlobals->maxEntities)
		{
			edict_t* guardEnt = engine->PEntityOfEntIndex(m_commanderMove.orderTargetEnt);
			if (guardEnt != nullptr && !guardEnt->IsFree())
				leashOrigin = EmpiresBuildingWorldPos(guardEnt);
		}
		// A bot on its way to buy or drive a vehicle is not pulled back: the leash reset its walk to
		// the factory every few seconds (Coast, run 20261120-164515: 8x other-owner, no tank).
		if ((getOrigin() - leashOrigin).Length2D() > leash && m_vehicle.stage == EmpiresVehicleStage::NONE)
		{
			RCBOT_DIAG("[RCBOT2] commander-order rearm type=%d dist=%.0f leash=%.0f after=%s\n", commandType,
				(getOrigin() - leashOrigin).Length2D(), leash, failed ? "fail" : "complete");
			if (!failed)
				clearNavigationAttemptCooldownForStartAnchorRetry();
			m_commanderMove.routeIssued = false;
		}
	}

	const int userId = engine != nullptr && m_pEdict != nullptr ?
		engine->GetPlayerUserId(m_pEdict) : -1;
	// A followed unit (3/4) that moved: after a failed route only re-plan with the 30 s rearm delay.
	if (orderRead && !synthetic && m_commanderMove.routeIssued && m_commanderMove.failed &&
		(commandType == 3 || commandType == 4) && commandType == m_commanderMove.orderType &&
		engine != nullptr && engine->Time() < m_commanderMove.orderRearmAt)
		target = m_commanderMove.target;
	const bool targetChanged = !m_commanderMove.routeIssued ||
		(orderRead && !synthetic && commandType != m_commanderMove.orderType) ||
		(m_commanderMove.target - target).LengthSqr() >
			kEmpiresCommanderMoveTargetChangeRadius *
			kEmpiresCommanderMoveTargetChangeRadius;

	if (targetChanged)
	{
		const bool preFromSquadLeader = !synthetic && EmpiresOrderIsFromSquadLeader(m_pEdict);
		const bool preOwnBotOrder = synthetic || (!preFromSquadLeader && engine != nullptr && m_pEdict != nullptr &&
			EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict)));
		if ((specialActionOrCoverBlocksOrder || m_skirmish.active || m_skirmish.phase != 0) &&
			!m_commanderMove.testActive && preOwnBotOrder)
			return false;
		if (specialActionOrCoverBlocksOrder)
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COMMANDER_MOVE, "commander-order");
		const bool replacement = m_commanderMove.routeIssued &&
			!m_commanderMove.finished && !m_commanderMove.failed;
		if (replacement)
		{
			EmpiresAnalysis::RecordCommanderEvent(this,
				"COMMANDER_ORDER_REPLACED", m_commanderMove.target,
				"navigation-intent-replaced");
			// The protocol is terminal before the new order is issued. The old
			// intent is then cancelled while no adapter order is active, so its
			// terminal callback cannot mutate the replacement.
			m_commanderMove.shadow.ObserveReplacement(engine->Time());
			if (hasActiveNavigationIntent())
				cancelNavigationAttempt("commander-order-replaced");
			if (logger != nullptr)
				logger->Log(LogLevel::INFO,
					"Empires commander-move=route-reset owner_userid=%d generation=%d replacement=1 reason=new-target",
					userId, m_commanderMove.generation);
		}

		if (!m_commanderMove.retrying)
			m_commanderMove.retries = 0;
		m_commanderMove.retrying = false;
		m_commanderMove.stuck = false;
		m_commanderMove.synthetic = synthetic;
		m_commanderMove.routeIssued = true;
		m_commanderMove.finished = false;
		m_commanderMove.failed = false;
		m_commanderMove.previousTarget = m_commanderMove.target;
		m_commanderMove.target = target;
		m_commanderMove.orderType = commandType;
		++m_commanderMove.generation;
		clearEmpiresMoveAnchor("new-commander-order");
		const bool fromSquadLeader = !synthetic && EmpiresOrderIsFromSquadLeader(m_pEdict);
		// Synthetic moves are the plugin's own (refinery escort, test command), never a human's: they counted as
		// strict and ended the engineer's fights (bot-only matches 04.12.: 11-50 "strict=1" per match).
		const bool ownBotOrder = synthetic || (!fromSquadLeader && engine != nullptr && m_pEdict != nullptr &&
			EmpiresCommanderOrderIsOurs(getTeam(), engine->IndexOfEdict(m_pEdict)));
		const bool strictHumanOrder = EmpiresPriority::IsStrictHumanOrder(
			rcbot_empires_human_order_strict.GetBool(), commandType, ownBotOrder, false, fromSquadLeader);
		if (strictHumanOrder)
		{
			// Preempt side detours (deployables, turrets, crates, heal, join-fight, wreck/wall deconstruct) immediately like EngiBots.
			if (m_joinFight.contactId != 0)
				endEmpiresJoinFight("human-order");
			abortEmpiresWreckAndWallDeconstruct("human-order");
		}
		if (m_skirmish.active || m_skirmish.phase != 0)
			endEmpiresSkirmish(strictHumanOrder ? "human-order" : "commander-order");
		RCBOT_DIAG("[RCBOT2] commander-order start type=%d target=(%.0f %.0f %.0f) ent=%d dist=%.0f replacement=%d strict=%d squad_order=%d\n",
			commandType, target.x, target.y, target.z, commandType >= 3 ? m_commanderMove.orderTargetEnt : 0,
			(getOrigin() - target).Length(), replacement ? 1 : 0, strictHumanOrder ? 1 : 0, fromSquadLeader ? 1 : 0);
		m_commanderMove.navigationIntentId = 0;

		const char* source = synthetic ? "synthetic-test" : "EmpiresSendProp";
		const std::string commanderDetail = std::string("source=") + source +
			" command_type=" + std::to_string(commandType) +
			" order_expired=" + std::to_string(expired ? 1 : 0);
		const int legacyOrderId = EmpiresAnalysis::RecordCommanderEvent(this,
			"COMMANDER_ORDER_RECEIVED", target, commanderDetail.c_str());
		const int recipientIndex = userId > 0 ? userId :
			(engine != nullptr && m_pEdict != nullptr ?
				engine->IndexOfEdict(m_pEdict) : 0);
		const RCBotOrder::TargetPosition shadowTarget = {
			target.x, target.y, target.z
		};
		const double now = engine != nullptr ? engine->Time() : 0.0;
		m_commanderMove.shadow.ObserveNewMove(shadowTarget,
			legacyOrderId > 0 ?
				static_cast<RCBotOrder::OrderId>(legacyOrderId) : 0,
			kEmpiresCommanderIssuerId,
			recipientIndex > 0 ?
				static_cast<RCBotOrder::RecipientId>(recipientIndex) : 0,
			now, now + 300.0);
		m_commanderMove.shadow.SetOrderMetadata(commandType, strictHumanOrder, fromSquadLeader);

		const RCBotOrder::OrderKey order = m_commanderMove.shadow.ActiveKey();
		if (!requestNavigation(target,
			RCBotNavigation::NavigationPolicy::AUTO,
			static_cast<int>(order.orderId)))
		{
			m_commanderMove.failed = true;
			m_commanderMove.shadow.ObserveFailure(
				RCBotOrder::OrderOutcome::BLOCKED,
				RCBotOrder::DetailReason::FAILURE_REPORTED, now);
			EmpiresAnalysis::RecordCommanderEvent(this,
				"COMMANDER_ORDER_CANCELLED", target,
				"navigation-request-rejected");
			return false;
		}

		m_bFailNextMove = false;
		m_fWaypointStuckTime = 0.0f;
		m_fLastWaypointVisible = now;
		if (logger != nullptr)
			logger->Log(LogLevel::INFO,
				"Empires commander-move=started source=%s owner_userid=%d generation=%d target=(%.1f %.1f %.1f) navigation=provider-neutral-auto replacement=%d order_expired=%d",
				synthetic ? "synthetic-test" : "EmpiresSendProp", userId,
				m_commanderMove.generation, target.x, target.y, target.z,
				replacement ? 1 : 0, expired ? 1 : 0);
	}

	if (m_commanderMove.routeIssued &&
		!m_commanderMove.finished &&
		!m_commanderMove.failed)
		setMoveLookPriority(MOVELOOK_TASK);

	logEmpiresCommanderMoveDiagnostic("commander-handler", nullptr, false);
	return m_commanderMove.routeIssued &&
		!m_commanderMove.finished && !m_commanderMove.failed;
}

void CBotEmpires::getTasks(const unsigned iIgnore)
{
	// Drop passive medic-seek / patient-wait immediately at the start of getTasks() if an
	// enemy just entered LOS or another exclusive owner became active before modThink() ran,
	// so combat/order handlers can take over on this exact tick with zero 1-tick overlap.
	if ((isEmpiresHealPatientWaiting() || empiresSeekMedicActive()) &&
		EmpiresActionArbitration::BlocksMedicSeekWait(captureEmpiresActionOwnerSnapshot()))
	{
		abortEmpiresMedicSeekWait(
			(hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr) ? "enemy" : "busy");
	}

	// A current Phase-10.6 parent owns its snapshot members.  This gate also
	// covers the brief Parent->Decision dispatch window so legacy squad offsets
	// cannot acquire movement while validated child slots are being resolved.
	if (ownsEmpiresSquadSpatialMovement())
		return;

	if (handleEmpiresBarracksRepair())
		return;

	// A real Commander MOVE (or the test hook that drives this same consumer)
	// owns the objective until provider-neutral navigation reaches it, replaces
	// it, or reports a terminal failure. Normal bot navigation remains unchanged.
	if (handleEmpiresRocketVehicle())
		return;
	if (handleEmpiresGrenadeVehicle())
		return;
	if (handleEmpiresAntiVehicle())
		return;
	if (handleEmpiresMortarSoldier())
		return;
	// TODO 18 / Wave 2: while walking under a bot-commander sector order, let skirmish pause
	// the route when a visible enemy enters the engagement band. Under a strict human commander
	// order (Move, Attack, Guard en-route), march directly and return fire on the move instead.
	const bool orderActiveForSkirmish = m_commanderMove.routeIssued &&
		!m_commanderMove.finished && !m_commanderMove.failed;
	int humanOrderType = 0;
	const bool strictHumanOrderNow = hasActiveHumanCommanderOrder(&humanOrderType);
	const bool allowOrderSkirmishPause = !strictHumanOrderNow ||
		EmpiresPriority::HumanOrderAllowsSkirmishPause(true, humanOrderType, false);
	if ((m_skirmish.pausedOrder || (orderActiveForSkirmish && rcbot_empires_skirmish_pause_order.GetBool() && allowOrderSkirmishPause)) &&
		handleEmpiresSkirmish())
		return;
	// TODO 74 (Wave 3A): Handle enemy MG turret threats (incl. proactive Lv2/3 LOS cover)
	// before resuming synthetic bot-director sector moves, while strictly respecting
	// higher-priority action owners and explicit human commander orders inside.
	if (handleEmpiresTurretThreat())
		return;
	if (handleEmpiresCommanderMoveProviderNeutral())
	{
		// Nearby teammate engaged within 1500 HU: turn view toward the fight so squadmates acquire
		// the enemy squad together instead of walking past looking straight ahead.
		alertEmpiresNearbyContact();
		logEmpiresCommanderMoveDiagnostic("getTasks-commander-return", nullptr, false);
		return;
	}

	// Wave 2: post-Move anchor hold (25-30 s) and persistent Guard-order leash (~500 HU).
	// Engineers build/repair structures on-site; infantry secure locally without Director takeover.
	if (handleEmpiresMoveAnchorHold())
		return;
	if (handleEmpiresGuardOrderHold())
		return;

	if (commanderVehicleEntryActive() || m_buildAssign.stage > 0)
		return;

	// Buying, walking to and driving a vehicle replaces the normal goals.
	if (empiresVehicleOwnsBot())
		return;
	// Hurt and an engineer is coming to heal us (bot_empires_heal.cpp): wait for him.
	if (empiresHealPatientWaiting())
		return;
	// Badly hurt and walking to an engineer (TODO K5): the seek owns the route.
	if (empiresSeekMedicActive())
		return;

	// Seated (e.g. as passenger) the origin is vehicle-local: no foot planning.
	if (EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return;

	// Keep navigation from replacing the Grenadier's firing position while
	// a mortar or RPG action owns the input.
	if (isEmpiresMortarActionActive() || m_turretAttack.rocketUntil > 0.0f)
		return;

	// The explicit Engineer repair proof owns the input window until it
	// completes or times out.  Do not recreate a normal Goal-Roam schedule
	// while that debug-only action is active.
	if (isEmpiresEngineerRepairActionActive())
		return;

	if (isEmpiresEngineerResupplyActionActive())
		return;

	// A normal mine action owns its bounded input window. Do not recreate a
	// Goal-Roam schedule while the existing action waits for selection,
	// readiness or the engine's delayed deployment state.
	if (isEmpiresMineActionActive() || isEmpiresScoutBinocularActionActive())
		return;

	// The bounded Engineer build probe owns the bot's position and input
	// window after its route/setup phase.  Do not install a normal Goal-Roam
	// schedule underneath it while it waits for aim convergence or placement.
	if (isEmpiresEngineerBuildActionActive())
		return;

	// 3.25: active on-site build work (tier 1/2) ends hurt cover at once; a long open walk stays protected.
	const bool buildWorkPreemptsCover = EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
		m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
		(m_buildAssign.spot - getOrigin()).Length2D());
	if (m_hurtCover.meshCoverUntil > 0 && m_pSchedules && m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT) &&
		rcbot_empires_navmesh_hurt_cover.GetBool() &&
		EmpiresSkirmishLogic::ShouldEndHurtCover(0.0f, false, 0.0f, 1.0f, buildWorkPreemptsCover))
		m_hurtCover.meshCoverUntil = gpGlobals->curtime;
	if (m_hurtCover.meshCoverUntil > 0 && gpGlobals->curtime >= m_hurtCover.meshCoverUntil && m_pSchedules &&
		m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT))
	{
		m_pSchedules->removeSchedule(SCHED_GOOD_HIDE_SPOT);
		cancelNavigationAttempt("cover-ended");
	}
	const bool coverScheduleActive =
		m_pSchedules != nullptr &&
		m_pSchedules->isCurrentSchedule(SCHED_GOOD_HIDE_SPOT);
	if (coverScheduleActive)
	{
		if (!m_hurtCover.coverScheduleActive)
		{
			// Defensive recovery for a schedule created by the generic hurt path.
			// The Empires override normally marks this before the next Think.
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COVER, "cover-recovery");
			m_hurtCover.coverScheduleActive = true;
			RCBOT_DIAG("[RCBOT2] cover start userid=%d wait=-1 route=existing-CGotoHideSpotSched\n",
				engine->GetPlayerUserId(m_pEdict));
		}
		return;
	}

	if (m_hurtCover.coverScheduleActive)
	{
		RCBOT_DIAG("[RCBOT2] cover end userid=%d result=alive hp=%d\n", engine->GetPlayerUserId(m_pEdict),
			m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : -1);
		m_hurtCover.meshCoverUntil = 0;
		m_hurtCover.coverScheduleActive = false;
		m_footCombat.approachTarget = nullptr;
		m_footCombat.approachTaskIssued = false;
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
		logger->Log(LogLevel::INFO,
			"Empires gameplay cover=ended next=normal-ai");
	}

	if (handleEmpiresLawlietTask())
		return;

	bool lastEnemySearchEnded = false;
	bool lastEnemySearchReachedArea = false;
	const bool lastEnemySearchScheduleActive =
		m_pSchedules != nullptr &&
		m_pSchedules->isCurrentSchedule(SCHED_FOLLOW_LAST_ENEMY);

	if (m_footCombat.lastEnemySearchActive && !lastEnemySearchScheduleActive)
	{
		lastEnemySearchReachedArea = m_footCombat.lastEnemySearchTaskLogged;
		const bool enemyReacquired =
			hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
			m_pEnemy != nullptr &&
			CBotGlobals::entityIsValid(m_pEnemy) &&
			CBotGlobals::entityIsAlive(m_pEnemy) &&
			isEnemy(m_pEnemy, false);

		logger->Log(LogLevel::INFO,
			"Empires gameplay last-known-search=ended owner_userid=%d outcome=%s",
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			enemyReacquired ? "reacquired" :
				(m_footCombat.lastEnemySearchTaskLogged ? "expired-or-completed" :
					"path-failed-or-interrupted"));
		m_footCombat.lastEnemySearchActive = false;
		m_footCombat.lastEnemySearchTaskLogged = false;
		lastEnemySearchEnded = true;
	}

	if (m_footCombat.lastEnemySearchActive)
	{
		if (!m_footCombat.lastEnemySearchTaskLogged &&
			lastEnemySearchScheduleActive && m_pSchedules->getCurrentTask() != nullptr)
		{
			char taskName[128] = {};
			m_pSchedules->getCurrentTask()->debugString(taskName, sizeof(taskName));
			if (std::strncmp(taskName, "CFindLastEnemy", 14) == 0)
			{
				m_footCombat.lastEnemySearchTaskLogged = true;
				logger->Log(LogLevel::INFO,
					"Empires gameplay last-known-search=area-reached owner_userid=%d search_task=CFindLastEnemy position=(%.1f %.1f %.1f)",
					engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
					m_vLastSeeEnemy.x, m_vLastSeeEnemy.y, m_vLastSeeEnemy.z);
			}
		}

		return;
	}

	const bool busyJob = commanderDutyBlocksSideTasks() || m_buildAssign.stage > 0 ||
		m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_deploy.stage > 0 ||
		m_ammoCrate.stage > 0 || m_revive.target != 0 || m_heal.target != 0;
	const bool validLastEnemy =
		!busyJob &&
		!hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		!m_bLookedForEnemyLast &&
		m_pLastEnemy != nullptr &&
		m_fLastSeeEnemy > 0.0f &&
		m_fLastSeeEnemy + 10.0f > engine->Time() &&
		(m_vLastSeeEnemy - getOrigin()).Length2D() <= 2000.0f &&
		CBotGlobals::entityIsValid(m_pLastEnemy) &&
		CBotGlobals::entityIsAlive(m_pLastEnemy) &&
		isEnemy(m_pLastEnemy, false) &&
		wantToFollowEnemy() &&
		!EmpiresIsEngibot(m_pEdict); // EngiBots stay at the base (human test 15.11.)

	if (validLastEnemy && m_pSchedules != nullptr)
	{
		if (getRecoveryEpisodeIdentity().IsActive())
			endEmpiresRecoveryEpisode("GOAL_REPLACED");
		if (m_footCombat.approachTaskIssued)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay task=APPROACH_ENEMY cleared reason=los-lost-last-known");
		}

		// Empires currently has only the normal approach/goal-roam schedules.
		// Discard the stale direct-enemy route before installing the bounded
		// last-known route, so goal-roam cannot resume underneath it.
		// Tactical combat takes schedule ownership here; a live capture
		// records the cause so its resume does not spend retry budget.
		if (m_capture.approachIssued)
			m_capture.interruptionLatch.noteCombatInterruption();
		m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
		m_footCombat.approachTarget = nullptr;
		m_footCombat.approachTaskIssued = false;

		Vector vVelocity(0.0f, 0.0f, 0.0f);
		(void)CClassInterface::getVelocity(m_pLastEnemy, &vVelocity);

		CBotSchedule* pSchedule = new CBotSchedule();
		CFindPathTask* pFindPath =
			new CFindPathTask(m_vLastSeeEnemy, LOOK_LAST_ENEMY);
		if (CWaypoints::numWaypoints() == 0)
			pFindPath->setNavigationPolicy(RCBotNavigation::NavigationPolicy::NAVMESH_ONLY);
		pFindPath->setCompleteInterrupt(CONDITION_SEE_CUR_ENEMY);
		pFindPath->setNoInterruptions();
		pSchedule->addTask(pFindPath);
		pSchedule->addTask(new CFindLastEnemy(m_vLastSeeEnemy, vVelocity));
		pSchedule->setID(SCHED_FOLLOW_LAST_ENEMY);
		m_pSchedules->addFront(pSchedule);

		m_bLookedForEnemyLast = true;
		m_footCombat.lastEnemySearchActive = true;
		m_footCombat.lastEnemySearchTaskLogged = false;
		logger->Log(LogLevel::INFO,
			"Empires gameplay last-known-search=started owner_userid=%d target_index=%d target_userid=%d position=(%.1f %.1f %.1f) route=CFindPathTask search=CFindLastEnemy bounded_seconds=2-4",
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			engine != nullptr ? engine->IndexOfEdict(m_pLastEnemy) : -1,
			engine != nullptr ? engine->GetPlayerUserId(m_pLastEnemy) : -1,
			m_vLastSeeEnemy.x, m_vLastSeeEnemy.y, m_vLastSeeEnemy.z);
		return;
	}

	// A scout spots a far, unspotted enemy with the binoculars first (bot_empires_skirmish.cpp).
	if (handleEmpiresScoutBinoculars())
		return;

	// A visible enemy soldier inside the weapon band: side-step and keep distance instead of
	// running at him (bot_empires_skirmish.cpp). Outside the band the approach below closes in.
	if (handleEmpiresSkirmish())
		return;

	// Two teammates just fell next to me: fall back / take cover instead of approaching (TODO 8.2).
	if (handleEmpiresShaken())
		return;

	edict_t* pApproachTarget = m_footCombat.approachTarget.get();
	const bool validApproachTarget =
		m_footCombat.approachTaskIssued &&
		pApproachTarget != nullptr &&
		CBotGlobals::entityIsValid(pApproachTarget) &&
		CBotGlobals::entityIsAlive(pApproachTarget) &&
		isEnemy(pApproachTarget, false);
	if (validApproachTarget)
		maybeSpotEmpiresEnemy();

	// Set when the relevance gate ends an active pursuit. The think below
	// then routes into the normal no-enemy decisions (capture resume) instead
	// of re-issuing the approach for the still-visible enemy.
	bool pursuitDroppedForCapture = false;

	// Keep an already-issued route alive while an enemy temporarily leaves the
	// bot's view cone.  Visibility is required to acquire a target, but it is
	// not a safe reason to discard an active approach route.  Death, disconnect,
	// self/team changes still invalidate it through the checks below.
	if (m_footCombat.approachTaskIssued)
	{
		if (validApproachTarget)
		{
			// Bound pursuit while a valid capture owns the objective. A chase
			// whose enemy left the relevant area (or that dragged the bot too
			// far from the objective) ends here; the still-valid capture
			// resumes through the existing drain path without spending retry
			// budget (the latch recorded at the original wipe is consumed
			// there, exactly once). Without an owned capture this block is
			// untouched legacy behavior.
			if (m_capture.approachIssued &&
				isEmpiresCaptureApproachPointStillValid())
			{
				namespace CombatRelevance = RCBotEmpiresCombatRelevance;
				const float pursuitEnemyDistance =
					distanceFrom(pApproachTarget);
				const float pursuitEnemyObjectiveDistance =
					(CBotGlobals::entityOrigin(pApproachTarget) -
						m_capture.approachOrigin).Length();
				const float pursuitBotObjectiveDistance =
					distanceFrom(m_capture.approachOrigin);
				const bool pursuitRecentlyHurt = recentlyHurt(
					CombatRelevance::kSelfDefenseHurtWindowSeconds);
				CombatRelevance::PursuitDropReason dropReason =
					CombatRelevance::PursuitDropReason::NONE;
				if (CombatRelevance::DecidePursuitContinuation(
					CombatRelevance::CaptureOwnership{true, true},
					pursuitEnemyDistance, pursuitEnemyObjectiveDistance,
					pursuitBotObjectiveDistance, pursuitRecentlyHurt,
					&dropReason) == CombatRelevance::PursuitDecision::DROP)
				{
					const std::string correlation =
						getEmpiresCombatCorrelation(pApproachTarget);
					const std::string telemetryDetail =
						RCBotEmpiresCombatTelemetry::FormatDecision(
							"CONTINUE", "DROP",
							dropReason == CombatRelevance::PursuitDropReason::PURSUIT_DRAGGED_TOO_FAR ?
								"pursuit-dragged-too-far" : "enemy-left-relevant-area",
							"PURSUIT_TERMINATED") + ";" + correlation;
					EmpiresAnalysis::RecordBotEvent(this,
						"APPROACH_ENEMY_DROPPED", pApproachTarget,
						telemetryDetail.c_str());
					logger->Log(LogLevel::INFO,
						"Empires gameplay task=APPROACH_ENEMY dropped reason=%s decision_phase=CONTINUE decision=DROP caller_outcome=PURSUIT_TERMINATED owner_userid=%d owner_team=%d target_index=%d target_userid=%d target_team=%d capture_point=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f enemy_distance=%.1f enemy_objective_distance=%.1f objective_remaining=%.1f",
						dropReason == CombatRelevance::PursuitDropReason::PURSUIT_DRAGGED_TOO_FAR ?
							"pursuit-dragged-too-far" : "enemy-left-relevant-area",
						engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
						getTeam(),
						engine != nullptr ? engine->IndexOfEdict(pApproachTarget) : -1,
						engine != nullptr ? engine->GetPlayerUserId(pApproachTarget) : -1,
						playerinfomanager != nullptr && playerinfomanager->GetPlayerInfo(pApproachTarget) != nullptr ? playerinfomanager->GetPlayerInfo(pApproachTarget)->GetTeamIndex() : -1,
						m_capture.approachPoint,
						static_cast<unsigned long long>(m_capture.objectiveGeneration),
						static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
						gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
						pursuitEnemyDistance, pursuitEnemyObjectiveDistance,
						pursuitBotObjectiveDistance);
					m_footCombat.approachTarget = nullptr;
					m_footCombat.approachTaskIssued = false;
					if (m_pSchedules != nullptr)
						m_pSchedules->freeMemory();
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
					pursuitDroppedForCapture = true;
				}
			}

			// A failed, completed or preempted approach schedule (e.g. build-assign / deploy cleared
			// m_pSchedules) must not return early with an empty schedule while the old enemy stays
			// alive out of sight (canyon 20261128-211331: #12/#22/#11 stood idle for minutes after
			// finishing a building; #9 in 214026 stood idle 199 s until the distant enemy died).
			const float approachDistance = distanceFrom(pApproachTarget);
			if (!pursuitDroppedForCapture && m_pSchedules != nullptr && m_pSchedules->isEmpty())
			{
				const bool stillVisible = isVisible(pApproachTarget);
				if (approachDistance > 64.0f && stillVisible)
				{
					if (logger != nullptr)
					{
						const std::string correlation =
							getEmpiresCombatCorrelation(pApproachTarget);
						const std::string telemetryDetail =
							RCBotEmpiresCombatTelemetry::FormatDecision(
								"CONTINUE", "REARM", "schedule-empty",
								"REISSUE_PENDING") + ";" + correlation;
						EmpiresAnalysis::RecordBotEvent(this,
							"APPROACH_ENEMY_REARMED", pApproachTarget,
							telemetryDetail.c_str());
						logger->Log(LogLevel::INFO,
							"Empires gameplay task=APPROACH_ENEMY rearmed reason=schedule-empty decision_phase=CONTINUE decision=REARM caller_outcome=REISSUE_PENDING owner_userid=%d owner_team=%d target_index=%d target_userid=%d capture_point=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f distance=%.1f",
							engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
							getTeam(),
							engine != nullptr ? engine->IndexOfEdict(pApproachTarget) : -1,
							engine != nullptr ? engine->GetPlayerUserId(pApproachTarget) : -1,
							m_capture.approachPoint,
							static_cast<unsigned long long>(m_capture.objectiveGeneration),
							static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
							gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
							approachDistance);
					}
					m_footCombat.approachTarget = nullptr;
					m_footCombat.approachTaskIssued = false;
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
				}
				else if (!stillVisible)
				{
					m_footCombat.approachTarget = nullptr;
					m_footCombat.approachTaskIssued = false;
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
				}
				else
				{
					return;
				}
			}
			else if (!pursuitDroppedForCapture)
			{
				return;
			}
			// Dropped pursuits fall through to the no-enemy decisions below so
			// the still-valid capture resumes instead of re-arming.
		}
		else
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay task=APPROACH_ENEMY cleared reason=target-invalid-dead-or-team-changed");
			m_footCombat.approachTarget = nullptr;
			m_footCombat.approachTaskIssued = false;
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			if (m_pNavigator != nullptr)
				m_pNavigator->clear();
		}
	}

	edict_t* pEnemy = m_pEnemy.get();
	const bool validVisibleEnemy =
		pEnemy != nullptr &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY) &&
		CBotGlobals::entityIsValid(pEnemy) &&
		CBotGlobals::entityIsAlive(pEnemy) &&
		isEnemy(pEnemy, false) &&
		isVisible(pEnemy);
	if (validVisibleEnemy)
		maybeSpotEmpiresEnemy();

	// Objective-aware combat relevance: a distant, irrelevant enemy must not
	// displace a valid active capture objective. When the gate declines, the
	// think below runs the normal no-enemy decisions (capture resume) with
	// the capture schedule untouched. Weapon handling is a separate existing
	// path and still engages this enemy; spotting above still shares it.
	bool deferVisibleEnemyToObjective = false;
	if (validVisibleEnemy && !m_footCombat.approachTaskIssued &&
		m_capture.approachIssued &&
		isEmpiresCaptureApproachPointStillValid())
	{
		namespace CombatRelevance = RCBotEmpiresCombatRelevance;
		const float engageEnemyDistance = distanceFrom(pEnemy);
		const float engageEnemyObjectiveDistance =
			(CBotGlobals::entityOrigin(pEnemy) -
				m_capture.approachOrigin).Length();
		const bool engageRecentlyHurt = recentlyHurt(
			CombatRelevance::kSelfDefenseHurtWindowSeconds);
		if (CombatRelevance::DecideVisibleEnemyEngagement(
			CombatRelevance::CaptureOwnership{true, true},
			engageEnemyDistance, engageEnemyObjectiveDistance,
			engageRecentlyHurt) == CombatRelevance::EngagementDecision::IGNORE)
		{
			deferVisibleEnemyToObjective = true;
			// Throttled: this evaluation runs every think while the enemy
			// stays visible. The timestamp never feeds a decision (REL-X1).
			if (engine->Time() >= m_footCombat.relevanceIgnoreLogTime)
			{
				m_footCombat.relevanceIgnoreLogTime = engine->Time() + 10.0f;
				const std::string correlation =
					getEmpiresCombatCorrelation(pEnemy);
				const std::string telemetryDetail =
					RCBotEmpiresCombatTelemetry::FormatDecision(
						"ACQUIRE", "DEFER", "enemy-irrelevant-to-capture",
						"CAPTURE_PRESERVED") + ";" + correlation;
				EmpiresAnalysis::RecordBotEvent(this,
					"APPROACH_ENEMY_DEFERRED", pEnemy,
					telemetryDetail.c_str());
				logger->Log(LogLevel::INFO,
					"Empires gameplay task=APPROACH_ENEMY deferred reason=enemy-irrelevant-to-capture decision_phase=ACQUIRE decision=DEFER caller_outcome=CAPTURE_PRESERVED owner_userid=%d owner_team=%d target_index=%d target_userid=%d target_team=%d capture_point=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f enemy_distance=%.1f enemy_objective_distance=%.1f",
					engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
					getTeam(),
					engine != nullptr ? engine->IndexOfEdict(pEnemy) : -1,
					engine != nullptr ? engine->GetPlayerUserId(pEnemy) : -1,
					playerinfomanager != nullptr && playerinfomanager->GetPlayerInfo(pEnemy) != nullptr ? playerinfomanager->GetPlayerInfo(pEnemy)->GetTeamIndex() : -1,
					m_capture.approachPoint,
					static_cast<unsigned long long>(m_capture.objectiveGeneration),
					static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
					gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
					engageEnemyDistance, engageEnemyObjectiveDistance);
			}
		}
	}

	if (!validVisibleEnemy || pursuitDroppedForCapture ||
		deferVisibleEnemyToObjective)
	{
		if (m_footCombat.approachTaskIssued || m_footCombat.approachTarget.get() != nullptr)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay task=APPROACH_ENEMY cleared reason=target-invalid-dead-or-not-visible");
			m_footCombat.approachTarget = nullptr;
			m_footCombat.approachTaskIssued = false;
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			if (m_pNavigator != nullptr)
				m_pNavigator->clear();
		}

		// A normal Engineer resupply route owns only the trip to a current-team
		// ammo crate.  Once the route arrives, the existing bounded action performs
		// the real IN_USE interaction; after completion/failure, normal goal choice
		// resumes.
		if (m_engSupport.resupplyTaskIssued)
		{
			if (m_engResupplyAction.state ==
				EmpiresEngineerResupplyActionState::COMPLETE ||
				m_engResupplyAction.state ==
				EmpiresEngineerResupplyActionState::FAILED)
			{
				if (m_engResupplyAction.state ==
					EmpiresEngineerResupplyActionState::COMPLETE)
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_RESUPPLY_COMPLETED", nullptr,
						"normal-goal-action-complete");
				m_engSupport.resupplyTaskIssued = false;
				m_engSupport.resupplyWaypoint = -1;
				m_engSupport.resupplyWaypointOrigin = vec3_origin;
				m_engSupport.nextResupplyTime = engine->Time() + 30.0f;
			}
			else if (isEmpiresEngineerResupplyActionActive())
			{
				return;
			}
			else if (m_pSchedules != nullptr && m_pSchedules->isEmpty())
			{
				const float waypointDistance =
					distanceFrom(m_engSupport.resupplyWaypointOrigin);
				if (waypointDistance > 96.0f)
				{
					const bool navigatorHasNextPoint =
						m_pNavigator != nullptr && m_pNavigator->hasNextPoint();
					const int navigatorCurrentWaypoint = navigatorHasNextPoint ?
						m_pNavigator->getCurrentWaypointID() : -1;
					const int navigatorGoalWaypoint = m_pNavigator != nullptr ?
						m_pNavigator->getCurrentGoalID() : -1;
					const int navigatorRouteSize = m_pNavigator != nullptr ?
						m_pNavigator->getRouteSize() : -1;
					const Vector currentOrigin = getOrigin();
					logger->Log(LogLevel::WARN,
						"Empires gameplay engineer-resupply=result=FAILED reason=route-did-not-reach-waypoint waypoint=%d distance=%.1f origin=(%.1f %.1f %.1f) navigator_has_next=%d navigator_current=%d navigator_goal=%d navigator_route_size=%d",
						m_engSupport.resupplyWaypoint, waypointDistance,
						currentOrigin.x, currentOrigin.y, currentOrigin.z,
						navigatorHasNextPoint ? 1 : 0, navigatorCurrentWaypoint,
						navigatorGoalWaypoint, navigatorRouteSize);
					m_engSupport.resupplyTaskIssued = false;
					m_engSupport.resupplyWaypoint = -1;
					m_engSupport.resupplyWaypointOrigin = vec3_origin;
					m_engSupport.nextResupplyTime = engine->Time() + 15.0f;
				}
				else if (requestEmpiresEngineerResupplyOnce(false))
				{
					logger->Log(LogLevel::INFO,
						"Empires gameplay engineer-resupply=action-started waypoint=%d mode=normal-goal",
						m_engSupport.resupplyWaypoint);
					return;
				}
				else
				{
					logger->Log(LogLevel::WARN,
						"Empires gameplay engineer-resupply=result=FAILED reason=action-rejected waypoint=%d",
						m_engSupport.resupplyWaypoint);
					m_engSupport.resupplyTaskIssued = false;
					m_engSupport.resupplyWaypoint = -1;
					m_engSupport.resupplyWaypointOrigin = vec3_origin;
					m_engSupport.nextResupplyTime = engine->Time() + 15.0f;
				}
			}
			else
			{
				return;
			}
		}

		const bool engineerResupplyCanReplaceRoam =
			m_pSchedules != nullptr &&
			(m_pSchedules->isEmpty() ||
				m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN));
		const bool engineerResupplyNeeded = isEmpiresEngineerResupplyNeeded();
		if (m_engResupplyAction.depletionOnly &&
			m_engResupplyAction.state ==
				EmpiresEngineerResupplyActionState::COMPLETE &&
			!m_engResupplyAction.handoffCheckLogged)
		{
			const int engineerTeam = getTeam();
			const char* primaryName =
				m_pPrimaryWeapon != nullptr &&
				m_pPrimaryWeapon->getWeaponInfo() != nullptr &&
				m_pPrimaryWeapon->getWeaponInfo()->getWeaponName() != nullptr ?
				m_pPrimaryWeapon->getWeaponInfo()->getWeaponName() : "<none>";
			const int primaryClip = m_pPrimaryWeapon != nullptr ?
				m_pPrimaryWeapon->getClip1(this) : -1;
			const int primaryAmmo = m_pPrimaryWeapon != nullptr ?
				m_pPrimaryWeapon->getAmmo(this) : -1;
			const bool primaryOutOfAmmo = m_pPrimaryWeapon != nullptr &&
				m_pPrimaryWeapon->outOfAmmo(this);
			const edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
			int activeClip = -1;
			int activeAmmoType = -1;
			int activeAmmo = -1;
			if (activeWeapon != nullptr && !activeWeapon->IsFree())
			{
				int activeClip2 = -1;
				int activeAmmoType2 = -1;
				CClassInterface::getWeaponClip(const_cast<edict_t*>(activeWeapon),
					&activeClip, &activeClip2);
				CClassInterface::getAmmoTypes(const_cast<edict_t*>(activeWeapon),
					&activeAmmoType, &activeAmmoType2);
				if (activeAmmoType >= 0)
					activeAmmo = getAmmo(static_cast<std::size_t>(activeAmmoType));
			}
			edict_t* pSource = nullptr;
			Vector sourceOrigin = vec3_origin;
			const bool sourceFound = findEmpiresEngineerAmmoSource(engineerTeam,
				pSource, sourceOrigin);
			const int selectedWaypoint = sourceFound ?
				CWaypoints::nearestWaypointGoal(-1, sourceOrigin, 2048.0f,
					engineerTeam) : -1;
			// The closest waypoint is not necessarily a usable handoff point:
			// on emp_streetsoffire the ammo crate sits behind map geometry from
			// waypoint 184. Prefer a team-usable waypoint with a direct trace to
			// the source, even when it is slightly farther from the crate.
			const int selectedWaypointWithVisibility = sourceFound ?
				CWaypointLocations::NearestWaypoint(sourceOrigin, 4096.0f, -1,
					true, false, true, nullptr, false, engineerTeam) : -1;
			CWaypoint* pWaypoint = selectedWaypoint >= 0 ?
				CWaypoints::getWaypoint(selectedWaypoint) : nullptr;
			logger->Log(LogLevel::INFO,
				"Empires gameplay engineer-resupply=handoff-check team=%d primary=%s primary_has=%d primary_clip=%d primary_ammo=%d primary_out_of_ammo=%d active_weapon=%s active_clip=%d active_ammo_type=%d active_ammo=%d needed=%d schedule_can_replace_roam=%d schedule_empty=%d now=%.3f next_time=%.3f source_found=%d source_index=%d source_origin=(%.1f %.1f %.1f) selected_waypoint=%d selected_waypoint_with_visibility=%d waypoint_used=%d waypoint_for_team=%d",
				engineerTeam, primaryName, m_pPrimaryWeapon != nullptr &&
				m_pPrimaryWeapon->hasWeapon() ? 1 : 0, primaryClip, primaryAmmo,
				primaryOutOfAmmo ? 1 : 0,
				activeWeapon != nullptr && !activeWeapon->IsFree() &&
				activeWeapon->GetClassName() != nullptr ? activeWeapon->GetClassName() : "<none>",
				activeClip, activeAmmoType, activeAmmo,
				engineerResupplyNeeded ? 1 : 0,
				engineerResupplyCanReplaceRoam ? 1 : 0,
				m_pSchedules != nullptr && m_pSchedules->isEmpty() ? 1 : 0,
				engine->Time(), m_engSupport.nextResupplyTime,
				sourceFound ? 1 : 0,
				pSource != nullptr ? engine->IndexOfEdict(pSource) : -1,
				sourceOrigin.x, sourceOrigin.y, sourceOrigin.z, selectedWaypoint,
				selectedWaypointWithVisibility,
				pWaypoint != nullptr && pWaypoint->isUsed() ? 1 : 0,
				pWaypoint != nullptr && pWaypoint->forTeam(engineerTeam) ? 1 : 0);
			m_engResupplyAction.handoffCheckLogged = true;
		}
		if (!m_engSupport.resupplyTaskIssued &&
			engineerResupplyCanReplaceRoam &&
			engine->Time() >= m_engSupport.nextResupplyTime &&
			engineerResupplyNeeded)
		{
			const int engineerTeam = getTeam();
			edict_t* pSource = nullptr;
			Vector sourceOrigin = vec3_origin;
			if (findEmpiresEngineerAmmoSource(engineerTeam, pSource, sourceOrigin))
			{
				const bool useNavMesh = RCBotNavMesh::IsLoaded();
				int nearestWaypoint = -1;
				int visibleWaypoint = -1;
				int selectedWaypoint = -1;
				CWaypoint* pWaypoint = nullptr;
				if (!useNavMesh)
				{
					nearestWaypoint = CWaypoints::nearestWaypointGoal(
						-1, sourceOrigin, 2048.0f, engineerTeam);
					visibleWaypoint = CWaypointLocations::NearestWaypoint(
						sourceOrigin, 4096.0f, -1, true, false, true, nullptr, false,
						engineerTeam);
					selectedWaypoint = visibleWaypoint >= 0 ? visibleWaypoint : nearestWaypoint;
					pWaypoint = selectedWaypoint >= 0 ? CWaypoints::getWaypoint(selectedWaypoint) : nullptr;
				}
				if (useNavMesh || (pWaypoint != nullptr && pWaypoint->isUsed() &&
					pWaypoint->forTeam(engineerTeam)))
				{
					m_bFailNextMove = false;
					m_fWaypointStuckTime = 0.0f;
					m_fLastWaypointVisible = 0.0f;
					if (!m_pSchedules->isEmpty())
						m_pSchedules->freeMemory();
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
					CBotSchedule* pResupplySchedule = new CBotSchedule();
					CFindPathTask* pResupplyPath = useNavMesh ?
						new CFindPathTask(sourceOrigin, LOOK_WAYPOINT) :
						new CFindPathTask(selectedWaypoint, LOOK_WAYPOINT);
					if (useNavMesh)
						pResupplyPath->setNavigationPolicy(RCBotNavigation::NavigationPolicy::NAVMESH_ONLY);
					pResupplySchedule->addTask(pResupplyPath);
					pResupplyPath->setNoInterruptions();
					if (!useNavMesh && pWaypoint != nullptr)
						pResupplySchedule->addTask(new CMoveToTask(pWaypoint->getOrigin()));
					CMoveToTask* pSourceApproach = new CMoveToTask(sourceOrigin);
					// The source is not itself represented by a nearby waypoint on
					// emp_streetsoffire. The final direct leg can briefly increase
					// Euclidean distance while the player clears the waypoint
					// geometry; do not let the generic looping-origin guard end this
					// one deliberate ammo-crate approach early.
					pSourceApproach->ignoreDistanceIncrease();
					pResupplySchedule->addTask(pSourceApproach);
					m_pSchedules->addFront(pResupplySchedule);
					m_engSupport.resupplyTaskIssued = true;
					// The normal-goal handoff follows the bounded depletion probe.
					// That probe legitimately ends in COMPLETE; the route must begin
					// with a fresh action state so the completed precondition cannot
					// clear the newly issued schedule on the next Think.
					m_engResupplyAction.state =
						EmpiresEngineerResupplyActionState::IDLE;
					m_engSupport.resupplyWaypoint = selectedWaypoint;
					m_engSupport.resupplyWaypointOrigin = sourceOrigin;
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_SUPPORT_SELECTED", pSource,
						"ammo-crate;normal-goal");
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_RESUPPLY_STARTED", pSource,
						"normal-goal-route");
					const Vector anchorOrigin = pWaypoint != nullptr ? pWaypoint->getOrigin() : sourceOrigin;
					logger->Log(LogLevel::INFO,
						"Empires gameplay engineer-resupply=route-started source_index=%d source_class=%s waypoint=%d waypoint_selection=%s nearest_waypoint=%d visible_waypoint=%d anchor=(%.1f %.1f %.1f) target=(%.1f %.1f %.1f) reason=primary-out-of-ammo route=%s",
						engine->IndexOfEdict(pSource), pSource->GetClassName(),
						selectedWaypoint, useNavMesh ? "navmesh" : (visibleWaypoint >= 0 ? "visible" : "nearest"),
						nearestWaypoint, visibleWaypoint, anchorOrigin.x, anchorOrigin.y, anchorOrigin.z,
						sourceOrigin.x, sourceOrigin.y, sourceOrigin.z,
						useNavMesh ? "NAVMESH_ONLY+CMoveToTask" : "existing-CFindPathTask+CMoveToTask+direct-source-approach");
					return;
				}
			}

			m_engSupport.nextResupplyTime = engine->Time() + 5.0f;
		}

		// An Engineer support action owns the current building until the normal
		// kit action reports progress or failure. Nearby support is reselected
		// quickly so a newly built structure can be worked on over multiple normal
		// repair pulses; routed support keeps its existing conservative cooldown.
		if (m_engSupport.taskIssued)
		{
			const bool supportActionCompleted =
				m_engRepairAction.state ==
				EmpiresEngineerRepairActionState::COMPLETE;
			if (m_engRepairAction.state ==
				EmpiresEngineerRepairActionState::COMPLETE ||
				m_engRepairAction.state ==
				EmpiresEngineerRepairActionState::FAILED)
			{
				if (supportActionCompleted)
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_REPAIR_COMPLETED", nullptr,
						"normal-goal-action-complete");
				if (supportActionCompleted)
				{
					// A completed repair proves this route anchor is usable again.
					m_engSupport.rejectedBuildingIndex = -1;
					m_engSupport.rejectedWaypoint = -1;
					m_engSupport.rejectedUntil = 0.0f;
				}
				m_engSupport.taskIssued = false;
				m_engSupport.nearby = false;
				m_engSupport.buildingIndex = -1;
				m_engSupport.waypoint = -1;
				m_engSupport.waypointOrigin = vec3_origin;
				m_engSupport.nextTime = engine->Time() +
					(supportActionCompleted ? 0.5f : 5.0f);
			}
			else if (m_pSchedules != nullptr && m_pSchedules->isEmpty())
			{
				const float waypointDistance =
					distanceFrom(m_engSupport.waypointOrigin);
				if (waypointDistance > 96.0f)
				{
					m_engSupport.rejectedBuildingIndex =
						m_engSupport.buildingIndex;
					m_engSupport.rejectedWaypoint =
						m_engSupport.waypoint;
					m_engSupport.rejectedUntil = engine->Time() + 60.0f;
					logger->Log(LogLevel::WARN,
						"Empires gameplay engineer-support=result=FAILED reason=route-did-not-reach-waypoint building_index=%d waypoint=%d distance=%.1f rejected_until=%.1f",
						m_engSupport.buildingIndex,
						m_engSupport.waypoint, waypointDistance,
						m_engSupport.rejectedUntil);
					m_engSupport.taskIssued = false;
					m_engSupport.nearby = false;
					m_engSupport.buildingIndex = -1;
					m_engSupport.waypoint = -1;
					m_engSupport.waypointOrigin = vec3_origin;
					m_engSupport.nextTime = engine->Time() + 15.0f;
				}
				else if (requestEmpiresEngineerRepairOnce(
					m_engSupport.buildingIndex))
				{
					logger->Log(LogLevel::INFO,
						"Empires gameplay engineer-support=repair-started building_index=%d waypoint=%d",
						m_engSupport.buildingIndex,
						m_engSupport.waypoint);
					return;
				}
				else
				{
					if (m_engSupport.waypoint >= 0)
					{
						m_engSupport.rejectedBuildingIndex =
							m_engSupport.buildingIndex;
						m_engSupport.rejectedWaypoint =
							m_engSupport.waypoint;
						m_engSupport.rejectedUntil = engine->Time() + 60.0f;
					}
					logger->Log(LogLevel::WARN,
						"Empires gameplay engineer-support=result=FAILED reason=repair-action-rejected building_index=%d waypoint=%d rejected_until=%.1f",
						m_engSupport.buildingIndex,
						m_engSupport.waypoint,
						m_engSupport.rejectedWaypoint >= 0 ?
							m_engSupport.rejectedUntil : 0.0f);
					m_engSupport.taskIssued = false;
					m_engSupport.nearby = false;
					m_engSupport.buildingIndex = -1;
					m_engSupport.waypoint = -1;
					m_engSupport.waypointOrigin = vec3_origin;
					m_engSupport.nextTime = engine->Time() + 15.0f;
				}
			}
			else
			{
				return;
			}
		}

		// Playtest 10.12.: Opportunistic build-assist — if a free Engineer passes within ~1000 HU
		// of any unfinished friendly building (incl. human-placed structures), stop and help build
		// it via requestEmpiresBuildAssignment (which picks an open stand spot and avoids crowding).
		if (!m_engSupport.taskIssued &&
			evaluateEmpiresActionOwner().owner == EmpiresActionOwner::NONE &&
			engine->Time() >= m_engSupport.unbuiltAssistNext)
		{
			m_engSupport.unbuiltAssistNext = engine->Time() + 1.5f;
			float unbuiltDist = 0.0f;
			int unbuiltHp = 0, unbuiltMaxHp = 0;
			if (edict_t* nearbyUnbuilt = findEmpiresNearbyUnbuiltBuilding(unbuiltDist, unbuiltHp, unbuiltMaxHp))
			{
				if (requestEmpiresBuildAssignment(nearbyUnbuilt))
				{
					RCBOT_DIAG("[RCBOT2] engineer nearby-unbuilt-assist userid=%d building=%d class=%s hp=%d/%d dist=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(nearbyUnbuilt),
						nearbyUnbuilt->GetClassName() != nullptr ? nearbyUnbuilt->GetClassName() : "?",
						unbuiltHp, unbuiltMaxHp, unbuiltDist);
					return;
				}
			}
		}

		const bool engineerSupportCanReplaceRoam =
			m_pSchedules != nullptr &&
			(m_pSchedules->isEmpty() ||
				m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN)) &&
			evaluateEmpiresActionOwner().owner == EmpiresActionOwner::NONE;
		if (!m_engSupport.taskIssued &&
			engineerSupportCanReplaceRoam &&
			engine->Time() >= m_engSupport.nextTime)
		{
			int nearbyBuildingIndex = -1;
			if (findEmpiresEngineerNearbySupportTarget(nearbyBuildingIndex))
			{
				edict_t* nearbyBuilding = engine->PEntityOfEntIndex(nearbyBuildingIndex);
				bool needSurfaceReposition = false;
				if (nearbyBuilding != nullptr && !nearbyBuilding->IsFree())
				{
					Vector aimCheck = vec3_origin;
					const bool aimClear = findEmpiresKitAim(nearbyBuilding, getEyePosition(), aimCheck);
					std::vector<Vector> nearbyHelpers;
					collectEmpiresBuildingHelperSpots(nearbyBuildingIndex, nearbyHelpers);
					bool crowdedHere = false;
					for (const Vector& hp : nearbyHelpers)
					{
						if ((hp - getOrigin()).Length2D() < EmpiresEngineerSurface::kTightTeammateSpacing)
						{
							crowdedHere = true;
							break;
						}
					}
					EmpiresEngineerSurface::BuildingObb nbObb;
					float nbBaseZ = 0.0f;
					EmpiresEngineerSurface::BuildingSurfaceKind nbKind =
						EmpiresEngineerSurface::BuildingSurfaceKind::Standard;
					bool inLane = false;
					if (BuildEmpiresSurfaceObb(nearbyBuilding, nbObb, nbBaseZ, nbKind))
					{
						const Vector o = getOrigin();
						inLane = EmpiresEngineerSurface::IsInVehicleLaneExclusion(
							nbKind, nbObb, { o.x, o.y, o.z },
							HasActiveVehicleInBuildingLane(nbKind, nbObb));
					}
					needSurfaceReposition = !aimClear || crowdedHere || inLane;
				}
				if (needSurfaceReposition && nearbyBuilding != nullptr &&
					requestEmpiresBuildAssignment(nearbyBuilding))
				{
					return;
				}
				if (requestEmpiresEngineerRepairOnce(nearbyBuildingIndex, true))
				{
					m_engSupport.taskIssued = true;
					m_engSupport.nearby = true;
					m_engSupport.buildingIndex = nearbyBuildingIndex;
					m_engSupport.waypoint = -1;
					m_engSupport.waypointOrigin = getOrigin();
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_SUPPORT_SELECTED", nullptr,
						"nearby-building;normal-goal");
					EmpiresAnalysis::RecordBotEvent(this,
						"ENGINEER_REPAIR_STARTED", nullptr,
						"nearby-building;normal-goal");
					logger->Log(LogLevel::INFO,
						"Empires gameplay engineer-support=nearby-repair-started index=%d userid=%d building_index=%d mode=normal-goal",
						engine->IndexOfEdict(m_pEdict),
						engine->GetPlayerUserId(m_pEdict), nearbyBuildingIndex);
					return;
				}
			}

			int buildingIndex = -1;
			int supportWaypoint = -1;
			Vector supportWaypointOrigin = vec3_origin;
			if (findEmpiresEngineerSupportTarget(buildingIndex, supportWaypoint,
				supportWaypointOrigin))
			{
				if (!m_pSchedules->isEmpty())
				{
					m_pSchedules->freeMemory();
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
				}
				CBotSchedule* pSupportSchedule = new CBotSchedule();
				pSupportSchedule->addTask(new CFindPathTask(supportWaypoint,
					LOOK_WAYPOINT));
				pSupportSchedule->addTask(new CMoveToTask(supportWaypointOrigin));
				m_pSchedules->addFront(pSupportSchedule);
				m_engSupport.taskIssued = true;
				m_engSupport.nearby = false;
				m_engSupport.buildingIndex = buildingIndex;
				m_engSupport.waypoint = supportWaypoint;
				m_engSupport.waypointOrigin = supportWaypointOrigin;
				EmpiresAnalysis::RecordBotEvent(this,
					"ENGINEER_SUPPORT_SELECTED", nullptr,
					"routed-building;normal-goal");
				logger->Log(LogLevel::INFO,
					"Empires gameplay engineer-support=route-started building_index=%d waypoint=%d origin=(%.1f %.1f %.1f) route=existing-CFindPathTask+CMoveToTask",
					buildingIndex, supportWaypoint, supportWaypointOrigin.x,
					supportWaypointOrigin.y, supportWaypointOrigin.z);
				return;
			}

			m_engSupport.nextTime = engine->Time() + 5.0f;
		}

		// A Grenadier gets one meaningful role action after it has actually
		// reached the last-known enemy area and the bounded search ended without
		// reacquisition. The request validates the current class/inventory and
		// hands all input plus dynamic deployment observation to the existing
		// mine state machine. There is deliberately no arbitrary roam-endpoint
		// or timer-driven mine placement.
		if (lastEnemySearchEnded && lastEnemySearchReachedArea &&
			engine != nullptr &&
			m_mine.nextLastKnownTime <= engine->Time() &&
			requestEmpiresMineFireOnce())
		{
			m_mine.nextLastKnownTime = engine->Time() + 30.0f;
			if (logger != nullptr)
				logger->Log(LogLevel::INFO,
					"Empires gameplay role=GRENADIER_MINE_AFTER_LAST_KNOWN started owner_userid=%d context=last-known-area search=expired-without-reacquisition cooldown=30.0 action=existing-mine-input-state-machine",
					engine->GetPlayerUserId(m_pEdict));
			return;
		}

		// A commander-bought EngiBot stays at the base: no revive/repair/ammo calls from across the
		// map, no turrets of its own, capture, squad or roam.
		if (EmpiresIsEngibot(m_pEdict))
		{
			tickEmpiresEngibot();
			return;
		}

		// Wave 2: strict human commander orders (Attack-Location / Attack-Target / Guard) suppress
		// autonomous detours (deployables, turrets, crates, join-fight, capture, goal-roam) like EngiBots.
		{
			int hOrderType = 0;
			int hTargetEnt = 0;
			Vector hTargetPos;
			if (hasActiveHumanCommanderOrder(&hOrderType, &hTargetEnt, &hTargetPos))
			{
				// Under Attack-Target / Attack-Location, allow structure-breaking roles (Grenadier/Engineer)
				// and wall breach deconstruction to destroy the ordered target; Riflemen/Scouts hold & screen.
				if (hOrderType == EmpiresPriority::kOrderAttackTarget ||
					hOrderType == EmpiresPriority::kOrderAttackLocation)
				{
					if (handleEmpiresBuildingAttack() || handleEmpiresWallDeconstruct())
						return;
				}
				return;
			}
		}

		// Wave 2: wall-breach Engineer deconstruct (Stufe 3) runs before side detours when blocked.
		if (handleEmpiresWallDeconstruct())
			return;

		// A deployable being aimed/placed/built finishes first (a few seconds; a path schedule would take the view).
		if (m_deploy.stage >= 2 && handleEmpiresEngineerDeployables())
			return;

		// Two teammates just fell next to me: fall back / take cover first (TODO 8.2).
		if (handleEmpiresShaken())
			return;

		if (handleEmpiresRevive())
			return;

		if (handleEmpiresVehicleRepairRequest())
			return;

		if (handleEmpiresWreckDeconstruct())
			return;

		if (handleEmpiresAmmoRequest())
			return;

		if (handleEmpiresHeal())
			return;

		// Wave 2: when far from a live human squadleader (e.g. after respawn), regroup to them
		// before taking unrelated side tasks across the map.
		if (handleEmpiresFollowHumanSquadLeader(true))
			return;

		// Wave 9: pure-bot squad cohesion — regroup when separated far from own bot squadleader.
		if (handleEmpiresFollowBotSquadLeader(true))
			return;

		// Walk to a teammate's fight nearby instead of a far goal (bot_empires_skirmish.cpp).
		if (handleEmpiresJoinFight())
			return;

		// Etappe B3: Autonomous objective emp_eng_map_brush construction (bridges, dam ramps, tower stairs).
		if (handleEmpiresMapBrushObjective())
			return;

		if (handleEmpiresRefineryTurret())
			return;

		if (handleEmpiresEngineerDeployables())
			return;

		// TODO 8.4: walk with an own tank and repair it at the front.
		if (handleEmpiresTankEscort())
			return;

		if (handleEmpiresDoorButton())
			return;

		if (handleEmpiresGrenadierTurretAttack())
			return;

		if (handleEmpiresBuildingAttack())
			return;

		if (handleEmpiresFactoryBayEnemy())
			return;

		// No engineer at an own unfinished building nearby: build it with +use (bot_empires_use_build.cpp).
		if (handleEmpiresUseBuild())
			return;

		if (requestEmpiresCaptureApproach())
			return;

		// Once the authoritative squad membership tuple is visible, let the
		// elected bot leader choose one shared waypoint and keep followers on
		// bounded offsets.  This sits below combat/objective/action ownership and
		// above generic Goal-Roam, so it cannot replace a meaningful higher-level
		// task with formation movement.
		if (handleEmpiresSquadGoal())
			return;

		// Maps without waypoints: pick targets from map entities and walk
		// there on the navmesh.  Maps with waypoints keep Goal-Roam below.
		if (CWaypoints::numWaypoints() == 0 && handleEmpiresNavmeshGoal())
			return;

		// Port the donor's active goal-roam behavior through the modern
		// waypoint/A* schedule.  This is deliberately only navigation: no
		// objective, combat, or game-specific state is introduced here.
		if (m_pSchedules != nullptr && m_pSchedules->isEmpty())
		{
			if (CWaypoint* pGoal = CWaypoints::randomWaypointGoal(-1))
			{
				// Replacing a schedule is not a practical-goal transition.  In
				// particular, a bounded squad retry may temporarily leave the
				// schedule empty while the same authoritative shared goal remains
				// active; keep its episode identity across this Goal-Roam bridge.
				if (getRecoveryEpisodeIdentity().IsActive() &&
					!hasActiveEmpiresSquadRecoveryGoal())
					endEmpiresRecoveryEpisode("GOAL_REPLACED");
				const int iGoalWaypoint = CWaypoints::getWaypointIndex(pGoal);
				m_pSchedules->add(new CBotGotoOriginSched(pGoal->getOrigin()));
				logger->Log(LogLevel::INFO,
					"Empires gameplay task=GOAL_ROAM waypoint=%d owner_userid=%d route=CBotGotoOriginSched donor=goal-waypoint reason=%s",
					iGoalWaypoint,
					engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
					lastEnemySearchEnded ? "last-known-search-ended" : "no-visible-enemy");
				return;
			}
		}

		CBot::getTasks(iIgnore);
		return;
	}

	// An EngiBot does not chase: it fights from where it is (weapon handling is separate) and keeps
	// its base work. Chasing pulled both EngiBots 10000 units to the front (human test 15.11.,
	// run 20261115-125248).
	if (EmpiresIsEngibot(m_pEdict))
	{
		if (m_footCombat.approachTaskIssued)
		{
			m_footCombat.approachTaskIssued = false;
			m_footCombat.approachTarget = nullptr;
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			if (m_pNavigator != nullptr)
				m_pNavigator->clear();
		}
		tickEmpiresEngibot();
		return;
	}

	// Wave 2 / Wave 4: Guard-Order (target-typed leash), Move-Anchor hold, and human squadleader follow
	// never chase enemies beyond their leash.
	{
		int hType = 0;
		int hTargetEnt = 0;
		Vector leashAnchor;
		bool leashActive = false;
		float leashRadius = EmpiresPriority::kGuardLeashRadius;
		EmpiresPriority::GuardTargetKind followKind = EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
		if (hasActiveHumanCommanderOrder(&hType, &hTargetEnt, &leashAnchor) && hType == EmpiresPriority::kOrderGuard)
		{
			leashActive = true;
			leashRadius = EmpiresPriority::LeashProfileForGuardTarget(
				classifyEmpiresGuardTarget(hTargetEnt)).combatLeashRadius;
		}
		else if (hasActiveEmpiresMoveAnchor())
		{
			leashActive = true;
			leashAnchor = m_moveAnchor.pos;
			leashRadius = EmpiresPriority::kMoveAnchorRadius;
		}
		else if (getEmpiresFollowHumanSquadLeaderAnchor(leashAnchor, followKind))
		{
			leashActive = true;
			leashRadius = EmpiresPriority::LeashProfileForGuardTarget(followKind).combatLeashRadius;
		}
		if (leashActive)
		{
			const float botDist = (getOrigin() - leashAnchor).Length2D();
			const float enemyDist = (CBotGlobals::entityOrigin(pEnemy) - leashAnchor).Length2D();
			if (EmpiresPriority::ShouldGuardLeashBlockChase(true, botDist, enemyDist, leashRadius))
			{
				if (m_footCombat.approachTaskIssued)
				{
					m_footCombat.approachTaskIssued = false;
					m_footCombat.approachTarget = nullptr;
					if (m_pSchedules != nullptr)
						m_pSchedules->freeMemory();
					if (m_pNavigator != nullptr)
						m_pNavigator->clear();
				}
				return;
			}
		}
	}

	if (m_footCombat.approachTarget.get() != pEnemy)
	{
		m_footCombat.approachTarget = nullptr;
		m_footCombat.approachTaskIssued = false;
	}

	if (!m_footCombat.approachTaskIssued && m_pSchedules != nullptr)
	{
		if (getRecoveryEpisodeIdentity().IsActive())
			endEmpiresRecoveryEpisode("GOAL_REPLACED");
		// The first production Grenadier role policy is intentionally narrow. A
		// visible enemy in the conservative mortar range is handled by the
		// already verified normal mortar state machine; close combat, missing
		// inventory and failed aim all fall back to the existing approach/weapon
		// path. No teleport or entity state write is used here.
		if (engine != nullptr && engine->Time() >= m_mortar.nextVisibleTime &&
			requestEmpiresMortarAtEnemyOnce(pEnemy))
		{
			m_mortar.nextVisibleTime =
				engine->Time() + kEmpiresGrenadierMortarCooldown;
			if (logger != nullptr)
				logger->Log(LogLevel::INFO,
					"Empires gameplay role=GRENADIER_MORTAR_LONG_RANGE started owner_userid=%d target_userid=%d distance=%.1f range=%.1f-%.1f context=visible-enemy action=existing-mortar-input-state-machine cooldown=%.1f engine_time=%.3f",
					engine->GetPlayerUserId(m_pEdict),
					engine->GetPlayerUserId(pEnemy), distanceFrom(pEnemy),
					kEmpiresGrenadierMortarMinRange,
					kEmpiresGrenadierMortarMaxRange,
					kEmpiresGrenadierMortarCooldown, engine->Time());
			return;
		}

		if (m_engSupport.resupplyTaskIssued)
		{
			interruptEmpiresEngineerResupplyForCombat("enemy-acquired");
		}

		if (m_engSupport.taskIssued)
		{
			logger->Log(LogLevel::INFO,
				"Empires gameplay engineer-support=cancelled reason=enemy-acquired building_index=%d waypoint=%d",
				m_engSupport.buildingIndex,
				m_engSupport.waypoint);
			m_engSupport.taskIssued = false;
			m_engSupport.nearby = false;
			m_engSupport.buildingIndex = -1;
			m_engSupport.waypoint = -1;
			m_engSupport.waypointOrigin = vec3_origin;
			m_engSupport.nextTime = engine->Time() + 15.0f;
		}
		// Tactical combat takes schedule ownership here; a live capture
		// records the cause so its resume does not spend retry budget.
		if (m_capture.approachIssued)
			m_capture.interruptionLatch.noteCombatInterruption();
		m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();

		// Use the existing graph route first, then its existing direct-move
		// task for the final leg to the live player entity.  The direct task
		// is deliberately not a new navigation system; it is the same task
		// already used by other RCBot2 schedules.  Resolve the visible enemy
		// through the same broader world-position anchor used for commander
		// orders; CFindPathTask(edict_t*) otherwise repeats the generic 400-unit
		// target lookup and can end the approach before CMoveToTask runs.
		CBotSchedule* pApproachSchedule = new CBotSchedule();
		if (RCBotNavMesh::IsLoaded())
		{
			// TODO 6.8: Unify APPROACH_ENEMY onto NavMesh instead of falling back to raw straight-line CMoveToTask.
			if (distanceFrom(pEnemy) > 250.0f)
			{
				auto* pApproachPath = new CFindPathTask(CBotGlobals::entityOrigin(pEnemy), LOOK_ENEMY);
				pApproachPath->setNavigationPolicy(RCBotNavigation::NavigationPolicy::NAVMESH_ONLY);
				pApproachSchedule->addTask(pApproachPath);
			}
		}
		else
		{
			const int approachAnchor = CWaypointLocations::NearestWaypoint(
				CBotGlobals::entityOrigin(pEnemy),
				kEmpiresWorldPositionAnchorSearchRange, -1, false, false, true,
				nullptr, false, getTeam());
			if (approachAnchor >= 0)
			{
				pApproachSchedule->addTask(new CFindPathTask(approachAnchor,
					LOOK_WAYPOINT));
			}
			else
			{
				logger->Log(LogLevel::INFO,
					"Empires gameplay task=APPROACH_ENEMY route=direct-visible-target-no-anchor owner_userid=%d target_index=%d target_userid=%d distance=%.1f",
					engine != nullptr && m_pEdict != nullptr ?
						engine->GetPlayerUserId(m_pEdict) : -1,
					engine != nullptr ? engine->IndexOfEdict(pEnemy) : -1,
					engine != nullptr ? engine->GetPlayerUserId(pEnemy) : -1,
					distanceFrom(pEnemy));
			}
		}
		pApproachSchedule->addTask(new CMoveToTask(pEnemy));
		m_pSchedules->addFront(pApproachSchedule);
		m_footCombat.approachTarget = pEnemy;
		m_footCombat.approachTaskIssued = true;
		IPlayerInfo* pEnemyInfo = playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(pEnemy) : nullptr;
		logger->Log(LogLevel::INFO,
			"Empires gameplay task=APPROACH_ENEMY issued decision_phase=ACQUIRE decision=ISSUE decision_reason=visible-enemy caller_outcome=PURSUIT_ACTIVE owner_userid=%d owner_team=%d target_index=%d target_userid=%d target_team=%d capture_point=%d capture_generation=%llu capture_attempt=%llu curtime=%.3f distance=%.1f route=CBot2_CFindPathTask+CBot2_CMoveToTask",
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			getTeam(),
			engine != nullptr ? engine->IndexOfEdict(pEnemy) : -1,
			engine != nullptr ? engine->GetPlayerUserId(pEnemy) : -1,
			pEnemyInfo != nullptr ? pEnemyInfo->GetTeamIndex() : -1,
			m_capture.approachPoint,
			static_cast<unsigned long long>(m_capture.objectiveGeneration),
			static_cast<unsigned long long>(m_capture.routeAttemptGeneration),
			gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
			distanceFrom(pEnemy));
		const std::string telemetryDetail =
			RCBotEmpiresCombatTelemetry::FormatDecision(
				"ACQUIRE", "ISSUE", "visible-enemy", "PURSUIT_ACTIVE") + ";" +
			getEmpiresCombatCorrelation(pEnemy);
		EmpiresAnalysis::RecordBotEvent(this, "APPROACH_ENEMY_ISSUED", pEnemy,
			telemetryDetail.c_str());
	}
	return;
}

ConVar rcbot_empires_engineer_first_perk_now("rcbot_empires_engineer_first_perk_now", "1", 0,
	"1 = an engineer's slot-1 perk (repair/revive) is active from its first life, as if picked before spawning (TODO 9.3)");

// Engineer skill plan (user request 2026-11-11): with two engineers one
// takes Repair Upgrade first, the other Revive; the second slot gets the
// other one, the third Turret Upgrade, the fourth Healing Upgrade. Skill codes
// from scripts SkillDescriptionData (SkillCode); slots unlock with rank (0/10/30/60), the game
// keeps the wish (CEmpPlayer::ChangeSkill 0x65a530 stores slot 1-4). Covers all four classes (TODO 5.25).
void CBotEmpires::updateEmpiresEngineerSkills()
{
	const float now = gpGlobals->curtime;
	if (now < m_skills.check)
		return;
	m_skills.check = now + 5.0f;
	int classId = -1;
	bool classDesired = false, classDesiredKnown = false;
	const char* classProp = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProp))
		return;
	const int myId = engine->GetPlayerUserId(m_pEdict);
	if (classId != EMP_CLASS_ENGINEER)
	{
		// SkillCode values from scripts_000.vpk SkillDescriptionData.
		constexpr int kRadar = 64;
		constexpr int kHide = 128;
		constexpr int kDamageIncrease = 1024;
		constexpr int kDefusal = 4096;
		constexpr int kIncreasedArmor = 32768;
		constexpr int kHealthUpgrade = 2097152;
		constexpr int kHealthRegen = 4194304;
		constexpr int kAmmoIncrease = 8388608;
		constexpr int kSpeedUpgrade = 33554432;
		constexpr int kAccuracyUpgrade = 67108864;
		int wanted[4] = {0, 0, 0, 0};
		if (classId == EMP_CLASS_SCOUT)
		{
			const bool hideFirst = rcbot_empires_scout_hide.GetBool() &&
				(getEmpiresPersonality() == EmpiresHumanFeel::Personality::FLANKER || (myId % 2) == 0);
			wanted[0] = hideFirst ? kHide : kRadar;
			wanted[1] = hideFirst ? kAccuracyUpgrade : (rcbot_empires_scout_hide.GetBool() ? kHide : kAccuracyUpgrade);
			wanted[2] = kSpeedUpgrade;
			wanted[3] = kHealthRegen;
		}
		else if (classId == EMP_CLASS_RIFLEMAN)
		{
			wanted[0] = kDamageIncrease;
			wanted[1] = kHealthUpgrade;
			wanted[2] = kAccuracyUpgrade;
			wanted[3] = kHealthRegen;
		}
		else if (classId == EMP_CLASS_GRENADIER)
		{
			wanted[0] = kAmmoIncrease;
			wanted[1] = kHealthUpgrade;
			wanted[2] = kDefusal;
			wanted[3] = kIncreasedArmor;
		}
		else
		{
			return;
		}
		bool changed = false;
		for (int i = 0; i < 4; ++i)
		{
			if (m_skills.sent[i] == wanted[i])
				continue;
			char command[64];
			snprintf(command, sizeof(command), "changeskill %d %d\n", i + 1, wanted[i]);
			helpers->ClientCommand(m_pEdict, command);
			m_skills.sent[i] = wanted[i];
			changed = true;
		}
		if (changed)
		{
			RCBOT_DIAG("[RCBOT2] class-skills userid=%d class=%d want=%d,%d,%d,%d\n",
				myId, classId, wanted[0], wanted[1], wanted[2], wanted[3]);
		}
		return;
	}
	constexpr int kRepair = 131072, kRevive = 262144, kTurret = 524288, kHealing = 65536;
	// Rank points (CEmpPlayer+0x12c0); slot 1 is free at 0 points, then >9, >29, >59 (expert 15.11.,
	// UpdateSkills 0x65b234). Read our currently active slot-1 perk before assigning roles so an
	// already-spawned engineer keeps its live perk and newly joining engineers fill the missing role.
	CBaseEntity* base = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
	if (!EmpiresBinaryOffsetsTrusted())
		base = nullptr; // rank/skill/gate offsets unverified: read as unavailable
	const int activeSlot1 = base != nullptr ?
		*reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + 0x11f0) : 0;
	const int team = getTeam();
	int otherRepair = 0, otherRevive = 0;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || bot == this || !bot->inUse() || bot->getEdict() == nullptr ||
			CClassInterface::getTeam(bot->getEdict()) != team)
			continue;
		const CBotEmpires* other = static_cast<const CBotEmpires*>(bot);
		if (!other->isEmpiresEngineerClass() || EmpiresIsEngibot(bot->getEdict()))
			continue;
		int otherActive = 0;
		if (EmpiresBinaryOffsetsTrusted() && bot->getEdict()->GetUnknown() != nullptr)
		{
			if (const CBaseEntity* ob = bot->getEdict()->GetUnknown()->GetBaseEntity())
				otherActive = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(ob) + 0x11f0);
		}
		if (otherActive == kRevive)
			++otherRevive;
		else if (otherActive == kRepair)
			++otherRepair;
		else if (other->m_skills.sent[0] == kRevive)
			++otherRevive;
		else if (other->m_skills.sent[0] == kRepair || other->m_turretBuild.repairRole)
			++otherRepair;
	}
	// EngiBots repair the base: repair upgrade first always (user 15.11.), and they do not count in
	// the repair/revive split of the other engineers.
	const bool repairFirst = EmpiresTeamDirector::ChooseEngineerSlot1Repair(
		EmpiresIsEngibot(m_pEdict), activeSlot1, kRepair, kRevive, otherRepair, otherRevive);
	const int wanted[4] = {repairFirst ? kRepair : kRevive, repairFirst ? kRevive : kRepair, kTurret, kHealing};
	bool changed = false;
	for (int i = 0; i < 4; ++i)
	{
		if (m_skills.sent[i] == wanted[i])
			continue;
		char command[64];
		snprintf(command, sizeof(command), "changeskill %d %d\n", i + 1, wanted[i]);
		helpers->ClientCommand(m_pEdict, command);
		m_skills.sent[i] = wanted[i];
		changed = true;
	}
	bool repair = false, revive = false, turret = false;
	readEmpiresBoolProperty(m_pEdict, "m_bSkillRevive", revive);
	readEmpiresBoolProperty(m_pEdict, "m_bSkillTurretUpgrade", turret);
	// A choice only becomes active at the next spawn and the bot sends it after its first spawn, so a
	// new EngiBot repaired without the upgrade for a whole life. Set what the spawn would set: effect
	// byte +0x121d (AddSkill 0x66312b, read by the kit 0x3cf5cd) and active slot 1 (+0x11f0)
	// (user 15.11.: EngiBots have the repair upgrade from the start; RE notes skills.md).
	// Every engineer (TODO 9.3): a human picks the free slot-1 perk before the first spawn; the bot can only
	// send it afterwards, so its first life (the one that builds the vehicle factory) ran without it
	// (Palmbay 20261125-144235: active repair=0 for 15 min). The repair upgrade doubles construction per clip
	// unit and without clip (kit 0x3cf5cd -> CEmpBuilding::Repair(1*2), DeductAmmo(1) at 0x3d0329).
	if (base != nullptr && (EmpiresIsEngibot(m_pEdict) || rcbot_empires_engineer_first_perk_now.GetBool()))
	{
		char* b = reinterpret_cast<char*>(base);
		int* active = reinterpret_cast<int*>(b + 0x11f0);
		const int effect = wanted[0] == kRepair ? 0x121d : (wanted[0] == kRevive ? 0x121f : 0);
		if (effect != 0 && (*active == 0 || *active == wanted[0]) && b[effect] == 0)
		{
			b[effect] = 1;
			*active = wanted[0];
			RCBOT_DIAG("[RCBOT2] engineer first-perk userid=%d skill=%s engibot=%d\n", myId,
				wanted[0] == kRepair ? "repair" : "revive", EmpiresIsEngibot(m_pEdict) ? 1 : 0);
		}
	}
	// m_bSkillIncreasedRepair is no SendProp (always read false): read the effect byte instead.
	repair = base != nullptr && reinterpret_cast<const char*>(base)[0x121d] != 0;
	const bool gateRevive = base != nullptr && reinterpret_cast<const char*>(base)[0x121f] != 0;
	// Base the repair role on the perk actually active in this life (so an engineer with Repair
	// active is never parked as a non-reviving Revive role).
	m_turretBuild.repairRole = EmpiresIsEngibot(m_pEdict) || (base != nullptr ? (repair || !gateRevive) : repairFirst);
	const int flags = (repair ? 1 : 0) | (revive ? 2 : 0) | (turret ? 4 : 0);
	const int rank = base != nullptr ? *reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + 0x12c0) : -1;
	const int gates = base != nullptr ? (reinterpret_cast<const char*>(base)[0x121e] != 0 ? 8 : 0) |
		(reinterpret_cast<const char*>(base)[0x121f] != 0 ? 16 : 0) : 0;
	if (changed || (flags | gates) != m_skills.flags || rank != m_skills.rank)
	{
		m_skills.flags = flags | gates;
		m_skills.rank = rank;
		// Raw: wanted skills +0x1200..+0x120c, active +0x11f0..+0x11fc (UpdateSkills 0x65b220),
		// command gates +0x121e (emp_eng_upgrade) and +0x121f (emp_revive).
		const char* b = base != nullptr ? reinterpret_cast<const char*>(base) : nullptr;
		auto at = [b](int off) { return b != nullptr ? *reinterpret_cast<const int*>(b + off) : -1; };
		RCBOT_DIAG("[RCBOT2] engineer-skills userid=%d first=%s sent=%d rank=%d active repair=%d revive=%d turret=%d "
			"want=%d,%d,%d,%d have=%d,%d,%d,%d gate_upgrade=%d gate_revive=%d\n",
			myId, repairFirst ? "repair" : "revive", changed ? 1 : 0, rank, repair ? 1 : 0, revive ? 1 : 0, turret ? 1 : 0,
			at(0x1200), at(0x1204), at(0x1208), at(0x120c), at(0x11f0), at(0x11f4), at(0x11f8), at(0x11fc),
			b != nullptr ? b[0x121e] : -1, b != nullptr ? b[0x121f] : -1);
	}
}

EmpiresHumanFeel::Personality CBotEmpires::getEmpiresPersonality()
{
	const char* name = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetName() : nullptr;
	if (name != nullptr && name[0] != '\0')
	{
		m_empiresPersonality = EmpiresHumanFeel::PersonalityFromName(name);
		if (!m_bEmpiresPersonalityLogged && rcbot_empires_personalities.GetBool() && engine != nullptr && m_pEdict != nullptr)
		{
			m_bEmpiresPersonalityLogged = true;
			RCBOT_DIAG("[RCBOT2] personality userid=%d name=%s trait=%s\n",
				engine->GetPlayerUserId(m_pEdict), name,
				EmpiresHumanFeel::PersonalityName(m_empiresPersonality));
		}
	}
	return m_empiresPersonality;
}

EmpiresHumanFeel::PersonalityWeights CBotEmpires::getEmpiresPersonalityWeights()
{
	return EmpiresHumanFeel::WeightsFor(getEmpiresPersonality(), rcbot_empires_personalities.GetBool());
}

std::uint32_t CBotEmpires::getEmpiresDoctrineSeed() const
{
	const char* name = m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetName() : nullptr;
	const int uid = (engine != nullptr && m_pEdict != nullptr && !m_pEdict->IsFree())
		? engine->GetPlayerUserId(m_pEdict) : 0;
	return EmpiresSquadDoctrine::HashSeed(name, uid);
}

EmpiresSquadDoctrine::InfantryDoctrineProfile CBotEmpires::getEmpiresInfantryDoctrine(int knownClassId)
{
	if (!rcbot_empires_squad_doctrine.GetBool() || m_pEdict == nullptr || m_pEdict->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return EmpiresSquadDoctrine::InfantryDoctrineProfile();

	int myClass = knownClassId;
	if (myClass < 0)
	{
		bool desired = false, desiredKnown = false;
		const char* prop = nullptr;
		if (!readEmpiresClass(m_pEdict, myClass, desired, desiredKnown, prop))
			myClass = -1;
	}
	const int myTeam = getTeam();
	const int myUid = engine->GetPlayerUserId(m_pEdict);
	const std::uint32_t mySeed = getEmpiresDoctrineSeed();
	int mySquad = 0;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad) || mySquad < 0)
		mySquad = 0;

	EmpiresSquadDoctrine::SquadMemberDesc members[EmpiresSquadDoctrine::kMaxSquadMembers];
	int memberCount = 0;
	if (mySquad > 0 && (myTeam == EMP_TEAM_NF || myTeam == EMP_TEAM_BE))
	{
		for (int i = 1; i <= gpGlobals->maxClients && memberCount < EmpiresSquadDoctrine::kMaxSquadMembers; ++i)
		{
			edict_t* p = engine->PEntityOfEntIndex(i);
			if (p == nullptr || p->IsFree())
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
			if (info == nullptr || !info->IsConnected() || info->IsObserver() || info->IsHLTV() ||
				info->GetTeamIndex() != myTeam)
				continue;
			int sq = 0;
			if (!readEmpiresEntityIntProperty(p, "m_iSquad", sq) || sq != mySquad)
				continue;
			const int uid = engine->GetPlayerUserId(p);
			if (uid <= 0)
				continue;
			int cls = -1;
			bool clsDes = false, clsDesKnown = false;
			const char* clsProp = nullptr;
			if (!readEmpiresClass(p, cls, clsDes, clsDesKnown, clsProp))
				cls = -1;
			int pos = -1;
			(void)readEmpiresEntityIntProperty(p, "m_iSquadPosition", pos);
			EmpiresSquadDoctrine::SquadMemberDesc desc;
			desc.memberId = uid;
			desc.classId = cls;
			desc.seed = EmpiresSquadDoctrine::HashSeed(info->GetName(), uid);
			desc.isLeader = (pos == 0);
			members[memberCount++] = desc;
		}
	}
	return EmpiresSquadDoctrine::EvaluateInfantryDoctrine(
		true, mySquad, myUid, myClass, mySeed, members, memberCount);
}

void CBotEmpires::describeEmpiresEngineerForDoctrine(EmpiresSquadDoctrine::EngineerCandidateDesc& out)
{
	out = EmpiresSquadDoctrine::EngineerCandidateDesc();
	if (m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr ||
		gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	out.memberId = engine->GetPlayerUserId(m_pEdict);
	out.seed = getEmpiresDoctrineSeed();
	int mySquad = 0;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad) || mySquad <= 0)
		return;
	out.squadId = mySquad;
	const int myTeam = getTeam();
	if (myTeam != EMP_TEAM_NF && myTeam != EMP_TEAM_BE)
		return;
	const Vector myOrigin = getOrigin();
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		if (p == nullptr || p->IsFree() || p == m_pEdict)
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
		if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsObserver() ||
			info->IsHLTV() || info->GetTeamIndex() != myTeam || info->GetHealth() <= 0 ||
			EmpiresPlayerLifeStateDead(p))
			continue;
		int sq = 0;
		if (!readEmpiresEntityIntProperty(p, "m_iSquad", sq) || sq != mySquad)
			continue;
		bool isCmd = false;
		if (CEmpiresMod::readCommanderFlag(p, isCmd) && isCmd)
			continue;
		out.hasSquadmates = true;
		if (EmpiresVehiclePlayerVehicle(this, p) < 0 &&
			(CBotGlobals::entityOrigin(p) - myOrigin).Length2D() <= 900.0f)
		{
			out.nearSquadmates = true;
			break;
		}
	}
}

EmpiresSquadDoctrine::EngineerDoctrineProfile CBotEmpires::getEmpiresEngineerSupportDoctrine()
{
	if (!rcbot_empires_squad_doctrine.GetBool() || m_pEdict == nullptr || m_pEdict->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr ||
		!isEmpiresEngineerClass() || EmpiresIsEngibot(m_pEdict))
		return EmpiresSquadDoctrine::EngineerDoctrineProfile();

	const int myTeam = getTeam();
	if (myTeam != EMP_TEAM_NF && myTeam != EMP_TEAM_BE)
		return EmpiresSquadDoctrine::EngineerDoctrineProfile();
	const int myUid = engine->GetPlayerUserId(m_pEdict);

	EmpiresSquadDoctrine::EngineerCandidateDesc freeList[EmpiresSquadDoctrine::kMaxTeamEngineers];
	int freeCount = 0;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS && freeCount < EmpiresSquadDoctrine::kMaxTeamEngineers; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr || !bot->isAlive())
			continue;
		edict_t* e = bot->getEdict();
		if (e->IsFree() || CClassInterface::getTeam(e) != myTeam)
			continue;
		CBotEmpires* eng = static_cast<CBotEmpires*>(bot);
		if (!eng->isEmpiresEngineerClass() || EmpiresIsEngibot(e) ||
			EmpiresLawlietIsCrew(myTeam, engine->IndexOfEdict(e)))
			continue;
		if (eng->empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, e) >= 0 ||
			eng->commanderDutyBlocksSideTasks())
			continue;
		if (eng != this &&
			(eng->m_buildAssign.stage != 0 || eng->m_turretBuild.refinery != 0 ||
			 eng->hasActiveHumanCommanderOrder() || eng->hasActiveEmpiresMoveAnchor() ||
			 eng->empiresVehicleRepairClaimed()))
			continue;
		EmpiresSquadDoctrine::EngineerCandidateDesc desc;
		eng->describeEmpiresEngineerForDoctrine(desc);
		if (desc.memberId > 0)
			freeList[freeCount++] = desc;
	}
	return EmpiresSquadDoctrine::EvaluateEngineerDoctrine(
		true, myUid, freeList, freeCount, /*buildCandidateCount=*/0,
		/*isBootstrap=*/false, /*isHumanRequestOrOrder=*/false);
}

EmpiresSquadDoctrine::VehicleDoctrineProfile CBotEmpires::getEmpiresVehicleDoctrine(int chassis) const
{
	return EmpiresSquadDoctrine::EvaluateVehicleDoctrine(
		rcbot_empires_squad_doctrine.GetBool(), chassis, getEmpiresDoctrineSeed());
}

// Like a human: sprint on long walks with nothing in sight and keep a stamina reserve for the fight;
// a task may force a short sprint (scout stun closing on a moving vehicle, Canyon 20261129-120448:
// #13 fell back 411 -> 533 HU and never threw). Release immediately before shooting/ducking/reloading.
// Binary (CGameMovement::Sprint 0x3f1940, sv_maxspeed = 368 at 0x979309): forwardmove is scaled by
// 215/368 when walking and 320/368 when sprinting (x1.15 with SKILL_SPEEDUPGRADE); requires IN_SPEED,
// forwardmove != 0, absvel > 10 HU/s, water <= 2, FL_ONGROUND, and stamina >= 7.5 to start (> 0.01 to hold).
void CBotEmpires::tickEmpiresSprint()
{
	// Keep infantry move input at Empires sv_maxspeed (368 HU/s) so walking reaches 215 HU/s and
	// sprinting reaches 320 HU/s (the legacy 320 default scaled down to 187 / 278 HU/s).
	if (m_fIdealMoveSpeed < EmpiresPriority::kEmpiresInfantryMaxSpeed)
		m_fIdealMoveSpeed = EmpiresPriority::kEmpiresInfantryMaxSpeed;

	if (!rcbot_empires_sprint.GetBool() || gpGlobals == nullptr || m_pEdict == nullptr || m_pButtons == nullptr ||
		m_pPlayerInfo == nullptr || m_pPlayerInfo->IsDead() || m_pPlayerInfo->IsInAVehicle() ||
		!EmpiresBinaryOffsetsTrusted() || m_pEdict->GetUnknown() == nullptr)
	{
		if (m_sprint.active && m_pButtons != nullptr)
			m_pButtons->letGo(IN_SPEED);
		m_sprint.active = false;
		return;
	}
	const CBaseEntity* selfBase = m_pEdict->GetUnknown()->GetBaseEntity();
	if (selfBase == nullptr)
		return;
	const char* raw = reinterpret_cast<const char*>(selfBase);
	const float stamina = *reinterpret_cast<const float*>(raw + 0x1148);
	if (!std::isfinite(stamina) || stamina < 0.0f || stamina > 100.5f)
		return;
	bool commander = false;
	const EmpiresActionArbitration::EvaluationResult sprintOwnerEval = evaluateEmpiresActionOwner();
	if ((CEmpiresMod::readCommanderFlag(m_pEdict, commander) && commander) ||
		(sprintOwnerEval.capabilities.allowedButtonsMask & EmpiresActionButtons::kSpeed) == 0u ||
		(empiresVehicleOwnsBot() && m_vehicle.stage != EmpiresVehicleStage::GOTO_FACTORY &&
			m_vehicle.stage != EmpiresVehicleStage::APPROACH && m_vehicle.stage != EmpiresVehicleStage::WAIT_SPAWN))
	{
		if (m_sprint.active || m_pButtons->holdingButton(IN_SPEED))
			m_pButtons->letGo(IN_SPEED);
		m_sprint.active = false;
		return;
	}
	const float now = gpGlobals->curtime;
	const bool forced = now < m_sprint.forceUntil;
	const bool enemyInView = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	const bool recentEnemy = m_fLastSeeEnemy > 0.0f && engine != nullptr && engine->Time() - m_fLastSeeEnemy < 2.0f;
	const bool sniperScoping = isEmpiresZoomActive() ||
		(m_sniper.lastAim > 0.0f && engine != nullptr &&
			(engine->Time() - m_sniper.lastAim) < EmpiresSniperLogic::kActiveAimWindow);
	const bool combatBlocking = m_footCombat.engaged || sniperScoping ||
		(m_iButtons & (IN_ATTACK | IN_ATTACK2 | IN_RELOAD | IN_DUCK)) != 0 ||
		m_pButtons->holdingButton(IN_ATTACK) || m_pButtons->holdingButton(IN_ATTACK2) ||
		m_pButtons->holdingButton(IN_RELOAD) || m_pButtons->holdingButton(IN_DUCK);

	// Use instant abs velocity (+0x22c, matching CGameMovement::Sprint > 10 HU/s) together with
	// forward move intent instead of the 1-second-lagged m_vVelocity alone.
	const float absVel2D = reinterpret_cast<const Vector*>(raw + 0x22c)->Length2D();
	const float avgVel2D = m_vVelocity.Length2D();
	const bool movingForward = (m_fForwardSpeed > 50.0f && (absVel2D > 15.0f || avgVel2D > 60.0f));

	const bool coverRelocSprint = (m_buildAssign.stage == 1 && m_buildAssign.cover.sprintingToShelter);
	float goalDist = 0.0f;
	if (coverRelocSprint)
	{
		const Vector target = (m_buildAssign.cover.mode == EmpiresEngineerSurface::CoverShelterKind::BarracksInterior &&
			m_buildAssign.cover.doorwayPhase) ?
			m_buildAssign.cover.doorAnchor : m_buildAssign.cover.shelterSpot;
		goalDist = (target - getOrigin()).Length2D();
	}
	else if (isEmpiresCommanderMoveActive())
		goalDist = (m_commanderMove.target - getOrigin()).Length2D();
	else if (m_navGoal.active)
		goalDist = (m_navGoal.origin - getOrigin()).Length2D();
	else if (m_pNavigator != nullptr && m_pNavigator->hasNextPoint())
		goalDist = (m_pNavigator->getGoalOrigin() - getOrigin()).Length2D();

	bool catchingUpToHuman = false;
	{
		int hType = 0, hEnt = 0;
		Vector hAnchor = vec3_origin;
		EmpiresPriority::GuardTargetKind kind = EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
		if (hasActiveHumanCommanderOrder(&hType, &hEnt, &hAnchor) && hType == EmpiresPriority::kOrderGuard &&
			classifyEmpiresGuardTarget(hEnt) != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION)
		{
			catchingUpToHuman = true;
			goalDist = (std::max)(goalDist, (hAnchor - getOrigin()).Length2D());
		}
		else if (getEmpiresFollowHumanSquadLeaderAnchor(hAnchor, kind))
		{
			catchingUpToHuman = true;
			goalDist = (std::max)(goalDist, (hAnchor - getOrigin()).Length2D());
		}
	}

	EmpiresPriority::InfantrySprintInput sprintIn;
	sprintIn.enabled = true;
	sprintIn.currentlySprinting = m_sprint.active;
	sprintIn.forced = forced;
	sprintIn.coverRelocationSprint = coverRelocSprint;
	sprintIn.catchingUpToHuman = catchingUpToHuman;
	sprintIn.enemyInView = enemyInView;
	sprintIn.recentEnemy = recentEnemy;
	sprintIn.combatBlocking = combatBlocking;
	sprintIn.movingForward = movingForward;
	sprintIn.stamina = stamina;
	sprintIn.goalDist = goalDist;
	sprintIn.minWalkDist = rcbot_empires_sprint_min_dist.GetFloat();
	const bool want = EmpiresPriority::DecideInfantrySprint(sprintIn);

	if (rcbot_empires_sprint.GetInt() == 2 && now >= m_sprint.checkLogAt)
	{
		m_sprint.checkLogAt = now + 2.0f;
		RCBOT_DIAG("[RCBOT2] sprint check userid=%d stamina=%.1f speed=%.0f goal_dist=%.0f forced=%d enemy=%d recent=%d want=%d "
			"sprint_flag=%d ae0=0x%x flags=0x%x b5c=%d fwd=%.0f side=%.0f btn=0x%x absvel=%.0f eflags=0x%x\n",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, stamina, avgVel2D, goalDist, forced ? 1 : 0,
			enemyInView ? 1 : 0, recentEnemy ? 1 : 0, want ? 1 : 0, raw[0x1acc], *reinterpret_cast<const unsigned*>(raw + 0xae0),
			*reinterpret_cast<const unsigned*>(raw + 0x11c), raw[0x5c], m_fForwardSpeed, m_fSideSpeed, m_iButtons,
			absVel2D, *reinterpret_cast<const unsigned*>(raw + 0x118));
	}
	if (want)
	{
		// A held key may fail to restart a sprint the game ended (teleport, stop, empty):
		// if stamina does not drop within 1 s, release briefly to create a fresh edge.
		if (!m_sprint.active || m_sprint.checkStamina < 0.0f)
		{
			m_sprint.checkAt = now + 1.0f;
			m_sprint.checkStamina = stamina;
		}
		else if (now >= m_sprint.checkAt)
		{
			if (stamina >= m_sprint.checkStamina - 0.5f && raw[0x1acc] == 0)
			{
				m_sprint.releaseUntil = now + 0.15f;
				if (rcbot_empires_sprint.GetInt() == 2)
					RCBOT_DIAG("[RCBOT2] sprint re-press userid=%d stamina=%.1f\n",
						engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, stamina);
			}
			m_sprint.checkAt = now + 1.0f;
			m_sprint.checkStamina = stamina;
		}
		if (now < m_sprint.releaseUntil)
			m_pButtons->letGo(IN_SPEED);
		else
			m_pButtons->holdButton(IN_SPEED, 0.0f, 0.25f);
	}
	else
	{
		m_sprint.checkStamina = -1.0f;
		if (m_sprint.active || m_pButtons->holdingButton(IN_SPEED))
			m_pButtons->letGo(IN_SPEED);
	}
	if (want != m_sprint.active && now >= m_sprint.logAt)
	{
		m_sprint.logAt = now + 3.0f;
		RCBOT_DIAG("[RCBOT2] sprint %s userid=%d stamina=%.0f goal_dist=%.0f forced=%d enemy=%d absvel=%.0f\n",
			want ? "start" : "stop",
			engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1, stamina, goalDist, forced ? 1 : 0,
			enemyInView ? 1 : 0, absVel2D);
	}
	m_sprint.active = want;
}

bool CBotEmpires::allowStuckHop() const
{
	return rcbot_empires_legacy_stuck_hop.GetBool();
}

void CBotEmpires::modThink()
{
	if (EmpiresIsPreGameCountdown())
	{
		stopMoving();
		wantToShoot(false);
		return;
	}

	adoptElectedCommanderSeatIfNeeded();

	updateEmpiresEngineerSkills();
	tickEmpiresZoomSafety();
	tickEmpiresSprint();
	// TODO 5.31 / 5.25: Scout Hide (m_bSkillHide at CEmpPlayer+0x1210, CanStealth 0x660460):
	// crouch still in cover or when hurt/observing without a close enemy so Empires stealth engages.
	if (rcbot_empires_scout_hide.GetBool() && gpGlobals != nullptr && m_pEdict != nullptr &&
		m_pPlayerInfo != nullptr && !m_pPlayerInfo->IsDead() && !m_pPlayerInfo->IsInAVehicle() &&
		EmpiresBinaryOffsetsTrusted() && m_pEdict->GetUnknown() != nullptr)
	{
		const CBaseEntity* selfBase = m_pEdict->GetUnknown()->GetBaseEntity();
		const bool hasHide = selfBase != nullptr && reinterpret_cast<const char*>(selfBase)[0x1210] != 0;
		if (hasHide)
		{
			const float now = gpGlobals->curtime;
			const bool inCover = m_skirmish.phase == 4 || now < m_hurtCover.meshCoverUntil;
			const bool closeEnemy = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr &&
				distanceFrom(m_pEnemy.get()) < 450.0f;
			const bool nearUncapturedFlag = isNearUncapturedEmpiresFlag(
				EmpiresGoalRoam::kScoutHideSuppressNearFlagDist);
			if (EmpiresGoalRoam::ShouldAllowScoutHide(inCover, closeEnemy, nearUncapturedFlag))
			{
				duck(true);
				if (now >= m_footCombat.scoutHideCooldownUntil)
				{
					m_footCombat.scoutHideCooldownUntil = now + 15.0f;
					RCBOT_DIAG("[RCBOT2] scout-hide crouch userid=%d hp=%d cover=%d\n",
						engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
						m_pPlayerInfo->GetHealth(), m_skirmish.phase == 4 ? 1 : 2);
				}
			}
		}
	}
	if (isEmpiresEngineerClass())
	{
		// emp_eng_restrict brush the engineer stands in (caps turret levels, 5.6).
		const int restrict = EmpiresPlayerTurretRestrict(m_pEdict);
		if (restrict != m_turretBuild.restrictSeen)
		{
			m_turretBuild.restrictSeen = restrict;
			const Vector at = getOrigin();
			RCBOT_DIAG("[RCBOT2] turret-restrict userid=%d value=%d pos=(%.0f %.0f %.0f)\n",
				engine->GetPlayerUserId(m_pEdict), restrict, at.x, at.y, at.z);
		}
	}
	if ((m_buildingAttack.mode != 0 || m_seismic.holdUntil > 0.0f) &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr)
	{
		const bool grenadeVehicle = m_grenadeVehicle.active && m_buildingAttack.mode != 0 && !m_seismic.active;
		const bool throwingNow = m_buildingAttack.mode == 1;
		const float enemyDist = distanceFrom(m_pEnemy.get());
		if (EmpiresSkirmishLogic::ShouldAbortBuildingActionForEnemy(grenadeVehicle, throwingNow, enemyDist))
			abortEmpiresBuildingAction("enemy");
	}
	// 3.20: keep the team board fresh while the current enemy stays in sight (enemyFound only fires once).
	if (gpGlobals != nullptr && gpGlobals->curtime >= m_footCombat.intelReportAt && m_pEnemy.get() != nullptr &&
		hasSomeConditions(CONDITION_SEE_CUR_ENEMY))
	{
		m_footCombat.intelReportAt = gpGlobals->curtime + 0.5f;
		EmpiresTeamIntelReportSight(this, m_pEnemy.get());
	}
	tickTeamDirector();
	tickEmpiresMatchFlow();
	tickEmpiresBotSquadLeaderPowers();
	if (EmpiresTestKillZoneHit(m_pEdict, getTeam(), getOrigin()) && EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0)
	{
		const Vector at = getOrigin();
		RCBOT_DIAG("[RCBOT2] test-kill-zone kill userid=%d pos=(%.0f %.0f %.0f)\n", engine->GetPlayerUserId(m_pEdict),
			at.x, at.y, at.z);
		helpers->ClientCommand(m_pEdict, "kill\n");
	}
	const bool repairingBarracks = m_engRepairAction.barracks.get() != nullptr;
	tickEmpiresLawliet();
	if (!repairingBarracks)
		tickEmpiresVehicle();
	EmpiresWallWalkTick(this); // test only
	tickEmpiresVoidSuicide();
	if (!repairingBarracks)
		tickEmpiresKillSpawn();
	tickCommanderEconomy();
	const int lawlietClient = engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : 0;
	const bool lawlietBusy = lawlietClient > 0 && EmpiresLawlietBlocksSideTasks(getTeam(), lawlietClient);
	if (!repairingBarracks && !empiresVehicleOwnsBot() && !commanderVehicleEntryActive() && !lawlietBusy)
	{
		tickEmpiresTacticalReload();
		// EngiBots: ammo calls of vehicles at the base only (human test 15.11.: a tank called for
		// ammo next to both EngiBots and got none); no revive, no refinery turrets.
		// Wave 2: strict human commander orders suppress side-task detours (crates, cameras, turrets).
		const bool engibot = EmpiresIsEngibot(m_pEdict);
		int humanOrderType = 0;
		const bool strictHumanOrder = hasActiveHumanCommanderOrder(&humanOrderType);
		if (ownsEmpiresSquadSpatialMovement() &&
			EmpiresActionArbitration::BlocksSquadSpatialMove(captureEmpiresActionOwnerSnapshot()))
		{
			abortEmpiresSquadSpatialMovement("higher-owner");
		}
		const bool squadSpatialOwnsFoot = ownsEmpiresSquadSpatialMovement();
		if (strictHumanOrder)
		{
			abortEmpiresDeployablePlace("human-order");
			abortEmpiresRefineryTurret("human-order");
			abortEmpiresAmmoCrate("human-order");
			abortEmpiresRevive("human-order");
			if (m_heal.target != 0 || m_heal.attacking)
				endEmpiresHeal("human-order", 0.0f);
			if (!EmpiresPriority::HumanOrderAllowsDeconstruct(strictHumanOrder, humanOrderType))
				abortEmpiresWreckAndWallDeconstruct("human-order");
		}
		else if (!squadSpatialOwnsFoot)
		{
			// Reviving a fallen teammate before they bleed out always runs first;
			// a deployable already in placement/build-up (stage >= 2) otherwise finishes its short window.
			if (!engibot)
				handleEmpiresRevive();
			const bool activeDeployPlace = !engibot && m_deploy.stage >= 2 && m_buildAssign.stage == 0 &&
				m_revive.target == 0 && m_ammoCrate.stage == 0;
			if (activeDeployPlace)
			{
				handleEmpiresEngineerDeployables();
			}
			else
			{
				if (m_revive.target == 0)
					handleEmpiresHeal();
				if (!handleEmpiresAmmoRequest() && !handleEmpiresWreckDeconstruct() &&
					!engibot && !handleEmpiresMapBrushObjective() && !handleEmpiresRefineryTurret())
					handleEmpiresEngineerDeployables();
			}
		}
		else
		{
			// Explicit human/vehicle ammo calls (emp_menu_command 29/14) still preempt squad spatial move
			// cleanly via releaseCompetingEmpiresEngineerModes(AMMO_CRATE_PLACE); proactive drops remain gated.
			handleEmpiresAmmoRequest();
		}
		tickEmpiresHealPatient();
		tickEmpiresSeekMedic();
		tickEmpiresSeismicTrack();
	}
	else
	{
		const EmpiresActionOwner highOwner =
			empiresVehicleOwnsBot() ? EmpiresActionOwner::VEHICLE :
			commanderVehicleEntryActive() ? EmpiresActionOwner::COMMANDER_CV_ENTRY :
			lawlietBusy ? EmpiresActionOwner::LAWLIET_RUSH :
			EmpiresActionOwner::BARRACKS_REPAIR;
		releaseCompetingEmpiresEngineerModes(highOwner, EmpiresActionArbitration::OwnerName(highOwner));
	}
	if (m_vehicle.stage == EmpiresVehicleStage::DRIVING ||
		m_vehicle.stage == EmpiresVehicleStage::ENTERING ||
		m_vehicle.stage == EmpiresVehicleStage::STUN_EXIT ||
		m_vehicle.stage == EmpiresVehicleStage::STUN_THROW)
	{
		m_hurtCover.lastHealth = 0; // vehicle damage is not infantry damage; restart after leaving
		return;
	}
	// Read the authoritative Empires squad tuple and Commander MOVE SendProps,
	// then feed one canonical value snapshot into the headless squad stack.
	// An accepted Phase-10.6 parent may dispatch validated final slot targets
	// through the ordinary NavigationIntent(AUTO) path; this adapter never
	// creates a parallel path or directly manipulates movement tasks.
	// Map turrets hurt without a usable player_hurt (as_escort: no event reached
	// hurt() in three runs); watch our own health instead.
	if (m_pPlayerInfo != nullptr && !m_pPlayerInfo->IsDead())
	{
		const int health = m_pPlayerInfo->GetHealth();
		if (health > 0 && health < m_hurtCover.lastHealth)
		{
			Vector damageOrigin;
			IServerUnknown* unknown = m_pEdict->GetUnknown();
			CBaseEntity* entity = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			const datamap_t* map = entity != nullptr ? CBaseEntity_GetDataDescMap(entity) : nullptr;
			const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, "m_DmgOrigin") : 0;
			if (offset != 0)
			{
				damageOrigin = *reinterpret_cast<const Vector*>(
					reinterpret_cast<const char*>(entity) + offset);
			}
			const bool worldDamage = offset != 0 && damageOrigin.LengthSqr() < 1.0f;
			if (!worldDamage && (offset != 0 || !hasSomeConditions(CONDITION_SEE_CUR_ENEMY)))
				noteEmpiresTurretThreat(nullptr, offset != 0 ? &damageOrigin : nullptr);
			pollEmpiresHurt(health, worldDamage, offset != 0 && !worldDamage ? &damageOrigin : nullptr);
		}
		m_hurtCover.lastHealth = health;
	}
	observeEmpiresSquadRuntimeShadow();
	observeEmpiresSquadGameplay();
	updateEmpiresVacancyReviveIntervention();
	observeEmpiresRecoveryEpisode();
	if (m_capture.approachIssued && gpGlobals != nullptr &&
		gpGlobals->curtime >= m_capture.nextApproachProgressLogTime)
	{
		const Vector currentOrigin = getOrigin();
		logger->Log(LogLevel::INFO,
			"Empires gameplay objective=CAPTURE_APPROACH progress point=%d owner_userid=%d origin=(%.1f %.1f %.1f) travelled=%.1f remaining=%.1f",
			m_capture.approachPoint,
			engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
			currentOrigin.x, currentOrigin.y, currentOrigin.z,
			distanceFrom(m_capture.approachStartOrigin),
			distanceFrom(m_capture.approachOrigin));
			m_capture.nextApproachProgressLogTime = gpGlobals->curtime + 3.0f;
		EmpiresAnalysis::RecordRecoveryEpisodeProgress(this,
			"capture-progress");
	}

	if (isEmpiresCommanderMoveActive())
	{
		logEmpiresCommanderMoveDiagnostic("modThink-commander", nullptr, false);
		return;
	}
}

bool CBotEmpires::beginNormalRespawn()
{
	if ((!m_normalStart.deathEventPending &&
			m_normalStart.spawnState != EmpiresNormalSpawnState::COMPLETE) ||
		m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		(!m_normalStart.deathEventPending &&
			!m_pPlayerInfo->IsDead() && m_pPlayerInfo->GetHealth() > 0) ||
		engine == nullptr)
		return false;

	const int index = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	m_normalStart.deathEventPending = false;

	if (m_pSchedules != nullptr)
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		static_cast<CWaypointNavigator*>(m_pNavigator)->clear();

	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;

	m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
	m_normalStart.spawn = -1;
	m_normalStart.spawnExcludeId = -1;
	m_normalStart.spawnRetryCount = 0;
	m_normalStart.spawnRetryAfter = 0.0f;
	m_normalStart.spawnFrames = 0;
	m_normalStart.spawnDeadline = 0.0f;
	m_normalStart.spawnObserveDeadline = 0.0f;
	m_normalStart.spawnConfirmEarliestTime = 0.0f;
	m_normalStart.spawnExpectedIndex = -1;
	m_normalStart.spawnExpectedUserId = -1;
	m_normalStart.spawnExpectedEdict = nullptr;
	m_normalStart.spawnSelectionEdict = nullptr;
	m_normalStart.spawnEligibilityLogged = false;
	m_normalStart.spawnLastLifeStateKnown = false;
	m_normalStart.spawnLastLifeState = -1;
	m_normalStart.spawnLastTimerKnown = false;
	m_normalStart.spawnLastTimer = 0.0f;

	logger->Log(LogLevel::INFO,
		"Empires normal lifecycle=DEAD->RESPAWN_PREP index=%d userid=%d respawn_cycle=repeatable spawn_state=IDLE class_preserved=%d team_preserved=%d",
		index, userId, m_iDesiredClass,
		getTeam());
	return true;
}

bool CBotEmpires::isEmpiresSpawnCandidateStillValid(const int team, const int spawnId,
	const edict_t* spawnEdict, const char** outReason) const
{
	if (spawnId < 0 || servertools == nullptr || engine == nullptr || gpGlobals == nullptr)
	{
		if (outReason != nullptr) *outReason = "no-spawn-id";
		return false;
	}
	const char* classname = team == EMP_TEAM_NF ? "emp_info_player_nf" : "emp_info_player_imp";
	bool foundMatchingEntity = false;
	bool anyEnabled = false;
	Vector matchedOrigin = vec3_origin;

	for (CBaseEntity* entity = servertools->FirstEntity(); entity != nullptr;
		entity = servertools->NextEntity(entity))
	{
		IServerUnknown* unknown = reinterpret_cast<IServerUnknown*>(entity);
		IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
		const char* cls = net != nullptr ? net->GetClassName() : nullptr;
		if (e == nullptr || e->IsFree() || cls == nullptr || V_stricmp(cls, classname) != 0)
			continue;
		char rawId[32] = {};
		int candId = -1;
		if (!servertools->GetKeyValue(entity, "pointNumber", rawId, sizeof(rawId)) ||
			!parseSpawnPointId(rawId, candId) || candId != spawnId)
			continue;
		foundMatchingEntity = true;
		const bool enabled = EmpiresIsSpawnPointEnabled(entity);
		if (enabled)
		{
			anyEnabled = true;
			matchedOrigin = CBotGlobals::entityOrigin(e);
			break;
		}
	}

	if (!foundMatchingEntity || !anyEnabled)
	{
		if (outReason != nullptr)
			*outReason = !foundMatchingEntity ? "spawn-entity-gone" : "spawn-disabled";
		return false;
	}

	// If the cached edict pointer itself was freed and no longer valid, flag if different.
	if (spawnEdict != nullptr && spawnEdict->IsFree())
	{
		// Another spawn point with the same pointNumber is still enabled (e.g. multi-slot barracks);
		// keep checking the backing cap point / barracks below.
	}

	// Check capture point ownership if this spawn belongs to a map cap point.
	if (const CBotMod* mod = CBotGlobals::getCurrentMod(); mod != nullptr)
	{
		for (const CEmpiresMod::CapturePointObservation& pt :
			static_cast<const CEmpiresMod*>(mod)->getCapturePoints())
		{
			if (pt.pointIndexKnown && pt.pointIndex == spawnId &&
				pt.teamOwnerKnown && pt.teamOwner != team)
			{
				if (outReason != nullptr) *outReason = "cap-enemy";
				return false;
			}
		}
	}

	// Check any barracks at this spawn origin: must be friendly, alive, and fully built.
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* b = engine->PEntityOfEntIndex(i);
		if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
			continue;
		const char* bcls = b->GetClassName();
		if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr)
			continue;
		const Vector bPos = CBotGlobals::entityOrigin(b);
		if ((bPos - matchedOrigin).Length2D() > 450.0f)
			continue;
		const int bTeam = CClassInterface::getTeam(b);
		int bHp = 0, bMaxHp = 0;
		const bool aliveHp = readEmpiresEntityIntProperty(b, "m_iHealth", bHp) && bHp > 0;
		readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
		bool bBuilt = false;
		if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
			bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
		bBuilt = bBuilt || (bMaxHp > 0 && bHp >= bMaxHp);
		if (!EmpiresBarracksExecution::IsCachedSpawnStillValid(true, true, bTeam == team, bBuilt, !aliveHp))
		{
			if (outReason != nullptr)
				*outReason = (bTeam != team) ? "barracks-enemy" : (!aliveHp ? "barracks-destroyed" : "barracks-unbuilt");
			return false;
		}
	}
	return true;
}

// Dead-state 1-second watchdog (Wave 1): checks while the bot is DEAD (never waiting for a live tick)
// whether the cached or server-desired spawn building was destroyed, unbuilt, disabled, or captured.
// If invalid, immediately re-selects a valid fallback spawn (own lane barracks -> other barracks ->
// spawn APC -> CV/base) via emp_spawn_select.
void CBotEmpires::tickEmpiresDeadSpawnValidation()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || m_pPlayerInfo == nullptr ||
		engine == nullptr || gpGlobals == nullptr || helpers == nullptr)
		return;
	if (!m_normalStart.teamStartComplete || !m_normalStart.classStartComplete || !m_normalStart.loadoutAccepted)
		return;
	if (EmpiresIsPreGameCountdown())
		return;

	int lifeState = -1;
	const bool lifeKnown = readEmpiresIntProperty(m_pEdict, "m_lifeState", lifeState);
	const bool isDead = m_pPlayerInfo->IsDead() || m_pPlayerInfo->GetHealth() <= 0 ||
		(lifeKnown && lifeState != LIFE_ALIVE);
	if (!isDead)
		return;

	const float now = gpGlobals->curtime;
	if (now < m_normalStart.deadSpawnValidateNext)
		return;
	m_normalStart.deadSpawnValidateNext = now + 1.0f;

	const int team = CClassInterface::getTeam(m_pEdict);
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int serverDesiredSpawn = -1;
	readEmpiresIntProperty(m_pEdict, "m_iDesiredSpawn", serverDesiredSpawn);
	const int activeSpawnId = m_normalStart.spawn >= 0 ? m_normalStart.spawn : serverDesiredSpawn;

	const char* invalidReason = nullptr;
	bool needReselect = false;
	if (activeSpawnId < 0)
	{
		// Dead with no active spawn selected while stuck in COMPLETE/WAITING/OBSERVING.
		if (m_normalStart.spawnState != EmpiresNormalSpawnState::IDLE)
		{
			invalidReason = "no-spawn-selected";
			needReselect = true;
		}
	}
	else if (!isEmpiresSpawnCandidateStillValid(team, activeSpawnId, m_normalStart.spawnSelectionEdict, &invalidReason))
	{
		needReselect = true;
	}
	else if (serverDesiredSpawn >= 0 && serverDesiredSpawn != activeSpawnId &&
		!isEmpiresSpawnCandidateStillValid(team, serverDesiredSpawn, nullptr, &invalidReason))
	{
		needReselect = true;
	}

	if (!needReselect)
		return;

	const int prevExclude = m_normalStart.spawnExcludeId;
	if (activeSpawnId >= 0)
		m_normalStart.spawnExcludeId = activeSpawnId;

	int newSpawnId = -1;
	edict_t* newSpawnEdict = nullptr;
	if (!resolveEmpiresLiveSpawnId(team, newSpawnId, newSpawnEdict))
	{
		m_normalStart.spawnExcludeId = prevExclude;
		return;
	}

	char command[64];
	snprintf(command, sizeof(command), "emp_spawn_select %d\n", newSpawnId);
	void SetEmpiresRespawnGate(edict_t* e, float until);
	SetEmpiresRespawnGate(m_pEdict, 0.0f);
	helpers->ClientCommand(m_pEdict, command);

	RCBOT_DIAG("[RCBOT2] dead-spawn-reselect userid=%d team=%d old_spawn=%d new_spawn=%d reason=%s state=%s\n",
		engine->GetPlayerUserId(m_pEdict), team, activeSpawnId, newSpawnId,
		invalidReason != nullptr ? invalidReason : "invalid",
		normalSpawnStateName(m_normalStart.spawnState));

	m_normalStart.spawnState = EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED;
	m_normalStart.spawn = newSpawnId;
	m_normalStart.spawnSelectionEdict = newSpawnEdict;
	m_normalStart.spawnEligibilityLogged = false;
	m_normalStart.spawnFrames = 0;
	m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnSelectionTimeout;
	m_normalStart.spawnExpectedIndex = engine->IndexOfEdict(m_pEdict);
	m_normalStart.spawnExpectedUserId = engine->GetPlayerUserId(m_pEdict);
	m_normalStart.spawnExpectedEdict = m_pEdict;
	m_normalStart.spawnLastLifeStateKnown = false;
	m_normalStart.spawnLastLifeState = -1;
	m_normalStart.spawnLastTimerKnown = false;
	m_normalStart.spawnLastTimer = 0.0f;
}

bool CBotEmpires::readEmpiresIntProperty(const edict_t* pEdict,
	const char* propertyName, int& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadPlayerInt(pEdict, propertyName, value);
	value = -1;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || servergamedll == nullptr || propertyName == nullptr)
		return false;

	const ServerClass* playerClass = UTIL_FindServerClass("CEmpPlayer");
	if (playerClass == nullptr || playerClass->m_pTable == nullptr)
		return false;

	SendProp* prop = UTIL_FindSendProp(playerClass->m_pTable, propertyName);
	if (prop == nullptr || prop->GetType() != DPT_Int || prop->GetNumElements() != 1)
		return false;

	unsigned offset = 0;
	if (!UTIL_FindSendPropInfo(playerClass, propertyName, &offset) || offset == 0)
		return false;

	CClassInterfaceValue propertyValue("CEmpPlayer", propertyName, 0);
	propertyValue.findOffset();
	// The pinned SDK2013 declares CBaseEntity::m_lifeState as a char, even
	// though it is transported by a DPT_Int SendProp. Reading it as an int
	// consumes adjacent bytes and produced the invalid runtime value 512.
	if (std::strcmp(propertyName, "m_lifeState") == 0)
	{
		byte* currentValue = propertyValue.getBytePointer(pCurrentEdict);
		if (currentValue == nullptr)
			return false;

		value = static_cast<int>(*currentValue);
		return true;
	}

	int* currentValue = propertyValue.getIntPointer(pCurrentEdict);
	if (currentValue == nullptr)
		return false;

	value = *currentValue;
	return true;
}

bool CBotEmpires::readEmpiresFloatProperty(const edict_t* pEdict,
	const char* propertyName, float& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadPlayerFloat(pEdict, propertyName, value);
	value = 0.0f;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || servergamedll == nullptr || propertyName == nullptr)
		return false;

	const ServerClass* playerClass = UTIL_FindServerClass("CEmpPlayer");
	if (playerClass == nullptr || playerClass->m_pTable == nullptr)
		return false;

	SendProp* prop = UTIL_FindSendProp(playerClass->m_pTable, propertyName);
	if (prop == nullptr || prop->GetType() != DPT_Float || prop->GetNumElements() != 1)
		return false;

	unsigned offset = 0;
	if (!UTIL_FindSendPropInfo(playerClass, propertyName, &offset) || offset == 0)
		return false;

	CClassInterfaceValue propertyValue("CEmpPlayer", propertyName, 0);
	propertyValue.findOffset();
	float* currentValue = propertyValue.getFloatPointer(pCurrentEdict);
	if (currentValue == nullptr)
		return false;

	value = *currentValue;
	return true;
}

bool CBotEmpires::readEmpiresBoolProperty(const edict_t* pEdict,
	const char* propertyName, bool& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadPlayerBool(pEdict, propertyName, value);
	value = false;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || servergamedll == nullptr || propertyName == nullptr)
		return false;

	const ServerClass* playerClass = UTIL_FindServerClass("CEmpPlayer");
	if (playerClass == nullptr || playerClass->m_pTable == nullptr)
		return false;

	SendProp* prop = UTIL_FindSendProp(playerClass->m_pTable, propertyName);
	if (prop == nullptr || prop->GetType() != DPT_Int || prop->GetNumElements() != 1)
		return false;

	unsigned offset = 0;
	if (!UTIL_FindSendPropInfo(playerClass, propertyName, &offset) || offset == 0)
		return false;

	CClassInterfaceValue propertyValue("CEmpPlayer", propertyName, 0);
	propertyValue.findOffset();
	bool* currentValue = propertyValue.getBoolPointer(pCurrentEdict);
	if (currentValue == nullptr)
		return false;

	value = *currentValue;
	return true;
}

bool CBotEmpires::readEmpiresWeaponFloatProperty(const edict_t* pEdict,
	const char* propertyName, float& value) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadEntityFloat(pEdict, propertyName, value);
	value = 0.0f;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass != nullptr && pClass->m_pTable != nullptr)
	{
		SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
		unsigned offset = 0;
		if (pProp != nullptr && pProp->GetType() == DPT_Float &&
			pProp->GetNumElements() == 1 &&
			UTIL_FindSendPropInfo(pClass, propertyName, &offset) && offset != 0)
		{
			CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
				propertyName, 0);
			propertyValue.findOffset();
			float* pValue = propertyValue.getFloatPointer(pCurrentEdict);
			if (pValue != nullptr)
			{
				value = *pValue;
				return true;
			}
		}
	}

	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	float* pValue = reinterpret_cast<float*>(reinterpret_cast<char*>(pEntity) + offset);
	value = *pValue;
	return true;
}

namespace
{
// Entity index of a handle, -1 if the handle is invalid or stale: the edict
// serial (low NUM_NETWORKED_EHANDLE_SERIAL_NUMBER_BITS bits of the handle
// serial, see CBaseEntity::NetworkProp in the SDK) must match the slot.
int CheckedHandleIndex(const CBaseHandle* handle)
{
	if (handle == nullptr || engine == nullptr || !handle->IsValid())
		return -1;
	const int index = handle->GetEntryIndex();
	edict_t* edict = engine->PEntityOfEntIndex(index);
	if (edict == nullptr || edict->IsFree())
		return -1;
	const int mask = (1 << NUM_NETWORKED_EHANDLE_SERIAL_NUMBER_BITS) - 1;
	return (edict->m_NetworkSerialNumber & mask) == (handle->GetSerialNumber() & mask) ? index : -1;
}
}

edict_t* EmpiresCarriedWeapon(const CBaseHandle& handle)
{
	const int index = CheckedHandleIndex(&handle);
	if (index <= 0)
		return nullptr;
	edict_t* weapon = engine->PEntityOfEntIndex(index);
	const char* name = weapon->GetClassName();
	if (name == nullptr || std::strncmp(name, "weapon_", 7) != 0 ||
		CClassInterface::getWeaponState(weapon) == WEAPON_NOT_CARRIED)
		return nullptr;
	return weapon;
}

bool CBotEmpires::readEmpiresWeaponHandleProperty(const edict_t* pEdict,
	const char* propertyName, int& entityIndex) const
{
	entityIndex = -1;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass != nullptr && pClass->m_pTable != nullptr)
	{
		SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
		unsigned offset = 0;
		if (pProp != nullptr && pProp->GetType() == DPT_Int &&
			pProp->GetNumElements() == 1 &&
			UTIL_FindSendPropInfo(pClass, propertyName, &offset) && offset != 0)
		{
			CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
				propertyName, 0);
			propertyValue.findOffset();
			CBaseHandle* pHandle = propertyValue.getEntityHandle(pCurrentEdict);
			if (pHandle != nullptr)
			{
				entityIndex = CheckedHandleIndex(pHandle);
				return true;
			}
		}
	}

	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	datamap_t* pMap = CBaseEntity_GetDataDescMap(pEntity);
	const unsigned offset = pMap != nullptr ?
		UTIL_FindInDataMap(pMap, propertyName) : 0;
	if (offset == 0)
		return false;

	CBaseHandle* pHandle = reinterpret_cast<CBaseHandle*>(
		reinterpret_cast<char*>(pEntity) + offset);
	entityIndex = CheckedHandleIndex(pHandle);
	return true;
}

bool CBotEmpires::readEmpiresEntityHandleProperty(const edict_t* pEdict,
	const char* propertyName, const int element, int& entityIndex) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadEntityHandle(pEdict, propertyName, element, entityIndex);
	entityIndex = -1;
	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || pCurrentEdict->IsFree() ||
		servergamedll == nullptr || propertyName == nullptr || element < 0)
	{
		return false;
	}

	IServerUnknown* pUnknown = pCurrentEdict->GetUnknown();
	IServerNetworkable* pNetworkable = pUnknown != nullptr ?
		pUnknown->GetNetworkable() : nullptr;
	const ServerClass* pClass = pNetworkable != nullptr ?
		pNetworkable->GetServerClass() : nullptr;
	if (pClass == nullptr || pClass->m_pTable == nullptr)
		return false;

	SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propertyName);
	unsigned offset = 0;
	if (pProp == nullptr || !UTIL_FindSendPropInfo(pClass, propertyName, &offset) ||
		offset == 0)
	{
		return false;
	}

	if (pProp->GetType() == DPT_Int && pProp->GetNumElements() == 1)
	{
		if (element != 0)
			return false;

		CClassInterfaceValue propertyValue(pClass->m_pNetworkName,
			propertyName, 0);
		propertyValue.findOffset();
		CBaseHandle* pHandle = propertyValue.getEntityHandle(pCurrentEdict);
		if (pHandle == nullptr)
			return false;

		entityIndex = CheckedHandleIndex(pHandle);
		return true;
	}

	// Empires networks handle arrays as SendPropArray3: a DataTable named after the array with
	// one DPT_Int child "000", "001", ... per element (as m_iWeapon in ReadTurretArray). Without
	// this case every m_hPassengers read failed (run 20261114-2126: passenger_ok=0 on every
	// vehicle), so empty vehicles were never taken over.
	if (pProp->GetType() == DPT_DataTable && pProp->GetDataTable() != nullptr)
	{
		SendTable* table = pProp->GetDataTable();
		if (element >= table->GetNumProps())
			return false;
		SendProp* child = table->GetProp(element);
		char expected[16];
		snprintf(expected, sizeof(expected), "%03d", element);
		if (child == nullptr || child->GetName() == nullptr || std::strcmp(child->GetName(), expected) != 0 ||
			child->GetType() != DPT_Int || child->GetOffset() < 0)
			return false;
		CBaseEntity* pBase = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
		if (pBase == nullptr)
			return false;
		const CBaseHandle* pHandle = reinterpret_cast<const CBaseHandle*>(
			reinterpret_cast<const char*>(pBase) + offset + static_cast<unsigned>(child->GetOffset()));
		entityIndex = CheckedHandleIndex(pHandle);
		return true;
	}

	if (pProp->GetType() != DPT_Array ||
		pProp->GetArrayProp() == nullptr ||
		pProp->GetArrayProp()->GetType() != DPT_Int ||
		element >= pProp->GetNumElements())
	{
		return false;
	}

	// UTIL_FindSendPropInfo returns the dynamic base offset of the array.
	// The SDK2013 SendProp stride is the authoritative element layout; no
	// fixed offset or guessed vehicle layout is used here.
	const unsigned elementOffset = offset +
		static_cast<unsigned>(pProp->GetElementStride() * element);
	CBaseEntity* pEntity = pUnknown != nullptr ? pUnknown->GetBaseEntity() : nullptr;
	if (pEntity == nullptr)
		return false;

	CBaseHandle* pHandle = reinterpret_cast<CBaseHandle*>(
		reinterpret_cast<char*>(pEntity) + elementOffset);
	entityIndex = CheckedHandleIndex(pHandle);
	return true;
}

bool CBotEmpires::findEmpiresVehicleFactory(const int team,
	edict_t*& factory, Vector& origin, int& factoryTeam) const
{
	factory = nullptr;
	origin = vec3_origin;
	factoryTeam = -1;
	if (servertools == nullptr || engine == nullptr ||
		(team != EMP_TEAM_NF && team != EMP_TEAM_BE))
	{
		return false;
	}

	float bestDistance = (std::numeric_limits<float>::max)();
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			if (!b.isVehicleFactory || b.team != team)
				continue;
			if (b.health <= 0 || (b.maxHealth > 0 && b.health < b.maxHealth) || !b.fullyBuilt)
				continue;
			const float distance = (b.origin - getOrigin()).LengthSqr();
			if (distance >= bestDistance)
				continue;
			bestDistance = distance;
			factory = b.edict;
			origin = b.origin;
			factoryTeam = b.team;
		}
		return factory != nullptr;
	}
	for (CBaseEntity* pEntity = servertools->FirstEntity(); pEntity != nullptr;
		pEntity = servertools->NextEntity(pEntity))
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ?
			pUnknown->GetNetworkable() : nullptr;
		edict_t* pEdict = pNetworkable != nullptr ?
			pNetworkable->GetEdict() : nullptr;
		if (pEdict == nullptr || pEdict->IsFree() ||
			pEdict->GetClassName() == nullptr)
		{
			continue;
		}

		const char* className = pEdict->GetClassName();
		const bool isGenericFactory =
			std::strcmp(className, "emp_building_vehiclefactory") == 0;
		const bool isNfFactory =
			std::strcmp(className, "emp_building_nf_vehiclefactory") == 0;
		const bool isBeFactory =
			std::strcmp(className, "emp_building_imp_vehiclefactory") == 0;
		if (!isGenericFactory && !isNfFactory && !isBeFactory)
			continue;

		int candidateTeam = -1;
		const bool teamKnown = readEmpiresEntityIntProperty(
			pEdict, "m_iTeamNum", candidateTeam);
		if (!teamKnown || (candidateTeam != EMP_TEAM_NF && candidateTeam != EMP_TEAM_BE))
		{
			candidateTeam = isNfFactory ? EMP_TEAM_NF :
				(isBeFactory ? EMP_TEAM_BE : -1);
		}
		if (candidateTeam != team)
			continue;

		int health = -1;
		int maxHealth = -1;
		bool fullyBuilt = false;
		const bool healthKnown = readEmpiresEntityIntProperty(
			pEdict, "m_iHealth", health);
		const bool maxHealthKnown = readEmpiresEntityIntProperty(
			pEdict, "m_iMaxHealth", maxHealth);
		const bool fullyBuiltKnown = readEmpiresEntityBoolProperty(
			pEdict, "m_bFullyBuilt", fullyBuilt);
		if ((healthKnown && health <= 0) ||
			(healthKnown && maxHealthKnown && maxHealth > 0 && health < maxHealth) ||
			(fullyBuiltKnown && !fullyBuilt))
		{
			continue;
		}

		const Vector candidateOrigin = CBotGlobals::entityOrigin(pEdict);
		const float distance = (candidateOrigin - getOrigin()).LengthSqr();
		if (distance >= bestDistance)
			continue;

		bestDistance = distance;
		factory = pEdict;
		origin = candidateOrigin;
		factoryTeam = candidateTeam;
	}

	return factory != nullptr;
}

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
	EmpiresEngineerSurface::ShelterResolutionResult& outResult)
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
		sp.shieldedFromThreat = isPointShieldedFromThreat(spotEye, threatEye);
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
			lr.shieldedFromThreat = isPointShieldedFromThreat(spotEye, threatEye);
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
	const char* reason)
{
	if (building == nullptr || building->IsFree() || engine == nullptr || m_pSchedules == nullptr || !isAlive())
		return false;
	const float now = engine->Time();
	if (m_buildAssign.stage > 0 && m_buildAssign.building.get() == building &&
		now < m_buildAssign.cover.nextEvalAt)
		return false;
	m_buildAssign.cover.nextEvalAt = now + 0.5f;

	EmpiresEngineerSurface::ShelterResolutionResult res;
	if (!resolveEmpiresBuildingCoverShelter(building, threatPos, res))
		return false;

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
		reason != nullptr ? reason : "threat",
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
			if (toShelter.Length2D() <= 68.0f &&
				findEmpiresKitAim(building, getEyePosition(), leeAim))
			{
				m_buildAssign.cover.sprintingToShelter = false;
				m_buildAssign.cover.shelterHoldUntil = now + EmpiresEngineerSurface::kCoverHysteresisSeconds;
				m_buildAssign.requireSpot = false;
				m_buildAssign.kitAim = leeAim;
				haltEmpiresFootLocomotion("build-cover-arrived");
				RCBOT_DIAG("[RCBOT2] build-assign cover-arrived userid=%d building=%d mode=leeward-exterior pos=(%.0f %.0f %.0f)\n",
					engine->GetPlayerUserId(m_pEdict), buildingEnt, here.x, here.y, here.z);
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
					tryStartEmpiresBuildCoverRelocation(building, enemyPos, "enemy-los"))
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

bool CBotEmpires::observeEmpiresSquadProbeOnce(const int targetUserId)
{
	using namespace RCBotEmpiresSquadObservation;

	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr)
		return false;

	// Property reads are member helpers; any live normal Empires bot serves
	// as the reader. No state is written through it.
	CBotEmpires* reader = nullptr;
	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pCandidate = engine->PEntityOfEntIndex(index);
		if (pCandidate == nullptr || pCandidate->IsFree())
			continue;
		CBot* pBase = CBots::getBotPointer(pCandidate);
		if (pBase == nullptr)
			continue;
		reader = static_cast<CBotEmpires*>(pBase);
		break;
	}
	if (reader == nullptr)
		return false;

	int dumped = 0;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		if (pPlayer == nullptr || pPlayer->IsFree())
			continue;
		IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pPlayer);
		if (pInfo == nullptr || !pInfo->IsConnected())
			continue;
		const int userId = engine->GetPlayerUserId(pPlayer);
		if (targetUserId >= 0 && userId != targetUserId)
			continue;

		const int team = pInfo->GetTeamIndex();
		const int health = pInfo->GetHealth();
		const bool alive = !pInfo->IsObserver() && !pInfo->IsDead() &&
			health > 0;

		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* classPropertyName = nullptr;
		const bool classKnown = reader->readEmpiresClass(pPlayer,
			classId, classDesired, classDesiredKnown, classPropertyName);

		SquadFieldObservation fields;
		fields.squadKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iSquad", fields.squad);
		fields.positionKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iSquadPosition", fields.position);
		fields.explicitLeaderKnown = reader->readEmpiresEntityBoolProperty(
			pPlayer, "m_bSquadLeader", fields.explicitLeader);
		int squadXp = -1;
		const bool squadXpKnown = reader->readEmpiresEntityIntProperty(
			pPlayer, "m_iEmpSquadXP", squadXp);

		const LeaderInterpretation leader = InterpretSquadLeader(fields);
		const bool aliveEngineer = IsAliveEngineer(classKnown, classId,
			alive);

		logger->Log(LogLevel::INFO,
			"Empires squad-observation userid=%d index=%d team=%d connected=1 alive=%d health=%d class_known=%d class=%d class_property=%s squad_known=%d squad=%d position_known=%d position=%d explicit_leader_known=%d explicit_leader=%d derived_is_leader=%d encoding_match=%d ambiguous=%d alive_engineer=%d xp_known=%d xp=%d squad_status=%s position_status=%s explicit_status=%s xp_status=%s source=dynamic-public-property read_only=1",
			userId, index, team, alive ? 1 : 0, health,
			classKnown ? 1 : 0, classId,
			classPropertyName != nullptr ? classPropertyName : "<unknown>",
			fields.squadKnown ? 1 : 0, fields.squad,
			fields.positionKnown ? 1 : 0, fields.position,
			fields.explicitLeaderKnown ? 1 : 0,
			fields.explicitLeader ? 1 : 0,
			leader.isLeader ? 1 : 0, leader.encodingMatch ? 1 : 0,
			leader.ambiguous ? 1 : 0, aliveEngineer ? 1 : 0,
			squadXpKnown ? 1 : 0, squadXp,
			fields.squadKnown ? "RESOLVED" : "NOT_FOUND",
			fields.positionKnown ? "RESOLVED" : "NOT_FOUND",
			fields.explicitLeaderKnown ? "RESOLVED" : "NOT_FOUND",
			squadXpKnown ? "RESOLVED" : "NOT_FOUND");
		++dumped;
	}

	logger->Log(LogLevel::INFO,
		"Empires squad-observation-summary dumped=%d target_userid=%d source=dynamic-public-property read_only=1",
		dumped, targetUserId);
	return dumped > 0;
}

namespace
{
RCBotEmpiresLeadActuation::LeadActuationRequest
	g_empiresLeadActuationRequest;
bool g_empiresLeadActuationActive = false;
RCBotEmpiresLeadActuation::LeadActuationStatus
	g_empiresLeadActuationLastResult =
	RCBotEmpiresLeadActuation::LeadActuationStatus::NOT_REQUESTED;
float g_empiresLeadActuationSubmitTime = 0.0f;

CBotEmpires* leadActuationReader(int maxClients)
{
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pCandidate = engine->PEntityOfEntIndex(index);
		if (pCandidate == nullptr || pCandidate->IsFree())
			continue;
		CBot* pBase = CBots::getBotPointer(pCandidate);
		if (pBase == nullptr)
			continue;
		return static_cast<CBotEmpires*>(pBase);
	}
	return nullptr;
}
} // namespace

bool CBotEmpires::readLeadActuationParty(CBotEmpires* reader,
	RCBotEmpiresLeadActuation::LeadActuationParty& party)
{
	using namespace RCBotEmpiresLeadActuation;
	edict_t* pEdict = CBotGlobals::playerByUserId(
		party.identity.userId);
	if (pEdict == nullptr || pEdict->IsFree())
		return false;
	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(pEdict);
	if (pInfo == nullptr || !pInfo->IsConnected() || pInfo->IsHLTV() ||
		!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(pInfo->GetTeamIndex()))
		return false;
	party.connected = true;
	party.team = pInfo->GetTeamIndex();
	party.identity.entIndex = engine->IndexOfEdict(pEdict);
	int squad = -1;
	int position = -1;
	int squadXp = -1;
	party.squad = reader->readEmpiresEntityIntProperty(pEdict,
		"m_iSquad", squad) ? squad : -1;
	party.positionKnown = reader->readEmpiresEntityIntProperty(
		pEdict, "m_iSquadPosition", position);
	party.position = party.positionKnown ? position : -1;
	party.squadXpKnown = reader->readEmpiresEntityIntProperty(
		pEdict, "m_iEmpSquadXP", squadXp);
	party.squadXp = party.squadXpKnown ? squadXp : -1;
	return true;
}

bool CBotEmpires::requestEmpiresSquadLeadActuation(const int issuerUserId,
	const int targetUserId, const int contextGeneration)
{
	using namespace RCBotEmpiresLeadActuation;

	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr || helpers == nullptr)
		return false;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	CBotEmpires* reader = leadActuationReader(maxClients);
	if (reader == nullptr)
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=no-reader-bot issuer_userid=%d target_userid=%d",
			issuerUserId, targetUserId);
		return false;
	}

	LeadActuationRequest request;
	request.issuer.identity.userId = issuerUserId;
	request.target.identity.userId = targetUserId;
	request.contextGeneration = contextGeneration;
	if (!readLeadActuationParty(reader, request.issuer) ||
		!readLeadActuationParty(reader, request.target))
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=unresolved-party issuer_userid=%d target_userid=%d",
			issuerUserId, targetUserId);
		return false;
	}

	LeadActuationRejectReason reason = LeadActuationRejectReason::NONE;
	if (!ValidateLeadActuationParties(request.issuer, request.target,
		reason))
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=%s issuer_userid=%d issuer_index=%d issuer_squad=%d issuer_position=%d target_userid=%d target_index=%d target_squad=%d target_position=%d",
			LeadActuationRejectReasonName(reason),
			request.issuer.identity.userId,
			request.issuer.identity.entIndex, request.issuer.squad,
			request.issuer.position, request.target.identity.userId,
			request.target.identity.entIndex, request.target.squad,
			request.target.position);
		return false;
	}

	// A newer request supersedes a still-pending one; the old request is
	// never retried silently.
	if (g_empiresLeadActuationActive)
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=superseded previous_issuer_userid=%d previous_target_userid=%d",
			g_empiresLeadActuationRequest.issuer.identity.userId,
			g_empiresLeadActuationRequest.target.identity.userId);
	}

	char command[64] = {};
	snprintf(command, sizeof(command), "emp_make_lead %d\n",
		request.target.identity.entIndex);
	edict_t* pIssuerEdict = CBotGlobals::playerByUserId(issuerUserId);
	if (pIssuerEdict == nullptr || pIssuerEdict->IsFree())
	{
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=rejected reason=issuer-edict-lost issuer_userid=%d",
			issuerUserId);
		return false;
	}
	if (!EmpiresDispatchServerClientCommand(pIssuerEdict, command))
	{
		RCBOT_DIAG("[RCBOT2] squad-lead-actuation dispatch-failed issuer=%d target=%d cmd=%s\n",
			issuerUserId, targetUserId, command);
		return false;
	}

	request.status = LeadActuationStatus::REQUESTED;
	g_empiresLeadActuationRequest = request;
	g_empiresLeadActuationActive = true;
	g_empiresLeadActuationSubmitTime = gpGlobals->curtime;
	logger->Log(LogLevel::INFO,
		"Empires squad-lead-actuation=requested issuer_userid=%d issuer_index=%d issuer_position=%d target_userid=%d target_index=%d target_position=%d squad=%d xp=%d command=%s source=production-client-command",
		request.issuer.identity.userId,
		request.issuer.identity.entIndex, request.issuer.position,
		request.target.identity.userId,
		request.target.identity.entIndex, request.target.position,
		request.issuer.squad, request.issuer.squadXp, command);
	return true;
}

RCBotEmpiresLeadActuation::LeadActuationStatus
	CBotEmpires::pollEmpiresSquadLeadActuation()
{
	using namespace RCBotEmpiresLeadActuation;

	if (g_empiresLeadActuationActive && gpGlobals != nullptr)
	{
		const float elapsed = gpGlobals->curtime - g_empiresLeadActuationSubmitTime;
		if (elapsed > 6.0f || elapsed < -0.1f)
		{
			g_empiresLeadActuationActive = false;
			g_empiresLeadActuationLastResult = LeadActuationStatus::FAILED;
			RCBOT_DIAG("[RCBOT2] squad-lead-actuation timeout issuer=%d target=%d elapsed=%.1f\n",
				g_empiresLeadActuationRequest.issuer.identity.userId,
				g_empiresLeadActuationRequest.target.identity.userId, elapsed);
		}
	}
	if (!g_empiresLeadActuationActive)
		return g_empiresLeadActuationLastResult;
	if (engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || logger == nullptr)
		return LeadActuationStatus::REQUESTED;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	CBotEmpires* reader = leadActuationReader(maxClients);
	if (reader == nullptr)
		return LeadActuationStatus::REQUESTED;

	const LeadActuationRequest& request = g_empiresLeadActuationRequest;
	LeadActuationParty issuerNow;
	LeadActuationParty targetNow;
	issuerNow.identity.userId = request.issuer.identity.userId;
	targetNow.identity.userId = request.target.identity.userId;
	readLeadActuationParty(reader, issuerNow);
	readLeadActuationParty(reader, targetNow);

	// The live entity index is re-resolved on every poll and never cached
	// across disconnect/reconnect: a missing party reads back disconnected
	// and invalidates the request below.
	if (IsLeadActuationRequestStale(request, issuerNow, targetNow,
		request.contextGeneration))
	{
		g_empiresLeadActuationActive = false;
		g_empiresLeadActuationLastResult =
			LeadActuationStatus::INVALIDATED;
		logger->Log(LogLevel::INFO,
			"Empires squad-lead-actuation=invalidated issuer_userid=%d issuer_connected=%d issuer_squad=%d target_userid=%d target_connected=%d target_squad=%d",
			request.issuer.identity.userId,
			issuerNow.connected ? 1 : 0, issuerNow.squad,
			request.target.identity.userId,
			targetNow.connected ? 1 : 0, targetNow.squad);
		return LeadActuationStatus::INVALIDATED;
	}

	const LeadActuationStatus result = PollLeadActuationRequest(
		request, issuerNow, targetNow,
		gpGlobals->curtime - g_empiresLeadActuationSubmitTime);
	if (result == LeadActuationStatus::CONFIRMED ||
		result == LeadActuationStatus::FAILED)
	{
		g_empiresLeadActuationActive = false;
		g_empiresLeadActuationLastResult = result;
		RCBOT_DIAG("[RCBOT2] squad-lead-actuation result=%s issuer=%d(idx=%d,pos=%d) target=%d(idx=%d,pos=%d) squad=%d\n",
			LeadActuationStatusName(result),
			request.issuer.identity.userId, issuerNow.identity.entIndex, issuerNow.position,
			request.target.identity.userId, targetNow.identity.entIndex, targetNow.position,
			request.issuer.squad);
	}
	logger->Log(LogLevel::INFO,
		"Empires squad-lead-actuation=%s issuer_userid=%d issuer_position=%d target_userid=%d target_position=%d squad=%d xp_issuer=%d xp_target=%d source=public-sendprop",
		LeadActuationStatusName(result),
		request.issuer.identity.userId, issuerNow.position,
		request.target.identity.userId, targetNow.position,
		request.issuer.squad, issuerNow.squadXp, targetNow.squadXp);
	return result;
}

namespace
{
// Bounded death-vacancy Engineer Mass Revive transaction. One static
// slot: a second squad's vacancy waits until the active one terminates.
// intimacies with the actuation primitive are sequential (promote, then
// much later restore), never concurrent.
struct VacancyReviveTransaction
{
	bool active = false;
	int team = -1;
	int squad = -1;
	int generation = -1;
	int originalLeaderUserId = -1;
	int engineerUserId = -1;
	int originalLeaderPosition = -1;
	int engineerPosition = -1;
	// Death epoch of the original leader at transaction start: the
	// consumed-vacancy identity. Constant for one standing death,
	// advanced by the leader's respawn, so a later death re-opens.
	unsigned long long leaderLifeEpoch = 0;
	// Membership fingerprint: sorted (userid, position) pairs. A userid
	// set change is churn; a position change alone only voids exactness.
	std::vector<std::int64_t> fingerprint;
	int expectedReviveCount = 0;
	int requiredCost = 0;
	int balanceBefore = -1;
	RCBotEmpiresVacancyRevive::VacancyPhase phase =
		RCBotEmpiresVacancyRevive::VacancyPhase::IDLE;
	bool reviveIssued = false;
	int reviveVerifyPasses = 0;
	int reviveBalanceBefore = -1;
	std::vector<int> reviveDeadBefore;
	int reviveBalanceAfter = -1;
	int revivedCount = 0;
	bool restoreIssued = false;
	float reviveSettledTime = -1.0f;
	bool restoreDeferredLogged = false;
};

VacancyReviveTransaction g_vacancyTransaction;

// Consumed vacancy identities: one intervention per distinct leader
// death epoch. Keyed by (team, squad, original leader, that leader's
// life epoch), never by squad-goal generation alone.
RCBotEmpiresVacancyRevive::VacancyConsumedIdentities
	g_vacancyConsumedIdentities;
// Last blocked-identity report, so a standing consumed vacancy does
// not log every think.
RCBotEmpiresVacancyRevive::VacancyIdentity g_vacancyLastBlocked;
bool g_vacancyLastBlockedValid = false;

std::int64_t VacancyFingerprintEntry(const int userId, const int position)
{
	return (static_cast<std::int64_t>(userId) << 32) |
		static_cast<std::uint32_t>(position);
}

bool VacancySameUserIds(const std::vector<std::int64_t>& fingerprint,
	const std::vector<RCBotEmpiresVacancyRevive::VacancyMember>& members)
{
	std::vector<int> current;
	for (std::vector<RCBotEmpiresVacancyRevive::VacancyMember>::
		const_iterator it = members.begin(); it != members.end();
		++it)
		current.push_back(it->userId);
	std::sort(current.begin(), current.end());
	if (current.size() != fingerprint.size())
		return false;
	for (std::vector<int>::size_type i = 0; i < current.size(); ++i)
	{
		if (static_cast<int>(fingerprint[i] >> 32) != current[i])
			return false;
	}
	return true;
}
} // namespace

void CBotEmpires::updateEmpiresVacancyReviveIntervention()
{
	using namespace RCBotEmpiresVacancyRevive;
	using namespace RCBotEmpiresLeadActuation;

	if (!rcbot_empires_vacancy_revive.GetBool())
		return;
	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr || helpers == nullptr || logger == nullptr)
		return;
	// Only a living connected fake client drives. Dead bots never drive;
	// the dead original leader is still the promotion *issuer* later.
	if (!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0)
		return;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	int ownSquad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", ownSquad) ||
		ownSquad <= 0)
		return;

	int maxClients = gpGlobals->maxClients;
	const int configuredMaxClients = CBotGlobals::maxClients();
	if (configuredMaxClients > 0 && configuredMaxClients < maxClients)
		maxClients = configuredMaxClients;
	if (maxClients >= RCBOT_MAXPLAYERS)
		maxClients = RCBOT_MAXPLAYERS - 1;

	// Snapshot every connected same-squad member through public state.
	std::vector<VacancyMember> members;
	int balance = -1;
	bool balanceKnown = false;
	for (int index = 1; index <= maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		if (pPlayer == nullptr || pPlayer->IsFree())
			continue;
		IPlayerInfo* pInfo =
			playerinfomanager->GetPlayerInfo(pPlayer);
		if (pInfo == nullptr)
			continue;
		int memberSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad",
			memberSquad) ||
			!IsReadableSquadMember(pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, memberSquad, ownSquad,
				pInfo->IsObserver()))
			continue;
		VacancyMember member;
		member.userId = engine->GetPlayerUserId(pPlayer);
		if (member.userId <= 0)
			continue;
		member.team = team;
		member.squad = memberSquad;
		member.connected = true;
		int position = -1;
		member.positionKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iSquadPosition", position);
		member.position = member.positionKnown ? position : -1;
		const int health = pInfo->GetHealth();
		member.alive = IsSquadMemberAlive(pInfo->IsConnected(),
			pInfo->IsObserver(), pInfo->IsDead(), health,
			EmpiresPlayerLifeStateDead(pPlayer));
		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* propertyName = nullptr;
		member.isEngineer = readEmpiresClass(pPlayer, classId,
			classDesired, classDesiredKnown, propertyName) &&
			classId == EMP_CLASS_ENGINEER;
		CBot* pMemberBase = CBots::getBotPointer(pPlayer);
		member.controlled = !EmpiresIsHuman(pPlayer) && pMemberBase != nullptr;
		int memberXp = -1;
		if (readEmpiresEntityIntProperty(pPlayer, "m_iEmpSquadXP",
			memberXp) && !balanceKnown)
		{
			balance = memberXp;
			balanceKnown = true;
		}
		members.push_back(member);
	}

	// Driver election: exactly the lowest userid among living connected
	// controlled members acts, so concurrent drivers can never double
	// issue the single promotion or the single Revive.
	int lowestLiving = -1;
	for (std::vector<VacancyMember>::const_iterator it = members.begin();
		it != members.end(); ++it)
	{
		if (!it->connected || !it->controlled || !it->alive)
			continue;
		if (lowestLiving < 0 || it->userId < lowestLiving)
			lowestLiving = it->userId;
	}
	const int ownUserId = engine->GetPlayerUserId(m_pEdict);
	if (!IsVacancyReviveDriver(ownUserId, lowestLiving))
		return;

	VacancyReviveTransaction& transaction = g_vacancyTransaction;
	if (transaction.active && (transaction.team != team ||
		transaction.squad != ownSquad))
		return;

	if (!transaction.active)
	{
		const VacancyEvaluation evaluation = EvaluateVacancyRevive(
			members, team, ownSquad, balanceKnown, balance);
		if (evaluation.eligibility != VacancyEligibility::ELIGIBLE)
			return;
		const int generation = m_squad.goalGeneration;
		// Vacancy epoch: the dead original leader's own life
		// generation. Constant while they stay dead, advanced by
		// their respawn, so a later death is a NEW vacancy even
		// when the squad-goal generation never moved (notably the
		// steady -1 of goal-less squads). Squad-goal generation
		// stays transaction context only, never the consumed key.
		unsigned long long leaderLifeEpoch = 0;
		edict_t* pLeaderEdict = CBotGlobals::playerByUserId(
			evaluation.originalLeaderUserId);
		if (pLeaderEdict != nullptr && !pLeaderEdict->IsFree())
		{
			CBot* pLeaderBot =
				CBots::getBotPointer(pLeaderEdict);
			if (pLeaderBot != nullptr)
			{
				leaderLifeEpoch =
					pLeaderBot->getRecoveryLifeGeneration();
			}
		}
		if (leaderLifeEpoch == 0)
			return;
		VacancyIdentity identity;
		identity.team = team;
		identity.squad = ownSquad;
		identity.originalLeaderUserId =
			evaluation.originalLeaderUserId;
		identity.leaderLifeEpoch = leaderLifeEpoch;
		if (g_vacancyConsumedIdentities.IsConsumed(identity))
		{
			if (!g_vacancyLastBlockedValid ||
				!SameVacancyIdentity(g_vacancyLastBlocked,
				identity))
			{
				g_vacancyLastBlocked = identity;
				g_vacancyLastBlockedValid = true;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=blocked-consumed team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=same-vacancy-already-attempted",
					team, ownSquad, generation,
					identity.leaderLifeEpoch,
					evaluation.originalLeaderUserId,
					evaluation.engineerUserId,
					evaluation.expectedReviveCount,
					evaluation.requiredCost,
					evaluation.balanceBefore);
			}
			return;
		}
		// Start consumes the vacancy identity even if the run later
		// aborts.
		g_vacancyConsumedIdentities.Consume(identity);
		transaction = VacancyReviveTransaction();
		transaction.active = true;
		transaction.team = team;
		transaction.squad = ownSquad;
		transaction.generation = generation;
		transaction.leaderLifeEpoch = leaderLifeEpoch;
		transaction.originalLeaderUserId =
			evaluation.originalLeaderUserId;
		transaction.engineerUserId = evaluation.engineerUserId;
		transaction.engineerPosition = evaluation.engineerPosition;
		for (std::vector<VacancyMember>::const_iterator it =
			members.begin(); it != members.end(); ++it)
		{
			if (it->userId == evaluation.originalLeaderUserId)
				transaction.originalLeaderPosition = it->position;
			transaction.fingerprint.push_back(
				VacancyFingerprintEntry(it->userId, it->position));
		}
		std::sort(transaction.fingerprint.begin(),
			transaction.fingerprint.end());
		transaction.expectedReviveCount =
			evaluation.expectedReviveCount;
		transaction.requiredCost = evaluation.requiredCost;
		transaction.balanceBefore = evaluation.balanceBefore;
		transaction.phase = VacancyPhase::PROMOTING;
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=started team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=eligible",
			team, ownSquad, generation,
			transaction.leaderLifeEpoch,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore);
		if (!requestEmpiresSquadLeadActuation(
			transaction.originalLeaderUserId,
			transaction.engineerUserId))
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=promotion-rejected",
				team, ownSquad, generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
		}
		else
		{
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=promotion-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=primitive-submitted",
				team, ownSquad, generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
		}
		return;
	}

	if (transaction.phase == VacancyPhase::PROMOTING)
	{
		const LeadActuationStatus status =
			pollEmpiresSquadLeadActuation();
		if (status == LeadActuationStatus::REQUESTED)
			return;
		if (status != LeadActuationStatus::CONFIRMED)
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=promotion-%s",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore,
				LeadActuationStatusName(status));
			return;
		}
		if (!VacancySameUserIds(transaction.fingerprint, members))
		{
			transaction.phase = VacancyPhase::ABORTED;
			transaction.active = false;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=membership-churn-after-promotion",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
			return;
		}
		transaction.phase = PhaseAfterPromotion(true);
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=promotion-confirmed team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=readback-swap",
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore);
		return;
	}

	if (transaction.phase == VacancyPhase::REVIVING)
	{
		if (!transaction.reviveIssued)
		{
			if (!VacancySameUserIds(transaction.fingerprint,
				members))
			{
				transaction.phase = VacancyPhase::ABORTED;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=membership-churn-before-revive",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore);
				return;
			}
			bool engineerAlive = false;
			bool engineerAtZero = false;
			int actualDead = 0;
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (it->userId == transaction.engineerUserId)
				{
					engineerAlive = it->alive;
					engineerAtZero = it->positionKnown &&
						it->position == 0;
				}
				else if (!it->alive)
					++actualDead;
			}
			if (!ShouldSpendRevive(engineerAlive, engineerAtZero,
				actualDead, balanceKnown, balance))
			{
				transaction.phase = VacancyPhase::RESTORING;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=revive-skipped team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=actual-state-no-spend",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore, balance);
				return;
			}
			edict_t* pEngineerEdict = CBotGlobals::playerByUserId(
				transaction.engineerUserId);
			IPlayerInfo* pEngineerInfo =
				pEngineerEdict != nullptr ?
				playerinfomanager->GetPlayerInfo(
				pEngineerEdict) : nullptr;
			if (pEngineerEdict == nullptr ||
				pEngineerEdict->IsFree() || pEngineerInfo == nullptr ||
				!pEngineerInfo->IsConnected() ||
				pEngineerInfo->IsObserver() || pEngineerInfo->IsDead() ||
				pEngineerInfo->GetHealth() <= 0)
			{
				transaction.phase = VacancyPhase::ABORTED;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=aborted team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=engineer-unavailable-at-activation",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore);
				return;
			}
			transaction.reviveDeadBefore.clear();
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (!it->alive && it->userId !=
					transaction.engineerUserId)
					transaction.reviveDeadBefore.push_back(
						it->userId);
			}
			transaction.reviveBalanceBefore = balance;
			transaction.reviveIssued = true;
			transaction.reviveVerifyPasses = 0;
			helpers->ClientCommand(pEngineerEdict,
				"emp_menu_command 48 1\n");
			RCBOT_DIAG("[RCBOT2] %s event=requested team=%d squad=%d eng=%d expected=%d cost=%d balance=%d\n",
				SquadReviveLogTag(), transaction.team, transaction.squad,
				transaction.engineerUserId, transaction.expectedReviveCount,
				transaction.requiredCost, transaction.balanceBefore);
			logger->Log(LogLevel::INFO,
				"Empires %s vacancy-revive event=revive-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=-1 reason=single-activation",
				SquadReviveLogTag(),
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost,
				transaction.balanceBefore);
			return;
		}
		int nowAlive = 0;
		for (std::vector<int>::const_iterator it =
			transaction.reviveDeadBefore.begin();
			it != transaction.reviveDeadBefore.end(); ++it)
		{
			for (std::vector<VacancyMember>::const_iterator member =
				members.begin(); member != members.end();
				++member)
			{
				if (member->userId == *it && member->alive)
					++nowAlive;
			}
		}
		transaction.revivedCount = nowAlive;
		const int expectedSpend = ReviveCostForTargets(
			static_cast<int>(transaction.reviveDeadBefore.size()));
		if (balanceKnown)
			transaction.reviveBalanceAfter = balance;
		const bool fullSuccess = balanceKnown &&
			transaction.reviveBalanceAfter >= 0 &&
			transaction.reviveBalanceBefore -
			transaction.reviveBalanceAfter == expectedSpend &&
			nowAlive == static_cast<int>(
			transaction.reviveDeadBefore.size());
		const bool partialSpend = !fullSuccess && balanceKnown &&
			transaction.reviveBalanceAfter >= 0 &&
			transaction.reviveBalanceBefore >
			transaction.reviveBalanceAfter;
		++transaction.reviveVerifyPasses;
		if (!fullSuccess && !partialSpend &&
			transaction.reviveVerifyPasses <
			kVacancyReviveVerifyPasses)
			return;
		transaction.phase = VacancyPhase::RESTORING;
		if (fullSuccess || partialSpend)
			transaction.reviveSettledTime = gpGlobals->curtime;
		RCBOT_DIAG("[RCBOT2] %s event=%s team=%d squad=%d eng=%d revived=%d balance_before=%d balance_after=%d\n",
			SquadReviveLogTag(),
			fullSuccess ? "verified" : (partialSpend ? "partial" : "failed"),
			transaction.team, transaction.squad, transaction.engineerUserId,
			nowAlive, transaction.reviveBalanceBefore, transaction.reviveBalanceAfter);
		logger->Log(LogLevel::INFO,
			"Empires %s vacancy-revive event=revive-%s team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=revived=%d",
			SquadReviveLogTag(),
			fullSuccess ? "verified" :
			(partialSpend ? "partial" : "failed"),
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost,
			transaction.reviveBalanceBefore,
			transaction.reviveBalanceAfter, nowAlive);
		return;
	}

	if (transaction.phase == VacancyPhase::RESTORING)
	{
		if (!transaction.restoreIssued)
		{
			// The Revive activation closed the Engineer's native
			// client-command flood gate; submitting restore inside
			// it would be silently eaten. Wait for the verified
			// 2.0s gate plus margin instead of spending the single
			// restoration attempt into the void.
			if (!RestoreGateOpen(gpGlobals->curtime,
				transaction.reviveSettledTime))
			{
				if (!transaction.restoreDeferredLogged)
				{
					transaction.restoreDeferredLogged = true;
					logger->Log(LogLevel::INFO,
						"Empires vacancy-revive event=restoration-deferred team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=flood-gate",
						transaction.team, transaction.squad,
						transaction.generation,
						transaction.originalLeaderUserId,
						transaction.engineerUserId,
						transaction.expectedReviveCount,
						transaction.requiredCost,
						transaction.balanceBefore,
						transaction.reviveBalanceAfter);
				}
				return;
			}
			bool originalAlive = false;
			for (std::vector<VacancyMember>::const_iterator it =
				members.begin(); it != members.end(); ++it)
			{
				if (it->userId ==
					transaction.originalLeaderUserId &&
					it->connected && it->alive &&
					it->squad == transaction.squad)
					originalAlive = true;
			}
			if (!originalAlive)
			{
				transaction.phase = VacancyPhase::COMPLETE;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=engineer-remains-leader",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.leaderLifeEpoch,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore,
					transaction.reviveBalanceAfter);
				return;
			}
			if (!requestEmpiresSquadLeadActuation(
				transaction.engineerUserId,
				transaction.originalLeaderUserId))
			{
				transaction.phase = VacancyPhase::COMPLETE;
				transaction.active = false;
				logger->Log(LogLevel::INFO,
					"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=restore-invalid-leave-living-leader",
					transaction.team, transaction.squad,
					transaction.generation,
					transaction.leaderLifeEpoch,
					transaction.originalLeaderUserId,
					transaction.engineerUserId,
					transaction.expectedReviveCount,
					transaction.requiredCost,
					transaction.balanceBefore,
					transaction.reviveBalanceAfter);
				return;
			}
			transaction.restoreIssued = true;
			logger->Log(LogLevel::INFO,
				"Empires vacancy-revive event=restoration-requested team=%d squad=%d generation=%d orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=explicit-restore",
				transaction.team, transaction.squad,
				transaction.generation,
				transaction.originalLeaderUserId,
				transaction.engineerUserId,
				transaction.expectedReviveCount,
				transaction.requiredCost, transaction.balanceBefore,
				transaction.reviveBalanceAfter);
			return;
		}
		const LeadActuationStatus status =
			pollEmpiresSquadLeadActuation();
		if (status == LeadActuationStatus::REQUESTED)
			return;
		transaction.phase = VacancyPhase::COMPLETE;
		transaction.active = false;
		logger->Log(LogLevel::INFO,
			"Empires vacancy-revive event=complete team=%d squad=%d generation=%d epoch=%llu orig=%d eng=%d expected=%d cost=%d balance_before=%d balance_after=%d reason=restore-%s",
			transaction.team, transaction.squad,
			transaction.generation,
			transaction.leaderLifeEpoch,
			transaction.originalLeaderUserId,
			transaction.engineerUserId,
			transaction.expectedReviveCount,
			transaction.requiredCost, transaction.balanceBefore,
			transaction.reviveBalanceAfter,
			status == LeadActuationStatus::CONFIRMED ?
			"confirmed" : "failed-leave-living-leader");
		return;
	}
}

void CBotEmpires::observeEmpiresSquadRuntimeShadow()
{
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver())
		return;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) ||
		squad <= 0 || squad > static_cast<int>(
			RCBotEmpiresSquadRuntime::Adapter::kMaxSquadsPerTeam))
		return;

	RCBotEmpiresSquadRuntime::Input input;
	input.team = team;
	input.squadId = static_cast<RCBotOrder::RecipientId>(squad);
	input.now = gpGlobals->curtime;
	bool parentSeen = false;
	bool parentConsistent = true;
	Vector parentTarget = vec3_origin;

	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotPlayer& p : snap.players)
		{
			if (p.team != team || p.squad != squad)
				continue;
			RCBotEmpiresSquadRuntime::MemberObservation observation;
			observation.human = !p.fake;
			observation.state.memberId = p.userId > 0 ?
				static_cast<RCBotOrder::RecipientId>(p.userId) :
				static_cast<RCBotOrder::RecipientId>(100000 + p.clientIndex);
			observation.state.connected = p.connected;
			observation.state.alive = p.alive;
			observation.state.eligible = p.alive && p.fake;
			observation.state.isLeader = p.squadPosition == 0;
			observation.state.squadPosition = p.squadPosition;
			observation.state.origin = { p.origin.x, p.origin.y, p.origin.z };
			observation.state.velocity = { p.velocity.x, p.velocity.y, p.velocity.z };
			if (!p.connected || (!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(p.team) && p.observer))
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DISCONNECTED;
			else if (!p.alive)
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DEAD;
			else
				observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::ACTIVE;
			input.members.push_back(observation);

			if (p.commandTypeKnown && p.commandLocationKnown &&
				p.commandType == kEmpiresCommanderMoveType)
			{
				if (!parentSeen)
				{
					parentSeen = true;
					parentTarget = p.commandLocation;
				}
				else if ((parentTarget - p.commandLocation).LengthSqr() > 1.0f)
					parentConsistent = false;
			}
		}
	}
	else for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr ||
			pInfo->GetTeamIndex() != team)
			continue;

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			observedSquad != squad)
			continue;

		int position = -1;
		(void)readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", position);
		const int userId = engine->GetPlayerUserId(pPlayer);
		RCBotEmpiresSquadRuntime::MemberObservation observation;
		observation.human = !pInfo->IsFakeClient();
		observation.state.memberId = userId > 0 ?
			static_cast<RCBotOrder::RecipientId>(userId) :
			static_cast<RCBotOrder::RecipientId>(100000 + index);
		observation.state.connected = pInfo->IsConnected();
		observation.state.alive = observation.state.connected &&
			!pInfo->IsObserver() && !pInfo->IsDead() && pInfo->GetHealth() > 0;
		observation.state.eligible = observation.state.alive &&
			pInfo->IsFakeClient();
		observation.state.isLeader = position == 0;
		observation.state.squadPosition = position;
		const Vector origin = pInfo->GetAbsOrigin();
		const Vector entityOrigin = CBotGlobals::entityOrigin(pPlayer);
		const Vector observedOrigin = origin.IsValid() ? origin : entityOrigin;
		observation.state.origin = {
			observedOrigin.x, observedOrigin.y, observedOrigin.z };
		const Vector velocity = CBotGlobals::getVelocity(pPlayer);
		const Vector observedVelocity = velocity.IsValid() ? velocity : vec3_origin;
		observation.state.velocity = {
			observedVelocity.x, observedVelocity.y, observedVelocity.z };
		if (!observation.state.connected ||
			(!RCBotEmpiresVacancyRevive::IsEmpiresPlayTeam(pInfo->GetTeamIndex()) && pInfo->IsObserver()))
			observation.state.lifecycle =
				RCBotSquadDecision::MemberLifecycle::DISCONNECTED;
		else if (!observation.state.alive)
			observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::DEAD;
		else
			observation.state.lifecycle = RCBotSquadDecision::MemberLifecycle::ACTIVE;
		input.members.push_back(observation);

		int commandType = 0;
		Vector commandTarget = vec3_origin;
		const bool commandKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iCommandType", commandType);
		const bool targetKnown = readEmpiresEntityVectorProperty(
			pPlayer, "m_vCommandLocation", commandTarget);
		if (commandKnown && targetKnown && commandType == kEmpiresCommanderMoveType)
		{
			if (!parentSeen)
			{
				parentSeen = true;
				parentTarget = commandTarget;
			}
			else if ((parentTarget - commandTarget).LengthSqr() > 1.0f)
				parentConsistent = false;
		}
	}

	// Keep the normal SendProp observation as a fallback, but prefer a current
	// accepted Phase-10.6 SQUAD parent when its team-scoped recipient matches the
	// live membership being observed. This carries the actual Order Protocol key
	// into the shadow decision without dispatching movement or changing SendProps.
	input.parentOrder.present = parentSeen && parentConsistent;
	if (input.parentOrder.present)
	{
		input.parentOrder.fromSquadLeader = EmpiresOrderIsFromSquadLeader(m_pEdict);
		input.parentOrder.target = {
			parentTarget.x, parentTarget.y, parentTarget.z };
		// Empires does not expose the protocol deadline as a SendProp.  Zero is
		// the neutral observed value; the order identity is derived by the
		// adapter only when no protocol key is available.
		input.parentOrder.deadline = 0.0;
	const RCBotOrder::OrderKey parentKey = {
		protocolParent.orderId, protocolParent.generation };
	(void)g_empireSquadMoveRecipient.Update(now);
	if (!g_empireSquadMoveRecipient.HasActiveParent())
		return;

	RCBotSquadOrder::SquadMembershipObservation currentMembership =
		g_empireSquadMoveIdentityTracker.Observe(scopedSquadId,
			[&input]() {
				std::vector<RCBotOrder::RecipientId> ids;
				ids.reserve(input.members.size());
				for (const auto& member : input.members)
					ids.push_back(member.state.memberId);
				return ids;
			}());
	if (currentMembership.recipient != protocolParent.recipient)
	{
		(void)g_empireSquadMoveRecipient.CancelActiveParent(
			RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}
	RCBotSquadOrder::SquadMembershipSnapshot currentSnapshot;
	currentSnapshot.recipient = currentMembership.recipient;
	currentSnapshot.members = currentMembership.members;
	(void)g_empireSquadMoveRecipient.ObserveMembership(parentKey,
		currentSnapshot, now);
	for (const auto& member : input.members)
	{
		bool memberBlockedByOwner = false;
		if (member.state.eligible)
		{
			edict_t* memberEdict = CBotGlobals::playerByUserId(
				static_cast<int>(member.state.memberId));
			CBot* memberBot = memberEdict != nullptr ?
				CBots::getBotPointer(memberEdict) : nullptr;
			if (memberBot != nullptr &&
				EmpiresActionArbitration::BlocksSquadSpatialMove(
					static_cast<CBotEmpires*>(memberBot)->captureEmpiresActionOwnerSnapshot()))
			{
				memberBlockedByOwner = true;
			}
		}
		if (member.state.eligible && !memberBlockedByOwner)
			continue;
		(void)g_empireSquadMoveRecipient.ObserveMemberLifecycle(parentKey,
			protocolParent.recipient, member.state.memberId,
			memberBlockedByOwner ? RCBotOrder::DetailReason::CANCELLED :
				RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE, now);
	}
	if (!g_empireSquadMoveRecipient.HasActiveParent())
		return;

	if (!decision.Accepted() || !decision.current || !decision.autonomous ||
		decision.parentOrder.orderId != parentKey.orderId ||
		decision.parentOrder.generation != parentKey.generation ||
		decision.identity.squadGeneration != protocolParent.recipient.generation)
	{
		(void)g_empireSquadMoveRecipient.CancelActiveParent(
			RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}
	if (g_empireSquadMoveRecipient.ChildrenDispatched() &&
		!decision.semanticChange)
		return;

	RCBotSquadMovement::Input movementInput;
	movementInput.identity = decision.identity;
	movementInput.decisionRevision = decision.decisionRevision;
	movementInput.formationGeneration = decision.formationGeneration;
	movementInput.parentOrder = decision.parentOrder;
	movementInput.participation = decision.decision.participation;
	movementInput.formation = decision.formation;
	movementInput.now = now;
	for (const auto& member : decision.decision.canonicalMembers)
		movementInput.memberSnapshot.push_back(member.memberId);
	const RCBotSquadMovement::Result movement =
		RCBotSquadMovement::Resolve(movementInput);
	if (!movement.valid)
	{
		if (logger != nullptr)
			logger->Log(LogLevel::ERROR,
				"Empires squad spatial movement rejected parent=%llu/%llu squad_generation=%llu decision_revision=%llu formation_generation=%llu diagnostic=%d",
				static_cast<unsigned long long>(parentKey.orderId),
				static_cast<unsigned long long>(parentKey.generation),
				static_cast<unsigned long long>(decision.identity.squadGeneration),
				static_cast<unsigned long long>(decision.decisionRevision),
				static_cast<unsigned long long>(decision.formationGeneration),
				static_cast<int>(movement.diagnostic));
		if (!g_empireSquadMoveRecipient.ChildrenDispatched())
		{
			std::vector<RCBotSquadOrder::ChildMovementTarget> excluded;
			for (const auto memberId :
				g_empireSquadMoveRecipient.ActiveMemberSnapshot())
			{
				RCBotSquadOrder::ChildMovementTarget target;
				target.memberId = memberId;
				excluded.push_back(target);
			}
			(void)g_empireSquadMoveRecipient.DispatchChildren(parentKey,
				excluded, now);
		}
		else
			(void)g_empireSquadMoveRecipient.CancelActiveParent(
				RCBotOrder::DetailReason::STALE_CONTEXT, now);
		return;
	}

	if (!g_empireSquadMoveRecipient.ChildrenDispatched())
	{
		const std::vector<RCBotOrder::RecipientId> snapshotMembers =
			g_empireSquadMoveRecipient.ActiveMemberSnapshot();
		if (snapshotMembers.empty())
		{
			(void)g_empireSquadMoveRecipient.CancelActiveParent(
				RCBotOrder::DetailReason::STALE_CONTEXT, now);
			return;
		}
		std::vector<RCBotSquadOrder::ChildMovementTarget> targets;
		targets.reserve(snapshotMembers.size());
		for (const auto memberId : snapshotMembers)
		{
			RCBotSquadOrder::ChildMovementTarget target;
			target.memberId = memberId;
			const auto resolved = std::find_if(movement.members.begin(),
				movement.members.end(), [memberId](const auto& value) {
					return value.memberId == memberId;
				});
			if (resolved != movement.members.end() && resolved->hasTarget)
			{
				target.hasTarget = true;
				target.target = resolved->target;
				target.slotId = resolved->slotId;
				target.squadGeneration = decision.identity.squadGeneration;
				target.decisionRevision = decision.decisionRevision;
				target.formationGeneration = decision.formationGeneration;
				target.claimResourceKind = static_cast<std::uint8_t>(
					resolved->claimKey.resourceKind);
				target.claimResourceId = resolved->claimKey.resourceId;
				target.claimResourceGeneration =
					resolved->claimKey.resourceGeneration;
			}
			targets.push_back(target);
		}
		(void)g_empireSquadMoveRecipient.SetNavigationSinks(
			StartEmpiresSquadSpatialNavigation,
			CancelEmpiresSquadSpatialNavigation);
		(void)g_empireSquadMoveRecipient.DispatchChildren(parentKey,
			targets, now);
		return;
	}

	for (const auto& resolved : movement.members)
	{
		const std::vector<RCBotSquadOrder::ChildExecution> children =
			g_empireSquadMoveRecipient.ActiveChildren();
		const auto active = std::find_if(children.begin(), children.end(),
			[&resolved](const auto& child) {
				return child.memberId == resolved.memberId &&
					!RCBotOrder::IsTerminal(child.record.state);
			});
		if (active == children.end())
			continue;
		if (!resolved.hasTarget)
		{
			(void)g_empireSquadMoveRecipient.ObserveMemberLifecycle(parentKey,
				protocolParent.recipient, resolved.memberId,
				RCBotOrder::DetailReason::DEATH_OR_LIFECYCLE, now);
			continue;
		}
		RCBotSquadOrder::ChildMovementTarget target;
		target.memberId = resolved.memberId;
		target.hasTarget = true;
		target.target = resolved.target;
		target.slotId = resolved.slotId;
		target.squadGeneration = decision.identity.squadGeneration;
		target.decisionRevision = decision.decisionRevision;
		target.formationGeneration = decision.formationGeneration;
		target.claimResourceKind = static_cast<std::uint8_t>(
			resolved.claimKey.resourceKind);
		target.claimResourceId = resolved.claimKey.resourceId;
		target.claimResourceGeneration = resolved.claimKey.resourceGeneration;
		(void)g_empireSquadMoveRecipient.ReplaceChildMovementTarget(parentKey,
			active->key, resolved.memberId, target, now);
	}
}

void CBotEmpires::observeEmpiresSquadGameplay()
{
	// Empires exposes the squad membership tuple through public SendProps and
	// accepts the normal client command `emp_squad_join <id>`. Keep this first
	// gameplay step deliberately small: only normal fake clients may cooperate,
	// a human-owned squad is never selected, and all decisions are based on the
	// public squad id/position readback. Formation movement and leader powers are
	// separate, not implied by this membership bridge.
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || helpers == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || !rcbot_bots_form_squads.GetBool())
	{
		return;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	int position = -1;
	bool explicitLeader = false;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad))
		return;
	(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);
	const bool explicitLeaderKnown = readEmpiresEntityBoolProperty(m_pEdict,
		"m_bSquadLeader", explicitLeader);
	const bool explicitLeaderChanged = explicitLeaderKnown !=
		m_squad.leaderKnownObserved ||
		(explicitLeaderKnown && explicitLeader != m_squad.leaderObserved);

	if (squad != m_squad.observed ||
		position != m_squad.positionObserved || explicitLeaderChanged)
	{
		const bool positionIsLeader = position == 0;
		const bool positionChanged =
			(m_squad.positionObserved == 0) != positionIsLeader;
		char detail[192] = {};
		snprintf(detail, sizeof(detail),
			"source=public-sendprop;position=%d;position_is_leader=%d;explicit_leader_known=%d;explicit_leader=%d;encoding_match=%d",
			position, positionIsLeader ? 1 : 0,
			explicitLeaderKnown ? 1 : 0, explicitLeader ? 1 : 0,
			explicitLeaderKnown && positionIsLeader == explicitLeader ? 1 : 0);
		if (m_squad.observed <= 0 && squad > 0)
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_JOIN", nullptr,
				"source=public-sendprop");
		else if (m_squad.observed > 0 && squad <= 0)
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_LEAVE", nullptr,
				"source=public-sendprop");
		if (m_squad.observed > 0 && squad > 0 &&
			(positionChanged || (m_squad.leaderKnownObserved &&
				explicitLeaderKnown && explicitLeaderChanged)))
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_LEADER_CHANGED", nullptr,
				detail);
		if (squad > 0)
			EmpiresAnalysis::RecordBotEvent(this,
				"SQUAD_LEADER_ENCODING_OBSERVED", nullptr, detail);
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad=state userid=%d team=%d squad=%d position=%d position_is_leader=%d explicit_leader_known=%d explicit_leader=%d encoding_match=%d source=public-sendprop",
			engine->GetPlayerUserId(m_pEdict), team, squad, position,
			positionIsLeader ? 1 : 0, explicitLeaderKnown ? 1 : 0,
			explicitLeader ? 1 : 0,
			explicitLeaderKnown && positionIsLeader == explicitLeader ? 1 : 0);
		m_squad.observed = squad;
		m_squad.positionObserved = position;
		m_squad.leaderObserved = explicitLeader;
		m_squad.leaderKnownObserved = explicitLeaderKnown;
	}

	bool humanOnServer = false;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer != nullptr && !pPlayer->IsFree() && pInfo != nullptr &&
			pInfo->IsConnected() && !pInfo->IsFakeClient() && !pInfo->IsHLTV())
		{
			humanOnServer = true;
			break;
		}
	}

	if (squad > 0)
	{
		// Playtest 10.12.: The bot commander stays outside pure-bot squads so it never occupies
		// a squad slot or gets promoted to Squad 1 Leader while seated in the CV.
		if ((m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 || commanderVehicleEntryActive()) &&
			engine->Time() >= m_squad.nextActionTime)
		{
			bool sameSquadHuman = false;
			for (int index = 1; index <= gpGlobals->maxClients; ++index)
			{
				edict_t* pPlayer = engine->PEntityOfEntIndex(index);
				IPlayerInfo* pInfo = pPlayer != nullptr ?
					playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
				if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr || pInfo->IsFakeClient())
					continue;
				int mateSq = 0;
				if (readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mateSq) &&
					RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						pInfo->IsConnected(), pInfo->IsHLTV(),
						pInfo->GetTeamIndex(), team, mateSq, squad, pInfo->IsObserver()))
				{
					sameSquadHuman = true;
					break;
				}
			}
			if (!sameSquadHuman)
			{
				helpers->ClientCommand(m_pEdict, "emp_squad_leave\n");
				m_squad.nextActionTime = engine->Time() + 2.0f;
				m_squad.joinAttempts = 0;
				RCBOT_DIAG("[RCBOT2] squad-commander-leave userid=%d team=%d squad=%d\n",
					engine->GetPlayerUserId(m_pEdict), team, squad);
				return;
			}
		}
		// Playtest 06.12.: when a human is on the server, keep bot squads at <= 4 players so a
		// human always has a free slot. If a pure-bot squad already had 5 bots before the human
		// joined, the 5th bot leaves and joins an open squad on the next tick.
		if (humanOnServer && position >= RCBotEmpiresSquadJoin::kHumanPresentSquadCapacity &&
			engine->Time() >= m_squad.nextActionTime)
		{
			int sameSquadMembers = 0;
			bool sameSquadHuman = false;
			for (int index = 1; index <= gpGlobals->maxClients; ++index)
			{
				edict_t* pPlayer = engine->PEntityOfEntIndex(index);
				IPlayerInfo* pInfo = pPlayer != nullptr ?
					playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
				if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
					continue;
				int mateSq = 0;
				if (readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mateSq) &&
					RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						pInfo->IsConnected(), pInfo->IsHLTV(),
						pInfo->GetTeamIndex(), team, mateSq, squad, pInfo->IsObserver()))
				{
					++sameSquadMembers;
					if (!pInfo->IsFakeClient())
						sameSquadHuman = true;
				}
			}
			if (!sameSquadHuman && sameSquadMembers > RCBotEmpiresSquadJoin::kHumanPresentSquadCapacity)
			{
				helpers->ClientCommand(m_pEdict, "emp_squad_leave\n");
				m_squad.nextActionTime = engine->Time() + 2.0f;
				m_squad.joinAttempts = 0;
				RCBOT_DIAG("[RCBOT2] squad-cap-leave userid=%d team=%d squad=%d pos=%d members=%d\n",
					engine->GetPlayerUserId(m_pEdict), team, squad, position, sameSquadMembers);
				return;
			}
		}
		tickEmpiresSquadLeadershipPolicy();
		return;
	}
	if (m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 || commanderVehicleEntryActive())
		return;
	if (engine->Time() < m_squad.nextActionTime ||
		m_squad.joinAttempts >= 3)
	{
		return;
	}

	int unassignedBotCount = 0;
	int teamBotCount = 0; // TODO 32 lane squads: bots on this team, the bot itself included
	int lowestUnassignedBotUserId = 0;
	std::vector<RCBotEmpiresSquadJoin::SquadObservation> squads;
	const int currentUserId = engine->GetPlayerUserId(m_pEdict);

	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr ||
			!pInfo->IsConnected() || pInfo->IsHLTV() ||
			pInfo->GetTeamIndex() != team)
		{
			continue;
		}

		int teammateSquad = 0;
		const bool teammateSquadKnown = readEmpiresEntityIntProperty(
			pPlayer, "m_iSquad", teammateSquad);
		if (!teammateSquadKnown)
			continue;

		if (teammateSquad > 0)
		{
			auto found = std::find_if(squads.begin(), squads.end(),
				[teammateSquad](const RCBotEmpiresSquadJoin::SquadObservation& item)
				{ return item.id == teammateSquad; });
			if (found == squads.end())
			{
				squads.push_back({ teammateSquad, 1, !pInfo->IsFakeClient() });
			}
			else
			{
				++found->members;
				if (!pInfo->IsFakeClient())
					found->humanOwned = true;
			}
		}

		if (!pInfo->IsFakeClient())
			continue;

		CBot* pOtherBot = CBots::getBotPointer(pPlayer);
		if (pOtherBot == nullptr)
			continue;
		++teamBotCount;
		if (teammateSquad > 0)
			continue;

		if (pInfo->IsDead() || pInfo->GetHealth() <= 0)
			continue;

		++unassignedBotCount;
		const int userId = engine->GetPlayerUserId(pPlayer);
		if (userId > 0 && (lowestUnassignedBotUserId == 0 ||
			userId < lowestUnassignedBotUserId))
		{
			lowestUnassignedBotUserId = userId;
		}
	}

	RCBotEmpiresSquadJoin::Input input;
	input.humanPresent = humanOnServer;
	// TODO 32: one bot squad per lane (the commander bot does not join a squad).
	if (rcbot_empires_squad_lane_split.GetBool())
		input.targetSize = RCBotEmpiresSquadJoin::LaneSquadSize((std::max)(0, teamBotCount - 1), humanOnServer);
	input.ownSquad = squad;
	input.attempts = m_squad.joinAttempts;
	input.unassignedBots = unassignedBotCount;
	input.lowestUnassignedUserId = lowestUnassignedBotUserId;
	input.currentUserId = currentUserId;
	input.squads = std::move(squads);
	const RCBotEmpiresSquadJoin::Result candidate =
		RCBotEmpiresSquadJoin::Select(input);
	if (candidate.status != RCBotEmpiresSquadJoin::Status::JOIN)
		return;
	const int selectedSquad = candidate.squadId;
	if (selectedSquad <= 0)
	{
		m_squad.nextActionTime = engine->Time() + 10.0f;
		return;
	}

	char command[64] = {};
	snprintf(command, sizeof(command), "emp_squad_join %d\n", selectedSquad);
	helpers->ClientCommand(m_pEdict, command);
	++m_squad.joinAttempts;
	m_squad.nextActionTime = engine->Time() + 5.0f;
	logger->Log(LogLevel::INFO,
		"Empires gameplay squad=join-requested userid=%d team=%d squad_id=%d attempts=%d command=%s reason=%s",
		currentUserId, team, selectedSquad, m_squad.joinAttempts, command,
		candidate.squadId <= 1 ? "first-available-squad" : "first-free-or-next-sequential");
}

void CBotEmpires::clearEmpiresStartAnchorRecovery()
{
	m_capture.startAnchorRecovery.reset();
	m_capture.startAnchorRecoveryWaypoint = -1;
	m_capture.startAnchorRecoveryStartOrigin = vec3_origin;
	m_capture.startAnchorRecoveryStartTime = 0.0f;
}

void CBotEmpires::resetEmpiresSquadGoalState()
{
	m_squad.goalTaskIssued = false;
	m_squad.goalReached = false;
	m_squad.goalGeneration = -1;
	m_squad.goalWaypoint = -1;
	m_squad.goalLeaderUserId = -1;
	m_squad.goalRecoveryAttempts = 0;
	m_squad.goalOrigin = vec3_origin;
	m_squad.goalTarget = vec3_origin;
}

int CBotEmpires::recoveryEpisodeBotId() const
{
	if (engine == nullptr || m_pEdict == nullptr)
		return -1;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	return userId > 0 ? userId : engine->IndexOfEdict(m_pEdict);
}

void CBotEmpires::ensureEmpiresRecoveryEpisode(
	const RCBotRecovery::Domain domain, const char* subjectId,
	const std::uint64_t domainGeneration, const char* reason)
{
	if (subjectId == nullptr || *subjectId == '\0' ||
		domain == RCBotRecovery::Domain::UNKNOWN)
		return;

	if (!getRecoveryEpisodeIdentity().IsActive() &&
		m_recovery.tracker.HasActive())
	{
		// A base lifecycle reset already emitted the terminal observation. Drop
		// only the stale local tracker value before opening the new life/domain.
		m_recovery.tracker.End();
	}

	const RCBotRecovery::RecoveryEpisodeIdentity& previous =
		m_recovery.tracker.Active();
	const int botId = recoveryEpisodeBotId();
	const std::uint64_t lifeGeneration = getRecoveryLifeGeneration();
	const bool sameGoal = previous.IsActive() &&
		previous.botId == botId &&
		previous.lifeGeneration == lifeGeneration &&
		previous.domain == domain &&
		previous.subjectId == subjectId &&
		previous.domainGeneration == domainGeneration;
	if (!sameGoal && previous.IsActive())
	{
		EmpiresAnalysis::RecordRecoveryEpisodeReplacement(this, previous,
			reason != nullptr ? reason : "practical-goal-replaced");
		EmpiresAnalysis::RecordRecoveryEpisodeEnd(this, previous,
			"GOAL_REPLACED");
		m_recovery.tracker.End();
		clearRecoveryEpisodeIdentity();
	}

	bool reused = false;
	const RCBotRecovery::RecoveryEpisodeIdentity identity =
		m_recovery.tracker.Start(botId, lifeGeneration, domain,
			subjectId, domainGeneration, &reused);
	setRecoveryEpisodeIdentity(identity);
	m_recovery.policy.ObserveEpisode(identity);
	if (!sameGoal && domain == RCBotRecovery::Domain::CAPTURE)
		m_recovery.captureProgress = -1;
	if (reused)
		EmpiresAnalysis::RecordRecoveryEpisodeReuse(this, identity,
			reason != nullptr ? reason : "same-practical-goal");
	else
		EmpiresAnalysis::RecordRecoveryEpisodeBegin(this, identity,
			reason != nullptr ? reason : "practical-goal-selected");
}

void CBotEmpires::reuseEmpiresRecoveryEpisode(const char* reason)
{
	if (getRecoveryEpisodeIdentity().IsActive())
		EmpiresAnalysis::RecordRecoveryEpisodeReuse(this,
			getRecoveryEpisodeIdentity(),
			reason != nullptr ? reason : "same-practical-goal");
}

void CBotEmpires::endEmpiresRecoveryEpisode(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (identity.IsActive())
	{
		if (reason != nullptr && std::strcmp(reason, "SUCCESS") == 0)
			EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
				"RECOVERY_SUCCESS", identity,
				m_recovery.policy.ConsecutiveExhaustions(),
				"domain-success");
		EmpiresAnalysis::RecordRecoveryEpisodeEnd(this, identity,
			reason != nullptr ? reason : "UNKNOWN");
	}
	m_recovery.tracker.End();
	m_recovery.policy.Reset();
	clearRecoveryEpisodeIdentity();
	m_recovery.capturePoint = -1;
	m_recovery.captureProgress = -1;
	m_recovery.squadTeam = -1;
	m_recovery.squad = -1;
	m_recovery.squadGeneration = -1;
	m_recovery.squadWaypoint = -1;
}

void CBotEmpires::observeEmpiresRecoveryDomainExhausted(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive())
		return;

	const RCBotRecovery::DomainExhaustionResult result =
		m_recovery.policy.RecordDomainExhausted(identity,
			engine != nullptr ? static_cast<double>(engine->Time()) : 0.0);
	EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
		"RECOVERY_DOMAIN_EXHAUSTED", identity,
		result.consecutiveExhaustions,
		reason != nullptr ? reason : "domain-recovery-exhausted");
	if (!result.suppressionStarted)
		return;

	if (identity.domain == RCBotRecovery::Domain::SQUAD)
	{
		// Squad remains shadow-only in v1.  This event is the complete
		// diagnostic decision; no shared order, goal or route is changed.
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"SQUAD_RECOVERY_WOULD_SUPPRESS", identity,
			result.consecutiveExhaustions, "shadow-only");
	}
	else if (identity.domain == RCBotRecovery::Domain::CAPTURE)
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_STARTED", identity,
			result.consecutiveExhaustions,
			eta_recovery_active.GetBool() ? "capture-active" :
				"capture-active-disabled");
	}
}

void CBotEmpires::observeEmpiresRecoveryProgress(const char* reason)
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() ||
		!m_recovery.policy.RecordMeaningfulProgress(identity))
		return;

	EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
		"RECOVERY_PROGRESS_RESET", identity, 0,
		reason != nullptr ? reason : "meaningful-domain-progress");
}

bool CBotEmpires::isEmpiresCaptureCandidateSuppressed(const int pointIndex)
{
	if (!eta_recovery_active.GetBool() || engine == nullptr || pointIndex < 0)
		return false;
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() || identity.domain != RCBotRecovery::Domain::CAPTURE ||
		identity.subjectId != std::to_string(pointIndex))
		return false;

	const RCBotRecovery::SuppressionCheck check =
		m_recovery.policy.CheckSuppression(identity,
			static_cast<double>(engine->Time()));
	if (check == RCBotRecovery::SuppressionCheck::EXPIRED)
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_EXPIRED", identity,
			m_recovery.policy.ConsecutiveExhaustions(),
			"suppression-window-expired");
		return false;
	}
	if (check != RCBotRecovery::SuppressionCheck::SUPPRESSED)
		return false;

	if (m_recovery.policy.MarkSuppressionApplied(identity))
	{
		EmpiresAnalysis::RecordRecoveryPolicyEvent(this,
			"RECOVERY_SUPPRESSION_APPLIED", identity,
			m_recovery.policy.ConsecutiveExhaustions(),
			"capture-candidate-skipped");
	}
	return true;
}

bool CBotEmpires::hasActiveEmpiresSquadRecoveryGoal() const
{
	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() ||
		identity.domain != RCBotRecovery::Domain::SQUAD)
		return false;

	const EmpiresSquadGoalState* pGoal = empSquadGoalState(
		m_recovery.squadTeam, m_recovery.squad);
	return pGoal != nullptr && pGoal->active &&
		pGoal->generation == m_recovery.squadGeneration &&
		pGoal->waypoint == m_recovery.squadWaypoint;
}

void CBotEmpires::observeEmpiresRecoveryEpisode()
{
	const int team = getTeam();
	if (m_recovery.lastTeam >= 0 && team != m_recovery.lastTeam &&
		getRecoveryEpisodeIdentity().IsActive())
	{
		endEmpiresRecoveryEpisode("TEAM_CHANGE");
	}
	m_recovery.lastTeam = team;

	const RCBotRecovery::RecoveryEpisodeIdentity& identity =
		getRecoveryEpisodeIdentity();
	if (!identity.IsActive() || identity.domain != RCBotRecovery::Domain::CAPTURE ||
		m_recovery.capturePoint < 0)
		return;

	CBotMod* currentMod = CBotGlobals::getCurrentMod();
	if (currentMod == nullptr || currentMod->getBotType() != BOTTYPE_EMPIRES)
		return;
	const CEmpiresMod* empiresMod = static_cast<const CEmpiresMod*>(currentMod);
	for (const CEmpiresMod::CapturePointObservation& point :
		empiresMod->getCapturePoints())
	{
		if (!point.pointIndexKnown ||
			point.pointIndex != m_recovery.capturePoint)
			continue;
		if (point.progressKnown)
		{
			if (m_recovery.captureProgress >= 0 &&
				point.progress > m_recovery.captureProgress)
			{
				observeEmpiresRecoveryProgress("capture-objective-progress");
			}
			m_recovery.captureProgress = point.progress;
		}
		if (point.teamOwnerKnown && point.teamOwner == team)
		{
			const std::string detail = "point=" +
				std::to_string(m_recovery.capturePoint) + ";" +
				getEmpiresCombatCorrelation();
			EmpiresAnalysis::RecordBotEvent(this, "CAPTURE_COMPLETED",
				nullptr, detail.c_str());
			endEmpiresRecoveryEpisode("SUCCESS");
		}
		else if ((team == EMP_TEAM_NF ? point.nfCappableKnown :
			point.beCappableKnown) &&
			((team == EMP_TEAM_NF && point.nfCappable == 0) ||
				(team == EMP_TEAM_BE && point.beCappable == 0)))
		{
			const std::string detail = "point=" +
				std::to_string(m_recovery.capturePoint) + ";" +
				getEmpiresCombatCorrelation();
			EmpiresAnalysis::RecordBotEvent(this, "OBJECTIVE_INVALIDATED",
				nullptr, detail.c_str());
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		}
		break;
	}
}

int CBotEmpires::countEmpiresSquadBots(const int team, const int squad) const
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || squad <= 0 ||
		squad >= 64 || engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr)
	{
		return 0;
	}

	int count = 0;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
		{
			continue;
		}

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, observedSquad, squad, pInfo->IsObserver()))
		{
			continue;
		}

		// A human-owned squad is outside the autonomous coordination boundary.
		// Do not turn an observed human squad into a bot formation target.
		if (!pInfo->IsFakeClient())
			return -1;

		CBot* pOtherBot = CBots::getBotPointer(pPlayer);
		if (pOtherBot == nullptr ||
			pInfo->IsDead() || pInfo->GetHealth() <= 0)
		{
			continue;
		}
		++count;
	}

	return count;
}

int CBotEmpires::findEmpiresSquadLeader(const int team, const int squad) const
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || squad <= 0 ||
		squad >= 64 || engine == nullptr || playerinfomanager == nullptr ||
		gpGlobals == nullptr)
	{
		return -1;
	}

	// Wave 2 unified squad rule: Human > Bot-Engineer > Rest.
	// A human-led squad no longer returns -1 blindly; if a connected human is in the squad,
	// return that human's userId when alive (so squad bots can follow loosely offset), and -1
	// only while the human is dead (bots resume following once the human respawns).
	std::vector<RCBotEmpiresLeadActuation::SquadLeaderCandidate> candidates;
	bool humanInSquad = false;
	bool humanAliveInSquad = false;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pPlayer == nullptr || pPlayer->IsFree() || pInfo == nullptr)
		{
			continue;
		}

		int observedSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", observedSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, observedSquad, squad, pInfo->IsObserver()))
		{
			continue;
		}

		const bool isHuman = EmpiresIsHuman(pPlayer);
		const bool alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pInfo->IsConnected(), pInfo->IsObserver(), pInfo->IsDead(),
			pInfo->GetHealth(), EmpiresPlayerLifeStateDead(pPlayer));
		if (isHuman)
		{
			humanInSquad = true;
			if (!alive)
				continue;
			humanAliveInSquad = true;
		}
		else
		{
			CBot* pOtherBot = CBots::getBotPointer(pPlayer);
			if (pOtherBot == nullptr || !alive)
				continue;
		}

		int observedPosition = -1;
		const bool posKnown = readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", observedPosition);
		int classId = -1;
		bool classDesired = false, classDesiredKnown = false;
		const char* classProp = nullptr;
		if (!isHuman)
			(void)readEmpiresClass(pPlayer, classId, classDesired, classDesiredKnown, classProp);

		const int userId = engine->GetPlayerUserId(pPlayer);
		RCBotEmpiresLeadActuation::SquadLeaderCandidate cand;
		cand.userId = userId > 0 ? userId : index;
		cand.entIndex = index;
		cand.position = posKnown ? observedPosition : -1;
		cand.positionKnown = posKnown;
		cand.connected = true;
		cand.alive = alive;
		cand.human = isHuman;
		cand.classId = classId;
		candidates.push_back(cand);
	}

	if (humanInSquad && !humanAliveInSquad)
		return -1;
	return RCBotEmpiresLeadActuation::SelectPreferredSquadLeader(candidates);
}

bool EmpiresChatReviveBlocksHumanLeadHandoff(int team, int squad, float now);

void CBotEmpires::tickEmpiresSquadLeadershipPolicy()
{
	using namespace RCBotEmpiresLeadActuation;

	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV())
		return;

	if (g_empiresLeadActuationActive)
	{
		const float elapsed = gpGlobals->curtime - g_empiresLeadActuationSubmitTime;
		if (elapsed > 6.0f || elapsed < -0.1f)
		{
			g_empiresLeadActuationActive = false;
			g_empiresLeadActuationLastResult = LeadActuationStatus::FAILED;
		}
	}

	// If we initiated a lead handoff (and vacancy-revive doesn't own the actuation slot), poll it.
	if (m_squad.leadPolicyPending)
	{
		if (g_vacancyTransaction.active)
		{
			m_squad.leadPolicyPending = false;
		}
		else
		{
			const LeadActuationStatus st = pollEmpiresSquadLeadActuation();
			if (st != LeadActuationStatus::REQUESTED)
				m_squad.leadPolicyPending = false;
		}
	}

	const float now = gpGlobals->curtime;
	if (now < m_squad.leadPolicyNext)
		return;
	m_squad.leadPolicyNext = now + 2.0f;

	if (g_vacancyTransaction.active || g_empiresLeadActuationActive)
		return;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0 ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) || position != 0)
		return;

	// Do not hand lead back to a dead human while an Engineer-Bot was temporarily promoted
	// to fire their requested squad-chat Revive.
	if (EmpiresChatReviveBlocksHumanLeadHandoff(team, squad, now))
		return;

	std::vector<SquadLeaderCandidate> members;
	for (int index = 1; index <= gpGlobals->maxClients; ++index)
	{
		edict_t* pPlayer = engine->PEntityOfEntIndex(index);
		IPlayerInfo* pInfo = pPlayer != nullptr && !pPlayer->IsFree() ?
			playerinfomanager->GetPlayerInfo(pPlayer) : nullptr;
		if (pInfo == nullptr)
			continue;
		int mSquad = -1;
		if (!readEmpiresEntityIntProperty(pPlayer, "m_iSquad", mSquad) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pInfo->IsConnected(), pInfo->IsHLTV(),
				pInfo->GetTeamIndex(), team, mSquad, squad, pInfo->IsObserver()))
			continue;
		const bool isHuman = EmpiresIsHuman(pPlayer);
		if (!isHuman)
		{
			CBot* otherBot = CBots::getBotPointer(pPlayer);
			if (otherBot == nullptr)
				continue;
			const CBotEmpires* otherEmp = static_cast<const CBotEmpires*>(otherBot);
			// Playtest 10.12.: Never promote a seated/entering bot commander to Squad Lead.
			if (otherEmp->m_commanderEntry.stage != 0 || otherEmp->m_commanderBuild.stage != 0 ||
				otherEmp->commanderVehicleEntryActive())
				continue;
		}
		int mPos = -1;
		const bool posKnown = readEmpiresEntityIntProperty(pPlayer, "m_iSquadPosition", mPos);
		int classId = -1;
		bool classDesired = false, classDesiredKnown = false;
		const char* classProp = nullptr;
		if (!isHuman)
			(void)readEmpiresClass(pPlayer, classId, classDesired, classDesiredKnown, classProp);

		SquadLeaderCandidate c;
		c.userId = engine->GetPlayerUserId(pPlayer);
		c.entIndex = index;
		c.position = posKnown ? mPos : -1;
		c.positionKnown = posKnown;
		c.connected = true;
		c.alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pInfo->IsConnected(), pInfo->IsObserver(), pInfo->IsDead(),
			pInfo->GetHealth(), EmpiresPlayerLifeStateDead(pPlayer));
		c.human = isHuman;
		c.classId = classId;
		members.push_back(c);
	}

	int issuerUid = -1;
	int targetUid = -1;
	const char* reason = "none";
	if (!ShouldHandOffSquadLead(members, issuerUid, targetUid, &reason))
		return;
	if (!rcbot_bots_form_squads.GetBool() && !EmpiresIsHumanUserId(targetUid))
		return;
	if (issuerUid != engine->GetPlayerUserId(m_pEdict))
		return;

	if (requestEmpiresSquadLeadActuation(issuerUid, targetUid))
	{
		m_squad.leadPolicyPending = true;
		RCBOT_DIAG("[RCBOT2] squad-lead-handoff reason=%s team=%d squad=%d from=%d to=%d\n",
			reason, team, squad, issuerUid, targetUid);
	}
}

bool CBotEmpires::isFollowingHumanSquadLeader() const
{
	if (!rcbot_empires_follow_human_squadleader.GetBool() || !rcbot_bots_form_squads.GetBool() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return false;

	if (hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor())
		return false;

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;

	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	if (leaderUserId <= 0 || !EmpiresIsHumanUserId(leaderUserId))
		return false;

	edict_t* leader = CBotGlobals::playerByUserId(leaderUserId);
	IPlayerInfo* leaderInfo = leader != nullptr && !leader->IsFree() ?
		playerinfomanager->GetPlayerInfo(leader) : nullptr;
	if (leaderInfo == nullptr || !leaderInfo->IsConnected() || leaderInfo->IsObserver() ||
		leaderInfo->GetTeamIndex() != team)
		return false;

	const bool leaderAlive = !leaderInfo->IsDead() && leaderInfo->GetHealth() > 0 &&
		!EmpiresPlayerLifeStateDead(leader);
	bool commanderFlag = false;
	bool leaderInCv = CEmpiresMod::readCommanderFlag(leader, commanderFlag) && commanderFlag;
	if (!leaderInCv)
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(this, leader);
		if (vehIdx > 0 && vehIdx < gpGlobals->maxEntities)
		{
			edict_t* veh = engine->PEntityOfEntIndex(vehIdx);
			const char* vcls = veh != nullptr && !veh->IsFree() ? veh->GetClassName() : nullptr;
			if (vcls != nullptr && (std::strcmp(vcls, "emp_nf_commander") == 0 ||
				std::strcmp(vcls, "emp_imp_commander") == 0))
				leaderInCv = true;
		}
	}

	return RCBotEmpiresLeadActuation::ShouldFollowHumanSquadLeader(
		true, true, true, leaderAlive, leaderInCv, false);
}

bool CBotEmpires::handleEmpiresFollowHumanSquadLeader(const bool regroupOnly)
{
	if (!isFollowingHumanSquadLeader() || !isAlive() || m_pSchedules == nullptr ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ||
		commanderDutyBlocksSideTasks() || m_buildAssign.stage > 0 ||
		EmpiresIsEngibot(m_pEdict))
		return false;

	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;

	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;

	const int leaderEnt = engine->IndexOfEdict(leader);
	const EmpiresPriority::GuardTargetKind followKind = classifyEmpiresGuardTarget(leaderEnt);
	const EmpiresPriority::GuardLeashProfile followProfile =
		EmpiresPriority::LeashProfileForGuardTarget(followKind);
	const Vector leaderOrigin = CBotGlobals::entityOrigin(leader);
	const Vector origin = getOrigin();
	const float distToLeader = (leaderOrigin - origin).Length2D();
	// Wave 4: tight follow trigger (240 HU for human on foot, 400 HU in vehicle).
	// In early regroup mode (before unrelated side detours), take over as soon as separated
	// beyond the follow trigger so bots stay closely beside the human squadleader.
	if (regroupOnly && distToLeader <= followProfile.followTriggerDist)
		return false;

	const Vector desiredSpot = computeEmpiresGuardFollowSpot(leader, followKind);
	const float now = gpGlobals->curtime;
	const float distToSpot = (desiredSpot - origin).Length2D();
	const bool tooCloseToHuman = distToLeader < followProfile.personalSpaceMinDist;
	const bool needMove = distToLeader > followProfile.followTriggerDist ||
		distToSpot > (followKind == EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY ? 140.0f : 220.0f) ||
		tooCloseToHuman;
	if (needMove)
	{
		if (m_squad.humanFollowNextNav > now + 30.0f)
			m_squad.humanFollowNextNav = 0.0f;
		const bool idle = m_pSchedules->isEmpty() && !hasActiveNavigationIntent();
		if (now >= m_squad.humanFollowNextNav &&
			(idle || (desiredSpot - m_squad.humanFollowGoal).Length2D() > followProfile.repathDist))
		{
			m_squad.humanFollowNextNav = now + (followKind == EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY ? 0.8f : 1.2f);
			m_squad.humanFollowGoal = desiredSpot;
			cancelNavigationAttempt("follow-human-sl");
			m_pSchedules->freeMemory();
			if (RCBotNavMesh::IsLoaded())
			{
				if (!requestNavigation(desiredSpot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
					return false;
			}
			else
			{
				m_pSchedules->addFront(new CBotGotoOriginSched(desiredSpot));
			}
		}
		return !m_pSchedules->isEmpty() || hasActiveNavigationIntent();
	}

	// Within offset formation of the human squadleader: Engineers repair/build structures right beside the human.
	if (!regroupOnly && isEmpiresEngineerClass() && now >= m_squad.humanFollowNextNav)
	{
		m_squad.humanFollowNextNav = now + 2.0f;
		edict_t* bestBld = nullptr;
		float bestDist = followProfile.combatLeashRadius + 60.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			const bool isBld = std::strncmp(cls, "emp_building", 12) == 0 &&
				std::strstr(cls, "physbox") == nullptr && std::strstr(cls, "panel") == nullptr;
			const bool isMap = EmpiresIsMapBuildableClass(cls);
			const bool isWall = std::strcmp(cls, "emp_eng_walls") == 0;
			const int cTeam = CClassInterface::getTeam(e);
			if ((!isBld && !isWall && !isMap) || (cTeam != team && !(isMap && cTeam == 0)))
				continue;
			int hp = -1, mh = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) ||
				!readEmpiresEntityIntProperty(e, "m_iMaxHealth", mh) || mh <= 0 || hp >= mh ||
				(isMap && hp <= 0))
				continue;
			const float d = EmpiresBuildingDistance2D(e, leaderOrigin);
			if (d < bestDist)
			{
				bestDist = d;
				bestBld = e;
			}
		}
		if (bestBld != nullptr && requestEmpiresBuildAssignment(bestBld))
			return true;
	}
	return !regroupOnly;
}

// =========================================================================
// Wave 6-9: Human chat commands (!sl, revive, ammo, vehicle handover),
// comm-kick vote following, pure-bot squad cohesion, and squad powers.
// =========================================================================
namespace
{
struct QueuedHumanSlRequest
{
	int team = 0;
	int humanUserId = 0;
	float expiresAt = 0.0f;
};
struct QueuedHumanReviveRequest
{
	int team = 0;
	int humanUserId = 0;
	int squad = 0;
	float expiresAt = 0.0f;
	bool repliedNeedPts = false;
	bool viaSaySquadCmd = false;
	int lastRepliedNeed = -1;
	int lastRepliedDead = -1;
	bool restorePending = false;
	int restoreToUserId = 0;
	int promotedEngUserId = 0;
	float reviveFiredAt = 0.0f;
	float lastPromoteAt = 0.0f;
};
EmpiresHumanFeel::ChatDispatchDebouncer s_humanChatDebouncer;
EmpiresHumanFeel::CommanderKickVoteTracker s_commVote[4];
std::uint64_t s_botLastCommVoteToken[RCBOT_MAXPLAYERS] = {};
int s_commVoteSyncTick[4] = { -1, -1, -1, -1 };
int s_commVoteSyncedCommander[4] = { 0, 0, 0, 0 };
QueuedHumanSlRequest s_queuedSlRequests[8];
QueuedHumanReviveRequest s_queuedReviveRequests[8];
float s_botNextSquadPowerAt[RCBOT_MAXPLAYERS] = {};
float s_botSquadPowerCooldownUntil[RCBOT_MAXPLAYERS] = {};
float s_botFollowNextNavAt[RCBOT_MAXPLAYERS] = {};
Vector s_botFollowLastGoal[RCBOT_MAXPLAYERS] = {};

void ResetEmpiresSquadChatAndFollowStatics()
{
	s_humanChatDebouncer.reset();
	for (auto& r : s_queuedSlRequests)
		r = QueuedHumanSlRequest{};
	for (auto& r : s_queuedReviveRequests)
		r = QueuedHumanReviveRequest{};
	for (int t = 0; t < 4; ++t)
	{
		s_commVote[t].reset();
		s_commVoteSyncTick[t] = -1;
		s_commVoteSyncedCommander[t] = 0;
	}
	for (int i = 0; i < RCBOT_MAXPLAYERS; ++i)
	{
		s_botLastCommVoteToken[i] = 0;
		s_botNextSquadPowerAt[i] = 0.0f;
		s_botSquadPowerCooldownUntil[i] = 0.0f;
		s_botFollowNextNavAt[i] = 0.0f;
		s_botFollowLastGoal[i] = Vector(0.0f, 0.0f, 0.0f);
	}
}

std::string trimLowerChat(const char* raw)
{
	return EmpiresHumanFeel::NormalizeChatCommand(raw);
}
} // namespace

void EmpiresSquadTimersLevelReset()
{
	ResetEmpiresSquadChatAndFollowStatics();
}

bool EmpiresChatReviveBlocksHumanLeadHandoff(const int team, const int squad, const float now)
{
	for (int ri = 0; ri < 8; ++ri)
	{
		if (s_queuedReviveRequests[ri].expiresAt > now &&
			s_queuedReviveRequests[ri].team == team &&
			s_queuedReviveRequests[ri].squad == squad &&
			(s_queuedReviveRequests[ri].promotedEngUserId > 0 || s_queuedReviveRequests[ri].restorePending))
			return true;
	}
	return false;
}

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
bool EmpiresDispatchServerClientCommand(edict_t* player, const char* cmdLine);

namespace
{
int FindActiveTeamCommanderUserId(const int team)
{
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr)
		return 0;
	const char* wantCv = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	int cvEntIdx = -1;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
		{
			if (std::strcmp(sv.className, wantCv) == 0 && sv.edict != nullptr && !sv.edict->IsFree())
			{
				cvEntIdx = engine->IndexOfEdict(sv.edict);
				break;
			}
		}
	}
	else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
			std::strcmp(e->GetClassName(), wantCv) == 0)
		{
			cvEntIdx = i;
			break;
		}
	}
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		if (p == nullptr || p->IsFree())
			continue;
		IPlayerInfo* pi = playerinfomanager->GetPlayerInfo(p);
		if (pi == nullptr || !pi->IsConnected() || pi->IsHLTV() || pi->GetTeamIndex() != team)
			continue;
		bool isCmd = false;
		if (CEmpiresMod::readCommanderFlag(p, isCmd) && isCmd)
			return engine->GetPlayerUserId(p);
		if (cvEntIdx > 0 && EmpiresVehiclePlayerVehicle(nullptr, p) == cvEntIdx)
			return engine->GetPlayerUserId(p);
	}
	return 0;
}

int SyncCommKickVoteCommander(const int team, const float now, const bool forceLive)
{
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return 0;
	const int tick = gpGlobals != nullptr ? gpGlobals->tickcount : -1;
	if (!forceLive && tick >= 0 && s_commVoteSyncTick[team] == tick)
		return s_commVoteSyncedCommander[team];
	const int activeCommanderUid = FindActiveTeamCommanderUserId(team);
	const int prevCommanderUid = s_commVote[team].commanderUserId;
	if (s_commVote[team].syncCommander(activeCommanderUid, now))
	{
		RCBOT_DIAG("[RCBOT2] comm-vote-epoch-reset team=%d prev_cmd=%d new_cmd=%d seat_epoch=%llu\n",
			team, prevCommanderUid, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch));
		if (activeCommanderUid > 0 && activeCommanderUid != prevCommanderUid)
			EmpiresTriggerEngineerQuotaNow(team);
	}
	s_commVoteSyncTick[team] = tick;
	s_commVoteSyncedCommander[team] = activeCommanderUid;
	return activeCommanderUid;
}
} // namespace

void EmpiresHandleHumanChatCommand(edict_t* speaker, const char* text, const bool teamOnly, const bool fromSaySquadCmd)
{
	if (speaker == nullptr || speaker->IsFree() || text == nullptr ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(speaker);
	if (info == nullptr || !info->IsConnected() || !EmpiresIsHuman(speaker))
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const int userId = engine->GetPlayerUserId(speaker);
	const float now = gpGlobals->curtime;
	bool isSquadChat = false;
	bool isSquadReviveCmd = false;
	(void)RCBotEmpiresVacancyRevive::ParseSquadChatReviveTrigger(
		fromSaySquadCmd, teamOnly, text, isSquadChat, isSquadReviveCmd);
	std::string cmd = trimLowerChat(text);
	if (isSquadChat && !fromSaySquadCmd && !cmd.empty() && cmd[0] == ';')
		cmd = trimLowerChat(cmd.c_str() + 1);
	if (cmd.empty())
		return;
	// Debounce duplicate same-tick / forwarding-plugin dispatches (e.g. SquadControl
	// forwarding say_team ;revive -> say_squad revive in the same tick).
	const std::string dedupeKey = isSquadChat ? (std::string("squad:") + cmd) : cmd;
	if (!s_humanChatDebouncer.shouldAccept(userId, dedupeKey.c_str(), gpGlobals->tickcount, now))
		return;

	// 1. Vehicle handover chat command (works in ANY non-CV vehicle).
	if (rcbot_empires_vehicle_human_handover.GetBool() &&
		EmpiresHumanFeel::IsVehicleHandoverChatCommand(cmd.c_str()))
	{
		const int vehIdx = EmpiresVehiclePlayerVehicle(nullptr, speaker);
		if (vehIdx > 0)
		{
			EmpiresRequestVehicleHandover(vehIdx, userId, now);
			RCBOT_DIAG("[RCBOT2] human-chat vehicle-handover userid=%d veh=%d text=%s\n",
				userId, vehIdx, cmd.c_str());
		}
		return;
	}

	// 2. !sl / /sl — queue immediate squad leader handoff to this human.
	if (cmd == "!sl" || cmd == "/sl" || cmd == "sl")
	{
		int slot = 0;
		for (int i = 0; i < 8; ++i)
		{
			if (s_queuedSlRequests[i].expiresAt <= now ||
				(s_queuedSlRequests[i].team == team && s_queuedSlRequests[i].humanUserId == userId))
			{
				slot = i;
				break;
			}
		}
		s_queuedSlRequests[slot] = { team, userId, now + 8.0f };
		RCBOT_DIAG("[RCBOT2] human-chat sl-request userid=%d team=%d\n", userId, team);
		return;
	}

	// 3. revive / !revive — ONLY in squad chat (SquadControl Plus: `say_squad` or `say_team ;...`).
	if (rcbot_empires_chat_revive.GetBool() && isSquadReviveCmd)
	{
		int slot = -1;
		for (int i = 0; i < 8; ++i)
		{
			if (s_queuedReviveRequests[i].expiresAt > now &&
				s_queuedReviveRequests[i].team == team &&
				s_queuedReviveRequests[i].humanUserId == userId)
			{
				slot = i;
				break;
			}
		}
		if (slot >= 0)
		{
			s_queuedReviveRequests[slot].expiresAt = now + 20.0f;
			s_queuedReviveRequests[slot].viaSaySquadCmd = fromSaySquadCmd;
		}
		else
		{
			slot = 0;
			for (int i = 0; i < 8; ++i)
			{
				if (s_queuedReviveRequests[i].expiresAt <= now)
				{
					slot = i;
					break;
				}
			}
			QueuedHumanReviveRequest fresh;
			fresh.team = team;
			fresh.humanUserId = userId;
			fresh.squad = 0;
			fresh.expiresAt = now + 20.0f;
			fresh.viaSaySquadCmd = fromSaySquadCmd;
			s_queuedReviveRequests[slot] = fresh;
		}
		RCBOT_DIAG("[RCBOT2] human-chat revive-request userid=%d team=%d channel=%s\n",
			userId, team, fromSaySquadCmd ? "say_squad" : "team-semicolon");
		return;
	}

	// 4. ammo / !ammo / need ammo — trigger infantry ammo request directly (pure state update).
	if (cmd == "ammo" || cmd == "!ammo" || cmd == "/ammo" || cmd == "need ammo" || cmd == "ammo box")
	{
		EmpiresRecordInfantryAmmoCall(speaker);
		RCBOT_DIAG("[RCBOT2] human-chat ammo-request userid=%d team=%d\n", userId, team);
	}
}

void EmpiresRecordHumanCommKickVote(edict_t* voter)
{
	if (!rcbot_empires_vote_follow_humans.GetBool() || voter == nullptr || voter->IsFree() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(voter);
	if (info == nullptr || !info->IsConnected() || info->IsHLTV() || !EmpiresIsHuman(voter))
		return;
	const int team = info->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const float now = gpGlobals->curtime;
	const int uid = engine->GetPlayerUserId(voter);
	const int activeCommanderUid = SyncCommKickVoteCommander(team, now, true);
	if (activeCommanderUid <= 0)
		return;
	int eligibleHumans = 0;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		IPlayerInfo* pi = p != nullptr && !p->IsFree() ? playerinfomanager->GetPlayerInfo(p) : nullptr;
		if (pi != nullptr && pi->IsConnected() && !pi->IsHLTV() && EmpiresIsHuman(p) &&
			pi->GetTeamIndex() == team)
			++eligibleHumans;
	}
	if (s_commVote[team].recordHumanVote(uid, activeCommanderUid, eligibleHumans, now))
	{
		RCBOT_DIAG("[RCBOT2] comm-vote-follow triggered team=%d cmd=%d seat_epoch=%llu human_votes=%d eligible_humans=%d holdoff=90s\n",
			team, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch),
			s_commVote[team].count, eligibleHumans);
	}
}

bool EmpiresIsCommVoteOutHoldoff(int team, float now)
{
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	(void)SyncCommKickVoteCommander(team, now, false);
	return s_commVote[team].isHoldoffActive(now);
}

bool CBotEmpires::isFollowingBotSquadLeader() const
{
	if (!rcbot_empires_bot_squad_cohesion.GetBool() || !rcbot_bots_form_squads.GetBool() ||
		m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient() ||
		engine == nullptr || playerinfomanager == nullptr || gpGlobals == nullptr)
		return false;
	if (hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor())
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	const int myUserId = engine->GetPlayerUserId(m_pEdict);
	if (leaderUserId <= 0 || leaderUserId == myUserId || EmpiresIsHumanUserId(leaderUserId))
		return false;
	edict_t* leader = CBotGlobals::playerByUserId(leaderUserId);
	IPlayerInfo* leaderInfo = leader != nullptr && !leader->IsFree() ?
		playerinfomanager->GetPlayerInfo(leader) : nullptr;
	if (leaderInfo == nullptr || !leaderInfo->IsConnected() || leaderInfo->IsObserver() ||
		leaderInfo->GetTeamIndex() != team)
		return false;
	const bool leaderAlive = !leaderInfo->IsDead() && leaderInfo->GetHealth() > 0 &&
		!EmpiresPlayerLifeStateDead(leader);
	bool commanderFlag = false;
	const bool leaderInCv = CEmpiresMod::readCommanderFlag(leader, commanderFlag) && commanderFlag;
	const bool followerBusy = empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ||
		m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0 ||
		m_buildAssign.stage > 0 || EmpiresIsEngibot(m_pEdict);
	return RCBotEmpiresLeadActuation::ShouldFollowBotSquadLeader(
		true, false, false, true, leaderAlive, leaderInCv, false, false, false, followerBusy);
}

bool CBotEmpires::handleEmpiresFollowBotSquadLeader(const bool regroupOnly)
{
	if (!isFollowingBotSquadLeader() || !isAlive() || m_pSchedules == nullptr)
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;
	const Vector leaderOrigin = CBotGlobals::entityOrigin(leader);
	// Skip following if leader is an Engineer building near own CV and we are not an Engineer.
	if (!isEmpiresEngineerClass())
	{
		CBot* leaderBot = CBots::getBotPointer(leader);
		if (leaderBot != nullptr)
		{
			const char* cvCls = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), cvCls) == 0)
				{
					if ((leaderOrigin - CBotGlobals::entityOrigin(e)).Length2D() < 2500.0f &&
						static_cast<CBotEmpires*>(leaderBot)->m_buildAssign.stage > 0)
						return false;
					break;
				}
			}
		}
	}
	const Vector origin = getOrigin();
	const float distToLeader = (leaderOrigin - origin).Length2D();
	if (regroupOnly && distToLeader <= 520.0f)
		return false;
	// Bounded offset 160-300 HU around leader: when squad doctrine is enabled, stagger Breachers
	// abreast/forward-flank and Overwatch 200-300 HU rear-flank to prevent stacking on the same point.
	const int entIdx = engine->IndexOfEdict(m_pEdict);
	Vector desiredSpot;
	const EmpiresSquadDoctrine::InfantryDoctrineProfile followDoc = getEmpiresInfantryDoctrine();
	if (followDoc.role != EmpiresSquadDoctrine::InfantryRole::NEUTRAL)
	{
		Vector leaderFwd(1.0f, 0.0f, 0.0f);
		IPlayerInfo* lInfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(leader) : nullptr;
		if (lInfo != nullptr)
			AngleVectors(lInfo->GetAbsAngles(), &leaderFwd, nullptr, nullptr);
		float offX = 0.0f, offY = 0.0f;
		EmpiresSquadDoctrine::ComputeSquadFollowOffset(followDoc, leaderFwd.x, leaderFwd.y, offX, offY);
		desiredSpot = leaderOrigin + Vector(offX, offY, 0.0f);
	}
	else
	{
		const float angle = static_cast<float>((entIdx % 6) * 60) * 0.01745329f;
		const float radius = 180.0f + static_cast<float>((entIdx % 3) * 45);
		desiredSpot = leaderOrigin + Vector(std::cos(angle) * radius, std::sin(angle) * radius, 0.0f);
	}
	const float now = gpGlobals->curtime;
	if (entIdx <= 0 || entIdx >= RCBOT_MAXPLAYERS)
		return false;
	if (distToLeader > 340.0f || (desiredSpot - origin).Length2D() > 200.0f)
	{
		// Defensive mapchange / curtime rollback guard (TODO 51): never leave a bot frozen
		// behind a stale future timestamp from a previous map.
		if (s_botFollowNextNavAt[entIdx] > now + 30.0f)
			s_botFollowNextNavAt[entIdx] = 0.0f;
		const bool idle = m_pSchedules->isEmpty() && !hasActiveNavigationIntent();
		if (now >= s_botFollowNextNavAt[entIdx] &&
			(idle || (desiredSpot - s_botFollowLastGoal[entIdx]).Length2D() > 260.0f))
		{
			s_botFollowNextNavAt[entIdx] = now + 1.5f;
			s_botFollowLastGoal[entIdx] = desiredSpot;
			cancelNavigationAttempt("follow-bot-sl");
			m_pSchedules->freeMemory();
			if (RCBotNavMesh::IsLoaded())
			{
				// On narrow bridges/ramps (e.g. emp_rainbowroad_b4), a radial offset can fall off
				// the walkable mesh; fall back to the leader's own position before giving up.
				if (!requestNavigation(desiredSpot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0) &&
					!requestNavigation(leaderOrigin, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
				{
					return false;
				}
			}
			else
			{
				m_pSchedules->addFront(new CBotGotoOriginSched(desiredSpot));
			}
		}
		// Never block lower-priority tasks (goal-roam, build, repair) when no follow route is active.
		return !m_pSchedules->isEmpty() || hasActiveNavigationIntent();
	}
	return false;
}

void CBotEmpires::tickEmpiresBotSquadLeaderPowers()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV() || engine == nullptr || helpers == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr)
		return;
	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	const int entIdx = engine->IndexOfEdict(m_pEdict);
	if (entIdx <= 0 || entIdx >= RCBOT_MAXPLAYERS)
		return;
	const float now = gpGlobals->curtime;

	// 1. Follow human comm-kick vote (bound to current Commander seat epoch; 0x64c530).
	const int activeCommanderUid = SyncCommKickVoteCommander(team, now, false);
	if (rcbot_empires_vote_follow_humans.GetBool() &&
		!EmpiresIsHuman(m_pEdict) &&
		s_commVote[team].shouldBotFollowVote(s_botLastCommVoteToken[entIdx], activeCommanderUid, now))
	{
		helpers->ClientCommand(m_pEdict, "emp_kick_commander\n");
		RCBOT_DIAG("[RCBOT2] comm-vote-follow bot-voted userid=%d team=%d cmd=%d seat_epoch=%llu\n",
			engine->GetPlayerUserId(m_pEdict), team, activeCommanderUid,
			static_cast<unsigned long long>(s_commVote[team].seatEpoch));
	}

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return;
	(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);

	// 2. Process queued human !sl request immediately if we are the bot squad leader.
	if (position == 0)
	{
		for (int i = 0; i < 8; ++i)
		{
			QueuedHumanSlRequest& req = s_queuedSlRequests[i];
			if (req.expiresAt <= now || req.team != team)
				continue;
			edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
			int humanSquad = 0;
			if (human == nullptr || human->IsFree() ||
				!readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) || humanSquad != squad)
				continue;
			char cmd[64] = {};
			snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(human));
			helpers->ClientCommand(m_pEdict, cmd);
			RCBOT_DIAG("[RCBOT2] human-chat sl-handoff from=%d to=%d squad=%d\n",
				engine->GetPlayerUserId(m_pEdict), req.humanUserId, squad);
			req.expiresAt = 0.0f;
			return;
		}
	}

	if (!isAlive())
		return;

	// 3. Process queued human squad-chat `revive` request if we are a living Engineer in that squad.
	if (rcbot_empires_chat_revive.GetBool() && isEmpiresEngineerClass())
	{
		const int myUid = engine->GetPlayerUserId(m_pEdict);
		for (int i = 0; i < 8; ++i)
		{
			QueuedHumanReviveRequest& req = s_queuedReviveRequests[i];
			if (req.expiresAt <= now || req.team != team)
				continue;

			if (req.restorePending)
			{
				if (req.squad != squad || req.promotedEngUserId != myUid)
					continue;
				if (!RCBotEmpiresVacancyRevive::RestoreGateOpen(now, req.reviveFiredAt))
					continue;
				if (position == 0 && req.restoreToUserId > 0)
				{
					edict_t* restoreTarget = CBotGlobals::playerByUserId(req.restoreToUserId);
					int rSq = 0;
					if (restoreTarget != nullptr && !restoreTarget->IsFree() &&
						readEmpiresEntityIntProperty(restoreTarget, "m_iSquad", rSq) && rSq == squad)
					{
						char cmd[64] = {};
						snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(restoreTarget));
						helpers->ClientCommand(m_pEdict, cmd);
						RCBOT_DIAG("[RCBOT2] human-chat revive-restore from=%d to=%d squad=%d\n",
							myUid, req.restoreToUserId, squad);
					}
				}
				req = QueuedHumanReviveRequest();
				continue;
			}

			edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
			IPlayerInfo* humanInfo = human != nullptr && !human->IsFree() ?
				playerinfomanager->GetPlayerInfo(human) : nullptr;
			int humanSquad = 0;
			const bool humanConnected = humanInfo != nullptr && humanInfo->IsConnected() &&
				!humanInfo->IsHLTV() && humanInfo->GetTeamIndex() == team;
			const bool humanSameSquad = humanConnected &&
				readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) &&
				RCBotEmpiresVacancyRevive::IsReadableSquadMember(
					humanInfo->IsConnected(), humanInfo->IsHLTV(),
					humanInfo->GetTeamIndex(), team, humanSquad, squad, humanInfo->IsObserver());
			if (!humanConnected)
			{
				req = QueuedHumanReviveRequest();
				continue;
			}
			if (!humanSameSquad)
				continue;
			req.squad = squad;

			int driverEngUid = -1;
			bool driverIsLeader = false;
			int actualPos0LeaderUid = -1;
			bool actualPos0LeaderIsHuman = false;
			bool actualPos0LeaderAlive = false;
			int deadCount = 0;
			int sqPts = -1;
			bool ptsKnown = false;
			for (int piIdx = 1; piIdx <= gpGlobals->maxClients; ++piIdx)
			{
				edict_t* m = engine->PEntityOfEntIndex(piIdx);
				IPlayerInfo* mi = m != nullptr && !m->IsFree() ? playerinfomanager->GetPlayerInfo(m) : nullptr;
				if (mi == nullptr)
					continue;
				int mSq = 0;
				if (!readEmpiresEntityIntProperty(m, "m_iSquad", mSq) ||
					!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
						mi->IsConnected(), mi->IsHLTV(),
						mi->GetTeamIndex(), team, mSq, squad, mi->IsObserver()))
					continue;
				const bool mAlive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
					mi->IsConnected(), mi->IsObserver(), mi->IsDead(),
					mi->GetHealth(), EmpiresPlayerLifeStateDead(m));
				int mPos = -1;
				if (readEmpiresEntityIntProperty(m, "m_iSquadPosition", mPos) && mPos == 0)
				{
					actualPos0LeaderUid = engine->GetPlayerUserId(m);
					actualPos0LeaderIsHuman = EmpiresIsHuman(m);
					actualPos0LeaderAlive = mAlive;
				}
				int mPts = -1;
				if (!ptsKnown && readEmpiresEntityIntProperty(m, "m_iEmpSquadXP", mPts) && mPts >= 0)
				{
					sqPts = mPts;
					ptsKnown = true;
				}
				if (!mAlive)
				{
					++deadCount;
					continue;
				}
				if (EmpiresIsHuman(m))
					continue;
				CBot* mb = CBots::getBotPointer(m);
				if (mb == nullptr)
					continue;
				int clsId = -1;
				bool d1 = false, d2 = false;
				const char* pName = nullptr;
				if (!readEmpiresClass(m, clsId, d1, d2, pName) || clsId != EMP_CLASS_ENGINEER)
					continue;
				const int mUid = engine->GetPlayerUserId(m);
				const bool mLead = (mPos == 0);
				if (driverEngUid < 0 || (mLead && !driverIsLeader) || (mLead == driverIsLeader && mUid < driverEngUid))
				{
					driverEngUid = mUid;
					driverIsLeader = mLead;
				}
			}
			if (driverEngUid != myUid)
				continue;

			const int leaderUid = actualPos0LeaderUid;
			RCBotEmpiresVacancyRevive::ChatReviveInput cin;
			cin.requesterConnected = humanConnected;
			cin.requesterSameSquad = humanSameSquad;
			cin.requesterAlive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
				humanInfo->IsConnected(), humanInfo->IsObserver(), humanInfo->IsDead(),
				humanInfo->GetHealth(), EmpiresPlayerLifeStateDead(human));
			cin.deadSquadCount = deadCount;
			cin.pointsKnown = ptsKnown;
			cin.squadPoints = sqPts;
			cin.hasLivingEngineer = true;
			cin.engineerIsLeader = (position == 0);
			cin.leaderExists = (leaderUid > 0);
			cin.leaderIsHuman = actualPos0LeaderIsHuman;
			cin.leaderAlive = actualPos0LeaderAlive;
			cin.requesterUserId = req.humanUserId;
			cin.leaderUserId = leaderUid;
			const RCBotEmpiresVacancyRevive::ChatReviveDecision dec =
				RCBotEmpiresVacancyRevive::EvaluateChatRevive(cin);

			if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_ALIVE ||
				dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_INVALID ||
				dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::BLOCKED_HUMAN_LEADER)
			{
				RCBOT_DIAG("[RCBOT2] human-chat revive-drop userid=%d squad=%d reason=%s\n",
					req.humanUserId, squad,
					dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::DROP_ALIVE ? "alive" :
					(dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::BLOCKED_HUMAN_LEADER ? "human-leader-active" : "invalid"));
				req = QueuedHumanReviveRequest();
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::FIRE_NOW)
			{
				helpers->ClientCommand(m_pEdict, "emp_menu_command 48 1\n");
				RCBOT_DIAG("[RCBOT2] human-chat revive-fired userid=%d squad=%d pts=%d cost=%d dead=%d restore=%d\n",
					myUid, squad, sqPts, dec.requiredCost, dec.deadCount, req.restoreToUserId);
				s_botSquadPowerCooldownUntil[entIdx] = now + 32.0f;
				if (req.restoreToUserId > 0)
				{
					req.restorePending = true;
					req.promotedEngUserId = myUid;
					req.reviveFiredAt = now;
					req.expiresAt = now + 8.0f;
				}
				else
				{
					req = QueuedHumanReviveRequest();
				}
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::PROMOTE_ENGINEER)
			{
				edict_t* leaderEdict = CBotGlobals::playerByUserId(leaderUid);
				if (leaderEdict != nullptr && !leaderEdict->IsFree() && !g_empiresLeadActuationActive)
				{
					const bool leaderIsHuman = EmpiresIsHuman(leaderEdict);
					req.promotedEngUserId = myUid;
					if (leaderIsHuman)
						req.restoreToUserId = leaderUid;
					if (now >= req.lastPromoteAt + 1.5f)
					{
						req.lastPromoteAt = now;
						if (leaderIsHuman)
						{
							char cmd[64] = {};
							snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(m_pEdict));
							if (EmpiresDispatchServerClientCommand(leaderEdict, cmd))
							{
								RCBOT_DIAG("[RCBOT2] human-chat revive-promote-human from=%d to=%d squad=%d pts=%d cost=%d dead=%d\n",
									leaderUid, myUid, squad, sqPts, dec.requiredCost, dec.deadCount);
							}
						}
						else
						{
							(void)requestEmpiresSquadLeadActuation(leaderUid, myUid);
							RCBOT_DIAG("[RCBOT2] human-chat revive-promote-bot from=%d to=%d squad=%d pts=%d cost=%d dead=%d\n",
								leaderUid, myUid, squad, sqPts, dec.requiredCost, dec.deadCount);
						}
					}
				}
			}
			else if (dec.action == RCBotEmpiresVacancyRevive::ChatReviveAction::WAIT_POINTS)
			{
				if (!req.repliedNeedPts || req.lastRepliedNeed != dec.requiredCost ||
					req.lastRepliedDead != dec.deadCount)
				{
					req.repliedNeedPts = true;
					req.lastRepliedNeed = dec.requiredCost;
					req.lastRepliedDead = dec.deadCount;
					char msg[96] = {};
					if (req.viaSaySquadCmd)
						snprintf(msg, sizeof(msg), "say_squad Revive: %d/%d points, %d dead\n",
							ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
					else
						snprintf(msg, sizeof(msg), "say_team ;Revive: %d/%d points, %d dead\n",
							ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
					helpers->ClientCommand(m_pEdict, msg);
					RCBOT_DIAG("[RCBOT2] human-chat revive-wait userid=%d squad=%d pts=%d cost=%d dead=%d\n",
						myUid, squad, ptsKnown ? sqPts : 0, dec.requiredCost, dec.deadCount);
				}
			}
		}
	}

	// 4. Wave 9 autonomous bot Squad Leader powers (2.5 s cadence, 32 s cooldown, 4-pt human reserve).
	if (!rcbot_empires_bot_squad_powers.GetBool() || position != 0 ||
		g_vacancyTransaction.active || EmpiresChatReviveBlocksHumanLeadHandoff(team, squad, now))
		return;
	if (now < s_botNextSquadPowerAt[entIdx] || now < s_botSquadPowerCooldownUntil[entIdx])
		return;
	s_botNextSquadPowerAt[entIdx] = now + 2.5f;

	int sqPts = 0;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iEmpSquadXP", sqPts) || sqPts < 2)
		return;

	bool humanInSquad = false;
	int deadCount = 0;
	int hurtNearby = 0;
	const Vector myOrigin = getOrigin();
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* p = engine->PEntityOfEntIndex(i);
		IPlayerInfo* pi = p != nullptr && !p->IsFree() ? playerinfomanager->GetPlayerInfo(p) : nullptr;
		if (pi == nullptr)
			continue;
		int mSq = -1;
		if (!readEmpiresEntityIntProperty(p, "m_iSquad", mSq) ||
			!RCBotEmpiresVacancyRevive::IsReadableSquadMember(
				pi->IsConnected(), pi->IsHLTV(),
				pi->GetTeamIndex(), team, mSq, squad, pi->IsObserver()))
			continue;
		if (EmpiresIsHuman(p))
			humanInSquad = true;
		const bool alive = RCBotEmpiresVacancyRevive::IsSquadMemberAlive(
			pi->IsConnected(), pi->IsObserver(), pi->IsDead(),
			pi->GetHealth(), EmpiresPlayerLifeStateDead(p));
		if (!alive)
			++deadCount;
		else if (pi->GetHealth() < 75 && (CBotGlobals::entityOrigin(p) - myOrigin).Length2D() <= 900.0f)
			++hurtNearby;
	}
	const int reserve = humanInSquad ? 4 : 0;
	const bool inCombat = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	int classId = m_iDesiredClass;
	bool classDesired = false, classDesiredKnown = false;
	const char* classProp = nullptr;
	(void)readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProp);

	const char* fireCmd = nullptr;
	if (classId == EMP_CLASS_ENGINEER)
	{
		if (deadCount >= 2 && sqPts >= 4)
			fireCmd = "emp_menu_command 48 1\n"; // Revive
		else if (hurtNearby >= 2 && sqPts >= 6 + reserve)
			fireCmd = "emp_menu_command 49 1\n"; // Instant Heal
	}
	else if (classId == EMP_CLASS_RIFLEMAN)
	{
		if (inCombat && sqPts >= 4 + reserve)
			fireCmd = "emp_menu_command 49 1\n"; // Armor
		else if (inCombat && sqPts >= 2 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Charge
	}
	else if (classId == EMP_CLASS_GRENADIER)
	{
		if (inCombat && sqPts >= 4 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Damage
	}
	else if (classId == EMP_CLASS_SCOUT)
	{
		if (sqPts >= 2 + reserve)
			fireCmd = "emp_menu_command 48 1\n"; // Recon
	}
	if (fireCmd != nullptr)
	{
		helpers->ClientCommand(m_pEdict, fireCmd);
		s_botSquadPowerCooldownUntil[entIdx] = now + 32.0f;
		RCBOT_DIAG("[RCBOT2] squad-power fired userid=%d class=%d squad=%d pts=%d cmd=%s",
			engine->GetPlayerUserId(m_pEdict), classId, squad, sqPts, fireCmd);
	}
}

bool CBotEmpires::handleEmpiresSquadGoal()
{
	if (m_pEdict == nullptr ||
		m_pPlayerInfo == nullptr || m_pController == nullptr ||
		m_pSchedules == nullptr || engine == nullptr ||
		playerinfomanager == nullptr || gpGlobals == nullptr ||
		!m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsObserver() || m_pPlayerInfo->IsDead() ||
		m_pPlayerInfo->GetHealth() <= 0 || !rcbot_bots_form_squads.GetBool())
	{
		return false;
	}

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;

	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) ||
		squad <= 0)
	{
		return false;
	}

	EmpiresSquadGoalState* pGoal = empSquadGoalState(team, squad);
	if (pGoal == nullptr)
		return false;

	const int currentUserId = engine->GetPlayerUserId(m_pEdict);
	if (currentUserId <= 0)
		return false;

	const int electedLeaderUserId = findEmpiresSquadLeader(team, squad);
	// Wave 2: human-led squad -> follow the human squadleader loosely offset instead of creating
	// a bot-owned random waypoint goal.
	if (electedLeaderUserId > 0 && EmpiresIsHumanUserId(electedLeaderUserId))
	{
		if (pGoal->active)
		{
			if (getRecoveryEpisodeIdentity().IsActive() &&
				getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
				endEmpiresRecoveryEpisode("DOMAIN_INVALID");
			pGoal->active = false;
		}
		return handleEmpiresFollowHumanSquadLeader(false);
	}
	// Wave 9: pure-bot squad follower stays in formation with bot squadleader.
	if (rcbot_empires_bot_squad_cohesion.GetBool() &&
		electedLeaderUserId > 0 && electedLeaderUserId != currentUserId &&
		handleEmpiresFollowBotSquadLeader(false))
	{
		return true;
	}
	if (pGoal->active && electedLeaderUserId < 0)
	{
		if (getRecoveryEpisodeIdentity().IsActive() &&
			getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=cleared reason=human-owner-or-no-live-bot-leader team=%d squad=%d generation=%d",
			team, squad, pGoal->generation);
		pGoal->active = false;
	}

	if (pGoal->active && electedLeaderUserId > 0 &&
		pGoal->leaderUserId != electedLeaderUserId)
	{
		const int previousLeaderUserId = pGoal->leaderUserId;
		pGoal->leaderUserId = electedLeaderUserId;
		++pGoal->generation;
		EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
			"reason=leader-changed;new-leader-from-public-squad-state");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=recovery reason=leader-changed team=%d squad=%d previous_leader_userid=%d new_leader_userid=%d generation=%d source=public-sendprop",
			team, squad, previousLeaderUserId, electedLeaderUserId,
			pGoal->generation);
	}

	const bool currentScheduleIsGoto =
		m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN);
	if (!pGoal->active)
	{
		if (getRecoveryEpisodeIdentity().IsActive() &&
			getRecoveryEpisodeIdentity().domain == RCBotRecovery::Domain::SQUAD)
			endEmpiresRecoveryEpisode("DOMAIN_INVALID");
		if (m_squad.goalTaskIssued)
		{
			if (currentScheduleIsGoto)
			{
				m_pSchedules->freeMemory();
				if (m_pNavigator != nullptr)
					m_pNavigator->clear();
			}
			resetEmpiresSquadGoalState();
		}

		if (electedLeaderUserId <= 0 ||
			countEmpiresSquadBots(team, squad) < 2 ||
			currentUserId != electedLeaderUserId)
		{
			return false;
		}

		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
			return false;

		CWaypoint* pGoalWaypoint = CWaypoints::randomWaypointGoal(-1);
		if (pGoalWaypoint == nullptr)
			return false;

		pGoal->active = true;
		pGoal->team = team;
		pGoal->squad = squad;
		pGoal->leaderUserId = electedLeaderUserId;
		pGoal->waypoint = CWaypoints::getWaypointIndex(pGoalWaypoint);
		pGoal->origin = pGoalWaypoint->getOrigin();
		++pGoal->generation;
		if (pGoal->generation <= 0)
			pGoal->generation = 1;
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=created team=%d squad=%d leader_userid=%d generation=%d waypoint=%d shared=(%.1f %.1f %.1f) members=%d source=public-sendprop",
			team, squad, pGoal->leaderUserId, pGoal->generation,
			pGoal->waypoint, pGoal->origin.x, pGoal->origin.y,
			pGoal->origin.z, countEmpiresSquadBots(team, squad));
	}

	if (!pGoal->active)
		return false;

	const bool localGoalGenerationMatches = m_squad.goalTaskIssued &&
		m_squad.goalGeneration == pGoal->generation;
	if (localGoalGenerationMatches && m_squad.goalReached)
		return true;

	if (m_squad.goalTaskIssued && !localGoalGenerationMatches)
	{
		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
		{
			resetEmpiresSquadGoalState();
			return false;
		}
		if (!m_pSchedules->isEmpty())
			m_pSchedules->freeMemory();
		if (m_pNavigator != nullptr)
			m_pNavigator->clear();
		resetEmpiresSquadGoalState();
	}

	if (m_squad.goalTaskIssued &&
		m_squad.goalGeneration == pGoal->generation)
	{
		if (!m_pSchedules->isEmpty() && !currentScheduleIsGoto)
		{
			resetEmpiresSquadGoalState();
			return false;
		}
		if (!m_pSchedules->isEmpty())
			return true;

		const float targetDistance = distanceFrom(m_squad.goalTarget);
		if (targetDistance <= 96.0f)
		{
			if (currentUserId == pGoal->leaderUserId)
			{
					EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_REACHED",
						nullptr, "role=leader;shared-goal-complete");
					endEmpiresRecoveryEpisode("SUCCESS");
				logger->Log(LogLevel::INFO,
					"Empires gameplay squad-goal=reached role=leader owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f",
					currentUserId, team, squad, pGoal->generation,
					pGoal->waypoint, targetDistance);
				pGoal->active = false;
				resetEmpiresSquadGoalState();
				return false;
			}

				m_squad.goalReached = true;
				EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_REACHED", nullptr,
					"role=follower;holding-shared-goal");
				endEmpiresRecoveryEpisode("SUCCESS");
			logger->Log(LogLevel::INFO,
				"Empires gameplay squad-goal=reached role=follower owner_userid=%d team=%d squad=%d leader_userid=%d generation=%d distance=%.1f holding=1",
				currentUserId, team, squad, pGoal->leaderUserId,
				pGoal->generation, targetDistance);
			return true;
		}

		if (m_squad.goalRecoveryAttempts >= 2)
		{
			// The practical shared goal remains authoritative while its local
			// schedule is being rebuilt. Establish the passive identity before
			// observing the bounded failure so this event and the immediately
			// repeated SQUAD_GOAL_SHARED event share one episode.
			const std::string squadSubject = "team=" + std::to_string(team) +
				";squad=" + std::to_string(squad) + ";waypoint=" +
				std::to_string(pGoal->waypoint);
			m_recovery.squadTeam = team;
			m_recovery.squad = squad;
			m_recovery.squadGeneration = pGoal->generation;
			m_recovery.squadWaypoint = pGoal->waypoint;
			ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::SQUAD,
				squadSubject.c_str(),
				static_cast<std::uint64_t>(pGoal->generation),
				"squad-goal-recovery-failed");
			EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
				"reason=route-empty-too-far;bounded-retries-exhausted");
			EmpiresAnalysis::CorrelateNavigationSignal(this,
				RCBotNavigationExperience::Signal::SQUAD_RECOVERY_FAILED);
			observeEmpiresRecoveryDomainExhausted(
				"squad-recovery-exhausted");
			logger->Log(LogLevel::WARN,
				"Empires gameplay squad-goal=recovery-failed owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f retries=%d",
				currentUserId, team, squad, pGoal->generation,
				pGoal->waypoint, targetDistance,
				m_squad.goalRecoveryAttempts);
			resetEmpiresSquadGoalState();
			return false;
		}

		++m_squad.goalRecoveryAttempts;
		EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_RECOVERY", nullptr,
			"reason=route-empty-too-far;retrying-existing-shared-goal");
		logger->Log(LogLevel::INFO,
			"Empires gameplay squad-goal=recovery owner_userid=%d team=%d squad=%d generation=%d waypoint=%d distance=%.1f retry=%d route=existing-CFindPathTask+CMoveToTask",
			currentUserId, team, squad, pGoal->generation, pGoal->waypoint,
			targetDistance, m_squad.goalRecoveryAttempts);
	}

	const bool canReplaceCurrentSchedule = m_pSchedules->isEmpty() ||
		m_pSchedules->isCurrentSchedule(SCHED_GOTO_ORIGIN);
	if (!canReplaceCurrentSchedule)
		return false;
	if (!m_pSchedules->isEmpty())
		m_pSchedules->freeMemory();
	if (m_pNavigator != nullptr)
		m_pNavigator->clear();

	const Vector offset = position == 1 ? Vector(96.0f, 0.0f, 0.0f) :
		position == 2 ? Vector(-96.0f, 0.0f, 0.0f) :
		position == 3 ? Vector(0.0f, 96.0f, 0.0f) :
		position == 4 ? Vector(0.0f, -96.0f, 0.0f) : vec3_origin;
	const Vector target = pGoal->origin + offset;
	CBotSchedule* pSchedule = new CBotSchedule();
	pSchedule->addTask(new CFindPathTask(pGoal->waypoint, LOOK_WAYPOINT));
	pSchedule->addTask(new CMoveToTask(target));
	pSchedule->addTask(new CBotWaitTask(8.0f));
	pSchedule->setID(SCHED_GOTO_ORIGIN);
	m_pSchedules->addFront(pSchedule);

	m_squad.goalTaskIssued = true;
	m_squad.goalReached = false;
	m_squad.goalGeneration = pGoal->generation;
	m_squad.goalWaypoint = pGoal->waypoint;
	m_squad.goalLeaderUserId = pGoal->leaderUserId;
	m_squad.goalOrigin = pGoal->origin;
	m_squad.goalTarget = target;
	m_recovery.squadTeam = team;
	m_recovery.squad = squad;
	m_recovery.squadGeneration = pGoal->generation;
	m_recovery.squadWaypoint = pGoal->waypoint;
	const std::string squadSubject = "team=" + std::to_string(team) +
		";squad=" + std::to_string(squad) + ";waypoint=" +
		std::to_string(pGoal->waypoint);
	ensureEmpiresRecoveryEpisode(RCBotRecovery::Domain::SQUAD,
		squadSubject.c_str(), static_cast<std::uint64_t>(pGoal->generation),
		"squad-goal-shared");
	const char* role = currentUserId == pGoal->leaderUserId ? "leader" : "follower";
	char detail[512] = {};
	snprintf(detail, sizeof(detail),
		"role=%s;leader_userid=%d;squad=%d;generation=%d;waypoint=%d;shared-goal;spacing=96",
		role, pGoal->leaderUserId, squad, pGoal->generation, pGoal->waypoint);
	EmpiresAnalysis::RecordBotEvent(this, "SQUAD_GOAL_SHARED", nullptr, detail);
	logger->Log(LogLevel::INFO,
		"Empires gameplay squad-goal=started role=%s owner_userid=%d team=%d squad=%d leader_userid=%d generation=%d waypoint=%d shared=(%.1f %.1f %.1f) offset=(%.1f %.1f %.1f) target=(%.1f %.1f %.1f) spacing=96 route=existing-CFindPathTask+CMoveToTask+CBotWaitTask",
		role, currentUserId, team, squad, pGoal->leaderUserId,
		pGoal->generation, pGoal->waypoint, pGoal->origin.x,
		pGoal->origin.y, pGoal->origin.z, offset.x, offset.y, offset.z,
		target.x, target.y, target.z);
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

bool CBotEmpires::readEmpiresClass(const edict_t* pEdict, int& classId,
	bool& classDesired, bool& classDesiredKnown, const char*& propertyName) const
{
	if (rcbot_empires_world_snapshot_cache.GetBool())
		return EmpiresPropCache::ReadPlayerClass(pEdict, classId, classDesired, classDesiredKnown, propertyName);
	classId = -1;
	classDesired = false;
	classDesiredKnown = false;
	propertyName = nullptr;

	edict_t* pCurrentEdict = const_cast<edict_t*>(pEdict);
	if (pCurrentEdict == nullptr || servergamedll == nullptr)
		return false;

	const ServerClass* playerClass = UTIL_FindServerClass("CEmpPlayer");
	if (playerClass == nullptr || playerClass->m_pTable == nullptr)
		return false;

	// The property name is selected from the current public CEmpPlayer
	// SendTable. No binary offset or historical layout value is used.
	constexpr const char* propertyCandidates[] = { "m_iEmpClass", "m_iClass" };
	bool classReadable = false;
	for (const char* candidate : propertyCandidates)
	{
		SendProp* prop = UTIL_FindSendProp(playerClass->m_pTable, candidate);
		if (prop == nullptr || prop->GetType() != DPT_Int || prop->GetNumElements() != 1)
			continue;

		unsigned offset = 0;
		if (!UTIL_FindSendPropInfo(playerClass, candidate, &offset) || offset == 0)
			continue;

		CClassInterfaceValue value("CEmpPlayer", candidate, 0);
		value.findOffset();
		int* currentClass = value.getIntPointer(pCurrentEdict);
		if (currentClass == nullptr)
			continue;

		classId = *currentClass;
		propertyName = candidate;
		classReadable = true;
		break;
	}

	// Empires exposes whether a class change is pending separately from the
	// currently applied class. It is read only when the current public table
	// contains the verified scalar SendProp.
	SendProp* desiredProp = UTIL_FindSendProp(playerClass->m_pTable, "m_bEmpClassDesired");
	if (desiredProp != nullptr && desiredProp->GetType() == DPT_Int &&
		desiredProp->GetNumElements() == 1)
	{
		unsigned desiredOffset = 0;
		if (UTIL_FindSendPropInfo(playerClass, "m_bEmpClassDesired", &desiredOffset) && desiredOffset != 0)
		{
			CClassInterfaceValue desiredValue("CEmpPlayer", "m_bEmpClassDesired", 0);
			desiredValue.findOffset();
			bool* desired = desiredValue.getBoolPointer(pCurrentEdict);
			if (desired != nullptr)
			{
				classDesired = *desired;
				classDesiredKnown = true;
			}
		}
	}

	return classReadable;
}

bool CBotEmpires::resolveEmpiresLiveSpawnId(const int team, int& spawnId, edict_t*& spawnEdict) const
{
	spawnId = -1;
	spawnEdict = nullptr;
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
	{
		logger->Log(LogLevel::WARN,
			"Empires bootstrap spawn discovery rejected: unsupported team=%d", team);
		return false;
	}

	if (servertools == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires bootstrap spawn discovery unavailable: public IServerTools is null");
		return false;
	}

	// The live CEmpPlayer::GetDesiredSpawn() logic uses these lowercase names.
	// Enumeration is case-insensitive because report_entities canonicalizes them.
	const char* classname = team == EMP_TEAM_NF ? "emp_info_player_nf" : "emp_info_player_imp";
	int configuredSpawnId = -1;
	const bool hasConfiguredSpawnId = readConfiguredEmpiresSpawnId(team, configuredSpawnId);
	logger->Log(LogLevel::INFO,
		"Empires bootstrap spawn selection map=%s team=%d configured=%d spawn_id=%d",
		gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team,
		hasConfiguredSpawnId ? 1 : 0, configuredSpawnId);
	if (!hasConfiguredSpawnId)
	{
		logger->Log(LogLevel::WARN,
			"Empires bootstrap spawn selection has no map/team override; using first live public candidate as fallback map=%s team=%d",
			gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team);
	}
	CBaseEntity* pEntity = servertools->FirstEntity();
	if (pEntity == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires bootstrap spawn discovery unavailable: public IServerTools::FirstEntity returned null team=%d classname=%s",
			team, classname);
		return false;
	}

	struct SpawnCandidate
	{
		int id;
		edict_t* edict;
		Vector origin;
		bool enabled;
		int frontScore;
		float frontDist2D;
		bool isCapPoint;
	};
	std::vector<SpawnCandidate> candidates;

	// Front line: spawn groups share pointNumber with capture points, and on
	// linear maps the numbers follow the front (as_escort: BE holds 6, NF 1-5, NF
	// must spawn at 5). Score = numeric gap to the nearest point this team does
	// not own; groups without a capture point (base spawns, Commander-built
	// barracks, and APC spawns — CEmpTank::AddSpawnPoint 0x69d910 — TODO 5.24)
	// are ranked by situational rules:
	//   1. base-defense: own CV/main base under attack & Engineer/Grenadier -> closest to own CV
	//   2. vf-buyer: vehicle buyer -> closest to own VF
	//   3. apc: living friendly APC with active spawn -> APC spawn point
	//   4. forward-rax: closest to front (including Commander forward barracks)
	std::vector<int> foreignPoints;
	std::vector<int> knownPoints;
	std::vector<Vector> frontAnchors;
	if (const CBotMod* mod = CBotGlobals::getCurrentMod(); mod != nullptr)
		for (const CEmpiresMod::CapturePointObservation& point :
			static_cast<const CEmpiresMod*>(mod)->getCapturePoints())
		{
			if (point.pointIndexKnown)
			{
				knownPoints.push_back(point.pointIndex);
				if (point.teamOwnerKnown && point.teamOwner != team)
					foreignPoints.push_back(point.pointIndex);
			}
			if (point.originKnown && (!point.teamOwnerKnown || point.teamOwner != team))
				frontAnchors.push_back(point.origin);
		}
	edict_t* vfEdict = nullptr;
	Vector vfOrigin = vec3_origin;
	int vfIndex = -1;
	const bool hasOwnVf = findEmpiresVehicleFactory(team, vfEdict, vfOrigin, vfIndex);
	if (frontAnchors.empty() && engine != nullptr && gpGlobals != nullptr)
	{
		// Flagless maps (e.g. emp_crossroads): orient the front toward the enemy CV so
		// Commander forward barracks and front APCs beat the main base spawn.
		const int enemyTeamForFront = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
		const char* enemyCvCls = enemyTeamForFront == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cname = e->GetClassName();
			if (std::strcmp(cname, enemyCvCls) == 0)
			{
				frontAnchors.push_back(CBotGlobals::entityOrigin(e));
				break;
			}
			if (std::strcmp(cname, "emp_vehicle") == 0)
			{
				int vTeam = -1, vChassis = -1;
				if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == enemyTeamForFront &&
					readEmpiresEntityIntProperty(e, "m_iChassis", vChassis) && vChassis >= 14 && vChassis <= 16)
				{
					frontAnchors.push_back(CBotGlobals::entityOrigin(e));
					break;
				}
			}
		}
	}
	if (frontAnchors.empty() && hasOwnVf)
		frontAnchors.push_back(vfOrigin);

	auto dist2D = [](const Vector& a, const Vector& b)
	{
		const float dx = a.x - b.x;
		const float dy = a.y - b.y;
		return std::sqrt(dx * dx + dy * dy);
	};
	auto spawnFrontScore = [&](const int id)
	{
		if (foreignPoints.empty() || std::find(knownPoints.begin(), knownPoints.end(), id) == knownPoints.end())
			return 1 << 19;
		int best = 1 << 19;
		for (const int foreign : foreignPoints)
			best = (std::min)(best, std::abs(foreign - id));
		return best;
	};
	auto spawnFrontDist2D = [&](const Vector& pos)
	{
		if (frontAnchors.empty())
			return 1.0e9f;
		float best = 1.0e9f;
		for (const Vector& anchor : frontAnchors)
			best = (std::min)(best, dist2D(pos, anchor));
		return best;
	};

	while (pEntity != nullptr)
	{
		IServerUnknown* pUnknown = reinterpret_cast<IServerUnknown*>(pEntity);
		IServerNetworkable* pNetworkable = pUnknown != nullptr ? pUnknown->GetNetworkable() : nullptr;
		edict_t* pCandidateEdict = pNetworkable != nullptr ? pNetworkable->GetEdict() : nullptr;
		const char* candidateClassname = pNetworkable != nullptr ? pNetworkable->GetClassName() : nullptr;
		const bool classMatches = candidateClassname != nullptr &&
			equalsIgnoreCase(candidateClassname, classname);
		char rawSpawnId[32] = {};
		const bool hasPointNumber = classMatches && servertools->GetKeyValue(pEntity, "pointNumber",
			rawSpawnId, sizeof(rawSpawnId));
		int candidateId = -1;
		const bool validSpawnPoint = classMatches && hasPointNumber &&
			parseSpawnPointId(rawSpawnId, candidateId);

		// Portable CEmpSpawn::m_bEnabled check ("spawnEnabled" DataMap keyvalue, +0x354 fallback).
		bool enabled = validSpawnPoint && EmpiresIsSpawnPointEnabled(pEntity);
		if (enabled && pCandidateEdict != nullptr && !pCandidateEdict->IsFree())
		{
			const Vector candPos = CBotGlobals::entityOrigin(pCandidateEdict);
			// Verify any backing barracks at this spawn is friendly, alive, and fully built.
			for (int bi = gpGlobals->maxClients + 1; bi < gpGlobals->maxEntities; ++bi)
			{
				edict_t* b = engine->PEntityOfEntIndex(bi);
				if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
					continue;
				const char* bcls = b->GetClassName();
				if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr)
					continue;
				if (dist2D(CBotGlobals::entityOrigin(b), candPos) > 400.0f)
					continue;
				int bTeam = CClassInterface::getTeam(b);
				int bHp = 0, bMaxHp = 0;
				const bool hpOk = readEmpiresEntityIntProperty(b, "m_iHealth", bHp) && bHp > 0;
				readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
				bool bBuilt = false;
				if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
					bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
				bBuilt = bBuilt || (bMaxHp > 0 && bHp >= bMaxHp);
				if (!EmpiresBarracksExecution::IsCachedSpawnStillValid(true, true, bTeam == team, bBuilt, !hpOk))
				{
					enabled = false;
					break;
				}
			}
		}
		logger->Log(LogLevel::INFO,
			"Empires bootstrap spawn discovery team=%d classname=%s candidate_class=%s index=%d pointNumber=%s valid=%d enabled=%d",
			team, classname, candidateClassname != nullptr ? candidateClassname : "unavailable",
			pCandidateEdict != nullptr && engine != nullptr ? engine->IndexOfEdict(pCandidateEdict) : -1,
			hasPointNumber ? rawSpawnId : "unavailable", validSpawnPoint ? 1 : 0, enabled ? 1 : 0);

		const bool matchesConfiguredSpawn = !hasConfiguredSpawnId || candidateId == configuredSpawnId;
		if (validSpawnPoint && matchesConfiguredSpawn && pCandidateEdict != nullptr && !pCandidateEdict->IsFree())
		{
			const Vector pos = CBotGlobals::entityOrigin(pCandidateEdict);
			const bool isCap = std::find(knownPoints.begin(), knownPoints.end(), candidateId) != knownPoints.end();
			candidates.push_back({ candidateId, pCandidateEdict, pos, enabled,
				spawnFrontScore(candidateId), spawnFrontDist2D(pos), isCap });
		}

		pEntity = servertools->NextEntity(pEntity);
	}

	if (candidates.empty())
	{
		if (hasConfiguredSpawnId)
		{
			logger->Log(LogLevel::ERROR,
				"Empires bootstrap spawn selection configured point not live map=%s team=%d spawn_id=%d",
				gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team,
				configuredSpawnId);
		}
		return false;
	}

	// Check if any enabled candidate exists outside m_iNormalSpawnExcludeId.
	bool hasEnabledNonExcluded = false;
	for (const SpawnCandidate& c : candidates)
	{
		if (c.enabled && (m_normalStart.spawnExcludeId < 0 || c.id != m_normalStart.spawnExcludeId))
		{
			hasEnabledNonExcluded = true;
			break;
		}
	}

	// Gather situational context: own CV, base-under-attack, and living friendly APCs.
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* ownCvClass = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	bool ownCvKnown = false;
	Vector ownCvOrigin = vec3_origin;
	std::vector<Vector> ownBaseAnchors;
	std::vector<Vector> friendlyApcOrigins;
	if (engine != nullptr && gpGlobals != nullptr)
	{
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cname = e->GetClassName();
			if (!ownCvKnown && std::strcmp(cname, ownCvClass) == 0)
			{
				ownCvOrigin = CBotGlobals::entityOrigin(e);
				ownCvKnown = true;
				ownBaseAnchors.push_back(ownCvOrigin);
			}
			else if (std::strcmp(cname, "emp_vehicle") == 0)
			{
				int vTeam = -1, vChassis = -1;
				if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == team &&
					readEmpiresEntityIntProperty(e, "m_iChassis", vChassis))
				{
					if (!ownCvKnown && vChassis >= 14 && vChassis <= 16)
					{
						ownCvOrigin = CBotGlobals::entityOrigin(e);
						ownCvKnown = true;
						ownBaseAnchors.push_back(ownCvOrigin);
					}
					else if ((vChassis == 1 || vChassis == 9) &&
						EmpiresVehicleAlive(const_cast<CBotEmpires*>(this), e))
					{
						int health = 0, maxHealth = 0;
						const bool hasHp = readEmpiresEntityIntProperty(e, "m_iHealth", health);
						const bool hasMax = readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth);
						const bool healthyEnough = !hasHp || health <= 0 ? true :
							(!hasMax || maxHealth <= 0 || health * 100 >= maxHealth * 35);
						if (healthyEnough)
							friendlyApcOrigins.push_back(CBotGlobals::entityOrigin(e));
					}
				}
			}
		}
	}
	if (hasOwnVf)
		ownBaseAnchors.push_back(vfOrigin);

	bool baseUnderAttack = false;
	if (!ownBaseAnchors.empty() && engine != nullptr && gpGlobals != nullptr)
	{
		for (int i = 1; i <= gpGlobals->maxClients && !baseUnderAttack; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = e != nullptr && !e->IsFree() && playerinfomanager != nullptr ?
				playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info == nullptr || info->IsDead() || info->IsObserver() || info->GetHealth() <= 0 ||
				info->GetTeamIndex() != enemyTeam)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			for (const Vector& base : ownBaseAnchors)
				if (dist2D(at, base) < 2200.0f)
				{
					baseUnderAttack = true;
					break;
				}
		}
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !baseUnderAttack; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
				std::strcmp(e->GetClassName(), "emp_vehicle") != 0)
				continue;
			int vTeam = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) || vTeam != enemyTeam ||
				!EmpiresVehicleAlive(const_cast<CBotEmpires*>(this), e))
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			for (const Vector& base : ownBaseAnchors)
				if (dist2D(at, base) < 2500.0f)
				{
					baseUnderAttack = true;
					break;
				}
		}
	}

	const bool isDefenderClass = (m_iDesiredClass == EMP_CLASS_ENGINEER || m_iDesiredClass == EMP_CLASS_GRENADIER);
	const bool wantVfSpawn = !baseUnderAttack && hasOwnVf &&
		m_iDesiredClass != EMP_CLASS_ENGINEER && EmpiresBotWantsVfSpawn(this, team);

	auto candidateUsable = [&](const SpawnCandidate& c)
	{
		if (hasEnabledNonExcluded)
			return c.enabled && (m_normalStart.spawnExcludeId < 0 || c.id != m_normalStart.spawnExcludeId);
		return true;
	};

	const SpawnCandidate* chosen = nullptr;
	const char* reason = (m_normalStart.spawnExcludeId >= 0) ? "fallback" : "forward-rax";

	// Rule 0: the spawn kill-spawn chose just before the kill (TODO 5.28, bot_empires_team_director.cpp).
	if (!hasConfiguredSpawnId && m_killSpawn.id >= 0)
	{
		if (gpGlobals != nullptr && gpGlobals->curtime <= m_killSpawn.idUntil)
			for (const SpawnCandidate& c : candidates)
				if (c.id == m_killSpawn.id && c.enabled && candidateUsable(c))
				{
					chosen = &c;
					reason = "kill-spawn";
					break;
				}
		m_killSpawn.missed = chosen == nullptr;
		m_killSpawn.id = -1;
	}

	// Rule 0b: Lawliet APC rush crew spawns at the Lawliet APC or rally/VF anchor.
	if (chosen == nullptr && !hasConfiguredSpawnId && engine != nullptr && m_pEdict != nullptr)
	{
		Vector lawlietAnchor;
		int lawlietApc = -1;
		const int lawlietClient = engine->IndexOfEdict(m_pEdict);
		if (EmpiresLawlietWantsSpawnAnchor(team, lawlietClient, lawlietAnchor, lawlietApc))
		{
			if (lawlietApc > 0 && gpGlobals != nullptr && lawlietApc > gpGlobals->maxClients &&
				lawlietApc < gpGlobals->maxEntities)
			{
				edict_t* apcEdict = engine->PEntityOfEntIndex(lawlietApc);
				if (apcEdict != nullptr && !apcEdict->IsFree())
				{
					const Vector apcPos = CBotGlobals::entityOrigin(apcEdict);
					float bestDistFront = 1.0e9f;
					for (const SpawnCandidate& c : candidates)
					{
						if (!candidateUsable(c) || !c.enabled || c.isCapPoint)
							continue;
						if (dist2D(c.origin, apcPos) >= 350.0f)
							continue;
						if (chosen == nullptr || c.frontDist2D < bestDistFront)
						{
							chosen = &c;
							bestDistFront = c.frontDist2D;
						}
					}
					if (chosen != nullptr)
						reason = "lawliet-apc";
				}
			}
			if (chosen == nullptr)
			{
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c))
						continue;
					const float d = dist2D(c.origin, lawlietAnchor);
					if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
						(c.enabled == chosen->enabled && d < bestDist))
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
					reason = "lawliet-rally";
			}
		}
	}

	// Rule 1a: team director base alert (TODO 5.8 / user feedback 04.12.): defenders always spawn near
	// the threatened asset; unassigned engineers only get pulled when the CV or core base (<= 3500 HU
	// from CV) is threatened so distant refinery hits do not drain forward barracks spawns.
	if (chosen == nullptr && !hasConfiguredSpawnId && engine != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		const bool hasAssignedLane = board != nullptr && board->flanks &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->flank[client] != EmpiresTeamDirector::FLANK_NONE;
		if (board != nullptr && board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT && board->alert.valid() &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients)
		{
			const Vector anchor(board->alert.pos[0], board->alert.pos[1], board->alert.pos[2]);
			const bool isDefenseRole = board->role[client] == EmpiresTeamDirector::ROLE_DEFENSE;
			const bool alertIsCoreBase = std::strcmp(board->alert.kind, "cv") == 0 ||
				(ownCvKnown && dist2D(anchor, ownCvOrigin) <= 3500.0f) ||
				(!ownCvKnown && std::strcmp(board->alert.kind, "refinery") != 0);
			if (EmpiresBarracksExecution::ShouldBaseAlertPullSpawn(
				isDefenseRole, m_iDesiredClass == EMP_CLASS_ENGINEER, hasAssignedLane, alertIsCoreBase,
				board->baseSiege))
			{
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c) || !c.enabled)
						continue;
					const float d = dist2D(c.origin, anchor);
					if (chosen == nullptr || d < bestDist)
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
					reason = "base-alert";
			}
		}
	}

	// Rule 1b (TODO 63): Finished own building below 50% HP -> owning lane squad & lane engineer
	// spawn at the nearest enabled spawn (e.g. that forward barracks itself or an adjacent APC/barracks)
	// to defend and repair it.
	if (chosen == nullptr && !hasConfiguredSpawnId && !wantVfSpawn && engine != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		if (board != nullptr)
		{
			if (const EmpiresTeamDirector::Goal* ld = EmpiresTeamDirector::LaneBuildingDefendGoal(*board, client))
			{
				const Vector anchor(ld->pos[0], ld->pos[1], ld->pos[2]);
				float bestDist = 1.0e9f;
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c) || !c.enabled)
						continue;
					const float d = dist2D(c.origin, anchor);
					if (chosen == nullptr || d < bestDist)
					{
						chosen = &c;
						bestDist = d;
					}
				}
				if (chosen != nullptr)
				{
					reason = "lane-defend-building";
					RCBOT_DIAG("[RCBOT2] spawn-select lane-defend-building userid=%d lane=%s building=%s:%d spawn_id=%d dist=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), EmpiresTeamDirector::FlankName(board->flank[client]),
						ld->kind, ld->entity, chosen->id, bestDist);
				}
			}
		}
	}

	// Rule 1: Base defense (CV or base buildings under attack, Defense role or unassigned Engineer/Grenadier).
	if (chosen == nullptr && !hasConfiguredSpawnId && baseUnderAttack && isDefenderClass && !ownBaseAnchors.empty())
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
		const bool hasAssignedLane = board != nullptr && board->flanks &&
			client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->flank[client] != EmpiresTeamDirector::FLANK_NONE;
		const bool isDefenseRole = board != nullptr && client > 0 && client < EmpiresTeamDirector::kMaxClients &&
			board->role[client] == EmpiresTeamDirector::ROLE_DEFENSE;
		if (!hasAssignedLane || isDefenseRole)
		{
			const Vector& anchor = ownCvKnown ? ownCvOrigin : ownBaseAnchors.front();
			float bestDist = 1.0e9f;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c))
					continue;
				const float d = dist2D(c.origin, anchor);
				if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
					(c.enabled == chosen->enabled && d < bestDist))
				{
					chosen = &c;
					bestDist = d;
				}
			}
			if (chosen != nullptr)
				reason = "base-defense";
		}
	}

	// Rule 2: Vehicle buyer -> closest spawn to own VF.
	if (chosen == nullptr && !hasConfiguredSpawnId && wantVfSpawn && hasOwnVf)
	{
		float bestDist = 1.0e9f;
		for (const SpawnCandidate& c : candidates)
		{
			if (!candidateUsable(c))
				continue;
			const float d = dist2D(c.origin, vfOrigin);
			if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
				(c.enabled == chosen->enabled && d < bestDist))
			{
				chosen = &c;
				bestDist = d;
			}
		}
		if (chosen != nullptr)
			reason = "vf-buyer";
	}

	// Rule 2b (TODO 31 + Playtest 10.12.): With squad objectives/lanes active, spawn at the
	// enabled forward spawn on the bot's own lane (or closest to its squad's active director goal
	// when meaningfully closer than main base). Never pull a squad to a foreign flank's barracks.
	int botSpawnLane = EmpiresTeamDirector::FLANK_NONE;
	Vector enemyCvSpawnPos = vec3_origin;
	bool enemyCvSpawnKnown = false;
	const EmpiresTeamDirector::Goal* botSpawnDirGoal = nullptr;
	if (engine != nullptr && gpGlobals != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		const int client = engine->IndexOfEdict(m_pEdict);
		if (board != nullptr && client > 0 && client < EmpiresTeamDirector::kMaxClients)
		{
			if (board->flanks)
				botSpawnLane = board->flank[client];
			botSpawnDirGoal = EmpiresTeamDirector::GoalForRoam(*board, client);
		}
		if (ownCvKnown && botSpawnLane != EmpiresTeamDirector::FLANK_NONE)
		{
			const char* enemyCvClassLane = enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !enemyCvSpawnKnown; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), enemyCvClassLane) == 0)
				{
					enemyCvSpawnPos = CBotGlobals::entityOrigin(e);
					enemyCvSpawnKnown = true;
				}
			}
		}
	}
	if (chosen == nullptr && !hasConfiguredSpawnId && ownCvKnown && rcbot_empires_spawn_lane.GetBool() &&
		engine != nullptr && gpGlobals != nullptr)
	{
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		if (board != nullptr && botSpawnLane != EmpiresTeamDirector::FLANK_NONE && enemyCvSpawnKnown)
		{
			const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
			const float en[3] = { enemyCvSpawnPos.x, enemyCvSpawnPos.y, enemyCvSpawnPos.z };
			const bool hasGoalPos = botSpawnDirGoal != nullptr && botSpawnDirGoal->valid();
			const Vector goalPos = hasGoalPos
				? Vector(botSpawnDirGoal->pos[0], botSpawnDirGoal->pos[1], botSpawnDirGoal->pos[2])
				: vec3_origin;
			const float baseGoalDist = hasGoalPos ? dist2D(ownCvOrigin, goalPos) : 1.0e9f;
			float bestScore = 1.0e9f;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || !c.enabled || dist2D(c.origin, ownCvOrigin) < 2500.0f)
					continue;
				const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
				const bool sameLane = EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, board->laneBounds) == botSpawnLane;
				const float goalDist = hasGoalPos ? dist2D(c.origin, goalPos) : c.frontDist2D;
				const bool muchCloserToGoal = hasGoalPos && goalDist + 2000.0f < baseGoalDist;
				if (!sameLane && !muchCloserToGoal)
					continue;
				const float score = hasGoalPos ? goalDist : c.frontDist2D;
				if (chosen == nullptr || score < bestScore)
				{
					chosen = &c;
					bestScore = score;
				}
			}
			if (chosen != nullptr)
			{
				reason = "lane";
				RCBOT_DIAG("[RCBOT2] spawn-select lane userid=%d lane=%d spawn_id=%d at=(%.0f %.0f) front=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), botSpawnLane, chosen->id, chosen->origin.x, chosen->origin.y,
					chosen->frontDist2D);
			}
		}
	}

	// Rule 3: Living friendly APC with active spawn point -> infantry attacks from APC.
	// Note: when falling back from a destroyed start barracks (m_iNormalSpawnExcludeId >= 0),
	// prefer any other active friendly barracks before falling back to an APC or CV/base.
	if (chosen == nullptr && !hasConfiguredSpawnId && m_normalStart.spawnExcludeId >= 0)
	{
		std::vector<EmpiresBarracksExecution::SpawnFallbackCandidate> fb;
		const EmpiresTeamDirector::Board* fbBoard = EmpiresTeamDirectorBoard(team);
		const int fbClient = engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
		const int fbLane = fbBoard != nullptr && fbBoard->flanks && fbClient > 0 &&
			fbClient < EmpiresTeamDirector::kMaxClients ? fbBoard->flank[fbClient] : EmpiresTeamDirector::FLANK_NONE;
		Vector fbEnemyCv = vec3_origin;
		bool fbEnemyCvKnown = false;
		if (ownCvKnown && fbLane != EmpiresTeamDirector::FLANK_NONE && engine != nullptr && gpGlobals != nullptr)
		{
			const char* enemyCvClsFb = enemyTeam == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && !fbEnemyCvKnown; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), enemyCvClsFb) == 0)
				{
					fbEnemyCv = CBotGlobals::entityOrigin(e);
					fbEnemyCvKnown = true;
				}
			}
		}
		std::vector<Vector> activeBarracksOrigins;
		if (engine != nullptr && gpGlobals != nullptr)
		{
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* b = engine->PEntityOfEntIndex(i);
				if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr)
					continue;
				const char* bcls = b->GetClassName();
				if (std::strstr(bcls, "barracks") == nullptr || std::strstr(bcls, "physbox") != nullptr ||
					CClassInterface::getTeam(b) != team)
					continue;
				int bHp = 0, bMaxHp = 0;
				if (!readEmpiresEntityIntProperty(b, "m_iHealth", bHp) || bHp <= 0)
					continue;
				readEmpiresEntityIntProperty(b, "m_iMaxHealth", bMaxHp);
				bool bBuilt = false;
				if (!readEmpiresEntityBoolProperty(b, "m_bFullyBuilt", bBuilt))
					bBuilt = bMaxHp <= 0 || bHp >= bMaxHp;
				if (bBuilt || (bMaxHp > 0 && bHp >= bMaxHp))
					activeBarracksOrigins.push_back(CBotGlobals::entityOrigin(b));
			}
		}
		fb.reserve(candidates.size());
		for (const SpawnCandidate& c : candidates)
		{
			EmpiresBarracksExecution::SpawnFallbackCandidate fc;
			fc.spawnId = c.id;
			fc.enabled = c.enabled;
			fc.valid = c.enabled;
			fc.frontDistance = c.frontDist2D;
			for (const Vector& bp : activeBarracksOrigins)
			{
				if (dist2D(c.origin, bp) <= 450.0f)
				{
					fc.activeBarracks = true;
					if (ownCvKnown && fbEnemyCvKnown && fbLane != EmpiresTeamDirector::FLANK_NONE)
					{
						const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
						const float en[3] = { fbEnemyCv.x, fbEnemyCv.y, fbEnemyCv.z };
						const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
						if (EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, fbBoard->laneBounds) == fbLane)
							fc.ownLaneBarracks = true;
					}
					break;
				}
			}
			for (const Vector& apcPos : friendlyApcOrigins)
			{
				if (!c.isCapPoint && dist2D(c.origin, apcPos) < 350.0f)
				{
					fc.spawnApc = true;
					break;
				}
			}
			if (ownCvKnown && dist2D(c.origin, ownCvOrigin) < 3000.0f)
				fc.cvFallback = true;
			fb.push_back(fc);
		}
		const char* fbTier = nullptr;
		const int fbId = EmpiresBarracksExecution::SelectDeadFallbackSpawn(
			fb.data(), static_cast<int>(fb.size()), m_normalStart.spawnExcludeId, &fbTier);
		if (fbId >= 0)
		{
			for (const SpawnCandidate& c : candidates)
			{
				if (c.id == fbId && c.enabled)
				{
					chosen = &c;
					reason = fbTier != nullptr ? fbTier : "fallback";
					break;
				}
			}
		}
	}

	// Rule 3: Living friendly APC with active spawn point -> infantry attacks from APC.
	if (chosen == nullptr && !hasConfiguredSpawnId && !friendlyApcOrigins.empty())
	{
		float bestDistFront = 1.0e9f;
		for (const SpawnCandidate& c : candidates)
		{
			if (!candidateUsable(c) || !c.enabled || c.isCapPoint)
				continue;
			bool matchesApc = false;
			for (const Vector& apcPos : friendlyApcOrigins)
				if (dist2D(c.origin, apcPos) < 350.0f)
				{
					matchesApc = true;
					break;
				}
			if (!matchesApc)
				continue;
			if (chosen == nullptr || c.frontDist2D < bestDistFront)
			{
				chosen = &c;
				bestDistFront = c.frontDist2D;
			}
		}
		// A forward barracks clearly closer to the front beats an APC parked further
		// back (run 20261121-132349: APC spawn 13060 HU vs barracks ~10000 HU).
		// Test only (empires_test_exit_block 0 passenger): this respawn goes into the boxed APC.
		const bool testApcSpawn = g_exitBlockSpawnUserId >= 0 && g_exitBlockSpawnUserId == engine->GetPlayerUserId(m_pEdict);
		if (testApcSpawn)
			g_exitBlockSpawnUserId = -1;
		if (chosen != nullptr && !testApcSpawn)
			for (const SpawnCandidate& c : candidates)
				if (candidateUsable(c) && c.enabled && !c.isCapPoint && &c != chosen &&
					c.frontDist2D + 1500.0f < chosen->frontDist2D)
				{
					RCBOT_DIAG("[RCBOT2] spawn-select apc-yield userid=%d apc_id=%d apc_front=%.0f other_id=%d other_front=%.0f\n",
						engine->GetPlayerUserId(m_pEdict), chosen->id, chosen->frontDist2D, c.id, c.frontDist2D);
					chosen = nullptr;
					break;
				}
		if (chosen != nullptr)
			reason = "apc";
	}

	// Rule 4: Front-nearest valid spawn (including Commander forward barracks).
	// User feedback 04.12. + Playtest 10.12.: when >= 2 distinct forward barracks exist (>= 2500 HU
	// from CV, within 2000 HU of the foremost one), distribute unassigned bots across them by
	// squad/client. For lane-assigned bots with an active squad goal, never pick a foreign-flank
	// forward barracks that is farther from their squad goal than spawning at main base.
	if (chosen == nullptr)
	{
		const EmpiresTeamDirector::Board* r4Board = EmpiresTeamDirectorBoard(team);
		const bool filterForeignRax = ownCvKnown && enemyCvSpawnKnown && r4Board != nullptr &&
			botSpawnLane != EmpiresTeamDirector::FLANK_NONE &&
			botSpawnDirGoal != nullptr && botSpawnDirGoal->valid();
		const Vector r4GoalPos = filterForeignRax
			? Vector(botSpawnDirGoal->pos[0], botSpawnDirGoal->pos[1], botSpawnDirGoal->pos[2])
			: vec3_origin;
		const float r4BaseGoalDist = filterForeignRax ? dist2D(ownCvOrigin, r4GoalPos) : 1.0e9f;
		auto isForeignWorseBarracks = [&](const SpawnCandidate& c) -> bool {
			if (!filterForeignRax || c.isCapPoint || dist2D(c.origin, ownCvOrigin) < 2500.0f)
				return false;
			const float h[3] = { ownCvOrigin.x, ownCvOrigin.y, ownCvOrigin.z };
			const float en[3] = { enemyCvSpawnPos.x, enemyCvSpawnPos.y, enemyCvSpawnPos.z };
			const float q[3] = { c.origin.x, c.origin.y, c.origin.z };
			if (EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, r4Board->laneBounds) == botSpawnLane)
				return false;
			return dist2D(c.origin, r4GoalPos) + 1200.0f >= r4BaseGoalDist;
		};

		if (ownCvKnown && m_normalStart.spawnExcludeId < 0)
		{
			EmpiresBarracksExecution::ForwardSpawnOption fopts[16];
			int fcount = 0;
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || isForeignWorseBarracks(c) || fcount >= 16)
					continue;
				EmpiresBarracksExecution::ForwardSpawnOption o;
				o.spawnId = c.id;
				o.frontDist2D = c.frontDist2D;
				o.cvDist2D = dist2D(c.origin, ownCvOrigin);
				o.isCapPoint = c.isCapPoint;
				o.enabled = c.enabled;
				fopts[fcount++] = o;
			}
			int mySquad = 0;
			(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", mySquad);
			const int selKey = mySquad > 0 ? mySquad : (engine != nullptr ? engine->IndexOfEdict(m_pEdict) : 0);
			const int distId = EmpiresBarracksExecution::SelectDistributedForwardSpawn(fopts, fcount, selKey);
			if (distId >= 0)
			{
				for (const SpawnCandidate& c : candidates)
				{
					if (c.id == distId)
					{
						chosen = &c;
						reason = "forward-rax-spread";
						break;
					}
				}
			}
		}
		if (chosen == nullptr)
		{
			for (const SpawnCandidate& c : candidates)
			{
				if (!candidateUsable(c) || isForeignWorseBarracks(c))
					continue;
				if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
					(c.enabled == chosen->enabled && c.frontScore < chosen->frontScore) ||
					(c.enabled == chosen->enabled && c.frontScore == chosen->frontScore &&
						c.frontDist2D + 200.0f < chosen->frontDist2D))
				{
					chosen = &c;
				}
			}
			if (chosen == nullptr)
			{
				for (const SpawnCandidate& c : candidates)
				{
					if (!candidateUsable(c))
						continue;
					if (chosen == nullptr || (c.enabled && !chosen->enabled) ||
						(c.enabled == chosen->enabled && c.frontScore < chosen->frontScore) ||
						(c.enabled == chosen->enabled && c.frontScore == chosen->frontScore &&
							c.frontDist2D + 200.0f < chosen->frontDist2D))
					{
						chosen = &c;
					}
				}
			}
			if (m_normalStart.spawnExcludeId >= 0)
				reason = "fallback";
			// Rule 4 also returns the main base spawn when nothing is further forward; name it
			// so the log does not claim a forward barracks.
			else if (chosen != nullptr && !chosen->isCapPoint && ownCvKnown &&
				dist2D(chosen->origin, ownCvOrigin) < 3000.0f)
				reason = "base";
		}
	}

	if (chosen == nullptr)
		return false;

	spawnId = chosen->id;
	spawnEdict = chosen->edict;
	int enabledCount = 0;
	std::string candidateIds;
	for (const SpawnCandidate& c : candidates)
	{
		if (c.enabled)
			++enabledCount;
		if (candidateIds.size() < 96)
		{
			char buf[24];
			snprintf(buf, sizeof(buf), "%s%d%s", candidateIds.empty() ? "" : ",", c.id, c.enabled ? "" : "x");
			candidateIds += buf;
		}
	}
	RCBOT_DIAG("[RCBOT2] spawn-select userid=%d team=%d class=%d reason=%s spawn_id=%d dist_front=%.0f cands=%zu enabled=%d apcs=%zu base_attack=%d ids=%s\n",
		m_pEdict != nullptr && engine != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		team, m_iDesiredClass, reason, spawnId, chosen->frontDist2D, candidates.size(), enabledCount,
		friendlyApcOrigins.size(), baseUnderAttack ? 1 : 0, candidateIds.c_str());
	logger->Log(LogLevel::INFO,
		"Empires bootstrap spawn selection result map=%s team=%d spawn_id=%d source=%s reason=%s enabled=%d front_score=%d cap_points=%zu foreign=%zu",
		gpGlobals != nullptr ? gpGlobals->mapname.ToCStr() : "unavailable", team, spawnId,
		hasConfiguredSpawnId ? "config" : "first-live-fallback", reason, chosen->enabled ? 1 : 0,
		chosen->frontScore, knownPoints.size(), foreignPoints.size());
	return true;
}

bool CBotEmpires::submitNormalSpawnUserCmd(const int buttons, const char* phase)
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || gpGlobals == nullptr ||
		playerinfomanager == nullptr || g_pBotManager == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawnconfirm %s rejected: bot input interfaces unavailable",
			phase != nullptr ? phase : "unknown");
		return false;
	}

	IPlayerInfo* pInfo = playerinfomanager->GetPlayerInfo(m_pEdict);
	IBotController* pController = g_pBotManager->GetBotController(m_pEdict);
	if (pInfo == nullptr || pController == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawnconfirm %s rejected: PlayerInfo=%s controller=%s",
			phase != nullptr ? phase : "unknown", pInfo != nullptr ? "available" : "null",
			pController != nullptr ? "available" : "null");
		return false;
	}

	const CBotCmd lastCommand = pInfo->GetLastUserCommand();
	const int commandNumber = lastCommand.command_number > 0 ?
		lastCommand.command_number + 1 : 1;

	CBotCmd userCommand;
	userCommand.command_number = commandNumber;
	userCommand.tick_count = gpGlobals->tickcount;
	// Match the already successful controller-probe spawn path: preserve the
	// actual last public view angles rather than the normal AI's cached angles.
	userCommand.viewangles = lastCommand.viewangles;
	userCommand.forwardmove = 0.0f;
	userCommand.sidemove = 0.0f;
	userCommand.upmove = 0.0f;
	userCommand.buttons = buttons;
	userCommand.impulse = 0;
	userCommand.weaponselect = 0;
	userCommand.weaponsubtype = 0;
	userCommand.random_seed = 0;
	userCommand.mousedx = 0;
	userCommand.mousedy = 0;
	userCommand.hasbeenpredicted = false;

	logger->Log(LogLevel::INFO,
		"Empires normal spawnconfirm submit phase=%s index=%d userid=%d edict=%p command_number=%d tick_count=%d buttons=0x%x forwardmove=0.0 sidemove=0.0 upmove=0.0",
		phase != nullptr ? phase : "unknown", engine->IndexOfEdict(m_pEdict),
		engine->GetPlayerUserId(m_pEdict), static_cast<void*>(m_pEdict),
		userCommand.command_number, userCommand.tick_count, userCommand.buttons);

	// Use the SDK2013 public bot-input interface. Normal bot movement is
	// suppressed by suppressBotThink() for the entire spawn state machine, so
	// this command is the only input submitted in these confirmation frames.
	pController->RunPlayerMove(&userCommand);
	cmd.Reset();
	cmd.command_number = commandNumber;
	cmd.viewangles = userCommand.viewangles;
	int entityButtons = -1;
	const bool entityButtonsKnown =
		readEmpiresEntityIntProperty(m_pEdict, "m_nButtons", entityButtons);
	int entityButtonsLast = -1;
	const bool entityButtonsLastKnown =
		readEmpiresEntityIntProperty(m_pEdict, "m_afButtonLast", entityButtonsLast);

	int afterLifeState = -1;
	const bool afterLifeStateKnown = readEmpiresIntProperty(
		m_pEdict, "m_lifeState", afterLifeState);
	int afterHealth = -1;
	IPlayerInfo* afterInfo = playerinfomanager->GetPlayerInfo(m_pEdict);
	const bool afterHealthKnown = afterInfo != nullptr;
	CBotCmd afterCommand;
	if (afterInfo != nullptr)
	{
		afterHealth = afterInfo->GetHealth();
		afterCommand = afterInfo->GetLastUserCommand();
	}
	logger->Log(LogLevel::INFO,
		"Empires normal spawnconfirm after phase=%s index=%d userid=%d life_state=%d life_state_known=%d health=%d lastcmd_number=%d lastcmd_tick=%d lastcmd_buttons=0x%x entity_buttons=0x%x entity_buttons_known=%d entity_buttons_last=0x%x entity_buttons_last_known=%d lastcmd_forward=%.1f lastcmd_side=%.1f lastcmd_up=%.1f viewangles=(%.1f %.1f %.1f)",
		phase != nullptr ? phase : "unknown", engine->IndexOfEdict(m_pEdict),
		engine->GetPlayerUserId(m_pEdict), afterLifeState, afterLifeStateKnown ? 1 : 0,
		afterHealth, afterCommand.command_number, afterCommand.tick_count,
		afterCommand.buttons, entityButtonsKnown ? entityButtons : -1,
		entityButtonsKnown ? 1 : 0, entityButtonsLastKnown ? entityButtonsLast : -1,
		entityButtonsLastKnown ? 1 : 0, afterCommand.forwardmove, afterCommand.sidemove,
		afterCommand.upmove, afterCommand.viewangles.x, afterCommand.viewangles.y,
		afterCommand.viewangles.z);
	return true;
}

void CBotEmpires::observeNormalSpawn()
{
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::IDLE ||
		m_normalStart.spawnState == EmpiresNormalSpawnState::COMPLETE)
	{
		return;
	}

	if (m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr ||
		gpGlobals == nullptr || playerinfomanager == nullptr)
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawn state=%s result=FAILED reason=client identity unavailable",
			normalSpawnStateName(m_normalStart.spawnState));
		m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		return;
	}

	const int index = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if ((m_normalStart.spawnExpectedIndex > 0 && index != m_normalStart.spawnExpectedIndex) ||
		(m_normalStart.spawnExpectedUserId > 0 && userId != m_normalStart.spawnExpectedUserId) ||
		(m_normalStart.spawnExpectedEdict != nullptr && m_normalStart.spawnExpectedEdict != m_pEdict))
	{
		logger->Log(LogLevel::ERROR,
			"Empires normal spawn state=%s result=FAILED reason=client identity changed index=%d expected_index=%d userid=%d expected_userid=%d edict=%p expected_edict=%p",
			normalSpawnStateName(m_normalStart.spawnState), index, m_normalStart.spawnExpectedIndex,
			userId, m_normalStart.spawnExpectedUserId, static_cast<void*>(m_pEdict),
			static_cast<const void*>(m_normalStart.spawnExpectedEdict));
		m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		return;
	}

	int lifeState = -1;
	const bool lifeStateKnown = readEmpiresIntProperty(m_pEdict, "m_lifeState", lifeState);
	int desiredSpawn = -1;
	const bool desiredSpawnKnown = readEmpiresIntProperty(m_pEdict, "m_iDesiredSpawn", desiredSpawn);
	float respawnTimer = 0.0f;
	const bool respawnTimerKnown = readEmpiresFloatProperty(m_pEdict,
		"m_flTimeToRespawn", respawnTimer);

	if (lifeStateKnown && (!m_normalStart.spawnLastLifeStateKnown ||
		m_normalStart.spawnLastLifeState != lifeState))
	{
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition index=%d userid=%d state=%s life_state=%d life_state_name=%s desired_spawn=%d timer=%.3f health=%d",
			index, userId, normalSpawnStateName(m_normalStart.spawnState), lifeState,
			lifeStateName(lifeState), desiredSpawnKnown ? desiredSpawn : -1,
			respawnTimerKnown ? respawnTimer : 0.0f,
			playerinfomanager->GetPlayerInfo(m_pEdict)->GetHealth());
		m_normalStart.spawnLastLifeStateKnown = true;
		m_normalStart.spawnLastLifeState = lifeState;
	}

	if (respawnTimerKnown && (!m_normalStart.spawnLastTimerKnown ||
		std::fabs(m_normalStart.spawnLastTimer - respawnTimer) > 0.0005f))
	{
		logger->Log(LogLevel::INFO,
			"Empires normal spawn timer index=%d userid=%d old=%.3f new=%.3f state=%s",
			index, userId, m_normalStart.spawnLastTimerKnown ? m_normalStart.spawnLastTimer : -1.0f,
			respawnTimer, normalSpawnStateName(m_normalStart.spawnState));
		m_normalStart.spawnLastTimerKnown = true;
		m_normalStart.spawnLastTimer = respawnTimer;
	}

	const int health = playerinfomanager->GetPlayerInfo(m_pEdict)->GetHealth();
	int classId = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	const bool classKnown = readEmpiresClass(m_pEdict, classId, classDesired,
		classDesiredKnown, classPropertyName);
	const bool validPlayableClass = classKnown && classId >= EMP_CLASS_SCOUT && classId <= EMP_CLASS_ENGINEER;
	const bool classMatches = classKnown && classId == m_iDesiredClass;
	const bool aliveBase = lifeStateKnown && lifeState == LIFE_ALIVE && health > 0 &&
		!playerinfomanager->GetPlayerInfo(m_pEdict)->IsDead();
	// Never trap a bot that is already alive on the map in WAITING_FOR_RESPAWNABLE (coast
	// 20261128-154057: a rejected mid-match class switch left 4 living bots frozen in barracks).
	if (aliveBase && validPlayableClass && !classMatches)
	{
		RCBOT_DIAG("[RCBOT2] normal-spawn class-mismatch-alive userid=%d actual=%d desired=%d\n",
			userId, classId, m_iDesiredClass);
		m_iDesiredClass = classId; // a requested switch stays pending (m_iEmpiresPendingClass) until death
	}
	const bool alive = aliveBase && (classMatches || validPlayableClass);

	++m_normalStart.spawnFrames;

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED)
	{
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn index=%d userid=%d team=%d class=%d property=%s desired_spawn=%d health=%d life_state=%d",
				index, userId, m_iDesiredTeam, classId,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (desiredSpawnKnown && desiredSpawn == m_normalStart.spawn)
		{
			m_normalStart.spawnState = EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE;
			m_normalStart.spawnFrames = 0;
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnReadinessTimeout;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn transition state=%s index=%d userid=%d selected_spawn=%d desired_spawn=%d life_state=%d life_state_name=%s timer=%.3f",
				normalSpawnStateName(m_normalStart.spawnState), index, userId, m_normalStart.spawn,
				desiredSpawn, lifeState, lifeStateName(lifeState),
				respawnTimerKnown ? respawnTimer : 0.0f);
			return;
		}

		if (engine->Time() >= m_normalStart.spawnDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-selection-not-acknowledged index=%d userid=%d selected_spawn=%d desired_spawn=%d desired_spawn_known=%d frames=%d",
				index, userId, m_normalStart.spawn, desiredSpawnKnown ? desiredSpawn : -1,
				desiredSpawnKnown ? 1 : 0, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::WAITING_FOR_RESPAWNABLE)
	{
		if (EmpiresIsPreGameCountdown())
		{
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnReadinessTimeout;
			submitNormalSpawnUserCmd(0, "pregame-wait-neutral");
			return;
		}
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn index=%d userid=%d class=%d desired_spawn=%d health=%d life_state=%d",
				index, userId, classId, desiredSpawnKnown ? desiredSpawn : -1, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (lifeStateKnown && lifeState == LIFE_RESPAWNABLE)
		{
			m_normalStart.spawnState = EmpiresNormalSpawnState::ATTACK_FRAME_1;
			m_normalStart.spawnConfirmEarliestTime = engine->Time() +
				kNormalSpawnConfirmDelaySeconds;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn transition state=%s index=%d userid=%d life_state=%d life_state_name=%s selected_spawn=%d timer=%.3f confirm_delay_until=%.3f",
				normalSpawnStateName(m_normalStart.spawnState), index, userId, lifeState,
				lifeStateName(lifeState), m_normalStart.spawn,
				respawnTimerKnown ? respawnTimer : 0.0f,
				m_normalStart.spawnConfirmEarliestTime);
			return;
		}

		// Empires advances the normal fake client's death/respawn lifecycle
		// when it receives the same neutral UserCmd stream used by the verified
		// controller path. This remains the only input owner while waiting; no
		// movement, combat or navigation input is introduced.
		if (!submitNormalSpawnUserCmd(0, "respawn-wait-neutral"))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawn-wait-neutral-input-failed index=%d",
				index);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		if (engine->Time() >= m_normalStart.spawnDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawnable-not-reached index=%d userid=%d selected_spawn=%d desired_spawn=%d health=%d life_state=%d life_state_known=%d timer=%.3f frames=%d",
				index, userId, m_normalStart.spawn, desiredSpawnKnown ? desiredSpawn : -1,
				health, lifeState, lifeStateKnown ? 1 : 0,
				respawnTimerKnown ? respawnTimer : 0.0f, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_1 ||
		m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_2)
	{
		if (EmpiresIsPreGameCountdown())
		{
			submitNormalSpawnUserCmd(0, "pregame-hold-neutral");
			return;
		}
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE reason=automatic-spawn-before-confirm index=%d userid=%d class=%d health=%d life_state=%d",
				index, userId, classId, health, lifeState);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			adoptElectedCommanderSeatIfNeeded();
			return;
		}

		if (!lifeStateKnown || lifeState != LIFE_RESPAWNABLE)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=respawnable-state-lost-before-confirm index=%d userid=%d life_state=%d life_state_known=%d",
				index, userId, lifeState, lifeStateKnown ? 1 : 0);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		// Empires consumes the attack edge on a later player-think pass.  The
		// previously verified '<' boundary must remain permissive, but an exact
		// engine-time equality can still submit one frame too early: a repeated
		// recovery run reached LIFE_RESPAWNABLE, accepted both attack frames and
		// then remained there until the observer timed out.  Wait one simulation
		// tick past the deadline so the command is processed on a subsequent
		// player-think pass without changing the public attack protocol.
		const float confirmTick =
			gpGlobals != nullptr && std::isfinite(gpGlobals->interval_per_tick) &&
			gpGlobals->interval_per_tick > 0.0f ? gpGlobals->interval_per_tick : 0.0f;
		if (engine->Time() < m_normalStart.spawnConfirmEarliestTime + confirmTick)
		{
			if (!submitNormalSpawnUserCmd(0, "respawn-ready-neutral"))
			{
				logger->Log(LogLevel::ERROR,
					"Empires normal spawn result=FAILED reason=respawn-ready-delay-input-failed index=%d userid=%d",
					index, userId);
				m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			}
			return;
		}

		const bool firstAttackFrame =
			m_normalStart.spawnState == EmpiresNormalSpawnState::ATTACK_FRAME_1;
		const char* phase = firstAttackFrame ? "attack-frame-1" : "attack-frame-2";
		if (firstAttackFrame && !m_normalStart.spawnEligibilityLogged)
		{
			const edict_t* pSpawn = m_normalStart.spawnSelectionEdict;
			edict_t* pSpawnMutable = const_cast<edict_t*>(pSpawn);
			const int spawnIndex = pSpawn != nullptr && engine != nullptr ?
				engine->IndexOfEdict(pSpawnMutable) : -1;
			const char* spawnClass = pSpawn != nullptr && !pSpawn->IsFree() &&
				pSpawn->GetClassName() != nullptr ? pSpawn->GetClassName() : "unavailable";
			IServerUnknown* pSpawnUnknown = pSpawnMutable != nullptr && !pSpawnMutable->IsFree() ?
				pSpawnMutable->GetUnknown() : nullptr;
			CBaseEntity* pSpawnEntity = pSpawnUnknown != nullptr ?
				pSpawnUnknown->GetBaseEntity() : nullptr;
			char pointNumber[32] = {};
			char startDisabled[32] = {};
			char spawnFlags[32] = {};
			const bool pointNumberKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "pointNumber", pointNumber, sizeof(pointNumber));
			const bool startDisabledKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "StartDisabled", startDisabled, sizeof(startDisabled));
			const bool spawnFlagsKnown = pSpawnEntity != nullptr && servertools != nullptr &&
				servertools->GetKeyValue(pSpawnEntity, "spawnflags", spawnFlags, sizeof(spawnFlags));
			bool disabled = false;
			const bool disabledKnown = pSpawn != nullptr &&
				readEmpiresEntityBoolProperty(pSpawn, "m_bDisabled", disabled);
			int playerFlags = -1;
			const bool playerFlagsKnown = readEmpiresIntProperty(m_pEdict, "m_fFlags", playerFlags);
			const Vector spawnOrigin = pSpawn != nullptr && !pSpawn->IsFree() ?
				CBotGlobals::entityOrigin(const_cast<edict_t*>(pSpawn)) : Vector(0.0f, 0.0f, 0.0f);
			const bool spawnOriginKnown = spawnOrigin.IsValid();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn eligibility index=%d userid=%d team=%d class=%d curtime=%.3f engine_time=%.3f player_life=%d health=%d desired_spawn=%d respawn_timer=%.3f spawn_index=%d spawn_class=%s pointNumber=%s pointNumber_known=%d spawn_origin=(%.1f %.1f %.1f) spawn_origin_known=%d StartDisabled=%s StartDisabled_known=%d spawnflags=%s spawnflags_known=%d m_bDisabled=%d m_bDisabled_known=%d player_flags=0x%x player_flags_known=%d round_team_eligibility=unknown",
				index, userId, m_iDesiredTeam, classId,
				gpGlobals != nullptr ? gpGlobals->curtime : 0.0f,
				engine != nullptr ? engine->Time() : 0.0f, lifeState, health,
				desiredSpawnKnown ? desiredSpawn : -1,
				respawnTimerKnown ? respawnTimer : 0.0f, spawnIndex, spawnClass,
				pointNumberKnown ? pointNumber : "unavailable", pointNumberKnown ? 1 : 0,
				spawnOrigin.x, spawnOrigin.y, spawnOrigin.z, spawnOriginKnown ? 1 : 0,
				startDisabledKnown ? startDisabled : "unavailable", startDisabledKnown ? 1 : 0,
				spawnFlagsKnown ? spawnFlags : "unavailable", spawnFlagsKnown ? 1 : 0,
				disabled ? 1 : 0, disabledKnown ? 1 : 0, playerFlags,
				playerFlagsKnown ? 1 : 0);
			m_normalStart.spawnEligibilityLogged = true;
		}
		if (!submitNormalSpawnUserCmd(IN_ATTACK, phase))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-confirm-input-failed phase=%s",
				phase);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		// Empires' PlayerDeathThink consumes the current m_nButtons state on a
		// later player-think pass. Keep the attack held for the same two-frame
		// sequence already proven by the controller probe, then send the neutral
		// release so the edge is cleanly closed.
		m_normalStart.spawnState = firstAttackFrame ?
			EmpiresNormalSpawnState::ATTACK_FRAME_2 :
			EmpiresNormalSpawnState::RELEASE_FRAME;
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition state=%s index=%d userid=%d attack_frame=%s",
			normalSpawnStateName(m_normalStart.spawnState), index, userId,
			firstAttackFrame ? "first" : "second");
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::RELEASE_FRAME)
	{
		if (!submitNormalSpawnUserCmd(0, "release"))
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=spawn-confirm-release-failed index=%d userid=%d",
				index, userId);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
			return;
		}

		m_normalStart.spawnState = EmpiresNormalSpawnState::OBSERVING_RESULT;
		m_normalStart.spawnFrames = 0;
		m_normalStart.spawnObserveDeadline = engine->Time() + kNormalSpawnResultTimeout;
		logger->Log(LogLevel::INFO,
			"Empires normal spawn transition state=%s index=%d userid=%d",
			normalSpawnStateName(m_normalStart.spawnState), index, userId);
		return;
	}

	if (m_normalStart.spawnState == EmpiresNormalSpawnState::OBSERVING_RESULT)
	{
		if (alive)
		{
			logNormalSpawnInventory();
			logger->Log(LogLevel::INFO,
				"Empires normal spawn result=COMPLETE index=%d userid=%d team=%d class=%d property=%s desired_spawn=%d health=%d life_state=%d life_state_name=%s frames=%d",
				index, userId, m_iDesiredTeam, classId,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState,
				lifeStateName(lifeState), m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			return;
		}

		if (engine->Time() >= m_normalStart.spawnObserveDeadline)
		{
			logger->Log(LogLevel::ERROR,
				"Empires normal spawn result=FAILED reason=client-remained-not-alive index=%d userid=%d team=%d class=%d class_matches=%d desired_spawn=%d health=%d life_state=%d life_state_known=%d frames=%d",
				index, userId, m_iDesiredTeam, classId, classMatches ? 1 : 0,
				desiredSpawnKnown ? desiredSpawn : -1, health, lifeState,
				lifeStateKnown ? 1 : 0, m_normalStart.spawnFrames);
			m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
		}
	}
}

void CBotEmpires::logNormalSpawnInventory() const
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || logger == nullptr ||
		engine == nullptr)
	{
		return;
	}

	const edict_t* activeWeapon = CClassInterface::getCurrentWeapon(m_pEdict);
	const char* activeName = activeWeapon != nullptr && !activeWeapon->IsFree() &&
		activeWeapon->GetClassName() != nullptr ? activeWeapon->GetClassName() :
		"unavailable";

	char ownedWeapons[1024] = {};
	const CBaseHandle* weaponHandles = CClassInterface::getWeaponList(m_pEdict);
	if (weaponHandles != nullptr)
	{
		for (int slot = 0; slot < MAX_WEAPONS; ++slot)
		{
			const int entryIndex = weaponHandles[slot].GetEntryIndex();
			if (entryIndex <= 0)
			{
				continue;
			}

			edict_t* weapon = INDEXENT(entryIndex);
			if (weapon == nullptr || weapon->IsFree() ||
				CClassInterface::getWeaponState(weapon) == WEAPON_NOT_CARRIED ||
				weapon->GetClassName() == nullptr)
			{
				continue;
			}

			if (ownedWeapons[0] != '\0')
			{
				std::strncat(ownedWeapons, ",", sizeof(ownedWeapons) -
					std::strlen(ownedWeapons) - 1);
			}
			std::strncat(ownedWeapons, weapon->GetClassName(),
				sizeof(ownedWeapons) - std::strlen(ownedWeapons) - 1);
		}
	}

	logger->Log(LogLevel::INFO,
		"Empires normal spawn inventory index=%d userid=%d active_weapon=%s owned_weapons=%s source=public_weapon_list",
		engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
		activeName, ownedWeapons[0] != '\0' ? ownedWeapons : "unavailable");
}

void CBotEmpires::resetNormalStartState()
{
	m_normalStart.teamStartComplete = false;
	m_normalStart.teamCommandPending = false;
	m_normalStart.teamStartFailed = false;
	m_normalStart.team = -1;
	m_normalStart.teamFrames = 0;
	m_normalStart.teamDeadline = 0.0f;
	m_normalStart.teamEdict = nullptr;
	m_normalStart.classStartComplete = false;
	m_normalStart.classCommandPending = false;
	m_normalStart.classStartFailed = false;
	m_normalStart.cls = -1;
	m_normalStart.classFrames = 0;
	m_normalStart.classDeadline = 0.0f;
}

// Stand up after a revive (see suppressBotThink). Height = the player's collision box height:
// standing about 72, ducked 36; lying is what the log shows (height0).
void CBotEmpires::tickEmpiresReviveGetUp()
{
	if (m_revive.getUpSince < 0.0f || engine == nullptr || m_pEdict == nullptr)
		return;
	if (!CBotGlobals::entityIsAlive(m_pEdict))
	{
		m_revive.getUpSince = -1.0f;
		return;
	}
	const float now = engine->Time();
	const float t = now - m_revive.getUpSince;
	ICollideable* box = m_pEdict->GetCollideable();
	const float height = box != nullptr ? box->OBBMaxs().z - box->OBBMins().z : -1.0f;
	// dev_revive 26.11.: the box is still 72 at the revive and drops to 16 (lying) right after it.
	if (m_revive.getUpHeight0 < 0.0f || height < m_revive.getUpHeight0)
		m_revive.getUpHeight0 = height; // lowest height seen
	const bool seenLying = m_revive.getUpHeight0 < 30.0f;
	if (m_revive.getUpStoodAt < 0.0f && seenLying && height >= 60.0f)
		m_revive.getUpStoodAt = t;
	const int mode = rcbot_empires_revive_getup.GetInt(); // 1 jump, 2 duck, 3 both (alternating)
	if (m_revive.getUpStoodAt < 0.0f && height < 60.0f && t >= 0.3f && now >= m_revive.getUpNextPress &&
		m_pButtons != nullptr)
	{
		const bool useDuck = mode == 2 || (mode == 3 && (m_revive.getUpPresses % 2) == 1);
		m_pButtons->tap(useDuck ? IN_DUCK : IN_JUMP);
		++m_revive.getUpPresses;
		m_revive.getUpNextPress = now + 0.5f;
	}
	if (t >= 6.0f || (m_revive.getUpStoodAt >= 0.0f && t >= m_revive.getUpStoodAt + 0.5f))
	{
		RCBOT_DIAG("[RCBOT2] revive getup userid=%d mode=%d min_height=%.0f height=%.0f stood_at=%.1f presses=%d\n",
			engine->GetPlayerUserId(m_pEdict), mode, m_revive.getUpHeight0, height, m_revive.getUpStoodAt,
			m_revive.getUpPresses);
		m_revive.getUpSince = -1.0f;
	}
}

void CBotEmpires::tickEmpiresDeadSquadLeadership()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsConnected() || !m_pPlayerInfo->IsFakeClient() ||
		m_pPlayerInfo->IsHLTV() || engine == nullptr || helpers == nullptr || gpGlobals == nullptr)
		return;

	if (g_empiresLeadActuationActive && !g_vacancyTransaction.active)
		(void)pollEmpiresSquadLeadActuation();

	const int team = m_pPlayerInfo->GetTeamIndex();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	int squad = -1;
	int position = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0 ||
		!readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position) || position != 0)
		return;

	const float now = gpGlobals->curtime;
	for (int i = 0; i < 8; ++i)
	{
		QueuedHumanSlRequest& req = s_queuedSlRequests[i];
		if (req.expiresAt <= now || req.team != team)
			continue;
		edict_t* human = CBotGlobals::playerByUserId(req.humanUserId);
		int humanSquad = 0;
		if (human == nullptr || human->IsFree() ||
			!readEmpiresEntityIntProperty(human, "m_iSquad", humanSquad) || humanSquad != squad)
			continue;
		char cmd[64] = {};
		snprintf(cmd, sizeof(cmd), "emp_make_lead %d\n", engine->IndexOfEdict(human));
		helpers->ClientCommand(m_pEdict, cmd);
		RCBOT_DIAG("[RCBOT2] human-chat sl-handoff from=%d to=%d squad=%d dead=%d\n",
			engine->GetPlayerUserId(m_pEdict), req.humanUserId, squad, isAlive() ? 0 : 1);
		req.expiresAt = 0.0f;
		return;
	}

	tickEmpiresSquadLeadershipPolicy();
}

bool CBotEmpires::suppressBotThink()
{
	// Observe before any Empires-specific think gate. Normal spawn and respawn
	// confirmation runs behind this gate, so observing only from modThink()
	// misses the dead state and cannot report the later alive transition.
	// Runtime Local Yielding ticks separately via EmpiresLocalYielding::Tick().
	EmpiresAnalysis::ObserveBot(this);
	tickEmpiresDeadSquadLeadership();

	// A kicked fake client can be replaced at the same edict address. Reset the
	// normal Empires state before the terminal path gate, using the engine user
	// id as the client-generation identity.
	if (m_pEdict != nullptr && engine != nullptr)
	{
		const int currentUserId = engine->GetPlayerUserId(m_pEdict);
		if (currentUserId > 0 && currentUserId != m_normalStart.lifecycleUserId)
		{
			if (m_normalStart.lifecycleUserId > 0)
				RCBotLocalYielding::ClearBot(m_normalStart.lifecycleUserId);
			m_normalStart.lifecycleUserId = currentUserId;
			m_normalStart.teamEdict = nullptr;
			// The full normal-state reset is performed by startGame() once the
			// null team-edict marker is observed.
			m_normalStart.startGameEntryLogged = false;
			m_normalStart.thinkObserverEntryLogged = false;
			logger->Log(LogLevel::INFO,
				"Empires normal lifecycle=new-client-generation userid=%d state-reset=1",
				currentUserId);
		}
	}

	if (CBotGlobals::entityIsAlive(m_pEdict) && !m_normalStart.deathEventPending)
		m_classSwitch.respawn = false;
	// A revive Engineer is on the way: stay dead (as a player waits in the spawn menu).
	// Revived during the hold: alive again, so no respawn (selection would move the bot).
	if (m_normalStart.deathEventPending && m_revive.holdActive && CBotGlobals::entityIsAlive(m_pEdict))
	{
		m_normalStart.deathEventPending = false;
		m_revive.holdActive = false;
		RCBOT_DIAG("[RCBOT2] revive revived-skip-respawn userid=%d\n", engine->GetPlayerUserId(m_pEdict));
		// Human test 26.11.: a player is revived lying and has to get up (duck or jump); the bot stayed
		// down and crawled on. Press the get-up keys for a few seconds and log whether it stood up.
		m_revive.getUpSince = rcbot_empires_revive_getup.GetInt() > 0 ? engine->Time() : -1.0f;
		m_revive.getUpNextPress = 0.0f;
		m_revive.getUpStoodAt = -1.0f;
		m_revive.getUpPresses = 0;
		m_revive.getUpHeight0 = -1.0f;
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_DUCK);
	}
	tickEmpiresReviveGetUp();
	if (m_normalStart.deathEventPending && holdRespawnForRevive())
	{
		m_revive.holdActive = true;
		return true;
	}
	m_revive.holdActive = false;
	tickEmpiresDeadSpawnValidation();
	if (beginNormalRespawn())
		return false;

	// During normal Empires spawn selection/confirmation, suppress the generic
	// bot loop as well. observeNormalSpawn() owns the bounded input sequence and
	// keeps navigation, combat and movement out of these frames.
	if (m_normalStart.spawnState != EmpiresNormalSpawnState::IDLE &&
		m_normalStart.spawnState != EmpiresNormalSpawnState::COMPLETE &&
		m_normalStart.spawnState != EmpiresNormalSpawnState::FAILED)
	{
		if (!m_normalStart.thinkObserverEntryLogged)
		{
			logger->Log(LogLevel::INFO,
				"Empires normal think observer entry index=%d userid=%d edict=%p state=%s",
				engine != nullptr && m_pEdict != nullptr ? engine->IndexOfEdict(m_pEdict) : -1,
				engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
				static_cast<void*>(m_pEdict), normalSpawnStateName(m_normalStart.spawnState));
			m_normalStart.thinkObserverEntryLogged = true;
		}
		observeNormalSpawn();
		// Do not submit UserCmds while the normal Empires client is waiting for
		// LIFE_RESPAWNABLE. The successful controller path remains input-free in
		// this interval; only the bounded attack/release confirmation below owns
		// UserCmd submission after readiness is observed.
		return true;
	}

	return false;
}

// Portable DT_SDKPlayer::m_flTimeToRespawn (+0x1428 fallback): respawn time gate of CEmpGameRules::FPlayerCanRespawn.
void SetEmpiresRespawnGate(edict_t* e, float until)
{
	if (float* ptr = static_cast<float*>(EmpiresFindEntityPropPtr(e, "m_flTimeToRespawn", 0x1428u)))
		*ptr = until;
}

bool CBotEmpires::startGame()
{
	if (m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		helpers == nullptr || engine == nullptr)
	{
		return false;
	}

	if (!m_normalStart.startGameEntryLogged)
	{
		logger->Log(LogLevel::INFO,
			"Empires normal startGame entry index=%d userid=%d edict=%p state=%s team_edict=%p team_complete=%d team_pending=%d class_complete=%d class_pending=%d controller=%s playerinfo=%s",
			engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
			static_cast<void*>(m_pEdict), normalSpawnStateName(m_normalStart.spawnState),
			static_cast<const void*>(m_normalStart.teamEdict), m_normalStart.teamStartComplete ? 1 : 0,
			m_normalStart.teamCommandPending ? 1 : 0, m_normalStart.classStartComplete ? 1 : 0,
			m_normalStart.classCommandPending ? 1 : 0, m_pController != nullptr ? "available" : "null",
			m_pPlayerInfo != nullptr ? "available" : "null");
		m_normalStart.startGameEntryLogged = true;
	}

	// A CBotEmpires slot can be reused after a fake client disconnects. Do not
	// carry the previous client's team-start state into the new edict.
	if (m_normalStart.teamEdict != m_pEdict)
	{
		m_normalStart.teamEdict = m_pEdict;
		m_normalStart.teamStartComplete = false;
		m_normalStart.teamCommandPending = false;
		m_normalStart.teamStartFailed = false;
		m_normalStart.team = -1;
		m_normalStart.teamFrames = 0;
		m_normalStart.teamDeadline = 0.0f;
		m_normalStart.classStartComplete = false;
		m_normalStart.classCommandPending = false;
		m_normalStart.classStartFailed = false;
		m_normalStart.loadoutRequested = false;
		m_normalStart.loadoutAccepted = false;
		m_normalStart.cls = -1;
		m_normalStart.classFrames = 0;
		m_normalStart.classDeadline = 0.0f;
		m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
		m_normalStart.spawn = -1;
		m_normalStart.spawnFrames = 0;
		m_normalStart.spawnDeadline = 0.0f;
		m_normalStart.spawnObserveDeadline = 0.0f;
		m_normalStart.spawnConfirmEarliestTime = 0.0f;
		m_normalStart.spawnExpectedIndex = -1;
		m_normalStart.spawnExpectedUserId = -1;
		m_normalStart.spawnExpectedEdict = nullptr;
		m_normalStart.spawnSelectionEdict = nullptr;
		m_normalStart.spawnEligibilityLogged = false;
		m_normalStart.spawnLastLifeStateKnown = false;
		m_normalStart.spawnLastLifeState = -1;
		m_normalStart.spawnLastTimerKnown = false;
		m_normalStart.spawnLastTimer = 0.0f;
		m_normalStart.deathEventPending = false;
		m_footCombat.approachTarget = nullptr;
		m_footCombat.approachTaskIssued = false;
		m_footCombat.lastEnemyObscured = false;
		m_footCombat.lastEnemySearchActive = false;
		m_footCombat.lastEnemySearchTaskLogged = false;
		m_squad.observed = -1;
		m_squad.positionObserved = -1;
		m_squad.leaderObserved = false;
		m_squad.leaderKnownObserved = false;
		m_squad.nextActionTime = 0.0f;
		m_squad.joinAttempts = 0;
		resetEmpiresSquadGoalState();
		m_footCombat.engaged = false;
		m_engSupport.taskIssued = false;
		m_engSupport.nearby = false;
		m_engSupport.buildingIndex = -1;
		m_engSupport.waypoint = -1;
		m_engSupport.rejectedBuildingIndex = -1;
		m_engSupport.rejectedWaypoint = -1;
		m_engSupport.waypointOrigin = vec3_origin;
		m_engSupport.nextTime = 0.0f;
		m_engSupport.rejectedUntil = 0.0f;
		m_mortar.state = EmpiresMortarActionState::IDLE;
		m_mortar.team = -1;
		m_mortar.expectedIndex = -1;
		m_mortar.expectedUserId = -1;
		m_mortar.expectedEdict = nullptr;
		m_mortar.weapon = nullptr;
		m_mortar.shellBaseline = 0;
		m_mortar.shellIndex = -1;
		m_mortar.ammoBefore = -1;
		m_mortar.ammoAfter = -1;
		m_mortar.frames = 0;
		m_mortar.postureLogged = false;
		m_mortar.attackLogged = false;
		m_mortar.releaseLogged = false;
		m_mortar.deadline = 0.0f;
		m_mortar.shellDeadline = 0.0f;
		m_engRepairAction.state = EmpiresEngineerRepairActionState::IDLE;
		m_engRepairAction.team = -1;
		m_engRepairAction.expectedIndex = -1;
		m_engRepairAction.expectedUserId = -1;
		m_engRepairAction.expectedEdict = nullptr;
		m_engRepairAction.building = nullptr;
		m_engRepairAction.buildingIndex = -1;
		m_engRepairAction.healthBefore = -1;
		m_engRepairAction.healthLast = -1;
		m_engRepairAction.maxHealth = -1;
		m_engRepairAction.frames = 0;
		m_engRepairAction.deadline = 0.0f;
		m_engRepairAction.requireFullHealth = false;
		m_engRepairAction.progressLogged = false;
		m_engRepairAction.resetContactTracking(0.0f);
		m_mortar.aimRequested = false;
		m_mortar.aimTargetWaypoint = -1;
		m_mortar.aimTarget = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
		m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimComputed = false;
		m_mortar.aimViewApplied = false;
		m_mortar.aimTrajectorySamples = 0;
		m_mortar.aimLastSampleTime = 0.0f;
		m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
		m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	}

	const int currentTeam = m_pPlayerInfo->GetTeamIndex();
	if (currentTeam != EMP_TEAM_NF && currentTeam != EMP_TEAM_BE)
	{
		if (m_normalStart.teamStartFailed)
			return false;

		if (m_normalStart.teamCommandPending)
		{
			++m_normalStart.teamFrames;
			if (currentTeam == m_normalStart.team)
			{
				m_normalStart.teamStartComplete = true;
				m_normalStart.teamCommandPending = false;
				logger->Log(LogLevel::INFO,
					"Empires normal bot lifecycle=team-confirmed index=%d team=%d frames=%d",
					engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.teamFrames);
			}
			else if (engine->Time() >= m_normalStart.teamDeadline)
			{
				m_normalStart.teamCommandPending = false;
				m_normalStart.teamStartFailed = true;
				logger->Log(LogLevel::ERROR,
					"Empires normal bot lifecycle=team-failed index=%d requested_team=%d team_after=%d frames=%d",
					engine->IndexOfEdict(m_pEdict), m_normalStart.team, currentTeam,
					m_normalStart.teamFrames);
			}
			return false;
		}

		int requestedTeam = m_iDesiredTeam;
		if (requestedTeam != EMP_TEAM_NF && requestedTeam != EMP_TEAM_BE)
		{
			requestedTeam = CBotGlobals::numPlayersOnTeam(EMP_TEAM_BE, false) <=
				CBotGlobals::numPlayersOnTeam(EMP_TEAM_NF, false) ?
				EMP_TEAM_BE : EMP_TEAM_NF;
		}

		char command[32];
		snprintf(command, sizeof(command), "jointeam %d\n", requestedTeam);
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=team-requested index=%d requested_team=%d team_before=%d command=%s",
			engine->IndexOfEdict(m_pEdict), requestedTeam, currentTeam, command);

		// A fake client spawns alive in Unassigned (CEmpPlayer::Spawn puts team 0 at an
		// emp_info_map_overview), and CBasePlayer::ChangeTeam 0x7eea75 kills every player whose
		// m_lifeState is not LIFE_DEAD ("committed suicide" on join, plus emp_sv_respawn_penalty).
		// Humans are made dead observers in FinishClientPutInServer 0x624900, which skips bots:
		// mark the bot dead the same way before joining (RE spawn.md, expert 2026-11-15).
		if (currentTeam == 0)
		{
			CClassInterfaceValue lifeProp("CEmpPlayer", "m_lifeState", 0);
			lifeProp.findOffset();
			byte* life = lifeProp.getBytePointer(m_pEdict);
			if (life != nullptr && *life == 0)
			{
				*life = 2; // LIFE_DEAD
				// pl.deadflag: SendProp offset, else CBasePlayer +0xa38 (FinishClientPutInServer) on
				// the known binary.
				unsigned deadOffset = 0;
				ServerClass* cls = m_pEdict->GetNetworkable() != nullptr ? m_pEdict->GetNetworkable()->GetServerClass() : nullptr;
				if (cls == nullptr || !UTIL_FindSendPropInfo(cls, "deadflag", &deadOffset) || deadOffset == 0)
					deadOffset = EmpiresBinaryOffsetsTrusted() ? 0xa38u : 0u;
				CBaseEntity* base = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
				if (deadOffset != 0 && base != nullptr)
					*(reinterpret_cast<char*>(base) + deadOffset) = 1;
				m_pEdict->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
				logger->Log(LogLevel::INFO,
					"Empires normal bot lifecycle=join-dead index=%d deadflag_offset=0x%x",
					engine->IndexOfEdict(m_pEdict), deadOffset);
			}
		}

		// EngiBots (paid for by a commander) and bots with an explicit team request bypass
		// CEmpPlayer::JoinTeam's CEmpTeam::CanJoin team-balance check (which otherwise flips
		// the bot to the opposite team when one side has more players) via IPlayerInfo::ChangeTeam,
		// calling CEmpPlayer::ChangeTeam directly on both Linux and Windows.
		const bool forceExplicitTeam = EmpiresIsEngibot(m_pEdict) ||
			(m_iDesiredTeam == EMP_TEAM_NF || m_iDesiredTeam == EMP_TEAM_BE);
		IPlayerInfo* joinInfo = (forceExplicitTeam && playerinfomanager != nullptr) ?
			playerinfomanager->GetPlayerInfo(m_pEdict) : nullptr;
		if (joinInfo != nullptr)
		{
			joinInfo->ChangeTeam(requestedTeam);
		}
		else
		{
			// Public Empires command route for auto-balanced bots. Only team selection is
			// performed here; class, loadout and spawn are separate stages.
			helpers->ClientCommand(m_pEdict, command);
		}
		// The dead bot on its new team is respawnable at once: PlayerDeathThink runs
		// CEmpGameRules::FPlayerCanRespawn 0x39a4f0, which takes a ticket (tickets_balance -1.0,
		// 0x39aba6) although the class/spawn stages have not run and the spawn fails, then the real
		// spawn takes a second one (trace 20261126-1323: 200->199 at team-confirmed, ->198 at spawn).
		// Hold its respawn gate (+0x1428, checked at 0x39a576 before any ticket code) until
		// emp_spawn_select releases it.
		SetEmpiresRespawnGate(m_pEdict, (gpGlobals != nullptr ? gpGlobals->curtime : engine->Time()) + 5.0f);
		m_normalStart.teamCommandPending = true;
		m_normalStart.team = requestedTeam;
		m_normalStart.teamFrames = 0;
		m_normalStart.teamDeadline = engine->Time() + 3.0f;
		return false;
	}

	if (!m_normalStart.teamStartComplete)
	{
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=team-confirmed index=%d team=%d",
			engine->IndexOfEdict(m_pEdict), currentTeam);
	}
	m_normalStart.teamStartComplete = true;
	m_normalStart.teamCommandPending = false;
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::FAILED)
	{
		// The 4 s result window can expire before the next respawn wave; Empires spawns the bot
		// later anyway (rainbowroad: 11 of 22 bots idle for up to 490 s). A bot that is alive
		// with its requested class has simply spawned late: continue as after COMPLETE.
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(m_pEdict) : nullptr;
		int classId = -1;
		bool classDesired = false;
		bool classDesiredKnown = false;
		const char* classPropertyName = nullptr;
		const bool classKnown = readEmpiresClass(m_pEdict, classId, classDesired,
			classDesiredKnown, classPropertyName);
		const bool validPlayableClass = classKnown && classId >= EMP_CLASS_SCOUT && classId <= EMP_CLASS_ENGINEER;
		if (info != nullptr && !info->IsDead() && info->GetHealth() > 0 &&
			(classKnown && (classId == m_iDesiredClass || validPlayableClass)))
		{
			if (classId != m_iDesiredClass)
			{
				RCBOT_DIAG("[RCBOT2] normal-spawn class-mismatch-alive userid=%d actual=%d desired=%d\n",
					engine->GetPlayerUserId(m_pEdict), classId, m_iDesiredClass);
				m_iDesiredClass = classId;
			}
			m_normalStart.spawnState = EmpiresNormalSpawnState::COMPLETE;
			m_normalStart.spawnExcludeId = -1;
			m_normalStart.spawnRetryCount = 0;
			m_normalStart.spawnRetryAfter = 0.0f;
			logger->Log(LogLevel::INFO,
				"Empires normal spawn recovered-alive index=%d userid=%d class=%d health=%d",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict), classId, info->GetHealth());
		}
		else
		{
			// Clean fallback (5.24): if the selected spawn (e.g. APC or forward barracks) was
			// rejected or destroyed before respawn, exclude it and retry the next available spawn.
			const float now = engine->Time();
			if (now < m_normalStart.spawnRetryAfter)
				return false;
			if (m_normalStart.spawnRetryCount < 3)
			{
				m_normalStart.spawnExcludeId = m_normalStart.spawn;
				++m_normalStart.spawnRetryCount;
			}
			else
			{
				m_normalStart.spawnExcludeId = -1;
				m_normalStart.spawnRetryCount = 0;
				m_normalStart.spawnRetryAfter = now + 5.0f;
				return false;
			}
			m_normalStart.spawnState = EmpiresNormalSpawnState::IDLE;
			m_normalStart.spawn = -1;
			m_normalStart.spawnFrames = 0;
		}
	}
	if (m_normalStart.spawnState == EmpiresNormalSpawnState::COMPLETE)
	{
		// Spawn completion returns directly to the ordinary Empires task loop.
		return CBot::startGame();
	}

	// Default/quota bots created without an explicit class (/botmenu, min_bots/max_bots, or
	// "rcbotd addbot" with no class arg) pick an initial class applying engineer_quota and
	// balanced class ratios right from spawn 0 (TODO 42: fixes parity bug in `(index+team)&3`).
	{
		EmpiresTeamDirector::InitialClassInput initIn;
		EmpiresTeamDirector::ParseAllowedClassesMask(rcbot_empires_allowed_classes.GetString(), initIn.allowed);
		if (m_iDesiredClass < EMP_CLASS_SCOUT || m_iDesiredClass > EMP_CLASS_ENGINEER ||
			!initIn.allowed[m_iDesiredClass])
		{
			initIn.engineerQuotaSetting = rcbot_empires_engineer_quota.GetInt();
			initIn.engineerMaxSharePct = rcbot_empires_engineer_max_share.GetInt();
			bool teamHasCommander = false;
			if (gpGlobals != nullptr && playerinfomanager != nullptr)
			{
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* e = engine->PEntityOfEntIndex(i);
					if (e == nullptr || e->IsFree() || e == m_pEdict || EmpiresIsEngibot(e))
						continue;
					IPlayerInfo* info = playerinfomanager->GetPlayerInfo(e);
					if (info == nullptr || !info->IsConnected() || info->IsHLTV())
						continue;
					CBot* otherBot = info->IsFakeClient() ? CBots::getBotPointer(e) : nullptr;
					CBotEmpires* otherEmp = otherBot != nullptr ? static_cast<CBotEmpires*>(otherBot) : nullptr;
					int pTeam = info->GetTeamIndex();
					if (pTeam != EMP_TEAM_NF && pTeam != EMP_TEAM_BE && otherEmp != nullptr)
						pTeam = otherEmp->m_iDesiredTeam;
					if (pTeam != currentTeam)
						continue;
					++initIn.totalPlayers;
					bool isCmd = false;
					if (CEmpiresMod::readCommanderFlag(e, isCmd) && isCmd)
					{
						teamHasCommander = true;
						continue;
					}
					int cls = -1;
					bool desired = false, desiredKnown = false;
					const char* prop = nullptr;
					readEmpiresClass(e, cls, desired, desiredKnown, prop);
					if (otherEmp != nullptr)
					{
						if (otherEmp->empiresPlannedClass() >= EMP_CLASS_SCOUT &&
							otherEmp->empiresPlannedClass() <= EMP_CLASS_ENGINEER)
							cls = otherEmp->empiresPlannedClass();
						else if (cls < EMP_CLASS_SCOUT || cls > EMP_CLASS_ENGINEER)
							cls = otherEmp->getDesiredClass();
					}
					if (cls >= EMP_CLASS_SCOUT && cls <= EMP_CLASS_ENGINEER)
						++initIn.counts[cls];
				}
			}
			initIn.needAutoCommander = rcbot_empires_auto_commander.GetBool() && !teamHasCommander;
			m_iDesiredClass = EmpiresTeamDirector::ChooseInitialAutoClass(initIn);
			RCBOT_DIAG("[RCBOT2] initial-auto-class userid=%d team=%d class=%d players=%d eng=%d need_cmd=%d\n",
				engine->GetPlayerUserId(m_pEdict), currentTeam, m_iDesiredClass,
				initIn.totalPlayers, initIn.counts[EMP_CLASS_ENGINEER], initIn.needAutoCommander ? 1 : 0);
		}
	}
	if (m_normalStart.classStartComplete)
	{
		// The class stage is complete, but the normal bot must still follow the
		// public Empires spawn-selection and respawn-confirmation path.
		if (!m_normalStart.loadoutAccepted)
		{
			// Match the final two public client commands issued by the normal
			// loadout/spawn UI. This is particularly important on the tutorial
			// map: its tutorial spawn controller does not advance from the
			// loadout screen on emp_spawn_select alone.
			helpers->ClientCommand(m_pEdict, "acceptLoadout\n");
			helpers->ClientCommand(m_pEdict, "emp_map_spawn\n");
			m_normalStart.loadoutAccepted = true;
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=loadout-accepted index=%d team=%d command_order=acceptLoadout,emp_map_spawn public-client-command=1",
				engine->IndexOfEdict(m_pEdict), currentTeam);
			return false;
		}
		if (m_normalStart.spawnState == EmpiresNormalSpawnState::IDLE)
		{
			// Do not spawn before the round/commander countdown ends: keep respawn gate held
			// while in pre-game/vote phase (bots have already joined teams so ThinkPregame advances).
			if (EmpiresIsPreGameCountdown())
			{
				SetEmpiresRespawnGate(m_pEdict, (gpGlobals != nullptr ? gpGlobals->curtime : engine->Time()) + 1.0f);
				return false;
			}
			int spawnId = -1;
			edict_t* spawnEdict = nullptr;
			if (!resolveEmpiresLiveSpawnId(currentTeam, spawnId, spawnEdict))
			{
				logger->Log(LogLevel::ERROR,
					"Empires normal spawn result=FAILED reason=no-public-spawnpoint team=%d index=%d",
					currentTeam, engine->IndexOfEdict(m_pEdict));
				m_normalStart.spawnState = EmpiresNormalSpawnState::FAILED;
				return false;
			}

			char command[64];
			snprintf(command, sizeof(command), "emp_spawn_select %d\n", spawnId);
			SetEmpiresRespawnGate(m_pEdict, 0.0f); // release the hold set at jointeam
			logger->Log(LogLevel::INFO,
				"Empires normal spawn request index=%d userid=%d team=%d class=%d spawn_id=%d spawn_edict=%p command=%s",
				engine->IndexOfEdict(m_pEdict), engine->GetPlayerUserId(m_pEdict),
				currentTeam, m_iDesiredClass, spawnId, static_cast<void*>(spawnEdict), command);
			helpers->ClientCommand(m_pEdict, command);

			m_normalStart.spawnState = EmpiresNormalSpawnState::SPAWNPOINT_REQUESTED;
			m_normalStart.spawn = spawnId;
			m_normalStart.spawnSelectionEdict = spawnEdict;
			m_normalStart.spawnEligibilityLogged = false;
			m_normalStart.spawnFrames = 0;
			m_normalStart.spawnDeadline = engine->Time() + kNormalSpawnSelectionTimeout;
			m_normalStart.spawnExpectedIndex = engine->IndexOfEdict(m_pEdict);
			m_normalStart.spawnExpectedUserId = engine->GetPlayerUserId(m_pEdict);
			m_normalStart.spawnExpectedEdict = m_pEdict;
			m_normalStart.spawnLastLifeStateKnown = false;
			m_normalStart.spawnLastLifeState = -1;
			m_normalStart.spawnLastTimerKnown = false;
			m_normalStart.spawnLastTimer = 0.0f;
			return false;
		}

		return false;
	}

	int currentClass = -1;
	bool classDesired = false;
	bool classDesiredKnown = false;
	const char* classPropertyName = nullptr;
	const bool classReadable = readEmpiresClass(m_pEdict, currentClass, classDesired,
		classDesiredKnown, classPropertyName);
	if (!classReadable)
	{
		if (m_normalStart.classCommandPending && engine->Time() >= m_normalStart.classDeadline)
		{
			m_normalStart.classCommandPending = false;
			m_normalStart.classStartFailed = true;
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-failed index=%d requested_class=%d reason=dynamic-class-readback-unavailable",
				engine->IndexOfEdict(m_pEdict), m_normalStart.cls);
		}
		return false;
	}

	const int requestedClass = m_iDesiredClass;
	if (m_normalStart.classStartFailed)
		return false;

	if (m_normalStart.classCommandPending)
	{
		++m_normalStart.classFrames;
		// Empires exposes class_desired as an acknowledgement of the request,
		// not as proof that the player class has been applied.  The previous
		// normal path advanced with m_iEmpClass=5 and class_desired=1, then
		// selected a spawn before the server had an applied infantry class.
		const bool classAccepted = currentClass == m_normalStart.cls;
		if (classAccepted && m_normalStart.classFrames >= 2)
		{
			m_normalStart.classStartComplete = true;
			m_normalStart.classCommandPending = false;
			int appliedSidearm = -1;
			int appliedPrimary = -1;
			int appliedGrenade = -1;
			int appliedEquipment = -1;
			bool sidearmDesired = false;
			bool primaryDesired = false;
			bool grenadeDesired = false;
			bool equipmentDesired = false;
			const bool sidearmKnown = readEmpiresIntProperty(
				m_pEdict, "m_iSidearmWeapon", appliedSidearm);
			const bool primaryKnown = readEmpiresIntProperty(
				m_pEdict, "m_iPrimaryWeapon", appliedPrimary);
			const bool grenadeKnown = readEmpiresIntProperty(
				m_pEdict, "m_iGrenade", appliedGrenade);
			const bool equipmentKnown = readEmpiresIntProperty(
				m_pEdict, "m_iEquipment", appliedEquipment);
			const bool sidearmDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bSidearmWeaponDesired", sidearmDesired);
			const bool primaryDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bPrimaryWeaponDesired", primaryDesired);
			const bool grenadeDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bGrenadeDesired", grenadeDesired);
			const bool equipmentDesiredKnown = readEmpiresBoolProperty(
				m_pEdict, "m_bEquipmentDesired", equipmentDesired);
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-confirmed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=%d dead=%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.cls, currentClass,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
				m_normalStart.classFrames, m_pPlayerInfo->IsDead() ? 1 : 0);
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-loadout-readback index=%d class=%d class_desired=%d sidearm=%d/%d sidearm_desired=%d/%d primary=%d/%d primary_desired=%d/%d grenade=%d/%d grenade_desired=%d/%d equipment=%d/%d equipment_desired=%d/%d",
				engine->IndexOfEdict(m_pEdict), currentClass, classDesired ? 1 : 0,
				appliedSidearm, sidearmKnown ? 1 : 0, sidearmDesired ? 1 : 0,
				sidearmDesiredKnown ? 1 : 0, appliedPrimary, primaryKnown ? 1 : 0,
				primaryDesired ? 1 : 0, primaryDesiredKnown ? 1 : 0,
				appliedGrenade, grenadeKnown ? 1 : 0, grenadeDesired ? 1 : 0,
				grenadeDesiredKnown ? 1 : 0, appliedEquipment, equipmentKnown ? 1 : 0,
				equipmentDesired ? 1 : 0, equipmentDesiredKnown ? 1 : 0);
			// Do not enter generic bot thinking yet. Spawn is a separate, not-yet-
			// implemented Empires lifecycle stage.
			return false;
		}

		if (engine->Time() >= m_normalStart.classDeadline)
		{
			m_normalStart.classCommandPending = false;
			m_normalStart.classStartFailed = true;
			logger->Log(LogLevel::ERROR,
				"Empires normal bot lifecycle=class-failed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=%d dead=%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, m_normalStart.cls, currentClass,
				classPropertyName != nullptr ? classPropertyName : "unavailable",
				classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
				m_normalStart.classFrames, m_pPlayerInfo->IsDead() ? 1 : 0);
		}
		return false;
	}

	if (currentClass == requestedClass)
	{
		m_normalStart.classStartComplete = true;
		logger->Log(LogLevel::INFO,
			"Empires normal bot lifecycle=class-confirmed index=%d team=%d requested_class=%d class_after=%d class_property=%s class_desired_known=%d class_desired=%d frames=0 dead=%d",
			engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass, currentClass,
			classPropertyName != nullptr ? classPropertyName : "unavailable",
			classDesiredKnown ? 1 : 0, classDesired ? 1 : 0,
			m_pPlayerInfo->IsDead() ? 1 : 0);
		return false;
	}

	char command[32];
	snprintf(command, sizeof(command), "changeclass %d\n", requestedClass);
	logger->Log(LogLevel::INFO,
		"Empires normal bot lifecycle=class-requested index=%d team=%d requested_class=%d class_before=%d class_property=%s class_desired_known=%d class_desired=%d command=%s dead=%d",
		engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass, currentClass,
		classPropertyName != nullptr ? classPropertyName : "unavailable",
		classDesiredKnown ? 1 : 0, classDesired ? 1 : 0, command,
		m_pPlayerInfo->IsDead() ? 1 : 0);

	// This is the current public Empires command route verified against the
	// server's ValidateLoadout(true) path.  A desired class alone is not
	// sufficient: the four loadout commands must follow changeclass, with
	// changeequipment as the final validation/commit trigger.
	helpers->ClientCommand(m_pEdict, command);
	int loadoutSeed = engine != nullptr ? (std::max)(0, engine->IndexOfEdict(m_pEdict) - 1) : 0;
	int lawlietVariant = -1;
	if (EmpiresLawlietForceGrenadeLoadout(currentTeam, requestedClass, lawlietVariant))
		loadoutSeed = lawlietVariant;
	const EmpiresLoadoutSpec* loadout =
		findEmpiresNormalLoadout(currentTeam, requestedClass, loadoutSeed);
	if (loadout != nullptr && !m_normalStart.loadoutRequested)
	{
		char loadoutCommand[32];
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changesidearm %d\n", loadout->sidearm);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changeprimary %d\n", loadout->primary);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changegrenade %d\n", loadout->grenade);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		snprintf(loadoutCommand, sizeof(loadoutCommand),
			"changeequipment %d\n", loadout->equipment);
		helpers->ClientCommand(m_pEdict, loadoutCommand);
		m_normalStart.loadoutRequested = true;
		if (requestedClass == EMP_CLASS_RIFLEMAN)
		{
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=rifleman-loadout-requested index=%d team=%d tuple=%d/%d/%d/%d",
				engine->IndexOfEdict(m_pEdict), currentTeam,
				loadout->sidearm, loadout->primary, loadout->grenade,
				loadout->equipment);
		}
		else
		{
			logger->Log(LogLevel::INFO,
				"Empires normal bot lifecycle=class-loadout-requested index=%d team=%d class=%d tuple=%d/%d/%d/%d",
				engine->IndexOfEdict(m_pEdict), currentTeam, requestedClass,
				loadout->sidearm, loadout->primary, loadout->grenade,
				loadout->equipment);
		}
	}
	m_normalStart.classCommandPending = true;
	m_normalStart.cls = requestedClass;
	m_normalStart.classFrames = 0;
	m_normalStart.classDeadline = engine->Time() + 3.0f;
	return false;
}

void CBotEmpires::freeMapMemory()
{
	// Entity indices are per map.
	m_classSwitch.pending = false;
	m_classSwitch.respawn = false;
	m_classSwitch.pendingClass = -1;
	m_navGoal.active = false;
	m_navGoal.holdUntil = 0.0f;
	m_navGoal.nextPick = 0.0f;
	m_navGoal.resumeEntity = -1;
	m_navGoal.resumeType = -1;
	m_navGoal.resumeUntil = 0.0f;
	m_normalStart.initialRolloutStaggered = false;
	m_normalStart.deadSpawnValidateNext = 0.0f;
	m_sniper.lastWeaponIndex = -1;
	m_sniper.zoomResetNextTap = 0.0f;
	m_commanderCam.focusValid = false;
	m_commanderCam.focusUntil = 0.0f;
	m_commanderCam.lastTick = 0.0f;
	m_commanderCam.posValid = false;
	m_commanderCam.applyPostMove = false;
	m_commanderCam.diagLogged = false;
	m_navGoal.quickDrops = 0;
	m_voidWatch.nextCheck = 0.0f;
	m_voidWatch.since = -1.0f;
	m_voidWatch.killed = false;
	for (EmpiresNavGoalAvoid& slot : m_navGoal.avoid)
		slot = EmpiresNavGoalAvoid();
	EmpiresLocalYielding::Reset();
	endEmpiresRecoveryEpisode("MAP_LIFECYCLE");
	g_empireSquadRuntimeShadow.Reset();
	g_empireSquadMoveRecipient.Reset();
	g_empireSquadMoveIdentityTracker = RCBotSquadOrder::SquadIdentityTracker();
	m_heal.patientHeld = false;
	m_humanHealWait.reset();
	m_seekMedic.userId = -1;
	m_seekMedic.nearSince = 0.0f;
	if (isEmpiresScoutBinocularActionActive())
		failEmpiresScoutBinocularAction("map-shutdown-before-action-complete");
	clearEmpiresSquadGoals();
	resetEmpiresSkirmishState(true);
	const int previousIndex = m_pEdict != nullptr && engine != nullptr ? engine->IndexOfEdict(m_pEdict) : -1;
	if (previousIndex > 0)
		EmpiresLawlietOnBotReset(previousIndex);
	CBot::freeMapMemory();
	for (int i = 0; i < RCBOT_MAXPLAYERS; ++i)
	{
		m_playerObs.state[i] =
			static_cast<int>(EmpiresPlayerObservation::UNKNOWN);
		m_playerObs.edict[i] = nullptr;
		m_playerObs.userId[i] = -1;
	}
	m_normalStart.deathEventPending = false;
	m_footCombat.approachTarget = nullptr;
	m_footCombat.approachTaskIssued = false;
	m_footCombat.lastEnemyObscured = false;
	m_footCombat.lastEnemySearchActive = false;
	m_footCombat.lastEnemySearchTaskLogged = false;
	m_squad.observed = -1;
	m_squad.positionObserved = -1;
	m_squad.leaderObserved = false;
	m_squad.leaderKnownObserved = false;
	m_squad.nextActionTime = 0.0f;
	m_squad.joinAttempts = 0;
	resetEmpiresSquadGoalState();
	m_footCombat.engaged = false;
	m_engSupport.taskIssued = false;
	m_engSupport.nearby = false;
	m_engSupport.resupplyTaskIssued = false;
	m_engSupport.buildingIndex = -1;
	m_engSupport.waypoint = -1;
	m_engSupport.rejectedBuildingIndex = -1;
	m_engSupport.rejectedWaypoint = -1;
	m_engSupport.resupplyWaypoint = -1;
	m_engSupport.waypointOrigin = vec3_origin;
	m_engSupport.resupplyWaypointOrigin = vec3_origin;
	m_engSupport.nextTime = 0.0f;
	m_engSupport.unbuiltAssistNext = 0.0f;
	m_engSupport.rejectedUntil = 0.0f;
	m_engSupport.nextResupplyTime = 0.0f;
	m_hurtCover.meshCoverUntil = 0;
	m_hurtCover.coverScheduleActive = false;
	m_capture.approachIssued = false;
	m_capture.holdIssued = false;
	m_capture.approachPoint = -1;
	m_capture.routeWaypoint = -1;
	m_capture.approachRetries = 0;
	m_capture.interruptionLatch.reset();
	clearEmpiresStartAnchorRecovery();
	m_capture.routeIssuedTime = -1.0f;
	m_capture.rejectedPoint = -1;
	m_capture.approachOrigin = vec3_origin;
	m_capture.approachStartOrigin = vec3_origin;
	m_capture.nextApproachTime = 0.0f;
	m_capture.nextApproachProgressLogTime = 0.0f;
	m_capture.holdDeadline = 0.0f;
	m_capture.rejectedUntil = 0.0f;
	m_mine.nextLastKnownTime = 0.0f;
	m_mortar.nextVisibleTime = 0.0f;
	m_mortar.state = EmpiresMortarActionState::IDLE;
	m_mortar.team = -1;
	m_mortar.expectedIndex = -1;
	m_mortar.expectedUserId = -1;
	m_mortar.expectedEdict = nullptr;
	m_mortar.weapon = nullptr;
	m_mortar.shellBaseline = 0;
	m_mortar.shellIndex = -1;
	m_mortar.ammoBefore = -1;
	m_mortar.ammoAfter = -1;
	m_mortar.frames = 0;
	m_mortar.postureLogged = false;
	m_mortar.attackLogged = false;
	m_mortar.releaseLogged = false;
	m_mortar.deadline = 0.0f;
	m_mortar.shellDeadline = 0.0f;
	m_mine.state = EmpiresMineActionState::IDLE;
	m_mine.team = -1;
	m_mine.expectedIndex = -1;
	m_mine.expectedUserId = -1;
	m_mine.expectedEdict = nullptr;
	m_mine.weapon = nullptr;
	m_mine.projectileBaseline = 0;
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
	m_mine.deadline = 0.0f;
	m_mine.projectileDeadline = 0.0f;
	m_engRepairAction.state = EmpiresEngineerRepairActionState::IDLE;
	m_engRepairAction.team = -1;
	m_engRepairAction.expectedIndex = -1;
	m_engRepairAction.expectedUserId = -1;
	m_engRepairAction.expectedEdict = nullptr;
	m_engRepairAction.building = nullptr;
	m_engRepairAction.buildingIndex = -1;
	m_engRepairAction.healthBefore = -1;
	m_engRepairAction.healthLast = -1;
	m_engRepairAction.maxHealth = -1;
	m_engRepairAction.frames = 0;
	m_engRepairAction.deadline = 0.0f;
	m_engRepairAction.requireFullHealth = false;
	m_engRepairAction.progressLogged = false;
	m_engRepairAction.resetContactTracking(0.0f);
	m_engBuildAction.state = EmpiresEngineerBuildActionState::IDLE;
	m_engBuildAction.team = -1;
	m_engBuildAction.item = 1;
	m_engBuildAction.expectedIndex = -1;
	m_engBuildAction.expectedUserId = -1;
	m_engBuildAction.expectedEdict = nullptr;
	m_engBuildAction.targetWaypoint = -1;
	m_engBuildAction.baselineTurrets = 0;
	m_engBuildAction.baselineMaxIndex = -1;
	m_engBuildAction.resultIndex = -1;
	m_engBuildAction.frames = 0;
	m_engBuildAction.commandRequested = false;
	m_engBuildAction.completionCommandRequested = false;
	m_engBuildAction.attackSubmitted = false;
	m_engBuildAction.baselineLogged = false;
	m_engBuildAction.selectionLogged = false;
	m_engBuildAction.resultObservedLogged = false;
	m_engBuildAction.requireFullHealth = false;
	m_engBuildAction.target = vec3_origin;
	m_engBuildAction.deadline = 0.0f;
	m_engResupplyAction.state =
		EmpiresEngineerResupplyActionState::IDLE;
	m_engResupplyAction.team = -1;
	m_engResupplyAction.expectedIndex = -1;
	m_engResupplyAction.expectedUserId = -1;
	m_engResupplyAction.expectedEdict = nullptr;
	m_engResupplyAction.source = nullptr;
	m_engResupplyAction.sourceIndex = -1;
	m_engResupplyAction.sourceOrigin = vec3_origin;
	m_engResupplyAction.ammoType = -1;
	m_engResupplyAction.ammoBefore = -1;
	m_engResupplyAction.ammoLast = -1;
	m_engResupplyAction.clipBefore = -1;
	m_engResupplyAction.clipLast = -1;
	m_engResupplyAction.frames = 0;
		m_engResupplyAction.useSubmitted = false;
		m_engResupplyAction.useInputLogged = false;
		m_engResupplyAction.usePreRunLogged = false;
		m_engResupplyAction.useProcessedLogged = false;
	m_engResupplyAction.useTraceBlockedLogged = false;
	m_engResupplyAction.baselineLogged = false;
	m_engResupplyAction.depletionAttackSubmitted = false;
	m_engResupplyAction.depletionReadinessLogged = false;
	m_engResupplyAction.depletionReloadSubmitted = false;
	m_engResupplyAction.depletionComplete = false;
	m_engResupplyAction.depletionOnly = false;
	m_engResupplyAction.deadline = 0.0f;
	m_mortar.aimRequested = false;
	m_mortar.aimTargetWaypoint = -1;
	m_mortar.aimTarget = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimAngles = QAngle(0.0f, 0.0f, 0.0f);
	m_mortar.aimLaunchOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimComputed = false;
	m_mortar.aimViewApplied = false;
	m_mortar.aimTrajectorySamples = 0;
	m_mortar.aimLastSampleTime = 0.0f;
	m_mortar.aimFirstShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	m_mortar.aimLastShellOrigin = Vector(0.0f, 0.0f, 0.0f);
	// Orders and timers of the old map: entity indices and gpGlobals->curtime
	// deadlines mean nothing on the next map. Initial values as in the header.
	m_vehicle = EmpiresVehicleBrain();
	m_killSpawn.nextCheck = 0.0f;
	m_killSpawn.last = -1.0e9f;
	m_killSpawn.nextBlockLog = 0.0f;
	m_killSpawn.id = -1;
	m_killSpawn.idUntil = 0.0f;
	m_killSpawn.missed = false;
	m_commanderEntry.stage = 0;
	m_commanderEntry.userId = -1;
	m_commanderEntry.vehicle = nullptr;
	m_commanderEntry.deadline = 0.0f;
	m_commanderEntry.spot = Vector(0.0f, 0.0f, 0.0f);
	m_commanderEntry.nextReplan = 0.0f;
	m_commanderBuild.stage = 0;
	m_commanderBuild.target = nullptr;
	m_commanderBuild.deadline = 0.0f;
	m_commanderBuild.driveGoal = Vector(0.0f, 0.0f, 0.0f);
	m_commanderBuild.buildTurret = false;
	m_commanderBuild.turretStarted = false;
	m_commanderBuild.hunt = false;
	m_commanderBuild.siteDrive = false;
	m_commanderBuild.huntZone = 0.0f;
	m_commanderEconomy = CommanderEconomyState();
	m_guardOrder.nextCheck = 0.0f;
	m_guardOrder.loggedTarget = -1;
	m_buildAssign.stage = 0;
	m_buildAssign.attempts = 0;
	m_buildAssign.building = nullptr;
	m_buildAssign.start = 0.0f;
	m_buildAssign.nextTry = 0.0f;
	m_buildAssign.spot = Vector(0.0f, 0.0f, 0.0f);
	m_buildAssign.nextLog = 0.0f;
	m_buildAssign.kitAim = Vector(0.0f, 0.0f, 0.0f);
	m_buildAssign.resetSectorState();
	m_buildAssign.mapBrushScanAt = 0.0f;
	m_buildAssign.mapBrushCooldowns.Clear();
	m_revive.target = 0;
	m_revive.retries.clear();
	m_revive.until = 0.0f;
	m_revive.nextNav = 0.0f;
	m_revive.sent = 0.0f;
	m_revive.kitWork = false;
	m_revive.nextSearch = 0.0f;
	m_revive.nextLog = 0.0f;
	m_revive.deathTime = 0.0f;
	m_revive.holdLogged = false;
	m_revive.holdActive = false;
	m_turretBuild.refinery = 0;
	m_turretBuild.attempt = 0;
	m_turretBuild.building = 0;
	m_turretBuild.buildItem = 1;
	m_turretBuild.assignRejects = 0;
	m_turretBuild.armed = false;
	m_turretHandoff = EmpiresTurretBuildHandoff();
	m_ammoCrate.stage = 0;
	m_ammoCrate.vehicle = -1;
	m_ammoCrate.receiverUserId = -1;
	m_ammoCrate.tries = 0;
	m_ammoCrate.nextSearch = 0.0f;
	m_heal.target = 0;
	m_heal.targetUserId = -1;
	m_heal.skipUserId = -1;
	m_useBuild.target = 0;
	m_heal.nextSearch = 0.0f;
	m_heal.attacking = false;
	m_wreckClear.target = 0;
	m_wreckClear.lastHp = -1;
	m_wreckClear.bay = false;
	m_wreckClear.attacking = false;
	m_wreckClear.progressLogged = false;
	m_wreckClear.nextSearch = 0.0f;
	m_wreckClear.nextNav = 0.0f;
	m_wreckClear.progressAt = 0.0f;
	m_wreckClear.bestDist = 1.0e9f;
	m_wreckClear.bayEnemyNextNav = 0.0f;
	m_turretBuild.spot = vec3_origin;
	m_turretBuild.yaw = 0.0f;
	m_turretBuild.until = 0.0f;
	m_turretBuild.nextNav = 0.0f;
	m_turretBuild.nextSearch = 0.0f;
	m_turretBuild.nextLog = 0.0f;
	m_footCombat.lastSpotTarget = nullptr;
	m_footCombat.nextSpotTime = 0.0f;
	m_navGoal.type = -1;
	m_navGoal.entity = -1;
	m_navGoal.origin = Vector(0, 0, 0);
	m_navGoal.start = 0.0f;
	m_navGoal.deadline = 0.0f;
	m_navGoal.arrivedAtCapture = false;
	m_navGoal.retries = 0;
	m_navGoal.attempts = 0;
	m_navGoal.defendHoldEntity = -1;
	m_navGoal.defendHoldOrigin = vec3_origin;
	m_navGoal.defendMineNext = 0.0f;
	m_navGoal.defendMineAimUntil = 0.0f;
	m_navGoal.defendMineFullLogged = false;
	m_navGoal.resumeEntity = -1;
	m_navGoal.resumeType = -1;
	m_navGoal.resumeUntil = 0.0f;
	m_hurtCover.lastHealth = 0;
	m_turretThreat.entity = 0;
	m_turretThreat.origin = vec3_origin;
	m_turretThreat.range = 0.0f;
	m_turretThreat.level = 1;
	m_turretThreat.until = 0.0f;
	m_turretThreat.retreatPending = false;
	m_turretThreat.retreating = false;
	m_turretThreat.retreatIsLosCover = false;
	m_turretThreat.retreatPoint = vec3_origin;
	m_turretThreat.retreatDeadline = 0.0f;
	m_turretThreat.proactiveCheckAt = 0.0f;
	m_turretThreat.proactiveCooldownUntil = 0.0f;
	m_turretThreat.hitBy = nullptr;
	m_turretThreat.fireTarget = nullptr;
	m_turretAttack.rocketTarget = nullptr;
	m_turretAttack.rocketWeapon = nullptr;
	m_turretAttack.rocketAim = QAngle(0.0f, 0.0f, 0.0f);
	m_turretAttack.rocketUntil = 0.0f;
	m_turretAttack.rocketAmmoType = -1;
	m_turretAttack.rocketAmmo = 0;
	m_turretAttack.rocketHealth = 0;
	m_turretAttack.rocketFired = false;
	m_turretAttack.rocketApproach = false;
	m_turretAttack.rocketIsThreat = false;
	m_rpg = EmpiresRpgState();
	m_buildingAttack.next = 0.0f;
	m_buildingAttack.target = nullptr;
	m_buildingAttack.mode = 0;
	m_buildingAttack.until = 0.0f;
	m_buildingAttack.readyAt = 0.0f;
	m_buildingAttack.pressUntil = 0.0f;
	m_seismic.active = false;
	m_seismic.running = false;
	m_seismic.holdUntil = 0.0f;
	m_seismic.burstTarget = 0;
	m_seismic.burstThrows = 0;
	m_seismic.skipUntil = 0.0f;
	m_seismic.trackProjectile = 0;
	m_seismic.trackStart = 0.0f;
	m_seismic.trackResultAt = 0.0f;
	m_buildingAttack.thrown = false;
	if (m_doorButton.button >= 0 && engine != nullptr && m_pEdict != nullptr)
		EmpiresReleaseDoorButtonClaim(engine->GetPlayerUserId(m_pEdict));
	m_doorButton.button = -1;
	m_doorButton.door = -1;
	m_doorButton.origin = Vector(0, 0, 0);
	m_doorButton.until = 0.0f;
	m_doorButton.next = 0.0f;
	m_doorButton.lastUse = 0.0f;
	m_doorButton.moving = false;
	m_turretAttack.mortarNext = 0.0f;
	m_turretAttack.fireMoveUntil = 0.0f;
	m_turretAttack.fireMoveNext = 0.0f;
	m_turretAttack.mortarFails = 0;
	m_turretAttack.mortarShots = 0;
	m_turretAttack.lastFireSpot = vec3_origin;
	m_turretAttack.failedMortarSpot = vec3_origin;
	m_turretAttack.settleOrigin = vec3_origin;
	m_turretAttack.settledSince = 0.0f;
	m_turretAttack.mortarWasActive = false;
	m_turretAttack.outOfReachLogged = false;
	resetNormalStartState();
}

// A standing commander order keeps an engineer from a vehicle's repair or ammo call, except near
// the order: guard and attack location stay set for the whole round (RE commander-order-types),
// so a guard on the repair station blocked every call right there (expert review 15.11.).
int CBotEmpires::readEmpiresGuardTargetIndex() const
{
	if (m_guardOrder.testTarget > 0)
		return m_guardOrder.testTarget;
	int order = 0;
	if (m_pEdict == nullptr || m_pEdict->IsFree() ||
		!readEmpiresIntProperty(m_pEdict, "m_iCommandType", order) || order != 4)
		return -1;
	return ReadEmpiresCommandTargetIndex(m_pEdict);
}

bool CBotEmpires::commanderOrderHoldsFrom(edict_t* vehicle)
{
	if (vehicle == nullptr || m_pEdict == nullptr || engine == nullptr || gpGlobals == nullptr)
		return false;
	if (m_guardOrder.testTarget > 0 && m_guardOrder.testTarget == engine->IndexOfEdict(vehicle))
		return false;
	int order = 0;
	if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", order) || order == 0)
		return false;
	const Vector at = CBotGlobals::entityOrigin(vehicle);
	if (order == 4)
	{
		const int targetIndex = ReadEmpiresCommandTargetIndex(m_pEdict);
		if (targetIndex == engine->IndexOfEdict(vehicle))
			return false; // guards this very vehicle
		edict_t* target = targetIndex > 0 && targetIndex < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(targetIndex) : nullptr;
		if (target != nullptr && !target->IsFree() && (CBotGlobals::entityOrigin(target) - at).Length2D() < 800.0f)
			return false; // next to the guarded building
	}
	Vector spot;
	if ((order == 2 || order == 4) && readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", spot) &&
		spot.LengthSqr() > 1.0f && (spot - at).Length2D() < 800.0f)
		return false;
	return true;
}

EmpiresPriority::GuardTargetKind CBotEmpires::classifyEmpiresGuardTarget(const int targetEnt) const
{
	if (targetEnt <= 0 || engine == nullptr || gpGlobals == nullptr || targetEnt >= gpGlobals->maxEntities)
		return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	edict_t* e = engine->PEntityOfEntIndex(targetEnt);
	if (e == nullptr || e->IsFree())
		return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	if (targetEnt <= gpGlobals->maxClients)
	{
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if ((info != nullptr && info->IsInAVehicle()) || EmpiresVehiclePlayerVehicle(this, e) >= 0)
			return EmpiresPriority::GuardTargetKind::VEHICLE;
		return EmpiresPriority::GuardTargetKind::HUMAN_INFANTRY;
	}
	const char* cls = e->GetClassName();
	if (cls != nullptr && (std::strcmp(cls, "emp_vehicle") == 0 ||
		std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0))
		return EmpiresPriority::GuardTargetKind::VEHICLE;
	return EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
}

Vector CBotEmpires::computeEmpiresGuardFollowSpot(edict_t* targetEdict,
	const EmpiresPriority::GuardTargetKind kind) const
{
	if (targetEdict == nullptr || targetEdict->IsFree())
		return vec3_origin;
	const Vector targetOrigin = CBotGlobals::entityOrigin(targetEdict);
	if (kind == EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION || engine == nullptr)
		return targetOrigin;

	Vector fwd(1.0f, 0.0f, 0.0f), right(0.0f, 1.0f, 0.0f);
	const int targetIdx = engine->IndexOfEdict(targetEdict);
	QAngle ang(0.0f, 0.0f, 0.0f);
	if (targetIdx > 0 && gpGlobals != nullptr && targetIdx <= gpGlobals->maxClients)
	{
		IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(targetEdict) : nullptr;
		if (info != nullptr)
			ang = info->GetAbsAngles();
	}
	else if (targetEdict->GetCollideable() != nullptr)
	{
		ang = targetEdict->GetCollideable()->GetCollisionAngles();
	}
	ang.x = 0.0f;
	ang.z = 0.0f;
	AngleVectors(ang, &fwd, &right, nullptr);

	int position = 0;
	if (m_pEdict != nullptr)
		(void)readEmpiresEntityIntProperty(m_pEdict, "m_iSquadPosition", position);
	const int slotIndex = position > 0 ? position :
		(m_pEdict != nullptr ? ((engine->GetPlayerUserId(m_pEdict) & 3) + 1) : 1);
	float backDist = 0.0f, sideDist = 0.0f;
	EmpiresPriority::ComputeGuardFollowOffset(kind, slotIndex, backDist, sideDist);
	Vector desiredSpot = targetOrigin - fwd * backDist + right * sideDist;
	if (RCBotNavMesh::IsLoaded())
	{
		Vector snapped;
		if (RCBotNavMesh::ClosestPointOnMesh(desiredSpot, 140.0f, snapped))
			desiredSpot = snapped;
		else if (RCBotNavMesh::ClosestPointOnMesh(targetOrigin, 180.0f, snapped))
			desiredSpot = snapped;
	}
	return desiredSpot;
}

bool CBotEmpires::getEmpiresFollowHumanSquadLeaderAnchor(Vector& outAnchor,
	EmpiresPriority::GuardTargetKind& outKind) const
{
	outAnchor = vec3_origin;
	outKind = EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION;
	if (!isFollowingHumanSquadLeader() || m_pEdict == nullptr || m_pPlayerInfo == nullptr || engine == nullptr)
		return false;
	const int team = m_pPlayerInfo->GetTeamIndex();
	int squad = -1;
	if (!readEmpiresEntityIntProperty(m_pEdict, "m_iSquad", squad) || squad <= 0)
		return false;
	const int leaderUserId = findEmpiresSquadLeader(team, squad);
	edict_t* leader = leaderUserId > 0 ? CBotGlobals::playerByUserId(leaderUserId) : nullptr;
	if (leader == nullptr || leader->IsFree())
		return false;
	outAnchor = CBotGlobals::entityOrigin(leader);
	outKind = classifyEmpiresGuardTarget(engine->IndexOfEdict(leader));
	return outAnchor.IsValid();
}

bool CBotEmpires::hasActiveHumanCommanderOrder(int* outType, int* outTargetEnt, Vector* outTarget,
	bool* outFromSquadLeader) const
{
	if (outType != nullptr)
		*outType = 0;
	if (outTargetEnt != nullptr)
		*outTargetEnt = 0;
	if (outTarget != nullptr)
		*outTarget = vec3_origin;
	if (outFromSquadLeader != nullptr)
		*outFromSquadLeader = false;
	if (!rcbot_empires_human_order_strict.GetBool() || m_pEdict == nullptr || m_pEdict->IsFree() ||
		engine == nullptr || gpGlobals == nullptr || m_pPlayerInfo == nullptr || !m_pPlayerInfo->IsFakeClient())
		return false;

	int cmdType = 0;
	int targetEnt = 0;
	Vector targetPos = vec3_origin;
	if (m_guardOrder.testTarget > 0)
	{
		cmdType = EmpiresPriority::kOrderGuard;
		targetEnt = m_guardOrder.testTarget;
	}
	else if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", cmdType))
	{
		return false;
	}

	const int team = CClassInterface::getTeam(m_pEdict);
	const int client = engine->IndexOfEdict(m_pEdict);
	const bool fromSquadLeader = (m_guardOrder.testTarget <= 0) && EmpiresOrderIsFromSquadLeader(m_pEdict);
	const bool ownBotOrder = !fromSquadLeader && EmpiresCommanderOrderIsOurs(team, client);
	if (!EmpiresPriority::IsStrictHumanOrder(true, cmdType, ownBotOrder, false, fromSquadLeader))
		return false;

	if (cmdType == EmpiresPriority::kOrderAttackTarget || cmdType == EmpiresPriority::kOrderGuard)
	{
		if (targetEnt <= 0)
			targetEnt = ReadEmpiresCommandTargetIndex(m_pEdict);
		edict_t* e = targetEnt > 0 && targetEnt < gpGlobals->maxEntities ? engine->PEntityOfEntIndex(targetEnt) : nullptr;
		if (e != nullptr && !e->IsFree() && e != m_pEdict)
		{
			// For Attack-Target, verify the target is still alive/standing.
			if (cmdType == EmpiresPriority::kOrderAttackTarget)
			{
				const char* cls = e->GetClassName();
				const bool isVeh = cls != nullptr && (std::strcmp(cls, "emp_vehicle") == 0 ||
					std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0);
				if (isVeh)
				{
					if (!EmpiresVehicleAlive(this, e))
						return false;
				}
				else if (targetEnt <= gpGlobals->maxClients)
				{
					if (!CBotGlobals::entityIsAlive(e) || EmpiresPlayerLifeStateDead(e))
						return false;
				}
				else
				{
					int hp = 0;
					if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) || hp <= 0)
						return false;
				}
			}
			targetPos = EmpiresBuildingWorldPos(e);
		}
		else if (cmdType == EmpiresPriority::kOrderGuard &&
			readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", targetPos) &&
			targetPos.IsValid() && targetPos.LengthSqr() > 1.0f)
		{
			targetEnt = 0;
		}
		else
		{
			return false;
		}
	}
	else
	{
		if (!readEmpiresEntityVectorProperty(m_pEdict, "m_vCommandLocation", targetPos) || !targetPos.IsValid())
			return false;
	}

	if (outType != nullptr)
		*outType = cmdType;
	if (outTargetEnt != nullptr)
		*outTargetEnt = targetEnt;
	if (outTarget != nullptr)
		*outTarget = targetPos;
	if (outFromSquadLeader != nullptr)
		*outFromSquadLeader = fromSquadLeader;
	return true;
}

bool CBotEmpires::hasActiveEmpiresMoveAnchor() const
{
	return m_moveAnchor.active && gpGlobals != nullptr && gpGlobals->curtime < m_moveAnchor.until;
}

void CBotEmpires::clearEmpiresMoveAnchor(const char* reason)
{
	if (!m_moveAnchor.active)
		return;
	RCBOT_DIAG("[RCBOT2] commander-move anchor-end userid=%d reason=%s\n",
		engine != nullptr && m_pEdict != nullptr ? engine->GetPlayerUserId(m_pEdict) : -1,
		reason != nullptr ? reason : "cleared");
	m_moveAnchor.active = false;
	m_moveAnchor.pos = vec3_origin;
	m_moveAnchor.until = 0.0f;
	m_moveAnchor.scanAt = 0.0f;
	m_commanderMove.shadow.ClearMoveAnchorHold();
}

bool CBotEmpires::handleEmpiresMoveAnchorHold()
{
	if (!m_moveAnchor.active || gpGlobals == nullptr || engine == nullptr || !isAlive())
		return false;
	const float now = gpGlobals->curtime;
	if (now >= m_moveAnchor.until || !rcbot_empires_human_order_strict.GetBool())
	{
		clearEmpiresMoveAnchor("expired");
		return false;
	}
	// If a new commander order arrived, it already cleared the anchor or takes over immediately.
	if (hasActiveHumanCommanderOrder())
	{
		clearEmpiresMoveAnchor("superseded");
		return false;
	}
	if (m_buildAssign.stage > 0 || isEmpiresEngineerRepairActionActive() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return true;

	// Engineers build/repair any unfinished or damaged friendly structure right at the Move anchor.
	if (isEmpiresEngineerClass() && now >= m_moveAnchor.scanAt)
	{
		m_moveAnchor.scanAt = now + 1.5f;
		edict_t* bestBld = nullptr;
		float bestDist = EmpiresPriority::kMoveAnchorRadius + 1.0f;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			const char* cls = e->GetClassName();
			const bool isBld = std::strncmp(cls, "emp_building", 12) == 0 &&
				std::strstr(cls, "physbox") == nullptr && std::strstr(cls, "panel") == nullptr;
			const bool isMap = std::strcmp(cls, "emp_eng_map_brush") == 0 ||
				std::strcmp(cls, "emp_eng_map_model") == 0;
			const bool isWall = std::strcmp(cls, "emp_eng_walls") == 0;
			if (!isBld && !isMap && !isWall)
				continue;
			const int t = CClassInterface::getTeam(e);
			if (t != getTeam() && !(isMap && t == 0))
				continue;
			int hp = -1, mh = -1;
			if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) ||
				!readEmpiresEntityIntProperty(e, "m_iMaxHealth", mh) || mh <= 0 || hp >= mh ||
				(isMap && hp <= 0))
				continue;
			const float d = EmpiresBuildingDistance2D(e, m_moveAnchor.pos);
			if (d <= EmpiresPriority::kMoveAnchorRadius && d < bestDist)
			{
				bestDist = d;
				bestBld = e;
			}
		}
		if (bestBld != nullptr && requestEmpiresBuildAssignment(bestBld, EmpiresPriority::TIER_EMERGENCY))
		{
			RCBOT_DIAG("[RCBOT2] commander-move anchor-repair userid=%d building=%d class=%s dist=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), engine->IndexOfEdict(bestBld), bestBld->GetClassName(), bestDist);
			return true;
		}
	}

	// Local combat inside the Move anchor: skirmish visible enemy soldiers without leaving the anchor.
	if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && handleEmpiresSkirmish())
		return true;

	// Drift back if pushed outside the anchor radius.
	const float distToAnchor = (getOrigin() - m_moveAnchor.pos).Length2D();
	if (distToAnchor > EmpiresPriority::kMoveAnchorRadius && !hasActiveNavigationIntent() &&
		m_pSchedules != nullptr && m_pSchedules->isEmpty())
	{
		requestNavigation(m_moveAnchor.pos, RCBotNavigation::NavigationPolicy::AUTO, 0);
	}
	return true;
}

bool CBotEmpires::handleEmpiresGuardOrderHold()
{
	int orderType = 0;
	int targetEnt = 0;
	Vector anchor = vec3_origin;
	if (!hasActiveHumanCommanderOrder(&orderType, &targetEnt, &anchor) ||
		orderType != EmpiresPriority::kOrderGuard || !isAlive())
		return false;
	if (m_buildAssign.stage > 0 || isEmpiresEngineerRepairActionActive() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;

	// Inside the target-typed guard leash: allow local skirmish (clamped to leash in handleEmpiresSkirmish)
	// and allow Engineers to repair/heal nearby inside the leash; never let TeamDirector pull the bot out.
	const EmpiresPriority::GuardTargetKind guardKind = classifyEmpiresGuardTarget(targetEnt);
	const EmpiresPriority::GuardLeashProfile guardProfile =
		EmpiresPriority::LeashProfileForGuardTarget(guardKind);
	const float distToAnchor = (getOrigin() - anchor).Length2D();
	const bool tooCloseToTarget = guardKind != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION &&
		distToAnchor < guardProfile.personalSpaceMinDist;
	if (distToAnchor > guardProfile.followTriggerDist || tooCloseToTarget)
	{
		if (!hasActiveNavigationIntent() && m_pSchedules != nullptr && m_pSchedules->isEmpty())
		{
			edict_t* targetEdict = (targetEnt > 0 && engine != nullptr && gpGlobals != nullptr &&
				targetEnt < gpGlobals->maxEntities) ? engine->PEntityOfEntIndex(targetEnt) : nullptr;
			const Vector followSpot = (targetEdict != nullptr && !targetEdict->IsFree() &&
				guardKind != EmpiresPriority::GuardTargetKind::BUILDING_OR_LOCATION)
				? computeEmpiresGuardFollowSpot(targetEdict, guardKind) : anchor;
			requestNavigation(followSpot, RCBotNavigation::NavigationPolicy::AUTO, 0);
		}
		return true;
	}
	if (m_pEnemy.get() != nullptr && hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && handleEmpiresSkirmish())
		return true;
	if (isEmpiresEngineerClass())
	{
		// Allow local vehicle/CV repair when guarding a vehicle/CV or damaged friend within leash.
		if (handleEmpiresVehicleRepairRequest())
			return true;
	}
	return true;
}
