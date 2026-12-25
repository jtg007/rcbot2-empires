// How long a stuck bot may block the mesh link it hit (SDK-free, unit test:
// scripts/run_nav_stuck_block_tests.sh).
//
// A stuck on world geometry blocks the link for every bot until the map changes. Three stucks of a
// wedged BE engineer beside a prop hole on emp_crossroads (run 20261128-134309, area 30083 at
// (4068 12270)) blocked all three exits of the area it stood in, one by one; from then every route
// from there failed (195 no-path in 5 min, goal-roam, build, commander seat) and the bot stood for the
// rest of the match. The last open exit of the bot's own area is therefore blocked only for a while
// (rcbot_empires_nav_keep_last_exit), so the bot can try it again or another way later.
#ifndef BOT_NAVMESH_STUCK_BLOCK_H
#define BOT_NAVMESH_STUCK_BLOCK_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace RCBotNavStuckBlock
{

constexpr float kLastExitBlockSeconds = 60.0f;

// requestedSeconds: 0 = until the map changes, > 0 = timed. otherOpenExits: links out of the area
// that are still open besides the one being blocked.
inline float StuckBlockSeconds(float requestedSeconds, int otherOpenExits, bool keepLastExit)
{
	if (!keepLastExit || requestedSeconds > 0.0f || otherOpenExits > 0)
		return requestedSeconds;
	return kLastExitBlockSeconds;
}

// After a last-exit block the bot usually stands on a small area whose only link runs into a wall
// (emp_crossroads (2006 9546), run 20261128-142753: area 22379, its one exit through a diagonal wall,
// re-blocked every 60 s). Escalate like a player: walk straight to another nearby area that still
// has open exits; with no such spot, or after the third last-exit at the same spot, respawn.
enum class LastExitAction
{
	ESCAPE,  // stage 2: walk to the escape point
	RESPAWN, // stage 3: self-respawn (60 s cooldown)
	WAIT     // respawn wanted but on cooldown: keep the timed block only
};
constexpr int kLastExitRespawnCount = 3;     // last-exit triggers at one spot before respawning
constexpr float kLastExitSpotRadius = 48.0f; // same spot
constexpr float kLastExitSpotWindow = 180.0f; // seconds that count as the same episode

inline LastExitAction DecideLastExit(int countAtSpot, bool escapeFound, bool respawnAllowed)
{
	if (escapeFound && countAtSpot < kLastExitRespawnCount)
		return LastExitAction::ESCAPE;
	return respawnAllowed ? LastExitAction::RESPAWN : LastExitAction::WAIT;
}

// Guard against BlockEdgesThroughBox() turning an infantry steep-curb hit into a permanent
// 0-exit island (emp_crossroads 20261209-145403: #2 at NF East Gate (3735 -4951) and #10 at
// NF West Gate (-3819 -5087) hit a low 63-deg curb, steep-block sealed 14-15 links including
// the bot's own area, and last-exit suicided both bots on count=1).
// When the bot's escape origin lies inside the block box itself, SegmentCrossesBox(escape, portal)
// is trivially true for every portal in every direction; skip portals that lead away from the box
// center (or when escape is virtually coincident with the box center).
inline bool ShouldSkipBoxEdgeForEscapePoint(bool escapeInBox, float escapeX, float escapeY,
	float boxMidX, float boxMidY, float portalX, float portalY)
{
	if (!escapeInBox)
		return false;
	const float bx = boxMidX - escapeX;
	const float by = boxMidY - escapeY;
	if (bx * bx + by * by < 1.0f)
		return true;
	const float px = portalX - escapeX;
	const float py = portalY - escapeY;
	return (px * bx + py * by) <= 0.0f;
}

// Never allow a permanent infantry-only box block (steep curb) to seal the last remaining open
// exit of any nav area when keepLastExit is active.
inline bool ShouldKeepLastExitOnPermanentInfantryBoxBlock(bool infantryOnly, float seconds,
	bool keepLastExit, int otherOpenExits)
{
	return infantryOnly && seconds <= 0.0f && keepLastExit && otherOpenExits <= 0;
}

// Blocker 2B (Palmbay 20261216-154547): Extend the last-exit guard to timed box blocks too
// (e.g. emp_eng_walls 60 s door-closed block sealing all 43 links around areas 55351 & 119706,
// trapping bots inside a self-inflicted 0-exit island and causing no-path-trap-respawn suicides).
inline bool ShouldKeepLastExitOnBoxBlock(bool keepLastExit, int otherOpenExits)
{
	return keepLastExit && otherOpenExits <= 0;
}

// Plans that keep failing with no-path from one spot (as_escort 20261204-163417: #10 at (2677 2880), three
// learned blocks around area 1007, 3 min without a route while other exits still counted as open).
// Returns true when the spot should be checked for a trap; the caller then plans to points nearby.
constexpr int kNoPathTrapCount = 3;
constexpr float kNoPathTrapSeconds = 15.0f;
struct NoPathTrap
{
	float x = 0.0f, y = 0.0f;
	float since = -1000.0f, last = -1000.0f;
	int count = 0;

	bool fail(float px, float py, float now)
	{
		const float dx = px - x, dy = py - y;
		if (count == 0 || now < last || now - last > 60.0f ||
			dx * dx + dy * dy > kLastExitSpotRadius * kLastExitSpotRadius)
		{
			x = px;
			y = py;
			since = now;
			count = 0;
		}
		last = now;
		++count;
		return count >= kNoPathTrapCount && now - since >= kNoPathTrapSeconds;
	}
	void reset() { count = 0; }
};

// Does a hull standing at planeZ (feet) share height with an obstacle box? Comparing the feet alone skipped boxes
// that start above them: after its first drive the NF Commander vehicle's bounds begin 64 above the ground, below
// head height, so no detour was planned (crossroads 20261204-133132, 20261204-134708: 27 stalls each).
constexpr float kHullHeight = 72.0f;
inline bool HullSharesBoxHeight(float planeZ, float boxMinZ, float boxMaxZ)
{
	return planeZ + kHullHeight >= boxMinZ && planeZ <= boxMaxZ;
}

// A bot on foot whose hull starts inside a vehicle at both trace heights is embedded in it, not
// blocked by it (palmbay 20261128-145417: NF engineer #8 280 s inside its own CV hull,
// navmesh-stuck-trace start_solid=1 hit=emp_nf_commander at lift 2 and 20, on_ground=1). No other
// stuck branch saw it: no block, no stall-escalate, the geometry respawn wants on_ground=0.
inline bool IsCommanderVehicleClass(const char* name)
{
	return name != nullptr && (std::strcmp(name, "emp_nf_commander") == 0 ||
		std::strcmp(name, "emp_imp_commander") == 0);
}

inline bool IsEmbeddingVehicleClass(const char* name)
{
	return name != nullptr && (IsCommanderVehicleClass(name) || std::strcmp(name, "emp_vehicle") == 0);
}

inline bool IsVehicleEmbedded(bool lowStartSolidInVehicle, bool highStartSolidInVehicle, bool onFoot)
{
	return lowStartSolidInVehicle && highStartSolidInVehicle && onFoot;
}

enum class VehicleEmbeddedAction
{
	ESCAPE,  // stage 2: walk out along the vehicle axis
	RESPAWN, // stage 3: self-respawn (60 s cooldown)
	WAIT,    // respawn wanted but on cooldown
	NONE     // no way out found yet, keep counting
};
constexpr int kVehicleEmbeddedRespawnCount = 3;         // embedded stucks in one vehicle before respawning
constexpr float kVehicleEmbeddedEpisodeWindow = 30.0f;  // max seconds between stucks of one episode (~6 s apart)

inline VehicleEmbeddedAction DecideVehicleEmbedded(int countAtSpot, bool escapeFound, bool respawnAllowed)
{
	if (countAtSpot >= kVehicleEmbeddedRespawnCount)
		return respawnAllowed ? VehicleEmbeddedAction::RESPAWN : VehicleEmbeddedAction::WAIT;
	return escapeFound ? VehicleEmbeddedAction::ESCAPE : VehicleEmbeddedAction::NONE;
}

// Wave 2: 4-Stage Engineer Wall Handler (SDK-free so it is unit-tested offline).
//   Stage 1: low/unbuilt emp_eng_wall* (19-66 HU above bot feet) -> targeted crouch-jump (+jump + +duck).
//            The game allows 68: jump 42 (CheckJumpButton 0x3f56a0) + feet lift 26 (hull 72 -> 46 in the air).
//   Stage 2: solid tall emp_eng_wall* (> 64 HU above the ground, finished OR unfinished) -> detour around it,
//            explicitly exempting the wall entity(s) that this specific engineer is actively building/repairing.
//   Stage 3: walled-off by a solid enemy wall with no short detour -> local breach target for
//            explosive/deconstruct roles (Grenadier RPG/Mortar/Mine, Engineer Seismic/Deconstruct, Vehicles);
//            rifle classes (Scout/Rifleman) NEVER fire bullets at walls.
constexpr float kWallStepMaxHeight = 18.0f;
constexpr float kWallCrouchJumpMinHeight = 19.0f;
constexpr float kWallCrouchJumpMaxHeight = 66.0f;
constexpr float kWallDetourMinHeight = 64.0f; // just below the jump limit; measured from the lower side of the wall

enum class WallObstacleClass
{
	NONE = 0,     // <= 18 HU (normal step-up) or non-blocking
	CROUCH_JUMP,  // 19..66 HU above bot feet -> +jump + +duck
	SOLID_DETOUR  // > 66 HU -> detour / breach
};

inline bool IsEngineerWallClass(const char* name)
{
	return name != nullptr && std::strncmp(name, "emp_eng_wall", 12) == 0;
}

inline bool IsPhysicsOrDynamicPropClass(const char* name)
{
	return name != nullptr &&
		(std::strncmp(name, "prop_physics", 12) == 0 ||
		 std::strncmp(name, "prop_dynamic", 12) == 0);
}

// BlockEdgesBehindBox was built for wide func_door/prop_door gates spanning half of a giant nav
// area (as_escort gate 228). On clustered engineer walls around a refinery (emp_eng_walls) or
// indoor furniture props (emp_boohouse_b1 tables, chairs, benches), blocking all portals "behind"
// the obstacle AABB seals adjacent walkways and doorways.
inline bool ShouldUseBehindBoxBlockForObstacle(const char* className)
{
	return !IsEngineerWallClass(className) && !IsPhysicsOrDynamicPropClass(className);
}

// A low immovable stepping prop (e.g. emp_boohouse_b1 pi_bench.mdl in front of a +63 HU window sill)
// hit at foot level while climbing to an elevated waypoint is part of the jump-up traversal, not a
// closed door barrier; box-blocking it seals the jump-up bridge link for 60 s.
inline bool ShouldSkipPropBoxBlockOnLedgeClimb(const char* hitClassName, float targetRiseDz,
	float propTopAboveFeet)
{
	return IsPhysicsOrDynamicPropClass(hitClassName) &&
		targetRiseDz > kWallStepMaxHeight &&
		propTopAboveFeet <= kWallCrouchJumpMaxHeight;
}

inline WallObstacleClass ClassifyWallHeight(float wallTopAboveFeet)
{
	if (wallTopAboveFeet > kWallCrouchJumpMaxHeight)
		return WallObstacleClass::SOLID_DETOUR;
	if (wallTopAboveFeet >= kWallCrouchJumpMinHeight)
		return WallObstacleClass::CROUCH_JUMP;
	return WallObstacleClass::NONE;
}

inline bool ShouldDetourEngineerWall(bool wallDetourCvar, bool isSolid, float wallHeight,
	bool botActivelyBuildingThisWall, bool isVehicle)
{
	if (!wallDetourCvar || !isSolid || botActivelyBuildingThisWall)
		return false;
	if (isVehicle)
		return wallHeight > kWallStepMaxHeight;
	return wallHeight > kWallDetourMinHeight;
}

enum class WallBreachRole
{
	NONE = 0,        // Scout (0), Rifleman (1): never shoot bullets at walls
	GRENADIER_BLAST, // Grenadier (2): RPG / Mortar / Mine
	ENGINEER_BREACH, // Engineer (3): Seismic / Kit Deconstruct
	VEHICLE_BREACH   // Vehicle: cannon / HE / anti-structure weapon
};

inline WallBreachRole ClassifyWallBreachRole(int classId, bool inVehicle)
{
	if (inVehicle)
		return WallBreachRole::VEHICLE_BREACH;
	if (classId == 2)
		return WallBreachRole::GRENADIER_BLAST;
	if (classId == 3)
		return WallBreachRole::ENGINEER_BREACH;
	return WallBreachRole::NONE;
}

inline bool ShouldTriggerWallBreach(bool isEnemyWall, bool wallSolidTall, bool hasShortDetour,
	WallBreachRole role)
{
	return isEnemyWall && wallSolidTall && !hasShortDetour && role != WallBreachRole::NONE;
}

// Unified non-player-solid entity filter for infantry horizontal AND vertical stuck traces.
// Previously, vertical floor/ceiling stuck traces only skipped self and players, so standing inside
// a vehicle-only func_vehicleclip on emp_mvalley (20261208-133439 #6 at (-7797 -1802 -4913)) produced
// start_solid=1 hit=func_vehicleclip and suppressed buried-waypoint floor blocking for 490 s.
inline bool IsNonPlayerSolidStuckClass(const char* name, bool isBuiltMapObject)
{
	if (name == nullptr)
		return false;
	if ((std::strcmp(name, "emp_eng_map_brush") == 0 || std::strcmp(name, "emp_eng_map_model") == 0) &&
		!isBuiltMapObject)
		return true;
	return std::strcmp(name, "emp_eng_restrict") == 0 ||
		std::strcmp(name, "emp_comm_restrict") == 0 ||
		std::strcmp(name, "emp_building_vehicle_physbox") == 0 ||
		std::strcmp(name, "emp_resource_point") == 0 ||
		std::strcmp(name, "func_vehicleclip") == 0 ||
		std::strcmp(name, "player") == 0;
}

enum class BuriedFloorOutcome
{
	NONE = 0,
	BUILDING_BLOCKED,
	WORLD_FLOOR_BLOCKED
};

// Classifies a stuck step whose target lies directly below the bot's feet through solid ground or
// a building roof/floor (e.g. emp_mvalley #6: drop=50 HU, dist2d=5.1 HU). Once non-player-solid
// volumes have been filtered from the downward player-hull trace, BOTH fraction < 1.0 AND startsolid
// mean the bot cannot drop through the floor to reach the buried waypoint.
inline BuriedFloorOutcome ClassifyBuriedFloorStuck(float dropZ, float dist2d, float belowPointReach,
	bool traceStartSolid, float traceFraction, const char* hitClassName)
{
	if (dropZ <= belowPointReach || dist2d >= 64.0f)
		return BuriedFloorOutcome::NONE;
	if (!traceStartSolid && traceFraction >= 1.0f)
		return BuriedFloorOutcome::NONE;
	if (hitClassName != nullptr && std::strncmp(hitClassName, "emp_building", 12) == 0)
		return BuriedFloorOutcome::BUILDING_BLOCKED;
	if (IsEngineerWallClass(hitClassName))
		return BuriedFloorOutcome::NONE;
	return BuriedFloorOutcome::WORLD_FLOOR_BLOCKED;
}

// When a detour start overlaps a building's widened detour hull (startOverlaps == true), the first
// leg from actualEntry to startCell must NEVER cross a solid wall or interior baffle of ANY solid
// building (previously only emp_eng_walls was checked, letting emp_building_imp_barracks pick a
// startCell on the far side of its interior partition wall: emp_coast 20261208-141000 #29, 360 s).
inline bool ShouldCheckDetourStartWallCrossing(const char* className)
{
	return className != nullptr && className[0] != '\0';
}

// Tests whether a navigation goal genuinely belongs to a blocking building in its rotated local OBB
// (instead of the oversized world AABB + 150 HU pad, which misclassified the BE CV parked outside a
// rotated BE barracks on emp_coast (20261208-141000 #29) as goal_at_building=1).
inline bool IsGoalAtRotatedBuildingObb(float goalX, float goalY,
	float orgX, float orgY, float yawDeg,
	float obbMinX, float obbMaxX, float obbMinY, float obbMaxY,
	float padXY = 80.0f)
{
	if (obbMaxX <= obbMinX || obbMaxY <= obbMinY)
		return false;
	const float rad = yawDeg * 0.017453292519943295f;
	const float cs = std::cos(rad);
	const float sn = std::sin(rad);
	const float dx = goalX - orgX;
	const float dy = goalY - orgY;
	const float lx = dx * cs + dy * sn;
	const float ly = -dx * sn + dy * cs;
	return lx >= obbMinX - padXY && lx <= obbMaxX + padXY &&
		ly >= obbMinY - padXY && ly <= obbMaxY + padXY;
}

// Etappe C2: Proof-based infantry edge blocking with emergency fallback pass.
// Before blocking an observed infantry stuck edge (from -> to), verify with a
// tightly budgeted local BFS (excluding the candidate edge) that a valid local
// detour to `to` still exists. Sole exits of rooms or narrow alleys are never
// blocked. If a previously proven detour later closes (closed door or new
// building), infantry A* Pass 2 may reuse observed-blocked edges at a steep
// penalty instead of freezing the bot with NO_PATH. Hard physical blocks
// (buried floors / drops under floor / ceilings) stay strictly forbidden.
constexpr std::size_t kInfantryDetourMaxNodes = 32;
constexpr std::size_t kInfantryDetourMaxEdges = 128;
constexpr float kObservedInfantryFallbackPenalty = 12000.0f;

struct DetourProofResult
{
	bool hasDetour = false;
	std::size_t nodesExpanded = 0;
	std::size_t edgesExamined = 0;
};

struct ObservedInfantryEdgeKey
{
	unsigned from = 0;
	unsigned to = 0;

	bool operator==(const ObservedInfantryEdgeKey& rhs) const
	{
		return from == rhs.from && to == rhs.to;
	}
};

struct ObservedInfantryEdgeKeyHash
{
	std::size_t operator()(const ObservedInfantryEdgeKey& k) const
	{
		const std::size_t h1 = static_cast<std::size_t>(k.from) * 2654435761u;
		const std::size_t h2 = static_cast<std::size_t>(k.to);
		return h1 ^ (h2 + 0x9e3779b9u + (h1 << 6) + (h1 >> 2));
	}
};

enum class ObservedEdgePolicy
{
	STRICT_BLOCK = 0,      // Pass 1: observed-blocked infantry edges are forbidden
	EMERGENCY_PENALTY = 1  // Pass 2: observed-blocked infantry edges allowed at steep penalty
};

// Fixed-budget local BFS checking whether `toAreaId` is still reachable from
// `fromAreaId` without traversing `(fromAreaId -> toAreaId)`.
// `forEachNeighbor(areaId, visitNeighbor)` calls `visitNeighbor(neighborId)`
// for each currently open outgoing infantry link and stops if it returns false.
template<typename ForEachNeighborFn>
inline DetourProofResult HasLocalInfantryDetour(
	unsigned fromAreaId,
	unsigned toAreaId,
	ForEachNeighborFn&& forEachNeighbor,
	std::size_t maxNodes = kInfantryDetourMaxNodes,
	std::size_t maxEdges = kInfantryDetourMaxEdges)
{
	DetourProofResult res;
	if (fromAreaId == toAreaId || maxNodes == 0 || maxEdges == 0)
		return res;

	std::vector<unsigned> queue;
	queue.reserve((std::min)(maxNodes, static_cast<std::size_t>(64)));
	std::unordered_set<unsigned> visited;
	visited.reserve((std::min)(maxNodes * 2, static_cast<std::size_t>(128)));

	queue.push_back(fromAreaId);
	visited.insert(fromAreaId);

	for (std::size_t head = 0; head < queue.size() && res.nodesExpanded < maxNodes && !res.hasDetour; ++head)
	{
		const unsigned cur = queue[head];
		++res.nodesExpanded;
		forEachNeighbor(cur, [&](unsigned next) -> bool
		{
			if (res.hasDetour || res.edgesExamined >= maxEdges)
				return false;
			if (cur == fromAreaId && next == toAreaId)
				return true;
			++res.edgesExamined;
			if (next == toAreaId)
			{
				res.hasDetour = true;
				return false;
			}
			if (visited.size() < maxNodes && visited.insert(next).second)
				queue.push_back(next);
			return res.edgesExamined < maxEdges;
		});
	}
	return res;
}

inline bool ShouldRunObservedInfantryFallbackPass(bool pass1Succeeded, bool pass1HitObservedBlock)
{
	return !pass1Succeeded && pass1HitObservedBlock;
}

struct ObservedInfantryEdgeRegistry
{
	std::uint64_t syncedMeshRevision = 0;
	// expireAt <= 0.0f: active until level/mesh revision change.
	// expireAt > 0.0f: active while now < expireAt.
	std::unordered_map<ObservedInfantryEdgeKey, float, ObservedInfantryEdgeKeyHash> edges;

	void Clear()
	{
		edges.clear();
	}

	bool SyncToMeshRevision(std::uint64_t meshRevision)
	{
		if (meshRevision == syncedMeshRevision)
			return false;
		syncedMeshRevision = meshRevision;
		edges.clear();
		return true;
	}

	void ResetForLevel(std::uint64_t initialMeshRevision = 0)
	{
		syncedMeshRevision = initialMeshRevision;
		edges.clear();
	}

	bool Empty() const
	{
		return edges.empty();
	}

	std::size_t Size() const
	{
		return edges.size();
	}

	bool IsActive(unsigned fromAreaId, unsigned toAreaId, float now) const
	{
		const auto it = edges.find({fromAreaId, toAreaId});
		if (it == edges.end())
			return false;
		return it->second <= 0.0f || now < it->second;
	}

	float EdgeCost(unsigned fromAreaId, unsigned toAreaId, float now, ObservedEdgePolicy policy,
		bool* outHitObserved = nullptr, bool* outHitTimed = nullptr) const
	{
		const auto it = edges.find({fromAreaId, toAreaId});
		if (it == edges.end())
			return 0.0f;
		const bool isTimed = it->second > 0.0f;
		if (isTimed && now >= it->second)
			return 0.0f;
		if (outHitObserved != nullptr)
			*outHitObserved = true;
		if (isTimed && outHitTimed != nullptr)
			*outHitTimed = true;
		if (policy == ObservedEdgePolicy::STRICT_BLOCK)
			return -1.0f;
		return kObservedInfantryFallbackPenalty;
	}

	template<typename ForEachNeighborFn>
	DetourProofResult TryBlockWithDetourProof(
		unsigned fromAreaId,
		unsigned toAreaId,
		float seconds,
		float now,
		ForEachNeighborFn&& forEachNeighbor,
		bool* outNewlyBlocked = nullptr,
		std::size_t maxNodes = kInfantryDetourMaxNodes,
		std::size_t maxEdges = kInfantryDetourMaxEdges)
	{
		if (outNewlyBlocked != nullptr)
			*outNewlyBlocked = false;
		const DetourProofResult proof = HasLocalInfantryDetour(
			fromAreaId, toAreaId, std::forward<ForEachNeighborFn>(forEachNeighbor), maxNodes, maxEdges);
		if (!proof.hasDetour)
			return proof;

		const ObservedInfantryEdgeKey key{fromAreaId, toAreaId};
		const float expireAt = seconds > 0.0f ? (now + seconds) : 0.0f;
		const auto it = edges.find(key);
		if (it == edges.end())
		{
			edges.emplace(key, expireAt);
			if (outNewlyBlocked != nullptr)
				*outNewlyBlocked = true;
		}
		else if (it->second > 0.0f && (expireAt <= 0.0f || expireAt > it->second))
		{
			it->second = expireAt;
			if (outNewlyBlocked != nullptr)
				*outNewlyBlocked = true;
		}
		return proof;
	}
};

// TODO 54: Ramp / walkable incline navigation safety.
// Source Engine treats surfaces with normalZ >= 0.70 (sv_walkable_normal) as walkable floors/ramps.
// A horizontal stuck-trace sweeping into an ascending ramp floor MUST NOT classify it as a solid
// wall, and steep-curb box blocks on ramps or during ally jostling MUST NOT permanently seal a ramp.
constexpr float kWalkableSlopeNormalZ = 0.70f;
constexpr float kRampSteepBlockSeconds = 30.0f;
constexpr float kRampAllyConflictRadius = 72.0f;

inline bool IsWalkableRampSurface(float normalZ)
{
	return normalZ >= kWalkableSlopeNormalZ;
}

inline bool IsWalkableRampIncline(float botZ, float targetZ, float dist2D)
{
	if (dist2D < 12.0f)
		return false;
	const float dz = std::fabs(targetZ - botZ);
	if (dz < 10.0f)
		return false;
	return (dz / dist2D) <= 1.05f;
}

inline bool ShouldSuppressSteepBlockForRampOrAlly(bool allyConflictNear, bool onWalkableRampIncline,
	int repeatHitsAtSpot)
{
	if (allyConflictNear)
		return true;
	return onWalkableRampIncline && repeatHitsAtSpot < 2;
}

inline float SteepBlockDurationSeconds(bool onWalkableRampIncline)
{
	return onWalkableRampIncline ? kRampSteepBlockSeconds : 0.0f;
}

} // namespace RCBotNavStuckBlock

#endif // BOT_NAVMESH_STUCK_BLOCK_H
