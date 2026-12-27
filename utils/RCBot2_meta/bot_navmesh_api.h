/* Minimal production-facing NavMesh path API for RCBot2. */
#ifndef __RCBOT_NAVMESH_API_H__
#define __RCBOT_NAVMESH_API_H__

#include <cstdint>
#include <vector>

#include "vector.h"

class CBot;
struct edict_t;

namespace RCBotNavMesh
{
enum class PathResult
{
	SUCCESS,
	NAVMESH_NOT_LOADED,
	START_AREA_NOT_FOUND,
	GOAL_AREA_NOT_FOUND,
	NO_PATH,
	VEHICLE_CLIP_BLOCKED,
};

struct Path
{
	std::vector<Vector> points;
	std::vector<unsigned int> areaIds;
	int startAreaId = -1;
	int goalAreaId = -1;
	int startComponent = -1;
	int goalComponent = -1;
	Vector walkGoal = Vector(0.0f, 0.0f, 0.0f);
	bool targetAboveWalkPlane = false;
	float length = 0.0f;
	bool partial = false;
	// Points reached by climbing a ladder (dismount at the top or foot at the
	// bottom); the follower looks at them so forward movement climbs.
	std::vector<Vector> ladderPoints;
	// Vehicle routes: tight-lane approach and entry points the driver must reach closely, without lookahead past them.
	std::vector<Vector> precisePoints;

	void clear()
	{
		ladderPoints.clear();
		precisePoints.clear();
		points.clear();
		areaIds.clear();
		startAreaId = -1;
		goalAreaId = -1;
		startComponent = -1;
		goalComponent = -1;
		walkGoal = Vector(0.0f, 0.0f, 0.0f);
		targetAboveWalkPlane = false;
		length = 0.0f;
		partial = false;
	}
};

const char *PathResultName(PathResult result);

void Initialize();
void LevelInit();
void Frame(bool simulating);
void LevelShutdown();
void Shutdown();

bool IsLoaded();
unsigned int GetAreaCount();
// Stable, pointer-free area identity for analysis. Returns -1 when no loaded
// mesh area is available at the position; does not run pathfinding.
int GetNearestAreaId(const Vector &position);
// Exact containing/underfoot area identity for transition observation. Unlike
// GetNearestAreaId this does not snap to a neighboring area; returns -1 when
// the position cannot be assigned reliably.
int GetAreaIdAtPosition(const Vector &position);
// Closest point on the nearest area within maxDistance; false when there is none.
bool ClosestPointOnMesh(const Vector &position, float maxDistance, Vector &out);
// Forbid one area link for path planning until the map changes.
// seconds > 0: only for that long (a closed door that may open later).
// learned=false: refresh of a known block, does not count as new knowledge (BlockGeneration).
void BlockEdge(unsigned fromAreaId, unsigned toAreaId, float seconds = 0.0f, bool learned = true);
// Blocks the link leaving the path area closest to position (within 64).
bool BlockEdgeNearestOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId, float seconds = 0.0f);
// The link leaving the path area closest to position (within 64), without blocking it.
bool NearestEdgeOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId);
// Links out of the area that are open now (not blocked, timed block expired), not counting exceptTo.
int OpenExitCount(unsigned areaId, unsigned exceptToAreaId);
// Soft infantry-only penalty for a link temporarily blocked by a vehicle:
// discourages infantry from re-entering the link without causing no-path or
// affecting vehicle routing.
void BlockInfantryEdge(unsigned fromAreaId, unsigned toAreaId, float seconds = 15.0f);
bool BlockInfantryEdgeNearestOnPath(const Vector &position, const std::vector<unsigned int> &areaIds,
	unsigned &fromAreaId, unsigned &toAreaId, float seconds = 15.0f);
// Etappe C2: Proof-based observed infantry stuck edge block. Marks (fromAreaId -> toAreaId)
// as observed-blocked for infantry ONLY when a budgeted local graph detour to toAreaId exists
// without using that edge. Returns true iff a local detour was proven and the edge is active.
bool TryBlockObservedInfantryEdge(unsigned fromAreaId, unsigned toAreaId, float seconds = 0.0f,
	std::size_t *outDetourNodes = nullptr, std::size_t *outDetourEdges = nullptr);
// Blocks every area link whose line between the area centres passes through the box
// (a closed door covers several links). Returns how many links were blocked.
// keepFromArea >= 0: links leaving that area stay open (the bot stands in it, TODO 8.1a).
// infantryOnly=true: when seconds <= 0, stores links in infantry-only permanent blocks so
// low infantry curbs (< 20 HU) never shut down wide vehicle base gates.
int BlockEdgesThroughBox(const Vector &mins, const Vector &maxs, float seconds, bool learned = true,
	const Vector *keepEscapeFrom = nullptr, int keepFromArea = -1, bool infantryOnly = false,
	bool keepLastExit = true);
// True when the navmesh area at point is too narrow (or prop-choked) for a vehicle of width.
bool IsVehicleAreaNarrowAt(const Vector &point, float width);
// Links of areas under the box whose shared edge lies behind it, seen from 'from'.
int BlockEdgesBehindBox(const Vector &from, const Vector &mins, const Vector &maxs, float seconds,
	bool keepLastExit = true, int keepFromArea = -1);
// True iff edict is a built, solid emp_eng_map_brush or emp_eng_map_model (unbuilt holograms return false).
bool IsBuiltEmpiresMapObject(edict_t *edict);
// Highest engineer wall top where a player hull stopped at hullAt lands after a jump along dir; -1e9 = none.
float EngineerWallTopAhead(const Vector &hullAt, const Vector &dir, float feetZ);
float EngineerWallHeight(edict_t *edict); // collision top above the ground, < 0 unknown
bool IsSolidTallEngineerWall(edict_t *edict, bool forVehicle = false); // rcbot_empires_nav_wall_detour
// Directionally blocks ground links that hit a steep face of a built map brush (e.g. outer face
// of a built Crossroads one-way base ramp), leaving gentle exit ramps and bridges open.
int BlockSteepBrushEdges(edict_t *brush, const Vector &mins, const Vector &maxs, float seconds, bool learned = false);
// Blocks links onto navmesh areas that float over an UNBUILT map brush (e.g. emp_mvalley
// dam ramps or as_escort bridges before an engineer builds them), while leaving flat road
// areas under unbuilt Crossroads gate ramps open.
int BlockUnsupportedBrushEdges(const Vector &mins, const Vector &maxs, float seconds, bool learned = false);
// Etappe B3: Tracks unbuilt emp_eng_map_brush entities currently blocking unsupported navmesh
// areas and immediately unblocks timed edges + bumps BlockGeneration() when one finishes building.
void SetMapBrushUnbuiltBlocked(int entIndex, bool blocked);
bool IsMapBrushUnbuiltBlocked(int entIndex);
int ClearTimedBlocksInBox(const Vector &mins, const Vector &maxs);
void NotifyMapBrushBuilt(edict_t *brush);
// Clears timed doorway edge blocks and unconditionally bumps BlockGeneration() + vehicle
// world epoch whenever an input-only door, func_movelinear gate, or lock brush opens/disappears.
void NotifyGateOpened(const Vector &prevMins, const Vector &prevMaxs);
// Team-only no-go circles (2D), e.g. hostile MG turret ranges: routes of that team's
// bots strongly avoid entering an area whose centre lies inside any active circle
// (leaving stays allowed). radius <= 0 / count == 0 clears them. Cleared with the map.
constexpr int kMaxTeamDangerCircles = 4;
void SetTeamDangerCircle(int team, const Vector &center, float radius);
void SetTeamDangerCircles(int team, const Vector *centers, const float *radii, int count);
// Team hot zones (TODO 8.1, team director): soft cost, entering costs kHotZoneEnter and every unit inside
// kHotZoneFactor more, so routes detour or cross on the shortest way. count 0 clears. Cleared with the map.
constexpr int kMaxTeamHotZones = 4;
void SetTeamHotZones(int team, const Vector *centers, const float *radii, int count);
// Team vehicle danger zones (TODO 28c): soft extra cost for BuildVehiclePath() near destroyed own vehicles
// and known enemy turrets (fair intel). Never blocks edges. count 0 clears. Cleared with the map.
constexpr int kMaxTeamVehicleDangerZones = 24;
void SetTeamVehicleDangerZones(int team, const Vector *centers, const float *radii, const float *weights, int count);
// A drop link ends under solid floor: forbid every link from areas on this floor
// (within radius of floorPoint) down to areas under the same spot. Returns the count.
int BlockDropsUnderFloor(const Vector &floorPoint, float radius);
// Grows with every BlockEdge call: a changed count means routes may differ now.
unsigned BlockGeneration();
void ClearBlockedEdges();
PathResult BuildPath(const Vector &from, const Vector &to, Path &path,
	CBot* observer = nullptr);
bool CanReachComponent(const Vector &from, const Vector &to);
bool IsPointInPathAreas(const Path &path, const Vector &point);
// True if point lies within pad (2D) of a building's collision box; commander vehicles are ignored.
bool PointNearBuilding(const Vector &point, float pad);
// Route for a vehicle of the given width: no ladders, jumps or crouch areas,
// small steps only, narrow links expensive, portal points kept off the edges.
// allowPartial: with no full path, return the way to the reachable area nearest the goal
// (only if that is clearly closer than the start); path.partial is then set.
// maxWaterDepth: deepest water over the area floor the vehicle may drive through (body centre dry).
// drivenVehicle: exclude the vehicle itself from the building detour checks.
// maxClimbDeg: no climbing into areas steeper than this (0 = no limit; commander CV, 9.8).
// requiredHeight: chassis hull+turret+pad vertical clearance above floor (0 = ignore ceiling height).
PathResult BuildVehiclePath(const Vector &from, const Vector &to, Path &path, float width,
	bool allowPartial = false, float maxWaterDepth = 32.0f, const edict_t* drivenVehicle = nullptr,
	float maxClimbDeg = 0.0f, float requiredHeight = 0.0f);
// Vehicle distance field toward goal (TODO 27): one reverse Dijkstra per slot (team), rebuilt when the goal moved
// > 500, the width changed or it is older than maxAge. aim = the area centre about `lead` along the cheapest
// vehicle way from `from` (or goal if nearer). False without mesh or when `from` cannot reach the goal.
bool VehicleFieldLeg(int slot, const Vector& goal, const Vector& from, float lead, float width, float maxAge, Vector& aim);
// Closes the path link the vehicle is stuck on, for vehicles only. Returns its
// index in areaIds or -1. When minBlockedHeight > 0, only vehicles requiring at least
// that vertical clearance are blocked (shorter chassis such as Jeeps keep passing).
int BlockVehicleEdgeAt(const Vector &position, const std::vector<unsigned int> &areaIds, float seconds,
	float minBlockedHeight = 0.0f);
// Drops height-scoped (overhang) vehicle blocks whose source area lies within radius. Returns how many.
int ReleaseVehicleHeightBlocksNear(const Vector& position, float radius);
bool HasBlockedVehicleEdgeOnAreas(const std::vector<unsigned int> &areaIds, float requiredHeight = 0.0f);
// Composite 64-bit world obstacle/gate/clip/block epoch for vehicle pad-skip & replan invalidation.
std::uint64_t VehicleNavWorldEpoch();
// Wave 4A (TODO 76): true when spot sits inside tree/foliage clutter or too close to a solid tree trunk.
bool IsVehicleParkSpotClutteredByTrees(const Vector& spot, float vehicleWidth);
// Wave 4B: static precomputed vehicle clearance (0..450 HU) at the nav area nearest point (450 if unknown).
float VehicleClearanceAt(const Vector& point, float maxZDiff = 140.0f);

struct GroundSample
{
	unsigned areaId;
	Vector origin;
};
struct LocalGroundSamples
{
	bool available = false;
	bool truncated = false;
	unsigned cellsInspected = 0;
	unsigned entriesInspected = 0;
	unsigned areasInspected = 0;
	std::vector<GroundSample> samples;
};
// Ground points on the areas nearest `origin`. Keeps at most maxAreas areas.
LocalGroundSamples CollectLocalGroundSamples(const Vector& origin, float radius,
	unsigned maxCells, unsigned maxEntries, unsigned maxAreas);
bool VehicleClipBlocks(const Vector& from, const Vector& to, float width);
void DebugNavScan(const Vector& from, const Vector& to, float half, float step, float vehicleWidth = 0.0f);
}

// Wave 2 wall handler bridges (implemented in bot_empires_deployables.cpp / bot_empires_engineer.cpp).
bool EmpiresBotIsBuildingWall(const CBot* bot, const edict_t* wallEdict);
bool EmpiresBotIsClearingWreck(const CBot* bot, const edict_t* vehicle);
void EmpiresNotifyBlockedEnemyWall(CBot* bot, edict_t* wallEdict);

#endif
