// TODO 5.4 / 5.8: the seated bot commander gives its bots orders the way a human does in the commander
// view (emp_unit_order_list + emp_unit_order, reverse-engineering/notes/commander-order-types.md).
// The team director (bot_empires_team_director.cpp) splits the free infantry into push / hold / defense
// and names the goals; here each role group gets "attack location" (type 2) on its goal, so the bots
// spread over up to two push goals, hold near a front building and defend the base. Type 3 on enemies is
// dropped by the game for a bot commander (+0x14ec); engineers already get build jobs directly. Bots
// with an order of someone else (a human) are never touched.
#include "bot.h"
#include "bot_cvars.h"
#include "bot_empires.h"
#include "bot_empires_binary.h"
#include "bot_empires_goal_roam.h"
#include "bot_empires_native_placement.h"
#include "bot_empires_team_director.h"
#include "bot_getprop.h"
#include "bot_navmesh_api.h"
#include "server_class.h"
#include "bot_globals.h"
#include "bot_mods.h"
#include "bot_plugin_meta.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern IVEngineServer* engine;
extern IPlayerInfoManager* playerinfomanager;
extern IServerPluginHelpers* helpers;


namespace
{
constexpr int kAttackLocation = 2;
constexpr float kCheckSeconds = 2.0f;
constexpr float kSameSpot = 200.0f; // a goal that moved less than this keeps the order

struct TeamOrders
{
	int point = -1;            // entity of the last push goal (for the release log)
	int focusUser = -1;
	int focusEntity = -1;
	float focusUntil = 0;
	float nextFocus = 0;
	float nextCheck = 0.0f;
	bool ordered[RCBOT_MAXPLAYERS + 1] = {};
	Vector spot[RCBOT_MAXPLAYERS + 1];
	float orderedAt[RCBOT_MAXPLAYERS + 1] = {};
	int goalEntity[RCBOT_MAXPLAYERS + 1] = {};
	int role[RCBOT_MAXPLAYERS + 1] = {};
};
TeamOrders s_orders[4];

// CEmpPlayer+0x152d (0xd5 bytes past m_iCommandType at +0x1458) is set to 1 by
// CEmpPlayer::GiveSquadOrder (0x65bac0, F-menu squad orders) and cleared to 0 by
// Command_emp_unit_order (0x64ed56, Commander RTS orders). Verified against
// m_vCommandLocation == m_iCommandType + 4 and EmpiresBinaryOffsetsTrusted().
bool ReadOrderFromSquadLeaderFlag(edict_t* e)
{
	if (e == nullptr || e->IsFree() || !EmpiresBinaryOffsetsTrusted())
		return false;
	const char* type = static_cast<const char*>(EmpiresFindEntityPropPtr(e, "m_iCommandType"));
	const char* location = static_cast<const char*>(EmpiresFindEntityPropPtr(e, "m_vCommandLocation"));
	if (type == nullptr || location == nullptr || location != type + 4)
		return false;
	return type[0xd5] != 0;
}

// Our order is still the one the unit carries: type 2 at the spot we sent, and NOT issued by
// a squadleader (GiveSquadOrder sets +0x152d = 1, Command_emp_unit_order sets 0). A human
// squadleader also gives type 2 (GiveSquadOrder 0x65c1db), and a human commander may take over
// after our commander died; then the flag or location differs and the order is not ours any more.
bool StillOurs(const TeamOrders& orders, int client)
{
	if (!orders.ordered[client] || engine == nullptr)
		return false;
	edict_t* e = engine->PEntityOfEntIndex(client);
	if (ReadOrderFromSquadLeaderFlag(e))
		return false;
	const char* type = static_cast<const char*>(EmpiresFindEntityPropPtr(e, "m_iCommandType"));
	const char* location = static_cast<const char*>(EmpiresFindEntityPropPtr(e, "m_vCommandLocation"));
	if (type == nullptr || location == nullptr || *reinterpret_cast<const int*>(type) != kAttackLocation)
		return false;
	const float* xyz = reinterpret_cast<const float*>(location);
	const float dx = xyz[0] - orders.spot[client].x;
	const float dy = xyz[1] - orders.spot[client].y;
	return dx * dx + dy * dy < 60.0f * 60.0f;
}
}

bool EmpiresOrderIsFromSquadLeader(edict_t* e)
{
	return ReadOrderFromSquadLeaderFlag(e);
}

bool EmpiresCommanderOrderIsOurs(int team, int client)
{
	return team >= 0 && team <= 3 && client >= 1 && client <= RCBOT_MAXPLAYERS && StillOurs(s_orders[team], client);
}

void EmpiresCommanderOrdersLevelReset()
{
	for (TeamOrders& orders : s_orders)
		orders = TeamOrders();
}

// Abort (type 0) for every unit this commander ordered; used when the point is taken without a
// next one, after no progress, and before a human gets the seat.
void CBotEmpires::releaseCommanderOrders(int team, const char* reason)
{
	if (team < 0 || team > 3 || helpers == nullptr || engine == nullptr)
		return;
	TeamOrders& orders = s_orders[team];
	std::string list = "emp_unit_order_list";
	int count = 0;
	for (int i = 1; i <= gpGlobals->maxClients && count < 32; ++i)
	{
		if (!orders.ordered[i])
			continue;
		const bool ours = StillOurs(orders, i);
		orders.ordered[i] = false;
		if (!ours)
			continue;
		list += " " + std::to_string(i);
		++count;
	}
	if (count == 0 && orders.point < 0)
		return;
	if (count > 0)
	{
		list += "\n";
		helpers->ClientCommand(m_pEdict, list.c_str());
		helpers->ClientCommand(m_pEdict, "emp_unit_order 0 0 0 0\n");
	}
	RCBOT_DIAG("[RCBOT2] commander-orders release team=%d point=%d units=%d reason=%s\n", team, orders.point, count, reason);
	orders.point = -1;
	orders.focusUser = -1;
	orders.focusEntity = -1;
	orders.focusUntil = 0.0f;
}

void CBotEmpires::tickCommanderOrders(int team, float now, const Vector& home)
{
	(void)home;
	if (!rcbot_empires_commander_orders.GetBool() || team < 2 || team > 3 || helpers == nullptr ||
		playerinfomanager == nullptr || m_commanderEntry.stage != 4)
		return;
	TeamOrders& orders = s_orders[team];
	if (now < orders.nextCheck)
		return;
	orders.nextCheck = now + kCheckSeconds;
	const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
	if (board == nullptr)
		return;
	EmpiresNativePlacement::ContextIdentity context;
	bool seated = false;
	if (!EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), context) ||
		!EmpiresNativePlacement::ReadCommanderMode(context, seated) || !seated)
		return;

	// One order per goal: units whose role goal differs from the spot they were last sent to.
	struct Group
	{
		Vector spot;
		const EmpiresTeamDirector::Goal* goal;
		int role;
		std::vector<int> units;
	};
	EmpiresTeamDirector::Goal focus;
	int assignee = -1;
	float nearest = 3500;
	// A type-2 order moves one push grenadier to the last observed APC location.
	if (now >= orders.nextFocus)
	{
		for (int n = gpGlobals->maxClients + 1; n < gpGlobals->maxEntities; ++n)
		{
			edict_t* apc = engine->PEntityOfEntIndex(n);
			if (!apc || apc->IsFree() || !apc->GetClassName() || std::strcmp(apc->GetClassName(), "emp_vehicle") ||
				EmpiresVehicleReadInt(this, apc, "m_iTeamNum", 0) != 5 - team)
				continue;
			const int chassis = EmpiresVehicleReadInt(this, apc, "m_iChassis", -1);
			if ((chassis != 1 && chassis != 9) || !EmpiresVehicleAlive(this, apc))
				continue;
			Vector at = CBotGlobals::entityOrigin(apc);
			// 3.20: with fair intel the team board already holds every APC a teammate, camera, radar or
			// the game's spotting saw (at the remembered position); else the own LOS scan as before.
			const bool fairBoard = EmpiresFairIntelEnabled(team);
			bool spotted = fairBoard && EmpiresTeamIntelKnownPos(team, apc, at);
			for (int observer = 1; observer <= gpGlobals->maxClients && !spotted && !fairBoard; ++observer)
			{
				edict_t* mate = engine->PEntityOfEntIndex(observer);
				if (!mate || mate->IsFree() || CClassInterface::getTeam(mate) != team || !CBotGlobals::entityIsAlive(mate))
					continue;
				const Vector eye = CBotGlobals::entityOrigin(mate) + Vector(0, 0, 64);
				spotted = (eye - at).Length() < 3500 && CBotGlobals::isVisible(mate, eye, apc);
			}
			if (!spotted)
				continue;
			for (int i = 1; i <= gpGlobals->maxClients && i < EmpiresTeamDirector::kMaxClients && i <= RCBOT_MAXPLAYERS; ++i)
			{
				if (board->role[i] != EmpiresTeamDirector::ROLE_PUSH)
					continue;
				edict_t* unit = engine->PEntityOfEntIndex(i);
				IPlayerInfo* info = unit && !unit->IsFree() ? playerinfomanager->GetPlayerInfo(unit) : nullptr;
				if (!info || !info->IsFakeClient() || info->IsDead() || info->GetTeamIndex() != team || info->IsInAVehicle())
					continue;
				const int uid = engine->GetPlayerUserId(unit);
				if (orders.focusUser >= 0 && (orders.focusUser != uid || orders.focusEntity != n))
					continue;
				int type = -1, cls = -1;
				bool desired, known;
				const char* name;
				const Vector from = CBotGlobals::entityOrigin(unit);
				const float dist = (from - at).Length();
				if (dist >= nearest || !readEmpiresClass(unit, cls, desired, known, name) || cls != 2 ||
					!readEmpiresIntProperty(unit, "m_iCommandType", type) || (type && !StillOurs(orders, i)) ||
					!RCBotNavMesh::CanReachComponent(from, at))
					continue;
				nearest = dist;
				assignee = i;
				focus.entity = n;
				focus.kind = "spotted-apc";
				at.CopyToArray(focus.pos);
			}
		}
	}
	if (orders.focusUser >= 0 && (assignee < 0 || now >= orders.focusUntil))
	{
		orders.focusUser = -1;
		orders.nextFocus = now + 12;
		assignee = -1;
	}
	if (assignee >= 0 && orders.focusUser < 0)
	{
		orders.focusUser = engine->GetPlayerUserId(engine->PEntityOfEntIndex(assignee));
		orders.focusEntity = focus.entity;
		orders.focusUntil = now + 12;
	}
	std::vector<Group> groups;
	std::string abortList = "emp_unit_order_list";
	int aborts = 0;
	auto prevSectorTargetStillValid = [this, team](int goalEntity) -> bool
	{
		if (goalEntity <= 0 || engine == nullptr || gpGlobals == nullptr || goalEntity >= gpGlobals->maxEntities)
			return true; // synthetic spot (e.g. buildup-rally) stays valid for its brief hold window
		edict_t* ent = engine->PEntityOfEntIndex(goalEntity);
		if (ent == nullptr || ent->IsFree() || ent->GetClassName() == nullptr)
			return false;
		const char* cls = ent->GetClassName();
		if (std::strcmp(cls, "emp_cap_point") == 0)
		{
			const CEmpiresMod* mod = static_cast<const CEmpiresMod*>(CBotGlobals::getCurrentMod());
			if (mod != nullptr)
			{
				for (const CEmpiresMod::CapturePointObservation& pt : mod->getCapturePoints())
				{
					if (pt.entityIndex != goalEntity)
						continue;
					return !(pt.teamOwnerKnown && pt.teamOwner == team);
				}
			}
			return true;
		}
		if (std::strcmp(cls, "emp_resource_point") == 0)
		{
			const Vector rp = CBotGlobals::entityOrigin(ent);
			for (int idx = gpGlobals->maxClients + 1; idx < gpGlobals->maxEntities; ++idx)
			{
				edict_t* re = engine->PEntityOfEntIndex(idx);
				const char* rcls = re != nullptr && !re->IsFree() ? re->GetClassName() : nullptr;
				if (rcls == nullptr || std::strstr(rcls, "refinery") == nullptr ||
					std::strstr(rcls, "physbox") != nullptr || std::strstr(rcls, "panel") != nullptr)
					continue;
				int rTeam = -1;
				if (readEmpiresEntityIntProperty(re, "m_iTeamNum", rTeam) &&
					rTeam == team && (CBotGlobals::entityOrigin(re) - rp).Length2D() < 300.0f)
					return false;
			}
			return true;
		}
		int hp = 0;
		if (readEmpiresEntityIntProperty(ent, "m_iHealth", hp) && hp <= 0)
			return false;
		return true;
	};
	for (int i = 1; i <= gpGlobals->maxClients && i <= RCBOT_MAXPLAYERS && i < EmpiresTeamDirector::kMaxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info == nullptr || !info->IsConnected() || info->GetTeamIndex() != team || e == m_pEdict)
		{
			orders.ordered[i] = false;
			continue;
		}
		int type = -1;
		if (!readEmpiresIntProperty(e, "m_iCommandType", type))
			continue;
		if (orders.ordered[i] && !StillOurs(orders, i))
			orders.ordered[i] = false; // someone else ordered it (other type or spot), or the order ended
		const EmpiresTeamDirector::Goal* goal = i == assignee ? &focus : EmpiresTeamDirector::RoleGoal(*board, i);
		if (goal == nullptr)
		{
			// No role any more (driver, engineer, foreign order): our old order goes.
			if (orders.ordered[i] && !info->IsDead() && aborts < 32)
			{
				abortList += " " + std::to_string(i);
				++aborts;
				orders.ordered[i] = false;
			}
			continue;
		}
		if (info->IsDead() || (type != 0 && !orders.ordered[i]))
			continue;
		// Wave 2: never overwrite a bot holding a post-Move anchor or following a live human squadleader.
		const CBotEmpires* empUnit = nullptr;
		if (CBot* unitBot = CBots::getBotPointer(e))
		{
			empUnit = static_cast<const CBotEmpires*>(unitBot);
			if (empUnit->hasActiveHumanCommanderOrder() || empUnit->hasActiveEmpiresMoveAnchor() ||
				empUnit->isFollowingHumanSquadLeader())
				continue;
		}
		const Vector spot(goal->pos[0], goal->pos[1], goal->pos[2]);
		// TODO 71 (Wave 2): Do not pull a bot standing directly at/in an uncaptured enemy/neutral
		// flag (< 500 HU) away to answer a distant refinery alert unless main base is under BASE_SIEGE.
		if (empUnit != nullptr && !board->baseSiege && goal->kind != nullptr &&
			(std::strcmp(goal->kind, "refinery") == 0 || std::strcmp(goal->kind, "own-refinery") == 0))
		{
			const float alertDist = (CBotGlobals::entityOrigin(e) - spot).Length2D();
			if (EmpiresGoalRoam::ShouldProtectFlagCapturerFromAlert(
				empUnit->isNearUncapturedEmpiresFlag(EmpiresGoalRoam::kFlagCaptureAlertProtectDist),
				board->baseSiege, true, alertDist))
				continue;
		}
		if (orders.ordered[i] && (orders.spot[i] - spot).Length2D() < kSameSpot)
			continue; // already on its way
		// TODO 72 (Wave 2): Hold window against rapid back-and-forth sector-order oscillation unless
		// switching into BASE_SIEGE / spotted-apc focus / core-base defense or the previous target ended.
		if (orders.ordered[i])
		{
			const bool emergencySwitch = i == assignee || board->baseSiege || board->allDefend ||
				(board->role[i] == EmpiresTeamDirector::ROLE_DEFENSE &&
					EmpiresTeamDirector::IsMainBaseCoreKind(goal->kind));
			const bool prevValid = prevSectorTargetStillValid(orders.goalEntity[i]);
			const float distToPrev = (CBotGlobals::entityOrigin(e) - orders.spot[i]).Length2D();
			if (EmpiresTeamDirector::ShouldKeepSectorOrder(
				true, prevValid, emergencySwitch, now - orders.orderedAt[i], distToPrev))
				continue;
		}
		Group* group = nullptr;
		for (Group& g : groups)
			if ((g.spot - spot).Length2D() < 1.0f)
				group = &g;
		if (group == nullptr)
		{
			groups.push_back({ spot, goal, board->role[i], {} });
			group = &groups.back();
		}
		if (group->units.size() < 32)
			group->units.push_back(i);
	}
	if (aborts > 0)
	{
		abortList += "\n";
		helpers->ClientCommand(m_pEdict, abortList.c_str());
		helpers->ClientCommand(m_pEdict, "emp_unit_order 0 0 0 0\n");
		RCBOT_DIAG("[RCBOT2] commander-orders release team=%d units=%d reason=role-ended\n", team, aborts);
	}
	for (const Group& group : groups)
	{
		std::string list = "emp_unit_order_list";
		for (const int i : group.units)
			list += " " + std::to_string(i);
		list += "\n";
		char command[96];
		snprintf(command, sizeof(command), "emp_unit_order %d %.0f %.0f %.0f\n", kAttackLocation,
			group.spot.x, group.spot.y, group.spot.z);
		helpers->ClientCommand(m_pEdict, list.c_str());
		helpers->ClientCommand(m_pEdict, command);
		for (const int i : group.units)
		{
			orders.ordered[i] = true;
			orders.spot[i] = group.spot;
			orders.orderedAt[i] = now;
			orders.goalEntity[i] = group.goal != nullptr ? group.goal->entity : -1;
			orders.role[i] = group.role;
			RCBOT_DIAG("[RCBOT2] commander-sector team=%d userid=%d role=%s goal=%s:%d spot=(%.0f %.0f %.0f) phase=%s\n",
				team, engine->GetPlayerUserId(engine->PEntityOfEntIndex(i)), EmpiresTeamDirector::RoleName(group.role),
				group.goal->kind, group.goal->entity, group.spot.x, group.spot.y, group.spot.z,
				EmpiresTeamDirector::PhaseName(board->phase));
		}
		if (group.role == EmpiresTeamDirector::ROLE_PUSH)
			orders.point = group.goal->entity;
		RCBOT_DIAG("[RCBOT2] commander-orders issue type=%d team=%d role=%s goal=%s:%d spot=(%.0f %.0f %.0f) units=%zu\n",
			kAttackLocation, team, EmpiresTeamDirector::RoleName(group.role), group.goal->kind, group.goal->entity,
			group.spot.x, group.spot.y, group.spot.z, group.units.size());
	}
}
