// SDK-free EngiBot policy helpers (TODO 47): free-ticket respawn refund state machine,
// round-start EngiBot spawn gating, and comma-separated name selection.
// Tested offline by scripts/run_engibot_tests.sh; runtime lives in bot_empires_engibot.cpp.
#ifndef BOT_EMPIRES_ENGIBOT_H
#define BOT_EMPIRES_ENGIBOT_H

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace EmpiresEngibot
{
constexpr int kMaxPerTeam = 8;

// Source SDK life states (const.h):
constexpr int kLifeAlive = 0;
constexpr int kLifeDying = 1;
constexpr int kLifeDead = 2;
constexpr int kLifeRespawnable = 3;

struct EngibotLifeTicketState
{
	int lastLifeState = -1;            // -1 unknown, 0..3 m_lifeState while on own team
	bool respawnTicketRefunded = false; // already accounted for current LIFE_RESPAWNABLE cycle
	bool spawnEventSeen = false;        // player_spawn fired while on own team
};

// Observes one frame's life-state for one EngiBot on its playing team.
// Returns true iff this EngiBot just crossed CEmpGameRules::FPlayerCanRespawn's ticket
// deduction point (LIFE_DEAD -> LIFE_RESPAWNABLE, or collapsed LIFE_DEAD -> LIFE_ALIVE with
// player_spawn). Revives (LIFE_DEAD -> LIFE_ALIVE with neither LIFE_RESPAWNABLE nor
// player_spawn) return false so no ticket is invented.
inline bool ObserveEngibotRespawnTick(EngibotLifeTicketState& state, bool onOwnTeam,
	bool lifeStateKnown, int lifeState)
{
	if (!onOwnTeam)
	{
		state.spawnEventSeen = false;
		return false;
	}
	bool triggered = false;
	if (lifeStateKnown)
	{
		if (lifeState == kLifeRespawnable)
		{
			if (!state.respawnTicketRefunded)
			{
				triggered = true;
				state.respawnTicketRefunded = true;
			}
		}
		else
		{
			if (lifeState == kLifeAlive && state.spawnEventSeen &&
				!state.respawnTicketRefunded && state.lastLifeState != kLifeAlive)
			{
				triggered = true;
			}
			// Reset for the next death->respawnable cycle whenever not in LIFE_RESPAWNABLE.
			state.respawnTicketRefunded = false;
		}
		state.lastLifeState = lifeState;
	}
	else if (state.spawnEventSeen && !state.respawnTicketRefunded)
	{
		triggered = true;
		state.respawnTicketRefunded = false;
	}
	state.spawnEventSeen = false;
	return triggered;
}

struct TicketRefundInput
{
	bool enabled = true;            // rcbot_empires_engibot_free_tickets
	bool ticketsBeforeKnown = false;
	float ticketsBefore = 0.0f;     // CEmpTeam::tickets_balance after previous frame's refunds
	bool ticketsNowKnown = false;
	float ticketsNow = 0.0f;        // CEmpTeam::tickets_balance read this frame
	int engibotRespawns = 0;        // count of EngiBots on this team that triggered this frame
};

// Computes how many whole tickets (+1.0f each) to refund to CEmpTeam::tickets_balance.
// Only refunds on finite-ticket drops (>= 1.0f before, dropped by >= 0.5f on this frame),
// capped by the observed drop so infinite/0-ticket or plugin-frozen pools are never inflated.
inline int ComputeTeamTicketRefund(const TicketRefundInput& in)
{
	if (!in.enabled || in.engibotRespawns <= 0 || !in.ticketsBeforeKnown || !in.ticketsNowKnown)
		return 0;
	if (!(in.ticketsBefore >= 1.0f) || !(in.ticketsNow >= 0.0f))
		return 0;
	const float drop = in.ticketsBefore - in.ticketsNow;
	if (drop < 0.5f)
		return 0;
	const int droppedTickets = static_cast<int>(std::floor(drop + 0.01f));
	if (droppedTickets <= 0)
		return 0;
	return in.engibotRespawns < droppedTickets ? in.engibotRespawns : droppedTickets;
}

struct StartSpawnInput
{
	bool enabled = true;             // rcbot_empires_engibot
	bool suppressed = false;         // CBots::automaticBotsSuppressed()
	bool roundOver = false;          // gamePhase >= 7 (GAME_PHASE_END)
	int startCount = 0;              // rcbot_empires_engibot_start_count
	int limit = 2;                   // rcbot_empires_engibot_limit
	int maxHumans = 0;               // rcbot_empires_engibot_max_humans
	int connectedHumans = 0;         // ConnectedHumans()
	bool waitForHumanTeam = true;    // rcbot_wait_for_human_team
	int nonEngibotPlayersOnTeam = 0; // connected non-HLTV, non-EngiBot players on this team
	int currentTeamEngibots = 0;     // active EngiBots on this team
	int alreadyStartSpawned = 0;     // free start EngiBots already spawned for this team this round
	int freeServerSlots = 0;         // maxClients - ConnectedClients()
};

// Clamps rcbot_empires_engibot_limit to [0, kMaxPerTeam].
inline int ClampEngibotLimit(int rawLimit)
{
	if (rawLimit < 0)
		return 0;
	return rawLimit > kMaxPerTeam ? kMaxPerTeam : rawLimit;
}

// Clamps rcbot_empires_engibot_start_count to [0, ClampEngibotLimit(rawLimit)].
inline int ClampStartEngibotCount(int rawStartCount, int rawLimit)
{
	const int limit = ClampEngibotLimit(rawLimit);
	if (rawStartCount < 0)
		return 0;
	return rawStartCount > limit ? limit : rawStartCount;
}

// Returns how many free start-of-round EngiBots this team may spawn right now.
// Spawns at most once per round/map up to min(startCount, limit) per eligible team:
// - Requires >= 1 non-EngiBot player on the team unless rcbot_wait_for_human_team == 0.
// - Respects rcbot_empires_engibot, rcbot_empires_engibot_max_humans, rcbot_empires_engibot_limit,
//   and available server slots.
inline int ComputeStartEngibotSpawnsNeeded(const StartSpawnInput& in)
{
	if (!in.enabled || in.suppressed || in.roundOver)
		return 0;
	if (in.maxHumans > 0 && in.connectedHumans >= in.maxHumans)
		return 0;
	const int limit = ClampEngibotLimit(in.limit);
	const int target = ClampStartEngibotCount(in.startCount, limit);
	if (target <= 0)
		return 0;
	if (in.waitForHumanTeam && in.nonEngibotPlayersOnTeam <= 0)
		return 0;
	const int spawned = in.alreadyStartSpawned > 0 ? in.alreadyStartSpawned : 0;
	const int current = in.currentTeamEngibots > 0 ? in.currentTeamEngibots : 0;
	int need = target - spawned;
	const int byLimit = limit - current;
	const int byTarget = target - current;
	if (byLimit < need)
		need = byLimit;
	if (byTarget < need)
		need = byTarget;
	if (in.freeServerSlots < need)
		need = in.freeServerSlots;
	return need > 0 ? need : 0;
}

// Picks the next unused name from a comma-separated list (rcbot_empires_engibot_names),
// falling back to "EngiBot NF/BE <count+1>" when all listed names are taken or empty.
inline void PickEngibotName(int team, const char* rawNames,
	const char* const* existingNames, int existingCount, char* outName, std::size_t outSize)
{
	if (outName == nullptr || outSize == 0)
		return;
	snprintf(outName, outSize, "EngiBot %s %d", team == 2 ? "NF" : "BE",
		(existingCount > 0 ? existingCount : 0) + 1);
	if (rawNames == nullptr || *rawNames == '\0')
		return;
	const char* p = rawNames;
	while (*p != '\0')
	{
		const char* comma = std::strchr(p, ',');
		const char* end = comma != nullptr ? comma : p + std::strlen(p);
		const char* a = p;
		while (a < end && (*a == ' ' || *a == '\t'))
			++a;
		const char* b = end;
		while (b > a && (b[-1] == ' ' || b[-1] == '\t'))
			--b;
		if (b > a)
		{
			char candidate[48];
			const std::size_t rawLen = static_cast<std::size_t>(b - a);
			const std::size_t len = rawLen < sizeof(candidate) - 1 ? rawLen : sizeof(candidate) - 1;
			std::memcpy(candidate, a, len);
			candidate[len] = '\0';
			bool used = false;
			for (int i = 0; i < existingCount && !used; ++i)
			{
				if (existingNames != nullptr && existingNames[i] != nullptr &&
					std::strstr(existingNames[i], candidate) != nullptr)
				{
					used = true;
				}
			}
			if (!used)
			{
				snprintf(outName, outSize, "%s", candidate);
				return;
			}
		}
		if (comma == nullptr)
			break;
		p = comma + 1;
	}
}
} // namespace EmpiresEngibot

#endif // BOT_EMPIRES_ENGIBOT_H
