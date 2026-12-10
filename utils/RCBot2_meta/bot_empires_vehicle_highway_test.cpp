#include "bot_empires_vehicle_highway.h"
#include "bot_navmesh_perf_logic.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

void Expect(bool cond, const char* msg)
{
	if (!cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", msg);
		std::exit(1);
	}
}

bool Near(float a, float b, float eps = 1e-3f)
{
	return std::fabs(a - b) <= eps;
}

float TotalTurnDegrees(const std::vector<EmpiresVehicleHighway::CorridorPoint3D>& pts)
{
	float sum = 0.0f;
	for (std::size_t i = 1; i + 1 < pts.size(); ++i)
	{
		const float ux = pts[i].x - pts[i - 1].x;
		const float uy = pts[i].y - pts[i - 1].y;
		const float vx = pts[i + 1].x - pts[i].x;
		const float vy = pts[i + 1].y - pts[i].y;
		const float lu = std::hypot(ux, uy);
		const float lv = std::hypot(vx, vy);
		if (lu > 1.0f && lv > 1.0f)
		{
			const float dot = (std::max)(-1.0f, (std::min)(1.0f, (ux * vx + uy * vy) / (lu * lv)));
			sum += std::acos(dot) * (180.0f / 3.14159265f);
		}
	}
	return sum;
}

void TestWave4ATreeRecognitionAndParkClutter()
{
	using namespace EmpiresVehicleHighway;

	// TODO76-1..3: Tree & foliage model classifier
	Expect(IsTreeOrFoliagePropModel("models/props_foliage/tree_orex.mdl"), "TODO76-1 tree_orex recognized");
	Expect(IsTreeOrFoliagePropModel("models/trees/palm_tall02.mdl"), "TODO76-2 palm/trees recognized");
	Expect(IsTreeOrFoliagePropModel("MODELS/PROPS/PINE_CLUSTER01.MDL"), "TODO76-2b case-insensitive pine recognized");
	Expect(!IsTreeOrFoliagePropModel("models/props/concrete_barrier01.mdl"), "TODO76-3 concrete barrier not a tree");
	Expect(!IsTreeOrFoliagePropModel("models/props_wasteland/rockcliff01.mdl"), "TODO76-3b rock cliff not a tree");

	// TODO76-4..6: APC cover-park tree-clutter filter
	// 176-HU APC (halfW=88): single tree (r=48) closer than 48 + 88 + 56 = 192 HU rejects spot.
	const PropCircle singleCloseTree[] = {{170.0f, 0.0f, 0.0f, 48.0f, true}};
	Expect(IsParkSpotClutteredByTrees(0.0f, 0.0f, 0.0f, 176.0f, singleCloseTree, 1),
		"TODO76-4 single tree at 170 HU (< 192 HU) rejects APC park spot");

	const PropCircle singleSafeTree[] = {{240.0f, 0.0f, 0.0f, 48.0f, true}};
	Expect(!IsParkSpotClutteredByTrees(0.0f, 0.0f, 0.0f, 176.0f, singleSafeTree, 1),
		"TODO76-4b single isolated tree at 240 HU allows APC park spot");

	// Non-tree prop (e.g. building/rock pillar) at 160 HU is NOT rejected by tree filter (hull trace governs walls).
	const PropCircle nonTreeProp[] = {{160.0f, 0.0f, 0.0f, 48.0f, false}};
	Expect(!IsParkSpotClutteredByTrees(0.0f, 0.0f, 0.0f, 176.0f, nonTreeProp, 1),
		"TODO76-5 non-tree cover prop at 160 HU stays governed by hull trace");

	// Grove of 2 trees within 340 HU rejects spot (emp_coast palm cluster).
	const PropCircle palmGrove[] = {
		{250.0f, 40.0f, 10.0f, 48.0f, true},
		{-220.0f, 120.0f, -15.0f, 48.0f, true},
	};
	Expect(IsParkSpotClutteredByTrees(0.0f, 0.0f, 0.0f, 176.0f, palmGrove, 2),
		"TODO76-6 two trees within 340 HU cluster radius reject APC park spot");

	// Trees on cliff ledge 300 HU above road do not reject valley park spot.
	const PropCircle highCliffTrees[] = {
		{120.0f, 0.0f, 310.0f, 48.0f, true},
		{-120.0f, 0.0f, 320.0f, 48.0f, true},
	};
	Expect(!IsParkSpotClutteredByTrees(0.0f, 0.0f, 0.0f, 176.0f, highCliffTrees, 2),
		"TODO76-6b trees on +310 HU cliff ledge ignored");

	// TODO76-7: Tree halo clearance seed
	Expect(ComputeTreeHaloClearanceSeed(80.0f, 48.0f) == 0.0f, "TODO76-7a inside hard pad -> 0");
	const float midHalo = ComputeTreeHaloClearanceSeed(148.0f, 48.0f);
	Expect(Near(midHalo, 100.0f, 0.5f), "TODO76-7b 100 HU off trunk -> seed 100 HU");
	Expect(ComputeTreeHaloClearanceSeed(250.0f, 48.0f) < 0.0f, "TODO76-7c beyond halo -> -1");
}

void TestWave4B1TerrainHighwayAndOverlayQuads()
{
	using namespace EmpiresVehicleHighway;

	// TODO77-1: Flat smooth wide highway has 0.0 static penalty (100% admissible 1.0x base cost!)
	Expect(ComputeStaticAreaHighwayPenalty(0.04f, 0.02f, 420.0f, false, false) == 0.0f,
		"TODO77-1 flat smooth wide corridor has 0.0 penalty");

	// TODO77-2: Sidehill camber & roughness monotonically increase penalty
	const float pen10Deg = ComputeTerrainSlopeCamberPenalty(0.176f); // 10 deg
	const float pen18Deg = ComputeTerrainSlopeCamberPenalty(0.325f); // 18 deg
	Expect(pen10Deg > 0.05f && pen18Deg > pen10Deg * 2.0f && pen18Deg <= 0.85f,
		"TODO77-2a all-direction slope/camber penalty grows smoothly from 5..20 deg");

	const float roughSmooth = ComputeTerrainRoughnessPenalty(0.03f);
	const float roughDitch = ComputeTerrainRoughnessPenalty(0.22f);
	Expect(roughSmooth == 0.0f && roughDitch > 0.25f && roughDitch <= 0.60f,
		"TODO77-2b roughness penalizes ditch/kink areas while smooth ramps pay 0");

	// TODO77-3: Wide highway clearance centering & endpoint taper
	const float clrWide = ComputeWideHighwayClearancePenalty(400.0f);
	const float clrMargin = ComputeWideHighwayClearancePenalty(170.0f);
	const float clrTreeEdge = ComputeWideHighwayClearancePenalty(90.0f);
	Expect(clrWide == 0.0f && clrMargin > 0.07f && clrTreeEdge > clrMargin * 2.0f,
		"TODO77-3a wide clearance prefers 380+ HU road centers over 170 HU margins and 90 HU tree edges");
	Expect(ComputeHighwayEndpointTaper(250.0f, 2000.0f) == 0.0f, "TODO77-3b 0 penalty near start/factory");
	Expect(ComputeHighwayEndpointTaper(2000.0f, 300.0f) == 0.0f, "TODO77-3c 0 penalty near goal/pad");
	Expect(Near(ComputeHighwayEndpointTaper(480.0f, 2000.0f), 0.5f, 0.01f), "TODO77-3d half taper at 480 HU");
	Expect(ComputeHighwayEndpointTaper(1000.0f, 1000.0f) == 1.0f, "TODO77-3e full weight in mid-route");

	// TODO77-4: Material filter verified against real Empires BSP overlay names
	Expect(IsRoadOverlayMaterialName("overlays/sandtrack02a"), "TODO77-4a emp_coast sandtrack");
	Expect(IsRoadOverlayMaterialName("nature/terrain/trail01d"), "TODO77-4b emp_dmz trail");
	Expect(IsRoadOverlayMaterialName("nature/terrain/road01a_overlay"), "TODO77-4c emp_dmz road");
	Expect(IsRoadOverlayMaterialName("maps/emp_mvalley/road_overlay"), "TODO77-4d emp_mvalley road");
	Expect(IsRoadOverlayMaterialName("common/road/roadlines01a"), "TODO77-4e streetsoffire centerline");
	Expect(IsRoadOverlayMaterialName("maps/emp_bush/silk_pathway2"), "TODO77-4f emp_bush pathway");
	Expect(!IsRoadOverlayMaterialName("common/overlays/sign_streetno_94"), "TODO77-4g street sign rejected");
	Expect(!IsRoadOverlayMaterialName("nature/terrain/Hazardstripe2_overlay_damaged"), "TODO77-4h hazard stripe rejected");
	Expect(!IsRoadOverlayMaterialName("nature/terrain/crater02"), "TODO77-4i crater rejected");
	Expect(!IsRoadOverlayMaterialName("METAL/METALTRACK001A"), "TODO77-4j metaltrack rejected");
	Expect(!IsRoadOverlayMaterialName("MAPS/EMP_MVALLEY/BLENDDIRTDIRT"), "TODO77-4k blend wall overlay rejected");

	// TODO77-5: Source doverlay_t 4-corner world quad decoding (1000x260 East-West road at (2000, 1000, 128))
	// basisNormal = (0, 0, 1), basisU = (1, 0, 0) packed in uv[0].z, uv[1].z, uv[2].z => basisV = (0, 1, 0).
	const float uvHoriz[12] = {
		-500.0f, -130.0f, 1.0f,
		 500.0f, -130.0f, 0.0f,
		 500.0f,  130.0f, 0.0f,
		-500.0f,  130.0f, 0.0f,
	};
	const float origin[3] = {2000.0f, 1000.0f, 128.0f};
	const float normalUp[3] = {0.0f, 0.0f, 1.0f};
	RoadOverlayQuad quad;
	Expect(DecodeSourceOverlayWorldQuad(uvHoriz, origin, normalUp, quad),
		"TODO77-5a horizontal 1000x260 road overlay decoded");
	Expect(PointInPaddedOverlayQuad(2350.0f, 1080.0f, 140.0f, quad, 135.0f),
		"TODO77-5b point inside road quad + pad matches");
	Expect(!PointInPaddedOverlayQuad(2350.0f, 1400.0f, 140.0f, quad, 135.0f),
		"TODO77-5c point 270 HU off road quad edge rejected");
	Expect(!PointInPaddedOverlayQuad(2000.0f, 1000.0f, 500.0f, quad, 135.0f),
		"TODO77-5d point on bridge 372 HU above road quad rejected");

	const float normalWall[3] = {1.0f, 0.0f, 0.1f};
	Expect(!DecodeSourceOverlayWorldQuad(uvHoriz, origin, normalWall, quad),
		"TODO77-5e vertical wall decal rejected");

	// TODO77-6: Admissible road-network tie-breaker
	const float onPaved = ComputeStaticAreaHighwayPenalty(0.02f, 0.01f, 380.0f, true, true, 0.16f);
	const float offPaved = ComputeStaticAreaHighwayPenalty(0.02f, 0.01f, 380.0f, true, false, 0.16f);
	const float chokedRoad = ComputeStaticAreaHighwayPenalty(0.02f, 0.01f, 80.0f, true, true, 0.16f);
	Expect(onPaved == 0.0f && Near(offPaved, 0.16f, 1e-4f) && chokedRoad > 0.35f,
		"TODO77-6 paved high-clearance road sits at 0.0 while off-road pays +0.16 and choked road loses bonus");
}

void TestWave4B2ElasticCorridorSpine()
{
	using namespace EmpiresVehicleHighway;

	// TODO77-7..9: 50-HU diagonal staircase with a pinned tight-gate precisePoint in the middle.
	// Build a 13-point staircase along y = x, with point 6 pinned as a gate entry.
	std::vector<CorridorPoint3D> stair;
	for (int i = 0; i <= 12; ++i)
	{
		const float base = static_cast<float>(i) * 140.0f;
		// Alternating +/- 45 HU staircase offset perpendicular to diagonal
		const float jag = (i == 0 || i == 6 || i == 12) ? 0.0f : ((i % 2 == 1) ? 45.0f : -45.0f);
		stair.push_back({base + jag, base - jag, 100.0f, (i == 0 || i == 6 || i == 12)});
	}
	const CorridorPoint3D pinnedGate = stair[6];
	const float rawTurns = TotalTurnDegrees(stair);

	auto wideOpenProbe = [](float, float, float refZ) -> CorridorProbeResult
	{
		return {true, refZ, 400.0f};
	};
	const int moved = SmoothCorridorSpineElastic(stair, wideOpenProbe, 12, 460.0f);
	const float smoothTurns = TotalTurnDegrees(stair);
	Expect(moved > 0 && smoothTurns < rawTurns * 0.25f,
		"TODO77-7 elastic spine reduces 50-HU staircase turning angle by > 75%");

	// Verify pinned gate point stayed 100% bit-exact immobile!
	bool foundPinnedExact = false;
	for (const auto& p : stair)
	{
		if (p.pinned && Near(p.x, pinnedGate.x, 1e-4f) && Near(p.y, pinnedGate.y, 1e-4f))
			foundPinnedExact = true;
	}
	Expect(foundPinnedExact, "TODO77-8 pinned tight-gate precisePoint remains bit-exact untouched");

	// TODO77-10: Asymmetric cliff/tree wall at y = 0 (clearance = y) pushes an East-bound path
	// (y = 150) away from the y = 0 hazard toward the safer corridor center (y > 175)!
	std::vector<CorridorPoint3D> nearWall = {
		{0.0f, 150.0f, 0.0f, true},
		{200.0f, 150.0f, 0.0f, false},
		{400.0f, 150.0f, 0.0f, false},
		{600.0f, 150.0f, 0.0f, false},
		{800.0f, 150.0f, 0.0f, true},
	};
	auto wallAtY0Probe = [](float, float y, float) -> CorridorProbeResult
	{
		if (y < 20.0f || y > 600.0f)
			return {false, 0.0f, 0.0f};
		return {true, 0.0f, (std::min)(400.0f, y)};
	};
	SmoothCorridorSpineElastic(nearWall, wallAtY0Probe, 12, 460.0f);
	float midMaxY = 0.0f;
	for (std::size_t i = 1; i + 1 < nearWall.size(); ++i)
		midMaxY = (std::max)(midMaxY, nearWall[i].y);
	Expect(midMaxY > 175.0f,
		"TODO77-10 clearance gradient nudges interior spine away from asymmetric wall/tree edge");
}

void TestWave4B3SteerDampingHandoffAndLanePass()
{
	using namespace EmpiresVehicleHighway;

	// TODO77-12..14: Speed-adaptive steering slew-rate damping & instant hazard bypass
	LaneDriveState st;
	const float s0 = DampRouteSteerInput(0.0f, 0.0f, 550.0f, false, false, 10.00f, st);
	Expect(Near(s0, 0.0f), "TODO77-12a initial zero steer");

	// At 550 HU/s and dt = 0.05 s, sudden +0.60 kick (small 14 deg route ripple) is damped (< 0.25)!
	const float s1 = DampRouteSteerInput(0.60f, -14.0f, 550.0f, false, false, 10.05f, st);
	Expect(s1 > 0.05f && s1 < 0.25f, "TODO77-12b high-speed ripple kick is slew-limited");

	// Instant hazard override (ctx-steer / cliff edge) bypasses damping immediately to full -0.95!
	const float sHazard = DampRouteSteerInput(-0.95f, 20.0f, 550.0f, false, true, 10.10f, st);
	Expect(Near(sHazard, -0.95f), "TODO77-13 hazardOverride bypasses slew limiter with 0 latency");

	// Tight gate passage also bypasses damping immediately!
	const float sGate = DampRouteSteerInput(0.80f, -18.0f, 400.0f, true, false, 10.15f, st);
	Expect(Near(sGate, 0.80f), "TODO77-13b tightPassage bypasses slew limiter with 0 latency");

	// Large real corner (|err| >= 26 deg) also bypasses damping!
	const float sCorner = DampRouteSteerInput(-1.0f, 35.0f, 500.0f, false, false, 10.20f, st);
	Expect(Near(sCorner, -1.0f), "TODO77-14 real corner >= 26 deg bypasses slew limiter");

	// TODO77-15..16: Smooth replan start index handoff
	const Vec2 replanPts[4] = {{0.0f, 0.0f}, {95.0f, 35.0f}, {280.0f, 10.0f}, {520.0f, 0.0f}};
	const bool noPrecise[4] = {false, false, false, false};
	const bool gatePrecise[4] = {false, true, false, false};
	Expect(PickSmoothReplanStartIndex({0.0f, 0.0f}, 0.0f, 450.0f, 180.0f, replanPts, noPrecise, 4) == 2u,
		"TODO77-15 cruising replan skips close 101-HU start-portal kink to smooth ahead point 2");
	Expect(PickSmoothReplanStartIndex({0.0f, 0.0f}, 0.0f, 450.0f, 180.0f, replanPts, gatePrecise, 4) == 1u,
		"TODO77-16 cruising replan never skips a pinned precisePoint gate approach");

	// TODO77-17..18: Situational right-hand passing for oncoming friendly vehicles
	// Driving East (+1, 0); friendly tank at (750, 30) driving West (heading 180 deg) -> shift right (> 110 HU)!
	const OncomingFriendlyVehicle headOnAlly[] = {{750.0f, 30.0f, 0.0f, 180.0f, 450.0f}};
	const float rightShift = ComputeOncomingRightLaneOffset(
		{0.0f, 0.0f}, 0.0f, {1.0f, 0.0f}, 180.0f, headOnAlly, 1);
	Expect(rightShift >= 130.0f && rightShift <= 165.0f,
		"TODO77-17 head-on friendly tank within 1150 HU triggers ~144 HU right-hand pass offset");

	// Same-direction convoy leader ahead (heading 5 deg) -> 0 offset (no unnecessary lane swerve!).
	const OncomingFriendlyVehicle convoyAlly[] = {{600.0f, 10.0f, 0.0f, 5.0f, 450.0f}};
	Expect(ComputeOncomingRightLaneOffset({0.0f, 0.0f}, 0.0f, {1.0f, 0.0f}, 180.0f, convoyAlly, 1) == 0.0f,
		"TODO77-18a same-direction convoy leader does not trigger oncoming lane shift");

	// Oncoming ally on an overpass 320 HU above -> 0 offset!
	const OncomingFriendlyVehicle bridgeAlly[] = {{600.0f, 0.0f, 320.0f, 180.0f, 450.0f}};
	Expect(ComputeOncomingRightLaneOffset({0.0f, 0.0f}, 0.0f, {1.0f, 0.0f}, 180.0f, bridgeAlly, 1) == 0.0f,
		"TODO77-18b oncoming ally on separate Z level (+320 HU) ignored");

	// TODO77-19: ShouldApplyOncomingLanePass strictly blocks combat orbiting, short routes, and near-goal
	Expect(ShouldApplyOncomingLanePass(false, false, false, false, false, false, 420.0f, 12u, 4500.0f),
		"TODO77-19a open non-combat transit allows oncoming lane pass");
	Expect(!ShouldApplyOncomingLanePass(true, false, false, false, false, false, 420.0f, 12u, 4500.0f),
		"TODO77-19b active combat target suppresses oncoming lane pass");
	Expect(!ShouldApplyOncomingLanePass(false, true, false, false, false, false, 260.0f, 3u, 600.0f),
		"TODO77-19c fightMove combat circling near enemy CV suppresses oncoming lane pass");
	Expect(!ShouldApplyOncomingLanePass(false, false, false, false, false, false, 420.0f, 12u, 950.0f),
		"TODO77-19d within 1400 HU of destination suppresses oncoming lane pass");

	// TODO77-20: PinNarrowChokeNeighbors pins tight gate waypoints + entry/exit neighbors even without precisePoints
	std::vector<CorridorPoint3D> gateSpine = {
		{0.0f, 0.0f, 0.0f, true},
		{200.0f, 0.0f, 0.0f, false},
		{400.0f, 0.0f, 0.0f, false}, // approach before gate
		{550.0f, 20.0f, 0.0f, false}, // narrow gate portal (clearance 120 HU for width 211 HU)
		{700.0f, 180.0f, 0.0f, false}, // post-gate turn
		{1000.0f, 350.0f, 0.0f, false},
		{1300.0f, 400.0f, 0.0f, true}
	};
	const float gateClearances[7] = {380.0f, 360.0f, 310.0f, 120.0f, 320.0f, 390.0f, 400.0f};
	PinNarrowChokeNeighbors(gateSpine, gateClearances, 211.0f);
	Expect(!gateSpine[1].pinned, "TODO77-20a wide open waypoint before approach remains unpinned");
	Expect(gateSpine[2].pinned && gateSpine[3].pinned && gateSpine[4].pinned,
		"TODO77-20b narrow gate and its entry/exit neighbors are pinned to preserve gate axis alignment");

	// TODO77-21: ShouldDampOpenRoadSteer disables slew damping off-route and on repair-pad approach/ramp
	Expect(ShouldDampOpenRoadSteer(true, false, false, false, false),
		"TODO77-21a open-road onRoute cruise enables steering slew damping");
	Expect(!ShouldDampOpenRoadSteer(false, false, false, false, false),
		"TODO77-21b off-route maneuver (!onRoute) bypasses steering slew damping");
	Expect(!ShouldDampOpenRoadSteer(false, false, true, true, false),
		"TODO77-21c repair-pad ramp centerline tracking (padInside) bypasses steering slew damping");
	Expect(!ShouldDampOpenRoadSteer(true, false, false, true, false),
		"TODO77-21d repair-pad approach (drivingToPad) bypasses steering slew damping");
	Expect(!ShouldDampOpenRoadSteer(true, false, false, false, true),
		"TODO77-21e factory bay exit bypasses steering slew damping");

	// TODO77-22: SelectBestPadBayLateralOffset finds true unobstructed bay centerline on asymmetric repair stations
	const float lats[9] = {-96.0f, -72.0f, -48.0f, -24.0f, 0.0f, 24.0f, 48.0f, 72.0f, 96.0f};
	const float symHull[9] = {0.40f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.40f};
	const float symRoof[9] = {0.40f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.40f};
	Expect(Near(SelectBestPadBayLateralOffset(lats, symHull, symRoof, 9), 0.0f),
		"TODO77-22a symmetric repair pad averages to 0.0 lateral offset");

	// Asymmetric pad (control hut & 210-HU crane overhang on +lat side, clear ramp bay on -72..-24 side)
	const float asymHull[9] = {0.50f, 1.0f, 1.0f, 1.0f, 0.72f, 0.48f, 0.30f, 0.20f, 0.10f};
	const float asymRoof[9] = {0.50f, 1.0f, 1.0f, 0.96f, 0.45f, 0.35f, 0.20f, 0.10f, 0.10f};
	const float chosenLat = SelectBestPadBayLateralOffset(lats, asymHull, asymRoof, 9);
	Expect(chosenLat <= -36.0f && chosenLat >= -62.0f,
		"TODO77-22b asymmetric repair pad shifts bay centerline ~48 HU away from crane/wall side");
}

} // namespace

int main()
{
	TestWave4ATreeRecognitionAndParkClutter();
	TestWave4B1TerrainHighwayAndOverlayQuads();
	TestWave4B2ElasticCorridorSpine();
	TestWave4B3SteerDampingHandoffAndLanePass();
	std::puts("bot_empires_vehicle_highway_test: ALL PASS");
	return 0;
}
