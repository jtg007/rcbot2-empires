#include "bot_navmesh_stuck_block.h"
#include "bot_empires_building_exit.h"

#include <cmath>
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

	// Etappe A2 (Teil-Commit 2): Friendly Barracks OBB Containment & Verified External Egress Anchor.
	{
		using namespace EmpiresBuildingExit;

		Expect(IsBarracksClassName("emp_building_barracks") &&
			IsBarracksClassName("emp_building_nf_barracks") &&
			IsBarracksClassName("emp_building_imp_barracks"),
			"EGRESS-CLS-1 all Empires barracks classnames recognized");
		Expect(!IsBarracksClassName("emp_building_barracks_physbox") &&
			!IsBarracksClassName("emp_building_vehiclefactory") &&
			!IsBarracksClassName(nullptr),
			"EGRESS-CLS-2 physboxes and other buildings rejected");

		// Exact Rainbowroad NF-Forward-Barracks #123 geometry:
		// pos=(3850, -1025, 256), obb=(-496 -357 -272)-(496 357 272) -> world [3354..4346] x [-1382..-668]
		BarracksObb rr;
		rr.originX = 3850.0f;
		rr.originY = -1025.0f;
		rr.originZ = 256.0f;
		rr.yawDeg = 0.0f;
		rr.minX = -496.0f;
		rr.minY = -357.0f;
		rr.minZ = -272.0f;
		rr.maxX = 496.0f;
		rr.maxY = 357.0f;
		rr.maxZ = 272.0f;
		rr.team = 2;
		rr.entIndex = 123;

		// Bot spawn inside OBB: (3950, -817, 272)
		Expect(IsInsideFriendlyBarracksObb(rr, 2, 3950.0f, -817.0f, 272.0f),
			"EGRESS-RR-1 friendly bot spawn (3950,-817,272) detected inside NF Barracks #123 OBB");
		Expect(!IsInsideFriendlyBarracksObb(rr, 3, 3950.0f, -817.0f, 272.0f),
			"EGRESS-ENEMY-1 enemy barracks NEVER triggers friendly egress exemption");
		Expect(!IsInsideFriendlyBarracksObb(rr, 2, 3950.0f, -817.0f, 476.0f),
			"EGRESS-ROOF-1 bot on barracks roof is NOT treated as inside spawn room");

		auto makeGroundedAnchor = [](float ax, float ay, float groundZ) -> BarracksEgressAnchorProbe {
			BarracksEgressAnchorProbe ap;
			ap.groundHit = true;
			ap.groundZ = groundZ;
			ap.normalZ = 1.0f;
			ap.standClear = true;
			ap.hasNavMesh = true;
			ap.navAnchor = { ax, ay, groundZ };
			ap.navCanReachGoal = true;
			return ap;
		};

		// 1. Exact Rainbowroad regression: open door side on +Y (y > -668) finds immediate external NavMesh anchor.
		{
			auto probeOpenNorth = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				return makeGroundedAnchor(ax, ay, 256.0f);
			};
			auto clearHull = [](float, float, float, float, float, float) { return true; };

			const BarracksEgressResult res = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeOpenNorth, clearHull);
			Expect(res.found && res.sideIndex == 2 && !res.isDogleg && res.waypointCount == 1,
				"EGRESS-RR-2 Rainbowroad spawn resolves direct +Y egress immediately");
			Expect(res.externalAnchor.y > -668.0f &&
				!IsPointInsideBarracksObb(rr, res.externalAnchor.x, res.externalAnchor.y, res.externalAnchor.z, 0.0f),
				"EGRESS-RR-3 resolved NavMesh anchor lies strictly outside OBB (y > -668)");
		}

		// 2. Negative probe — Wall/Rock blocks shortest OBB edge (+Y): MUST reject +Y and pick open +X door.
		{
			auto probeAllGround = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				return makeGroundedAnchor(ax, ay, 256.0f);
			};
			auto wallBlocksNorthSouth = [&](float /*x0*/, float y0, float, float /*x1*/, float y1, float) -> bool {
				// Solid north wall at y=-720 and south wall at y=-1320 block crossing +/-Y faces.
				if ((y0 < -720.0f && y1 > -720.0f) || (y0 > -1320.0f && y1 < -1320.0f))
					return false;
				return true;
			};

			const BarracksEgressResult res = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeAllGround, wallBlocksNorthSouth);
			Expect(res.found && res.sideIndex == 0 && res.externalAnchor.x > 4346.0f,
				"EGRESS-NEG-WALL shortest +Y edge blocked by wall is rejected -> selects open +X doorway");
		}

		// 3. Negative probe — Void/Abyss drop behind shortest OBB edge (+Y): MUST reject +Y despite clear hull air!
		{
			auto probeNorthVoid = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				if (ay > -668.0f)
				{
					BarracksEgressAnchorProbe voidProbe;
					voidProbe.groundHit = false; // Void / platform edge drop!
					return voidProbe;
				}
				return makeGroundedAnchor(ax, ay, 256.0f);
			};
			auto clearAirHull = [](float, float, float, float, float, float) { return true; };

			const BarracksEgressResult res = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeNorthVoid, clearAirHull);
			Expect(res.found && res.sideIndex == 0 && res.externalAnchor.x > 4346.0f,
				"EGRESS-NEG-VOID shortest +Y edge dropping into void is rejected -> selects grounded +X doorway");
		}

		// 4. Negative probe — Cliff drop (>128 HU) or water or navmesh-inside-OBB on +Y rejected.
		{
			auto probeNorthCliff = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				if (ay > -668.0f)
					return makeGroundedAnchor(ax, ay, 80.0f); // 192 HU cliff drop below floor 272
				return makeGroundedAnchor(ax, ay, 256.0f);
			};
			auto clearHull = [](float, float, float, float, float, float) { return true; };
			const BarracksEgressResult cliffRes = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeNorthCliff, clearHull);
			Expect(cliffRes.found && cliffRes.sideIndex == 0,
				"EGRESS-NEG-CLIFF >128 HU drop behind +Y rejected -> selects grounded +X doorway");

			auto probeNorthWater = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				BarracksEgressAnchorProbe ap = makeGroundedAnchor(ax, ay, 256.0f);
				if (ay > -668.0f)
					ap.inWater = true;
				return ap;
			};
			const BarracksEgressResult waterRes = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeNorthWater, clearHull);
			Expect(waterRes.found && waterRes.sideIndex == 0,
				"EGRESS-NEG-WATER water behind +Y rejected -> selects dry +X doorway");

			auto probeNavBackInside = [&](float ax, float ay, float /*refZ*/) -> BarracksEgressAnchorProbe {
				BarracksEgressAnchorProbe ap = makeGroundedAnchor(ax, ay, 256.0f);
				if (ay > -668.0f)
					ap.navAnchor = { 3950.0f, -700.0f, 256.0f }; // snapped back inside OBB [-1382..-668]
				return ap;
			};
			const BarracksEgressResult insideRes = SelectBestBarracksEgress(
				rr, 3950.0f, -817.0f, 272.0f, true, 4042.0f, -394.0f, probeNavBackInside, clearHull);
			Expect(insideRes.found && insideRes.sideIndex == 0,
				"EGRESS-NEG-INSIDE navmesh anchor snapped inside OBB rejected -> selects truly external +X anchor");
		}

		// 5. Real NF Barracks interior baffle geometry: bot at spawn2 (3970, -1125, 272) exits via dogleg around baffle.
		{
			auto segHitsRect2D = [](float x0, float y0, float x1, float y1,
				float minX, float minY, float maxX, float maxY) -> bool
			{
				const float lo[2] = { minX - 16.0f, minY - 16.0f };
				const float hi[2] = { maxX + 16.0f, maxY + 16.0f };
				const float p0[2] = { x0, y0 };
				const float dp[2] = { x1 - x0, y1 - y0 };
				float tMin = 0.0f, tMax = 1.0f;
				for (int a = 0; a < 2; ++a)
				{
					if (std::fabs(dp[a]) < 1e-5f)
					{
						if (p0[a] < lo[a] || p0[a] > hi[a])
							return false;
						continue;
					}
					float t0 = (lo[a] - p0[a]) / dp[a];
					float t1 = (hi[a] - p0[a]) / dp[a];
					if (t0 > t1) std::swap(t0, t1);
					tMin = (std::max)(tMin, t0);
					tMax = (std::min)(tMax, t1);
					if (tMin > tMax)
						return false;
				}
				return true;
			};
			auto traceNfInterior = [&](float x0, float y0, float, float x1, float y1, float) -> bool {
				const float lx0 = x0 - rr.originX, ly0 = y0 - rr.originY;
				const float lx1 = x1 - rr.originX, ly1 = y1 - rr.originY;
				// Solid N/S walls (y=+/-240..280), +/-X interior baffles (x=+/-232, y=[-93..+131]),
				// +/-X outer walls with doorway gap at y=[-61..+100].
				const float walls[][4] = {
					{ -352.0f,  255.0f,  352.0f,  291.0f }, // north wall
					{ -352.0f, -253.0f,  352.0f, -216.0f }, // south wall
					{  228.0f,  -93.0f,  236.0f,  131.0f }, // east baffle
					{ -236.0f,  -93.0f, -228.0f,  131.0f }, // west baffle
					{  320.0f, -236.0f,  336.0f,  -61.0f }, // east wall south of door
					{  320.0f,  100.0f,  336.0f,  275.0f }, // east wall north of door
					{ -336.0f, -236.0f, -320.0f,  -61.0f }, // west wall south of door
					{ -336.0f,  100.0f, -320.0f,  275.0f }  // west wall north of door
				};
				for (const auto& w : walls)
					if (segHitsRect2D(lx0, ly0, lx1, ly1, w[0], w[1], w[2], w[3]))
						return false;
				return true;
			};
			auto probeGround = [&](float ax, float ay, float) { return makeGroundedAnchor(ax, ay, 256.0f); };
			const BarracksEgressResult doglegRes = SelectBestBarracksEgress(
				rr, 3970.0f, -1125.0f, 272.0f, true, 4600.0f, -1000.0f, probeGround, traceNfInterior);
			Expect(doglegRes.found && doglegRes.isDogleg && doglegRes.sideIndex == 0 &&
				doglegRes.externalAnchor.x > 4346.0f,
				"EGRESS-NF-BAFFLE NF barracks spawn2 resolves dogleg around interior baffle to +X doorway");
		}

		// 6. Rotated barracks (yaw = 90 deg) and all-blocked negative probe.
		{
			BarracksObb rot = rr;
			rot.yawDeg = 90.0f; // local +X now points world +Y (y > -1025 + 496 = -529)
			Expect(IsInsideFriendlyBarracksObb(rot, 2, 3900.0f, -700.0f, 272.0f),
				"EGRESS-ROT-1 containment honors rotated barracks OBB");
			auto allBlockedHull = [](float, float, float, float, float, float) { return false; };
			auto probeGround = [&](float ax, float ay, float) { return makeGroundedAnchor(ax, ay, 256.0f); };
			const BarracksEgressResult noneRes = SelectBestBarracksEgress(
				rot, 3900.0f, -700.0f, 272.0f, true, 3900.0f, 0.0f, probeGround, allBlockedHull);
			Expect(!noneRes.found, "EGRESS-NONE-1 returns not-found when every egress is physically blocked");
		}
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d nav stuck block test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("nav stuck block tests passed\n");
	return 0;
}
