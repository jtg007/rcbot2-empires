#pragma once

#include "bot_empires_team_director.h"

// Shared money picture of one team (TODO 5.5a): the Commander publishes what it needs for
// its next building/research (reserve); bots buying vehicles from the team pool leave that
// much in it. Purchases paid from the buyer's own wages never touch the pool (RE
// vehicle-driving.md "Wages and team pool"), so they are always allowed.
// Pure logic, no engine types: unit test bot_empires_team_economy_test.cpp.
namespace EmpiresTeamEconomy
{
constexpr int kTeams = 4;
constexpr float kReserveLifetime = 15.0f;   // no fresh plan from a Commander = no reserve
constexpr float kDefaultVehicleCost = 250.0f; // light tank, cannon+MG (runs 15:5x, 192/245)
constexpr float kOpeningJeepReservationTtl = 30.0f; // short active-purchase TTL for the 1 team opening jeep

// Central per-team opening-jeep purchase reservation (Etappe A1 3/4): replaces the
// sticky per-bot wantJeep flag. At most 1 bot per team may hold an active claim during
// its walk+buy window; the reservation expires immediately once any jeep exists or is bought.
struct OpeningJeepReservation
{
	int ownerUserId = -1;
	float expiresAt = 0.0f;
	bool fulfilled = false;
};

// TODO 57: Per-team Vehicle Factory bay build slot so multiple concurrent buyers queue
// outside the ramp and purchase sequentially instead of colliding in BUYING/WAIT_SPAWN
// and falsely triggering chassis-restricted bans.
constexpr float kFactoryBayHeartbeatTtl = 4.0f;
constexpr float kFactoryBayPostSpawnClearSec = 1.5f;

struct FactoryBaySlot
{
	int ownerUserId = -1;
	int factoryIndex = -1;
	float claimedAt = 0.0f;
	float heartbeatAt = 0.0f;
	float postSpawnClearUntil = 0.0f;
};

struct TeamState
{
	float reserve = 0.0f;
	float reserveAt = -1.0e9f;
	float vehicleCost = kDefaultVehicleCost; // learned from the last purchase
	// Snapshot right before emp_vehicle_build, to learn the price afterwards.
	int pendingUser = -1;
	float poolBefore = 0.0f;
	float wagesBefore = 0.0f;
	OpeningJeepReservation openingJeep;
	FactoryBaySlot factoryBay;
};

inline bool IsFactoryBaySlotActive(const FactoryBaySlot& slot, int factoryIndex, float now)
{
	if (slot.ownerUserId < 0 || slot.factoryIndex != factoryIndex)
		return false;
	if (now < slot.heartbeatAt)
		return false; // map change / clock rewind
	return (now - slot.heartbeatAt) <= kFactoryBayHeartbeatTtl;
}

inline bool IsFactoryBayHeldByOther(const FactoryBaySlot& slot, int factoryIndex, int userId, float now)
{
	return IsFactoryBaySlotActive(slot, factoryIndex, now) && slot.ownerUserId != userId;
}

inline bool IsFactoryBayInPostSpawnClear(const FactoryBaySlot& slot, int factoryIndex, float now)
{
	return slot.factoryIndex == factoryIndex && now >= 0.0f && now < slot.postSpawnClearUntil &&
		(slot.postSpawnClearUntil - now) <= 15.0f;
}

inline bool TryClaimFactoryBay(FactoryBaySlot& slot, int factoryIndex, int userId, float now)
{
	if (userId < 0 || factoryIndex <= 0)
		return false;
	if (IsFactoryBayHeldByOther(slot, factoryIndex, userId, now))
		return false;
	if (slot.ownerUserId != userId && IsFactoryBayInPostSpawnClear(slot, factoryIndex, now))
		return false;
	if (slot.ownerUserId != userId || slot.factoryIndex != factoryIndex)
		slot.claimedAt = now;
	slot.ownerUserId = userId;
	slot.factoryIndex = factoryIndex;
	slot.heartbeatAt = now;
	return true;
}

inline void RefreshFactoryBay(FactoryBaySlot& slot, int factoryIndex, int userId, float now)
{
	if (userId >= 0 && slot.ownerUserId == userId && slot.factoryIndex == factoryIndex)
		slot.heartbeatAt = now;
}

inline void ReleaseFactoryBay(FactoryBaySlot& slot, int userId, float now, bool vehicleSpawned)
{
	if (userId >= 0 && slot.ownerUserId == userId)
	{
		slot.ownerUserId = -1;
		slot.heartbeatAt = 0.0f;
		if (vehicleSpawned)
			slot.postSpawnClearUntil = now + kFactoryBayPostSpawnClearSec;
	}
}

// Compute a lateral staging offset (in HU) for queued VF buyers so they wait beside the
// ramp/entrance without blocking newly built vehicles driving straight out of the bay.
inline void ComputeFactoryQueueWaitOffset(int queueIndex, float& outBackHU, float& outSideHU)
{
	const int idx = queueIndex > 0 ? queueIndex : 0;
	const int row = idx / 2;
	const float sideSign = (idx % 2 == 0) ? 1.0f : -1.0f;
	outBackHU = 160.0f + static_cast<float>(row) * 110.0f;
	outSideHU = sideSign * (150.0f + static_cast<float>(row) * 45.0f);
}

// TODO 56: Distinguish standard CV matches, escort/assault maps (keep infantry balance),
// and commanderless Vehicle Factory arenas (e.g. emp_vehicletraining_2013: all bots buy).
enum class VehicleMapMode
{
	STANDARD_COMMANDER = 0,
	ESCORT_OR_INFANTRY_OBJECTIVE = 1,
	COMMANDERLESS_VEHICLE_ARENA = 2
};

inline bool StrContainsCaseInsensitive(const char* haystack, const char* needle)
{
	if (haystack == nullptr || needle == nullptr || needle[0] == '\0')
		return false;
	for (const char* h = haystack; *h != '\0'; ++h)
	{
		const char* a = h;
		const char* b = needle;
		while (*a != '\0' && *b != '\0')
		{
			char ca = *a;
			char cb = *b;
			if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
			if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
			if (ca != cb)
				break;
			++a;
			++b;
		}
		if (*b == '\0')
			return true;
	}
	return false;
}

inline bool StrStartsWithCaseInsensitive(const char* s, const char* prefix)
{
	if (s == nullptr || prefix == nullptr)
		return false;
	while (*prefix != '\0')
	{
		if (*s == '\0')
			return false;
		char ca = *s;
		char cb = *prefix;
		if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
		if (ca != cb)
			return false;
		++s;
		++prefix;
	}
	return true;
}

inline VehicleMapMode ClassifyVehicleMapMode(const char* mapName, bool hasAnyCv,
	bool ownHasVf, bool enemyHasVf, int cvarOverride = -1)
{
	if (cvarOverride == 1)
		return VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA;
	if (cvarOverride == 0)
		return VehicleMapMode::STANDARD_COMMANDER;
	const bool isEscort = StrStartsWithCaseInsensitive(mapName, "as_") ||
		StrContainsCaseInsensitive(mapName, "escort");
	if (isEscort)
		return VehicleMapMode::ESCORT_OR_INFANTRY_OBJECTIVE;
	if (hasAnyCv)
		return VehicleMapMode::STANDARD_COMMANDER;
	if (ownHasVf && (enemyHasVf ||
		StrContainsCaseInsensitive(mapName, "vehicletraining") ||
		StrContainsCaseInsensitive(mapName, "veh_train") ||
		StrContainsCaseInsensitive(mapName, "tankwar")))
	{
		return VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA;
	}
	return VehicleMapMode::STANDARD_COMMANDER;
}

inline TeamState& Team(int team)
{
	static TeamState teams[kTeams];
	return teams[team >= 0 && team < kTeams ? team : 0];
}

inline void Reset()
{
	for (int i = 0; i < kTeams; ++i)
		Team(i) = TeamState();
}

inline bool IsJeepChassis(int chassis)
{
	return chassis == 0 || chassis == 8;
}

inline void ResetOpeningJeepReservations()
{
	for (int i = 0; i < kTeams; ++i)
		Team(i).openingJeep = OpeningJeepReservation();
}

// Immediately expire any active claim once a jeep already exists in the team.
inline void InvalidateOpeningJeepIfFulfilled(TeamState& state, bool teamHasJeep)
{
	if (!teamHasJeep)
		return;
	state.openingJeep.fulfilled = true;
	state.openingJeep.ownerUserId = -1;
	state.openingJeep.expiresAt = 0.0f;
}

// Read-only probe: true if this bot is allowed to claim the single team opening-jeep slot.
inline bool CanClaimOpeningJeep(const TeamState& state, int userId, float now,
	bool openingWindowActive, bool teamHasJeep)
{
	if (!openingWindowActive || teamHasJeep || state.openingJeep.fulfilled || userId < 0)
		return false;
	if (state.openingJeep.ownerUserId < 0 || now >= state.openingJeep.expiresAt)
		return true;
	return state.openingJeep.ownerUserId == userId;
}

// Atomically claim the single team opening-jeep slot with a short active-purchase TTL.
inline bool TryClaimOpeningJeep(TeamState& state, int userId, float now,
	bool openingWindowActive, bool teamHasJeep, float ttl = kOpeningJeepReservationTtl)
{
	if (teamHasJeep)
	{
		InvalidateOpeningJeepIfFulfilled(state, true);
		return false;
	}
	if (!CanClaimOpeningJeep(state, userId, now, openingWindowActive, false))
		return false;
	const float clampedTtl = ttl > 0.0f ? ttl : kOpeningJeepReservationTtl;
	state.openingJeep.ownerUserId = userId;
	state.openingJeep.expiresAt = now + clampedTtl;
	return true;
}

// True only while this bot is the current active claimant, within TTL, and no jeep exists yet.
inline bool HoldsOpeningJeepReservation(const TeamState& state, int userId, float now, bool teamHasJeep)
{
	if (teamHasJeep || state.openingJeep.fulfilled || userId < 0)
		return false;
	return state.openingJeep.ownerUserId == userId && now < state.openingJeep.expiresAt;
}

// Release an unfulfilled claim when the claimant dies, aborts, or resets before buying.
inline void ReleaseOpeningJeepReservation(TeamState& state, int userId)
{
	if (userId >= 0 && state.openingJeep.ownerUserId == userId)
	{
		state.openingJeep.ownerUserId = -1;
		state.openingJeep.expiresAt = 0.0f;
	}
}

// Complete a team vehicle purchase: any bought jeep marks the team opening need fulfilled
// immediately; any other completed buy by the claimant releases its claim.
inline void CompleteOpeningJeepPurchase(TeamState& state, int userId, int boughtChassis)
{
	if (IsJeepChassis(boughtChassis))
	{
		state.openingJeep.fulfilled = true;
		state.openingJeep.ownerUserId = -1;
		state.openingJeep.expiresAt = 0.0f;
		return;
	}
	ReleaseOpeningJeepReservation(state, userId);
}

inline void PublishReserve(TeamState& state, float reserve, float now)
{
	state.reserve = reserve > 0.0f ? reserve : 0.0f;
	state.reserveAt = now;
}

// The Commander is still on the same plan but waits (unfinished building, result check):
// keep its last reserve alive.
inline void KeepReserve(TeamState& state, float now)
{
	state.reserveAt = now;
}

inline float ActiveReserve(const TeamState& state, float now)
{
	return now - state.reserveAt <= kReserveLifetime ? state.reserve : 0.0f;
}

// The game takes wages first, the rest from the pool (0x6545bd / 0x65595f). Unknown wages
// (< 0) count as 0. Unknown pool (< 0): allowed, the game itself rejects what it cannot pay.
inline bool PurchaseAllowed(float wages, float pool, float cost, float reserve)
{
	if (wages < 0.0f)
		wages = 0.0f;
	if (wages >= cost || pool < 0.0f)
		return true;
	return pool - (cost - wages) >= reserve;
}

// Buyer with the highest wages first (5.5a): a bot whose wages do not cover the price lets a
// free teammate with clearly more wages buy, so less comes from the pool. Bounded by the
// caller (maxDefer) so a teammate that never buys cannot block the purchase.
inline bool DeferToRicherBuyer(float wages, float richestOther, float cost, float deferredFor, float maxDefer)
{
	if (wages < 0.0f)
		wages = 0.0f;
	if (richestOther < 0.0f || wages >= cost || deferredFor >= maxDefer)
		return false;
	return richestOther >= wages + 10.0f;
}

// Single-source-of-truth eligibility contract for active live vehicle buyers at the VF
// (Etappe A1): used BOTH for a bot's own purchase admission and for teammate filtering in
// DeferToRicherBuyer, so an ineligible frontline bot (too far from VF or under enemy
// sight/combat) can never block an eligible buyer standing at the VF.
struct LiveVehicleBuyerCandidate
{
	bool alive = false;
	bool freeForBuy = false;             // stage == NONE, no cooldowns, not engineer/commander-duty/in-vehicle/human-order
	float vfDist = -1.0f;                // 2D distance to own Vehicle Factory
	bool enemyInSightOrCombat = false;   // visible enemy, recent combat, or world-LOS threat
	float buyReadyWaitSeconds = 0.0f;    // team wait duration for the 25 s far-buyer fallback
	bool anotherBuyerOrCloserFree = false;
	float wages = -1.0f;
};

inline bool IsLiveVehicleBuyerEligible(const LiveVehicleBuyerCandidate& candidate)
{
	if (!candidate.alive || !candidate.freeForBuy)
		return false;
	return EmpiresTeamDirector::CanStartLiveVehicleBuy(
		candidate.vfDist,
		candidate.enemyInSightOrCombat,
		candidate.buyReadyWaitSeconds,
		candidate.anotherBuyerOrCloserFree);
}

// Highest wages among teammates that satisfy IsLiveVehicleBuyerEligible().
// Returns -1.0f (outBestIndex = -1) when no teammate is currently an eligible buyer.
inline float RichestEligibleBuyerWages(const LiveVehicleBuyerCandidate* teammates,
	int teammateCount, int* outBestIndex = nullptr)
{
	if (outBestIndex != nullptr)
		*outBestIndex = -1;
	if (teammates == nullptr || teammateCount <= 0)
		return -1.0f;
	float richest = -1.0f;
	int bestIdx = -1;
	for (int i = 0; i < teammateCount; ++i)
	{
		if (!IsLiveVehicleBuyerEligible(teammates[i]))
			continue;
		if (teammates[i].wages > richest)
		{
			richest = teammates[i].wages;
			bestIdx = i;
		}
	}
	if (outBestIndex != nullptr)
		*outBestIndex = bestIdx;
	return richest;
}

// Defer only when self is itself an eligible buyer and at least one teammate is ALSO
// currently eligible under IsLiveVehicleBuyerEligible() with clearly higher wages.
inline bool ShouldDeferToRicherEligibleBuyer(const LiveVehicleBuyerCandidate& self,
	const LiveVehicleBuyerCandidate* teammates, int teammateCount,
	float cost, float deferredFor, float maxDefer,
	int* outRichestIndex = nullptr, float* outRichestWages = nullptr)
{
	if (outRichestIndex != nullptr)
		*outRichestIndex = -1;
	if (outRichestWages != nullptr)
		*outRichestWages = -1.0f;
	if (!IsLiveVehicleBuyerEligible(self))
		return false;
	int bestIdx = -1;
	const float richest = RichestEligibleBuyerWages(teammates, teammateCount, &bestIdx);
	if (outRichestIndex != nullptr)
		*outRichestIndex = bestIdx;
	if (outRichestWages != nullptr)
		*outRichestWages = richest;
	return DeferToRicherBuyer(self.wages, richest, cost, deferredFor, maxDefer);
}

// Price = what left the pool plus what left the wages. Pool income in between makes it
// slightly low; implausible values are ignored.
inline void LearnVehicleCost(TeamState& state, float poolAfter, float wagesAfter)
{
	if (state.pendingUser < 0 || state.poolBefore < 0.0f || poolAfter < 0.0f)
		return;
	const float paid = (state.poolBefore - poolAfter) +
		(state.wagesBefore > 0.0f && wagesAfter >= 0.0f ? state.wagesBefore - wagesAfter : 0.0f);
	state.pendingUser = -1;
	if (paid >= 50.0f && paid <= 3000.0f)
		state.vehicleCost = paid;
}
// Concurrent combat-vehicle driver limit for a team (Wave 4b):
// - Explicit cvar override when configuredLimit >= 0.
// - Auto mode (configuredLimit < 0): ~30% of total team players (bots + humans), keeping at least
//   50% of the entire team on foot (maxDrivers <= totalTeamPlayers / 2 for teams >= 2).
// - Wealth bonus (+1 at >= 1800, +2 at >= 2800) only applies while the >= 50% infantry floor holds.
inline int VehicleDriverLimit(int totalTeamPlayers, int configuredLimit, float teamPool,
	bool arenaAllVehicles = false)
{
	if (configuredLimit >= 0)
		return configuredLimit;
	if (totalTeamPlayers <= 0)
		return 0;
	if (arenaAllVehicles)
		return totalTeamPlayers;
	if (totalTeamPlayers == 1)
		return 1;
	const int maxByInfantry = totalTeamPlayers / 2; // >= 50% of the entire team stays infantry
	int base = (totalTeamPlayers * 3 + 4) / 10;     // ~30% (1 for 3-5, 2 for 6-8, 3 for 9-11, 4 for 12-15)
	if (base < 1)
		base = 1;
	if (base > maxByInfantry)
		base = maxByInfantry;
	int bonus = 0;
	if (teamPool >= 2800.0f)
		bonus = 2;
	else if (teamPool >= 1800.0f)
		bonus = 1;
	const int target = base + bonus;
	return target < maxByInfantry ? target : maxByInfantry;
}

// Team vehicle saturation check including living human-driven combat vehicles (excluding CV).
// When humans already drive tanks, bots automatically scale back so >= 50% of the team stays on foot.
// In auto mode (configuredLimit < 0), 1 Spawn-APC stays additionally/priority allowed when the team
// has 0 active APCs (needFirstApc == true), as long as the >= 50% infantry floor is preserved.
inline bool CanAddVehicleDriver(int totalTeamPlayers, int botDrivers, int humanDrivers,
	int configuredLimit, float teamPool, bool needFirstApc = false, bool arenaAllVehicles = false)
{
	const int limit = VehicleDriverLimit(totalTeamPlayers, configuredLimit, teamPool, arenaAllVehicles);
	const int totalDrivers = (botDrivers > 0 ? botDrivers : 0) + (humanDrivers > 0 ? humanDrivers : 0);
	if (totalDrivers < limit)
		return true;
	if (needFirstApc && configuredLimit < 0 && totalTeamPlayers >= 2)
	{
		const int maxByInfantry = totalTeamPlayers / 2;
		if (totalDrivers < maxByInfantry && (totalDrivers < limit + 1 || botDrivers <= 0))
			return true;
	}
	return false;
}
} // namespace EmpiresTeamEconomy
