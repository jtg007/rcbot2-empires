// Players ask the bot commander for a building in team chat (user 2026-12-04) or with the request menu of the
// SquadControl Plus plugin. Words, queue and timing are in bot_empires_build_request.h, the placement and the
// research request are in bot_empires_commander_economy.cpp; here the entries, the answer in team chat, the
// frame tick and the requests without a building (targets, orders, recycle).
// Also here: renaming bots while the server runs (rcbotd rename, changes of rcbot_empires_bot_names / _tag).
#include "bot.h"
#include "bot_cvars.h"
#include "bot_empires.h"
#include "bot_empires_build_request.h"
#include "bot_empires_native_placement.h"
#include "bot_empires_team_director.h"
#include "bot_empires_world_snapshot.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_mods.h"
#include "bot_plugin_meta.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern IVEngineServer* engine;
extern IPlayerInfoManager* playerinfomanager;
extern IServerGameEnts* servergameents;
extern IServerPluginHelpers* helpers;

bool EmpiresIsEngibot(const edict_t* player); // bot_empires_engibot.cpp
bool EmpiresPlayerLifeStateDead(const edict_t* e); // bot_empires.cpp
void ApplyDistinctBotName(edict_t* pEdict, const char* szName, int team, int botClass); // bot.cpp
bool EmpiresBotNameGenerated(const edict_t* e); // bot.cpp
const char* EmpiresGivenBotName(const edict_t* e); // bot.cpp

namespace
{
using namespace EmpiresBuildRequest;

Queue s_queues[4];

bool EmpiresRunning()
{
	return engine != nullptr && gpGlobals != nullptr && CBotGlobals::IsMapRunning() &&
		CBotGlobals::getCurrentMod() != nullptr && CBotGlobals::getCurrentMod()->getBotType() == BOTTYPE_EMPIRES;
}

bool HumanCommander(const int team)
{
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		bool commander = false;
		if (e != nullptr && !e->IsFree() && CClassInterface::getTeam(e) == team && CBots::getBotPointer(e) == nullptr &&
			CEmpiresMod::readCommanderFlag(e, commander) && commander)
			return true;
	}
	return false;
}

int Serial(const edict_t* e)
{
	return static_cast<int>(e->m_NetworkSerialNumber);
}

// Own building or engineer structure that could be recycled.
bool OwnStructure(edict_t* e, const int team)
{
	const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
	return cls != nullptr && CClassInterface::getTeam(e) == team && std::strstr(cls, "physbox") == nullptr &&
		std::strstr(cls, "panel") == nullptr && (std::strncmp(cls, "emp_building_", 13) == 0 ||
		std::strcmp(cls, "emp_eng_walls") == 0 || std::strcmp(cls, "emp_eng_camera") == 0 ||
		std::strcmp(cls, "emp_eng_radar") == 0);
}

// What the player looks at, else the nearest own structure beside him.
int RecycleTarget(edict_t* speaker, const int team)
{
	class SkipSelf : public CTraceFilter
	{
	public:
		explicit SkipSelf(const IHandleEntity* self) : m_self(self) {}
		bool ShouldHitEntity(IHandleEntity* entity, int) override { return entity != m_self; }
	private:
		const IHandleEntity* m_self;
	};
	const Vector eye = CBotGlobals::entityOrigin(speaker) + Vector(0, 0, 64);
	if (enginetrace != nullptr && servergameents != nullptr)
	{
		Vector forward;
		AngleVectors(CBotGlobals::playerAngles(speaker), &forward);
		SkipSelf filter(speaker->GetIServerEntity());
		Ray_t ray;
		trace_t hit;
		ray.Init(eye, eye + forward * 3000.0f);
		enginetrace->TraceRay(ray, MASK_SHOT, &filter, &hit);
		edict_t* seen = hit.m_pEnt != nullptr ? servergameents->BaseEntityToEdict(hit.m_pEnt) : nullptr;
		if (OwnStructure(seen, team))
			return engine->IndexOfEdict(seen);
	}
	int best = 0;
	float bestDist = 350.0f;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (!OwnStructure(e, team))
			continue;
		const float dist = (CBotGlobals::entityOrigin(e) - eye).Length();
		if (dist < bestDist)
		{
			best = i;
			bestDist = dist;
		}
	}
	return best;
}

void AddRequest(edict_t* speaker, const Kind kind, const char* source)
{
	const int userId = engine->GetPlayerUserId(speaker);
	const int team = CClassInterface::getTeam(speaker);
	if (kind == Kind::None || (team != 2 && team != 3))
		return;
	if (CBots::getBotPointer(speaker) != nullptr && rcbot_empires_test_human_userid.GetInt() != userId)
		return;
	const char* refuse = !CBotGlobals::entityIsAlive(speaker) || EmpiresPlayerLifeStateDead(speaker) ? "dead" :
		HumanCommander(team) ? "human-commander" : nullptr;
	Submit result = Submit::Queued;
	const Vector at = CBotGlobals::entityOrigin(speaker);
	if (refuse == nullptr)
		result = s_queues[team].Add(kind, userId, at.x, at.y, at.z, engine->Time(),
			kind == Kind::Recycle ? RecycleTarget(speaker, team) : 0);
	RCBOT_DIAG("[RCBOT2] build-request kind=%s userid=%d team=%d source=%s at=(%.0f %.0f %.0f) %s\n", Label(kind), userId, team,
		source, at.x, at.y, at.z, refuse != nullptr ? refuse : result == Submit::Queued ? "queued" :
		result == Submit::Duplicate ? "duplicate" : result == Submit::Cooldown ? "cooldown" : "full");
}

bool RequestsOn(const edict_t* speaker)
{
	return rcbot_empires_build_requests.GetBool() && rcbot_empires_auto_commander.GetBool() && EmpiresRunning() &&
		speaker != nullptr && !speaker->IsFree();
}

// Orders given on a player's request ("targets", "orders"): taken back when they are done.
struct PlayerOrder
{
	bool active = false;
	int team = 0;
	int entity = 0;
	int serial = 0;
	Vector spot;
	float until = 0.0f;
};
PlayerOrder s_playerOrders[RCBOT_MAXPLAYERS + 1];
constexpr float kOrderSeconds = 180.0f;
constexpr float kOrderReached = 500.0f;
constexpr float kTargetRange = 7000.0f;

struct RecycleCheck
{
	int entity = 0;
	int serial = 0;
	float at = 0.0f;
	Request request;
};
RecycleCheck s_recycle[4];

bool OrderStillOurs(edict_t* e, const PlayerOrder& order)
{
	int type = 0;
	Vector at;
	return EmpiresPropCache::ReadPlayerInt(e, "m_iCommandType", type) && type == 2 &&
		EmpiresPropCache::ReadEntityVector(e, "m_vCommandLocation", at) && (at - order.spot).Length2D() < 60.0f;
}

const char* ContactName(edict_t* e, const EmpiresTeamIntel::ContactKind kind)
{
	const char* cls = e != nullptr && !e->IsFree() ? e->GetClassName() : nullptr;
	switch (kind)
	{
	case EmpiresTeamIntel::CONTACT_INFANTRY: return "enemy soldier";
	case EmpiresTeamIntel::CONTACT_VEHICLE: return "enemy vehicle";
	case EmpiresTeamIntel::CONTACT_APC: return "enemy APC";
	case EmpiresTeamIntel::CONTACT_ENEMY_CV: return "enemy command vehicle";
	default: break;
	}
	if (cls == nullptr)
		return "enemy building";
	return std::strstr(cls, "refinery") != nullptr ? "enemy refinery" : std::strstr(cls, "barracks") != nullptr ? "enemy barracks" :
		std::strstr(cls, "vehiclefactory") != nullptr ? "enemy vehicle factory" : std::strstr(cls, "turret") != nullptr ?
		"enemy turret" : std::strstr(cls, "radar") != nullptr ? "enemy radar" : std::strstr(cls, "armory") != nullptr ?
		"enemy armory" : std::strstr(cls, "repair") != nullptr ? "enemy repair pad" : "enemy building";
}

const char* GoalName(const char* kind)
{
	return std::strcmp(kind, "flag") == 0 ? "take the flag" : std::strcmp(kind, "resource") == 0 ? "secure the resource point" :
		std::strcmp(kind, "refinery") == 0 ? "attack the enemy refinery" : std::strcmp(kind, "barracks") == 0 ?
		"attack the enemy barracks" : std::strcmp(kind, "enemy-cv") == 0 || std::strcmp(kind, "enemy-base") == 0 ?
		"attack the enemy base" : "attack the marked position";
}
} // namespace

Queue& EmpiresBuildRequests(const int team)
{
	return s_queues[team == 2 || team == 3 ? team : 0];
}

// The commander bot answers in team chat, as a human commander would.
void EmpiresBuildRequestReply(edict_t* commander, const Request& request, const char* result, const char* text)
{
	RCBOT_DIAG("[RCBOT2] build-request result=%s kind=%s userid=%d team=%d\n", result, Label(request.kind), request.userId,
		CClassInterface::getTeam(commander));
	char command[192];
	// No quotes or newline: the game strips a quote only when it is the last character.
	snprintf(command, sizeof(command), "say_team %s: %s", Label(request.kind), text);
	helpers->ClientCommand(commander, command);
}

// "say_team" before any other plugin can swallow it (Hook_SayTeamDispatch). Only queues: nothing is created and
// no message is sent inside the command (reverse-engineering/notes/plugin-callbacks.md).
void EmpiresHandleTeamChat(edict_t* speaker, const char* text)
{
	if (RequestsOn(speaker))
		AddRequest(speaker, ParseWord(text), "chat");
}

// "sc_requestmenu <n>", sent by the plugin for the chosen menu line and, after a chat word, for that word too
// (the queue drops the second one).
void EmpiresHandleRequestMenu(edict_t* speaker, const int item)
{
	if (RequestsOn(speaker))
		AddRequest(speaker, MenuKind(item), "menu");
}

void EmpiresBuildRequestLevelReset()
{
	for (Queue& q : s_queues)
		q.Clear();
	for (PlayerOrder& order : s_playerOrders)
		order = PlayerOrder();
	for (RecycleCheck& check : s_recycle)
		check = RecycleCheck();
}

// Requests without a building, answered by the seated commander.
void CBotEmpires::tickPlayerRequests(const int team)
{
	if (team < 2 || team > 3 || m_iCommanderEntryStage != 4 || helpers == nullptr || playerinfomanager == nullptr)
		return;
	const float now = engine->Time();
	Queue& queue = s_queues[team];
	EmpiresNativePlacement::ContextIdentity context;
	bool seated = false;
	if (!EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(m_pEdict), context) ||
		!EmpiresNativePlacement::ReadCommanderMode(context, seated) || !seated)
		return;

	// Orders that are done, outdated or whose target is gone.
	for (int i = 1; i <= gpGlobals->maxClients && i <= RCBOT_MAXPLAYERS; ++i)
	{
		PlayerOrder& order = s_playerOrders[i];
		if (!order.active || order.team != team)
			continue;
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || !OrderStillOurs(e, order))
		{
			order.active = false; // gone, dead, aborted by the player or replaced by another order
			continue;
		}
		edict_t* target = order.entity > 0 ? engine->PEntityOfEntIndex(order.entity) : nullptr;
		const bool gone = order.entity > 0 && (target == nullptr || target->IsFree() || Serial(target) != order.serial ||
			!CBotGlobals::entityIsAlive(target));
		const bool reached = order.entity <= 0 && (CBotGlobals::entityOrigin(e) - order.spot).Length2D() < kOrderReached;
		if (!gone && !reached && now < order.until && order.until - now <= kOrderSeconds)
			continue;
		char command[64];
		snprintf(command, sizeof(command), "emp_unit_order_list %d\n", i);
		helpers->ClientCommand(m_pEdict, command);
		helpers->ClientCommand(m_pEdict, "emp_unit_order 0 0 0 0\n");
		RCBOT_DIAG("[RCBOT2] build-request order-end userid=%d reason=%s\n", engine->GetPlayerUserId(e),
			gone ? "target-gone" : reached ? "reached" : "time");
		order.active = false;
	}

	RecycleCheck& check = s_recycle[team];
	if (check.entity > 0 && now >= check.at)
	{
		edict_t* e = engine->PEntityOfEntIndex(check.entity);
		const bool gone = e == nullptr || e->IsFree() || Serial(e) != check.serial;
		bool recycling = false;
		if (!gone)
			EmpiresPropCache::ReadEntityBool(e, "m_bRecycling", recycling);
		EmpiresBuildRequestReply(m_pEdict, check.request, gone || recycling ? "recycled" : "rejected",
			gone || recycling ? "done, it is being taken down" : "can't recycle that");
		check.entity = 0;
	}

	Request request;
	const auto player = [&]() -> edict_t*
	{
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e != nullptr && !e->IsFree() && engine->GetPlayerUserId(e) == request.userId)
				return CClassInterface::getTeam(e) == team && CBotGlobals::entityIsAlive(e) ? e : nullptr;
		}
		return nullptr;
	};
	// Marker for the player; the living humans of his squad too when he leads it (bots follow their leader anyway).
	const auto order = [&](edict_t* who, const Vector& spot, const int entity)
	{
		const int self = engine->IndexOfEdict(who);
		int squad = 0, position = -1;
		const bool leads = EmpiresPropCache::ReadPlayerInt(who, "m_iSquad", squad) && squad > 0 &&
			EmpiresPropCache::ReadPlayerInt(who, "m_iSquadPosition", position) && position == 0;
		std::string list = "emp_unit_order_list";
		std::vector<int> units;
		for (int i = 1; i <= gpGlobals->maxClients && i <= RCBOT_MAXPLAYERS; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			int otherSquad = 0;
			if (i != self && (!leads || e == nullptr || e->IsFree() || engine->GetPlayerUserId(e) <= 0 ||
				CBots::getBotPointer(e) != nullptr || CClassInterface::getTeam(e) != team || !CBotGlobals::entityIsAlive(e) ||
				!EmpiresPropCache::ReadPlayerInt(e, "m_iSquad", otherSquad) || otherSquad != squad))
				continue;
			list += " " + std::to_string(i);
			units.push_back(i);
		}
		list += "\n";
		char command[96];
		snprintf(command, sizeof(command), "emp_unit_order 2 %.0f %.0f %.0f\n", spot.x, spot.y, spot.z);
		helpers->ClientCommand(m_pEdict, list.c_str());
		helpers->ClientCommand(m_pEdict, command);
		edict_t* target = entity > 0 ? engine->PEntityOfEntIndex(entity) : nullptr;
		for (const int i : units)
		{
			PlayerOrder& po = s_playerOrders[i];
			po.active = true;
			po.team = team;
			po.entity = target != nullptr && !target->IsFree() ? entity : 0;
			po.serial = po.entity > 0 ? Serial(target) : 0;
			// The command carries whole units.
			po.spot = Vector(std::round(spot.x), std::round(spot.y), std::round(spot.z));
			po.until = now + kOrderSeconds;
		}
		int type = 0;
		EmpiresPropCache::ReadPlayerInt(who, "m_iCommandType", type);
		RCBOT_DIAG("[RCBOT2] build-request order userid=%d units=%zu entity=%d spot=(%.0f %.0f %.0f) type_now=%d\n",
			request.userId, units.size(), entity, spot.x, spot.y, spot.z, type);
		return type == 2;
	};

	while (queue.Take(Kind::Targets, request))
	{
		edict_t* who = player();
		const EmpiresTeamIntel::Board* intel = EmpiresTeamIntelBoard(team);
		if (who == nullptr)
			continue;
		const Vector from = CBotGlobals::entityOrigin(who);
		const EmpiresTeamIntel::Contact* best = nullptr;
		float bestScore = kTargetRange;
		for (int i = 0; intel != nullptr && i < EmpiresTeamIntel::kMaxContacts; ++i)
		{
			const EmpiresTeamIntel::Contact& c = intel->contacts[i];
			edict_t* e = c.active(gpGlobals->curtime) ? engine->PEntityOfEntIndex(c.entity) : nullptr;
			if (e == nullptr || e->IsFree() || Serial(e) != c.serial || !CBotGlobals::entityIsAlive(e))
				continue;
			// A soldier is gone before the marker helps: only beside the player.
			float score = (Vector(c.pos[0], c.pos[1], c.pos[2]) - from).Length2D();
			if (c.kind == EmpiresTeamIntel::CONTACT_INFANTRY)
				score = score * 2.0f + 1500.0f;
			if (score < bestScore)
			{
				best = &c;
				bestScore = score;
			}
		}
		if (best == nullptr)
		{
			EmpiresBuildRequestReply(m_pEdict, request, "no-target", "nothing spotted near you");
			continue;
		}
		const Vector spot(best->pos[0], best->pos[1], best->pos[2]);
		char text[96];
		snprintf(text, sizeof(text), "%s marked for you", ContactName(engine->PEntityOfEntIndex(best->entity), best->kind));
		const bool ok = order(who, spot, best->entity);
		EmpiresBuildRequestReply(m_pEdict, request, ok ? "built" : "rejected", ok ? text : "can't mark it");
	}

	while (queue.Take(Kind::Orders, request))
	{
		edict_t* who = player();
		const EmpiresTeamDirector::Board* board = EmpiresTeamDirectorBoard(team);
		if (who == nullptr)
			continue;
		const Vector from = CBotGlobals::entityOrigin(who);
		const bool alert = board != nullptr && board->phase == EmpiresTeamDirector::PHASE_BASE_ALERT && board->alert.valid();
		const EmpiresTeamDirector::Goal* goal = alert ? &board->alert : nullptr;
		float best = 1.0e9f;
		for (int g = 0; board != nullptr && !alert && g < board->pushCount; ++g)
		{
			const EmpiresTeamDirector::Goal& c = board->push[g];
			const float dist = (Vector(c.pos[0], c.pos[1], c.pos[2]) - from).Length2D();
			if (dist > kOrderReached && dist < best) // he stands on that one already
			{
				goal = &c;
				best = dist;
			}
		}
		if (goal == nullptr)
		{
			EmpiresBuildRequestReply(m_pEdict, request, "no-target", "no orders, hold your position");
			continue;
		}
		const bool ok = order(who, Vector(goal->pos[0], goal->pos[1], goal->pos[2]), 0);
		EmpiresBuildRequestReply(m_pEdict, request, ok ? "built" : "rejected",
			!ok ? "can't give you an order" : alert ? "defend our base" : GoalName(goal->kind));
	}

	while (check.entity == 0 && queue.Take(Kind::Recycle, request))
	{
		edict_t* e = request.target > 0 ? engine->PEntityOfEntIndex(request.target) : nullptr;
		if (!OwnStructure(e, team))
		{
			EmpiresBuildRequestReply(m_pEdict, request, "no-target", "look at a wall or building of ours");
			continue;
		}
		const char* cls = e->GetClassName();
		bool recycling = false;
		if (EmpiresPropCache::ReadEntityBool(e, "m_bRecycling", recycling) && recycling)
		{
			EmpiresBuildRequestReply(m_pEdict, request, "exists", "already being recycled");
			continue; // a second emp_building_recycle would cancel it
		}
		const bool building = std::strncmp(cls, "emp_building_", 13) == 0;
		if (building && std::strstr(cls, "turret") == nullptr)
		{
			int same = 0;
			for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
			{
				edict_t* o = engine->PEntityOfEntIndex(i);
				bool built = false;
				if (o != e && OwnStructure(o, team) && std::strcmp(o->GetClassName(), cls) == 0 &&
					EmpiresPropCache::ReadEntityBool(o, "m_bFullyBuilt", built) && built)
					++same;
			}
			if (std::strstr(cls, "refinery") != nullptr || same == 0)
			{
				EmpiresBuildRequestReply(m_pEdict, request, "not-allowed", "no, we need that one");
				continue;
			}
		}
		// Engineer structures belong to their builder; a wall line goes as a whole, as with the game's own command.
		int owner = 0;
		EmpiresPropCache::ReadEntityInt(e, "m_iOwner", owner);
		edict_t* builder = !building && owner > 0 && owner <= gpGlobals->maxClients ? engine->PEntityOfEntIndex(owner) : nullptr;
		if (builder != nullptr && !builder->IsFree() && engine->GetPlayerUserId(builder) > 0 && builder != m_pEdict)
		{
			if (CBots::getBotPointer(builder) == nullptr || std::strcmp(cls, "emp_eng_walls") != 0)
			{
				EmpiresBuildRequestReply(m_pEdict, request, "not-allowed", "only its builder can do that");
				continue;
			}
			helpers->ClientCommand(builder, "emp_eng_recycle_walls\n");
		}
		else
		{
			char command[48];
			snprintf(command, sizeof(command), "emp_building_recycle %d\n", request.target);
			helpers->ClientCommand(m_pEdict, command);
		}
		check.entity = request.target;
		check.serial = Serial(e);
		check.at = now + 1.0f;
		check.request = request;
		RCBOT_DIAG("[RCBOT2] build-request recycle userid=%d entity=%d class=%s owner=%d\n", request.userId, request.target, cls, owner);
	}
}

// A commander bot out of his vehicle (building, driving) tells the player that the request waits.
void EmpiresBuildRequestFrame()
{
	static float s_next = 0.0f;
	if (!EmpiresRunning() || (engine->Time() < s_next && s_next - engine->Time() <= 1.0f))
		return;
	s_next = engine->Time() + 1.0f;
	for (int team = 2; team <= 3; ++team)
	{
		CBotEmpires* commander = s_queues[team].Size() > 0 ? CBotEmpires::empiresBotCommander(team) : nullptr;
		Request request;
		if (commander != nullptr && commander->empiresCommanderOut() && s_queues[team].Note(engine->Time(), request))
			EmpiresBuildRequestReply(commander->getEdict(), request, "waiting", "noted, I place it when I'm back in the command vehicle");
	}
}

// Renames one bot; the new name stays (also over a team change). False: no valid name left.
bool EmpiresRenameBot(CBot* bot, const char* rawName, std::string& applied)
{
	edict_t* e = bot != nullptr ? bot->getEdict() : nullptr;
	const std::string name = CleanName(rawName);
	if (e == nullptr || name.empty())
		return false;
	ApplyDistinctBotName(e, name.c_str(), bot->getTeam(), 0);
	applied = EmpiresGivenBotName(e); // the player info still shows the old name in this frame
	RCBOT_DIAG("[RCBOT2] bot-rename userid=%d name=%s\n", engine->GetPlayerUserId(e), applied.c_str());
	return true;
}

// A changed name list or tag applies at once to every bot with a generated name; EngiBots, profile names,
// addbot names and renamed bots keep theirs.
void EmpiresBotNamesFrame()
{
	static bool s_known = false;
	static std::string s_names, s_tag;
	const char* names = rcbot_empires_bot_names.GetString();
	const char* tag = rcbot_empires_bot_name_tag.GetString();
	if (s_known && s_names == names && s_tag == tag)
		return;
	const bool apply = s_known && EmpiresRunning();
	if (s_known && !apply)
		return; // between maps: keep the old values so the change applies on the next map
	s_known = true;
	s_names = names;
	s_tag = tag;
	int renamed = 0;
	for (int slot = 0; apply && slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		edict_t* e = bot != nullptr && bot->inUse() ? bot->getEdict() : nullptr;
		if (e == nullptr || bot->isControlledTestOnly() || EmpiresIsEngibot(e) || !EmpiresBotNameGenerated(e))
			continue;
		const int team = CClassInterface::getTeam(e);
		if (team != 2 && team != 3)
			continue; // gets its name with its team
		ApplyDistinctBotName(e, nullptr, team, 0);
		++renamed;
	}
	if (apply)
		RCBOT_DIAG("[RCBOT2] bot-names changed renamed=%d names=%s tag=%s\n", renamed, names, tag);
}
