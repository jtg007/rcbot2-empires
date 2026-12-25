#include "bot_navmesh_provider.h"
#include "bot_navmesh_perf_logic.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "bot.h"
#include "bot_empires.h"
#include "bot_empires_doors.h"
#include "bot_empires_look_logic.h"
#include "bot_empires_telemetry.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_navmesh_api.h"
#include "bot_navmesh_stuck_block.h"
#include "in_buttons.h"
#include "bot_cvars.h"
#include "iplayerinfo.h"

extern IServerGameEnts* servergameents;
extern IVEngineServer* engine;
extern IServerPluginHelpers* helpers;
extern IPlayerInfoManager* playerinfomanager;

namespace
{
constexpr float kGoalTolerance = 64.0f;
constexpr float kStepHeight = 18.0f;
constexpr float kBelowPointReach = 48.0f;

struct Route
{
	CBot* bot = nullptr;
	bool active = false;
	float lastJump = -100.0f;
	float crouchJumpUntil = 0.0f; // Wave 2 (Stufe 1): hold +duck through low-wall crouch-jump apex
	float lastSwimLog = -100.0f;
	bool ladderAligned = false; // swimming: lined up in front of the ladder
	int jumps = 0;
	float lastDoorUse = -100.0f;
	std::uint64_t intentId = 0;
	std::uint64_t attemptId = 0;
	int goalId = -1;
	Vector goal = vec3_origin;
	RCBotNavMesh::Path path;
	Vector escapeTarget = vec3_origin;
	float escapeUntil = 0.0f;
	std::size_t point = 0;
	std::size_t transitionAreaIndex = 0;
	int lastObservedArea = -1;
};

Route s_routes[RCBOT_MAXPLAYERS];

// TODO K2: step off a building lip after a stuck (outlives resetRoute, the next route starts at once).
// Also tracks repeated immobile airborne/solid geometry wedges at the exact same spot for stage-3 respawn.
struct LipEscape
{
	float until = 0.0f;
	Vector to = vec3_origin;
	bool duck = false;
	Vector wedgedOrigin = vec3_origin;
	int wedgedCount = 0;
	float wedgedLastAt = -100.0f;
	float lastRespawnAt = -100.0f;
	Vector lastExitOrigin = vec3_origin; // last-exit trap episode (bot_navmesh_stuck_block.h)
	int lastExitCount = 0;
	float lastExitAt = -1000.0f;
	int embeddedVehicle = -1; // inside a vehicle hull (bot_navmesh_stuck_block.h)
	int embeddedCount = 0;
	float embeddedAt = -1000.0f;
	RCBotNavStuckBlock::NoPathTrap noPath;
	bool trapRespawn = false; // set while planning (inside botThink), carried out in Frame()
	Vector trapOrigin = vec3_origin;
	Vector steepOrigin = vec3_origin; // TODO 54: ramp/curb steep-block repeat tracker
	int steepCount = 0;
	float steepLastAt = -1000.0f;
};
LipEscape s_lipEscape[RCBOT_MAXPLAYERS];

class SkipSelfAndPlayers : public CTraceFilter
{
public:
	explicit SkipSelfAndPlayers(const IHandleEntity* self) : m_self(self) {}
	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == m_self)
			return false;
		IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
		CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
		edict_t* e = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
		const char* name = e != nullptr ? e->GetClassName() : nullptr;
		return name == nullptr || strcmp(name, "player") != 0;
	}
private:
	const IHandleEntity* m_self;
};

// The route ends on the nearest mesh point, up to 600 beside the goal, but a commander MOVE only
// ends within 100 of the order spot (TODO 3.18). Add the goal as last point when the bot can walk
// there in a straight line: same height (step), hull free, ground under it.
void ExtendPathToGoal(CBot* bot, const Vector& goal, RCBotNavMesh::Path& path)
{
	if (enginetrace == nullptr || bot == nullptr || bot->getEdict() == nullptr || path.points.empty())
		return;
	const Vector last = path.points.back();
	const float gap = (goal - last).Length2D();
	if (gap <= 32.0f || gap > 600.0f || std::fabs(goal.z - last.z) > kStepHeight + 24.0f)
		return;
	SkipSelfAndPlayers skip(bot->getEdict()->GetIServerEntity());
	// Ground under the goal, at most a step below the end point's height.
	Ray_t down;
	down.Init(Vector(goal.x, goal.y, (std::max)(goal.z, last.z) + kStepHeight),
		Vector(goal.x, goal.y, last.z - kStepHeight - 8.0f), Vector(-16, -16, 0), Vector(16, 16, 2));
	trace_t ground;
	enginetrace->TraceRay(down, MASK_PLAYERSOLID, &skip, &ground);
	if (ground.startsolid || ground.allsolid || ground.fraction >= 1.0f || ground.plane.normal.z < 0.7f)
		return;
	const Vector end = ground.endpos;
	if (std::fabs(end.z - last.z) > kStepHeight)
		return;
	Ray_t walk;
	walk.Init(last + Vector(0, 0, kStepHeight + 2.0f), end + Vector(0, 0, kStepHeight + 2.0f),
		Vector(-16, -16, 0), Vector(16, 16, 72 - kStepHeight - 2.0f));
	trace_t hit;
	enginetrace->TraceRay(walk, MASK_PLAYERSOLID, &skip, &hit);
	if (hit.startsolid || hit.fraction < 1.0f)
		return;
	path.points.push_back(end);
	path.length += (end - last).Length();
	RCBOT_DIAG("[RCBOT2] navmesh-path-extended gap=%.0f end=(%.0f %.0f %.0f)\n", gap, end.x, end.y, end.z);
}

// A lip just under step height can still block: the next point 16 higher, but the hull hits a wall
// 20 above the feet (emp_streetsoffire long-move (-4336 -6473), dev_check 29.11.). Only the generic
// stuck hop (jump + duck) got the bot over it, and that hop also made idle bots bob up and down.
// Ledge = a steep surface just above step height toward the point.
bool LedgeAhead(CBot* bot, const Vector& point)
{
	if (enginetrace == nullptr || bot == nullptr || bot->getEdict() == nullptr)
		return false;
	const Vector origin = bot->getOrigin();
	Vector dir(point.x - origin.x, point.y - origin.y, 0.0f);
	const float len = dir.Length2D();
	if (len < 1.0f)
		return false;
	dir /= len;
	const float reach = (std::min)(len, 40.0f);
	SkipSelfAndPlayers skip(bot->getEdict()->GetIServerEntity());
	Ray_t ray;
	ray.Init(origin + Vector(0, 0, kStepHeight + 2.0f), origin + dir * reach + Vector(0, 0, kStepHeight + 2.0f),
		Vector(-16, -16, 0), Vector(16, 16, 24));
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &skip, &hit);
	if (hit.startsolid || hit.allsolid)
		return false;
	return hit.fraction < 1.0f && hit.plane.normal.z < 0.7f;
}

bool ReadWallStats(edict_t* wall, int& outHp, int& outMaxHp, int& outTeam, float& outTopZ, float& outHeight)
{
	outHp = -1;
	outMaxHp = -1;
	outTeam = -1;
	outTopZ = 0.0f;
	outHeight = 0.0f;
	if (wall == nullptr || wall->IsFree())
		return false;
	outTeam = CClassInterface::getTeam(wall);
	if (wall->GetUnknown() != nullptr)
	{
		if (CBaseEntity* base = wall->GetUnknown()->GetBaseEntity())
		{
			if (const datamap_t* map = CBaseEntity_GetDataDescMap(base))
			{
				const unsigned hpOff = UTIL_FindInDataMap(map, "m_iHealth");
				const unsigned maxOff = UTIL_FindInDataMap(map, "m_iMaxHealth");
				const char* raw = reinterpret_cast<const char*>(base);
				if (hpOff != 0)
					outHp = *reinterpret_cast<const int*>(raw + hpOff);
				if (maxOff != 0)
					outMaxHp = *reinterpret_cast<const int*>(raw + maxOff);
			}
		}
	}
	if (ICollideable* col = wall->GetCollideable())
	{
		Vector mins(0, 0, 0), maxs(0, 0, 0);
		col->WorldSpaceSurroundingBounds(&mins, &maxs);
		outTopZ = maxs.z;
		const float measured = RCBotNavMesh::EngineerWallHeight(wall);
		outHeight = measured >= 0.0f ? measured : (std::max)(maxs.z - mins.z, maxs.z - CBotGlobals::entityOrigin(wall).z);
	}
	return true;
}

// Wave 2 (Stufe 1): detect an unbuilt/low emp_eng_wall* right ahead whose real top edge is
// 19-66 HU above the bot's feet, so the follower executes a targeted crouch-jump (+jump + +duck).
bool LowEngineerWallAhead(CBot* bot, const Vector& point, edict_t*& outWall, float& outTopDz)
{
	outWall = nullptr;
	outTopDz = 0.0f;
	if (enginetrace == nullptr || servergameents == nullptr || bot == nullptr || bot->getEdict() == nullptr)
		return false;
	const Vector origin = bot->getOrigin();
	Vector dir(point.x - origin.x, point.y - origin.y, 0.0f);
	const float len = dir.Length2D();
	if (len < 1.0f)
		return false;
	dir /= len;
	const float reach = (std::min)(len, 56.0f);
	SkipSelfAndPlayers skip(bot->getEdict()->GetIServerEntity());
	Ray_t ray;
	ray.Init(origin + Vector(0, 0, 20.0f), origin + dir * reach + Vector(0, 0, 20.0f),
		Vector(-14.0f, -14.0f, 0.0f), Vector(14.0f, 14.0f, 34.0f));
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &skip, &hit);
	if (hit.startsolid || hit.allsolid || hit.fraction >= 1.0f || hit.m_pEnt == nullptr)
		return false;
	edict_t* wall = servergameents->BaseEntityToEdict(hit.m_pEnt);
	if (wall == nullptr || wall->IsFree() ||
		!RCBotNavStuckBlock::IsEngineerWallClass(wall->GetClassName()) ||
		EmpiresBotIsBuildingWall(bot, wall))
		return false;
	outTopDz = RCBotNavMesh::EngineerWallTopAhead(hit.endpos, dir, origin.z) - origin.z;
	if (RCBotNavStuckBlock::ClassifyWallHeight(outTopDz) !=
		RCBotNavStuckBlock::WallObstacleClass::CROUCH_JUMP)
		return false;
	outWall = wall;
	return true;
}

bool DoorDatamapInt(edict_t* door, const char* name, int& value)
{
	CBaseEntity* base = door != nullptr && !door->IsFree() && door->GetUnknown() != nullptr ?
		door->GetUnknown()->GetBaseEntity() : nullptr;
	const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, name) : 0;
	if (offset == 0)
		return false;
	value = *reinterpret_cast<int*>(reinterpret_cast<char*>(base) + offset);
	return true;
}

bool DoorDatamapVector(edict_t* door, const char* name, Vector& value)
{
	CBaseEntity* base = door != nullptr && !door->IsFree() && door->GetUnknown() != nullptr ?
		door->GetUnknown()->GetBaseEntity() : nullptr;
	const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, name) : 0;
	if (offset == 0)
		return false;
	value = *reinterpret_cast<const Vector*>(reinterpret_cast<const char*>(base) + offset);
	return true;
}

// func_door that neither use (SF_DOOR_PUSE 256) nor touch (SF_DOOR_PTOUCH 1024) opens,
// or that is locked: only a map input (button, timer) moves it. as_escort gate 228
// (door1, spawnflags 2080 = toggle + locked) opens from button control1 only.
bool InputOnlyDoor(edict_t* door)
{
	const char* name = door != nullptr ? door->GetClassName() : nullptr;
	int flags = 0;
	if (name == nullptr || std::strncmp(name, "func_door", 9) != 0 ||
		!DoorDatamapInt(door, "m_spawnflags", flags))
		return false;
	int locked = 0;
	const bool lockedKnown = DoorDatamapInt(door, "m_bLocked", locked);
	return (flags & (256 | 1024)) == 0 || (lockedKnown && (locked & 0xff) != 0);
}

// Doors that open when a player presses +use (prop_door*, or func_door* with SF_DOOR_PUSE 256
// and without SF_DOOR_IGNORE_USE 32768). Touch-only doors (SF_DOOR_PTOUCH 1024 without 256,
// e.g. emp_boohouse_b1 rotating room/base doors) ignore +use in CBaseDoor::Use (@ 0x5f74c0).
bool DoorOpensOnUse(edict_t* door)
{
	const char* name = door != nullptr ? door->GetClassName() : nullptr;
	if (name == nullptr)
		return false;
	int locked = 0;
	const bool isLocked = DoorDatamapInt(door, "m_bLocked", locked) && (locked & 0xff) != 0;
	if (std::strncmp(name, "prop_door", 9) == 0)
		return !isLocked;
	int flags = 0;
	if (std::strncmp(name, "func_door", 9) != 0 || !DoorDatamapInt(door, "m_spawnflags", flags))
		return false;
	return EmpiresDoors::FuncDoorOpensOnUse(flags, isLocked);
}

bool DoorOpensOnTouch(edict_t* door)
{
	const char* name = door != nullptr ? door->GetClassName() : nullptr;
	int flags = 0;
	if (name == nullptr || std::strncmp(name, "func_door", 9) != 0 ||
		!DoorDatamapInt(door, "m_spawnflags", flags))
		return false;
	int locked = 0;
	const bool isLocked = DoorDatamapInt(door, "m_bLocked", locked) && (locked & 0xff) != 0;
	return EmpiresDoors::FuncDoorOpensOnTouch(flags, isLocked);
}

// Closed = resting in its start position (TS_AT_BOTTOM); start-open doors are skipped.
bool DoorClosed(edict_t* door)
{
	int flags = 0, state = -1;
	return DoorDatamapInt(door, "m_spawnflags", flags) && (flags & 1) == 0 &&
		DoorDatamapInt(door, "m_toggle_state", state) && state == 1;
}

// Keep the links through closed input-only doors, sliding/lock gates, and engineer
// map brushes blocked while active. Single entity pass over maxEntities, refreshed every second.
void UpdateInputOnlyDoorBlocks()
{
	static float s_next = 0.0f;
	static std::vector<int> s_doorClosed;
	static std::vector<int> s_gateLinks;
	static std::vector<Vector> s_closedMins;
	static std::vector<Vector> s_closedMaxs;
	static std::vector<int> s_brushClosed;
	if (gpGlobals == nullptr || engine == nullptr || !RCBotNavMesh::IsLoaded())
		return;
	const float now = gpGlobals->curtime;
	if (now < s_next && now > s_next - 5.0f)
		return;
	if (now < s_next - 5.0f)
	{
		s_doorClosed.clear();
		s_gateLinks.clear();
		s_closedMins.clear();
		s_closedMaxs.clear();
		s_brushClosed.clear();
	}
	s_next = now + 1.0f;
	s_doorClosed.resize(gpGlobals->maxEntities, -1);
	s_gateLinks.resize(gpGlobals->maxEntities, -1);
	s_closedMins.resize(gpGlobals->maxEntities, vec3_origin);
	s_closedMaxs.resize(gpGlobals->maxEntities, vec3_origin);
	s_brushClosed.resize(gpGlobals->maxEntities, -1);
	std::vector<std::uint8_t> seenDoor(gpGlobals->maxEntities, 0u);
	std::vector<std::uint8_t> seenGate(gpGlobals->maxEntities, 0u);

	auto isLockGateBrushName = [](const char* tn) -> bool {
		if (tn == nullptr || tn[0] == '\0')
			return false;
		char buf[128] = {};
		size_t n = 0;
		for (; tn[n] != '\0' && n + 1 < sizeof(buf); ++n)
			buf[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(tn[n])));
		buf[n] = '\0';
		return std::strstr(buf, "lock") != nullptr || std::strstr(buf, "gate") != nullptr ||
			std::strstr(buf, "door") != nullptr || std::strstr(buf, "block") != nullptr;
	};

	struct DoorCandidate
	{
		int index = 0;
		edict_t* edict = nullptr;
		Vector mins = vec3_origin;
		Vector maxs = vec3_origin;
	};
	struct GateCandidate
	{
		int index = 0;
		const char* className = nullptr;
		Vector mins = vec3_origin;
		Vector maxs = vec3_origin;
	};
	struct BrushCandidate
	{
		int index = 0;
		edict_t* edict = nullptr;
		Vector mins = vec3_origin;
		Vector maxs = vec3_origin;
	};

	// Single entity scan collects triggers, input-only doors, movable/lock gates, and map brushes.
	std::vector<std::pair<Vector, Vector>> triggers;
	std::vector<DoorCandidate> inputDoors;
	std::vector<GateCandidate> gates;
	std::vector<BrushCandidate> mapBrushes;

	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* ent = INDEXENT(index);
		const char* name = ent != nullptr && !ent->IsFree() ? ent->GetClassName() : nullptr;
		if (name == nullptr)
			continue;

		ICollideable* collide = ent->GetCollideable();
		if (collide == nullptr)
			continue;

		if (std::strcmp(name, "trigger_multiple") == 0 || std::strcmp(name, "trigger_once") == 0)
		{
			Vector mins, maxs;
			collide->WorldSpaceSurroundingBounds(&mins, &maxs);
			triggers.emplace_back(mins, maxs);
			continue;
		}

		if (std::strncmp(name, "func_door", 9) == 0)
		{
			if (InputOnlyDoor(ent))
			{
				DoorCandidate c;
				c.index = index;
				c.edict = ent;
				collide->WorldSpaceSurroundingBounds(&c.mins, &c.maxs);
				inputDoors.push_back(c);
			}
			continue;
		}

		if (std::strcmp(name, "emp_eng_map_brush") == 0)
		{
			BrushCandidate b;
			b.index = index;
			b.edict = ent;
			collide->WorldSpaceSurroundingBounds(&b.mins, &b.maxs);
			mapBrushes.push_back(b);
			continue;
		}

		const bool isLinear = std::strcmp(name, "func_movelinear") == 0;
		bool isLockBrush = false;
		if (!isLinear && std::strcmp(name, "func_brush") == 0)
		{
			CBaseEntity* base = ent->GetUnknown() != nullptr ? ent->GetUnknown()->GetBaseEntity() : nullptr;
			const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
			const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, "m_iName") : 0;
			const char* tn = offset != 0 ? *reinterpret_cast<const char* const*>(reinterpret_cast<char*>(base) + offset) : nullptr;
			isLockBrush = isLockGateBrushName(tn);
		}
		if (isLinear || isLockBrush)
		{
			if (collide->GetSolid() == SOLID_NONE || (collide->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
				continue;
			GateCandidate g;
			g.index = index;
			g.className = name;
			collide->WorldSpaceSurroundingBounds(&g.mins, &g.maxs);
			gates.push_back(g);
		}
	}

	// 1. Input-only func_door* (skip doors opened by a nearby trigger volume, e.g. as_escort bridge3_door1).
	for (const DoorCandidate& d : inputDoors)
	{
		bool triggered = false;
		for (const auto& box : triggers)
			triggered = triggered || (box.first.x <= d.maxs.x + 96.0f && box.second.x >= d.mins.x - 96.0f &&
				box.first.y <= d.maxs.y + 96.0f && box.second.y >= d.mins.y - 96.0f &&
				box.first.z <= d.maxs.z + 96.0f && box.second.z >= d.mins.z - 96.0f);
		if (triggered)
			continue;
		seenDoor[d.index] = 1u;
		const bool closed = DoorClosed(d.edict);
		int links = 0;
		if (closed)
		{
			links = RCBotNavMesh::BlockEdgesThroughBox(d.mins - Vector(8, 8, 0), d.maxs + Vector(8, 8, 0), 2.5f,
				s_doorClosed[d.index] != 1);
			s_closedMins[d.index] = d.mins;
			s_closedMaxs[d.index] = d.maxs;
		}
		else if (s_doorClosed[d.index] == 1)
		{
			RCBotNavMesh::NotifyGateOpened(s_closedMins[d.index], s_closedMaxs[d.index]);
		}
		if (s_doorClosed[d.index] != (closed ? 1 : 0))
			RCBOT_DIAG("[RCBOT2] navmesh-input-door door=%d state=%s links=%d\n", d.index,
				closed ? "closed" : "open", links);
		s_doorClosed[d.index] = closed ? 1 : 0;
	}
	for (std::size_t idx = 0; idx < s_doorClosed.size(); ++idx)
	{
		if (s_doorClosed[idx] == 1 && (idx >= seenDoor.size() || seenDoor[idx] == 0u))
		{
			RCBotNavMesh::NotifyGateOpened(s_closedMins[idx], s_closedMaxs[idx]);
			RCBOT_DIAG("[RCBOT2] navmesh-input-door door=%zu state=open reason=removed\n", idx);
			s_doorClosed[idx] = 0;
		}
	}

	// 2. Sliding gates (func_movelinear) and solid lock/gate func_brush barriers.
	// Track blocked link count and bounds so sliding gates that retract into wall pockets
	// (still overlapping 1 tiny wall-trim nav area while uncovering the main roadway) still
	// immediately clear uncovered doorway links and bump BlockGeneration().
	for (const GateCandidate& g : gates)
	{
		seenGate[g.index] = 1u;
		const int prevLinks = s_gateLinks[g.index];
		const Vector prevMins = s_closedMins[g.index];
		const Vector prevMaxs = s_closedMaxs[g.index];
		const bool boxMoved = prevLinks > 0 &&
			((g.mins - prevMins).LengthSqr() > 24.0f * 24.0f ||
			 (g.maxs - prevMaxs).LengthSqr() > 24.0f * 24.0f);
		if (boxMoved)
		{
			RCBotNavMesh::ClearTimedBlocksInBox(
				prevMins - Vector(16.0f, 16.0f, 16.0f),
				prevMaxs + Vector(16.0f, 16.0f, 16.0f));
		}
		int links = RCBotNavMesh::BlockEdgesThroughBox(
			g.mins - Vector(8, 8, 0), g.maxs + Vector(8, 8, 0), 2.5f, false);
		if (prevLinks > 0 && (links < prevLinks || boxMoved))
		{
			RCBotNavMesh::NotifyGateOpened(prevMins, prevMaxs);
			if (links > 0)
			{
				links = RCBotNavMesh::BlockEdgesThroughBox(
					g.mins - Vector(8, 8, 0), g.maxs + Vector(8, 8, 0), 2.5f, false);
			}
		}
		if (links > 0)
		{
			s_closedMins[g.index] = g.mins;
			s_closedMaxs[g.index] = g.maxs;
		}
		const char* gateState = (links <= 0) ? "open" :
			((prevLinks > 0 && links < prevLinks) ? "opening" : "closed");
		if ((prevLinks < 0 && links > 0) ||
			(prevLinks >= 0 && ((prevLinks > 0) != (links > 0) || (prevLinks > 0 && links < prevLinks))))
		{
			RCBOT_DIAG("[RCBOT2] navmesh-gate gate=%d class=%s state=%s links=%d box=(%.0f %.0f %.0f)-(%.0f %.0f %.0f)\n",
				g.index, g.className, gateState, links,
				g.mins.x, g.mins.y, g.mins.z, g.maxs.x, g.maxs.y, g.maxs.z);
		}
		s_gateLinks[g.index] = links;
	}

	// 2b. Gates that were previously blocking links and then Kill'ed or set non-solid
	// (e.g. emp_dmz_b1 tunnel1_lock_* / tunnel2_lock_* on players_unlock_*).
	for (std::size_t idx = 0; idx < s_gateLinks.size(); ++idx)
	{
		if (s_gateLinks[idx] > 0 && (idx >= seenGate.size() || seenGate[idx] == 0u))
		{
			RCBotNavMesh::NotifyGateOpened(s_closedMins[idx], s_closedMaxs[idx]);
			RCBOT_DIAG("[RCBOT2] navmesh-gate gate=%zu state=open reason=removed\n", idx);
			s_gateLinks[idx] = 0;
		}
	}

	// 3. Built and unbuilt engineer map brushes (e.g. Crossroads one-way ramps, emp_mvalley dam ramps).
	for (const BrushCandidate& b : mapBrushes)
	{
		int links = 0;
		int newState = 0;
		const char* stateLabel = "open";
		if (RCBotNavMesh::IsBuiltEmpiresMapObject(b.edict))
		{
			links = RCBotNavMesh::BlockSteepBrushEdges(b.edict, b.mins, b.maxs, 2.5f, s_brushClosed[b.index] != 1);
			if (links > 0)
			{
				newState = 1;
				stateLabel = "blocked";
			}
		}
		else
		{
			links = RCBotNavMesh::BlockUnsupportedBrushEdges(b.mins, b.maxs, 2.5f, s_brushClosed[b.index] != 2);
			if (links > 0)
			{
				newState = 2;
				stateLabel = "unbuilt-blocked";
			}
		}
		const int prevState = s_brushClosed[b.index];
		RCBotNavMesh::SetMapBrushUnbuiltBlocked(b.index, newState == 2);
		if (prevState == 2 && newState != 2)
		{
			const int cleared = RCBotNavMesh::ClearTimedBlocksInBox(
				b.mins - Vector(32.0f, 32.0f, 32.0f), b.maxs + Vector(32.0f, 32.0f, 32.0f));
			RCBOT_DIAG("[RCBOT2] navmesh-map-brush brush=%d unlocked cleared_links=%d\n", b.index, cleared);
		}
		if (prevState != newState)
			RCBOT_DIAG("[RCBOT2] navmesh-map-brush brush=%d state=%s links=%d\n", b.index, stateLabel, links);
		s_brushClosed[b.index] = newState;
	}
}

// A closed door straight ahead, across the way to the next point. streetsoffire door *24
// (-45 505 -86) has spawnflags 288 (use opens, toggle): walking into it never opens it, an
// Engineer pushed against it for 379 s. Returns the point on the door to look at.
edict_t* DoorAhead(CBot* bot, const Vector& target, Vector& aim)
{
	if (enginetrace == nullptr || servergameents == nullptr || bot->getEdict() == nullptr)
		return nullptr;
	const Vector here = bot->getOrigin();
	Vector dir = target - here;
	dir.z = 0.0f;
	if (dir.Length2D() < 1.0f)
		return nullptr;
	dir.NormalizeInPlace();
	const Vector start = here + Vector(0, 0, 20);
	Ray_t ray;
	ray.Init(start, start + dir * 48.0f, Vector(-16, -16, 0), Vector(16, 16, 52));
	class DoorFilter : public CTraceFilter
	{
	public:
		explicit DoorFilter(const IHandleEntity* self) : m_self(self) {}
		bool ShouldHitEntity(IHandleEntity* entity, int) override
		{
			if (entity == m_self)
				return false;
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
			edict_t* e = base != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
			const char* name = e != nullptr ? e->GetClassName() : nullptr;
			return name != nullptr && (strncmp(name, "func_door", 9) == 0 || strncmp(name, "prop_door", 9) == 0);
		}
	private:
		const IHandleEntity* m_self;
	} filter(bot->getEdict()->GetIServerEntity());
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &hit);
	if (hit.startsolid || hit.fraction >= 1.0f || hit.m_pEnt == nullptr)
		return nullptr;
	// World brushes are hit without asking the filter.
	edict_t* door = servergameents->BaseEntityToEdict(hit.m_pEnt);
	const char* name = door != nullptr ? door->GetClassName() : nullptr;
	if (name == nullptr || (strncmp(name, "func_door", 9) != 0 && strncmp(name, "prop_door", 9) != 0))
		return nullptr;
	// Use never opens input-only or touch-only doors (as_escort gate 228; emp_boohouse_b1 SF_DOOR_PTOUCH=1024).
	if (!DoorOpensOnUse(door))
		return nullptr;
	// Only a door that stands across the way; an opened rotating door lies along it and
	// another use would close it again (toggle).
	if (-DotProduct(hit.plane.normal, dir) < 0.7f)
		return nullptr;
	aim = hit.endpos + dir * 20.0f;
	aim.z = bot->getEyePosition().z;
	return door;
}

Route* routeForBot(const CBot* bot)
{
	if (bot == nullptr || bot->getEdict() == nullptr)
		return nullptr;

	const int slot = CBots::slotOfEdict(bot->getEdict());
	if (slot < 0 || slot >= RCBOT_MAXPLAYERS)
		return nullptr;
	return &s_routes[slot];
}

bool sameIntent(const Route& route)
{
	if (!route.active || route.bot == nullptr ||
		!route.bot->hasActiveNavigationIntent())
		return false;

	const RCBotNavigation::NavigationIntent& intent =
		route.bot->getNavigationIntent();
	return intent.provider == RCBotNavigation::Provider::NAVMESH &&
		intent.owner == RCBotNavigation::IntentOwner::NAVMESH &&
		intent.id == route.intentId;
}

void resetRoute(Route& route)
{
	route = Route{};
}

void providerEvent(CBot* bot, const char* event, const char* detail)
{
	EmpiresAnalysis::RecordPathEvent(bot, event, -1, detail);
}

RCBotNavigation::SegmentKey segmentFor(const Route& route)
{
	RCBotNavigation::SegmentKey segment;
	if (route.path.areaIds.empty())
		return segment;
	const std::size_t current = route.transitionAreaIndex;
	if (current >= route.path.areaIds.size() ||
		current + 1 >= route.path.areaIds.size() ||
		route.lastObservedArea !=
			static_cast<int>(route.path.areaIds[current]))
		return segment;
	segment.currentWaypoint = static_cast<int>(route.path.areaIds[current]);
	segment.nextWaypoint = static_cast<int>(route.path.areaIds[current + 1]);
	return segment;
}

void recordUnknownTransition(CBot* bot, const char* reason)
{
	if (bot == nullptr || !bot->hasActiveNavigationAttempt())
		return;
	EmpiresAnalysis::RecordNavigationTransition(bot, bot->getNavigationIntent(),
		bot->getNavigationAttempt(), -1, -1,
		RCBotNavigationExperience::Traversal::UNKNOWN,
		RCBotNavigationExperience::TransitionResult::UNKNOWN,
		RCBotNavigationExperience::CancellationKind::NONE, reason);
}

void observeAreaTransition(Route& route, CBot* bot)
{
	if (bot == nullptr || route.path.areaIds.empty() ||
		!bot->hasActiveNavigationAttempt())
		return;
	const int currentArea =
		RCBotNavMesh::GetAreaIdAtPosition(bot->getOrigin());
	if (currentArea < 0)
	{
		// Keep lastObservedArea during airborne jumps or when standing on a turret/prop
		// above the mesh; flipping it to -1 and back toggled segmentFor() every jump and
		// reset the NO_PROGRESS timer forever (emp_coast #16 on ML-turret, 20261128-164103).
		return;
	}
	if (route.lastObservedArea < 0)
	{
		for (std::size_t index = 0; index < route.path.areaIds.size(); ++index)
		{
			if (static_cast<int>(route.path.areaIds[index]) != currentArea)
				continue;
			route.transitionAreaIndex = index;
			route.lastObservedArea = currentArea;
			return;
		}
		recordUnknownTransition(bot, "navmesh-current-area-not-on-route");
		route.transitionAreaIndex = route.path.areaIds.size();
		route.lastObservedArea = currentArea;
		return;
	}
	if (currentArea == route.lastObservedArea)
		return;

	const std::size_t expected = route.transitionAreaIndex;
	if (expected + 1 < route.path.areaIds.size() &&
		static_cast<int>(route.path.areaIds[expected]) == route.lastObservedArea &&
		static_cast<int>(route.path.areaIds[expected + 1]) == currentArea)
	{
		EmpiresAnalysis::RecordNavigationTransition(bot,
			bot->getNavigationIntent(), bot->getNavigationAttempt(),
			route.lastObservedArea, currentArea,
			RCBotNavigationExperience::Traversal::UNKNOWN,
			RCBotNavigationExperience::TransitionResult::TRANSITION_SUCCESS,
			RCBotNavigationExperience::CancellationKind::NONE,
			"navmesh-entered-next-area");
		route.transitionAreaIndex = expected + 1;
		route.lastObservedArea = currentArea;
		return;
	}

	for (std::size_t index = 0; index < route.path.areaIds.size(); ++index)
	{
		if (static_cast<int>(route.path.areaIds[index]) != currentArea)
			continue;
		recordUnknownTransition(bot,
			"navmesh-area-transition-not-observed-in-order");
		route.transitionAreaIndex = index;
		route.lastObservedArea = currentArea;
		return;
	}
	recordUnknownTransition(bot, "navmesh-area-transition-outside-route");
	route.transitionAreaIndex = route.path.areaIds.size();
	route.lastObservedArea = currentArea;
}

float remainingDistance(const Route& route, CBot* bot)
{
	if (bot == nullptr || route.point >= route.path.points.size())
		return 0.0f;

	float distance = bot->distanceFrom(route.path.points[route.point]);
	for (std::size_t i = route.point + 1; i < route.path.points.size(); ++i)
		distance += (route.path.points[i] - route.path.points[i - 1]).Length();
	return distance;
}

void finishRoute(Route& route, const RCBotNavigation::Result result,
	const char* reason)
{
	CBot* bot = route.bot;
	if (bot != nullptr && sameIntent(route))
	{
		if (result == RCBotNavigation::Result::CANCELLED)
			bot->cancelNavigationAttempt(reason);
		else if (bot->hasActiveNavigationAttempt())
			bot->finishNavigationAttempt(result, reason);
		else
			bot->finishNavigationIntent(result, reason);
	}
	resetRoute(route);
}

RCBotNavigation::FailureReason failureReasonFor(
	const RCBotNavMesh::PathResult result)
{
	switch (result)
	{
	case RCBotNavMesh::PathResult::NAVMESH_NOT_LOADED:
		return RCBotNavigation::FailureReason::PROVIDER_UNAVAILABLE;
	case RCBotNavMesh::PathResult::START_AREA_NOT_FOUND:
		return RCBotNavigation::FailureReason::START_AREA_NOT_FOUND;
	case RCBotNavMesh::PathResult::GOAL_AREA_NOT_FOUND:
		return RCBotNavigation::FailureReason::GOAL_AREA_NOT_FOUND;
	case RCBotNavMesh::PathResult::NO_PATH:
		return RCBotNavigation::FailureReason::NO_PATH;
	default:
		return RCBotNavigation::FailureReason::PATH_FAILED;
	}
}

RCBotNavigation::Result resultFor(
	const RCBotNavMesh::PathResult result)
{
	return result == RCBotNavMesh::PathResult::NAVMESH_NOT_LOADED ?
		RCBotNavigation::Result::PATH_FAILED :
		RCBotNavigation::Result::UNREACHABLE;
}
}

namespace RCBotNavMesh
{
int ObserverTeam(CBot* bot)
{
	return bot != nullptr ? bot->getTeam() : -1;
}
int ObserverUserId(const CBot* bot)
{
	return bot != nullptr && engine != nullptr ? engine->GetPlayerUserId(const_cast<CBot*>(bot)->getEdict()) : -1;
}
bool ObserverIsOnFoot(const CBot* bot)
{
	if (bot == nullptr)
		return false;
	edict_t* edict = const_cast<CBot*>(bot)->getEdict();
	if (edict == nullptr || edict->IsFree())
		return false;
	IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(edict) : nullptr;
	if (info != nullptr)
		return !info->IsDead() && !info->IsInAVehicle();
	return const_cast<CBot*>(bot)->isAlive();
}
IHandleEntity* ObserverHandle(const CBot* bot)
{
	if (bot == nullptr)
		return nullptr;
	edict_t* edict = const_cast<CBot*>(bot)->getEdict();
	return edict != nullptr && !edict->IsFree() ? edict->GetIServerEntity() : nullptr;
}
}

namespace RCBotNavMeshProvider
{
// Every plan from this spot fails: if points 250-500 away are unreachable too, the bot sits in a pocket
// of the mesh (not just behind a closed door) and respawns.
static void CheckNoPathTrap(CBot* bot, const Vector& start)
{
	const int slot = CBots::slotOfEdict(bot->getEdict());
	const CBotMod* mod = CBotGlobals::getCurrentMod();
	if (mod == nullptr || mod->getBotType() != BOTTYPE_EMPIRES ||
		!rcbot_empires_nav_trap_respawn.GetBool() || engine == nullptr || helpers == nullptr ||
		slot < 0 || slot >= RCBOT_MAXPLAYERS)
		return;
	LipEscape& esc = s_lipEscape[slot];
	const float now = engine->Time();
	if (!esc.noPath.fail(start.x, start.y, now) || now - esc.lastRespawnAt <= 60.0f)
		return;
	IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(bot->getEdict()) : nullptr;
	if (info == nullptr || info->IsDead() || info->IsInAVehicle() ||
		static_cast<CBotEmpires*>(bot)->isEmpiresWorkingAtBuilding())
		return;
	const int failures = esc.noPath.count;
	esc.noPath.reset(); // next check after another 15 s of failures
	int probes = 0;
	for (int i = 0; i < 8; ++i)
	{
		const float angle = static_cast<float>(i) * (6.28318530718f / 8.0f);
		const float range = (i & 1) != 0 ? 500.0f : 250.0f;
		Vector spot;
		if (!RCBotNavMesh::ClosestPointOnMesh(start + Vector(std::cos(angle), std::sin(angle), 0.0f) * range, 100.0f, spot))
			continue;
		++probes;
		RCBotNavMesh::Path probe;
		if (RCBotNavMesh::BuildPath(start, spot, probe) == RCBotNavMesh::PathResult::SUCCESS)
			return;
	}
	if (probes < 3)
		return;
	RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=2 reason=no-path-trap userid=%d pos=(%.0f %.0f %.0f) failures=%d probes=%d\n",
		engine->GetPlayerUserId(bot->getEdict()), start.x, start.y, start.z, failures, probes);
	// Never kill here: this runs inside CBot::think, which goes on with schedules the death just freed
	// (two server crashes, crossroads 20261204-174950).
	esc.trapRespawn = true;
	esc.trapOrigin = start;
}

static void RespawnTrappedBots()
{
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		LipEscape& esc = s_lipEscape[slot];
		if (!esc.trapRespawn)
			continue;
		esc.trapRespawn = false;
		CBot* bot = CBots::get(slot);
		if (bot == nullptr || !bot->inUse() || !bot->isAlive() || helpers == nullptr ||
			(bot->getOrigin() - esc.trapOrigin).Length2D() > RCBotNavStuckBlock::kLastExitSpotRadius)
			continue;
		RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=3 reason=no-path-trap-respawn userid=%d pos=(%.0f %.0f %.0f)\n",
			engine->GetPlayerUserId(bot->getEdict()), esc.trapOrigin.x, esc.trapOrigin.y, esc.trapOrigin.z);
		esc.lastRespawnAt = engine->Time();
		helpers->ClientCommand(bot->getEdict(), "kill\n");
	}
}

bool Start(CBot* bot, const Vector& goal)
{
	if (bot == nullptr || !bot->inUse() || !bot->isAlive())
		return false;

	Route* route = routeForBot(bot);
	if (route == nullptr)
		return false;
	if (route->active)
		finishRoute(*route, RCBotNavigation::Result::CANCELLED,
			"provider-route-replaced");

	if (!bot->beginNavigationIntent(RCBotNavigation::Provider::NAVMESH,
		RCBotNavigation::IntentOwner::NAVMESH, -1, goal,
		RCBotNavigation::NavigationPolicy::NAVMESH_ONLY))
		return false;
	return StartForIntent(bot, bot->getNavigationIntentId(), goal);
}

bool StartForIntent(CBot* bot, const std::uint64_t intentId,
	const Vector& goal)
{
	if (bot == nullptr || !bot->inUse() || !bot->isAlive() ||
		!bot->hasActiveNavigationIntent())
		return false;
	const RCBotNavigation::NavigationIntent& intent =
		bot->getNavigationIntent();
	if (intent.id != intentId ||
		intent.provider != RCBotNavigation::Provider::NAVMESH ||
		intent.owner != RCBotNavigation::IntentOwner::NAVMESH ||
		intent.goalOrigin != goal)
		return false;

	Route* route = routeForBot(bot);
	if (route == nullptr)
		return false;
	if (route->active && route->intentId != intentId)
		resetRoute(*route);

	const Vector start = bot->getOrigin();

	RCBotNavMesh::Path path;
	const RCBotNavMesh::PathResult pathResult =
		RCBotNavMesh::BuildPath(start, goal, path, bot);
	if (pathResult != RCBotNavMesh::PathResult::SUCCESS ||
		path.points.empty())
	{
		char detail[320];
		snprintf(detail, sizeof(detail),
			"path_result=%s start=(%.1f %.1f %.1f) goal=(%.1f %.1f %.1f) start_area=%d goal_area=%d start_comp=%d goal_comp=%d",
			RCBotNavMesh::PathResultName(pathResult), start.x, start.y,
			start.z, goal.x, goal.y, goal.z,
			path.startAreaId, path.goalAreaId, path.startComponent, path.goalComponent);
		RCBOT_DIAG("[RCBOT2] navmesh-plan-failed %s userid=%d\n", detail,
			engine != nullptr && bot->getEdict() != nullptr ? engine->GetPlayerUserId(bot->getEdict()) : -1);
		bot->handleNavigationProviderFailure(
			RCBotNavigation::Provider::NAVMESH,
			RCBotNavigation::FailureClass::STRUCTURAL_PLANNING,
			failureReasonFor(pathResult), resultFor(pathResult), detail);
		if (pathResult == RCBotNavMesh::PathResult::NO_PATH)
			CheckNoPathTrap(bot, start);
		return false;
	}
	ExtendPathToGoal(bot, goal, path);

	char pathDetail[320];
	snprintf(pathDetail, sizeof(pathDetail),
		"provider=NAVMESH result=SUCCESS points=%zu areas=%zu length=%.1f start_area=%d goal_area=%d",
		path.points.size(), path.areaIds.size(), path.length,
		path.startAreaId, path.goalAreaId);
	providerEvent(bot, "NAV_PROVIDER_PATH", pathDetail);

	bot->setNavigationIntentState(RCBotNavigation::IntentState::PLANNING,
		"navmesh-provider-path-ready");

	const std::size_t firstPoint = path.points.size() > 1 ? 1 : 0;
	const RCBotNavigation::SegmentKey segment{
		path.areaIds.empty() ? -1 : static_cast<int>(path.areaIds.front()),
		path.areaIds.size() > 1 ? static_cast<int>(path.areaIds[1]) : -1
	};
	if (!bot->beginNavigationAttempt(
		RCBotNavigation::Provider::NAVMESH, intent.goalId, goal, segment,
		path.length, RCBotNavigation::NavigationAttempt::kNoProgressTimeout))
	{
		bot->handleNavigationProviderFailure(
			RCBotNavigation::Provider::NAVMESH,
			RCBotNavigation::FailureClass::STRUCTURAL_PLANNING,
			RCBotNavigation::FailureReason::PROVIDER_UNAVAILABLE,
			RCBotNavigation::Result::PATH_FAILED,
			"navmesh-attempt-rejected");
		return false;
	}

	route->bot = bot;
	route->active = true;
	route->intentId = bot->getNavigationIntentId();
	route->attemptId = bot->getNavigationAttemptId();
	route->goal = goal;
	route->path = path;
	route->point = firstPoint;
	route->transitionAreaIndex = 0;
	route->lastObservedArea =
		RCBotNavMesh::GetAreaIdAtPosition(start) == path.startAreaId ?
			path.startAreaId : -1;
	return true;
}

bool Cancel(CBot* bot, const char* reason)
{
	Route* route = routeForBot(bot);
	if (route == nullptr || !route->active)
		return false;
	finishRoute(*route, RCBotNavigation::Result::CANCELLED,
		reason != nullptr ? reason : "provider-cancelled");
	return true;
}

bool StopForIntent(CBot* bot, const std::uint64_t intentId)
{
	Route* route = routeForBot(bot);
	if (route == nullptr || !route->active || route->intentId != intentId)
		return false;
	resetRoute(*route);
	return true;
}

bool IsActive(const CBot* bot)
{
	const Route* route = routeForBot(bot);
	return route != nullptr && route->active && sameIntent(*route);
}

bool GetLookaheadTarget(const CBot* bot, const float lookaheadDist, Vector& outTarget, bool& outVertical)
{
	const Route* route = routeForBot(bot);
	if (route == nullptr || !route->active || !sameIntent(*route) ||
		route->point >= route->path.points.size())
		return false;
	if (route->escapeUntil > 0.0f)
	{
		outTarget = route->escapeTarget;
		outVertical = false;
		return true;
	}

	bool ladderAhead = bot->onLadder();
	if (!ladderAhead)
	{
		const Vector& curPt = route->path.points[route->point];
		for (const Vector& lp : route->path.ladderPoints)
		{
			if ((lp - curPt).LengthSqr() < 1.0f)
			{
				ladderAhead = true;
				break;
			}
		}
	}
	outVertical = ladderAhead;

	constexpr std::size_t kMaxLookPoints = 16;
	EmpiresLookLogic::Vec3 pts[kMaxLookPoints];
	const std::size_t avail = route->path.points.size() - route->point;
	const std::size_t count = (std::min)(avail, kMaxLookPoints);
	for (std::size_t i = 0; i < count; ++i)
	{
		const Vector& p = route->path.points[route->point + i];
		pts[i] = EmpiresLookLogic::Vec3{ p.x, p.y, p.z };
	}

	const Vector bo = bot->getOrigin();
	const Vector eye = bot->getEyePosition();
	EmpiresLookLogic::Vec3 look;
	if (!EmpiresLookLogic::PickNavLookaheadPoint(
		EmpiresLookLogic::Vec3{ bo.x, bo.y, bo.z },
		EmpiresLookLogic::Vec3{ eye.x, eye.y, eye.z },
		pts, count, 0, lookaheadDist, ladderAhead, look))
		return false;

	outTarget = Vector(look.x, look.y, look.z);
	return true;
}

void Frame()
{
	CBotMod* mod = CBotGlobals::getCurrentMod();
	if (mod == nullptr || mod->getBotType() != BOTTYPE_EMPIRES ||
		engine == nullptr)
		return;
	UpdateInputOnlyDoorBlocks();
	RespawnTrappedBots();

	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		Route& route = s_routes[slot];
		if (!route.active)
			continue;

		CBot* bot = route.bot;
		if (bot == nullptr || !bot->inUse() || !bot->isAlive())
		{
			if (bot != nullptr && bot->inUse() && bot->hasActiveNavigationIntent())
				bot->cancelNavigationAttempt("bot-dead");
			resetRoute(route);
			continue;
		}
		if (!sameIntent(route))
		{
			resetRoute(route);
			continue;
		}
		if (route.escapeUntil > 0.0f)
		{
			const Vector here = bot->getOrigin();
			if ((route.escapeTarget - here).Length2D() < 24.0f)
			{
				const std::uint64_t intentId = route.intentId;
				const Vector goal = route.goal;
				bot->finishNavigationAttemptOnly(RCBotNavigation::Result::CANCELLED, "navmesh-last-exit-replan");
				resetRoute(route);
				StartForIntent(bot, intentId, goal);
			}
			else if (engine->Time() >= route.escapeUntil)
			{
				bot->handleNavigationProviderFailure(RCBotNavigation::Provider::NAVMESH,
					RCBotNavigation::FailureClass::MOVEMENT, RCBotNavigation::FailureReason::PATH_STUCK,
					RCBotNavigation::Result::PATH_STUCK, "navmesh-last-exit-escape-timeout");
				resetRoute(route);
			}
			else if (!bot->setNavigationMoveTarget(route.intentId, RCBotNavigation::Provider::NAVMESH,
				route.attemptId, Vector(route.escapeTarget.x, route.escapeTarget.y, here.z)))
				resetRoute(route);
			continue;
		}
		observeAreaTransition(route, bot);

		// A point up on a ledge only counts once the bot is up there too.
		// A point just below the bot (the mesh area lies under a ledge crown) is never within 20
		// in 3D when the bot stands on the crown; it counts once the bot is above it (streetsoffire
		// (-4244 -6269 -15), bot 21 higher: stood still for 127 s).
		const auto isLadderPoint = [&](const Vector& pt) {
			for (const Vector& ladderPoint : route.path.ladderPoints)
				if ((ladderPoint - pt).LengthSqr() < 1.0f)
					return true;
			return false;
		};
		const auto pointReached = [&]() {
			const Vector& pt = route.path.points[route.point];
			const Vector bo = bot->getOrigin();
			const bool climbingLadder = isLadderPoint(pt) && route.point > 0 &&
				pt.z > route.path.points[route.point - 1].z + 24.0f;
			// On a climb-up ladder top, finish reaching the top edge (<= 6 HU below) before
			// turning sideways onto top_left/top_right areas (18 HU was still on the rungs).
			const float maxBelow = climbingLadder ? 6.0f : kStepHeight;
			if (pt.z - bo.z > maxBelow)
				return false;
			if (route.point + 1 == route.path.points.size())
				return bot->distanceFrom(pt) <= kGoalTolerance;
			if (bot->distanceFrom(pt) <= 20.0f)
				return true;
			const float dist2d = Vector(pt.x - bo.x, pt.y - bo.y, 0.0f).Length();
			if (bo.z - pt.z <= kBelowPointReach && dist2d <= 20.0f)
				return true;
			// Intermediate waypoint buried under a freshly placed low building (e.g. ML-turret
			// built on an active route while the bot jumped onto it, coast 20261128-164103 #16):
			// advance past it so the bot walks off the building toward the next point.
			if (climbingLadder || dist2d > 24.0f || bo.z <= pt.z || bo.z - pt.z > 96.0f)
				return false;
			// The same on top of an engineer wall the bot jumped onto.
			return RCBotNavMesh::PointNearBuilding(pt, 16.0f) ||
				std::fabs(RCBotNavMesh::EngineerWallTopAhead(bo, vec3_origin, bo.z - 20.0f) - bo.z) < 6.0f;
		};
		while (route.point < route.path.points.size() && pointReached())
		{
			for (const Vector& ladderPoint : route.path.ladderPoints)
				if ((ladderPoint - route.path.points[route.point]).LengthSqr() < 1.0f)
				{
					RCBOT_DIAG("[RCBOT2] navmesh-ladder-climbed bot=(%.0f %.0f %.0f)\n",
						bot->getOrigin().x, bot->getOrigin().y, bot->getOrigin().z);
					break;
				}
			++route.point;
		}

		if (route.point >= route.path.points.size() ||
			bot->distanceFrom(route.goal) <= kGoalTolerance)
		{
			bot->finishNavigationAttempt(
				RCBotNavigation::Result::COMPLETE, "navmesh-goal-reached");
			resetRoute(route);
			continue;
		}

		const RCBotNavigation::SegmentKey segment = segmentFor(route);
		const RCBotNavigation::Observation observation =
			bot->observeNavigationAttempt(remainingDistance(route, bot), segment);
		if (observation == RCBotNavigation::Observation::NO_PROGRESS)
		{
			{
				const Vector here = bot->getOrigin();
				const Vector& target = route.path.points[route.point];
				RCBOT_DIAG("[RCBOT2] navmesh-stuck point=%zu/%zu target=(%.0f %.0f %.0f) bot=(%.0f %.0f %.0f) on_ground=%d jumps=%d since_jump=%.1f tick=%d\n",
					route.point, route.path.points.size(), target.x, target.y, target.z,
					here.x, here.y, here.z,
					(CClassInterface::getPlayerFlags(bot->getEdict()) & FL_ONGROUND) != 0 ? 1 : 0,
					route.jumps, engine->Time() - route.lastJump, gpGlobals->tickcount);
				bool worldBlocked = false;
				bool hardPhysicalBlock = false;
				bool doorBlocked = false;
				bool vehicleBlocked = false;
				bool buildingBlocked = false;
				edict_t* closedDoor = nullptr;
				edict_t* blockingBuilding = nullptr;
				Vector wallNormal = vec3_origin;
				bool steepLow = false;
				Vector steepAt(0, 0, 0);
				Vector steepNormal(0, 0, 0);
				bool rampFloorHit = false;
				// Feet blocked by a building, hip height free (crossroads NF repair pad (892 -12150):
				// both engineers stood on its south lip at y -12597 with on_ground=0 until the ammo
				// call timed out, runs 20261127-134610/-134849).
				bool lowBuildingHit = false;
				bool highFree = false;
				Vector lowNormal(0, 0, 0);
				// Hull starts inside a CV/vehicle at both heights: embedded (palmbay 20261128-145417).
				bool embeddedLow = false;
				bool embeddedHigh = false;
				edict_t* embeddingVehicle = nullptr;
				class SkipNonPlayerSolid : public CTraceFilter
				{
				public:
					explicit SkipNonPlayerSolid(const IHandleEntity* self) : m_self(self) {}
					bool ShouldHitEntity(IHandleEntity* entity, int) override
					{
						if (entity == m_self)
							return false;
						IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
						CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
						edict_t* e = base != nullptr && servergameents != nullptr ?
							servergameents->BaseEntityToEdict(base) : nullptr;
						const char* name = e != nullptr ? e->GetClassName() : nullptr;
						const bool isBuiltMapObj = (name != nullptr &&
							(std::strcmp(name, "emp_eng_map_brush") == 0 || std::strcmp(name, "emp_eng_map_model") == 0)) ?
							RCBotNavMesh::IsBuiltEmpiresMapObject(e) : true;
						return !RCBotNavStuckBlock::IsNonPlayerSolidStuckClass(name, isBuiltMapObj);
					}
				private:
					const IHandleEntity* m_self;
				};
				// What blocks the bot: sweep its hull toward the target at two heights.
				if (enginetrace != nullptr && bot->getEdict() != nullptr)
				{
					SkipNonPlayerSolid skip(bot->getEdict()->GetIServerEntity());
					for (const float lift : {2.0f, 20.0f})
					{
						Ray_t ray;
						ray.Init(here + Vector(0, 0, lift), Vector(target.x, target.y, here.z + lift),
							Vector(-16, -16, 0), Vector(16, 16, 72));
						trace_t hit;
						enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &skip, &hit);
						const bool rawWorldHit = !hit.startsolid && hit.fraction < 1.0f && hit.m_pEnt != nullptr &&
							servergameents != nullptr &&
							engine->IndexOfEdict(servergameents->BaseEntityToEdict(hit.m_pEnt)) == 0;
						// TODO 54: Horizontal stuck-trace sweeping into an ascending walkable ramp
						// (normal.z >= 0.70, Source sv_walkable_normal) is walkable ground, not a wall.
						const bool walkableRampHit = rawWorldHit &&
							RCBotNavStuckBlock::IsWalkableRampSurface(hit.plane.normal.z);
						if (walkableRampHit)
							rampFloorHit = true;
						const bool worldHit = rawWorldHit && !walkableRampHit;
						if (worldHit)
							worldBlocked = true;
						// Low face too steep to stand on (TODO 8.1a): blocked at the feet, free 20 higher.
						if (lift == 2.0f)
						{
							steepLow = worldHit && hit.plane.normal.z > 0.05f &&
								hit.plane.normal.z < RCBotNavStuckBlock::kWalkableSlopeNormalZ;
							steepAt = hit.endpos;
							if (steepLow)
								steepNormal = Vector(hit.plane.normal.x, hit.plane.normal.y, 0.0f);
						}
						else if (steepLow && (hit.startsolid || hit.fraction < 1.0f))
							steepLow = false;
						edict_t* e = hit.m_pEnt != nullptr && servergameents != nullptr ?
							servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
						// A door still shut after we pressed use (as_escort BE gate 228 opens
						// by a button after a timer): plan around it for a while. Unlocked
						// touch-open doors (SF_DOOR_PTOUCH) open on contact and must not be sealed.
						if (!hit.startsolid && hit.fraction < 1.0f && e != nullptr && e->GetClassName() != nullptr &&
							std::strncmp(e->GetClassName(), "func_door", 9) == 0 && route.lastDoorUse > 0.0f &&
							!DoorOpensOnTouch(e))
						{
							doorBlocked = true;
							closedDoor = e;
						}
						// Map-placed engineer models (NF barricades, as_escort 347 at (1440 1985)) are
						// solid but unknown to the mesh: both BE bots ran into one 7 times. They can be
						// destroyed or rebuilt, so block their links for a while like a closed door.
						// Same for any other solid entity the mesh does not know: health crates
						// (as_escort BE base: emp_imp_health_crate 428 at (-413 5175)) and the like.
						// Buildings have their own detours, an unused door gets a use first.
						const char* hitName = e != nullptr ? e->GetClassName() : nullptr;
						// A building the detour could not plan around (palmbay 171039: NF barracks
						// next to the CV, nav-detour-fail no-exit, the mesh planned through it for 4 min;
						// crossroads 213339: bot pressed flush against barracks had start_solid=1).
						if (lift == 2.0f && (hit.fraction < 1.0f || hit.startsolid) && hitName != nullptr &&
							std::strncmp(hitName, "emp_building", 12) == 0)
						{
							buildingBlocked = true;
							blockingBuilding = e;
							if (!hit.startsolid && hit.fraction < 1.0f)
							{
								lowBuildingHit = true;
								lowNormal = Vector(hit.plane.normal.x, hit.plane.normal.y, 0.0f);
							}
						}
						if (lift == 20.0f)
							highFree = !hit.startsolid && hit.fraction >= 1.0f;
						if (hit.startsolid && RCBotNavStuckBlock::IsEmbeddingVehicleClass(hitName))
						{
							if (lift == 2.0f)
							{
								embeddedLow = true;
								embeddingVehicle = e;
							}
							else if (e == embeddingVehicle)
								embeddedHigh = true;
						}
						// A parked or abandoned vehicle is transient: apply a soft infantry-only
						// single-edge penalty rather than a 60 s box block (which trapped the tank
						// itself and caused 2127 no-path failures in crossroads 20261122-131813).
						const bool vehicleHit = hitName != nullptr && std::strcmp(hitName, "emp_vehicle") == 0;
						// An enemy vehicle is a threat, not a parked obstacle (TODO K7, crossroads 11v11
						// 20261126-194313: NF tank 672 in the BE base, both BE engineers walked into it on the
						// same passage one after the other): block the links through its box like a shut door.
						const int botTeam = CClassInterface::getTeam(bot->getEdict());
						const int hitTeam = vehicleHit && e != nullptr ? CClassInterface::getTeam(e) : 0;
						const bool enemyVehicle = vehicleHit && rcbot_empires_nav_enemy_vehicle_block.GetBool() &&
							(botTeam == 2 || botTeam == 3) && (hitTeam == 2 || hitTeam == 3) && hitTeam != botTeam;
						if (enemyVehicle && !hit.startsolid && hit.fraction < 1.0f)
						{
							doorBlocked = true;
							closedDoor = e;
							RCBOT_DIAG("[RCBOT2] navmesh-enemy-vehicle-block userid=%d veh=%d at=(%.0f %.0f)\n",
								engine->GetPlayerUserId(bot->getEdict()), engine->IndexOfEdict(e), hit.endpos.x, hit.endpos.y);
						}
						else if (vehicleHit && (hit.fraction < 1.0f || hit.startsolid))
						{
							vehicleBlocked = true;
						}
						else if (!hit.startsolid && hit.fraction < 1.0f && hitName != nullptr &&
							engine->IndexOfEdict(e) != 0 && std::strcmp(hitName, "player") != 0 &&
							std::strncmp(hitName, "emp_building", 12) != 0 &&
							std::strncmp(hitName, "func_door", 9) != 0 && std::strncmp(hitName, "prop_door", 9) != 0)
						{
							float propTopAboveFeet = 1000.0f;
							if (e != nullptr && e->GetCollideable() != nullptr &&
								RCBotNavStuckBlock::IsPhysicsOrDynamicPropClass(hitName))
							{
								Vector pmins, pmaxs;
								e->GetCollideable()->WorldSpaceSurroundingBounds(&pmins, &pmaxs);
								propTopAboveFeet = pmaxs.z - here.z;
							}
							if (!RCBotNavStuckBlock::ShouldSkipPropBoxBlockOnLedgeClimb(
								hitName, target.z - here.z, propTopAboveFeet))
							{
								doorBlocked = true;
								closedDoor = e;
								if (std::strcmp(hitName, "emp_eng_walls") == 0)
									wallNormal = Vector(hit.plane.normal.x, hit.plane.normal.y, 0.0f);
							}
						}
						RCBOT_DIAG("[RCBOT2] navmesh-stuck-trace lift=%.0f frac=%.2f start_solid=%d hit=%s index=%d end=(%.0f %.0f %.0f) normal=(%.2f %.2f %.2f)\n",
							lift, hit.fraction, hit.startsolid ? 1 : 0,
							e != nullptr && e->GetClassName() != nullptr ? e->GetClassName() : "-",
							e != nullptr ? engine->IndexOfEdict(e) : -1,
							hit.endpos.x, hit.endpos.y, hit.endpos.z,
							hit.plane.normal.x, hit.plane.normal.y, hit.plane.normal.z);
						// Wave 2 (Stufe 2): always log HP/MaxHP and team when stuck against emp_eng_walls.
						if (e != nullptr && RCBotNavStuckBlock::IsEngineerWallClass(hitName))
						{
							int wHp = -1, wMax = -1, wTeam = -1;
							float wTopZ = 0.0f, wHeight = 0.0f;
							ReadWallStats(e, wHp, wMax, wTeam, wTopZ, wHeight);
							RCBOT_DIAG("[RCBOT2] navmesh-stuck-wall userid=%d wall=%d hp=%d/%d team=%d bot_team=%d lift=%.0f height=%.1f\n",
								engine != nullptr ? engine->GetPlayerUserId(bot->getEdict()) : -1,
								engine != nullptr ? engine->IndexOfEdict(e) : -1,
								wHp, wMax, wTeam, botTeam, lift, wHeight);
						}
						// TODO 3.1 diagnosis: whose vehicle, where, is the bot on foot.
						if (lift == 2.0f && hit.startsolid && e != nullptr && e->GetClassName() != nullptr &&
							std::strcmp(e->GetClassName(), "emp_vehicle") == 0 && e->GetCollideable() != nullptr)
						{
							const Vector vehiclePos = e->GetCollideable()->GetCollisionOrigin();
							Vector botVelocity(0, 0, 0);
							CClassInterface::getVelocity(bot->getEdict(), &botVelocity);
							RCBOT_DIAG("[RCBOT2] navmesh-stuck-vehicle userid=%d veh=%d vehicle_pos=(%.0f %.0f %.0f) dist2d=%.0f dz=%.0f bot_speed=%.0f\n",
								engine != nullptr ? engine->GetPlayerUserId(bot->getEdict()) : -1,
								engine->IndexOfEdict(e), vehiclePos.x, vehiclePos.y, vehiclePos.z,
								(vehiclePos - here).Length2D(), vehiclePos.z - here.z, botVelocity.Length());
						}
					}
				}
				// Target straight below through a floor or building: the mesh dropped from an
				// upper level through solid ground (as_escort (4488 2612), coast bunker rim
				// 20261128-172232, mvalley 20261208-133439 #6 where func_vehicleclip caused
				// start_solid=1 and hid the buried drop for 490 s).
				const float dropZ = here.z - target.z;
				const float targetDist2D = (target - here).Length2D();
				if (!worldBlocked && enginetrace != nullptr && dropZ > kBelowPointReach &&
					targetDist2D < 64.0f)
				{
					Ray_t ray;
					ray.Init(here + Vector(0, 0, 2), Vector(target.x, target.y, target.z + 2),
						Vector(-16, -16, 0), Vector(16, 16, 72));
					SkipNonPlayerSolid skipNonSolid(bot->getEdict() != nullptr ? bot->getEdict()->GetIServerEntity() : nullptr);
					trace_t down;
					enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &skipNonSolid, &down);
					edict_t* downEdict = down.m_pEnt != nullptr && servergameents != nullptr ?
						servergameents->BaseEntityToEdict(down.m_pEnt) : nullptr;
					const char* downName = downEdict != nullptr ? downEdict->GetClassName() : "-";
					RCBOT_DIAG("[RCBOT2] navmesh-stuck-floor drop=%.0f frac=%.2f start_solid=%d hit=%s\n",
						dropZ, down.fraction, down.startsolid ? 1 : 0, downName != nullptr ? downName : "-");
					const RCBotNavStuckBlock::BuriedFloorOutcome floorOutcome =
						RCBotNavStuckBlock::ClassifyBuriedFloorStuck(
							dropZ, targetDist2D, kBelowPointReach, down.startsolid, down.fraction, downName);
					if (floorOutcome == RCBotNavStuckBlock::BuriedFloorOutcome::BUILDING_BLOCKED)
					{
						buildingBlocked = true;
						blockingBuilding = downEdict;
					}
					else if (floorOutcome == RCBotNavStuckBlock::BuriedFloorOutcome::WORLD_FLOOR_BLOCKED)
					{
						worldBlocked = true;
						hardPhysicalBlock = true;
						// The roof edge carries several such links side by side (as_escort
						// (4488 2612) then (4500 2575)): block them all at once.
						const int blockedLinks = RCBotNavMesh::BlockDropsUnderFloor(here, 128.0f);
						RCBOT_DIAG("[RCBOT2] navmesh-drop-under-floor links=%d\n", blockedLinks);
					}
				}
				// Symmetric case: target straight above through a ceiling or unreachable ledge
				// (emp_coast bunker ceiling (725 1798 824) while bot stands below at z=664).
				if (!worldBlocked && enginetrace != nullptr && target.z - here.z > 64.0f &&
					targetDist2D < 64.0f)
				{
					const bool climbLadder = isLadderPoint(target) && route.point > 0 &&
						target.z > route.path.points[route.point - 1].z + 24.0f;
					Ray_t ray;
					ray.Init(here + Vector(0, 0, 2), Vector(target.x, target.y, target.z + 2),
						Vector(-16, -16, 0), Vector(16, 16, 72));
					SkipNonPlayerSolid skipNonSolid(bot->getEdict() != nullptr ? bot->getEdict()->GetIServerEntity() : nullptr);
					trace_t upTrace;
					enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &skipNonSolid, &upTrace);
					RCBOT_DIAG("[RCBOT2] navmesh-stuck-ceiling rise=%.0f frac=%.2f ladder=%d\n",
						target.z - here.z, upTrace.fraction, climbLadder ? 1 : 0);
					if (!climbLadder || upTrace.startsolid || upTrace.fraction < 1.0f)
					{
						worldBlocked = true;
						hardPhysicalBlock = true;
					}
				}
				// TODO 54: Check whether a living teammate is jostling right beside us (< 72 HU)
				// or whether this segment climbs/descends a walkable ramp incline, so temporary
				// ally crowding or a ramp curb scrape never permanently seals the ramp for the match.
				bool allyConflictNear = false;
				if (engine != nullptr && gpGlobals != nullptr && bot->getEdict() != nullptr)
				{
					const int selfIdx = engine->IndexOfEdict(bot->getEdict());
					const int selfTeam = CClassInterface::getTeam(bot->getEdict());
					const float r2 = RCBotNavStuckBlock::kRampAllyConflictRadius *
						RCBotNavStuckBlock::kRampAllyConflictRadius;
					for (int pi = 1; pi <= gpGlobals->maxClients; ++pi)
					{
						if (pi == selfIdx)
							continue;
						edict_t* pe = engine->PEntityOfEntIndex(pi);
						if (pe == nullptr || pe->IsFree() || !CBotGlobals::entityIsAlive(pe) ||
							CClassInterface::getTeam(pe) != selfTeam)
							continue;
						const Vector po = CBotGlobals::entityOrigin(pe);
						const float dx = po.x - here.x;
						const float dy = po.y - here.y;
						if (dx * dx + dy * dy <= r2 && std::fabs(po.z - here.z) <= 64.0f)
						{
							allyConflictNear = true;
							break;
						}
					}
				}
				const bool onRampIncline = rampFloorHit ||
					RCBotNavStuckBlock::IsWalkableRampIncline(here.z, target.z, targetDist2D);
				// The mesh links this step through geometry: forbid the link so the
				// retry plans around it (crossroads (3054 -6393), (-217 -9552)).
				// On ramps or during ally crowding use a bounded 30 s cooldown instead of permanent.
				const float blockSeconds = worldBlocked
					? ((onRampIncline || allyConflictNear) ? RCBotNavStuckBlock::kRampSteepBlockSeconds : 0.0f)
					: 60.0f;
				if (doorBlocked && !worldBlocked)
				{
					worldBlocked = true;
					// The gate spans several mesh links (as_escort gate 228: 39->93, 39->6792,
					// 39->967 one after the other, 12 stops in 6 min): block all of them.
					int links = 0;
					bool boxSkipped = false;
					ICollideable* collide = closedDoor != nullptr ? closedDoor->GetCollideable() : nullptr;
					Vector mins(0, 0, 0), maxs(0, 0, 0);
					if (collide != nullptr)
					{
						collide->WorldSpaceSurroundingBounds(&mins, &maxs);
						const Vector padMins = mins - Vector(8, 8, 0);
						const Vector padMaxs = maxs + Vector(8, 8, 0);
						const float sizeX = maxs.x - mins.x;
						const float sizeY = maxs.y - mins.y;
						const bool hereInsideBox = here.x >= padMins.x && here.x <= padMaxs.x &&
							here.y >= padMins.y && here.y <= padMaxs.y;
						const char* cls = closedDoor->GetClassName();
						const bool isDoor = cls != nullptr &&
							(std::strncmp(cls, "func_door", 9) == 0 || std::strncmp(cls, "prop_door", 9) == 0);
						const bool isPropDynamic = cls != nullptr && std::strcmp(cls, "prop_dynamic") == 0;
						const bool isVehicle = cls != nullptr && std::strcmp(cls, "emp_vehicle") == 0;
						// Vehicle boxes are ~450-700 (axis-aligned around a turned hull); the escape
						// area at `here` stays open, so a bot beside or inside the box can still leave.
						const float maxBoxDim = isDoor ? 600.0f : (isPropDynamic ? 256.0f : (isVehicle ? 800.0f : 450.0f));
						if ((!hereInsideBox || isVehicle) && sizeX <= maxBoxDim && sizeY <= maxBoxDim)
						{
							const int exactDoorArea = RCBotNavMesh::GetAreaIdAtPosition(here);
							const int keepDoorArea = exactDoorArea > 0 ? exactDoorArea : RCBotNavMesh::GetNearestAreaId(here);
							const bool keepLast = rcbot_empires_nav_keep_last_exit.GetBool();
							links = RCBotNavMesh::BlockEdgesThroughBox(padMins, padMaxs, blockSeconds, true, &here,
								keepDoorArea, false, keepLast);
							if (RCBotNavStuckBlock::ShouldUseBehindBoxBlockForObstacle(cls))
								links += RCBotNavMesh::BlockEdgesBehindBox(here, padMins, padMaxs, blockSeconds,
									keepLast, keepDoorArea);
						}
						else
							boxSkipped = true;
					}
					RCBOT_DIAG("[RCBOT2] navmesh-door-closed door=%d class=%s block_seconds=%.0f links=%d box=(%.0f %.0f %.0f)-(%.0f %.0f %.0f) box_skip=%d\n",
						closedDoor != nullptr ? engine->IndexOfEdict(closedDoor) : -1,
						closedDoor != nullptr ? closedDoor->GetClassName() : "-", blockSeconds, links,
						mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z, boxSkipped ? 1 : 0);
				}
				// Building fallback: forbid only the link the bot is stuck on for 60 s (no box block,
				// bots spawn inside barracks boxes); repeated stalls walk the plan around it. Not when
				// the route ends at that building (engineer repair / build jobs).
				float edgeSeconds = blockSeconds;
				if (buildingBlocked && !worldBlocked && blockingBuilding != nullptr &&
					blockingBuilding->GetCollideable() != nullptr)
				{
					ICollideable* bCol = blockingBuilding->GetCollideable();
					const Vector bOrg = bCol->GetCollisionOrigin();
					const Vector bObbMin = bCol->OBBMins();
					const Vector bObbMax = bCol->OBBMaxs();
					const float bYaw = bCol->GetCollisionAngles().y;
					const Vector& goal = route.goal;
					bool goalAtBuilding = false;
					if (bObbMax.x > bObbMin.x && bObbMax.y > bObbMin.y)
					{
						goalAtBuilding = RCBotNavStuckBlock::IsGoalAtRotatedBuildingObb(
							goal.x, goal.y, bOrg.x, bOrg.y, bYaw,
							bObbMin.x, bObbMax.x, bObbMin.y, bObbMax.y, 80.0f);
					}
					else
					{
						Vector bmins, bmaxs;
						bCol->WorldSpaceSurroundingBounds(&bmins, &bmaxs);
						goalAtBuilding = goal.x >= bmins.x - 150.0f && goal.x <= bmaxs.x + 150.0f &&
							goal.y >= bmins.y - 150.0f && goal.y <= bmaxs.y + 150.0f;
					}
					RCBOT_DIAG("[RCBOT2] navmesh-building-blocked building=%s index=%d goal_at_building=%d\n",
						blockingBuilding->GetClassName(), engine->IndexOfEdict(blockingBuilding), goalAtBuilding ? 1 : 0);
					if (!goalAtBuilding)
					{
						worldBlocked = true;
						edgeSeconds = 60.0f;
					}
				}
				if (vehicleBlocked && !worldBlocked && !doorBlocked)
				{
					const int exactArea = RCBotNavMesh::GetAreaIdAtPosition(here);
					const int nearArea = RCBotNavMesh::GetNearestAreaId(here);
					bool blocked = false;
					for (std::size_t i = 0; !blocked && i + 1 < route.path.areaIds.size(); ++i)
					{
						const int id = static_cast<int>(route.path.areaIds[i]);
						if (id != exactArea && id != nearArea)
							continue;
						RCBotNavMesh::BlockInfantryEdge(route.path.areaIds[i], route.path.areaIds[i + 1], 15.0f);
						RCBOT_DIAG("[RCBOT2] navmesh-vehicle-edge-blocked from=%u to=%u\n",
							route.path.areaIds[i], route.path.areaIds[i + 1]);
						blocked = true;
					}
					if (!blocked)
					{
						unsigned fromId = 0, toId = 0;
						if (RCBotNavMesh::BlockInfantryEdgeNearestOnPath(here, route.path.areaIds, fromId, toId, 15.0f))
							RCBOT_DIAG("[RCBOT2] navmesh-vehicle-edge-blocked from=%u to=%u (nearest)\n", fromId, toId);
					}
				}
				// A low steep face the mesh walks along or over (TODO 8.1a, crossroads west bridge
				// (-3800 -5087): ~16 high block with 63 degree faces beside a 25 wide strip). On the face
				// the player has no ground and cannot jump; one stuck per link learned it link by link
				// (29 stucks in 4 runs). Forbid every link through the spot at once.
				if (steepLow)
				{
					LipEscape& esc = s_lipEscape[slot];
					const float nowSteep = engine != nullptr ? engine->Time() : 0.0f;
					if (nowSteep >= esc.steepLastAt && nowSteep - esc.steepLastAt < 30.0f &&
						(steepAt - esc.steepOrigin).Length2D() < RCBotNavStuckBlock::kLastExitSpotRadius)
						++esc.steepCount;
					else
					{
						esc.steepOrigin = steepAt;
						esc.steepCount = 1;
					}
					esc.steepLastAt = nowSteep;

					if (RCBotNavStuckBlock::ShouldSuppressSteepBlockForRampOrAlly(
						allyConflictNear, onRampIncline, esc.steepCount))
					{
						if (!hardPhysicalBlock && !doorBlocked && !buildingBlocked)
							worldBlocked = false;
						if (rcbot_empires_nav_lip_escape.GetBool() && steepNormal.Length2D() > 0.25f)
						{
							Vector nudgeDir = steepNormal;
							nudgeDir.NormalizeInPlace();
							esc.to = here + nudgeDir * 48.0f;
							esc.duck = false;
							esc.until = nowSteep + 0.8f;
						}
						RCBOT_DIAG("[RCBOT2] navmesh-steep-skip reason=%s ramp=%d ally=%d hits=%d at=(%.0f %.0f %.0f)\n",
							allyConflictNear ? "ally-conflict" : "ramp-first-hit",
							onRampIncline ? 1 : 0, allyConflictNear ? 1 : 0, esc.steepCount,
							steepAt.x, steepAt.y, steepAt.z);
					}
					else
					{
						// 32 around the hit; 96 along the face blocked too much (crossroads: 7 bridge stucks
						// and 17/30 plan failures in 6 runs against 5 and 0 with 32).
						// Keep infantry-only so a <20 HU pedestrian curb never permanently seals a wide vehicle gate
						// (Crossroads stress24 20261206-192826: infantry steep-block at (3734 -4953) shut NF East Gate),
						// and preserve the bot's exact standing area + last open exits so steep-block never creates
						// a permanent 0-exit island that forces immediate count=1 last-exit-respawn (145403).
						// TODO 54: Use bounded TTL on walkable ramp inclines so a ramp is never permanently sealed.
						const float steepSec = RCBotNavStuckBlock::SteepBlockDurationSeconds(onRampIncline);
						const Vector pad(32.0f, 32.0f, 0.0f);
						const int exactSteepArea = RCBotNavMesh::GetAreaIdAtPosition(here);
						const int keepSteepArea = exactSteepArea > 0 ? exactSteepArea : RCBotNavMesh::GetNearestAreaId(here);
						const int links = RCBotNavMesh::BlockEdgesThroughBox(steepAt - pad - Vector(0, 0, 24),
							steepAt + pad + Vector(0, 0, 48), steepSec, true, &here, keepSteepArea, true,
							rcbot_empires_nav_keep_last_exit.GetBool());
						RCBOT_DIAG("[RCBOT2] navmesh-steep-block at=(%.0f %.0f %.0f) links=%d ttl=%.0f ramp=%d\n",
							steepAt.x, steepAt.y, steepAt.z, links, steepSec, onRampIncline ? 1 : 0);
					}
				}
				if (worldBlocked)
				{
					const int exactArea = RCBotNavMesh::GetAreaIdAtPosition(here);
					const int nearArea = RCBotNavMesh::GetNearestAreaId(here);
					// Never block the last open exit of the bot's own area for the whole map
					// (bot_navmesh_stuck_block.h): it isolated a wedged engineer for 5 minutes.
					bool lastExitHit = false;
					unsigned lastExitArea = 0;
					const auto stuckBlockSeconds = [&](unsigned fromId, unsigned toId)
					{
						const float seconds = RCBotNavStuckBlock::StuckBlockSeconds(edgeSeconds,
							RCBotNavMesh::OpenExitCount(fromId, toId), rcbot_empires_nav_keep_last_exit.GetBool());
						if (seconds != edgeSeconds)
						{
							lastExitHit = true;
							lastExitArea = fromId;
						}
						if (seconds != edgeSeconds)
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=1 reason=last-exit userid=%d area=%u to=%u block_seconds=%.0f at=(%.0f %.0f %.0f)\n",
								engine != nullptr ? engine->GetPlayerUserId(bot->getEdict()) : -1, fromId, toId, seconds,
								here.x, here.y, here.z);
						return seconds;
					};
					const auto applyStuckEdgeBlock = [&](unsigned fromId, unsigned toId, const char* suffix)
					{
						if (hardPhysicalBlock)
						{
							RCBotNavMesh::BlockEdge(fromId, toId, stuckBlockSeconds(fromId, toId));
							RCBOT_DIAG("[RCBOT2] navmesh-edge-blocked from=%u to=%u%s\n", fromId, toId, suffix);
							return;
						}
						std::size_t detourNodes = 0;
						std::size_t detourEdges = 0;
						if (RCBotNavMesh::TryBlockObservedInfantryEdge(
							fromId, toId, edgeSeconds, &detourNodes, &detourEdges))
						{
							RCBOT_DIAG("[RCBOT2] navmesh-edge-blocked from=%u to=%u observed=1 detour_nodes=%zu detour_edges=%zu%s\n",
								fromId, toId, detourNodes, detourEdges, suffix);
							return;
						}
						RCBOT_DIAG("[RCBOT2] navmesh-edge-block-skipped-no-detour from=%u to=%u nodes=%zu edges=%zu%s\n",
							fromId, toId, detourNodes, detourEdges, suffix);
						if (rcbot_empires_nav_keep_last_exit.GetBool() &&
							RCBotNavMesh::OpenExitCount(fromId, toId) == 0)
						{
							lastExitHit = true;
							lastExitArea = fromId;
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=1 reason=last-exit userid=%d area=%u to=%u block_seconds=0 at=(%.0f %.0f %.0f)\n",
								engine != nullptr ? engine->GetPlayerUserId(bot->getEdict()) : -1, fromId, toId,
								here.x, here.y, here.z);
						}
					};
					bool blocked = false;
					for (std::size_t i = 0; !blocked && i + 1 < route.path.areaIds.size(); ++i)
					{
						const int id = static_cast<int>(route.path.areaIds[i]);
						if (id != exactArea && id != nearArea)
							continue;
						applyStuckEdgeBlock(route.path.areaIds[i], route.path.areaIds[i + 1], "");
						blocked = true;
					}
					if (!blocked)
					{
						unsigned fromId = 0, toId = 0;
						if (RCBotNavMesh::NearestEdgeOnPath(here, route.path.areaIds, fromId, toId))
							applyStuckEdgeBlock(fromId, toId, " (nearest)");
						else
							RCBOT_DIAG("[RCBOT2] navmesh-edge-block-miss exact=%d near=%d areas=%zu\n",
								exactArea, nearArea, route.path.areaIds.size());
					}
					// Temporary box blocks can close all exits together, without shortening an
					// individual link's cooldown (friendly wall in Canyon, area 41571).
					const int startArea = exactArea > 0 ? exactArea : nearArea;
					bool stepAwayFromWall = false;
					if (!lastExitHit && edgeSeconds > 0.0f && startArea > 0 && rcbot_empires_nav_keep_last_exit.GetBool())
					{
						lastExitHit = RCBotNavMesh::OpenExitCount(static_cast<unsigned>(startArea), 0) == 0;
						const char* blockerClass = closedDoor != nullptr ? closedDoor->GetClassName() : nullptr;
						stepAwayFromWall = !lastExitHit && blockerClass != nullptr && std::strcmp(blockerClass, "emp_eng_walls") == 0;
						if (lastExitHit || stepAwayFromWall)
						{
							lastExitArea = static_cast<unsigned>(startArea);
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=1 reason=%s userid=%d area=%u block_seconds=%.0f at=(%.0f %.0f %.0f)\n",
								lastExitHit ? "last-exit-timed-block" : "wall-block", engine->GetPlayerUserId(bot->getEdict()),
								lastExitArea, edgeSeconds, here.x, here.y, here.z);
						}
					}
					// A wall can cut off the route ahead even if a local link remains.
					// Try a checked step away before replanning.
					if ((lastExitHit || stepAwayFromWall) && enginetrace != nullptr)
					{
						LipEscape& esc = s_lipEscape[slot];
						const float now = engine->Time();
						if (now >= esc.lastExitAt && now - esc.lastExitAt < RCBotNavStuckBlock::kLastExitSpotWindow &&
							(here - esc.lastExitOrigin).Length2D() < RCBotNavStuckBlock::kLastExitSpotRadius)
							++esc.lastExitCount;
						else
						{
							esc.lastExitOrigin = here;
							esc.lastExitCount = 1;
						}
						esc.lastExitAt = now;
						SkipSelfAndPlayers filter(bot->getEdict()->GetIServerEntity());
						float best = 1.0e9f;
						Vector bestTo(0, 0, 0);
						for (const float range : {96.0f, 160.0f, 240.0f})
						{
							for (int i = 0; i < 16; ++i)
							{
								const float angle = static_cast<float>(i) * (6.28318530718f / 16.0f);
								Vector spot;
								if (!RCBotNavMesh::ClosestPointOnMesh(here + Vector(std::cos(angle), std::sin(angle), 0.0f) * range,
									48.0f, spot) || std::fabs(spot.z - here.z) > 40.0f)
									continue;
								const int area = RCBotNavMesh::GetAreaIdAtPosition(spot);
								if (area <= 0 || (lastExitHit && static_cast<unsigned>(area) == lastExitArea) ||
									RCBotNavMesh::OpenExitCount(static_cast<unsigned>(area), 0) == 0)
									continue;
								if (stepAwayFromWall && DotProduct(spot - here, wallNormal) < 32.0f)
									continue;
								const float len = (spot - here).Length2D();
								if (len < 32.0f || len >= best)
									continue;
								Ray_t ray;
								ray.Init(here + Vector(0, 0, 20), Vector(spot.x, spot.y, here.z + 20),
									Vector(-16, -16, 0), Vector(16, 16, 52));
								trace_t tr;
								enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &tr);
								if (tr.startsolid || tr.fraction < 1.0f)
									continue;
								best = len;
								bestTo = spot;
							}
							if (best < 1.0e8f)
								break;
						}
						IPlayerInfo* pinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(bot->getEdict()) : nullptr;
						const bool onFoot = pinfo == nullptr || (!pinfo->IsDead() && !pinfo->IsInAVehicle());
						const RCBotNavStuckBlock::LastExitAction action = RCBotNavStuckBlock::DecideLastExit(esc.lastExitCount,
							best < 1.0e8f, lastExitHit && onFoot && helpers != nullptr && now - esc.lastRespawnAt > 60.0f);
						const int uid = engine->GetPlayerUserId(bot->getEdict());
						// Wave 2 (Stufe 3): solid enemy emp_eng_walls blocking without a short detour ->
						// notify breach roles (Grenadier/Engineer/Vehicle); Riflemen/Scouts never shoot walls.
						if (closedDoor != nullptr && RCBotNavStuckBlock::IsEngineerWallClass(closedDoor->GetClassName()))
						{
							const int botTeam = CClassInterface::getTeam(bot->getEdict());
							const int wallTeam = CClassInterface::getTeam(closedDoor);
							const bool isEnemyWall = (botTeam == 2 || botTeam == 3) &&
								(wallTeam == 2 || wallTeam == 3) && wallTeam != botTeam;
							if (isEnemyWall && (best >= 1.0e8f || lastExitHit))
								EmpiresNotifyBlockedEnemyWall(bot, closedDoor);
						}
						if (action == RCBotNavStuckBlock::LastExitAction::ESCAPE)
						{
							route.escapeTarget = bestTo;
							route.escapeUntil = now + (std::min)(4.0f, 0.5f + best / 150.0f);
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=2 reason=%s userid=%d area=%u bot=(%.0f %.0f %.0f) to=(%.0f %.0f) dist=%.0f count=%d\n",
								stepAwayFromWall ? "wall-escape" : "last-exit-escape", uid, lastExitArea,
								here.x, here.y, here.z, bestTo.x, bestTo.y, best, esc.lastExitCount);
							continue;
						}
						else if (action == RCBotNavStuckBlock::LastExitAction::RESPAWN)
						{
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=3 reason=last-exit-respawn userid=%d area=%u pos=(%.0f %.0f %.0f) count=%d escape=%d\n",
								uid, lastExitArea, here.x, here.y, here.z, esc.lastExitCount, best < 1.0e8f ? 1 : 0);
							esc.lastExitCount = 0;
							esc.until = 0.0f;
							esc.lastRespawnAt = now;
							helpers->ClientCommand(bot->getEdict(), "kill\n");
						}
						else if (lastExitHit)
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=3 reason=last-exit-wait userid=%d area=%u count=%d\n",
								uid, lastExitArea, esc.lastExitCount);
					}
				}
				// Inside the building's oriented box (NF repair pad apron: a trough between the pad lip and
				// its outer rail, normals flip between +y and -y, run 20261127-140308): walk out along the
				// box axis to the nearest side whose straight hull path is clear.
				const bool onGround = (CClassInterface::getPlayerFlags(bot->getEdict()) & FL_ONGROUND) != 0;
				bool boxEscape = false;
				if (rcbot_empires_nav_lip_escape.GetBool() && buildingBlocked && blockingBuilding != nullptr &&
					blockingBuilding->GetCollideable() != nullptr && enginetrace != nullptr)
				{
					ICollideable* collide = blockingBuilding->GetCollideable();
					const matrix3x4_t& toWorld = collide->CollisionToWorldTransform();
					Vector local;
					VectorITransform(here, toWorld, local);
					const Vector mins = collide->OBBMins(), maxs = collide->OBBMaxs();
					if (local.x > mins.x - 16.0f && local.x < maxs.x + 16.0f && local.y > mins.y - 16.0f &&
						local.y < maxs.y + 16.0f)
					{
						const Vector exits[4] = {Vector(mins.x - 40.0f, local.y, local.z), Vector(maxs.x + 40.0f, local.y, local.z),
							Vector(local.x, mins.y - 40.0f, local.z), Vector(local.x, maxs.y + 40.0f, local.z)};
						SkipSelfAndPlayers filter(bot->getEdict()->GetIServerEntity());
						float best = 1.0e9f;
						Vector bestTo(0, 0, 0);
						bool usedHighLift = false;
						// Try foot level (+2) first; if caught on a low lip/trough (crossroads 20261127-162205
						// NF engineer #8 wedged 323 s on repairstation #598 with lift=20 clear), also check +20.
						for (const float tryLift : {2.0f, 20.0f})
						{
							for (const Vector& exitLocal : exits)
							{
								Vector exitWorld;
								VectorTransform(exitLocal, toWorld, exitWorld);
								exitWorld.z = here.z;
								const float len = (exitWorld - here).Length2D();
								if (len >= best)
									continue;
								Ray_t ray;
								ray.Init(here + Vector(0, 0, tryLift), exitWorld + Vector(0, 0, tryLift),
									Vector(-16, -16, 0), Vector(16, 16, 72.0f - tryLift));
								trace_t tr;
								enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &tr);
								if (tr.startsolid || tr.fraction < 1.0f)
									continue;
								best = len;
								bestTo = exitWorld;
								usedHighLift = tryLift > 2.0f;
							}
							if (best < 1.0e8f)
								break;
						}
						if (best < 1.0e8f)
						{
							LipEscape& esc = s_lipEscape[slot];
							esc.to = bestTo;
							esc.duck = usedHighLift || !onGround;
							esc.until = engine->Time() + (std::min)(8.0f, 0.5f + best / 150.0f);
							boxEscape = true;
							RCBOT_DIAG("[RCBOT2] navmesh-box-escape userid=%d building=%s bot=(%.0f %.0f %.0f) to=(%.0f %.0f) dist=%.0f duck=%d\n",
								engine->GetPlayerUserId(bot->getEdict()), blockingBuilding->GetClassName(), here.x, here.y, here.z,
								bestTo.x, bestTo.y, best, esc.duck ? 1 : 0);
						}
					}
				}
				if (!boxEscape && lowBuildingHit && highFree && rcbot_empires_nav_lip_escape.GetBool() && lowNormal.Length2D() > 0.5f)
				{
					lowNormal.NormalizeInPlace();
					LipEscape& esc = s_lipEscape[slot];
					esc.to = here + lowNormal * 64.0f;
					esc.duck = !onGround;
					esc.until = engine->Time() + (!onGround ? 1.2f : 0.8f);
					RCBOT_DIAG("[RCBOT2] navmesh-lip-escape userid=%d bot=(%.0f %.0f %.0f) to=(%.0f %.0f) normal=(%.2f %.2f) duck=%d\n",
						engine->GetPlayerUserId(bot->getEdict()), here.x, here.y, here.z, esc.to.x, esc.to.y,
						lowNormal.x, lowNormal.y, esc.duck ? 1 : 0);
				}
				// Embedded in a vehicle hull (the CV drove onto the bot or parked on it): stage 2 walk out
				// along the vehicle axis to the nearest clear side, stage 3 respawn after the third stuck there
				// (also on the ground). Strictly this case: start solid in the same vehicle at both heights, on foot.
				{
					IPlayerInfo* pinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(bot->getEdict()) : nullptr;
					const bool onFoot = pinfo == nullptr || (!pinfo->IsDead() && !pinfo->IsInAVehicle());
					if (RCBotNavStuckBlock::IsVehicleEmbedded(embeddedLow, embeddedHigh, onFoot) && embeddingVehicle != nullptr &&
						embeddingVehicle->GetCollideable() != nullptr && enginetrace != nullptr && engine != nullptr)
					{
						LipEscape& esc = s_lipEscape[slot];
						const float now = engine->Time();
						// One episode per vehicle: inside the hull the bot creeps 20-30 units per stuck (palmbay
						// setpos test 20261128-152813), so a spot radius kept restarting the count.
						const int embeddedIndex = engine->IndexOfEdict(embeddingVehicle);
						if (now >= esc.embeddedAt && now - esc.embeddedAt < RCBotNavStuckBlock::kVehicleEmbeddedEpisodeWindow &&
							esc.embeddedVehicle == embeddedIndex)
							++esc.embeddedCount;
						else
						{
							esc.embeddedVehicle = embeddedIndex;
							esc.embeddedCount = 1;
						}
						esc.embeddedAt = now;
						// Exits 40 past each side of the vehicle box along its axes, snapped to the mesh; the walk
						// there must be clear of everything but the vehicle we stand in.
						class SkipSelfPlayersVehicle : public CTraceFilter
						{
						public:
							SkipSelfPlayersVehicle(const IHandleEntity* self, const IHandleEntity* vehicle) : m_self(self), m_vehicle(vehicle) {}
							bool ShouldHitEntity(IHandleEntity* entity, int) override
							{
								if (entity == m_self || entity == m_vehicle)
									return false;
								IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
								CBaseEntity* base = unknown != nullptr ? unknown->GetBaseEntity() : nullptr;
								edict_t* hitEdict = base != nullptr && servergameents != nullptr ? servergameents->BaseEntityToEdict(base) : nullptr;
								const char* name = hitEdict != nullptr ? hitEdict->GetClassName() : nullptr;
								return name == nullptr || strcmp(name, "player") != 0;
							}
						private:
							const IHandleEntity* m_self;
							const IHandleEntity* m_vehicle;
						} filter(bot->getEdict()->GetIServerEntity(), embeddingVehicle->GetIServerEntity());
						ICollideable* collide = embeddingVehicle->GetCollideable();
						const matrix3x4_t& toWorld = collide->CollisionToWorldTransform();
						Vector local;
						VectorITransform(here, toWorld, local);
						const Vector mins = collide->OBBMins(), maxs = collide->OBBMaxs();
						const Vector exits[4] = {Vector(mins.x - 40.0f, local.y, local.z), Vector(maxs.x + 40.0f, local.y, local.z),
							Vector(local.x, mins.y - 40.0f, local.z), Vector(local.x, maxs.y + 40.0f, local.z)};
						float best = 1.0e9f;
						Vector bestTo(0, 0, 0);
						for (const Vector& exitLocal : exits)
						{
							Vector exitWorld;
							VectorTransform(exitLocal, toWorld, exitWorld);
							Vector spot;
							if (!RCBotNavMesh::ClosestPointOnMesh(Vector(exitWorld.x, exitWorld.y, here.z), 64.0f, spot) ||
								std::fabs(spot.z - here.z) > 40.0f)
								continue;
							const float len = (spot - here).Length2D();
							if (len >= best)
								continue;
							Ray_t ray;
							ray.Init(here + Vector(0, 0, 20), Vector(spot.x, spot.y, here.z + 20), Vector(-16, -16, 0), Vector(16, 16, 52));
							trace_t tr;
							enginetrace->TraceRay(ray, MASK_PLAYERSOLID, &filter, &tr);
							if (tr.startsolid || tr.fraction < 1.0f)
								continue;
							best = len;
							bestTo = spot;
						}
						const RCBotNavStuckBlock::VehicleEmbeddedAction action = RCBotNavStuckBlock::DecideVehicleEmbedded(
							esc.embeddedCount, best < 1.0e8f, helpers != nullptr && now - esc.lastRespawnAt > 60.0f);
						const int uid = engine->GetPlayerUserId(bot->getEdict());
						const int vehicleIndex = engine->IndexOfEdict(embeddingVehicle);
						if (action == RCBotNavStuckBlock::VehicleEmbeddedAction::ESCAPE)
						{
							esc.to = bestTo;
							esc.duck = false;
							esc.until = now + (std::min)(6.0f, 0.5f + best / 150.0f);
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=2 reason=vehicle-embedded-escape userid=%d vehicle=%d class=%s bot=(%.0f %.0f %.0f) to=(%.0f %.0f) dist=%.0f count=%d\n",
								uid, vehicleIndex, embeddingVehicle->GetClassName(), here.x, here.y, here.z, bestTo.x, bestTo.y, best, esc.embeddedCount);
						}
						else if (action == RCBotNavStuckBlock::VehicleEmbeddedAction::RESPAWN)
						{
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=3 reason=vehicle-embedded-respawn userid=%d vehicle=%d class=%s pos=(%.0f %.0f %.0f) on_ground=%d count=%d escape=%d\n",
								uid, vehicleIndex, embeddingVehicle->GetClassName(), here.x, here.y, here.z, onGround ? 1 : 0,
								esc.embeddedCount, best < 1.0e8f ? 1 : 0);
							esc.embeddedCount = 0;
							esc.until = 0.0f;
							esc.lastRespawnAt = now;
							helpers->ClientCommand(bot->getEdict(), "kill\n");
						}
						else
							RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=%d reason=vehicle-embedded-%s userid=%d vehicle=%d count=%d\n",
								action == RCBotNavStuckBlock::VehicleEmbeddedAction::WAIT ? 3 : 2,
								action == RCBotNavStuckBlock::VehicleEmbeddedAction::WAIT ? "wait" : "no-exit",
								uid, vehicleIndex, esc.embeddedCount);
					}
				}
				// Stage-3 escalation (like a human typing kill when physically wedged airborne on a
				// building lip/trough): 5 consecutive stucks at the exact same millimeter with on_ground=0
				// after lip/box escape failed -> clean self-respawn with 60 s cooldown.
				if (rcbot_empires_nav_lip_escape.GetBool() && !onGround && helpers != nullptr && engine != nullptr)
				{
					LipEscape& esc = s_lipEscape[slot];
					const float now = engine->Time();
					if ((here - esc.wedgedOrigin).Length2D() < 16.0f && std::fabs(here.z - esc.wedgedOrigin.z) < 16.0f &&
						now - esc.wedgedLastAt < 20.0f)
						++esc.wedgedCount;
					else
					{
						esc.wedgedOrigin = here;
						esc.wedgedCount = 1;
					}
					esc.wedgedLastAt = now;
					IPlayerInfo* pinfo = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(bot->getEdict()) : nullptr;
					const bool onFoot = pinfo == nullptr || (!pinfo->IsDead() && !pinfo->IsInAVehicle());
					if (esc.wedgedCount >= 5 && onFoot && now - esc.lastRespawnAt > 60.0f)
					{
						RCBOT_DIAG("[RCBOT2] stall-escalate who=navmesh stage=3 reason=geometry-wedged-respawn userid=%d pos=(%.0f %.0f %.0f) on_ground=0 count=%d\n",
							engine->GetPlayerUserId(bot->getEdict()), here.x, here.y, here.z, esc.wedgedCount);
						esc.wedgedCount = 0;
						esc.until = 0.0f;
						esc.duck = false;
						esc.lastRespawnAt = now;
						helpers->ClientCommand(bot->getEdict(), "kill\n");
					}
				}
			}
			bot->handleNavigationProviderFailure(
				RCBotNavigation::Provider::NAVMESH,
				RCBotNavigation::FailureClass::MOVEMENT,
				RCBotNavigation::FailureReason::PATH_STUCK,
				RCBotNavigation::Result::PATH_STUCK,
				"navmesh-no-progress-timeout");
			resetRoute(route);
			continue;
		}

		{
			Vector aim;
			edict_t* door = DoorAhead(bot, route.path.points[route.point], aim);
			if (door != nullptr)
			{
				bot->setLookVector(aim);
				bot->setLookAtTask(LOOK_VECTOR, 1.0f);
				if (engine->Time() - route.lastDoorUse > 2.0f && bot->isFacing(aim))
				{
					bot->use();
					route.lastDoorUse = engine->Time();
					RCBOT_DIAG("[RCBOT2] navmesh-door-use door=%d class=%s bot=(%.0f %.0f %.0f)\n",
						engine->IndexOfEdict(door), door->GetClassName(),
						bot->getOrigin().x, bot->getOrigin().y, bot->getOrigin().z);
				}
			}
		}

		{
			// The mesh links ledges up to 64 high; above step height they need a jump.
			const Vector toPoint = route.path.points[route.point] - bot->getOrigin();
			// CBot::jump holds IN_JUMP for 0.5 s. Re-pressing every frame kept the button down for
			// good, and CGameMovement::CheckJumpButton (0x3f56a0) ignores a held jump (old-buttons
			// check): one jump per ledge, then navmesh-stuck. Let go between presses.
			bool ladderTarget = false;
			for (const Vector& ladderPoint : route.path.ladderPoints)
				ladderTarget = ladderTarget || (ladderPoint - route.path.points[route.point]).LengthSqr() < 1.0f;
			// A jump at a ladder throws the bot off it again.
			const bool onGroundNow = (CClassInterface::getPlayerFlags(bot->getEdict()) & FL_ONGROUND) != 0;
			// Stand up as soon as it lands: a jump out of a crouch lifts the feet by 42 only, so a bot between two
			// walls bounced against the second one for good.
			if (engine->Time() < route.crouchJumpUntil)
			{
				if (onGroundNow && engine->Time() - route.lastJump > 0.3f)
				{
					route.crouchJumpUntil = 0.0f;
					bot->letGoOfButton(IN_DUCK);
				}
				else
					bot->duck(true);
			}
			edict_t* lowWall = nullptr;
			float lowWallDz = 0.0f;
			const bool lowWallJump = !ladderTarget && onGroundNow &&
				engine->Time() - route.lastJump > 0.7f &&
				LowEngineerWallAhead(bot, route.path.points[route.point], lowWall, lowWallDz);
			if (lowWallJump && (CClassInterface::getPlayerFlags(bot->getEdict()) & FL_DUCKING) != 0)
				bot->letGoOfButton(IN_DUCK);
			else if (lowWallJump)
			{
				bot->jump();
				bot->duck(true);
				route.lastJump = engine->Time();
				route.crouchJumpUntil = engine->Time() + 0.7f;
				++route.jumps;
				int wHp = -1, wMax = -1, wTeam = -1;
				float wTopZ = 0.0f, wHeight = 0.0f;
				ReadWallStats(lowWall, wHp, wMax, wTeam, wTopZ, wHeight);
				RCBOT_DIAG("[RCBOT2] navmesh-wall-crouch-jump userid=%d wall=%d top_dz=%.1f hp=%d/%d team=%d\n",
					engine->GetPlayerUserId(bot->getEdict()),
					lowWall != nullptr ? engine->IndexOfEdict(lowWall) : -1,
					lowWallDz, wHp, wMax, wTeam);
			}
			const bool lipAhead = !lowWallJump && toPoint.z > 4.0f && toPoint.z <= kStepHeight && toPoint.Length2D() < 96.0f &&
				rcbot_empires_nav_lip_jump.GetBool() && LedgeAhead(bot, route.path.points[route.point]);
			const bool ledgeCrouchJump = !lowWallJump && !ladderTarget &&
				RCBotNavPerf::NeedsLedgeCrouchJump(toPoint.z, toPoint.Length2D());
			if (!lowWallJump && !ladderTarget && (toPoint.z > kStepHeight || lipAhead) && toPoint.Length2D() < 96.0f &&
				engine->Time() - route.lastJump > 0.6f && onGroundNow)
			{
				if (ledgeCrouchJump && (CClassInterface::getPlayerFlags(bot->getEdict()) & FL_DUCKING) != 0)
				{
					bot->letGoOfButton(IN_DUCK);
				}
				else
				{
					bot->jump();
					if (ledgeCrouchJump)
					{
						bot->duck(true);
						route.crouchJumpUntil = engine->Time() + 0.7f;
						RCBOT_DIAG("[RCBOT2] navmesh-ledge-crouch-jump userid=%d step_dz=%.1f dist2d=%.0f\n",
							engine->GetPlayerUserId(bot->getEdict()), toPoint.z, toPoint.Length2D());
					}
					route.lastJump = engine->Time();
					++route.jumps;
				}
			}
		}

		// Ladder: look at the point we climb to; forward movement on a ladder
		// follows the view pitch.
		Vector moveTarget = route.path.points[route.point];
		for (const Vector& ladderPoint : route.path.ladderPoints)
			if (route.point < route.path.points.size() &&
				(ladderPoint - route.path.points[route.point]).LengthSqr() < 1.0f)
			{
				// The surfacing jump kicks the player off in the frame it mounts (LadderMove 0x3f23c3,
				// emp_palmbay boat ladders). Looking up at the top as usual: the bot mounted from the
				// water at pitch -37 (run 20261122-044646).
				const bool inWater = CClassInterface::getWaterLevel(bot->getEdict()) >= 2;
				if (inWater || bot->onLadder())
					bot->suppressSurfaceJump(engine->Time() + 0.5f);
				// Swimming to it: the hull bulges out beside the ladder and a bot heading for the deck
				// slid along it past the rungs (runs 20261122-044747, -045517). First line up on the
				// point in front of the ladder, then press straight in.
				if (inWater && !bot->onLadder() && route.point > 0)
				{
					const Vector front = route.path.points[route.point - 1];
					Vector in = ladderPoint - front;
					in.z = 0.0f;
					if (ladderPoint.z > front.z && in.Length2D() > 1.0f) // climbing up only
					{
						in.NormalizeInPlace();
						Vector offset = bot->getOrigin() - front;
						offset.z = 0.0f;
						const float lateral = std::fabs(offset.x * in.y - offset.y * in.x);
						// Hysteresis: a swimming bot overshoots, a single threshold made it oscillate
						// around the front point (run 20261122-045645-...-p49931).
						route.ladderAligned = lateral <= (route.ladderAligned ? 20.0f : 8.0f);
						// Not lined up: rejoin the line 40 out from the ladder, away from the hull that
						// bulges out beside it (bots from the south stuck at (374 4740), run
						// 20261122-050235-...-p49931).
						const Vector line = route.ladderAligned ? front + in * 40.0f : front - in * 40.0f;
						moveTarget = Vector(line.x, line.y, ladderPoint.z);
					}
				}
				bot->setLookVector(ladderPoint + Vector(0, 0, 48));
				if (inWater && engine->Time() - route.lastSwimLog > 1.0f)
				{
					route.lastSwimLog = engine->Time();
					RCBOT_DIAG("[RCBOT2] navmesh-ladder-swim bot=(%.0f %.0f %.0f) on_ladder=%d move=(%.0f %.0f)\n",
						bot->getOrigin().x, bot->getOrigin().y, bot->getOrigin().z, bot->onLadder() ? 1 : 0,
						moveTarget.x, moveTarget.y);
				}
				bot->setLookAtTask(LOOK_VECTOR, 0.5f);
				break;
			}

		if (s_lipEscape[slot].until > engine->Time())
		{
			if ((s_lipEscape[slot].to - bot->getOrigin()).Length2D() < 24.0f)
			{
				s_lipEscape[slot].until = 0.0f;
				s_lipEscape[slot].duck = false;
			}
			else
			{
				moveTarget = Vector(s_lipEscape[slot].to.x, s_lipEscape[slot].to.y, bot->getOrigin().z);
				if (s_lipEscape[slot].duck)
					bot->duck(true);
			}
		}

		if (!bot->setNavigationMoveTarget(route.intentId,
			RCBotNavigation::Provider::NAVMESH, route.attemptId,
			moveTarget))
		{
			resetRoute(route);
		}
	}
}

namespace
{
bool s_doorButtonsParsed = false;
std::vector<DoorButton> s_doorButtons;

const char* EntityTargetName(edict_t* entity)
{
	CBaseEntity* base = entity != nullptr && !entity->IsFree() && entity->GetUnknown() != nullptr ?
		entity->GetUnknown()->GetBaseEntity() : nullptr;
	const datamap_t* map = base != nullptr ? CBaseEntity_GetDataDescMap(base) : nullptr;
	const unsigned offset = map != nullptr ? UTIL_FindInDataMap(map, "m_iName") : 0;
	return offset != 0 ? *reinterpret_cast<const char* const*>(reinterpret_cast<char*>(base) + offset) :
		nullptr;
}

std::vector<edict_t*> EntitiesNamed(const std::string& name, const char* classPrefix)
{
	std::vector<edict_t*> found;
	if (gpGlobals == nullptr || name.empty())
		return found;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* entity = INDEXENT(index);
		const char* cls = entity != nullptr && !entity->IsFree() ? entity->GetClassName() : nullptr;
		if (cls == nullptr || std::strncmp(cls, classPrefix, std::strlen(classPrefix)) != 0)
			continue;
		const char* targetName = EntityTargetName(entity);
		if (targetName != nullptr && name == targetName)
			found.push_back(entity);
	}
	return found;
}

std::vector<edict_t*> MatchButtonsForLink(const EmpiresDoors::DoorButtonLink& link)
{
	std::vector<edict_t*> found;
	if (gpGlobals == nullptr)
		return found;
	edict_t* nearest = nullptr;
	float bestDistSq = 32.0f * 32.0f;
	for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities; ++index)
	{
		edict_t* entity = INDEXENT(index);
		const char* cls = entity != nullptr && !entity->IsFree() ? entity->GetClassName() : nullptr;
		if (cls == nullptr || std::strncmp(cls, "func_button", 11) != 0)
			continue;
		if (!link.buttonName.empty())
		{
			const char* targetName = EntityTargetName(entity);
			if (targetName == nullptr || link.buttonName != targetName)
				continue;
		}
		if (link.hasOrigin)
		{
			const Vector origin = CBotGlobals::entityOrigin(entity);
			const float dx = origin.x - link.origin[0];
			const float dy = origin.y - link.origin[1];
			const float dz = origin.z - link.origin[2];
			const float distSq = dx * dx + dy * dy + dz * dz;
			if (distSq < bestDistSq)
			{
				bestDistSq = distSq;
				nearest = entity;
			}
		}
		else
		{
			found.push_back(entity);
		}
	}
	if (link.hasOrigin && nearest != nullptr)
		found.push_back(nearest);
	return found;
}

void ParseDoorButtons()
{
	s_doorButtonsParsed = true;
	s_doorButtons.clear();
	const char* text = engine != nullptr ? engine->GetMapEntitiesString() : nullptr;
	const std::vector<EmpiresDoors::DoorButtonLink> links = EmpiresDoors::ParseDoorButtonLinks(text);
	for (const EmpiresDoors::DoorButtonLink& link : links)
	{
		// Timed auto-closing gates (e.g. Crossroads 15 s base gates with OnOut -> Close)
		// must not be pressed proactively by bots walking past.
		if (link.timed)
			continue;
		std::vector<edict_t*> doors = EntitiesNamed(link.doorName, "func_door");
		const std::vector<edict_t*> linearDoors = EntitiesNamed(link.doorName, "func_movelinear");
		doors.insert(doors.end(), linearDoors.begin(), linearDoors.end());
		if (doors.empty())
			continue;
		for (edict_t* button : MatchButtonsForLink(link))
			for (edict_t* door : doors)
			{
				DoorButton entry;
				entry.button = engine->IndexOfEdict(button);
				entry.door = engine->IndexOfEdict(door);
				entry.team = link.team;
				entry.origin = CBotGlobals::entityOrigin(button);
				s_doorButtons.push_back(entry);
				RCBOT_DIAG("[RCBOT2] door-button map button=%d(%s) door=%d(%s) team=%d at=(%.0f %.0f %.0f)\n",
					entry.button, link.buttonName.c_str(), entry.door, link.doorName.c_str(), link.team,
					entry.origin.x, entry.origin.y, entry.origin.z);
			}
	}
}
}

bool DoorButtonPressable(const DoorButton& entry)
{
	edict_t* button = INDEXENT(entry.button);
	edict_t* door = INDEXENT(entry.door);
	if (button == nullptr || button->IsFree() || door == nullptr || door->IsFree())
		return false;
	const char* cls = door->GetClassName();
	if (cls != nullptr && std::strcmp(cls, "func_movelinear") == 0)
	{
		Vector pos1, pos2;
		if (!DoorDatamapVector(door, "m_vecPosition1", pos1) ||
			!DoorDatamapVector(door, "m_vecPosition2", pos2) ||
			(pos2 - pos1).LengthSqr() <= 1.0f)
			return false;
		const Vector current = CBotGlobals::entityOrigin(door);
		return (current - pos1).LengthSqr() < 16.0f;
	}
	int state = -1;
	return DoorDatamapInt(door, "m_toggle_state", state) && state == 1;
}

bool DoorButtonLocked(const DoorButton& entry)
{
	int locked = 0;
	return DoorDatamapInt(INDEXENT(entry.button), "m_bLocked", locked) && (locked & 0xff) != 0;
}

bool FindDoorButton(int team, const Vector& from, float maxDistance, DoorButton& out)
{
	if (engine == nullptr || gpGlobals == nullptr)
		return false;
	if (!s_doorButtonsParsed)
		ParseDoorButtons();
	float best = maxDistance;
	bool found = false;
	for (const DoorButton& entry : s_doorButtons)
	{
		if (entry.team != 0 && entry.team != team)
			continue;
		const float distance = (entry.origin - from).Length2D();
		if (distance >= best || !DoorButtonPressable(entry))
			continue;
		best = distance;
		out = entry;
		found = true;
	}
	return found;
}

void LevelShutdown()
{
	s_doorButtonsParsed = false;
	s_doorButtons.clear();
	for (Route& route : s_routes)
	{
		if (route.active)
			finishRoute(route, RCBotNavigation::Result::CANCELLED,
				"navmesh-provider-level-shutdown");
		else
			resetRoute(route);
	}
}
}
