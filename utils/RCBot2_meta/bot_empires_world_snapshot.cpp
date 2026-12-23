#include "bot_empires_world_snapshot.h"

#include "bot.h"
#include "bot_cvars.h"
#include "bot_empires.h"
#include "bot_empires_telemetry.h"
#include "bot_empires_vehicle_gate_wall.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_navmesh_api.h"
#include "bot_navmesh_stuck_block.h"
#include "dt_send.h"
#include "edict.h"
#include "iplayerinfo.h"
#include "server_class.h"
#include "toolframework/itoolentity.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

extern IVEngineServer* engine;
extern IServerGameDLL* servergamedll;
extern IPlayerInfoManager* playerinfomanager;
extern CGlobalVars* gpGlobals;

class CBotEmpires;
bool EmpiresVehicleAlive(const CBotEmpires* bot, const edict_t* vehicle); // bot_empires_vehicle.cpp
bool EmpiresVehicleIsWreck(const edict_t* vehicle);

namespace
{
using EmpiresPerf::PropKey;
using EmpiresPerf::PropKeyHash;

struct CachedSendProp
{
	bool resolved = false;
	bool found = false;
	unsigned offset = 0;
	SendPropType type = DPT_Int;
	int numElements = 0;
	int elementStride = 0;
	SendTable* dataTable = nullptr;
	SendProp* arrayProp = nullptr;
};

struct CachedDataMapProp
{
	bool found = false;
	unsigned offset = 0;
};

std::unordered_map<PropKey, CachedSendProp, PropKeyHash> g_sendPropCache;
std::unordered_map<PropKey, CachedDataMapProp, PropKeyHash> g_dataMapCache;
const ServerClass* g_empPlayerClass = nullptr;
bool g_empPlayerClassLookedUp = false;

const ServerClass* GetEmpPlayerClass()
{
	if (!g_empPlayerClassLookedUp && servergamedll != nullptr)
	{
		g_empPlayerClass = UTIL_FindServerClass("CEmpPlayer");
		g_empPlayerClassLookedUp = true;
	}
	return g_empPlayerClass;
}

const CachedSendProp& LookupSendProp(const ServerClass* pClass, const char* propName)
{
	static const CachedSendProp kEmpty{};
	if (pClass == nullptr || pClass->m_pTable == nullptr || propName == nullptr)
		return kEmpty;

	PropKey lookup;
	lookup.tableOwner = pClass;
	lookup.propName = propName;
	auto it = g_sendPropCache.find(lookup);
	if (it != g_sendPropCache.end())
		return it->second;

	CachedSendProp entry;
	entry.resolved = true;
	SendProp* pProp = UTIL_FindSendProp(pClass->m_pTable, propName);
	unsigned offset = 0;
	if (pProp != nullptr && UTIL_FindSendPropInfo(pClass, propName, &offset) && offset != 0)
	{
		entry.found = true;
		entry.offset = offset;
		entry.type = pProp->GetType();
		entry.numElements = pProp->GetNumElements();
		entry.elementStride = pProp->GetElementStride();
		entry.dataTable = pProp->GetDataTable();
		entry.arrayProp = pProp->GetArrayProp();
	}

	PropKey store;
	store.tableOwner = pClass;
	store.ownedName = propName;
	store.propName = nullptr;
	auto inserted = g_sendPropCache.emplace(std::move(store), entry);
	return inserted.first->second;
}

unsigned LookupDataMapOffset(CBaseEntity* entity, const char* propName)
{
	if (entity == nullptr || propName == nullptr)
		return 0;
	const datamap_t* pMap = CBaseEntity_GetDataDescMap(entity);
	if (pMap == nullptr)
		return 0;

	PropKey lookup;
	lookup.tableOwner = pMap;
	lookup.propName = propName;
	auto it = g_dataMapCache.find(lookup);
	if (it != g_dataMapCache.end())
		return it->second.found ? it->second.offset : 0;

	const unsigned offset = UTIL_FindInDataMap(pMap, propName);
	PropKey store;
	store.tableOwner = pMap;
	store.ownedName = propName;
	store.propName = nullptr;
	g_dataMapCache.emplace(std::move(store), CachedDataMapProp{ offset != 0, offset });
	return offset;
}

int CheckedHandleIndexCached(const CBaseHandle* handle)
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

CBaseEntity* GetBaseEntitySafe(const edict_t* edict, const ServerClass** outClass = nullptr)
{
	if (outClass != nullptr)
		*outClass = nullptr;
	edict_t* cur = const_cast<edict_t*>(edict);
	if (cur == nullptr || cur->IsFree() || CBotGlobals::clientSlotStale(cur))
		return nullptr;
	IServerUnknown* unknown = cur->GetUnknown();
	if (unknown == nullptr)
		return nullptr;
	if (outClass != nullptr)
	{
		IServerNetworkable* net = unknown->GetNetworkable();
		*outClass = net != nullptr ? net->GetServerClass() : nullptr;
	}
	return unknown->GetBaseEntity();
}

EmpiresWorldSnapshot g_snapshot;
EmpiresPerf::TickSnapshotTracker g_snapshotTracker;
EmpiresPerf::FrameHeavyBudget g_heavyBudget;

bool ActiveVehicleClipSnapshot(edict_t* edict)
{
	if (edict == nullptr || edict->IsFree() || edict->GetClassName() == nullptr)
		return false;
	const char* cls = edict->GetClassName();
	if (!EmpiresVehicleGateWall::IsVehicleClipClassName(cls))
		return false;
	ICollideable* col = edict->GetCollideable();
	if (col == nullptr)
		return false;
	const bool solidNotNone = col->GetSolid() != SOLID_NONE;
	const bool hasNotSolid = (col->GetSolidFlags() & FSOLID_NOT_SOLID) != 0;
	bool disabledKnown = false;
	bool disabledVal = false;
	const char* filterName = nullptr;
	if (std::strcmp(cls, "func_clip_vphysics") == 0)
	{
		disabledKnown = EmpiresPropCache::ReadEntityBool(edict, "m_bDisabled", disabledVal);
		CBaseEntity* base = GetBaseEntitySafe(edict);
		if (base != nullptr)
		{
			const unsigned filterOff = LookupDataMapOffset(base, "m_iFilterName");
			if (filterOff != 0)
			{
				filterName = *reinterpret_cast<const char* const*>(
					reinterpret_cast<const char*>(base) + filterOff);
			}
		}
	}
	if (!EmpiresVehicleGateWall::IsActiveVehicleClipEntity(
			cls, solidNotNone, hasNotSolid, disabledKnown, disabledVal, filterName))
		return false;
	Vector mins(0, 0, 0), maxs(0, 0, 0);
	col->WorldSpaceSurroundingBounds(&mins, &maxs);
	return maxs.x > mins.x && maxs.y > mins.y && maxs.z > mins.z;
}

void RefreshWorldSnapshot(const int currentTick)
{
	EmpiresCpuProfile::Scope cpuScope(EmpiresCpuProfile::Subsystem::EntScan);
	const bool slowRefresh = g_snapshotTracker.NeedsSlowRefresh(currentTick);

	g_snapshot.tickCount = currentTick;
	g_snapshot.buildings.clear();
	g_snapshot.walls.clear();
	g_snapshot.sensors.clear();
	g_snapshot.resources.clear();
	g_snapshot.capPoints.clear();
	g_snapshot.vehicles.clear();
	g_snapshot.crates.clear();
	g_snapshot.physboxes.clear();
	g_snapshot.movableGates.clear();
	g_snapshot.players.clear();
	if (slowRefresh)
	{
		g_snapshot.propDynamics.clear();
		g_snapshot.vehicleClips.clear();
	}

	if (engine == nullptr || gpGlobals == nullptr)
	{
		g_snapshotTracker.MarkRefreshed(currentTick, slowRefresh);
		return;
	}

	// 1. Players (1..maxClients)
	if (playerinfomanager != nullptr)
	{
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e == nullptr || e->IsFree())
				continue;
			IPlayerInfo* info = playerinfomanager->GetPlayerInfo(e);
			if (info == nullptr || !info->IsConnected())
				continue;

			EmpiresSnapshotPlayer p;
			p.clientIndex = i;
			p.userId = engine->GetPlayerUserId(e);
			p.edict = e;
			p.connected = true;
			p.fake = info->IsFakeClient();
			p.observer = info->IsObserver();
			p.team = info->GetTeamIndex();
			p.health = info->GetHealth();
			p.alive = !p.observer && !info->IsDead() && p.health > 0;
			p.inVehicle = info->IsInAVehicle();

			const Vector absOrg = info->GetAbsOrigin();
			const Vector entOrg = CBotGlobals::entityOrigin(e);
			p.origin = absOrg.IsValid() ? absOrg : entOrg;
			const Vector vel = CBotGlobals::getVelocity(e);
			p.velocity = vel.IsValid() ? vel : vec3_origin;

			bool classDesired = false, classDesiredKnown = false;
			const char* classProp = nullptr;
			EmpiresPropCache::ReadPlayerClass(e, p.classId, classDesired, classDesiredKnown, classProp);
			EmpiresPropCache::ReadEntityInt(e, "m_iSquad", p.squad);
			EmpiresPropCache::ReadEntityInt(e, "m_iSquadPosition", p.squadPosition);
			p.squadLeaderKnown = EmpiresPropCache::ReadEntityBool(e, "m_bSquadLeader", p.squadLeader);
			p.commandTypeKnown = EmpiresPropCache::ReadEntityInt(e, "m_iCommandType", p.commandType);
			p.commandLocationKnown = EmpiresPropCache::ReadEntityVector(e, "m_vCommandLocation", p.commandLocation);
			g_snapshot.players.push_back(p);
		}
	}

	// 2. World Entities (maxClients+1..maxEntities) in ONE pass
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree())
			continue;
		const char* cls = e->GetClassName();
		if (cls == nullptr)
			continue;
		const EmpiresPerf::SnapshotCategory cat = EmpiresPerf::ClassifyEntityClass(cls);
		if (cat == EmpiresPerf::SnapshotCategory::None)
			continue;

		const int serial = static_cast<int>(e->m_NetworkSerialNumber);
		ICollideable* col = e->GetCollideable();
		IServerEntity* se = e->GetIServerEntity();

		switch (cat)
		{
		case EmpiresPerf::SnapshotCategory::Building:
		{
			EmpiresSnapshotBuilding b;
			b.entIndex = i;
			b.serial = serial;
			b.edict = e;
			b.handle = se;
			b.className = cls;
			b.origin = CBotGlobals::entityOrigin(e);
			int bTeam = CClassInterface::getTeam(e);
			if (bTeam != EMP_TEAM_NF && bTeam != EMP_TEAM_BE)
			{
				if (!EmpiresPropCache::ReadEntityInt(e, "m_iTeamNum", bTeam))
					bTeam = -1;
			}
			if (bTeam != EMP_TEAM_NF && bTeam != EMP_TEAM_BE)
			{
				if (std::strncmp(cls, "emp_building_nf_", 16) == 0)
					bTeam = EMP_TEAM_NF;
				else if (std::strncmp(cls, "emp_building_imp_", 17) == 0)
					bTeam = EMP_TEAM_BE;
			}
			b.team = bTeam;
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iHealth", b.health))
				b.health = -1;
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iMaxHealth", b.maxHealth))
				b.maxHealth = -1;
			bool built = false;
			if (!EmpiresPropCache::ReadEntityBool(e, "m_bFullyBuilt", built))
				built = b.maxHealth <= 0 || b.health >= b.maxHealth;
			b.fullyBuilt = built || (b.maxHealth > 0 && b.health >= b.maxHealth);
			if (col != nullptr)
			{
				b.solid = col->GetSolid() != SOLID_NONE;
				b.solidFlags = col->GetSolidFlags();
				col->WorldSpaceSurroundingBounds(&b.worldMins, &b.worldMaxs);
			}
			b.isRefinery = std::strstr(cls, "refinery") != nullptr;
			b.isBarracks = std::strstr(cls, "barracks") != nullptr;
			b.isTurret = std::strstr(cls, "turret") != nullptr;
			b.isMlTurret = b.isTurret && std::strstr(cls, "mlturret") != nullptr;
			b.isVehicleFactory = std::strstr(cls, "vehiclefactory") != nullptr;
			b.isRepairPad = std::strstr(cls, "repairstation") != nullptr;
			b.isRadar = std::strstr(cls, "radar") != nullptr;
			b.isArmory = std::strstr(cls, "armory") != nullptr;
			g_snapshot.buildings.push_back(b);
			break;
		}
		case EmpiresPerf::SnapshotCategory::EngineerWall:
		case EmpiresPerf::SnapshotCategory::MapWall:
		{
			EmpiresSnapshotWall w;
			w.entIndex = i;
			w.serial = serial;
			w.edict = e;
			w.handle = se;
			w.className = cls;
			w.origin = CBotGlobals::entityOrigin(e);
			w.isMapWall = (cat == EmpiresPerf::SnapshotCategory::MapWall);
			w.isMapBrush = w.isMapWall && std::strcmp(cls, "emp_eng_map_brush") == 0;
			w.isBuiltMapWall = w.isMapWall && RCBotNavMesh::IsBuiltEmpiresMapObject(e);
			int wTeam = CClassInterface::getTeam(e);
			if (wTeam != EMP_TEAM_NF && wTeam != EMP_TEAM_BE)
				EmpiresPropCache::ReadEntityInt(e, "m_iTeamNum", wTeam);
			w.team = wTeam;
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iHealth", w.health))
				w.health = 0;
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iMaxHealth", w.maxHealth))
				w.maxHealth = 0;
			if (w.isMapWall)
			{
				bool builtProp = false;
				if (EmpiresPropCache::ReadEntityBool(e, "m_bFullyBuilt", builtProp))
					w.fullyBuilt = builtProp || w.isBuiltMapWall;
				else
					w.fullyBuilt = w.isBuiltMapWall;
				CBaseEntity* mapBase = GetBaseEntitySafe(e);
				if (mapBase != nullptr)
				{
					const unsigned fxOff = LookupDataMapOffset(mapBase, "m_fEffects");
					if (fxOff != 0)
					{
						const int fx = *reinterpret_cast<const int*>(
							reinterpret_cast<const char*>(mapBase) + fxOff);
						w.noDraw = (fx & 0x20) != 0; // EF_NODRAW
					}
					const unsigned nameOff = LookupDataMapOffset(mapBase, "m_iName");
					if (nameOff != 0)
					{
						const char* tn = *reinterpret_cast<const char* const*>(
							reinterpret_cast<const char*>(mapBase) + nameOff);
						if (tn != nullptr && tn[0] != '\0')
							snprintf(w.targetName, sizeof(w.targetName), "%s", tn);
					}
				}
			}
			if (col != nullptr)
			{
				w.solid = col->GetSolid() != SOLID_NONE && (col->GetSolidFlags() & FSOLID_NOT_SOLID) == 0;
				w.solidFlags = col->GetSolidFlags();
				col->WorldSpaceSurroundingBounds(&w.worldMins, &w.worldMaxs);
				if (w.isMapWall)
					w.origin = (w.worldMins + w.worldMaxs) * 0.5f;
				const Vector colOrg = col->GetCollisionOrigin();
				w.height = (std::max)(w.worldMaxs.z - w.worldMins.z, w.worldMaxs.z - colOrg.z);
				if (!w.isMapWall)
				{
					const float measured = RCBotNavMesh::EngineerWallHeight(e);
					if (measured >= 0.0f)
						w.height = measured;
				}
			}
			g_snapshot.walls.push_back(w);
			break;
		}
		case EmpiresPerf::SnapshotCategory::Sensor:
		{
			EmpiresSnapshotSensor s;
			s.entIndex = i;
			s.serial = serial;
			s.edict = e;
			s.className = cls;
			s.origin = CBotGlobals::entityOrigin(e);
			s.isRadar = std::strcmp(cls, "emp_eng_radar") == 0;
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iTeamNum", s.team))
				s.team = CClassInterface::getTeam(e);
			if (!EmpiresPropCache::ReadEntityInt(e, "m_iHealth", s.health))
				s.health = 0;
			g_snapshot.sensors.push_back(s);
			break;
		}
		case EmpiresPerf::SnapshotCategory::ResourcePoint:
		{
			EmpiresSnapshotPoint pt;
			pt.entIndex = i;
			pt.serial = serial;
			pt.edict = e;
			pt.className = cls;
			pt.origin = CBotGlobals::entityOrigin(e);
			g_snapshot.resources.push_back(pt);
			break;
		}
		case EmpiresPerf::SnapshotCategory::CapPoint:
		{
			EmpiresSnapshotPoint pt;
			pt.entIndex = i;
			pt.serial = serial;
			pt.edict = e;
			pt.className = cls;
			pt.origin = CBotGlobals::entityOrigin(e);
			if (col != nullptr && col->GetCollisionModelIndex() >= 0)
			{
				Vector cmins, cmaxs;
				col->WorldSpaceSurroundingBounds(&cmins, &cmaxs);
				if (cmins.IsValid() && cmaxs.IsValid() &&
					cmaxs.x >= cmins.x && cmaxs.y >= cmins.y && cmaxs.z >= cmins.z)
					pt.origin = (cmins + cmaxs) * 0.5f;
			}
			pt.team = CClassInterface::getTeam(e);
			g_snapshot.capPoints.push_back(pt);
			break;
		}
		case EmpiresPerf::SnapshotCategory::Vehicle:
		case EmpiresPerf::SnapshotCategory::CommanderVehicle:
		{
			EmpiresSnapshotVehicle v;
			v.entIndex = i;
			v.serial = serial;
			v.edict = e;
			v.handle = se;
			v.className = cls;
			v.origin = CBotGlobals::entityOrigin(e);
			const bool cvClass = (cat == EmpiresPerf::SnapshotCategory::CommanderVehicle);
			if (cvClass)
				v.team = std::strcmp(cls, "emp_nf_commander") == 0 ? EMP_TEAM_NF : EMP_TEAM_BE;
			else if (!EmpiresPropCache::ReadEntityInt(e, "m_iTeamNum", v.team))
				v.team = CClassInterface::getTeam(e);
			EmpiresPropCache::ReadEntityInt(e, "m_iChassis", v.chassis);
			v.isCV = cvClass || (v.chassis >= 14 && v.chassis <= 16);
			EmpiresPropCache::ReadEntityInt(e, "m_iHealth", v.health);
			EmpiresPropCache::ReadEntityInt(e, "m_iMaxHealth", v.maxHealth);
			EmpiresPropCache::ReadEntityInt(e, "m_iCarcassHealth", v.carcassHealth);
			v.isWreck = EmpiresVehicleIsWreck(e);
			// Same test as everywhere else. m_iCarcassHealth says nothing here: a driven tank already has
			// 200 (as_escort 20261204-163417, vehicle 572), so engineers "cleared" living tanks in a loop.
			v.alive = EmpiresVehicleAlive(nullptr, e);
			EmpiresPropCache::ReadEntityHandle(e, "m_hPassengers", 0, v.driverClient);
			v.hasLivingOccupant = false;
			const int totalSeats = v.isCV ? 1 : EmpiresHumanFeel::ChassisTotalSeats(v.chassis);
			const int seatScan = totalSeats > 0 ? totalSeats : 8;
			for (int seat = 0; seat < seatScan && seat < 8; ++seat)
			{
				int occ = -1;
				if (!EmpiresPropCache::ReadEntityHandle(e, "m_hPassengers", seat, occ) ||
					occ <= 0 || occ > gpGlobals->maxClients)
					continue;
				edict_t* pe = engine->PEntityOfEntIndex(occ);
				if (pe != nullptr && !pe->IsFree() && CBotGlobals::entityIsAlive(pe) &&
					!EmpiresPlayerLifeStateDead(pe))
				{
					v.hasLivingOccupant = true;
					break;
				}
			}
			if (col != nullptr)
			{
				v.solid = col->GetSolid() != SOLID_NONE;
				v.solidFlags = col->GetSolidFlags();
				col->WorldSpaceSurroundingBounds(&v.worldMins, &v.worldMaxs);
			}
			g_snapshot.vehicles.push_back(v);
			break;
		}
		case EmpiresPerf::SnapshotCategory::Crate:
		{
			EmpiresSnapshotPoint pt;
			pt.entIndex = i;
			pt.serial = serial;
			pt.edict = e;
			pt.className = cls;
			pt.team = CClassInterface::getTeam(e);
			pt.origin = CBotGlobals::entityOrigin(e);
			g_snapshot.crates.push_back(pt);
			break;
		}
		case EmpiresPerf::SnapshotCategory::VehiclePhysbox:
		{
			if (col != nullptr && se != nullptr && col->GetSolid() != SOLID_NONE &&
				(col->GetSolidFlags() & FSOLID_NOT_SOLID) == 0)
			{
				EmpiresSnapshotBox box;
				box.entIndex = i;
				box.serial = serial;
				box.edict = e;
				box.handle = se;
				box.className = cls;
				box.solidFlags = col->GetSolidFlags();
				box.origin = col->GetCollisionOrigin();
				col->WorldSpaceSurroundingBounds(&box.worldMins, &box.worldMaxs);
				g_snapshot.physboxes.push_back(box);
			}
			break;
		}
		case EmpiresPerf::SnapshotCategory::PropDynamic:
		{
			if (slowRefresh && col != nullptr && se != nullptr && col->GetSolid() != SOLID_NONE &&
				(col->GetSolidFlags() & FSOLID_NOT_SOLID) == 0)
			{
				EmpiresSnapshotBox box;
				box.entIndex = i;
				box.serial = serial;
				box.edict = e;
				box.handle = se;
				box.className = cls;
				box.solidFlags = col->GetSolidFlags();
				box.origin = col->GetCollisionOrigin();
				col->WorldSpaceSurroundingBounds(&box.worldMins, &box.worldMaxs);
				g_snapshot.propDynamics.push_back(box);
			}
			break;
		}
		case EmpiresPerf::SnapshotCategory::VehicleClip:
		{
			if (slowRefresh && ActiveVehicleClipSnapshot(e) && se != nullptr && col != nullptr)
			{
				EmpiresSnapshotBox box;
				box.entIndex = i;
				box.serial = serial;
				box.edict = e;
				box.handle = se;
				box.className = cls;
				box.solidFlags = col->GetSolidFlags();
				box.origin = col->GetCollisionOrigin();
				col->WorldSpaceSurroundingBounds(&box.worldMins, &box.worldMaxs);
				g_snapshot.vehicleClips.push_back(box);
			}
			break;
		}
		case EmpiresPerf::SnapshotCategory::MovableGate:
		{
			if (se == nullptr || col == nullptr || col->GetSolid() == SOLID_NONE ||
				(col->GetSolidFlags() & FSOLID_NOT_SOLID) != 0)
				break;
			bool accept = true;
			if (std::strcmp(cls, "func_brush") == 0)
			{
				accept = false;
				CBaseEntity* gateBase = GetBaseEntitySafe(e);
				if (gateBase != nullptr)
				{
					const unsigned nameOff = LookupDataMapOffset(gateBase, "m_iName");
					if (nameOff != 0)
					{
						const char* tn = *reinterpret_cast<const char* const*>(
							reinterpret_cast<const char*>(gateBase) + nameOff);
						accept = EmpiresPerf::IsLockGateBrushName(tn);
					}
				}
			}
			if (accept)
			{
				EmpiresSnapshotBox box;
				box.entIndex = i;
				box.serial = serial;
				box.edict = e;
				box.handle = se;
				box.className = cls;
				box.solidFlags = col->GetSolidFlags();
				box.origin = col->GetCollisionOrigin();
				col->WorldSpaceSurroundingBounds(&box.worldMins, &box.worldMaxs);
				g_snapshot.movableGates.push_back(box);
			}
			break;
		}
		default:
			break;
		}
	}

	g_snapshotTracker.MarkRefreshed(currentTick, slowRefresh);
}
} // namespace

namespace EmpiresPropCache
{
bool ReadEntityInt(const edict_t* edict, const char* propName, int& outValue)
{
	outValue = 0;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr)
		return false;

	if (pClass != nullptr)
	{
		const CachedSendProp& sp = LookupSendProp(pClass, propName);
		if (sp.found && sp.type == DPT_Int && sp.numElements == 1)
		{
			if (std::strcmp(propName, "m_lifeState") == 0)
				outValue = static_cast<int>(*reinterpret_cast<const unsigned char*>(reinterpret_cast<const char*>(entity) + sp.offset));
			else
				outValue = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + sp.offset);
			return true;
		}
	}

	const unsigned dmOffset = LookupDataMapOffset(entity, propName);
	if (dmOffset == 0)
		return false;
	outValue = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + dmOffset);
	return true;
}

bool ReadEntityBool(const edict_t* edict, const char* propName, bool& outValue)
{
	outValue = false;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr)
		return false;

	if (pClass != nullptr)
	{
		const CachedSendProp& sp = LookupSendProp(pClass, propName);
		if (sp.found && sp.type == DPT_Int && sp.numElements == 1)
		{
			outValue = (*reinterpret_cast<const unsigned char*>(reinterpret_cast<const char*>(entity) + sp.offset)) != 0;
			return true;
		}
	}

	const unsigned dmOffset = LookupDataMapOffset(entity, propName);
	if (dmOffset == 0)
		return false;
	outValue = (*reinterpret_cast<const unsigned char*>(reinterpret_cast<const char*>(entity) + dmOffset)) != 0;
	return true;
}

bool ReadEntityFloat(const edict_t* edict, const char* propName, float& outValue)
{
	outValue = 0.0f;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr)
		return false;

	if (pClass != nullptr)
	{
		const CachedSendProp& sp = LookupSendProp(pClass, propName);
		if (sp.found && sp.type == DPT_Float && sp.numElements == 1)
		{
			outValue = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(entity) + sp.offset);
			return true;
		}
	}

	const unsigned dmOffset = LookupDataMapOffset(entity, propName);
	if (dmOffset == 0)
		return false;
	outValue = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(entity) + dmOffset);
	return true;
}

bool ReadEntityVector(const edict_t* edict, const char* propName, Vector& outValue)
{
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr || pClass == nullptr)
		return false;

	const CachedSendProp& sp = LookupSendProp(pClass, propName);
	if (!sp.found)
		return false;
	const float* comps = reinterpret_cast<const float*>(reinterpret_cast<const char*>(entity) + sp.offset);
	outValue = Vector(comps[0], comps[1], comps[2]);
	return outValue.IsValid();
}

bool WriteEntityInt(const edict_t* edict, const char* propName, const int value)
{
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr)
		return false;

	if (pClass != nullptr)
	{
		const CachedSendProp& sp = LookupSendProp(pClass, propName);
		if (sp.found && sp.type == DPT_Int && sp.numElements == 1)
		{
			*reinterpret_cast<int*>(reinterpret_cast<char*>(entity) + sp.offset) = value;
			return true;
		}
	}

	const unsigned dmOffset = LookupDataMapOffset(entity, propName);
	if (dmOffset == 0)
		return false;
	*reinterpret_cast<int*>(reinterpret_cast<char*>(entity) + dmOffset) = value;
	return true;
}

bool ReadEntityHandle(const edict_t* edict, const char* propName, const int element, int& outEntityIndex)
{
	outEntityIndex = -1;
	if (servergamedll == nullptr || propName == nullptr || element < 0)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr || pClass == nullptr)
		return false;

	const CachedSendProp& sp = LookupSendProp(pClass, propName);
	if (!sp.found)
		return false;

	if (sp.type == DPT_Int && sp.numElements == 1)
	{
		if (element != 0)
			return false;
		const CBaseHandle* h = reinterpret_cast<const CBaseHandle*>(
			reinterpret_cast<const char*>(entity) + sp.offset);
		outEntityIndex = CheckedHandleIndexCached(h);
		return true;
	}

	if (sp.type == DPT_DataTable && sp.dataTable != nullptr)
	{
		if (element >= sp.dataTable->GetNumProps())
			return false;
		SendProp* child = sp.dataTable->GetProp(element);
		char expected[16];
		snprintf(expected, sizeof(expected), "%03d", element);
		if (child == nullptr || child->GetName() == nullptr || std::strcmp(child->GetName(), expected) != 0 ||
			child->GetType() != DPT_Int || child->GetOffset() < 0)
			return false;
		const CBaseHandle* h = reinterpret_cast<const CBaseHandle*>(
			reinterpret_cast<const char*>(entity) + sp.offset + static_cast<unsigned>(child->GetOffset()));
		outEntityIndex = CheckedHandleIndexCached(h);
		return true;
	}

	if (sp.type != DPT_Array || sp.arrayProp == nullptr ||
		sp.arrayProp->GetType() != DPT_Int || element >= sp.numElements)
		return false;

	const unsigned elemOffset = sp.offset + static_cast<unsigned>(sp.elementStride * element);
	const CBaseHandle* h = reinterpret_cast<const CBaseHandle*>(
		reinterpret_cast<const char*>(entity) + elemOffset);
	outEntityIndex = CheckedHandleIndexCached(h);
	return true;
}

bool ReadPlayerInt(const edict_t* edict, const char* propName, int& outValue)
{
	outValue = -1;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	CBaseEntity* entity = GetBaseEntitySafe(edict);
	if (entity == nullptr)
		return false;
	const ServerClass* playerClass = GetEmpPlayerClass();
	if (playerClass == nullptr)
		return false;
	const CachedSendProp& sp = LookupSendProp(playerClass, propName);
	if (!sp.found || sp.type != DPT_Int || sp.numElements != 1)
		return false;
	if (std::strcmp(propName, "m_lifeState") == 0)
		outValue = static_cast<int>(*reinterpret_cast<const unsigned char*>(reinterpret_cast<const char*>(entity) + sp.offset));
	else
		outValue = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + sp.offset);
	return true;
}

bool ReadPlayerFloat(const edict_t* edict, const char* propName, float& outValue)
{
	outValue = 0.0f;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	CBaseEntity* entity = GetBaseEntitySafe(edict);
	if (entity == nullptr)
		return false;
	const ServerClass* playerClass = GetEmpPlayerClass();
	if (playerClass == nullptr)
		return false;
	const CachedSendProp& sp = LookupSendProp(playerClass, propName);
	if (!sp.found || sp.type != DPT_Float || sp.numElements != 1)
		return false;
	outValue = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(entity) + sp.offset);
	return true;
}

bool ReadPlayerBool(const edict_t* edict, const char* propName, bool& outValue)
{
	outValue = false;
	if (servergamedll == nullptr || propName == nullptr)
		return false;
	CBaseEntity* entity = GetBaseEntitySafe(edict);
	if (entity == nullptr)
		return false;
	const ServerClass* playerClass = GetEmpPlayerClass();
	if (playerClass == nullptr)
		return false;
	const CachedSendProp& sp = LookupSendProp(playerClass, propName);
	if (!sp.found || sp.type != DPT_Int || sp.numElements != 1)
		return false;
	outValue = (*reinterpret_cast<const unsigned char*>(reinterpret_cast<const char*>(entity) + sp.offset)) != 0;
	return true;
}

bool ReadPlayerClass(const edict_t* edict, int& outClassId, bool& outDesired, bool& outDesiredKnown,
	const char*& outPropName)
{
	outClassId = -1;
	outDesired = false;
	outDesiredKnown = false;
	outPropName = nullptr;
	if (servergamedll == nullptr)
		return false;
	CBaseEntity* entity = GetBaseEntitySafe(edict);
	if (entity == nullptr)
		return false;
	const ServerClass* playerClass = GetEmpPlayerClass();
	if (playerClass == nullptr)
		return false;

	bool readable = false;
	constexpr const char* kCandidates[] = { "m_iEmpClass", "m_iClass" };
	for (const char* cand : kCandidates)
	{
		const CachedSendProp& sp = LookupSendProp(playerClass, cand);
		if (!sp.found || sp.type != DPT_Int || sp.numElements != 1)
			continue;
		outClassId = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + sp.offset);
		outPropName = cand;
		readable = true;
		break;
	}

	const CachedSendProp& dp = LookupSendProp(playerClass, "m_bEmpClassDesired");
	if (dp.found && dp.type == DPT_Int && dp.numElements == 1)
	{
		outDesired = *reinterpret_cast<const bool*>(reinterpret_cast<const char*>(entity) + dp.offset);
		outDesiredKnown = true;
	}
	return readable;
}

int ReadCommandTargetIndex(const edict_t* edict)
{
	if (servergamedll == nullptr)
		return -1;
	CBaseEntity* entity = GetBaseEntitySafe(edict);
	if (entity == nullptr)
		return -1;
	const ServerClass* playerClass = GetEmpPlayerClass();
	if (playerClass == nullptr)
		return -1;
	const CachedSendProp& sp = LookupSendProp(playerClass, "m_iCommandType");
	if (!sp.found || sp.type != DPT_Int || sp.numElements != 1)
		return -1;
	const int* typePtr = reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + sp.offset);
	return typePtr[4];
}

bool ReadCommandTargetElement0(const edict_t* edict, int& outValue)
{
	outValue = -1;
	if (servergamedll == nullptr)
		return false;
	const ServerClass* pClass = nullptr;
	CBaseEntity* entity = GetBaseEntitySafe(edict, &pClass);
	if (entity == nullptr || pClass == nullptr)
		return false;
	const CachedSendProp& typeSp = LookupSendProp(pClass, "m_iCommandType");
	const CachedSendProp& locSp = LookupSendProp(pClass, "m_vCommandLocation");
	if (!typeSp.found || !locSp.found || typeSp.offset == 0 || locSp.offset != typeSp.offset + 4)
		return false;
	outValue = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(entity) + typeSp.offset + 0x10);
	return true;
}

void Reset()
{
	g_sendPropCache.clear();
	g_dataMapCache.clear();
	g_empPlayerClass = nullptr;
	g_empPlayerClassLookedUp = false;
}
} // namespace EmpiresPropCache

const EmpiresWorldSnapshot& GetEmpiresWorldSnapshot()
{
	const int tick = gpGlobals != nullptr ? gpGlobals->tickcount : 0;
	if (g_snapshotTracker.NeedsRefresh(tick))
		RefreshWorldSnapshot(tick);
	return g_snapshot;
}

void EmpiresWorldSnapshotLevelReset()
{
	g_snapshotTracker.Reset();
	g_snapshot.tickCount = -1;
	g_snapshot.buildings.clear();
	g_snapshot.walls.clear();
	g_snapshot.sensors.clear();
	g_snapshot.resources.clear();
	g_snapshot.capPoints.clear();
	g_snapshot.vehicles.clear();
	g_snapshot.crates.clear();
	g_snapshot.physboxes.clear();
	g_snapshot.propDynamics.clear();
	g_snapshot.vehicleClips.clear();
	g_snapshot.movableGates.clear();
	g_snapshot.players.clear();
	g_heavyBudget.Reset();
}

void EmpiresHeavyBudgetBeginTick()
{
	const int tick = gpGlobals != nullptr ? gpGlobals->tickcount : 0;
	const long long budgetUs = static_cast<long long>((std::max)(0, rcbot_empires_frame_heavy_budget_us.GetInt()));
	g_heavyBudget.BeginTick(tick, budgetUs);
}

bool EmpiresHeavyBudgetCanStart(const bool urgent, const float straightDist)
{
	return g_heavyBudget.CanStart(urgent, straightDist);
}

void EmpiresHeavyBudgetConsume(const long long us)
{
	g_heavyBudget.Consume(us);
}
