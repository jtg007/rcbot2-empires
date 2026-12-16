// Team director (TODO 5.4 / 5.8 / 5.28): one small picture of the situation per team ("blackboard"),
// rebuilt every ~1.5 s from that team's own buildings, CV and capture points. Other modules only read it:
// the seated bot commander orders the roles (bot_empires_commander_orders.cpp), the spawn choice prefers
// the base on an alert (resolveEmpiresLiveSpawnId) and free defenders walk to the threatened building
// (pickEmpiresNavmeshGoal). Kill-spawn re-deploys a defender or a far vehicle buyer by `kill`.
//
// This header is SDK-free (unit test: scripts/run_team_director_tests.sh); the runtime is in
// bot_empires_team_director.cpp.
#ifndef BOT_EMPIRES_TEAM_DIRECTOR_H
#define BOT_EMPIRES_TEAM_DIRECTOR_H

#include "bot_empires_anti_vehicle.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace EmpiresTeamDirector
{
constexpr int kMaxClients = 65; // client indices 1..64
constexpr int kMaxGoals = 4;

enum Phase
{
	PHASE_PUSH = 0,     // normal expansion / push
	PHASE_BASE_ALERT,   // own CV, base building or refinery hit, or enemies / enemy buildings next to it
	PHASE_STABILIZE     // a core building was just lost, CV badly hurt or tickets low
};

enum Role
{
	ROLE_NONE = 0,  // not a free infantry bot (commander, engineer, EngiBot, driver, foreign order)
	ROLE_PUSH,
	ROLE_HOLD,
	ROLE_DEFENSE
};

inline const char* PhaseName(int phase)
{
	switch (phase)
	{
	case PHASE_BASE_ALERT: return "BASE_ALERT";
	case PHASE_STABILIZE: return "STABILIZE";
	default: return "PUSH";
	}
}

inline const char* RoleName(int role)
{
	switch (role)
	{
	case ROLE_PUSH: return "push";
	case ROLE_HOLD: return "hold";
	case ROLE_DEFENSE: return "defense";
	default: return "none";
	}
}

struct RoleSplit
{
	int push = 0;
	int hold = 0;
	int defense = 0;
};

// ~50 % push, ~30 % hold, ~20 % defense of the free infantry; at least 1 defender from 8 team bots and
// 2 from 12. An alert puts about a third on defense, STABILIZE shifts push to hold. Without a hold goal
// the hold share pushes. leanDefense: the standing defender share is floor(0.2 n), so 3-4 free bots all go
// forward without an alert (crossroads 165502: 3 free bots per team as push/hold/defense, the defenders
// gave half of all 30 s defend-holds, 27 of 52, idle at home).
// leanDefense 2: no standing defender at all in the calm PUSH phase (11v11 20261126-114928: 1 defense +
// hold at the base refinery parked bots at home with no enemy known); STABILIZE and alerts as before.
inline RoleSplit SplitRoles(int eligible, int teamBots, int phase, bool haveHold, int leanDefense = 0)
{
	RoleSplit split;
	if (eligible <= 0)
		return split;
	int defense = leanDefense ? eligible / 5 : (eligible * 2 + 5) / 10; // floor / round(0.2 n)
	if (teamBots >= 8 && defense < 1)
		defense = 1;
	if (teamBots >= 12 && defense < 2)
		defense = 2;
	if (leanDefense >= 2 && phase == PHASE_PUSH)
		defense = 0;
	if (phase == PHASE_STABILIZE && eligible >= 3 && defense < 1)
		defense = 1;
	if (defense > eligible - 1)
		defense = eligible - 1; // somebody always pushes
	// Alert override: the threatened building always gets an answer, in small teams (5 bots, one free
	// infantryman, palmbay 160030: alert with roles 1/0/0) the only free bot defends; 2 from 4 free bots,
	// about a third in bigger teams.
	if (phase == PHASE_BASE_ALERT)
	{
		int want = eligible >= 4 ? 2 : 1;
		if (want < (eligible + 2) / 3)
			want = (eligible + 2) / 3;
		if (want > eligible)
			want = eligible;
		if (defense < want)
			defense = want;
	}
	if (defense < 0)
		defense = 0;
	const int rest = eligible - defense;
	// hold = round(rest * 3/8) (30 % of the whole is 3/8 of the 80 % left), STABILIZE: half.
	int hold = phase == PHASE_STABILIZE ? (rest + 1) / 2 : (rest * 3 + 4) / 8;
	if (hold > rest - 1)
		hold = rest - 1;
	if (hold < 0 || !haveHold)
		hold = 0;
	split.defense = defense;
	split.hold = hold;
	split.push = rest - hold;
	return split;
}

// Alert target switch: a new alert, the same building, damage, a stronger threat or an alert building
// without own trigger for kAlertSwitchSeconds takes the target over; a weaker threat elsewhere only keeps
// the alert alive (with the 40 s alert hold an infantry alert at a forward refinery kept defenders there
// while an enemy vehicle stood at the CV).
constexpr float kAlertSwitchSeconds = 10.0f;
inline bool AlertTakesOver(bool alertActive, bool sameEntity, bool damage, int score, int alertScore,
	float alertQuietSeconds)
{
	// Scores are tier*10 + building weight: only a real step (one more enemy, a worse threat) switches,
	// not the weight alone (palmbay 174745: barracks 414 -> cv 415 at the same base).
	return !alertActive || sameEntity || damage || score >= alertScore + 10 || alertQuietSeconds > kAlertSwitchSeconds;
}

// Position of a point between the own base (0) and the enemy base (1), from its 2D distances to both.
inline float FrontShare(float distHome, float distEnemy)
{
	const float sum = distHome + distEnemy;
	return sum > 0.0f ? distHome / sum : 0.0f;
}

// Free resource point as a push goal without flags: only from just before the middle on (not on the
// own half; palmbay 160030: NF pushed resource 84/86, BE 95/46/92, each on its own half, 1 kill in the
// match against 38 without orders), the middle first. Lower is better, < 0 = not a push goal.
inline float ResourcePushScore(float distHome, float distEnemy)
{
	const float share = FrontShare(distHome, distEnemy);
	if (share < 0.4f)
		return -1.0f;
	return share > 0.55f ? share - 0.55f : 0.55f - share;
}

// Opening / buildup resource expansion score (lower is better, < 0 = excluded).
// During buildup each flank expands outward from its base step-by-step: always pick the nearest
// unrefined resource point outside the home-base start refinery (distHome >= kLaneRefineryMinDist
// and FrontShare >= kBuildupResourceMinShare) up to kLaneOwnHalfFraction. Once a refinery stands on
// that point, it becomes taken and the squad naturally advances to the next-nearest free point.
constexpr float kBuildupResourceMinShare = 0.12f;
inline float BuildupResourceScore(float distHome, float distEnemy, float axisFraction,
	float minHomeDist = 2200.0f, float maxAxisFraction = 0.55f)
{
	if (distHome < minHomeDist)
		return -1.0f;
	if (FrontShare(distHome, distEnemy) < kBuildupResourceMinShare)
		return -1.0f;
	if (axisFraction > maxAxisFraction)
		return -1.0f;
	return distHome;
}

// A bot keeps a new role at least this long (palmbay 163951/164001: up to 8 push<->defense swaps per bot,
// median ~12 s, every front-refinery alert pulled the only pusher back).
constexpr float kRoleMinSeconds = 40.0f;

// Stable assignment: a locked bot (role younger than kRoleMinSeconds) keeps it even over the split; then
// a bot keeps its previous role while that role still has room; the rest fill the roles in the order
// defense, hold, push. If the split wants defenders and all bots are locked elsewhere, one bot of the
// biggest other role breaks its lock (an alert always gets an answer). prev/out hold count entries
// (ROLE_* values), locked may be nullptr.
inline void AssignRoles(const int* prev, const bool* locked, int count, const RoleSplit& split, int* out)
{
	int room[4] = { 0, split.push, split.hold, split.defense };
	for (int i = 0; i < count; ++i)
	{
		out[i] = ROLE_NONE;
		const int role = prev[i];
		if (locked != nullptr && locked[i] && role >= ROLE_PUSH && role <= ROLE_DEFENSE)
		{
			out[i] = role;
			--room[role];
		}
	}
	for (int i = 0; i < count; ++i)
	{
		if (out[i] != ROLE_NONE)
			continue;
		const int role = prev[i];
		if (role >= ROLE_PUSH && role <= ROLE_DEFENSE && room[role] > 0)
		{
			out[i] = role;
			--room[role];
		}
	}
	const int order[3] = { ROLE_DEFENSE, ROLE_HOLD, ROLE_PUSH };
	for (int i = 0; i < count; ++i)
	{
		if (out[i] != ROLE_NONE)
			continue;
		for (const int role : order)
			if (room[role] > 0)
			{
				out[i] = role;
				--room[role];
				break;
			}
		if (out[i] == ROLE_NONE)
			out[i] = prev[i] >= ROLE_PUSH && prev[i] <= ROLE_DEFENSE ? prev[i] : ROLE_PUSH;
	}
	if (split.defense <= 0 || count <= 0)
		return;
	int have[4] = {};
	for (int i = 0; i < count; ++i)
		++have[out[i]];
	if (have[ROLE_DEFENSE] > 0)
		return;
	const int from = have[ROLE_HOLD] >= have[ROLE_PUSH] ? ROLE_HOLD : ROLE_PUSH;
	for (int i = count - 1; i >= 0; --i)
		if (out[i] == from)
		{
			out[i] = ROLE_DEFENSE;
			return;
		}
}

inline void AssignRoles(const int* prev, int count, const RoleSplit& split, int* out)
{
	AssignRoles(prev, nullptr, count, split, out);
}

// Apply goal availability and all-defend override to a computed RoleSplit (single source of truth
// shared by tickTeamDirector and offline unit tests).
inline RoleSplit ApplyGoalAvailabilityToSplit(RoleSplit split, int pushCount, int holdCount,
	bool allDefend, int totalFree)
{
	if (pushCount == 0)
	{
		if (holdCount > 0)
			split.hold += split.push;
		else
			split.defense += split.push;
		split.push = 0;
	}
	if (allDefend)
	{
		split.defense = totalFree;
		split.hold = 0;
		split.push = 0;
	}
	return split;
}

// Kill-spawn rules (TODO 5.28 / Wave 1 fair-play): living bots never suicide/kill-spawn
// in the open field (no disappearing into thin air for vf-buyer or base-defense).
constexpr float kKillSpawnMinSaved = 3800.0f;     // spawn must be this much closer to the goal than the bot
constexpr float kKillSpawnNoCombat = 6.0f;        // no damage taken / enemy seen for this long
constexpr float kKillSpawnBotCooldown = 90.0f;    // per bot
constexpr float kKillSpawnTeamCooldown = 15.0f;   // one per team in this window
constexpr float kKillSpawnMinTickets = 20.0f;
constexpr float kKillSpawnMinTicketShare = 0.25f;
constexpr float kKillSpawnEmergencySaved = 1500.0f;      // TODO 32 all-in defense
constexpr float kKillSpawnEmergencyTeamCooldown = 2.0f;

// Live vehicle buyer rules (Wave 1 + Wave 3 fallback): a living bot walks to the VF to buy if it
// is already near the base/VF (< 1800 HU) and out of enemy sight; otherwise leave the slot for the
// next naturally killed bot spawning at the base/VF. Wave 3: if a buy stays ready for >= 25 s with
// no spawn/nearby buyer taking it, allow exactly ONE free out-of-combat non-engineer to walk to
// the VF on foot (GOTO_FACTORY, NO kill-spawn!).
constexpr float kLiveVehicleBuyMaxBaseDist = 1800.0f;
constexpr float kLiveVehicleBuyFallbackWaitSeconds = 25.0f;

inline bool CanStartLiveVehicleBuy(float distToBaseOrVf, bool enemyVisibleOrRecentCombat)
{
	return distToBaseOrVf >= 0.0f && distToBaseOrVf < kLiveVehicleBuyMaxBaseDist && !enemyVisibleOrRecentCombat;
}

inline bool CanStartLiveVehicleBuy(float distToBaseOrVf, bool enemyVisibleOrRecentCombat,
	float buyReadyWaitSeconds, bool anotherFarBuyerActive)
{
	if (enemyVisibleOrRecentCombat || !(distToBaseOrVf >= 0.0f))
		return false;
	if (distToBaseOrVf < kLiveVehicleBuyMaxBaseDist)
		return true;
	return buyReadyWaitSeconds >= kLiveVehicleBuyFallbackWaitSeconds && !anotherFarBuyerActive;
}

// Wave 3 (Task 6): EngiBot build/repair rate duty-cycle helper (clamped to [0.1, 1.0]).
// Returns true during the active share of each 1.0 s cycle so server admins can tune EngiBot
// construction/repair speed without patching weapon binaries.
inline bool EngibotBuildDutyActive(float curtime, float buildRate)
{
	if (buildRate >= 0.99f)
		return true;
	const float clamped = buildRate < 0.1f ? 0.1f : buildRate;
	const float phase = curtime - std::floor(curtime);
	return phase < clamped;
}

// Reserve 1-2 free server slots so bots + spectators never completely fill the server
// and block real humans from connecting (Wave 1).
inline int ReservedHumanJoinSlots(int maxClients)
{
	if (maxClients <= 2)
		return 0;
	if (maxClients <= 6)
		return 1;
	return 2;
}

inline int MaxNormalBotsWithSlotReserve(int desiredBots, int maxClients,
	int totalConnected, int currentNormalBots)
{
	const int reserve = ReservedHumanJoinSlots(maxClients);
	const int nonNormalClients = totalConnected - currentNormalBots;
	const int slotCap = maxClients - reserve - (nonNormalClients > 0 ? nonNormalClients : 0);
	const int clampedCap = slotCap > 0 ? slotCap : 0;
	if (desiredBots < 0)
		return 0;
	return desiredBots < clampedCap ? desiredBots : clampedCap;
}

struct KillSpawnInput
{
	bool enabled = true;
	bool alive = false;
	bool onFoot = false;
	bool busy = false;          // build / repair / revive job, commander duty
	bool foreignOrder = false;  // an order of a human (or someone else) stands
	float sinceCombat = 0.0f;
	float savedDistance = 0.0f;
	bool ticketsKnown = false;
	float tickets = 0.0f;
	float ticketsMax = 0.0f;
	float sinceOwnKillSpawn = 1.0e9f;
	float sinceTeamKillSpawn = 1.0e9f;
	bool emergency = false;     // TODO 32 all-in base defense: no field suicide when visible/in combat
	bool inOpenField = true;    // living bots in the open field never kill-spawn
	bool inEnemySight = false;
};

// nullptr = allowed, else the first rule that blocks.
// Fair-play rule: living bots in the open field or in enemy sight never kill-spawn.
inline const char* KillSpawnBlock(const KillSpawnInput& in)
{
	if (!in.enabled)
		return "cvar-off";
	if (!in.alive)
		return "dead";
	if (in.inOpenField)
		return "field-suicide-disabled";
	if (in.inEnemySight)
		return "enemy-sight";
	if (!in.onFoot)
		return "not-on-foot";
	if (in.busy)
		return "busy";
	if (in.foreignOrder)
		return "foreign-order";
	if (in.sinceCombat < kKillSpawnNoCombat)
		return "combat";
	if (in.savedDistance < (in.emergency ? kKillSpawnEmergencySaved : kKillSpawnMinSaved))
		return "too-close";
	if (!in.ticketsKnown)
		return "tickets-unknown";
	if (in.tickets <= kKillSpawnMinTickets ||
		(in.ticketsMax > 0.0f && in.tickets <= in.ticketsMax * kKillSpawnMinTicketShare))
		return "tickets-low";
	if (in.sinceOwnKillSpawn < kKillSpawnBotCooldown)
		return "bot-cooldown";
	if (in.sinceTeamKillSpawn < (in.emergency ? kKillSpawnEmergencyTeamCooldown : kKillSpawnTeamCooldown))
		return "team-cooldown";
	return nullptr;
}

struct FlagPushProgress
{
	float bestDistance = -1.0f;
	float lastProgress = 0.0f;
	bool occupied = false;

	bool stalled(float now, float distance, bool ownOccupants)
	{
		if (bestDistance < 0.0f || distance <= bestDistance - 128.0f)
		{
			bestDistance = distance;
			lastProgress = now;
		}
		if (ownOccupants && !occupied)
			lastProgress = now;
		occupied = ownOccupants;
		return now - lastProgress >= 180.0f;
	}
};

// Free resource-point push scout timer (canyon 20261129-003123: scout #5 patrolled resource #70
// for 438 s with 0 enemy contacts because no refinery was placed there). Once a living pusher
// arrives and sees neither enemies nor an own engineer building for kResourceScoutClearSeconds,
// release the node via pushAvoid so the push rotates to the next objective.
constexpr float kResourceScoutArriveDist = 850.0f;
constexpr float kResourceScoutClearSeconds = 45.0f;
constexpr float kResourceScoutPostOpeningClearSeconds = 25.0f;

struct ResourcePushScout
{
	float clearSince = -1.0f;

	bool update(float now, bool arrived, bool contestedOrEngineerNear,
		float clearSeconds = kResourceScoutClearSeconds)
	{
		if (!arrived || contestedOrEngineerNear)
		{
			clearSince = -1.0f;
			return false;
		}
		if (clearSince < 0.0f)
			clearSince = now;
		return now - clearSince >= clearSeconds;
	}
};

// Slot-1 perk split for field engineers (canyon/coast 20261129: an engineer spawned with Repair
// active switched its desired skill to Revive mid-life when another engineer joined, leaving
// active slot 1 on Repair while losing the repair role). Keep an already-active slot-1 perk for
// the current life; for a fresh engineer balance against the team's active roles (Repair first).
inline bool ChooseEngineerSlot1Repair(bool isEngibot, int activeSlot1, int repairSkillId,
	int reviveSkillId, int otherRepair, int otherRevive)
{
	if (isEngibot)
		return true;
	if (activeSlot1 == repairSkillId)
		return true;
	if (activeSlot1 == reviveSkillId)
		return false;
	return otherRepair <= otherRevive;
}

struct Stabilization
{
	float until = -1.0f;
	const char* reason = "";

	void extend(float deadline, const char* trigger)
	{
		if (deadline > until)
		{
			until = deadline;
			reason = trigger;
		}
	}
};

enum FlankSide
{
	FLANK_NONE = 0,
	FLANK_A,  // left of the base axis (e.g. north for NF on coast/dmz)
	FLANK_B,  // right of the base axis (e.g. south for NF on coast/dmz)
	FLANK_C   // center along the map lateral span
};
constexpr float kFlankMinOffset = 1000.0f;

inline const char* FlankName(int side)
{
	return side == FLANK_A ? "A" : (side == FLANK_B ? "B" : (side == FLANK_C ? "C" : "-"));
}

// TODO 60: Adaptive 3-lane lateral bounds derived from the map's actual resource/flag span
// orthogonal to the canonical base-to-base axis. Fixes asymmetric CV layouts (e.g. emp_dmz_b1,
// emp_slaughtered) where both CVs sit near one edge so raw lateral = ±1000 collapses Mid+South
// into one side, while keeping symmetric/linear maps identical to classic ±kFlankMinOffset.
struct LateralLaneBounds
{
	bool valid = false;
	float latMin = -kFlankMinOffset;
	float latMax = kFlankMinOffset;
	float cutLow = -kFlankMinOffset;
	float cutHigh = kFlankMinOffset;
	float centerLat = 0.0f;
	float span = 0.0f;
};

struct Goal
{
	int entity = -1;
	float pos[3] = { 0.0f, 0.0f, 0.0f };
	const char* kind = "";
	bool valid() const { return entity >= 0 || kind[0] != '\0'; }
};

struct Board
{
	float updatedAt = -1.0f;
	int phase = PHASE_PUSH;
	Goal push[kMaxGoals];
	int pushCount = 0;
	Goal hold[kMaxGoals];
	int holdCount = 0;
	Goal alert;               // threatened own building / CV (BASE_ALERT)
	const char* alertReason = "";
	Goal base;                // own CV or main base, the defenders' spot without an alert
	bool ticketsKnown = false;
	float tickets = 0.0f;
	float ticketsMax = 0.0f;
	int teamBots = 0;
	RoleSplit split;
	int role[kMaxClients] = {};
	int goal[kMaxClients] = {};   // index into push[] / hold[] for the role
	// Squad flanks (rcbot_empires_squad_flanks): side of each goal and of each bot's squad (FLANK_*).
	bool flanks = false;
	int pushSide[kMaxGoals] = {};
	int holdSide[kMaxGoals] = {};
	int flank[kMaxClients] = {};
	float lastKillSpawn = -1.0e9f;
	// TODO 32 (user 29.11.): lanes from the map, build-up before the push, all-in base defense.
	int laneCount = 0;          // squad lanes in use (0 = no lanes)
	int lanes[3] = {};          // FLANK_* of each lane
	bool buildup = false;       // own half only until every lane has its refinery and the forward barracks stand
	bool allDefend = false;     // active main-base siege or CV critical defense: all free infantry defend
	bool baseSiege = false;     // TODO 70: main-base siege mode (<= 3000 HU around CV/VF/base-rax/radar)
	bool cvCriticalAllDefend = false; // TODO 32: CV itself losing hull with armor side gone
	LateralLaneBounds laneBounds; // TODO 60: adaptive 3-lane lateral split bounds for this map
	Goal laneDefend[4];           // TODO 63: finished own building < 50% HP per lane (FLANK_NONE = core base)
};

// TODO 63: Defend finished own buildings when health drops below 50% (hysteresis holds until >= 75%).
// Unfinished new placements (fullyBuilt == false) NEVER trigger defense alarm.
inline bool ShouldDefendDamagedBuilding(bool fullyBuilt, int health, int maxHealth, bool alreadyDefending)
{
	if (!fullyBuilt || health <= 0 || maxHealth <= 0)
		return false;
	if (alreadyDefending)
		return health * 4 < maxHealth * 3;
	return health * 2 < maxHealth;
}

// TODO 63: Return the damaged finished building defense goal for `client`, or nullptr if none applies.
inline const Goal* LaneBuildingDefendGoal(const Board& board, int client)
{
	if (client <= 0 || client >= kMaxClients)
		return nullptr;
	const int myLane = board.flank[client];
	if (myLane >= FLANK_A && myLane <= FLANK_C && board.laneDefend[myLane].valid())
		return &board.laneDefend[myLane];
	if (board.laneDefend[FLANK_NONE].valid() &&
		(board.role[client] == ROLE_DEFENSE ||
		 (!board.flanks && board.role[client] != ROLE_PUSH) ||
		 (board.role[client] == ROLE_NONE && myLane == FLANK_NONE)))
		return &board.laneDefend[FLANK_NONE];
	return nullptr;
}

// Goal the client's role points to (push/hold/alert/laneDefend/base), nullptr without a role or goal.
inline const Goal* RoleGoal(const Board& board, int client)
{
	if (client <= 0 || client >= kMaxClients)
		return nullptr;
	const int g = board.goal[client];
	switch (board.role[client])
	{
	case ROLE_PUSH:
		if (!board.allDefend)
		{
			if (const Goal* ld = LaneBuildingDefendGoal(board, client))
				return ld;
		}
		return g >= 0 && g < board.pushCount ? &board.push[g] : nullptr;
	case ROLE_HOLD:
		if (!board.allDefend)
		{
			if (const Goal* ld = LaneBuildingDefendGoal(board, client))
				return ld;
		}
		return g >= 0 && g < board.holdCount ? &board.hold[g] : nullptr;
	case ROLE_DEFENSE:
		if (board.phase == PHASE_BASE_ALERT && board.alert.valid())
			return &board.alert;
		if (const Goal* ld = LaneBuildingDefendGoal(board, client))
			return ld;
		return board.base.valid() ? &board.base : nullptr;
	default:
		return nullptr;
	}
}
} // namespace EmpiresTeamDirector

namespace EmpiresTeamDirector
{
// Hot zones (TODO 8.1, short-term memory against the meat grinder): kHotDeathCount deaths of one team within
// kHotDeathWindow seconds and kHotDeathRadius of each other make that spot hot for kHotZoneSeconds; another
// death inside keeps it hot. Routes pay for every unit inside a hot zone (RCBotNavMesh::SetTeamHotZones), so
// the next wave takes a detour or the shortest way through. Only real kills count (no kill-spawn / void
// suicide, no deaths in vehicles). Bot-vs-bot matches have almost no such clusters (15 crossroads matches
// 23./24.11.: 1x), the target are human or turret positions.
constexpr float kHotDeathWindow = 30.0f;
constexpr float kHotDeathRadius = 700.0f;
constexpr int kHotDeathCount = 3;
constexpr float kHotZoneSeconds = 90.0f;
constexpr float kHotZoneMinRadius = 500.0f;
constexpr float kHotZoneMaxRadius = 1200.0f;
constexpr float kHotZoneMargin = 350.0f;   // around the farthest death of the cluster
constexpr int kMaxDeaths = 16;
constexpr int kMaxHotZones = 4;

enum HotResult
{
	HOT_NONE = 0,
	HOT_NEW,
	HOT_EXTEND
};

struct HotZone
{
	float center[3] = { 0.0f, 0.0f, 0.0f };
	float radius = 0.0f;
	float until = -1.0f;
	int deaths = 0;
	bool active(float now) const { return radius > 0.0f && now < until; }
};

struct DeathMemory
{
	float pos[kMaxDeaths][3] = {};
	float time[kMaxDeaths] = {};
	int next = 0;
	HotZone zone[kMaxHotZones];

	DeathMemory()
	{
		for (float& t : time)
			t = -1.0e9f;
	}
};

inline float HotDist2D(const float a[3], const float b[3])
{
	const float dx = a[0] - b[0];
	const float dy = a[1] - b[1];
	return std::sqrt(dx * dx + dy * dy);
}

// Records one death; zoneIndex gets the zone it made or extended.
inline HotResult RecordDeath(DeathMemory& m, const float at[3], float now, int& zoneIndex)
{
	zoneIndex = -1;
	for (int z = 0; z < kMaxHotZones; ++z)
		if (m.zone[z].active(now) && HotDist2D(m.zone[z].center, at) <= m.zone[z].radius)
		{
			m.zone[z].until = now + kHotZoneSeconds;
			++m.zone[z].deaths;
			zoneIndex = z;
			return HOT_EXTEND;
		}
	const int slot = m.next;
	m.next = (m.next + 1) % kMaxDeaths;
	for (int k = 0; k < 3; ++k)
		m.pos[slot][k] = at[k];
	m.time[slot] = now;

	int members[kMaxDeaths];
	int count = 0;
	for (int i = 0; i < kMaxDeaths; ++i)
		if (now - m.time[i] <= kHotDeathWindow && HotDist2D(m.pos[i], at) <= kHotDeathRadius)
			members[count++] = i;
	if (count < kHotDeathCount)
		return HOT_NONE;

	HotZone zone;
	for (int i = 0; i < count; ++i)
		for (int k = 0; k < 3; ++k)
			zone.center[k] += m.pos[members[i]][k] / static_cast<float>(count);
	float spread = 0.0f;
	for (int i = 0; i < count; ++i)
	{
		const float d = HotDist2D(zone.center, m.pos[members[i]]);
		if (d > spread)
			spread = d;
		m.time[members[i]] = -1.0e9f; // used up: the next cluster needs new deaths
	}
	zone.radius = spread + kHotZoneMargin;
	if (zone.radius < kHotZoneMinRadius)
		zone.radius = kHotZoneMinRadius;
	if (zone.radius > kHotZoneMaxRadius)
		zone.radius = kHotZoneMaxRadius;
	zone.until = now + kHotZoneSeconds;
	zone.deaths = count;
	// Free slot, else the one that runs out first.
	int target = 0;
	for (int z = 0; z < kMaxHotZones; ++z)
	{
		if (!m.zone[z].active(now))
		{
			target = z;
			break;
		}
		if (m.zone[z].until < m.zone[target].until)
			target = z;
	}
	m.zone[target] = zone;
	zoneIndex = target;
	return HOT_NEW;
}

// Self-preservation (TODO 8.2): kShakenDeaths teammates killed by the enemy within kShakenWindow seconds and
// kShakenRadius of a bot make it take cover or fall back for a few seconds instead of walking on.
// Every team member counts (humans too), also crews of vehicles: a tank blown up next to you is a warning.
constexpr float kShakenWindow = 8.0f;
constexpr float kShakenRadius = 600.0f;
constexpr int kShakenDeaths = 2;
constexpr int kMaxNearDeaths = 8;

struct NearDeathRing
{
	float pos[kMaxNearDeaths][3] = {};
	float threat[kMaxNearDeaths][3] = {};   // killer position, or the death spot when unknown
	float time[kMaxNearDeaths] = {};
	int next = 0;

	NearDeathRing()
	{
		for (float& t : time)
			t = -1.0e9f;
	}
};

inline void RecordNearDeath(NearDeathRing& r, const float at[3], const float threat[3], float now)
{
	const int slot = r.next;
	r.next = (r.next + 1) % kMaxNearDeaths;
	for (int k = 0; k < 3; ++k)
	{
		r.pos[slot][k] = at[k];
		r.threat[slot][k] = threat[k];
	}
	r.time[slot] = now;
}

// Deaths within kShakenRadius of me in the last kShakenWindow seconds that happened after `after` (the last
// reaction, so one pair does not trigger twice). threatOut gets the mean threat position of those deaths.
inline int CountNearDeaths(const NearDeathRing& r, const float me[3], float now, float after, float& newest,
	float threatOut[3])
{
	int count = 0;
	newest = after;
	threatOut[0] = threatOut[1] = threatOut[2] = 0.0f;
	for (int i = 0; i < kMaxNearDeaths; ++i)
	{
		if (r.time[i] <= after || now - r.time[i] > kShakenWindow || r.time[i] > now ||
			HotDist2D(r.pos[i], me) > kShakenRadius)
			continue;
		++count;
		if (r.time[i] > newest)
			newest = r.time[i];
		for (int k = 0; k < 3; ++k)
			threatOut[k] += r.threat[i][k];
	}
	if (count > 0)
		for (int k = 0; k < 3; ++k)
			threatOut[k] /= static_cast<float>(count);
	return count;
}

// Squad flanks (rcbot_empires_squad_flanks): seen from the own base towards the enemy base,
// with 3..5 free infantry (2 lanes) odd squads (Alpha 1, Charlie 3) take the left flank (A) and
// even squads (Bravo 2, Delta 4) take the right flank (B). From kFlankThreeLaneMinFree free
// infantry (3 lanes, e.g. 11v11) squads split A = left, B = right, C = center ((squad-1)%3).
// Bots without a squad or in a human-led squad are spread as before. Goals within kFlankMinOffset
// of the base axis count as center (FLANK_C), so a linear map (emp_rainbowroad) keeps its rank
// order; small teams (fewer than kFlankMinFree free infantry bots) stay together.
constexpr float kFlankMinGoalSeparation = 1600.0f;
constexpr float kSquadLaneHysteresisSeconds = 30.0f;
constexpr float kLaneRefineryMinFraction = 0.15f;
constexpr float kLaneRefineryMinDist = 2200.0f;
constexpr float kLaneOwnHalfResourceMinShare = 0.20f;
constexpr int kFlankMinFree = 3;
constexpr int kFlankThreeLaneMinFree = 6;

// Signed lateral coordinate of `p` orthogonal to the canonical 2D base axis.
inline bool CanonicalLateralCoordinate(const float home[3], const float enemy[3], const float p[3], float& outLateral)
{
	const bool flip = (enemy[0] < home[0]) || (enemy[0] == home[0] && enemy[1] < home[1]);
	const float* const base0 = flip ? enemy : home;
	const float* const base1 = flip ? home : enemy;
	const float ax = base1[0] - base0[0];
	const float ay = base1[1] - base0[1];
	const float length = std::sqrt(ax * ax + ay * ay);
	if (length < 1.0f)
		return false;
	outLateral = (ax * (p[1] - base0[1]) - ay * (p[0] - base0[0])) / length;
	return true;
}

// TODO 60: Compute map-adaptive lateral thirds from all resource and capture points.
// On maps whose lateral span >= 3200 HU (e.g. emp_dmz_b1, emp_slaughtered, emp_coast, emp_crossroads),
// splits [latMin, latMax] around its true center so North / Mid / South occupy distinct lanes even
// when both CVs sit near one map edge. Narrow/linear maps keep valid=false (classic ±kFlankMinOffset).
inline LateralLaneBounds ComputeMapLateralBounds(const float home[3], const float enemy[3],
	const float (*pts)[3], int count)
{
	LateralLaneBounds b;
	if (pts == nullptr || count < 3)
		return b;
	float lo = 1.0e30f;
	float hi = -1.0e30f;
	int validPts = 0;
	for (int i = 0; i < count; ++i)
	{
		float lat = 0.0f;
		if (!CanonicalLateralCoordinate(home, enemy, pts[i], lat))
			return b;
		if (lat < lo)
			lo = lat;
		if (lat > hi)
			hi = lat;
		++validPts;
	}
	const float span = hi - lo;
	if (validPts < 3 || span < 3200.0f)
		return b;
	const float center = 0.5f * (lo + hi);
	const float halfBand = (std::min)(span * 0.30f, (std::max)(kFlankMinOffset, span / 6.0f));
	b.valid = true;
	b.latMin = lo;
	b.latMax = hi;
	b.centerLat = center;
	b.cutLow = center - halfBand;
	b.cutHigh = center + halfBand;
	b.span = span;
	return b;
}

// Side of p relative to the canonical 2D axis between both bases (oriented from the
// lexicographically smaller base to the larger one so FLANK_A and FLANK_B map to the SAME
// geographic sides for both NF and BE — e.g. A = north, B = south on emp_coast, so Squad A
// of NF meets Squad A of BE instead of walking past each other). FLANK_C within minOffset
// of the axis; FLANK_NONE without two distinct bases.
inline int FlankSideOf(const float home[3], const float enemy[3], const float p[3], float minOffset = kFlankMinOffset)
{
	float lateral = 0.0f;
	if (!CanonicalLateralCoordinate(home, enemy, p, lateral))
		return FLANK_NONE;
	if (lateral >= minOffset)
		return FLANK_A;
	if (lateral <= -minOffset)
		return FLANK_B;
	return FLANK_C;
}

// TODO 60: Flank classification using map-adaptive lateral bounds when available.
inline int FlankSideOfWithBounds(const float home[3], const float enemy[3], const float p[3],
	const LateralLaneBounds& bounds)
{
	if (!bounds.valid)
		return FlankSideOf(home, enemy, p);
	float lateral = 0.0f;
	if (!CanonicalLateralCoordinate(home, enemy, p, lateral))
		return FLANK_NONE;
	if (lateral >= bounds.cutHigh)
		return FLANK_A;
	if (lateral <= bounds.cutLow)
		return FLANK_B;
	return FLANK_C;
}

inline int SquadFlank(int squad, bool humanLed, bool threeLanes = false)
{
	if (squad <= 0 || humanLed)
		return FLANK_NONE;
	if (threeLanes)
	{
		const int lane = (squad - 1) % 3;
		return lane == 0 ? FLANK_A : (lane == 1 ? FLANK_B : FLANK_C);
	}
	return (squad % 2) != 0 ? FLANK_A : FLANK_B;
}

inline bool FlanksActive(bool enabled, int freeInfantry, int distinctBotSquads = 2)
{
	return enabled && freeInfantry >= kFlankMinFree && distinctBotSquads >= 2;
}

// TODO 32 (user 29.11.): lanes come from the map. Each side of the base axis (A left, B right, C centre) that
// holds resource points is a possible lane, the richest first; as many lanes as bot squads (at most 3), at least
// 2 or none. out[] lists them in FLANK_* order so squad numbers map the same way on every update.
inline int PickMapLanes(const int sidePoints[4], int botSquads, int* out)
{
	int order[3] = { FLANK_A, FLANK_B, FLANK_C };
	for (int a = 0; a < 3; ++a)
		for (int b = a + 1; b < 3; ++b)
			if (sidePoints[order[b]] > sidePoints[order[a]])
			{
				const int t = order[a];
				order[a] = order[b];
				order[b] = t;
			}
	int available = 0;
	for (int k = 0; k < 3; ++k)
		if (sidePoints[order[k]] > 0)
			++available;
	int n = (std::min)(available, (std::min)(botSquads, 3));
	if (n < 2)
		return 0;
	int picked[3] = {};
	for (int k = 0; k < n; ++k)
		picked[k] = order[k];
	int m = 0;
	for (int lane = FLANK_A; lane <= FLANK_C; ++lane)
		for (int k = 0; k < n; ++k)
			if (picked[k] == lane)
				out[m++] = lane;
	return n;
}

inline int SquadMapLane(int squad, bool humanLed, const int* lanes, int laneCount)
{
	if (squad <= 0 || humanLed || laneCount <= 0)
		return FLANK_NONE;
	return lanes[(squad - 1) % laneCount];
}

// TODO 39: Map active bot squads using their dense ordinal rank (0, 1, 2, ...) instead of raw
// (squad - 1) % laneCount so a human-led Alpha squad or sparse squad IDs (e.g. Bravo=2, Delta=4)
// never collide onto the same lane and leave another flank empty.
inline int SquadMapLaneByRank(int botSquadRank, bool humanLed, const int* lanes, int laneCount)
{
	if (botSquadRank < 0 || humanLed || laneCount <= 0 || lanes == nullptr)
		return FLANK_NONE;
	return lanes[botSquadRank % laneCount];
}

// Persistent squad-to-lane binding with hysteresis (P1-b + Playtest 10.12. 4-squad balance):
// - Pure-bot squads keep their bound lane while that lane remains active so temporary vehicle
//   boarding or deaths never cause Flank A and Flank B to swap/collapse mid-match.
// - Newly active squads bind to the least-occupied active lane (ensuring >= 1 squad per active
//   lane whenever enough squads exist). When all active lanes already have >= 1 squad (e.g. a
//   4th squad on a 3-lane map), tie-break by fewest total bot members first and then by optional
//   lanePriority (e.g. contested/flag lane) instead of always piling Squad D onto lanes[0] (Flank A).
// - Only if an active lane becomes empty while another holds >= 2 squads AND a squad's hysteresis
//   window has elapsed (or it was never previously held) does one excess squad migrate.
inline void AssignSquadLanesWithHysteresis(const bool activeBotSquad[kMaxClients],
	const bool humanLed[kMaxClients], const int* lanes, int laneCount, float now,
	int squadLane[kMaxClients], float squadLaneSince[kMaxClients],
	const int* squadMembers = nullptr, const int* lanePriority = nullptr)
{
	auto laneActive = [&](int side) {
		for (int l = 0; l < laneCount; ++l)
			if (lanes[l] == side)
				return true;
		return false;
	};
	int laneLoad[4] = {};
	int laneBotLoad[4] = {};
	for (int sq = 1; sq < kMaxClients; ++sq)
	{
		if (!activeBotSquad[sq] || humanLed[sq] || laneCount < 2 || !laneActive(squadLane[sq]))
		{
			squadLane[sq] = FLANK_NONE;
			squadLaneSince[sq] = 0.0f;
			continue;
		}
		if (squadLane[sq] >= FLANK_A && squadLane[sq] <= FLANK_C)
		{
			++laneLoad[squadLane[sq]];
			laneBotLoad[squadLane[sq]] += (squadMembers != nullptr && squadMembers[sq] > 0) ? squadMembers[sq] : 1;
		}
	}
	if (laneCount < 2)
		return;
	// Bind newly active pure-bot squads to the least-occupied active lane.
	for (int sq = 1; sq < kMaxClients; ++sq)
	{
		if (!activeBotSquad[sq] || humanLed[sq] || squadLane[sq] != FLANK_NONE)
			continue;
		int bestLane = lanes[0];
		for (int l = 1; l < laneCount; ++l)
		{
			const int cand = lanes[l];
			if (laneLoad[cand] < laneLoad[bestLane])
			{
				bestLane = cand;
			}
			else if (laneLoad[cand] == laneLoad[bestLane] && laneLoad[cand] > 0)
			{
				if (laneBotLoad[cand] < laneBotLoad[bestLane])
					bestLane = cand;
				else if (laneBotLoad[cand] == laneBotLoad[bestLane] && lanePriority != nullptr &&
					lanePriority[cand] > lanePriority[bestLane])
					bestLane = cand;
			}
		}
		squadLane[sq] = bestLane;
		squadLaneSince[sq] = now;
		++laneLoad[bestLane];
		laneBotLoad[bestLane] += (squadMembers != nullptr && squadMembers[sq] > 0) ? squadMembers[sq] : 1;
	}
	// Anti-collapse rebalance: if any active lane has 0 squads while another lane has >= 2,
	// migrate one excess squad once its hysteresis window has elapsed.
	for (int l = 0; l < laneCount; ++l)
	{
		const int emptyLane = lanes[l];
		if (laneLoad[emptyLane] > 0)
			continue;
		int donorSq = -1;
		int donorLoad = 1;
		float oldestSince = 1.0e30f;
		for (int sq = 1; sq < kMaxClients; ++sq)
		{
			if (!activeBotSquad[sq] || humanLed[sq])
				continue;
			const int cur = squadLane[sq];
			if (cur < FLANK_A || cur > FLANK_C || laneLoad[cur] < 2)
				continue;
			const bool expired = (squadLaneSince[sq] <= 0.0f) || ((now - squadLaneSince[sq]) >= kSquadLaneHysteresisSeconds);
			if (!expired)
				continue;
			if (laneLoad[cur] > donorLoad || (laneLoad[cur] == donorLoad && squadLaneSince[sq] < oldestSince))
			{
				donorSq = sq;
				donorLoad = laneLoad[cur];
				oldestSince = squadLaneSince[sq];
			}
		}
		if (donorSq > 0)
		{
			const int members = (squadMembers != nullptr && squadMembers[donorSq] > 0) ? squadMembers[donorSq] : 1;
			--laneLoad[squadLane[donorSq]];
			laneBotLoad[squadLane[donorSq]] -= members;
			squadLane[donorSq] = emptyLane;
			squadLaneSince[donorSq] = now;
			++laneLoad[emptyLane];
			laneBotLoad[emptyLane] += members;
		}
	}
}

// Compute a corridor staging/advance point on a specific canonical flank (A/B/C) at `fraction`
// along home -> enemyBase, guaranteed to map back to `laneSide` under FlankSideOf().
inline bool ComputeLaneCorridorPoint(const float home[3], const float enemyBase[3],
	int laneSide, float lateralMagnitude, float fraction, float outPos[3],
	const LateralLaneBounds* bounds = nullptr)
{
	const float dx = enemyBase[0] - home[0];
	const float dy = enemyBase[1] - home[1];
	const float dz = enemyBase[2] - home[2];
	const float len = std::sqrt(dx * dx + dy * dy);
	if (len < 250.0f)
		return false;
	const bool flip = (enemyBase[0] < home[0]) || (enemyBase[0] == home[0] && enemyBase[1] < home[1]);
	const float* const base0 = flip ? enemyBase : home;
	const float* const base1 = flip ? home : enemyBase;
	const float ax = base1[0] - base0[0];
	const float ay = base1[1] - base0[1];
	// Canonical lateral unit vector pointing toward FLANK_A (lateral > 0 in FlankSideOf).
	const float perpX = -ay / len;
	const float perpY = ax / len;
	float lat = 0.0f;
	if (bounds != nullptr && bounds->valid)
	{
		if (laneSide == FLANK_A)
			lat = (std::max)(bounds->cutHigh + 250.0f, 0.5f * (bounds->cutHigh + bounds->latMax));
		else if (laneSide == FLANK_B)
			lat = (std::min)(bounds->cutLow - 250.0f, 0.5f * (bounds->latMin + bounds->cutLow));
		else
			lat = bounds->centerLat;
	}
	else
	{
		lat = (laneSide == FLANK_A) ? (std::max)(lateralMagnitude, kFlankMinOffset + 250.0f)
			: (laneSide == FLANK_B ? -(std::max)(lateralMagnitude, kFlankMinOffset + 250.0f) : 0.0f);
	}
	float t = fraction;
	if (t < 0.25f)
		t = 0.25f;
	else if (t > 0.70f)
		t = 0.70f;
	outPos[0] = home[0] + dx * t + perpX * lat;
	outPos[1] = home[1] + dy * t + perpY * lat;
	outPos[2] = home[2] + dz * t;
	return true;
}

// Playtest 10.12.: Only pull a squad onto an alerted hold building if it belongs to that
// building's lane (or that lane currently has no squad at all). Prevents pulling Flank A
// Squad D 16,000 HU across emp_coast to answer a Flank B refinery alert.
inline bool ShouldSquadAnswerHoldAlert(int botFlank, int alertHoldSide, bool alertLaneHasSquad)
{
	if (botFlank == FLANK_NONE || alertHoldSide == FLANK_NONE)
		return true;
	if (botFlank == alertHoldSide)
		return true;
	return !alertLaneHasSquad;
}

// TODO 39: Never pull a lane-assigned squad across the map to sit on another lane's single
// forward barracks (e.g. flank=B pulled to hold own-rax on side=A while side=B has an active
// push target). Unless a BASE_ALERT targets a hold goal, keep that bot/squad pushing its own lane.
inline int ResolveLaneHoldRole(int assignedRole, int botFlank,
	const int* holdSide, int holdCount, const int* pushSide, int pushCount, int alertHold)
{
	if (assignedRole != ROLE_HOLD || botFlank == FLANK_NONE || alertHold >= 0)
		return assignedRole;
	bool ownLaneHasHold = false;
	for (int g = 0; g < holdCount; ++g)
		if (holdSide[g] == botFlank)
			ownLaneHasHold = true;
	if (ownLaneHasHold)
		return ROLE_HOLD;
	bool ownLaneHasPush = false;
	for (int g = 0; g < pushCount; ++g)
		if (pushSide[g] == botFlank)
			ownLaneHasPush = true;
	return ownLaneHasPush ? ROLE_PUSH : ROLE_HOLD;
}

// Playtest 10.12.: When a lane's own flag was just captured (so it moved from push[] into hold[]
// and push[] no longer has any real objective on `botFlank`), switch that lane's squad cleanly
// to ROLE_HOLD on its own lane's flag while it is contested/unguarded instead of synthesizing
// fake empty-grass `lane-advance:-1` spots or bouncing the squad back and forth between other flanks.
inline bool ShouldHoldOwnLaneFlagWhenPushCleared(int botFlank, const int* pushSide, int pushCount,
	const Goal* hold, const int* holdSide, int holdCount, int& outHoldIndex)
{
	outHoldIndex = -1;
	if (botFlank == FLANK_NONE || hold == nullptr || holdSide == nullptr || holdCount <= 0)
		return false;
	for (int g = 0; g < pushCount; ++g)
		if (pushSide != nullptr && pushSide[g] == botFlank)
			return false;
	for (int g = 0; g < holdCount; ++g)
	{
		if (holdSide[g] == botFlank && hold[g].valid() &&
			hold[g].kind != nullptr && std::strcmp(hold[g].kind, "flag") == 0)
		{
			outHoldIndex = g;
			return true;
		}
	}
	return false;
}

// Playtest 10.12.: Smart buildup gate — never enforce a 480 s half-map wall on maps without real
// own-half expansion objectives (e.g. emp_rainbowroad, where buildup invented fake buildup-rally:-1
// spots and froze 3 bots for 453 s). Restrict buildup to the real opening expansion window only.
constexpr float kBuildupEffectiveMaxSeconds = 150.0f;
constexpr float kBuildupOneBarracksReleaseSeconds = 90.0f;
inline bool ShouldRestrictBuildupToOwnHalf(bool buildupWanted, bool hasRealOwnHalfObjective,
	float sinceStart, int forwardBarracks, int laneCount)
{
	if (!buildupWanted || !hasRealOwnHalfObjective || laneCount < 2)
		return false;
	if (sinceStart >= kBuildupEffectiveMaxSeconds)
		return false;
	if (forwardBarracks >= 1 && sinceStart >= kBuildupOneBarracksReleaseSeconds)
		return false;
	return true;
}

// TODO 39: Assign unassigned/fallback bots to the least-populated goal so squads + free bots
// balance across all active lanes instead of stacking on goal[0].
inline int PickLeastPopulatedGoal(const int* goalCounts, int goalCount)
{
	if (goalCount <= 0 || goalCounts == nullptr)
		return -1;
	int best = 0;
	for (int g = 1; g < goalCount; ++g)
		if (goalCounts[g] < goalCounts[best])
			best = g;
	return best;
}

// TODO 39: Sector-order leash distance for commander-order rearm. Human Commander / SL orders
// keep their tight 500 HU Attack-Location leash; own Bot Director sector orders give ROLE_HOLD
// and ROLE_PUSH enough room to advance, screen forward around a forward barracks, and finish
// fights without rubber-banding every 5 s.
inline float SectorOrderLeashRadius(int commandType, bool ownBotDirectorOrder, int directorRole,
	bool combatActive, float guardFollowTriggerDist)
{
	if (commandType == 4)
		return guardFollowTriggerDist;
	if (commandType != 2)
		return 300.0f;
	if (!ownBotDirectorOrder)
		return 500.0f;
	if (directorRole == ROLE_HOLD)
		return combatActive ? 2000.0f : 1350.0f;
	if (directorRole == ROLE_PUSH)
		return combatActive ? 1800.0f : 1100.0f;
	return combatActive ? 1400.0f : 900.0f;
}

// Build-up is done once every lane has an own refinery (or no free point left on its side) and the forward
// barracks target stands: 1 from 2 lanes on, then 2 (user: "mindestens 1 forward barrack, dann 2", refineries
// first). kBuildupMaxSeconds bounds it so a blocked lane never stops the push for good.
constexpr float kBuildupMaxSeconds = 480.0f;
constexpr float kLaneOwnHalfFraction = 0.55f; // base-axis share counted as the own half during build-up
// Controlled frontline / bridgehead rally fraction along home -> enemyBase when buildup filters
// out all enemy-half goals and no own-half objective remains (Etappe A1 4/4).
constexpr float kBuildupRallyAxisFraction = 0.48f;
inline int ForwardBarracksTarget(int laneCount)
{
	return laneCount >= 2 ? 2 : 0;
}
inline bool BuildupDone(int laneCount, int lanesWithRefinery, int forwardBarracks, float sinceStart)
{
	if (laneCount <= 0 || sinceStart >= kBuildupMaxSeconds)
		return true;
	return lanesWithRefinery >= laneCount && forwardBarracks >= ForwardBarracksTarget(laneCount);
}

inline float AxisFraction2D(const float home[3], const float enemyBase[3], const float spot[3])
{
	const float ax = enemyBase[0] - home[0];
	const float ay = enemyBase[1] - home[1];
	const float len2 = ax * ax + ay * ay;
	return len2 < 1.0f ? 0.0f : ((spot[0] - home[0]) * ax + (spot[1] - home[1]) * ay) / len2;
}

inline bool ComputeBuildupRallyPoint(const float home[3], const float enemyBase[3],
	float outPos[3], float fraction = kBuildupRallyAxisFraction)
{
	const float dx = enemyBase[0] - home[0];
	const float dy = enemyBase[1] - home[1];
	const float dz = enemyBase[2] - home[2];
	if (dx * dx + dy * dy < 250.0f * 250.0f)
		return false;
	float t = fraction;
	if (t < 0.25f)
		t = 0.25f;
	else if (t > kLaneOwnHalfFraction)
		t = kLaneOwnHalfFraction;
	outPos[0] = home[0] + dx * t;
	outPos[1] = home[1] + dy * t;
	outPos[2] = home[2] + dz * t;
	return true;
}

struct PushCandidateSummary
{
	int entity = -1;
	float pos[3] = { 0.0f, 0.0f, 0.0f };
	const char* kind = "";
	float sortKey = 0.0f;
};

// Filter push candidates to the own half during buildup; if buildup would empty the push list
// (e.g. map without flags and without own-half neutral resources, leaving only enemy-base),
// synthesize one controlled frontline rally target on the own advance axis (<= kLaneOwnHalfFraction)
// so combat bots stage at the bridgehead instead of collapsing into defense/cv or rushing solo into
// the enemy main base.
inline int FilterBuildupPushCandidates(PushCandidateSummary* candidates, int count, int capacity,
	bool buildup, bool homeKnown, const float home[3], bool enemyKnown, const float enemyBase[3],
	bool hasSnappedRally = false, const float* snappedRallyPos = nullptr)
{
	if (!buildup)
		return count;
	int kept = 0;
	if (homeKnown && enemyKnown)
	{
		for (int i = 0; i < count; ++i)
		{
			if (AxisFraction2D(home, enemyBase, candidates[i].pos) <= kLaneOwnHalfFraction)
				candidates[kept++] = candidates[i];
		}
	}
	else
	{
		kept = count;
	}
	if (kept > 0 || capacity <= 0)
		return kept;

	float rally[3] = { 0.0f, 0.0f, 0.0f };
	bool ok = false;
	if (hasSnappedRally && snappedRallyPos != nullptr)
	{
		rally[0] = snappedRallyPos[0];
		rally[1] = snappedRallyPos[1];
		rally[2] = snappedRallyPos[2];
		ok = true;
	}
	else if (homeKnown && enemyKnown)
	{
		ok = ComputeBuildupRallyPoint(home, enemyBase, rally, kBuildupRallyAxisFraction);
	}
	if (!ok)
		return 0;

	PushCandidateSummary& out = candidates[0];
	out.entity = -1;
	out.pos[0] = rally[0];
	out.pos[1] = rally[1];
	out.pos[2] = rally[2];
	out.kind = "buildup-rally";
	out.sortKey = 0.0f;
	return 1;
}

// All-in base defense (user 29.11.): more than one enemy vehicle at the own CV while the CV is being hit, and only
// once the CV is really in trouble: an armor side used up (hits go into the hull, "core damage") and the hull
// below hullLimit of its maximum.
constexpr float kAllDefendRadius = 3000.0f;
constexpr float kAllDefendHold = 20.0f;
inline bool AllDefendTriggered(int enemyVehiclesNearCv, bool cvDamaged, bool armorSideGone, float hullShare, float hullLimit)
{
	return enemyVehiclesNearCv >= 2 && cvDamaged && armorSideGone && hullShare < hullLimit;
}

// TODO 70 (Wave 2): Main-base BASE_SIEGE defense mode covering CV, main VF, base barracks,
// and radar (<= 3000 HU around main-base core) with 18 s hysteresis, fair emergency kill-spawn
// for up to 3 far out-of-sight Grenadiers/Engineers, and combat tank recall <= 5000 HU.
constexpr float kBaseSiegeRadius = 3000.0f;
constexpr float kBaseSiegeHold = 18.0f;
constexpr float kBaseSiegeCoreHpShare = 0.60f;
constexpr float kBaseSiegeVehicleRecallMinDist = 900.0f;
constexpr float kBaseSiegeVehicleRecallDist = 5000.0f;
constexpr int kBaseSiegeMaxKillSpawns = 3;
constexpr int kBaseSiegeMaxRoleKillSpawns = 2;
constexpr float kBaseSiegeKillSpawnMinDist = 3500.0f;
constexpr float kBaseSiegeKillSpawnMinSaved = 2000.0f;

inline bool IsMainBaseCoreKind(const char* kind)
{
	if (kind == nullptr)
		return false;
	return std::strcmp(kind, "cv") == 0 ||
		std::strcmp(kind, "factory") == 0 ||
		std::strcmp(kind, "barracks") == 0 ||
		std::strcmp(kind, "radar") == 0;
}

struct BaseSiegeInput
{
	int enemyVehiclesNearBase = 0;
	int enemyTotalNearBase = 0;
	bool coreBuildingDamagedBelowThreshold = false;
	bool cvUnderSiege = false;
};

inline bool BaseSiegeTriggered(const BaseSiegeInput& in)
{
	if (in.cvUnderSiege)
		return true;
	if (in.enemyVehiclesNearBase >= 2)
		return true;
	if (in.enemyTotalNearBase >= 4)
		return true;
	if (in.enemyVehiclesNearBase >= 1 && in.coreBuildingDamagedBelowThreshold)
		return true;
	return false;
}

struct BaseSiegeKillSpawnInput
{
	bool enabled = true;
	bool baseSiegeActive = false;
	bool alive = false;
	bool onFoot = false;
	bool isGrenadier = false;
	bool isEngineer = false;
	bool busy = false;
	bool foreignOrder = false;
	bool inEnemySight = false;
	bool nearUncapturedFlag = false;
	float sinceCombat = 0.0f;
	float distToBase = 0.0f;
	float savedDistance = 0.0f;
	bool ticketsKnown = false;
	float tickets = 0.0f;
	float ticketsMax = 0.0f;
	float sinceOwnKillSpawn = 1.0e9f;
	float sinceTeamKillSpawn = 1.0e9f;
	int siegeKillSpawnsUsed = 0;
	int siegeGrenadiersUsed = 0;
	int siegeEngineersUsed = 0;
};

// Fair-play emergency base-siege recall: strictly out of enemy sight & >= 6 s out of combat,
// far from base (>= 3500 HU, saving >= 2000 HU), Grenadiers + Engineers only, capped at 3 per siege.
inline const char* BaseSiegeKillSpawnBlock(const BaseSiegeKillSpawnInput& in)
{
	if (!in.enabled)
		return "cvar-off";
	if (!in.baseSiegeActive)
		return "no-siege";
	if (!in.alive)
		return "dead";
	if (!in.onFoot)
		return "not-on-foot";
	if (!in.isGrenadier && !in.isEngineer)
		return "wrong-class";
	if (in.siegeKillSpawnsUsed >= kBaseSiegeMaxKillSpawns)
		return "siege-cap";
	if (in.isGrenadier && in.siegeGrenadiersUsed >= kBaseSiegeMaxRoleKillSpawns)
		return "grenadier-cap";
	if (in.isEngineer && in.siegeEngineersUsed >= kBaseSiegeMaxRoleKillSpawns)
		return "engineer-cap";
	if (in.inEnemySight)
		return "enemy-sight";
	if (in.sinceCombat < kKillSpawnNoCombat)
		return "combat";
	if (in.busy)
		return "busy";
	if (in.foreignOrder)
		return "foreign-order";
	if (in.nearUncapturedFlag)
		return "capturing-flag";
	if (in.distToBase < kBaseSiegeKillSpawnMinDist)
		return "near-base";
	if (in.savedDistance < kBaseSiegeKillSpawnMinSaved)
		return "too-close";
	if (!in.ticketsKnown)
		return "tickets-unknown";
	if (in.tickets <= kKillSpawnMinTickets ||
		(in.ticketsMax > 0.0f && in.tickets <= in.ticketsMax * kKillSpawnMinTicketShare))
		return "tickets-low";
	if (in.sinceOwnKillSpawn < kKillSpawnBotCooldown)
		return "bot-cooldown";
	if (in.sinceTeamKillSpawn < kKillSpawnEmergencyTeamCooldown)
		return "team-cooldown";
	return nullptr;
}

inline bool ShouldRecallVehicleForBaseSiege(bool baseSiege, bool cvCriticalAllDefend,
	bool isCommanderCv, bool isLawlietCrew, bool isApc, bool canDamageArmour, float distToBase)
{
	if (isCommanderCv || isLawlietCrew || isApc || !canDamageArmour)
		return false;
	if (distToBase <= kBaseSiegeVehicleRecallMinDist)
		return false;
	if (cvCriticalAllDefend)
		return true;
	return baseSiege && distToBase <= kBaseSiegeVehicleRecallDist;
}

// TODO 72 (Wave 2): Short hold window on bot-commander sector orders to prevent back-and-forth
// oscillation across push/hold/alert updates while still allowing immediate emergency/target-loss switches.
constexpr float kSectorOrderMinHoldSeconds = 12.0f;
constexpr float kSectorOrderNearKeepDist = 700.0f;
constexpr float kSectorOrderNearMaxHoldSeconds = 22.0f;

inline bool ShouldKeepSectorOrder(bool stillOurs, bool prevTargetValid, bool emergencySwitch,
	float heldSeconds, float distToCurrentSpot)
{
	if (!stillOurs || !prevTargetValid || emergencySwitch)
		return false;
	if (heldSeconds < kSectorOrderMinHoldSeconds)
		return true;
	if (distToCurrentSpot < kSectorOrderNearKeepDist && heldSeconds < kSectorOrderNearMaxHoldSeconds)
		return true;
	return false;
}

inline bool ThreeLanesActive(bool enabled, int freeInfantry, int distinctBotSquads = 3)
{
	return enabled && freeInfantry >= kFlankThreeLaneMinFree && distinctBotSquads >= 3;
}

// From count candidates in rank order (side[] per candidate) pick up to kMaxGoals:
// with flanks + threeLanes, pick the best A, best B, and best C (kept in rank order) whenever
// at least two distinct lanes exist; with 2-lane flanks, pick the best A and best B when both
// exist; else keep the first 2 (rank order) as before. pick[] gets candidate indices; returns count.
inline int PickFlankGoals(const int* side, int count, bool flanks, int* pick, bool threeLanes = false)
{
	if (flanks)
	{
		int a = -1, b = -1, c = -1;
		for (int i = 0; i < count; ++i)
		{
			if (side[i] == FLANK_A && a < 0)
				a = i;
			else if (side[i] == FLANK_B && b < 0)
				b = i;
			else if (side[i] == FLANK_C && c < 0)
				c = i;
		}
		if (threeLanes)
		{
			int lanes[3];
			int n = 0;
			if (a >= 0) lanes[n++] = a;
			if (b >= 0) lanes[n++] = b;
			if (c >= 0) lanes[n++] = c;
			if (n >= 2)
			{
				// Keep rank order (ascending candidate index).
				for (int i = 0; i < n; ++i)
					for (int j = i + 1; j < n; ++j)
						if (lanes[j] < lanes[i])
						{
							const int tmp = lanes[i];
							lanes[i] = lanes[j];
							lanes[j] = tmp;
						}
				for (int i = 0; i < n; ++i)
					pick[i] = lanes[i];
				return n;
			}
		}
		if (a >= 0 && b >= 0)
		{
			pick[0] = a < b ? a : b;
			pick[1] = a < b ? b : a;
			return 2;
		}
	}
	int n = 0;
	const int fallbackLimit = 2;
	for (int i = 0; i < count && n < fallbackLimit; ++i)
		pick[n++] = i;
	return n;
}

// Goal index on the bot's squad side, -1 when the bot has no side or no goal lies there (caller spreads
// it like a bot without a squad).
inline int FlankGoal(const int* goalSide, int goalCount, int botSide)
{
	if (botSide == FLANK_NONE)
		return -1;
	for (int g = 0; g < goalCount; ++g)
		if (goalSide[g] == botSide)
			return g;
	return -1;
}

// Spatially separated flank goal selection (P1-b + Playtest 10.12. 4th distinct real objective):
// enforces minimum 2D separation between picked corridor goals so Flank A and Flank B never
// collapse onto neighboring points near the centerline, prevents fallback picks from stacking
// duplicate goals right beside each other, and when maxPicks >= 4 (e.g. 4 bot squads on a large
// map) picks up to maxPicks spatially distinct real objectives.
inline int PickSeparatedFlankGoals(const PushCandidateSummary* cands, const int* side, int count,
	bool flanks, bool threeLanes, float minGoalSep, int* pick, int maxPicks = 3)
{
	if (cands == nullptr || side == nullptr || count <= 0 || pick == nullptr || maxPicks <= 0)
		return 0;
	if (maxPicks > kMaxGoals)
		maxPicks = kMaxGoals;
	auto dist2D = [&](int i, int j) {
		const float dx = cands[i].pos[0] - cands[j].pos[0];
		const float dy = cands[i].pos[1] - cands[j].pos[1];
		return std::sqrt(dx * dx + dy * dy);
	};
	auto appendExtraSeparated = [&](int* picked, int n) {
		while (n < maxPicks)
		{
			int extra = -1;
			for (int i = 0; i < count; ++i)
			{
				bool already = false;
				bool separated = true;
				for (int k = 0; k < n; ++k)
				{
					if (picked[k] == i)
					{
						already = true;
						break;
					}
					if (dist2D(i, picked[k]) < minGoalSep)
					{
						separated = false;
						break;
					}
				}
				if (!already && separated)
				{
					extra = i;
					break;
				}
			}
			if (extra < 0)
				break;
			picked[n++] = extra;
		}
		for (int i = 0; i < n; ++i)
			for (int j = i + 1; j < n; ++j)
				if (picked[j] < picked[i])
				{
					const int tmp = picked[i];
					picked[i] = picked[j];
					picked[j] = tmp;
				}
		return n;
	};
	if (flanks)
	{
		int a = -1, b = -1, c = -1;
		for (int i = 0; i < count; ++i)
		{
			if (side[i] == FLANK_A && a < 0)
				a = i;
		}
		// Pick best FLANK_B separated from A by >= minGoalSep (fallback to first B if all closer).
		int firstB = -1;
		for (int i = 0; i < count; ++i)
		{
			if (side[i] != FLANK_B)
				continue;
			if (firstB < 0)
				firstB = i;
			if (a < 0 || dist2D(i, a) >= minGoalSep)
			{
				b = i;
				break;
			}
		}
		if (b < 0)
			b = firstB;

		if (threeLanes)
		{
			const float centerSep = minGoalSep * 0.6f;
			int firstC = -1;
			for (int i = 0; i < count; ++i)
			{
				if (side[i] != FLANK_C)
					continue;
				if (firstC < 0)
					firstC = i;
				const bool farA = (a < 0 || dist2D(i, a) >= centerSep);
				const bool farB = (b < 0 || dist2D(i, b) >= centerSep);
				if (farA && farB)
				{
					c = i;
					break;
				}
			}
			if (c < 0)
				c = firstC;

			int lanes[kMaxGoals];
			int n = 0;
			if (a >= 0 && n < maxPicks) lanes[n++] = a;
			if (b >= 0 && n < maxPicks) lanes[n++] = b;
			if (c >= 0 && n < maxPicks) lanes[n++] = c;
			if (n >= 2)
			{
				if (maxPicks > 3)
					n = appendExtraSeparated(lanes, n);
				else
				{
					for (int i = 0; i < n; ++i)
						for (int j = i + 1; j < n; ++j)
							if (lanes[j] < lanes[i])
							{
								const int tmp = lanes[i];
								lanes[i] = lanes[j];
								lanes[j] = tmp;
							}
				}
				for (int i = 0; i < n; ++i)
					pick[i] = lanes[i];
				return n;
			}
		}
		if (a >= 0 && b >= 0)
		{
			int pair[kMaxGoals] = { a < b ? a : b, a < b ? b : a };
			int n = 2;
			if (maxPicks > 2 && threeLanes)
				n = appendExtraSeparated(pair, n);
			for (int i = 0; i < n; ++i)
				pick[i] = pair[i];
			return n;
		}
	}
	// Fallback: always take top-ranked goal, and take additional goals only if spatially distinct.
	int chosen[kMaxGoals];
	chosen[0] = 0;
	int n = 1;
	const int fallbackMax = maxPicks < 2 ? maxPicks : 2;
	for (int i = 1; i < count && n < fallbackMax; ++i)
	{
		bool separated = true;
		for (int k = 0; k < n; ++k)
			if (dist2D(i, chosen[k]) < minGoalSep)
				separated = false;
		if (separated)
			chosen[n++] = i;
	}
	for (int i = 0; i < n; ++i)
		pick[i] = chosen[i];
	return n;
}

// Corridor-bound goal choice for a squad/bot:
// - Converges onto goal 0 when only a single final endgame target remains (e.g. enemy CV/base).
// - Keeps Flank A on A and Flank B on B; if a flank temporarily lacks a goal while multiple exist,
//   prefers Center (FLANK_C) before crossing over to the opposite outer flank.
// - When stickyGoalEntity > 0 is still present in goals[] and no exact flank goal exists, keeps
//   it to prevent squad ping-ponging across flanks; otherwise picks least-populated with locality tie-break.
inline int SelectGoalForFlank(int botFlank, const int* goalSide, int goalCount,
	const int* goalCounts, bool singleEndgameTarget = false,
	const Goal* goals = nullptr, int stickyGoalEntity = -1,
	const float* squadCentroid = nullptr)
{
	if (goalCount <= 0)
		return -1;
	if (singleEndgameTarget || goalCount == 1)
		return 0;
	if (botFlank != FLANK_NONE && goalSide != nullptr)
	{
		// If multiple real goals exist on botFlank (e.g. 4-goal spread), take the least-populated one.
		int bestExact = -1;
		for (int g = 0; g < goalCount; ++g)
		{
			if (goalSide[g] != botFlank)
				continue;
			if (bestExact < 0 || (goalCounts != nullptr && goalCounts[g] < goalCounts[bestExact]))
				bestExact = g;
		}
		if (bestExact >= 0)
			return bestExact;
		if (botFlank == FLANK_A || botFlank == FLANK_B)
		{
			const int center = FlankGoal(goalSide, goalCount, FLANK_C);
			if (center >= 0)
				return center;
		}
	}
	// Sticky fallback when this squad's flank has no push target: keep its current valid target
	// instead of oscillating B -> A -> B every director update.
	if (stickyGoalEntity > 0 && goals != nullptr)
	{
		for (int g = 0; g < goalCount; ++g)
		{
			if (goals[g].entity == stickyGoalEntity &&
				(goalCounts == nullptr || goalCounts[g] <= 4))
				return g;
		}
	}
	// Least-populated real goal, breaking ties by locality (closest to squad centroid).
	int best = 0;
	auto distToCentroid = [&](int g) -> float {
		if (squadCentroid == nullptr || goals == nullptr)
			return 0.0f;
		const float dx = goals[g].pos[0] - squadCentroid[0];
		const float dy = goals[g].pos[1] - squadCentroid[1];
		return std::sqrt(dx * dx + dy * dy);
	};
	float bestDist = distToCentroid(0);
	for (int g = 1; g < goalCount; ++g)
	{
		const int cG = goalCounts != nullptr ? goalCounts[g] : 0;
		const int cBest = goalCounts != nullptr ? goalCounts[best] : 0;
		const float dG = distToCentroid(g);
		if (cG < cBest || (cG == cBest && squadCentroid != nullptr && dG + 200.0f < bestDist))
		{
			best = g;
			bestDist = dG;
		}
	}
	return best;
}

// Effective tactical goal for autonomous goal-roam when no commander order is active:
// - ROLE_PUSH / ROLE_HOLD bots follow their assigned RoleGoal(board, client) directly so squads
//   split onto their assigned flanks immediately at match start without waiting for a seated
//   bot commander to issue emp_unit_order (or when a human commander hasn't ordered them yet).
// - Idle field engineers (ROLE_NONE with an active board.flank[client]) follow their squad's
//   flank push goal when they have no repair/build assignment, so each squad brings an engineer
//   along to its flank's nearest unrefined resource point.
// - ROLE_DEFENSE keeps returning nullptr (handled by base-alert / defend-flag rules).
inline const Goal* GoalForRoam(const Board& board, int client)
{
	if (client < 1 || client >= kMaxClients)
		return nullptr;
	if (board.role[client] == ROLE_PUSH || board.role[client] == ROLE_HOLD)
		return RoleGoal(board, client);
	if (board.role[client] == ROLE_NONE)
	{
		if (const Goal* ld = LaneBuildingDefendGoal(board, client))
			return ld;
		if (board.flanks && board.flank[client] != FLANK_NONE)
		{
			const int g = FlankGoal(board.pushSide, board.pushCount, board.flank[client]);
			return g >= 0 && g < board.pushCount && board.push[g].valid() ? &board.push[g] : nullptr;
		}
	}
	return nullptr;
}

// Infantry opening (rcbot_empires_vehicle_vf_grace): the first time a team owns a finished vehicle
// factory in a match, its bots start no vehicle purchase for graceSeconds. Once per match: a later
// rebuilt factory starts no new wait (reset only on map change). A known living enemy vehicle or APC
// ends the wait at once. Before the first factory nothing is held (a debug-build server needs none).
// Playtest 10.12.: Disabled on rainbowroad and monochromeroad maps (all versions/variants).
inline bool MapDisablesVehicleGrace(const char* mapName)
{
	if (mapName == nullptr || mapName[0] == '\0')
		return false;
	char lower[128] = {};
	int len = 0;
	for (; mapName[len] != '\0' && len < 127; ++len)
	{
		const char ch = mapName[len];
		lower[len] = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
	}
	lower[len] = '\0';
	return std::strstr(lower, "rainbowroad") != nullptr ||
		std::strstr(lower, "monochromeroad") != nullptr;
}

// Blocker 3A (Palmbay 20261216-154547): Infantry opening grace applies only during the early
// match window (~5 min live gameplay after ~60 s vote/freeze = 360 s curtime). When a real-econ
// team does not even finish its first VF until 7+ minutes into the match, pure infantry combat
// has already lasted long enough and vehicles should roll out immediately (fixes M4 LATE +124 s).
constexpr float kVehicleGraceInfantryWindowSec = 360.0f;

inline float EffectiveVehicleGraceForMatchTime(float configuredGraceSec, bool mapExempt,
	float matchTimeSec, float factoryAtSec = -1.0f)
{
	if (mapExempt || configuredGraceSec <= 0.0f)
		return 0.0f;
	const float refSec = factoryAtSec >= 0.0f ? factoryAtSec : matchTimeSec;
	if (refSec < 0.0f)
		return configuredGraceSec;
	const float windowLeft = kVehicleGraceInfantryWindowSec - refSec;
	if (windowLeft <= 0.0f)
		return 0.0f;
	return windowLeft < configuredGraceSec ? windowLeft : configuredGraceSec;
}
struct VehicleGrace
{
	float factoryAt = -1.0f;   // first finished own factory, -1 = not yet
	bool released = false;     // ended early by an enemy vehicle
	bool loggedEnd = false;

	// Returns true when this call ended the wait early.
	bool update(float now, bool factoryBuilt, bool enemyVehicleKnown)
	{
		if (factoryBuilt && factoryAt < 0.0f)
			factoryAt = now;
		if (!released && enemyVehicleKnown && factoryAt >= 0.0f)
		{
			released = true;
			return true;
		}
		return false;
	}

	bool blocks(float now, float graceSeconds) const
	{
		return graceSeconds > 0.0f && !released && factoryAt >= 0.0f && now < factoryAt + graceSeconds;
	}

	float remaining(float now, float graceSeconds) const
	{
		return blocks(now, graceSeconds) ? factoryAt + graceSeconds - now : 0.0f;
	}
};

// TODO 16: Suicide to apply an engineer-quota class switch immediately only while the bot
// is still right at a spawn/barracks after spawning (never out in the field 55-75 s later,
// playtest 160813). Still allows switching right on the spawn pad (< 120 HU) during initial
// commander freeze time (< 65 s).
inline bool AllowClassSwitchSuicide(bool spawnOnly, float sinceSpawn, float spawnDist)
{
	if (!spawnOnly)
		return sinceSpawn < 20.0f || spawnDist < 1200.0f;
	if (sinceSpawn < 12.0f && spawnDist < 400.0f)
		return true;
	return sinceSpawn < 65.0f && spawnDist < 120.0f;
}

// Most field engineers a team should have (rcbot_empires_engineer_max_share, percent of the players): squads short
// of engineers fill up to it only, and more than that go back to a fighting class. Never below the team quota.
inline int EngineerCap(int players, int quota, int sharePercent)
{
	if (sharePercent <= 0)
		return 1000;
	const int share = players * sharePercent / 100;
	return share > quota ? share : quota;
}

// Wave 6: Parse rcbot_empires_allowed_classes (e.g. "0,1,2,3" or "1,2,3") into a 4-bool mask.
// Falls back to all-true if the string is empty or contains no valid class index 0..3.
inline void ParseAllowedClassesMask(const char* spec, bool out[4])
{
	out[0] = out[1] = out[2] = out[3] = false;
	bool any = false;
	if (spec != nullptr)
	{
		for (const char* p = spec; *p != '\0'; ++p)
		{
			if (*p >= '0' && *p <= '3')
			{
				out[*p - '0'] = true;
				any = true;
			}
		}
	}
	if (!any)
		out[0] = out[1] = out[2] = out[3] = true;
}

// TODO 42: Initial auto-class selection at bot join / first spawn (/botmenu, addbot without class).
// Replaces the parity-broken `(edictIndex + team) & 3` hash (which yielded 0 Engineers and 0 Scouts
// when teams alternated even/odd slots) and applies engineer_quota right from spawn 0.
struct InitialClassInput
{
	int counts[4] = {};        // existing non-commander team players per class 0..3 (incl. planned bots)
	int totalPlayers = 0;      // existing playing team members (excl. EngiBots)
	bool allowed[4] = { true, true, true, true };
	int engineerQuotaSetting = -1; // rcbot_empires_engineer_quota (-1=auto, 0=off, >0=fixed)
	int engineerMaxSharePct = 40;  // rcbot_empires_engineer_max_share
	bool needAutoCommander = false; // auto_commander enabled && team has no commander yet
};

inline int ChooseInitialAutoClass(const InitialClassInput& in)
{
	const int futurePlayers = (std::max)(1, in.totalPlayers + 1);
	int engCap = 1000;
	if (in.allowed[3] && in.engineerQuotaSetting != 0)
	{
		const int baseQuota = in.engineerQuotaSetting > 0
			? in.engineerQuotaSetting
			: (std::max)(1, (futurePlayers + 2) / 4);
		const int extraCmd = in.needAutoCommander ? 1 : 0;
		int targetEng = baseQuota + extraCmd;
		if (in.engineerQuotaSetting < 0)
			engCap = EngineerCap(futurePlayers, baseQuota, in.engineerMaxSharePct) + extraCmd;
		if (targetEng > engCap)
			targetEng = engCap;
		if (in.counts[3] < targetEng)
			return 3;
	}

	// Balanced fill for remaining roles: Rifleman 35%, Grenadier 25%, Engineer 25% (up to cap), Scout 15%.
	static constexpr float kWeights[4] = { 0.15f, 0.35f, 0.25f, 0.25f };
	static constexpr int kTieOrder[4] = { 1, 2, 0, 3 }; // Rifleman -> Grenadier -> Scout -> Engineer
	int bestClass = -1;
	float bestScore = 1.0e9f;
	for (int cls : kTieOrder)
	{
		if (!in.allowed[cls])
			continue;
		if (cls == 3 && in.engineerQuotaSetting != 0 && in.counts[3] >= engCap)
			continue;
		const float score = (static_cast<float>(in.counts[cls]) + 0.5f) / kWeights[cls];
		if (score < bestScore - 1.0e-4f)
		{
			bestScore = score;
			bestClass = cls;
		}
	}
	if (bestClass >= 0)
		return bestClass;
	for (int cls : kTieOrder)
		if (in.allowed[cls])
			return cls;
	return 1;
}

// Dynamic class switching based on team needs (rcbot_empires_dynamic_classes).
// Counts all non-commander, non-EngiBot team players (humans + bots, including pending switches).
struct DynamicClassInput
{
	int counts[4] = {};        // 0=Scout, 1=Rifleman, 2=Grenadier, 3=Engineer
	int engineerQuota = 1;     // minimum field engineers wanted for the team
	int engineerCap = 1000;    // EngineerCap: more are switched back even while something is unbuilt
	int enemyVehicles = 0;     // known active enemy vehicles/APCs
	int unfinishedOwn = 0;     // own buildings currently under construction
	bool allowed[4] = { true, true, true, true }; // Wave 6: rcbot_empires_allowed_classes
	int minCounts[4] = { 0, 0, 0, 0 };            // Wave 6: rcbot_empires_min_*
};

struct DynamicClassDecision
{
	int fromClass = -1;        // source class to pull from (-1 = none)
	int toClass = -1;          // target class (-1 = no switch needed)
	const char* reason = nullptr;
};

inline DynamicClassDecision DecideDynamicClassSwitch(const DynamicClassInput& in)
{
	DynamicClassDecision out;
	const int scouts = in.counts[0];
	const int riflemen = in.counts[1];
	const int grenadiers = in.counts[2];
	const int engineers = in.counts[3];
	const int players = scouts + riflemen + grenadiers + engineers;

	auto canPullFrom = [&](int cls) -> bool {
		if (cls < 0 || cls > 3 || in.counts[cls] <= 0)
			return false;
		if (!in.allowed[cls])
			return true;
		return in.counts[cls] > in.minCounts[cls];
	};

	// Wave 6 (0a): Move bots off any disallowed class immediately.
	for (int c = 0; c < 4; ++c)
	{
		if (!in.allowed[c] && in.counts[c] > 0)
		{
			// Pick an allowed class that needs players most (unmet min first, else Rifleman/Grenadier/Engineer/Scout).
			int target = -1;
			for (int t = 0; t < 4; ++t)
				if (in.allowed[t] && in.counts[t] < in.minCounts[t])
				{
					target = t;
					break;
				}
			if (target < 0)
			{
				static const int kOrder[4] = { 1, 2, 3, 0 };
				for (int t : kOrder)
					if (in.allowed[t]) { target = t; break; }
			}
			if (target >= 0)
			{
				out.fromClass = c;
				out.toClass = target;
				out.reason = "class-disallowed";
				return out;
			}
		}
	}

	// Wave 6 (0b): Enforce configured per-class minimums (rcbot_empires_min_*).
	for (int t = 0; t < 4; ++t)
	{
		if (!in.allowed[t] || in.minCounts[t] <= 0 || in.counts[t] >= in.minCounts[t])
			continue;
		int bestDonor = -1;
		int bestSurplus = 0;
		for (int d = 0; d < 4; ++d)
		{
			if (d == t || !canPullFrom(d))
				continue;
			const int surplus = in.counts[d] - in.minCounts[d];
			if (surplus > bestSurplus)
			{
				bestSurplus = surplus;
				bestDonor = d;
			}
		}
		if (bestDonor >= 0)
		{
			out.fromClass = bestDonor;
			out.toClass = t;
			out.reason = "class-min";
			return out;
		}
	}

	if (players < 3)
		return out;

	const int engQuota = (std::max)(in.engineerQuota > 0 ? in.engineerQuota : 1, in.minCounts[3]);
	const int maxScouts = (std::max)(in.minCounts[0], players <= 4 ? 1 : (players / 4 > 1 ? players / 4 : 1));
	const int wantGrenadiers = (std::max)(in.minCounts[2], EmpiresAntiVehicle::WantedGrenadiers(players, in.enemyVehicles));
	const int maxEngineers = (std::max)(in.minCounts[3], (engQuota + 1) > (players / 2) ? (engQuota + 1) : (players / 2));
	const bool canPullEngineer = in.unfinishedOwn == 0 && engineers > engQuota + 1 && canPullFrom(3);

	// 1. Need anti-armor / anti-building Grenadier.
	if (in.allowed[2] && grenadiers < wantGrenadiers)
	{
		if (scouts > maxScouts && canPullFrom(0))
			out.fromClass = 0;
		else if (canPullEngineer)
			out.fromClass = 3;
		else if (riflemen > 1 && canPullFrom(1))
			out.fromClass = 1;
		else if (scouts > 0 && canPullFrom(0))
			out.fromClass = 0;
		else if (riflemen > 0 && canPullFrom(1))
			out.fromClass = 1;
		if (out.fromClass >= 0)
		{
			out.toClass = 2;
			out.reason = in.enemyVehicles > 0 ? "enemy-armor" : "need-grenadier";
			return out;
		}
	}

	// 2. Too many Scouts: shift an extra Scout to frontline Rifleman (or Grenadier if Rifleman disallowed).
	if (scouts > maxScouts && canPullFrom(0) && (in.allowed[1] || in.allowed[2]))
	{
		out.fromClass = 0;
		out.toClass = in.allowed[1] ? 1 : 2;
		out.reason = "excess-scout";
		return out;
	}

	// 3. Too many Engineers once construction is caught up (e.g. several humans went Engineer).
	const bool overCap = engineers > in.engineerCap;
	if (players >= 4 && canPullFrom(3) && (overCap || (in.unfinishedOwn == 0 && engineers > maxEngineers)))
	{
		const bool preferGren = in.allowed[2] && (grenadiers < wantGrenadiers || (in.enemyVehicles > 0 && grenadiers < riflemen));
		const int dest = preferGren ? 2 : (in.allowed[1] ? 1 : (in.allowed[2] ? 2 : -1));
		if (dest >= 0)
		{
			out.fromClass = 3;
			out.toClass = dest;
			out.reason = overCap ? "engineer-cap" : "excess-engineer";
			return out;
		}
	}

	// 4. Zero Riflemen in a 4+ player team: rebalance a surplus Grenadier or Scout.
	if (in.allowed[1] && players >= 4 && riflemen == 0)
	{
		if (grenadiers > wantGrenadiers + 1 && canPullFrom(2))
			out.fromClass = 2;
		else if (scouts > 1 && canPullFrom(0))
			out.fromClass = 0;
		if (out.fromClass >= 0)
		{
			out.toClass = 1;
			out.reason = "need-rifleman";
			return out;
		}
	}

	return out;
}
} // namespace EmpiresTeamDirector

// Runtime (bot_empires_team_director.cpp). Board of team 2/3 or nullptr before the first update.
const EmpiresTeamDirector::Board* EmpiresTeamDirectorBoard(int team);
void EmpiresTeamDirectorLevelReset();
// Immediately re-evaluate engineer quota on the next think (e.g. right after a team's sole
// starting engineer enters the CV via commander election while teammates are still at spawn).
void EmpiresTriggerEngineerQuotaNow(int team);
// rcbot_empires_vehicle_vf_grace: seconds the team still waits before its first vehicle purchase (0 = free).
float EmpiresTeamDirectorVehicleGraceLeft(int team);
// Start the grace window immediately once a finished VF is observed (avoids the 1.5 s director tick race
// where buyers entered goto-factory before vf-grace started, canyon 20261128-211331: BE #16/#20).
void EmpiresTeamDirectorNotifyFactoryReady(int team);
void EmpiresMatchFlowLevelReset(); // bot_empires_match_flow.cpp
// TODO 8.1: a team member on foot was killed at pos (rcbot_empires_hot_zones).
void EmpiresTeamDirectorRecordDeath(int team, float x, float y, float z, int userId, const char* how);
// TODO 28c: a driven friendly combat vehicle was destroyed at pos (rcbot_empires_vehicle_danger_cost).
void EmpiresTeamDirectorRecordVehicleLoss(int team, float x, float y, float z, int vehicleIndex, const char* how);
// TODO 5.16: team-wide suppression for capture flags behind closed map gates (clears on BlockGeneration change).
void EmpiresTeamDirectorMarkFlagNoPath(int team, int entity, unsigned blockGen);
bool EmpiresTeamDirectorIsFlagNoPath(int team, int entity, unsigned blockGen);
// Test only (rcbotd empires_test_kill_zone): a living bot of the armed team inside the zone is killed once
// (Hit marks it, Take reads the mark back in died()).
struct edict_t;
class Vector;
bool EmpiresTestKillZoneHit(edict_t* bot, int team, const Vector& at);
bool EmpiresTestKillZoneTake(int client);
void EmpiresTestKillZoneArm(float x, float y, float z, float radius, int team);

#endif
