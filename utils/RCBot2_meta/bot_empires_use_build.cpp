// Non-engineers build and repair own buildings with +use, as a player does with E (user 28.11.: when the
// engineers are busy or dead, the other soldiers build). CEmpBuilding::Use 0x61df70: same team, class is not
// engineer, one use per 60 / emp_sv_player_erepair_speed seconds (150 per minute -> 0.4 s), see
// reverse-engineering/notes/buildings.md. Coast 11v11 20261128-164103: BE squad A held its own refinery 475
// unbuilt while the only builder walked 10,988 units from the base.
#include "bot_empires.h"
#include "bot_empires_commander_economy.h"
#include "bot_empires_internal.h"
#include "bot_empires_binary.h"
#include "bot_empires_lawliet.h"
#include "bot_globals.h"
#include "bot_cvars.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "in_buttons.h"
#include "bot_buttons.h"
#include "iplayerinfo.h"
#include <cmath>
#include <cstring>

int EmpiresVehiclePlayerVehicle(const CBotEmpires* bot, const edict_t* player); // bot_empires_vehicle.cpp
extern IServerGameEnts* servergameents;
extern IEngineTrace* enginetrace;

namespace
{
constexpr float kUseBuildSearch = 1000.0f;      // building centre this close (2D) to the bot
constexpr float kUseBuildEngineerNear = 450.0f; // an own engineer this close builds it, soldiers go on
constexpr int kUseBuildMaxHelpers = 3;
constexpr float kUseReach = 76.0f;              // eye to surface; the player use radius is 80
constexpr float kUseBuildApproachWindow = 10.0f;
constexpr float kUseBuildNoProgress = 8.0f;
constexpr float kUseBuildTimeout = 180.0f;
constexpr float kUseBuildSkip = 30.0f;

class CUseBuildTraceFilter : public CTraceFilter
{
public:
	explicit CUseBuildTraceFilter(const IHandleEntity* skip) : m_skip(skip) {}
	bool ShouldHitEntity(IHandleEntity* entity, int) override
	{
		if (entity == m_skip)
			return false;
		// FindUseEntity (server_srv.so 0x334a70) only activates useable entities; emp_resource_point sits inside
		// a refinery and emp_building_vehicle_physbox is the building's own vehicle proxy, neither blocks +use
		// (canyon 20261128-211331: 4x emp_resource_point, 3x emp_building_vehicle_physbox falsely strafed off).
		if (entity != nullptr)
		{
			IServerUnknown* unknown = static_cast<IServerUnknown*>(entity);
			IServerNetworkable* net = unknown != nullptr ? unknown->GetNetworkable() : nullptr;
			edict_t* e = net != nullptr ? net->GetEdict() : nullptr;
			const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
			if (cls != nullptr &&
				(std::strcmp(cls, "emp_resource_point") == 0 ||
				 std::strcmp(cls, "emp_building_vehicle_physbox") == 0))
				return false;
		}
		return true;
	}
private:
	const IHandleEntity* m_skip;
};

// The game's use trace hits players too: a teammate on the same stand spot took every press
// (4 radar repeats 20261128-1716: 3 stopped at 50/200 with both riflemen on one spot, last use never set).
// Returns the edict of the first thing on the eye-to-aim line, nullptr for the building itself or nothing.
edict_t* UseLineBlocker(edict_t* self, edict_t* building, const Vector& eye, const Vector& aim)
{
	if (enginetrace == nullptr || self == nullptr || self->GetUnknown() == nullptr || building->GetUnknown() == nullptr)
		return nullptr;
	Ray_t ray;
	ray.Init(eye, aim);
	CUseBuildTraceFilter filter(self->GetUnknown());
	trace_t hit;
	enginetrace->TraceRay(ray, MASK_SOLID, &filter, &hit);
	if (hit.fraction >= 1.0f || hit.m_pEnt == nullptr || hit.m_pEnt == building->GetUnknown()->GetBaseEntity() ||
		servergameents == nullptr)
		return nullptr;
	return servergameents->BaseEntityToEdict(hit.m_pEnt);
}

// Commander buildings and turrets; not the engineer's own deployables (walls, cameras, small radar).
bool UseBuildClass(const char* cls)
{
	if (cls == nullptr || std::strncmp(cls, "emp_building_", 13) != 0)
		return false;
	return std::strstr(cls, "_wall") == nullptr && std::strstr(cls, "eng_camera") == nullptr &&
		std::strstr(cls, "eng_radar") == nullptr && std::strstr(cls, "vehicle_physbox") == nullptr;
}
} // namespace

void CBotEmpires::endEmpiresUseBuild(const char* reason, float skipFor)
{
	if (m_useBuild.target == 0)
		return;
	const float now = gpGlobals != nullptr ? gpGlobals->curtime : 0.0f;
	if (m_pButtons != nullptr)
		m_pButtons->letGo(IN_USE);
	if (m_iLookTask == LOOK_VECTOR)
		setLookAtTask(LOOK_NONE);
	if (engine != nullptr && m_pEdict != nullptr)
		RCBOT_DIAG("[RCBOT2] use-build end userid=%d building=%d reason=%s hp=%d->%d secs=%.1f\n",
			engine->GetPlayerUserId(m_pEdict), m_useBuild.target, reason, m_useBuild.startHealth, m_useBuild.lastHealth,
			now - m_useBuild.started);
	if (skipFor > 0.0f)
	{
		m_useBuild.skip = m_useBuild.target;
		m_useBuild.skipUntil = now + skipFor;
	}
	m_useBuild.target = 0;
	m_useBuild.inReach = false;
	m_useBuild.navIssued = false;
	m_useBuild.nextSearch = now + 2.0f;
}

bool CBotEmpires::handleEmpiresUseBuild()
{
	if (gpGlobals == nullptr || engine == nullptr || playerinfomanager == nullptr || m_pPlayerInfo == nullptr ||
		m_pSchedules == nullptr || m_pEdict == nullptr)
		return false;
	const float now = gpGlobals->curtime;
	const int team = getTeam();
	const int userId = engine->GetPlayerUserId(m_pEdict);
	const int client = engine->IndexOfEdict(m_pEdict);
	const bool enemy = hasSomeConditions(CONDITION_SEE_CUR_ENEMY) && m_pEnemy.get() != nullptr;
	const char* busy = !rcbot_empires_use_build.GetBool() ? "off" :
		m_pPlayerInfo->IsDead() || isEmpiresEngineerClass() || EmpiresIsEngibot(m_pEdict) ? "class" :
		empiresVehicleOwnsBot() || m_pPlayerInfo->IsInAVehicle() || EmpiresVehiclePlayerVehicle(this, m_pEdict) >= 0 ? "vehicle" :
		enemy ? "enemy" :
		m_revive.target != 0 || m_buildingAttack.mode != 0 ? "action" :
		commanderDutyBlocksSideTasks() || EmpiresLawlietBlocksSideTasks(team, client) ? "duty" : nullptr;
	if (busy != nullptr)
	{
		if (m_useBuild.target != 0)
			endEmpiresUseBuild(busy, 0.0f);
		return false;
	}

	edict_t* building = m_useBuild.target > 0 ? engine->PEntityOfEntIndex(m_useBuild.target) : nullptr;
	if (m_useBuild.target == 0)
	{
		if (now < m_useBuild.nextSearch)
			return false;
		m_useBuild.nextSearch = now + 1.5f;
		const Vector origin = getOrigin();
		// Own engineers (bots and humans) and the bots already on a building.
		std::vector<Vector> engineers;
		int helpers[2048] = {};
		for (int i = 1; i <= gpGlobals->maxClients && i <= MAX_PLAYERS; ++i)
		{
			edict_t* player = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = player != nullptr && !player->IsFree() ? playerinfomanager->GetPlayerInfo(player) : nullptr;
			if (info == nullptr || !info->IsConnected() || info->IsDead() || info->GetTeamIndex() != team || player == m_pEdict)
				continue;
			CBot* bot = CBots::getBotPointer(player);
			CBotEmpires* emp = bot != nullptr ? static_cast<CBotEmpires*>(bot) : nullptr;
			if (emp != nullptr && emp->m_useBuild.target > 0 && emp->m_useBuild.target < 2048)
				++helpers[emp->m_useBuild.target];
			int classId = -1;
			bool desired = false, desiredKnown = false;
			const char* classProperty = nullptr;
			if (!info->IsInAVehicle() && readEmpiresClass(player, classId, desired, desiredKnown, classProperty) &&
				classId == EMP_CLASS_ENGINEER)
				engineers.push_back(CBotGlobals::entityOrigin(player));
		}
		float bestDist = kUseBuildSearch;
		for (int index = gpGlobals->maxClients + 1; index < gpGlobals->maxEntities && index < 2048; ++index)
		{
			edict_t* e = engine->PEntityOfEntIndex(index);
			if (e == nullptr || e->IsFree() || e->GetUnknown() == nullptr || !UseBuildClass(e->GetClassName()))
				continue;
			int buildingTeam = -1, health = 0, maxHealth = 0;
			bool built = true;
			if (!readEmpiresEntityIntProperty(e, "m_iTeamNum", buildingTeam) || buildingTeam != team ||
				!readEmpiresEntityIntProperty(e, "m_iHealth", health) || health <= 0 ||
				!readEmpiresEntityBoolProperty(e, "m_bFullyBuilt", built) || built)
				continue;
			if (readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth) && maxHealth > 0 && health >= maxHealth)
				continue;
			if (index == m_useBuild.skip && now < m_useBuild.skipUntil)
				continue;
			if (helpers[index] >= kUseBuildMaxHelpers)
				continue;
			const Vector at = CBotGlobals::entityOrigin(e);
			const float dist = Dist2D(origin, at);
			if (dist >= bestDist || std::fabs(at.z - origin.z) > 400.0f)
				continue;
			bool engineerNear = false;
			for (const Vector& eng : engineers)
				engineerNear = engineerNear || Dist2D(eng, at) < kUseBuildEngineerNear;
			const char* bCls = e->GetClassName();
			const bool isBarracksOrVf = bCls != nullptr &&
				(std::strstr(bCls, "barracks") != nullptr || std::strstr(bCls, "vehiclefactory") != nullptr);
			if (engineerNear && !EmpiresCommanderEconomy::ShouldUseBuildAssistDespiteEngineer(
				isBarracksOrVf, helpers[index], kUseBuildMaxHelpers, dist))
				continue;
			bestDist = dist;
			building = e;
		}
		if (building == nullptr)
			return false;
		const int buildingEnt = engine->IndexOfEdict(building);
		std::vector<Vector> avoidSpots;
		collectEmpiresBuildingHelperSpots(buildingEnt, avoidSpots);
		Vector spot;
		if (!findEmpiresBuildStandSpot(building, spot, avoidSpots.empty() ? nullptr : &avoidSpots))
		{
			m_useBuild.skip = buildingEnt;
			m_useBuild.skipUntil = now + kUseBuildSkip;
			RCBOT_DIAG("[RCBOT2] use-build skip userid=%d building=%d reason=no-spot\n", userId, m_useBuild.skip);
			return false;
		}
		int health = 0;
		readEmpiresEntityIntProperty(building, "m_iHealth", health);
		m_useBuild.target = engine->IndexOfEdict(building);
		m_useBuild.stage = 0;
		m_useBuild.startHealth = m_useBuild.lastHealth = health;
		m_useBuild.started = m_useBuild.progressAt = now;
		m_useBuild.bestDistance = Dist2D(origin, spot);
		m_useBuild.nextNav = 0.0f;
		m_useBuild.nextLog = now + 3.0f;
		m_useBuild.spot = spot;
		m_useBuild.inReach = false;
		m_useBuild.navIssued = false;
		RCBOT_DIAG("[RCBOT2] use-build start userid=%d building=%d class=%s hp=%d dist=%.0f spot=(%.0f %.0f %.0f) helpers=%d\n",
			userId, m_useBuild.target, building->GetClassName(), health, bestDist, spot.x, spot.y, spot.z,
			helpers[m_useBuild.target]);
	}

	int buildingTeam = -1, health = 0;
	bool built = false;
	if (building == nullptr || building->IsFree() || !UseBuildClass(building->GetClassName()) ||
		!readEmpiresEntityIntProperty(building, "m_iTeamNum", buildingTeam) || buildingTeam != team ||
		!readEmpiresEntityIntProperty(building, "m_iHealth", health) || health <= 0)
	{
		endEmpiresUseBuild("target-gone", 0.0f);
		return false;
	}
	if (readEmpiresEntityBoolProperty(building, "m_bFullyBuilt", built) && built)
	{
		m_useBuild.lastHealth = health;
		endEmpiresUseBuild("built", 0.0f);
		return false;
	}
	if (health > m_useBuild.lastHealth)
		m_useBuild.progressAt = now;
	m_useBuild.lastHealth = health;
	if (now - m_useBuild.started > kUseBuildTimeout)
	{
		RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=3 reason=timeout userid=%d building=%d hp=%d\n", userId,
			m_useBuild.target, health);
		endEmpiresUseBuild("timeout", kUseBuildSkip);
		return false;
	}
	if (Dist2D(getOrigin(), m_useBuild.spot) > kUseBuildSearch * 1.5f)
	{
		endEmpiresUseBuild("too-far", 0.0f);
		return false;
	}

	const Vector eye = getEyePosition();
	Vector aim = m_useBuild.aim;
	const bool aimFound = findEmpiresKitAim(building, eye, aim, m_useBuild.inReach);
	const float aimDist = aimFound ? (aim - eye).Length() - 8.0f : 1.0e9f;
	if (now >= m_useBuild.nextLog)
	{
		m_useBuild.nextLog = now + 3.0f;
		// CEmpBuilding::Use 0x61df70 inputs: building +0x498 must be 0, player +0x1148 >= 2, player +0x1d9c last use.
		int blockFlag = -1;
		float stamina = -1.0f, lastUse = -1.0f;
		const CBaseEntity* selfEntity = m_pEdict->GetUnknown() != nullptr ? m_pEdict->GetUnknown()->GetBaseEntity() : nullptr;
		const CBaseEntity* buildingEntity = building->GetUnknown() != nullptr ? building->GetUnknown()->GetBaseEntity() : nullptr;
		if (EmpiresBinaryOffsetsTrusted() && selfEntity != nullptr && buildingEntity != nullptr)
		{
			blockFlag = reinterpret_cast<const unsigned char*>(buildingEntity)[0x498];
			stamina = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(selfEntity) + 0x1148);
			lastUse = *reinterpret_cast<const float*>(reinterpret_cast<const char*>(selfEntity) + 0x1d9c);
		}
		const int buttons = m_pPlayerInfo->GetLastUserCommand().buttons;
		Vector forward;
		AngleVectors(m_vViewAngles, &forward);
		Vector toAim = m_useBuild.aim - eye;
		const float aimDot = toAim.NormalizeInPlace() > 1.0f ? forward.Dot(toAim) : -2.0f;
		RCBOT_DIAG("[RCBOT2] use-build tick userid=%d building=%d hp=%d stage=%d reach=%d aim_dist=%.0f spot_dist=%.0f "
			"use_btn=%d aim_dot=%.2f flag498=%d stamina=%.1f last_use=%.1f now=%.1f\n",
			userId, m_useBuild.target, health, m_useBuild.stage, m_useBuild.inReach ? 1 : 0, aimFound ? aimDist : -1.0f,
			Dist2D(getOrigin(), m_useBuild.spot), (buttons & IN_USE) != 0 ? 1 : 0, aimDot, blockFlag, stamina, lastUse, now);
	}

	if (!aimFound || aimDist > kUseReach)
	{
		if (m_useBuild.inReach)
		{
			m_pButtons->letGo(IN_USE);
			m_useBuild.inReach = false;
			m_useBuild.progressAt = now;
		}
		const float spotDist = Dist2D(getOrigin(), m_useBuild.spot);
		if (spotDist < m_useBuild.bestDistance - 48.0f)
		{
			m_useBuild.bestDistance = spotDist;
			m_useBuild.progressAt = now;
		}
		// Close to the building: face it and step forward (a nav goal stops short, like the heal close-in).
		if (aimFound && aimDist < 200.0f)
		{
			if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
			{
				cancelNavigationAttempt("use-build-close");
				m_pSchedules->freeMemory();
			}
			holdEmpiresHealPosition();
			lookEmpiresHealTarget(aim);
			m_useBuild.aim = aim;
			m_fForwardSpeed = 160.0f;
			if (now - m_useBuild.progressAt > kUseBuildApproachWindow)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=2 reason=no-reach userid=%d building=%d aim_dist=%.0f\n",
					userId, m_useBuild.target, aimDist);
				endEmpiresUseBuild("no-reach", kUseBuildSkip);
				return false;
			}
			return true;
		}
		if (now - m_useBuild.progressAt > kUseBuildApproachWindow)
		{
			// Stage 1: another stand spot once; stage 2: give the building up for a while.
			std::vector<Vector> avoidSpots;
			collectEmpiresBuildingHelperSpots(m_useBuild.target, avoidSpots);
			avoidSpots.push_back(m_useBuild.spot);
			Vector spot;
			if (m_useBuild.stage == 0 && findEmpiresBuildStandSpot(building, spot, &avoidSpots) && Dist2D(spot, m_useBuild.spot) > 64.0f)
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=1 reason=no-approach userid=%d building=%d spot_dist=%.0f\n",
					userId, m_useBuild.target, spotDist);
				m_useBuild.stage = 1;
				m_useBuild.navIssued = false;
				m_useBuild.spot = spot;
				m_useBuild.bestDistance = Dist2D(getOrigin(), spot);
				m_useBuild.progressAt = now;
				m_useBuild.nextNav = 0.0f;
			}
			else
			{
				RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=2 reason=no-approach userid=%d building=%d spot_dist=%.0f\n",
					userId, m_useBuild.target, spotDist);
				endEmpiresUseBuild("no-approach", kUseBuildSkip);
				return false;
			}
		}
		// First route always replaces the walk the bot was on (a goal-roam path kept it walking away while the
		// building rose, 10-bot coast 20261128-172232); afterwards re-plan only when the route drained.
		if (now >= m_useBuild.nextNav && (!m_useBuild.navIssued || m_pSchedules->isEmpty() || !m_navigationIntent.active))
		{
			m_useBuild.navIssued = true;
			m_useBuild.nextNav = now + 2.0f;
			if (m_navGoal.active)
				endEmpiresNavmeshGoal("drop", "use-build", 0.0f);
			cancelNavigationAttempt("use-build");
			if (!m_pSchedules->isEmpty())
				m_pSchedules->freeMemory();
			if (!requestNavigation(m_useBuild.spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			{
				endEmpiresUseBuild("no-route", kUseBuildSkip);
				return false;
			}
		}
		return true;
	}

	// A teammate (or anything else) between eye and surface takes the use: step aside,
	// or relocate to an uncluttered side of the building if blocked without progress (TODO 40).
	if (edict_t* blocker = UseLineBlocker(m_pEdict, building, eye, aim))
	{
		const bool player = engine->IndexOfEdict(blocker) > 0 && engine->IndexOfEdict(blocker) <= gpGlobals->maxClients;
		if (now >= m_useBuild.nextBlockLog)
		{
			m_useBuild.nextBlockLog = now + 3.0f;
			RCBOT_DIAG("[RCBOT2] use-build blocked userid=%d building=%d by=%s player=%d\n", userId, m_useBuild.target,
				blocker->GetClassName() != nullptr ? blocker->GetClassName() : "-", player ? 1 : 0);
		}
		m_pButtons->letGo(IN_USE);
		if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
		{
			cancelNavigationAttempt("use-build-blocked");
			m_pSchedules->freeMemory();
		}
		if (player && m_useBuild.stage < 2 && (now - m_useBuild.progressAt) > 2.5f)
		{
			std::vector<Vector> avoidSpots;
			collectEmpiresBuildingHelperSpots(m_useBuild.target, avoidSpots);
			avoidSpots.push_back(m_useBuild.spot);
			avoidSpots.push_back(getOrigin());
			Vector newSpot;
			if (findEmpiresBuildStandSpot(building, newSpot, &avoidSpots) && Dist2D(newSpot, m_useBuild.spot) > 64.0f)
			{
				m_useBuild.stage = 1;
				m_useBuild.inReach = false;
				m_useBuild.navIssued = false;
				m_useBuild.spot = newSpot;
				m_useBuild.bestDistance = Dist2D(getOrigin(), newSpot);
				m_useBuild.progressAt = now;
				m_useBuild.nextNav = 0.0f;
				return true;
			}
		}
		lookEmpiresHealTarget(aim);
		m_useBuild.aim = aim;
		m_fForwardSpeed = 0.0f;
		m_fSideSpeed = (userId & 1) != 0 ? 200.0f : -200.0f;
		m_useBuild.inReach = false;
		return true;
	}

	// In reach: stand, aim at the surface, press +use for 0.25 s every 0.45 s. The game takes one use per
	// 0.4 s and only on a new press: a 0.05 s gap was swallowed by the bot think rate, the key stayed down and
	// the building stopped at 53/200 (repeat 20261128-171157, last use frozen).
	if (!m_pSchedules->isEmpty() || m_navigationIntent.active)
	{
		cancelNavigationAttempt("use-build-reach");
		m_pSchedules->freeMemory();
	}
	if (!m_useBuild.inReach)
	{
		m_useBuild.inReach = true;
		m_useBuild.progressAt = now;
		m_useBuild.pressAt = 0.0f;
	}
	holdEmpiresHealPosition();
	m_useBuild.aim = aim;
	lookEmpiresHealTarget(aim);
	if (now - m_useBuild.progressAt > kUseBuildNoProgress)
	{
		// Stage 1: let go, aim anew from another stand spot; stage 2: give the building up for a while.
		std::vector<Vector> avoidSpots;
		collectEmpiresBuildingHelperSpots(m_useBuild.target, avoidSpots);
		avoidSpots.push_back(m_useBuild.spot);
		Vector spot;
		if (m_useBuild.stage < 2 && findEmpiresBuildStandSpot(building, spot, &avoidSpots))
		{
			RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=1 reason=no-progress userid=%d building=%d hp=%d aim_dist=%.0f\n",
				userId, m_useBuild.target, health, aimDist);
			m_pButtons->letGo(IN_USE);
			m_useBuild.stage = 2;
			m_useBuild.inReach = false;
			m_useBuild.navIssued = false;
			m_useBuild.spot = spot;
			m_useBuild.aim = vec3_origin;
			m_useBuild.bestDistance = Dist2D(getOrigin(), spot);
			m_useBuild.progressAt = now;
			m_useBuild.nextNav = 0.0f;
			return true;
		}
		RCBOT_DIAG("[RCBOT2] stall-escalate who=use-build stage=2 reason=no-progress userid=%d building=%d hp=%d aim_dist=%.0f\n",
			userId, m_useBuild.target, health, aimDist);
		endEmpiresUseBuild("no-progress", kUseBuildSkip);
		return false;
	}
	if (now >= m_useBuild.pressAt)
	{
		m_useBuild.pressAt = now + 0.45f;
		m_pButtons->holdButton(IN_USE, 0.0f, 0.25f, 0.0f);
	}
	else if (now >= m_useBuild.pressAt - 0.2f)
		m_pButtons->letGo(IN_USE);
	return true;
}
