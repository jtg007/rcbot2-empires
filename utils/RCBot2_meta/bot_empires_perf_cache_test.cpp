#include "bot_empires_perf_cache.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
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

void TestSnapshotClassificationAndTracker()
{
	using namespace EmpiresPerf;
	Expect(ClassifyEntityClass("emp_building_nf_barracks") == SnapshotCategory::Building, "NF barracks is Building");
	Expect(ClassifyEntityClass("emp_building_barracks") == SnapshotCategory::Building, "generic barracks is Building");
	Expect(ClassifyEntityClass("emp_building_vehicle_physbox") == SnapshotCategory::VehiclePhysbox, "physbox classified separately");
	Expect(ClassifyEntityClass("emp_building_panel") == SnapshotCategory::None, "building panel ignored");
	Expect(ClassifyEntityClass("emp_eng_walls") == SnapshotCategory::EngineerWall, "emp_eng_walls is EngineerWall");
	Expect(ClassifyEntityClass("emp_eng_map_model") == SnapshotCategory::MapWall, "emp_eng_map_model is MapWall");
	Expect(ClassifyEntityClass("emp_eng_camera") == SnapshotCategory::Sensor, "camera is Sensor");
	Expect(ClassifyEntityClass("emp_eng_radar") == SnapshotCategory::Sensor, "radar is Sensor");
	Expect(ClassifyEntityClass("emp_resource_point") == SnapshotCategory::ResourcePoint, "resource point");
	Expect(ClassifyEntityClass("emp_cap_point") == SnapshotCategory::CapPoint, "cap point");
	Expect(ClassifyEntityClass("emp_vehicle") == SnapshotCategory::Vehicle, "vehicle");
	Expect(ClassifyEntityClass("emp_nf_commander") == SnapshotCategory::CommanderVehicle, "NF CV");
	Expect(ClassifyEntityClass("emp_imp_commander") == SnapshotCategory::CommanderVehicle, "BE CV");
	Expect(ClassifyEntityClass("emp_eng_crate") == SnapshotCategory::Crate, "ammo crate");
	Expect(ClassifyEntityClass("prop_dynamic") == SnapshotCategory::PropDynamic, "prop_dynamic");
	Expect(ClassifyEntityClass("func_vehicleclip") == SnapshotCategory::VehicleClip, "func_vehicleclip");
	Expect(ClassifyEntityClass("env_sprite") == SnapshotCategory::None, "env_sprite ignored");
	Expect(ClassifyEntityClass(nullptr) == SnapshotCategory::None, "nullptr ignored");

	TickSnapshotTracker tr;
	Expect(tr.NeedsRefresh(100), "initial tick needs refresh");
	Expect(tr.NeedsSlowRefresh(100), "initial tick needs slow refresh");
	tr.MarkRefreshed(100, true);
	Expect(!tr.NeedsRefresh(100), "same tick does not refresh twice");
	Expect(!tr.NeedsSlowRefresh(100), "same tick does not slow-refresh");
	Expect(tr.NeedsRefresh(101), "next tick refreshes dynamic entities");
	Expect(!tr.NeedsSlowRefresh(101), "next tick skips slow prop refresh");
	tr.MarkRefreshed(101, false);
	Expect(!tr.NeedsSlowRefresh(132), "32 ticks later still skips slow refresh");
	Expect(tr.NeedsSlowRefresh(133), "33 ticks later triggers slow refresh");
	tr.MarkRefreshed(133, true);
	Expect(tr.NeedsRefresh(5), "map reset (tick wrap back) triggers refresh");
	Expect(tr.NeedsSlowRefresh(5), "map reset triggers slow refresh");
}

void TestIncrementalObstacleCacheEquivalence()
{
	using namespace EmpiresPerf;

	struct SyntheticArea
	{
		unsigned id;
		float cx, cy, cz;
	};
	std::vector<SyntheticArea> areas;
	unsigned nextId = 1;
	for (int gx = 0; gx < 20; ++gx)
		for (int gy = 0; gy < 20; ++gy)
			areas.push_back({ nextId++, gx * 64.0f, gy * 64.0f, 0.0f });

	struct SyntheticObstacle
	{
		int entIndex;
		int serial;
		float mnX, mnY, mnZ;
		float mxX, mxY, mxZ;
		int solidFlags;
		bool isWall;
	};

	auto computeLegacyForBox = [&](const SyntheticObstacle& o, const float tightHalf) -> ObstacleAreaEntry {
		ObstacleAreaEntry e;
		for (const SyntheticArea& a : areas)
		{
			const bool inNarrow = a.cx >= o.mnX - 16.0f && a.cx <= o.mxX + 16.0f &&
				a.cy >= o.mnY - 16.0f && a.cy <= o.mxY + 16.0f;
			const bool inWide = a.cx >= o.mnX - tightHalf && a.cx <= o.mxX + tightHalf &&
				a.cy >= o.mnY - tightHalf && a.cy <= o.mxY + tightHalf;
			if (inNarrow)
				e.narrow.push_back({ a.id, a.cx, a.cy, a.cz });
			else if (inWide)
				e.wide.push_back({ a.id, a.cx, a.cy, a.cz });
		}
		return e;
	};

	std::vector<SyntheticObstacle> world = {
		{ 201, 10, 180.0f, 180.0f, 0.0f, 260.0f, 220.0f, 70.0f, 0, true },   // wall 1
		{ 202, 11, 500.0f, 500.0f, 0.0f, 620.0f, 580.0f, 80.0f, 0, false },  // tank wreck
		{ 203, 12, 800.0f, 300.0f, 0.0f, 920.0f, 420.0f, 120.0f, 0, false }, // barracks
	};

	IncrementalObstacleCache cache;
	const float tightHalf = 80.0f;

	for (int tick = 0; tick < 30; ++tick)
	{
		// Mutate obstacles at specific ticks:
		// tick 10: unfinished wall grows taller (bounds change)
		if (tick == 10)
			world[0].mxZ = 95.0f;
		// tick 15: wall 201 destroyed and slot reused with new serial at different spot
		if (tick == 15)
		{
			world[0].serial = 19;
			world[0].mnX = 300.0f;
			world[0].mxX = 380.0f;
		}
		// tick 20: wreck solidFlags changes
		if (tick == 20)
			world[1].solidFlags = 4;

		const int exemptWall = (tick % 3 == 0) ? 201 : -1; // engineer actively building wall 201

		cache.BeginEpoch();
		std::set<unsigned> cachedSet;
		std::set<unsigned> legacySet;

		for (const SyntheticObstacle& o : world)
		{
			if (IncrementalObstacleCache::IsExemptEntity(o.entIndex, exemptWall))
				continue;

			// Legacy full recompute
			const ObstacleAreaEntry leg = computeLegacyForBox(o, tightHalf);
			for (const auto& h : leg.narrow) legacySet.insert(h.areaId);
			for (const auto& h : leg.wide) legacySet.insert(h.areaId);

			// Cached incremental lookup
			const ObstacleCacheKey key = ObstacleCacheKey::Make(
				o.entIndex, o.serial, o.mnX, o.mnY, o.mnZ, o.mxX, o.mxY, o.mxZ, o.solidFlags, tightHalf);
			const ObstacleAreaEntry& got = cache.GetOrCompute(key, [&]() {
				return computeLegacyForBox(o, tightHalf);
			});
			for (const auto& h : got.narrow) cachedSet.insert(h.areaId);
			for (const auto& h : got.wide) cachedSet.insert(h.areaId);
		}

		Expect(cachedSet == legacySet, "incremental obstacle cache matches legacy scan with 0 divergence");
	}

	// Only 3 initial misses + 3 mutation misses = 6 total misses across 30 ticks (~74+ hits)
	Expect(cache.Misses() == 6, "exact expected cache misses on initial + 3 mutations (0 recompute on exempt filter)");
	Expect(cache.Hits() >= 60, "high cache hit count across unchanged ticks");
}

void TestFrameHeavyBudget()
{
	using namespace EmpiresPerf;
	FrameHeavyBudget budget;
	budget.BeginTick(10, 2500);

	// First heavy op always allowed
	Expect(budget.CanStart(false, 5000.0f), "first heavy op in tick allowed");
	budget.Consume(1800);
	Expect(budget.CanStart(false, 5000.0f), "second heavy op allowed while under 2500 us");
	budget.Consume(900); // now 2700 >= 2500
	Expect(!budget.CanStart(false, 5000.0f), "third heavy op deferred once budget exhausted");
	Expect(budget.DeferredCount() == 1, "deferred counter incremented");

	// Short local combat/evasion (<= 600 HU) and urgent ops ALWAYS bypass budget
	Expect(budget.CanStart(false, 400.0f), "short local path <= 600 HU runs immediately");
	Expect(budget.CanStart(true, 9000.0f), "urgent op runs immediately");

	// Next tick resets budget cleanly
	budget.BeginTick(11, 2500);
	Expect(budget.SpentUs() == 0, "spent us resets on next tick");
	Expect(budget.CanStart(false, 5000.0f), "deferred heavy op runs immediately on tick + 1");

	// Budget 0 = unlimited
	budget.BeginTick(12, 0);
	budget.Consume(99999);
	Expect(budget.CanStart(false, 8000.0f), "budget 0 disables deferral");
}

void TestRepairAimAndVehicleLookaheadCaches()
{
	using namespace EmpiresPerf;

	RepairAimCacheEntry rc;
	rc.valid = true;
	rc.vehicleIndex = 42;
	rc.vehicleSerial = 7;
	rc.cachedAt = 100.0f;
	rc.botEye[0] = 100.0f; rc.botEye[1] = 200.0f; rc.botEye[2] = 64.0f;
	rc.vehOrigin[0] = 150.0f; rc.vehOrigin[1] = 200.0f; rc.vehOrigin[2] = 20.0f;
	rc.vehYaw = 359.0f;
	rc.preferredFace[0] = 120.0f; rc.preferredFace[1] = 200.0f; rc.preferredFace[2] = 30.0f;
	rc.hit = true;

	// Within 0.45 s, < 12 HU, < 5 deg (including 359 -> 2 deg wraparound = 3 deg)
	Expect(rc.Matches(42, 7, 100.40f, 105.0f, 205.0f, 64.0f, 154.0f, 203.0f, 20.0f, 2.0f, 122.0f, 200.0f, 30.0f),
		"repair aim cache hits within 0.45s / 12 HU / 5 deg wraparound");
	Expect(!rc.Matches(42, 7, 100.46f, 100.0f, 200.0f, 64.0f, 150.0f, 200.0f, 20.0f, 359.0f, 120.0f, 200.0f, 30.0f),
		"repair aim cache expires after 0.45s");
	Expect(!rc.Matches(42, 7, 100.10f, 113.0f, 200.0f, 64.0f, 150.0f, 200.0f, 20.0f, 359.0f, 120.0f, 200.0f, 30.0f),
		"repair aim cache invalidates on > 12 HU bot move");
	Expect(!rc.Matches(42, 7, 100.10f, 100.0f, 200.0f, 64.0f, 163.0f, 200.0f, 20.0f, 359.0f, 120.0f, 200.0f, 30.0f),
		"repair aim cache invalidates on > 12 HU vehicle move");
	Expect(!rc.Matches(42, 7, 100.10f, 100.0f, 200.0f, 64.0f, 150.0f, 200.0f, 20.0f, 5.0f, 120.0f, 200.0f, 30.0f),
		"repair aim cache invalidates on > 5 deg vehicle yaw change");
	Expect(!rc.Matches(42, 8, 100.10f, 100.0f, 200.0f, 64.0f, 150.0f, 200.0f, 20.0f, 359.0f, 120.0f, 200.0f, 30.0f),
		"repair aim cache invalidates on serial change");

	VehicleLookaheadCacheEntry lc;
	lc.valid = true;
	lc.cachedAt = 50.0f;
	lc.origin[0] = 1000.0f; lc.origin[1] = 2000.0f; lc.origin[2] = 0.0f;
	lc.heading = -178.0f;
	lc.routeIndex = 4;
	lc.routeSize = 20;
	lc.pickedIndex = 7;

	Expect(lc.Matches(50.15f, 1030.0f, 2020.0f, 0.0f, 177.0f, 4, 20),
		"vehicle lookahead cache hits within 0.20s / 45 HU / 8 deg wraparound");
	Expect(!lc.Matches(50.25f, 1000.0f, 2000.0f, 0.0f, -178.0f, 4, 20),
		"vehicle lookahead cache expires after 0.20s");
	Expect(!lc.Matches(50.05f, 1050.0f, 2000.0f, 0.0f, -178.0f, 4, 20),
		"vehicle lookahead cache invalidates after > 45 HU move");
	Expect(!lc.Matches(50.05f, 1000.0f, 2000.0f, 0.0f, -168.0f, 4, 20),
		"vehicle lookahead cache invalidates after > 8 deg heading turn");
	Expect(!lc.Matches(50.05f, 1000.0f, 2000.0f, 0.0f, -178.0f, 5, 20),
		"vehicle lookahead cache invalidates when routeIndex changes");
}
} // namespace

int main()
{
	TestSnapshotClassificationAndTracker();
	TestIncrementalObstacleCacheEquivalence();
	TestFrameHeavyBudget();
	TestRepairAimAndVehicleLookaheadCaches();

	if (g_failures > 0)
	{
		std::fprintf(stderr, "bot_empires_perf_cache_test: %d FAILED\n", g_failures);
		return 1;
	}
	std::printf("bot_empires_perf_cache_test: PASS\n");
	return 0;
}
