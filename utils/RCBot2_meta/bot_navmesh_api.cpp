/* Minimal production-facing NavMesh path API for RCBot2. */
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include "bot_navmesh_api.h"
#include "bot_navmesh_perf_logic.h"
#include "bot_navmesh_stuck_block.h"
#include "bot_empires_doors.h"
#include "bot_empires_building_exit.h"
#include "bot_empires_vehicle_clearance.h"
#include "bot_empires_vehicle_context_steer.h"
#include "bot_empires_vehicle_corridor.h"
#include "bot_empires_vehicle_gate_wall.h"
#include "bot_navmesh_spread.h"
#include "bot_empires_vehicle_highway.h"
#include "bot_empires_vehicle_quarantine.h"

extern const EmpiresVehicleQuarantine::QuarantinedVehicleRegistry& EmpiresGetVehicleQuarantineRegistry();
extern void EmpiresRefreshVehicleQuarantineLive(float now);

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "eiface.h"
#include "edict.h"
#include "engine/IEngineTrace.h"
#include "engine/ICollideable.h"
#include "convar.h"

// Fixed extra cost per vehicle-narrow area: the per-distance factor alone made short gaps (gate pillars,
// emp_crossroads be_gate1 east/centre lanes, 20261124-205837) cheaper than the wide lane next to them.
ConVar rcbot_empires_vehicle_wall_clearance("rcbot_empires_vehicle_wall_clearance", "1", 0,
	"Shift vehicle route points sideways away from world walls closer than half the vehicle width");
ConVar rcbot_empires_nav_detour_fast("rcbot_empires_nav_detour_fast", "1", 0,
	"1 = building detour planning evaluates grid cells on demand, shares them per building for 15 s, searches the start cell only near the entry and runs A* to the first exit (same choice as 0); 0 = old full-grid planning; 2 = plan both, use the fast one, log nav-detour-compare");
ConVar rcbot_empires_vehicle_narrow_cost("rcbot_empires_vehicle_narrow_cost", "1500", 0,
	"Fixed route cost per navmesh area too narrow for the vehicle (0 = old per-distance penalty only)");
#include "engine/IStaticPropMgr.h"
#include "collisionutils.h"
#include "cmodel.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"
#include "bot_empires_doors.h"
#include "bot_empires_wreck_clear.h"
#include "bot_navigation_experience.h"
#include "navmesh/nav_mesh/nav_mesh.h"
#include "navmesh/nav_mesh/nav_pathfind.h"
#include "navmesh/nav_mesh/nav_ladder.h"
#include "bot_getprop.h"
#include "filesystem.h"
#include "bot_cvars.h"
extern IFileSystem* filesystem;
extern IStaticPropMgrServer* staticpropmgr;

CNavMesh *TheNavMesh = nullptr;

// The Empires server does not export these SDK collision helpers to plugin
// DSOs. The navmesh spike only needs their local geometry behavior; keeping
// the definitions here avoids depending on private server symbols.
float IntersectRayWithTriangle(const Ray_t &ray, const Vector &v1,
	const Vector &v2, const Vector &v3, bool oneSided)
{
	const Vector edge1 = v2 - v1;
	const Vector edge2 = v3 - v1;
	const Vector pvec = CrossProduct(ray.m_Delta, edge2);
	const float determinant = DotProduct(edge1, pvec);

	if (oneSided && determinant <= 0.0f)
		return -1.0f;
	if (std::fabs(determinant) < 1e-6f)
		return -1.0f;

	const float inverseDeterminant = 1.0f / determinant;
	const Vector tvec = ray.m_Start - v1;
	const float u = DotProduct(tvec, pvec) * inverseDeterminant;
	if (u < 0.0f || u > 1.0f)
		return -1.0f;

	const Vector qvec = CrossProduct(tvec, edge1);
	const float v = DotProduct(ray.m_Delta, qvec) * inverseDeterminant;
	if (v < 0.0f || u + v > 1.0f)
		return -1.0f;

	const float distance = DotProduct(edge2, qvec) * inverseDeterminant;
	return distance < 0.0f || distance > 1.0f ? -1.0f : distance;
}

bool IsBoxIntersectingBox(const Vector &boxMin1, const Vector &boxMax1,
	const Vector &boxMin2, const Vector &boxMax2)
{
	return !(boxMin1.x > boxMax2.x || boxMax1.x < boxMin2.x
		|| boxMin1.y > boxMax2.y || boxMax1.y < boxMin2.y
		|| boxMin1.z > boxMax2.z || boxMax1.z < boxMin2.z);
}

namespace
{
bool s_loadAttempted = false;

// Connected components of the walkable graph (infantry rules, undirected).
// The generator also seeds at CVs, barracks and resource points, which leaves
// isolated islands; GetNearestNavArea may return one of them.
bool s_componentsValid = false;
unsigned s_componentAreaCount = 0;
std::unordered_map<unsigned, int> s_areaComponent;
std::unordered_map<unsigned, int> s_areaDenseIdx;
RCBotNavPerf::DirectedMainReachability s_directedReach;
RCBotNavPerf::DirectedMainReachability s_vehicleDirectedReach;
bool s_vehicleClearanceValid = false;
unsigned s_vehicleClearanceAreaCount = 0;
std::size_t s_vehicleClearancePropCount = 0;
std::vector<float> s_areaVehicleClearanceVec;
std::vector<float> s_areaTerrainHighwayBaseVec;
std::vector<std::uint8_t> s_areaOnRoadOverlayVec;
bool s_mapHasRoadOverlayNetwork = false;
std::set<std::pair<unsigned, unsigned>> s_loggedIslandSnaps;
std::set<std::pair<unsigned, unsigned>> s_crouchJumpRescueEdges;

void ResetNavComponents()
{
	s_componentsValid = false;
	s_componentAreaCount = 0;
	s_areaComponent.clear();
	s_areaDenseIdx.clear();
	s_directedReach = RCBotNavPerf::DirectedMainReachability{};
	s_vehicleDirectedReach = RCBotNavPerf::DirectedMainReachability{};
	s_vehicleClearanceValid = false;
	s_vehicleClearanceAreaCount = 0;
	s_vehicleClearancePropCount = 0;
	s_areaVehicleClearanceVec.clear();
	s_areaTerrainHighwayBaseVec.clear();
	s_areaOnRoadOverlayVec.clear();
	s_mapHasRoadOverlayNetwork = false;
	s_loggedIslandSnaps.clear();
	s_crouchJumpRescueEdges.clear();
}

void AppendPoint(RCBotNavMesh::Path &path, const Vector &point)
{
	if (!path.points.empty() &&
		(path.points.back() - point).LengthSqr() <= 24.0f * 24.0f)
		return;
	path.points.push_back(point);
}

Vector InsetPortalPoint(const CNavArea *area, const Vector &portalPoint,
	float maxInset, NavDirType direction = NUM_DIRECTIONS,
	bool preserveLateral = false)
{
	if (area == nullptr)
		return portalPoint;

	// When crossing a JumpConnector-stitched gap (e.g. 50 HU across a window sill),
	// portalPoint sits on the source area's edge outside `area`. Snap onto `area`'s
	// entry edge first so the inset advances inside the destination floor rather
	// than clamping back to 0 HU on the outer ledge lip.
	Vector entry = portalPoint;
	if (!area->Contains(entry))
		area->GetClosestPointOnArea(portalPoint, &entry);
	if (preserveLateral)
	{
		if (direction == EAST || direction == WEST)
			entry.y = portalPoint.y;
		else if (direction == NORTH || direction == SOUTH)
			entry.x = portalPoint.x;
	}

	// Only step strictly perpendicular to the portal on verified two-sided narrow
	// doorways (`preserveLateral == true`), where pulling toward a large asymmetric
	// room's center would yank the exit point sideways into the doorframe jamb. On
	// general corners and drops (`preserveLateral == false`), keep stepping toward
	// `area->GetCenter()` so corner-clamped portal points pull inward clear of walls.
	if (preserveLateral && direction < NUM_DIRECTIONS)
	{
		const float spanAlong = (direction == NORTH || direction == SOUTH)
			? area->GetSizeY()
			: area->GetSizeX();
		if (spanAlong > 1.0f)
		{
			const float inset = (std::min)(maxInset, 0.5f * spanAlong);
			Vector point = entry;
			AddDirectionVector(&point, direction, inset);
			point.z = area->GetZ(point);
			return point;
		}
	}

	Vector towardCenter = area->GetCenter() - entry;
	towardCenter.z = 0.0f;
	const float distance = towardCenter.Length2D();
	if (distance <= 1.0f)
	{
		entry.z = area->GetZ(entry);
		return entry;
	}

	// ComputeClosestPointInPortal deliberately returns a point on the shared
	// edge. Move only one generation step into the destination area so a
	// player hull does not have to turn while straddling that edge.
	const float inset = (std::min)(maxInset, 0.5f * distance);
	Vector point = entry + towardCenter * (inset / distance);
	point.z = area->GetZ(point);
	if (area->Contains(point))
		return point;

	// The area is narrower than the fixed inset. Its center can be far along a
	// long strip, so stay at the nearest point of the area to the portal.
	Vector closest;
	area->GetClosestPointOnArea(point, &closest);
	closest.z = area->GetZ(closest);
	return closest;
}

}

extern NavAreaVector TheNavAreas;
extern IEngineTrace *enginetrace;
extern IVEngineServer *engine;
extern CGlobalVars *gpGlobals;
extern IServerGameEnts *servergameents;

namespace RCBotNavMesh
{
// Area links that the mesh has but the world does not (a bot hit worldspawn
// there and could not move on). Valid for the loaded map only.
std::set<std::pair<unsigned, unsigned>> s_blockedEdges;
std::map<std::pair<unsigned, unsigned>, float> s_timedBlockedEdges; // until gpGlobals->curtime
// Links temporarily blocked for infantry by a transient vehicle (soft cost penalty, never blocks vehicles).
std::map<std::pair<unsigned, unsigned>, float> s_infantryBlockedEdges;
// Links permanently blocked for infantry only (e.g. <20 HU steep pedestrian curbs where infantry has
// on_ground=0 and cannot jump, while vehicles roll right over them; never closes vehicle base gates).
std::set<std::pair<unsigned, unsigned>> s_infantryPermanentBlockedEdges;
// Etappe C2: Detour-proven observed infantry stuck edges. Strictly excluded in infantry A* Pass 1,
// allowed with steep fallback penalty in Pass 2 if a proven detour later closes, and cleared on
// LevelInit / LevelShutdown / CNavMesh::m_meshRevision changes.
RCBotNavStuckBlock::ObservedInfantryEdgeRegistry s_observedInfantryEdges;
// Links a vehicle got stuck on (infantry may still use them). When minHeight > 0,
// the block is height-scoped (low-clearance overhang) so shorter chassis like Jeeps keep passing.
struct VehicleEdgeBlock
{
	float expireAt = 0.0f;
	float minHeight = 0.0f;
};
std::map<std::pair<unsigned, unsigned>, VehicleEdgeBlock> s_vehicleBlockedEdges;
// Areas whose water reaches head height (a player there swims and can drown; palmbay
// flag 131: bots drowned on a route over the sea floor). Flat area-ID vector (-1 = unknown).
std::vector<float> s_waterDepthVec;
// Flat area-ID vector of AreaInclineTan (-1 = unknown), cached once per map.
std::vector<float> s_areaInclineVec;
// Flat area-ID vector of static worldspawn ceiling clearance above area floor (-1 = unknown), cached once per map.
std::vector<float> s_areaCeilingClearanceVec;
// Areas where a vehicle of a given width bucket (20-HU steps) does not fit on the mesh around the
// area centre: flat area-ID byte vectors (-1 = unknown, 0 = wide, 1 = narrow) per width bucket.
std::unordered_map<int, std::vector<signed char>> s_vehicleNarrowByBucket;
// Generation-stamped flat arrays for BuildVehiclePath occupied & hot-zone lookups (O(1) per edge).
std::vector<unsigned> s_vehOccupiedGen;
unsigned s_vehOccupiedEpoch = 0;
std::vector<unsigned> s_vehHotGen;
std::vector<float> s_vehHotVal;
unsigned s_vehHotEpoch = 0;
constexpr float kWaterDepthStep = 8.0f;
constexpr float kWaterDepthMax = 256.0f;

void SyncNavCachesToMeshRevision();

// Water depth over the area's floor at its centre, in kWaterDepthStep steps (0 = dry).
float AreaWaterDepth(CNavArea* area)
{
	SyncNavCachesToMeshRevision();
	if (area == nullptr || !area->IsUnderwater() || enginetrace == nullptr)
		return 0.0f;
	const unsigned id = area->GetID();
	if (static_cast<std::size_t>(id) < s_waterDepthVec.size() && s_waterDepthVec[id] >= 0.0f)
		return s_waterDepthVec[id];
	const Vector floor = area->GetCenter();
	float depth = kWaterDepthStep;
	while (depth < kWaterDepthMax &&
		(enginetrace->GetPointContents(floor + Vector(0, 0, depth + kWaterDepthStep)) & MASK_WATER) != 0)
		depth += kWaterDepthStep;
	if (static_cast<std::size_t>(id) >= s_waterDepthVec.size())
		s_waterDepthVec.resize(static_cast<std::size_t>(id) + 256u, -1.0f);
	s_waterDepthVec[id] = depth;
	return depth;
}

bool AreaDeepWater(CNavArea* area)
{
	return AreaWaterDepth(area) >= 64.0f;
}

// Etappe B3: Unbuilt emp_eng_map_brush entity indices currently blocking unsupported nav areas.
std::unordered_set<int> s_mapBrushUnbuiltBlocked;

unsigned s_blockGeneration = 0;
unsigned s_vehicleBlockGen = 0;
unsigned s_mapBrushBuiltGen = 0;
unsigned s_vehicleObstacleRemovedGen = 0;
std::unordered_set<std::uint64_t> s_knownVehicleObstacles;
int s_knownVehicleObstaclesTick = -1;
std::uint64_t s_cachedVehicleNavWorldEpoch = 1ULL;
std::uint64_t s_syncedMeshRevision = 0ULL;

void ResetWave5NavCaches();

void ClearStaticAreaCaches()
{
	s_waterDepthVec.clear();
	s_areaInclineVec.clear();
	s_areaCeilingClearanceVec.clear();
	s_vehicleNarrowByBucket.clear();
	s_vehOccupiedGen.clear();
	s_vehOccupiedEpoch = 0;
	s_vehHotGen.clear();
	s_vehHotVal.clear();
	s_vehHotEpoch = 0;
}

// Synchronize all derived nav caches (Etappe B3, P0-b, P1-a) whenever the
// underlying CNavMesh is reloaded (nav_load), generated, or edited in place.
void SyncNavCachesToMeshRevision()
{
	if (TheNavMesh == nullptr)
		return;
	const std::uint64_t rev = static_cast<std::uint64_t>(TheNavMesh->GetMeshRevision());
	if (rev == s_syncedMeshRevision)
		return;
	s_syncedMeshRevision = rev;
	s_observedInfantryEdges.SyncToMeshRevision(rev);
	ResetNavComponents();
	ClearStaticAreaCaches();
	ResetWave5NavCaches();
	++s_blockGeneration;
	++s_vehicleBlockGen;
}

unsigned BlockGeneration()
{
	return s_blockGeneration;
}

void BlockEdge(unsigned fromAreaId, unsigned toAreaId, const float seconds, const bool learned)
{
	if (learned)
		++s_blockGeneration;
	if (seconds > 0.0f && gpGlobals != nullptr)
		s_timedBlockedEdges[{fromAreaId, toAreaId}] = gpGlobals->curtime + seconds;
	else
		s_blockedEdges.insert({fromAreaId, toAreaId});
}

bool BlockEdgeNearestOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId, const float seconds)
{
	if (!NearestEdgeOnPath(position, areaIds, fromAreaId, toAreaId))
		return false;
	BlockEdge(fromAreaId, toAreaId, seconds);
	return true;
}

int OpenExitCount(const unsigned areaId, const unsigned exceptToAreaId)
{
	if (!IsLoaded())
		return 0;
	SyncNavCachesToMeshRevision();
	CNavArea *area = TheNavMesh->GetNavAreaByID(areaId);
	if (area == nullptr)
		return 0;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	int open = 0;
	for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
		for (int k = 0; k < area->GetAdjacentCount(static_cast<NavDirType>(dir)); ++k)
		{
			CNavArea *other = area->GetAdjacentArea(static_cast<NavDirType>(dir), k);
			if (other == nullptr || other->GetID() == exceptToAreaId)
				continue;
			const std::pair<unsigned, unsigned> key{areaId, other->GetID()};
			if (s_blockedEdges.count(key) != 0 || s_infantryPermanentBlockedEdges.count(key) != 0)
				continue;
			if (s_observedInfantryEdges.IsActive(areaId, other->GetID(), now))
				continue;
			const auto timed = s_timedBlockedEdges.find(key);
			if (timed != s_timedBlockedEdges.end() && gpGlobals != nullptr && now < timed->second)
				continue;
			++open;
		}
	return open;
}

bool NearestEdgeOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId)
{
	if (!IsLoaded())
		return false;
	float best = (std::numeric_limits<float>::max)();
	std::size_t bestIndex = areaIds.size();
	for (std::size_t i = 0; i + 1 < areaIds.size(); ++i)
	{
		CNavArea *area = TheNavMesh->GetNavAreaByID(areaIds[i]);
		if (area == nullptr)
			continue;
		Vector closest;
		area->GetClosestPointOnArea(position, &closest);
		const float distance = (closest - position).Length();
		if (distance < best)
		{
			best = distance;
			bestIndex = i;
		}
	}
	// Only a nearby area can be the one the bot is stuck on.
	if (bestIndex >= areaIds.size() || best > 64.0f)
		return false;
	fromAreaId = areaIds[bestIndex];
	toAreaId = areaIds[bestIndex + 1];
	return true;
}

void BlockInfantryEdge(unsigned fromAreaId, unsigned toAreaId, const float seconds)
{
	if (seconds > 0.0f && gpGlobals != nullptr)
		s_infantryBlockedEdges[{fromAreaId, toAreaId}] = gpGlobals->curtime + seconds;
}

bool BlockInfantryEdgeNearestOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId, const float seconds)
{
	if (!IsLoaded())
		return false;
	float best = (std::numeric_limits<float>::max)();
	std::size_t bestIndex = areaIds.size();
	for (std::size_t i = 0; i + 1 < areaIds.size(); ++i)
	{
		CNavArea *area = TheNavMesh->GetNavAreaByID(areaIds[i]);
		if (area == nullptr)
			continue;
		Vector closest;
		area->GetClosestPointOnArea(position, &closest);
		const float distance = (closest - position).Length();
		if (distance < best)
		{
			best = distance;
			bestIndex = i;
		}
	}
	if (bestIndex >= areaIds.size() || best > 96.0f)
		return false;
	fromAreaId = areaIds[bestIndex];
	toAreaId = areaIds[bestIndex + 1];
	BlockInfantryEdge(fromAreaId, toAreaId, seconds);
	return true;
}

// Slab test of the segment a->b against the box.
static bool SegmentCrossesBox(const Vector &a, const Vector &b, const Vector &mins, const Vector &maxs)
{
	float t0 = 0.0f, t1 = 1.0f;
	for (int axis = 0; axis < 3; ++axis)
	{
		const float d = b[axis] - a[axis];
		if (std::fabs(d) < 1e-4f)
		{
			if (a[axis] < mins[axis] || a[axis] > maxs[axis])
				return false;
			continue;
		}
		float ta = (mins[axis] - a[axis]) / d, tb = (maxs[axis] - a[axis]) / d;
		if (ta > tb)
			std::swap(ta, tb);
		t0 = (std::max)(t0, ta);
		t1 = (std::min)(t1, tb);
		if (t0 > t1)
			return false;
	}
	return true;
}

int BlockEdgesBehindBox(const Vector &from, const Vector &mins, const Vector &maxs, const float seconds,
	const bool keepLastExit, const int keepFromArea)
{
	if (!IsLoaded())
		return 0;
	// From inside the box every segment to a portal "crosses" it, so every link of every
	// overlapped area would be blocked, the way back too (as_escort barricade 346, rotated
	// plank with a 350x545 box: bot inside it, no-path to anything for 60 s).
	if (from.x >= mins.x && from.x <= maxs.x && from.y >= mins.y && from.y <= maxs.y)
		return 0;
	// One generated area can lie under a closed door, half on each side (as_escort
	// gate 228: area 39 x=[-750 -225], gate near x=-300). A bot in the outer strip then
	// plans 39->2, 39->269, ... straight through the gate, and no link crosses the box.
	// Block the links of such areas whose shared edge lies behind the door seen from 'from'.
	const Vector lift(0, 0, 20);
	Extent query;
	query.lo = Vector(mins.x, mins.y, mins.z - 20.0f);
	query.hi = Vector(maxs.x, maxs.y, maxs.z);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	int count = 0;
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr || (keepFromArea >= 0 && area->GetID() == static_cast<unsigned>(keepFromArea)))
			continue;
		const Vector &nw = area->GetCorner(NORTH_WEST);
		const Vector &se = area->GetCorner(SOUTH_EAST);
		const float topZ = (std::max)(nw.z, se.z) + 20.0f;
		if (se.x < mins.x || nw.x > maxs.x || se.y < mins.y || nw.y > maxs.y ||
			topZ < mins.z || (std::min)(nw.z, se.z) > maxs.z)
			continue;
		for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
			for (int k = 0; k < area->GetAdjacentCount(static_cast<NavDirType>(dir)); ++k)
			{
				CNavArea *other = area->GetAdjacentArea(static_cast<NavDirType>(dir), k);
				if (other == nullptr)
					continue;
				Vector portal;
				float halfWidth = 0.0f;
				area->ComputePortal(other, static_cast<NavDirType>(dir), &portal, &halfWidth);
				if (!SegmentCrossesBox(from + lift, portal + lift, mins, maxs))
					continue;
				if (RCBotNavStuckBlock::ShouldKeepLastExitOnBoxBlock(
					keepLastExit, OpenExitCount(area->GetID(), other->GetID())))
					continue;
				BlockEdge(area->GetID(), other->GetID(), seconds);
				++count;
			}
	}
	return count;
}

// Wave 2 (Stufe 2): ALL solid engineer walls taller than 52 HU (finished OR unfinished)
// are detoured for infantry (and > 18 HU for vehicles), while the specific wall entity(s)
// an engineer is actively building/repairing are exempted in CollectSolidBuildings.
// An unfinished wall stands partly in the ground and rises with its health, so the model box (271-355 high)
// says nothing about the obstacle. Measure the collision top over the world floor at three points.
float EngineerWallHeight(edict_t *edict)
{
	if (edict == nullptr || edict->IsFree() || enginetrace == nullptr || engine == nullptr ||
		edict->GetIServerEntity() == nullptr || edict->GetCollideable() == nullptr)
		return -1.0f;
	struct Entry
	{
		int serial = -1;
		float originZ = 0.0f;
		float topZ = 0.0f;
		float height = -1.0f;
	};
	static std::unordered_map<int, Entry> s_cache;
	const int index = engine->IndexOfEdict(edict);
	ICollideable *collideable = edict->GetCollideable();
	Vector mins(0, 0, 0), maxs(0, 0, 0);
	collideable->WorldSpaceSurroundingBounds(&mins, &maxs);
	const Vector origin = collideable->GetCollisionOrigin();
	Entry &entry = s_cache[index];
	const int serial = static_cast<int>(edict->m_NetworkSerialNumber);
	if (entry.serial == serial && std::fabs(entry.originZ - origin.z) < 1.0f && std::fabs(entry.topZ - maxs.z) < 1.0f)
		return entry.height;
	entry.serial = serial;
	entry.originZ = origin.z;
	entry.topZ = maxs.z;
	entry.height = -1.0f;
	const float yaw = DEG2RAD(collideable->GetCollisionAngles().y);
	const Vector along(-std::sin(yaw), std::cos(yaw), 0.0f); // a piece is long along its local Y (0..256: origin at one end)
	const float start = collideable->OBBMins().y, length = collideable->OBBMaxs().y - start;
	CTraceFilterWorldOnly world;
	for (const float part : {0.2f, 0.5f, 0.8f})
	{
		const float offset = start + length * part;
		const Vector at(origin.x + along.x * offset, origin.y + along.y * offset, 0.0f);
		Ray_t down;
		down.Init(Vector(at.x, at.y, maxs.z + 16.0f), Vector(at.x, at.y, mins.z - 16.0f),
			Vector(-12.0f, -12.0f, 0.0f), Vector(12.0f, 12.0f, 1.0f));
		trace_t top, floor;
		enginetrace->ClipRayToEntity(down, MASK_PLAYERSOLID, edict->GetIServerEntity(), &top);
		if (top.startsolid || top.fraction >= 1.0f)
			continue;
		down.Init(Vector(at.x, at.y, maxs.z + 16.0f), Vector(at.x, at.y, mins.z - 16.0f));
		enginetrace->TraceRay(down, MASK_PLAYERSOLID_BRUSHONLY, &world, &floor);
		if (floor.startsolid || floor.fraction >= 1.0f)
			continue;
		float ground = floor.endpos.z;
		// On a slope a jump from the lower side has to clear more than the height above the wall's own foot.
		const Vector across(std::cos(yaw), std::sin(yaw), 0.0f);
		for (const float side : {collideable->OBBMins().x - 24.0f, collideable->OBBMaxs().x + 24.0f})
		{
			trace_t beside;
			const Vector foot = at + across * side;
			down.Init(Vector(foot.x, foot.y, floor.endpos.z + 48.0f), Vector(foot.x, foot.y, floor.endpos.z - 64.0f));
			enginetrace->TraceRay(down, MASK_PLAYERSOLID_BRUSHONLY, &world, &beside);
			if (!beside.startsolid && beside.fraction < 1.0f)
				ground = (std::min)(ground, beside.endpos.z);
		}
		entry.height = (std::max)(entry.height, top.endpos.z - ground);
	}
	return entry.height;
}

// The hull stops half a hull in front of the wall, so a ray at its centre missed every wall (the old code then took
// the model box, 200+, and no bot ever jumped). Walls also stand in and right behind each other: take the highest.
float EngineerWallTopAhead(const Vector &hullAt, const Vector &dir, float feetZ)
{
	class WallsOnly : public CTraceFilter
	{
	public:
		bool ShouldHitEntity(IHandleEntity *entity, int) override
		{
			IServerUnknown *unknown = static_cast<IServerUnknown *>(entity);
			CBaseEntity *base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			edict_t *e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
			return e != nullptr && !e->IsFree() && RCBotNavStuckBlock::IsEngineerWallClass(e->GetClassName());
		}
		TraceType_t GetTraceType() const override { return TRACE_ENTITIES_ONLY; }
	} walls;
	constexpr float kUp = 160.0f; // a full wall: startsolid or a hit far above the jump limit
	const Vector at = hullAt + dir * 18.0f; // the landing hull reaches 4 to 32 past the wall face
	Ray_t down;
	down.Init(Vector(at.x, at.y, feetZ + kUp), Vector(at.x, at.y, feetZ), Vector(-14.0f, -14.0f, 0.0f), Vector(14.0f, 14.0f, 1.0f));
	trace_t hit;
	enginetrace->TraceRay(down, MASK_PLAYERSOLID, &walls, &hit);
	if (hit.startsolid)
		return feetZ + kUp;
	return hit.fraction < 1.0f ? hit.endpos.z : -1.0e9f;
}

bool IsSolidTallEngineerWall(edict_t *edict, bool forVehicle)
{
	if (edict == nullptr || edict->IsFree())
		return false;
	ICollideable *collideable = edict->GetCollideable();
	if (collideable == nullptr || collideable->GetSolid() == SOLID_NONE ||
		(collideable->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
		return false;
	Vector mins(0, 0, 0), maxs(0, 0, 0);
	collideable->WorldSpaceSurroundingBounds(&mins, &maxs);
	const Vector origin = collideable->GetCollisionOrigin();
	const float measured = EngineerWallHeight(edict);
	const float height = measured >= 0.0f ? measured : (std::max)(maxs.z - mins.z, maxs.z - origin.z);
	return RCBotNavStuckBlock::ShouldDetourEngineerWall(
		rcbot_empires_nav_wall_detour.GetBool(), true, height, false, forVehicle);
}

bool IsBuiltEmpiresMapObject(edict_t *edict)
{
	if (edict == nullptr || edict->IsFree())
		return false;
	const char *name = edict->GetClassName();
	if (name == nullptr ||
		(std::strcmp(name, "emp_eng_map_brush") != 0 && std::strcmp(name, "emp_eng_map_model") != 0))
		return false;
	ICollideable *collide = edict->GetCollideable();
	if (collide == nullptr || collide->GetSolid() == SOLID_NONE ||
		(collide->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
		return false;
	CBaseEntity *base = edict->GetUnknown() != nullptr ? edict->GetUnknown()->GetBaseEntity() : nullptr;
	const datamap_t *map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	if (map == nullptr)
		return false;
	const unsigned effectsOffset = UTIL_FindInDataMap(map, "m_fEffects");
	if (effectsOffset != 0)
	{
		const int effects = *reinterpret_cast<const int *>(reinterpret_cast<const char *>(base) + effectsOffset);
		if ((effects & 0x20) != 0) // EF_NODRAW
			return false;
	}
	const unsigned renderOffset = UTIL_FindInDataMap(map, "m_nRenderMode");
	if (renderOffset != 0)
	{
		const unsigned char renderMode =
			*reinterpret_cast<const unsigned char *>(reinterpret_cast<const char *>(base) + renderOffset);
		if (renderMode != 0) // kRenderTransTexture (4) while unbuilt hologram
			return false;
	}
	return true;
}

int BlockSteepBrushEdges(edict_t *brush, const Vector &mins, const Vector &maxs, const float seconds, const bool learned)
{
	if (!IsLoaded() || enginetrace == nullptr || brush == nullptr || brush->IsFree())
		return 0;
	IServerEntity *handle = brush->GetIServerEntity();
	if (handle == nullptr)
		return 0;
	const Vector padMins = mins - Vector(16.0f, 16.0f, 0.0f);
	const Vector padMaxs = maxs + Vector(16.0f, 16.0f, 0.0f);
	const Vector segMins = mins - Vector(16.0f, 16.0f, 53.0f);
	const Vector segMaxs = maxs + Vector(16.0f, 16.0f, 0.0f);
	Extent query;
	query.lo = Vector(padMins.x, padMins.y, mins.z - 72.0f);
	query.hi = Vector(padMaxs.x, padMaxs.y, maxs.z + 16.0f);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	int count = 0;
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr)
			continue;
		const Vector &nw = area->GetCorner(NORTH_WEST);
		const Vector &se = area->GetCorner(SOUTH_EAST);
		if (se.x < padMins.x || nw.x > padMaxs.x || se.y < padMins.y || nw.y > padMaxs.y ||
			(std::max)(nw.z, se.z) + 72.0f < mins.z || (std::min)(nw.z, se.z) > maxs.z + 16.0f)
			continue;
		for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
		{
			const NavDirType navDir = static_cast<NavDirType>(dir);
			for (int k = 0; k < area->GetAdjacentCount(navDir); ++k)
			{
				CNavArea *other = area->GetAdjacentArea(navDir, k);
				if (other == nullptr)
					continue;
				Vector portal;
				float halfWidth = 0.0f;
				area->ComputePortal(other, navDir, &portal, &halfWidth);
				const Vector &onw = other->GetCorner(NORTH_WEST);
				const Vector &ose = other->GetCorner(SOUTH_EAST);
				Vector fromPt = portal;
				Vector toPt = portal;
				if (navDir == NORTH || navDir == SOUTH)
				{
					const float stepFrom = (std::min)(96.0f, (se.y - nw.y) * 0.5f);
					const float stepTo = (std::min)(96.0f, (ose.y - onw.y) * 0.5f);
					const float sign = navDir == SOUTH ? 1.0f : -1.0f;
					fromPt.y = (std::max)(nw.y, (std::min)(se.y, portal.y - sign * stepFrom));
					toPt.y = (std::max)(onw.y, (std::min)(ose.y, portal.y + sign * stepTo));
				}
				else
				{
					const float stepFrom = (std::min)(96.0f, (se.x - nw.x) * 0.5f);
					const float stepTo = (std::min)(96.0f, (ose.x - onw.x) * 0.5f);
					const float sign = navDir == EAST ? 1.0f : -1.0f;
					fromPt.x = (std::max)(nw.x, (std::min)(se.x, portal.x - sign * stepFrom));
					toPt.x = (std::max)(onw.x, (std::min)(ose.x, portal.x + sign * stepTo));
				}
				// Start above Source's 18-HU step height so flat bridges and low kerbs stay open.
				fromPt.z = area->GetZ(fromPt) + 19.0f;
				toPt.z = other->GetZ(toPt) + 19.0f;
				if (!SegmentCrossesBox(fromPt, toPt, segMins, segMaxs))
					continue;
				Ray_t ray;
				ray.Init(fromPt, toPt, Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 53.0f));
				trace_t hit;
				enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, handle, &hit);
				if (EmpiresDoors::BrushStepHitBlocks(hit.DidHit(), hit.startsolid, hit.allsolid, hit.plane.normal.z))
				{
					BlockEdge(area->GetID(), other->GetID(), seconds, learned);
					++count;
				}
			}
		}
	}
	return count;
}

int BlockUnsupportedBrushEdges(const Vector &mins, const Vector &maxs, const float seconds, const bool learned)
{
	if (!IsLoaded() || enginetrace == nullptr)
		return 0;
	class SolidSupportFilter : public CTraceFilter
	{
	public:
		bool ShouldHitEntity(IHandleEntity *entity, int) override
		{
			IServerUnknown *unknown = static_cast<IServerUnknown *>(entity);
			CBaseEntity *base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			edict_t *e = base != nullptr && servergameents != nullptr ?
				servergameents->BaseEntityToEdict(base) : nullptr;
			if (e == nullptr)
				return true;
			const char *name = e->GetClassName();
			if (name == nullptr)
				return true;
			if ((std::strcmp(name, "emp_eng_map_brush") == 0 || std::strcmp(name, "emp_eng_map_model") == 0) &&
				!IsBuiltEmpiresMapObject(e))
				return false;
			return std::strcmp(name, "func_vehicleclip") != 0 &&
				std::strcmp(name, "player") != 0 &&
				std::strcmp(name, "emp_vehicle") != 0 &&
				std::strcmp(name, "emp_resource_point") != 0 &&
				std::strcmp(name, "emp_eng_restrict") != 0 &&
				std::strcmp(name, "emp_comm_restrict") != 0 &&
				std::strcmp(name, "emp_building_vehicle_physbox") != 0;
		}
	} filter;

	Extent query;
	query.lo = Vector(mins.x, mins.y, mins.z - 32.0f);
	query.hi = Vector(maxs.x, maxs.y, maxs.z + 32.0f);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	int count = 0;
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr)
			continue;
		const Vector &nw = area->GetCorner(NORTH_WEST);
		const Vector &se = area->GetCorner(SOUTH_EAST);
		if (se.x <= mins.x || nw.x >= maxs.x || se.y <= mins.y || nw.y >= maxs.y)
			continue;
		const float ovMinX = (std::max)(nw.x, mins.x);
		const float ovMaxX = (std::min)(se.x, maxs.x);
		const float ovMinY = (std::max)(nw.y, mins.y);
		const float ovMaxY = (std::min)(se.y, maxs.y);
		Vector sample((ovMinX + ovMaxX) * 0.5f, (ovMinY + ovMaxY) * 0.5f, 0.0f);
		sample.z = area->GetZ(sample);
		if (sample.z < mins.z - 32.0f || sample.z > maxs.z + 32.0f)
			continue;

		Ray_t downRay;
		downRay.Init(sample + Vector(0.0f, 0.0f, 18.0f), sample - Vector(0.0f, 0.0f, 320.0f));
		trace_t downHit;
		enginetrace->TraceRay(downRay, MASK_PLAYERSOLID, &filter, &downHit);
		const bool groundHit = downHit.DidHit();
		if (!EmpiresDoors::UnbuiltBrushAreaUnsupported(sample.z, groundHit, downHit.startsolid, downHit.endpos.z))
			continue;

		for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
		{
			const NavDirType navDir = static_cast<NavDirType>(dir);
			for (int k = 0; k < area->GetAdjacentCount(navDir); ++k)
			{
				CNavArea *other = area->GetAdjacentArea(navDir, k);
				if (other == nullptr)
					continue;
				// Block entering this unsupported area from any adjacent area.
				BlockEdge(other->GetID(), area->GetID(), seconds, learned);
				++count;
				// Also block leaving it toward high/unreachable destinations (e.g. dam top or side walls),
				// while keeping low ground exits open as an escape hatch.
				Vector portal;
				float halfWidth = 0.0f;
				area->ComputePortal(other, navDir, &portal, &halfWidth);
				const float destZ = other->GetZ(portal);
				if (!EmpiresDoors::UnbuiltBrushExitAllowed(groundHit, downHit.endpos.z, destZ))
				{
					BlockEdge(area->GetID(), other->GetID(), seconds, learned);
					++count;
				}
			}
			const NavConnectVector *incoming = area->GetIncomingConnections(navDir);
			if (incoming != nullptr)
			{
				FOR_EACH_VEC((*incoming), k)
				{
					CNavArea *src = (*incoming)[k].area;
					if (src == nullptr)
						continue;
					BlockEdge(src->GetID(), area->GetID(), seconds, learned);
					++count;
				}
			}
		}
	}
	return count;
}

void SetMapBrushUnbuiltBlocked(const int entIndex, const bool blocked)
{
	if (entIndex <= 0)
		return;
	if (blocked)
		s_mapBrushUnbuiltBlocked.insert(entIndex);
	else
		s_mapBrushUnbuiltBlocked.erase(entIndex);
}

bool IsMapBrushUnbuiltBlocked(const int entIndex)
{
	return entIndex > 0 && s_mapBrushUnbuiltBlocked.count(entIndex) != 0;
}

int ClearTimedBlocksInBox(const Vector &mins, const Vector &maxs)
{
	if (!IsLoaded())
		return 0;
	std::unordered_set<unsigned> boxAreas;
	Extent query;
	query.lo = Vector(mins.x, mins.y, mins.z - 64.0f);
	query.hi = Vector(maxs.x, maxs.y, maxs.z + 64.0f);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr)
			continue;
		const Vector &nw = area->GetCorner(NORTH_WEST);
		const Vector &se = area->GetCorner(SOUTH_EAST);
		if (se.x < mins.x || nw.x > maxs.x || se.y < mins.y || nw.y > maxs.y)
			continue;
		const float cz = area->GetCenter().z;
		if (cz < mins.z - 64.0f || cz > maxs.z + 64.0f)
			continue;
		boxAreas.insert(area->GetID());
	}
	int cleared = 0;
	int vehCleared = 0;
	if (!boxAreas.empty())
	{
		for (auto it = s_timedBlockedEdges.begin(); it != s_timedBlockedEdges.end(); )
		{
			if (boxAreas.count(it->first.first) != 0 || boxAreas.count(it->first.second) != 0)
			{
				it = s_timedBlockedEdges.erase(it);
				++cleared;
			}
			else
			{
				++it;
			}
		}
		for (auto it = s_vehicleBlockedEdges.begin(); it != s_vehicleBlockedEdges.end(); )
		{
			if (boxAreas.count(it->first.first) != 0 || boxAreas.count(it->first.second) != 0)
			{
				it = s_vehicleBlockedEdges.erase(it);
				++vehCleared;
			}
			else
			{
				++it;
			}
		}
	}
	if (cleared > 0)
		++s_blockGeneration;
	if (vehCleared > 0)
		++s_vehicleBlockGen;
	return cleared;
}

void NotifyMapBrushBuilt(edict_t *brush)
{
	if (brush == nullptr || brush->IsFree() || engine == nullptr)
		return;
	const int entIndex = engine->IndexOfEdict(brush);
	const bool wasUnbuiltBlocked = s_mapBrushUnbuiltBlocked.erase(entIndex) > 0;
	int cleared = 0;
	if (ICollideable *col = brush->GetCollideable())
	{
		Vector mins, maxs;
		col->WorldSpaceSurroundingBounds(&mins, &maxs);
		cleared = ClearTimedBlocksInBox(mins - Vector(32.0f, 32.0f, 32.0f), maxs + Vector(32.0f, 32.0f, 32.0f));
	}
	if (wasUnbuiltBlocked && cleared == 0)
		++s_blockGeneration;
	++s_mapBrushBuiltGen;
}

void NotifyGateOpened(const Vector &prevMins, const Vector &prevMaxs)
{
	const int cleared = ClearTimedBlocksInBox(
		prevMins - Vector(16.0f, 16.0f, 16.0f),
		prevMaxs + Vector(16.0f, 16.0f, 16.0f));
	if (cleared == 0)
		++s_blockGeneration;
	++s_vehicleBlockGen;
}

int BlockEdgesThroughBox(const Vector &mins, const Vector &maxs, const float seconds, const bool learned,
	const Vector *keepEscapeFrom, const int keepFromArea, const bool infantryOnly, const bool keepLastExit)
{
	if (!IsLoaded())
		return 0;
	const auto crosses = [&mins, &maxs](const Vector &a, const Vector &b)
	{
		return SegmentCrossesBox(a, b, mins, maxs);
	};
	CNavArea *escapeArea = nullptr;
	if (keepEscapeFrom != nullptr)
	{
		escapeArea = TheNavMesh->GetNavArea(*keepEscapeFrom);
		if (escapeArea == nullptr)
			escapeArea = TheNavMesh->GetNearestNavArea(*keepEscapeFrom);
	}
	const auto pointInBox = [&mins, &maxs](const Vector &p)
	{
		return p.x >= mins.x && p.x <= maxs.x &&
			p.y >= mins.y && p.y <= maxs.y &&
			p.z >= mins.z && p.z <= maxs.z;
	};
	const Vector middle = (mins + maxs) * 0.5f;
	const bool escapeInBox = keepEscapeFrom != nullptr && pointInBox(*keepEscapeFrom + Vector(0, 0, 20));
	const float reach = (maxs - mins).Length() + 1500.0f;
	Extent query;
	query.lo = middle - Vector(reach, reach, reach);
	query.hi = middle + Vector(reach, reach, reach);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	int count = 0;
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr || (area->GetCenter() - middle).Length() > reach ||
			(keepFromArea >= 0 && area->GetID() == static_cast<unsigned>(keepFromArea)) ||
			(infantryOnly && seconds <= 0.0f && escapeArea != nullptr && area == escapeArea))
			continue;
		for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
			for (int k = 0; k < area->GetAdjacentCount(static_cast<NavDirType>(dir)); ++k)
			{
				CNavArea *other = area->GetAdjacentArea(static_cast<NavDirType>(dir), k);
				// Feet height of a walking player: the box test uses centres lifted by 20.
				if (other == nullptr || !crosses(area->GetCenter() + Vector(0, 0, 20), other->GetCenter() + Vector(0, 0, 20)))
					continue;
				if (keepEscapeFrom != nullptr &&
					(area == escapeArea || pointInBox(area->GetCenter() + Vector(0, 0, 20))))
				{
					Vector portal;
					float halfWidth = 0.0f;
					area->ComputePortal(other, static_cast<NavDirType>(dir), &portal, &halfWidth);
					if (escapeInBox)
					{
						if (RCBotNavStuckBlock::ShouldSkipBoxEdgeForEscapePoint(
							true, keepEscapeFrom->x, keepEscapeFrom->y, middle.x, middle.y, portal.x, portal.y))
							continue;
					}
					else if (!crosses(*keepEscapeFrom + Vector(0, 0, 20), portal + Vector(0, 0, 20)))
						continue;
				}
				if (infantryOnly && seconds <= 0.0f)
				{
					if (RCBotNavStuckBlock::ShouldKeepLastExitOnPermanentInfantryBoxBlock(
						true, seconds, keepLastExit, OpenExitCount(area->GetID(), other->GetID())))
						continue;
					if (learned)
						++s_blockGeneration;
					s_infantryPermanentBlockedEdges.insert({area->GetID(), other->GetID()});
				}
				else
				{
					if (RCBotNavStuckBlock::ShouldKeepLastExitOnBoxBlock(
						keepLastExit, OpenExitCount(area->GetID(), other->GetID())))
						continue;
					BlockEdge(area->GetID(), other->GetID(), seconds, learned);
				}
				++count;
			}
	}
	return count;
}

int BlockDropsUnderFloor(const Vector &floorPoint, const float radius)
{
	if (!IsLoaded())
		return 0;
	Extent query;
	query.lo = floorPoint - Vector(radius, radius, 40.0f);
	query.hi = floorPoint + Vector(radius, radius, 40.0f);
	CUtlVector<CNavArea *> candidates;
	TheNavMesh->CollectAreasOverlappingExtent(query, &candidates);
	int count = 0;
	FOR_EACH_VEC(candidates, i)
	{
		CNavArea *area = candidates[i];
		if (area == nullptr)
			continue;
		Vector top;
		area->GetClosestPointOnArea(floorPoint, &top);
		// Areas on this floor near the point...
		if ((top - floorPoint).Length2D() > radius || std::fabs(top.z - floorPoint.z) > 40.0f)
			continue;
		for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
			for (int k = 0; k < area->GetAdjacentCount(static_cast<NavDirType>(dir)); ++k)
			{
				CNavArea *other = area->GetAdjacentArea(static_cast<NavDirType>(dir), k);
				if (other == nullptr)
					continue;
				// ...linked down to an area that lies under the same spot.
				Vector below;
				other->GetClosestPointOnArea(floorPoint, &below);
				if ((below - floorPoint).Length2D() > radius || floorPoint.z - below.z < 64.0f)
					continue;
				BlockEdge(area->GetID(), other->GetID(), 0.0f);
				++count;
			}
	}
	return count;
}

// bot.h cannot be included next to the navmesh headers; bot_navmesh_provider.cpp defines it.
int ObserverTeam(CBot* bot);
int ObserverUserId(const CBot* bot);
bool ObserverIsOnFoot(const CBot* bot);
IHandleEntity* ObserverHandle(const CBot* bot);

struct DangerCircles
{
	Vector center[kMaxTeamDangerCircles];
	float radius[kMaxTeamDangerCircles] = {};
	int count = 0;
};
DangerCircles s_teamDanger[4];

void SetTeamDangerCircles(const int team, const Vector *centers, const float *radii, int count)
{
	if (team < 0 || team >= 4)
		return;
	if (count < 0 || centers == nullptr || radii == nullptr)
		count = 0;
	if (count > kMaxTeamDangerCircles)
		count = kMaxTeamDangerCircles;
	DangerCircles next;
	for (int i = 0; i < count; ++i)
	{
		if (radii[i] <= 0.0f)
			continue;
		next.center[next.count] = centers[i];
		next.radius[next.count] = radii[i];
		++next.count;
	}
	bool changed = next.count != s_teamDanger[team].count;
	for (int i = 0; !changed && i < next.count; ++i)
	{
		if (next.radius[i] != s_teamDanger[team].radius[i] ||
			next.center[i] != s_teamDanger[team].center[i])
			changed = true;
	}
	s_teamDanger[team] = next;
	if (changed)
		++s_blockGeneration;
}

void SetTeamDangerCircle(const int team, const Vector &center, const float radius)
{
	if (radius > 0.0f)
		SetTeamDangerCircles(team, &center, &radius, 1);
	else
		SetTeamDangerCircles(team, nullptr, nullptr, 0);
}

struct HotZones
{
	Vector center[kMaxTeamHotZones];
	float radius[kMaxTeamHotZones] = {};
	int count = 0;
};
HotZones s_teamHot[4];
constexpr float kHotZoneEnter = 1500.0f;
constexpr float kHotZoneFactor = 3.0f;

struct VehicleDangerZones
{
	Vector center[kMaxTeamVehicleDangerZones];
	float radius[kMaxTeamVehicleDangerZones] = {};
	float weight[kMaxTeamVehicleDangerZones] = {};
	int count = 0;
};
VehicleDangerZones s_teamVehicleDanger[4];
bool s_teamVehicleDangerDirty[4] = {};
std::vector<std::pair<unsigned, float>> s_teamVehicleDangerAreas[4];

void SetTeamVehicleDangerZones(const int team, const Vector *centers, const float *radii, const float *weights, int count)
{
	if (team < 0 || team >= 4)
		return;
	if (count > kMaxTeamVehicleDangerZones)
		count = kMaxTeamVehicleDangerZones;
	if (count < 0)
		count = 0;
	VehicleDangerZones zones;
	for (int i = 0; i < count; ++i)
	{
		zones.center[i] = centers[i];
		zones.radius[i] = radii[i];
		zones.weight[i] = weights[i];
	}
	zones.count = count;
	s_teamVehicleDanger[team] = zones;
	s_teamVehicleDangerDirty[team] = true;
}

const std::vector<std::pair<unsigned, float>>& TeamVehicleDangerAreas(int team)
{
	static const std::vector<std::pair<unsigned, float>> kEmpty;
	if (team < 0 || team >= 4 || !IsLoaded())
		return kEmpty;
	if (s_teamVehicleDangerDirty[team])
	{
		s_teamVehicleDangerDirty[team] = false;
		auto& out = s_teamVehicleDangerAreas[team];
		out.clear();
		const VehicleDangerZones& dz = s_teamVehicleDanger[team];
		if (dz.count > 0)
		{
			for (int i = 0; i < TheNavAreas.Count(); ++i)
			{
				const CNavArea* area = TheNavAreas[i];
				if (area == nullptr)
					continue;
				const Vector c = area->GetCenter();
				float sumW = 0.0f;
				for (int z = 0; z < dz.count; ++z)
				{
					const float r = dz.radius[z];
					if (r <= 0.0f || dz.weight[z] <= 0.0f)
						continue;
					const float dx = c.x - dz.center[z].x;
					const float dy = c.y - dz.center[z].y;
					const float d2 = dx * dx + dy * dy;
					if (d2 >= r * r)
						continue;
					const float frac = 1.0f - std::sqrt(d2) / r;
					sumW += dz.weight[z] * (0.35f + 0.65f * frac);
				}
				if (sumW > 0.05f)
					out.push_back({ area->GetID(), (std::min)(sumW, 4.0f) });
			}
		}
	}
	return s_teamVehicleDangerAreas[team];
}

void SetTeamHotZones(const int team, const Vector *centers, const float *radii, int count)
{
	if (team < 0 || team >= 4)
		return;
	if (count > kMaxTeamHotZones)
		count = kMaxTeamHotZones;
	HotZones zones;
	for (int i = 0; i < count; ++i)
	{
		zones.center[i] = centers[i];
		zones.radius[i] = radii[i];
	}
	zones.count = count < 0 ? 0 : count;
	s_teamHot[team] = zones;
	++s_blockGeneration;
}

void ClearBlockedEdges()
{
	for (HotZones &zones : s_teamHot)
		zones.count = 0;
	for (int t = 0; t < 4; ++t)
	{
		s_teamVehicleDanger[t].count = 0;
		s_teamVehicleDangerDirty[t] = false;
		s_teamVehicleDangerAreas[t].clear();
	}
	s_blockedEdges.clear();
	s_timedBlockedEdges.clear();
	s_infantryBlockedEdges.clear();
	s_infantryPermanentBlockedEdges.clear();
	s_observedInfantryEdges.Clear();
	s_vehicleBlockedEdges.clear();
	s_mapBrushUnbuiltBlocked.clear();
	++s_blockGeneration;
	++s_vehicleBlockGen;
	ClearStaticAreaCaches();
	for (DangerCircles &circles : s_teamDanger)
		circles = DangerCircles();
}

const char *PathResultName(const PathResult result)
{
	switch (result)
	{
	case PathResult::SUCCESS:
		return "success";
	case PathResult::NAVMESH_NOT_LOADED:
		return "navmesh-not-loaded";
	case PathResult::START_AREA_NOT_FOUND:
		return "start-area-not-found";
	case PathResult::GOAL_AREA_NOT_FOUND:
		return "goal-area-not-found";
	case PathResult::NO_PATH:
		return "no-path";
	case PathResult::VEHICLE_CLIP_BLOCKED:
		return "vehicle-clip-blocked";
	}
	return "unknown";
}

void Initialize()
{
	if (TheNavMesh == nullptr)
		TheNavMesh = new CNavMesh();
}

void LevelInit()
{
	s_loadAttempted = false;
	s_syncedMeshRevision = 0ULL;
	s_observedInfantryEdges.ResetForLevel(0ULL);
	ResetNavComponents();
	ClearBlockedEdges();
	ResetWave5NavCaches();
}

namespace
{
void EnsureNavComponents();
void EnsureVehicleClearanceField();

// Ladders on Empires maps are world brushes with CONTENTS_LADDER, not entities,
// so CNavMesh::BuildLadders (name search) finds none and the .nav files have no
// ladders (as_escort: 25 ladder brushes, BE base exit and NF upper level).
// Read the brush bounds from the BSP and let the Valve code connect them.
int AddLaddersFromBsp()
{
	if (filesystem == nullptr || gpGlobals == nullptr || TheNavMesh == nullptr)
		return -1;
	char name[256];
	snprintf(name, sizeof(name), "maps/%s.bsp", STRING(gpGlobals->mapname));
	FileHandle_t file = filesystem->Open(name, "rb", "GAME");
	if (file == nullptr)
		return -1;
	const int size = static_cast<int>(filesystem->Size(file));
	std::vector<unsigned char> data(size > 0 ? size : 0);
	const int got = size > 0 ? filesystem->Read(data.data(), size, file) : 0;
	filesystem->Close(file);
	if (got != size || size < 8 + 64 * 16)
		return -1;
	auto lump = [&](int index, int& offset, int& length)
	{
		std::memcpy(&offset, &data[8 + index * 16], 4);
		std::memcpy(&length, &data[8 + index * 16 + 4], 4);
		return offset >= 0 && length >= 0 && offset + length <= size;
	};
	int planeOfs, planeLen, brushOfs, brushLen, sideOfs, sideLen;
	if (!lump(1, planeOfs, planeLen) || !lump(18, brushOfs, brushLen) || !lump(19, sideOfs, sideLen))
		return -1;
	const int planes = planeLen / 20, brushes = brushLen / 12, sides = sideLen / 8;
	int added = 0;
	for (int b = 0; b < brushes; ++b)
	{
		int firstSide, numSides, contents;
		std::memcpy(&firstSide, &data[brushOfs + b * 12], 4);
		std::memcpy(&numSides, &data[brushOfs + b * 12 + 4], 4);
		std::memcpy(&contents, &data[brushOfs + b * 12 + 8], 4);
		if ((contents & CONTENTS_LADDER) == 0 || firstSide < 0 || firstSide + numSides > sides)
			continue;
		Vector mins(-1.0e9f, -1.0e9f, -1.0e9f), maxs(1.0e9f, 1.0e9f, 1.0e9f);
		for (int s = firstSide; s < firstSide + numSides; ++s)
		{
			unsigned short planeNum;
			std::memcpy(&planeNum, &data[sideOfs + s * 8], 2);
			if (planeNum >= planes)
				continue;
			float plane[4];
			std::memcpy(plane, &data[planeOfs + planeNum * 20], 16);
			for (int axis = 0; axis < 3; ++axis)
			{
				if (plane[axis] > 0.999f)
					maxs[axis] = plane[3];
				else if (plane[axis] < -0.999f)
					mins[axis] = -plane[3];
			}
		}
		if (mins.x < -1.0e8f || maxs.x > 1.0e8f || mins.z < -1.0e8f || maxs.z > 1.0e8f ||
			maxs.z - mins.z < 48.0f)
			continue;
		TheNavMesh->CreateLadder(mins, maxs, 0.0f);
		const CNavLadder* ladder = TheNavMesh->GetLadders().Tail();
		auto areaId = [](const CNavArea* area) { return area != nullptr ? static_cast<int>(area->GetID()) : -1; };
		// Path search climbs to the forward/left/right top areas only; behind counts for components.
		RCBOT_DIAG("[RCBOT2] navmesh-ladder add bottom=(%.0f %.0f %.0f) top=(%.0f %.0f %.0f) dir=%d bottom_area=%d top_fwd=%d top_left=%d top_right=%d top_behind=%d\n",
			ladder->m_bottom.x, ladder->m_bottom.y, ladder->m_bottom.z,
			ladder->m_top.x, ladder->m_top.y, ladder->m_top.z, static_cast<int>(ladder->GetDir()),
			areaId(ladder->m_bottomArea), areaId(ladder->m_topForwardArea), areaId(ladder->m_topLeftArea),
			areaId(ladder->m_topRightArea), areaId(ladder->m_topBehindArea));
		++added;
	}
	return added;
}

const CNavLadder* FindLadderBetween(const CNavArea* from, const CNavArea* to, const bool up)
{
	const NavLadderConnectVector* list = from->GetLadders(up ? CNavLadder::LADDER_UP : CNavLadder::LADDER_DOWN);
	FOR_EACH_VEC((*list), i)
	{
		const CNavLadder* ladder = (*list)[i].ladder;
		if (ladder == nullptr)
			continue;
		if (up ? (ladder->m_topForwardArea == to || ladder->m_topLeftArea == to ||
			ladder->m_topRightArea == to || ladder->m_topBehindArea == to) : ladder->m_bottomArea == to)
			return ladder;
	}
	return nullptr;
}
}

void Frame(const bool simulating)
{
	if (!simulating || TheNavMesh == nullptr)
		return;

	if (!s_loadAttempted)
	{
		const NavErrorType result = TheNavMesh->Load();
		Msg("[RCBOT2] NavMesh load result=%d areas=%u\n",
			static_cast<int>(result), TheNavMesh->GetNavAreaCount());
		if (TheNavMesh->IsLoaded())
		{
			if (TheNavMesh->GetLadders().Count() == 0)
			{
				// The call has effects: never put it inside RCBOT_DIAG (skipped with the log off).
				const int added = AddLaddersFromBsp();
				RCBOT_DIAG("[RCBOT2] navmesh-ladder bsp added=%d\n", added);
			}
			// Precompute static nav components, BSP prop obstacles, and the vehicle
			// clearance distance-field once at map load so the first vehicle route
			// never pays a one-time cold-start spike during gameplay.
			EnsureNavComponents();
			EnsureVehicleClearanceField();
		}
		s_loadAttempted = true;
	}

	// p_nav_generate runs inside Update(); a map without .nav is not loaded yet.
	if (TheNavMesh->IsLoaded() || TheNavMesh->IsGenerating())
		TheNavMesh->Update();
}

void LevelShutdown()
{
	if (TheNavMesh != nullptr)
		TheNavMesh->Reset();

	s_loadAttempted = false;
	s_syncedMeshRevision = 0ULL;
	s_observedInfantryEdges.ResetForLevel(0ULL);
	ResetNavComponents();
	ClearBlockedEdges();
	ResetWave5NavCaches();
}

void Shutdown()
{
	if (TheNavMesh == nullptr)
		return;

	TheNavMesh->Reset();
	delete TheNavMesh;
	TheNavMesh = nullptr;
	s_loadAttempted = false;
	s_syncedMeshRevision = 0ULL;
	s_observedInfantryEdges.ResetForLevel(0ULL);
	ResetNavComponents();
	ClearBlockedEdges();
	ResetWave5NavCaches();
}

bool IsLoaded()
{
	return TheNavMesh != nullptr && TheNavMesh->IsLoaded();
}

LocalGroundSamples CollectLocalGroundSamples(const Vector& origin, float radius,
	unsigned /*maxCells*/, unsigned /*maxEntries*/, unsigned maxAreas)
{
	LocalGroundSamples result;
	if (!IsLoaded() || !origin.IsValid() || !std::isfinite(radius) || radius <= 0.0f)
		return result;
	result.available = true;

	std::vector<std::pair<float, CNavArea*>> nearby;
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		const float distance = (area->GetCenter() - origin).Length();
		if (distance <= radius)
			nearby.emplace_back(distance, area);
	}
	std::sort(nearby.begin(), nearby.end(),
		[](const std::pair<float, CNavArea*>& a, const std::pair<float, CNavArea*>& b)
		{ return a.first < b.first; });
	if (nearby.size() > maxAreas)
	{
		nearby.resize(maxAreas);
		result.truncated = true;
	}
	result.areasInspected = static_cast<unsigned>(nearby.size());

	for (const auto& entry : nearby)
	{
		const CNavArea* area = entry.second;
		Vector closest;
		area->GetClosestPointOnArea(origin, &closest);
		Vector points[6] = {area->GetCenter(), closest};
		for (int corner = 0; corner < 4; ++corner)
			points[corner + 2] = (area->GetCorner(static_cast<NavCornerType>(corner)) + area->GetCenter()) * 0.5f;
		for (Vector point : points)
		{
			point.z = area->GetZ(point);
			if (point.IsValid() && area->IsOverlapping(point))
				result.samples.push_back({area->GetID(), point});
		}
	}
	return result;
}

unsigned int GetAreaCount()
{
	return TheNavMesh != nullptr ? TheNavMesh->GetNavAreaCount() : 0;
}

int GetNearestAreaId(const Vector &position)
{
	if (!IsLoaded() || !position.IsValid())
		return -1;
	CNavArea *area = TheNavMesh->GetNearestNavArea(position);
	return area != nullptr ? static_cast<int>(area->GetID()) : -1;
}

bool ClosestPointOnMesh(const Vector &position, const float maxDistance, Vector &out)
{
	if (!IsLoaded() || !position.IsValid())
		return false;
	CNavArea *area = TheNavMesh->GetNearestNavArea(position, maxDistance, false, false);
	if (area == nullptr)
		return false;
	area->GetClosestPointOnArea(position, &out);
	return (out - position).Length() <= maxDistance;
}

int GetAreaIdAtPosition(const Vector &position)
{
	if (!IsLoaded() || !position.IsValid())
		return -1;
	CNavArea *area = TheNavMesh->GetNavArea(position);
	return area != nullptr ? static_cast<int>(area->GetID()) : -1;
}

namespace
{
// A standing jump clears about 42 units; higher links (e.g. onto railings) strand bots.
constexpr float kMaxClimbHeight = 40.0f;
constexpr float kMaxDropHeight = 200.0f;

// Cost-functor calls of the current BuildPath search (nav-path-slow).
long long s_learnedCostCalls = 0;

// Binary-heap A* over CNavArea (AP 3): identical traversal, parent/how tracking,
// Mark() semantics, and closestArea output as Valve's NavAreaBuildPath, but O(N log N)
// with a contiguous vector heap instead of O(N^2) linked-list insertion on large maps.
template<typename CostFunctor>
bool NavAreaBuildPathHeap(CNavArea *startArea, CNavArea *goalArea, const Vector *goalPos,
	const CostFunctor &costFunc, CNavArea **closestArea = nullptr, float maxPathLength = 0.0f,
	int teamID = TEAM_ANY, bool ignoreNavBlockers = false, float heuristicWeight = 1.0f)
{
	if (closestArea != nullptr)
		*closestArea = startArea;
	if (startArea == nullptr)
		return false;

	startArea->SetParent(nullptr);
	if (goalArea != nullptr && goalArea->IsBlocked(teamID, ignoreNavBlockers))
		goalArea = nullptr;
	if (goalArea == nullptr && goalPos == nullptr)
		return false;
	if (startArea == goalArea)
		return true;

	const Vector actualGoalPos = goalPos != nullptr ? *goalPos : goalArea->GetCenter();
	CNavArea::ClearSearchLists();

	const float initCost = costFunc(startArea, nullptr, nullptr, nullptr, -1.0f);
	if (initCost < 0.0f)
		return false;
	const float startH = (startArea->GetCenter() - actualGoalPos).Length();
	startArea->SetCostSoFar(initCost);
	startArea->SetTotalCost(initCost + startH * heuristicWeight);
	startArea->SetPathLengthSoFar(0.0f);

	struct HeapEntry
	{
		float totalCost;
		CNavArea *area;
	};
	struct HeapGreater
	{
		bool operator()(const HeapEntry &a, const HeapEntry &b) const
		{
			return a.totalCost > b.totalCost;
		}
	};
	static std::vector<HeapEntry> s_heap;
	static std::vector<unsigned> s_seenGen;
	static unsigned s_gen = 0;
	++s_gen;
	if (s_gen == 0)
	{
		std::fill(s_seenGen.begin(), s_seenGen.end(), 0u);
		s_gen = 1;
	}
	const auto ensureSeenCap = [](unsigned id)
	{
		if (static_cast<std::size_t>(id) >= s_seenGen.size())
			s_seenGen.resize(static_cast<std::size_t>(id) + 256u, 0u);
	};

	s_heap.clear();
	ensureSeenCap(startArea->GetID());
	s_seenGen[startArea->GetID()] = s_gen;
	s_heap.push_back({startArea->GetTotalCost(), startArea});

	float closestAreaDist = startH;
	const bool bHaveMaxPathLength = (maxPathLength > 0.0f);

	while (!s_heap.empty())
	{
		std::pop_heap(s_heap.begin(), s_heap.end(), HeapGreater{});
		const HeapEntry top = s_heap.back();
		s_heap.pop_back();
		CNavArea *area = top.area;
		if (area == nullptr || area->IsBlocked(teamID, ignoreNavBlockers))
			continue;
		if (top.totalCost > area->GetTotalCost() + 1e-3f)
			continue;
		if (area == goalArea || (goalArea == nullptr && goalPos != nullptr && area->Contains(*goalPos)))
		{
			area->Mark();
			if (closestArea != nullptr)
				*closestArea = area;
			return true;
		}
		area->Mark();

		const float areaCostSoFar = area->GetCostSoFar();
		const float minNextCost = areaCostSoFar * 1.00001f + 0.00001f;
		const auto considerNeighbor = [&](CNavArea *newArea, NavTraverseType how,
			const CNavLadder *ladder, const CFuncElevator *elevator, float length)
		{
			if (newArea == nullptr || newArea == area->GetParent() || newArea == area ||
				newArea->IsBlocked(teamID, ignoreNavBlockers))
				return;

			float newCostSoFar = costFunc(newArea, area, ladder, elevator, length);
			if (std::isnan(newCostSoFar))
				newCostSoFar = 1e30f;
			if (newCostSoFar < 0.0f)
				return;
			if (newCostSoFar < minNextCost)
				newCostSoFar = minNextCost;

			if (bHaveMaxPathLength)
			{
				const float newLengthSoFar = area->GetPathLengthSoFar() +
					(newArea->GetCenter() - area->GetCenter()).Length();
				if (newLengthSoFar > maxPathLength)
					return;
				newArea->SetPathLengthSoFar(newLengthSoFar);
			}

			const unsigned nid = newArea->GetID();
			ensureSeenCap(nid);
			if (s_seenGen[nid] == s_gen && newArea->GetCostSoFar() <= newCostSoFar)
				return;

			const float distSq = (newArea->GetCenter() - actualGoalPos).LengthSqr();
			const float newCostRemaining = distSq > 0.0f ? std::sqrt(distSq) : 0.0f;
			if (closestArea != nullptr && newCostRemaining < closestAreaDist)
			{
				*closestArea = newArea;
				closestAreaDist = newCostRemaining;
			}

			s_seenGen[nid] = s_gen;
			newArea->SetCostSoFar(newCostSoFar);
			newArea->SetTotalCost(newCostSoFar + newCostRemaining * heuristicWeight);
			newArea->SetParent(area, how);
			s_heap.push_back({newArea->GetTotalCost(), newArea});
			std::push_heap(s_heap.begin(), s_heap.end(), HeapGreater{});
		};

		for (int dir = NORTH; dir < NUM_DIRECTIONS; ++dir)
		{
			const NavConnectVector *floorList = area->GetAdjacentAreas(static_cast<NavDirType>(dir));
			const int count = floorList->Count();
			for (int k = 0; k < count; ++k)
			{
				const NavConnect &fc = floorList->Element(k);
				considerNeighbor(fc.area, static_cast<NavTraverseType>(dir), nullptr, nullptr, fc.length);
			}
		}

		const NavLadderConnectVector *upList = area->GetLadders(CNavLadder::LADDER_UP);
		for (int k = 0; k < upList->Count(); ++k)
		{
			const CNavLadder *ladder = upList->Element(k).ladder;
			if (ladder == nullptr)
				continue;
			considerNeighbor(ladder->m_topForwardArea, GO_LADDER_UP, ladder, nullptr, -1.0f);
			considerNeighbor(ladder->m_topLeftArea, GO_LADDER_UP, ladder, nullptr, -1.0f);
			considerNeighbor(ladder->m_topRightArea, GO_LADDER_UP, ladder, nullptr, -1.0f);
		}
		const NavLadderConnectVector *downList = area->GetLadders(CNavLadder::LADDER_DOWN);
		for (int k = 0; k < downList->Count(); ++k)
		{
			const CNavLadder *ladder = downList->Element(k).ladder;
			if (ladder == nullptr)
				continue;
			considerNeighbor(ladder->m_bottomArea, GO_LADDER_DOWN, ladder, nullptr, -1.0f);
		}

		const CFuncElevator *elevator = area->GetElevator();
		if (elevator != nullptr)
		{
			const NavConnectVector &elevAreas = area->GetElevatorAreas();
			for (int k = 0; k < elevAreas.Count(); ++k)
			{
				CNavArea *newArea = elevAreas[k].area;
				if (newArea == nullptr)
					continue;
				const NavTraverseType how = newArea->GetCenter().z > area->GetCenter().z ?
					GO_ELEVATOR_UP : GO_ELEVATOR_DOWN;
				considerNeighbor(newArea, how, nullptr, elevator, -1.0f);
			}
		}
	}
	return false;
}

class LearnedNavMeshCost
{
public:
	LearnedNavMeshCost(CBot* observer,
		RCBotNavStuckBlock::ObservedEdgePolicy observedPolicy = RCBotNavStuckBlock::ObservedEdgePolicy::STRICT_BLOCK,
		const RCBotNavSpread::InfantrySpreadContext* spread = nullptr)
		: m_observer(observer),
		  m_now(gpGlobals != nullptr ? gpGlobals->curtime : 0.0f),
		  m_learningEnabled(eta_nav_learning.GetBool()),
		  m_hasBlocked(!s_blockedEdges.empty()),
		  m_hasInfPerm(!s_infantryPermanentBlockedEdges.empty()),
		  m_hasTimed(!s_timedBlockedEdges.empty()),
		  m_hasInfBlocked(!s_infantryBlockedEdges.empty()),
		  m_hasObservedInfantry(!s_observedInfantryEdges.Empty()),
		  m_observedPolicy(observedPolicy),
		  m_spread(spread != nullptr ? *spread : RCBotNavSpread::InfantrySpreadContext{})
	{
		const int team = observer != nullptr ? ObserverTeam(observer) : -1;
		if (team >= 0 && team < 4)
		{
			m_danger = s_teamDanger[team];
			m_hot = s_teamHot[team];
		}
	}

	bool HitTimedBlock() const { return m_hitTimedBlock; }
	bool HitObservedInfantryBlock() const { return m_hitObservedInfantryBlock; }

	float operator()(CNavArea* area, CNavArea* fromArea,
		const CNavLadder* ladder, const CFuncElevator* elevator,
		const float length) const
	{
		++s_learnedCostCalls;
		const float baseCost = m_base(area, fromArea, ladder, elevator, length);
		if (baseCost < 0.0f || fromArea == nullptr || area == nullptr)
			return baseCost;
		// Generated meshes also link ledges that can only be dropped down from.
		const std::pair<unsigned, unsigned> edgeKey{fromArea->GetID(), area->GetID()};
		if ((m_hasBlocked && s_blockedEdges.count(edgeKey) != 0) ||
			(m_hasInfPerm && s_infantryPermanentBlockedEdges.count(edgeKey) != 0))
			return -1.0f;
		if (m_hasTimed)
		{
			const auto timed = s_timedBlockedEdges.find(edgeKey);
			if (timed != s_timedBlockedEdges.end() && m_now < timed->second)
			{
				m_hitTimedBlock = true;
				return -1.0f;
			}
		}
		float observedPenalty = 0.0f;
		if (m_hasObservedInfantry)
		{
			bool hitObserved = false;
			bool hitTimed = false;
			const float obsCost = s_observedInfantryEdges.EdgeCost(
				fromArea->GetID(), area->GetID(), m_now, m_observedPolicy, &hitObserved, &hitTimed);
			if (hitObserved)
				m_hitObservedInfantryBlock = true;
			if (hitTimed)
				m_hitTimedBlock = true;
			if (obsCost < 0.0f)
				return -1.0f;
			observedPenalty = obsCost;
		}
		// Transient vehicle block: high soft cost for infantry so detours are taken
		// without trapping bots in no-path or affecting vehicle routing.
		float vehiclePenalty = 0.0f;
		if (m_hasInfBlocked)
		{
			const auto infBlock = s_infantryBlockedEdges.find(edgeKey);
			if (infBlock != s_infantryBlockedEdges.end() && m_now < infBlock->second)
				vehiclePenalty = 2500.0f;
		}
		// Entering an enemy turret's circle: very expensive instead of forbidden. A detour is still
		// taken whenever one exists; with none (emp_dmz_b1 gates shut: the only east-west way runs
		// through a lvl3 turret's 4000 circle) the route goes through instead of no-path everywhere
		// (638 plan failures in run 161624, reverse-engineering/notes/maps.md).
		float dangerPenalty = 0.0f;
		for (int i = 0; i < m_danger.count; ++i)
		{
			if (m_danger.radius[i] > 0.0f &&
				(area->GetCenter() - m_danger.center[i]).Length2D() < m_danger.radius[i] &&
				(fromArea->GetCenter() - m_danger.center[i]).Length2D() >= m_danger.radius[i])
			{
				dangerPenalty += 30000.0f;
			}
		}
		// Hot zone (team director, TODO 8.1): entering costs, every unit inside costs more.
		float hotPenalty = 0.0f;
		for (int i = 0; i < m_hot.count; ++i)
		{
			if ((area->GetCenter() - m_hot.center[i]).Length2D() >= m_hot.radius[i])
				continue;
			const float dist = length > 0.0f ? length : (area->GetCenter() - fromArea->GetCenter()).Length();
			hotPenalty += dist * kHotZoneFactor;
			if ((fromArea->GetCenter() - m_hot.center[i]).Length2D() >= m_hot.radius[i])
				hotPenalty += kHotZoneEnter;
		}
		float crouchJumpPenalty = 0.0f;
		if (ladder == nullptr && elevator == nullptr)
		{
			const float heightChange = fromArea->ComputeAdjacentConnectionHeightChange(area);
			// Deep drops hurt or kill, and on generated meshes they often run
			// through walls (emp_streetsoffire (2243 4584): 320 down behind a wall).
			if (heightChange < -kMaxDropHeight)
				return -1.0f;
			if (heightChange > kMaxClimbHeight)
			{
				if (heightChange <= RCBotNavPerf::kMaxCrouchJumpClimbHeight &&
					s_crouchJumpRescueEdges.count({ fromArea->GetID(), area->GetID() }) != 0)
					crouchJumpPenalty = 180.0f;
				else
					return -1.0f;
			}
		}
		// Water: wading costs a little, swimming (head under) a lot, so bots only swim when no
		// sensible way over land exists.
		float waterPenalty = 0.0f;
		if (area->IsUnderwater())
		{
			const float dist = length > 0.0f ? length : (area->GetCenter() - fromArea->GetCenter()).Length();
			waterPenalty = dist * (AreaDeepWater(area) ? 9.0f : 0.5f);
		}
		float learnedPenalty = 0.0f;
		if (m_learningEnabled)
		{
			// The existing Transition Experience records NavMesh floor crossings
			// with UNKNOWN traversal. Keep that identity stable; no guessing from
			// geometry is allowed to create a different learned key.
			const std::int64_t fromNode = static_cast<std::int64_t>(fromArea->GetID());
			const std::int64_t toNode = static_cast<std::int64_t>(area->GetID());
			const auto traversal = RCBotNavigationExperience::Traversal::UNKNOWN;
			const auto learned = EmpiresAnalysis::EvaluateLearnedNavigationCost(
				RCBotNavigationExperience::Provider::NAVMESH, fromNode, toNode, traversal);
			learnedPenalty = static_cast<float>(learned.penalty);
			if (learned.penalty > 0.0 && m_observer != nullptr)
				EmpiresAnalysis::RecordLearnedNavigationEdgeConsidered(m_observer,
					RCBotNavigationExperience::Provider::NAVMESH, fromNode, toNode,
					traversal, baseCost,
					baseCost + waterPenalty + dangerPenalty + hotPenalty + vehiclePenalty + observedPenalty + learnedPenalty,
					learned);
		}
		float spreadPenalty = 0.0f;
		if (m_spread.active && ladder == nullptr && elevator == nullptr)
		{
			const float segDist = length > 0.0f ? length : (area->GetCenter() - fromArea->GetCenter()).Length2D();
			const Vector c = area->GetCenter();
			spreadPenalty = RCBotNavSpread::ComputeInfantryCorridorSpreadPenalty(m_spread, c.x, c.y, segDist);
		}
		return baseCost + crouchJumpPenalty + waterPenalty + dangerPenalty + hotPenalty + vehiclePenalty + observedPenalty + learnedPenalty + spreadPenalty;
	}

private:
	ShortestPathCost m_base;
	CBot* m_observer = nullptr;
	float m_now = 0.0f;
	bool m_learningEnabled = false;
	bool m_hasBlocked = false;
	bool m_hasInfPerm = false;
	bool m_hasTimed = false;
	bool m_hasInfBlocked = false;
	bool m_hasObservedInfantry = false;
	RCBotNavStuckBlock::ObservedEdgePolicy m_observedPolicy = RCBotNavStuckBlock::ObservedEdgePolicy::STRICT_BLOCK;
	RCBotNavSpread::InfantrySpreadContext m_spread;
	mutable bool m_hitTimedBlock = false;
	mutable bool m_hitObservedInfantryBlock = false;
	DangerCircles m_danger;
	HotZones m_hot;
};
}

namespace
{
// The navmesh is baked without buildings, so routes run straight through them
// (and through the walls of the barracks bots spawn in). Buildings can also
// appear at runtime, so detours are planned against their real collision.
constexpr float kDetourCell = 32.0f;
// Hull half-width for the detour planner: 16 for players, half the vehicle
// width while BuildVehiclePath runs (a tank followed player detours into the
// vehicle factory bay, run 20261112-120043).
float g_detourHalf = 16.0f;
float DetourMargin() { return 96.0f + (g_detourHalf - 16.0f); }
constexpr float kDetourFloorClearance = 12.0f;
constexpr float kCommanderVehicleRoom = 8.0f;
constexpr int kDetourMaxCells = 8100;

struct BuildingBox
{
	IHandleEntity* handle = nullptr;
	Vector mins = vec3_origin;
	Vector maxs = vec3_origin;
	const char* className = nullptr;
	int entIndex = 0;
	int serial = 0;
	int solidFlags = 0;
	std::vector<IHandleEntity*> parts; // joined engineer walls (JoinedWallBox): all pieces, the box spans them
};

bool IsSolidMovableGateForVehicle(edict_t* edict, const char* name)
{
	if (edict == nullptr || edict->IsFree() || name == nullptr)
		return false;
	const bool isGateDoor = std::strcmp(name, "func_movelinear") == 0 ||
		std::strcmp(name, "func_door") == 0 ||
		std::strcmp(name, "func_door_rotating") == 0;
	bool isLockBrush = false;
	if (!isGateDoor && std::strcmp(name, "func_brush") == 0)
	{
		CBaseEntity* base = edict->GetUnknown() != nullptr ? edict->GetUnknown()->GetBaseEntity() : nullptr;
		const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
		const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, "m_iName") : 0;
		const char* tn = offset != 0 ? *reinterpret_cast<const char* const*>(reinterpret_cast<char*>(base) + offset) : nullptr;
		isLockBrush = EmpiresPerf::IsLockGateBrushName(tn);
	}
	if (!isGateDoor && !isLockBrush)
		return false;
	ICollideable* col = edict->GetCollideable();
	if (col == nullptr || col->GetSolid() == SOLID_NONE || (col->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
		return false;
	return true;
}

std::vector<BuildingBox> CollectSolidBuildings(const edict_t* drivenVehicle = nullptr,
	const CBot* observer = nullptr)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::EntScan);
	std::vector<BuildingBox> boxes;
	int props = 0;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		const bool forVehicle = drivenVehicle != nullptr;
		const bool wallDetourOn = rcbot_empires_nav_wall_detour.GetBool();
		const bool wreckDetourOn = rcbot_empires_nav_wreck_detour.GetBool();

		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			if (!b.solid || b.handle == nullptr || b.edict == drivenVehicle)
				continue;
			BuildingBox box;
			box.handle = b.handle;
			box.mins = b.worldMins;
			box.maxs = b.worldMaxs;
			box.className = b.className;
			box.entIndex = b.entIndex;
			box.serial = b.serial;
			box.solidFlags = b.solidFlags;
			boxes.push_back(box);
		}
		for (const EmpiresSnapshotWall& w : snap.walls)
		{
			if (!w.solid || w.handle == nullptr || w.edict == drivenVehicle)
				continue;
			if (w.isMapWall)
			{
				if (!w.isBuiltMapWall || std::strcmp(w.className, "emp_eng_map_model") != 0)
					continue;
			}
			else
			{
				if (!RCBotNavStuckBlock::ShouldDetourEngineerWall(wallDetourOn, true, w.height, false, forVehicle))
					continue;
				if (!forVehicle && EmpiresBotIsBuildingWall(observer, w.edict))
					continue;
			}
			BuildingBox box;
			box.handle = w.handle;
			box.mins = w.worldMins;
			box.maxs = w.worldMaxs;
			box.className = w.className;
			box.entIndex = w.entIndex;
			box.serial = w.serial;
			box.solidFlags = w.solidFlags;
			boxes.push_back(box);
		}
		for (const EmpiresSnapshotVehicle& v : snap.vehicles)
		{
			if (!v.solid || v.handle == nullptr || v.edict == drivenVehicle)
				continue;
			const bool isCvClass = std::strcmp(v.className, "emp_nf_commander") == 0 ||
				std::strcmp(v.className, "emp_imp_commander") == 0;
			const bool isWreck = wreckDetourOn && v.isWreck &&
				(forVehicle || !EmpiresBotIsClearingWreck(observer, v.edict));
			if (!isCvClass && !isWreck)
				continue;
			if (isWreck && (v.solidFlags & FSOLID_NOT_SOLID) != 0)
				continue;
			BuildingBox box;
			box.handle = v.handle;
			box.mins = v.worldMins;
			box.maxs = v.worldMaxs;
			box.className = v.className;
			box.entIndex = v.entIndex;
			box.serial = v.serial;
			box.solidFlags = v.solidFlags;
			boxes.push_back(box);
		}
		if (forVehicle)
		{
			for (const EmpiresSnapshotBox& pb : snap.physboxes)
			{
				if (pb.handle == nullptr || pb.edict == drivenVehicle)
					continue;
				BuildingBox box;
				box.handle = pb.handle;
				box.mins = pb.worldMins;
				box.maxs = pb.worldMaxs;
				box.className = pb.className;
				box.entIndex = pb.entIndex;
				box.serial = pb.serial;
				box.solidFlags = pb.solidFlags;
				boxes.push_back(box);
			}
			for (const EmpiresSnapshotBox& pd : snap.propDynamics)
			{
				if (pd.handle == nullptr || pd.edict == drivenVehicle)
					continue;
				BuildingBox box;
				box.handle = pd.handle;
				box.mins = pd.worldMins;
				box.maxs = pd.worldMaxs;
				box.className = pd.className;
				box.entIndex = pd.entIndex;
				box.serial = pd.serial;
				box.solidFlags = pd.solidFlags;
				boxes.push_back(box);
				++props;
			}
			// Movable map gates/doors/lock brushes (e.g. emp_dmz) from the per-tick world snapshot.
			for (const EmpiresSnapshotBox& mg : snap.movableGates)
			{
				if (mg.handle == nullptr || mg.edict == drivenVehicle)
					continue;
				BuildingBox box;
				box.handle = mg.handle;
				box.className = mg.className;
				box.entIndex = mg.entIndex;
				box.serial = mg.serial;
				box.solidFlags = mg.solidFlags;
				box.mins = mg.worldMins;
				box.maxs = mg.worldMaxs;
				boxes.push_back(box);
			}
		}
		static int s_loggedPropsSnap = -1;
		if (forVehicle && props != s_loggedPropsSnap)
		{
			s_loggedPropsSnap = props;
			RCBOT_DIAG("[RCBOT2] nav-vehicle-obstacles props=%d total=%zu\n", props, boxes.size());
		}
		return boxes;
	}
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* edict = engine->PEntityOfEntIndex(index);
		if (edict == nullptr || edict == drivenVehicle || edict->IsFree())
			continue;
		const char* name = edict->GetClassName();
		// The physbox only stops vehicles; players walk through it, and it
		// fills the hollow interior of the building it belongs to.
		// The Commander vehicle stands in the base like a building and is just as unknown
		// to the mesh (BE Engineer pushed into emp_imp_commander for 245 s).
		const bool commanderVehicle = name != nullptr &&
			(std::strcmp(name, "emp_nf_commander") == 0 || std::strcmp(name, "emp_imp_commander") == 0);
		// Vehicle routes only: solid prop_dynamic trees/roadblocks and building vehicle physboxes
		// are unknown to the mesh as well (Crossroads 20261122-213339: 19 prop_dynamic + 6 physbox
		// vehicle stalls). Infantry paths stay unchanged (players walk through vehicle physboxes).
		const bool vehicleProp = drivenVehicle != nullptr && name != nullptr && std::strcmp(name, "prop_dynamic") == 0;
		const bool builtMapWall = name != nullptr && std::strcmp(name, "emp_eng_map_model") == 0 &&
			IsBuiltEmpiresMapObject(edict);
		const bool isPhysbox = name != nullptr && std::strstr(name, "physbox") != nullptr;
		// Wave 2 (Stufe 2): detour ALL solid engineer walls > 52 HU (finished OR unfinished),
		// explicitly exempting the wall entity(s) that this specific engineer is actively building/repairing.
		const bool engineerWall = RCBotNavStuckBlock::IsEngineerWallClass(name) &&
			IsSolidTallEngineerWall(edict, drivenVehicle != nullptr) &&
			(drivenVehicle != nullptr || !EmpiresBotIsBuildingWall(observer, edict));
		const bool wreck = rcbot_empires_nav_wreck_detour.GetBool() && EmpiresVehicleIsWreck(edict) &&
			(drivenVehicle != nullptr || !EmpiresBotIsClearingWreck(observer, edict));
		const bool movableGate = drivenVehicle != nullptr && IsSolidMovableGateForVehicle(edict, name);
		if (name == nullptr || (!commanderVehicle && !vehicleProp && !builtMapWall && !engineerWall && !wreck && !movableGate &&
			(std::strncmp(name, "emp_building_", 13) != 0 || (drivenVehicle == nullptr && isPhysbox))))
			continue;
		ICollideable* collideable = edict->GetCollideable();
		IServerEntity* serverEntity = edict->GetIServerEntity();
		if (collideable == nullptr || serverEntity == nullptr ||
			collideable->GetSolid() == SOLID_NONE)
			continue;
		if ((vehicleProp || isPhysbox || wreck) && (collideable->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
			continue;
		BuildingBox box;
		box.handle = serverEntity;
		box.className = name;
		box.entIndex = index;
		box.serial = static_cast<int>(edict->m_NetworkSerialNumber);
		box.solidFlags = collideable->GetSolidFlags();
		collideable->WorldSpaceSurroundingBounds(&box.mins, &box.maxs);
		boxes.push_back(box);
		if (vehicleProp)
			++props;
	}
	static int s_loggedProps = -1;
	if (drivenVehicle != nullptr && props != s_loggedProps)
	{
		s_loggedProps = props;
		RCBOT_DIAG("[RCBOT2] nav-vehicle-obstacles props=%d total=%zu\n", props, boxes.size());
	}
	return boxes;
}

bool InPaddedBox(const Vector& point, const BuildingBox& box, float pad)
{
	return point.x >= box.mins.x - pad && point.x <= box.maxs.x + pad &&
		point.y >= box.mins.y - pad && point.y <= box.maxs.y + pad;
}

// 2D slab test; on a hit, enter is where the segment first touches the box.
bool SegmentHitsBox(const Vector& a, const Vector& b, const BuildingBox& box,
	float pad, float* enter = nullptr)
{
	float tMin = 0.0f;
	float tMax = 1.0f;
	for (int axis = 0; axis < 2; ++axis)
	{
		const float delta = b[axis] - a[axis];
		const float low = box.mins[axis] - pad;
		const float high = box.maxs[axis] + pad;
		if (std::fabs(delta) < 1e-4f)
		{
			if (a[axis] < low || a[axis] > high)
				return false;
			continue;
		}
		float t0 = (low - a[axis]) / delta;
		float t1 = (high - a[axis]) / delta;
		if (t0 > t1)
			std::swap(t0, t1);
		tMin = (std::max)(tMin, t0);
		tMax = (std::min)(tMax, t1);
		if (tMin > tMax)
			return false;
	}
	if (enter != nullptr)
		*enter = tMin;
	return true;
}

bool HullClearOfBuilding(const Vector& a, const Vector& b, const BuildingBox& box, float* fraction = nullptr)
{
	// On foot keep a little room to the Commander vehicle: a detour grazing its corner stopped the bot there for 3 s.
	const float half = g_detourHalf + (g_detourHalf < 17.0f && RCBotNavStuckBlock::IsCommanderVehicleClass(box.className) ?
		kCommanderVehicleRoom : 0.0f);
	Ray_t ray;
	ray.Init(a, b, Vector(-half, -half, 0.0f), Vector(half, half, RCBotNavStuckBlock::kHullHeight));
	trace_t hit;
	if (!box.parts.empty())
	{
		float nearest = 1.0f;
		for (IHandleEntity* part : box.parts)
		{
			enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, part, &hit);
			nearest = (std::min)(nearest, hit.startsolid ? 0.0f : hit.fraction);
		}
		if (fraction != nullptr)
			*fraction = nearest;
		return nearest >= 1.0f;
	}
	enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, box.handle, &hit);
	if (fraction != nullptr)
		*fraction = hit.startsolid ? 0.0f : hit.fraction;
	return !hit.startsolid && hit.fraction >= 1.0f;
}

// Engineer walls are built as chains, behind and into each other. A detour planned round one piece ends at the next
// one (nav-detour-fail no-exit), so pieces without room for a hull between them count as one obstacle.
BuildingBox JoinedWallBox(const BuildingBox& first, const std::vector<BuildingBox>& boxes)
{
	BuildingBox joined = first;
	if (!RCBotNavStuckBlock::IsEngineerWallClass(first.className))
		return joined;
	std::vector<const BuildingBox*> members{&first};
	const float gap = 2.0f * g_detourHalf;
	for (std::size_t m = 0; m < members.size(); ++m)
		for (const BuildingBox& other : boxes)
		{
			const BuildingBox& from = *members[m];
			if (!RCBotNavStuckBlock::IsEngineerWallClass(other.className) || other.mins.x > from.maxs.x + gap ||
				other.maxs.x < from.mins.x - gap || other.mins.y > from.maxs.y + gap || other.maxs.y < from.mins.y - gap ||
				other.mins.z > from.maxs.z || other.maxs.z < from.mins.z)
				continue;
			bool known = false;
			for (const BuildingBox* member : members)
				known = known || member->entIndex == other.entIndex;
			const float x0 = (std::min)(joined.mins.x, other.mins.x), x1 = (std::max)(joined.maxs.x, other.maxs.x);
			const float y0 = (std::min)(joined.mins.y, other.mins.y), y1 = (std::max)(joined.maxs.y, other.maxs.y);
			if (known || x1 - x0 > 1800.0f || y1 - y0 > 1800.0f) // the planning grid must hold it
				continue;
			members.push_back(&other);
			joined.mins = Vector(x0, y0, (std::min)(joined.mins.z, other.mins.z));
			joined.maxs = Vector(x1, y1, (std::max)(joined.maxs.z, other.maxs.z));
		}
	if (members.size() > 1)
		for (const BuildingBox* member : members)
			joined.parts.push_back(member->handle);
	return joined;
}

// A start pressed against a building overlaps it with the widened detour hull and the planner
// cannot run a full hull sweep from that start; however, the center line at chest height MUST
// still stay clear of ALL solid walls/baffles of that building (not only emp_eng_walls), so
// startCell is never placed on the far side of a barracks interior partition (emp_coast #29).
bool LineCrossesWall(const Vector& a, const Vector& b, const BuildingBox& box)
{
	if (!RCBotNavStuckBlock::ShouldCheckDetourStartWallCrossing(box.className))
		return false;
	const float z = (std::max)(a.z, b.z) + 22.0f;
	Ray_t ray;
	ray.Init(Vector(a.x, a.y, z), Vector(b.x, b.y, z));
	trace_t hit;
	if (!box.parts.empty())
	{
		for (IHandleEntity* part : box.parts)
		{
			enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, part, &hit);
			if (!hit.startsolid && hit.fraction < 1.0f)
				return true;
		}
		return false;
	}
	enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, box.handle, &hit);
	return !hit.startsolid && hit.fraction < 1.0f;
}

// Portal points ignore walls: a portal shorter than the vehicle leaves its point at the portal centre, which can
// sit 50 HU from a lane wall (emp_crossroads be_gate1 west lane, 20261124-211547: route point (3771 4900), concrete
// wall at x 3720, half width 105). Measure world walls left and right of the travel direction and move the point
// so both sides keep half the vehicle width, or to the middle of a corridor narrower than the vehicle.
bool VehicleLaneTight(const Vector& point, const Vector& previous, float half)
{
	if (enginetrace == nullptr)
		return false;
	Vector dir = point - previous;
	dir.z = 0.0f;
	if (dir.Length2D() < 1.0f)
		return false;
	dir /= dir.Length2D();
	const Vector left(-dir.y, dir.x, 0.0f);
	const float reach = half + 64.0f;
	const Vector base = point + Vector(0.0f, 0.0f, 40.0f);
	CTraceFilterWorldOnly filter;
	float total = 0.0f;
	for (int sideIndex = 0; sideIndex < 2; ++sideIndex)
	{
		Ray_t ray;
		ray.Init(base, base + (sideIndex == 0 ? left : left * -1.0f) * reach);
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
		if (hit.startsolid)
			return false;
		total += hit.fraction * reach;
	}
	return total < 2.0f * half + 128.0f;
}

Vector KeepVehicleOffWalls(const Vector& point, const Vector& previous, float half, int* shifted)
{
	if (enginetrace == nullptr || TheNavMesh == nullptr || !rcbot_empires_vehicle_wall_clearance.GetBool())
		return point;
	Vector dir = point - previous;
	dir.z = 0.0f;
	const float len = dir.Length2D();
	if (len < 1.0f)
		return point;
	dir /= len;
	const Vector left(-dir.y, dir.x, 0.0f);
	const float reach = half + 64.0f;
	const Vector base = point + Vector(0.0f, 0.0f, 40.0f);
	CTraceFilterWorldOnly filter;
	float room[2];
	for (int sideIndex = 0; sideIndex < 2; ++sideIndex)
	{
		const Vector toward = sideIndex == 0 ? left : left * -1.0f;
		Ray_t ray;
		ray.Init(base, base + toward * reach);
		trace_t hit;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
		if (hit.startsolid)
			return point;
		// Only a wall along the lane counts: a wall ahead hit at an angle (route turning in front of the
		// crossroads BE west exit) moved points along its face (runs 20261124-2336*, 3 give-ups in 10).
		const bool sideWall = hit.fraction < 1.0f &&
			-(hit.plane.normal.x * toward.x + hit.plane.normal.y * toward.y) > 0.9f;
		room[sideIndex] = sideWall ? hit.fraction * reach : reach;
	}
	const float leftRoom = room[0];
	const float rightRoom = room[1];
	// A lane only a little wider than the vehicle (be_gate1 west lane: 303 for 211) needs the middle,
	// not just half a width off each wall.
	const bool tight = leftRoom + rightRoom < 2.0f * half + 128.0f;
	if (!tight && leftRoom >= half && rightRoom >= half)
		return point;
	float shift; // positive = toward the left
	if (tight)
		shift = 0.5f * (leftRoom - rightRoom);
	else if (leftRoom < half)
		shift = -(half - leftRoom);
	else
		shift = half - rightRoom;
	shift = (std::max)(-96.0f, (std::min)(96.0f, shift));
	if (std::fabs(shift) < 4.0f)
		return point;
	Vector moved = point + left * shift;
	const CNavArea* area = TheNavMesh->GetNavArea(moved + Vector(0.0f, 0.0f, 40.0f), 120.0f);
	if (area == nullptr || std::fabs(area->GetZ(moved) - point.z) > 40.0f)
		return point;
	moved.z = area->GetZ(moved);
	if (shifted != nullptr)
		++*shifted;
	return moved;
}

bool HullHitsWorld(const Vector& point)
{
	Ray_t ray;
	ray.Init(point, point, Vector(-g_detourHalf, -g_detourHalf, 0.0f), Vector(g_detourHalf, g_detourHalf, 72.0f));
	CTraceFilterWorldOnly filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	return hit.startsolid;
}

// Verify an off-navmesh detour cell outside a building box actually has solid world floor
// beneath it (TODO 3.6b: prevents Rainbowroad outer refinery corner detours stepping into void).
bool DetourCellHasSolidFloor(const float cx, const float cy, const float z, float& floorZOut)
{
	floorZOut = z;
	if (enginetrace == nullptr)
		return true;
	Ray_t ray;
	ray.Init(Vector(cx, cy, z + 18.0f), Vector(cx, cy, z - RCBotNavPerf::kDetourMaxFloorDrop));
	CTraceFilterWorldOnly filter;
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	if (hit.startsolid || hit.allsolid)
	{
		floorZOut = z;
		return true;
	}
	if (hit.fraction >= 1.0f)
		return false;
	floorZOut = hit.endpos.z;
	return true;
}

bool PlanDetourLegacy(const Vector& from, const Vector& target, float planeZ,
	const BuildingBox& box, const std::vector<BuildingBox>& allBoxes,
	std::vector<Vector>& detour)
{
	const float originX = box.mins.x - DetourMargin();
	const float originY = box.mins.y - DetourMargin();
	const int width = static_cast<int>((box.maxs.x - box.mins.x + 2.0f * DetourMargin()) / kDetourCell) + 1;
	const int height = static_cast<int>((box.maxs.y - box.mins.y + 2.0f * DetourMargin()) / kDetourCell) + 1;
	if (width <= 0 || height <= 0 || width * height > kDetourMaxCells)
		return false;

	// Only buildings whose box reaches the grid can block a cell or a segment inside it. Testing every
	// building of the map per cell cost up to 0.9 s per plan with 38 buildings (22 bots, 20261126-114928).
	std::vector<BuildingBox> boxes;
	{
		const float pad = g_detourHalf + 32.0f;
		const float gx0 = originX - pad, gy0 = originY - pad;
		const float gx1 = originX + (width - 1) * kDetourCell + pad, gy1 = originY + (height - 1) * kDetourCell + pad;
		for (const BuildingBox& other : allBoxes)
			if (other.maxs.x >= gx0 && other.mins.x <= gx1 && other.maxs.y >= gy0 && other.mins.y <= gy1)
				boxes.push_back(other);
	}

	const auto planStart = std::chrono::steady_clock::now();
	int planTraces = 0;
	std::vector<float> cellZ(width * height, planeZ);
	const auto cellPoint = [&](int x, int y)
	{
		return Vector(originX + x * kDetourCell, originY + y * kDetourCell, cellZ[y * width + x]);
	};
	std::vector<char> blocked(width * height, 0);
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			char solid = 1;
			// Spawn floors can sit above the baked mesh. Find the lowest clear
			// hull up to the spawn height, retaining ground level outside.
			const float ceiling = InPaddedBox(from, box, 0.0f) ?
				(std::max)(planeZ, (std::min)(planeZ + 128.0f, from.z + kDetourFloorClearance)) : planeZ;
			const auto solidAt = [&](float z) {
				cellZ[y * width + x] = z;
				const Vector point = cellPoint(x, y);
				++planTraces;
				if (HullHitsWorld(point))
					return true;
				for (const BuildingBox& other : boxes)
					if (InPaddedBox(point, other, 24.0f + g_detourHalf - 16.0f) && !HullClearOfBuilding(point, point, other))
						return true;
				return false;
			};
			// Lowest clear height in 4 steps, searched in 16 steps first and refined below the first clear one:
			// a cell inside a building is solid at every height and cost 33 traces (NF factory bay start,
			// 20261126-123257: failed plans of 0.36-0.44 s).
			float clearZ = -1.0e9f;
			float coarse = planeZ;
			for (; coarse <= ceiling + 0.1f; coarse += 16.0f)
				if (!solidAt(coarse))
				{
					clearZ = coarse;
					break;
				}
			if (clearZ < -1.0e8f && coarse - 16.0f < ceiling - 0.1f && !solidAt(ceiling))
				clearZ = ceiling;
			if (clearZ > -1.0e8f)
			{
				for (float z = clearZ - 12.0f; z < clearZ; z += 4.0f)
					if (z >= planeZ && !solidAt(z))
					{
						clearZ = z;
						break;
					}
				const Vector cellPos(originX + x * kDetourCell, originY + y * kDetourCell, clearZ);
				const bool inPrimaryBox = InPaddedBox(cellPos, box, 24.0f + g_detourHalf - 16.0f);
				bool hasMeshFloor = false;
				if (TheNavMesh != nullptr)
				{
					const CNavArea* meshArea = TheNavMesh->GetNavArea(Vector(cellPos.x, cellPos.y, planeZ + 64.0f), 256.0f);
					if (meshArea != nullptr && std::fabs((meshArea->GetZ(cellPos.x, cellPos.y) + kDetourFloorClearance) - planeZ) <= 96.0f)
						hasMeshFloor = true;
				}
				float floorZ = clearZ;
				const bool floorHit = (hasMeshFloor || inPrimaryBox) ? true :
					DetourCellHasSolidFloor(cellPos.x, cellPos.y, clearZ, floorZ);
				if (RCBotNavPerf::DetourCellFloorAllowed(hasMeshFloor, inPrimaryBox, floorHit, clearZ, floorZ))
				{
					cellZ[y * width + x] = clearZ;
					solid = 0;
				}
			}
			blocked[y * width + x] = solid;
		}

	const auto gridDone = std::chrono::steady_clock::now();
	// Enter the grid where the segment reaches it; a start inside stays put.
	Vector entry(from.x, from.y, planeZ);
	float enter = 0.0f;
	if (SegmentHitsBox(from, target, box, DetourMargin() - kDetourCell, &enter) && enter > 0.0f)
	{
		const Vector along = from + (target - from) * enter;
		entry = Vector(along.x, along.y, planeZ);
	}

	// A bot that has just spawned is still falling; at that height its hull
	// overlaps the barracks model. Start from the first clear height below.
	Vector actualEntry(entry.x, entry.y, (std::max)(entry.z, from.z + kDetourFloorClearance));
	const auto entrySolid = [&](const Vector& point)
	{
		for (const BuildingBox& other : boxes)
			if (!HullClearOfBuilding(point, point, other))
				return true;
		return HullHitsWorld(point);
	};
	while (actualEntry.z - 4.0f >= entry.z && entrySolid(actualEntry))
		actualEntry.z -= 4.0f;

	// A bot pressed against a building overlaps it with the widened detour
	// hull, so every segment from its position starts solid and no cell is
	// reachable (run 20261120-201110: NF engineer wedged between CV and radar
	// for 8 min, nearest=FLT_MAX). Ignore buildings the start already
	// overlaps; the cells themselves stay outside every building.
	std::vector<char> startOverlaps(boxes.size(), 0);
	for (size_t i = 0; i < boxes.size(); ++i)
		startOverlaps[i] = HullClearOfBuilding(actualEntry, actualEntry, boxes[i]) ? 0 : 1;

	int startCell = -1;
	float startDistance = (std::numeric_limits<float>::max)();
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x)
		{
			if (blocked[y * width + x])
				continue;
			bool reachable = true;
			for (size_t i = 0; i < boxes.size() && reachable; ++i)
				if (startOverlaps[i] ? LineCrossesWall(actualEntry, cellPoint(x, y), boxes[i]) :
					!HullClearOfBuilding(actualEntry, cellPoint(x, y), boxes[i]))
					reachable = false;
			if (!reachable) continue;
			const float distance = (cellPoint(x, y) - entry).Length();
			if (distance < startDistance)
			{
				startDistance = distance;
				startCell = y * width + x;
			}
		}
	if (startCell < 0 || startDistance > kDetourCell * 4.0f)
	{
		RCBOT_DIAG("[RCBOT2] nav-detour-fail reason=no-start entry=(%.0f %.0f %.0f) nearest=%.0f box=(%.0f %.0f)-(%.0f %.0f)\n",
			entry.x, entry.y, actualEntry.z, startDistance, box.mins.x, box.mins.y, box.maxs.x, box.maxs.y);
		return false;
	}

	std::vector<float> cost(width * height, (std::numeric_limits<float>::max)());
	std::vector<int> parent(width * height, -1);
	using QueueEntry = std::pair<float, int>;
	std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> open;
	cost[startCell] = 0.0f;
	open.push({0.0f, startCell});
	while (!open.empty())
	{
		const QueueEntry current = open.top();
		open.pop();
		if (current.first > cost[current.second])
			continue;
		const int cx = current.second % width;
		const int cy = current.second / width;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				if (dx == 0 && dy == 0)
					continue;
				const int nx = cx + dx;
				const int ny = cy + dy;
				if (nx < 0 || ny < 0 || nx >= width || ny >= height ||
					blocked[ny * width + nx])
					continue;
				if (dx != 0 && dy != 0 &&
					(blocked[cy * width + nx] || blocked[ny * width + cx]))
					continue;
				const float rise = cellZ[ny * width + nx] - cellZ[current.second];
				if (rise > 40.0f || rise < -200.0f)
					continue;
				const float step = (dx != 0 && dy != 0) ? 1.4142f : 1.0f;
				const float nextCost = current.first + step * kDetourCell;
				const int next = ny * width + nx;
				if (nextCost < cost[next])
				{
					cost[next] = nextCost;
					parent[next] = current.second;
					open.push({nextCost, next});
				}
			}
	}

	// Leave the building at the cell with the shortest total way to the target
	// from which the rest of the way is really free.
	const Vector targetAtPlane(target.x, target.y, planeZ);
	std::vector<QueueEntry> exits;
	for (int cell = 0; cell < width * height; ++cell)
	{
		if (cost[cell] == (std::numeric_limits<float>::max)())
			continue;
		const Vector point = cellPoint(cell % width, cell / width);
		if (!InPaddedBox(point, box, 48.0f))
			exits.push_back({cost[cell] + (point - targetAtPlane).Length(), cell});
	}
	std::sort(exits.begin(), exits.end());
	int exitCell = -1;
	if (InPaddedBox(target, box, 48.0f))
	{
		// The route ends at the building itself: walk to the free cell nearest
		// to the target instead of looking for a way past the building. If the
		// target sits inside solid building geometry (e.g. barracks/refinery
		// center), accept the nearest free cell outside the wall rather than
		// failing with no-exit.
		const bool targetSolid = !HullClearOfBuilding(targetAtPlane, targetAtPlane, box);
		float nearest = targetSolid ? (std::numeric_limits<float>::max)() : kDetourCell * 2.0f;
		for (int cell = 0; cell < width * height; ++cell)
		{
			if (cost[cell] == (std::numeric_limits<float>::max)())
				continue;
			const float distance = (cellPoint(cell % width, cell / width) - targetAtPlane).Length();
			if (distance < nearest)
			{
				nearest = distance;
				exitCell = cell;
			}
		}
	}
	for (const QueueEntry& candidate : exits)
	{
		if (exitCell >= 0)
			break;
		const Vector point = cellPoint(candidate.second % width, candidate.second / width);
		if (HullClearOfBuilding(point, targetAtPlane, box))
		{
			exitCell = candidate.second;
			break;
		}
	}
	if (exitCell < 0)
	{
		RCBOT_DIAG("[RCBOT2] nav-detour-fail reason=no-exit exits=%zu z=%.0f target=(%.0f %.0f %.0f) box=(%.0f %.0f)-(%.0f %.0f)\n",
			exits.size(), planeZ, target.x, target.y, target.z, box.mins.x, box.mins.y, box.maxs.x, box.maxs.y);
		return false;
	}

	const auto searchDone = std::chrono::steady_clock::now();
	int smoothTraces = 0;
	std::vector<int> cells;
	for (int cell = exitCell; cell != -1; cell = parent[cell])
		cells.push_back(cell);
	std::reverse(cells.begin(), cells.end());
	Vector first = cellPoint(startCell % width, startCell / width);
	first.z -= kDetourFloorClearance;
	detour.push_back(first);

	const auto lineFree = [&](int fromCell, int toCell)
	{
		const Vector start = cellPoint(fromCell % width, fromCell / width);
		const Vector end = cellPoint(toCell % width, toCell / width);
		for (const BuildingBox& other : boxes)
			if (!HullClearOfBuilding(start, end, other))
				return false;
		Ray_t ray;
		ray.Init(start, end, Vector(-16, -16, 0), Vector(16, 16, 72));
		CTraceFilterWorldOnly filter;
		trace_t hit;
		++smoothTraces;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
		if (hit.startsolid || hit.fraction < 1.0f)
			return false;
		const int steps = (std::max)(1, static_cast<int>((end - start).Length() / 8.0f));
		for (int i = 0; i <= steps; ++i)
		{
			const Vector sample = start + (end - start) * (static_cast<float>(i) / steps);
			const int x = static_cast<int>((sample.x - originX) / kDetourCell + 0.5f);
			const int y = static_cast<int>((sample.y - originY) / kDetourCell + 0.5f);
			if (x < 0 || y < 0 || x >= width || y >= height || blocked[y * width + x])
				return false;
		}
		return true;
	};

	// Keep only the corners, so bots do not zigzag along the grid.
	std::size_t anchor = 0;
	while (anchor + 1 < cells.size())
	{
		std::size_t furthest = anchor + 1;
		for (std::size_t probe = cells.size() - 1; probe > anchor + 1; --probe)
			if (lineFree(cells[anchor], cells[probe]))
			{
				furthest = probe;
				break;
			}
		Vector corner = cellPoint(cells[furthest] % width, cells[furthest] / width);
		corner.z -= kDetourFloorClearance;
		detour.push_back(corner);
		anchor = furthest;
	}
	{
		const auto done = std::chrono::steady_clock::now();
		const auto us = [](auto a, auto b) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()); };
		if (us(planStart, done) >= 20000)
			RCBOT_DIAG("[RCBOT2] nav-detour-cost building=%s cells=%d grid_us=%lld grid_traces=%d search_us=%lld smooth_us=%lld smooth_traces=%d path_cells=%zu\n",
				box.className, width * height, us(planStart, gridDone), planTraces, us(gridDone, searchDone), us(searchDone, done),
				smoothTraces, cells.size());
	}
	return true;
}

// Human test 26.11. (22 bots, hitches up to 290 ms): the old planner traced every cell of the grid around the
// building on every request (~3000 hull traces) and looked for the start cell among all cells with a building
// trace each. Like 0 A.D. (static obstructions rasterised once into the navcell grid, not per path): cells are
// evaluated only when the search reaches them and kept per building for 15 s for every bot; the start cell is
// searched only within the 4 cells the old planner accepted; A* with the straight 2D distance to the target
// pops exits in the old order (cost + distance), so the first clear exit is the old choice.
namespace
{
struct DetourGridCache
{
	int bx0, by0, bx1, by1, planeZ, half, sig, ceiling, cellSizeInt;
	float until;
	int width, height;
	float originX, originY;
	std::vector<signed char> state; // -1 unknown, 0 free, 1 blocked
	std::vector<float> cellZ;
};
std::vector<DetourGridCache> g_detourGridCache;
}

bool PlanDetourFast(const Vector& from, const Vector& target, float planeZ,
	const BuildingBox& box, const std::vector<BuildingBox>& allBoxes,
	std::vector<Vector>& detour, const Vector* entryHint = nullptr)
{
	const bool walls = RCBotNavStuckBlock::IsEngineerWallClass(box.className);
	const bool forVehicle = g_detourHalf >= 48.0f;
	const float boxArea2D = (std::max)(0.0f, box.maxs.x - box.mins.x) * (std::max)(0.0f, box.maxs.y - box.mins.y);
	const float cellSize = RCBotNavPerf::DetourCellSize(g_detourHalf, boxArea2D);
	const float qPlaneZ = RCBotNavPerf::QuantizeDetourPlaneZ(planeZ);
	const float margin = DetourMargin() + (box.parts.empty() ? 0.0f : 96.0f);
	const float originX = box.mins.x - margin;
	const float originY = box.mins.y - margin;
	const int width = static_cast<int>((box.maxs.x - box.mins.x + 2.0f * margin) / cellSize) + 1;
	const int height = static_cast<int>((box.maxs.y - box.mins.y + 2.0f * margin) / cellSize) + 1;
	if (width <= 0 || height <= 0 || width * height > kDetourMaxCells)
		return false;
	const auto planStart = std::chrono::steady_clock::now();
	int planTraces = 0, evaluated = 0;

	std::vector<BuildingBox> boxes;
	int sig = 0;
	{
		const float pad = g_detourHalf + 32.0f;
		const float gx0 = originX - pad, gy0 = originY - pad;
		const float gx1 = originX + (width - 1) * cellSize + pad, gy1 = originY + (height - 1) * cellSize + pad;
		for (const BuildingBox& other : allBoxes)
			if (other.maxs.x >= gx0 && other.mins.x <= gx1 && other.maxs.y >= gy0 && other.mins.y <= gy1)
			{
				boxes.push_back(other);
				sig = sig * 31 + other.entIndex * 3 + other.solidFlags * 5 +
					RCBotNavPerf::QuantizeDetourSigCoord(other.mins.x) +
					7 * RCBotNavPerf::QuantizeDetourSigCoord(other.mins.y) +
					13 * RCBotNavPerf::QuantizeDetourSigCoord(other.maxs.x) +
					17 * RCBotNavPerf::QuantizeDetourSigCoord(other.maxs.y) +
					19 * RCBotNavPerf::QuantizeDetourSigCoord(other.mins.z) +
					23 * RCBotNavPerf::QuantizeDetourSigCoord(other.maxs.z);
			}
	}

	const bool fromInBox = InPaddedBox(from, box, 0.0f);
	const float groundRise = qPlaneZ + (walls && !forVehicle ? 64.0f : 0.0f);
	const bool shareInside = rcbot_empires_nav_detour_share_inside.GetBool();
	const float startTop = (std::min)(qPlaneZ + 128.0f, from.z + kDetourFloorClearance);
	const float ceiling = fromInBox ?
		(std::max)(groundRise, shareInside ? std::floor(startTop / 8.0f + 0.5f) * 8.0f : startTop) : groundRise;
	const bool shareable = ceiling <= groundRise + 0.1f || shareInside;
	DetourGridCache local;
	DetourGridCache* grid = nullptr;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	constexpr float kGridSeconds = 45.0f;
	const int cellSizeInt = static_cast<int>(cellSize);
	if (shareable)
	{
		const int key[9] = {int(box.mins.x), int(box.mins.y), int(box.maxs.x), int(box.maxs.y), int(qPlaneZ),
			int(g_detourHalf), sig, int(std::floor(ceiling)), cellSizeInt};
		g_detourGridCache.erase(std::remove_if(g_detourGridCache.begin(), g_detourGridCache.end(),
			[&](const DetourGridCache& c) { return now >= c.until || now < c.until - kGridSeconds; }), g_detourGridCache.end());
		for (DetourGridCache& c : g_detourGridCache)
			if (c.bx0 == key[0] && c.by0 == key[1] && c.bx1 == key[2] && c.by1 == key[3] && c.planeZ == key[4] &&
				c.half == key[5] && c.sig == key[6] && c.ceiling == key[7] && c.cellSizeInt == key[8] &&
				c.width == width && c.height == height)
			{
				grid = &c;
				break;
			}
		if (grid == nullptr)
		{
			if (g_detourGridCache.size() >= 96)
				g_detourGridCache.erase(g_detourGridCache.begin());
			g_detourGridCache.push_back({key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7], key[8],
				now + kGridSeconds, width, height, originX, originY,
				std::vector<signed char>(width * height, -1), std::vector<float>(width * height, qPlaneZ)});
			grid = &g_detourGridCache.back();
		}
	}
	else
	{
		local = {0, 0, 0, 0, 0, 0, 0, 0, cellSizeInt, 0.0f, width, height, originX, originY,
			std::vector<signed char>(width * height, -1), std::vector<float>(width * height, qPlaneZ)};
		grid = &local;
	}
	std::vector<signed char>& state = grid->state;
	std::vector<float>& cellZ = grid->cellZ;
	const auto cellPoint = [&](int x, int y)
	{
		return Vector(originX + x * cellSize, originY + y * cellSize, cellZ[y * width + x]);
	};
	const float buildingPad = 24.0f + g_detourHalf - 16.0f;
	const float coarseStep = RCBotNavPerf::DetourCoarseStep();
	const float fineStep = RCBotNavPerf::DetourFineStep();
	const auto evalCell = [&](int x, int y)
	{
		const int idx = y * width + x;
		if (state[idx] >= 0)
			return state[idx] != 0;
		++evaluated;
		const float cx = originX + x * cellSize;
		const float cy = originY + y * cellSize;
		// Follow the navmesh ground elevation at (cx, cy) so forward barracks and other
		// buildings on sloped terrain never mark rising/falling ground as solid walls.
		float localFloorZ = qPlaneZ;
		bool hasNavMeshFloor = false;
		if (TheNavMesh != nullptr)
		{
			const CNavArea* meshArea = TheNavMesh->GetNavArea(Vector(cx, cy, qPlaneZ + 64.0f), 256.0f);
			if (meshArea != nullptr)
			{
				const float mz = meshArea->GetZ(cx, cy) + kDetourFloorClearance;
				if (std::fabs(mz - qPlaneZ) <= 96.0f)
				{
					localFloorZ = mz;
					hasNavMeshFloor = true;
				}
			}
		}
		const Vector probeXY(cx, cy, localFloorZ);
		const bool cellInBox = InPaddedBox(probeXY, box, buildingPad);
		const float localCeil = RCBotNavPerf::DetourLocalCeiling(
			localFloorZ, ceiling, forVehicle, walls, fromInBox, cellInBox);
		const auto testAt = [&](float z, bool& hitBuildingOut) -> bool {
			hitBuildingOut = false;
			cellZ[idx] = z;
			const Vector point(cx, cy, z);
			++planTraces;
			// Check the primary building first when inside its XY pad: skips HullHitsWorld on solid interior cells.
			if (cellInBox && RCBotNavStuckBlock::HullSharesBoxHeight(z, box.mins.z, box.maxs.z) &&
				!HullClearOfBuilding(point, point, box))
			{
				hitBuildingOut = true;
				return true;
			}
			if (HullHitsWorld(point))
				return true;
			for (const BuildingBox& other : boxes)
			{
				if (other.handle == box.handle && box.parts.empty())
					continue;
				if (RCBotNavStuckBlock::HullSharesBoxHeight(z, other.mins.z, other.maxs.z) &&
					InPaddedBox(point, other, buildingPad) && !HullClearOfBuilding(point, point, other))
				{
					hitBuildingOut = true;
					return true;
				}
			}
			return false;
		};
		float clearZ = -1.0e9f;
		bool hitBld = false;
		if (!testAt(localFloorZ, hitBld))
		{
			clearZ = localFloorZ;
		}
		else if (fromInBox && cellInBox && localCeil > localFloorZ + 0.1f)
		{
			// Spawning inside a barracks/VF: probe the spawn floor ceiling first (1 trace for
			// open spawn-room cells), and if blocked (e.g. lowered doorway lintel), still probe
			// intermediate 32-HU steps so doorway ramps stay open (fixes barracks no-exit).
			bool ceilHitBld = false;
			if (!testAt(localCeil, ceilHitBld))
			{
				clearZ = localCeil;
				for (float z = localCeil - 16.0f; z > localFloorZ + 0.1f; z -= 16.0f)
				{
					bool refineBld = false;
					if (!testAt(z, refineBld))
						clearZ = z;
					else
						break;
				}
				if (clearZ - fineStep > localFloorZ + 0.1f)
				{
					bool refineBld = false;
					if (!testAt(clearZ - fineStep, refineBld))
						clearZ -= fineStep;
				}
			}
			else
			{
				const float midStep = RCBotNavPerf::DetourInsideFallbackStep(localFloorZ, localCeil);
				for (float coarse = localFloorZ + midStep; coarse < localCeil - 0.1f; coarse += midStep)
				{
					bool stepBld = false;
					if (!testAt(coarse, stepBld))
					{
						clearZ = coarse;
						break;
					}
				}
				if (clearZ > -1.0e8f)
				{
					for (float z = clearZ - midStep + fineStep; z < clearZ; z += fineStep)
					{
						bool refineBld = false;
						if (z >= localFloorZ && !testAt(z, refineBld))
						{
							clearZ = z;
							break;
						}
					}
				}
			}
		}
		else if (!hitBld && localCeil > localFloorZ + 0.1f)
		{
			// Outside a building: only climb above localFloorZ when world ground (slope) blocked it,
			// never scan upward into a solid building wall.
			float coarse = localFloorZ + coarseStep;
			for (; coarse <= localCeil + 0.1f; coarse += coarseStep)
			{
				bool stepBld = false;
				if (!testAt(coarse, stepBld))
				{
					clearZ = coarse;
					break;
				}
				if (stepBld)
					break;
			}
			if (clearZ < -1.0e8f && coarse - coarseStep < localCeil - 0.1f)
			{
				bool ceilBld = false;
				if (!testAt(localCeil, ceilBld))
					clearZ = localCeil;
			}
			if (clearZ > -1.0e8f)
			{
				for (float z = clearZ - coarseStep + fineStep; z < clearZ; z += fineStep)
				{
					bool refineBld = false;
					if (z >= localFloorZ && !testAt(z, refineBld))
					{
						clearZ = z;
						break;
					}
				}
			}
		}
		signed char solid = 1;
		if (clearZ > -1.0e8f)
		{
			float floorZ = clearZ;
			const bool floorHit = (hasNavMeshFloor || cellInBox) ? true :
				DetourCellHasSolidFloor(cx, cy, clearZ, floorZ);
			if (RCBotNavPerf::DetourCellFloorAllowed(hasNavMeshFloor, cellInBox, floorHit, clearZ, floorZ))
			{
				cellZ[idx] = clearZ;
				solid = 0;
			}
		}
		state[idx] = solid;
		return solid != 0;
	};

	Vector entry(from.x, from.y, qPlaneZ);
	float enter = 0.0f;
	if (SegmentHitsBox(from, target, box, margin - cellSize, &enter) && enter > 0.0f)
	{
		const Vector along = from + (target - from) * enter;
		entry = Vector(along.x, along.y, along.z + kDetourFloorClearance);
	}
	else if (SegmentHitsBox(from, target, box, margin, &enter) && enter > 0.0f)
	{
		const Vector along = from + (target - from) * enter;
		entry = Vector(along.x, along.y, along.z + kDetourFloorClearance);
	}
	else if (entryHint != nullptr && !InPaddedBox(from, box, margin) &&
		SegmentHitsBox(from, *entryHint, box, margin - cellSize, &enter) && enter > 0.0f)
	{
		// Advancing 'last' past the building can bend the chord (from -> target) away from
		// the grid box even though (from -> b) entered it; use the original segment's entry.
		const Vector along = from + (*entryHint - from) * enter;
		entry = Vector(along.x, along.y, along.z + kDetourFloorClearance);
	}
	else
	{
		entry.z = (std::max)(qPlaneZ, from.z + kDetourFloorClearance);
	}
	Vector actualEntry(entry.x, entry.y, (std::max)(entry.z, from.z + kDetourFloorClearance));
	const auto entrySolid = [&](const Vector& point)
	{
		for (const BuildingBox& other : boxes)
			if (RCBotNavStuckBlock::HullSharesBoxHeight(point.z, other.mins.z, other.maxs.z) &&
				!HullClearOfBuilding(point, point, other))
				return true;
		return HullHitsWorld(point);
	};
	const float entryFloor = (std::min)(entry.z, qPlaneZ);
	while (actualEntry.z - 4.0f >= entryFloor && entrySolid(actualEntry))
		actualEntry.z -= 4.0f;
	std::vector<char> startOverlaps(boxes.size(), 0);
	for (size_t i = 0; i < boxes.size(); ++i)
		startOverlaps[i] = HullClearOfBuilding(actualEntry, actualEntry, boxes[i]) ? 0 : 1;

	// Start cell: check candidates in nearest-first 2D order and stop on the first reachable free cell.
	int startCell = -1;
	float startDistance = (std::numeric_limits<float>::max)();
	{
		const float maxStartDist = (std::max)(128.0f, cellSize * 4.0f);
		const float rawX = (entry.x - originX) / cellSize;
		const float rawY = (entry.y - originY) / cellSize;
		const int ex = static_cast<int>(std::floor(rawX));
		const int ey = static_cast<int>(std::floor(rawY));
		const auto offsets = RCBotNavPerf::BuildNearestStartOffsets(
			rawX - static_cast<float>(ex), rawY - static_cast<float>(ey), cellSize, maxStartDist);
		for (const RCBotNavPerf::GridCellOffset& off : offsets)
		{
			const int x = ex + off.dx;
			const int y = ey + off.dy;
			if (x < 0 || y < 0 || x >= width || y >= height)
				continue;
			if (evalCell(x, y))
				continue;
			const Vector point = cellPoint(x, y);
			const float distance = (point - entry).Length();
			if (distance > maxStartDist)
				continue;
			bool reachable = true;
			for (size_t i = 0; i < boxes.size() && reachable; ++i)
				if (startOverlaps[i] ? LineCrossesWall(actualEntry, point, boxes[i]) : !HullClearOfBuilding(actualEntry, point, boxes[i]))
					reachable = false;
			if (reachable)
			{
				startCell = y * width + x;
				startDistance = distance;
				break;
			}
		}
	}
	if (startCell < 0)
	{
		RCBOT_DIAG("[RCBOT2] nav-detour-fail reason=no-start entry=(%.0f %.0f %.0f) nearest=%.0f box=(%.0f %.0f)-(%.0f %.0f)\n",
			entry.x, entry.y, actualEntry.z, startDistance, box.mins.x, box.mins.y, box.maxs.x, box.maxs.y);
		return false;
	}
	const auto gridDone = std::chrono::steady_clock::now();

	const Vector targetAtPlane(target.x, target.y, target.z + kDetourFloorClearance);
	const bool targetInBox = InPaddedBox(target, box, 48.0f);
	const bool targetSolid = targetInBox && !HullClearOfBuilding(targetAtPlane, targetAtPlane, box);
	const auto heuristic = [&](int cell)
	{
		const float dx = originX + (cell % width) * cellSize - target.x;
		const float dy = originY + (cell / width) * cellSize - target.y;
		return std::sqrt(dx * dx + dy * dy);
	};
	std::vector<float> cost(width * height, (std::numeric_limits<float>::max)());
	std::vector<int> parent(width * height, -1);
	using QueueEntry = std::pair<float, int>;
	std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> open;
	cost[startCell] = 0.0f;
	open.push({heuristic(startCell), startCell});
	int exitCell = -1;
	int exitChecks = 0;
	int bestTargetCell = -1;
	float bestTargetDist = (std::numeric_limits<float>::max)();
	int expansionsSinceBest = 0;
	constexpr int kMaxDetourEvals = 900;
	while (!open.empty())
	{
		const QueueEntry current = open.top();
		open.pop();
		const int cur = current.second;
		if (current.first - heuristic(cur) > cost[cur] + 0.01f)
			continue;
		const int cx = cur % width;
		const int cy = cur / width;
		const Vector point = cellPoint(cx, cy);
		if (targetInBox)
		{
			const float d = (point - targetAtPlane).Length2D();
			if (d + 0.25f * cellSize < bestTargetDist)
			{
				bestTargetDist = d;
				bestTargetCell = cur;
				expansionsSinceBest = 0;
			}
			else
			{
				if (d < bestTargetDist)
				{
					bestTargetDist = d;
					bestTargetCell = cur;
				}
				++expansionsSinceBest;
			}
			if (RCBotNavPerf::ShouldStopTargetInBoxSearch(targetSolid, bestTargetDist, cellSize, expansionsSinceBest))
			{
				exitCell = bestTargetCell;
				break;
			}
		}
		else if (!InPaddedBox(point, box, 48.0f))
		{
			++exitChecks;
			if (HullClearOfBuilding(point, targetAtPlane, box))
			{
				exitCell = cur;
				break;
			}
		}
		if (evaluated >= kMaxDetourEvals)
			break;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				if (dx == 0 && dy == 0)
					continue;
				const int nx = cx + dx;
				const int ny = cy + dy;
				if (nx < 0 || ny < 0 || nx >= width || ny >= height || evalCell(nx, ny))
					continue;
				if (dx != 0 && dy != 0 && (evalCell(nx, cy) || evalCell(cx, ny)))
					continue;
				const float rise = cellZ[ny * width + nx] - cellZ[cur];
				if (rise > 40.0f || rise < -200.0f)
					continue;
				const float step = (dx != 0 && dy != 0) ? 1.4142f : 1.0f;
				const float nextCost = cost[cur] + step * cellSize;
				const int next = ny * width + nx;
				if (nextCost < cost[next])
				{
					cost[next] = nextCost;
					parent[next] = cur;
					open.push({nextCost + heuristic(next), next});
				}
			}
	}
	if (targetInBox && exitCell < 0 && bestTargetCell >= 0)
	{
		const float maxAccept = targetSolid ? (std::numeric_limits<float>::max)() : cellSize * 2.5f;
		if (bestTargetDist <= maxAccept)
			exitCell = bestTargetCell;
	}
	if (exitCell < 0)
	{
		RCBOT_DIAG("[RCBOT2] nav-detour-fail reason=no-exit exits=%d z=%.0f target=(%.0f %.0f %.0f) box=(%.0f %.0f)-(%.0f %.0f) plan_us=%lld\n",
			exitChecks, qPlaneZ, target.x, target.y, target.z, box.mins.x, box.mins.y, box.maxs.x, box.maxs.y,
			static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - planStart).count()));
		return false;
	}
	const auto searchDone = std::chrono::steady_clock::now();

	std::vector<int> cells;
	for (int cell = exitCell; cell != -1; cell = parent[cell])
		cells.push_back(cell);
	std::reverse(cells.begin(), cells.end());
	Vector first = cellPoint(startCell % width, startCell / width);
	first.z -= kDetourFloorClearance;
	detour.push_back(first);

	int smoothTraces = 0;
	const auto lineFree = [&](int fromCell, int toCell)
	{
		const Vector start = cellPoint(fromCell % width, fromCell / width);
		const Vector end = cellPoint(toCell % width, toCell / width);
		const int steps = (std::max)(1, static_cast<int>((end - start).Length() / (cellSize * 0.25f)));
		for (int i = 0; i <= steps; ++i)
		{
			const Vector sample = start + (end - start) * (static_cast<float>(i) / steps);
			const int x = static_cast<int>((sample.x - originX) / cellSize + 0.5f);
			const int y = static_cast<int>((sample.y - originY) / cellSize + 0.5f);
			if (x < 0 || y < 0 || x >= width || y >= height || evalCell(x, y))
				return false;
		}
		for (const BuildingBox& other : boxes)
			if (!HullClearOfBuilding(start, end, other))
				return false;
		Ray_t ray;
		ray.Init(start, end, Vector(-16, -16, 0), Vector(16, 16, 72));
		CTraceFilterWorldOnly filter;
		trace_t hit;
		++smoothTraces;
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
		return !hit.startsolid && hit.fraction >= 1.0f;
	};
	std::size_t anchor = 0;
	while (anchor + 1 < cells.size())
	{
		std::size_t furthest = anchor + 1;
		for (std::size_t probe = cells.size() - 1; probe > anchor + 1; --probe)
			if (lineFree(cells[anchor], cells[probe]))
			{
				furthest = probe;
				break;
			}
		Vector corner = cellPoint(cells[furthest] % width, cells[furthest] / width);
		corner.z -= kDetourFloorClearance;
		detour.push_back(corner);
		anchor = furthest;
	}
	{
		const auto done = std::chrono::steady_clock::now();
		const auto us = [](auto a, auto b) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()); };
		if (us(planStart, done) >= 20000)
			RCBOT_DIAG("[RCBOT2] nav-detour-cost fast=1 building=%s cells=%d evaluated=%d grid_us=%lld grid_traces=%d search_us=%lld smooth_us=%lld smooth_traces=%d path_cells=%zu shared=%d\n",
				box.className, width * height, evaluated, us(planStart, gridDone), planTraces, us(gridDone, searchDone),
				us(searchDone, done), smoothTraces, cells.size(), shareable ? 1 : 0);
	}
	return true;
}

bool PlanDetour(const Vector& from, const Vector& target, float planeZ,
	const BuildingBox& box, const std::vector<BuildingBox>& allBoxes,
	std::vector<Vector>& detour, const Vector* entryHint = nullptr)
{
	const int mode = rcbot_empires_nav_detour_fast.GetInt();
	if (mode != 2)
		return mode != 0 ? PlanDetourFast(from, target, planeZ, box, allBoxes, detour, entryHint) :
			PlanDetourLegacy(from, target, planeZ, box, allBoxes, detour);
	// 2 = check: plan both ways, use the fast result, log how far the old corners are from the new ones.
	std::vector<Vector> old;
	const auto t0 = std::chrono::steady_clock::now();
	const bool fastOk = PlanDetourFast(from, target, planeZ, box, allBoxes, detour, entryHint);
	const auto t1 = std::chrono::steady_clock::now();
	const bool oldOk = PlanDetourLegacy(from, target, planeZ, box, allBoxes, old);
	const auto t2 = std::chrono::steady_clock::now();
	float maxGap = 0.0f;
	if (fastOk && oldOk)
	{
		const auto gapTo = [](const Vector& p, const std::vector<Vector>& line)
		{
			float best = (std::numeric_limits<float>::max)();
			for (std::size_t i = 0; i + 1 < line.size(); ++i)
			{
				const Vector a = line[i], b = line[i + 1];
				const Vector ab(b.x - a.x, b.y - a.y, 0.0f);
				const float len2 = ab.x * ab.x + ab.y * ab.y;
				float t = len2 > 0.0f ? ((p.x - a.x) * ab.x + (p.y - a.y) * ab.y) / len2 : 0.0f;
				t = (std::max)(0.0f, (std::min)(1.0f, t));
				const float dx = p.x - (a.x + ab.x * t), dy = p.y - (a.y + ab.y * t);
				best = (std::min)(best, std::sqrt(dx * dx + dy * dy));
			}
			if (line.size() == 1)
				best = std::sqrt((p.x - line[0].x) * (p.x - line[0].x) + (p.y - line[0].y) * (p.y - line[0].y));
			return best;
		};
		for (const Vector& p : old)
			maxGap = (std::max)(maxGap, gapTo(p, detour));
		for (const Vector& p : detour)
			maxGap = (std::max)(maxGap, gapTo(p, old));
	}
	const auto us = [](auto a, auto b) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count()); };
	RCBOT_DIAG("[RCBOT2] nav-detour-compare building=%s fast_ok=%d old_ok=%d fast_corners=%zu old_corners=%zu max_gap=%.0f fast_us=%lld old_us=%lld\n",
		box.className, fastOk ? 1 : 0, oldOk ? 1 : 0, detour.size(), old.size(), maxGap, us(t0, t1), us(t1, t2));
	return fastOk;
}

void ApplyBuildingDetours(Path& path, bool skipGoalBuilding = false, const edict_t* drivenVehicle = nullptr,
	const CBot* observer = nullptr)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::WallWreckDetour);
	if (enginetrace == nullptr || gpGlobals == nullptr || path.points.size() < 2)
		return;
	const auto started = std::chrono::steady_clock::now();
	const std::vector<BuildingBox> boxes = CollectSolidBuildings(drivenVehicle, observer);
	int applied = 0;
	for (std::size_t i = 0; i + 1 < path.points.size() && applied < 6; ++i)
	{
		const Vector a = path.points[i];
		const Vector b = path.points[i + 1];
		const float planeZ = b.z + kDetourFloorClearance;
		const BuildingBox* first = nullptr;
		float firstFraction = 1.0f;
		for (const BuildingBox& box : boxes)
		{
			// A vehicle can enter a repair pad or stop short of a building on its final
			// approach. A nearby goal does not make earlier segments through it drivable.
			if (skipGoalBuilding && std::strcmp(box.className, "emp_vehicle") != 0 &&
				(drivenVehicle == nullptr || i + 2 == path.points.size()) &&
				InPaddedBox(path.points.back(), box, 300.0f))
				continue;
			if (!RCBotNavStuckBlock::HullSharesBoxHeight(planeZ, box.mins.z, box.maxs.z) ||
				!SegmentHitsBox(a, b, box, (std::max)(16.0f, g_detourHalf) + kCommanderVehicleRoom))
				continue;
			float fraction = 1.0f;
			if (!HullClearOfBuilding(Vector(a.x, a.y, planeZ), Vector(b.x, b.y, planeZ), box, &fraction) &&
				(first == nullptr || fraction < firstFraction))
			{
				first = &box;
				firstFraction = fraction;
			}
		}
		if (first != nullptr)
		{
			const BuildingBox box = JoinedWallBox(*first, boxes);

			// Plan to the first route point beyond this building.
			std::size_t last = i + 1;
			// Also skip points inside any other building: the mesh still has
			// areas under buildings placed after it was generated (barracks
			// detour ended inside the armory, run 205019).
			auto insideAnyBuilding = [&](const Vector& p) {
				for (const BuildingBox& other : boxes)
					if (RCBotNavStuckBlock::HullSharesBoxHeight(p.z + kDetourFloorClearance, other.mins.z, other.maxs.z) &&
						InPaddedBox(p, other, 48.0f))
						return true;
				return false;
			};
			while (last + 1 < path.points.size() &&
				(InPaddedBox(path.points[last], box, 48.0f) || insideAnyBuilding(path.points[last])))
				++last;
			const auto detourStarted = std::chrono::steady_clock::now();
			// A failed plan costs up to 80 ms and the same route is asked again every few
			// seconds (262 failures at one armory in a few minutes): remember failures 15 s.
			struct Failed { int bx, by, ax, ay, tx, ty, halfB; float until; };
			static std::vector<Failed> failed;
			const float now = gpGlobals->curtime;
			const int halfB = static_cast<int>(g_detourHalf) / 16;
			const Failed key{int(box.mins.x) / 64, int(box.mins.y) / 64, int(a.x) / 128, int(a.y) / 128,
				int(path.points[last].x) / 128, int(path.points[last].y) / 128, halfB, now + 15.0f};
			bool knownBad = false;
			for (const Failed& f : failed)
				knownBad = knownBad || (now < f.until && now >= f.until - 15.0f && f.bx == key.bx && f.by == key.by &&
					f.ax == key.ax && f.ay == key.ay && f.tx == key.tx && f.ty == key.ty && f.halfB == key.halfB);
			if (knownBad)
				continue;
			// A planned detour is asked again and again by the same and other bots (crossroads 22 bots,
			// 20261126-114928: one pad detour 15x at > 200 ms each). Reuse it 30 s for the same building box
			// (mins and maxs, so a rebuilt or moved building misses), start and goal cell, as long as the first
			// leg from this start is still clear of the building. curtime restarts on a new map: entries whose
			// window does not contain now are dead.
			struct Planned { int bx, by, bx2, by2, ax, ay, tx, ty, halfB; float until; std::vector<Vector> corners; };
			static std::vector<Planned> plannedCache;
			constexpr float kPlannedSeconds = 30.0f;
			const int bx2 = int(box.maxs.x) / 64, by2 = int(box.maxs.y) / 64;
			std::vector<Vector> detour;
			bool cached = false;
			for (const Planned& p : plannedCache)
				if (now < p.until && now >= p.until - kPlannedSeconds && p.bx == key.bx && p.by == key.by &&
					p.bx2 == bx2 && p.by2 == by2 && p.ax == key.ax && p.ay == key.ay && p.tx == key.tx && p.ty == key.ty &&
					p.halfB == halfB && !p.corners.empty() &&
					HullClearOfBuilding(Vector(a.x, a.y, planeZ), Vector(p.corners[0].x, p.corners[0].y, planeZ), box))
				{
					detour = p.corners;
					cached = true;
					break;
				}
			const bool planned = cached || PlanDetour(a, path.points[last], planeZ, box, boxes, detour, &b) ||
				(!box.parts.empty() && PlanDetour(a, path.points[last], planeZ, *first, boxes, detour, &b));
			if (!planned)
			{
				failed.erase(std::remove_if(failed.begin(), failed.end(),
					[&](const Failed& f) { return now >= f.until || now < f.until - 15.0f; }), failed.end());
				failed.push_back(key);
			}
			else if (!cached)
			{
				plannedCache.erase(std::remove_if(plannedCache.begin(), plannedCache.end(),
					[&](const Planned& p) { return now >= p.until || now < p.until - kPlannedSeconds; }), plannedCache.end());
				plannedCache.push_back({key.bx, key.by, bx2, by2, key.ax, key.ay, key.tx, key.ty, halfB, now + kPlannedSeconds, detour});
			}
			const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - detourStarted).count();
			(void)started;
			RCBOT_DIAG("[RCBOT2] nav-detour building=%s joined=%zu planned=%d corners=%zu from=(%.0f %.0f) to=(%.0f %.0f) us=%lld cached=%d\n",
				box.className, box.parts.size(), planned ? 1 : 0, detour.size(), a.x, a.y,
				path.points[last].x, path.points[last].y, static_cast<long long>(micros), cached ? 1 : 0);
			if (planned)
			{
				const Vector finalPt = path.points[last];
				const bool dropSolidGoal = (last + 1 == path.points.size()) &&
					InPaddedBox(finalPt, box, 48.0f) &&
					!HullClearOfBuilding(Vector(finalPt.x, finalPt.y, planeZ), Vector(finalPt.x, finalPt.y, planeZ), box);
				path.points.erase(path.points.begin() + i + 1,
					dropSolidGoal ? path.points.end() : (path.points.begin() + last));
				path.points.insert(path.points.begin() + i + 1, detour.begin(), detour.end());
				if (dropSolidGoal)
					break;
				// Check the outgoing leg for another building as well.
				i += detour.size() - 1;
				++applied;
			}
		}
	}
}
}

namespace
{
bool WalkableEitherWay(CNavArea* a, CNavArea* b)
{
	const float up = a->ComputeAdjacentConnectionHeightChange(b);
	if (up <= RCBotNavPerf::kMaxCrouchJumpClimbHeight && up >= -kMaxDropHeight)
		return true;
	const float back = b->ComputeAdjacentConnectionHeightChange(a);
	return back <= RCBotNavPerf::kMaxCrouchJumpClimbHeight && back >= -kMaxDropHeight;
}

// Heal pre-existing .nav files generated while a walk-trigger-broken func_breakable
// (e.g. emp_boohouse_b1 reveal_eyes_break, health=0 + SF_BREAK_TRIGGER_ONLY) blocked sampling.
int BridgeTriggerBrokenBreakableGaps()
{
	if (TheNavMesh == nullptr || engine == nullptr || gpGlobals == nullptr)
		return 0;
	const char* entitiesText = engine->GetMapEntitiesString();
	if (entitiesText == nullptr || entitiesText[0] == '\0')
		return 0;
	const std::vector<EmpiresDoors::TriggerBrokenBreakable> specs =
		EmpiresDoors::ParseTriggerBrokenBreakables(entitiesText);
	if (specs.empty())
		return 0;

	static std::string s_cachedBoundsMap;
	static std::vector<std::pair<Vector, Vector>> s_cachedBounds;
	const char* curMap = STRING(gpGlobals->mapname);
	if (curMap == nullptr)
		curMap = "";
	if (s_cachedBoundsMap != curMap)
	{
		s_cachedBoundsMap = curMap;
		s_cachedBounds.clear();
	}

	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* ent = engine->PEntityOfEntIndex(index);
		if (ent == nullptr || ent->IsFree())
			continue;
		const char* cls = ent->GetClassName();
		if (cls == nullptr || std::strncmp(cls, "func_breakable", 14) != 0)
			continue;
		ICollideable* col = ent->GetCollideable();
		IServerEntity* se = ent->GetIServerEntity();
		if (col == nullptr)
			continue;
		const char* model = se != nullptr ? se->GetModelName().ToCStr() : nullptr;
		const Vector org = col->GetCollisionOrigin();
		bool matched = false;
		for (const EmpiresDoors::TriggerBrokenBreakable& b : specs)
		{
			if (model != nullptr && !b.model.empty() && b.model == model)
			{
				matched = true;
				break;
			}
			if (b.hasOrigin &&
				(org - Vector(b.origin[0], b.origin[1], b.origin[2])).LengthSqr() <= 4.0f)
			{
				matched = true;
				break;
			}
		}
		if (!matched)
			continue;
		Vector mins, maxs;
		col->WorldSpaceSurroundingBounds(&mins, &maxs);
		bool dup = false;
		for (const auto& existing : s_cachedBounds)
		{
			if ((existing.first - mins).LengthSqr() <= 4.0f &&
				(existing.second - maxs).LengthSqr() <= 4.0f)
			{
				dup = true;
				break;
			}
		}
		if (!dup)
			s_cachedBounds.emplace_back(mins, maxs);
	}
	if (s_cachedBounds.empty())
		return 0;

	class SkipBreakableBridgeFilter : public CTraceFilter
	{
	public:
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			if (entity == nullptr || servergameents == nullptr)
				return true;
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			edict_t* e = base != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
			const char* name = e != nullptr ? e->GetClassName() : nullptr;
			if (name == nullptr)
				return true;
			return std::strncmp(name, "func_breakable", 14) != 0 &&
				std::strncmp(name, "func_door", 9) != 0 &&
				std::strncmp(name, "prop_door", 9) != 0 &&
				std::strcmp(name, "func_illusionary") != 0;
		}
	} clearFilter;

	int bridged = 0;
	for (const auto& box : s_cachedBounds)
	{
		const Vector& bmins = box.first;
		const Vector& bmaxs = box.second;
		Extent query;
		query.lo = Vector(bmins.x - 75.0f, bmins.y - 75.0f, bmins.z - 75.0f);
		query.hi = Vector(bmaxs.x + 75.0f, bmaxs.y + 75.0f, bmaxs.z + 32.0f);
		CUtlVector<CNavArea*> local;
		TheNavMesh->CollectAreasOverlappingExtent(query, &local);
		for (int i = 0; i < local.Count(); ++i)
		{
			CNavArea* a = local[i];
			if (a == nullptr)
				continue;
			Extent ea;
			a->GetExtent(&ea);
			const RCBotNavPerf::NavArea2DBox boxA{ ea.lo.x, ea.lo.y, ea.hi.x, ea.hi.y };
			for (int j = i + 1; j < local.Count(); ++j)
			{
				CNavArea* b = local[j];
				if (b == nullptr)
					continue;
				Extent eb;
				b->GetExtent(&eb);
				const RCBotNavPerf::NavArea2DBox boxB{ eb.lo.x, eb.lo.y, eb.hi.x, eb.hi.y };
				int dirInt = -1;
				float midX = 0.0f, midY = 0.0f;
				if (!RCBotNavPerf::MatchCardinalBreakableGap(boxA, boxB, 64.0f, 20.0f, dirInt, midX, midY))
					continue;
				if (midX < bmins.x - 32.0f || midX > bmaxs.x + 32.0f ||
					midY < bmins.y - 32.0f || midY > bmaxs.y + 32.0f)
					continue;
				const NavDirType dir = static_cast<NavDirType>(dirInt);
				const NavDirType oppDir = static_cast<NavDirType>((dirInt + 2) & 3);
				if (a->IsConnected(b, dir) && b->IsConnected(a, oppDir))
					continue;

				Vector ptA, ptB;
				a->GetClosestPointOnArea(Vector(midX, midY, ea.lo.z), &ptA);
				b->GetClosestPointOnArea(Vector(midX, midY, eb.lo.z), &ptB);
				ptA.z = a->GetZ(ptA);
				ptB.z = b->GetZ(ptB);
				const float dz = std::fabs(ptB.z - ptA.z);
				if (dz > RCBotNavPerf::kMaxCrouchJumpClimbHeight)
					continue;

				if (enginetrace != nullptr)
				{
					const float sweepZ = (std::max)(ptA.z, ptB.z) + 2.0f;
					Ray_t ray;
					ray.Init(Vector(ptA.x, ptA.y, sweepZ), Vector(ptB.x, ptB.y, sweepZ),
						Vector(-14.0f, -14.0f, 0.0f), Vector(14.0f, 14.0f, 54.0f));
					trace_t tr;
					enginetrace->TraceRay(ray, MASK_NPCSOLID_BRUSHONLY, &clearFilter, &tr);
					if (tr.startsolid || tr.allsolid || tr.fraction < 1.0f)
						continue;
				}

				a->ConnectTo(b, dir);
				b->ConnectTo(a, oppDir);
				++bridged;
			}
		}
	}
	if (bridged > 0)
		RCBOT_DIAG("[RCBOT2] navmesh-breakable-bridge added=%d\n", bridged);
	return bridged;
}

void EnsureNavComponents()
{
	SyncNavCachesToMeshRevision();
	const unsigned count = static_cast<unsigned>(TheNavAreas.Count());
	if (s_componentsValid && s_componentAreaCount == count)
		return;
	ResetNavComponents();

	BridgeTriggerBrokenBreakableGaps();

	std::unordered_map<unsigned, std::vector<unsigned>> links;
	auto link = [&](CNavArea* a, CNavArea* b)
	{
		if (a == nullptr || b == nullptr || a == b)
			return;
		links[a->GetID()].push_back(b->GetID());
		links[b->GetID()].push_back(a->GetID());
	};
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		if (area == nullptr)
			continue;
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			const int n = area->GetAdjacentCount(static_cast<NavDirType>(d));
			for (int k = 0; k < n; ++k)
			{
				CNavArea* other = area->GetAdjacentArea(static_cast<NavDirType>(d), k);
				if (other != nullptr && WalkableEitherWay(area, other))
					link(area, other);
			}
		}
		for (int dir = 0; dir < 2; ++dir)
		{
			const NavLadderConnectVector* list = area->GetLadders(
				dir == 0 ? CNavLadder::LADDER_UP : CNavLadder::LADDER_DOWN);
			FOR_EACH_VEC((*list), j)
			{
				const CNavLadder* ladder = (*list)[j].ladder;
				if (ladder == nullptr)
					continue;
				link(area, ladder->m_topForwardArea);
				link(area, ladder->m_topLeftArea);
				link(area, ladder->m_topRightArea);
				link(area, ladder->m_topBehindArea);
				link(area, ladder->m_bottomArea);
			}
		}
	}

	int components = 0, largest = 0, small = 0;
	std::vector<unsigned> stack;
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		if (area == nullptr || s_areaComponent.count(area->GetID()) != 0)
			continue;
		int size = 0;
		stack.push_back(area->GetID());
		s_areaComponent[area->GetID()] = components;
		while (!stack.empty())
		{
			const unsigned id = stack.back();
			stack.pop_back();
			++size;
			const auto it = links.find(id);
			if (it == links.end())
				continue;
			for (unsigned next : it->second)
				if (s_areaComponent.emplace(next, components).second)
					stack.push_back(next);
		}
		largest = (std::max)(largest, size);
		if (size < 5)
			++small;
		++components;
	}
	s_componentsValid = true;
	s_componentAreaCount = count;

	// AP 3: Compute directed main-SCC reachability (Tarjan SCC + forward/reverse BFS)
	// so one-way high cliffs / ledges (e.g. Palmbay 127174) are caught in O(1) instead of
	// running full-map 60-110 ms failed A* searches every 5 seconds.
	std::vector<CNavArea*> denseAreas;
	denseAreas.reserve(count);
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		if (area == nullptr)
			continue;
		const int idx = static_cast<int>(denseAreas.size());
		s_areaDenseIdx[area->GetID()] = idx;
		denseAreas.push_back(area);
	}
	std::vector<std::vector<int>> dirAdj(denseAreas.size());
	const auto addDirEdge = [&](int fromIdx, CNavArea* toArea)
	{
		if (toArea == nullptr)
			return;
		const auto it = s_areaDenseIdx.find(toArea->GetID());
		if (it != s_areaDenseIdx.end() && it->second != fromIdx)
			dirAdj[fromIdx].push_back(it->second);
	};
	for (std::size_t idx = 0; idx < denseAreas.size(); ++idx)
	{
		CNavArea* area = denseAreas[idx];
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			const int n = area->GetAdjacentCount(static_cast<NavDirType>(d));
			for (int k = 0; k < n; ++k)
			{
				CNavArea* other = area->GetAdjacentArea(static_cast<NavDirType>(d), k);
				if (other == nullptr)
					continue;
				const float dh = area->ComputeAdjacentConnectionHeightChange(other);
				if (dh <= kMaxClimbHeight && dh >= -kMaxDropHeight)
					addDirEdge(static_cast<int>(idx), other);
			}
		}
		const NavLadderConnectVector* upLadders = area->GetLadders(CNavLadder::LADDER_UP);
		FOR_EACH_VEC((*upLadders), j)
		{
			const CNavLadder* ladder = (*upLadders)[j].ladder;
			if (ladder == nullptr)
				continue;
			addDirEdge(static_cast<int>(idx), ladder->m_topForwardArea);
			addDirEdge(static_cast<int>(idx), ladder->m_topLeftArea);
			addDirEdge(static_cast<int>(idx), ladder->m_topRightArea);
		}
		const NavLadderConnectVector* downLadders = area->GetLadders(CNavLadder::LADDER_DOWN);
		FOR_EACH_VEC((*downLadders), j)
		{
			const CNavLadder* ladder = (*downLadders)[j].ladder;
			if (ladder == nullptr)
				continue;
			addDirEdge(static_cast<int>(idx), ladder->m_bottomArea);
		}
	}
	s_directedReach = RCBotNavPerf::ComputeDirectedMainReachability(
		static_cast<int>(denseAreas.size()), dirAdj);

	// TODO 5.16 (AP 6): Rescue unreachable high pockets (such as emp_dmz_b1 northflag rock,
	// 31717 -> 18257 drop 60.7 HU) AND sunken low pockets/bases (such as emp_boohouse_b1 NF porch
	// -> house window +50..63 HU) via crouch-jump climb edges (40..64 HU; Empires max is 68 HU).
	s_crouchJumpRescueEdges.clear();
	std::size_t rescuedEdges = 0;
	for (int pass = 0; pass < 4; ++pass)
	{
		std::size_t passAdded = 0;
		auto tryRescuePair = [&](CNavArea* lowArea, int lowIdx, CNavArea* highArea, int highIdx,
			NavDirType lowToHighDir, float riseFromLow)
		{
			if (!RCBotNavPerf::ShouldAddCrouchJumpRescueClimb(s_directedReach, lowIdx, highIdx, riseFromLow))
				return;
			if (!s_crouchJumpRescueEdges.insert({ lowArea->GetID(), highArea->GetID() }).second)
				return;
			lowArea->ConnectTo(highArea, lowToHighDir);
			dirAdj[static_cast<std::size_t>(lowIdx)].push_back(highIdx);
			++passAdded;
			++rescuedEdges;
		};

		for (std::size_t idx = 0; idx < denseAreas.size(); ++idx)
		{
			CNavArea* area = denseAreas[idx];
			for (int d = 0; d < NUM_DIRECTIONS; ++d)
			{
				const NavDirType dir = static_cast<NavDirType>(d);
				const NavDirType oppDir = static_cast<NavDirType>((d + 2) & 3);
				const int n = area->GetAdjacentCount(dir);
				for (int k = 0; k < n; ++k)
				{
					CNavArea* other = area->GetAdjacentArea(dir, k);
					if (other == nullptr)
						continue;
					const auto otherIt = s_areaDenseIdx.find(other->GetID());
					if (otherIt == s_areaDenseIdx.end())
						continue;
					const float dh = area->ComputeAdjacentConnectionHeightChange(other);
					if (dh > 0.0f)
						tryRescuePair(area, static_cast<int>(idx), other, otherIt->second, dir, dh);
					else if (dh < 0.0f)
						tryRescuePair(other, otherIt->second, area, static_cast<int>(idx), oppDir, -dh);
				}
			}
		}
		if (passAdded == 0)
			break;
		s_directedReach = RCBotNavPerf::ComputeDirectedMainReachability(
			static_cast<int>(denseAreas.size()), dirAdj);
	}
	if (rescuedEdges > 0)
	{
		RCBOT_DIAG("[RCBOT2] navmesh-crouch-jump-rescue added=%zu main_scc=%d\n",
			rescuedEdges, s_directedReach.mainSccSize);
	}

	// P0-b: Static vehicle-passable directed reachability (superset of all BuildVehiclePath passes:
	// no crouch/jump areas, no ladders/elevators, dh in [-160, +30]). Proves pure topological
	// separation in O(1) so BuildVehiclePath never floods disconnected islands across 2-4 passes.
	std::vector<std::vector<int>> vehDirAdj(denseAreas.size());
	for (std::size_t idx = 0; idx < denseAreas.size(); ++idx)
	{
		CNavArea* area = denseAreas[idx];
		if ((area->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0)
			continue;
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			const int n = area->GetAdjacentCount(static_cast<NavDirType>(d));
			for (int k = 0; k < n; ++k)
			{
				CNavArea* other = area->GetAdjacentArea(static_cast<NavDirType>(d), k);
				if (other == nullptr || (other->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0)
					continue;
				const float dh = area->ComputeAdjacentConnectionHeightChange(other);
				if (dh <= 30.0f && dh >= -160.0f)
				{
					const auto it = s_areaDenseIdx.find(other->GetID());
					if (it != s_areaDenseIdx.end() && it->second != static_cast<int>(idx))
						vehDirAdj[idx].push_back(it->second);
				}
			}
		}
	}
	s_vehicleDirectedReach = RCBotNavPerf::ComputeDirectedMainReachability(
		static_cast<int>(denseAreas.size()), vehDirAdj);

	RCBOT_DIAG("[RCBOT2] navmesh-components areas=%d components=%d largest=%d islands_small=%d main_scc=%d sccs=%d veh_main_scc=%d\n",
		static_cast<int>(count), components, largest, small, s_directedReach.mainSccSize, s_directedReach.sccCount,
		s_vehicleDirectedReach.mainSccSize);
}

int ComponentOf(const CNavArea* area)
{
	const auto it = s_areaComponent.find(area->GetID());
	return it != s_areaComponent.end() ? it->second : -1;
}

int DenseIndexOf(const CNavArea* area)
{
	if (area == nullptr)
		return -1;
	const auto it = s_areaDenseIdx.find(area->GetID());
	return it != s_areaDenseIdx.end() ? it->second : -1;
}

CNavArea* NearestAreaInDirectedMask(const Vector& point, const std::vector<bool>& mask,
	float maxDist2D, float maxDz, float& gapOut)
{
	CNavArea* best = nullptr;
	float bestDist = 0.0f;
	auto consider = [&](CNavArea* area)
	{
		if (area == nullptr)
			return;
		const int idx = DenseIndexOf(area);
		if (idx < 0 || static_cast<std::size_t>(idx) >= mask.size() || !mask[idx])
			return;
		Vector closest;
		area->GetClosestPointOnArea(point, &closest);
		if ((closest - point).Length2D() > maxDist2D || std::fabs(closest.z - point.z) > maxDz)
			return;
		const float dist = (closest - point).Length();
		if (best == nullptr || dist < bestDist)
		{
			best = area;
			bestDist = dist;
		}
	};
	if (TheNavMesh != nullptr)
	{
		Extent query;
		query.lo = Vector(point.x - maxDist2D, point.y - maxDist2D, point.z - maxDz);
		query.hi = Vector(point.x + maxDist2D, point.y + maxDist2D, point.z + maxDz);
		CUtlVector<CNavArea*> localAreas;
		TheNavMesh->CollectAreasOverlappingExtent(query, &localAreas);
		FOR_EACH_VEC(localAreas, i)
			consider(localAreas[i]);
		if (best != nullptr)
		{
			gapOut = bestDist;
			return best;
		}
	}
	FOR_EACH_VEC(TheNavAreas, i)
		consider(TheNavAreas[i]);
	gapOut = bestDist;
	return best;
}

// Nearest area of the given component to point (2D and height limits).
// Searches the NavMesh spatial grid locally first and falls back to a full scan only if empty.
CNavArea* NearestAreaInComponent(const Vector& point, int component,
	float maxDist2D, float maxDz, float& gapOut)
{
	CNavArea* best = nullptr;
	float bestDist = 0.0f;
	auto consider = [&](CNavArea* area)
	{
		if (area == nullptr || ComponentOf(area) != component)
			return;
		Vector closest;
		area->GetClosestPointOnArea(point, &closest);
		if ((closest - point).Length2D() > maxDist2D || std::fabs(closest.z - point.z) > maxDz)
			return;
		const float dist = (closest - point).Length();
		if (best == nullptr || dist < bestDist)
		{
			best = area;
			bestDist = dist;
		}
	};
	if (TheNavMesh != nullptr)
	{
		Extent query;
		query.lo = Vector(point.x - maxDist2D, point.y - maxDist2D, point.z - maxDz);
		query.hi = Vector(point.x + maxDist2D, point.y + maxDist2D, point.z + maxDz);
		CUtlVector<CNavArea*> localAreas;
		TheNavMesh->CollectAreasOverlappingExtent(query, &localAreas);
		FOR_EACH_VEC(localAreas, i)
			consider(localAreas[i]);
		if (best != nullptr)
		{
			gapOut = bestDist;
			return best;
		}
	}
	FOR_EACH_VEC(TheNavAreas, i)
		consider(TheNavAreas[i]);
	gapOut = bestDist;
	return best;
}

void LogIslandSnap(const char* what, const CNavArea* oldArea, const CNavArea* newArea,
	float gap, const Vector& at)
{
	if (!s_loggedIslandSnaps.insert({oldArea->GetID(), newArea->GetID()}).second)
		return;
	RCBOT_DIAG("[RCBOT2] navmesh-island snap=%s from_area=%u to_area=%u gap=%.0f at=(%.0f %.0f %.0f)\n",
		what, oldArea->GetID(), newArea->GetID(), gap, at.x, at.y, at.z);
}
}

namespace
{
// A foot search that fails has visited every area reachable from its start (open list empty). Any later
// start inside that set reaches only areas inside it, so a goal outside it is unreachable as well. The cost
// functor only adds blocks over time except timed blocks that expire, hence the short lifetime.
struct UnreachableRegion
{
	std::vector<bool> reached;
	float until = 0.0f;
	unsigned blockGen = 0;
	bool permanent = false;
};
std::vector<UnreachableRegion> s_unreachableRegions;
std::string s_unreachableMap;
int s_unreachableAreas = -1;
std::uint64_t s_unreachableHits = 0;

float UnreachableSeconds()
{
	return (std::max)(0.0f, rcbot_empires_nav_unreachable_cache.GetFloat());
}

bool KnownUnreachable(const CNavArea* start, const CNavArea* goal)
{
	if (UnreachableSeconds() <= 0.0f || gpGlobals == nullptr || start == nullptr || goal == nullptr)
		return false;
	const char* map = STRING(gpGlobals->mapname);
	if (map == nullptr || s_unreachableMap != map || s_unreachableAreas != TheNavAreas.Count())
	{
		s_unreachableRegions.clear();
		s_unreachableMap = map != nullptr ? map : "";
		s_unreachableAreas = TheNavAreas.Count();
		return false;
	}
	const float now = gpGlobals->curtime;
	const unsigned curGen = s_blockGeneration;
	const std::size_t s = start->GetID(), g = goal->GetID();
	for (const UnreachableRegion& region : s_unreachableRegions)
	{
		const float window = region.permanent ? 120.0f : UnreachableSeconds();
		if (now < region.until && now >= region.until - window - 0.01f &&
			(!region.permanent || region.blockGen == curGen) &&
			s < region.reached.size() && region.reached[s] && (g >= region.reached.size() || !region.reached[g]))
		{
			++s_unreachableHits;
			return true;
		}
	}
	return false;
}

// Right after a failed NavAreaBuildPathHeap: its search marks are still current.
// Failures that never hit a timed block depend only on static mesh + permanent blocks,
// so keep them cached for 120 s (invalidated on s_blockGeneration change) instead of 5 s.
void RememberUnreachable(const CNavArea* start, const bool hitTimedBlock)
{
	if (UnreachableSeconds() <= 0.0f || gpGlobals == nullptr || start == nullptr || !start->IsMarked())
		return;
	const float now = gpGlobals->curtime;
	const unsigned curGen = s_blockGeneration;
	s_unreachableRegions.erase(std::remove_if(s_unreachableRegions.begin(), s_unreachableRegions.end(),
		[&](const UnreachableRegion& r) {
			const float window = r.permanent ? 120.0f : UnreachableSeconds();
			return now >= r.until || now < r.until - window - 0.01f || (r.permanent && r.blockGen != curGen);
		}),
		s_unreachableRegions.end());
	if (s_unreachableRegions.size() >= 16)
		s_unreachableRegions.erase(s_unreachableRegions.begin());
	UnreachableRegion region;
	unsigned maxId = 0;
	FOR_EACH_VEC(TheNavAreas, i)
		if (TheNavAreas[i] != nullptr)
			maxId = (std::max)(maxId, TheNavAreas[i]->GetID());
	region.reached.assign(static_cast<std::size_t>(maxId) + 1, false);
	FOR_EACH_VEC(TheNavAreas, i)
	{
		const CNavArea* area = TheNavAreas[i];
		if (area != nullptr && area->IsMarked())
			region.reached[area->GetID()] = true;
	}
	region.permanent = !hitTimedBlock;
	region.blockGen = curGen;
	region.until = now + (region.permanent ? 120.0f : UnreachableSeconds());
	RCBOT_DIAG("[RCBOT2] nav-unreachable remember start_area=%u reached=%zu perm=%d regions=%zu hits=%llu\n",
		start->GetID(), static_cast<std::size_t>(std::count(region.reached.begin(), region.reached.end(), true)),
		region.permanent ? 1 : 0, s_unreachableRegions.size() + 1, static_cast<unsigned long long>(s_unreachableHits));
	s_unreachableRegions.push_back(std::move(region));
}

// Trace filter for friendly barracks egress verification: hits world geometry, prop_static,
// prop_dynamic, walls, AND all solid buildings (including the barracks' own walls/baffles),
// while ignoring self, players, triggers, vehicle-only clips/physboxes, and transient debris.
class CBarracksEgressFilter : public CTraceFilter
{
public:
	explicit CBarracksEgressFilter(const IHandleEntity* self) : m_self(self) {}

	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == nullptr)
			return true;
		if (entity == m_self)
			return false;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
		IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
		if (e == nullptr || e->IsFree())
			return false;
		const int idx = engine != nullptr ? engine->IndexOfEdict(e) : 0;
		const bool isWorld = (idx == 0);
		const bool isClient = (gpGlobals != nullptr && idx > 0 && idx <= gpGlobals->maxClients);
		const char* cls = e->GetClassName();
		const ICollideable* col = e->GetCollideable();
		const bool isSolid = col == nullptr || col->GetSolid() != SOLID_NONE;
		const bool isTriggerOrNotSolid = col != nullptr &&
			(col->GetSolidFlags() & (FSOLID_NOT_SOLID | FSOLID_TRIGGER)) != 0;
		const bool isBuiltMapObj = (cls != nullptr &&
			(std::strcmp(cls, "emp_eng_map_brush") == 0 || std::strcmp(cls, "emp_eng_map_model") == 0)) ?
			IsBuiltEmpiresMapObject(e) : true;
		return EmpiresBuildingExit::ShouldHitExitObstacle(
			isWorld, isClient, cls, isSolid, isTriggerOrNotSolid, false, isBuiltMapObj);
	}

private:
	const IHandleEntity* m_self = nullptr;
};

bool FindContainingFriendlyBarracks(const Vector& from, int botTeam, EmpiresBuildingExit::BarracksObb& outObb)
{
	if ((botTeam != 2 && botTeam != 3) || engine == nullptr || gpGlobals == nullptr)
		return false;
	auto tryBuilding = [&](edict_t* e, const char* cls, int bTeam, int entIndex) -> bool
	{
		if (e == nullptr || e->IsFree() || bTeam != botTeam || !EmpiresBuildingExit::IsBarracksClassName(cls))
			return false;
		ICollideable* col = e->GetCollideable();
		if (col == nullptr || col->GetSolid() == SOLID_NONE)
			return false;
		const Vector org = col->GetCollisionOrigin();
		const Vector mins = col->OBBMins();
		const Vector maxs = col->OBBMaxs();
		EmpiresBuildingExit::BarracksObb obb;
		obb.originX = org.x;
		obb.originY = org.y;
		obb.originZ = org.z;
		obb.yawDeg = col->GetCollisionAngles().y;
		obb.minX = mins.x;
		obb.minY = mins.y;
		obb.minZ = mins.z;
		obb.maxX = maxs.x;
		obb.maxY = maxs.y;
		obb.maxZ = maxs.z;
		obb.team = bTeam;
		obb.entIndex = entIndex;
		if (!EmpiresBuildingExit::IsInsideFriendlyBarracksObb(obb, botTeam, from.x, from.y, from.z))
			return false;
		outObb = obb;
		return true;
	};
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			if (b.isBarracks && tryBuilding(b.edict, b.className, b.team, b.entIndex))
				return true;
		}
		return false;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree())
			continue;
		const char* cls = e->GetClassName();
		if (!EmpiresBuildingExit::IsBarracksClassName(cls))
			continue;
		int bTeam = -1;
		EmpiresPropCache::ReadEntityInt(e, "m_iTeamNum", bTeam);
		if (tryBuilding(e, cls, bTeam, i))
			return true;
	}
	return false;
}

// Etappe A2 (Befund 6): When an on-foot infantry bot starts inside the OBB of its own barracks,
// deterministically resolve a verified external NavMesh start anchor outside the OBB (hull-traced,
// solid non-water non-cliff ground, strictly outside the OBB) so path/detour planning never fails
// with nav-detour-fail no-start / no-exit. Enemy barracks remain completely untouched.
bool ResolveOwnBarracksEgress(const Vector& from, const Vector& to, CBot* observer,
	std::vector<Vector>& outWaypoints, Vector& outExternalAnchor)
{
	outWaypoints.clear();
	if (observer == nullptr || enginetrace == nullptr || engine == nullptr || gpGlobals == nullptr ||
		!IsLoaded() || !ObserverIsOnFoot(observer))
		return false;
	const int botTeam = ObserverTeam(observer);
	EmpiresBuildingExit::BarracksObb obb;
	if (!FindContainingFriendlyBarracks(from, botTeam, obb))
		return false;
	// If the destination itself is inside the same friendly barracks, let normal planning handle it.
	if (EmpiresBuildingExit::IsPointInsideBarracksObb(obb, to.x, to.y, to.z, 16.0f))
		return false;

	CBarracksEgressFilter filter(ObserverHandle(observer));

	// Drop start Z to solid floor underneath the bot (handles tick-0 mid-air spawn at z=+68 above origin).
	float botFloorZ = from.z;
	{
		Ray_t downRay;
		trace_t downHit;
		downRay.Init(Vector(from.x, from.y, from.z + 2.0f), Vector(from.x, from.y, from.z - 96.0f),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 2.0f));
		enginetrace->TraceRay(downRay, MASK_PLAYERSOLID, &filter, &downHit);
		if (!downHit.startsolid && !downHit.allsolid && downHit.fraction < 1.0f)
			botFloorZ = downHit.endpos.z;
	}

	const auto standHullClearAt = [&](float x, float y, float groundZ) -> bool
	{
		Ray_t standRay;
		trace_t stHit;
		standRay.Init(Vector(x, y, groundZ + 2.0f), Vector(x, y, groundZ + 2.0f),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		enginetrace->TraceRay(standRay, MASK_PLAYERSOLID, &filter, &stHit);
		return !stHit.startsolid && !stHit.allsolid && stHit.fraction >= 1.0f;
	};

	const auto probeAnchor = [&](float ax, float ay, float refZ) -> EmpiresBuildingExit::BarracksEgressAnchorProbe
	{
		EmpiresBuildingExit::BarracksEgressAnchorProbe ap;
		Ray_t downRay;
		trace_t hit;
		downRay.Init(Vector(ax, ay, refZ + 64.0f), Vector(ax, ay, refZ - 160.0f));
		enginetrace->TraceRay(downRay, MASK_PLAYERSOLID, &filter, &hit);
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
		Vector meshPt;
		if (!ClosestPointOnMesh(Vector(ax, ay, ap.groundZ), 128.0f, meshPt))
			return ap;
		if ((meshPt - Vector(ax, ay, ap.groundZ)).Length2D() > 16.0f && !standHullClearAt(meshPt.x, meshPt.y, meshPt.z))
			return ap;
		ap.standClear = true;
		ap.hasNavMesh = true;
		ap.navAnchor = { meshPt.x, meshPt.y, meshPt.z };
		ap.navCanReachGoal = CanReachComponent(meshPt, to);
		return ap;
	};

	const auto traceHullLeg = [&](float x0, float y0, float z0, float x1, float y1, float z1) -> bool
	{
		const float zSweep = (std::max)(z0, z1) + 2.0f;
		Ray_t ray;
		trace_t hit;
		ray.Init(Vector(x0, y0, zSweep), Vector(x1, y1, zSweep),
			Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
		bool horizClear = !hit.startsolid && !hit.allsolid && hit.fraction >= 1.0f;
		if (!horizClear && !hit.startsolid && !hit.allsolid && hit.fraction > 0.0f)
		{
			// Allow stepping over a <= 18 HU doorstep/ramp lip while still rejecting full walls/baffles.
			Ray_t stepRay;
			trace_t stepHit;
			stepRay.Init(Vector(x0, y0, zSweep + 16.0f), Vector(x1, y1, zSweep + 16.0f),
				Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 56.0f));
			enginetrace->TraceRay(stepRay, MASK_PLAYERSOLID, &filter, &stepHit);
			horizClear = !stepHit.startsolid && !stepHit.allsolid && stepHit.fraction >= 1.0f;
		}
		if (!horizClear)
			return false;
		if (zSweep > z1 + 4.0f)
		{
			Ray_t dropRay;
			trace_t dropHit;
			dropRay.Init(Vector(x1, y1, zSweep), Vector(x1, y1, z1 + 2.0f),
				Vector(-16.0f, -16.0f, 0.0f), Vector(16.0f, 16.0f, 72.0f));
			enginetrace->TraceRay(dropRay, MASK_PLAYERSOLID, &filter, &dropHit);
			if (dropHit.startsolid || dropHit.allsolid || dropHit.fraction < 1.0f)
				return false;
		}
		return true;
	};

	const EmpiresBuildingExit::BarracksEgressResult res =
		EmpiresBuildingExit::SelectBestBarracksEgress(
			obb, from.x, from.y, botFloorZ, true, to.x, to.y, probeAnchor, traceHullLeg);
	if (!res.found || res.waypointCount <= 0)
		return false;

	outWaypoints.reserve(static_cast<std::size_t>(res.waypointCount));
	for (int i = 0; i < res.waypointCount; ++i)
		outWaypoints.emplace_back(res.waypoints[i].x, res.waypoints[i].y, res.waypoints[i].z);
	outExternalAnchor = Vector(res.externalAnchor.x, res.externalAnchor.y, res.externalAnchor.z);
	RCBOT_DIAG("[RCBOT2] nav-barracks-egress userid=%d barracks=%d side=%d dogleg=%d wps=%d from=(%.0f %.0f %.0f) anchor=(%.0f %.0f %.0f) dist=%.0f\n",
		ObserverUserId(observer), obb.entIndex, res.sideIndex, res.isDogleg ? 1 : 0, res.waypointCount,
		from.x, from.y, from.z, outExternalAnchor.x, outExternalAnchor.y, outExternalAnchor.z, res.totalPathDist);
	return true;
}
}

bool TryBlockObservedInfantryEdge(unsigned fromAreaId, unsigned toAreaId, const float seconds,
	std::size_t *outDetourNodes, std::size_t *outDetourEdges)
{
	if (outDetourNodes != nullptr)
		*outDetourNodes = 0;
	if (outDetourEdges != nullptr)
		*outDetourEdges = 0;
	if (!IsLoaded())
		return false;
	SyncNavCachesToMeshRevision();
	CNavArea *fromArea = TheNavMesh->GetNavAreaByID(fromAreaId);
	CNavArea *toArea = TheNavMesh->GetNavAreaByID(toAreaId);
	if (fromArea == nullptr || toArea == nullptr)
		return false;
	EnsureNavComponents();
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;

	const auto edgeOpenForInfantry = [&](CNavArea *cur, CNavArea *next, bool isLadder) -> bool
	{
		if (cur == nullptr || next == nullptr || next == cur || next->IsBlocked(TEAM_ANY, false))
			return false;
		const unsigned a = cur->GetID();
		const unsigned b = next->GetID();
		const std::pair<unsigned, unsigned> key{a, b};
		if (s_blockedEdges.count(key) != 0 || s_infantryPermanentBlockedEdges.count(key) != 0)
			return false;
		const auto timed = s_timedBlockedEdges.find(key);
		if (timed != s_timedBlockedEdges.end() && now < timed->second)
			return false;
		if (s_observedInfantryEdges.IsActive(a, b, now))
			return false;
		if (!isLadder)
		{
			const float heightChange = cur->ComputeAdjacentConnectionHeightChange(next);
			if (heightChange < -kMaxDropHeight)
				return false;
			if (heightChange > kMaxClimbHeight &&
				!(heightChange <= RCBotNavPerf::kMaxCrouchJumpClimbHeight &&
					s_crouchJumpRescueEdges.count(key) != 0))
				return false;
		}
		return true;
	};

	const auto forEachNeighbor = [&](unsigned areaId, auto &&visitNeighbor)
	{
		CNavArea *cur = TheNavMesh->GetNavAreaByID(areaId);
		if (cur == nullptr || cur->IsBlocked(TEAM_ANY, false))
			return;
		for (int dir = NORTH; dir < NUM_DIRECTIONS; ++dir)
		{
			const NavConnectVector *floorList = cur->GetAdjacentAreas(static_cast<NavDirType>(dir));
			const int count = floorList->Count();
			for (int k = 0; k < count; ++k)
			{
				CNavArea *next = floorList->Element(k).area;
				if (!edgeOpenForInfantry(cur, next, false))
					continue;
				if (!visitNeighbor(next->GetID()))
					return;
			}
		}
		const NavLadderConnectVector *upList = cur->GetLadders(CNavLadder::LADDER_UP);
		for (int k = 0; k < upList->Count(); ++k)
		{
			const CNavLadder *ladder = upList->Element(k).ladder;
			if (ladder == nullptr)
				continue;
			CNavArea *tops[3] = { ladder->m_topForwardArea, ladder->m_topLeftArea, ladder->m_topRightArea };
			for (CNavArea *top : tops)
			{
				if (!edgeOpenForInfantry(cur, top, true))
					continue;
				if (!visitNeighbor(top->GetID()))
					return;
			}
		}
		const NavLadderConnectVector *downList = cur->GetLadders(CNavLadder::LADDER_DOWN);
		for (int k = 0; k < downList->Count(); ++k)
		{
			const CNavLadder *ladder = downList->Element(k).ladder;
			if (ladder == nullptr)
				continue;
			if (edgeOpenForInfantry(cur, ladder->m_bottomArea, true))
			{
				if (!visitNeighbor(ladder->m_bottomArea->GetID()))
					return;
			}
		}
	};

	bool newlyBlocked = false;
	const RCBotNavStuckBlock::DetourProofResult proof =
		s_observedInfantryEdges.TryBlockWithDetourProof(
			fromAreaId, toAreaId, seconds, now, forEachNeighbor, &newlyBlocked);
	if (outDetourNodes != nullptr)
		*outDetourNodes = proof.nodesExpanded;
	if (outDetourEdges != nullptr)
		*outDetourEdges = proof.edgesExamined;
	if (newlyBlocked)
		++s_blockGeneration;
	return proof.hasDetour;
}

PathResult BuildPath(const Vector &from, const Vector &to, Path &path,
	CBot* observer)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::NavAStar);
	const auto heavyStart = std::chrono::steady_clock::now();
	const bool countHeavy = (to - from).Length2D() > EmpiresPerf::FrameHeavyBudget::kUrgentShortDistance;
	struct HeavyGuard
	{
		bool active;
		std::chrono::steady_clock::time_point t0;
		~HeavyGuard()
		{
			if (active)
				EmpiresHeavyBudgetConsume(std::chrono::duration_cast<std::chrono::microseconds>(
					std::chrono::steady_clock::now() - t0).count());
		}
	} heavyGuard{ countHeavy, heavyStart };
	// A path search that takes >= 20 ms logs its phases (nav-path-slow): Palmbay 30 bots, run
	// 20261205-145755, single BuildPath calls of 110-360 ms caused most frames over 15 ms.
	struct SlowPathLog
	{
		std::chrono::steady_clock::time_point t0;
		const Vector& from;
		const Vector& to;
		const CBot* observer;
		long long nearestUs = -1, astarUs = -1, detourUs = -1;
		long long calls = 0;
		int result = -1, startId = -1, goalId = -1;
		bool astarOk = false;
		long long Since() const
		{
			return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
		}
		~SlowPathLog()
		{
			const long long total = Since();
			if (total < 20000)
				return;
			RCBOT_DIAG("[RCBOT2] nav-path-slow us=%lld nearest_us=%lld astar_us=%lld detour_us=%lld cost_calls=%lld astar_ok=%d result=%d start_area=%d goal_area=%d from=(%.0f %.0f %.0f) to=(%.0f %.0f %.0f) dist=%.0f userid=%d\n",
				total, nearestUs, astarUs, detourUs, calls, astarOk ? 1 : 0, result, startId, goalId,
				from.x, from.y, from.z, to.x, to.y, to.z, (to - from).Length(),
				ObserverUserId(observer));
		}
	} slowLog{ heavyStart, from, to, observer };
	path.clear();

	if (!IsLoaded())
		return PathResult::NAVMESH_NOT_LOADED;

	// Etappe A2 (Befund 6): Resolve verified external start anchor when starting inside own barracks OBB.
	std::vector<Vector> egressWaypoints;
	Vector planFrom = from;
	const bool hasBarracksEgress = ResolveOwnBarracksEgress(from, to, observer, egressWaypoints, planFrom);

	CNavArea *startArea = TheNavMesh->GetNearestNavArea(planFrom);
	// A bot standing on a prop or in the air fails the ground probe too.
	if (startArea == nullptr)
		startArea = TheNavMesh->GetNearestNavArea(planFrom, 10000.0f, false, false);
	if (startArea == nullptr)
		return PathResult::START_AREA_NOT_FOUND;
	path.startAreaId = static_cast<int>(startArea->GetID());

	CNavArea *goalArea = TheNavMesh->GetNearestNavArea(to);
	// The ground probe fails for goals that sit inside geometry or over
	// water (emp_coast resource points); fall back to plain distance.
	if (goalArea == nullptr)
		goalArea = TheNavMesh->GetNearestNavArea(to, 10000.0f, false, false);
	if (goalArea == nullptr)
		return PathResult::GOAL_AREA_NOT_FOUND;

	EnsureNavComponents();
	const int startComponent = ComponentOf(startArea);
	const int goalComponent = ComponentOf(goalArea);
	path.goalAreaId = static_cast<int>(goalArea->GetID());
	path.startComponent = startComponent;
	path.goalComponent = goalComponent;
	if (startComponent != goalComponent)
	{
		float gap = 0.0f;
		if (CNavArea* snapped = NearestAreaInComponent(to, startComponent, 600.0f, 200.0f, gap))
		{
			LogIslandSnap("goal", goalArea, snapped, gap, to);
			goalArea = snapped;
			path.goalAreaId = static_cast<int>(goalArea->GetID());
			path.goalComponent = ComponentOf(goalArea);
		}
		else if (CNavArea* snappedStart = NearestAreaInComponent(planFrom, goalComponent, 300.0f, 100.0f, gap))
		{
			LogIslandSnap("start", startArea, snappedStart, gap, planFrom);
			startArea = snappedStart;
			path.startAreaId = static_cast<int>(startArea->GetID());
			path.startComponent = ComponentOf(startArea);
		}
		else
			return PathResult::NO_PATH;
	}
	// AP 3: Directed one-way reachability guard (catches high cliff ledges reachable only by dropping off).
	{
		const int startIdx = DenseIndexOf(startArea);
		const int goalIdx = DenseIndexOf(goalArea);
		if (s_directedReach.IsDefinitelyUnreachable(startIdx, goalIdx))
		{
			float gap = 0.0f;
			if (startIdx >= 0 && s_directedReach.sccOf[startIdx] == s_directedReach.mainScc)
			{
				if (CNavArea* snapped = NearestAreaInDirectedMask(to, s_directedReach.reachableFromMain, 600.0f, 200.0f, gap))
				{
					LogIslandSnap("goal-directed", goalArea, snapped, gap, to);
					goalArea = snapped;
					path.goalAreaId = static_cast<int>(goalArea->GetID());
				}
				else
					return PathResult::NO_PATH;
			}
			else if (goalIdx >= 0 && s_directedReach.canReachMain[goalIdx])
			{
				if (CNavArea* snappedStart = NearestAreaInDirectedMask(planFrom, s_directedReach.canReachMain, 300.0f, 100.0f, gap))
				{
					LogIslandSnap("start-directed", startArea, snappedStart, gap, planFrom);
					startArea = snappedStart;
					path.startAreaId = static_cast<int>(startArea->GetID());
				}
				else
					return PathResult::NO_PATH;
			}
			else
				return PathResult::NO_PATH;
		}
	}
	path.goalAreaId = static_cast<int>(goalArea->GetID());

	slowLog.nearestUs = slowLog.Since();
	slowLog.startId = static_cast<int>(startArea->GetID());
	slowLog.goalId = static_cast<int>(goalArea->GetID());
	if (KnownUnreachable(startArea, goalArea))
		return PathResult::NO_PATH;
	CNavArea *closestArea = nullptr;
	s_learnedCostCalls = 0;
	const int spreadBotId = observer != nullptr ? ObserverUserId(observer) : 0;
	const RCBotNavSpread::InfantrySpreadContext spreadCtx =
		RCBotNavSpread::BuildInfantrySpreadContext(planFrom.x, planFrom.y, to.x, to.y, spreadBotId);
	LearnedNavMeshCost learnedCost(observer, RCBotNavStuckBlock::ObservedEdgePolicy::STRICT_BLOCK, &spreadCtx);
	bool astarFound = NavAreaBuildPathHeap(startArea, goalArea, &to,
		learnedCost, &closestArea);
	bool hitTimed = learnedCost.HitTimedBlock();
	if (RCBotNavStuckBlock::ShouldRunObservedInfantryFallbackPass(
		astarFound && closestArea == goalArea, learnedCost.HitObservedInfantryBlock()))
	{
		CNavArea *fallbackClosest = nullptr;
		LearnedNavMeshCost fallbackCost(observer, RCBotNavStuckBlock::ObservedEdgePolicy::EMERGENCY_PENALTY, &spreadCtx);
		const bool fallbackFound = NavAreaBuildPathHeap(startArea, goalArea, &to,
			fallbackCost, &fallbackClosest);
		hitTimed = hitTimed || fallbackCost.HitTimedBlock();
		astarFound = fallbackFound;
		closestArea = fallbackClosest;
		if (fallbackFound && fallbackClosest == goalArea)
		{
			RCBOT_DIAG("[RCBOT2] navmesh-infantry-fallback-pass start=%u goal=%u userid=%d\n",
				startArea->GetID(), goalArea->GetID(), ObserverUserId(observer));
		}
	}
	slowLog.astarUs = slowLog.Since() - slowLog.nearestUs;
	slowLog.calls = s_learnedCostCalls;
	slowLog.astarOk = astarFound && closestArea == goalArea;
	if (!astarFound)
	{
		RememberUnreachable(startArea, hitTimed);
		return PathResult::NO_PATH;
	}
	if (closestArea != goalArea)
		return PathResult::NO_PATH;

	std::vector<CNavArea *> areaPath;
	for (CNavArea *area = goalArea; area != nullptr; area = area->GetParent())
		areaPath.push_back(area);
	if (areaPath.empty() || areaPath.back() != startArea)
		return PathResult::NO_PATH;

	std::reverse(areaPath.begin(), areaPath.end());
	goalArea->GetClosestPointOnArea(to, &path.walkGoal);
	path.targetAboveWalkPlane =
		(to - path.walkGoal).LengthSqr() > 48.0f * 48.0f;
	path.areaIds.reserve(areaPath.size());
	for (CNavArea *area : areaPath)
		path.areaIds.push_back(area->GetID());

	AppendPoint(path, planFrom);
	Vector previous = planFrom;
	for (std::size_t i = 0; i + 1 < areaPath.size(); ++i)
	{
		CNavArea *current = areaPath[i];
		CNavArea *next = areaPath[i + 1];
		const NavTraverseType traverse = next->GetParentHow();
		if (traverse == GO_LADDER_UP || traverse == GO_LADDER_DOWN)
		{
			const bool up = traverse == GO_LADDER_UP;
			const CNavLadder* ladder = FindLadderBetween(current, next, up);
			if (ladder == nullptr)
				return PathResult::NO_PATH;
			const Vector normal = ladder->GetNormal();
			Vector foot = ladder->m_bottom + normal * 24.0f;
			Vector upper = ladder->m_top - normal * 32.0f;
			if (up)
			{
				foot.z = current->GetZ(foot);
				next->GetClosestPointOnArea(upper, &upper);
				AppendPoint(path, foot);
				// Ladder ending in water (emp_palmbay boats): rise beside it first. Heading straight
				// for the top from the sea floor took the bot under the hull (run 20261122-042335).
				// Floating height (bottom rung - 16) is reachable from below and from the surface;
				// 48 under it the surfacing logic kept the bot too high (run 20261122-042908).
				if (enginetrace != nullptr &&
					(enginetrace->GetPointContents(ladder->m_bottom + normal * 24.0f + Vector(0, 0, 16)) & MASK_WATER) != 0 &&
					ladder->m_bottom.z - 16.0f > foot.z + 32.0f)
					AppendPoint(path, Vector(foot.x, foot.y, ladder->m_bottom.z - 16.0f));
				// Climb straight up the ladder rungs to its top before stepping sideways onto
				// top_left/top_right areas (emp_coast bunker ladder 795 1775 -> area 306 at 725 1798:
				// going directly from foot to upper missed the rungs by 70 HU and trapped 4 bots
				// underneath the ceiling for 41-175 s, run 20261128-172232).
				Vector climbTop = ladder->m_top - normal * 4.0f;
				climbTop.z = ladder->m_top.z;
				AppendPoint(path, climbTop);
				path.ladderPoints.push_back(climbTop);
				if ((upper - climbTop).Length2D() > 16.0f)
				{
					AppendPoint(path, upper);
					previous = upper;
				}
				else
				{
					previous = climbTop;
				}
			}
			else
			{
				current->GetClosestPointOnArea(upper, &upper);
				foot.z = next->GetZ(foot);
				// Ladder ending in water: leave over the edge to floating height beside it. The foot on
				// the sea floor lay 7 HU sideways from the top, so the bot stood still on the deck
				// (run 20261122-045840-...-p49933).
				if (enginetrace != nullptr &&
					(enginetrace->GetPointContents(ladder->m_bottom + normal * 24.0f + Vector(0, 0, 16)) & MASK_WATER) != 0)
					foot = Vector(ladder->m_bottom.x + normal.x * 48.0f, ladder->m_bottom.y + normal.y * 48.0f,
						ladder->m_bottom.z - 16.0f);
				AppendPoint(path, upper);
				AppendPoint(path, foot);
				path.ladderPoints.push_back(foot);
				previous = foot;
			}
			continue;
		}
		if (static_cast<int>(traverse) >= static_cast<int>(NUM_DIRECTIONS))
			return PathResult::NO_PATH;

		// Match Valve's Source SDK NextBot area crossing: choose the closest
		// point in the shared portal based on the current position, then keep
		// its Z on the area being exited.
		Vector transition = vec3_origin;
		const NavDirType direction = static_cast<NavDirType>(traverse);
		current->ComputeClosestPointInPortal(next, direction, previous,
			&transition);
		transition.z = current->GetZ(transition);
		// After a drop the point must clear the ledge the bot walks off;
		// otherwise it sits under the bot and can never be reached.
		const bool drop = transition.z - next->GetZ(transition) > 24.0f;
		bool narrowDoorwayCentered = false;
		if (!drop && enginetrace != nullptr)
		{
			// Valve's 25 HU generation grid uses a 22.5 HU probe box, so a 44-48 HU brush
			// doorway straddling a grid line produces a 1-cell (25 HU) NavArea offset up to
			// 6-12 HU from the true doorway opening. Measure both physical jambs across the
			// narrow strip and align the crossing coordinate with the actual opening center.
			const bool moveAlongY = (direction == NORTH || direction == SOUTH);
			const CNavArea *narrow = nullptr;
			const float nextLat = moveAlongY ? next->GetSizeX() : next->GetSizeY();
			const float curLat = moveAlongY ? current->GetSizeX() : current->GetSizeY();
			if (nextLat < RCBotNavSpread::kNarrowCorridorAreaWidthMaxHU &&
				nextLat <= curLat)
			{
				narrow = next;
			}
			else if (curLat < RCBotNavSpread::kNarrowCorridorAreaWidthMaxHU)
			{
				narrow = current;
			}
			if (narrow != nullptr)
			{
				const Vector nc = narrow->GetCenter();
				const float nz = narrow->GetZ(nc);
				const float spanAlong = moveAlongY ? narrow->GetSizeY() : narrow->GetSizeX();
				const float halfAlong = (std::max)(2.0f, (std::min)(48.0f, 0.5f * spanAlong - 2.0f));
				const Vector probeStart(nc.x, nc.y, nz);
				CTraceFilterWorldOnly worldOnly;
				trace_t trNeg, trPos;
				Ray_t rayNeg, rayPos;
				if (moveAlongY)
				{
					const Vector mins(-2.0f, -halfAlong, StepHeight + 1.0f);
					const Vector maxs(2.0f, halfAlong, 68.0f);
					rayNeg.Init(probeStart, Vector(nc.x - 36.0f, nc.y, nz), mins, maxs);
					rayPos.Init(probeStart, Vector(nc.x + 36.0f, nc.y, nz), mins, maxs);
					enginetrace->TraceRay(rayNeg, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &trNeg);
					enginetrace->TraceRay(rayPos, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &trPos);
					if (!trNeg.startsolid && !trPos.startsolid)
					{
						float centered = nc.x;
						if (RCBotNavSpread::TryCenterNarrowCorridorCoord(
							nc.x, trNeg.endpos.x - 2.0f, trPos.endpos.x + 2.0f,
							trNeg.fraction < 1.0f, trPos.fraction < 1.0f, &centered))
						{
							transition.x = centered;
							narrowDoorwayCentered = true;
						}
					}
				}
				else
				{
					const Vector mins(-halfAlong, -2.0f, StepHeight + 1.0f);
					const Vector maxs(halfAlong, 2.0f, 68.0f);
					rayNeg.Init(probeStart, Vector(nc.x, nc.y - 36.0f, nz), mins, maxs);
					rayPos.Init(probeStart, Vector(nc.x, nc.y + 36.0f, nz), mins, maxs);
					enginetrace->TraceRay(rayNeg, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &trNeg);
					enginetrace->TraceRay(rayPos, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &trPos);
					if (!trNeg.startsolid && !trPos.startsolid)
					{
						float centered = nc.y;
						if (RCBotNavSpread::TryCenterNarrowCorridorCoord(
							nc.y, trNeg.endpos.y - 2.0f, trPos.endpos.y + 2.0f,
							trNeg.fraction < 1.0f, trPos.fraction < 1.0f, &centered))
						{
							transition.y = centered;
							narrowDoorwayCentered = true;
						}
					}
				}
			}
		}
		// Playtest 10.12.: Spread infantry across wide portals (halfWidth >= 72 HU, >= 48 HU
		// safety margin from edges, never on drops/doorways/ladders) so squads fan out naturally
		// instead of clamping every bot to the exact same 18-HU corner rail.
		if (spreadCtx.active && !drop && !narrowDoorwayCentered &&
			i > 0 && i + 2 < areaPath.size())
		{
			Vector portalCenter = vec3_origin;
			float portalHalfWidth = 0.0f;
			current->ComputePortal(next, direction, &portalCenter, &portalHalfWidth);
			const float spreadOff = RCBotNavSpread::ComputeWidePortalSpreadOffset(
				spreadCtx.lanePref, portalHalfWidth);
			if (std::fabs(spreadOff) > 4.0f)
			{
				Vector lanePt = portalCenter;
				if (direction == NORTH || direction == SOUTH)
					lanePt.x += spreadOff;
				else
					lanePt.y += spreadOff;
				Vector blended(
					transition.x * 0.30f + lanePt.x * 0.70f,
					transition.y * 0.30f + lanePt.y * 0.70f,
					transition.z);
				const float zCur = current->GetZ(blended);
				const float zNext = next->GetZ(blended);
				if (std::fabs(zCur - zNext) <= 24.0f && std::fabs(zCur - transition.z) <= 24.0f)
				{
					blended.z = zCur;
					transition = blended;
				}
			}
		}
		transition = InsetPortalPoint(
			next, transition, drop ? 56.0f : 18.0f, direction, narrowDoorwayCentered);
		AppendPoint(path, transition);
		previous = transition;
	}
	if (path.targetAboveWalkPlane)
		AppendPoint(path, path.walkGoal);
	else
		AppendPoint(path, to);

	{
		const long long beforeDetour = slowLog.Since();
		ApplyBuildingDetours(path, false, nullptr, observer);
		slowLog.detourUs = slowLog.Since() - beforeDetour;
	}
	if (hasBarracksEgress && !path.points.empty())
	{
		// Prepend verified interior egress legs [from, ...interiorWaypoints...] ahead of
		// path.points[0] (which is already planFrom == externalAnchor) so the bot walks straight
		// out the verified doorway onto the detoured NavMesh route without self-blocking.
		std::vector<Vector> prefix;
		prefix.reserve(egressWaypoints.size() + 1);
		prefix.push_back(from);
		for (std::size_t wi = 0; wi + 1 < egressWaypoints.size(); ++wi)
		{
			if ((egressWaypoints[wi] - prefix.back()).LengthSqr() > 4.0f)
				prefix.push_back(egressWaypoints[wi]);
		}
		if (!prefix.empty() && (prefix.back() - path.points.front()).LengthSqr() <= 4.0f)
			prefix.pop_back();
		if (!prefix.empty())
			path.points.insert(path.points.begin(), prefix.begin(), prefix.end());
	}
	slowLog.result = 0;

	for (std::size_t i = 1; i < path.points.size(); ++i)
		path.length += (path.points[i] - path.points[i - 1]).Length();
	return PathResult::SUCCESS;
}

bool CanReachComponent(const Vector &from, const Vector &to)
{
	if (!IsLoaded())
		return true;
	CNavArea *startArea = TheNavMesh->GetNearestNavArea(from);
	if (startArea == nullptr)
		startArea = TheNavMesh->GetNearestNavArea(from, 10000.0f, false, false);
	if (startArea == nullptr)
		return false;
	CNavArea *goalArea = TheNavMesh->GetNearestNavArea(to);
	if (goalArea == nullptr)
		goalArea = TheNavMesh->GetNearestNavArea(to, 10000.0f, false, false);
	if (goalArea == nullptr)
		return false;
	EnsureNavComponents();
	const int startComponent = ComponentOf(startArea);
	const int goalComponent = ComponentOf(goalArea);
	if (startComponent == goalComponent)
		return true;
	float gap = 0.0f;
	return NearestAreaInComponent(to, startComponent, 600.0f, 200.0f, gap) != nullptr ||
		NearestAreaInComponent(from, goalComponent, 300.0f, 100.0f, gap) != nullptr;
}

namespace
{
bool FindDirectionTo(const CNavArea* from, const CNavArea* to, NavDirType& dir)
{
	for (int d = 0; d < NUM_DIRECTIONS; ++d)
		if (from->IsConnected(to, static_cast<NavDirType>(d)))
		{
			dir = static_cast<NavDirType>(d);
			return true;
		}
	return false;
}

// Forward declaration for AreaVehicleNarrow static-prop choking check (TODO 45 / Wave 4).
struct StaticObstacle { Vector pos; float radius; bool isTree = false; };
const std::vector<StaticObstacle>& StaticPropObstacles();

static bool PropChokesVehicleArea(const CNavArea* area, float width)
{
	if (area == nullptr)
		return false;
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (props.empty())
		return false;
	static std::unordered_map<long long, std::vector<const StaticObstacle*>> s_grid;
	static const StaticObstacle* s_gridData = nullptr;
	static std::size_t s_gridSize = 0;
	constexpr float kCell = 512.0f;
	auto cellKey = [](int cx, int cy) { return (static_cast<long long>(cx) << 32) ^ static_cast<unsigned>(cy); };
	if (s_gridData != props.data() || s_gridSize != props.size())
	{
		s_grid.clear();
		s_gridData = props.data();
		s_gridSize = props.size();
		for (const StaticObstacle& prop : props)
			s_grid[cellKey(static_cast<int>(std::floor(prop.pos.x / kCell)),
				static_cast<int>(std::floor(prop.pos.y / kCell)))].push_back(&prop);
	}
	const Vector c = area->GetCenter();
	const int cx = static_cast<int>(std::floor(c.x / kCell));
	const int cy = static_cast<int>(std::floor(c.y / kCell));
	const float halfClear = width * 0.42f;
	for (int dx = -1; dx <= 1; ++dx)
		for (int dy = -1; dy <= 1; ++dy)
		{
			const auto it = s_grid.find(cellKey(cx + dx, cy + dy));
			if (it == s_grid.end())
				continue;
			for (const StaticObstacle* prop : it->second)
				if (std::fabs(prop->pos.z - c.z) < 180.0f &&
					(prop->pos - c).Length2D() < prop->radius + halfClear)
					return true;
		}
	return false;
}

// True when a square of the vehicle's width around the area centre leaves the mesh or clips a solid
// static prop (gap between walls, rocks or fences that only infantry fits through). Same idea as the
// narrow mask of tools/nav_overview.py (emp_coast (2150 4550); Crossroads BE/NF cliff ramps TODO 45).
bool AreaVehicleNarrowCached(const CNavArea* area, float bucketWidth, std::vector<signed char>& cache)
{
	const unsigned id = area->GetID();
	if (static_cast<std::size_t>(id) < cache.size() && cache[id] >= 0)
		return cache[id] != 0;
	const Vector centre = area->GetCenter();
	const float h = bucketWidth * 0.5f;
	static const float kDirs[][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.7f, 0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {-0.7f, -0.7f}};
	bool narrow = false;
	for (const auto& d : kDirs)
	{
		const Vector probe(centre.x + d[0] * h, centre.y + d[1] * h, centre.z + 40.0f);
		const CNavArea* under = TheNavMesh->GetNavArea(probe, 160.0f);
		if (under == nullptr || std::fabs(under->GetZ(probe) - centre.z) > 70.0f)
		{
			narrow = true;
			break;
		}
	}
	if (!narrow && PropChokesVehicleArea(area, bucketWidth))
		narrow = true;
	if (static_cast<std::size_t>(id) >= cache.size())
		cache.resize(static_cast<std::size_t>(id) + 256u, -1);
	cache[id] = narrow ? 1 : 0;
	return narrow;
}

bool AreaVehicleNarrow(const CNavArea* area, float width)
{
	SyncNavCachesToMeshRevision();
	const int bucket = static_cast<int>(std::lround((std::max)(80.0f, width) / 20.0f));
	const float bucketWidth = static_cast<float>(bucket) * 20.0f;
	return AreaVehicleNarrowCached(area, bucketWidth, s_vehicleNarrowByBucket[bucket]);
}

bool ActiveVehicleClip(edict_t* edict)
{
	if (edict == nullptr || edict->IsFree())
		return false;
	const char* name = edict->GetClassName();
	if (!EmpiresVehicleGateWall::IsVehicleClipClassName(name))
		return false;
	const ICollideable* clip = edict->GetCollideable();
	if (clip == nullptr)
		return false;
	const bool isVPhysicsClip = std::strcmp(name, "func_clip_vphysics") == 0;
	if (!isVPhysicsClip && clip->GetCollisionGroup() != COLLISION_GROUP_VEHICLE_CLIP)
		return false;
	const bool solidNotNone = clip->GetSolid() != SOLID_NONE;
	const bool hasNotSolid = (clip->GetSolidFlags() & FSOLID_NOT_SOLID) != 0;
	bool disabledKnown = false;
	bool disabledVal = false;
	const char* filterName = nullptr;
	if (isVPhysicsClip)
	{
		disabledKnown = EmpiresPropCache::ReadEntityBool(edict, "m_bDisabled", disabledVal);
		CBaseEntity* base = edict->GetUnknown() != nullptr ? edict->GetUnknown()->GetBaseEntity() : nullptr;
		const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
		const unsigned filterOff = map != nullptr ? UTIL_FindInDataMap(map, "m_iFilterName") : 0;
		if (filterOff != 0)
		{
			filterName = *reinterpret_cast<const char* const*>(
				reinterpret_cast<const char*>(base) + filterOff);
		}
	}
	return EmpiresVehicleGateWall::IsActiveVehicleClipEntity(
		name, solidNotNone, hasNotSolid, disabledKnown, disabledVal, filterName);
}

std::vector<BuildingBox> CollectThinVehicleBarriers(const edict_t* drivenVehicle)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::EntScan);
	std::vector<BuildingBox> barriers;
	if (drivenVehicle == nullptr || engine == nullptr || gpGlobals == nullptr || enginetrace == nullptr)
		return barriers;
	const bool wallDetourOn = rcbot_empires_nav_wall_detour.GetBool();
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotBox& mg : snap.movableGates)
		{
			if (mg.handle == nullptr || mg.edict == drivenVehicle)
				continue;
			BuildingBox box;
			box.handle = mg.handle;
			box.className = mg.className;
			box.entIndex = mg.entIndex;
			box.serial = mg.serial;
			box.solidFlags = mg.solidFlags;
			box.mins = mg.worldMins;
			box.maxs = mg.worldMaxs;
			barriers.push_back(box);
		}
		for (const EmpiresSnapshotWall& w : snap.walls)
		{
			if (w.handle == nullptr || w.edict == drivenVehicle)
				continue;
			const bool isBuiltModel = w.isMapWall && w.isBuiltMapWall &&
				std::strcmp(w.className, "emp_eng_map_model") == 0;
			const bool isEngWall = !w.isMapWall;
			if (!EmpiresVehicleGateWall::IsThinVehicleEdgeBarrier(
					false, isEngWall, isBuiltModel, w.solid, w.height, wallDetourOn))
				continue;
			BuildingBox box;
			box.handle = w.handle;
			box.className = w.className;
			box.entIndex = w.entIndex;
			box.serial = w.serial;
			box.solidFlags = w.solidFlags;
			box.mins = w.worldMins;
			box.maxs = w.worldMaxs;
			barriers.push_back(box);
		}
		return barriers;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* edict = engine->PEntityOfEntIndex(i);
		if (edict == nullptr || edict == drivenVehicle || edict->IsFree())
			continue;
		const char* name = edict->GetClassName();
		if (name == nullptr)
			continue;
		const bool isGate = IsSolidMovableGateForVehicle(edict, name);
		const bool isBuiltModel = !isGate && std::strcmp(name, "emp_eng_map_model") == 0 &&
			IsBuiltEmpiresMapObject(edict);
		const bool isEngWall = !isGate && !isBuiltModel &&
			RCBotNavStuckBlock::IsEngineerWallClass(name) &&
			IsSolidTallEngineerWall(edict, true);
		if (!isGate && !isBuiltModel && !isEngWall)
			continue;
		ICollideable* col = edict->GetCollideable();
		IServerEntity* se = edict->GetIServerEntity();
		if (col == nullptr || se == nullptr || col->GetSolid() == SOLID_NONE ||
			(col->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
			continue;
		BuildingBox box;
		box.handle = se;
		box.className = name;
		box.entIndex = i;
		box.serial = static_cast<int>(edict->m_NetworkSerialNumber);
		box.solidFlags = col->GetSolidFlags();
		col->WorldSpaceSurroundingBounds(&box.mins, &box.maxs);
		barriers.push_back(box);
	}
	return barriers;
}

void InitVehicleClipSweep(Ray_t& ray, const Vector& from, const Vector& to, float width)
{
	const float half = width * 0.5f;
	ray.Init(from, to, Vector(-half, -half, 20.0f), Vector(half, half, 92.0f));
}

std::vector<BuildingBox> CollectVehicleClips()
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::EntScan);
	std::vector<BuildingBox> clips;
	if (engine == nullptr || gpGlobals == nullptr || enginetrace == nullptr)
		return clips;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		clips.reserve(snap.vehicleClips.size());
		for (const EmpiresSnapshotBox& c : snap.vehicleClips)
		{
			if (c.edict == nullptr || c.edict->IsFree() ||
				static_cast<int>(c.edict->m_NetworkSerialNumber) != c.serial ||
				!ActiveVehicleClip(c.edict))
				continue;
			IServerEntity* liveHandle = c.edict->GetIServerEntity();
			if (liveHandle == nullptr)
				continue;
			BuildingBox bounds;
			bounds.handle = liveHandle;
			bounds.className = c.className;
			bounds.mins = c.worldMins;
			bounds.maxs = c.worldMaxs;
			bounds.entIndex = c.entIndex;
			bounds.serial = c.serial;
			bounds.solidFlags = c.solidFlags;
			clips.push_back(bounds);
		}
		return clips;
	}
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* edict = engine->PEntityOfEntIndex(i);
		if (!ActiveVehicleClip(edict) || edict->GetIServerEntity() == nullptr)
			continue;
		BuildingBox bounds;
		bounds.handle = edict->GetIServerEntity();
		bounds.className = edict->GetClassName();
		edict->GetCollideable()->WorldSpaceSurroundingBounds(&bounds.mins, &bounds.maxs);
		clips.push_back(bounds);
	}
	return clips;
}

bool ClipsBlockSegment(const std::vector<BuildingBox>& clips, const Vector& from, const Vector& to, float width)
{
	const float half = width * 0.5f;
	const Vector lowerPad(half, half, 92.0f);
	const Vector upperPad(half, half, -20.0f);
	for (const BuildingBox& clip : clips)
	{
		if (!SegmentCrossesBox(from, to, clip.mins - lowerPad, clip.maxs + upperPad))
			continue;
		Ray_t ray;
		InitVehicleClipSweep(ray, from, to, width);
		trace_t hit;
		enginetrace->ClipRayToEntity(ray, MASK_SOLID, clip.handle, &hit);
		// A vehicle overlapping a re-enabled clip may still move out, and a gentle
		// upward ramp face (e.g. built Crossroads one-way exit ramps) stays drivable.
		if (EmpiresDoors::VehicleClipHitBlocks(hit.DidHit(), hit.startsolid, hit.allsolid, hit.plane.normal.z))
			return true;
	}
	return false;
}

// 9.8: tan of the steepest area incline a vehicle may climb into, 0 = no limit (set per BuildVehiclePath call).
// The Palmbay CV stalls from low speed on ~23-26 deg banks (runs 20261127-185703/-190017); the planner then sent
// it down the shore bank and up a 25-40 deg one it could not climb, and it slid into the sea.
float s_vehicleMaxClimbTan = 0.0f;
// TODO 28 hot zones: extra cost factor per nav area for the vehicle route being planned (gaps between buildings,
// tree/rock clusters); set by BuildVehiclePath for the duration of one plan.
const std::unordered_map<unsigned, float>* s_vehicleHotCost = nullptr;

float AreaInclineTan(const CNavArea* area)
{
	SyncNavCachesToMeshRevision();
	const unsigned id = area->GetID();
	if (static_cast<std::size_t>(id) < s_areaInclineVec.size() && s_areaInclineVec[id] >= 0.0f)
		return s_areaInclineVec[id];
	const float sx = area->GetSizeX();
	const float sy = area->GetSizeY();
	float tanVal = 0.0f;
	if (sx >= 1.0f && sy >= 1.0f)
	{
		const float nw = area->GetCorner(NORTH_WEST).z;
		const float ne = area->GetCorner(NORTH_EAST).z;
		const float se = area->GetCorner(SOUTH_EAST).z;
		const float sw = area->GetCorner(SOUTH_WEST).z;
		const float gx = 0.5f * ((ne - nw) + (se - sw)) / sx;
		const float gy = 0.5f * ((sw - nw) + (se - ne)) / sy;
		tanVal = std::sqrt(gx * gx + gy * gy);
	}
	if (static_cast<std::size_t>(id) >= s_areaInclineVec.size())
		s_areaInclineVec.resize(static_cast<std::size_t>(id) + 256u, -1.0f);
	s_areaInclineVec[id] = tanVal;
	return tanVal;
}

// Wave 4B-1: Read exact horizontal road/track overlay world quads from BSP LUMP_OVERLAYS (45)
// once per map load (< 0.5 ms, zero traces). Returns empty on maps without road overlays or
// compressed/unreadable lumps.
const std::vector<EmpiresVehicleHighway::RoadOverlayQuad>& ReadBspRoadOverlayQuads()
{
	static std::vector<EmpiresVehicleHighway::RoadOverlayQuad> s_quads;
	static std::string s_loadedMap;
	if (gpGlobals == nullptr || engine == nullptr)
		return s_quads;
	const char* map = STRING(gpGlobals->mapname);
	if (map == nullptr || map[0] == '\0')
		return s_quads;
	if (s_loadedMap == map)
		return s_quads;
	s_loadedMap = map;
	s_quads.clear();

	char gameDir[512] = {};
	engine->GetGameDir(gameDir, sizeof(gameDir));
	const std::string pathName = std::string(gameDir) + "/maps/" + map + ".bsp";
	FILE* file = std::fopen(pathName.c_str(), "rb");
	if (file == nullptr)
		return s_quads;

	const auto readAt = [&](long offset, void* out, std::size_t size) -> bool
	{
		return offset >= 0 && std::fseek(file, offset, SEEK_SET) == 0 &&
			std::fread(out, 1, size, file) == size;
	};
	struct LumpHdr { int32_t offset, length, version, fourcc; };
	char ident[4] = {};
	int32_t bspVer = 0;
	if (!readAt(0, ident, 4) || std::memcmp(ident, "VBSP", 4) != 0 ||
		!readAt(4, &bspVer, 4) || (bspVer != 19 && bspVer != 20))
	{
		std::fclose(file);
		return s_quads;
	}
	auto readLumpBytes = [&](int lumpIdx, std::vector<char>& buf) -> bool
	{
		LumpHdr lh{};
		if (!readAt(8 + 16 * lumpIdx, &lh, sizeof(lh)) || lh.fourcc != 0 || lh.offset < 0 || lh.length < 0)
			return false;
		if (lh.length == 0)
		{
			buf.clear();
			return true;
		}
		if (lh.length > 32 * 1024 * 1024)
			return false;
		buf.resize(static_cast<std::size_t>(lh.length));
		return readAt(lh.offset, buf.data(), buf.size());
	};

	std::vector<char> overlaysBuf, texInfoBuf, texDataBuf, strTableBuf, strDataBuf;
	const bool ok = readLumpBytes(45, overlaysBuf) && overlaysBuf.size() >= 352u &&
		readLumpBytes(6, texInfoBuf) &&
		readLumpBytes(2, texDataBuf) &&
		readLumpBytes(44, strTableBuf) &&
		readLumpBytes(43, strDataBuf);
	std::fclose(file);
	if (!ok || strDataBuf.empty())
		return s_quads;

	const std::size_t texInfoCount = texInfoBuf.size() / 72u;
	const std::size_t texDataCount = texDataBuf.size() / 32u;
	const std::size_t strTableCount = strTableBuf.size() / 4u;
	const std::size_t overlayCount = overlaysBuf.size() / 352u;
	for (std::size_t i = 0; i < overlayCount; ++i)
	{
		const char* base = &overlaysBuf[i * 352u];
		int16_t texInfoIdx = -1;
		std::memcpy(&texInfoIdx, base + 4, 2);
		if (texInfoIdx < 0 || static_cast<std::size_t>(texInfoIdx) >= texInfoCount)
			continue;
		int32_t texDataIdx = -1;
		std::memcpy(&texDataIdx, &texInfoBuf[static_cast<std::size_t>(texInfoIdx) * 72u + 68u], 4);
		if (texDataIdx < 0 || static_cast<std::size_t>(texDataIdx) >= texDataCount)
			continue;
		int32_t strTableIdx = -1;
		std::memcpy(&strTableIdx, &texDataBuf[static_cast<std::size_t>(texDataIdx) * 32u + 12u], 4);
		if (strTableIdx < 0 || static_cast<std::size_t>(strTableIdx) >= strTableCount)
			continue;
		int32_t strOff = -1;
		std::memcpy(&strOff, &strTableBuf[static_cast<std::size_t>(strTableIdx) * 4u], 4);
		if (strOff < 0 || static_cast<std::size_t>(strOff) >= strDataBuf.size())
			continue;
		const char* rawStr = &strDataBuf[static_cast<std::size_t>(strOff)];
		const std::size_t maxRem = strDataBuf.size() - static_cast<std::size_t>(strOff);
		const std::size_t sLen = strnlen(rawStr, (std::min)(maxRem, static_cast<std::size_t>(255)));
		char matBuf[256];
		std::memcpy(matBuf, rawStr, sLen);
		matBuf[sLen] = '\0';
		if (!EmpiresVehicleHighway::IsRoadOverlayMaterialName(matBuf))
			continue;

		float uv[12];
		float origin[3];
		float basisNormal[3];
		std::memcpy(uv, base + 280, sizeof(uv));
		std::memcpy(origin, base + 328, sizeof(origin));
		std::memcpy(basisNormal, base + 340, sizeof(basisNormal));
		EmpiresVehicleHighway::RoadOverlayQuad quad;
		if (EmpiresVehicleHighway::DecodeSourceOverlayWorldQuad(uv, origin, basisNormal, quad))
			s_quads.push_back(quad);
	}
	return s_quads;
}

// TODO 48 (Stage 1) + Wave 4 (TODO 76 & 77): Precompute static per-area NavMesh vehicle clearance
// distance-field + geometric terrain-highway cost + BSP road-overlay membership once per map load
// (< 5 ms, zero traces). Seeds boundary cliffs/walls, steep >30 deg slopes, >21 deg embankment
// shoulders, deep water, crouch/jump areas, and solid static props (with tree halo), then
// propagates bounded multi-source Dijkstra up to kMaxVehicleClearanceHU.
void EnsureVehicleClearanceField()
{
	SyncNavCachesToMeshRevision();
	const unsigned count = static_cast<unsigned>(TheNavAreas.Count());
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (s_vehicleClearanceValid && s_vehicleClearanceAreaCount == count &&
		s_vehicleClearancePropCount == props.size())
	{
		return;
	}
	s_areaVehicleClearanceVec.clear();
	s_areaTerrainHighwayBaseVec.clear();
	s_areaOnRoadOverlayVec.clear();
	s_mapHasRoadOverlayNetwork = false;
	s_vehicleClearanceValid = true;
	s_vehicleClearanceAreaCount = count;
	s_vehicleClearancePropCount = props.size();
	if (count == 0)
		return;

	std::vector<CNavArea*> denseAreas;
	denseAreas.reserve(count);
	unsigned maxAreaId = 0;
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		if (area == nullptr)
			continue;
		denseAreas.push_back(area);
		if (area->GetID() > maxAreaId)
			maxAreaId = area->GetID();
	}
	const std::size_t n = denseAreas.size();
	if (n == 0)
		return;

	std::vector<RCBotNavPerf::VehicleClearanceNode> nodes(n);
	std::vector<std::vector<int>> adj(n);
	std::vector<float> gradX(n, 0.0f);
	std::vector<float> gradY(n, 0.0f);
	std::vector<float> incVec(n, 0.0f);
	for (std::size_t idx = 0; idx < n; ++idx)
		adj[idx].reserve(6);
	auto addUndirectedEdge = [&](std::size_t u, int v)
	{
		auto& list = adj[u];
		if (std::find(list.begin(), list.end(), v) == list.end())
			list.push_back(v);
	};
	for (std::size_t idx = 0; idx < n; ++idx)
	{
		CNavArea* area = denseAreas[idx];
		const Vector c = area->GetCenter();
		RCBotNavPerf::VehicleClearanceNode& node = nodes[idx];
		node.centerX = c.x;
		node.centerY = c.y;
		node.minExtent = (std::min)(area->GetSizeX(), area->GetSizeY());
		const float sx = area->GetSizeX();
		const float sy = area->GetSizeY();
		if (sx >= 1.0f && sy >= 1.0f)
		{
			const float nw = area->GetCorner(NORTH_WEST).z;
			const float ne = area->GetCorner(NORTH_EAST).z;
			const float se = area->GetCorner(SOUTH_EAST).z;
			const float sw = area->GetCorner(SOUTH_WEST).z;
			gradX[idx] = 0.5f * ((ne - nw) + (se - sw)) / sx;
			gradY[idx] = 0.5f * ((sw - nw) + (se - ne)) / sy;
		}
		const float incTan = AreaInclineTan(area);
		incVec[idx] = incTan;
		const bool badAttr = (area->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0;
		const bool steep = incTan > 0.577f;
		const bool deepWater = area->IsUnderwater() && AreaWaterDepth(area) > 32.0f;
		node.hardHazard = badAttr || steep || deepWater;
		if (!node.hardHazard && incTan > EmpiresVehicleHighway::kEmbankmentShoulderTan)
			node.seedOverrideHU = EmpiresVehicleHighway::kEmbankmentShoulderSeedHU;

		int openSides = 0;
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			bool dirHasVehLink = false;
			const int adjCount = area->GetAdjacentCount(static_cast<NavDirType>(d));
			for (int k = 0; k < adjCount; ++k)
			{
				CNavArea* other = area->GetAdjacentArea(static_cast<NavDirType>(d), k);
				if (other == nullptr || (other->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0)
					continue;
				const float dh = area->ComputeAdjacentConnectionHeightChange(other);
				if (dh <= 30.0f && dh >= -160.0f)
				{
					dirHasVehLink = true;
					const int otherIdx = DenseIndexOf(other);
					if (otherIdx >= 0 && otherIdx != static_cast<int>(idx) &&
						static_cast<std::size_t>(otherIdx) < n)
					{
						addUndirectedEdge(idx, otherIdx);
						addUndirectedEdge(static_cast<std::size_t>(otherIdx), static_cast<int>(idx));
					}
				}
			}
			if (dirHasVehLink)
				++openSides;
		}
		node.openEdgeBorder = (openSides < NUM_DIRECTIONS);
	}

	// Mark nav areas directly under/grazing BSP static props (trees, boulders, pillars) and seed
	// Wave 4A soft tree-clearance halos so routes give roadside tree trunks ~180-240 HU berth.
	if (TheNavMesh != nullptr && !props.empty())
	{
		for (const StaticObstacle& prop : props)
		{
			const float hardPad = prop.radius + EmpiresVehicleHighway::kTreeHardPadHU;
			const float queryPad = prop.isTree
				? (prop.radius + EmpiresVehicleHighway::kTreeHaloPadHU)
				: hardPad;
			Extent query;
			query.lo = Vector(prop.pos.x - queryPad, prop.pos.y - queryPad, prop.pos.z - 180.0f);
			query.hi = Vector(prop.pos.x + queryPad, prop.pos.y + queryPad, prop.pos.z + 180.0f);
			CUtlVector<CNavArea*> nearAreas;
			TheNavMesh->CollectAreasOverlappingExtent(query, &nearAreas);
			FOR_EACH_VEC(nearAreas, k)
			{
				CNavArea* a = nearAreas[k];
				if (a == nullptr)
					continue;
				const Vector ac = a->GetCenter();
				if (std::fabs(prop.pos.z - ac.z) >= 180.0f)
					continue;
				const float d2D = (prop.pos - ac).Length2D();
				if (d2D >= queryPad)
					continue;
				const int di = DenseIndexOf(a);
				if (di < 0 || static_cast<std::size_t>(di) >= n)
					continue;
				RCBotNavPerf::VehicleClearanceNode& nd = nodes[static_cast<std::size_t>(di)];
				if (d2D < hardPad)
				{
					nd.hardHazard = true;
				}
				else if (prop.isTree)
				{
					const float haloSeed = EmpiresVehicleHighway::ComputeTreeHaloClearanceSeed(d2D, prop.radius);
					if (haloSeed >= 0.0f)
						nd.seedOverrideHU = (nd.seedOverrideHU < 0.0f) ? haloSeed : (std::min)(nd.seedOverrideHU, haloSeed);
				}
			}
		}
	}

	const std::vector<float> field = RCBotNavPerf::ComputeVehicleClearanceField(
		nodes, adj, RCBotNavPerf::kMaxVehicleClearanceHU);

	// Wave 4B-1: Mark areas covered by verified horizontal BSP LUMP_OVERLAYS road quads.
	const std::vector<EmpiresVehicleHighway::RoadOverlayQuad>& roadQuads = ReadBspRoadOverlayQuads();
	std::vector<std::uint8_t> denseOnRoad(n, 0u);
	int roadAreaCount = 0;
	if (TheNavMesh != nullptr && !roadQuads.empty())
	{
		constexpr float kOverlayPadXY = 135.0f;
		for (const EmpiresVehicleHighway::RoadOverlayQuad& q : roadQuads)
		{
			Extent query;
			query.lo = Vector(q.minX - kOverlayPadXY, q.minY - kOverlayPadXY, q.z - 260.0f);
			query.hi = Vector(q.maxX + kOverlayPadXY, q.maxY + kOverlayPadXY, q.z + 260.0f);
			CUtlVector<CNavArea*> nearAreas;
			TheNavMesh->CollectAreasOverlappingExtent(query, &nearAreas);
			FOR_EACH_VEC(nearAreas, k)
			{
				CNavArea* a = nearAreas[k];
				if (a == nullptr)
					continue;
				const int di = DenseIndexOf(a);
				if (di < 0 || static_cast<std::size_t>(di) >= n || denseOnRoad[static_cast<std::size_t>(di)] != 0u)
					continue;
				const Vector ac = a->GetCenter();
				if (EmpiresVehicleHighway::PointInPaddedOverlayQuad(ac.x, ac.y, ac.z, q, kOverlayPadXY, 260.0f))
				{
					denseOnRoad[static_cast<std::size_t>(di)] = 1u;
					++roadAreaCount;
				}
			}
		}
	}
	s_mapHasRoadOverlayNetwork = (roadAreaCount >= 12);

	const std::size_t tableCap = static_cast<std::size_t>(maxAreaId) + 1u;
	s_areaVehicleClearanceVec.assign(tableCap, RCBotNavPerf::kMaxVehicleClearanceHU);
	s_areaTerrainHighwayBaseVec.assign(tableCap, 0.0f);
	s_areaOnRoadOverlayVec.assign(tableCap, 0u);
	int hazardCount = 0;
	int borderCount = 0;
	for (std::size_t idx = 0; idx < n; ++idx)
	{
		const unsigned id = denseAreas[idx]->GetID();
		if (static_cast<std::size_t>(id) < tableCap)
		{
			s_areaVehicleClearanceVec[id] = field[idx];
			float roughness = 0.0f;
			const auto& nbs = adj[idx];
			if (!nbs.empty())
			{
				float acc = 0.0f;
				for (const int nb : nbs)
					acc += std::hypot(gradX[idx] - gradX[static_cast<std::size_t>(nb)],
						gradY[idx] - gradY[static_cast<std::size_t>(nb)]);
				roughness = acc / static_cast<float>(nbs.size());
			}
			s_areaTerrainHighwayBaseVec[id] = EmpiresVehicleHighway::ComputeStaticAreaHighwayPenalty(
				incVec[idx], roughness, field[idx], false, false, 0.0f);
			s_areaOnRoadOverlayVec[id] = denseOnRoad[idx];
		}
		if (nodes[idx].hardHazard)
			++hazardCount;
		else if (nodes[idx].openEdgeBorder)
			++borderCount;
	}
	RCBOT_DIAG("[RCBOT2] navmesh-vehicle-clearance areas=%zu hazards=%d borders=%d props=%zu road_quads=%zu road_areas=%d\n",
		n, hazardCount, borderCount, props.size(), roadQuads.size(), roadAreaCount);
}

// P0-b: Exact epoch-keyed func_vehicleclip edge cache + per-area clip proximity bitset
// + allocation-free vehicle unreachable / strict-bypass / partial-frontier caches.
struct VehicleClipEdgeCache
{
	struct WidthEntry
	{
		std::unordered_map<std::uint64_t, bool> edges;
		std::vector<std::uint8_t> areaNearClip;
		bool areaNearClipBuilt = false;
	};
	std::string mapName;
	int areaCount = -1;
	std::uint64_t clipsSig = 0;
	std::unordered_map<int, WidthEntry> byWidth;

	void Clear()
	{
		mapName.clear();
		areaCount = -1;
		clipsSig = 0;
		byWidth.clear();
	}

	WidthEntry& ForWidth(const char* map, const int areas,
		const std::uint64_t sig, const int widthInt)
	{
		const char* safeMap = map != nullptr ? map : "";
		if (mapName != safeMap || areaCount != areas || clipsSig != sig)
		{
			byWidth.clear();
			mapName = safeMap;
			areaCount = areas;
			clipsSig = sig;
		}
		else if (byWidth.size() > 16 && byWidth.find(widthInt) == byWidth.end())
		{
			byWidth.clear();
		}
		return byWidth[widthInt];
	}
};

VehicleClipEdgeCache s_vehicleClipEdgeCache;
EmpiresPerf::VehicleUnreachableCache s_vehicleUnreachableCache;
EmpiresPerf::VehicleUnreachableCache s_vehicleStrictBypassCache;
EmpiresPerf::VehicleUnreachableCache s_vehiclePartialTargetCache;
std::string s_vehicleUnreachableMap;
int s_vehicleUnreachableAreas = -1;

std::uint64_t ComputeBuildingBoxesSignature(const std::vector<BuildingBox>& boxes)
{
	std::uint64_t h = 14695981039346656037ULL;
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(boxes.size()));
	for (const BuildingBox& b : boxes)
	{
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.entIndex)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.serial)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(b.solidFlags)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.mins.x))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.mins.y))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.mins.z))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.maxs.x))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.maxs.y))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(b.maxs.z))));
	}
	return h;
}

// Vehicles: no ladders, no jump steps, no crouch holes, no deep drops; narrow
// links cost extra; links a vehicle got stuck on are closed for vehicles only.
// Cached static worldspawn ceiling height above the area floor (ignores entities such as
// func_door gates and buildings so only permanent map overhangs/arches/tunnels are cached).
float AreaCeilingClearanceCached(const CNavArea* area)
{
	SyncNavCachesToMeshRevision();
	if (area == nullptr || enginetrace == nullptr)
		return EmpiresVehicleClearance::kMaxCeilingProbeHeight;
	const unsigned id = area->GetID();
	if (static_cast<std::size_t>(id) < s_areaCeilingClearanceVec.size() &&
		s_areaCeilingClearanceVec[id] >= 0.0f)
	{
		return s_areaCeilingClearanceVec[id];
	}
	const Vector center = area->GetCenter();
	CTraceFilterWorldOnly worldOnly;
	float clearance = EmpiresVehicleClearance::kMaxCeilingProbeHeight;
	for (const float startLift : {24.0f, 44.0f})
	{
		Ray_t ray;
		trace_t hit;
		const Vector start = center + Vector(0.0f, 0.0f, startLift);
		const Vector end = center + Vector(0.0f, 0.0f, EmpiresVehicleClearance::kMaxCeilingProbeHeight);
		ray.Init(start, end);
		enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &worldOnly, &hit);
		if (hit.startsolid)
			continue;
		if (hit.fraction < 1.0f)
			clearance = (std::max)(0.0f, hit.endpos.z - center.z);
		else
			clearance = EmpiresVehicleClearance::kMaxCeilingProbeHeight;
		break;
	}
	if (static_cast<std::size_t>(id) >= s_areaCeilingClearanceVec.size())
		s_areaCeilingClearanceVec.resize(static_cast<std::size_t>(id) + 256u, -1.0f);
	s_areaCeilingClearanceVec[id] = clearance;
	return clearance;
}

class VehicleNavMeshCost
{
public:
	static constexpr std::size_t kMaxStrictBlockedTrack = 256;

	VehicleNavMeshCost(float width, float maxWaterDepth, const std::vector<BuildingBox>& clips,
		const std::unordered_set<unsigned>* occupied,
		const CNavArea* startArea = nullptr, const std::unordered_set<unsigned>* blockedStartExits = nullptr,
		bool strictNarrow = false, const Vector& from = Vector(0, 0, 0), const Vector& to = Vector(0, 0, 0),
		bool useFlatOccupied = false, bool useFlatHot = false,
		std::unordered_map<std::uint64_t, bool>* clipEdgeCache = nullptr,
		const Vector* clipsUnionMin = nullptr, const Vector* clipsUnionMax = nullptr,
		std::vector<CNavArea*>* strictBlockedTargets = nullptr,
		const std::vector<std::uint8_t>* areaNearClip = nullptr,
		float requiredHeight = 0.0f)
		: m_width(width),
		  m_maxWaterDepth(maxWaterDepth),
		  m_requiredHeight(requiredHeight),
		  m_clips(clips),
		  m_occupied(occupied),
		  m_startArea(startArea),
		  m_blockedStartExits(blockedStartExits),
		  m_strictNarrow(strictNarrow),
		  m_useFlatOccupied(useFlatOccupied),
		  m_useFlatHot(useFlatHot),
		  m_from(from),
		  m_to(to),
		  m_now(gpGlobals != nullptr ? gpGlobals->curtime : 0.0f),
		  m_slopeCost(rcbot_empires_vehicle_slope_cost.GetFloat()),
		  m_narrowCost(rcbot_empires_vehicle_narrow_cost.GetFloat()),
		  m_highwayCostEnabled(rcbot_empires_vehicle_highway_cost.GetBool()),
		  m_roadOverlayBonus(rcbot_empires_vehicle_road_overlay_bonus.GetFloat()),
		  m_hasBlocked(!s_blockedEdges.empty()),
		  m_hasTimed(!s_timedBlockedEdges.empty()),
		  m_hasVehBlocked(!s_vehicleBlockedEdges.empty()),
		  m_hasClips(!clips.empty()),
		  m_clipEdgeCache(clipEdgeCache),
		  m_hasClipsUnion(clipsUnionMin != nullptr && clipsUnionMax != nullptr),
		  m_clipsUnionMin(clipsUnionMin != nullptr ? *clipsUnionMin : Vector(0, 0, 0)),
		  m_clipsUnionMax(clipsUnionMax != nullptr ? *clipsUnionMax : Vector(0, 0, 0)),
		  m_strictBlockedTargets(strictBlockedTargets),
		  m_areaNearClip(areaNearClip)
	{
		const int bucket = static_cast<int>(std::lround((std::max)(80.0f, width) / 20.0f));
		m_narrowBucketWidth = static_cast<float>(bucket) * 20.0f;
		m_narrowCache = &s_vehicleNarrowByBucket[bucket];
		if (m_strictBlockedTargets != nullptr)
			m_strictBlockedTargets->clear();
	}

	bool SawStrictNarrowBlock() const { return m_sawStrictNarrowBlock; }
	bool StrictBlockedOverflow() const { return m_strictBlockedOverflow; }
	bool SawTimedBlock() const { return m_sawTimedBlock; }

	float operator()(CNavArea* area, CNavArea* fromArea, const CNavLadder* ladder,
		const CFuncElevator* elevator, const float length) const
	{
		if (fromArea == nullptr)
			return 0.0f;
		if (ladder != nullptr || elevator != nullptr || area == nullptr)
			return -1.0f;
		if (area->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP))
			return -1.0f;
		const unsigned areaId = area->GetID();
		// The mesh predates the buildings: areas under a building are not drivable.
		if (m_useFlatOccupied)
		{
			if (static_cast<std::size_t>(areaId) < s_vehOccupiedGen.size() &&
				s_vehOccupiedGen[areaId] == s_vehOccupiedEpoch)
				return -1.0f;
		}
		else if (m_occupied != nullptr && m_occupied->count(areaId) != 0)
		{
			return -1.0f;
		}
		if (fromArea == m_startArea && m_blockedStartExits != nullptr && m_blockedStartExits->count(areaId) != 0)
			return -1.0f;
		// Water: fords up to m_maxWaterDepth (measured per vehicle) are driven, deeper water stalls or wrecks the
		// vehicle (user 15.11.). A vehicle already that deep may still drive on to get out.
		const float waterDepth = area->IsUnderwater() ? AreaWaterDepth(area) : 0.0f;
		if (waterDepth > m_maxWaterDepth && AreaWaterDepth(fromArea) <= m_maxWaterDepth)
			return -1.0f;
		if (m_hasBlocked || m_hasTimed || m_hasVehBlocked)
		{
			const std::pair<unsigned, unsigned> key{fromArea->GetID(), areaId};
			if (m_hasBlocked && s_blockedEdges.count(key) != 0)
				return -1.0f;
			if (m_hasTimed)
			{
				const auto timed = s_timedBlockedEdges.find(key);
				if (timed != s_timedBlockedEdges.end() && m_now < timed->second)
				{
					m_sawTimedBlock = true;
					return -1.0f;
				}
			}
			if (m_hasVehBlocked)
			{
				const auto vehicle = s_vehicleBlockedEdges.find(key);
				if (vehicle != s_vehicleBlockedEdges.end() && m_now < vehicle->second.expireAt &&
					EmpiresVehicleClearance::EdgeBlockAppliesToHeight(vehicle->second.minHeight, m_requiredHeight))
				{
					m_sawTimedBlock = true;
					return -1.0f;
				}
			}
		}
		if (m_requiredHeight > 0.0f)
		{
			const float toCeil = AreaCeilingClearanceCached(area);
			if (toCeil < m_requiredHeight)
			{
				const float fromCeil = AreaCeilingClearanceCached(fromArea);
				if (EmpiresVehicleClearance::NavEdgeBlockedByCeiling(fromCeil, toCeil, m_requiredHeight))
					return -1.0f;
			}
		}
		const float heightChange = fromArea->ComputeAdjacentConnectionHeightChange(area);
		if (heightChange > kVehicleMaxStep || heightChange < -kVehicleMaxDrop)
			return -1.0f;
		const bool climbing = area->GetCenter().z > fromArea->GetCenter().z + 4.0f;
		const float climbIncline = climbing ? AreaInclineTan(area) : 0.0f;
		if (s_vehicleMaxClimbTan > 0.0f && climbing && climbIncline > s_vehicleMaxClimbTan)
			return -1.0f;
		// P0-b: Check func_vehicleclip via exact epoch-keyed edge cache BEFORE m_strictNarrow so
		// clip-sealed boundaries never falsely set m_sawStrictNarrowBlock and wide roads away from
		// clips never pay FindDirectionTo / ComputePortal / 202-clip scan overhead.
		bool havePortal = false;
		float cachedHalfWidth = 0.0f;
		if (m_hasClips)
		{
			bool mayHitClips = true;
			if (m_areaNearClip != nullptr)
			{
				const unsigned fromId = fromArea->GetID();
				const bool fromNear = static_cast<std::size_t>(fromId) < m_areaNearClip->size() && (*m_areaNearClip)[fromId] != 0;
				const bool toNear = static_cast<std::size_t>(areaId) < m_areaNearClip->size() && (*m_areaNearClip)[areaId] != 0;
				mayHitClips = fromNear || toNear;
			}
			else if (m_hasClipsUnion)
			{
				const Vector& fNw = fromArea->GetCorner(NORTH_WEST);
				const Vector& fSe = fromArea->GetCorner(SOUTH_EAST);
				const Vector& tNw = area->GetCorner(NORTH_WEST);
				const Vector& tSe = area->GetCorner(SOUTH_EAST);
				const float padXY = m_width * 0.5f + 16.0f;
				const float minX = (std::min)(fNw.x, tNw.x);
				const float maxX = (std::max)(fSe.x, tSe.x);
				const float minY = (std::min)(fNw.y, tNw.y);
				const float maxY = (std::max)(fSe.y, tSe.y);
				if (maxX < m_clipsUnionMin.x - padXY || minX > m_clipsUnionMax.x + padXY ||
					maxY < m_clipsUnionMin.y - padXY || minY > m_clipsUnionMax.y + padXY)
				{
					mayHitClips = false;
				}
			}
			if (mayHitClips)
			{
				const bool isStartStep = (fromArea == m_startArea);
				const std::uint64_t edgeKey =
					(static_cast<std::uint64_t>(fromArea->GetID()) << 32) | static_cast<std::uint64_t>(areaId);
				bool clipBlocked = false;
				bool foundClip = false;
				if (!isStartStep && m_clipEdgeCache != nullptr)
				{
					const auto it = m_clipEdgeCache->find(edgeKey);
					if (it != m_clipEdgeCache->end())
					{
						clipBlocked = it->second;
						foundClip = true;
					}
				}
				if (!foundClip)
				{
					NavDirType dir;
					if (FindDirectionTo(fromArea, area, dir))
					{
						Vector center;
						fromArea->ComputePortal(area, dir, &center, &cachedHalfWidth);
						havePortal = true;
						const Vector segFrom = isStartStep
							? Vector(m_from.x, m_from.y, fromArea->GetZ(m_from))
							: fromArea->GetCenter();
						clipBlocked =
							ClipsBlockSegment(m_clips, segFrom, center, m_width) ||
							ClipsBlockSegment(m_clips, center, area->GetCenter(), m_width);
					}
					if (!isStartStep && m_clipEdgeCache != nullptr)
						(*m_clipEdgeCache)[edgeKey] = clipBlocked;
				}
				if (clipBlocked)
					return -1.0f;
			}
		}
		const bool areaNarrow = AreaVehicleNarrowCached(area, m_narrowBucketWidth, *m_narrowCache);
		// TODO 45: Strict primary pass hard-blocks narrow infantry ramps / prop-choked gaps and
		// steep > 33 deg walls; BuildVehiclePath() falls back to soft costs only if no wide route exists.
		if (m_strictNarrow)
		{
			EmpiresContextSteer::VehicleNavStepCheck step;
			step.areaNarrow = areaNarrow;
			step.fromAreaNarrow = AreaVehicleNarrowCached(fromArea, m_narrowBucketWidth, *m_narrowCache);
			step.distToStart2D = (area->GetCenter() - m_from).Length2D();
			step.distToGoal2D = (area->GetCenter() - m_to).Length2D();
			step.climbInclineTan = climbIncline;
			if (EmpiresContextSteer::ShouldHardBlockVehicleStep(step))
			{
				m_sawStrictNarrowBlock = true;
				if (m_strictBlockedTargets != nullptr && !area->IsMarked())
				{
					if (m_strictBlockedTargets->size() < kMaxStrictBlockedTrack)
						m_strictBlockedTargets->push_back(area);
					else
						m_strictBlockedOverflow = true;
				}
				return -1.0f;
			}
		}
		const float dist = length > 0.0f ? length : (area->GetCenter() - fromArea->GetCenter()).Length();
		float cost = dist + fromArea->GetCostSoFar();
		if (m_slopeCost > 0.0f && climbing)
		{
			if (climbIncline > 0.577f) // > 30 deg
				cost += dist * 20.0f * m_slopeCost;
			else if (climbIncline > 0.364f) // > 20 deg
				cost += dist * 6.0f * m_slopeCost;
		}
		// ComputePortal is needed only for narrow-portal penalty when either area is narrower than m_width.
		if ((std::min)(fromArea->GetSizeX(), fromArea->GetSizeY()) < m_width ||
			(std::min)(area->GetSizeX(), area->GetSizeY()) < m_width)
		{
			if (!havePortal)
			{
				NavDirType dir;
				if (FindDirectionTo(fromArea, area, dir))
				{
					Vector center;
					fromArea->ComputePortal(area, dir, &center, &cachedHalfWidth);
					havePortal = true;
				}
			}
			if (havePortal && 2.0f * cachedHalfWidth < m_width)
				cost += dist * 4.0f;
		}
		// Small areas mean clutter (generated meshes cut around props and walls).
		if ((std::min)(area->GetSizeX(), area->GetSizeY()) < m_width * 0.6f)
			cost += dist * 1.5f;
		// No room for the vehicle: strongly prefer the way around (kept open, it may be the only one).
		if (areaNarrow)
			cost += dist * 8.0f + m_narrowCost;
		// TODO 48 (Stage 1) + Wave 4 (TODO 77): Static clearance distance-field + geometric
		// terrain-highway cost (all-direction camber, roughness, wide corridor centering) +
		// admissible BSP road-overlay tie-breaker.
		if (static_cast<std::size_t>(areaId) < s_areaVehicleClearanceVec.size())
		{
			const float clearance = s_areaVehicleClearanceVec[areaId];
			const float dStart2D = (area->GetCenter() - m_from).Length2D();
			const float dGoal2D = (area->GetCenter() - m_to).Length2D();
			const float clearPen = RCBotNavPerf::VehicleClearancePenaltyFactor(
				clearance, m_width, dStart2D, dGoal2D);
			if (clearPen > 0.0f)
				cost += dist * clearPen;
			if (m_highwayCostEnabled || (s_mapHasRoadOverlayNetwork && m_roadOverlayBonus > 0.0f))
			{
				const float taper = EmpiresVehicleHighway::ComputeHighwayEndpointTaper(dStart2D, dGoal2D);
				if (taper > 0.0f)
				{
					float hwPen = 0.0f;
					if (m_highwayCostEnabled && static_cast<std::size_t>(areaId) < s_areaTerrainHighwayBaseVec.size())
						hwPen += s_areaTerrainHighwayBaseVec[areaId];
					if (s_mapHasRoadOverlayNetwork && m_roadOverlayBonus > 0.0f)
					{
						const bool onRoad = static_cast<std::size_t>(areaId) < s_areaOnRoadOverlayVec.size() &&
							s_areaOnRoadOverlayVec[areaId] != 0u;
						if (!(onRoad && clearance >= 110.0f && AreaInclineTan(area) <= 0.30f))
							hwPen += (std::min)(0.40f, m_roadOverlayBonus);
					}
					if (hwPen > 0.0f)
						cost += dist * (hwPen * taper);
				}
			}
		}
		if (waterDepth > 0.0f)
			cost += dist * (waterDepth > m_maxWaterDepth ? 4.0f : 0.5f);
		if (m_useFlatHot)
		{
			if (static_cast<std::size_t>(areaId) < s_vehHotGen.size() &&
				s_vehHotGen[areaId] == s_vehHotEpoch)
				cost += dist * s_vehHotVal[areaId];
		}
		else if (s_vehicleHotCost != nullptr)
		{
			const auto hot = s_vehicleHotCost->find(areaId);
			if (hot != s_vehicleHotCost->end())
				cost += dist * hot->second;
		}
		return cost;
	}

private:
	static constexpr float kVehicleMaxStep = 30.0f;
	static constexpr float kVehicleMaxDrop = 160.0f;
	float m_width;
	float m_maxWaterDepth;
	float m_requiredHeight = 0.0f;
	const std::vector<BuildingBox>& m_clips;
	const std::unordered_set<unsigned>* m_occupied;
	const CNavArea* m_startArea;
	const std::unordered_set<unsigned>* m_blockedStartExits;
	bool m_strictNarrow;
	bool m_useFlatOccupied = false;
	bool m_useFlatHot = false;
	Vector m_from;
	Vector m_to;
	float m_now = 0.0f;
	float m_slopeCost = 0.0f;
	float m_narrowCost = 0.0f;
	bool m_highwayCostEnabled = true;
	float m_roadOverlayBonus = 0.0f;
	bool m_hasBlocked = false;
	bool m_hasTimed = false;
	bool m_hasVehBlocked = false;
	bool m_hasClips = false;
	std::unordered_map<std::uint64_t, bool>* m_clipEdgeCache = nullptr;
	bool m_hasClipsUnion = false;
	Vector m_clipsUnionMin = Vector(0, 0, 0);
	Vector m_clipsUnionMax = Vector(0, 0, 0);
	std::vector<CNavArea*>* m_strictBlockedTargets = nullptr;
	const std::vector<std::uint8_t>* m_areaNearClip = nullptr;
	float m_narrowBucketWidth = 100.0f;
	std::vector<signed char>* m_narrowCache = nullptr;
	mutable bool m_sawStrictNarrowBlock = false;
	mutable bool m_strictBlockedOverflow = false;
	mutable bool m_sawTimedBlock = false;
};

// Areas the vehicle cannot use because of a building (real collision model, the box only filters):
// (1) a standing player hull does not fit at the centre, (2) farther than kKeepOutNearEnds from the start and
// goal, a hull of the vehicle's half width does not fit. The mesh predates the buildings (Palmbay NF, 20.11.:
// the route grazed the barracks corner with less than half a vehicle width and the CV stuck at its route point).
// Start and goal area stay usable. Near the goal the second test is skipped (the vehicle has to get close to a
// building site); near the start only when the vehicle itself is already boxed in (tight hull hits a building at
// the start), so a vehicle parked between buildings can leave. Otherwise a gap narrower than the vehicle next to
// the start would stay open (Palmbay NF: CV wedged between armory and radar).
std::unordered_set<unsigned> AreasUnderBuildingsLegacy(const std::vector<BuildingBox>& boxes, const Vector& from,
	const Vector& to, const CNavArea* startArea, unsigned goalId, float vehicleHalf)
{
	constexpr float kKeepOutNearEnds = 400.0f;
	std::unordered_set<unsigned> occupied;
	if (boxes.empty())
		return occupied;
	const float tightHalf = (std::max)(16.0f, vehicleHalf);
	const unsigned startId = startArea->GetID();
	bool startBoxedIn = false;
	{
		const Vector probe(from.x, from.y, startArea->GetCenter().z + 12.0f);
		g_detourHalf = tightHalf;
		for (const BuildingBox& box : boxes)
			if (InPaddedBox(probe, box, tightHalf) && !HullClearOfBuilding(probe, probe, box))
			{
				startBoxedIn = true;
				break;
			}
		g_detourHalf = 16.0f;
	}
	FOR_EACH_VEC(TheNavAreas, i)
	{
		CNavArea* area = TheNavAreas[i];
		if (area == nullptr || area->GetID() == startId || area->GetID() == goalId)
			continue;
		const Vector center = area->GetCenter();
		const bool nearEnd = (startBoxedIn && (center - from).Length2D() < kKeepOutNearEnds) ||
			(center - to).Length2D() < kKeepOutNearEnds;
		for (const BuildingBox& box : boxes)
		{
			if (!InPaddedBox(center, box, tightHalf) || center.z + 12.0f + 72.0f < box.mins.z || center.z + 12.0f > box.maxs.z)
				continue;
			const Vector probe(center.x, center.y, center.z + 12.0f);
			g_detourHalf = 16.0f;
			bool blockedHere = !HullClearOfBuilding(probe, probe, box);
			if (!blockedHere && !nearEnd)
			{
				g_detourHalf = tightHalf;
				blockedHere = !HullClearOfBuilding(probe, probe, box);
			}
			g_detourHalf = 16.0f;
			if (blockedHere)
			{
				occupied.insert(area->GetID());
				break;
			}
		}
	}
	return occupied;
}

// TODO 17 (CPU spikes): the legacy scan traced every nav area against every building on each vehicle route
// plan (Canyon 22-bot playtest 20261129-160813: 351 plans >= 15 ms, max 33 ms). Which areas a building blocks
// depends only on the building's bounds and the vehicle half width, not on start or goal, so it is cached per
// building: areas blocked for the 16-unit hull and, separately, areas blocked only for the vehicle hull (the
// legacy scan skips the latter within 400 units of the route ends). Map change or a new mesh clears the cache.
namespace
{
	struct OccupiedBoxKey
	{
		const void* handle;
		int b[6];
		int half;
		bool operator<(const OccupiedBoxKey& o) const
		{
			if (handle != o.handle)
				return handle < o.handle;
			for (int k = 0; k < 6; ++k)
				if (b[k] != o.b[k])
					return b[k] < o.b[k];
			return half < o.half;
		}
	};
	constexpr float kGapBand = 150.0f;
	std::map<OccupiedBoxKey, EmpiresPerf::ObstacleAreaEntry> s_occupiedCache;
	EmpiresPerf::IncrementalObstacleCache s_incrementalObstacleCache;
	EmpiresPerf::OccupiedEpochCache s_occupiedEpochCache;
	std::string s_occupiedCacheMap;
	int s_occupiedCacheAreas = -1;

	// Wave 5: 2D spatial grid over TheNavAreas (cell size 256 HU) built once per map load so
	// OccupiedAreasForBox only checks overlapping cells instead of all ~11,000 nav areas.
	constexpr float kNavGridCell = 256.0f;
	std::unordered_map<std::int64_t, std::vector<CNavArea*>> s_navAreaGrid;
	std::string s_navAreaGridMap;
	int s_navAreaGridCount = -1;

	std::int64_t NavGridKey(const int cx, const int cy)
	{
		return static_cast<std::int64_t>(
			(static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) |
			static_cast<std::uint64_t>(static_cast<std::uint32_t>(cy)));
	}

	void EnsureNavAreaGrid()
	{
		SyncNavCachesToMeshRevision();
		const char* map = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : "";
		if (s_navAreaGridCount == TheNavAreas.Count() && s_navAreaGridMap == map)
			return;
		s_navAreaGrid.clear();
		s_navAreaGridMap = map != nullptr ? map : "";
		s_navAreaGridCount = TheNavAreas.Count();
		FOR_EACH_VEC(TheNavAreas, i)
		{
			CNavArea* area = TheNavAreas[i];
			if (area == nullptr)
				continue;
			const Vector c = area->GetCenter();
			const int cx = static_cast<int>(std::floor(c.x / kNavGridCell));
			const int cy = static_cast<int>(std::floor(c.y / kNavGridCell));
			s_navAreaGrid[NavGridKey(cx, cy)].push_back(area);
		}
	}

	template <typename Fn>
	void ForEachNavAreaInPaddedBox(const BuildingBox& box, const float pad, Fn&& fn)
	{
		EnsureNavAreaGrid();
		const int minCx = static_cast<int>(std::floor((box.mins.x - pad) / kNavGridCell));
		const int maxCx = static_cast<int>(std::floor((box.maxs.x + pad) / kNavGridCell));
		const int minCy = static_cast<int>(std::floor((box.mins.y - pad) / kNavGridCell));
		const int maxCy = static_cast<int>(std::floor((box.maxs.y + pad) / kNavGridCell));
		for (int cx = minCx; cx <= maxCx; ++cx)
		{
			for (int cy = minCy; cy <= maxCy; ++cy)
			{
				auto it = s_navAreaGrid.find(NavGridKey(cx, cy));
				if (it == s_navAreaGrid.end())
					continue;
				for (CNavArea* area : it->second)
					fn(area);
			}
		}
	}

	const EmpiresPerf::ObstacleAreaEntry& IncrementalOccupiedAreasForBox(const BuildingBox& box, float tightHalf)
	{
		const EmpiresPerf::ObstacleCacheKey key = EmpiresPerf::ObstacleCacheKey::Make(
			box.entIndex, box.serial,
			box.mins.x, box.mins.y, box.mins.z,
			box.maxs.x, box.maxs.y, box.maxs.z,
			box.solidFlags, tightHalf);
		return s_incrementalObstacleCache.GetOrCompute(key, [&]() {
			EmpiresPerf::ObstacleAreaEntry entry;
			const float queryPad = tightHalf + kGapBand;
			ForEachNavAreaInPaddedBox(box, queryPad, [&](CNavArea* area) {
				const Vector center = area->GetCenter();
				if (!InPaddedBox(center, box, queryPad) || center.z + 12.0f + 72.0f < box.mins.z ||
					center.z + 12.0f > box.maxs.z)
					return;
				if (!InPaddedBox(center, box, tightHalf))
				{
					entry.nearIds.push_back(area->GetID());
					return;
				}
				const Vector probe(center.x, center.y, center.z + 12.0f);
				g_detourHalf = 16.0f;
				if (!HullClearOfBuilding(probe, probe, box))
					entry.narrow.push_back({ area->GetID(), center.x, center.y, center.z });
				else
				{
					g_detourHalf = tightHalf;
					if (!HullClearOfBuilding(probe, probe, box))
						entry.wide.push_back({ area->GetID(), center.x, center.y, center.z });
					else
						entry.nearIds.push_back(area->GetID());
				}
				g_detourHalf = 16.0f;
			});
			return entry;
		});
	}

	const EmpiresPerf::ObstacleAreaEntry& OccupiedAreasForBox(const BuildingBox& box, float tightHalf)
	{
		OccupiedBoxKey key;
		key.handle = box.handle;
		key.b[0] = static_cast<int>(std::floor(box.mins.x)); key.b[1] = static_cast<int>(std::floor(box.mins.y));
		key.b[2] = static_cast<int>(std::floor(box.mins.z)); key.b[3] = static_cast<int>(std::floor(box.maxs.x));
		key.b[4] = static_cast<int>(std::floor(box.maxs.y)); key.b[5] = static_cast<int>(std::floor(box.maxs.z));
		key.half = static_cast<int>(tightHalf);
		auto found = s_occupiedCache.find(key);
		if (found != s_occupiedCache.end())
			return found->second;
		if (s_occupiedCache.size() > 1024)
			s_occupiedCache.clear(); // moving commander vehicles leave stale keys behind
		EmpiresPerf::ObstacleAreaEntry& entry = s_occupiedCache[key];
		FOR_EACH_VEC(TheNavAreas, i)
		{
			CNavArea* area = TheNavAreas[i];
			if (area == nullptr)
				continue;
			const Vector center = area->GetCenter();
			if (!InPaddedBox(center, box, tightHalf + kGapBand) || center.z + 12.0f + 72.0f < box.mins.z ||
				center.z + 12.0f > box.maxs.z)
				continue;
			if (!InPaddedBox(center, box, tightHalf))
			{
				entry.nearIds.push_back(area->GetID());
				continue;
			}
			const Vector probe(center.x, center.y, center.z + 12.0f);
			g_detourHalf = 16.0f;
			if (!HullClearOfBuilding(probe, probe, box))
				entry.narrow.push_back({ area->GetID(), center.x, center.y, center.z });
			else
			{
				g_detourHalf = tightHalf;
				if (!HullClearOfBuilding(probe, probe, box))
					entry.wide.push_back({ area->GetID(), center.x, center.y, center.z });
				else
					entry.nearIds.push_back(area->GetID());
			}
			g_detourHalf = 16.0f;
		}
		return entry;
	}

	inline bool IsFlatOccupiedArea(const unsigned areaId)
	{
		return static_cast<std::size_t>(areaId) < s_vehOccupiedGen.size() &&
			s_vehOccupiedGen[areaId] == s_vehOccupiedEpoch;
	}

	inline void StampFlatOccupiedArea(const unsigned areaId)
	{
		if (static_cast<std::size_t>(areaId) >= s_vehOccupiedGen.size())
			s_vehOccupiedGen.resize(static_cast<std::size_t>(areaId) + 256u, 0u);
		s_vehOccupiedGen[areaId] = s_vehOccupiedEpoch;
	}
}

// Etappe B3: Epoch-cached AreasUnderBuildings stamped directly into the flat generation
// array (s_vehOccupiedGen/s_vehOccupiedEpoch) and hotCost without per-call hash-set
// allocations, N-box map lookups, or O(B^2) gap union-find while the solid obstacle set
// is unchanged. Mode 0 retains the legacy scan; mode >= 2 verifies 0 divergence vs legacy.
std::size_t StampAreasUnderBuildingsFlat(const edict_t* drivenVehicle, const Vector& from, const Vector& to,
	const CNavArea* startArea, unsigned goalId, float vehicleHalf, float gapCost,
	std::unordered_map<unsigned, float>& hotCost,
	std::uint64_t* outOccupiedSig = nullptr, bool* outStartBoxedIn = nullptr)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::WallWreckDetour);
	SyncNavCachesToMeshRevision();
	if (outOccupiedSig != nullptr)
		*outOccupiedSig = 0;
	if (outStartBoxedIn != nullptr)
		*outStartBoxedIn = false;
	if (++s_vehOccupiedEpoch == 0)
	{
		std::fill(s_vehOccupiedGen.begin(), s_vehOccupiedGen.end(), 0u);
		s_vehOccupiedEpoch = 1;
	}
	const std::vector<BuildingBox> boxes = CollectSolidBuildings(drivenVehicle);
	if (boxes.empty())
		return 0;
	const int mode = rcbot_empires_nav_occupied_cache.GetInt();
	if (mode <= 0)
	{
		if (outOccupiedSig != nullptr)
			*outOccupiedSig = ComputeBuildingBoxesSignature(boxes);
		const std::unordered_set<unsigned> legacy =
			AreasUnderBuildingsLegacy(boxes, from, to, startArea, goalId, vehicleHalf);
		for (unsigned id : legacy)
			StampFlatOccupiedArea(id);
		return legacy.size();
	}
	const char* map = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
	if (map == nullptr || s_occupiedCacheMap != map || s_occupiedCacheAreas != TheNavAreas.Count())
	{
		s_occupiedCache.clear();
		s_incrementalObstacleCache.Clear();
		s_occupiedEpochCache.Clear();
		s_occupiedCacheMap = map != nullptr ? map : "";
		s_occupiedCacheAreas = TheNavAreas.Count();
	}
	constexpr float kKeepOutNearEnds = 400.0f;
	const float tightHalf = (std::max)(16.0f, vehicleHalf);
	const int tightHalfInt = static_cast<int>(tightHalf);
	const bool forVehicle = drivenVehicle != nullptr;
	const bool wantGaps = gapCost > 0.0f && boxes.size() >= 2;
	const bool useIncremental = rcbot_empires_nav_wall_wreck_cache.GetBool();

	std::vector<EmpiresPerf::OccupiedEpochBoxInput> epochBoxes;
	epochBoxes.reserve(boxes.size());
	for (const BuildingBox& box : boxes)
	{
		EmpiresPerf::OccupiedEpochBoxInput in;
		in.key = EmpiresPerf::ObstacleCacheKey::Make(
			box.entIndex, box.serial,
			box.mins.x, box.mins.y, box.mins.z,
			box.maxs.x, box.maxs.y, box.maxs.z,
			box.solidFlags, tightHalf);
		in.minsX = box.mins.x;
		in.minsY = box.mins.y;
		in.maxsX = box.maxs.x;
		in.maxsY = box.maxs.y;
		epochBoxes.push_back(in);
	}

	bool epochHit = false;
	bool incrementalBegun = false;
	const EmpiresPerf::OccupiedEpochEntry& epochEntry = s_occupiedEpochCache.GetOrBuild(
		epochBoxes, tightHalfInt, forVehicle, wantGaps,
		[&](const std::size_t idx) -> const EmpiresPerf::ObstacleAreaEntry& {
			if (useIncremental)
			{
				if (!incrementalBegun)
				{
					s_incrementalObstacleCache.BeginEpoch();
					incrementalBegun = true;
				}
				return IncrementalOccupiedAreasForBox(boxes[idx], tightHalf);
			}
			return OccupiedAreasForBox(boxes[idx], tightHalf);
		},
		&epochHit);
	if (incrementalBegun)
		s_incrementalObstacleCache.PruneStale(64);

	const unsigned startId = startArea->GetID();
	bool startBoxedIn = false;
	{
		const Vector probe(from.x, from.y, startArea->GetCenter().z + 12.0f);
		g_detourHalf = tightHalf;
		for (const BuildingBox& box : boxes)
			if (InPaddedBox(probe, box, tightHalf) && !HullClearOfBuilding(probe, probe, box))
			{
				startBoxedIn = true;
				break;
			}
		g_detourHalf = 16.0f;
	}

	if (outOccupiedSig != nullptr)
		*outOccupiedSig = epochEntry.signatureHash;
	if (outStartBoxedIn != nullptr)
		*outStartBoxedIn = startBoxedIn;

	const std::size_t occupiedCount = EmpiresPerf::StampOccupiedEpochEntry(
		epochEntry, startId, goalId, from.x, from.y, to.x, to.y,
		startBoxedIn, kKeepOutNearEnds, wantGaps,
		[](const unsigned id) { StampFlatOccupiedArea(id); },
		[](const unsigned id) { return IsFlatOccupiedArea(id); },
		[&](const unsigned id) { hotCost[id] += gapCost; });

	if (mode >= 2)
	{
		const std::unordered_set<unsigned> legacy =
			AreasUnderBuildingsLegacy(boxes, from, to, startArea, goalId, vehicleHalf);
		std::size_t missing = 0;
		for (unsigned id : legacy)
			if (!IsFlatOccupiedArea(id))
				++missing;
		const std::size_t matched = legacy.size() - missing;
		const std::size_t extra = occupiedCount >= matched ? (occupiedCount - matched) : 0;
		RCBOT_DIAG("[RCBOT2] vehicle-nav occupied-verify cached=%zu legacy=%zu missing=%zu extra=%zu boxes=%zu epoch_hit=%d epoch_hits=%llu epoch_misses=%llu\n",
			occupiedCount, legacy.size(), missing, extra, boxes.size(), epochHit ? 1 : 0,
			static_cast<unsigned long long>(s_occupiedEpochCache.Hits()),
			static_cast<unsigned long long>(s_occupiedEpochCache.Misses()));
	}
	return occupiedCount;
}

// Exits of the start area whose first route leg (vehicle position to the portal point, as BuildVehiclePath
// places it) runs into a building. A large start area hides the buildings standing on it; the first leg then
// needs a detour around a whole building cluster, which PlanDetour's grid cannot hold (Palmbay NF, 20.11.:
// CV east of armory/radar/repair station, route left the area to the west, nav-detour-fail no-exit, CV wedged).
std::unordered_set<unsigned> StartExitsThroughBuildings(const edict_t* drivenVehicle, const Vector& from,
	CNavArea* startArea, float width)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::WallWreckDetour);
	std::unordered_set<unsigned> blocked;
	const std::vector<BuildingBox> boxes = CollectSolidBuildings(drivenVehicle);
	if (boxes.empty())
		return blocked;
	const float margin = width * 0.5f + 16.0f;
	g_detourHalf = (std::max)(16.0f, width * 0.5f);
	// Etappe B2 (V2): Guard against startOverlaps (a hull already grazing a padded box at 'from'
	// must not false-block all 8 exits of startArea) and sample multiple shifted lanes across
	// each portal so a single tree/turret/corner on the clamped direct line does not discard a
	// clear parallel lane on the same portal.
	const float startPlaneZ = startArea->GetZ(from) + kDetourFloorClearance;
	const Vector fromAtStartZ(from.x, from.y, startPlaneZ);
	std::vector<char> startOverlaps(boxes.size(), 0);
	for (std::size_t bi = 0; bi < boxes.size(); ++bi)
	{
		if (RCBotNavStuckBlock::HullSharesBoxHeight(startPlaneZ, boxes[bi].mins.z, boxes[bi].maxs.z) &&
			InPaddedBox(from, boxes[bi], g_detourHalf + 8.0f) &&
			!HullClearOfBuilding(fromAtStartZ, fromAtStartZ, boxes[bi]))
		{
			startOverlaps[bi] = 1;
		}
	}
	for (int dir = 0; dir < NUM_DIRECTIONS; ++dir)
		for (int k = 0; k < startArea->GetAdjacentCount(static_cast<NavDirType>(dir)); ++k)
		{
			CNavArea* next = startArea->GetAdjacentArea(static_cast<NavDirType>(dir), k);
			if (next == nullptr)
				continue;
			Vector center;
			float halfWidth = 0.0f;
			startArea->ComputePortal(next, static_cast<NavDirType>(dir), &center, &halfWidth);
			const float room = (std::max)(0.0f, halfWidth - margin);
			const float clampedOffset = (dir == NORTH || dir == SOUTH)
				? (std::max)(-room, (std::min)(room, from.x - center.x))
				: (std::max)(-room, (std::min)(room, from.y - center.y));
			float laneOffsets[7];
			const std::size_t laneCount =
				EmpiresVehicleCorridor::BuildPortalLaneOffsets(clampedOffset, room, laneOffsets);
			bool anyClearLane = false;
			for (std::size_t li = 0; li < laneCount; ++li)
			{
				Vector point = center;
				if (dir == NORTH || dir == SOUTH)
					point.x = center.x + laneOffsets[li];
				else
					point.y = center.y + laneOffsets[li];
				const float planeZ = startArea->GetZ(point) + kDetourFloorClearance;
				bool laneBlocked = false;
				for (std::size_t bi = 0; bi < boxes.size(); ++bi)
				{
					if (startOverlaps[bi] != 0)
						continue;
					const BuildingBox& box = boxes[bi];
					if (!RCBotNavStuckBlock::HullSharesBoxHeight(planeZ, box.mins.z, box.maxs.z) ||
						!SegmentHitsBox(from, point, box, g_detourHalf))
						continue;
					if (!HullClearOfBuilding(Vector(from.x, from.y, planeZ), Vector(point.x, point.y, planeZ), box))
					{
						laneBlocked = true;
						break;
					}
				}
				if (!laneBlocked)
				{
					anyClearLane = true;
					break;
				}
			}
			if (!anyClearLane)
				blocked.insert(next->GetID());
		}
	g_detourHalf = 16.0f;
	return blocked;
}

// Solid static props (trees, rocks, boulders, crates, barriers, pipes, poles) are no entities and the
// mesh often leaves only a small hole or none at all. Positions come from the map's game lump 'prps'
// (read once per map, TODO 45: all solid>=2 props near the navmesh verified by live collision probe at
// vehicle height instead of the old 3-word palm/trees/polecluster whitelist).
const std::vector<StaticObstacle>& StaticPropObstacles()
{
	static std::vector<StaticObstacle> props;
	static std::string loadedMap;
	static bool scannedDynamicProps = false;
	if (gpGlobals == nullptr || engine == nullptr)
		return props;
	const char* map = STRING(gpGlobals->mapname);
	if (map == nullptr)
		return props;
	const bool mapChanged = loadedMap != map;
	if (!mapChanged && scannedDynamicProps)
		return props;
	if (mapChanged)
	{
		loadedMap = map;
		scannedDynamicProps = false;
		props.clear();
		char gameDir[512] = {};
		engine->GetGameDir(gameDir, sizeof(gameDir));
		const std::string pathName = std::string(gameDir) + "/maps/" + map + ".bsp";
		FILE* file = std::fopen(pathName.c_str(), "rb");
		if (file != nullptr)
		{
			const auto readAt = [&](long offset, void* out, std::size_t size)
			{
				return std::fseek(file, offset, SEEK_SET) == 0 && std::fread(out, 1, size, file) == size;
			};
			struct RawProp { Vector pos; float floorZ; bool isThinTree; };
			std::vector<RawProp> rawProps;
			struct Lump { int32_t offset, length, version, ident; };
			Lump gameLump{};
			if (readAt(8 + 16 * 35, &gameLump, sizeof(gameLump)) && gameLump.length > 4)
			{
				int32_t count = 0;
				readAt(gameLump.offset, &count, 4);
				struct Entry { char id[4]; uint16_t flags, version; int32_t offset, length; };
				for (int32_t i = 0; i < count && i < 64; ++i)
				{
					Entry entry{};
					if (!readAt(gameLump.offset + 4 + 16 * i, &entry, sizeof(entry)) ||
						std::memcmp(entry.id, "prps", 4) != 0 || (entry.flags & 1) != 0 || entry.length <= 12)
						continue;
					std::vector<char> data(static_cast<std::size_t>(entry.length));
					if (!readAt(entry.offset, data.data(), data.size()))
						break;
					std::size_t p = 0;
					const auto readInt = [&](int32_t& value)
					{
						if (p + 4 > data.size())
							return false;
						std::memcpy(&value, &data[p], 4);
						p += 4;
						return true;
					};
					int32_t dictCount = 0, leafCount = 0, propCount = 0;
					if (!readInt(dictCount) || dictCount < 0 || p + 128u * dictCount > data.size())
						break;
					std::vector<bool> thin(static_cast<std::size_t>(dictCount));
					for (int32_t k = 0; k < dictCount; ++k)
					{
						const std::string model(&data[p + 128u * k], strnlen(&data[p + 128u * k], 128));
						thin[k] = EmpiresVehicleHighway::IsTreeOrFoliagePropModel(model.c_str());
					}
					p += 128u * dictCount;
					if (!readInt(leafCount) || leafCount < 0)
						break;
					p += 2u * leafCount;
					if (!readInt(propCount) || propCount <= 0)
						break;
					const std::size_t stride = (data.size() - p) / static_cast<std::size_t>(propCount);
					if (stride < 32)
						break;
					for (int32_t k = 0; k < propCount; ++k)
					{
						const char* e = &data[p + stride * k];
						float origin[3];
						uint16_t type;
						std::memcpy(origin, e, 12);
						std::memcpy(&type, e + 24, 2);
						const uint8_t solid = static_cast<uint8_t>(e[30]);
						if (solid < 2 || type >= thin.size())
							continue;
						const Vector pos(origin[0], origin[1], origin[2]);
						const bool isTree = thin[type];
						float floorZ = pos.z;
						if (!isTree && TheNavMesh != nullptr)
						{
							// Skip decorative/skybox/roof props far from any playable navmesh area.
							const CNavArea* nearArea = TheNavMesh->GetNearestNavArea(pos, 400.0f, false, false);
							if (nearArea == nullptr)
								continue;
							floorZ = nearArea->GetZ(pos);
							if (std::fabs(floorZ - pos.z) > 220.0f)
								continue;
						}
						rawProps.push_back({pos, floorZ, isTree});
					}
					break;
				}
			}
			std::fclose(file);
			int probed = 0;
			float maxShift = 0.0f;
			struct StaticPropsOnly : public CTraceFilter
			{
				bool ShouldHitEntity(IHandleEntity* handle, int) override
				{
					return staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle);
				}
				TraceType_t GetTraceType() const override { return TRACE_EVERYTHING; }
			} propsOnly;
			for (const RawProp& raw : rawProps)
			{
				if (enginetrace == nullptr)
				{
					if (raw.isThinTree)
						props.push_back({raw.pos, 48.0f, true});
					continue;
				}
				Vector sum(0, 0, 0);
				std::vector<Vector> hits;
				const float baseZ = raw.isThinTree ? raw.pos.z : raw.floorZ;
				const float h0 = raw.isThinTree ? 48.0f : 36.0f;
				const float h1 = raw.isThinTree ? 110.0f : 88.0f;
				for (const float height : {h0, h1})
					for (int k = 0; k < 8; ++k)
					{
						const float angle = k * 0.785398f;
						const Vector dir(std::cos(angle), std::sin(angle), 0.0f);
						const Vector top(raw.pos.x, raw.pos.y, baseZ + height);
						Ray_t ray;
						ray.Init(top + dir * 360.0f, top);
						trace_t hit;
						enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &propsOnly, &hit);
						if (hit.startsolid || hit.fraction >= 1.0f || hit.plane.normal.z >= 0.7f ||
							(hit.endpos - top).Length2D() > 260.0f)
							continue; // nothing, drivable flat surface, or a distant neighbouring prop
						hits.push_back(hit.endpos);
						sum += hit.endpos;
					}
				if (hits.size() >= 2)
				{
					Vector centre = sum / static_cast<float>(hits.size());
					centre.z = baseZ;
					float radius = 0.0f;
					for (const Vector& h : hits)
						radius = (std::max)(radius, (h - centre).Length2D());
					maxShift = (std::max)(maxShift, (centre - raw.pos).Length2D());
					const float minR = raw.isThinTree ? 48.0f : 36.0f;
					props.push_back({centre, (std::max)(minR, (std::min)(radius + 16.0f, 220.0f)), raw.isThinTree});
					++probed;
				}
				else if (raw.isThinTree)
				{
					props.push_back({raw.pos, 48.0f, true});
				}
			}
			RCBOT_DIAG("[RCBOT2] vehicle-nav static-props map=%s candidates=%zu solid-obstacles=%zu probed=%d max_shift=%.0f\n",
				map, rawProps.size(), props.size(), probed, maxShift);
		}
	}
	// Etappe B2 (V2): Also probe stationary solid prop_dynamic trunks/pillars near the navmesh
	// (e.g. emp_crossroads east-edge tree_orex.mdl at (4720, -7104) / (4648, -6840), which live
	// in the entity lump rather than 'prps') so ApplyStaticPropDetours, PropChokesVehicleArea,
	// and StaticClutterCounts route cleanly around them without touching AreasUnderBuildings caching.
	if (!scannedDynamicProps && enginetrace != nullptr && gpGlobals->maxEntities > gpGlobals->maxClients + 1 &&
		TheNavMesh != nullptr)
	{
		int dynamicSeen = 0;
		int dynamicAdded = 0;
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
		{
			edict_t* edict = engine->PEntityOfEntIndex(index);
			if (edict == nullptr || edict->IsFree())
				continue;
			const char* cls = edict->GetClassName();
			if (cls == nullptr || std::strcmp(cls, "prop_dynamic") != 0)
				continue;
			++dynamicSeen;
			if (IsSolidMovableGateForVehicle(edict, cls))
				continue;
			ICollideable* col = edict->GetCollideable();
			IServerEntity* se = edict->GetIServerEntity();
			if (col == nullptr || se == nullptr || col->GetSolid() == SOLID_NONE ||
				(col->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
				continue;
			Vector mins, maxs;
			col->WorldSpaceSurroundingBounds(&mins, &maxs);
			const float spanX = maxs.x - mins.x;
			const float spanY = maxs.y - mins.y;
			const char* model = STRING(se->GetModelName());
			const bool isTreeProp = EmpiresVehicleHighway::IsTreeOrFoliagePropModel(model);
			const bool isFoliageOrPole = isTreeProp || (model != nullptr &&
				(std::strstr(model, "pole") != nullptr ||
				 std::strstr(model, "rock") != nullptr || std::strstr(model, "pillar") != nullptr));
			if (!isFoliageOrPole && (spanX > 360.0f || spanY > 360.0f))
				continue;
			const Vector origin = col->GetCollisionOrigin();
			const CNavArea* nearArea = TheNavMesh->GetNearestNavArea(origin, 400.0f, false, false);
			if (nearArea == nullptr)
				continue;
			const float floorZ = nearArea->GetZ(origin);
			if (std::fabs(floorZ - origin.z) > 220.0f)
				continue;
			Vector sum(0, 0, 0);
			std::vector<Vector> hits;
			const float baseZ = isFoliageOrPole ? origin.z : floorZ;
			const float h0 = isFoliageOrPole ? 48.0f : 36.0f;
			const float h1 = isFoliageOrPole ? 110.0f : 88.0f;
			for (const float height : {h0, h1})
				for (int k = 0; k < 8; ++k)
				{
					const float angle = k * 0.785398f;
					const Vector dir(std::cos(angle), std::sin(angle), 0.0f);
					const Vector top(origin.x, origin.y, baseZ + height);
					Ray_t ray;
					ray.Init(top + dir * 280.0f, top);
					trace_t hit;
					enginetrace->ClipRayToEntity(ray, MASK_PLAYERSOLID, se, &hit);
					if (hit.startsolid || hit.fraction >= 1.0f || hit.plane.normal.z >= 0.7f ||
						(hit.endpos - top).Length2D() > 220.0f)
						continue;
					hits.push_back(hit.endpos);
					sum += hit.endpos;
				}
			Vector centre = origin;
			float radius = 48.0f;
			if (hits.size() >= 2)
			{
				centre = sum / static_cast<float>(hits.size());
				centre.z = baseZ;
				float r = 0.0f;
				for (const Vector& h : hits)
					r = (std::max)(r, (h - centre).Length2D());
				const float minR = isFoliageOrPole ? 48.0f : 36.0f;
				radius = (std::max)(minR, (std::min)(r + 16.0f, 180.0f));
			}
			else if (!isFoliageOrPole)
			{
				continue;
			}
			bool dup = false;
			for (const StaticObstacle& existing : props)
				if ((existing.pos - centre).Length2D() < 32.0f && std::fabs(existing.pos.z - centre.z) < 120.0f)
				{
					dup = true;
					break;
				}
			if (!dup)
			{
				props.push_back({centre, radius, isTreeProp});
				++dynamicAdded;
			}
		}
		if (dynamicSeen > 0 || gpGlobals->curtime > 1.0f)
		{
			scannedDynamicProps = true;
			if (dynamicAdded > 0)
				RCBOT_DIAG("[RCBOT2] vehicle-nav dynamic-props map=%s seen=%d added=%d total=%zu\n",
					map, dynamicSeen, dynamicAdded, props.size());
		}
	}
	return props;
}

static bool IsSpotClearOfStaticProps2D(const float x, const float y, const float z, const float extraClearHU)
{
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (props.empty())
		return true;
	static std::unordered_map<long long, std::vector<const StaticObstacle*>> s_propGrid;
	static const StaticObstacle* s_propData = nullptr;
	static std::size_t s_propSize = 0;
	constexpr float kCell = 512.0f;
	auto cellKey = [](int cx, int cy) { return (static_cast<long long>(cx) << 32) ^ static_cast<unsigned>(cy); };
	if (s_propData != props.data() || s_propSize != props.size())
	{
		s_propGrid.clear();
		s_propData = props.data();
		s_propSize = props.size();
		for (const StaticObstacle& p : props)
			s_propGrid[cellKey(static_cast<int>(std::floor(p.pos.x / kCell)),
				static_cast<int>(std::floor(p.pos.y / kCell)))].push_back(&p);
	}
	const int cx = static_cast<int>(std::floor(x / kCell));
	const int cy = static_cast<int>(std::floor(y / kCell));
	for (int dx = -1; dx <= 1; ++dx)
		for (int dy = -1; dy <= 1; ++dy)
		{
			const auto it = s_propGrid.find(cellKey(cx + dx, cy + dy));
			if (it == s_propGrid.end())
				continue;
			for (const StaticObstacle* p : it->second)
			{
				if (std::fabs(p->pos.z - z) < 200.0f &&
					std::hypot(p->pos.x - x, p->pos.y - y) < p->radius + extraClearHU)
				{
					return false;
				}
			}
		}
	return true;
}

// TODO 28 hot zones: static props (trees, rocks) around each nav area centre within the vehicle half width +
// 100 units, cached per map and 10-HU half-width bucket so alternating chassis never thrash the map.
const std::unordered_map<unsigned, int>& StaticClutterCounts(float vehicleHalf)
{
	static std::unordered_map<int, std::unordered_map<unsigned, int>> byBucket;
	static std::string countedMap;
	static int countedAreas = -1;
	static std::size_t countedProps = 0;
	static const std::unordered_map<unsigned, int> kEmpty;
	const char* map = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : nullptr;
	if (map == nullptr)
		return kEmpty;
	const std::vector<StaticObstacle>& curProps = StaticPropObstacles();
	if (countedMap != map || countedAreas != TheNavAreas.Count() || countedProps != curProps.size())
	{
		byBucket.clear();
		countedMap = map;
		countedAreas = TheNavAreas.Count();
		countedProps = curProps.size();
	}
	const int bucket = RCBotNavPerf::StaticClutterHalfBucket(vehicleHalf);
	auto existing = byBucket.find(bucket);
	if (existing != byBucket.end())
		return existing->second;
	std::unordered_map<unsigned, int>& counts = byBucket[bucket];
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (props.empty())
		return counts;
	constexpr float kCell = 512.0f;
	std::unordered_map<long long, std::vector<const StaticObstacle*>> grid;
	auto cellKey = [](int cx, int cy) { return (static_cast<long long>(cx) << 32) ^ static_cast<unsigned>(cy); };
	for (const StaticObstacle& prop : props)
		grid[cellKey(static_cast<int>(std::floor(prop.pos.x / kCell)), static_cast<int>(std::floor(prop.pos.y / kCell)))].push_back(&prop);
	const float bucketHalf = static_cast<float>(bucket) * 10.0f;
	const float reach = bucketHalf + 100.0f;
	FOR_EACH_VEC(TheNavAreas, a)
	{
		CNavArea* area = TheNavAreas[a];
		if (area == nullptr)
			continue;
		const Vector c = area->GetCenter();
		const int cx = static_cast<int>(std::floor(c.x / kCell)), cy = static_cast<int>(std::floor(c.y / kCell));
		int n = 0;
		for (int dx = -1; dx <= 1; ++dx)
			for (int dy = -1; dy <= 1; ++dy)
			{
				const auto it = grid.find(cellKey(cx + dx, cy + dy));
				if (it == grid.end())
					continue;
				for (const StaticObstacle* prop : it->second)
					if (std::fabs(prop->pos.z - c.z) < 250.0f && (prop->pos - c).Length2D() < reach + prop->radius)
						++n;
			}
		if (n > 0)
			counts.emplace(area->GetID(), n);
	}
	RCBOT_DIAG("[RCBOT2] vehicle-nav clutter-map map=%s half=%.0f areas=%zu props=%zu buckets=%zu\n",
		map, bucketHalf, counts.size(), props.size(), byBucket.size());
	return counts;
}

// Moves route segments that pass within half a vehicle width of a thin static prop to the free side.
int ApplyStaticPropDetours(Path& path, float halfWidth)
{
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (props.empty())
		return 0;
	int inserted = 0;
	int moved = 0;
	// A route point itself beside a trunk (portal centre next to the mesh hole) puts the vehicle onto the prop:
	// Palmbay 20261120-215xxx, point (2825 1425) 111 from palm (2816 1536), tanks gave up there in 9 of 10 runs.
	// Push inner points out to the clearance; start and goal stay.
	for (std::size_t i = 1; i + 1 < path.points.size(); ++i)
		for (const StaticObstacle& prop : props)
		{
			Vector away = path.points[i] - prop.pos;
			away.z = 0.0f;
			const float dist = away.Length2D();
			const float need = halfWidth + prop.radius + 30.0f;
			if (dist >= need || std::fabs(prop.pos.z - path.points[i].z) > 250.0f)
				continue;
			away = dist > 1.0f ? away / dist : Vector(1, 0, 0);
			path.points[i].x = prop.pos.x + away.x * need;
			path.points[i].y = prop.pos.y + away.y * need;
			++moved;
		}
	for (std::size_t i = 0; i + 1 < path.points.size() && inserted < 12;)
	{
		const Vector a = path.points[i];
		const Vector b = path.points[i + 1];
		Vector seg = b - a;
		seg.z = 0.0f;
		const float len = seg.Length2D();
		if (len < 1.0f)
		{
			++i;
			continue;
		}
		const Vector dir(seg.x / len, seg.y / len, 0.0f);
		const Vector side(-dir.y, dir.x, 0.0f);
		const StaticObstacle* worst = nullptr;
		float worstLateral = 0.0f;
		float worstAlong = 0.0f;
		for (const StaticObstacle& prop : props)
		{
			const float along = (prop.pos.x - a.x) * dir.x + (prop.pos.y - a.y) * dir.y;
			const float lateral = (prop.pos.x - a.x) * side.x + (prop.pos.y - a.y) * side.y;
			if (along < 0.0f || along > len || std::fabs(lateral) >= halfWidth + prop.radius ||
				std::fabs(prop.pos.z - (a.z + (b.z - a.z) * (along / len))) > 250.0f)
				continue;
			if (worst == nullptr || along < worstAlong)
			{
				worst = &prop;
				worstLateral = lateral;
				worstAlong = along;
			}
		}
		if (worst == nullptr)
		{
			++i;
			continue;
		}
		// Pass on the side the route already leans to; clearance = half width + trunk + 60.
		const float need = halfWidth + worst->radius + 60.0f;
		const float sign = worstLateral > 0.0f ? -1.0f : 1.0f;
		Vector waypoint(worst->pos.x + side.x * sign * need, worst->pos.y + side.y * sign * need,
			a.z + (b.z - a.z) * (worstAlong / len));
		path.points.insert(path.points.begin() + i + 1, waypoint);
		++inserted;
		// Segment i->waypoint may still hit another prop; do not skip it.
	}
	return inserted + moved;
}
}

bool VehicleClipBlocks(const Vector& from, const Vector& to, float width)
{
	if (enginetrace == nullptr)
		return false;
	return ClipsBlockSegment(CollectVehicleClips(), from, to, width);
}

bool IsVehicleAreaNarrowAt(const Vector &point, float width)
{
	if (!IsLoaded())
		return false;
	const CNavArea* area = TheNavMesh->GetNavArea(point + Vector(0.0f, 0.0f, 32.0f), 160.0f);
	if (area == nullptr)
		area = TheNavMesh->GetNearestNavArea(point, 200.0f, false, false);
	return area == nullptr || AreaVehicleNarrow(area, width);
}

PathResult BuildVehiclePath(const Vector &from, const Vector &to, Path &path, float width, bool allowPartial,
	float maxWaterDepth, const edict_t* drivenVehicle, float maxClimbDeg, float requiredHeight)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::NavAStar);
	const auto heavyStart = std::chrono::steady_clock::now();
	struct HeavyGuard
	{
		std::chrono::steady_clock::time_point t0;
		~HeavyGuard()
		{
			EmpiresHeavyBudgetConsume(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - t0).count());
		}
	} heavyGuard{ heavyStart };
	struct ClimbScope
	{
		explicit ClimbScope(float deg) { s_vehicleMaxClimbTan = deg > 0.0f ? std::tan(deg * 3.14159265f / 180.0f) : 0.0f; }
		~ClimbScope() { s_vehicleMaxClimbTan = 0.0f; }
	} climbScope(maxClimbDeg);
	path.clear();
	if (!IsLoaded())
		return PathResult::NAVMESH_NOT_LOADED;
	CNavArea *startArea = TheNavMesh->GetNearestNavArea(from);
	if (startArea == nullptr)
		startArea = TheNavMesh->GetNearestNavArea(from, 10000.0f, false, false);
	if (startArea == nullptr)
		return PathResult::START_AREA_NOT_FOUND;
	path.startAreaId = static_cast<int>(startArea->GetID());
	CNavArea *goalArea = TheNavMesh->GetNearestNavArea(to);
	if (goalArea == nullptr)
		goalArea = TheNavMesh->GetNearestNavArea(to, 10000.0f, false, false);
	if (goalArea == nullptr)
		return PathResult::GOAL_AREA_NOT_FOUND;
	path.goalAreaId = static_cast<int>(goalArea->GetID());

	EnsureNavComponents();
	EnsureVehicleClearanceField();
	const int startDenseIdx = DenseIndexOf(startArea);
	const int goalDenseIdx = DenseIndexOf(goalArea);
	const int startVehScc = (startDenseIdx >= 0 &&
		static_cast<std::size_t>(startDenseIdx) < s_vehicleDirectedReach.sccOf.size())
		? s_vehicleDirectedReach.sccOf[startDenseIdx] : -1;
	bool staticTopologicallyUnreachable =
		startArea != goalArea &&
		s_vehicleDirectedReach.IsDefinitelyUnreachable(startDenseIdx, goalDenseIdx);
	if (staticTopologicallyUnreachable && !allowPartial)
		return PathResult::NO_PATH;

	const std::vector<BuildingBox> clips = CollectVehicleClips();
	const std::vector<BuildingBox> thinBarriers = CollectThinVehicleBarriers(drivenVehicle);
	std::vector<BuildingBox> edgeBarriers;
	edgeBarriers.reserve(clips.size() + thinBarriers.size());
	edgeBarriers.insert(edgeBarriers.end(), clips.begin(), clips.end());
	edgeBarriers.insert(edgeBarriers.end(), thinBarriers.begin(), thinBarriers.end());
	const std::uint64_t clipsEpochSig = ComputeBuildingBoxesSignature(edgeBarriers);
	Vector clipsUnionMin(1.0e9f, 1.0e9f, 1.0e9f);
	Vector clipsUnionMax(-1.0e9f, -1.0e9f, -1.0e9f);
	for (const BuildingBox& c : edgeBarriers)
	{
		clipsUnionMin.x = (std::min)(clipsUnionMin.x, c.mins.x);
		clipsUnionMin.y = (std::min)(clipsUnionMin.y, c.mins.y);
		clipsUnionMin.z = (std::min)(clipsUnionMin.z, c.mins.z);
		clipsUnionMax.x = (std::max)(clipsUnionMax.x, c.maxs.x);
		clipsUnionMax.y = (std::max)(clipsUnionMax.y, c.maxs.y);
		clipsUnionMax.z = (std::max)(clipsUnionMax.z, c.maxs.z);
	}
	const bool haveClipsUnion = !edgeBarriers.empty();

	CNavArea *closestArea = nullptr;
	const auto occupiedStarted = std::chrono::steady_clock::now();
	// TODO 28 hot zones (user 29.11.): passable but poor places for a vehicle cost extra, never block.
	std::unordered_map<unsigned, float> hotCost;
	const float gapCost = drivenVehicle != nullptr ? rcbot_empires_vehicle_gap_cost.GetFloat() : 0.0f;
	std::uint64_t occupiedEpochSig = 0;
	bool startBoxedIn = false;
	const std::size_t occupiedCount = StampAreasUnderBuildingsFlat(drivenVehicle, from, to, startArea,
		goalArea->GetID(), width * 0.5f, gapCost, hotCost, &occupiedEpochSig, &startBoxedIn);

	// P0-b: Epoch-coupled O(1) negative/unreachable cache lookup BEFORE hotCost scans,
	// StartExitsThroughBuildings, and multi-pass A*. 100% faithful: invalidates immediately on
	// any change in occupiedEpochSig (buildings/walls/gates/CVs), clipsEpochSig (func_vehicleclip),
	// or blockGen (learned/timed/vehicle edge blocks).
	const float nowCur = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const float negCacheCfg = UnreachableSeconds();
	const char* mapNameNow = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : "";
	if (negCacheCfg > 0.0f && gpGlobals != nullptr &&
		(s_vehicleUnreachableMap != (mapNameNow != nullptr ? mapNameNow : "") ||
		 s_vehicleUnreachableAreas != TheNavAreas.Count()))
	{
		s_vehicleUnreachableCache.Clear();
		s_vehicleStrictBypassCache.Clear();
		s_vehiclePartialTargetCache.Clear();
		s_vehicleUnreachableMap = mapNameNow != nullptr ? mapNameNow : "";
		s_vehicleUnreachableAreas = TheNavAreas.Count();
	}
	EmpiresPerf::VehicleUnreachableKey negKey;
	negKey.startArea = startArea->GetID();
	negKey.goalArea = goalArea->GetID();
	negKey.widthBucket = EmpiresPerf::QuantizeVehicleWidthBucket(width);
	negKey.heightBucket = EmpiresVehicleClearance::QuantizeHeightBucket(requiredHeight);
	negKey.waterDepthBucket = EmpiresPerf::QuantizeVehicleWaterBucket(maxWaterDepth);
	negKey.maxClimbBucket = EmpiresPerf::QuantizeVehicleClimbBucket(maxClimbDeg);
	negKey.flags = EmpiresPerf::VehicleUnreachableKey::PackFlags(allowPartial, startBoxedIn, drivenVehicle != nullptr);
	negKey.occupiedEpoch = occupiedEpochSig;
	negKey.clipsEpoch = clipsEpochSig;
	negKey.blockGen = s_blockGeneration ^ (s_vehicleBlockGen * 2654435761u);
	if (negCacheCfg > 0.0f && startArea != goalArea)
	{
		int cachedFail = 0;
		if (s_vehicleUnreachableCache.Lookup(negKey, nowCur, from.x, from.y, to.x, to.y, &cachedFail))
		{
			return static_cast<PathResult>(cachedFail);
		}
	}
	const auto rememberNegResult = [&](const PathResult res, const bool sawTimed) {
		if (negCacheCfg <= 0.0f || startArea == goalArea)
			return;
		const float ttl = sawTimed ? (std::min)(2.0f, negCacheCfg) : (std::max)(negCacheCfg, 8.0f);
		s_vehicleUnreachableCache.Remember(negKey, static_cast<int>(res), nowCur, ttl, from.x, from.y, to.x, to.y);
	};
	const float clutterCost = drivenVehicle != nullptr ? rcbot_empires_vehicle_clutter_cost.GetFloat() : 0.0f;
	if (clutterCost > 0.0f)
		for (const auto& entry : StaticClutterCounts(width * 0.5f))
			if (entry.second >= 2)
				hotCost[entry.first] += clutterCost * static_cast<float>((std::min)(entry.second - 1, 3));
	// TODO 28c: Vehicle danger zones (destroyed friendly vehicles + known enemy turrets) as soft cost.
	const float dangerCost = drivenVehicle != nullptr ? rcbot_empires_vehicle_danger_cost.GetFloat() : 0.0f;
	if (dangerCost > 0.0f)
	{
		const int vehTeam = CClassInterface::getTeam(const_cast<edict_t*>(drivenVehicle));
		if (vehTeam == 2 || vehTeam == 3)
		{
			for (const auto& entry : TeamVehicleDangerAreas(vehTeam))
				hotCost[entry.first] += entry.second * dangerCost;
		}
	}
	// Etappe B2 (V3): Dynamic choke penalty for quarantined abandoned/wedged vehicles (vehicle A*
	// only — infantry BuildPath never reads hotCost; AreasUnderBuildings epoch caching untouched).
	if (gpGlobals != nullptr)
	{
		const float qNow = gpGlobals->curtime;
		EmpiresRefreshVehicleQuarantineLive(qNow);
		const auto& qReg = EmpiresGetVehicleQuarantineRegistry();
		if (qReg.ActiveCount(qNow) > 0)
		{
			const int excludeIdx = (drivenVehicle != nullptr && engine != nullptr)
				? engine->IndexOfEdict(const_cast<edict_t*>(drivenVehicle)) : -1;
			std::unordered_set<unsigned> visitedQuarantineAreas;
			const auto* qEntries = qReg.Entries();
			for (std::size_t qi = 0; qi < EmpiresVehicleQuarantine::kMaxQuarantinedVehicles; ++qi)
			{
				const auto& qe = qEntries[qi];
				if (EmpiresVehicleQuarantine::IsEntryExpired(qe, qNow) || qe.inFactoryBay ||
					qe.entIndex == excludeIdx)
					continue;
				BuildingBox qBox;
				qBox.mins = Vector(qe.wedgedX - qe.halfWidth, qe.wedgedY - qe.halfWidth, qe.wedgedZ - 64.0f);
				qBox.maxs = Vector(qe.wedgedX + qe.halfWidth, qe.wedgedY + qe.halfWidth, qe.wedgedZ + 128.0f);
				ForEachNavAreaInPaddedBox(qBox, EmpiresVehicleQuarantine::kQuarantinePenaltyRadius + 350.0f,
					[&](CNavArea* area) {
						if (area == nullptr)
							return;
						const unsigned aid = area->GetID();
						if (!visitedQuarantineAreas.insert(aid).second)
							return;
						const Vector c = area->GetCenter();
						const Vector nw = area->GetCorner(NORTH_WEST);
						const Vector se = area->GetCorner(SOUTH_EAST);
						const bool narrow = AreaVehicleNarrow(area, width);
						const float pen = qReg.ComputeAreaHotPenalty(
							c.x, c.y, nw.x, nw.y, se.x, se.y, narrow, excludeIdx, qNow);
						if (pen > 0.0f)
							hotCost[aid] += pen;
					});
			}
		}
	}
	struct HotScope
	{
		explicit HotScope(const std::unordered_map<unsigned, float>* map) { s_vehicleHotCost = map; }
		~HotScope() { s_vehicleHotCost = nullptr; }
	} hotScope(hotCost.empty() ? nullptr : &hotCost);
	const auto occupiedMicros = std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - occupiedStarted).count();
	if (occupiedCount > 0 && drivenVehicle != nullptr)
		RCBOT_DIAG("[RCBOT2] vehicle-nav occupied-areas=%zu us=%lld\n", occupiedCount, static_cast<long long>(occupiedMicros));
	const std::unordered_set<unsigned> blockedStartExits = drivenVehicle != nullptr ?
		StartExitsThroughBuildings(drivenVehicle, from, startArea, width) : std::unordered_set<unsigned>();
	// AP 3: AreasUnderBuildings exempts goalId itself, so a target inside a building (e.g.
	// kind=push at barracks center, or a blocked pad entrance) can be an isolated island whose
	// every incoming neighbor is in 'occupied'. Detect that before running up to 4 full-map A*
	// passes (25-55 ms spikes in Crossroads 24b 20261206-202500).
	bool snappedOutOfOccupied = false;
	Vector astarTarget = to;
	if (startArea != goalArea && occupiedCount > 0)
	{
		const auto areaCanEnterGoal = [&](const CNavArea* pred, const CNavArea* dest)
		{
			if (pred == nullptr || dest == nullptr || IsFlatOccupiedArea(pred->GetID()))
				return false;
			if ((pred->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0)
				return false;
			const float dh = pred->ComputeAdjacentConnectionHeightChange(dest);
			return dh <= 30.0f && dh >= -160.0f;
		};
		bool hasIncomingFree = false;
		for (int d = 0; d < NUM_DIRECTIONS && !hasIncomingFree; ++d)
		{
			const NavConnectVector* adj = goalArea->GetAdjacentAreas(static_cast<NavDirType>(d));
			for (int k = 0; k < adj->Count(); ++k)
				if (areaCanEnterGoal(adj->Element(k).area, goalArea))
				{
					hasIncomingFree = true;
					break;
				}
			if (hasIncomingFree)
				break;
			const NavConnectVector* inc = goalArea->GetIncomingConnections(static_cast<NavDirType>(d));
			for (int k = 0; k < inc->Count(); ++k)
				if (areaCanEnterGoal(inc->Element(k).area, goalArea))
				{
					hasIncomingFree = true;
					break;
				}
		}
		if (!hasIncomingFree)
		{
			if (!allowPartial)
			{
				rememberNegResult(PathResult::NO_PATH, false);
				return PathResult::NO_PATH;
			}
			// BFS outward up to 4 hops through occupied areas (within 650 HU) to find the closest
			// free perimeter area so A* terminates cleanly in 1 fast pass instead of 4 map floods.
			std::vector<std::pair<CNavArea*, int>> q;
			std::unordered_set<unsigned> visited;
			q.push_back({goalArea, 0});
			visited.insert(goalArea->GetID());
			CNavArea* bestPerimeter = nullptr;
			float bestScore = (std::numeric_limits<float>::max)();
			for (std::size_t qi = 0; qi < q.size(); ++qi)
			{
				CNavArea* cur = q[qi].first;
				const int depth = q[qi].second;
				if (depth >= 4)
					continue;
				for (int d = 0; d < NUM_DIRECTIONS; ++d)
				{
					const NavConnectVector* adj = cur->GetAdjacentAreas(static_cast<NavDirType>(d));
					for (int k = 0; k < adj->Count(); ++k)
					{
						CNavArea* nb = adj->Element(k).area;
						if (nb == nullptr || !visited.insert(nb->GetID()).second)
							continue;
						if ((nb->GetCenter() - to).Length2D() > 650.0f)
							continue;
						if (!IsFlatOccupiedArea(nb->GetID()))
						{
							if ((nb->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) == 0)
							{
								Vector nearPt;
								nb->GetClosestPointOnArea(to, &nearPt);
								const float score = (nearPt - to).Length2D() + 0.15f * (nearPt - from).Length2D();
								if (score < bestScore)
								{
									bestScore = score;
									bestPerimeter = nb;
								}
							}
						}
						else
						{
							q.push_back({nb, depth + 1});
						}
					}
				}
			}
			if (bestPerimeter != nullptr)
			{
				Vector nearPt;
				bestPerimeter->GetClosestPointOnArea(to, &nearPt);
				if ((nearPt - to).Length2D() > (from - to).Length2D() - 800.0f)
				{
					rememberNegResult(PathResult::NO_PATH, false);
					return PathResult::NO_PATH;
				}
				goalArea = bestPerimeter;
				astarTarget = nearPt;
				path.goalAreaId = static_cast<int>(goalArea->GetID());
				snappedOutOfOccupied = true;
				const int snappedGoalDense = DenseIndexOf(goalArea);
				staticTopologicallyUnreachable =
					startArea != goalArea &&
					s_vehicleDirectedReach.IsDefinitelyUnreachable(startDenseIdx, snappedGoalDense);
			}
		}
	}

	const auto anyBlockedStartExitUnvisited = [&]() -> bool
	{
		if (blockedStartExits.empty())
			return false;
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			const NavConnectVector* adj = startArea->GetAdjacentAreas(static_cast<NavDirType>(d));
			for (int k = 0; k < adj->Count(); ++k)
			{
				CNavArea* nb = adj->Element(k).area;
				if (nb != nullptr && blockedStartExits.count(nb->GetID()) != 0 && !nb->IsMarked())
					return true;
			}
		}
		return false;
	};

	// Occupied areas are already stamped directly into s_vehOccupiedGen by StampAreasUnderBuildingsFlat().
	const bool useFlatOccupied = occupiedCount > 0;
	const bool useFlatHot = !hotCost.empty();
	if (useFlatHot)
	{
		if (++s_vehHotEpoch == 0)
		{
			std::fill(s_vehHotGen.begin(), s_vehHotGen.end(), 0u);
			s_vehHotEpoch = 1;
		}
		for (const auto& entry : hotCost)
		{
			if (static_cast<std::size_t>(entry.first) >= s_vehHotGen.size())
			{
				const std::size_t newCap = static_cast<std::size_t>(entry.first) + 256u;
				s_vehHotGen.resize(newCap, 0u);
				s_vehHotVal.resize(newCap, 0.0f);
			}
			s_vehHotGen[entry.first] = s_vehHotEpoch;
			s_vehHotVal[entry.first] = entry.second;
		}
	}

	std::unordered_map<std::uint64_t, bool>* clipEdgeCache = nullptr;
	const std::vector<std::uint8_t>* areaNearClip = nullptr;
	if (haveClipsUnion)
	{
		VehicleClipEdgeCache::WidthEntry& clipEntry = s_vehicleClipEdgeCache.ForWidth(
			mapNameNow, TheNavAreas.Count(), clipsEpochSig,
			static_cast<int>(std::lround((std::max)(80.0f, width))));
		if (!clipEntry.areaNearClipBuilt)
		{
			unsigned maxId = 0;
			for (int ai = 0; ai < TheNavAreas.Count(); ++ai)
			{
				CNavArea* a = TheNavAreas[ai];
				if (a != nullptr && a->GetID() > maxId)
					maxId = a->GetID();
			}
			clipEntry.areaNearClip.assign(static_cast<std::size_t>(maxId) + 1u, 0u);
			const float clipPad = width * 0.5f + 24.0f;
			for (const BuildingBox& c : edgeBarriers)
			{
				Extent query;
				query.lo = c.mins - Vector(clipPad, clipPad, 96.0f);
				query.hi = c.maxs + Vector(clipPad, clipPad, 96.0f);
				CUtlVector<CNavArea*> nearAreas;
				TheNavMesh->CollectAreasOverlappingExtent(query, &nearAreas);
				FOR_EACH_VEC(nearAreas, ni)
				{
					CNavArea* a = nearAreas[ni];
					if (a != nullptr && static_cast<std::size_t>(a->GetID()) < clipEntry.areaNearClip.size())
						clipEntry.areaNearClip[a->GetID()] = 1u;
				}
			}
			clipEntry.areaNearClipBuilt = true;
		}
		clipEdgeCache = &clipEntry.edges;
		areaNearClip = &clipEntry.areaNearClip;
	}
	// On very large valley navmeshes (> 25k areas, e.g. emp_mvalley 65k areas), slight Weighted A*
	// (1.35x Euclidean heuristic) focuses the heap along drivable roads instead of Dijkstra-flooding
	// tens of thousands of penalized hillside areas, while preserving 100% completeness.
	const float vehHeuristicWeight = (TheNavAreas.Count() > 25000) ? 1.35f : 1.0f;
	static std::vector<CNavArea*> s_strictBlockedTargets;
	const auto anyStrictTargetUnvisited = [&](const bool sawStrict, const bool overflow) -> bool
	{
		if (!sawStrict)
			return false;
		if (overflow)
			return true;
		for (CNavArea* blocked : s_strictBlockedTargets)
			if (blocked != nullptr && !blocked->IsMarked())
				return true;
		return false;
	};

	bool full = false;
	bool sawStrictNarrowBlock = false;
	bool sawAnyStrictUnvisited = false;
	bool sawTimedBlock = false;
	int passesRun = 0;
	const bool hadBlockedStart = !blockedStartExits.empty();
	bool usedNarrowFallback = false;
	bool usedCachedPartialFrontier = false;
	CNavArea* const origGoalArea = goalArea;
	const Vector origAstarTarget = astarTarget;

	// Epoch-coupled component-wide strict-bypass & partial-frontier keys: avoid repeating
	// full-map floods across 65k nav areas for the same unreachable/narrow-choked destination.
	EmpiresPerf::VehicleUnreachableKey sccKey = negKey;
	sccKey.startArea = startVehScc >= 0 ? static_cast<unsigned>(startVehScc) : 0u;
	sccKey.goalArea = origGoalArea->GetID();
	sccKey.flags = EmpiresPerf::VehicleUnreachableKey::PackFlags(allowPartial, false, drivenVehicle != nullptr);

	// 1. Cached partial frontier fast-path (e.g. disconnected base plateau with allowPartial=true):
	// aim directly at the previously discovered closest reachable frontier area instead of flooding the map.
	if (negCacheCfg > 0.0f && allowPartial && !hadBlockedStart && startVehScc >= 0 &&
		startArea != origGoalArea && (from - to).Length2D() > 1200.0f)
	{
		int cachedFrontierId = 0;
		if (s_vehiclePartialTargetCache.Lookup(sccKey, nowCur, 0.0f, 0.0f, to.x, to.y, &cachedFrontierId) &&
			cachedFrontierId > 0)
		{
			CNavArea* frontier = TheNavMesh->GetNavAreaByID(static_cast<unsigned>(cachedFrontierId));
			if (frontier != nullptr && frontier != startArea &&
				(!useFlatOccupied || !IsFlatOccupiedArea(frontier->GetID())) &&
				(frontier->GetCenter() - to).Length2D() < (from - to).Length2D() - 800.0f)
			{
				Vector frontierPt;
				frontier->GetClosestPointOnArea(to, &frontierPt);
				VehicleNavMeshCost costFrontier(width, maxWaterDepth, edgeBarriers, nullptr,
					startArea, nullptr, true, from, frontierPt, useFlatOccupied, useFlatHot,
					clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
					nullptr, areaNearClip, requiredHeight);
				++passesRun;
				if (NavAreaBuildPathHeap(startArea, frontier, &frontierPt, costFrontier, &closestArea,
					0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == frontier)
				{
					goalArea = frontier;
					astarTarget = frontierPt;
					path.goalAreaId = static_cast<int>(frontier->GetID());
					full = true;
					usedCachedPartialFrontier = true;
					sawTimedBlock = sawTimedBlock || costFrontier.SawTimedBlock();
				}
			}
		}
	}

	// 2. Cached strict-narrow bypass fast-path: if Pass 1 (strictNarrow=true) already proved
	// unreachable for (startVehScc -> goalArea) in this exact epoch while Pass 2 succeeded, go
	// straight to Pass 2 instead of paying a wasted full-map Pass-1 flood every replan.
	bool bypassedStrictPass = false;
	if (!full && negCacheCfg > 0.0f && !hadBlockedStart && !snappedOutOfOccupied &&
		!staticTopologicallyUnreachable && startVehScc >= 0 && startArea != goalArea &&
		(from - astarTarget).Length2D() > 700.0f)
	{
		EmpiresPerf::VehicleUnreachableKey strictKey = sccKey;
		strictKey.occupiedEpoch = VehicleNavWorldEpoch();
		strictKey.flags = EmpiresPerf::VehicleUnreachableKey::PackFlags(false, false, drivenVehicle != nullptr);
		int dummyVal = 0;
		if (s_vehicleStrictBypassCache.Lookup(strictKey, nowCur, 0.0f, 0.0f, astarTarget.x, astarTarget.y, &dummyVal))
		{
			VehicleNavMeshCost costBypass(width, maxWaterDepth, edgeBarriers, nullptr,
				startArea, nullptr, false, from, astarTarget, useFlatOccupied, useFlatHot,
				clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
				nullptr, areaNearClip, requiredHeight);
			++passesRun;
			full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, costBypass, &closestArea,
				0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
			sawTimedBlock = sawTimedBlock || costBypass.SawTimedBlock();
			bypassedStrictPass = true;
			if (full)
				usedNarrowFallback = true;
		}
	}

	// TODO 45 + P0-b: Pass 1 (strictNarrow = true) hard-blocks narrow infantry ramps / prop-choked gaps.
	// EvaluateVehiclePassEscalation short-circuits immediately after Pass 1 on pure topological separation
	// (statically disconnected island or no unvisited relaxable start/narrow edges), while preserving
	// normal Pass 2/3 escalation whenever building-blocked start exits or narrow edges can open a path.
	if (!full && !bypassedStrictPass)
	{
		if (hadBlockedStart)
		{
			VehicleNavMeshCost cost1(width, maxWaterDepth, edgeBarriers, nullptr,
				startArea, &blockedStartExits, true, from, astarTarget, useFlatOccupied, useFlatHot,
				clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
				&s_strictBlockedTargets, areaNearClip, requiredHeight);
			++passesRun;
			full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, cost1, &closestArea,
				0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
			sawStrictNarrowBlock = cost1.SawStrictNarrowBlock();
			sawAnyStrictUnvisited = anyStrictTargetUnvisited(sawStrictNarrowBlock, cost1.StrictBlockedOverflow());
			sawTimedBlock = sawTimedBlock || cost1.SawTimedBlock();
			RCBOT_DIAG("[RCBOT2] vehicle-nav start-exits-blocked=%zu full=%d strict=1\n", blockedStartExits.size(), full ? 1 : 0);
		}
		else
		{
			VehicleNavMeshCost cost2(width, maxWaterDepth, edgeBarriers, nullptr,
				startArea, nullptr, true, from, astarTarget, useFlatOccupied, useFlatHot,
				clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
				&s_strictBlockedTargets, areaNearClip, requiredHeight);
			++passesRun;
			full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, cost2, &closestArea,
				0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
			sawStrictNarrowBlock = cost2.SawStrictNarrowBlock();
			sawAnyStrictUnvisited = anyStrictTargetUnvisited(sawStrictNarrowBlock, cost2.StrictBlockedOverflow());
			sawTimedBlock = sawTimedBlock || cost2.SawTimedBlock();
		}

		EmpiresPerf::VehiclePassEscalationInput escIn;
		escIn.passSucceeded = full;
		escIn.staticTopologicallyUnreachable = staticTopologicallyUnreachable;
		escIn.hasBlockedStartExits = hadBlockedStart;
		escIn.anyBlockedStartExitUnvisited = hadBlockedStart && !full && anyBlockedStartExitUnvisited();
		escIn.sawStrictNarrowBlock = sawStrictNarrowBlock;
		escIn.anyStrictNarrowTargetUnvisited = sawAnyStrictUnvisited;
		EmpiresPerf::VehiclePassEscalationResult esc = EmpiresPerf::EvaluateVehiclePassEscalation(escIn);

		if (!full && esc.runDropStartBlocksPass)
		{
			VehicleNavMeshCost cost2(width, maxWaterDepth, edgeBarriers, nullptr,
				startArea, nullptr, true, from, astarTarget, useFlatOccupied, useFlatHot,
				clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
				&s_strictBlockedTargets, areaNearClip, requiredHeight);
			++passesRun;
			full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, cost2, &closestArea,
				0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
			sawStrictNarrowBlock = sawStrictNarrowBlock || cost2.SawStrictNarrowBlock();
			sawAnyStrictUnvisited = anyStrictTargetUnvisited(cost2.SawStrictNarrowBlock(), cost2.StrictBlockedOverflow());
			sawTimedBlock = sawTimedBlock || cost2.SawTimedBlock();
			escIn.passSucceeded = full;
			escIn.hasBlockedStartExits = false;
			escIn.anyBlockedStartExitUnvisited = false;
			escIn.sawStrictNarrowBlock = cost2.SawStrictNarrowBlock();
			escIn.anyStrictNarrowTargetUnvisited = sawAnyStrictUnvisited;
			esc = EmpiresPerf::EvaluateVehiclePassEscalation(escIn);
		}
		// Emergency fallback when no wide vehicle path exists AND Pass 1/2 actually hit unvisited narrow edges.
		if (!full && esc.runRelaxedNarrowPass)
		{
			if (hadBlockedStart)
			{
				VehicleNavMeshCost cost3(width, maxWaterDepth, edgeBarriers, nullptr,
					startArea, &blockedStartExits, false, from, astarTarget, useFlatOccupied, useFlatHot,
					clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
					nullptr, areaNearClip, requiredHeight);
				++passesRun;
				full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, cost3, &closestArea,
					0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
				sawTimedBlock = sawTimedBlock || cost3.SawTimedBlock();
				if (full)
					usedNarrowFallback = true;
			}
			if (!full && (!hadBlockedStart ||
				EmpiresPerf::EvaluateVehiclePassEscalation(
					{ false, staticTopologicallyUnreachable, true, anyBlockedStartExitUnvisited(), false, false }).runDropStartBlocksPass))
			{
				VehicleNavMeshCost cost4(width, maxWaterDepth, edgeBarriers, nullptr,
					startArea, nullptr, false, from, astarTarget, useFlatOccupied, useFlatHot,
					clipEdgeCache, haveClipsUnion ? &clipsUnionMin : nullptr, haveClipsUnion ? &clipsUnionMax : nullptr,
					nullptr, areaNearClip, requiredHeight);
				++passesRun;
				full = NavAreaBuildPathHeap(startArea, goalArea, &astarTarget, cost4, &closestArea,
					0.0f, TEAM_ANY, false, vehHeuristicWeight) && closestArea == goalArea;
				sawTimedBlock = sawTimedBlock || cost4.SawTimedBlock();
				if (full)
					usedNarrowFallback = true;
			}
		}
		if (full && usedNarrowFallback && !hadBlockedStart && !snappedOutOfOccupied &&
			negCacheCfg > 0.0f && startVehScc >= 0 && (from - astarTarget).Length2D() > 700.0f)
		{
			EmpiresPerf::VehicleUnreachableKey strictKey = sccKey;
			strictKey.occupiedEpoch = VehicleNavWorldEpoch();
			strictKey.flags = EmpiresPerf::VehicleUnreachableKey::PackFlags(false, false, drivenVehicle != nullptr);
			const float ttl = sawTimedBlock ? (std::min)(2.0f, negCacheCfg) : 30.0f;
			s_vehicleStrictBypassCache.Remember(strictKey, 1, nowCur, ttl, 0.0f, 0.0f, astarTarget.x, astarTarget.y);
		}
	}
	if (usedNarrowFallback && drivenVehicle != nullptr)
		RCBOT_DIAG("[RCBOT2] vehicle-nav narrow-fallback width=%.0f from=(%.0f %.0f) to=(%.0f %.0f)\n",
			width, from.x, from.y, to.x, to.y);
	{
		const long long astarDoneUs = std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now() - heavyStart).count();
		if (astarDoneUs >= 20000)
			RCBOT_DIAG("[RCBOT2] nav-vehicle-slow us=%lld passes=%d full=%d snapped=%d strict_hit=%d allow_partial=%d from=(%.0f %.0f) to=(%.0f %.0f)\n",
				astarDoneUs, passesRun, full ? 1 : 0, snappedOutOfOccupied ? 1 : 0,
				sawStrictNarrowBlock ? 1 : 0, allowPartial ? 1 : 0, from.x, from.y, to.x, to.y);
	}
	Vector goal = (snappedOutOfOccupied || usedCachedPartialFrontier) ? astarTarget : to;
	if (full && (snappedOutOfOccupied || usedCachedPartialFrontier))
		path.partial = true;
	if (!full)
	{
		// Rainbowroad: base to enemy CV had no full vehicle path, the vehicles drove
		// the straight line and hung at edges (run 20261112-163322). Take the way
		// to the nearest reachable area instead and plan again from there.
		Vector walkGoal;
		goalArea->GetClosestPointOnArea(to, &walkGoal);
		Vector near = from;
		if (closestArea != nullptr)
			closestArea->GetClosestPointOnArea(to, &near);
		// A partial route that ends right before a vehicle-only barrier can take
		// the driver up a ramp to a dead end while appearing to make progress.
		// TODO 48: Guard by near-to-goal gap so a failed cross-map route (10k+ HU) does not
		// falsely trigger VEHICLE_CLIP_BLOCKED on an unrelated mid-map clip (u21 handbrake deadlock).
		const float nearToGoal2D = (near - walkGoal).Length2D();
		const bool clipOnTail = nearToGoal2D <= RCBotNavPerf::kVehicleClipReportMaxGapHU &&
			ClipsBlockSegment(clips, near, walkGoal, width);
		if (RCBotNavPerf::ShouldReportVehicleClipBlocked(nearToGoal2D, clipOnTail))
		{
			rememberNegResult(PathResult::VEHICLE_CLIP_BLOCKED, sawTimedBlock);
			return PathResult::VEHICLE_CLIP_BLOCKED;
		}
		if (!allowPartial || closestArea == nullptr || closestArea == startArea)
		{
			rememberNegResult(PathResult::NO_PATH, sawTimedBlock);
			return PathResult::NO_PATH;
		}
		if (!edgeBarriers.empty())
		{
			bool localBarrierDeadEnd = false;
			float probeX = 0.0f, probeY = 0.0f, probeZ = 0.0f;
			if (EmpiresVehicleGateWall::ComputePartialDeadEndProbe(
					near.x, near.y, near.z, walkGoal.x, walkGoal.y, walkGoal.z,
					EmpiresVehicleGateWall::kDefaultPartialDeadEndProbeHU,
					probeX, probeY, probeZ))
			{
				if (ClipsBlockSegment(edgeBarriers, near, Vector(probeX, probeY, probeZ), width))
					localBarrierDeadEnd = true;
			}
			if (!localBarrierDeadEnd)
			{
				for (int dir = 0; dir < NUM_DIRECTIONS && !localBarrierDeadEnd; ++dir)
				{
					const NavConnectVector* adj = closestArea->GetAdjacentAreas(static_cast<NavDirType>(dir));
					for (int k = 0; k < adj->Count(); ++k)
					{
						CNavArea* nb = adj->Element(k).area;
						if (nb == nullptr || (nb->GetCenter() - walkGoal).Length2D() + 24.0f >= nearToGoal2D)
							continue;
						Vector portalPt;
						float portalHalf = 0.0f;
						closestArea->ComputePortal(nb, static_cast<NavDirType>(dir), &portalPt, &portalHalf);
						if (ClipsBlockSegment(edgeBarriers, near, portalPt, width) ||
							ClipsBlockSegment(edgeBarriers, portalPt, nb->GetCenter(), width))
						{
							localBarrierDeadEnd = true;
							break;
						}
					}
				}
			}
			if (EmpiresVehicleGateWall::ShouldRejectBarrierDeadEndPartial(full, allowPartial, localBarrierDeadEnd))
			{
				rememberNegResult(PathResult::NO_PATH, sawTimedBlock);
				return PathResult::NO_PATH;
			}
		}
		if ((near - to).Length2D() > (from - to).Length2D() - 800.0f)
		{
			rememberNegResult(PathResult::NO_PATH, sawTimedBlock);
			return PathResult::NO_PATH;
		}
		if (negCacheCfg > 0.0f && !hadBlockedStart && startVehScc >= 0 && (from - to).Length2D() > 1200.0f)
		{
			const float ttl = sawTimedBlock ? (std::min)(2.0f, negCacheCfg) : 30.0f;
			s_vehiclePartialTargetCache.Remember(sccKey, static_cast<int>(closestArea->GetID()),
				nowCur, ttl, 0.0f, 0.0f, to.x, to.y);
		}
		goalArea = closestArea;
		goal = near;
		path.goalAreaId = static_cast<int>(goalArea->GetID());
		path.partial = true;
	}
	std::vector<CNavArea *> areaPath;
	for (CNavArea *area = goalArea; area != nullptr; area = area->GetParent())
		areaPath.push_back(area);
	if (areaPath.empty() || areaPath.back() != startArea)
		return PathResult::NO_PATH;
	std::reverse(areaPath.begin(), areaPath.end());
	goalArea->GetClosestPointOnArea(goal, &path.walkGoal);
	for (CNavArea *area : areaPath)
		path.areaIds.push_back(area->GetID());

	AppendPoint(path, from);
	Vector previous = from;
	const float margin = width * 0.5f + 16.0f;
	int wallShifts = 0;
	for (std::size_t i = 0; i + 1 < areaPath.size(); ++i)
	{
		CNavArea *current = areaPath[i];
		CNavArea *next = areaPath[i + 1];
		const NavTraverseType traverse = next->GetParentHow();
		if (static_cast<int>(traverse) >= static_cast<int>(NUM_DIRECTIONS))
			return PathResult::NO_PATH;
		const NavDirType direction = static_cast<NavDirType>(traverse);
		// Closest point in the portal, but kept half a vehicle away from its ends.
		Vector center;
		float halfWidth = 0.0f;
		current->ComputePortal(next, direction, &center, &halfWidth);
		Vector point = center;
		const float room = (std::max)(0.0f, halfWidth - margin);
		if (direction == NORTH || direction == SOUTH)
			point.x = (std::max)(center.x - room, (std::min)(center.x + room, previous.x));
		else
			point.y = (std::max)(center.y - room, (std::min)(center.y + room, previous.y));
		point.z = current->GetZ(point);
		point = KeepVehicleOffWalls(point, previous, width * 0.5f, &wallShifts);
		AppendPoint(path, point);
		previous = point;
	}
	// Enter a tight lane straight: when the route turns right before it, add a point on the lane axis
	// behind the entry so the hull is aligned before its corners reach the walls.
	int approachPoints = 0;
	int rejTight = 0, rejAngle = 0, rejLead = 0, rejArea = 0, rejTrace = 0;
	if (rcbot_empires_vehicle_wall_clearance.GetBool())
	{
		for (std::size_t i = 2; i < path.points.size(); ++i)
		{
			const Vector entry = path.points[i - 1];
			if (!VehicleLaneTight(path.points[i], entry, width * 0.5f))
			{
				++rejTight;
				continue;
			}
			// Lane axis over at least one vehicle width: the next point alone can be a few units away and
			// sideways after the wall shift (crossroads BE west exit: 30 HU, axis 50 degrees off, approach
			// point put against the lane wall, run 20261124-224450).
			std::size_t axisEnd = i;
			while (axisEnd + 1 < path.points.size() && axisEnd < i + 3 &&
				(path.points[axisEnd] - entry).Length2D() < width)
				++axisEnd;
			Vector lane = path.points[axisEnd] - entry;
			lane.z = 0.0f;
			Vector in = entry - path.points[i - 2];
			in.z = 0.0f;
			if (lane.Length2D() < 1.0f || in.Length2D() < 1.0f)
				continue;
			lane /= lane.Length2D();
			in /= in.Length2D();
			if (lane.x * in.x + lane.y * in.y > 0.94f) // already within ~20 degrees
			{
				++rejAngle;
				continue;
			}
			const float lead = (std::min)(width * 1.2f, 0.8f * (entry - path.points[i - 2]).Length2D());
			if (lead < 48.0f)
			{
				++rejLead;
				continue;
			}
			Vector approach = entry - lane * lead;
			const CNavArea* area = TheNavMesh->GetNavArea(approach + Vector(0.0f, 0.0f, 40.0f), 120.0f);
			if (area == nullptr || std::fabs(area->GetZ(approach) - entry.z) > 40.0f)
			{
				++rejArea;
				continue;
			}
			approach.z = area->GetZ(approach);
			{
				// The straight run to the entry must be clear for most of the hull (world + solid static props).
				const float probe = width * 0.4f;
				Ray_t ray;
				ray.Init(approach + Vector(0.0f, 0.0f, 40.0f), entry + Vector(0.0f, 0.0f, 40.0f),
					Vector(-probe, -probe, 0.0f), Vector(probe, probe, 32.0f));
				struct WorldAndStaticProps : public CTraceFilter
				{
					bool ShouldHitEntity(IHandleEntity* handle, int) override
					{
						return staticpropmgr != nullptr && staticpropmgr->IsStaticProp(handle);
					}
					TraceType_t GetTraceType() const override { return TRACE_EVERYTHING; }
				} filter;
				trace_t hit;
				enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
				if (hit.startsolid || hit.fraction < 1.0f)
				{
					++rejTrace;
					continue;
				}
			}
			path.precisePoints.push_back(approach);
			path.precisePoints.push_back(entry);
			path.points.insert(path.points.begin() + static_cast<std::ptrdiff_t>(i - 1), approach);
			++approachPoints;
			++i;
		}
	}
	if (wallShifts > 0 || approachPoints > 0)
		RCBOT_DIAG("[RCBOT2] vehicle-nav wall-shifts=%d approach-points=%d rej_angle=%d rej_lead=%d rej_area=%d rej_trace=%d loose=%d\n",
			wallShifts, approachPoints, rejAngle, rejLead, rejArea, rejTrace, rejTight);
	AppendPoint(path, path.walkGoal);
	// Wave 4B-2 (TODO 77): Clearance-centered Elastic Corridor Spine smoothing on open path spans
	// between pinned anchors (start, goal, tight-gate precisePoints, narrow chokes, and <= 320 HU from ends).
	// Only run for actual driven vehicles (commander site-probe loops with drivenVehicle==nullptr only check reachability/length).
	if (drivenVehicle != nullptr && rcbot_empires_vehicle_corridor_smooth.GetBool() &&
		path.points.size() >= 4 && TheNavMesh != nullptr)
	{
		const std::vector<Vector> rawPoints = path.points;
		const float propClearHalf = width * 0.52f;
		CNavArea* hintArea = nullptr;
		auto probeCorridorPt = [&](const float px, const float py, const float refZ)
			-> EmpiresVehicleHighway::CorridorProbeResult
		{
			EmpiresVehicleHighway::CorridorProbeResult res;
			CNavArea* a = nullptr;
			if (hintArea != nullptr)
			{
				const Vector nw = hintArea->GetCorner(NORTH_WEST);
				const Vector se = hintArea->GetCorner(SOUTH_EAST);
				if (px >= nw.x && px <= se.x && py >= nw.y && py <= se.y &&
					std::fabs(hintArea->GetZ(px, py) - refZ) <= 48.0f)
				{
					a = hintArea;
				}
			}
			if (a == nullptr)
			{
				const Vector queryPt(px, py, refZ + 42.0f);
				a = TheNavMesh->GetNavArea(queryPt, 120.0f);
			}
			if (a == nullptr)
				return res;
			hintArea = a;
			if ((a->GetAttributes() & (NAV_MESH_CROUCH | NAV_MESH_JUMP)) != 0)
				return res;
			const float gz = a->GetZ(px, py);
			if (std::fabs(gz - refZ) > 48.0f)
				return res;
			if (a->IsUnderwater() && AreaWaterDepth(a) > maxWaterDepth)
				return res;
			const unsigned aid = a->GetID();
			if (useFlatOccupied && IsFlatOccupiedArea(aid))
				return res;
			if (requiredHeight > 0.0f && AreaCeilingClearanceCached(a) < requiredHeight)
				return res;
			if (!IsSpotClearOfStaticProps2D(px, py, gz, propClearHalf))
				return res;
			res.valid = true;
			res.z = gz;
			res.clearanceHU = static_cast<std::size_t>(aid) < s_areaVehicleClearanceVec.size()
				? s_areaVehicleClearanceVec[aid] : RCBotNavPerf::kMaxVehicleClearanceHU;
			return res;
		};

		std::vector<EmpiresVehicleHighway::CorridorPoint3D> spine(path.points.size());
		std::vector<float> pointClearance(path.points.size(), RCBotNavPerf::kMaxVehicleClearanceHU);
		for (std::size_t i = 0; i < path.points.size(); ++i)
		{
			const Vector& p = path.points[i];
			bool pinned = (i == 0 || i + 1 == path.points.size() ||
				(p - from).Length2D() <= 320.0f ||
				(p - path.walkGoal).Length2D() <= 320.0f);
			if (!pinned)
			{
				for (const Vector& pr : path.precisePoints)
				{
					if ((pr - p).Length2D() < 4.0f)
					{
						pinned = true;
						break;
					}
				}
			}
			const EmpiresVehicleHighway::CorridorProbeResult pRes = probeCorridorPt(p.x, p.y, p.z);
			pointClearance[i] = pRes.valid ? pRes.clearanceHU : 0.0f;
			spine[i] = {p.x, p.y, p.z, pinned};
		}
		EmpiresVehicleHighway::PinNarrowChokeNeighbors(spine, pointClearance.data(), width);

		const int moved = EmpiresVehicleHighway::SmoothCorridorSpineElastic(spine, probeCorridorPt, 7, 460.0f);
		if (moved > 0 && spine.size() >= 2)
		{
			std::vector<Vector> smoothed;
			smoothed.reserve(spine.size());
			for (const auto& sp : spine)
				smoothed.emplace_back(sp.x, sp.y, sp.z);
			bool clipIntroduced = false;
			if (haveClipsUnion)
			{
				for (std::size_t i = 1; i < smoothed.size(); ++i)
				{
					if (ClipsBlockSegment(edgeBarriers, smoothed[i - 1], smoothed[i], width))
					{
						clipIntroduced = true;
						break;
					}
				}
			}
			if (!clipIntroduced)
				path.points.swap(smoothed);
			else
				path.points = rawPoints;
		}
	}
	g_detourHalf = (std::max)(16.0f, width * 0.5f);
	ApplyBuildingDetours(path, true, drivenVehicle);
	g_detourHalf = 16.0f;
	if (drivenVehicle != nullptr)
	{
		const int propDetours = ApplyStaticPropDetours(path, width * 0.5f);
		if (propDetours > 0)
			RCBOT_DIAG("[RCBOT2] vehicle-nav prop-detours=%d\n", propDetours);
	}
	for (std::size_t i = 1; i < path.points.size(); ++i)
	{
		if (ClipsBlockSegment(clips, path.points[i - 1], path.points[i], width))
		{
			path.clear();
			rememberNegResult(PathResult::VEHICLE_CLIP_BLOCKED, sawTimedBlock);
			return PathResult::VEHICLE_CLIP_BLOCKED;
		}
		if (!thinBarriers.empty() && ClipsBlockSegment(thinBarriers, path.points[i - 1], path.points[i], width))
		{
			path.clear();
			rememberNegResult(PathResult::NO_PATH, sawTimedBlock);
			return PathResult::NO_PATH;
		}
		path.length += (path.points[i] - path.points[i - 1]).Length();
	}
	return PathResult::SUCCESS;
}

// Vehicle distance field (TODO 27): one reverse Dijkstra from the goal area over the whole mesh with the
// vehicle cost of BuildVehiclePath (no building occupancy, like a route without drivenVehicle). Every area keeps
// the next area on its cheapest way to the goal, so the first leg of the route from any spot is a lookup instead
// of an A* search (commander pad search: 15 routes in one 505 ms frame, Canyon 15v15 20261129-194545).
namespace
{
struct VehicleField
{
	using Item = std::pair<float, CNavArea*>;
	struct Later { bool operator()(const Item& a, const Item& b) const { return a.first > b.first; } };

	bool valid = false;
	Vector goal;
	float builtAt = -1.0f;
	float width = 0.0f;
	std::string map;
	std::unordered_map<unsigned, CNavArea*> next; // area id -> next area toward the goal (goal area: nullptr)

	// Wave 5: incremental time-sliced Dijkstra state (prevents 24+ ms single-tick spikes).
	bool building = false;
	Vector pendingGoal;
	float pendingWidth = 0.0f;
	std::string pendingMap;
	std::vector<BuildingBox> pendingClips;
	std::unordered_map<unsigned, float> pendingBest;
	std::unordered_map<unsigned, CNavArea*> pendingNext;
	std::priority_queue<Item, std::vector<Item>, Later> pendingOpen;
	size_t pendingSettled = 0;
	long long pendingUs = 0;
};
VehicleField s_vehicleFields[4];
}

static void StartVehicleFieldBuild(VehicleField& field, CNavArea* goalArea, const Vector& goal, float width, const char* map)
{
	field.building = true;
	field.pendingGoal = goal;
	field.pendingWidth = width;
	field.pendingMap = map != nullptr ? map : "";
	field.pendingClips = CollectVehicleClips();
	field.pendingBest.clear();
	field.pendingBest.reserve(static_cast<size_t>(TheNavAreas.Count()));
	field.pendingNext.clear();
	field.pendingNext.reserve(static_cast<size_t>(TheNavAreas.Count()));
	while (!field.pendingOpen.empty())
		field.pendingOpen.pop();
	field.pendingSettled = 0;
	field.pendingUs = 0;
	field.pendingBest[goalArea->GetID()] = 0.0f;
	field.pendingNext[goalArea->GetID()] = nullptr;
	field.pendingOpen.push({0.0f, goalArea});
}

static bool StepVehicleFieldBuild(VehicleField& field, const long long sliceBudgetUs)
{
	const auto started = std::chrono::steady_clock::now();
	const VehicleNavMeshCost cost(field.pendingWidth, 32.0f, field.pendingClips, nullptr);
	auto relax = [&](CNavArea* area, float areaCost, CNavArea* pred) {
		if (pred == nullptr || pred == area)
			return;
		NavDirType dir;
		if (!FindDirectionTo(pred, area, dir))
			return;
		const float saved = pred->GetCostSoFar();
		pred->SetCostSoFar(0.0f);
		const float step = cost(area, pred, nullptr, nullptr, -1.0f);
		pred->SetCostSoFar(saved);
		if (step < 0.0f)
			return;
		const float total = areaCost + step;
		const auto found = field.pendingBest.find(pred->GetID());
		if (found != field.pendingBest.end() && found->second <= total)
			return;
		field.pendingBest[pred->GetID()] = total;
		field.pendingNext[pred->GetID()] = area;
		field.pendingOpen.push({total, pred});
	};
	int batch = 0;
	while (!field.pendingOpen.empty())
	{
		const VehicleField::Item item = field.pendingOpen.top();
		field.pendingOpen.pop();
		CNavArea* area = item.second;
		const auto known = field.pendingBest.find(area->GetID());
		if (known == field.pendingBest.end() || item.first > known->second)
			continue;
		++field.pendingSettled;
		for (int d = 0; d < NUM_DIRECTIONS; ++d)
		{
			const NavConnectVector* adjacent = area->GetAdjacentAreas(static_cast<NavDirType>(d));
			for (int i = 0; i < adjacent->Count(); ++i)
				relax(area, item.first, adjacent->Element(i).area);
			const NavConnectVector* incoming = area->GetIncomingConnections(static_cast<NavDirType>(d));
			for (int i = 0; i < incoming->Count(); ++i)
				relax(area, item.first, incoming->Element(i).area);
		}
		if (sliceBudgetUs > 0 && (++batch & 63) == 0)
		{
			const long long elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - started).count();
			if (elapsed >= sliceBudgetUs)
			{
				field.pendingUs += elapsed;
				EmpiresHeavyBudgetConsume(elapsed);
				return false;
			}
		}
	}
	const long long elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - started).count();
	field.pendingUs += elapsed;
	EmpiresHeavyBudgetConsume(elapsed);
	field.next.swap(field.pendingNext);
	field.pendingNext.clear();
	field.pendingBest.clear();
	field.pendingClips.clear();
	field.valid = true;
	field.building = false;
	field.goal = field.pendingGoal;
	field.width = field.pendingWidth;
	field.builtAt = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	field.map = field.pendingMap;
	RCBOT_DIAG("[RCBOT2] vehicle-field build goal=(%.0f %.0f %.0f) areas=%d reached=%zu settled=%zu us=%lld\n",
		field.goal.x, field.goal.y, field.goal.z, TheNavAreas.Count(), field.next.size(),
		field.pendingSettled, field.pendingUs);
	return true;
}

bool VehicleFieldLeg(int slot, const Vector& goal, const Vector& from, float lead, float width, float maxAge, Vector& aim)
{
	if (!IsLoaded() || slot < 0 || slot >= 4)
		return false;
	VehicleField& field = s_vehicleFields[slot];
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	const char* map = gpGlobals != nullptr ? STRING(gpGlobals->mapname) : "";
	const bool needsBuild = !field.valid || field.map != map || now < field.builtAt || now - field.builtAt > maxAge ||
		(field.goal - goal).Length2D() > 500.0f || field.width != width;
	if (needsBuild || field.building)
	{
		const long long budgetUs = static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt()));
		if (!field.building || field.pendingMap != map || (field.pendingGoal - goal).Length2D() > 500.0f ||
			field.pendingWidth != width)
		{
			if (budgetUs > 0 && !EmpiresHeavyBudgetCanStart(false))
			{
				if (!field.valid || field.map != map)
					return false;
			}
			else
			{
				CNavArea* goalArea = TheNavMesh->GetNearestNavArea(goal);
				if (goalArea == nullptr)
					goalArea = TheNavMesh->GetNearestNavArea(goal, 10000.0f, false, false);
				if (goalArea == nullptr)
					return false;
				StartVehicleFieldBuild(field, goalArea, goal, width, map);
			}
		}
		if (field.building)
		{
			if (budgetUs <= 0 || EmpiresHeavyBudgetCanStart(false))
			{
				const long long sliceUs = budgetUs > 0 ? (std::max)(1200LL, budgetUs) : 0LL;
				StepVehicleFieldBuild(field, sliceUs);
			}
			if (!field.valid || field.map != map)
				return false;
		}
	}
	CNavArea* area = TheNavMesh->GetNearestNavArea(from);
	if (area == nullptr)
		return false;
	auto step = field.next.find(area->GetID());
	if (step == field.next.end())
		return false;
	Vector prev = from;
	float walked = 0.0f;
	aim = from;
	for (int guard = 0; guard < 4096; ++guard)
	{
		CNavArea* nextArea = step->second;
		if (nextArea == nullptr)
		{
			aim = goal; // reached the goal area within lead
			return true;
		}
		const Vector c = nextArea->GetCenter();
		walked += (c - prev).Length2D();
		prev = c;
		aim = c;
		if (walked >= lead)
			return true;
		step = field.next.find(nextArea->GetID());
		if (step == field.next.end())
			return true;
	}
	return true;
}

void ResetWave5NavCaches()
{
	g_detourGridCache.clear();
	s_unreachableRegions.clear();
	s_vehicleClipEdgeCache.Clear();
	s_vehicleUnreachableCache.Clear();
	s_vehicleStrictBypassCache.Clear();
	s_vehiclePartialTargetCache.Clear();
	s_vehicleUnreachableMap.clear();
	s_vehicleUnreachableAreas = -1;
	s_knownVehicleObstacles.clear();
	s_knownVehicleObstaclesTick = -1;
	s_cachedVehicleNavWorldEpoch = 1ULL;
	s_occupiedCache.clear();
	s_incrementalObstacleCache.Clear();
	s_occupiedEpochCache.Clear();
	s_occupiedCacheMap.clear();
	s_occupiedCacheAreas = -1;
	s_navAreaGrid.clear();
	s_navAreaGridMap.clear();
	s_navAreaGridCount = -1;
	for (VehicleField& f : s_vehicleFields)
	{
		f.valid = false;
		f.building = false;
		f.next.clear();
		f.pendingNext.clear();
		f.pendingBest.clear();
		f.pendingClips.clear();
		while (!f.pendingOpen.empty())
			f.pendingOpen.pop();
	}
}

int BlockVehicleEdgeAt(const Vector &position, const std::vector<unsigned int> &areaIds, float seconds,
	float minBlockedHeight)
{
	if (!IsLoaded() || areaIds.size() < 2 || gpGlobals == nullptr)
		return -1;
	CNavArea *here = TheNavMesh->GetNearestNavArea(position, 300.0f, false, false);
	if (here == nullptr)
		return -1;
	const float now = gpGlobals->curtime;
	auto recordBlock = [&](unsigned fromId, unsigned toId) {
		auto& blk = s_vehicleBlockedEdges[{fromId, toId}];
		if (blk.expireAt > now)
		{
			blk.expireAt = (std::max)(blk.expireAt, now + seconds);
			blk.minHeight = (std::min)(blk.minHeight, minBlockedHeight);
		}
		else
		{
			blk.expireAt = now + seconds;
			blk.minHeight = minBlockedHeight;
		}
		++s_vehicleBlockGen;
	};
	for (std::size_t i = 0; i + 1 < areaIds.size(); ++i)
	{
		if (areaIds[i] != here->GetID())
			continue;
		recordBlock(areaIds[i], areaIds[i + 1]);
		return static_cast<int>(i);
	}
	// Off the path areas: close the link into the path area nearest to us.
	std::size_t best = 0;
	float bestDist = 1.0e18f;
	for (std::size_t i = 1; i < areaIds.size(); ++i)
	{
		CNavArea *area = TheNavMesh->GetNavAreaByID(areaIds[i]);
		if (area == nullptr)
			continue;
		const float d = (area->GetCenter() - position).Length2DSqr();
		if (d < bestDist)
		{
			bestDist = d;
			best = i;
		}
	}
	if (best == 0)
		return -1;
	recordBlock(areaIds[best - 1], areaIds[best]);
	return static_cast<int>(best - 1);
}

int ReleaseVehicleHeightBlocksNear(const Vector& position, float radius)
{
	if (!IsLoaded() || s_vehicleBlockedEdges.empty())
		return 0;
	int released = 0;
	for (auto it = s_vehicleBlockedEdges.begin(); it != s_vehicleBlockedEdges.end(); )
	{
		CNavArea* from = it->second.minHeight > 0.0f ? TheNavMesh->GetNavAreaByID(it->first.first) : nullptr;
		Vector nearest;
		if (from != nullptr)
			from->GetClosestPointOnArea(position, &nearest);
		if (from != nullptr && (nearest - position).Length2D() <= radius)
		{
			it = s_vehicleBlockedEdges.erase(it);
			++released;
		}
		else
			++it;
	}
	if (released > 0)
		++s_vehicleBlockGen;
	return released;
}

bool HasBlockedVehicleEdgeOnAreas(const std::vector<unsigned int> &areaIds, float requiredHeight)
{
	if (gpGlobals == nullptr || areaIds.size() < 2 || s_vehicleBlockedEdges.empty())
		return false;
	const float now = gpGlobals->curtime;
	for (std::size_t i = 0; i + 1 < areaIds.size(); ++i)
	{
		const auto it = s_vehicleBlockedEdges.find({areaIds[i], areaIds[i + 1]});
		if (it != s_vehicleBlockedEdges.end() && it->second.expireAt > now &&
			EmpiresVehicleClearance::EdgeBlockAppliesToHeight(it->second.minHeight, requiredHeight))
		{
			return true;
		}
	}
	return false;
}

std::uint64_t VehicleNavWorldEpoch()
{
	SyncNavCachesToMeshRevision();
	if (gpGlobals == nullptr || engine == nullptr)
	{
		std::uint64_t h = 14695981039346656037ULL;
		h = EmpiresPerf::MixFnv1a64(h, s_syncedMeshRevision);
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_mapBrushBuiltGen));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_vehicleObstacleRemovedGen));
		return h == 0 ? 1ULL : h;
	}
	const int tick = gpGlobals->tickcount;
	if (tick == s_knownVehicleObstaclesTick)
		return s_cachedVehicleNavWorldEpoch;

	const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
	// Only obstacle REMOVALS (destroyed buildings/walls/physboxes), gate/clip toggles, or
	// built map-brushes can open a previously unreachable vehicle path. Adding a new turret,
	// camera, or armory elsewhere on the map must NOT invalidate active pad-skip cooldowns
	// or vehicle replan throttles.
	std::unordered_set<std::uint64_t> currentObstacles;
	currentObstacles.reserve(snap.buildings.size() + snap.walls.size() + snap.physboxes.size());
	auto packEnt = [](const int entIndex, const int serial) -> std::uint64_t {
		return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(entIndex)) << 32) |
			static_cast<std::uint64_t>(static_cast<std::uint32_t>(serial));
	};
	for (const EmpiresSnapshotBuilding& b : snap.buildings)
		currentObstacles.insert(packEnt(b.entIndex, b.serial));
	for (const EmpiresSnapshotWall& w : snap.walls)
		currentObstacles.insert(packEnt(w.entIndex, w.serial));
	for (const EmpiresSnapshotBox& p : snap.physboxes)
		currentObstacles.insert(packEnt(p.entIndex, p.serial));
	if (s_knownVehicleObstaclesTick >= 0)
	{
		for (const std::uint64_t prevKey : s_knownVehicleObstacles)
		{
			if (currentObstacles.find(prevKey) == currentObstacles.end())
			{
				++s_vehicleObstacleRemovedGen;
				break;
			}
		}
	}
	s_knownVehicleObstacles.swap(currentObstacles);
	s_knownVehicleObstaclesTick = tick;

	std::uint64_t h = 14695981039346656037ULL;
	h = EmpiresPerf::MixFnv1a64(h, s_syncedMeshRevision);
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_mapBrushBuiltGen));
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_vehicleObstacleRemovedGen));
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_blockGeneration));
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(s_vehicleBlockGen));
	auto mixBox = [&](const int entIndex, const int serial, const int solidFlags,
		const Vector& mins, const Vector& maxs)
	{
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(entIndex)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(serial)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(solidFlags)));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(mins.x))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(mins.y))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(mins.z))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(maxs.x))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(maxs.y))));
		h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(static_cast<std::uint32_t>(EmpiresPerf::ObstacleCacheKey::QuantizeCoord(maxs.z))));
	};
	h = EmpiresPerf::MixFnv1a64(h, static_cast<std::uint64_t>(snap.movableGates.size()));
	for (const EmpiresSnapshotBox& g : snap.movableGates)
		mixBox(g.entIndex, g.serial, g.solidFlags, g.worldMins, g.worldMaxs);
	std::uint64_t liveClipCount = 0u;
	for (const EmpiresSnapshotBox& c : snap.vehicleClips)
	{
		if (c.edict == nullptr || c.edict->IsFree() ||
			static_cast<int>(c.edict->m_NetworkSerialNumber) != c.serial ||
			!ActiveVehicleClip(c.edict))
			continue;
		++liveClipCount;
		mixBox(c.entIndex, c.serial, c.solidFlags, c.worldMins, c.worldMaxs);
	}
	h = EmpiresPerf::MixFnv1a64(h, liveClipCount);
	s_cachedVehicleNavWorldEpoch = (h == 0 ? 1ULL : h);
	return s_cachedVehicleNavWorldEpoch;
}

bool IsVehicleParkSpotClutteredByTrees(const Vector& spot, float vehicleWidth)
{
	const std::vector<StaticObstacle>& props = StaticPropObstacles();
	if (props.empty())
		return false;
	static std::unordered_map<long long, std::vector<const StaticObstacle*>> s_parkGrid;
	static const StaticObstacle* s_parkData = nullptr;
	static std::size_t s_parkSize = 0;
	constexpr float kCell = 512.0f;
	auto cellKey = [](int cx, int cy) { return (static_cast<long long>(cx) << 32) ^ static_cast<unsigned>(cy); };
	if (s_parkData != props.data() || s_parkSize != props.size())
	{
		s_parkGrid.clear();
		s_parkData = props.data();
		s_parkSize = props.size();
		for (const StaticObstacle& p : props)
			s_parkGrid[cellKey(static_cast<int>(std::floor(p.pos.x / kCell)),
				static_cast<int>(std::floor(p.pos.y / kCell)))].push_back(&p);
	}
	EmpiresVehicleHighway::PropCircle localProps[48];
	std::size_t localCount = 0;
	const int cx = static_cast<int>(std::floor(spot.x / kCell));
	const int cy = static_cast<int>(std::floor(spot.y / kCell));
	for (int dx = -1; dx <= 1 && localCount < 48; ++dx)
		for (int dy = -1; dy <= 1 && localCount < 48; ++dy)
		{
			const auto it = s_parkGrid.find(cellKey(cx + dx, cy + dy));
			if (it == s_parkGrid.end())
				continue;
			for (const StaticObstacle* p : it->second)
			{
				if (localCount >= 48)
					break;
				localProps[localCount++] = {p->pos.x, p->pos.y, p->pos.z, p->radius, p->isTree};
			}
		}
	return EmpiresVehicleHighway::IsParkSpotClutteredByTrees(
		spot.x, spot.y, spot.z, vehicleWidth, localProps, localCount);
}

float VehicleClearanceAt(const Vector& point, float maxZDiff)
{
	if (!IsLoaded() || TheNavMesh == nullptr)
		return RCBotNavPerf::kMaxVehicleClearanceHU;
	EnsureVehicleClearanceField();
	const CNavArea* area = TheNavMesh->GetNavArea(point + Vector(0.0f, 0.0f, 42.0f), maxZDiff);
	if (area == nullptr)
		area = TheNavMesh->GetNearestNavArea(point, 260.0f, false, false);
	if (area == nullptr || std::fabs(area->GetZ(point) - point.z) > maxZDiff)
		return 0.0f;
	const unsigned id = area->GetID();
	return static_cast<std::size_t>(id) < s_areaVehicleClearanceVec.size()
		? s_areaVehicleClearanceVec[id] : RCBotNavPerf::kMaxVehicleClearanceHU;
}

namespace { class ScanFilter : public CTraceFilter {
public: bool ShouldHitEntity(IHandleEntity*, int) override { return true; } }; }
void DebugNavScan(const Vector& from, const Vector& to, float half, float step, float vehicleWidth)
{
	if (vehicleWidth > 0.0f)
	{
		Path path;
		const PathResult result = BuildVehiclePath(from, to, path, vehicleWidth, true);
		Msg("[RCBOT2] scan vehicle-route=%s partial=%d points=%zu direct-clip=%d\n",
			PathResultName(result), path.partial ? 1 : 0, path.points.size(),
			VehicleClipBlocks(from, to, vehicleWidth) ? 1 : 0);
		CTraceFilterWorldOnly filter;
		for (std::size_t i = 0; i < path.points.size(); ++i)
		{
			// Free room to the left/right of the travel direction at 16/40/72 above the point (world only).
			char rooms[160] = "";
			if (i > 0)
			{
				Vector dir = path.points[i] - path.points[i - 1];
				dir.z = 0.0f;
				if (dir.Length2D() > 1.0f)
				{
					dir /= dir.Length2D();
					const Vector left(-dir.y, dir.x, 0.0f);
					int used = 0;
					for (float h : {16.0f, 40.0f, 72.0f})
						for (int sideIndex = 0; sideIndex < 2; ++sideIndex)
						{
							const Vector base = path.points[i] + Vector(0, 0, h);
							Ray_t ray;
							ray.Init(base, base + (sideIndex == 0 ? left : left * -1.0f) * 400.0f);
							trace_t hit;
							enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
							used += snprintf(rooms + used, sizeof(rooms) - used, "%s%.0f", sideIndex == 0 ? " h=" : "/",
								hit.startsolid ? -1.0f : hit.fraction * 400.0f);
						}
				}
			}
			Msg("[RCBOT2] scan vehicle-point %zu (%.0f %.0f %.0f)%s\n", i, path.points[i].x, path.points[i].y, path.points[i].z, rooms);
		}
		return;
	}
	Path path;
	const PathResult result = BuildPath(from, to, path, nullptr);
	Msg("[RCBOT2] scan route=%s points=%zu areas=%zu\n", PathResultName(result), path.points.size(), path.areaIds.size());
	if (result != PathResult::SUCCESS)
	{
		CNavArea* start = path.startAreaId > 0 ? TheNavMesh->GetNavAreaByID(path.startAreaId) : nullptr;
		CNavArea* goal = path.goalAreaId > 0 ? TheNavMesh->GetNavAreaByID(path.goalAreaId) : nullptr;
		CNavArea* closest = nullptr;
		const bool plain = start != nullptr && goal != nullptr &&
			NavAreaBuildPath(start, goal, &to, ShortestPathCost(), &closest) && closest == goal;
		Msg("[RCBOT2] scan fail start_area=%d goal_area=%d comp=%d/%d goal_blocked=%d plain_path=%d closest=%d\n",
			path.startAreaId, path.goalAreaId, path.startComponent, path.goalComponent,
			goal != nullptr && goal->IsBlocked(TEAM_ANY) ? 1 : 0, plain ? 1 : 0,
			closest != nullptr ? static_cast<int>(closest->GetID()) : -1);
		for (int up = 0; start != nullptr && up < 2; ++up)
		{
			const NavLadderConnectVector* list = start->GetLadders(up ? CNavLadder::LADDER_UP : CNavLadder::LADDER_DOWN);
			FOR_EACH_VEC((*list), i)
			{
				const CNavLadder* ladder = (*list)[i].ladder;
				const CNavArea* top = ladder != nullptr ? ladder->m_topForwardArea : nullptr;
				Msg("[RCBOT2] scan fail ladder up=%d top_fwd=%d top_blocked=%d bottom=%d\n", up,
					top != nullptr ? static_cast<int>(top->GetID()) : -1, top != nullptr && top->IsBlocked(TEAM_ANY) ? 1 : 0,
					ladder != nullptr && ladder->m_bottomArea != nullptr ? static_cast<int>(ladder->m_bottomArea->GetID()) : -1);
			}
		}
	}
	for (std::size_t i = 0; i < path.areaIds.size() && i < 6; ++i)
	{
		const CNavArea* area = TheNavMesh->GetNavAreaByID(path.areaIds[i]);
		if (area == nullptr) continue;
		const Vector nw = area->GetCorner(NORTH_WEST), se = area->GetCorner(SOUTH_EAST);
		Msg("[RCBOT2] scan area=%u x=[%.0f %.0f] y=[%.0f %.0f] z=[%.0f %.0f] attr=0x%x\n", area->GetID(), nw.x, se.x, nw.y, se.y, nw.z, se.z, area->GetAttributes());
		Msg("[RCBOT2] scan area=%u cornerZ nw=%.0f ne=%.0f se=%.0f sw=%.0f\n", area->GetID(),
			nw.z, area->GetCorner(NORTH_EAST).z, se.z, area->GetCorner(SOUTH_WEST).z);
	}
	for (std::size_t i = 0; i < path.points.size() && i < 8; ++i)
		Msg("[RCBOT2] scan point=%zu (%.0f %.0f %.0f)\n", i, path.points[i].x, path.points[i].y, path.points[i].z);
	for (float z : {from.z + 12.0f, from.z + 24.0f, from.z + 48.0f})
	{
		Msg("[RCBOT2] scan grid z=%.0f xmin=%.0f step=%.0f\n", z, from.x - half, step);
		for (float y = from.y + half; y >= from.y - half; y -= step)
		{
			char line[200]; int col = 0;
			for (float x = from.x - half; x <= from.x + half && col < 199; x += step, ++col)
			{
				Ray_t ray; const Vector point(x, y, z);
				ray.Init(point, point, Vector(-16,-16,0), Vector(16,16,72));
				ScanFilter filter; trace_t hit;
				enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
				edict_t* edict = hit.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
				const char* name = edict != nullptr ? edict->GetClassName() : "";
				if (hit.startsolid && edict != nullptr && std::strcmp(name, "worldspawn") != 0)
					Msg("[RCBOT2] scan ent=%s at=(%.0f %.0f)\n", name, x, y);
				line[col] = !hit.startsolid ? '.' : (edict == nullptr || std::strcmp(name, "worldspawn") == 0 ? '#' : 'E');
			}
			line[col] = 0;
			Msg("[RCBOT2] scan y=%.0f %s\n", y, line);
		}
	}
}

bool IsPointInPathAreas(const Path &path, const Vector &point)
{
	if (TheNavMesh == nullptr || path.areaIds.empty())
		return true;

	for (const unsigned int areaId : path.areaIds)
	{
		CNavArea *area = TheNavMesh->GetNavAreaByID(areaId);
		if (area != nullptr && area->Contains(point))
			return true;
	}
	return false;
}

bool PointNearBuilding(const Vector &point, float pad)
{
	for (const BuildingBox& box : CollectSolidBuildings())
	{
		// The commander vehicle is the one driving there; it is not a site to keep clear of.
		if (std::strcmp(box.className, "emp_nf_commander") == 0 ||
			std::strcmp(box.className, "emp_imp_commander") == 0)
			continue;
		if (InPaddedBox(point, box, pad))
			return true;
	}
	return false;
}
}
