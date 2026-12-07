// Community request (2026-11-15): the commander types /buildengibot in chat and gets an
// engineer bot that stays in the main base and builds/repairs there. It costs team resources
// (rcbot_empires_engibot_cost) and each team has a limit (rcbot_empires_engibot_limit).
// Turrets only on the commander's order. Step A: chat command, purchase, limit, cleanup.
// Resources: CEmpTeam+0x3b4 ledger, +0x30 float (RE buildings.md "Changing team resources").
#include "bot.h"
#include "bot_cvars.h"
#include "bot_empires.h"
#include "bot_empires_engibot.h"
#include "bot_empires_native_placement.h"
#include "bot_empires_team_director.h"
#include "bot_getprop.h"
#include "bot_globals.h"
#include "bot_plugin_meta.h"
#include "bot_navmesh_api.h"
#include "bot_schedule.h"
#include "server_class.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

bool EmpiresTeamResources(int team, float& resources);
bool EmpiresModifyTeamResources(int team, float delta);
bool EmpiresBinaryOffsetsTrusted();
void SetEmpiresRespawnGate(edict_t* e, float until); // bot_empires.cpp
bool EmpiresPlayerLifeStateDead(const edict_t* e); // bot_empires.cpp
void ApplyDistinctBotName(edict_t* pEdict, const char* szName, int team, int botClass); // bot.cpp
int EmpiresBotNameTeam(const char* name); // bot.cpp
bool EmpiresBotNameGenerated(const edict_t* e); // bot.cpp

// Note on EngiBot minimap/unit color (Wave 3 Task 6 RE check against server_srv.so):
// Neither DT_SDKPlayer, DT_PlayerResource, nor DT_PlayerTeamResource exposes any minimap or
// commander-view unit color NetProp/SendProp (CBaseEntity::m_clrRender only tints the 3D world
// model). The Empires client HUD derives minimap/unit colors strictly from team, class, squad,
// and commander/selection state, so a custom EngiBot minimap color cannot be set server-side.

// Turret on the commander's order: "Attack location" (m_iCommandType 2) to an EngiBot. The order
// consumer walks it there; on arrival it places an MG turret facing the enemy and builds it up.
struct EngibotTurretJob
{
	int stage = 0; // 0 none, 1 wait for arrival / place, 2 placing, 3 building up, 4 done or given up
	Vector order;
	Vector stand;
	int tries = 0;
	int turret = 0;
	float next = 0.0f;
};

namespace
{
constexpr int kMaxEngibots = EmpiresEngibot::kMaxPerTeam; // per team, upper bound of the cvar


struct EngibotTeam
{
	int userIds[kMaxEngibots];
	int claim[kMaxEngibots] = {};     // building it repairs/builds (entity index), 0 = none
	float claimUntil[kMaxEngibots] = {};
	float nextTick[kMaxEngibots] = {};
	bool homeKnown[kMaxEngibots] = {};
	Vector home[kMaxEngibots];        // first spawn, used when the team has no CV
	EngibotTurretJob turret[kMaxEngibots];
	bool wasAlive[kMaxEngibots] = {};
	float respawnGateUntil[kMaxEngibots] = {};
	EmpiresEngibot::EngibotLifeTicketState ticketState[kMaxEngibots];
	int count = 0;
	int startSpawned = 0;             // free round-start EngiBots spawned this round/map
	bool lastTicketsKnown = false;
	float lastTickets = 0.0f;
};
EngibotTeam s_engibots[4];
int s_teamEdictIndex[4] = {};
float s_nextStartSpawnTime = 0.0f;
float s_lastFrameCurtime = 0.0f;
int s_lastGamePhase = -1;
int s_testSpeaker = -1;

bool StartsWithCommand(const char* text, const char* command)
{
	if (text == nullptr)
		return false;
	while (*text == ' ' || *text == '"')
		++text;
	if (*text != '/' && *text != '!')
		return false;
	++text;
	const std::size_t n = std::strlen(command);
	for (std::size_t i = 0; i < n; ++i)
		if (std::tolower(static_cast<unsigned char>(text[i])) != command[i])
			return false;
	return text[n] == '\0' || text[n] == ' ' || text[n] == '"' || text[n] == '\n';
}

edict_t* PlayerByUserId(int userId)
{
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && engine->GetPlayerUserId(e) == userId)
			return e;
	}
	return nullptr;
}

int ConnectedClients()
{
	int n = 0;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		IPlayerInfo* info = e != nullptr && !e->IsFree() && playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		if (info != nullptr && info->IsConnected())
			++n;
	}
	return n;
}

int ConnectedHumans()
{
	if (engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return 0;
	const bool ignoreSpec = rcbot_ignore_spectators.GetBool();
	const int testHumanUid = rcbot_empires_test_human_userid.GetInt();
	int n = 0;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree())
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(e);
		if (info == nullptr || !info->IsConnected() || info->IsHLTV())
			continue;
		const bool isHuman = !info->IsFakeClient() ||
			(testHumanUid > 0 && engine->GetPlayerUserId(e) == testHumanUid);
		if (!isHuman)
			continue;
		if (ignoreSpec && CClassInterface::getTeam(e) < 2)
			continue;
		++n;
	}
	return n;
}

void Reply(edict_t* speaker, const char* text)
{
	RCBotPluginMeta::HudTextMessage(speaker, text);
}

// Drops entries whose player left or changed team (autobalance: kicked, the slot is free again).
void Prune(int team)
{
	EngibotTeam& t = s_engibots[team];
	int kept = 0;
	for (int i = 0; i < t.count; ++i)
	{
		edict_t* e = PlayerByUserId(t.userIds[i]);
		const int now = e != nullptr ? CClassInterface::getTeam(e) : -1;
		if (e != nullptr && now != team && now >= 2)
		{
			IPlayerInfo* info = playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(e) : nullptr;
			if (info != nullptr)
			{
				info->ChangeTeam(team);
				RCBOT_DIAG("[RCBOT2] engibot restore-team userid=%d team=%d from=%d\n", t.userIds[i], team, now);
			}
			else
			{
				char command[32];
				snprintf(command, sizeof(command), "kickid %d\n", t.userIds[i]);
				engine->ServerCommand(command);
				RCBOT_DIAG("[RCBOT2] engibot kick userid=%d team=%d reason=team-change now=%d\n", t.userIds[i], team, now);
				continue;
			}
		}
		if (e == nullptr)
		{
			RCBOT_DIAG("[RCBOT2] engibot gone userid=%d team=%d\n", t.userIds[i], team);
			continue;
		}
		t.userIds[kept] = t.userIds[i];
		t.claim[kept] = t.claim[i];
		t.claimUntil[kept] = t.claimUntil[i];
		t.nextTick[kept] = t.nextTick[i];
		t.homeKnown[kept] = t.homeKnown[i];
		t.home[kept] = t.home[i];
		t.turret[kept] = t.turret[i];
		t.wasAlive[kept] = t.wasAlive[i];
		t.respawnGateUntil[kept] = t.respawnGateUntil[i];
		t.ticketState[kept] = t.ticketState[i];
		++kept;
	}
	t.count = kept;
}

bool ReadPlayerLifeState(const edict_t* player, int& lifeState)
{
	edict_t* e = const_cast<edict_t*>(player);
	if (e == nullptr || e->IsFree() || e->GetUnknown() == nullptr || e->GetNetworkable() == nullptr)
		return false;
	CBaseEntity* base = e->GetUnknown()->GetBaseEntity();
	ServerClass* cls = e->GetNetworkable()->GetServerClass();
	if (base == nullptr || cls == nullptr)
		return false;
	static const ServerClass* s_cachedClass = nullptr;
	static unsigned s_cachedOffset = 0;
	if (cls != s_cachedClass)
	{
		s_cachedOffset = 0;
		if (!UTIL_FindSendPropInfo(cls, "m_lifeState", &s_cachedOffset))
			s_cachedOffset = 0;
		s_cachedClass = cls;
	}
	if (s_cachedOffset == 0)
		return false;
	lifeState = static_cast<int>(*reinterpret_cast<const unsigned char*>(
		reinterpret_cast<const char*>(base) + s_cachedOffset));
	return true;
}

// Resolves CEmpTeam's networked tickets_balance float pointer with cached edict index and SendProp
// offsets (Linux & Windows; raw +0x3a8/+0x3cc fallback only when binary offsets are trusted).
bool ResolveTeamTicketsPointer(int team, edict_t*& outEdict, float*& outPtr)
{
	outEdict = nullptr;
	outPtr = nullptr;
	if ((team != 2 && team != 3) || engine == nullptr || gpGlobals == nullptr)
		return false;
	static const ServerClass* s_cachedTeamClass = nullptr;
	static unsigned s_ticketsOffset = 0;
	static unsigned s_teamNumOffset = 0;
	auto tryCandidate = [&](int entIndex) -> bool
	{
		if (entIndex <= gpGlobals->maxClients || entIndex >= gpGlobals->maxEntities)
			return false;
		edict_t* e = engine->PEntityOfEntIndex(entIndex);
		if (e == nullptr || e->IsFree() || e->GetNetworkable() == nullptr || e->GetUnknown() == nullptr)
			return false;
		ServerClass* cls = e->GetNetworkable()->GetServerClass();
		if (cls == nullptr || std::strcmp(cls->GetName(), "CEmpTeam") != 0)
			return false;
		CBaseEntity* base = e->GetUnknown()->GetBaseEntity();
		if (base == nullptr)
			return false;
		if (cls != s_cachedTeamClass)
		{
			s_ticketsOffset = 0;
			s_teamNumOffset = 0;
			SendProp* prop = cls->m_pTable != nullptr ? UTIL_FindSendProp(cls->m_pTable, "tickets_balance") : nullptr;
			if (prop != nullptr && prop->GetType() == DPT_Float)
				UTIL_FindSendPropInfo(cls, "tickets_balance", &s_ticketsOffset);
			UTIL_FindSendPropInfo(cls, "m_iTeamNum", &s_teamNumOffset);
			s_cachedTeamClass = cls;
		}
		char* raw = reinterpret_cast<char*>(base);
		int number = -1;
		if (s_teamNumOffset != 0)
			number = *reinterpret_cast<const int*>(raw + s_teamNumOffset);
		else if (EmpiresBinaryOffsetsTrusted())
			number = *reinterpret_cast<const int*>(raw + 0x3a8);
		if (number != team)
			return false;
		unsigned ticketsOff = s_ticketsOffset;
		if (ticketsOff == 0 && EmpiresBinaryOffsetsTrusted())
			ticketsOff = 0x3cc;
		if (ticketsOff == 0)
			return false;
		float* ptr = reinterpret_cast<float*>(raw + ticketsOff);
		if (!std::isfinite(*ptr) || *ptr < 0.0f || *ptr >= 1.0e6f)
			return false;
		outEdict = e;
		outPtr = ptr;
		s_teamEdictIndex[team] = entIndex;
		return true;
	};
	if (s_teamEdictIndex[team] > gpGlobals->maxClients && tryCandidate(s_teamEdictIndex[team]))
		return true;
	s_teamEdictIndex[team] = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		if (tryCandidate(i))
			return true;
	return false;
}

bool ReadTeamTicketsBalance(int team, float& tickets)
{
	edict_t* e = nullptr;
	float* ptr = nullptr;
	if (!ResolveTeamTicketsPointer(team, e, ptr))
		return false;
	tickets = *ptr;
	return true;
}

bool ModifyTeamTicketsBalance(int team, float delta, float& before, float& after)
{
	edict_t* e = nullptr;
	float* ptr = nullptr;
	if (!ResolveTeamTicketsPointer(team, e, ptr))
		return false;
	before = *ptr;
	if (!std::isfinite(before) || before + delta < 0.0f)
		return false;
	after = before + delta;
	*ptr = after;
	e->m_fStateFlags |= FL_EDICT_CHANGED | FL_FULL_EDICT_CHANGED;
	return true;
}

int NonEngibotPlayersOnTeam(int team)
{
	if (engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return 0;
	int n = 0;
	for (int i = 1; i <= gpGlobals->maxClients; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree())
			continue;
		IPlayerInfo* info = playerinfomanager->GetPlayerInfo(e);
		if (info == nullptr || !info->IsConnected() || info->IsHLTV())
			continue;
		if (CBot* bot = CBots::getBotPointer(e); bot != nullptr && bot->isControlledTestOnly())
			continue;
		if (EmpiresIsEngibot(e))
			continue;
		if (CClassInterface::getTeam(e) == team)
			++n;
	}
	return n;
}

// Creates and registers one EngiBot on `team`. When `chargeResources` is true, deducts `cost`
// from the team's resource pool (kicking the newly created bot if deduction fails).
bool SpawnTrackedEngibot(int team, bool chargeResources, float cost,
	int& outSlot, int& outUserId, char* outName, std::size_t outNameSize, const char*& outReason)
{
	outSlot = -1;
	outUserId = -1;
	outReason = nullptr;
	EngibotTeam& t = s_engibots[team];
	const char* existingNames[kMaxEngibots] = {};
	int existingCount = 0;
	for (int i = 0; i < t.count && existingCount < kMaxEngibots; ++i)
	{
		edict_t* e = PlayerByUserId(t.userIds[i]);
		IPlayerInfo* info = e != nullptr && playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(e) : nullptr;
		existingNames[existingCount++] = (info != nullptr && info->GetName() != nullptr) ? info->GetName() : "";
	}
	char name[48];
	EmpiresEngibot::PickEngibotName(team, rcbot_empires_engibot_names.GetString(),
		existingNames, existingCount, name, sizeof(name));
	int slot = -1;
	if (!CBots::createBot("3", team == 2 ? "2" : "3", name, &slot) || slot < 0 ||
		CBots::getBot(slot) == nullptr || CBots::getBot(slot)->getEdict() == nullptr)
	{
		outReason = "create-failed";
		return false;
	}
	if (chargeResources && !EmpiresModifyTeamResources(team, -cost))
	{
		// Never hand out a free bought bot: take it back.
		char command[32];
		snprintf(command, sizeof(command), "kickid %d\n", engine->GetPlayerUserId(CBots::getBot(slot)->getEdict()));
		engine->ServerCommand(command);
		outReason = "pay-failed";
		return false;
	}
	const int userId = engine->GetPlayerUserId(CBots::getBot(slot)->getEdict());
	t.userIds[t.count] = userId;
	t.claim[t.count] = 0;
	t.claimUntil[t.count] = 0.0f;
	t.nextTick[t.count] = 0.0f;
	t.homeKnown[t.count] = false;
	t.turret[t.count] = EngibotTurretJob();
	t.wasAlive[t.count] = false;
	t.respawnGateUntil[t.count] = 0.0f;
	t.ticketState[t.count] = EmpiresEngibot::EngibotLifeTicketState();
	++t.count;
	outSlot = slot;
	outUserId = userId;
	if (outName != nullptr && outNameSize > 0)
		snprintf(outName, outNameSize, "%s", name);
	return true;
}

void TickEngibotTickets()
{
	if (engine == nullptr || gpGlobals == nullptr)
		return;
	const bool freeTickets = rcbot_empires_engibot_free_tickets.GetBool();
	for (int team = 2; team <= 3; ++team)
	{
		EngibotTeam& t = s_engibots[team];
		float ticketsNow = 0.0f;
		const bool ticketsNowKnown = ReadTeamTicketsBalance(team, ticketsNow);
		int triggeredUserIds[kMaxEngibots] = {};
		int triggeredCount = 0;
		for (int i = 0; i < t.count; ++i)
		{
			edict_t* e = PlayerByUserId(t.userIds[i]);
			const bool onOwnTeam = e != nullptr && !e->IsFree() && CClassInterface::getTeam(e) == team;
			int lifeState = -1;
			const bool lifeKnown = onOwnTeam && ReadPlayerLifeState(e, lifeState);
			if (EmpiresEngibot::ObserveEngibotRespawnTick(t.ticketState[i], onOwnTeam, lifeKnown, lifeState) &&
				triggeredCount < kMaxEngibots)
			{
				triggeredUserIds[triggeredCount++] = t.userIds[i];
			}
		}
		EmpiresEngibot::TicketRefundInput in;
		in.enabled = freeTickets;
		in.ticketsBeforeKnown = t.lastTicketsKnown;
		in.ticketsBefore = t.lastTickets;
		in.ticketsNowKnown = ticketsNowKnown;
		in.ticketsNow = ticketsNow;
		in.engibotRespawns = triggeredCount;
		const int refund = EmpiresEngibot::ComputeTeamTicketRefund(in);
		if (refund > 0)
		{
			float before = 0.0f;
			float after = 0.0f;
			if (ModifyTeamTicketsBalance(team, static_cast<float>(refund), before, after))
			{
				ticketsNow = after;
				RCBOT_DIAG("[RCBOT2] engibot ticket-refund team=%d userid=%d count=%d before=%.0f after=%.0f\n",
					team, triggeredUserIds[0], refund, before, after);
			}
		}
		t.lastTicketsKnown = ticketsNowKnown;
		t.lastTickets = ticketsNow;
	}
}

void TickEngibotStartSpawns(bool roundOver)
{
	if (engine == nullptr || gpGlobals == nullptr || playerinfomanager == nullptr)
		return;
	const float now = gpGlobals->curtime;
	if (now < s_nextStartSpawnTime)
		return;
	const int rawStart = rcbot_empires_engibot_start_count.GetInt();
	if (rawStart <= 0)
		return;
	const int limit = EmpiresEngibot::ClampEngibotLimit(rcbot_empires_engibot_limit.GetInt());
	const int target = EmpiresEngibot::ClampStartEngibotCount(rawStart, limit);
	if (target <= 0)
		return;
	const bool enabled = rcbot_empires_engibot.GetBool();
	const bool suppressed = CBots::automaticBotsSuppressed();
	const int maxHumans = rcbot_empires_engibot_max_humans.GetInt();
	const int humans = maxHumans > 0 ? ConnectedHumans() : 0;
	const bool waitForHumanTeam = rcbot_wait_for_human_team.GetBool();
	const int freeSlots = (std::max)(0, gpGlobals->maxClients - ConnectedClients());
	for (int team = 2; team <= 3; ++team)
	{
		EngibotTeam& t = s_engibots[team];
		if (t.count > 0)
			Prune(team);
		EmpiresEngibot::StartSpawnInput in;
		in.enabled = enabled;
		in.suppressed = suppressed;
		in.roundOver = roundOver;
		in.startCount = rawStart;
		in.limit = limit;
		in.maxHumans = maxHumans;
		in.connectedHumans = humans;
		in.waitForHumanTeam = waitForHumanTeam;
		in.nonEngibotPlayersOnTeam = waitForHumanTeam ? NonEngibotPlayersOnTeam(team) : 0;
		in.currentTeamEngibots = t.count;
		in.alreadyStartSpawned = t.startSpawned;
		in.freeServerSlots = freeSlots;
		if (EmpiresEngibot::ComputeStartEngibotSpawnsNeeded(in) <= 0)
			continue;
		int slot = -1;
		int userId = -1;
		char name[48] = {};
		const char* failReason = nullptr;
		if (SpawnTrackedEngibot(team, false, 0.0f, slot, userId, name, sizeof(name), failReason))
		{
			++t.startSpawned;
			RCBOT_DIAG("[RCBOT2] engibot start-spawn team=%d slot=%d userid=%d name=\"%s\" count=%d/%d start=%d/%d\n",
				team, slot, userId, name, t.count, limit, t.startSpawned, target);
			s_nextStartSpawnTime = now + 0.25f;
		}
		else
		{
			RCBOT_DIAG("[RCBOT2] engibot start-spawn-failed team=%d reason=%s count=%d/%d\n",
				team, failReason != nullptr ? failReason : "unknown", t.count, limit);
			s_nextStartSpawnTime = now + 2.0f;
		}
		break; // at most one fake-client creation per interval
	}
}
} // namespace

bool EmpiresIsEngibot(const edict_t* player)
{
	if (player == nullptr || engine == nullptr)
		return false;
	const int userId = engine->GetPlayerUserId(player);
	for (const EngibotTeam& t : s_engibots)
		for (int i = 0; i < t.count; ++i)
			if (t.userIds[i] == userId)
				return true;
	return false;
}

namespace
{
// Requests from player_say, handled in the next GameFrame. Creating the fake client and sending
// the reply inside the event (that is, inside the "say" command and every plugin's say/event
// hooks) crashed a community server with SourceMod (jump to NULL on "!buildengibot").
struct EngibotRequest
{
	int userId;
	bool test;
};
EngibotRequest s_requests[8];
int s_requestCount = 0;
float s_lastRequestTime[RCBOT_MAXPLAYERS + 1] = {};

void HandleEngibotRequest(edict_t* speaker, int speakerId, bool test);
} // namespace

// player_say (bot_events.cpp) and Hook_ClientCommand say/say_team (bot_plugin_meta.cpp).
// Only a human commander counts, a bot speaker only for the test command.
void EmpiresHandleEngibotChat(edict_t* speaker, const char* text)
{
	if (speaker == nullptr || engine == nullptr || gpGlobals == nullptr || !StartsWithCommand(text, "buildengibot"))
		return;
	const int speakerId = engine->GetPlayerUserId(speaker);
	const bool test = s_testSpeaker >= 0 && speakerId == s_testSpeaker;
	if (test)
		s_testSpeaker = -1;
	if ((!test && CBots::getBotPointer(speaker) != nullptr) || CBotGlobals::getCurrentMod() == nullptr ||
		CBotGlobals::getCurrentMod()->getBotType() != BOTTYPE_EMPIRES)
		return;
	const int speakerIndex = engine->IndexOfEdict(speaker);
	const float now = gpGlobals->curtime;
	if (speakerIndex > 0 && speakerIndex <= RCBOT_MAXPLAYERS &&
		now < s_lastRequestTime[speakerIndex] && s_lastRequestTime[speakerIndex] - now <= 0.5f)
		return; // deduplicate Hook_ClientCommand + player_say for the same chat message
	for (int i = 0; i < s_requestCount; ++i)
		if (s_requests[i].userId == speakerId)
			return; // already queued this frame
	if (speakerIndex > 0 && speakerIndex <= RCBOT_MAXPLAYERS)
		s_lastRequestTime[speakerIndex] = now + 0.5f;
	if (s_requestCount < static_cast<int>(sizeof(s_requests) / sizeof(s_requests[0])))
		s_requests[s_requestCount++] = {speakerId, test};
	RCBOT_DIAG("[RCBOT2] engibot request speaker=%d test=%d queued=%d\n", speakerId, test ? 1 : 0, s_requestCount);
}

namespace
{
void HandleEngibotRequest(edict_t* speaker, const int speakerId, const bool test)
{
	(void)test;
	const int team = CClassInterface::getTeam(speaker);
	const char* reason = nullptr;
	char reply[160];
	float before = -1.0f;
	const int limit = (std::max)(0, (std::min)(kMaxEngibots, rcbot_empires_engibot_limit.GetInt()));
	const float cost = (std::max)(0.0f, rcbot_empires_engibot_cost.GetFloat());
	const int maxHumans = rcbot_empires_engibot_max_humans.GetInt();
	EmpiresNativePlacement::ContextIdentity context;
	bool commander = false;
	if (team == 2 || team == 3)
		Prune(team);
	if (!rcbot_empires_engibot.GetBool())
		reason = "disabled";
	else if (maxHumans > 0 && ConnectedHumans() >= maxHumans)
		reason = "too-many-humans";
	else if (team != 2 && team != 3)
		reason = "no-team";
	else if (!EmpiresBinaryOffsetsTrusted())
		reason = "binary";
	else if (!EmpiresNativePlacement::CaptureContext(engine->IndexOfEdict(speaker), context) ||
		!EmpiresNativePlacement::ReadCommanderMode(context, commander) || !commander)
		reason = "not-commander";
	else if (s_engibots[team].count >= limit)
		reason = "limit";
	else if (ConnectedClients() >= gpGlobals->maxClients)
		reason = "server-full";
	else if (!EmpiresTeamResources(team, before) || before < cost)
		reason = "money";

	if (reason == nullptr)
	{
		int slot = -1;
		int userId = -1;
		char name[48] = {};
		if (SpawnTrackedEngibot(team, true, cost, slot, userId, name, sizeof(name), reason))
		{
			const EngibotTeam& t = s_engibots[team];
			float after = -1.0f;
			EmpiresTeamResources(team, after);
			RCBOT_DIAG("[RCBOT2] engibot buy team=%d speaker=%d cost=%.0f res_before=%.0f res_after=%.0f slot=%d userid=%d count=%d/%d\n",
				team, speakerId, cost, before, after, slot, userId, t.count, limit);
			snprintf(reply, sizeof(reply), "EngiBot ready (%d/%d), -%.0f resources", t.count, limit, cost);
			Reply(speaker, reply);
			return;
		}
	}
	RCBOT_DIAG("[RCBOT2] engibot refuse team=%d speaker=%d reason=%s count=%d limit=%d cost=%.0f res=%.0f\n", team,
		speakerId, reason, team == 2 || team == 3 ? s_engibots[team].count : 0, limit, cost, before);
	if (std::strcmp(reason, "limit") == 0)
		snprintf(reply, sizeof(reply), "EngiBot limit reached (%d/%d)", limit, limit);
	else if (std::strcmp(reason, "money") == 0)
		snprintf(reply, sizeof(reply), "Not enough resources for an EngiBot (%.0f needed)", cost);
	else if (std::strcmp(reason, "not-commander") == 0)
		snprintf(reply, sizeof(reply), "Only the commander can build an EngiBot");
	else if (std::strcmp(reason, "server-full") == 0)
		snprintf(reply, sizeof(reply), "Server is full, no slot for an EngiBot");
	else if (std::strcmp(reason, "disabled") == 0)
		snprintf(reply, sizeof(reply), "EngiBots are disabled on this server");
	else if (std::strcmp(reason, "too-many-humans") == 0)
		snprintf(reply, sizeof(reply), "EngiBots are disabled with %d+ human players", maxHumans);
	else
		snprintf(reply, sizeof(reply), "Could not build an EngiBot (%s)", reason);
	Reply(speaker, reply);
}
} // namespace

// New map: the fake clients stay connected across changelevel; EngiBots belong to one match.
extern int g_empiresTestHumanCommanderTeam;
void EmpiresEngibotLevelReset()
{
	for (EngibotTeam& t : s_engibots)
	{
		for (int i = 0; i < t.count; ++i)
		{
			char command[32];
			snprintf(command, sizeof(command), "kickid %d\n", t.userIds[i]);
			if (engine != nullptr)
				engine->ServerCommand(command);
			RCBOT_DIAG("[RCBOT2] engibot kick userid=%d reason=level-reset\n", t.userIds[i]);
		}
		t.count = 0;
		t.startSpawned = 0;
		t.lastTicketsKnown = false;
		t.lastTickets = 0.0f;
	}
	for (int& idx : s_teamEdictIndex)
		idx = 0;
	s_nextStartSpawnTime = 0.0f;
	s_lastFrameCurtime = 0.0f;
	s_lastGamePhase = -1;
	s_testSpeaker = -1;
	s_requestCount = 0;
	g_empiresTestHumanCommanderTeam = 0;
}

void EmpiresEngibotRoundReset()
{
	for (EngibotTeam& t : s_engibots)
	{
		t.startSpawned = 0;
		t.lastTicketsKnown = false;
		t.lastTickets = 0.0f;
	}
	s_nextStartSpawnTime = 0.0f;
}

void EmpiresOnEngibotSpawnEvent(edict_t* player)
{
	if (player == nullptr || player->IsFree() || engine == nullptr)
		return;
	const int userId = engine->GetPlayerUserId(player);
	const int curTeam = CClassInterface::getTeam(player);
	if (curTeam != 2 && curTeam != 3)
		return;
	EngibotTeam& t = s_engibots[curTeam];
	for (int i = 0; i < t.count; ++i)
	{
		if (t.userIds[i] == userId)
		{
			t.ticketState[i].spawnEventSeen = true;
			return;
		}
	}
}

// Test only (rcbotd empires_test_engibot <speaker userid>): the speaker says /buildengibot in
// the real chat (player_say fires), as if a human commander typed it.
bool EmpiresTestEngibotChat(int speakerUserId, char prefix)
{
	edict_t* speaker = PlayerByUserId(speakerUserId);
	if (speaker == nullptr || helpers == nullptr)
		return false;
	s_testSpeaker = speakerUserId;
	char command[40];
	snprintf(command, sizeof(command), "say %cbuildengibot\n", prefix == '!' ? '!' : '/');
	helpers->ClientCommand(speaker, command);
	return true;
}

namespace
{
bool Entry(int userId, int& team, int& index)
{
	for (team = 0; team < 4; ++team)
		for (index = 0; index < s_engibots[team].count; ++index)
			if (s_engibots[team].userIds[index] == userId)
				return true;
	return false;
}

edict_t* TeamCommanderVehicle(int team)
{
	const char* cvClass = team == 2 ? "emp_nf_commander" : "emp_imp_commander";
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr && std::strcmp(e->GetClassName(), cvClass) == 0)
			return e;
	}
	return nullptr;
}
} // namespace

// Vehicle repair calls (bot_empires_vehicle.cpp): an EngiBot answers only inside its base leash.
bool EmpiresEngibotWithinLeash(const edict_t* player, const Vector& at)
{
	int team = 0, index = 0;
	if (player == nullptr || engine == nullptr || !Entry(engine->GetPlayerUserId(player), team, index))
		return true;
	const EngibotTeam& t = s_engibots[team];
	edict_t* cv = TeamCommanderVehicle(team);
	if (cv == nullptr && !t.homeKnown[index])
		return false;
	const Vector anchor = cv != nullptr ? CBotGlobals::entityOrigin(cv) : t.home[index];
	return (at - anchor).Length2D() <= (std::max)(500.0f, rcbot_empires_engibot_leash.GetFloat());
}

// Wave 3 (Task 2): True when there is any unfinished or damaged non-recycling own building
// within the EngiBot's base leash (used to cap unsolicited CV auto-repair at 90% when busy).
bool CBotEmpires::empiresEngibotHasPendingBuildingWork(int team) const
{
	if (m_pEdict == nullptr || engine == nullptr || gpGlobals == nullptr)
		return false;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
			std::strncmp(e->GetClassName(), "emp_building_", 13) != 0 ||
			std::strcmp(e->GetClassName(), "emp_building_vehicle_physbox") == 0 ||
			CClassInterface::getTeam(e) != team)
			continue;
		if (!EmpiresEngibotWithinLeash(m_pEdict, CBotGlobals::entityOrigin(e)))
			continue;
		bool recycling = false;
		if (readEmpiresEntityBoolProperty(e, "m_bRecycling", recycling) && recycling)
			continue;
		int health = -1, maxHealth = -1;
		if (readEmpiresEntityIntProperty(e, "m_iHealth", health) &&
			readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth) &&
			maxHealth > 0 && health > 0 && health < maxHealth)
			return true;
	}
	return false;
}

bool EmpiresEngibotHasPendingBuildingWork(const CBotEmpires* bot, int team)
{
	return bot != nullptr && bot->empiresEngibotHasPendingBuildingWork(team);
}

// Wave 3 (Task 6): EngiBot recycling/deconstruction on Commander Attack-Target order (order == 3).
// - Enemy structures/walls: deconstruct with Engineer kit PrimaryAttack (handleEmpiresWallDeconstruct).
// - Friendly structures/deployables (e.g. own turrets/walls/crates): walk within kit reach, aim,
//   and send emp_eng_recycle.
// - Vehicle carcasses (m_iCarcassHealth > 0): deconstruct with Engineer kit PrimaryAttack.
bool CBotEmpires::tickEngibotRecycleOrder(const int team, const int order, const int targetEnt)
{
	if (order != 3 || targetEnt <= 0 || gpGlobals == nullptr || engine == nullptr ||
		targetEnt >= gpGlobals->maxEntities)
		return false;
	edict_t* target = engine->PEntityOfEntIndex(targetEnt);
	if (target == nullptr || target->IsFree() || target->GetClassName() == nullptr)
		return false;

	const char* cls = target->GetClassName();
	const int enemyTeam = team == 2 ? 3 : 2;
	int targetTeam = CClassInterface::getTeam(target);
	if (targetTeam != 2 && targetTeam != 3)
		readEmpiresEntityIntProperty(target, "m_iTeamNum", targetTeam);

	// 1. Vehicle carcass / wreck (friendly OR enemy): deconstruct with kit PrimaryAttack.
	int carcassHp = 0;
	if (std::strcmp(cls, "emp_vehicle") == 0 && !EmpiresVehicleAlive(this, target) &&
		readEmpiresEntityIntProperty(target, "m_iCarcassHealth", carcassHp) && carcassHp > 0)
	{
		const Vector eye = getEyePosition();
		Vector kitAim = CBotGlobals::worldCenter(target);
		const bool inReach = findEmpiresKitAim(target, eye, kitAim, false);
		if (!inReach)
		{
			const float dist2D = (CBotGlobals::entityOrigin(target) - getOrigin()).Length2D();
			if (dist2D >= 220.0f)
				return false; // let navmesh walk around buildings/obstacles to the wreck
			setMoveTo(CBotGlobals::entityOrigin(target));
			return true;
		}
		stopMoving();
		const char* kit = team == 2 ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
		const edict_t* curWep = CClassInterface::getCurrentWeapon(m_pEdict);
		const bool kitActive = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
			std::strcmp(curWep->GetClassName(), kit) == 0;
		if (!kitActive)
			selectWeaponName(kit);
		int buildItem = 0;
		if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerBuildItem", buildItem) && buildItem != 0 && helpers != nullptr)
			helpers->ClientCommand(m_pEdict, "engSelect 0\n");
		setLookVector(kitAim);
		setLookAtTask(LOOK_VECTOR, 0.25f);
		if (kitActive && buildItem == 0 &&
			EmpiresTeamDirector::EngibotBuildDutyActive(gpGlobals->curtime, rcbot_empires_engibot_build_rate.GetFloat()))
		{
			releaseCompetingEmpiresEngineerModes(EmpiresActionOwner::WRECK_DECONSTRUCT, "engibot-wreck");
			primaryAttack(true, 0.25f);
			m_bWreckClearAttacking = true;
		}
		return true;
	}

	// 2. Enemy structure/wall: use the standard Engineer deconstruct handler.
	if (targetTeam == enemyTeam)
	{
		if (handleEmpiresWallDeconstruct())
			return true;
		return false;
	}

	// 3. Friendly deployable / structure ordered to recycle (own turret, wall, crate, camera, radar).
	const bool isDeployable = std::strncmp(cls, "emp_eng_", 8) == 0 ||
		(std::strncmp(cls, "emp_building_", 13) == 0 && std::strstr(cls, "turret") != nullptr);
	if (targetTeam == team && isDeployable)
	{
		const Vector eye = getEyePosition();
		Vector aim = CBotGlobals::worldCenter(target);
		const bool inReach = findEmpiresKitAim(target, eye, aim, false);
		if (!inReach)
		{
			if ((CBotGlobals::entityOrigin(target) - getOrigin()).Length2D() < 260.0f)
				setMoveTo(CBotGlobals::entityOrigin(target));
			return false; // let Commander order navigation walk closer first
		}
		stopMoving();
		const char* kit = team == 2 ? "weapon_emp_nf_engineer_kit" : "weapon_emp_imp_engineer_kit";
		const edict_t* curWep = CClassInterface::getCurrentWeapon(m_pEdict);
		const bool kitActive = curWep != nullptr && !curWep->IsFree() && curWep->GetClassName() != nullptr &&
			std::strcmp(curWep->GetClassName(), kit) == 0;
		if (!kitActive)
		{
			selectWeaponName(kit);
			return true;
		}
		setLookVector(aim);
		setLookAtTask(LOOK_VECTOR, 0.3f);
		static float s_nextRecycleCmd[RCBOT_MAXPLAYERS + 1] = {};
		const int selfIdx = engine->IndexOfEdict(m_pEdict);
		if (helpers != nullptr && selfIdx > 0 && selfIdx <= RCBOT_MAXPLAYERS &&
			(gpGlobals->curtime >= s_nextRecycleCmd[selfIdx] || s_nextRecycleCmd[selfIdx] > gpGlobals->curtime + 5.0f))
		{
			s_nextRecycleCmd[selfIdx] = gpGlobals->curtime + 1.0f;
			helpers->ClientCommand(m_pEdict, "emp_eng_recycle\n");
			RCBOT_DIAG("[RCBOT2] engibot recycle userid=%d target=%d class=%s kind=deployable\n",
				engine->GetPlayerUserId(m_pEdict), targetEnt, cls);
		}
		return true;
	}
	return false;
}

// Called from the idle branch of the Empires task dispatch instead of capture, squad, roam and
// refinery turrets: an EngiBot works only inside the leash around its base (team CV, else its
// first spawn). It takes the nearest damaged or unfinished own building there (claim: one
// EngiBot per building) through the normal build assignment, else walks back home.
bool CBotEmpires::tickEmpiresEngibot()
{
	if (engine == nullptr || gpGlobals == nullptr || m_pEdict == nullptr || !isAlive())
		return false;
	int team = 0, index = 0;
	if (!Entry(engine->GetPlayerUserId(m_pEdict), team, index))
		return false;
	EngibotTeam& t = s_engibots[team];
	const float now = gpGlobals->curtime;
	const int userId = t.userIds[index];
	if (!t.homeKnown[index])
	{
		t.home[index] = getOrigin();
		t.homeKnown[index] = true;
	}
	if (m_iBuildAssignStage != 0)
	{
		t.claimUntil[index] = now + 3.0f;
		return true; // the assignment drives the bot
	}
	if (m_iAmmoCrateStage != 0)
		return true; // an ammo call at the base drives the bot (handleEmpiresAmmoRequest)
	int order = 0;
	if (!readEmpiresIntProperty(m_pEdict, "m_iCommandType", order))
		order = 0;
	int hOrderType = 0, hOrderEnt = 0;
	Vector hOrderPos = vec3_origin;
	const bool strictOrder = hasActiveHumanCommanderOrder(&hOrderType, &hOrderEnt, &hOrderPos);
	const bool moveAnchor = hasActiveEmpiresMoveAnchor();

	// Wave 3 (Task 6): Explicit commander orders to EngiBots must never be overridden by CV-leash
	// or base auto-repair!
	// - Move (1): let Commander Move walk straight to destination (do not pull back or auto-repair base).
	if (order == 1 || (strictOrder && hOrderType == EmpiresPriority::kOrderMove))
		return true;
	// - Move anchor active after arriving at a Move order: work locally at destination, no CV leash.
	if (moveAnchor)
	{
		handleEmpiresMoveAnchorHold();
		return true;
	}
	// - Attack-Location (2): turret order owns the EngiBot until placed/done; no CV auto-repair while en route.
	if (tickEngibotTurretOrder(t.turret[index], team, order))
		return true;
	if (order == 2 && m_bEmpiresCommanderMoveRouteIssued && !m_bEmpiresCommanderMoveFinished)
		return true;
	// - Attack-Target (3): recycle/deconstruct ordered enemy structure, wreck, or own deployable.
	if (order == 3 || (strictOrder && hOrderType == EmpiresPriority::kOrderAttackTarget))
	{
		const int recycleEnt = hOrderEnt > 0 ? hOrderEnt : readEmpiresGuardTargetIndex();
		tickEngibotRecycleOrder(team, 3, recycleEnt);
		return true;
	}
	if (now < t.nextTick[index])
		return true;
	t.nextTick[index] = now + 2.0f;

	edict_t* cv = TeamCommanderVehicle(team);
	// Guard order (4) anchors at the guarded target/location (500 HU leash), Attack-Location (2)
	// anchors at the ordered spot (450 HU leash); otherwise anchor at base CV / spawn.
	const bool atAttackOrder = order == 2 && m_bEmpiresCommanderMoveRouteIssued;
	const bool atGuardOrder = (order == 4 && m_bEmpiresCommanderMoveRouteIssued) ||
		(strictOrder && hOrderType == EmpiresPriority::kOrderGuard);
	const Vector guardAnchor = (strictOrder && hOrderType == EmpiresPriority::kOrderGuard)
		? hOrderPos : m_vEmpiresCommanderMoveTarget;
	const Vector anchor = atAttackOrder ? m_vEmpiresCommanderMoveTarget
		: (atGuardOrder ? guardAnchor : (cv != nullptr ? CBotGlobals::entityOrigin(cv) : t.home[index]));
	const float guardLeash = atGuardOrder
		? EmpiresPriority::LeashProfileForGuardTarget(classifyEmpiresGuardTarget(hOrderEnt)).combatLeashRadius
		: EmpiresPriority::kGuardLeashRadius;
	const float leash = atAttackOrder ? 450.0f
		: (atGuardOrder ? guardLeash : (std::max)(500.0f, rcbot_empires_engibot_leash.GetFloat()));
	const Vector origin = getOrigin();

	// Buildings the other EngiBots work on. The claim alone expired while one was building (the
	// tick does not run during build-assign), so both took the same building and spot (human test
	// 15.11., run 20261115-125702: radar 523 and VF 536 by both).
	std::vector<edict_t*> busy;
	for (int k = 0; k < t.count; ++k)
		if (edict_t* other = k != index ? PlayerByUserId(t.userIds[k]) : nullptr; other != nullptr)
			if (CBot* bot = CBots::getBotPointer(other); bot != nullptr)
			{
				CBotEmpires* e = static_cast<CBotEmpires*>(bot);
				if (e->m_iBuildAssignStage != 0 && e->m_hBuildAssignBuilding.get() != nullptr)
					busy.push_back(e->m_hBuildAssignBuilding.get());
			}
	edict_t* best = nullptr;
	float bestDist = 1.0e9f;
	int bestHealth = 0, bestMax = 0;
	edict_t* shared = nullptr; // taken by another EngiBot: help only when nothing else is open
	float sharedDist = 1.0e9f;
	int sharedHealth = 0, sharedMax = 0;
	for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
	{
		edict_t* e = engine->PEntityOfEntIndex(i);
		if (e == nullptr || e->IsFree() || e->GetClassName() == nullptr ||
			std::strncmp(e->GetClassName(), "emp_building_", 13) != 0 ||
			std::strcmp(e->GetClassName(), "emp_building_vehicle_physbox") == 0 ||
			CClassInterface::getTeam(e) != team)
			continue;
		// Never try to repair a building that the commander is actively recycling (m_bRecycling == 1).
		bool recycling = false;
		if (readEmpiresEntityBoolProperty(e, "m_bRecycling", recycling) && recycling)
			continue;
		const Vector at = CBotGlobals::entityOrigin(e);
		if ((at - anchor).Length2D() > leash)
			continue;
		int health = -1, maxHealth = -1;
		if (!readEmpiresEntityIntProperty(e, "m_iHealth", health) || !readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth) ||
			maxHealth <= 0 || health <= 0 || health >= maxHealth)
			continue;
		bool taken = std::find(busy.begin(), busy.end(), e) != busy.end();
		for (int k = 0; k < t.count && !taken; ++k)
			taken = k != index && t.claim[k] == i && now <= t.claimUntil[k];
		const float d = (at - origin).Length2D();
		if (taken && d < sharedDist)
		{
			shared = e;
			sharedDist = d;
			sharedHealth = health;
			sharedMax = maxHealth;
		}
		if (taken || d >= bestDist)
			continue;
		best = e;
		bestDist = d;
		bestHealth = health;
		bestMax = maxHealth;
	}
	if (best == nullptr && shared != nullptr)
	{
		best = shared;
		bestDist = sharedDist;
		bestHealth = sharedHealth;
		bestMax = sharedMax;
	}
	if (best != nullptr)
	{
		const int bi = engine->IndexOfEdict(best);
		const bool started = requestEmpiresBuildAssignment(best);
		if (started || t.claim[index] != bi)
			RCBOT_DIAG("[RCBOT2] engibot repair userid=%d target=%d class=%s health=%d/%d dist=%.0f started=%d\n", userId, bi,
				best->GetClassName(), bestHealth, bestMax, bestDist, started ? 1 : 0);
		t.claim[index] = bi;
		t.claimUntil[index] = now + 3.0f;
		if (started)
			return true;
	}
	else
		t.claim[index] = 0;

	// Wave 3 (Task 6): When idle in base without an active commander order, recycle nearby vehicle
	// carcasses / wrecks inside the base leash (refunds team resources & clears VF bay).
	if (!strictOrder && order == 0 && handleEmpiresWreckDeconstruct())
		return true;

	const float home = (origin - anchor).Length2D();
	// Any active commander order (1=Move, 2=Attack, 3=Attack-Target, 4=Guard) suppresses CV-leash pull.
	if (!strictOrder && order == 0 && home > leash * 0.6f && (m_pSchedules == nullptr || m_pSchedules->isEmpty()))
	{
		// Wait 900 out, each EngiBot on its own side: standing next to the CV blocked the
		// commander's building spots (run 20261115-030313: barracks 36/36 invalid, both at 328).
		Vector toBot = origin - anchor;
		toBot.z = 0.0f;
		Vector dir = toBot.Length() > 1.0f ? toBot.Normalized() : Vector(1, 0, 0);
		const float turn = 1.2f * static_cast<float>(index);
		dir = Vector(dir.x * std::cos(turn) - dir.y * std::sin(turn), dir.x * std::sin(turn) + dir.y * std::cos(turn), 0.0f);
		Vector spot = anchor + dir * 900.0f;
		Vector onMesh;
		if (RCBotNavMesh::ClosestPointOnMesh(spot, 400.0f, onMesh))
			spot = onMesh;
		if (m_bEmpiresNavGoalActive)
			endEmpiresNavmeshGoal("drop", "engibot-home", 0.0f);
		if (!requestNavigation(spot, RCBotNavigation::NavigationPolicy::NAVMESH_ONLY, 0))
			setMoveTo(spot);
		t.nextTick[index] = now + 5.0f;
		RCBOT_DIAG("[RCBOT2] engibot home userid=%d dist=%.0f anchor=%s\n", userId, home, cv != nullptr ? "cv" : "spawn");
	}
	return true;
}

namespace
{
bool GroundUnder(const Vector& p, Vector& ground)
{
	if (enginetrace == nullptr)
		return false;
	CTraceFilterWorldOnly filter;
	trace_t hit;
	Ray_t ray;
	ray.Init(p + Vector(0, 0, 60), p - Vector(0, 0, 200));
	enginetrace->TraceRay(ray, MASK_PLAYERSOLID_BRUSHONLY, &filter, &hit);
	if (hit.fraction >= 1.0f || hit.startsolid)
		return false;
	ground = hit.endpos;
	return true;
}

} // namespace

bool EmpiresFrontYaw(const Vector& at, int team, float& yaw); // bot_empires_commander_economy.cpp

// Commander "Attack location" to an EngiBot = build a turret there (community: turrets only on
// the commander's order). Returns true while the turret work owns the bot.
bool CBotEmpires::tickEngibotTurretOrder(EngibotTurretJob& job, const int team, const int order)
{
	const float now = gpGlobals->curtime;
	const int userId = engine->GetPlayerUserId(m_pEdict);
	if (order != 2 || m_iEmpiresCommanderOrderType != 2 || !m_bEmpiresCommanderMoveRouteIssued)
	{
		if (job.stage != 0 && job.stage != 4)
			RCBOT_DIAG("[RCBOT2] engibot turret end userid=%d reason=order-changed order=%d stage=%d\n", userId, order, job.stage);
		if (order != 2)
			job = EngibotTurretJob();
		return job.stage == 2 && isEmpiresEngineerBuildActionActive();
	}
	const Vector target = m_vEmpiresCommanderMoveTarget;
	if (job.stage == 0 || (job.order - target).Length2D() > 200.0f)
	{
		job = EngibotTurretJob();
		job.stage = 1;
		job.order = target;
		RCBOT_DIAG("[RCBOT2] engibot turret order userid=%d target=(%.0f %.0f %.0f) dist=%.0f\n", userId, target.x, target.y,
			target.z, (getOrigin() - target).Length2D());
	}
	char name[64];
	snprintf(name, sizeof(name), "%s", m_pPlayerInfo != nullptr && m_pPlayerInfo->GetName() != nullptr ? m_pPlayerInfo->GetName() : "EngiBot");
	char text[128];
	// Message on the screen of the team's human commander (whoever gave the order).
	auto notify = [this, team](const char* message)
	{
		for (int i = 1; i <= gpGlobals->maxClients; ++i)
		{
			edict_t* p = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = p != nullptr && !p->IsFree() && playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(p) : nullptr;
			bool commander = false;
			if (info != nullptr && info->IsConnected() && !info->IsFakeClient() && CClassInterface::getTeam(p) == team &&
				CEmpiresMod::readCommanderFlag(p, commander) && commander)
				RCBotPluginMeta::HudTextMessage(p, message);
		}
	};
	if (job.stage == 1)
	{
		if (m_bEmpiresCommanderMoveFailed)
		{
			job.stage = 4;
			RCBOT_DIAG("[RCBOT2] engibot turret failed userid=%d reason=unreachable\n", userId);
			snprintf(text, sizeof(text), "%s: cannot reach that spot for a turret", name);
			notify(text);
			return false;
		}
		if (!m_bEmpiresCommanderMoveFinished || (getOrigin() - target).Length2D() > 250.0f)
			return false; // the order consumer walks it there
		if (now < job.next)
			return true; // between tries: no base repair in between (expert review 15.11.)
		if (isEmpiresEngineerBuildActionActive())
			return true;
		int built = -1, allotted = -1;
		if (readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsBuilt", built) &&
			readEmpiresDebugIntProperty(m_pEdict, "m_iEngineerTurretsAllotted", allotted) && allotted >= 0 && built >= allotted)
		{
			job.stage = 4;
			RCBOT_DIAG("[RCBOT2] engibot turret failed userid=%d reason=limit built=%d allotted=%d\n", userId, built, allotted);
			snprintf(text, sizeof(text), "%s: turret limit reached (%d/%d)", name, built, allotted);
			notify(text);
			return false;
		}
		// Face the enemy: the front direction at the spot, else the enemy CV, else away from the own CV.
		float yaw = 0.0f;
		const Vector origin = getOrigin();
		if (!EmpiresFrontYaw(origin, team, yaw))
		{
			edict_t* enemyCv = TeamCommanderVehicle(team == 2 ? 3 : 2);
			edict_t* ownCv = TeamCommanderVehicle(team);
			const Vector to = enemyCv != nullptr ? CBotGlobals::entityOrigin(enemyCv) - origin :
				(ownCv != nullptr ? origin - CBotGlobals::entityOrigin(ownCv) : Vector(1, 0, 0));
			yaw = std::atan2(to.y, to.x) * 180.0f / 3.14159265f;
		}
		static const float kTurn[] = {0.0f, 45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f};
		yaw += kTurn[job.tries % 8];
		const float r = yaw * 3.14159265f / 180.0f;
		Vector place = origin + Vector(std::cos(r), std::sin(r), 0.0f) * 60.0f;
		Vector ground;
		if (GroundUnder(place, ground))
			place = ground;
		cancelNavigationAttempt("engibot-turret-place");
		if (requestEmpiresEngineerBuildOnce(-1, &place, false))
		{
			job.stage = 2;
			job.stand = origin;
			RCBOT_DIAG("[RCBOT2] engibot turret place userid=%d try=%d yaw=%.0f target=(%.0f %.0f %.0f)\n", userId, job.tries, yaw,
				place.x, place.y, place.z);
			return true;
		}
		job.next = now + 1.0f;
		if (++job.tries >= 8)
		{
			job.stage = 4;
			RCBOT_DIAG("[RCBOT2] engibot turret failed userid=%d reason=build-rejected\n", userId);
			snprintf(text, sizeof(text), "%s: no room for a turret here", name);
			notify(text);
		}
		return false;
	}
	if (job.stage == 2)
	{
		if (isEmpiresEngineerBuildActionActive())
			return true;
		// The build action reports the new building; the distance search is only the fallback (an
		// older damaged turret nearby would be taken first, expert review 15.11.).
		edict_t* turret = nullptr;
		if (m_iEmpiresEngineerBuildActionResultIndex > 0)
			if (edict_t* e = engine->PEntityOfEntIndex(m_iEmpiresEngineerBuildActionResultIndex);
				e != nullptr && !e->IsFree() && e->GetClassName() != nullptr && std::strstr(e->GetClassName(), "turret") != nullptr)
				turret = e;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && turret == nullptr; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			int health = -1, maxHealth = -1;
			if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr && std::strncmp(e->GetClassName(), "emp_building_", 13) == 0 &&
				std::strstr(e->GetClassName(), "turret") != nullptr && CClassInterface::getTeam(e) == team &&
				(CBotGlobals::entityOrigin(e) - job.stand).Length2D() < 250.0f &&
				readEmpiresEntityIntProperty(e, "m_iHealth", health) && readEmpiresEntityIntProperty(e, "m_iMaxHealth", maxHealth) &&
				health < maxHealth)
				turret = e;
		}
		RCBOT_DIAG("[RCBOT2] engibot turret %s userid=%d try=%d turret=%d\n", turret != nullptr ? "placed" : "not-placed", userId,
			job.tries, turret != nullptr ? engine->IndexOfEdict(turret) : -1);
		if (turret == nullptr)
		{
			job.stage = ++job.tries >= 8 ? 4 : 1;
			job.next = now + 1.0f;
			if (job.stage == 4)
			{
				snprintf(text, sizeof(text), "%s: no room for a turret here", name);
				notify(text);
			}
			return false;
		}
		job.turret = engine->IndexOfEdict(turret);
		job.stage = 3;
		job.next = 0.0f;
		snprintf(text, sizeof(text), "%s: building a turret", name);
		notify(text);
	}
	if (job.stage == 3)
	{
		edict_t* turret = engine->PEntityOfEntIndex(job.turret);
		int health = -1, maxHealth = -1;
		const bool alive = turret != nullptr && !turret->IsFree() && turret->GetClassName() != nullptr &&
			std::strstr(turret->GetClassName(), "turret") != nullptr && CClassInterface::getTeam(turret) == team &&
			readEmpiresEntityIntProperty(turret, "m_iHealth", health) &&
			readEmpiresEntityIntProperty(turret, "m_iMaxHealth", maxHealth) && maxHealth > 0;
		if (!alive || health >= maxHealth)
		{
			job.stage = 4;
			RCBOT_DIAG("[RCBOT2] engibot turret %s userid=%d turret=%d health=%d/%d\n", alive ? "complete" : "gone", userId, job.turret,
				health, maxHealth);
			if (alive)
			{
				snprintf(text, sizeof(text), "%s: turret ready", name);
				notify(text);
			}
			return false;
		}
		if (now >= job.next)
		{
			job.next = now + 2.0f;
			if (requestEmpiresBuildAssignment(turret))
				return true;
			if (++job.tries >= 16)
			{
				job.stage = 4;
				RCBOT_DIAG("[RCBOT2] engibot turret unfinished userid=%d turret=%d health=%d/%d reason=assign-rejected\n", userId,
					job.turret, health, maxHealth);
				return false;
			}
		}
		return true; // holds the bot until the turret is full or given up
	}
	return false;
}

void EmpiresEngibotTickTickets()
{
	const bool empiresRunning = CBotGlobals::IsMapRunning() && CBotGlobals::getCurrentMod() != nullptr &&
		CBotGlobals::getCurrentMod()->getBotType() == BOTTYPE_EMPIRES;
	if (!empiresRunning || gpGlobals == nullptr)
		return;
	const float now = gpGlobals->curtime;
	if (s_lastFrameCurtime > now + 5.0f)
	{
		s_nextStartSpawnTime = 0.0f;
		for (EngibotTeam& t : s_engibots)
			t.lastTicketsKnown = false;
	}
	s_lastFrameCurtime = now;
	int gamePhase = -1;
	EmpiresIsMatchLive(&gamePhase, nullptr);
	if (s_lastGamePhase >= 7 && gamePhase >= 0 && gamePhase < 7)
		EmpiresEngibotRoundReset();
	if (gamePhase >= 0)
		s_lastGamePhase = gamePhase;
	// Refund tickets immediately after CServerGameDLL::GameFrame, before CBots::botThink() can
	// mutate m_lifeState via synchronous ClientCommands (e.g. changeclass / kill).
	TickEngibotTickets();
}

// Every 10 s from the plugin frame: drop EngiBots that left or switched team, and log each
// one's distance to its anchor (diagnosis).
void EmpiresEngibotFrame()
{
	const bool empiresRunning = CBotGlobals::IsMapRunning() && CBotGlobals::getCurrentMod() != nullptr &&
		CBotGlobals::getCurrentMod()->getBotType() == BOTTYPE_EMPIRES;
	int gamePhase = -1;
	if (empiresRunning)
		EmpiresIsMatchLive(&gamePhase, nullptr);
	// Chat requests from the last frames, now outside any event/command hook.
	const int requests = s_requestCount;
	s_requestCount = 0;
	for (int i = 0; i < requests && engine != nullptr && gpGlobals != nullptr; ++i)
		if (edict_t* speaker = PlayerByUserId(s_requests[i].userId); speaker != nullptr)
			HandleEngibotRequest(speaker, s_requests[i].userId, s_requests[i].test);
	const int maxHumans = rcbot_empires_engibot_max_humans.GetInt();
	const char* kickReason = nullptr;
	if (!rcbot_empires_engibot.GetBool())
		kickReason = "disabled";
	else if (maxHumans > 0 && (s_engibots[2].count > 0 || s_engibots[3].count > 0) && ConnectedHumans() >= maxHumans)
		kickReason = "too-many-humans";
	if (kickReason != nullptr && engine != nullptr)
	{
		for (int team = 2; team <= 3; ++team)
		{
			EngibotTeam& t = s_engibots[team];
			for (int i = 0; i < t.count; ++i)
			{
				char command[32];
				snprintf(command, sizeof(command), "kickid %d\n", t.userIds[i]);
				engine->ServerCommand(command);
				RCBOT_DIAG("[RCBOT2] engibot kick userid=%d team=%d reason=%s\n", t.userIds[i], team, kickReason);
			}
			t.count = 0;
		}
	}
	if (empiresRunning)
		TickEngibotStartSpawns(gamePhase >= 7);
	// Wave 3 (Task 6): Custom EngiBot respawn delay (rcbot_empires_engibot_respawn_time >= 0).
	const float customRespawn = rcbot_empires_engibot_respawn_time.GetFloat();
	if (customRespawn >= 0.0f && engine != nullptr && gpGlobals != nullptr)
	{
		const float now = gpGlobals->curtime;
		for (int team = 2; team <= 3; ++team)
		{
			EngibotTeam& t = s_engibots[team];
			for (int i = 0; i < t.count; ++i)
			{
				edict_t* e = PlayerByUserId(t.userIds[i]);
				if (e == nullptr || e->IsFree())
					continue;
				const bool alive = CBotGlobals::entityIsAlive(e) && !EmpiresPlayerLifeStateDead(e);
				if (t.wasAlive[i] && !alive)
				{
					t.respawnGateUntil[i] = now + customRespawn;
					SetEmpiresRespawnGate(e, t.respawnGateUntil[i]);
					e->m_fStateFlags |= FL_EDICT_CHANGED;
					RCBOT_DIAG("[RCBOT2] engibot respawn-gate userid=%d team=%d delay=%.1f\n",
						t.userIds[i], team, customRespawn);
				}
				else if (!alive && t.respawnGateUntil[i] > 0.0f)
				{
					const float targetTime = now >= t.respawnGateUntil[i] ? (now - 0.1f) : t.respawnGateUntil[i];
					SetEmpiresRespawnGate(e, targetTime);
				}
				else if (alive)
					t.respawnGateUntil[i] = 0.0f;
				t.wasAlive[i] = alive;
			}
		}
	}
	static float s_next = 0.0f;
	if (gpGlobals != nullptr && s_next - gpGlobals->curtime > 10.0f)
		s_next = 0.0f; // new map: curtime restarted (expert 15.11.)
	if (gpGlobals == nullptr || engine == nullptr || gpGlobals->curtime < s_next)
		return;
	s_next = gpGlobals->curtime + 10.0f;
	// Bots created without a team are named "Bot <n>"; once they play, they get a name from their
	// faction's list ("[AI] M. Berg"), again after a team switch (user 2026-11-15, 2026-11-26).
	for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
	{
		CBot* bot = CBots::getBot(slot);
		if (CBotGlobals::IsMapRunning() && bot != nullptr && bot->inUse() && bot->getEdict() != nullptr && !bot->isControlledTestOnly() &&
			CBotGlobals::getCurrentMod() != nullptr && CBotGlobals::getCurrentMod()->getBotType() == BOTTYPE_EMPIRES)
			static_cast<CBotEmpires*>(bot)->applyEmpiresTeamClassName();
	}
	CBotEmpires::empiresHelpHumanCommander();
	for (int team = 2; team <= 3; ++team)
	{
		Prune(team);
		const EngibotTeam& t = s_engibots[team];
		edict_t* cv = t.count > 0 ? TeamCommanderVehicle(team) : nullptr;
		for (int i = 0; i < t.count; ++i)
		{
			edict_t* e = PlayerByUserId(t.userIds[i]);
			if (e == nullptr || (cv == nullptr && !t.homeKnown[i]))
				continue;
			const Vector anchor = cv != nullptr ? CBotGlobals::entityOrigin(cv) : t.home[i];
			RCBOT_DIAG("[RCBOT2] engibot report userid=%d team=%d dist_anchor=%.0f claim=%d alive=%d tickets=%.0f\n", t.userIds[i], team,
				(CBotGlobals::entityOrigin(e) - anchor).Length2D(), t.claim[i], CBotGlobals::entityIsAlive(e) ? 1 : 0,
				t.lastTicketsKnown ? t.lastTickets : -1.0f);
		}
	}
}

void CBotEmpires::applyEmpiresTeamClassName()
{
	// Fresh player info: during a map change the cached pointer may be stale.
	if (m_pEdict == nullptr || m_pEdict->IsFree() || playerinfomanager == nullptr || !CBotGlobals::IsMapRunning())
		return;
	IPlayerInfo* info = playerinfomanager->GetPlayerInfo(m_pEdict);
	if (info == nullptr || !info->IsConnected() || info->IsDead() || !isAlive())
		return;
	if (!EmpiresBotNameGenerated(m_pEdict))
		return; // name from a profile, addbot or rename
	// Only generic names ("Bot <n>", older "<Class> <n>") and generated names of the other faction.
	const char* name = info->GetName();
	static const char* const kPrefixes[] = {"Bot ", "Scout ", "Rifleman ", "Grenadier ", "Engineer "};
	bool generic = false;
	for (const char* prefix : kPrefixes)
	{
		const std::size_t n = std::strlen(prefix);
		generic = generic || (name != nullptr && std::strncmp(name, prefix, n) == 0 && name[n] >= '0' && name[n] <= '9');
	}
	const int nameTeam = EmpiresBotNameTeam(name);
	if (!generic && (nameTeam == 0 || nameTeam == getTeam()))
		return;
	const int team = getTeam();
	int classId = -1;
	bool desired = false, desiredKnown = false;
	const char* prop = nullptr;
	if ((team != 2 && team != 3) || !readEmpiresClass(m_pEdict, classId, desired, desiredKnown, prop) || classId < 0 || classId > 3)
		return;
	ApplyDistinctBotName(m_pEdict, nullptr, team, classId);
	RCBOT_DIAG("[RCBOT2] bot-name userid=%d from=%s team=%d class=%d\n", engine->GetPlayerUserId(m_pEdict), name, team, classId);
}

// Test only (rcbotd empires_test_help_human <team>): the team's seated bot commander counts as human.
int g_empiresTestHumanCommanderTeam = 0;

void CBotEmpires::empiresHelpHumanCommander()
{
	const int limit = rcbot_empires_engineer_help_human.GetInt();
	if (limit <= 0 || engine == nullptr || gpGlobals == nullptr || !CBotGlobals::IsMapRunning() ||
		CBotGlobals::getCurrentMod() == nullptr || CBotGlobals::getCurrentMod()->getBotType() != BOTTYPE_EMPIRES)
		return;
	constexpr float kHelpRadius = 3000.0f; // around the team CV
	for (int team = 2; team <= 3; ++team)
	{
		std::vector<CBotEmpires*> engineers;
		CBotEmpires* reader = nullptr;
		for (int slot = 0; slot < RCBOT_MAXPLAYERS; ++slot)
		{
			CBot* bot = CBots::getBot(slot);
			if (bot == nullptr || !bot->inUse() || bot->getEdict() == nullptr || bot->isControlledTestOnly() ||
				CClassInterface::getTeam(bot->getEdict()) != team)
				continue;
			CBotEmpires* e = static_cast<CBotEmpires*>(bot);
			reader = e;
			if (e->isAlive() && e->isEmpiresEngineerClass() && !EmpiresIsEngibot(e->getEdict()))
				engineers.push_back(e);
		}
		if (reader == nullptr || engineers.empty())
			continue;
		// Only while a human of this team is the commander.
		bool human = false;
		for (int i = 1; i <= gpGlobals->maxClients && !human; ++i)
		{
			edict_t* p = engine->PEntityOfEntIndex(i);
			IPlayerInfo* info = p != nullptr && !p->IsFree() && playerinfomanager != nullptr ? playerinfomanager->GetPlayerInfo(p) : nullptr;
			bool commander = false;
			human = info != nullptr && info->IsConnected() && (!info->IsFakeClient() || g_empiresTestHumanCommanderTeam == team) &&
				CClassInterface::getTeam(p) == team &&
				CEmpiresMod::readCommanderFlag(p, commander) && commander;
		}
		if (!human)
			continue;
		edict_t* cv = nullptr;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities && cv == nullptr; ++i)
		{
			edict_t* e = engine->PEntityOfEntIndex(i);
			if (e != nullptr && !e->IsFree() && e->GetClassName() != nullptr &&
				std::strcmp(e->GetClassName(), team == 2 ? "emp_nf_commander" : "emp_imp_commander") == 0)
				cv = e;
		}
		if (cv == nullptr)
			continue;
		const Vector cvOrigin = CBotGlobals::entityOrigin(cv);
		int busy = 0;
		std::vector<CBotEmpires*> free;
		for (CBotEmpires* e : engineers)
		{
			int order = 0;
			bool seated = false;
			if (e->m_iBuildAssignStage != 0 || e->m_iTurretRefinery != 0)
				++busy;
			else if ((CEmpiresMod::readCommanderFlag(e->getEdict(), seated) && seated) ||
				e->empiresVehicleOwnsBot() || e->isEmpiresVehicleActionActive())
				continue; // the seated commander, drivers and passengers stay where they are
			else if (!e->readEmpiresIntProperty(e->getEdict(), "m_iCommandType", order) || order == 0)
				free.push_back(e); // a commander order of the human goes first
		}
		if (busy >= limit || free.empty())
			continue;
		// The nearest unfinished or damaged own building to the CV that nobody works on yet.
		edict_t* best = nullptr;
		float bestDist = kHelpRadius;
		int bestHealth = 0, bestMax = 0;
		for (int i = gpGlobals->maxClients + 1; i < gpGlobals->maxEntities; ++i)
		{
			edict_t* b = engine->PEntityOfEntIndex(i);
			if (b == nullptr || b->IsFree() || b->GetClassName() == nullptr ||
				std::strncmp(b->GetClassName(), "emp_building_", 13) != 0 ||
				std::strcmp(b->GetClassName(), "emp_building_vehicle_physbox") == 0 || CClassInterface::getTeam(b) != team)
				continue;
			int health = -1, maxHealth = -1;
			if (!reader->readEmpiresEntityIntProperty(b, "m_iHealth", health) ||
				!reader->readEmpiresEntityIntProperty(b, "m_iMaxHealth", maxHealth) || health <= 0 || health >= maxHealth)
				continue;
			const float d = (CBotGlobals::entityOrigin(b) - cvOrigin).Length();
			if (d >= bestDist)
				continue;
			bool taken = false;
			for (CBotEmpires* e : engineers)
				taken = taken || (e->m_iBuildAssignStage != 0 && e->m_hBuildAssignBuilding.get() == b);
			if (taken || EmpiresThreatBuildingBlocked(team, b)) // TODO 9.8, rcbot_empires_threat_map
				continue;
			best = b;
			bestDist = d;
			bestHealth = health;
			bestMax = maxHealth;
		}
		if (best == nullptr)
			continue;
		std::sort(free.begin(), free.end(), [best](CBotEmpires* a, CBotEmpires* b) { return a->distanceFrom(best) < b->distanceFrom(best); });
		const bool started = free.front()->requestEmpiresBuildAssignment(best);
		RCBOT_DIAG("[RCBOT2] engineer-help team=%d building=%d class=%s health=%d/%d engineer=%d busy=%d/%d started=%d\n",
			team, engine->IndexOfEdict(best), best->GetClassName(), bestHealth, bestMax,
			engine->GetPlayerUserId(free.front()->getEdict()), busy, limit, started ? 1 : 0);
	}
}
