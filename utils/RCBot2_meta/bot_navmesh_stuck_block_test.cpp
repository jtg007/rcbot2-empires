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
	{
		NoPathTrap trap;
		Expect(!trap.fail(0, 0, 100), "first failure: no trap");
		Expect(!trap.fail(5, 0, 105), "second failure: no trap");
		Expect(!trap.fail(0, 5, 110), "three failures in 10 s: too early");
		Expect(trap.fail(0, 0, 116), "failures at one spot for 16 s: check");
		Expect(!trap.fail(200, 0, 117), "moved away: starts over");
		Expect(!trap.fail(200, 0, 200), "long gap: starts over");
		trap.reset();
		Expect(!trap.fail(200, 0, 216), "after reset: starts over");
	}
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
	Expect(HullSharesBoxHeight(-212.0f, -160.0f, -2.0f), "NF Commander vehicle 64 above the ground blocks the head");
	Expect(HullSharesBoxHeight(-212.0f, -212.0f, -65.0f), "BE Commander vehicle down to the ground");
	Expect(!HullSharesBoxHeight(-212.0f, -130.0f, 0.0f), "box above the head: walk under it");
	Expect(!HullSharesBoxHeight(-212.0f, -400.0f, -220.0f), "box below the feet");
	Expect(IsVehicleEmbedded(true, true, true), "start solid in the vehicle at both heights on foot");
	Expect(!IsVehicleEmbedded(true, false, true), "only the feet: a lip, not embedded");
	Expect(!IsVehicleEmbedded(true, true, false), "seated in a vehicle: not embedded");
	Expect(DecideVehicleEmbedded(1, true, true) == VehicleEmbeddedAction::ESCAPE, "first embedded stuck: walk out");
	Expect(DecideVehicleEmbedded(2, true, true) == VehicleEmbeddedAction::ESCAPE, "second: walk out again");
	Expect(DecideVehicleEmbedded(2, false, true) == VehicleEmbeddedAction::NONE, "no way out yet: keep counting");
	Expect(DecideVehicleEmbedded(3, true, true) == VehicleEmbeddedAction::RESPAWN, "third at the same spot: respawn");
	Expect(DecideVehicleEmbedded(3, false, false) == VehicleEmbeddedAction::WAIT, "respawn on cooldown: wait");

	// Wave 2: 4-Stage Engineer Wall Handler.
	Expect(IsEngineerWallClass("emp_eng_walls") && IsEngineerWallClass("emp_eng_wall"), "wall class match");
	Expect(!IsEngineerWallClass("emp_building_refinery") && !IsEngineerWallClass(nullptr), "non-wall rejected");
	// Stage 1: height classification (<=18 step, 19..66 crouch-jump, >66 solid detour).
	Expect(ClassifyWallHeight(12.0f) == WallObstacleClass::NONE, "12 HU wall is normal step-up");
	Expect(ClassifyWallHeight(18.0f) == WallObstacleClass::NONE, "18 HU wall is normal step-up");
	Expect(ClassifyWallHeight(19.0f) == WallObstacleClass::CROUCH_JUMP, "19 HU unbuilt wall triggers crouch-jump");
	Expect(ClassifyWallHeight(36.0f) == WallObstacleClass::CROUCH_JUMP, "36 HU unbuilt wall triggers crouch-jump");
	Expect(ClassifyWallHeight(58.0f) == WallObstacleClass::CROUCH_JUMP, "58 HU freshly placed wall is crouch-jumpable");
	Expect(ClassifyWallHeight(69.0f) == WallObstacleClass::SOLID_DETOUR, "69 HU solid wall requires detour");
	Expect(ClassifyWallHeight(96.0f) == WallObstacleClass::SOLID_DETOUR, "96 HU finished wall requires detour");
	// Stage 2: detour all solid walls > 64 HU (finished or unfinished), exempt active builder.
	Expect(ShouldDetourEngineerWall(true, true, 72.0f, false, false), "infantry detours solid wall > 64 HU");
	Expect(!ShouldDetourEngineerWall(true, true, 72.0f, true, false), "active builder exempt from own wall detour");
	Expect(!ShouldDetourEngineerWall(true, true, 58.0f, false, false), "infantry crouch-jumps <= 64 HU instead of detouring");
	Expect(ShouldDetourEngineerWall(true, true, 40.0f, false, true), "vehicle detours solid wall > 18 HU");
	Expect(!ShouldDetourEngineerWall(false, true, 96.0f, false, false), "cvar off disables wall detour");
	Expect(!ShouldDetourEngineerWall(true, false, 96.0f, false, false), "non-solid wall not detoured");
	// Stage 3: walled-off enemy wall -> breach roles only; riflemen/scouts never shoot bullets at walls.
	Expect(ClassifyWallBreachRole(0, false) == WallBreachRole::NONE, "scout never shoots bullets at walls");
	Expect(ClassifyWallBreachRole(1, false) == WallBreachRole::NONE, "rifleman never shoots bullets at walls");
	Expect(ClassifyWallBreachRole(2, false) == WallBreachRole::GRENADIER_BLAST, "grenadier breaches with explosives");
	Expect(ClassifyWallBreachRole(3, false) == WallBreachRole::ENGINEER_BREACH, "engineer breaches with seismic/deconstruct");
	Expect(ClassifyWallBreachRole(1, true) == WallBreachRole::VEHICLE_BREACH, "vehicle breaches enemy wall");
	Expect(ShouldTriggerWallBreach(true, true, false, WallBreachRole::GRENADIER_BLAST), "walled-off grenadier breaches enemy wall");
	Expect(ShouldTriggerWallBreach(true, true, false, WallBreachRole::ENGINEER_BREACH), "walled-off engineer breaches enemy wall");
	Expect(!ShouldTriggerWallBreach(true, true, false, WallBreachRole::NONE), "rifleman never triggers bullet breach");
	Expect(!ShouldTriggerWallBreach(false, true, false, WallBreachRole::GRENADIER_BLAST), "friendly wall never breached");
	Expect(!ShouldTriggerWallBreach(true, true, true, WallBreachRole::GRENADIER_BLAST), "short detour avoids unnecessary breach");
	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d nav stuck block test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("nav stuck block tests passed\n");
	return 0;
}
