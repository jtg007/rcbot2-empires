#include "bot_empires_engibot.h"
#include <cstdio>
#include <cstring>

namespace
{
int g_failures = 0;

void Check(bool ok, const char* what)
{
	if (!ok)
	{
		std::printf("FAIL: %s\n", what);
		++g_failures;
	}
}
} // namespace

int main()
{
	using namespace EmpiresEngibot;

	// 1. Normal join -> respawnable -> spawn -> death -> respawn cycle (0 net tickets).
	{
		EngibotLifeTicketState st;
		// While still on team 0 (Unassigned), ignore life state and spawn events.
		st.spawnEventSeen = true;
		Check(!ObserveEngibotRespawnTick(st, false, true, kLifeAlive),
			"team 0 initial spawn never triggers ticket refund");
		Check(!st.spawnEventSeen, "spawnEventSeen cleared when not on own team");

		// Joined own team dead (join-dead fix).
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead),
			"LIFE_DEAD on own team does not trigger yet");
		// FPlayerCanRespawn takes 1 ticket and transitions 2 -> 3.
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable),
			"LIFE_DEAD -> LIFE_RESPAWNABLE triggers ticket refund");
		// Waiting another tick in LIFE_RESPAWNABLE must not double-trigger.
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable),
			"staying in LIFE_RESPAWNABLE does not double-trigger");
		// respawn() -> CEmpPlayer::Spawn() fires player_spawn and sets LIFE_ALIVE.
		st.spawnEventSeen = true;
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"LIFE_RESPAWNABLE -> LIFE_ALIVE with player_spawn does not double-refund");
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"steady LIFE_ALIVE does not trigger");

		// Later death and respawn.
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDying), "LIFE_DYING does not trigger");
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "LIFE_DEAD does not trigger");
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable),
			"second respawn LIFE_DEAD -> LIFE_RESPAWNABLE triggers again");
		st.spawnEventSeen = true;
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"second spawn completion does not double-refund");
	}

	// 2. Revive paths: no free ticket invented on LIFE_DEAD revive; paid ticket kept on LIFE_RESPAWNABLE revive.
	{
		EngibotLifeTicketState st;
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "dead before revive");
		// CEmpPlayer::Revive transitions 2 -> 0 without FPlayerCanRespawn or player_spawn.
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"revive from LIFE_DEAD does not trigger refund");

		// Revive after FPlayerCanRespawn already charged a ticket (2 -> 3 -> 0 without player_spawn).
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "dead again");
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable),
			"FPlayerCanRespawn ticket refunded at LIFE_RESPAWNABLE");
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"revive out of LIFE_RESPAWNABLE resets cleanly without second refund");
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "next death");
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable),
			"subsequent respawn still triggers after revive reset");
	}

	// 3. Collapsed single-tick spawn (2 -> 0 with player_spawn), failed Spawn() retry (3 -> 2 -> 3),
	//    and spurious player_spawn while already alive (0 -> 0).
	{
		EngibotLifeTicketState st;
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "dead before collapsed spawn");
		st.spawnEventSeen = true;
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"collapsed LIFE_DEAD -> LIFE_ALIVE with player_spawn triggers once");

		st.spawnEventSeen = true;
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeAlive),
			"spurious player_spawn while already LIFE_ALIVE does not trigger");

		// Failed spawn: 2 -> 3 (ticket 1), Spawn() fails back to 2, retry 2 -> 3 (ticket 2).
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "dead");
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable), "first attempt triggers");
		Check(!ObserveEngibotRespawnTick(st, true, true, kLifeDead), "failed Spawn resets to LIFE_DEAD");
		Check(ObserveEngibotRespawnTick(st, true, true, kLifeRespawnable), "retry attempt triggers again");
	}

	// 4. ComputeTeamTicketRefund math & safeguards.
	{
		TicketRefundInput in;
		in.enabled = true;
		in.ticketsBeforeKnown = true;
		in.ticketsBefore = 200.0f;
		in.ticketsNowKnown = true;
		in.ticketsNow = 199.0f;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 1, "1 EngiBot respawn on 200->199 refunds 1");

		// 2 EngiBots respawning on the exact same tick (200 -> 198).
		in.ticketsNow = 198.0f;
		in.engibotRespawns = 2;
		Check(ComputeTeamTicketRefund(in) == 2, "2 EngiBots on 200->198 refunds 2");

		// 1 EngiBot + 1 normal player on same tick (200 -> 198): only refund the 1 EngiBot.
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 1, "1 EngiBot + 1 normal player on 200->198 refunds only 1");

		// Cap-point fractional bleed on same tick (200 -> 198.75): refund 1, keep 0.25 bleed.
		in.ticketsNow = 198.75f;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 1, "1 EngiBot + 0.25 bleed on 200->198.75 refunds 1");

		// Last ticket (1.0 -> 0.0): refund restores 1.0.
		in.ticketsBefore = 1.0f;
		in.ticketsNow = 0.0f;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 1, "last ticket 1->0 refunds 1");

		// Zero tickets (0.0 -> 0.0): never manufacture tickets out of 0.
		in.ticketsBefore = 0.0f;
		in.ticketsNow = 0.0f;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 0, "0->0 never invents tickets");

		// Infinite / plugin-frozen tickets (200 -> 200): no drop -> 0 refund.
		in.ticketsBefore = 200.0f;
		in.ticketsNow = 200.0f;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 0, "unchanged tickets 200->200 never inflates");

		// Drop capped: 2 triggers claimed but tickets only dropped by 1 -> cap at 1.
		in.ticketsBefore = 50.0f;
		in.ticketsNow = 49.0f;
		in.engibotRespawns = 2;
		Check(ComputeTeamTicketRefund(in) == 1, "refund never exceeds observed ticket drop");

		// Disabled via cvar.
		in.enabled = false;
		in.engibotRespawns = 1;
		Check(ComputeTeamTicketRefund(in) == 0, "free_tickets=0 disables refund");

		// Unknown ticket readout.
		in.enabled = true;
		in.ticketsBeforeKnown = false;
		Check(ComputeTeamTicketRefund(in) == 0, "unknown previous tickets disables refund");
	}

	// 5. Round-start EngiBot spawn gating (rcbot_empires_engibot_start_count).
	{
		Check(ClampEngibotLimit(-1) == 0, "negative limit clamps to 0");
		Check(ClampEngibotLimit(99) == kMaxPerTeam, "huge limit clamps to kMaxPerTeam");
		Check(ClampStartEngibotCount(5, 2) == 2, "start_count clamps to engibot_limit");
		Check(ClampStartEngibotCount(-3, 2) == 0, "negative start_count clamps to 0");
		Check(ClampStartEngibotCount(2, 0) == 0, "limit=0 forces start_count to 0");

		StartSpawnInput s;
		s.enabled = true;
		s.startCount = 2;
		s.limit = 2;
		s.maxHumans = 0;
		s.connectedHumans = 0;
		s.waitForHumanTeam = true;
		s.nonEngibotPlayersOnTeam = 0;
		s.currentTeamEngibots = 0;
		s.alreadyStartSpawned = 0;
		s.freeServerSlots = 10;

		// With wait_for_human_team=1, empty team waits for >= 1 non-EngiBot player.
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0,
			"wait_for_human_team=1 waits when team has 0 non-EngiBot players");

		// Team has 1 non-EngiBot player (human or normal bot) -> spawns 2.
		s.nonEngibotPlayersOnTeam = 1;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 2,
			"team with >= 1 non-EngiBot player spawns start_count");

		// With wait_for_human_team=0, spawns immediately even with 0 non-EngiBot players.
		s.waitForHumanTeam = false;
		s.nonEngibotPlayersOnTeam = 0;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 2,
			"wait_for_human_team=0 spawns immediately for empty team");

		// Clamped by engibot_limit.
		s.startCount = 4;
		s.limit = 1;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 1,
			"start_count > limit is clamped to limit");
		s.startCount = 2;
		s.limit = 2;

		// Once per round: if 2 already spawned this round and were later kicked (current=0), do NOT respawn.
		s.alreadyStartSpawned = 2;
		s.currentTeamEngibots = 0;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0,
			"kicked start EngiBots do not re-spawn within the same round");

		// Partial progress: 1 of 2 already spawned -> needs 1 more.
		s.alreadyStartSpawned = 1;
		s.currentTeamEngibots = 1;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 1,
			"staggered start spawn finishes remaining count");

		// Commander already bought 1 before start-spawn ran -> only spawn 1 more to reach target 2.
		s.alreadyStartSpawned = 0;
		s.currentTeamEngibots = 1;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 1,
			"existing bought EngiBot counts toward start_count target");

		// Respects rcbot_empires_engibot=0.
		s.currentTeamEngibots = 0;
		s.enabled = false;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "rcbot_empires_engibot=0 blocks start spawn");
		s.enabled = true;

		// Respects rcbot_empires_engibot_max_humans.
		s.maxHumans = 4;
		s.connectedHumans = 4;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "max_humans reached blocks start spawn");
		s.connectedHumans = 3;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 2, "below max_humans allows start spawn");
		s.maxHumans = 0;

		// Respects roundOver, suppressed, startCount=0, and freeServerSlots.
		s.roundOver = true;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "GAME_PHASE_END blocks start spawn");
		s.roundOver = false;

		s.suppressed = true;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "bootstrap suppression blocks start spawn");
		s.suppressed = false;

		s.freeServerSlots = 1;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 1, "capped by free server slots");
		s.freeServerSlots = 0;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "full server blocks start spawn");
		s.freeServerSlots = 10;

		s.startCount = 0;
		Check(ComputeStartEngibotSpawnsNeeded(s) == 0, "default start_count=0 spawns nothing");
	}

	// 6. PickEngibotName respects rcbot_empires_engibot_names and numbered fallback.
	{
		char name[48] = {};
		PickEngibotName(2, " Builder Bob , Fix It Felix ", nullptr, 0, name, sizeof(name));
		Check(std::strcmp(name, "Builder Bob") == 0, "first name trimmed from cvar");

		const char* taken1[] = { "Builder Bob" };
		PickEngibotName(2, "Builder Bob,Fix It Felix", taken1, 1, name, sizeof(name));
		Check(std::strcmp(name, "Fix It Felix") == 0, "second name skips taken first name");

		const char* taken2[] = { "Builder Bob", "Fix It Felix" };
		PickEngibotName(2, "Builder Bob,Fix It Felix", taken2, 2, name, sizeof(name));
		Check(std::strcmp(name, "EngiBot NF 3") == 0, "exhausted list falls back to EngiBot NF 3");

		PickEngibotName(3, "", nullptr, 0, name, sizeof(name));
		Check(std::strcmp(name, "EngiBot BE 1") == 0, "empty list falls back to EngiBot BE 1");
	}

	if (g_failures == 0)
		std::printf("engibot tests PASS\n");
	return g_failures == 0 ? 0 : 1;
}
