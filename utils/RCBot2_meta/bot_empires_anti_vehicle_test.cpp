#include "bot_empires_anti_vehicle.h"

#include <cstdio>

using namespace EmpiresAntiVehicle;

namespace
{
int g_failures = 0;
void Check(const bool ok, const char* name)
{
	if (!ok)
	{
		std::printf("FAIL %s\n", name);
		++g_failures;
	}
}
Input Tank(const float dist, const bool sees, const bool aimed)
{
	Input in;
	in.manned = true;
	in.dist = dist;
	in.seesBot = sees;
	in.gunOnBot = aimed;
	return in;
}
} // namespace

int main()
{
	Check(Decide(Tank(600, true, false)) == Action::Cover, "close and seen: cover");
	Check(Decide(Tank(1500, true, true)) == Action::Cover, "gun on the bot: cover");
	Check(Decide(Tank(1500, true, false)) == Action::None, "far and not aimed: go on");
	Check(Decide(Tank(2000, true, true)) == Action::None, "too far");
	Check(Decide(Tank(600, false, true)) == Action::None, "no line: hidden already");
	Input in = Tank(600, true, true);
	in.manned = false;
	Check(Decide(in) == Action::None, "empty vehicle");
	in = Tank(600, true, true);
	in.canFight = true;
	Check(Decide(in) == Action::None, "rockets: fight");

	in = Tank(800, true, true);
	in.engineer = true;
	Check(Decide(in) == Action::Cover, "engineer without wall or turret: cover");
	in.wallAllowed = true;
	Check(Decide(in) == Action::Wall, "wall");
	in.gunOnBot = false;
	Check(Decide(in) == Action::Cover, "passing by: cover only");
	in.closing = 200.0f;
	Check(Decide(in) == Action::Wall, "drives at him: wall");
	in.dist = 200.0f;
	Check(Decide(in) == Action::Cover, "too close for a wall");
	in.dist = 800.0f;
	in.turretAllowed = true;
	Check(Decide(in) == Action::Wall, "no turret in its sight this close");
	in.seesBot = false;
	Check(Decide(in) == Action::Turret, "turret out of its sight");
	in.seesBot = true;
	in.dist = 2000.0f;
	Check(Decide(in) == Action::Turret, "turret in the open from far");
	in.dist = 3000.0f;
	Check(Decide(in) == Action::None, "turret range");

	CoverBudget budget;
	int taken = 0;
	for (int i = 0; i < 4; ++i)
		taken += budget.Take(100.0f + 10.0f * i) ? 1 : 0;
	Check(taken == 4 && !budget.Take(140.0f), "four covers in a row");
	Check(!budget.Take(160.0f) && budget.Take(171.0f), "pause, then again");
	Check(budget.Take(5.0f) && budget.count == 1, "new map");
	budget = CoverBudget();
	taken = 0;
	for (int i = 0; i < 8; ++i)
		taken += budget.Take(100.0f + 50.0f * i) ? 1 : 0;
	Check(taken == 8, "covers far apart are not limited");

	Check(MortarSoldierAllowed(1000.0f, 3, 1000.0f), "mortar");
	Check(!MortarSoldierAllowed(300.0f, 3, 1000.0f) && !MortarSoldierAllowed(3000.0f, 3, 1000.0f), "mortar range");
	Check(!MortarSoldierAllowed(1000.0f, 2, 1000.0f), "rockets kept for vehicles");
	Check(!MortarSoldierAllowed(1000.0f, 3, 250.0f), "teammate at the impact");

	Check(WantedGrenadiers(10, 0) == 1 && WantedGrenadiers(10, 1) == 3 && WantedGrenadiers(9, 1) == 2, "grenadiers");
	Check(WantedGrenadiers(4, 2) == 2 && WantedGrenadiers(12, 3) == 4 && WantedGrenadiers(16, 4) == 5, "grenadiers against many");

	if (g_failures == 0)
		std::printf("bot_empires_anti_vehicle_test: PASS\n");
	return g_failures == 0 ? 0 : 1;
}
