#include "bot_empires_team_economy.h"
#include "bot_empires_vehicle_loadout.h"

#include <cstdio>
#include <cstdlib>

using namespace EmpiresTeamEconomy;

namespace
{
int failures = 0;
void Check(bool ok, const char* what)
{
	if (!ok)
	{
		std::printf("FAIL: %s\n", what);
		++failures;
	}
}
} // namespace

int main()
{
	// Wages cover the price: pool and reserve do not matter.
	Check(PurchaseAllowed(300.0f, 0.0f, 250.0f, 1000.0f), "wages pay all");
	// Pool pays the rest only if the reserve stays.
	Check(PurchaseAllowed(0.0f, 650.0f, 250.0f, 400.0f), "pool keeps reserve");
	Check(!PurchaseAllowed(0.0f, 600.0f, 250.0f, 400.0f), "pool would cut reserve");
	Check(PurchaseAllowed(100.0f, 550.0f, 250.0f, 400.0f), "wages part, pool rest keeps reserve");
	Check(!PurchaseAllowed(-1.0f, 600.0f, 250.0f, 400.0f), "unknown wages count as 0");
	Check(PurchaseAllowed(0.0f, -1.0f, 250.0f, 400.0f), "unknown pool: let the game decide");

	TeamState state;
	Check(ActiveReserve(state, 10.0f) == 0.0f, "no plan, no reserve");
	PublishReserve(state, 500.0f, 100.0f);
	Check(ActiveReserve(state, 110.0f) == 500.0f, "fresh reserve");
	Check(ActiveReserve(state, 116.0f) == 0.0f, "stale reserve expires");
	PublishReserve(state, 500.0f, 100.0f);
	KeepReserve(state, 114.0f);
	Check(ActiveReserve(state, 125.0f) == 500.0f, "kept reserve stays");
	PublishReserve(state, -5.0f, 120.0f);
	Check(ActiveReserve(state, 120.0f) == 0.0f, "negative reserve clamps");

	state.pendingUser = 3;
	state.poolBefore = 8362.0f;
	state.wagesBefore = 0.0f;
	LearnVehicleCost(state, 8117.0f, 0.0f);
	Check(state.vehicleCost == 245.0f && state.pendingUser == -1, "learn from pool");
	state.pendingUser = 3;
	state.poolBefore = 1000.0f;
	state.wagesBefore = 100.0f;
	LearnVehicleCost(state, 850.0f, 0.0f);
	Check(state.vehicleCost == 250.0f, "learn from pool + wages");
	state.pendingUser = 3;
	state.poolBefore = 1000.0f;
	state.wagesBefore = 0.0f;
	LearnVehicleCost(state, 1010.0f, 0.0f);
	Check(state.vehicleCost == 250.0f, "ignore implausible");

	Check(DeferToRicherBuyer(0.0f, 50.0f, 222.0f, 0.0f, 30.0f), "defer to richer");
	Check(!DeferToRicherBuyer(230.0f, 500.0f, 222.0f, 0.0f, 30.0f), "own wages cover");
	Check(!DeferToRicherBuyer(20.0f, 25.0f, 222.0f, 0.0f, 30.0f), "small gap");
	Check(!DeferToRicherBuyer(0.0f, 50.0f, 222.0f, 30.0f, 30.0f), "defer bounded");
	Check(!DeferToRicherBuyer(0.0f, -1.0f, 222.0f, 0.0f, 30.0f), "nobody else");

	// Etappe A1 (2/4): Shared live vehicle-buyer eligibility contract for DeferToRicherBuyer.
	{
		LiveVehicleBuyerCandidate selfAtVf;
		selfAtVf.alive = true;
		selfAtVf.freeForBuy = true;
		selfAtVf.vfDist = 450.0f;
		selfAtVf.enemyInSightOrCombat = false;
		selfAtVf.buyReadyWaitSeconds = 0.0f;
		selfAtVf.anotherBuyerOrCloserFree = false;
		selfAtVf.wages = 0.0f;
		Check(IsLiveVehicleBuyerEligible(selfAtVf), "buyer standing at VF out of combat is eligible");

		// Playtest 20261207 bug: richer frontline bot at 10,000 HU (even out of combat) MUST NOT block VF buyer.
		LiveVehicleBuyerCandidate richFrontline = selfAtVf;
		richFrontline.vfDist = 10000.0f;
		richFrontline.wages = 22.0f;
		Check(!IsLiveVehicleBuyerEligible(richFrontline), "frontline bot at 10,000 HU is NOT eligible");

		// Even if buyWait >= 25 s, a far bot with a closer free candidate (selfAtVf) is NOT eligible.
		LiveVehicleBuyerCandidate richFrontlineFallbackBlocked = richFrontline;
		richFrontlineFallbackBlocked.buyReadyWaitSeconds = 35.0f;
		richFrontlineFallbackBlocked.anotherBuyerOrCloserFree = true;
		Check(!IsLiveVehicleBuyerEligible(richFrontlineFallbackBlocked),
			"far frontline bot blocked by closer VF candidate even after 25 s wait");

		// Richer bot near VF but currently under enemy sight/combat MUST NOT block VF buyer.
		LiveVehicleBuyerCandidate richInCombatAtVf = selfAtVf;
		richInCombatAtVf.vfDist = 700.0f;
		richInCombatAtVf.enemyInSightOrCombat = true;
		richInCombatAtVf.wages = 80.0f;
		Check(!IsLiveVehicleBuyerEligible(richInCombatAtVf), "bot in combat at VF is NOT eligible");

		const LiveVehicleBuyerCandidate ineligiblePeers[3] = {
			richFrontline, richFrontlineFallbackBlocked, richInCombatAtVf
		};
		int bestIdx = 99;
		float bestWages = 99.0f;
		Check(!ShouldDeferToRicherEligibleBuyer(
			selfAtVf, ineligiblePeers, 3, 250.0f, 0.0f, 30.0f, &bestIdx, &bestWages),
			"VF buyer does NOT defer to far frontline or in-combat richer teammates");
		Check(bestIdx == -1 && bestWages < 0.0f, "no eligible richer teammate selected");

		// Richer eligible teammate standing near VF out of combat DOES have priority.
		LiveVehicleBuyerCandidate richEligibleAtVf = selfAtVf;
		richEligibleAtVf.vfDist = 900.0f;
		richEligibleAtVf.wages = 35.0f;
		Check(IsLiveVehicleBuyerEligible(richEligibleAtVf), "richer bot near VF out of combat is eligible");

		const LiveVehicleBuyerCandidate mixedPeers[3] = {
			richFrontline, richInCombatAtVf, richEligibleAtVf
		};
		Check(ShouldDeferToRicherEligibleBuyer(
			selfAtVf, mixedPeers, 3, 250.0f, 0.0f, 30.0f, &bestIdx, &bestWages),
			"VF buyer DOES defer to richer eligible teammate at VF");
		Check(bestIdx == 2 && bestWages == 35.0f, "selects the eligible VF teammate, ignoring richer in-combat peer");

		// Symmetry: the richer eligible teammate itself does NOT defer to the poorer VF bot.
		const LiveVehicleBuyerCandidate poorerPeers[1] = { selfAtVf };
		Check(!ShouldDeferToRicherEligibleBuyer(
			richEligibleAtVf, poorerPeers, 1, 250.0f, 0.0f, 30.0f, &bestIdx, &bestWages),
			"richer eligible buyer proceeds instead of deferring to poorer peer");

		// Far-buyer fallback: two equally-far out-of-combat bots after >= 25 s wait both pass eligibility
		// and defer cleanly to the richer one.
		LiveVehicleBuyerCandidate farSelf = selfAtVf;
		farSelf.vfDist = 5000.0f;
		farSelf.buyReadyWaitSeconds = 30.0f;
		farSelf.wages = 5.0f;
		LiveVehicleBuyerCandidate farRich = farSelf;
		farRich.vfDist = 5100.0f;
		farRich.wages = 45.0f;
		Check(IsLiveVehicleBuyerEligible(farSelf) && IsLiveVehicleBuyerEligible(farRich),
			"equally far candidates both eligible under 25 s far-buyer fallback");
		Check(ShouldDeferToRicherEligibleBuyer(farSelf, &farRich, 1, 250.0f, 0.0f, 30.0f),
			"far fallback defers to equally-far richer eligible peer");
	}

	Check(VehicleDriverLimit(11, 3, 5000.0f) == 3, "explicit driver limit respected");
	// Wave 4b: ~30% default ratio, >= 50% infantry floor, higher wealth thresholds (1800 / 2800).
	Check(VehicleDriverLimit(3, -1, 800.0f) == 1, "3-player team normal pool -> 1 driver (67% infantry)");
	Check(VehicleDriverLimit(5, -1, 800.0f) == 1, "5-player team normal pool -> 1 driver (80% infantry)");
	Check(VehicleDriverLimit(5, -1, 2000.0f) == 2, "5-player team >= 1800 -> 2 drivers (60% infantry)");
	Check(VehicleDriverLimit(5, -1, 3500.0f) == 2, "5-player team >= 2800 capped at 2 (>= 50% infantry floor)");
	Check(VehicleDriverLimit(10, -1, 800.0f) == 3, "10-player team normal pool -> 3 drivers (30%)");
	Check(VehicleDriverLimit(10, -1, 1799.0f) == 3, "10-player team below 1800 -> no wealth bonus yet");
	Check(VehicleDriverLimit(10, -1, 1800.0f) == 4, "10-player team >= 1800 -> +1 driver (4/10)");
	Check(VehicleDriverLimit(10, -1, 2800.0f) == 5, "10-player team >= 2800 -> +2 drivers (5/10 = 50% infantry)");
	Check(VehicleDriverLimit(11, -1, 800.0f) == 3, "11-player team normal pool -> 3 drivers");
	Check(VehicleDriverLimit(11, -1, 1900.0f) == 4, "11-player team >= 1800 -> 4 drivers");
	Check(VehicleDriverLimit(11, -1, 2900.0f) == 5, "11-player team >= 2800 -> 5 drivers (6/11 >= 50% infantry)");
	Check(VehicleDriverLimit(7, -1, 3000.0f) == 3, "7-player team capped at 3 (4/7 >= 50% infantry)");

	// Wave 4b: Human-driven combat vehicles count against team saturation; 1st Spawn-APC priority.
	Check(CanAddVehicleDriver(10, 0, 2, -1, 800.0f, false), "10 players, 2 human tanks -> bot can take 3rd slot");
	Check(!CanAddVehicleDriver(10, 0, 3, -1, 800.0f, false), "10 players, 3 human tanks -> bots scale back to 0 combat tanks");
	Check(CanAddVehicleDriver(10, 0, 3, -1, 800.0f, true), "10 players, 3 human tanks -> 1st Spawn-APC still allowed (6/10 infantry)");
	Check(CanAddVehicleDriver(10, 0, 4, -1, 800.0f, true), "10 players, 4 human tanks -> 1st Spawn-APC still allowed (5/10 infantry)");
	Check(!CanAddVehicleDriver(10, 0, 5, -1, 800.0f, true), "10 players, 5 human tanks -> blocked (infantry floor 50% reached)");
	Check(CanAddVehicleDriver(10, 3, 0, -1, 800.0f, true), "10 players, 3 bot tanks -> 1st Spawn-APC allowed on top (4/10)");
	Check(!CanAddVehicleDriver(10, 3, 0, -1, 800.0f, false), "10 players, 3 bot tanks -> 4th combat tank blocked");
	Check(!CanAddVehicleDriver(10, 0, 1, 1, 5000.0f, true), "explicit limit=1 respected even with needFirstApc");

	Team(2).reserve = 7.0f;
	Reset();
	Check(Team(2).reserve == 0.0f && &Team(99) == &Team(0), "reset and range");

	// Etappe A1 (3/4): Central team opening-jeep reservation (12 parallel bots at round start).
	{
		TeamState team;
		constexpr int kBots = 12;
		int claimCount = 0;
		int winnerUserId = -1;
		int jeepLoadouts = 0;
		int combatOrApcLoadouts = 0;
		bool researchAll[EmpiresCommanderEconomy::kResearchItemCount] = {};
		researchAll[EmpiresCommanderEconomy::kResearchMediumTank] = true;
		researchAll[EmpiresCommanderEconomy::kResearchHeavyTank] = true;
		researchAll[EmpiresCommanderEconomy::kResearchApcSpawn] = true;

		// 12 teammates simultaneously ask for the opening jeep at t = 30.0 s.
		for (int i = 0; i < kBots; ++i)
		{
			const int uid = 101 + i;
			const bool canClaim = CanClaimOpeningJeep(team, uid, 30.0f, true, false);
			const bool claimed = TryClaimOpeningJeep(team, uid, 30.0f, true, false);
			Check(canClaim == claimed, "CanClaimOpeningJeep matches TryClaimOpeningJeep");
			if (claimed)
			{
				++claimCount;
				winnerUserId = uid;
			}
		}
		Check(claimCount == 1 && winnerUserId == 101,
			"12 parallel bots at round start produce exactly 1 opening-jeep reservation");

		// All 12 proceed to purchase loadout selection at t = 35.0 s: ONLY the 1 claimant buys a Jeep,
		// while the other 11 choose regular combat tanks or APCs.
		for (int i = 0; i < kBots; ++i)
		{
			const int uid = 101 + i;
			const bool holds = HoldsOpeningJeepReservation(team, uid, 35.0f, false);
			const bool wantApc = !holds && i == 1;
			const EmpiresVehicleLoadout::Loadout lo = EmpiresVehicleLoadout::ChoosePurchaseLoadout(
				/*nf=*/true, /*wantJeep=*/holds, researchAll, /*budget=*/5000.0f,
				/*wantApc=*/wantApc, /*allowMissiles=*/true, /*allowHeavyTier=*/true,
				/*maxChassisTier=*/3, /*blockedChassisMask=*/0u);
			if (IsJeepChassis(lo.chassis))
				++jeepLoadouts;
			else
				++combatOrApcLoadouts;
		}
		Check(jeepLoadouts == 1 && combatOrApcLoadouts == kBots - 1,
			"exactly 1 bot buys a Jeep while all other 11 bots choose regular tanks/APCs");

		// Once the winner completes the Jeep purchase, the team reservation is permanently fulfilled:
		// subsequent queries (even if the jeep later dies so teamHasJeep == false) buy 0 more jeeps.
		CompleteOpeningJeepPurchase(team, winnerUserId, /*nf_jeep=*/0);
		Check(!HoldsOpeningJeepReservation(team, winnerUserId, 36.0f, false),
			"winner no longer holds opening-jeep claim after completing purchase");
		for (int i = 0; i < kBots; ++i)
		{
			const int uid = 101 + i;
			Check(!TryClaimOpeningJeep(team, uid, 40.0f, true, false),
				"no second opening jeep can be claimed after team already bought one");
		}

		// Aborting/resetting before purchase releases the claim immediately for another teammate.
		TeamState teamAbort;
		Check(TryClaimOpeningJeep(teamAbort, 201, 20.0f, true, false), "bot 201 claims opening jeep");
		Check(!TryClaimOpeningJeep(teamAbort, 202, 21.0f, true, false), "bot 202 blocked while 201 holds claim");
		ReleaseOpeningJeepReservation(teamAbort, 201);
		Check(!HoldsOpeningJeepReservation(teamAbort, 201, 22.0f, false),
			"reset/abort immediately clears bot 201 reservation (non-sticky)");
		Check(TryClaimOpeningJeep(teamAbort, 202, 22.0f, true, false),
			"bot 202 can claim once bot 201 aborted before buying");

		// Short TTL expiry if claimant stalls without releasing.
		Check(!TryClaimOpeningJeep(teamAbort, 203, 22.0f + kOpeningJeepReservationTtl - 1.0f, true, false),
			"claim stays exclusive before TTL expires");
		Check(TryClaimOpeningJeep(teamAbort, 203, 22.0f + kOpeningJeepReservationTtl, true, false),
			"expired TTL allows another eligible bot to claim");

		// Immediate invalidation when an external/human jeep already exists on the team.
		Check(!HoldsOpeningJeepReservation(teamAbort, 203, 25.0f + kOpeningJeepReservationTtl, true),
			"existing team jeep immediately invalidates active reservation");
		InvalidateOpeningJeepIfFulfilled(teamAbort, true);
		Check(!TryClaimOpeningJeep(teamAbort, 204, 26.0f + kOpeningJeepReservationTtl, true, false),
			"invalidated reservation stays fulfilled even after human jeep later dies");
	}

	// TODO 56: Commanderless vehicle arena vs escort vs standard CV map classification & driver cap.
	{
		Check(ClassifyVehicleMapMode("emp_vehicletraining_2013", false, true, true, -1) ==
			VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA,
			"TODO56-1 emp_vehicletraining_2013 without CVs and with both VFs -> arena");
		Check(ClassifyVehicleMapMode("as_escort", false, true, false, -1) ==
			VehicleMapMode::ESCORT_OR_INFANTRY_OBJECTIVE,
			"TODO56-2 as_escort stays escort/infantry-balanced");
		Check(ClassifyVehicleMapMode("emp_escort", false, true, true, -1) ==
			VehicleMapMode::ESCORT_OR_INFANTRY_OBJECTIVE,
			"TODO56-3 emp_escort stays escort/infantry-balanced");
		Check(ClassifyVehicleMapMode("emp_crossroads", true, true, true, -1) ==
			VehicleMapMode::STANDARD_COMMANDER,
			"TODO56-4 standard CV map stays STANDARD_COMMANDER");
		Check(ClassifyVehicleMapMode("emp_crossroads", true, true, true, 1) ==
			VehicleMapMode::COMMANDERLESS_VEHICLE_ARENA,
			"TODO56-5 cvarOverride=1 forces arena mode");
		Check(ClassifyVehicleMapMode("emp_vehicletraining_2013", false, true, true, 0) ==
			VehicleMapMode::STANDARD_COMMANDER,
			"TODO56-6 cvarOverride=0 disables arena auto-detection");
		Check(VehicleDriverLimit(8, -1, 100.0f, true) == 8 &&
			CanAddVehicleDriver(8, 7, 0, -1, 100.0f, false, true),
			"TODO56-7 arenaAllVehicles lifts 50% infantry cap so every bot can buy a vehicle");
	}

	// TODO 57: Sequential VF bay slot queue, heartbeat, release + post-spawn clear, lateral staging.
	{
		FactoryBaySlot bay;
		Check(TryClaimFactoryBay(bay, 310, 11, 50.0f), "TODO57-1 first buyer claims VF bay");
		Check(IsFactoryBayHeldByOther(bay, 310, 12, 51.0f), "TODO57-2 second buyer sees bay held by first");
		Check(!TryClaimFactoryBay(bay, 310, 12, 52.0f), "TODO57-3 second buyer cannot steal active bay");
		RefreshFactoryBay(bay, 310, 11, 53.0f);
		Check(!TryClaimFactoryBay(bay, 310, 12, 55.5f), "TODO57-4 refreshed heartbeat holds bay");
		ReleaseFactoryBay(bay, 11, 56.0f, true);
		Check(IsFactoryBayInPostSpawnClear(bay, 310, 56.5f), "TODO57-5 post-spawn clear window active right after spawn");
		Check(!TryClaimFactoryBay(bay, 310, 12, 56.5f), "TODO57-6 next buyer waits for post-spawn clear window");
		Check(TryClaimFactoryBay(bay, 310, 12, 58.0f), "TODO57-7 next buyer claims bay cleanly once clear elapsed");
		// Stalled heartbeat expires cleanly after kFactoryBayHeartbeatTtl.
		Check(TryClaimFactoryBay(bay, 310, 13, 58.0f + kFactoryBayHeartbeatTtl + 0.5f),
			"TODO57-8 expired heartbeat releases bay to next queued buyer");
		float back0 = 0.0f, side0 = 0.0f, back1 = 0.0f, side1 = 0.0f;
		ComputeFactoryQueueWaitOffset(0, back0, side0);
		ComputeFactoryQueueWaitOffset(1, back1, side1);
		Check(back0 >= 150.0f && side0 > 0.0f && side1 < 0.0f,
			"TODO57-9 queue wait offsets stagger left/right outside the bay exit axis");
	}

	if (failures == 0)
		std::printf("team economy tests passed\n");
	return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
