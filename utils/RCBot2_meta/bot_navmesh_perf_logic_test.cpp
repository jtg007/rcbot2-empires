#include "bot_navmesh_perf_logic.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <vector>

namespace
{

void TestDetourGeometryAndQuantization()
{
	// Infantry uses 32 HU cells (48 HU for huge VF/repair-station footprints > 1.1M sq HU);
	// vehicles (>= 48 half-width) use 64 HU cells.
	assert(RCBotNavPerf::DetourCellSize(16.0f) == 32.0f);
	assert(RCBotNavPerf::DetourCellSize(16.0f, 850000.0f) == 32.0f);  // barracks stays 32 HU
	assert(RCBotNavPerf::DetourCellSize(16.0f, 1800000.0f) == 48.0f); // VF / repair pad -> 48 HU
	assert(RCBotNavPerf::DetourCellSize(47.9f) == 32.0f);
	assert(RCBotNavPerf::DetourCellSize(48.0f) == 64.0f);
	assert(RCBotNavPerf::DetourCellSize(142.0f, 2000000.0f) == 64.0f);

	// Plane Z rounds UP to 8-HU grid so sloped terrain shares caches without dipping into floor.
	assert(RCBotNavPerf::QuantizeDetourPlaneZ(-224.0f) == -224.0f);
	assert(RCBotNavPerf::QuantizeDetourPlaneZ(-223.1f) == -216.0f);
	assert(RCBotNavPerf::QuantizeDetourPlaneZ(-217.0f) == -216.0f);
	assert(RCBotNavPerf::QuantizeDetourPlaneZ(1.0f) == 8.0f);

	// Nearby building sig quantization absorbs < 16 HU CV jitter.
	assert(RCBotNavPerf::QuantizeDetourSigCoord(100.0f) == RCBotNavPerf::QuantizeDetourSigCoord(111.5f));
	assert(RCBotNavPerf::QuantizeDetourSigCoord(100.0f) != RCBotNavPerf::QuantizeDetourSigCoord(120.0f));

	// Clutter half-width buckets separate AFV/Medium/Heavy cleanly without thrashing.
	assert(RCBotNavPerf::StaticClutterHalfBucket(92.0f) == 9);
	assert(RCBotNavPerf::StaticClutterHalfBucket(105.0f) == 11);
	assert(RCBotNavPerf::StaticClutterHalfBucket(109.0f) == 11);
	assert(RCBotNavPerf::StaticClutterHalfBucket(142.0f) == 14);

	// Local ceiling: vehicles never scan +128 HU; infantry outside building stays local.
	assert(RCBotNavPerf::DetourLocalCeiling(-200.0f, -72.0f, true, false, true, true) == -168.0f);
	assert(RCBotNavPerf::DetourLocalCeiling(-200.0f, -72.0f, true, false, true, false) == -184.0f);
	assert(RCBotNavPerf::DetourLocalCeiling(-200.0f, -120.0f, false, false, true, true) == -120.0f);
	assert(RCBotNavPerf::DetourLocalCeiling(-200.0f, -120.0f, false, false, true, false) == -168.0f);
	assert(RCBotNavPerf::DetourLocalCeiling(-200.0f, -200.0f, false, true, false, false) == -136.0f);

	// Inside doorway lintel fallback step: 32-HU span (e.g. NF barracks floor 268..ceil 300) steps by 8 HU
	// so the open doorway band (272..292) is probed instead of skipped.
	assert(RCBotNavPerf::DetourInsideFallbackStep(268.0f, 300.0f) == 8.0f);
	assert(RCBotNavPerf::DetourInsideFallbackStep(268.0f, 364.0f) == 16.0f);
}

void TestTargetInBoxEarlyStop()
{
	// Non-solid target stops as soon as within 1.5 cells.
	assert(RCBotNavPerf::ShouldStopTargetInBoxSearch(false, 40.0f, 32.0f, 0));
	assert(!RCBotNavPerf::ShouldStopTargetInBoxSearch(false, 80.0f, 32.0f, 200));

	// Solid target stops near surface or after 96 expansions without improving best approach.
	assert(RCBotNavPerf::ShouldStopTargetInBoxSearch(true, 70.0f, 32.0f, 0));
	assert(!RCBotNavPerf::ShouldStopTargetInBoxSearch(true, 200.0f, 32.0f, 50));
	assert(RCBotNavPerf::ShouldStopTargetInBoxSearch(true, 200.0f, 32.0f, 96));
}

void TestNearestStartOffsets()
{
	const auto offsets = RCBotNavPerf::BuildNearestStartOffsets(0.25f, 0.25f, 32.0f, 128.0f);
	assert(!offsets.empty());
	// First offset must be (0,0) and strictly non-decreasing in dist2.
	assert(offsets[0].dx == 0 && offsets[0].dy == 0);
	for (std::size_t i = 1; i < offsets.size(); ++i)
		assert(offsets[i].dist2 >= offsets[i - 1].dist2);
	// All offsets lie inside the 128 HU circle (far fewer than the old 12x12 = 144 square).
	assert(offsets.size() < 60);
	for (const auto& o : offsets)
		assert(o.dist2 <= 128.0f * 128.0f + 0.01f);
}

void TestVehicleRetryGuards()
{
	assert(!RCBotNavPerf::ShouldRetryWithoutStartBlocks(false, true));
	assert(!RCBotNavPerf::ShouldRetryWithoutStartBlocks(true, false));
	assert(RCBotNavPerf::ShouldRetryWithoutStartBlocks(true, true));
	assert(!RCBotNavPerf::ShouldRetryRelaxedNarrow(false));
	assert(RCBotNavPerf::ShouldRetryRelaxedNarrow(true));
}

void TestDirectedMainReachability()
{
	// Graph:
	//   Main ground SCC: 0 <-> 1 <-> 2 <-> 3 (size 4)
	//   High one-way cliff ledge (like Palmbay 127174): 4 -> 1 (can drop down, cannot climb up!)
	//   Deep one-way sink pit: 2 -> 5 (can drop in, cannot climb out!)
	//   Completely disconnected island: 6 <-> 7
	std::vector<std::vector<int>> adj(8);
	adj[0] = {1};
	adj[1] = {0, 2};
	adj[2] = {1, 3, 5};
	adj[3] = {2};
	adj[4] = {1}; // one-way drop from cliff 4 into main ground 1
	adj[5] = {};  // sink pit
	adj[6] = {7};
	adj[7] = {6};

	const auto r = RCBotNavPerf::ComputeDirectedMainReachability(8, adj);
	assert(r.mainSccSize == 4);
	assert(r.sccOf[0] == r.mainScc && r.sccOf[3] == r.mainScc);

	// Cliff 4 can reach main ground, but main ground CANNOT reach cliff 4!
	assert(r.canReachMain[4]);
	assert(!r.reachableFromMain[4]);
	assert(r.IsDefinitelyUnreachable(0, 4));  // Ground -> Cliff: UNREACHABLE!
	assert(!r.IsDefinitelyUnreachable(4, 0)); // Cliff -> Ground: REACHABLE (drop)!

	// Sink pit 5 is reachable from main ground, but cannot reach main ground!
	assert(r.reachableFromMain[5]);
	assert(!r.canReachMain[5]);
	assert(!r.IsDefinitelyUnreachable(0, 5)); // Ground -> Sink: REACHABLE!
	assert(r.IsDefinitelyUnreachable(5, 0));  // Sink -> Ground: UNREACHABLE!
	assert(r.IsDefinitelyUnreachable(5, 4));  // Sink -> Cliff (canReachMain): UNREACHABLE!

	// Disconnected island 6 <-> 7: unreachable from main ground and vice versa, mutually reachable.
	assert(!r.reachableFromMain[6] && !r.canReachMain[6]);
	assert(r.IsDefinitelyUnreachable(0, 6));
	assert(r.IsDefinitelyUnreachable(6, 0));
	assert(!r.IsDefinitelyUnreachable(6, 7));

	// TODO 5.16 (AP 6): Crouch-jump rescue step range (40..64 HU) & ledge crouch-jump trigger.
	assert(!RCBotNavPerf::IsCrouchJumpRescueStep(35.0f));
	assert(RCBotNavPerf::IsCrouchJumpRescueStep(52.0f));
	assert(RCBotNavPerf::IsCrouchJumpRescueStep(60.7f));
	assert(!RCBotNavPerf::IsCrouchJumpRescueStep(69.3f));
	assert(RCBotNavPerf::NeedsLedgeCrouchJump(52.0f, 60.0f));
	assert(!RCBotNavPerf::NeedsLedgeCrouchJump(28.0f, 60.0f));
	assert(!RCBotNavPerf::NeedsLedgeCrouchJump(52.0f, 120.0f));

	// Both high plateaus (1 -> 4, +60.7 HU) AND sunken low bases (5 -> 2, +50.0 HU, e.g. emp_boohouse_b1 NF porch)
	// qualify for crouch-jump rescue climbs, while already-mutual mainScc pairs (0 -> 1) do not.
	assert(RCBotNavPerf::ShouldAddCrouchJumpRescueClimb(r, 1, 4, 60.7f));
	assert(RCBotNavPerf::ShouldAddCrouchJumpRescueClimb(r, 5, 2, 50.0f));
	assert(!RCBotNavPerf::ShouldAddCrouchJumpRescueClimb(r, 0, 1, 50.0f));
	assert(!RCBotNavPerf::ShouldAddCrouchJumpRescueClimb(r, 5, 2, 70.0f));

	// Cardinal gap matching across a trigger-broken breakable doorway (emp_boohouse_b1 area 1964 -> area 54).
	const RCBotNavPerf::NavArea2DBox porch{ -200.0f, 950.0f, -125.0f, 975.0f };
	const RCBotNavPerf::NavArea2DBox house{ -175.0f, 1025.0f, -75.0f, 1150.0f };
	int dir = -1;
	float mx = 0.0f, my = 0.0f;
	assert(RCBotNavPerf::MatchCardinalBreakableGap(porch, house, 64.0f, 20.0f, dir, mx, my));
	assert(dir == 2 && std::fabs(mx - (-150.0f)) < 0.1f && std::fabs(my - 1000.0f) < 0.1f);
	assert(RCBotNavPerf::MatchCardinalBreakableGap(house, porch, 64.0f, 20.0f, dir, mx, my));
	assert(dir == 0);
	const RCBotNavPerf::NavArea2DBox farAway{ -175.0f, 1060.0f, -75.0f, 1150.0f }; // 85 HU gap > 64
	assert(!RCBotNavPerf::MatchCardinalBreakableGap(porch, farAway, 64.0f, 20.0f, dir, mx, my));
}

void TestLocalVisitedPointerSetAndGridEquivalence()
{
	// 1. Inline fast path + duplicate rejection + spill beyond kInlineLoadLimit
	RCBotNavPerf::LocalVisitedPointerSet vis;
	assert(!vis.Insert(nullptr));
	int items[512] = {};
	for (int i = 0; i < 150; ++i)
	{
		assert(vis.Insert(&items[i]));
		assert(!vis.Insert(&items[i]));
	}
	assert(!vis.Overflowed());
	for (int i = 150; i < 512; ++i)
	{
		assert(vis.Insert(&items[i]));
		assert(!vis.Insert(&items[i]));
	}
	assert(vis.Overflowed());
	// Already-inserted inline items must remain recognized after spill.
	for (int i = 0; i < 150; ++i)
		assert(!vis.Insert(&items[i]));

	// 2. Spatial grid extent query + LocalVisitedPointerSet matches linear scan 100%
	struct SynthArea
	{
		unsigned id;
		float loX, loY, loZ;
		float hiX, hiY, hiZ;
	};
	constexpr float kCell = 300.0f;
	constexpr float kMinX = -1200.0f;
	constexpr float kMinY = -1200.0f;
	constexpr int kGridX = 9;
	constexpr int kGridY = 9;
	auto toGrid = [&](float w, float mn, int sz) -> int {
		int c = static_cast<int>((w - mn) / kCell);
		if (c < 0) c = 0;
		else if (c >= sz) c = sz - 1;
		return c;
	};

	std::vector<SynthArea> areas;
	areas.reserve(240);
	unsigned nextId = 1;
	for (int i = 0; i < 240; ++i)
	{
		const float x = -1100.0f + static_cast<float>((i * 173) % 2100);
		const float y = -1100.0f + static_cast<float>((i * 251) % 2100);
		const float w = 80.0f + static_cast<float>((i * 47) % 420); // spans 1..3 cells
		const float h = 80.0f + static_cast<float>((i * 71) % 420);
		const float z = -200.0f + static_cast<float>((i * 31) % 400);
		areas.push_back({ nextId++, x, y, z, x + w, y + h, z + 32.0f });
	}
	std::vector<std::vector<const SynthArea*>> grid(static_cast<std::size_t>(kGridX * kGridY));
	for (const SynthArea& a : areas)
	{
		const int lx = toGrid(a.loX, kMinX, kGridX), hx = toGrid(a.hiX, kMinX, kGridX);
		const int ly = toGrid(a.loY, kMinY, kGridY), hy = toGrid(a.hiY, kMinY, kGridY);
		for (int gx = lx; gx <= hx; ++gx)
			for (int gy = ly; gy <= hy; ++gy)
				grid[static_cast<std::size_t>(gx + gy * kGridX)].push_back(&a);
	}

	const SynthArea queries[] = {
		{ 0, -100.0f, -100.0f, -50.0f, 100.0f, 100.0f, 120.0f },     // small box
		{ 0, -900.0f, -900.0f, -300.0f, 900.0f, 900.0f, 300.0f },    // large multi-cell box
		{ 0, 500.0f, 500.0f, 0.0f, 520.0f, 520.0f, 50.0f },          // single cell box
	};
	for (const SynthArea& q : queries)
	{
		std::set<unsigned> linearSet;
		for (const SynthArea& a : areas)
		{
			if (q.loX <= a.hiX && q.hiX >= a.loX && q.loY <= a.hiY && q.hiY >= a.loY &&
				q.loZ <= a.hiZ && q.hiZ >= a.loZ)
				linearSet.insert(a.id);
		}
		std::set<unsigned> gridSet;
		const int sx = toGrid(q.loX, kMinX, kGridX), ex = toGrid(q.hiX, kMinX, kGridX);
		const int sy = toGrid(q.loY, kMinY, kGridY), ey = toGrid(q.hiY, kMinY, kGridY);
		RCBotNavPerf::LocalVisitedPointerSet seen;
		for (int gx = sx; gx <= ex; ++gx)
		{
			for (int gy = sy; gy <= ey; ++gy)
			{
				for (const SynthArea* a : grid[static_cast<std::size_t>(gx + gy * kGridX)])
				{
					if ((sx != ex || sy != ey) && !seen.Insert(a))
						continue;
					if (q.loX <= a->hiX && q.hiX >= a->loX && q.loY <= a->hiY && q.hiY >= a->loY &&
						q.loZ <= a->hiZ && q.hiZ >= a->loZ)
					{
						assert(gridSet.insert(a->id).second); // guaranteed zero duplicates!
					}
				}
			}
		}
		assert(gridSet == linearSet);
	}
}

void TestDetourVoidFloorGuard()
{
	// On-navmesh cells and cells inside the building footprint remain allowed without world floor traces.
	assert(RCBotNavPerf::DetourCellFloorAllowed(true, false, false, 272.0f, 0.0f));
	assert(RCBotNavPerf::DetourCellFloorAllowed(false, true, false, 272.0f, 0.0f));
	// Off-navmesh cell outside building box over Rainbowroad void (no floor hit) -> blocked.
	assert(!RCBotNavPerf::DetourCellFloorAllowed(false, false, false, 272.0f, -3471.0f));
	// Off-navmesh cell over a lethal drop (> 128 HU) -> blocked.
	assert(!RCBotNavPerf::DetourCellFloorAllowed(false, false, true, 272.0f, 100.0f));
	// Off-navmesh cell over normal solid ground/curb within 128 HU -> allowed.
	assert(RCBotNavPerf::DetourCellFloorAllowed(false, false, true, 272.0f, 256.0f));
	assert(RCBotNavPerf::DetourCellFloorAllowed(false, false, true, 272.0f, 144.0f));
}

void TestVehicleClipGapAndClearanceField()
{
	// TODO 48 Fix 0: Cross-map failed route (15,000 HU gap) must NEVER falsely return VEHICLE_CLIP_BLOCKED.
	assert(!RCBotNavPerf::ShouldReportVehicleClipBlocked(15000.0f, true));
	assert(!RCBotNavPerf::ShouldReportVehicleClipBlocked(1401.0f, true));
	assert(RCBotNavPerf::ShouldReportVehicleClipBlocked(1400.0f, true));
	assert(RCBotNavPerf::ShouldReportVehicleClipBlocked(400.0f, true));
	assert(!RCBotNavPerf::ShouldReportVehicleClipBlocked(400.0f, false));

	// TODO 48 Stage 1: Multi-source Dijkstra vehicle clearance field across a 7-cell road cross-section
	// (x = 0, 100, 200, 300, 400, 500, 600): cell 0 is a cliff hazard, cell 6 is an open wall border (width 80).
	std::vector<RCBotNavPerf::VehicleClearanceNode> nodes(7);
	std::vector<std::vector<int>> adj(7);
	for (int i = 0; i < 7; ++i)
	{
		nodes[i].centerX = static_cast<float>(i) * 100.0f;
		nodes[i].centerY = 0.0f;
		nodes[i].minExtent = 80.0f;
		nodes[i].hardHazard = (i == 0);
		nodes[i].openEdgeBorder = (i == 6);
		if (i > 0)
		{
			adj[i].push_back(i - 1);
			adj[i - 1].push_back(i);
		}
	}
	const std::vector<float> field = RCBotNavPerf::ComputeVehicleClearanceField(nodes, adj, 450.0f);
	assert(field.size() == 7u);
	assert(field[0] == 0.0f);
	assert(std::fabs(field[1] - 100.0f) < 1e-2f);
	assert(std::fabs(field[2] - 200.0f) < 1e-2f);
	assert(std::fabs(field[3] - 300.0f) < 1e-2f);
	// Cell 6 seeds at min(120, 80*0.5) = 40 HU -> cell 5 = 140, cell 4 = 240, cell 3 = min(300, 340) = 300.
	assert(std::fabs(field[6] - 40.0f) < 1e-2f);
	assert(std::fabs(field[5] - 140.0f) < 1e-2f);
	assert(std::fabs(field[4] - 240.0f) < 1e-2f);

	// Centerline penalty: 0 in road center (>= 185.3 HU for 218-HU tank) and near start/goal,
	// monotonically higher closer to cliff edge, and bounded (<= 0.45) to keep A* expansion tight.
	assert(RCBotNavPerf::VehicleClearancePenaltyFactor(200.0f, 218.0f, 1000.0f, 1000.0f) == 0.0f);
	assert(RCBotNavPerf::VehicleClearancePenaltyFactor(20.0f, 218.0f, 200.0f, 1000.0f) == 0.0f);
	assert(RCBotNavPerf::VehicleClearancePenaltyFactor(20.0f, 218.0f, 1000.0f, 200.0f) == 0.0f);
	const float penMid = RCBotNavPerf::VehicleClearancePenaltyFactor(120.0f, 218.0f, 1000.0f, 1000.0f);
	const float penEdge = RCBotNavPerf::VehicleClearancePenaltyFactor(20.0f, 218.0f, 1000.0f, 1000.0f);
	assert(penMid > 0.03f && penEdge > penMid * 3.0f && penEdge <= 0.45f);

	// Wave 4A: Soft halo / embankment shoulder seedOverrideHU propagates into clearance field
	// without overriding hardHazard = 0.
	nodes[3].seedOverrideHU = 75.0f;
	nodes[0].seedOverrideHU = 90.0f; // hardHazard stays 0!
	const std::vector<float> haloField = RCBotNavPerf::ComputeVehicleClearanceField(nodes, adj, 450.0f);
	assert(haloField[0] == 0.0f);
	assert(std::fabs(haloField[3] - 75.0f) < 1e-2f);
	assert(std::fabs(haloField[4] - 175.0f) < 1e-2f);
}

} // namespace

int main()
{
	TestDetourGeometryAndQuantization();
	TestTargetInBoxEarlyStop();
	TestNearestStartOffsets();
	TestVehicleRetryGuards();
	TestDirectedMainReachability();
	TestLocalVisitedPointerSetAndGridEquivalence();
	TestDetourVoidFloorGuard();
	TestVehicleClipGapAndClearanceField();
	std::puts("bot_navmesh_perf_logic_test: ALL PASS");
	return 0;
}
