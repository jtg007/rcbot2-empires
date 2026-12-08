#include "bot_empires_map_brush.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
int g_failures = 0;

void Expect(const bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

using namespace EmpiresMapBrush;

MapBrushDescriptor MakeBrush(
	const int ent,
	const int team,
	const int hp,
	const int maxHp,
	const bool fullyBuilt,
	const bool unbuiltBlocksNav,
	const bool nearCap,
	const bool nearGate,
	const char* name,
	const float mnX, const float mnY, const float mnZ,
	const float mxX, const float mxY, const float mxZ)
{
	MapBrushDescriptor d;
	d.entIndex = ent;
	d.team = team;
	d.health = hp;
	d.maxHealth = maxHp;
	d.isMapBrush = true;
	d.fullyBuilt = fullyBuilt;
	d.solid = true;
	d.notSolid = false;
	d.noDraw = false;
	d.unbuiltBlocksNav = unbuiltBlocksNav;
	d.nearCapturePoint = nearCap;
	d.nearBaseGate = nearGate;
	d.targetName = name;
	d.minsX = mnX; d.minsY = mnY; d.minsZ = mnZ;
	d.maxsX = mxX; d.maxsY = mxY; d.maxsZ = mxZ;
	return d;
}

void TestGeometryAndBuildability()
{
	// emp_slaughtered Bridge: 768x2720x184 AABB. Standing 40 HU off south abutment must report 40 HU,
	// not 1400 HU to center or > 3000 HU to (0,0,0)!
	const float dEdge = DistanceToAabb2D(-384.0f, -1360.0f, 384.0f, 1360.0f, 0.0f, -1400.0f);
	Expect(std::fabs(dEdge - 40.0f) < 0.01f, "DistanceToAabb2D measures nearest abutment edge (40 HU)");
	const float dInside = DistanceToAabb2D(-384.0f, -1360.0f, 384.0f, 1360.0f, 100.0f, 200.0f);
	Expect(std::fabs(dInside) < 0.01f, "DistanceToAabb2D inside footprint is 0");
	const Point3D cp = ClosestPointOnAabb3D(-384.0f, -1360.0f, 640.0f, 384.0f, 1360.0f, 824.0f, 0.0f, -1400.0f, 888.0f);
	Expect(std::fabs(cp.x) < 0.01f && std::fabs(cp.y + 1360.0f) < 0.01f && std::fabs(cp.z - 824.0f) < 0.01f,
		"ClosestPointOnAabb3D clamps to upper bridge deck edge");

	// Exact binary CEngineerMapBrush buildability rules
	MapBrushDescriptor neutral = MakeBrush(100, 0, 10, 400, false, true, false, false,
		"dam_ramp_nf_buildable", -5824, -13888, -4409, -5376, -13376, -4160);
	Expect(IsBrushBuildableByTeam(neutral, 2), "neutral (team=0) map brush buildable by NF");
	Expect(IsBrushBuildableByTeam(neutral, 3), "neutral (team=0) map brush buildable by BE");

	MapBrushDescriptor nfOnly = neutral;
	nfOnly.team = 2;
	Expect(IsBrushBuildableByTeam(nfOnly, 2), "NF map brush buildable by NF");
	Expect(!IsBrushBuildableByTeam(nfOnly, 3), "NF map brush NOT buildable by BE");

	MapBrushDescriptor disabled = neutral;
	disabled.health = 0;
	Expect(!IsBrushBuildableByTeam(disabled, 2), "disabled brush (health=0) NOT buildable");

	MapBrushDescriptor noDraw = neutral;
	noDraw.noDraw = true;
	Expect(!IsBrushBuildableByTeam(noDraw, 2), "EF_NODRAW brush NOT buildable");

	MapBrushDescriptor notSolid = neutral;
	notSolid.notSolid = true;
	Expect(!IsBrushBuildableByTeam(notSolid, 2), "FSOLID_NOT_SOLID brush NOT buildable");

	MapBrushDescriptor full = neutral;
	full.health = 400;
	full.fullyBuilt = true;
	Expect(!IsBrushBuildableByTeam(full, 2), "full-HP brush NOT buildable");
}

void TestRealMapClassifications()
{
	// 1. emp_mvalley dam ramp (neutral, 10/400, unbuilt-blocked)
	const MapBrushDescriptor mvalleyRamp = MakeBrush(101, 0, 10, 400, false, true, false, false,
		"dam_ramp_nf_buildable", -5824, -13888, -4409, -5376, -13376, -4160);
	Expect(ClassifyMapBrushRole(mvalleyRamp, 2) == MapBrushRole::RouteUnlock, "emp_mvalley dam ramp is RouteUnlock");
	Expect(MaxBuildersForRole(400, MapBrushRole::RouteUnlock) == 2, "400-HP RouteUnlock allows 2 concurrent builders");

	// 2. emp_slaughtered Bridge (neutral, 1/100, unbuilt-blocked)
	const MapBrushDescriptor slBridge = MakeBrush(102, 0, 1, 100, false, true, false, false,
		"Bridge", -384, -1360, 640, 384, 1360, 824);
	Expect(ClassifyMapBrushRole(slBridge, 2) == MapBrushRole::RouteUnlock, "emp_slaughtered Bridge is RouteUnlock");
	Expect(MaxBuildersForRole(100, MapBrushRole::RouteUnlock) == 1, "100-HP RouteUnlock caps at 1 builder");

	// 3. emp_slaughtered Tower bottom leg (team=2, 1/50, near cap point) -> CaptureObjective
	const MapBrushDescriptor slTowerLeg = MakeBrush(103, 2, 1, 50, false, false, true, false,
		"NFTowerSEbottom", 100, 100, 640, 220, 220, 800);
	Expect(ClassifyMapBrushRole(slTowerLeg, 2) == MapBrushRole::CaptureObjective, "emp_slaughtered tower leg is CaptureObjective");
	Expect(ClassifyMapBrushRole(slTowerLeg, 3) == MapBrushRole::None, "enemy tower leg rejected");

	// 4. emp_slaughtered Tower stairs: disabled initially -> None; enabled -> RouteUnlock
	MapBrushDescriptor slStairs = MakeBrush(104, 2, 0, 100, false, true, true, false,
		"NFTowerstairs", 120, 120, 800, 260, 260, 1100);
	slStairs.noDraw = true;
	slStairs.notSolid = true;
	Expect(ClassifyMapBrushRole(slStairs, 2) == MapBrushRole::None, "disabled Towerstairs is None");
	slStairs.health = 1;
	slStairs.noDraw = false;
	slStairs.notSolid = false;
	Expect(ClassifyMapBrushRole(slStairs, 2) == MapBrushRole::RouteUnlock, "enabled Towerstairs becomes RouteUnlock");

	// 5. emp_slaughtered Tower roof (cosmetic, no outputs) -> OptionalTactical
	const MapBrushDescriptor slRoof = MakeBrush(105, 2, 1, 100, false, false, true, false,
		"NFTowerroof", 100, 100, 1168, 300, 300, 2168);
	Expect(ClassifyMapBrushRole(slRoof, 2) == MapBrushRole::OptionalTactical, "cosmetic Towerroof is OptionalTactical");

	// 6. emp_crossroads base gate ramps (ground-supported, unbuiltBlocksNav=false) -> OptionalTactical
	const MapBrushDescriptor crNfRamp = MakeBrush(106, 2, 25, 100, false, false, false, true,
		"nf_ramp1_be", -4000, -4000, -224, -3800, -3900, -160);
	const MapBrushDescriptor crBeRamp = MakeBrush(107, 3, 25, 100, false, false, false, true,
		"imp_gate_ramp2_be", 4000, 4000, -224, 4200, 4100, -160);
	Expect(ClassifyMapBrushRole(crNfRamp, 2) == MapBrushRole::OptionalTactical, "Crossroads NF base ramp is OptionalTactical");
	Expect(ClassifyMapBrushRole(crBeRamp, 3) == MapBrushRole::OptionalTactical, "Crossroads BE gate ramp is OptionalTactical");

	// 7. as_escort bridges & repair pad vs sewer_wall2
	const MapBrushDescriptor escBridge = MakeBrush(108, 0, 10, 250, false, true, false, false,
		"bridge_0", 0, 0, 0, 300, 600, 40);
	const MapBrushDescriptor escPad = MakeBrush(109, 3, 50, 250, false, false, false, false,
		"repairpad_building", 500, 500, 0, 800, 800, 80);
	const MapBrushDescriptor escWall = MakeBrush(110, 3, 25, 100, false, false, false, false,
		"sewer_wall2", 900, 900, 0, 960, 1100, 96);
	Expect(ClassifyMapBrushRole(escBridge, 3) == MapBrushRole::RouteUnlock, "as_escort bridge_0 is RouteUnlock");
	Expect(ClassifyMapBrushRole(escPad, 3) == MapBrushRole::CaptureObjective, "as_escort repairpad_building is CaptureObjective");
	Expect(ClassifyMapBrushRole(escWall, 3) == MapBrushRole::OptionalTactical, "as_escort sewer_wall2 is OptionalTactical");

	// 8. emp_isle pre-built bridge: full -> None, 84% -> OptionalTactical, 60% -> DamagedRouteRepair, destroyed -> RouteUnlock
	MapBrushDescriptor isleBridge = MakeBrush(111, 0, 500, 500, true, false, false, false,
		"bridge1", 0, 0, -120, 400, 800, 296);
	Expect(ClassifyMapBrushRole(isleBridge, 2) == MapBrushRole::None, "full emp_isle bridge is None");
	isleBridge.health = 420; // 84% >= 75%
	Expect(ClassifyMapBrushRole(isleBridge, 2) == MapBrushRole::OptionalTactical, "84% HP bridge not urgently repaired");
	isleBridge.health = 300; // 60% < 75%
	Expect(ClassifyMapBrushRole(isleBridge, 2) == MapBrushRole::DamagedRouteRepair, "60% HP bridge triggers DamagedRouteRepair");
	isleBridge.health = 10;
	isleBridge.fullyBuilt = false;
	isleBridge.unbuiltBlocksNav = true;
	Expect(ClassifyMapBrushRole(isleBridge, 2) == MapBrushRole::RouteUnlock, "destroyed emp_isle bridge becomes RouteUnlock");
}

void TestAutonomousSelectionPolicies()
{
	AutonomousSelectionContext ctx;
	ctx.botTeam = 2;
	ctx.botX = 0.0f;
	ctx.botY = 0.0f;
	ctx.botZ = 0.0f;
	ctx.hasLivingCv = true;
	ctx.baseOpeningReady = true;
	ctx.baseAlertActive = false;

	// Crossroads gate ramp right next to bot (50 HU) must NEVER be selected autonomously.
	{
		MapBrushCandidate ramp;
		ramp.desc = MakeBrush(201, 2, 25, 100, false, false, false, true,
			"nf_ramp1_be", 50, -50, -224, 250, 50, -160);
		const SelectionResult res = SelectBestAutonomousMapBrush(ctx, &ramp, 1);
		Expect(res.chosenIndex == -1, "Crossroads base ramp never selected autonomously even at 50 HU");
	}

	// RouteUnlock (3000 HU away) beats closer CaptureObjective (1200 HU away) because of -2000 vs -600 role bonus.
	{
		std::vector<MapBrushCandidate> cands(2);
		cands[0].desc = MakeBrush(202, 2, 1, 50, false, false, true, false,
			"NFTowerSEbottom", 1200, 0, 0, 1300, 100, 100);
		cands[1].desc = MakeBrush(203, 0, 10, 400, false, true, false, false,
			"dam_ramp_nf_buildable", 2500, 0, 0, 2900, 400, 249);
		const SelectionResult res = SelectBestAutonomousMapBrush(ctx, cands.data(), cands.size());
		Expect(res.chosenIndex == 1 && res.role == MapBrushRole::RouteUnlock,
			"RouteUnlock prioritized over CaptureObjective");

		// Base alert suppresses all autonomous map-brush selection.
		AutonomousSelectionContext alertCtx = ctx;
		alertCtx.baseAlertActive = true;
		Expect(SelectBestAutonomousMapBrush(alertCtx, cands.data(), cands.size()).chosenIndex == -1,
			"base alert suppresses autonomous map-brush building");

		// Opening deferral skips 2500 HU RouteUnlock until baseOpeningReady, while still taking 1200 HU nearby one.
		AutonomousSelectionContext openCtx = ctx;
		openCtx.baseOpeningReady = false;
		const SelectionResult openRes = SelectBestAutonomousMapBrush(openCtx, cands.data(), cands.size());
		Expect(openRes.chosenIndex == 0, "opening phase defers distant 2500 HU ramp but allows 1200 HU nearby objective");

		// Concurrency cap: 400-HP RouteUnlock allows 2nd builder (activeBuilders=1), rejects 3rd (activeBuilders=2).
		cands[1].activeBuilders = 1;
		Expect(SelectBestAutonomousMapBrush(ctx, &cands[1], 1).chosenIndex == 0, "2nd builder allowed on 400-HP RouteUnlock");
		cands[1].activeBuilders = 2;
		Expect(SelectBestAutonomousMapBrush(ctx, &cands[1], 1).chosenIndex == -1, "3rd builder capped on 400-HP RouteUnlock");

		// 50-HP CaptureObjective caps at 1 builder.
		cands[0].activeBuilders = 1;
		Expect(SelectBestAutonomousMapBrush(ctx, &cands[0], 1).chosenIndex == -1, "2nd builder capped on CaptureObjective");

		// Cooldown & enemy-vehicle block suppress selection.
		cands[1].activeBuilders = 0;
		cands[1].onCooldown = true;
		Expect(SelectBestAutonomousMapBrush(ctx, &cands[1], 1).chosenIndex == -1, "onCooldown skips brush");
		cands[1].onCooldown = false;
		cands[1].enemyVehicleBlocked = true;
		Expect(SelectBestAutonomousMapBrush(ctx, &cands[1], 1).chosenIndex == -1, "enemyVehicleBlocked skips brush");
	}
}

void TestCooldownTable()
{
	MapBrushCooldownTable tbl;
	Expect(!tbl.IsBlocked(101, 10.0f), "empty cooldown table does not block");
	tbl.Record(101, 10.0f, 45.0f);
	Expect(tbl.IsBlocked(101, 20.0f), "recorded brush blocked during cooldown window");
	Expect(!tbl.IsBlocked(101, 55.1f), "recorded brush unblocks after cooldown expires");
	tbl.Record(102, 700.0f, 45.0f);
	Expect(!tbl.IsBlocked(102, 10.0f), "clock wrap back from 700s to 10s clears stale cooldown");

	// Fill past capacity (16) and verify oldest gets evicted while newest stays blocked.
	tbl.Clear();
	for (int i = 1; i <= 20; ++i)
		tbl.Record(200 + i, static_cast<float>(i), 45.0f);
	Expect(tbl.IsBlocked(220, 25.0f), "newest entry retained after capacity eviction");
	Expect(!tbl.IsBlocked(201, 25.0f), "oldest entry evicted once table exceeds 16 entries");
}
} // namespace

int main()
{
	TestGeometryAndBuildability();
	TestRealMapClassifications();
	TestAutonomousSelectionPolicies();
	TestCooldownTable();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "bot_empires_map_brush_test: %d FAILED\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_map_brush_test: PASS\n");
	return 0;
}
