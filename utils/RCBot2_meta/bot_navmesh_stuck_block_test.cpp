#include "bot_navmesh_stuck_block.h"

#include <cstdio>

using namespace RCBotNavStuckBlock;

namespace
{
int g_failures = 0;

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}
} // namespace

int main()
{
	Expect(StuckBlockSeconds(0.0f, 2, true) == 0.0f, "other exits open: permanent block stays");
	Expect(StuckBlockSeconds(0.0f, 0, true) == kLastExitBlockSeconds, "last exit of the bot's area: timed block");
	Expect(StuckBlockSeconds(0.0f, 0, false) == 0.0f, "cvar off: legacy permanent block");
	Expect(StuckBlockSeconds(60.0f, 0, true) == 60.0f, "already timed: unchanged");
	Expect(StuckBlockSeconds(15.0f, 3, true) == 15.0f, "timed with other exits: unchanged");
	Expect(DecideLastExit(1, true, true) == LastExitAction::ESCAPE, "first trap with a way out: walk out");
	Expect(DecideLastExit(2, true, true) == LastExitAction::ESCAPE, "second trap with a way out: walk out again");
	Expect(DecideLastExit(3, true, true) == LastExitAction::RESPAWN, "third trap at the same spot: respawn");
	Expect(DecideLastExit(1, false, true) == LastExitAction::RESPAWN, "no way out: respawn");
	Expect(DecideLastExit(1, false, false) == LastExitAction::WAIT, "no way out, respawn on cooldown: wait");
	// Vehicle embedded (palmbay 145417: engineer inside its own CV hull).
	Expect(IsEmbeddingVehicleClass("emp_nf_commander") && IsEmbeddingVehicleClass("emp_imp_commander") &&
		IsEmbeddingVehicleClass("emp_vehicle"), "CVs and vehicles embed");
	Expect(!IsEmbeddingVehicleClass("emp_building_nf_barracks") && !IsEmbeddingVehicleClass("worldspawn") &&
		!IsEmbeddingVehicleClass(nullptr), "buildings and world do not");
	Expect(IsVehicleEmbedded(true, true, true), "start solid in the vehicle at both heights on foot");
	Expect(!IsVehicleEmbedded(true, false, true), "only the feet: a lip, not embedded");
	Expect(!IsVehicleEmbedded(true, true, false), "seated in a vehicle: not embedded");
	Expect(DecideVehicleEmbedded(1, true, true) == VehicleEmbeddedAction::ESCAPE, "first embedded stuck: walk out");
	Expect(DecideVehicleEmbedded(2, true, true) == VehicleEmbeddedAction::ESCAPE, "second: walk out again");
	Expect(DecideVehicleEmbedded(2, false, true) == VehicleEmbeddedAction::NONE, "no way out yet: keep counting");
	Expect(DecideVehicleEmbedded(3, true, true) == VehicleEmbeddedAction::RESPAWN, "third at the same spot: respawn");
	Expect(DecideVehicleEmbedded(3, false, false) == VehicleEmbeddedAction::WAIT, "respawn on cooldown: wait");
	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d nav stuck block test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("nav stuck block tests passed\n");
	return 0;
}
