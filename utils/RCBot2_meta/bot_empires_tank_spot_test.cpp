#include <cassert>
#include <cstdio>
#include <cstring>

#include "bot_empires_tank_spot.h"

namespace
{
using namespace EmpiresTankSpot;

GrenadierDecisionInput BaseGrenadierInput()
{
	GrenadierDecisionInput in;
	in.isGrenadier = true;
	in.aliveOnFoot = true;
	in.featureEnabled = true;
	in.hasSpottedVehicle = true;
	in.vehicleDist = 1400.0f;
	in.rpgAmmo = 6;
	in.rpgFireLineClear = true;
	in.mortarAmmo = 6;
	in.mortarUsable = true;
	in.mortarArcClear = true;
	in.nearestFriendlyToImpact = 800.0f;
	in.canAdvanceForLine = true;
	return in;
}

void TestTableRecordTtlExpiryDeathAndTeamChange()
{
	HumanSpottedVehicleTable tbl;
	assert(tbl.ActiveCount(10.0f) == 0);

	// Record spotted enemy tank (ent=120, serial=77, enemyTeam=3 BE) at t=10.0
	assert(tbl.RecordSpot(120, 77, 3, 5, 100.0f, 200.0f, 30.0f, false, 10.0f));
	assert(tbl.ActiveCount(10.0f) == 1);
	assert(tbl.IsSpotted(120, 77, 10.0f));
	// Wrong serial (recycled edict index!) MUST NOT match!
	assert(!tbl.IsSpotted(120, 78, 10.0f));

	// Still valid right before TTL (t=29.5), expired immediately after TTL (t=30.1).
	assert(tbl.IsSpotted(120, 77, 29.5f));
	assert(!tbl.IsSpotted(120, 77, 30.1f));
	tbl.PruneExpired(30.1f);
	assert(tbl.ActiveCount(30.1f) == 0);

	// Death clears the target immediately.
	assert(tbl.RecordSpot(121, 88, 3, 5, 10.0f, 20.0f, 0.0f, false, 40.0f));
	assert(tbl.IsSpotted(121, 88, 41.0f));
	tbl.SyncLiveState(121, 88, false, 3, 10.0f, 20.0f, 0.0f, 41.0f);
	assert(!tbl.IsSpotted(121, 88, 41.0f));
	assert(tbl.ActiveCount(41.0f) == 0);

	// Team change clears the target immediately.
	assert(tbl.RecordSpot(122, 99, 3, 5, 10.0f, 20.0f, 0.0f, false, 50.0f));
	tbl.SyncLiveState(122, 99, true, 2, 10.0f, 20.0f, 0.0f, 51.0f);
	assert(!tbl.IsSpotted(122, 99, 51.0f));

	// Map reset / curtime rewind clears everything cleanly.
	assert(tbl.RecordSpot(123, 101, 2, 7, 1.0f, 2.0f, 3.0f, true, 60.0f));
	tbl.PruneExpired(1.0f);
	assert(tbl.ActiveCount(1.0f) == 0);

	// Bounded capacity evicts oldest without overflowing.
	for (int i = 0; i < kMaxTeamSpots + 3; ++i)
		assert(tbl.RecordSpot(200 + i, 500 + i, 3, 1, 0.0f, 0.0f, 0.0f, false, 100.0f + float(i)));
	assert(tbl.ActiveCount(112.0f) == kMaxTeamSpots);
	assert(!tbl.IsSpotted(200, 500, 112.0f)); // evicted
	assert(tbl.IsSpotted(200 + kMaxTeamSpots + 2, 500 + kMaxTeamSpots + 2, 112.0f));
}

void TestGrenadierChoosesRpgWithAmmoAndClearLine()
{
	GrenadierDecisionInput in = BaseGrenadierInput();
	GrenadierDecisionResult res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::FireRpg);
	assert(std::strcmp(res.reason, "rpg-clear-line") == 0);

	// Grate or wall blocks projectile fire-line: NEVER fire RPG!
	in.rpgFireLineClear = false;
	in.mortarArcClear = false;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::AdvanceForRpg);

	// Even with no advance allowed, still NEVER fires RPG into grate/wall.
	in.canAdvanceForLine = false;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::None);
}

void TestGrenadierChoosesMortarWhenRpgEmptyOrBlockedWithSafeArc()
{
	// Case 1: RPG empty, Mortar ready & safe -> FireMortar ("mortar-rpg-empty")
	GrenadierDecisionInput in = BaseGrenadierInput();
	in.rpgAmmo = 0;
	in.rpgFireLineClear = true;
	in.mortarAmmo = 4;
	in.mortarUsable = true;
	in.mortarArcClear = true;
	in.nearestFriendlyToImpact = 500.0f;
	GrenadierDecisionResult res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::FireMortar);
	assert(std::strcmp(res.reason, "mortar-rpg-empty") == 0);

	// Case 2: Friendly too close to mortar impact (< 300 HU) -> refused for safety!
	in.nearestFriendlyToImpact = 220.0f;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::None);

	// Case 3: RPG blocked by wall/grate or beyond 2600 HU (e.g. 3100 HU), mortar arc safe -> FireMortar
	in = BaseGrenadierInput();
	in.vehicleDist = 3100.0f;
	in.rpgFireLineClear = false;
	in.mortarAmmo = 5;
	in.mortarUsable = true;
	in.mortarArcClear = true;
	in.nearestFriendlyToImpact = 600.0f;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::FireMortar);
	assert(std::strcmp(res.reason, "mortar-safe-arc") == 0);

	// Case 4: Beyond engage radius (> 3400 HU) -> None
	in.vehicleDist = 3600.0f;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::None);
}

void TestCloseInfantryThreatRetainsSelfDefensePriority()
{
	GrenadierDecisionInput in = BaseGrenadierInput();
	in.hasCloseInfantryThreat = true;
	in.closeThreatDist = 320.0f; // < 400 HU with clear LOS!
	GrenadierDecisionResult res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::SelfDefense);
	assert(std::strcmp(res.reason, "close-threat") == 0);

	// At 550 HU (>= 400 HU), spotted tank priority wins over normal infantry!
	in.closeThreatDist = 550.0f;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::FireRpg);

	// Critical survival cover also retains self-defense priority!
	in.hasCloseInfantryThreat = false;
	in.inCriticalSurvivalCover = true;
	res = DecideGrenadierSpottedVehicleAction(in);
	assert(res.action == SpottedAction::SelfDefense);
	assert(std::strcmp(res.reason, "survival-cover") == 0);

	// Enemy factor boost respects close threat protection too.
	assert(SpottedVehicleEnemyFactorBonus(true, true, false, 1000.0f) < -2000.0f);
	assert(SpottedVehicleEnemyFactorBonus(true, true, true, 350.0f) == 0.0f);
	assert(SpottedVehicleEnemyFactorBonus(false, true, false, 1000.0f) == 0.0f);
}

void TestHigherOwnerAndStrictHumanOrderRespected()
{
	GrenadierDecisionInput in = BaseGrenadierInput();
	in.higherOwnerBlocks = true;
	assert(DecideGrenadierSpottedVehicleAction(in).action == SpottedAction::None);

	in = BaseGrenadierInput();
	in.strictHumanOrderBlocks = true;
	assert(DecideGrenadierSpottedVehicleAction(in).action == SpottedAction::None);

	in = BaseGrenadierInput();
	in.isGrenadier = false;
	assert(DecideGrenadierSpottedVehicleAction(in).action == SpottedAction::None);
}
} // namespace

int main()
{
	TestTableRecordTtlExpiryDeathAndTeamChange();
	TestGrenadierChoosesRpgWithAmmoAndClearLine();
	TestGrenadierChoosesMortarWhenRpgEmptyOrBlockedWithSafeArc();
	TestCloseInfantryThreatRetainsSelfDefensePriority();
	TestHigherOwnerAndStrictHumanOrderRespected();
	std::printf("bot_empires_tank_spot_test: ALL PASS\n");
	return 0;
}
