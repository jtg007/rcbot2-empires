// Offline unit tests for bot_empires_turret_plan.h (TODO 5.31 ML turrets).
#include "bot_empires_turret_plan.h"

#include <cmath>
#include <cstdio>
#include <cstring>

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

void TestStandardMapPlan()
{
	const auto target = EmpiresTurretPlan::TargetForMap("emp_crossroads");
	Expect(target.maxMG == 1 && target.maxML == 1 && !target.lineFormation,
		"standard map targets 1 MG + 1 ML without line formation");

	// Empty refinery -> MG first at 0 deg offset.
	const auto first = EmpiresTurretPlan::PlanNextRefineryTurret(target, 0, 0, 90.0f, true, 90.0f, 0);
	Expect(first.shouldBuild && first.buildItem == EmpiresTurretPlan::kItemMGTurret && std::fabs(first.yawOffsetDeg) < 0.1f,
		"empty refinery chooses MG turret first");

	// 1 MG standing -> ML turret second at +-70 deg.
	const auto second = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 0, 90.0f, true, 45.0f, 0);
	Expect(second.shouldBuild && second.buildItem == EmpiresTurretPlan::kItemMLTurret &&
			std::fabs(second.yawOffsetDeg - 70.0f) < 0.1f,
		"refinery with MG chooses ML turret second on sheltered side");

	// 1 MG + 1 ML -> covered.
	const auto full = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 1, 90.0f, true, 45.0f, 0);
	Expect(!full.shouldBuild, "refinery with 1 MG + 1 ML needs no more turrets");

	// 0 MG + 1 ML (MG destroyed) -> rebuilds MG.
	const auto rebuildMG = EmpiresTurretPlan::PlanNextRefineryTurret(target, 0, 1, 90.0f, false, 0.0f, 0);
	Expect(rebuildMG.shouldBuild && rebuildMG.buildItem == EmpiresTurretPlan::kItemMGTurret,
		"refinery missing MG rebuilds MG even when ML stands");
}

void TestRainbowroadLinePlan()
{
	const auto target = EmpiresTurretPlan::TargetForMap("emp_rainbowroad_v2");
	Expect(target.maxMG == 1 && target.maxML == 4 && target.lineFormation && target.countRadius >= 700.0f,
		"rainbowroad targets 1 MG + 4 ML in a line");

	const auto mg = EmpiresTurretPlan::PlanNextRefineryTurret(target, 0, 0, 0.0f, false, 0.0f, 0);
	Expect(mg.shouldBuild && mg.buildItem == EmpiresTurretPlan::kItemMGTurret && std::fabs(mg.lateralOffset) < 0.1f,
		"rainbowroad places MG in center of line");

	const auto ml1 = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 0, 0.0f, false, 0.0f, 0);
	const auto ml2 = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 1, 0.0f, false, 0.0f, 0);
	const auto ml3 = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 2, 0.0f, false, 0.0f, 0);
	const auto ml4 = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 3, 0.0f, false, 0.0f, 0);
	const auto done = EmpiresTurretPlan::PlanNextRefineryTurret(target, 1, 4, 0.0f, false, 0.0f, 0);
	Expect(ml1.shouldBuild && ml1.buildItem == EmpiresTurretPlan::kItemMLTurret && std::fabs(ml1.lateralOffset + 220.0f) < 0.1f,
		"rainbowroad ML #1 at -220");
	Expect(ml2.shouldBuild && ml2.buildItem == EmpiresTurretPlan::kItemMLTurret && std::fabs(ml2.lateralOffset - 220.0f) < 0.1f,
		"rainbowroad ML #2 at +220");
	Expect(ml3.shouldBuild && ml3.buildItem == EmpiresTurretPlan::kItemMLTurret && std::fabs(ml3.lateralOffset + 440.0f) < 0.1f,
		"rainbowroad ML #3 at -440");
	Expect(ml4.shouldBuild && ml4.buildItem == EmpiresTurretPlan::kItemMLTurret && std::fabs(ml4.lateralOffset - 440.0f) < 0.1f,
		"rainbowroad ML #4 at +440");
	Expect(!done.shouldBuild, "rainbowroad stops after 1 MG + 4 ML");
}

void TestLabelsAndClasses()
{
	Expect(std::strcmp(EmpiresTurretPlan::TurretClassForItem(1), "emp_building_mgturret") == 0, "item 1 -> mgturret");
	Expect(std::strcmp(EmpiresTurretPlan::TurretClassForItem(2), "emp_building_mlturret") == 0, "item 2 -> mlturret");
	Expect(std::strcmp(EmpiresTurretPlan::TurretLabelForItem(1), "mg") == 0, "item 1 label mg");
	Expect(std::strcmp(EmpiresTurretPlan::TurretLabelForItem(2), "ml") == 0, "item 2 label ml");
}

void TestElevationAndWallReposition()
{
	// TODO 3: z=64 engineer over z=8 turret spot must be rejected; gentle slopes <= 32 HU accepted.
	Expect(EmpiresTurretPlan::IsTurretElevationValid(8.0f, 8.0f), "same height valid");
	Expect(EmpiresTurretPlan::IsTurretElevationValid(8.0f, 38.0f), "30 HU slope valid");
	Expect(!EmpiresTurretPlan::IsTurretElevationValid(64.0f, 8.0f), "56 HU ledge above turret rejected");
	Expect(!EmpiresTurretPlan::IsTurretElevationValid(8.0f, 64.0f), "56 HU drop below turret rejected");

	Expect(EmpiresTurretPlan::StandSpotElevationPenaltySq(10.0f, 8.0f) == 0.0f, "same-level stand has 0 penalty");
	Expect(EmpiresTurretPlan::StandSpotElevationPenaltySq(64.0f, 8.0f) >= 800.0f * 800.0f,
		"ledge stand above turret gets heavy penalty");

	// TODO 3.6b: Turret perimeter floor check rejects void/cliff rims while keeping gentle slopes.
	{
		const bool allHit[4] = {true, true, true, true};
		const float flatZ[4] = {256.0f, 250.0f, 240.0f, 268.0f};
		Expect(EmpiresTurretPlan::IsTurretRimFloorSafe(256.0f, allHit, flatZ),
			"flat/gentle slope perimeter is safe");
		const bool voidSouth[4] = {true, true, true, false};
		Expect(!EmpiresTurretPlan::IsTurretRimFloorSafe(256.0f, voidSouth, flatZ),
			"missing floor (void edge) on any cardinal side is rejected");
		const float cliffZ[4] = {256.0f, 256.0f, 180.0f, 256.0f};
		Expect(!EmpiresTurretPlan::IsTurretRimFloorSafe(256.0f, allHit, cliffZ),
			"steep cliff drop > 64 HU on perimeter is rejected");
	}

	// Wall build-up occlusion cycle visits all 6 unique (sideFlip, tangentStep) poses before wrapping.
	auto cur = EmpiresTurretPlan::WallBuildReposition{false, 0};
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(cur.sideFlip && cur.tangentStep == 0, "step 1 flips side first");
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(cur.sideFlip && cur.tangentStep == 1, "step 2 shifts to q1 on flipped side");
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(cur.sideFlip && cur.tangentStep == 2, "step 3 shifts to q3 on flipped side");
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(!cur.sideFlip && cur.tangentStep == 1, "step 4 shifts to q1 on original side");
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(!cur.sideFlip && cur.tangentStep == 2, "step 5 shifts to q3 on original side");
	cur = EmpiresTurretPlan::NextWallBuildReposition(cur.sideFlip, cur.tangentStep);
	Expect(!cur.sideFlip && cur.tangentStep == 0, "step 6 wraps back to start");

	// Wall click stand-off avoids 70-HU self-hull box collision while staying within 150-HU kit ray.
	Expect(std::fabs(EmpiresTurretPlan::WallPointStandDistance(0) - 92.0f) < 0.1f,
		"wall stand-off starts at 92 HU on try 0");
	Expect(std::fabs(EmpiresTurretPlan::WallPointStandDistance(1) - 104.0f) < 0.1f,
		"wall stand-off widens to 104 HU on try 1");
	Expect(std::fabs(EmpiresTurretPlan::WallPointStandDistance(5) - 116.0f) < 0.1f,
		"wall stand-off clamps to 116 HU");

	// Bounded wall-chain-lost escalation prevents 360-s infinite loops.
	Expect(EmpiresTurretPlan::EvaluateWallChainLoss(1, 0) == EmpiresTurretPlan::WallChainLossAction::RETRY_PREV_POINT,
		"1st chain loss retries previous point");
	Expect(EmpiresTurretPlan::EvaluateWallChainLoss(2, 1) == EmpiresTurretPlan::WallChainLossAction::RETRY_PREV_POINT,
		"2nd chain loss retries previous point");
	Expect(EmpiresTurretPlan::EvaluateWallChainLoss(3, 2) == EmpiresTurretPlan::WallChainLossAction::BUILD_PLACED_PIECES,
		"3rd chain loss with placed pieces switches to building them up");
	Expect(EmpiresTurretPlan::EvaluateWallChainLoss(3, 0) == EmpiresTurretPlan::WallChainLossAction::ABORT_JOB,
		"3rd chain loss with 0 pieces aborts job cleanly");

	// Building wall clearances keep walls off VF ramps, barracks doorways, and repair pads.
	Expect(EmpiresTurretPlan::BuildingWallClearance("emp_building_vehiclefactory") >= 500.0f,
		"VF requires >= 500 HU wall clearance");
	Expect(EmpiresTurretPlan::BuildingWallClearance("emp_building_imp_barracks") >= 220.0f,
		"barracks requires >= 220 HU wall clearance");
	Expect(EmpiresTurretPlan::BuildingWallClearance("emp_building_repairstation") >= 220.0f,
		"repair pad requires >= 220 HU wall clearance");
	Expect(EmpiresTurretPlan::BuildingWallClearance("emp_building_mgturret") >= 80.0f,
		"turret requires >= 80 HU wall clearance");
	Expect(EmpiresTurretPlan::BuildingWallClearance("emp_building_vehicle_physbox") == 0.0f &&
		EmpiresTurretPlan::BuildingWallClearance("emp_building_vehiclefactory_panel") == 0.0f,
		"physbox and panel volumes are skipped from wall blocker list");

	// Build-up LOS filter ignores non-solid resource/restriction/trigger volumes.
	Expect(EmpiresTurretPlan::IsDeployableTraceIgnoredClass("emp_resource_point") &&
		EmpiresTurretPlan::IsDeployableTraceIgnoredClass("emp_eng_restrict") &&
		EmpiresTurretPlan::IsDeployableTraceIgnoredClass("trigger_multiple"),
		"deployable LOS filter ignores resource/restrict/trigger volumes");
	Expect(!EmpiresTurretPlan::IsDeployableTraceIgnoredClass("emp_eng_walls") &&
		!EmpiresTurretPlan::IsDeployableTraceIgnoredClass("emp_building_refinery"),
		"deployable LOS filter still hits real walls and refineries");

	// Stage-5 wall build-up uses navmesh routing when out of kit reach & off stand (around solid walls/turrets).
	Expect(EmpiresTurretPlan::ShouldNavigateToWallBuildSpot(173.0f, 173.0f),
		"out-of-reach wall piece navigates via navmesh");
	Expect(!EmpiresTurretPlan::ShouldNavigateToWallBuildSpot(40.0f, 120.0f),
		"already on stand uses direct weld positioning");
	Expect(!EmpiresTurretPlan::ShouldNavigateToWallBuildSpot(120.0f, 70.0f),
		"already inside kit welding reach welds without leaving");
}
} // namespace

int main()
{
	TestStandardMapPlan();
	TestRainbowroadLinePlan();
	TestLabelsAndClasses();
	TestElevationAndWallReposition();
	if (g_failures > 0)
	{
		std::fprintf(stderr, "bot_empires_turret_plan_test: %d failure(s)\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_turret_plan_test: PASS\n");
	return 0;
}
