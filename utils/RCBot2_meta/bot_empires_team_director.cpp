// Team director runtime (TODO 5.4 / 5.8 / 5.28), see bot_empires_team_director.h.
// Every bot calls tickTeamDirector() from modThink; the board of its team is rebuilt at most every
// kUpdateSeconds from the team's own view: own CV, own buildings and their health, capture points,
// enemies and unfinished enemy buildings next to own buildings.
#include "bot.h"
#include "bot_cvars.h"

int EmpiresVehicleArmorSide(const edict_t* e, int side); // bot_empires_vehicle.cpp
#include "bot_empires.h"
#include "bot_empires_internal.h"
#include "bot_empires_binary.h"
#include "bot_empires_lawliet.h"
#include "bot_empires_team_director.h"
#include "bot_empires_goal_roam.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_world_snapshot.h"
#include "bot_empires_threat_map.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_mods.h"
#include "bot_navmesh_api.h"
#include "server_class.h"
#include "iplayerinfo.h"
#include "tier1/strtools.h"
#include "toolframework/itoolentity.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

extern IVEngineServer* engine;
extern IPlayerInfoManager* playerinfomanager;
extern IServerPluginHelpers* helpers;
extern IServerTools* servertools;

bool EmpiresCapturePointOnMesh(const CEmpiresMod::CapturePointObservation& point); // bot_empires_objective.cpp
bool EmpiresCommanderOrderIsOurs(int team, int client); // bot_empires_commander_orders.cpp
int EmpiresVehicleReadInt(const CBotEmpires* bot, const edict_t* e, const char* prop, int fallback); // bot_empires_vehicle.cpp
int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp
bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle); // bot_empires_vehicle.cpp

using namespace EmpiresTeamDirector;

namespace
{
constexpr float kUpdateSeconds = 1.5f;
constexpr float kLogEvery = 30.0f;
// Alert stays this long after the last trigger. 15 s let alerts at a forward refinery come back 1-12 s after
// the defender left (palmbay 171039: the only free BE bot swapped 6x); 40 s matches kRoleMinSeconds.
constexpr float kAlertHold = 40.0f;
constexpr float kStabilizeHold = 60.0f;
constexpr float kEnemyInfantryRadius = 1500.0f;
constexpr float kEnemyVehicleRadius = 2500.0f;
constexpr float kEnemyBuildingRadius = 2000.0f;
constexpr float kForwardBarracks = 3000.0f; // barracks this far from its CV counts as forward
constexpr float kFlagAvoid = 120.0f;

struct HealthSample
{
	int serial = -1;
	int health = 0;
};

struct TeamState
{
	Board board;
	float nextUpdate = 0.0f;
	float nextLog = 0.0f;
	float engineerQuotaNext = 0.0f;
	float dynamicClassNext = 0.0f;
	int armorSeen = 0; // most enemy vehicles known within rcbot_empires_armor_memory
	float armorSeenAt = -1.0e9f;
	std::string lastSignature;
	float alertUntil = -1.0f;
	float allDefendUntil = -1.0f; // TODO 32 CV-critical all-in base defense
	float baseSiegeUntil = -1.0f; // TODO 70 main-base BASE_SIEGE hysteresis (18 s)
	int siegeKillSpawns = 0;
	int siegeGrenadierKillSpawns = 0;
	int siegeEngineerKillSpawns = 0;
	bool buildupLogged = false;
	int alertScore = 0;       // threat score of board.alert's own building, last time it triggered
	float alertSeen = -1.0f;  // last time board.alert's building triggered itself
	Stabilization stabilization;
	int coreCounts[4] = { -1, -1, -1, -1 }; // barracks, factory, refinery, radar
	std::unordered_map<int, HealthSample> health;
	std::unordered_map<int, FlagPushProgress> flagProgress;
	std::unordered_map<int, ResourcePushScout> resourceProgress;
	std::unordered_map<int, float> pushAvoid;   // flag/resource entity -> avoided until
	int lastRole[kMaxClients] = {};
	int squadLane[kMaxClients] = {};            // P1-b: persistent pure-bot squad -> FLANK_A/B/C binding
	float squadLaneSince[kMaxClients] = {};     // game time squad bound to current lane (hysteresis)
	int squadStickyGoal[kMaxClients] = {};      // Playtest 10.12.: sticky push goal entity per squad
	int engLane[kMaxClients] = {};              // P1-b: persistent lane for squadless field engineers
	VehicleGrace vfGrace;      // rcbot_empires_vehicle_vf_grace, once per map
	int lastGoalEntity[kMaxClients] = {};      // flank diagnostic: last logged goal entity (-2 = none)
	DeathMemory deaths;        // TODO 8.1 hot zones
	float roleSince[kMaxClients] = {};          // game time the current role was given
	std::unordered_map<int, int> flagOwner;     // flag entity -> last known owner (gain/loss log)
	EmpiresTeamIntel::Board intel;              // 3.20 fair enemy contacts
	int intelSources[6] = {};                   // diagnostic: upserts per IntelSource since the last log
	int intelTraces = 0;                        // diagnostic: LOS traces since the last log
	int intelHidden = 0;                        // diagnostic: enemy candidates not known since the last log
	EmpiresThreatMap::Map threat;               // rcbot_empires_threat_map, rebuilt every kUpdateSeconds
	double threatUsSum = 0.0;                   // diagnostic: update time since the last threat-map line
	double threatUsMax = 0.0;
	int threatUpdates = 0;
	float nextThreatLog = 0.0f;
	EmpiresThreatMap::VehicleDangerMemory vehicleDanger;
	EmpiresGoalRoam::TeamGatedFlagMemory gatedFlags;
	std::unordered_map<int, bool> defendingBuildings; // TODO 63: < 50% hysteresis until >= 75%
	int lastLaneDefendEntity[4] = { -1, -1, -1, -1 };
};
TeamState s_team[4];

// 3.20: what an enemy entity is for the board (-1 = not a contact).
EmpiresTeamIntel::ContactKind IntelKindOf(const CBotEmpires* reader, edict_t* e)
{
	if (e == nullptr || e->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return EmpiresTeamIntel::CONTACT_NONE;
	const int index = engine->IndexOfEdict(e);
	if (index >= 1 && index <= gpGlobals->maxClients)
		return EmpiresTeamIntel::CONTACT_INFANTRY;
	const char* cls = e->GetClassName();
	if (cls == nullptr)
		return EmpiresTeamIntel::CONTACT_NONE;
	if (std::strcmp(cls, "emp_nf_commander") == 0 || std::strcmp(cls, "emp_imp_commander") == 0)
		return EmpiresTeamIntel::CONTACT_ENEMY_CV;
	if (std::strcmp(cls, "emp_vehicle") == 0)
	{
		const int chassis = reader != nullptr ? EmpiresVehicleReadInt(reader, e, "m_iChassis", -1) : -1;
		if (chassis >= 0)
		{
			if (chassis >= 14 && chassis <= 16)
				return EmpiresTeamIntel::CONTACT_ENEMY_CV;
			if (chassis == 1 || chassis == 9)
				return EmpiresTeamIntel::CONTACT_APC;
		}
		return EmpiresTeamIntel::CONTACT_VEHICLE;
	}
	if (std::strncmp(cls, "emp_building_", 13) == 0 || std::strncmp(cls, "emp_eng_", 8) == 0)
		return EmpiresTeamIntel::CONTACT_BUILDING;
	return EmpiresTeamIntel::CONTACT_NONE;
}

void SetGoal(Goal& goal, int entity, const Vector& at, const char* kind)
{
	goal.entity = entity;
	goal.pos[0] = at.x;
	goal.pos[1] = at.y;
	goal.pos[2] = at.z;
	goal.kind = kind;
}

Vector GoalVector(const Goal& goal)
{
	return Vector(goal.pos[0], goal.pos[1], goal.pos[2]);
}

// Own building weight for the base alert, 0 = not watched (turrets, walls, cameras, mines).
int WatchedWeight(const char* cls, const char*& kind)
{
	kind = "";
	if (std::strstr(cls, "turret") != nullptr || std::strstr(cls, "wall") != nullptr ||
		std::strstr(cls, "camera") != nullptr || std::strstr(cls, "eng_radar") != nullptr ||
		std::strstr(cls, "recycle") != nullptr)
		return 0;
	if (std::strstr(cls, "barracks") != nullptr) { kind = "barracks"; return 4; }
	if (std::strstr(cls, "vehiclefactory") != nullptr) { kind = "factory"; return 4; }
	if (std::strstr(cls, "refinery") != nullptr) { kind = "refinery"; return 3; }
	if (std::strstr(cls, "radar") != nullptr) { kind = "radar"; return 2; }
	if (std::strstr(cls, "armory") != nullptr) { kind = "armory"; return 2; }
	if (std::strstr(cls, "repairstation") != nullptr) { kind = "repairpad"; return 1; }
	return 0;
}

int CoreSlot(const char* kind)
{
	if (std::strcmp(kind, "barracks") == 0) return 0;
	if (std::strcmp(kind, "factory") == 0) return 1;
	if (std::strcmp(kind, "refinery") == 0) return 2;
	if (std::strcmp(kind, "radar") == 0) return 3;
	return -1;
}

// Team tickets: CEmpTeam "tickets_balance" (NetworkVar at +0x3cc, the value
// CEmpLogicTicketListener::GetTeamCount 0x63cd50 reports). Team number from m_iTeamNum, raw +0x3a8.
bool ReadTeamTickets(const CBotEmpires* reader, int team, float& tickets)
{
	// CEmpTeam is never a player slot; a client slot punted while the server hibernated keeps a
	// dangling networkable (crash in ReadTeamTickets on wake-up, run 20261126-114539).
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetNetworkable() == nullptr)
			continue;
		ServerClass* cls = e->GetNetworkable()->GetServerClass();
		if (cls == nullptr || std::strcmp(cls->GetName(), "CEmpTeam") != 0)
			continue;
		CBaseEntity* base = e->GetUnknown() != nullptr ? e->GetUnknown()->GetBaseEntity() : nullptr;
		int number = EmpiresVehicleReadInt(reader, e, "m_iTeamNum", -1);
		if (number < 0 && base != nullptr && EmpiresBinaryOffsetsTrusted())
			number = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(base) + 0x3a8);
		if (number != team)
			continue;
		SendProp* prop = cls->m_pTable != nullptr ? UTIL_FindSendProp(cls->m_pTable, "tickets_balance") : nullptr;
		unsigned offset = 0;
		if (prop != nullptr && prop->GetType() == DPT_Float &&
			UTIL_FindSendPropInfo(cls, "tickets_balance", &offset) && offset != 0)
		{
			CClassInterfaceValue value(cls->m_pNetworkName, "tickets_balance", 0);
			value.findOffset();
			if (const float* p = value.getFloatPointer(e))
			{
				tickets = *p;
				return true;
			}
		}
		if (base != nullptr && EmpiresBinaryOffsetsTrusted())
		{
			tickets = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(base) + 0x3cc);
			return tickets >= 0.0f && tickets < 1.0e6f;
		}
		return false;
	}
	return false;
}

bool SnapToMesh(const Vector& at, float radius, Vector& out)
{
	if (!RCBotNavMesh::IsLoaded())
	{
		out = at;
		return true;
	}
	return RCBotNavMesh::ClosestPointOnMesh(at, radius, out);
}

// Walkable spot in front of an object (building, resource pad, CV) on the side toward `from`: the
// object's own origin sits inside its hull or prop (crossroads dev_check 20261121-153156: push to a
// resource point ended 66 away with 10 no-progress retries; 20261122-213339: barracks offset 300
// landed inside the 1120-wide barracks box).
bool ApproachSpot(const Vector& target, bool fromKnown, const Vector& from, float offset, Vector& out)
{
	Vector baseDir(1.0f, 0.0f, 0.0f);
	if (fromKnown)
	{
		Vector dir = from - target;
		dir.z = 0.0f;
		const float len = dir.Length2D();
		if (len > 1.0f)
			baseDir = dir / len;
	}
	bool fallbackFound = false;
	Vector fallback;
	static const float kAngles[] = { 0.0f, 0.785398f, -0.785398f, 1.570796f, -1.570796f, 2.356194f, -2.356194f, 3.141593f };
	for (float extra : { 0.0f, 250.0f, 500.0f, 750.0f })
	{
		const float r = offset + extra;
		for (float a : kAngles)
		{
			const Vector dir(baseDir.x * std::cos(a) - baseDir.y * std::sin(a),
				baseDir.x * std::sin(a) + baseDir.y * std::cos(a), 0.0f);
			const Vector probe = target + dir * r;
			Vector candidate;
			if (!SnapToMesh(probe, 350.0f, candidate))
				continue;
			if (!fallbackFound)
			{
				fallback = candidate;
				fallbackFound = true;
			}
			if (!RCBotNavMesh::IsLoaded() || !RCBotNavMesh::PointNearBuilding(candidate, 48.0f))
			{
				out = candidate;
				return true;
			}
		}
	}
	if (fallbackFound)
	{
		out = fallback;
		return true;
	}
	return SnapToMesh(target, 500.0f, out);
}

struct Candidate
{
	int entity;
	Vector spot;
	const char* kind;
	float sortKey;
};
} // namespace

static float s_vehicleBuyReadySince[4] = {-1.0f, -1.0f, -1.0f, -1.0f};

const Board* EmpiresTeamDirectorBoard(int team)
{
	if (team < 2 || team > 3 || s_team[team].board.updatedAt < 0.0f)
		return nullptr;
	return &s_team[team].board;
}

bool EmpiresTeamDirectorBaseAlertActive(int team)
{
	const Board* b = EmpiresTeamDirectorBoard(team);
	return b != nullptr && b->phase == PHASE_BASE_ALERT;
}

float EmpiresTeamDirectorVehicleBuyWait(int team, bool ready, bool reset)
{
	if (team < 0 || team >= 4 || gpGlobals == nullptr)
		return 0.0f;
	if (reset || !ready)
	{
		s_vehicleBuyReadySince[team] = -1.0f;
		return 0.0f;
	}
	const float now = gpGlobals->curtime;
	if (s_vehicleBuyReadySince[team] < 0.0f || now < s_vehicleBuyReadySince[team])
		s_vehicleBuyReadySince[team] = now;
	return now - s_vehicleBuyReadySince[team];
}

static float EffectiveVehicleGraceSeconds(int team)
{
	const bool mapExempt = gpGlobals != nullptr && MapDisablesVehicleGrace(gpGlobals->mapname.ToCStr());
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : -1.0f;
	const float factoryAt = (team >= 0 && team < 4) ? s_team[team].vfGrace.factoryAt : -1.0f;
	return EffectiveVehicleGraceForMatchTime(rcbot_empires_vehicle_vf_grace.GetFloat(), mapExempt, now, factoryAt);
}

float EmpiresTeamDirectorVehicleGraceLeft(int team)
{
	if (team < 0 || team >= 4 || gpGlobals == nullptr)
		return 0.0f;
	return s_team[team].vfGrace.remaining(gpGlobals->curtime, EffectiveVehicleGraceSeconds(team));
}

void EmpiresTeamDirectorNotifyFactoryReady(int team)
{
	if (team < 0 || team >= 4 || gpGlobals == nullptr)
		return;
	TeamState& state = s_team[team];
	if (state.vfGrace.factoryAt >= 0.0f)
		return;
	const float now = gpGlobals->curtime;
	const bool mapExempt = MapDisablesVehicleGrace(gpGlobals->mapname.ToCStr());
	const float configured = rcbot_empires_vehicle_vf_grace.GetFloat();
	state.vfGrace.update(now, true, false);
	const float grace = EffectiveVehicleGraceSeconds(team);
	RCBOT_DIAG("[RCBOT2] vf-grace team=%d start t=%.0f seconds=%.0f\n", team, now, grace);
	if (!state.vfGrace.loggedEnd && !state.vfGrace.blocks(now, grace))
	{
		state.vfGrace.loggedEnd = true;
		RCBOT_DIAG("[RCBOT2] vf-grace team=%d end reason=%s t=%.0f after=0\n", team,
			mapExempt ? "map-exempt" : (configured <= 0.0f ? "off" : (grace <= 0.0f ? "late-match" : "elapsed")), now);
	}
}

void EmpiresTeamDirectorLevelReset()
{
	for (TeamState& state : s_team)
		state = TeamState();
	for (float& t : s_vehicleBuyReadySince)
		t = -1.0f;
}

void EmpiresTriggerEngineerQuotaNow(int team)
{
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	s_team[team].engineerQuotaNext = 0.0f;
	s_team[team].nextUpdate = 0.0f;
}

bool EmpiresFairIntelEnabled(int team)
{
	return (team == EMP_TEAM_NF || team == EMP_TEAM_BE) &&
		EmpiresTeamIntel::FairIntelEnabledForTeam(rcbot_empires_fair_intel.GetInt(), team);
}

bool EmpiresNearFreeResourcePoint(const Vector& at, const float radius)
{
	const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
	for (const EmpiresSnapshotPoint& r : snap.resources)
	{
		if ((r.origin - at).Length2D() >= radius)
			continue;
		bool taken = false;
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
			taken = taken || (b.isRefinery && (b.origin - r.origin).Length2D() < 300.0f);
		if (!taken)
			return true;
	}
	return false;
}

const EmpiresTeamIntel::Board* EmpiresTeamIntelBoard(int team)
{
	return EmpiresFairIntelEnabled(team) ? &s_team[team].intel : nullptr;
}

bool EmpiresTeamIntelKnownPos(int team, edict_t* enemy, Vector& at)
{
	if (enemy == nullptr || enemy->IsFree() || engine == nullptr || gpGlobals == nullptr)
		return false;
	if (!EmpiresFairIntelEnabled(team))
	{
		at = CBotGlobals::entityOrigin(enemy);
		return true;
	}
	const EmpiresTeamIntel::Contact* c = EmpiresTeamIntel::FindContact(s_team[team].intel, engine->IndexOfEdict(enemy),
		enemy->m_NetworkSerialNumber, gpGlobals->curtime);
	if (c == nullptr)
		return false;
	at = Vector(c->pos[0], c->pos[1], c->pos[2]);
	return true;
}

bool EmpiresTeamIntelKnows(int team, edict_t* enemy)
{
	Vector at;
	return EmpiresTeamIntelKnownPos(team, enemy, at);
}

void EmpiresTeamIntelReportSight(const CBotEmpires* reporter, edict_t* enemy)
{
	if (reporter == nullptr || enemy == nullptr || enemy->IsFree() || gpGlobals == nullptr || engine == nullptr)
		return;
	const int team = CClassInterface::getTeam(reporter->getEdict());
	if (!EmpiresFairIntelEnabled(team) || CClassInterface::getTeam(enemy) == team)
		return;
	const EmpiresTeamIntel::ContactKind kind = IntelKindOf(reporter, enemy);
	if (kind == EmpiresTeamIntel::CONTACT_NONE)
		return;
	const Vector at = CBotGlobals::entityOrigin(enemy);
	const float pos[3] = { at.x, at.y, at.z };
	if (EmpiresTeamIntel::Upsert(s_team[team].intel, engine->IndexOfEdict(enemy), enemy->m_NetworkSerialNumber, kind,
			EmpiresTeamIntel::SOURCE_SIGHT, pos, gpGlobals->curtime))
		++s_team[team].intelSources[0]; // slot 0: bot sight reports
}

bool EmpiresTeamIntelEnemyBase(int team, Vector& at, bool& live)
{
	live = false;
	if ((team != EMP_TEAM_NF && team != EMP_TEAM_BE) || gpGlobals == nullptr)
		return false;
	float pos[3];
	if (!EmpiresTeamIntel::EnemyBaseAnchor(s_team[team].intel, gpGlobals->curtime, pos, live))
		return false;
	at = Vector(pos[0], pos[1], pos[2]);
	return true;
}

namespace
{
// Hands the team's active hot zones to the route cost (TODO 8.1).
void PushHotZones(int team, const DeathMemory& memory, float now)
{
	Vector centers[kMaxHotZones];
	float radii[kMaxHotZones];
	int count = 0;
	for (const HotZone& zone : memory.zone)
		if (zone.active(now))
		{
			centers[count] = Vector(zone.center[0], zone.center[1], zone.center[2]);
			radii[count] = zone.radius;
			++count;
		}
	RCBotNavMesh::SetTeamHotZones(team, centers, radii, count);
}

void ExpireHotZones(int team, float now)
{
	DeathMemory& memory = s_team[team].deaths;
	bool changed = false;
	for (int z = 0; z < kMaxHotZones; ++z)
	{
		HotZone& zone = memory.zone[z];
		if (zone.radius <= 0.0f || zone.active(now))
			continue;
		RCBOT_DIAG("[RCBOT2] director hot-zone end team=%d zone=%d pos=(%.0f %.0f %.0f) deaths=%d\n", team, z,
			zone.center[0], zone.center[1], zone.center[2], zone.deaths);
		zone = HotZone();
		changed = true;
	}
	if (changed)
		PushHotZones(team, memory, now);
}
} // namespace

namespace
{
Vector g_testKillAt;
float g_testKillRadius = 0.0f;
int g_testKillTeam = 0;
bool g_testKillMark[kMaxClients] = {};
} // namespace

void EmpiresTestKillZoneArm(float x, float y, float z, float radius, int team)
{
	g_testKillAt = Vector(x, y, z);
	g_testKillRadius = radius;
	g_testKillTeam = team;
	RCBOT_DIAG("[RCBOT2] test-kill-zone armed pos=(%.0f %.0f %.0f) radius=%.0f team=%d\n", x, y, z, radius, team);
}

bool EmpiresTestKillZoneHit(edict_t* bot, int team, const Vector& at)
{
	if (g_testKillRadius <= 0.0f || bot == nullptr || engine == nullptr || (g_testKillTeam != 0 && team != g_testKillTeam))
		return false;
	const int client = engine->IndexOfEdict(bot);
	if (client <= 0 || client >= kMaxClients || g_testKillMark[client] || Dist2D(at, g_testKillAt) > g_testKillRadius ||
		std::fabs(at.z - g_testKillAt.z) > 200.0f)
		return false;
	g_testKillMark[client] = true;
	return true;
}

bool EmpiresTestKillZoneTake(int client)
{
	if (client <= 0 || client >= kMaxClients || !g_testKillMark[client])
		return false;
	g_testKillMark[client] = false;
	return true;
}

void EmpiresTeamDirectorRecordDeath(int team, float x, float y, float z, int userId, const char* how)
{
	if (gpGlobals == nullptr || team < 2 || team > 3 || !rcbot_empires_hot_zones.GetBool())
		return;
	const float now = gpGlobals->curtime;
	DeathMemory& memory = s_team[team].deaths;
	const float at[3] = { x, y, z };
	int zoneIndex = -1;
	const HotResult result = RecordDeath(memory, at, now, zoneIndex);
	RCBOT_DIAG("[RCBOT2] director death team=%d userid=%d how=%s pos=(%.0f %.0f %.0f) hot=%s zone=%d\n", team, userId,
		how != nullptr ? how : "", x, y, z, result == HOT_NEW ? "new" : (result == HOT_EXTEND ? "extend" : "none"),
		zoneIndex);
	if (result == HOT_NONE)
		return;
	const HotZone& zone = memory.zone[zoneIndex];
	if (result == HOT_NEW)
		RCBOT_DIAG("[RCBOT2] director hot-zone team=%d zone=%d pos=(%.0f %.0f %.0f) radius=%.0f deaths=%d window=%.0f secs=%.0f\n",
			team, zoneIndex, zone.center[0], zone.center[1], zone.center[2], zone.radius, zone.deaths,
			kHotDeathWindow, kHotZoneSeconds);
	PushHotZones(team, memory, now);
}

void EmpiresTeamDirectorRecordVehicleLoss(int team, float x, float y, float z, int vehicleIndex, const char* how)
{
	if (gpGlobals == nullptr || (team != EMP_TEAM_NF && team != EMP_TEAM_BE) ||
		rcbot_empires_vehicle_danger_cost.GetFloat() <= 0.0f)
		return;
	const float now = gpGlobals->curtime;
	if (!EmpiresThreatMap::RecordVehicleLoss(s_team[team].vehicleDanger, x, y, z, vehicleIndex, now))
		return;
	RCBOT_DIAG("[RCBOT2] vehicle-danger loss team=%d veh=%d how=%s pos=(%.0f %.0f %.0f)\n",
		team, vehicleIndex, how != nullptr ? how : "?", x, y, z);
}

void EmpiresTeamDirectorMarkFlagNoPath(int team, int entity, unsigned blockGen)
{
	if (gpGlobals == nullptr || (team != EMP_TEAM_NF && team != EMP_TEAM_BE) || entity <= 0)
		return;
	if (s_team[team].gatedFlags.RecordNoPath(entity, blockGen, gpGlobals->curtime))
	{
		RCBOT_DIAG("[RCBOT2] team-director gated-flag-suppress team=%d entity=%d block_gen=%u secs=%.0f\n",
			team, entity, blockGen, EmpiresGoalRoam::kTeamGatedFlagSeconds);
	}
}

bool EmpiresTeamDirectorIsFlagNoPath(int team, int entity, unsigned blockGen)
{
	if (gpGlobals == nullptr || (team != EMP_TEAM_NF && team != EMP_TEAM_BE) || entity <= 0)
		return false;
	return s_team[team].gatedFlags.IsBlocked(entity, blockGen, gpGlobals->curtime);
}

namespace
{
// Turret upgrade level and reach from model name (verified against Empires 2.39 scripts_000.vpk).
int ThreatTurretLevel(edict_t* e)
{
	IServerEntity* entity = e != nullptr ? e->GetIServerEntity() : nullptr;
	const char* model = entity != nullptr ? STRING(entity->GetModelName()) : nullptr;
	return EmpiresThreatMap::TurretLevelFromModel(model);
}

float ThreatTurretRange(edict_t* e)
{
	return EmpiresThreatMap::MgTurretRangeForLevel(ThreatTurretLevel(e));
}

// rcbot_empires_threat_map: rebuilds the team's grid from fair knowledge only (intel contacts,
// hot zones, own damage events). Needs fair intel for the team, else the map stays empty.
template <typename BuiltFn>
void UpdateThreatMap(int team, TeamState& state, float now, BuiltFn isBuilt)
{
	EmpiresThreatMap::Map& map = state.threat;
	if (!rcbot_empires_threat_map.GetBool() || !EmpiresFairIntelEnabled(team))
	{
		if (map.built)
			map.Reset();
		return;
	}
	const auto start = std::chrono::steady_clock::now();
	map.Clear();
	int stampedTurrets[16] = {};
	int stampedTurretCount = 0;
	for (const EmpiresTeamIntel::Contact& c : state.intel.contacts)
	{
		if (!c.active(now))
			continue;
		const float age = now - c.seenAt;
		const float ttl = c.expiresAt - c.seenAt;
		switch (c.kind)
		{
		case EmpiresTeamIntel::CONTACT_INFANTRY:
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_INFANTRY, c.pos[0], c.pos[1], age, ttl);
			break;
		case EmpiresTeamIntel::CONTACT_VEHICLE:
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_VEHICLE, c.pos[0], c.pos[1], age, ttl);
			break;
		case EmpiresTeamIntel::CONTACT_APC:
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_APC, c.pos[0], c.pos[1], age, ttl);
			break;
		case EmpiresTeamIntel::CONTACT_BUILDING:
		{
			// TODO 74: Match all built enemy MG turret classes (incl. map-placed emp_building_nf_mgturret /
			// emp_building_imp_mgturret) and feed fair-intel Lv2/Lv3 turrets into the team turret threat registry.
			edict_t* e = engine->PEntityOfEntIndex(c.entity);
			const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
			if (cls == nullptr || e->m_NetworkSerialNumber != c.serial ||
				!EmpiresThreatMap::IsEmpiresMgTurretClass(cls))
				break;
			if (!isBuilt(e))
				break;
			const int level = ThreatTurretLevel(e);
			const float range = EmpiresThreatMap::MgTurretRangeForLevel(level);
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_TURRET, c.pos[0], c.pos[1], 0.0f, 0.0f, range);
			if (stampedTurretCount < 16)
				stampedTurrets[stampedTurretCount++] = c.entity;
			if (level >= 2)
				EmpiresNoteFairIntelMgTurret(team, c.entity, Vector(c.pos[0], c.pos[1], c.pos[2]), level, range, now);
			break;
		}
		default:
			break; // enemy CV carries no weapon
		}
	}
	// Also stamp any team-confirmed shooting MG turrets not currently in intel contacts (fair intel:
	// a teammate was shot by them), deduplicated by entity index so Lv2/Lv3 killzones stay hot.
	EmpiresThreatMap::TurretThreatEntry activeThreats[EmpiresThreatMap::kMaxTeamTurretThreats];
	const int threatCount = EmpiresGetTeamTurretThreats(team, activeThreats, EmpiresThreatMap::kMaxTeamTurretThreats);
	for (int i = 0; i < threatCount; ++i)
	{
		bool alreadyStamped = false;
		for (int s = 0; s < stampedTurretCount; ++s)
		{
			if (stampedTurrets[s] == activeThreats[i].entity)
			{
				alreadyStamped = true;
				break;
			}
		}
		if (!alreadyStamped && activeThreats[i].range > 0.0f)
		{
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_TURRET,
				activeThreats[i].pos[0], activeThreats[i].pos[1], 0.0f, 0.0f, activeThreats[i].range);
		}
	}
	for (const HotZone& zone : state.deaths.zone)
		if (zone.active(now))
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_HOT_ZONE, zone.center[0], zone.center[1], 0.0f, 0.0f,
				zone.radius);
	for (const EmpiresTeamIntel::DamageEvent& d : state.intel.damageEvents)
		if (d.active(now))
			EmpiresThreatMap::AddSource(map, EmpiresThreatMap::SRC_OWN_DAMAGE, d.ownPos[0], d.ownPos[1], now - d.at,
				EmpiresTeamIntel::kTtlDamageEvent);
	map.built = true;
	const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
	state.threatUsSum += us;
	state.threatUsMax = (std::max)(state.threatUsMax, us);
	++state.threatUpdates;
	if (now >= state.nextThreatLog)
	{
		state.nextThreatLog = now + kLogEvery;
		RCBOT_DIAG("[RCBOT2] threat-map team=%d updates=%d us_avg=%.1f us_max=%.1f sources=%d peak=%.1f hot=%d blocks=%d\n",
			team, state.threatUpdates, state.threatUsSum / (std::max)(1, state.threatUpdates), state.threatUsMax,
			map.sources, map.peak, EmpiresThreatMap::HotCells(map, 1.0f), EmpiresThreatMap::ActiveBlocks(map, now));
		state.threatUsSum = 0.0;
		state.threatUsMax = 0.0;
		state.threatUpdates = 0;
	}
}

// TODO 28c: Push active destroyed-vehicle circles + fair-intel built enemy ML/MG turrets
// into RCBotNavMesh::SetTeamVehicleDangerZones as soft vehicle route cost (never blocking).
template <typename BuiltFn>
void PushVehicleDangerZones(int team, const TeamState& state, float now, BuiltFn isBuilt)
{
	if (rcbot_empires_vehicle_danger_cost.GetFloat() <= 0.0f)
	{
		RCBotNavMesh::SetTeamVehicleDangerZones(team, nullptr, nullptr, nullptr, 0);
		return;
	}
	Vector centers[RCBotNavMesh::kMaxTeamVehicleDangerZones];
	float radii[RCBotNavMesh::kMaxTeamVehicleDangerZones];
	float weights[RCBotNavMesh::kMaxTeamVehicleDangerZones];
	int count = 0;
	for (const EmpiresThreatMap::VehicleDangerSlot& s : state.vehicleDanger.slots)
	{
		const float w = EmpiresThreatMap::VehicleDangerDecayWeight(s, now);
		if (w <= 0.05f || count >= RCBotNavMesh::kMaxTeamVehicleDangerZones)
			continue;
		centers[count] = Vector(s.pos[0], s.pos[1], s.pos[2]);
		radii[count] = s.radius;
		weights[count] = w;
		++count;
	}
	if (EmpiresFairIntelEnabled(team))
	{
		for (const EmpiresTeamIntel::Contact& c : state.intel.contacts)
		{
			if (!c.active(now) || c.kind != EmpiresTeamIntel::CONTACT_BUILDING ||
				count >= RCBotNavMesh::kMaxTeamVehicleDangerZones)
				continue;
			edict_t* e = engine->PEntityOfEntIndex(c.entity);
			const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
			if (cls == nullptr || e->m_NetworkSerialNumber != c.serial || !isBuilt(e))
				continue;
			const bool isMl = EmpiresThreatMap::IsEmpiresMlTurretClass(cls);
			const bool isMg = !isMl && EmpiresThreatMap::IsEmpiresMgTurretClass(cls);
			if (!isMl && !isMg)
				continue;
			const int turretLvl = ThreatTurretLevel(e);
			centers[count] = Vector(c.pos[0], c.pos[1], c.pos[2]);
			radii[count] = isMl ? EmpiresThreatMap::MlTurretVehicleDangerRadiusForLevel(turretLvl) : 750.0f;
			weights[count] = isMl ? EmpiresThreatMap::MlTurretVehicleDangerWeightForLevel(turretLvl)
				: EmpiresThreatMap::kEnemyMgTurretDangerWeight;
			++count;
		}
	}
	RCBotNavMesh::SetTeamVehicleDangerZones(team, centers, radii, weights, count);
}
} // namespace

float EmpiresThreatAt(int team, const Vector& at, bool vehicleOnly)
{
	if (team < 0 || team >= 4 || !rcbot_empires_threat_map.GetBool() || !s_team[team].threat.built)
		return -1.0f;
	return EmpiresThreatMap::Sample(s_team[team].threat, at.x, at.y,
		vehicleOnly ? EmpiresThreatMap::CH_VEHICLE : EmpiresThreatMap::CH_TOTAL);
}

void EmpiresThreatMarkVehicleBlock(int team, int building, const Vector& at)
{
	if (team < 0 || team >= 4 || gpGlobals == nullptr || !rcbot_empires_threat_map.GetBool() || !s_team[team].threat.built)
		return;
	EmpiresThreatMap::MarkBlock(s_team[team].threat, building, at.x, at.y, gpGlobals->curtime);
}

bool EmpiresThreatBuildingBlocked(int team, edict_t* building)
{
	if (team < 0 || team >= 4 || building == nullptr || building->IsFree() || engine == nullptr || gpGlobals == nullptr ||
		!rcbot_empires_threat_map.GetBool() || !s_team[team].threat.built)
		return false;
	const Vector at = CBotGlobals::entityOrigin(building);
	EmpiresThreatMap::Block block;
	return EmpiresThreatMap::BuildingBlocked(s_team[team].threat, engine->IndexOfEdict(building), at.x, at.y,
		gpGlobals->curtime, block);
}

// Engineer quota (user 28.11.: at least one engineer per squad plus the commander, at 11 players rather 4 in
// all). 10-bot DMZ 20261128-112725: the only engineer per team became commander, a refinery 10,500 HU from the
// CV was never built, NF bought 1 vehicle and BE none. Counts field engineers (class or pending switch, not the
// seated commander); below the quota one bot is chosen and switches at its next death.
bool CBotEmpires::tickEmpiresEngineerQuota(int team, float now)
{
	const int setting = rcbot_empires_engineer_quota.GetInt();
	if (setting == 0 || team < 0 || team >= 4)
		return false;
	if (s_team[team].engineerQuotaNext > now + 10.0f)
		s_team[team].engineerQuotaNext = 0.0f;
	if (now < s_team[team].engineerQuotaNext)
		return false;
	s_team[team].engineerQuotaNext = now + 5.0f;
	struct Candidate
	{
		CBotEmpires* bot;
		int classId;
		bool dead;
		int squad;
	};
	std::vector<Candidate> candidates;
	bool squadHasEngineer[kMaxClients] = {};
	int squadEngineers[kMaxClients] = {};
	int squadMembers[kMaxClients] = {};
	int players = 0, field = 0, grenadiers = 0;
	for (int i = 1; i <= gpGlobals->maxClients && i < kMaxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected() || info->IsHLTV() || info->GetTeamIndex() != team || EmpiresIsEngibot(e))
			continue;
		++players;
		bool commander = false;
		if (CEmpiresMod::readCommanderFlag(e, commander) && commander)
			continue;
		int classId = -1;
		bool desired = false, desiredKnown = false;
		const char* classProperty = nullptr;
		readEmpiresClass(e, classId, desired, desiredKnown, classProperty);
		CBot* bot = info->IsFakeClient() ? CBots::getBotPointer(e) : nullptr;
		CBotEmpires* emp = bot != nullptr ? static_cast<CBotEmpires*>(bot) : nullptr;
		if (emp != nullptr && emp->empiresPlannedClass() >= EMP_CLASS_SCOUT && emp->empiresPlannedClass() <= EMP_CLASS_ENGINEER)
			classId = emp->empiresPlannedClass(); // a pending switch counts as done
		int squad = 0;
		readEmpiresIntProperty(e, "m_iSquad", squad);
		if (squad <= 0 || squad >= kMaxClients)
			squad = 0;
		if (classId == EMP_CLASS_ENGINEER)
		{
			// The engineer on his way into the CV is the commander-to-be.
			if (emp != nullptr && emp->m_commanderEntry.stage != 0)
				continue;
			++field;
			if (squad > 0)
			{
				squadHasEngineer[squad] = true;
				++squadEngineers[squad];
				++squadMembers[squad];
			}
			continue;
		}
		if (squad > 0)
			++squadMembers[squad];
		if (classId == EMP_CLASS_GRENADIER)
			++grenadiers;
		if (emp == nullptr || emp->m_classSwitch.pending || emp->m_commanderEntry.stage != 0 ||
			emp->m_commanderBuild.stage != 0 || emp->m_vehicle.stage != EmpiresVehicleStage::NONE ||
			EmpiresLawlietIsCrew(team, i))
			continue;
		candidates.push_back({ emp, classId, info->IsDead() || info->GetHealth() <= 0, squad });
	}
	// Engineers per squad (user 28.11.: a squad should have 2 engineers, so it builds its own refinery;
	// coast 20261128-164103: squads held unbuilt refineries while builders walked 9,000-12,700 from the base).
	// A squad of n bots wants min(per squad, (n + 1) / 2) engineers; a short squad is filled before the
	// team quota counts.
	const int perSquad = setting < 0 ? (std::max)(0, rcbot_empires_squad_engineers.GetInt()) : 0;
	const auto squadShort = [&](int squad) {
		return perSquad > 0 && squad > 0 && squadEngineers[squad] < (std::min)(perSquad, (squadMembers[squad] + 1) / 2);
	};
	bool anyShort = false;
	for (const Candidate& c : candidates)
		anyShort = anyShort || squadShort(c.squad);
	const int quota = setting > 0 ? setting : (std::max)(1, (players + 2) / 4);
	const int cap = setting < 0 ? EngineerCap(players, quota, rcbot_empires_engineer_max_share.GetInt()) : 1000;
	if (field >= cap)
		return false;
	if ((field >= quota && !anyShort) || candidates.empty())
		return false;
	Candidate* best = nullptr;
	int bestScore = -1;
	for (Candidate& c : candidates)
	{
		if (c.classId == EMP_CLASS_GRENADIER && grenadiers <= 1)
			continue; // keep the only anti-vehicle infantry
		if (anyShort && field >= quota && !squadShort(c.squad))
			continue; // over the team quota only for a squad short of engineers
		int score = c.dead ? 100 : 0;
		if (c.squad > 0 && !squadHasEngineer[c.squad])
			score += 50;
		else if (squadShort(c.squad))
			score += 35;
		score += c.classId == EMP_CLASS_RIFLEMAN ? 20 : c.classId == EMP_CLASS_SCOUT ? 10 : 0;
		if (score > bestScore)
		{
			bestScore = score;
			best = &c;
		}
	}
	if (best == nullptr)
		return false;
	best->bot->requestEmpiresClassSwitch(EMP_CLASS_ENGINEER, field, quota, players);
	// The class applies only at the next spawn (sendEmpiresClassSwitch): a bot that just spawned for a squad
	// short of engineers dies at once, as a player would re-pick in the spawn; otherwise the switch waited
	// for the bot's death (coast 20261128-164103: #3 and #5 requested at the start, still riflemen minutes later).
	CBotEmpires* bot = best->bot;
	const float sinceSpawn = engine->Time() - bot->m_fSpawnTime;
	// Still at a spawn of the own team (squads form after the first 20 s: 10-bot coast 20261128-172232 had no kill).
	int spawnId = -1;
	Vector spawnAt;
	const float spawnDist = bot->findNearestEmpiresSpawn(team, bot->getOrigin(), spawnId, spawnAt) ?
		(bot->getOrigin() - spawnAt).Length2D() : 1.0e9f;
	const bool needNow = (perSquad > 0 && squadShort(best->squad)) || field < quota;
	const bool inEnemySight = bot->hasEnemy() || bot->hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
		(bot->m_fLastSeeEnemy > 0.0f && engine->Time() - bot->m_fLastSeeEnemy < kKillSpawnNoCombat) ||
		(bot->m_fLastHurtTime > 0.0f && engine->Time() - bot->m_fLastHurtTime < kKillSpawnNoCombat);
	if (!best->dead && needNow &&
		AllowClassSwitchSuicide(rcbot_empires_class_switch_kill_spawn_only.GetBool(), sinceSpawn, spawnDist) &&
		!inEnemySight && bot->m_useBuild.target == 0 && helpers != nullptr)
	{
		RCBOT_DIAG("[RCBOT2] class-switch kill userid=%d team=%d squad=%d squad_engineers=%d field=%d quota=%d since_spawn=%.1f spawn_dist=%.0f\n",
			engine->GetPlayerUserId(bot->getEdict()), team, best->squad, squadEngineers[best->squad], field, quota, sinceSpawn, spawnDist);
		helpers->ClientCommand(bot->getEdict(), "kill\n");
	}
	return true;
}

void CBotEmpires::tickEmpiresDynamicClasses(int team, float now, int enemyVehicles, int unfinishedOwn)
{
	if (!rcbot_empires_dynamic_classes.GetBool() || team < 0 || team >= 4 ||
		engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	TeamState& state = s_team[team];
	// A vehicle leaves the team's view after 20 s but is still around: remember the count, or the grenadier
	// never comes (two 20-bot matches of 04.12.: 3 switches for armor, vehicles known in 3 of 23 checks).
	if (now < state.armorSeenAt)
		state.armorSeen = 0; // new map
	if (enemyVehicles >= state.armorSeen || now - state.armorSeenAt > rcbot_empires_armor_memory.GetFloat())
	{
		state.armorSeen = enemyVehicles;
		state.armorSeenAt = now;
	}
	enemyVehicles = (std::max)(enemyVehicles, state.armorSeen);
	if (now < state.dynamicClassNext)
		return;
	// Switches take effect at the next death: look more often while vehicles are about, dead bots go first.
	state.dynamicClassNext = now + (enemyVehicles > 0 ? 6.0f : 15.0f);
	struct Candidate
	{
		CBotEmpires* bot;
		int classId;
		bool dead;
		int squad;
	};
	std::vector<Candidate> candidates;
	DynamicClassInput input;
	input.enemyVehicles = enemyVehicles;
	input.unfinishedOwn = unfinishedOwn;
	int squadEngineers[kMaxClients] = {};
	int squadMembers[kMaxClients] = {};
	int teamPlayers = 0;
	for (int i = 1; i <= gpGlobals->maxClients && i < kMaxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected() || info->IsHLTV() || info->GetTeamIndex() != team || EmpiresIsEngibot(e))
			continue;
		++teamPlayers;
		bool commander = false;
		if (CEmpiresMod::readCommanderFlag(e, commander) && commander)
			continue;
		int classId = -1;
		bool desired = false, desiredKnown = false;
		const char* classProperty = nullptr;
		readEmpiresClass(e, classId, desired, desiredKnown, classProperty);
		CBot* bot = info->IsFakeClient() ? CBots::getBotPointer(e) : nullptr;
		CBotEmpires* emp = bot != nullptr ? static_cast<CBotEmpires*>(bot) : nullptr;
		if (emp != nullptr && emp->empiresPlannedClass() >= EMP_CLASS_SCOUT && emp->empiresPlannedClass() <= EMP_CLASS_ENGINEER)
			classId = emp->empiresPlannedClass();
		if (classId < EMP_CLASS_SCOUT || classId > EMP_CLASS_ENGINEER)
			continue;
		if (classId == EMP_CLASS_ENGINEER && emp != nullptr && emp->m_commanderEntry.stage != 0)
			continue;
		++input.counts[classId];
		int squad = 0;
		readEmpiresIntProperty(e, "m_iSquad", squad);
		if (squad <= 0 || squad >= kMaxClients)
			squad = 0;
		if (squad > 0)
		{
			++squadMembers[squad];
			if (classId == EMP_CLASS_ENGINEER)
				++squadEngineers[squad];
		}
		if (emp == nullptr || emp->m_classSwitch.pending ||
			emp->m_commanderEntry.stage != 0 || emp->m_commanderBuild.stage != 0 ||
			emp->m_vehicle.stage != EmpiresVehicleStage::NONE || EmpiresLawlietIsCrew(team, i))
			continue;
		if (classId == EMP_CLASS_ENGINEER && emp->m_buildAssign.stage != 0)
			continue;
		candidates.push_back({ emp, classId, info->IsDead() || info->GetHealth() <= 0, squad });
	}
	const int players = input.counts[0] + input.counts[1] + input.counts[2] + input.counts[3];
	const int engSetting = rcbot_empires_engineer_quota.GetInt();
	input.engineerQuota = engSetting > 0 ? engSetting : (std::max)(1, (players + 2) / 4);
	const int perSquad = engSetting < 0 ? (std::max)(0, rcbot_empires_squad_engineers.GetInt()) : 0;
	// The seated commander counts like in tickEmpiresEngineerQuota: 9 against 10 players gave caps of 3 and 4 and both
	// rules switched the same bots back and forth (20-bot match 20261204-133132: 66 requests instead of 13).
	if (engSetting < 0)
		input.engineerCap = EngineerCap(teamPlayers, (std::max)(1, (teamPlayers + 2) / 4), rcbot_empires_engineer_max_share.GetInt());
	ParseAllowedClassesMask(rcbot_empires_allowed_classes.GetString(), input.allowed);
	input.minCounts[0] = (std::max)(0, rcbot_empires_min_scouts.GetInt());
	input.minCounts[1] = (std::max)(0, rcbot_empires_min_riflemen.GetInt());
	input.minCounts[2] = (std::max)(0, rcbot_empires_min_grenadiers.GetInt());
	input.minCounts[3] = (std::max)(0, rcbot_empires_min_engineers.GetInt());
	const bool overCap = input.counts[3] > input.engineerCap;
	const DynamicClassDecision decision = DecideDynamicClassSwitch(input);
	if (decision.toClass < EMP_CLASS_SCOUT || decision.toClass > EMP_CLASS_ENGINEER || decision.fromClass < 0)
		return;
	Candidate* best = nullptr;
	int bestScore = -1;
	for (Candidate& c : candidates)
	{
		if (c.classId != decision.fromClass)
			continue;
		if (c.classId == EMP_CLASS_ENGINEER && perSquad > 0 && c.squad > 0 && !overCap)
		{
			const int squadWant = (std::min)(perSquad, (squadMembers[c.squad] + 1) / 2);
			if (squadEngineers[c.squad] <= squadWant)
				continue; // never pull an engineer that would make its squad short
		}
		int score = c.dead ? 100 : 10;
		if (c.squad == 0)
			score += 5;
		if (score > bestScore)
		{
			bestScore = score;
			best = &c;
		}
	}
	if (best == nullptr)
		return;
	best->bot->requestEmpiresClassSwitch(decision.toClass, input.counts[3], input.engineerQuota, players);
	RCBOT_DIAG("[RCBOT2] class-switch dynamic team=%d userid=%d from=%d to=%d reason=%s counts=%d/%d/%d/%d enemy_veh=%d unbuilt=%d\n",
		team, engine->GetPlayerUserId(best->bot->getEdict()), best->classId, decision.toClass,
		decision.reason != nullptr ? decision.reason : "-",
		input.counts[0], input.counts[1], input.counts[2], input.counts[3], enemyVehicles, unfinishedOwn);
}

void CBotEmpires::tickTeamDirector()
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::TeamDirector);
	if (gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr || m_pEdict == nullptr)
		return;
	const int team = getTeam();
	if (team != EMP_TEAM_NF && team != EMP_TEAM_BE)
		return;
	TeamState& state = s_team[team];
	const float now = gpGlobals->curtime;
	if (now < state.nextUpdate)
		return;
	state.nextUpdate = now + kUpdateSeconds;
	const bool engineerSwitched = tickEmpiresEngineerQuota(team, now);
	ExpireHotZones(team, now);
	const CEmpiresMod* mod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
	if (mod == nullptr)
		return;
	Board& board = state.board;
	const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
	const char* ownCvClass = team == EMP_TEAM_NF ? "emp_nf_commander" : "emp_imp_commander";
	const char* enemyCvClass = team == EMP_TEAM_NF ? "emp_imp_commander" : "emp_nf_commander";

	// --- 3.20 fair intel: the director only uses enemies the team could know (game spotting, own
	// radar/camera, a living teammate's line of sight, bot sight reports) plus the initial enemy base.
	const bool fair = EmpiresFairIntelEnabled(team);
	EmpiresTeamIntel::Board& intel = state.intel;
	EmpiresTeamIntel::Prune(intel, now);
	enum IntelDispatch { DISPATCH_CV, DISPATCH_VEHICLE, DISPATCH_BUILDING, DISPATCH_INFANTRY };
	struct IntelPending
	{
		edict_t* e;
		int entity;
		Vector at;
		EmpiresTeamIntel::ContactKind kind;
		IntelDispatch dispatch;
		bool built;
		const char* buildingKind;
		bool needsTrace;
	};
	std::vector<IntelPending> intelPending;
	std::vector<EmpiresTeamIntel::Sensor> sensors;
	std::vector<Vector> ownEyes;
	if (fair && rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotPlayer& p : snap.players)
		{
			if (!p.alive)
				continue;
			if (p.team == team)
			{
				if (p.origin.LengthSqr() > 1.0f)
					ownEyes.push_back(p.origin + Vector(0, 0, 64));
			}
			else if (p.team == enemyTeam)
				intelPending.push_back({ p.edict, p.clientIndex, p.origin, EmpiresTeamIntel::CONTACT_INFANTRY,
					DISPATCH_INFANTRY, true, "", false });
		}
		for (const EmpiresSnapshotSensor& s : snap.sensors)
		{
			if (s.team != team || s.health <= 0)
				continue;
			EmpiresTeamIntel::Sensor sensor;
			sensor.pos[0] = s.origin.x;
			sensor.pos[1] = s.origin.y;
			sensor.pos[2] = s.origin.z + 32.0f;
			sensor.isRadar = s.isRadar;
			sensors.push_back(sensor);
		}
	}
	else if (fair)
	{
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsObserver() || info->GetHealth() <= 0)
				continue;
			if (info->GetTeamIndex() == team)
			{
				const Vector pOrg = CBotGlobals::entityOrigin(e);
				if (pOrg.LengthSqr() > 1.0f)
					ownEyes.push_back(pOrg + Vector(0, 0, 64));
			}
			else if (info->GetTeamIndex() == enemyTeam)
				intelPending.push_back({ e, i, CBotGlobals::entityOrigin(e), EmpiresTeamIntel::CONTACT_INFANTRY,
					DISPATCH_INFANTRY, true, "", false });
		}
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
			if (cls == nullptr || (std::strcmp(cls, "emp_eng_camera") != 0 && std::strcmp(cls, "emp_eng_radar") != 0))
				continue;
			int sTeam = -1, hp = 0;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", sTeam) || sTeam != team ||
				!readEmpiresEntityIntProperty(e, "m_iHealth", hp) || hp <= 0)
				continue;
			EmpiresTeamIntel::Sensor sensor;
			const Vector at = CBotGlobals::entityOrigin(e);
			sensor.pos[0] = at.x;
			sensor.pos[1] = at.y;
			sensor.pos[2] = at.z + 32.0f;
			sensor.isRadar = std::strcmp(cls, "emp_eng_radar") == 0;
			sensors.push_back(sensor);
		}
	}

	// --- Entities: own CV and buildings, enemy CV, buildings, vehicles, resource points.
	struct Watched
	{
		int entity;
		Vector at;
		const char* kind;
		int weight;
		bool damaged;
		bool fullyBuilt;
		int health;
		int maxHealth;
	};
	std::vector<Watched> watched;
	std::vector<Vector> enemyVehicles;
	std::vector<Vector> enemyUnfinished;
	std::vector<Candidate> enemyTargets;
	std::vector<Candidate> ownForward;
	std::vector<Vector> refineries; // any team, to tell free resource points
	std::vector<Candidate> resources;
	bool ownCvKnown = false, enemyCvKnown = false;
	Vector ownCv, enemyCv;
	int ownCvEntity = -1, enemyCvEntity = -1;
	float cvHealthShare = 1.0f;
	int coreCounts[4] = {};
	int unfinishedOwnBuildings = 0;
	std::vector<Candidate> ownBarracks;
	std::vector<Candidate> enemyBarracks;
	if (rcbot_empires_world_snapshot_cache.GetBool())
	{
		const EmpiresWorldSnapshot& snap = GetEmpiresWorldSnapshot();
		for (const EmpiresSnapshotVehicle& v : snap.vehicles)
		{
			if (!v.alive)
				continue;
			if (v.isCV && v.team == team && !ownCvKnown)
			{
				ownCvKnown = true;
				ownCv = v.origin;
				ownCvEntity = v.entIndex;
				if (v.health > 0 && v.maxHealth > 0)
					cvHealthShare = static_cast<float>(v.health) / v.maxHealth;
				watched.push_back({ v.entIndex, v.origin, "cv", 5, false, true, v.health, v.maxHealth });
			}
			else if (v.isCV && v.team == enemyTeam && !enemyCvKnown)
			{
				const float pos[3] = { v.origin.x, v.origin.y, v.origin.z };
				EmpiresTeamIntel::SetInitialEnemyCv(intel, pos);
				if (fair)
					intelPending.push_back({ v.edict, v.entIndex, v.origin, EmpiresTeamIntel::CONTACT_ENEMY_CV, DISPATCH_CV, true, "", false });
				else
				{
					enemyCvKnown = true;
					enemyCv = v.origin;
					enemyCvEntity = v.entIndex;
				}
			}
			else if (!v.isCV && v.team == enemyTeam)
			{
				// TODO 59: Ignore unmanned enemy vehicles in team threat/intel scans.
				if (!v.hasLivingOccupant)
					continue;
				if (fair)
					intelPending.push_back({ v.edict, v.entIndex, v.origin, v.chassis == 1 || v.chassis == 9 ? EmpiresTeamIntel::CONTACT_APC :
						EmpiresTeamIntel::CONTACT_VEHICLE, DISPATCH_VEHICLE, true, "", false });
				else
					enemyVehicles.push_back(v.origin);
			}
		}
		for (const EmpiresSnapshotPoint& r : snap.resources)
			resources.push_back({ r.entIndex, r.origin, "resource", 0.0f });
		for (const EmpiresSnapshotBuilding& b : snap.buildings)
		{
			if (b.health <= 0 || (b.team != EMP_TEAM_NF && b.team != EMP_TEAM_BE))
				continue;
			if (b.isRefinery)
				refineries.push_back(b.origin);
			const char* kind = "";
			const int weight = WatchedWeight(b.className, kind);
			if (b.team == team)
			{
				if (!b.fullyBuilt)
					++unfinishedOwnBuildings;
				if (weight > 0)
				{
					HealthSample& sample = state.health[b.entIndex];
					const bool damaged = sample.serial == b.serial && b.health + 3 <= sample.health;
					sample.serial = b.serial;
					sample.health = b.health;
					watched.push_back({ b.entIndex, b.origin, kind, weight, damaged, b.fullyBuilt, b.health, b.maxHealth });
					const int core = CoreSlot(kind);
					if (core >= 0 && b.fullyBuilt)
						++coreCounts[core];
					if (std::strcmp(kind, "refinery") == 0)
						ownForward.push_back({ b.entIndex, b.origin, "own-refinery", 0.0f });
					else if (std::strcmp(kind, "barracks") == 0)
						ownBarracks.push_back({ b.entIndex, b.origin, "own-rax", 0.0f });
				}
			}
			else if (b.team == enemyTeam)
			{
				if (fair)
					intelPending.push_back({ b.edict, b.entIndex, b.origin, EmpiresTeamIntel::CONTACT_BUILDING, DISPATCH_BUILDING, b.fullyBuilt, kind, false });
				else
				{
					if (!b.fullyBuilt)
						enemyUnfinished.push_back(b.origin);
					if (std::strcmp(kind, "refinery") == 0)
						enemyTargets.push_back({ b.entIndex, b.origin, "enemy-refinery", 0.0f });
					else if (std::strcmp(kind, "barracks") == 0)
						enemyBarracks.push_back({ b.entIndex, b.origin, "enemy-rax", 0.0f });
				}
			}
		}
	}
	else for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetIServerEntity() == nullptr || e->GetClassName() == nullptr)
			continue;
		const char* cls = e->GetClassName();
		const bool cvClass = std::strcmp(cls, ownCvClass) == 0 || std::strcmp(cls, enemyCvClass) == 0;
		const bool vehicle = std::strcmp(cls, "emp_vehicle") == 0;
		if (cvClass || vehicle)
		{
			int vTeam = -1, chassis = -1;
			if (cvClass)
				vTeam = std::strcmp(cls, ownCvClass) == 0 ? team : enemyTeam;
			else if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam))
				continue;
			const bool cv = cvClass || (readEmpiresEntityIntProperty(e, "m_iChassis", chassis) && chassis >= 14 && chassis <= 16);
			if (!EmpiresVehicleAlive(this, e))
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			if (cv && vTeam == team && !ownCvKnown)
			{
				ownCvKnown = true;
				ownCv = at;
				ownCvEntity = i;
				int hp = 0, maxHp = 0;
				if (readEmpiresEntityIntProperty(e, "m_iHealth", hp) && readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHp) &&
					hp > 0 && maxHp > 0)
					cvHealthShare = static_cast<float>(hp) / maxHp;
				watched.push_back({ i, at, "cv", 5, false, true, hp, maxHp });
			}
			else if (cv && vTeam == enemyTeam && !enemyCvKnown)
			{
				// The enemy main base at round start is map knowledge (a player knows where it spawns).
				const float pos[3] = { at.x, at.y, at.z };
				EmpiresTeamIntel::SetInitialEnemyCv(intel, pos);
				if (fair)
					intelPending.push_back({ e, i, at, EmpiresTeamIntel::CONTACT_ENEMY_CV, DISPATCH_CV, true, "", false });
				else
				{
					enemyCvKnown = true;
					enemyCv = at;
					enemyCvEntity = i;
				}
			}
			else if (!cv && vTeam == enemyTeam)
			{
				// TODO 59: Ignore unmanned enemy vehicles in non-snapshot team scans too.
				bool hasOcc = false;
				const int totalSeats = EmpiresHumanFeel::ChassisTotalSeats(chassis);
				const int scanSeats = totalSeats > 0 ? totalSeats : 8;
				for (int s = 0; s < scanSeats && s < 8; ++s)
				{
					int occ = -1;
					if (readEmpiresEntityHandleProperty(e, "m_hPassengers", s, occ) &&
						occ > 0 && occ <= gpGlobals->maxClients)
					{
						edict_t* pe = engine->PEntityOfEntIndex(occ);
						if (pe != nullptr && !pe->IsFree() && CBotGlobals::entityIsAlive(pe) &&
							!EmpiresPlayerLifeStateDead(pe))
						{
							hasOcc = true;
							break;
						}
					}
				}
				if (!hasOcc)
					continue;
				if (fair)
					intelPending.push_back({ e, i, at, chassis == 1 || chassis == 9 ? EmpiresTeamIntel::CONTACT_APC :
						EmpiresTeamIntel::CONTACT_VEHICLE, DISPATCH_VEHICLE, true, "", false });
				else
					enemyVehicles.push_back(at);
			}
			continue;
		}
		if (std::strcmp(cls, "emp_resource_point") == 0)
		{
			resources.push_back({ i, CBotGlobals::entityOrigin(e), "resource", 0.0f });
			continue;
		}
		if (std::strncmp(cls, "emp_building_", 13) != 0 || std::strstr(cls, "physbox") != nullptr ||
			std::strstr(cls, "panel") != nullptr)
			continue;
		int bTeam = -1;
		if (!BuildingTeam(this, e, cls, bTeam))
			continue;
		int hp = 0, maxHp = 0;
		if (!readEmpiresEntityIntProperty(e, "m_iHealth", hp) || hp <= 0)
			continue;
		readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHp);
		// Finished = m_bFullyBuilt; full HP only as fallback (a damaged finished barracks at 999/1000
		// counted as lost and masked its real loss later, review 22.11.).
		bool built = false;
		if (!readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", built))
			built = maxHp <= 0 || hp >= maxHp;
		// Only SetHealth sets the flag (0x61b2d5): a map-placed building at full HP may never pass it.
		built = built || (maxHp > 0 && hp >= maxHp);
		const Vector at = CBotGlobals::entityOrigin(e);
		if (std::strstr(cls, "refinery") != nullptr)
			refineries.push_back(at);
		const char* kind = "";
		const int weight = WatchedWeight(cls, kind);
		if (bTeam == team)
		{
			if (!built)
				++unfinishedOwnBuildings;
			if (weight > 0)
			{
				// Damage: health went down since the last sample (unfinished buildings only go up).
				HealthSample& sample = state.health[i];
				const int serial = e->m_NetworkSerialNumber;
				const bool damaged = sample.serial == serial && hp + 3 <= sample.health;
				sample.serial = serial;
				sample.health = hp;
				watched.push_back({ i, at, kind, weight, damaged, built, hp, maxHp });
				const int core = CoreSlot(kind);
				if (core >= 0 && built)
					++coreCounts[core];
				if (std::strcmp(kind, "refinery") == 0)
					ownForward.push_back({ i, at, "own-refinery", 0.0f });
				else if (std::strcmp(kind, "barracks") == 0)
					ownBarracks.push_back({ i, at, "own-rax", 0.0f });
			}
		}
		else if (bTeam == enemyTeam)
		{
			if (fair)
				intelPending.push_back({ e, i, at, EmpiresTeamIntel::CONTACT_BUILDING, DISPATCH_BUILDING, built, kind, false });
			else
			{
				if (!built)
					enemyUnfinished.push_back(at);
				if (std::strcmp(kind, "refinery") == 0)
					enemyTargets.push_back({ i, at, "enemy-refinery", 0.0f });
				else if (std::strcmp(kind, "barracks") == 0)
					enemyBarracks.push_back({ i, at, "enemy-rax", 0.0f });
			}
		}
	}
	std::vector<Vector> fairInfantry;
	if (fair)
	{
		// Cheap sources first: game spotting (players m_VisibilityState 3, the rest m_bSpotted) and radar.
		for (IntelPending& p : intelPending)
		{
			const float pos[3] = { p.at.x, p.at.y, p.at.z };
			int visibility = 0;
			bool spotted = false;
			EmpiresTeamIntel::IntelSource source = EmpiresTeamIntel::SOURCE_NONE;
			if ((readEmpiresEntityIntProperty(p.e, "m_VisibilityState", visibility) && visibility == 3) ||
				(readEmpiresEntityBoolProperty(p.e, "m_bSpotted", spotted) && spotted))
				source = EmpiresTeamIntel::SOURCE_SPOTTED;
			else
				for (const EmpiresTeamIntel::Sensor& sensor : sensors)
					if (sensor.isRadar && EmpiresTeamIntel::SensorInRange(sensor, pos))
					{
						source = EmpiresTeamIntel::SOURCE_RADAR;
						break;
					}
			if (source != EmpiresTeamIntel::SOURCE_NONE)
			{
				if (EmpiresTeamIntel::Upsert(intel, p.entity, p.e->m_NetworkSerialNumber, p.kind, source, pos, now))
					++state.intelSources[source];
			}
			else
				p.needsTrace = true;
		}
		// Include own CV hull height as a fair eye point (seated commanders report origin (0,0,0)).
		if (ownCvKnown)
			ownEyes.push_back(ownCv + Vector(0, 0, 120));
		// Line of sight from own cameras (1200) and living teammates (3500..4800 by target scale): at most
		// kMaxTraceBudgetPerTick traces per update, starting at a rotating candidate, first hit ends.
		const size_t n = intelPending.size();
		int traces = 0;
		size_t done = 0;
		const size_t start = n > 0 ? static_cast<size_t>(intel.traceCursor) % n : 0;
		for (; done < n && traces < EmpiresTeamIntel::kMaxTraceBudgetPerTick; ++done)
		{
			IntelPending& p = intelPending[(start + done) % n];
			if (!p.needsTrace)
				continue;
			const float sightRange = EmpiresTeamIntel::SightRangeForKind(p.kind);
			const int probeCount = EmpiresTeamIntel::SightProbeCountForKind(p.kind);
			const Vector targetLow = p.at + Vector(0, 0, EmpiresTeamIntel::SightProbeHeightForKind(p.kind, 0));
			EmpiresTeamIntel::IntelSource source = EmpiresTeamIntel::SOURCE_NONE;
			for (const EmpiresTeamIntel::Sensor& sensor : sensors)
			{
				const Vector eye(sensor.pos[0], sensor.pos[1], sensor.pos[2]);
				if (sensor.isRadar || (eye - targetLow).Length() > EmpiresTeamIntel::kCameraRange)
					continue;
				if (traces >= EmpiresTeamIntel::kMaxTraceBudgetPerTick)
					break;
				++traces;
				if (CBotGlobals::isVisible(eye, targetLow))
				{
					source = EmpiresTeamIntel::SOURCE_CAMERA;
					break;
				}
			}
			for (size_t k = 0; source == EmpiresTeamIntel::SOURCE_NONE && k < ownEyes.size(); ++k)
			{
				if ((ownEyes[k] - targetLow).Length() > sightRange)
					continue;
				for (int pi = 0; pi < probeCount && source == EmpiresTeamIntel::SOURCE_NONE; ++pi)
				{
					if (traces >= EmpiresTeamIntel::kMaxTraceBudgetPerTick)
						break;
					const Vector target = pi == 0 ? targetLow
						: (p.at + Vector(0, 0, EmpiresTeamIntel::SightProbeHeightForKind(p.kind, pi)));
					++traces;
					if (CBotGlobals::isVisible(ownEyes[k], target))
						source = EmpiresTeamIntel::SOURCE_SIGHT;
				}
			}
			if (source != EmpiresTeamIntel::SOURCE_NONE)
			{
				const float pos[3] = { p.at.x, p.at.y, p.at.z };
				if (EmpiresTeamIntel::Upsert(intel, p.entity, p.e->m_NetworkSerialNumber, p.kind, source, pos, now))
					++state.intelSources[source];
			}
		}
		intel.traceCursor = static_cast<int>((start + done) % (n > 0 ? n : 1));
		state.intelTraces += traces;
		// Hand the known ones (at the remembered position) to the director lists.
		for (const IntelPending& p : intelPending)
		{
			const EmpiresTeamIntel::Contact* c = EmpiresTeamIntel::FindContact(intel, p.entity,
				p.e->m_NetworkSerialNumber, now);
			if (c == nullptr)
			{
				++state.intelHidden;
				continue;
			}
			const Vector at(c->pos[0], c->pos[1], c->pos[2]);
			switch (p.dispatch)
			{
			case DISPATCH_CV:
				enemyCvKnown = true;
				enemyCv = at;
				enemyCvEntity = p.entity;
				break;
			case DISPATCH_VEHICLE:
				enemyVehicles.push_back(at);
				break;
			case DISPATCH_INFANTRY:
				fairInfantry.push_back(at);
				break;
			case DISPATCH_BUILDING:
				if (!p.built)
					enemyUnfinished.push_back(at);
				if (std::strcmp(p.buildingKind, "refinery") == 0)
					enemyTargets.push_back({ p.entity, at, "enemy-refinery", 0.0f });
				else if (std::strcmp(p.buildingKind, "barracks") == 0)
					enemyBarracks.push_back({ p.entity, at, "enemy-rax", 0.0f });
				break;
			}
		}
	}
	// Without a seen enemy CV the base anchor (round-start position, else last sighting) gives the
	// front direction and the last push goal, never a live position.
	bool enemyCvFromAnchor = false;
	if (fair && !enemyCvKnown)
	{
		float pos[3];
		bool live = false;
		if (EmpiresTeamIntel::EnemyBaseAnchor(intel, now, pos, live))
		{
			enemyCvKnown = true;
			enemyCvFromAnchor = true;
			enemyCv = Vector(pos[0], pos[1], pos[2]);
			enemyCvEntity = -1;
		}
	}
	for (const Candidate& rax : ownBarracks)
		if (!ownCvKnown || Dist2D(rax.spot, ownCv) > kForwardBarracks)
			ownForward.push_back(rax);
	for (const Candidate& rax : enemyBarracks)
		if (!enemyCvKnown || Dist2D(rax.spot, enemyCv) > kForwardBarracks)
			enemyTargets.push_back(rax);

	// --- Base / home.
	board.base = Goal();
	Vector home;
	bool homeKnown = false;
	if (ownCvKnown)
	{
		home = ownCv;
		homeKnown = true;
		// The nearest own spawn point is open ground; a spot in front of the CV ended at the barracks
		// (palmbay 20261121-153845: navmesh-stuck hit=emp_building_nf_barracks).
		Vector spot;
		int spawnId = -1;
		if ((findNearestEmpiresSpawn(team, ownCv, spawnId, spot) && Dist2D(spot, ownCv) < 2500.0f &&
				SnapToMesh(spot, 200.0f, spot)) ||
			ApproachSpot(ownCv, enemyCvKnown, enemyCv, 400.0f, spot))
			SetGoal(board.base, ownCvEntity, spot, "cv");
	}
	else if (!ownBarracks.empty())
	{
		home = ownBarracks.front().spot;
		homeKnown = true;
		Vector spot;
		if (ApproachSpot(home, enemyCvKnown, enemyCv, 300.0f, spot))
			SetGoal(board.base, ownBarracks.front().entity, spot, "rax");
	}

	// --- Base alert: damage, enemies or unfinished enemy buildings next to a watched own object.
	int teamBots = 0;
	std::vector<Vector> enemyInfantry;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected())
			continue;
		if (info->GetTeamIndex() == team && info->IsFakeClient())
			++teamBots;
		if (!fair && info->GetTeamIndex() == enemyTeam && !info->IsDead() && !info->IsObserver() && info->GetHealth() > 0)
			enemyInfantry.push_back(CBotGlobals::entityOrigin(e));
	}
	if (fair)
		enemyInfantry = fairInfantry;
	const Watched* threat = nullptr;
	const char* threatReason = "";
	int threatScore = 0;
	for (const Watched& w : watched)
	{
		int score = 0;
		const char* reason = "";
		if (w.damaged)
		{
			score = 100;
			reason = "damage";
			const float pos[3] = { w.at.x, w.at.y, w.at.z };
			EmpiresTeamIntel::RecordOwnDamage(intel, w.entity, pos, std::strcmp(w.kind, "cv") == 0, now);
		}
		for (const Vector& v : enemyVehicles)
			if (Dist2D(v, w.at) < kEnemyVehicleRadius && score < 60)
			{
				score = 60;
				reason = "enemy-vehicle";
			}
		int near = 0;
		for (const Vector& p : enemyInfantry)
			if (Dist2D(p, w.at) < kEnemyInfantryRadius && std::fabs(p.z - w.at.z) < 600.0f)
				++near;
		if (near > 0 && score < 40 + near)
		{
			score = 40 + near;
			reason = "enemy-infantry";
		}
		for (const Vector& b : enemyUnfinished)
			if (Dist2D(b, w.at) < kEnemyBuildingRadius && score < 30)
			{
				score = 30;
				reason = "enemy-building";
			}
		if (score == 0)
			continue;
		score = score * 10 + w.weight;
		if (board.alert.valid() && w.entity == board.alert.entity)
		{
			state.alertScore = score;
			state.alertSeen = now;
		}
		if (score > threatScore)
		{
			threatScore = score;
			threat = &w;
			threatReason = reason;
		}
	}
	// TODO 32 / TODO 70 (BASE_SIEGE): detect main-base siege across CV, main VF, base barracks,
	// and radar (<= 3000 HU) with 18 s hysteresis, alongside legacy CV-critical all-defend.
	bool siegeTriggeredThisTick = false;
	if (rcbot_empires_base_defense_all.GetBool())
	{
		std::vector<Vector> mainBaseAnchors;
		if (ownCvKnown)
			mainBaseAnchors.push_back(ownCv);
		const Watched* cvWatched = nullptr;
		const Watched* bestSiegeTarget = nullptr;
		int bestSiegePriority = -1;
		bool coreBuildingHurt = ownCvKnown && cvHealthShare < rcbot_empires_base_defense_all_hull.GetFloat();
		for (const Watched& w : watched)
		{
			if (std::strcmp(w.kind, "cv") == 0)
				cvWatched = &w;
			if (!IsMainBaseCoreKind(w.kind))
				continue;
			if (ownCvKnown && std::strcmp(w.kind, "cv") != 0 && Dist2D(w.at, ownCv) > kBaseSiegeRadius)
				continue;
			if (std::strcmp(w.kind, "cv") != 0)
				mainBaseAnchors.push_back(w.at);
			const bool belowCoreHp = w.fullyBuilt && w.maxHealth > 0 &&
				static_cast<float>(w.health) < static_cast<float>(w.maxHealth) * kBaseSiegeCoreHpShare;
			if (belowCoreHp)
				coreBuildingHurt = true;
			int prio = w.weight * 2;
			if (w.damaged)
				prio += 20;
			if (belowCoreHp)
				prio += 15;
			if (now <= state.baseSiegeUntil && board.alert.valid() && board.alert.entity == w.entity)
				prio += 8; // avoid factory <-> barracks alert ping-pong during an active siege
			if (prio > bestSiegePriority)
			{
				bestSiegePriority = prio;
				bestSiegeTarget = &w;
			}
		}
		int nearBaseVehicles = 0;
		for (const Vector& v : enemyVehicles)
		{
			for (const Vector& anchor : mainBaseAnchors)
				if (Dist2D(v, anchor) <= kBaseSiegeRadius)
				{
					++nearBaseVehicles;
					break;
				}
		}
		int nearBaseInfantry = 0;
		for (const Vector& p : enemyInfantry)
		{
			for (const Vector& anchor : mainBaseAnchors)
				if (Dist2D(p, anchor) <= kBaseSiegeRadius && std::fabs(p.z - anchor.z) < 700.0f)
				{
					++nearBaseInfantry;
					break;
				}
		}
		int nearCv = 0;
		if (ownCvKnown)
		{
			for (const Vector& v : enemyVehicles)
				if (Dist2D(v, ownCv) < kAllDefendRadius)
					++nearCv;
		}
		bool armorSideGone = false;
		edict_t* cvEdict = ownCvEntity > 0 ? engine->PEntityOfEntIndex(ownCvEntity) : nullptr;
		for (int side = 0; side < 4 && cvEdict != nullptr; ++side)
		{
			const int armor = EmpiresVehicleArmorSide(cvEdict, side);
			armorSideGone = armorSideGone || (armor >= 0 && armor <= 0);
		}
		const bool cvCritical = cvWatched != nullptr && AllDefendTriggered(nearCv, cvWatched->damaged, armorSideGone,
			cvHealthShare, rcbot_empires_base_defense_all_hull.GetFloat());
		BaseSiegeInput siegeIn;
		siegeIn.enemyVehiclesNearBase = nearBaseVehicles;
		siegeIn.enemyTotalNearBase = nearBaseVehicles + nearBaseInfantry;
		siegeIn.coreBuildingDamagedBelowThreshold = coreBuildingHurt;
		siegeIn.cvUnderSiege = cvCritical;
		if (BaseSiegeTriggered(siegeIn) && bestSiegeTarget != nullptr)
		{
			siegeTriggeredThisTick = true;
			const Watched* siegeTarget = (cvCritical && cvWatched != nullptr) ? cvWatched : bestSiegeTarget;
			if (now > state.baseSiegeUntil)
			{
				state.siegeKillSpawns = 0;
				state.siegeGrenadierKillSpawns = 0;
				state.siegeEngineerKillSpawns = 0;
				RCBOT_DIAG("[RCBOT2] team-director team=%d all-defend start mode=%s vehicles=%d enemies=%d core_hurt=%d target=%s:%d hull=%.2f t=%.0f\n",
					team, cvCritical ? "cv-critical" : "base-siege", nearBaseVehicles,
					siegeIn.enemyTotalNearBase, coreBuildingHurt ? 1 : 0, siegeTarget->kind,
					siegeTarget->entity, cvHealthShare, now);
			}
			state.baseSiegeUntil = (std::max)(state.baseSiegeUntil, now + kBaseSiegeHold);
			if (cvCritical)
				state.allDefendUntil = (std::max)(state.allDefendUntil, now + kAllDefendHold);
			threat = siegeTarget;
			threatReason = cvCritical ? "all-defend" : "base-siege";
			threatScore = 100000;
		}
	}
	if (threat != nullptr)
	{
		Vector spot;
		// During active BASE_SIEGE hysteresis, keep the alert pinned to the main-base core instead of
		// letting a distant field refinery hit hijack defenders away from the besieged base.
		const bool activeSiegeHysteresis = now <= state.baseSiegeUntil && board.alert.valid() &&
			IsMainBaseCoreKind(board.alert.kind) &&
			(!ownCvKnown || Dist2D(GoalVector(board.alert), ownCv) <= kBaseSiegeRadius);
		const bool threatIsMainBaseCore = IsMainBaseCoreKind(threat->kind) &&
			(!ownCvKnown || std::strcmp(threat->kind, "cv") == 0 || Dist2D(threat->at, ownCv) <= kBaseSiegeRadius);
		const bool suppressNonBaseOverride = activeSiegeHysteresis && !siegeTriggeredThisTick && !threatIsMainBaseCore;
		// A new alert or a stronger one replaces the target; a weaker one only keeps the alert alive.
		const bool replace = !suppressNonBaseOverride && AlertTakesOver(now <= state.alertUntil && board.alert.valid(),
			board.alert.entity == threat->entity, std::strcmp(threatReason, "damage") == 0, threatScore,
			state.alertScore, now - state.alertSeen);
		if (replace && ApproachSpot(threat->at, homeKnown, home, 300.0f, spot))
		{
			if (board.alert.valid() && board.alert.entity != threat->entity)
				RCBOT_DIAG("[RCBOT2] team-director team=%d alert-switch from=%s:%d to=%s:%d score=%d old=%d quiet=%.0f\n",
					team, board.alert.kind, board.alert.entity, threat->kind, threat->entity, threatScore,
					state.alertScore, now - state.alertSeen);
			SetGoal(board.alert, threat->entity, spot, threat->kind);
			board.alertReason = threatReason;
			state.alertScore = threatScore;
			state.alertSeen = now;
		}
		state.alertUntil = now + kAlertHold;
	}
	const bool alert = now <= state.alertUntil && board.alert.valid();
	if (!alert)
	{
		board.alert = Goal();
		board.alertReason = "";
	}

	// --- Stabilize: a finished core building lost, CV badly hurt, tickets low.
	for (int k = 0; k < 4; ++k)
	{
		static const char* const names[4] = { "lost-barracks", "lost-factory", "lost-refinery", "lost-radar" };
		if (state.coreCounts[k] >= 0 && coreCounts[k] < state.coreCounts[k])
		{
			state.stabilization.extend(now + kStabilizeHold, names[k]);
		}
		state.coreCounts[k] = coreCounts[k];
	}
	// Infantry opening before the first vehicle purchase (rcbot_empires_vehicle_vf_grace).
	{
		const bool mapExempt = gpGlobals != nullptr && MapDisablesVehicleGrace(gpGlobals->mapname.ToCStr());
		const float configured = rcbot_empires_vehicle_vf_grace.GetFloat();
		const bool hadFactory = state.vfGrace.factoryAt >= 0.0f;
		const bool early = state.vfGrace.update(now, coreCounts[1] > 0, !enemyVehicles.empty());
		const float grace = EffectiveVehicleGraceSeconds(team);
		if (!hadFactory && state.vfGrace.factoryAt >= 0.0f)
			RCBOT_DIAG("[RCBOT2] vf-grace team=%d start t=%.0f seconds=%.0f\n", team, now, grace);
		if (!state.vfGrace.loggedEnd && state.vfGrace.factoryAt >= 0.0f && !state.vfGrace.blocks(now, grace))
		{
			state.vfGrace.loggedEnd = true;
			RCBOT_DIAG("[RCBOT2] vf-grace team=%d end reason=%s t=%.0f after=%.0f\n", team,
				mapExempt ? "map-exempt" : (early ? "enemy-vehicle" : (configured <= 0.0f ? "off" :
					(grace <= 0.0f ? "late-match" : (state.vfGrace.released ? "enemy-vehicle" : "elapsed")))), now,
				now - state.vfGrace.factoryAt);
		}
	}
	if (!engineerSwitched)
		tickEmpiresDynamicClasses(team, now, static_cast<int>(enemyVehicles.size()), unfinishedOwnBuildings);
	if (ownCvKnown && cvHealthShare < 0.35f)
	{
		state.stabilization.extend(now + kUpdateSeconds * 2.0f, "cv-health");
	}
	float tickets = 0.0f;
	board.ticketsKnown = ReadTeamTickets(this, team, tickets);
	if (board.ticketsKnown)
	{
		board.tickets = tickets;
		if (tickets > board.ticketsMax)
			board.ticketsMax = tickets;
		if (tickets <= kKillSpawnMinTickets || tickets <= board.ticketsMax * kKillSpawnMinTicketShare)
		{
			state.stabilization.extend(now + kUpdateSeconds * 2.0f, "tickets");
		}
	}
	board.phase = alert ? PHASE_BASE_ALERT : (now <= state.stabilization.until ? PHASE_STABILIZE : PHASE_PUSH);
	board.baseSiege = alert && now <= state.baseSiegeUntil;
	board.cvCriticalAllDefend = alert && now <= state.allDefendUntil;
	board.allDefend = board.baseSiege || board.cvCriticalAllDefend;

	// --- Roles of the free infantry bots (stable by client index).
	int clients[kMaxClients];
	int prev[kMaxClients];
	bool locked[kMaxClients];
	int squads[kMaxClients];
	int count = 0;
	int engClients[kMaxClients];
	int engSquads[kMaxClients];
	int engCount = 0;
	bool activeBotSquad[kMaxClients] = {};
	int botSquadMembers[kMaxClients] = {};
	for (int i = 1; i <= gpGlobals->maxClients && i < kMaxClients; ++i)
	{
		board.role[i] = ROLE_NONE;
		board.goal[i] = -1;
		board.flank[i] = FLANK_NONE;
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected() || !info->IsFakeClient() || info->GetTeamIndex() != team ||
			EmpiresIsEngibot(e))
			continue;
		CBot* bot = CBots::getBotPointer(e);
		if (bot == nullptr)
			continue;
		const CBotEmpires* emp = static_cast<const CBotEmpires*>(bot);
		int squad = 0;
		const int botSquad = readEmpiresIntProperty(e, "m_iSquad", squad) ? squad : 0;
		const bool isCommanderOrLawliet = emp->m_commanderEntry.stage != 0 || emp->m_commanderBuild.stage != 0 ||
			EmpiresLawlietIsCrew(team, i);
		if (!isCommanderOrLawliet && botSquad > 0 && botSquad < kMaxClients)
		{
			activeBotSquad[botSquad] = true;
			++botSquadMembers[botSquad];
		}
		if (isCommanderOrLawliet || emp->m_vehicle.stage != EmpiresVehicleStage::NONE)
			continue;
		int classId = -1;
		bool desired = false, desiredKnown = false;
		const char* classProperty = nullptr;
		const bool isEngineer = (readEmpiresClass(e, classId, desired, desiredKnown, classProperty) && classId == EMP_CLASS_ENGINEER) ||
			emp->empiresPlannedClass() == EMP_CLASS_ENGINEER;
		if (!info->IsDead() && EmpiresVehiclePlayerVehicle(this, e) >= 0)
			continue;
		int order = 0;
		if (readEmpiresIntProperty(e, "m_iCommandType", order) && order != 0 && !EmpiresCommanderOrderIsOurs(team, i))
			continue; // a human (or anyone else) ordered this bot: hands off
		if (emp->hasActiveHumanCommanderOrder() || emp->hasActiveEmpiresMoveAnchor() ||
			emp->isFollowingHumanSquadLeader())
			continue; // Wave 2: Move-anchor hold and human-squadleader followers are hands-off for TeamDirector
		if (isEngineer)
		{
			// P1-b: Engineers keep ROLE_NONE / goal=-1 so TeamDirector never hijacks build/repair,
			// but still receive board.flank[i] for lane-escort, lane-barracks-walk, and lane spawns.
			engClients[engCount] = i;
			engSquads[engCount] = botSquad;
			++engCount;
			continue;
		}
		clients[count] = i;
		squads[count] = botSquad;
		prev[count] = state.lastRole[i];
		locked[count] = state.lastRole[i] != ROLE_NONE && now - state.roleSince[i] < kRoleMinSeconds;
		++count;
	}
	// Squad flanks: human-led squads (leader not a bot) keep their own way.
	bool humanLed[kMaxClients] = {};
	for (int i = 1; i <= gpGlobals->maxClients && i < kMaxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected() || info->IsFakeClient() || info->GetTeamIndex() != team)
			continue;
		int squad = 0, position = -1;
		bool leader = false;
		if (!readEmpiresIntProperty(e, "m_iSquad", squad) || squad <= 0 || squad >= kMaxClients)
			continue;
		const bool leaderKnown = readEmpiresBoolProperty(e, "m_bSquadLeader", leader);
		if ((leaderKnown && leader) || (!leaderKnown && readEmpiresIntProperty(e, "m_iSquadPosition", position) && position == 0))
			humanLed[squad] = true;
	}
	int distinctBotSquads = 0;
	for (int sq = 1; sq < kMaxClients; ++sq)
	{
		if (humanLed[sq])
			activeBotSquad[sq] = false;
		if (activeBotSquad[sq])
			++distinctBotSquads;
	}
	// TODO 60: Compute map-adaptive lateral bounds from all resource + on-mesh capture points
	// so asymmetric CV maps (e.g. emp_dmz_b1, emp_slaughtered) split North/Mid/South cleanly
	// into 3 lanes instead of collapsing Mid+South onto one side of the base axis.
	board.laneBounds = LateralLaneBounds();
	if (homeKnown && enemyCvKnown)
	{
		float mapPts[128][3];
		int mapPtCount = 0;
		auto pushPt = [&](const Vector& v) {
			if (mapPtCount >= 128)
				return;
			mapPts[mapPtCount][0] = v.x;
			mapPts[mapPtCount][1] = v.y;
			mapPts[mapPtCount][2] = v.z;
			++mapPtCount;
		};
		for (const Candidate& r : resources)
			pushPt(r.spot);
		for (const CEmpiresMod::CapturePointObservation& cp : mod->getCapturePoints())
		{
			if (!cp.originKnown || cp.entityIndex <= 0 || !EmpiresCapturePointOnMesh(cp))
				continue;
			pushPt(cp.groundApproachKnown ? cp.groundApproachOrigin : cp.origin);
		}
		if (mapPtCount > 0)
		{
			const float h[3] = { home.x, home.y, home.z };
			const float en[3] = { enemyCv.x, enemyCv.y, enemyCv.z };
			board.laneBounds = ComputeMapLateralBounds(h, en, mapPts, mapPtCount);
		}
	}
	auto flankOf = [&](const Vector& spot)
	{
		if (!homeKnown || !enemyCvKnown)
			return static_cast<int>(FLANK_NONE);
		const float h[3] = { home.x, home.y, home.z }, en[3] = { enemyCv.x, enemyCv.y, enemyCv.z };
		const float p[3] = { spot.x, spot.y, spot.z };
		return FlankSideOfWithBounds(h, en, p, board.laneBounds);
	};
	auto axisFraction = [&](const Vector& spot)
	{
		const float h[3] = { home.x, home.y, home.z };
		const float en[3] = { enemyCv.x, enemyCv.y, enemyCv.z };
		const float p[3] = { spot.x, spot.y, spot.z };
		return AxisFraction2D(h, en, p);
	};
	// TODO 32 / P1-b: lanes come from the map (resource points + capture points), one lane per
	// pure-bot squad (2 or 3). Counting active team squads across combat + engineer + vehicle bots
	// prevents laneMode from flickering off whenever infantry temporarily board vehicles.
	const bool mapLanes = rcbot_empires_lane_map.GetBool() && rcbot_empires_squad_flanks.GetBool() &&
		homeKnown && enemyCvKnown && ((count + engCount) >= kFlankMinFree || distinctBotSquads >= 2);
	board.laneCount = 0;
	if (mapLanes)
	{
		int sidePoints[4] = {};
		for (const Candidate& r : resources)
			sidePoints[flankOf(r.spot)] += 2;
		for (const CEmpiresMod::CapturePointObservation& cp : mod->getCapturePoints())
		{
			if (!cp.originKnown || cp.entityIndex <= 0 || !EmpiresCapturePointOnMesh(cp))
				continue;
			const Vector cpSpot = cp.groundApproachKnown ? cp.groundApproachOrigin : cp.origin;
			const int side = flankOf(cpSpot);
			if (side >= FLANK_A && side <= FLANK_C)
				sidePoints[side] += 1;
		}
		board.laneCount = PickMapLanes(sidePoints, distinctBotSquads, board.lanes);
		board.flanks = board.laneCount >= 2;
	}
	else
		board.flanks = FlanksActive(rcbot_empires_squad_flanks.GetBool(), count + engCount, distinctBotSquads) && homeKnown && enemyCvKnown;
	const bool threeLanes = mapLanes ? board.laneCount >= 3 :
		ThreeLanesActive(rcbot_empires_squad_flanks.GetBool(), count + engCount, distinctBotSquads) && homeKnown && enemyCvKnown;
	// Persistent squad-to-lane binding with hysteresis so squads keep Flank A / Flank B cleanly.
	if (board.flanks)
	{
		int activeLanes[3] = {};
		int activeLaneCount = 0;
		if (mapLanes && board.laneCount >= 2)
		{
			activeLaneCount = board.laneCount;
			for (int l = 0; l < activeLaneCount; ++l)
				activeLanes[l] = board.lanes[l];
		}
		else
		{
			activeLanes[0] = FLANK_A;
			activeLanes[1] = FLANK_B;
			activeLaneCount = threeLanes ? 3 : 2;
			if (threeLanes)
				activeLanes[2] = FLANK_C;
		}
		int lanePriority[4] = {};
		for (const CEmpiresMod::CapturePointObservation& cp : mod->getCapturePoints())
		{
			if (!cp.originKnown || cp.entityIndex <= 0 || !EmpiresCapturePointOnMesh(cp))
				continue;
			const int side = flankOf(cp.groundApproachKnown ? cp.groundApproachOrigin : cp.origin);
			if (side >= FLANK_A && side <= FLANK_C)
				lanePriority[side] += 3;
		}
		AssignSquadLanesWithHysteresis(activeBotSquad, humanLed, activeLanes, activeLaneCount, now,
			state.squadLane, state.squadLaneSince, botSquadMembers, lanePriority);
		// Assign field engineers to their squad's lane (or balance squadless engineers across active lanes).
		int engPerLane[4] = {};
		for (int k = 0; k < engCount; ++k)
		{
			const int ei = engClients[k];
			const int sq = engSquads[k];
			if (sq > 0 && sq < kMaxClients && !humanLed[sq] && state.squadLane[sq] >= FLANK_A && state.squadLane[sq] <= FLANK_C)
			{
				board.flank[ei] = state.squadLane[sq];
				state.engLane[ei] = state.squadLane[sq];
				++engPerLane[board.flank[ei]];
			}
		}
		for (int k = 0; k < engCount; ++k)
		{
			const int ei = engClients[k];
			if (board.flank[ei] != FLANK_NONE)
				continue;
			bool prevValid = false;
			for (int l = 0; l < activeLaneCount; ++l)
				if (state.engLane[ei] == activeLanes[l])
					prevValid = true;
			int chosen = prevValid ? state.engLane[ei] : activeLanes[0];
			if (!prevValid)
			{
				for (int l = 1; l < activeLaneCount; ++l)
					if (engPerLane[activeLanes[l]] < engPerLane[chosen])
						chosen = activeLanes[l];
			}
			board.flank[ei] = chosen;
			state.engLane[ei] = chosen;
			++engPerLane[chosen];
		}
	}
	else
	{
		for (int sq = 1; sq < kMaxClients; ++sq)
		{
			state.squadLane[sq] = FLANK_NONE;
			state.squadLaneSince[sq] = 0.0f;
		}
	}
	// TODO 63: Detect finished own buildings below 50% HP (hysteresis holds until >= 75%) and
	// assign each endangered building to its owning lane's squad (or base slot FLANK_NONE).
	for (int s = 0; s < 4; ++s)
		board.laneDefend[s] = Goal();
	{
		int bestWeight[4] = {};
		float bestHpShare[4] = { 2.0f, 2.0f, 2.0f, 2.0f };
		int bestHp[4] = {};
		int bestMaxHp[4] = {};
		std::unordered_map<int, bool> nextDefending;
		auto laneHasSquad = [&](int side) -> bool {
			if (side < FLANK_A || side > FLANK_C || !board.flanks)
				return false;
			if (mapLanes && board.laneCount >= 2)
			{
				for (int l = 0; l < board.laneCount; ++l)
					if (board.lanes[l] == side)
						return true;
				return false;
			}
			return side == FLANK_A || side == FLANK_B || (threeLanes && side == FLANK_C);
		};
		for (const Watched& w : watched)
		{
			if (std::strcmp(w.kind, "cv") == 0)
				continue;
			const bool already = state.defendingBuildings.find(w.entity) != state.defendingBuildings.end();
			if (!ShouldDefendDamagedBuilding(w.fullyBuilt, w.health, w.maxHealth, already))
				continue;
			nextDefending[w.entity] = true;
			int slot = FLANK_NONE;
			if (board.flanks && (!ownCvKnown || Dist2D(w.at, ownCv) > 2600.0f))
			{
				const int bLane = flankOf(w.at);
				if (laneHasSquad(bLane))
					slot = bLane;
			}
			const float hpShare = w.maxHealth > 0 ? static_cast<float>(w.health) / static_cast<float>(w.maxHealth) : 1.0f;
			if (w.weight > bestWeight[slot] || (w.weight == bestWeight[slot] && hpShare < bestHpShare[slot]))
			{
				Vector spot;
				if (ApproachSpot(w.at, homeKnown, home, 300.0f, spot))
				{
					bestWeight[slot] = w.weight;
					bestHpShare[slot] = hpShare;
					bestHp[slot] = w.health;
					bestMaxHp[slot] = w.maxHealth;
					SetGoal(board.laneDefend[slot], w.entity, spot, w.kind);
				}
			}
		}
		state.defendingBuildings = std::move(nextDefending);
		for (int s = 0; s < 4; ++s)
		{
			const int ent = board.laneDefend[s].valid() ? board.laneDefend[s].entity : -1;
			if (ent != state.lastLaneDefendEntity[s])
			{
				state.lastLaneDefendEntity[s] = ent;
				if (ent >= 0)
					RCBOT_DIAG("[RCBOT2] team-director lane-defend team=%d lane=%s building=%s:%d hp=%d/%d t=%.0f\n",
						team, FlankName(s), board.laneDefend[s].kind, ent, bestHp[s], bestMaxHp[s], now);
				else
					RCBOT_DIAG("[RCBOT2] team-director lane-defend-clear team=%d lane=%s t=%.0f\n",
						team, FlankName(s), now);
			}
		}
	}
	// TODO 32 + Playtest 10.12. smart build-up: restrict to own-half expansion ONLY during the
	// opening window (<= 150 s, or <= 90 s once a forward barracks stands) AND ONLY when real
	// own-half expansion objectives (free resource nodes or neutral/enemy flags) actually exist.
	// Never lock linear/zero-expansion maps (e.g. emp_rainbowroad) into fake buildup-rally spots.
	board.buildup = false;
	if (mapLanes && board.laneCount >= 2 && rcbot_empires_buildup_phase.GetBool())
	{
		int lanesWithRefinery = 0;
		bool hasRealOwnHalfObjective = false;
		for (int l = 0; l < board.laneCount; ++l)
		{
			const int lane = board.lanes[l];
			bool served = false;
			for (const Candidate& r : ownForward)
				served = served || (std::strcmp(r.kind, "own-refinery") == 0 && flankOf(r.spot) == lane &&
					axisFraction(r.spot) >= kLaneRefineryMinFraction && Dist2D(r.spot, home) >= kLaneRefineryMinDist);
			bool freePoint = false;
			for (const Candidate& r : resources)
			{
				if (flankOf(r.spot) != lane || axisFraction(r.spot) > kLaneOwnHalfFraction)
					continue;
				if (homeKnown && Dist2D(r.spot, home) < kLaneRefineryMinDist)
					continue;
				bool taken = false;
				for (const Vector& ref : refineries)
					taken = taken || Dist2D(ref, r.spot) < 400.0f;
				if (!taken)
					freePoint = true;
			}
			if (freePoint)
				hasRealOwnHalfObjective = true;
			if (!served)
				served = !freePoint;
			if (served)
				++lanesWithRefinery;
		}
		if (!hasRealOwnHalfObjective && homeKnown && enemyCvKnown)
		{
			for (const CEmpiresMod::CapturePointObservation& cp : mod->getCapturePoints())
			{
				if (!cp.originKnown || cp.entityIndex <= 0 || !EmpiresCapturePointOnMesh(cp))
					continue;
				if (cp.teamOwnerKnown && cp.teamOwner == team)
					continue;
				const Vector cpSpot = cp.groundApproachKnown ? cp.groundApproachOrigin : cp.origin;
				if (axisFraction(cpSpot) <= kLaneOwnHalfFraction)
				{
					hasRealOwnHalfObjective = true;
					break;
				}
			}
		}
		int forwardBarracks = 0;
		for (const Candidate& b : ownBarracks)
			if (axisFraction(b.spot) >= 0.20f)
				++forwardBarracks;
		const bool buildupWanted = !BuildupDone(board.laneCount, lanesWithRefinery, forwardBarracks, now);
		board.buildup = ShouldRestrictBuildupToOwnHalf(
			buildupWanted, hasRealOwnHalfObjective, now, forwardBarracks, board.laneCount);
		if (!board.buildup && !state.buildupLogged)
		{
			state.buildupLogged = true;
			RCBOT_DIAG("[RCBOT2] team-director team=%d buildup-done t=%.0f lanes=%d refinery_lanes=%d forward_barracks=%d own_half_obj=%d\n",
				team, now, board.laneCount, lanesWithRefinery, forwardBarracks, hasRealOwnHalfObjective ? 1 : 0);
		}
	}

	// --- Push goals: open / enemy flags nearest home; without flags enemy refineries, forward barracks
	// and free resource points; the enemy CV last.
	auto reachable = [&](const Vector& spot)
	{
		return !homeKnown || !RCBotNavMesh::IsLoaded() || !board.base.valid() ||
			RCBotNavMesh::CanReachComponent(GoalVector(board.base), spot);
	};
	std::vector<Candidate> push;
	std::vector<Candidate> hold;
	for (const CEmpiresMod::CapturePointObservation& point : mod->getCapturePoints())
	{
		if (point.entityIndex > 0 && point.teamOwnerKnown)
		{
			auto known = state.flagOwner.find(point.entityIndex);
			if (known != state.flagOwner.end() && known->second != point.teamOwner &&
				(point.teamOwner == team || known->second == team))
				RCBOT_DIAG("[RCBOT2] team-director team=%d flag-%s entity=%d owner=%d from=%d\n", team,
					point.teamOwner == team ? "gained" : "lost", point.entityIndex, point.teamOwner, known->second);
			state.flagOwner[point.entityIndex] = point.teamOwner;
		}
		if (!point.originKnown || point.entityIndex <= 0 || !EmpiresCapturePointOnMesh(point))
			continue;
		const Vector spot = point.groundApproachKnown ? point.groundApproachOrigin : point.origin;
		if (point.teamOwnerKnown && point.teamOwner == team)
		{
			if (reachable(spot))
				hold.push_back({ point.entityIndex, spot, "flag", 0.0f });
			continue;
		}
		const bool cappableKnown = team == EMP_TEAM_NF ? point.nfCappableKnown : point.beCappableKnown;
		const int cappable = team == EMP_TEAM_NF ? point.nfCappable : point.beCappable;
		if (cappableKnown && cappable == 0)
			continue;
		auto avoid = state.pushAvoid.find(point.entityIndex);
		if (avoid != state.pushAvoid.end() && now < avoid->second)
			continue;
		if (state.gatedFlags.IsBlocked(point.entityIndex, RCBotNavMesh::BlockGeneration(), now))
			continue;
		if (!reachable(spot))
			continue;
		push.push_back({ point.entityIndex, spot, "flag", homeKnown ? Dist2D(spot, home) : 0.0f });
	}
	bool pushHasA = false, pushHasB = false, pushHasC = false;
	for (const Candidate& c : push)
	{
		const int s = flankOf(c.spot);
		pushHasA = pushHasA || s == FLANK_A;
		pushHasB = pushHasB || s == FLANK_B;
		pushHasC = pushHasC || s == FLANK_C;
	}
	if (push.empty() || (board.flanks && (!pushHasA || !pushHasB || (threeLanes && !pushHasC))))
	{
		// Without flags (or when flags only sit in the center, e.g. emp_coast's single center bunker):
		// add the nearest enemy refinery / forward barracks and free mid-map resource points after
		// flags in rank order so side squads can push left/right flanks while center takes the flag.
		const float rankBase = push.empty() ? 0.0f : 100000.0f;
		const bool front = homeKnown && enemyCvKnown;
		std::vector<Candidate> enemy, free;
		for (const Candidate& c : enemyTargets)
		{
			Vector spot;
			if (ApproachSpot(c.spot, homeKnown, home, 350.0f, spot) && reachable(spot))
				enemy.push_back({ c.entity, spot, c.kind, homeKnown ? Dist2D(spot, home) : 0.0f });
		}
		for (const Candidate& r : resources)
		{
			auto avoid = state.pushAvoid.find(r.entity);
			if (avoid != state.pushAvoid.end() && now < avoid->second)
				continue;
			bool taken = false;
			for (const Vector& ref : refineries)
				if (Dist2D(ref, r.spot) < 300.0f)
					taken = true;
			const float dHome = Dist2D(r.spot, home);
			const float dEnemy = Dist2D(r.spot, enemyCv);
			float score = -1.0f;
			if (front && board.buildup)
			{
				// Opening expansion: each flank takes its nearest unrefined resource point first
				// (outside the base start refinery) so squads fan out logically right from start
				// instead of skipping nearby nodes for far mid-map corners.
				score = BuildupResourceScore(dHome, dEnemy, axisFraction(r.spot),
					kLaneRefineryMinDist, kLaneOwnHalfFraction);
				if (score < 0.0f)
				{
					const float midScore = ResourcePushScore(dHome, dEnemy);
					if (midScore >= 0.0f)
						score = 100000.0f + midScore;
				}
			}
			else
			{
				score = front ? ResourcePushScore(dHome, dEnemy) :
					(homeKnown ? dHome : 0.0f);
				// P1-b: on active outer flanks (A/B), allow own-half expansion points with
				// FrontShare >= kBuildupResourceMinShare as lower-ranked fallback so the flank
				// keeps an objective even after buildup ends.
				if (front && score < 0.0f && board.flanks && dHome >= kLaneRefineryMinDist)
				{
					const int rSide = flankOf(r.spot);
					const float share = FrontShare(dHome, dEnemy);
					if ((rSide == FLANK_A || rSide == FLANK_B || (threeLanes && rSide == FLANK_C)) &&
						share >= kBuildupResourceMinShare)
						score = 1.0f + (0.55f - share);
				}
			}
			Vector spot;
			const float standoff = (std::max)(250.0f, rcbot_empires_ref_standoff.GetFloat());
			if (!taken && score >= 0.0f && ApproachSpot(r.spot, homeKnown, home, standoff, spot) && reachable(spot))
				free.push_back({ r.entity, spot, "resource", score });
		}
		auto bySortKey = [](const Candidate& a, const Candidate& b) { return a.sortKey < b.sortKey; };
		std::sort(enemy.begin(), enemy.end(), bySortKey);
		std::sort(free.begin(), free.end(), bySortKey);
		for (size_t k = 0; k < enemy.size() || k < free.size(); ++k)
		{
			if (k < enemy.size())
				push.push_back({ enemy[k].entity, enemy[k].spot, enemy[k].kind, rankBase + static_cast<float>(push.size()) });
			if (k < free.size())
				push.push_back({ free[k].entity, free[k].spot, free[k].kind, rankBase + static_cast<float>(push.size()) });
		}
	}
	if (push.empty() && enemyCvKnown)
	{
		Vector spot;
		if (ApproachSpot(enemyCv, homeKnown, home, 450.0f, spot) && reachable(spot))
			push.push_back({ enemyCvEntity, spot, enemyCvFromAnchor ? "enemy-base" : "enemy-cv", 0.0f });
	}
	// TODO 32 / Etappe A1 (4/4) build-up: squads secure their lane on the own half; if the
	// own-half filter would leave push empty (e.g. map without flags or own-half neutral
	// resources), stage at a controlled frontline rally point on the advance axis instead of
	// emptying push and collapsing every combat bot into defense/cv.
	if (board.buildup)
	{
		const float hArr[3] = { home.x, home.y, home.z };
		const float eArr[3] = { enemyCv.x, enemyCv.y, enemyCv.z };
		bool hasOwnHalf = false;
		for (const Candidate& c : push)
		{
			if (!homeKnown || !enemyCvKnown || axisFraction(c.spot) <= kLaneOwnHalfFraction)
			{
				hasOwnHalf = true;
				break;
			}
		}
		bool hasSnappedRally = false;
		float snappedRally[3] = { 0.0f, 0.0f, 0.0f };
		if (!hasOwnHalf && homeKnown && enemyCvKnown)
		{
			const Vector axis(enemyCv.x - home.x, enemyCv.y - home.y, 0.0f);
			const float axisLen = axis.Length2D();
			const Vector perp = axisLen > 1.0f
				? Vector(-axis.y / axisLen, axis.x / axisLen, 0.0f)
				: Vector(0.0f, 0.0f, 0.0f);
			static const float kFractions[] = {
				kBuildupRallyAxisFraction, 0.52f, 0.42f, 0.36f, kLaneOwnHalfFraction, 0.30f
			};
			static const float kLateralOffsets[] = { 0.0f, 500.0f, -500.0f, 1000.0f, -1000.0f };
			for (float snapRadius : { 600.0f, 1500.0f })
			{
				for (float frac : kFractions)
				{
					float raw[3] = {};
					if (!ComputeBuildupRallyPoint(hArr, eArr, raw, frac))
						continue;
					for (float lat : kLateralOffsets)
					{
						const Vector probe(raw[0] + perp.x * lat, raw[1] + perp.y * lat, raw[2]);
						Vector onMesh;
						if (!SnapToMesh(probe, snapRadius, onMesh) || !reachable(onMesh))
							continue;
						const float onFrac = axisFraction(onMesh);
						if (onFrac < 0.20f || onFrac > kLaneOwnHalfFraction)
							continue;
						snappedRally[0] = onMesh.x;
						snappedRally[1] = onMesh.y;
						snappedRally[2] = onMesh.z;
						hasSnappedRally = true;
						break;
					}
					if (hasSnappedRally)
						break;
				}
				if (hasSnappedRally)
					break;
			}
		}
		std::vector<PushCandidateSummary> summaries;
		summaries.reserve(push.size() + 1);
		for (const Candidate& c : push)
			summaries.push_back({ c.entity, { c.spot.x, c.spot.y, c.spot.z }, c.kind, c.sortKey });
		const int initialCount = static_cast<int>(summaries.size());
		if (summaries.empty())
			summaries.push_back(PushCandidateSummary());
		const int kept = FilterBuildupPushCandidates(
			summaries.data(), initialCount, static_cast<int>(summaries.size()),
			board.buildup, homeKnown, hArr, enemyCvKnown, eArr,
			hasSnappedRally, hasSnappedRally ? snappedRally : nullptr);
		push.clear();
		for (int idx = 0; idx < kept; ++idx)
		{
			const PushCandidateSummary& s = summaries[idx];
			push.push_back({ s.entity, Vector(s.pos[0], s.pos[1], s.pos[2]), s.kind, s.sortKey });
		}
	}
	const bool isEndgameOnly = !board.buildup && push.size() == 1 &&
		(std::strcmp(push[0].kind, "enemy-cv") == 0 || std::strcmp(push[0].kind, "enemy-base") == 0);
	// Playtest 10.12.: Do NOT synthesize fake empty-grass `lane-advance:-1` coordinates when a
	// lane has no real push target (e.g. emp_coast FLANK_C after capturing flag:169). Squads
	// always target real tactical objectives: their own lane's captured flag (ROLE_HOLD) or the
	// nearest spatially distinct real enemy/expansion objective.
	std::sort(push.begin(), push.end(), [](const Candidate& a, const Candidate& b) { return a.sortKey < b.sortKey; });
	{
		std::vector<int> sides;
		std::vector<PushCandidateSummary> summaries;
		sides.reserve(push.size());
		summaries.reserve(push.size());
		for (const Candidate& c : push)
		{
			sides.push_back(flankOf(c.spot));
			summaries.push_back({ c.entity, { c.spot.x, c.spot.y, c.spot.z }, c.kind, c.sortKey });
		}
		int pick[kMaxGoals];
		const int maxPushPicks = (distinctBotSquads >= 4 && threeLanes) ? kMaxGoals : (threeLanes ? 3 : 2);
		board.pushCount = PickSeparatedFlankGoals(summaries.data(), sides.data(), static_cast<int>(push.size()),
			board.flanks, threeLanes, kFlankMinGoalSeparation, pick, maxPushPicks);
		for (int g = 0; g < board.pushCount; ++g)
		{
			const Candidate& c = push[pick[g]];
			SetGoal(board.push[g], c.entity, c.spot, c.kind);
			board.pushSide[g] = sides[pick[g]];
		}
	}

	// --- Hold goals: own flags, refineries and forward barracks nearest the front.
	for (const Candidate& c : ownForward)
	{
		Vector spot;
		if (ApproachSpot(c.spot, homeKnown, home, 300.0f, spot) && reachable(spot))
			hold.push_back({ c.entity, spot, c.kind, 0.0f });
	}
	const bool frontKnown = enemyCvKnown || board.pushCount > 0;
	const Vector front = enemyCvKnown ? enemyCv : (board.pushCount > 0 ? GoalVector(board.push[0]) : Vector());
	for (Candidate& c : hold)
		c.sortKey = frontKnown ? Dist2D(c.spot, front) : (homeKnown ? -Dist2D(c.spot, home) : 0.0f);
	std::sort(hold.begin(), hold.end(), [](const Candidate& a, const Candidate& b) { return a.sortKey < b.sortKey; });
	std::vector<Candidate> holdEligible;
	for (const Candidate& c : hold)
	{
		// The base itself is the defenders' spot, not a hold goal.
		if (homeKnown && Dist2D(c.spot, home) < 1500.0f)
			continue;
		// leanDefense 2: without an alert, nobody holds a building on the own side (the base refinery
		// was the first hold goal on crossroads, 11v11 20261126-114928).
		if (rcbot_empires_lean_defense.GetInt() >= 2 && board.phase != PHASE_BASE_ALERT && homeKnown &&
			enemyCvKnown && FrontShare(Dist2D(c.spot, home), Dist2D(c.spot, enemyCv)) < 0.35f)
			continue;
		holdEligible.push_back(c);
	}
	{
		std::vector<int> sides;
		std::vector<PushCandidateSummary> summaries;
		sides.reserve(holdEligible.size());
		summaries.reserve(holdEligible.size());
		for (const Candidate& c : holdEligible)
		{
			sides.push_back(flankOf(c.spot));
			summaries.push_back({ c.entity, { c.spot.x, c.spot.y, c.spot.z }, c.kind, c.sortKey });
		}
		int pick[kMaxGoals];
		board.holdCount = PickSeparatedFlankGoals(summaries.data(), sides.data(), static_cast<int>(holdEligible.size()),
			board.flanks, threeLanes, kFlankMinGoalSeparation, pick);
		for (int g = 0; g < board.holdCount; ++g)
		{
			const Candidate& c = holdEligible[pick[g]];
			SetGoal(board.hold[g], c.entity, c.spot, c.kind);
			board.holdSide[g] = sides[pick[g]];
		}
	}

	board.teamBots = teamBots;
	// Alert at a hold goal (a forward own refinery): the hold bots answer it, no extra defenders are
	// pulled from the push (palmbay 164001: the only pusher became defender at every such alert).
	int alertHold = -1;
	if (board.phase == PHASE_BASE_ALERT)
		for (int g = 0; g < board.holdCount; ++g)
			if (board.hold[g].entity >= 0 && board.hold[g].entity == board.alert.entity)
				alertHold = g;
	const int leanDefense = rcbot_empires_lean_defense.GetInt();
	board.split = SplitRoles(count, teamBots, board.phase, board.holdCount > 0, leanDefense);
	const RoleSplit calm = SplitRoles(count, teamBots, PHASE_PUSH, board.holdCount > 0, leanDefense);
	if (alertHold >= 0 && calm.hold > 0)
		board.split = calm;
	else
		alertHold = -1;
	const int alertOverride = board.split.defense - calm.defense;
	board.split = ApplyGoalAvailabilityToSplit(board.split, board.pushCount, board.holdCount, board.allDefend, count);
	int roles[kMaxClients];
	AssignRoles(prev, locked, count, board.split, roles);
	// TODO 39 / P1-b / Playtest 10.12.: Use persistent squad-to-lane bindings with hysteresis,
	// scope alertHold to the threatened lane's own squad (never pulling Flank A across the map to
	// Flank B), and when a lane just captured its flag (push cleared -> flag now in hold[]), keep
	// that lane's squad holding its flag instead of bouncing across opposite flanks.
	const int alertHoldSide = (alertHold >= 0 && alertHold < board.holdCount) ? board.holdSide[alertHold] : FLANK_NONE;
	bool alertLaneHasSquad = false;
	if (alertHoldSide >= FLANK_A && alertHoldSide <= FLANK_C)
	{
		for (int k = 0; k < count; ++k)
		{
			const int sq = squads[k];
			if (sq > 0 && sq < kMaxClients && !humanLed[sq] && state.squadLane[sq] == alertHoldSide)
			{
				alertLaneHasSquad = true;
				break;
			}
		}
	}
	int botFlanks[kMaxClients] = {};
	int botLaneFlagHold[kMaxClients];
	for (int k = 0; k < count; ++k)
	{
		botLaneFlagHold[k] = -1;
		const int squad = squads[k];
		const bool squadHumanLed = squad > 0 && squad < kMaxClients && humanLed[squad];
		botFlanks[k] = (!board.flanks || squad <= 0 || squad >= kMaxClients || squadHumanLed)
			? FLANK_NONE : state.squadLane[squad];
		const int effAlertHold = (alertHold >= 0 &&
			ShouldSquadAnswerHoldAlert(botFlanks[k], alertHoldSide, alertLaneHasSquad)) ? alertHold : -1;
		roles[k] = ResolveLaneHoldRole(roles[k], botFlanks[k],
			board.holdSide, board.holdCount, board.pushSide, board.pushCount, effAlertHold);
		if (!board.allDefend && roles[k] == ROLE_PUSH && botFlanks[k] != FLANK_NONE)
		{
			int ownFlagHoldIdx = -1;
			if (ShouldHoldOwnLaneFlagWhenPushCleared(botFlanks[k], board.pushSide, board.pushCount,
				board.hold, board.holdSide, board.holdCount, ownFlagHoldIdx))
			{
				roles[k] = ROLE_HOLD;
				botLaneFlagHold[k] = ownFlagHoldIdx;
			}
		}
	}
	// Compute per-squad live centroid for locality-aware fallback when a squad's lane has no push goal.
	float squadCentroid[kMaxClients][3] = {};
	int squadCentroidCount[kMaxClients] = {};
	for (int k = 0; k < count; ++k)
	{
		const int sq = squads[k];
		if (sq <= 0 || sq >= kMaxClients)
			continue;
		edict_t* pe = engine->PEntityOfEntIndex(clients[k]);
		if (pe == nullptr || pe->IsFree() || !CBotGlobals::entityIsAlive(pe))
			continue;
		const Vector p = CBotGlobals::entityOrigin(pe);
		squadCentroid[sq][0] += p.x;
		squadCentroid[sq][1] += p.y;
		squadCentroid[sq][2] += p.z;
		++squadCentroidCount[sq];
	}
	for (int s = 1; s < kMaxClients; ++s)
	{
		if (squadCentroidCount[s] > 0)
		{
			const float inv = 1.0f / static_cast<float>(squadCentroidCount[s]);
			squadCentroid[s][0] *= inv;
			squadCentroid[s][1] *= inv;
			squadCentroid[s][2] *= inv;
		}
	}
	// Wave 9: Keep pure-bot squads unified on one role (PUSH or HOLD) and one objective.
	int squadUnifiedRole[kMaxClients] = {};
	int squadPushGoal[kMaxClients];
	int squadHoldGoal[kMaxClients];
	for (int s = 0; s < kMaxClients; ++s)
		squadPushGoal[s] = squadHoldGoal[s] = -2;
	if (rcbot_empires_bot_squad_cohesion.GetBool() && !board.allDefend)
	{
		for (int k = 0; k < count; ++k)
		{
			const int sq = squads[k];
			if (sq <= 0 || sq >= kMaxClients || humanLed[sq])
				continue;
			if (roles[k] == ROLE_DEFENSE)
				continue;
			int pos = -1;
			const bool isLeader = readEmpiresIntProperty(engine->PEntityOfEntIndex(clients[k]), "m_iSquadPosition", pos) && pos == 0;
			if (squadUnifiedRole[sq] == 0 || isLeader)
				squadUnifiedRole[sq] = roles[k];
		}
		for (int k = 0; k < count; ++k)
		{
			const int sq = squads[k];
			if (sq > 0 && sq < kMaxClients && !humanLed[sq] && roles[k] != ROLE_DEFENSE && squadUnifiedRole[sq] != 0)
			{
				const int effAlertHold = (alertHold >= 0 &&
					ShouldSquadAnswerHoldAlert(botFlanks[k], alertHoldSide, alertLaneHasSquad)) ? alertHold : -1;
				roles[k] = ResolveLaneHoldRole(squadUnifiedRole[sq], botFlanks[k],
					board.holdSide, board.holdCount, board.pushSide, board.pushCount, effAlertHold);
				if (botLaneFlagHold[k] >= 0 && roles[k] == ROLE_PUSH)
					roles[k] = ROLE_HOLD;
			}
		}
	}
	// TODO 71 (Wave 2): Do not pull bots already standing directly at/in an uncaptured enemy/neutral
	// flag (< 500 HU) away to answer a distant refinery alert unless main base is under BASE_SIEGE.
	int protectedFlagEntity[kMaxClients] = {};
	if (!board.baseSiege && !board.allDefend && board.alert.valid() && board.pushCount > 0 &&
		std::strcmp(board.alert.kind, "refinery") == 0)
	{
		const Vector alertPos = GoalVector(board.alert);
		for (int k = 0; k < count; ++k)
		{
			if (roles[k] != ROLE_DEFENSE && !(roles[k] == ROLE_HOLD && alertHold >= 0))
				continue;
			edict_t* pe = engine->PEntityOfEntIndex(clients[k]);
			if (pe == nullptr || pe->IsFree() || !CBotGlobals::entityIsAlive(pe))
				continue;
			const Vector botPos = CBotGlobals::entityOrigin(pe);
			int nearCapEnt = -1;
			for (const CEmpiresMod::CapturePointObservation& pt : mod->getCapturePoints())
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
				if (Dist2D(botPos, anchor) < EmpiresGoalRoam::kFlagCaptureAlertProtectDist &&
					std::fabs(botPos.z - anchor.z) < 260.0f)
				{
					nearCapEnt = pt.entityIndex;
					break;
				}
			}
			if (nearCapEnt > 0 && EmpiresGoalRoam::ShouldProtectFlagCapturerFromAlert(
				true, board.baseSiege, true, Dist2D(botPos, alertPos)))
			{
				roles[k] = ROLE_PUSH;
				protectedFlagEntity[k] = nearCapEnt;
			}
		}
	}
	int pushGoalCounts[kMaxGoals] = {};
	int holdGoalCounts[kMaxGoals] = {};
	for (int k = 0; k < count; ++k)
	{
		const int i = clients[k];
		board.role[i] = roles[k];
		const int squad = squads[k];
		const bool squadHumanLed = squad > 0 && squad < kMaxClients && humanLed[squad];
		const bool pureBotSquad = rcbot_empires_bot_squad_cohesion.GetBool() && squad > 0 && squad < kMaxClients && !squadHumanLed;
		board.flank[i] = botFlanks[k];
		if (roles[k] == ROLE_PUSH)
		{
			int pinnedPush = -1;
			if (protectedFlagEntity[k] > 0)
			{
				for (int g = 0; g < board.pushCount; ++g)
					if (board.push[g].entity == protectedFlagEntity[k])
					{
						pinnedPush = g;
						break;
					}
			}
			if (pinnedPush >= 0)
			{
				board.goal[i] = pinnedPush;
			}
			else if (pureBotSquad && squadPushGoal[squad] != -2)
			{
				board.goal[i] = squadPushGoal[squad];
			}
			else
			{
				const int stickyEnt = (pureBotSquad && squad > 0 && squad < kMaxClients) ? state.squadStickyGoal[squad] : -1;
				const float* centroid = (pureBotSquad && squad > 0 && squad < kMaxClients && squadCentroidCount[squad] > 0)
					? squadCentroid[squad] : nullptr;
				board.goal[i] = SelectGoalForFlank(board.flank[i], board.pushSide, board.pushCount,
					pushGoalCounts, isEndgameOnly, board.push, stickyEnt, centroid);
				if (pureBotSquad)
				{
					squadPushGoal[squad] = board.goal[i];
					if (board.goal[i] >= 0 && board.goal[i] < board.pushCount && board.push[board.goal[i]].entity > 0)
						state.squadStickyGoal[squad] = board.push[board.goal[i]].entity;
				}
			}
			if (board.goal[i] >= 0 && board.goal[i] < board.pushCount)
				++pushGoalCounts[board.goal[i]];
		}
		else if (roles[k] == ROLE_HOLD)
		{
			if (pureBotSquad && squadHoldGoal[squad] != -2)
			{
				board.goal[i] = squadHoldGoal[squad];
			}
			else if (botLaneFlagHold[k] >= 0 && botLaneFlagHold[k] < board.holdCount)
			{
				board.goal[i] = botLaneFlagHold[k];
				if (pureBotSquad)
					squadHoldGoal[squad] = board.goal[i];
			}
			else
			{
				const bool useAlertHold = alertHold >= 0 &&
					ShouldSquadAnswerHoldAlert(board.flank[i], alertHoldSide, alertLaneHasSquad);
				board.goal[i] = useAlertHold ? alertHold :
					SelectGoalForFlank(board.flank[i], board.holdSide, board.holdCount, holdGoalCounts, false);
				if (pureBotSquad)
					squadHoldGoal[squad] = board.goal[i];
			}
			if (board.goal[i] >= 0 && board.goal[i] < board.holdCount)
				++holdGoalCounts[board.goal[i]];
		}
		if (roles[k] != state.lastRole[i])
		{
			const Goal* goal = RoleGoal(board, i);
			RCBOT_DIAG("[RCBOT2] team-director role team=%d userid=%d role=%s from=%s goal=%s:%d t=%.0f held=%.0f\n", team,
				engine->GetPlayerUserId(engine->PEntityOfEntIndex(i)), RoleName(roles[k]), RoleName(state.lastRole[i]),
				goal != nullptr ? goal->kind : "-", goal != nullptr ? goal->entity : -1, now,
				state.lastRole[i] != ROLE_NONE ? now - state.roleSince[i] : 0.0f);
			state.roleSince[i] = now;
		}
		// Goal changes (also inside a role) for the flank measurement.
		const Goal* goal = RoleGoal(board, i);
		const int goalEntity = roles[k] == ROLE_PUSH || roles[k] == ROLE_HOLD ? (goal != nullptr ? goal->entity : -1) : -2;
		if (goalEntity != state.lastGoalEntity[i])
		{
			const Goal* laneDef = LaneBuildingDefendGoal(board, i);
			const int goalSide = (goal != nullptr && goal == laneDef) ? board.flank[i] :
				(goal == nullptr || board.goal[i] < 0 ? FLANK_NONE :
				(roles[k] == ROLE_PUSH ? board.pushSide[board.goal[i]] : board.holdSide[board.goal[i]]));
			if (goalEntity != -2)
				RCBOT_DIAG("[RCBOT2] team-director goal team=%d userid=%d role=%s squad=%d flank=%s goal=%s:%d side=%s flanks=%d\n",
					team, engine->GetPlayerUserId(engine->PEntityOfEntIndex(i)), RoleName(roles[k]), squad,
					FlankName(board.flank[i]), goal != nullptr ? goal->kind : "-", goalEntity, FlankName(goalSide),
					board.flanks ? 1 : 0);
			state.lastGoalEntity[i] = goalEntity;
		}
	}
	// Keep a stall timer only while a living attacker is assigned to this flag.
	for (const auto& point : mod->getCapturePoints())
	{
		float nearest = -1.0f;
		for (int k = 0; k < count; ++k)
		{
			const int client = clients[k];
			const Goal* goal = RoleGoal(board, client);
			if (roles[k] != ROLE_PUSH || goal == nullptr || goal->entity != point.entityIndex)
				continue;
			edict_t* player = engine->PEntityOfEntIndex(client);
			if (!CBotGlobals::entityIsAlive(player))
				continue;
			const float distance = (CBotGlobals::entityOrigin(player) - GoalVector(*goal)).Length();
			if (nearest < 0.0f || distance < nearest)
				nearest = distance;
		}
		if (nearest < 0.0f)
		{
			state.flagProgress.erase(point.entityIndex);
			continue;
		}
		const bool occupied = team == EMP_TEAM_NF ? !point.nfOccupantUserIds.empty() : !point.beOccupantUserIds.empty();
		if (state.flagProgress[point.entityIndex].stalled(now, nearest, occupied))
		{
			state.pushAvoid[point.entityIndex] = now + kFlagAvoid;
			state.flagProgress.erase(point.entityIndex);
			RCBOT_DIAG("[RCBOT2] team-director team=%d push-avoid entity=%d seconds=%.0f reason=no-progress\n",
				team, point.entityIndex, kFlagAvoid);
		}
	}
	// Release scouted empty resource push goals after kResourceScoutClearSeconds without enemy
	// contacts or an own engineer nearby so push infantry rotates instead of patrolling empty nodes.
	for (int g = 0; g < board.pushCount; ++g)
	{
		const Goal& goal = board.push[g];
		if (goal.entity <= 0 || std::strcmp(goal.kind, "resource") != 0)
			continue;
		const Vector goalPos = GoalVector(goal);
		bool arrived = false;
		for (int k = 0; k < count; ++k)
		{
			const int client = clients[k];
			const Goal* assigned = RoleGoal(board, client);
			if (roles[k] != ROLE_PUSH || assigned == nullptr || assigned->entity != goal.entity)
				continue;
			edict_t* player = engine->PEntityOfEntIndex(client);
			if (player != nullptr && CBotGlobals::entityIsAlive(player) &&
				Dist2D(CBotGlobals::entityOrigin(player), goalPos) <= kResourceScoutArriveDist)
			{
				arrived = true;
				break;
			}
		}
		bool contestedOrEng = false;
		if (arrived)
		{
			for (const EmpiresTeamIntel::Contact& c : state.intel.contacts)
			{
				if (!c.active(now))
					continue;
				const float dx = c.pos[0] - goalPos.x;
				const float dy = c.pos[1] - goalPos.y;
				if (dx * dx + dy * dy <= 1200.0f * 1200.0f)
				{
					contestedOrEng = true;
					break;
				}
			}
			for (int i = 1; !contestedOrEng && i <= gpGlobals->maxClients; ++i)
			{
				edict_t* p = engine->PEntityOfEntIndex(i);
				if (p == nullptr || p->IsFree() || !CBotGlobals::entityIsAlive(p) ||
					CClassInterface::getTeam(p) != team)
					continue;
				if (Dist2D(CBotGlobals::entityOrigin(p), goalPos) > 900.0f)
					continue;
				if (CBot* b = CBots::getBotPointer(p))
				{
					if (static_cast<CBotEmpires*>(b)->isEmpiresEngineerClass())
						contestedOrEng = true;
				}
			}
		}
		const float clearSecs = (!board.buildup && now > 90.0f)
			? kResourceScoutPostOpeningClearSeconds : kResourceScoutClearSeconds;
		if (state.resourceProgress[goal.entity].update(now, arrived, contestedOrEng, clearSecs))
		{
			state.pushAvoid[goal.entity] = now + kFlagAvoid;
			state.resourceProgress.erase(goal.entity);
			RCBOT_DIAG("[RCBOT2] stall-escalate who=director-push stage=1 reason=resource-clear team=%d entity=%d seconds=%.0f\n",
				team, goal.entity, clearSecs);
			RCBOT_DIAG("[RCBOT2] team-director team=%d push-avoid entity=%d seconds=%.0f reason=resource-clear\n",
				team, goal.entity, kFlagAvoid);
		}
	}
	for (auto it = state.resourceProgress.begin(); it != state.resourceProgress.end(); )
	{
		bool stillPush = false;
		for (int g = 0; g < board.pushCount; ++g)
			if (board.push[g].entity == it->first && std::strcmp(board.push[g].kind, "resource") == 0)
				stillPush = true;
		it = stillPush ? std::next(it) : state.resourceProgress.erase(it);
	}
	for (int i = 1; i < kMaxClients; ++i)
		state.lastRole[i] = board.role[i];
	board.updatedAt = now;

	// --- Log on change of phase / goals / split, else every kLogEvery.
	char sig[256];
	auto goalText = [](const Goal* goals, int n, char* out, size_t size)
	{
		out[0] = '\0';
		size_t used = 0;
		for (int g = 0; g < n && used + 1 < size; ++g)
			used += snprintf(out + used, size - used, "%s%s:%d", g > 0 ? "," : "", goals[g].kind, goals[g].entity);
		if (n == 0)
			snprintf(out, size, "-");
	};
	char pushText[96], holdText[96];
	goalText(board.push, board.pushCount, pushText, sizeof(pushText));
	goalText(board.hold, board.holdCount, holdText, sizeof(holdText));
	char sideText[24];
	snprintf(sideText, sizeof(sideText), "%s%s%s%s/%s%s%s%s",
		board.pushCount > 0 ? FlankName(board.pushSide[0]) : "",
		board.pushCount > 1 ? FlankName(board.pushSide[1]) : "",
		board.pushCount > 2 ? FlankName(board.pushSide[2]) : "",
		board.pushCount > 3 ? FlankName(board.pushSide[3]) : "",
		board.holdCount > 0 ? FlankName(board.holdSide[0]) : "",
		board.holdCount > 1 ? FlankName(board.holdSide[1]) : "",
		board.holdCount > 2 ? FlankName(board.holdSide[2]) : "",
		board.holdCount > 3 ? FlankName(board.holdSide[3]) : "");
	int flankBotCounts[4] = {};
	for (int i = 1; i < kMaxClients; ++i)
		if (board.flank[i] >= FLANK_A && board.flank[i] <= FLANK_C)
			++flankBotCounts[board.flank[i]];
	char laneText[8] = "-";
	if (board.laneCount > 0)
	{
		size_t lu = 0;
		for (int l = 0; l < board.laneCount && lu + 1 < sizeof(laneText); ++l)
			lu += snprintf(laneText + lu, sizeof(laneText) - lu, "%s", FlankName(board.lanes[l]));
	}
	snprintf(sig, sizeof(sig), "%s|%s|%s|%d|%d/%d/%d|%d|%s|%s", PhaseName(board.phase), pushText, holdText, board.alert.entity,
		board.split.push, board.split.hold, board.split.defense, board.flanks ? 1 : 0, sideText, laneText);
	if (state.lastSignature != sig || now >= state.nextLog)
	{
		state.lastSignature = sig;
		state.nextLog = now + kLogEvery;
		RCBOT_DIAG("[RCBOT2] team-director team=%d phase=%s push=%s hold=%s alert=%s:%d reason=%s override=%d alert-hold=%d stabilize=%s roles=%d/%d/%d free=%d bots=%d tickets=%.0f/%.0f known=%d flanks=%d sides=%s lanes=%s flank_bots=%d/%d/%d\n",
			team, PhaseName(board.phase), pushText, holdText, board.alert.kind, board.alert.entity, board.alertReason,
			alertOverride, alertHold,
			board.phase == PHASE_STABILIZE ? state.stabilization.reason : "-", board.split.push, board.split.hold,
			board.split.defense, count, teamBots, board.tickets, board.ticketsMax, board.ticketsKnown ? 1 : 0,
			board.flanks ? 1 : 0, sideText, laneText,
			flankBotCounts[FLANK_A], flankBotCounts[FLANK_B], flankBotCounts[FLANK_C]);
		if (fair)
		{
			// sources since the last line: report=bot sight report, then IntelSource 1..4
			RCBOT_DIAG("[RCBOT2] team-intel team=%d contacts=%d inf=%d veh=%d bld=%d cv=%d report=%d radar=%d camera=%d "
				"spotted=%d sight=%d traces=%d hidden=%d cv_from=%s\n", team,
				EmpiresTeamIntel::CountActive(intel, 0u, now),
				EmpiresTeamIntel::CountActive(intel, EmpiresTeamIntel::KindBit(EmpiresTeamIntel::CONTACT_INFANTRY), now),
				EmpiresTeamIntel::CountActive(intel, EmpiresTeamIntel::KindBit(EmpiresTeamIntel::CONTACT_VEHICLE) |
					EmpiresTeamIntel::KindBit(EmpiresTeamIntel::CONTACT_APC), now),
				EmpiresTeamIntel::CountActive(intel, EmpiresTeamIntel::KindBit(EmpiresTeamIntel::CONTACT_BUILDING), now),
				EmpiresTeamIntel::CountActive(intel, EmpiresTeamIntel::KindBit(EmpiresTeamIntel::CONTACT_ENEMY_CV), now),
				state.intelSources[0], state.intelSources[1], state.intelSources[2], state.intelSources[3],
				state.intelSources[4], state.intelTraces, state.intelHidden, enemyCvFromAnchor ? "anchor" : "seen");
			for (int& c : state.intelSources)
				c = 0;
			state.intelTraces = 0;
			state.intelHidden = 0;
		}
	}
	auto isBuiltFn = [this](edict_t* e)
	{
		int health = 1;
		if (readEmpiresEntityIntProperty(e, "m_iHealth", health) && health <= 0)
			return false;
		bool built = false;
		return !readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", built) || built;
	};
	UpdateThreatMap(team, state, now, isBuiltFn);
	PushVehicleDangerZones(team, state, now, isBuiltFn);
}

// Nearest enabled own spawn point to `to` (same entities and enabled flag as resolveEmpiresLiveSpawnId).
bool CBotEmpires::findNearestEmpiresSpawn(int team, const Vector& to, int& spawnId, Vector& at) const
{
	spawnId = -1;
	if (servertools == nullptr)
		return false;
	const char* classname = team == EMP_TEAM_NF ? "emp_info_player_nf" : "emp_info_player_imp";
	// APC spawns put the bot in a passenger seat, not near the goal (expert review 21.11., palmbay 161706:
	// kill-spawn vf-buyer spawned in APC 229, exit blocked, never reached the factory).
	std::vector<Vector> apcs;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr || std::strcmp(e->GetClassName(), "emp_vehicle") != 0)
			continue;
		int vTeam = -1, chassis = -1;
		if (readEmpiresEntityIntProperty(e, "m_iTeamNum", vTeam) && vTeam == team &&
			readEmpiresEntityIntProperty(e, "m_iChassis", chassis) && (chassis == 1 || chassis == 9) &&
			EmpiresVehicleAlive(this, e))
			apcs.push_back(CBotGlobals::entityOrigin(e));
	}
	float best = 0.0f;
	for (CBaseEntity* entity = servertools->FirstEntity(); entity != nullptr; entity = servertools->NextEntity(entity))
	{
		IServerUnknown* unknown = reinterpret_cast<IServerUnknown*>(entity);
		IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
		edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
		const char* cls = net != nullptr ? net->GetClassName() : nullptr;
		// Barracks spawn points use NF/Imp, while APC spawns use lowercase classnames.
		if (e == nullptr || e->IsFree() || cls == nullptr || V_stricmp(cls, classname) != 0)
			continue;
		char raw[32] = {};
		if (!servertools->GetKeyValue(entity, "pointNumber", raw, sizeof(raw)) || raw[0] < '0' || raw[0] > '9')
			continue;
		if (!EmpiresIsSpawnPointEnabled(entity))
			continue; // CEmpSpawn::m_bEnabled ("spawnEnabled" DataMap / +0x354 fallback)
		const Vector pos = CBotGlobals::entityOrigin(e);
		bool apcSpawn = false;
		for (const Vector& apc : apcs)
			apcSpawn = apcSpawn || Dist2D(pos, apc) < 350.0f;
		if (apcSpawn)
			continue;
		const float d = Dist2D(pos, to);
		if (spawnId < 0 || d < best)
		{
			spawnId = std::atoi(raw);
			at = pos;
			best = d;
		}
	}
	return spawnId >= 0;
}

// TODO 70 (Wave 2): Fair-play emergency kill-spawn strictly during an active main-base
// BASE_SIEGE for at most 3 far Grenadiers/Engineers (>= 3500 HU from base, saving >= 2000 HU),
// strictly out of enemy sight (including reverse LOS check from living enemies <= 3500 HU) and
// >= 6 s out of combat. General open-field / VF-buyer kill-spawns remain permanently disabled.
void CBotEmpires::tickEmpiresKillSpawn()
{
	if (gpGlobals == nullptr || engine == nullptr || helpers == nullptr ||
		m_pEdict == nullptr || m_pEdict->IsFree())
		return;
	const float now = gpGlobals->curtime;
	if (now < m_killSpawn.nextCheck)
		return;
	m_killSpawn.nextCheck = now + 1.0f;
	if (m_killSpawn.missed)
	{
		// Pre-selected spawn was unusable at respawn: cool down this bot for 10 min.
		m_killSpawn.missed = false;
		m_killSpawn.last = now + 600.0f;
		RCBOT_DIAG("[RCBOT2] kill-spawn missed userid=%d cooldown=690\n", engine->GetPlayerUserId(m_pEdict));
	}
	if (!rcbot_empires_base_defense_all.GetBool() || EmpiresIsEngibot(m_pEdict))
		return;
	const int team = getTeam();
	TeamState* state = team == EMP_TEAM_NF || team == EMP_TEAM_BE ? &s_team[team] : nullptr;
	const Board* board = EmpiresTeamDirectorBoard(team);
	if (state == nullptr || board == nullptr || !board->baseSiege || !board->alert.valid())
		return;
	const int client = engine->IndexOfEdict(m_pEdict);
	if (client <= 0 || client >= kMaxClients || EmpiresLawlietIsCrew(team, client))
		return;

	int classId = -1;
	bool classDesired = false, classDesiredKnown = false;
	const char* classProp = nullptr;
	if (!readEmpiresClass(m_pEdict, classId, classDesired, classDesiredKnown, classProp))
		return;

	const Vector goal = GoalVector(board->alert);
	int spawnId = -1;
	Vector spawnAt;
	if (!findNearestEmpiresSpawn(team, goal, spawnId, spawnAt))
		return;
	const Vector origin = getOrigin();

	BaseSiegeKillSpawnInput in;
	in.enabled = rcbot_empires_base_defense_all.GetBool();
	in.baseSiegeActive = board->baseSiege;
	in.alive = isAlive() && m_pPlayerInfo != nullptr && !m_pPlayerInfo->IsDead();
	in.onFoot = EmpiresVehiclePlayerVehicle(this, m_pEdict) < 0 && m_commanderEntry.stage == 0 &&
		!commanderVehicleEntryActive() && m_vehicle.stage == EmpiresVehicleStage::NONE;
	in.isGrenadier = classId == EMP_CLASS_GRENADIER;
	in.isEngineer = classId == EMP_CLASS_ENGINEER;
	in.busy = m_buildAssign.stage != 0 || m_revive.target != 0 || m_heal.target != 0 ||
		m_commanderBuild.stage != 0 || m_buildingAttack.mode != 0 ||
		m_engRepairAction.barracks.get() != nullptr || isEmpiresMortarActionActive() ||
		isEmpiresMineActionActive() || m_turretAttack.rocketUntil > 0.0f ||
		(m_rpg.guideUntil > 0.0f && now < m_rpg.guideUntil) ||
		empiresDeployBusy() || m_ammoCrate.stage != 0 ||
		m_turretBuild.armed || m_turretBuild.building != 0 || empiresVehicleRepairClaimed();
	int order = 0;
	in.foreignOrder = hasActiveHumanCommanderOrder() || hasActiveEmpiresMoveAnchor() ||
		isFollowingHumanSquadLeader() ||
		(readEmpiresIntProperty(m_pEdict, "m_iCommandType", order) && order != 0 &&
			!EmpiresCommanderOrderIsOurs(team, client));
	const float realNow = engine->Time();
	const float lastCombat = (std::max)(m_fLastHurtTime, m_fLastSeeEnemy);
	in.sinceCombat = lastCombat > 0.0f ? realNow - lastCombat : 1.0e9f;
	in.inEnemySight = hasEnemy() || hasSomeConditions(CONDITION_SEE_CUR_ENEMY) ||
		m_skirmish.active || m_skirmish.phase != 0;
	in.nearUncapturedFlag = isNearUncapturedEmpiresFlag(EmpiresGoalRoam::kFlagCaptureAlertProtectDist);
	in.distToBase = Dist2D(origin, goal);
	in.savedDistance = in.distToBase - Dist2D(spawnAt, goal);
	in.ticketsKnown = board->ticketsKnown;
	in.tickets = board->tickets;
	in.ticketsMax = board->ticketsMax;
	in.sinceOwnKillSpawn = now - m_killSpawn.last;
	in.sinceTeamKillSpawn = now - state->board.lastKillSpawn;
	in.siegeKillSpawnsUsed = state->siegeKillSpawns;
	in.siegeGrenadiersUsed = state->siegeGrenadierKillSpawns;
	in.siegeEngineersUsed = state->siegeEngineerKillSpawns;

	const char* block = BaseSiegeKillSpawnBlock(in);
	if (block == nullptr)
	{
		// Strict bidirectional fair-play check: verify no living enemy player/vehicle within 3500 HU
		// currently has line of sight to this bot before allowing emergency base-siege recall.
		const int enemyTeam = team == EMP_TEAM_NF ? EMP_TEAM_BE : EMP_TEAM_NF;
		const Vector myChest = origin + Vector(0.0f, 0.0f, 44.0f);
		for (int i = 1; i <= gpGlobals->maxClients && !in.inEnemySight; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = e != nullptr && !e->IsFree() && playerinfomanager != nullptr
				? playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->IsObserver() ||
				info->GetTeamIndex() != enemyTeam || info->GetHealth() <= 0)
				continue;
			Vector enemyPos = CBotGlobals::entityOrigin(e);
			const int vehIdx = EmpiresVehiclePlayerVehicle(this, e);
			if (vehIdx > 0 && vehIdx < gpGlobals->maxEntities)
			{
				edict_t* ve = engine->PEntityOfEntIndex(vehIdx);
				if (ve != nullptr && !ve->IsFree())
					enemyPos = CBotGlobals::entityOrigin(ve);
			}
			const Vector enemyEye = enemyPos + Vector(0.0f, 0.0f, vehIdx > 0 ? 96.0f : 64.0f);
			if ((enemyEye - myChest).Length() <= 3500.0f && CBotGlobals::isVisible(enemyEye, myChest))
				in.inEnemySight = true;
		}
		block = BaseSiegeKillSpawnBlock(in);
	}
	if (block != nullptr)
	{
		if ((in.isGrenadier || in.isEngineer) && in.distToBase >= kBaseSiegeKillSpawnMinDist &&
			now >= m_killSpawn.nextBlockLog &&
			std::strcmp(block, "siege-cap") != 0 && std::strcmp(block, "grenadier-cap") != 0 &&
			std::strcmp(block, "engineer-cap") != 0)
		{
			m_killSpawn.nextBlockLog = now + 20.0f;
			RCBOT_DIAG("[RCBOT2] kill-spawn skip userid=%d reason=base-siege block=%s dist=%.0f saved_dist=%.0f\n",
				engine->GetPlayerUserId(m_pEdict), block, in.distToBase, in.savedDistance);
		}
		return;
	}

	++state->siegeKillSpawns;
	if (in.isGrenadier)
		++state->siegeGrenadierKillSpawns;
	else if (in.isEngineer)
		++state->siegeEngineerKillSpawns;
	m_killSpawn.last = now;
	state->board.lastKillSpawn = now;
	m_killSpawn.id = spawnId;
	m_killSpawn.idUntil = now + 30.0f;
	RCBOT_DIAG("[RCBOT2] kill-spawn userid=%d team=%d reason=base-siege class=%d spawn_id=%d dist=%.0f saved_dist=%.0f used=%d/%d tickets=%.0f\n",
		engine->GetPlayerUserId(m_pEdict), team, classId, spawnId, in.distToBase, in.savedDistance,
		state->siegeKillSpawns, kBaseSiegeMaxKillSpawns, in.tickets);
	helpers->ClientCommand(m_pEdict, "kill\n");
}
