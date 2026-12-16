// Unit test for the SDK-free part of the team director (scripts/run_team_director_tests.sh).
#include "bot_empires_team_director.h"

#include <cstdio>
#include <cstring>

using namespace EmpiresTeamDirector;

namespace
{
int g_failures = 0;

void Check(bool ok, const char* what)
{
	if (!ok)
	{
		std::printf("FAIL %s\n", what);
		++g_failures;
	}
}

void CheckSplit(int n, int teamBots, int phase, bool hold, int p, int h, int d, const char* what)
{
	const RoleSplit s = SplitRoles(n, teamBots, phase, hold);
	if (s.push != p || s.hold != h || s.defense != d)
	{
		std::printf("FAIL %s: n=%d got %d/%d/%d want %d/%d/%d\n", what, n, s.push, s.hold, s.defense, p, h, d);
		++g_failures;
	}
	Check(s.push + s.hold + s.defense == n, "split sums to eligible");
}
}

int main()
{
	FlagPushProgress flag;
	Check(!flag.stalled(10, 2000, false), "start flag assignment");
	Check(!flag.stalled(189, 1800, false), "advance renews attack");
	Check(!flag.stalled(368, 1800, true), "entering capture zone renews attack");
	Check(flag.stalled(548, 1790, true), "stationary occupation and jitter still time out");
	Stabilization stabilize;
	stabilize.extend(70, "lost-barracks");
	stabilize.extend(14, "cv-health");
	Check(stabilize.until == 70 && std::strcmp(stabilize.reason, "lost-barracks") == 0, "keep building loss deadline");
	stabilize.extend(72, "tickets");
	Check(stabilize.until == 72 && std::strcmp(stabilize.reason, "tickets") == 0, "ongoing threat extends deadline");

	CheckSplit(0, 0, PHASE_PUSH, true, 0, 0, 0, "empty");
	CheckSplit(1, 5, PHASE_PUSH, true, 1, 0, 0, "single bot pushes");
	CheckSplit(2, 5, PHASE_PUSH, true, 1, 1, 0, "two bots push+hold");
	CheckSplit(3, 5, PHASE_PUSH, true, 1, 1, 1, "three bots all roles");
	CheckSplit(10, 12, PHASE_PUSH, true, 5, 3, 2, "50/30/20");
	CheckSplit(5, 8, PHASE_PUSH, true, 2, 2, 1, "min one defender from 8");
	CheckSplit(4, 12, PHASE_PUSH, true, 1, 1, 2, "min two defenders from 12");
	CheckSplit(2, 5, PHASE_BASE_ALERT, true, 1, 0, 1, "alert takes a defender");
	CheckSplit(6, 8, PHASE_BASE_ALERT, true, 2, 2, 2, "alert third on defense");
	CheckSplit(1, 5, PHASE_BASE_ALERT, true, 0, 0, 1, "alert override: only free bot defends");
	CheckSplit(4, 5, PHASE_BASE_ALERT, true, 1, 1, 2, "alert override: two of four");
	CheckSplit(10, 12, PHASE_BASE_ALERT, true, 4, 2, 4, "alert third in big team");
	Check(ResourcePushScore(2000.0f, 8000.0f) < 0.0f, "own-half resource is no push goal");
	Check(ResourcePushScore(5000.0f, 5000.0f) >= 0.0f && ResourcePushScore(5000.0f, 5000.0f) < ResourcePushScore(8000.0f, 2000.0f),
		"middle beats deep enemy half");
	CheckSplit(5, 5, PHASE_STABILIZE, true, 2, 2, 1, "stabilize holds more");
	CheckSplit(5, 8, PHASE_PUSH, false, 4, 0, 1, "no hold goal pushes");
	{
		struct Lean { int n, teamBots, phase, p, h, d; const char* what; };
		const Lean lean[] = {
			{ 3, 5, PHASE_PUSH, 2, 1, 0, "lean: three bots without a standing defender" },
			{ 4, 5, PHASE_PUSH, 2, 2, 0, "lean: four bots without a standing defender" },
			{ 5, 5, PHASE_PUSH, 2, 2, 1, "lean: one defender from five free bots" },
			{ 3, 8, PHASE_PUSH, 1, 1, 1, "lean: minimum from 8 team bots stays" },
			{ 3, 5, PHASE_BASE_ALERT, 1, 1, 1, "lean: alert still takes a defender" },
			{ 3, 5, PHASE_STABILIZE, 1, 1, 1, "lean: stabilize keeps a defender" },
		};
		for (const Lean& c : lean)
		{
			const RoleSplit s = SplitRoles(c.n, c.teamBots, c.phase, true, true);
			if (s.push != c.p || s.hold != c.h || s.defense != c.d)
			{
				std::printf("FAIL %s: got %d/%d/%d want %d/%d/%d\n", c.what, s.push, s.hold, s.defense, c.p, c.h, c.d);
				++g_failures;
			}
		}
	}
	{
		struct Lean { int n, teamBots, phase, p, h, d; const char* what; };
		const Lean lean2[] = {
			{ 8, 11, PHASE_PUSH, 5, 3, 0, "lean 2: no standing defender in 11 bots" },
			{ 10, 12, PHASE_PUSH, 6, 4, 0, "lean 2: no minimum from 12 team bots" },
			{ 8, 11, PHASE_BASE_ALERT, 3, 2, 3, "lean 2: alert still takes defenders" },
			{ 8, 11, PHASE_STABILIZE, 3, 4, 1, "lean 2: stabilize keeps a defender" },
		};
		for (const Lean& c : lean2)
		{
			const RoleSplit s = SplitRoles(c.n, c.teamBots, c.phase, true, 2);
			if (s.push != c.p || s.hold != c.h || s.defense != c.d)
			{
				std::printf("FAIL %s: got %d/%d/%d want %d/%d/%d\n", c.what, s.push, s.hold, s.defense, c.p, c.h, c.d);
				++g_failures;
			}
		}
	}

	// Stable assignment: previous roles are kept while they fit.
	{
		const RoleSplit split = SplitRoles(5, 8, PHASE_PUSH, true); // 2/2/1
		const int prev[5] = { ROLE_PUSH, ROLE_HOLD, ROLE_NONE, ROLE_DEFENSE, ROLE_PUSH };
		int out[5];
		AssignRoles(prev, 5, split, out);
		Check(out[0] == ROLE_PUSH && out[1] == ROLE_HOLD && out[3] == ROLE_DEFENSE && out[4] == ROLE_PUSH,
			"previous roles kept");
		Check(out[2] == ROLE_HOLD, "new bot fills the free hold slot");
	}
	{
		// Alert: the second pusher has no room and becomes the defender.
		const RoleSplit split = SplitRoles(3, 5, PHASE_BASE_ALERT, true); // 1/1/1
		const int prev[3] = { ROLE_PUSH, ROLE_HOLD, ROLE_PUSH };
		int out[3];
		AssignRoles(prev, 3, split, out);
		int counts[4] = {};
		for (int r : out)
			++counts[r];
		Check(counts[ROLE_PUSH] == split.push && counts[ROLE_HOLD] == split.hold &&
			counts[ROLE_DEFENSE] == split.defense, "alert counts match split");
		Check(out[0] == ROLE_PUSH && out[1] == ROLE_HOLD && out[2] == ROLE_DEFENSE, "extra pusher becomes the defender");
	}
	{
		// Alert just ended: a defender locked by the minimum role time stays defender over the split.
		RoleSplit split; // calm: 2/1/0
		split.push = 2;
		split.hold = 1;
		const int prev[3] = { ROLE_PUSH, ROLE_HOLD, ROLE_DEFENSE };
		const bool locked[3] = { false, false, true };
		int out[3];
		AssignRoles(prev, locked, 3, split, out);
		Check(out[0] == ROLE_PUSH && out[1] == ROLE_HOLD && out[2] == ROLE_DEFENSE, "locked defender stays");
		const bool unlocked[3] = { false, false, false };
		AssignRoles(prev, unlocked, 3, split, out);
		Check(out[2] == ROLE_PUSH, "unlocked defender returns to push");
	}
	{
		// New alert, everybody locked in push/hold: one bot of the biggest role still answers.
		const RoleSplit split = SplitRoles(3, 5, PHASE_BASE_ALERT, true); // 1/1/1
		const int prev[3] = { ROLE_PUSH, ROLE_HOLD, ROLE_PUSH };
		const bool locked[3] = { true, true, true };
		int out[3];
		AssignRoles(prev, locked, 3, split, out);
		int counts[4] = {};
		for (int r : out)
			++counts[r];
		Check(counts[ROLE_DEFENSE] == 1 && counts[ROLE_PUSH] == 1 && counts[ROLE_HOLD] == 1,
			"locked team still sends one defender from the pushers");
		// Only one pusher and one holder locked: the holder goes, the last pusher stays.
		const int prev2[2] = { ROLE_PUSH, ROLE_HOLD };
		const bool locked2[2] = { true, true };
		int out2[2];
		AssignRoles(prev2, locked2, 2, SplitRoles(2, 5, PHASE_BASE_ALERT, true), out2);
		Check(out2[0] == ROLE_PUSH && out2[1] == ROLE_DEFENSE, "last pusher kept, holder defends");
	}
	{
		// Unlocked bots without room anywhere keep their role instead of falling to push.
		RoleSplit split;
		split.push = 1;
		const int prev[2] = { ROLE_HOLD, ROLE_HOLD };
		const bool locked[2] = { true, false };
		int out[2];
		AssignRoles(prev, locked, 2, split, out);
		Check(out[0] == ROLE_HOLD && out[1] == ROLE_PUSH, "free bot fills the push room");
	}

	// Kill-spawn rules (Wave 1 fair-play: living bots never kill-spawn in the open field or enemy sight).
	KillSpawnInput ok;
	ok.alive = true;
	ok.onFoot = true;
	ok.inOpenField = false;
	ok.inEnemySight = false;
	ok.sinceCombat = 10.0f;
	ok.savedDistance = 5000.0f;
	ok.ticketsKnown = true;
	ok.tickets = 200.0f;
	ok.ticketsMax = 300.0f;
	Check(KillSpawnBlock(ok) == nullptr, "kill-spawn allowed when not in open field");
	KillSpawnInput t = ok;
	t.inOpenField = true;
	Check(std::strcmp(KillSpawnBlock(t), "field-suicide-disabled") == 0, "open field suicide blocked");
	t = ok; t.inEnemySight = true; t.emergency = true;
	Check(std::strcmp(KillSpawnBlock(t), "enemy-sight") == 0, "emergency kill-spawn blocked in enemy sight");
	t = ok;
	t.enabled = false;
	Check(std::strcmp(KillSpawnBlock(t), "cvar-off") == 0, "cvar off");
	t = ok; t.sinceCombat = 3.0f;
	Check(std::strcmp(KillSpawnBlock(t), "combat") == 0, "recent combat");
	t = ok; t.savedDistance = 3000.0f;
	Check(std::strcmp(KillSpawnBlock(t), "too-close") == 0, "not enough saved");
	t = ok; t.tickets = 18.0f;
	Check(std::strcmp(KillSpawnBlock(t), "tickets-low") == 0, "tickets absolute");
	t = ok; t.tickets = 70.0f;
	Check(std::strcmp(KillSpawnBlock(t), "tickets-low") == 0, "tickets share");
	t = ok; t.ticketsKnown = false;
	Check(std::strcmp(KillSpawnBlock(t), "tickets-unknown") == 0, "tickets unknown");
	t = ok; t.sinceOwnKillSpawn = 60.0f;
	Check(std::strcmp(KillSpawnBlock(t), "bot-cooldown") == 0, "bot cooldown");
	t = ok; t.sinceTeamKillSpawn = 5.0f;
	Check(std::strcmp(KillSpawnBlock(t), "team-cooldown") == 0, "team cooldown");
	t = ok; t.busy = true;
	Check(std::strcmp(KillSpawnBlock(t), "busy") == 0, "busy");
	t = ok; t.foreignOrder = true;
	Check(std::strcmp(KillSpawnBlock(t), "foreign-order") == 0, "human order");
	t = ok; t.onFoot = false;
	Check(std::strcmp(KillSpawnBlock(t), "not-on-foot") == 0, "in vehicle");

	// Wave 1 live vehicle purchase proximity + out-of-sight rule.
	Check(CanStartLiveVehicleBuy(900.0f, false), "live VF buy allowed < 1800 HU out of sight");
	Check(!CanStartLiveVehicleBuy(1800.0f, false), "live VF buy blocked at >= 1800 HU");
	Check(!CanStartLiveVehicleBuy(500.0f, true), "live VF buy blocked while in enemy sight/combat");

	// Wave 1 server slot reservation for joining humans with spectators online.
	Check(ReservedHumanJoinSlots(32) == 2, "32-slot server reserves 2 join slots");
	Check(ReservedHumanJoinSlots(6) == 1, "6-slot server reserves 1 join slot");
	Check(MaxNormalBotsWithSlotReserve(30, 32, 30, 28) == 28,
		"32-slot server with 2 spectators caps bots to 28 (2 slots free)");
	Check(MaxNormalBotsWithSlotReserve(10, 32, 12, 10) == 10,
		"plenty of slots leaves desired target unchanged");
	Check(MaxNormalBotsWithSlotReserve(20, 16, 16, 12) == 10,
		"full 16-slot server with 4 humans/specs trims bots down to 10 (2 slots free)");

	// Role goals.
	{
		Board b;
		b.pushCount = 2;
		b.push[1].entity = 7;
		b.role[3] = ROLE_PUSH;
		b.goal[3] = 1;
		Check(RoleGoal(b, 3) == &b.push[1], "push goal");
		b.role[4] = ROLE_DEFENSE;
		b.base.entity = 9;
		Check(RoleGoal(b, 4) == &b.base, "defense at base without alert");
		b.phase = PHASE_BASE_ALERT;
		b.alert.entity = 11;
		Check(RoleGoal(b, 4) == &b.alert, "defense on alert");
		b.role[5] = ROLE_HOLD;
		b.goal[5] = 0;
		Check(RoleGoal(b, 5) == nullptr, "hold without hold goal");
	}

	// Alert target switch.
	Check(AlertTakesOver(false, false, false, 410, 0, 0.0f), "new alert");
	Check(!AlertTakesOver(true, false, false, 413, 603, 2.0f), "weaker threat elsewhere keeps target");
	Check(AlertTakesOver(true, false, false, 605, 413, 2.0f), "stronger threat takes over");
	Check(!AlertTakesOver(true, false, false, 415, 414, 2.0f), "building weight alone does not switch");
	Check(AlertTakesOver(true, false, false, 424, 414, 2.0f), "one more enemy switches");
	Check(AlertTakesOver(true, false, true, 1001, 1004, 2.0f), "damage takes over");
	Check(AlertTakesOver(true, false, false, 303, 413, 12.0f), "quiet alert building is replaced");

	// Hot zones (TODO 8.1).
	{
		DeathMemory m;
		int z = -1;
		const float a[3] = { 0, 0, 0 }, b[3] = { 300, 0, 0 }, far[3] = { 3000, 0, 0 }, c[3] = { 0, 400, 0 };
		Check(RecordDeath(m, a, 10, z) == HOT_NONE, "one death is not hot");
		Check(RecordDeath(m, far, 12, z) == HOT_NONE, "far death does not count");
		Check(RecordDeath(m, b, 20, z) == HOT_NONE, "two deaths are not hot");
		Check(RecordDeath(m, c, 50, z) == HOT_NONE, "third death after the window is not hot");
		DeathMemory n;
		RecordDeath(n, a, 10, z);
		RecordDeath(n, b, 20, z);
		Check(RecordDeath(n, c, 35, z) == HOT_NEW && z >= 0, "three deaths in 30 s make a hot zone");
		const HotZone& hz = n.zone[z];
		Check(hz.radius >= kHotZoneMinRadius && hz.radius <= kHotZoneMaxRadius, "radius clamped");
		Check(hz.center[0] > 0 && hz.center[0] < 300 && hz.center[1] > 0, "centre between the deaths");
		Check(hz.active(100) && !hz.active(35 + kHotZoneSeconds + 1), "zone runs out");
		Check(RecordDeath(n, a, 100, z) == HOT_EXTEND && n.zone[z].until == 100 + kHotZoneSeconds, "death inside renews");
		Check(n.zone[z].deaths == 4, "death counted");
		// Deaths used for a zone do not make a second zone next to it once it ran out.
		Check(RecordDeath(n, far, 300, z) == HOT_NONE, "old cluster deaths used up");
	}

	// Self-preservation (TODO 8.2).
	{
		NearDeathRing r;
		const float me[3] = { 0, 0, 0 };
		const float a[3] = { 200, 0, 0 }, b[3] = { 0, 300, 0 }, far[3] = { 2000, 0, 0 };
		const float ta[3] = { 1000, 0, 0 }, tb[3] = { 1000, 400, 0 };
		float newest = 0.0f, threat[3];
		RecordNearDeath(r, a, ta, 10);
		Check(CountNearDeaths(r, me, 11, -1.0f, newest, threat) == 1, "one death near");
		RecordNearDeath(r, far, ta, 12);
		Check(CountNearDeaths(r, me, 13, -1.0f, newest, threat) == 1, "far death does not count");
		RecordNearDeath(r, b, tb, 14);
		Check(CountNearDeaths(r, me, 15, -1.0f, newest, threat) == kShakenDeaths && newest == 14, "two deaths near");
		Check(threat[0] == 1000 && threat[1] == 200, "mean threat");
		Check(CountNearDeaths(r, me, 15, 14.0f, newest, threat) == 0, "deaths before the last reaction do not count");
		Check(CountNearDeaths(r, me, 10 + kShakenWindow + 0.5f, -1.0f, newest, threat) == 1, "old death runs out");
	}

	// Squad flanks.
	{
		const float home[3] = { 0, 0, 0 }, enemy[3] = { 10000, 0, 0 };
		const float left[3] = { 5000, 2000, 0 }, right[3] = { 5000, -1500, 0 }, axis[3] = { 5000, 600, 0 };
		Check(FlankSideOf(home, enemy, left) == FLANK_A, "left of the axis is A");
		Check(FlankSideOf(home, enemy, right) == FLANK_B, "right of the axis is B");
		Check(FlankSideOf(home, enemy, axis) == FLANK_C, "near the axis is center C");
		Check(FlankSideOf(home, home, left) == FLANK_NONE, "no axis without two bases");
		const float enemyRev[3] = { -10000, 0, 0 };
		Check(FlankSideOf(home, enemyRev, left) == FLANK_A, "canonical axis gives both teams the same geographic side");
		Check(FlankSideOf(enemy, home, left) == FlankSideOf(home, enemy, left), "NF and BE share side A");
		Check(FlankSideOf(enemy, home, right) == FlankSideOf(home, enemy, right), "NF and BE share side B");
		Check(SquadFlank(1, false) == FLANK_A && SquadFlank(3, false) == FLANK_A, "2-lane: odd squads A");
		Check(SquadFlank(2, false) == FLANK_B && SquadFlank(4, false) == FLANK_B, "2-lane: even squads B");
		Check(SquadFlank(1, false, true) == FLANK_A && SquadFlank(2, false, true) == FLANK_B &&
			SquadFlank(3, false, true) == FLANK_C && SquadFlank(4, false, true) == FLANK_A,
			"3-lane: A left, B right, C center");
		Check(SquadFlank(0, false) == FLANK_NONE && SquadFlank(-1, false) == FLANK_NONE, "no squad no side");
		Check(SquadFlank(1, true) == FLANK_NONE, "human-led squad no side");
		Check(!FlanksActive(true, 2) && FlanksActive(true, 3) && !FlanksActive(true, 5, 1) && !FlanksActive(false, 8),
			"flanks from 3 free bots and 2 bot squads");
		Check(!ThreeLanesActive(true, 5) && ThreeLanesActive(true, 6) && !ThreeLanesActive(true, 8, 2) && !ThreeLanesActive(false, 8),
			"3 lanes from 6 free bots and 3 bot squads");

		int pick[kMaxGoals];
		const int sides1[4] = { FLANK_A, FLANK_A, FLANK_C, FLANK_B };
		Check(PickFlankGoals(sides1, 4, true, pick) == 2 && pick[0] == 0 && pick[1] == 3, "2-lane: best A and best B");
		Check(PickFlankGoals(sides1, 4, true, pick, true) == 3 && pick[0] == 0 && pick[1] == 2 && pick[2] == 3,
			"3-lane: best A, C, B in rank order");
		Check(PickFlankGoals(sides1, 4, false, pick) == 2 && pick[0] == 0 && pick[1] == 1, "flanks off: rank order");
		const int linear[3] = { FLANK_C, FLANK_C, FLANK_C };
		Check(PickFlankGoals(linear, 3, true, pick, true) == 2 && pick[0] == 0 && pick[1] == 1, "linear map keeps rank order");
		const int coast[4] = { FLANK_C, FLANK_A, FLANK_A, FLANK_B };
		Check(PickFlankGoals(coast, 4, true, pick, true) == 3 && pick[0] == 0 && pick[1] == 1 && pick[2] == 3,
			"coast: center flag plus A and B flanks");
		const int one[1] = { FLANK_B };
		Check(PickFlankGoals(one, 1, true, pick) == 1 && pick[0] == 0, "single candidate");
		Check(PickFlankGoals(one, 0, true, pick) == 0, "no candidate");
		const int sides2[3] = { FLANK_B, FLANK_C, FLANK_A };
		Check(PickFlankGoals(sides2, 3, true, pick) == 2 && pick[0] == 0 && pick[1] == 2, "rank order kept");

		const int goals[3] = { FLANK_C, FLANK_B, FLANK_A };
		Check(FlankGoal(goals, 3, FLANK_A) == 2 && FlankGoal(goals, 3, FLANK_B) == 1 && FlankGoal(goals, 3, FLANK_C) == 0,
			"squad finds its lane");
		Check(FlankGoal(goals, 3, FLANK_NONE) == -1, "no squad: spread");
		const int onlyA[2] = { FLANK_A, FLANK_C };
		Check(FlankGoal(onlyA, 2, FLANK_B) == -1, "empty side: spread");
		Check(FlankGoal(goals, 0, FLANK_A) == -1, "no goals");
	}

	// Infantry opening before the first vehicle purchase.
	{
		VehicleGrace g;
		Check(!g.blocks(10, 90), "no factory: nothing held");
		g.update(100, true, false);
		Check(g.blocks(100, 90) && g.blocks(189, 90) && !g.blocks(190, 90), "held 90 s after the first factory");
		Check(g.remaining(130, 90) == 60.0f, "remaining time");
		Check(!g.blocks(120, 0), "0 = off");
		// Factory lost and rebuilt later: no new wait.
		g.update(150, false, false);
		g.update(400, true, false);
		Check(g.factoryAt == 100 && !g.blocks(400, 90), "once per match");

		VehicleGrace e;
		Check(!e.update(50, false, true) && !e.released, "enemy vehicle before the factory: nothing to end");
		e.update(60, true, false);
		Check(e.blocks(70, 90), "held after the factory");
		Check(e.update(80, true, true) && !e.blocks(81, 90), "known enemy vehicle ends the wait");
		Check(!e.update(90, true, true), "ended only once");
	}

	// Resource push scout release (canyon 20261129: scout patrolled empty node 438 s).
	{
		ResourcePushScout s;
		Check(!s.update(10, false, false), "not arrived: timer does not start");
		Check(!s.update(20, true, false), "arrived: starts clear timer");
		Check(!s.update(64, true, false), "under 45 s: still held");
		Check(s.update(65, true, false), "45 s clear: release node");
		Check(!s.update(70, true, true), "enemy or engineer resets timer");
		Check(!s.update(75, true, false), "clear timer restarts at 75");
		Check(!s.update(119, true, false), "44 s after restart: still held");
		Check(s.update(120, true, false), "releases 45 s after clear resumes");
	}

	// Field engineer slot-1 perk split: keep live perk, balance newly joining engineers.
	{
		constexpr int kRepair = 131072, kRevive = 262144;
		Check(ChooseEngineerSlot1Repair(true, kRevive, kRepair, kRevive, 5, 0), "engibot always repair");
		Check(ChooseEngineerSlot1Repair(false, kRepair, kRepair, kRevive, 3, 0), "live repair perk stays repair");
		Check(!ChooseEngineerSlot1Repair(false, kRevive, kRepair, kRevive, 0, 3), "live revive perk stays revive");
		Check(ChooseEngineerSlot1Repair(false, 0, kRepair, kRevive, 0, 0), "first fresh engineer gets repair");
		Check(!ChooseEngineerSlot1Repair(false, 0, kRepair, kRevive, 1, 0), "second fresh engineer gets revive");
		Check(ChooseEngineerSlot1Repair(false, 0, kRepair, kRevive, 1, 1), "third fresh engineer gets repair");
	}

	// TODO 16: Engineer-quota class switch suicide allowed only right at spawn, never out in the field.
	{
		Check(AllowClassSwitchSuicide(true, 4.0f, 150.0f), "fresh spawn at barracks may suicide to switch");
		Check(AllowClassSwitchSuicide(true, 58.6f, 0.0f), "standing right on spawn pad during freeze time may switch");
		Check(!AllowClassSwitchSuicide(true, 57.6f, 812.0f), "57 s out in the field (812 HU) does not suicide");
		Check(!AllowClassSwitchSuicide(true, 55.6f, 487.0f), "55 s at 487 HU does not suicide");
		Check(!AllowClassSwitchSuicide(true, 18.9f, 1096.0f), "19 s and already 1096 HU away does not suicide");
		Check(AllowClassSwitchSuicide(false, 57.6f, 812.0f), "legacy mode keeps old OR check");
	}

	{
		// TODO 32 lanes from the map.
		int lanes[3] = {};
		const int threeSides[4] = { 0, 3, 2, 4 }; // A 3, B 2, C 4 points
		Check(PickMapLanes(threeSides, 3, lanes) == 3 && lanes[0] == FLANK_A && lanes[1] == FLANK_B && lanes[2] == FLANK_C,
			"three sides, three squads: three lanes in FLANK order");
		Check(PickMapLanes(threeSides, 2, lanes) == 2 && lanes[0] == FLANK_A && lanes[1] == FLANK_C,
			"two squads take the two richest sides (C 4, A 3)");
		const int linear[4] = { 0, 0, 0, 6 };
		Check(PickMapLanes(linear, 3, lanes) == 0, "linear map (all centre): no lanes");
		Check(PickMapLanes(threeSides, 1, lanes) == 0, "one squad: no lanes");
		const int two[4] = { 0, 2, 2, 0 };
		Check(PickMapLanes(two, 4, lanes) == 2 && lanes[0] == FLANK_A && lanes[1] == FLANK_B, "four squads, two sides: two lanes");
		const int l3[3] = { FLANK_A, FLANK_B, FLANK_C };
		Check(SquadMapLane(1, false, l3, 3) == FLANK_A && SquadMapLane(2, false, l3, 3) == FLANK_B &&
			SquadMapLane(3, false, l3, 3) == FLANK_C && SquadMapLane(4, false, l3, 3) == FLANK_A, "squads round-robin over lanes");
		Check(SquadMapLane(2, true, l3, 3) == FLANK_NONE && SquadMapLane(0, false, l3, 3) == FLANK_NONE, "human-led / no squad: no lane");
		Check(!BuildupDone(2, 1, 2, 60.0f), "build-up: a lane without refinery holds the push");
		Check(!BuildupDone(2, 2, 1, 60.0f), "build-up: second forward barracks missing");
		Check(BuildupDone(2, 2, 2, 60.0f), "build-up done: refinery per lane, two forward barracks");
		Check(BuildupDone(3, 3, 2, 60.0f), "three lanes: two forward barracks are enough");
		Check(BuildupDone(2, 0, 0, kBuildupMaxSeconds), "build-up ends after 8 minutes");
		Check(BuildupDone(0, 0, 0, 0.0f), "no lanes: no build-up");
		Check(AllDefendTriggered(2, true, true, 0.5f, 0.6f), "all-in defense: two vehicles, CV hit, armor side gone, hull 50 %");
		Check(!AllDefendTriggered(1, true, true, 0.5f, 0.6f), "one vehicle is not enough");
		Check(!AllDefendTriggered(3, false, true, 0.5f, 0.6f), "CV not being hit");
		Check(!AllDefendTriggered(3, true, false, 0.5f, 0.6f), "all armor sides left: no core damage yet");
		Check(!AllDefendTriggered(3, true, true, 0.8f, 0.6f), "hull still at 80 %");
		KillSpawnInput e;
		e.alive = true; e.onFoot = true; e.inOpenField = false; e.inEnemySight = false;
		e.sinceCombat = 100.0f; e.savedDistance = 2000.0f; e.ticketsKnown = true;
		e.tickets = 200.0f; e.ticketsMax = 300.0f; e.sinceTeamKillSpawn = 5.0f;
		Check(KillSpawnBlock(e) != nullptr, "normal: 2000 saved and 5 s team cooldown block");
		e.emergency = true;
		Check(KillSpawnBlock(e) == nullptr, "emergency: 2000 saved and 5 s after the last are allowed off-field");
		e.inOpenField = true;
		Check(KillSpawnBlock(e) != nullptr, "emergency: blocked in open field (Wave 1 fair-play)");
	}
	{
		// Dynamic team-needs class switching (rcbot_empires_dynamic_classes).
		DynamicClassInput in;
		in.counts[0] = 3; in.counts[1] = 1; in.counts[2] = 0; in.counts[3] = 1;
		in.engineerQuota = 1; in.enemyVehicles = 0; in.unfinishedOwn = 0;
		DynamicClassDecision d = DecideDynamicClassSwitch(in);
		Check(d.fromClass == 0 && d.toClass == 2, "3 scouts & 0 grenadiers: switch excess scout to grenadier");

		in.counts[0] = 2; in.counts[2] = 1;
		d = DecideDynamicClassSwitch(in);
		Check(d.fromClass == 0 && d.toClass == 1, "2 scouts in 5-player team: switch excess scout to rifleman");

		in.counts[0] = 1; in.counts[1] = 2;
		d = DecideDynamicClassSwitch(in);
		Check(d.toClass == -1, "balanced 5-player team (1/2/1/1): no switch");

		DynamicClassInput armor;
		armor.counts[0] = 1; armor.counts[1] = 4; armor.counts[2] = 1; armor.counts[3] = 2;
		armor.engineerQuota = 2; armor.enemyVehicles = 2; armor.unfinishedOwn = 0;
		d = DecideDynamicClassSwitch(armor);
		Check(d.fromClass == 1 && d.toClass == 2, "2 enemy vehicles with 1 grenadier: promote rifleman to grenadier");

		DynamicClassInput excessEng;
		excessEng.counts[0] = 0; excessEng.counts[1] = 1; excessEng.counts[2] = 1; excessEng.counts[3] = 4;
		excessEng.engineerQuota = 2; excessEng.enemyVehicles = 0; excessEng.unfinishedOwn = 1;
		d = DecideDynamicClassSwitch(excessEng);
		Check(d.toClass == -1, "excess engineers kept while friendly buildings are unfinished");

		excessEng.unfinishedOwn = 0;
		d = DecideDynamicClassSwitch(excessEng);
		Check(d.fromClass == 3 && d.toClass == 1, "excess engineers rebalanced to rifleman once construction done");

		Check(EngineerCap(10, 3, 40) == 4 && EngineerCap(15, 4, 40) == 6, "40 % cap: 10 players 4, 15 players 6");
		Check(EngineerCap(3, 1, 40) == 1 && EngineerCap(2, 1, 40) == 1 && EngineerCap(10, 3, 20) == 3, "cap never below the quota");
		Check(EngineerCap(10, 3, 0) >= 1000, "0 = no cap");
		DynamicClassInput capped;
		capped.counts[0] = 1; capped.counts[1] = 1; capped.counts[2] = 2; capped.counts[3] = 6;
		capped.engineerQuota = 3; capped.unfinishedOwn = 2;
		Check(DecideDynamicClassSwitch(capped).toClass == -1, "6 of 10 engineers kept without a cap while something is unbuilt");
		capped.engineerCap = 4;
		d = DecideDynamicClassSwitch(capped);
		Check(d.fromClass == 3 && d.toClass == 1, "6 of 10 engineers over the cap of 4: one back to rifleman");
		capped.counts[1] = 3; capped.counts[3] = 4;
		Check(DecideDynamicClassSwitch(capped).toClass == -1, "at the cap: no switch");

		DynamicClassInput noRifle;
		noRifle.counts[0] = 0; noRifle.counts[1] = 0; noRifle.counts[2] = 3; noRifle.counts[3] = 1;
		noRifle.engineerQuota = 1; noRifle.enemyVehicles = 0; noRifle.unfinishedOwn = 0;
		d = DecideDynamicClassSwitch(noRifle);
		Check(d.fromClass == 2 && d.toClass == 1, "zero riflemen with 3 grenadiers: rebalance one to rifleman");

		DynamicClassInput tiny;
		tiny.counts[0] = 2; tiny.counts[1] = 0; tiny.counts[2] = 0; tiny.counts[3] = 0;
		d = DecideDynamicClassSwitch(tiny);
		Check(d.toClass == -1, "tiny team (< 3): no dynamic switch");
	}
	{
		// Wave 3 (Task 4): 25 s foot-walk fallback for CanStartLiveVehicleBuy (no kill-spawn).
		Check(CanStartLiveVehicleBuy(900.0f, false, 0.0f, false),
			"near VF (< 1800 HU) out of combat starts buy immediately");
		Check(!CanStartLiveVehicleBuy(3500.0f, false, 10.0f, false),
			"far from VF waits before 25 s fallback elapsed");
		Check(CanStartLiveVehicleBuy(3500.0f, false, 25.0f, false),
			"far from VF allowed after >= 25 s when no other far buyer is active");
		Check(!CanStartLiveVehicleBuy(3500.0f, false, 40.0f, true),
			"only ONE far buyer allowed at a time");
		Check(!CanStartLiveVehicleBuy(3500.0f, true, 40.0f, false),
			"enemy in sight / combat blocks 25 s foot-walk fallback");

		// Wave 3 (Task 6): EngiBot build-rate duty cycle.
		Check(EngibotBuildDutyActive(10.0f, 1.0f) && EngibotBuildDutyActive(10.95f, 1.0f),
			"build_rate=1.0 is always active");
		Check(EngibotBuildDutyActive(10.20f, 0.5f) && !EngibotBuildDutyActive(10.75f, 0.5f),
			"build_rate=0.5 is active in first half of each 1 s cycle and idle in second half");
		Check(EngibotBuildDutyActive(10.05f, 0.01f) && !EngibotBuildDutyActive(10.50f, 0.01f),
			"very low build_rate clamps cleanly to minimum 0.1");
	}
	// Wave 6: Allowed classes mask & minimum per-class floor protection.
	{
		bool mask[4] = {};
		ParseAllowedClassesMask("1,3", mask);
		Check(!mask[0] && mask[1] && !mask[2] && mask[3], "ParseAllowedClassesMask 1,3 enables rifle+engi only");
		ParseAllowedClassesMask("invalid", mask);
		Check(mask[0] && mask[1] && mask[2] && mask[3], "ParseAllowedClassesMask invalid falls back to all allowed");

		DynamicClassInput in;
		in.counts[0] = 0; in.counts[1] = 2; in.counts[2] = 0; in.counts[3] = 2;
		in.minCounts[3] = 2; // Floor = 2 engineers
		in.enemyVehicles = 3; // Normally wants Grenadier
		const DynamicClassDecision d1 = DecideDynamicClassSwitch(in);
		Check(d1.fromClass != 3, "minCounts floor protects Engineer from switching away");

		in.allowed[2] = false; // Grenadier disallowed
		const DynamicClassDecision d2 = DecideDynamicClassSwitch(in);
		Check(d2.toClass != 2, "disallowed Grenadier is never selected");
	}
	// TODO 42: Initial auto-class selection applies engineer_quota right from spawn 0.
	{
		InitialClassInput init;
		init.engineerQuotaSetting = -1;
		init.engineerMaxSharePct = 40;
		init.needAutoCommander = true;
		int picked[4] = {};
		for (int i = 0; i < 14; ++i)
		{
			// Once the first engineer joins and takes commander, needAutoCommander clears.
			if (i == 1)
				init.needAutoCommander = false;
			const int cls = ChooseInitialAutoClass(init);
			Check(cls >= 0 && cls <= 3, "ChooseInitialAutoClass returns valid class");
			++picked[cls];
			++init.counts[cls];
			++init.totalPlayers;
		}
		Check(picked[3] >= 4, "14-player team spawns with >= 4 engineers at match start");
		Check(picked[0] >= 1, "14-player team spawns with scouts (no parity bug)");
		Check(picked[1] >= 3, "14-player team spawns with riflemen");
		Check(picked[2] >= 2, "14-player team spawns with grenadiers");

		// Respects allowed_classes mask when Engineer is disallowed.
		InitialClassInput noEng;
		noEng.allowed[3] = false;
		Check(ChooseInitialAutoClass(noEng) != 3, "ChooseInitialAutoClass respects disallowed Engineer");
	}
	// TODO 39: Dense bot-squad lane rank, lane-preserving hold role, least-populated fallback, relaxed sector leash.
	{
		const int twoLanes[2] = { FLANK_A, FLANK_B };
		Check(SquadMapLaneByRank(0, false, twoLanes, 2) == FLANK_A &&
			SquadMapLaneByRank(1, false, twoLanes, 2) == FLANK_B,
			"dense bot squad ranks 0/1 spread cleanly across A and B even with sparse squad IDs");
		Check(SquadMapLaneByRank(0, true, twoLanes, 2) == FLANK_NONE, "human-led squad gets FLANK_NONE");

		// Flank B squad has NO hold goal on side B (only own-rax on side A), but has a push goal on side B -> stays PUSH!
		const int holdSides[1] = { FLANK_A };
		const int pushSides[2] = { FLANK_A, FLANK_B };
		Check(ResolveLaneHoldRole(ROLE_HOLD, FLANK_B, holdSides, 1, pushSides, 2, -1) == ROLE_PUSH,
			"flank B does not abandon side B to hold side A's barracks");
		Check(ResolveLaneHoldRole(ROLE_HOLD, FLANK_A, holdSides, 1, pushSides, 2, -1) == ROLE_HOLD,
			"flank A holds its own lane's barracks");
		Check(ResolveLaneHoldRole(ROLE_HOLD, FLANK_B, holdSides, 1, pushSides, 2, 0) == ROLE_HOLD,
			"active BASE_ALERT on hold goal still allows hold response");

		const int counts[3] = { 5, 1, 3 };
		Check(PickLeastPopulatedGoal(counts, 3) == 1, "unassigned bots fill least-populated lane goal");

		Check(SectorOrderLeashRadius(2, false, ROLE_HOLD, false, 240.0f) == 500.0f,
			"human commander Attack-Location keeps 500 HU leash");
		Check(SectorOrderLeashRadius(2, true, ROLE_HOLD, false, 240.0f) >= 1300.0f,
			"bot director ROLE_HOLD widens leash beyond 500 HU");
		Check(SectorOrderLeashRadius(2, true, ROLE_HOLD, true, 240.0f) >= 1900.0f,
			"bot director ROLE_HOLD does not yank during active combat");
	}
	// Etappe A1 (4/4): >= 6 bots, no flags, no own-half neutral refs, buildup active ->
	// push MUST NOT empty into defense/cv collapse, and MUST stage at controlled frontline rally
	// instead of rushing solo into the enemy main base.
	{
		const float home[3] = { -12000.0f, 0.0f, 280.0f };
		const float enemyBase[3] = { 12000.0f, 0.0f, 280.0f };
		const bool buildup = !BuildupDone(/*laneCount=*/2, /*lanesWithRefinery=*/2, /*forwardBarracks=*/0, /*sinceStart=*/30.0f);
		Check(buildup, "buildup active with 2 lanes and 0 forward barracks at t=30s");

		// Only fallback push candidate on a flagless map without own-half neutral resources is enemy-base.
		PushCandidateSummary cands[2];
		cands[0].entity = -1;
		cands[0].pos[0] = 11550.0f;
		cands[0].pos[1] = 0.0f;
		cands[0].pos[2] = 280.0f;
		cands[0].kind = "enemy-base";
		cands[0].sortKey = 0.0f;
		Check(AxisFraction2D(home, enemyBase, cands[0].pos) > kLaneOwnHalfFraction,
			"enemy-base sits beyond kLaneOwnHalfFraction");

		const int kept = FilterBuildupPushCandidates(
			cands, /*count=*/1, /*capacity=*/2, buildup,
			/*homeKnown=*/true, home, /*enemyKnown=*/true, enemyBase);
		Check(kept == 1, "buildup never empties push list when home and enemy base are known");
		Check(std::strcmp(cands[0].kind, "buildup-rally") == 0,
			"empty buildup push synthesizes controlled buildup-rally instead of enemy-base");
		const float rallyFrac = AxisFraction2D(home, enemyBase, cands[0].pos);
		Check(rallyFrac >= 0.25f && rallyFrac <= kLaneOwnHalfFraction,
			"buildup-rally sits on own advance axis at/before kLaneOwnHalfFraction (no enemy-base rush)");

		// Full role assignment with 12 team bots (8 free combat bots >= 6) and 0 hold goals:
		// combat bots MUST push to the frontline rally instead of collapsing into defense/cv.
		Board board;
		board.phase = PHASE_PUSH;
		board.buildup = buildup;
		board.base.entity = 56;
		board.base.pos[0] = home[0];
		board.base.pos[1] = home[1];
		board.base.pos[2] = home[2];
		board.base.kind = "cv";

		int sides[1] = { FlankSideOf(home, enemyBase, cands[0].pos) };
		int pick[kMaxGoals] = {};
		board.pushCount = PickFlankGoals(sides, kept, /*flanks=*/true, pick, /*threeLanes=*/false);
		Check(board.pushCount == 1, "PickFlankGoals retains synthesized buildup-rally push goal");
		board.push[0].entity = cands[pick[0]].entity;
		board.push[0].pos[0] = cands[pick[0]].pos[0];
		board.push[0].pos[1] = cands[pick[0]].pos[1];
		board.push[0].pos[2] = cands[pick[0]].pos[2];
		board.push[0].kind = cands[pick[0]].kind;
		board.pushSide[0] = sides[pick[0]];
		Check(board.push[0].valid(), "synthesized buildup-rally Goal is valid()");

		constexpr int kFreeCombatBots = 8;
		constexpr int kTeamBots = 12;
		RoleSplit split = SplitRoles(kFreeCombatBots, kTeamBots, PHASE_PUSH, /*hasHold=*/false, /*leanDefense=*/2);
		split = ApplyGoalAvailabilityToSplit(split, board.pushCount, /*holdCount=*/0, /*allDefend=*/false, kFreeCombatBots);
		Check(split.push >= 6 && split.defense < kFreeCombatBots,
			"combat bots do NOT collapse into defense/cv during buildup");

		int prev[kFreeCombatBots] = {};
		bool locked[kFreeCombatBots] = {};
		int roles[kFreeCombatBots] = {};
		AssignRoles(prev, locked, kFreeCombatBots, split, roles);
		int pushBots = 0;
		int defenseBots = 0;
		for (int i = 0; i < kFreeCombatBots; ++i)
		{
			const int client = i + 1;
			board.role[client] = roles[i];
			board.goal[client] = roles[i] == ROLE_PUSH ? 0 : -1;
			const Goal* g = RoleGoal(board, client);
			Check(g != nullptr, "every assigned combat bot resolves a non-null RoleGoal");
			if (roles[i] == ROLE_PUSH)
			{
				++pushBots;
				Check(g != nullptr && std::strcmp(g->kind, "buildup-rally") == 0,
					"push combat bots target buildup-rally");
			}
			else if (roles[i] == ROLE_DEFENSE)
			{
				++defenseBots;
			}
		}
		Check(pushBots >= 6 && defenseBots <= 2,
			"majority of 8 combat bots push to buildup-rally rather than freezing at defense/cv");

		// Contrast 1: when an own-half resource already exists during buildup, keep it (no rally synthesized).
		PushCandidateSummary mixed[2];
		mixed[0] = { 120, { -3000.0f, 800.0f, 280.0f }, "resource", 1.0f }; // axis frac ~ 0.375 <= 0.55
		mixed[1] = { -1, { 11550.0f, 0.0f, 280.0f }, "enemy-base", 2.0f };  // axis frac ~ 0.98 > 0.55
		const int keptMixed = FilterBuildupPushCandidates(
			mixed, 2, 2, true, true, home, true, enemyBase);
		Check(keptMixed == 1 && mixed[0].entity == 120 && std::strcmp(mixed[0].kind, "resource") == 0,
			"buildup keeps own-half resource and drops enemy-base without synthesizing rally");

		// Contrast 2: when buildup is done, enemy-base stays untouched.
		PushCandidateSummary postBuildup[1] = { { -1, { 11550.0f, 0.0f, 280.0f }, "enemy-base", 0.0f } };
		const int keptPost = FilterBuildupPushCandidates(
			postBuildup, 1, 1, false, true, home, true, enemyBase);
		Check(keptPost == 1 && std::strcmp(postBuildup[0].kind, "enemy-base") == 0,
			"after buildup finishes, enemy-base push goal remains intact");

		// Contrast 3: snapped navmesh rally position is respected verbatim when provided.
		PushCandidateSummary snappedTest[1] = { { -1, { 11550.0f, 0.0f, 280.0f }, "enemy-base", 0.0f } };
		const float snappedPos[3] = { -400.0f, 220.0f, 310.0f };
		const int keptSnapped = FilterBuildupPushCandidates(
			snappedTest, 1, 1, true, true, home, true, enemyBase, true, snappedPos);
		Check(keptSnapped == 1 && std::strcmp(snappedTest[0].kind, "buildup-rally") == 0 &&
			snappedTest[0].pos[0] == -400.0f && snappedTest[0].pos[1] == 220.0f && snappedTest[0].pos[2] == 310.0f,
			"snapped walkable rally coordinate is preserved");
	}
	// Etappe P1-b: Spatial flank separation with hysteresis (2-lane & 3-lane maps like emp_coast)
	// and endgame convergence on the final enemy-cv objective.
	{
		// Symmetric 2-flank map geometry (NF north-west, BE south-east; resources on A & B, center bunker on C).
		const float nfHome[3] = { -7480.0f, 7600.0f, 130.0f };
		const float beHome[3] = { 9152.0f, -4080.0f, 130.0f };
		int sidePoints[4] = { 0, 10, 10, 1 }; // A: 5 res (w=2), B: 5 res (w=2), C: 1 cap (w=1)
		int twoLanes[3] = {};
		Check(PickMapLanes(sidePoints, 2, twoLanes) == 2 && twoLanes[0] == FLANK_A && twoLanes[1] == FLANK_B,
			"P1B-1 2 bot squads on 2-flank + center-flag map pick outer flanks A and B");
		int threeLanesOut[3] = {};
		Check(PickMapLanes(sidePoints, 3, threeLanesOut) == 3 &&
			threeLanesOut[0] == FLANK_A && threeLanesOut[1] == FLANK_B && threeLanesOut[2] == FLANK_C,
			"P1B-2 3 bot squads split across A, B, and C instead of stacking 2 on A");

		// Persistent squad-lane binding with hysteresis prevents mid-match side flipping.
		bool activeSq[kMaxClients] = {};
		bool humanSq[kMaxClients] = {};
		int sqLane[kMaxClients] = {};
		float sqSince[kMaxClients] = {};
		activeSq[1] = true;
		activeSq[2] = true;
		AssignSquadLanesWithHysteresis(activeSq, humanSq, twoLanes, 2, 10.0f, sqLane, sqSince);
		Check(sqLane[1] == FLANK_A && sqLane[2] == FLANK_B,
			"P1B-3 Squad 1 and Squad 2 separate onto Flank A and Flank B");

		// Squad 1 briefly disappears (e.g. hops into vehicles); Squad 2 MUST NOT flip from B to A!
		activeSq[1] = false;
		AssignSquadLanesWithHysteresis(activeSq, humanSq, twoLanes, 2, 20.0f, sqLane, sqSince);
		Check(sqLane[2] == FLANK_B, "P1B-4 Squad 2 holds Flank B when Squad 1 temporarily drops out");

		// Squad 1 returns -> binds directly to empty Flank A; both flanks covered again.
		activeSq[1] = true;
		AssignSquadLanesWithHysteresis(activeSq, humanSq, twoLanes, 2, 25.0f, sqLane, sqSince);
		Check(sqLane[1] == FLANK_A && sqLane[2] == FLANK_B,
			"P1B-5 returning Squad 1 fills empty Flank A while Squad 2 stays on Flank B");

		// ComputeLaneCorridorPoint lands strictly on canonical FLANK_A / FLANK_B from both teams' perspectives.
		float posA_nf[3] = {}, posB_nf[3] = {}, posA_be[3] = {}, posB_be[3] = {};
		Check(ComputeLaneCorridorPoint(nfHome, beHome, FLANK_A, 3200.0f, 0.48f, posA_nf) &&
			FlankSideOf(nfHome, beHome, posA_nf) == FLANK_A,
			"P1B-6a NF Flank A corridor point maps to canonical FLANK_A");
		Check(ComputeLaneCorridorPoint(nfHome, beHome, FLANK_B, 3200.0f, 0.48f, posB_nf) &&
			FlankSideOf(nfHome, beHome, posB_nf) == FLANK_B,
			"P1B-6b NF Flank B corridor point maps to canonical FLANK_B");
		Check(ComputeLaneCorridorPoint(beHome, nfHome, FLANK_A, 3200.0f, 0.48f, posA_be) &&
			FlankSideOf(beHome, nfHome, posA_be) == FLANK_A,
			"P1B-6c BE Flank A corridor point maps to same canonical FLANK_A");
		Check(ComputeLaneCorridorPoint(beHome, nfHome, FLANK_B, 3200.0f, 0.48f, posB_be) &&
			FlankSideOf(beHome, nfHome, posB_be) == FLANK_B,
			"P1B-6d BE Flank B corridor point maps to same canonical FLANK_B");

		// PickSeparatedFlankGoals enforces spatial separation and avoids stacked same-side duplicates.
		PushCandidateSummary sepCands[3];
		sepCands[0] = { 101, { posA_nf[0], posA_nf[1], 130.0f }, "resource", 1.0f };
		sepCands[1] = { 102, { posA_nf[0] + 400.0f, posA_nf[1] + 200.0f, 130.0f }, "resource", 2.0f }; // same-side near 0
		sepCands[2] = { 103, { posB_nf[0], posB_nf[1], 130.0f }, "resource", 3.0f }; // opposite flank B
		int sepSides[3] = {
			FlankSideOf(nfHome, beHome, sepCands[0].pos),
			FlankSideOf(nfHome, beHome, sepCands[1].pos),
			FlankSideOf(nfHome, beHome, sepCands[2].pos)
		};
		int sepPick[kMaxGoals] = {};
		const int sepN = PickSeparatedFlankGoals(sepCands, sepSides, 3, true, false, kFlankMinGoalSeparation, sepPick);
		Check(sepN == 2 && sepPick[0] == 0 && sepPick[1] == 2,
			"P1B-7 PickSeparatedFlankGoals picks Flank A (0) and Flank B (2), never collapsing to two A goals");

		// Same-side fallback refuses to pick two clustered points < kFlankMinGoalSeparation apart.
		PushCandidateSummary clustered[2];
		clustered[0] = { 201, { 1000.0f, 3000.0f, 0.0f }, "own-refinery", 1.0f };
		clustered[1] = { 202, { 1400.0f, 3200.0f, 0.0f }, "own-refinery", 2.0f }; // dist ~ 447 < 1600
		int clSides[2] = { FLANK_A, FLANK_A };
		Check(PickSeparatedFlankGoals(clustered, clSides, 2, true, false, kFlankMinGoalSeparation, sepPick) == 1,
			"P1B-8 clustered same-side fallback collapses to 1 distinct goal instead of duplicate pair");

		// SelectGoalForFlank keeps A on A and B on B; converges both only on single final endgame target.
		const int goalSides2[2] = { FLANK_A, FLANK_B };
		const int goalPop2[2] = { 4, 0 };
		Check(SelectGoalForFlank(FLANK_A, goalSides2, 2, goalPop2, false) == 0 &&
			SelectGoalForFlank(FLANK_B, goalSides2, 2, goalPop2, false) == 1,
			"P1B-9 Flank A takes goal A and Flank B takes goal B");
		const int goalSidesAC[2] = { FLANK_A, FLANK_C };
		const int goalPopAC[2] = { 0, 5 };
		Check(SelectGoalForFlank(FLANK_B, goalSidesAC, 2, goalPopAC, false) == 1,
			"P1B-10 when Flank B temporarily lacks a goal, prefers Center (C) over crossing onto Flank A");
		const int endgameSides[1] = { FLANK_C };
		const int endgamePop[1] = { 4 };
		Check(SelectGoalForFlank(FLANK_A, endgameSides, 1, endgamePop, true) == 0 &&
			SelectGoalForFlank(FLANK_B, endgameSides, 1, endgamePop, true) == 0,
			"P1B-11 final endgame enemy-cv target converges both Flank A and Flank B cleanly");

		// Opening expansion: nearest unrefined resource point per flank (emp_coast geometry).
		{
			// Base start ref (< 2200 HU or FrontShare < 0.12) is excluded.
			Check(BuildupResourceScore(1882.0f, 20331.0f, 0.00f) < 0.0f,
				"P1B-12a NF base start refinery excluded from buildup push");
			Check(BuildupResourceScore(1463.0f, 20170.0f, 0.01f) < 0.0f,
				"P1B-12b BE base start refinery excluded from buildup push");
			// NF Flank A: nearest NW ref (5125) beats mid-north (11539) and NE corner (13841).
			const float nfNearA = BuildupResourceScore(5125.0f, 20174.0f, 0.04f);
			const float nfMidA = BuildupResourceScore(11539.0f, 11138.0f, 0.51f);
			Check(nfNearA > 0.0f && nfMidA > 0.0f && nfNearA < nfMidA,
				"P1B-12c NF Flank A picks nearest ref (5125) before mid-north (11539)");
			// NF Flank B: nearest west coast ref (9085) beats mid-south (10222) and enemy-half SW (proj 0.59).
			const float nfNearB = BuildupResourceScore(9085.0f, 17378.0f, 0.23f);
			const float nfMidB = BuildupResourceScore(10222.0f, 12407.0f, 0.44f);
			const float nfFarB = BuildupResourceScore(16062.0f, 13659.0f, 0.59f);
			Check(nfNearB > 0.0f && nfMidB > 0.0f && nfNearB < nfMidB && nfFarB < 0.0f,
				"P1B-12d NF Flank B picks nearest west ref (9085) and excludes enemy-half corner");
			// BE Flank B: nearest SE cliff ref (4944, share=0.19) is included and beats far SW (13659).
			const float beNearB = BuildupResourceScore(4944.0f, 20813.0f, 0.01f);
			const float beFarB = BuildupResourceScore(13659.0f, 16062.0f, 0.41f);
			Check(beNearB > 0.0f && beFarB > 0.0f && beNearB < beFarB,
				"P1B-12e BE Flank B picks nearest SE ref (4944) before far SW (13659)");
		}

		// GoalForRoam: combat bots follow RoleGoal, idle field engineers follow their flank push goal.
		{
			Board rb;
			rb.flanks = true;
			rb.pushCount = 2;
			rb.push[0].entity = 193;
			rb.pushSide[0] = FLANK_A;
			rb.push[1].entity = 202;
			rb.pushSide[1] = FLANK_B;
			rb.role[2] = ROLE_PUSH;
			rb.goal[2] = 0;
			rb.flank[2] = FLANK_A;
			rb.role[3] = ROLE_PUSH;
			rb.goal[3] = 1;
			rb.flank[3] = FLANK_B;
			rb.role[4] = ROLE_NONE; // idle field engineer on Flank B
			rb.goal[4] = -1;
			rb.flank[4] = FLANK_B;
			rb.role[5] = ROLE_DEFENSE;
			rb.base.entity = 236;
			Check(GoalForRoam(rb, 2) == &rb.push[0], "P1B-13a push bot on Flank A roams to Flank A goal");
			Check(GoalForRoam(rb, 3) == &rb.push[1], "P1B-13b push bot on Flank B roams to Flank B goal");
			Check(GoalForRoam(rb, 4) == &rb.push[1], "P1B-13c idle field engineer on Flank B follows Flank B push goal");
			Check(GoalForRoam(rb, 5) == nullptr, "P1B-13d ROLE_DEFENSE leaves defense handling untouched");
		}

		// TODO 60: Real emp_dmz_b1.bsp coordinates — both CVs sit in the North (Y ~ 6016..6336)
		// so classic ±1000 collapses Mid & South into FLANK_B; ComputeMapLateralBounds splits
		// North -> A, Mid -> C, South -> B cleanly (and ComputeLaneCorridorPoint matches each lane).
		{
			const float nfCv[3] = { 12768.0f, 6016.0f, 978.0f };
			const float beCv[3] = { -12032.0f, 6336.0f, 897.0f };
			const float dmzPts[][3] = {
				{      0.0f,  13248.0f, 0.0f }, // northflag
				{   7424.0f,   9232.0f, 0.0f }, // north ref NF
				{  -7424.0f,   9232.0f, 0.0f }, // north ref BE
				{      0.0f,  -2624.0f, 0.0f }, // midflag
				{   5696.0f,  -1984.0f, 0.0f }, // mid ref NF
				{  -5696.0f,  -1984.0f, 0.0f }, // mid ref BE
				{  13044.0f,  -1520.0f, 0.0f }, // mid outer ref NF
				{ -13044.0f,  -1520.0f, 0.0f }, // mid outer ref BE
				{      0.0f, -11776.0f, 0.0f }, // southflag
				{   3132.0f, -10816.0f, 0.0f }, // south ref NF
				{  -3132.0f, -10816.0f, 0.0f }, // south ref BE
				{  13182.0f,  -8824.0f, 0.0f }, // south outer ref NF
				{ -13182.0f,  -8824.0f, 0.0f }  // south outer ref BE
			};
			const LateralLaneBounds b = ComputeMapLateralBounds(nfCv, beCv, dmzPts, 13);
			Check(b.valid && b.span > 24000.0f, "TODO60-1 emp_dmz_b1 computes valid adaptive lateral bounds");
			Check(FlankSideOfWithBounds(nfCv, beCv, dmzPts[0], b) == FLANK_A &&
				FlankSideOfWithBounds(nfCv, beCv, dmzPts[1], b) == FLANK_A,
				"TODO60-2 emp_dmz_b1 North flag & North ref map to FLANK_A");
			Check(FlankSideOfWithBounds(nfCv, beCv, dmzPts[3], b) == FLANK_C &&
				FlankSideOfWithBounds(nfCv, beCv, dmzPts[4], b) == FLANK_C,
				"TODO60-3 emp_dmz_b1 Mid flag & Mid ref map to FLANK_C");
			Check(FlankSideOfWithBounds(nfCv, beCv, dmzPts[8], b) == FLANK_B &&
				FlankSideOfWithBounds(nfCv, beCv, dmzPts[9], b) == FLANK_B,
				"TODO60-4 emp_dmz_b1 South flag & South ref map to FLANK_B");
			// Identical mapping seen from BE's perspective too!
			Check(FlankSideOfWithBounds(beCv, nfCv, dmzPts[0], b) == FLANK_A &&
				FlankSideOfWithBounds(beCv, nfCv, dmzPts[3], b) == FLANK_C &&
				FlankSideOfWithBounds(beCv, nfCv, dmzPts[8], b) == FLANK_B,
				"TODO60-5 emp_dmz_b1 lane sides are symmetric between NF and BE");
			// Synthetic corridor points land back in their own lane even on offset CV maps.
			float cA[3] = {}, cB[3] = {}, cC[3] = {};
			Check(ComputeLaneCorridorPoint(nfCv, beCv, FLANK_A, 2500.0f, 0.50f, cA, &b) &&
				FlankSideOfWithBounds(nfCv, beCv, cA, b) == FLANK_A &&
				ComputeLaneCorridorPoint(nfCv, beCv, FLANK_B, 2500.0f, 0.50f, cB, &b) &&
				FlankSideOfWithBounds(nfCv, beCv, cB, b) == FLANK_B &&
				ComputeLaneCorridorPoint(nfCv, beCv, FLANK_C, 2500.0f, 0.50f, cC, &b) &&
				FlankSideOfWithBounds(nfCv, beCv, cC, b) == FLANK_C,
				"TODO60-6 ComputeLaneCorridorPoint with LateralLaneBounds stays inside each lane A/B/C");
			// Narrow linear map stays valid=false (classic behavior preserved).
			const float linHome[3] = { -5000.0f, 0.0f, 0.0f };
			const float linEnemy[3] = { 5000.0f, 0.0f, 0.0f };
			const float linPts[][3] = { { -2000.0f, 200.0f, 0.0f }, { 0.0f, -300.0f, 0.0f }, { 2000.0f, 100.0f, 0.0f } };
			Check(!ComputeMapLateralBounds(linHome, linEnemy, linPts, 3).valid,
				"TODO60-7 narrow linear map leaves LateralLaneBounds invalid (classic ±1000 fallback)");
		}

		// TODO 63: Finished own building < 50% HP triggers squad defense with 75% hysteresis;
		// unfinished placements NEVER trigger false defense alarms.
		{
			Check(!ShouldDefendDamagedBuilding(false, 40, 250, false),
				"TODO63-1 unfinished building at 16% HP never triggers defense");
			Check(!ShouldDefendDamagedBuilding(true, 130, 250, false),
				"TODO63-2 finished building at 52% HP does not trigger defense");
			Check(ShouldDefendDamagedBuilding(true, 120, 250, false),
				"TODO63-3 finished building at 48% HP (< 50%) triggers defense");
			Check(ShouldDefendDamagedBuilding(true, 170, 250, true),
				"TODO63-4 hysteresis holds defense at 68% HP until repaired >= 75%");
			Check(!ShouldDefendDamagedBuilding(true, 190, 250, true),
				"TODO63-5 defense clears cleanly once repaired to 76% HP (>= 75%)");

			Board db;
			db.flanks = true;
			db.pushCount = 2;
			db.push[0].entity = 100; db.push[0].kind = "flag"; db.pushSide[0] = FLANK_A;
			db.push[1].entity = 101; db.push[1].kind = "flag"; db.pushSide[1] = FLANK_B;
			db.laneDefend[FLANK_B].entity = 555;
			db.laneDefend[FLANK_B].kind = "barracks";
			db.role[2] = ROLE_PUSH; db.goal[2] = 0; db.flank[2] = FLANK_A; // Squad A keeps pushing A
			db.role[3] = ROLE_PUSH; db.goal[3] = 1; db.flank[3] = FLANK_B; // Squad B defends B barracks
			db.role[4] = ROLE_NONE; db.goal[4] = -1; db.flank[4] = FLANK_B; // Lane B Engineer repairs B barracks
			Check(RoleGoal(db, 2) == &db.push[0] && LaneBuildingDefendGoal(db, 2) == nullptr,
				"TODO63-6 Flank A squad keeps pushing Flank A while Flank B defends its own barracks");
			Check(RoleGoal(db, 3) == &db.laneDefend[FLANK_B] && GoalForRoam(db, 3) == &db.laneDefend[FLANK_B],
				"TODO63-7 Flank B squad redirects immediately to defend Flank B damaged barracks");
			Check(GoalForRoam(db, 4) == &db.laneDefend[FLANK_B] && LaneBuildingDefendGoal(db, 4) == &db.laneDefend[FLANK_B],
				"TODO63-8 Flank B field Engineer rushes to repair & defend Flank B damaged barracks");
		}

		// TODO 70 (Wave 2): BASE_SIEGE main-base defense mode, fair emergency kill-spawn, tank recall <= 5000 HU.
		{
			Check(IsMainBaseCoreKind("cv") && IsMainBaseCoreKind("factory") &&
				IsMainBaseCoreKind("barracks") && IsMainBaseCoreKind("radar") &&
				!IsMainBaseCoreKind("refinery") && !IsMainBaseCoreKind("armory") &&
				!IsMainBaseCoreKind("repairpad"),
				"TODO70-1 IsMainBaseCoreKind covers only CV/VF/Barracks/Radar");

			BaseSiegeInput bs;
			Check(!BaseSiegeTriggered(bs), "TODO70-2 calm base does not trigger BASE_SIEGE");
			bs.enemyVehiclesNearBase = 1; bs.enemyTotalNearBase = 3; bs.coreBuildingDamagedBelowThreshold = false;
			Check(!BaseSiegeTriggered(bs), "TODO70-3 1 vehicle + healthy base + 3 total enemies stays normal BASE_ALERT");
			bs.enemyVehiclesNearBase = 2; bs.enemyTotalNearBase = 2;
			Check(BaseSiegeTriggered(bs), "TODO70-4 >= 2 enemy vehicles in main base triggers BASE_SIEGE");
			bs = BaseSiegeInput(); bs.enemyTotalNearBase = 4;
			Check(BaseSiegeTriggered(bs), "TODO70-5 >= 4 total enemies in main base triggers BASE_SIEGE");
			bs = BaseSiegeInput(); bs.enemyVehiclesNearBase = 1; bs.enemyTotalNearBase = 1;
			bs.coreBuildingDamagedBelowThreshold = true;
			Check(BaseSiegeTriggered(bs), "TODO70-6 >= 1 enemy vehicle + core building < 60% HP triggers BASE_SIEGE");
			bs = BaseSiegeInput(); bs.cvUnderSiege = true;
			Check(BaseSiegeTriggered(bs), "TODO70-7 legacy CV-critical all-defend also activates BASE_SIEGE");

			BaseSiegeKillSpawnInput ks;
			ks.enabled = true; ks.baseSiegeActive = true; ks.alive = true; ks.onFoot = true;
			ks.isGrenadier = true; ks.sinceCombat = 8.0f; ks.distToBase = 6500.0f; ks.savedDistance = 5500.0f;
			ks.ticketsKnown = true; ks.tickets = 180.0f; ks.ticketsMax = 285.0f;
			Check(BaseSiegeKillSpawnBlock(ks) == nullptr,
				"TODO70-8 far out-of-sight Grenadier (>= 6 s out of combat) may emergency kill-spawn during BASE_SIEGE");
			BaseSiegeKillSpawnInput kTest = ks;
			kTest.isGrenadier = false; kTest.isEngineer = true;
			Check(BaseSiegeKillSpawnBlock(kTest) == nullptr,
				"TODO70-9 far out-of-sight Engineer may emergency kill-spawn to repair besieged base");
			kTest = ks; kTest.isGrenadier = false; kTest.isEngineer = false;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "wrong-class") == 0,
				"TODO70-10 Rifleman/Scout never emergency kill-spawn during BASE_SIEGE");
			kTest = ks; kTest.inEnemySight = true;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "enemy-sight") == 0,
				"TODO70-11 strict fair-play blocks kill-spawn in enemy sight");
			kTest = ks; kTest.sinceCombat = 4.5f;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "combat") == 0,
				"TODO70-12 strict fair-play blocks kill-spawn < 6 s after combat");
			kTest = ks; kTest.nearUncapturedFlag = true;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "capturing-flag") == 0,
				"TODO70-13 bot capturing enemy flag does not kill-spawn");
			kTest = ks; kTest.siegeKillSpawnsUsed = 3;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "siege-cap") == 0,
				"TODO70-14 siege kill-spawn capped at max 3 bots per siege");
			kTest = ks; kTest.siegeGrenadiersUsed = 2;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "grenadier-cap") == 0,
				"TODO70-15 max 2 Grenadiers leaves room for an Engineer to repair");
			kTest = ks; kTest.distToBase = 2800.0f;
			Check(std::strcmp(BaseSiegeKillSpawnBlock(kTest), "near-base") == 0,
				"TODO70-16 bot < 3500 HU from base walks back instead of kill-spawning");

			Check(ShouldRecallVehicleForBaseSiege(true, false, false, false, false, true, 3200.0f),
				"TODO70-17 combat tank <= 5000 HU drives home during BASE_SIEGE");
			Check(!ShouldRecallVehicleForBaseSiege(true, false, false, false, false, true, 6500.0f),
				"TODO70-18 combat tank > 5000 HU stays at front during normal BASE_SIEGE");
			Check(ShouldRecallVehicleForBaseSiege(true, true, false, false, false, true, 9000.0f),
				"TODO70-19 CV-critical all-defend still recalls distant combat tanks");
			Check(!ShouldRecallVehicleForBaseSiege(true, false, false, false, true, true, 3200.0f),
				"TODO70-20 Spawn-APC is not recalled into enemy base-siege tanks");
			Check(!ShouldRecallVehicleForBaseSiege(true, false, false, false, false, true, 600.0f),
				"TODO70-21 tank already <= 900 HU at base keeps normal combat targeting");
		}

		// TODO 72 (Wave 2): Sector-order hold window prevents back-and-forth oscillation.
		{
			Check(ShouldKeepSectorOrder(true, true, false, 6.0f, 3500.0f),
				"TODO72-1 holds active sector order during 12 s minimum hold window");
			Check(!ShouldKeepSectorOrder(true, true, false, 14.0f, 3500.0f),
				"TODO72-2 allows goal switch after 12 s when still far from old spot");
			Check(ShouldKeepSectorOrder(true, true, false, 16.0f, 450.0f),
				"TODO72-3 keeps order up to 22 s when bot is already < 700 HU from arrival");
			Check(!ShouldKeepSectorOrder(true, true, true, 2.0f, 300.0f),
				"TODO72-4 emergency switch (BASE_SIEGE / core alert / APC focus) bypasses hold window");
			Check(!ShouldKeepSectorOrder(true, false, false, 2.0f, 300.0f),
				"TODO72-5 lost/captured previous target bypasses hold window immediately");
		}

		// Playtest 10.12.: Smart buildup gate, 4-squad lane balancing, 4th distinct real goal,
		// local alertHold, own-lane flag hold after capture, sticky locality fallback, and VF grace map exemption.
		{
			// Zero own-half expansion objectives (e.g. emp_rainbowroad) never trigger buildup lockdown.
			Check(!ShouldRestrictBuildupToOwnHalf(true, false, 20.0f, 0, 2),
				"PT1012-1 no buildup lockdown when map has no own-half expansion objectives");
			Check(ShouldRestrictBuildupToOwnHalf(true, true, 40.0f, 0, 3),
				"PT1012-2 buildup active early when real own-half objectives exist");
			Check(!ShouldRestrictBuildupToOwnHalf(true, true, 95.0f, 1, 3),
				"PT1012-3 buildup releases after 90 s once 1 forward barracks stands");
			Check(!ShouldRestrictBuildupToOwnHalf(true, true, 155.0f, 0, 3),
				"PT1012-4 buildup releases after 150 s ceiling even without forward barracks");

			// 4th squad balances by member headcount / flag-lane priority instead of always piling onto A.
			bool active4[kMaxClients] = {};
			bool human4[kMaxClients] = {};
			int members4[kMaxClients] = {};
			int sqLane4[kMaxClients] = {};
			float sqSince4[kMaxClients] = {};
			const int threeLanesArr[3] = { FLANK_A, FLANK_B, FLANK_C };
			const int lanePrio[4] = { 0, 0, 0, 3 }; // Center C has capture flag
			active4[1] = active4[2] = active4[3] = active4[4] = true;
			members4[1] = 4; members4[2] = 3; members4[3] = 4; members4[4] = 3;
			AssignSquadLanesWithHysteresis(active4, human4, threeLanesArr, 3, 10.0f, sqLane4, sqSince4, members4, lanePrio);
			Check(sqLane4[1] == FLANK_A && sqLane4[2] == FLANK_B && sqLane4[3] == FLANK_C && sqLane4[4] == FLANK_B,
				"PT1012-5 4th squad joins least-populated lane (B with 3 bots) instead of stacking on A (4 bots)");

			// Equal member count -> 4th squad breaks tie toward flag-priority lane C.
			int sqLane4b[kMaxClients] = {};
			float sqSince4b[kMaxClients] = {};
			members4[2] = 4;
			AssignSquadLanesWithHysteresis(active4, human4, threeLanesArr, 3, 10.0f, sqLane4b, sqSince4b, members4, lanePrio);
			Check(sqLane4b[4] == FLANK_C,
				"PT1012-6 with equal lane headcount, 4th squad reinforces flag-priority lane C");

			// PickSeparatedFlankGoals with maxPicks=4 picks 4th spatially distinct real goal.
			PushCandidateSummary fourCands[4];
			fourCands[0] = { 10, { 0.0f, 6000.0f, 0.0f }, "enemy-refinery", 1.0f };
			fourCands[1] = { 11, { 0.0f, -6000.0f, 0.0f }, "enemy-refinery", 2.0f };
			fourCands[2] = { 12, { 0.0f, 0.0f, 0.0f }, "flag", 3.0f };
			fourCands[3] = { 13, { 4000.0f, 6000.0f, 0.0f }, "enemy-rax", 4.0f };
			const int fourSides[4] = { FLANK_A, FLANK_B, FLANK_C, FLANK_A };
			int fourPick[kMaxGoals] = {};
			Check(PickSeparatedFlankGoals(fourCands, fourSides, 4, true, true, kFlankMinGoalSeparation, fourPick, kMaxGoals) == 4,
				"PT1012-7 PickSeparatedFlankGoals picks 4th distinct real objective when maxPicks=4");

			// alertHold locality: only owning flank answers if that flank has a squad.
			Check(ShouldSquadAnswerHoldAlert(FLANK_B, FLANK_B, true),
				"PT1012-8 owning lane squad answers hold alert");
			Check(!ShouldSquadAnswerHoldAlert(FLANK_A, FLANK_B, true),
				"PT1012-9 opposite lane squad is NOT pulled cross-map when alert lane has a squad");
			Check(ShouldSquadAnswerHoldAlert(FLANK_A, FLANK_B, false),
				"PT1012-10 other lane helps only when alert lane has no squad");

			// Own-lane flag hold after capture (emp_coast flag:169 captured -> FLANK_C moves to hold[]).
			Goal holdGoals[2];
			holdGoals[0].entity = 169; holdGoals[0].kind = "flag";
			holdGoals[1].entity = 397; holdGoals[1].kind = "own-refinery";
			const int holdSidesC[2] = { FLANK_C, FLANK_B };
			const int pushSidesAB[2] = { FLANK_A, FLANK_B };
			int holdIdx = -1;
			Check(ShouldHoldOwnLaneFlagWhenPushCleared(FLANK_C, pushSidesAB, 2, holdGoals, holdSidesC, 2, holdIdx) && holdIdx == 0,
				"PT1012-11 Squad C holds own captured center flag when push[] has no FLANK_C target");
			Check(!ShouldHoldOwnLaneFlagWhenPushCleared(FLANK_B, pushSidesAB, 2, holdGoals, holdSidesC, 2, holdIdx),
				"PT1012-12 Squad B keeps pushing while push[] has a FLANK_B target");

			// Sticky + locality goal fallback prevents Squad C ping-pong between Side B and Side A.
			Goal pushGoalsAB[2];
			pushGoalsAB[0].entity = 294; pushGoalsAB[0].pos[0] = 5500.0f; pushGoalsAB[0].pos[1] = 11000.0f; pushGoalsAB[0].kind = "enemy-refinery";
			pushGoalsAB[1].entity = 190; pushGoalsAB[1].pos[0] = -3200.0f; pushGoalsAB[1].pos[1] = -1100.0f; pushGoalsAB[1].kind = "resource";
			const int popZero[2] = { 0, 0 };
			const float nearB[3] = { -1000.0f, 0.0f, 0.0f };
			Check(SelectGoalForFlank(FLANK_C, pushSidesAB, 2, popZero, false, pushGoalsAB, -1, nearB) == 1,
				"PT1012-13 locality tie-break picks closer real push goal");
			Check(SelectGoalForFlank(FLANK_C, pushSidesAB, 2, popZero, false, pushGoalsAB, 294, nearB) == 0,
				"PT1012-14 sticky squad push goal prevents ping-ponging across flanks");

			// MapDisablesVehicleGrace: disables VF grace on rainbowroad and monochromeroad (all versions).
			Check(MapDisablesVehicleGrace("emp_rainbowroad"), "PT1012-15 disables vf_grace on emp_rainbowroad");
			Check(MapDisablesVehicleGrace("emp_rainbowroad_v2_rc1"), "PT1012-16 disables vf_grace on rainbowroad variants");
			Check(MapDisablesVehicleGrace("emp_monochromeroad"), "PT1012-17 disables vf_grace on emp_monochromeroad");
			Check(MapDisablesVehicleGrace("EMP_MONOCHROMEROAD_B4"), "PT1012-18 case-insensitive monochromeroad exemption");
			Check(!MapDisablesVehicleGrace("emp_coast") && !MapDisablesVehicleGrace("emp_crossroads"),
				"PT1012-19 normal maps keep vf_grace active");

			// Palmbay blocker 3A: cap vf_grace to early infantry-opening window (360 s curtime).
			Check(EffectiveVehicleGraceForMatchTime(90.0f, false, 100.0f, 100.0f) == 90.0f,
				"PB-3A-1 early/fast-econ VF at t=100 keeps full 90 s infantry opening grace");
			Check(EffectiveVehicleGraceForMatchTime(90.0f, false, 300.0f, 300.0f) == 60.0f,
				"PB-3A-2 mid-opening VF at t=300 tapers grace smoothly to end at 360 s");
			Check(EffectiveVehicleGraceForMatchTime(90.0f, false, 330.0f, 300.0f) == 60.0f,
				"PB-3A-3 grace latched to factoryAt=300 stays constant while now advances");
			Check(EffectiveVehicleGraceForMatchTime(90.0f, false, 505.0f, 505.0f) == 0.0f,
				"PB-3A-4 late real-econ VF at t=505 spawns vehicles immediately (0 s grace)");
			Check(EffectiveVehicleGraceForMatchTime(90.0f, true, 100.0f, 100.0f) == 0.0f &&
				EffectiveVehicleGraceForMatchTime(0.0f, false, 100.0f, 100.0f) == 0.0f,
				"PB-3A-5 map-exempt and disabled cvar remain 0 s");
		}
	}
	if (g_failures == 0)
		std::printf("team director tests PASS\n");
	return g_failures == 0 ? 0 : 1;
}
