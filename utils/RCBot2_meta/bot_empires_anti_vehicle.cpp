// A bot on foot against an enemy vehicle (feedback SpikeOP 2026-12-04, bot_empires_anti_vehicle.h): cover, wall, ML turret;
// grenadiers use the mortar against soldiers and keep the rockets for vehicles.
// The wall runs through the deployables job (m_deploy.av: one piece, both ends clicked from one stand), the turret
// through the refinery-turret job with the enemy vehicle as its key. Rockets and sticky grenades have their own
// handlers (bot_empires_objective.cpp) that run before this one.
#include "bot_empires.h"
#include "bot_empires_anti_vehicle.h"
#include "bot_empires_binary.h"
#include "bot_empires_skirmish_logic.h"
#include "bot_empires_turret_plan.h"
#include "bot_empires_world_snapshot.h"
#include "bot_buttons.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "bot_weapons.h"
#include "in_buttons.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

extern IVEngineServer* engine;
extern IServerPluginHelpers* helpers;
extern IPlayerInfoManager* playerinfomanager;
extern IServerGameEnts* servergameents;

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp
bool EmpiresTeamResources(int team, float& resources);                        // bot_empires_commander_economy.cpp
bool EmpiresLawlietIsCrew(int team, int client); // bot_empires_lawliet.cpp

namespace
{
using namespace EmpiresAntiVehicle;

constexpr float kCheckSeconds = 0.5f;
constexpr float kWallPause = 45.0f;
constexpr float kTurretPause = 60.0f;
constexpr float kRecyclePause = 120.0f;
constexpr float kSafeSeconds = 15.0f;      // no enemy vehicle near the wall this long: take it down
constexpr float kSafeRange = 2200.0f;
constexpr float kRecycleReach = 105.0f;    // Command_emp_eng_recycle traces 115 from the eye
constexpr float kRecycleWalk = 700.0f;
constexpr int kTurretListOffset = 0x1234;  // CEmpPlayer: own turrets, CUtlVector<EHANDLE> (RecycleTurret 0x6594a0)
constexpr int kTurretCountOffset = 0x1240;

int Serial(const edict_t* e)
{
	return static_cast<int>(e->m_NetworkSerialNumber);
}

// World, buildings and walls stop the gun; players and vehicles do not count.
bool GunLine(const Vector& from, const Vector& to)
{
	class Filter : public CTraceFilter
	{
	public:
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			edict_t* e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
			const char* cls = e != nullptr ? e->GetClassName() : nullptr;
			if (cls == nullptr || std::strncmp(cls, "emp_", 4) != 0)
				return cls == nullptr || std::strcmp(cls, "player") != 0;
			// Of the game's own entities only buildings and engineer structures (not the vehicle's turret, resource points).
			return (std::strncmp(cls, "emp_building_", 13) == 0 && std::strstr(cls, "physbox") == nullptr) ||
				std::strncmp(cls, "emp_eng_wall", 12) == 0 || std::strncmp(cls, "emp_eng_map", 11) == 0;
		}
	} filter;
	if (enginetrace == nullptr)
		return false;
	Ray_t ray;
	trace_t hit;
	ray.Init(from, to);
	enginetrace->TraceRay(ray, MASK_SHOT, &filter, &hit);
	return hit.fraction > 0.97f && !hit.startsolid;
}

// 1..4 for emp_eng_recycle_<n>, 0 when the turret is not in the player's list.
int OwnTurretSlot(edict_t* player, const int turret)
{
	if (!EmpiresBinaryOffsetsTrusted() || player->GetUnknown() == nullptr)
		return 0;
	const char* base = reinterpret_cast<const char*>(player->GetUnknown()->GetBaseEntity());
	if (base == nullptr)
		return 0;
	const int count = *reinterpret_cast<const int*>(base + kTurretCountOffset);
	const CBaseHandle* list = *reinterpret_cast<const CBaseHandle* const*>(base + kTurretListOffset);
	for (int i = 0; list != nullptr && count > 0 && count <= 8 && i < count && i < 4; ++i)
		if (list[i].GetEntryIndex() == turret)
			return i + 1;
	return 0;
}

bool IsRocketLauncher(const CBotWeapon* weapon)
{
	const char* name = weapon != nullptr && weapon->getWeaponInfo() != nullptr ? weapon->getWeaponInfo()->getWeaponName() : nullptr;
	return name != nullptr && std::strstr(name, "_rpg") != nullptr;
}
} // namespace

// Own ML turret where the engineer stands; with all turret slots used his farthest MG turret makes room.
bool CBotEmpires::startEmpiresAvTurret(edict_t* vehicle, const Vector& at, const float dist)
{
	const float now = gpGlobals->curtime;
	const int self = engine->IndexOfEdict(m_pEdict);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	int built = -1, allotted = -1;
	if (!readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsBuilt", built) ||
		!readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsAllotted", allotted) || allotted <= 0)
		return false;
	if (built >= allotted)
	{
		if (now < m_flAvRecycleNext || helpers == nullptr)
			return false;
		int slot = 0, index = 0;
		float farthest = 1500.0f; // one that covers this place stays
		for (const EmpiresSnapshotBuilding& b : GetEmpiresWorldSnapshot().buildings)
		{
			int owner = 0, level = 1;
			if (!b.isTurret || b.isMlTurret || b.team != getTeam() || b.edict == nullptr || b.edict->IsFree() ||
				!readEmpiresEntityIntProperty(b.edict, "m_iOwner", owner) || owner != self)
				continue;
			if (readEmpiresEntityIntProperty(b.edict, "m_iBuildingLevel", level) && level > 1)
				continue;
			const float d = (b.origin - at).Length2D();
			const int s = d > farthest ? OwnTurretSlot(m_pEdict, b.entIndex) : 0;
			if (s > 0)
			{
				farthest = d;
				slot = s;
				index = b.entIndex;
			}
		}
		m_flAvRecycleNext = now + kRecyclePause;
		if (slot == 0)
			return false;
		char command[32];
		snprintf(command, sizeof(command), "emp_eng_recycle_%d\n", slot);
		helpers->ClientCommand(m_pEdict, command);
		int after = built;
		readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsBuilt", after);
		RCBOT_DIAG("[RCBOT2] anti-vehicle recycle-turret userid=%d turret=%d slot=%d dist=%.0f built=%d->%d/%d\n", userId, index,
			slot, farthest, built, after, allotted);
		if (after >= allotted)
		{
			m_flAvTurretNext = now + 1.0f; // the slot is free a moment later
			return false;
		}
	}
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::TURRET_REFINERY, "av-turret");
	takeEmpiresMovement("av-turret");
	if (m_bEmpiresNavGoalActive)
		endEmpiresNavmeshGoal("drop", "av-turret", 0.0f);
	const Vector origin = getOrigin();
	m_bAvTurret = true;
	m_iTurretRefinery = engine->IndexOfEdict(vehicle);
	m_iTurretBuildItem = EmpiresTurretPlan::kItemMLTurret;
	m_vTurretSpot = origin;
	m_flTurretYaw = RAD2DEG(std::atan2(at.y - origin.y, at.x - origin.x));
	m_flTurretUntil = now + 12.0f;
	m_flTurretNextNav = 0.0f;
	m_flAvTurretNext = now + kTurretPause;
	RCBOT_DIAG("[RCBOT2] anti-vehicle turret userid=%d vehicle=%d dist=%.0f spot=(%.0f %.0f %.0f) built=%d/%d\n", userId,
		m_iTurretRefinery, dist, origin.x, origin.y, origin.z, built, allotted);
	return handleEmpiresRefineryTurret();
}

// One wall piece across the line to the vehicle, right in front of the engineer.
bool CBotEmpires::startEmpiresAvWall(edict_t* vehicle, const Vector& at, const float dist)
{
	const float now = gpGlobals->curtime;
	const Vector origin = getOrigin();
	Vector dir = at - origin;
	dir.z = 0.0f;
	if (dir.Length() < 1.0f)
		return false;
	dir = dir.Normalized();
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::DEPLOYABLE_PLACE, "av-wall");
	takeEmpiresMovement("av-wall");
	if (m_bEmpiresNavGoalActive)
		endEmpiresNavmeshGoal("drop", "av-wall", 0.0f);
	EmpiresDeployJob& job = m_deploy;
	job.item = 6;
	job.av = true;
	job.refinery = engine->IndexOfEdict(vehicle);
	job.tries = job.chainResets = job.click = job.built = 0;
	job.segment = 1;
	job.before.clear();
	job.skip.clear();
	job.pieceSeg.clear();
	job.resetChain = true;
	job.firstPoint = false;
	job.aim[0] = origin - dir * 200.0f; // "inside" of the wall
	job.aim[1] = dir;
	job.radius = 295.0f;
	for (const EmpiresSnapshotWall& w : GetEmpiresWorldSnapshot().walls)
		if (w.team == getTeam() && (w.origin - origin).Length2D() < 1000.0f)
			job.before.push_back(w.entIndex + w.serial * 4096);
	job.stage = 1;
	job.stageAt = job.progressAt = job.lastTick = now;
	job.bestDist = 1.0e9f;
	job.nextNav = 0.0f;
	job.until = now + 75.0f;
	m_bAvWall = true;
	m_flAvWallNext = now + kWallPause;
	RCBOT_DIAG("[RCBOT2] anti-vehicle wall userid=%d vehicle=%d dist=%.0f at=(%.0f %.0f %.0f)\n",
		engine->GetPlayerUserId(m_pEdict), job.refinery, dist, origin.x, origin.y, origin.z);
	return handleEmpiresEngineerDeployables();
}

// The wall goes when the vehicle is gone: all walls of this engineer are such walls -> the remote command, else he
// looks at each piece from close by.
bool CBotEmpires::tickEmpiresAvWalls(const float now)
{
	const auto& walls = GetEmpiresWorldSnapshot().walls;
	m_avWalls.erase(std::remove_if(m_avWalls.begin(), m_avWalls.end(), [&](const std::pair<int, int>& piece)
	{
		edict_t* e = engine->PEntityOfEntIndex(piece.first);
		return e == nullptr || e->IsFree() || Serial(e) != piece.second;
	}), m_avWalls.end());
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (m_avWalls.empty())
	{
		if (m_bAvWallsLeft)
			RCBOT_DIAG("[RCBOT2] anti-vehicle wall-gone userid=%d\n", userId);
		m_bAvWallsLeft = false;
		return false;
	}
	m_bAvWallsLeft = true;
	const Vector wallAt = CBotGlobals::entityOrigin(engine->PEntityOfEntIndex(m_avWalls.front().first));
	for (const EmpiresSnapshotVehicle& v : GetEmpiresWorldSnapshot().vehicles)
	{
		Vector at;
		if (v.team == getTeam() || !v.alive || v.isWreck || v.edict == nullptr || v.edict->IsFree() ||
			!EmpiresTeamIntelKnownPos(getTeam(), v.edict, at) || (at - wallAt).Length2D() > kSafeRange)
			continue;
		m_flAvSafeSince = now;
		return false;
	}
	if (now < m_flAvSafeSince)
		m_flAvSafeSince = now; // new map
	if (now - m_flAvSafeSince < kSafeSeconds || helpers == nullptr)
		return false;
	const int self = engine->IndexOfEdict(m_pEdict);
	int others = 0;
	for (const EmpiresSnapshotWall& w : walls)
	{
		int owner = 0;
		if (w.isMapWall || w.team != getTeam() || w.edict == nullptr || w.edict->IsFree() ||
			!readEmpiresEntityIntProperty(w.edict, "m_iOwner", owner) || owner != self)
			continue;
		bool mine = false;
		for (const auto& piece : m_avWalls)
			mine = mine || piece.first == w.entIndex;
		if (!mine)
			++others;
	}
	if (others == 0)
	{
		if (now >= m_flAvWallCommandNext)
		{
			m_flAvWallCommandNext = now + 5.0f;
			helpers->ClientCommand(m_pEdict, "emp_eng_recycle_walls\n");
			RCBOT_DIAG("[RCBOT2] anti-vehicle recycle-walls userid=%d pieces=%zu\n", userId, m_avWalls.size());
		}
		return false;
	}
	// Other walls (refinery) must stay: only piece by piece, and only when he is near and has nothing else to do.
	const float dist = (wallAt - getOrigin()).Length2D();
	const bool free = m_iBuildAssignStage == 0 && m_deploy.stage == 0 && m_iTurretRefinery == 0 && m_iReviveTarget == 0 &&
		m_iHealTarget == 0 && !hasActiveHumanCommanderOrder() && !hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	if (now - m_flAvSafeSince > 90.0f)
	{
		RCBOT_DIAG("[RCBOT2] anti-vehicle wall-kept userid=%d pieces=%zu other_walls=%d dist=%.0f\n", userId, m_avWalls.size(),
			others, dist);
		m_avWalls.clear();
		m_bAvWallsLeft = false;
		return false;
	}
	if (!free || dist > kRecycleWalk)
		return false;
	takeEmpiresMovement("av-recycle");
	if (m_bEmpiresNavGoalActive)
		endEmpiresNavmeshGoal("drop", "av-recycle", 0.0f);
	edict_t* piece = engine->PEntityOfEntIndex(m_avWalls.front().first);
	const Vector target = CBotGlobals::worldCenter(piece);
	if ((target - getEyePosition()).Length() > kRecycleReach)
		setMoveTo(target);
	else
		stopMoving();
	setLookVector(target);
	setLookAtTask(LOOK_VECTOR, 0.5f);
	if ((target - getEyePosition()).Length() < kRecycleReach + 20.0f && isFacing(target) && now >= m_flAvWallCommandNext)
	{
		m_flAvWallCommandNext = now + 0.7f;
		helpers->ClientCommand(m_pEdict, "emp_eng_recycle\n");
		RCBOT_DIAG("[RCBOT2] anti-vehicle recycle-wall userid=%d piece=%d\n", userId, m_avWalls.front().first);
	}
	return true;
}

bool CBotEmpires::handleEmpiresAntiVehicle()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() ||
		!isAlive() || EmpiresIsEngibot(m_pEdict) || isControlledTestOnly())
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	const bool engineer = isEmpiresEngineerClass();

	// Running jobs first.
	if (m_bAvWall)
	{
		if (m_deploy.av && m_deploy.stage != 0 && handleEmpiresEngineerDeployables())
			return true;
		for (const auto& piece : m_deploy.pieceSeg)
			m_avWalls.emplace_back(piece.first % 4096, piece.first / 4096);
		RCBOT_DIAG("[RCBOT2] anti-vehicle wall-done userid=%d pieces=%zu\n", engine->GetPlayerUserId(m_pEdict),
			m_deploy.pieceSeg.size());
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_DUCK);
		m_deploy.pieceSeg.clear();
		m_deploy.av = false;
		m_bAvWall = false;
		m_flAvSafeSince = now;
	}
	if (m_bAvTurret)
	{
		if (m_iBuildAssignStage > 0)
			return false; // finishing it
		if ((m_iTurretRefinery != 0 || m_iTurretBuilding != 0 || m_bTurretBuildArmed) && handleEmpiresRefineryTurret())
			return true;
		if (m_iTurretRefinery == 0 && m_iTurretBuilding == 0 && !m_bTurretBuildArmed)
			m_bAvTurret = false;
	}
	if (engineer && m_bAvWallsLeft && tickEmpiresAvWalls(now))
		return true;

	if (now < m_flAvNext && m_flAvNext - now <= kCheckSeconds * 2.0f)
		return false;
	m_flAvNext = now + kCheckSeconds;
	if (engineer && !m_avWalls.empty())
		m_bAvWallsLeft = true;
	// SpikeOP 04.12.: allow engineers on a long open build walk (stage == 1, > 450 HU from site)
	// to take cover from enemy vehicles instead of walking straight into cannon fire; only active
	// on-site building blocks anti-vehicle cover (same rule as BuildAssignBlocksHurtCover).
	const bool buildBlocksAv = EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
		m_iBuildAssignStage, isEmpiresEngineerRepairActionActive(),
		(m_vBuildAssignSpot - getOrigin()).Length2D());
	const bool buildWalkOnly = (m_iBuildAssignStage == 1 && !buildBlocksAv);
	const bool cover = rcbot_empires_infantry_avoid_vehicles.GetBool();
	const bool wall = !buildWalkOnly && engineer && rcbot_empires_engineer_vehicle_walls.GetBool();
	const bool turret = !buildWalkOnly && engineer && rcbot_empires_engineer_vehicle_turrets.GetBool() && rcbot_empires_engineer_turrets.GetBool();
	if (!cover && !wall && !turret)
		return false;
	// A human's order goes on; vehicles, the commander and jobs at a body or crate too.
	if (hasActiveHumanCommanderOrder() || buildBlocksAv || m_iReviveTarget != 0 || m_iHealTarget != 0 ||
		m_iAmmoCrateStage != 0 || m_iEmpiresBuildingActionMode != 0 || m_flEmpiresTurretRocketUntil > 0.0f ||
		isEmpiresMortarActionActive() || isEmpiresMineActionActive() || commanderVehicleEntryActive() ||
		commanderDutyBlocksSideTasks() || empiresVehicleOwnsBot() || isEmpiresVehicleActionActive() || m_iCommanderEntryStage != 0 ||
		m_iCommanderBuildStage != 0 || lawlietBlocksWeapons() || EmpiresLawlietIsCrew(team, engine->IndexOfEdict(m_pEdict)) ||
		now < m_flMeshCoverUntil || m_bShakenActive || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
		return false;

	const Vector origin = getOrigin();
	const Vector eye = getEyePosition();
	int nearVehicles = 0, unmanned = 0;
	const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
	edict_t* vehicle = nullptr;
	Vector at;
	Input in;
	for (const EmpiresSnapshotVehicle& v : snap.vehicles)
	{
		if (v.team == team || (v.team != EMP_TEAM_NF && v.team != EMP_TEAM_BE) || v.isCV || !v.alive || v.isWreck ||
			v.edict == nullptr || v.edict->IsFree())
			continue;
		const float dist = (v.origin - origin).Length2D();
		if (dist > kTurretMax || dist >= in.dist)
			continue;
		++nearVehicles;
		if (v.driverClient <= 0)
		{
			++unmanned;
			continue;
		}
		const bool line = GunLine(v.origin + Vector(0, 0, 100), eye);
		Vector known = v.origin;
		if (!line && !EmpiresTeamIntelKnownPos(team, v.edict, known))
			continue;
		if (!line && (known - origin).Length2D() > kTurretMax)
			continue;
		vehicle = v.edict;
		at = line ? v.origin : known;
		in.dist = line ? dist : (known - origin).Length2D();
		in.seesBot = line;
	}
	if (vehicle == nullptr)
	{
		if (nearVehicles > 0 && (now >= m_flAvLogNext || now < m_flAvLogNext - 10.0f))
		{
			m_flAvLogNext = now + 5.0f;
			RCBOT_DIAG("[RCBOT2] anti-vehicle none userid=%d near=%d unmanned=%d\n", engine->GetPlayerUserId(m_pEdict),
				nearVehicles, unmanned);
		}
		return false;
	}
	in.manned = true;
	in.engineer = engineer;
	int turretIndex = -1;
	edict_t* gun = readEmpiresEntityHandleProperty(vehicle, "m_hTurret", 0, turretIndex) && turretIndex > 0 ?
		engine->PEntityOfEntIndex(turretIndex) : nullptr;
	ICollideable* box = gun != nullptr && !gun->IsFree() ? gun->GetCollideable() : vehicle->GetCollideable();
	if (box != nullptr)
		in.gunOnBot = std::fabs(AngleNormalize(box->GetCollisionAngles().y -
			RAD2DEG(std::atan2(origin.y - at.y, origin.x - at.x)))) < 40.0f;
	if (m_iAvVehicle == engine->IndexOfEdict(vehicle) && now - m_flAvDistAt > 0.1f && now - m_flAvDistAt < 2.0f)
		in.closing = (m_flAvDist - in.dist) / (now - m_flAvDistAt);
	m_iAvVehicle = engine->IndexOfEdict(vehicle);
	m_flAvDist = in.dist;
	m_flAvDistAt = now;

	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop);
	in.canFight = (classId == EMP_CLASS_GRENADIER && empiresHasRocket()) || m_bGrenadeVehicleActive;

	// A hit engineer does not live through the 4 s of clicking (same match: 5 of 8 walls broken off).
	const bool fit = m_pPlayerInfo != nullptr && m_pPlayerInfo->GetHealth() >= 70 && now - m_flLastPolledHurtAt > 3.0f;
	if (wall && fit && now >= m_flAvWallNext && !m_bAvTurret && m_deploy.stage == 0 && m_iTurretRefinery == 0)
	{
		int built = 0, allotted = 0;
		readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerWallsBuilt", built);
		readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerWallsAllotted", allotted);
		in.wallAllowed = allotted > built;
		for (const EmpiresSnapshotWall& w : snap.walls)
			in.wallAllowed = in.wallAllowed && (w.origin - origin).Length2D() > 260.0f;
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
			in.wallAllowed = in.wallAllowed && (b.origin - origin).Length2D() > 250.0f; // no room, and a building covers
	}
	if (turret && now >= m_flAvTurretNext && !m_bAvWall && m_iTurretRefinery == 0 && m_iTurretBuilding == 0 && m_deploy.stage == 0)
	{
		float resources = 0.0f;
		bool ownNear = false, mlNear = false, crowded = false;
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			const float d = (b.origin - origin).Length2D();
			crowded = crowded || d < 200.0f;
			if (b.team != team)
				continue;
			ownNear = ownNear || (!b.isTurret && d < 1800.0f);
			mlNear = mlNear || (b.isMlTurret && d < 900.0f);
		}
		for (int slot = 0; slot < RCBOT_MAXPLAYERS && !mlNear; ++slot)
		{
			CBot* bot = CBots::getBot(slot);
			if (bot != nullptr && bot != this && bot->inUse() && bot->getEdict() != nullptr &&
				CClassInterface::getTeam(bot->getEdict()) == team && static_cast<CBotEmpires*>(bot)->m_bAvTurret &&
				bot->distanceFrom(origin) < 1500.0f)
				mlNear = true; // a teammate is at it
		}
		in.turretAllowed = ownNear && !mlNear && !crowded && EmpiresTeamResources(team, resources) && resources >= 150.0f;
	}

	const Action action = Decide(in);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (now >= m_flAvLogNext || now < m_flAvLogNext - 10.0f)
	{
		m_flAvLogNext = now + 5.0f;
		RCBOT_DIAG("[RCBOT2] anti-vehicle state userid=%d vehicle=%d dist=%.0f sees=%d gun=%d closing=%.0f fight=%d engineer=%d wall=%d turret=%d action=%d\n",
			userId, m_iAvVehicle, in.dist, in.seesBot ? 1 : 0, in.gunOnBot ? 1 : 0, in.closing, in.canFight ? 1 : 0,
			engineer ? 1 : 0, in.wallAllowed ? 1 : 0, in.turretAllowed ? 1 : 0, int(action));
	}
	if (action == Action::Turret && startEmpiresAvTurret(vehicle, at, in.dist))
		return true;
	if (action == Action::Wall && startEmpiresAvWall(vehicle, at, in.dist))
		return true;
	if (action != Action::Cover || !cover)
		return false;
	const float pausedBefore = m_avCover.pausedUntil;
	if (!m_avCover.Take(now))
	{
		if (m_avCover.pausedUntil != pausedBefore)
			RCBOT_DIAG("[RCBOT2] stall-escalate who=avoid-vehicle stage=1 reason=covers-used userid=%d vehicle=%d dist=%.0f\n",
				userId, m_iAvVehicle, in.dist);
		return false;
	}
	// The hurt cover without a hit: same search, pause of our own commander's order and end of the cover. The line of
	// sight starts in front of the vehicle, else it would hit the vehicle itself.
	Vector toBot = origin - at;
	toBot.z = 0.0f;
	toBot = toBot.Length() > 1.0f ? toBot.Normalized() : Vector(1, 0, 0);
	m_bAvoidVehicleCover = true;
	m_bPolledHurt = true;
	m_bPolledHurtInterruptEngineer = true;
	m_iPolledHurtDamage = 0;
	m_bPolledHurtOriginValid = true;
	m_vPolledHurtOrigin = at + toBot * (std::min)(190.0f, in.dist * 0.5f) + Vector(0, 0, 50);
	const bool hidden = hurt(nullptr, m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : 100, false);
	m_bPolledHurt = false;
	m_bPolledHurtInterruptEngineer = false;
	m_bPolledHurtOriginValid = false;
	m_bAvoidVehicleCover = false;
	RCBOT_DIAG("[RCBOT2] anti-vehicle cover userid=%d vehicle=%d dist=%.0f gun_on_bot=%d class=%d found=%d nr=%d\n", userId,
		m_iAvVehicle, in.dist, in.gunOnBot ? 1 : 0, classId, m_flMeshCoverUntil > now ? 1 : 0, m_avCover.count);
	(void)hidden;
	return m_flMeshCoverUntil > now;
}

// --- Grenadier: rocket for vehicles, mortar for soldiers. ---

// Rockets stay for vehicles: against a soldier on foot the sidearm in its range, beyond that the mortar comes
// (handleEmpiresMortarSoldier). An empty sidearm still leaves the rocket.
CBotWeapon* CBotEmpires::getBestWeapon(edict_t* pEnemy, const bool bAllowMelee, const bool bAllowMeleeFallback,
	const bool bMeleeOnly, const bool bExplosivesOnly) const
{
	CBotWeapon* best = CBot::getBestWeapon(pEnemy, bAllowMelee, bAllowMeleeFallback, bMeleeOnly, bExplosivesOnly);
	if (!rcbot_empires_grenadier_mortar.GetBool() || bExplosivesOnly || pEnemy == nullptr || engine == nullptr ||
		gpGlobals == nullptr || !IsRocketLauncher(best))
		return best;
	const int index = engine->IndexOfEdict(pEnemy);
	if (index <= 0 || index > gpGlobals->maxClients || EmpiresVehiclePlayerVehicle(this, pEnemy) >= 0)
		return best;
	best->setHasWeapon(false);
	CBotWeapon* sidearm = CBot::getBestWeapon(pEnemy, bAllowMelee, bAllowMeleeFallback, bMeleeOnly, bExplosivesOnly);
	best->setHasWeapon(true);
	if (sidearm != nullptr)
		return sidearm;
	// Out of the sidearm's range: wait for the mortar while there are rockets for it.
	return distanceFrom(pEnemy) > kMortarSoldierMin && best->getAmmo(this) > kRocketReserve && !empiresMortarUnusable() ?
		nullptr : best;
}

// Time acceleration bursts every shell at the muzzle (AGENTS.md); after two blocked arcs the rocket is better.
bool CBotEmpires::empiresMortarUnusable() const
{
	return gpGlobals == nullptr || gpGlobals->curtime - gpGlobals->realtime > 25.0f || gpGlobals->curtime < m_flMortarBlockedUntil;
}

// Lead for a walking soldier; refreshed until the shot (handleEmpiresMortarAction).
bool CBotEmpires::empiresMortarSoldierPoint(edict_t* enemy, Vector& point) const
{
	if (enemy == nullptr || enemy->IsFree() || !CBotGlobals::entityIsAlive(enemy))
		return false;
	Vector velocity(0, 0, 0);
	CClassInterface::getVelocity(enemy, &velocity);
	velocity.z = 0.0f;
	const Vector at = CBotGlobals::entityOrigin(enemy);
	point = at + velocity * (distanceFrom(enemy) / 1700.0f + 0.15f) + Vector(0, 0, 10);
	return true;
}

bool CBotEmpires::handleEmpiresMortarSoldier()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || !isAlive())
		return false;
	const float now = gpGlobals->curtime;
	// Result of the last shot.
	if (m_flMortarSoldierCheck > 0.0f && now >= m_flMortarSoldierCheck && !isEmpiresMortarActionActive())
	{
		m_flMortarSoldierCheck = 0.0f;
		edict_t* hit = m_hMortarSoldier.get();
		IPlayerInfo* info = hit != nullptr && !hit->IsFree() && playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(hit) : nullptr;
		RCBOT_DIAG("[RCBOT2] mortar-soldier result userid=%d target=%d hp=%d->%d\n", engine->GetPlayerUserId(m_pEdict),
			hit != nullptr && !hit->IsFree() ? engine->IndexOfEdict(hit) : -1, m_iMortarSoldierHp,
			info == nullptr || info->IsDead() ? 0 : info->GetHealth());
		m_hMortarSoldier = nullptr;
	}
	if (!rcbot_empires_grenadier_mortar.GetBool() || now < m_flMortarSoldierNext)
		return false;
	m_flMortarSoldierNext = now + 0.4f;
	edict_t* enemy = m_pEnemy.get();
	if (enemy == nullptr || !hasSomeConditions(CONDITION_SEE_CUR_ENEMY) || !CBotGlobals::entityIsValid(enemy) ||
		!CBotGlobals::entityIsAlive(enemy) || !isEnemy(enemy, false) || !isVisible(enemy) || empiresMortarUnusable())
		return false;
	const int index = engine->IndexOfEdict(enemy);
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	if (index <= 0 || index > gpGlobals->maxClients || EmpiresVehiclePlayerVehicle(this, enemy) >= 0 ||
		!readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) || classId != EMP_CLASS_GRENADIER ||
		hasActiveHumanCommanderOrder() || m_iEmpiresBuildingActionMode != 0 || m_flEmpiresTurretRocketUntil > 0.0f ||
		isEmpiresMortarActionActive() || isEmpiresMineActionActive() || m_iAmmoCrateStage != 0 || lawlietBlocksWeapons() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 || now < m_flMeshCoverUntil || m_bShakenActive)
		return false;
	const EmpiresActionArbitration::EvaluationResult curEval = evaluateEmpiresActionOwner();
	if (curEval.owner != EmpiresActionOwner::NONE &&
		curEval.capabilities.priorityRank <
			EmpiresActionArbitration::CapabilitiesFor(EmpiresActionOwner::MORTAR_OR_GUIDED_RPG).priorityRank)
		return false;
	int rockets = 0;
	for (const int id : {13, 27}) // weapon_emp_nf_rpg / weapon_emp_imp_rpg: same ammo as the mortar
	{
		CWeapon* info = CWeapons::getWeapon(id);
		CBotWeapon* weapon = info != nullptr && m_pWeapons != nullptr ? m_pWeapons->getWeapon(info) : nullptr;
		if (weapon != nullptr && weapon->hasWeapon())
			rockets = (std::max)(rockets, weapon->getAmmo(this));
	}
	Vector point;
	if (!empiresMortarSoldierPoint(enemy, point))
		return false;
	float friendDist = 1.0e9f;
	for (const EmpiresSnapshotPlayer& p : GetEmpiresWorldSnapshot().players)
		if (p.alive && p.team == getTeam())
			friendDist = (std::min)(friendDist, (p.origin - point).Length());
	const float dist = (point - getOrigin()).Length2D();
	if (!MortarSoldierAllowed(dist, rockets, friendDist))
		return false;
	QAngle angles;
	Vector launch, hit;
	if (!findEmpiresMortarAim(getOrigin() + Vector(0, 0, 44), point, true, angles, launch, hit))
	{
		if (++m_iMortarBlocked >= 3)
		{
			m_iMortarBlocked = 0;
			m_flMortarBlockedUntil = now + 8.0f;
		}
		m_flMortarSoldierNext = now + 1.0f;
		return false;
	}
	m_iMortarBlocked = 0;
	if (m_bSkirmishActive)
		endEmpiresSkirmish("mortar-soldier");
	if (m_bEmpiresCommanderMoveRouteIssued && !m_bEmpiresCommanderMoveFinished && !m_bEmpiresCommanderMoveFailed)
	{
		// Keep our own commander's order: marked stuck, the existing retry plans it again after the shot.
		cancelNavigationAttempt("mortar-soldier");
		m_bEmpiresCommanderMoveFailed = true;
		m_bEmpiresCommanderMoveStuck = true;
		m_fEmpiresCommanderMoveRetryAt = engine->Time() + 8.0f;
		m_fEmpiresCommanderOrderRearmAt = engine->Time() + 8.0f;
	}
	takeEmpiresMovement("mortar-soldier");
	stopMoving();
	if (!requestEmpiresMortarAtPointOnce(point, true))
	{
		m_flMortarSoldierNext = now + 5.0f;
		return false;
	}
	IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(enemy) : nullptr;
	m_hMortarSoldier = enemy;
	m_iMortarSoldierHp = info != nullptr ? info->GetHealth() : -1;
	m_flMortarSoldierCheck = now + 5.0f;
	m_flMortarSoldierNext = now + 6.0f;
	RCBOT_DIAG("[RCBOT2] mortar-soldier fire userid=%d target=%d dist=%.0f rockets=%d friend_dist=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), index, dist, rockets, friendDist < 1.0e8f ? friendDist : -1.0f);
	return true;
}
