// A bot on foot against an enemy vehicle (feedback SpikeOP 2026-12-04, bot_empires_anti_vehicle.h): cover, wall, ML turret;
// grenadiers use the mortar against soldiers and keep the rockets for vehicles.
// The wall runs through the deployables job (m_deploy.av: one piece, both ends clicked from one stand), the turret
// through the refinery-turret job with the enemy vehicle as its key. Rockets and sticky grenades have their own
// handlers (bot_empires_objective.cpp) that run before this one.
#include "bot_empires.h"
#include "bot_empires_fire_line.h"
#include "bot_empires_internal.h"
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
	enginetrace->TraceRay(ray, static_cast<int>(EmpiresFireLine::kMaskEmpiresBullet), &filter, &hit);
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
		if (now < m_antiVehicle.recycleNext || helpers == nullptr)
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
		m_antiVehicle.recycleNext = now + kRecyclePause;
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
			m_antiVehicle.turretNext = now + 1.0f; // the slot is free a moment later
			return false;
		}
	}
	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::TURRET_REFINERY, "av-turret");
	takeEmpiresMovement("av-turret");
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "av-turret", 0.0f);
	const Vector origin = getOrigin();
	m_antiVehicle.turret = true;
	m_turretBuild.refinery = engine->IndexOfEdict(vehicle);
	m_turretBuild.buildItem = EmpiresTurretPlan::kItemMLTurret;
	m_turretBuild.spot = origin;
	m_turretBuild.yaw = RAD2DEG(std::atan2(at.y - origin.y, at.x - origin.x));
	m_turretBuild.until = now + 12.0f;
	m_turretBuild.nextNav = 0.0f;
	m_antiVehicle.turretNext = now + kTurretPause;
	RCBOT_DIAG("[RCBOT2] anti-vehicle turret userid=%d vehicle=%d dist=%.0f spot=(%.0f %.0f %.0f) built=%d/%d\n", userId,
		m_turretBuild.refinery, dist, origin.x, origin.y, origin.z, built, allotted);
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
	if (m_navGoal.active)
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
	m_antiVehicle.wall = true;
	m_antiVehicle.wallNext = now + kWallPause;
	RCBOT_DIAG("[RCBOT2] anti-vehicle wall userid=%d vehicle=%d dist=%.0f at=(%.0f %.0f %.0f)\n",
		engine->GetPlayerUserId(m_pEdict), job.refinery, dist, origin.x, origin.y, origin.z);
	return handleEmpiresEngineerDeployables();
}

// The wall goes when the vehicle is gone: all walls of this engineer are such walls -> the remote command, else he
// looks at each piece from close by.
bool CBotEmpires::tickEmpiresAvWalls(const float now)
{
	const auto& walls = GetEmpiresWorldSnapshot().walls;
	m_antiVehicle.walls.erase(std::remove_if(m_antiVehicle.walls.begin(), m_antiVehicle.walls.end(), [&](const std::pair<int, int>& piece)
	{
		edict_t* e = engine->PEntityOfEntIndex(piece.first);
		return e == nullptr || e->IsFree() || Serial(e) != piece.second;
	}), m_antiVehicle.walls.end());
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (m_antiVehicle.walls.empty())
	{
		if (m_antiVehicle.wallsLeft)
			RCBOT_DIAG("[RCBOT2] anti-vehicle wall-gone userid=%d\n", userId);
		m_antiVehicle.wallsLeft = false;
		return false;
	}
	m_antiVehicle.wallsLeft = true;
	const Vector wallAt = CBotGlobals::entityOrigin(engine->PEntityOfEntIndex(m_antiVehicle.walls.front().first));
	for (const EmpiresSnapshotVehicle& v : GetEmpiresWorldSnapshot().vehicles)
	{
		Vector at;
		if (v.team == getTeam() || !v.alive || v.isWreck || v.edict == nullptr || v.edict->IsFree() ||
			!EmpiresTeamIntelKnownPos(getTeam(), v.edict, at) || (at - wallAt).Length2D() > kSafeRange)
			continue;
		m_antiVehicle.safeSince = now;
		return false;
	}
	if (now < m_antiVehicle.safeSince)
		m_antiVehicle.safeSince = now; // new map
	if (now - m_antiVehicle.safeSince < kSafeSeconds || helpers == nullptr)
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
		for (const auto& piece : m_antiVehicle.walls)
			mine = mine || piece.first == w.entIndex;
		if (!mine)
			++others;
	}
	if (others == 0)
	{
		if (now >= m_antiVehicle.wallCommandNext)
		{
			m_antiVehicle.wallCommandNext = now + 5.0f;
			helpers->ClientCommand(m_pEdict, "emp_eng_recycle_walls\n");
			RCBOT_DIAG("[RCBOT2] anti-vehicle recycle-walls userid=%d pieces=%zu\n", userId, m_antiVehicle.walls.size());
		}
		return false;
	}
	// Other walls (refinery) must stay: only piece by piece, and only when he is near and has nothing else to do.
	const float dist = (wallAt - getOrigin()).Length2D();
	const bool free = m_buildAssign.stage == 0 && m_deploy.stage == 0 && m_turretBuild.refinery == 0 && m_revive.target == 0 &&
		m_heal.target == 0 && !hasActiveHumanCommanderOrder() && !hasSomeConditions(CONDITION_SEE_CUR_ENEMY);
	if (now - m_antiVehicle.safeSince > 90.0f)
	{
		RCBOT_DIAG("[RCBOT2] anti-vehicle wall-kept userid=%d pieces=%zu other_walls=%d dist=%.0f\n", userId, m_antiVehicle.walls.size(),
			others, dist);
		m_antiVehicle.walls.clear();
		m_antiVehicle.wallsLeft = false;
		return false;
	}
	if (!free || dist > kRecycleWalk)
		return false;
	takeEmpiresMovement("av-recycle");
	if (m_navGoal.active)
		endEmpiresNavmeshGoal("drop", "av-recycle", 0.0f);
	edict_t* piece = engine->PEntityOfEntIndex(m_antiVehicle.walls.front().first);
	const Vector target = CBotGlobals::worldCenter(piece);
	if ((target - getEyePosition()).Length() > kRecycleReach)
		setMoveTo(target);
	else
		stopMoving();
	setLookVector(target);
	setLookAtTask(LOOK_VECTOR, 0.5f);
	if ((target - getEyePosition()).Length() < kRecycleReach + 20.0f && isFacing(target) && now >= m_antiVehicle.wallCommandNext)
	{
		m_antiVehicle.wallCommandNext = now + 0.7f;
		helpers->ClientCommand(m_pEdict, "emp_eng_recycle\n");
		RCBOT_DIAG("[RCBOT2] anti-vehicle recycle-wall userid=%d piece=%d\n", userId, m_antiVehicle.walls.front().first);
	}
	return true;
}

bool CBotEmpires::handleEmpiresAntiVehicle()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pSchedules == nullptr || m_pEdict == nullptr || m_pEdict->IsFree() ||
		!isAlive() || EmpiresIsEngibot(m_pEdict))
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return false;
	const bool engineer = isEmpiresEngineerClass();

	// Running jobs first.
	if (m_antiVehicle.wall)
	{
		if (m_deploy.av && m_deploy.stage != 0 && handleEmpiresEngineerDeployables())
			return true;
		for (const auto& piece : m_deploy.pieceSeg)
			m_antiVehicle.walls.emplace_back(piece.first % 4096, piece.first / 4096);
		RCBOT_DIAG("[RCBOT2] anti-vehicle wall-done userid=%d pieces=%zu\n", engine->GetPlayerUserId(m_pEdict),
			m_deploy.pieceSeg.size());
		if (m_pButtons != nullptr)
			m_pButtons->letGo(IN_DUCK);
		m_deploy.pieceSeg.clear();
		m_deploy.av = false;
		m_antiVehicle.wall = false;
		m_antiVehicle.safeSince = now;
	}
	if (m_antiVehicle.turret)
	{
		if (m_buildAssign.stage > 0)
			return false; // finishing it
		if ((m_turretBuild.refinery != 0 || m_turretBuild.building != 0 || m_turretBuild.armed) && handleEmpiresRefineryTurret())
			return true;
		if (m_turretBuild.refinery == 0 && m_turretBuild.building == 0 && !m_turretBuild.armed)
			m_antiVehicle.turret = false;
	}
	if (engineer && m_antiVehicle.wallsLeft && tickEmpiresAvWalls(now))
		return true;

	if (now < m_antiVehicle.next && m_antiVehicle.next - now <= kCheckSeconds * 2.0f)
		return false;
	m_antiVehicle.next = now + kCheckSeconds;
	if (engineer && !m_antiVehicle.walls.empty())
		m_antiVehicle.wallsLeft = true;
	// SpikeOP 04.12.: allow engineers on a long open build walk (stage == 1, > 450 HU from site)
	// to take cover from enemy vehicles instead of walking straight into cannon fire; only active
	// on-site building blocks anti-vehicle cover (same rule as BuildAssignBlocksHurtCover).
	const bool buildBlocksAv = EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
		m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
		(m_buildAssign.spot - getOrigin()).Length2D());
	const bool buildWalkOnly = (m_buildAssign.stage == 1 && !buildBlocksAv);
	const bool cover = rcbot_empires_infantry_avoid_vehicles.GetBool();
	const bool wall = !buildWalkOnly && engineer && rcbot_empires_engineer_vehicle_walls.GetBool();
	const bool turret = !buildWalkOnly && engineer && rcbot_empires_engineer_vehicle_turrets.GetBool() && rcbot_empires_engineer_turrets.GetBool();
	if (!cover && !wall && !turret)
		return false;
	// A human's order goes on; vehicles, the commander and jobs at a body or crate too.
	if (hasActiveHumanCommanderOrder() || buildBlocksAv || m_revive.target != 0 || m_heal.target != 0 ||
		m_ammoCrate.stage != 0 || m_buildingAttack.mode != 0 || m_turretAttack.rocketUntil > 0.0f ||
		isEmpiresMortarActionActive() || isEmpiresMineActionActive() || commanderVehicleEntryActive() ||
		commanderDutyBlocksSideTasks() || empiresVehicleOwnsBot() || m_commanderEntry.stage != 0 ||
		m_commanderBuild.stage != 0 || lawlietBlocksWeapons() || EmpiresLawlietIsCrew(team, engine->IndexOfEdict(m_pEdict)) ||
		now < m_hurtCover.meshCoverUntil || m_shaken.active || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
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
		if (nearVehicles > 0 && (now >= m_antiVehicle.logNext || now < m_antiVehicle.logNext - 10.0f))
		{
			m_antiVehicle.logNext = now + 5.0f;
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
	if (m_antiVehicle.vehicle == engine->IndexOfEdict(vehicle) && now - m_antiVehicle.distAt > 0.1f && now - m_antiVehicle.distAt < 2.0f)
		in.closing = (m_antiVehicle.dist - in.dist) / (now - m_antiVehicle.distAt);
	m_antiVehicle.vehicle = engine->IndexOfEdict(vehicle);
	m_antiVehicle.dist = in.dist;
	m_antiVehicle.distAt = now;

	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop);
	in.canFight = (classId == EMP_CLASS_GRENADIER && empiresHasRocket()) || m_grenadeVehicle.active;

	// A hit engineer does not live through the 4 s of clicking (same match: 5 of 8 walls broken off).
	const bool fit = m_pPlayerInfo != nullptr && m_pPlayerInfo->GetHealth() >= 70 && now - m_skirmish.lastPolledHurtAt > 3.0f;
	if (wall && fit && now >= m_antiVehicle.wallNext && !m_antiVehicle.turret && m_deploy.stage == 0 && m_turretBuild.refinery == 0)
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
	if (turret && now >= m_antiVehicle.turretNext && !m_antiVehicle.wall && m_turretBuild.refinery == 0 && m_turretBuild.building == 0 && m_deploy.stage == 0)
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
				CClassInterface::getTeam(bot->getEdict()) == team && static_cast<CBotEmpires*>(bot)->m_antiVehicle.turret &&
				bot->distanceFrom(origin) < 1500.0f)
				mlNear = true; // a teammate is at it
		}
		in.turretAllowed = ownNear && !mlNear && !crowded && EmpiresTeamResources(team, resources) && resources >= 150.0f;
	}

	const Action action = Decide(in);
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (now >= m_antiVehicle.logNext || now < m_antiVehicle.logNext - 10.0f)
	{
		m_antiVehicle.logNext = now + 5.0f;
		RCBOT_DIAG("[RCBOT2] anti-vehicle state userid=%d vehicle=%d dist=%.0f sees=%d gun=%d closing=%.0f fight=%d engineer=%d wall=%d turret=%d action=%d\n",
			userId, m_antiVehicle.vehicle, in.dist, in.seesBot ? 1 : 0, in.gunOnBot ? 1 : 0, in.closing, in.canFight ? 1 : 0,
			engineer ? 1 : 0, in.wallAllowed ? 1 : 0, in.turretAllowed ? 1 : 0, int(action));
	}
	if (action == Action::Turret && startEmpiresAvTurret(vehicle, at, in.dist))
		return true;
	if (action == Action::Wall && startEmpiresAvWall(vehicle, at, in.dist))
		return true;
	if (action != Action::Cover || !cover)
		return false;
	if (EmpiresSkirmishLogic::BuildAssignBlocksHurtCover(
		m_buildAssign.stage, isEmpiresEngineerRepairActionActive(),
		(m_buildAssign.spot - origin).Length2D()))
		return false;
	const float pausedBefore = m_antiVehicle.cover.pausedUntil;
	if (!m_antiVehicle.cover.Take(now))
	{
		if (m_antiVehicle.cover.pausedUntil != pausedBefore)
			RCBOT_DIAG("[RCBOT2] stall-escalate who=avoid-vehicle stage=1 reason=covers-used userid=%d vehicle=%d dist=%.0f\n",
				userId, m_antiVehicle.vehicle, in.dist);
		return false;
	}
	// The hurt cover without a hit: same search, pause of our own commander's order and end of the cover. The line of
	// sight starts in front of the vehicle, else it would hit the vehicle itself.
	Vector toBot = origin - at;
	toBot.z = 0.0f;
	toBot = toBot.Length() > 1.0f ? toBot.Normalized() : Vector(1, 0, 0);
	m_antiVehicle.avoidCover = true;
	m_hurtCover.polledHurt = true;
	m_hurtCover.polledHurtInterruptEngineer = true;
	m_hurtCover.polledHurtDamage = 0;
	m_hurtCover.polledHurtOriginValid = true;
	m_hurtCover.polledHurtOrigin = at + toBot * (std::min)(190.0f, in.dist * 0.5f) + Vector(0, 0, 50);
	const bool hidden = hurt(nullptr, m_pPlayerInfo != nullptr ? m_pPlayerInfo->GetHealth() : 100, false);
	m_hurtCover.polledHurt = false;
	m_hurtCover.polledHurtInterruptEngineer = false;
	m_hurtCover.polledHurtOriginValid = false;
	m_antiVehicle.avoidCover = false;
	RCBOT_DIAG("[RCBOT2] anti-vehicle cover userid=%d vehicle=%d dist=%.0f gun_on_bot=%d class=%d found=%d nr=%d\n", userId,
		m_antiVehicle.vehicle, in.dist, in.gunOnBot ? 1 : 0, classId, m_hurtCover.meshCoverUntil > now ? 1 : 0, m_antiVehicle.cover.count);
	(void)hidden;
	return m_hurtCover.meshCoverUntil > now;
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
	// TODO 65: Out of sidearm's range, only defer the RPG to wait for mortar when mortar is usable
	// and not on cooldown/blocked; otherwise keep shooting instead of standing weaponless.
	const bool mortarReadySoon = gpGlobals != nullptr && gpGlobals->curtime >= m_mortar.soldierNext - 0.5f &&
		!isEmpiresMortarActionActive() && !m_shaken.active &&
		gpGlobals->curtime >= m_hurtCover.meshCoverUntil;
	return EmpiresSkirmishLogic::ShouldGrenadierWaitForMortar(
		distanceFrom(pEnemy), kMortarSoldierMin, best->getAmmo(this), kRocketReserve,
		!empiresMortarUnusable(), mortarReadySoon) ? nullptr : best;
}

void CBotEmpires::endEmpiresUnderVehicle(const char* result)
{
	EmpiresUnderVehicleState& u = m_underVehicle;
	if (u.vehicle > 0 && gpGlobals != nullptr && engine != nullptr && m_pEdict != nullptr)
		RCBOT_DIAG("[RCBOT2] under-vehicle end userid=%d veh=%d result=%s dur=%.2f speed=%.0f lateral=%.0f\n",
			engine->GetPlayerUserId(m_pEdict), u.vehicle, result, gpGlobals->curtime - u.since, u.speed, u.lateral);
	u = EmpiresUnderVehicleState();
}

// The game kills a player under an enemy vehicle in two ways only: a thin vertical trace at each wheel
// (CheckWheelCollisions 0x6969b0) and the stuck check of his own movement, which runs once per second
// (CEmpGameMovement::CheckStuck 0x394a90). Measures how often a bot is driven over and gets away with it.
void CBotEmpires::tickEmpiresUnderVehicle()
{
	if (gpGlobals == nullptr || engine == nullptr || m_pEdict == nullptr || m_pPlayerInfo == nullptr ||
		m_pPlayerInfo->IsDead() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0)
	{
		endEmpiresUnderVehicle("boarded");
		return;
	}
	constexpr float kHalfPlayer = 12.0f; // half width minus a little, so brushing past does not count
	const float now = gpGlobals->curtime;
	const Vector at = getOrigin();
	EmpiresUnderVehicleState& u = m_underVehicle;
	int inside = 0;
	float lateral = 0.0f;
	Vector vehicleAt(0, 0, 0);
	for (const EmpiresSnapshotVehicle& s : GetEmpiresWorldSnapshot().vehicles)
	{
		if (!s.alive || s.isWreck || s.team == getTeam() || s.edict == nullptr || s.edict->IsFree() ||
			(s.origin - at).Length2D() > 900.0f)
			continue;
		ICollideable* col = s.edict->GetCollideable();
		if (col == nullptr)
			continue;
		const Vector delta = at + Vector(0, 0, 36) - col->GetCollisionOrigin();
		Vector forward, right, up;
		AngleVectors(col->GetCollisionAngles(), &forward, &right, &up);
		const Vector local(DotProduct(delta, forward), -DotProduct(delta, right), DotProduct(delta, up));
		const Vector lo = col->OBBMins(), hi = col->OBBMaxs();
		if (local.x < lo.x - kHalfPlayer || local.x > hi.x + kHalfPlayer || local.y < lo.y - kHalfPlayer ||
			local.y > hi.y + kHalfPlayer || local.z < lo.z - 30.0f || local.z > hi.z + 30.0f)
			continue;
		inside = s.entIndex;
		lateral = std::fabs(local.x - (lo.x + hi.x) * 0.5f); // the vehicle front is entity +Y
		vehicleAt = col->GetCollisionOrigin();
		break;
	}
	if (inside != u.vehicle)
	{
		endEmpiresUnderVehicle("alive");
		if (inside > 0)
		{
			u.vehicle = inside;
			u.since = u.sampleAt = now;
			u.lateral = lateral;
			u.vehicleAt = vehicleAt;
		}
		return;
	}
	if (inside > 0 && now > u.sampleAt)
	{
		u.speed = (std::max)(u.speed, (vehicleAt - u.vehicleAt).Length2D() / (now - u.sampleAt));
		u.lateral = (std::min)(u.lateral, lateral);
		u.sampleAt = now;
		u.vehicleAt = vehicleAt;
	}
}

// Time acceleration bursts every shell at the muzzle (AGENTS.md); after two blocked arcs the rocket is better.
bool CBotEmpires::empiresMortarUnusable() const
{
	return gpGlobals == nullptr || gpGlobals->curtime - gpGlobals->realtime > 25.0f || gpGlobals->curtime < m_mortar.blockedUntil;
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
	if (m_mortar.soldierCheck > 0.0f && now >= m_mortar.soldierCheck && !isEmpiresMortarActionActive())
	{
		m_mortar.soldierCheck = 0.0f;
		edict_t* hit = m_mortar.soldier.get();
		IPlayerInfo* info = hit != nullptr && !hit->IsFree() && playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(hit) : nullptr;
		RCBOT_DIAG("[RCBOT2] mortar-soldier result userid=%d target=%d hp=%d->%d\n", engine->GetPlayerUserId(m_pEdict),
			hit != nullptr && !hit->IsFree() ? engine->IndexOfEdict(hit) : -1, m_mortar.soldierHp,
			info == nullptr || info->IsDead() ? 0 : info->GetHealth());
		m_mortar.soldier = nullptr;
	}
	if (!rcbot_empires_grenadier_mortar.GetBool() || now < m_mortar.soldierNext)
		return false;
	m_mortar.soldierNext = now + 0.4f;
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
		hasActiveHumanCommanderOrder() || m_buildingAttack.mode != 0 || m_turretAttack.rocketUntil > 0.0f ||
		isEmpiresMortarActionActive() || isEmpiresMineActionActive() || m_ammoCrate.stage != 0 || lawlietBlocksWeapons() ||
		empiresVehicleOwnsBot() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 || now < m_hurtCover.meshCoverUntil || m_shaken.active)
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
		if (++m_mortar.blocked >= 3)
		{
			m_mortar.blocked = 0;
			m_mortar.blockedUntil = now + 8.0f;
		}
		m_mortar.soldierNext = now + 1.0f;
		return false;
	}
	m_mortar.blocked = 0;
	if (m_skirmish.active)
		endEmpiresSkirmish("mortar-soldier");
	if (m_commanderMove.routeIssued && !m_commanderMove.finished && !m_commanderMove.failed)
	{
		// Keep our own commander's order: marked stuck, the existing retry plans it again after the shot.
		cancelNavigationAttempt("mortar-soldier");
		m_commanderMove.failed = true;
		m_commanderMove.stuck = true;
		m_commanderMove.retryAt = engine->Time() + 8.0f;
		m_commanderMove.orderRearmAt = engine->Time() + 8.0f;
	}
	takeEmpiresMovement("mortar-soldier");
	stopMoving();
	if (!requestEmpiresMortarAtPointOnce(point, true))
	{
		m_mortar.soldierNext = now + 5.0f;
		return false;
	}
	IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(enemy) : nullptr;
	m_mortar.soldier = enemy;
	m_mortar.soldierHp = info != nullptr ? info->GetHealth() : -1;
	m_mortar.soldierCheck = now + 5.0f;
	m_mortar.soldierNext = now + 6.0f;
	RCBOT_DIAG("[RCBOT2] mortar-soldier fire userid=%d target=%d dist=%.0f rockets=%d friend_dist=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), index, dist, rockets, friendDist < 1.0e8f ? friendDist : -1.0f);
	return true;
}
