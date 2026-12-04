#include "bot_empires_team_economy.h"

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

	if (failures == 0)
		std::printf("team economy tests passed\n");
	return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
