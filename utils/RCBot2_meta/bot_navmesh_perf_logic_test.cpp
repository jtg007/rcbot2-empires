#include "bot_navmesh_perf_logic.h"

#include <cassert>
#include <cmath>
#include <cstdio>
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
}

} // namespace

int main()
{
	TestDetourGeometryAndQuantization();
	TestTargetInBoxEarlyStop();
	TestNearestStartOffsets();
	TestVehicleRetryGuards();
	TestDirectedMainReachability();
	std::puts("bot_navmesh_perf_logic_test: ALL PASS");
	return 0;
}
