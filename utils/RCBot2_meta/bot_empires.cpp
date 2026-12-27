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


	RCBotEmpiresSquadRuntime::Adapter g_empireSquadRuntimeShadow;
	RCBotSquadOrder::SquadIdentityTracker g_empireSquadMoveIdentityTracker;
	RCBotSquadOrder::SquadMoveRecipient g_empireSquadMoveRecipient;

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


namespace
{
	constexpr float kEmpiresCommanderMoveTargetChangeRadius = 16.0f;
	constexpr float kEmpiresWorldPositionAnchorSearchRange = 1024.0f;
	constexpr RCBotOrder::IssuerId kEmpiresCommanderIssuerId = 1;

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

	constexpr float kEmpiresGrenadierMortarCooldown = 30.0f;

} // namespace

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
				tryStartEmpiresBuildCoverRelocation(coverBuilding, threatPos, pAttacker, true))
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
	endEmpiresUnderVehicle(pszWeapon != nullptr ? pszWeapon : "died");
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
int ReadEmpiresCommandTargetIndex(edict_t* pEdict)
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
	tickEmpiresUnderVehicle();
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

