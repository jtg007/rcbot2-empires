// Automatic Commander: takes the Commander seat, builds the base with emp_build and hands
// unfinished buildings to Engineers. Policy (what, in which order) is in
// bot_empires_commander_economy.h; the rules the game enforces are in
// reverse-engineering/notes/buildings.md ("Commander building via `emp_build`").
#include "bot_empires.h"
#include "bot_empires_build_request.h"
#include "bot_empires_binary.h"
#include "bot_empires_commander_vote.h"
#include "bot_empires_team_economy.h"
#include "in_buttons.h"
#include "bot_buttons.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_schedule.h"
#include "bot_empires_native_placement.h"
#include "bot_empires_building_exit.h"
#include "bot_empires_vehicle_clearance.h"

#include <chrono>
#include <cmath>
#include "bot_empires_spatial.h"
#include "bot_navmesh_api.h"
#include "engine/IEngineTrace.h"
#include "navmesh/util/UtilTrace.h"

#include "dt_send.h"
#include "server_class.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_team_director.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

extern IVEngineServer* engine;
extern IServerPluginHelpers* helpers;
extern IServerGameEnts* servergameents;

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player);
EmpiresBuildRequest::Queue& EmpiresBuildRequests(int team); // bot_empires_build_request.cpp
void EmpiresBuildRequestReply(edict_t* commander, const EmpiresBuildRequest::Request& request, const char* result,
	const char* text); // bot_empires_build_request.cpp

namespace
{
using namespace EmpiresCommanderEconomy;

constexpr float kTickSeconds = 1.0f;
// A human who sits in the CV or presses use next to it gets the seat: the bot leaves and
// no bot takes the seat again until this long after the last such sign.
constexpr float kHumanSeatHoldSeconds = 60.0f;
constexpr float kHumanUseRadius = 300.0f;
float s_humanCommanderUntil[4] = {};
bool s_testYieldRequest[4] = {};
EmpiresCommanderVote::TeamVoteState s_commVoteState[4];
int s_playerManagerEntIndex = -1;
int s_playerManagerSerial = -1;

edict_t* FindTeamCommandVehicleEdict(int team)
{
	if (engine == nullptr || gpGlobals == nullptr || (team != 2 && team != 3))
		return nullptr;
	const char* wantCv = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
		{
			if (sv.edict != nullptr && !sv.edict->IsFree() && std::strcmp(sv.className, wantCv) == 0)
				return sv.edict;
		}
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		if (std::strcmp(e->GetClassName(), wantCv) == 0)
			return e;
	}
	return nullptr;
}

const int* FindPlayerManagerWantsCommandArray()
{
	if (engine == nullptr || gpGlobals == nullptr)
		return nullptr;
	edict_t* pm = nullptr;
	if (s_playerManagerEntIndex > gpGlobals->maxClients && s_playerManagerEntIndex < gpGlobals->maxEntities)
	{
		edict_t* cached = engine->PEntityOfEntIndex(s_playerManagerEntIndex);
		if (cached != nullptr && !cached->IsFree() &&
			cached->m_NetworkSerialNumber == s_playerManagerSerial &&
			cached->GetClassName() != nullptr &&
			(std::strcmp(cached->GetClassName(), "emp_player_manager") == 0 ||
			 std::strcmp(cached->GetClassName(), "player_manager") == 0))
		{
			pm = cached;
		}
	}
	if (pm == nullptr)
	{
		s_playerManagerEntIndex = -1;
		s_playerManagerSerial = -1;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
				continue;
			if (std::strcmp(e->GetClassName(), "emp_player_manager") == 0 ||
				std::strcmp(e->GetClassName(), "player_manager") == 0)
			{
				pm = e;
				s_playerManagerEntIndex = i;
				s_playerManagerSerial = e->m_NetworkSerialNumber;
				break;
			}
		}
	}
	if (pm == nullptr)
		return nullptr;
	// Portable SendPropArray3 lookup (no binary offset fallback needed; works on Linux & Windows).
	return static_cast<const int*>(EmpiresFindEntityPropPtr(pm, "m_bWantsCommand", 0u));
}
constexpr float kVerifyDelay = 0.3f;
constexpr float kPointBlockSeconds = 15.0f;
constexpr float kHullClearance = 250.0f;     // a player inside the refinery hull gets it rejected
constexpr float kSearchRadius = 2048.0f;
constexpr float kShiftedSearchOffset = 1500.0f;
constexpr float kInvalidSkipRadius = 250.0f;
constexpr float kForwardBarracksDistance = 3500.0f; // factory farther from every own barracks: barracks first
constexpr float kForwardPadDistance = 3000.0f; // finished barracks/factory farther from every own pad: forward pad
constexpr float kEscortSeconds = 120.0f; // one escort at a time, then pick again
// With refinery_first: a refinery short of the first two re-sends after this (an engineer walks ~6000 HU in 30 s).
constexpr float kEscortSecondsRefineryShort = 60.0f;
constexpr int kMaxAssignTries = 6;
// Commander Engineer leaves the CV only for buildings this close to it, with no enemy
// near the building and no other Engineer within the helper range.
// Base zone: from the CV start out to the nearest own refinery + margin (user: not
// further than about the first refinery), clamped.
constexpr float kCommanderZoneMin = 4000.0f; // run 155132: 3023 lost prey standing at the base edge (4031)
constexpr float kCommanderZoneMax = 6000.0f;
constexpr float kCommanderZoneMargin = 1500.0f;
// Unfinished own buildings at which player requests wait; higher than the own plan's limit, because the
// asking player often builds it himself.
constexpr int kWishMaxUnfinished = 6;
constexpr float kWishRadius = 1800.0f;
constexpr float kWishedSeconds = 240.0f; // engineers prefer a requested building this long
// Farther than rcbot_empires_commander_drive_from: drive the CV first, stop this far
// before the building (at most half the way).
constexpr float kCommanderDriveStop = 700.0f;
constexpr float kCommanderWalkRange = 2500.0f; // after a stuck drive, walk only this far
// Pull the drive goal back towards the CV until it is clear of buildings: the goal used to
// lie in the BE barracks footprint (run 093847), the vehicle route skips detours around a
// building near its end, so the CV drove onto the barracks and the commander got out into
// a niche it could not leave for ~10 minutes.
bool CommanderDriveGoal(const Vector& at, const Vector& back, float cvDistance, Vector& result)
{
	// Leave room for the vehicle's arrival radius before the walk-range limit.
	const float maxStop = (std::min)(cvDistance, kCommanderWalkRange - 400.0f);
	const float firstStop = (std::min)(kCommanderDriveStop, cvDistance * 0.5f);
	const float angles[] = {0.0f, 0.5235988f, -0.5235988f, 1.0471976f, -1.0471976f,
		1.5707963f, -1.5707963f, 2.0943951f, -2.0943951f, 2.6179939f, -2.6179939f, 3.1415927f};
	for (float angle : angles)
	{
		const float c = std::cos(angle), s = std::sin(angle);
		const Vector direction(back.x * c - back.y * s, back.x * s + back.y * c, 0.0f);
		for (float stop = firstStop; stop <= maxStop; stop += 64.0f)
		{
			const Vector goal = at + direction * stop;
			if (!RCBotNavMesh::PointNearBuilding(goal, 150.0f))
			{
				RCBOT_DIAG("[RCBOT2] commander-drive-goal cv_distance=%.0f stop=%.0f angle=%.2f goal=(%.0f %.0f %.0f)\n",
					cvDistance, stop, angle, goal.x, goal.y, goal.z);
				result = goal;
				return true;
			}
		}
	}
	RCBOT_DIAG("[RCBOT2] commander-drive-goal none cv_distance=%.0f\n", cvDistance);
	return false;
}
constexpr float kCommanderDriveSeconds = 90.0f;
constexpr float kCommanderHuntSeconds = 120.0f;
constexpr float kCommanderHuntReach = 3000.0f; // the vehicle brain picks infantry up to 3000 away
Vector s_cvHome[4];
int s_cvHomeVehicle[4] = {}; // CV entity the home belongs to (new map, new CV)
int s_lastCommanderUserId[4] = {}; // Blocker 1A: sticky returning commander after self-build
constexpr float kCommanderBuildEnemyRange = 2000.0f;
constexpr float kCommanderBuildHelperRange = 2500.0f;

struct BuildingInfo
{
	int entity = 0;
	int type = -1;
	int health = 0;
	int maxHealth = 0;
	bool underConstruction = false; // m_bFullyBuilt not set yet (damaged finished buildings are not)
};

const char* RawEntity(edict_t* e)
{
	// Only used for fixed-offset reads (+0x118, +0x3a8, +0x3b4, +0x4a8, +0x4b0).
	if (!EmpiresBinaryOffsetsTrusted())
		return nullptr;
	IServerUnknown* unknown = e != nullptr ? e->GetUnknown() : nullptr;
	return reinterpret_cast<const char*>(unknown != nullptr ? unknown->GetBaseEntity() : nullptr);
}

// Rejected buildings stay in the edict list until the end of the frame with EFL_KILLME set.
bool MarkedForDeletion(edict_t* e)
{
	const char* raw = RawEntity(e);
	if (!EmpiresBinaryOffsetsTrusted())
		return false; // cannot tell: mark nothing
	return raw == nullptr || (*reinterpret_cast<const int*>(raw + 0x118) & 0x1) != 0;
}

bool IsClassPrefix(edict_t* e, const char* prefix)
{
	return e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
		std::strncmp(e->GetClassName(), prefix, std::strlen(prefix)) == 0;
}

// Exact class: IsClassPrefix matches a prefix, and emp_resource_point_prop (the model)
// has no m_iResIndex at +0x4b0 (read 1065353216 = 1.0f, emp_build rejected).
bool IsResourcePoint(edict_t* e)
{
	return e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
		std::strcmp(e->GetClassName(), "emp_resource_point") == 0;
}

int BuildingType(const char* className)
{
	// emp_building_vehiclefactory_panel, *_physbox and engineer-built emp_building_*_eng_* are no base buildings.
	if (std::strstr(className, "_eng") != nullptr || std::strstr(className, "panel") != nullptr ||
		std::strstr(className, "physbox") != nullptr)
		return -1;
	if (std::strstr(className, "refinery") != nullptr) return Refinery;
	if (std::strstr(className, "barracks") != nullptr) return Barracks;
	if (std::strstr(className, "vehiclefactory") != nullptr) return VehicleFactory;
	if (std::strstr(className, "armory") != nullptr) return Armory;
	if (std::strstr(className, "repairstation") != nullptr) return Repair;
	if (std::strstr(className, "radar") != nullptr) return Radar;
	if (std::strstr(className, "mgturret") != nullptr) return MgTurret;
	if (std::strstr(className, "mlturret") != nullptr) return MlTurret;
	return -1;
}

// Shared obstacle trace filter for directed base building exits (VF, Barracks, Repair Pad).
// Uses TRACE_EVERYTHING (CTraceFilter default) so world brushes, prop_static (rocks/cliffs/trees),
// prop_dynamic, buildings, and walls are all detected, while players and transient debris
// (emp_eng_crate, prop_physics_multiplayer) are ignored via EmpiresBuildingExit::ShouldHitExitObstacle.
class CExitLaneTraceFilter : public CTraceFilter
{
public:
	explicit CExitLaneTraceFilter(bool forVehicle) : m_forVehicle(forVehicle) {}

	bool ShouldHitEntity(IHandleEntity* handle, int) override
	{
		if (handle == nullptr)
			return true;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(handle);
		IServerNetworkable* networkable = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* edict = networkable != nullptr ? networkable->GetEdict() : nullptr;
		if (edict == nullptr || edict->IsFree())
			return false;
		const int idx = engine != nullptr ? engine->IndexOfEdict(edict) : 0;
		const bool isWorld = (idx == 0);
		const bool isClient = (gpGlobals != nullptr && idx > 0 && idx <= gpGlobals->maxClients);
		const char* cls = edict->GetClassName();
		const ICollideable* col = edict->GetCollideable();
		const bool isSolid = col == nullptr || col->GetSolid() != SOLID_NONE;
		const bool isTriggerOrNotSolid = col != nullptr &&
			(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0;
		const bool isBuiltMapObj = (cls != nullptr &&
			(std::strcmp(cls, "emp_eng_map_brush") == 0 || std::strcmp(cls, "emp_eng_map_model") == 0)) ?
			RCBotNavMesh::IsBuiltEmpiresMapObject(edict) : true;
		return EmpiresBuildingExit::ShouldHitExitObstacle(
			isWorld, isClient, cls, isSolid, isTriggerOrNotSolid, m_forVehicle, isBuiltMapObj);
	}

private:
	bool m_forVehicle = true;
};

const char* ClassifyExitTraceBlocker(const trace_t& hit)
{
	if (hit.m_pEnt == nullptr || servergameents == nullptr)
		return (hit.surface.name != nullptr && std::strcmp(hit.surface.name, "**studio**") == 0) ?
			"prop_static" : "worldspawn";
	edict_t* e = servergameents->BaseEntityToEdict(hit.m_pEnt);
	if (e == nullptr || e->IsFree())
		return "worldspawn";
	const int idx = engine != nullptr ? engine->IndexOfEdict(e) : 0;
	if (idx == 0)
		return (hit.surface.name != nullptr && std::strcmp(hit.surface.name, "**studio**") == 0) ?
			"prop_static" : "worldspawn";
	return e->GetClassName() != nullptr ? e->GetClassName() : "entity";
}

EmpiresBuildingExit::ExitYawSelection SelectBuildingExitYawAtFront(int buildType, int team, const Vector& at,
	float frontYaw)
{
	const EmpiresBuildingExit::BuildingExitSpec spec = EmpiresBuildingExit::SpecForDirectedBuilding(buildType, team);
	if (!spec.valid)
		return {};
	if (enginetrace == nullptr)
	{
		EmpiresBuildingExit::ExitYawSelection fallback;
		fallback.hasClearYaw = true;
		fallback.allExitsClear = true;
		fallback.frontExitClear = true;
		fallback.clearExits = spec.exitCount;
		fallback.totalExits = spec.exitCount;
		fallback.chosenYawDeg = EmpiresBuildingExit::NormalizeAngleDeg(frontYaw + spec.preferredBuildingYawOffsetDeg);
		fallback.chosenTurnDeg = 0.0f;
		fallback.minClearDistance = spec.exitCount > 0 ? spec.exits[0].runoutDist : 0.0f;
		return fallback;
	}
	CExitLaneTraceFilter filter(spec.forVehicle);
	const unsigned int traceMask = spec.forVehicle ? MASK_SOLID : MASK_PLAYERSOLID;
	const auto sampleGround = [&](float px, float py, float refZ, float waterCheckH) -> EmpiresBuildingExit::GroundSampleResult
	{
		EmpiresBuildingExit::GroundSampleResult res;
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(px, py, refZ + 140.0f), Vector(px, py, refZ - 260.0f));
		enginetrace->TraceRay(ray, traceMask, &filter, &hit);
		res.startSolid = hit.startsolid || hit.allsolid;
		res.hit = !res.startSolid && hit.fraction < 1.0f;
		res.hitSky = hit.DidHit() && ((hit.surface.flags & SURF_SKY) != 0);
		res.groundZ = hit.endpos.z;
		res.normalZ = hit.plane.normal.z;
		const float checkZ = res.hit ? res.groundZ : refZ;
		res.inWater =
			((enginetrace->GetPointContents(Vector(px, py, checkZ + 8.0f)) & MASK_WATER) != 0) ||
			((enginetrace->GetPointContents(Vector(px, py, checkZ + waterCheckH)) & MASK_WATER) != 0);
		return res;
	};
	const auto sweepHull = [&](float x0, float y0, float z0, float x1, float y1, float z1,
		float boxHalf, float hullBottomZ, float hullTopZ) -> EmpiresBuildingExit::HullSweepResult
	{
		EmpiresBuildingExit::HullSweepResult res;
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(x0, y0, z0), Vector(x1, y1, z1),
			Vector(-boxHalf, -boxHalf, hullBottomZ), Vector(boxHalf, boxHalf, hullTopZ));
		enginetrace->TraceRay(ray, traceMask, &filter, &hit);
		res.startSolid = hit.startsolid || hit.allsolid;
		res.fraction = hit.fraction;
		if (res.startSolid || hit.fraction < 1.0f)
			res.blockerClass = ClassifyExitTraceBlocker(hit);
		return res;
	};
	return EmpiresBuildingExit::SelectBestExitYaw(spec, at.x, at.y, at.z, frontYaw, sampleGround, sweepHull);
}

int CountWalls(const Vector& at)
{
	int count = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr && !MarkedForDeletion(e) &&
			std::strncmp(e->GetClassName(), "emp_", 4) == 0 && std::strstr(e->GetClassName(), "wall") != nullptr &&
			(CBotGlobals::entityOrigin(e) - at).Length2D() < 600.0f)
			++count;
	}
	return count;
}

// Ground height at (x, y) near z.
float GroundAt(const float x, const float y, const float z)
{
	CTraceFilterWorldOnly filter;
	Ray_t ray;
	trace_t hit;
	ray.Init(Vector(x, y, z + 120.0f), Vector(x, y, z - 300.0f));
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	return !hit.startsolid && hit.fraction < 1.0f ? hit.endpos.z : z;
}

// Fallback search centres for a building whose spot is not free near the CV (emp_palmbay NF: the
// 1200 x 1200 factory box hits map geometry everywhere within 3900 of the CV, TODO 5.8c). The game
// allows building far from the CV while a living non-Commander teammate is within 4000
// (CEmpGameRules::CanBuildAt, RE buildings.md), so the search circles go around teammates, nearest to
// the CV first, one per 2500 units, at most kMaxTeammateCenters.
constexpr size_t kMaxTeammateCenters = 6;
constexpr float kMaxTeammateCenterDistance = 4500.0f; // centres stay in the own base area
std::vector<Vector> TeammateSearchCenters(int team, const Vector& cv, const edict_t* commander)
{
	std::vector<Vector> found;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = engine->PEntityOfEntIndex(i);
		if (player == nullptr || player->IsFree() || player == commander || CClassInterface::getTeam(player) != team ||
			!CBotGlobals::entityIsAlive(player))
			continue;
		const Vector at = CBotGlobals::entityOrigin(player);
		if ((at - cv).Length2D() <= kMaxTeammateCenterDistance) // not a teammate far forward: the factory would stand mid-map
			found.push_back(at);
	}
	std::sort(found.begin(), found.end(), [&](const Vector& a, const Vector& b) {
		return (a - cv).LengthSqr() < (b - cv).LengthSqr();
	});
	std::vector<Vector> centers;
	for (const Vector& candidate : found)
	{
		bool near = false;
		for (const Vector& chosen : centers)
			near = near || (candidate - chosen).Length() < 2500.0f;
		if (!near)
			centers.push_back(candidate);
		if (centers.size() >= kMaxTeammateCenters)
			break;
	}
	return centers;
}

// Reserved drive lanes (own CV exit corridor + existing VF/Repair Pad drive-out strips).
// isOwnCv=true marks the AP 4 own-CV corridor; building lanes (isOwnCv=false) are always hard.
struct Lane { Vector a, b; float halfWidth; bool isOwnCv = false; };

// Pre-sorted radial (dx, dy) grid offsets for budgeted near-base scans (nearest first -> instant early exit).
const std::vector<std::pair<int, int>>& RadialGridOffsets(int radius, int step, int minRadius)
{
	struct CacheEntry
	{
		int radius = 0;
		int step = 0;
		int minRadius = 0;
		std::vector<std::pair<int, int>> offsets;
	};
	static std::vector<CacheEntry> s_cache;
	for (const CacheEntry& entry : s_cache)
		if (entry.radius == radius && entry.step == step && entry.minRadius == minRadius)
			return entry.offsets;
	CacheEntry fresh;
	fresh.radius = radius;
	fresh.step = step;
	fresh.minRadius = minRadius;
	const int r2Max = radius * radius;
	const int r2Min = minRadius * minRadius;
	for (int dx = -radius; dx <= radius; dx += step)
		for (int dy = -radius; dy <= radius; dy += step)
		{
			const int d2 = dx * dx + dy * dy;
			if (d2 >= r2Min && d2 <= r2Max)
				fresh.offsets.push_back({dx, dy});
		}
	std::sort(fresh.offsets.begin(), fresh.offsets.end(),
		[](const std::pair<int, int>& a, const std::pair<int, int>& b)
		{
			const int da = a.first * a.first + a.second * a.second;
			const int db = b.first * b.first + b.second * b.second;
			if (da != db)
				return da < db;
			if (a.first != b.first)
				return a.first < b.first;
			return a.second < b.second;
		});
	s_cache.push_back(std::move(fresh));
	return s_cache.back().offsets;
}

// Resumable, frame-budgeted near-base ground scan (Blocker 4 + Blocker 3B):
// Replaces the synchronous 4,071-point FindNearFactorySite loop that caused 107-151 ms server
// frame freezes on Palmbay, and also serves as a budgeted Repair Pad fallback when dense
// displacement navmeshes truncate SearchBarracksCandidates inside a VF footprint.
struct NearBuildingScan
{
	bool active = false;
	bool ready = false;
	bool found = false;
	int team = 0;
	int buildingType = VehicleFactory;
	int radius = 3600;
	int step = 100;
	int minRadius = 400;
	bool skipRange = true;
	EmpiresNativePlacement::ContextIdentity context;
	Vector cv = Vector(0, 0, 0);
	Vector anchor = Vector(0, 0, 0);
	std::vector<Vector> excluded;
	std::vector<Lane> lanes;
	Vector boxMins = Vector(0, 0, 0);
	Vector boxMaxs = Vector(0, 0, 0);
	float frontYaw = 0.0f;
	Vector site = Vector(0, 0, 0);
	Vector cvOnMesh = Vector(0, 0, 0);
	bool cvMesh = false;
	std::size_t index = 0;
	int clear = 0;
	int unreachable = 0;
	int noLane = 0;
	int steps = 0;
	long long us = 0;
	float startedAt = 0.0f;

	bool SameInputs(int bType, const Vector& c, const Vector& a, const std::vector<Vector>& ex) const
	{
		if (buildingType != bType || (cv - c).LengthSqr() > 4.0f || (anchor - a).LengthSqr() > 4.0f ||
			excluded.size() != ex.size())
			return false;
		for (std::size_t i = 0; i < ex.size(); ++i)
			if ((excluded[i] - ex[i]).LengthSqr() > 4.0f)
				return false;
		return true;
	}
};

void StartNearBuildingScan(NearBuildingScan& scan, const EmpiresNativePlacement::ContextIdentity& context,
	int team, int buildingType, const Vector& cv, const Vector& anchor, const std::vector<Vector>& excluded,
	const std::vector<Lane>& lanes, const Vector& boxMins, const Vector& boxMaxs, float frontYaw,
	int radius, int step, int minRadius, bool skipRange, float now)
{
	scan = NearBuildingScan();
	scan.active = true;
	scan.team = team;
	scan.buildingType = buildingType;
	scan.radius = radius;
	scan.step = step;
	scan.minRadius = minRadius;
	scan.skipRange = skipRange;
	scan.context = context;
	scan.cv = cv;
	scan.anchor = anchor;
	scan.excluded = excluded;
	scan.lanes = lanes;
	scan.boxMins = boxMins;
	scan.boxMaxs = boxMaxs;
	scan.frontYaw = frontYaw;
	scan.startedAt = now;
	scan.cvMesh = RCBotNavMesh::ClosestPointOnMesh(cv, 600.0f, scan.cvOnMesh);
}

bool StepNearBuildingScan(NearBuildingScan& scan, long long budgetUs,
	const EmpiresPlacementFallback::RejectedSpotCache* rejectedSpots, float now)
{
	if (enginetrace == nullptr)
	{
		scan.active = false;
		scan.ready = true;
		scan.found = false;
		return true;
	}
	const std::vector<std::pair<int, int>>& offsets = RadialGridOffsets(scan.radius, scan.step, scan.minRadius);
	const auto stepStart = std::chrono::steady_clock::now();
	++scan.steps;
	CTraceFilterWorldOnly filter;
	int sinceCheck = 0;
	for (; scan.index < offsets.size(); ++scan.index)
	{
		if (budgetUs > 0 && ++sinceCheck >= 8)
		{
			sinceCheck = 0;
			if (std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - stepStart).count() >= budgetUs)
				break;
		}
		const float dx = static_cast<float>(offsets[scan.index].first);
		const float dy = static_cast<float>(offsets[scan.index].second);
		const Vector top(scan.anchor.x + dx, scan.anchor.y + dy, scan.anchor.z + 800.0f);
		if (!scan.skipRange && (Vector(top.x, top.y, 0.0f) - Vector(scan.cv.x, scan.cv.y, 0.0f)).Length2D() >
			EmpiresCommanderEconomy::kMaxPadFallbackCvRangeHu)
			continue;
		Ray_t ray;
		ray.Init(top, top - Vector(0, 0, 2400.0f));
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
		if (hit.startsolid || hit.fraction >= 1.0f)
			continue;
		const Vector at = hit.endpos + Vector(0, 0, 1.0f);
		bool skip = rejectedSpots != nullptr && rejectedSpots->IsBlocked(scan.buildingType, at.x, at.y, at.z, now);
		for (const Vector& bad : scan.excluded)
			skip = skip || (at - bad).Length2D() < 400.0f;
		if (skip || EmpiresPlacementFallback::CanPlaceWithFallback(
			scan.context, at, scan.buildingType, nullptr, scan.skipRange).result != EmpiresNativePlacement::Result::Valid)
			continue;
		++scan.clear;
		Vector mesh;
		if (scan.cvMesh && (!RCBotNavMesh::ClosestPointOnMesh(at, 150.0f, mesh) || std::fabs(mesh.z - at.z) > 64.0f ||
			!RCBotNavMesh::CanReachComponent(scan.cvOnMesh, mesh)))
		{
			++scan.unreachable; // Palmbay BE: the rock plateau south of the base (-4600 -11900, z -2079)
			continue;
		}
		if (!scan.lanes.empty())
		{
			bool hitsLane = false;
			if (scan.buildingType == Repair)
			{
				for (float yaw = 0.0f; yaw < 180.0f && !hitsLane; yaw += 45.0f)
					for (const Lane& lane : scan.lanes)
						if (EmpiresCommanderEconomy::LaneHitsBox(at.x, at.y, yaw, scan.boxMins.x, scan.boxMins.y,
								scan.boxMaxs.x, scan.boxMaxs.y, lane.a.x, lane.a.y, lane.b.x, lane.b.y, lane.halfWidth))
						{
							hitsLane = true;
							break;
						}
			}
			else
			{
				for (const Lane& lane : scan.lanes)
					if (EmpiresCommanderEconomy::LaneHitsBox(at.x, at.y, 0.0f, scan.boxMins.x, scan.boxMins.y,
							scan.boxMaxs.x, scan.boxMaxs.y, lane.a.x, lane.a.y, lane.b.x, lane.b.y, lane.halfWidth))
					{
						hitsLane = true;
						break;
					}
			}
			if (hitsLane)
			{
				++scan.noLane;
				continue;
			}
		}
		if (!SelectBuildingExitYawAtFront(scan.buildingType, scan.team, at, scan.frontYaw).hasClearYaw)
		{
			++scan.noLane;
			continue;
		}
		// Radial order guarantees the first valid point is nearest to the anchor -> early exit.
		scan.site = at;
		scan.found = true;
		scan.index = offsets.size();
		break;
	}
	scan.us += std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - stepStart).count();
	if (scan.index < offsets.size())
		return false;
	scan.active = false;
	scan.ready = true;
	const float cvDist = scan.found ? (scan.site - scan.cv).Length2D() : 0.0f;
	if (scan.buildingType == VehicleFactory)
		RCBOT_DIAG("[RCBOT2] commander-econ factory-site near clear=%d unreachable=%d no_lane=%d found=%d site=(%.0f %.0f %.0f) cv_distance=%.0f us=%lld steps=%d\n",
			scan.clear, scan.unreachable, scan.noLane, scan.found ? 1 : 0,
			scan.found ? scan.site.x : 0.0f, scan.found ? scan.site.y : 0.0f, scan.found ? scan.site.z : 0.0f,
			cvDist, scan.us, scan.steps);
	else
		RCBOT_DIAG("[RCBOT2] commander-econ pad-site near clear=%d unreachable=%d no_lane=%d found=%d site=(%.0f %.0f %.0f) cv_distance=%.0f us=%lld steps=%d\n",
			scan.clear, scan.unreachable, scan.noLane, scan.found ? 1 : 0,
			scan.found ? scan.site.x : 0.0f, scan.found ? scan.site.y : 0.0f, scan.found ? scan.site.z : 0.0f,
			cvDist, scan.us, scan.steps);
	return true;
}

static NearBuildingScan s_nearFactoryScan[4];
static NearBuildingScan s_nearPadScan[4];

// Remote factory site (TODO 5.8c, emp_palmbay NF): ground scan around the CV for a spot where the factory
// box is free (native obstruction flags without the CV-distance flag 0x8). Prefers a cluster of free points
// (at least 3 free neighbours within 450), nearest to the CV; spots near excluded ones are skipped.
// The ground scan below takes 70-90 ms on Palmbay (about 3400 columns, run 20261205-153303). It runs as a
// resumable scan: each step stops after budgetUs (0 = to the end), and the caller resumes it next server frame.
struct RemoteFactoryScan
{
	bool active = false;
	bool ready = false;
	bool found = false;
	int team = 0;
	EmpiresNativePlacement::ContextIdentity context;
	Vector cv = Vector(0, 0, 0);
	Vector enemyCv = Vector(0, 0, 0);
	std::vector<Vector> excluded;
	Vector site = Vector(0, 0, 0);
	Vector cvOnMesh = Vector(0, 0, 0);
	bool cvMesh = false;
	int column = 0; // next (dx, dy) column, row-major
	int offMesh = 0;
	int steps = 0;
	long long us = 0;
	float startedAt = 0.0f;
	std::vector<Vector> clear;

	bool SameInputs(const Vector& c, const Vector& e, const std::vector<Vector>& ex) const
	{
		if ((cv - c).LengthSqr() > 1.0f || (enemyCv - e).LengthSqr() > 1.0f || excluded.size() != ex.size())
			return false;
		for (std::size_t i = 0; i < ex.size(); ++i)
			if ((excluded[i] - ex[i]).LengthSqr() > 1.0f)
				return false;
		return true;
	}
};

constexpr float kRemoteScanRadius = 11500.0f, kRemoteScanStep = 350.0f;
constexpr int kRemoteScanSide = static_cast<int>(2.0f * kRemoteScanRadius / kRemoteScanStep) + 1;

void StartRemoteFactoryScan(RemoteFactoryScan& scan, const EmpiresNativePlacement::ContextIdentity& context,
	int team, const Vector& cv, const Vector& enemyCv, const std::vector<Vector>& excluded, float now)
{
	scan = RemoteFactoryScan();
	scan.active = true;
	scan.team = team;
	scan.context = context;
	scan.cv = cv;
	scan.enemyCv = enemyCv;
	scan.excluded = excluded;
	scan.startedAt = now;
	// The site needs walkable, reachable ground: Palmbay BE picked a navmesh-less rock plateau
	// (-1168 -7628) ringed by cliffs; the engineer never got there and no vehicle could leave.
	scan.cvMesh = RCBotNavMesh::ClosestPointOnMesh(cv, 600.0f, scan.cvOnMesh);
}

// Remote factory site (TODO 5.8c, emp_palmbay NF): ground scan around the CV for a spot where the factory
// box is free (native obstruction flags without the CV-distance flag 0x8). Prefers a cluster of free points
// (at least 3 free neighbours within 450), nearest to the CV; spots near excluded ones are skipped.
// Returns true when the scan is complete (result in scan.found / scan.site).
bool StepRemoteFactoryScan(RemoteFactoryScan& scan, long long budgetUs)
{
	if (enginetrace == nullptr)
	{
		scan.active = false;
		scan.ready = true;
		scan.found = false;
		return true;
	}
	// 11500 covers Palmbay BE's SE plateau (~10000 from BE CV) and 2400 down reaches the
	// beach/valley (~750 below the CV plateau, where the old 1500 ray stopped short).
	constexpr float kScanRadius = kRemoteScanRadius, kScanStep = kRemoteScanStep;
	constexpr float kNeighbourRadius = kScanStep * 1.55f;
	const auto stepStart = std::chrono::steady_clock::now();
	++scan.steps;
	CTraceFilterWorldOnly filter;
	const Vector& cv = scan.cv;
	int sinceCheck = 0;
	for (; scan.column < kRemoteScanSide * kRemoteScanSide; ++scan.column)
	{
		if (budgetUs > 0 && ++sinceCheck >= 16)
		{
			sinceCheck = 0;
			if (std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count() >= budgetUs)
				break;
		}
		const float dx = -kScanRadius + (scan.column / kRemoteScanSide) * kScanStep;
		const float dy = -kScanRadius + (scan.column % kRemoteScanSide) * kScanStep;
		if (dx * dx + dy * dy > kScanRadius * kScanRadius)
			continue;
		const Vector top(cv.x + dx, cv.y + dy, cv.z + 800.0f);
		Ray_t ray;
		ray.Init(top, top - Vector(0, 0, 2400.0f));
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
		if (hit.startsolid || hit.fraction >= 1.0f)
			continue;
		const Vector at = hit.endpos + Vector(0, 0, 1.0f);
		// Own half only: closer to our CV than to the enemy's (no factory mid-map or at the enemy).
		bool skip = (at - cv).Length2D() >= (at - scan.enemyCv).Length2D();
		for (const Vector& bad : scan.excluded)
			skip = skip || (at - bad).Length2D() < 1500.0f;
		if (skip)
			continue;
		Vector mesh;
		if (scan.cvMesh && (!RCBotNavMesh::ClosestPointOnMesh(at, 150.0f, mesh) || std::fabs(mesh.z - at.z) > 64.0f ||
			!RCBotNavMesh::CanReachComponent(scan.cvOnMesh, mesh)))
		{
			++scan.offMesh;
			continue;
		}
		if (EmpiresPlacementFallback::CanPlaceWithFallback(scan.context, at, 5, nullptr, true).result == EmpiresNativePlacement::Result::Valid)
			scan.clear.push_back(at);
	}
	scan.us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - stepStart).count();
	if (scan.column < kRemoteScanSide * kRemoteScanSide)
		return false;
	bool found = false;
	float bestDistance = 0.0f;
	// Prefer a strong cluster (>= 3 neighbours); fall back to >= 1 neighbour so small flat clearings
	// still work while filtering out lone measurement-noise samples.
	for (int minNeighbours : {3, 1})
	{
		for (const Vector& candidate : scan.clear)
		{
			int neighbours = 0;
			for (const Vector& other : scan.clear)
				if (&other != &candidate && (other - candidate).Length2D() < kNeighbourRadius)
					++neighbours;
			if (neighbours < minNeighbours)
				continue;
			const float d = (candidate - cv).Length2D();
			if (found && d >= bestDistance)
				continue;
			if (!SelectBuildingExitYawAtFront(VehicleFactory, scan.team, candidate, 0.0f).hasClearYaw)
				continue;
			scan.site = candidate;
			bestDistance = d;
			found = true;
		}
		if (found)
			break;
	}
	scan.found = found;
	scan.active = false;
	scan.ready = true;
	RCBOT_DIAG("[RCBOT2] commander-econ factory-site scan clear=%zu off_mesh=%d found=%d site=(%.0f %.0f %.0f) cv_distance=%.0f us=%lld steps=%d\n",
		scan.clear.size(), scan.offMesh, found ? 1 : 0, found ? scan.site.x : 0.0f, found ? scan.site.y : 0.0f,
		found ? scan.site.z : 0.0f, found ? bestDistance : 0.0f, scan.us, scan.steps);
	return true;
}

static RemoteFactoryScan s_remoteFactoryScan[4];

// 3.20: where the team knows an enemy is (fair intel); with rcbot_empires_fair_intel off the live position.
// Valid spots around an asking player, nearest first, on rings 200 apart. The navmesh candidates of the base
// search are too sparse for one place: no pad, radar or factory spot in 13-37 of them (20261204-185200).
static EmpiresSpatial::SearchResult FindWishSpots(const EmpiresNativePlacement::ContextIdentity& context, const Vector& at,
	const int type, const EmpiresPlacementFallback::RejectedSpotCache* rejectedSpots = nullptr, float now = 0.0f)
{
	EmpiresSpatial::SearchResult result;
	if (enginetrace == nullptr)
		return result;
	CTraceFilterWorldOnly filter;
	Vector atMesh;
	const bool mesh = RCBotNavMesh::ClosestPointOnMesh(at, 400.0f, atMesh);
	for (float radius = 200.0f; radius <= kWishRadius && result.accepted.size() < EmpiresSpatial::MaxAccepted; radius += 200.0f)
	{
		const int steps = int(6.2831853f * radius / 250.0f) + 1;
		for (int i = 0; i < steps && result.accepted.size() < EmpiresSpatial::MaxAccepted; ++i)
		{
			const float angle = 6.2831853f * float(i) / float(steps);
			const Vector top(at.x + std::cos(angle) * radius, at.y + std::sin(angle) * radius, at.z + 250.0f);
			Ray_t ray;
			ray.Init(top, top - Vector(0, 0, 900.0f));
			trace_t hit;
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
			if (hit.startsolid || hit.fraction >= 1.0f)
				continue;
			const Vector spot = hit.endpos + Vector(0, 0, 1.0f);
			// Same level as the player, not the trench beside him (turret 335 below, 20261204-185622).
			if (std::fabs(spot.z - at.z) > (std::max)(120.0f, radius * 0.35f))
				continue;
			if (rejectedSpots != nullptr && rejectedSpots->IsBlocked(type, spot.x, spot.y, spot.z, now))
			{
				++result.rejectedSkipped;
				continue;
			}
			++result.nativeQueries;
			const auto placement = EmpiresPlacementFallback::CanPlaceWithFallback(context, spot, type);
			if (placement.usedFallback)
				result.usedGeometricFallback = true;
			if (placement.result == EmpiresNativePlacement::Result::Unavailable)
			{
				++result.unavailable;
				result.accepted.clear();
				result.hasSelected = false;
				result.status = EmpiresSpatial::Status::Unavailable;
				return result;
			}
			if (placement.result != EmpiresNativePlacement::Result::Valid)
			{
				++result.invalid;
				continue;
			}
			Vector spotMesh;
			if (mesh && (!RCBotNavMesh::ClosestPointOnMesh(spot, 150.0f, spotMesh) || std::fabs(spotMesh.z - spot.z) > 64.0f ||
				!RCBotNavMesh::CanReachComponent(atMesh, spotMesh)))
				continue;
			EmpiresSpatial::BarracksPlacementCandidate candidate;
			candidate.origin = {spot.x, spot.y, spot.z};
			candidate.distanceSquared = double(radius) * radius;
			candidate.nativeValidity = EmpiresNativePlacement::Result::Valid;
			result.accepted.push_back(candidate);
		}
	}
	result.valid = unsigned(result.accepted.size());
	result.hasSelected = !result.accepted.empty();
	if (result.hasSelected)
	{
		result.selected = result.accepted.front();
		result.status = EmpiresSpatial::Status::Found;
	}
	return result;
}

static bool EnemyKnownAt(int team, edict_t* enemy, Vector& at)
{
	return EmpiresTeamIntelKnownPos(team, enemy, at);
}

// Stop short of a resource point: the site check wants every friend >= kHullClearance from it, and the
// point's prop sits at its centre (Canyon 20261129-003123: #10 jumped 35 s against prop #65 at res_6 and
// blocked its own refinery). Shared by the base escort and the TODO 25 lane escorts.
static Vector EscortStandoffGoal(CBotEmpires* escort, const Vector& point)
{
	Vector escortGoal = point;
	if (escort == nullptr || rcbot_empires_escort_standoff.GetFloat() <= 0.0f)
		return escortGoal;
	const float standoff = (std::max)(rcbot_empires_escort_standoff.GetFloat(), kHullClearance + 100.0f);
	Vector toward = CBotGlobals::entityOrigin(escort->getEdict()) - point;
	toward.z = 0.0f;
	const float baseYaw = toward.Length2D() > 1.0f ? std::atan2(toward.y, toward.x) : 0.0f;
	for (int step = 0; step < 8; ++step)
	{
		// 0, +45, -45, +90, -90 ... degrees from the engineer's side
		const float yaw = baseYaw + static_cast<float>((step + 1) / 2) * (step % 2 == 1 ? 1.0f : -1.0f) * 0.785398f;
		const Vector probe(point.x + std::cos(yaw) * standoff, point.y + std::sin(yaw) * standoff, point.z);
		Vector onMesh;
		if (!RCBotNavMesh::ClosestPointOnMesh(probe, 300.0f, onMesh))
			continue;
		const float fromPoint = (onMesh - point).Length2D();
		if (fromPoint < kHullClearance + 50.0f || fromPoint > kNearVehicleRange - 400.0f ||
			std::fabs(onMesh.z - point.z) > 200.0f)
			continue;
		escortGoal = onMesh;
		break;
	}
	return escortGoal;
}

static bool EnemyKnownNear(int team, edict_t* enemy, const Vector& to, float range, bool flat)
{
	Vector at;
	if (!EnemyKnownAt(team, enemy, at))
		return false;
	return (flat ? (at - to).Length2D() : (at - to).Length()) < range;
}

Vector EnemyCommanderOrigin(const Vector& at, int team, bool* outFound = nullptr)
{
	// 3.20: the enemy base as the team knows it (live sighting, last sighting, else round-start spawn).
	Vector known;
	bool live = false;
	if (EmpiresFairIntelEnabled(team) && EmpiresTeamIntelEnemyBase(team, known, live))
	{
		if (outFound != nullptr)
			*outFound = true;
		return known;
	}
	const char* enemyClass = team == 2 ? "emp_imp_commander" : "emp_nf_commander";
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsClassPrefix(e, enemyClass))
		{
			if (outFound != nullptr)
				*outFound = true;
			return CBotGlobals::entityOrigin(e);
		}
	}
	if (outFound != nullptr)
		*outFound = false;
	return at + Vector(1, 0, 0);
}

// Heading from a building spot toward the front: the vehicle route to the enemy
// CV, direction to the route point ~1500 out (the first leg, not the straight
// line, which on bent maps points into the base wall). Straight map without
// route: line to the enemy CV. Else false.
bool FrontYawUncached(const Vector& at, int team, float& yaw, const char*& source);

// The route search costs 10-20 ms and the refinery-turret search asks every 2 s per
// engineer from inside the refinery (run 20261112-170244: 873 detour no-start lines in
// 8 min). Same spot (64 grid) and team within 60 s: reuse the answer.
bool FrontYaw(const Vector& at, int team, float& yaw, const char*& source)
{
	struct Cached { int x, y, team; float until, yaw; const char* source; bool ok; };
	static std::vector<Cached> cache;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const int cx = int(std::floor(at.x / 64.0f)), cy = int(std::floor(at.y / 64.0f));
	for (Cached& c : cache)
		if (c.x == cx && c.y == cy && c.team == team && now < c.until && now >= c.until - 60.0f)
		{
			yaw = c.yaw;
			source = c.source;
			return c.ok;
		}
	const bool ok = FrontYawUncached(at, team, yaw, source);
	cache.erase(std::remove_if(cache.begin(), cache.end(), [&](const Cached& c) {
		return now >= c.until || now < c.until - 60.0f || (c.x == cx && c.y == cy && c.team == team); }), cache.end());
	cache.push_back({cx, cy, team, now + 60.0f, yaw, source, ok});
	return ok;
}

bool FrontYawUncached(const Vector& at, int team, float& yaw, const char*& source)
{
	bool hasEnemy = false;
	const Vector enemy = EnemyCommanderOrigin(at, team, &hasEnemy);
	bool hasNavDir = false;
	float navYaw = 0.0f;
	const char* navSource = "none";
	if (hasEnemy && RCBotNavMesh::IsLoaded() && rcbot_empires_front_field.GetBool())
	{
		Vector aim;
		if (RCBotNavMesh::VehicleFieldLeg(team, enemy, at, 1500.0f, 150.0f, 60.0f, aim) && (aim - at).Length2D() > 100.0f)
		{
			navYaw = std::atan2(aim.y - at.y, aim.x - at.x) * 180.0f / 3.14159265f;
			navSource = "field";
			hasNavDir = true;
		}
	}
	else if (hasEnemy && RCBotNavMesh::IsLoaded())
	{
		RCBotNavMesh::Path route;
		if (RCBotNavMesh::BuildVehiclePath(at, enemy, route, 150.0f) == RCBotNavMesh::PathResult::SUCCESS &&
			!route.points.empty())
		{
			Vector prev = at, aim = route.points.back();
			float walked = 0.0f;
			for (const Vector& p : route.points)
			{
				walked += (p - prev).Length2D();
				prev = p;
				if (walked >= 1500.0f)
				{
					aim = p;
					break;
				}
			}
			if ((aim - at).Length2D() > 100.0f)
			{
				navYaw = std::atan2(aim.y - at.y, aim.x - at.x) * 180.0f / 3.14159265f;
				navSource = "route";
				hasNavDir = true;
			}
		}
	}
	return EmpiresBuildingExit::ResolveFrontYawFallback(
		at.x, at.y,
		hasNavDir, navYaw, navSource,
		hasEnemy, enemy.x, enemy.y,
		true, 0.0f, 0.0f,
		yaw, source);
}

EmpiresBuildingExit::ExitYawSelection SelectBuildingExitYawLive(int buildType, int team, const Vector& at,
	bool quiet, float* outFrontYaw = nullptr, const char** outFrontSource = nullptr)
{
	float toFront = 0.0f;
	const char* source = "none";
	FrontYaw(at, team, toFront, source);
	if (outFrontYaw != nullptr)
		*outFrontYaw = toFront;
	if (outFrontSource != nullptr)
		*outFrontSource = source;
	const EmpiresBuildingExit::ExitYawSelection sel = SelectBuildingExitYawAtFront(buildType, team, at, toFront);
	if (!quiet)
	{
		if (buildType == VehicleFactory)
		{
			RCBOT_DIAG("[RCBOT2] commander-econ factory-yaw front=%.0f src=%s yaw=%.0f lane=%s min_dist=%.0f reason=%s first_blocker=%s\n",
				toFront, source, sel.hasClearYaw ? sel.chosenYawDeg : toFront,
				sel.hasClearYaw ? "clear" : "no-clear-lane", sel.minClearDistance,
				EmpiresBuildingExit::Name(sel.rejectReason),
				sel.firstBlockerClass != nullptr ? sel.firstBlockerClass : "none");
		}
		else if (buildType == Repair)
		{
			const float axis = sel.hasClearYaw ? EmpiresBuildingExit::NormalizeAngleDeg(sel.chosenYawDeg + 90.0f) : toFront;
			RCBOT_DIAG("[RCBOT2] commander-econ pad-yaw front=%.0f src=%s axis=%.0f yaw=%.0f free=%.0f clear=%d/%d reason=%s blocker=%s\n",
				toFront, source, axis, sel.hasClearYaw ? sel.chosenYawDeg : (toFront - 90.0f),
				sel.minClearDistance, sel.clearExits, sel.totalExits,
				EmpiresBuildingExit::Name(sel.rejectReason),
				sel.firstBlockerClass != nullptr ? sel.firstBlockerClass : "none");
		}
		else if (buildType == Barracks)
		{
			RCBOT_DIAG("[RCBOT2] commander-econ barracks-yaw front=%.0f src=%s yaw=%.0f clear=%d/%d min_dist=%.0f reason=%s blocker=%s\n",
				toFront, source, sel.hasClearYaw ? sel.chosenYawDeg : toFront,
				sel.clearExits, sel.totalExits, sel.minClearDistance,
				EmpiresBuildingExit::Name(sel.rejectReason),
				sel.firstBlockerClass != nullptr ? sel.firstBlockerClass : "none");
		}
	}
	return sel;
}

} // namespace

float EmpiresFactoryExitYaw(const Vector& at, int team, bool quiet)
{
	float toFront = 0.0f;
	const EmpiresBuildingExit::ExitYawSelection sel =
		SelectBuildingExitYawLive(VehicleFactory, team, at, quiet, &toFront, nullptr);
	return sel.hasClearYaw ? sel.chosenYawDeg : toFront;
}

namespace
{

// Drive lanes of own and enemy pads/factories on the whole map: both ends of each
// repair pad (local +-Y, 600 beyond the pad) and the exit lane of each vehicle
// factory (local +X, to 2200 from its centre, tank wide). No distance filter: a forward-pad
// fallback searched beside the base with lanes taken around the far anchor (lanes=0) and put
// the pad into the NF factory exit (crossroads 20261126-102206 / 105230). A new building must keep them free (run
// 20261112-125413: the factory was placed on the pad's open entrance and the
// tank climbed onto it).
std::vector<Lane> ReservedLanes(const Vector& cv, edict_t* ownCvVehicle = nullptr)
{
	std::vector<Lane> lanes;
	if (ownCvVehicle != nullptr && !ownCvVehicle->IsFree() && ownCvVehicle->GetCollideable() != nullptr)
	{
		// AP 4: Reserve a clear forward/rear drive-out corridor along the own CV's heading
		// so turrets/armory/radar never box the CV in at base (Palmbay BE 20261207-125129).
		const ICollideable* cvCol = ownCvVehicle->GetCollideable();
		const Vector cvPos = CBotGlobals::entityOrigin(ownCvVehicle);
		const float r = cvCol->GetCollisionAngles().y * 3.14159265f / 180.0f;
		const Vector fwd(std::cos(r), std::sin(r), 0.0f);
		lanes.push_back({cvPos - fwd * EmpiresCommanderEconomy::kCvExitLaneHalfLength,
			cvPos + fwd * EmpiresCommanderEconomy::kCvExitLaneHalfLength,
			EmpiresCommanderEconomy::kCvExitLaneHalfWidth, true});
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		const bool pad = std::strstr(cls, "repairstation") != nullptr;
		const bool factory = std::strstr(cls, "vehiclefactory") != nullptr && std::strstr(cls, "panel") == nullptr &&
			std::strstr(cls, "physbox") == nullptr;
		ICollideable* c = e->GetCollideable();
		if ((!pad && !factory) || c == nullptr)
			continue;
		const Vector centre = CBotGlobals::entityOrigin(e);
		const float r = c->GetCollisionAngles().y * 3.14159265f / 180.0f;
		const Vector x(std::cos(r), std::sin(r), 0.0f), y(-std::sin(r), std::cos(r), 0.0f);
		const Vector mins = c->OBBMins(), maxs = c->OBBMaxs();
		if (pad)
		{
			// Wave 8: keep 900 HU x 160 HU half-width clear off both repair-pad drive-through ends
			// so turrets/buildings never block pad approaches (Crossroads 175839 ML turret 617).
			lanes.push_back({centre + y * maxs.y, centre + y * (maxs.y + 900.0f), 160.0f});
			lanes.push_back({centre + y * mins.y, centre + y * (mins.y - 900.0f), 160.0f});
		}
		else
			lanes.push_back({centre + x * maxs.x, centre + x * EmpiresCommanderEconomy::FactoryExitLaneEnd(maxs.x),
				EmpiresCommanderEconomy::kFactoryExitLaneHalfWidth});
	}
	return lanes;
}

// Footprint (local OBB) of a new building. Measured run 20261112-130602 (NF):
// factory -414..920 x +-828, pad +-495 x +-850, refinery -207..162 x -247..220,
// armory -203..250 x +-200; BE factory ramp to 1200 (RE note). Barracks and
// radar: copy from one standing on the map, else an estimate.
void Footprint(int type, int team, Vector& mins, Vector& maxs)
{
	switch (type)
	{
	case VehicleFactory:
		mins = Vector(team == 3 ? -748.0f : -414.0f, -828.0f, 0.0f);
		maxs = Vector(team == 3 ? 1200.0f : 920.0f, 828.0f, 0.0f);
		return;
	case Repair:
		if (team == 3)
		{
			mins = Vector(-540, -900, 0);
			maxs = Vector(591, 900, 0);
		}
		else
		{
			mins = Vector(-495, -850, 0);
			maxs = Vector(495, 850, 0);
		}
		return;
	case Refinery: mins = Vector(-207, -247, 0); maxs = Vector(162, 220, 0); return;
	// BE armory measured in run 20261112-163322 (-576..576 x -245..234): with the NF size
	// it was placed in front of the BE pad's only open end.
	case Armory:
		if (team == 3)
		{
			mins = Vector(-576, -245, 0);
			maxs = Vector(576, 234, 0);
		}
		else
		{
			mins = Vector(-203, -200, 0);
			maxs = Vector(250, 200, 0);
		}
		return;
	case Radar:
		if (team == 3)
		{
			mins = Vector(-392, -392, 0);
			maxs = Vector(392, 459, 0);
		}
		else
		{
			mins = Vector(-288, -288, 0);
			maxs = Vector(384, 288, 0);
		}
		return;
	case MgTurret:
	case MlTurret:
		mins = Vector(-48, -48, 0);
		maxs = Vector(48, 48, 0);
		return;
	default: break;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || BuildingType(e->GetClassName()) != type)
			continue;
		ICollideable* c = e->GetCollideable();
		if (c != nullptr)
		{
			mins = c->OBBMins();
			maxs = c->OBBMaxs();
			return;
		}
	}
	if (type == Barracks)
	{
		if (team == 3)
		{
			mins = Vector(-560.0f, -378.0f, 0.0f);
			maxs = Vector(560.0f, 378.0f, 0.0f);
		}
		else
		{
			mins = Vector(-496.0f, -357.0f, 0.0f);
			maxs = Vector(496.0f, 357.0f, 0.0f);
		}
		return;
	}
	const float h = 250.0f;
	mins = Vector(-h, -h, 0);
	maxs = Vector(h, h, 0);
}

// Smallest margin (actual gap minus required minimum, >= 0 means clear) between a new building and:
// (1) own CV (180 HU so engineers do not wedge between CV and radar, canyon 20261128-211331 #9/#6);
// (2) own buildings (rcbot_empires_factory_gap for factories, 96 HU between other buildings);
// (3) perimeter static/dynamic props (e.g. trees beside BE radar 300, canyon 211331 #18).
float BuildingGapMargin(int type, int team, const Vector& spot, float yaw, const Vector& cvOrigin,
	const std::vector<BuildingInfo>& buildings)
{
	const float factoryGap = rcbot_empires_factory_gap.GetFloat();
	const bool isTurret = type == MgTurret || type == MlTurret;
	if (factoryGap <= 0.0f && !isTurret && type != Radar && type != Barracks && type != Armory && type != Repair)
		return 1.0e9f;
	Vector mins, maxs;
	Footprint(type, team, mins, maxs);
	const EmpiresCommanderEconomy::Box2D box{spot.x, spot.y, yaw, mins.x, mins.y, maxs.x, maxs.y};
	float margin = 1.0e9f;
	{
		// AP 4: Enforce CV clearance for BOTH turrets (280 HU gap) and buildings (320 HU gap)
		// so the commander never drops an ML turret 256 HU in front of its own CV bumper.
		const EmpiresCommanderEconomy::Box2D cvBox{cvOrigin.x, cvOrigin.y, 0.0f, -190.0f, -190.0f, 190.0f, 190.0f};
		const float cvMargin = EmpiresCommanderEconomy::BoxGap(box, cvBox) -
			EmpiresCommanderEconomy::RequiredCvBoxGap(isTurret);
		if (cvMargin < margin)
			margin = cvMargin;
	}
	for (const BuildingInfo& info : buildings)
	{
		const bool involvesFactory = type == VehicleFactory || info.type == VehicleFactory;
		// TODO 29 (user 29.11., playtest 184942 screenshot: vehicles wedged between CV, barracks and hangar): two
		// large buildings keep a vehicle-wide lane between them instead of a 96-unit half gap; turrets stay close.
		const bool turretPair = type == MgTurret || type == MlTurret || info.type == MgTurret || info.type == MlTurret;
		const float vehicleGap = rcbot_empires_building_vehicle_gap.GetFloat();
		const float need = involvesFactory ? (std::max)(factoryGap, turretPair ? 0.0f : vehicleGap) :
			(turretPair ? 96.0f : (std::max)(96.0f, vehicleGap));
		if (need <= 0.0f)
			continue;
		edict_t* e = engine->PEntityOfEntIndex(info.entity);
		ICollideable* c = e != nullptr && !e->IsFree() ? e->GetCollideable() : nullptr;
		if (c == nullptr)
			continue;
		const Vector at = c->GetCollisionOrigin(), bmin = c->OBBMins(), bmax = c->OBBMaxs();
		const EmpiresCommanderEconomy::Box2D other{at.x, at.y, c->GetCollisionAngles().y, bmin.x, bmin.y, bmax.x, bmax.y};
		const float m = EmpiresCommanderEconomy::BoxGap(box, other) - need;
		if (m < margin)
			margin = m;
	}
	// Check 4 side midpoints 52 HU outside the footprint for props/trees that would trap an engineer walking around.
	if (enginetrace != nullptr && type != MgTurret && type != MlTurret)
	{
		const float rad = yaw * 0.017453293f;
		const float cs = std::cos(rad), sn = std::sin(rad);
		const float cx = 0.5f * (mins.x + maxs.x), cy = 0.5f * (mins.y + maxs.y);
		const float sides[4][2] = {
			{ mins.x - 52.0f, cy }, { maxs.x + 52.0f, cy },
			{ cx, mins.y - 52.0f }, { cx, maxs.y + 52.0f }
		};
		class CPropOnlyFilter : public CTraceFilter
		{
		public:
			bool ShouldHitEntity(IHandleEntity* entity, int) override
			{
				if (entity == nullptr)
					return true;
				IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
				IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
				edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
				if (e == nullptr || e->IsFree())
					return false;
				const int idx = engine != nullptr ? engine->IndexOfEdict(e) : 0;
				if (idx > 0 && idx <= gpGlobals->maxClients)
					return false;
				const char* cls = e->GetClassName();
				if (cls != nullptr &&
					(std::strncmp(cls, "emp_building_", 13) == 0 ||
					 std::strncmp(cls, "emp_nf_", 7) == 0 ||
					 std::strncmp(cls, "emp_imp_", 8) == 0 ||
					 std::strcmp(cls, "emp_vehicle") == 0 ||
					 std::strcmp(cls, "emp_resource_point") == 0))
					return false;
				return true;
			}
		} filter;
		int blockedSides = 0;
		for (const auto& s : sides)
		{
			const Vector p(spot.x + s[0] * cs - s[1] * sn, spot.y + s[0] * sn + s[1] * cs, spot.z + 24.0f);
			Ray_t ray;
			ray.Init(p, p + Vector(0.0f, 0.0f, 36.0f), Vector(-18.0f, -18.0f, 0.0f), Vector(18.0f, 18.0f, 24.0f));
			trace_t hit;
			enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
			if (hit.startsolid || hit.fraction < 1.0f)
				++blockedSides;
		}
		if (blockedSides > 0)
		{
			const float propMargin = -40.0f * static_cast<float>(blockedSides);
			if (propMargin < margin)
				margin = propMargin;
		}
	}
	return margin;
}

// TODO 41: Measure perpendicular vehicle bypass width (left and right of the building footprint
// along the corridor axis) so forward barracks avoid plugging narrow vehicle corridors/bridges.
static void MeasureCorridorBypassClearance(const Vector& spot, float yaw, const Vector& boxMins, const Vector& boxMaxs,
	const Vector& corridorDir, float& clearLeft, float& clearRight)
{
	clearLeft = 520.0f;
	clearRight = 520.0f;
	if (enginetrace == nullptr)
		return;
	Vector fwd = corridorDir;
	fwd.z = 0.0f;
	if (fwd.Length2D() < 1.0e-3f)
		fwd = Vector(1.0f, 0.0f, 0.0f);
	else
		fwd.NormalizeInPlace();
	const Vector perp(-fwd.y, fwd.x, 0.0f);

	// Project rotated building box half-extent onto perp.
	const float rad = yaw * 0.017453293f;
	const float cs = std::cos(rad), sn = std::sin(rad);
	const Vector boxX(cs, sn, 0.0f);
	const Vector boxY(-sn, cs, 0.0f);
	const float hx = 0.5f * (boxMaxs.x - boxMins.x);
	const float hy = 0.5f * (boxMaxs.y - boxMins.y);
	const float halfPerp = std::fabs(boxX.Dot(perp)) * hx + std::fabs(boxY.Dot(perp)) * hy;

	class CCorridorWallFilter : public CTraceFilter
	{
	public:
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			if (entity == nullptr)
				return true;
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			if (e == nullptr || e->IsFree())
				return false;
			const int idx = engine != nullptr ? engine->IndexOfEdict(e) : 0;
			if (idx > 0 && idx <= gpGlobals->maxClients)
				return false;
			const char* cls = e->GetClassName();
			if (cls != nullptr &&
				(std::strcmp(cls, "emp_vehicle") == 0 ||
				 std::strcmp(cls, "emp_nf_commander") == 0 ||
				 std::strcmp(cls, "emp_imp_commander") == 0 ||
				 std::strcmp(cls, "emp_resource_point") == 0))
				return false;
			return true;
		}
	} filter;

	auto measureSide = [&](const Vector& sideDir) -> float
	{
		constexpr float kProbeMax = 520.0f;
		const Vector start(spot.x + sideDir.x * (halfPerp + 36.0f), spot.y + sideDir.y * (halfPerp + 36.0f), spot.z + 32.0f);
		const Vector end = start + sideDir * kProbeMax;
		Ray_t sweep;
		sweep.Init(start, end, Vector(-18.0f, -18.0f, 0.0f), Vector(18.0f, 18.0f, 64.0f));
		trace_t hit;
		enginetrace->TraceRay(sweep, MASK_PLAYERSOLID, &filter, &hit);
		float clear = hit.startsolid ? 0.0f : hit.fraction * kProbeMax;

		// Check ground drop-off / cliff along the putative vehicle bypass lane.
		if (clear >= 200.0f)
		{
			const float checkDist = halfPerp + 36.0f + (std::min)(clear * 0.5f, 220.0f);
			const Vector lanePt(spot.x + sideDir.x * checkDist, spot.y + sideDir.y * checkDist, spot.z + 96.0f);
			Ray_t down;
			down.Init(lanePt, lanePt - Vector(0.0f, 0.0f, 320.0f));
			trace_t gnd;
			enginetrace->TraceRay(down, MASK_PLAYERSOLID_BRUSHONLY, &filter, &gnd);
			if (gnd.startsolid || gnd.fraction >= 1.0f || std::fabs(gnd.endpos.z - spot.z) > 96.0f)
			{
				clear = (std::min)(clear, 160.0f);
			}
			else if (RCBotNavMesh::IsLoaded())
			{
				Vector meshPt;
				if (!RCBotNavMesh::ClosestPointOnMesh(gnd.endpos, 140.0f, meshPt) ||
					std::fabs(meshPt.z - gnd.endpos.z) > 72.0f)
					clear = (std::min)(clear, 180.0f);
			}
		}
		return clear;
	};

	clearLeft = measureSide(-perp);
	clearRight = measureSide(perp);
}

// True if a lane runs through the building box (rotated by yaw, grown by the lane's half width).
bool BlocksLane(const Vector& at, float yaw, const Vector& mins, const Vector& maxs, const std::vector<Lane>& lanes)
{
	for (const Lane& lane : lanes)
		if (EmpiresCommanderEconomy::LaneHitsBox(at.x, at.y, yaw, mins.x, mins.y, maxs.x, maxs.y,
				lane.a.x, lane.a.y, lane.b.x, lane.b.y, lane.halfWidth))
			return true;
	return false;
}

bool BlocksBuildingLane(const Vector& at, float yaw, const Vector& mins, const Vector& maxs, const std::vector<Lane>& lanes)
{
	for (const Lane& lane : lanes)
		if (!lane.isOwnCv && EmpiresCommanderEconomy::LaneHitsBox(at.x, at.y, yaw, mins.x, mins.y, maxs.x, maxs.y,
				lane.a.x, lane.a.y, lane.b.x, lane.b.y, lane.halfWidth))
			return true;
	return false;
}

// Portable CEmpTeam resource balance: reads DT_Team::m_iTeamNum and DT_SDKTeam::resource_balance
// (which CEmpTeam::Think 0x680c76 syncs every think from ledger +0x30), falling back to the
// Linux ledger pointer (+0x3b4 -> +0x30) only if SendProps are unavailable.
bool ReadTeamResources(int team, float& resources)
{
	// CEmpTeam is never a player slot; a client slot punted while the server hibernated keeps a
	// dangling networkable (crash in ReadTeamTickets on wake-up, run 20261126-114539).
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetNetworkable() == nullptr)
			continue;
		ServerClass* serverClass = e->GetNetworkable()->GetServerClass();
		if (serverClass == nullptr || std::strcmp(serverClass->GetName(), "CEmpTeam") != 0)
			continue;
		const int* teamNum = static_cast<const int*>(EmpiresFindEntityPropPtr(e, "m_iTeamNum", 0x3a8u));
		if (teamNum == nullptr || *teamNum != team)
			continue;
		const float* balance = static_cast<const float*>(EmpiresFindEntityPropPtr(e, "resource_balance", 0u));
		if (balance != nullptr)
		{
			resources = *balance;
			return std::isfinite(resources) && resources >= 0.0f && resources < 1.0e7f;
		}
		const char* raw = RawEntity(e);
		if (raw == nullptr)
			return false;
		const char* ledger = *reinterpret_cast<const char* const*>(raw + 0x3b4);
		if (ledger == nullptr)
			return false;
		resources = *reinterpret_cast<const float*>(ledger + 0x30);
		return std::isfinite(resources) && resources >= 0.0f && resources < 1.0e7f;
	}
	return false;
}

// Research state of a team (portable DT_SDKTeam SendProps: m_iResearchItem,
// m_iResearchTimeRemaining, m_bResearchBuildingBuilt, m_bResearchPaused, m_bResearched[128]).
struct TeamResearch
{
	int active = 0;
	int remaining = 0;
	bool building = false;
	bool paused = false;
	bool done[EmpiresCommanderEconomy::kResearchItemCount] = {};
};

bool ReadTeamResearch(int team, TeamResearch& out)
{
	// CEmpTeam is never a player slot; a client slot punted while the server hibernated keeps a
	// dangling networkable (crash in ReadTeamTickets on wake-up, run 20261126-114539).
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetNetworkable() == nullptr)
			continue;
		ServerClass* serverClass = e->GetNetworkable()->GetServerClass();
		if (serverClass == nullptr || std::strcmp(serverClass->GetName(), "CEmpTeam") != 0)
			continue;
		const int* teamNum = static_cast<const int*>(EmpiresFindEntityPropPtr(e, "m_iTeamNum", 0x3a8u));
		if (teamNum == nullptr || *teamNum != team)
			continue;
		const int* activePtr = static_cast<const int*>(EmpiresFindEntityPropPtr(e, "m_iResearchItem", 0x3d0u));
		const int* remPtr = static_cast<const int*>(EmpiresFindEntityPropPtr(e, "m_iResearchTimeRemaining", 0x3d4u));
		const unsigned char* builtPtr = static_cast<const unsigned char*>(EmpiresFindEntityPropPtr(e, "m_bResearchBuildingBuilt", 0x3d8u));
		const unsigned char* pausedPtr = static_cast<const unsigned char*>(EmpiresFindEntityPropPtr(e, "m_bResearchPaused", 0x3d9u));
		const unsigned char* researchedPtr = static_cast<const unsigned char*>(EmpiresFindEntityPropPtr(e, "m_bResearched", 0x3e4u));
		if (activePtr == nullptr || remPtr == nullptr || builtPtr == nullptr || pausedPtr == nullptr || researchedPtr == nullptr)
			return false;
		out.active = *activePtr;
		out.remaining = *remPtr;
		out.building = *builtPtr != 0;
		out.paused = *pausedPtr != 0;
		for (int idx = 0; idx < EmpiresCommanderEconomy::kResearchItemCount; ++idx)
			out.done[idx] = researchedPtr[idx] != 0;
		return true;
	}
	return false;
}
}

bool EmpiresReadTeamResearch(int team, bool done[EmpiresCommanderEconomy::kResearchItemCount])
{
	static ConVar* researchComplete = g_pCVar != nullptr ? g_pCVar->FindVar("emp_sv_research_complete") : nullptr;
	if (researchComplete != nullptr && researchComplete->GetBool())
	{
		for (int idx = 0; idx < EmpiresCommanderEconomy::kResearchItemCount; ++idx)
			done[idx] = true;
		return true;
	}
	TeamResearch research;
	if (!ReadTeamResearch(team, research))
		return false;
	for (int idx = 0; idx < EmpiresCommanderEconomy::kResearchItemCount; ++idx)
		done[idx] = research.done[idx];
	return true;
}

bool CBotEmpires::isEmpiresEngineerClass() const
{
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* propertyName = nullptr;
	return readEmpiresClass(m_pEdict, classId, desired, desiredKnown, propertyName) && classId == EMP_CLASS_ENGINEER;
}

// The bot that should take the empty commander seat next: sticky returning commander after
// self-build (Blocker 1A), else the team's first Engineer (lowest userid, proximity-guarded)
// when rcbot_empires_commander_engineer is on, else the lowest-slot living non-Engineer.
// nullptr while somebody of the team holds, approaches or is out of the seat.
CBotEmpires* CBotEmpires::commanderSeatCandidate(int team)
{
	if (team < 0 || team >= 4)
		return nullptr;
	edict_t* teamCv = FindTeamCommandVehicleEdict(team);
	const bool hasCv = teamCv != nullptr && !teamCv->IsFree();
	const Vector cvPos = hasCv ? CBotGlobals::entityOrigin(teamCv) : Vector(0, 0, 0);

	EmpiresCommanderEconomy::CommanderSeatCandidateInfo cands[RCBOT_MAXPLAYERS];
	CBotEmpires* ptrs[RCBOT_MAXPLAYERS] = {};
	int candCount = 0;
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr || !bot->isAlive() ||
			CClassInterface::getTeam(bot->getEdict()) != team)
			continue;
		if (EmpiresIsEngibot(bot->getEdict()))
			continue; // bought by the commander to stay at the base
		CBotEmpires* candidate = static_cast<CBotEmpires*>(bot);
		bool isCmdFlag = false;
		if (candidate->m_commanderEntry.stage != 0 || candidate->m_commanderBuild.stage != 0 ||
			(CEmpiresMod::readCommanderFlag(candidate->getEdict(), isCmdFlag) && isCmdFlag))
			return nullptr;
		if (candCount < RCBOT_MAXPLAYERS)
		{
			EmpiresCommanderEconomy::CommanderSeatCandidateInfo info;
			info.index = candCount;
			info.userId = engine != nullptr ? engine->GetPlayerUserId(candidate->getEdict()) : slot;
			info.isEngineer = candidate->isEmpiresEngineerClass();
			info.distToCv = hasCv ? (CBotGlobals::entityOrigin(candidate->getEdict()) - cvPos).Length2D() : 0.0f;
			cands[candCount] = info;
			ptrs[candCount] = candidate;
			++candCount;
		}
	}
	const int picked = EmpiresCommanderEconomy::SelectCommanderSeatCandidate(
		cands, candCount, rcbot_empires_commander_engineer.GetBool(), s_lastCommanderUserId[team], hasCv);
	return picked >= 0 && picked < candCount ? ptrs[picked] : nullptr;
}

// Run 121241 (production values): both seat candidates spent 20 min on refinery turrets
// (15 failed) and NF never got a commander (4 seat attempts lost to turret restarts).
CBotEmpires* CBotEmpires::empiresBotCommander(int team)
{
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr || !bot->isAlive() ||
			CClassInterface::getTeam(bot->getEdict()) != team)
			continue;
		CBotEmpires* empires = static_cast<CBotEmpires*>(bot);
		bool isCmdFlag = false;
		if (empires->m_commanderEntry.stage != 0 || empires->m_commanderBuild.stage != 0 ||
			(CEmpiresMod::readCommanderFlag(empires->getEdict(), isCmdFlag) && isCmdFlag))
			return empires;
	}
	return nullptr;
}

bool CBotEmpires::adoptElectedCommanderSeatIfNeeded()
{
	if (m_pEdict == nullptr || m_pEdict->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return false;
	const int team = getTeam();
	if (team != 2 && team != 3)
		return false;

	bool isCmdFlag = false;
	const bool flagRead = CEmpiresMod::readCommanderFlag(m_pEdict, isCmdFlag);
	edict_t* teamCv = (flagRead && isCmdFlag) ? FindTeamCommandVehicleEdict(team) : nullptr;
	if (!EmpiresCommanderVote::ShouldAdoptElectedCommanderSeat(
			isAlive(), flagRead && isCmdFlag, teamCv != nullptr,
			m_commanderEntry.stage, m_commanderBuild.stage))
		return false;

	releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::COMMANDER_CV_ENTRY, "commander-vote-spawn");
	haltEmpiresFootLocomotion("commander-vote-spawn");
	m_commanderEntry.vehicle = teamCv;
	m_commanderEntry.userId = engine->GetPlayerUserId(m_pEdict);
	m_commanderEntry.deadline = gpGlobals->curtime + 180.0f;
	m_commanderEntry.stage = 4;
	m_commanderEntry.farUseTried = false;
	m_commanderEntry.spot = CBotGlobals::entityOrigin(teamCv);
	m_commanderEconomy.entryAttempts = 0;
	m_commanderEconomy.nextTick = 0.0f;
	s_lastCommanderUserId[team] = m_commanderEntry.userId;
	EmpiresTriggerEngineerQuotaNow(team);
	RCBOT_DIAG("[RCBOT2] commander-entry result=COMPLETE reason=elected-spawn userid=%d vehicle=%d team=%d commander=1 m_bCommander=1\n",
		m_commanderEntry.userId, engine->IndexOfEdict(teamCv), team);
	return true;
}

bool CBotEmpires::commanderDutyBlocksSideTasks()
{
	// Stage 5 is the commander's own turret trip: block all OTHER side tasks (revive/heal/squad/
	// follow-last-enemy); handleEmpiresRefineryTurret explicitly allows stage 5 itself.
	if (m_commanderEntry.stage != 0 || m_commanderBuild.stage != 0)
		return true;
	if (!rcbot_empires_auto_commander.GetBool() || gpGlobals == nullptr || engine == nullptr)
		return false;
	const int team = getTeam();
	if ((team != 2 && team != 3) || engine->Time() < s_humanCommanderUntil[team] ||
		(gpGlobals != nullptr && EmpiresIsCommVoteOutHoldoff(team, gpGlobals->curtime)) ||
		m_commanderEconomy.entryAttempts >= 4)
		return false;
	return commanderSeatCandidate(team) == this;
}

void CBotEmpires::tickCommanderEconomy()
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::CommanderPlace);
	if (!rcbot_empires_auto_commander.GetBool() || engine == nullptr || gpGlobals == nullptr ||
		helpers == nullptr || !isAlive() || !EmpiresIsMatchLive())
		return;
	const float now = engine->Time();
	CommanderEconomyState& state = m_commanderEconomy;
	{
		// A budgeted ground scan in progress (near factory/pad or remote factory): one budgeted step
		// per server frame, the economy tick runs again (and takes the result) once complete.
		const int scanTeam = getTeam();
		const int myUid = engine->GetPlayerUserId(m_pEdict);
		NearBuildingScan* nearScans[2] = {
			scanTeam >= 0 && scanTeam < 4 ? &s_nearFactoryScan[scanTeam] : nullptr,
			scanTeam >= 0 && scanTeam < 4 ? &s_nearPadScan[scanTeam] : nullptr
		};
		for (NearBuildingScan* nscan : nearScans)
		{
			if (nscan == nullptr || !nscan->active || nscan->context.userid != myUid)
				continue;
			if (now < nscan->startedAt || now - nscan->startedAt > 10.0f)
				nscan->active = false;
			else
			{
				if (!EmpiresHeavyBudgetCanStart(false))
					return;
				const auto stepStart = std::chrono::steady_clock::now();
				const bool done = StepNearBuildingScan(*nscan,
					static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt())),
					&state.rejectedSpots, now);
				EmpiresHeavyBudgetConsume(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - stepStart).count());
				if (done)
					state.nextTick = now;
				return;
			}
		}
		RemoteFactoryScan* scan = scanTeam >= 0 && scanTeam < 4 ? &s_remoteFactoryScan[scanTeam] : nullptr;
		if (scan != nullptr && scan->active && scan->context.userid == myUid)
		{
			if (now < scan->startedAt || now - scan->startedAt > 10.0f)
				scan->active = false;
			else
			{
				if (!EmpiresHeavyBudgetCanStart(false))
					return;
				const auto stepStart = std::chrono::steady_clock::now();
				const bool done = StepRemoteFactoryScan(*scan,
					static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt())));
				EmpiresHeavyBudgetConsume(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - stepStart).count());
				if (done)
					state.nextTick = now;
				return;
			}
		}
	}
	if (now < state.nextTick)
		return;
	if (!EmpiresHeavyBudgetCanStart(false))
		return; // defer heavy commander scan to next server tick (+15 ms) without advancing nextTick
	const auto econStart = std::chrono::steady_clock::now();
	struct EconBudgetGuard
	{
		std::chrono::steady_clock::time_point t0;
		~EconBudgetGuard()
		{
			const long long us = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - t0).count();
			if (us >= 250)
				EmpiresHeavyBudgetConsume(us);
		}
	} econBudgetGuard{ econStart };
	state.nextTick = now + kTickSeconds;
	const int team = getTeam();
	if (team != 2 && team != 3)
		return;

	// --- A human wants the seat: leave it to him. ---
	edict_t* teamVehicle = nullptr;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const char* wantCv = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
		for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
		{
			if (std::strcmp(sv.className, wantCv) == 0)
			{
				teamVehicle = sv.edict;
				break;
			}
		}
	}
	else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && teamVehicle == nullptr; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (IsClassPrefix(e, team == 2 ? "emp_nf_commander" : "emp_imp_commander"))
			teamVehicle = e;
	}
	const char* humanReason = nullptr;
	if (s_testYieldRequest[team])
		humanReason = "test";
	else if (EmpiresIsCommVoteOutHoldoff(team, gpGlobals->curtime))
		humanReason = "comm-vote-out";
	for (int i = 1; teamVehicle != nullptr && humanReason == nullptr && i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = player != nullptr && !player->IsFree() && playerinfomanager != nullptr ?
			playerinfomanager->GetPlayerInfo(player) : nullptr;
		if (info == nullptr || !info->IsConnected() || info->IsFakeClient() || info->IsDead() ||
			CClassInterface::getTeam(player) != team)
			continue;
		// In the Commander view the player is not in the vehicle (m_hVehicle 4095); the
		// office is m_bCommander (player+0x1438, reverse-engineering/notes/commander.md).
		bool isCommander = false;
		int inVehicle = -1;
		if (CEmpiresMod::readCommanderFlag(player, isCommander) && isCommander)
			humanReason = "human-commander";
		else if (readEmpiresWeaponHandleProperty(player, "m_hVehicle", inVehicle) &&
			inVehicle == engine->IndexOfEdict(teamVehicle))
			humanReason = "human-inside";
		else if ((info->GetLastUserCommand().buttons & IN_USE) != 0 &&
			(CBotGlobals::entityOrigin(player) - CBotGlobals::entityOrigin(teamVehicle)).Length() < kHumanUseRadius)
			humanReason = "human-use";
	}
	if (humanReason != nullptr)
		s_humanCommanderUntil[team] = now + kHumanSeatHoldSeconds;
	if (now < s_humanCommanderUntil[team] && m_commanderEntry.stage != 0)
	{
		int seatVehicle = -1;
		readEmpiresWeaponHandleProperty(m_pEdict, "m_hVehicle", seatVehicle);
		if (m_commanderEntry.stage == 4)
		{
			releaseCommanderOrders(team, "human-seat");
			// Commander view: the player is outside the CV (m_hVehicle invalid). emp_comm_exit only puts him
			// back into the driver seat (still commander). Use from the driver seat leaves the CV, and
			// CEmpTank::ExitVehicle(role 0) clears the commander state. LEFT_SEAT resets the stage.
			if (seatVehicle == engine->IndexOfEdict(teamVehicle))
				m_pButtons->tap(IN_USE);
			else
				helpers->ClientCommand(m_pEdict, "emp_comm_exit\n");
		}
		else
		{
			m_commanderEntry.stage = 0;
			cancelNavigationAttempt("commander-seat-yield");
			m_pButtons->letGo(IN_USE);
		}
		s_testYieldRequest[team] = false;
		EmpiresNativePlacement::ContextIdentity yieldContext;
		bool yieldCommander = false;
		const bool captured = EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), yieldContext);
		const bool modeRead = captured && EmpiresNativePlacement::ReadCommanderMode(yieldContext, yieldCommander);
		bool commanderFlag = false;
		const int commanderProp = CEmpiresMod::readCommanderFlag(m_pEdict, commanderFlag) ? int(commanderFlag) : -1;
		RCBOT_DIAG("[RCBOT2] commander-econ yield userid=%d team=%d stage=%d mode_read=%d commander=%d m_bCommander=%d vehicle=%d reason=%s\n",
			engine->GetPlayerUserId(m_pEdict), team, m_commanderEntry.stage, modeRead ? 1 : 0,
			yieldCommander ? 1 : 0, commanderProp, seatVehicle,
			humanReason != nullptr ? humanReason : "hold");
		return;
	}

	// --- Commander Engineer out of the CV to build (user 2026-11-12). ---
	if (m_commanderBuild.stage == 1)
	{
		edict_t* target = m_commanderBuild.target.get();
		if (m_commanderEntry.stage == 4)
		{
			if (now > m_commanderBuild.deadline || target == nullptr)
			{
				RCBOT_DIAG("[RCBOT2] commander-build result=ABORT reason=%s userid=%d\n",
					target == nullptr ? "target-gone" : "exit-deadline", engine->GetPlayerUserId(m_pEdict));
				m_commanderBuild.stage = 0;
				return;
			}
			// Same leave sequence as the yield above: comm_exit to the driver seat, then use.
			int seatVehicle = -1;
			readEmpiresWeaponHandleProperty(m_pEdict, "m_hVehicle", seatVehicle);
			edict_t* cv = m_commanderEntry.vehicle.get();
			if (cv != nullptr && seatVehicle == engine->IndexOfEdict(cv))
				m_pButtons->tap(IN_USE);
			else
				helpers->ClientCommand(m_pEdict, "emp_comm_exit\n");
			return;
		}
		if (m_commanderEntry.stage != 0)
			return;
		if (m_commanderBuild.buildTurret)
		{
			// The refinery-turret job (bot_empires_turret_build.cpp) runs once out of the seat.
			RCBOT_DIAG("[RCBOT2] commander-build stage=turret userid=%d refinery=%d\n", engine->GetPlayerUserId(m_pEdict),
				target != nullptr ? engine->IndexOfEdict(target) : -1);
			m_commanderBuild.stage = 5;
			m_commanderBuild.turretStarted = false;
			m_commanderBuild.deadline = now + 15.0f;
			state.nextEntryTry = 0.0f;
			state.entryAttempts = 0;
			return;
		}
		const bool requested = target != nullptr && requestEmpiresBuildAssignment(target);
		RCBOT_DIAG("[RCBOT2] commander-build stage=build userid=%d building=%d requested=%d\n",
			engine->GetPlayerUserId(m_pEdict), target != nullptr ? engine->IndexOfEdict(target) : -1, requested ? 1 : 0);
		m_commanderBuild.stage = requested ? 2 : 0;
		state.nextEntryTry = 0.0f;
		state.entryAttempts = 0;
		return;
	}
	if (m_commanderBuild.stage == 3 || m_commanderBuild.stage == 4)
	{
		state.nextTick = now + 0.1f; // seat change and drive end react at once
		edict_t* target = m_commanderBuild.target.get();
		edict_t* cv = m_commanderEntry.vehicle.get();
		const int userId = engine->GetPlayerUserId(m_pEdict);
		if (m_commanderBuild.hunt || m_commanderBuild.siteDrive)
			target = cv; // no building; the CV stands in for the checks below
		if (m_commanderEntry.stage != 4 || cv == nullptr || target == nullptr)
		{
			m_commanderBuild.hunt = false;
			m_commanderBuild.siteDrive = false;
			RCBOT_DIAG("[RCBOT2] commander-build result=ABORT reason=%s userid=%d\n",
				target == nullptr ? "target-gone" : "seat-lost", userId);
			if (m_vehicle.commanderCV)
				resetEmpiresVehicle("commander-build-abort", 0.0f);
			m_commanderBuild.stage = 0;
			return;
		}
		int seatVehicle = -1;
		readEmpiresWeaponHandleProperty(m_pEdict, "m_hVehicle", seatVehicle);
		const bool inDriverSeat = seatVehicle == engine->IndexOfEdict(cv);
		if (m_commanderBuild.stage == 3)
		{
			if (!inDriverSeat)
			{
				if (now > m_commanderBuild.deadline)
				{
					RCBOT_DIAG("[RCBOT2] commander-build result=ABORT reason=driver-seat-deadline userid=%d\n", userId);
					m_commanderBuild.siteDrive = false;
					m_commanderBuild.stage = 0;
				}
				else
					helpers->ClientCommand(m_pEdict, "emp_comm_exit\n"); // to the driver seat, still commander
				return;
			}
			if (startEmpiresCommanderDrive(cv, m_commanderBuild.driveGoal))
			{
				m_commanderBuild.stage = 4;
				// Far targets (factory fallback) need more than the base-scale 90 s: 1 s per 200 units extra.
				const float farExtra = m_commanderBuild.hunt || m_commanderBuild.siteDrive ? 0.0f :
					(std::max)(0.0f, (CBotGlobals::entityOrigin(target) - CBotGlobals::entityOrigin(cv)).Length() - 4000.0f) / 200.0f;
				// Site drive: the CV covers only ~50 units/s on Palmbay (measured 5300 in 105 s), so 60 s + 1 s per 40 units.
				const float siteSeconds = 60.0f + (m_commanderBuild.driveGoal - CBotGlobals::entityOrigin(cv)).Length() / 40.0f;
				m_commanderBuild.deadline = now + (m_commanderBuild.hunt ? kCommanderHuntSeconds :
					(m_commanderBuild.siteDrive ? siteSeconds : kCommanderDriveSeconds + farExtra));
				if (m_commanderBuild.hunt)
				{
					m_vehicle.cvHunt = true;
					m_vehicle.cvHome = s_cvHome[team];
					m_vehicle.cvZone = m_commanderBuild.huntZone;
				}
			}
			return;
		}
		const bool driving = m_vehicle.stage == EmpiresVehicleStage::DRIVING && m_vehicle.commanderCV;
		if (driving && !m_vehicle.cvArrived && now <= m_commanderBuild.deadline)
			return;
		const float distance = (CBotGlobals::entityOrigin(target) - CBotGlobals::entityOrigin(cv)).Length();
		const char* end = !driving ? "drive-lost" : now > m_commanderBuild.deadline ? "deadline" :
			m_vehicle.cvEnd != nullptr ? m_vehicle.cvEnd : "?";
		if (m_commanderBuild.hunt)
		{
			RCBOT_DIAG("[RCBOT2] commander-hunt end userid=%d reason=%s targets=%d\n", userId, end, m_vehicle.cvKillsTried);
			resetEmpiresVehicle("commander-hunt-end", 0.0f);
			helpers->ClientCommand(m_pEdict, "emp_change_seat 1\n"); // back to the commander view
			m_commanderBuild.hunt = false;
			m_commanderBuild.stage = 0;
			state.nextHuntCheck = now + 5.0f;
			return;
		}
		if (m_commanderBuild.siteDrive)
		{
			// Placement needs the CV within 4000 of the spot (3800 with margin); the search is centred on the site.
			const float toSite = (m_commanderEconomy.site - CBotGlobals::entityOrigin(cv)).Length2D();
			RCBOT_DIAG("[RCBOT2] commander-site-drive end userid=%d reason=%s site_distance=%.0f\n", userId, end, toSite);
			resetEmpiresVehicle("commander-site-drive-end", 0.0f);
			helpers->ClientCommand(m_pEdict, "emp_change_seat 1\n"); // back to the commander view
			m_commanderBuild.siteDrive = false;
			m_commanderBuild.stage = 0;
			if (toSite > 3800.0f) // drive failed: this site is out
			{
				m_commanderEconomy.siteExcluded.push_back(m_commanderEconomy.site);
				m_commanderEconomy.siteValid = false;
			}
			else
				m_commanderEconomy.siteRetryAt = 0.0f; // arrived: place at once
			m_commanderEconomy.nextTick = 0.0f;
			return;
		}
		resetEmpiresVehicle("commander-drive-end", 0.0f);
		if (distance < kCommanderWalkRange)
		{
			RCBOT_DIAG("[RCBOT2] commander-build stage=exit-after-drive userid=%d end=%s building_distance=%.0f\n",
				userId, end, distance);
			m_commanderBuild.stage = 1;
			m_commanderBuild.deadline = now + 10.0f;
		}
		else
		{
			RCBOT_DIAG("[RCBOT2] commander-build result=ABORT reason=drive-%s userid=%d building_distance=%.0f\n",
				end, userId, distance);
			helpers->ClientCommand(m_pEdict, "emp_change_seat 1\n"); // back to the commander view
			m_commanderBuild.stage = 0;
		}
		return;
	}
	if (m_commanderBuild.stage == 5)
	{
		if (m_turretBuild.refinery != 0)
			m_commanderBuild.turretStarted = true;
		const bool noStart = !m_commanderBuild.turretStarted && now > m_commanderBuild.deadline;
		if (m_turretBuild.refinery != 0 || m_buildAssign.stage != 0 || (!m_commanderBuild.turretStarted && !noStart))
			return;
		RCBOT_DIAG("[RCBOT2] commander-build result=%s userid=%d turret=1\n", noStart ? "NO_START" : "DONE",
			engine->GetPlayerUserId(m_pEdict));
		s_lastCommanderUserId[team] = engine->GetPlayerUserId(m_pEdict);
		state.nextEntryTry = 0.0f;
		m_commanderBuild.stage = 0;
	}
	if (m_commanderBuild.stage == 2)
	{
		if (m_buildAssign.stage != 0)
		{
			if (!EmpiresBuildRequests(team).HasBuilding())
				return;
			// A player waits for a building: back into the seat first (a factory took him over 130 s, 20261204-190342).
			abortEmpiresBuildAssignment("build-request");
			cancelNavigationAttempt("build-request");
			if (m_pSchedules != nullptr)
				m_pSchedules->freeMemory();
			state.nextEntryTry = 0.0f;
			state.entryAttempts = 0;
		}
		RCBOT_DIAG("[RCBOT2] commander-build result=DONE userid=%d\n", engine->GetPlayerUserId(m_pEdict));
		s_lastCommanderUserId[team] = engine->GetPlayerUserId(m_pEdict);
		state.nextEntryTry = 0.0f;
		m_commanderBuild.stage = 0;
	}

	// --- Seat: the team's first Engineer bot (Repair role, lowest userid) when
	// rcbot_empires_commander_engineer is on, else the lowest-slot living non-Engineer. ---
	if (m_commanderEntry.stage == 0)
	{
		if (now < s_humanCommanderUntil[team])
			return;
		if (state.entryAttempts >= 4 || now < state.nextEntryTry)
			return;
		if (commanderSeatCandidate(team) != this)
			return;
		// A started build, turret or revive finishes first.
		if (m_buildAssign.stage != 0 || m_turretBuild.refinery != 0 || m_revive.target != 0)
			return;
		state.nextEntryTry = now + 20.0f;
		if (requestCommanderVehicleEntryOnce())
		{
			++state.entryAttempts;
			RCBOT_DIAG("[RCBOT2] commander-econ seat attempt=%d team=%d userid=%d\n", state.entryAttempts, team,
				engine->GetPlayerUserId(m_pEdict));
		}
		return;
	}
	if (m_commanderEntry.stage != 4)
		return;
	state.entryAttempts = 0;
	s_lastCommanderUserId[team] = engine->GetPlayerUserId(m_pEdict);

	edict_t* vehicle = m_commanderEntry.vehicle.get();
	if (vehicle == nullptr)
		return;
	const Vector vehicleOrigin = CBotGlobals::entityOrigin(vehicle);

	// --- Inventory of own buildings. ---
	std::vector<BuildingInfo> buildings;
	std::vector<int> allBuildings;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsClassPrefix(e, "emp_building_") || MarkedForDeletion(e))
			continue;
		allBuildings.push_back(i);
		if (CClassInterface::getTeam(e) != team)
			continue;
		BuildingInfo info;
		info.entity = i;
		info.type = BuildingType(e->GetClassName());
		if (info.type < 0 || !readEmpiresEntityIntProperty(e, "m_iHealth", info.health) ||
			!readEmpiresEntityIntProperty(e, "m_iMaxHealth", info.maxHealth))
			continue;
		bool fullyBuilt = false;
		const bool builtKnown = readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", fullyBuilt);
		info.underConstruction = UnderConstruction(info.health, info.maxHealth, builtKnown, fullyBuilt);
		buildings.push_back(info);
	}
	float resources = 0.0f;
	const bool haveResources = ReadTeamResources(team, resources);

	// --- Result of a building request from team chat. Before the drives and self-builds below, which return: the
	// commander drove off to the barracks he had just placed and the player got no answer (20261204-185912). ---
	EmpiresBuildRequest::Queue& wishes = EmpiresBuildRequests(team);
	if (state.wishVerify && now >= state.verifyAt)
	{
		state.wishVerify = false;
		state.verifyPending = false;
		int created = -1;
		for (const BuildingInfo& info : buildings)
			if (info.type == state.verifyType &&
				std::find(state.verifyBefore.begin(), state.verifyBefore.end(), info.entity) == state.verifyBefore.end())
				created = info.entity;
		if (created > 0)
		{
			const Vector at = CBotGlobals::entityOrigin(engine->PEntityOfEntIndex(created));
			const Vector asked(state.wish.at[0], state.wish.at[1], state.wish.at[2]);
			RCBOT_DIAG("[RCBOT2] build-request created type=%d entity=%d pos=(%.0f %.0f %.0f) distance=%.0f resources=%.0f->%.0f\n",
				state.verifyType, created, at.x, at.y, at.z, (at - asked).Length2D(), state.verifyResources, resources);
			EmpiresBuildRequestReply(m_pEdict, state.wish, "built", state.verifyType == MgTurret ? "MG turret placed, needs an engineer" :
				state.verifyType == MlTurret ? "ML turret placed, needs an engineer" : "placed, needs an engineer");
			if (rcbot_empires_build_request_priority.GetBool())
				state.wished.push_back({created, int(engine->PEntityOfEntIndex(created)->m_NetworkSerialNumber), now + kWishedSeconds});
		}
		else
		{
			if (state.verifyHasPos)
				state.rejectedSpots.Record(state.verifyType, team, state.verifyPos.x, state.verifyPos.y, state.verifyPos.z, now);
			EmpiresBuildRequestReply(m_pEdict, state.wish, "rejected", "can't build it here");
		}
		state.verifyHasPos = false;
	}
	if (state.wishWallVerifyAt > 0.0f && now >= state.wishWallVerifyAt)
	{
		state.wishWallVerifyAt = 0.0f;
		const int pieces = CountWalls(Vector(state.wish.at[0], state.wish.at[1], state.wish.at[2])) - state.wishWallsBefore;
		RCBOT_DIAG("[RCBOT2] build-request walls pieces=%d try=%d\n", pieces, state.wish.tries);
		if (pieces > 0)
		{
			EmpiresBuildRequestReply(m_pEdict, state.wish, "built", "placed, needs an engineer");
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && rcbot_empires_build_request_priority.GetBool(); ++i)
			{
				edict_t* w = engine->PEntityOfEntIndex(i);
				int hp = 0, maxHp = 0;
				if (IsClassPrefix(w, "emp_eng_walls") && !MarkedForDeletion(w) && CClassInterface::getTeam(w) == team &&
					(CBotGlobals::entityOrigin(w) - Vector(state.wish.at[0], state.wish.at[1], state.wish.at[2])).Length2D() < 600.0f &&
					readEmpiresEntityIntProperty(w, "m_iHealth", hp) && readEmpiresEntityIntProperty(w, "m_iMaxHealth", maxHp) && hp < maxHp)
					state.wished.push_back({i, int(w->m_NetworkSerialNumber), now + kWishedSeconds});
			}
		}
		else if (state.wish.tries >= 2)
			EmpiresBuildRequestReply(m_pEdict, state.wish, "rejected", "no room for a wall in front of you");
		if (pieces > 0 || state.wish.tries >= 2)
			wishes.Remove(state.wish.userId);
		else
			wishes.Postpone(state.wish.userId, now);
	}

	tickPlayerRequests(team);
	EmpiresBuildRequest::Request researchWish;
	const bool wantsResearch = wishes.Take(EmpiresBuildRequest::Kind::Research, researchWish);
	const char* researchAnswer = "everything is researched on this server";
	char researchText[96];

	// --- Research (TODO 5.1): unlock Vehicle Factory first, then continue with turret,
	// APC-spawn and Mechanical tank upgrades once a factory is placed or the pool covers it and the item.
	// With emp_sv_research_complete 1 (test server) everything is unlocked and this is skipped. ---
	// Before the build waits below: an unfinished building or a pending emp_build check must not
	// stop research (run 20261114-2040: one start, then never reached again). Also before the CV
	// retreat, hunt and self-build drives below, which return for their whole drive (TODO 9.7).
	bool researchUnlocked = true;
	if (haveResources)
	{
		ConVar* completeVar = g_pCVar != nullptr ? g_pCVar->FindVar("emp_sv_research_complete") : nullptr;
		TeamResearch research;
		if ((completeVar == nullptr || !completeVar->GetBool()) &&
			ReadTeamResearch(team, research))
		{
			if (research.building)
			{
				state.hadResearchBuilding = true;
			}
			else if (state.hadResearchBuilding)
			{
				// Radar was destroyed: clear any stale Radar placement backoff so NextBuild rebuilds it promptly.
				state.hadResearchBuilding = false;
				state.failures[Radar] = 0;
				state.blockedUntil[Radar] = 0.0f;
				RCBOT_DIAG("[RCBOT2] commander-econ radar-lost team=%d resources=%.0f active=%d\n",
					team, resources, research.active);
			}
			researchUnlocked = research.done[kResearchVehicleFactory];
			// A placed factory (also unfinished) is paid for; post-VF research may run (TODO 9.7).
			bool factoryPlaced = false;
			for (const BuildingInfo& info : buildings)
				factoryPlaced = factoryPlaced || info.type == VehicleFactory;
			static int s_teamDoctrine[4] = { -1, -1, -1, -1 };
			const int cvarDoc = rcbot_empires_research_doctrine.GetInt();
			int doctrine = 0;
			if (cvarDoc >= 0 && cvarDoc <= 3)
			{
				doctrine = cvarDoc;
				s_teamDoctrine[team] = doctrine;
			}
			else
			{
				if (s_teamDoctrine[team] < 1 || s_teamDoctrine[team] > 3)
				{
					unsigned int seed = static_cast<unsigned int>(team * 2654435761u) ^
						static_cast<unsigned int>(gpGlobals != nullptr ? gpGlobals->tickcount : 0) ^
						static_cast<unsigned int>(std::rand());
					if (gpGlobals != nullptr && STRING(gpGlobals->mapname) != nullptr)
						for (const char* p = STRING(gpGlobals->mapname); *p != '\0'; ++p)
							seed = (seed ^ static_cast<unsigned char>(*p)) * 16777619u;
					s_teamDoctrine[team] = ResolveResearchDoctrine(-1, seed);
					RCBOT_DIAG("[RCBOT2] commander-econ doctrine team=%d doctrine=%d name=%s\n",
						team, s_teamDoctrine[team], ResearchDoctrineName(s_teamDoctrine[team]));
				}
				doctrine = s_teamDoctrine[team];
			}
			const int next = NextResearch(research.done, factoryPlaced, resources, doctrine);
			const bool postFactory = researchUnlocked;
			// A player asked: start without the usual reserve.
			const bool affordResearch = !postFactory || resources >= 350.0f || wantsResearch;
			if (wantsResearch)
			{
				const int item = research.active != 0 ? research.active : next;
				if (!research.building)
					researchAnswer = "we need a finished radar first";
				else if (item == 0)
					researchAnswer = "nothing useful left right now";
				else
				{
					snprintf(researchText, sizeof(researchText), "%s %s", research.active == 0 ? "starting" :
						research.paused ? "resuming" : "already running:", ResearchName(item));
					researchAnswer = researchText;
				}
				state.nextResearch = (std::min)(state.nextResearch, now);
			}
			if (research.building && affordResearch && now >= state.nextResearch &&
				((research.active != 0 && research.paused) || (research.active == 0 && next != 0)))
			{
				EmpiresNativePlacement::ContextIdentity researchContext;
				bool researchCommander = false;
				if (EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), researchContext) &&
					EmpiresNativePlacement::ReadCommanderMode(researchContext, researchCommander) && researchCommander)
				{
					// A research paused for lack of money is never resumed by the game itself
					// (ResearchResume 0x682d16 only after the radar returns, or by this command).
					if (research.active != 0 && research.paused)
					{
						helpers->ClientCommand(m_pEdict, "emp_comm_research_resume\n");
						RCBOT_DIAG("[RCBOT2] commander-econ research resume item=%d resources=%.0f\n", research.active, resources);
					}
					else
					{
						char researchCommand[48];
						snprintf(researchCommand, sizeof(researchCommand), "emp_comm_research %d\n", next);
						helpers->ClientCommand(m_pEdict, researchCommand);
						RCBOT_DIAG("[RCBOT2] commander-econ research start item=%d resources=%.0f\n", next, resources);
					}
					state.nextResearch = now + 10.0f;
				}
			}
			if (research.active != state.lastResearchActive || research.paused != state.lastResearchPaused ||
				now >= state.nextResearchLog)
			{
				state.nextResearchLog = now + 30.0f;
				state.lastResearchActive = research.active;
				state.lastResearchPaused = research.paused;
				RCBOT_DIAG("[RCBOT2] commander-econ research state active=%d remaining=%d paused=%d building=%d structural=%d factory=%d next=%d\n",
					research.active, research.remaining, int(research.paused), int(research.building),
					int(research.done[kResearchStructural]), int(research.done[kResearchVehicleFactory]), next);
			}
		}
	}

	if (wantsResearch)
		EmpiresBuildRequestReply(m_pEdict, researchWish, "research", researchAnswer);

	Inventory inventory;
	int unfinished = 0;
	for (const BuildingInfo& info : buildings)
	{
		++inventory.count[info.type];
		if (!info.underConstruction)
			continue;
		// A building no Engineer could take after every try does not hold up the next one
		// (Coast, run 20261120-154142: two refineries at 50/150 without a stand spot, no vehicle
		// factory in 15 min with 9000 resources).
		bool givenUp = false;
		for (const auto& entry : state.assignTries)
			givenUp = givenUp || (entry.entity == info.entity && entry.tries >= kMaxAssignTries);
		if (!givenUp)
			++unfinished;
	}

	// --- Engineers: living ones, and assignment of unfinished or damaged buildings. ---
	int livingEngineers = 0;
	std::vector<CBotEmpires*> freeEngineers;
	std::vector<CBotEmpires*> engineers; // every living engineer; the priority ladder decides who may be pulled
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (bot == nullptr || bot == this || !bot->inUse() || bot->getEdict() == nullptr || !bot->isAlive() ||
			CClassInterface::getTeam(bot->getEdict()) != team)
			continue;
		CBotEmpires* engineer = static_cast<CBotEmpires*>(bot);
		if (!engineer->isEmpiresEngineerClass() || EmpiresIsEngibot(bot->getEdict()))
			continue;
		// Lawliet crew belongs to the rush: build jobs and escorts ran before the Lawliet task and sent
		// the crew engineer 9700-14000 units home right after disembarking, so the ammo crate beside the
		// enemy CV came in 3 of 15 forced runs (20261127-151500: escort, then refinery 534).
		if (EmpiresLawlietIsCrew(team, engine->IndexOfEdict(bot->getEdict())))
			continue;
		++livingEngineers;
		engineers.push_back(engineer);
		// A turret job finishes first; so does a claimed vehicle repair call (run 122757: the
		// econ assignment pulled engineer #8 off a 27/150 tank twice, the tank waited 160 s).
		if (engineer->m_buildAssign.stage == 0 && engineer->m_turretBuild.refinery == 0 &&
			!engineer->hasActiveHumanCommanderOrder() && !engineer->hasActiveEmpiresMoveAnchor() &&
			!engineer->empiresVehicleRepairClaimed())
			freeEngineers.push_back(engineer);
	}
	const bool commanderEngineer = rcbot_empires_commander_engineer.GetBool() && isEmpiresEngineerClass();
	if (s_cvHomeVehicle[team] != engine->IndexOfEdict(vehicle))
	{
		s_cvHome[team] = vehicleOrigin;
		s_cvHomeVehicle[team] = engine->IndexOfEdict(vehicle);
	}
	const Vector home = s_cvHome[team];
	float zone = kCommanderZoneMax;
	{
		float nearestRefinery = -1.0f;
		for (const BuildingInfo& info : buildings)
			if (info.type == Refinery)
			{
				const float d = (CBotGlobals::entityOrigin(engine->PEntityOfEntIndex(info.entity)) - home).Length();
				if (nearestRefinery < 0.0f || d < nearestRefinery)
					nearestRefinery = d;
			}
		if (nearestRefinery >= 0.0f)
			zone = (std::max)(kCommanderZoneMin, (std::min)(kCommanderZoneMax, nearestRefinery + kCommanderZoneMargin));
	}
	// The Commander is the only engineer: a building beyond his reach (zone + margin, see farCore) will not be
	// built by anyone and must not hold the next placement (A/B 20261128-002502: BE refinery 10467 from home,
	// no factory in 15 min with 953 resources).
	if (rcbot_empires_commander_far_core.GetBool() && commanderEngineer && livingEngineers == 0)
		for (const BuildingInfo& info : buildings)
		{
			if (!info.underConstruction)
				continue;
			bool givenUp = false;
			for (const auto& entry : state.assignTries)
				givenUp = givenUp || (entry.entity == info.entity && entry.tries >= kMaxAssignTries);
			edict_t* e = engine->PEntityOfEntIndex(info.entity);
			if (givenUp || e == nullptr || (CBotGlobals::entityOrigin(e) - home).Length() < zone + kCommanderZoneMargin)
				continue;
			--unfinished;
			if (state.lastUnreachableLog != info.entity)
			{
				state.lastUnreachableLog = info.entity;
				RCBOT_DIAG("[RCBOT2] commander-econ unreachable building=%d class=%s home_distance=%.0f reach=%.0f counted=0\n",
					info.entity, e->GetClassName(), (CBotGlobals::entityOrigin(e) - home).Length(), zone + kCommanderZoneMargin);
			}
		}

	// --- CV survival retreat (TODO 5.23): pull the CV back when an enemy vehicle closes in
	// or the CV takes heavy fire, preferring a finished repair pad or open mesh away from threat. ---
	if (now >= state.nextRetreatCheck)
	{
		state.nextRetreatCheck = now + 1.0f;
		float cvHealth = -1.0f;
		if (readEmpiresFloatProperty(vehicle, "m_flTotalHealth", cvHealth) && cvHealth > 0.0f)
			state.cvMaxHealth = (std::max)(state.cvMaxHealth, cvHealth);
		const int enemyTeam = team == 2 ? 3 : 2;
		float nearestThreatDist = 1.0e9f;
		Vector threatOrigin(0, 0, 0);
		bool hasEnemyVehicle = false;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClassPrefix(e, "emp_vehicle") || e == vehicle)
				continue;
			int eTeam = -1;
			if (!readEmpiresIntProperty(e, "m_iTeamNum", eTeam) || eTeam != enemyTeam ||
				!EmpiresVehicleAlive(this, e))
				continue;
			Vector at;
			if (!EnemyKnownAt(team, e, at))
				continue; // 3.20: an unseen enemy vehicle is no retreat reason
			const float d = (at - vehicleOrigin).Length2D();
			if (d < 2200.0f && d < nearestThreatDist)
			{
				nearestThreatDist = d;
				threatOrigin = at;
				hasEnemyVehicle = true;
			}
		}
		const float hpDrop = (state.lastCvHealth > 0.0f && cvHealth > 0.0f) ? (state.lastCvHealth - cvHealth) : 0.0f;
		const bool lowHp = state.cvMaxHealth > 0.0f && cvHealth > 0.0f && cvHealth < state.cvMaxHealth * 0.7f;
		const bool heavyFire = hpDrop >= 30.0f || (hpDrop >= 10.0f && lowHp);
		if (cvHealth > 0.0f)
			state.lastCvHealth = cvHealth;
		if (hasEnemyVehicle || heavyFire)
		{
			// 3.20: under fire from an unseen attacker the threat stays unknown; the retreat then goes to
			// the own pad / toward home (priority order below) instead of away from a hidden enemy.
			if (!hasEnemyVehicle && !EmpiresFairIntelEnabled(team))
			{
				// Find nearest living enemy player as threat direction when taking fire.
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* p = engine->PEntityOfEntIndex(i);
					if (p == nullptr || p->IsFree() || CClassInterface::getTeam(p) != enemyTeam ||
						!CBotGlobals::entityIsAlive(p))
						continue;
					const Vector at = CBotGlobals::entityOrigin(p);
					const float d = (at - vehicleOrigin).Length2D();
					if (d < nearestThreatDist)
					{
						nearestThreatDist = d;
						threatOrigin = at;
					}
				}
			}
			Vector retreatGoal(0, 0, 0);
			bool haveRetreat = false;
			const bool localRetreat = rcbot_empires_cv_retreat_local.GetBool();
			float cvWidth = 284.0f;
			if (vehicle->GetCollideable() != nullptr)
			{
				const Vector size = vehicle->GetCollideable()->OBBMaxs() - vehicle->GetCollideable()->OBBMins();
				if (size.x > 40.0f && size.x < 400.0f)
					cvWidth = size.x;
			}
			// Priority 1: finished own repair station further from the threat.
			// TODO 22: keep local (<= 3000 HU, nearest safe pad, verified vehicle path) so the CV
			// does not ping-pong 14,000 HU between the base pad and a forward pad (playtest 160813).
			std::vector<std::pair<float, Vector>> padCandidates;
			for (const BuildingInfo& info : buildings)
			{
				if (info.type != Repair || info.health < info.maxHealth)
					continue;
				edict_t* pad = engine->PEntityOfEntIndex(info.entity);
				if (pad == nullptr || pad->IsFree())
					continue;
				const Vector padAt = CBotGlobals::entityOrigin(pad);
				const float padDist = (padAt - vehicleOrigin).Length2D();
				const float padThreatDist = nearestThreatDist < 1.0e8f ? (padAt - threatOrigin).Length2D() : 1.0e9f;
				if (localRetreat)
				{
					if (!CvRetreatPadEligible(padDist, padThreatDist, nearestThreatDist))
						continue;
					padCandidates.push_back({padDist, padAt});
				}
				else
				{
					if (padDist < 500.0f)
						continue;
					if (nearestThreatDist < 1.0e8f && padThreatDist <= nearestThreatDist)
						continue;
					retreatGoal = padAt;
					haveRetreat = true;
					break;
				}
			}
			if (localRetreat && !padCandidates.empty())
			{
				std::sort(padCandidates.begin(), padCandidates.end(),
					[](const std::pair<float, Vector>& a, const std::pair<float, Vector>& b) { return a.first < b.first; });
				for (const auto& entry : padCandidates)
				{
					if (RCBotNavMesh::IsLoaded())
					{
						RCBotNavMesh::Path path;
						const float cvHeight = EmpiresVehicleClearance::RequiredClearanceForChassis(team == EMP_TEAM_NF ? 16 : 15);
						const RCBotNavMesh::PathResult result =
							RCBotNavMesh::BuildVehiclePath(vehicleOrigin, entry.second, path, cvWidth, false, 32.0f, vehicle,
								rcbot_empires_cv_max_climb.GetFloat(), cvHeight);
						const float straight = entry.first;
						if (result != RCBotNavMesh::PathResult::SUCCESS || path.points.size() < 2 ||
							path.length > (std::max)(straight * 1.8f, straight + 600.0f) || path.length > 4200.0f)
							continue;
					}
					retreatGoal = entry.second;
					haveRetreat = true;
					break;
				}
			}
			// Priority 2: reachable navmesh spot away from the threat (or back toward base home).
			// Pick the candidate that maximizes distance from the threat (CVs often spawn near
			// a map edge where straight back is off-mesh and escaping sideways is the best option).
			if (!haveRetreat && RCBotNavMesh::IsLoaded())
			{
				// Collect own finished turrets and core buildings to reward sheltering behind them.
				std::vector<Vector> friendlyDefenses;
				if (localRetreat)
				{
					for (const BuildingInfo& info : buildings)
					{
						if (info.underConstruction ||
							(info.type != MgTurret && info.type != MlTurret && info.type != Barracks && info.type != VehicleFactory))
							continue;
						edict_t* b = engine->PEntityOfEntIndex(info.entity);
						if (b != nullptr && !b->IsFree())
							friendlyDefenses.push_back(CBotGlobals::entityOrigin(b));
					}
				}
				const bool hasRecentRetreat = localRetreat && (now - state.lastRetreatAt) < kCvRetreatAntiPingPongSeconds &&
					state.lastRetreatDir.Length2D() > 0.5f;
				Vector away = nearestThreatDist < 1.0e8f ? (vehicleOrigin - threatOrigin) : (home - vehicleOrigin);
				away.z = 0.0f;
				const float awayLen = away.Length();
				const float baseYaw = awayLen > 1.0f ? RAD2DEG(std::atan2(away.y, away.x)) : 0.0f;
				static const float kOffsets[] = {0.0f, 30.0f, -30.0f, 60.0f, -60.0f, 90.0f, -90.0f, 120.0f, -120.0f};
				// Candidates sorted by score; only one with a real vehicle route counts.
				struct RetreatCandidate { float score; Vector at; };
				std::vector<RetreatCandidate> candidates;
				for (float dist : {1800.0f, 1200.0f, 800.0f})
				{
					for (float off : kOffsets)
					{
						const float rad = DEG2RAD(baseYaw + off);
						const Vector cand(vehicleOrigin.x + std::cos(rad) * dist,
							vehicleOrigin.y + std::sin(rad) * dist, vehicleOrigin.z);
						Vector mesh;
						if (!RCBotNavMesh::ClosestPointOnMesh(cand, 300.0f, mesh))
							continue;
						if (RCBotNavMesh::PointNearBuilding(mesh, 200.0f) ||
							!RCBotNavMesh::CanReachComponent(vehicleOrigin, mesh))
							continue;
						if ((mesh - vehicleOrigin).Length2D() < 500.0f)
							continue;
						const float threatAfter = nearestThreatDist < 1.0e8f ?
							(mesh - threatOrigin).Length2D() : (mesh - vehicleOrigin).Length2D();
						if (nearestThreatDist < 1.0e8f && threatAfter < nearestThreatDist + 150.0f)
							continue;
						float score = threatAfter;
						if (localRetreat)
						{
							bool behindDefense = false;
							if (nearestThreatDist < 1.0e8f)
							{
								for (const Vector& def : friendlyDefenses)
								{
									if ((def - mesh).Length2D() <= 1800.0f &&
										(def - threatOrigin).Length2D() + 150.0f < threatAfter)
									{
										behindDefense = true;
										break;
									}
								}
							}
							Vector moveDir = mesh - vehicleOrigin;
							moveDir.z = 0.0f;
							const float moveLen = moveDir.Length2D();
							const float moveDot = moveLen > 1.0f ?
								(moveDir.x * state.lastRetreatDir.x + moveDir.y * state.lastRetreatDir.y) / moveLen : 0.0f;
							score = ScoreCvRetreatCandidate(threatAfter, behindDefense, hasRecentRetreat,
								(mesh - state.lastRetreatFrom).Length2D(), moveDot);
						}
						candidates.push_back({score, mesh});
					}
				}
				std::sort(candidates.begin(), candidates.end(),
					[](const RetreatCandidate& a, const RetreatCandidate& b) { return a.score > b.score; });
				int routeChecks = 0;
				for (const RetreatCandidate& c : candidates)
				{
					if (routeChecks >= 6)
						break;
					++routeChecks;
					RCBotNavMesh::Path path;
					const float cvHeight = EmpiresVehicleClearance::RequiredClearanceForChassis(team == EMP_TEAM_NF ? 16 : 15);
					const RCBotNavMesh::PathResult result =
						RCBotNavMesh::BuildVehiclePath(vehicleOrigin, c.at, path, cvWidth, false, 32.0f, vehicle,
							rcbot_empires_cv_max_climb.GetFloat(), cvHeight);
					const float straight = (c.at - vehicleOrigin).Length2D();
					const bool ok = result == RCBotNavMesh::PathResult::SUCCESS && path.points.size() >= 2 &&
						path.length <= (std::max)(straight * 1.8f, straight + 600.0f);
					if (!ok)
					{
						RCBOT_DIAG("[RCBOT2] commander-cv retreat-reject userid=%d to=(%.0f %.0f %.0f) result=%s length=%.0f straight=%.0f\n",
							engine->GetPlayerUserId(m_pEdict), c.at.x, c.at.y, c.at.z,
							RCBotNavMesh::PathResultName(result), path.length, straight);
						continue;
					}
					retreatGoal = c.at;
					haveRetreat = true;
					break;
				}
			}
			if (haveRetreat)
			{
				m_commanderBuild.siteDrive = true;
				m_commanderBuild.hunt = false;
				m_commanderBuild.buildTurret = false;
				m_commanderBuild.target = nullptr;
				m_commanderBuild.driveGoal = retreatGoal;
				m_commanderBuild.stage = 3;
				m_commanderBuild.deadline = now + 10.0f;
				state.nextRetreatCheck = now + (localRetreat ? 25.0f : 20.0f);
				state.lastRetreatFrom = vehicleOrigin;
				Vector retreatDir = retreatGoal - vehicleOrigin;
				retreatDir.z = 0.0f;
				if (retreatDir.Length2D() > 1.0f)
					retreatDir.NormalizeInPlace();
				state.lastRetreatDir = retreatDir;
				state.lastRetreatAt = now;
				state.nextTick = now + 0.1f;
				RCBOT_DIAG("[RCBOT2] commander-cv retreat userid=%d reason=%s hp=%.0f/%.0f threat_dist=%.0f from=(%.0f %.0f %.0f) to=(%.0f %.0f %.0f) dist=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), hasEnemyVehicle ? "enemy-vehicle" : "heavy-fire",
					cvHealth, state.cvMaxHealth, nearestThreatDist < 1.0e8f ? nearestThreatDist : -1.0f,
					vehicleOrigin.x, vehicleOrigin.y, vehicleOrigin.z,
					retreatGoal.x, retreatGoal.y, retreatGoal.z, (retreatGoal - vehicleOrigin).Length2D());
				return;
			}
		}
	}

	// --- Boomtanking (user 2026-11-12): enemy infantry inside the base zone -> drive the CV
	// over them, then back here. Before any building work: the base comes first. ---
	// Boomtanking: 1 = on except on rainbowroad (user: the CV would fall off the road), 2 = everywhere.
	const char* huntMap = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
	const bool boomtankHere = rcbot_empires_commander_boomtank.GetInt() >= 2 ||
		(rcbot_empires_commander_boomtank.GetInt() == 1 &&
			(huntMap == nullptr || std::strstr(huntMap, "rainbowroad") == nullptr));
	if (commanderEngineer && boomtankHere && now >= state.nextHuntCheck)
	{
		state.nextHuntCheck = now + 1.0f;
		const int enemyTeam = team == 2 ? 3 : 2;
		int prey = -1;
		float preyDistance = kCommanderHuntReach;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || CClassInterface::getTeam(player) != enemyTeam ||
				!CBotGlobals::entityIsAlive(player) || EmpiresVehiclePlayerVehicle(this, player) >= 0)
				continue;
			Vector at;
			if (!EnemyKnownAt(team, player, at))
				continue;
			const float d = (at - vehicleOrigin).Length2D();
			if ((at - home).Length2D() < zone && std::fabs(at.z - vehicleOrigin.z) < 160.0f && d < preyDistance)
			{
				prey = i;
				preyDistance = d;
			}
		}
		if (prey > 0)
		{
			m_commanderBuild.hunt = true;
			m_commanderBuild.buildTurret = false;
			m_commanderBuild.target = nullptr;
			m_commanderBuild.huntZone = zone;
			m_commanderBuild.driveGoal = vehicleOrigin; // come back to where the CV stood
			m_commanderBuild.stage = 3;
			m_commanderBuild.deadline = now + 10.0f;
			state.nextTick = now + 0.1f;
			RCBOT_DIAG("[RCBOT2] commander-hunt start userid=%d prey=%d distance=%.0f zone=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), prey, preyDistance, zone);
			return;
		}
	}
	// Unfinished or damaged buildings by priority tier (TODO 9.2): core first, then front, then the rest;
	// an engineer on a lower-tier job (turret, wall, camera, earlier assignment) can be pulled off.
	bool haveFinishedBarracks = false;
	int finishedRefineries = 0;
	bool haveFinishedRadar = false;
	bool haveFinishedVf = false;
	for (const BuildingInfo& info : buildings)
	{
		if (info.underConstruction)
			continue;
		if (info.type == Barracks)
			haveFinishedBarracks = true;
		else if (info.type == Refinery)
			++finishedRefineries;
		else if (info.type == Radar)
			haveFinishedRadar = true;
		else if (info.type == VehicleFactory)
			haveFinishedVf = true;
	}
	// Etappe C3: build allocation-free engineer doctrine snapshot for multi-engineer weighting.
	// Hard guarantee: Home-Bootstrap (MATCH_FLOW R1-R5), human wishes, and single-engineer pools
	// always receive 0.0 build penalty.
	const bool homeBootstrapActive = EmpiresSquadDoctrine::IsHomeBootstrapActive(
		haveFinishedBarracks, finishedRefineries, haveFinishedRadar, haveFinishedVf);
	EmpiresSquadDoctrine::EngineerCandidateDesc freeEngDescs[EmpiresSquadDoctrine::kMaxTeamEngineers];
	int freeEngDescCount = 0;
	if (rcbot_empires_squad_doctrine.GetBool() && freeEngineers.size() >= 2)
	{
		for (CBotEmpires* eng : freeEngineers)
		{
			if (freeEngDescCount >= EmpiresSquadDoctrine::kMaxTeamEngineers)
				break;
			EmpiresSquadDoctrine::EngineerCandidateDesc desc;
			eng->describeEmpiresEngineerForDoctrine(desc);
			if (desc.memberId > 0)
				freeEngDescs[freeEngDescCount++] = desc;
		}
	}
	const auto engineerDoctrineFor = [&](CBotEmpires* eng, int candCount, bool isBootstrapOrHuman)
	{
		if (!rcbot_empires_squad_doctrine.GetBool() || freeEngDescCount <= 1 || eng == nullptr || eng->getEdict() == nullptr)
			return EmpiresSquadDoctrine::EngineerDoctrineProfile();
		const int uid = engine->GetPlayerUserId(eng->getEdict());
		return EmpiresSquadDoctrine::EvaluateEngineerDoctrine(
			true, uid, freeEngDescs, freeEngDescCount, candCount,
			homeBootstrapActive || isBootstrapOrHuman, isBootstrapOrHuman);
	};
	const auto engineerWeightedDist = [&](CBotEmpires* eng, float rawDist, int candCount, bool isBootstrapOrHuman)
	{
		const EmpiresSquadDoctrine::EngineerDoctrineProfile prof =
			engineerDoctrineFor(eng, candCount, isBootstrapOrHuman);
		return EmpiresSquadDoctrine::AdjustedBuildDistance(rawDist, prof.buildDistanceAdjustHu);
	};
	const bool selfBuild = commanderEngineer && !wishes.HasBuilding(); // stays in the seat for an open player request
	std::vector<std::pair<int, const BuildingInfo*>> byTier;
	for (const BuildingInfo& info : buildings)
	{
		if (info.health >= info.maxHealth)
			continue;
		edict_t* e = engine->PEntityOfEntIndex(info.entity);
		bool fullyBuilt = false;
		const bool damaged = readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", fullyBuilt) && fullyBuilt;
		byTier.push_back({EmpiresPriority::BuildingTier(e->GetClassName(), !haveFinishedBarracks, damaged), &info});
	}
	// What a player asked for comes before every other core building (rcbot_empires_build_request_priority).
	state.wished.erase(std::remove_if(state.wished.begin(), state.wished.end(), [&](const CommanderEconomyState::Wished& w)
	{
		edict_t* e = engine->PEntityOfEntIndex(w.entity);
		return e == nullptr || e->IsFree() || int(e->m_NetworkSerialNumber) != w.serial || now >= w.until ||
			w.until - now > kWishedSeconds;
	}), state.wished.end());
	std::vector<BuildingInfo> wishedWalls;
	wishedWalls.reserve(state.wished.size());
	for (const auto& w : state.wished)
	{
		edict_t* e = engine->PEntityOfEntIndex(w.entity);
		bool listed = false;
		for (auto& entry : byTier)
			if (entry.second->entity == w.entity)
			{
				entry.first = (std::min)(entry.first, int(EmpiresPriority::TIER_CORE));
				listed = true;
			}
		BuildingInfo info;
		info.entity = w.entity;
		info.type = -1; // a wall piece: no building type
		info.underConstruction = true;
		if (!listed && IsClassPrefix(e, "emp_eng_walls") && readEmpiresEntityIntProperty(e, "m_iHealth", info.health) &&
			readEmpiresEntityIntProperty(e, "m_iMaxHealth", info.maxHealth) && info.health < info.maxHealth)
		{
			wishedWalls.push_back(info);
			byTier.push_back({EmpiresPriority::TIER_FRONT, &wishedWalls.back()});
		}
	}
	const auto isWished = [&](int entity)
	{
		for (const auto& w : state.wished)
			if (w.entity == entity)
				return true;
		return false;
	};
	std::stable_sort(byTier.begin(), byTier.end(), [&](const std::pair<int, const BuildingInfo*>& a,
		const std::pair<int, const BuildingInfo*>& b)
	{
		if (a.first != b.first)
			return a.first < b.first;
		return isWished(a.second->entity) && !isWished(b.second->entity);
	});
	for (const auto& tiered : byTier)
	{
		const BuildingInfo& info = *tiered.second;
		const int tier = tiered.first;
		std::vector<CBotEmpires*> candidates;
		for (CBotEmpires* engineer : engineers)
			if (EmpiresPriority::Preempts(tier, engineer->empiresEngineerJob()))
				candidates.push_back(engineer);
		if (candidates.empty() && !selfBuild)
			continue;
		edict_t* building = engine->PEntityOfEntIndex(info.entity);
		// An unfinished vehicle factory (350 HP) or Barracks (400 HP, TODO 53) can accept a co-builder
		// when a nearby free engineer is available (Barracks co-builder capped to <= 2200 HU & < 80% HP).
		const bool factoryBuild = info.type == VehicleFactory && info.underConstruction;
		const bool barracksBuild = info.type == Barracks && info.underConstruction;
		int maxBuilders = factoryBuild ? (std::max)(1, rcbot_empires_factory_builders.GetInt()) : 1;
		if (barracksBuild && info.maxHealth > 0 && info.health * 5 < info.maxHealth * 4)
			maxBuilders = 2;
		int builders = 0;
		for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
		{
			CBot* bot = CBots::getBot(slot);
			if (bot != nullptr && bot != this && bot->inUse() &&
				static_cast<CBotEmpires*>(bot)->m_buildAssign.stage != 0 &&
				static_cast<CBotEmpires*>(bot)->m_buildAssign.building.get() == building)
				++builders;
		}
		if (builders >= maxBuilders)
			continue;
		if (barracksBuild && builders > 0 && building != nullptr)
		{
			const Vector bAt = CBotGlobals::entityOrigin(building);
			candidates.erase(std::remove_if(candidates.begin(), candidates.end(),
				[&](CBotEmpires* eng) {
					return eng == nullptr || !EmpiresCommanderEconomy::ShouldAllowCoBuilderForBarracks(
						true, info.health, info.maxHealth, eng->distanceFrom(bAt));
				}), candidates.end());
		}
		// A further builder only from the free engineers (no self-build by the commander for it).
		if (builders > 0 && candidates.empty())
			continue;
		CommanderEconomyState::AssignTry* tries = nullptr;
		for (auto& entry : state.assignTries)
			if (entry.entity == info.entity)
				tries = &entry;
		if (tries == nullptr)
		{
			state.assignTries.push_back({info.entity, 0, 0.0f});
			tries = &state.assignTries.back();
		}
		if (tries->tries >= kMaxAssignTries)
		{
			// Tier 1/2 orders are never given up silently (R2, run 20261125-133129: NF radar given up after
			// 6 refusals, BE pad and armory likewise): pause, then start the round of tries again.
			if (!EmpiresPriority::NeverGiveUp(tier))
				continue;
			tries->tries = 0;
			tries->next = now + EmpiresPriority::kRetryPause;
			++tries->rounds;
			RCBOT_DIAG("[RCBOT2] stall-escalate who=commander-build stage=%d reason=unaccepted building=%d class=%s tier=%s candidates=%zu\n",
				tries->rounds, info.entity, building->GetClassName(), EmpiresPriority::TierName(tier), candidates.size());
			continue;
		}
		if (now < tries->next)
			continue;
		// TODO 9.8 (rcbot_empires_threat_map): an engineer stalled against a known enemy vehicle on the way
		// to this building (or one next to it); the next one would walk into the same spot. Hold it until
		// the vehicle is gone from the team's view (30-120 s), the other buildings go on.
		if (EmpiresThreatBuildingBlocked(team, building))
		{
			tries->next = now + 5.0f;
			RCBOT_DIAG("[RCBOT2] commander-econ defer building=%d class=%s reason=enemy-vehicle tier=%s\n", info.entity,
				building->GetClassName(), EmpiresPriority::TierName(tier));
			continue;
		}
		// The Commander Engineer builds it himself when it is in the safe zone around the CV,
		// no enemy is near it and no other Engineer is close and not fighting (user 2026-11-12).
		// Not for a scratch (run 100232: out of the CV for barracks 242/250 and armory 117/125,
		// minutes to get back in, the vehicle factory never came); free Engineers still take those.
		const bool scratch = info.health * 4 >= info.maxHealth * 3;
		if (scratch && candidates.empty())
			continue;
		const bool deferSelfBuildForVf = EmpiresCommanderEconomy::ShouldDeferCommanderSelfBuildForPendingFactory(
			info.type, researchUnlocked, rcbot_empires_vehicles.GetBool(), inventory.count[VehicleFactory],
			unfinished, MaxUnfinished(livingEngineers), haveResources ? resources : 0.0f,
			kCost[VehicleFactory], now < state.blockedUntil[VehicleFactory]);
		if (selfBuild && !scratch && !deferSelfBuildForVf)
		{
			const Vector at = CBotGlobals::entityOrigin(building);
			const float cvDistance = (at - vehicleOrigin).Length();
			int helper = -1;
			bool enemyNear = false;
			for (int slot = 0; slot < RCBOT_MAXPLAYERS && helper < 0; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot == nullptr || bot == this || !bot->inUse() || bot->getEdict() == nullptr || !bot->isAlive() ||
					CClassInterface::getTeam(bot->getEdict()) != team || !static_cast<CBotEmpires*>(bot)->isEmpiresEngineerClass())
					continue;
				if (bot->distanceFrom(at) < kCommanderBuildHelperRange && !bot->hasEnemy())
					helper = engine->GetPlayerUserId(bot->getEdict());
			}
			for (int i = 1; i <= gpGlobals->maxClients && !enemyNear; ++i)
			{
				edict_t* player = engine->PEntityOfEntIndex(i);
				const int playerTeam = player != nullptr && !player->IsFree() ? CClassInterface::getTeam(player) : 0;
				enemyNear = (playerTeam == 2 || playerTeam == 3) && playerTeam != team &&
					CBotGlobals::entityIsAlive(player) && EnemyKnownNear(team, player, at, kCommanderBuildEnemyRange, false);
			}
			const float homeDistance = (at - home).Length();
			// A factory placed far from the base (teammate fallback, TODO 5.8c) is outside the zone:
			// after two assignment rounds (about 20 s) the Commander drives there himself, unless an
			// Engineer is already at it (helper), then he builds with that help.
			const bool farFactory = info.type == VehicleFactory && tries->tries >= 2;
			// No free engineer for a core building outside the zone: nobody else will build it, and with
			// one engineer it holds every further placement (MaxUnfinished) and the reserve (10-bot DMZ
			// 20261127-234142: NF refinery 6237, BE barracks 6230 from home, zone 6000, no VF / no vehicle
			// in 15 min). After two skip rounds the Commander drives there himself.
			// Only just outside (zone + margin): an unbounded rule sent the CV 10,500 HU across DMZ to a refinery
			// and the factory came later (A/B 20261128-001937 vs -002002).
			const bool farCore = rcbot_empires_commander_far_core.GetBool() && candidates.empty() &&
				tier <= EmpiresPriority::TIER_CORE && tries->tries >= 2 && homeDistance < zone + kCommanderZoneMargin;
			// A building beside the Commander vehicle where it stands now (it drove to a remote factory site).
			const bool nearVehicle = rcbot_empires_commander_far_core.GetBool() && cvDistance < zone;
			if (helper < 0 && !enemyNear && (homeDistance < zone || farFactory || farCore || nearVehicle))
			{
				bool drive = cvDistance > rcbot_empires_commander_drive_from.GetFloat();
				Vector back = vehicleOrigin - at;
				back.z = 0.0f;
				back = back.Length() > 1.0f ? back / back.Length() : Vector(1, 0, 0);
				Vector goal;
				const bool goalFound = !drive || CommanderDriveGoal(at, back, cvDistance, goal);
				if (!goalFound && cvDistance <= kCommanderWalkRange)
					drive = false;
				if (!goalFound && drive && candidates.empty())
				{
					tries->next = now + 10.0f;
					continue;
				}
				if (goalFound || !drive)
				{
					++tries->tries;
					tries->next = now + 10.0f;
					m_commanderBuild.stage = drive ? 3 : 1;
					m_commanderBuild.target = building;
					m_commanderBuild.buildTurret = false;
					m_commanderBuild.hunt = false;
					m_commanderBuild.deadline = now + 10.0f;
					if (drive)
						m_commanderBuild.driveGoal = goal;
					RCBOT_DIAG("[RCBOT2] commander-build stage=%s userid=%d building=%d class=%s health=%d/%d cv_distance=%.0f "
						"home_distance=%.0f zone=%.0f try=%d\n", drive ? "drive" : "exit",
						engine->GetPlayerUserId(m_pEdict), info.entity, building->GetClassName(), info.health,
						info.maxHealth, cvDistance, homeDistance, zone, tries->tries);
					return;
				}
			}
			if (candidates.empty())
			{
				if (helper < 0 && state.lastSelfBuildSkip != info.entity)
				{
					state.lastSelfBuildSkip = info.entity;
					RCBOT_DIAG("[RCBOT2] commander-build skip building=%d reason=%s home_distance=%.0f zone=%.0f\n", info.entity,
						enemyNear ? "enemy-near" : "outside-zone", homeDistance, zone);
				}
				// Count the round for farCore (one per 10 s), only while nothing but the zone stops him.
				if (helper < 0 && !enemyNear && tier <= EmpiresPriority::TIER_CORE && homeDistance < zone + kCommanderZoneMargin &&
					now >= tries->next)
				{
					++tries->tries;
					tries->next = now + 10.0f;
					if (tries->tries == 2 && rcbot_empires_commander_far_core.GetBool())
						RCBOT_DIAG("[RCBOT2] stall-escalate who=commander-build stage=1 reason=outside-zone-no-engineer building=%d class=%s home_distance=%.0f zone=%.0f\n",
							info.entity, building->GetClassName(), homeDistance, zone);
				}
				continue;
			}
		}
		if (candidates.empty())
			continue;
		// Idle engineers first, then the one on the lowest-priority job, then the nearest; the engineer that
		// last held this order goes last when another one exists (a stalled walk is not repeated by him).
		// The vehicle factory: the nearest preemptable engineer, whatever his job (the walk dominated:
		// DMZ 27.11. an engineer 6500 HU away got it, the build started 30/82 s after placement).
		const bool nearestFirst = (factoryBuild && rcbot_empires_factory_builders.GetInt() > 1) || isWished(info.entity);
		const bool protectBuild = isWished(info.entity) || factoryBuild || tier <= EmpiresPriority::TIER_EMERGENCY;
		const int candCount = static_cast<int>(candidates.size());
		std::sort(candidates.begin(), candidates.end(), [&](CBotEmpires* a, CBotEmpires* b)
		{
			const bool aLast = engine->GetPlayerUserId(a->getEdict()) == tries->lastUserId;
			const bool bLast = engine->GetPlayerUserId(b->getEdict()) == tries->lastUserId;
			if (aLast != bLast)
				return bLast;
			const float distA = engineerWeightedDist(a, a->distanceFrom(building), candCount, protectBuild);
			const float distB = engineerWeightedDist(b, b->distanceFrom(building), candCount, protectBuild);
			if (nearestFirst)
				return distA < distB;
			return EmpiresPriority::BetterCandidateNear(a->empiresEngineerJob(), distA,
				b->empiresEngineerJob(), distB, rcbot_empires_build_assign_near.GetFloat());
		});
		CBotEmpires* const chosen = candidates.front();
		if (EmpiresCommanderEconomy::ShouldSkipFarEngineerAssignWhenDeferringForVf(
				selfBuild && deferSelfBuildForVf,
				(CBotGlobals::entityOrigin(building) - vehicleOrigin).Length(),
				chosen->distanceFrom(building), kCommanderBuildHelperRange))
			continue;
		// Do not dispatch a cross-map repair walk (> 2900 HU) for an already-finished refinery;
		// nearby lane engineers repair it naturally while unfinished refineries stay governed by R1.
		if (info.type == Refinery && !info.underConstruction && chosen->distanceFrom(building) > 2900.0f)
		{
			tries->next = now + 15.0f;
			continue;
		}
		// Someone already builds it on site: a walk longer than the remaining build time adds nothing
		// (Canyon 210205: barracks #434 sent engineers 16544 / 21018 / 3722 HU away at 50, 230, 233 of 250 HP).
		// TODO 40 (playtest 142912): count only +use helpers actually in reach and making recent HP progress,
		// use conservative rate, and always dispatch at least one real Engineer for Barracks / VF under 80 % HP.
		if (rcbot_empires_build_assign_eta.GetBool())
		{
			const float gameNow = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
			int activeOnSite = 0;
			for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
			{
				CBot* bot = CBots::getBot(slot);
				if (bot != nullptr && bot->inUse() && bot->isAlive() && bot->getEdict() != nullptr &&
					static_cast<CBotEmpires*>(bot)->isEmpiresUseBuildingActive(info.entity, gameNow))
					++activeOnSite;
			}
			const bool isCoreSpawnOrVf = (info.type == Barracks || info.type == VehicleFactory);
			const float walk = chosen->distanceFrom(building) * 1.3f / 200.0f;
			float remaining = 0.0f;
			if (ShouldDeferBuildForUseHelpers(isCoreSpawnOrVf, builders, info.health, info.maxHealth,
				activeOnSite, walk, &remaining))
			{
				tries->next = now + 10.0f;
				RCBOT_DIAG("[RCBOT2] commander-econ defer building=%d class=%s reason=on-site-faster helpers=%d remaining_s=%.0f walk_s=%.0f engineer_userid=%d\n",
					info.entity, building->GetClassName(), activeOnSite, remaining, walk, engine->GetPlayerUserId(chosen->getEdict()));
				continue;
			}
		}
		++tries->tries;
		tries->next = now + 10.0f;
		const EmpiresPriority::Job job = chosen->empiresEngineerJob();
		const bool assigned = chosen->requestEmpiresBuildAssignment(building, tier);
		if (assigned)
			tries->lastUserId = engine->GetPlayerUserId(chosen->getEdict());
		const EmpiresSquadDoctrine::EngineerDoctrineProfile chosenDoc =
			engineerDoctrineFor(chosen, candCount, protectBuild);
		RCBOT_DIAG("[RCBOT2] commander-econ assign building=%d class=%s health=%d/%d engineer_userid=%d requested=%d try=%d tier=%s job=%s builder=%d/%d dist=%.0f wished=%d erole=%s\n",
			info.entity, building->GetClassName(), info.health, info.maxHealth,
			engine->GetPlayerUserId(chosen->getEdict()), assigned ? 1 : 0, tries->tries, EmpiresPriority::TierName(tier),
			EmpiresPriority::TierName(job.tier), builders + 1, maxBuilders, chosen->distanceFrom(building), isWished(info.entity) ? 1 : 0,
			EmpiresSquadDoctrine::EngineerRoleName(chosenDoc.role));
		if (assigned)
			freeEngineers.erase(std::remove(freeEngineers.begin(), freeEngineers.end(), chosen), freeEngineers.end());
		break; // one assignment per tick
	}

	// --- Commander Engineer: MG turret at an own refinery in the base zone (user 2026-11-12, TODO 52). ---
	// Only when no other living field engineer exists on the team AND core base buildings
	// (Barracks, Radar, unlocked VehicleFactory) are already placed, so the commander never
	// abandons the CV at t=0 for an optional turret and delays VF placement.
	if (CanCommanderSelfBuildRefineryTurret(selfBuild, rcbot_empires_engineer_turrets.GetBool(),
			unfinished, livingEngineers, researchUnlocked, rcbot_empires_vehicles.GetBool(),
			inventory.count[Barracks], inventory.count[Radar], inventory.count[VehicleFactory]) &&
		now >= state.nextTurretCheck)
	{
		state.nextTurretCheck = now + 5.0f;
		int built = -1, allotted = -1;
		const bool limit = readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsBuilt", built) &&
			readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsAllotted", allotted) && allotted >= 0 &&
			built >= allotted;
		std::vector<Vector> turrets;
		for (int i : allBuildings)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			const char* cls = e != nullptr ? e->GetClassName() : nullptr;
			if (cls != nullptr && std::strstr(cls, "turret") != nullptr)
				turrets.push_back(CBotGlobals::entityOrigin(e));
		}
		for (const BuildingInfo& info : buildings)
		{
			if (limit || info.type != Refinery || info.health < info.maxHealth)
				continue;
			edict_t* refinery = engine->PEntityOfEntIndex(info.entity);
			const Vector at = CBotGlobals::entityOrigin(refinery);
			bool covered = false;
			for (const Vector& t : turrets)
				covered = covered || (t - at).Length2D() < 830.0f; // turret code: 500 from the spot 330 out
			bool enemyNear = false;
			for (int i = 1; i <= gpGlobals->maxClients && !enemyNear; ++i)
			{
				edict_t* player = engine->PEntityOfEntIndex(i);
				const int playerTeam = player != nullptr && !player->IsFree() ? CClassInterface::getTeam(player) : 0;
				enemyNear = (playerTeam == 2 || playerTeam == 3) && playerTeam != team &&
					CBotGlobals::entityIsAlive(player) && EnemyKnownNear(team, player, at, kCommanderBuildEnemyRange, false);
			}
			if (covered || enemyNear || (at - home).Length() >= zone)
				continue;
			CommanderEconomyState::AssignTry* tries = nullptr;
			for (auto& entry : state.assignTries)
				if (entry.entity == info.entity)
					tries = &entry;
			if (tries == nullptr)
			{
				state.assignTries.push_back({info.entity, 0, 0.0f});
				tries = &state.assignTries.back();
			}
			if (tries->tries >= kMaxAssignTries || now < tries->next)
				continue;
			const float cvDistance = (at - vehicleOrigin).Length();
			bool drive = cvDistance > rcbot_empires_commander_drive_from.GetFloat();
			Vector back = vehicleOrigin - at;
			back.z = 0.0f;
			back = back.Length() > 1.0f ? back / back.Length() : Vector(1, 0, 0);
			Vector goal;
			if (drive && !CommanderDriveGoal(at, back, cvDistance, goal))
			{
				if (cvDistance > kCommanderWalkRange)
					continue;
				drive = false;
			}
			++tries->tries;
			tries->next = now + 30.0f;
			m_commanderBuild.stage = drive ? 3 : 1;
			m_commanderBuild.target = refinery;
			m_commanderBuild.buildTurret = true;
			m_commanderBuild.hunt = false;
			m_commanderBuild.deadline = now + 10.0f;
			if (drive)
				m_commanderBuild.driveGoal = goal;
			RCBOT_DIAG("[RCBOT2] commander-build stage=%s userid=%d refinery=%d turret=1 cv_distance=%.0f home_distance=%.0f "
				"zone=%.0f try=%d\n", drive ? "drive" : "exit", engine->GetPlayerUserId(m_pEdict), info.entity,
				cvDistance, (at - home).Length(), zone, tries->tries);
			return;
		}
	}

	if (!haveResources)
		return;

	// --- Orders to the team's bots (TODO 5.4). ---
	tickCommanderOrders(team, now, home);

	// --- Result of the last emp_build. ---
	if (state.verifyPending)
	{
		EmpiresTeamEconomy::KeepReserve(EmpiresTeamEconomy::Team(team), gpGlobals->curtime);
		if (now < state.verifyAt)
			return;
		state.verifyPending = false;
		int created = -1;
		for (const BuildingInfo& info : buildings)
			if (info.type == state.verifyType &&
				std::find(state.verifyBefore.begin(), state.verifyBefore.end(), info.entity) == state.verifyBefore.end())
				created = info.entity;
		if (created > 0)
		{
			state.failures[state.verifyType] = 0;
			state.verifyHasPos = false;
			edict_t* createdEdict = engine->PEntityOfEntIndex(created);
			const Vector at = CBotGlobals::entityOrigin(createdEdict);
			ICollideable* box = createdEdict != nullptr ? createdEdict->GetCollideable() : nullptr;
			const Vector mins = box != nullptr ? box->OBBMins() : Vector(0, 0, 0);
			const Vector maxs = box != nullptr ? box->OBBMaxs() : Vector(0, 0, 0);
			RCBOT_DIAG("[RCBOT2] commander-econ result=CREATED type=%d entity=%d class=%s pos=(%.0f %.0f %.0f) obb=(%.0f %.0f)-(%.0f %.0f) resources=%.0f->%.0f\n",
				state.verifyType, created, createdEdict != nullptr ? createdEdict->GetClassName() : "?", at.x, at.y, at.z,
				mins.x, mins.y, maxs.x, maxs.y, state.verifyResources, resources);
		}
		else
		{
			const int failures = ++state.failures[state.verifyType];
			state.blockedUntil[state.verifyType] = now + BackoffSeconds(failures);
			if (state.verifyType == Refinery && state.verifyResIndex >= 0)
				state.refineryPointBlocked.push_back({state.verifyResIndex, now + kPointBlockSeconds});
			else if (state.verifyHasPos)
			{
				state.rejectedSpots.Record(state.verifyType, team, state.verifyPos.x, state.verifyPos.y, state.verifyPos.z, now);
				if (state.verifyType == VehicleFactory && state.siteValid &&
					(state.site - state.verifyPos).Length2D() < 400.0f)
				{
					state.siteExcluded.push_back(state.site);
					state.siteValid = false;
				}
			}
			state.verifyHasPos = false;
			RCBOT_DIAG("[RCBOT2] commander-econ result=REJECTED type=%d res_index=%d failures=%d retry_in=%.0fs rejected_spots=%zu resources=%.0f->%.0f\n",
				state.verifyType, state.verifyResIndex, failures, BackoffSeconds(failures), state.rejectedSpots.Size(), state.verifyResources, resources);
		}
		return;
	}

	// --- Building request from team chat: goes before the own plan. ---
	for (EmpiresBuildRequest::Request expired; wishes.PopExpired(now, expired);)
		if (!expired.told)
			EmpiresBuildRequestReply(m_pEdict, expired, "expired", "not possible right now");
	EmpiresBuildRequest::Request wish;
	bool wished = !state.wishVerify && state.wishWallVerifyAt <= 0.0f && unfinished < kWishMaxUnfinished && wishes.Next(now, wish);
	const Vector wishAt(wish.at[0], wish.at[1], wish.at[2]);
	BuildType wishType = Refinery;
	const auto refuseWish = [&](const char* result, const char* text)
	{
		EmpiresBuildRequestReply(m_pEdict, wish, result, text);
		wishes.Remove(wish.userId);
		wished = false;
	};
	if (wished)
	{
		float cost = 0.0f;
		switch (wish.kind)
		{
		case EmpiresBuildRequest::Kind::Barracks: wishType = Barracks; break;
		case EmpiresBuildRequest::Kind::Armory: wishType = Armory; break;
		case EmpiresBuildRequest::Kind::VehicleFactory: wishType = VehicleFactory; break;
		case EmpiresBuildRequest::Kind::RepairPad: wishType = Repair; break;
		case EmpiresBuildRequest::Kind::Radar: wishType = Radar; break;
		case EmpiresBuildRequest::Kind::Turret:
		{
			// Missiles against vehicles the team knows of or beside an own MG turret, else the MG.
			wishType = MgTurret;
			for (const BuildingInfo& info : buildings)
				if (info.type == MgTurret &&
					(CBotGlobals::entityOrigin(engine->PEntityOfEntIndex(info.entity)) - wishAt).Length2D() < 900.0f)
					wishType = MlTurret;
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && wishType == MgTurret; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				int eTeam = -1;
				Vector at;
				if (IsClassPrefix(e, "emp_vehicle") && readEmpiresIntProperty(e, "m_iTeamNum", eTeam) && eTeam == (team == 2 ? 3 : 2) &&
					EmpiresVehicleAlive(this, e) && EnemyKnownAt(team, e, at) && (at - wishAt).Length2D() < 4000.0f)
					wishType = MlTurret;
			}
			break;
		}
		case EmpiresBuildRequest::Kind::Wall: cost = 45.0f; break; // three pieces
		default: break;
		}
		const bool wall = wish.kind == EmpiresBuildRequest::Kind::Wall;
		if (!wall)
			cost = kCost[wishType];
		char text[96];
		if (wishType == VehicleFactory && !researchUnlocked)
			refuseWish("not-researched", "not researched yet");
		else if (wishType == Radar && inventory.count[Radar] > 0)
			refuseWish("exists", "we already have one");
		else if (resources < cost)
		{
			snprintf(text, sizeof(text), "not enough resources (%.0f of %.0f)", resources, cost);
			refuseWish("money", text);
		}
		else if (wall)
		{
			float yaw = 0.0f;
			const char* source = "none";
			if (!FrontYaw(wishAt, team, yaw, source))
				yaw = RAD2DEG(std::atan2(wishAt.y - home.y, wishAt.x - home.x)); // away from the own base
			// Straight across the front first, then turned by 45 degrees to either side.
			yaw += wish.tries == 1 ? 45.0f : wish.tries >= 2 ? -45.0f : 0.0f;
			float a[2], b[2];
			EmpiresBuildRequest::WallLine(wishAt.x, wishAt.y, std::cos(DEG2RAD(yaw)), std::sin(DEG2RAD(yaw)), a, b);
			char command[192];
			snprintf(command, sizeof(command), "emp_build 7 %.1f %.1f %.1f %.1f %.1f %.1f\n", double(a[0]), double(a[1]),
				double(GroundAt(a[0], a[1], wishAt.z)), double(b[0]), double(b[1]), double(GroundAt(b[0], b[1], wishAt.z)));
			state.wish = wish;
			state.wishWallsBefore = CountWalls(wishAt);
			state.wishWallVerifyAt = now + kVerifyDelay;
			RCBOT_DIAG("[RCBOT2] build-request submit kind=Wall try=%d yaw=%.0f source=%s cmd=%s", wish.tries, yaw, source, command);
			helpers->ClientCommand(m_pEdict, command);
			return;
		}
	}

	if (unfinished >= MaxUnfinished(livingEngineers) && !wished)
	{
		// Waiting for Engineers to finish: the next building is still planned (run p49931: the
		// reserve expired here and a tank was bought from the radar's money).
		EmpiresTeamEconomy::KeepReserve(EmpiresTeamEconomy::Team(team), gpGlobals->curtime);
		return;
	}

	// --- Refinery sites: enabled resource points the game would accept. ---
	struct Site { int resIndex; Vector origin; float distance; float income; bool enemySide; };
	const Vector siteEnemyCv = EnemyCommanderOrigin(vehicleOrigin, team);
	const bool siteEnemyKnown = (siteEnemyCv - vehicleOrigin).Length2D() > 100.0f;
	std::vector<Site> escortSites;
	std::vector<Site> refinerySites;
	Site wishSite{-1, Vector(0, 0, 0), 0.0f, 0.0f, false}; // free point nearest to the asking player
	float wishSiteDistance = 4000.0f; // CanBuildAt: a living teammate within 4000
	bool wishSiteBlocked = false;
	std::vector<Vector> friends;
	std::vector<Vector> engineersOnFoot;
	int teamFieldEngineers = 0;
	bool escortStillWalking = false;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* player = engine->PEntityOfEntIndex(i);
		if (player == nullptr || player == m_pEdict || player->IsFree() ||
			CClassInterface::getTeam(player) != team)
			continue;
		CBot* botPtr = CBots::getBotPointer(player);
		CBotEmpires* empBot = botPtr != nullptr ? static_cast<CBotEmpires*>(botPtr) : nullptr;
		int classId = -1;
		bool classDes = false, classDesKnown = false;
		const char* classProp = nullptr;
		const bool isEng = empBot != nullptr ? empBot->isEmpiresEngineerClass() :
			(readEmpiresClass(player, classId, classDes, classDesKnown, classProp) && classId == EMP_CLASS_ENGINEER);
		if (isEng)
			++teamFieldEngineers;
		if (!CBotGlobals::entityIsAlive(player))
			continue;
		const Vector at = CBotGlobals::entityOrigin(player);
		friends.push_back(at);
		if (EmpiresVehiclePlayerVehicle(this, player) < 0 && isEng)
		{
			// Only count actually free, assignable bot engineers on foot when classifying distant refinery
			// sites so an engineer actively welding a forward barracks (m_buildAssign.stage > 0) or
			// deploying/reviving never triggers a premature distant refinery drop assigned > 3000 HU away.
			if (empBot != nullptr && IsEngineerReadyForDistantRefinery(
				true, EmpiresIsEngibot(player), empBot->empiresVehicleOwnsBot(),
				empBot->hasActiveHumanCommanderOrder(), empBot->m_buildAssign.stage,
				empBot->empiresDeployBusy(), empBot->m_revive.target != 0,
				empBot->m_ammoCrate.stage != 0, empBot->m_turretBuild.armed || empBot->m_turretBuild.building != 0,
				EmpiresPriority::Preempts(EmpiresPriority::TIER_CORE, empBot->empiresEngineerJob())))
			{
				engineersOnFoot.push_back(at);
			}
			if (state.escortEngineerUserId > 0 && engine->GetPlayerUserId(player) == state.escortEngineerUserId &&
				(empBot == nullptr || (empBot->m_buildAssign.stage == 0 && empBot->m_commanderMove.testActive)))
				escortStillWalking = true;
		}
	}
	const bool expectFieldEngineers = teamFieldEngineers > 0 || rcbot_empires_engineer_quota.GetInt() != 0;
	if (now < state.escortUntil && state.escortEngineerUserId > 0 && !escortStillWalking)
	{
		// Escort died or was pulled to another build assignment: free the cooldown early.
		state.escortUntil = 0.0f;
		state.escortEngineerUserId = -1;
		state.escortResIndex = -1;
	}
	const bool waitEngineer = rcbot_empires_commander_refinery_wait_engineer.GetBool();
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!IsResourcePoint(e))
			continue;
		// Portable DT_ResourcePoint SendProps: m_bEnabled (+0x4a8), m_flResSecond (+0x4ac), m_iResIndex (+0x4b0).
		const unsigned char* enabledPtr = static_cast<const unsigned char*>(EmpiresFindEntityPropPtr(e, "m_bEnabled", 0x4a8u));
		const int* resIndexPtr = static_cast<const int*>(EmpiresFindEntityPropPtr(e, "m_iResIndex", 0x4b0u));
		const float* incomePtr = static_cast<const float*>(EmpiresFindEntityPropPtr(e, "m_flResSecond", 0x4acu));
		if (enabledPtr == nullptr || *enabledPtr == 0 || resIndexPtr == nullptr || incomePtr == nullptr)
			continue;
		const int resIndex = *resIndexPtr;
		bool blocked = false;
		for (const auto& entry : state.refineryPointBlocked)
			blocked = blocked || (entry.first == resIndex && entry.second > now);
		if (blocked)
			continue;
		const Vector origin = CBotGlobals::entityOrigin(e);
		const float vehicleDistance = (origin - vehicleOrigin).Length();
		float nearestFriend = 1.0e9f;
		for (const Vector& friendOrigin : friends)
			nearestFriend = (std::min)(nearestFriend, (origin - friendOrigin).Length());
		float nearestEngineer = 1.0e9f;
		for (const Vector& engOrigin : engineersOnFoot)
			nearestEngineer = (std::min)(nearestEngineer, (origin - engOrigin).Length());
		// CRefinery::CalculateResourceOutput multiplies this point's ResourcesSecond.
		const float income = *incomePtr;
		if (!std::isfinite(income) || income <= 0.0f)
			continue;
		const bool enemySide = siteEnemyKnown && (origin - siteEnemyCv).Length2D() < vehicleDistance;
		const Site site{resIndex, origin, vehicleDistance, income, enemySide};
		if (wished && wishType == Refinery && (origin - wishAt).Length() < wishSiteDistance)
		{
			wishSite = site;
			wishSiteDistance = (origin - wishAt).Length();
			wishSiteBlocked = nearestFriend < kHullClearance || vehicleDistance < kHullClearance;
		}
		const RefinerySiteStatus status = ClassifyRefinerySite(waitEngineer, vehicleDistance,
			nearestFriend, nearestEngineer, livingEngineers, kNearVehicleRange, kHullClearance,
			kRefineryEngineerReadyDist, expectFieldEngineers);
		if (status == RefinerySiteStatus::OutOfReach || status == RefinerySiteStatus::NeedsEngineer)
			escortSites.push_back(site);
		else if (status == RefinerySiteStatus::Ready)
			refinerySites.push_back(site);
	}
	std::stable_sort(refinerySites.begin(), refinerySites.end(), [](const Site& a, const Site& b) {
		return RefineryScore(a.income, a.distance, a.enemySide) > RefineryScore(b.income, b.distance, b.enemySide);
	});

	if (wished && wishType == Refinery)
	{
		if (wishSite.resIndex < 0)
			refuseWish("no-point", "no free resource point near you");
		else if (wishSiteBlocked)
		{
			if (!wish.told)
				EmpiresBuildRequestReply(m_pEdict, wish, "blocked", "step back from the resource point");
			wishes.Postpone(wish.userId, now, true);
			wished = false;
		}
		else
			refinerySites.insert(refinerySites.begin(), wishSite);
	}

	// TODO 25 lane build-out (user 29.11.): with squad lanes active, each lane's own engineer walks to the free
	// resource point of that lane nearest the own CV, so refineries go up along every lane at once instead of
	// one escort from the base at a time.
	const EmpiresTeamDirector::Board* laneBoard = rcbot_empires_commander_lane_build.GetBool() ?
		EmpiresTeamDirectorBoard(team) : nullptr;
	const bool laneMode = laneBoard != nullptr && laneBoard->flanks && siteEnemyKnown;
	auto laneOf = [&](const Vector& p)
	{
		const float h[3] = { vehicleOrigin.x, vehicleOrigin.y, vehicleOrigin.z };
		const float en[3] = { siteEnemyCv.x, siteEnemyCv.y, siteEnemyCv.z };
		const float q[3] = { p.x, p.y, p.z };
		return laneBoard != nullptr
			? EmpiresTeamDirector::FlankSideOfWithBounds(h, en, q, laneBoard->laneBounds)
			: EmpiresTeamDirector::FlankSideOf(h, en, q);
	};
	auto botLane = [&](CBotEmpires* bot)
	{
		const int c = bot != nullptr ? engine->IndexOfEdict(bot->getEdict()) : 0;
		return laneBoard != nullptr && c > 0 && c < EmpiresTeamDirector::kMaxClients ? laneBoard->flank[c] : 0;
	};
	auto axisFraction = [&](const Vector& p)
	{
		return AxisFraction(vehicleOrigin.x, vehicleOrigin.y, siteEnemyCv.x, siteEnemyCv.y, p.x, p.y);
	};
	auto laneEngineerWalking = [&](int lane)
	{
		const int uid = state.laneEscortUserId[lane];
		if (uid <= 0)
			return false;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || engine->GetPlayerUserId(player) != uid)
				continue;
			if (!CBotGlobals::entityIsAlive(player))
				return false;
			CBot* botPtr = CBots::getBotPointer(player);
			CBotEmpires* empBot = botPtr != nullptr ? static_cast<CBotEmpires*>(botPtr) : nullptr;
			return empBot != nullptr && empBot->m_buildAssign.stage == 0 && empBot->m_commanderMove.testActive;
		}
		return false;
	};
	bool laneEscorted = false;
	auto engineerAvailableForEscort = [](const CBotEmpires* engineer)
	{
		return engineer != nullptr && IsEngineerAvailableForEscort(
			engineer->empiresDeployBusy(),
			engineer->m_revive.target != 0,
			engineer->m_heal.target != 0 || engineer->m_heal.attacking,
			engineer->m_ammoCrate.stage != 0,
			engineer->m_hurtCover.coverScheduleActive,
			engineer->m_skirmish.active || engineer->m_skirmish.phase != 0,
			engineer->empiresVehicleOwnsBot());
	};
	if (laneMode && inventory.count[Refinery] < 6)
	{
		bool laneHasOuterRef[4] = {};
		for (const BuildingInfo& info : buildings)
		{
			if (info.type != Refinery)
				continue;
			edict_t* b = engine->PEntityOfEntIndex(info.entity);
			if (b == nullptr || b->IsFree())
				continue;
			const Vector pos = CBotGlobals::entityOrigin(b);
			const int l = laneOf(pos);
			if (l >= EmpiresTeamDirector::FLANK_A && l <= EmpiresTeamDirector::FLANK_C &&
				IsOuterLaneRefinery(axisFraction(pos), (pos - vehicleOrigin).Length()))
				laneHasOuterRef[l] = true;
		}
		// Dispatch unrefined outer lanes first (pass 0), then already-refined lanes (pass 1).
		for (int pass = 0; pass < 2; ++pass)
		{
			for (int lane = EmpiresTeamDirector::FLANK_A; lane <= EmpiresTeamDirector::FLANK_C; ++lane)
			{
				if ((pass == 0 && laneHasOuterRef[lane]) || (pass == 1 && !laneHasOuterRef[lane]))
					continue;
				if (now < state.laneEscortUntil[lane] && laneEngineerWalking(lane))
				{
					laneEscorted = true;
					continue;
				}
				// TODO 73 (Wave 2): Record interrupted lane-escort for engineer rotation & site backoff
				// when the escort stopped before the resource point became ready.
				if (now < state.laneEscortUntil[lane] && state.laneEscortUserId[lane] > 0 &&
					state.laneEscortRes[lane] >= 0)
				{
					bool stillEscortSite = false;
					for (const Site& s : escortSites)
						if (s.resIndex == state.laneEscortRes[lane])
						{
							stillEscortSite = true;
							break;
						}
					if (stillEscortSite)
					{
						const bool siteCooled = state.laneEscortRotation.RecordInterrupt(
							state.laneEscortUserId[lane], state.laneEscortRes[lane], now);
						RCBOT_DIAG("[RCBOT2] commander-econ lane-escort-interrupt team=%d lane=%d engineer_userid=%d res_index=%d site_cooldown=%d\n",
							team, lane, state.laneEscortUserId[lane], state.laneEscortRes[lane], siteCooled ? 1 : 0);
					}
				}
				state.laneEscortUntil[lane] = 0.0f;
				state.laneEscortUserId[lane] = -1;
				state.laneEscortRes[lane] = -1;
				const Site* bestSite = nullptr;
				CBotEmpires* bestEngineer = nullptr;
				bool coalesced = false;
				for (const Site& site : escortSites)
				{
					if (site.enemySide || laneOf(site.origin) != lane || site.resIndex == state.escortResIndex)
						continue;
					if (state.laneEscortRotation.IsSiteOnCooldown(site.resIndex, now))
						continue;
					bool taken = false;
					for (int other = EmpiresTeamDirector::FLANK_A; other <= EmpiresTeamDirector::FLANK_C; ++other)
						taken = taken || (other != lane && state.laneEscortRes[other] == site.resIndex);
					if (taken || (bestSite != nullptr && site.distance >= bestSite->distance))
						continue;
					// Target coalescing: if a living engineer is already walking a synthetic escort to this
					// site (<= 900 HU of site), adopt that escort without re-issuing or duplicating moves.
					CBotEmpires* coalescedEng = nullptr;
					for (CBotEmpires* eng : engineers)
					{
						if (eng == nullptr || eng->m_buildAssign.stage != 0 || !eng->m_commanderMove.testActive)
							continue;
						const bool walkingNear = (eng->m_commanderMove.testTarget - site.origin).Length2D() <=
							kLaneEscortCoalesceGoalDist;
						if (ShouldCoalesceLaneEscort(-1.0f, walkingNear))
						{
							coalescedEng = eng;
							break;
						}
					}
					if (coalescedEng != nullptr)
					{
						state.laneEscortUntil[lane] = now + kEscortSeconds;
						state.laneEscortRes[lane] = site.resIndex;
						state.laneEscortUserId[lane] = engine->GetPlayerUserId(coalescedEng->getEdict());
						laneEscorted = true;
						coalesced = true;
						freeEngineers.erase(std::remove(freeEngineers.begin(), freeEngineers.end(), coalescedEng), freeEngineers.end());
						break;
					}
					CBotEmpires* engineerForSite = nullptr;
					float engineerDist = 1.0e9f;
					// Prefer available non-cooldown engineers assigned to this lane; if none (e.g. lane
					// engineer interrupted/on rotation cooldown or unrefined lane), rotate to another free
					// engineer not bound to an unrefined lane.
					for (int engPass = 0; engPass < 2 && engineerForSite == nullptr; ++engPass)
					{
						for (CBotEmpires* engineer : freeEngineers)
						{
							if (!engineerAvailableForEscort(engineer))
								continue;
							const int engUid = engine->GetPlayerUserId(engineer->getEdict());
							if (engUid == state.escortEngineerUserId ||
								state.laneEscortRotation.IsEngineerOnCooldown(engUid, site.resIndex, now))
								continue;
							bool escortingOtherLane = false;
							for (int other = EmpiresTeamDirector::FLANK_A; other <= EmpiresTeamDirector::FLANK_C; ++other)
								escortingOtherLane = escortingOtherLane ||
									(other != lane && state.laneEscortUserId[other] == engUid);
							if (escortingOtherLane)
								continue;
							const int eLane = botLane(engineer);
							if (engPass == 0 && eLane != lane)
								continue;
							if (engPass == 1 && eLane >= EmpiresTeamDirector::FLANK_A && eLane <= EmpiresTeamDirector::FLANK_C &&
								!laneHasOuterRef[eLane])
								continue;
							const float d = engineerWeightedDist(engineer, engineer->distanceFrom(site.origin),
								static_cast<int>(freeEngineers.size()), inventory.count[Refinery] < 1);
							if (d < engineerDist)
							{
								engineerDist = d;
								engineerForSite = engineer;
							}
						}
					}
					if (engineerForSite == nullptr)
						continue;
					bestSite = &site;
					bestEngineer = engineerForSite;
				}
				if (coalesced || bestSite == nullptr || bestEngineer == nullptr)
					continue;
				const Vector goal = EscortStandoffGoal(bestEngineer, bestSite->origin);
				if (!bestEngineer->requestEmpiresCommanderMoveTest(goal))
					continue;
				state.laneEscortUntil[lane] = now + kEscortSeconds;
				state.laneEscortRes[lane] = bestSite->resIndex;
				state.laneEscortUserId[lane] = engine->GetPlayerUserId(bestEngineer->getEdict());
				laneEscorted = true;
				freeEngineers.erase(std::remove(freeEngineers.begin(), freeEngineers.end(), bestEngineer), freeEngineers.end());
				RCBOT_DIAG("[RCBOT2] commander-econ lane-escort team=%d lane=%d engineer_userid=%d res_index=%d point=(%.0f %.0f %.0f) cv_distance=%.0f fraction=%.2f\n",
					team, lane, state.laneEscortUserId[lane], bestSite->resIndex, bestSite->origin.x, bestSite->origin.y,
					bestSite->origin.z, bestSite->distance, axisFraction(bestSite->origin));
			}
		}
	}

	// To bring a distant site into build range, also charge the Engineer's walk.
	if (refinerySites.empty() && inventory.count[Refinery] < 4 && now >= state.escortUntil && !laneEscorted)
	{
		const Site* best = nullptr;
		CBotEmpires* escort = nullptr;
		float bestScore = 0.0f;
		for (const Site& site : escortSites)
		{
			if (state.laneEscortRotation.IsSiteOnCooldown(site.resIndex, now))
				continue;
			for (CBotEmpires* engineer : freeEngineers)
			{
				// Not off a wall click, revive, heal, hurt-cover, skirmish, or active vehicle.
				if (!engineerAvailableForEscort(engineer))
					continue;
				if (state.laneEscortRotation.IsEngineerOnCooldown(
					engine->GetPlayerUserId(engineer->getEdict()), site.resIndex, now))
					continue;
				const float engDist = engineerWeightedDist(engineer, engineer->distanceFrom(site.origin),
					static_cast<int>(freeEngineers.size()), inventory.count[Refinery] < 2);
				const float score = RefineryScore(site.income, engDist + site.distance, site.enemySide);
				if (score > bestScore)
				{
					bestScore = score;
					best = &site;
					escort = engineer;
				}
			}
		}
		const Vector escortGoal = best != nullptr && escort != nullptr ? EscortStandoffGoal(escort, best->origin) :
			(best != nullptr ? best->origin : Vector(0, 0, 0));
		if (best != nullptr && escort != nullptr && escort->requestEmpiresCommanderMoveTest(escortGoal))
		{
			state.escortUntil = now + (rcbot_empires_commander_refinery_first.GetBool() && inventory.count[Refinery] < 2 ?
				kEscortSecondsRefineryShort : kEscortSeconds);
			state.escortEngineerUserId = engine->GetPlayerUserId(escort->getEdict());
			state.escortResIndex = best->resIndex;
			RCBOT_DIAG("[RCBOT2] commander-econ escort engineer_userid=%d res_index=%d point=(%.0f %.0f %.0f) goal=(%.0f %.0f %.0f) standoff=%.0f distance=%.0f cv_distance=%.0f candidates=%zu\n",
				state.escortEngineerUserId, best->resIndex, best->origin.x, best->origin.y,
				best->origin.z, escortGoal.x, escortGoal.y, escortGoal.z, (escortGoal - best->origin).Length2D(),
				escort->distanceFrom(best->origin), best->distance, escortSites.size());
		}
	}

	for (int type = 0; type < TypeCount; ++type)
		inventory.siteAvailable[type] = now >= state.blockedUntil[type];
	if (refinerySites.empty())
		inventory.siteAvailable[Refinery] = false;

	if (!researchUnlocked)
		inventory.siteAvailable[VehicleFactory] = false;

	BuildType type = Refinery;
	// TODO 25 / Wave 1: while Refinery 1 and 2 are not yet placed (and free resource points exist
	// with a ready site or at least one field engineer able to escort), hold opening funds for them
	// and do not spend ahead on Radar.
	const bool wantRefineryReserve = ShouldReserveForOpeningRefinery(
		rcbot_empires_commander_refinery_reserve.GetBool(),
		gpGlobals != nullptr ? gpGlobals->curtime : 300.0f,
		!refinerySites.empty(), !escortSites.empty(), teamFieldEngineers);
	Decision decision = NextBuild(inventory, resources, type, rcbot_empires_commander_first.GetInt(),
		rcbot_empires_commander_refinery_first.GetBool(), wantRefineryReserve);
	// Forward barracks after the factory (user 2026-11-20): when no spot beside the empty factory site was
	// free (Palmbay NF plateau: both barracks spots lay in the factory box), build it next to the placed
	// factory; the search then knows the factory box and keeps its exit lane free.
	bool forwardBarracks = false;
	Vector forwardCenter = vehicleOrigin;
	if (!wished && inventory.count[VehicleFactory] > 0 && resources >= kCost[Barracks] && now >= state.forwardBarracksRetryAt)
	{
		float nearestFactory = 1.0e9f;
		for (const BuildingInfo& info : buildings)
			if (info.type == VehicleFactory)
			{
				edict_t* f = engine->PEntityOfEntIndex(info.entity);
				if (f != nullptr && !f->IsFree() && (CBotGlobals::entityOrigin(f) - vehicleOrigin).Length2D() < nearestFactory)
				{
					nearestFactory = (CBotGlobals::entityOrigin(f) - vehicleOrigin).Length2D();
					forwardCenter = CBotGlobals::entityOrigin(f);
				}
			}
		float nearestBarracks = 1.0e9f;
		for (const BuildingInfo& info : buildings)
			if (info.type == Barracks)
			{
				edict_t* b = engine->PEntityOfEntIndex(info.entity);
				if (b != nullptr && !b->IsFree())
					nearestBarracks = (std::min)(nearestBarracks, (CBotGlobals::entityOrigin(b) - forwardCenter).Length2D());
			}
		if (nearestFactory < 3500.0f && nearestBarracks > kForwardBarracksDistance)
		{
			state.forwardBarracksRetryAt = now + 60.0f;
			type = Barracks;
			decision = Decision::Build;
			forwardBarracks = true;
			RCBOT_DIAG("[RCBOT2] commander-econ forward-barracks-after team=%d factory=(%.0f %.0f %.0f) nearest_barracks=%.0f\n",
				team, forwardCenter.x, forwardCenter.y, forwardCenter.z, nearestBarracks);
		}
	}
	// General forward barracks near the front (TODO 5.23): once the core base is up, drop a second
	// barracks near an on-foot teammate (preferring an Engineer) who is far from every own barracks
	// and has no nearby enemy, so infantry spawn near the front (TODO 5.24).
	if (!wished && !forwardBarracks && !laneMode && inventory.count[VehicleFactory] > 0 && inventory.count[Barracks] < 2 &&
		now >= state.forwardBarracksRetryAt)
	{
		const Vector enemyCv = EnemyCommanderOrigin(vehicleOrigin, team);
		const bool haveEnemyCv = (enemyCv - vehicleOrigin).Length2D() > 100.0f;
		const Vector mapMid = haveEnemyCv ? (vehicleOrigin + enemyCv) * 0.5f : vehicleOrigin;
		edict_t* bestPlayer = nullptr;
		Vector bestPos(0.0f, 0.0f, 0.0f);
		float bestNearestBarracks = 0.0f;
		float bestMidDist = 1.0e9f;
		bool bestIsEng = false;
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			if (player == nullptr || player->IsFree() || player == m_pEdict ||
				CClassInterface::getTeam(player) != team || !CBotGlobals::entityIsAlive(player))
				continue;
			if (EmpiresVehiclePlayerVehicle(this, player) >= 0)
				continue;
			const Vector at = CBotGlobals::entityOrigin(player);
			if (haveEnemyCv && (at - enemyCv).Length2D() < 2500.0f)
				continue;
			// Own half only: run 20261121-133146 placed NF barracks 570 at y=+6674 next to a pushed-on
			// teammate (BE base y=+13000); enemy vehicles shot the builder and it never finished.
			if (haveEnemyCv && (at - enemyCv).Length2D() < (at - vehicleOrigin).Length2D())
				continue;
			float nearestBarracks = 1.0e9f;
			for (const BuildingInfo& info : buildings)
				if (info.type == Barracks)
				{
					edict_t* b = engine->PEntityOfEntIndex(info.entity);
					if (b != nullptr && !b->IsFree())
						nearestBarracks = (std::min)(nearestBarracks, (CBotGlobals::entityOrigin(b) - at).Length2D());
				}
			if (nearestBarracks <= kForwardBarracksDistance)
				continue;
			bool enemyNear = false;
			for (int j = 1; j <= gpGlobals->maxClients; ++j)
			{
				edict_t* other = engine->PEntityOfEntIndex(j);
				if (other == nullptr || other->IsFree() || !CBotGlobals::entityIsAlive(other))
					continue;
				const int otherTeam = CClassInterface::getTeam(other);
				if ((otherTeam == 2 || otherTeam == 3) && otherTeam != team &&
					EnemyKnownNear(team, other, at, 1200.0f, true))
				{
					enemyNear = true;
					break;
				}
			}
			if (enemyNear)
				continue;
			CBot* botPtr = CBots::getBotPointer(player);
			const bool isEng = botPtr != nullptr && static_cast<CBotEmpires*>(botPtr)->isEmpiresEngineerClass();
			const float midDist = (at - mapMid).Length2D();
			if (bestPlayer == nullptr || (isEng && !bestIsEng) ||
				(isEng == bestIsEng && midDist < bestMidDist))
			{
				bestPlayer = player;
				bestPos = at;
				bestNearestBarracks = nearestBarracks;
				bestMidDist = midDist;
				bestIsEng = isEng;
			}
		}
		if (bestPlayer != nullptr)
		{
			type = Barracks;
			if (resources >= kCost[Barracks])
			{
				state.forwardBarracksRetryAt = now + 60.0f;
				decision = Decision::Build;
				forwardBarracks = true;
				forwardCenter = bestPos;
				RCBOT_DIAG("[RCBOT2] commander-econ forward-barracks-front team=%d uid=%d eng=%d pos=(%.0f %.0f %.0f) nearest_barracks=%.0f\n",
					team, engine->GetPlayerUserId(bestPlayer), bestIsEng ? 1 : 0,
					bestPos.x, bestPos.y, bestPos.z, bestNearestBarracks);
			}
			else
			{
				decision = Decision::Saving;
			}
		}
	}
	// TODO 25 / P1-b coupled per-lane buildout contract:
	// Each active outer lane is built as a pair: 1. secure outer lane refinery -> 2. prioritize
	// exactly ONE supporting forward barracks on that lane corridor (~35-55% axis, preferring
	// proximity to the lane's own refinery & assignable engineer) before secondary/duplicate builds,
	// while strictly protecting Home-Base Bootstrap (Ref 1/2, Radar 1, VF 1, Repair 1, first vehicle).
	if (!wished && !forwardBarracks && laneMode &&
		!(state.verifyPending && state.verifyType == Barracks) &&
		now >= state.laneBarracksScanAt)
	{
		state.laneBarracksScanAt = now + 2.5f;
		std::vector<Vector> ownBarracks;
		std::vector<Vector> ownRefineries;
		std::vector<Vector> ownOuterLaneRefs[4];
		for (const BuildingInfo& info : buildings)
		{
			edict_t* b = engine->PEntityOfEntIndex(info.entity);
			if (b == nullptr || b->IsFree())
				continue;
			const Vector pos = CBotGlobals::entityOrigin(b);
			if (info.type == Barracks)
				ownBarracks.push_back(pos);
			else if (info.type == Refinery)
			{
				ownRefineries.push_back(pos);
				const int rLane = laneOf(pos);
				if (rLane >= EmpiresTeamDirector::FLANK_A && rLane <= EmpiresTeamDirector::FLANK_C &&
					IsOuterLaneRefinery(axisFraction(pos), (pos - vehicleOrigin).Length()))
					ownOuterLaneRefs[rLane].push_back(pos);
			}
		}

		// Count living non-CV own vehicles (MATCH_FLOW M4/R3 first-vehicle rollout protection).
		int livingVehicles = 0;
		if (rcbot_empires_world_snapshot_cache.GetBool())
		{
			for (const EmpiresSnapshotVehicle& sv : GetEmpiresWorldSnapshot().vehicles)
				if (sv.team == team && !sv.isCV && sv.alive && !sv.isWreck)
					++livingVehicles;
		}
		else
		{
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* e = engine->PEntityOfEntIndex(i);
				if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
					std::strcmp(e->GetClassName(), "emp_vehicle") == 0 && CClassInterface::getTeam(e) == team)
					++livingVehicles;
			}
		}

		PerLaneBuildInput laneIn;
		laneIn.inventory = inventory;
		laneIn.resources = resources;
		laneIn.researchUnlocked = researchUnlocked;
		laneIn.livingVehicles = livingVehicles;
		laneIn.vfFirstProtection = rcbot_empires_lane_barracks_vf_first.GetBool();
		for (const Vector& b : ownBarracks)
			if (axisFraction(b) >= kLaneBarracksServedFraction)
				++laneIn.totalForwardBarracks;

		if (laneBoard->laneCount >= 2)
		{
			laneIn.activeLaneCount = laneBoard->laneCount;
			for (int l = 0; l < laneBoard->laneCount; ++l)
			{
				const int lane = laneBoard->lanes[l];
				if (lane >= EmpiresTeamDirector::FLANK_A && lane <= EmpiresTeamDirector::FLANK_C)
					laneIn.lanes[lane].active = true;
			}
		}
		else
		{
			for (int c = 1; c < EmpiresTeamDirector::kMaxClients; ++c)
			{
				const int lane = laneBoard->flank[c];
				if (lane >= EmpiresTeamDirector::FLANK_A && lane <= EmpiresTeamDirector::FLANK_C && !laneIn.lanes[lane].active)
				{
					laneIn.lanes[lane].active = true;
					++laneIn.activeLaneCount;
				}
			}
		}

		int laneBestRefSiteIdx[4] = { -1, -1, -1, -1 };
		edict_t* laneBestBarPlayer[4] = {};
		Vector laneBestBarPos[4];
		bool laneBestBarIsEng[4] = {};
		float laneBestBarRefDist[4] = { 1.0e9f, 1.0e9f, 1.0e9f, 1.0e9f };

		for (int lane = EmpiresTeamDirector::FLANK_A; lane <= EmpiresTeamDirector::FLANK_C; ++lane)
		{
			if (!laneIn.lanes[lane].active)
				continue;
			LaneBuildState& ls = laneIn.lanes[lane];
			ls.hasOuterRefinery = !ownOuterLaneRefs[lane].empty();
			// TODO 53: Clear laneWalkUntil immediately if the dispatched walker died or finished walking.
			if (now < state.laneWalkUntil[lane] && state.laneWalkUserId[lane] > 0)
			{
				bool stillWalking = false;
				for (int slot = 0; slot < RCBOT_MAXPLAYERS && !stillWalking; ++slot)
				{
					CBot* b = CBots::getBot(slot);
					if (b == nullptr || !b->inUse() || b->getEdict() == nullptr || !b->isAlive())
						continue;
					if (engine->GetPlayerUserId(b->getEdict()) == state.laneWalkUserId[lane] &&
						static_cast<const CBotEmpires*>(b)->isEmpiresCommanderMoveActive())
						stillWalking = true;
				}
				if (!stillWalking)
				{
					state.laneWalkUntil[lane] = 0.0f;
					state.laneWalkUserId[lane] = -1;
				}
			}
			ls.forwardBarracksWalkInProgress = (now < state.laneWalkUntil[lane]);
			for (const Vector& b : ownBarracks)
				if (laneOf(b) == lane && axisFraction(b) >= kLaneBarracksServedFraction)
					ls.hasForwardBarracks = true;
			if (now < state.laneBarracksRetryAt[lane])
				ls.hasForwardBarracks = true; // per-lane placement retry backoff without blocking sibling lanes
			for (size_t idx = 0; idx < refinerySites.size(); ++idx)
			{
				const Site& s = refinerySites[idx];
				if (laneOf(s.origin) != lane || axisFraction(s.origin) > EmpiresTeamDirector::kLaneOwnHalfFraction)
					continue;
				const float sc = RefineryScore(s.income, s.distance, s.enemySide);
				if (!ls.hasReadyRefinerySite || sc > ls.bestRefineryScore)
				{
					ls.hasReadyRefinerySite = true;
					ls.bestRefineryScore = sc;
					laneBestRefSiteIdx[lane] = static_cast<int>(idx);
				}
			}
			for (const Site& s : escortSites)
			{
				if (laneOf(s.origin) == lane && axisFraction(s.origin) <= EmpiresTeamDirector::kLaneOwnHalfFraction)
				{
					ls.hasEscortRefinerySite = true;
					break;
				}
			}
			// Search for a safe forward-barracks anchor on this lane corridor (preferring an assignable
			// engineer near this lane's own outer refinery so R1/R2 and coupled buildout both succeed).
			if (ls.hasOuterRefinery && !ls.hasForwardBarracks)
			{
				float bestScore = -1.0e9f;
				for (int i = 1; i <= gpGlobals->maxClients; ++i)
				{
					edict_t* player = engine->PEntityOfEntIndex(i);
					if (player == nullptr || player->IsFree() || player == m_pEdict ||
						CClassInterface::getTeam(player) != team || !CBotGlobals::entityIsAlive(player) ||
						EmpiresVehiclePlayerVehicle(this, player) >= 0)
						continue;
					const Vector at = CBotGlobals::entityOrigin(player);
					const float fraction = axisFraction(at);
					if (laneOf(at) != lane || !LaneBarracksSpotOk(fraction))
						continue;
					float nearestBarracks = 1.0e9f;
					for (const Vector& b : ownBarracks)
						nearestBarracks = (std::min)(nearestBarracks, (b - at).Length2D());
					if (nearestBarracks <= kForwardBarracksDistance)
						continue;
					bool enemyNear = false;
					for (int j = 1; j <= gpGlobals->maxClients && !enemyNear; ++j)
					{
						edict_t* other = engine->PEntityOfEntIndex(j);
						if (other == nullptr || other->IsFree() || !CBotGlobals::entityIsAlive(other))
							continue;
						const int otherTeam = CClassInterface::getTeam(other);
						enemyNear = (otherTeam == 2 || otherTeam == 3) && otherTeam != team &&
							EnemyKnownNear(team, other, at, 1200.0f, true);
					}
					if (enemyNear)
						continue;
					CBot* botPtr = CBots::getBotPointer(player);
					CBotEmpires* empBot = botPtr != nullptr ? static_cast<CBotEmpires*>(botPtr) : nullptr;
					const bool isAssignableEng = empBot != nullptr && empBot->isEmpiresEngineerClass() &&
						!EmpiresIsEngibot(player) && !empBot->empiresVehicleOwnsBot() &&
						!empBot->hasActiveHumanCommanderOrder() &&
						EmpiresPriority::Preempts(EmpiresPriority::TIER_CORE, empBot->empiresEngineerJob());
					// Ensure a builder is actually nearby so the forward barracks never stalls (R1/R2).
					bool hasNearbyBuilder = isAssignableEng;
					if (!hasNearbyBuilder)
					{
						for (const Vector& engPos : engineersOnFoot)
							if ((engPos - at).Length2D() <= 2400.0f)
							{
								hasNearbyBuilder = true;
								break;
							}
					}
					if (!hasNearbyBuilder && !engineersOnFoot.empty())
						continue;
					float nearestLaneRef = 1.0e9f;
					for (const Vector& rPos : ownOuterLaneRefs[lane])
						nearestLaneRef = (std::min)(nearestLaneRef, (rPos - at).Length2D());
					const float sc = ScoreLaneBarracksAnchor(fraction, nearestLaneRef, isAssignableEng);
					if (laneBestBarPlayer[lane] == nullptr || sc > bestScore)
					{
						bestScore = sc;
						laneBestBarPlayer[lane] = player;
						laneBestBarPos[lane] = at;
						laneBestBarIsEng[lane] = isAssignableEng;
						laneBestBarRefDist[lane] = nearestLaneRef;
						ls.hasForwardBarracksSpot = true;
						ls.forwardBarracksSpotHasEngineer = isAssignableEng;
						ls.bestBarracksRefDist = nearestLaneRef;
					}
				}
			}
		}

		const PerLaneBuildDecision laneDec = DecidePerLaneBuildout(laneIn);
		if (laneDec.action == PerLaneAction::BuildLaneRefinery &&
			laneDec.lane >= EmpiresTeamDirector::FLANK_A && laneDec.lane <= EmpiresTeamDirector::FLANK_C &&
			laneBestRefSiteIdx[laneDec.lane] >= 0 &&
			laneBestRefSiteIdx[laneDec.lane] < static_cast<int>(refinerySites.size()))
		{
			const int chosenIdx = laneBestRefSiteIdx[laneDec.lane];
			if (chosenIdx > 0)
				std::swap(refinerySites[0], refinerySites[chosenIdx]);
			type = Refinery;
			decision = Decision::Build;
			RCBOT_DIAG("[RCBOT2] commander-econ lane-refinery team=%d lane=%d res_index=%d fraction=%.2f\n",
				team, laneDec.lane, refinerySites[0].resIndex, axisFraction(refinerySites[0].origin));
		}
		else if (laneDec.action == PerLaneAction::BuildLaneBarracks &&
			laneDec.lane >= EmpiresTeamDirector::FLANK_A && laneDec.lane <= EmpiresTeamDirector::FLANK_C &&
			laneBestBarPlayer[laneDec.lane] != nullptr)
		{
			const int lane = laneDec.lane;
			type = Barracks;
			decision = Decision::Build;
			forwardBarracks = true;
			forwardCenter = laneBestBarPos[lane];
			state.laneBarracksRetryAt[lane] = now + 12.0f;
			RCBOT_DIAG("[RCBOT2] commander-econ lane-barracks team=%d lane=%d uid=%d eng=%d pos=(%.0f %.0f %.0f) fraction=%.2f ref_dist=%.0f\n",
				team, lane, engine->GetPlayerUserId(laneBestBarPlayer[lane]), laneBestBarIsEng[lane] ? 1 : 0,
				laneBestBarPos[lane].x, laneBestBarPos[lane].y, laneBestBarPos[lane].z,
				axisFraction(laneBestBarPos[lane]), laneBestBarRefDist[lane] < 1.0e8f ? laneBestBarRefDist[lane] : -1.0f);
		}
		else if (laneDec.action == PerLaneAction::SaveForLaneBarracks)
		{
			type = Barracks;
			decision = Decision::Saving;
		}

		// TODO 53: Publish team forward-barracks priority heartbeat while any active refined lane
		// still needs its coupled Forward Barracks so field Engineers hold refinery wall deployables.
		const int maxForward = ForwardBarracksCapForLanes(laneIn.activeLaneCount);
		bool anyLaneNeedsForwardBarracks = false;
		for (int lane = EmpiresTeamDirector::FLANK_A; lane <= EmpiresTeamDirector::FLANK_C; ++lane)
		{
			const LaneBuildState& ls = laneIn.lanes[lane];
			if (ls.active && ls.hasOuterRefinery && !ls.hasForwardBarracks &&
				laneIn.totalForwardBarracks < maxForward)
			{
				anyLaneNeedsForwardBarracks = true;
				break;
			}
		}
		if (anyLaneNeedsForwardBarracks)
			EmpiresCommanderEconomy::SetTeamNeedsForwardBarracks(team, now + 6.0f);

		// For any refined active lane that still needs its forward barracks and has no builder
		// standing in the 35-55% zone yet, walk a free engineer to that lane's own refinery / 47.5% point.
		for (int lane = EmpiresTeamDirector::FLANK_A;
			lane <= EmpiresTeamDirector::FLANK_C && !forwardBarracks && laneIn.totalForwardBarracks < maxForward; ++lane)
		{
			const LaneBuildState& ls = laneIn.lanes[lane];
			if (!ls.active || !ls.hasOuterRefinery || ls.hasForwardBarracks || ls.hasForwardBarracksSpot)
				continue;
			if (now < state.laneWalkUntil[lane])
				continue;
			Vector target(0.0f, 0.0f, 0.0f);
			float targetGap = 1.0e9f;
			auto consider = [&](const Vector& p, float bonus)
			{
				const float fraction = axisFraction(p);
				if (laneOf(p) != lane || !LaneBarracksSpotOk(fraction))
					return;
				const float gap = std::fabs(fraction - kLaneBarracksTargetFraction) - bonus;
				if (gap < targetGap)
				{
					targetGap = gap;
					target = p;
				}
			};
			// Prefer this lane's own outer refineries (bonus 0.15) so the forward barracks couples tightly to it.
			for (const Vector& r : ownOuterLaneRefs[lane])
				consider(r, 0.15f);
			for (const Site& site : escortSites)
				consider(site.origin, 0.0f);
			for (const Site& site : refinerySites)
				consider(site.origin, 0.0f);
			if (targetGap > 1.0e8f)
				continue;
			CBotEmpires* walker = nullptr;
			float walkerDist = 1.0e9f;
			for (int engPass = 0; engPass < 2 && walker == nullptr; ++engPass)
			{
				for (CBotEmpires* engineer : freeEngineers)
				{
					if (!engineerAvailableForEscort(engineer))
						continue;
					if (engPass == 0 && botLane(engineer) != lane)
						continue;
					const float d = engineerWeightedDist(engineer, engineer->distanceFrom(target),
						static_cast<int>(freeEngineers.size()), false);
					if (d < walkerDist)
					{
						walkerDist = d;
						walker = engineer;
					}
				}
			}
			if (walker == nullptr)
				continue;
			const Vector goal = EscortStandoffGoal(walker, target);
			if (walker->requestEmpiresCommanderMoveTest(goal))
			{
				walker->requestEmpiresForwardSprint(12.0f);
				state.laneWalkUntil[lane] = now + 30.0f;
				state.laneWalkUserId[lane] = engine->GetPlayerUserId(walker->getEdict());
				freeEngineers.erase(std::remove(freeEngineers.begin(), freeEngineers.end(), walker), freeEngineers.end());
				// Hold pre-Radar placement on the very tick we dispatch the first lane Forward Barracks walker.
				if (inventory.count[Radar] < 1 && laneIn.totalForwardBarracks == 0 &&
					decision == Decision::Build && type == Radar)
				{
					type = Barracks;
					decision = Decision::Saving;
				}
				RCBOT_DIAG("[RCBOT2] commander-econ lane-barracks-walk team=%d lane=%d engineer_userid=%d goal=(%.0f %.0f %.0f) fraction=%.2f\n",
					team, lane, engine->GetPlayerUserId(walker->getEdict()), goal.x, goal.y, goal.z, axisFraction(target));
			}
		}
	}
	// Forward repair pad (TODO 5.5): once the base pad stands, a second pad beside a finished barracks or
	// factory far from every own pad, so damaged vehicles at the front do not drive back to the base.
	// Not in place of a core step (refinery, radar, factory, first barracks) or a forward barracks.
	bool forwardPad = false;
	const bool coreStep = (decision == Decision::Build || decision == Decision::Saving) &&
		(type == Refinery || type == Radar || type == VehicleFactory || type == Barracks);
	if (!wished && !forwardBarracks && !coreStep && inventory.count[Repair] >= 1 && inventory.count[Repair] < 2 &&
		inventory.count[VehicleFactory] >= 1 && resources >= kCost[Repair] && now >= state.forwardPadRetryAt &&
		now >= state.blockedUntil[Repair])
	{
		const Vector enemyCv = EnemyCommanderOrigin(vehicleOrigin, team);
		const bool haveEnemyCv = (enemyCv - vehicleOrigin).Length2D() > 100.0f;
		std::vector<Vector> pads;
		for (const BuildingInfo& info : buildings)
			if (info.type == Repair)
			{
				edict_t* p = engine->PEntityOfEntIndex(info.entity);
				if (p != nullptr && !p->IsFree())
					pads.push_back(CBotGlobals::entityOrigin(p));
			}
		float padToEnemy = 1.0e9f; // own pad nearest to the enemy CV
		for (const Vector& pad : pads)
			padToEnemy = (std::min)(padToEnemy, (enemyCv - pad).Length2D());
		const BuildingInfo* anchor = nullptr;
		Vector anchorAt(0.0f, 0.0f, 0.0f);
		float anchorPad = 0.0f;
		float bestEnemy = 1.0e9f;
		for (const BuildingInfo& info : buildings)
		{
			if ((info.type != Barracks && info.type != VehicleFactory) || info.underConstruction)
				continue;
			edict_t* b = engine->PEntityOfEntIndex(info.entity);
			if (b == nullptr || b->IsFree())
				continue;
			const Vector at = CBotGlobals::entityOrigin(b);
			float nearestPad = 1.0e9f;
			for (const Vector& pad : pads)
				nearestPad = (std::min)(nearestPad, (pad - at).Length2D());
			if (nearestPad <= kForwardPadDistance)
				continue;
			const float toEnemy = haveEnemyCv ? (enemyCv - at).Length2D() : -nearestPad;
			// In front of the pads, not the old home base behind a far factory (Palmbay BE 20261125-165938:
			// anchor was the home barracks 9411 behind the pad at the remote factory).
			if (!haveEnemyCv || toEnemy > padToEnemy - kForwardPadDistance)
				continue;
			if (toEnemy < bestEnemy)
			{
				bestEnemy = toEnemy;
				anchor = &info;
				anchorAt = at;
				anchorPad = nearestPad;
			}
		}
		if (anchor != nullptr)
		{
			state.forwardPadRetryAt = now + 60.0f;
			type = Repair;
			decision = Decision::Build;
			forwardPad = true;
			forwardCenter = anchorAt;
			RCBOT_DIAG("[RCBOT2] commander-econ forward-pad team=%d anchor=%s#%d (%.0f %.0f %.0f) nearest_pad=%.0f\n",
				team, anchor->type == Barracks ? "barracks" : "factory", anchor->entity, anchorAt.x, anchorAt.y, anchorAt.z,
				anchorPad);
		}
	}
	// TODO 20: Under known enemy vehicle attack in the base, hold comfort/forward builds and
	// place an anti-tank ML turret near the threat instead (playtest 160813: BE placed armory #444
	// while two NF Light Tanks were shooting inside the base).
	if (wished)
	{
		type = wishType;
		decision = Decision::Build;
	}
	bool defenseMlOverride = false;
	Vector defenseMlCenter = vehicleOrigin;
	if (!wished && rcbot_empires_commander_build_under_fire.GetBool() && rcbot_empires_commander_first.GetInt() < 0 &&
		decision == Decision::Build)
	{
		const int enemyTeam = team == 2 ? 3 : 2;
		bool baseUnderVehicleAttack = false;
		float nearestVehDist = 1.0e9f;
		Vector threatAt(0.0f, 0.0f, 0.0f);
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (!IsClassPrefix(e, "emp_vehicle") || e == vehicle)
				continue;
			int eTeam = -1;
			if (!readEmpiresIntProperty(e, "m_iTeamNum", eTeam) || eTeam != enemyTeam ||
				!EmpiresVehicleAlive(this, e))
				continue;
			Vector at;
			if (!EnemyKnownAt(team, e, at))
				continue;
			const float d = (std::min)((at - vehicleOrigin).Length2D(), (at - home).Length2D());
			if (d <= 3200.0f && d < nearestVehDist)
			{
				nearestVehDist = d;
				threatAt = at;
				baseUnderVehicleAttack = true;
			}
		}
		if (!baseUnderVehicleAttack)
		{
			const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
			if (board != nullptr && board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT &&
				board->alert.valid() && board->alertReason != nullptr &&
				std::strcmp(board->alertReason, "enemy-vehicle") == 0)
			{
				const Vector alertAt(board->alert.pos[0], board->alert.pos[1], board->alert.pos[2]);
				const float d = (std::min)((alertAt - vehicleOrigin).Length2D(), (alertAt - home).Length2D());
				if (d <= 3200.0f)
				{
					baseUnderVehicleAttack = true;
					nearestVehDist = d;
					threatAt = alertAt;
				}
			}
		}
		if (baseUnderVehicleAttack)
		{
			bool hasMlNearThreat = false;
			for (const BuildingInfo& info : buildings)
			{
				if (info.type != MlTurret)
					continue;
				edict_t* t = engine->PEntityOfEntIndex(info.entity);
				if (t != nullptr && !t->IsFree() && (CBotGlobals::entityOrigin(t) - threatAt).Length2D() <= 1500.0f)
				{
					hasMlNearThreat = true;
					break;
				}
			}
			const UnderFireAction uf = DecideBuildUnderFire(true, type, forwardBarracks || forwardPad,
				inventory.count[Barracks], inventory.count[MlTurret], inventory.siteAvailable[MlTurret],
				hasMlNearThreat, resources);
			if (uf == UnderFireAction::HoldFunds)
			{
				EmpiresTeamEconomy::PublishReserve(EmpiresTeamEconomy::Team(team), 0.0f, gpGlobals->curtime);
				if (now - state.lastUnderFireLog >= 10.0f)
				{
					state.lastUnderFireLog = now;
					RCBOT_DIAG("[RCBOT2] commander-econ hold-under-fire team=%d skipped_type=%d threat_dist=%.0f resources=%.0f ml=%d\n",
						team, int(type), nearestVehDist, resources, inventory.count[MlTurret]);
				}
				return;
			}
			if (uf == UnderFireAction::BuildMlTurret)
			{
				type = MlTurret;
				decision = Decision::Build;
				forwardBarracks = false;
				forwardPad = false;
				defenseMlOverride = true;
				Vector toward = threatAt - vehicleOrigin;
				toward.z = 0.0f;
				const float len = toward.Length2D();
				if (len > 1.0f)
				{
					const float shift = (std::min)(len * 0.45f, 1400.0f);
					defenseMlCenter = vehicleOrigin + toward * (shift / len);
				}
				RCBOT_DIAG("[RCBOT2] commander-econ defense-ml-turret team=%d threat=(%.0f %.0f) dist=%.0f center=(%.0f %.0f)\n",
					team, threatAt.x, threatAt.y, nearestVehDist, defenseMlCenter.x, defenseMlCenter.y);
			}
		}
	}
	{
		// TODO 5.5a: money the Commander needs next; vehicle purchases from the pool leave it.
		// Research for the factory drains Cost x Time = 240 (RE vehicle-driving.md). Game time,
		// like the vehicle code that reads it (this function's now is engine->Time()).
		float reserve = decision == Decision::Build || decision == Decision::Saving ? kCost[type] : 0.0f;
		if (!researchUnlocked)
			reserve += 240.0f;
		EmpiresTeamEconomy::PublishReserve(EmpiresTeamEconomy::Team(team), reserve, gpGlobals->curtime);
	}
	const int logKey = int(decision) * 100 + (decision == Decision::Build || decision == Decision::Saving ? int(type) : 0);
	if (decision == Decision::Build)
		state.lastLogKey = -1;
	else if (logKey != state.lastLogKey)
	{
		state.lastLogKey = logKey;
		RCBOT_DIAG("[RCBOT2] commander-econ plan decision=%s type=%d resources=%.0f refineries=%d barracks=%d factory=%d armory=%d repair=%d sites=%d\n",
			decision == Decision::Saving ? "saving" : (decision == Decision::NoSite ? "no-site" : "done"), int(type), resources,
			inventory.count[Refinery], inventory.count[Barracks], inventory.count[VehicleFactory],
			inventory.count[Armory], inventory.count[Repair], int(refinerySites.size()));
	}
	if (decision != Decision::Build)
		return;

	// --- Submit one build. ---
	EmpiresNativePlacement::ContextIdentity context;
	EmpiresNativePlacement::Diagnostics diagnostics;
	bool commander = false;
	if (!EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), context, &diagnostics) ||
		!EmpiresNativePlacement::ReadCommanderMode(context, commander, &diagnostics) || !commander)
		return;

	char command[160];
	state.verifyResIndex = -1;
	state.verifyHasPos = false;
	state.rejectedSpots.Prune(now);
	if (type == Refinery)
	{
		const Site& site = refinerySites.front();
		state.verifyResIndex = site.resIndex;
		if (state.escortResIndex == site.resIndex)
		{
			state.escortUntil = 0.0f;
			state.escortEngineerUserId = -1;
			state.escortResIndex = -1;
		}
		state.laneEscortRotation.ClearSite(site.resIndex);
		for (int l = EmpiresTeamDirector::FLANK_A; l <= EmpiresTeamDirector::FLANK_C; ++l)
		{
			if (state.laneEscortRes[l] == site.resIndex)
			{
				state.laneEscortUntil[l] = 0.0f;
				state.laneEscortUserId[l] = -1;
				state.laneEscortRes[l] = -1;
			}
		}
		RCBOT_DIAG("[RCBOT2] commander-econ refinery-site team=%d res_index=%d income=%.2f cv_distance=%.0f enemy_side=%d candidates=%zu\n",
			team, site.resIndex, site.income, site.distance, site.enemySide ? 1 : 0, refinerySites.size());
		setCommanderCameraFocus(site.origin, 12.0f);
		snprintf(command, sizeof(command), "emp_build 0 %d 0\n", state.verifyResIndex);
	}
	else
	{
		// The search radius is capped at 2048. Once the buildings already placed fill
		// that circle around the vehicle (measured: repair station on BE, all 59
		// candidates mask 0x2/0x22), search circles shifted by kShiftedSearchOffset;
		// they stay within the 4000 build range of the vehicle.
		// Search circles: around the CV, then shifted. Within each, the first
		// accepted spot that keeps the drive lanes of pads/factories free (run
		// 20261112-125413: factory on the pad entrance). Only if no circle has
		// one, the nearest valid spot (the base must grow).
		// Lanes and the pad's "behind" test around the search centre (a forward pad: the anchor, else the CV).
		const Vector searchOrigin = wished ? wishAt : forwardPad ? forwardCenter : vehicleOrigin;
		const std::vector<Lane> lanes = ReservedLanes(searchOrigin, wished ? nullptr : vehicle);
		// Reserve the base factory spot before the first radar/barracks covers it (Palmbay BE: the radar at
		// (-6694 -9388) took the only spot (-7444 -9281), so the CV drove 8500 away). The existing site
		// placement below builds the factory there; until then other buildings keep kFactoryReserveClear off.
		// Blocker 4: runs as a resumable radial-sorted scan bounded by rcbot_empires_frame_heavy_budget_us
		// so it never causes 107-151 ms single-frame freezes.
		if (!state.nearSiteTried && inventory.count[VehicleFactory] == 0 && !state.siteValid)
		{
			NearBuildingScan& nearScan = s_nearFactoryScan[team];
			const long long scanBudget = rcbot_empires_factory_site_steps.GetBool() ?
				static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt())) : 0LL;
			const bool haveNearResult = nearScan.ready && nearScan.context.matches(context) &&
				now >= nearScan.startedAt && now - nearScan.startedAt < 10.0f &&
				nearScan.SameInputs(VehicleFactory, vehicleOrigin, vehicleOrigin, state.siteExcluded);
			if (!haveNearResult)
			{
				const std::vector<Lane> noLanes;
				StartNearBuildingScan(nearScan, context, team, VehicleFactory, vehicleOrigin, vehicleOrigin,
					state.siteExcluded, noLanes, Vector(0, 0, 0), Vector(0, 0, 0), 0.0f,
					3600, 100, 400, true, now);
				StepNearBuildingScan(nearScan, scanBudget, &state.rejectedSpots, now);
				if (!nearScan.ready)
					return; // resumed at the top of tickCommanderEconomy, one step per server frame
			}
			nearScan.ready = false;
			state.nearSiteTried = true;
			if (nearScan.found)
			{
				state.site = nearScan.site;
				state.siteValid = true;
			}
		}
		constexpr float kFactoryReserveClear = 1500.0f;
		const bool reserveActive = type != VehicleFactory && inventory.count[VehicleFactory] == 0 && state.siteValid &&
			(state.site - vehicleOrigin).Length2D() <= 3800.0f;
		auto inReserve = [&](const EmpiresSpatial::Point& p) {
			return reserveActive && (Vector(p.x, p.y, p.z) - state.site).Length2D() < kFactoryReserveClear;
		};
		int reserveSkipped = 0;
		int gapSkipped = 0;
		int laneSkipped = 0;
		int exitSkipped = 0;
		const bool directedBuilding = EmpiresBuildingExit::IsDirectedBuildingType(int(type));
		bool haveExitValid = false;
		EmpiresSpatial::Point firstExitValid{};
		bool haveGapFallback = false;
		EmpiresSpatial::Point gapFallback{};
		float gapFallbackGap = -1.0f;
		int gapFallbackRing = -1;
		bool haveCvLaneFallback = false;
		EmpiresSpatial::Point cvLaneFallback{};
		float cvLaneFallbackGap = -1.0e9f;
		int cvLaneFallbackRing = -1;
		Vector boxMins, boxMaxs;
		Footprint(int(type), team, boxMins, boxMaxs);
		// The pad's final yaw is only known after planning its routes: test the drive lanes at four yaws.
		const auto padBlocksLane = [&](const Vector& spot)
		{
			for (float yaw = 0.0f; yaw < 180.0f; yaw += 45.0f)
				if (BlocksLane(spot, yaw, boxMins, boxMaxs, lanes))
					return true;
			return false;
		};
		auto yawAt = [&](const Vector& spot, bool quiet) {
			if (EmpiresBuildingExit::IsDirectedBuildingType(int(type)))
			{
				const auto sel = SelectBuildingExitYawLive(int(type), team, spot, quiet);
				return sel.hasClearYaw ? sel.chosenYawDeg : 0.0f;
			}
			return 0.0f;
		};
		EmpiresSpatial::SearchResult search, first;
		bool haveFirst = false, laneFree = false;
		// Repair pad without an ideal spot in any circle: the lane-free spot with the
		// longest free axis that is not behind the CV (run 20261112-163322: BE pad
		// 800 behind the CV, axis free only 600, VF and armory in front of it).
		const Vector enemyCv = EnemyCommanderOrigin(vehicleOrigin, team);
		const float cvToEnemy = (enemyCv - searchOrigin).Length2D();
		bool haveFallback = false;
		EmpiresSpatial::Point fallback{};
		float fallbackScore = -1.0e9f;
		int fallbackRing = -1;
		EmpiresSpatial::Point at{};
		int usedRing = -1;
		size_t checked = 0;
		// The selected site can be over 1,000 units from the soldier who anchors the search.
		auto enemyAtBarracksSpot = [&](const Vector& spot) -> edict_t* {
			for (int j = 1; j <= gpGlobals->maxClients; ++j)
			{
				edict_t* other = engine->PEntityOfEntIndex(j);
				if (other == nullptr || other->IsFree() || !CBotGlobals::entityIsAlive(other) ||
					EmpiresPlayerLifeStateDead(other))
					continue;
				const int otherTeam = CClassInterface::getTeam(other);
				if ((otherTeam == 2 || otherTeam == 3) && otherTeam != team &&
					EnemyKnownNear(team, other, spot, 1500.0f, true))
					return other;
			}
			return nullptr;
		};
		// Rings 0-4 around the CV; if none has any valid factory spot, rings 5.. around teammates.
		std::vector<Vector> teammateCenters;
		bool teammateStage = false;
		auto extendToTeammates = [&]() {
			const bool extendTightPad = EmpiresCommanderEconomy::ShouldExtendPadSearchPastTightGap(
				type == Repair, laneFree, haveFallback, haveGapFallback, gapFallbackGap);
			if (wished || teammateStage || (!extendTightPad && (directedBuilding ? haveExitValid : haveFirst)) ||
				(type != VehicleFactory && type != Repair))
				return false;
			teammateStage = true;
			if (type == Repair)
			{
				// No pad spot around the CV (Palmbay NF plateau 20261125-165938: NO_SPOT x7, no pad in 15 min):
				// search beside the own finished factories and barracks WITHIN CV build range (Blocker 3B:
				// skip distant plateau buildings > 3800 HU that always fail mask 0x8, and add offset centers
				// beside/behind nearby VFs so MaxAreas=128 searches outside the VF's own 1334x1656 footprint).
				std::vector<std::pair<float, std::pair<int, edict_t*>>> own;
				for (const BuildingInfo& info : buildings)
				{
					if ((info.type != VehicleFactory && info.type != Barracks) || info.underConstruction)
						continue;
					edict_t* b = engine->PEntityOfEntIndex(info.entity);
					if (b == nullptr || b->IsFree())
						continue;
					const Vector bAt = CBotGlobals::entityOrigin(b);
					const float cvDist = (bAt - vehicleOrigin).Length2D();
					if (!EmpiresCommanderEconomy::ShouldIncludePadFallbackCenter(cvDist))
						continue;
					if ((bAt - searchOrigin).Length2D() > 600.0f || info.type == VehicleFactory)
						own.push_back({cvDist, {info.type, b}});
				}
				std::sort(own.begin(), own.end(),
					[](const std::pair<float, std::pair<int, edict_t*>>& a,
					   const std::pair<float, std::pair<int, edict_t*>>& b) {
						if (a.second.first != b.second.first)
							return a.second.first == VehicleFactory;
						return a.first < b.first;
					});
				auto pushUniqueCenter = [&](const Vector& pt) {
					if (!EmpiresCommanderEconomy::ShouldIncludePadFallbackCenter((pt - vehicleOrigin).Length2D(), 3600.0f))
						return;
					for (const Vector& existing : teammateCenters)
						if ((existing - pt).Length2D() < 600.0f)
							return;
					if (teammateCenters.size() < 8)
						teammateCenters.push_back(pt);
				};
				for (const auto& entry : own)
				{
					edict_t* b = entry.second.second;
					const Vector bAt = CBotGlobals::entityOrigin(b);
					if (entry.second.first == VehicleFactory && b->GetCollideable() != nullptr)
					{
						const float r = b->GetCollideable()->GetCollisionAngles().y * 0.017453293f;
						const Vector exitDir(std::cos(r), std::sin(r), 0.0f);
						const Vector side(-exitDir.y, exitDir.x, 0.0f);
						pushUniqueCenter(bAt + side * 1450.0f);
						pushUniqueCenter(bAt - side * 1450.0f);
						pushUniqueCenter(bAt - exitDir * 1350.0f);
					}
					pushUniqueCenter(bAt);
				}
				RCBOT_DIAG("[RCBOT2] commander-econ pad-fallback team=%d centers=%zu forward=%d\n", team, teammateCenters.size(),
					forwardPad ? 1 : 0);
				return !teammateCenters.empty();
			}
			teammateCenters = TeammateSearchCenters(team, vehicleOrigin, m_pEdict);
			if (state.siteValid && (state.site - vehicleOrigin).Length2D() <= 3800.0f)
				teammateCenters.insert(teammateCenters.begin(), state.site);
			RCBOT_DIAG("[RCBOT2] commander-econ factory-fallback team=%d teammate_centers=%zu\n", team, teammateCenters.size());
			return !teammateCenters.empty();
		};
		const auto ringStart = std::chrono::steady_clock::now();
		for (int ring = 0; !laneFree && (wished ? ring < 1 : ring < 5 || (ring == 5 && extendToTeammates()) ||
			ring < 5 + int(teammateCenters.size())); ++ring)
		{
			Vector center = wished ? wishAt : defenseMlOverride ? defenseMlCenter : (forwardBarracks || forwardPad ? forwardCenter : vehicleOrigin);
			if (ring >= 5)
				center = teammateCenters[ring - 5];
			else if (ring > 0)
			{
				const float angle = (ring - 1) * 1.5707963f;
				center += Vector(std::cos(angle), std::sin(angle), 0.0f) * kShiftedSearchOffset;
			}
			EmpiresSpatial::Request request;
			request.origin = {center.x, center.y, center.z};
			request.radius = kSearchRadius;
			request.buildingType = int(type);
			request.invalidSkipRadius = kInvalidSkipRadius;
			request.rejectedSpots = &state.rejectedSpots;
			request.now = now;
			search = wished ? FindWishSpots(context, wishAt, int(type), &state.rejectedSpots, now) :
				EmpiresSpatial::SearchBarracksCandidates(context, request);
			if (search.usedGeometricFallback)
				RCBOT_DIAG("[RCBOT2] commander-econ placement-fallback team=%d type=%d ring=%d status=%s queries=%u valid=%u invalid=%u rejected_skipped=%u\n",
					team, int(type), ring, EmpiresSpatial::Name(search.status), search.nativeQueries,
					search.valid, search.invalid, search.rejectedSkipped);
			if (type == VehicleFactory)
				RCBOT_DIAG("[RCBOT2] commander-econ factory-search team=%d ring=%d cv=(%.1f %.1f %.1f) center=(%.1f %.1f %.1f) result=%s areas=%u generated=%u plausible=%u queries=%u invalid=%u can_build_pass=%u truncated=%d us=%lld\n",
					team, ring, vehicleOrigin.x, vehicleOrigin.y, vehicleOrigin.z, center.x, center.y, center.z,
					EmpiresSpatial::Name(search.status), search.areasInspected, search.generated, search.plausible,
					search.nativeQueries, search.invalid, search.canBuildAtPassed, search.truncated,
					static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - ringStart).count()));
			if (search.status == EmpiresSpatial::Status::Unavailable)
				break;
			if (search.status != EmpiresSpatial::Status::Found || !search.hasSelected)
				continue;
			if (!haveFirst)
			{
				first = search;
				haveFirst = true;
			}
			// Repair pad: within this circle prefer a spot whose drive axis runs
			// within 30 deg of the front and is clear at both ends (run 124526:
			// the first free spot only allowed a 60 deg turn). Else the first
			// lane-free spot as before.
			// TODO 41: Forward barracks check perpendicular vehicle bypass width so
			// they tuck to the corridor edge instead of plugging narrow vehicle lanes.
			size_t padChecked = 0;
			size_t raxChecked = 0;
			size_t fwdRaxChecked = 0;
			bool haveFwdRaxBest = false;
			EmpiresSpatial::Point fwdRaxBest{};
			float fwdRaxBestScore = -1.0e9f;
			float fwdRaxBestClearL = 0.0f, fwdRaxBestClearR = 0.0f;
			const Vector fwdCorridorDir = enemyCv - home;
			for (const auto& candidate : search.accepted)
			{
				++checked;
				if (inReserve(candidate.origin))
				{
					++reserveSkipped;
					continue;
				}
				const Vector spot(candidate.origin.x, candidate.origin.y, candidate.origin.z);
				if (forwardBarracks && type == Barracks && enemyAtBarracksSpot(spot) != nullptr)
					continue;
				float turn = 0.0f, free = 0.0f;
				bool allExitsClear = true;
				int clearExitCount = 0;
				bool frontExitClear = true;
				// Cheap rough-gap pre-filter for Repair Pads before full 6-turn exit traces.
				if (type == Repair)
				{
					float roughFront = 0.0f;
					const char* roughSrc = nullptr;
					FrontYaw(spot, team, roughFront, roughSrc);
					const float roughYaw = EmpiresBuildingExit::NormalizeAngleDeg(roughFront - 90.0f);
					const float roughGap = BuildingGapMargin(int(type), team, spot, roughYaw, vehicleOrigin, buildings);
					if (roughGap < -150.0f)
					{
						++gapSkipped;
						// Not across a factory exit: BE's second pad stood on it and BE bought no vehicle (20-bot match 20261204-134708).
						if (padBlocksLane(spot))
						{
							++laneSkipped;
						}
						else if (!haveGapFallback || roughGap > gapFallbackGap)
						{
							const auto padExit = SelectBuildingExitYawLive(Repair, team, spot, true);
							if (padExit.hasClearYaw)
							{
								if (!haveExitValid)
								{
									firstExitValid = candidate.origin;
									haveExitValid = true;
								}
								gapFallback = candidate.origin;
								gapFallbackGap = roughGap;
								gapFallbackRing = ring;
								haveGapFallback = true;
							}
							else
							{
								++exitSkipped;
							}
						}
						continue;
					}
				}
				float yaw = 0.0f;
				if (directedBuilding)
				{
					const auto exitSel = SelectBuildingExitYawLive(int(type), team, spot, true);
					if (!exitSel.hasClearYaw)
					{
						++exitSkipped;
						continue;
					}
					if (!haveExitValid)
					{
						firstExitValid = candidate.origin;
						haveExitValid = true;
					}
					yaw = exitSel.chosenYawDeg;
					turn = exitSel.chosenTurnDeg;
					free = exitSel.minClearDistance;
					allExitsClear = exitSel.allExitsClear;
					clearExitCount = exitSel.clearExits;
					frontExitClear = exitSel.frontExitClear;
				}
				if (!lanes.empty() && BlocksLane(spot, yaw, boxMins, boxMaxs, lanes))
				{
					// Blocker 1B: For VehicleFactory, remember clear-exit spots that clear ALL existing
					// VF/Pad building lanes and only overlap the own CV's exit corridor (e.g. after
					// driving 8600 HU to a remote valley site facing the clearing).
					if (EmpiresCommanderEconomy::AllowOwnCvLaneFallbackForFactory(
							int(type), BlocksBuildingLane(spot, yaw, boxMins, boxMaxs, lanes), true))
					{
						const float cvGap = BuildingGapMargin(int(type), team, spot, yaw, vehicleOrigin, buildings);
						if (!haveCvLaneFallback || cvGap > cvLaneFallbackGap)
						{
							cvLaneFallback = candidate.origin;
							cvLaneFallbackGap = cvGap;
							cvLaneFallbackRing = ring;
							haveCvLaneFallback = true;
						}
					}
					++laneSkipped;
					continue;
				}
				// Room between the building, the CV, other buildings, and props (engineers walk around it, vehicles leave it).
				const float gapMargin = BuildingGapMargin(int(type), team, spot, yaw, vehicleOrigin, buildings);
				if (gapMargin < 0.0f)
				{
					++gapSkipped;
					if (!haveGapFallback || gapMargin > gapFallbackGap)
					{
						gapFallback = candidate.origin;
						gapFallbackGap = gapMargin;
						gapFallbackRing = ring;
						haveGapFallback = true;
					}
					continue;
				}
				if (forwardBarracks && type == Barracks)
				{
					float clearL = 0.0f, clearR = 0.0f;
					MeasureCorridorBypassClearance(spot, yaw, boxMins, boxMaxs, fwdCorridorDir, clearL, clearR);
					const float anchorDist = (spot - forwardCenter).Length2D();
					const ForwardBarracksClearanceResult clr = ScoreForwardBarracksClearance(clearL, clearR, anchorDist);
					const float exitBonus = allExitsClear ? 120.0f : 0.0f;
					if (!clr.blocksCorridor)
					{
						if (!haveFwdRaxBest || clr.score + exitBonus > fwdRaxBestScore)
						{
							fwdRaxBest = candidate.origin;
							fwdRaxBestScore = clr.score + exitBonus;
							fwdRaxBestClearL = clearL;
							fwdRaxBestClearR = clearR;
							haveFwdRaxBest = true;
						}
						if (allExitsClear && clr.bestSide >= kForwardBarracksIdealBypass && clr.minSide <= 220.0f && anchorDist <= 700.0f)
							break;
					}
					else if (!haveFallback || clr.score + exitBonus > fallbackScore)
					{
						fallback = candidate.origin;
						fallbackScore = clr.score + exitBonus;
						fallbackRing = ring;
						haveFallback = true;
					}
					if (++fwdRaxChecked >= 24)
						break;
					continue;
				}
				if (type == Barracks)
				{
					if (allExitsClear)
					{
						at = candidate.origin;
						laneFree = true;
						break;
					}
					const float score = static_cast<float>(clearExitCount) * 1000.0f +
						(frontExitClear ? 200.0f : 0.0f) + free - std::fabs(turn) * 2.0f;
					if (!haveFallback || score > fallbackScore)
					{
						fallback = candidate.origin;
						fallbackScore = score;
						fallbackRing = ring;
						haveFallback = true;
					}
					if (++raxChecked >= 16)
						break;
					continue;
				}
				const bool behind = type == Repair && (enemyCv - spot).Length2D() > cvToEnemy + 300.0f;
				if (type != Repair || (allExitsClear && std::fabs(turn) <= 30.0f && !behind))
				{
					at = candidate.origin;
					laneFree = true;
					break;
				}
				const float score = (allExitsClear ? 1200.0f : 0.0f) + free - (free < 1100.0f ? 400.0f : 0.0f) -
					(behind ? 800.0f : 0.0f) - std::fabs(turn) * 2.0f;
				if (!haveFallback || score > fallbackScore)
				{
					fallback = candidate.origin;
					fallbackScore = score;
					fallbackRing = ring;
					haveFallback = true;
				}
				if (++padChecked >= 40) // traces: 4 per turn, up to 6 turns
					break;
			}
			if (!laneFree && haveFwdRaxBest)
			{
				at = fwdRaxBest;
				laneFree = true;
				RCBOT_DIAG("[RCBOT2] commander-econ forward-barracks-clearance team=%d ring=%d checked=%zu clear_l=%.0f clear_r=%.0f score=%.0f at=(%.0f %.0f %.0f)\n",
					team, ring, fwdRaxChecked, fwdRaxBestClearL, fwdRaxBestClearR, fwdRaxBestScore, at.x, at.y, at.z);
			}
			if (laneFree)
				usedRing = ring;
		}
		if (!laneFree && haveFallback)
		{
			at = fallback;
			laneFree = true;
			usedRing = fallbackRing;
		}
		if (!laneFree && haveGapFallback)
		{
			// Every lane-free spot is tighter than the gap: the roomiest one rather than none.
			at = gapFallback;
			laneFree = true;
			usedRing = gapFallbackRing;
		}
		if (!laneFree && haveCvLaneFallback)
		{
			// Blocker 1B: All valid VF spots cleared existing building lanes and only touched the
			// own CV's exit corridor; accept the roomiest one instead of stalling on NO_SPOT drive-lane.
			at = cvLaneFallback;
			laneFree = true;
			usedRing = cvLaneFallbackRing;
			RCBOT_DIAG("[RCBOT2] commander-econ vf-cv-lane-fallback team=%d ring=%d gap=%.0f at=(%.0f %.0f %.0f)\n",
				team, usedRing, cvLaneFallbackGap, at.x, at.y, at.z);
		}
		if (gapSkipped > 0)
			RCBOT_DIAG("[RCBOT2] commander-econ building-gap team=%d type=%d skipped=%d fallback=%d fallback_gap=%.0f min=%.0f\n",
				team, int(type), gapSkipped, (haveGapFallback && usedRing == gapFallbackRing &&
				at.x == gapFallback.x && at.y == gapFallback.y) ? 1 : 0, haveGapFallback ? gapFallbackGap : -1.0f,
				rcbot_empires_factory_gap.GetFloat());
		if (exitSkipped > 0)
			RCBOT_DIAG("[RCBOT2] commander-econ building-exit-skip team=%d type=%d skipped=%d have_exit_valid=%d\n",
				team, int(type), exitSkipped, haveExitValid ? 1 : 0);
		bool vfDroppedForNoClearExit = false;
		const auto evalNoSpotReason = [&](const EmpiresSpatial::Point& fb) {
			EmpiresCommanderEconomy::NoSpotRejectionInput rej;
			rej.directedBuilding = directedBuilding;
			rej.laneFree = laneFree;
			rej.haveFirst = haveFirst;
			rej.haveExitValid = haveExitValid;
			rej.reserveSkipped = reserveSkipped;
			rej.gapSkipped = gapSkipped;
			rej.laneSkipped = laneSkipped;
			rej.exitSkipped = exitSkipped;
			if (haveFirst && !laneFree)
			{
				rej.fallbackInReserve = inReserve(fb);
				if (!lanes.empty())
				{
					const Vector firstSpot(fb.x, fb.y, fb.z);
					rej.fallbackBlocksLane = type == Repair ? padBlocksLane(firstSpot) :
						BlocksLane(firstSpot, yawAt(firstSpot, true), boxMins, boxMaxs, lanes);
				}
			}
			return EmpiresCommanderEconomy::ClassifyNoSpotRejection(rej);
		};
		if (directedBuilding && !laneFree && !haveExitValid && exitSkipped > 0)
		{
			if (wished)
			{
				RCBOT_DIAG("[RCBOT2] build-request no-clear-exit type=%d search=%s queries=%u exit_skipped=%d\n",
					int(type), EmpiresSpatial::Name(search.status), search.nativeQueries, exitSkipped);
				refuseWish("no-clear-exit", "no spot with a clear exit nearby");
				return;
			}
			// For Vehicle Factory, drop haveFirst so the reserved/remote factory site scan still runs;
			// for Barracks/Repair Pad, reject the blocked candidates instead of silently building into obstacles.
			if (type == VehicleFactory)
			{
				haveFirst = false;
				vfDroppedForNoClearExit = true;
			}
			else
			{
				const int failures = ++state.failures[type];
				state.blockedUntil[type] = now + BackoffSeconds(failures);
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=no-clear-exit exit_skipped=%d failures=%d\n",
					int(type), exitSkipped, failures);
				return;
			}
		}
		if (wished)
		{
			const EmpiresSpatial::Point& wishFallback = (directedBuilding && haveExitValid) ? firstExitValid : first.selected.origin;
			const auto wishReject = evalNoSpotReason(wishFallback);
			if (wishReject != EmpiresCommanderEconomy::NoSpotReason::None)
			{
				RCBOT_DIAG("[RCBOT2] build-request no-spot type=%d reason=%s search=%s queries=%u invalid=%u reserve=%d gap=%d lane=%d\n",
					int(type), EmpiresCommanderEconomy::NoSpotReasonName(wishReject),
					EmpiresSpatial::Name(search.status), search.nativeQueries, search.invalid,
					reserveSkipped, gapSkipped, laneSkipped);
				refuseWish("no-spot", "no room near you, or enemies too close");
				return;
			}
		}
		if (!haveFirst && type == VehicleFactory && state.siteValid &&
			(state.site - vehicleOrigin).Length2D() <= 3800.0f &&
			!state.rejectedSpots.IsBlocked(int(type), state.site.x, state.site.y, state.site.z, now) &&
			EmpiresPlacementFallback::CanPlaceWithFallback(context, state.site, int(type)).result == EmpiresNativePlacement::Result::Valid &&
			SelectBuildingExitYawLive(VehicleFactory, team, state.site, true).hasClearYaw)
		{
			// FindRemoteFactorySite already proved this exact ground point clear; nav-area
			// candidate search (128 areas, truncated) can miss it on large maps like Palmbay.
			at = {state.site.x, state.site.y, state.site.z};
			haveFirst = true;
			haveExitValid = true;
			firstExitValid = at;
			laneFree = true;
			usedRing = 99;
		}
		if (!haveFirst && type == VehicleFactory && now >= state.siteRetryAt && m_commanderBuild.stage == 0)
		{
			// Neither the base nor the teammates' surroundings have a free spot: drive the CV to a free
			// remote site (user 2026-11-20), then the normal search around it places the factory.
			if (state.siteValid && (state.site - vehicleOrigin).Length2D() <= 3800.0f)
			{
				// Standing at the site and still no spot: do not come back here.
				state.siteExcluded.push_back(state.site);
				state.siteValid = false;
			}
			if (!state.siteValid)
			{
				// Anchor the scan at the base home (s_cvHome): vehicleOrigin can already be +1000 north
				// from building an armory/radar before the first factory attempt (Palmbay NF run 110540).
				if (!state.siteScanOriginSet)
				{
					state.siteScanOrigin = home;
					state.siteScanOriginSet = true;
				}
				const Vector enemyCv = EnemyCommanderOrigin(state.siteScanOrigin, team);
				RemoteFactoryScan& scan = s_remoteFactoryScan[team];
				const long long scanBudget = rcbot_empires_factory_site_steps.GetBool() ?
					static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt())) : 0LL;
				const bool haveResult = scan.ready && scan.context.matches(context) && now >= scan.startedAt &&
					now - scan.startedAt < 10.0f && scan.SameInputs(state.siteScanOrigin, enemyCv, state.siteExcluded);
				if (!haveResult)
				{
					StartRemoteFactoryScan(scan, context, team, state.siteScanOrigin, enemyCv, state.siteExcluded, now);
					StepRemoteFactoryScan(scan, scanBudget);
					if (!scan.ready)
						return; // resumed at the top of tickCommanderEconomy, one step per server frame
				}
				scan.ready = false;
				state.siteValid = scan.found;
				if (scan.found)
					state.site = scan.site;
			}
			if (state.siteValid)
			{
				Vector toCv = vehicleOrigin - state.site;
				toCv.z = 0.0f;
				const float toCvLen = toCv.Length();
				toCv = toCvLen > 1.0f ? toCv / toCvLen : Vector(1.0f, 0.0f, 0.0f);
				const Vector perp(-toCv.y, toCv.x, 0.0f);
				// Evaluate flat, cliff-free plateau standoff candidates around state.site instead of
				// blindly projecting 1800 HU toward the CV (Palmbay NF CV drove to (10686 5633 -2221)
				// right on the >45 deg ocean cliff lip and drowned at t=408). Fall back to state.site
				// itself (already verified flat by native placement) if no standoff spot is cliff-free.
				Vector goal = state.site;
				struct ScoredGoal { float score; Vector at; };
				std::vector<ScoredGoal> goalCandidates;
				static const float kStandoffDists[] = { 1600.0f, 1200.0f, 800.0f };
				static const float kAngleCos[] = { 1.0f, 0.7071f, 0.7071f, 0.0f, 0.0f, -0.7071f, -0.7071f, -1.0f };
				static const float kAngleSin[] = { 0.0f, 0.7071f, -0.7071f, 1.0f, -1.0f, 0.7071f, -0.7071f, 0.0f };
				static const float kRingDx[] = { 1.0f, -1.0f, 0.0f, 0.0f, 0.7071f, 0.7071f, -0.7071f, -0.7071f };
				static const float kRingDy[] = { 0.0f, 0.0f, 1.0f, -1.0f, 0.7071f, -0.7071f, 0.7071f, -0.7071f };
				for (float standoff : kStandoffDists)
				{
					for (int ai = 0; ai < 8; ++ai)
					{
						const Vector dir = toCv * kAngleCos[ai] + perp * kAngleSin[ai];
						Vector cand = state.site + dir * standoff;
						EmpiresCommanderEconomy::SiteDriveGoalCandidate info;
						info.siteZ = state.site.z;
						info.standoffDist = standoff;
						info.dotTowardCv = kAngleCos[ai];
						if (enginetrace != nullptr)
						{
							CTraceFilterWorldOnly groundFilter;
							Ray_t groundRay;
							trace_t groundHit;
							groundRay.Init(cand + Vector(0.0f, 0.0f, 600.0f), cand - Vector(0.0f, 0.0f, 1200.0f));
							enginetrace->TraceRay(groundRay, MASK_PLAYERSOLID_BRUSHONLY, &groundFilter, &groundHit);
							if (groundHit.startsolid || groundHit.fraction >= 1.0f)
								continue;
							cand = groundHit.endpos + Vector(0.0f, 0.0f, 8.0f);
							info.groundNormalZ = groundHit.plane.normal.z;
							info.inWater = (enginetrace->GetPointContents(cand + Vector(0.0f, 0.0f, 16.0f)) & MASK_WATER) != 0;
						}
						if (RCBotNavMesh::IsLoaded())
						{
							Vector goalMesh;
							if (!RCBotNavMesh::ClosestPointOnMesh(cand, 350.0f, goalMesh) ||
								!RCBotNavMesh::CanReachComponent(vehicleOrigin, goalMesh))
								continue;
							cand = goalMesh;
							info.onMesh = true;
							info.reachable = true;
							info.areaNarrowForCv = RCBotNavMesh::IsVehicleAreaNarrowAt(cand, 284.0f);
						}
						else
						{
							info.onMesh = true;
							info.reachable = true;
						}
						info.z = cand.z;
						if (enginetrace != nullptr)
						{
							CTraceFilterWorldOnly ringFilter;
							for (int ri = 0; ri < 8; ++ri)
							{
								const Vector rp(cand.x + kRingDx[ri] * 320.0f, cand.y + kRingDy[ri] * 320.0f, cand.z);
								Ray_t ringRay;
								trace_t ringHit;
								ringRay.Init(rp + Vector(0.0f, 0.0f, 200.0f), rp - Vector(0.0f, 0.0f, 400.0f));
								enginetrace->TraceRay(ringRay, MASK_PLAYERSOLID_BRUSHONLY, &ringFilter, &ringHit);
								if (ringHit.startsolid || ringHit.fraction >= 1.0f)
								{
									info.maxRingDrop = 400.0f;
									info.minRingNormalZ = 0.0f;
									break;
								}
								const float drop = cand.z - ringHit.endpos.z;
								if (drop > info.maxRingDrop)
									info.maxRingDrop = drop;
								if (ringHit.plane.normal.z < info.minRingNormalZ)
									info.minRingNormalZ = ringHit.plane.normal.z;
								if ((enginetrace->GetPointContents(ringHit.endpos + Vector(0.0f, 0.0f, 16.0f)) & MASK_WATER) != 0)
									info.ringHasWater = true;
							}
						}
						const float score = EmpiresCommanderEconomy::ScoreSiteDriveGoalCandidate(info);
						if (score > -1.0e7f)
							goalCandidates.push_back({score, cand});
					}
				}
				std::sort(goalCandidates.begin(), goalCandidates.end(),
					[](const ScoredGoal& a, const ScoredGoal& b) { return a.score > b.score; });
				// AP 4: Verify an actual CV vehicle route (not just infantry CanReachComponent) before
				// leaving command view; if unreachable, exclude state.site instead of looping on no-path.
				bool routeVerified = !RCBotNavMesh::IsLoaded();
				if (RCBotNavMesh::IsLoaded())
				{
					float driveWidth = 284.0f;
					if (vehicle != nullptr && vehicle->GetCollideable() != nullptr)
					{
						const Vector sz = vehicle->GetCollideable()->OBBMaxs() - vehicle->GetCollideable()->OBBMins();
						if (sz.x > 60.0f && sz.x < 400.0f)
							driveWidth = sz.x;
					}
					const float maxClimb = rcbot_empires_cv_max_climb.GetFloat();
					const float cvHeight = EmpiresVehicleClearance::RequiredClearanceForChassis(team == EMP_TEAM_NF ? 16 : 15);
					int checkedRoutes = 0;
					for (const ScoredGoal& gc : goalCandidates)
					{
						if (checkedRoutes >= 6)
							break;
						++checkedRoutes;
						RCBotNavMesh::Path testPath;
						if (RCBotNavMesh::BuildVehiclePath(vehicleOrigin, gc.at, testPath, driveWidth, true,
							32.0f, vehicle, maxClimb, cvHeight) == RCBotNavMesh::PathResult::SUCCESS)
						{
							goal = gc.at;
							routeVerified = true;
							break;
						}
					}
					if (!routeVerified)
					{
						RCBotNavMesh::Path testPath;
						if (RCBotNavMesh::BuildVehiclePath(vehicleOrigin, state.site, testPath, driveWidth, true,
							32.0f, vehicle, maxClimb, cvHeight) == RCBotNavMesh::PathResult::SUCCESS)
						{
							goal = state.site;
							routeVerified = true;
						}
					}
				}
				else if (!goalCandidates.empty())
				{
					goal = goalCandidates.front().at;
				}
				if (!routeVerified)
				{
					RCBOT_DIAG("[RCBOT2] commander-econ factory-site unreachable-cv userid=%d site=(%.0f %.0f %.0f) from=(%.0f %.0f %.0f) tried=%zu\n",
						engine->GetPlayerUserId(m_pEdict), state.site.x, state.site.y, state.site.z,
						vehicleOrigin.x, vehicleOrigin.y, vehicleOrigin.z, goalCandidates.size());
					state.siteExcluded.push_back(state.site);
					state.siteValid = false;
					state.siteRetryAt = now + 15.0f;
					return;
				}
				m_commanderBuild.siteDrive = true;
				m_commanderBuild.hunt = false;
				m_commanderBuild.buildTurret = false;
				m_commanderBuild.target = nullptr;
				m_commanderBuild.driveGoal = goal;
				m_commanderBuild.stage = 3;
				m_commanderBuild.deadline = now + 10.0f;
				state.siteRetryAt = now + 20.0f; // a refused/aborted drive waits before the next try
				state.nextTick = now + 0.1f;
				RCBOT_DIAG("[RCBOT2] commander-econ factory-site drive userid=%d site=(%.0f %.0f %.0f) goal=(%.0f %.0f %.0f) cv_distance=%.0f\n",
					engine->GetPlayerUserId(m_pEdict), state.site.x, state.site.y, state.site.z, goal.x, goal.y, goal.z,
					(state.site - vehicleOrigin).Length2D());
				return;
			}
		}
		// Blocker 3B: On dense displacement navmeshes (emp_palmbay valley), MaxAreas=128 nav search
		// can miss open ground next to a remote VF for a Repair Pad. Run a budgeted coarse radial
		// ground scan (step=250, <= 3600 HU around nearest VF / CV) before giving up with NO_SPOT.
		if (!haveFirst && !wished && type == Repair)
		{
			Vector padAnchor = vehicleOrigin;
			float bestVfDist = 1.0e9f;
			for (const BuildingInfo& info : buildings)
			{
				if (info.type != VehicleFactory || info.underConstruction)
					continue;
				edict_t* f = engine->PEntityOfEntIndex(info.entity);
				if (f == nullptr || f->IsFree())
					continue;
				const Vector fAt = CBotGlobals::entityOrigin(f);
				const float d = (fAt - vehicleOrigin).Length2D();
				if (EmpiresCommanderEconomy::ShouldIncludePadFallbackCenter(d) && d < bestVfDist)
				{
					bestVfDist = d;
					padAnchor = fAt;
				}
			}
			float padFront = 0.0f;
			const char* padFrontSrc = nullptr;
			FrontYaw(padAnchor, team, padFront, padFrontSrc);
			NearBuildingScan& padScan = s_nearPadScan[team];
			const long long scanBudget = rcbot_empires_factory_site_steps.GetBool() ?
				static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt())) : 0LL;
			const std::vector<Vector> noExcluded;
			const bool havePadResult = padScan.ready && padScan.context.matches(context) &&
				now >= padScan.startedAt && now - padScan.startedAt < 10.0f &&
				padScan.SameInputs(Repair, vehicleOrigin, padAnchor, noExcluded);
			if (!havePadResult)
			{
				StartNearBuildingScan(padScan, context, team, Repair, vehicleOrigin, padAnchor,
					noExcluded, lanes, boxMins, boxMaxs, padFront, 3400, 250, 500, false, now);
				StepNearBuildingScan(padScan, scanBudget, &state.rejectedSpots, now);
				if (!padScan.ready)
					return; // resumed at the top of tickCommanderEconomy, one step per server frame
			}
			padScan.ready = false;
			if (padScan.found)
			{
				at = {padScan.site.x, padScan.site.y, padScan.site.z};
				haveFirst = true;
				haveExitValid = true;
				firstExitValid = at;
				laneFree = true;
				usedRing = 98;
			}
		}
		if (!haveFirst)
		{
			const int failures = ++state.failures[type];
			state.blockedUntil[type] = now + BackoffSeconds(failures);
			if (vfDroppedForNoClearExit && exitSkipped > 0)
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=no-clear-exit exit_skipped=%d failures=%d\n",
					int(type), exitSkipped, failures);
			else
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d search=%s areas=%u queries=%u invalid=%u failures=%d\n",
					int(type), EmpiresSpatial::Name(search.status), search.areasInspected, search.nativeQueries,
					search.invalid, failures);
			return;
		}
		const EmpiresSpatial::Point& fallbackFirst = (directedBuilding && haveExitValid) ? firstExitValid : first.selected.origin;
		if (!laneFree)
		{
			const auto noSpotReason = evalNoSpotReason(fallbackFirst);
			if (noSpotReason == EmpiresCommanderEconomy::NoSpotReason::FactoryReserve)
			{
				// Only spots on the reserved factory site: wait until the factory stands.
				const int failures = ++state.failures[type];
				state.blockedUntil[type] = now + BackoffSeconds(failures);
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=factory-reserve skipped=%d site=(%.0f %.0f %.0f) failures=%d\n",
					int(type), reserveSkipped, state.site.x, state.site.y, state.site.z, failures);
				return;
			}
			if (noSpotReason == EmpiresCommanderEconomy::NoSpotReason::DriveLane)
			{
				const int failures = ++state.failures[type];
				state.blockedUntil[type] = now + BackoffSeconds(failures);
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=drive-lane gap_skipped=%d lane_skipped=%d failures=%d\n",
					int(type), gapSkipped, laneSkipped, failures);
				return;
			}
			if (noSpotReason == EmpiresCommanderEconomy::NoSpotReason::BuildingGap)
			{
				const int failures = ++state.failures[type];
				state.blockedUntil[type] = now + BackoffSeconds(failures);
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=building-gap gap_skipped=%d failures=%d\n",
					int(type), gapSkipped, failures);
				return;
			}
			at = fallbackFirst;
		}
		if (forwardBarracks && type == Barracks)
		{
			const Vector spot(at.x, at.y, at.z);
			if (edict_t* enemy = enemyAtBarracksSpot(spot))
			{
				const int skipLane = laneMode ? laneOf(spot) : 0;
				if (skipLane >= 1 && skipLane <= 3)
					state.laneBarracksRetryAt[skipLane] = now + 20.0f;
				state.forwardBarracksRetryAt = (std::max)(state.forwardBarracksRetryAt, now + 30.0f);
				RCBOT_DIAG("[RCBOT2] commander-econ forward-barracks-skip team=%d reason=enemy-at-spot spot=(%.0f %.0f %.0f) enemy_userid=%d\n",
					team, spot.x, spot.y, spot.z, engine->GetPlayerUserId(enemy));
				return;
			}
		}
		// Forward barracks first (user 2026-11-20): with the nearest own barracks far from the factory
		// spot, buyers spawn there and walk across the map (Palmbay NF: ~6000 around a cliff ring, buyers
		// timed out on the way). Build a barracks beside the spot, not in front of the ramp, then the factory.
		// Only with room for two unfinished buildings (TODO 9.4b): with one Engineer the factory would wait
		// for the half-built barracks (Palmbay BE 20261125-144235: +217 s); then the factory goes first and
		// forward-barracks-after places the barracks beside it once the factory stands.
		if (!wished && type == VehicleFactory && now >= state.forwardBarracksRetryAt)
		{
			const Vector vf(at.x, at.y, at.z);
			float nearestBarracks = 1.0e9f;
			for (const BuildingInfo& info : buildings)
				if (info.type == Barracks)
				{
					edict_t* b = engine->PEntityOfEntIndex(info.entity);
					if (b != nullptr && !b->IsFree())
						nearestBarracks = (std::min)(nearestBarracks, (CBotGlobals::entityOrigin(b) - vf).Length2D());
				}
			if (EmpiresCommanderEconomy::ShouldSwapFactoryForForwardBarracks(
					MaxUnfinished(livingEngineers), resources, kCost[Barracks], kCost[VehicleFactory],
					nearestBarracks, kForwardBarracksDistance))
			{
				state.forwardBarracksRetryAt = now + 90.0f; // one try per site; a refusal falls back to the factory
				const float exitYaw = EmpiresFactoryExitYaw(vf, team, true) * 0.017453293f;
				const Vector exitDir(std::cos(exitYaw), std::sin(exitYaw), 0.0f);
				const Vector side(-exitDir.y, exitDir.x, 0.0f);
				bool found = false;
				Vector spot;
				int inBox = 0, tooFar = 0;
				size_t candidates = 0;
				float bestLen = 1.0e9f;
				// The search keeps at most 8 spots, nearest its centre: centre it beside and behind the factory.
				const Vector centers[3] = {vf - exitDir * 1500.0f, vf + side * 1700.0f, vf - side * 1700.0f};
				for (const Vector& center : centers)
				{
				if (found)
					break;
				EmpiresSpatial::Request request;
				request.origin = {center.x, center.y, center.z};
				request.radius = 1200.0f;
				request.buildingType = int(Barracks);
				request.invalidSkipRadius = kInvalidSkipRadius;
				request.rejectedSpots = &state.rejectedSpots;
				request.now = now;
				const EmpiresSpatial::SearchResult near = EmpiresSpatial::SearchBarracksCandidates(context, request);
				candidates += near.accepted.size();
				for (const auto& candidate : near.accepted)
				{
					const Vector c(candidate.origin.x, candidate.origin.y, candidate.origin.z);
					Vector d = c - vf;
					d.z = 0.0f;
					// Factory frame: box -414..920 along the exit, +-828 across (obb of the placed NF factory),
					// plus the barracks half size (~450) and a 1600 drive lane in front of the ramp.
					const float x = DotProduct(d, exitDir), y = DotProduct(d, side);
					if (x > -414.0f - 450.0f && x < 920.0f + 1600.0f && std::fabs(y) < 828.0f + 450.0f)
					{
						++inBox;
						continue;
					}
					const float len = d.Length();
					if (len > 3000.0f)
					{
						++tooFar;
						continue;
					}
					if (enemyAtBarracksSpot(c) != nullptr)
						continue;
					if (!SelectBuildingExitYawLive(Barracks, team, c, true).hasClearYaw)
						continue;
					if (len < bestLen)
					{
						bestLen = len;
						spot = c;
						found = true;
					}
				}
				}
				RCBOT_DIAG("[RCBOT2] commander-econ forward-barracks team=%d factory=(%.0f %.0f %.0f) nearest_barracks=%.0f "
					"candidates=%zu in_box=%d too_far=%d found=%d spot=(%.0f %.0f %.0f)\n", team, vf.x, vf.y, vf.z, nearestBarracks,
					candidates, inBox, tooFar, found ? 1 : 0, found ? spot.x : 0.0f, found ? spot.y : 0.0f, found ? spot.z : 0.0f);
				if (found)
				{
					type = Barracks;
					at = {spot.x, spot.y, spot.z};
				}
			}
		}
		if (!lanes.empty() || type == Repair)
			RCBOT_DIAG("[RCBOT2] commander-econ lane-check type=%d lanes=%zu checked=%zu ring=%d%s\n", int(type),
				lanes.size(), checked, usedRing, laneFree ? "" : " all-block");
		float yaw = 0.0f;
		if (EmpiresBuildingExit::IsDirectedBuildingType(int(type)))
		{
			const auto finalExit = SelectBuildingExitYawLive(int(type), team, Vector(at.x, at.y, at.z), false);
			if (!finalExit.hasClearYaw)
			{
				if (wished)
				{
					refuseWish("no-clear-exit", "no spot with a clear exit nearby");
					return;
				}
				++exitSkipped;
				const int failures = ++state.failures[type];
				state.blockedUntil[type] = now + BackoffSeconds(failures);
				RCBOT_DIAG("[RCBOT2] commander-econ result=NO_SPOT type=%d reason=no-clear-exit-final exit_skipped=%d failures=%d\n",
					int(type), exitSkipped, failures);
				return;
			}
			yaw = finalExit.chosenYawDeg;
		}
		// Human test 26.11. (rainbowroad, flat ground 256): requested at the ground z, our buildings landed
		// with their origin below it, turrets 14 (world_mins 241.8 against the user's own 255.8) and all
		// other types 10 (origin 246); the user saw every bot building too deep. Lift the request so they
		// sit where a human commander's do. Refineries use the resource point form and are not affected.
		const float lift = !rcbot_empires_commander_build_lift.GetBool() ? 0.0f :
			(type == MgTurret || type == MlTurret) ? 14.0f : 10.0f;
		setCommanderCameraFocus(Vector(at.x, at.y, at.z), 12.0f);
		state.verifyPos = Vector(at.x, at.y, at.z);
		state.verifyHasPos = true;
		snprintf(command, sizeof(command), "emp_build %d %.9g %.9g %.9g %.1f\n", int(type),
			double(at.x), double(at.y), double(at.z + lift), double(yaw));
	}
	if (!EmpiresIsMatchLive())
		return;
	state.verifyBefore = allBuildings;
	state.verifyType = int(type);
	state.verifyResources = resources;
	state.verifyAt = now + kVerifyDelay;
	state.verifyPending = true;
	state.wishVerify = wished;
	if (wished)
	{
		state.wish = wish;
		wishes.Remove(wish.userId);
	}
	RCBOT_DIAG("[RCBOT2] commander-econ submit type=%d cmd=%s", int(type), command);
	helpers->ClientCommand(m_pEdict, command);
}

void CBotEmpires::requestCommanderYieldTest(int team)
{
	if (team == 2 || team == 3)
		s_testYieldRequest[team] = true;
}

// Heading toward the front from a spot (see FrontYaw), for Engineer turret placement.
bool EmpiresFrontYaw(const Vector& at, int team, float& yaw)
{
	const char* source = nullptr;
	return FrontYaw(at, team, yaw, source);
}

// Team pool for other modules (vehicle purchase diagnostics, TODO 5.5a).
bool EmpiresTeamResources(int team, float& resources)
{
	return ReadTeamResources(team, resources);
}

// Research state for the match-flow telemetry (MATCH_FLOW.md). allDone also with emp_sv_research_complete 1.
bool EmpiresReadResearchState(int team, int& active, bool& paused, bool& building, bool& vfDone, bool& allDone)
{
	static ConVar* researchComplete = g_pCVar != nullptr ? g_pCVar->FindVar("emp_sv_research_complete") : nullptr;
	if (researchComplete != nullptr && researchComplete->GetBool())
	{
		active = 0;
		paused = false;
		building = true;
		vfDone = allDone = true;
		return true;
	}
	TeamResearch research;
	if (!ReadTeamResearch(team, research))
		return false;
	active = research.active;
	paused = research.paused;
	building = research.building;
	vfDone = research.done[kResearchVehicleFactory];
	const int cvarDoc = rcbot_empires_research_doctrine.GetInt();
	const int checkDoc = (cvarDoc >= 0 && cvarDoc <= 3) ? cvarDoc : 1;
	allDone = NextResearch(research.done, true, 1.0e9f, checkDoc) == 0;
	return true;
}

// Adds delta to the team pool like emp_give_resources / InputModifyNFResources (0x647610 /
// 0x647530: ledger +0x30 += x; their history entry at +0x44 is skipped). Not below 0.
bool EmpiresModifyTeamResources(int team, float delta)
{
	if (!EmpiresBinaryOffsetsTrusted())
		return false;
	// CEmpTeam is never a player slot; a client slot punted while the server hibernated keeps a
	// dangling networkable (crash in ReadTeamTickets on wake-up, run 20261126-114539).
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetNetworkable() == nullptr)
			continue;
		ServerClass* serverClass = e->GetNetworkable()->GetServerClass();
		if (serverClass == nullptr || std::strcmp(serverClass->GetName(), "CEmpTeam") != 0)
			continue;
		char* raw = const_cast<char*>(RawEntity(e));
		if (raw == nullptr || *reinterpret_cast<const int*>(raw + 0x3a8) != team)
			continue;
		char* ledger = *reinterpret_cast<char**>(raw + 0x3b4);
		if (ledger == nullptr)
			return false;
		float& pool = *reinterpret_cast<float*>(ledger + 0x30);
		if (!(pool >= 0.0f && pool < 1.0e7f) || pool + delta < 0.0f)
			return false;
		pool += delta;
		return true;
	}
	return false;
}

void EmpiresCommanderVoteLevelReset()
{
	for (int i = 0; i < 4; ++i)
		s_commVoteState[i].Reset();
	s_playerManagerEntIndex = -1;
	s_playerManagerSerial = -1;
}

void EmpiresTickCommanderVote()
{
	if (engine == nullptr || gpGlobals == nullptr || helpers == nullptr || playerinfomanager == nullptr)
		return;

	EmpiresCommanderVote::PhaseState phase;
	phase.autoCommanderEnabled = rcbot_empires_auto_commander.GetBool();
	phase.voteFeatureEnabled = rcbot_empires_commander_vote.GetBool();
	phase.preferEngineer = rcbot_empires_commander_engineer.GetBool();
	phase.now = gpGlobals->curtime;
	EmpiresReadCommanderVotePhase(
		phase.phaseKnown, phase.gamePhase,
		phase.commanderExistsKnown, phase.commanderExists,
		phase.voteRemainingSec);

	// Fast exit when not in pre-round commander voting (and cleanly reset vote state).
	if (!EmpiresCommanderVote::IsActiveCommanderVotePhase(phase))
	{
		for (int team = 2; team <= 3; ++team)
		{
			if (s_commVoteState[team].designatedEntIndex != 0 || s_commVoteState[team].botVoteCount != 0)
				s_commVoteState[team].Reset();
		}
		return;
	}

	const int* wantsArr = FindPlayerManagerWantsCommandArray();
	phase.wantsCommandKnown = (wantsArr != nullptr);
	const int maxClients = (std::min)(gpGlobals->maxClients, EmpiresCommanderVote::kMaxTeamPlayers);

	for (int team = 2; team <= 3; ++team)
	{
		phase.humanHoldoffActive = EmpiresIsCommVoteOutHoldoff(team, gpGlobals->curtime) ||
			(engine->Time() < s_humanCommanderUntil[team]);
		edict_t* teamCv = FindTeamCommandVehicleEdict(team);
		const int teamCvIdx = teamCv != nullptr ? engine->IndexOfEdict(teamCv) : -1;

		EmpiresCommanderVote::PlayerInfo players[EmpiresCommanderVote::kMaxTeamPlayers];
		int count = 0;
		for (int idx = 1; idx <= maxClients && count < EmpiresCommanderVote::kMaxTeamPlayers; ++idx)
		{
			edict_t* p = engine->PEntityOfEntIndex(idx);
			if (p == nullptr || p->IsFree())
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(p);
			if (info == nullptr || !info->IsConnected() || info->IsHLTV())
				continue;
			if (CClassInterface::getTeam(p) != team)
				continue;

			EmpiresCommanderVote::PlayerInfo& slot = players[count++];
			slot = EmpiresCommanderVote::PlayerInfo();
			slot.entIndex = idx;
			slot.userId = engine->GetPlayerUserId(p);
			slot.isHuman = EmpiresIsHuman(p);
			slot.isEngibot = !slot.isHuman && EmpiresIsEngibot(p);
			slot.wantsCommand = wantsArr != nullptr && wantsArr[idx] != 0;
			bool isCmd = false;
			slot.isCommander = CEmpiresMod::readCommanderFlag(p, isCmd) && isCmd;
			slot.inCommandVehicle = (teamCvIdx > 0 && EmpiresVehiclePlayerVehicle(nullptr, p) == teamCvIdx);
			if (!slot.isHuman)
			{
				if (CBot* rawBot = CBots::getBotPointer(p))
				{
					CBotEmpires* empBot = static_cast<CBotEmpires*>(rawBot);
					int cls = empBot->empiresPlannedClass();
					if (cls < EMP_CLASS_SCOUT || cls > EMP_CLASS_ENGINEER)
					{
						if (empBot->isEmpiresEngineerClass())
							cls = EMP_CLASS_ENGINEER;
						else
							cls = -1;
					}
					slot.classId = cls;
				}
			}
		}

		const EmpiresCommanderVote::TeamVotePlan plan =
			EmpiresCommanderVote::EvaluateTeamVote(phase, players, count, s_commVoteState[team]);

		for (int i = 0; i < plan.commandCount; ++i)
		{
			const EmpiresCommanderVote::VoteCommand& cmd = plan.commands[i];
			edict_t* actor = engine->PEntityOfEntIndex(cmd.actorEntIndex);
			if (actor == nullptr || actor->IsFree() || EmpiresIsHuman(actor))
				continue;
			const int actorUid = engine->GetPlayerUserId(actor);
			if (cmd.kind == EmpiresCommanderVote::VoteCommand::Kind::OptIn)
			{
				helpers->ClientCommand(actor, "emp_commander_vote_add_in\n");
				RCBOT_DIAG("[RCBOT2] commander-vote opt-in team=%d userid=%d ent=%d rem=%.1f\n",
					team, actorUid, cmd.actorEntIndex, phase.voteRemainingSec);
			}
			else if (cmd.kind == EmpiresCommanderVote::VoteCommand::Kind::OptOut)
			{
				helpers->ClientCommand(actor, "emp_commander_vote_drop_out\n");
				RCBOT_DIAG("[RCBOT2] commander-vote opt-out team=%d userid=%d ent=%d reason=%s\n",
					team, actorUid, cmd.actorEntIndex,
					plan.humanHasPriority ? "human-priority" : "reassign-or-disabled");
			}
			else if (cmd.kind == EmpiresCommanderVote::VoteCommand::Kind::CastVote && cmd.targetEntIndex > 0)
			{
				char buf[64];
				snprintf(buf, sizeof(buf), "emp_commander_vote %d\n", cmd.targetEntIndex);
				helpers->ClientCommand(actor, buf);
				RCBOT_DIAG("[RCBOT2] commander-vote cast team=%d voter_uid=%d voter_ent=%d target_ent=%d\n",
					team, actorUid, cmd.actorEntIndex, cmd.targetEntIndex);
			}
		}
	}
}

void EmpiresCommanderEconomyLevelReset()
{
	EmpiresTeamEconomy::Reset();
	EmpiresCommanderVoteLevelReset();
	for (int i = 0; i < 4; i++)
	{
		s_humanCommanderUntil[i] = 0.0f;
		s_testYieldRequest[i] = false;
		s_cvHome[i] = Vector();
		s_cvHomeVehicle[i] = 0;
		s_lastCommanderUserId[i] = 0;
		s_nearFactoryScan[i] = NearBuildingScan();
		s_nearPadScan[i] = NearBuildingScan();
		s_remoteFactoryScan[i] = RemoteFactoryScan();
	}
}
