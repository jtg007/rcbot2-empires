#include "bot_navmesh_stuck_block.h"
#include "bot_empires_building_exit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <vector>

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
	// Steep-curb box block guards (emp_crossroads 20261209-145403: #2/#10 count=1 last-exit-respawn).
	Expect(!ShouldSkipBoxEdgeForEscapePoint(false, 0.0f, 0.0f, 10.0f, 0.0f, -50.0f, 0.0f),
		"escape outside box uses segment test");
	Expect(ShouldSkipBoxEdgeForEscapePoint(true, 0.0f, 0.0f, 0.2f, 0.0f, 50.0f, 0.0f),
		"escape coincident with box center skips blocking exits");
	Expect(ShouldSkipBoxEdgeForEscapePoint(true, 0.0f, 0.0f, 10.0f, 0.0f, -50.0f, 0.0f),
		"escape inside box skips portal leading away from box center");
	Expect(!ShouldSkipBoxEdgeForEscapePoint(true, 0.0f, 0.0f, 10.0f, 0.0f, 50.0f, 0.0f),
		"escape inside box still allows blocking portal leading toward box center");
	Expect(ShouldKeepLastExitOnPermanentInfantryBoxBlock(true, 0.0f, true, 0),
		"permanent infantry box block preserves last open exit");
	Expect(!ShouldKeepLastExitOnPermanentInfantryBoxBlock(true, 0.0f, true, 1),
		"permanent infantry box block allowed when another exit stays open");
	Expect(!ShouldKeepLastExitOnPermanentInfantryBoxBlock(true, 0.0f, false, 0),
		"cvar off allows permanent infantry box block");
	Expect(!ShouldKeepLastExitOnPermanentInfantryBoxBlock(false, 0.0f, true, 0),
		"non-infantry-only door/gate box block unchanged");
	Expect(!ShouldKeepLastExitOnPermanentInfantryBoxBlock(true, 60.0f, true, 0),
		"timed box block unchanged");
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

		// 7. P0-a regression: Real BE imp_barracks on emp_coast (20261208-141000 #29, yaw=255 deg,
		//    center door pillar at y=[-10..+10], +/-X baffles, bunk beds y=+/-110..200, divider x=+69).
		{
			BarracksObb be;
			be.originX = 8632.0f;
			be.originY = -3824.81f;
			be.originZ = 128.0f;
			be.yawDeg = 255.0f;
			be.minX = -560.0f; be.maxX = 560.0f;
			be.minY = -378.0f; be.maxY = 378.0f;
			be.minZ = -128.0f; be.maxZ = 272.0f;
			be.team = 3;
			be.entIndex = 234;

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

			auto traceBeInterior = [&](float x0, float y0, float z0, float x1, float y1, float z1) -> bool
			{
				float lx0, ly0, lz0, lx1, ly1, lz1;
				WorldToBarracksLocal(be, x0, y0, z0, lx0, ly0, lz0);
				WorldToBarracksLocal(be, x1, y1, z1, lx1, ly1, lz1);
				// Exact interior hulls from models_legacy_dir.vpk imp_barracks.phy:
				const float walls[][4] = {
					{ -354.0f, -210.0f,  354.0f, -191.6f }, // south wall
					{ -354.0f,  191.6f,  354.0f,  210.0f }, // north wall
					{ -360.0f, -210.0f, -354.0f,  -85.0f }, // -X door wall south
					{ -360.0f,  -10.0f, -354.0f,   10.0f }, // -X center door pillar!
					{ -360.0f,   85.0f, -354.0f,  210.0f }, // -X door wall north
					{  354.0f, -210.0f,  360.1f,  -85.0f }, // +X door wall south
					{  354.0f,  -10.0f,  360.1f,   10.0f }, // +X center door pillar!
					{  331.1f,   85.0f,  360.1f,  210.0f }, // +X door wall north
					{ -212.6f,  -88.0f, -208.6f,   88.0f }, // -X baffle (#29 stuck wall)
					{  180.4f,  -84.0f,  184.4f,   44.0f }, // +X baffle
					{ -115.0f, -200.0f,   65.0f, -110.2f }, // south bunk beds
					{ -115.0f,  110.2f,   87.0f,  200.0f }, // north bunk beds
					{   66.0f, -191.6f,   72.0f,  -60.0f }, // south divider
					{   66.0f,   60.0f,   72.0f,  191.6f }, // north divider
					{  135.0f,  -90.0f,  354.0f,  -67.0f }, // +X alcove wall
					{  279.0f,   87.0f,  354.0f,   90.0f }  // +X north lip
				};
				for (const auto& w : walls)
					if (segHitsRect2D(lx0, ly0, lx1, ly1, w[0], w[1], w[2], w[3]))
						return false;
				return true;
			};

			int anchorProbeCalls = 0;
			auto probeBeGround = [&](float ax, float ay, float) -> BarracksEgressAnchorProbe {
				++anchorProbeCalls;
				return makeGroundedAnchor(ax, ay, 128.0f);
			};

			// #29 exact world coordinates on emp_coast: (8686, -3644, 156) heading to BE CV (9099, -3955, 128)
			Expect(IsInsideFriendlyBarracksObb(be, 3, 8686.0f, -3644.0f, 156.0f),
				"P0A-BE-1 #29 at (8686, -3644, 156) is inside rotated BE barracks #234");
			const BarracksEgressResult res29 = SelectBestBarracksEgress(
				be, 8686.0f, -3644.0f, 156.0f, true, 9099.0f, -3955.0f, probeBeGround, traceBeInterior);
			Expect(res29.found && res29.isDogleg &&
				!IsPointInsideBarracksObb(be, res29.externalAnchor.x, res29.externalAnchor.y, res29.externalAnchor.z, 0.0f),
				"P0A-BE-2 #29 behind BE -X baffle exits cleanly around baffle through +/-48 double doorway");
			Expect(anchorProbeCalls <= 16,
				"P0A-BE-3 anchor probe cache deduplicates shared doorway anchors");

			// Center-aisle spawn between BE bunk beds (local 0, 0) also resolves a clean egress
			float cx = 0.0f, cy = 0.0f, cz = 0.0f;
			BarracksLocalToWorld(be, 0.0f, 0.0f, 28.0f, cx, cy, cz);
			const BarracksEgressResult resCenter = SelectBestBarracksEgress(
				be, cx, cy, cz, true, 9099.0f, -3955.0f, probeBeGround, traceBeInterior);
			Expect(resCenter.found && resCenter.isDogleg,
				"P0A-BE-4 center-room spawn between BE bunk beds exits via aisle + baffle dogleg");

			// Foyer-offset position (local -300, -100) exits via 2-leg foyer alignment
			float fx = 0.0f, fy = 0.0f, fz = 0.0f;
			BarracksLocalToWorld(be, -300.0f, -100.0f, 28.0f, fx, fy, fz);
			const BarracksEgressResult resFoyer = SelectBestBarracksEgress(
				be, fx, fy, fz, true, 9099.0f, -3955.0f, probeBeGround, traceBeInterior);
			Expect(resFoyer.found && resFoyer.waypointCount == 2,
				"P0A-BE-5 BE foyer-offset bot aligns with double doorway in 2 legs");

			// BE CV at (9099, -3955) is 107 HU outside BE barracks #234 rotated OBB (must NOT be goal_at_building=1)
			Expect(!IsGoalAtRotatedBuildingObb(9099.0f, -3955.0f,
				be.originX, be.originY, be.yawDeg, be.minX, be.maxX, be.minY, be.maxY),
				"P0A-OBB-1 BE CV outside rotated BE barracks is NOT misclassified as goal_at_building");
			Expect(IsGoalAtRotatedBuildingObb(8632.0f, -3825.0f,
				be.originX, be.originY, be.yawDeg, be.minX, be.maxX, be.minY, be.maxY),
				"P0A-OBB-2 goal inside BE barracks IS classified as goal_at_building");
		}
	}

	// P0-a regression: detour wall-crossing check applies to ALL solid buildings (not just emp_eng_walls),
	// and vertical buried-waypoint stuck detection ignores func_vehicleclip & handles startsolid floor drops.
	{
		Expect(ShouldCheckDetourStartWallCrossing("emp_building_imp_barracks") &&
			ShouldCheckDetourStartWallCrossing("emp_building_nf_barracks") &&
			ShouldCheckDetourStartWallCrossing("emp_eng_walls") &&
			!ShouldCheckDetourStartWallCrossing(nullptr) &&
			!ShouldCheckDetourStartWallCrossing(""),
			"P0A-DETOUR-1 start-overlap wall crossing checked for all solid buildings, not only emp_eng_walls");

		Expect(IsNonPlayerSolidStuckClass("func_vehicleclip", true) &&
			IsNonPlayerSolidStuckClass("emp_eng_restrict", true) &&
			IsNonPlayerSolidStuckClass("emp_comm_restrict", true) &&
			IsNonPlayerSolidStuckClass("emp_building_vehicle_physbox", true) &&
			IsNonPlayerSolidStuckClass("emp_resource_point", true) &&
			IsNonPlayerSolidStuckClass("player", true) &&
			IsNonPlayerSolidStuckClass("emp_eng_map_brush", false) &&
			!IsNonPlayerSolidStuckClass("emp_eng_map_brush", true) &&
			!IsNonPlayerSolidStuckClass("worldspawn", true) &&
			!IsNonPlayerSolidStuckClass("emp_building_imp_barracks", true),
			"P0A-FLOOR-1 unified non-player-solid filter skips func_vehicleclip & triggers, keeps world/buildings");

		// emp_mvalley #6 regression: drop=50 HU (> 48 HU), dist2d=5.1 HU, hit world ground (and even startsolid)
		Expect(ClassifyBuriedFloorStuck(50.0f, 5.1f, 48.0f, false, 0.0f, "worldspawn") ==
			BuriedFloorOutcome::WORLD_FLOOR_BLOCKED,
			"P0A-FLOOR-2 buried waypoint 50 HU under solid world floor triggers WORLD_FLOOR_BLOCKED");
		Expect(ClassifyBuriedFloorStuck(50.0f, 5.1f, 48.0f, true, 0.0f, "worldspawn") ==
			BuriedFloorOutcome::WORLD_FLOOR_BLOCKED,
			"P0A-FLOOR-3 buried waypoint with start_solid after filtering non-player-solid triggers WORLD_FLOOR_BLOCKED");
		Expect(ClassifyBuriedFloorStuck(50.0f, 5.1f, 48.0f, false, 0.2f, "emp_building_imp_barracks") ==
			BuriedFloorOutcome::BUILDING_BLOCKED,
			"P0A-FLOOR-4 waypoint buried under building roof triggers BUILDING_BLOCKED");
		Expect(ClassifyBuriedFloorStuck(50.0f, 5.1f, 48.0f, false, 0.2f, "emp_eng_walls") ==
			BuriedFloorOutcome::NONE,
			"P0A-FLOOR-5 engineer wall beneath feet does not permanently block world drop links");
		Expect(ClassifyBuriedFloorStuck(30.0f, 5.1f, 48.0f, false, 0.0f, "worldspawn") ==
			BuriedFloorOutcome::NONE &&
			ClassifyBuriedFloorStuck(50.0f, 5.1f, 48.0f, false, 1.0f, "-") ==
			BuriedFloorOutcome::NONE,
			"P0A-FLOOR-6 reachable drop (<= 48 HU or unobstructed trace) is not blocked");
	}

	// Etappe C2 (Teil-Commit 1): Proof-based infantry edge blocking, Pass-2 fallback & mesh revision sync.
	{
		struct TestEdge
		{
			unsigned to;
			float cost;
		};
		struct TestGraph
		{
			std::map<unsigned, std::vector<TestEdge>> adj;
			std::set<std::pair<unsigned, unsigned>> hardBlocked;

			void addEdge(unsigned u, unsigned v, float cost = 100.0f)
			{
				adj[u].push_back({v, cost});
			}

			void addBiEdge(unsigned u, unsigned v, float cost = 100.0f)
			{
				addEdge(u, v, cost);
				addEdge(v, u, cost);
			}
		};

		struct TwoPassResult
		{
			bool found = false;
			bool usedFallback = false;
			float totalCost = 0.0f;
			std::vector<unsigned> path;
		};

		auto runSinglePass = [](const TestGraph& g, const ObservedInfantryEdgeRegistry& reg,
			unsigned start, unsigned goal, float now, ObservedEdgePolicy policy,
			bool& outHitObserved, float& outCost, std::vector<unsigned>& outPath) -> bool
		{
			outHitObserved = false;
			outPath.clear();
			std::map<unsigned, float> dist;
			std::map<unsigned, unsigned> parent;
			using Entry = std::pair<float, unsigned>;
			std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> pq;
			dist[start] = 0.0f;
			pq.push({0.0f, start});

			while (!pq.empty())
			{
				const auto top = pq.top();
				pq.pop();
				const float d = top.first;
				const unsigned u = top.second;
				if (d > dist[u] + 1e-3f)
					continue;
				if (u == goal)
				{
					outCost = d;
					for (unsigned cur = goal;; cur = parent[cur])
					{
						outPath.push_back(cur);
						if (cur == start)
							break;
					}
					std::reverse(outPath.begin(), outPath.end());
					return true;
				}
				const auto it = g.adj.find(u);
				if (it == g.adj.end())
					continue;
				for (const TestEdge& e : it->second)
				{
					if (g.hardBlocked.count({u, e.to}) != 0)
						continue;
					bool hitObs = false;
					const float obsCost = reg.EdgeCost(u, e.to, now, policy, &hitObs);
					if (hitObs)
						outHitObserved = true;
					if (obsCost < 0.0f)
						continue;
					const float nd = d + e.cost + obsCost;
					const auto dit = dist.find(e.to);
					if (dit == dist.end() || nd < dit->second)
					{
						dist[e.to] = nd;
						parent[e.to] = u;
						pq.push({nd, e.to});
					}
				}
			}
			return false;
		};

		auto runTwoPass = [&](const TestGraph& g, const ObservedInfantryEdgeRegistry& reg,
			unsigned start, unsigned goal, float now) -> TwoPassResult
		{
			TwoPassResult res;
			bool hitObserved = false;
			res.found = runSinglePass(g, reg, start, goal, now, ObservedEdgePolicy::STRICT_BLOCK,
				hitObserved, res.totalCost, res.path);
			if (ShouldRunObservedInfantryFallbackPass(res.found, hitObserved))
			{
				bool fallbackHit = false;
				res.found = runSinglePass(g, reg, start, goal, now, ObservedEdgePolicy::EMERGENCY_PENALTY,
					fallbackHit, res.totalCost, res.path);
				res.usedFallback = res.found;
			}
			return res;
		};

		auto makeOpenNeighborEnum = [](const TestGraph& g, const ObservedInfantryEdgeRegistry& reg, float now)
		{
			return [&](unsigned areaId, auto&& visit)
			{
				const auto it = g.adj.find(areaId);
				if (it == g.adj.end())
					return;
				for (const TestEdge& e : it->second)
				{
					if (g.hardBlocked.count({areaId, e.to}) != 0)
						continue;
					if (reg.IsActive(areaId, e.to, now))
						continue;
					if (!visit(e.to))
						return;
				}
			};
		};

		// 1. Sole exit out of a multi-area room/alley -> MUST NOT be blocked.
		{
			TestGraph room;
			room.addBiEdge(1, 10, 80.0f);
			room.addBiEdge(10, 11, 80.0f);
			room.addBiEdge(1, 2, 100.0f); // sole doorway out of the room
			room.addBiEdge(2, 3, 100.0f);

			ObservedInfantryEdgeRegistry reg;
			reg.SyncToMeshRevision(1);
			bool newlyBlocked = false;
			const DetourProofResult proof = reg.TryBlockWithDetourProof(
				1, 2, 0.0f, 10.0f, makeOpenNeighborEnum(room, reg, 10.0f), &newlyBlocked);
			Expect(!proof.hasDetour && !newlyBlocked && reg.Empty() && !reg.IsActive(1, 2, 10.0f),
				"C2-DETOUR-1 sole room exit is NEVER blocked even when room has interior areas");
			const TwoPassResult route = runTwoPass(room, reg, 1, 3, 10.0f);
			Expect(route.found && !route.usedFallback && route.path.size() == 3 &&
				route.path[0] == 1 && route.path[1] == 2 && route.path[2] == 3,
				"C2-DETOUR-2 bot keeps normal Pass-1 route out of single-exit room");
		}

		// 2. Local parallel detour exists -> edge IS blocked & Pass 1 chooses detour;
		//    second parallel exit cannot also be blocked; when detour later closes -> Pass 2 fallback succeeds!
		{
			TestGraph alley;
			alley.addBiEdge(1, 2, 100.0f); // direct narrow link where bot got stuck
			alley.addBiEdge(1, 3, 120.0f); // parallel detour leg 1
			alley.addBiEdge(3, 2, 120.0f); // parallel detour leg 2
			alley.addBiEdge(2, 4, 100.0f); // onward to objective

			ObservedInfantryEdgeRegistry reg;
			reg.SyncToMeshRevision(5);
			bool newlyBlocked = false;
			const DetourProofResult proof = reg.TryBlockWithDetourProof(
				1, 2, 0.0f, 20.0f, makeOpenNeighborEnum(alley, reg, 20.0f), &newlyBlocked);
			Expect(proof.hasDetour && newlyBlocked && reg.IsActive(1, 2, 20.0f) &&
				proof.nodesExpanded <= kInfantryDetourMaxNodes &&
				proof.edgesExamined <= kInfantryDetourMaxEdges,
				"C2-DETOUR-3 edge with local parallel detour IS marked observed-blocked within budget");

			// Pass 1 picks the local parallel detour 1 -> 3 -> 2 -> 4.
			const TwoPassResult detourRoute = runTwoPass(alley, reg, 1, 4, 20.0f);
			Expect(detourRoute.found && !detourRoute.usedFallback &&
				detourRoute.path.size() == 4 &&
				detourRoute.path[0] == 1 && detourRoute.path[1] == 3 &&
				detourRoute.path[2] == 2 && detourRoute.path[3] == 4,
				"C2-DETOUR-4 Pass 1 routes around observed-blocked edge via proven parallel detour");

			// Trying to also block the remaining parallel exit (1 -> 3) must fail (no remaining detour).
			bool secondBlocked = false;
			const DetourProofResult secondProof = reg.TryBlockWithDetourProof(
				1, 3, 0.0f, 21.0f, makeOpenNeighborEnum(alley, reg, 21.0f), &secondBlocked);
			Expect(!secondProof.hasDetour && !secondBlocked && !reg.IsActive(1, 3, 21.0f),
				"C2-DETOUR-5 cannot also block the last remaining detour exit");

			// Later a closed door or newly built barracks hard-blocks 3 -> 2.
			alley.hardBlocked.insert({3, 2});
			const TwoPassResult fallbackRoute = runTwoPass(alley, reg, 1, 4, 25.0f);
			Expect(fallbackRoute.found && fallbackRoute.usedFallback &&
				fallbackRoute.path.size() == 3 &&
				fallbackRoute.path[0] == 1 && fallbackRoute.path[1] == 2 && fallbackRoute.path[2] == 4 &&
				fallbackRoute.totalCost >= kObservedInfantryFallbackPenalty + 200.0f - 1.0f,
				"C2-FALLBACK-1 when earlier detour closes, Pass 2 reuses observed edge with steep penalty instead of NO_PATH");

			// Hard physical blocks (e.g. buried floor drop) stay strictly forbidden even in Pass 2!
			alley.hardBlocked.insert({1, 2});
			const TwoPassResult hardFail = runTwoPass(alley, reg, 1, 4, 26.0f);
			Expect(!hardFail.found && !hardFail.usedFallback,
				"C2-FALLBACK-2 hard physical block stays strictly forbidden even in Pass 2");
			alley.hardBlocked.erase({1, 2});

			// Mesh revision change (nav_load / nav_edit) clears all observed blocks cleanly.
			Expect(!reg.SyncToMeshRevision(5) && reg.Size() == 1,
				"C2-REV-1 identical mesh revision preserves observed edge blocks");
			Expect(reg.SyncToMeshRevision(6) && reg.Empty() && !reg.IsActive(1, 2, 26.0f),
				"C2-REV-2 incremented mesh revision clears stale observed edge blocks");
		}

		// 3. Budget cap & timed expiration & level reset.
		{
			// Build a 40-hop detour chain (> kInfantryDetourMaxNodes = 32): must stop within budget & refuse block.
			TestGraph longDetour;
			longDetour.addEdge(1, 2, 100.0f);
			unsigned prev = 1;
			for (unsigned n = 100; n < 140; ++n)
			{
				longDetour.addEdge(prev, n, 100.0f);
				prev = n;
			}
			longDetour.addEdge(prev, 2, 100.0f);

			ObservedInfantryEdgeRegistry reg;
			bool blocked = false;
			const DetourProofResult capped = reg.TryBlockWithDetourProof(
				1, 2, 0.0f, 5.0f, makeOpenNeighborEnum(longDetour, reg, 5.0f), &blocked);
			Expect(!capped.hasDetour && !blocked &&
				capped.nodesExpanded <= kInfantryDetourMaxNodes &&
				capped.edgesExamined <= kInfantryDetourMaxEdges,
				"C2-BUDGET-1 detour beyond 32-node budget is rejected without exceeding search caps");

			// Timed observed block expires and LevelInit reset clears state.
			TestGraph small;
			small.addEdge(1, 2, 100.0f);
			small.addEdge(1, 3, 100.0f);
			small.addEdge(3, 2, 100.0f);
			reg.SyncToMeshRevision(9);
			const DetourProofResult timedProof = reg.TryBlockWithDetourProof(
				1, 2, 60.0f, 100.0f, makeOpenNeighborEnum(small, reg, 100.0f), &blocked);
			Expect(timedProof.hasDetour && blocked &&
				reg.IsActive(1, 2, 130.0f) && !reg.IsActive(1, 2, 161.0f),
				"C2-TIMED-1 timed observed edge block expires cleanly after duration");
			reg.ResetForLevel(0);
			Expect(reg.Empty() && reg.syncedMeshRevision == 0,
				"C2-RESET-1 ResetForLevel clears observed blocks and resets revision");
		}
	}

	// TODO 54: Ramp walkable slope & steep-block / ally-jostle safety.
	{
		Expect(IsWalkableRampSurface(0.70f) && IsWalkableRampSurface(0.88f) && !IsWalkableRampSurface(0.65f) &&
			!IsWalkableRampSurface(0.0f),
			"TODO54-1 walkable ramp surface matches Source sv_walkable_normal >= 0.70");
		Expect(IsWalkableRampIncline(100.0f, 128.0f, 64.0f) && IsWalkableRampIncline(140.0f, 112.0f, 64.0f),
			"TODO54-2 ascending and descending ramp segments detected as walkable ramp incline");
		Expect(!IsWalkableRampIncline(100.0f, 102.0f, 64.0f) && !IsWalkableRampIncline(100.0f, 220.0f, 32.0f),
			"TODO54-3 flat ground and vertical walls/ladders are NOT classified as ramp incline");
		Expect(ShouldSuppressSteepBlockForRampOrAlly(true, false, 5),
			"TODO54-4 nearby ally jostling (<72 HU) suppresses permanent steep-block");
		Expect(ShouldSuppressSteepBlockForRampOrAlly(false, true, 1) &&
			!ShouldSuppressSteepBlockForRampOrAlly(false, true, 2),
			"TODO54-5 ramp incline suppresses first steep-curb hit for centerline nudge, allows timed block on repeat");
		Expect(!ShouldSuppressSteepBlockForRampOrAlly(false, false, 1),
			"TODO54-6 solo flat-ground steep curb keeps immediate block");
		Expect(SteepBlockDurationSeconds(true) == kRampSteepBlockSeconds &&
			SteepBlockDurationSeconds(false) == 0.0f,
			"TODO54-7 ramp steep-block uses bounded 30 s TTL while flat impassable curb stays permanent");
	}

	// Palmbay blocker 2B: timed box blocks honor keepLastExit and emp_eng_walls skips BehindBox.
	{
		Expect(ShouldKeepLastExitOnBoxBlock(true, 0),
			"PB-2B-1 timed box block preserves last open exit of an area when keepLastExit is on");
		Expect(!ShouldKeepLastExitOnBoxBlock(true, 1) && !ShouldKeepLastExitOnBoxBlock(false, 0),
			"PB-2B-2 box block still blocks links when alternative exits remain or guard is off");
		Expect(!ShouldUseBehindBoxBlockForObstacle("emp_eng_walls") &&
			!ShouldUseBehindBoxBlockForObstacle("emp_eng_wall"),
			"PB-2B-3 engineer walls skip BlockEdgesBehindBox to prevent refinery wall U-shape traps");
		Expect(ShouldUseBehindBoxBlockForObstacle("func_door") &&
			ShouldUseBehindBoxBlockForObstacle("prop_door_rotating") &&
			ShouldUseBehindBoxBlockForObstacle("emp_vehicle"),
			"PB-2B-4 real doors/gates and vehicles preserve BlockEdgesBehindBox behavior");
		Expect(!ShouldUseBehindBoxBlockForObstacle("prop_physics_override") &&
			!ShouldUseBehindBoxBlockForObstacle("prop_dynamic"),
			"PB-2B-5 physics/dynamic furniture props skip BlockEdgesBehindBox so room chairs/benches do not seal doorways");
		Expect(ShouldSkipPropBoxBlockOnLedgeClimb("prop_physics_override", 50.0f, 22.0f) &&
			!ShouldSkipPropBoxBlockOnLedgeClimb("prop_physics_override", 0.0f, 22.0f) &&
			!ShouldSkipPropBoxBlockOnLedgeClimb("prop_physics_override", 50.0f, 95.0f),
			"PB-2B-6 low stepping props on crouch-jump climbs are not 60s box-blocked, flat/tall props unchanged");
	}

	if (g_failures != 0)
	{
		std::fprintf(stderr, "%d nav stuck block test(s) failed\n", g_failures);
		return 1;
	}
	std::printf("nav stuck block tests passed\n");
	return 0;
}
